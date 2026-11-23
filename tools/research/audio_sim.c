/* Host simulation of the 3DS audio output: the queue control of
 * source/platform/3ds/audio_ctl.c (model "new", the same code the 3DS runs)
 * or the code it replaced (model "old": 4 x 2048-frame wave buffers, each
 * pump queues whatever the AICA ring holds), against a model of the ndsp
 * channel, fed with a replay's real AICA output and a session's frame timing.
 *
 * Input:
 *   aica.wav + index.txt: host replay with SA_WAV=aica.wav SA_WAV_INDEX=index.txt
 *     (the WAV's length in frames after each emulated field)
 *   log.txt: the 3DS session log of that replay; its perf: lines (fps, speed,
 *     ftmin/ftavg/ftmax work ms per frame, excl ms per second) are the speed
 *     trace. Each second's frames get work times with that min/avg/max (one
 *     frame at max, one at min, the rest around the remainder), the second's
 *     excluded time goes to its last frame, and main.c's frame limiter is run
 *     on them. The audio gate is main.c's: play while the previous second's
 *     speed was >= 50%; the AICA mixes a field only if the gate was open after
 *     the field before (g_aica_mix), else the field's samples never exist.
 *   --const S: a constant speed S instead (e.g. 0.95; seconds of
 *     59.94*S frames, ftavg 1000/(59.94*S) ms when S < 1, else 12 ms with the
 *     limiter, ftmax = ftavg + 8 ms, ftmin = 0.9 ftavg, like play3's slow
 *     stretches); the limiter's resyncs make the effective speed (printed)
 *     a little lower than S.
 *
 * DSP model: ndsp frames of 160 samples at 32728.498 Hz; a frame takes the
 * rate set before it and consumes 160 * 44100 * rate / 32728.498 input
 * frames, linear interpolation (NDSP_INTERP_LINEAR), gapless across wave
 * buffers; a buffer queued on a stopped channel starts at the next frame;
 * wave-buffer status and play position are as of the last frame.
 *
 * Output: a summary (gaps while the gate is open, clicks = stops whose last
 * 0.5 ms peaks above -30 dBFS, i.e. a cut and not a fade, pitch deviation
 * overall and in the session's full-speed seconds, audio lag = samples
 * produced but not played yet, host time per pump), optional --wav (what the
 * DSP plays, 32728 Hz), --csv (per second) and --events (every stop, every
 * controller state change, every stall; with --trace F0:F1 every pump of
 * those frames).
 *
 * Session mode (--session frames.csv, the hardware test's per-field log of a real session): the
 * pump times are the session's own (a field's pump ran at t_end - sleep, its frame started at
 * the previous field's t_end, F_PLAY / F_MIX are the speed gate), not synthesised from the
 * perf: lines, so the long frames of loads, the log flush every second and the streaming
 * hitches after a level opens are all there. The log has no AICA output: the samples per field
 * come from its perf: lines (59.94 or 50 fields per emulated second) and the content is a loud
 * synthetic tone (aica.wav = "tone"; every cut is a click) or a replay WAV looped; index.txt
 * is "-". Also in session mode, a table per load (the scene: lines older logs carry: from the first
 * loading line to --loadpost fields, 900, after the next gameplay line) and for the whole run:
 * gaps, clicks, hard/soft underruns, fades, restarts, target raises, seconds at the slow and
 * fast rate limits, seconds in which the rate moved by 0.5% or more (wob), total variation of
 * the rate (tv). --nowin leaves the table out.
 *
 * build: clang -O2 -std=c11 -D_CRT_SECURE_NO_WARNINGS -Isource tools/research/audio_sim.c source/platform/3ds/audio_ctl.c -o audio_sim.exe
 * usage: audio_sim aica.wav index.txt log.txt [--model old|new] [--const S] [--from F] [--to F]
 *          [--session frames.csv] [--loadpost N] [--nowin] [--gate X] (session mode: the speed gate with another
 *          threshold than main.c's 0.5)
 *          [--wav out.wav] [--csv out.csv] [--events out.txt] [--trace F0:F1] [--seed N] [--hitch FRAME:MS]...
 *          [--nolimit] (main.c's frame limiter off: HWTEST replays, the SA_AUTOSTART benchmark build)
 *          [--lag N] (the AICA worker thread up to N sample frames behind at each pump, uniformly random)
 *          audio_ctl settings: [--target ms] [--max ms] [--stretch x] [--up x] [--kp x] [--ki x] [--unwind x]
 *          [--tau s] [--low ms] [--lowp pumps] [--fade ms] [--step ms] [--slew x] [--floor ms] [--recur s]
 *          [--catchup s] [--resume ms] [--hold s] [--rslew x] [--refslew x] [--long ms] [--calm s]
 *          [--fadein ms]
 * Regression cases of docs/design/sound.md: tools/research/audio_sim_suite.sh. */
#include <intrin.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../../source/platform/3ds/audio_ctl.h"

#define DSP_HZ 32728.498
#define DSP_FRAME 160
#define RING 16383 /* aica.c AUDIO_RING - 1 */

void dc_log(const char *fmt, ...) { (void)fmt; }

/* ---- input ---- */
static s16 *g_wav;
static u32 g_wav_n, *g_idx, g_idx_n;

static void load_wav(const char *p) {
    FILE *f = fopen(p, "rb");
    if (!f) { fprintf(stderr, "cannot read %s\n", p); exit(1); }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 44, SEEK_SET);
    g_wav_n = (u32)((sz - 44) / 4);
    g_wav = malloc((size_t)g_wav_n * 4);
    if (fread(g_wav, 4, g_wav_n, f) != g_wav_n) { fprintf(stderr, "short read %s\n", p); exit(1); }
    fclose(f);
}

static void load_idx(const char *p) {
    FILE *f = fopen(p, "r");
    if (!f) { fprintf(stderr, "cannot read %s\n", p); exit(1); }
    u32 cap = 65536, v;
    g_idx = malloc(cap * 4);
    while (fscanf(f, "%u", &v) == 1) {
        if (g_idx_n == cap) g_idx = realloc(g_idx, (cap *= 2) * 4);
        g_idx[g_idx_n++] = v;
    }
    fclose(f);
}

typedef struct Sec { u32 frame; double t, fps, speed, ftmin, ftavg, ftmax, excl; } Sec;
static Sec *g_sec;
static u32 g_sec_n;

static double field(const char *line, const char *key) {
    char k[40];
    snprintf(k, sizeof k, " %s ", key);
    const char *p = strstr(line, k);
    return p ? atof(p + strlen(k)) : 0.0;
}

typedef struct Scene { u32 frame; int loading; char text[56]; } Scene;
static Scene g_scene[512];
static u32 g_scene_n;

static void load_log(const char *p) {
    FILE *f = fopen(p, "r");
    if (!f) { fprintf(stderr, "cannot read %s\n", p); exit(1); }
    char line[2048];
    u32 cap = 0;
    while (fgets(line, sizeof line, f)) {
        if (!strncmp(line, "scene: frame ", 13) && g_scene_n < 512) {
            char *e;
            u32 fr = (u32)strtoul(line + 13, &e, 10);
            while (*e == ' ') e++;
            int ld = !strncmp(e, "loading", 7), gp = !strncmp(e, "gameplay", 8);
            if (ld || gp) {
                Scene *s = &g_scene[g_scene_n++];
                s->frame = fr; s->loading = ld;
                snprintf(s->text, sizeof s->text, "%s", e + (ld ? 8 : 9));
                char *nl = strpbrk(s->text, "\r\n");
                if (nl) *nl = 0;
            }
            continue;
        }
        if (strncmp(line, "perf: frame ", 12)) continue;
        if (g_sec_n == cap) g_sec = realloc(g_sec, (cap = cap ? cap * 2 : 1024) * sizeof(Sec));
        Sec *s = &g_sec[g_sec_n++];
        s->frame = (u32)atol(line + 12);
        s->t = field(line, "t");
        s->fps = field(line, "fps");
        s->ftmin = field(line, "ftmin");
        s->ftavg = field(line, "ftavg");
        s->ftmax = field(line, "ftmax");
        s->excl = field(line, "excl");
        s->speed = field(line, "speed") / 100.0;
    }
    fclose(f);
}

static u64 g_rng = 0x9E3779B97F4A7C15ull;
static double rnd(void) { /* [0, 1) */
    g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17;
    return (double)(g_rng >> 11) / 9007199254740992.0;
}

/* ---- session mode (--session frames.csv): the pump times of a real 3DS session ----
 * frames.csv (the hardware test's per-field log) has each field's end tick and the time the frame
 * limiter slept: the field's pump (audio_pump) ran at end - slept, the frame started at the
 * previous field's end, and F_PLAY / F_MIX are the speed gate. The samples per field come from the
 * perf: lines (59.94 or 50 fields per emulated second; the log does not have the AICA's output),
 * the content is a loud synthetic tone (so every cut is a click) or a looped replay WAV. */
static int g_sess;
static u32 g_sess_n;
static double *g_pt, *g_st, *g_te; /* pump time, frame start, frame end (s, the first frame's start is 0) */
static u8 *g_gatef, *g_mixf;       /* F_PLAY, F_MIX of each field's row */

static void load_session(const char *p) {
    FILE *f = fopen(p, "r");
    if (!f) { fprintf(stderr, "cannot read %s\n", p); exit(1); }
    static char line[4096];
    double hz = 268111856.0;
    int c_frame = -1, c_tend = -1, c_wall = -1, c_sleep = -1, c_flags = -1;
    u32 cap = 0;
    double base = 0;
    while (fgets(line, sizeof line, f)) {
        if (line[0] == '#') {
            char *q = strstr(line, "tick_hz ");
            if (q) hz = atof(q + 8);
            continue;
        }
        char *tok[64];
        int nt = 0;
        for (char *s = strtok(line, ",\r\n"); s && nt < 64; s = strtok(NULL, ",\r\n")) tok[nt++] = s;
        if (c_frame < 0) {
            for (int i = 0; i < nt; i++) {
                if (!strcmp(tok[i], "frame")) c_frame = i;
                else if (!strcmp(tok[i], "t_end")) c_tend = i;
                else if (!strcmp(tok[i], "wall")) c_wall = i;
                else if (!strcmp(tok[i], "sleep")) c_sleep = i;
                else if (!strcmp(tok[i], "flags")) c_flags = i;
            }
            /* no t_end: frames v2 (the hardware-test build), whose walls add up to the ends exactly */
            if (c_frame < 0 || c_wall < 0 || c_sleep < 0 || c_flags < 0) {
                fprintf(stderr, "%s: no frame/wall/sleep/flags columns\n", p);
                exit(1);
            }
            continue;
        }
        if (nt <= c_flags || (c_tend >= 0 && nt <= c_tend)) continue;
        u32 fr = (u32)atol(tok[c_frame]);
        if (fr != g_sess_n + 1) { fprintf(stderr, "%s: frame %u after %u\n", p, fr, g_sess_n); exit(1); }
        double wall = (double)strtoull(tok[c_wall], NULL, 10) / hz, sl = (double)strtoull(tok[c_sleep], NULL, 10) / hz;
        double te = c_tend >= 0 ? (double)strtoull(tok[c_tend], NULL, 10) / hz : (g_sess_n ? g_te[g_sess_n - 1] + base : 0.0) + wall;
        u32 fl = (u32)strtoul(tok[c_flags], NULL, 16);
        if (g_sess_n == cap) {
            cap = cap ? cap * 2 : 4096;
            g_pt = realloc(g_pt, cap * sizeof(double)); g_st = realloc(g_st, cap * sizeof(double));
            g_te = realloc(g_te, cap * sizeof(double)); g_gatef = realloc(g_gatef, cap); g_mixf = realloc(g_mixf, cap);
        }
        if (!g_sess_n) base = te - wall;
        g_te[g_sess_n] = te - base;
        g_st[g_sess_n] = g_sess_n ? g_te[g_sess_n - 1] : 0.0;
        g_pt[g_sess_n] = te - sl - base;
        g_gatef[g_sess_n] = (fl & 128) != 0;
        g_mixf[g_sess_n] = (fl & 64) != 0;
        g_sess_n++;
    }
    fclose(f);
    g_sess = 1;
}

/* ---- load windows: the scene: lines of the session log (a run of loading lines up to the next gameplay line) ---- */
typedef struct Win {
    char name[56];
    u32 f0, f1; /* fields [f0, f1) */
    u32 gaps, clicks, hard, soft, restarts, raised, steps, recur, drops, fades;
    double gap_s, gate_s, play_s, dev_s, dev_max, t_lo, t_hi, tv, rmin, rmax;
    u32 sw; /* seconds in which the playback rate moved by 0.5% or more (a wobble) */
} Win;
static Win g_win[64];
static int g_nwin;
static u32 g_load_post = 900;
static double g_gate_thr; /* --gate X (session mode) */
static double g_lim_lo = 0.01, g_lim_hi = 0.005; /* stretch, stretch_up: "at the limit" is within 0.02% of them */

static void win_add(const char *name, u32 f0, u32 f1) {
    if (g_nwin >= 64) return;
    Win *w = &g_win[g_nwin++];
    memset(w, 0, sizeof *w);
    snprintf(w->name, sizeof w->name, "%s", name);
    w->f0 = f0; w->f1 = f1; w->rmin = 9.0;
}

/* ---- frame schedule: work ms of each frame, the excluded ms after its pump, the gate ---- */
static double *g_work, *g_excl;
static u8 *g_play;

static void second_work(u32 f0, u32 n, double mn, double avg, double mx, double excl) {
    if (!n) return;
    if (mx < avg) mx = avg;
    if (mn > avg) mn = avg;
    int imax = (int)(rnd() * n), imin = n > 1 ? (int)(rnd() * n) : -1;
    if (imin == imax) imin = (imin + 1) % (int)n;
    double rest = avg * n - mx - (n > 1 ? mn : 0);
    int nr = (int)n - 1 - (n > 1);
    double base = nr > 0 ? rest / nr : avg;
    if (base < mn) { base = (avg * n - mx) / (n - 1 > 0 ? n - 1 : 1); imin = -1; nr = (int)n - 1; }
    double j = 0.3;
    if (base > 0) {
        if ((mx - base) / base < j) j = (mx - base) / base;
        if ((base - mn) / base < j) j = (base - mn) / base;
    }
    if (j < 0) j = 0;
    double sum = 0;
    for (u32 i = 0; i < n; i++) {
        double w;
        if ((int)i == imax) w = mx;
        else if ((int)i == imin) w = mn;
        else { w = base * (1.0 + j * (2.0 * rnd() - 1.0)); sum += w; }
        g_work[f0 + i] = w;
    }
    if (nr > 0 && sum > 0) /* the jittered ones keep the remainder */
        for (u32 i = 0; i < n; i++) if ((int)i != imax && (int)i != imin) g_work[f0 + i] *= base * nr / sum;
    g_excl[f0 + n - 1] += excl;
}

/* ---- DSP model ---- */
typedef struct QBuf { const s16 *d; u32 n; int id; } QBuf;
static QBuf g_q[64];
static int g_qh, g_qn;          /* FIFO of queued buffers */
static u8 g_done[64];
static int g_playing;
static double g_pos, g_rate = 1.0, g_rate_next = 1.0;
static double g_consumed;       /* input frames played */

/* AICA ring */
static s16 g_ring[(RING + 1) * 2];
static u32 g_rr, g_rw;
static u64 g_produced, g_ring_drops;

static u32 ring_pop(void *u, s16 *out, u32 max) {
    (void)u;
    u32 n = 0;
    while (n < max && g_rr != g_rw) {
        out[n * 2] = g_ring[g_rr * 2];
        out[n * 2 + 1] = g_ring[g_rr * 2 + 1];
        g_rr = (g_rr + 1) % (RING + 1);
        n++;
    }
    return n;
}

static void ring_push(const s16 *s, u32 n) {
    for (u32 i = 0; i < n; i++) {
        u32 nx = (g_rw + 1) % (RING + 1);
        if (nx == g_rr) { g_ring_drops++; continue; }
        g_ring[g_rw * 2] = s[i * 2];
        g_ring[g_rw * 2 + 1] = s[i * 2 + 1];
        g_rw = nx;
    }
    g_produced += n;
}

/* samples [a0, a1) of the input; a session loops the WAV */
static void push_range(u32 a0, u32 a1) {
    if (!g_sess) { ring_push(g_wav + (size_t)a0 * 2, a1 - a0); return; }
    while (a0 < a1) {
        u32 p = a0 % g_wav_n, n = a1 - a0;
        if (n > g_wav_n - p) n = g_wav_n - p;
        ring_push(g_wav + (size_t)p * 2, n);
        a0 += n;
    }
}

static void dsp_submit(void *u, int i, s16 *d, u32 n) {
    (void)u;
    if (g_qn >= 64) { fprintf(stderr, "dsp queue overflow\n"); exit(1); }
    g_q[(g_qh + g_qn) % 64] = (QBuf){d, n, i};
    g_qn++;
    g_done[i] = 0;
}
static int dsp_done(void *u, int i) { (void)u; return g_done[i]; }
static u32 dsp_played(void *u, int i) {
    (void)u;
    return g_qn && g_q[g_qh].id == i && g_playing ? (u32)g_pos : 0;
}
static void dsp_rate(void *u, float r) { (void)u; g_rate_next = r; }

/* metrics */
static FILE *g_out;
static u64 g_out_n;
static int g_gate, g_gate_prev, g_started; /* gate as of the last pump; a stream since the gate opened */
static double g_gap_s, g_gate_s, g_play_s, g_dev_s, g_dev_max, g_dev_hist[5], g_lag_sum, g_lag_max, g_lag_n;
static u32 g_gaps, g_clicks, g_stops_gate, g_clicks_gate;
static s16 g_last[2 * 164];     /* last output frames (click check) */
static double g_gap_cur;
static u32 g_gap_hist[6];       /* gap lengths: <10, <25, <50, <100, <250, >=250 ms */
static double g_sec_gap, g_sec_lag_max, g_sec_rate_min = 9, g_sec_rate_max;
static u32 g_sec_clicks, g_sec_gaps, g_sec_hard, g_sec_soft, g_sec_stalls, g_sec_recur;
static float g_sec_dmin = 1e9f, g_sec_dmax;
static double g_sec_wall; /* simulated time at the session's last perf: line */
static double g_wall0, g_emu_s; /* effective speed: emulated seconds / wall seconds */
static u64 g_pump_tsc, g_tsc0;  /* host cycles spent in the pumps (rdtsc) */
static struct timespec g_ts0;

static void gap_end(void) {
    if (g_gap_cur <= 0) return;
    double ms = g_gap_cur * 1000.0;
    int b = ms < 10 ? 0 : ms < 25 ? 1 : ms < 50 ? 2 : ms < 100 ? 3 : ms < 250 ? 4 : 5;
    g_gap_hist[b]++;
    g_gap_cur = 0;
}

/* Audio lag: produced frames not played yet (AICA ring, unqueued chunks, DSP queue). */
static AudCtl *g_ctl;
static FILE *g_events;  /* --events: one line per stop while the gate is open */
static float *g_fspeed; /* speed of the second each frame is in */
static double g_full_s, g_full_dev, g_full_dev2, g_full_max, g_full_hist[4];
/* full-speed excursions: runs of played DSP frames in full-speed seconds with
 * the rate below 1 - x (x = 0.5%, 1%, 2%), or above 1 + 0.5% */
static const double g_exc_x[3] = {0.005, 0.01, 0.02};
static u32 g_exc_n[4];
static double g_exc_s[4], g_exc_lo = 9.0, g_exc_hi;
static u8 g_exc_in[4];
static void excursion(int full, double rate, double t) {
    for (int j = 0; j < 4; j++) {
        int in = full && (j < 3 ? rate < 1.0 - g_exc_x[j] : rate > 1.005);
        if (in && !g_exc_in[j]) g_exc_n[j]++;
        if (in) g_exc_s[j] += t;
        g_exc_in[j] = (u8)in;
    }
    if (full && rate < g_exc_lo) g_exc_lo = rate;
    if (full && rate > g_exc_hi) g_exc_hi = rate;
}
static double g_t_now;
static u32 g_f_now, g_trace0, g_trace1; /* --trace F0:F1 (with --events): every pump of those frames */
static double audio_lag(void) {
    double l = (double)((g_rw + RING + 1 - g_rr) % (RING + 1));
    for (int k = 0; k < g_qn; k++) l += g_q[(g_qh + k) % 64].n;
    l -= g_pos;
    if (g_ctl)
        for (int k = 0, i = (g_ctl->head + g_ctl->nq) % AC_CHUNKS; k < g_ctl->np; k++, i = (i + 1) % AC_CHUNKS) l += g_ctl->n[i];
    return l;
}

static int loud_tail(void) { /* a click: peak of the last 0.5 ms played above -30 dBFS (a cut, not a fade) */
    int pk = 0;
    for (int i = 2 * (164 - 16); i < 2 * 164; i++) { int v = g_last[i] < 0 ? -g_last[i] : g_last[i]; if (v > pk) pk = v; }
    return pk > 1036;
}

static double g_rate_prev = 1.0;
static int g_bin = -1;
static double g_bmin = 9, g_bmax;
static void win_dsp(int played, double fdt) {
    if ((int)g_t_now != g_bin) { /* a new second: did the rate move by 0.5% or more in the one before? */
        if (g_bin >= 0 && g_bmax - g_bmin >= 0.005)
            for (int w = 0; w < g_nwin; w++)
                if (g_f_now >= g_win[w].f0 && g_f_now < g_win[w].f1) g_win[w].sw++;
        g_bin = (int)g_t_now; g_bmin = 9; g_bmax = 0;
    }
    if (played) { if (g_rate < g_bmin) g_bmin = g_rate; if (g_rate > g_bmax) g_bmax = g_rate; }
    double dev = fabs(g_rate - 1.0), t = fdt * played / DSP_FRAME;
    for (int w = 0; w < g_nwin; w++) {
        Win *W = &g_win[w];
        if (g_f_now < W->f0 || g_f_now >= W->f1) continue;
        if (g_gate) W->gate_s += fdt;
        if (!played) continue;
        W->play_s += t;
        W->dev_s += dev * t;
        if (dev > W->dev_max) W->dev_max = dev;
        if (g_rate <= 1.0 - g_lim_lo + 0.0002) W->t_lo += t;
        if (g_rate >= 1.0 + g_lim_hi - 0.0002) W->t_hi += t;
        W->tv += fabs(g_rate - g_rate_prev);
        if (g_rate < W->rmin) W->rmin = g_rate;
        if (g_rate > W->rmax) W->rmax = g_rate;
    }
    if (played) g_rate_prev = g_rate;
}
static void win_stop(int loud) {
    for (int w = 0; w < g_nwin; w++) {
        Win *W = &g_win[w];
        if (g_f_now < W->f0 || g_f_now >= W->f1) continue;
        W->gaps++;
        if (loud) W->clicks++;
    }
}
static void win_gap(double t) {
    for (int w = 0; w < g_nwin; w++)
        if (g_f_now >= g_win[w].f0 && g_f_now < g_win[w].f1) g_win[w].gap_s += t;
}

static void dsp_frame(void) {
    s16 out[DSP_FRAME * 2];
    memset(out, 0, sizeof out);
    g_rate = g_rate_next;
    if (!g_playing && g_qn) { g_playing = 1; g_pos = 0; }
    int was = g_playing, played = 0;
    double step = 44100.0 * g_rate / DSP_HZ;
    if (g_playing) {
        for (int s = 0; s < DSP_FRAME; s++) {
            QBuf *b = &g_q[g_qh];
            u32 i0 = (u32)g_pos;
            double fr = g_pos - i0;
            const s16 *p0 = b->d + i0 * 2, *p1 = p0;
            if (i0 + 1 < b->n) p1 = p0 + 2;
            else if (g_qn > 1) p1 = g_q[(g_qh + 1) % 64].d;
            out[s * 2] = (s16)lrint(p0[0] + (p1[0] - p0[0]) * fr);
            out[s * 2 + 1] = (s16)lrint(p0[1] + (p1[1] - p0[1]) * fr);
            played++;
            g_pos += step;
            g_consumed += step;
            while (g_qn && g_pos >= g_q[g_qh].n) {
                g_pos -= g_q[g_qh].n;
                g_done[g_q[g_qh].id] = 1;
                g_qh = (g_qh + 1) % 64;
                g_qn--;
            }
            if (!g_qn) { g_playing = 0; g_pos = 0; break; }
        }
    }
    double fdt = DSP_FRAME / DSP_HZ;
    if (g_gate) g_gate_s += fdt;
    if (!played) excursion(0, 1.0, 0.0);
    win_dsp(played, fdt);
    if (played) {
        double dev = fabs(g_rate - 1.0), t = fdt * played / DSP_FRAME;
        g_play_s += t;
        g_dev_s += dev * t;
        if (dev > g_dev_max) g_dev_max = dev;
        g_dev_hist[dev < 0.005 ? 0 : dev < 0.01 ? 1 : dev < 0.02 ? 2 : dev < 0.03 ? 3 : 4] += t;
        int full = g_fspeed && g_fspeed[g_f_now] >= 0.99f;
        if (full) { /* seconds the session ran at full speed */
            g_full_s += t; g_full_dev += dev * t; g_full_dev2 += dev * dev * t;
            g_full_hist[dev < 0.001 ? 0 : dev < 0.003 ? 1 : dev < 0.01 ? 2 : 3] += t;
            if (dev > g_full_max) g_full_max = dev;
        }
        excursion(full, g_rate, t);
        if (g_rate < g_sec_rate_min) g_sec_rate_min = g_rate;
        if (g_rate > g_sec_rate_max) g_sec_rate_max = g_rate;
        double lag = audio_lag();
        g_lag_sum += lag; g_lag_n++;
        if (lag > g_lag_max) g_lag_max = lag;
        if (lag > g_sec_lag_max) g_sec_lag_max = lag;
    }
    /* last 5 ms of output for the click check */
    if (played) {
        int keep = 164 - played;
        memmove(g_last, g_last + played * 2, (size_t)keep * 4);
        memcpy(g_last + keep * 2, out, (size_t)played * 4);
    }
    if (was && !g_playing) { /* the channel stopped */
        if (g_gate && g_started) {
            g_gaps++; g_sec_gaps++;
            int loud = loud_tail();
            if (loud) { g_clicks++; g_sec_clicks++; }
            win_stop(loud);
            if (g_events)
                fprintf(g_events, "stop t %.3f frame %u loud %d state %d target %.0f depth %.1f ms dt_avg %.1f ms rate %.4f\n",
                        g_t_now, g_f_now, loud, g_ctl ? g_ctl->state : -1, g_ctl ? g_ctl->target_ms : 0.0,
                        g_ctl ? g_ctl->depth / 44.1 : 0.0, g_ctl ? g_ctl->dt_avg * 1000 : 0.0, g_rate);
        } else if (!g_gate) {
            g_stops_gate++;
            if (loud_tail()) g_clicks_gate++;
        }
    }
    if (g_gate && g_started && (!g_playing || played < DSP_FRAME)) {
        double t = fdt * (DSP_FRAME - played) / DSP_FRAME;
        g_gap_s += t; g_sec_gap += t; g_gap_cur += t;
        win_gap(t);
    } else gap_end();
    if (g_out) { fwrite(out, 4, DSP_FRAME, g_out); g_out_n += DSP_FRAME; }
}

static void wav_header(FILE *f, u32 frames, u32 rate) {
    u32 data = frames * 4, riff = 36 + data, fmt = 16, bps = rate * 4;
    u16 pcm = 1, ch = 2, align = 4, bits = 16;
    fseek(f, 0, SEEK_SET);
    fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f);
    fwrite(&fmt, 4, 1, f); fwrite(&pcm, 2, 1, f); fwrite(&ch, 2, 1, f); fwrite(&rate, 4, 1, f);
    fwrite(&bps, 4, 1, f); fwrite(&align, 2, 1, f); fwrite(&bits, 2, 1, f);
    fwrite("data", 1, 4, f); fwrite(&data, 4, 1, f);
}

/* ---- the old audio.c ---- */
static s16 g_old_mem[4][2048 * 2];
static u8 g_old_queued[4];
static int g_old_fed;
static u32 g_old_under;

static void old_pump(int play) {
    static s16 scratch[2048 * 2];
    if (!play) {
        while (ring_pop(NULL, scratch, 2048) > 0) {}
        g_old_fed = 0;
        return;
    }
    u32 queued = 0;
    for (int i = 0; i < 4; i++) {
        if (g_old_queued[i] && g_done[i]) g_old_queued[i] = 0;
        queued += g_old_queued[i];
    }
    if (g_old_fed && !queued) g_old_under++;
    for (int i = 0; i < 4; i++) {
        if (g_old_queued[i]) continue;
        u32 n = ring_pop(NULL, g_old_mem[i], 2048);
        if (!n) break;
        dsp_submit(NULL, i, g_old_mem[i], n);
        g_old_queued[i] = 1;
        g_old_fed = 1;
    }
}

int main(int argc, char **argv) {
    if (argc < 4) {
        fprintf(stderr, "usage: %s aica.wav index.txt log.txt [options] (see the source)\n", argv[0]);
        return 1;
    }
    const char *model = "new", *wav = NULL, *csv = NULL;
    double cspeed = 0;
    u32 from = 0, to = 0xFFFFFFFFu;
    AcCfg cfg;
    memset(&cfg, 0, sizeof cfg);
    ac_defaults(&cfg);
    u32 hitch_f[16], lagmax = 0, carry_a = 0, carry_n = 0;
    int nolimit = 0;
    double hitch_ms[16];
    int nh = 0;
    for (int i = 4; i < argc; i += 2) {
        const char *o = argv[i], *v = i + 1 < argc ? argv[i + 1] : "0";
        if (!strcmp(o, "--model")) model = v;
        else if (!strcmp(o, "--const")) cspeed = atof(v);
        else if (!strcmp(o, "--from")) from = (u32)atol(v);
        else if (!strcmp(o, "--to")) to = (u32)atol(v);
        else if (!strcmp(o, "--wav")) wav = v;
        else if (!strcmp(o, "--csv")) csv = v;
        else if (!strcmp(o, "--events")) g_events = fopen(v, "w");
        else if (!strcmp(o, "--trace")) { g_trace0 = (u32)atol(v); g_trace1 = strchr(v, ':') ? (u32)atol(strchr(v, ':') + 1) : g_trace0 + 1; }
        else if (!strcmp(o, "--seed")) g_rng ^= (u64)atoll(v) * 0x2545F4914F6CDD1Dull;
        else if (!strcmp(o, "--target")) cfg.target_ms = (float)atof(v);
        else if (!strcmp(o, "--max")) cfg.max_ms = (float)atof(v);
        else if (!strcmp(o, "--stretch")) cfg.stretch = (float)atof(v);
        else if (!strcmp(o, "--up")) cfg.stretch_up = (float)atof(v);
        else if (!strcmp(o, "--kp")) cfg.kp = (float)atof(v);
        else if (!strcmp(o, "--ki")) cfg.ki = (float)atof(v);
        else if (!strcmp(o, "--unwind")) cfg.unwind = (float)atof(v);
        else if (!strcmp(o, "--tau")) cfg.tau_s = (float)atof(v);
        else if (!strcmp(o, "--low")) cfg.low_ms = (float)atof(v);
        else if (!strcmp(o, "--lowp")) cfg.low_pumps = (float)atof(v);
        else if (!strcmp(o, "--fade")) cfg.fade_ms = (float)atof(v);
        else if (!strcmp(o, "--step")) cfg.step_ms = (float)atof(v);
        else if (!strcmp(o, "--slew")) cfg.slew = (float)atof(v);
        else if (!strcmp(o, "--floor")) cfg.floor_ms = (float)atof(v);
        else if (!strcmp(o, "--recur")) cfg.recur_s = (float)atof(v);
        else if (!strcmp(o, "--catchup")) cfg.catchup_s = (float)atof(v);
        else if (!strcmp(o, "--resume")) cfg.resume_ms = (float)atof(v);
        else if (!strcmp(o, "--hold")) cfg.hold_s = (float)atof(v);
        else if (!strcmp(o, "--rslew")) cfg.rate_slew = (float)atof(v);
        else if (!strcmp(o, "--refslew")) cfg.ref_slew = (float)atof(v);
        else if (!strcmp(o, "--long")) cfg.long_ms = (float)atof(v);
        else if (!strcmp(o, "--calm")) cfg.calm_s = (float)atof(v);
        else if (!strcmp(o, "--fadein")) cfg.fade_in_ms = (float)atof(v);
        else if (!strcmp(o, "--session")) load_session(v);
        else if (!strcmp(o, "--loadpost")) g_load_post = (u32)atol(v);
        else if (!strcmp(o, "--gate")) g_gate_thr = atof(v);
        else if (!strcmp(o, "--nowin")) { g_load_post = 0xFFFFFFFFu; i--; }
        else if (!strcmp(o, "--nolimit")) { nolimit = 1; i--; }
        else if (!strcmp(o, "--lag")) lagmax = (u32)atol(v);
        else if (!strcmp(o, "--hitch") && nh < 16) { hitch_f[nh] = (u32)atol(v); hitch_ms[nh++] = atof(strchr(v, ':') ? strchr(v, ':') + 1 : "0"); }
        else { fprintf(stderr, "unknown option %s\n", o); return 1; }
    }
    int old = !strcmp(model, "old");
    timespec_get(&g_ts0, TIME_UTC);
    g_tsc0 = __rdtsc();
    if (!strcmp(argv[1], "tone")) { /* a loud synthetic tone (10 s, whole cycles, so it loops): every cut is a click */
        g_wav_n = 441000;
        g_wav = malloc((size_t)g_wav_n * 4);
        for (u32 i = 0; i < g_wav_n; i++) {
            double t = (double)i / 44100.0;
            g_wav[i * 2] = (s16)(7000.0 * sin(2 * 3.14159265358979 * 220.0 * t) + 4000.0 * sin(2 * 3.14159265358979 * 557.0 * t));
            g_wav[i * 2 + 1] = (s16)(7000.0 * sin(2 * 3.14159265358979 * 330.0 * t) + 4000.0 * sin(2 * 3.14159265358979 * 441.0 * t));
        }
    } else load_wav(argv[1]);
    if (!g_sess) load_idx(argv[2]);
    load_log(argv[3]);
    if (g_sess) { /* the fields of the session: samples per field from the perf: lines' fps and speed */
        g_idx = malloc((size_t)(g_sess_n + 1) * 4);
        g_idx_n = g_sess_n;
        double acc = 0, fl = 1.0 / 59.94;
        u32 f = 0;
        for (u32 k = 0; k < g_sec_n || f < g_sess_n; k++) {
            u32 end = k < g_sec_n ? g_sec[k].frame : g_sess_n;
            if (k < g_sec_n && g_sec[k].fps > 0.5) {
                double e = g_sec[k].speed / g_sec[k].fps; /* emulated seconds per field */
                fl = e < 0.0183 ? 1.0 / 59.94 : 0.02;
            }
            for (; f < end && f < g_sess_n; f++) {
                acc += 44100.0 * fl;
                u32 n = (u32)acc;
                acc -= n;
                g_idx[f] = (f ? g_idx[f - 1] : 0) + n;
            }
            if (k >= g_sec_n) break;
        }
    }
    u32 nf = g_idx_n;
    if (to > nf) to = nf;
    g_lim_lo = cfg.stretch;
    g_lim_hi = cfg.stretch_up;
    g_work = calloc(nf, sizeof(double));
    g_excl = calloc(nf, sizeof(double));
    g_play = calloc(nf, 1);
    g_fspeed = calloc(nf, sizeof(float));

    /* schedule */
    if (g_sess) { /* the session's own gate and speed (per-second figures of the perf: lines) */
        u32 prev = 0;
        double prev_speed = 0.0;
        for (u32 k = 0; k <= g_sec_n && prev < nf; k++) {
            u32 end = k < g_sec_n ? g_sec[k].frame : nf;
            if (end > nf) end = nf;
            const Sec *s = &g_sec[k < g_sec_n ? k : g_sec_n - 1];
            for (u32 f = prev; f < end; f++) {
                /* --gate X: the gate as main.c computes it (the previous second's speed >= X) with another X */
                if (g_gate_thr > 0) g_gatef[f] = g_mixf[f] = prev_speed >= g_gate_thr;
                g_play[f] = g_gatef[f];
                g_fspeed[f] = (float)s->speed;
            }
            prev_speed = s->speed;
            prev = end;
        }
    } else if (cspeed > 0) {
        double fps = 59.94 * (cspeed < 1 ? cspeed : 1.0);
        double avg = cspeed < 1 ? (1000.0 - 1.0) / fps : 12.0;
        u32 f = 0;
        while (f < nf) {
            u32 n = (u32)(fps + rnd());
            if (f + n > nf) n = nf - f;
            /* like play3's slow stretches (frames 3436-3710 at 90%: ftmin 17.4, ftavg 18.5, ftmax 25.8) */
            second_work(f, n, avg * 0.9, avg, avg + 8.0, 1.0);
            for (u32 i = 0; i < n; i++) { g_play[f + i] = 1; g_fspeed[f + i] = (float)cspeed; }
            f += n;
        }
    } else {
        u32 prev = 0;
        double prev_speed = 0.0;
        for (u32 k = 0; k <= g_sec_n && prev < nf; k++) {
            /* second k covers frames prev .. frame-1 (perf line "frame F": F fields done) */
            u32 end = k < g_sec_n ? g_sec[k].frame : nf;
            if (end > nf) end = nf;
            const Sec *s = &g_sec[k < g_sec_n ? k : g_sec_n - 1];
            if (end > prev) second_work(prev, end - prev, s->ftmin, s->ftavg, s->ftmax, s->excl);
            for (u32 f = prev; f < end; f++) { g_play[f] = prev_speed >= 0.5; g_fspeed[f] = (float)s->speed; }
            prev_speed = s->speed;
            prev = end;
        }
    }
    for (int h = 0; h < nh; h++) if (hitch_f[h] < nf) g_work[hitch_f[h]] += hitch_ms[h];

    /* windows: 0 = the whole run, then one per load (first loading line .. next gameplay line + g_load_post fields) */
    win_add("whole run", from, to);
    if (g_load_post != 0xFFFFFFFFu) {
        int run = 0;
        u32 n0 = 0;
        char t0[56] = "";
        for (u32 i = 0; i < g_scene_n; i++) {
            const Scene *s = &g_scene[i];
            if (s->loading) {
                if (!run) { run = 1; n0 = s->frame; snprintf(t0, sizeof t0, "%s", s->text); }
            } else if (run) {
                char nm[56];
                snprintf(nm, sizeof nm, "%u-%u %.30s", n0, s->frame, t0);
                win_add(nm, n0 > 0 ? n0 - 1 : 0, s->frame + g_load_post);
                run = 0;
            }
        }
    }

    AudCtl *ctl = NULL;
    static s16 mem[AC_CHUNKS * AC_CHUNK * 2];
    if (!old) {
        AcOps ops = {NULL, ring_pop, dsp_submit, dsp_done, dsp_played, dsp_rate};
        ctl = malloc(sizeof *ctl);
        ac_init(ctl, &cfg, &ops, mem);
        g_ctl = ctl;
    }
    if (wav) { g_out = fopen(wav, "wb"); if (g_out) wav_header(g_out, 0, 32729); }
    FILE *fc = csv ? fopen(csv, "w") : NULL;
    if (fc) fprintf(fc, "t,frame,play,speed_fps,lag_ms_max,rate_min,rate_max,gap_ms,gaps,clicks,target_ms,depth_min,depth_max,hard,soft,stalls,recur,state\n");

    /* run: frame start -> work -> pump -> excluded work -> limiter */
    double now = 0, next_tick = 0, t_dsp = 0, prev_pump = 0, sec_t = 1.0;
    u64 dspn = 0;
    u32 sec_frames = 0;
    int mix = 0; /* g_aica_mix for the field being emulated */
    for (u32 f = from; f < to; f++) {
        double field_s = (g_idx[f] - (f ? g_idx[f - 1] : 0)) / 44100.0;
        if (f == from + 60) { g_wall0 = now; g_emu_s = 0; } /* effective speed after the first second */
        g_emu_s += field_s;
        if (g_sess) { now = g_st[f]; mix = f ? g_mixf[f - 1] : 0; }
        double pump_t = g_sess ? g_pt[f] : now + g_work[f] / 1000.0;
        if (g_sess && f == from) prev_pump = pump_t; /* audio_pump's first dt is 0 */
        g_f_now = f;
        while (t_dsp <= pump_t) { g_t_now = t_dsp; dsp_frame(); dspn++; t_dsp = dspn * (DSP_FRAME / DSP_HZ); }
        u32 a0 = f ? g_idx[f - 1] : 0, a1 = g_idx[f];
        if (lagmax) { /* the worker has not produced the last k frames of this field yet: they come with the next */
            if (carry_n) { push_range(carry_a, carry_a + carry_n); carry_n = 0; }
            if (mix && (g_sess || a1 <= g_wav_n)) {
                u32 k = (u32)(rnd() * (lagmax + 1));
                if (k > a1 - a0) k = a1 - a0;
                push_range(a0, a1 - k);
                carry_a = a1 - k;
                carry_n = k;
            }
        } else if (mix && (g_sess || a1 <= g_wav_n)) push_range(a0, a1);
        int play = g_play[f];
        g_gate_prev = g_gate;
        g_gate = play;
        u64 c0 = __rdtsc();
        if (old) { old_pump(play); g_pump_tsc += __rdtsc() - c0; }
        else {
            int st0 = ctl->state;
            u32 h0 = ctl->st.hard, s0 = ctl->st.soft, k0 = ctl->st.steps, r0 = ctl->st.recur, p0 = ctl->st.kept;
            float fs0 = ctl->fs_prev, since0 = ctl->since_stall;
            u32 q0 = ctl->st.restarts, a0r = ctl->st.raised, d0 = ctl->st.drops;
            ac_pump(ctl, play, (float)(pump_t - prev_pump), (float)(pump_t - now));
            g_pump_tsc += __rdtsc() - c0;
            for (int w = 0; w < g_nwin; w++) {
                Win *W = &g_win[w];
                if (f < W->f0 || f >= W->f1) continue;
                W->hard += ctl->st.hard - h0; W->soft += ctl->st.soft - s0; W->restarts += ctl->st.restarts - q0;
                W->raised += ctl->st.raised - a0r; W->steps += ctl->st.steps - k0; W->recur += ctl->st.recur - r0;
                W->drops += ctl->st.drops - d0;
                if (st0 == AC_PLAY && ctl->state != AC_PLAY) W->fades++;
            }
            if (ctl->state != AC_STOPPED) {
                float dm = (float)ctl->depth / 44.1f;
                if (dm < g_sec_dmin) g_sec_dmin = dm;
                if (dm > g_sec_dmax) g_sec_dmax = dm;
            }
            g_sec_hard += ctl->st.hard - h0; g_sec_soft += ctl->st.soft - s0; g_sec_stalls += ctl->st.steps - k0;
            g_sec_recur += ctl->st.recur - r0;
            if (g_events && f >= g_trace0 && f < g_trace1)
                fprintf(g_events, "trace t %.3f frame %u dt %.1f depth %.1f ms e %.4f integ %.4f rate %.4f target %.0f ref %.1f\n",
                        pump_t, f, (pump_t - prev_pump) * 1000, ctl->depth / 44.1, ctl->e, ctl->integ, ctl->ratio, ctl->target_ms,
                        ctl->ref / 44.1);
            if (g_events && ctl->st.steps != k0)
                fprintf(g_events, "stall t %.3f frame %u dt %.1f ms fs %.1f -> %.1f ms since %.1f s%s%s ref %.1f target %.0f\n",
                        pump_t, f, (pump_t - prev_pump) * 1000, fs0 / 44.1, ctl->fs_prev / 44.1, since0 > 1e6f ? -1.0 : since0,
                        ctl->st.recur != r0 ? " recurs" : "", ctl->st.kept != p0 ? " kept" : "", ctl->ref / 44.1, ctl->target_ms);
            if (g_events && (ctl->st.hard != h0 || ctl->st.soft != s0 || ctl->state != st0))
                fprintf(g_events, "pump t %.3f frame %u dt %.1f ms state %d->%d hard %u soft %u depth %.1f ms target %.0f rate %.4f\n",
                        pump_t, f, (pump_t - prev_pump) * 1000, st0, ctl->state, ctl->st.hard - h0, ctl->st.soft - s0,
                        ctl->depth / 44.1, ctl->target_ms, ctl->ratio);
        }
        if (play && !g_gate_prev) g_started = 0;
        if (play && g_qn) g_started = 1;
        if (!play) g_started = 0;
        prev_pump = pump_t;
        mix = play;
        if (g_sess) now = g_te[f]; /* the session's own timing (its limiter already ran) */
        else {
            now = pump_t + g_excl[f] / 1000.0;
            /* main.c's limiter */
            if (nolimit || !next_tick || now > next_tick + 4 * field_s) next_tick = now;
            else next_tick += field_s;
            if (now < next_tick) now = next_tick;
        }
        sec_frames++;
        if (g_sec_n && f + 1 == g_sec[g_sec_n - 1].frame) g_sec_wall = now;
        while (now >= sec_t) {
            if (fc) fprintf(fc, "%.0f,%u,%d,%u,%.1f,%.4f,%.4f,%.1f,%u,%u,%.0f,%.0f,%.0f,%u,%u,%u,%u,%d\n", sec_t, f, play, sec_frames,
                            g_sec_lag_max / 44.1, g_sec_rate_max ? g_sec_rate_min : 1.0, g_sec_rate_max ? g_sec_rate_max : 1.0,
                            g_sec_gap * 1000, g_sec_gaps, g_sec_clicks, ctl ? ctl->target_ms : 0.0,
                            g_sec_dmax > 0 ? g_sec_dmin : 0.0, g_sec_dmax, g_sec_hard, g_sec_soft, g_sec_stalls, g_sec_recur,
                            ctl ? ctl->state : -1);
            g_sec_gap = g_sec_lag_max = g_sec_rate_max = 0; g_sec_rate_min = 9; g_sec_gaps = g_sec_clicks = 0;
            g_sec_dmin = 1e9f; g_sec_dmax = 0; g_sec_hard = g_sec_soft = g_sec_stalls = g_sec_recur = 0;
            sec_frames = 0;
            sec_t += 1.0;
        }
    }
    gap_end();
    if (g_out) { wav_header(g_out, (u32)g_out_n, 32729); fclose(g_out); }
    if (fc) fclose(fc);

    double gate_min = g_gate_s / 60.0;
    printf("model %s%s frames %u-%u wall %.1f s, gate open %.1f s, playing %.1f s\n", model,
           cspeed > 0 ? " (constant speed)" : "", from, to, now, g_gate_s, g_play_s);
    if (cspeed > 0) printf("const speed %.2f, effective %.4f\n", cspeed, g_emu_s / (now - g_wall0));
    else if (from == 0 && to == nf && g_sec_n > 1) /* the synthetic timing against the session's clock */
        printf("session: frame %u at %.1f s in the log, %.1f s simulated\n", g_sec[g_sec_n - 1].frame,
               g_sec[g_sec_n - 1].t - g_sec[0].t + g_sec[0].frame / g_sec[0].fps, g_sec_wall);
    if (!old)
        printf("cfg target %.0f ms max %.0f stretch -%.3f/+%.3f kp %.3f ki %.3f tau %.2f low %.0f ms / %.2f pumps fade %.0f"
               " step %.0f ms slew %.4f floor %.0f ms recur %.1f s catchup %.2f s resume %.0f ms hold %.1f s rate slew %.4f/s"
               " ref slew %.4f long %.0f ms calm %.2f s fade-in %.0f ms%s\n", cfg.target_ms, cfg.max_ms, cfg.stretch,
               cfg.stretch_up, cfg.kp, cfg.ki, cfg.tau_s, cfg.low_ms, cfg.low_pumps, cfg.fade_ms, cfg.step_ms, cfg.slew, cfg.floor_ms,
               cfg.recur_s, cfg.catchup_s, cfg.resume_ms, cfg.hold_s, cfg.rate_slew, cfg.ref_slew, cfg.long_ms, cfg.calm_s, cfg.fade_in_ms, nolimit ? " (no frame limiter)" : "");
    printf("gaps %u (%.1f per gate-open minute), gap time %.0f ms (%.2f%% of gate-open time), clicks %u\n", g_gaps,
           gate_min > 0 ? g_gaps / gate_min : 0.0, g_gap_s * 1000.0, g_gate_s > 0 ? 100.0 * g_gap_s / g_gate_s : 0.0, g_clicks);
    printf("gap lengths: <10ms %u, 10-25 %u, 25-50 %u, 50-100 %u, 100-250 %u, >=250 %u\n", g_gap_hist[0], g_gap_hist[1],
           g_gap_hist[2], g_gap_hist[3], g_gap_hist[4], g_gap_hist[5]);
    printf("gate-closed stops %u (clicks %u); AICA ring drops %llu\n", g_stops_gate, g_clicks_gate, (unsigned long long)g_ring_drops);
    printf("pitch: mean |rate-1| %.3f%%, max %.2f%%; time at <0.5%% %.1f%%, 0.5-1%% %.1f%%, 1-2%% %.1f%%, 2-3%% %.1f%%, >=3%% %.1f%%\n",
           g_play_s > 0 ? 100.0 * g_dev_s / g_play_s : 0.0, 100.0 * g_dev_max, 100 * g_dev_hist[0] / (g_play_s + 1e-9),
           100 * g_dev_hist[1] / (g_play_s + 1e-9), 100 * g_dev_hist[2] / (g_play_s + 1e-9), 100 * g_dev_hist[3] / (g_play_s + 1e-9),
           100 * g_dev_hist[4] / (g_play_s + 1e-9));
    if (g_full_s > 0)
        printf("pitch in full-speed seconds (%.0f s): mean |rate-1| %.3f%%, rms %.3f%%, max %.2f%%; time at <0.1%% %.1f%%,"
               " 0.1-0.3%% %.1f%%, 0.3-1%% %.1f%%, >=1%% %.1f%%\n", g_full_s, 100.0 * g_full_dev / g_full_s,
               100.0 * sqrt(g_full_dev2 / g_full_s), 100.0 * g_full_max, 100 * g_full_hist[0] / g_full_s,
               100 * g_full_hist[1] / g_full_s, 100 * g_full_hist[2] / g_full_s, 100 * g_full_hist[3] / g_full_s);
    if (g_full_s > 0)
        printf("full-speed excursions: below -0.5%% %u (%.1f s), below -1%% %u (%.1f s), below -2%% %u (%.1f s);"
               " above +0.5%% %u (%.1f s); rate %.4f-%.4f\n", g_exc_n[0], g_exc_s[0], g_exc_n[1], g_exc_s[1], g_exc_n[2],
               g_exc_s[2], g_exc_n[3], g_exc_s[3], g_exc_lo, g_exc_hi);
    printf("audio lag (produced, not yet played): mean %.1f ms, max %.1f ms\n", g_lag_n ? g_lag_sum / g_lag_n / 44.1 : 0.0,
           g_lag_max / 44.1);
    if (g_nwin > 1) {
        /* per load window: gaps = the channel ran dry while the gate was open (clk: of them cuts, not fades), hard/soft
         * underruns, fades = streams the controller ended, rst = restarts (fade-ins), lo/hi = seconds at the slow/fast
         * limit, tv = total variation of the playback rate (sum of |change|, in %; a steady rate has little) */
        printf("load windows (first loading line of a load to %u fields after its gameplay line; 0-based fields):\n", g_load_post);
        printf("  %-40s %4s %3s %6s %4s %4s %4s %3s %5s %5s %5s %5s %5s %4s %6s %-13s %5s %6s\n", "window", "gaps", "clk", "gap_ms",
               "hard", "soft", "fade", "rst", "raise", "stall", "recur", "lo_s", "hi_s", "wob", "dev%", "rate min-max", "tv%", "max%");
        Win tot[3];
        memset(tot, 0, sizeof tot);
        for (int w = 0; w < g_nwin; w++) {
            Win *W = &g_win[w];
            if (w == 0) { W->gaps = g_gaps; W->clicks = g_clicks; W->gap_s = g_gap_s; } /* the whole run: gaps counted outside the windows */
            if (w) printf("  %-40.40s %4u %3u %6.0f %4u %4u %4u %3u %5u %5u %5u %5.1f %5.1f %4u %6.3f %.4f-%.4f %5.1f %6.2f\n", W->name, W->gaps,
                   W->clicks, W->gap_s * 1000, W->hard, W->soft, W->fades, W->restarts, W->raised, W->steps, W->recur, W->t_lo,
                   W->t_hi, W->sw, W->play_s > 0 ? 100.0 * W->dev_s / W->play_s : 0.0, W->rmax ? W->rmin : 1.0, W->rmax ? W->rmax : 1.0,
                   100.0 * W->tv, 100.0 * W->dev_max);
            for (int k = 0; k < 3; k++) {
                if (k == 0 && w != 0) continue; /* tot[0]: the whole run */
                if (k == 2 && w <= 1) continue; /* tot[2]: loads 2.., the first window is the boot */
                if (k == 1 && w == 0) continue; /* tot[1]: all load windows */
                Win *T = &tot[k];
                T->gaps += W->gaps; T->clicks += W->clicks; T->gap_s += W->gap_s; T->hard += W->hard; T->soft += W->soft;
                T->fades += W->fades; T->restarts += W->restarts; T->raised += W->raised; T->steps += W->steps;
                T->recur += W->recur; T->t_lo += W->t_lo; T->t_hi += W->t_hi; T->play_s += W->play_s; T->dev_s += W->dev_s;
                T->tv += W->tv; T->sw += W->sw; if (W->dev_max > T->dev_max) T->dev_max = W->dev_max;
            }
        }
        static const char *tn[3] = {"whole session", "total, all load windows", "total, loads 2.. (windows overlap)"};
        for (int k = 0; k < 3; k++) {
            Win *T = &tot[k];
            printf("  %-40s %4u %3u %6.0f %4u %4u %4u %3u %5u %5u %5u %5.1f %5.1f %4u %6.3f %-13s %5.1f %6.2f\n", tn[k], T->gaps, T->clicks,
                   T->gap_s * 1000, T->hard, T->soft, T->fades, T->restarts, T->raised, T->steps, T->recur, T->t_lo, T->t_hi, T->sw,
                   T->play_s > 0 ? 100.0 * T->dev_s / T->play_s : 0.0, "", 100.0 * T->tv, 100.0 * T->dev_max);
        }
    }
    {
        struct timespec ts1;
        timespec_get(&ts1, TIME_UTC);
        double secs = (double)(ts1.tv_sec - g_ts0.tv_sec) + (ts1.tv_nsec - g_ts0.tv_nsec) * 1e-9;
        double hz = (double)(__rdtsc() - g_tsc0) / secs, n = (double)(to - from);
        printf("pump cost on this PC: %.0f ns per pump, %.1f us per emulated second (TSC %.2f GHz)\n",
               g_pump_tsc / hz / n * 1e9, g_pump_tsc / hz / n * 59.94 * 1e6, hz / 1e9);
    }
    if (old) printf("old audio.c underrun counter: %u\n", g_old_under);
    else {
        AcStats s;
        ac_stats(ctl, &s, 0);
        printf("ctl: pumps %u hard %u soft %u restarts %u raised %u drops %u (%llu frames) stalls %u (recurring %u, kept %u)"
               " discarded %llu, depth %.1f-%.1f ms\n", s.pumps, s.hard, s.soft, s.restarts, s.raised, s.drops,
               (unsigned long long)s.dropped, s.steps, s.recur, s.kept, (unsigned long long)s.discarded, s.depth_min_ms,
               s.depth_max_ms);
    }
    return 0;
}

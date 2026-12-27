/* Check of the sound's way out of the game and back into it: HOME, a closed lid, the Menu (source/platform/3ds/audio.c,
 * "Quiet"; config audio_quiet), run on the PC. Host only, no game data.
 *
 * audio_quiet_frag.inc is the real-time clock's code of audio.c, and aica_worker_frag.inc the sound worker's loop of
 * source/core/sound/aica.c, both cut out unchanged by tests/cut_functions.py. They run here against models of
 *   - the DSP: it takes 216 frames of its queue 204.5 times a second, a frame ahead of what it plays, out of the memory as
 *     the last cache flush left it; tells its position and what it has finished a frame late; and, stopped and started
 *     again, goes on at the very sample where it stood
 *   - the console: HOME (the hook; then the DSP stops; at the way back the hook, then the DSP goes on) and the lid (the
 *     DSP stops first, the hook comes up to two fields later; the DSP goes on first), with the worker frozen meanwhile or not
 *   - the game: signs of life while it runs, and its music: a ring of 0.19 s that it fills half by half as it is played
 *   - the sound side: a soft chord, so that any step in what is heard that is larger than the chord's own is a crack.
 *
 * Thousands of cases with a fixed seed: every time of every step is drawn anew. In each of them, with audio_quiet=1: no
 * crack on the way out (but the one of the console's own stop, with the lid) and none on the way back, nothing that was
 * queued before is heard after it, the sound side stands still meanwhile, so no music is lost, all is silent 60 ms after
 * HOME or the lid at the latest, and afterwards the queue is at its usual depth without a rush and without an underrun. The
 * same cases with audio_quiet=0 must show the crack, the old sound and the lost music, or the models could not tell.
 * Then the sound's clock while nothing is mixed (config mix=0, and mixing that goes off and on again): only what is queued
 * paces it, so the samples that were not mixed must be queued as silence. Ten seconds make ten seconds of sound.
 * tests/run.sh also builds copies with a part of the code taken out; each must fail.
 * usage: audio_quiet [CASES]     of each kind, 200 if not given. Exit code: 1 if any check failed. */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/types.h"
#include "core/sound/aica.h"
#include "platform/3ds/audio_ctl.h" /* AC_CHUNKS, AC_CHUNK */
#include "platform/3ds/audio_limit.h"

/* ---- the console's calls ---- */
typedef struct { s16 *data_vaddr; u32 nsamples; bool looping; u8 status; u64 start; } ndspWaveBuf;
enum { NDSP_WBUF_FREE, NDSP_WBUF_QUEUED, NDSP_WBUF_PLAYING, NDSP_WBUF_DONE };
#define SYSCLOCK_ARM11 268111856
#define LOG_ALWAYS 0
static struct { int audio_ms, audio_quiet, log; } g_cfg = {0, 1, 0};
static ndspWaveBuf g_wbuf[AC_CHUNKS];
static s16 g_cpu_mem[AC_CHUNKS * AC_CHUNK * 2], g_dsp_mem[AC_CHUNKS * AC_CHUNK * 2]; /* as the CPU and as the DSP sees it */
static s16 *g_abuf = g_cpu_mem;
static AlLimiter g_lim;
static int g_rt = 1;
static u64 g_now; /* us */
static u64 svcGetSystemTick(void) { return (u64)((double)g_now * (SYSCLOCK_ARM11 / 1e6)); }
static void advance(u32 us);
static void svcSleepThread(s64 ns) { advance((u32)(ns / 1000)); }

static void DSP_FlushDataCache(const void *p, u32 n) {
    const size_t at = (size_t)((const s16 *)p - g_cpu_mem);
    memcpy(g_dsp_mem + at, p, n);
}

/* ---- the DSP ---- */
#define DSP_US 4889
#define DSP_N 216
static ndspWaveBuf *g_dq[256];   /* all pieces not finished yet, oldest first */
static int g_dn;
static u64 g_added, g_fetched;   /* frames of the queue so far: put in, taken */
static u64 g_told;               /* the position it told last: a frame old, of what is played */
static u64 g_played;             /* played at the last frame's start */
static s16 g_pipe[DSP_N][2];     /* taken, played with the next frame */
static u32 g_pipe_n;
static int g_dsp_on;
static u64 g_dsp_next;
static s16 (*g_out)[2];          /* what is heard, and what of the queue it is (~0: nothing) */
static u64 *g_out_at;
static u32 g_nout, g_cap;
static void hear(s16 l, s16 r, u64 at) {
    if (g_nout == g_cap) {
        g_cap = g_cap ? g_cap * 2 : 1u << 18;
        g_out = realloc(g_out, g_cap * sizeof *g_out);
        g_out_at = realloc(g_out_at, g_cap * sizeof *g_out_at);
        if (!g_out || !g_out_at) { printf("audio_quiet: FAIL: no memory\n"); exit(1); }
    }
    g_out[g_nout][0] = l, g_out[g_nout][1] = r;
    g_out_at[g_nout++] = at;
}
static void dsp_tell(void) {
    for (int i = 0; i < g_dn; i++) {
        ndspWaveBuf *b = g_dq[i];
        b->status = g_told >= b->start + b->nsamples ? NDSP_WBUF_DONE : g_told >= b->start && g_dsp_on ? NDSP_WBUF_PLAYING
                    : g_told > b->start ? NDSP_WBUF_PLAYING : b->status;
    }
    while (g_dn && g_dq[0]->status == NDSP_WBUF_DONE) memmove(g_dq, g_dq + 1, (size_t)--g_dn * sizeof *g_dq);
}
static void dsp_frame(void) {
    for (u32 k = 0; k < DSP_N; k++) {
        if (k < g_pipe_n) hear(g_pipe[k][0], g_pipe[k][1], g_fetched - g_pipe_n + k);
        else hear(0, 0, ~0ull);
    }
    g_told = g_played;
    g_played = g_fetched;
    g_pipe_n = 0;
    for (int i = 0; i < g_dn && g_pipe_n < DSP_N; i++) {
        const ndspWaveBuf *b = g_dq[i];
        const s16 *m = g_dsp_mem + (b->data_vaddr - g_cpu_mem);
        while (g_pipe_n < DSP_N && g_fetched >= b->start && g_fetched < b->start + b->nsamples) {
            const u32 k = (u32)(g_fetched - b->start);
            g_pipe[g_pipe_n][0] = m[k * 2], g_pipe[g_pipe_n][1] = m[k * 2 + 1];
            g_pipe_n++;
            g_fetched++;
        }
    }
    dsp_tell();
}
static void dsp_stop(void) {
    g_dsp_on = 0;
    g_fetched -= g_pipe_n; /* its own memory is lost: it goes on with the next sample it would have played */
    g_pipe_n = 0;
    g_played = g_fetched;
    for (int k = 0; k < 64; k++) hear(0, 0, ~0ull);
}
static void dsp_start(void) {
    g_dsp_on = 1;
    g_dsp_next = g_now + DSP_US;
}
static u32 ndspChnGetSamplePos(int c) {
    (void)c;
    return g_dn && g_told >= g_dq[0]->start ? (u32)(g_told - g_dq[0]->start) : 0;
}
static u64 g_new_at;    /* the first piece with sound in it that was queued after the way back */
static int g_new_wanted;
static void ndspChnWaveBufAdd(int c, ndspWaveBuf *b) {
    (void)c;
    b->start = g_added;
    b->status = NDSP_WBUF_QUEUED;
    g_added += b->nsamples;
    g_dq[g_dn++] = b;
    if (g_new_wanted) {
        for (u32 k = 0; k < b->nsamples * 2; k++)
            if (b->data_vaddr[k]) { g_new_at = b->start; g_new_wanted = 0; break; }
    }
}

/* ---- the sound side and the game's music ---- */
static u32 g_rt_stall_ticks;
static u32 (*g_rt_ticks)(void);
static volatile u32 g_worker_state;
AicaRtWorkerStats g_aica_rt_wstats;
#define RING 8192
static u64 g_made, g_filled;  /* frames made; filled by the game */
static u32 g_dry;             /* made of a part of the ring that the game had not filled */
static u32 g_beats, g_pending;
static int g_unmixed;         /* nothing is mixed: the sound side makes its samples and hands out none (g_aica_mix 0) */
static int g_game, g_quit;
static s16 g_mix[2048][2];
static u32 g_seed = 1;
static u32 rnd(u32 n) { /* 0 to n - 1 */
    g_seed = g_seed * 1664525u + 1013904223u;
    return (u32)(((u64)(g_seed >> 1) * n) >> 31);
}
static s16 g_chord[44100][2]; /* whole numbers of Hz: a second of it, again and again */
static void chord(void) {
    for (int k = 0; k < 44100; k++) {
        const double t = 2.0 * 3.14159265358979323846 * k / 44100.0;
        g_chord[k][0] = (s16)lrint(5000.0 * sin(110.0 * t) + 3000.0 * sin(173.0 * t + 1.0));
        g_chord[k][1] = (s16)lrint(5000.0 * sin(110.0 * t + 2.0) + 3000.0 * sin(173.0 * t + 0.5));
    }
}
u32 aica_rt_produce(u32 n) {
    advance((rnd(40) ? 1500 + rnd(3500) : 8000 + rnd(8000)) * n / 512); /* the time a piece takes, and a stall now and then */
    for (u32 k = 0; k < n; k++, g_made++) {
        memcpy(g_mix[k], g_chord[g_made % 44100], 4);
        if (g_made >= g_filled) g_dry++;
    }
    g_pending = g_unmixed == 2 ? n / 2 : g_unmixed ? 0 : n; /* (2: it was switched in the middle of this piece) */
    return n;
}
u32 aica_pop_audio(s16 *out, u32 max) {
    const u32 n = g_pending < max ? g_pending : max;
    memcpy(out, g_mix, n * 4);
    g_pending = 0;
    return n;
}
void aica_rt_service(void) {}
int aica_rt_quit(void) { return g_quit; }
u32 aica_rt_beat(void) { return g_beats; }

#include "aica_worker_frag.inc"
#include "audio_quiet_frag.inc"

/* ---- the main thread ---- */
enum { AWAY = 1, PAGE = 2 }; /* hw.h AUDIO_QUIET_* */
enum { K_HOME, K_LID, K_MENU, K_LATE, K_BOTH, K_LOAD, K_N, K_UNMIXED = K_N, K_ON_OFF };
static const char *const k_name[] = {"HOME", "lid", "Menu", "Menu, the game goes on late", "HOME in the Menu",
                                     "HOME while a disc load holds the sound", "nothing is mixed", "mixing goes off and on"};
static int g_kind, g_at, g_frozen;
static u64 g_until;
static u32 g_i_left, g_i_stop, g_i_go; /* g_nout: when the game was left, at the console's own stop, at the way back */
static u64 g_made_left, g_made_first, g_t_asked;
static u32 g_silent_us; /* from HOME or the lid to silence */
static int g_ended, g_turns;
#define SLEEP(us) do { g_until = g_now + (us); g_at = __LINE__; return; case __LINE__:; } while (0)
#define UNTIL(c) do { g_at = __LINE__; case __LINE__: if (!(c)) return; } while (0)
static void leave(u32 why) {
    if (!g_i_left) { g_i_left = g_nout; g_made_left = g_made; }
    audio_quiet(why, 1);
    g_t_asked = g_now;
    g_silent_us = 0;
}
static void go_on(void) { /* the game's first sign of life after it */
    g_game = 1;
    g_made_first = g_made;
}
static void main_step(void) {
    if (g_now < g_until) return;
    switch (g_at) {
    case 0:
        if (g_kind >= K_N) {
            for (g_turns = 0; g_turns < 10; g_turns++) {
                if (g_kind == K_ON_OFF && g_turns) { g_unmixed = 2; SLEEP(rnd(20000)); g_unmixed = g_turns & 1; }
                SLEEP(1000000);
            }
            g_quit = g_ended = 1;
            SLEEP(1000000000);
        }
        SLEEP(300000 + rnd(200000)); /* the game plays */
        if (g_kind == K_LOAD) { /* nothing passes for a while, and then HOME comes in the load */
            g_game = 0;
            SLEEP(100000 + rnd(600000));
        }
        if (g_kind == K_LID) {
            dsp_stop();
            g_i_stop = g_nout;
            SLEEP(rnd(33000));
        }
        g_game = 0;
        SLEEP(rnd(3000));
        leave(g_kind == K_MENU || g_kind == K_LATE || g_kind == K_BOTH ? PAGE : AWAY);
        if (g_kind == K_MENU || g_kind == K_LATE) {
            SLEEP(rnd(3) ? 30000 + rnd(400000) : 1000000 + rnd(1000000));
        } else {
            if (g_kind == K_BOTH) {
                SLEEP(rnd(2) ? rnd(60000) : 200000 + rnd(400000));
                leave(AWAY);
            }
            if (g_kind != K_LID) SLEEP(rnd(2) ? 1000 + rnd(3000) : rnd(60000)); /* a save, the log */
            UNTIL(audio_quiet_done() || g_now - g_t_asked >= 100000);
            if (g_kind != K_LID) {
                SLEEP(3000 + rnd(30000));
                dsp_stop();
                g_i_stop = g_nout;
            }
            if (rnd(2)) { g_frozen = 1; SLEEP(500000 + rnd(3000000)); g_frozen = 0; } /* the console stops the threads too */
            else SLEEP(500000 + rnd(1500000));
            if (g_kind == K_LID) { g_i_go = g_nout; dsp_start(); SLEEP(rnd(20000)); }
            audio_quiet(AWAY, 0);
            if (g_kind != K_LID) { SLEEP(1000 + rnd(15000)); g_i_go = g_nout; dsp_start(); }
            if (g_kind == K_BOTH) SLEEP(50000 + rnd(500000));
        }
        audio_quiet(PAGE, 0);
        if (g_kind == K_MENU || g_kind == K_LATE || g_kind == K_BOTH) g_i_go = g_nout; /* the way back is here */
        g_new_wanted = 1;
        SLEEP(g_kind == K_LATE ? 60000 + rnd(400000) : 1000 + rnd(50000));
        go_on();
        SLEEP(500000);
        g_quit = g_ended = 1;
        SLEEP(1000000000);
    }
}
static void step100(void) {
    static u32 field;
    g_now += 100;
    if (g_game) {
        g_beats++;
        if (++field >= 167) { field = 0; g_filled = g_made / (RING / 2) * (RING / 2) + RING; } /* the half that was played, once a field */
    }
    if (g_i_left && !g_silent_us && audio_quiet_done()) g_silent_us = (u32)(g_now - g_t_asked);
    if (g_dsp_on && g_now >= g_dsp_next) { g_dsp_next += DSP_US; dsp_frame(); }
    main_step();
}
static void advance(u32 us) {
    for (u32 t = 0; t < us || g_frozen; t += 100) step100();
}

/* ---- the cases ---- */
static int g_fail;
#define CHECK(c, ...)                                                                                                 \
    do {                                                                                                              \
        if (!(c) && g_fail++ < 12) { printf("FAIL %s, case %d: ", k_name[g_kind], n); printf(__VA_ARGS__); printf("\n"); } \
    } while (0)
static int step_max(u32 from, u32 to) {
    int m = 0;
    for (u32 k = from ? from : 1; k < to; k++)
        for (int c = 0; c < 2; c++) {
            const int d = abs(g_out[k][c] - g_out[k - 1][c]);
            if (d > m) m = d;
        }
    return m;
}
typedef struct { int cracks, old, dry, step, silent_us; } Seen;
static void one(int kind, int n, u32 seed, int quiet, int own, Seen *s) {
    /* everything new */
    memset(g_wbuf, 0, sizeof g_wbuf);
    memset(g_cpu_mem, 0, sizeof g_cpu_mem);
    memset(g_dsp_mem, 0, sizeof g_dsp_mem);
    al_init(&g_lim, 6);
    g_rt_head = g_rt_nq = g_rt_playing = 0;
    g_rt_fade = g_rt_fade_len = 0;
    g_rt_under = g_rt_late = 0;
    g_quiet = Q_NO;
    g_quiet_why = g_quiet_req = g_quiet_ack = 0;
    g_dn = 0;
    g_added = g_fetched = g_told = g_played = 0;
    g_pipe_n = g_nout = 0;
    g_made = g_dry = 0;
    g_filled = RING;
    g_beats = g_pending = 0;
    g_quit = g_ended = g_frozen = 0;
    g_i_left = g_i_stop = g_i_go = g_silent_us = 0;
    g_new_wanted = 0;
    g_new_at = ~0ull;
    g_at = 0;
    g_until = 0;
    g_kind = kind;
    g_seed = seed;
    g_cfg.audio_quiet = quiet;
    g_game = 1;
    g_unmixed = kind == K_UNMIXED;
    const u64 t0 = g_now;
    dsp_start();
    audio_rt_run(250);
    if (kind >= K_N) { /* the clock: as much sound as time, and what is queued ahead */
        const double s1 = (double)(g_now - t0) / 1e6, made = (double)g_made / 44100.0;
        CHECK(g_ended, "it did not end");
        CHECK(made > s1 - 0.2 && made < s1 + 0.2, "%.1f s of sound made in %.1f s", made, s1);
        CHECK(!g_rt_under, "%u underruns", g_rt_under);
        return;
    }
    /* what was heard */
    const int out = step_max(g_i_left, kind == K_LID ? g_i_left : g_i_stop ? g_i_stop : g_i_go);
    const int back = step_max(g_i_go, g_nout), limit = own + 160; /* the fades' own slope */
    int old = 0;
    for (u32 k = g_i_go; k < g_nout && (g_out_at[k] == ~0ull || g_out_at[k] < g_new_at); k++)
        if (g_out[k][0] || g_out[k][1]) old++;
    const u32 meanwhile = (u32)(g_made_first - g_made_left);
    if (back > limit) s->cracks++;
    if (back > s->step) s->step = back;
    if (out > s->step) s->step = out;
    if (old) s->old++;
    if (g_dry) s->dry++;
    const int waits = kind != K_MENU && kind != K_LATE;
    if (waits && (int)g_silent_us > s->silent_us) s->silent_us = (int)g_silent_us;
    if (!quiet) return;
    CHECK(g_ended, "it did not end");
    CHECK(out <= limit, "a crack on the way out: a step of %d (the chord's own %d)", out, own);
    CHECK(back <= limit, "a crack on the way back: a step of %d (the chord's own %d)", back, own);
    CHECK(!old, "%d frames of what was queued before are heard after the way back", old);
    CHECK(g_new_at != ~0ull, "no sound after the way back");
    CHECK(kind == K_LOAD || !g_dry, "%u frames of music lost", g_dry); /* (a load: the sound side runs on until its hold) */
    CHECK(meanwhile <= 512 + 128, "the sound side ran on for %u frames without the game", meanwhile);
    CHECK(!waits || (g_silent_us && g_silent_us <= 60000), "HOME or the lid waited %.1f ms (0: until the limit)", g_silent_us / 1000.0);
    CHECK(!g_rt_under, "%u underruns", g_rt_under);
    CHECK(g_made - g_made_first <= 500 * 442 / 10 + 1024, "%u frames made in the 500 ms after the way back: a rush",
          (u32)(g_made - g_made_first));
}

int main(int argc, char **argv) {
    const int cases = argc > 1 ? atoi(argv[1]) : 200;
    AlLimiter l;
    al_init(&l, 6);
    chord();
    int own = 0; /* the chord's own largest step, after the gain */
    for (int k = 0; k < 44100; k++)
        for (int c = 0; c < 2; c++) {
            const int d = abs(al_sample(&l, g_chord[(k + 1) % 44100][c]) - al_sample(&l, g_chord[k][c]));
            if (d > own) own = d;
        }
    Seen on = {0}, off[K_N] = {{0}};
    for (int kind = 0; kind < K_N; kind++)
        for (int n = 0; n < cases; n++) {
            const u32 seed = (u32)(kind * 100003 + n * 7919 + 1);
            one(kind, n, seed, 1, own, &on);
            if (n < 40 && argc < 2) one(kind, n, seed, 0, own, &off[kind]);
        }
    for (int kind = K_UNMIXED; kind <= K_ON_OFF; kind++)
        for (int n = 0; n < 5; n++) one(kind, n, (u32)(n * 7919 + 1), 1, own, &on);
    /* the old way: the models can tell */
    for (int kind = 0; kind < K_N && argc < 2; kind++)
        printf("%s: with audio_quiet=0 of 40 cases a crack on the way back in %d, old sound in %d, music lost in %d; largest step %d\n",
               k_name[kind], off[kind].cracks, off[kind].old, off[kind].dry, off[kind].step);
    if (argc < 2 && (off[K_HOME].cracks < 20 || off[K_LID].cracks < 20 || off[K_HOME].old < 36 || off[K_MENU].dry < 20)) {
        printf("FAIL: the cases with audio_quiet=0 do not show the crack, the old sound or the lost music\n");
        g_fail++;
    }
    if (g_fail) {
        printf("audio_quiet: FAIL: %d checks\n", g_fail);
        return 1;
    }
    printf("audio_quiet: %d ways out and back (HOME, lid, Menu): largest step %d (the chord's own %d), nothing old heard, no music "
           "lost, silent %.0f ms after HOME or the lid at most; with audio_quiet=0 a crack out of HOME in %d of 40, steps up to %d; without mixing the clock keeps time\n",
           cases * K_N, on.step, own, on.silent_us / 1000.0, off[K_HOME].cracks, off[K_HOME].step);
    return 0;
}

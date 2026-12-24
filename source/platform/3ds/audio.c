/* 3DS audio output: streams the AICA mix (44.1 kHz stereo PCM16) through ndsp.
 *
 * audio_ctl.c decides what is queued when and at which playback rate (a
 * target depth held by rate control, fades instead of hard gaps; see
 * audio_ctl.h). This file is its ndsp side: AC_CHUNKS wave buffers of
 * AC_CHUNK frames in linear memory, the channel's rate (ndsp's interpolator
 * resamples, no CPU cost) and the statistics for the log.
 *
 * At the interpreter's old speeds the game produced only a few percent of
 * real-time audio, so samples are queued only while the emulation runs at
 * least at half speed (audio_pump's play argument). ndsp needs the DSP
 * firmware (sdmc:/3ds/dspfirm.cdc, dumped once with the DSP1 homebrew) on
 * real hardware; without it audio is simply off and audio_init returns the
 * failing result code for the log. */
#include <3ds.h>
#include <string.h>

#include "core/sound/aica.h"
#include "audio_ctl.h"
#include "audio_limit.h"
#include "hw.h"

static ndspWaveBuf g_wbuf[AC_CHUNKS];
static s16 *g_abuf;
static int g_audio_ok;
static AudCtl g_ctl;
static AlLimiter g_lim; /* output gain and soft limiter (audio_limit.h); stats are read once a second */
static u64 g_last_pump;
static volatile u32 g_dsp_frames; /* the DSP frames libctru's sound thread has seen; that thread alone writes it */

/* libctru's sound thread off the game's core (config ndsp_core). ndspInit makes it with
 * threadCreate(..., stack 0x1000, prio 0x18, core -2 = the process's default core, detached), and the exheader's
 * default core is 0, the emulation thread's: at every DSP frame (204.5 a second) it takes that core for some 35 us
 * (measured on a New 3DS XL). On core 2 it stands above the render job and the update check (0x18 against 0x31 and
 * 0x3F), so it is as punctual there. It must stay above them: behind a job it would answer the DSP too late, and the exit
 * waits for it (audio_exit). Core 3 is no place for it, as the system keeps that core for up to 8 ms at a time and the
 * DSP wants its answer within 4.9.
 * libctru offers no way to choose the core and no handle of the thread, so the apps link with
 * -Wl,--wrap=threadCreate (Makefile): every threadCreate call of the program, libctru's own included, reaches
 * __wrap_threadCreate, which passes it on unchanged except while audio_init's ndspInit runs and a core is asked for:
 * then a call that asks for the default core gets that core instead (only ndspInit's thread is made there: the
 * GSP and APT threads were made earlier, by gfxInitDefault and the start-up code). If the kernel refuses, the
 * thread is made as libctru asked. ndsp guards its channel state with LightLocks (SMP-safe), and the app's sound
 * worker calls ndsp from core 3 anyway while the thread runs on another core. For HOME, the lid and the exit libctru
 * stops the DSP on the main thread and closes the thread's event only under the lock the thread holds while it waits
 * for it, and ndspExit joins the thread: nothing there asks that both run on one core. */
Thread __real_threadCreate(ThreadFunc entrypoint, void *arg, size_t stack_size, int prio, int core_id, bool detached);
static int g_ndsp_core;           /* the core this start wants (audio_init): 0, 2 or 3 */
static int g_ndsp_req;            /* the same while ndspInit runs, else 0 */
static int g_ndsp_made;           /* 1 made there, -1 refused (made on the default core), 0 not asked */
static volatile int g_ndsp_seen = -1; /* the core the ndsp thread reported at its first DSP frame */
Thread __wrap_threadCreate(ThreadFunc entrypoint, void *arg, size_t stack_size, int prio, int core_id, bool detached) {
    if (g_ndsp_req > 0 && core_id == -2) {
        Thread t = __real_threadCreate(entrypoint, arg, stack_size, prio, g_ndsp_req, detached);
        g_ndsp_made = t ? 1 : -1;
        if (t) return t;
    }
    return __real_threadCreate(entrypoint, arg, stack_size, prio, core_id, detached);
}
void audio_ndsp_core(int *req, int *made, int *seen) {
    *req = g_ndsp_core;
    *made = g_ndsp_made;
    *seen = g_ndsp_seen;
}
static void dsp_frame_cb(void *arg) { /* ndsp thread, once per DSP frame */
    (void)arg;
    g_dsp_frames++;
    if (g_ndsp_seen < 0) g_ndsp_seen = (int)svcGetProcessorID();
}

/* The gain and the soft limiter act here, on the samples as they leave the AICA's ring (before the fades, which
 * the queue control applies on top). The ring and the state hashes keep the unscaled mix. */
static u32 op_pop(void *u, s16 *out, u32 max) {
    (void)u;
    u32 n = aica_pop_audio(out, max);
    if (n) al_process(&g_lim, out, n);
    return n;
}

static void op_submit(void *u, int i, s16 *data, u32 n) {
    (void)u;
    ndspWaveBuf *wb = &g_wbuf[i];
    wb->data_vaddr = data;
    wb->nsamples = n;
    wb->looping = false;
    DSP_FlushDataCache(data, n * 4);
    ndspChnWaveBufAdd(0, wb);
}

static int op_done(void *u, int i) { (void)u; return g_wbuf[i].status == NDSP_WBUF_DONE; }

static u32 op_played(void *u, int i) {
    (void)u;
    return g_wbuf[i].status == NDSP_WBUF_PLAYING ? ndspChnGetSamplePos(0) : 0;
}

static void op_rate(void *u, float ratio) { (void)u; ndspChnSetRate(0, AC_HZ * ratio); }

Result audio_init(void) {
    g_ndsp_core = g_cfg.ndsp_core >= 0 ? g_cfg.ndsp_core : g_is_new3ds ? 2 : 0; /* auto: core 2 where there is one */
    g_ndsp_req = g_ndsp_core; /* the wrap above, for ndspInit's thread only */
    Result r = ndspInit();
    g_ndsp_req = 0;
    if (R_FAILED(r)) return r;
    ndspSetOutputMode(NDSP_OUTPUT_STEREO);
    ndspChnReset(0);
    ndspChnSetInterp(0, NDSP_INTERP_LINEAR);
    ndspChnSetRate(0, AC_HZ);
    ndspChnSetFormat(0, NDSP_FORMAT_STEREO_PCM16);
    float mix[12];
    memset(mix, 0, sizeof(mix));
    mix[0] = mix[1] = 1.0f;
    ndspChnSetMix(0, mix);
    const u32 bytes = AC_CHUNKS * AC_CHUNK * 4;
    g_abuf = (s16 *)linearAlloc(bytes);
    if (!g_abuf) {
        dc_log("audio: wave buffers (%u bytes) failed, linear free %luK\n", (unsigned)bytes,
               (unsigned long)(linearSpaceFree() >> 10));
        ndspExit();
        return MAKERESULT(RL_FATAL, RS_OUTOFRESOURCE, RM_APPLICATION, RD_OUT_OF_MEMORY);
    }
    memset(g_wbuf, 0, sizeof(g_wbuf));
    al_init(&g_lim, g_cfg.audio_gain_db);
    AcCfg cfg;
    ac_defaults(&cfg);
    if (g_cfg.audio_ms > 0) {
        cfg.target_ms = (float)g_cfg.audio_ms;
        cfg.resume_ms = cfg.target_ms * 1.5f; /* the same step as a raise (the default: 90 -> 135) */
    }
    if (cfg.max_ms < cfg.target_ms) cfg.max_ms = cfg.target_ms;
    if (g_cfg.audio_stretch >= 0) {
        cfg.stretch = (float)g_cfg.audio_stretch / 100.0f;
        if (cfg.stretch_up > cfg.stretch) cfg.stretch_up = cfg.stretch;
    }
    AcOps ops = {NULL, op_pop, op_submit, op_done, op_played, op_rate};
    ac_init(&g_ctl, &cfg, &ops, g_abuf);
    ndspSetCallback(dsp_frame_cb, NULL);
    g_audio_ok = 1;
    return 0;
}

int audio_ok(void) { return g_audio_ok; }

#if SETTINGS_ON
/* The Menu's Volume boost (main thread, paused). The sound worker may be in al_process, which takes one copy
 * of gain_q per call: one atomic word store changes it between two calls. The statistics are left alone, and
 * al_init's formula gives the same gain as at boot. g_cfg follows so the aud: lines report the new gain. */
void audio_set_gain_db(int db) {
    if (db < 0) db = 0;
    if (db > AL_MAX_DB) db = AL_MAX_DB;
    AlLimiter t;
    al_init(&t, db);
    __atomic_store_n(&g_lim.gain_q, t.gain_q, __ATOMIC_RELAXED);
    g_cfg.audio_gain_db = db;
}
#endif

void audio_config(float *target_ms, float *max_ms, float *stretch, float *stretch_up) {
    *target_ms = g_ctl.cfg.target_ms;
    *max_ms = g_ctl.cfg.max_ms;
    *stretch = g_ctl.cfg.stretch;
    *stretch_up = g_ctl.cfg.stretch_up;
}

#if AICA_RT
static int g_rt; /* the real-time sound clock: the sound worker queues the samples (below); audio_pump does nothing */
#endif

void audio_pump(int play, u64 frame_start) {
    static s16 scratch[512 * 2];
#if AICA_RT
    if (g_rt) return;
#endif
    u64 now = svcGetSystemTick();
    if (!g_audio_ok) {
        while (aica_pop_audio(scratch, 512) > 0) {}
        return;
    }
    float dt = g_last_pump ? (float)(now - g_last_pump) / (float)SYSCLOCK_ARM11 : 0.0f;
    float lead = now > frame_start ? (float)(now - frame_start) / (float)SYSCLOCK_ARM11 : 0.0f;
    g_last_pump = now;
    ac_pump(&g_ctl, play, dt, lead);
}

/* The DSP's side of the log: the frames libctru's thread has seen, and those that the DSP went on without its answer
 * (ndspGetDroppedFrames: the DSP's own word), each since the last reset. The thread goes on counting on its own core, so a
 * reset moves the mark and leaves the counts alone. */
static void dsp_counts(u32 *seen, u32 *dropped, int reset) {
    static u32 seen0, dropped0;
    const u32 s = g_dsp_frames, d = ndspGetDroppedFrames();
    *seen = s - seen0;
    *dropped = d - dropped0;
    if (reset) {
        seen0 = s;
        dropped0 = d;
    }
}

void audio_stats(AudioStats *s, int reset) {
    AcStats a;
    ac_stats(&g_ctl, &a, reset);
    s->pumps = a.pumps;
    s->hard = a.hard;
    s->soft = a.soft;
    s->restarts = a.restarts;
    s->raised = a.raised;
    s->drops = a.drops;
    s->steps = a.steps;
    s->recur = a.recur;
    s->kept = a.kept;
    s->frames_in = (u32)a.in;
    s->frames_out = (u32)a.out;
    s->discarded = (u32)a.discarded;
    s->state = g_ctl.state;
    s->rate = g_ctl.ratio_set;
    s->rate_min = a.play_s > 0 ? a.ratio_min : g_ctl.ratio_set;
    s->rate_max = a.play_s > 0 ? a.ratio_max : g_ctl.ratio_set;
    s->dev_pct = a.play_s > 0 ? (float)(100.0 * a.dev_s / a.play_s) : 0.0f;
    s->play_s = (float)a.play_s;
    s->depth_ms = (float)g_ctl.depth / (AC_HZ / 1000.0f);
    s->depth_min_ms = a.play_s > 0 ? a.depth_min_ms : s->depth_ms;
    s->depth_max_ms = a.play_s > 0 ? a.depth_max_ms : s->depth_ms;
    s->target_ms = g_ctl.target_ms;
    dsp_counts(&s->dsp_frames, &s->dsp_dropped, reset);
    s->gain_db = g_cfg.audio_gain_db;
    s->limited = g_lim.limited;
    s->peak_db = g_lim.peak > 0 ? 20.0f * log10f((float)g_lim.peak / (float)AL_FS) : -99.0f;
    if (reset) {
#if AICA_RT
        if (g_rt) return; /* the limiter's figures are audio_rt_stats' (read after this, once a second) */
#endif
        g_lim.limited = 0;
        g_lim.peak = 0;
    }
}

#if AICA_RT
/* ---- the real-time sound clock (audio_clock=real; core aica.h) --------------------------------------------------
 *
 * The sound worker runs aica_rt_worker with the hooks below: it makes the AICA's samples by wall time, RT_CHUNK
 * frames at a time, whenever less than the target (audio_ms, default 90 ms) is queued, and queues them on the DSP
 * itself at exactly 44.1 kHz (no rate control: what is made is what is played). The ring of AC_CHUNKS wave buffers
 * is the queue control's, unused in this mode. Fades: 6 ms in after the queue ran dry (an underrun: the worker fell
 * behind), 60 ms in after a hold (the game stalled, e.g. a disc load), 6 ms out at a hold's last piece. The worker
 * thread owns everything here except the statistics, which the main thread reads once a second. */
#define RT_CHUNK 512
#define RT_FADE_SHORT 265  /* 6 ms */
#define RT_FADE_LONG 2646  /* 60 ms */
/* One DSP frame of input: 160 output samples at 32,728 Hz are 4.89 ms, 216 samples at 44.1 kHz (log only: rt_put) */
#define RT_DSP_FRAME 216
u32 audio_rt_target_ms(void) { return g_cfg.audio_ms > 0 ? (u32)g_cfg.audio_ms : 90u; }

static int g_rt_head, g_rt_nq, g_rt_playing;
static u32 g_rt_fade, g_rt_fade_len;
static volatile u32 g_rt_under, g_rt_late, g_rt_frames, g_rt_dmin = ~0u, g_rt_dmax;

static void rt_reap(void) {
    while (g_rt_nq && g_wbuf[g_rt_head].status == NDSP_WBUF_DONE) {
        g_rt_head = (g_rt_head + 1) % AC_CHUNKS;
        g_rt_nq--;
    }
}

/* the samples the DSP had left at its last frame (wave-buffer status and play position are libctru's ndsp thread's,
 * read once a DSP frame) */
static u32 rt_left(void) {
    u32 d = 0;
    for (int i = 0; i < g_rt_nq; i++) d += g_wbuf[(g_rt_head + i) % AC_CHUNKS].nsamples;
    if (g_rt_nq && g_wbuf[g_rt_head].status == NDSP_WBUF_PLAYING) {
        u32 p = ndspChnGetSamplePos(0);
        d -= p < d ? p : d;
    }
    return d;
}

/* Quiet: the game is left for HOME, a closed lid, the Menu or a page (config audio_quiet; audio_quiet() below).
 *
 * At HOME and with the lid closed libctru stops the DSP with the queue it has, and later starts it again at the very
 * sample where it stood. So without this the way back began with what had been queued, some 90 ms, at full level out of
 * silence; then came the hold's last piece, which fades out, and the new sound, which fades in: a crack. And for the
 * hold's 250 ms the sound side ran on without the game, which fills the rings that its music is played from: when they ran
 * dry, a lap of them (0.19 s) was left out after the way back, after the Menu too.
 *
 * With it the main thread says when the game is left. The worker (rt_quiet, at every look) then makes nothing more, so
 * the sound side stands still with the game; it fades out what is queued, in place, and keeps the queue at its target
 * with silence. QUIET_US later, when a running DSP is past the fade, it clears the whole queue, for a DSP that had been
 * stopped before the fade was made (the lid: libctru stops it before the main thread hears of it). From then on the DSP
 * can go on with nothing but silence (audio_quiet_done: HOME and the lid wait for it). That lasts until the game really
 * goes on, its first sign of life after the way back (aica_rt_beat, which the hold goes by too). The new sound then
 * fades in behind the silence (RT_FADE_LONG), at the usual distance, so nothing has to be made in a hurry. */
#define QUIET_FROM 648  /* the fade begins three DSP frames after the DSP's position: the position is a frame old, and the
                           DSP may have fetched the frame after it */
#define QUIET_FADE 441  /* 10 ms */
#define QUIET_US 35000u /* 14.7 ms, the fade's 10, a DSP frame, and room */
enum { Q_NO, Q_FADED, Q_SILENT, Q_BACK }; /* the game runs; it is left: faded out, silent; it goes on, nothing new yet */
static int g_quiet;                  /* the worker's, as the next line: one of these */
static u32 g_quiet_beat;             /* the game's last sign of life before it was left */
static u64 g_quiet_t0;               /* when the queue was faded out */
static u32 g_quiet_why, g_quiet_req; /* the main thread's: why the game is left (AUDIO_QUIET_*), and how often it was */
static u32 g_quiet_ack;              /* the worker's: the g_quiet_req up to which the queue is silent */
static u32 g_rt_runs;                /* the worker is in its loop */
static u64 g_quiet_t;                /* log only, as the next line: when the main thread left the game */
static volatile u32 g_quiet_left, g_quiet_us; /* the frames queued then, and how long it took until all was silent */

static void rt_add(int i, u32 n) { /* the ring's next piece, n frames at its place in g_abuf */
    ndspWaveBuf *wb = &g_wbuf[i];
    s16 *d = g_abuf + (size_t)i * AC_CHUNK * 2;
    wb->data_vaddr = d;
    wb->nsamples = n;
    wb->looping = false;
    DSP_FlushDataCache(d, n * 4);
    ndspChnWaveBufAdd(0, wb);
    g_rt_nq++;
}

/* What is queued: whole 0: a fade-out from QUIET_FROM frames after the DSP's position on, then nothing (a queue too short
 * for that is left alone: a hold has let it run out, its last piece fades out by itself, and before QUIET_US is over);
 * whole 1: nothing at all, from the first sample of the piece the DSP is in. */
static void rt_silence(int whole) {
    if (!whole && rt_left() < QUIET_FROM + QUIET_FADE) return;
    const u32 pos = g_rt_nq && g_wbuf[g_rt_head].status == NDSP_WBUF_PLAYING ? ndspChnGetSamplePos(0) : 0;
    const u32 a = whole ? 0 : pos + QUIET_FROM; /* the first frame that changes, counted from the oldest piece's first */
    u32 at = 0;
    for (int k = 0; k < g_rt_nq; k++) {
        const int i = (g_rt_head + k) % AC_CHUNKS;
        const u32 n = g_wbuf[i].nsamples;
        s16 *d = g_abuf + (size_t)i * AC_CHUNK * 2;
        if (at + n > a) {
            for (u32 j = at < a ? a - at : 0; j < n; j++) {
                const u32 x = at + j - a;
                const s32 g = whole || x >= QUIET_FADE ? 0 : (s32)(QUIET_FADE - 1 - x);
                d[j * 2] = (s16)(d[j * 2] * g / QUIET_FADE);
                d[j * 2 + 1] = (s16)(d[j * 2 + 1] * g / QUIET_FADE);
            }
            DSP_FlushDataCache(d, n * 4);
        }
        at += n;
    }
}

static u64 rt_now_us(void) { return svcGetSystemTick() * 1000ull / (SYSCLOCK_ARM11 / 1000u); }

/* The worker, at every look: 1 while the game is left. */
static int rt_quiet(void) {
    const int left = g_quiet == Q_FADED || g_quiet == Q_SILENT;
    if (!__atomic_load_n(&g_quiet_why, __ATOMIC_ACQUIRE) && !(left && aica_rt_beat() == g_quiet_beat)) {
        if (left) g_quiet = Q_BACK;
        return 0;
    }
    const u32 req = __atomic_load_n(&g_quiet_req, __ATOMIC_ACQUIRE);
    rt_reap();
    if (!left) {
        g_quiet_beat = aica_rt_beat();
        g_quiet_left = rt_left();
        rt_silence(0);
        g_rt_playing = 0; /* if the queue runs dry now, it is no underrun */
        g_quiet_t0 = rt_now_us();
        g_quiet = Q_FADED;
    } else if (g_quiet == Q_FADED && rt_now_us() - g_quiet_t0 >= QUIET_US) {
        rt_silence(1);
        g_quiet_us = (u32)(rt_now_us() - g_quiet_t);
        g_quiet = Q_SILENT;
    }
    if (g_quiet == Q_SILENT) __atomic_store_n(&g_quiet_ack, req, __ATOMIC_RELEASE);
    while (g_rt_nq < AC_CHUNKS && rt_left() < audio_rt_target_ms() * 441u / 10u) {
        const int i = (g_rt_head + g_rt_nq) % AC_CHUNKS;
        memset(g_abuf + (size_t)i * AC_CHUNK * 2, 0, RT_CHUNK * 4);
        rt_add(i, RT_CHUNK);
    }
    return 1;
}

static u32 rt_depth(void) {
    if (rt_quiet()) return ~0u; /* full: the worker makes nothing */
    rt_reap();
    u32 d = rt_left();
    if (!g_rt_nq && g_rt_playing) { /* ran dry while playing: an underrun (the worker fell behind) */
        g_rt_under++;
        g_rt_playing = 0;
        g_rt_fade = g_rt_fade_len = RT_FADE_SHORT;
    }
    if (g_rt_playing) {
        if (d < g_rt_dmin) g_rt_dmin = d;
        if (d > g_rt_dmax) g_rt_dmax = d;
    }
    return d;
}

static void rt_put(s16 *buf, u32 n, int flags) {
    if (rt_quiet()) return; /* the game was left while this piece was made, or it is a hold's last */
    if (g_quiet == Q_BACK) {  /* the first after a silence, however short that was */
        flags |= AICA_RT_PUT_RESUME;
        g_quiet = Q_NO;
    }
    rt_reap();
    if (!g_rt_nq && g_rt_playing) {
        /* ran dry while this chunk was being made: an underrun that rt_depth cannot see (it reads the depth before
         * the chunk, and after it the fresh chunk is queued). Counted, and the chunk fades in like rt_depth's case.
         * The DSP's view is a frame old: only a gap of about one DSP frame (4.9 ms) or more is seen here. */
        g_rt_under++;
        g_rt_fade = g_rt_fade_len = RT_FADE_SHORT;
    } else if (g_rt_playing && rt_left() < RT_DSP_FRAME) {
        /* log only (no fade, nothing else changes): at the DSP's last frame less than one frame was left, so this
         * chunk reaches it too late and a gap shorter than one DSP frame is likely. An estimate (late in the log). */
        g_rt_late++;
    }
    if (g_rt_nq >= AC_CHUNKS) return;
    if (n > AC_CHUNK) n = AC_CHUNK;
    int i = (g_rt_head + g_rt_nq) % AC_CHUNKS;
    s16 *d = g_abuf + (size_t)i * AC_CHUNK * 2;
    memcpy(d, buf, (size_t)n * 4);
    al_process(&g_lim, d, n);
    if (flags & (AICA_RT_PUT_START | AICA_RT_PUT_RESUME))
        g_rt_fade = g_rt_fade_len = (flags & AICA_RT_PUT_RESUME) ? RT_FADE_LONG : RT_FADE_SHORT;
    for (u32 k = 0; k < n && g_rt_fade; k++, g_rt_fade--) { /* fade in */
        s32 g = (s32)(g_rt_fade_len - g_rt_fade);
        d[k * 2] = (s16)(d[k * 2] * g / (s32)g_rt_fade_len);
        d[k * 2 + 1] = (s16)(d[k * 2 + 1] * g / (s32)g_rt_fade_len);
    }
    if (flags & AICA_RT_PUT_END) { /* fade out: the last piece before a hold */
        u32 m = n < RT_FADE_SHORT ? n : RT_FADE_SHORT;
        for (u32 k = 0; k < m; k++) {
            s32 g = (s32)(m - 1 - k);
            u32 j = n - m + k;
            d[j * 2] = (s16)(d[j * 2] * g / (s32)m);
            d[j * 2 + 1] = (s16)(d[j * 2 + 1] * g / (s32)m);
        }
    }
    rt_add(i, n);
    g_rt_playing = !(flags & AICA_RT_PUT_END); /* after a hold's last piece the queue runs dry on purpose */
    g_rt_frames += n;
}

static void rt_idle(void) {
    svcSleepThread(1000000);
    rt_quiet(); /* a worker that holds the clock never asks for the depth */
}
static u32 rt_ticks(void) { return (u32)svcGetSystemTick(); } /* the pieces' clock (aica.h AicaRtOut ticks) */

void audio_rt_enable(void) {
    g_rt = 1;
    if (g_audio_ok) {
        ndspChnWaveBufClear(0);
        ndspChnSetRate(0, AC_HZ);
        memset(g_wbuf, 0, sizeof(g_wbuf));
    }
}

/* The sound worker's loop (main.c's thread, start_sound: core 3 where it can have it), until aica_stop_worker. Needs
 * ndsp (main.c: audio_ok). The pieces are timed only with the log on (the tick reads feed only the aud: line). */
void audio_rt_run(u32 hold_ms) {
    static const AicaRtOut out = {rt_depth, rt_put, rt_idle, rt_now_us, NULL, 0};
    static const AicaRtOut out_timed = {rt_depth, rt_put, rt_idle, rt_now_us, rt_ticks, SYSCLOCK_ARM11 / 1000u};
    __atomic_store_n(&g_rt_runs, 1u, __ATOMIC_RELEASE);
    aica_rt_worker((LOG_ALWAYS || g_cfg.log) ? &out_timed : &out, audio_rt_target_ms() * 441u / 10u, RT_CHUNK,
                   hold_ms * 1000u);
    __atomic_store_n(&g_rt_runs, 0u, __ATOMIC_RELEASE);
}

/* The main thread: the game is left (on 1) for `why` (AUDIO_QUIET_*), or goes on (on 0; once no other reason is left). For
 * the real-time clock only: with the emulated one the sound side stands still with the game by itself. */
void audio_quiet(u32 why, int on) {
    if (!g_rt || !g_cfg.audio_quiet) return;
    if (on) {
        if (!g_quiet_why) g_quiet_t = rt_now_us();
        __atomic_store_n(&g_quiet_req, g_quiet_req + 1u, __ATOMIC_RELEASE); /* before why: rt_quiet reads it after that */
    }
    __atomic_store_n(&g_quiet_why, on ? g_quiet_why | why : g_quiet_why & ~why, __ATOMIC_RELEASE);
}

/* 1 when nothing is queued any more that could be heard (or nobody is there to see to it) */
int audio_quiet_done(void) {
    return !g_quiet_why || !__atomic_load_n(&g_rt_runs, __ATOMIC_ACQUIRE) ||
           __atomic_load_n(&g_quiet_ack, __ATOMIC_ACQUIRE) == g_quiet_req;
}

void audio_quiet_stats(float *queued_ms, float *silent_ms) {
    *queued_ms = (float)g_quiet_left / 44.1f;
    *silent_ms = (float)g_quiet_us / 1000.0f;
}

void audio_rt_stats(AudioRtStats *s, int reset) {
    s->underruns = g_rt_under;
    s->late = g_rt_late;
    s->frames = g_rt_frames;
    s->depth_min_ms = g_rt_dmin == ~0u ? 0.0f : (float)g_rt_dmin / 44.1f;
    s->depth_max_ms = (float)g_rt_dmax / 44.1f;
    s->target_ms = (float)audio_rt_target_ms();
    s->gain_db = g_cfg.audio_gain_db;
    s->limited = g_lim.limited;
    s->peak_db = g_lim.peak > 0 ? 20.0f * log10f((float)g_lim.peak / (float)AL_FS) : -99.0f;
    if (reset) {
        g_rt_under = 0;
        g_rt_late = 0;
        g_rt_frames = 0;
        g_rt_dmin = ~0u;
        g_rt_dmax = 0;
        g_lim.limited = 0;
        g_lim.peak = 0;
    }
}
#endif

/* Is libctru's sound thread alive? It calls dsp_frame_cb at every DSP frame, 4.9 ms apart, and as often after Close in the
 * HOME Menu, when the DSP is no longer ours. No call within ms milliseconds: it waits for a DSP that says nothing more, or
 * for a wake-up after HOME or the lid that never came. */
static int dsp_alive(int ms) {
    const u32 was = g_dsp_frames;
    while (g_dsp_frames == was && ms-- > 0) svcSleepThread(1000000);
    return g_dsp_frames != was;
}

void audio_exit(void) {
    if (!g_audio_ok) return;
    g_audio_ok = 0;
    /* ndspExit waits for that thread and then for the DSP's answer, both without a limit: only after a sign of both, or
     * the game would never close. Without one the rest is left to the end of the process, the buffers too: the DSP may
     * still read them. */
    if (!dsp_alive(200)) {
        hwlog_printf("exit: no sign of the sound chip in 200 ms: ndspExit left out\n");
        return;
    }
    ndspSetCallback(NULL, NULL);
    ndspChnWaveBufClear(0);
    ndspExit();
    linearFree(g_abuf);
}

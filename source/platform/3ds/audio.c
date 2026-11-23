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
static u32 g_dsp_frames;

#if HWTEST
/* The test key ndsp_core (docs/CONFIG.md "Test keys"): libctru's ndspInit makes its sound thread with
 * threadCreate(..., stack 0x1000, prio 0x18, core -2 = the process's default core, detached), and the exheader's
 * default core is 0, the emulation thread's: every DSP frame (about 200 a second) the thread preempts the game there.
 * libctru offers no way to choose that core and no handle of the thread, so the hardware test links with
 * -Wl,--wrap=threadCreate (Makefile): every threadCreate call of the program, libctru's own included, reaches
 * __wrap_threadCreate, which passes it on unchanged except while audio_init's ndspInit runs with ndsp_core 2 or 3:
 * then a call that asks for the default core gets that core instead (only ndspInit's thread is made there: the
 * GSP and APT threads were made earlier, by gfxInitDefault and the start-up code). If the kernel refuses, the
 * thread is made as libctru asked. ndsp guards its channel state with LightLocks (SMP-safe), and the app's sound
 * worker already calls ndsp from core 3 while the thread runs on core 0. The app has no wrap and no key. */
Thread __real_threadCreate(ThreadFunc entrypoint, void *arg, size_t stack_size, int prio, int core_id, bool detached);
static int g_ndsp_req;            /* the core asked for while ndspInit runs (0: none) */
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
    *req = g_cfg.ndsp_core;
    *made = g_ndsp_made;
    *seen = g_ndsp_seen;
}
static void dsp_frame_cb(void *arg) { /* ndsp thread, once per DSP frame */
    (void)arg;
    g_dsp_frames++;
    if (g_ndsp_seen < 0) g_ndsp_seen = (int)svcGetProcessorID();
}
#else
static void dsp_frame_cb(void *arg) { (void)arg; g_dsp_frames++; } /* ndsp thread, once per DSP frame */
#endif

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
#if HWTEST
    g_ndsp_req = g_cfg.ndsp_core; /* the wrap above, for ndspInit's thread only */
    Result r = ndspInit();
    g_ndsp_req = 0;
#else
    Result r = ndspInit();
#endif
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
    s->dsp_frames = g_dsp_frames;
    s->gain_db = g_cfg.audio_gain_db;
    s->limited = g_lim.limited;
    s->peak_db = g_lim.peak > 0 ? 20.0f * log10f((float)g_lim.peak / (float)AL_FS) : -99.0f;
    if (reset) {
        g_dsp_frames = 0;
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

static u32 rt_depth(void) {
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
    ndspWaveBuf *wb = &g_wbuf[i];
    wb->data_vaddr = d;
    wb->nsamples = n;
    wb->looping = false;
    DSP_FlushDataCache(d, n * 4);
    ndspChnWaveBufAdd(0, wb);
    g_rt_nq++;
    g_rt_playing = !(flags & AICA_RT_PUT_END); /* after a hold's last piece the queue runs dry on purpose */
    g_rt_frames += n;
}

static void rt_idle(void) { svcSleepThread(1000000); }
static u64 rt_now_us(void) { return svcGetSystemTick() * 1000ull / (SYSCLOCK_ARM11 / 1000u); }
static u32 rt_ticks(void) { return (u32)svcGetSystemTick(); } /* the pieces' clock (aica.h AicaRtOut ticks) */

void audio_rt_enable(void) {
    g_rt = 1;
    if (g_audio_ok) {
        ndspChnWaveBufClear(0);
        ndspChnSetRate(0, AC_HZ);
        memset(g_wbuf, 0, sizeof(g_wbuf));
    }
}

u32 audio_rt_target_ms(void) { return g_cfg.audio_ms > 0 ? (u32)g_cfg.audio_ms : 90u; }

/* The sound worker's loop (main.c's thread, start_sound: core 3 where it can have it), until aica_stop_worker. Needs
 * ndsp (main.c: audio_ok). The pieces are timed only with the log on (the tick reads feed only the aud: line). */
void audio_rt_run(u32 hold_ms) {
    static const AicaRtOut out = {rt_depth, rt_put, rt_idle, rt_now_us, NULL, 0};
    static const AicaRtOut out_timed = {rt_depth, rt_put, rt_idle, rt_now_us, rt_ticks, SYSCLOCK_ARM11 / 1000u};
    aica_rt_worker((LOG_ALWAYS || g_cfg.log) ? &out_timed : &out, audio_rt_target_ms() * 441u / 10u, RT_CHUNK,
                   hold_ms * 1000u);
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

void audio_exit(void) {
    if (!g_audio_ok) return;
    ndspSetCallback(NULL, NULL);
    ndspChnWaveBufClear(0);
    ndspExit();
    linearFree(g_abuf);
    g_audio_ok = 0;
}

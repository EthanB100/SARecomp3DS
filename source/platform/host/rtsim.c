/* The real-time sound clock on the host runner (SA_AUDIO_CLOCK=real, fast mode only; core aica.h).
 *
 * The play app runs the sound side by wall time on its worker core. The host has no game-speed wall
 * clock, so this file simulates one, deterministically (the same on every engine): a virtual wall clock that
 * advances with the guest's instructions, SA_FAST_THROTTLE percent of full speed for a field of SA_RTSIM_IREF
 * instructions (940,000: play3b's average in fast mode), plus SA_RTSIM_GD_US microseconds per disc sector read
 * (the console's SD reads: its 540-750 ms load fields), and never faster than full speed at a field's end (the
 * frame limiter). The producer runs where the SH-4 lets time pass (aica_post): it keeps the output queue at
 * SA_RTSIM_DEPTH_MS of wall time ahead of the speaker, exactly as the 3DS worker does continuously, and holds the
 * clock when the SH-4 has not let time pass for SA_RTSIM_HOLD_MS (the worker's rule): the speaker plays the queue
 * out and stays silent until the SH-4 goes on. Logs "rtsim:" lines (every 600 fields and a summary).
 * SA_STREAMCHECK=1 (any clock) adds the streamed-sound check (aica.c): ring blocks played again without new data. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <process.h>
#include <windows.h>
#undef FORCEINLINE /* core types.h has its own */

#include "core/sound/aica.h"
#include "core/hw/dc_hw.h"
#include "core/fast/fast.h"
#include "core/hw/hle.h"
#include "core/game/scene.h"
#include "core/game/start_rush.h"
#include "core/natives/movie_native.h"
#include "core/sh4.h"

void host_wav_put(const s16 *buf, u32 n); /* main.c: SA_WAV */

static double g_spi;         /* wall samples per guest instruction */
static double g_gd_sps;      /* wall samples per disc sector */
static double g_depth, g_hold; /* wall samples */
static double g_W, g_Wf0, g_Wlast; /* the wall clock (samples): now, at the field's start, at the last tick */
static u64 g_i0;             /* instructions at the field's start */
static u32 g_sec0;           /* disc sectors at the field's start */
static double g_O;           /* samples the speaker played */
static u64 g_A;              /* samples produced */
static u64 g_holds, g_ticks;
static double g_gap;         /* silent wall samples (the speaker ran dry during holds) */
static double g_maxdt;       /* the longest stretch between two ticks */
/* the period's figures (600 fields), by scene category */
static double g_pw[SC_NCAT], g_pe[SC_NCAT];
static u64 g_pmuted0;
static u64 g_pholds, g_pstale0, g_pst[SC_NCAT], g_tst[SC_NCAT], g_stale_prev;
static double g_te[SC_NCAT], g_tw[SC_NCAT];
static double g_pgap, g_pmaxdt;
static u32 g_pmin_age;
static SceneCtx g_sc;
static int g_cat = SC_MENU;
int g_rtsim_on;

static u32 gd_sectors(void) {
    GdStats s;
    gd_stats(&s);
    return s.sectors;
}

static double env_d(const char *k, double d) { const char *v = getenv(k); return v && *v ? atof(v) : d; }

/* produce up to target */
static void produce(u64 target) {
    static s16 buf[4096 * 2];
    while (g_A < target) {
        u64 n = target - g_A;
        if (n > 4096) n = 4096;
        g_A += aica_rt_produce((u32)n);
        u32 k;
        while ((k = aica_pop_audio(buf, 4096)) > 0) host_wav_put(buf, k);
    }
}

static void tick(u32 cycles) {
    (void)cycles;
    g_ticks++;
    g_W = g_Wf0 + (double)(g_cpu.cycles - g_i0) * g_spi + (double)(gd_sectors() - g_sec0) * g_gd_sps;
    double dt = g_W - g_Wlast;
    if (dt < 0) dt = 0;
    if (dt > g_maxdt) g_maxdt = dt;
    if (dt > g_pmaxdt) g_pmaxdt = dt;
    if (dt <= g_hold) g_O += dt;
    else { /* the worker held the clock at Wlast + hold; the speaker played the queue out, then nothing */
        double played = dt < g_hold + g_depth ? dt : g_hold + g_depth;
        g_O += played;
        g_gap += dt - played;
        g_pgap += dt - played;
        g_holds++;
        g_pholds++;
    }
    g_Wlast = g_W;
    produce((u64)(g_O + g_depth));
}

static int g_rtsim_pending;
/* SA_RTSIM_THREAD=1: the 3DS's arrangement on the host, in real wall time (a race and continuity test, not
 * deterministic): the producer is aica_rt_worker on a thread of its own, its output a model of the DSP that plays
 * 44.1 samples per wall millisecond; the SH-4 thread sleeps after each field until SA_FAST_THROTTLE percent of full
 * speed (it runs no faster). Underruns: the model ran dry while the worker was not holding the clock. */
static int g_thr;
static u64 g_qf, g_h_t0, g_fw0;
static volatile u64 g_h_prod;
static volatile u32 g_h_under, g_h_playing;
static double g_h_under_at[16]; /* wall seconds when the model ran dry */
static double g_h_lost, g_field_us;
static u64 h_now_us(void) {
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (u64)c.QuadPart * 1000000ull / g_qf;
}
static u32 h_depth(void) {
    if (!g_h_t0) return 0;
    double cons = (double)(h_now_us() - g_h_t0) * 0.0441 - g_h_lost, q = (double)g_h_prod - cons;
    if (q < 0) {
        if (g_h_playing) {
            if (g_h_under < 16) g_h_under_at[g_h_under] = (double)(h_now_us() - g_h_t0) / 1e6 + q / 44100.0;
            g_h_under++;
        }
        g_h_playing = 0;
        g_h_lost -= q;
        q = 0;
    }
    return (u32)q;
}
static void h_put(s16 *buf, u32 n, int flags) {
    h_depth();
    if (!g_h_t0) g_h_t0 = h_now_us();
    g_h_prod += n;
    g_h_playing = !(flags & AICA_RT_PUT_END);
    host_wav_put(buf, n);
}
static void h_idle(void) { Sleep(1); }
static u32 g_hold_us_thr;
static unsigned __stdcall rt_thread(void *arg) {
    (void)arg;
    static const AicaRtOut out = {h_depth, h_put, h_idle, h_now_us, NULL, 0}; /* no piece clock: pieces not timed */
    aica_rt_worker(&out, (u32)g_depth, 512, g_hold_us_thr);
    return 0;
}

static void rtsim_start(void) {
    if (!g_rtsim_pending || !g_fast) return;
    g_rtsim_pending = 0;
    g_i0 = g_cpu.cycles;
    g_sec0 = gd_sectors();
    if (g_thr) {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        g_qf = (u64)f.QuadPart;
        aica_set_threaded(1);
        aica_rt_set(1);
        g_hold_us_thr = (u32)(g_hold / 44.1 * 1000.0);
        g_fw0 = h_now_us();
        _beginthreadex(NULL, 0, rt_thread, NULL, 0, NULL);
        g_rtsim_on = 2;
        printf("rtsim: the real-time clock from field %u, producer thread in wall time, a field every %.1f ms\n",
               (unsigned)dc_stats()->frames, g_field_us / 1000.0);
        return;
    }
    aica_rt_set(1);
    g_aica_rt_tick = tick;
    g_rtsim_on = 1;
    printf("rtsim: the real-time clock from field %u\n", (unsigned)dc_stats()->frames);
}

int rtsim_init(void) {
    const char *c = getenv("SA_AUDIO_CLOCK");
    if (!c || strcmp(c, "real")) return 0;
    if (g_aica_threaded) {
        fprintf(stderr, "rtsim: SA_AUDIO_CLOCK=real has its own producer (SA_RTSIM_THREAD=1 for a thread): no SA_AICA_THREAD\n");
        exit(1);
    }
    g_thr = getenv("SA_RTSIM_THREAD") && atoi(getenv("SA_RTSIM_THREAD")) > 0;
    double thr = env_d("SA_FAST_THROTTLE", 100.0), iref = env_d("SA_RTSIM_IREF", 940000.0);
    if (thr < 1) thr = 1;
    double field = 44100.0 / 59.94;
    g_spi = field * (100.0 / thr) / iref;
    g_field_us = 1e6 / 59.94 * 100.0 / thr;
    g_gd_sps = env_d("SA_RTSIM_GD_US", 250.0) * 44100.0 / 1e6;
    g_depth = env_d("SA_RTSIM_DEPTH_MS", 90.0) * 44.1;
    g_hold = env_d("SA_RTSIM_HOLD_MS", 250.0) * 44.1;
    g_pmin_age = ~0u;
    scene_ctx_init(&g_sc);
    g_rtsim_pending = 1; /* starts with fast mode (at once, or after SA_FAST_FROM / SA_FAST_FROM_E: at that field's end) */
    rtsim_start();
    printf("rtsim: real-time sound clock simulated: throttle %.0f%% (a field of %.0f instructions), disc %.0f us a sector,"
           " depth %.0f ms, hold after %.0f ms\n", thr, iref, g_gd_sps * 1e6 / 44100.0, g_depth / 44.1, g_hold / 44.1);
    return 1;
}

/* After each field (dc_run_frame): the frame limiter's floor, the period's figures. */
/* movielog.c: the simulated wall clock now, in ms (0 while the real-time clock is off) */
double rtsim_wall_ms(void) { return g_rtsim_on ? g_W / 44.1 : 0.0; }

/* SA_RTSIM_STALL=f:ms,f:ms: a stall (as the console's disc-load fields) after field f: wall time passes, the game stands */
static u32 stall_ms(u32 field) {
    u32 sum = 0;
    int f, ms;
    for (const char *q = getenv("SA_RTSIM_STALL"); q && *q; q = strchr(q, ',') ? strchr(q, ',') + 1 : NULL)
        if (sscanf(q, "%d:%d", &f, &ms) == 2 && (u32)f == field) sum += (u32)ms;
    return sum;
}

void rtsim_field_end(u32 field) {
    if (g_rtsim_pending) rtsim_start();
    if (!g_rtsim_on && !g_aica_stream_check) return;
    double wall0 = g_Wf0;
    if (g_rtsim_on == 2) { /* the threaded test: no faster than the throttle's speed */
        g_fw0 += (u64)g_field_us;
        const u32 sms = stall_ms(field);
        if (sms) {
            Sleep((DWORD)sms);
            g_fw0 += (u64)sms * 1000u;
        }
        u64 now = h_now_us();
        if (now < g_fw0) Sleep((DWORD)((g_fw0 - now) / 1000));
        else g_fw0 = now;
        return;
    }
    if (g_rtsim_on) {
        double now = g_Wf0 + (double)(g_cpu.cycles - g_i0) * g_spi + (double)(gd_sectors() - g_sec0) * g_gd_sps;
        double floor = g_Wf0 + (double)dc_fast_field_cycles() * 44100.0 / 200e6;
        /* SA_START_RUSH=1: the app's black start without waiting (core/game/start_rush.h) */
        static int over = -1;
        if (over < 0) over = !(getenv("SA_START_RUSH") && atoi(getenv("SA_START_RUSH")) > 0);
        g_Wf0 = now > floor || (!over && start_rush(&over, field, movie_native_pictures(), aica_stats()->key_ons)) ? now : floor;
        g_Wf0 += stall_ms(field) * 44.1;
        g_i0 = g_cpu.cycles;
        g_sec0 = gd_sectors();
    }
    SceneInfo si;
    scene_read(&g_sc, &si);
    g_cat = si.cat;
    g_pw[g_cat] += g_Wf0 - wall0;
    g_pe[g_cat] += (double)dc_fast_field_cycles() * 44100.0 / 200e6;
    g_tw[g_cat] += g_Wf0 - wall0;
    g_te[g_cat] += (double)dc_fast_field_cycles() * 44100.0 / 200e6;
    g_pst[g_cat] += g_aica_stream.stale - g_stale_prev;
    g_tst[g_cat] += g_aica_stream.stale - g_stale_prev;
    g_stale_prev = g_aica_stream.stale;
    if (g_aica_stream.min_age < g_pmin_age) g_pmin_age = g_aica_stream.min_age;
    g_aica_stream.min_age = ~0u;
    if (field % 600 == 0) {
        char sp[200];
        int k = 0;
        sp[0] = 0;
        for (int i = 0; i < SC_NCAT; i++)
            if (g_pe[i] > 0 && g_pw[i] > 0)
                k += snprintf(sp + k, sizeof sp - (size_t)k, " %s %.0f%%/%llu", scene_cat_name(i), 100.0 * g_pe[i] / g_pw[i],
                              (unsigned long long)g_pst[i]);
        printf("rtsim: field %u wall %.1f s speed/stale%s holds %llu gap %.0f ms muted %llu longest %.0f ms stale %llu"
               " lead_min %.1f ms\n",
               field, g_Wf0 / 44100.0, k ? sp : " -", (unsigned long long)g_pholds, g_pgap / 44.1,
               (unsigned long long)(g_aica_rt_stats.stale_entries - g_pmuted0), g_pmaxdt / 44.1,
               (unsigned long long)(g_aica_stream.stale - g_pstale0), g_pmin_age == ~0u ? -1.0 : g_pmin_age / 44.1);
        memset(g_pw, 0, sizeof g_pw);
        memset(g_pst, 0, sizeof g_pst);
        memset(g_pe, 0, sizeof g_pe);
        g_pholds = 0;
        g_pgap = g_pmaxdt = 0;
        g_pmuted0 = g_aica_rt_stats.stale_entries;
        g_pstale0 = g_aica_stream.stale;
        g_pmin_age = ~0u;
    }
}

static void out_line(const char *l) { printf("%s\n", l); }

void rtsim_report(void) {
    if (g_aica_stream_check) {
        printf("streamcheck: stale %llu of %llu ring entries; by scene:", (unsigned long long)g_aica_stream.stale,
               (unsigned long long)(g_aica_stream.stale + g_aica_stream.entries));
        for (int i = 0; i < SC_NCAT; i++)
            if (g_te[i] > 0)
                printf(" %s %llu in %.1f s (speed %.0f%%)", scene_cat_name(i), (unsigned long long)g_tst[i], g_te[i] / 44100.0,
                       g_tw[i] > 0 ? 100.0 * g_te[i] / g_tw[i] : 100.0);
        printf("\n");
        aica_stream_report(out_line);
    }
    if (!g_rtsim_on) return;
    const AicaRtStats *r = &g_aica_rt_stats;
    if (g_rtsim_on == 2) {
        u64 t = h_now_us() - g_h_t0;
        aica_stop_worker();
        Sleep(50);
        printf("rtsim: thread: %.1f s of wall time, %.1f s produced (%.4f of the output rate), %u underruns, %u holds,"
               " %u fade-ins, %llu muted stream block entries; SH-4 holds %llu (waited %llu), window reads %llu (own %llu)\n",
               (double)t / 1e6, (double)g_h_prod / 44100.0, (double)g_h_prod / ((double)t / 1e6 * 44100.0),
               (unsigned)g_h_under, (unsigned)g_aica_rt_wstats.holds, (unsigned)g_aica_rt_wstats.starts,
               (unsigned long long)r->stale_entries, (unsigned long long)r->holds, (unsigned long long)r->hold_waits,
               (unsigned long long)r->win_reads, (unsigned long long)r->win_own);
        for (u32 k = 0; k < g_h_under && k < 16; k++) printf("rtsim: thread: underrun at %.2f s\n", g_h_under_at[k]);
        return;
    }
    printf("rtsim: wall %.1f s, produced %.1f s (%llu samples), played %.1f s, silent %.0f ms in %llu holds, muted stream"
           " block entries %llu, longest stretch %.0f ms, %llu ticks\n",
           g_W / 44100.0, (double)g_A / 44100.0, (unsigned long long)g_A, g_O / 44100.0, g_gap / 44.1,
           (unsigned long long)g_holds, (unsigned long long)g_aica_rt_stats.stale_entries,
           g_maxdt / 44.1, (unsigned long long)g_ticks);
    printf("rtsim: window reads %llu (own stores %llu), other sound RAM reads %llu, register accesses %llu, holds %llu,"
           " stores %llu, queue-full drains %llu, chunks %llu\n",
           (unsigned long long)r->win_reads, (unsigned long long)r->win_own, (unsigned long long)r->other_reads,
           (unsigned long long)r->reg_access, (unsigned long long)r->holds, (unsigned long long)r->ops,
           (unsigned long long)r->qfull, (unsigned long long)r->chunks);
}

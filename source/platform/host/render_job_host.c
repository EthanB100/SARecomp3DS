/* The render job's executor on the host runner (core/video/render_job.h): a Win32 thread that runs the jobs one at a
 * time, in order, while the emulation thread goes on. It has the 3DS worker's interface and handshake
 * (source/platform/3ds/render_job.c) and exists for the equality check (rjcheck.c): jobs that run later than the
 * STARTRENDER they belong to, on another core, while the guest runs on.
 *
 * The worker runs with the same FPU mode as the emulation thread: flush-to-zero and denormals-are-zero, round to
 * nearest (main.c sets them on its own thread, which Windows does not pass on to a new one). SA_RJ_NO_FTZ=1 leaves
 * the worker's mode at the default, to show what the check sees when the modes differ (a negative control). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <immintrin.h>
#include <process.h>
#include <windows.h>
#undef FORCEINLINE /* core types.h has its own */

#include "core/video/render_job.h"
#include "core/video/ta.h"

static void *g_go, *g_done;           /* auto-reset events */
static void *g_th;
static volatile LONG g_pending, g_quit, g_started;
static RenderJobFn g_fn;
static void *g_arg;
static RenderJobStats g_st;
static int g_on, g_no_ftz;
static long long g_qf;
static volatile unsigned g_last_us;
static volatile double g_end_us;      /* when the last job ended: the worker's, read after the join */
static RenderJobSpan g_span;
static int g_unsummed;
volatile int g_render_job_step;

static const char *const k_step[RJ_STEP_N] = {"idle", "order", "uniforms", "hud", "loop", "flush", "release", "decode"};
const char *render_job_step_name(int step) { return step >= 0 && step < RJ_STEP_N ? k_step[step] : "?"; }

static double now_us(void) {
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1e6 / (double)g_qf;
}

static unsigned __stdcall rj_main(void *arg) {
    (void)arg;
    if (!g_no_ftz) {
        _MM_SET_FLUSH_ZERO_MODE(_MM_FLUSH_ZERO_ON);
        _MM_SET_DENORMALS_ZERO_MODE(_MM_DENORMALS_ZERO_ON);
    }
    InterlockedExchange(&g_started, 1);
    for (;;) {
        WaitForSingleObject(g_go, INFINITE);
        if (g_quit) break;
        if (!InterlockedCompareExchange(&g_pending, 1, 1)) continue; /* a stale signal */
        const double t0 = now_us();
        g_fn(g_arg);
        g_end_us = now_us();
        g_last_us = (u32)(g_end_us - t0);
        InterlockedExchange(&g_pending, 0);
        SetEvent(g_done);
    }
    return 0;
}

int render_job_init(void) {
    if (g_on) return 1;
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    g_qf = f.QuadPart;
    g_no_ftz = getenv("SA_RJ_NO_FTZ") && strcmp(getenv("SA_RJ_NO_FTZ"), "0");
    g_go = CreateEventA(NULL, FALSE, FALSE, NULL);
    g_done = CreateEventA(NULL, FALSE, FALSE, NULL);
    g_quit = 0;
    g_pending = 0;
    memset(&g_st, 0, sizeof g_st);
    memset(&g_span, 0, sizeof g_span);
    g_th = (void *)_beginthreadex(NULL, 0, rj_main, NULL, 0, NULL);
    if (!g_th) return 0;
    while (!g_started) Sleep(0);
    g_on = 1;
    g_ta_job_wait = render_job_join;
    return 1;
}

void render_job_join(void) {
    if (!g_on) return;
    const double want = g_unsummed ? now_us() : 0; /* the first join after a post: its job is wanted now */
    int waited = 0;
    if (InterlockedCompareExchange(&g_pending, 0, 0)) {
        const double t0 = now_us();
        waited = 1;
        while (InterlockedCompareExchange(&g_pending, 0, 0)) WaitForSingleObject(g_done, 1);
        const u32 us = (u32)(now_us() - t0);
        g_st.join_waits++;
        g_st.wait_us += us;
        if (us > g_st.wait_max_us) g_st.wait_max_us = us;
    }
    if (g_unsummed) { /* the ended job's run time into the totals */
        g_unsummed = 0;
        g_st.run_us += g_last_us;
        if (g_last_us > g_st.run_max_us) g_st.run_max_us = g_last_us;
        render_job_span_add(&g_span, g_last_us, want > g_end_us ? (u32)(want - g_end_us) : 0, waited);
    }
}

void render_job_post(RenderJobFn fn, void *arg) {
    g_st.jobs++;
    if (!g_on) {
        g_st.inline_jobs++;
        fn(arg);
        return;
    }
    render_job_join();
    g_fn = fn;
    g_arg = arg;
    g_unsummed = 1;
    InterlockedExchange(&g_pending, 1);
    SetEvent(g_go);
}

int render_job_busy(void) { return g_on && InterlockedCompareExchange(&g_pending, 0, 0); }

void render_job_stats(RenderJobStats *s) { *s = g_st; }

void render_job_span(RenderJobSpan *s) {
    *s = g_span;
    memset(&g_span, 0, sizeof g_span);
}

void render_job_state(RenderJobState *s) {
    s->on = g_on;
    s->busy = g_on && InterlockedCompareExchange(&g_pending, 0, 0);
    s->step = g_render_job_step;
    s->running_ms = 0;
    s->jobs = g_st.jobs;
}

void render_job_exit(void) {
    if (!g_on) return;
    render_job_join();
    g_ta_job_wait = NULL;
    g_on = 0;
    g_quit = 1;
    SetEvent(g_go);
    WaitForSingleObject(g_th, INFINITE);
    CloseHandle(g_th);
    g_th = NULL;
}

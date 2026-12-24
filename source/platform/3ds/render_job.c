/* The render job's worker (core/video/render_job.h; docs/design/fast-apps.md "Render job"): one libctru thread on core 2 that
 * runs the renderer's jobs, one at a time and in order, while the emulation thread (core 0) goes on with the game.
 * The renderer (pvr_c3d.c) starts it from its init when config render_job is 1 and posts a job from the STARTRENDER
 * hook.
 *
 * Thread: priority one below the main thread's (the sound worker has the main thread's priority; the
 * sound worker is on core 3 and the helper threads on core 1, so this thread has core 2 to itself; if a sound worker
 * or a log writer lands on core 2 by fallback, it is above this thread, or one below it, hwlog.c), core 2 on a New
 * 3DS, 64 KB of stack. A thread that did not start on core 2
 * (the kernel put it on the main core, or an Old 3DS) is stopped again: a job on the emulation thread's own core
 * would only cost it time. Azahar leaves svcGetProcessorID's result unset (whereprof.c, hwlog.c): there the core
 * is not tested, only that the thread ran. libctru starts every thread with FPSCR 0x03000000 (flush to zero,
 * default NaN, round to nearest), which is what the emulation thread has outside sh4_run, where the render hook
 * runs; the worker sets it anyway, because the draw order's results must not depend on it.
 *
 * Handshake (all ordering through the atomics and LightEvents; no lock):
 *   post:  join; write fn/arg; pending = 1 (release); signal go.
 *   worker: wait go; read fn/arg; run; record the run time and when it ended; pending = 0 (release); signal done.
 *   join:  while pending (acquire): wait done, 1 ms at a time (a signal left over from an earlier job only
 *          wakes it once more; it looks at pending again).
 * The job's writes are visible to whoever saw pending == 0 with acquire. Statistics: the worker writes the last run
 * time and its end before pending = 0, and the emulation thread reads them after the join and sums them up, so nothing is
 * read torn (the step is one word). The first join after a post is the moment the job's result is wanted: the time from the
 * job's end to it is the job's rest (render_job.h RenderJobSpan). The worker's stack is filled with a pattern at its
 * start and measured at exit. */
#include <3ds.h>
#include <string.h>

#include "core/video/render_job.h"
#include "core/video/ta.h"
#include "hw.h"

#define RJ_STACK (64 * 1024)

static LightEvent g_rj_go, g_rj_done;
static Thread g_rj_th;
static volatile int g_rj_quit;
static volatile int g_rj_started;     /* the thread ran */
static volatile int g_rj_core = -1;   /* the core it reported */
static int g_rj_on;                   /* the worker runs; post() hands jobs to it */
static RenderJobFn g_rj_fn;
static void *g_rj_arg;
static int g_rj_pending;
static volatile u32 g_rj_last_us;     /* the last job's run time: worker writes, the emulation thread reads after the join */
static volatile u64 g_rj_end;         /* when it ended, the system tick: the same */
static volatile u32 g_rj_t0_ms;       /* the tick (in ms of the system clock) the running job started at */
static int g_rj_unsummed;             /* emulation thread: a job ended whose time is not in the totals yet */
static RenderJobStats g_rj_st;
static RenderJobSpan g_rj_span;       /* emulation thread */
static u8 *g_rj_stack_lo, *g_rj_stack_hi; /* the pattern-filled part of the worker's stack */
volatile int g_render_job_step;

static const char *const k_step[RJ_STEP_N] = {"idle", "order", "uniforms", "hud", "loop", "flush", "release", "decode"};
const char *render_job_step_name(int step) { return step >= 0 && step < RJ_STEP_N ? k_step[step] : "?"; }

static inline u32 ticks_us(u64 t) { return (u32)((double)t * (1000000.0 / SYSCLOCK_ARM11)); }
static inline u32 us_since(u64 t0) { return ticks_us(svcGetSystemTick() - t0); }
static inline u32 now_ms(void) { return (u32)(svcGetSystemTick() / (SYSCLOCK_ARM11 / 1000)); }

static void rj_thread(void *arg) {
    (void)arg;
#if defined(__arm__)
    __asm__ volatile("vmsr fpscr, %0" ::"r"(0x03000000u)); /* FZ | DN, round to nearest */
#endif
    {   /* the stack's unused part gets a pattern, to measure what the jobs use */
        u8 *sp = (u8 *)__builtin_frame_address(0);
        g_rj_stack_hi = sp - 256;
        g_rj_stack_lo = sp - (RJ_STACK - 4096);
        memset(g_rj_stack_lo, 0xA5, (size_t)(g_rj_stack_hi - g_rj_stack_lo));
    }
    g_rj_core = (int)svcGetProcessorID();
    g_rj_started = 1;
    while (!g_rj_quit) {
        LightEvent_Wait(&g_rj_go);
        if (g_rj_quit) break;
        if (!__atomic_load_n(&g_rj_pending, __ATOMIC_ACQUIRE)) continue; /* a stale signal */
        const u64 t0 = svcGetSystemTick();
        g_rj_t0_ms = now_ms();
        g_render_job_step = RJ_STEP_ORDER;
        g_rj_fn(g_rj_arg);
        g_render_job_step = RJ_STEP_IDLE;
        const u64 t1 = svcGetSystemTick();
        g_rj_last_us = ticks_us(t1 - t0);
        g_rj_end = t1;
        __atomic_store_n(&g_rj_pending, 0, __ATOMIC_RELEASE);
        LightEvent_Signal(&g_rj_done);
    }
}

int render_job_init(void) {
    if (g_rj_on) return 1;
    if (!g_is_new3ds) {
        hwlog_printf("render_job: not on an Old 3DS (no core 2): jobs run inline\n");
        return 0;
    }
    s32 prio = 0x30;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    prio = prio < 0x3F ? prio + 1 : 0x3F; /* below the sound worker (should it fall back to core 2) */
    LightEvent_Init(&g_rj_go, RESET_ONESHOT);
    LightEvent_Init(&g_rj_done, RESET_ONESHOT);
    g_rj_quit = 0;
    g_rj_started = 0;
    g_rj_core = -1;
    g_rj_pending = 0;
    g_rj_unsummed = 0;
    memset(&g_rj_st, 0, sizeof g_rj_st);
    memset(&g_rj_span, 0, sizeof g_rj_span);
    g_rj_th = threadCreate(rj_thread, NULL, RJ_STACK, prio, 2, false);
    if (!g_rj_th) {
        hwlog_printf("render_job: threadCreate on core 2 failed: jobs run inline\n");
        return 0;
    }
    const u64 t0 = svcGetSystemTick();
    while (!g_rj_started && svcGetSystemTick() - t0 < SYSCLOCK_ARM11 / 2) svcSleepThread(1000000);
    /* a console tells the core; an emulator does not (the id is whatever was in the register): only that it ran */
    if (!g_rj_started || (!g_is_emu && g_rj_core != 2)) {
        hwlog_printf("render_job: the worker %s (core %d): jobs run inline\n", g_rj_started ? "is not on core 2" : "never ran",
                     g_rj_core);
        g_rj_quit = 1;
        LightEvent_Signal(&g_rj_go);
        if (R_SUCCEEDED(threadJoin(g_rj_th, 1000000000ULL))) threadFree(g_rj_th);
        g_rj_th = NULL;
        return 0;
    }
    g_rj_on = 1;
    g_ta_job_wait = render_job_join;
    hwlog_printf("render_job: worker started, core %s, prio 0x%lX (main 0x%lX), stack %d KB\n", g_is_emu ? "unknown (emulator)" : "2",
                 (unsigned long)prio, (unsigned long)(prio - 1), RJ_STACK / 1024);
    return 1;
}

void render_job_join(void) {
    if (!g_rj_on) return;
    const u64 want = g_rj_unsummed ? svcGetSystemTick() : 0; /* the first join after a post: its job is wanted now */
    int waited = 0;
    if (__atomic_load_n(&g_rj_pending, __ATOMIC_ACQUIRE)) {
        const u64 t0 = svcGetSystemTick();
        u32 next_log = 1000;
        waited = 1;
        while (__atomic_load_n(&g_rj_pending, __ATOMIC_ACQUIRE)) {
            LightEvent_WaitTimeout(&g_rj_done, 1000000LL);
            const u32 ms = us_since(t0) / 1000;
            if (ms >= next_log) { /* a stuck worker: say where (the hang report has it too) */
                next_log += 5000;
                hwlog_printf("render_job: join has waited %lu ms for a job in step %s (running %lu ms)\n", (unsigned long)ms,
                             render_job_step_name(g_render_job_step), (unsigned long)(now_ms() - g_rj_t0_ms));
            }
        }
        const u32 us = us_since(t0);
        g_rj_st.join_waits++;
        g_rj_st.wait_us += us;
        if (us > g_rj_st.wait_max_us) g_rj_st.wait_max_us = us;
    }
    if (g_rj_unsummed) { /* the job that ended: its run time into the totals (nothing torn: one word, read after the join) */
        g_rj_unsummed = 0;
        const u32 us = g_rj_last_us;
        g_rj_st.run_us += us;
        if (us > g_rj_st.run_max_us) g_rj_st.run_max_us = us;
        const u64 end = g_rj_end; /* later than `want` when it ended between the two looks */
        render_job_span_add(&g_rj_span, us, want > end ? ticks_us(want - end) : 0, waited);
    }
}

void render_job_post(RenderJobFn fn, void *arg) {
    g_rj_st.jobs++;
    if (!g_rj_on) { /* no worker: here, in the same order */
        g_rj_st.inline_jobs++;
        fn(arg);
        return;
    }
    render_job_join();
    g_rj_fn = fn;
    g_rj_arg = arg;
    g_rj_unsummed = 1;
    __atomic_store_n(&g_rj_pending, 1, __ATOMIC_RELEASE);
    LightEvent_Signal(&g_rj_go);
}

int render_job_busy(void) { return g_rj_on && __atomic_load_n(&g_rj_pending, __ATOMIC_ACQUIRE); }

void render_job_state(RenderJobState *s) {
    s->on = g_rj_on;
    s->busy = g_rj_on && __atomic_load_n(&g_rj_pending, __ATOMIC_RELAXED);
    s->step = g_render_job_step;
    s->running_ms = s->busy ? now_ms() - g_rj_t0_ms : 0;
    s->jobs = g_rj_st.jobs;
}

static u32 stack_used(void) { /* the pattern's lowest overwritten byte */
    if (!g_rj_stack_lo) return 0;
    const u8 *p = g_rj_stack_lo;
    while (p < g_rj_stack_hi && *p == 0xA5) p++;
    return (u32)(g_rj_stack_hi - p) + 256;
}

void render_job_stats(RenderJobStats *s) {
    *s = g_rj_st;
    s->stack_used = g_rj_on ? stack_used() : 0;
}

void render_job_span(RenderJobSpan *s) {
    *s = g_rj_span;
    memset(&g_rj_span, 0, sizeof g_rj_span);
}

void render_job_exit(void) {
    if (!g_rj_on) return;
    render_job_join();
    hwlog_printf("render_job: exit: %lu jobs, stack used %lu of %d bytes\n", (unsigned long)g_rj_st.jobs, (unsigned long)stack_used(),
                 RJ_STACK);
    g_ta_job_wait = NULL;
    g_rj_on = 0;
    g_rj_quit = 1;
    LightEvent_Signal(&g_rj_go);
    if (R_SUCCEEDED(threadJoin(g_rj_th, 2000000000ULL))) threadFree(g_rj_th);
    g_rj_th = NULL;
}

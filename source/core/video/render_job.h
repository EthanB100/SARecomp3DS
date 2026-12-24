#pragma once
/* The render job's executor (docs/design/fast-apps.md "Render job"): a worker that runs one job at a time, in order,
 * off the emulation thread. Two implementations with this interface: source/platform/3ds/render_job.c (a libctru
 * thread on core 2, priority just below the sound worker) and source/platform/host/render_job_host.c (a Win32
 * thread, for the host's equality check).
 *
 * The protocol of the renderer's hook (ta.h "the render job"), on the emulation thread:
 *   1. render_job_join()         the previous job (the frame two jobs ago has long been released)
 *   2. ... the emulation thread's part of the new frame ...
 *   3. render_job_post(fn, arg)  the new job; fn(arg) ends with ta_frame_release(frame)
 * The job runs on the worker thread with the same FPU mode as the emulation thread outside sh4_run (round to
 * nearest, flush to zero; the worker sets it). At most one job is in flight: post() joins a job still running. */
#include "core/types.h"

typedef void (*RenderJobFn)(void *arg);

/* The step the job is in, written by the job (render_job_step), read by the join's watchdog line and by the hang
 * report: a stuck worker shows where. Plain stores of one word; nothing orders them. */
enum { RJ_STEP_IDLE, RJ_STEP_ORDER, RJ_STEP_UNIFORMS, RJ_STEP_HUD, RJ_STEP_LOOP, RJ_STEP_FLUSH, RJ_STEP_RELEASE, RJ_STEP_DECODE, RJ_STEP_N };
extern volatile int g_render_job_step;
#define render_job_step(n) (g_render_job_step = (n))
const char *render_job_step_name(int step);

typedef struct RenderJobStats {
    u32 jobs;           /* posted */
    u32 inline_jobs;    /* ... of them run on the calling thread (no worker) */
    u32 join_waits;     /* join()/post() calls that had to wait for a running job */
    u64 run_us;         /* total run time of the jobs, microseconds (summed by the emulation thread at each join) */
    u64 wait_us;        /* total time the callers waited for them */
    u32 run_max_us;
    u32 wait_max_us;
    u32 stack_used;     /* the most of the worker's stack a job has used, bytes (0: not measured) */
} RenderJobStats;

/* The jobs that were joined since the last render_job_span: how long they took and how much room there was behind them.
 * A job's rest is the time from its end to the first join after its post, the moment the emulation thread wants it: 0
 * when that join had to wait. The least rest of a second is what the worker's core has left in its worst picture. */
#define RENDER_JOB_TIGHT_US 3000u
typedef struct RenderJobSpan {
    u32 jobs;
    u32 run_us, run_max_us;     /* their run time: the sum, the longest */
    u32 rest_min_us;            /* the least rest (0 with no job) */
    u32 tight;                  /* jobs with a rest under RENDER_JOB_TIGHT_US, the waited ones among them */
    u32 waits;                  /* jobs a join waited for */
} RenderJobSpan;
void render_job_span(RenderJobSpan *s); /* emulation thread; the next span begins */
/* the executors': a job that was joined */
static inline void render_job_span_add(RenderJobSpan *s, u32 run_us, u32 rest_us, int waited) {
    if (waited) rest_us = 0;
    s->run_us += run_us;
    if (run_us > s->run_max_us) s->run_max_us = run_us;
    if (!s->jobs || rest_us < s->rest_min_us) s->rest_min_us = rest_us;
    s->tight += rest_us < RENDER_JOB_TIGHT_US;
    s->waits += waited != 0;
    s->jobs++;
}

/* What the hang report prints about the worker (any thread; a racy snapshot on purpose). */
typedef struct RenderJobState {
    int on;             /* the worker exists */
    int busy;           /* a job is posted and has not ended */
    int step;           /* RJ_STEP_* */
    u32 running_ms;     /* how long the current job has been running (0: none) */
    u32 jobs;
} RenderJobState;
void render_job_state(RenderJobState *s);

/* Starts the worker (once). Returns 1 when jobs run on a worker thread (from now on), 0 when there is none: the
 * platform then keeps g_ta_job_deferred at 0 and the renderer builds inline. On success it also sets
 * g_ta_job_wait to render_job_join. */
int render_job_init(void);
/* A job: run fn(arg) on the worker, after joining the previous one. With no worker: runs it here. */
void render_job_post(RenderJobFn fn, void *arg);
/* Blocks until the job in flight (if any) has ended. Emulation thread only. Logs a line after a second of waiting
 * (and every five seconds after) with the job's step; never gives up. */
void render_job_join(void);
/* 1 while a job is posted and has not ended (a check, no wait). */
int render_job_busy(void);
void render_job_stats(RenderJobStats *s);
/* Joins, stops the worker. */
void render_job_exit(void);

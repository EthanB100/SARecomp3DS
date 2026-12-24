/* Check of the sound output's two dealings with libctru's sound thread (source/platform/3ds/audio.c), run on the PC: host
 * only, no game data. The thread wakes at every DSP frame, 204.55 times a second, on another core than the game.
 *
 * - The exit (audio_exit). libctru's ndspExit waits for that thread, and then for the DSP, without a limit. The model
 *   below has the four states the thread can be in: awake; awake after Close in the HOME Menu, when it sleeps between two
 *   calls; parked for HOME or the lid; waiting for a DSP that says nothing more. In the last two ndspExit never returns,
 *   so the game must close without it, soon, and keep the buffers that the DSP may read.
 * - The two counts of the log's aud: line (dsp_counts): over many seconds no frame is lost or counted twice, also when the
 *   thread adds one while the game's thread is reading.
 *
 * audio_dsp_frag.inc is cut out of audio.c unchanged by tests/cut_functions.py: dsp_frame_cb, dsp_counts, dsp_alive and
 * audio_exit. tests/run.sh also builds a copy whose exit does not ask for the sign, and one whose reset sets the count to
 * 0, as earlier versions did: both must fail.
 * usage: audio_dsp     exit code: 1 if any check failed. */
#include <setjmp.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/types.h"

static int g_checks, g_failed;
static void check(int ok, const char *what, int a, int b) {
    g_checks++;
    if (ok) return;
    if (g_failed++ < 20) printf("  FAIL %s (%d, %d)\n", what, a, b);
}

/* ---- the console's side ---- */
#define FRAME_US 4889 /* 160 samples at 32,728 Hz */
enum { AWAKE, CLOSED, PARKED, SILENT, STATES }; /* the four states above, the first number of a failed check */
static int g_state;
static u32 g_now, g_next;           /* us; the thread's next call */
static u32 g_dropped;               /* the DSP's own count */
static int g_late_call;             /* a call that comes while the counts are read */
static int g_exits, g_frees, g_clears, g_logs;
static void (*g_cb)(void *);
static jmp_buf g_hangs;
static volatile u32 g_dsp_frames;   /* audio.c's, as g_ndsp_seen, g_audio_ok and g_abuf */
static volatile int g_ndsp_seen;
static int g_audio_ok;
static s16 g_buf[4], *g_abuf;

static void svcSleepThread(s64 ns) {
    g_now += (u32)(ns / 1000);
    while ((g_state == AWAKE || g_state == CLOSED) && g_next <= g_now) {
        if (g_cb) g_cb(NULL);
        g_next += FRAME_US;
    }
}
static s32 svcGetProcessorID(void) { return 2; }
static void ndspSetCallback(void (*cb)(void *), void *arg) { (void)arg; g_cb = cb; }
static void ndspChnWaveBufClear(int ch) { g_clears += ch == 0; }
static u32 ndspGetDroppedFrames(void) {
    if (g_late_call && g_cb) g_cb(NULL);
    return g_dropped;
}
static void ndspExit(void) {
    if (g_state == PARKED || g_state == SILENT) longjmp(g_hangs, 1); /* threadJoin(..., U64_MAX) */
    g_exits++;
}
static void linearFree(void *p) { g_frees += p == (void *)g_buf; }
static void hwlog_printf(const char *fmt, ...) {
    char line[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    g_logs += strncmp(line, "exit: ", 6) == 0 && line[strlen(line) - 1] == '\n';
}

#include "audio_dsp_frag.inc"

/* The exit in one state, the thread's next call first_us away: what it did, and that it came back in time. */
static void leave(int state, u32 first_us) {
    g_state = state;
    g_now = 1000000;
    g_next = g_now + first_us;
    g_exits = g_frees = g_clears = g_logs = 0;
    g_audio_ok = 1;
    g_abuf = g_buf;
    ndspSetCallback(dsp_frame_cb, NULL);
    if (setjmp(g_hangs)) {
        check(0, "the game never closes", state, (int)first_us);
        return;
    }
    const u32 t0 = g_now;
    audio_exit();
    const int us = (int)(g_now - t0), sign = state == AWAKE || state == CLOSED;
    check(g_exits == sign, "ndspExit once with a sign of the DSP, not without", state, g_exits);
    check(g_frees == sign, "the buffers go only once the DSP is done with them", state, g_frees);
    check(g_logs == !sign, "a line in the log when it is left out", state, g_logs);
    check(!sign || (!g_cb && g_clears == 1), "the callback and the queue are taken back first", state, g_clears);
    check(us <= (sign ? (int)first_us + 1000 : 250000), "the time it takes", state, us);
    check(!g_audio_ok, "the sound is off", state, g_audio_ok);
    const int n = g_exits + g_frees + g_logs;
    audio_exit();
    check(g_exits + g_frees + g_logs == n && (int)(g_now - t0) == us, "a second call does nothing", state, n);
}

int main(void) {
    for (int state = 0; state < STATES; state++)
        for (u32 us = 1; us <= FRAME_US; us += 47) leave(state, us);
    for (u32 us = FRAME_US; us < 60000; us += 911) leave(AWAKE, us); /* a wake-up from HOME or the lid that takes longer */

    g_audio_ok = 0; /* without the DSP's firmware there is nothing to end */
    g_exits = g_frees = g_logs = 0;
    audio_exit();
    check(!g_exits && !g_frees && !g_logs, "no sound, nothing to end", g_exits, g_frees);

    /* the log's counts: seconds of 0 to 255 calls, some of them dropped, one more call now and then while they are read */
    u32 seen, dropped, all_seen = 0, all_dropped = 0, calls = 0;
    ndspSetCallback(dsp_frame_cb, NULL);
    dsp_counts(&seen, &dropped, 1); /* from here on */
    srand(1);
    for (int i = 0; i < 20000; i++) {
        const u32 n = (u32)rand() & 255u, d = rand() % 8 ? 0 : (u32)rand() % 5u;
        for (u32 k = 0; k < n; k++) g_cb(NULL);
        g_dropped += d;
        g_late_call = rand() % 4 == 0;
        calls += n + (u32)g_late_call;
        if (rand() % 16 == 0) { /* read without a reset: the same again */
            const int late = g_late_call;
            u32 s2, d2;
            g_late_call = 0;
            dsp_counts(&s2, &d2, 0);
            dsp_counts(&seen, &dropped, 0);
            check(s2 == seen && d2 == dropped, "a look changes nothing", (int)s2, (int)seen);
            g_late_call = late;
        }
        dsp_counts(&seen, &dropped, 1);
        all_seen += seen;
        all_dropped += dropped;
        check(seen <= n + 1 && dropped == d, "a second's counts", (int)seen, (int)n);
    }
    g_late_call = 0;
    dsp_counts(&seen, &dropped, 1); /* the calls that came during the last reading */
    all_seen += seen;
    check(all_seen == calls && all_dropped == g_dropped, "no frame lost or counted twice", (int)all_seen, (int)calls);

    printf("audio_dsp: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}

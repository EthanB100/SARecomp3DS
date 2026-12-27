/* Host test of the wait for the graphics chip (pvr_c3d.c gpu_frame_begin, gpu_waited_ms, gpu_kick_queue, cut out
 * unchanged by tests/cut_functions.py) against a model of the chip, of GSP, of libctru's command queue and of Luma's menu,
 * which stops the app's threads and GSP's while the clock and the chip run on. No game data.
 *   1. play: pictures of 5 to 900 ms, no menu: no recovery, no line in the log, every picture begun on an idle chip;
 *   2. the menu opened at every step of a picture, 2D and 3D, for 0.3 to 600 s: the same;
 *   3. a chip that never ends its list: one recovery after two seconds, and the 3D guard called once, in 3D only;
 *   4. the same with the menu open in between: two seconds of the app's own time.
 * tests/run.sh also builds copies that count by the clock, or not at all: they must fail. Exit code: failed checks. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint8_t u8;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int32_t Result;
#define TICKS_PER_MS 268111u
#define C3D_FRAME_NONBLOCK 2
#define EW_C3D_GPU_WAIT 8
typedef struct { u32 data[8]; } gxCmdEntry_s;
typedef struct { gxCmdEntry_s *entries; uint16_t maxEntries, numEntries, curEntry, lastEntry; } gxCmdQueue_s;
enum { CMD_LIST = 1, CMD_FILL = 2, CMD_COPY = 3 };

static int g_fail, g_checks;
#define CHECK(cond, ...) do { g_checks++; if (!(cond)) { if (g_fail++ < 12) { printf("gpu_wait: FAILED: " __VA_ARGS__); printf("\n"); } } } while (0)

/* ---- the model ---- */
static u64 g_now, g_vbl, g_stop0, g_stop1;       /* ticks; the menu is open in [g_stop0, g_stop1) */
static gxCmdEntry_s g_ent[32];
static gxCmdQueue_s g_q = {g_ent, 32, 0, 0, 0}, *g_c3dq = &g_q;
static int g_running, g_should_stop, g_wake;
static struct { u32 id, own; u64 len; } g_fifo[64]; /* GSP's own list of commands; own: a picture's, not the recovery's */
static int g_fh, g_fn, g_hw;                     /* g_hw: the chip works on g_fifo[g_fh] until g_hw_end */
static u64 g_hw_end, g_len[32];
static int g_irq_done, g_irq_vbl, g_kick_irq;
#define NEVER (~0ull)

static int stopped(void) { return g_now >= g_stop0 && g_now < g_stop1; }
static void fifo_push(u32 id, u32 own, u64 len) {
    g_fifo[(g_fh + g_fn) & 63].id = id; g_fifo[(g_fh + g_fn) & 63].own = own; g_fifo[(g_fh + g_fn) & 63].len = len;
    g_fn++;
}
static void queue_pump(void) { /* gxqueue.c: at most three commands with GSP */
    int n = g_q.lastEntry + 3 - g_q.curEntry;
    if (g_should_stop) return;
    while (g_q.curEntry < g_q.numEntries && n-- > 0) { fifo_push(g_ent[g_q.curEntry].data[0], 1, g_len[g_q.curEntry]); g_q.curEntry++; }
}
static void queue_irq(void) {
    g_wake = 1;
    if (!g_running) return;
    g_q.lastEntry++;
    if (g_should_stop) g_running = g_should_stop = 0;
    else if (g_q.lastEntry < g_q.numEntries) queue_pump();
    else g_running = 0;
}
static void model_step(void) { /* to the next thing that happens */
    u64 t = g_vbl;
    if (g_hw && g_hw_end < t) t = g_hw_end;
    if (g_now < g_stop0 && g_stop0 < t) t = g_stop0;
    if (stopped() && g_stop1 < t) t = g_stop1;
    if (t > g_now) g_now = t;
    if (g_hw && g_now >= g_hw_end) { g_hw = 0; g_fh = (g_fh + 1) & 63; g_fn--; g_irq_done++; } /* the chip runs on */
    if (g_now >= g_vbl) { g_vbl += TICKS_PER_MS * 167 / 20; g_irq_vbl = 1; } /* both screens': 120 a second */
    if (stopped()) return;
    if (g_kick_irq) { g_kick_irq = 0; queue_irq(); }
    while (g_irq_done) { g_irq_done--; queue_irq(); }
    if (g_irq_vbl) { g_irq_vbl = 0; g_wake = 1; }
    if (!g_hw && g_fn) { g_hw = 1; g_hw_end = g_fifo[g_fh].len == NEVER ? NEVER : g_now + g_fifo[g_fh].len; }
}

/* ---- what the functions call ---- */
static u64 svcGetSystemTick(void) { return g_now; }
static u32 g_wakes_n;
static void gspWaitForAnyEvent(void) {
    g_wake = 0;
    while (!g_wake) model_step();
    if (++g_wakes_n > 5000) { printf("gpu_wait: FAILED: a chip that hangs is waited for without an end\n"); exit(1); } /* 40 s of wakes */
}
static int g_begun_busy;
static int C3D_FrameBegin(u8 flags) {
    (void)flags;
    if (g_running) return 0;
    for (int i = 0; i < g_fn; i++) if (g_fifo[(g_fh + i) & 63].own) { g_begun_busy++; break; }
    g_q.numEntries = g_q.curEntry = g_q.lastEntry = 0;
    return 1;
}
static void gxCmdQueueStop(gxCmdQueue_s *q) { (void)q; if (g_running) g_should_stop = 1; }
static Result gspSubmitGxCommand(const u32 cmd[8]) { (void)cmd; g_kick_irq = 1; return 0; } /* a fill engine of its own */
static u32 g_emu_where, g_emu_wakes, g_gpu_waits_long, g_gpu_kicks, g_gpu_kicks_ok, g_hw_frame, g_buf[64], *g_gpu_kick_buf = g_buf;
static volatile u64 g_gpu_wait_t0;
static u64 g_frame_t0;
static struct { u32 at; } g_eswap;
static int g_s3d_prev_pair, g_hw_paused, g_guard, g_lines;
static u64 g_wait0, g_kick_at;
static u32 emu_where_set(u32 w) { const u32 o = g_emu_where; g_emu_where = w; return o; }
static void gpu_log_wait(const char *what, u32 ms) { (void)what; (void)ms; g_lines++; }
static void pvr_c3d_gpu_dump(void) {}
static void hwlog_flush(void) {}
static void gpu_log_regs(void) {}
static void top_fb_lost(void) {}
static void s3d_guard_stuck(u32 ms) { (void)ms; g_guard++; }
#define hwlog_printf(...) ((void)(g_kick_at = g_now))

#include "gpu_wait_def.inc"
#include "gpu_wait_fn.inc"
static void gpu_frame_begin(void) {
#include "gpu_wait_body.inc"
}

/* ---- the checks ---- */
static void reset(void) {
    g_wakes_n = 0;
    g_now = 1000000; g_vbl = g_now + 77777; g_stop0 = g_stop1 = NEVER;
    memset(&g_fifo, 0, sizeof g_fifo);
    g_q.numEntries = g_q.curEntry = g_q.lastEntry = 0;
    g_running = g_should_stop = g_wake = g_fh = g_fn = g_hw = g_irq_done = g_irq_vbl = g_kick_irq = 0;
    g_begun_busy = g_guard = g_lines = 0;
    g_gpu_kicks = g_gpu_kicks_ok = g_gpu_waits_long = 0; g_kick_at = 0; g_gpu_wait_t0 = 0;
}
static void idle_us(u32 us) { const u64 e = g_now + (u64)us * TICKS_PER_MS / 1000; while (g_now < e || stopped()) model_step(); }
static void picture(int pair, u64 draw) { /* a fill, the list, an eye or two and the bottom screen */
    static const u32 us[2] = {1200, 900};
    int n = 0;
    g_ent[n].data[0] = CMD_FILL; g_len[n++] = TICKS_PER_MS * 4 / 10;
    g_ent[n].data[0] = CMD_LIST; g_len[n++] = draw;
    for (int i = 0; i <= pair; i++) { g_ent[n].data[0] = CMD_COPY; g_len[n++] = (u64)us[pair] * TICKS_PER_MS / 1000; }
    g_ent[n].data[0] = CMD_COPY; g_len[n++] = TICKS_PER_MS * 6 / 10;
    g_q.numEntries = (uint16_t)n;
    g_s3d_prev_pair = pair;
    g_running = 1;
    queue_pump();
}
static void quiet(const char *what, int pair, u32 a, u32 b) {
    CHECK(!g_gpu_kicks && !g_guard && !g_begun_busy && !g_lines && !g_gpu_wait_t0,
          "%s, %s, %u, %u: %u recoveries, 3D switched off %d times, %d pictures begun on a busy chip, %d lines", what,
          pair ? "3D" : "2D", a, b, g_gpu_kicks, g_guard, g_begun_busy, g_lines);
}

int main(void) {
    static const u32 k_draw[] = {5, 16, 30, 45, 83, 250, 900}, k_open[] = {300, 999, 1999, 2001, 5000, 60000, 600000};
    int in_wait = 0, opened = 0;
    for (int pair = 0; pair < 2; pair++) {
        for (u32 d = 0; d < 7; d++) { /* 1 */
            reset();
            for (int i = 0; i < 20; i++) { gpu_frame_begin(); picture(pair, (u64)k_draw[d] * TICKS_PER_MS); idle_us(3000 + 700 * (u32)i); }
            quiet("play, ms of drawing", pair, k_draw[d], 0);
        }
        for (u32 o = 0; o < 7; o++) /* 2 */
            for (u32 at = 0; at < 48000; at += 250) {
                reset();
                for (int i = 0; i < 6; i++) {
                    gpu_frame_begin();
                    picture(pair, 30ull * TICKS_PER_MS);
                    if (i == 2) { g_stop0 = g_now + (u64)at * TICKS_PER_MS / 1000; g_stop1 = g_stop0 + (u64)k_open[o] * TICKS_PER_MS; opened++; }
                    idle_us(9000);
                    if (i == 2 && g_stop0 > g_now) in_wait++;
                }
                quiet("Luma's menu, ms open, us into the picture", pair, k_open[o], at);
            }
        for (int menu = 0; menu < 2; menu++) { /* 3, 4 */
            reset();
            gpu_frame_begin();
            picture(pair, NEVER);
            idle_us(9000);
            g_wait0 = g_now;
            if (menu) { g_stop0 = g_now + 700ull * TICKS_PER_MS; g_stop1 = g_stop0 + 30000ull * TICKS_PER_MS; }
            gpu_frame_begin();
            const u32 ms = (u32)((g_kick_at - g_wait0) / TICKS_PER_MS) - (menu ? 30000u : 0u);
            CHECK(g_gpu_kicks == 1 && g_gpu_kicks_ok == 1 && g_guard == pair, "a chip that hangs, %s, menu %d: %u recoveries (%u worked), 3D switched off %d times",
                  pair ? "3D" : "2D", menu, g_gpu_kicks, g_gpu_kicks_ok, g_guard);
            CHECK(ms >= 1880 && ms <= 2020, "a chip that hangs, %s, menu %d: the recovery came after %u ms of the app's own time", pair ? "3D" : "2D", menu, ms);
        }
    }
    CHECK(in_wait > opened / 2, "the menu was opened %d times, only %d of them in the wait or after it", opened, in_wait);
    printf("gpu_wait: %s: %d checks, %d failed; Luma's menu opened %d times\n", g_fail ? "FAILED" : "OK", g_checks, g_fail, opened);
    return g_fail > 125 ? 125 : g_fail;
}

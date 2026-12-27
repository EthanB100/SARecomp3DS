/* The fast runtime's proof of a wait (source/core/idle_skip.c idle_probe_pass; fast.c "proven waits";
 * docs/design/fast-runtime.md "Waits the table does not list"). Small SH-4 loops in main RAM, run by the real
 * interpreter and its observing copy, on the core alone (no disc, no snapshot, no generated code):
 *
 * - proven: a wait that calls a status routine (a stack push and pop each pass, the shape of the game's card waits),
 *   and one whose start lies in an inner loop (the first arrival back is in another state); a wait that reads a
 *   stopped timer;
 * - not proven: a start whose state never comes back (the return address not yet the loop's), a loop that leaves;
 * - not proven, by the reason the certificate gives: a pass that counts in a register, one that counts in RAM, one
 *   that reads a running timer, one that stores to a device register, one that stores into a line of watched code;
 * - every probe, proven or not, leaves the CPU structure and all of main RAM exactly as they were, and the device
 *   register it would have stored to unchanged;
 * - the host's negative control (g_is_probe_unsafe) proves the counting loop: the state check is what refuses it.
 *
 * And the clock of the runtime's watchdog on the PC (host/threadtime.h), which decides whether a field was too long: it
 * goes on while this thread works and stands still while it does not run, however full the PC is.
 *
 * Prints one OK or FAIL line last; exit code = failures. */
#include "core/sh4.h"
#include "core/idle_skip.h"
#include "core/hw/mem.h"
#ifdef _WIN32
#include "platform/host/threadtime.h"
__declspec(dllimport) void __stdcall Sleep(unsigned long ms);
#endif

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

void dc_log(const char *fmt, ...) { (void)fmt; }
volatile int g_render_job_step;

static int g_fails, g_checks;
static void expect(int ok, const char *what) {
    g_checks++;
    if (!ok) { g_fails++; printf("FAIL: %s\n", what); }
}

#define A 0x8C010000u   /* the loops */
#define F 0x8C010100u   /* the status routine */
#define FLAG 0x8C020000u
#define CNT 0x8C020040u
#define STACK 0x8C0F0000u

static void put16(u32 a, u16 v) { memcpy(g_ram_arr + (a & (RAM_SIZE - 1)), &v, 2); }
static void prog(const u16 *w, int n) { for (int i = 0; i < n; i++) put16(A + 2u * (u32)i, w[i]); }

static u8 *g_ram_before;
static Sh4 g_cpu_before;

/* One probe from pc with the registers set, after `warm` instructions of the real interpreter (the runtime probes a
 * loop that has run: its passes have reached their steady state); returns its result, checks that nothing changed. */
static u32 g_t = 1; /* the T bit at the start (the loops' last test) */
static int probe_at(const char *name, u32 pc, u32 r0, u32 r3, u32 pr, s32 warm) {
    Sh4 *c = &g_cpu;
    c->pc = pc;
    c->r[0] = r0;
    c->r[1] = FLAG;
    c->r[2] = F;
    c->r[3] = r3;
    c->r[4] = CNT;
    c->r[5] = 0xFFD8000Cu; /* TMU channel 0's counter */
    c->r[6] = 0xFFD80008u; /* TMU channel 0's constant register */
    c->r[7] = 0;
    c->r[15] = STACK;
    c->pr = pr;
    c->sr = 0x400000F0u | g_t; /* privileged, interrupts masked */
    c->irq_dirty = 0;
    c->stop = 0;
    c->sleeping = 0;
    if (warm) sh4_run(c, warm);
    c->stop = 0;
    c->irq_dirty = 0;
    memcpy(g_ram_before, g_ram_arr, RAM_SIZE);
    g_cpu_before = *c;
    u32 tcor = mem_read32(0xFFD80008u);
    int r = idle_probe_pass(c);
    char what[160];
    snprintf(what, sizeof what, "%s: the CPU structure is as before the probe", name);
    expect(!memcmp(&g_cpu_before, c, sizeof *c), what);
    snprintf(what, sizeof what, "%s: main RAM is as before the probe", name);
    expect(!memcmp(g_ram_before, g_ram_arr, RAM_SIZE), what);
    snprintf(what, sizeof what, "%s: TCOR0 is as before the probe", name);
    expect(mem_read32(0xFFD80008u) == tcor, what);
    return r;
}

static int probe(const char *name, u32 r0, u32 pr) { return probe_at(name, A, r0, 0, pr, 1000); }

static void result(const char *name, int got, int want) {
    char what[160];
    snprintf(what, sizeof what, "%s: result %d (want %d)", name, got, want);
    expect(want ? got == want : got < 0, what); /* 0: any refusal */
}

int main(void) {
    g_ram_before = (u8 *)malloc(RAM_SIZE);
    if (!g_ram_before || !mem_init()) { printf("proven_wait_check: no memory\n"); return 1; }
    sh4_init_tables();
    g_recomp_enabled = 0;
    /* the status routine: sts.l pr,@-r15 ; mov.l @r1,r0 ; lds.l @r15+,pr ; rts ; nop */
    static const u16 k_f[] = {0x4F22, 0x6012, 0x4F26, 0x000B, 0x0009};
    for (int i = 0; i < 5; i++) put16(F + 2u * (u32)i, k_f[i]);
    const int L = -(IS_REJ_LONG + 1), RD = -(IS_REJ_SLOW_READ + 1), ST = -(IS_REJ_SLOW_STORE + 1),
              CODE = -(IS_REJ_CODE + 1);

    /* 1. the card wait's shape: A: jsr @r2 ; nop ; tst r0,r0 ; bt A (the flag stays 0) */
    static const u16 k1[] = {0x420B, 0x0009, 0x2008, 0x89FB};
    prog(k1, 4);
    result("status wait", probe("status wait", 0, A + 4), 1);
    result("status wait, from a state that does not come back", probe_at("status wait, cold", A, 0, 0, 0, 0), L);
    /* the flag set: the loop leaves, it is no wait */
    memset(g_ram_arr + (FLAG & (RAM_SIZE - 1)), 1, 4);
    result("status wait, flag set", probe("status wait, flag set", 0, A + 4), 0);
    memset(g_ram_arr + (FLAG & (RAM_SIZE - 1)), 0, 4);

    /* 2. a register counter: A: add #1,r3 ; mov.l @r1,r0 ; tst r0,r0 ; bt A */
    static const u16 k2[] = {0x7301, 0x6012, 0x2008, 0x89FB};
    prog(k2, 4);
    result("register counter", probe("register counter", 0, 0), L);
    g_is_probe_unsafe = 1;
    result("register counter, negative control", probe("register counter, unsafe", 0, 0), 1);
    g_is_probe_unsafe = 0;

    /* 3. a RAM counter: A: mov.l @r4,r3 ; add #1,r3 ; mov.l r3,@r4 ; mov.l @r1,r0 ; tst r0,r0 ; bt A */
    static const u16 k3[] = {0x6342, 0x7301, 0x2432, 0x6012, 0x2008, 0x89F9};
    prog(k3, 6);
    result("RAM counter", probe("RAM counter", 0, 0), L);

    /* 4. a timer read: A: mov.l r7,@r4 ; mov.l @r5,r0 ; tst r0,r0 ; bf A (the counter is not 0; the store keeps the
     * idle detector, which takes loops without stores, out of it) */
    static const u16 k4[] = {0x2472, 0x6052, 0x2008, 0x8BFB};
    prog(k4, 4);
    memset(g_ram_arr + (CNT & (RAM_SIZE - 1)), 0, 4);
    mem_write32(0xFFD8000Cu, 1234);
    g_t = 0;
    result("stopped timer", probe("stopped timer", 1234, 0), 1);
    mem_write8(0xFFD80004u, 1); /* TSTR: channel 0 runs */
    result("running timer", probe("running timer", 1234, 0), RD);
    mem_write8(0xFFD80004u, 0);
    g_t = 1;

    /* 5. a device store: A: mov.l r0,@r6 ; mov.l @r1,r0 ; tst r0,r0 ; bt A (TCOR0 must keep its value) */
    static const u16 k5[] = {0x2602, 0x6012, 0x2008, 0x89FB};
    prog(k5, 4);
    mem_write32(0xFFD80008u, 0x55AA55AAu);
    result("device store", probe("device store", 0, 0), ST);

    /* 6. a store into watched code: A: mov.l r0,@r4 ; mov.l @r1,r0 ; tst r0,r0 ; bt A, the counter's line watched */
    static const u16 k6[] = {0x2402, 0x6012, 0x2008, 0x89FB};
    prog(k6, 4);
    memset(g_ram_arr + (CNT & (RAM_SIZE - 1)), 0x77, 4);
    g_code_line[(CNT & (RAM_SIZE - 1)) >> 5] = 1;
    result("store into code", probe_at("store into code", A, 0, 0, 0, 0), CODE);
    g_code_line[(CNT & (RAM_SIZE - 1)) >> 5] = 0;
    /* the same store unwatched writes 0 over 0x77: the pass changes RAM once, so its start never comes back */
    memset(g_ram_arr + (CNT & (RAM_SIZE - 1)), 0x77, 4);
    result("store, unwatched, first pass", probe_at("store, unwatched", A, 0, 0, 0, 0), L);
    memset(g_ram_arr + (CNT & (RAM_SIZE - 1)), 0, 4);
    result("store, unwatched, same value", probe("store, same value", 0, 0), 1);

    /* 7. an inner loop through the start: A: mov #2,r3 ; B: dt r3 ; bf B ; mov.l @r1,r0 ; tst r0,r0 ; bt A, probed at B
     * with r3 = 2 (the first arrival back at B has r3 = 1, the next 2) */
    static const u16 k7[] = {0xE302, 0x4310, 0x8BFD, 0x6012, 0x2008, 0x89F9};
    prog(k7, 6);
    result("inner loop", probe_at("inner loop", A + 2, 0, 2, 0, 0), 1);

#ifdef _WIN32
    /* the watchdog's clock: 300 ms of work pass on it (within a minute of trying, on the fullest PC), half a second of
     * waiting does not (the gates' limit is 2,000) */
    const time_t t0 = time(NULL);
    unsigned long long a = thread_ms(), b = a;
    expect(a > 0, "the watchdog's clock: 0 is no stamp");
    while (b < a + 300 && time(NULL) - t0 < 60) b = thread_ms();
    expect(b >= a + 300, "the watchdog's clock stands while the thread works");
    a = thread_ms();
    Sleep(500);
    b = thread_ms();
    expect(b - a < 100, "the watchdog's clock goes on while the thread waits");
#endif

    printf("proven_wait_check: %d checks, %d failed (7 loops: proven waits, refusals by reason, every probe rolled "
           "back; the watchdog's clock)\n", g_checks, g_fails);
    return g_fails;
}

/* Hardware-test probes (config probe=1; docs/CONSOLE_TESTING.md "Probes"; hwprobe_layout runs with the boot probes,
 * without a key). One call from main.c (hwprobe_run), at boot
 * before dc_boot, in the hardware test only. Timings and rc values for decisions about thread placement
 * and cache flushes; nothing here is read by the emulation, and what it
 * allocates is freed again. Every result is one "probe: ..." line in boot.txt:
 *
 *   probe: core3 ...   svcCreateThread on cores 3 and 2: rc and the core the thread reports
 *   probe: sched ...   how often core 0 is taken away from a busy thread for 30+ us in 200 ms (preemption by the
 *                      system modules: the number to know before moving libctru's threads)
 *   probe: flush ...   svcFlushProcessDataCache against GSPGPU_FlushDataCache: rc and microseconds per
 *                      call for four sizes, after a memset of the whole range
 *   probe: cpu ...     the CPU probes: does PLD fill a line, the cost of a cold literal-pool or
 *                      front-cache load against a move-immediate, bx against b (the chain exit shapes), the flag
 *                      transfer of a float compare, vmov, vpush/vpop of a callee-saved double, vmla chains
 *
 * The probes run on the main thread at the Luma-granted clock; each number is the least of five repeats. Azahar runs
 * them too (the numbers mean nothing there; the lines show the probes work). */
#include "hw.h"

#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#if HWTEST

#define TK_NS(ticks, units) ((double)(ticks) * 1e9 / (double)SYSCLOCK_ARM11 / (double)(units))

/* ---- core 3 and the scheduler ---------------------------------------------------------------------- */

static volatile s32 g_pc_core = -9;
static volatile u32 g_pc_done;
static volatile u64 g_pc_ticks;

static void pc_thread(void *arg) {
    (void)arg;
    g_pc_core = svcGetProcessorID();
    u64 t0 = svcGetSystemTick();
    volatile u32 sink = 0;
    for (u32 i = 0; i < 3000000u; i++) sink += i;
    g_pc_ticks = svcGetSystemTick() - t0 + (sink & 0);
    g_pc_done = 1;
    svcExitThread();
}

/* svcCreateThread by hand: libctru's threadCreate hides the result code */
static void probe_core(int core, s32 prio) {
    const u32 stack_size = 16u << 10;
    u8 *stk = (u8 *)memalign(8, stack_size);
    if (!stk) { hwlog_printf("probe: core%d no stack\n", core); return; }
    Handle h = 0;
    g_pc_core = -9;
    g_pc_done = 0;
    g_pc_ticks = 0;
    Result rc = svcCreateThread(&h, pc_thread, 0, (u32 *)(void *)(stk + stack_size), prio, core);
    if (R_FAILED(rc)) {
        hwlog_printf("probe: core%d svcCreateThread rc %08lX (refused)\n", core, (unsigned long)rc);
        free(stk);
        return;
    }
    u64 t0 = svcGetSystemTick();
    while (!g_pc_done && svcGetSystemTick() - t0 < (u64)SYSCLOCK_ARM11 * 2) svcSleepThread(1000000);
    const int done = (int)g_pc_done;
    if (done) svcWaitSynchronization(h, 1000000000LL);
    svcCloseHandle(h);
    if (done) free(stk); /* (a thread that never finished keeps its stack) */
    hwlog_printf("probe: core%d svcCreateThread rc %08lX created, thread reports core %ld, %s, 3M-add loop %.1f ms\n", core,
                 (unsigned long)rc, (long)g_pc_core, done ? "ran" : "never ran", g_pc_ticks / TICKS_PER_MS);
}

/* a busy loop reading the tick: every jump of 30 us or more is a time the system took the core away */
static void probe_sched(void) {
    const u64 span = SYSCLOCK_ARM11 / 5, gap = SYSCLOCK_ARM11 / 33333; /* 200 ms, 30 us */
    u64 t0 = svcGetSystemTick(), prev = t0, now = t0, lost = 0, mx = 0;
    u32 n = 0;
    do {
        now = svcGetSystemTick();
        u64 d = now - prev;
        if (d >= gap) { n++; lost += d; if (d > mx) mx = d; }
        prev = now;
    } while (now - t0 < span);
    hwlog_printf("probe: sched core %d busy %.0f ms: %lu gaps of 30+ us, %.2f ms lost (%.2f%%), longest %.0f us\n",
                 (int)svcGetProcessorID(), (now - t0) / TICKS_PER_MS, (unsigned long)n, lost / TICKS_PER_MS,
                 100.0 * (double)lost / (double)(now - t0), TK_NS(mx, 1000));
}

/* ---- the flush SVC ------------------------------------------------------------------------------- */

static void probe_flush(void) {
    const u32 max = 1u << 20;
    u8 *buf = (u8 *)linearAlloc(max);
    if (!buf) { hwlog_printf("probe: flush no linear buffer\n"); return; }
    static const u32 sz[4] = {4u << 10, 64u << 10, 256u << 10, 1u << 20};
    char a[160], b[160];
    int na = 0, nb = 0;
    Result rs = 0, rg = 0;
    for (int k = 0; k < 4; k++) {
        u64 ts = 0, tg = 0;
        const int reps = k < 2 ? 16 : 6;
        for (int r = 0; r < reps; r++) {
            memset(buf, 0x5A + r, sz[k]);
            u64 t0 = svcGetSystemTick();
            rs = svcFlushProcessDataCache(CUR_PROCESS_HANDLE, (u32)buf, sz[k]);
            ts += svcGetSystemTick() - t0;
            memset(buf, 0xA5 + r, sz[k]);
            t0 = svcGetSystemTick();
            rg = GSPGPU_FlushDataCache(buf, sz[k]);
            tg += svcGetSystemTick() - t0;
        }
        na += snprintf(a + na, sizeof a - (size_t)na, " %luK %.1f", (unsigned long)(sz[k] >> 10), TK_NS(ts, reps) / 1000.0);
        nb += snprintf(b + nb, sizeof b - (size_t)nb, " %luK %.1f", (unsigned long)(sz[k] >> 10), TK_NS(tg, reps) / 1000.0);
    }
    hwlog_printf("probe: flush svcFlushProcessDataCache rc %08lX us:%s | GSPGPU_FlushDataCache rc %08lX us:%s\n",
                 (unsigned long)rs, a, (unsigned long)rg, b);
    linearFree(buf);
}

/* ---- the CPU probes --------------------------------------------------------------------------------- */

typedef void (*KitFn)(u32 n);
static double g_mhz; /* the core clock the cycle figures use (0: unknown) */

/* ns per unit: the least of five runs of fn(n), units counted by the caller */
static double __attribute__((noinline)) kit(KitFn fn, u32 n, double units) {
    u64 best = ~(u64)0;
    for (int r = 0; r < 5; r++) {
        u64 t0 = svcGetSystemTick();
        fn(n);
        u64 d = svcGetSystemTick() - t0;
        if (d < best) best = d;
    }
    return TK_NS(best, units);
}

static u32 g_sink;

/* PLD: one word of every 32-byte line, then six dependent ops (time for a prefetch to land) */
#define PLD_WALK(NAME, PF)                                                                                            \
    static void __attribute__((noinline)) NAME(u32 n) {                                                                                         \
        const u8 *base = g_kit_buf;                                                                                   \
        u32 s = 1, lines = g_kit_lines;                                                                               \
        for (u32 pass = 0; pass < n; pass++) {                                                                        \
            const u8 *p = base;                                                                                       \
            for (u32 i = 0; i < lines; i++, p += 32) {                                                                \
                PF                                                                                                    \
                u32 v = *(const volatile u32 *)p;                                                                     \
                s = (s ^ v) + (s >> 3);                                                                               \
                s = (s ^ (s << 5)) + 7u;                                                                              \
                s = (s ^ (s >> 11)) + v;                                                                              \
            }                                                                                                         \
        }                                                                                                             \
        g_sink += s;                                                                                                  \
    }
static u8 *g_kit_buf;
static u32 g_kit_lines;
PLD_WALK(pld_none, )
PLD_WALK(pld_128, __asm__ volatile("pld [%0, #128]" ::"r"(p));)
PLD_WALK(pld_256, __asm__ volatile("pld [%0, #256]" ::"r"(p));)

/* a load whose result is used at once: cold = a different 32-byte line every time over 64 KB (past the 16 KB L1D, in
 * the L2), warm = the same line, imm = a move-immediate for comparison; x4 = four cold lines, used together */
static void __attribute__((noinline)) ld_cold(u32 n) {
    const u8 *b = g_kit_buf;
    u32 off = 0, s = 0;
    for (u32 i = 0; i < n; i++) {
        u32 v;
        __asm__ volatile("ldr %0, [%1, %2]" : "=r"(v) : "r"(b), "r"(off));
        s += v;
        off = (off + 32u * 17u) & 0xFFFFu; /* 17 lines on: all 2048 lines in turn */
    }
    g_sink += s;
}
static void __attribute__((noinline)) ld_warm(u32 n) {
    const u8 *b = g_kit_buf;
    u32 off = 0, s = 0;
    for (u32 i = 0; i < n; i++) {
        u32 v;
        __asm__ volatile("ldr %0, [%1, %2]" : "=r"(v) : "r"(b), "r"(off));
        s += v;
        off = (off + 0u) & 0xFFFFu;
        __asm__ volatile("" : "+r"(off));
    }
    g_sink += s;
}
static void __attribute__((noinline)) ld_imm(u32 n) {
    u32 off = 0, s = 0;
    for (u32 i = 0; i < n; i++) {
        u32 v;
        __asm__ volatile("mov %0, #0x5A" : "=r"(v));
        s += v;
        off = (off + 32u * 17u) & 0xFFFFu;
    }
    g_sink += s + off;
}
static void __attribute__((noinline)) ld_cold4(u32 n) {
    const u8 *b = g_kit_buf;
    u32 off = 0, s = 0;
    for (u32 i = 0; i < n; i++) {
        u32 v0, v1, v2, v3;
        __asm__ volatile("ldr %0, [%4, %5]\n\t"
                         "ldr %1, [%4, %6]\n\t"
                         "ldr %2, [%4, %7]\n\t"
                         "ldr %3, [%4, %8]"
                         : "=&r"(v0), "=&r"(v1), "=&r"(v2), "=&r"(v3)
                         : "r"(b), "r"(off), "r"((off + 0x4A0u) & 0xFFFFu), "r"((off + 0x9A0u) & 0xFFFFu),
                           "r"((off + 0xEA0u) & 0xFFFFu));
        s += v0 + v1 + v2 + v3;
        off = (off + 32u * 17u * 4u) & 0xFFFFu;
    }
    g_sink += s;
}

/* chain exits: BR_N sites per pass. (Kept small: GCC counts an asm statement as a few instructions whatever .rept makes
 * of it, and a long one inside a function throws its literal pool, and the VFP constants with their 1 KB reach, out of
 * range: "co-processor offset out of range".) */
#define BR_N 32
#define VF_N 16
#define BR_KIT(NAME, BODY, CLOB)                                                                                      \
    static void __attribute__((noinline)) NAME(u32 n) {                                                                                         \
        __asm__ volatile("1:\n\t"                                                                                     \
                         ".rept 32\n\t" BODY ".endr\n\t"                                                             \
                         "subs %0, %0, #1\n\t"                                                                        \
                         "bne 1b\n\t"                                                                                 \
                         : "+r"(n)                                                                                    \
                         :                                                                                            \
                         : "r1", "r3", "lr", "cc", "memory");                                                         \
    }
BR_KIT(br_b, "b 2f\n\t2:\n\t", )
BR_KIT(br_bx, "adr r3, 2f\n\tbx r3\n\t2:\n\t", )
BR_KIT(br_beq, "cmp r1, r1\n\tbeq 2f\n\t2:\n\t", )
BR_KIT(br_call, "bl 2f\n\tb 3f\n\t2: bx lr\n\t3:\n\t", )
BR_KIT(br_nop, "nop\n\t", )

/* float compare and move, vmla and vpush: 64 per pass */
#define VF_KIT(NAME, SETUP, BODY, CLOB)                                                                               \
    static void __attribute__((noinline)) NAME(u32 n) {                                                                                         \
        u32 one = 0x3F800000u, two = 0x40000000u;                                                                     \
        __asm__ volatile(SETUP "1:\n\t"                                                                               \
                         ".rept 16\n\t" BODY ".endr\n\t"                                                              \
                         "subs %0, %0, #1\n\t"                                                                        \
                         "bne 1b\n\t"                                                                                 \
                         : "+r"(n), "+r"(one), "+r"(two)                                                              \
                         :                                                                                            \
                         : "s0", "s1", "s2", "s3", "s4", "s5", "cc", "memory");                                       \
    }
#define VF_SETUP "vmov s0, %1\n\tvmov s1, %2\n\tvmov s2, %1\n\tvmov s3, %2\n\tvmov s4, %1\n\tvmov s5, %2\n\t"
VF_KIT(vf_cmp_vmrs, VF_SETUP, "vcmpe.f32 s0, s1\n\tvmrs APSR_nzcv, fpscr\n\tble 2f\n\t2:\n\t", )
VF_KIT(vf_cmp_int, VF_SETUP, "cmp %1, %2\n\tble 2f\n\t2:\n\t", )
VF_KIT(vf_vmov_rt, VF_SETUP, "vmov s2, %1\n\tvmov %1, s2\n\t", )
VF_KIT(vf_vmla_dep, VF_SETUP, "vmla.f32 s2, s0, s1\n\t", )
VF_KIT(vf_vmla_ind, VF_SETUP, "vmla.f32 s2, s0, s1\n\tvmla.f32 s3, s0, s1\n\tvmla.f32 s4, s0, s1\n\tvmla.f32 s5, s0, s1\n\t", )
VF_KIT(vf_vadd_dep, VF_SETUP, "vadd.f32 s2, s2, s0\n\t", )
VF_KIT(vf_vpush1, VF_SETUP, "vpush {d8}\n\tvpop {d8}\n\t", )
VF_KIT(vf_vpush8, VF_SETUP, "vpush {d8-d15}\n\tvpop {d8-d15}\n\t", )

static double cyc(double ns) { return g_mhz > 0 ? ns * g_mhz / 1000.0 : 0.0; }

/* (probe_cpu is in four functions, none inlined into another: one big function puts its VFP constants out of reach) */
static u8 *__attribute__((noinline)) probe_cpu_mem(void) {
    s64 mhz = 0, l2 = 0;
    hw_luma_clock(&mhz, &l2);
    g_mhz = mhz > 0 ? (double)mhz : 0.0;
    u8 *raw = (u8 *)memalign(32, 4u << 20);
    if (!raw) { hwlog_printf("probe: cpu no 4 MB buffer\n"); return NULL; }
    for (u32 i = 0; i < (4u << 20) / 4; i++) ((u32 *)raw)[i] = i * 2654435761u;
    g_kit_buf = raw;
    hwlog_printf("probe: cpu clock %.0f MHz (Luma; 0: unknown), cycle figures below are ns x clock\n", g_mhz);
    /* PLD: the first walk is 128 KB (L2 resident, past the L1D), the second 4 MB (past the L2) */
    g_kit_lines = (128u << 10) / 32;
    double a = kit(pld_none, 64, 64.0 * g_kit_lines), b = kit(pld_128, 64, 64.0 * g_kit_lines), c = kit(pld_256, 64, 64.0 * g_kit_lines);
    hwlog_printf("probe: cpu pld_L2_128K ns/line plain %.1f pld+128 %.1f pld+256 %.1f (cycles %.1f %.1f %.1f)\n", a, b, c, cyc(a), cyc(b), cyc(c));
    g_kit_lines = (4u << 20) / 32;
    a = kit(pld_none, 2, 2.0 * g_kit_lines);
    b = kit(pld_128, 2, 2.0 * g_kit_lines);
    c = kit(pld_256, 2, 2.0 * g_kit_lines);
    hwlog_printf("probe: cpu pld_RAM_4M ns/line plain %.1f pld+128 %.1f pld+256 %.1f (cycles %.1f %.1f %.1f)\n", a, b, c, cyc(a), cyc(b), cyc(c));
    /* pool and front-cache style loads */
    const u32 n = 1u << 20;
    double cold = kit(ld_cold, n, n), warm = kit(ld_warm, n, n), imm = kit(ld_imm, n, n), cold4 = kit(ld_cold4, n / 4, n / 4);
    hwlog_printf("probe: cpu load ns cold64K %.2f warm %.2f movimm %.2f cold_x4 %.2f (per group of four; cycles cold %.1f warm %.1f imm %.1f x4 %.1f)\n",
                 cold, warm, imm, cold4, cyc(cold), cyc(warm), cyc(imm), cyc(cold4));
    return raw;
}
static void __attribute__((noinline)) probe_cpu_branches(void) {
    /* chain exits */
    const u32 bn = 4096;
    double units = BR_N * (double)bn;
    double nop = kit(br_nop, bn, units), bb = kit(br_b, bn, units), bx = kit(br_bx, bn, units), beq = kit(br_beq, bn, units),
           call = kit(br_call, bn, units);
    hwlog_printf("probe: cpu branch ns/site nop %.2f b %.2f bx_adr %.2f cmp+beq %.2f bl+bxlr %.2f (cycles %.1f %.1f %.1f %.1f %.1f)\n", nop, bb,
                 bx, beq, call, cyc(nop), cyc(bb), cyc(bx), cyc(beq), cyc(call));
}
static void __attribute__((noinline)) probe_cpu_vfp(void) {
    /* VFP */
    const u32 vn = 8192;
    double vu = VF_N * (double)vn;
    double v1 = kit(vf_cmp_vmrs, vn, vu), v2 = kit(vf_cmp_int, vn, vu), v3 = kit(vf_vmov_rt, vn, vu);
    hwlog_printf("probe: cpu vfp ns vcmpe+vmrs+ble %.2f cmp+ble %.2f vmov_roundtrip %.2f (cycles %.1f %.1f %.1f)\n", v1, v2, v3, cyc(v1), cyc(v2), cyc(v3));
    double w1 = kit(vf_vmla_dep, vn, vu), w2 = kit(vf_vmla_ind, vn, 4.0 * vu), w3 = kit(vf_vadd_dep, vn, vu);
    hwlog_printf("probe: cpu vfp ns/op vmla_dep %.2f vmla_4indep %.2f vadd_dep %.2f (cycles %.1f %.1f %.1f)\n", w1, w2, w3, cyc(w1), cyc(w2), cyc(w3));
    double p1 = kit(vf_vpush1, vn, vu), p8 = kit(vf_vpush8, vn, vu);
    hwlog_printf("probe: cpu vfp ns/pair vpush+vpop_d8 %.2f vpush+vpop_d8-d15 %.2f (cycles %.1f %.1f)\n", p1, p8, cyc(p1), cyc(p8));
}
static void probe_cpu(void) {
    u8 *raw = probe_cpu_mem();
    if (!raw) return;
    probe_cpu_branches();
    probe_cpu_vfp();
    g_kit_buf = NULL;
    free(raw);
    hwlog_printf("probe: cpu done (sink %lu)\n", (unsigned long)(g_sink & 1));
}

/* ---- what code that never runs costs behind a branch (docs/design/code-order.md) ------------------------ */

/* Lines of code (32 bytes: seven additions and a branch to the next one), far more than the 16 KB instruction cache holds, so
 * that every line is fetched anew: 1280 one behind the other, and 640 with a line between them that this loop never runs (it
 * belongs to the other loop: cl_gap_b and cl_gap_beq lie in one another). Both kinds put ten lines on every set (four places) of the
 * cache that they use, so both miss as often, however the cache chooses what it throws out. If the chip fetches on behind a
 * branch before it turns, the second kind costs more. b: turned when it is issued; beq: a taken forward branch the chip did
 * not expect, turned when it is executed. cl_warm: 64 lines, all in the cache. */
#define CL_LINES 640
#define CL_7 "add r1, r1, #1\n\tadd r2, r2, #1\n\tadd r3, r3, #1\n\tadd r1, r1, #1\n\tadd r2, r2, #1\n\tadd r3, r3, #1\n\tadd r1, r1, #1\n\t"
#define CL_LOOP(NAME, LINES, LEAVE)                                                                                   \
    static void __attribute__((naked, noinline, aligned(32))) NAME(u32 n) {                                           \
        (void)n;                                                                                                      \
        __asm__ volatile("cmp r0, r0\n\tb 1f\n\t.balign 32\n1:\n\t"                                                   \
                         ".rept " LINES "\n\t" CL_7 LEAVE " . + 4\n\t.endr\n\t"                                       \
                         "subs r0, r0, #1\n\tbxeq lr\n\tcmp r0, r0\n\tb 1b");                                        \
    }
CL_LOOP(cl_row_b, "1280", "b")
CL_LOOP(cl_row_beq, "1280", "beq")
CL_LOOP(cl_warm_b, "64", "b")
CL_LOOP(cl_warm_beq, "64", "beq")
extern void cl_gap_b(u32 n), cl_gap_beq(u32 n);
__asm__(".pushsection .text.cl_gap, \"ax\", %progbits\n\t.arm\n\t.balign 32\n"
        "1:\n\t.rept 640\n\t" CL_7 "b . + 36\n\t" CL_7 "beq . + 36\n\t.endr\n\t"
        "subs r0, r0, #1\n\tbxeq lr\n\tb 1b\n\t.balign 32\n\t"
        "subs r0, r0, #1\n\tbxeq lr\n\tcmp r0, r0\n\tb 1b + 32\n\t"
        ".global cl_gap_b\n\t.type cl_gap_b, %function\ncl_gap_b:\n\tb 1b\n\t.size cl_gap_b, . - cl_gap_b\n\t"
        ".global cl_gap_beq\n\t.type cl_gap_beq, %function\ncl_gap_beq:\n\tcmp r0, r0\n\tb 1b + 32\n\t.size cl_gap_beq, . - cl_gap_beq\n\t"
        ".popsection");

void hwprobe_layout(void) {
    /* the clock by a loop of 256 additions, one cycle each, and five for the turn: the boot probe's "spin" is such a turn
     * alone and takes five (161 "MHz" at one a turn, on a chip of 804) */
    u64 a = svcGetSystemTick();
    __asm__ volatile("mov r3, #16384\n1:\n\t.rept 256\n\tadd r2, r2, #1\n\t.endr\n\tsubs r3, r3, #1\n\tbne 1b" ::: "r2", "r3", "cc");
    const double mhz = 16384 * 261.0 / ((svcGetSystemTick() - a) / (double)SYSCLOCK_ARM11) / 1e6;
    static const struct { KitFn fn; u32 lines, passes; } k[6] = {{cl_row_b, 2 * CL_LINES, 30}, {cl_gap_b, CL_LINES, 60}, {cl_warm_b, 64, 600},
                                                                 {cl_row_beq, 2 * CL_LINES, 30}, {cl_gap_beq, CL_LINES, 60}, {cl_warm_beq, 64, 600}};
    double c[6];
    for (int i = 0; i < 6; i++) c[i] = kit(k[i].fn, k[i].passes, (double)k[i].lines * k[i].passes) * mhz / 1000.0;
    hwlog_printf("probe: code cycles a line of 8 (%.0f MHz): b, in a row %.1f, over a line never run %.1f, in the cache %.1f; "
                 "beq taken %.1f, %.1f, %.1f\n", mhz, c[0], c[1], c[2], c[3], c[4], c[5]);
}

void hwprobe_run(void) {
    u64 t0 = svcGetSystemTick();
    s32 prio = 0x30;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    prio = prio < 0x3F ? prio + 1 : 0x3F;
    hwlog_printf("probe: kit start (config probe=1)\n");
    probe_core(3, prio);
    probe_core(2, prio);
    probe_sched();
    probe_flush();
    probe_cpu();
    hwlog_printf("probe: kit done in %.0f ms\n", (svcGetSystemTick() - t0) / TICKS_PER_MS);
}

#endif /* HWTEST */

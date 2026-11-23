/* U1 research mode: interrupts only at sync points (irqsync.h). Host only, default off. */
#include "core/fast/irqsync.h"

#ifdef __3DS__
typedef int irqsync_unused_on_3ds; /* research mode of the host runner only: an empty unit on the 3DS */
#else

#include "core/hw/dc_hw.h"
#include "core/hw/mem.h"
#include "core/sh4_ops.h" /* the idle detector's state */

#include <stdio.h>
#include <string.h>

int g_irq_sync;

enum { SP_NONE, SP_FRAME, SP_STEP, SP_RENDER, SP_VMU, SP_CRI, SP_KAMUI, SP_BIOS, SP_IDLE, SP_SLEEP, SP_FORCED, SP_N };
static const char *const k_sp_name[SP_N] = {"mid-code", "frame wait", "step wait", "render wait", "card wait",
                                            "CRI loop", "Kamui wait", "BIOS call", "idle loop", "sleep", "forced"};

/* The memory-card wait loops, `H: jsr @rX ; mov.l @rY,r4 ; cmp/eq #-1,r0 ; bt H` (wait while the backup
 * library's status call returns -1, busy): found in 1ST_READ's code by their shape at init. PAL v1.003 has
 * 24, from 0x8C010B42 to 0x8C053AD4: the 13 game_native.c's gn_vmuwait covers (rX = r14, rY = r13) and 11
 * with other registers (0x8C01167A, 0x8C01170C, 0x8C0117CC, 0x8C011804, 0x8C011AAA, 0x8C011AE4,
 * 0x8C011B8E, 0x8C011E6A, 0x8C01212E, 0x8C0121B8, 0x8C012200). */
#define MAX_VMU_HEADS 64
static u32 g_vmu_heads[MAX_VMU_HEADS];
static int g_nvmu;

static void find_card_waits(void) {
    g_nvmu = 0;
    for (u32 a = 0x8C010000u; a + 8 <= 0x8C1121D4u && g_nvmu < MAX_VMU_HEADS; a += 2) {
        u16 w0, w1, w2, w3;
        memcpy(&w0, g_ram + (a & (RAM_SIZE - 1)), 2);
        if ((w0 & 0xF0FFu) != 0x400Bu) continue;
        memcpy(&w1, g_ram + ((a + 2) & (RAM_SIZE - 1)), 2);
        memcpy(&w2, g_ram + ((a + 4) & (RAM_SIZE - 1)), 2);
        memcpy(&w3, g_ram + ((a + 6) & (RAM_SIZE - 1)), 2);
        if ((w1 & 0xFF0Fu) == 0x6402u && w2 == 0x88FFu && w3 == 0x89FBu) g_vmu_heads[g_nvmu++] = a;
    }
}

static u32 g_force_lines = 2100;
static u64 g_lines;
static int g_deferred, g_forced;
static u64 g_def_since;
static u64 g_seen_idle;
/* queued per-field events: VBLANK_IN, VBLANK_OUT, HBLANK (bits 3, 4, 5); g_rearm: acknowledged ones whose
 * next queued instance waits until nothing else is pending */
static u32 g_q[3], g_rearm;

/* statistics */
static u64 g_accept[SP_N];
static u64 g_defers, g_def_lines, g_def_max;
static u64 g_def_hist[7]; /* deferral lengths: 0, 1, 2-10, 11-100, 101-525, 526-2100, more lines */
static u64 g_queued, g_requeued, g_q_over;
static u32 g_q_max;
static u64 g_forces;
static u32 g_forced_logs;
typedef struct { u32 pc, pr; u64 n; } ForcePc;
static ForcePc g_fpc[64];
static int g_nfpc;
/* count mode: per source bit (Holly normal bits 0-21, then 22 = ext, 23 = err, 24 = TMU, 25 = other), at a sync
 * point or not */
#define NSRC 26
static u64 g_cnt[2][NSRC];

void irqsync_init(int mode, u32 force_lines) {
    g_irq_sync = mode;
    if (force_lines) g_force_lines = force_lines;
    g_seen_idle = g_cpu.idle_exits;
    find_card_waits();
    dc_log("irqsync: %d memory-card wait loops in 1ST_READ (first %08X, last %08X)\n", g_nvmu, g_nvmu ? g_vmu_heads[0] : 0,
           g_nvmu ? g_vmu_heads[g_nvmu - 1] : 0);
}

static inline u32 norm_pc(u32 pc) {
    return ((pc & 0x1C000000u) == 0x0C000000u) ? 0x8C000000u | (pc & 0x00FFFFFFu) : pc;
}

/* idle loop: the idle detector ended a slice (in DEFER mode: since the deferral began) and the CPU is
 * at that loop's head with no store since */
static int sync_point(const Sh4 *c) {
    if (c->sleeping) return SP_SLEEP;
    u32 p = norm_pc(c->pc);
    int idle = (g_irq_sync != IRQSYNC_DEFER || c->idle_exits != g_seen_idle) && c->pc == c->idle_target && c->idle_valid &&
               c->mem_stores == c->idle_stores;
    if (p >= 0x8C051794u && p < 0x8C05179Au) return SP_FRAME;
    if (p >= 0x8C0517FAu && p < 0x8C051800u) return SP_STEP;
    if (p >= 0x8C641F98u && p < 0x8C641FC0u) return SP_RENDER;
    if (p >= 0x8C001100u && p < 0x8C001200u) return SP_BIOS;
    if (p == 0x8CECF9FAu || p == 0x8CECF91Cu) return SP_CRI;
    /* Kamui: `do r0 = search(r4) while (r0 != 1)` (0x8C650F40: bsr 0x8C650EB8, a scan of the table at
     * 0x8C8A2A78 for an entry an interrupt handler completes); its callee stores (pushes), so the idle
     * detector cannot see it. Found by this mode's watchdog on the title screen. */
    if (p == 0x8C650F46u) return SP_KAMUI;
    if (g_nvmu && p >= g_vmu_heads[0] && p <= g_vmu_heads[g_nvmu - 1])
        for (int i = 0; i < g_nvmu; i++)
            if (p == g_vmu_heads[i]) return SP_VMU;
    if (idle) return SP_IDLE;
    return SP_NONE;
}

static void count_sources(int at_sync, u32 evt) {
    if (evt >= 0x400u && evt < 0x460u) { g_cnt[at_sync][24]++; return; }
    /* the live status words, read the guest's way (dc_hw.c keeps them outside the register file) */
    u32 nrm = holly_read(0x005F6900u, 4), ext = holly_read(0x005F6904u, 4), err = holly_read(0x005F6908u, 4);
    u32 off = evt == 0x320u ? 0x30u : evt == 0x360u ? 0x20u : evt == 0x3A0u ? 0x10u : 0;
    if (!off) { g_cnt[at_sync][25]++; return; }
    u32 mn = *holly_reg_ptr(0x005F6900u + off), me = *holly_reg_ptr(0x005F6904u + off), mr = *holly_reg_ptr(0x005F6908u + off);
    u32 bits = nrm & mn & 0x003FFFFFu;
    int any = 0;
    for (int b = 0; b < 22; b++) if (bits >> b & 1) { g_cnt[at_sync][b]++; any = 1; }
    if (ext & me) { g_cnt[at_sync][22]++; any = 1; }
    if (err & mr) { g_cnt[at_sync][23]++; any = 1; }
    if (!any) g_cnt[at_sync][25]++;
}

int irqsync_allow(Sh4 *c, u32 evt) {
    if (g_irq_sync == IRQSYNC_COUNT) {
        count_sources(sync_point(c) != SP_NONE, evt);
        return 1;
    }
    int sp = sync_point(c);
    if (!sp && !g_forced) {
        if (!g_deferred) {
            g_deferred = 1;
            g_def_since = g_lines;
            g_defers++;
            g_seen_idle = c->idle_exits;
        }
        return 0;
    }
    g_seen_idle = c->idle_exits;
    g_accept[g_forced && !sp ? SP_FORCED : sp]++;
    if (g_deferred) {
        u64 d = g_lines - g_def_since;
        g_def_lines += d;
        if (d > g_def_max) g_def_max = d;
        g_def_hist[d == 0 ? 0 : d == 1 ? 1 : d <= 10 ? 2 : d <= 100 ? 3 : d <= 525 ? 4 : d <= 2100 ? 5 : 6]++;
        g_deferred = 0;
    }
    return 1;
}

int irqsync_skip(const Sh4 *c) {
    return g_irq_sync == IRQSYNC_DEFER && g_deferred && !g_forced && sync_point(c) == SP_NONE;
}

void irqsync_none(void) {
    g_deferred = 0;
    if (g_rearm) { /* the previous field's handlers are all done: the next queued field event (irqsync_ack) */
        u32 b = g_rearm;
        g_rearm = 0;
        holly_raise(b);
        return; /* a forced delivery goes on until the queue is empty */
    }
    g_forced = 0;
}

/* only events the game has enabled at some level are queued (a masked one stays set and is never acknowledged) */
static u32 enabled_nrm(void) {
    return *holly_reg_ptr(0x005F6910u) | *holly_reg_ptr(0x005F6920u) | *holly_reg_ptr(0x005F6930u);
}

void irqsync_raise(u32 already) {
    if (g_irq_sync != IRQSYNC_DEFER) return;
    u32 b = already & enabled_nrm() & (HOLLY_VBLANK_IN | HOLLY_VBLANK_OUT | HOLLY_HBLANK);
    for (int k = 0; k < 3; k++) {
        if (!(b >> (3 + k) & 1)) continue;
        if (g_q[k] >= 64) { g_q_over++; continue; }
        g_q[k]++;
        g_queued++;
        if (g_q[k] > g_q_max) g_q_max = g_q[k];
    }
}

/* The guest acknowledged a per-field event with one more queued: the next one is raised only once nothing
 * else is pending (irqsync_none), so each field's handlers run in the Dreamcast's order (its vsync, then
 * the Maple completion its vsync started, ...) before the next field's vsync, as the planned native core would
 * have called them. Raised at once instead, the queued vsync (level 6) would beat the Maple DMA end (level 4) and the
 * game would skip a controller poll (it does: a quarter of the polls in a first version of this mode). */
void irqsync_ack(u32 bits) {
    if (g_irq_sync != IRQSYNC_DEFER) return;
    for (int k = 0; k < 3; k++) {
        u32 bit = 1u << (3 + k);
        if ((bits & bit) && g_q[k]) {
            g_q[k]--;
            g_requeued++;
            g_rearm |= bit;
        }
    }
}

void irqsync_line(void) {
    g_lines++;
    if (g_irq_sync != IRQSYNC_DEFER || !g_deferred || g_forced) return;
    if (g_lines - g_def_since <= g_force_lines) return;
    g_forced = 1;
    g_forces++;
    g_cpu.irq_dirty = 1;
    u32 pc = norm_pc(g_cpu.pc), pr = g_cpu.pr;
    int i;
    for (i = 0; i < g_nfpc; i++) if (g_fpc[i].pc == pc) break;
    if (i == g_nfpc && g_nfpc < 64) { g_fpc[g_nfpc].pc = pc; g_fpc[g_nfpc].pr = pr; g_fpc[g_nfpc].n = 0; g_nfpc++; }
    if (i < 64) g_fpc[i].n++;
    if (g_forced_logs < 300) {
        g_forced_logs++;
        dc_log("irqsync: forced at field %u line %u pc %08X pr %08X sr %08X (deferred %llu lines; queued %u %u %u)\n",
               (unsigned)dc_stats()->frames, (unsigned)dc_cur_line(), g_cpu.pc, pr, g_cpu.sr,
               (unsigned long long)(g_lines - g_def_since), g_q[0], g_q[1], g_q[2]);
    }
}

void irqsync_report(void) {
    if (!g_irq_sync) return;
    if (g_irq_sync == IRQSYNC_COUNT) {
        static const char *const nm[NSRC] = {"render done video", "render done ISP", "render done TSP", "VBLANK_IN",
            "VBLANK_OUT", "HBLANK", "TA YUV end", "TA opaque end", "TA opaque mod end", "TA trans end",
            "TA trans mod end", "PVR DMA end", "Maple DMA end", "Maple vblank over", "GD DMA end", "AICA DMA end",
            "bit 16", "bit 17", "bit 18", "CH2 DMA end", "bit 20", "TA punch end", "external (AICA/GD)", "error",
            "TMU", "other"};
        dc_log("irqsync count: interrupts taken by pending source, at a sync point / in the middle of code\n");
        for (int s = 0; s < NSRC; s++)
            if (g_cnt[0][s] || g_cnt[1][s])
                dc_log("irqsync count: %-20s sync %10llu  mid-code %10llu\n", nm[s], (unsigned long long)g_cnt[1][s],
                       (unsigned long long)g_cnt[0][s]);
        return;
    }
    dc_log("irqsync: accepted at");
    for (int k = 1; k < SP_N; k++) dc_log(" %s %llu;", k_sp_name[k], (unsigned long long)g_accept[k]);
    dc_log("\n");
    dc_log("irqsync: deferred %llu times, %llu lines in all, longest %llu lines; lengths 0:%llu 1:%llu 2-10:%llu "
           "11-100:%llu 101-525:%llu 526-2100:%llu more:%llu\n",
           (unsigned long long)g_defers, (unsigned long long)g_def_lines, (unsigned long long)g_def_max,
           (unsigned long long)g_def_hist[0], (unsigned long long)g_def_hist[1], (unsigned long long)g_def_hist[2],
           (unsigned long long)g_def_hist[3], (unsigned long long)g_def_hist[4], (unsigned long long)g_def_hist[5],
           (unsigned long long)g_def_hist[6]);
    dc_log("irqsync: per-field events queued %llu (re-raised %llu, deepest queue %u, dropped %llu); forced %llu times\n",
           (unsigned long long)g_queued, (unsigned long long)g_requeued, g_q_max, (unsigned long long)g_q_over,
           (unsigned long long)g_forces);
    for (int i = 0; i < g_nfpc; i++)
        dc_log("irqsync: forced at pc %08X (first pr %08X) %llu times\n", g_fpc[i].pc, g_fpc[i].pr,
               (unsigned long long)g_fpc[i].n);
}

#endif /* __3DS__ */

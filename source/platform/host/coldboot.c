/* The cold boot (SA_COLDBOOT=<folder>): makes the RAM snapshot postpal-main-ram.bin from the disc alone.
 *
 * dc_boot_cold (core dc_hw.c) builds main RAM as the boot ROM leaves it (the syscall vectors and the HLE stubs,
 * IP.BIN at 0x8C008000, the boot file at 0x8C010000) and starts IP.BIN's bootstrap at 0xAC008300, as the boot
 * ROM does; the bootstrap then starts the program. The game's own start-up code runs in the interpreter, field
 * by field, through the memory-card notice (game mode 0xD, shown when no card is ready) and the TV Setting
 * screen (mode 0x17, 50 Hz preselected): START on each (as the installer's snapshot holds 50 Hz, flag 1 at
 * 0x8C754B44). The snapshot point is the first arrival at SA_COLD_STOP (default 0x8C053CA2: the main loop's
 * state machine, right after the call that follows the choice, with game mode 1; boot_apply_postpal_state in
 * hle.c holds the CPU of that moment); main RAM and the CPU are taken there, before that instruction.
 *
 * Written to the folder: postpal-main-ram.bin, boot.bin (the boot file as on the disc), ip.bin (IP.BIN),
 * coldboot-cpu.txt (the CPU at the stop, in the layout of boot_apply_postpal_state) and coldboot-io.txt (every
 * address outside main RAM the guest touched, with counts, first PC and last value, and whether the core
 * models more than a stored register there). Nothing is written when the stop is not reached, except the
 * report and, for a diagnosis, coldboot-ram-at-end.bin.
 *
 * Switches: SA_COLD_CABLE (cable type the console reports: 0 VGA, 2 RGB, 3 composite; default 3),
 * SA_COLD_PC (entry, default AC008300; 8C010000 skips IP.BIN's bootstrap), SA_COLD_FIELDS (most fields,
 * default 6000), SA_COLD_PRESS="held,period" (the automatic START: held fields of every period, default 2,4,
 * which on this disc reaches the stop with the installer's step count) and SA_COLD_DELAY="card,tv" (fields
 * before the first press on each screen, default 1,1), or SA_COLD_INPUT ("field:buttons,..." in hex
 * Dreamcast button bits held from that field on, 0 releases; replaces the automatic presses), SA_COLD_STOP,
 * SA_COLD_HIT (which arrival at the stop is taken, default 1). Diagnosis: SA_COLD_SHOTS=N (a picture every N
 * fields), SA_COLD_WATCH (a u32 printed when it changes, once per field), SA_COLD_WATCHPC (the instruction
 * that changed a u32, first 16 changes), SA_COLD_TRAP="pc,..." (registers at the first 8 arrivals).
 * Interpreter only: the generated code and the idle skip are switched off. Host only: no 3DS code is here. */
#include "core/hw/dc_hw.h"
#include "core/sh4.h"
#include "core/hw/mem.h"
#include "core/video/ta.h"
#include "core/sound/aica.h"
#include "core/recomp.h"
#include "core/hw/hle.h"
#include "core/idle_skip.h"
#include "core/hw/vmu.h"
#include "core/hw/coldboot.h"
#include "core/hw/gameid_tab.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

extern u32 (*g_io_read_hook)(u32 a, int size, u32 v);
extern void (*g_io_write_hook)(u32 a, int size, u32 v);
void pvr_soft_render(const PvrFrame *f);
void host_vmu_boot(const char *replay);
void host_vmu_frame(u32 frame);

/* ---- the access report ---- */
typedef struct { u32 a; u32 rd, wr, first_pc, last_v, sizes; } IoEnt;
#define IO_MAX 8192
static IoEnt g_io[IO_MAX];
static u32 g_io_n, g_io_lost;

static IoEnt *io_ent(u32 a) {
    u32 key = a & ~3u;
    if (key >= 0xE0000000u && key < 0xE4000000u) key = 0xE0000000u;          /* store queues */
    else if ((key & 0x1FFFFFFFu) >= 0x10000000u && (key & 0x1FFFFFFFu) < 0x14000000u) key = 0x10000000u; /* TA */
    else if ((key & 0x1FFFFFFFu) >= 0x04000000u && (key & 0x1FFFFFFFu) < 0x08000000u) key = 0x04000000u; /* VRAM */
    else if ((key & 0x1FFFFFFFu) >= 0x00800000u && (key & 0x1FFFFFFFu) < 0x01000000u) key = 0x00800000u; /* ARAM */
    else if ((key & 0x1FFFFFFFu) >= 0x00700000u && (key & 0x1FFFFFFFu) < 0x00702000u) key = 0x00700000u; /* AICA chans */
    for (u32 i = 0; i < g_io_n; i++) if (g_io[i].a == key) return &g_io[i];
    if (g_io_n == IO_MAX) { g_io_lost++; return NULL; }
    IoEnt *e = &g_io[g_io_n++];
    memset(e, 0, sizeof *e);
    e->a = key;
    e->first_pc = g_cpu.cur_pc;
    return e;
}
static u32 io_rd(u32 a, int size, u32 v) {
    IoEnt *e = io_ent(a);
    if (e) { e->rd++; e->sizes |= (u32)size; }
    return v;
}
static void io_wr(u32 a, int size, u32 v) {
    IoEnt *e = io_ent(a);
    if (e) { e->wr++; e->last_v = v; e->sizes |= (u32)size << 4; }
}

/* What the core does at an address beyond keeping the value (dc_hw.c holly_read/write, p4_read/write, mem.c). */
static const char *io_kind(u32 a) {
    u32 p = a & 0x1FFFFFFFu;
    if (a == 0xE0000000u) return "store queue";
    if (p == 0x10000000u) return "TA (modelled)";
    if (p == 0x04000000u) return "VRAM (modelled)";
    if (p == 0x00800000u) return "sound RAM (modelled)";
    if (p == 0x00700000u) return "AICA channels (modelled)";
    if (p >= 0x00700000u && p < 0x00800000u) return "AICA register (aica.c)";
    if (p >= 0x00200000u && p < 0x00220000u) return "flash (read only)";
    if (p < 0x00200000u) return "boot ROM: ABSENT";
    if (a >= 0x7C000000u && a < 0x80000000u) return "operand cache as RAM (modelled for the cold boot)";
    if (a >= 0xFF000000u || p >= 0x1C000000u) {
        /* the blocks that p4_read and p4_write (dc_hw.c) give behaviour; a block may hold a register they only store */
        u32 q = (a >= 0xFF000000u ? a : p | 0xE0000000u) & ~3u;
        if ((q >= 0xFF000020u && q <= 0xFF000028u) ||  /* TRA, EXPEVT, INTEVT */
            (q >= 0xFF000038u && q <= 0xFF00003Cu) ||  /* QACR0, QACR1 */
            q == 0xFF800030u ||                       /* PDTRA */
            (q >= 0xFFA00020u && q <= 0xFFA0002Cu) ||  /* DMA channel 2 */
            (q >= 0xFFD00004u && q <= 0xFFD0000Cu) ||  /* interrupt priorities */
            (q >= 0xFFD80004u && q <= 0xFFD80028u) ||  /* timers */
            (q >= 0xFFE8000Cu && q <= 0xFFE8001Cu))    /* serial port */
            return "SH-4 register (in a modelled block)";
        return "SH-4 register (stored only)";
    }
    if (p >= 0x005F0000u && p < 0x00600000u) {
        /* the blocks that holly_read and holly_write (dc_hw.c) or the renderer give behaviour */
        u32 o = p & 0xFFFCu;
        if ((o >= 0x6800u && o <= 0x6808u) ||  /* channel-2 DMA */
            (o >= 0x6884u && o <= 0x689Cu) ||  /* LMMODE, FFST, SBREV */
            (o >= 0x6900u && o <= 0x6938u) ||  /* interrupt status and masks */
            (o >= 0x6C04u && o <= 0x6C18u) ||  /* Maple DMA */
            (o >= 0x7800u && o <= 0x7818u) ||  /* AICA DMA */
            (o >= 0x7C00u && o <= 0x7C18u) ||  /* PVR DMA */
            (o >= 0x8000u && o <= 0x8014u) ||  /* PVR id, reset, render start */
            (o >= 0x8044u && o <= 0x805Cu) ||  /* frame buffer */
            (o >= 0x80C8u && o <= 0x810Cu) ||  /* sync generator, video output */
            (o >= 0x8144u && o <= 0x8160u))    /* TA list */
            return "Holly register (in a modelled block)";
        if (p >= 0x005F7000u && p < 0x005F7100u) return "GD-ROM ATA: NOT MODELLED (reads 0 / 0x50)";
        if (p >= 0x005F8000u && p < 0x005FA000u) return "PVR register (stored, the renderer reads it)";
        return "Holly register (stored only)";
    }
    if (a >= 0xF0000000u && a < 0xF8000000u) return "cache or TLB array (ignored, as the core has no cache)";
    if (p >= 0x00600000u && p < 0x00700000u) return "modem: NOT MODELLED";
    return "UNMAPPED";
}

/* ---- the float cases where the PC and the 3DS can differ (SA_COLD_FPCHECK=1 counts, SA_COLD_FPSIM=1 checks) ----
 * docs/design/sh4-fpu.md "The sign of a flushed zero": with FPSCR.DN (flush) both hosts flush a result below the
 * smallest normal number, but the PC keeps its sign (-0 for a tiny negative) and the New 3DS's VFP11 gives +0; the
 * VFP11 also reads a subnormal operand as +0 where the PC's DAZ keeps its sign, and decides tininess before rounding
 * where the PC decides it after. Single-precision NaN results are canonicalised alike (sh4_ops.h FCANON); double ones
 * and conversions are not. FTRC follows one rule on both (ftrc_check); FSCA is a table; sqrt is correctly rounded on
 * both. So the classes counted, per operation, before each interpreted FPU instruction (and the one in a delay slot):
 * - a subnormal operand (decided from the bits);
 * - a result or an intermediate whose exact value is non-zero and below the smallest normal (it is flushed): the
 *   interpreter's own intermediates in its order (FMAC: the product rounded to single by the host's multiply, then
 *   the sum; FIPR and FTRV: each product rounded to single, then the left-to-right sums of those singles), each sum
 *   tested as the exact sum of its two single operands;
 * - a NaN operand or result (any precision), an FTRC of a NaN or out of range, an FCNVDS out of the single range;
 * - FCNVSD and FCNVDS themselves, and every instruction run with FPSCR.PR=1 or SZ=1.
 * The exact values are computed in double with the PC's flush mode switched off (MXCSR 0x1F80: round to nearest, no
 * FTZ, no DAZ) for the moment of the test, so that no class depends on the runner's own FTZ/DAZ; the singles the
 * interpreter forms are computed under its own mode. Products and sums of two singles are exact in double; a
 * quotient and the double operations are rounded, which cannot hide a non-zero result below the smallest normal
 * (a double result that rounds to zero is counted as flushed too).
 * SA_COLD_FPSIM=1 is a consistency check, not a second proof: for FADD, FSUB, FMUL, FDIV and FMAC it writes what the
 * VFP11 gives (+0 for a flushed result, a subnormal operand read as +0, put back afterwards unless written). With
 * every class at zero it can only give the same image. */
#include <float.h>
#include <math.h>
#include <xmmintrin.h>

static int g_fpcheck, g_fpsim;
typedef struct { const char *name; u32 n, sub, flush, flushneg, nan, range, first; } FpCls;
static FpCls g_fpc[24];
static u32 g_fp_ops, g_fp_pr, g_fp_sz, g_fp_insns;
static FpCls *fp_cls(const char *name) {
    for (int i = 0; i < 24; i++) {
        if (g_fpc[i].name == name) return &g_fpc[i];
        if (!g_fpc[i].name) { g_fpc[i].name = name; return &g_fpc[i]; }
    }
    return &g_fpc[23];
}
static int f_sub(u32 b) { return (b & 0x7F800000u) == 0 && (b & 0x007FFFFFu); }
static int f_nan(u32 b) { return (b & 0x7F800000u) == 0x7F800000u && (b & 0x007FFFFFu); }
static int d_sub(u64 b) { return (b & 0x7FF0000000000000ull) == 0 && (b & 0x000FFFFFFFFFFFFFull); }
static int d_nan(u64 b) { return (b & 0x7FF0000000000000ull) == 0x7FF0000000000000ull && (b & 0x000FFFFFFFFFFFFFull); }
static float uf(u32 b) { float f; memcpy(&f, &b, 4); return f; }
static double fd(u32 b) { return (double)uf(b); }
static u64 dr_bits(int n) { return ((u64)g_cpu.fr[n] << 32) | g_cpu.fr[n + 1]; }
static double dr_val(int n) { u64 b = dr_bits(n); double d; memcpy(&d, &b, 8); return d; }

/* the PC's flush mode off while a test computes (restored by fp_exact_off) */
static unsigned g_fp_csr;
static void fp_exact_on(void) { g_fp_csr = _mm_getcsr(); _mm_setcsr(0x1F80u); }
static void fp_exact_off(void) { _mm_setcsr(g_fp_csr); }
/* an exact value that a single result would flush: non-zero and below the smallest normal float */
static int f_tiny(double x) { return x != 0.0 && fabs(x) < (double)FLT_MIN; }
static int d_tiny(double x) { return x != 0.0 && fabs(x) < DBL_MIN; }
/* the exact sum of two singles (exact in double): tiny? negative? */
static void sum_test(float a, float b, int *fl, int *ng) {
    volatile double s;
    fp_exact_on();
    s = (double)a + (double)b;
    int t = f_tiny(s), neg = t && s < 0;
    fp_exact_off();
    *fl += t; *ng += neg;
}
/* the exact product of two singles: tiny? negative? */
static void prod_test(float a, float b, int *fl, int *ng) {
    volatile double p;
    fp_exact_on();
    p = (double)a * (double)b;
    int t = f_tiny(p), neg = t && p < 0;
    fp_exact_off();
    *fl += t; *ng += neg;
}

/* the fix-ups waiting for the next instruction (the simulation): a result register to make +0, operand registers
 * to put back */
static int g_fix_n = -1;
static struct { int reg; u32 val; } g_restore[4];
static int g_restore_n, g_restore_dst = -1;

static void fp_note(FpCls *k, int sub, int flush, int flushneg, int nan, int range, u32 pc) {
    k->n++;
    k->sub += sub; k->flush += flush; k->flushneg += flushneg; k->nan += nan; k->range += range;
    if ((sub || flush || nan || range) && !k->first) k->first = pc;
}

static void fp_one(u32 pc, u16 op) {
    if ((op & 0xF000u) != 0xF000u) return;
    int n = (op >> 8) & 15, m = (op >> 4) & 15, lo = op & 15;
    int pr = (g_cpu.fpscr & (1u << 19)) != 0;
    if (lo <= 3) { /* FADD FSUB FMUL FDIV */
        static const char *const nm[4] = {"fadd", "fsub", "fmul", "fdiv"};
        static const char *const nmd[4] = {"fadd.d", "fsub.d", "fmul.d", "fdiv.d"};
        g_fp_ops++;
        if (pr) {
            int dn = n & 14, dm = m & 14;
            u64 an = dr_bits(dn), am = dr_bits(dm);
            volatile double x;
            fp_exact_on();
            double a = dr_val(dn), b = dr_val(dm);
            x = lo == 0 ? a + b : lo == 1 ? a - b : lo == 2 ? a * b : a / b;
            /* a non-zero exact result that rounds to zero (product or quotient below the smallest subnormal) */
            int zero = x == 0.0 && ((lo == 2 && a != 0.0 && b != 0.0) || (lo == 3 && a != 0.0 && !isinf(b)));
            int fl = d_tiny(x) || zero, ng = fl && (x < 0 || (zero && ((a < 0) != (b < 0))));
            int nan = d_nan(an) + d_nan(am) + (x != x);
            fp_exact_off();
            fp_note(fp_cls(nmd[lo]), d_sub(an) + d_sub(am), fl, ng, nan, 0, pc);
            return;
        }
        u32 bn = g_cpu.fr[n], bm = g_cpu.fr[m];
        volatile double x;
        fp_exact_on();
        double a = fd(bn), b = fd(bm);
        x = lo == 0 ? a + b : lo == 1 ? a - b : lo == 2 ? a * b : a / b;
        int flush = f_tiny(x), neg = flush && x < 0, nan = f_nan(bn) + f_nan(bm) + (x != x);
        fp_exact_off();
        fp_note(fp_cls(nm[lo]), f_sub(bn) + f_sub(bm), flush, neg, nan, 0, pc);
        if (g_fpsim) {
            int regs[2] = {n, m};
            for (int i = 0; i < 2; i++)
                if (f_sub(g_cpu.fr[regs[i]]) && g_restore_n < 4) { /* the VFP11 reads a subnormal operand as +0 */
                    g_restore[g_restore_n].reg = regs[i];
                    g_restore[g_restore_n].val = g_cpu.fr[regs[i]];
                    g_restore_n++;
                    g_cpu.fr[regs[i]] = 0;
                }
            if (flush) g_fix_n = n; /* a flushed result: +0 after the operation */
            g_restore_dst = n;
        }
        return;
    }
    if (lo == 0xE) { /* FMAC: FRn = FR0 * FRm + FRn, the product rounded to single first */
        g_fp_ops++;
        u32 b0 = g_cpu.fr[0], bm = g_cpu.fr[m], bn = g_cpu.fr[n];
        int sub = f_sub(b0) + f_sub(bm) + f_sub(bn), fl = 0, ng = 0;
        volatile float p = uf(b0) * uf(bm); /* as the interpreter forms it, in its own mode */
        prod_test(uf(b0), uf(bm), &fl, &ng);
        sum_test(p, uf(bn), &fl, &ng);
        int nan = f_nan(b0) + f_nan(bm) + f_nan(bn);
        fp_note(fp_cls("fmac"), sub, fl, ng, nan, 0, pc);
        if (g_fpsim) {
            int regs[3] = {n, m, 0};
            for (int i = 0; i < 3; i++)
                if (f_sub(g_cpu.fr[regs[i]]) && g_restore_n < 4) {
                    g_restore[g_restore_n].reg = regs[i];
                    g_restore[g_restore_n].val = g_cpu.fr[regs[i]];
                    g_restore_n++;
                    g_cpu.fr[regs[i]] = 0;
                }
            if (fl) g_fix_n = n;
            g_restore_dst = n;
        }
        return;
    }
    if (lo == 4 || lo == 5) { /* FCMP/EQ, FCMP/GT: a subnormal or NaN operand */
        g_fp_ops++;
        if (pr) fp_note(fp_cls("fcmp.d"), d_sub(dr_bits(n & 14)) + d_sub(dr_bits(m & 14)), 0, 0,
                        d_nan(dr_bits(n & 14)) + d_nan(dr_bits(m & 14)), 0, pc);
        else fp_note(fp_cls("fcmp"), f_sub(g_cpu.fr[n]) + f_sub(g_cpu.fr[m]), 0, 0,
                     f_nan(g_cpu.fr[n]) + f_nan(g_cpu.fr[m]), 0, pc);
        return;
    }
    if (lo != 0xD) return;
    int sub = (op >> 4) & 15;
    if (sub == 3) { /* FTRC */
        g_fp_ops++;
        volatile double v;
        fp_exact_on();
        v = pr ? dr_val(n & 14) : fd(g_cpu.fr[n]);
        int nan = v != v, range = v == v && (v >= 2147483648.0 || v < -2147483648.0);
        fp_exact_off();
        fp_note(fp_cls(pr ? "ftrc.d" : "ftrc"), pr ? d_sub(dr_bits(n & 14)) : f_sub(g_cpu.fr[n]), 0, 0, nan, range, pc);
    } else if (sub == 0xA) { /* FCNVSD: DRn = (double)FPUL, whatever PR is */
        g_fp_ops++;
        fp_note(fp_cls("fcnvsd"), f_sub(g_cpu.fpul), 0, 0, f_nan(g_cpu.fpul), 0, pc);
    } else if (sub == 0xB) { /* FCNVDS: FPUL = (float)DRn */
        g_fp_ops++;
        u64 b = dr_bits(n & 14);
        volatile double v;
        fp_exact_on();
        v = dr_val(n & 14);
        int fl = f_tiny(v), ng = fl && v < 0, range = v == v && fabs(v) > (double)FLT_MAX && !isinf(v);
        fp_exact_off();
        fp_note(fp_cls("fcnvds"), d_sub(b), fl, ng, d_nan(b), range, pc);
    } else if (sub == 6 || sub == 7) { /* FSQRT FSRRA */
        g_fp_ops++;
        if (pr && sub == 6) fp_note(fp_cls("fsqrt.d"), d_sub(dr_bits(n & 14)), 0, 0, d_nan(dr_bits(n & 14)), 0, pc);
        else {
            u32 b = g_cpu.fr[n];
            volatile double r;
            fp_exact_on();
            double x = fd(b);
            r = sub == 6 ? sqrt(x) : 1.0 / sqrt(x);
            int fl = f_tiny(r), nan = f_nan(b) + (x < 0);
            fp_exact_off();
            fp_note(fp_cls(sub == 6 ? "fsqrt" : "fsrra"), f_sub(b), fl, 0, nan, 0, pc);
        }
    } else if (sub == 0xE) { /* FIPR: ((p0 + p1) + p2) + p3, each p rounded to single */
        g_fp_ops++;
        int vn = (op >> 8) & 0xC, vm = (op >> 6) & 0xC, s = 0, fl = 0, ng = 0, nan = 0;
        volatile float acc = 0;
        for (int i = 0; i < 4; i++) {
            u32 a = g_cpu.fr[vn + i], b = g_cpu.fr[vm + i];
            s += f_sub(a) + f_sub(b);
            nan += f_nan(a) + f_nan(b);
            volatile float p = uf(a) * uf(b);
            prod_test(uf(a), uf(b), &fl, &ng);
            if (i) sum_test(acc, p, &fl, &ng);
            acc = i ? acc + p : p;
        }
        fp_note(fp_cls("fipr"), s, fl, ng, nan, 0, pc);
    } else if ((op & 0xF3FFu) == 0xF1FDu) { /* FTRV XMTRX,FVn: 1111 nn01 1111 1101 */
        g_fp_ops++;
        int vn = (op >> 8) & 0xC, s = 0, fl = 0, ng = 0, nan = 0;
        for (int i = 0; i < 4; i++) { s += f_sub(g_cpu.fr[vn + i]); nan += f_nan(g_cpu.fr[vn + i]); }
        for (int i = 0; i < 16; i++) { s += f_sub(g_cpu.xf[i]); nan += f_nan(g_cpu.xf[i]); }
        for (int r = 0; r < 4; r++) {
            volatile float acc = 0;
            for (int i = 0; i < 4; i++) {
                float x = uf(g_cpu.xf[4 * i + r]), v = uf(g_cpu.fr[vn + i]);
                volatile float p = x * v;
                prod_test(x, v, &fl, &ng);
                if (i) sum_test(acc, p, &fl, &ng);
                acc = i ? acc + p : p;
            }
        }
        fp_note(fp_cls("ftrv"), s, fl, ng, nan, 0, pc);
    }
}

static int is_delayed_branch(u16 op) {
    if ((op & 0xF000u) == 0xA000u || (op & 0xF000u) == 0xB000u) return 1;        /* bra, bsr */
    if ((op & 0xFF00u) == 0x8D00u || (op & 0xFF00u) == 0x8F00u) return 1;        /* bt/s, bf/s */
    if ((op & 0xF0FFu) == 0x0023u || (op & 0xF0FFu) == 0x0003u) return 1;        /* braf, bsrf */
    if ((op & 0xF0FFu) == 0x402Bu || (op & 0xF0FFu) == 0x400Bu) return 1;        /* jmp, jsr */
    return op == 0x000Bu || op == 0x002Bu;                                        /* rts, rte */
}

static void fp_hook(u32 pc) {
    if (g_fix_n >= 0) { /* the previous operation's flushed result, as the VFP11 writes it */
        g_cpu.fr[g_fix_n] = 0;
        g_fix_n = -1;
    }
    for (int i = 0; i < g_restore_n; i++) /* subnormal operands put back unless the operation wrote them */
        if (g_restore[i].reg != g_restore_dst) g_cpu.fr[g_restore[i].reg] = g_restore[i].val;
    g_restore_n = 0;
    g_fp_insns++;
    if (g_cpu.fpscr & (1u << 19)) g_fp_pr++;
    if (g_cpu.fpscr & (1u << 20)) g_fp_sz++;
    u16 op = mem_fetch16(pc);
    fp_one(pc, op);
    if (is_delayed_branch(op)) fp_one(pc + 2, mem_fetch16(pc + 2));
}

static void fp_report(void) {
    printf("fpcheck: %u FPU operations checked%s; %u instructions, %u with FPSCR.PR=1, %u with FPSCR.SZ=1\n", g_fp_ops,
           g_fpsim ? " (the consistency check's VFP11 answers applied)" : "", g_fp_insns, g_fp_pr, g_fp_sz);
    for (int i = 0; i < 24 && g_fpc[i].name; i++) {
        const FpCls *k = &g_fpc[i];
        printf("fpcheck: %-8s %9u ops  subnormal operands %u  flushed results %u (negative %u)  NaN %u  out of range %u"
               "  first %08X\n", k->name, k->n, k->sub, k->flush, k->flushneg, k->nan, k->range, k->first);
    }
}

/* ---- the stop ---- */
static u32 g_stop_pc = 0x8C053CA2u, g_stop_want = 1, g_stop_hits;
static int g_taken;
static Sh4 g_cpu_at;
static u8 *g_ram_at;
static u64 g_frame, g_insn_at, g_field_at, g_arr_pos;
static u32 g_line_at;

static u32 g_trap[8], g_trap_n, g_trap_hits[8];
static u32 g_wpc_addr, g_wpc_last, g_wpc_prev, g_wpc_n; /* SA_COLD_WATCHPC: the writer of a u32 (first 16 changes) */
static void cold_hook(u32 pc, int ctx) {
    (void)ctx;
    if (g_fpcheck) fp_hook(pc);
    if (g_wpc_addr) {
        u32 v;
        memcpy(&v, g_ram + (g_wpc_addr & (RAM_SIZE - 1)), 4);
        if (v != g_wpc_last && g_wpc_n++ < 16)
            printf("watchpc: field %llu %08X %08X -> %08X by the instruction at %08X (pr %08X)\n", (unsigned long long)g_frame,
                   g_wpc_addr, g_wpc_last, v, g_wpc_prev, g_cpu.pr);
        g_wpc_last = v;
        g_wpc_prev = pc;
    }
    for (u32 k = 0; k < g_trap_n; k++)
        if (pc == g_trap[k] && g_trap_hits[k]++ < 8) {
            printf("trap: field %llu %08X pr %08X", (unsigned long long)g_frame, pc, g_cpu.pr);
            for (int i = 0; i < 16; i++) printf(" r%d=%08X", i, g_cpu.r[i]);
            printf("\n");
        }
    if (pc != g_stop_pc || g_taken) return;
    g_stop_hits++;
    printf("coldboot: field %llu line %u: arrival %u at %08X (pr %08X r0 %08X sr %08X)\n", (unsigned long long)g_frame,
           dc_cur_line(), g_stop_hits, pc, g_cpu.pr, g_cpu.r[0], g_cpu.sr);
    if (g_stop_hits < g_stop_want) return;
    memcpy(g_ram_at, g_ram, RAM_SIZE);
    g_cpu_at = g_cpu;
    g_taken = 1;
    g_arr_pos = g_cpu.cycles + (u64)(s64)(g_sh4_slice - g_cpu.slice_left); /* the instruction count before it */
    g_line_at = dc_cur_line();
    g_field_at = g_frame;
    g_insn_at = g_arr_pos;
}

static int write_file(const char *dir, const char *name, const void *p, size_t n) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE *f = fopen(path, "wb");
    if (!f || fwrite(p, 1, n, f) != n) { fprintf(stderr, "coldboot: cannot write %s\n", path); if (f) fclose(f); return 0; }
    if (fclose(f) != 0) { fprintf(stderr, "coldboot: cannot write %s\n", path); return 0; }
    printf("coldboot: wrote %s (%u bytes)\n", path, (unsigned)n);
    return 1;
}

static void shot(const char *dir, u64 field) {
    static u32 px[1024 * 1024];
    int w = 0, h = 0;
    if (!dc_framebuffer_rgba(px, 1024, 1024, &w, &h)) return;
    char path[1024];
    snprintf(path, sizeof path, "%s/shot_%05llu.ppm", dir, (unsigned long long)field);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int i = 0; i < w * h; i++) {
        u8 rgb[3] = {(u8)px[i], (u8)(px[i] >> 8), (u8)(px[i] >> 16)};
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

static void write_cpu(const char *dir, const Sh4 *c) {
    char path[1024];
    snprintf(path, sizeof path, "%s/coldboot-cpu.txt", dir);
    FILE *f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "field %llu line %u instructions %llu arrival %u\n", (unsigned long long)g_field_at, g_line_at,
            (unsigned long long)g_insn_at, g_stop_hits);
    fprintf(f, "pc %08X pr %08X sr %08X fpscr %08X gbr %08X vbr %08X ssr %08X spc %08X sgr %08X dbr %08X\n", c->pc,
            c->pr, c->sr, c->fpscr, c->gbr, c->vbr, c->ssr, c->spc, c->sgr, c->dbr);
    fprintf(f, "expevt %08X intevt %08X mach %08X macl %08X fpul %08X\n", c->expevt, c->intevt, c->mach, c->macl, c->fpul);
    for (int i = 0; i < 16; i++) fprintf(f, "r%d %08X\n", i, c->r[i]);
    for (int i = 0; i < 8; i++) fprintf(f, "rb%d %08X\n", i, c->r_bank[i]);
    for (int i = 0; i < 16; i++) { u32 v; memcpy(&v, &c->fr[i], 4); fprintf(f, "fr%d %08X\n", i, v); }
    for (int i = 0; i < 16; i++) { u32 v; memcpy(&v, &c->xf[i], 4); fprintf(f, "xf%d %08X\n", i, v); }
    fclose(f);
}

static int io_cmp(const void *x, const void *y) {
    u32 a = ((const IoEnt *)x)->a, b = ((const IoEnt *)y)->a;
    return a < b ? -1 : a > b;
}

static void write_io(const char *dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/coldboot-io.txt", dir);
    FILE *f = fopen(path, "w");
    if (!f) return;
    qsort(g_io, g_io_n, sizeof *g_io, io_cmp);
    u32 notm = 0;
    fprintf(f, "# address reads writes first_pc last_written sizes(r|w<<4) what (%u addresses, %u not counted)\n",
            g_io_n, g_io_lost);
    for (u32 i = 0; i < g_io_n; i++) {
        const IoEnt *e = &g_io[i];
        const char *k = io_kind(e->a);
        if (strstr(k, "NOT") || strstr(k, "ABSENT") || strstr(k, "UNMAPPED")) notm++;
        fprintf(f, "%08X %u %u %08X %08X %02X %s\n", e->a, e->rd, e->wr, e->first_pc, e->last_v, e->sizes, k);
    }
    fclose(f);
    printf("coldboot: %u addresses outside main RAM touched, %u of them in areas not modelled (coldboot-io.txt)\n",
           g_io_n, notm);
}

/* ---- the run ---- */
typedef struct HostCtx { const char *dir; int shots; u32 watch, wlast; } HostCtx;

static int host_each(u32 fields, void *vctx) {
    HostCtx *h = (HostCtx *)vctx;
    g_frame = fields;
    host_vmu_frame(fields); /* a card file of SA_VMU written back as in main.c */
    if (h->watch) {
        u32 v;
        memcpy(&v, g_ram + (h->watch & (RAM_SIZE - 1)), 4);
        if (v != h->wlast) printf("coldboot: field %u %08X = %08X\n", fields, h->watch, v);
        h->wlast = v;
    }
    if (h->shots && fields % (u32)h->shots == 0) shot(h->dir, fields);
    if (fields % 100 == 0) printf("coldboot: field %u pc %08X mode %08X\n", fields, g_cpu.pc, *(u32 *)(g_ram + 0x7608B0));
    return !g_taken; /* the search mode ends after its stop */
}

static u32 fnv_buf(const u8 *p, u32 n) {
    u32 h = 2166136261u;
    for (u32 i = 0; i < n; i += 4) {
        u32 w;
        memcpy(&w, p + i, 4);
        h = (h ^ w) * 16777619u;
    }
    return h;
}

int coldboot_main(const char *gdi, const char *dir) {
    ColdOpts o;
    cold_opts_default(&o);
    o.stop_at = GAMEID_COLD_CYCLES;
    if (getenv("SA_COLD_CABLE")) o.cable = (u32)strtoul(getenv("SA_COLD_CABLE"), NULL, 0);
    if (getenv("SA_COLD_PC")) o.pc = (u32)strtoul(getenv("SA_COLD_PC"), NULL, 16);
    if (getenv("SA_COLD_FIELDS")) o.max_fields = (u32)strtoul(getenv("SA_COLD_FIELDS"), NULL, 10);
    if (getenv("SA_COLD_GD_LINES")) o.gd_lines = (u32)strtoul(getenv("SA_COLD_GD_LINES"), NULL, 10);
    if (getenv("SA_RTC_BASE")) o.rtc = (u32)strtoul(getenv("SA_RTC_BASE"), NULL, 0);
    if (getenv("SA_COLD_DELAY")) sscanf(getenv("SA_COLD_DELAY"), "%u,%u", &o.delay_card, &o.delay_tv);
    if (getenv("SA_COLD_PRESS")) sscanf(getenv("SA_COLD_PRESS"), "%u,%u", &o.press_held, &o.press_period);
    /* SA_COLD_FIND=1: no instruction count; the first arrival at SA_COLD_STOP (the PC) is the snapshot (the
     * search that gives GAMEID_COLD_CYCLES, printed as "position") */
    int find = getenv("SA_COLD_FIND") && getenv("SA_COLD_FIND")[0] == '1';
    if (find) o.stop_at = 0;
    if (getenv("SA_VMU")) o.card = 0; /* SA_VMU: none, fresh or a card file, as in main.c */
    int shots = getenv("SA_COLD_SHOTS") ? atoi(getenv("SA_COLD_SHOTS")) : 0;
    if (getenv("SA_COLD_STOP")) g_stop_pc = (u32)strtoul(getenv("SA_COLD_STOP"), NULL, 16);
    if (getenv("SA_COLD_HIT")) g_stop_want = (u32)strtoul(getenv("SA_COLD_HIT"), NULL, 10);
    for (const char *p = getenv("SA_COLD_TRAP"); p && *p && g_trap_n < 8;) { /* "pc,pc,...": registers at the first 8 arrivals */
        char *e;
        g_trap[g_trap_n] = (u32)strtoul(p, &e, 16);
        if (e == p) break;
        g_trap_n++;
        for (p = e; *p == ','; p++) {}
    }
    if (getenv("SA_COLD_WATCHPC")) g_wpc_addr = (u32)strtoul(getenv("SA_COLD_WATCHPC"), NULL, 16);
    g_ram_at = (u8 *)malloc(RAM_SIZE);
    if (!g_ram_at) return 1;
    HostCtx h = {dir, shots, getenv("SA_COLD_WATCH") ? (u32)strtoul(getenv("SA_COLD_WATCH"), NULL, 16) : 0u, ~0u};
    if (getenv("SA_VMU")) host_vmu_boot(NULL);
    g_pvr_render_hook = shots ? pvr_soft_render : NULL;
    g_io_read_hook = io_rd;
    g_io_write_hook = io_wr;
    g_interp_hook = cold_hook;
    g_fpcheck = getenv("SA_COLD_FPCHECK") || getenv("SA_COLD_FPSIM");
    g_fpsim = getenv("SA_COLD_FPSIM") != NULL;
    clock_t t0 = clock();
    ColdResult r;
    int ok = cold_prepare(gdi, &o, host_each, &h, &r);
    double secs = (double)(clock() - t0) / CLOCKS_PER_SEC;
    g_io_read_hook = NULL;
    g_io_write_hook = NULL;
    g_interp_hook = NULL;
    write_io(dir);
    if (g_fpcheck) fp_report();
    u8 *ram = NULL;
    if (find && g_taken) ram = g_ram_at;
    else if (!find && ok) {
        ram = g_ram;
        g_cpu_at = g_cpu;
        g_field_at = r.fields;
        g_line_at = dc_cur_line();
        g_insn_at = g_cpu.cycles;
        /* the stop by the count must be the PC's first arrival: the core checked the PC; an earlier arrival is wrong */
        if (g_taken)
            printf("coldboot: WARNING: the PC %08X was met before the count, at position %llu (count %llu)\n", g_stop_pc,
                   (unsigned long long)g_arr_pos, (unsigned long long)o.stop_at);
    }
    if (!ram) {
        printf("coldboot: FAILED: %s after %u fields (pc %08X) in %.0f s\n",
               find ? "no arrival at the stop" : "the preparation did not reach its stop", r.fields, r.pc, secs);
        write_file(dir, "coldboot-ram-at-end.bin", g_ram, RAM_SIZE);
        cold_finish();
        return 3;
    }
    u32 fnv = fnv_buf(ram, RAM_SIZE);
    printf("coldboot: stop in field %u, position %llu (%.1f processor seconds); fnv %08X, expected %08X: %s\n",
           r.fields, (unsigned long long)(find ? g_arr_pos : o.stop_at), secs, fnv, GAMEID_COLD_FNV,
           fnv == GAMEID_COLD_FNV ? "equal" : "DIFFERENT");
    write_cpu(dir, &g_cpu_at);
    /* boot.bin (the boot file as on the disc) and ip.bin first, read from the disc while it is still open; the image
     * last, through a .tmp renamed when whole, so that a folder holding postpal-main-ram.bin holds all three. An image
     * that is not the expected one never gets that name (the tools take the folder by it): it is kept for diagnosis
     * as coldboot-ram-different.bin. The search mode (SA_COLD_FIND) keeps what it found: a new table is made from it. */
    char name[40];
    snprintf(name, sizeof name, "/%s", r.boot_name);
    u8 *prog = NULL, *ip = (u8 *)malloc(16 * 2048);
    u32 size = 0;
    int wok = 0;
    if (gd_read_file(name, &prog, &size)) wok = write_file(dir, "boot.bin", prog, size);
    if (wok && ip && gd_read_sectors(45150, 16, ip)) wok = write_file(dir, "ip.bin", ip, 16 * 2048);
    else wok = 0;
    free(prog);
    free(ip);
    int keep = fnv == GAMEID_COLD_FNV || find;
    if (!keep) write_file(dir, "coldboot-ram-different.bin", ram, RAM_SIZE);
    else if (wok && write_file(dir, "postpal-main-ram.bin.tmp", ram, RAM_SIZE)) {
        char tmp[1024], path[1024];
        snprintf(tmp, sizeof tmp, "%s/postpal-main-ram.bin.tmp", dir);
        snprintf(path, sizeof path, "%s/postpal-main-ram.bin", dir);
        remove(path); /* this tool's own folder: an earlier run's image is replaced (rename does not replace on Windows) */
        if (rename(tmp, path) != 0) { fprintf(stderr, "coldboot: cannot rename %s\n", tmp); remove(tmp); wok = 0; }
        else printf("coldboot: %s is the image\n", path);
    } else wok = 0;
    cold_finish();
    return !keep ? 3 : wok ? 0 : 1;
}

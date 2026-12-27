/* Native blocks: hand-written exact replacements for the hottest SH-4 loops of
 * the Ninja library's basic-model draw path (static 1ST_READ code at
 * 0x8C036F60-0x8C038EFF, the same in every RAM image).
 *
 * Contract, the same as for a recompiled block (recomp.h): a native block runs
 * the guest code at its PC exactly as the interpreter would, updates c->pc and
 * c->slice_left itself, and is used only while the code bytes it was written
 * for still hash to the recorded value. Unlike a generated block it does a
 * variable amount of work, so its table cost is 1 and it checks the slice
 * itself:
 *
 *  - The guest code is cut into segments: paths between loop heads with a
 *    fixed SH-4 instruction count. A segment runs only if it fits in what is
 *    left of the slice. Otherwise the block leaves at the segment's first PC
 *    with exactly the registers, memory and slice the SH-4 code has there; a
 *    smaller block or the interpreter finishes the slice, so the slice ends
 *    on the same instruction as in a pure interpreter run.
 *  - If not even the first segment fits (or the FPU mode is not the one the
 *    code was written for), it interprets one instruction, so the dispatcher
 *    always sees progress.
 *  - Interrupts are taken only between blocks. Every operation that can raise
 *    one (a slow-path store, a store-queue flush into the TA) is followed by a
 *    c->irq_dirty check that leaves at the next instruction, like the generated
 *    code does. The same check leaves when a store hit watched code
 *    (c->code_gen moved), so the bytes are verified again before anything
 *    else runs.
 *  - Taken backward branches skip idle_check, as the generated code does for
 *    loops whose body always stores: every segment that ends in one has
 *    stored, so the check could only reset its state, and the next check
 *    resets it anyway because c->mem_stores moved.
 *  - Guest memory is read and written in program order through the same
 *    mem_* paths as the interpreter (nothing is cached across a store), and
 *    float arithmetic uses the expressions of sh4_ops.h (FCANON included), so
 *    host and 3DS give the same bits as their interpreters.
 *
 * Guest registers stay in *c, as the interpreter keeps them, except inside
 * the per-vertex loops, which hold their few live registers in locals.
 */
#include "core/natives/ninja_native.h"
#include "core/sh4_ops.h"
#include "core/natives/native_common.h"
#include "core/hw/dc_hw.h"
#include "core/video/ta.h"
#include "core/video/drawglue.h"
#ifndef __3DS__
#include "platform/host/dnstats.h" /* SA_DN_STATS (host only) */
#include "platform/host/njcheck.h" /* SA_NJ_DRAW, SA_NJ_CHECK: the draw natives' second pass on the host */
#define DNX(...) __VA_ARGS__
#else
#define DNX(...)
#endif

int g_native_enabled = 1;
u64 g_native_insns;
int g_tx_fused = 1;
#if DRAW_SKIP_BUILT
int g_draw_skip; /* the measuring key (ninja_native.h): 0, off */
#endif

#ifdef NO_NATIVE_NINJA
int native_lookup(u32 pc, RecompFront *fe) { (void)pc; (void)fe; return 0; }
#else

#if defined(__GNUC__) || defined(__clang__)
#define NATIVE_NOINLINE __attribute__((noinline))
#else
#define NATIVE_NOINLINE
#endif

/* The five natives the fused model draw calls as stages (drawglue.h) are not static there. */
#if DG_BUILD
#define NJ_STAGE
#else
#define NJ_STAGE static
#endif

/* Nothing fitted (or the FPU mode is not ours) and no state was touched: run
 * a generated block for this PC that fits the slice (the recompiler emits
 * short pieces of hot blocks for this, tools/recomp/sh4recomp.py --pieces), else
 * interpret one instruction. Either way the code runs exactly. */
static void native_fallback(Sh4 *c) {
    const RecompFront *f = recomp_lookup_fit(c->pc, c->slice_left);
    if (f) { WH_SET(c, WH_GET(f)); RECOMP_MUSTTAIL return f->fn(c); }
    WH_SET(c, WH_INT);
    sh4_step1(c);
}

static inline u32 sext16(u16 v) { return (u32)(s32)(s16)v; }

/* The 8 words of a vertex at a..a+31 all go to the store queues. */
static inline int sq_range(u32 a) {
    return (a & 0xFC000000u) == 0xE0000000u && ((a + 28u) & 0xFC000000u) == 0xE0000000u;
}

/* Vertices bound for the TA polygon FIFO skip mem_sq_flush and go straight
 * to the parser (ta_strip_vertex, ta.h), unless g_ta_direct = 0. */
#define TA_DIRECT g_ta_direct

/* QACR n names area 4: mem_sq_flush of queue n goes to the TA area. */
static inline int qacr_ta(int n) { return ((sh4_qacr(n) >> 2) & 7) == 4; }

/* pref @a goes to the TA polygon FIFO: the queue's QACR names area 4 and the
 * address has no bit of 0x01800000 (ta_area_write's sub-address below
 * 0x00800000; the 0x12/0x13 mirror included). */
static inline int sq_to_fifo(u32 a) { return !(a & 0x01800000u) && qacr_ta((int)((a >> 5) & 1)); }

/* pref @a after a vertex went into the store queue (op_pref's mem_sq_flush),
 * through the direct entry when it can take it. */
static inline void sq_flush(u32 a) {
    DNX(dn_sq(a);)
    if (TA_DIRECT && sq_to_fifo(a) && ta_strip_vertex(&g_sq[(a >> 2) & 8])) return;
    mem_sq_flush(a);
}

/* add #32,r14 ; fmov.s fr4,fr3,fr6,fr5,fr2,fr1,fr0,@-r14 ; mov.l r11,@-r14 ;
 * pref @r14, every store in the store queue (sq_range): w0..w7 land at
 * a+0..a+28, then the queue is flushed like op_pref does. */
static inline __attribute__((always_inline)) void sq_vertex(u32 a, u32 w0, u32 w1, u32 w2, u32 w3, u32 w4,
                                                            u32 w5, u32 w6, u32 w7) {
    if (LIKELY(!(a & 31))) {
        u32 *q = &g_sq[(a >> 2) & 8];
        q[0] = w0; q[1] = w1; q[2] = w2; q[3] = w3; q[4] = w4; q[5] = w5; q[6] = w6; q[7] = w7;
    } else {
        g_sq[((a + 28u) >> 2) & 15] = w7;
        g_sq[((a + 24u) >> 2) & 15] = w6;
        g_sq[((a + 20u) >> 2) & 15] = w5;
        g_sq[((a + 16u) >> 2) & 15] = w4;
        g_sq[((a + 12u) >> 2) & 15] = w3;
        g_sq[((a + 8u) >> 2) & 15] = w2;
        g_sq[((a + 4u) >> 2) & 15] = w1;
        g_sq[(a >> 2) & 15] = w0;
    }
    sq_flush(a);
}

/* fmov.s @r0+,fr0 ... fmov.s @r0+,fr3: four mem_read32 in a row, with one
 * main-RAM test when the 16 bytes lie inside one 16 MB area (MEM_RAM and
 * MEM_RAM_PTR then give the same answer for all four words). Values are kept
 * as f32 only so that they can live in FPU registers; they are never used in
 * arithmetic, so their bits pass through unchanged. */
static inline void load4(u32 a, f32 *w0, f32 *w1, f32 *w2, f32 *w3) {
    if (LIKELY(MEM_RAM(a) && (a & (RAM_SIZE - 1)) <= RAM_SIZE - 16)) {
        const u8 *p = MEM_RAM_PTR(a);
        memcpy(w0, p, 4); memcpy(w1, p + 4, 4); memcpy(w2, p + 8, 4); memcpy(w3, p + 12, 4);
    } else {
        *w0 = u2f(mem_read32(a)); *w1 = u2f(mem_read32(a + 4u));
        *w2 = u2f(mem_read32(a + 8u)); *w3 = u2f(mem_read32(a + 12u));
    }
}

/* Reads and writes of a 4-byte aligned word of main RAM through a host
 * pointer (f32 only so that the value can live in an FPU register; the bits
 * pass through unchanged); a signed half. */
static inline f32 ram_rdf(const u8 *p) { f32 v; memcpy(&v, __builtin_assume_aligned(p, 4), 4); return v; }
static inline u32 ram_rdw(const u8 *p) { u32 v; memcpy(&v, __builtin_assume_aligned(p, 4), 4); return v; }
static inline void ram_wrw(u8 *p, u32 v) { memcpy(__builtin_assume_aligned(p, 4), &v, 4); }
static inline s32 ram_rds(const u8 *p) { s16 v; memcpy(&v, __builtin_assume_aligned(p, 2), 2); return v; }

/* lds r0,fpul ; float fpul,frN ; fmul fr11,frN (FPSCR.PR = 0) */
static inline u32 uv_scale(u32 fpul, u32 f11) {
    f32 v = (f32)(s32)fpul;
    return f2u(FCANON(v * u2f(f11)));
}

/* Environment-map UV from the point's normal at `nrm`:
 *   fmov.s @r6+,fr0 ; fmov.s @r6+,fr1 ; fmov.s @r6+,fr2 ; fldi0 fr3 ;
 *   ftrv xmtrx,fv0 ; mov.l #0x8C038F14,r6 ; fmov.s @r6,fr3 ;
 *   fmul fr3,fr0 ; fadd fr3,fr0 ; fmul fr3,fr1 ; fadd fr3,fr1 ;
 *   fmov fr0,fr5 ; fmov fr1,fr6
 * Only fr5 and fr6 live on (fr0-fr3 are reloaded before the next exit
 * point), so only the first two ftrv rows are computed, with op_ftrv's
 * expression. The 0.5 at 0x8C038F14 is data and read live. */
static inline void env_uv(const Sh4 *c, u32 nrm, u32 *f5, u32 *f6) {
    const f32 v0 = u2f(mem_read32(nrm)), v1 = u2f(mem_read32(nrm + 4u)), v2 = u2f(mem_read32(nrm + 8u));
    const f32 v3 = 0.0f;
    const u32 *xf = c->xf;
    f32 x = FCANON(u2f(xf[0]) * v0 + u2f(xf[4]) * v1 + u2f(xf[8]) * v2 + u2f(xf[12]) * v3);
    f32 y = FCANON(u2f(xf[1]) * v0 + u2f(xf[5]) * v1 + u2f(xf[9]) * v2 + u2f(xf[13]) * v3);
    const f32 h = u2f(mem_read32(0x8C038F14u));
    x = FCANON(x * h);
    x = FCANON(x + h);
    y = FCANON(y * h);
    y = FCANON(y + h);
    *f5 = f2u(x);
    *f6 = f2u(y);
}

#ifdef NATIVE_TEST_EXITS
/* Test build: also leave at pseudo-random segment heads and CHK points, as if
 * the slice ended there or an interrupt came. Each such exit must leave the
 * interpreter's exact state, so a verify run must still match line for line;
 * this exercises exit paths that real runs almost never take. */
static u32 g_test_rng = 1;
#define TEST_EXIT() native_test_rng(&g_test_rng, 7)
#else
#define TEST_EXIT() 0
#endif

/* An interrupt became pending or a store hit watched code: leave at the next
 * instruction. */
#define STOP_NOW(gen) UNLIKELY(c->irq_dirty || c->code_gen != (gen) || TEST_EXIT())

/* In nj_tex_strips: leave at `npc` after `cost` instructions of the current
 * segment if STOP_NOW. */
#define CHK(npc, cost) do { if (STOP_NOW(gen)) { pc = (npc); left -= (cost); goto out; } } while (0)

/* ---- 0x8C037990: textured strip submit, no near clipping -----------------
 *
 * In: r2 = NJS_MESHSET, r4 = NJS_MODEL, r6 = material attr, r14 = store-queue
 * write pointer, gbr = 0x8C8FFE00 with +0x38 offset-colour table (4 bytes per
 * point), +0x3C vertex buffer ({sx, sy, 1/z, ARGB}, 16 bytes per point),
 * +0x44 strip counter, +0x54 fixed vertex count (3, 4) or 0 (count in the
 * list). Each strip vertex becomes a TA vertex of type 3, {0xE0000000
 * (0xF0000000 for the last), sx, sy, 1/z, u, v, ARGB, offset ARGB}. u, v are
 * the s16 pairs of meshset->vertuv times [0x8C038F10] (0x3B808083, read
 * live), or with NJD_FLAG_USE_ENV (0x8C037A5C) 0.5 * (XMTRX * normal).xy + 0.5.
 *
 * Segments, in SH-4 instructions:
 *   ENTRY  0x8C037990 -> STRIP         14 (3 to ENV if USE_ENV)
 *   STRIP  0x8C0379AC -> VERT          5/6/8 head (count from gbr+0x54, from
 *                                      the list, list with bit 15) + 11 setup
 *   VERT   0x8C0379E0 -> VERT / LAST   30 (vertex out, next one loaded)
 *   LAST   0x8C037A1C -> STRIP / EXIT  24 (last vertex, strip counter)
 *   EXIT   0x8C037A4C -> pr            3
 *   ENV    0x8C037A5C -> ESTRIP        9
 *   ESTRIP 0x8C037A6E -> EVERT         5/6/8 head + 28 setup
 *   EVERT  0x8C037ABA -> EVERT / ELAST 39
 *   ELAST  0x8C037B08 -> ESTRIP / EEXIT 16
 *   EEXIT  0x8C037B28 -> pr            3
 * ENTRY, STRIP, VERT, ENV, ESTRIP and EVERT are table entries. */
#define TX_ENTRY  0x8C037990u
#define TX_STRIP  0x8C0379ACu
#define TX_VERT   0x8C0379E0u
#define TX_LAST   0x8C037A1Cu
#define TX_EXIT   0x8C037A4Cu
#define TX_ENV    0x8C037A5Cu
#define TX_ESTRIP 0x8C037A6Eu
#define TX_EVERT  0x8C037ABAu
#define TX_ELAST  0x8C037B08u
#define TX_EEXIT  0x8C037B28u
#define TX_BYTES  0x1ACu       /* 0x8C037990-0x8C037B3B: both routines and their literal pools */
#define TX_HASH   0x29D51E56u

static inline u32 ram_rd32(u32 a) { u32 v; memcpy(&v, MEM_RAM_PTR(a), 4); return v; }

/* VERT segments (0x8C0379E0) while they fit. Returns where it stopped:
 * TX_VERT (no room in the slice, or the stores would leave the store
 * queues), TX_LAST (dt r12 reached 0) or 0x8C037A04 (STOP_NOW after the
 * flush).
 *
 * `fast` (a constant after inlining): the caller checked that the u, v and
 * index reads of every segment that can still fit lie in main RAM and that
 * the stores stay inside the store queues at 32-byte alignment, so those
 * accesses need no per-access test.
 *
 * Each segment ends by loading the next vertex into fr0-fr4 (offset colour,
 * then the vertex-buffer entry); the next segment stores them. In the fast
 * case, when both entries lie in main RAM too, every read in between is a
 * main-RAM read without side effects and no store comes before the stores
 * that use them, so the loads are done there instead, straight into the
 * store queue, and nothing has to live across the flush call. If the loop
 * stops in between, the values are read at that point, which gives the same
 * bits. Otherwise the reads happen in program order.
 *
 * `direct` (fast only, a constant too): the caller checked that every flush
 * that can still run goes to the TA polygon FIFO, so each one tries
 * ta_strip_vertex first. */
static inline __attribute__((always_inline)) u32 tex_verts_run(Sh4 *restrict c, s32 *restrict pleft, u32 gen,
                                                               const int fast, const int direct) {
    s32 left = *pleft;
    u32 r1 = c->r[1], r8 = c->r[8], r12 = c->r[12], r14 = c->r[14];
    const u32 r3 = c->r[3], r9 = c->r[9], r11 = c->r[11], f11 = c->fr[11];
    u32 pe = 0, po = 0;   /* deferred fr0-fr3 (vertex-buffer entry) / fr4 (offset colour); 0: in c->fr */
    u32 npc = TX_VERT;
    const s32 left0 = left;
    u32 v = 0, f5 = 0, f6 = 0, r0 = 0;              /* fpul, fr5, fr6, r0 of the last segment: stored once after the loop */
    DNX(g_dn_site = 0;)
    for (;;) {
        u32 u;                                   /* mov.w @r1+,r0 ; lds ; float ; mov.w @r1+,r0 ; fmul ... */
        if (fast) { s16 t[2]; memcpy(t, MEM_RAM_PTR(r1), 4); u = (u32)(s32)t[0]; v = (u32)(s32)t[1]; }
        else { u = sext16(mem_read16(r1)); v = sext16(mem_read16(r1 + 2u)); }
        r1 += 4;
        f5 = uv_scale(u, f11); f6 = uv_scale(v, f11);
        u32 w1, w2, w3, w6, w7;
        if (pe) {
            const u8 *p = MEM_RAM_PTR(pe);
            memcpy(&w1, p, 4); memcpy(&w2, p + 4, 4); memcpy(&w3, p + 8, 4); memcpy(&w6, p + 12, 4);
            w7 = ram_rd32(po);
        } else {
            w1 = c->fr[0]; w2 = c->fr[1]; w3 = c->fr[2]; w6 = c->fr[3]; w7 = c->fr[4];
        }
        if (fast) {
            u32 *q = &g_sq[(r14 >> 2) & 8];
            q[0] = r11; q[1] = w1; q[2] = w2; q[3] = w3; q[4] = f5; q[5] = f6; q[6] = w6; q[7] = w7;
            DNX(dn_sq(r14);)
            if (!direct || !ta_strip_vertex(q)) mem_sq_flush(r14);
        } else {
            sq_vertex(r14, r11, w1, w2, w3, f5, f6, w6, w7);
        }
        if (STOP_NOW(gen)) {
            /* fr0-fr4 are the words just stored (the store queue keeps them) */
            c->fr[0] = g_sq[((r14 + 4u) >> 2) & 15]; c->fr[1] = g_sq[((r14 + 8u) >> 2) & 15];
            c->fr[2] = g_sq[((r14 + 12u) >> 2) & 15]; c->fr[3] = g_sq[((r14 + 24u) >> 2) & 15];
            c->fr[4] = g_sq[((r14 + 28u) >> 2) & 15];
            pe = 0;
            r0 = v; left -= 18; npc = 0x8C037A04u;
            break;
        }
        r14 += 32;
        u32 o;                                      /* mov.w @r8+,r0 ; shll2 r0 */
        if (fast) { s16 t; memcpy(&t, MEM_RAM_PTR(r8), 2); o = (u32)(s32)t << 2; }
        else o = sext16(mem_read16(r8)) << 2;
        r8 += 2;
        u32 ca = r3 + o;                            /* fmov.s @(r0,r3),fr4 */
        u32 e = (o << 2) + r9;                      /* shll2 r0 ; add r9,r0 ; fmov.s @r0+,fr0..fr3 */
        if (fast && (direct || LIKELY(MEM_RAM(ca) && MEM_RAM(e) && (e & (RAM_SIZE - 1)) <= RAM_SIZE - 16))) {
            po = ca; pe = e;
        } else {
            pe = 0;
            c->fr[4] = mem_read32(ca);
            c->fr[0] = mem_read32(e); c->fr[1] = mem_read32(e + 4u);
            c->fr[2] = mem_read32(e + 8u); c->fr[3] = mem_read32(e + 12u);
        }
        r0 = e + 16;
        r12--;                                      /* dt r12 */
        left -= 30;
        if (r12 == 0) { npc = TX_LAST; break; }
        if (NOFIT(left < 30) || (!fast && !sq_range(r14)) || TEST_EXIT()) break;
    }
    if (pe) {   /* the deferred loads, as the last segment would have done them */
        c->fr[4] = ram_rd32(po);
        const u8 *p = MEM_RAM_PTR(pe);
        memcpy(&c->fr[0], p, 4); memcpy(&c->fr[1], p + 4, 4); memcpy(&c->fr[2], p + 8, 4); memcpy(&c->fr[3], p + 12, 4);
    }
    c->fpul = v; c->fr[5] = f5; c->fr[6] = f6; c->r[0] = r0;
    c->r[1] = r1; c->r[8] = r8; c->r[12] = r12; c->r[14] = r14;
    if (left0 - left >= 30) SET_T(c, r12 == 0);   /* a full segment ran: T of its dt (also before a STOP_NOW) */
    DNX(DN_ADD(DN_TX_SVERT, (u32)(left0 - left) / 30u);)
    c->mem_stores++;
    *pleft = left;
    return npc;
}

static NATIVE_NOINLINE u32 tex_verts(Sh4 *restrict c, s32 *restrict pleft, u32 gen) {
    const s32 left = *pleft;
    const u32 r1 = c->r[1], r8 = c->r[8], r12 = c->r[12], r14 = c->r[14];
    if (NOFIT(left < 30) || !sq_range(r14) || TEST_EXIT()) return TX_VERT;
    /* at most n segments can run: the slice, or dt r12 reaching 0 (r12 = 0 counts 2^32) */
    u64 n = (u32)left / 30;
    if (r12 != 0 && r12 < n) n = r12;
    if (MEM_RAM(r1) && (r1 & (RAM_SIZE - 1)) + 4 * n <= RAM_SIZE &&
        MEM_RAM(r8) && (r8 & (RAM_SIZE - 1)) + 2 * n <= RAM_SIZE &&
        !(r14 & 31) && (r14 & 0x03FFFFFFu) + 32 * n <= 0x04000000u) {
        /* every flush to the FIFO: both QACRs name area 4 and no address of
         * the batch has a bit of 0x01800000 (its bits 0-24 stay below
         * 0x00800000) */
        /* the direct variant also skips the per-vertex RAM test of the
         * offset colour (r3 + 4 * s16) and the vertex entry (r9 + 16 * s16):
         * every such address lies in these two windows */
        const u32 clo = c->r[3] - 0x20000u, elo = c->r[9] - 0x80000u;
        if (TA_DIRECT && (r14 & 0x01FFFFFFu) + 32 * n <= 0x00800000u && qacr_ta(0) && qacr_ta(1) &&
            MEM_RAM(clo) && (clo & (RAM_SIZE - 1)) <= RAM_SIZE - 0x40000u &&
            MEM_RAM(elo) && (elo & (RAM_SIZE - 1)) <= RAM_SIZE - 0x100000u)
            return tex_verts_run(c, pleft, gen, 1, 1);
        return tex_verts_run(c, pleft, gen, 1, 0);
    }
    return tex_verts_run(c, pleft, gen, 0, 0);
}

/* EVERT segments (0x8C037ABA), same contract: TX_EVERT, TX_ELAST or
 * 0x8C037ACE (STOP_NOW after the flush). */
static NATIVE_NOINLINE u32 env_verts(Sh4 *restrict c, s32 *restrict pleft, u32 gen) {
    s32 left = *pleft;
    u32 r8 = c->r[8], r12 = c->r[12], r14 = c->r[14];
    const u32 r1 = c->r[1], r3 = c->r[3], r9 = c->r[9], r11 = c->r[11];
    f32 v0 = u2f(c->fr[0]), v1 = u2f(c->fr[1]), v2 = u2f(c->fr[2]), v3 = u2f(c->fr[3]), v4 = u2f(c->fr[4]);
    u32 f5 = c->fr[5], f6 = c->fr[6];
    u32 npc = TX_EVERT;
    int started = 0, done = 0;
    DNX(g_dn_site = 1;)
    while (FITS(left >= 39) && sq_range(r14) && !TEST_EXIT()) {
        started = 1;
        c->mem_stores++;
        sq_vertex(r14, r11, f2u(v0), f2u(v1), f2u(v2), f5, f6, f2u(v3), f2u(v4));
        if (STOP_NOW(gen)) { left -= 10; npc = 0x8C037ACEu; break; }
        r14 += 32;
        u32 o = sext16(mem_read16(r8)) << 2;        /* mov.w @r8+,r0 ; shll2 r0 */
        r8 += 2;
        v4 = u2f(mem_read32(r3 + o));               /* fmov.s @(r0,r3),fr4 */
        u32 n = o + o + o + r1;                     /* mov r0,r6 ; add r0,r6 ; add r0,r6 ; add r1,r6 */
        u32 e = (o << 2) + r9;                      /* shll2 r0 ; add r9,r0 */
        env_uv(c, n, &f5, &f6);
        load4(e, &v0, &v1, &v2, &v3);
        c->r[0] = e + 16;
        r12--;                                      /* dt r12 */
        left -= 39;
        done = 1;
        DNX(DN(DN_TX_SEVERT);)
        if (r12 == 0) { npc = TX_ELAST; break; }
    }
    if (started) {
        c->r[8] = r8; c->r[12] = r12; c->r[14] = r14;
        c->fr[0] = f2u(v0); c->fr[1] = f2u(v1); c->fr[2] = f2u(v2); c->fr[3] = f2u(v3); c->fr[4] = f2u(v4);
        c->fr[5] = f5; c->fr[6] = f6;
    }
    if (done) { c->r[6] = 0x8C038F14u; SET_T(c, r12 == 0); }
    *pleft = left;
    return npc;
}

/* ---- fused strips (0x8C0379AC to a strip counter's dt) -----------------------
 *
 * Whole strips of the opaque textured submit at once. A strip is its STRIP
 * head and setup, its n - 1 VERT segments and the LAST segment: head + 11 +
 * 30 (n - 1) + 24 instructions (head 5, 6 or 8). tx_fused runs strips while
 * the code above would run each of them without stopping, every vertex to the
 * TA polygon FIFO through the direct entry's inline path:
 *  - the strip fits in what is left of the slice, nothing pending (STOP_NOW
 *    false at the start; nothing in a fused strip can make it true, below),
 *    2 <= n (fewer makes dt r12 wrap: left to the segments) and the vertices
 *    of the run fit g_txf_w (a slice holds about 210);
 *  - every store-queue address of the strip 32-byte aligned below the FIFO's
 *    0x00800000 (sq_to_fifo), both QACRs area 4, ta_strip_fast();
 *  - the count, index and UV reads in main RAM, the offset-colour table and
 *    the vertex buffer windows of any s16 index in main RAM (tx_fuse_ok), and
 *    the strip counter's store (gbr+68) into an unwatched main-RAM line.
 * Then no store of a strip can raise an interrupt or move c->code_gen, and the
 * per-vertex code would not have left early. Guest memory is read and the
 * counter written in program order (each strip's reads, then its counter
 * store); the vertices go to the TA afterwards, all of them in one call of
 * ta_strips (txf_send; where it declines, one ta_strip_vertex each, and a
 * vertex that one declines through the store queue and mem_sq_flush as the
 * segments do), which feeds the state hash in their order: the TA sees the
 * same parameter stream, and its capture is not guest-visible. The last
 * vertex's v (fpul) is the s16 read in the vertex loop, before the counter's
 * store, not read again. After each strip the state is what the
 * segments leave after its counter's dt r0 (0x8C037A48); it stops before a
 * strip that does not qualify (the segments take it, at 0x8C0379AC) or when
 * the counter reaches 0. What it leaves: r0 = the last counter, T = (r0 ==
 * 0), r1 and r8 past the strips' UV pairs and indices, r11 = 0xF0000000, r12
 * = 0, r14 past the vertices, fr0-fr4 the last vertex's buffer entry and
 * offset colour, fr5/fr6 its u, v, fpul its v (s16), the store-queue halves
 * holding the last two vertices, c->mem_stores + 2 per strip (the VERT run
 * and the LAST segment each count one). */
#define TXF_MAX 256u
static u32 g_txf_w[TXF_MAX][8];   /* the run's TA vertex parameters, as the store queue holds them */
_Static_assert(TXF_MAX <= TA_STRIPS_ROOM, "a fused run fits what ta_strips_room gives");

/* Where a fused run is built: with stripidx or stripjob (ta.h) where the GPU or the job reads it, else g_txf_w and the
 * caller's *len. With both off this costs a run the one test. */
static inline u32 (*txf_room(u32 **len))[8] {
    u32 (*const w)[8] = g_ta_stripidx | g_ta_stripjob ? ta_strips_room(len) : NULL;
    return (u32 (*)[8])__builtin_assume_aligned(w ? w : g_txf_w, 4); /* said so, GCC keeps the stm of txf_strip */
}

/* The run's nv vertices to the TA: the whole strips through ta_strips, else (it
 * declines: a strip is open, the capture array is full, or ta_strip_fast() no
 * longer holds) one by one as the per-vertex segments do (tex_verts_run):
 * ta_strip_vertex, and where that declines (0: the generic path has to take
 * the vertex) the vertex goes into its store queue half (the vertices lie at
 * a0, a0 + 32, ... as r14 moves) and mem_sq_flush. -DTXF_TEST_DECLINE (a test
 * build, host) takes the last way for every vertex, as if both declined: the
 * state log and the captured frames must not change. */
static inline void txf_send(const u32 (*w)[8], const u32 *len, u32 ns, u32 nv, u32 a0) {
#ifndef TXF_TEST_DECLINE
    if (ta_strips(w, len, ns) DNX(&& (DN(DN_TX_TAOK), 1))) return;
    DNX(DN(DN_TX_TAFALL);)
#endif
    for (u32 k = 0; k < nv; k++) {
#ifndef TXF_TEST_DECLINE
        if (ta_strip_vertex(w[k])) continue;
#endif
        const u32 a = a0 + 32u * k;
        memcpy(&g_sq[(a >> 2) & 8], w[k], 32);
        mem_sq_flush(a);
    }
}
#define TXF_ENABLED g_tx_fused

/* Once per native call: the TA and the read windows of the meshset (r3, r9,
 * gbr and the QACRs cannot change while the submit runs, nor can
 * ta_strip_fast while only its vertices arrive). */
static int tx_fuse_ok(const Sh4 *c) {
    const u32 clo = c->r[3] - 0x20000u, elo = c->r[9] - 0x80000u, cnt = c->gbr + 68u;
    DNX(if (!TA_DIRECT) DN(DN_FOK_DIRECT);
        else if (!qacr_ta(0) || !qacr_ta(1)) DN(DN_FOK_QACR);
        else if (!ta_strip_fast()) DN(DN_FOK_TAFAST);
        else if (!MEM_RAM(clo) || (clo & (RAM_SIZE - 1)) > RAM_SIZE - 0x40000u) DN(DN_FOK_COLWIN);
        else if (!MEM_RAM(elo) || (elo & (RAM_SIZE - 1)) > RAM_SIZE - 0x100000u) DN(DN_FOK_VBWIN);
        else if (!MEM_RAM(cnt) || (cnt & (RAM_SIZE - 1)) > RAM_SIZE - 20u || (cnt & 3u) ||
                 !ram_unwatched(cnt & (RAM_SIZE - 1), 4)) DN(DN_FOK_CNT);)
    return TA_DIRECT && qacr_ta(0) && qacr_ta(1) && ta_strip_fast() &&
           MEM_RAM(clo) && (clo & (RAM_SIZE - 1)) <= RAM_SIZE - 0x40000u &&
           MEM_RAM(elo) && (elo & (RAM_SIZE - 1)) <= RAM_SIZE - 0x100000u &&
           MEM_RAM(cnt) && (cnt & (RAM_SIZE - 1)) <= RAM_SIZE - 20u && !(cnt & 3u) &&   /* +68 and +84 */
           ram_unwatched(cnt & (RAM_SIZE - 1), 4);
}

/* Vertices k0 .. n - 1 of a strip (index list pi, UV pairs pu) into q, 8 words each, the last one marked as the
 * strip's end; uv is left holding the last vertex's UV pair. */
static inline __attribute__((always_inline)) void txf_strip(u32 *q, const u8 *pi, const u8 *pu, const u8 *pv,
                                                            const u8 *pc, u32 f11, u32 k0, u32 n, s16 *uv) {
    for (u32 k = k0; k < n; k++, q += 8) {
        s16 ix;
        memcpy(&ix, pi + 2u * k, 2);
        memcpy(uv, pu + 4u * k, 4);
        const u8 *const e = pv + 16 * (s32)ix;
        q[0] = 0xE0000000u;                          /* r11 */
        memcpy(&q[1], e, 12);                        /* sx, sy, 1/z */
        q[4] = uv_scale((u32)(s32)uv[0], f11);       /* u, v */
        q[5] = uv_scale((u32)(s32)uv[1], f11);
        memcpy(&q[6], e + 12, 4);                    /* base ARGB */
        memcpy(&q[7], pc + 4 * (s32)ix, 4);          /* offset ARGB */
    }
    q[-8] = 0xF0000000u;                             /* the LAST segment's r11 */
}

/* Strips from 0x8C0379AC while they qualify (tx_fuse_ok held for this call):
 * returns 0 with nothing changed if the first does not, else 1 with the state
 * after the last one's dt r0 and *pleft charged. */
static NATIVE_NOINLINE int tx_fused(Sh4 *restrict c, s32 *restrict pleft, u32 gen) {
    u32 *const r = c->r;
    if (STOP_NOW(gen)) return 0;
    const u32 gbr = c->gbr, f11 = c->fr[11];
    const u8 *const pv = MEM_RAM_PTR(r[9]), *const pc = MEM_RAM_PTR(r[3]); /* +16 / +4 per s16 index */
    u32 lbuf[TXF_MAX / 2], *len = lbuf;
    u32 (*const w)[8] = txf_room(&len);
    const u32 r14_0 = r[14];
    u32 ip = r[8], uvp = r[1], r14 = r14_0, nv = 0, ns = 0, cnt = 0;
    DNX(unsigned dn_why = 0;)
    s32 left = *pleft;
    s16 uv[2] = {0, 0};                              /* the UV pair last read: its v is the fpul left */
#if DRAW_SKIP_BUILT
    const int skip = g_draw_skip & DRAW_SKIP_STRIPS; /* the measuring key: only the last two vertices built (ninja_native.h) */
#else
    enum { skip = 0 };
#endif
    u32 lsp = 0, luv = 0, ln = 0;                    /* skip: the last strip's index and UV pointers, count */
    for (;;) {
        const u32 fixed = mem_read32(gbr + 84u);     /* mov.l @(84,gbr),r0 */
        u32 n, head, sp = ip;
        if (fixed != 0) { n = fixed; head = 5; }
        else {
            DNX(dn_why = 1;)
            if (!MEM_RAM(sp) || (sp & (RAM_SIZE - 1)) > RAM_SIZE - 2u) break;
            const u32 k = sext16(mem_read16(sp));    /* mov.w @r8+,r12 */
            sp += 2;
            if ((s32)k >= 0) { n = k; head = 6; } else { n = k & 0x7FFFu; head = 8; }
        }
        DNX(dn_why = n < 2 ? 2 : 3;)
        if (n < 2 || n > TXF_MAX - nv) break;
        const s32 cost = (s32)(head + 11u + 30u * (n - 1u) + 24u);
        DNX(dn_why = 4;)
        if (NOFIT(cost > left)) break;
        DNX(dn_why = 5;)
        if ((r14 & 31u) || (r14 & 0xFC000000u) != 0xE0000000u || (r14 & 0x01FFFFFFu) + 32u * n > 0x00800000u) break;
        DNX(dn_why = 6;)
        if (!MEM_RAM(sp) || (sp & (RAM_SIZE - 1)) + 2u * n > RAM_SIZE) break;
        DNX(dn_why = 7;)
        if (!MEM_RAM(uvp) || (uvp & (RAM_SIZE - 1)) + 4u * n > RAM_SIZE) break;
        DNX(dn_why = 8;)
        if (ns && TEST_EXIT()) break;                /* test builds: hand some strips to the segments */
        if (!skip) txf_strip(w[nv], MEM_RAM_PTR(sp), MEM_RAM_PTR(uvp), pv, pc, f11, 0, n, uv);
        else { lsp = sp; luv = uvp; ln = n; }
        len[ns++] = n;
        nv += n;
        ip = sp + 2u * n;
        uvp += 4u * n;
        r14 += 32u * n;
        left -= cost;
        c->mem_stores += 2;
        cnt = mem_read32(gbr + 68u) - 1;             /* mov.l @(68,gbr),r0 ; dt r0 ; mov.l r0,@(68,gbr) */
        (void)mem_w32(gbr + 68u, cnt);
        DNX(dn_why = 9;)
        if (cnt == 0) break;
    }
    DNX(DN(DN_TXB0 + dn_why);)
    if (ns == 0) return 0;
    DNX(DN_ADD(DN_TX_FSTRIP, ns); DN_ADD(DN_TX_FVERT, nv);)
    if (!skip) txf_send(w, len, ns, nv, r14_0);
    else { /* the measuring key: nothing sent; the last strip's last two vertices only, for the queues and registers */
        txf_strip(w[0], MEM_RAM_PTR(lsp), MEM_RAM_PTR(luv), pv, pc, f11, ln - 2u, ln, uv);
        nv = 2;
    }
    const u32 *const l1 = w[nv - 1], *const l0 = w[nv - 2];         /* both in the last strip (n >= 2) */
    const u32 a1 = r14 - 32u;
    u32 *const q1 = &g_sq[(a1 >> 2) & 8], *const q0 = &g_sq[((a1 >> 2) & 8) ^ 8];
    memcpy(q1, l1, 32); memcpy(q0, l0, 32);
    c->fr[0] = l1[1]; c->fr[1] = l1[2]; c->fr[2] = l1[3]; c->fr[3] = l1[6]; c->fr[4] = l1[7];
    c->fr[5] = l1[4]; c->fr[6] = l1[5];
    c->fpul = (u32)(s32)uv[1];                       /* the last vertex's v, as read before the counter's store */
    r[0] = cnt;
    SET_T(c, cnt == 0);
    r[1] = uvp;
    r[8] = ip;
    r[11] = 0xF0000000u;
    r[12] = 0;
    r[14] = r14;
    *pleft = left;
    return 1;
}

/* The environment-mapped submit's strips (0x8C037A6E to a strip counter's dt),
 * the same way: ESTRIP head + 28 setup + 39 per EVERT segment (n - 1 of them) +
 * 16 for ELAST, every vertex's u, v from its normal (env_uv: XMTRX rows 0 and 1
 * and the 0.5 at 0x8C038F14, read live by the code but not stored to by these
 * strips, so read once here). Also needs the normals window of any s16 index
 * (r1 + 12 * index) in main RAM. What it leaves: r0 = the last counter, T,
 * r6 = 0x8C038F14, r8 past the indices (r1, the normals, does not move), r11
 * = 0xF0000000, r12 = 0, r14 past the vertices, fr0-fr4 the last vertex's
 * buffer entry and offset colour, fr5/fr6 its u, v, the store-queue halves
 * holding the last two vertices, c->mem_stores + n per strip (one per EVERT
 * segment and one for ELAST, as the segments count). fpul is not touched. */
static int tx_env_fuse_ok(const Sh4 *c) {
    const u32 nlo = c->r[1] - 0x60000u;              /* r1 + 12 * s16 */
    return tx_fuse_ok(c) && MEM_RAM(nlo) && (nlo & (RAM_SIZE - 1)) <= RAM_SIZE - 0xC0000u &&
           ((c->gbr + 68u) & (RAM_SIZE - 1)) != (0x8C038F14u & (RAM_SIZE - 1));   /* h stays what it was */
}

static NATIVE_NOINLINE int tx_env_fused(Sh4 *restrict c, s32 *restrict pleft, u32 gen) {
    u32 *const r = c->r;
    if (STOP_NOW(gen)) return 0;
    const u32 gbr = c->gbr;
    const u8 *const pv = MEM_RAM_PTR(r[9]), *const pc = MEM_RAM_PTR(r[3]), *const pn = MEM_RAM_PTR(r[1]);
    const u32 *const xf = c->xf;
    const f32 x0 = u2f(xf[0]), x4 = u2f(xf[4]), x8 = u2f(xf[8]), x12 = u2f(xf[12]);
    const f32 y1 = u2f(xf[1]), y5 = u2f(xf[5]), y9 = u2f(xf[9]), y13 = u2f(xf[13]);
    const f32 h = u2f(mem_read32(0x8C038F14u));
    u32 lbuf[TXF_MAX / 2], *len = lbuf;
    u32 (*const w)[8] = txf_room(&len);
    const u32 r14_0 = r[14];
    u32 ip = r[8], r14 = r14_0, nv = 0, ns = 0, cnt = 0;
    DNX(unsigned dn_why = 0;)
    s32 left = *pleft;
#if DRAW_SKIP_BUILT
    const int skip = g_draw_skip & DRAW_SKIP_STRIPS; /* the measuring key (ninja_native.h) */
#else
    enum { skip = 0 };
#endif
    u32 lsp = 0, ln = 0;                             /* skip: the last strip's index pointer and count */
    /* vertices k0 .. n - 1 of a strip (index list pi) into q, the last one marked as the strip's end */
#define TXF_ENV_STRIP(q0, pi, k0, n) do { \
        u32 *q = (q0); \
        for (u32 k = (k0); k < (n); k++, q += 8) { \
            s16 ix; \
            memcpy(&ix, (pi) + 2u * k, 2); \
            const u8 *const e = pv + 16 * (s32)ix, *const nm = pn + 12 * (s32)ix; \
            f32 v0, v1, v2; \
            memcpy(&v0, nm, 4); memcpy(&v1, nm + 4, 4); memcpy(&v2, nm + 8, 4); \
            const f32 v3 = 0.0f; \
            f32 x = FCANON(x0 * v0 + x4 * v1 + x8 * v2 + x12 * v3);   /* env_uv's expressions */ \
            f32 y = FCANON(y1 * v0 + y5 * v1 + y9 * v2 + y13 * v3); \
            x = FCANON(x * h); \
            x = FCANON(x + h); \
            y = FCANON(y * h); \
            y = FCANON(y + h); \
            q[0] = 0xE0000000u; \
            memcpy(&q[1], e, 12); \
            q[4] = f2u(x); \
            q[5] = f2u(y); \
            memcpy(&q[6], e + 12, 4); \
            memcpy(&q[7], pc + 4 * (s32)ix, 4); \
        } \
        q[-8] = 0xF0000000u;                         /* ELAST's r11 */ \
    } while (0)
    for (;;) {
        const u32 fixed = mem_read32(gbr + 84u);
        u32 n, head, sp = ip;
        if (fixed != 0) { n = fixed; head = 5; }
        else {
            DNX(dn_why = 1;)
            if (!MEM_RAM(sp) || (sp & (RAM_SIZE - 1)) > RAM_SIZE - 2u) break;
            const u32 k = sext16(mem_read16(sp));
            sp += 2;
            if ((s32)k >= 0) { n = k; head = 6; } else { n = k & 0x7FFFu; head = 8; }
        }
        DNX(dn_why = n < 2 ? 2 : 3;)
        if (n < 2 || n > TXF_MAX - nv) break;
        const s32 cost = (s32)(head + 28u + 39u * (n - 1u) + 16u);
        DNX(dn_why = 4;)
        if (NOFIT(cost > left)) break;
        DNX(dn_why = 5;)
        if ((r14 & 31u) || (r14 & 0xFC000000u) != 0xE0000000u || (r14 & 0x01FFFFFFu) + 32u * n > 0x00800000u) break;
        DNX(dn_why = 6;)
        if (!MEM_RAM(sp) || (sp & (RAM_SIZE - 1)) + 2u * n > RAM_SIZE) break;
        DNX(dn_why = 8;)
        if (ns && TEST_EXIT()) break;
        if (!skip) TXF_ENV_STRIP(w[nv], MEM_RAM_PTR(sp), 0, n);
        else { lsp = sp; ln = n; }
        len[ns++] = n;
        nv += n;
        ip = sp + 2u * n;
        r14 += 32u * n;
        left -= cost;
        c->mem_stores += n;
        cnt = mem_read32(gbr + 68u) - 1;
        (void)mem_w32(gbr + 68u, cnt);
        DNX(dn_why = 9;)
        if (cnt == 0) break;
    }
    DNX(DN(DN_TXB0 + dn_why);)
    if (ns == 0) return 0;
    DNX(DN_ADD(DN_TX_EFSTRIP, ns); DN_ADD(DN_TX_EFVERT, nv);)
    if (!skip) txf_send(w, len, ns, nv, r14_0);
    else { /* the measuring key: nothing sent; the last strip's last two vertices only, for the queues and registers */
        TXF_ENV_STRIP(w[0], MEM_RAM_PTR(lsp), ln - 2u, ln);
        nv = 2;
    }
#undef TXF_ENV_STRIP
    const u32 *const l1 = w[nv - 1], *const l0 = w[nv - 2];
    const u32 a1 = r14 - 32u;
    u32 *const q1 = &g_sq[(a1 >> 2) & 8], *const q0 = &g_sq[((a1 >> 2) & 8) ^ 8];
    memcpy(q1, l1, 32); memcpy(q0, l0, 32);
    c->fr[0] = l1[1]; c->fr[1] = l1[2]; c->fr[2] = l1[3]; c->fr[3] = l1[6]; c->fr[4] = l1[7];
    c->fr[5] = l1[4]; c->fr[6] = l1[5];
    r[0] = cnt;
    SET_T(c, cnt == 0);
    r[6] = 0x8C038F14u;
    r[8] = ip;
    r[11] = 0xF0000000u;
    r[12] = 0;
    r[14] = r14;
    *pleft = left;
    return 1;
}

/* ---- strips bound for a RAM list (g_nj_draw NJD_TXRAM) -------------------------------------------------------
 *
 * The plain submit's strips whose store queues name main RAM, not the TA (both QACRs area 3: the game builds a
 * display list in RAM that a channel-2 DMA sends to the TA a field later), whole strips at once from 0x8C0379AC to a
 * strip counter's dt r0, as tx_fused does for the TA. With both QACRs on area 3 each pref of the segments is
 * mem_sq_flush's plain copy of the 8 words to 0x0C000000 | (r14 & 0x03FFFFE0) when that line is unwatched, with
 * c->mem_stores += 8; this sink writes the same 8 words to the same place, vertex by vertex in program order: vertex
 * k's index, UV pair, vertex-buffer entry and offset colour are read after vertex k - 1's words are stored and before
 * its own, as the segments read them, so an output line that lies over an input gives what the segments read. A
 * strip qualifies (else it is left to the segments, untouched: the tests only read) when
 *  - (once per call, tx_ram_ok) the switches; QACR0 and QACR1 name area 3; the offset-colour window (r3 - 0x20000,
 *    0x40000 bytes) and the vertex-buffer window (r9 - 0x80000, 0x100000 bytes) each inside one mirror of main RAM;
 *    gbr+68 in main RAM, 4-aligned, at most RAM_SIZE - 20 (+68 and +84), its line unwatched;
 *  - nothing is pending at the call (STOP_NOW);
 *  - its count (gbr+84, or the list's word) is 2 <= n <= NJ_RAM_NMAX (fewer wraps dt r12; the bound keeps 32 n from
 *    wrapping) and its cost head + 11 + 30 (n - 1) + 24 fits the slice;
 *  - r14 is 32-byte aligned in 0xE0000000-0xE3FFFFFF and (r14 & 0x03FFFFFF) + 32 n <= 0x04000000 (every store of the
 *    strip stays in the store queues); its RAM offset off = r14 & 0x00FFFFE0 has (off >> 5) + n + 3 <= RAM_SIZE >> 5
 *    (no mirror wrap; the bound ram_unwatched_w needs) and no line of [off, off + 32 n) is watched;
 *  - the n indices and the n UV pairs lie in main RAM; not a test exit after the first strip.
 * Then no store of the strip raises an interrupt or moves c->code_gen (main RAM, unwatched lines: nothing during a
 * native sets a line), and the segments would not have left inside it. The environment-mapped submit is not taken:
 * its segments read the 0.5 at 0x8C038F14 for every vertex, which a vertex line over that word would change.
 * After each strip the state is what the segments leave after its counter's dt r0 (0x8C037A48); what it leaves is
 * tx_fused's (r0, T, r1, r8, r11 = 0xF0000000, r12 = 0, r14, fr0-fr6, fpul the last v as an s16), the store-queue
 * halves holding the strip's last two vertices (copied from their lines before the counter's store, which may lie
 * over them), c->mem_stores + 2 + 8 n per strip (the VERT run and the LAST segment one each, each flush 8). The TA
 * gets nothing from this path, as from the segments. */
#define NJ_RAM_NMAX 0x8000u
typedef u32 __attribute__((may_alias)) u32a;   /* a store into guest RAM that any read of the loop may alias */
#ifndef NJ_PLANT
/* tests/njdraw_check.c only: planted fault k (1 the strip's offset colours read before its first store, 2 the watch
 * test left out, 3 the last two vertices copied after the counter's store, 4 the store count without the 2) */
#define NJ_PLANT(k) 0
#endif

static int tx_ram_ok(const Sh4 *c) {
    const u32 clo = c->r[3] - 0x20000u, elo = c->r[9] - 0x80000u, cnt = c->gbr + 68u;
    DNX(if (!(g_nj_draw & NJD_TXRAM)) DN(DN_TXM_NOK_BIT);
        else if (((sh4_qacr(0) >> 2) & 7) != 3 || ((sh4_qacr(1) >> 2) & 7) != 3) DN(DN_TXM_NOK_QACR);
        else if (!(MEM_RAM(clo) && (clo & (RAM_SIZE - 1)) <= RAM_SIZE - 0x40000u &&
                   MEM_RAM(elo) && (elo & (RAM_SIZE - 1)) <= RAM_SIZE - 0x100000u &&
                   MEM_RAM(cnt) && (cnt & (RAM_SIZE - 1)) <= RAM_SIZE - 20u && !(cnt & 3u) &&
                   ram_unwatched(cnt & (RAM_SIZE - 1), 4))) DN(DN_TXM_NOK_WIN);)
    return (g_nj_draw & NJD_TXRAM) && ((sh4_qacr(0) >> 2) & 7) == 3 && ((sh4_qacr(1) >> 2) & 7) == 3 &&
           MEM_RAM(clo) && (clo & (RAM_SIZE - 1)) <= RAM_SIZE - 0x40000u &&
           MEM_RAM(elo) && (elo & (RAM_SIZE - 1)) <= RAM_SIZE - 0x100000u &&
           MEM_RAM(cnt) && (cnt & (RAM_SIZE - 1)) <= RAM_SIZE - 20u && !(cnt & 3u) &&   /* +68 and +84 */
           ram_unwatched(cnt & (RAM_SIZE - 1), 4);
}

/* Strips from 0x8C0379AC to RAM while they qualify (tx_ram_ok held for this call): returns 0 with nothing changed
 * if the first does not, else 1 with the state after the last one's dt r0 and *pleft charged. */
static NATIVE_NOINLINE int tx_ram_fused(Sh4 *restrict c, s32 *restrict pleft, u32 gen) {
    u32 *const r = c->r;
    if (STOP_NOW(gen)) return 0;
    const u32 gbr = c->gbr, f11 = c->fr[11];
    const u8 *const pv = MEM_RAM_PTR(r[9]), *const pc = MEM_RAM_PTR(r[3]); /* +16 / +4 per s16 index */
    u32 ip = r[8], uvp = r[1], r14 = r[14], ns = 0, cnt = 0;
    u32 last[16];                                    /* the last strip's last two vertices */
    DNX(unsigned dn_why = 0; u32 dn_nv = 0; DN(DN_TXM_RUN);)
    s32 left = *pleft;
    s16 uv[2] = {0, 0};                              /* the UV pair last read: its v is the fpul left */
    for (;;) {
        const u32 fixed = mem_read32(gbr + 84u);     /* mov.l @(84,gbr),r0 */
        u32 n, head, sp = ip;
        if (fixed != 0) { n = fixed; head = 5; }
        else {
            DNX(dn_why = 1;)
            if (!MEM_RAM(sp) || (sp & (RAM_SIZE - 1)) > RAM_SIZE - 2u) break;
            const u32 k = sext16(mem_read16(sp));    /* mov.w @r8+,r12 */
            sp += 2;
            if ((s32)k >= 0) { n = k; head = 6; } else { n = k & 0x7FFFu; head = 8; }
        }
        DNX(dn_why = 2;)
        if (n < 2 || n > NJ_RAM_NMAX) break;
        const s32 cost = (s32)(head + 11u + 30u * (n - 1u) + 24u);
        DNX(dn_why = 4;)
        if (NOFIT(cost > left)) break;
        DNX(dn_why = 5;)
        if ((r14 & 31u) || (r14 & 0xFC000000u) != 0xE0000000u || (r14 & 0x03FFFFFFu) + 32u * n > 0x04000000u) break;
        const u32 off = r14 & 0x00FFFFE0u;           /* mem_sq_flush's 0x0C000000 | (r14 & 0x03FFFFE0), area 3 */
        DNX(dn_why = 6;)
        if ((off >> 5) + n + 3u > (RAM_SIZE >> 5) || (!NJ_PLANT(2) && !ram_unwatched_w(off >> 5, n))) break;
        DNX(dn_why = 7;)
        if (!MEM_RAM(sp) || (sp & (RAM_SIZE - 1)) + 2u * n > RAM_SIZE) break;
        if (!MEM_RAM(uvp) || (uvp & (RAM_SIZE - 1)) + 4u * n > RAM_SIZE) break;
        DNX(dn_why = 8;)
        if (ns && TEST_EXIT()) break;                /* test builds: hand some strips to the segments */
        const u8 *const pi = MEM_RAM_PTR(sp), *const pu = MEM_RAM_PTR(uvp);
        u8 *q = g_ram_arr + off;
        u32 pl_col[64];
        if (NJ_PLANT(1))
            for (u32 k = 0; k < n && k < 64; k++) { s16 ix; memcpy(&ix, pi + 2u * k, 2); memcpy(&pl_col[k], pc + 4 * (s32)ix, 4); }
        for (u32 k = 0; k < n; k++, q += 32) {       /* vertex k: its reads, then its 8 words (its pref) */
            s16 ix;
            memcpy(&ix, pi + 2u * k, 2);
            memcpy(uv, pu + 4u * k, 4);
            const u8 *const e = pv + 16 * (s32)ix;
            u32 w1, w2, w3, w6, w7;                  /* every read of the vertex before its first store */
            memcpy(&w1, e, 4); memcpy(&w2, e + 4, 4); memcpy(&w3, e + 8, 4);   /* sx, sy, 1/z */
            memcpy(&w6, e + 12, 4);                  /* base ARGB */
            memcpy(&w7, pc + 4 * (s32)ix, 4);        /* offset ARGB */
            if (NJ_PLANT(1) && k < 64) w7 = pl_col[k];
            const u32 w4 = uv_scale((u32)(s32)uv[0], f11), w5 = uv_scale((u32)(s32)uv[1], f11);   /* u, v */
            u32a *const o = (u32a *)__builtin_assume_aligned(q, 32);   /* the pref: may alias every read above */
            o[0] = k + 1u == n ? 0xF0000000u : 0xE0000000u;   /* r11: the LAST segment's for the last vertex */
            o[1] = w1; o[2] = w2; o[3] = w3; o[4] = w4; o[5] = w5; o[6] = w6; o[7] = w7;
        }
        if (!NJ_PLANT(3)) memcpy(last, q - 64, 64);  /* before the counter's store, which may lie over them */
        ns++;
        DNX(dn_nv += n;)
        ip = sp + 2u * n;
        uvp += 4u * n;
        r14 += 32u * n;
        left -= cost;
        c->mem_stores += (NJ_PLANT(4) ? 0u : 2u) + 8u * n;
        cnt = mem_read32(gbr + 68u) - 1;             /* mov.l @(68,gbr),r0 ; dt r0 ; mov.l r0,@(68,gbr) */
        (void)mem_w32(gbr + 68u, cnt);
        if (NJ_PLANT(3)) memcpy(last, q - 64, 64);
        DNX(dn_why = 9;)
        if (cnt == 0) break;
    }
    DNX(DN(DN_TXMB0 + dn_why);)
    if (ns == 0) return 0;
    DNX(DN_ADD(DN_TXM_STRIP, ns); DN_ADD(DN_TXM_VERT, dn_nv);)
    const u32 a1 = r14 - 32u;
    u32 *const q1 = &g_sq[(a1 >> 2) & 8], *const q0 = &g_sq[((a1 >> 2) & 8) ^ 8];
    for (int i = 0; i < 8; i++) { q1[i] = last[8 + i]; q0[i] = last[i]; }
    c->fr[0] = last[9]; c->fr[1] = last[10]; c->fr[2] = last[11]; c->fr[3] = last[14]; c->fr[4] = last[15];
    c->fr[5] = last[12]; c->fr[6] = last[13];
    c->fpul = (u32)(s32)uv[1];                       /* the last vertex's v, as read before the counter's store */
    r[0] = cnt;
    SET_T(c, cnt == 0);
    r[1] = uvp;
    r[8] = ip;
    r[11] = 0xF0000000u;
    r[12] = 0;
    r[14] = r14;
    *pleft = left;
    return 1;
}

/* ---- strips of a model that lies outside the picture (offscreen.h; g_offscreen NJO_CLEAR) ---------------------
 *
 * What tx_fused does, and with env tx_env_fused, but for the vertices: they are neither made nor sent. The count words are
 * read one after the other, for what each strip costs and how far r8, r1 and r14 move; what the last strip leaves in the
 * registers and the store queues is made from its last two vertices, before its counter's store, as the game reads them.
 * The model's draw has set g_nj_out.on. Taken where the fused form would take the strips (tx_fuse_ok or tx_env_fuse_ok held
 * for this call; a strip fits what is left of the slice, its lists lie in main RAM, its addresses below the FIFO's end), and
 * with the lists clear of the counter, whose stores are put together into one. Returns 0 with nothing changed when the first
 * strip does not qualify, else what tx_fused does. NJ_PLANT(50..53, 57..59): tests/offscreen_check.c's faults. */
#if DG_BUILD
static NATIVE_NOINLINE void tx_out_depth(const u8 *pv, const u8 *pi, u32 n) {
    for (u32 k = 0; k < n; k++) ta_z_add(ram_rdw(pv + 16 * ram_rds(pi + 2u * k) + 8));
}

static NATIVE_NOINLINE int tx_out(Sh4 *restrict c, s32 *restrict pleft, u32 gen, int env) {
    u32 *const r = c->r;
    if (STOP_NOW(gen)) return 0;
    const u8 *const pv = MEM_RAM_PTR(r[9]), *const pc = MEM_RAM_PTR(r[3]);
    u8 *const g = MEM_RAM_PTR(c->gbr + 68u);
    const u32 fixed = ram_rdw(g + 16), cnt0 = ram_rdw(g), co = (u32)(g - g_ram_arr), a0 = r[14];
    const u32 io0 = r[8] & (RAM_SIZE - 1), uo0 = r[1] & (RAM_SIZE - 1);
    const u32 ilim = io0 < co + 4u && !NJ_PLANT(57) ? co : RAM_SIZE, ulim = env || uo0 >= co + 4u ? RAM_SIZE : co, up = env ? 0 : 4;
    if (!MEM_RAM(r[8]) || !MEM_RAM(r[1]) || ((r[8] | r[1]) & 1u) || (a0 & 31u) || (a0 & 0xFC000000u) != 0xE0000000u ||
        (a0 & 0x01FFFFFFu) >= 0x00800000u) return 0;
    const u32 room = (0x00800000u - (a0 & 0x01FFFFFFu)) >> 5;       /* vertices */
    const s32 per = env ? 39 : 30;
    const int deep = !ta_z_has(g_nj_out.zlo, g_nj_out.zhi) && !NJ_PLANT(50);
    u32 io = io0, nv = 0, ns = 0, n = 0, sp = 0;                    /* n, sp: the last strip's vertices and indices */
    s32 left = *pleft;
    do {
        u32 m = fixed, o = io;
        s32 cost = 10;                                              /* the head's 5, 6 or 8; 5 more; 30 or 39 a vertex */
        if (!fixed) {
            if (o + 2u > ilim) break;
            const s32 h = ram_rds(g_ram_arr + o);
            o += 2;
            m = (u32)h & 0x7FFFu;
            cost = h >= 0 || NJ_PLANT(51) ? 11 : 13;
        }
        if (m < 2 || m > room - nv || o + 2u * m > ilim || uo0 + up * (nv + m) > ulim) break;
        cost += per * (s32)m;
        if (NOFIT(cost > left)) break;
        if (ns && TEST_EXIT()) break;                               /* test builds: hand some strips to the segments */
        if (UNLIKELY(deep) && m > 2) tx_out_depth(pv, g_ram_arr + o, m);
        sp = o;
        n = m;
        nv += m;
        io = o + 2u * m;
        left -= cost;
    } while (++ns != cnt0);
    if (ns == 0) return 0;
    g_nj_out.tris += nv - 2u * ns;
    u32 w[2][8];
    if (!NJ_PLANT(58)) ram_wrw(g, cnt0 - ns + 1u);                  /* the counter as the last strip's reads find it */
    if (!env) {
        s16 uv[2] = {0, 0};
        txf_strip(w[0], g_ram_arr + sp, g_ram_arr + uo0 + 4u * (nv - n), pv, pc, c->fr[11], n - 2u, n, uv);
        c->fpul = (u32)(s32)uv[NJ_PLANT(52) ? 0 : 1];
        c->mem_stores += 2u * ns;
        r[1] += 4u * nv;
    } else {
        for (u32 k = 0; k < 2; k++) {
            const s32 ix = ram_rds(g_ram_arr + sp + 2u * (n - 2u + k));
            w[k][0] = k ? 0xF0000000u : 0xE0000000u;
            memcpy(&w[k][1], pv + 16 * ix, 12);
            env_uv(c, r[1] + 12u * (u32)ix, &w[k][4], &w[k][5]);
            memcpy(&w[k][6], pv + 16 * ix + 12, 4);
            memcpy(&w[k][7], pc + 4 * ix, 4);
        }
        c->mem_stores += nv;
        r[6] = 0x8C038F14u;
    }
    const u32 r14 = a0 + 32u * nv, cnt = cnt0 - ns, h1 = ((r14 - 32u) >> 2) & 8u;
    ram_wrw(g, cnt);
    if (!NJ_PLANT(53)) { memcpy(&g_sq[h1], w[1], 32); memcpy(&g_sq[h1 ^ 8u], w[0], 32); }
    c->fr[0] = w[1][1]; c->fr[1] = w[1][2]; c->fr[2] = w[1][3]; c->fr[3] = w[1][6]; c->fr[4] = w[1][7];
    c->fr[5] = w[1][4]; c->fr[6] = w[1][5];
    r[0] = cnt;
    SET_T(c, cnt == 0);
    r[8] += io - io0;
    r[11] = 0xF0000000u;
    if (!NJ_PLANT(59)) r[12] = 0;
    r[14] = r14;
    *pleft = left;
    return 1;
}
#define TX_OUT(c, pl, gen, env) (UNLIKELY(g_nj_out.on) && tx_out((c), (pl), (gen), (env)))
#else
#define TX_OUT(c, pl, gen, env) 0
#endif

/* Host: the self-check (SA_NJ_CHECK=1, platform/host/njcheck.c) runs sampled runs again in the interpreter. */
#ifndef __3DS__
#define TX_RAM_FUSED(c, pl, gen) njc_txram((c), (pl), (gen), tx_ram_fused)
#else
#define TX_RAM_FUSED(c, pl, gen) tx_ram_fused((c), (pl), (gen))
#endif

#include "core/natives/texstrips.h"     /* tx_once: a whole call in one piece */

static NATIVE_NOINLINE void tx_steps(Sh4 *restrict c);
NJ_STAGE void nj_tex_strips(Sh4 *restrict c) {
    if (LIKELY((g_nj_draw & NJD_ONCE) && c->pc == TX_ENTRY && !(c->fpscr & (FPSCR_PR | FPSCR_SZ))) && LIKELY(tx_once(c))) {
        if (DG_RET_TO_CALLER()) return;         /* called by the mesh loop as a stage (drawglue.h) */
        RECOMP_RET(c);
    }
    RECOMP_MUSTTAIL return tx_steps(c);
}

/* The call in parts: from any of its entries, and whatever tx_once leaves. */
static NATIVE_NOINLINE void tx_steps(Sh4 *restrict c) {
    const s32 left0 = c->slice_left;
    DNX(DN(DN_TX_RUN);)
    /* called as a stage (drawglue.h): return untouched instead of falling back (DG_NO_FALLBACK) */
    if (UNLIKELY(c->fpscr & (FPSCR_PR | FPSCR_SZ))) { if (DG_RET_TO_CALLER()) return; RECOMP_MUSTTAIL return native_fallback(c); }
    u32 *const r = c->r, *const fr = c->fr;
    const u32 gbr = c->gbr, gen = c->code_gen;
    s32 left = left0;
    u32 pc = c->pc;
    int fuse = -1;                                  /* tx_fuse_ok, once it is needed */
    DNX(dn_tx_begin(c);)
    DNX(DN(pc == TX_ENTRY ? DN_TXE_ENTRY : pc == TX_STRIP ? DN_TXE_STRIP : pc == TX_VERT ? DN_TXE_VERT : DN_TXE_OTHER);)

    switch (pc) {
    case TX_STRIP: goto strip;
    case TX_VERT: goto vert;
    case TX_ENV: goto env;
    case TX_ESTRIP: goto estrip;
    case TX_EVERT: goto evert;
    default: break; /* TX_ENTRY */
    }

    /* 0x8C037990 */
    if (NOFIT(left < 14) || TEST_EXIT()) goto out;
    r[8] = 0x00400000u;                             /* mov.l @(8C0379B8),r8 */
    if (r[6] & 0x00400000u) {                       /* tst r8,r6 ; bf: NJD_FLAG_USE_ENV */
        SET_T(c, 0);
        left -= 3;
        goto env;
    }
    SET_T(c, 1);
    c->mem_stores++;
    { u32 a = r[15] - 4; (void)mem_w32(a, r[3]); r[15] = a; }  /* mov.l r3,@-r15 */
    CHK(0x8C037998u, 4);
    r[8] = mem_read32(r[2] + 4u);                   /* meshes */
    r[0] = mem_read32(gbr + 60u);
    r[9] = r[0];                                    /* vertex buffer */
    r[0] = sext16(mem_read16(r[2] + 2u));           /* nbMesh */
    (void)mem_w32(gbr + 68u, r[0]);
    CHK(0x8C0379A2u, 9);
    r[1] = mem_read32(r[2] + 20u);                  /* vertuv */
    r[0] = 0x8C038F10u;
    fr[11] = mem_read32(r[0]);                      /* UV scale */
    r[0] = mem_read32(gbr + 56u);
    r[3] = r[0];                                    /* offset-colour table */
    left -= 14;

strip: /* 0x8C0379AC */
    pc = TX_STRIP;
    DNX(dn_tx_lists(c);)
    /* the sink, once per call: 1 the TA (tx_fused), 2 a RAM list (tx_ram_fused), 0 none */
    if (fuse < 0) {
        fuse = !TXF_ENABLED ? 0 : tx_fuse_ok(c) ? 1 : tx_ram_ok(c) ? 2 : 0;
        DNX(if (fuse != 1) DN(DN_TX_NOFUSE); if (fuse == 2) DN(DN_TXM_CALL);)
    }
    if ((fuse == 1 ? TX_OUT(c, &left, gen, 0) || tx_fused(c, &left, gen) : fuse == 2 && TX_RAM_FUSED(c, &left, gen)) &&
        r[0] == 0) {
        pc = TX_EXIT;
        goto ret;
    }
    /* the segments take this strip (none ran, or the next one did not qualify) */
    if (NOFIT(left < 19) || TEST_EXIT()) goto out;
    r[0] = mem_read32(gbr + 84u);
    if (r[0] != 0) {                                /* tst r0,r0 ; bt ; bra / mov r0,r12 */
        SET_T(c, 0);
        r[12] = r[0];
        left -= 5;
    } else {                                        /* mov.w @r8+,r12 ; cmp/pz r12 ; bt */
        u32 n = sext16(mem_read16(r[8]));
        r[8] += 2;
        if ((s32)n >= 0) { SET_T(c, 1); r[12] = n; left -= 6; }
        else { SET_T(c, 0); r[0] = 0x7FFFu; r[12] = n & 0x7FFFu; left -= 8; }
    }
    r[11] = 0xE0000000u;                            /* 0x8C0379CA */
    DNX(DN(DN_TX_SSTRIP);)
    {
        u32 o = sext16(mem_read16(r[8])) << 2;
        r[8] += 2;
        fr[4] = mem_read32(r[3] + o);
        u32 e = (o << 2) + r[9];
        fr[0] = mem_read32(e);
        fr[1] = mem_read32(e + 4u);
        fr[2] = mem_read32(e + 8u);
        fr[3] = mem_read32(e + 12u);
        r[0] = e + 16;
    }
    r[12] -= 1;
    left -= 11;

vert: /* 0x8C0379E0 */
    pc = tex_verts(c, &left, gen);
    if (pc != TX_LAST) goto out;

    /* 0x8C037A1C */
    if (NOFIT(left < 24) || !sq_range(r[14]) || TEST_EXIT()) goto out;
    {
        u32 u = sext16(mem_read16(r[1]));
        u32 v = sext16(mem_read16(r[1] + 2u));
        r[1] += 4;
        fr[5] = uv_scale(u, fr[11]);
        fr[6] = uv_scale(v, fr[11]);
        r[0] = v;
        c->fpul = v;
    }
    r[11] = 0xF0000000u;
    c->mem_stores++;
    DNX(DN(DN_TX_SVERT); g_dn_site = 0;)
    sq_vertex(r[14], r[11], fr[0], fr[1], fr[2], fr[5], fr[6], fr[3], fr[4]);
    CHK(0x8C037A42u, 19);
    r[14] += 32;
    r[0] = mem_read32(gbr + 68u) - 1;               /* mov.l @(68,gbr),r0 ; dt r0 */
    SET_T(c, r[0] == 0);
    (void)mem_w32(gbr + 68u, r[0]);
    CHK(0x8C037A4Au, 23);
    left -= 24;
    if (r[0] != 0) goto strip;
    pc = TX_EXIT;
    goto ret;

env: /* 0x8C037A5C */
    pc = TX_ENV;
    if (NOFIT(left < 9) || TEST_EXIT()) goto out;
    c->mem_stores++;
    { u32 a = r[15] - 4; (void)mem_w32(a, r[3]); r[15] = a; }  /* mov.l r3,@-r15 */
    CHK(0x8C037A5Eu, 1);
    r[8] = mem_read32(r[2] + 4u);                   /* meshes */
    r[0] = mem_read32(gbr + 60u);
    r[9] = r[0];                                    /* vertex buffer */
    r[0] = sext16(mem_read16(r[2] + 2u));           /* nbMesh */
    (void)mem_w32(gbr + 68u, r[0]);
    CHK(0x8C037A68u, 6);
    r[1] = mem_read32(r[4] + 4u);                   /* model->normals */
    r[0] = mem_read32(gbr + 56u);
    r[3] = r[0];                                    /* offset-colour table */
    left -= 9;

estrip: /* 0x8C037A6E */
    pc = TX_ESTRIP;
    DNX(dn_tx_lists(c);)
    if (fuse < 0) fuse = TXF_ENABLED && tx_env_fuse_ok(c);
    if (fuse == 1 && (TX_OUT(c, &left, gen, 1) || tx_env_fused(c, &left, gen)) && r[0] == 0) { /* whole strips, up to the last one's dt r0 */
        pc = TX_EEXIT;
        goto ret;
    }
    /* the segments take this strip (none ran, or the next one did not qualify) */
    if (NOFIT(left < 36) || TEST_EXIT()) goto out;
    r[0] = mem_read32(gbr + 84u);
    if (r[0] != 0) {
        SET_T(c, 0);
        r[12] = r[0];
        left -= 5;
    } else {
        u32 n = sext16(mem_read16(r[8]));
        r[8] += 2;
        if ((s32)n >= 0) { SET_T(c, 1); r[12] = n; left -= 6; }
        else { SET_T(c, 0); r[0] = 0x7FFFu; r[12] = n & 0x7FFFu; left -= 8; }
    }
    r[11] = 0xE0000000u;                            /* 0x8C037A82 */
    DNX(DN(DN_TX_SESTRIP);)
    {
        u32 o = sext16(mem_read16(r[8])) << 2;
        r[8] += 2;
        fr[4] = mem_read32(r[3] + o);
        u32 n = o + o + o + r[1];
        u32 e = (o << 2) + r[9];
        u32 f5, f6;
        env_uv(c, n, &f5, &f6);
        fr[5] = f5;
        fr[6] = f6;
        r[6] = 0x8C038F14u;
        fr[0] = mem_read32(e);
        fr[1] = mem_read32(e + 4u);
        fr[2] = mem_read32(e + 8u);
        fr[3] = mem_read32(e + 12u);
        r[0] = e + 16;
    }
    r[12] -= 1;
    left -= 28;

evert: /* 0x8C037ABA */
    pc = env_verts(c, &left, gen);
    if (pc != TX_ELAST) goto out;

    /* 0x8C037B08 */
    if (NOFIT(left < 16) || !sq_range(r[14]) || TEST_EXIT()) goto out;
    r[11] = 0xF0000000u;
    c->mem_stores++;
    DNX(DN(DN_TX_SEVERT); g_dn_site = 1;)
    sq_vertex(r[14], r[11], fr[0], fr[1], fr[2], fr[5], fr[6], fr[3], fr[4]);
    CHK(0x8C037B1Eu, 11);
    r[14] += 32;
    r[0] = mem_read32(gbr + 68u) - 1;               /* mov.l @(68,gbr),r0 ; dt r0 */
    SET_T(c, r[0] == 0);
    (void)mem_w32(gbr + 68u, r[0]);
    CHK(0x8C037B26u, 15);
    left -= 16;
    if (r[0] != 0) goto estrip;
    pc = TX_EEXIT;

ret: /* 0x8C037A4C / 0x8C037B28 */
    if (NOFIT(left < 3) || TEST_EXIT()) goto out;
    r[3] = mem_read32(r[15]);                       /* mov.l @r15+,r3 */
    r[15] += 4;
    r[0] = r[14];                                   /* rts / mov r14,r0 */
    pc = c->pr;
    left -= 3;

out:
    DNX(dn_tx_end(c);)
    if (left == left0) {                            /* nothing fitted: no state was touched */
        if (DG_RET_TO_CALLER()) return;             /* a stage: untouched, the dispatcher runs this again (drawglue.h) */
        RECOMP_MUSTTAIL return native_fallback(c);
    }
    c->pc = pc;
    c->slice_left = left;
    NATIVE_INSNS(c, left0 - left);
    DNX(DN_ADD(DN_TX_INSN, left0 - left);)
    if (DG_RET_TO_CALLER()) return;                 /* called by the mesh loop as a stage (drawglue.h) */
    RECOMP_RET(c);
}

/* ---- helpers for the point loops ------------------------------------------ */

/* mov.l Rm,@Rn: nonzero when the block has to leave right after the store (a
 * slow-path store raised an interrupt, a store hit watched code, a test
 * exit). */
static inline int st32(Sh4 *c, u32 a, u32 v, u32 gen) {
    (void)mem_w32(a, v);
    return STOP_NOW(gen);
}

/* [a, a + len) lies in main RAM, inside one 16 MB mirror (len > 0). */
static inline int ram_span(u32 a, u32 len) {
    return MEM_RAM(a) && len <= RAM_SIZE - (a & (RAM_SIZE - 1));
}

/* No byte of [a, a + len) (checked with ram_span) lies in a watched code
 * line. Stores there then take mem_w32's main-RAM path without calling
 * mem_code_write: they cannot raise an interrupt or move c->code_gen, and
 * nothing during a native block sets a line, so a loop whose stores were
 * all checked this way needs no exit after them. */
static inline int no_watch(u32 a, u32 len) { return ram_unwatched(a & (RAM_SIZE - 1), len); }


/* ---- 0x8C037294: transform and project the model's points ---------------
 *
 * In: r4 = NJS_MODEL (+0 points, float[3] each; +8 nbPoint), r13 = near
 * count (the caller clears it in its delay slot), XMTRX = model-view matrix.
 * The screen parameters come from 0x8C8FFE00 (a literal, not gbr): cx, cy,
 * dist, aspect, near threshold. Each point p becomes
 *   (x, y, z, w) = XMTRX * (p, 1) ; if !(z > threshold) r13++
 *   {((x * dist) * iz) + cx, ((y * (aspect * dist)) * iz) + cy, iz}
 * (separate fmul/fadd, each rounded), written through the store queues to
 * the vertex buffer [0x8C88F58C] (also stored to gbr+0x3C; QACR0/1 = its
 * area) and flushed with pref, 16 bytes per point, two points per pass.
 * Word 3 of each entry is stale store-queue data. iz is 1/z for the first
 * point and for odd points, but w/z for the other even points (the loop has
 * no fldi1 between that ftrv and its fdiv; w is 1 for an affine XMTRX). The
 * loop always runs once and then while nbPoint - 2k > 0, so an odd nbPoint
 * gets one extra point written and counted, and it reads one or two points
 * ahead.
 *
 * Segments, in SH-4 instructions:
 *   ENTRY 0x8C037294 -> LOOP         34
 *   LOOP  0x8C0372D8 -> LOOP / EXIT  44 + points with !(z > threshold)
 *   EXIT  0x8C037334 -> pr           2
 * ENTRY and LOOP are table entries. */
#define TR_ENTRY 0x8C037294u
#define TR_LOOP  0x8C0372D8u
#define TR_EXIT  0x8C037334u
#define TR_BYTES 0xBCu         /* 0x8C037294-0x8C03734F: code and literal pool */
#define TR_HASH  0xDE2452A0u

/* LOOP segments while they fit. Returns TR_LOOP (stopped at the loop head)
 * or TR_EXIT (r7 ran out).
 *
 * The fast case only, else it returns at once and generated code or the
 * interpreter runs the pass: point array in main RAM and 4-byte aligned, the
 * store-queue address 32-byte aligned, both QACRs naming the same area, and
 * the flushed 32-byte entries all in main RAM outside watched code (checked
 * for the whole batch up front, so no store or flush of the batch can raise
 * an interrupt or touch code and no pass needs an exit after its pref).
 * A pass reads only the point array before its stores, all into the store
 * queue; its pref then copies the queue to RAM (mem_sq_flush's 8 main-RAM
 * mem_write32), so reads, queue words and flushes stay in program order. */
static NATIVE_NOINLINE u32 tr_loop(Sh4 *restrict c, s32 *restrict pleft) {
    s32 left = *pleft;
    const u32 r2 = c->r[2], r3 = c->r[3], r7 = c->r[7];
    DNX(DN(DN_TR_LCALL);)
    if (NOFIT(left < 46) || TEST_EXIT()) return TR_LOOP;
    /* passes that can run: the slice, and the loop count (r7 -= 2 while > 0) */
    u32 n = (u32)left / 46;
    const u32 rem = (s32)r7 > 0 ? (r7 + 1) >> 1 : 1;
    if (rem < n) n = rem;
    const u32 s0 = r3 + 16;                         /* store-queue address of the first entry */
    const u32 area = ((sh4_qacr(0) >> 2) & 7) << 26;
    const u32 d0 = area | (s0 & 0x03FFFFE0u);       /* where its pref writes it */
    if ((s0 & 31) || (r2 & 3) || area != ((sh4_qacr(1) >> 2) & 7) << 26 || !ram_span(r2, 24 * n) ||
        (s0 & 0xFC000000u) != 0xE0000000u || ((s0 + 32 * n - 1) & 0xFC000000u) != 0xE0000000u ||
        !ram_span(d0, 32 * n) || !no_watch(d0, 32 * n))
        return TR_LOOP;
    DNX(DN(DN_TR_DECL);)
    const f32 cx = u2f(c->fr[4]), cy = u2f(c->fr[5]), dist = u2f(c->fr[6]), adist = u2f(c->fr[7]);
    const f32 thr = u2f(c->fr[14]), one = 1.0f;
    const u32 *const xf = c->xf;
    const f32 m0 = u2f(xf[0]), m1 = u2f(xf[1]), m2 = u2f(xf[2]), m3 = u2f(xf[3]);
    const f32 m4 = u2f(xf[4]), m5 = u2f(xf[5]), m6 = u2f(xf[6]), m7 = u2f(xf[7]);
    const f32 m8 = u2f(xf[8]), m9 = u2f(xf[9]), m10 = u2f(xf[10]), m11 = u2f(xf[11]);
    const f32 m12 = u2f(xf[12]), m13 = u2f(xf[13]), m14 = u2f(xf[14]), m15 = u2f(xf[15]);
    f32 a0 = u2f(c->fr[0]), a1 = u2f(c->fr[1]), a2 = u2f(c->fr[2]), a3 = u2f(c->fr[3]);
    f32 b0, b1, b2, b3;
    const u8 *p = MEM_RAM_PTR(r2);
    u8 *d = MEM_RAM_PTR(d0);
    u32 q = (s0 >> 2) & 8;                          /* the queue of the current pass (alternates) */
    u32 i = 0, near = 0;
    for (;;) {
        /* 0x8C0372D8: point A (fr0-fr3) is transformed, B is read */
        const u32 na = !(a2 > thr);                 /* fcmp/gt fr14,fr2 ; bt ; add #1,r13 */
        f32 x = ram_rdf(p), y = ram_rdf(p + 4), z = ram_rdf(p + 8);
        a0 = FCANON(a0 * dist);                     /* fmul fr6,fr0 */
        a1 = FCANON(a1 * adist);                    /* fmul fr7,fr1 */
        b0 = FCANON(m0 * x + m4 * y + m8 * z + m12 * one);  /* fldi1 fr11 ; ftrv xmtrx,fv8 */
        b1 = FCANON(m1 * x + m5 * y + m9 * z + m13 * one);
        b2 = FCANON(m2 * x + m6 * y + m10 * z + m14 * one);
        b3 = FCANON(one / b2);                      /* fldi1 fr11 ; fdiv fr10,fr11 */
        const u32 nb = !(b2 > thr);
        a0 = FCANON(a0 * a3);                       /* fmul fr3,fr0 */
        a1 = FCANON(a1 * a3);                       /* fmul fr3,fr1 */
        a0 = FCANON(a0 + cx);                       /* fadd fr4,fr0 */
        a1 = FCANON(a1 + cy);                       /* fadd fr5,fr1 */
        b0 = FCANON(b0 * dist);                     /* fmul fr6,fr8 */
        b1 = FCANON(b1 * adist);                    /* fmul fr7,fr9 */
        b1 = FCANON(b1 * b3);                       /* fmul fr11,fr9 */
        b0 = FCANON(b0 * b3);                       /* fmul fr11,fr8 */
        b1 = FCANON(b1 + cy);                       /* fadd fr5,fr9 */
        b0 = FCANON(b0 + cx);                       /* fadd fr4,fr8 */
        /* fmov.s fr3,fr1,fr0,@-r3 (A: words 2, 1, 0) ; fmov.s fr11,fr9,fr8,@-r3
         * (B: words 6, 5, 4) ; words 3 and 7 keep their stale contents */
        u32 *const sq = &g_sq[q];
        memcpy(&sq[2], &a3, 4); memcpy(&sq[1], &a1, 4); memcpy(&sq[0], &a0, 4);
        memcpy(&sq[6], &b3, 4); memcpy(&sq[5], &b1, 4); memcpy(&sq[4], &b0, 4);
        x = ram_rdf(p + 12); y = ram_rdf(p + 16); z = ram_rdf(p + 20);
        p += 24;
        a0 = FCANON(m0 * x + m4 * y + m8 * z + m12 * one);   /* next A: fldi1 fr3 ; ftrv xmtrx,fv0 */
        a1 = FCANON(m1 * x + m5 * y + m9 * z + m13 * one);
        a2 = FCANON(m2 * x + m6 * y + m10 * z + m14 * one);
        a3 = FCANON(m3 * x + m7 * y + m11 * z + m15 * one);
        a3 = FCANON(a3 / a2);                       /* fdiv fr2,fr3 (fr3 = w, not 1) */
        memcpy(__builtin_assume_aligned(d, 32), sq, 32);   /* ocbi @r6 ; pref @r3 */
        d += 32;
        q ^= 8;
        near += na + nb;
        i++;
        if (i == n || TEST_EXIT()) break;           /* cmp/pl r7 ; bt/s ; add #32,r6 */
    }
    /* i passes of 44 instructions plus one per near point */
    DNX(DN_ADD(DN_TR_PASS, i);)
    c->mem_stores += 8 * i;
    left -= 44 * (s32)i + (s32)near;
    const u32 r7n = r7 - 2 * i;
    c->r[2] = r2 + 24 * i; c->r[3] = r3 + 32 * i; c->r[6] += 32 * i; c->r[7] = r7n; c->r[13] += near;
    c->fr[0] = f2u(a0); c->fr[1] = f2u(a1); c->fr[2] = f2u(a2); c->fr[3] = f2u(a3);
    c->fr[8] = f2u(b0); c->fr[9] = f2u(b1); c->fr[10] = f2u(b2); c->fr[11] = f2u(b3);
    SET_T(c, (s32)r7n > 0);
    *pleft = left;
    return (s32)r7n > 0 ? TR_LOOP : TR_EXIT;
}

/* Leave a native block at `pc` after its segments used left0 - left
 * instructions (or interpret one instruction if none fitted). A native that a
 * fused caller called as a stage returns to it (drawglue.h). */
#define NATIVE_OUT(c, pc, left0, left) do { \
    if ((left) == (left0)) { sh4_step1(c); return; }  /* nothing fitted: no state was touched */ \
    (c)->pc = (pc); \
    (c)->slice_left = (left); \
    NATIVE_INSNS(c, (left0) - (left)); \
    if (DG_RET_TO_CALLER()) return; \
    RECOMP_RET(c); \
} while (0)

NJ_STAGE void nj_transform(Sh4 *restrict c) {
    const s32 left0 = c->slice_left;
    DNX(DN(DN_TR_RUN);)
    if (UNLIKELY(c->fpscr & (FPSCR_PR | FPSCR_SZ))) { sh4_step1(c); return; }
    u32 *const r = c->r, *const fr = c->fr;
    const u32 gen = c->code_gen;
    s32 left = left0;
    u32 pc = c->pc;
    if (pc == TR_LOOP) goto loop;

    /* 0x8C037294 */
    if (NOFIT(left < 34) || TEST_EXIT()) goto out;
    r[2] = mem_read32(r[4]);                        /* mov.l @(0,r4),r2: points */
    r[7] = mem_read32(r[4] + 8u);                   /* mov.l @(8,r4),r7: nbPoint */
    fr[4] = mem_read32(0x8C8FFE00u);                /* cx */
    fr[5] = mem_read32(0x8C8FFE04u);                /* cy */
    fr[6] = mem_read32(0x8C8FFE08u);                /* dist */
    fr[7] = mem_read32(0x8C8FFE0Cu);                /* aspect */
    fr[7] = f2u(FCANON(u2f(fr[7]) * u2f(fr[6])));   /* fmul fr6,fr7 */
    fr[14] = mem_read32(0x8C8FFE10u);               /* near threshold */
    r[1] = 0x8C8FFE14u;
    r[3] = mem_read32(0x8C88F58Cu);                 /* vertex buffer */
    r[0] = r[3];
    c->mem_stores++;
    if (st32(c, c->gbr + 60u, r[0], gen)) { pc = 0x8C0372AEu; left -= 13; goto out; }  /* mov.l r0,@(60,gbr) */
    r[6] = r[3];
    r[0] = (r[3] >> 24) & 28;                       /* shlr16 ; shlr8 ; and #28,r0 */
    r[1] = 0xFF000038u;
    if (st32(c, r[1], r[0], gen)) { pc = 0x8C0372BCu; left -= 20; goto out; }          /* QACR0 */
    r[1] = 0xFF00003Cu;
    if (st32(c, r[1], r[0], gen)) { pc = 0x8C0372C0u; left -= 22; goto out; }          /* QACR1 */
    r[1] = 0x03FFFFFFu;
    r[0] = 0xE0000000u;
    r[3] = (r[3] & r[1]) | r[0];
    {
        const f32 x = u2f(mem_read32(r[2])), y = u2f(mem_read32(r[2] + 4u)), z = u2f(mem_read32(r[2] + 8u));
        r[2] += 12;
        r[3] -= 16;
        const f32 v3 = 1.0f;                        /* fldi1 fr3 ; ftrv xmtrx,fv0 (op_ftrv) */
        const u32 *xf = c->xf;
        fr[0] = f2u(FCANON(u2f(xf[0]) * x + u2f(xf[4]) * y + u2f(xf[8]) * z + u2f(xf[12]) * v3));
        fr[1] = f2u(FCANON(u2f(xf[1]) * x + u2f(xf[5]) * y + u2f(xf[9]) * z + u2f(xf[13]) * v3));
        const f32 z2 = FCANON(u2f(xf[2]) * x + u2f(xf[6]) * y + u2f(xf[10]) * z + u2f(xf[14]) * v3);
        fr[2] = f2u(z2);
        fr[3] = f2u(FCANON(1.0f / z2));             /* fldi1 fr3 ; fdiv fr2,fr3 */
    }
    left -= 34;

loop: /* 0x8C0372D8 */
    pc = tr_loop(c, &left);
    if (pc != TR_EXIT) goto out;

    /* 0x8C037334: rts ; nop */
    if (NOFIT(left < 2) || TEST_EXIT()) goto out;
    pc = c->pr;
    left -= 2;

out:
    DNX(DN_ADD(DN_TR_INSN, left0 - left);)
    NATIVE_OUT(c, pc, left0, left);
}

/* ---- 0x8C037350: palette lighting of the model's points ------------------
 *
 * In: r4 = NJS_MODEL (+4 normals, +8 nbPoint), gbr+0x34 material, +0x2C
 * attr, +0x3C vertex buffer, +0x58 LUT (0x8C038F60: 256 x {base, offset}
 * ARGB, then 256 x {-, specular offset} at +0x800). The light vector at
 * 0x8C038F24 goes to object space with fipr against the first three columns
 * of XMTRX (not renormalised); then for each normal n
 *   i = clamp(ftrc(fipr(n, 1 ; L, 0) * 127.5 + 127.5), 0, 255)
 *   vbuf[k].w3 = LUT[i].w0 ; [0x8C03D760 + 4k] = [LUT + 8i + 4 + r11]
 * with r11 = 0x800 if !(attr & IGNORE_SPECULAR) && material->specular != 0,
 * else 0, and 127.5 read live from 0x8C038F18. Two normals per pass while
 * nbPoint - 1 - 2k > 0, then one more if exactly one is left (nbPoint <= 1
 * still lights two).
 *
 * Segments:
 *   ENTRY 0x8C037350 -> LOOP         47 / 50 / 51 (IGNORE_SPECULAR / no
 *                                    specular / specular)
 *   LOOP  0x8C0373D2 -> LOOP / TAIL  46 + clamped indices
 *   TAIL  0x8C037436 -> pr           4 (r7 != 0) / 19 + clamped (r7 == 0)
 * ENTRY, LOOP and TAIL are table entries. */
#define LT_ENTRY 0x8C037350u
#define LT_LOOP  0x8C0373D2u
#define LT_TAIL  0x8C037436u
#define LT_BYTES 0x110u        /* 0x8C037350-0x8C03745F, literal pool included */
#define LT_HASH  0x81482A69u

/* fipr fvN,fvM with FVn = (a0..a3), FVm = (l0..l3): op_fipr's expression */
static inline f32 fipr4(f32 a0, f32 a1, f32 a2, f32 a3, f32 l0, f32 l1, f32 l2, f32 l3) {
    return FCANON(a0 * l0 + a1 * l1 + a2 * l2 + a3 * l3);
}

/* ftrc of a palette position, clamped to 0..255 as the loop does it: lut_index
 * (from the float, the first pass) and lt_cvt + lt_clamp8 (NJD_LTCLAMP) are in
 * ltclamp.h. */
#include "core/natives/ltclamp.h"

#ifndef NJ_PLANT_LT
/* tests/njlt_check.c only: planted fault k (21 the recount of a batch with a NaN skipped, 22 the overlap test left
 * out) */
#define NJ_PLANT_LT(k) 0
#endif

/* NJD_LTCLAMP: the batch with the clamp in integer (docs/design/natives.md, "The lighting clamp in integer"). Called by
 * lt_loop after its own tests held (r10 = 3, r12 = 255, the spans in main RAM and aligned, no output word watched) for
 * n passes, with the boot sample passed and the normals (24 n bytes at r2) overlapping neither output (32 n - 12 bytes
 * at r8, 8 n at r9) and the two outputs not overlapping each other, as RAM offsets. Every guest read and store as
 * lt_loop's, in its order; the index of each position is lt_cvt's integer clamped to 0..255 and a clamping move is
 * counted when it is outside 0..255, which is lut_index's index and move for every non-NaN position. A NaN gives index
 * 0 as lut_index does but no move: acc, the sum of every position, is then not finite (as with an infinity or an
 * overflow), and the moves of the batch are counted again the old way (lt_recount) from the same normals, which no
 * store of the batch can have changed. What the loop leaves in registers (r0, r3, r14: the last table words; fr0-fr2,
 * fr8-fr10: the last normals) is read back from where it stored or read them: the outputs and the normals do not
 * overlap. */
static NATIVE_NOINLINE u32 lt_recount(const Sh4 *restrict c, const u8 *p, u32 i) {
    const f32 l0 = u2f(c->fr[12]), l1 = u2f(c->fr[13]), l2 = u2f(c->fr[14]), l3 = u2f(c->fr[15]);
    const f32 k = u2f(c->fr[7]);
    f32 n0 = u2f(c->fr[8]), n1 = u2f(c->fr[9]), n2 = u2f(c->fr[10]), n3 = u2f(c->fr[11]);
    u32 cl = 0;
    for (u32 j = 0; j < i; j++) {   /* lt_loop's expressions */
        const f32 da = fipr4(n0, n1, n2, n3, l0, l1, l2, l3);
        const f32 b0 = ram_rdf(p), b1 = ram_rdf(p + 4), b2 = ram_rdf(p + 8);
        const f32 fa = FCANON(FCANON(da * k) + k);
        const f32 db = fipr4(b0, b1, b2, 1.0f, l0, l1, l2, l3);
        const f32 fb = FCANON(FCANON(db * k) + k);
        (void)lut_index(fa, &cl);
        (void)lut_index(fb, &cl);
        n0 = ram_rdf(p + 12);
        n1 = ram_rdf(p + 16);
        n2 = ram_rdf(p + 20);
        n3 = 1.0f;
        p += 24;
    }
    return cl;
}

static NATIVE_NOINLINE u32 lt_clamp_loop(Sh4 *restrict c, s32 *restrict pleft, u32 n) {
    s32 left = *pleft;
    const u32 r2 = c->r[2], r7 = c->r[7], r8 = c->r[8], r9 = c->r[9];
    const u32 r5 = c->r[5], r11 = c->r[11];
    const u8 *const lut0 = MEM_RAM_PTR(r5), *const lut1 = MEM_RAM_PTR(r5 + 4u + r11);
    const u8 *const p0 = MEM_RAM_PTR(r2);
    const u8 *p = p0;
    u8 *pv = MEM_RAM_PTR(r8), *pt = MEM_RAM_PTR(r9);
    const f32 l0 = u2f(c->fr[12]), l1 = u2f(c->fr[13]), l2 = u2f(c->fr[14]), l3 = u2f(c->fr[15]);
    const f32 k = u2f(c->fr[7]);
    f32 n0 = u2f(c->fr[8]), n1 = u2f(c->fr[9]), n2 = u2f(c->fr[10]), n3 = u2f(c->fr[11]);
    f32 fb = 0.0f, acc = 0.0f;
    u32 i = 0, cl = 0;
    DNX(DN(DN_LTC_RUN);)
    for (;;) {
        /* 0x8C0373D2: normal A in fr8-fr11, B read into fr0-fr2 */
        const f32 da = fipr4(n0, n1, n2, n3, l0, l1, l2, l3);   /* fipr fv12,fv8 */
        const f32 b0 = ram_rdf(p), b1 = ram_rdf(p + 4), b2 = ram_rdf(p + 8);
        const f32 fa = FCANON(FCANON(da * k) + k);  /* fmul fr7,fr11 ; fadd fr7,fr11 */
        const f32 db = fipr4(b0, b1, b2, 1.0f, l0, l1, l2, l3);  /* fldi1 fr3 ; fipr fv12,fv0 */
        fb = FCANON(FCANON(db * k) + k);
        acc = acc + (fa + fb);
        const s32 xa = lt_cvt(fa), xb = lt_cvt(fb);  /* ftrc ; sts fpul */
        cl += lt_moved(xa);                         /* the clamping moves (the empty asm keeps gcc from merging the */
        __asm__("" : "+r"(cl));                     /* two counts into a select: cmp + addhi each, 4 instructions) */
        cl += lt_moved(xb);
        const u32 ia = lt_clamp8(xa), ib = lt_clamp8(xb);
        const u32 w0a = ram_rdw(lut0 + 8 * ia);     /* shld r10,r0 ; add r5,r0 ; mov.l @r0+,r3 */
        const u32 w1a = ram_rdw(lut1 + 8 * ia);     /* mov.l @(r0,r11),r0 */
        ram_wrw(pv, w0a);                           /* mov.l r3,@r8 */
        ram_wrw(pt, w1a);                           /* mov.l r0,@r9 */
        const u32 w0b = ram_rdw(lut0 + 8 * ib);
        const u32 w1b = ram_rdw(lut1 + 8 * ib);
        n0 = ram_rdf(p + 12);
        ram_wrw(pv + 16, w0b);
        n1 = ram_rdf(p + 16);
        ram_wrw(pt + 4, w1b);
        n2 = ram_rdf(p + 20);
        n3 = 1.0f;                                  /* fldi1 fr11 */
        p += 24;
        pv += 32;
        pt += 8;
        i++;
        if (i == n || TEST_EXIT()) break;           /* add #-2,r7 ; cmp/pl r7 ; bt/s */
    }
    /* a NaN, an infinity or an overflow among the positions: the moves counted the old way */
    if (UNLIKELY(!(acc - acc == 0.0f)) && !NJ_PLANT_LT(21)) {
        DNX(DN(DN_LTC_RECOUNT);)
        cl = lt_recount(c, p0, i);
    }
    /* i passes of 46 instructions plus one per clamped index */
    DNX(DN_ADD(DN_LT_PASS, i); DN_ADD(DN_LTC_PASS, i);)
    c->mem_stores += 4 * i;
    left -= 46 * (s32)i + (s32)cl;
    const u32 r7n = r7 - 2 * i;
    c->r[0] = ram_rdw(pt - 8); c->r[2] = r2 + 24 * i; c->r[3] = ram_rdw(pv - 16); c->r[7] = r7n;
    c->r[8] = r8 + 32 * i; c->r[9] = r9 + 8 * i; c->r[14] = ram_rdw(pt - 4);
    c->fpul = ftrc_val((f64)fb);
    c->fr[0] = ram_rdw(p - 24); c->fr[1] = ram_rdw(p - 20); c->fr[2] = ram_rdw(p - 16); c->fr[3] = f2u(fb);
    c->fr[8] = ram_rdw(p - 12); c->fr[9] = ram_rdw(p - 8); c->fr[10] = ram_rdw(p - 4); c->fr[11] = 0x3F800000u;
    SET_T(c, (s32)r7n > 0);
    *pleft = left;
    return (s32)r7n > 0 ? LT_LOOP : LT_TAIL;
}
/* Host: the self-check (SA_NJ_CHECK=1, platform/host/njcheck.c) runs sampled batches again in the interpreter. */
#ifndef __3DS__
#define LT_CLAMP_LOOP(c, pl, n) njc_ltclamp((c), (pl), (n), lt_clamp_loop)
#else
#define LT_CLAMP_LOOP(c, pl, n) lt_clamp_loop((c), (pl), (n))
#endif

/* LOOP segments while they fit. Returns LT_LOOP (stopped at the loop head)
 * or LT_TAIL (r7 ran out).
 *
 * The fast case only, else it returns at once: r10 = 3 and r12 = 255 (the
 * prologue's shift and clamp), the normals, the LUT halves and the two
 * output arrays in main RAM and 4-byte aligned, and no output word of the
 * batch in watched code (checked up front, so no store can raise an
 * interrupt or touch code and no pass needs an exit after a store). Reads
 * and stores keep program order (an output may alias an input). */
static NATIVE_NOINLINE u32 lt_loop(Sh4 *restrict c, s32 *restrict pleft) {
    s32 left = *pleft;
    const u32 r2 = c->r[2], r7 = c->r[7], r8 = c->r[8], r9 = c->r[9];
    const u32 r5 = c->r[5], r11 = c->r[11];
    /* a pass costs at most 48: 46 + one clamping move per normal */
    DNX(DN(DN_LT_LCALL);)
    if (NOFIT(left < 48) || c->r[10] != 3 || c->r[12] != 255 || TEST_EXIT()) return LT_LOOP;
    u32 n = (u32)left / 48;
    const u32 rem = (s32)r7 > 0 ? (r7 + 1) >> 1 : 1;
    if (rem < n) n = rem;
    /* LUT words [r5 + 8i] and [r5 + 8i + 4 + r11] (i = 0..255); stores to
     * r8 + 32k, r8 + 32k + 16 and r9 + 8k, r9 + 8k + 4 (k < n) */
    if (((r2 | r5 | r8 | r9 | r11) & 3) || !ram_span(r5, 0x800) || !ram_span(r5 + 4u + r11, 0x800) ||
        !ram_span(r2, 24 * n) || !ram_span(r8, 32 * n - 12) || !ram_span(r9, 8 * n) ||
        !no_watch(r8, 32 * n - 12) || !no_watch(r9, 8 * n))
        return LT_LOOP;
    DNX(DN(DN_LT_DECL);
        { const u32 M = RAM_SIZE - 1, a2 = r2 & M, a8 = r8 & M, a9 = r9 & M, a5 = r5 & M, a6 = (r5 + 4u + r11) & M;
          const u32 e2 = a2 + 24 * n, e8 = a8 + 32 * n - 12, e9 = a9 + 8 * n;
          if ((a2 < e8 && a8 < e2) || (a2 < e9 && a9 < e2)) DN(DN_LT_ALIAS_IN);
          if (a8 < e9 && a9 < e8) DN(DN_LT_ALIAS_OUT);
          if ((a5 < e8 && a8 < a5 + 0x800u) || (a5 < e9 && a9 < a5 + 0x800u) || (a6 < e8 && a8 < a6 + 0x800u) ||
              (a6 < e9 && a9 < a6 + 0x800u)) DN(DN_LT_ALIAS_LUT); })
    if (g_nj_draw & NJD_LTCLAMP) {   /* the clamp in integer: the boot sample held, nothing of a batch overlaps */
        /* [a, a + la) and [b, b + lb) overlap (la, lb > 0; all inside one copy of RAM) iff b - a < la or a - b < lb */
#define LT_OVL(a, la, b, lb) ((u32)((b) - (a)) < (la) || (u32)((a) - (b)) < (lb))
        const u32 M = RAM_SIZE - 1, a2 = r2 & M, a8 = r8 & M, a9 = r9 & M;
        const u32 l2 = 24 * n, l8 = 32 * n - 12, l9 = 8 * n;
        if (g_nj_lt_ok > 0 &&
            (NJ_PLANT_LT(22) || !(LT_OVL(a2, l2, a8, l8) || LT_OVL(a2, l2, a9, l9) || LT_OVL(a8, l8, a9, l9))))
            return LT_CLAMP_LOOP(c, pleft, n);
#undef LT_OVL
        DNX(DN(g_nj_lt_ok > 0 ? DN_LTC_NOK_OVL : DN_LTC_NOK_SAMPLE);)
    }
    const u8 *const lut0 = MEM_RAM_PTR(r5), *const lut1 = MEM_RAM_PTR(r5 + 4u + r11);
    const u8 *p = MEM_RAM_PTR(r2);
    u8 *pv = MEM_RAM_PTR(r8), *pt = MEM_RAM_PTR(r9);
    const f32 l0 = u2f(c->fr[12]), l1 = u2f(c->fr[13]), l2 = u2f(c->fr[14]), l3 = u2f(c->fr[15]);
    const f32 k = u2f(c->fr[7]);
    f32 n0 = u2f(c->fr[8]), n1 = u2f(c->fr[9]), n2 = u2f(c->fr[10]), n3 = u2f(c->fr[11]);
    f32 b0, b1, b2, fb;
    u32 w1a, w0b, w1b, i = 0, cl = 0;
    for (;;) {
        /* 0x8C0373D2: normal A in fr8-fr11, B read into fr0-fr2 */
        const f32 da = fipr4(n0, n1, n2, n3, l0, l1, l2, l3);   /* fipr fv12,fv8 */
        b0 = ram_rdf(p); b1 = ram_rdf(p + 4); b2 = ram_rdf(p + 8);
        const f32 fa = FCANON(FCANON(da * k) + k);  /* fmul fr7,fr11 ; fadd fr7,fr11 */
        const f32 db = fipr4(b0, b1, b2, 1.0f, l0, l1, l2, l3);  /* fldi1 fr3 ; fipr fv12,fv0 */
        fb = FCANON(FCANON(db * k) + k);
        DNX(if (!(fa - fa == 0.0f) || !(fb - fb == 0.0f)) DN(DN_LT_NONFIN);
            if (fa != fa) DN(DN_LT_NAN);
            if (fb != fb) DN(DN_LT_NAN);)
        const u32 ia = lut_index(fa, &cl);          /* ftrc fr11,fpul ; sts fpul,r0 ; clamp */
        const u32 ib = lut_index(fb, &cl);          /* ftrc fr3,fpul ; sts fpul,r14 ; clamp */
        const u32 w0a = ram_rdw(lut0 + 8 * ia);     /* shld r10,r0 ; add r5,r0 ; mov.l @r0+,r3 */
        w1a = ram_rdw(lut1 + 8 * ia);               /* mov.l @(r0,r11),r0 */
        ram_wrw(pv, w0a);                           /* mov.l r3,@r8 */
        ram_wrw(pt, w1a);                           /* mov.l r0,@r9 */
        w0b = ram_rdw(lut0 + 8 * ib);
        w1b = ram_rdw(lut1 + 8 * ib);
        n0 = ram_rdf(p + 12);
        ram_wrw(pv + 16, w0b);
        n1 = ram_rdf(p + 16);
        ram_wrw(pt + 4, w1b);
        n2 = ram_rdf(p + 20);
        n3 = 1.0f;                                  /* fldi1 fr11 */
        p += 24;
        pv += 32;
        pt += 8;
        i++;
        if (i == n || TEST_EXIT()) break;           /* add #-2,r7 ; cmp/pl r7 ; bt/s */
    }
    /* i passes of 46 instructions plus one per clamped index */
    DNX(DN_ADD(DN_LT_PASS, i);)
    c->mem_stores += 4 * i;
    left -= 46 * (s32)i + (s32)cl;
    const u32 r7n = r7 - 2 * i;
    c->r[0] = w1a; c->r[2] = r2 + 24 * i; c->r[3] = w0b; c->r[7] = r7n;
    c->r[8] = r8 + 32 * i; c->r[9] = r9 + 8 * i; c->r[14] = w1b;
    c->fpul = ftrc_val((f64)fb);
    c->fr[0] = f2u(b0); c->fr[1] = f2u(b1); c->fr[2] = f2u(b2); c->fr[3] = f2u(fb);
    c->fr[8] = f2u(n0); c->fr[9] = f2u(n1); c->fr[10] = f2u(n2); c->fr[11] = f2u(n3);
    SET_T(c, (s32)r7n > 0);
    *pleft = left;
    return (s32)r7n > 0 ? LT_LOOP : LT_TAIL;
}

NJ_STAGE void nj_light(Sh4 *restrict c) {
    const s32 left0 = c->slice_left;
    DNX(DN(DN_LT_RUN);)
    if (UNLIKELY(c->fpscr & (FPSCR_PR | FPSCR_SZ))) { sh4_step1(c); return; }
    u32 *const r = c->r, *const fr = c->fr;
    const u32 gbr = c->gbr, gen = c->code_gen;
    s32 left = left0;
    u32 pc = c->pc;
    switch (pc) {
    case LT_LOOP: goto loop;
    case LT_TAIL: goto tail;
    default: break; /* LT_ENTRY */
    }

    /* 0x8C037350 */
    if (NOFIT(left < 51) || TEST_EXIT()) goto out;
#if DRAW_SKIP_BUILT
    if (UNLIKELY(g_draw_skip & DRAW_SKIP_LIGHT)) {
        /* The measuring key (ninja_native.h): return at once. The charge and the store count are those of a run
         * whose palette indices need no clamping: the entry (47 IGNORE_SPECULAR, 50 no specular, 51 specular), 46 a
         * pass of two normals while nbPoint - 1 - 2k > 0 (at least one), then 4, or 19 with one more normal; one
         * store at the entry, four a pass, one in that tail. The entry's store into gbr+64 is kept. */
        const u32 attr = mem_read32(gbr + 44u), np = mem_read32(r[4] + 8u);
        const u32 r7 = np - 1u;
        const u32 passes = (s32)r7 > 0 ? (r7 + 1u) >> 1 : 1u;
        const int one_more = (r7 - 2u * passes) == 0;
        /* Only where every word the routine would write lies in the drawing's own memory: the vertex buffer's
         * region (to 0x8C7B0C00) and the offset-colour tables' (to 0x8C03EC00). A model with more points writes
         * past the vertex buffer into file buffers, as on the Dreamcast; it is lit as today. */
        const u32 nlit = 2u * passes + (u32)one_more, vb = mem_read32(gbr + 60u) & 0x1FFFFFFFu;
        if (np - 1u < 0x10000u && vb >= 0x0C7AC400u && vb + 16u * nlit <= 0x0C7B0C00u &&
            0x0C03D760u + 4u * nlit <= 0x0C03EC00u) {
            const s32 n = ((attr & 0x00080000u) ? 47 : mem_read32(mem_read32(gbr + 52u) + 4u) == 0 ? 50 : 51) +
                          46 * (s32)passes + (one_more ? 19 : 4);
            if (FITS(left >= n)) {
                (void)mem_w32(gbr + 64u, 0x8C03D760u);  /* mov.l r0,@(64,gbr) */
                c->mem_stores += 1u + 4u * passes + (u32)one_more;
                pc = c->pr;
                left -= n;
                goto out;
            }
        }
    }
#endif
    r[0] = mem_read32(gbr + 52u);
    r[5] = r[0];                                    /* material */
    r[0] = mem_read32(gbr + 44u);
    r[10] = r[0];                                   /* attr */
    r[2] = mem_read32(r[4] + 4u);                   /* normals */
    r[7] = mem_read32(r[4] + 8u);                   /* nbPoint */
    r[0] = mem_read32(gbr + 60u);
    r[8] = r[0] + 12;                               /* &vbuf[0].w3 */
    r[0] = 0x8C03D760u;
    c->mem_stores++;
    if (st32(c, gbr + 64u, r[0], gen)) { pc = 0x8C037366u; left -= 11; goto out; }   /* mov.l r0,@(64,gbr) */
    r[9] = r[0];                                    /* offset-colour table */
    fr[12] = mem_read32(0x8C038F24u);               /* light vector */
    fr[13] = mem_read32(0x8C038F28u);
    fr[14] = mem_read32(0x8C038F2Cu);
    r[1] = 0x8C038F30u;
    fr[15] = 0;                                     /* fldi0 fr15 */
    {   /* fschg ; fmov xd pairs and fipr fv12 for the columns of XMTRX ; fschg */
        const u32 *xf = c->xf;
        const f32 L0 = u2f(fr[12]), L1 = u2f(fr[13]), L2 = u2f(fr[14]), L3 = 0.0f;
        for (int i = 0; i < 12; i++) fr[i] = xf[i];
        fr[3] = f2u(fipr4(u2f(fr[0]), u2f(fr[1]), u2f(fr[2]), u2f(fr[3]), L0, L1, L2, L3));
        fr[7] = f2u(fipr4(u2f(fr[4]), u2f(fr[5]), u2f(fr[6]), u2f(fr[7]), L0, L1, L2, L3));
        fr[11] = f2u(fipr4(u2f(fr[8]), u2f(fr[9]), u2f(fr[10]), u2f(fr[11]), L0, L1, L2, L3));
    }
    fr[12] = fr[3];
    fr[13] = fr[7];
    fr[14] = fr[11];
    fr[15] = 0;
    fr[7] = mem_read32(0x8C038F18u);                /* 127.5 */
    r[12] = 0xFFu;
    r[0] = 0x00080000u;
    if (r[10] & r[0]) {                             /* tst r10,r0 ; bf: IGNORE_SPECULAR */
        SET_T(c, 0);
        left -= 38;
        goto nospec;
    }
    r[0] = mem_read32(r[5] + 4u);                   /* material->specular */
    if (r[0] == 0) {                                /* tst r0,r0 ; bt */
        SET_T(c, 1);
        left -= 41;
        goto nospec;
    }
    SET_T(c, 0);
    r[0] = mem_read32(gbr + 88u);
    r[5] = r[0];                                    /* LUT */
    r[11] = 0x800u;
    r[10] = 3;
    left -= 46;
    goto first;
nospec: /* 0x8C0373C0 */
    r[0] = mem_read32(gbr + 88u);
    r[5] = r[0];
    r[11] = 0;
    r[10] = 3;
    left -= 4;
first: /* 0x8C0373C8 */
    r[7] -= 1;
    fr[8] = mem_read32(r[2]);
    fr[9] = mem_read32(r[2] + 4u);
    fr[10] = mem_read32(r[2] + 8u);
    r[2] += 12;
    fr[11] = 0x3F800000u;                           /* fldi1 fr11 */
    left -= 5;

loop: /* 0x8C0373D2 */
    pc = lt_loop(c, &left);
    if (pc != LT_TAIL) goto out;

tail: /* 0x8C037436 */
    pc = LT_TAIL;
    if (r[7] != 0) {                                /* tst r7,r7 ; bf -> rts ; nop */
        if (NOFIT(left < 4) || TEST_EXIT()) goto out;
        SET_T(c, 0);
        pc = c->pr;
        left -= 4;
        goto out;
    }
    if (NOFIT(left < 20) || r[10] != 3 || TEST_EXIT()) goto out;
    {
        s32 cl = 0;
        f32 v = fipr4(u2f(fr[8]), u2f(fr[9]), u2f(fr[10]), u2f(fr[11]), u2f(fr[12]), u2f(fr[13]), u2f(fr[14]),
                      u2f(fr[15]));                 /* fipr fv12,fv8 */
        v = FCANON(v * u2f(fr[7]));                 /* fmul fr7,fr11 */
        v = FCANON(v + u2f(fr[7]));                 /* fadd fr7,fr11 */
        fr[11] = f2u(v);
        c->fpul = ftrc_val((f64)v);
        r[0] = c->fpul;
        if ((s32)r[0] < 0) { r[0] = 0; cl = 1; }    /* cmp/pz r0 ; bt ; mov #0,r0 */
        const int t = (s32)r[0] > (s32)r[12];       /* cmp/gt r12,r0 ; bf ; mov r12,r0 */
        if (t) { r[0] = r[12]; cl = 1; }
        SET_T(c, t);
        r[0] = (r[0] << 3) + r[5];                  /* shld r10,r0 ; add r5,r0 */
        r[3] = mem_read32(r[0]);                    /* mov.l @r0+,r3 */
        r[0] += 4;
        r[0] = mem_read32(r[0] + r[11]);            /* mov.l @(r0,r11),r0 */
        c->mem_stores++;
        if (st32(c, r[8], r[3], gen)) { pc = 0x8C03745Au; left -= 16 + cl; goto out; }  /* mov.l r3,@r8 */
        if (st32(c, r[9], r[0], gen)) { pc = 0x8C03745Cu; left -= 17 + cl; goto out; }  /* mov.l r0,@r9 */
        pc = c->pr;                                 /* rts ; nop */
        left -= 19 + cl;
    }

out:
    DNX(DN_ADD(DN_LT_INSN, left0 - left);)
    NATIVE_OUT(c, pc, left0, left);
}

/* ---- 0x8C037CCC: textured near-clip strip walker ----------------------------
 *
 * Runs instead of the strip submit for every meshset of a model with a near
 * point (r13 > 0). In: r2 = NJS_MESHSET, r6 = material attr (USE_ENV goes to
 * 0x8C0382AC), r14 = store-queue pointer, gbr as for the submit. Each strip
 * is walked as triangles (v0, v1, v2) with out codes per vertex (bit k:
 * 1/z <= 0 or NaN, bit k + 4: 1/z > 1, i.e. in front of the z = 1 plane
 * counts as in):
 *  - all in: the triangle continues the open strip (a new strip emits v0
 *    first) by emitting v1 only, so emission lags one vertex;
 *  - some out: an open strip is closed by emitting v1 with the end flag,
 *    then the triangle goes to the clipper (bsr 0x8C037EE0, which returns to
 *    0x8C037E5E) unless all three are out;
 *  - at the end of a strip an open strip is closed with v2.
 * Vertices are TA type 3 as in the submit, {PCW, sx, sy, 1/z, u, v, ARGB,
 * offset ARGB}, u, v = s16 * [0x8C038F10]; r1 walks the UV pairs with
 * rewinds, gbr+0x48/0x4C/0x50 hold the offset colours of v0/v1/v2 and r6
 * counts the vertices of the open strip (0: none open).
 *
 * Segments, in SH-4 instructions:
 *   ENTRY 0x8C037CCC -> STRIP   18 (5 to 0x8C0382AC with USE_ENV)
 *   STRIP 0x8C037CFA -> TRI     5/6/8 head + 32 + out vertices among v0, v1
 *   TRI   0x8C037D5A -> TRI / SEND / clipper: 19 + (v2 out), then
 *           all in:   31 (strip open) or 59 (new strip), then 13 / 11
 *           some out: 33 (strip closed) or 3, then 3/5/7 + 3 to the
 *                     clipper, or 7 + 13 / 11 when all three are out
 *   POST  0x8C037E5E -> TRI / SEND   1 + 13 / 11 (back from the clipper)
 *   SEND  0x8C037E80 -> STRIP / pr   32 (strip closed) or 3, then 6 / 11
 * All five are table entries. */
#define CW_ENTRY 0x8C037CCCu
#define CW_STRIP 0x8C037CFAu
#define CW_TRI   0x8C037D5Au
#define CW_POST  0x8C037E5Eu
#define CW_SEND  0x8C037E80u
#define CW_BYTES 0x214u        /* 0x8C037CCC-0x8C037EDF, literal pools included */
#define CW_HASH  0x48719149u

/* Main-RAM store the caller checked with ram_span and no_watch. */
static inline void ram_st(u32 a, u32 v) { memcpy(MEM_RAM_PTR(a), &v, 4); }

/* One vertex of the walker: vertex-buffer entry e, offset colour at col,
 * u, v at r1:
 *   mov rX,r0 ; fmov.s @r0+,fr0-fr3 ; mov.l @(n,gbr),r0 ; lds r0,fpul ;
 *   fsts fpul,fr4 ; mov.w @r1+,r0 ; lds r0,fpul ; float fpul,fr5 ;
 *   mov.w @r1+,r0 ; fmul fr11,fr5 ; lds r0,fpul ; float fpul,fr6 ;
 *   fmul fr11,fr6 ; add #32,r14 ; fmov.s fr4,fr3,fr6,fr5,fr2,fr1,fr0,@-r14 ;
 *   mov.l rP,@-r14 ; pref @r14
 * r14 stays at the vertex (the caller adds 32 after its stop check); the
 * caller checked sq_range(r14). */
static inline void cw_vertex(Sh4 *restrict c, u32 e, u32 col, u32 pcw) {
    u32 *const r = c->r, *const fr = c->fr;
    fr[0] = mem_read32(e);
    fr[1] = mem_read32(e + 4u);
    fr[2] = mem_read32(e + 8u);
    fr[3] = mem_read32(e + 12u);
    fr[4] = mem_read32(col);
    const u32 u = sext16(mem_read16(r[1])), v = sext16(mem_read16(r[1] + 2u));
    r[1] += 4;
    fr[5] = uv_scale(u, fr[11]);
    fr[6] = uv_scale(v, fr[11]);
    r[0] = v;
    c->fpul = v;
    c->mem_stores++;
    DNX(DN(DN_CW_VTX); g_dn_site = 2;)
    sq_vertex(r[14], pcw, fr[0], fr[1], fr[2], fr[5], fr[6], fr[3], fr[4]);
}

#if DG_BUILD
/* The walk's clipper call (bsr 0x8C037EE0 with pr = CW_POST, pc and *pleft at that point) as stages (drawglue.h): the
 * clipper leaves after each `ldc sr` (at CL_BODY, then CL_RET1 or on through CL_EDGE and CL_EMIT to CL_RET2), so each
 * of its entries is called while it may run. Returns 1 when the walk goes on at CW_POST (*pleft = the slice), 0 when
 * nothing ran (today's exit), -1 when the clipper ran and left elsewhere (the state is published). The walk's entry
 * tests (FPU mode, gbr, the window colours' lines) are made again before it goes on. */
static NATIVE_NOINLINE int cw_dg_clip(Sh4 *restrict c, u32 pc, s32 *pleft, s32 left0, u32 gen, u32 gbr) {
    unsigned k = DG_CL;
    if (TEST_EXIT()) return 0;
    c->pc = pc;                                 /* published first: dg_may tests the slice the clipper would get */
    c->slice_left = *pleft;
    if (!dg_may(c, k)) { DG_ST(k, 1); return 0; }
    NATIVE_INSNS(c, left0 - *pleft);
    DNX(DN_ADD(DN_CW_INSN, left0 - *pleft);)
    for (;;) {
        DG_ST(k, 0);
        dg_call(c, nj_clipper, k);
        switch (c->pc) {
        case 0x8C037E5Eu: goto back;            /* CW_POST */
        case 0x8C037EF2u: k = DG_CL + 1; break; /* CL_BODY */
        case 0x8C038004u: k = DG_CL + 2; break; /* CL_EDGE */
        case 0x8C0381C4u: k = DG_CL + 3; break; /* CL_EMIT */
        case 0x8C037FE0u: k = DG_CL + 4; break; /* CL_RET1 */
        case 0x8C03828Eu: k = DG_CL + 5; break; /* CL_RET2 */
        default: DG_ST(k, 3); return -1;
        }
        if (TEST_EXIT() || !dg_may(c, k)) { DG_ST(k, 1); return -1; }
    }
back:
    if (!dg_back(c, 0x8C037E5Eu, gen) || c->gbr != gbr || (c->fpscr & (FPSCR_PR | FPSCR_SZ)) ||
        !ram_span(gbr + 68u, 16) || !no_watch(gbr + 68u, 16)) {
        DG_ST(k, 3);
        return -1;
    }
    DG_ST(k, 2);
    WH_SET(c, WH_F_NJ_CW);
    *pleft = c->slice_left;
    return 1;
}
#endif

/* ---- the walk's runs of all-in triangles (g_nj_draw NJD_CWRUN; docs/design/natives.md) ----------------------------
 *
 * Today every vertex the walk emits is built in the CPU structure and the store queue and sent to the TA by itself
 * (cw_vertex, then ta_strip_vertex). With the bit on, a run of consecutive all-in triangles, from a triangle head
 * (CW_TRI) to a triangle head or the strip's end (CW_SEND), is done by cw_run: its vertices go into g_txf_w and stay
 * pending, at consecutive store-queue addresses from the first one's (a0). Nothing else is sent to the TA while any
 * is pending, and only a close appends a vertex with the end flag (a run needs r11 = 0xE0000000), so the pending
 * vertices are one strip or the tail of one. Where today's code closes the strip with vertices pending (a triangle
 * with a vertex out, the strip's end) the closing vertex is appended and the strip sent whole with ta_strips
 * (cw_close_pend); before any other triangle today's code runs, at every exit of the native and before the clipper
 * they are sent one by one (cw_send_each). Then the store-queue halves get the last two vertices sent.
 *
 * Why the TA stream and every other piece of state stay the same: each vertex's eight words are cw_vertex's, read at
 * the same program points, and they reach the TA in emission order (nothing else sends between an append and its
 * send; ta_strips is the calls of ta_strip_vertex one by one when it accepts). A vertex parameter raises no interrupt
 * in any state of the parser (only a list end does), and every read between an append and its send is a main-RAM
 * read: the run's own (the spans tested at its start), the head of the one triangle after it and the closing
 * vertex's, so no instruction in between can tell whether the TA has the vertex yet. Every guest store keeps its
 * place and order; every read is made where today's code makes it, except v2's 1/z, read before the store to gbr+80
 * (cw_run_ok: no entry of the vertex window overlaps gbr+68..gbr+87). A run leaves only at a triangle head or the
 * strip's end, in the state today's code has there, with today's fit test (left >= 92) before a triangle's first
 * store; nothing inside it can make STOP_NOW true (its stores are into the unwatched window words).
 * NJ_PLANT(11..15): tests/njcw_check.c's planted faults (compiled out). */

/* Once per native call, and again after a clipper stage came back: the switches, the TA (a vertex sent now would
 * take ta_strip_vertex's inline path), the read windows of any s16 index (the colour table r3, the vertex buffer r5),
 * and the window words gbr+68..gbr+87 outside the vertex window. gbr+68..gbr+83 lie in main RAM, unwatched (the
 * native's entry test). The TA's part is a hint, not a guarantee: with r11 other than 0xE0000000 (a run never starts
 * then, but today's code may send such a parameter earlier in the same call) a list end or a polygon header can
 * change the parser's state after the test. Nothing depends on it: every send of pending vertices goes through
 * ta_strips or ta_strip_vertex, which test the parser's state at that moment and decline to mem_sq_flush, and no
 * vertex parameter raises an interrupt in any state (tests/njcw_check.c's model that changes state, its argument
 * DYN). */
static int cw_run_ok(const Sh4 *c, u32 gbr) {
    const u32 clo = c->r[3] - 0x20000u, elo = c->r[5] - 0x80000u;
    const u32 g = (gbr + 68u) & (RAM_SIZE - 1), eo = elo & (RAM_SIZE - 1);
    const int ok = g_tx_fused && (g_nj_draw & NJD_CWRUN) && TA_DIRECT && qacr_ta(0) && qacr_ta(1) && ta_strip_fast() &&
                   MEM_RAM(clo) && (clo & (RAM_SIZE - 1)) <= RAM_SIZE - 0x40000u &&
                   MEM_RAM(elo) && eo <= RAM_SIZE - 0x100000u &&
                   g <= RAM_SIZE - 20u && (NJ_PLANT(12) || g + 20u <= eo || eo + 0x100000u <= g);
    DNX(DN(ok ? DN_CWR_OK : DN_CWR_NOK);)
    return ok;
}

/* After a send of n pending vertices from a0: the last two (or one) in the store-queue halves their addresses name,
 * as the per-vertex code leaves them; the other half keeps what it held. */
static inline void cw_halves(u32 n, u32 a0) {
    if (NJ_PLANT(14)) return;
    for (u32 k = n > 2 ? n - 2 : 0; k < n; k++) memcpy(&g_sq[((a0 + 32u * k) >> 2) & 8], g_txf_w[k], 32);
}

/* The n pending vertices to the TA one by one, as the per-vertex code sends them (sq_flush): ta_strip_vertex, and
 * where it declines the vertex into its store-queue half and mem_sq_flush (-DTXF_TEST_DECLINE: that way for every
 * vertex). */
static NATIVE_NOINLINE void cw_send_each(u32 n, u32 a0) {
    DNX(DN(DN_CWR_EACH); DN_ADD(DN_CWR_EACHV, n); g_dn_site = 2;)
    for (u32 k = 0; k < n; k++) {
        const u32 a = a0 + 32u * k;
        DNX(dn_sq(a);)
#ifndef TXF_TEST_DECLINE
        if (ta_strip_vertex(g_txf_w[k])) continue;
#endif
        memcpy(&g_sq[(a >> 2) & 8], g_txf_w[k], 32);
        mem_sq_flush(a);
    }
    cw_halves(n, a0);
}

/* Today's cw_vertex(c, e, col, 0xF0000000) at a close (0x8C037E00 with r6 != 0, 0x8C037E80 with r6 != 0) while n
 * vertices are pending (r14 = a0 + 32 n): with room for one more below the polygon FIFO's end, cw_vertex's reads and
 * register effects with the eight words appended instead of written to the store queue, then the strip sent whole
 * (ta_strips; where it declines, one by one); else the pending ones one by one and then today's cw_vertex. */
static NATIVE_NOINLINE void cw_close_pend(Sh4 *restrict c, u32 e, u32 col, u32 *restrict pnp, u32 a0) {
    u32 *const r = c->r, *const fr = c->fr;
    const u32 n = *pnp, a = r[14];
    *pnp = 0;
    if (n < TXF_MAX && !(a & 31u) && (a & 0x01FFFFFFu) + 32u <= 0x00800000u) {
        fr[0] = mem_read32(e);
        fr[1] = mem_read32(e + 4u);
        fr[2] = mem_read32(e + 8u);
        fr[3] = mem_read32(e + 12u);
        fr[4] = mem_read32(col);
        const u32 u = sext16(mem_read16(r[1])), v = sext16(mem_read16(r[1] + 2u));
        r[1] += 4;
        fr[5] = uv_scale(u, fr[11]);
        fr[6] = uv_scale(v, fr[11]);
        r[0] = v;
        c->fpul = v;
        c->mem_stores++;
        DNX(DN(DN_CW_VTX); DN(DN_CWR_WHOLE); DN_ADD(DN_CWR_WHOLEV, n + 1);)
        u32 *const q = g_txf_w[n];
        q[0] = 0xF0000000u; q[1] = fr[0]; q[2] = fr[1]; q[3] = fr[2]; q[4] = fr[5]; q[5] = fr[6]; q[6] = fr[3]; q[7] = fr[4];
        const u32 len[1] = {n + 1};
#ifndef TXF_TEST_DECLINE
        if (ta_strips(g_txf_w, len, 1)) {
            DNX(g_dn_site = 2; for (u32 k = 0; k <= n; k++) dn_sq(a0 + 32u * k);)
            cw_halves(n + 1, a0);
            return;
        }
#else
        (void)len;
#endif
        DNX(DN(DN_CWR_WHOLE_DECL);)
        cw_send_each(n + 1, a0);
        return;
    }
    DNX(DN(DN_CWR_CLOSE_NOROOM);)
    cw_send_each(n, a0);
    cw_vertex(c, e, col, 0xF0000000u);
}

/* A run of all-in triangles from the triangle head CW_TRI, where today's tests passed (left >= 92, the store-queue
 * range, no test exit) and cw_run_ok holds. Returns CW_TRI or CW_SEND after one triangle or more, with the state
 * today's code has there (r0 = 51, r1, r4, r6, r7 = 0, r8, r9, r10, r12, r14, T, fr0-fr6 and fpul the last appended
 * vertex's, fr15 the last triangle's 1/z, c->mem_stores + 1 a vertex) and *pleft charged; *pnp and *pa0 the pending
 * vertices. 0: nothing changed (a test failed, or the first triangle is not all in).
 *
 * At its start: nothing pending in the CPU (irq_dirty, code_gen), r7 = 0 (else the triangle is not all in), r11 =
 * 0xE0000000 (the PCW of an emitted vertex is r11, which the dispatcher can hand over as anything here), r14 32-byte
 * aligned and a vertex budget of at least two below the polygon FIFO's end (0x00800000: past it today's flush goes to
 * the YUV or texture path) and in g_txf_w, r8 and r9 16 bytes each in main RAM, 2 TXF_MAX bytes at r4 and 4 TXF_MAX +
 * 4 at r1 in main RAM (the index and UV reads of any run the budget allows, the triangle after it and a close). Per
 * triangle, before anything of it: today's fit test (left >= 92), room for two more vertices, no test exit; then v2
 * all in (its 1/z > 0 and not > 1: today's compares), else the run ends at that head with nothing of it done. */
static NATIVE_NOINLINE u32 cw_run(Sh4 *restrict c, s32 *restrict pleft, u32 gen, u32 *restrict pnp,
                                  u32 *restrict pa0) {
    u32 *const r = c->r;
    const u32 r14_0 = r[14], x = r14_0 & 0x01FFFFFFu, np0 = *pnp;
    DNX(DN(DN_CWR_TRY);)
    if (c->irq_dirty || c->code_gen != gen || r[7] != 0 || (!NJ_PLANT(13) && r[11] != 0xE0000000u) ||
        (r14_0 & 31u) || x >= 0x00800000u) { DNX(DN(DN_CWR_NO_REG);) return 0; }
    u32 bmax = TXF_MAX - np0;
    if ((0x00800000u - x) >> 5 < bmax) bmax = (0x00800000u - x) >> 5;
    if (bmax < 2) { DNX(DN(DN_CWR_NO_BUDGET);) return 0; }
    if (!ram_span(r[8], 16) || !ram_span(r[9], 16) || !ram_span(r[4], 2 * TXF_MAX) || !ram_span(r[1], 4 * TXF_MAX + 4)) {
        DNX(DN(DN_CWR_NO_SPAN);)
        return 0;
    }
    const u32 r5 = r[5], f11 = c->fr[11];
    u8 *const g = MEM_RAM_PTR(c->gbr + 68u);          /* gbr+68: +4 v0's colour, +8 v1's, +12 v2's */
    const u8 *const pv = MEM_RAM_PTR(r5), *const pcol = MEM_RAM_PTR(r[3]);   /* +16 / +4 per s16 index */
    const u8 *const pi = MEM_RAM_PTR(r[4]), *const pu = MEM_RAM_PTR(r[1]);
    u32 *const w0 = g_txf_w[np0], *const qe = g_txf_w[np0 + bmax - 2];   /* room for two more while q <= qe */
    u32 *q = w0;                                       /* the next vertex's slot */
    const u8 *ip = pi, *up = pu;                       /* the next index, the next UV pair */
    u32 r6 = r[6], r8 = r[8], r9 = r[9], r10 = r[10], r12 = r[12];
    u32 z = 0, npc = CW_TRI;
    s32 left = *pleft;
    s16 uv[2] = {0, 0};                                /* the UV pair last read: its v is the fpul left */
    DNX(unsigned why = 0;)
/* cw_vertex with the eight words appended: entry e (r8, r9 tested, or an entry of the window), colour at cp */
#define CW_APPEND(e, cp) do { \
        const u8 *const pe_ = MEM_RAM_PTR(e); \
        q[0] = 0xE0000000u; \
        memcpy(&q[1], pe_, 12);                       /* sx, sy, 1/z */ \
        memcpy(&q[6], pe_ + 12, 4);                   /* base ARGB */ \
        memcpy(&q[7], (cp), 4);                       /* offset ARGB, from the window word now */ \
        memcpy(uv, up, 4); \
        up += 4; \
        q[4] = uv_scale((u32)(s32)uv[0], f11); \
        q[5] = uv_scale((u32)(s32)uv[1], f11); \
        q += 8; \
    } while (0)
    for (;;) {
        if (ip != pi && ((!NJ_PLANT(15) && NOFIT(left < 92)) || q > qe || TEST_EXIT())) { DNX(why = 1;) break; }
        s16 ix;                                        /* v2: mov.w @r4+,r0 ; shll2 r0 */
        memcpy(&ix, ip, 2);
        u32 zw;                                        /* its 1/z, read before the store to gbr+80 (cw_run_ok) */
        memcpy(&zw, pv + 16 * (s32)ix + 8, 4);
        const f32 zf = u2f(zw);
        if (!(zf > 0.0f) || zf > 1.0f) { DNX(why = 2;) break; }   /* a vertex out: today's code takes the triangle */
        u32 col;                                       /* mov.l @(r0,r3),r0 ; mov.l r0,@(80,gbr) */
        memcpy(&col, pcol + 4 * (s32)ix, 4);
        memcpy(g + 12, &col, 4);
        if (NJ_PLANT(15) && ip != pi && NOFIT(left < 92)) break;
        ip += 2;
        r10 = ((u32)(s32)ix << 4) + r5;
        z = zw;
        s32 cost = 19;
        if (r6 == 0) {                                 /* a new strip starts with v0 */
            DNX(DN(DN_CWS_OPEN); g_dn_cw_opened = 1;)
            CW_APPEND(r8, g + 4);
            r6 = 1;
            cost += 30;
        } else {
            cost += 2;
        }
        CW_APPEND(r9, g + 8);                          /* v1 */
        r6 += 1;
        left -= cost + 29;
        u32 t;                                         /* the window moves on by one vertex */
        memcpy(&t, g + 8, 4);
        memcpy(g + 4, &t, 4);
        memcpy(&t, g + 12, 4);
        memcpy(g + 8, &t, 4);
        r8 = r9;
        r9 = r10;
        if (--r12 != 0) { left -= 13; continue; }      /* dt r12 ; bt ; bra 8C037D5A */
        left -= 11;
        npc = CW_SEND;
        DNX(why = 3;)
        break;
    }
#undef CW_APPEND
    DNX(DN(DN_CWRB0 + why);)
    if (ip == pi) return 0;
    const u32 nt = (u32)(ip - pi) >> 1, nv = (u32)(q - w0) >> 3;
    DNX(DN(DN_CWR_RUN); DN_ADD(DN_CWR_TRI, nt); DN_ADD(DN_CWR_VTX, nv); DN_ADD(DN_CW_TRI, nt); DN_ADD(DN_CW_VTX, nv);)
    const u32 *const l = q - 8;
    u32 *const fr = c->fr;
    fr[0] = l[1]; fr[1] = l[2]; fr[2] = l[3]; fr[3] = l[6]; fr[4] = l[7]; fr[5] = l[4]; fr[6] = l[5];
    fr[15] = z;
    c->fpul = (u32)(s32)uv[1];
    r[0] = 51;                                         /* mov #51,r0 ; and r0,r7 */
    r[1] += 4u * nv;
    r[4] += 2u * nt;
    r[6] = r6;
    r[7] = 0;
    r[8] = r8;
    r[9] = r9;
    r[10] = r10;
    r[12] = r12;
    r[14] = r14_0 + 32u * nv;
    SET_T(c, r12 == 0);
    c->mem_stores += nv;
    if (np0 == 0) *pa0 = r14_0;
    *pnp = np0 + nv;
    *pleft = left;
    return npc;
}
/* Host: the self-check (SA_NJ_CHECK=1, platform/host/njcheck.c) runs sampled runs again in the interpreter. */
#ifndef __3DS__
#define CW_RUN(c, pl, gen, pnp, pa0) njc_cwrun((c), (pl), (gen), (pnp), (pa0), g_txf_w, cw_run)
#else
#define CW_RUN(c, pl, gen, pnp, pa0) cw_run((c), (pl), (gen), (pnp), (pa0))
#endif

/* The clipper's records: 3 inputs, then the outputs, at most 4 (0 or 2
 * crossing edges, and a vertex with z > 1 is never on the near side of a
 * crossing), so they end at 0x8C8FFFD8; the next line can be stage code */
#define CL_REC   0x8C8FFEC0u
#define CL_REC_N (3 * 40 + 4 * 40)
#if DG_BUILD
#define NC_ALL_OUT g_nj_out.on      /* the model lies outside the picture (offscreen.h) */
#define NC_SOME_OUT ((g_offscreen & NJO_CUT) && (g_ta_640 || NJ_PLANT(56)))
#else
#define NC_ALL_OUT 0
#define NC_SOME_OUT 0
#endif
#include "core/natives/nearclip.h" /* the walk and the clipper as plain code (g_nj_clip) */

NJ_STAGE void nj_clip_walk(Sh4 *restrict c) {
    s32 left0 = c->slice_left;
    DNX(DN(DN_CW_RUN); g_dn_cw_opened = 0;)
    if (UNLIKELY(c->fpscr & (FPSCR_PR | FPSCR_SZ))) { sh4_step1(c); return; }
    u32 *const r = c->r, *const fr = c->fr;
    const u32 gbr = c->gbr, gen = c->code_gen;
    s32 left = left0;
    u32 pc = c->pc;
    u32 np = 0, a0 = 0;          /* NJD_CWRUN: vertices appended and not yet sent (g_txf_w), the first one's address */
    int cwok = -1, cwback = 0;   /* cw_run_ok once it is needed (again after a clipper stage); a run just stopped */
    NcK nk;
    int nck = -1;                               /* NJC_CUT, NJC_WALK: nc_ready once it is needed */
    const int cut = g_nj_clip & NJC_CUT, plain = g_nj_clip & NJC_WALK;
    int drop = g_nj_clip & NJC_DROP ? -1 : 0;   /* NJC_DROP: cw_windows_ok once it is needed */
    /* gbr+0x44..0x53 (strip counter, window colours) are stored to on every
     * triangle: checked once, so those stores need no exit */
    if (!ram_span(gbr + 68u, 16) || !no_watch(gbr + 68u, 16)) goto out;
    switch (pc) {
    case CW_STRIP: goto strip;
    case CW_TRI: goto tri;
    case CW_POST: goto post;
    case CW_SEND: goto send;
    default: break; /* CW_ENTRY */
    }

    /* 0x8C037CCC */
    if (NOFIT(left < 18) || TEST_EXIT()) goto out;
    r[8] = 0x00400000u;                             /* mov.l @(8C037CD8),r8 */
    if (r[6] & r[8]) {                              /* tst r8,r6 ; bt ; bra 8C0382AC ; nop */
        SET_T(c, 0);
        pc = 0x8C0382ACu;
        left -= 5;
        goto out;
    }
    SET_T(c, 1);
    c->mem_stores++;
    r[15] -= 4;                                     /* sts.l pr,@-r15 ... mov.l r3,@-r15 */
    if (st32(c, r[15], c->pr, gen)) { pc = 0x8C037CDEu; left -= 4; goto out; }
    r[15] -= 4;
    if (st32(c, r[15], r[13], gen)) { pc = 0x8C037CE0u; left -= 5; goto out; }
    r[15] -= 4;
    if (st32(c, r[15], r[7], gen)) { pc = 0x8C037CE2u; left -= 6; goto out; }
    r[15] -= 4;
    if (st32(c, r[15], r[4], gen)) { pc = 0x8C037CE4u; left -= 7; goto out; }
    r[15] -= 4;
    if (st32(c, r[15], r[3], gen)) { pc = 0x8C037CE6u; left -= 8; goto out; }
    r[4] = mem_read32(r[2] + 4u);                   /* meshes */
    r[0] = mem_read32(gbr + 60u);
    r[5] = r[0];                                    /* vertex buffer */
    r[0] = sext16(mem_read16(r[2] + 2u));           /* nbMesh */
    ram_st(gbr + 68u, r[0]);
    r[1] = mem_read32(r[2] + 20u);                  /* vertuv */
    r[0] = 0x8C038F10u;
    fr[11] = mem_read32(r[0]);                      /* UV scale */
    r[0] = mem_read32(gbr + 56u);
    r[3] = r[0];                                    /* offset-colour table */
    left -= 18;

strip: /* 0x8C037CFA */
    pc = CW_STRIP;
    if (NOFIT(left < 44) || TEST_EXIT()) goto out;
    if (plain) {                                    /* NJC_WALK: every plain strip from here */
        if (nck < 0) nck = nc_ready(c, &nk);
        if (nck) {
            if (UNLIKELY(NC_ALL_OUT) ? nc_walk_out(c, &nk, gen, &left) : nc_walk(c, &nk, gen, &left)) { pc = c->pr; goto out; }
            if (NOFIT(left < 44) || TEST_EXIT()) goto out;
        }
    }
    NC_SEEN(c, left);
    DNX(DN(DN_CW_STRIP);)
    {
        s32 cost;
        r[0] = mem_read32(gbr + 84u);
        if (r[0] != 0) {                            /* tst r0,r0 ; bt ; bra ; mov r0,r12 */
            SET_T(c, 0);
            r[12] = r[0];
            cost = 5;
        } else {                                    /* mov.w @r4+,r12 ; cmp/pz r12 ; bt */
            r[12] = sext16(mem_read16(r[4]));
            r[4] += 2;
            if ((s32)r[12] >= 0) { SET_T(c, 1); cost = 6; }
            else { SET_T(c, 0); r[0] = 0x7FFFu; r[12] &= 0x7FFFu; cost = 8; }
        }
        r[12] -= 2;                                 /* add #-2,r12: triangles */
        r[11] = 0xE0000000u;
        r[6] = 0;
        u32 o = sext16(mem_read16(r[4])) << 2;      /* v0: mov.w @r4+,r0 ; shll2 r0 */
        r[4] += 2;
        r[0] = mem_read32(o + r[3]);                /* mov.l @(r0,r3),r0 ; mov.l r0,@(72,gbr) */
        ram_st(gbr + 72u, r[0]);
        r[8] = (o << 2) + r[5];
        o = sext16(mem_read16(r[4])) << 2;          /* v1 */
        r[4] += 2;
        r[0] = mem_read32(o + r[3]);
        ram_st(gbr + 76u, r[0]);
        r[9] = (o << 2) + r[5];
        fr[9] = mem_read32(r[8] + 8u);              /* mov #8,r0 ; fmov.s @(r0,r8),fr9 */
        fr[12] = mem_read32(r[9] + 8u);
        fr[0] = 0;                                  /* fldi0 fr0 ; fldi1 fr1 */
        fr[1] = 0x3F800000u;
        const f32 z0 = u2f(fr[9]), z1 = u2f(fr[12]);
        u32 oc = 0, n = 0;                          /* fcmp/gt ; bt/bf ; or #k,r0 */
        if (!(z0 > 0.0f)) { oc |= 1; n++; }
        if (z0 > 1.0f) { oc |= 16; n++; }
        if (!(z1 > 0.0f)) { oc |= 2; n++; }
        const int t = z1 > 1.0f;
        if (t) { oc |= 32; n++; }
        SET_T(c, t);
        r[0] = oc;
        r[7] = oc;
        left -= cost + 32 + (s32)n;
    }

tri: /* 0x8C037D5A */
    pc = CW_TRI;
    if (NOFIT(left < 92) || !sq_range(r[14]) || !sq_range(r[14] + 32u) || TEST_EXIT()) goto out;
    if (cwok && !cwback && !r[7]) {                 /* NJD_CWRUN: a run of all-in triangles from here (r7 != 0: v0 or v1 out) */
        if (cwok < 0) cwok = cw_run_ok(c, gbr);
        if (cwok) {
            const u32 k = CW_RUN(c, &left, gen, &np, &a0);
            if (k == CW_SEND) goto send;
            if (k) { cwback = 1; goto tri; }        /* today's tests again; this head is today's code's */
        }
    }
    cwback = 0;
    NC_SEEN(c, left);
    if (drop && !r[6] && (r[7] & 17u) && (r[7] & 34u)) {   /* v0 and v1 out, no strip open: the dropped ones at once */
        if (drop < 0) drop = cw_windows_ok(c, gbr);
        if (drop) {
            const u32 k = cw_drop(c, &left);
            if (k == CW_SEND) goto send;
            if (k && (NOFIT(left < 92) || TEST_EXIT())) goto out;   /* this head's tests again */
        }
    }
    DNX(DN(DN_CW_TRI);)
    {
        u32 o = sext16(mem_read16(r[4])) << 2;      /* v2: mov.w @r4+,r0 ; shll2 r0 */
        r[4] += 2;
        r[0] = mem_read32(o + r[3]);                /* mov.l @(r0,r3),r0 ; mov.l r0,@(80,gbr) */
        ram_st(gbr + 80u, r[0]);
        r[10] = (o << 2) + r[5];
        fr[15] = mem_read32(r[10] + 8u);            /* mov #8,r0 ; fmov.s @(r0,r10),fr15 */
        fr[0] = 0;
        fr[1] = 0x3F800000u;
        const f32 z2 = u2f(fr[15]);
        u32 oc = r[7];
        s32 cost = 19;
        if (!(z2 > 0.0f)) { oc |= 4; cost++; }
        if (z2 > 1.0f) { oc |= 64; cost++; }
        r[0] = oc;
        r[7] = oc;
        /* vertices pending before a triangle that is not their close: sent first */
        if (np && (oc == 0 || (r[6] == 0 && !NJ_PLANT(11)))) { cw_send_each(np, a0); np = 0; }
        if (oc == 0) {                              /* tst r7,r7 ; bf: all three in */
            if (r[6] == 0) {                        /* tst r6,r6 ; bf: a new strip starts with v0 */
                SET_T(c, 1);
                DNX(DN(DN_CWS_OPEN); g_dn_cw_opened = 1;)
                cw_vertex(c, r[8], gbr + 72u, r[11]);
                if (STOP_NOW(gen)) { pc = 0x8C037DBCu; left -= cost + 28; goto out; }
                r[14] += 32;
                r[6] += 1;
                cost += 30;
            } else {
                SET_T(c, 0);
                cost += 2;
            }
            cw_vertex(c, r[9], gbr + 76u, r[11]);   /* v1 */
            if (STOP_NOW(gen)) { pc = 0x8C037DF4u; left -= cost + 26; goto out; }
            r[14] += 32;
            r[6] += 1;                              /* bra 8C037E60 ; add #1,r6 */
            left -= cost + 29;
        } else {                                    /* 0x8C037E00 */
            if (r[6] != 0) {                        /* tst r6,r6 ; bt: close the strip with v1 */
                SET_T(c, 0);
                if (np) cw_close_pend(c, r[9], gbr + 76u, &np, a0);   /* the pending strip and v1 sent whole */
                else cw_vertex(c, r[9], gbr + 76u, 0xF0000000u);
                DNX(dn_cw_close(r[6] + 1, 0);)
                r[1] -= 4;                         /* add #-4,r1 */
                r[6] = 0xF0000000u;                 /* mov.l @(8C037E44),r6 (the PCW) */
                if (STOP_NOW(gen)) { pc = 0x8C037E3Cu; left -= cost + 30; goto out; }
                r[14] += 32;
                r[6] = 0;                           /* bra 8C037E4A ; mov #0,r6 */
                cost += 33;
            } else {
                SET_T(c, 1);
                r[1] += 4;                          /* add #4,r1 */
                cost += 3;
            }
            r[0] = r[7];                            /* mov r7,r0 ; tst #17/#34/#68 ; bt/bf */
            int clip = 1;
            if (!(r[0] & 17)) cost += 3;
            else if (!(r[0] & 34)) cost += 5;
            else { cost += 7; clip = !(r[0] & 68); }
            SET_T(c, clip);
            if (clip) {                             /* mov r1,r11 ; bsr 8C037EE0 ; add #-4,r11 */
                DNX(DN(DN_CW_CLIP);)
                if (np && !NJ_PLANT(11)) { cw_send_each(np, a0); np = 0; }   /* nothing pending at the clipper */
                r[11] = r[1] - 4;
                c->pr = CW_POST;
                pc = 0x8C037EE0u;
                left -= cost + 3;
                if (cut && nck < 0) nck = nc_ready(c, &nk);
                if (cut && nck && nc_clip(c, &nk, gen, &left)) goto post;   /* NJC_CUT: a plain triangle at once */
#if DG_BUILD
                {
                    const int d = cw_dg_clip(c, pc, &left, left0, gen, gbr);
                    if (d > 0) {
                        /* What was tested through r0 to r7 is tested again: with SR.RB clear at the call they are the
                         * other bank's now. nc_ready holds only with the bank set, and then the clipper gives back what
                         * it saw. */
                        left0 = left;
                        cwok = -1;
                        if (drop && !NJ_PLANT(35)) drop = -1;
                        goto post;
                    }
                    if (d < 0) goto dg_gone;
                }
#endif
                goto out;
            }
            left -= cost;                           /* all three out: dropped */
            DNX(DN(DN_CW_DROP);)
        }
    }
    goto shift;

post: /* 0x8C037E5E */
    pc = CW_POST;
    if (NOFIT(left < 14) || TEST_EXIT()) goto out;
    r[11] = 0xE0000000u;                            /* mov.l @(8C037E7C),r11 */
    left -= 1;

shift: /* 0x8C037E60: the window moves on by one vertex */
    r[8] = r[9];
    r[9] = r[10];
    r[0] = ram_rd32(gbr + 76u);
    ram_st(gbr + 72u, r[0]);
    r[0] = ram_rd32(gbr + 80u);
    ram_st(gbr + 76u, r[0]);
    r[7] = (r[7] >> 1) & 51u;                       /* shlr r7 ; mov #51,r0 ; and r0,r7 */
    r[0] = 51;
    r[12] -= 1;                                     /* dt r12 */
    SET_T(c, r[12] == 0);
    if (r[12] != 0) { left -= 13; goto tri; }       /* bt ; bra 8C037D5A ; nop */
    left -= 11;

send: /* 0x8C037E80: end of the strip */
    pc = CW_SEND;
    if (NOFIT(left < 43) || !sq_range(r[14]) || TEST_EXIT()) goto out;
    {
        s32 cost;
        if (r[6] != 0) {                            /* tst r6,r6 ; bt: close the strip with v2 */
            SET_T(c, 0);
            r[11] = 0xF0000000u;                    /* mov.l @(8C037EC0),r11 */
            if (np) cw_close_pend(c, r[10], gbr + 80u, &np, a0);  /* the pending strip and v2 sent whole */
            else cw_vertex(c, r[10], gbr + 80u, r[11]);
            DNX(dn_cw_close(r[6] + 1, 1);)
            if (STOP_NOW(gen)) { pc = 0x8C037EBAu; left -= 29; goto out; }
            r[14] += 32;
            cost = 32;
        } else {
            if (np) { cw_send_each(np, a0); np = 0; }
            SET_T(c, 1);
            r[1] += 8;                              /* add #8,r1 */
            cost = 3;
        }
        r[0] = ram_rd32(gbr + 68u) - 1;             /* mov.l @(68,gbr),r0 ; dt r0 ; mov.l r0,@(68,gbr) */
        SET_T(c, r[0] == 0);
        ram_st(gbr + 68u, r[0]);
        if (r[0] != 0) { left -= cost + 6; goto strip; }  /* bt ; bra 8C037CFA ; nop */
        r[3] = mem_read32(r[15]);                   /* mov.l @r15+,r3 ... lds.l @r15+,pr */
        r[4] = mem_read32(r[15] + 4u);
        r[7] = mem_read32(r[15] + 8u);
        r[13] = mem_read32(r[15] + 12u);
        c->pr = mem_read32(r[15] + 16u);
        r[15] += 20;
        r[0] = r[14];                               /* rts ; mov r14,r0 */
        pc = c->pr;
        left -= cost + 11;
    }

out:
    if (np) cw_send_each(np, a0);                   /* every exit: nothing stays pending */
    DNX(DN_ADD(DN_CW_INSN, left0 - left);)
    NATIVE_OUT(c, pc, left0, left);
#if DG_BUILD
dg_gone: /* the clipper ran as a stage and left elsewhere: its state is published */
    if (DG_RET_TO_CALLER()) return;
    RECOMP_RET(c);
#endif
}

/* ---- 0x8C037EE0: textured triangle clipper against z = 1 ------------------
 *
 * Called by the walker with r8/r9/r10 = vertex-buffer entries of v0/v1/v2,
 * gbr+0x48/0x4C/0x50 their offset colours, r11 = their UV pairs, r14 = store
 * queue pointer, fr11 = UV scale. It switches to register bank 0 for scratch
 * (ldc sr with RB = 0, and RB = 1 again at the end) and builds a record per
 * vertex at 0x8C8FFEC0 + 40k: {z, y, x, 1/z, sy, sx, ARGB, offset, u, v},
 * with z = 1/(1/z), x = (sx - cx) * z * (1 / (dist * aspect x)) and y alike
 * (screen parameters at 0x8C8FFE00..0x8C8FFE18). If no vertex has z > 1 it
 * returns. Else Sutherland-Hodgman over the three edges: a crossing edge
 * (exactly one of 1 > z_prev, 1 > z_cur) adds the point at
 * t = (1 - zp) / (zc - zp): y, x, u, v lerped as floats, sx, sy projected
 * with 1/z = 1, the colours lerped per byte in 8.8 fixed point (t16 =
 * ftrc(t * [0x8C038F20]), dmuls.l, swap.w, exts.w); a vertex with z > 1 is
 * copied. Output records at 0x8C8FFF38 + 40k (+12..+39 used); r6 counts
 * them. The emitted strip is outputs 0, 1, 3 (unless exactly 3), 2, the
 * last with the end flag; stale records are emitted as they are.
 *
 * Segments, in SH-4 instructions:
 *   ENTRY 0x8C037EE0 -> BODY   9, ending with ldc sr (always leaves; the
 *                              exit chains on unless the ldc unmasked)
 *   BODY  0x8C037EF2 -> RET1 / EDGE   103 records + 3/5/7 tests, then
 *                              9 + ldc to RET1 (none in front) or 8 to EDGE
 *   EDGE  0x8C038004 -> EDGE / EMIT   12 or 184 (crossing), + 4 or 24
 *                              (copy), + 5 / 3
 *   EMIT  0x8C0381C4 -> RET2   80 or 101 (four outputs), ending with ldc sr
 *   RET1  0x8C037FE0, RET2 0x8C03828E -> pr   3
 * All six are table entries. */
#define CL_ENTRY 0x8C037EE0u
#define CL_BODY  0x8C037EF2u
#define CL_RET1  0x8C037FE0u
#define CL_EDGE  0x8C038004u
#define CL_EMIT  0x8C0381C4u
#define CL_RET2  0x8C03828Eu
#define CL_BYTES 0x3CCu        /* 0x8C037EE0-0x8C0382AB, literal pools included */
#define CL_HASH  0x5C7F6A2Du

#define FRF(n) u2f(fr[n])
#define FRS(n, v) (fr[n] = f2u(v))

/* Input record of one vertex (F08..F44 for v0): e = its vertex-buffer entry,
 * col = its offset colour, z into fr[zr]; r1 ends at the record start. */
static inline void cl_record(Sh4 *restrict c, u32 e, u32 col, int zr) {
    u32 *const r = c->r, *const fr = c->fr;
    r[0] = sext16(mem_read16(r[11]));               /* mov.w @r11+,r0 ; lds r0,fpul ; float fpul,fr3 */
    r[11] += 2;
    FRS(3, (f32)(s32)r[0]);
    r[0] = sext16(mem_read16(r[11]));               /* the same into fr4 */
    r[11] += 2;
    c->fpul = r[0];
    FRS(4, (f32)(s32)r[0]);
    ram_st(r[1], fr[4]);                            /* fmov.s fr4,@r1 ; fmov.s fr3,@-r1 (v, u) */
    r[1] -= 4; ram_st(r[1], fr[3]);
    r[0] = ram_rd32(col);                           /* mov.l @(n,gbr),r0 ; mov.l r0,@-r1 */
    r[1] -= 4; ram_st(r[1], r[0]);
    fr[3] = mem_read32(e);                          /* fmov.s @rX+,fr3-fr5 ; mov.l @rX+,r0 */
    fr[4] = mem_read32(e + 4u);
    fr[5] = mem_read32(e + 8u);
    r[0] = mem_read32(e + 12u);
    r[1] -= 4; ram_st(r[1], r[0]);                  /* ARGB, sx, sy, 1/z */
    r[1] -= 4; ram_st(r[1], fr[3]);
    r[1] -= 4; ram_st(r[1], fr[4]);
    r[1] -= 4; ram_st(r[1], fr[5]);
    const f32 z = FCANON(1.0f / FRF(5));            /* fldi1 frZ ; fdiv fr5,frZ */
    FRS(zr, z);
    FRS(3, FCANON(FCANON(FCANON(FRF(3) - FRF(12)) * z) * FRF(9)));     /* fsub fr12 ; fmul frZ ; fmul fr9 */
    r[1] -= 4; ram_st(r[1], fr[3]);
    FRS(4, FCANON(FCANON(FCANON(FRF(4) - FRF(13)) * z) * FRF(10)));
    r[1] -= 4; ram_st(r[1], fr[4]);
    r[1] -= 4; ram_st(r[1], fr[zr]);
}

/* The 8.8 fixed-point lerp of the four bytes of r4 (prev) toward r5 (cur)
 * by t16 = r14, r0 = 0xFF; result in r11:
 *   mov r4,rA ; and r0,rA ; mov r5,r13 ; and r0,r13 ; sub rA,r13 ;
 *   dmuls.l r14,r13 ; sts macl,r13 ; swap.w r13,r13 ; exts.w r13,r13 ;
 *   add r13,rA  (rA = r11 for byte 0; r12 for bytes 1-3, after
 *   shlr8 r4 ; shlr8 r5, and then shifted up and or-ed into r11) */
static inline void cl_lerp(Sh4 *restrict c) {
    u32 *const r = c->r;
    for (int k = 0; k < 4; k++) {
        if (k) { r[4] >>= 8; r[5] >>= 8; }
        u32 a = r[4] & r[0];
        r[13] = (r[5] & r[0]) - a;
        const s64 p = (s64)(s32)r[13] * (s64)(s32)r[14];
        c->mach = (u32)((u64)p >> 32);
        c->macl = (u32)p;
        r[13] = (u32)(s32)(s16)(c->macl >> 16);
        a += r[13];
        if (!k) r[11] = a;
        else { r[12] = a << (8 * k); r[11] |= r[12]; }
    }
}

/* A crossing edge (0x8C038028-0x8C038182): r2 = previous record, r1 =
 * current one, fr0 = 1, fr1 = zp, fr2 = zc. */
static void cl_cross(Sh4 *restrict c) {
    u32 *const r = c->r, *const fr = c->fr;
    f32 f0 = FRF(0), f1 = FRF(1), f2 = FRF(2);
    DNX(DN(DN_CL_CROSS);)
    f0 = FCANON(f0 - f1);                           /* fsub fr1,fr0 */
    r[1] += 4;
    f2 = FCANON(f2 - f1);                           /* fsub fr1,fr2 */
    r[2] += 4;
    f0 = FCANON(f0 / f2);                           /* fdiv fr2,fr0: t */
    f1 = u2f(ram_rd32(r[2])); r[2] += 4;            /* y */
    f2 = u2f(ram_rd32(r[1])); r[1] += 4;
    f32 f5 = FCANON(FCANON(FCANON(f2 - f1) * f0) + f1);
    f1 = u2f(ram_rd32(r[2])); r[2] += 4;            /* x */
    f2 = u2f(ram_rd32(r[1])); r[1] += 4;
    f32 f4 = FCANON(FCANON(FCANON(f2 - f1) * f0) + f1);
    f4 = FCANON(f4 * FRF(14));                      /* fmul fr14,fr4 ; fadd fr12,fr4 */
    f4 = FCANON(f4 + FRF(12));
    r[1] += 12;
    f5 = FCANON(f5 * FRF(15));                      /* fmul fr15,fr5 ; fadd fr13,fr5 */
    r[2] += 12;
    f5 = FCANON(f5 + FRF(13));
    const u32 save14 = r[14];                       /* lds r14,fpul ; fsts fpul,fr8 */
    r[0] = 0x8C038F20u;
    const f32 f9 = FCANON(u2f(mem_read32(r[0])) * f0);   /* fmov.s @r0,fr9 ; fmul fr0,fr9 */
    c->fpul = ftrc_val((f64)f9);                    /* ftrc fr9,fpul ; sts fpul,r14 */
    r[14] = c->fpul;
    r[0] = 0xFFu;                                   /* mov #-1,r0 ; extu.b r0,r0 */
    r[4] = ram_rd32(r[2]); r[2] += 4;               /* ARGB */
    r[5] = ram_rd32(r[1]); r[1] += 4;
    cl_lerp(c);
    c->fpul = r[11];                                /* lds r11,fpul ; fsts fpul,fr9 */
    fr[9] = r[11];
    r[4] = ram_rd32(r[2]); r[2] += 4;               /* offset ARGB */
    r[5] = ram_rd32(r[1]); r[1] += 4;
    cl_lerp(c);
    fr[10] = r[11];                                 /* lds r11,fpul ; fsts fpul,fr10 */
    c->fpul = save14;                               /* flds fr8,fpul ; sts fpul,r14 */
    r[14] = save14;
    f1 = u2f(ram_rd32(r[2])); r[2] += 4;            /* u */
    f2 = u2f(ram_rd32(r[1])); r[1] += 4;
    const f32 f7 = FCANON(FCANON(FCANON(f2 - f1) * f0) + f1);
    f1 = u2f(ram_rd32(r[2])); r[2] += 4;            /* v */
    f2 = u2f(ram_rd32(r[1])); r[1] += 4;
    const f32 f8 = FCANON(FCANON(FCANON(f2 - f1) * f0) + f1);
    r[1] -= 40;
    r[2] -= 40;
    const u32 o = r[3];                             /* mov r3,r0 ; add #36,r0 ; fmov.s fr8,fr7,fr10,fr9,fr4,fr5,fr6,@-r0 */
    ram_st(o + 36u, f2u(f8));
    ram_st(o + 32u, f2u(f7));
    ram_st(o + 28u, fr[10]);
    ram_st(o + 24u, fr[9]);
    ram_st(o + 20u, f2u(f4));
    ram_st(o + 16u, f2u(f5));
    ram_st(o + 12u, 0x3F800000u);                   /* fldi1 fr6: 1/z = 1 */
    r[0] = o + 12;
    r[3] += 40;
    r[6] += 1;
    FRS(0, f0); FRS(1, f1); FRS(2, f2); FRS(4, f4); FRS(5, f5);
    fr[6] = 0x3F800000u; FRS(7, f7); FRS(8, f8);
}

/* One output vertex: record at a (+12..+39) to the store queue with PCW r2:
 * mov.l #a,r1 ; fmov.s @r1+,fr2,fr1,fr0,fr3,fr4,fr5,fr6 ; fmul fr11,fr5 ;
 * fmul fr11,fr6 ; add #32,r14 ; fmov.s fr4,fr3,fr6,fr5,fr2,fr1,fr0,@-r14 ;
 * mov.l r2,@-r14 ; pref @r14 */
static inline void cl_out(Sh4 *restrict c, u32 a) {
    u32 *const r = c->r, *const fr = c->fr;
    fr[2] = mem_read32(a);
    fr[1] = mem_read32(a + 4u);
    fr[0] = mem_read32(a + 8u);
    fr[3] = mem_read32(a + 12u);
    fr[4] = mem_read32(a + 16u);
    fr[5] = mem_read32(a + 20u);
    fr[6] = mem_read32(a + 24u);
    r[1] = a + 28;
    DNX(DN(DN_CL_OUT); g_dn_site = 3;)
    FRS(5, FCANON(FRF(5) * FRF(11)));
    FRS(6, FCANON(FRF(6) * FRF(11)));
    c->mem_stores++;
    sq_vertex(r[14], r[2], fr[0], fr[1], fr[2], fr[5], fr[6], fr[3], fr[4]);
}

/* mov #32,r1 ; mov #24,r0 ; shld r0,r1 ; not r1,r1 ; stc sr,r0 ; and r1,r0 ;
 * not r1,r1 ; or r1,r0 ; ldc r0,sr: back to bank 1. */
static inline void cl_bank1(Sh4 *restrict c) {
    c->r[1] = 0x20000000u;
    c->r[0] = (c->sr & ~0x20000000u) | 0x20000000u;
    sh4_set_sr(c, c->r[0]);
}

NJ_STAGE void nj_clipper(Sh4 *restrict c) {
    const s32 left0 = c->slice_left;
    DNX(DN(DN_CL_RUN);)
    if (UNLIKELY(c->fpscr & (FPSCR_PR | FPSCR_SZ))) { sh4_step1(c); return; }
    u32 *const r = c->r, *const fr = c->fr;
    const u32 gbr = c->gbr, gen = c->code_gen;
    s32 left = left0;
    u32 pc = c->pc;
    /* the records are stored to all the time: checked once, so those stores
     * need no exit */
    if (!ram_span(CL_REC, CL_REC_N) || !no_watch(CL_REC, CL_REC_N)) goto out;
    switch (pc) {
    case CL_BODY: goto body;
    case CL_EDGE: goto edge;
    case CL_EMIT: goto emit;
    case CL_RET1: case CL_RET2: goto ret;
    default: break; /* CL_ENTRY */
    }

    /* 0x8C037EE0 */
    if (NOFIT(left < 9) || TEST_EXIT()) goto out;
    c->mem_stores++;
    r[15] -= 4;
    if (st32(c, r[15], r[12], gen)) { pc = 0x8C037EE2u; left -= 1; goto out; }   /* mov.l r12,@-r15 */
    r[12] = r[1];                                   /* mov r1,r12 */
    r[1] = ~0x20000000u;                            /* mov #32,r1 ; mov #24,r0 ; shld r0,r1 ; not r1,r1 */
    r[0] = c->sr & r[1];                            /* stc sr,r0 ; and r1,r0 */
    sh4_set_sr(c, r[0]);                            /* ldc r0,sr: RB = 0, r0-r7 are now bank 0 */
    pc = CL_BODY;
    left -= 9;
    goto out;                                       /* leave after the ldc (c->irq_dirty only if it unmasked) */

body: /* 0x8C037EF2 */
    pc = CL_BODY;
    if (NOFIT(left < 119) || TEST_EXIT()) goto out;
    DNX(DN(DN_CL_BODY);)
    {
        r[0] = 0x8C8FFE14u;
        fr[14] = mem_read32(r[0]);                  /* fldi1 fr9, fr10 ; fmov.s @r0+,fr14 ; fdiv fr14,fr9 ... */
        r[0] += 4;
        FRS(9, FCANON(1.0f / FRF(14)));
        fr[15] = mem_read32(r[0]);
        r[0] += 4;
        FRS(10, FCANON(1.0f / FRF(15)));
        r[0] = 0x8C8FFE00u;
        fr[12] = mem_read32(r[0]);                  /* cx, cy */
        fr[13] = mem_read32(r[0] + 4u);
        r[0] += 8;
        r[1] = CL_REC + 36;
        cl_record(c, r[8], gbr + 72u, 6);
        r[1] += 76;
        cl_record(c, r[9], gbr + 76u, 7);
        r[1] += 76;
        cl_record(c, r[10], gbr + 80u, 8);
        fr[0] = 0x3F800000u;                        /* fldi1 fr0 ; fcmp/gt fr0,frZ ; bt (per vertex) */
        s32 cost;
        if (FRF(6) > 1.0f) cost = 103 + 3;
        else if (FRF(7) > 1.0f) cost = 103 + 5;
        else if (FRF(8) > 1.0f) cost = 103 + 7;
        else {                                      /* nothing in front of z = 1 */
            DNX(DN(DN_CL_NONE);)
            SET_T(c, 0);
            cl_bank1(c);
            pc = CL_RET1;
            left -= 103 + 7 + 9;
            goto out;                               /* leave after the ldc */
        }
        SET_T(c, 1);
        c->mem_stores++;
        r[15] -= 4;                                 /* mov.l r11,r12,r13,@-r15 */
        if (st32(c, r[15], r[11], gen)) { pc = 0x8C037FF6u; left -= cost + 1; goto out; }
        r[15] -= 4;
        if (st32(c, r[15], r[12], gen)) { pc = 0x8C037FF8u; left -= cost + 2; goto out; }
        r[15] -= 4;
        if (st32(c, r[15], r[13], gen)) { pc = 0x8C037FFAu; left -= cost + 3; goto out; }
        r[7] = 3;                                   /* edges */
        r[6] = 0;                                   /* outputs */
        r[1] = CL_REC;                              /* current record */
        r[2] = CL_REC + 80;                         /* previous record */
        r[3] = CL_REC + 120;                        /* next output */
        left -= cost + 8;
    }

edge: /* 0x8C038004 */
    pc = CL_EDGE;
    if (NOFIT(left < 213) || TEST_EXIT()) goto out;
    DNX(DN(DN_CL_EDGE);)
    {
        s32 cost;
        fr[0] = 0x3F800000u;                        /* fldi1 fr0 */
        fr[1] = ram_rd32(r[2]);                     /* fmov.s @r2,fr1 ; fcmp/gt fr1,fr0 ; movt r0 */
        r[0] = 1.0f > FRF(1);
        fr[2] = ram_rd32(r[1]);                     /* fmov.s @r1,fr2 ; fcmp/gt fr2,fr0 ; movt r4 */
        r[4] = 1.0f > FRF(2);
        r[0] ^= r[4];                               /* xor r4,r0 ; tst r0,r0 ; bf */
        if (r[0] == 0) {                            /* bra 8C038184 ; nop */
            SET_T(c, 1);
            cost = 12;
        } else {
            SET_T(c, 0);
            cl_cross(c);
            cost = 184;
        }
        /* 0x8C038184 */
        fr[0] = 0x3F800000u;                        /* fldi1 fr0 ; fmov.s @r1,fr2 ; fcmp/gt fr0,fr2 ; bf */
        fr[2] = ram_rd32(r[1]);
        if (FRF(2) > 1.0f) {                        /* in front: copy +12..+39 to the next output */
            const u32 a = r[1] + 12;
            fr[6] = ram_rd32(a); fr[5] = ram_rd32(a + 4u); fr[4] = ram_rd32(a + 8u);
            fr[9] = ram_rd32(a + 12u); fr[10] = ram_rd32(a + 16u);
            fr[7] = ram_rd32(a + 20u); fr[8] = ram_rd32(a + 24u);
            const u32 o = r[3];
            ram_st(o + 36u, fr[8]); ram_st(o + 32u, fr[7]); ram_st(o + 28u, fr[10]);
            ram_st(o + 24u, fr[9]); ram_st(o + 20u, fr[4]); ram_st(o + 16u, fr[5]);
            ram_st(o + 12u, fr[6]);
            r[0] = o + 12;
            r[3] += 40;
            r[6] += 1;
            cost += 24;
        } else {
            cost += 4;
        }
        r[2] = r[1];                                /* mov r1,r2 ; dt r7 ; bt */
        r[7] -= 1;
        SET_T(c, r[7] == 0);
        if (r[7] != 0) {                            /* bra 8C038004 ; add #40,r1 */
            r[1] += 40;
            left -= cost + 5;
            goto edge;
        }
        left -= cost + 3;
    }

emit: /* 0x8C0381C4 */
    pc = CL_EMIT;
    if (NOFIT(left < 101) || !sq_range(r[14]) || !sq_range(r[14] + 96u) || TEST_EXIT()) goto out;
    {
        r[2] = 0xE0000000u;
        cl_out(c, CL_REC + 120 + 12);               /* output 0 */
        if (STOP_NOW(gen)) { pc = 0x8C0381EEu; left -= 21; goto out; }
        r[14] += 32;
        cl_out(c, CL_REC + 160 + 12);               /* output 1 */
        if (STOP_NOW(gen)) { pc = 0x8C038218u; left -= 42; goto out; }
        r[14] += 32;
        s32 cost = 46;
        r[0] = r[6];                                /* mov r6,r0 ; cmp/eq #3,r0 ; bt */
        SET_T(c, r[0] == 3);
        if (r[0] != 3) {
            cl_out(c, CL_REC + 240 + 12);           /* output 3 */
            if (STOP_NOW(gen)) { pc = 0x8C038248u; left -= cost + 20; goto out; }
            r[14] += 32;
            cost += 21;
        }
        r[2] = 0xF0000000u;
        cost += 1;
        cl_out(c, CL_REC + 200 + 12);               /* output 2, end of strip */
        if (STOP_NOW(gen)) { pc = 0x8C038274u; left -= cost + 20; goto out; }
        r[14] += 32;
        r[13] = mem_read32(r[15]);                  /* mov.l @r15+,r13 ; r12 ; r11 */
        r[12] = mem_read32(r[15] + 4u);
        r[11] = mem_read32(r[15] + 8u);
        r[15] += 12;
        cl_bank1(c);
        pc = CL_RET2;
        left -= cost + 21 + 12;
        goto out;                                   /* leave after the ldc */
    }

ret: /* 0x8C037FE0 / 0x8C03828E: mov r12,r1 ; rts ; mov.l @r15+,r12 */
    if (NOFIT(left < 3) || TEST_EXIT()) goto out;
    r[1] = r[12];
    r[12] = mem_read32(r[15]);
    r[15] += 4;
    pc = c->pr;
    left -= 3;

out:
    DNX(DN_ADD(DN_CL_INSN, left0 - left);)
    NATIVE_OUT(c, pc, left0, left);
}

#undef FRF
#undef FRS

/* ---- table ---------------------------------------------------------------- */

typedef struct NativeBlock {
    u32 pc;         /* entry PC */
    u32 lo;         /* first code byte the block depends on */
    u32 bytes;
    u32 hash;       /* FNV-1a of those bytes */
    RecompFn fn;
} NativeBlock;

static const NativeBlock k_native[] = {
    {TX_ENTRY,  TX_ENTRY, TX_BYTES, TX_HASH, nj_tex_strips},
    {TX_STRIP,  TX_ENTRY, TX_BYTES, TX_HASH, nj_tex_strips},
    {TX_VERT,   TX_ENTRY, TX_BYTES, TX_HASH, nj_tex_strips},
    {TX_ENV,    TX_ENTRY, TX_BYTES, TX_HASH, nj_tex_strips},
    {TX_ESTRIP, TX_ENTRY, TX_BYTES, TX_HASH, nj_tex_strips},
    {TX_EVERT,  TX_ENTRY, TX_BYTES, TX_HASH, nj_tex_strips},
    {TR_ENTRY,  TR_ENTRY, TR_BYTES, TR_HASH, nj_transform},
    {TR_LOOP,   TR_ENTRY, TR_BYTES, TR_HASH, nj_transform},
    {LT_ENTRY,  LT_ENTRY, LT_BYTES, LT_HASH, nj_light},
    {LT_LOOP,   LT_ENTRY, LT_BYTES, LT_HASH, nj_light},
    {LT_TAIL,   LT_ENTRY, LT_BYTES, LT_HASH, nj_light},
    {CW_ENTRY,  CW_ENTRY, CW_BYTES, CW_HASH, nj_clip_walk},
    {CW_STRIP,  CW_ENTRY, CW_BYTES, CW_HASH, nj_clip_walk},
    {CW_TRI,    CW_ENTRY, CW_BYTES, CW_HASH, nj_clip_walk},
    {CW_POST,   CW_ENTRY, CW_BYTES, CW_HASH, nj_clip_walk},
    {CW_SEND,   CW_ENTRY, CW_BYTES, CW_HASH, nj_clip_walk},
    {CL_ENTRY,  CL_ENTRY, CL_BYTES, CL_HASH, nj_clipper},
    {CL_BODY,   CL_ENTRY, CL_BYTES, CL_HASH, nj_clipper},
    {CL_EDGE,   CL_ENTRY, CL_BYTES, CL_HASH, nj_clipper},
    {CL_EMIT,   CL_ENTRY, CL_BYTES, CL_HASH, nj_clipper},
    {CL_RET1,   CL_ENTRY, CL_BYTES, CL_HASH, nj_clipper},
    {CL_RET2,   CL_ENTRY, CL_BYTES, CL_HASH, nj_clipper},
};
#define NATIVE_N (sizeof(k_native) / sizeof(k_native[0]))
#define NATIVE_LO 0x8C037200u   /* every entry PC lies in [NATIVE_LO, NATIVE_LO + NATIVE_SPAN) */
#define NATIVE_SPAN 0x1200u

static u32 g_native_epoch[NATIVE_N];
static u8 g_native_ok[NATIVE_N];

/* Bit (pc - NATIVE_LO) >> 1 is set when some k_native[].pc has it (all lie in
 * the window): a clear bit means no entry has pc. Built on the first call. */
static u32 g_native_bits[NATIVE_SPAN / 64u];
static int g_native_bits_ready;

#ifdef SA_HWTEST
/* the fine where kind of an entry (where.h): which of the five natives it runs */
static u32 nj_wh_kind(RecompFn f) {
    return f == nj_tex_strips ? WH_F_NJ_TEX : f == nj_transform ? WH_F_NJ_TR : f == nj_light ? WH_F_NJ_LT
         : f == nj_clip_walk ? WH_F_NJ_CW : WH_F_NJ_CL;
}
#endif

/* NJD_LTCLAMP's boot sample (ltclamp.h), once, whatever the bit says: the lighting's clamp in integer is used only
 * in a session whose sample held on this CPU (g_nj_lt_ok 1; -1 when it failed, 0 before the sample). */
static NATIVE_NOINLINE void lt_boot_sample(void) {
    int n;
    const int good = lt_clamp_sample(&n);
    g_nj_lt_ok = good == n ? 1 : -1;
    dc_log("nj clamp: %d of %d%s\n", good, n, good == n ? "" : " (the lighting's clamp in integer stays off)");
}

int native_lookup(u32 pc, RecompFront *fe) {
    if (pc - NATIVE_LO >= NATIVE_SPAN || !g_native_enabled) return 0;
    if (UNLIKELY(!g_native_bits_ready)) {
        for (unsigned i = 0; i < NATIVE_N; i++) {
            const u32 d = k_native[i].pc - NATIVE_LO;
            if (d < NATIVE_SPAN) g_native_bits[d >> 6] |= 1u << ((d >> 1) & 31u); /* always (see NATIVE_LO) */
        }
        g_native_bits_ready = 1;
        lt_boot_sample();
    }
    {
        const u32 d = pc - NATIVE_LO;
        if (!((g_native_bits[d >> 6] >> ((d >> 1) & 31u)) & 1u)) return 0;
    }
    for (unsigned i = 0; i < NATIVE_N; i++) {
        const NativeBlock *b = &k_native[i];
        if (b->pc != pc) continue;
        if (!recomp_code_ok(b->lo, b->bytes, b->hash, &g_native_epoch[i], &g_native_ok[i])) return 0;
        fe->n = 1;  /* the block checks the slice itself */
        fe->fn = b->fn;
#ifdef SA_HWTEST
        WH_FILL_FINE(fe, nj_wh_kind(b->fn));
#endif
        return 1;
    }
    return 0;
}

#endif /* NO_NATIVE_NINJA */

/* Native blocks, second set: hot code the first sets (ninja_native.c,
 * game_native.c, matrix_native.c, shcdiv_native.c) do not cover, picked from
 * an instruction-weighted profile of the 27,368-frame play2 replay
 * (docs/design/natives.md, "The second game set").
 *
 *  - The Ninja mesh-set loop 0x8C0376D0 with its material subroutines, the
 *    alpha-patch loop and the four polygon-header writers (store queue +
 *    pref). About 25 generated blocks per mesh, 2.7% of all instructions.
 *  - Two collision list walks at 0x8C02D368 / 0x8C02D3B6 (no stores).
 *  - The three Ninja model draw entries around the native transform,
 *    lighting and mesh blocks, with the sphere cull (0x8C03700C, 7098, 7108).
 *  - The Kamui context save / restore leaves 0x8C605CEC / 0x8C605D4A.
 *  - The libm atanf core 0x8C10EEC4 with split, poly and scalbn inline (one
 *    unit per call, about 150 calls a gameplay field), and scalbn 0x8C10E6F8
 *    on its own (asin's calls). Three hashed ranges for atanf.
 *  - The libm asinf 0x8C10E4EC with the atan core and scalbn(., 1) inline (one
 *    unit per call, about 80 calls a gameplay field).
 *  - The libm atan2 errno wrapper 0x8C10D038 and atan2 0x8C10E5E0, both with the
 *    atan core inline (one unit per call, about 90 calls a gameplay field).
 *  - The vertex normals of a morphed mesh, 0x8C0563AC, in one pass over its
 *    faces (one unit per call; onepass.h).
 *
 * The contract is the one of ninja_native.c and game_native.c (read their
 * header comments): segments with fixed SH-4 instruction counts that run only
 * if they fit in the slice, exits at segment heads with the exact SH-4 state
 * (every register, T, macl, fpul and pr as the guest leaves them),
 * memory through the mem_* paths in program order, FCANON float expressions
 * in the SH-4 operand order (all in the g2_f* helpers below), code-byte hashes
 * checked at lookup, and after every store a c->irq_dirty / c->code_gen check
 * that leaves at the next instruction (for a store in a delay slot: at the
 * branch target). Each block family depends on one hashed range (its code and
 * literal pools); recomp_code_ok's epoch covers every 256-byte chunk of it.
 *
 * Calls inside a block's code (bsr to its own subroutines) run inline with pr
 * set exactly as the guest sets it. Calls out of it (jsr to the strip
 * routines, bsr to the collision test) leave with pc = callee and pr set, so
 * the callee's own block chains in; the return addresses are entries of the
 * block. Taken backward branches call idle_check with the registers in *c,
 * except the passes of loops whose body always stores (the alpha patch),
 * which skip it as game_native.c explains.
 *
 * Every native entry PC runs its code check (recomp_code_ok) on each full
 * lookup, so recomp.c's second level never keeps one (it keeps only lookups
 * that ran no native code check); a PC the entry filter rejects reads no code
 * and may be kept.
 *
 * Self-test (host, -DGAME2_SELFTEST, also on in -DNATIVE_SELFTEST builds):
 * sampled runs of every block run again in the interpreter from a snapshot
 * (CPU, store queues, QACR0/1, 16 MB RAM, idle detector, store counter) and
 * every difference is reported as "selftest MISMATCH g2_...". Store-queue
 * flushes to the TA are logged in both runs and compared; the reference run
 * does not send them again, so the TA receives each once.
 */
#include "core/natives/game_native2.h"
#include "core/natives/ninja_native.h"
#include "core/sh4_ops.h"
#include "core/natives/native_common.h"
#include "core/natives/walkcf.h" /* g2_walk in closed form: the switch and the host's proof hooks (empty on the 3DS) */
#include "core/natives/onepass.h" /* the routines answered in one go (g_onepass) */
#include "core/natives/ltclamp.h" /* lt_cvt: smallmodel.h */
#include "core/video/drawglue.h"
#include "core/whole.h" /* the called forms */
#include "core/natives/tailsonce.h" /* the marks and the models of Tails' drawings */
#ifndef __3DS__
#include "platform/host/dnstats.h" /* SA_DN_STATS (host only) */
#define DNX(...) __VA_ARGS__
#else
#define DNX(...)
#endif

#ifdef NO_NATIVE_GAME2
int game_native2_lookup(u32 pc, RecompFront *fe) { (void)pc; (void)fe; return 0; }
#else

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(GAME2_SELFTEST) || defined(NATIVE_SELFTEST)
#define G2_SELFTEST 1
#endif

#ifdef G2_SELFTEST
#include "core/hw/dc_hw.h"  /* g_p4: QACR0/1 */
/* What a run did besides RAM, the store queues and QACR: interpreted
 * instructions (any of them may touch hardware) and store-queue flushes. */
static u32 g_g2st_steps, g_g2st_flushes;
static void g2_flush_log(int side, u32 a);
/* One interpreted instruction (native_common.h), counted for the self-test. */
static void g2_step(Sh4 *c) { g_g2st_steps++; sh4_step1_body(c); }
/* pref @Rn of a block: logged, then done (side 0: the native run). */
static void g2_sq_flush(u32 a) { g_g2st_flushes++; g2_flush_log(0, a); mem_sq_flush(a); }
#else
#define g2_step(c) sh4_step1(c)
#define g2_sq_flush(a) mem_sq_flush(a)
#endif

static inline u32 g2_sext8(u8 v) { return (u32)(s32)(s8)v; }
static inline u32 g2_sext16(u16 v) { return (u32)(s32)(s16)v; }

/* FPU arithmetic as sh4_ops.h does it with FPSCR.PR = 0: a = FR(n), b = FR(m);
 * fmac is FR(0) * FR(m) + FR(n). */
static inline f32 g2_fadd(f32 a, f32 b) { return FCANON(a + b); }
static inline f32 g2_fsub(f32 a, f32 b) { return FCANON(a - b); }
static inline f32 g2_fmul(f32 a, f32 b) { return FCANON(a * b); }
static inline f32 g2_fmac(f32 f0, f32 m, f32 n) { return FCANON(f0 * m + n); }

#define T_IS(c) ((c)->sr & 1u)
#define SETT(x) SET_T(c, x)

#ifdef NATIVE_TEST_EXITS
/* Test build: also leave at pseudo-random segment heads and after stores, as
 * if the slice ended there or an interrupt came (see ninja_native.c). */
static u32 g_g2_test_rng = 11;
#define TEST_EXIT() native_test_rng(&g_g2_test_rng, 7)
#else
#define TEST_EXIT() 0
#endif

/* After a store: an interrupt became pending or watched code was hit. */
#define STOP_NOW() UNLIKELY(c->irq_dirty || c->code_gen != gen || TEST_EXIT())

/* Segment head: leave at `p` unless `n` instructions fit. Inside a segment
 * pc holds its first PC. */
#define SEG(p, n) do { pc = (p); if (NOFIT(left < (s32)(n)) || TEST_EXIT()) goto out; } while (0)

/* Taken backward branch to `tgt` from `br`. */
#define BACK(tgt, br) do { pc = (tgt); idle_check(c, (tgt), (br)); if (c->stop) goto out; } while (0)

/* Leave right after the instruction at A of the current segment. */
#define LEAVE_AFTER(A) do { left -= (s32)(((A) - pc) / 2u + 1u); pc = (A) + 2u; goto out; } while (0)
/* The same for an instruction at A in the delay slot of a branch to tgt. */
#define LEAVE_SLOT(A, tgt) do { left -= (s32)(((A) - pc) / 2u + 1u); pc = (tgt); goto out; } while (0)

/* Stores (counted like mem_write*) at instruction A, with the check. */
#define W32(a, v, A) do { c->mem_stores++; (void)mem_w32((a), (v)); if (STOP_NOW()) LEAVE_AFTER(A); } while (0)
#define W32_SLOT(a, v, A, tgt) do { c->mem_stores++; (void)mem_w32((a), (v)); if (STOP_NOW()) LEAVE_SLOT(A, tgt); } while (0)
/* An already executed store op (sh4_ops.h handler) at A. */
#define ST_CHK(A) do { if (STOP_NOW()) LEAVE_AFTER(A); } while (0)
#define ST_CHK_SLOT(A, tgt) do { if (STOP_NOW()) LEAVE_SLOT(A, tgt); } while (0)

/* Host profiling (SA_GAME_NATIVE_STATS=1, shared with game_native.c). */
enum { G2_MESH, G2_WALK, G2_MODEL, G2_KCTX, G2_ATAN, G2_SCALBN, G2_ASIN, G2_ATAN2, G2_ATAN2W, G2_NORMALS, G2_COUNT };
#ifndef __3DS__
static const char *const k_g2_name[G2_COUNT] = {"mesh 8C0376D0", "walk 8C02D368", "model 8C03700C",
                                                "kamui ctx 8C605CEC", "atanf 8C10EEC4", "scalbn 8C10E6F8", "asinf 8C10E4EC",
                                                "atan2 8C10E5E0", "atan2 wrapper 8C10D038", "normals 8C0563AC"};
static u64 g_g2_insns[G2_COUNT], g_g2_calls[G2_COUNT], g_g2_steps[G2_COUNT], g_g2_lookups;
static u64 g_g2_ctx_ops;    /* the Kamui context calls done instruction by instruction (g2_kctx_ops) */
#define G2_STAT(id, n) (g_g2_insns[id] += (u64)(n), g_g2_calls[id]++, \
    (id) == G2_MESH ? (void)DN_ADD(DN_MS_INSN, (n)) : (id) == G2_MODEL ? (void)DN_ADD(DN_MD_INSN, (n)) : (void)0)
#define G2_STEPSTAT(id) (g_g2_steps[id]++)
static void g2_report(void) {
    u64 all = 0;
    for (int i = 0; i < G2_COUNT; i++) all += g_g2_insns[i];
    printf("game native 2: %llu insns, %llu slow lookups\n", (unsigned long long)all, (unsigned long long)g_g2_lookups);
    for (int i = 0; i < G2_COUNT; i++)
        printf("  %-18s %llu in %llu runs, %llu single steps\n", k_g2_name[i], (unsigned long long)g_g2_insns[i],
               (unsigned long long)g_g2_calls[i], (unsigned long long)g_g2_steps[i]);
    printf("  kamui ctx: %llu of its runs instruction by instruction\n", (unsigned long long)g_g2_ctx_ops);
}
#else
#define G2_STAT(id, n) ((void)0)
#define G2_STEPSTAT(id) ((void)0)
#endif

/* Block definitions: G2_BLOCK(name) { ... G2_EXIT(id); }. In the self-test a
 * block returns to its wrapper instead of chaining. The mesh loop and the
 * Kamui context are stages of the fused model draw (drawglue.h): not static
 * there (G2_STAGE_BLOCK). */
#if DG_BUILD
#define G2_STAGE_LINK
#else
#define G2_STAGE_LINK static
#endif
#ifdef G2_SELFTEST
typedef void (*G2Core)(Sh4 *c);
static void g2_selftest(Sh4 *c, G2Core core, int id);
#define G2_BLOCK_L(link, name, id)                                          \
    static void name##_core(Sh4 *restrict c);                               \
    link void name(Sh4 *c) { g2_selftest(c, name##_core, (id)); }           \
    static void name##_core(Sh4 *restrict c)
#define G2_CHAIN(c) return
#define G2_CHAIN_AT(c, to) do { (c)->pc = (to); return; } while (0)
#else
#define G2_BLOCK_L(link, name, id) link void name(Sh4 *restrict c)
#define G2_CHAIN(c) RECOMP_RET(c)
/* the same to a constant PC of the game's own code: no return address, its front-cache slot is known */
#define G2_CHAIN_AT(c, to) do { (c)->pc = (to); RECOMP_NEXT(c); } while (0)
#endif
#define G2_BLOCK(name, id) G2_BLOCK_L(static, name, id)
#define G2_STAGE_BLOCK(name, id) G2_BLOCK_L(G2_STAGE_LINK, name, id)

/* The fused model draw's calls in g2_model and g2_mesh (drawglue.h); not in the self-test builds. */
#if DG_BUILD && !defined(G2_SELFTEST)
#define DG_G2 1
#else
#define DG_G2 0
#endif
/* A stage's final exit returns to the caller that called it (the families that are stages). */
#define G2_DG_RET(id) (((id) == G2_MESH || (id) == G2_KCTX) && DG_RET_TO_CALLER())
/* The header writer's direct stores (ms_hdr_fast): no stage call, so the g2 self-test builds keep it (their
 * self-test compares it with the interpreter). */
#define DG_G2H DG_BUILD
#if DG_G2H
#include "core/hw/dc_hw.h"  /* g_p4: QACR0/1 (ms_hdr_fast) */
#define NATIVE_NOINLINE_G2 __attribute__((noinline))
#endif

/* Common exit: nothing fitted -> one interpreted instruction; else publish
 * pc and slice and chain like a generated block. */
#define G2_EXIT(id) do { \
    if (left == left0) { G2_STEPSTAT(id); g2_step(c); return; } \
    c->pc = pc; \
    c->slice_left = left; \
    NATIVE_INSNS(c, left0 - left); \
    G2_STAT(id, left0 - left); \
    if (G2_DG_RET(id)) return; \
    G2_CHAIN(c); \
} while (0)

/* The exit of a routine answered whole, n (> 0) instructions: on to pr. */
#define G2_DONE(id, n) do { \
    c->pc = c->pr; \
    c->slice_left -= (s32)(n); \
    NATIVE_INSNS(c, (n)); \
    G2_STAT(id, (n)); \
    G2_CHAIN(c); \
} while (0)

#if DG_G2
/* An exit of g2_model or g2_mesh to stage k (pc = its PC, its native fn; the stage returns to `ret`) as a call
 * (drawglue.h dg_run): when the stage may run now, it runs; if it came back to `ret` and the caller may go on, the
 * caller goes on at `label` with the slice the stage left (left0 too: the "nothing fitted" rule and the statistics
 * start again there). If the stage left elsewhere, the state is published: dg_gone. Otherwise today's exit. */
#define DG_STAGE(k, fn, ret, label, id, own) do { \
    if (TEST_EXIT()) goto out; \
    c->pc = pc; \
    c->slice_left = left; \
    const int d_ = dg_run(c, (k), (ret), gen, left0); \
    if (!d_) goto out; \
    G2_STAT(id, left0 - left); \
    if (d_ < 0) goto dg_gone; \
    WH_SET(c, (own)); \
    pc = (ret); \
    left0 = left = c->slice_left; \
    goto label; \
} while (0)
#else
#define DG_STAGE(k, fn, ret, label, id, own) goto out
#endif

/* A store range [a, a+n) in main RAM inside one mirror, on no watched code
 * line: plain host stores do what mem_w* would. */
static inline int g2_ram_plain(u32 a, u32 n) {
    if (!n || !MEM_RAM(a)) return 0;
    u32 o = a & (RAM_SIZE - 1);
    if (n > RAM_SIZE - o) return 0;
    return ram_unwatched(o, n);
}

/* ==== Ninja mesh-set loop (0x8C0376D0) ======================================
 *
 * Called by the model draw entries with r4 = NJS_MODEL. For each of the
 * nbMeshset 24-byte mesh sets (r2) it fetches the material (r3 + 20 * id),
 * merges the attribute flags (with the global and/or masks at 0x8C8FFE1C),
 * updates the global polygon parameter at 0x8C890044 (texture via the texlist
 * at [[0x8C6733C0]] when it changed, blend modes), patches the vertex alpha
 * when the material is translucent (0x8C037872), writes a polygon header to
 * the TA through the store queue (0x8C037460 / 74D4 / 7538 / 75B0) and calls
 * the strip routine for the mesh type (jsr: 0x8C037990, 7C3C, 7CCC, 8668),
 * then stores the TA pointer it returns (0x8C0376B0).
 *
 * Segments are the basic blocks below (counts in the comments). gbr is read
 * live. The strip calls leave the block; their return addresses (0x8C0377FA,
 * 7816, 7836, 7852) and the return addresses of the inline subroutines are
 * entries, so a slice that ends anywhere picks up again at the next one. */

/* 0x8C037618 (9): word 8 of the parameter gets the material flags in r0.
 * Returns 0, or the instructions run before leaving (9 = after the slot store:
 * pc is the return address). */
static inline int ms_s618(Sh4 *restrict c, u32 gen) {
    u32 *const r = c->r;
    r[1] = 0x8C890044u;
    r[8] = mem_read32(r[1] + 8u);
    r[9] = 0x03F800FFu;
    r[8] &= r[9];
    r[9] = 0xFC07FF00u;
    r[9] &= r[0];
    r[8] |= r[9];
    c->mem_stores++;
    (void)mem_w32(r[1] + 8u, r[8]);           /* rts ; mov.l r8,@(8,r1) */
    return STOP_NOW() ? 9 : 0;
}

/* 0x8C03767C (16): blend bits of words 0 and 8 from r0. 14 = after the store at
 * 0x8C037696, 16 = after the slot store (pc = return address). */
static inline int ms_s67c(Sh4 *restrict c, u32 gen) {
    u32 *const r = c->r;
    r[1] = 0x8C890044u;
    r[8] = mem_read32(r[1]);
    r[9] = mem_read32(r[1] + 8u);
    r[10] = 0xFDFFFF00u;
    r[8] &= r[10];
    r[10] = 0xFFE7FF3Fu;
    r[9] &= r[10];
    r[10] = 0x0200003Fu;
    r[10] &= r[0];
    r[8] |= r[10];
    r[11] = 0x001800C0u;
    r[11] &= r[0];
    r[9] |= r[11];
    c->mem_stores++;
    (void)mem_w32(r[1], r[8]);
    if (STOP_NOW()) return 14;
    c->mem_stores++;
    (void)mem_w32(r[1] + 8u, r[9]);           /* rts ; mov.l r9,@(8,r1) */
    return STOP_NOW() ? 16 : 0;
}

/* 0x8C0376B0 (9): store the TA pointer r14 back into the list slot. */
static inline int ms_s6b0(Sh4 *restrict c, u32 gen) {
    u32 *const r = c->r;
    r[1] = 0x8C890068u;
    r[0] = 0x03FFFFFFu;
    r[0] &= r[14];
    r[8] = mem_read32(r[1]);
    r[0] |= r[8];
    r[1] = 0x8C89006Cu;
    r[1] = mem_read32(r[1]);
    c->mem_stores++;
    (void)mem_w32(r[1], r[0]);                /* rts ; mov.l r0,@r1 */
    return STOP_NOW() ? 9 : 0;
}

/* Polygon-header writers. P = list pointer slot (0x8C890054 / 0x8C890058),
 * n = 3 or 4 words of the parameter at 0x8C890044, mod = word 8 masked with
 * 03EFFFFF | 20080000:
 *   0x8C037460  P=54 n=3 mod  36      0x8C0374D4  P=58 n=3      32
 *   0x8C037538  P=54 n=4 mod  38      0x8C0375B0  P=58 n=4      34
 *
 *   r1 = P ; r8 = [r1] ; [8C89006C] = r1 ; [8C890068] = r8 & FC000000 ;
 *   QACR0 = QACR1 = (r8 >> 24) & 0x1C ; r8 = (r8 & 03FFFFFF | E0000000) + 4n ;
 *   r1 = 8C890044 ; words n-1 .. 0 stored with mov.l r0,@-r8 ; pref @r8 ;
 *   r8 += 32 ; rts ; mov r8,r0
 *
 * Returns 0, or the instructions run before leaving (pc = start + 2 * that;
 * no store is in the delay slot). */
#if DG_G2H
/* The header writer with its stores straight to their targets (drawglue: the
 * stores' generic path was about 200 of the mesh set's 1,100 ARM instructions). The two list-slot stores go to plain
 * main RAM (the caller checked 0x8C890068-0x8C89006F: one mirror, no watched code line); QACR0/1 are P4 registers
 * whose store only sets them (mem_w32 -> area_write -> p4_write's default case: g_p4[0][14], [15]); the n parameter
 * words go into the store queue (mem_w32's queue case), all inside the 0xE0000000-0xE3FFFFFF window (checked first:
 * else the generic path, which also ignores a store past it). None of these can raise an interrupt or move
 * c->code_gen, so the only exit test is the one after the flush, as in ms_hdr. Same reads, stores, order and counts.
 * Returns -1 when the window test fails (nothing done), else ms_hdr's result. */
static NATIVE_NOINLINE_G2 int ms_hdr_fast(Sh4 *restrict c, u32 P, u32 n, int mod, u32 gen) {
    u32 *const r = c->r;
    const u32 l = mem_read32(P);
    if ((l & 0x03FFFFFFu) + 4u * n > 0x04000000u) return -1;
    u32 w = P;
    memcpy(MEM_RAM_PTR(0x8C89006Cu), &w, 4);       /* mov.l r1,@r0 */
    w = l & 0xFC000000u;
    memcpy(MEM_RAM_PTR(0x8C890068u), &w, 4);       /* mov.l r0,@r1 */
    const u32 q = (l >> 24) & 0x1Cu;
    g_p4[0][14] = q;                                /* QACR0 */
    g_p4[0][15] = q;                                /* QACR1 */
    u32 a = ((l & 0x03FFFFFFu) | 0xE0000000u) + 4u * n;
    u32 k = 22;
    if (n == 4) { a -= 4; g_sq[(a >> 2) & 15] = mem_read32(0x8C890050u); k = 24; }
    u32 v = mem_read32(0x8C89004Cu);
    if (mod) { v = (v & 0x03EFFFFFu) | 0x20080000u; r[9] = 0x20080000u; k += 4; }
    a -= 4; g_sq[(a >> 2) & 15] = v;
    a -= 4; g_sq[(a >> 2) & 15] = mem_read32(0x8C890048u);
    a -= 4; g_sq[(a >> 2) & 15] = r[0] = mem_read32(0x8C890044u);
    c->mem_stores += 4u + n;
    r[1] = 0x8C890044u;
    r[8] = a;
    g2_sq_flush(a);                                 /* pref @r8 (a is in the queue window) */
    if (STOP_NOW()) return (int)k + 7;
    r[8] = a + 32u;
    r[0] = r[8];                                    /* rts ; mov r8,r0 */
    return 0;
}
#endif

static inline int ms_hdr(Sh4 *restrict c, u32 P, u32 n, int mod, u32 gen) {
#if DG_G2H
    if (g_drawglue && !TEST_EXIT() && g2_ram_plain(0x8C890068u, 8)) {
        const int k = ms_hdr_fast(c, P, n, mod, gen);
        if (k >= 0) return k;
    }
#endif
    u32 *const r = c->r;
    u32 k;
#define HST(addr, val, idx) do { c->mem_stores++; (void)mem_w32((addr), (val)); if (STOP_NOW()) return (int)(idx) + 1; } while (0)
    r[1] = P;
    r[8] = mem_read32(r[1]);
    r[0] = 0x8C89006Cu;
    HST(r[0], r[1], 3);
    r[0] = 0xFC000000u;
    r[0] &= r[8];
    r[1] = 0x8C890068u;
    HST(r[1], r[0], 7);
    r[0] = r[8];
    r[0] >>= 16;
    r[0] >>= 8;
    r[0] &= 0x1Cu;
    r[1] = 0xFF000038u;
    HST(r[1], r[0], 13);
    r[1] = 0xFF00003Cu;
    HST(r[1], r[0], 15);
    r[1] = 0x03FFFFFFu;
    r[0] = 0xE0000000u;
    r[8] &= r[1];
    r[8] |= r[0];
    r[8] += 4u * n;
    r[1] = 0x8C890044u;
    k = 22;
    if (n == 4) {
        r[0] = mem_read32(r[1] + 12u);
        r[8] -= 4;
        HST(r[8], r[0], 23);
        k = 24;
    }
    r[0] = mem_read32(r[1] + 8u);
    if (mod) {
        r[9] = 0x03EFFFFFu;
        r[0] &= r[9];
        r[9] = 0x20080000u;
        r[0] |= r[9];
        k += 4;
    }
    r[8] -= 4;
    HST(r[8], r[0], k + 1);
    r[0] = mem_read32(r[1] + 4u);
    r[8] -= 4;
    HST(r[8], r[0], k + 3);
    r[0] = mem_read32(r[1]);
    r[8] -= 4;
    HST(r[8], r[0], k + 5);
    if ((r[8] & 0xFC000000u) == 0xE0000000u) {   /* pref @r8 */
        g2_sq_flush(r[8]);
        if (STOP_NOW()) return (int)k + 7;
    }
    r[8] += 32;
    r[0] = r[8];                                 /* rts ; mov r8,r0 */
    return 0;
#undef HST
}
#define HDR_LEN(n, mod) (32u + ((n) == 4 ? 2u : 0u) + ((mod) ? 4u : 0u))

/* 0x8C037872: vertex alpha patch (bsr'd with pr set). Byte variant (alpha
 * byte at +15 of each 16-byte vertex) or, when bit 25 of the flags at gbr+44
 * is set, the word variant at 0x8C0378F4 (colour word at +12, same layout
 * 0x7A bytes further). Returns 0 after its rts (*ppc = pr), 1 if it left. */
static int ms_alpha(Sh4 *restrict c, s32 *pleft, u32 *ppc, u32 gen) {
    s32 left = *pleft;
    u32 pc;
    u32 *const r = c->r, *const fr = c->fr;
    int wide;
    u32 o;
    /* 0x8C037872: mov.l @(44,gbr),r0 ; mov.l #02000000,r8 ; tst r8,r0 ; bf 8C0378F4 (4) */
    SEG(0x8C037872u, 4);
    r[0] = mem_read32(c->gbr + 44u);
    r[8] = 0x02000000u;
    left -= 4;
    wide = (r[8] & r[0]) != 0;
    SETT(!wide);
    o = wide ? 0x7Au : 0u;
    /* 0x8C03787A: mov.b @(3,r5),r0 ; extu.b r0,r0 ; lds r0,fpul ; float fpul,fr0 ;
     * mov.l #8C038F10,r0 ; fmov.s @r0,fr1 ; fmul fr1,fr0 ; mov.l @(40,gbr),r0 ;
     * tst r0,r0 ; bt 8C0378B0 (10) */
    SEG(0x8C03787Au + o, 10);
    r[0] = g2_sext8(mem_read8(r[5] + 3u));
    r[0] &= 0xFFu;
    c->fpul = r[0];
    fr[0] = f2u((f32)(s32)c->fpul);
    r[0] = 0x8C038F10u;
    fr[1] = mem_read32(r[0]);
    fr[0] = f2u(g2_fmul(u2f(fr[0]), u2f(fr[1])));
    r[0] = mem_read32(c->gbr + 40u);
    left -= 10;
    if (r[0] != 0) {
        SETT(0);
        /* 0x8C03788E: cmp/pl r0 ; bf 8C037896 (2) */
        SEG(0x8C03788Eu + o, 2);
        left -= 2;
        if ((s32)r[0] > 0) {
            SETT(1);
            /* 0x8C037892: mov.l #8C88F5A8,r8 ; fmov.s @r8,fr0 (2) */
            SEG(0x8C037892u + o, 2);
            r[8] = 0x8C88F5A8u;
            fr[0] = mem_read32(r[8]);
            left -= 2;
        } else {
            SETT(0);
        }
        /* 0x8C037896: cmp/pz r0 ; bt 8C0378B0 (2) */
        SEG(0x8C037896u + o, 2);
        left -= 2;
        if ((s32)r[0] < 0) {
            SETT(0);
            /* 0x8C03789A: mov.l #8C88F5A8,r8 ; fmov.s @r8,fr1 ; fadd fr1,fr0 ;
             * fldi1 fr1 ; fcmp/gt fr1,fr0 ; bf 8C0378A8 (6) */
            SEG(0x8C03789Au + o, 6);
            r[8] = 0x8C88F5A8u;
            fr[1] = mem_read32(r[8]);
            fr[0] = f2u(g2_fadd(u2f(fr[0]), u2f(fr[1])));
            fr[1] = 0x3F800000u;
            left -= 6;
            if (u2f(fr[0]) > u2f(fr[1])) {
                SETT(1);
                SEG(0x8C0378A6u + o, 1);    /* fmov fr1,fr0 */
                fr[0] = fr[1];
                left -= 1;
            } else {
                SETT(0);
            }
            /* 0x8C0378A8: fldi0 fr1 ; fcmp/gt fr1,fr0 ; bt 8C0378B0 (3) */
            SEG(0x8C0378A8u + o, 3);
            fr[1] = 0;
            left -= 3;
            if (u2f(fr[0]) > u2f(fr[1])) {
                SETT(1);
            } else {
                SETT(0);
                SEG(0x8C0378AEu + o, 1);    /* fmov fr1,fr0 */
                fr[0] = fr[1];
                left -= 1;
            }
        } else {
            SETT(1);
        }
    } else {
        SETT(1);
    }
    /* 0x8C0378B0: mov.l @(60,gbr),r0 ; mov r0,r1 ; mov.l #8C038F1C,r0 ;
     * fmov.s @r0,fr1 ; fmul fr1,fr0 ; ftrc fr0,fpul ; sts fpul,r0 ;
     * [word: shll16 r0 ; shll8 r0 ; mov.l #00FFFFFF,r8 ; or r8,r0] ;
     * mov.l @(8,r4),r9 ; add #15 / #12,r1 ; mov.b / mov.l @r1,r8 ;
     * cmp/eq r8,r0 ; bt <rts> (12 / 16) */
    {
        const u32 n = wide ? 16u : 12u;
        SEG(0x8C0378B0u + o, n);
        r[0] = mem_read32(c->gbr + 60u);
        r[1] = r[0];
        r[0] = 0x8C038F1Cu;
        fr[1] = mem_read32(r[0]);
        fr[0] = f2u(g2_fmul(u2f(fr[0]), u2f(fr[1])));
        c->fpul = ftrc_val((f64)u2f(fr[0]));
        r[0] = c->fpul;
        if (wide) {
            r[0] <<= 16;
            r[0] <<= 8;
            r[8] = 0x00FFFFFFu;
            r[0] |= r[8];
        }
        r[9] = mem_read32(r[4] + 8u);
        if (wide) {
            r[1] += 12;
            r[8] = mem_read32(r[1]);
        } else {
            r[1] += 15;
            r[8] = g2_sext8(mem_read8(r[1]));
        }
        left -= (s32)n;
        if (r[0] == r[8]) { SETT(1); goto ret; }
        SETT(0);
    }
    /* loop (11): 4 x (mov.b / mov.l r0,@r1 ; add #16,r1) ; add #-4,r9 ;
     * cmp/pl r9 ; bt loop. The body always stores: no idle_check. */
    {
        const u32 head = wide ? 0x8C03794Au : 0x8C0378C8u;
        for (;;) {
            SEG(head, 11);
            {
                /* passes until cmp/pl clears T, at most what fits */
                const u32 m = (u32)left / 11u;
                u32 k = 0, x = r[9];
                while (k < m) { k++; x -= 4; if ((s32)x <= 0) break; }
                if (k > 1 && g2_ram_plain(r[1], 64u * k - (wide ? 12u : 15u))) {
                    u8 *p = MEM_RAM_PTR(r[1]);
                    const u32 v = r[0];
                    if (wide) for (u32 i = 0; i < 4 * k; i++) memcpy(p + 16 * i, &v, 4);
                    else for (u32 i = 0; i < 4 * k; i++) p[16 * i] = (u8)v;
                    c->mem_stores += 4 * k;
                    r[1] += 64 * k;
                    r[9] -= 4 * k;
                    left -= (s32)(11 * k);
                    const int t = (s32)r[9] > 0;
                    SETT(t);
                    if (!t) break;
                    continue;
                }
            }
            for (u32 i = 0; i < 4; i++) {
                c->mem_stores++;
                if (wide) (void)mem_w32(r[1], r[0]);
                else (void)mem_w8(r[1], (u8)r[0]);
                if (STOP_NOW()) LEAVE_AFTER(head + 4u * i);
                r[1] += 16;
            }
            r[9] -= 4;
            {
                const int t = (s32)r[9] > 0;
                SETT(t);
                left -= 11;
                if (!t) break;
            }
        }
    }
ret:
    /* rts ; nop (2) */
    SEG(wide ? 0x8C037960u : 0x8C0378DEu, 2);
    left -= 2;
    *ppc = c->pr;
    *pleft = left;
    return 0;
out:
    *ppc = pc;
    *pleft = left;
    return 1;
}

/* The polygon header and the subroutines leave through these. */
#define MS_SUB(call, start, len, slot_k) do { \
    int k_ = (call); \
    if (k_) { left -= k_; pc = (u32)k_ == (slot_k) ? c->pr : (start) + 2u * (u32)k_; goto out; } \
    left -= (len); \
} while (0)
#define MS_HDR(start, P, n, mod) do { \
    SEG((start), HDR_LEN(n, mod)); \
    MS_SUB(ms_hdr(c, (P), (n), (mod), gen), (start), (s32)HDR_LEN(n, mod), 0xFFFFFFFFu); \
} while (0)
#define MS_67C() do { SEG(0x8C03767Cu, 16); MS_SUB(ms_s67c(c, gen), 0x8C03767Cu, 16, 16u); } while (0)
#define MS_ALPHA() do { if (ms_alpha(c, &left, &pc, gen)) goto out; } while (0)
/* mov.l #8C037980,r0 ; mov.l @(r0,r9),r0 ; mov.l #<strip>,r9 ; jsr @r9 ;
 * mov.l r0,@(84,gbr) (5): leave to the strip routine. */
#define MS_CALL_(seg, tgt, ret) do { \
    SEG((seg), 5); \
    r[0] = 0x8C037980u; \
    r[0] = mem_read32(r[9] + r[0]); \
    r[9] = (tgt); \
    c->pr = (ret); \
    c->mem_stores++; \
    (void)mem_w32(c->gbr + 84u, r[0]); \
    left -= 5; \
    pc = (tgt); \
} while (0)
#define MS_CALL(seg, tgt, ret) do { MS_CALL_(seg, tgt, ret); goto out; } while (0)
/* The same to a native strip routine, as a stage of the fused model draw (drawglue.h): back at m_ret2. */
#define MS_CALL_DG(seg, tgt, ret, k, fn) do { \
    MS_CALL_(seg, tgt, ret); \
    DG_STAGE((k), fn, (ret), m_ret2, G2_MESH, WH_F_G2_MESH); \
} while (0)

#include "core/natives/onepass_draw.h" /* ms_run: the loop in one pass */

/* The loop step by step, from any of its entries. */
static __attribute__((noinline)) void g2_mesh_steps(Sh4 *restrict c) {
    s32 left0 = c->slice_left;
    if (UNLIKELY(c->fpscr & (FPSCR_PR | FPSCR_SZ))) { g2_step(c); return; }
    s32 left = left0;
    u32 pc = c->pc;
    u32 *const r = c->r;
    const u32 gen = c->code_gen;

    switch (pc) {
    case 0x8C0376DAu: goto m_loop;
    case 0x8C0376FEu: goto m_c;
    case 0x8C037710u: goto m_e;
    case 0x8C03771Cu: goto m_g;
    case 0x8C037752u: goto m_g2;
    case 0x8C037756u: goto m_g3;
    case 0x8C037786u: goto m_h2;
    case 0x8C03778Au: goto m_h3;
    case 0x8C0377A4u: goto m_p2;
    case 0x8C0377AAu: goto m_p3;
    case 0x8C0377AEu: goto m_p4;
    case 0x8C0377C2u: goto m_p6;
    case 0x8C0377C8u: goto m_q;
    case 0x8C0377FAu: case 0x8C037816u: case 0x8C037836u: goto m_ret2;
    case 0x8C037852u: goto m_ret1;
    case 0x8C037858u: goto m_tail;
    default: break;
    }

    /* 0x8C0376D0: sts.l pr,@-r15 ; mov.l @(12,r4),r2 ; mov.l @(16,r4),r3 ;
     * mov.w @(20,r4),r0 ; mov r0,r7 (5) */
    SEG(0x8C0376D0u, 5);
    r[15] -= 4;
    W32(r[15], c->pr, 0x8C0376D0u);
    r[2] = mem_read32(r[4] + 12u);
    r[3] = mem_read32(r[4] + 16u);
    r[0] = g2_sext16(mem_read16(r[4] + 20u));
    r[7] = r[0];
    left -= 5;
    for (;;) {
    m_loop:
        /* 0x8C0376DA: mov.w @(0,r2),r0 ; mov.w #3FFF,r8 ; and r8,r0 ; mov #20,r5 ;
         * mulu.w r0,r5 ; sts macl,r5 ; add r3,r5 ; mov.l @(16,r5),r0 ;
         * mov.l #8C8FFE1C,r1 ; mov.l @r1+,r8 ; tst r8,r8 ; bt 8C0376FA (12) */
        SEG(0x8C0376DAu, 12);
        DNX(DN(DN_MS_SET);)
        r[0] = g2_sext16(mem_read16(r[2]));
        r[8] = 0x3FFFu;
        r[0] &= r[8];
        r[5] = 20;
        c->macl = (r[0] & 0xFFFFu) * (r[5] & 0xFFFFu);
        r[5] = c->macl;
        r[5] += r[3];
        r[0] = mem_read32(r[5] + 16u);
        r[1] = 0x8C8FFE1Cu;
        r[8] = mem_read32(r[1]);
        r[1] += 4;
        left -= 12;
        if (r[8] != 0) {
            SETT(0);
            /* 0x8C0376F2: mov.l @r1+,r8 ; and r8,r0 ; mov.l @r1+,r8 ; or r8,r0 (4) */
            SEG(0x8C0376F2u, 4);
            r[8] = mem_read32(r[1]);
            r[1] += 4;
            r[0] &= r[8];
            r[8] = mem_read32(r[1]);
            r[1] += 4;
            r[0] |= r[8];
            left -= 4;
        } else {
            SETT(1);
        }
        /* 0x8C0376FA: bsr 8C037618 ; nop (2) */
        SEG(0x8C0376FAu, 2);
        c->pr = 0x8C0376FEu;
        left -= 2;
        SEG(0x8C037618u, 9);
        MS_SUB(ms_s618(c, gen), 0x8C037618u, 9, 9u);
    m_c:
        /* 0x8C0376FE: mov.l r0,@(44,gbr) ; mov.l #00200000,r8 ; tst r8,r0 ;
         * bt 8C037794 (4) */
        SEG(0x8C0376FEu, 4);
        W32(c->gbr + 44u, r[0], 0x8C0376FEu);
        r[8] = 0x00200000u;
        left -= 4;
        if (!(r[8] & r[0])) { SETT(1); goto m_p; }
        SETT(0);
        /* 0x8C037706: mov.l @(12,r5),r0 ; mov.l #3FFFFFFF,r8 ; and r8,r0 ;
         * bsr 8C037638 ; nop (5) */
        SEG(0x8C037706u, 5);
        r[0] = mem_read32(r[5] + 12u);
        r[8] = 0x3FFFFFFFu;
        r[0] &= r[8];
        c->pr = 0x8C037710u;
        left -= 5;
        /* 0x8C037638: r1 = [[8C6733C0]] + 12 * r0 ; r1 = [r1 + 8] ; r0 = [r1] ;
         * r8 = 8C6733CC ; r9 = [r8] ; cmp/eq r9,r0 ; bt 8C03766A (14) */
        SEG(0x8C037638u, 14);
        r[1] = 0x8C6733C0u;
        r[1] = mem_read32(r[1]);
        r[1] = mem_read32(r[1]);
        r[0] <<= 2;
        r[8] = r[0];
        r[8] <<= 1;
        r[0] += r[8];
        r[1] += r[0];
        r[1] = mem_read32(r[1] + 8u);
        r[0] = mem_read32(r[1]);
        r[8] = 0x8C6733CCu;
        r[9] = mem_read32(r[8]);
        left -= 14;
        if (r[0] != r[9]) {
            SETT(0);
            /* 0x8C037654: mov.l r0,@r8 ; mov.l #8C890044,r9 ; mov.l @(8,r9),r8 ;
             * mov #-64,r0 ; and r0,r8 ; mov.l @(8,r1),r0 ; and #63,r0 ; or r0,r8 ;
             * mov.l r8,@(8,r9) ; mov.l @(12,r1),r0 ; mov.l r0,@(12,r9) (11) */
            SEG(0x8C037654u, 11);
            W32(r[8], r[0], 0x8C037654u);
            r[9] = 0x8C890044u;
            r[8] = mem_read32(r[9] + 8u);
            r[0] = 0xFFFFFFC0u;
            r[8] &= r[0];
            r[0] = mem_read32(r[1] + 8u);
            r[0] &= 0x3Fu;
            r[8] |= r[0];
            W32(r[9] + 8u, r[8], 0x8C037664u);
            r[0] = mem_read32(r[1] + 12u);
            W32(r[9] + 12u, r[0], 0x8C037668u);
            left -= 11;
        } else {
            SETT(1);
        }
        /* 0x8C03766A: rts ; nop (2) */
        SEG(0x8C03766Au, 2);
        left -= 2;
    m_e:
        /* 0x8C037710: mov.l @(44,gbr),r0 ; mov.l #00100000,r8 ; tst r8,r0 ;
         * bt 8C037760 (4) */
        SEG(0x8C037710u, 4);
        r[0] = mem_read32(c->gbr + 44u);
        r[8] = 0x00100000u;
        left -= 4;
        if (!(r[8] & r[0])) { SETT(1); goto m_h; }
        SETT(0);
        /* 0x8C037718: bsr 8C037872 ; nop (2) */
        SEG(0x8C037718u, 2);
        c->pr = 0x8C03771Cu;
        left -= 2;
        MS_ALPHA();
    m_g:
        /* 0x8C03771C: mov.l @(44,gbr),r0 ; mov.l #02000000,r8 ; tst r8,r0 ;
         * bt 8C037748 (4) */
        SEG(0x8C03771Cu, 4);
        r[0] = mem_read32(c->gbr + 44u);
        r[8] = 0x02000000u;
        left -= 4;
        if (r[8] & r[0]) {
            SETT(0);
            /* 0x8C037724: mov.l #8C03CF60,r0 ; mov.l r0,@(56,gbr) ; bra 8C03774C ;
             * nop (4) */
            SEG(0x8C037724u, 4);
            r[0] = 0x8C03CF60u;
            W32(c->gbr + 56u, r[0], 0x8C037726u);
            left -= 4;
        } else {
            SETT(1);
            /* 0x8C037748: mov.l @(64,gbr),r0 ; mov.l r0,@(56,gbr) (2) */
            SEG(0x8C037748u, 2);
            r[0] = mem_read32(c->gbr + 64u);
            W32(c->gbr + 56u, r[0], 0x8C03774Au);
            left -= 2;
        }
        /* 0x8C03774C: mov.l #021000CE,r0 ; bsr 8C03767C ; nop (3) */
        SEG(0x8C03774Cu, 3);
        r[0] = 0x021000CEu;
        c->pr = 0x8C037752u;
        left -= 3;
        MS_67C();
    m_g2:
        /* 0x8C037752: bsr 8C0375B0 ; fldi1 fr0 (2) */
        SEG(0x8C037752u, 2);
        c->pr = 0x8C037756u;
        c->fr[0] = 0x3F800000u;
        left -= 2;
        MS_HDR(0x8C0375B0u, 0x8C890058u, 4, 0);
    m_g3:
        /* 0x8C037756: bra 8C0377C8 ; nop (2) */
        SEG(0x8C037756u, 2);
        left -= 2;
        goto m_q;
    m_h:
        /* 0x8C037760: mov.l #02000000,r8 ; tst r8,r0 ; bt 8C03777C (3) */
        SEG(0x8C037760u, 3);
        r[8] = 0x02000000u;
        left -= 3;
        if (r[8] & r[0]) {
            SETT(0);
            /* 0x8C037766: mov.l #8C03CF60,r0 ; mov.l r0,@(56,gbr) ;
             * mov.l #0008000E,r0 ; bra 8C037782 ; nop (5) */
            SEG(0x8C037766u, 5);
            r[0] = 0x8C03CF60u;
            W32(c->gbr + 56u, r[0], 0x8C037768u);
            r[0] = 0x0008000Eu;
            left -= 5;
        } else {
            SETT(1);
            /* 0x8C03777C: mov.l @(64,gbr),r0 ; mov.l r0,@(56,gbr) ;
             * mov.l #000800CE,r0 (3) */
            SEG(0x8C03777Cu, 3);
            r[0] = mem_read32(c->gbr + 64u);
            W32(c->gbr + 56u, r[0], 0x8C03777Eu);
            r[0] = 0x000800CEu;
            left -= 3;
        }
        /* 0x8C037782: bsr 8C03767C ; nop (2) */
        SEG(0x8C037782u, 2);
        c->pr = 0x8C037786u;
        left -= 2;
        MS_67C();
    m_h2:
        /* 0x8C037786: bsr 8C037538 ; fldi1 fr0 (2) */
        SEG(0x8C037786u, 2);
        c->pr = 0x8C03778Au;
        c->fr[0] = 0x3F800000u;
        left -= 2;
        MS_HDR(0x8C037538u, 0x8C890054u, 4, 1);
    m_h3:
        /* 0x8C03778A: bra 8C0377C8 ; nop (2) */
        SEG(0x8C03778Au, 2);
        left -= 2;
        goto m_q;
    m_p:
        /* 0x8C037794: mov.l @(64,gbr),r0 ; mov.l r0,@(56,gbr) ; mov.l @(44,gbr),r0 ;
         * mov.l #00100000,r8 ; tst r8,r0 ; bt 8C0377BC (6) */
        SEG(0x8C037794u, 6);
        r[0] = mem_read32(c->gbr + 64u);
        W32(c->gbr + 56u, r[0], 0x8C037796u);
        r[0] = mem_read32(c->gbr + 44u);
        r[8] = 0x00100000u;
        left -= 6;
        if (r[8] & r[0]) {
            SETT(0);
            /* 0x8C0377A0: bsr 8C037872 ; nop (2) */
            SEG(0x8C0377A0u, 2);
            c->pr = 0x8C0377A4u;
            left -= 2;
            MS_ALPHA();
        m_p2:
            /* 0x8C0377A4: mov.l #02100002,r0 ; bsr 8C03767C ; nop (3) */
            SEG(0x8C0377A4u, 3);
            r[0] = 0x02100002u;
            c->pr = 0x8C0377AAu;
            left -= 3;
            MS_67C();
        m_p3:
            /* 0x8C0377AA: bsr 8C0374D4 ; mov #0,r0 (2) */
            SEG(0x8C0377AAu, 2);
            c->pr = 0x8C0377AEu;
            r[0] = 0;
            left -= 2;
            MS_HDR(0x8C0374D4u, 0x8C890058u, 3, 0);
        m_p4:
            /* 0x8C0377AE: bra 8C0377C8 ; nop (2) */
            SEG(0x8C0377AEu, 2);
            left -= 2;
        } else {
            SETT(1);
            /* 0x8C0377BC: mov.l #00080002,r0 ; bsr 8C03767C ; nop (3) */
            SEG(0x8C0377BCu, 3);
            r[0] = 0x00080002u;
            c->pr = 0x8C0377C2u;
            left -= 3;
            MS_67C();
        m_p6:
            /* 0x8C0377C2: mov.l #8C890054,r12 ; bsr 8C037460 ; mov #0,r0 (3) */
            SEG(0x8C0377C2u, 3);
            r[12] = 0x8C890054u;
            c->pr = 0x8C0377C8u;
            r[0] = 0;
            left -= 3;
            MS_HDR(0x8C037460u, 0x8C890054u, 3, 1);
        }
    m_q:
        /* 0x8C0377C8: mov r0,r14 ; mov.w @(0,r2),r0 ; extu.w r0,r9 ; mov.w #C000,r8 ;
         * and r8,r9 ; mov #-12,r8 ; shld r8,r9 ; tst r13,r13 ; bt 8C0377E8 (9) */
        SEG(0x8C0377C8u, 9);
        r[14] = r[0];
        r[0] = g2_sext16(mem_read16(r[2]));
        r[9] = r[0] & 0xFFFFu;
        r[8] = 0xFFFFC000u;
        r[9] &= r[8];
        r[8] = 0xFFFFFFF4u;
        r[9] >>= 12;
        left -= 9;
        if (r[13] != 0) {
            SETT(0);
            /* 0x8C0377DA: bra 8C037824 ; nop (2) */
            SEG(0x8C0377DAu, 2);
            left -= 2;
            /* 0x8C037824: mov.l @(16,r5),r6 ; mov.l #00200000,r8 ; tst r8,r6 ;
             * bt 8C037848 (4) */
            SEG(0x8C037824u, 4);
            r[6] = mem_read32(r[5] + 16u);
            r[8] = 0x00200000u;
            left -= 4;
            if (r[8] & r[6]) {
                SETT(0);
                MS_CALL_DG(0x8C03782Cu, 0x8C037CCCu, 0x8C037836u, DG_CW, nj_clip_walk);
            }
            SETT(1);
            MS_CALL(0x8C037848u, 0x8C038668u, 0x8C037852u);
        }
        SETT(1);
        /* 0x8C0377E8: mov.l @(16,r5),r6 ; mov.l #00200000,r8 ; tst r8,r6 ;
         * bt 8C03780C (4) */
        SEG(0x8C0377E8u, 4);
        r[6] = mem_read32(r[5] + 16u);
        r[8] = 0x00200000u;
        left -= 4;
        if (r[8] & r[6]) {
            SETT(0);
            MS_CALL_DG(0x8C0377F0u, 0x8C037990u, 0x8C0377FAu, DG_TX, nj_tex_strips);
        }
        SETT(1);
        MS_CALL(0x8C03780Cu, 0x8C037C3Cu, 0x8C037816u);
    m_ret2:
        /* 0x8C0377FA / 0x8C037816 / 0x8C037836: bra 8C037854 ; mov r0,r14 (2) */
        SEG(pc, 2);
        r[14] = r[0];
        left -= 2;
        goto m_u;
    m_ret1:
        /* 0x8C037852: mov r0,r14 (1) */
        SEG(0x8C037852u, 1);
        r[14] = r[0];
        left -= 1;
    m_u:
        /* 0x8C037854: bsr 8C0376B0 ; nop (2) */
        SEG(0x8C037854u, 2);
        c->pr = 0x8C037858u;
        left -= 2;
        SEG(0x8C0376B0u, 9);
        MS_SUB(ms_s6b0(c, gen), 0x8C0376B0u, 9, 9u);
    m_tail:
        /* 0x8C037858: add #24,r2 ; dt r7 ; bt 8C03786C (3) */
        SEG(0x8C037858u, 3);
        r[2] += 24;
        r[7] -= 1;
        left -= 3;
        if (r[7] == 0) {
            SETT(1);
            /* 0x8C03786C: lds.l @r15+,pr ; rts ; nop (3) */
            SEG(0x8C03786Cu, 3);
            c->pr = mem_read32(r[15]);
            r[15] += 4;
            left -= 3;
            pc = c->pr;
            goto out;
        }
        SETT(0);
        /* 0x8C03785E: bra 8C0376DA ; nop (2) */
        SEG(0x8C03785Eu, 2);
        left -= 2;
        BACK(0x8C0376DAu, 0x8C03785Eu);
    }
out:
    G2_EXIT(G2_MESH);
#if DG_G2
dg_gone: /* a strip routine ran as a stage and left elsewhere: its state is published */
    if (DG_RET_TO_CALLER()) return;
    G2_CHAIN(c);
#endif
}

G2_STAGE_BLOCK(g2_mesh, G2_MESH) {
    DNX(DN(DN_MS_RUN);)
    if (LIKELY(ONEPASS_ON(ONEPASS_SETS) && !TEST_EXIT() && !(c->fpscr & (FPSCR_PR | FPSCR_SZ))) && LIKELY(ms_enter(c))) {
        if (G2_DG_RET(G2_MESH)) return;
        G2_CHAIN(c);
        return;
    }
    RECOMP_MUSTTAIL return g2_mesh_steps(c);
}

/* ==== Collision list walks (0x8C02D368 / 0x8C02D3B6) ========================
 *
 * Two loops of one function over a list of 24-byte records (link at +0 / +4,
 * box min x/y/z at +8 and radius at +20): skip records whose squared distance
 * to (fr8, fr9, fr10) in any axis exceeds radius + fr11 (each a running sum),
 * call the exact test 0x8C02D410 for the others (bsr: leaves, pr = the
 * continue point, which is an entry), stop when the record is past the
 * bound (fr7 / fr6) or the list ends, then the epilogue.
 *
 *   A 8C02D368  add #8,r12 ; fr0-fr2 = [r12+] ; fcmp/gt fr2,fr7 ; bf end   6
 *   B 8C02D3B6  ...                          fcmp/gt fr2,fr6 ; bt end      6
 *     +12  fr15 = [r12+] + fr11 ; fr0 = (fr0 - fr8)^2 ; fr0 > fr15 -> next 6
 *     +24  fr1 = (fr1 - fr9)^2 + fr0 ; fr1 > fr15 -> next                  5
 *     +34  fr2 = (fr2 - fr10)^2 + fr1 ; fr2 > fr15 -> next                 5
 *     +44  bsr 8C02D410 ; nop                                              2
 *   next   add #-24,r12 ; mov.l @(0|4,r12),r12 ; tst r12,r12 ; bf head    4
 *   A only 8C02D3A0  bra 8C02D3EE ; nop                                    2
 *   end    8C02D3EE  pop fr12-fr15, pr, r11-r14 ; r0 = [[8C02D40C]] ; rts 12
 *
 * No store: every taken backward branch calls idle_check.
 *
 * In closed form (game_native.h g_walkcf_on bit WCF_WALK; docs/design/natives.md, "The searches in closed form"): a run
 * that enters at a continue point (where the exact test returns, and where the generated blocks of a loop's first record
 * branch after a failed test) is answered by one host loop over the records and one write of what the walk leaves, the
 * branch and the epilogue, or the call's own two instructions, included; a run that enters at the epilogue is that write
 * alone. The conditions are those of the searches in game_native.c ("The searches in closed form") and one more: the
 * records lie at multiples of four (their floats are loaded into the FPU directly). A record costs 4 (the link) + 6 (the
 * head), then 0 (the bound), 6 (test 1 fails), 11 (test 2 fails) or 16 (test 3 fails, or all pass: the call). The float
 * state is not a formula: the same helpers on locals, in the same order, so the last record leaves fr0-fr2 and fr15 as the
 * walk does (which of them are still raw included). m = the non-zero links followed (the backward branches):
 *   the list's end: sum + 4 (loop A 2 more) + 12; T = 1
 *   the bound at record k: sum + 10 + 12; fr0-fr2 its raw floats; T = the compare (A 0, B 1)
 *                          both through the epilogue: fr12-fr15, pr and r11-r14 from the stack, r0, out at pr
 *   the exact test at record k: sum + 26 + 2; r12 = k + 24, fr0-fr2 the three sums, fr15 its radius + fr11, T = 0,
 *                          pr = the continue point, out at 0x8C02D410
 * and the idle detector as idle_after leaves it, its snapshot (m >= 5) holding branch j's r12 (the j-th record)
 * and T = 0. Every other register, the store count, stop and irq_dirty are untouched. The heads (re-entries
 * after a cut) make no attempt.
 *
 * How long a walk may be: as long as the slice, up to WK_LIMIT instructions (a list that never ends must not hold the
 * loop). The instructions are given to the loop in pieces, and where one is used up (WK_REFILL) the last four records move
 * to the other end of the array they are kept in: a long walk needs no more stack than a short one. */
#define WK_A     0x8C02D368u
#define WK_A_NX  0x8C02D398u
#define WK_B     0x8C02D3B6u
#define WK_B_NX  0x8C02D3E6u
#define WK_END   0x8C02D3EEu
#define WK_TEST  0x8C02D410u

static __attribute__((noinline)) void g2_walk_steps(Sh4 *restrict c) {
    const s32 left0 = c->slice_left;
    if (UNLIKELY(c->fpscr & (FPSCR_PR | FPSCR_SZ))) { g2_step(c); return; }
    s32 left = left0;
    u32 pc = c->pc;
    u32 *const r = c->r, *const fr = c->fr;
    int b;                                          /* second loop */
    u32 head, nx;
    DNX(u32 dn_nodes = 0, dn_back = 0; int dn_x = 0;
        if (g_dn_walk[3].cut_pc == pc && g_dn_walk[3].cut_ptr == r[12]) DN_W(3, DN_WEMID);
        else if (pc == WK_A_NX || pc == WK_B_NX) DN_W(3, DN_WERES);
        else if (pc == WK_END) DN_W(3, DN_WENEXT);)
    switch (pc) {
    case WK_A_NX: b = 0; goto next;
    case WK_B_NX: b = 1; goto next;
    case WK_END: goto end;
    case WK_B: b = 1; break;
    default: b = 0; break;
    }
    for (;;) {
        head = b ? WK_B : WK_A;
        nx = b ? WK_B_NX : WK_A_NX;
        SEG(head, 6);
        DNX(dn_nodes++;)
        r[12] += 8;
        fr[0] = mem_read32(r[12]);
        r[12] += 4;
        fr[1] = mem_read32(r[12]);
        r[12] += 4;
        fr[2] = mem_read32(r[12]);
        r[12] += 4;
        left -= 6;
        {
            const int t = b ? u2f(fr[6]) > u2f(fr[2]) : u2f(fr[7]) > u2f(fr[2]);
            SETT(t);
            if (b ? t : !t) goto end;
        }
        SEG(head + 12u, 6);
        fr[15] = mem_read32(r[12]);
        r[12] += 4;
        fr[15] = f2u(g2_fadd(u2f(fr[15]), u2f(fr[11])));
        fr[0] = f2u(g2_fsub(u2f(fr[0]), u2f(fr[8])));
        fr[0] = f2u(g2_fmul(u2f(fr[0]), u2f(fr[0])));
        left -= 6;
        if (u2f(fr[0]) > u2f(fr[15])) { SETT(1); goto next; }
        SETT(0);
        SEG(head + 24u, 5);
        fr[1] = f2u(g2_fsub(u2f(fr[1]), u2f(fr[9])));
        fr[1] = f2u(g2_fmul(u2f(fr[1]), u2f(fr[1])));
        fr[1] = f2u(g2_fadd(u2f(fr[1]), u2f(fr[0])));
        left -= 5;
        if (u2f(fr[1]) > u2f(fr[15])) { SETT(1); goto next; }
        SETT(0);
        SEG(head + 34u, 5);
        fr[2] = f2u(g2_fsub(u2f(fr[2]), u2f(fr[10])));
        fr[2] = f2u(g2_fmul(u2f(fr[2]), u2f(fr[2])));
        fr[2] = f2u(g2_fadd(u2f(fr[2]), u2f(fr[1])));
        left -= 5;
        if (u2f(fr[2]) > u2f(fr[15])) { SETT(1); goto next; }
        SETT(0);
        /* bsr 8C02D410 ; nop (2): leave to the exact test */
        SEG(head + 44u, 2);
        c->pr = nx;
        left -= 2;
        pc = 0x8C02D410u;
        DNX(dn_x = 1;)
        goto out;
    next:
        head = b ? WK_B : WK_A;
        nx = b ? WK_B_NX : WK_A_NX;
        /* add #-24,r12 ; mov.l @(0|4,r12),r12 ; tst r12,r12 ; bf head (4) */
        SEG(nx, 4);
        r[12] -= 24;
        r[12] = mem_read32(r[12] + (b ? 4u : 0u));
        left -= 4;
        if (r[12] == 0) {
            SETT(1);
            if (!b) {
                /* 0x8C02D3A0: bra 8C02D3EE ; nop (2) */
                SEG(0x8C02D3A0u, 2);
                left -= 2;
            }
            goto end;
        }
        SETT(0);
        DNX(DN_BACK(3, dn_back, c, head);)
        BACK(head, nx + 6u);
    }
end:
    /* 0x8C02D3EE: fmov.s @r15+,fr12-fr15 ; lds.l @r15+,pr ; mov.l @r15+,r11-r14 ;
     * mov.l #8C02D54C,r0 ; rts ; mov.l @r0,r0 (12) */
    SEG(WK_END, 12);
    for (int i = 12; i <= 15; i++) { fr[i] = mem_read32(r[15]); r[15] += 4; }
    c->pr = mem_read32(r[15]);
    r[15] += 4;
    for (int i = 11; i <= 14; i++) { r[i] = mem_read32(r[15]); r[15] += 4; }
    r[0] = 0x8C02D54Cu;
    pc = c->pr;
    r[0] = mem_read32(r[0]);
    left -= 12;
    DNX(dn_x = 2;)
out:
    DNX(dn_walk_exit(3, c, pc, r[12], dn_nodes, dn_x, left0 - left);)
    WCX(wcf_fam(WCF_W_WALK, left0 - left);)
    G2_EXIT(G2_WALK);
}

#ifndef __3DS__
/* SA_DN_STATS (host): a run answered in closed form, counted as the walk itself counts one. p0: r12 before it. */
static inline void wk_dn(const Sh4 *c, u32 p0, u32 to, u32 m, int x, s32 cost) {
    if (g_dn_walk[3].cut_pc == c->pc && g_dn_walk[3].cut_ptr == p0) DN_W(3, DN_WEMID);
    else if (c->pc == WK_END) DN_W(3, DN_WENEXT);
    else DN_W(3, DN_WERES);
    if (m) { DN_W(3, DN_WFB); DN_W(3, DN_WFBRESET); DN_WADD(3, DN_WBACK, m); }
    dn_walk_exit(3, c, to, c->r[12], m, x == 2 ? 1 : 2, cost);
}
#endif

/* A record's offset in its mirror, rotated by two: at most WK_TOP when the record is aligned and all inside (one compare). */
#define WK_ROT(o) ((o) >> 2 | (o) << 30)
#define WK_TOP ((RAM_SIZE - 24u) >> 2)
typedef f32 __attribute__((may_alias)) WkF32;
#define WK_F(p) (*(const WkF32 *)(p))
typedef struct __attribute__((may_alias)) WkW3 { u32 w[3]; } WkW3;
typedef struct __attribute__((may_alias)) WkW4 { u32 w[4]; } WkW4;

/* 0x8C02D3EE: fmov.s @r15+,fr12-fr15 ; lds.l @r15+,pr ; mov.l @r15+,r11-r14 ; mov.l #8C02D54C,r0 ; rts ; mov.l @r0,r0 (12),
 * the PC and the charge left to the caller. wk_stack: the nine words lie in main RAM at a multiple of four. */
#define wk_stack(sp) LIKELY(MEM_RAM(sp) && WK_ROT((sp) & (RAM_SIZE - 1u)) <= ((RAM_SIZE - 36u) >> 2))
static inline __attribute__((always_inline)) void wk_epilogue(Sh4 *restrict c) {
    const u32 *const s = (const u32 *)__builtin_assume_aligned(MEM_RAM_PTR(c->r[15]), 4);
    *(WkW4 *)&c->fr[12] = *(const WkW4 *)s;
    c->pr = wcf_rd((const u8 *)(s + 4));
    c->r[15] += 36u;
    DNX(const u32 r13 = c->r[13];)
    *(WkW4 *)&c->r[11] = *(const WkW4 *)(s + 5);
    DNX(if (WCF_PLANT(5)) c->r[13] = r13;)
    c->r[0] = wcf_rd(g_ram_arr + 0x02D54Cu);
}

/* The most instructions of a walk, 65,536: up to WCF_MAX records, as many as the other searches take, when each costs the least,
 * 16, and fewer when more of its tests are made. And those given to the loop at a time: a piece. Its records' addresses go to
 * the stack from the top down, next to the caller's frame. The detector's snapshot needs one of the last WK_KEPT. */
#define WK_LIMIT (16 * (s32)WCF_MAX)
#define WK_PIECE (16 * 128)
#define WK_KEPT 4
_Static_assert(WK_PIECE >= 26 * 2 * WK_KEPT, "a used-up piece has moved on by more than the records kept (26 instructions at most each)");
/* The compiler charges where the walk does (no older budget kept beside the new one). */
#define WK_KEEP(x) __asm__("" : "+r"(x))

/* The piece is used up (left < 0 right after a record's first charge): the next one, or no_slice when the limit is reached. */
#define WK_REFILL() do { \
    const s32 n_ = rest < WK_PIECE ? rest : WK_PIECE; \
    left += n_; \
    rest -= n_; \
    if (left < 0) goto no_slice; \
    moved += (u32)(top - w) - WK_KEPT; \
    memcpy(top - WK_KEPT, w + WCF_PLANT(6), 4 * WK_KEPT); \
    w = top - WK_KEPT; \
} while (0)

/* The loop over the records from rec on (OFF the link's place, LEAVE the head's way out: test T = fr7 or fr6 > z). It goes
 * to outside (rec is no record the plain loads cover: 0 is the list's end), bound, no_slice or, all three tests passed, on. */
#define WK_RECORDS(OFF, LEAVE) \
    for (;;) { \
        const u32 o = rec - base; \
        if (UNLIKELY(WK_ROT(o) > WK_TOP)) { WCF_LEAVE(); goto outside; } \
        q = h + o; \
        *--w = rec; \
        /* head: r12 += 8 ; fr0, fr1, fr2 = [r12+] ; fcmp/gt fr2,fr7 (A: leave when clear) or fr2,fr6 (B: when set) */ \
        z = WK_F(q + 16); \
        if (UNLIKELY(LEAVE)) { WCF_LEAVE(); goto bound; } \
        left -= 16; /* the link, the head and test 1 */ \
        if (UNLIKELY(left < 0)) { WCF_LEAVE(); WK_REFILL(); } \
        WK_KEEP(left); \
        /* +12: fr15 = [r12+] + fr11 ; fr0 = (fr0 - fr8)^2 ; fr0 > fr15: the next record */ \
        reach = g2_fadd(WK_F(q + 20), mg); \
        d0 = g2_fsub(WK_F(q + 8), qx); \
        d0 = g2_fmul(d0, d0); \
        rec = wcf_rd(q + (OFF)); \
        if (LIKELY(d0 > reach)) continue; \
        /* +24: fr1 = (fr1 - fr9)^2 + fr0 */ \
        d1 = g2_fsub(WK_F(q + 12), qy); \
        d1 = g2_fmul(d1, d1); \
        d1 = g2_fadd(d1, d0); \
        left -= 5; \
        WK_KEEP(left); \
        if (d1 > reach) continue; \
        /* +34: fr2 = (fr2 - fr10)^2 + fr1 */ \
        d2 = g2_fsub(z, qz); \
        d2 = g2_fmul(d2, d2); \
        d2 = g2_fadd(d2, d1); \
        left -= 5; \
        WK_KEEP(left); \
        if (!(d2 > reach)) break; \
    }

/* From a continue point (nothing written before every test has passed). */
static __attribute__((noinline)) void g2_walk_closed(Sh4 *restrict c) {
    u32 *const r = c->r, *const fr = c->fr;
    const u32 pc = c->pc;
    const int b = pc == WK_B_NX;            /* loop B */
    int why = WCF_D_MEMORY;
    if (UNLIKELY(!b && pc != WK_A_NX)) { WCX(wcf_noatt(WCF_W_WALK, pc == WK_B)); goto steps; }
    WCF_ENTRY();
    {
        const u8 *const h = g_ram_arr, *q = h;
        const u32 at = r[12] - 24u, base = at & 0xFF000000u;    /* the record just left */
        const f32 qx = u2f(fr[8]), qy = u2f(fr[9]), qz = u2f(fr[10]), mg = u2f(fr[11]);
        const s32 limit = c->slice_left < WK_LIMIT && !WCF_PLANT(1) ? c->slice_left : WK_LIMIT;
        s32 left = limit < WK_PIECE ? limit : WK_PIECE, rest = limit - left;    /* of the piece; not given yet */
        u32 seen[WK_PIECE / 16 + WK_KEPT], *const top = seen + WK_PIECE / 16 + WK_KEPT;
        u32 *w = top, moved = 0, rec;           /* the records, one a backward branch; those no longer in the array */
        f32 z, reach, d0, d1, d2;
        int x, t;                               /* the ending: 0 the list's end, 1 the bound, 2 the exact test; T there */
        if (UNLIKELY(!ram_in(at, 8))) goto decline;
        if (b) {
            const f32 lim = u2f(fr[6]);
            rec = wcf_rd(h + (at - base) + 4u);
            WK_RECORDS(4u, lim > z)
        } else {
            const f32 lim = u2f(fr[7]);
            rec = wcf_rd(h + (at - base));
            WK_RECORDS(0u, !(lim > z))
        }
        left -= 2;                              /* bsr 8C02D410 ; nop */
        x = 2;
        t = 0;
        goto fits;
    no_slice:
        why = limit < c->slice_left ? WCF_D_CAP : WCF_D_SLICE;
        goto decline;
    bound:
        left -= 10 + 12;
        x = 1;
        t = b;
        goto stack;
    outside:
        if (UNLIKELY(rec)) goto decline;
        left -= b ? 4 + 12 : 4 + 2 + 12;
        x = 0;
        t = 1;
    stack:
        if (UNLIKELY(!wk_stack(r[15]))) goto decline;
        d0 = d1 = d2 = reach = 0.0f;            /* (not this ending's) */
    fits:;
        const s32 cost = limit - rest - left + WCF_PLANT(3);    /* (the ending's own may lie past the piece) */
        if (NOFIT(c->slice_left < cost) && !WCF_PLANT(1)) { why = WCF_D_SLICE; goto decline; }
        const u32 m = moved + (u32)(top - w);
        if (LIKELY(m)) {
            why = WCF_D_DETECTOR;
            if (UNLIKELY(!idle_resets(c, pc - (WK_A_NX - WK_A)))) goto decline;     /* the loop's head */
        }
        WCF_REF(cost);
        DNX(const u32 dn_p0 = r[12];)
        if (x == 2) {
            fr[0] = f2u(d0);
            fr[1] = f2u(d1);
            fr[2] = f2u(d2);
            if (!WCF_PLANT(4)) fr[15] = f2u(reach);
        } else if (x == 1) *(WkW3 *)fr = *(const WkW3 *)__builtin_assume_aligned(q + 8, 4);
        else if (m) {                           /* the list's end: what the last record's tests left */
            reach = g2_fadd(WK_F(q + 20), mg);
            d0 = g2_fsub(WK_F(q + 8), qx);
            d0 = g2_fmul(d0, d0);
            d1 = WK_F(q + 12);
            d2 = WK_F(q + 16);
            if (!(d0 > reach)) {
                d1 = g2_fsub(d1, qy);
                d1 = g2_fmul(d1, d1);
                d1 = g2_fadd(d1, d0);
                if (!(d1 > reach)) {
                    d2 = g2_fsub(d2, qz);
                    d2 = g2_fmul(d2, d2);
                    d2 = g2_fadd(d2, d1);
                }
            }
            fr[0] = f2u(d0);
            fr[1] = f2u(d1);
            fr[2] = f2u(d2);
        }
        if (LIKELY(m)) {
            const u32 j = idle_after(c, pc - (WK_A_NX - WK_A), m);
            if (j) {                            /* the snapshot of branch j: r12 = the j-th record, T = 0 */
                c->idle_snap[12] = w[m - j] ^ (u32)WCF_PLANT(2);
                c->idle_snap[16] &= ~1u;
            }
        }
        SET_T(c, t);
        if (x == 2) {
            r[12] = (u32)(q - h) + base + 24u;
            c->pr = pc;                         /* the continue point */
        } else wk_epilogue(c);
        DNX(wk_dn(c, dn_p0, x == 2 ? WK_TEST : c->pr, m, x, cost);)
        WCX(wcf_answer(WCF_W_WALK, b, WCF_CELL(WCF_W_WALK, b, x, m), m, cost); wcf_fam(WCF_W_WALK, cost);)
        WCF_CMP(WCF_W_WALK, WCF_CELL(WCF_W_WALK, b, x, m), x == 2 ? WK_TEST : c->pr, c->slice_left - cost, cost);
        c->slice_left -= cost;
        NATIVE_INSNS(c, cost);
        G2_STAT(G2_WALK, cost);
        if (x == 2) G2_CHAIN_AT(c, WK_TEST);
        c->pc = c->pr;
        G2_CHAIN(c);
    }
decline:
    WCF_DECL(WCF_W_WALK, b, why);
steps:;
    RECOMP_MUSTTAIL return g2_walk_steps(c);
}

G2_BLOCK(g2_walk, G2_WALK) {
    WCX(const int b = c->pc == WK_B_NX || c->pc == WK_B;)
    if (UNLIKELY(c->fpscr & (FPSCR_PR | FPSCR_SZ))) goto steps;
    WCX(wcf_run(WCF_W_WALK, b));
    if (UNLIKELY(!(g_walkcf_on & WCF_WALK) || !WCF_ALLOWED || TEST_EXIT())) {
        WCX(wcf_decline(WCF_W_WALK, b, WCF_D_SWITCH, c, NULL));
        goto steps;
    }
    if (c->pc != WK_END) RECOMP_MUSTTAIL return g2_walk_closed(c);
    if (UNLIKELY(NOFIT(c->slice_left < 12) || !wk_stack(c->r[15]))) { WCX(wcf_noatt(WCF_W_WALK, 0)); goto steps; }
    WCF_REF(12);                            /* the epilogue alone */
    DNX(const u32 dn_p0 = c->r[12];)
    wk_epilogue(c);
    DNX(wk_dn(c, dn_p0, c->pr, 0, 1, 12);)
    WCX(wcf_noatt(WCF_W_WALK, 0); wcf_fam(WCF_W_WALK, 12);)
    WCF_CMP(WCF_W_WALK, WCF_CELL(WCF_W_WALK, 0, 1, 0), c->pr, c->slice_left - 12, 12);
    c->pc = c->pr;
    c->slice_left -= 12;
    NATIVE_INSNS(c, 12);
    G2_STAT(G2_WALK, 12);
    G2_CHAIN(c);
steps:;
    RECOMP_MUSTTAIL return g2_walk_steps(c);
}

/* ==== Ninja model draw entries (0x8C03700C / 0x8C037098 / 0x8C037108) =======
 *
 * The three entries of the basic-model module around the native transform,
 * lighting and mesh blocks: visibility flag at 0x8C754E08, the sphere cull
 * 0x8C03718C (bsr, inline; T = 1 culled, else it fills the per-model state at
 * gbr+28..52), saving r8-r14 / fr12-fr15 / pr below 0x8C8FFE8C, then
 * bsr transform (0x8C037294), bsr lighting (0x8C037350, skipped without
 * vertices), bsr mesh (0x8C0376D0) and the restore. Entry A also saves and
 * restores the Kamui context around its draw (jsr 0x8C605CEC / 0x8C605D4A),
 * entries A and B end with the parameter-word helper 0x8C036FFC (inline;
 * B reaches it with a backward bra). These are the native exits and return
 * entries. The code is mostly saves, restores and the cull's float tests, so
 * it runs on the sh4_ops.h handlers with their opcodes (pc-relative loads are
 * the hashed literals), one segment per basic block. */

/* Exit after a store-op at the n-th instruction of a path (n run so far, next
 * instruction at npc), for paths that are not one address range. */
#define ST_CHK_N(npc, n) do { if (STOP_NOW()) { left -= (s32)(n); pc = (npc); goto out; } } while (0)

/* The cull 0x8C03718C, at its entry with pr set. Returns 0 after its rts
 * (*ppc = pr, T = 1: culled), 1 if it left at *ppc. */
static int md_cull(Sh4 *restrict c, s32 *pleft, u32 *ppc, u32 gen) {
    s32 left = *pleft;
    u32 pc;
    u32 *const r = c->r;
    /* 0x8C03718C (14) */
    SEG(0x8C03718Cu, 14);
    op_mov_imm(c, 0xE018);
    op_add(c, 0x304C);
    op_fmov_inc(c, 0xF009);
    op_fmov_inc(c, 0xF109);
    op_fmov_inc(c, 0xF209);
    op_fldi1(c, 0xF39D);
    op_ftrv(c, 0xF1FD);
    op_fmov_inc(c, 0xF309);
    op_movl_gbrld(c, 0xC604);
    op_lds_fpul(c, 0x405A);
    op_fsts(c, 0xF40D);
    op_fsub(c, 0xF431);
    op_fcmpgt(c, 0xF245);
    left -= 14;
    if (!T_IS(c)) goto culled;                      /* bf 8C037208 */
    /* 0x8C0371A8 (5) */
    SEG(0x8C0371A8u, 5);
    r[1] = 0x8C88F554u;
    op_fmov_ld(c, 0xF418);
    op_fadd(c, 0xF430);
    op_fcmpgt(c, 0xF245);
    left -= 5;
    if (T_IS(c)) goto culled;                       /* bt 8C037208 */
    /* 0x8C0371B2 (18) */
    SEG(0x8C0371B2u, 18);
    op_fldi1(c, 0xF59D);
    op_fadd(c, 0xF230);
    op_fdiv(c, 0xF523);
    op_movl_gbrld(c, 0xC602);
    op_lds_fpul(c, 0x405A);
    op_fsts(c, 0xF40D);
    op_fmov(c, 0xF64C);
    r[3] = 0x8C88F540u;
    op_fmov_inc(c, 0xF839);
    r[1] = 0x8C88F530u;
    op_fmov_inc(c, 0xF419);
    op_fmul(c, 0xF652);
    op_fmov(c, 0xFB0C);
    op_fadd(c, 0xF030);
    op_fmul(c, 0xF062);
    op_fadd(c, 0xF040);
    op_fcmpgt(c, 0xF085);
    left -= 18;
    if (!T_IS(c)) goto culled;                      /* bf 8C037208 */
    /* 0x8C0371D6 (7) */
    SEG(0x8C0371D6u, 7);
    op_fmov_inc(c, 0xF939);
    op_fmov_inc(c, 0xF839);
    op_fsub(c, 0xFB31);
    op_fmul(c, 0xFB62);
    op_fadd(c, 0xFB40);
    op_fcmpgt(c, 0xFB85);
    left -= 7;
    if (T_IS(c)) goto culled;                       /* bt 8C037208 */
    /* 0x8C0371E4 (12) */
    SEG(0x8C0371E4u, 12);
    op_movl_gbrld(c, 0xC603);
    op_lds_fpul(c, 0x405A);
    op_fsts(c, 0xF70D);
    op_fmul(c, 0xF742);
    op_fmov_inc(c, 0xF419);
    op_fmul(c, 0xF752);
    op_fmov(c, 0xFB1C);
    op_fadd(c, 0xF130);
    op_fmul(c, 0xF172);
    op_fadd(c, 0xF140);
    op_fcmpgt(c, 0xF195);
    left -= 12;
    if (!T_IS(c)) goto culled;                      /* bf 8C037208 */
    /* 0x8C0371FC (6) */
    SEG(0x8C0371FCu, 6);
    op_fmov_inc(c, 0xF939);
    op_fsub(c, 0xFB31);
    op_fmul(c, 0xFB62);
    op_fadd(c, 0xFB40);
    op_fcmpgt(c, 0xFB85);
    left -= 6;
    if (!T_IS(c)) goto visible;                     /* bf 8C037218 */
culled:
    /* 0x8C037208: rts ; sett (2) */
    SEG(0x8C037208u, 2);
    c->sr |= SR_T;
    left -= 2;
    goto done;
visible:
    /* 0x8C037218: mov #0,r0 ; r2 = 8C88F56C ; mov.l @r2,r6 ; r3 = 4 ; tst r3,r6 ;
     * bt 8C037226 (6) */
    SEG(0x8C037218u, 6);
    op_mov_imm(c, 0xE000);
    r[2] = 0x8C88F56Cu;
    op_movl_ld(c, 0x6622);
    r[3] = 0x00000004u;
    op_tst(c, 0x2638);
    left -= 6;
    if (!T_IS(c)) {
        SEG(0x8C037224u, 1);                        /* mov #1,r0 */
        op_mov_imm(c, 0xE001);
        left -= 1;
    }
    /* 0x8C037226 (11): gbr+28/32/36 ; bt 8C03723E */
    SEG(0x8C037226u, 11);
    op_movl_gbrst(c, 0xC207); ST_CHK(0x8C037226u);
    r[0] = 0x8C88F5A0u;
    op_movl_ld(c, 0x6002);
    op_movl_gbrst(c, 0xC208); ST_CHK(0x8C03722Cu);
    r[0] = 0x8C88F5A4u;
    op_movl_ld(c, 0x6002);
    op_movl_gbrst(c, 0xC209); ST_CHK(0x8C037232u);
    op_mov_imm(c, 0xE000);
    r[3] = 0x00000020u;
    op_tst(c, 0x2638);
    left -= 11;
    if (!T_IS(c)) {
        SEG(0x8C03723Cu, 1);                        /* mov #-1,r0 */
        op_mov_imm(c, 0xE0FF);
        left -= 1;
    }
    /* 0x8C03723E: r3 = 0x10 ; tst r3,r6 ; bt 8C037246 (3) */
    SEG(0x8C03723Eu, 3);
    r[3] = 0x00000010u;
    op_tst(c, 0x2638);
    left -= 3;
    if (!T_IS(c)) {
        SEG(0x8C037244u, 1);                        /* mov #1,r0 */
        op_mov_imm(c, 0xE001);
        left -= 1;
    }
    /* 0x8C037246 (17): gbr+40, first material into gbr+52 and its flags ;
     * bt 8C037270 */
    SEG(0x8C037246u, 17);
    op_movl_gbrst(c, 0xC20A); ST_CHK(0x8C037246u);
    op_movl_displd(c, 0x5243);
    op_movl_displd(c, 0x5344);
    op_movw_r0disp_ld(c, 0x8520);
    r[6] = 0x00003FFFu;                             /* mov.w #3FFF,r6 */
    op_and(c, 0x2069);
    op_mov_imm(c, 0xE514);
    op_muluw(c, 0x250E);
    op_sts_macl(c, 0x051A);
    op_add(c, 0x353C);
    op_mov(c, 0x6053);
    op_movl_gbrst(c, 0xC20D); ST_CHK(0x8C03725Cu);
    op_movl_displd(c, 0x5054);
    r[1] = 0x8C8FFE1Cu;
    op_movl_inc(c, 0x6616);
    op_tst(c, 0x2668);
    left -= 17;
    if (!T_IS(c)) {
        /* 0x8C037268: mov.l @r1+,r6 ; and r6,r0 ; mov.l @r1+,r6 ; or r6,r0 (4) */
        SEG(0x8C037268u, 4);
        op_movl_inc(c, 0x6616);
        op_and(c, 0x2069);
        op_movl_inc(c, 0x6616);
        op_or(c, 0x206B);
        left -= 4;
    }
    /* 0x8C037270: mov.l r0,@(44,gbr) ; rts ; clrt (3) */
    SEG(0x8C037270u, 3);
    op_movl_gbrst(c, 0xC20B); ST_CHK(0x8C037270u);
    c->sr &= ~SR_T;
    left -= 3;
done:
    *ppc = c->pr;
    *pleft = left;
    return 0;
out:
    *ppc = pc;
    *pleft = left;
    return 1;
}

/* Save r8-r14, fr12-fr15 and pr below 0x8C8FFE8C, then bsr transform with
 * mov #0,r13 in the slot (15, from `start`); leaves to the transform (or calls
 * it as a stage and goes on at `label`, drawglue.h). */
#define MD_SAVE(start, ret, label) do { \
    SEG((start), 15); \
    r[0] = 0x8C8FFE8Cu; \
    op_stsl_pr(c, 0x4022); ST_CHK((start) + 2u); \
    op_fmov_dec(c, 0xF0FB); ST_CHK((start) + 4u); \
    op_fmov_dec(c, 0xF0EB); ST_CHK((start) + 6u); \
    op_fmov_dec(c, 0xF0DB); ST_CHK((start) + 8u); \
    op_fmov_dec(c, 0xF0CB); ST_CHK((start) + 10u); \
    op_movl_dec(c, 0x20E6); ST_CHK((start) + 12u); \
    op_movl_dec(c, 0x20D6); ST_CHK((start) + 14u); \
    op_movl_dec(c, 0x20C6); ST_CHK((start) + 16u); \
    op_movl_dec(c, 0x20B6); ST_CHK((start) + 18u); \
    op_movl_dec(c, 0x20A6); ST_CHK((start) + 20u); \
    op_movl_dec(c, 0x2096); ST_CHK((start) + 22u); \
    op_movl_dec(c, 0x2086); ST_CHK((start) + 24u); \
    c->pr = (ret); \
    op_mov_imm(c, 0xED00); \
    left -= 15; \
    pc = 0x8C037294u; \
    DG_STAGE(DG_TR, nj_transform, (ret), label, G2_MODEL, WH_F_G2_MODEL); \
} while (0)
/* Restore from 0x8C8FFE5C (13 instructions from `start`). */
#define MD_RESTORE(start) do { \
    r[0] = 0x8C8FFE5Cu; \
    op_movl_inc(c, 0x6806); op_movl_inc(c, 0x6906); op_movl_inc(c, 0x6A06); op_movl_inc(c, 0x6B06); \
    op_movl_inc(c, 0x6C06); op_movl_inc(c, 0x6D06); op_movl_inc(c, 0x6E06); \
    op_fmov_inc(c, 0xFC09); op_fmov_inc(c, 0xFD09); op_fmov_inc(c, 0xFE09); op_fmov_inc(c, 0xFF09); \
    op_ldsl_pr(c, 0x4026); \
} while (0)
/* The parameter-word helper 0x8C036FFC (5) with pr set; then pc = pr. */
#define MD_HELPER() do { \
    SEG(0x8C036FFCu, 5); \
    r[1] = 0x8C890044u; \
    op_movl_displd(c, 0x5012); \
    op_or_imm(c, 0xCBC0); \
    op_movl_dispst(c, 0x1102); ST_CHK_SLOT(0x8C037004u, c->pr); \
    left -= 5; \
    pc = c->pr; \
    goto out; \
} while (0)
/* Visibility flag (4); if set (non-zero): rts ; nop (2) at start + 8. */
#define MD_FLAG(start) do { \
    SEG((start), 4); \
    r[0] = 0x8C754E08u; \
    op_movl_ld(c, 0x6002); \
    op_tst(c, 0x2008); \
    left -= 4; \
    if (!T_IS(c)) { SEG((start) + 8u, 2); left -= 2; pc = c->pr; goto out; } \
} while (0)

/* The entries step by step, from any of their PCs. */
static __attribute__((noinline)) void g2_model_steps(Sh4 *restrict c) {
    s32 left0 = c->slice_left;
    if (UNLIKELY(c->fpscr & (FPSCR_PR | FPSCR_SZ))) { g2_step(c); return; }
    s32 left = left0;
    u32 pc = c->pc;
    u32 *const r = c->r;
    const u32 gen = c->code_gen;

    switch (pc) {
    case 0x8C03700Cu: goto a_entry;
    case 0x8C037048u: goto a_tr;
    case 0x8C037052u: goto a_lt;
    case 0x8C03705Au: goto a_ks;
    case 0x8C037060u: goto a_mesh;
    case 0x8C037064u: goto a_help;
    case 0x8C03706Au: goto a_rest;
    case 0x8C037098u: goto b_entry;
    case 0x8C0370D4u: goto b_tr;
    case 0x8C0370DEu: goto b_lt;
    case 0x8C0370E2u: goto b_rest;
    case 0x8C037108u: goto c_entry;
    case 0x8C037126u: goto c_tr;
    case 0x8C03715Au: goto c_lt;
    case 0x8C03715Eu: goto c_rest;
    default: goto out;
    }

a_entry: /* 0x8C03700C */
    MD_FLAG(0x8C03700Cu);
    /* 0x8C03701C: sts pr,r7 ; bsr 8C03718C ; nop (3) */
    SEG(0x8C03701Cu, 3);
    op_sts_pr(c, 0x072A);
    c->pr = 0x8C037022u;
    left -= 3;
    if (md_cull(c, &left, &pc, gen)) goto out;
    /* 0x8C037022: lds r7,pr ; bf 8C03702A (2) */
    SEG(0x8C037022u, 2);
    op_lds_pr(c, 0x472A);
    left -= 2;
    if (T_IS(c)) { SEG(0x8C037026u, 2); left -= 2; pc = c->pr; goto out; }
    MD_SAVE(0x8C03702Au, 0x8C037048u, a_tr);
a_tr: /* 0x8C037048: mov.l @(8,r4),r0 ; cmp/ge r0,r13 ; bt 8C03706A (3) */
    SEG(0x8C037048u, 3);
    op_movl_displd(c, 0x5042);
    op_cmpge(c, 0x3D03);
    left -= 3;
    if (T_IS(c)) goto a_rest;
    /* 0x8C03704E: bsr 8C037350 ; nop (2) */
    SEG(0x8C03704Eu, 2);
    c->pr = 0x8C037052u;
    left -= 2;
    pc = 0x8C037350u;
    DG_STAGE(DG_LT, nj_light, 0x8C037052u, a_lt, G2_MODEL, WH_F_G2_MODEL);
a_lt: /* 0x8C037052: mov r4,r14 ; mov.l #8C605CEC,r0 ; jsr @r0 ; nop (4) */
    SEG(0x8C037052u, 4);
    op_mov(c, 0x6E43);
    r[0] = 0x8C605CECu;
    c->pr = 0x8C03705Au;
    left -= 4;
    pc = 0x8C605CECu;
    DG_STAGE(DG_KS, g2_kctx, 0x8C03705Au, a_ks, G2_MODEL, WH_F_G2_MODEL);
a_ks: /* 0x8C03705A: mov r14,r4 ; bsr 8C0376D0 ; nop (3) */
    SEG(0x8C03705Au, 3);
    op_mov(c, 0x64E3);
    c->pr = 0x8C037060u;
    left -= 3;
    pc = 0x8C0376D0u;
    DG_STAGE(DG_MESH, g2_mesh, 0x8C037060u, a_mesh, G2_MODEL, WH_F_G2_MODEL);
a_mesh: /* 0x8C037060: bsr 8C036FFC ; nop (2), the helper returns to 0x8C037064 */
    SEG(0x8C037060u, 2);
    c->pr = 0x8C037064u;
    left -= 2;
    SEG(0x8C036FFCu, 5);
    r[1] = 0x8C890044u;
    op_movl_displd(c, 0x5012);
    op_or_imm(c, 0xCBC0);
    op_movl_dispst(c, 0x1102); ST_CHK_SLOT(0x8C037004u, c->pr);
    left -= 5;
a_help: /* 0x8C037064: mov.l #8C605D4A,r0 ; jsr @r0 ; nop (3) */
    SEG(0x8C037064u, 3);
    r[0] = 0x8C605D4Au;
    c->pr = 0x8C03706Au;
    left -= 3;
    pc = 0x8C605D4Au;
    DG_STAGE(DG_KR, g2_kctx, 0x8C03706Au, a_rest, G2_MODEL, WH_F_G2_MODEL);
a_rest: /* 0x8C03706A: restore ; rts ; nop (15) */
    SEG(0x8C03706Au, 15);
    MD_RESTORE();
    left -= 15;
    pc = c->pr;
    goto out;

b_entry: /* 0x8C037098 */
    MD_FLAG(0x8C037098u);
    /* 0x8C0370A8: sts pr,r7 ; bsr 8C03718C ; nop (3) */
    SEG(0x8C0370A8u, 3);
    op_sts_pr(c, 0x072A);
    c->pr = 0x8C0370AEu;
    left -= 3;
    if (md_cull(c, &left, &pc, gen)) goto out;
    /* 0x8C0370AE: lds r7,pr ; bf 8C0370B6 (2) */
    SEG(0x8C0370AEu, 2);
    op_lds_pr(c, 0x472A);
    left -= 2;
    if (T_IS(c)) { SEG(0x8C0370B2u, 2); left -= 2; pc = c->pr; goto out; }
    MD_SAVE(0x8C0370B6u, 0x8C0370D4u, b_tr);
b_tr: /* 0x8C0370D4: mov.l @(8,r4),r0 ; cmp/ge r0,r13 ; bt 8C0370E2 (3) */
    SEG(0x8C0370D4u, 3);
    op_movl_displd(c, 0x5042);
    op_cmpge(c, 0x3D03);
    left -= 3;
    if (T_IS(c)) goto b_rest;
    /* 0x8C0370DA: bsr 8C037350 ; nop (2) */
    SEG(0x8C0370DAu, 2);
    c->pr = 0x8C0370DEu;
    left -= 2;
    pc = 0x8C037350u;
    DG_STAGE(DG_LT, nj_light, 0x8C0370DEu, b_lt, G2_MODEL, WH_F_G2_MODEL);
b_lt: /* 0x8C0370DE: bsr 8C0376D0 ; nop (2) */
    SEG(0x8C0370DEu, 2);
    c->pr = 0x8C0370E2u;
    left -= 2;
    pc = 0x8C0376D0u;
    DG_STAGE(DG_MESH, g2_mesh, 0x8C0370E2u, b_rest, G2_MODEL, WH_F_G2_MODEL);
b_rest: /* 0x8C0370E2: restore ; bra 8C036FFC ; nop (15), then the helper */
    SEG(0x8C0370E2u, 15);
    MD_RESTORE();
    left -= 15;
    BACK(0x8C036FFCu, 0x8C0370FCu);
    MD_HELPER();

c_entry: /* 0x8C037108: save ; bsr transform */
    MD_SAVE(0x8C037108u, 0x8C037126u, c_tr);
c_tr: /* 0x8C037126: mov.l @(8,r4),r0 ; cmp/ge r0,r13 ; bt 8C03715E (3) */
    SEG(0x8C037126u, 3);
    op_movl_displd(c, 0x5042);
    op_cmpge(c, 0x3D03);
    left -= 3;
    if (T_IS(c)) goto c_rest;
    /* 0x8C03712C (16): first material into gbr+52, flags ; bt 8C037154 */
    SEG(0x8C03712Cu, 16);
    op_movl_displd(c, 0x5243);
    op_movl_displd(c, 0x5344);
    op_movw_r0disp_ld(c, 0x8520);
    r[6] = 0x00003FFFu;                             /* mov.w #3FFF,r6 */
    op_and(c, 0x2069);
    op_mov_imm(c, 0xE514);
    op_muluw(c, 0x250E);
    op_sts_macl(c, 0x051A);
    op_add(c, 0x353C);
    op_mov(c, 0x6053);
    op_movl_gbrst(c, 0xC20D); ST_CHK(0x8C037140u);
    op_movl_displd(c, 0x5054);
    r[1] = 0x8C8FFE1Cu;
    op_movl_inc(c, 0x6616);
    op_tst(c, 0x2668);
    left -= 16;
    if (!T_IS(c)) {
        /* 0x8C03714C (4) */
        SEG(0x8C03714Cu, 4);
        op_movl_inc(c, 0x6616);
        op_and(c, 0x2069);
        op_movl_inc(c, 0x6616);
        op_or(c, 0x206B);
        left -= 4;
    }
    /* 0x8C037154: mov.l r0,@(44,gbr) ; bsr 8C037350 ; nop (3) */
    SEG(0x8C037154u, 3);
    op_movl_gbrst(c, 0xC20B); ST_CHK(0x8C037154u);
    c->pr = 0x8C03715Au;
    left -= 3;
    pc = 0x8C037350u;
    DG_STAGE(DG_LT, nj_light, 0x8C03715Au, c_lt, G2_MODEL, WH_F_G2_MODEL);
c_lt: /* 0x8C03715A: bsr 8C0376D0 ; nop (2) */
    SEG(0x8C03715Au, 2);
    c->pr = 0x8C03715Eu;
    left -= 2;
    pc = 0x8C0376D0u;
    DG_STAGE(DG_MESH, g2_mesh, 0x8C03715Eu, c_rest, G2_MODEL, WH_F_G2_MODEL);
c_rest: /* 0x8C03715E: restore ; rts ; nop (15) */
    SEG(0x8C03715Eu, 15);
    MD_RESTORE();
    left -= 15;
    pc = c->pr;
out:
    G2_EXIT(G2_MODEL);
#if DG_G2
dg_gone: /* a stage left elsewhere: its state is published */
    G2_CHAIN(c);
#endif
}

G2_BLOCK(g2_model, G2_MODEL) {
    DNX(DN(DN_MD_RUN); if (c->pc == 0x8C03700Cu || c->pc == 0x8C037098u || c->pc == 0x8C037108u) DN(DN_MD_ENTRY);)
    if (LIKELY(ONEPASS_ON(ONEPASS_MODEL) && !TEST_EXIT() && !(c->fpscr & (FPSCR_PR | FPSCR_SZ)))) {
        const u32 pc = c->pc;
        if (pc == 0x8C03700Cu || pc == 0x8C037098u) {
            /* nothing is drawn while this word is set: rts */
            const u32 hidden = mem_read32(0x8C754E08u);
            if (hidden && FITS(c->slice_left >= 6)) {
                c->r[0] = hidden;
                SETT(0);
                c->pc = c->pr;
                c->slice_left -= 6;
                NATIVE_INSNS(c, 6);
                G2_STAT(G2_MODEL, 6);
                G2_CHAIN(c);
                return;
            }
        }
#ifndef G2_SELFTEST
        const int tails = TO_HERE(c, pc); /* tailsonce.h */
        if (UNLIKELY(tails) && FITS(c->slice_left >= 6) && to_model(c)) { /* Tails lies there already */
            c->r[0] = 1;
            SETT(0);
            c->pc = c->pr;
            c->slice_left -= 6;
            NATIVE_INSNS(c, 6);
            G2_STAT(G2_MODEL, 6);
            G2_CHAIN(c);
            return;
        }
#endif
        if (LIKELY(md_run(c))) {
#ifndef G2_SELFTEST
            if (UNLIKELY(tails) && g_to.open) to_drew(c);
#endif
            G2_CHAIN(c);
            return;
        }
    }
    RECOMP_MUSTTAIL return g2_model_steps(c);
}

/* ==== Kamui context save / restore (0x8C605CEC / 0x8C605D4A) ================
 *
 * Leaf functions around a model or sprite draw: copy the polygon parameter
 * words between 0x8C890044 and the current context ([0x8C88FBF4] + 0x90,
 * [0x8C88FC14]); bit 14 of [0x8C88F56C] picks which words go where. One
 * segment per call (41 / 42 and 41 / 43 instructions), only if the longer
 * path fits: the words copied at once (onepass.h kx_copy), or, when that does
 * not cover the call, g2_kctx_ops: the sh4_ops.h handlers with their opcodes,
 * every store checked. */
static __attribute__((noinline)) void g2_kctx_ops(Sh4 *restrict c) {
    DNX(g_g2_ctx_ops++;)
    const s32 left0 = c->slice_left;
    s32 left = left0;
    u32 pc = c->pc;
    u32 *const r = c->r;
    const u32 gen = c->code_gen;
    if (pc == 0x8C605D4Au) goto restore;
    /* 0x8C605CEC: save (33 to the bt/s) */
    SEG(0x8C605CECu, 42);
    r[5] = 0x8C88FBF4u;
    r[0] = 0x00000090u;                             /* mov.w #0090,r0 */
    op_movl_ld(c, 0x6352);
    r[4] = 0x8C890044u;
    op_movl_r0ld(c, 0x023E);
    op_add_imm(c, 0x7004);
    r[1] = 0x8C88F56Cu;
    op_movl_st(c, 0x2422); ST_CHK(0x8C605CFAu);
    op_movl_ld(c, 0x6352);
    op_movl_r0ld(c, 0x023E);
    op_add_imm(c, 0x7004);
    op_movl_dispst(c, 0x1421); ST_CHK(0x8C605D02u);
    op_movl_ld(c, 0x6352);
    op_movl_r0ld(c, 0x023E);
    op_add_imm(c, 0x7004);
    op_movl_dispst(c, 0x1422); ST_CHK(0x8C605D0Au);
    op_movl_ld(c, 0x6352);
    r[5] = 0x8C88FC14u;
    op_movl_r0ld(c, 0x023E);
    op_movl_dispst(c, 0x1423); ST_CHK(0x8C605D12u);
    op_movl_ld(c, 0x6352);
    op_movl_ld(c, 0x6232);
    op_movl_dispst(c, 0x1424); ST_CHK(0x8C605D18u);
    op_movl_ld(c, 0x6352);
    op_movl_displd(c, 0x5231);
    op_movl_dispst(c, 0x1427); ST_CHK(0x8C605D1Eu);
    op_movl_ld(c, 0x6352);
    op_movl_displd(c, 0x5233);
    r[3] = 0x00004000u;                             /* mov.w #4000,r3 */
    op_movl_dispst(c, 0x1428); ST_CHK(0x8C605D26u);
    op_movl_ld(c, 0x6212);
    op_tst(c, 0x2238);
    /* 0x8C605D2C: bt/s 8C605D3C ; mov.l @r5,r6 */
    op_movl_ld(c, 0x6652);
    if (T_IS(c)) {
        op_movl_displd(c, 0x5062);
        op_movl_dispst(c, 0x1405); ST_CHK_N(0x8C605D40u, 36);
        op_movl_ld(c, 0x6252);
        op_movl_displd(c, 0x5124);
        op_movl_dispst(c, 0x1416); ST_CHK_N(0x8C605D46u, 39);
        left -= 41;                                 /* rts ; nop */
    } else {
        op_movl_displd(c, 0x5264);
        op_movl_dispst(c, 0x1425); ST_CHK_N(0x8C605D34u, 36);
        op_movl_ld(c, 0x6152);
        op_movl_displd(c, 0x5212);
        op_movl_dispst(c, 0x1426); ST_CHK_N(0x8C605D46u, 40);  /* bra 8C605D46 ; slot store */
        left -= 42;                                 /* rts ; nop */
    }
    pc = c->pr;
    goto out;
restore:
    /* 0x8C605D4A: restore (34 to the bt/s) */
    SEG(0x8C605D4Au, 43);
    r[4] = 0x8C890044u;
    r[5] = 0x8C88FBF4u;
    r[0] = 0x00000090u;                             /* mov.w #0090,r0 */
    op_movl_ld(c, 0x6242);
    op_movl_ld(c, 0x6352);
    r[1] = 0x8C88F56Cu;
    op_movl_r0st(c, 0x0326); ST_CHK(0x8C605D56u);
    op_add_imm(c, 0x7004);
    op_movl_displd(c, 0x5241);
    op_movl_ld(c, 0x6352);
    op_movl_r0st(c, 0x0326); ST_CHK(0x8C605D5Eu);
    op_add_imm(c, 0x7004);
    op_movl_displd(c, 0x5242);
    op_movl_ld(c, 0x6352);
    op_movl_r0st(c, 0x0326); ST_CHK(0x8C605D66u);
    op_add_imm(c, 0x7004);
    op_movl_displd(c, 0x5243);
    op_movl_ld(c, 0x6352);
    r[5] = 0x8C88FC14u;
    op_movl_r0st(c, 0x0326); ST_CHK(0x8C605D70u);
    op_movl_displd(c, 0x5244);
    op_movl_ld(c, 0x6352);
    op_movl_st(c, 0x2322); ST_CHK(0x8C605D76u);
    op_movl_displd(c, 0x5247);
    op_movl_ld(c, 0x6352);
    op_movl_dispst(c, 0x1321); ST_CHK(0x8C605D7Cu);
    op_movl_displd(c, 0x5248);
    op_movl_ld(c, 0x6352);
    op_movl_dispst(c, 0x1323); ST_CHK(0x8C605D82u);
    op_movl_ld(c, 0x6212);
    op_movl_ld(c, 0x6652);
    r[3] = 0x00004000u;                             /* mov.w #4000,r3 */
    op_tst(c, 0x2238);
    /* 0x8C605D8C: bt/s 8C605D9C ; mov.l @(20,r4),r7 */
    op_movl_displd(c, 0x5745);
    if (T_IS(c)) {
        op_movl_dispst(c, 0x1672); ST_CHK_N(0x8C605D9Eu, 36);
        op_movl_displd(c, 0x5246);
        op_movl_ld(c, 0x6152);
        op_movl_dispst(c, 0x1124); ST_CHK_N(0x8C605DA4u, 39);
        left -= 41;                                 /* rts ; nop */
    } else {
        op_movl_dispst(c, 0x1674); ST_CHK_N(0x8C605D92u, 36);
        op_movl_displd(c, 0x5146);
        op_movl_ld(c, 0x6252);
        op_movl_dispst(c, 0x1212); ST_CHK_N(0x8C605D98u, 39);
        left -= 43;                                 /* bra 8C605DA4 ; nop ; rts ; nop */
    }
    pc = c->pr;
out:
    G2_EXIT(G2_KCTX);
}

G2_STAGE_BLOCK(g2_kctx, G2_KCTX) {
    const s32 left0 = c->slice_left;
#ifndef G2_SELFTEST
    TO_MARK(c, c->pc == 0x8C605D4Au);
#endif
    if (LIKELY(ONEPASS_ON(ONEPASS_CONTEXT) && !TEST_EXIT())) {
        const s32 n = kx_copy(c, c->pc == 0x8C605D4Au, left0);
        if (LIKELY(n)) {
            const s32 left = left0 - n;
            const u32 pc = c->pr;
            G2_EXIT(G2_KCTX);
            return;
        }
    }
    RECOMP_MUSTTAIL return g2_kctx_ops(c);
}

/* ==== libm atanf core (0x8C10EEC4), split, poly and scalbn inline ==========
 *
 * The SHC libm atan core: fr4 = x, returns fr0 = atan(x) (callers: the atan2
 * chain and asin, about 150 calls a field). Its callees run inline: split
 * 8C10FAF8 (n = trunc(t / 0.125)), the polynomial 8C10FAD4 (u * P(u^2);
 * game_native.c's gn_poly when entered on its own) and scalbn 8C10E6F8.
 *   NaN               -> the word at 8C16012C (raw)
 *   Inf, |x| >= 2^32  -> +-pi/2 (integer exponent test, as the guest)
 *   x == 0            -> x (float compare: -0, and denormals on the 3DS)
 *   |x| == 1          -> +-pi/4
 *   else t0 = |x| (offset 0) or (|x| - 1) / (|x| + 1) (offset pi/4), n = split(t0),
 *        u = t0 (n 0), (t0 - .25) / (1 + scalbn(t0, -2)) (n 1-2, offset atan .25),
 *        (t0 - .5) / (1 + scalbn(t0, -1)) (n 3-4), (t0 - .75) / (1 + .75 t0) (n 5-6, fmac),
 *        (t0 - 1) / (1 + t0) (n 7); result = offset + poly(u), negated for x < 0.
 * One atomic unit: the call is worked out in locals, then committed whole, or
 * nothing changes and G2_EXIT single-steps (the generated code carries on).
 * Declined: PR or SZ set; a frame [S-72, S) (S = r15) that is misaligned, not
 * plain RAM, or near the code and constants 8C10E6F8-8C1602F3; n >= 8 (the
 * guest returns a stale fr5 there); split or scalbn inputs outside their fast
 * paths (never from here); a path longer than the slice.
 * Every guest spill gets its final value (dead ones too) and c->mem_stores
 * advances by the guest's store count. The poly loop's four back edges
 * (8C10FAE8 -> 8C10FADE) reset the idle detector at the first (stores came
 * before) and count three passes; nothing stores after them. The constants
 * are data, read live; the literal pools are in the hashed ranges. Float ops
 * are the guest's, in its order, each FCANON (fmac once). Checked against the
 * interpreter on the real code bytes by tools/research/libm_check.c. */
#define LM_NAN    0x8C16012Cu
#define LM_ZERO   0x8C160130u
#define LM_PINF   0x8C160134u
#define LM_ONE    0x8C160138u
#define LM_PI2    0x8C160154u
#define LM_PI4    0x8C160158u
#define LM_NEG0   0x8C160160u
#define LM_NINF   0x8C160164u
#define LM_M1     0x8C160168u
#define LM_M05    0x8C16016Cu
#define LM_M025   0x8C160170u
#define LM_T25    0x8C1602C4u   /* atan(0.25); T5, T75: atan(0.5), atan(0.75) */
#define LM_T5     0x8C1602C8u
#define LM_T75    0x8C1602CCu
#define LM_P75    0x8C1602D0u
#define LM_M75    0x8C1602D4u
#define LM_EIGHTH 0x8C1602D8u
#define LM_COEF   0x8C1602DCu   /* the 6 poly coefficients */
#define LM_POLY   0x8C10FAD4u
#define LM_PLOOP  0x8C10FADEu
/* RAM offsets a frame must stay clear of: the code (asin 8C10E4EC-8C10E5DF, 8C10E6F8-8C10FBFB) and the constants */
#define LM_LO     0x0010E4ECu
#define LM_HI     0x001602F4u

static inline u32 lm_k(u32 a) { u32 v; memcpy(&v, g_ram_arr + (a & (RAM_SIZE - 1u)), 4); return v; }
#define LM_ADD(a, b) f2u(g2_fadd(u2f(a), u2f(b)))
#define LM_DIV(a, b) f2u(FCANON(u2f(a) / u2f(b)))

/* The frame [S - n, S): aligned, plain RAM, clear of LM_LO .. LM_HI. */
static inline int lm_frame_ok(u32 S, u32 n) {
    return !(S & 3u) && g2_ram_plain(S - n, n) && ((S - n) & (RAM_SIZE - 1u)) - (LM_LO - n) >= LM_HI - LM_LO + n;
}

/* scalbn 8C10E6F8 (fr4 = x, r4 = k) on its 41-instruction path: x with an
 * exponent field neither 0 nor 255, 1 <= e + k <= 254 (signed, the add wraps
 * as the guest's), else 0. *res = the result, *e23 = (e + k) << 23. */
static inline int lm_scalbn(u32 xb, u32 k, u32 *res, u32 *e23) {
    const u32 e7 = xb & 0x7F800000u, e = (e7 >> 23) + k;
    if (e7 == 0x7F800000u || !e7 || (s32)e < 1 || (s32)e >= 255) return 0;
    *e23 = e << 23;
    *res = (xb & 0x807FFFFFu) | *e23;
    return 1;
}

/* The 7 pushes, x and |x| (frame words 8, 10-17; word k is S - 72 + 4k): pr, r[13], r[14], fr[12-15]. */
#define LM_W(k, v) do { const u32 v_ = (v); memcpy(p + 4u * (k), &v_, 4); } while (0)
static inline void lm_frame9(u8 *p, u32 pr, const u32 *r, const u32 *fr, u32 xb, u32 ab) {
    LM_W(8, ab); LM_W(10, xb); LM_W(11, pr); LM_W(12, fr[12]); LM_W(13, fr[13]); LM_W(14, fr[14]);
    LM_W(15, fr[15]); LM_W(16, r[13]); LM_W(17, r[14]);
}

/* The atan core on explicit registers (the native's, and asin's and atan2's inline calls): reads x = fr[4], S = r[15], r[13],
 * r[14], fr[12-15] and `pr` (the return address pushed); on success writes r0-r7, fr0-fr7 (the ones the guest
 * sets), the 72-byte frame at p (word 0 = S - 72) and *o; on a decline (0) nothing at all. 1: a short path (NaN,
 * Inf, zero, |x| == 1: frame words 8, 10-17), 2: the main path (all 18 words, the idle detector as the poly
 * loop leaves it, which the caller sets). *o: N instructions, nst stores, T, and fpul (in: the caller's, out:
 * n on the main path). `left` is the slice, `pre` the guest stores the caller made before the call (the idle
 * guard counts from them). The idle detector and the store counter (c's) are the caller's to change. */
typedef struct { u32 N, nst, T, fpul; } LmAtan;

static int lm_atan_eval(const Sh4 *c, LmAtan *o, u32 *const r, u32 *const fr, const u32 pr, const s32 left, const u32 pre,
                        u8 *const p) {
    const u32 S = r[15], xb = fr[4], ab = xb & 0x7FFFFFFFu, neg = xb >> 31;
    const f32 x = u2f(xb), a = u2f(ab);
    const u32 one = lm_k(LM_ONE);
    u32 fl = neg << 3; /* r4: 8 negative, 4 zero, 2 Inf, 1 NaN */
    /* instructions: head 15 (+1), 8C10EEE4 5, 8C10EF0A 7 (+3 for the second |x| store), 8C10EF1E 2,
     * F040 1, epilogue 9 */
    u32 N = 39 + 4 * neg;
    if (x == 0.0f) { fl |= 4; N += 2; }
    else if (ab == 0x7F800000u) { fl |= 2; N += 9; } /* its r0 = 2 is overwritten at 8C10EF30 */
    else { N += 8; if (x != x) { fl |= 1; N += 1; } }
    /* the short paths: r0-r3, fr0 = fr5 (fr4 for |x| == 1), fr3, fr4, T */
    u32 R0 = 32, R1 = ((ab & 0x7F800000u) >> 23) - 127u, R2 = 0xFFFFFFE9u, R3 = 0x7F800000u;
    u32 F0, F3 = neg ? ab : 0, F4 = xb, F5, T = !neg;
    if (fl & 1) { /* 8C10EF22: NaN */
        R0 = 8; R1 = xb; R2 = LM_NAN; R3 = S - 40u; F0 = F5 = lm_k(LM_NAN); T = 0; N += 3;
    } else if ((s32)R1 >= 32) { /* 8C10EF40: Inf or |x| >= 2^32 */
        R1 = LM_PI2; F0 = F5 = lm_k(LM_PI2) ^ (neg << 31); N += 18;
    } else if (fl & 4) { /* 8C10EF54: x == 0 */
        F0 = F5 = xb; T = 0; N += 16;
    } else if (u2f(one) == a) { /* 8C10EF72: |x| == 1, to F042 (no F040) */
        R1 = LM_ONE; R3 = LM_PI4; F3 = ab; F0 = F4 = lm_k(LM_PI4) ^ (neg << 31); F5 = one; N += 26 + neg;
    } else goto main_path;
    if (NOFIT(left < (s32)N)) return 0;
    lm_frame9(p, pr, r, fr, xb, ab);
    o->nst = 9 + neg;
    o->N = N;
    o->T = T;
    r[0] = R0; r[1] = R1; r[2] = R2; r[3] = R3; r[4] = r[5] = fl; r[6] = 1; r[7] = 4;
    fr[0] = F0; fr[3] = F3; fr[4] = F4; fr[5] = F5;
    return 1;
main_path:;
    /* 8C10EF58 .. EF8C: t0 = |x| (|x| < 1) or (-1 + |x|) / (1 + |x|) */
    const int lt1 = u2f(one) > a;
    const u32 t0 = lt1 ? ab : LM_DIV(LM_ADD(lm_k(LM_M1), ab), LM_ADD(one, ab));
    /* split (fr4 = t0, fr5 = 0.125, r4 = sp + 4): fast path only, its frame is S-44 .. S-72 */
    const u32 yb = lm_k(LM_EIGHTH), ay = yb & 0x7FFFFFFFu;
    if ((t0 & 0x7F800000u) == 0x7F800000u || (yb & 0x7F800000u) == 0x7F800000u || u2f(yb) == 0.0f) return 0;
    const u32 qb = f2u(FCANON(u2f(t0 & 0x7FFFFFFFu) / u2f(ay)));
    if (qb >= 0x4B800000u) return 0;            /* q >= 2^24, negative or NaN: never here (q <= 8) */
    const u32 fli = f2u((f32)(s32)u2f(qb));    /* ftrc, float; the sign word ORed in is 0 */
    const u32 n = (u32)(s32)u2f(fli);
    if (n >= 8) return 0;
    u32 res = 0, e23 = 0;
    const int sc = n - 1u < 4u; /* n 1-4: scalbn runs */
    if (sc && !lm_scalbn(t0, n <= 2 ? 0xFFFFFFFEu : 0xFFFFFFFFu, &res, &e23)) return 0;
    /* EF28 12, EF50 2, EF58 7, |x| < 1 4 or > 1 10, EF8C 7, split 91, EF9A 6, the ladder (2 for n = 0,
     * else 2n + the case), F032 2, poly 44, F036-F03C 4 (+ fneg) */
    N += 175 + (lt1 ? 4 : 10) + neg + (!n ? 2 : 2 * n + (n <= 4 ? 56 : n <= 6 ? 13 : 9));
    const u32 nst = 23 + neg + (sc ? 3 : 0);
    if (NOFIT(left < (s32)N)) return 0;
    /* the poly loop's first back edge must reset the detector (always: stores came before) */
    if (c->idle_target == LM_PLOOP && c->idle_stores == c->mem_stores + pre + nst) return 0;
    /* commit */
    const f32 ft0 = u2f(t0), fy = u2f(ay);
    const u32 f3 = f2u(g2_fmul((f32)(s32)n, fy));
    const u32 f1 = f2u(g2_fsub(u2f(t0 & 0x7FFFFFFFu), u2f(f3)));
    const u32 resb = f1 | (t0 & 0x80000000u);
    lm_frame9(p, pr, r, fr, xb, ab);
    LM_W(0, qb); LM_W(1, 0); LM_W(2, t0 & 0x80000000u); LM_W(3, fli); LM_W(4, resb); LM_W(5, ay);
    LM_W(6, sc ? res : t0 & 0x7FFFFFFFu); LM_W(7, sc ? LM_POLY : r[14]); LM_W(9, n);
    f32 f14 = u2f(lt1 ? lm_k(LM_ZERO) : lm_k(LM_PI4)), f13 = u2f(one), u = ft0;
    r[0] = n; r[1] = qb; r[2] = resb; r[3] = LM_ONE; r[6] = S - 48u; r[7] = S - 56u;
    fr[1] = f1; fr[2] = ay;
    if (sc) { /* 8C10EFCA / 8C10EFE8, scalbn(t0, -2 or -1) */
        const f32 f2 = g2_fadd(u2f(lm_k(n <= 2 ? LM_M025 : LM_M05)), ft0);
        f14 = g2_fadd(f14, u2f(lm_k(n <= 2 ? LM_T25 : LM_T5)));
        f13 = g2_fadd(f13, u2f(res));
        u = FCANON(f2 / f13);
        fr[2] = f2u(f2);
        r[1] = LM_NINF; r[2] = t0 & 0x007FFFFFu; r[3] = 23; r[7] = e23; fr[7] = lm_k(LM_PINF);
    } else if (n - 5u < 2u) { /* 8C10F006 */
        const f32 f2 = u2f(lm_k(LM_M75)), f1b = g2_fadd(ft0, f2);
        f13 = g2_fmac(u2f(lm_k(LM_P75)), ft0, f13);
        f14 = g2_fadd(f14, u2f(lm_k(LM_T75)));
        u = FCANON(f1b / f13);
        fr[1] = f2u(f1b); fr[2] = f2u(f2);
        r[1] = LM_M75; r[2] = LM_T75; r[3] = LM_P75;
    } else if (n == 7) { /* 8C10F020 */
        f13 = g2_fadd(f13, ft0);
        const f32 f2 = g2_fadd(u2f(lm_k(LM_M1)), ft0);
        f14 = g2_fadd(f14, u2f(lm_k(LM_PI4)));
        u = FCANON(f2 / f13);
        fr[2] = f2u(f2);
        r[1] = LM_M1; r[2] = LM_PI4;
    }
    /* 8C10FAD4 poly(u), then 8C10F036: fr5 = fr14 + fr0, negated for x < 0 */
    const f32 x2 = g2_fmul(u, u);
    f32 pp = u2f(lm_k(LM_COEF));
    for (u32 k = 1; k < 6; k++) pp = g2_fmac(x2, pp, u2f(lm_k(LM_COEF + 4u * k)));
    fr[3] = fr[6] = f2u(pp);
    fr[4] = f2u(u);
    fr[0] = fr[5] = f2u(g2_fadd(f14, g2_fmul(u, pp))) ^ (neg << 31);
    r[4] = 0; r[5] = LM_COEF + 24u;
    o->fpul = n;
    o->T = !neg;
    o->N = N;
    o->nst = nst;
    return 2;
}

/* The poly loop's four back edges (8C10FAE8 -> 8C10FADE) reset the idle detector at the first (stores came
 * before) and count three passes; nothing stores after them: the state is that of the last store. */
static inline void lm_idle_ploop(Sh4 *c) {
    c->idle_target = LM_PLOOP; c->idle_stores = c->mem_stores; c->idle_valid = 0; c->idle_passes = 3;
}

G2_BLOCK(g2_atan, G2_ATAN) {
    const s32 left0 = c->slice_left;
    s32 left = left0;
    u32 pc = c->pc;
    const u32 S = c->r[15];
    if (UNLIKELY((c->fpscr & (FPSCR_PR | FPSCR_SZ)) || TEST_EXIT() || !lm_frame_ok(S, 72u))) goto out;
    {
        LmAtan o;
        o.fpul = c->fpul;
        const int k = lm_atan_eval(c, &o, c->r, c->fr, c->pr, left, 0, g_ram_arr + ((S - 72u) & (RAM_SIZE - 1u)));
        if (!k) goto out;
        c->mem_stores += o.nst;
        if (k == 2) lm_idle_ploop(c);
        c->fpul = o.fpul;
        SETT(o.T);
        pc = c->pr;
        left -= (s32)o.N;
    }
out:
    G2_EXIT(G2_ATAN);
}

/* scalbn 8C10E6F8 entered on its own (asin 8C10E4EC, atanf after a decline):
 * the 41-instruction path; anything else single-steps. The guest's first
 * store of x to [S-8] is overwritten by the result: final bytes, 3 stores. */
G2_BLOCK(g2_scalbn, G2_SCALBN) {
    const s32 left0 = c->slice_left;
    s32 left = left0;
    u32 pc = c->pc;
    u32 *const r = c->r, *const fr = c->fr;
    const u32 S = r[15], xb = fr[4];
    u32 res, e23;
    if (!(c->fpscr & (FPSCR_PR | FPSCR_SZ)) && FITS(left >= 41) && !TEST_EXIT() && lm_scalbn(xb, r[4], &res, &e23) &&
        lm_frame_ok(S, 8u)) {
        u8 *const p = g_ram_arr + ((S - 8u) & (RAM_SIZE - 1u));
        memcpy(p + 4, &r[14], 4);
        memcpy(p, &res, 4);
        c->mem_stores += 3;
        r[1] = LM_NINF; r[2] = xb & 0x007FFFFFu; r[3] = 23; r[5] = res; r[6] = S - 8u; r[7] = e23;
        fr[0] = res; fr[4] = lm_k(LM_ZERO); fr[5] = lm_k(LM_NINF); fr[6] = lm_k(LM_NEG0); fr[7] = lm_k(LM_PINF);
        SETT(0);
        pc = c->pr;
        left -= 41;
    }
    G2_EXIT(G2_SCALBN);
}

/* ==== libm asinf (0x8C10E4EC), the atan core and scalbn inline =============
 *
 * fr4 = x, returns fr0 = asin(x) (about 80 calls a gameplay field): 2 * atan(q) with
 * q = x / (1 + sqrt(1 - x^2)) for |x| < 0.5 and q = (1 - sqrt(1 - x^2)) / x otherwise; the
 * atan core 8C10EEC4 (with split and poly) and scalbn(., 1) 8C10E6F8 run inline. Paths:
 *   NaN        -> the word at 8C16012C (raw), before the first float is used
 *   x == 0     -> x (float compare: -0, and denormals on the 3DS)
 *   |x| > 1    -> NaN word (Inf too: its flag only sets r0 = 2 and r4)
 *   |x| == 1   -> +-pi/2
 *   else       -> the main path (frame S-88 .. S, 16 bytes of asin's and the 72 of atan's, whose
 *                 last two words scalbn then rewrites).
 * One atomic unit as atanf's: worked out in locals (the registers and the atan frame in a copy),
 * then committed whole, or nothing changes and G2_EXIT single-steps. Declined: PR or SZ set; a
 * frame that is misaligned, not plain RAM, or near the code and constants; what atan declines
 * (n >= 8, split or scalbn inputs off their fast paths, a path longer than the slice, the idle
 * guard); atan's result off scalbn's fast path (never from here); a path longer than the slice.
 * Every guest store gets its final value, c->mem_stores advances by their count, the idle
 * detector is the poly loop's (atan's), then scalbn's three stores. Checked against the
 * interpreter on the real code bytes by tools/research/libm_check.c. */
#define LM_HALF   0x8C16013Cu
#define LM_ATAN_PR 0x8C10E5A8u /* asin's return address of its call of the atan core */

static __attribute__((noinline)) void g2_asin_out(Sh4 *restrict c) {
    const s32 left0 = c->slice_left;
    s32 left = left0;
    u32 pc = c->pc;
    u32 *const r = c->r, *const fr = c->fr;
    const u32 S = r[15], xb = fr[4], ab = xb & 0x7FFFFFFFu, neg = xb >> 31;
    if (UNLIKELY((c->fpscr & (FPSCR_PR | FPSCR_SZ)) || TEST_EXIT() || !lm_frame_ok(S, 16u))) goto out;
    {
        const f32 x = u2f(xb), a = u2f(ab);
        const u32 one = lm_k(LM_ONE);
        /* head 10 (+1), 8C10E502 5; r4: 8 negative, 4 zero, 2 Inf, 1 NaN */
        u32 N = 15 + neg, R0 = 4, R4 = neg << 3, F0, F5, T;
        const int zero = x == 0.0f;
        if (zero) { R4 |= 4; N += 2; }
        else {
            N += 6;
            if (ab == 0x7F800000u) { R0 = 2; R4 |= 2; N += 3; }
            else { N += 2; if (x != x) { R4 |= 1; N += 1; } }
        }
        N += 3; /* 8C10E528 */
        if (R4 & 1) { /* 8C10E52E: NaN, back at once */
            N += 5;
            if (NOFIT(left < (s32)N)) goto out;
            const u32 w[3] = {xb, c->pr, fr[15]};
            memcpy(g_ram_arr + ((S - 12u) & (RAM_SIZE - 1u)), w, sizeof w);
            c->mem_stores += 3;
            r[0] = 4; r[1] = 0x7F800000u; r[2] = ab; r[3] = 0x7FFFFFFFu; r[4] = R4; r[5] = LM_NAN; r[6] = 1; r[7] = 4;
            fr[0] = lm_k(LM_NAN); fr[3] = 0; fr[5] = xb;
            SETT(0);
            pc = c->pr;
            left -= (s32)N;
            goto out;
        }
        /* 8C10E538 6 (+3), 8C10E54A 5 */
        N += 11 + 3 * neg;
        u32 R1 = xb, R2 = 0x80000000u, R3 = LM_ONE;
        if (a > u2f(one)) { /* 8C10E554: NaN word (Inf too), 8C10E5B2 */
            F0 = F5 = lm_k(LM_NAN); T = 1; N += 7;
        } else if (u2f(one) == a) { /* 8C10E55C: +-pi/2 */
            R1 = LM_PI2; R2 = 8; F0 = F5 = lm_k(LM_PI2) ^ (neg << 31); T = !neg; N += 12 + 2 * neg;
        } else if (zero) { /* 8C10E56E */
            F0 = F5 = xb; T = 0; N += 11;
        } else goto main_path;
        if (NOFIT(left < (s32)N)) goto out;
        {
            const u32 w[4] = {ab, xb, c->pr, fr[15]};
            memcpy(g_ram_arr + ((S - 16u) & (RAM_SIZE - 1u)), w, sizeof w);
        }
        c->mem_stores += 4 + neg;
        r[0] = R0; r[1] = R1; r[2] = R2; r[3] = R3; r[4] = R4; r[5] = LM_NAN; r[6] = 1; r[7] = 4;
        fr[0] = F0; fr[3] = ab; fr[5] = F5;
        SETT(T);
        pc = c->pr;
        left -= (s32)N;
        goto out;
    main_path:;
        if (!lm_frame_ok(S, 88u)) goto out;
        /* q */
        const int lt5 = u2f(lm_k(LM_HALF)) > a;
        const f32 fone = u2f(one), sq = FCANON(sqrtf(g2_fsub(fone, g2_fmul(x, x))));
        const f32 q = lt5 ? FCANON(x / g2_fadd(fone, sq)) : FCANON(g2_fsub(fone, sq) / x);
        /* E558 2, E56A 2, E572 5, E57C 10 / E590 9, E5A2 3, E5A8 4, E5B0 1, E5B2 5; the atan core and
         * scalbn's 41 come on top */
        const s32 own = (s32)(N + 9 + (lt5 ? 10 : 9) + 13), scal = 41;
        if (NOFIT(left < own + scal)) goto out; /* (the core's own test is the whole call) */
        /* the atan core in a copy of the registers; its frame (S-88 .. S-16) in fb */
        u32 RR[16], FF[16];
        u8 fb[72];
        memcpy(RR, r, sizeof RR);
        memcpy(FF, fr, sizeof FF);
        RR[15] = S - 16u;
        FF[4] = FF[15] = f2u(q);
        LmAtan o;
        o.fpul = c->fpul;
        if (lm_atan_eval(c, &o, RR, FF, LM_ATAN_PR, left - own - scal, 4 + neg, fb) != 2) goto out;
        u32 res, e23;
        if (!lm_scalbn(FF[0], 1u, &res, &e23)) goto out;
        /* commit: atan's frame with scalbn's result over its word 16 (r14 pushed over its word 17 is the same),
         * asin's four words below */
        {
            u8 *const p = g_ram_arr + ((S - 88u) & (RAM_SIZE - 1u));
            memcpy(fb + 64, &res, 4);
            memcpy(p, fb, sizeof fb);
            const u32 w[4] = {ab, xb, c->pr, fr[15]};
            memcpy(p + 72, w, sizeof w);
        }
        c->mem_stores += 4 + neg + o.nst;
        lm_idle_ploop(c);
        c->mem_stores += 3;
        r[0] = RR[0]; r[1] = LM_NINF; r[2] = FF[0] & 0x007FFFFFu; r[3] = 23; r[4] = 1; r[5] = res; r[6] = S - 24u; r[7] = e23;
        fr[0] = fr[5] = res; fr[1] = FF[1]; fr[2] = FF[2]; fr[3] = FF[3];
        fr[4] = lm_k(LM_ZERO); fr[6] = lm_k(LM_NEG0); fr[7] = lm_k(LM_PINF);
        c->fpul = o.fpul;
        SETT(0);
        pc = c->pr;
        left -= own + (s32)o.N + scal;
    }
out:
    G2_EXIT(G2_ASIN);
}

/* ==== libm atan2 (0x8C10E5E0) and its errno wrapper (0x8C10D038), the atan core inline ====
 *
 * atan2(y, x) with fr4 = y, fr5 = x, returns fr0 (about 90 calls a gameplay field, nearly all through the
 * wrapper). atan2 pushes pr and spills x and y (a 12-byte frame), divides (fdiv fr3, fr4: y / x, in the
 * delay slot of the jsr), calls the atan core 8C10EEC4 with pr = 8C10E5F8 and fixes the quadrant:
 *   x >= 0 (sign bit clear)         -> atan(y / x)
 *   x < 0, y sign clear / set       -> atan(y / x) + pi / - pi   (the constants at 8C16014C / 8C16017C)
 * The wrapper (an 8-byte frame, jsr to atan2 with pr = 8C10D042) stores the result, and for an exponent
 * field of all ones (NaN or Inf) writes errno (0x8C7AC048): 0x44D for a NaN, 0x44C for an Inf (never
 * from the real atan core, whose constants can only be changed in the self-test). It returns fr0 as it
 * stored it.
 * One atomic unit as atanf's: the call is worked out in locals (the registers and the atan frame in
 * copies, lm_atan_eval running the core), then committed whole, or nothing changes and G2_EXIT
 * single-steps. Declined: PR or SZ set; a frame (84 bytes below S, 92 with the wrapper) that is
 * misaligned, not plain RAM, or near the code and constants (8C10E4EC-8C1602F3, and for the wrapper
 * 8C10D038-8C10D087 and the errno word); an errno word that is misaligned or not plain RAM; what the
 * core declines (n >= 8, split or scalbn inputs off their fast paths, the idle guard); a path longer
 * than the slice. The frame, with the core's 72 bytes below, is [S-84, S): word 18 x, 19 y, 20 pr; the
 * wrapper's two words follow. Every guest store gets its final value, c->mem_stores advances by their
 * count, the idle detector is the poly loop's (the wrapper's result and errno stores come after it).
 * The B' entry 8C10E5F8 (the core's return address) is no entry here. Checked against the interpreter
 * on the real code bytes by tools/research/libm_check.c. */
#define LM_A2_PR   0x8C10E5F8u  /* the pr the core is entered with (atan2's jsr) */
#define LM_A2_K80  0x8C10E62Cu  /* atan2's pool: 0x80000000, &-pi, &+pi */
#define LM_A2_MPI  0x8C10E630u
#define LM_A2_PPI  0x8C10E634u
#define LM_WR_PR   0x8C10D042u  /* the pr atan2 is entered with from the wrapper (its jsr) */
#define LM_WR_ENAN 0x8C10D072u  /* the wrapper's pool: .word 0x044D (NaN), .word 0x044C (Inf), */
#define LM_WR_EXP  0x8C10D07Cu  /* 0x7F800000, 0x007FFFFF, the address of errno */
#define LM_WR_MAN  0x8C10D080u
#define LM_WR_ERR  0x8C10D084u
#define LM_WR_LO   0x0010D038u  /* the wrapper's code and pool (RAM offsets) */
#define LM_WR_HI   0x0010D088u

static inline u32 lm_kw(u32 a) { u16 v; memcpy(&v, g_ram_arr + (a & (RAM_SIZE - 1u)), 2); return (u32)(s32)(s16)v; }

typedef struct { u32 N, nst, post, T, fpul; int loop; } Lm2;

/* The call on explicit state: reads y = fr[4], x = fr[5], S = r[15], r13, r14, fr12-15, `pr` (the CPU's) and
 * `fpul`; on success (1) writes r0-r7, fr0-fr7, the frame in RAM and errno, and *o (N instructions, nst
 * stores up to the end of the poly loop (or all, if `loop` is 0), post stores after it, T, fpul); on a
 * decline (0) nothing at all. `left` is the slice. */
static int lm_atan2_eval(const Sh4 *c, Lm2 *o, u32 *const r, u32 *const fr, const u32 pr, const u32 fpul, const s32 left,
                         const int wrap) {
    const u32 S0 = r[15], fsz = wrap ? 92u : 84u;
    if (!lm_frame_ok(S0, fsz)) return 0;
    const u32 foff = (S0 - fsz) & (RAM_SIZE - 1u);
    u8 *const p = g_ram_arr + foff;
    u32 errp = 0;
    if (wrap) {
        errp = lm_k(LM_WR_ERR);
        const u32 eo = errp & (RAM_SIZE - 1u);
        if ((errp & 3u) || !g2_ram_plain(errp, 4u)) return 0;
        if (!(foff + fsz <= LM_WR_LO || foff >= LM_WR_HI) || !(foff + fsz <= eo || foff >= eo + 4u)) return 0;
        if (!(eo + 4u <= LM_LO || eo >= LM_HI) || !(eo + 4u <= LM_WR_LO || eo >= LM_WR_HI)) return 0;
    }
    const u32 SF = S0 - (wrap ? 8u : 0u), yb = fr[4], xb = fr[5];
    /* 8C10E5E0 .. E5F6 (12): the spills, y reloaded, fr4 = y / x, the core called */
    u32 RR[16], FF[16];
    u8 fb[72];
    memcpy(RR, r, sizeof RR);
    memcpy(FF, fr, sizeof FF);
    memcpy(fb, p, sizeof fb);
    RR[15] = SF - 12u;
    FF[3] = xb;
    FF[4] = LM_DIV(yb, xb);
    LmAtan a;
    a.fpul = fpul;
    const int k = lm_atan_eval(c, &a, RR, FF, LM_A2_PR, 0x7FFFFFFF, wrap ? 4u : 3u, fb);
    if (!k) return 0;
    /* 8C10E5F8 ..: the quadrant fix (the delay slot of the bt/s copies fr0 to fr4 either way) */
    u32 N = 12 + a.N, T;
    const u32 k80 = lm_k(LM_A2_K80);
    RR[2] = RR[15]; RR[3] = xb; RR[4] = k80;
    FF[4] = FF[0];
    if (!(xb & k80)) { /* 6 + 4 */
        T = 1; N += 10;
    } else {
        RR[1] = RR[15] + 4u; RR[3] = yb;
        T = !(yb & k80);
        FF[3] = FF[4];
        if (T) { RR[3] = lm_k(LM_A2_PPI); FF[4] = lm_k(RR[3]); N += 19; } /* 6 + 5 + 3 + 1 + 4 */
        else { RR[2] = lm_k(LM_A2_MPI); FF[4] = lm_k(RR[2]); N += 20; }   /* 6 + 5 + 4 + 1 + 4 */
        FF[4] = LM_ADD(FF[4], FF[3]);
    }
    FF[0] = FF[4];
    u32 nst = 3 + a.nst, post = 0, errv = 0;
    if (wrap) {
        /* 8C10D038 5 (+ the stores of pr), 8C10D042 7, 8C10D068 5; the result is stored after the core */
        const u32 resb = FF[0], kexp = lm_k(LM_WR_EXP);
        N += 17;
        nst++;
        post = 1;
        RR[3] = SF; RR[4] = kexp; RR[2] = resb & kexp;
        T = RR[2] == kexp;
        if (T) { /* 8C10D050 5, then D05A 4 (NaN: r0 = 0x44D at D05C, stored in the delay slot) or D062 3 (Inf) */
            const u32 kman = lm_k(LM_WR_MAN);
            RR[2] = SF; RR[1] = resb; RR[3] = kman;
            T = !(resb & kman);
            post = 2;
            if (T) { RR[1] = errp; RR[2] = lm_kw(LM_WR_ENAN + 2u); errv = RR[2]; N += 8; }
            else { RR[2] = errp; RR[0] = lm_kw(LM_WR_ENAN); errv = RR[0]; N += 9; }
        }
    }
    if (NOFIT(left < (s32)N)) return 0;
    /* commit */
    memcpy(p, fb, sizeof fb);
    {
        const u32 w[3] = {xb, yb, wrap ? LM_WR_PR : pr};
        memcpy(p + 72, w, sizeof w);
    }
    if (wrap) {
        const u32 w[2] = {FF[0], pr};
        memcpy(p + 84, w, sizeof w);
        if (post == 2) memcpy(g_ram_arr + (errp & (RAM_SIZE - 1u)), &errv, 4);
    }
    memcpy(r, RR, 8 * sizeof(u32));
    memcpy(fr, FF, 8 * sizeof(u32));
    o->N = N;
    o->nst = nst;
    o->post = post;
    o->T = T;
    o->fpul = a.fpul;
    o->loop = k == 2;
    return 1;
}

static inline s32 lm_atan2_run(Sh4 *c, const s32 left, const int wrap) {
    Lm2 o;
    if (!lm_atan2_eval(c, &o, c->r, c->fr, c->pr, c->fpul, left, wrap)) return 0;
    c->mem_stores += o.nst;
    if (o.loop) lm_idle_ploop(c);
    c->mem_stores += o.post;
    c->fpul = o.fpul;
    SET_T(c, o.T);
    return (s32)o.N;
}

static __attribute__((noinline)) void g2_atan2_out(Sh4 *restrict c) {
    const s32 left0 = c->slice_left;
    s32 left = left0;
    u32 pc = c->pc;
    if (LIKELY(!((c->fpscr & (FPSCR_PR | FPSCR_SZ)) || TEST_EXIT()))) {
        const s32 n = lm_atan2_run(c, left, 0);
        if (n) { pc = c->pr; left -= n; }
    }
    G2_EXIT(G2_ATAN2);
}

static __attribute__((noinline)) void g2_atan2w_out(Sh4 *restrict c) {
    const s32 left0 = c->slice_left;
    s32 left = left0;
    u32 pc = c->pc;
    if (LIKELY(!((c->fpscr & (FPSCR_PR | FPSCR_SZ)) || TEST_EXIT()))) {
        const s32 n = lm_atan2_run(c, left, 1);
        if (n) { pc = c->pr; left -= n; }
    }
    G2_EXIT(G2_ATAN2W);
}

/* The arcs in one pass (onepass_arc.h); every call it does not cover goes to the forms above. */
#include "core/natives/onepass_arc.h"

#define G2_ARC(name, id, out, call) \
G2_BLOCK(name, id) { \
    if (LIKELY(ar_ready(c))) { \
        const s32 n = (call); \
        if (LIKELY(n)) G2_DONE(id, n); \
    } \
    RECOMP_MUSTTAIL return out(c); \
}
G2_ARC(g2_asin, G2_ASIN, g2_asin_out, ar_asin(c))
G2_ARC(g2_atan2, G2_ATAN2, g2_atan2_out, ar_atan2(c, 0))
G2_ARC(g2_atan2w, G2_ATAN2W, g2_atan2w_out, ar_atan2(c, 1))

/* ==== The vertex normals of a morphed mesh (0x8C0563AC) in one pass ========
 *
 * A leaf, one unit per call: vn_call (onepass.h, which describes the routine, the counts and what is declined). The
 * routine's inner loop is a native of its own (game_native.c gn_normals at 0x8C0565A4), which a declined call still runs. */

/* The game's own code at c->pc: the generated block a lookup would give without this native, else one interpreted
 * instruction (as ninja_native.c's native_fallback). Never from a stage of the fused draw (drawglue.h DG_NO_FALLBACK). */
#ifndef G2_SELFTEST
static void g2_own_code(Sh4 *c) {
    const RecompFront *f = recomp_lookup_fit(c->pc, c->slice_left);
    if (f) { WH_SET(c, WH_GET(f)); RECOMP_MUSTTAIL return f->fn(c); }
    WH_SET(c, WH_INT);
    sh4_step1(c);
}
#endif

G2_BLOCK(g2_normals, G2_NORMALS) {
    const s32 left0 = c->slice_left;
    s32 left = left0;
    u32 pc = c->pc;
    if (LIKELY(ONEPASS_ON(ONEPASS_NORMALS) && !(c->fpscr & (FPSCR_PR | FPSCR_SZ)) && !TEST_EXIT())) {
        const s32 n = vn_call(c, left);
        if (LIKELY(n)) { pc = c->pr; left -= n; }
    }
#ifndef G2_SELFTEST /* (the self-test replays one run: there a declined call is one interpreted instruction) */
    if (UNLIKELY(left == left0)) { G2_STEPSTAT(G2_NORMALS); RECOMP_MUSTTAIL return g2_own_code(c); }
#endif
    G2_EXIT(G2_NORMALS);
}

/* ---- table ---------------------------------------------------------------- */

/* One hashed range (FNV-1a) per family: its code and literal pools. */
typedef struct G2Range { u32 lo, bytes, hash; } G2Range;
enum { R_MESH, R_WALK, R_MODEL, R_KCTX, R_ATAN, R_SCAL, R_LMSP, R_ASIN, R_ATAN2, R_WRAP, R_NORMALS, R_COUNT };
static const G2Range k_g2_ranges[R_COUNT] = {
    {0x8C037460u, 0x530u, 0x017F2055u},   /* mesh-set loop and its subroutines, 0x8C037460-0x8C03798F */
    {0x8C02D368u, 0x0A8u, 0xDB938337u},   /* list walks, 0x8C02D368-0x8C02D40F */
    {0x8C036FFCu, 0x298u, 0xA866D5D9u},   /* model draw entries, helper and cull, 0x8C036FFC-0x8C037293 */
    {0x8C605CECu, 0x11Cu, 0x521A22D1u},   /* Kamui context save / restore and their literal pool, 0x8C605CEC-0x8C605E07 */
    {0x8C10EEC4u, 0x1E0u, 0x9D423D7Eu},   /* atanf core and its pool, 0x8C10EEC4-0x8C10F0A3 */
    {0x8C10E6F8u, 0x0C0u, 0xA9157630u},   /* scalbn and its pool, 0x8C10E6F8-0x8C10E7B7 */
    {0x8C10FAD4u, 0x128u, 0x5FD5A052u},   /* poly and split with their pools, 0x8C10FAD4-0x8C10FBFB (atanf only) */
    {0x8C10E4ECu, 0x0F4u, 0x977C5D5Fu},   /* asinf and its pool, 0x8C10E4EC-0x8C10E5DF */
    {0x8C10E5E0u, 0x058u, 0x05D3F207u},   /* atan2 and its pool, 0x8C10E5E0-0x8C10E637 */
    {0x8C10D038u, 0x050u, 0x249BE674u},   /* atan2's errno wrapper and its pool, 0x8C10D038-0x8C10D087 */
    {0x8C0563ACu, 0x2A6u, 0xFE6E89FAu},   /* the vertex normals of a morphed mesh, 0x8C0563AC-0x8C056651 */
};
static u32 g_g2_epoch[R_COUNT];
static u8 g_g2_ok[R_COUNT];

typedef struct G2Block {
    u32 pc;
    u32 range;          /* the k_g2_ranges entry the block depends on */
    RecompFn fn;
} G2Block;

#define MESH R_MESH, g2_mesh
#define WALK R_WALK, g2_walk
#define MODL R_MODEL, g2_model
#define KCTX R_KCTX, g2_kctx
#define ATAN R_ATAN, g2_atan
#define SCAL R_SCAL, g2_scalbn
#define ASIN R_ASIN, g2_asin
#define AT2  R_ATAN2, g2_atan2
#define AT2W R_WRAP, g2_atan2w
#define NORM R_NORMALS, g2_normals

/* Sorted by pc. */
static const G2Block k_g2[] = {
    {0x8C02D368u, WALK}, {0x8C02D398u, WALK}, {0x8C02D3B6u, WALK}, {0x8C02D3E6u, WALK}, {0x8C02D3EEu, WALK},
    {0x8C03700Cu, MODL}, {0x8C037048u, MODL}, {0x8C037052u, MODL}, {0x8C03705Au, MODL}, {0x8C037060u, MODL},
    {0x8C037064u, MODL}, {0x8C03706Au, MODL}, {0x8C037098u, MODL}, {0x8C0370D4u, MODL}, {0x8C0370DEu, MODL},
    {0x8C0370E2u, MODL}, {0x8C037108u, MODL}, {0x8C037126u, MODL}, {0x8C03715Au, MODL}, {0x8C03715Eu, MODL},
    {0x8C0376D0u, MESH}, {0x8C0376DAu, MESH}, {0x8C0376FEu, MESH}, {0x8C037710u, MESH}, {0x8C03771Cu, MESH},
    {0x8C037752u, MESH}, {0x8C037756u, MESH}, {0x8C037786u, MESH}, {0x8C03778Au, MESH}, {0x8C0377A4u, MESH},
    {0x8C0377AAu, MESH}, {0x8C0377AEu, MESH}, {0x8C0377C2u, MESH}, {0x8C0377C8u, MESH}, {0x8C0377FAu, MESH},
    {0x8C037816u, MESH}, {0x8C037836u, MESH}, {0x8C037852u, MESH}, {0x8C037858u, MESH},
    {0x8C0563ACu, NORM},
    {0x8C10D038u, AT2W}, {0x8C10E4ECu, ASIN}, {0x8C10E5E0u, AT2}, {0x8C10E6F8u, SCAL}, {0x8C10EEC4u, ATAN},
    {0x8C605CECu, KCTX}, {0x8C605D4Au, KCTX},
};
#define G2_N (sizeof(k_g2) / sizeof(k_g2[0]))

/* Entry-PC filter (as game_native.c's): bit (pc >> 1) & 4095 is set for every
 * k_g2[i].pc (built on the first lookup; k_g2 is const). A clear bit proves pc
 * is no entry, so the search below would find nothing: the same result
 * without it, and no code check runs for such a pc. */
static u32 g_g2_bits[128];
static int g_g2_bits_ready;

#ifdef SA_HWTEST
/* the fine where kind of an entry (where.h): by the family's range */
static const u8 k_g2_wh[R_COUNT] = {WH_F_G2_MESH, WH_F_G2_WALK, WH_F_G2_MODEL, WH_F_G2_KCTX, WH_F_G2_ATAN,
                                    WH_F_G2_SCALBN, WH_F_G2_ATAN, WH_F_G2_ASIN, WH_F_G2_ATAN2, WH_F_G2_ATAN2W,
                                    WH_F_G2_NORMALS};
#endif

int game_native2_lookup(u32 pc, RecompFront *fe) {
    if (pc - k_g2[0].pc > k_g2[G2_N - 1].pc - k_g2[0].pc || !g_native_enabled) return 0;
#ifndef __3DS__
    /* SA_GAME_NATIVE2_MASK=bits: only these families (1 mesh, 2 walks, 4 model entries, 8 Kamui context,
     * 16 atanf, 32 scalbn, 128 asinf, 256 atan2, 512 atan2's wrapper, 1024 the vertex normals), for A/B runs */
    static int stats_init;
    static unsigned fam_mask = ~0u;
    if (!stats_init) {
        stats_init = 1;
        const char *v = getenv("SA_GAME_NATIVE_STATS"); /* on unless unset or "0" (host_env.h's rule) */
        if (v && strcmp(v, "0")) atexit(g2_report);
        if (getenv("SA_GAME_NATIVE2_MASK")) fam_mask = (unsigned)strtoul(getenv("SA_GAME_NATIVE2_MASK"), NULL, 0);
        wcf_env(); /* the searches' switches (walkcf.h), also in a -DNO_NATIVE_GAME build */
        const char *o = getenv("SA_ONEPASS");           /* a mask of the routines answered in one go (game_native2.h) */
        if (o) g_onepass = (int)strtol(o, NULL, 0) & ONEPASS_BUILT;
#if DG_G2
        smc_env(); /* SA_SMALL_CHECK (platform/host/smallcheck.h) */
        unc_env(); /* SA_UNSEEN_CHECK (platform/host/unseencheck.h) */
#endif
    }
#endif
    if (UNLIKELY(!g_g2_bits_ready)) {
        for (unsigned i = 0; i < G2_N; i++) g_g2_bits[(k_g2[i].pc >> 6) & 127u] |= 1u << ((k_g2[i].pc >> 1) & 31u);
        g_g2_bits_ready = 1;
    }
    if (!((g_g2_bits[(pc >> 6) & 127u] >> ((pc >> 1) & 31u)) & 1u)) return 0;
    unsigned lo = 0, hi = G2_N;
    while (lo < hi) {
        unsigned mid = (lo + hi) / 2;
        if (k_g2[mid].pc < pc) lo = mid + 1;
        else hi = mid;
    }
    if (lo >= G2_N || k_g2[lo].pc != pc) return 0;
    const G2Block *b = &k_g2[lo];
#ifndef __3DS__
    if (!(fam_mask & (1u << b->range))) return 0;
    g_g2_lookups++;
#endif
    const G2Range *rg = &k_g2_ranges[b->range];
    if (!recomp_code_ok(rg->lo, rg->bytes, rg->hash, &g_g2_epoch[b->range], &g_g2_ok[b->range])) return 0;
    if (b->range == R_ATAN || b->range == R_ASIN || b->range == R_ATAN2 || b->range == R_WRAP) {
        /* split, poly and scalbn run inline: their ranges too (asin, atan2: atanf's; the wrapper: atan2's) */
        for (unsigned k = b->range == R_ATAN ? R_SCAL : R_ATAN; k <= R_LMSP; k++)
            if (!recomp_code_ok(k_g2_ranges[k].lo, k_g2_ranges[k].bytes, k_g2_ranges[k].hash, &g_g2_epoch[k], &g_g2_ok[k]))
                return 0;
        if (b->range == R_WRAP &&
            !recomp_code_ok(k_g2_ranges[R_ATAN2].lo, k_g2_ranges[R_ATAN2].bytes, k_g2_ranges[R_ATAN2].hash,
                            &g_g2_epoch[R_ATAN2], &g_g2_ok[R_ATAN2]))
            return 0;
    }
    fe->n = 1;  /* the block checks the slice itself */
    fe->fn = b->fn;
#ifdef SA_HWTEST
    WH_FILL_FINE(fe, k_g2_wh[b->range]);
#endif
    return 1;
}

#if WHOLE_BUILT
/* ---- the called forms, for the whole functions (whole.h WholeCalled) ----
 * What the blocks above answer in one go, without their ways out. A call that needs their steps is refused with nothing written.
 * The self-test's builds have none: there every call goes to the blocks, which it compares with the interpreter. */
#ifndef G2_SELFTEST
#define G2C_DONE(id, left, n) do { NATIVE_INSNS(c, (n)); G2_STAT(id, (n)); return (left) - (n); } while (0)

/* 0x8C10D038 (g2_atan2w, and g2_atan2w_out for what the arc in one pass does not cover) */
static __attribute__((noinline)) s32 g2c_atan2w_out(Sh4 *restrict c, s32 left) {
    if (UNLIKELY((c->fpscr & (FPSCR_PR | FPSCR_SZ)) || TEST_EXIT())) return WHOLE_REFUSED;
    const s32 n = lm_atan2_run(c, left, 1);
    if (UNLIKELY(!n)) return WHOLE_REFUSED;
    G2C_DONE(G2_ATAN2W, left, n);
}
static s32 g2c_atan2w(Sh4 *restrict c, s32 left) {
    c->slice_left = left; /* ar_ready asks it */
    if (LIKELY(ar_ready(c))) {
        const s32 n = ar_atan2(c, 1);
        if (LIKELY(n)) G2C_DONE(G2_ATAN2W, left, n);
    }
    return g2c_atan2w_out(c, left);
}

/* 0x8C10E4EC (g2_asin): the arc in one pass; what it does not cover (above 1, no number) goes to the block */
static s32 g2c_asin(Sh4 *restrict c, s32 left) {
    c->slice_left = left;
    if (UNLIKELY(!ar_ready(c))) return WHOLE_REFUSED;
    const s32 n = ar_asin(c);
    if (UNLIKELY(!n)) return WHOLE_REFUSED;
    G2C_DONE(G2_ASIN, left, n);
}

/* (game_native2.h) */
int g2_arc_tan2(Sh4 *c) {
    const s32 left = c->slice_left, v = g2c_atan2w(c, WHOLE_ROOM);
    c->slice_left = left;
    return v != WHOLE_REFUSED;
}
int g2_arc_sin(Sh4 *c) {
    const s32 left = c->slice_left, v = g2c_asin(c, WHOLE_ROOM);
    c->slice_left = left;
    return v != WHOLE_REFUSED;
}

/* 0x8C605CEC and 0x8C605D4A (g2_kctx) */
FORCEINLINE s32 g2c_kctx(Sh4 *restrict c, s32 left, const int restore) {
    if (UNLIKELY(!WHOLE_KEY(ONEPASS_ON(ONEPASS_CONTEXT)) || TEST_EXIT())) return WHOLE_REFUSED;
    TO_MARK(c, restore);
    const s32 n = kx_copy(c, restore, left);
    if (UNLIKELY(!n)) return WHOLE_REFUSED;
    G2C_DONE(G2_KCTX, left, n);
}
static s32 g2c_kctx_load(Sh4 *restrict c, s32 left) { return g2c_kctx(c, left, 0); }
static s32 g2c_kctx_store(Sh4 *restrict c, s32 left) { return g2c_kctx(c, left, 1); }

/* The model draw (g2_model): md_run tells its entries by c->pc, so each has a form that writes it. A draw whose stage left
 * elsewhere, or whose slice wants the steps, has written the state of that place, in the middle of the draw: the game goes on
 * there, and the caller leaves (one draw in thirty where it is commonest). */
static __attribute__((noinline)) s32 g2c_model(Sh4 *restrict c, s32 left, u32 pc) {
    DNX(DN(DN_MD_RUN); DN(DN_MD_ENTRY);)
    if (UNLIKELY(!WHOLE_KEY(ONEPASS_ON(ONEPASS_MODEL)) || TEST_EXIT() || (c->fpscr & (FPSCR_PR | FPSCR_SZ)))) return WHOLE_REFUSED;
    const int tails = TO_HERE(c, pc); /* tailsonce.h */
    if (pc != 0x8C037108u) {
        const u32 hidden = mem_read32(0x8C754E08u);     /* nothing is drawn while this word is set: rts */
        if (hidden && left >= 6) {
            c->r[0] = hidden;
            SETT(0);
            G2C_DONE(G2_MODEL, left, 6);
        }
        if (UNLIKELY(tails) && left >= 6 && to_model(c)) { /* Tails lies there already */
            c->r[0] = 1;
            SETT(0);
            G2C_DONE(G2_MODEL, left, 6);
        }
    }
    const u32 ret = c->pr;
    c->pc = pc;
    c->slice_left = left;
    const int done = md_run(c);
    if (UNLIKELY(tails) && g_to.open) to_drew(c);
    if (LIKELY(c->pc == ret)) return c->slice_left;
    return !done && c->pc == pc ? WHOLE_REFUSED : WHOLE_LEFT;
}
static s32 g2c_model0(Sh4 *restrict c, s32 left) { return g2c_model(c, left, 0x8C03700Cu); }
static s32 g2c_model1(Sh4 *restrict c, s32 left) { return g2c_model(c, left, 0x8C037098u); }
static s32 g2c_model2(Sh4 *restrict c, s32 left) { return g2c_model(c, left, 0x8C037108u); }
#endif

const WholeCalledRow k_g2_called[] = {
#ifndef G2_SELFTEST
    {g2_model, g2c_model0, 0x8C03700Cu}, {g2_model, g2c_model1, 0x8C037098u}, {g2_model, g2c_model2, 0x8C037108u},
    {g2_atan2w, g2c_atan2w, 0}, {g2_asin, g2c_asin, 0},
    {g2_kctx, g2c_kctx_load, 0x8C605CECu}, {g2_kctx, g2c_kctx_store, 0x8C605D4Au},
#endif
    {NULL, NULL, 0},
};
#endif /* WHOLE_BUILT */

/* ---- host self-test --------------------------------------------------------- */

#ifdef G2_SELFTEST
/* Sampled runs of each family (the first SA_G2_FIRST, default 256, then
 * every SA_G2_EVERY-th, default 4096; SA_G2_ONLY=names: of those families
 * alone, as g2_normals) run natively, then again in the interpreter from the
 * state before; the program goes on from the interpreter's state. Compared:
 * the CPU (every register, T, macl, mach, pr, fpul, fr/xf, pc, slice, stop),
 * main RAM, the store queues, QACR0/1, the store counter's advance,
 * c->irq_dirty, the idle detector (the rules of g2st_idle_cmp) and every
 * store-queue flush (address, target, the 8 words). A run that hit watched
 * code, or whose c->irq_dirty changed through hardware it touched, cannot be
 * replayed and is skipped.
 * g2_normals answers a whole routine and mostly does not fit the exact
 * engine's one-line slices: its checks run in a slice long enough and are then
 * taken back, and the call goes on natively in the slice it has.
 * SA_G2_LIGHT=1: every other run is checked too, of the families that write
 * only words known before the run (g2st_windows): those words' surroundings
 * in place of all of main RAM (g2_light). */
static const char *const k_g2st_name[G2_COUNT] = {"g2_mesh", "g2_walk", "g2_model", "g2_kctx", "g2_atan",
                                                   "g2_scalbn", "g2_asin", "g2_atan2", "g2_atan2w", "g2_normals"};
static struct { u32 calls, checks, fails, skips, single; u64 insns; } g_g2st[G2_COUNT];
#define G2ST_LONG 0x20000000
static u32 g_g2st_every = 4096, g_g2st_first = 256, g_g2st_reported;
static const char *g_g2st_only;
static int g_g2st_light;                                /* SA_G2_LIGHT=1: g2_light */
static struct { u32 runs, fails, skips; } g_g2st_l[G2_COUNT];
static u8 *g_g2st_ram0, *g_g2st_ram1;
static int g_g2st_on; /* inside a checked run: flushes are logged */

typedef struct { u32 a, dst, w[8]; } G2Flush;
#define G2_FLUSH_MAX 64
static G2Flush g_g2st_log[2][G2_FLUSH_MAX];
static u32 g_g2st_nlog[2];

static void g2_flush_log(int side, u32 a) {
    if (!g_g2st_on) return;
    u32 n = g_g2st_nlog[side]++;
    if (n >= G2_FLUSH_MAX) return;
    G2Flush *f = &g_g2st_log[side][n];
    const u32 sq = (a >> 5) & 1;
    f->a = a;
    f->dst = (((sh4_qacr((int)sq) >> 2) & 7) << 26) | (a & 0x03FFFFE0u);
    memcpy(f->w, &g_sq[sq * 8], sizeof f->w);
}

/* The reference: one interpreted instruction, except that a pref whose queue
 * goes to the TA is logged and not sent (the native run sent it). */
static void g2st_ref_step(Sh4 *c) {
    const u16 op = mem_fetch16(c->pc);
    if ((op & 0xF0FFu) == 0x0083u) {
        const u32 a = c->r[(op >> 8) & 15];
        if ((a & 0xFC000000u) == 0xE0000000u) {
            g2_flush_log(1, a);
            const u32 dst = (((sh4_qacr((int)((a >> 5) & 1)) >> 2) & 7) << 26) | (a & 0x03FFFFE0u);
            if (dst >= 0x10000000u && dst < 0x14000000u) {
                c->cur_pc = c->pc;
                c->pc += 2;
                c->slice_left--;
                return;
            }
        }
    }
    sh4_step1_body(c);
}

static void g2st_report(void) {
    for (int k = 0; k < G2_COUNT; k++)
        printf("selftest %-16s calls %10u insns %12llu checks %7u fails %u skips %u single %u\n", k_g2st_name[k],
               (unsigned)g_g2st[k].calls, (unsigned long long)g_g2st[k].insns, (unsigned)g_g2st[k].checks,
               (unsigned)g_g2st[k].fails, (unsigned)g_g2st[k].skips, (unsigned)g_g2st[k].single);
    for (int k = 0; k < G2_COUNT; k++)
        if (g_g2st_l[k].runs)
            printf("selftest: %u light checks of %s, %u fails, %u skips\n", (unsigned)g_g2st_l[k].runs, k_g2st_name[k],
                   (unsigned)g_g2st_l[k].fails, (unsigned)g_g2st_l[k].skips);
}

#define G2ST_CMP(field) do { if (a->field != b->field) { if (g_g2st_reported < 40) printf("  %s: native %08X interp %08X\n", #field, (unsigned)a->field, (unsigned)b->field); bad = 1; } } while (0)

static int g2st_compare(const Sh4 *a, const Sh4 *b) {
    int bad = 0;
    for (int i = 0; i < 16; i++) G2ST_CMP(r[i]);
    for (int i = 0; i < 8; i++) G2ST_CMP(r_bank[i]);
    G2ST_CMP(sr); G2ST_CMP(gbr); G2ST_CMP(vbr); G2ST_CMP(ssr); G2ST_CMP(spc); G2ST_CMP(sgr); G2ST_CMP(dbr);
    G2ST_CMP(mach); G2ST_CMP(macl); G2ST_CMP(pr); G2ST_CMP(pc); G2ST_CMP(fpscr); G2ST_CMP(fpul);
    for (int i = 0; i < 16; i++) G2ST_CMP(fr[i]);
    for (int i = 0; i < 16; i++) G2ST_CMP(xf[i]);
    G2ST_CMP(slice_left);
    G2ST_CMP(stop); G2ST_CMP(sleeping);
    return bad;
}

/* The idle detector after a run: eq = no store since its last reset (the store
 * counters themselves differ between engines: native segments count once). */
typedef struct { u32 target, valid, passes, eq, snap[IDLE_WORDS]; u64 exits; } G2Idle;

static void g2st_idle(const Sh4 *c, G2Idle *s) {
    s->target = c->idle_target;
    s->valid = (u32)c->idle_valid;
    s->passes = c->idle_passes;
    s->eq = c->idle_stores == c->mem_stores;
    memcpy(s->snap, c->idle_snap, sizeof s->snap);
    s->exits = c->idle_exits;
}

/* The same future for the detector: a state with a store since its last reset is reset by the next check whatever
 * else it holds, so two such states are equal; so are one of them and a state
 * that has just reset at a back edge the block skips because its loop body
 * stores (no store yet, valid 0, passes 0). Otherwise every field counts, the
 * snapshot while it is valid. Idle exits always count. */
static int g2st_idle_cmp(const G2Idle *a, const G2Idle *b) {
    int bad = a->exits != b->exits;
    const int same = a->eq == b->eq && a->target == b->target && a->valid == b->valid && a->passes == b->passes &&
                     !(a->valid && memcmp(a->snap, b->snap, sizeof a->snap));
    if (a->eq != b->eq) {
        const G2Idle *z = a->eq ? a : b;
        bad |= z->valid || z->passes;
    } else if (a->eq) bad |= !same;
    if (bad && g_g2st_reported < 40)
        printf("  idle detector: native target %08X valid %u passes %u eq %u exits %llu, interp target %08X valid %u"
               " passes %u eq %u exits %llu\n", (unsigned)a->target, (unsigned)a->valid, (unsigned)a->passes,
               (unsigned)a->eq, (unsigned long long)a->exits, (unsigned)b->target, (unsigned)b->valid,
               (unsigned)b->passes, (unsigned)b->eq, (unsigned long long)b->exits);
    return bad;
}

/* The windows of main RAM that hold every word a run of family k from the state c can write; returns how many (0: the
 * family has no such list and takes no light check). */
typedef struct { u32 at, n; } G2Win;
#define G2ST_LW 8
#define G2ST_LBYTES 0x12000u
static void g2st_window(G2Win *w, u32 *n, u32 a, u32 bytes) {
    const u32 o = OP_OFF(a);
    w[(*n)++] = (G2Win){o < RAM_SIZE - bytes ? o : RAM_SIZE - bytes, bytes};
}
static u32 g2st_word(u32 o) { u32 v; memcpy(&v, g_ram_arr + OP_OFF(o), 4); return v; }
static u32 g2st_windows(const Sh4 *c, int k, G2Win *w) {
    u32 n = 0;
    if (k == G2_KCTX) {         /* the two ends of the copies, the pointers, the flags */
        g2st_window(w, &n, KX_P - 32u, 96);
        g2st_window(w, &n, KX_PA - 32u, 96);
        g2st_window(w, &n, KX_FL - 32u, 96);
        g2st_window(w, &n, g2st_word(KX_PA) + 0x90u - 40u, 96);
        g2st_window(w, &n, g2st_word(KX_PB) - 32u, 96);
    } else if (k == G2_MESH || k == G2_MODEL) {
        /* the draw's own words, the stack, the vertices (their alpha), the line of each list that a header can go to */
        const u32 nv = g2st_word(c->r[4] + 8u);
        g2st_window(w, &n, c->gbr - 32u, 0xC0);
        g2st_window(w, &n, 0x8C890040u, 0x40);
        g2st_window(w, &n, 0x8C6733C0u, 0x20);
        g2st_window(w, &n, c->r[15] - 32u, 64);
        g2st_window(w, &n, g2st_word(c->gbr + 60u), nv < 0x1000u ? 16u * nv + 128u : 0x10080u);
        for (u32 i = 0; i < 2; i++) {
            const u32 l = g2st_word(0x8C890054u + 4u * i);
            if ((l >> 26 & 7u) == 3u) g2st_window(w, &n, (l & ~31u) - 32u, 96);
        }
    } else if (k == G2_ASIN || k == G2_ATAN2 || k == G2_ATAN2W) {       /* the frame, errno */
        g2st_window(w, &n, c->r[15] - 128u, 160);
        g2st_window(w, &n, 0x8C000000u + AR_ERR - 16u, 48);
    }
    return n;
}

/* One run against the interpreter without the 16 MB: the windows in their place. */
static void g2_light(Sh4 *c, G2Core core, int k) {
    G2Win w[G2ST_LW];
    static u8 w0[G2ST_LBYTES], w1[G2ST_LBYTES];
    u32 sq0[16], sq1[16], at = 0;
    const u32 nw = g2st_windows(c, k, w);
    if (!nw) { core(c); return; }
    for (u32 i = 0; i < nw; at += w[i++].n) memcpy(w0 + at, g_ram_arr + w[i].at, w[i].n);
    memcpy(sq0, g_sq, sizeof sq0);
    const u32 qa0 = g_p4[0][14], qb0 = g_p4[0][15], steps0 = g_g2st_steps, flushes0 = g_g2st_flushes;
    const Sh4 c0 = *c;
    g_g2st_nlog[0] = g_g2st_nlog[1] = 0;
    g_g2st_on = 1;
    core(c);
    g_g2st_on = 0;
    const Sh4 c1 = *c;
    g_g2st_l[k].runs++;
    const int stop_only = c1.stop && g_g2st_steps == steps0 && g_g2st_flushes == flushes0;
    if (c1.code_gen != c0.code_gen || (c1.irq_dirty != c0.irq_dirty && !stop_only)) { g_g2st_l[k].skips++; return; }
    G2Idle idle1, idle2;
    g2st_idle(c, &idle1);
    at = 0;
    for (u32 i = 0; i < nw; at += w[i++].n) memcpy(w1 + at, g_ram_arr + w[i].at, w[i].n);
    at = 0;
    for (u32 i = 0; i < nw; at += w[i++].n) memcpy(g_ram_arr + w[i].at, w0 + at, w[i].n);
    memcpy(sq1, g_sq, sizeof sq1);
    const u32 qa1 = g_p4[0][14], qb1 = g_p4[0][15];
    memcpy(g_sq, sq0, sizeof sq0);
    g_p4[0][14] = qa0;
    g_p4[0][15] = qb0;
    *c = c0;
    const s32 ran = c0.slice_left - c1.slice_left;
    g_g2st_on = 1;
    while (c0.slice_left - c->slice_left < ran && !c->stop) g2st_ref_step(c);
    g_g2st_on = 0;
    g2st_idle(c, &idle2);
    int bad = g2st_compare(&c1, c) | (c1.mem_stores != c->mem_stores) | (c1.irq_dirty != c->irq_dirty) |
              g2st_idle_cmp(&idle1, &idle2);
    bad |= memcmp(sq1, g_sq, sizeof sq1) != 0 || qa1 != g_p4[0][14] || qb1 != g_p4[0][15];
    bad |= g_g2st_nlog[0] != g_g2st_nlog[1] ||
           memcmp(g_g2st_log[0], g_g2st_log[1], (g_g2st_nlog[0] < G2_FLUSH_MAX ? g_g2st_nlog[0] : G2_FLUSH_MAX) * sizeof(G2Flush));
    at = 0;
    for (u32 i = 0; i < nw; at += w[i++].n) bad |= memcmp(w1 + at, g_ram_arr + w[i].at, w[i].n) != 0;
    if (bad && g_g2st_l[k].fails++ < 40)
        printf("selftest MISMATCH %s (light) at %08X (run %u, %d insns)\n", k_g2st_name[k], (unsigned)c0.pc,
               (unsigned)g_g2st_l[k].runs, (int)ran);
}

static void g2_selftest(Sh4 *c, G2Core core, int k) {
    if (!g_g2st_ram0) {
        g_g2st_ram0 = (u8 *)malloc(RAM_SIZE);
        g_g2st_ram1 = (u8 *)malloc(RAM_SIZE);
        if (!g_g2st_ram0 || !g_g2st_ram1) { printf("selftest: out of memory\n"); exit(1); }
        if (getenv("SA_G2_EVERY")) g_g2st_every = (u32)atoi(getenv("SA_G2_EVERY"));
        if (getenv("SA_G2_FIRST")) g_g2st_first = (u32)atoi(getenv("SA_G2_FIRST"));
        if (!g_g2st_every) g_g2st_every = 1;
        g_g2st_only = getenv("SA_G2_ONLY");
        g_g2st_light = getenv("SA_G2_LIGHT") && atoi(getenv("SA_G2_LIGHT"));
        atexit(g2st_report);
    }
    const u32 n = g_g2st[k].calls++;
    if (!(n < g_g2st_first || n % g_g2st_every == 0) || (g_g2st_only && !strstr(g_g2st_only, k_g2st_name[k]))) {
        const s32 before = c->slice_left;
        if (g_g2st_light && !(g_g2st_only && !strstr(g_g2st_only, k_g2st_name[k]))) g2_light(c, core, k);
        else core(c);
        g_g2st[k].insns += (u64)(before - c->slice_left);
        return;
    }
    Sh4 c0 = *c;
    u32 sq0[16], sq1[16];
    memcpy(sq0, g_sq, sizeof(sq0));
    const u32 qa0 = g_p4[0][14], qb0 = g_p4[0][15];
    memcpy(g_g2st_ram0, g_ram_arr, RAM_SIZE);
    const u32 gen0 = c->code_gen;
    const int irq0 = c->irq_dirty;
    const u32 it0 = c->idle_target, is0 = c->idle_stores, ip0 = c->idle_passes, ms0 = c->mem_stores;
    const int iv0 = c->idle_valid;
    const u64 ix0 = c->idle_exits;
    u32 isnap0[IDLE_WORDS];
    memcpy(isnap0, c->idle_snap, sizeof(isnap0));
    const int whole = k == G2_NORMALS;                  /* checked in a long slice, then taken back (above) */
    if (whole) c->slice_left = G2ST_LONG;
    const Sh4 cw = *c;
    const u32 steps0 = g_g2st_steps, flushes0 = g_g2st_flushes;
    g_g2st_nlog[0] = g_g2st_nlog[1] = 0;
    g_g2st_on = 1;
    core(c);
    g_g2st_on = 0;
    const Sh4 c1 = *c;
    const int irq1 = c->irq_dirty;
    /* c->irq_dirty may move through hardware the run touched (not replayable),
     * or only through the block's own stop (idle_check): a stop with no
     * interpreted instruction and no flush is checked too */
    const int stop_only = c1.stop && g_g2st_steps == steps0 && g_g2st_flushes == flushes0;
    if (c->code_gen != gen0 || (irq1 != irq0 && !stop_only)) {
        g_g2st[k].skips++;
        if (!whole) return;
        c0.code_gen = c->code_gen;                      /* (what a watched line's write did stays done) */
        c0.irq_dirty = irq1;
        goto back;
    }
    G2Idle idle1;
    g2st_idle(c, &idle1);
    const u32 ms1 = c->mem_stores;
    memcpy(sq1, g_sq, sizeof(sq1));
    const u32 qa1 = g_p4[0][14], qb1 = g_p4[0][15];
    memcpy(g_g2st_ram1, g_ram_arr, RAM_SIZE);
    const s32 ran = cw.slice_left - c1.slice_left;
    g_g2st[k].insns += (u64)ran;
    if (ran == 1) g_g2st[k].single++;
    /* the reference: the interpreter from the same state, for as many instructions */
    *c = cw;
    memcpy(g_sq, sq0, sizeof(sq0));
    g_p4[0][14] = qa0;
    g_p4[0][15] = qb0;
    memcpy(g_ram_arr, g_g2st_ram0, RAM_SIZE);
    c->idle_target = it0;
    c->idle_stores = is0;
    c->idle_passes = ip0;
    c->idle_valid = iv0;
    c->mem_stores = ms0;
    c->idle_exits = ix0;
    memcpy(c->idle_snap, isnap0, sizeof(isnap0));
    c->irq_dirty = irq0;
    g_g2st_on = 1;
    while (cw.slice_left - c->slice_left < ran && !c->stop) g2st_ref_step(c);
    g_g2st_on = 0;
    g_g2st[k].checks++;
    int bad = g2st_compare(&c1, c);
    G2Idle idle2;
    g2st_idle(c, &idle2);
    bad |= g2st_idle_cmp(&idle1, &idle2);
    if (c->irq_dirty != irq1) {
        bad = 1;
        if (g_g2st_reported < 40) printf("  c->irq_dirty: native %d interp %d\n", irq1, (int)c->irq_dirty);
    }
    if (ms1 - ms0 != c->mem_stores - ms0) {
        bad = 1;
        if (g_g2st_reported < 40) printf("  stores: native %u interp %u\n", (unsigned)(ms1 - ms0), (unsigned)(c->mem_stores - ms0));
    }
    if (memcmp(sq1, g_sq, sizeof(sq1))) {
        bad = 1;
        if (g_g2st_reported < 40) printf("  store queues differ\n");
    }
    if (qa1 != g_p4[0][14] || qb1 != g_p4[0][15]) {
        bad = 1;
        if (g_g2st_reported < 40)
            printf("  QACR: native %08X %08X interp %08X %08X\n", (unsigned)qa1, (unsigned)qb1, (unsigned)g_p4[0][14],
                   (unsigned)g_p4[0][15]);
    }
    if (g_g2st_nlog[0] != g_g2st_nlog[1] ||
        memcmp(g_g2st_log[0], g_g2st_log[1], (g_g2st_nlog[0] < G2_FLUSH_MAX ? g_g2st_nlog[0] : G2_FLUSH_MAX) * sizeof(G2Flush))) {
        bad = 1;
        if (g_g2st_reported < 40)
            printf("  flushes: native %u interp %u (or their words differ)\n", (unsigned)g_g2st_nlog[0], (unsigned)g_g2st_nlog[1]);
    }
    if (memcmp(g_g2st_ram1, g_ram_arr, RAM_SIZE)) {
        bad = 1;
        if (g_g2st_reported < 40)
            for (u32 i = 0, shown = 0; i < RAM_SIZE && shown < 8; i++)
                if (g_g2st_ram1[i] != g_ram_arr[i]) {
                    printf("  RAM %08X: native %02X interp %02X\n", (unsigned)(0x8C000000u + i), g_g2st_ram1[i], g_ram_arr[i]);
                    shown++;
                }
    }
    if (bad) {
        g_g2st[k].fails++;
        if (g_g2st_reported++ < 40)
            printf("selftest MISMATCH %s at %08X (call %u, %d insns)\n", k_g2st_name[k], (unsigned)c0.pc, (unsigned)n, (int)ran);
        fflush(stdout);
    }
    if (!whole) return; /* continue from the interpreter's state */
back:
    *c = c0;
    memcpy(g_ram_arr, g_g2st_ram0, RAM_SIZE);
    memcpy(g_sq, sq0, sizeof(sq0));
    core(c);
}
#endif /* G2_SELFTEST */

#endif /* NO_NATIVE_GAME2 */

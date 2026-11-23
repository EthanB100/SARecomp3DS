/* SH-4 instruction handlers, shared by the interpreter (sh4.c) and the
 * generated recompiled blocks (source/recomp). Every handler takes the opcode
 * as an argument, so a call with a constant opcode inlines into specialised
 * code. */
#pragma once

#include "core/sh4.h"
#include "core/hw/mem.h"

#include <math.h>

/* The handlers' guest stores (mem_write8c, mem_write16c, mem_write32c below): the store counter
 * through c (sh4.h: code that holds c reaches the CPU's engine fields through it, never through
 * g_cpu), then the store. mem.h's mem_write8/16/32 count through g_cpu, for code without a CPU
 * pointer. */
FORCEINLINE void sh4_write8(Sh4 *c, u32 a, u8 v) { c->mem_stores++; (void)mem_w8(a, v); }
FORCEINLINE void sh4_write16(Sh4 *c, u32 a, u16 v) { c->mem_stores++; (void)mem_w16(a, v); }
FORCEINLINE void sh4_write32(Sh4 *c, u32 a, u32 v) { c->mem_stores++; (void)mem_w32(a, v); }

#ifdef SA_CENSUS
/* The native-port census (census.h): the handlers' loads and stores report to it. Device-side code (dc_hw.c,
 * hle.c, the DMA engines) calls mem_read32 and friends directly and is not reported. The PC-relative literal
 * loads below use the plain accessors in parentheses (not expanded by the macros). */
#include "core/census.h"
static inline u8 cs_rd8(u32 a) { u8 v = mem_read8(a); CS(cs_ld(a, 1, v)); return v; }
static inline u16 cs_rd16(u32 a) { u16 v = mem_read16(a); CS(cs_ld(a, 2, v)); return v; }
static inline u32 cs_rd32(u32 a) { u32 v = mem_read32(a); CS(cs_ld(a, 4, v)); return v; }
static inline void cs_wr8(u32 a, u8 v) { CS(cs_st(a, 1, v)); mem_write8(a, v); }
static inline void cs_wr16(u32 a, u16 v) { CS(cs_st(a, 2, v)); mem_write16(a, v); }
static inline void cs_wr32(u32 a, u32 v) { CS(cs_st(a, 4, v)); mem_write32(a, v); }
static inline void cs_wr8c(Sh4 *c, u32 a, u8 v) { CS(cs_st(a, 1, v)); sh4_write8(c, a, v); }
static inline void cs_wr16c(Sh4 *c, u32 a, u16 v) { CS(cs_st(a, 2, v)); sh4_write16(c, a, v); }
static inline void cs_wr32c(Sh4 *c, u32 a, u32 v) { CS(cs_st(a, 4, v)); sh4_write32(c, a, v); }
/* a file that has its own accessors for these handlers (idle_skip.c) keeps them */
#ifndef mem_read8
#define mem_read8(a) cs_rd8(a)
#define mem_read16(a) cs_rd16(a)
#define mem_read32(a) cs_rd32(a)
#define mem_write8(a, v) cs_wr8(a, v)
#define mem_write16(a, v) cs_wr16(a, v)
#define mem_write32(a, v) cs_wr32(a, v)
#endif
#ifndef mem_write8c
#define mem_write8c(c, a, v) cs_wr8c(c, a, v)
#define mem_write16c(c, a, v) cs_wr16c(c, a, v)
#define mem_write32c(c, a, v) cs_wr32c(c, a, v)
#endif
#else
#include "core/census.h"
#endif
/* a file that has its own store accessors for these handlers (idle_skip.c) keeps them */
#ifndef mem_write8c
#define mem_write8c(c, a, v) sh4_write8(c, a, v)
#define mem_write16c(c, a, v) sh4_write16(c, a, v)
#define mem_write32c(c, a, v) sh4_write32(c, a, v)
#endif

/* Stale generated code must not build. source/recomp is generated and not in
 * git, so nothing else notices when it predates a change here or in a
 * template of tools/recomp/sh4gen_v2.py, and stale blocks compute differently from
 * the interpreter and the native blocks (the gate and every replay then
 * fail, or a 3DS recording comes from a build the repo cannot reproduce):
 * - Blocks generated before the fsca table call libm sin/cos (in the guest's
 *   rounding mode, and UCRT and newlib can differ). No file that includes
 *   this header may use them: libm results are not the same on every host.
 * - tools/recomp/sh4recomp.py writes "#define SH4GEN_ABI n" at the top of every
 *   block file. Bump SH4_OPS_ABI here and ABI in sh4recomp.py together
 *   whenever generated code from before the change would compute something
 *   different (a template, or an inline helper here, changed its result). */
#pragma GCC poison sin cos
/* - The untimed set (F2 of the fast engine: tools/recomp/sh4recomp.py --untimed into source/recomp_fast,
 *   docs/design/fast-generated-set.md) is stamped with bit 0x100 on top (SH4GEN_ABI 259), and a build that links it has
 *   -DSA_FAST_UNTIMED (./build.sh, the F2 host runner): the two sets never mix in one build. */
#if defined(SA_FAST_SLICES)
#define SH4_OPS_ABI 515      /* --untimed --slices: bit 0x200 */
#elif defined(SA_FAST_UNTIMED)
#define SH4_OPS_ABI 259
#else
#define SH4_OPS_ABI 3
#endif
#if defined(SH4GEN_ABI) && SH4GEN_ABI != SH4_OPS_ABI
#if defined(SA_FAST_UNTIMED)
#error "this build (-DSA_FAST_UNTIMED, -DSA_FAST_SLICES for the --slices set) links the untimed set: regenerate source/recomp_fast with tools/regen_tables.sh --untimed [--slices] (docs/design/fast-generated-set.md)"
#elif SH4GEN_ABI == 259 || SH4GEN_ABI == 515
#error "an untimed generated file (source/recomp_fast) in a build without -DSA_FAST_UNTIMED (docs/design/fast-generated-set.md)"
#else
#error "source/recomp was generated for another sh4_ops.h: regenerate it with tools/recomp/sh4recomp.py (docs/design/threaded-tier.md)"
#endif
#endif

typedef void (*OpFn)(Sh4 *c, u16 op);
extern OpFn g_ops[65536];

#define RN ((op >> 8) & 15)
#define RM ((op >> 4) & 15)
#define R  c->r
#define T_GET (c->sr & SR_T)
#define T_SET(x) do { if (x) c->sr |= SR_T; else c->sr &= ~SR_T; } while (0)
#define SIMM8 ((s32)(s8)(op & 0xFF))
#define UIMM8 ((u32)(op & 0xFF))

static inline f32 FR(Sh4 *c, int n) { return u2f(c->fr[n]); }
static inline void FR_SET(Sh4 *c, int n, f32 v) { c->fr[n] = f2u(v); }
static inline f64 DR(Sh4 *c, int n) { return u2d(((u64)c->fr[n] << 32) | c->fr[n + 1]); }
static inline void DR_SET(Sh4 *c, int n, f64 v) {
    u64 u = d2u(v);
    c->fr[n] = (u32)(u >> 32);
    c->fr[n + 1] = (u32)u;
}

/* ---- control register helpers ------------------------------------------ */

static inline void swap_gpr_bank(Sh4 *c) {
    for (int i = 0; i < 8; i++) {
        u32 t = c->r[i]; c->r[i] = c->r_bank[i]; c->r_bank[i] = t;
    }
}



/* Banked register access for STC/LDC Rm_BANK: the bank NOT currently active. */
static inline u32 *bank_reg(Sh4 *c, int idx) { return &c->r_bank[idx]; }

/* ---- delay slot -------------------------------------------------------- */

static inline void exec_slot(Sh4 *c, u32 target) {
    u32 slot = c->cur_pc + 2;
    u16 op = mem_fetch16(slot);
    c->cur_pc = slot;
    CS(cs_exec(slot));
    c->in_delay_slot = 1;
    g_ops[op](c, op);
    c->in_delay_slot = 0;
    c->pc = target;
    c->slice_left--;
}

/* ---- data transfer ----------------------------------------------------- */

static inline __attribute__((always_inline)) void op_mov_imm(Sh4 *c, u16 op) { R[RN] = (u32)SIMM8; }
static inline __attribute__((always_inline)) void op_movw_pc(Sh4 *c, u16 op) { R[RN] = (u32)(s32)(s16)(mem_read16)(c->cur_pc + 4 + (op & 0xFF) * 2); }
static inline __attribute__((always_inline)) void op_movl_pc(Sh4 *c, u16 op) { R[RN] = (mem_read32)(((c->cur_pc + 4) & ~3u) + (op & 0xFF) * 4); }
static inline __attribute__((always_inline)) void op_mov(Sh4 *c, u16 op) { R[RN] = R[RM]; }
static inline __attribute__((always_inline)) void op_movb_st(Sh4 *c, u16 op) { mem_write8c(c, R[RN], (u8)R[RM]); }
static inline __attribute__((always_inline)) void op_movw_st(Sh4 *c, u16 op) { mem_write16c(c, R[RN], (u16)R[RM]); }
static inline __attribute__((always_inline)) void op_movl_st(Sh4 *c, u16 op) { mem_write32c(c, R[RN], R[RM]); }
static inline __attribute__((always_inline)) void op_movb_ld(Sh4 *c, u16 op) { R[RN] = (u32)(s32)(s8)mem_read8(R[RM]); }
static inline __attribute__((always_inline)) void op_movw_ld(Sh4 *c, u16 op) { R[RN] = (u32)(s32)(s16)mem_read16(R[RM]); }
static inline __attribute__((always_inline)) void op_movl_ld(Sh4 *c, u16 op) { R[RN] = mem_read32(R[RM]); }
static inline __attribute__((always_inline)) void op_movb_dec(Sh4 *c, u16 op) { u32 a = R[RN] - 1; mem_write8c(c, a, (u8)R[RM]); R[RN] = a; }
static inline __attribute__((always_inline)) void op_movw_dec(Sh4 *c, u16 op) { u32 a = R[RN] - 2; mem_write16c(c, a, (u16)R[RM]); R[RN] = a; }
static inline __attribute__((always_inline)) void op_movl_dec(Sh4 *c, u16 op) { u32 a = R[RN] - 4; mem_write32c(c, a, R[RM]); R[RN] = a; }
static inline __attribute__((always_inline)) void op_movb_inc(Sh4 *c, u16 op) { int n = RN, m = RM; u32 v = (u32)(s32)(s8)mem_read8(R[m]); if (n != m) R[m] += 1; R[n] = v; }
static inline __attribute__((always_inline)) void op_movw_inc(Sh4 *c, u16 op) { int n = RN, m = RM; u32 v = (u32)(s32)(s16)mem_read16(R[m]); if (n != m) R[m] += 2; R[n] = v; }
static inline __attribute__((always_inline)) void op_movl_inc(Sh4 *c, u16 op) { int n = RN, m = RM; u32 v = mem_read32(R[m]); if (n != m) R[m] += 4; R[n] = v; }
static inline __attribute__((always_inline)) void op_movb_r0st(Sh4 *c, u16 op) { mem_write8c(c, R[RN] + R[0], (u8)R[RM]); }
static inline __attribute__((always_inline)) void op_movw_r0st(Sh4 *c, u16 op) { mem_write16c(c, R[RN] + R[0], (u16)R[RM]); }
static inline __attribute__((always_inline)) void op_movl_r0st(Sh4 *c, u16 op) { mem_write32c(c, R[RN] + R[0], R[RM]); }
static inline __attribute__((always_inline)) void op_movb_r0ld(Sh4 *c, u16 op) { R[RN] = (u32)(s32)(s8)mem_read8(R[RM] + R[0]); }
static inline __attribute__((always_inline)) void op_movw_r0ld(Sh4 *c, u16 op) { R[RN] = (u32)(s32)(s16)mem_read16(R[RM] + R[0]); }
static inline __attribute__((always_inline)) void op_movl_r0ld(Sh4 *c, u16 op) { R[RN] = mem_read32(R[RM] + R[0]); }
static inline __attribute__((always_inline)) void op_movl_dispst(Sh4 *c, u16 op) { mem_write32c(c, R[RN] + (op & 15) * 4, R[RM]); }
static inline __attribute__((always_inline)) void op_movl_displd(Sh4 *c, u16 op) { R[RN] = mem_read32(R[RM] + (op & 15) * 4); }
static inline __attribute__((always_inline)) void op_movb_r0disp_st(Sh4 *c, u16 op) { mem_write8c(c, R[RM] + (op & 15), (u8)R[0]); }
static inline __attribute__((always_inline)) void op_movw_r0disp_st(Sh4 *c, u16 op) { mem_write16c(c, R[RM] + (op & 15) * 2, (u16)R[0]); }
static inline __attribute__((always_inline)) void op_movb_r0disp_ld(Sh4 *c, u16 op) { R[0] = (u32)(s32)(s8)mem_read8(R[RM] + (op & 15)); }
static inline __attribute__((always_inline)) void op_movw_r0disp_ld(Sh4 *c, u16 op) { R[0] = (u32)(s32)(s16)mem_read16(R[RM] + (op & 15) * 2); }
static inline __attribute__((always_inline)) void op_movb_gbrst(Sh4 *c, u16 op) { mem_write8c(c, c->gbr + UIMM8, (u8)R[0]); }
static inline __attribute__((always_inline)) void op_movw_gbrst(Sh4 *c, u16 op) { mem_write16c(c, c->gbr + UIMM8 * 2, (u16)R[0]); }
static inline __attribute__((always_inline)) void op_movl_gbrst(Sh4 *c, u16 op) { mem_write32c(c, c->gbr + UIMM8 * 4, R[0]); }
static inline __attribute__((always_inline)) void op_movb_gbrld(Sh4 *c, u16 op) { R[0] = (u32)(s32)(s8)mem_read8(c->gbr + UIMM8); }
static inline __attribute__((always_inline)) void op_movw_gbrld(Sh4 *c, u16 op) { R[0] = (u32)(s32)(s16)mem_read16(c->gbr + UIMM8 * 2); }
static inline __attribute__((always_inline)) void op_movl_gbrld(Sh4 *c, u16 op) { R[0] = mem_read32(c->gbr + UIMM8 * 4); }
static inline __attribute__((always_inline)) void op_mova(Sh4 *c, u16 op) { R[0] = ((c->cur_pc + 4) & ~3u) + UIMM8 * 4; }
static inline __attribute__((always_inline)) void op_movt(Sh4 *c, u16 op) { R[RN] = T_GET; }
static inline __attribute__((always_inline)) void op_swapb(Sh4 *c, u16 op) { u32 v = R[RM]; R[RN] = (v & 0xFFFF0000u) | ((v & 0xFF) << 8) | ((v >> 8) & 0xFF); }
static inline __attribute__((always_inline)) void op_swapw(Sh4 *c, u16 op) { u32 v = R[RM]; R[RN] = (v << 16) | (v >> 16); }
static inline __attribute__((always_inline)) void op_xtrct(Sh4 *c, u16 op) { R[RN] = (R[RN] >> 16) | (R[RM] << 16); }

/* ---- arithmetic -------------------------------------------------------- */

static inline __attribute__((always_inline)) void op_add(Sh4 *c, u16 op) { R[RN] += R[RM]; }
static inline __attribute__((always_inline)) void op_add_imm(Sh4 *c, u16 op) { R[RN] += (u32)SIMM8; }
static inline __attribute__((always_inline)) void op_addc(Sh4 *c, u16 op) {
    u32 n = RN; u32 a = R[n], b = R[RM];
    u32 t1 = a + b; u32 t0 = a; u32 res = t1 + T_GET;
    T_SET((t0 > t1) || (t1 > res));
    R[n] = res;
}
static inline __attribute__((always_inline)) void op_addv(Sh4 *c, u16 op) {
    s32 a = (s32)R[RN], b = (s32)R[RM]; s32 r = (s32)((u32)a + (u32)b);
    T_SET(((a >= 0) == (b >= 0)) && ((r >= 0) != (a >= 0)));
    R[RN] = (u32)r;
}
static inline __attribute__((always_inline)) void op_cmpeq_imm(Sh4 *c, u16 op) { T_SET(R[0] == (u32)SIMM8); }
static inline __attribute__((always_inline)) void op_cmpeq(Sh4 *c, u16 op) { T_SET(R[RN] == R[RM]); }
static inline __attribute__((always_inline)) void op_cmphs(Sh4 *c, u16 op) { T_SET(R[RN] >= R[RM]); }
static inline __attribute__((always_inline)) void op_cmpge(Sh4 *c, u16 op) { T_SET((s32)R[RN] >= (s32)R[RM]); }
static inline __attribute__((always_inline)) void op_cmphi(Sh4 *c, u16 op) { T_SET(R[RN] > R[RM]); }
static inline __attribute__((always_inline)) void op_cmpgt(Sh4 *c, u16 op) { T_SET((s32)R[RN] > (s32)R[RM]); }
static inline __attribute__((always_inline)) void op_cmppz(Sh4 *c, u16 op) { T_SET((s32)R[RN] >= 0); }
static inline __attribute__((always_inline)) void op_cmppl(Sh4 *c, u16 op) { T_SET((s32)R[RN] > 0); }
static inline __attribute__((always_inline)) void op_cmpstr(Sh4 *c, u16 op) {
    u32 t = R[RN] ^ R[RM];
    T_SET(((t & 0xFF000000u) == 0) || ((t & 0x00FF0000u) == 0) || ((t & 0x0000FF00u) == 0) || ((t & 0xFFu) == 0));
}
static inline __attribute__((always_inline)) void op_div0s(Sh4 *c, u16 op) {
    u32 q = R[RN] >> 31, m = R[RM] >> 31;
    c->sr = (c->sr & ~(SR_Q | SR_M | SR_T)) | (q ? SR_Q : 0) | (m ? SR_M : 0) | ((q ^ m) ? SR_T : 0);
}
static inline __attribute__((always_inline)) void op_div0u(Sh4 *c, u16 op) { (void)op; c->sr &= ~(SR_Q | SR_M | SR_T); }
static inline __attribute__((always_inline)) void op_div1(Sh4 *c, u16 op) {
    int n = RN, m = RM;
    u32 tmp0, tmp2; int tmp1;
    int old_q = (c->sr & SR_Q) ? 1 : 0;
    int M = (c->sr & SR_M) ? 1 : 0;
    int Q = (R[n] & 0x80000000u) ? 1 : 0;
    tmp2 = R[m];
    R[n] = (R[n] << 1) | T_GET;
    if (!old_q) {
        if (!M) { tmp0 = R[n]; R[n] -= tmp2; tmp1 = R[n] > tmp0; Q = Q ? !tmp1 : tmp1; }
        else    { tmp0 = R[n]; R[n] += tmp2; tmp1 = R[n] < tmp0; Q = Q ? tmp1 : !tmp1; }
    } else {
        if (!M) { tmp0 = R[n]; R[n] += tmp2; tmp1 = R[n] < tmp0; Q = Q ? !tmp1 : tmp1; }
        else    { tmp0 = R[n]; R[n] -= tmp2; tmp1 = R[n] > tmp0; Q = Q ? tmp1 : !tmp1; }
    }
    if (Q) c->sr |= SR_Q; else c->sr &= ~SR_Q;
    T_SET(Q == M);
}
static inline __attribute__((always_inline)) void op_dmuls(Sh4 *c, u16 op) { s64 r = (s64)(s32)R[RN] * (s64)(s32)R[RM]; c->mach = (u32)((u64)r >> 32); c->macl = (u32)r; }
static inline __attribute__((always_inline)) void op_dmulu(Sh4 *c, u16 op) { u64 r = (u64)R[RN] * (u64)R[RM]; c->mach = (u32)(r >> 32); c->macl = (u32)r; }
static inline __attribute__((always_inline)) void op_dt(Sh4 *c, u16 op) { R[RN]--; T_SET(R[RN] == 0); }
static inline __attribute__((always_inline)) void op_extsb(Sh4 *c, u16 op) { R[RN] = (u32)(s32)(s8)R[RM]; }
static inline __attribute__((always_inline)) void op_extsw(Sh4 *c, u16 op) { R[RN] = (u32)(s32)(s16)R[RM]; }
static inline __attribute__((always_inline)) void op_extub(Sh4 *c, u16 op) { R[RN] = R[RM] & 0xFF; }
static inline __attribute__((always_inline)) void op_extuw(Sh4 *c, u16 op) { R[RN] = R[RM] & 0xFFFF; }
static inline __attribute__((always_inline)) void op_macl(Sh4 *c, u16 op) {
    int n = RN, m = RM;
    s64 a = (s32)mem_read32(R[n]); R[n] += 4;
    s64 b = (s32)mem_read32(R[m]); R[m] += 4;
    s64 mac = (s64)(((u64)c->mach << 32) | c->macl);
    mac += a * b;
    if (c->sr & SR_S) {
        if (mac > 0x00007FFFFFFFFFFFLL) mac = 0x00007FFFFFFFFFFFLL;
        else if (mac < -0x0000800000000000LL) mac = -0x0000800000000000LL;
    }
    c->mach = (u32)((u64)mac >> 32); c->macl = (u32)mac;
}
static inline __attribute__((always_inline)) void op_macw(Sh4 *c, u16 op) {
    int n = RN, m = RM;
    s32 a = (s16)mem_read16(R[n]); R[n] += 2;
    s32 b = (s16)mem_read16(R[m]); R[m] += 2;
    s64 mul = (s64)a * b;
    if (c->sr & SR_S) {
        s64 r = (s64)(s32)c->macl + mul;
        if (r > 0x7FFFFFFFLL) { r = 0x7FFFFFFFLL; c->mach |= 1; }
        else if (r < -0x80000000LL) { r = -0x80000000LL; c->mach |= 1; }
        c->macl = (u32)r;
    } else {
        s64 mac = (s64)(((u64)c->mach << 32) | c->macl) + mul;
        c->mach = (u32)((u64)mac >> 32); c->macl = (u32)mac;
    }
}
static inline __attribute__((always_inline)) void op_mull(Sh4 *c, u16 op) { c->macl = R[RN] * R[RM]; }
static inline __attribute__((always_inline)) void op_mulsw(Sh4 *c, u16 op) { c->macl = (u32)((s32)(s16)R[RN] * (s32)(s16)R[RM]); }
static inline __attribute__((always_inline)) void op_muluw(Sh4 *c, u16 op) { c->macl = (u32)(u16)R[RN] * (u32)(u16)R[RM]; }
static inline __attribute__((always_inline)) void op_neg(Sh4 *c, u16 op) { R[RN] = 0u - R[RM]; }
static inline __attribute__((always_inline)) void op_negc(Sh4 *c, u16 op) {
    u32 tmp = 0u - R[RM]; u32 res = tmp - T_GET;
    T_SET((0u < tmp) || (tmp < res));
    R[RN] = res;
}
static inline __attribute__((always_inline)) void op_sub(Sh4 *c, u16 op) { R[RN] -= R[RM]; }
static inline __attribute__((always_inline)) void op_subc(Sh4 *c, u16 op) {
    u32 n = RN; u32 a = R[n], b = R[RM];
    u32 t1 = a - b; u32 res = t1 - T_GET;
    T_SET((a < t1) || (t1 < res));
    R[n] = res;
}
static inline __attribute__((always_inline)) void op_subv(Sh4 *c, u16 op) {
    s32 a = (s32)R[RN], b = (s32)R[RM]; s32 r = (s32)((u32)a - (u32)b);
    T_SET(((a >= 0) != (b >= 0)) && ((r >= 0) != (a >= 0)));
    R[RN] = (u32)r;
}

/* ---- logic ------------------------------------------------------------- */

static inline __attribute__((always_inline)) void op_and(Sh4 *c, u16 op) { R[RN] &= R[RM]; }
static inline __attribute__((always_inline)) void op_and_imm(Sh4 *c, u16 op) { R[0] &= UIMM8; }
static inline __attribute__((always_inline)) void op_andb(Sh4 *c, u16 op) { u32 a = c->gbr + R[0]; mem_write8c(c, a, mem_read8(a) & (u8)UIMM8); }
static inline __attribute__((always_inline)) void op_not(Sh4 *c, u16 op) { R[RN] = ~R[RM]; }
static inline __attribute__((always_inline)) void op_or(Sh4 *c, u16 op) { R[RN] |= R[RM]; }
static inline __attribute__((always_inline)) void op_or_imm(Sh4 *c, u16 op) { R[0] |= UIMM8; }
static inline __attribute__((always_inline)) void op_orb(Sh4 *c, u16 op) { u32 a = c->gbr + R[0]; mem_write8c(c, a, mem_read8(a) | (u8)UIMM8); }
static inline __attribute__((always_inline)) void op_tasb(Sh4 *c, u16 op) { u32 a = R[RN]; u8 v = mem_read8(a); T_SET(v == 0); mem_write8c(c, a, v | 0x80); }
static inline __attribute__((always_inline)) void op_tst(Sh4 *c, u16 op) { T_SET((R[RN] & R[RM]) == 0); }
static inline __attribute__((always_inline)) void op_tst_imm(Sh4 *c, u16 op) { T_SET((R[0] & UIMM8) == 0); }
static inline __attribute__((always_inline)) void op_tstb(Sh4 *c, u16 op) { T_SET((mem_read8(c->gbr + R[0]) & UIMM8) == 0); }
static inline __attribute__((always_inline)) void op_xor(Sh4 *c, u16 op) { R[RN] ^= R[RM]; }
static inline __attribute__((always_inline)) void op_xor_imm(Sh4 *c, u16 op) { R[0] ^= UIMM8; }
static inline __attribute__((always_inline)) void op_xorb(Sh4 *c, u16 op) { u32 a = c->gbr + R[0]; mem_write8c(c, a, mem_read8(a) ^ (u8)UIMM8); }

/* ---- shifts ------------------------------------------------------------ */

static inline __attribute__((always_inline)) void op_rotl(Sh4 *c, u16 op) { u32 v = R[RN]; T_SET(v >> 31); R[RN] = (v << 1) | (v >> 31); }
static inline __attribute__((always_inline)) void op_rotr(Sh4 *c, u16 op) { u32 v = R[RN]; T_SET(v & 1); R[RN] = (v >> 1) | (v << 31); }
static inline __attribute__((always_inline)) void op_rotcl(Sh4 *c, u16 op) { u32 v = R[RN]; u32 t = T_GET; T_SET(v >> 31); R[RN] = (v << 1) | t; }
static inline __attribute__((always_inline)) void op_rotcr(Sh4 *c, u16 op) { u32 v = R[RN]; u32 t = T_GET; T_SET(v & 1); R[RN] = (v >> 1) | (t << 31); }
static inline __attribute__((always_inline)) void op_shad(Sh4 *c, u16 op) {
    int n = RN; s32 s = (s32)R[RM]; s32 v = (s32)R[n];
    if (s >= 0) R[n] = (u32)v << (s & 31);
    else if ((s & 31) == 0) R[n] = v < 0 ? 0xFFFFFFFFu : 0;
    else R[n] = (u32)(v >> ((~s & 31) + 1));
}
static inline __attribute__((always_inline)) void op_shld(Sh4 *c, u16 op) {
    int n = RN; s32 s = (s32)R[RM]; u32 v = R[n];
    if (s >= 0) R[n] = v << (s & 31);
    else if ((s & 31) == 0) R[n] = 0;
    else R[n] = v >> ((~s & 31) + 1);
}
static inline __attribute__((always_inline)) void op_shal(Sh4 *c, u16 op) { u32 v = R[RN]; T_SET(v >> 31); R[RN] = v << 1; }
static inline __attribute__((always_inline)) void op_shar(Sh4 *c, u16 op) { u32 v = R[RN]; T_SET(v & 1); R[RN] = (u32)((s32)v >> 1); }
static inline __attribute__((always_inline)) void op_shll(Sh4 *c, u16 op) { u32 v = R[RN]; T_SET(v >> 31); R[RN] = v << 1; }
static inline __attribute__((always_inline)) void op_shlr(Sh4 *c, u16 op) { u32 v = R[RN]; T_SET(v & 1); R[RN] = v >> 1; }
static inline __attribute__((always_inline)) void op_shll2(Sh4 *c, u16 op) { R[RN] <<= 2; }
static inline __attribute__((always_inline)) void op_shlr2(Sh4 *c, u16 op) { R[RN] >>= 2; }
static inline __attribute__((always_inline)) void op_shll8(Sh4 *c, u16 op) { R[RN] <<= 8; }
static inline __attribute__((always_inline)) void op_shlr8(Sh4 *c, u16 op) { R[RN] >>= 8; }
static inline __attribute__((always_inline)) void op_shll16(Sh4 *c, u16 op) { R[RN] <<= 16; }
static inline __attribute__((always_inline)) void op_shlr16(Sh4 *c, u16 op) { R[RN] >>= 16; }

/* ---- branches ---------------------------------------------------------- */

/* Idle-loop detection. A taken backward branch that comes back to the same
 * target with the same integer state and no guest store in between is a
 * polling loop: nothing it reads can change before the next scanline (all
 * hardware state advances at line boundaries), so the slice ends early. The
 * snapshot is only taken once a loop pass had no stores, so copy loops pay
 * almost nothing. */
/* (its state: Sh4.idle_*, sh4.h) */

static inline void idle_state(const Sh4 *c, u32 *o) {
    memcpy(o, c->r, 16 * 4);
    o[16] = c->sr; o[17] = c->gbr; o[18] = c->mach; o[19] = c->macl; o[20] = c->pr; o[21] = c->fpul;
}

static inline int idle_same(const Sh4 *c) {
    for (int i = 0; i < 16; i++) if (c->r[i] != c->idle_snap[i]) return 0;
    return c->sr == c->idle_snap[16] && c->gbr == c->idle_snap[17] && c->mach == c->idle_snap[18] &&
           c->macl == c->idle_snap[19] && c->pr == c->idle_snap[20] && c->fpul == c->idle_snap[21];
}

static inline void idle_check(Sh4 *c, u32 target, u32 branch_pc) {
    if (target >= branch_pc) return;
    CS(cs_back(branch_pc, target));
    if (target != c->idle_target || c->mem_stores != c->idle_stores) {
        c->idle_target = target;
        c->idle_stores = c->mem_stores;
        c->idle_valid = 0;
        c->idle_passes = 0;
        return;
    }
    /* Same loop again with no store in between: compare the registers with
     * the snapshot every 4th pass only (copying them each pass was costly). */
    if (++c->idle_passes & 3) return;
    if (c->idle_valid && idle_same(c)) {
        c->idle_exits++;
        CS(cs_idle_exit(branch_pc, target));
        sh4_stop(c);
        return;
    }
    idle_state(c, c->idle_snap);
    c->idle_valid = 1;
    CS(cs_idle_arm(branch_pc, target));
}

static inline __attribute__((always_inline)) void op_bf(Sh4 *c, u16 op) {
    if (!T_GET) { c->pc = c->cur_pc + 4 + SIMM8 * 2; idle_check(c, c->pc, c->cur_pc); }
}
static inline __attribute__((always_inline)) void op_bt(Sh4 *c, u16 op) {
    if (T_GET) { c->pc = c->cur_pc + 4 + SIMM8 * 2; idle_check(c, c->pc, c->cur_pc); }
}
static inline __attribute__((always_inline)) void op_bfs(Sh4 *c, u16 op) {
    if (!T_GET) { u32 b = c->cur_pc; exec_slot(c, b + 4 + SIMM8 * 2); idle_check(c, c->pc, b); }
}
static inline __attribute__((always_inline)) void op_bts(Sh4 *c, u16 op) {
    if (T_GET) { u32 b = c->cur_pc; exec_slot(c, b + 4 + SIMM8 * 2); idle_check(c, c->pc, b); }
}
static inline s32 disp12(u16 op) { s32 d = op & 0xFFF; if (d & 0x800) d |= ~0xFFF; return d; }
static inline __attribute__((always_inline)) void op_bra(Sh4 *c, u16 op) { u32 b = c->cur_pc; exec_slot(c, b + 4 + disp12(op) * 2); idle_check(c, c->pc, b); }
static inline __attribute__((always_inline)) void op_bsr(Sh4 *c, u16 op) { c->pr = c->cur_pc + 4; CS(cs_call(CS_BSR, c->cur_pc, c->cur_pc + 4 + disp12(op) * 2)); exec_slot(c, c->cur_pc + 4 + disp12(op) * 2); }
static inline __attribute__((always_inline)) void op_braf(Sh4 *c, u16 op) { CS(cs_jump(CS_BRAF, c->cur_pc, c->cur_pc + 4 + R[RN])); exec_slot(c, c->cur_pc + 4 + R[RN]); }
static inline __attribute__((always_inline)) void op_bsrf(Sh4 *c, u16 op) { u32 t = c->cur_pc + 4 + R[RN]; c->pr = c->cur_pc + 4; CS(cs_call(CS_BSRF, c->cur_pc, t)); exec_slot(c, t); }
static inline __attribute__((always_inline)) void op_jmp(Sh4 *c, u16 op) { CS(cs_jump(CS_JMP, c->cur_pc, R[RN])); exec_slot(c, R[RN]); }
static inline __attribute__((always_inline)) void op_jsr(Sh4 *c, u16 op) { u32 t = R[RN]; c->pr = c->cur_pc + 4; CS(cs_call(CS_JSR, c->cur_pc, t)); exec_slot(c, t); }
static inline __attribute__((always_inline)) void op_rts(Sh4 *c, u16 op) { (void)op; CS(cs_ret(CS_RTS, c->cur_pc, c->pr)); exec_slot(c, c->pr); }
static inline __attribute__((always_inline)) void op_rte(Sh4 *c, u16 op) {
    (void)op;
    u32 t = c->spc;
    CS(cs_ret(CS_RTE, c->cur_pc, t));
    sh4_set_sr(c, c->ssr);
    exec_slot(c, t);
}

/* ---- system control ---------------------------------------------------- */

static inline __attribute__((always_inline)) void op_nop(Sh4 *c, u16 op) { (void)c; (void)op; }
static inline __attribute__((always_inline)) void op_clrt(Sh4 *c, u16 op) { (void)op; c->sr &= ~SR_T; }
static inline __attribute__((always_inline)) void op_sett(Sh4 *c, u16 op) { (void)op; c->sr |= SR_T; }
static inline __attribute__((always_inline)) void op_clrs(Sh4 *c, u16 op) { (void)op; c->sr &= ~SR_S; }
static inline __attribute__((always_inline)) void op_sets(Sh4 *c, u16 op) { (void)op; c->sr |= SR_S; }
static inline __attribute__((always_inline)) void op_clrmac(Sh4 *c, u16 op) { (void)op; c->mach = c->macl = 0; }
static inline __attribute__((always_inline)) void op_sleep(Sh4 *c, u16 op) { (void)op; CS(cs_misc(CS_M_SLEEP, 0)); c->sleeping = 1; sh4_stop(c); }
static inline __attribute__((always_inline)) void op_trapa(Sh4 *c, u16 op) {
    CS(cs_misc(CS_M_TRAPA, UIMM8));
    c->tra = UIMM8 << 2;
    c->expevt = 0x160;
    c->ssr = c->sr; c->spc = c->pc; c->sgr = R[15];
    sh4_set_sr(c, c->sr | SR_MD | SR_RB | SR_BL);
    c->pc = c->vbr + 0x100;
}
static inline __attribute__((always_inline)) void op_pref(Sh4 *c, u16 op) {
    u32 a = R[RN];
    if ((a & 0xFC000000u) == 0xE0000000u) { CS(cs_pref(a)); mem_sq_flush(a); }
}
static inline __attribute__((always_inline)) void op_cacheop(Sh4 *c, u16 op) { (void)c; (void)op; CS(cs_misc(CS_M_CACHEOP, op & 0xF0FF)); }
static inline __attribute__((always_inline)) void op_movca(Sh4 *c, u16 op) { mem_write32c(c, R[RN], R[0]); }

static inline __attribute__((always_inline)) void op_ldc_sr(Sh4 *c, u16 op) { sh4_set_sr(c, R[RN]); }
static inline __attribute__((always_inline)) void op_ldc_gbr(Sh4 *c, u16 op) { c->gbr = R[RN]; }
static inline __attribute__((always_inline)) void op_ldc_vbr(Sh4 *c, u16 op) { c->vbr = R[RN]; }
static inline __attribute__((always_inline)) void op_ldc_ssr(Sh4 *c, u16 op) { c->ssr = R[RN]; }
static inline __attribute__((always_inline)) void op_ldc_spc(Sh4 *c, u16 op) { c->spc = R[RN]; }
static inline __attribute__((always_inline)) void op_ldc_dbr(Sh4 *c, u16 op) { c->dbr = R[RN]; }
static inline __attribute__((always_inline)) void op_ldc_bank(Sh4 *c, u16 op) { *bank_reg(c, (op >> 4) & 7) = R[RN]; }
static inline u32 pop32(Sh4 *c, int n) { u32 v = mem_read32(R[n]); R[n] += 4; return v; }
static inline __attribute__((always_inline)) void op_ldcl_sr(Sh4 *c, u16 op) { sh4_set_sr(c, pop32(c, RN)); }
static inline __attribute__((always_inline)) void op_ldcl_gbr(Sh4 *c, u16 op) { c->gbr = pop32(c, RN); }
static inline __attribute__((always_inline)) void op_ldcl_vbr(Sh4 *c, u16 op) { c->vbr = pop32(c, RN); }
static inline __attribute__((always_inline)) void op_ldcl_ssr(Sh4 *c, u16 op) { c->ssr = pop32(c, RN); }
static inline __attribute__((always_inline)) void op_ldcl_spc(Sh4 *c, u16 op) { c->spc = pop32(c, RN); }
static inline __attribute__((always_inline)) void op_ldcl_dbr(Sh4 *c, u16 op) { c->dbr = pop32(c, RN); }
static inline __attribute__((always_inline)) void op_ldcl_bank(Sh4 *c, u16 op) { u32 v = pop32(c, RN); *bank_reg(c, (op >> 4) & 7) = v; }
static inline __attribute__((always_inline)) void op_lds_mach(Sh4 *c, u16 op) { c->mach = R[RN]; }
static inline __attribute__((always_inline)) void op_lds_macl(Sh4 *c, u16 op) { c->macl = R[RN]; }
static inline __attribute__((always_inline)) void op_lds_pr(Sh4 *c, u16 op) { c->pr = R[RN]; }
static inline __attribute__((always_inline)) void op_lds_fpul(Sh4 *c, u16 op) { c->fpul = R[RN]; }
static inline __attribute__((always_inline)) void op_lds_fpscr(Sh4 *c, u16 op) { sh4_set_fpscr(c, R[RN]); }
static inline __attribute__((always_inline)) void op_ldsl_mach(Sh4 *c, u16 op) { c->mach = pop32(c, RN); }
static inline __attribute__((always_inline)) void op_ldsl_macl(Sh4 *c, u16 op) { c->macl = pop32(c, RN); }
static inline __attribute__((always_inline)) void op_ldsl_pr(Sh4 *c, u16 op) { c->pr = pop32(c, RN); }
static inline __attribute__((always_inline)) void op_ldsl_fpul(Sh4 *c, u16 op) { c->fpul = pop32(c, RN); }
static inline __attribute__((always_inline)) void op_ldsl_fpscr(Sh4 *c, u16 op) { sh4_set_fpscr(c, pop32(c, RN)); }

static inline __attribute__((always_inline)) void op_stc_sr(Sh4 *c, u16 op) { R[RN] = c->sr; }
static inline __attribute__((always_inline)) void op_stc_gbr(Sh4 *c, u16 op) { R[RN] = c->gbr; }
static inline __attribute__((always_inline)) void op_stc_vbr(Sh4 *c, u16 op) { R[RN] = c->vbr; }
static inline __attribute__((always_inline)) void op_stc_ssr(Sh4 *c, u16 op) { R[RN] = c->ssr; }
static inline __attribute__((always_inline)) void op_stc_spc(Sh4 *c, u16 op) { R[RN] = c->spc; }
static inline __attribute__((always_inline)) void op_stc_sgr(Sh4 *c, u16 op) { R[RN] = c->sgr; }
static inline __attribute__((always_inline)) void op_stc_dbr(Sh4 *c, u16 op) { R[RN] = c->dbr; }
static inline __attribute__((always_inline)) void op_stc_bank(Sh4 *c, u16 op) { R[RN] = *bank_reg(c, (op >> 4) & 7); }
static inline void push32(Sh4 *c, int n, u32 v) { u32 a = R[n] - 4; mem_write32c(c, a, v); R[n] = a; }
static inline __attribute__((always_inline)) void op_stcl_sr(Sh4 *c, u16 op) { push32(c, RN, c->sr); }
static inline __attribute__((always_inline)) void op_stcl_gbr(Sh4 *c, u16 op) { push32(c, RN, c->gbr); }
static inline __attribute__((always_inline)) void op_stcl_vbr(Sh4 *c, u16 op) { push32(c, RN, c->vbr); }
static inline __attribute__((always_inline)) void op_stcl_ssr(Sh4 *c, u16 op) { push32(c, RN, c->ssr); }
static inline __attribute__((always_inline)) void op_stcl_spc(Sh4 *c, u16 op) { push32(c, RN, c->spc); }
static inline __attribute__((always_inline)) void op_stcl_sgr(Sh4 *c, u16 op) { push32(c, RN, c->sgr); }
static inline __attribute__((always_inline)) void op_stcl_dbr(Sh4 *c, u16 op) { push32(c, RN, c->dbr); }
static inline __attribute__((always_inline)) void op_stcl_bank(Sh4 *c, u16 op) { push32(c, RN, *bank_reg(c, (op >> 4) & 7)); }
static inline __attribute__((always_inline)) void op_sts_mach(Sh4 *c, u16 op) { R[RN] = c->mach; }
static inline __attribute__((always_inline)) void op_sts_macl(Sh4 *c, u16 op) { R[RN] = c->macl; }
static inline __attribute__((always_inline)) void op_sts_pr(Sh4 *c, u16 op) { R[RN] = c->pr; }
static inline __attribute__((always_inline)) void op_sts_fpul(Sh4 *c, u16 op) { R[RN] = c->fpul; }
static inline __attribute__((always_inline)) void op_sts_fpscr(Sh4 *c, u16 op) { R[RN] = c->fpscr; }
static inline __attribute__((always_inline)) void op_stsl_mach(Sh4 *c, u16 op) { push32(c, RN, c->mach); }
static inline __attribute__((always_inline)) void op_stsl_macl(Sh4 *c, u16 op) { push32(c, RN, c->macl); }
static inline __attribute__((always_inline)) void op_stsl_pr(Sh4 *c, u16 op) { push32(c, RN, c->pr); }
static inline __attribute__((always_inline)) void op_stsl_fpul(Sh4 *c, u16 op) { push32(c, RN, c->fpul); }
static inline __attribute__((always_inline)) void op_stsl_fpscr(Sh4 *c, u16 op) { push32(c, RN, c->fpscr); }

static inline __attribute__((always_inline)) void op_ldtlb(Sh4 *c, u16 op) { (void)c; (void)op; CS(cs_misc(CS_M_LDTLB, 0)); }

extern int g_illegal_logs;
extern u32 g_illegal_out;
static inline __attribute__((always_inline)) void op_illegal(Sh4 *c, u16 op) {
    if (((c->cur_pc & 0x1FFFFFFFu) >> 26) != 3u) g_illegal_out++; /* outside main RAM (sh4.h cpu_lost_field) */
    if (g_illegal_logs < 32) {
        g_illegal_logs++;
        dc_log("illegal opcode %04X at %08X\n", op, c->cur_pc);
    }
    sh4_stop(c);
}

/* ---- FPU --------------------------------------------------------------- */

/* NaN results of FPU arithmetic. The 3DS runs the VFP in default-NaN mode
 * (libctru sets FPSCR = 0x03000000), so every NaN result is 0x7FC00000. x86
 * instead returns an input NaN, and which input depends on the compiler's
 * register allocation, so interpreter and recompiled code could differ in a
 * NaN's sign. The host canonicalises the same way the 3DS does. */
#ifdef __3DS__
#define FCANON(x) (x)
#else
static inline f32 fcanon(f32 x) { return x != x ? u2f(0x7FC00000u) : x; }
#define FCANON(x) fcanon(x)
#endif

#define FPU_PR (c->fpscr & FPSCR_PR)
#define FPU_SZ (c->fpscr & FPSCR_SZ)

/* 64-bit register pairs for SZ=1: bit0 of the field selects XD (other bank). */
static inline u32 *fpair(Sh4 *c, int n) { return (n & 1) ? &c->xf[n & 14] : &c->fr[n & 14]; }

static inline __attribute__((always_inline)) void op_fmov(Sh4 *c, u16 op) {
    int n = RN, m = RM;
    if (!FPU_SZ) c->fr[n] = c->fr[m];
    else { u32 *d = fpair(c, n), *s = fpair(c, m); d[0] = s[0]; d[1] = s[1]; }
}
static inline __attribute__((always_inline)) void op_fmov_ld(Sh4 *c, u16 op) {
    int n = RN; u32 a = R[RM];
    if (!FPU_SZ) c->fr[n] = mem_read32(a);
    else { u32 *d = fpair(c, n); d[0] = mem_read32(a); d[1] = mem_read32(a + 4); }
}
static inline __attribute__((always_inline)) void op_fmov_st(Sh4 *c, u16 op) {
    int m = RM; u32 a = R[RN];
    if (!FPU_SZ) mem_write32c(c, a, c->fr[m]);
    else { u32 *s = fpair(c, m); mem_write32c(c, a, s[0]); mem_write32c(c, a + 4, s[1]); }
}
static inline __attribute__((always_inline)) void op_fmov_inc(Sh4 *c, u16 op) {
    int n = RN, m = RM; u32 a = R[m];
    if (!FPU_SZ) { c->fr[n] = mem_read32(a); R[m] += 4; }
    else { u32 *d = fpair(c, n); d[0] = mem_read32(a); d[1] = mem_read32(a + 4); R[m] += 8; }
}
static inline __attribute__((always_inline)) void op_fmov_dec(Sh4 *c, u16 op) {
    int n = RN, m = RM;
    if (!FPU_SZ) { u32 a = R[n] - 4; mem_write32c(c, a, c->fr[m]); R[n] = a; }
    else { u32 a = R[n] - 8; u32 *s = fpair(c, m); mem_write32c(c, a, s[0]); mem_write32c(c, a + 4, s[1]); R[n] = a; }
}
static inline __attribute__((always_inline)) void op_fmov_r0ld(Sh4 *c, u16 op) {
    int n = RN; u32 a = R[RM] + R[0];
    if (!FPU_SZ) c->fr[n] = mem_read32(a);
    else { u32 *d = fpair(c, n); d[0] = mem_read32(a); d[1] = mem_read32(a + 4); }
}
static inline __attribute__((always_inline)) void op_fmov_r0st(Sh4 *c, u16 op) {
    int m = RM; u32 a = R[RN] + R[0];
    if (!FPU_SZ) mem_write32c(c, a, c->fr[m]);
    else { u32 *s = fpair(c, m); mem_write32c(c, a, s[0]); mem_write32c(c, a + 4, s[1]); }
}
static inline __attribute__((always_inline)) void op_fldi0(Sh4 *c, u16 op) { c->fr[RN] = 0; }
static inline __attribute__((always_inline)) void op_fldi1(Sh4 *c, u16 op) { c->fr[RN] = 0x3F800000u; }
static inline __attribute__((always_inline)) void op_flds(Sh4 *c, u16 op) { c->fpul = c->fr[RN]; }
static inline __attribute__((always_inline)) void op_fsts(Sh4 *c, u16 op) { c->fr[RN] = c->fpul; }
static inline __attribute__((always_inline)) void op_fabs(Sh4 *c, u16 op) { int n = RN; if (FPU_PR) n &= 14; c->fr[n] &= 0x7FFFFFFFu; }
static inline __attribute__((always_inline)) void op_fneg(Sh4 *c, u16 op) { int n = RN; if (FPU_PR) n &= 14; c->fr[n] ^= 0x80000000u; }

static inline __attribute__((always_inline)) void op_fadd(Sh4 *c, u16 op) {
    int n = RN, m = RM;
    if (!FPU_PR) FR_SET(c, n, FCANON(FR(c, n) + FR(c, m)));
    else DR_SET(c, n & 14, DR(c, n & 14) + DR(c, m & 14));
}
static inline __attribute__((always_inline)) void op_fsub(Sh4 *c, u16 op) {
    int n = RN, m = RM;
    if (!FPU_PR) FR_SET(c, n, FCANON(FR(c, n) - FR(c, m)));
    else DR_SET(c, n & 14, DR(c, n & 14) - DR(c, m & 14));
}
static inline __attribute__((always_inline)) void op_fmul(Sh4 *c, u16 op) {
    int n = RN, m = RM;
    if (!FPU_PR) FR_SET(c, n, FCANON(FR(c, n) * FR(c, m)));
    else DR_SET(c, n & 14, DR(c, n & 14) * DR(c, m & 14));
}
static inline __attribute__((always_inline)) void op_fdiv(Sh4 *c, u16 op) {
    int n = RN, m = RM;
    if (!FPU_PR) FR_SET(c, n, FCANON(FR(c, n) / FR(c, m)));
    else DR_SET(c, n & 14, DR(c, n & 14) / DR(c, m & 14));
}
static inline __attribute__((always_inline)) void op_fcmpeq(Sh4 *c, u16 op) {
    int n = RN, m = RM;
    if (!FPU_PR) T_SET(FR(c, n) == FR(c, m));
    else T_SET(DR(c, n & 14) == DR(c, m & 14));
}
static inline __attribute__((always_inline)) void op_fcmpgt(Sh4 *c, u16 op) {
    int n = RN, m = RM;
    if (!FPU_PR) T_SET(FR(c, n) > FR(c, m));
    else T_SET(DR(c, n & 14) > DR(c, m & 14));
}
static inline __attribute__((always_inline)) void op_fmac(Sh4 *c, u16 op) {
    int n = RN, m = RM;
    FR_SET(c, n, FCANON(FR(c, 0) * FR(c, m) + FR(c, n)));
}
static inline __attribute__((always_inline)) void op_fsqrt(Sh4 *c, u16 op) {
    int n = RN;
    if (!FPU_PR) FR_SET(c, n, FCANON(sqrtf(FR(c, n))));
    else DR_SET(c, n & 14, sqrt(DR(c, n & 14)));
}
static inline __attribute__((always_inline)) void op_fsrra(Sh4 *c, u16 op) { int n = RN; FR_SET(c, n, FCANON(1.0f / sqrtf(FR(c, n)))); }
static inline __attribute__((always_inline)) void op_float(Sh4 *c, u16 op) {
    int n = RN;
    if (!FPU_PR) FR_SET(c, n, (f32)(s32)c->fpul);
    else DR_SET(c, n & 14, (f64)(s32)c->fpul);
}
/* FTRC: float or double to a signed 32-bit integer, truncating toward zero, saturating, NaN -> 0x80000000
 * (the guest rule; tests/ftrc_check.c holds the exhaustive sweep). ftrc_ref is that rule written out in C
 * (the host's code, and the reference of the sweep). ftrc_f32 / ftrc_f64 are the fast paths.
 *
 * The saturated results are hidden from the compiler (the empty asm): seen as constants, they let it
 * evaluate a following float of FPUL at compile time on that path, in round-to-nearest, where the guest
 * rounds to zero (float(0x7FFFFFFF) is 2^31 or 2147483520). Found by compiling generated code with and
 * without -frounding-math (2026-10-26: v2 block B_8C10FB7E, ftrc then float, had that fold).
 *
 * ARM (N18, 2026-10-29): VFP's vcvt.s32.f32 / vcvt.s32.f64 truncates toward zero whatever FPSCR.RMode says
 * and saturates to 0x7FFFFFFF / 0x80000000 exactly as the rule does for every input except a NaN, for which it
 * gives 0 (ARM ARM, FPToFixed). So the conversion is one instruction, and one self-compare (v != v) puts the
 * NaN case right: vcvt + vmov + vcmp + vmrs + a conditional move instead of three double compares (the
 * compare chain, 8-12 VFP/ARM instructions, was 361 op_ftrc and 339 ftrc_val uses in the fast set). The result
 * of the vcvt comes out of an asm, so no saturated constant is visible to the compiler (the fold above); the
 * NaN constant 0x80000000 is, but it is exact in every rounding mode. A denormal input is flushed to zero by
 * the VFP's flush-to-zero mode (libctru's default, set again by fpu_set_rz): the truncation of a denormal is
 * 0 either way. The sweep (every one of the 2^32 float bit patterns, plus the double boundaries) is
 * tests/ftrc_check.c, run on the host against a model of the instruction and on an Azahar/3DS build against
 * the instruction itself; sh4_init_tables (sh4.c) checks a sample against ftrc_ref at every boot. */
static inline u32 ftrc_ref(f64 v) {
    u32 r;
    if (v != v) r = 0x80000000u;
    else if (v >= 2147483647.0) r = 0x7FFFFFFFu;
    else if (v <= -2147483648.0) r = 0x80000000u;
    else return (u32)(s32)v;
    __asm__("" : "+r"(r));
    return r;
}
#if defined(__arm__) && defined(__VFP_FP__) && !defined(SA_FTRC_REF)
static inline u32 ftrc_f32(f32 v) {
    f32 t;
    __asm__("vcvt.s32.f32 %0, %1" : "=t"(t) : "t"(v));
    u32 r = f2u(t);
    if (UNLIKELY(v != v)) r = 0x80000000u;
    __asm__("" : "+r"(r));
    return r;
}
static inline u32 ftrc_f64(f64 v) {
    f32 t;
    __asm__("vcvt.s32.f64 %0, %P1" : "=t"(t) : "w"(v));
    u32 r = f2u(t);
    if (UNLIKELY(v != v)) r = 0x80000000u;
    __asm__("" : "+r"(r));
    return r;
}
#else
static inline u32 ftrc_f64(f64 v) { return ftrc_ref(v); }
static inline u32 ftrc_f32(f32 v) { return ftrc_ref((f64)v); }
#endif
/* ftrc_val picks by the argument's type: a float goes to ftrc_f32, a double (the natives pass (f64)x) to ftrc_f64.
 * Why a macro under the old name: the generators classify a handler by the names its body calls
 * (tools/recomp/sh4recomp.py SAFE_CALLS lists ftrc_val as one that cannot set irq_dirty), so op_ftrc keeps calling
 * ftrc_val and nothing else, and a regeneration still reproduces the installed sets. */
#define ftrc_val(v) _Generic((v), float: ftrc_f32, default: ftrc_f64)(v)
static inline __attribute__((always_inline)) void op_ftrc(Sh4 *c, u16 op) {
    int n = RN;
    if (!FPU_PR) c->fpul = ftrc_val(FR(c, n));
    else c->fpul = ftrc_val(DR(c, n & 14));
}
static inline __attribute__((always_inline)) void op_fcnvsd(Sh4 *c, u16 op) { DR_SET(c, RN & 14, (f64)u2f(c->fpul)); }
static inline __attribute__((always_inline)) void op_fcnvds(Sh4 *c, u16 op) { c->fpul = f2u((f32)DR(c, RN & 14)); }
static inline __attribute__((always_inline)) void op_fipr(Sh4 *c, u16 op) {
    int n = (op >> 8) & 0xC, m = (op >> 6) & 0xC;
    f32 r = FR(c, n) * FR(c, m) + FR(c, n + 1) * FR(c, m + 1) + FR(c, n + 2) * FR(c, m + 2) + FR(c, n + 3) * FR(c, m + 3);
    FR_SET(c, n + 3, FCANON(r));
}
static inline __attribute__((always_inline)) void op_ftrv(Sh4 *c, u16 op) {
    int n = (op >> 8) & 0xC;
    f32 v0 = FR(c, n), v1 = FR(c, n + 1), v2 = FR(c, n + 2), v3 = FR(c, n + 3);
    for (int i = 0; i < 4; i++) {
        f32 r = u2f(c->xf[i]) * v0 + u2f(c->xf[4 + i]) * v1 + u2f(c->xf[8 + i]) * v2 + u2f(c->xf[12 + i]) * v3;
        FR_SET(c, n + i, FCANON(r));
    }
}
/* FSCA: FRn = sin, FRn+1 = cos of the 16-bit angle in FPUL (0x10000 = a full
 * turn). g_fsca_sin holds sin(k * 2pi / 0x10000) for the first quarter turn,
 * k = 0..0x4000, as float bits rounded to nearest; sh4_init_tables computes it
 * with integer arithmetic only, so the host and the 3DS get the same bits
 * whatever their libm, compiler or FPU mode. The other quadrants follow by
 * symmetry: exact 0 at half turns, exact +-1 at quarter turns, never -0.
 * fsca(a) is the sine; fsca(a + 0x4000) the cosine. */
extern u32 g_fsca_sin[0x4001];
static inline u32 fsca(u32 a) {
    u32 h = a & 0x7FFFu;
    u32 v = g_fsca_sin[h <= 0x4000u ? h : 0x8000u - h];
    return (a & 0x8000u) && v ? v | 0x80000000u : v;
}
static inline __attribute__((always_inline)) void op_fsca(Sh4 *c, u16 op) {
    int n = RN & 14;
    u32 a = c->fpul;
    c->fr[n] = fsca(a);
    c->fr[n + 1] = fsca(a + 0x4000u);
}
static inline __attribute__((always_inline)) void op_frchg(Sh4 *c, u16 op) { (void)op; sh4_set_fpscr(c, c->fpscr ^ FPSCR_FR); }
static inline __attribute__((always_inline)) void op_fschg(Sh4 *c, u16 op) { (void)op; CS(cs_fpscr(c->fpscr, c->fpscr ^ FPSCR_SZ)); c->fpscr ^= FPSCR_SZ; }


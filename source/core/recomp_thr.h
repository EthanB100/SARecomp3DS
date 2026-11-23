#pragma once

/* Shared helpers of the threaded (compact) tier of generated blocks
 * (tools/recomp/sh4gen_thr.py, docs/design/threaded-tier.md "Threaded tier"). A threaded block
 * calls one library routine per guest instruction (k_XXXX in the generated
 * source/recomp/recomp_klib.c, or kx below for rare opcodes) with the guest
 * registers left in c->r, and leaves through one of the exit helpers, which
 * do what v2's inline exits do.
 *
 * The blocks are position-independent: no address is compiled in. While a
 * block runs, c->pc holds its entry PC (the dispatcher and every chained
 * exit set it before the call; no body instruction writes it, and cx_irqt
 * puts it back), so the helpers find an instruction from its index i in the
 * block: it is at c->pc + 2i. Identical code at several addresses then
 * shares one function. */
#include "core/sh4_ops.h"
#include "core/recomp.h"

/* Threaded files carry "#define SH4THR_ABI n" next to SH4GEN_ABI: bump this
 * (and THR_ABI in tools/recomp/sh4recomp.py) when a helper below changes what
 * generated code computes or how it is called. */
#if defined(SA_FAST_SLICES)   /* the untimed set with slices: bit 0x200 */
#define RECOMP_THR_ABI 515
#elif defined(SA_FAST_UNTIMED)   /* the untimed set (docs/design/fast-generated-set.md): bit 0x100, helpers without the slice */
#define RECOMP_THR_ABI 259
#else
#define RECOMP_THR_ABI 3
#endif
#if defined(SH4THR_ABI) && SH4THR_ABI != RECOMP_THR_ABI
#error "source/recomp was generated for other threaded-tier helpers: regenerate it with tools/recomp/sh4recomp.py (docs/design/threaded-tier.md)"
#endif

/* Exits must be real tail calls, or a chain of blocks would grow the stack
 * (a slice can run thousands of chained blocks). GCC forces them across
 * different signatures (every argument stays in a register); clang refuses
 * musttail there and relies on -O2's sibling calls, which it makes for these
 * register-only calls in tail position. */
#if defined(__GNUC__) && !defined(__clang__) && defined(__has_attribute)
#if __has_attribute(musttail)
#define THR_TAIL __attribute__((musttail))
#endif
#endif
#ifndef THR_TAIL
#define THR_TAIL
#endif

/* A library routine whose handler may set c->irq_dirty returns c with bit 0
 * set when the flag is set, so a block tests the returned register instead
 * of loading the flag. Every helper below takes a tagged c (a delay slot
 * passes it on untested) and clears the bit. Inside a block body the flag is
 * always clear before an instruction: blocks start with it clear (the
 * dispatcher takes it first, a chain needs it clear) and each body
 * instruction that can set it is tested right after. */
#define THR_TAG(c) ((Sh4 *)((uintptr_t)(c) | (uintptr_t)((c)->irq_dirty != 0)))
#define THR_TAGGED(c) ((uintptr_t)(c) & 1u)
#define THR_UNTAG(c) ((Sh4 *)((uintptr_t)(c) & ~(uintptr_t)1))

/* mova, mov.l @(disp,PC) or mov.w @(disp,PC): io = (index << 16) | opcode. */
Sh4 *kpc(Sh4 *c, u32 io);
/* After the k-th instruction, an SR write or a store-queue flush, set
 * c->irq_dirty: take a pending interrupt like the dispatcher would, with the
 * next instruction as the return PC. NULL (the block returns) if one was
 * taken, after charging the k instructions; else the untagged c, and the
 * block carries on. */
Sh4 *cx_irqt(Sh4 *c, s32 k);
/* After the k-th instruction, a store, set c->irq_dirty (it hit a hardware
 * register): leave for the next instruction; the dispatcher takes the
 * interrupt (what v2 does after a templated store that hit hardware). */
void cx_irqx(Sh4 *c, s32 k);
/* Leave after n straight-line instructions, for c->pc + 2n (a length cut,
 * or a not-taken bt/s, bf/s). */
void cx_cut(Sh4 *c, s32 n);
/* Leave for a computed pc after n instructions. */
void cx_go(Sh4 *c, u32 pc, s32 n);
/* The block's n instructions end with a branch (its opcode is read from RAM:
 * the block's code hash covers it):
 *   cx_bt, cx_bf: bt / bf;
 *   cx_bsx: bt/s or bf/s, taken (its slot has run);
 *   cx_bra: bra; cx_d12: bsr's target only (PR was set before the slot);
 *   cx_bsr: bsr (sets PR: the slot does not touch PR);
 *   cx_braf, cx_bsrf, cx_jmp, cx_jsr: through Rn (the slot does not touch
 *   Rn, nor PR for the calls);
 *   cx_rts: to PR (the slot does not write PR);
 *   cx_sp: rte, trapa, sleep or an illegal opcode: the interpreter's
 *   handler, then back to the dispatcher (no chaining, as in v2).
 * Taken static branches run the idle-loop check where the interpreter's
 * handler does (bt, bf, bt/s, bf/s, bra). */
void cx_bt(Sh4 *c, s32 n);
void cx_bf(Sh4 *c, s32 n);
void cx_bsx(Sh4 *c, s32 n);
void cx_bra(Sh4 *c, s32 n);
void cx_d12(Sh4 *c, s32 n);
void cx_bsr(Sh4 *c, s32 n);
void cx_braf(Sh4 *c, s32 n);
void cx_bsrf(Sh4 *c, s32 n);
void cx_jmp(Sh4 *c, s32 n);
void cx_jsr(Sh4 *c, s32 n);
void cx_rts(Sh4 *c, s32 n);
void cx_sp(Sh4 *c, s32 n);
/* An opcode without a library routine of its own: the interpreter's
 * handler, tagged like a routine. */
Sh4 *kx(Sh4 *c, u32 op);
#ifdef SA_FAST_UNTIMED
/* The untimed set (docs/design/fast-generated-set.md): a block tests c->irq_dirty only after the handlers that may set it in
 * fast mode (an SR write that unmasks, a stop: tools/recomp/sh4recomp.py load_irq_handlers_ut), so the flag can be set
 * before a body instruction (a store to a hardware register) and kx returns c untagged; kxt is the tagged form
 * for those handlers. The exit helpers keep the instruction count n for the addresses but charge no slice. */
Sh4 *kxt(Sh4 *c, u32 op);
#endif

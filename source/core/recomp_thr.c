/* Helpers of the threaded tier (recomp_thr.h). Each exit does what
 * tools/recomp/sh4gen_v2.py emits inline for the same terminator, so either tier
 * can run any block: set pc, run the idle-loop check where the
 * interpreter's branch handler runs it (taken static branches only), charge
 * the slice, then chain like RECOMP_NEXT. Addresses come from the block's
 * entry PC in c->pc and the instruction's index; static targets from the
 * branch opcode in RAM, exactly as the handlers in sh4_ops.h compute them. */
#include "core/recomp_thr.h"

/* RECOMP_NEXT for the helpers: their signature differs from a block's, so
 * the chained call uses THR_TAIL instead of RECOMP_MUSTTAIL. */
#ifdef RECOMP_NO_CHAIN
#define CX_NEXT(c) return
#else
#define CX_NEXT(c) do { \
    const RecompFront *fe_ = recomp_next_entry(c); \
    if (LIKELY(recomp_next_ok((c), fe_))) { RecompFn next_ = fe_->fn; WH_SET((c), WH_GET(fe_)); THR_TAIL return next_(c); } \
    return; \
} while (0)
#endif

/* The slice charge of an exit: the untimed set (-DSA_FAST_UNTIMED, docs/design/fast-generated-set.md) has none (its chain
 * test, recomp_next_ok in recomp.h, reads no slice either). */
#ifdef SA_UNTIMED_NOSLICE
#define CX_CHARGE(c, n) ((void)(n))
#else
#define CX_CHARGE(c, n) ((c)->slice_left -= (n))
#endif

static inline u32 op_at(u32 pc) { return mem_fetch16(pc); }
static inline u32 tgt8(u32 bpc) { return bpc + 4 + (u32)((s32)(s8)(op_at(bpc) & 0xFF) * 2); }
static inline u32 tgt12(u32 bpc) { return bpc + 4 + (u32)(disp12((u16)op_at(bpc)) * 2); }
static inline u32 rn_at(u32 bpc) { return (op_at(bpc) >> 8) & 15; }
/* the delayed branch of an n-instruction block (its slot is the last one) */
static inline u32 dbr(const Sh4 *c, s32 n) { return c->pc + 2u * (u32)(n - 2); }

/* The interpreter's handler with cur_pc = the instruction's address (only
 * the PC-relative handlers read it). c is never tagged here: kpc follows a
 * tested body instruction or starts a delay slot. */
Sh4 *kpc(Sh4 *c, u32 io) {
    u32 op = io & 0xFFFFu;
    c->cur_pc = c->pc + 2u * (io >> 16);
    g_ops[op](c, (u16)op);
    return c;
}

Sh4 *cx_irqt(Sh4 *c, s32 k) {
    c = THR_UNTAG(c);
    u32 entry = c->pc;
    c->pc = entry + 2u * (u32)k;
    if (recomp_irq_taken(c)) { CX_CHARGE(c, k); return NULL; }
    c->pc = entry;  /* the block carries on: its entry PC again */
    return c;
}

void cx_irqx(Sh4 *c, s32 k) {
    c = THR_UNTAG(c);
    c->pc += 2u * (u32)k;
    CX_CHARGE(c, k);
}

void cx_cut(Sh4 *c, s32 n) {
    c = THR_UNTAG(c);
    c->pc += 2u * (u32)n;
    CX_CHARGE(c, n);
    CX_NEXT(c);
}

void cx_go(Sh4 *c, u32 pc, s32 n) {
    c = THR_UNTAG(c);
    c->pc = pc;
    CX_CHARGE(c, n);
    CX_NEXT(c);
}

void cx_bt(Sh4 *c, s32 n) {
    c = THR_UNTAG(c);
    u32 bpc = c->pc + 2u * (u32)(n - 1);
    if (c->sr & SR_T) { u32 t = tgt8(bpc); c->pc = t; idle_check(c, t, bpc); } else c->pc = bpc + 2;
    CX_CHARGE(c, n);
    CX_NEXT(c);
}

void cx_bf(Sh4 *c, s32 n) {
    c = THR_UNTAG(c);
    u32 bpc = c->pc + 2u * (u32)(n - 1);
    if (!(c->sr & SR_T)) { u32 t = tgt8(bpc); c->pc = t; idle_check(c, t, bpc); } else c->pc = bpc + 2;
    CX_CHARGE(c, n);
    CX_NEXT(c);
}

void cx_bsx(Sh4 *c, s32 n) {
    c = THR_UNTAG(c);
    u32 bpc = dbr(c, n), t = tgt8(bpc);
    c->pc = t;
    idle_check(c, t, bpc);
    CX_CHARGE(c, n);
    CX_NEXT(c);
}

void cx_bra(Sh4 *c, s32 n) {
    c = THR_UNTAG(c);
    u32 bpc = dbr(c, n), t = tgt12(bpc);
    c->pc = t;
    idle_check(c, t, bpc);
    CX_CHARGE(c, n);
    CX_NEXT(c);
}

void cx_d12(Sh4 *c, s32 n) {
    c = THR_UNTAG(c);
    c->pc = tgt12(dbr(c, n));
    CX_CHARGE(c, n);
    CX_NEXT(c);
}

void cx_bsr(Sh4 *c, s32 n) {
    c = THR_UNTAG(c);
    u32 bpc = dbr(c, n);
    c->pr = bpc + 4;
    c->pc = tgt12(bpc);
    CX_CHARGE(c, n);
    CX_NEXT(c);
}

void cx_braf(Sh4 *c, s32 n) {
    c = THR_UNTAG(c);
    u32 bpc = dbr(c, n);
    c->pc = bpc + 4 + c->r[rn_at(bpc)];
    CX_CHARGE(c, n);
    CX_NEXT(c);
}

void cx_bsrf(Sh4 *c, s32 n) {
    c = THR_UNTAG(c);
    u32 bpc = dbr(c, n);
    c->pc = bpc + 4 + c->r[rn_at(bpc)];
    c->pr = bpc + 4;
    CX_CHARGE(c, n);
    CX_NEXT(c);
}

void cx_jmp(Sh4 *c, s32 n) {
    c = THR_UNTAG(c);
    c->pc = c->r[rn_at(dbr(c, n))];
    CX_CHARGE(c, n);
    CX_NEXT(c);
}

void cx_jsr(Sh4 *c, s32 n) {
    c = THR_UNTAG(c);
    u32 bpc = dbr(c, n);
    c->pc = c->r[rn_at(bpc)];
    c->pr = bpc + 4;
    CX_CHARGE(c, n);
    CX_NEXT(c);
}

void cx_rts(Sh4 *c, s32 n) {
    c = THR_UNTAG(c);
    c->pc = c->pr;
    CX_CHARGE(c, n);
    CX_NEXT(c);
}

void cx_sp(Sh4 *c, s32 n) {
    c = THR_UNTAG(c);
    u32 addr = c->pc + 2u * (u32)(n - 1), op = op_at(addr);
    c->cur_pc = addr;
    c->pc = addr + 2;
    g_ops[op](c, (u16)op);
    CX_CHARGE(c, n);
}

#ifdef SA_FAST_UNTIMED
/* untimed (recomp_thr.h): kx untagged, kxt tagged (the handlers that may set c->irq_dirty in fast mode) */
Sh4 *kx(Sh4 *c, u32 op) {
    g_ops[op](c, (u16)op);
    return c;
}

Sh4 *kxt(Sh4 *c, u32 op) {
    g_ops[op](c, (u16)op);
    return THR_TAG(c);
}
#else
Sh4 *kx(Sh4 *c, u32 op) {
    g_ops[op](c, (u16)op);
    return THR_TAG(c);
}
#endif

#pragma once
/* The fused model draw ("draw glue"; config drawglue; docs/design/fast-apps.md "Draw glue").
 *
 * The Ninja basic-model draw runs as a chain of natives. A model entry (game_native2.c g2_model: the visibility
 * flag, the cull, the register saves) calls the transform, the lighting, the Kamui context save, the mesh-set loop
 * (g2_mesh) and the context restore; the mesh-set loop calls the strip submit (nj_tex_strips) or the near-clip walk
 * (nj_clip_walk) per mesh set; the walk calls the triangle clipper (nj_clipper), which leaves after each of its
 * `ldc sr`. Every call and every return was an exit to the dispatcher: a front-cache lookup, an indirect jump, and
 * the caller entered again (its prologue, the switch over its return addresses).
 *
 * With the switch on, these three callers call the stage's native as a C function and, when it comes back to the
 * caller's return address, go on in the same C frame:
 *  - A stage is called only when the dispatcher would run that very native there now: the front cache holds it for
 *    the stage's PC at this code generation (dg_stage_ok; the slot is only looked at, never filled: no lookup of our
 *    own, so fast-probe's rule holds), nothing is pending (c->irq_dirty) and its table cost (1) fits the slice:
 *    recomp_next_ok's test on that entry.
 *  - While it runs, g_dg_ret is 1: the stages' final exits (DG_RET_TO_CALLER) return instead of chaining. Returning
 *    is always exact: the code below decides what runs next from the state the stage published.
 *  - The caller goes on only if the stage left at the caller's return address, no store hit watched code since the
 *    caller was entered (c->code_gen), nothing is pending, the caller fits and its entry tests still pass (FPU mode,
 *    gbr): then the dispatcher would have run the caller there too. Its code range is verified at that code_gen, and
 *    no earlier lookup step claims those PCs (no sync range, idle-skip head or movie entry lies in them). Anything
 *    else returns to the dispatcher (or chains) from the state the stage left.
 *  - DG_NO_FALLBACK: a stage called this way must never jump into generated code. On the 3DS generated blocks are
 *    compiled with -fcall-used-r4 ... -fcall-used-r10 and keep none of those registers; only recomp_enter (sh4.c), the
 *    dispatcher's way in, saves them for its caller. A native that tail-calls a block (nj_tex_strips' native_fallback
 *    when nothing fits) would return to our C caller with its r4-r10 lost (the host's clang has no such flag, so no host
 *    run can show it). So with g_dg_ret set every stage returns untouched where it would fall back or chain, and the
 *    caller leaves (the dispatcher then runs the stage again, falling back as before).
 * So the same natives run, in the same order, on the same state; only the ways between them change. Every path the
 * switch does not take is today's exit. The exact engine's 3DS builds (no longer made) compiled none of it (DG_BUILD 0), nor does a build
 * without one of the two native sets. The g2 self-test builds (GAME2_SELFTEST, NATIVE_SELFTEST) keep g2_model's and
 * g2_mesh's calls out (their self-test replays one native run in the interpreter; a run with stages inside would
 * compare other natives' TA output too); NATIVE_TEST_EXITS also leaves at pseudo-random calls. */
#include "core/recomp.h"
#include "core/fast/fast.h"

#if FAST_RT && !defined(NO_DRAWGLUE) && !defined(NO_NATIVE_NINJA) && !defined(NO_NATIVE_GAME2)
#define DG_BUILD 1
#else
#define DG_BUILD 0
#endif

#if DG_BUILD
/* The stages, by the PC a caller calls them at. The clipper's later entries (after its ldc exits) are stages too:
 * each PC has its own front-cache slot. */
enum {
    DG_TR,      /* 0x8C037294 nj_transform */
    DG_LT,      /* 0x8C037350 nj_light */
    DG_KS,      /* 0x8C605CEC g2_kctx (save) */
    DG_KR,      /* 0x8C605D4A g2_kctx (restore) */
    DG_MESH,    /* 0x8C0376D0 g2_mesh */
    DG_TX,      /* 0x8C037990 nj_tex_strips */
    DG_CW,      /* 0x8C037CCC nj_clip_walk */
    DG_CL,      /* 0x8C037EE0 nj_clipper; DG_CL + 1..5 its other entries CL_BODY, CL_EDGE, CL_EMIT, CL_RET1, CL_RET2 */
    DG_N = DG_CL + 6
};

extern int g_drawglue;          /* the switch: config drawglue (the 3DS apps, default 1); host SA_DRAWGLUE (default 1) */
extern u8 g_dg_ret;             /* 1 while a caller runs a stage: the stage's final exit returns instead of chaining */
extern u32 g_dg_gen, g_dg_ok;   /* bit k of g_dg_ok: stage k was seen in the front cache at code_gen g_dg_gen */
extern u32 g_dg_wh[DG_N];       /* hardware test: the stage's where kind (its front-cache entry's) */
extern const u32 g_dg_pc[DG_N];
/* Slow path of dg_may: is the front cache's slot for stage k's PC that stage's native now? Records it. */
int dg_stage_check(const Sh4 *c, unsigned k);

/* The natives that are stages (ninja_native.c, game_native2.c; not static in DG_BUILD). */
void nj_transform(Sh4 *c);
void nj_light(Sh4 *c);
void nj_tex_strips(Sh4 *c);
void nj_clip_walk(Sh4 *c);
void nj_clipper(Sh4 *c);
void g2_kctx(Sh4 *c);
void g2_mesh(Sh4 *c);

#ifdef SA_UNTIMED_NOSLICE
#define DG_FITS(c) 1
#else
#define DG_FITS(c) ((c)->slice_left >= 1)       /* a native's table cost (1) fits: recomp_next_ok */
#endif

/* Stage k may be called now (c->pc = its PC, the slice published). irq_dirty is read first (volatile). */
static inline int dg_may(const Sh4 *c, unsigned k) {
    return g_drawglue && !c->irq_dirty && DG_FITS(c) &&
           ((g_dg_gen == c->code_gen && ((g_dg_ok >> k) & 1u)) || dg_stage_check(c, k));
}
/* Run stage fn (direct call: fn is a constant at every site) and return to the caller. */
static inline void dg_call(Sh4 *c, void (*fn)(Sh4 *), unsigned k) {
    const u8 o = g_dg_ret;
    g_dg_ret = 1;
    WH_SET(c, g_dg_wh[k]);
    (void)k;
    fn(c);
    g_dg_ret = o;
}
/* After a stage: the caller (entered at code_gen gen) may go on at ret. */
static inline int dg_back(const Sh4 *c, u32 ret, u32 gen) {
    return !c->irq_dirty && c->pc == ret && c->code_gen == gen && DG_FITS(c);
}
/* At a stage's final exit: return to the caller that called it. */
#define DG_RET_TO_CALLER() UNLIKELY(g_dg_ret)

/* A caller's exit to stage k, out of line (one copy for every call site: the I-cache), with c->pc = the stage's PC
 * and c->slice_left published by the caller, which entered (or went on) at code_gen gen with slice left0. Returns 0
 * when the stage may not run now (nothing changed: the caller takes today's exit), 1 when it ran and the caller goes
 * on at ret (with its FPU-mode entry test: PR = SZ = 0) with c->slice_left, -1 when it ran and the caller must leave
 * from the state the stage published. */
int dg_run(Sh4 *c, unsigned k, u32 ret, u32 gen, s32 left0);

#ifndef __3DS__
/* Host statistics (SA_DRAWGLUE_STATS=1, or SA_GAME_NATIVE_STATS): per stage, calls made, calls declined (dg_may
 * said no: the switch, pending, the slice, not in the front cache), returns the caller went on from, and the rest. */
extern u64 g_dg_st[DG_N][4];
#define DG_ST(k, i) (g_dg_st[k][i]++)
#else
#define DG_ST(k, i) ((void)0)
#endif

#else /* !DG_BUILD */
#define DG_RET_TO_CALLER() 0
#endif

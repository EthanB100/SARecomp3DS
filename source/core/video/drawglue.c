/* The draw glue, the fused model draw: the switch, the stage call, the stages' front-cache check and the host statistics
 * (drawglue.h). */
#include "core/video/drawglue.h"
#include "core/natives/ninja_native.h" /* NATIVE_INSNS */

#if DG_BUILD

int g_drawglue = 1;
u8 g_dg_ret;
u32 g_dg_gen, g_dg_ok;
u32 g_dg_wh[DG_N];

const u32 g_dg_pc[DG_N] = {
    0x8C037294u, 0x8C037350u, 0x8C605CECu, 0x8C605D4Au, 0x8C0376D0u, 0x8C037990u, 0x8C037CCCu,
    /* the clipper: CL_ENTRY, CL_BODY, CL_EDGE, CL_EMIT, CL_RET1, CL_RET2 (ninja_native.c) */
    0x8C037EE0u, 0x8C037EF2u, 0x8C038004u, 0x8C0381C4u, 0x8C037FE0u, 0x8C03828Eu,
};
static void (*const k_dg_fn[DG_N])(Sh4 *) = {
    nj_transform, nj_light, g2_kctx, g2_kctx, g2_mesh, nj_tex_strips, nj_clip_walk,
    nj_clipper, nj_clipper, nj_clipper, nj_clipper, nj_clipper, nj_clipper,
};

int dg_run(Sh4 *c, unsigned k, u32 ret, u32 gen, s32 left0) {
    if (!dg_may(c, k)) { DG_ST(k, 1); return 0; }
    NATIVE_INSNS(c, left0 - c->slice_left);   /* the caller's instructions so far, as its exit counts them */
    DG_ST(k, 0);
    dg_call(c, k_dg_fn[k], k);
    if (!dg_back(c, ret, gen) || (c->fpscr & (FPSCR_PR | FPSCR_SZ))) { DG_ST(k, 3); return -1; }
    DG_ST(k, 2);
    return 1;
}

/* The dispatcher would run stage k's native at its PC now when the front cache's slot for that PC holds it: slots
 * hold only verdicts reached since the last store into watched code (recomp_invalidate empties every older one), a
 * verdict depends only on the code bytes (and the switches fixed at boot), and the stage's n (1) is tested by the
 * caller. Seen once at a code_gen, it holds until code_gen moves, even if another PC takes the slot later (a new
 * lookup would reach the same verdict). The slot is not filled here: an empty or other slot means "not now", the
 * caller takes today's exit, and the dispatcher's own lookup fills it for the next time. */
int dg_stage_check(const Sh4 *c, unsigned k) {
    const u32 pc = g_dg_pc[k];
    const RecompFront *fe = &g_recomp_front[RECOMP_SLOT(pc)];
    if (fe->pc != pc || fe->n == RECOMP_NONE || fe->fn != k_dg_fn[k]) return 0;
    if (g_dg_gen != c->code_gen) { g_dg_gen = c->code_gen; g_dg_ok = 0; }
    g_dg_ok |= 1u << k;
    g_dg_wh[k] = WH_GET(fe);
    return 1;
}

#ifndef __3DS__
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
u64 g_dg_st[DG_N][4];

static void dg_report(void) {
    static const char *const name[DG_N] = {"transform", "lighting", "kctx save", "kctx restore", "mesh", "strips",
                                           "clip walk", "clipper", "clipper body", "clipper edge", "clipper emit",
                                           "clipper ret1", "clipper ret2"};
    printf("drawglue: on %d (calls, declined, went on, other exits)\n", g_drawglue);
    for (unsigned k = 0; k < DG_N; k++)
        if (g_dg_st[k][0] | g_dg_st[k][1])
            printf("  %-13s %08X %llu %llu %llu %llu\n", name[k], g_dg_pc[k], (unsigned long long)g_dg_st[k][0],
                   (unsigned long long)g_dg_st[k][1], (unsigned long long)g_dg_st[k][2],
                   (unsigned long long)g_dg_st[k][3]);
}

/* host switches: SA_DRAWGLUE=0 turns it off; SA_DRAWGLUE_STATS=1 (or SA_GAME_NATIVE_STATS) prints the counts */
__attribute__((constructor)) static void dg_host_init(void) {
    const char *v = getenv("SA_DRAWGLUE");
    if (v && *v) g_drawglue = atoi(v) != 0;
    const char *s = getenv("SA_DRAWGLUE_STATS");
    if (!s) s = getenv("SA_GAME_NATIVE_STATS");
    if (s && *s && strcmp(s, "0")) atexit(dg_report);
}
#endif

#endif /* DG_BUILD */

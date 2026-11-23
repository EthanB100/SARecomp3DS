#pragma once
/* The lighting native's palette index (ninja_native.c lt_loop, the loop at 0x8C0373D2), two ways, and the boot sample
 * of the second (docs/design/natives.md, "The lighting clamp in integer"; tests/ltclamp_check.c sweeps every float).
 *
 * The guest code: ftrc frN,fpul ; sts fpul,rX ; cmp/pz rX ; bt ; mov #0,rX ; cmp/gt r12,rX ; bf ; mov r12,rX with
 * r12 = 255. FTRC truncates toward zero, saturates and gives 0x80000000 for a NaN; every taken mov is one more
 * instruction (a clamping move). */
#include "core/sh4_ops.h"

/* The first pass: decided on the float. The integer is < 0 exactly when !(f > -1) (a NaN too) and > 255 exactly
 * when f >= 256. *cl counts the clamping moves. */
static inline u32 lut_index(f32 f, u32 *cl) {
    if (LIKELY(f > -1.0f && f < 256.0f)) return (u32)(s32)f;
    (*cl)++;
    return f >= 256.0f ? 255u : 0u;
}

/* NJD_LTCLAMP: the conversion alone: truncation toward zero, saturation to 0x7FFFFFFF / 0x80000000, a NaN gives 0
 * (ARM's vcvt.s32.f32, the instruction of ftrc_f32 without its NaN fix; it truncates whatever FPSCR.RMode says, and
 * a denormal gives 0 with or without flush to zero). The host has a model of it. For every non-NaN float the clamp
 * of this integer to 0..255 is lut_index's index, and (u32)x > 255 is lut_index's move; a NaN gives index 0 like
 * lut_index but no move (lut_index counts one): ninja_native.c lt_clamp_loop recounts a batch that held a NaN. */
#if defined(__arm__) && defined(__VFP_FP__) && !defined(SA_FTRC_REF)
static inline s32 lt_cvt(f32 v) {
    f32 t;
    __asm__("vcvt.s32.f32 %0, %1" : "=t"(t) : "t"(v));
    return (s32)f2u(t);
}
#else
static inline s32 lt_cvt(f32 v) { return v != v ? 0 : (s32)ftrc_ref((f64)v); }
#endif
static inline u32 lt_clamp8(s32 x) { return x < 0 ? 0u : x > 255 ? 255u : (u32)x; }
static inline u32 lt_moved(s32 x) { return (u32)x > 255u; }

/* The boot sample (ninja_native.c, at the first native lookup; tests/ltclamp_check.c): the edge floats through
 * lt_cvt on the instruction itself against lut_index: equal index and move for every non-NaN, index 0 and no move
 * for a NaN. Returns how many held; *pn = how many were tried. */
static inline int lt_clamp_sample(int *pn) {
    /* two tables (the guard's rule on long runs of numbers) */
    static const u32 k_pat0[] = {
        0x7FC00000u, 0xFFC00000u, 0x7F800001u, 0xFF800001u, 0x7FBFFFFFu, 0x7FFFFFFFu, 0xFFFFFFFFu, /* NaNs */
        0x7F800000u, 0xFF800000u,                                     /* +-infinity */
        0xBF800000u, 0xBF7FFFFFu, 0xBF800001u, 0xC0000000u,           /* -1, the float above -1, below it, -2 */
        0x80000000u, 0x00000000u, 0x3F000000u, 0xBF000000u, 0x3F7FFFFFu, 0x3F800000u}; /* -0, 0, +-0.5, 1 - ulp, 1 */
    static const u32 k_pat1[] = {
        0x42FF0000u, 0x437F0000u, 0x437F8000u, 0x437FFFFFu,           /* 127.5, 255, 255.5, the last float below 256 */
        0x43800000u, 0x43800001u, 0x43808000u,                        /* 256, above it, 257 */
        0x4F000000u, 0x4EFFFFFFu, 0xCF000000u, 0xCF000001u, 0x4F000001u, /* +-2^31 and their neighbours */
        0x7F7FFFFFu, 0xFF7FFFFFu,                                     /* the largest floats */
        0x00000001u, 0x80000001u, 0x007FFFFFu, 0x807FFFFFu, 0x00800000u, 0x80800000u}; /* denormals, smallest normals */
    const unsigned n0 = sizeof k_pat0 / sizeof k_pat0[0], n1 = sizeof k_pat1 / sizeof k_pat1[0];
    int good = 0, n = 0;
    for (unsigned i = 0; i < n0 + n1; i++) {
        volatile u32 b = i < n0 ? k_pat0[i] : k_pat1[i - n0];
        const f32 f = u2f(b);
        const s32 x = lt_cvt(f);
        u32 cl = 0;
        const u32 want = lut_index(f, &cl);
        const int nan = (b & 0x7F800000u) == 0x7F800000u && (b & 0x007FFFFFu);
        if (nan ? lt_clamp8(x) == 0 && lt_moved(x) == 0 : lt_clamp8(x) == want && lt_moved(x) == cl) good++;
        n++;
    }
    *pn = n;
    return good;
}

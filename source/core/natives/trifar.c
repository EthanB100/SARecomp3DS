/* The sphere query steps over its far triangles: the guest's side (trifar_guest.h; the test itself: trifar.h). */
#include "core/natives/trifar_guest.h"

#include "core/natives/native_common.h"
#include "core/natives/ninja_native.h" /* recomp_code_ok */

/* the vertices of a triangle record: three points from +24 on; NULL: not a record the loop could read plainly */
static inline const f32 *trifar_vert(u32 p) {
    return (p & 3) || !ram_in(p, 64) ? NULL : (const f32 *)(const void *)(MEM_RAM_PTR(p) + 24);
}
#define TRIFAR_VERT(p) trifar_vert(p)
#ifndef __3DS__
u64 g_trifar_note[2];
#define TRIFAR_NOTE(k) (g_trifar_note[k]++)
#endif
#include "core/natives/trifar.h"

int g_trifar_on;
u32 g_trifar_run, g_trifar_skipped;
#ifndef __3DS__
int g_trifar_plant;
#endif

static inline u32 rd32(u32 a) { u32 v; memcpy(&v, MEM_RAM_PTR(a), 4); return v; }

/* The routine, every function whose result it tests with, and the constants that the arc functions load: the margins of
 * trifar.h are derived from this code. */
typedef struct TfCode { u32 lo, bytes, hash; } TfCode;
#define TF(what, lo, bytes, hash) {lo, bytes, hash}
static const TfCode k_tf_code[] = {
    TF(the routine, TRIFAR_LO, TRIFAR_BYTES, 0x078D9290u),
    TF(cross product, 0x8C027360u, 0x42u, 0xE5DABB6Fu),
    TF(length, 0x8C63A69Cu, 0x10u, 0x5A8895DCu),
    TF(normalize, 0x8C63A88Cu, 0x20u, 0x73E97A99u),
    TF(acosf with its error word, 0x8C10CF48u, 0x50u, 0xFAFAF7CBu),
    TF(acosf, 0x8C10E4D0u, 0x1Cu, 0xE708DDC3u),
    TF(asinf, 0x8C10E4ECu, 0xF4u, 0x977C5D5Fu),
    TF(atan2f with its error word, 0x8C10D038u, 0x50u, 0x249BE674u),
    TF(atan2f, 0x8C10E5E0u, 0x58u, 0x05D3F207u),
    TF(atanf, 0x8C10EEC4u, 0x1E0u, 0x9D423D7Eu),
    TF(the scaling they call, 0x8C10E6F8u, 0xC0u, 0xA9157630u),
    TF(their polynomial and split, 0x8C10FAD4u, 0x128u, 0x5FD5A052u),
    TF(their constants, 0x8C16012Cu, 0x54u, 0x3039A1ACu),
    TF(their table and coefficients, 0x8C1602C4u, 0x30u, 0xA62DDEC0u),
    TF(matrix push, TRIFAR_PUSH, 0x80u, 0xCCB17DEBu),
    TF(matrix pop, 0x8C639AD8u, 0x40u, 0x7ED0E4CFu),
    TF(rotation about x, 0x8C639E08u, 0x90u, 0x19ED6DE3u),
    TF(rotation about y, 0x8C639E9Cu, 0x96u, 0xAC0E357Eu),
    TF(point transform, 0x8C638E0Cu, 0x58u, 0x7F1DCED0u),
};
#undef TF
#define TF_NCODE (sizeof k_tf_code / sizeof k_tf_code[0])

int trifar_code_ok(void) {
    static u32 epoch[TF_NCODE];
    static u8 ok[TF_NCODE];
    for (unsigned i = 0; i < TF_NCODE; i++)
        if (!recomp_code_ok(k_tf_code[i].lo, k_tf_code[i].bytes, k_tf_code[i].hash, &epoch[i], &ok[i])) return 0;
    return 1;
}

#define MX_MAX 0x8C88F5D8u   /* the matrix stack: maximum depth, depth (matrix_native.c) */
#define MX_DEPTH 0x8C88F5DCu

static TrifarRun g_kept; /* from one push to the next */

s32 trifar_count(const Sh4 *c, u32 *fr12) {
    static const f32 k_unit[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    const u32 s = c->r[13], list = c->r[12], fp = c->r[15], unit = c->r[4];
    if (((s | list | fp | unit) & 3) || !ram_in(s, 28) || !ram_in(fp, TRIFAR_FRAME) || !ram_in(unit, 64)) return 0;
    const s32 left = (s32)rd32(fp + TRIFAR_LEFT);
    if (left < 2 || left > TRIFAR_LIST_MAX || !ram_in(list, 4u * (u32)left)) return 0;
    /* a push that would do nothing, or a pop: not the loop as it always runs; the frame starts from the unit matrix */
    const s32 depth = (s32)rd32(MX_DEPTH);
    if (depth < 1 || depth >= (s32)rd32(MX_MAX) || memcmp(MEM_RAM_PTR(unit), k_unit, 64)) return 0;
    f32 rs = 0.0f;
    const s32 n = trifar_ahead((const f32 *)(const void *)MEM_RAM_PTR(s), (const u32 *)(const void *)MEM_RAM_PTR(list), left,
                               rd32(TRIFAR_HITS), rd32(TRIFAR_ERRNO_WORD) == TRIFAR_ERRNO_NAN, &rs, &g_kept);
    memcpy(fr12, &rs, 4);
    return n;
}

#ifndef __3DS__
s32 trifar_count_anew(const Sh4 *c, u32 *fr12) {
    const TrifarRun keep = g_kept;
    const u64 note[2] = {g_trifar_note[0], g_trifar_note[1]};
    g_kept = trifar_anew(ram_in(c->r[15], TRIFAR_FRAME) ? (s32)rd32(c->r[15] + TRIFAR_LEFT) : 0);
    const s32 n = trifar_count(c, fr12);
    g_kept = keep;
    memcpy(g_trifar_note, note, sizeof note);
    return n;
}
#endif

int trifar_step(Sh4 *c) {
    u32 fr12;
    const s32 n = g_trifar_on ? trifar_count(c, &fr12) : 0;
    if (!n) { g_trifar_run++; return 0; }
    g_trifar_skipped += (u32)n;
    if (!TRIFAR_PLANT(6)) c->fr[12] = fr12;
    c->r[12] += 4u * (u32)n;
    const u32 a = c->r[15] + TRIFAR_LEFT;
    sh4_write32(c, a, rd32(a) - (u32)n);
    return 1;
}

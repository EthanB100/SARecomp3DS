/* The search along a line, when the line is very long (longline.h says what for).
 *
 * When is a point out of reach? The box: half its width W and height H, 50 deep; the player: radius r, half his height h. The
 * loop turns the difference of the point and the box's middle by the box's angle about y, L, and calls it a hit when
 * |L.y| < H + h, |L.x| < W + r and -50 < L.z < 50 + r. L.y is the difference itself; and turned back, neither x nor z of the
 * difference can be longer than |L.x| + |L.z|. So it is no hit with |y| >= H + h or with |x| or |z| >= W + r + 50 + r; the
 * bounds are taken a quarter and one unit larger, thousands of times what the rounding of the sine and the sums can do. A
 * difference that is not a number, or infinite, is no hit in the game either (every comparison fails). */
#include "core/natives/longline.h"
#include "core/natives/game_native.h"  /* g_routines, RTN_LINE */
#include "core/natives/native_common.h"
#include "core/natives/ninja_native.h" /* recomp_code_ok */
#define RT_CHECK_ONLY
#include "core/natives/routines.h"     /* RT_ON, RT_NOTE */
#include <math.h>

/* The search, what turns a point into the box's directions, and what that calls: all below is derived from this code. */
typedef struct LlCode { u32 lo, bytes, hash; } LlCode;
#define LL(what, lo, bytes, hash) {lo, bytes, hash}
static const LlCode k_ll_code[] = {
    LL(the search, 0x8C032D98u, 0x38Au, 0x9EBD6796u),
    LL(its constant for the depth behind, 0x8C033260u, 4u, 0xD8E3E927u),
    LL(a point in the box own directions, 0x8C031A84u, 0x98u, 0x8AA6F9A9u),
    LL(matrix push, 0x8C639BB0u, 0x80u, 0xCCB17DEBu),
    LL(matrix pop, 0x8C639AD8u, 0x40u, 0x7ED0E4CFu),
    LL(rotation about y, 0x8C639E9Cu, 0x96u, 0xAC0E357Eu),
    LL(vector transform, 0x8C638E68u, 0x68u, 0x5452BCCCu),
};
#undef LL
#define LL_NCODE (sizeof k_ll_code / sizeof k_ll_code[0])

#ifndef LONGLINE_MIN
#define LONGLINE_MIN 4096   /* shorter lines are the game's: no arrival needs as many points (docs/design/natives.md) */
#endif
#define LONGLINE_LAST 2     /* so many passes at the end are the game's */

#ifndef LONGLINE_PLANT
#define LONGLINE_PLANT(k) 0 /* planted faults, for the forged test (tests/longline_check.c) */
#endif

/* The bounds of x, y and z for a box of half the width and height SIZE and a player of radius r and half the height h; 0: no use. */
static inline int longline_far(const f32 *restrict size, f32 r, f32 h, f32 *restrict far) {
    r = fabsf(r);
    far[0] = far[2] = (fabsf(size[0]) + r + r + (LONGLINE_PLANT(1) ? 0.0f : 50.0f)) * 1.25f + 1.0f;
    far[1] = (fabsf(size[1]) + fabsf(h)) * 1.25f + 1.0f;
    return far[0] < 1.0e6f && far[1] < 1.0e6f;
}

/* The point p, whose pass is due, the step to the next one, the box's middle and the bounds: goes on over at most n points that are
 * out of reach; returns how many and leaves the point it came to in p. */
static inline u32 longline_ahead(f32 *restrict p, const f32 *restrict step, const f32 *restrict mid, const f32 *restrict far, u32 n) {
    const u32 all = n;
    while (n) {
        f32 q = 0.0f;                       /* so many more passes cannot get there either */
        int out = 0;
        for (int i = 0; i < 3; i++) {
            const f32 d = fabsf(LONGLINE_PLANT(4) ? p[i] : p[i] - mid[i]);
            if (d < far[i]) continue;
            out = 1;
            /* a pass moves it by the step and by the sum's rounding, at most the last place of the longest it can be on the way */
            const f32 over = (d - far[i]) * 0.999f, reach = LONGLINE_PLANT(3) ? 0.0f : (fabsf(p[i]) + over) * 0x1p-22f;
            const f32 most = over / (fabsf(step[i]) * 1.001f + reach);
            if (most > q) q = most;         /* (one that is no number says nothing) */
        }
        if (!out) break;
        f32 x = FCANON(p[0] + step[0]), y = FCANON(p[1] + step[1]), z = FCANON(p[2] + step[2]);
        if (f2u(x) == f2u(p[0]) && f2u(y) == f2u(p[1]) && f2u(z) == f2u(p[2])) { n = 0; break; }  /* it stays there */
        u32 k = (u32)q;                     /* (below 2^22: the reach) */
        if (k > n - 1u) k = n - 1u;
        n -= k + 1u;
        if (LONGLINE_PLANT(2)) { x += (f32)k * step[0]; y += (f32)k * step[1]; z += (f32)k * step[2]; k = 0; }
        for (; k; k--) { x += step[0]; y += step[1]; z += step[2]; }
        p[0] = FCANON(x); p[1] = FCANON(y); p[2] = FCANON(z);
    }
    return all - n;
}

static int longline_code_ok(void) {
    static u32 epoch[LL_NCODE];
    static u8 ok[LL_NCODE];
    for (unsigned i = 0; i < LL_NCODE; i++)
        if (!recomp_code_ok(k_ll_code[i].lo, k_ll_code[i].bytes, k_ll_code[i].hash, &epoch[i], &ok[i])) return 0;
    return 1;
}

static inline u32 rd32(u32 a) { u32 v; memcpy(&v, MEM_RAM_PTR(a), 4); return v; }
static void rd_vec(u32 a, f32 *o) { memcpy(o, MEM_RAM_PTR(a), 12); }
static void wr_vec(u32 a, const f32 *v) { memcpy(MEM_RAM_PTR(a), v, 12); }

#define MX_MAX 0x8C88F5D8u    /* the matrix stack: maximum depth, depth (matrix_native.c) */
#define MX_DEPTH 0x8C88F5DCu
#define MX_UNIT 0x8C67C580u   /* the unit matrix that a point's directions start from */
#define MX_NORMED 0x8C88FFB0u /* not 0: the vector transform gives unit vectors */

/* The frames at the push. 0x8C031A84's, from r15 on: +16 the point less the box's middle, +28 where it returns to, +32 the
 * search's r14; then the search's, F: +0 W, +4 H, +28 the point in the box's directions, +40 the step, +76 the middle, +88 the
 * point. r10: the passes left after this one, more than 0 while they go along the line; fr14, fr15: r and h. */
#define LL_FRAME 36u          /* F - r15 */
#define LL_BYTES (LL_FRAME + 100u)
#define LL_BACK 0x8C032FC6u   /* the search, after 0x8C031A84 */

#if !defined(__3DS__) && !defined(RT_TEST)
/* The proof (host, SA_LONGLINE_SHADOW=1): nothing is passed over; the interpreter runs the passes of the same points in the game's
 * memory, and no clock counts them. The run then has to be the same, field by field, as one that passes over them, and where they end
 * the loop's variables have to be the ones that longline would have left. r10: the passes left there. */
static int longline_shadow(Sh4 *restrict c, const u32 r10, const f32 *restrict p, const f32 *restrict d) {
    static int on = -1;
    if (on < 0) { const char *v = getenv("SA_LONGLINE_SHADOW"); on = v && atoi(v); }
    if (!on) return 0;
    Sh4 t = *c;
    u64 n = 0;
    f32 q[3], e[3];
    t.pc = 0x8C639BB0u;
    do { t.slice_left = 100; sh4_step1_body(&t); n++; } while (!t.stop && (t.pc != 0x8C639BB0u || t.r[10] != r10 || t.r[15] != c->r[15]));
    rd_vec(t.r[15] + LL_FRAME + 88u, q);
    rd_vec(t.r[15] + 16u, e);
    const int same = !t.stop && t.pr == c->pr && !memcmp(p, q, 12) && !memcmp(d, e, 12) && t.fr[2] == f2u(d[2]) && t.fr[3] == c->fr[3] &&
                     !memcmp(t.xf, c->xf, sizeof t.xf) && t.fpscr == c->fpscr && !((t.sr ^ c->sr) & ~1u);
    u32 regs = 0;
    for (int i = 0; i < 16; i++) regs |= (u32)(t.r[i] != c->r[i]) << i | (u32)(t.fr[i] != c->fr[i]) << (16 + i);
    printf("longline shadow: %s, %u points, %llu instructions, at (%g, %g, %g); other registers %08X\n", same ? "equal" : "MISMATCH",
           (unsigned)(c->r[10] - r10), (unsigned long long)n, q[0], q[1], q[2], (unsigned)regs);
    fflush(stdout);
    memcpy(c->r, t.r, sizeof c->r);
    memcpy(c->fr, t.fr, sizeof c->fr);
    c->sr = t.sr;
    c->fpul = t.fpul;
    c->mach = t.mach;
    c->macl = t.macl;
    return 1;
}
#endif

void longline(Sh4 *c) {
    static const f32 k_unit[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    const u32 s = c->r[15], f = s + LL_FRAME;
    const s32 left = (s32)c->r[10];
    if (left < LONGLINE_MIN || !RT_ON(RTN_LINE) || (s & 3u) || !ram_in(s, LL_BYTES)) return;
    if (rd32(s + 28u) != LL_BACK || rd32(s + 32u) != f + 40u || c->r[14] != f + 28u || c->r[4] != MX_UNIT) return;
    if ((c->fpscr & (FPSCR_PR | FPSCR_SZ)) || rd32(MX_NORMED) || memcmp(MEM_RAM_PTR(MX_UNIT), k_unit, 64) ||
        (s32)rd32(MX_DEPTH) >= (s32)rd32(MX_MAX) || !ram_unwatched(s & (RAM_SIZE - 1u), LL_BYTES) || !longline_code_ok()) return;
    f32 p[3], step[3], mid[3], far[3], size[2];
    rd_vec(f + 88u, p);
    rd_vec(f + 40u, step);
    rd_vec(f + 76u, mid);
    memcpy(size, MEM_RAM_PTR(f), 8);
    if (!longline_far(size, u2f(c->fr[14]), u2f(c->fr[15]), far)) return;
    const u32 n = longline_ahead(p, step, mid, far, (u32)left - (LONGLINE_PLANT(5) ? 0u : LONGLINE_LAST));
    if (!n) return;
    f32 d[3];
    for (int i = 0; i < 3; i++) d[i] = FCANON(p[i] - mid[i]);
    RT_NOTE(RTN_LINE, n);
#if !defined(__3DS__) && !defined(RT_TEST)
    if (longline_shadow(c, (u32)left - n, p, d)) return;
#endif
    c->r[10] = (u32)left - n;
    wr_vec(f + 88u, p);
    wr_vec(s + 16u, d);
    c->fr[2] = f2u(d[2]);
    dc_log("long line: %d points, %u passed over\n", (int)left, (unsigned)n);
}

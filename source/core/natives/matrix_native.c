/* Native blocks for the Ninja library's matrix functions (static 1ST_READ code
 * at 0x8C638E00-0x8C63A9FF): matrix stack push/pop, load/store of the current
 * matrix (XMTRX), translate, rotate, scale, point and vector transforms, a
 * few scalar helpers, and the 4x4 inverse with its determinant (0x8C64F32C).
 * Over a play session they run about 8% of all SH-4 instructions, mostly in
 * 5-45 instruction calls (the object-tree walker at 0x8C036BC0 calls push,
 * translate, rotate, scale and pop for every node).
 *
 * Same contract as ninja_native.c (see there and recomp.h): a block runs the
 * guest code at its PC exactly as the interpreter would, updates c->pc and
 * c->slice_left itself, and is used only while the function's code bytes
 * (literal pools included) hash to the recorded value. The functions are
 * straight-line apart from a few branches whose direction is known at entry,
 * so each call (for the inverse: the tail after the determinant call) is one
 * segment of fixed SH-4 length:
 *
 *  - It runs only if the whole path fits in the slice, the FPU is in the mode
 *    the code was written for (FPSCR.PR = SZ = 0; FR does not matter, XMTRX is
 *    c->xf either way) and every guest store of the path lands in main RAM on
 *    32-byte lines that hold no watched code (and every load in main RAM).
 *    Otherwise it interprets one instruction and the generated code or the
 *    interpreter takes the call from there. Rare paths (the in-memory-matrix
 *    variants of rotate and scale) always go that way.
 *  - Under those conditions no store can raise an interrupt or hit watched
 *    code, and nothing else observes guest memory before the block returns, so
 *    a store sequence is replaced by its final bytes. Loads and stores still
 *    happen in program order where a load could see an earlier store.
 *  - Floats use the expressions of sh4_ops.h: op_ftrv / op_fipr sums in the
 *    same order, FCANON on every arithmetic result, fsca through the same
 *    table (fsca()), fneg/fabs as bit operations, register copies as bit
 *    copies.
 *  - Every path ends in rts, which does no idle check; the forward branches
 *    inside do none either.
 *
 * Function names are guesses from Ninja conventions (njPushMatrix, ...). */
#include "core/natives/matrix_native.h"
#include "core/natives/ninja_native.h"
#include "core/sh4_ops.h"
#include "core/natives/native_common.h"

#ifdef NO_NATIVE_MATRIX
int matrix_native_lookup(u32 pc, RecompFront *fe) { (void)pc; (void)fe; return 0; }
#else

#ifdef NATIVE_TEST_EXITS
/* Test build: also take the interpreter path at pseudo-random calls. */
static u32 g_mx_rng = 7;
#define TEST_EXIT() native_test_rng(&g_mx_rng, 3)
#else
#define TEST_EXIT() 0
#endif

/* The block may run: PR = SZ = 0, not a test exit. */
#define MX_MODE_OK(c) (LIKELY(!((c)->fpscr & (FPSCR_PR | FPSCR_SZ))) && !TEST_EXIT())

/* rts after n instructions: leave at pr and chain to the next block. */
#define MX_RET(c, n) do { \
    (c)->pc = (c)->pr; \
    (c)->slice_left -= (n); \
    NATIVE_INSNS(c, n); \
    RECOMP_RET(c); \
} while (0)

static inline u32 rd32(u32 a) { u32 v; memcpy(&v, MEM_RAM_PTR(a), 4); return v; }
static inline void wr32(u32 a, u32 v) { memcpy(MEM_RAM_PTR(a), &v, 4); }

/* [a, a+len) lies in main RAM, inside one 16 MB copy. */
static inline int rd_ok(u32 a, u32 len) {
    return MEM_RAM(a) && (a & (RAM_SIZE - 1)) <= RAM_SIZE - len;
}

/* No watched code line in [a, a+len) of main RAM: a store there only
 * changes the bytes (MEM_RAM_WATCH would not call mem_code_write). */
static inline int unwatched(u32 a, u32 len) { return ram_unwatched(a & (RAM_SIZE - 1), len); }

static inline int wr_ok(u32 a, u32 len) { return rd_ok(a, len) && unwatched(a, len); }

/* memcpy of 64 bytes between 4-byte aligned host addresses (ldm/stm). Main
 * RAM pointers are aligned when the guest address is (g_ram_arr is), so the
 * callers check (a & 3) == 0 first. */
static inline void cp64(void *d, const void *s) {
    memcpy(__builtin_assume_aligned(d, 4), __builtin_assume_aligned(s, 4), 64);
}

/* op_ftrv on v: out = XMTRX * v. */
static inline void ftrv(const u32 *restrict xf, const f32 v[4], u32 *restrict out) {
    for (int i = 0; i < 4; i++) {
        f32 r = u2f(xf[i]) * v[0] + u2f(xf[4 + i]) * v[1] + u2f(xf[8 + i]) * v[2] + u2f(xf[12 + i]) * v[3];
        out[i] = f2u(FCANON(r));
    }
}

/* op_fipr: a . b, with a's elements first in each product */
static inline u32 fipr(const f32 a[4], const f32 b[4]) {
    f32 r = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
    return f2u(FCANON(r));
}

static inline u32 fmul(u32 n, u32 m) { return f2u(FCANON(u2f(n) * u2f(m))); }

/* op_fsca: the shared table (sh4_ops.h) */
static inline void mx_fsca(u32 fpul, u32 *s, u32 *co) {
    *s = fsca(fpul);
    *co = fsca(fpul + 0x4000u);
}

#define F0 0u               /* fldi0 */
#define F1 0x3F800000u      /* fldi1 */
#define FNEG(x) ((x) ^ 0x80000000u)

/* ---- matrix stack ----------------------------------------------------------
 * [0x8C88F5D8] = maximum depth, [0x8C88F5DC] = depth, [0x8C88F538] = stack
 * pointer, the slot that holds the current matrix (64 bytes, XMTRX order). */
#define MX_MAX   0x8C88F5D8u
#define MX_DEPTH 0x8C88F5DCu
#define MX_SP    0x8C88F538u

/* 0x8C639BB0 push (r4 = matrix to load, or 0 to keep the current one):
 *   full (depth >= max): r0 = 0                                 8 insns
 *   else depth++, XMTRX -> [sp] (after two movca.l r0 that it
 *   overwrites), sp += 64, then r4 = 0: XMTRX -> [sp]           44 insns
 *                               r4 != 0: XMTRX <- [r4]          40 insns */
static void mx_push(Sh4 *restrict c) {
    u32 *const r = c->r;
    const s32 left = c->slice_left;
    if (!MX_MODE_OK(c)) goto step;
    {
        const u32 max = rd32(MX_MAX), depth = rd32(MX_DEPTH);
        if ((s32)depth >= (s32)max) {
            if (NOFIT(left < 8)) goto step;
            r[1] = MX_MAX; r[6] = MX_DEPTH; r[3] = max; r[2] = depth;
            SET_T(c, 1);
            r[0] = 0;
            MX_RET(c, 8);
        }
        const u32 sp = rd32(MX_SP);     /* read after the depth store in the guest; another word */
        const u32 src = r[4];
        const s32 n = src ? 40 : 44;
        if (NOFIT(left < n) || ((sp | src) & 3) || !unwatched(MX_DEPTH, 4) || !unwatched(MX_SP, 4) || !wr_ok(sp, src ? 64 : 128) ||
            (src && !rd_ok(src, 64)))
            goto step;
        c->mem_stores++;
        wr32(MX_DEPTH, depth + 1);
        cp64(MEM_RAM_PTR(sp), c->xf);
        wr32(MX_SP, sp + 64);
        if (src) {
            cp64(c->xf, MEM_RAM_PTR(src));
            r[4] = src + 64;
        } else {
            cp64(MEM_RAM_PTR(sp + 64), c->xf);
        }
        r[0] = 1; r[1] = MX_SP; r[2] = depth + 1; r[3] = max; r[5] = sp + 64; r[6] = MX_DEPTH;
        SET_T(c, src == 0);
        MX_RET(c, n);
    }
step:
    sh4_step1(c);
}

/* 0x8C639AD8 pop (r4 = levels): depth - r4 == 0: r0 = 0 (8 insns); else
 * depth -= r4, sp -= 64 * r4, XMTRX <- [sp], r0 = 1 (26 insns). */
static void mx_pop(Sh4 *restrict c) {
    u32 *const r = c->r;
    const s32 left = c->slice_left;
    if (!MX_MODE_OK(c)) goto step;
    {
        const u32 d = rd32(MX_DEPTH) - r[4];
        if (d < 1) {
            if (NOFIT(left < 8)) goto step;
            r[5] = MX_DEPTH; r[2] = 1; r[3] = d;
            SET_T(c, 0);
            r[0] = 0;
            MX_RET(c, 8);
        }
        const u32 off = r[4] << 6;
        const u32 sp = rd32(MX_SP) - off;
        if (NOFIT(left < 26) || (sp & 3) || !unwatched(MX_DEPTH, 4) || !unwatched(MX_SP, 4) || !rd_ok(sp, 64)) goto step;
        c->mem_stores++;
        wr32(MX_DEPTH, d);
        wr32(MX_SP, sp);
        cp64(c->xf, MEM_RAM_PTR(sp));
        r[0] = 1; r[1] = sp + 64; r[2] = 1; r[3] = d; r[4] = off; r[5] = MX_SP;
        SET_T(c, 1);
        MX_RET(c, 26);
    }
step:
    sh4_step1(c);
}

/* 0x8C638ED4 store XMTRX to [r4] (frchg ; 16 x fmov.s frN,@-r4 ; frchg): 22. */
static void mx_get(Sh4 *restrict c) {
    const u32 dst = c->r[4];
    if (!MX_MODE_OK(c) || NOFIT(c->slice_left < 22) || (dst & 3) || !wr_ok(dst, 64)) { sh4_step1(c); return; }
    c->mem_stores++;
    cp64(MEM_RAM_PTR(dst), c->xf);
    MX_RET(c, 22);
}

/* 0x8C63A6B0 load (r5 = source): r4 = 0: XMTRX <- [r5] (frchg ; 16 loads ;
 * frchg), 21 insns. r4 != 0: copy 16 words [r5] -> [r4], 8 loads then 8
 * stores twice, 37 insns; fr0-fr7 keep the second half. */
static void mx_load(Sh4 *restrict c) {
    u32 *const r = c->r;
    const u32 dst = r[4], src = r[5];
    const s32 n = dst ? 37 : 21;
    if (!MX_MODE_OK(c) || NOFIT(c->slice_left < n) || ((src | dst) & 3) || !rd_ok(src, 64) || (dst && !wr_ok(dst, 64))) { sh4_step1(c); return; }
    if (!dst) {
        cp64(c->xf, MEM_RAM_PTR(src));
        SET_T(c, 1);
    } else {
        u32 t[8];
        c->mem_stores++;
        memcpy(t, MEM_RAM_PTR(src), 32);
        memcpy(MEM_RAM_PTR(dst), t, 32);
        memcpy(&c->fr[0], MEM_RAM_PTR(src + 32), 32);   /* loaded after the first stores */
        memcpy(MEM_RAM_PTR(dst + 32), &c->fr[0], 32);
        r[4] = dst + 32;
        SET_T(c, 0);
    }
    r[5] = src + 64;
    MX_RET(c, n);
}

/* ---- point and vector transforms ------------------------------------------ */

/* 0x8C638E0C point: [r6] = M * ([r5], 1), M = XMTRX (r4 = 0, ftrv, 12 insns)
 * or the matrix at r4 (rows m0/m4/m8/m12 ... by fipr, 38 insns). */
static void mx_calc_point(Sh4 *restrict c) {
    u32 *const r = c->r, *const fr = c->fr;
    const u32 m = r[4], src = r[5], dst = r[6];
    const s32 n = m ? 38 : 12;
    if (!MX_MODE_OK(c) || NOFIT(c->slice_left < n) || !rd_ok(src, 12) || !wr_ok(dst, 12) || (m && !rd_ok(m, 60))) {
        sh4_step1(c);
        return;
    }
    c->mem_stores++;
    const u32 x = rd32(src), y = rd32(src + 4), z = rd32(src + 8);
    const f32 v[4] = {u2f(x), u2f(y), u2f(z), u2f(F1)};
    r[5] = src + 12;
    if (!m) {
        u32 o[4];
        ftrv(c->xf, v, o);
        wr32(dst + 8, o[2]); wr32(dst + 4, o[1]); wr32(dst, o[0]);
        fr[0] = o[0]; fr[1] = o[1]; fr[2] = o[2]; fr[3] = o[3];
        SET_T(c, 1);
    } else {
        f32 a[4] = {u2f(rd32(m)), u2f(rd32(m + 16)), u2f(rd32(m + 32)), u2f(rd32(m + 48))};
        const u32 px = fipr(a, v);
        const f32 b[4] = {u2f(rd32(m + 4)), u2f(rd32(m + 20)), u2f(rd32(m + 36)), u2f(rd32(m + 52))};
        wr32(dst, px);
        const u32 py = fipr(b, v);
        a[0] = u2f(rd32(m + 8)); a[1] = u2f(rd32(m + 24)); a[2] = u2f(rd32(m + 40)); a[3] = u2f(rd32(m + 56));
        wr32(dst + 4, py);
        const u32 pz = fipr(a, v);
        wr32(dst + 8, pz);
        fr[0] = x; fr[1] = y; fr[2] = z; fr[3] = F1;
        fr[4] = f2u(a[0]); fr[5] = f2u(a[1]); fr[6] = f2u(a[2]); fr[7] = pz;
        fr[8] = f2u(b[0]); fr[9] = f2u(b[1]); fr[10] = f2u(b[2]); fr[11] = py;
        r[0] = 56;
        r[6] = dst + 8;
        SET_T(c, 0);
    }
    MX_RET(c, n);
}

/* 0x8C638E68 vector: [r6] = M * ([r5], 0), normalized (fipr ; fsrra ; 3 fmul)
 * when [0x8C88FFB0] != 0. M = XMTRX (r4 = 0: 18 / 23 insns) or the matrix
 * at r4 (43 / 48 insns). */
static void mx_calc_vec(Sh4 *restrict c) {
    u32 *const r = c->r, *const fr = c->fr;
    const u32 m = r[4], src = r[5], dst = r[6];
    const u32 flag = rd32(0x8C88FFB0u);
    const s32 n = (m ? 43 : 18) + (flag ? 5 : 0);
    if (!MX_MODE_OK(c) || NOFIT(c->slice_left < n) || !rd_ok(src, 12) || !wr_ok(dst, 12) || (m && !rd_ok(m, 44))) {
        sh4_step1(c);
        return;
    }
    c->mem_stores++;
    const f32 v[4] = {u2f(rd32(src)), u2f(rd32(src + 4)), u2f(rd32(src + 8)), u2f(F0)};
    r[5] = src + 12;
    u32 o0, o1, o2;
    if (!m) {
        u32 o[4];
        ftrv(c->xf, v, o);
        o0 = o[0]; o1 = o[1]; o2 = o[2];
    } else {
        f32 a[4] = {u2f(rd32(m)), u2f(rd32(m + 16)), u2f(rd32(m + 32)), u2f(F0)};
        o0 = fipr(a, v);
        const f32 b[4] = {u2f(rd32(m + 4)), u2f(rd32(m + 20)), u2f(rd32(m + 36)), u2f(F0)};
        o1 = fipr(b, v);
        a[0] = u2f(rd32(m + 8)); a[1] = u2f(rd32(m + 24)); a[2] = u2f(rd32(m + 40));
        o2 = fipr(a, v);
        fr[4] = f2u(a[0]); fr[5] = f2u(a[1]); fr[6] = f2u(a[2]); fr[7] = o2;
        fr[8] = f2u(b[0]); fr[9] = f2u(b[1]); fr[10] = o0; fr[11] = o1;
        r[0] = 40;
    }
    u32 f3 = F0;
    if (flag) {
        const f32 w[4] = {u2f(o0), u2f(o1), u2f(o2), u2f(F0)};
        const u32 len2 = fipr(w, w);
        f3 = f2u(FCANON(1.0f / sqrtf(u2f(len2))));
        o2 = fmul(o2, f3);
        o1 = fmul(o1, f3);
        o0 = fmul(o0, f3);
    }
    wr32(dst + 8, o2); wr32(dst + 4, o1); wr32(dst, o0);
    fr[0] = o0; fr[1] = o1; fr[2] = o2; fr[3] = f3;
    r[3] = flag;
    r[6] = dst;
    SET_T(c, flag == 0);
    MX_RET(c, n);
}

/* ---- translate, scale ------------------------------------------------------ */

/* 0x8C63A7B8 translate by (fr4, fr5, fr6): r4 = 0: fv4 = XMTRX * (t, 1),
 * XMTRX column 3 = fv4 (9 insns); else row-wise fipr into m12..m15 of the
 * matrix at r4 (43 insns). */
static void mx_translate(Sh4 *restrict c) {
    u32 *const r = c->r, *const fr = c->fr;
    const u32 m = r[4];
    const s32 n = m ? 43 : 9;
    if (!MX_MODE_OK(c) || NOFIT(c->slice_left < n) || (m && !wr_ok(m, 64))) { sh4_step1(c); return; }
    fr[7] = F1;
    const f32 t[4] = {u2f(fr[4]), u2f(fr[5]), u2f(fr[6]), u2f(F1)};
    if (!m) {
        u32 o[4];
        ftrv(c->xf, t, o);
        memcpy(&fr[4], o, 16);
        memcpy(&c->xf[12], o, 16);
        SET_T(c, 1);
    } else {
        c->mem_stores++;
        u32 w = 0;
        for (u32 i = 0; i < 4; i++) {   /* row i: m[i], m[4+i], m[8+i], m[12+i] -> m[12+i] */
            const f32 a[4] = {u2f(rd32(m + 4 * i)), u2f(rd32(m + 16 + 4 * i)), u2f(rd32(m + 32 + 4 * i)),
                              u2f(rd32(m + 48 + 4 * i))};
            w = fipr(a, t);
            wr32(m + 48 + 4 * i, w);
            if (i == 3) { fr[0] = f2u(a[0]); fr[1] = f2u(a[1]); fr[2] = f2u(a[2]); }
        }
        fr[3] = w;
        r[0] = 60;
        SET_T(c, 0);
    }
    MX_RET(c, n);
}

/* 0x8C63A744 translate by the vector at r5, r4 = 0 only (12 insns). */
static void mx_translate_v(Sh4 *restrict c) {
    u32 *const r = c->r, *const fr = c->fr;
    const u32 p = r[5];
    if (!MX_MODE_OK(c) || r[4] != 0 || NOFIT(c->slice_left < 12) || !rd_ok(p, 12)) { sh4_step1(c); return; }
    const f32 t[4] = {u2f(rd32(p)), u2f(rd32(p + 4)), u2f(rd32(p + 8)), u2f(F1)};
    u32 o[4];
    ftrv(c->xf, t, o);
    memcpy(&fr[4], o, 16);
    memcpy(&c->xf[12], o, 16);
    r[5] = p + 12;
    SET_T(c, 1);
    MX_RET(c, 12);
}

/* 0x8C63A5DC scale XMTRX columns 0-2 by fr4, fr5, fr6 (r4 = 0 only, 35
 * insns). fr0-fr3 end as column 2, fr8-fr11 as column 1. */
static void mx_scale(Sh4 *restrict c) {
    u32 *const fr = c->fr, *const xf = c->xf;
    if (!MX_MODE_OK(c) || c->r[4] != 0 || NOFIT(c->slice_left < 35)) { sh4_step1(c); return; }
    const u32 sx = fr[4], sy = fr[5], sz = fr[6];
    for (int i = 0; i < 4; i++) {
        xf[i] = fmul(xf[i], sx);
        fr[8 + i] = xf[4 + i] = fmul(xf[4 + i], sy);
    }
    for (int i = 0; i < 4; i++) fr[i] = xf[8 + i] = fmul(xf[8 + i], sz);
    SET_T(c, 1);
    MX_RET(c, 35);
}

/* ---- rotations --------------------------------------------------------------
 * Each multiplies XMTRX by a rotation: fsca gives s, c; two columns become
 * XMTRX * (column of the rotation), both ftrv before either is written back;
 * fr0-fr7 keep the two results. */

/* about Z: fv0 = (c, s, 0, 0), fv4 = (-s, c, 0, 0) -> columns 0, 1 */
static inline void rot_z(Sh4 *restrict c, u32 fpul) {
    u32 s, co;
    mx_fsca(fpul, &s, &co);
    const f32 a[4] = {u2f(co), u2f(s), u2f(F0), u2f(F0)}, b[4] = {u2f(FNEG(s)), u2f(co), u2f(F0), u2f(F0)};
    ftrv(c->xf, a, &c->fr[0]);
    ftrv(c->xf, b, &c->fr[4]);
    memcpy(&c->xf[0], &c->fr[0], 32);
}

/* about Y: fv0 = (c, 0, -s, 0), fv4 = (s, 0, c, 0) -> columns 0, 2 */
static inline void rot_y(Sh4 *restrict c, u32 fpul) {
    u32 s, co;
    mx_fsca(fpul, &s, &co);
    const f32 a[4] = {u2f(co), u2f(F0), u2f(FNEG(s)), u2f(F0)}, b[4] = {u2f(s), u2f(F0), u2f(co), u2f(F0)};
    ftrv(c->xf, a, &c->fr[0]);
    ftrv(c->xf, b, &c->fr[4]);
    memcpy(&c->xf[0], &c->fr[0], 16);
    memcpy(&c->xf[8], &c->fr[4], 16);
}

/* about X: fv0 = (0, c, s, 0), fv4 = (0, -s, c, 0) -> columns 1, 2 */
static inline void rot_x(Sh4 *restrict c, u32 fpul) {
    u32 s, co;
    mx_fsca(fpul, &s, &co);
    const f32 a[4] = {u2f(F0), u2f(co), u2f(s), u2f(F0)}, b[4] = {u2f(F0), u2f(FNEG(s)), u2f(co), u2f(F0)};
    ftrv(c->xf, a, &c->fr[0]);
    ftrv(c->xf, b, &c->fr[4]);
    memcpy(&c->xf[4], &c->fr[0], 32);
}

/* 0x8C639C34 rotate Z, X, Y order of application: r7 about Z, r6 about Y, r5
 * about X, each skipped when 0 (bt/s with lds rN,fpul in the slot). r4 = 0
 * only. 2 + (22 | 3) + (21 | 3) + (20 | 3) + 2 insns. */
static void mx_rot_zxy(Sh4 *restrict c) {
    u32 *const r = c->r;
    if (!MX_MODE_OK(c) || r[4] != 0) { sh4_step1(c); return; }
    const s32 n = 4 + (r[7] ? 22 : 3) + (r[6] ? 21 : 3) + (r[5] ? 20 : 3);
    if (NOFIT(c->slice_left < n)) { sh4_step1(c); return; }
    if (r[7]) rot_z(c, r[7]);
    if (r[6]) rot_y(c, r[6]);
    if (r[5]) rot_x(c, r[5]);
    c->fpul = r[5];
    SET_T(c, r[5] == 0);
    MX_RET(c, n);
}

/* 0x8C639E08 / 0x8C639E9C / 0x8C63A10C rotate about X / Y / Z by r5, r4 = 0
 * only: 21 / 22 / 23 insns. */
static void mx_rot_x(Sh4 *restrict c) {
    if (!MX_MODE_OK(c) || c->r[4] != 0 || NOFIT(c->slice_left < 21)) { sh4_step1(c); return; }
    c->fpul = c->r[5];
    rot_x(c, c->fpul);
    SET_T(c, 1);
    MX_RET(c, 21);
}

static void mx_rot_y(Sh4 *restrict c) {
    if (!MX_MODE_OK(c) || c->r[4] != 0 || NOFIT(c->slice_left < 22)) { sh4_step1(c); return; }
    c->fpul = c->r[5];
    rot_y(c, c->fpul);
    SET_T(c, 1);
    MX_RET(c, 22);
}

static void mx_rot_z(Sh4 *restrict c) {
    if (!MX_MODE_OK(c) || c->r[4] != 0 || NOFIT(c->slice_left < 23)) { sh4_step1(c); return; }
    c->fpul = c->r[5];
    rot_z(c, c->fpul);
    SET_T(c, 1);
    MX_RET(c, 23);
}

/* ---- vector and scalar helpers ---------------------------------------------- */

/* 0x8C63A88C normalize the vector at r4 in place, fr0 = its length (16). */
static void mx_normalize(Sh4 *restrict c) {
    u32 *const fr = c->fr;
    const u32 p = c->r[4];
    if (!MX_MODE_OK(c) || NOFIT(c->slice_left < 16) || !wr_ok(p, 12)) { sh4_step1(c); return; }
    c->mem_stores++;
    const u32 x = rd32(p), y = rd32(p + 4), z = rd32(p + 8);
    const f32 v[4] = {u2f(x), u2f(y), u2f(z), u2f(F0)};
    const u32 len2 = fipr(v, v);
    const u32 rs = f2u(FCANON(1.0f / sqrtf(u2f(len2))));
    fr[2] = fmul(z, rs);
    fr[1] = fmul(y, rs);
    fr[4] = fmul(x, rs);
    wr32(p + 8, fr[2]); wr32(p + 4, fr[1]); wr32(p, fr[4]);
    fr[3] = rs;
    fr[0] = fmul(len2, rs);
    MX_RET(c, 16);
}

/* 0x8C63A69C length of the vector at r4 (fipr ; fsqrt), 8 insns. */
static void mx_length(Sh4 *restrict c) {
    u32 *const fr = c->fr;
    const u32 p = c->r[4];
    if (!MX_MODE_OK(c) || NOFIT(c->slice_left < 8) || !rd_ok(p, 12)) { sh4_step1(c); return; }
    fr[4] = rd32(p); fr[5] = rd32(p + 4); fr[6] = rd32(p + 8);
    const f32 v[4] = {u2f(fr[4]), u2f(fr[5]), u2f(fr[6]), u2f(F0)};
    fr[0] = fr[7] = f2u(FCANON(sqrtf(u2f(fipr(v, v)))));
    c->r[4] = p + 12;
    MX_RET(c, 8);
}

/* 0x8C63A904 signed square root of fr4: x < 0 ? -sqrt(|x|) : sqrt(x), 8 / 6. */
static void mx_ssqrt(Sh4 *restrict c) {
    u32 *const fr = c->fr;
    if (!MX_MODE_OK(c) || NOFIT(c->slice_left < 8)) { sh4_step1(c); return; }
    const int neg = u2f(F0) > u2f(fr[4]);           /* fldi0 fr0 ; fcmp/gt fr4,fr0 */
    SET_T(c, neg);
    if (neg) {
        fr[0] = FNEG(f2u(FCANON(sqrtf(u2f(fr[4] & 0x7FFFFFFFu)))));
        MX_RET(c, 8);
    }
    fr[0] = f2u(FCANON(sqrtf(u2f(fr[4]))));
    MX_RET(c, 6);
}

/* 0x8C63A8F8 fr0, fr1 = sin, cos of the angle r4 (extu.w ; lds ; fsca), 4. */
static void mx_sincos(Sh4 *restrict c) {
    if (!MX_MODE_OK(c) || NOFIT(c->slice_left < 4)) { sh4_step1(c); return; }
    c->r[4] &= 0xFFFFu;
    c->fpul = c->r[4];
    mx_fsca(c->fpul, &c->fr[0], &c->fr[1]);
    MX_RET(c, 4);
}

/* 0x8C63A8B0 fr0 = fr1 = cos of the angle r4, 5. */
static void mx_cos(Sh4 *restrict c) {
    if (!MX_MODE_OK(c) || NOFIT(c->slice_left < 5)) { sh4_step1(c); return; }
    c->r[4] &= 0xFFFFu;
    c->fpul = c->r[4];
    mx_fsca(c->fpul, &c->fr[0], &c->fr[1]);
    c->fr[0] = c->fr[1];
    MX_RET(c, 5);
}

/* ---- 4x4 inverse -----------------------------------------------------------
 * 0x8C638FF0 (njInvertMatrix-like, r4 = matrix or 0 for XMTRX) saves r14/pr,
 * calls the determinant at 0x8C64F32C, and from 0x8C638FFA computes the
 * adjugate / det. Both the determinant and that tail are native blocks for a
 * matrix in memory (r4 != 0, r14 != 0) and det != 0; the XMTRX variants and
 * the det == 0 fill fall back. Every arithmetic result goes through FCANON
 * like op_fmul/op_fadd/op_fsub/op_fdiv, fneg is a sign flip. Products and
 * sums are commutative bit for bit, so only the shape of each expression
 * (which pair is multiplied first, the order of the subtractions) has to
 * follow the guest code; it differs from element to element. */
static inline f32 MUL(f32 a, f32 b) { return FCANON(a * b); }
static inline f32 ADD(f32 a, f32 b) { return FCANON(a + b); }
static inline f32 SUB(f32 a, f32 b) { return FCANON(a - b); }
static inline f32 NEG(f32 a) { return u2f(f2u(a) ^ 0x80000000u); }

static inline void ld16(u32 a, f32 m[16]) { memcpy(m, MEM_RAM_PTR(a), 64); }

/* 0x8C64F32C determinant of the matrix at r4 into fr0 (90 insns); fr1-fr11
 * keep its partial results, r1 = r4 + 28, r4 += 16. */
static void mx_det(Sh4 *restrict c) {
    u32 *const r = c->r, *const fr = c->fr;
    const u32 p = r[4];
    if (!MX_MODE_OK(c) || p == 0 || NOFIT(c->slice_left < 90) || !rd_ok(p, 64)) { sh4_step1(c); return; }
    f32 m[16];
    ld16(p, m);
    const f32 a = SUB(MUL(m[10], m[15]), MUL(m[11], m[14]));
    const f32 b = SUB(MUL(m[11], m[12]), MUL(m[8], m[15]));
    const f32 cc = SUB(MUL(m[14], m[8]), MUL(m[12], m[10]));
    const f32 d = SUB(MUL(m[13], m[11]), MUL(m[15], m[9]));
    const f32 e = SUB(MUL(m[9], m[14]), MUL(m[10], m[13]));
    const f32 f = SUB(MUL(m[8], m[13]), MUL(m[9], m[12]));
    const f32 g = SUB(MUL(m[15], m[9]), MUL(m[13], m[11]));
    const f32 h = SUB(MUL(m[12], m[10]), MUL(m[14], m[8]));
    const f32 f2 = MUL(ADD(ADD(MUL(m[4], a), MUL(b, m[6])), MUL(cc, m[7])), m[1]);
    const f32 f3 = MUL(ADD(ADD(MUL(m[5], h), MUL(m[4], e)), MUL(m[6], f)), m[3]);
    const f32 f10 = MUL(a, m[5]);
    const f32 f11 = MUL(b, m[6]);
    const f32 f5 = SUB(MUL(ADD(ADD(MUL(d, m[6]), f10), MUL(e, m[7])), m[0]), f2);
    const f32 f0 = ADD(SUB(MUL(ADD(MUL(m[7], f), ADD(MUL(g, m[4]), MUL(m[5], b))), m[2]), f3), f5);
    fr[0] = f2u(f0); fr[1] = f2u(m[7]); fr[2] = f2u(f2); fr[3] = f2u(f3); fr[4] = f2u(h); fr[5] = f2u(f5);
    fr[6] = f2u(m[0]); fr[7] = f2u(m[1]); fr[8] = f2u(m[2]); fr[9] = f2u(m[3]); fr[10] = f2u(f10); fr[11] = f2u(f11);
    r[1] = p + 28;
    r[4] = p + 16;
    SET_T(c, 0);
    MX_RET(c, 90);
}

/* One adjugate element: +-(t1 + t2 + t3 - t4 - t5 - t6) * (1 / det), with
 * P(x, y, z) = (x * y) * z. The sums come in three shapes. */
#define P(x, y, z) MUL(MUL(m[x], m[y]), m[z])
#define C6(t1, t2, t3, t4, t5, t6) SUB(SUB(SUB(ADD(ADD(t1, t2), t3), t4), t5), t6)
#define C6B(t1, t2, t3, t4, t5, t6) SUB(SUB(SUB(ADD(t1, ADD(t2, t3)), t4), t5), t6)
#define C6N(t1, t2, t3, t4, t5, t6) ADD(NEG(t6), SUB(SUB(ADD(ADD(t1, t2), t3), t4), t5))

/* 0x8C638FFA, back from the determinant (fr0): fr1 = 1/det -> fpul; pushes
 * fr12-fr14, then the 16 elements, 12 of them through stack slots below r15;
 * restores fr12-fr14, pops pr and r14, r0 = 1 (535 insns). */
static void mx_inv_tail(Sh4 *restrict c) {
    u32 *const r = c->r, *const fr = c->fr;
    const u32 p = r[14], sp = r[15];
    const u32 po = p & (RAM_SIZE - 1), so = sp & (RAM_SIZE - 1);
    /* the matrix must not overlap the stack words written or popped
     * ([sp-60, sp+8)), so loads, stores and pops are independent */
    if (!MX_MODE_OK(c) || p == 0 || u2f(fr[0]) == u2f(F0) || NOFIT(c->slice_left < 535) || !wr_ok(p, 64) ||
        !wr_ok(sp - 60, 60) || !rd_ok(sp, 8) || !(po + 64 <= so - 60 || po >= so + 8)) {
        sh4_step1(c);
        return;
    }
    c->mem_stores++;
    f32 m[16];
    ld16(p, m);
    const f32 id = FCANON(u2f(F1) / u2f(fr[0]));        /* fldi1 fr1 ; fdiv fr0,fr1 */
    f32 v[16];
    v[0] = MUL(C6(P(10, 15, 5), P(13, 11, 6), P(9, 14, 7), P(10, 13, 7), P(9, 15, 6), P(11, 14, 5)), id);
    v[1] = MUL(NEG(C6B(P(9, 14, 3), P(13, 11, 2), P(10, 15, 1), P(10, 13, 3), P(9, 15, 2), P(11, 14, 1))), id);
    v[2] = MUL(C6(P(1, 6, 15), P(7, 2, 13), P(5, 3, 14), P(3, 6, 13), P(2, 5, 15), P(1, 7, 14)), id);
    v[3] = MUL(NEG(C6(P(1, 6, 11), P(7, 2, 9), P(5, 3, 10), P(3, 6, 9), P(2, 5, 11), P(1, 7, 10))), id);
    v[4] = MUL(NEG(C6(P(10, 15, 4), P(11, 12, 6), P(14, 8, 7), P(10, 12, 7), P(8, 15, 6), P(11, 14, 4))), id);
    v[5] = MUL(C6N(P(10, 15, 0), P(11, 12, 2), P(14, 8, 3), P(10, 12, 3), P(8, 15, 2), P(11, 14, 0)), id);
    v[6] = MUL(NEG(C6(P(7, 2, 12), P(6, 0, 15), P(3, 4, 14), P(3, 6, 12), P(2, 4, 15), P(0, 7, 14))), id);
    v[7] = MUL(C6(P(7, 2, 8), P(6, 0, 11), P(3, 4, 10), P(3, 6, 8), P(2, 4, 11), P(0, 7, 10)), id);
    v[8] = MUL(C6(P(9, 15, 4), P(11, 12, 5), P(8, 13, 7), P(9, 12, 7), P(15, 8, 5), P(13, 11, 4)), id);
    v[9] = MUL(NEG(C6(P(9, 15, 0), P(11, 12, 1), P(8, 13, 3), P(9, 12, 3), P(15, 8, 1), P(13, 11, 0))), id);
    v[10] = MUL(C6(P(1, 7, 12), P(0, 5, 15), P(3, 4, 13), P(3, 5, 12), P(4, 1, 15), P(0, 7, 13)), id);
    v[11] = MUL(NEG(C6(P(1, 7, 8), P(0, 5, 11), P(3, 4, 9), P(3, 5, 8), P(4, 1, 11), P(0, 7, 9))), id);
    v[12] = MUL(NEG(C6(P(12, 10, 5), P(9, 14, 4), P(8, 13, 6), P(9, 12, 6), P(8, 14, 5), P(10, 13, 4))), id);
    v[13] = MUL(C6B(P(8, 13, 2), P(9, 14, 0), P(12, 10, 1), P(9, 12, 2), P(8, 14, 1), P(10, 13, 0)), id);
    v[14] = MUL(NEG(C6(P(1, 6, 12), P(0, 5, 14), P(4, 2, 13), P(2, 5, 12), P(4, 1, 14), P(0, 6, 13))), id);
    v[15] = MUL(C6(P(0, 5, 10), P(1, 6, 8), P(4, 2, 9), P(2, 5, 8), P(4, 1, 10), P(0, 6, 9)), id);
    u32 w[16];
    memcpy(w, v, 64);
    /* stack slots: fr12-fr14, then elements 0 1 4 5 8 9 12 13 2 3 6 7 */
    static const u8 k_slot[12] = {0, 1, 4, 5, 8, 9, 12, 13, 2, 3, 6, 7};
    wr32(sp - 4, fr[12]); wr32(sp - 8, fr[13]); wr32(sp - 12, fr[14]);
    for (int i = 0; i < 12; i++) wr32(sp - 16 - 4 * (u32)i, w[k_slot[i]]);
    memcpy(MEM_RAM_PTR(p), w, 64);
    fr[0] = w[6]; fr[1] = w[7]; fr[2] = w[2]; fr[3] = w[3]; fr[4] = w[12]; fr[5] = w[13];
    fr[6] = w[8]; fr[7] = w[9]; fr[8] = w[4]; fr[9] = w[5]; fr[10] = w[0]; fr[11] = w[1];
    c->fpul = f2u(id);
    /* r4 is not written by the guest tail on this path (it keeps the
     * determinant's p + 16), so it is left alone here too. */
    r[0] = 1; r[2] = p + 32; r[3] = p + 64; r[5] = p; r[6] = p + 48; r[7] = p;
    c->pr = rd32(sp);
    r[14] = rd32(sp + 4);
    r[15] = sp + 8;
    SET_T(c, 0);
    MX_RET(c, 535);
}
#undef P
#undef C6
#undef C6B
#undef C6N

/* ---- table -------------------------------------------------------------------
 * Each block depends on its whole function, literal pools and untranslated
 * paths included. */

typedef struct MxBlock {
    u32 pc;         /* entry PC */
    u32 lo;         /* first code byte the block depends on */
    u32 bytes;
    u32 hash;       /* FNV-1a of those bytes */
    RecompFn fn;
} MxBlock;

static const MxBlock k_mx[] = {
    {0x8C638E0Cu, 0x8C638E0Cu, 0x58u, 0x7F1DCED0u, mx_calc_point},
    {0x8C638E68u, 0x8C638E68u, 0x68u, 0x5452BCCCu, mx_calc_vec},
    {0x8C638ED4u, 0x8C638ED4u, 0x2Cu, 0x45B06872u, mx_get},
    {0x8C638FFAu, 0x8C638FF0u, 0x804u, 0xE3D8A680u, mx_inv_tail},
    {0x8C639AD8u, 0x8C639AD8u, 0x40u, 0x7ED0E4CFu, mx_pop},
    {0x8C639BB0u, 0x8C639BB0u, 0x80u, 0xCCB17DEBu, mx_push},
    {0x8C639C34u, 0x8C639C34u, 0x1CCu, 0x9D7A0574u, mx_rot_zxy},
    {0x8C639E08u, 0x8C639E08u, 0x90u, 0x19ED6DE3u, mx_rot_x},
    {0x8C639E9Cu, 0x8C639E9Cu, 0x96u, 0xAC0E357Eu, mx_rot_y},
    {0x8C63A10Cu, 0x8C63A10Cu, 0x96u, 0x3B844C25u, mx_rot_z},
    {0x8C63A5DCu, 0x8C63A5DCu, 0xA6u, 0x8E24F19Au, mx_scale},
    {0x8C63A69Cu, 0x8C63A69Cu, 0x10u, 0x5A8895DCu, mx_length},
    {0x8C63A6B0u, 0x8C63A6B0u, 0x70u, 0x09E6D012u, mx_load},
    {0x8C63A744u, 0x8C63A744u, 0x70u, 0x0E383748u, mx_translate_v},
    {0x8C63A7B8u, 0x8C63A7B8u, 0x62u, 0x0E666C60u, mx_translate},
    {0x8C63A88Cu, 0x8C63A88Cu, 0x20u, 0x73E97A99u, mx_normalize},
    {0x8C63A8B0u, 0x8C63A8B0u, 0x0Au, 0x7DA2C958u, mx_cos},
    {0x8C63A8F8u, 0x8C63A8F8u, 0x08u, 0x9D2CC904u, mx_sincos},
    {0x8C63A904u, 0x8C63A904u, 0x14u, 0x1857B830u, mx_ssqrt},
    {0x8C64F32Cu, 0x8C64F32Cu, 0x158u, 0xB5E652E6u, mx_det},
};
#define MX_N (sizeof(k_mx) / sizeof(k_mx[0]))
#define MX_LO 0x8C638E00u   /* every entry PC lies in [MX_LO, MX_LO + MX_SPAN) */
#define MX_SPAN 0x16600u

static u32 g_mx_epoch[MX_N];
static u8 g_mx_ok[MX_N];

/* Bit (pc >> 1) & 1023 is set when some k_mx[].pc has those bits: a clear
 * bit means no entry has pc, so the scan below would find nothing. Built on
 * the first call (k_mx is const). */
static u32 g_mx_bits[32];
static int g_mx_bits_ready;

#ifdef SA_HWTEST
/* the fine where kind of an entry (where.h): one per native */
static u32 mx_wh_kind(RecompFn f) {
    return f == mx_push ? WH_F_MX_PUSH : f == mx_pop ? WH_F_MX_POP : f == mx_get ? WH_F_MX_GET : f == mx_load ? WH_F_MX_LOAD
         : f == mx_calc_point ? WH_F_MX_CALC_POINT : f == mx_calc_vec ? WH_F_MX_CALC_VEC
         : f == mx_translate ? WH_F_MX_TRANSLATE : f == mx_translate_v ? WH_F_MX_TRANSLATE_V : f == mx_scale ? WH_F_MX_SCALE
         : f == mx_rot_zxy ? WH_F_MX_ROT_ZXY : f == mx_rot_x ? WH_F_MX_ROT_X : f == mx_rot_y ? WH_F_MX_ROT_Y
         : f == mx_rot_z ? WH_F_MX_ROT_Z : f == mx_normalize ? WH_F_MX_NORMALIZE : f == mx_length ? WH_F_MX_LENGTH
         : f == mx_ssqrt ? WH_F_MX_SSQRT : f == mx_sincos ? WH_F_MX_SINCOS : f == mx_cos ? WH_F_MX_COS
         : f == mx_det ? WH_F_MX_DET : WH_F_MX_INV;
}
#endif

int matrix_native_lookup(u32 pc, RecompFront *fe) {
    if (pc - MX_LO >= MX_SPAN || !g_native_enabled) return 0;
    if (UNLIKELY(!g_mx_bits_ready)) {
        for (unsigned i = 0; i < MX_N; i++) g_mx_bits[(k_mx[i].pc >> 6) & 31u] |= 1u << ((k_mx[i].pc >> 1) & 31u);
        g_mx_bits_ready = 1;
    }
    if (!((g_mx_bits[(pc >> 6) & 31u] >> ((pc >> 1) & 31u)) & 1u)) return 0;
    for (unsigned i = 0; i < MX_N; i++) {
        const MxBlock *b = &k_mx[i];
        if (b->pc != pc) continue;
        if (!recomp_code_ok(b->lo, b->bytes, b->hash, &g_mx_epoch[i], &g_mx_ok[i])) return 0;
        fe->n = 1;  /* the block checks the slice itself */
        fe->fn = b->fn;
#ifdef SA_HWTEST
        WH_FILL_FINE(fe, mx_wh_kind(b->fn));
#endif
        return 1;
    }
    return 0;
}

#endif /* NO_NATIVE_MATRIX */

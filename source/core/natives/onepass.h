#pragma once
/* Routines of the game answered in one go (game_native2.h g_onepass; docs/design/natives.md, "One pass"): the same words
 * written, the same registers, instruction count and store count as the game's own code, worked out without walking it
 * instruction by instruction. A call the conditions below do not cover is left untouched and runs the game's code.
 *
 *   vn_call   0x8C0563AC, the vertex normals of a morphed mesh (game_native2.c g2_normals)
 *   kx_copy   0x8C605CEC and 0x8C605D4A, Kamui's context loaded before a model draw and stored back after it (g2_kctx)
 *
 * The functions are here, apart from game_native2.c, for the forged test (tests/onepass_check.c), which includes this file
 * alone. OP_PLANT(k) is that test's planted fault k; elsewhere it is 0 and the code is as written. After any change here run
 * tests/run.sh onepass and the gate native-selftest: the gates that play the game do not see a wrong leftover (a register, a
 * stack word). */
#include "core/natives/game_native2.h"
#include "core/natives/native_common.h"

/* a census build (-DSA_CENSUS) counts the loads and stores of the game's own code: never answered in one go there */
#ifdef SA_CENSUS
#define ONEPASS_ON(bit) 0
#else
#define ONEPASS_ON(bit) (g_onepass & (bit))
#endif

#ifndef OP_PLANT
#define OP_PLANT(k) 0
#endif

/* aligned guest words in main RAM, by host pointer (the caller has checked the address) */
static inline u32 op_r32(const u8 *p) { u32 v; memcpy(&v, __builtin_assume_aligned(p, 4), 4); return v; }
static inline f32 op_rf(const u8 *p) { f32 v; memcpy(&v, __builtin_assume_aligned(p, 4), 4); return v; }
static inline u32 op_r16(const u8 *p) { u16 v; memcpy(&v, __builtin_assume_aligned(p, 2), 2); return v; }
static inline void op_w32(u8 *p, u32 v) { memcpy(__builtin_assume_aligned(p, 4), &v, 4); }
static inline void op_w16(u8 *p, u16 v) { memcpy(__builtin_assume_aligned(p, 2), &v, 2); }
static inline void op_wf(u8 *p, f32 v) { memcpy(__builtin_assume_aligned(p, 4), &v, 4); }

#define OP_OFF(a) ((a) & (RAM_SIZE - 1u))
/* [a, a + n) (n >= 1) lies in main RAM, in one mirror */
static inline int op_in(u32 a, u32 n) { return MEM_RAM(a) && n <= RAM_SIZE - OP_OFF(a); }
/* the main-RAM ranges [a, a + n) and [b, b + m) (offsets) share no byte */
static inline int op_apart(u32 a, u32 n, u32 b, u32 m) { return b - a >= n && a - b >= m; }

/* ==== 0x8C0563AC: the vertex normals of a morphed mesh ========================================================
 *
 * r4 -> a model: +4 N, the normals to write (12 bytes a vertex); +8 V, the vertices; +12 the mesh sets; +20 (u16) their
 * number. A mesh set (24 bytes): +0 (u16) the type in the top two bits; +2 (u16) its meshes; +4 the index list; +12 the
 * normals of its faces (12 bytes each, made just before by the caller). A strip in the index list: a halfword whose low 14
 * bits are the length, then that many vertex numbers; face i has the vertices i, i + 1, i + 2.
 *
 * The game's code, for every vertex: N[v] = 0, a count = 0; then every face of every strip of every set is looked
 * through, and if v is one of its three vertices the face's normal is added to N[v] and 1.0 to the count (once, also when
 * v is there twice); at the end N[v] is divided by the count, x, y, z (0 / 0 for a vertex no face has). So V times all the
 * faces. The face normals of EVERY strip are read from the start of its set's list (the game's own slip: a second strip
 * gets the first strip's normals), which is kept.
 *
 * vn_call goes over the faces once and adds each normal to its (up to) three vertices' own sums. A vertex's additions come
 * in the order of the faces, as in the game's code, from the same +0.0, each rounded by itself: the same bits. Then the divisions,
 * and everything else the routine leaves: the seven registers it saves below r15 and its eight local words, the scratch
 * registers, fr2-fr6, T = 1, and the instruction and store counts, which follow from the numbers of sets, strips, faces
 * and hits:
 *
 *   instructions  29 + 2(V - 1) + V(40 + 38 sets + 25 strips + 17 faces) + 13 a + 16 b + 19 c
 *   stores        9 + V(7 + 4 sets + 4 strips) + 3(a + b + c)
 *
 * (a, b, c: the faces whose first vertex number is below V, whose second is and is not the first, whose third is and is
 * neither of them). Its backward branches all come before its last stores, so what the idle detector holds is stale either
 * way: the next backward branch resets it.
 *
 * Declined (0, nothing written): FPSCR.PR or SZ (the caller's test); a set that is not strips; no set, no mesh in a set, a strip shorter
 * than 3 (the game's loop runs on past such a strip); V outside 1 .. VN_MAX, more than VN_SETS sets or VN_FACES faces;
 * anything misaligned or outside main RAM; N or the stack frame on a watched code line, or sharing a byte with each
 * other or with anything the routine reads; a call longer than what is left of the slice. */
#define VN_MAX 1024u        /* vertices (16 KiB of sums) */
#define VN_SETS 0x3FFu
#define VN_FACES 0x3FFFu    /* with VN_MAX: the instruction count stays below 2^31 */
#define VN_FRAME 60u        /* the stack it uses: 7 saved registers, 8 local words */

typedef struct { f32 x, y, z, n; } VnSum;
static VnSum g_vn_sum[VN_MAX];

FORCEINLINE void vn_add(VnSum *s, f32 x, f32 y, f32 z) {
    s->x = FCANON(s->x + x);
    s->y = FCANON(s->y + y);
    s->z = FCANON(s->z + z);
    s->n += 1.0f;
}

/* The whole call. Returns its instruction count (the caller charges it and goes to pr), or 0: declined. */
static s32 vn_call(Sh4 *restrict c, const s32 left) {
    u32 *const r = c->r, *const fr = c->fr;
    const u32 S = r[15], M = r[4];
    if (((S | M) & 3u) || !op_in(M, 24u) || !op_in(S - VN_FRAME, VN_FRAME)) return 0;
    const u8 *const ram = g_ram_arr, *const end = ram + RAM_SIZE, *const m = ram + OP_OFF(M);
    const u32 N = op_r32(m + 4), V = op_r32(m + 8), sets = op_r32(m + 12), ns = op_r16(m + 20);
    if (V - 1u >= VN_MAX || ns - 1u >= VN_SETS || ((N | sets) & 3u) || !op_in(N, 12u * V) || !op_in(sets, 24u * ns)) return 0;
    const u32 no = OP_OFF(N), nn = 12u * V, fo = OP_OFF(S - VN_FRAME);
/* nothing the routine reads may lie in what it writes */
#define VN_APART(o, n) (OP_PLANT(7) || (op_apart(no, nn, (o), (n)) && op_apart(fo, VN_FRAME, (o), (n))))
    if (!ram_unwatched(fo, VN_FRAME) || !ram_unwatched(no, nn) || !op_apart(no, nn, fo, VN_FRAME) ||
        !VN_APART(OP_OFF(M), 24u) || !VN_APART(OP_OFF(sets), 24u * ns)) return 0;

    memset(g_vn_sum, 0, V * sizeof g_vn_sum[0]);
    u32 faces = 0, strips = 0, ma = 0, mb = 0, md = 0;      /* m*: the faces whose vertex a, b, d takes nothing */
    u32 nm = 0, fn = 0, len = 0;                            /* the last set's strips and face normals, the last strip's length */
    const u8 *ix = NULL;                                    /* the last set's index list */
    const u8 *e = ram + OP_OFF(sets);
    for (u32 s = ns; s; s--, e += 24) {
        const u32 ia = op_r32(e + 4);
        nm = op_r16(e + 2);
        fn = op_r32(e + 12);
        if (op_r16(e) >> 14 != 3u || nm - 1u >= VN_FACES || (ia & 1u) || (fn & 3u) || !MEM_RAM(ia) || !MEM_RAM(fn)) return 0;
        ix = ram + OP_OFF(ia);
        const u8 *const f0 = ram + OP_OFF(fn), *p = ix, *f = f0;
        u32 most = 0;
        for (u32 k = nm; k; k--) {
            if ((u32)(end - p) < 8u) return 0;              /* the length and three vertex numbers */
            len = op_r16(p) & 0x3FFFu;
            p += 2;
            if (len < 3u || (u32)(end - p) < 2u * len) return 0;
            const u32 nf = len - 2u;
            if ((u32)(end - f0) < 12u * nf) return 0;
            if (nf > most) most = nf;
            faces += nf;
            if (faces > VN_FACES) return 0;
            const u8 *const pe = p + 2u * len;
            u32 a = op_r16(p), b = op_r16(p + 2);
            p += 4;
            if (!OP_PLANT(3)) f = f0;                       /* every strip starts at its set's first normal */
            do {
                u32 d = op_r16(p);
                if (OP_PLANT(1)) {                          /* (the test: the strip's faces from its last one back) */
                    const u32 j = (u32)(pe - p) / 2u - 1u;
                    const u8 *const q = pe - 2u * len + 2u * j;
                    a = op_r16(q); b = op_r16(q + 2); d = op_r16(q + 4); f = f0 + 12u * j;
                }
                const f32 x = op_rf(f), y = op_rf(f + 4), z = op_rf(f + 8);
                p += 2;
                f += 12;
                if (LIKELY(a < V)) vn_add(&g_vn_sum[a], x, y, z);
                else ma++;
                if (LIKELY(b < V && b != a)) vn_add(&g_vn_sum[b], x, y, z);
                else {
                    if (OP_PLANT(2) && b == a && b < V) vn_add(&g_vn_sum[b], x, y, z);
                    mb++;
                }
                if (LIKELY(d < V && d != a && d != b)) vn_add(&g_vn_sum[d], x, y, z);
                else md++;
                a = b;
                b = d;
            } while (p != pe);
        }
        strips += nm;
        if (!VN_APART(OP_OFF(ia), (u32)(p - ix)) || !VN_APART(OP_OFF(fn), 12u * most)) return 0;
    }
#undef VN_APART
    const u32 hits = 3u * faces - ma - mb - md;
    const u32 cost = 29u + 2u * (V - 1u) + V * (40u + 38u * ns + 25u * strips + 17u * faces) + 48u * faces - 13u * ma -
                     16u * mb - 19u * md - (OP_PLANT(9) ? 1u : 0u);
    if (NOFIT(left < (s32)cost) && !OP_PLANT(8)) return 0;

    /* where the last vertex took its last normal of the last set (r1 keeps the address of its z) */
    u32 r1 = 0;
    const u8 *p = ix;
    for (u32 k = nm; k; k--) {
        const u32 n = op_r16(p) & 0x3FFFu;
        p += 2;
        for (u32 i = 0; i < n; i++, p += 2)
            if (op_r16(p) == V - 1u) r1 = fn + 12u * (i < n - 2u ? i : n - 3u) + 8u;
    }

    u8 *o = g_ram_arr + no;
    f32 ny = 0, nz = 0, cnt = 0;
    for (u32 v = 0; v < V; v++, o += 12) {
        const VnSum *const s = &g_vn_sum[v];
        cnt = s->n;
        if (OP_PLANT(4) && cnt == 0) cnt = 1.0f;
        ny = FCANON(s->y / cnt);
        nz = FCANON(s->z / cnt);
        op_wf(o, FCANON(s->x / cnt));
        op_wf(o + 4, ny);
        op_wf(o + 8, nz);
    }

    u8 *const w = g_ram_arr + fo;
    op_w32(w, fn);
    op_w32(w + 4, len - 2u);
    op_w16(w + 8, (u16)len);                                /* a halfword: the two bytes above it keep what they held */
    op_w32(w + 12, nm);
    op_w32(w + 16, nm);
    op_w32(w + 20, ns);
    op_w32(w + 24, N);
    op_w32(w + 28, V);
    for (u32 k = 0; k < 7; k++) op_w32(w + 32u + 4u * k, r[8 + k]);

    r[0] = 8; r[1] = r1; r[2] = N; r[3] = V;
    r[5] = N + 12u * (V - 1u); r[6] = V; r[7] = 0;
    fr[2] = f2u(ny); fr[3] = f2u(nz); fr[4] = f2u(cnt); fr[5] = 0x3F800000u; fr[6] = 0;
    SET_T(c, 1);
    c->mem_stores += 9u + V * (7u + 4u * ns + 4u * strips) + 3u * hits;
    return (s32)cost;
}

/* ==== 0x8C605CEC, 0x8C605D4A: Kamui's context loaded (the natives' "save") and stored back ("restore") ============
 *
 * Two leaves around every model draw: the first copies nine words of the current context to the working copy at P =
 * 0x8C890044, which the mesh loop edits; the second copies them back. Two pointers name the context: A = [0x8C88FBF4], of
 * which the four words at A + 0x90; B = [0x8C88FC14], five words. Bit 14 of [0x8C88F56C] picks which of two words goes where;
 * T = that bit is clear.
 *
 *   P + 0 .. 12 : A + 0x90 .. 0x9C      P + 20 : B + 8 if T, else B + 16
 *   P + 16      : B                     P + 24 : B + 16 if T, else B + 8
 *   P + 28      : B + 4                 P + 32 : B + 12
 *
 * To P: 41 instructions if T, else 42; from P: 41 or 43. Nine stores either way. g2_kctx's own form (game_native2.c
 * g2_kctx_ops) does it one instruction after the other, reading a pointer again before every word; here the words are
 * copied at once and the registers the routine leaves are written from what they held.
 *
 * Declined (0, nothing written): a call longer than what is left of the slice; a pointer that is misaligned or whose words
 * leave main RAM; words of the context that share a byte with P's, with the three words read or with each other (then the
 * order of the copies counts); a watched code line under the words to write. The pointers are the same from one call to
 * the next, so the last good pair is kept (kx_good). */
#define KX_P 0x890044u      /* offsets in main RAM: the nine words, */
#define KX_PA 0x88FBF4u     /* the two pointers, */
#define KX_PB 0x88FC14u
#define KX_FL 0x88F56Cu     /* the word with bit 14 */

static inline void kx_four(u8 *to, const u8 *from) { memcpy(__builtin_assume_aligned(to, 4), __builtin_assume_aligned(from, 4), 16); }
/* the last pair of pointers found good; to start with a pair kx_good would accept, as an equal pair is not asked about */
static u32 g_kx_a = 0x8C000000u, g_kx_b = 0x8C000000u;

/* The conditions above that depend on the pointers alone. */
static __attribute__((noinline)) int kx_good(u32 a, u32 b) {
    static const u32 k_w[4][2] = {{KX_P, 36u}, {KX_PA, 4u}, {KX_PB, 4u}, {KX_FL, 4u}};
    const u32 x = a + 0x90u, xo = OP_OFF(x), bo = OP_OFF(b);
    if (((a | b) & 3u) || !op_in(x, 16u) || !op_in(b, 20u)) return 0;
    if (!OP_PLANT(7)) {
        for (u32 i = 0; i < 4; i++)
            if (!op_apart(xo, 16u, k_w[i][0], k_w[i][1]) || !op_apart(bo, 20u, k_w[i][0], k_w[i][1])) return 0;
        if (!op_apart(xo, 16u, bo, 20u)) return 0;
    }
    g_kx_a = a;
    g_kx_b = b;
    return 1;
}

/* The whole call: restore != 0 for 0x8C605D4A. Returns its instruction count (the caller charges it and goes to pr), or 0:
 * declined. */
FORCEINLINE s32 kx_copy(Sh4 *restrict c, const int restore, const s32 left) {
    u8 *const ram = g_ram_arr;
    const u32 a = op_r32(ram + KX_PA), b = op_r32(ram + KX_PB);
    if (NOFIT(left < (restore ? 43 : 42)) && !OP_PLANT(8)) return 0;
    if (UNLIKELY(a != g_kx_a || b != g_kx_b) && !kx_good(a, b)) return 0;
    const u32 xo = OP_OFF(a + 0x90u), bo = OP_OFF(b);
    u32 *const r = c->r;
    u8 *const p = ram + KX_P, *const x = ram + xo, *const y = ram + bo;
    const u32 t = ((op_r32(ram + KX_FL) >> 14) ^ 1u) & 1u;
    s32 n;
    if (restore) {
        if (UNLIKELY(g_code_line[xo >> 5] | g_code_line[(xo + 15u) >> 5] | g_code_line[bo >> 5] |
                     g_code_line[(bo + 19u) >> 5])) return 0;
        kx_four(x, p);
        const u32 b0 = op_r32(p + 16), b1 = op_r32(p + 28), b3 = op_r32(p + 32), s = op_r32(p + 20), q = op_r32(p + 24);
        op_w32(y, b0);
        if (!OP_PLANT(5)) op_w32(y + 4, b1);
        op_w32(y + 12, b3);
        r[7] = s;
        r[0] = 0x9Cu;
        if (t || OP_PLANT(6)) {
            op_w32(y + 8, s);
            op_w32(y + 16, q);
            r[1] = b; r[2] = q;
            n = 41;
        } else {
            op_w32(y + 16, s);
            op_w32(y + 8, q);
            r[1] = q; r[2] = b;
            n = 43;
        }
    } else {
        if (UNLIKELY(g_code_line[KX_P >> 5] | g_code_line[(KX_P + 35u) >> 5])) return 0;
        kx_four(p, x);
        const u32 b0 = op_r32(y), b1 = op_r32(y + 4), b2 = op_r32(y + 8), b3 = op_r32(y + 12), b4 = op_r32(y + 16);
        op_w32(p + 16, b0);
        if (!OP_PLANT(5)) op_w32(p + 28, b1);
        op_w32(p + 32, b3);
        if (t || OP_PLANT(6)) {
            op_w32(p + 20, b2);
            op_w32(p + 24, b4);
            r[0] = b2; r[1] = b4; r[2] = b;
            n = 41;
        } else {
            op_w32(p + 20, b4);
            op_w32(p + 24, b2);
            r[0] = 0x9Cu; r[1] = b; r[2] = b2;
            n = 42;
        }
    }
    r[3] = 0x4000u;
    r[4] = 0x8C890044u;
    r[5] = 0x8C88FC14u;
    r[6] = b;
    c->sr = (c->sr & ~1u) | t;
    c->mem_stores += 9u;
    return n - (OP_PLANT(9) ? 1 : 0);
}

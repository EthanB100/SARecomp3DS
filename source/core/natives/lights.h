#pragma once
/* The lights of the library's general models (game_native.h RTN_LIGHTS; docs/design/natives.md, "A light that stands there many times").
 *
 * The library keeps a table of up to 32 lights. After every death and at every arrival in a place the game enters its main
 * light again (only its change of part in the Mystic Ruins and in the Past does not) and never takes the old entry out, so
 * after half an hour the same light stands there twenty or thirty times. Every object drawn with the library's general models
 * then does the light's work once per entry: a queue of the entries that are switched on, the material set back, the light's
 * place and direction in the view, for every model its distances and its colours times the material's, and for every corner of
 * the models lit in three colours the sums of the light.
 *
 *   lt_queue      0x8C63CD18  the numbers of the lights that are on, then for each its record and the routine of its kind
 *   lt_reset      0x8C63ABC0  the material set back, and a word of the spot lights
 *   lt_matrices   0x8C63AC54  once an object: view matrix times the light's matrix, its place and direction through it
 *   lt_distances  0x8C63C8AC  once a model: the lights with a place against the model's centre
 *   lt_materials  0x8C63CAC6  once a model: the light's colours times the material's, one over a power
 *   lt_corner     0x8C63C04E  once a corner: the ambient, the diffuse and the shining part added up
 *
 * All but the last only write words of the light's own record that they work out of other words: done twice, the same words
 * stay. They are done here once for each different record, at the last of its turns, so that the last words and registers are the
 * game's. The sums of a corner are not like that: a light that stands there thirty times is thirty times as bright, up to
 * the limit, and the picture must stay so. The dot product, the power and the three products are worked out once; the
 * additions are made one by one as often as the game makes them and in its order, since the rounding of each stays in the sum.
 *
 * Records are told apart by their addresses, never by their numbers in the table. Whatever does not hold leaves the call to the
 * game's own code with nothing written: more than LT_MOST different records, records that overlap each other or the
 * library's own words, watched code under a word written, a pointer that is none, a queue with a kind of light that is not
 * named below. A corner's sums are made here for lights of the main light's kind (13, a direction with ambient and shine); at
 * the first light of another kind the game's own loop goes on.
 *
 * Each takes the slice and *pc, the place its caller goes on at (the return address, set before the call; only lt_corner may name
 * another), and gives back the instructions it stands for, or 0: declined, nothing written. */
#include "core/natives/routines.h"

#define LT_QUEUE_PC 0x8C63CD18u
#define LT_RESET_PC 0x8C63ABC0u
#define LT_MATRICES_PC 0x8C63AC54u
#define LT_DISTANCES_PC 0x8C63C8ACu
#define LT_MATERIALS_PC 0x8C63CAC6u
#define LT_CORNER_PC 0x8C63C04Eu
#define LT_CORNER_LOOP 0x8C63C06Eu      /* its loop's head, and the place the light's routine comes back to */
#define LT_CORNER_BACK 0x8C63C078u
#define LT_DIST_LOOP 0x8C63C8C6u
#define LT_RESET_LOOP 0x8C63AC02u
#define LT_POWER 0x8C63AEE4u            /* the library's power with a whole number */
#define LT_SQRT 0x8C63A904u
#define LT_MAIN 0x8C63BB14u             /* the routine of kind 13 */

#define LT_ROUTINE 0x8C673548u  /* 32 words: the routine for each light of the queue */
#define LT_UNIT 0x8C88FFB0u     /* directions are made one long */
#define LT_SUMS 0x8C890280u     /* where the corner's sums are; its place; its normal */
#define LT_LIGHT 0x8C89028Cu    /* 32 words: the record of each light of the queue */
#define LT_VIEW 0x8C8E9E60u     /* the matrix every light starts from */
#define LT_MAT 0x8C8EA2E0u      /* the material: 13 floats */
#define LT_TABLE 0x8C8EA320u    /* 32 records' addresses and their number */
#define LT_QUEUE 0x8C8EA3C0u    /* 32 numbers and their number */
#define LT_WORK 0x8C8EA4A0u     /* the matrix the last light leaves */
#define LT_COUNT 128u           /* behind the 32 words of the table and of the queue */
#define LT_MAX 32u
#define LT_REC 0x128u           /* bytes of a record that these routines know */
#define LT_LOW 0x00100000u      /* the stack lies below, everything else above */
#define LT_MOST 8u              /* different records */

#define LT_P(a) (g_ram_arr + RT_OFF(a))        /* where a word of main RAM lies here */
static inline u32 lt_r(const u8 *p) { u32 v; memcpy(&v, __builtin_assume_aligned(p, 4), 4); return v; }
static inline f32 lt_f(const u8 *p) { return u2f(lt_r(p)); }
static inline void lt_wf(u8 *p, f32 v) { rt_w32(p, f2u(v)); }

/* the different records of the queue: [0] is that of the queue's first light, which the game comes to last, [k] the k-th that
 * differs from those before it; the game's last turns of them come in the order m-1 ... 0 */
typedef struct LtList { u32 n, m; u32 at[LT_MOST], turns[LT_MOST]; } LtList;

/* no byte of the main RAM's [o, o + n) belongs to the words named above */
static inline int lt_apart(u32 o, u32 n) {
    return (o + n <= RT_OFF(LT_ROUTINE) || o >= RT_OFF(LT_ROUTINE) + 128u) && (o + n <= RT_OFF(LT_UNIT) || o >= RT_OFF(LT_LIGHT) + 128u) &&
           (o + n <= RT_OFF(LT_VIEW) || o >= RT_OFF(LT_WORK) + 64u);
}
/* a light's record that these routines may read and write */
static inline int lt_record(u32 a) {
    const u32 o = RT_OFF(a);
    return MEM_RAM(a) && !(a & 3u) && o - LT_LOW <= RAM_SIZE - LT_LOW - LT_REC && lt_apart(o, LT_REC) &&
           (ram_unwatched(o, LT_REC) || RT_PLANT(131));
}
/* the stack below r15, and nothing but floats of 32 bits */
static inline int lt_ready(const Sh4 *c, u32 frame) {
    const u32 s = c->r[15];
    return (s & 0xFFF00003u) == 0x8C000000u && RT_OFF(s) >= frame && ram_unwatched(RT_OFF(s) - frame, frame) &&
           !(c->fpscr & (FPSCR_PR | FPSCR_SZ));
}
static int lt_list(LtList *restrict l) {
    const u8 *const q = RT_HI(LT_QUEUE);
    const u32 n = lt_r(q + LT_COUNT);
    if (n - 1u >= LT_MAX) return 0;
    u32 m = 0, was = 0, k = 0;
    for (u32 i = 0; i < n; i++) {
        const u32 number = lt_r(q + 4u * i);
        if (UNLIKELY(number >= LT_MAX)) return 0;
        const u32 a = RT_PLANT(132) ? lt_r(RT_HI(LT_TABLE) + 4u * (number & 30u)) : lt_r(RT_HI(LT_TABLE) + 4u * number);
        if (LIKELY(a == was && m)) { l->turns[k]++; continue; }
        for (k = 0; k < m && l->at[k] != a; k++) if (RT_PLANT(141) && lt_r(LT_P(a) + 0x40) == lt_r(LT_P(l->at[k]) + 0x40)) break;
        was = a;
        if (k < m) { l->turns[k]++; continue; }
        if (m == LT_MOST || !lt_record(a)) return 0;
        for (u32 j = 0; j < m; j++)             /* (the same record under another name of main RAM too) */
            if (RT_OFF(a) - RT_OFF(l->at[j]) + (LT_REC - 1u) < 2u * LT_REC - 1u && !RT_PLANT(133)) return 0;
        l->at[m] = a;
        l->turns[m++] = 1;
    }
    l->n = n;
    l->m = m;
    if (RT_PLANT(142)) { const u32 a = l->at[0], t = l->turns[0]; l->at[0] = l->at[m - 1u]; l->turns[0] = l->turns[m - 1u]; l->at[m - 1u] = a; l->turns[m - 1u] = t; }
    return 1;
}

/* 0x8C63AEE4 from its first instruction to its return: x to the power n (17 and more: 128). *rest: what it leaves in fr4 */
static inline f32 lt_power(f32 x, u32 n, f32 *rest) {
    f32 y;
    if (RT_PLANT(145) && n) n--;
    if (n == 0) { *rest = x; return 1.0f; }
    if (n == 1) { *rest = x; return FCANON(sqrtf(x)); }
    if (n == 3) { const f32 r = FCANON(sqrtf(x)); *rest = r; return FCANON(x * r); }
    const int odd = n < 17u && (n & 1u);
    for (u32 k = n > 16u ? 7u : odd ? (n - 5u) >> 1 : (n >> 1) - 1u; k; k--) x = FCANON(x * x);
    y = x;
    if (odd) { y = FCANON(y * x); y = FCANON(y * x); }
    *rest = x;
    return y;
}
static inline s32 lt_power_cost(u32 n) {
    if (n > 16u) return 3 + 7 + 3;
    if (n < 4u && n != 2u) return 8 + (n == 0 ? 2 : n == 1 ? 3 : 4);
    return n & 1u ? 8 + (s32)((n - 5u) >> 1) + 4 : 8 + (s32)(n >> 1) - 1 + 3;
}

/* ==== 0x8C63CD18: the queue ============================================================================================ */

/* 0x8C63C5FA finds the routine of a light's kind by comparing one kind after another, 26 of them. Here are those that the game's
 * lights were seen to have, and the spot light; a queue with any other is left to the game: the kind, the instructions of the
 * compares with the routine's word stored, r1 behind them, the routine */
static const struct LtKind { u16 kind, cost, r1, fn; } k_lt_kind[] = {
    {0x13, 62, 0xC5, 0xBB14}, {0x04, 18, 0x82, 0xB0B4}, {0x25, 69, 0x93, 0xBCE8}, {0xC8, 32, 0xC8, 0xB3B4}};
static const struct LtKind *lt_kind(u32 kind) {
    for (u32 i = 0; i < sizeof k_lt_kind / sizeof k_lt_kind[0]; i++)
        if (k_lt_kind[i].kind == kind) return &k_lt_kind[i];
    return RT_PLANT(143) ? &k_lt_kind[0] : NULL;
}

static s32 lt_queue(Sh4 *restrict c, const s32 left, u32 *restrict pc) {
    const u8 *const t = RT_HI(LT_TABLE);
    u8 *const q = RT_HI(LT_QUEUE), *const light = RT_HI(LT_LIGHT), *const fn = RT_HI(LT_ROUTINE);
    const u32 all = lt_r(t + LT_COUNT);
    if (all - 1u >= LT_MAX || lt_r(q + LT_COUNT) || !lt_ready(c, 12) || NOFIT(left < 27 + 108 * (s32)all) ||
        !ram_unwatched(RT_OFF(LT_QUEUE), LT_COUNT + 4u) || !ram_unwatched(RT_OFF(LT_LIGHT), 128) || !ram_unwatched(RT_OFF(LT_ROUTINE), 128)) return 0;
    u32 was = 0, n = 0;
    const struct LtKind *k = NULL;
    const struct LtKind *of[LT_MAX];
    u8 number[LT_MAX];
    for (u32 i = 0; i < all; i++) {
        const u32 a = lt_r(t + 4u * i);
        if (a != was || !i) {
            if (!lt_record(a)) return 0;
            was = a;
            k = NULL;
            if ((lt_r(LT_P(a) + 0x58) == 1u || RT_PLANT(134)) && !(k = lt_kind(lt_r(LT_P(a) + 0x124)))) return 0;
        }
        if (k) { of[n] = k; number[n++] = (u8)i; }
    }
    if (!n) return 0;                                   /* (0x8C63C5FA is over at once then) */
    s32 cost = 27 + 10 * (s32)all + 29 * (s32)n;
    for (u32 i = 0; i < n; i++) {                       /* (the game goes from the last to the first; no word is written twice) */
        cost += of[i]->cost;
        rt_w32(q + 4u * i, number[i]);
        rt_w32(light + 4u * i, lt_r(t + 4u * number[i]));
        rt_w32(fn + 4u * i, 0x8C630000u + of[i]->fn);
    }
    rt_w32(q + LT_COUNT, n);
    u32 *const r = c->r;
    u8 *const s = LT_P(r[15]);
    rt_w32(s - 4, r[14]); rt_w32(s - 8, r[13]); rt_w32(s - 12, r[12]);
    r[0] = 0; r[1] = of[0]->r1; r[2] = LT_TABLE; r[3] = 0x8C630000u + of[0]->fn;
    r[4] = LT_ROUTINE; r[5] = 0; r[6] = LT_QUEUE; r[7] = LT_LIGHT;
    SET_T(c, 1);
    c->mem_stores += 3u + 4u * n;
    return cost;
}

/* ==== 0x8C63ABC0: the material set back ================================================================================ */

static s32 lt_reset(Sh4 *restrict c, const s32 left, u32 *restrict pc) {
    LtList l;
    if ((c->fpscr & (FPSCR_PR | FPSCR_SZ)) || !ram_unwatched(RT_OFF(LT_MAT), 52) || !lt_list(&l) || NOFIT(left < 36 + 22 * (s32)l.n)) return 0;
    static const u32 k_mat[13] = {0x3F800000u, 0, 0, 0, 0x3F800000u, 0x3F000000u, 0x3F000000u, 0x3F000000u, 0x3F800000u, 0x3F000000u,
                                  0x3F000000u, 0x3F000000u, 0x40C00000u};
    memcpy(__builtin_assume_aligned(RT_HI(LT_MAT), 4), k_mat, sizeof k_mat);
    u32 *const r = c->r, *const fr = c->fr;
    u32 stores = 13, kind = 0;
    s32 cost = 36 + 14 * (s32)l.n;
    fr[3] = 0x40C00000u; fr[4] = 0x3F800000u; fr[5] = 0x3F000000u; fr[6] = 0;
    for (u32 j = l.m; j--;) {
        u8 *const p = LT_P(l.at[j]);
        kind = lt_r(p + 0x124);
        if (kind != 0x88u && kind != 0xC8u) continue;
        const f32 a = lt_f(p + 0x74);
        f32 b = FCANON(lt_f(p + 0x70) - a);
        b = FCANON(b * b);
        b = FCANON(1.0f / sqrtf(b));
        lt_wf(p + 0x80, b);
        fr[2] = f2u(b); fr[3] = f2u(a);
        cost += (kind == 0x88u ? 6 : 8) * (s32)l.turns[j];
        stores += l.turns[j];
    }
    r[0] = kind == 0x88u || kind == 0xC8u ? 0x80 : 0x74;
    r[1] = kind; r[2] = 0xC8; r[3] = 0x88; r[4] = l.at[0]; r[5] = 0; r[6] = LT_TABLE; r[7] = LT_QUEUE;
    SET_T(c, 1);
    c->mem_stores += stores;
    c->idle_target = LT_RESET_LOOP;     /* (see LT_IDLE below) */
    c->idle_stores = c->mem_stores;
    c->idle_valid = 0;
    c->idle_passes = 0;
    return cost;
}
/* LT_IDLE. The loops of lt_reset and lt_distances may go round without a store, so the idle detector counts their passes; nothing
 * matches in it, since the queue's index moves. What it holds behind the routine is never used: its next question is
 * about another branch, or about this one after the stores at the routine's beginning, and either starts it anew. So it is left as
 * after a first pass. In the other routines stores follow the last branch back, which starts it anew as well. */

/* ==== 0x8C63AC54: a light's place and direction in the view ============================================================== */

static s32 lt_matrices(Sh4 *restrict c, const s32 left, u32 *restrict pc) {
    enum { FRAME = 28 + 64 };
    LtList l;
    const u32 unit = lt_r(RT_HI(LT_UNIT));
    const s32 each = unit ? 379 : 374;
    if (!lt_ready(c, FRAME) || !ram_unwatched(RT_OFF(LT_WORK), 64) || !lt_list(&l) || NOFIT(left < 26 + each * (s32)l.n)) return 0;
    f32 v[16], m[16], x, y, z, o0, o1, o2;
    u32 *const r = c->r, *const fr = c->fr;
    u32 j = l.m;
    u8 *const s = LT_P(r[15]);
    memcpy(v, RT_HI(LT_VIEW), 64);
    do {
        j--;
        u8 *const p = LT_P(l.at[j]);
        for (u32 row = 0; row < 16u; row += 4u) {
            const f32 a = lt_f(p + 4u * row), b = lt_f(p + 4u * row + 4), d = lt_f(p + 4u * row + 8), e = lt_f(p + 4u * row + 12);
            m[row] = FCANON(a * v[0] + b * v[4] + d * v[8] + e * v[12]);
            m[row + 1u] = FCANON(a * v[1] + b * v[5] + d * v[9] + e * v[13]);
            m[row + 2u] = FCANON(a * v[2] + b * v[6] + d * v[10] + e * v[14]);
            m[row + 3u] = FCANON(a * v[3] + b * v[7] + d * v[11] + e * v[15]);
        }
        x = lt_f(p + 0x40); y = lt_f(p + 0x44); z = lt_f(p + 0x48);
        lt_wf(p + 0x90, FCANON(m[0] * x + m[4] * y + m[8] * z + m[12] * 1.0f));
        lt_wf(p + 0x94, FCANON(m[1] * x + m[5] * y + m[9] * z + m[13] * 1.0f));
        lt_wf(p + 0x98, FCANON(m[2] * x + m[6] * y + m[10] * z + m[14] * 1.0f));
        x = lt_f(p + 0x4C); y = lt_f(p + 0x50); z = lt_f(p + 0x54);
        fr[10] = f2u(o0 = FCANON(m[0] * x + m[4] * y + m[8] * z + 0.0f * 0.0f));
        fr[11] = f2u(o1 = FCANON(m[1] * x + m[5] * y + m[9] * z + 0.0f * 0.0f));
        fr[7] = f2u(o2 = FCANON(m[2] * x + m[6] * y + m[10] * z + 0.0f * 0.0f));
        fr[3] = 0;
        if (unit || RT_PLANT(135)) {
            f32 w = FCANON(o0 * o0 + o1 * o1 + o2 * o2 + 0.0f * 0.0f);
            w = FCANON(1.0f / sqrtf(w));
            fr[3] = f2u(w);
            o2 = FCANON(o2 * w); o1 = FCANON(o1 * w); o0 = FCANON(o0 * w);
        }
        lt_wf(p + 0x9C, o0); lt_wf(p + 0xA0, o1); lt_wf(p + 0xA4, o2);
    } while (j);
    /* the last one's leavings: the matrix, the stack, the registers */
    memcpy(RT_HI(LT_WORK), m, 64);
    for (u32 k = 0; k < 16u; k++) lt_wf(s - 32 - 4 * (s32)k, m[(k & 3u) * 4u + (k >> 2)]);
    rt_w32(s - 4, r[14]); rt_w32(s - 8, r[13]); rt_w32(s - 12, r[12]); rt_w32(s - 16, r[11]); rt_w32(s - 20, r[10]); rt_w32(s - 24, r[8]);
    rt_w32(s - 28, c->pr);
    fr[0] = f2u(o0); fr[1] = f2u(o1); fr[2] = f2u(o2);
    fr[4] = f2u(m[2]); fr[5] = f2u(m[6]); fr[6] = f2u(m[10]); fr[8] = f2u(m[1]); fr[9] = f2u(m[5]);
    r[0] = 40; r[2] = 0x8C638E68u; r[3] = unit; r[4] = LT_WORK; r[5] = l.at[0] + 0x58; r[6] = l.at[0] + 0x9C;
    SET_T(c, 1);
    c->mem_stores += 7u + 54u * l.n;
    return 26 + each * (s32)l.n;
}

/* ==== 0x8C63C8AC: the lights with a place against a model's centre ====================================================== */

static s32 lt_distances(Sh4 *restrict c, const s32 left, u32 *restrict pc) {
    enum { FRAME = 32 };
    LtList l;
    u32 *const r = c->r, *const fr = c->fr;
    const u32 at = r[4], ao = RT_OFF(at), so = RT_OFF(r[15]);
    if (!lt_ready(c, FRAME) || (at & 3u) || !ram_in(at, 12) || !lt_list(&l) || NOFIT(left < 24 + 155 * (s32)l.n)) return 0;
    if (ao - (so - FRAME) + 11u < FRAME + 11u) return 0;
    for (u32 j = 0; j < l.m; j++)
        if (ao - RT_OFF(l.at[j]) + 11u < LT_REC + 11u) return 0;
    const f32 cx = lt_f(LT_P(at)), cy = lt_f(LT_P(at) + 4), cz = lt_f(LT_P(at) + 8);
    s32 cost = 24 + 4 * (s32)l.n;                       /* (a test in front of each and one behind the last) */
    u32 stores = 8, kind = 0;
    for (u32 j = l.m; j--;) {
        u8 *const p = LT_P(l.at[j]);
        kind = lt_r(p + 0x124);
        s32 one;
        u32 n = 4;
        if (kind == 0xC4u || kind == 0xE0u || kind == 0xC5u || kind == 0xE5u) {
            const f32 dx = FCANON(lt_f(p + 0x90) - cx), dy = FCANON(lt_f(p + 0x94) - cy), dz = FCANON(lt_f(p + 0x98) - cz);
            f32 d2 = FCANON(dy * dy);
            d2 = FCANON(dx * dx + d2);
            d2 = FCANON(dz * dz + d2);
            one = (kind == 0xC4u ? 18 : kind == 0xE0u ? 21 : kind == 0xC5u ? 24 : 27) + 25;
            r[1] = kind;
            const f32 far = lt_f(p + 0x6C);
            fr[3] = f2u(far); fr[5] = f2u(dz); fr[6] = f2u(dx); fr[2] = f2u(cz);
            if (far > d2) {
                const f32 root = FCANON(sqrtf(d2)), w = FCANON(1.0f / root);
                fr[0] = f2u(root); fr[4] = f2u(w);
                lt_wf(p + 0xA8, FCANON(FCANON(lt_f(p + 0x90) - cx) * w));
                lt_wf(p + 0xAC, FCANON(FCANON(lt_f(p + 0x94) - cy) * w));
                const f32 e = FCANON(FCANON(lt_f(p + 0x98) - cz) * w);
                fr[2] = f2u(e);
                lt_wf(p + 0xB0, e);
                const f32 near = lt_f(p + 0x68);
                fr[3] = f2u(near);
                one += 2 + 6 + 29;
                if (d2 > near) {
                    const f32 g = FCANON(near / d2);
                    fr[3] = f2u(g);
                    lt_wf(p + 0x60, g);
                    one += 5;
                } else {
                    lt_wf(p + 0x60, 1.0f);
                    one += 3;
                }
            } else {
                fr[0] = f2u(dz);
                fr[4] = 0;
                rt_w32(p + 0x60, 0);
                one += 5;
                n = 1;
            }
            r[0] = 0x60;
        } else if (kind == 0xC8u) {
            const f32 dx = FCANON(lt_f(p + 0x90) - cx), dy = FCANON(lt_f(p + 0x94) - cy), dz = FCANON(lt_f(p + 0x98) - cz);
            f32 d2 = FCANON(dy * dy);
            d2 = FCANON(dx * dx + d2);
            d2 = FCANON(dz * dz + d2);
            const f32 root = FCANON(sqrtf(d2)), w = FCANON(1.0f / root);
            const f32 ex = FCANON(FCANON(lt_f(p + 0x90) - cx) * w), ey = FCANON(FCANON(lt_f(p + 0x94) - cy) * w),
                      ez = FCANON(FCANON(lt_f(p + 0x98) - cz) * w);
            lt_wf(p + 0xA8, ex); lt_wf(p + 0xAC, ey); lt_wf(p + 0xB0, ez);
            f32 d = FCANON(ey * lt_f(p + 0xA0));
            d = FCANON(lt_f(p + 0x9C) * ex + d);
            d = FCANON(lt_f(p + 0xA4) * ez + d);
            f32 b = FCANON(d * d);
            lt_wf(p + 0x64, b);
            const f32 far = lt_f(p + 0x6C);
            fr[0] = lt_r(p + 0xA4); fr[2] = f2u(ez); fr[3] = f2u(far); fr[4] = f2u(d); fr[5] = f2u(dy); fr[6] = f2u(dx);
            one = 30 + 21 + 2 + 6 + 48;
            n = 5;
            r[0] = 0x60;
            r[1] = 0xC8;
            int lit = far > d2;
            if (lit) { one += 3; fr[3] = 0; lit = 0.0f > d; }
            if (lit) {
                one += 6;
                const f32 edge = lt_f(p + 0x74);
                fr[2] = f2u(edge); fr[1] = f2u(b);
                lit = b > edge || RT_PLANT(146);
            }
            if (lit) {
                const f32 near = lt_f(p + 0x68);
                f32 g = 1.0f;
                one += 4;
                if (d2 > near) { g = FCANON(near / d2); one += 5; } else one += 2;
                lt_wf(p + 0x60, g);
                one += 6;
                const f32 inner = lt_f(p + 0x70);
                fr[3] = f2u(inner); fr[2] = f2u(b);
                r[0] = 0x64;
                if (inner > b) {
                    f32 h = FCANON(b - lt_f(p + 0x74));
                    f32 e = FCANON(lt_f(p + 0x80) * h);
                    fr[3] = f2u(e);
                    g = FCANON(g * e);
                    fr[2] = f2u(g);
                    lt_wf(p + 0x60, g);
                    one += 17;
                    n++;
                    r[0] = 0x60; r[1] = l.at[j] + 0x64u; r[2] = l.at[j] + 0x80u;
                }
            } else {
                rt_w32(p + 0x60, 0);
                fr[4] = 0;
                one += 3;
            }
        } else {
            one = 32;
            n = 0;
            r[0] = kind;
            r[1] = 0xC8;
        }
        cost += one * (s32)l.turns[j];
        stores += n * l.turns[j];
    }
    r[3] = r[4] = LT_TABLE;
    u8 *const s = LT_P(r[15]);
    rt_w32(s - 4, r[14]); rt_w32(s - 8, r[13]); rt_w32(s - 12, r[12]); rt_w32(s - 16, r[11]); rt_w32(s - 20, r[10]);
    rt_w32(s - 24, fr[15]); rt_w32(s - 28, fr[14]); rt_w32(s - 32, c->pr);
    SET_T(c, 1);
    c->mem_stores += stores;
    c->idle_target = LT_DIST_LOOP;      /* (LT_IDLE above) */
    c->idle_stores = c->mem_stores;
    c->idle_valid = 0;
    c->idle_passes = 0;
    return cost;
}

/* ==== 0x8C63CAC6: a light's colours times the material's ================================================================ */

static s32 lt_materials(Sh4 *restrict c, const s32 left, u32 *restrict pc) {
    enum { FRAME = 32 };
    LtList l;
    u32 *const r = c->r, *const fr = c->fr;
    if (!lt_ready(c, FRAME) || !lt_list(&l) || NOFIT(left < 27 + 124 * (s32)l.n)) return 0;
    const u8 *const m = RT_HI(LT_MAT);
    const f32 shine = lt_f(m + 0x30);
    const u32 n = ftrc_val(shine);
    const s32 power = 6 + lt_power_cost(n) + 4;
    const f32 a0 = lt_f(m + 4), a1 = lt_f(m + 8), a2 = lt_f(m + 12), d0 = lt_f(m + 0x14), d1 = lt_f(m + 0x18), d2 = lt_f(m + 0x1C),
              s0 = lt_f(m + 0x24), s1 = lt_f(m + 0x28), s2 = lt_f(m + 0x2C);
    s32 cost = 27 + 90 * (s32)l.n;
    u32 stores = 8u + 11u * l.n;
    for (u32 j = l.m; j--;) {
        u8 *const p = LT_P(l.at[j]);
        lt_wf(p + 0xF8, FCANON(a0 * lt_f(p + 0xC8)));
        lt_wf(p + 0xFC, FCANON(a1 * lt_f(p + 0xCC)));
        lt_wf(p + 0x100, FCANON(a2 * lt_f(p + 0xD0)));
        lt_wf(p + 0x108, FCANON(d0 * lt_f(p + 0xD8)));
        lt_wf(p + 0x10C, FCANON(d1 * lt_f(p + 0xDC)));
        lt_wf(p + 0x110, FCANON(d2 * lt_f(p + 0xE0)));
        lt_wf(p + 0x118, FCANON(s0 * lt_f(p + 0xE8)));
        lt_wf(p + 0x11C, FCANON(s1 * lt_f(p + 0xEC)));
        const f32 last = FCANON(s2 * lt_f(p + 0xF0));
        lt_wf(p + 0x120, last);
        rt_w32(p + 0x114, lt_r(p + 0xE4));
        rt_w32(p + 0x88, n);
        const u32 kind = lt_r(p + 0x124);
        fr[2] = f2u(last);
        if (kind & 0x38u) {
            f32 rest;
            const f32 y = lt_power(lt_f(p + 0x70), n, &rest), w = FCANON(1.0f / y);
            lt_wf(p + 0x80, w);
            fr[0] = f2u(y); fr[3] = f2u(w); fr[4] = f2u(rest);
            cost += (power + (kind == 0x88u ? 6 : 3)) * (s32)l.turns[j];
            stores += l.turns[j];
            r[0] = 0x80; r[1] = 17; r[3] = LT_POWER; r[4] = n < 17u ? 2u * n : n;
            if (kind == 0x88u) r[2] = 0xC8;
        } else {
            fr[3] = f2u(shine);
            r[0] = 0x124; r[3] = r[4] = kind;
        }
    }
    c->fpul = n;
    u8 *const s = LT_P(r[15]);
    rt_w32(s - 4, r[14]); rt_w32(s - 8, r[13]); rt_w32(s - 12, r[12]); rt_w32(s - 16, r[11]); rt_w32(s - 20, r[10]); rt_w32(s - 24, r[9]);
    rt_w32(s - 28, fr[15]); rt_w32(s - 32, c->pr);
    SET_T(c, 1);
    c->mem_stores += stores;
    return cost;
}

/* ==== 0x8C63C04E: the sums of a corner ================================================================================= */

typedef struct LtMain {         /* a light of the main light's kind at this corner */
    u32 at;                     /* its record */
    int lit;                    /* 0 the corner looks away, 1 it is lit, 2 it shines too */
    int power;                  /* a power was asked for (a flag of its own: the power may be any number, -1 too) */
    s32 cost;
    f32 a[3], p[3], q[4];       /* what is added: the ambient, the diffuse, the shining part */
    f32 dot, dot2, much;
} LtMain;
#define LT_SLOTS 4u

static inline void lt_main(LtMain *restrict e, const u32 a, const f32 nx, const f32 ny, const f32 nz) {
    const u8 *const p = LT_P(a);
    e->at = a;
    e->power = 0;
    e->a[0] = lt_f(p + 0xF8); e->a[1] = lt_f(p + 0xFC); e->a[2] = lt_f(p + 0x100);
    e->dot2 = e->dot = FCANON(nx * lt_f(p + 0x9C) + ny * lt_f(p + 0xA0) + nz * lt_f(p + 0xA4) + 0.0f * 0.0f);
    e->lit = 0;
    e->cost = 9 + 40;
    if (!(0.0f > e->dot) && !(RT_PLANT(147) && e->dot == 0.0f)) return;
    const f32 d = -e->dot;
    e->dot2 = FCANON(e->dot * e->dot);
    e->p[0] = d * lt_f(p + 0x108); e->p[1] = d * lt_f(p + 0x10C); e->p[2] = d * lt_f(p + 0x110);
    e->lit = 1;
    e->cost = 9 + 61;
    e->much = d;
    if (!(e->dot2 > lt_f(p + 0x74))) return;
    f32 f = 1.0f;
    e->lit = 2;
    e->cost = 9 + 59 + 3 + 24 + 2;
    if (lt_f(p + 0x70) > e->dot2) {
        f32 rest;
        const u32 n = lt_r(p + 0x88);
        e->power = !(RT_PLANT(148) && n == 0xFFFFFFFFu);
        f = FCANON(lt_power(e->dot2, n, &rest) * lt_f(p + 0x80));
        e->cost += 13 + lt_power_cost(n);
    }
    e->much = f;
    e->q[0] = f * lt_f(p + 0x114); e->q[1] = f * lt_f(p + 0x118); e->q[2] = f * lt_f(p + 0x11C); e->q[3] = f * lt_f(p + 0x120);
}

static s32 lt_corner(Sh4 *restrict c, const s32 left, u32 *restrict pc) {
    enum { FRAME = 24 };
    const u8 *const light = RT_HI(LT_LIGHT), *const fn = RT_HI(LT_ROUTINE);
    const u32 n = lt_r(RT_HI(LT_QUEUE) + LT_COUNT), to = lt_r(RT_HI(LT_SUMS)), normal = lt_r(RT_HI(LT_SUMS) + 8);
    u32 *const r = c->r, *const fr = c->fr;
    const u32 ao = RT_OFF(to), no = RT_OFF(normal), so = RT_OFF(r[15]) - FRAME;
    if (n - 1u >= LT_MAX || lt_r(fn) != LT_MAIN || !lt_ready(c, FRAME) || NOFIT(left < 21 + 128 * (s32)n) || ((to | normal) & 3u) ||
        !ram_in(to, 32) || !ram_in(normal, 12) || !ram_unwatched(ao, 32) || !lt_apart(ao, 32) || ao - no + 31u < 12u + 31u ||
        ao - so + 31u < FRAME + 31u || no - so + 11u < FRAME + 11u) return 0;
    u8 *const A = g_ram_arr + ao, *const s = LT_P(r[15]);
    const f32 nx = lt_f(g_ram_arr + no), ny = lt_f(g_ram_arr + no + 4), nz = lt_f(g_ram_arr + no + 8);
    f32 x1 = lt_f(A + 4), x2 = lt_f(A + 8), x3 = lt_f(A + 12), x0 = lt_f(A), y1 = lt_f(A + 0x14), y2 = lt_f(A + 0x18), y3 = lt_f(A + 0x1C);
    LtMain slot[LT_SLOTS], *e = slot;
    u32 i = 0, slots = 0, stores = 4, last_power = 0, shone = 0;
    s32 cost = 16;
    do {
        const u32 a = lt_r(light + 4u * i);
        u32 m = i + 1u;
        if (lt_r(fn + 4u * i) != LT_MAIN) break;
        while (m < n && lt_r(light + 4u * m) == a && lt_r(fn + 4u * m) == LT_MAIN) m++;
        m -= i;
        i += m;
        u32 k = 0;
        while (k < slots && slot[k].at != a && !RT_PLANT(140)) k++;
        if (k == slots) {
            const u32 o = RT_OFF(a);
            if ((a & 3u) || !MEM_RAM(a) || o - LT_LOW > RAM_SIZE - LT_LOW - LT_REC || !lt_apart(o, LT_REC) || ao - o + 31u < LT_REC + 31u) return 0;
            if (slots < LT_SLOTS) slots++; else k = LT_SLOTS - 1u;      /* (worked out again when its turn comes again) */
            lt_main(&slot[k], a, nx, ny, nz);
        }
        e = &slot[k];
        cost += e->cost * (s32)m;
        const f32 a0 = RT_PLANT(144) && e->lit ? e->p[0] : e->a[0], a1 = e->a[1], a2 = e->a[2];
        u32 t = RT_PLANT(136) && m > 1u ? m - 1u : m;
        if (!e->lit) {
            stores += 3u * m;
            do { x1 = FCANON(x1 + a0); x2 = FCANON(x2 + a1); x3 = FCANON(x3 + a2); } while (--t);
            continue;
        }
        const f32 p0 = RT_PLANT(144) ? e->a[0] : e->p[0], p1 = e->p[1], p2 = e->p[2];
        if (e->lit == 1) {
            stores += 6u * m;
            if (RT_PLANT(137)) { for (u32 u = t; u--;) { x1 = FCANON(x1 + a0); x2 = FCANON(x2 + a1); x3 = FCANON(x3 + a2); }
                                 do { x1 = FCANON(x1 + p0); x2 = FCANON(x2 + p1); x3 = FCANON(x3 + p2); } while (--t); continue; }
            do {
                x1 = FCANON(x1 + a0); x2 = FCANON(x2 + a1); x3 = FCANON(x3 + a2);
                x1 = FCANON(p0 + x1); x2 = FCANON(p1 + x2); x3 = FCANON(p2 + x3);
            } while (--t);
            continue;
        }
        const f32 q0 = e->q[0], q1 = e->q[1], q2 = e->q[2], q3 = e->q[3];
        stores += 10u * m;
        shone = 1;
        if (e->power) { stores += 2u * m; last_power = a; }
        if (RT_PLANT(138)) { x1 = FCANON(x1 + (f32)t * (a0 + p0)); x2 = FCANON(x2 + (f32)t * (a1 + p1)); x3 = FCANON(x3 + (f32)t * (a2 + p2)); }
        do {
            if (!RT_PLANT(138)) {
                x1 = FCANON(x1 + a0); x2 = FCANON(x2 + a1); x3 = FCANON(x3 + a2);
                x1 = FCANON(p0 + x1); x2 = FCANON(p1 + x2); x3 = FCANON(p2 + x3);
            }
            x0 = FCANON(q0 + x0); y1 = FCANON(q1 + y1); y2 = FCANON(q2 + y2); y3 = FCANON(q3 + y3);
        } while (--t);
    } while (i < n);
    lt_wf(A + 4, x1); lt_wf(A + 8, x2); lt_wf(A + 12, x3);
    if (shone) { lt_wf(A, x0); lt_wf(A + 0x14, y1); lt_wf(A + 0x18, y2); lt_wf(A + 0x1C, y3); }
    rt_w32(s - 4, r[14]); rt_w32(s - 8, r[13]); rt_w32(s - 12, r[12]); rt_w32(s - 16, c->pr);
    if (last_power && !RT_PLANT(139)) { rt_w32(s - 20, LT_CORNER_BACK); rt_w32(s - 24, last_power); }
    /* the registers as the last light's routine leaves them */
    const u32 a = e->at;
    const u8 *const p = LT_P(a);
    r[0] = 4; r[4] = a; r[5] = to; r[6] = lt_r(RT_HI(LT_SUMS) + 4); r[7] = normal;
    fr[7] = 0; fr[10] = f2u(nz); fr[11] = f2u(e->dot2);
    if (!e->lit) {
        r[1] = to + 4u; r[2] = a + 0x108u; r[3] = a + 0x70u;
        fr[0] = f2u(e->dot); fr[1] = lt_r(p + 0xF8); fr[2] = f2u(x2); fr[3] = lt_r(p + 0xFC);
        fr[4] = lt_r(p + 0x9C); fr[5] = lt_r(p + 0xA0); fr[6] = lt_r(p + 0xA4); fr[8] = f2u(nx); fr[9] = f2u(ny);
    } else {
        fr[0] = f2u(e->much);
        fr[8] = lt_r(p + 0x70); fr[9] = lt_r(p + 0x74);
        if (e->lit == 1) {
            r[1] = to + 12u; r[2] = to + 8u; r[3] = to + 4u;
            fr[1] = lt_r(p + 0x108); fr[2] = lt_r(p + 0x10C); fr[3] = lt_r(p + 0x110); fr[4] = f2u(x1); fr[5] = f2u(x2); fr[6] = f2u(x3);
        } else {
            r[1] = to + 0x1Cu; r[2] = to + 0x18u; r[3] = to + 0x14u;
            fr[1] = lt_r(p + 0x118); fr[2] = lt_r(p + 0x11C); fr[3] = lt_r(p + 0x120); fr[4] = f2u(y1); fr[5] = f2u(y2); fr[6] = f2u(y3);
            fr[7] = lt_r(p + 0x114); fr[8] = f2u(x0);
        }
    }
    c->mem_stores += stores;
    if (LIKELY(i == n)) {
        SET_T(c, 1);
        *pc = c->pr;
        return cost + 5;
    }
    /* a light of another kind: the game's own loop from here on */
    r[12] = LT_ROUTINE + 4u * i; r[13] = LT_LIGHT + 4u * i; r[14] = n - i;
    r[15] -= 16u;
    c->pr = LT_CORNER_BACK;
    SET_T(c, 0);
    c->idle_target = LT_CORNER_LOOP;
    c->idle_stores = c->mem_stores;
    c->idle_valid = 0;
    c->idle_passes = 0;
    *pc = LT_CORNER_LOOP;
    return cost;
}

#if !defined(__3DS__) && !defined(RT_TEST)
/* The check of the lights (routines.c), which write as they go and know their instructions only at the end, as rt_pieces_checked
 * (pieces.h): the library's words, the stack below r15, the lights' records, a corner's sums; every 64th time all of main RAM
 * for a byte written elsewhere. */
static s32 lt_checked(Sh4 *restrict c, const s32 left, u32 *restrict pc, s32 (*fn)(Sh4 *restrict, s32, u32 *restrict)) {
    enum { FIX = 5, N = FIX + LT_MOST, SMALL = 0x1000 };
    static Sh4 was;
    static u8 *all, keep[2][N][SMALL];
    static u32 calls;
    const u32 so = RT_OFF(c->r[15]) & ~3u, to = lt_r(RT_HI(LT_SUMS));
    RtSpan at[N];
    int n = 0;
    at[n++] = RT_SPAN(RT_HI(LT_ROUTINE), 128);
    at[n++] = RT_SPAN(RT_HI(LT_UNIT), LT_LIGHT + 128u - LT_UNIT);
    at[n++] = RT_SPAN(RT_HI(LT_VIEW), LT_WORK + 64u - LT_VIEW);
    if (so >= 128u) at[n++] = RT_SPAN(g_ram_arr + so - 128u, 128);
    if (ram_in(to, 32)) at[n++] = RT_SPAN(LT_P(to), 32);
    for (u32 i = 0; i < LT_MAX && n < N; i++) {             /* the records of the table, each once */
        const u32 a = lt_r(RT_HI(LT_TABLE) + 4u * i);
        int k = 0;
        if (!ram_in(a, LT_REC)) continue;
        while (k < n && at[k].p != (void *)LT_P(a)) k++;
        if (k == n) at[n++] = RT_SPAN(LT_P(a), LT_REC);
    }
    if (!all && !(all = (u8 *)malloc(RAM_SIZE))) { printf("lights: no memory\n"); exit(2); }
    const int whole = (calls++ & 63u) == 0;
    const u32 pc0 = *pc, entry = c->pc;
    if (whole) memcpy(all, g_ram_arr, RAM_SIZE);
    was = *c;
    for (int i = 0; i < n; i++) memcpy(keep[0][i], at[i].p, at[i].n);
    const s32 cost = fn(c, left, pc);
    int moved = 0;
    for (int i = 0; i < n; i++) {                           /* (the spans may lie over each other: all kept before any is put back) */
        memcpy(keep[1][i], at[i].p, at[i].n);
        moved |= memcmp(keep[0][i], keep[1][i], at[i].n);
    }
    for (int i = 0; i < n; i++) memcpy(at[i].p, keep[0][i], at[i].n);
    if ((whole && memcmp(all, g_ram_arr, RAM_SIZE)) || (!cost && (moved || memcmp(&was, c, sizeof was) || *pc != pc0))) {
        printf("routines MISMATCH lights %08X: %s\n", (unsigned)entry, cost ? "a byte written elsewhere" : "declined, but something changed");
        exit(3);
    }
    if (!cost) return 0;
    if (g_rt_check) rt_ref(RTN_LIGHTS, &was, entry, left, cost, at, n);
    for (int i = 0; i < n; i++) memcpy(at[i].p, keep[1][i], at[i].n);
    rt_cmp(RTN_LIGHTS, c, *pc, left - cost);
    return cost;
}
#define RT_DO_LIGHTS(fn, c, left, pc) (UNLIKELY(g_rt_check) ? lt_checked(c, left, pc, fn) : fn(c, left, pc))
#else
#define RT_DO_LIGHTS(fn, c, left, pc) fn(c, left, pc)
#endif

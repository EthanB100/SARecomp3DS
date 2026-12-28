#pragma once
/* The level's pieces that can move, made into collision triangles (game_native.h RTN_PIECES; docs/design/natives.md, "The
 * pieces that move").
 *
 * At every step the world routine 0x8C028EC2 looks which of the level's pieces lie near the players, and then, from 0x8C02907A
 * on, makes those that can move into triangles again: for a piece a node with its centre, and for every triangle of its model
 * and of the models below it a record of 64 bytes, sorted into 128 lists by the height of its centre and strung together at the
 * end. The water of the fourth Chaos and the turning floors of Windy Valley are such pieces. The game moves every point of a strip
 * by a call, copies three points from the stack for each triangle and calls for a record and for three distances: about 260
 * instructions a triangle, and most of them move words about.
 *
 * rt_pieces does all of it in one go: a strip's points two at a time, three points in registers, a record written once. The
 * same words stay behind as after the game's own code: nodes, records, both free lists, the list heads, the three words at
 * 0x8C73ED2C, the matrix stack above its top and every word of the frames below the caller's. The stack's words are not for
 * show: a fight's own code reads words there and in freed memory that it never set (docs/design/natives.md).
 *
 * What a record holds: +0 the next one of its list, +4 the one before it, +8 the centre (the points' sum times 0.33333123), +20
 * the largest squared distance of a point from it, +24, +36, +48 the points (in every other triangle of a strip the second and
 * the third exchanged), +60 the material's word.
 *
 * Before a piece begins, pc_look walks its models without writing: every pointer must lead to a part of main RAM that this
 * routine does not write, a strip may have 1,024 points at most (the game stops there with a message), and the instructions
 * it can take must be left in the slice. If a piece does not pass, the game's own code goes on from there: at the loop's head
 * 0x8C02909A, or, if it is the first one, with nothing done at all. Never in the middle of one. When the records run out in the
 * middle, the rest of the piece is left out exactly as the game leaves it out.
 *
 * The compares are made on the floats' bits, which is the same for numbers that are not negative. A strip with a point that is
 * no number (NaN or infinite) goes through pc_strip_any, with the game's own compares; with numbers alone nothing becomes
 * infinite, since the game rounds towards zero (asked at the start).
 *
 * No branch back that the idle detector is asked about lies between two of its questions without a store: after this routine
 * its next question starts it anew, whatever it holds. */
#include "core/natives/routines.h"

/* A sheet of water keeps its records and gets new heights (water.h water_make, game_native.c): its last record, or 0: made as every piece is. And
 * a piece that was made is shown to it. tests/pieces_check.c knows nothing of it. */
#ifndef PC_SHEET
#define PC_SHEET(c, obj, N, r6) 0u
#define PC_SHEET_MADE(obj, N) ((void)0)
#define PC_LEFT_NODE(node) (node)
#endif
#define PC_SHEET_COST 330       /* what a renewed one counts */

#define PC_ENTRY 0x8C02907Au    /* behind the search for the pieces: r13 their number, r15 the routine's frame */
#define PC_HEAD 0x8C02909Au     /* the loop over them */
#define PC_OUT 0x8C02918Cu      /* behind the last pop */
#define PC_MATRIX 0x8C67C580u   /* the matrix each piece starts from */
#define PC_RECS 0x8C02D540u     /* the first free record; the first free node; the last node made; 128 lists, {first, last} */
#define PC_NODES 0x8C02D544u
#define PC_MADE 0x8C02D548u
#define PC_LISTS 0x8C02D560u
#define PC_LISTS_N 128u
#define PC_LISTS_END (PC_LISTS + 8u * PC_LISTS_N)
#define PC_POOL 0x8C6BB1BCu     /* 192 nodes and 8,192 records of 64 bytes */
#define PC_POOL_RECS (PC_POOL + 192u * 64u)
#define PC_POOL_END 0x8C73E1BCu
#define PC_Z0 0x8C73ED2Cu       /* the piece's centre: its height; the largest height of a triangle; a word that stays 0 */
#define PC_BIG 0x8C73ED30u
#define PC_ZERO 0x8C73ED34u
#define PC_MAX 0x8C88F5D8u      /* the matrix stack: the depth allowed, the depth, the slot in use */
#define PC_DEPTH 0x8C88F5DCu
#define PC_SP 0x8C88F538u
#define PC_LIST_IN 0x318u       /* in the routine's frame: the pieces' flags at +24, the pieces */
#define PC_LEVELS 8u            /* models below each other */
#define PC_POINTS 1024u         /* in a strip */
#define PC_FRAME (48u + 0x3040u)        /* the conversion's: the saved registers and its own words */
#define PC_WALK 24u             /* the walk's */
#define PC_MOVER 24u            /* the points' mover's */
#define PC_THIRD 0x3EAAA64Cu
#define PC_ONE 0x3F800000u
#define PC_REACH (32768u * 12u) /* the farthest that a point's number leads from the first point */

/* any name of main RAM, 0x8C...... or 0x0C......, as an offset (other addresses: above RAM_SIZE) and as the host's address */
#define PC_OFF(a) (((a) & 0x7FFFFFFFu) - 0x0C000000u)
#define PC_AT(a) (g_ram_arr + RT_OFF(a))
static inline u32 pc_u16(const u8 *p) { u16 v; memcpy(&v, __builtin_assume_aligned(p, 2), 2); return v; }
static inline u32 pc_r(const u8 *p) { u32 v; memcpy(&v, __builtin_assume_aligned(p, 4), 4); return v; }
static inline void pc_wf(u8 *p, f32 v) { rt_w32(p, f2u(v)); }
static inline void pc_move64(void *d, const void *s) {
    memcpy(__builtin_assume_aligned(d, 4), __builtin_assume_aligned(s, 4), 64);
}

typedef struct RtPc {
    Sh4 *c;
    u8 *sp;             /* the matrix stack's slot in use, by the host's address */
    u32 mo, me;         /* the part of it that this routine may write, as offsets in main RAM */
    u32 r9, r10;        /* registers that a conversion keeps in its frame */
    u32 node, flags;    /* the piece's node, and its flags in the search's list */
    u32 rec, big;       /* the words at PC_RECS and PC_BIG during a conversion */
    u32 last, odd;      /* the last triangle's record, while its registers and stack words are owed; whether its points are exchanged */
    f32 z0;
    s32 cost, most;     /* the instructions so far; what the piece looked at can take at most */
    u32 stores, r6;
    u32 long_;          /* its longest strip */
} RtPc;

/* ---- the look ahead ---- */

/* The end of the part of main RAM that the offset o lies in and that this routine does not write; 0: in none. */
static inline u32 pc_part(const RtPc *p, u32 o) {
    if (LIKELY(o >= p->me)) return o < RAM_SIZE ? RAM_SIZE : 0;
    if (o >= PC_OFF(PC_ZERO) + 4u) return o < p->mo ? p->mo : 0;
    return o >= PC_OFF(PC_LISTS_END) && o < PC_OFF(PC_POOL) ? PC_OFF(PC_POOL) : 0;
}
static inline int pc_in(const RtPc *p, u32 o, u32 n) {
    const u32 e = pc_part(p, o);
    return e && e - o + (RT_PLANT(118) ? 4u : 0u) >= n;
}

/* A set's numbers of points, when the points lie so near to a border that one could lead over it: n strips from ip on, list the
 * points of each when they have no head. */
static __attribute__((noinline, cold)) int pc_look_points(const RtPc *p, const u32 pts, u32 ip, u32 n, const u32 list) {
    const u32 e = pc_part(p, pts);
    u32 lo = e;                                         /* the part's beginning */
    if (!e) return 0;
    lo = e == RAM_SIZE ? p->me : e == p->mo ? PC_OFF(PC_ZERO) + 4u : PC_OFF(PC_LISTS_END);
    while (n--) {
        u32 k = list;
        if (!k) { k = pc_u16(g_ram_arr + ip) & 0x7FFFu; ip += 2; }
        for (; k--; ip += 2) {
            const s32 a = (s32)pts + 12 * rt_s16(g_ram_arr + ip);
            if ((a < (s32)lo || a > (s32)e - 12) && !RT_PLANT(114)) return 0;
        }
    }
    return 1;
}

/* A model's sets: may they be made here? Adds up the most instructions they can take. */
static int pc_look_sets(RtPc *restrict p, const u8 *const m, u32 sets, const s32 room) {
    const u32 pts = PC_OFF(pc_r(m)), mats = pc_r(m + 16);
    u32 so = PC_OFF(pc_r(m + 12)), most = p->long_;
    s32 cost = p->most;
    if (((pts | so) & 3u) || !pc_in(p, so, 24u * sets) || !pc_part(p, pts)) return 0;
    const int far = pts < PC_REACH || !pc_in(p, pts - PC_REACH, 2u * PC_REACH);
    do {
        const u8 *const t = g_ram_arr + so;
        const u32 w0 = pc_u16(t);
        u32 strips = pc_u16(t + 2), ip = PC_OFF(pc_r(t + 4)), n = 0;
        cost += 35;
        so += 24;
        if (mats) {
            const u32 o = PC_OFF(mats + 20u * (w0 & 0x3FFFu));
            if ((o & 3u) || !pc_in(p, o, 20)) return 0;
        }
        if (strips) {
            const u32 e = pc_part(p, ip), ip0 = ip, all = strips;
            if (!e || (ip & 1u)) return 0;
            if (w0 & 0x8000u) {
                do {
                    if (UNLIKELY(ip + 2u > e)) return 0;
                    const u32 k = pc_u16(g_ram_arr + ip) & 0x7FFFu;
                    if (UNLIKELY(k > PC_POINTS) && !RT_PLANT(101)) return 0;
                    if (k > most) most = k;
                    n += k;
                    ip += 2u + 2u * k;
                } while (--strips);
            } else {
                const u32 k = w0 & 0x4000u ? 4 : 3;
                if (k > most) most = k;
                n = k * strips;
                ip += 2u * n;
            }
            if (UNLIKELY(ip > e + (RT_PLANT(119) ? 2u : 0u))) return 0;
            if (UNLIKELY(far) && !pc_look_points(p, pts, ip0, all, w0 & 0x8000u ? 0 : w0 & 0x4000u ? 4 : 3)) return 0;
            cost += (s32)(72u * all + (31u + 268u) * n);
        }
        if (cost > room) return 0;
    } while (--sets);
    p->most = cost;
    p->long_ = most;
    return 1;
}

/* the model at obj with all below it; from the second level on also those beside it */
static int pc_look(RtPc *restrict p, u32 obj, const u32 level, const s32 room) {
    do {
        const u32 o = PC_OFF(obj);
        if ((o & 3u) || !pc_in(p, o, 52)) return 0;
        const u8 *const q = g_ram_arr + o;
        const u32 m = PC_OFF(pc_r(q + 4));
        if ((m & 3u) || !pc_in(p, m, 36)) return 0;
        p->most += 306;
        if (p->most > room) return 0;
        const u32 sets = pc_u16(g_ram_arr + m + 20), below = pc_r(q + 44);
        if (sets && !pc_look_sets(p, g_ram_arr + m, sets, room)) return 0;
        if (below && (level == PC_LEVELS || !pc_look(p, below, level + 1u, RT_PLANT(120) ? 0x3FFFFFFF : room))) return 0;
        obj = level > 1u ? pc_r(q + 48) : 0;
    } while (obj);
    return 1;
}

/* ---- the matrix: the library's routines as the walk calls them, on the current matrix (matrix_native.c has the same) ---- */

static inline void pc_ftrv(const u32 *restrict xf, const f32 a, const f32 b, const f32 d, const f32 e, u32 *restrict out) {
    for (int i = 0; i < 4; i++) {
        const f32 r = u2f(xf[i]) * a + u2f(xf[4 + i]) * b + u2f(xf[8 + i]) * d + u2f(xf[12 + i]) * e;
        out[i] = f2u(FCANON(r));
    }
}

/* 0x8C63A744 with the vector at +8, the three turns, 0x8C63A52C with the vector at +32; w: the word that keeps each angle */
static __attribute__((noinline)) void pc_place(RtPc *restrict p, const u8 *restrict o, u8 *restrict w) {
    Sh4 *const c = p->c;
    u32 *const xf = c->xf, *const fr = c->fr;
    u32 t[4], a;
    pc_ftrv(xf, rt_f32a(o + 8), rt_f32a(o + 12), rt_f32a(o + 16), 1.0f, t);
    memcpy(&fr[4], t, 16);
    memcpy(&xf[12], t, 16);
    s32 cost = 12 + 3 * 4 + 5 + 38;
    if ((a = pc_r(o + 28)) != 0) {                      /* about z */
        const f32 s = u2f(fsca(a)), co = u2f(fsca(a + 0x4000u));
        pc_ftrv(xf, co, s, 0.0f, 0.0f, &fr[0]);
        pc_ftrv(xf, u2f(f2u(s) ^ 0x80000000u), co, 0.0f, 0.0f, &fr[4]);
        memcpy(&xf[0], &fr[0], 32);
        c->fpul = a;
        cost += 27;
    }
    if ((a = pc_r(o + 24)) != 0) {                      /* about y */
        const f32 s = u2f(fsca(a)), co = u2f(fsca(a + 0x4000u));
        pc_ftrv(xf, co, 0.0f, u2f(f2u(s) ^ 0x80000000u), 0.0f, &fr[0]);
        pc_ftrv(xf, s, 0.0f, co, 0.0f, &fr[4]);
        memcpy(&xf[0], &fr[0], 16);
        memcpy(&xf[8], &fr[4], 16);
        c->fpul = a;
        cost += 26;
    }
    if ((a = pc_r(o + 20)) != 0) {                      /* about x */
        const f32 s = u2f(fsca(a)), co = u2f(fsca(a + 0x4000u));
        pc_ftrv(xf, 0.0f, co, s, 0.0f, &fr[0]);
        pc_ftrv(xf, 0.0f, u2f(f2u(s) ^ 0x80000000u), co, 0.0f, &fr[4]);
        memcpy(&xf[4], &fr[0], 32);
        c->fpul = a;
        cost += 25;
    }
    if (!RT_PLANT(113)) rt_w32(w, a);
    const f32 sx = rt_f32a(o + 32), sy = rt_f32a(o + 36), sz = rt_f32a(o + 40);
    fr[4] = f2u(sx); fr[5] = f2u(sy); fr[6] = f2u(sz);
    for (int i = 0; i < 4; i++) {
        xf[i] = f2u(FCANON(u2f(xf[i]) * sx));
        fr[8 + i] = xf[4 + i] = f2u(FCANON(u2f(xf[4 + i]) * sy));
        fr[i] = xf[8 + i] = f2u(FCANON(u2f(xf[8 + i]) * sz));
    }
    p->cost += cost;
    p->stores += 3;
}

/* ---- a strip ----
 *
 * What GCC does not write by itself is a word of one instruction on the 3DS: three or nine floats moved as a block, a point's place
 * from the half of a word, a number shifted and held between two others. Plain C elsewhere. PC_LOAD and PC_STORE take floats that
 * PC_F has put into registers one after the other. */
#if defined(__3DS__)
#define PC_F(name, reg) register f32 name __asm__(reg)
#define PC_LOAD3(p, a, b, d, regs) \
    __asm__("vldmia %3, {" regs "}" : "=t"(a), "=t"(b), "=t"(d) : "r"(p), "m"(*(const f32(*)[3])(const void *)(p)))
#define PC_LOAD9(p, a, b, d, e, f, g, h, i, j) \
    __asm__("vldmia %9, {s0-s8}" : "=t"(a), "=t"(b), "=t"(d), "=t"(e), "=t"(f), "=t"(g), "=t"(h), "=t"(i), "=t"(j) \
            : "r"(p), "m"(*(const f32(*)[9])(const void *)(p)))
#define PC_STORE3(p, a, b, d, regs) \
    __asm__("vstmia %1, {" regs "}" : "=m"(*(f32(*)[3])(void *)(p)) : "r"(p), "t"(a), "t"(b), "t"(d))
#define PC_STORE6(p, a, b, d, e, f, g, regs) \
    __asm__("vstmia %1, {" regs "}" : "=m"(*(f32(*)[6])(void *)(p)) : "r"(p), "t"(a), "t"(b), "t"(d), "t"(e), "t"(f), "t"(g))
#define PC_STORE9(p, a, b, d, e, f, g, h, i, j) \
    __asm__("vstmia %1, {s0-s8}" : "=m"(*(f32(*)[9])(void *)(p)) \
            : "r"(p), "t"(a), "t"(b), "t"(d), "t"(e), "t"(f), "t"(g), "t"(h), "t"(i), "t"(j))
/* a record's words but its place in the list's front, its lines' flags (three bytes: it lies at 28 of 32) */
#define PC_STORE_REC(ODD, e) do { \
    u8 *t = (e) + 8; \
    rt_w32(e, old); \
    rt_w32((e) + 4, 0); \
    rt_w32((e) + 60, mat); \
    __asm__("vstmia %0!, {s9-s11}\n\tstr %2, [%0], #4\n\t" ODD : "+r"(t), "=m"(*(f32(*)[13])(void *)((e) + 8)) \
            : "r"(far), "t"(cx), "t"(cy), "t"(cz), "t"(x0), "t"(y0), "t"(z0), "t"(x1), "t"(y1), "t"(z1), "t"(x2), "t"(y2), "t"(z2)); \
} while (0)
#define PC_EVEN "vstmia %0, {s0-s8}"
#define PC_ODD "vstmia %0!, {s0-s2}\n\tvstmia %0!, {s6-s8}\n\tvstmia %0, {s3-s5}"
#if SA_FIXED_TABLES
#define PC_WATCHED MEM_FIXED_BASE(const u8 *, MEM_CODE_LINE_ADDR_3DS - (MEM_RAM_ADDR_3DS >> 5))
#else
#define PC_WATCHED ((const u8 *)((uintptr_t)g_code_line - (MEM_RAM_ADDR_3DS >> 5)))
#endif
#define PC_WATCH(w, e) rt_r32((w) + ((u32)(e) >> 5))
FORCEINLINE const u8 *pc_low(const u8 *pts, u32 w) { const u8 *a; __asm__("smlabb %0, %1, %2, %3" : "=r"(a) : "r"(w), "r"(12), "r"(pts)); return a; }
FORCEINLINE const u8 *pc_high(const u8 *pts, u32 w) { const u8 *a; __asm__("smlatb %0, %1, %2, %3" : "=r"(a) : "r"(w), "r"(12), "r"(pts)); return a; }
FORCEINLINE s32 pc_int(f32 v) { f32 t; __asm__("vcvt.s32.f32 %0, %1" : "=t"(t) : "t"(v)); return (s32)f2u(t); }    /* (v is a number) */
FORCEINLINE s32 pc_list(s32 v) { s32 i; __asm__("ssat %0, #7, %1, asr #4" : "=r"(i) : "r"(v)); return i; }
#else
#define PC_F(name, reg) f32 name
#define PC_LOAD3(p, a, b, d, regs) (a = rt_f32a(p), b = rt_f32a((p) + 4), d = rt_f32a((p) + 8))
#define PC_LOAD9(p, a, b, d, e, f, g, h, i, j) \
    (PC_LOAD3(p, a, b, d, ""), PC_LOAD3((p) + 12, e, f, g, ""), PC_LOAD3((p) + 24, h, i, j, ""))
#define PC_STORE3(p, a, b, d, regs) (pc_wf(p, a), pc_wf((p) + 4, b), pc_wf((p) + 8, d))
#define PC_STORE6(p, a, b, d, e, f, g, regs) (PC_STORE3(p, a, b, d, ""), PC_STORE3((p) + 12, e, f, g, ""))
#define PC_STORE9(p, a, b, d, e, f, g, h, i, j) (PC_STORE6(p, a, b, d, e, f, g, ""), PC_STORE3((p) + 24, h, i, j, ""))
#define PC_STORE_REC(ODD, e) do { \
    rt_w32(e, old); \
    rt_w32((e) + 4, 0); \
    PC_STORE3((e) + 8, cx, cy, cz, ""); \
    rt_w32((e) + 20, far); \
    PC_STORE3((e) + 24, x0, y0, z0, ""); \
    PC_STORE3((e) + ((ODD) ? 48 : 36), x1, y1, z1, ""); \
    PC_STORE3((e) + ((ODD) ? 36 : 48), x2, y2, z2, ""); \
    rt_w32((e) + 60, mat); \
} while (0)
#define PC_EVEN 0
#define PC_ODD (!RT_PLANT(108))
#define PC_WATCHED g_code_line
#define PC_WATCH(w, e) rt_r32((w) + ((u32)((e) - g_ram_arr) >> 5))
static inline const u8 *pc_low(const u8 *pts, u32 w) { return pts + 12 * (s32)(s16)w; }
static inline const u8 *pc_high(const u8 *pts, u32 w) { return pts + 12 * ((s32)w >> 16); }
static inline s32 pc_int(f32 v) { return (s32)ftrc_val(v); }
static inline s32 pc_list(s32 v) { v >>= 4; return v < -64 ? -64 : v > 63 ? 63 : v; }
#endif

/* The points of a strip, moved (0x8C638E0C for each): their numbers at ip, the model's points at pts, the moved ones at q; n is
 * 1 or more. Two at a time: each sum waits for its last product, and the other point's fill the gap. Whether all are numbers: with
 * a matrix of numbers a coordinate that is none makes all three of its point none, so the sum of the heights tells. (A sum or a
 * product too large does not matter: rounded towards zero, which the gate asks for, it is the largest number, never none.) */
static inline __attribute__((always_inline)) int pc_points(const u32 *restrict xf, const u8 *restrict pts, const u8 *restrict ip,
        u8 *restrict q, u32 n) {
    const f32 m0 = u2f(xf[0]), m1 = u2f(xf[1]), m2 = u2f(xf[2]), m4 = u2f(xf[4]), m5 = u2f(xf[5]), m6 = u2f(xf[6]);
    const f32 m8 = u2f(xf[8]), m9 = u2f(xf[9]), m10 = u2f(xf[10]), m12 = u2f(xf[12]), m13 = u2f(xf[13]), m14 = u2f(xf[14]);
    f32 sum = 0.0f;
#define PC_MOVED(X, Y, Z, x, y, z) \
    X = FCANON(m0 * x + m4 * y + m8 * z + m12); Y = FCANON(m1 * x + m5 * y + m9 * z + m13); Z = FCANON(m2 * x + m6 * y + m10 * z + m14)
    if (n & 1u) {
        PC_F(x, "s0"); PC_F(y, "s1"); PC_F(z, "s2");
        PC_F(X, "s6"); PC_F(Y, "s7"); PC_F(Z, "s8");
        const u8 *const a = pts + 12 * rt_s16(ip);
        PC_LOAD3(a, x, y, z, "s0-s2");
        PC_MOVED(X, Y, Z, x, y, z);
        PC_STORE3(q, X, Y, Z, "s6-s8");
        sum = Z;
        ip += 2;
        q += 12;
    }
    for (n >>= 1; n; n--) {
        const u32 w = rt_r32(ip);
        const u8 *const a = pc_low(pts, w), *const b = pc_high(pts, w);
        PC_F(x, "s0"); PC_F(y, "s1"); PC_F(z, "s2"); PC_F(x1, "s3"); PC_F(y1, "s4"); PC_F(z1, "s5");
        PC_F(X, "s6"); PC_F(Y, "s7"); PC_F(Z, "s8"); PC_F(X1, "s9"); PC_F(Y1, "s10"); PC_F(Z1, "s11");
        PC_LOAD3(a, x, y, z, "s0-s2");
        PC_LOAD3(b, x1, y1, z1, "s3-s5");
        PC_MOVED(X, Y, Z, x, y, z);
        PC_MOVED(X1, Y1, Z1, x1, y1, z1);
        PC_STORE6(q, X, Y, Z, X1, Y1, Z1, "s6-s11");
        sum += Z;
        sum += Z1;
        ip += 4;
        q += 24;
    }
#undef PC_MOVED
    return (f2u(sum) & 0x7F800000u) != 0x7F800000u;
}

/* The matrix and the piece's height are numbers */
static inline int pc_fine(const u32 *restrict xf, const f32 z0) {
    u32 bad = (f2u(z0) & 0x7F800000u) == 0x7F800000u;
    for (int i = 0; i < 16; i++) bad |= (xf[i] & 0x7F800000u) == 0x7F800000u;
    return !bad;
}

/* What the last triangle leaves behind in the registers and in the conversion's frame (B: its r15) */
static void pc_last(RtPc *restrict p, u8 *restrict B) {
    if (!p->last || RT_PLANT(112)) return;
    u32 *const fr = p->c->fr;
    const u8 *const rp = PC_AT(p->last), *const p0 = rp + 24, *const p1 = rp + (p->odd ? 48 : 36), *const p2 = rp + (p->odd ? 36 : 48);
    const f32 cx = rt_f32a(rp + 8), cy = rt_f32a(rp + 12), cz = rt_f32a(rp + 16);
    const f32 dx = FCANON(rt_f32a(p2) - cx), dy = FCANON(rt_f32a(p2 + 4) - cy), dz = FCANON(rt_f32a(p2 + 8) - cz);
    pc_wf(B, FCANON(rt_f32a(p1 + 4) - cy));
    pc_wf(B + 4, FCANON(rt_f32a(p0 + 4) - cy));
    pc_wf(B + 8, cz);
    pc_wf(B + 12, dx);
    pc_wf(B + 16, FCANON(rt_f32a(p1) - cx));
    pc_wf(B + 20, FCANON(rt_f32a(p0) - cx));
    pc_wf(B + 24, cx);
    pc_wf(B + 28, cy);
    fr[1] = f2u(dx); fr[2] = f2u(cy); fr[3] = f2u(cz); fr[5] = f2u(dy); fr[6] = f2u(dz);
    fr[0] = fr[4] = fr[7] = f2u(FCANON(dx * dx + dy * dy + dz * dz + 0.0f));
    p->c->fpul = ftrc_val(FCANON(cz - p->z0));
    p->last = 0;
}

/* The triangle of the points at q finds no record: it is left half done. made: how many of its strip have one. */
static __attribute__((noinline, cold)) void pc_full(RtPc *restrict p, u8 *restrict B, const u8 *restrict q, const u32 made) {
    u32 *const fr = p->c->fr;
    const f32 k = u2f(PC_THIRD);
    if (made) {                                         /* the newest is the first of its list (the loop does not keep it) */
        const f32 z = FCANON(FCANON(FCANON(rt_f32a(q - 4) + rt_f32a(q + 8)) + rt_f32a(q + 20)) * k);
        const s32 l = (s32)ftrc_val(FCANON(z - p->z0)) >> 4;
        p->last = pc_r(RT_HI(PC_LISTS) + 8 * ((l < -64 ? -64 : l > 63 ? 63 : l) + 64));
    }
    pc_last(p, B);
    const f32 cx = FCANON(FCANON(FCANON(rt_f32a(q) + rt_f32a(q + 12)) + rt_f32a(q + 24)) * k);
    const f32 cy = FCANON(FCANON(FCANON(rt_f32a(q + 4) + rt_f32a(q + 16)) + rt_f32a(q + 28)) * k);
    const f32 cz = FCANON(FCANON(FCANON(rt_f32a(q + 8) + rt_f32a(q + 20)) + rt_f32a(q + 32)) * k);
    rt_w32(B, pc_r(q + 16));
    rt_w32(B + 4, pc_r(q + 4));
    pc_wf(B + 8, cz);
    rt_w32(B + 12, pc_r(q + 24));
    rt_w32(B + 16, pc_r(q + 12));
    rt_w32(B + 20, pc_r(q));
    pc_wf(B + 24, cx);
    pc_wf(B + 28, cy);
    fr[0] = f2u(cy); fr[1] = pc_r(q + 24); fr[2] = f2u(cz); fr[3] = f2u(p->z0); fr[4] = f2u(FCANON(cz - p->z0));
    p->c->fpul = ftrc_val(u2f(fr[4]));
    const s32 v = (s32)p->c->fpul >> 4;
    p->cost += 59 + 21 + 3 + 2 + 2 + (v < -64 || v > 63);
    p->stores += 8;
}

/* a line of code under a new record: as the game's stores would tell */
static __attribute__((noinline, cold)) void pc_code(u32 rec) { mem_code_write_range(RT_OFF(rec), 64); }

/* The triangles of a strip whose points are at q, n of them (one or more), the first exchanged when odd: how many of them found
 * a record. With the game's own compares, for points that are no numbers. */
static __attribute__((noinline, cold)) u32 pc_strip_any(RtPc *restrict p, const u8 *restrict q, const u32 n, u32 odd, const u32 mat) {
    const f32 k = u2f(PC_THIRD);
    u32 i, var = 0;
    for (i = 0; i < n; i++, q += 12, odd ^= 1u) {
        const u32 rec = p->rec;
        u8 *const rp = PC_AT(rec);
        const u32 next = pc_r(rp);
        if (!next) break;
        const f32 x0 = rt_f32a(q), y0 = rt_f32a(q + 4), z0 = rt_f32a(q + 8), x1 = rt_f32a(q + 12), y1 = rt_f32a(q + 16);
        const f32 z1 = rt_f32a(q + 20), x2 = rt_f32a(q + 24), y2 = rt_f32a(q + 28), z2 = rt_f32a(q + 32);
        const f32 cx = FCANON(FCANON(FCANON(x0 + x1) + x2) * k), cy = FCANON(FCANON(FCANON(y0 + y1) + y2) * k);
        const f32 cz = FCANON(FCANON(FCANON(z0 + z1) + z2) * k);
        s32 v = (s32)ftrc_val(FCANON(cz - p->z0)) >> 4;
        if (v < -64) { v = -64; var++; }
        if (v > 63) { v = 63; var++; }
        u8 *const L = RT_HI(PC_LISTS) + 8 * (v + 64);
        const u32 old = pc_r(L);
        if (UNLIKELY(g_code_line[RT_OFF(rec) >> 5] | g_code_line[(RT_OFF(rec) + 35u) >> 5] | g_code_line[(RT_OFF(rec) + 63u) >> 5]))
            pc_code(rec);
        p->rec = next;
        rt_w32(rp, old);
        rt_w32((old ? PC_AT(old) : L) + 4, rec);
        rt_w32(L, rec);
        rt_w32(rp + 4, 0);
        var += old != 0;
        f32 a = fabsf(FCANON(z1 - z0));
        const f32 b = fabsf(FCANON(z2 - z1)), d = fabsf(FCANON(z0 - z2));
        if (b > a) { a = b; var++; }
        if (d > a) { a = d; var++; }
        if (a > u2f(p->big)) { p->big = f2u(a); var++; p->stores++; }
        const f32 e0x = FCANON(x0 - cx), e0y = FCANON(y0 - cy), e0z = FCANON(z0 - cz);
        const f32 e1x = FCANON(x1 - cx), e1y = FCANON(y1 - cy), e1z = FCANON(z1 - cz);
        const f32 e2x = FCANON(x2 - cx), e2y = FCANON(y2 - cy), e2z = FCANON(z2 - cz);
        f32 far = FCANON(e0x * e0x + e0y * e0y + e0z * e0z + 0.0f);
        const f32 far1 = FCANON(e1x * e1x + e1y * e1y + e1z * e1z + 0.0f), far2 = FCANON(e2x * e2x + e2y * e2y + e2z * e2z + 0.0f);
        if (far1 > far) { far = far1; var++; }
        if (far2 > far) { far = far2; var++; }
        pc_wf(rp + 8, cx);
        pc_wf(rp + 12, cy);
        pc_wf(rp + 16, cz);
        pc_wf(rp + 20, far);
        memcpy(rp + 24, q, 12);
        memcpy(rp + (odd ? 48 : 36), q + 12, 12);
        memcpy(rp + (odd ? 36 : 48), q + 24, 12);
        rt_w32(rp + 60, mat);
        p->last = rec;
        p->odd = odd;
    }
    p->cost += (s32)var;
    return i;
}

/* The same for numbers. One triangle of the points at q, with the record rec at the host's address e; next, to: the record after it.
 * a: the difference in height between its first two points, b: between the last two, which are the next triangle's first two; as
 * bits, and compared without their sign, one place to the left. At the end the next record's three lines are asked for:
 * it is written a triangle later. */
#define PC_TRI(ODD, rec, e, a, next, to, b) do { \
    PC_F(x0, "s0"); PC_F(y0, "s1"); PC_F(z0, "s2"); PC_F(x1, "s3"); PC_F(y1, "s4"); PC_F(z1, "s5"); \
    PC_F(x2, "s6"); PC_F(y2, "s7"); PC_F(z2, "s8"); PC_F(cx, "s9"); PC_F(cy, "s10"); PC_F(cz, "s11"); \
    PC_LOAD9(q, x0, y0, z0, x1, y1, z1, x2, y2, z2); \
    next = pc_r(e); \
    cx = (x0 + x1 + x2) * third; cy = (y0 + y1 + y2) * third; cz = (z0 + z1 + z2) * third; \
    if (RT_PLANT(105)) cy = u2f(f2u(cy) + 1u); \
    const s32 key = pc_int(cz - base); \
    s32 list = pc_list(key); \
    b = f2u(z2 - z1); \
    const u32 d = f2u(z0 - z2); \
    const f32 e0x = x0 - cx, e0y = y0 - cy, e0z = z0 - cz, e1x = x1 - cx, e1y = y1 - cy, e1z = z1 - cz; \
    const f32 e2x = x2 - cx, e2y = y2 - cy, e2z = z2 - cz; \
    const u32 far1 = f2u(e1x * e1x + e1y * e1y + e1z * e1z), far2 = f2u(e2x * e2x + e2y * e2y + e2z * e2z); \
    u32 far = f2u(e0x * e0x + e0y * e0y + e0z * e0z), high = a << 1; \
    if (UNLIKELY(!next) && !RT_PLANT(106)) goto none; \
    if (list != key >> 4) var++; \
    if ((RT_PLANT(110) && list == -64) || (RT_PLANT(111) && list == 63)) list += list < 0 ? 1 : -1; \
    if (b << 1 > high) { high = b << 1; var++; } \
    if (d << 1 > high) { high = d << 1; var++; } \
    if (high > big) { big = high; var += 0x10000u; } \
    if (far1 > far || (RT_PLANT(107) && far1 == far)) { far = far1; var++; } \
    if (far2 > far) { far = far2; var++; } \
    u8 *const L = mid + 8 * list, *back = L; \
    const u32 old = pc_r(L); \
    if (old) { back = PC_AT(old); var++; } \
    if (UNLIKELY(PC_WATCH(watch, e) << 8)) pc_code(rec); \
    rt_w32(back + 4, rec); \
    rt_w32(L, RT_PLANT(109) && old ? old : rec); \
    PC_STORE_REC(ODD, e); \
    to = PC_AT(next); \
    __builtin_prefetch(to); __builtin_prefetch(to + 4); __builtin_prefetch(to + 36); \
    q += 12; \
} while (0)

static __attribute__((noinline)) u32 pc_strip(RtPc *p, const u8 *restrict q, const u32 n, const u32 odd, const u32 mat) {
    RtPc *volatile const kept = p;                          /* (no register for it in the loop) */
    const f32 third = u2f(PC_THIRD), base = p->z0;
    u8 *const mid = RT_HI(PC_LISTS) + 8u * 64u;
    const u8 *const watch = PC_WATCHED;
    u32 rec0 = 0, rec1 = 0, a0 = 0, a1 = 0, var = 0, big = p->big << 1, left = n;
    u8 *e0 = NULL, *e1 = NULL;
    const u32 a = f2u(rt_f32a(q + 20) - rt_f32a(q + 8));
    if (odd) {
        rec1 = p->rec; e1 = PC_AT(rec1); a1 = a;
        goto second;
    }
    rec0 = p->rec; e0 = PC_AT(rec0); a0 = a;
    for (;;) {
        PC_TRI(PC_EVEN, rec0, e0, a0, rec1, e1, a1);
        if (!--left) break;
    second:
        PC_TRI(PC_ODD, rec1, e1, a1, rec0, e0, a0);
        if (!--left) break;
    }
none:                                                       /* (no record for this one: its rec is the one that stays) */
    p = kept;
    const u32 made = n - left, next = (made + odd) & 1u;    /* whose turn it is */
    p->rec = next ? rec1 : rec0;
    if (made) { p->last = next ? rec0 : rec1; p->odd = !next; } /* (with no record left the last one is lost: pc_full) */
    p->big = big >> 1;
    p->cost += (s32)((var & 0xFFFFu) + (var >> 16));        /* (below 8 each of 1,022 triangles) */
    p->stores += var >> 16;
    return made;
}

/* ---- a model's sets (0x8C0287A0); s: r15 at the call. 0: the records ran out ---- */
static __attribute__((noinline)) int pc_sets(RtPc *restrict p, const u32 obj, const u32 s) {
    /* by a set's kind (three points, four, strips, strips): the instructions of a set and of a strip */
    static const u8 k_set[4] = {27, 29, 30, 33}, k_strip[4] = {45, 48, 66, 69};
    Sh4 *const c = p->c;
    u8 *const w = RT_HI(s), *const B = w - PC_FRAME;
    const u32 model = pc_r(PC_AT(obj) + 4), at = s - PC_FRAME + 64u;    /* (the moved points) */
    const u8 *const m = PC_AT(model), *const pts = PC_AT(pc_r(m));
    const u32 mats = pc_r(m + 16);
    u32 sets = pc_u16(m + 20), set = pc_r(m + 12);
    u32 all = 0, tris = 0, odds = 0, stores = 15, last = obj, before = 0, count = p->flags;
    s32 cost = 27 + 3 + 1 + 15;
    int ok = 1;
    const int fine = pc_fine(c->xf, p->z0);

    rt_w32(w - 4, obj);
    rt_w32(w - 8, 0);
    rt_w32(w - 12, p->flags);
    rt_w32(w - 16, p->node);
    rt_w32(w - 20, p->r10);
    rt_w32(w - 24, p->r9);
    rt_w32(w - 28, PC_BIG);
    rt_w32(w - 32, c->fr[15]);
    rt_w32(w - 36, c->fr[14]);
    rt_w32(w - 40, c->fr[13]);
    rt_w32(w - 44, c->fr[12]);
    rt_w32(w - 48, 0x8C028B78u);
    rt_w32(B + 36, obj);
    rt_w32(B + 60, model);
    p->rec = pc_r(RT_HI(PC_RECS));
    p->big = pc_r(RT_HI(PC_BIG));
    p->last = 0;
    p->r6 = p->node;

    for (; sets; sets--, set += 24u) {
        const u8 *const t = PC_AT(set);
        const u32 w0 = pc_u16(t), kind = w0 >> 14, each = k_strip[kind], ip0 = pc_r(t + 4);
        const u32 mat = mats && !RT_PLANT(102) ? pc_r(PC_AT(mats + 20u * (w0 & 0x3FFFu)) + 16) : 0;
        const u8 *const q0 = PC_AT(ip0), *ip = q0;
        u32 strips = pc_u16(t + 2), n = kind & 1u ? 4 : 3, turn = 0;
        const u32 per = kind & 2u ? 10 : 8;                 /* a strip's stores */
        cost += k_set[kind];
        stores += kind & 2u ? 4 : 5;
        rt_w32(B + 48, w0 & 0xC000u);
        if (!(kind & 2u)) rt_w32(B + 52, n);
        if (strips) {
            cost += (s32)(each * strips) - 2;
            stores += per * strips;
        } else cost += 2;
        for (; strips; strips--) {
            if (kind & 2u) {
                n = pc_u16(ip);
                ip += 2;
                turn = n >> 15;
                n &= 0x7FFFu;
                cost += (s32)turn;
                rt_w32(B + 52, n);
            }
            rt_w32(B - 4, last);
            rt_w32(B - 8, before);
            rt_w32(B - 12, count);
            rt_w32(B - 16, 0x8C02CF68u);
            rt_w32(B - 20, set);
            rt_w32(B - 24, 0x8C02883Eu);
            rt_w32(B + 44, turn);
            before = at;
            count = 0;
            if (!n) { cost += 2; continue; }
            const int num = (pc_points(c->xf, pts, ip, B + 64, n) && fine) || RT_PLANT(115);
            ip += 2u * n;
            p->r6 = at + 12u * (n - 1u);
            all += n;
            if (n < 3u) {                                   /* no triangle: the point's registers stay */
                const u8 *const a = pts + 12 * rt_s16(ip - 2);
                pc_last(p, B);
                pc_ftrv(c->xf, rt_f32a(a), rt_f32a(a + 4), rt_f32a(a + 8), 1.0f, &c->fr[0]);
                cost += 2;
                continue;
            }
            count = LIKELY(num) ? pc_strip(p, B + 64, n - 2u, turn, mat) : pc_strip_any(p, B + 64, n - 2u, turn, mat);
            before = at + 12u * count;
            tris += count;
            odds += (count + turn) >> 1;
            if (count) last = p->last;
            if (UNLIKELY(count < n - 2u)) {                 /* the records ran out */
                pc_full(p, B, B + 64 + 12u * count, count);
                cost -= 3 + 1 + 5 + 4 + (s32)(each * (strips - 1u));    /* what the game leaves out of the above */
                stores -= 2u + per * (strips - 1u);
                ok = 0;
                break;
            }
            cost -= 2;
        }
        rt_w32(B + 32, strips);
        rt_w32(B + 56, ip0 + (u32)(ip - q0));
        if (!ok) break;
    }
    pc_last(p, B);
    rt_w32(B + 40, sets);
    rt_w32(RT_HI(PC_RECS), p->rec);
    rt_w32(RT_HI(PC_BIG), p->big);
    p->cost += cost + (s32)(31u * all + (mats ? 261u : 251u) * tris - odds);
    p->stores += stores + 4u * all + 32u * tris;
    return ok;
}

/* ---- the models below each other (0x8C028B00) ---- */

static inline void pc_push(RtPc *restrict p) {              /* the current matrix twice: 0x8C639BB0 with r4 = 0 */
    pc_move64(p->sp, p->c->xf);
    p->sp += 64;
    pc_move64(p->sp, p->c->xf);
}
static inline void pc_pop(RtPc *restrict p) {
    p->sp -= 64;
    pc_move64(p->c->xf, p->sp);
}

/* the model at obj; s: r15 at the call, k: the four registers that the walk saves there, pr. The next one beside it, or 0. */
static u32 pc_walk(RtPc *restrict p, const u32 obj, const u32 s, const u32 r14, const u32 r13, const u32 r12, const u32 r11, const u32 pr) {
    u8 *const w = RT_HI(s);
    const u8 *const o = PC_AT(obj);
    rt_w32(w - 4, r14);
    rt_w32(w - 8, r13);
    rt_w32(w - 12, r12);
    rt_w32(w - 16, r11);
    rt_w32(w - 20, pr);
    pc_push(p);
    pc_place(p, o, w - PC_WALK);
    p->cost += 12 + 44 + 5 + 3 + 4 + 2 + 3 + 26 + 7;
    p->stores += 5u + 38u + 2u;
    for (u32 b = pc_r(o + 44); b;) {
        b = pc_walk(p, b, s - PC_WALK, obj, b, p->flags, p->node, 0x8C028B6Au);
        p->cost += 7;
    }
    const int ok = pc_sets(p, obj, s - PC_WALK);
    pc_pop(p);
    p->cost += ok ? 1 : 2;
    return ok ? pc_r(o + 48) : 0;
}

/* ---- a piece ---- */

/* 0x8C02D00E: the lists of the piece strung together. Gives their end. */
static u32 pc_string(RtPc *restrict p, u8 *restrict node) {
    const u8 *L = RT_HI(PC_LISTS), *const end = L + 8u * PC_LISTS_N;
    u32 tail = 0, k = 0;
    do {
        const u32 head = pc_r(L);
        if (head) {
            if (!k++) rt_w32(node + 16, head);
            else {
                rt_w32(PC_AT(tail), head);
                if (!RT_PLANT(116)) rt_w32(PC_AT(head) + 4, tail);
            }
            tail = pc_r(L + 4);
        }
        L += 8;
    } while (L != end);
    rt_w32(node + 20, tail);
    p->cost += k ? 774 + 3 * (s32)k : 776;
    p->stores += k ? 2u * k : 1u;
    return tail;
}

/* The words on the stack that pc_walk leaves for a model with none below it and no turn, when its triangles are not made again (water.c): the walk's
 * registers, the conversion's. What lies below those, 12 KB of moved points, is not there: nobody reads so deep (water.c WA_KEPT). */
static inline void pc_left(const RtPc *restrict p, const u32 obj, const u32 S, const u32 r14, const u32 r12) {
    const u32 *const fr = p->c->fr;
    const u32 w[(48u + PC_WALK) / 4u] = {0x8C028B78u, fr[12], fr[13], fr[14], fr[15], PC_BIG, p->r9, p->r10, p->node, p->flags, 0, obj,
                                         0, 0x8C029168u, obj, r12, PC_LEFT_NODE(p->node), r14};
    memcpy(__builtin_assume_aligned(RT_HI(S) - sizeof w, 4), w, sizeof w);
}

/* The piece whose flags and model lie at in and in + 0x318 - 24 (host addresses in the routine's frame); its node is there. */
static u32 pc_piece(RtPc *restrict p, const u32 S, const u8 *restrict in, const u32 r14, const u32 r12) {
    Sh4 *const c = p->c;
    u8 *const st = RT_HI(S);
    const u32 obj = pc_r(in + PC_LIST_IN - 24u), node = pc_r(RT_HI(PC_NODES)), made = pc_r(RT_HI(PC_MADE));
    const u8 *const o = PC_AT(obj);
    u8 *const N = PC_AT(node);
    p->node = node;
    rt_w32(RT_HI(PC_NODES), pc_r(N));
    rt_w32(N, made);
    if (made) rt_w32(PC_AT(made) + 4, node);
    rt_w32(RT_HI(PC_MADE), node);
    rt_w32(N + 4, 0u - PC_MADE);
    memset(RT_HI(PC_LISTS), 0, 8u * PC_LISTS_N);

    pc_move64(p->sp, c->xf);                                /* the push with a matrix */
    p->sp += 64;
    memcpy(c->xf, RT_HI(PC_MATRIX), 64);
    pc_place(p, o, st);
    {                                                       /* the centre */
        const u8 *const m = PC_AT(pc_r(o + 4)) + 24;
        pc_ftrv(c->xf, rt_f32a(m), rt_f32a(m + 4), rt_f32a(m + 8), 1.0f, &c->fr[0]);
        for (u32 i = 0; i < 3u; i++) {
            rt_w32(st + 12 + 4 * i, c->fr[i]);
            rt_w32(N + 48 + 4 * i, c->fr[i]);
        }
        rt_w32(RT_HI(PC_Z0), c->fr[2]);
        p->z0 = u2f(c->fr[2]);
    }
    pc_pop(p);
    rt_w32(RT_HI(PC_BIG), c->fr[15]);
    rt_w32(RT_HI(PC_ZERO), c->fr[15]);
    p->flags = pc_r(in);
    rt_w32(N + 8, obj);
    rt_w32(N + 12, p->flags);
    rt_w32(N + 16, 0);
    rt_w32(N + 24, r14);
    rt_w32(N + 28, 0);
    rt_w32(N + 36, r14);
    p->r9 += 4;
    p->r10 += 4;
    p->cost += 3 + 15 + (made != 0) + 3 + 645 + 3 + 40 + 6 + 22 + 12 + 19 + 26 + 18 + 3 + 12;
    p->stores += 4u + (made != 0) + 256u + 20u + 3u + 3u + 1u + 3u + 2u + 2u + 6u + 2u + 1u;
    u32 tail = PC_SHEET(c, obj, N, &p->r6);
    const int made_new = !tail;
    if (LIKELY(made_new)) {
        pc_walk(p, obj, S, r14, node, r12, obj, 0x8C029168u);
        tail = pc_string(p, N);
    } else {
        pc_move64(p->sp + 64, c->xf);                       /* the place that the walk's push leaves */
        pc_left(p, obj, S, r14, r12);
        p->cost += PC_SHEET_COST;
    }
    rt_w32(N + 40, pc_r(RT_HI(PC_BIG)));
    rt_w32(N + 44, pc_r(RT_HI(PC_ZERO)));
    if (LIKELY(made_new)) PC_SHEET_MADE(obj, N);
    c->fr[3] = pc_r(RT_HI(PC_ZERO));
    return tail;
}

/* *pc: 0x8C02907A. */
static s32 rt_pieces(Sh4 *restrict c, const s32 left, u32 *restrict pc) {
    u32 *const r = c->r;
    const u32 S = r[15], n = r[13], low = S - (PC_LEVELS + 1u) * PC_WALK - PC_FRAME - PC_MOVER;
    const u32 sp = pc_r(RT_HI(PC_SP)), depth = pc_r(RT_HI(PC_DEPTH)), slots = PC_LEVELS + 3u;
    if (n - 1u >= 192u) return 0;                           /* (none: most levels, most steps) */
    /* the stack: below everything that is written here and looked at (the game's ends at 0x8C010000) */
    if (UNLIKELY((low & 0xFFFE0003u) != 0x8C000000u && !RT_PLANT(117)) ||
        UNLIKELY((c->fpscr & (FPSCR_PR | FPSCR_SZ | FPSCR_RM)) != 1u) ||
        UNLIKELY((s32)depth < 1) || UNLIKELY((s32)(depth + slots) > (s32)pc_r(RT_HI(PC_MAX)))) return 0;
    RtPc p;
    p.c = c;
    p.mo = PC_OFF(sp);
    p.me = p.mo + 64u * slots;
    if ((sp & 3u) || p.mo < PC_OFF(PC_ZERO) + 4u || p.mo > RAM_SIZE - 64u * slots) return 0;
    if (UNLIKELY(!ram_unwatched(p.mo, 64u * slots) || !ram_unwatched(RT_OFF(PC_RECS), PC_LISTS_END - PC_RECS) ||
                 g_code_line[RT_OFF(PC_Z0) >> 5] || g_code_line[RT_OFF(PC_ZERO) >> 5] || g_code_line[RT_OFF(PC_SP) >> 5] ||
                 g_code_line[RT_OFF(PC_DEPTH) >> 5] || !ram_unwatched(RT_OFF(S), 24)) && !RT_PLANT(103)) return 0;
    p.sp = PC_AT(sp);
    p.cost = 14 + 40 + 2;
    p.stores = 22;
    p.r9 = S + 24u;
    p.r10 = S + PC_LIST_IN;
    u32 k = 0, tail = 0, obj = 0;
    do {
        /* the piece is looked at first; nothing is written before the first one has passed */
        const u32 node = pc_r(RT_HI(PC_NODES)), made = pc_r(RT_HI(PC_MADE)), rec = pc_r(RT_HI(PC_RECS));
        const u8 *const in = RT_HI(p.r9);
        const s32 rest = left - p.cost, room = (rest < 0x400000 ? rest : 0x400000) - 29;    /* (so that p.most cannot run over) */
        const u32 h = PC_OFF(node), g = PC_OFF(made), f = PC_OFF(rec);
        p.most = 2200;
        p.long_ = 0;
        if (h - PC_OFF(PC_POOL) > 191u * 64u || (h & 3u) || (!pc_r(PC_AT(node)) && !RT_PLANT(104)) ||
            (made && (g - PC_OFF(PC_POOL) > 191u * 64u || (g & 3u) || (g_code_line[(g + 4u) >> 5] && !RT_PLANT(103)))) ||
            f - PC_OFF(PC_POOL_RECS) > 8191u * 64u || (f & 3u) || p.most > room ||
            !pc_look(&p, pc_r(in + PC_LIST_IN - 24u), 1, room) || !ram_unwatched(h, 64)) break;
        /* the stack: the frames, and as much of the points' place as the longest strip fills */
        const u32 b = RT_OFF(low);
        if (UNLIKELY(!ram_unwatched(b, (PC_LEVELS * PC_WALK) + PC_MOVER + 64u + 12u * p.long_) ||
                     !ram_unwatched(RT_OFF(S) - (PC_LEVELS + 1u) * PC_WALK - 48u, (PC_LEVELS + 1u) * PC_WALK + 48u)) && !RT_PLANT(103)) break;
        if (!k) {
            pc_move64(p.sp, c->xf);
            p.sp += 64;
            memcpy(c->xf, RT_HI(PC_MATRIX), 64);
            rt_w32(RT_HI(S) + 8, PC_MATRIX);
            c->fr[15] = 0;
        }
        obj = pc_r(in + PC_LIST_IN - 24u);
        tail = pc_piece(&p, S, in, r[14], r[12]);
        rt_w32(RT_HI(S) + 4, n - ++k);
    } while (k < n);
    if (!k) return 0;
    c->mem_stores += p.stores;
    r[6] = p.r6;
    r[7] = 0;
    r[8] = PC_BIG;
    r[9] = p.r9;
    r[10] = p.r10;
    r[11] = obj;
    r[13] = p.node;
    SET_T(c, 1);
    if (UNLIKELY(k < n)) {                                  /* the next piece is the game's */
        rt_w32(RT_HI(PC_SP), sp + 64u);
        rt_w32(RT_HI(PC_DEPTH), depth + 1u);
        r[0] = 44; r[1] = PC_LISTS_END; r[2] = n - k; r[3] = PC_ZERO; r[4] = p.node; r[5] = tail;
        c->pr = 0x8C02916Eu;
        c->idle_target = PC_HEAD;
        c->idle_stores = c->mem_stores;
        c->idle_valid = 0;
        c->idle_passes = 0;
        *pc = PC_HEAD;
        return p.cost;
    }
    pc_pop(&p);
    r[0] = 1; r[1] = sp + 64u; r[2] = 1; r[3] = depth; r[4] = 64; r[5] = PC_SP;
    c->pr = PC_OUT;
    c->mem_stores += 2u;
    *pc = PC_OUT;
    return p.cost + 29;
}

#if !defined(__3DS__) && !defined(RT_TEST)
/* The check of rt_pieces, which writes as it goes and knows its instructions only at the end, as rt_pairs_checked (routines.h):
 * both pools with the three words behind them, the lists, 16 KB of stack, the matrix stack with its two words; every 64th time
 * all of main RAM for a byte written elsewhere. */
static s32 rt_pieces_checked(Sh4 *restrict c, const s32 left, u32 *restrict pc) {
    enum { N = 6, WORDS = 0x4000 };
    static Sh4 was;
    static u8 *all, *keep[2][N];
    static u32 calls;
    const u32 S = c->r[15], sp = pc_r(RT_HI(PC_SP));
    if ((S & 0xFFF00003u) != 0x8C000000u || RT_OFF(S) < WORDS || PC_OFF(sp) > RAM_SIZE - 0x2000u) return rt_pieces(c, left, pc);
    const RtSpan at[N] = {RT_SPAN(RT_HI(PC_POOL), PC_ZERO + 4u - PC_POOL), RT_SPAN(RT_HI(PC_RECS), PC_LISTS_END - PC_RECS),
                          RT_SPAN(RT_HI(S) - WORDS, WORDS + 24u), RT_SPAN(PC_AT(sp), 0x2000), RT_SPAN(RT_HI(PC_SP), 4),
                          RT_SPAN(RT_HI(PC_DEPTH), 4)};
    if (!all) {
        all = (u8 *)malloc(RAM_SIZE);
        for (int k = 0; k < 2; k++)
            for (int i = 0; i < N; i++) if (!(keep[k][i] = (u8 *)malloc(at[i].n))) all = NULL;
        if (!all) { printf("rt_pieces: no memory\n"); exit(2); }
    }
    const int whole = (calls++ & 63u) == 0;
    const u32 pc0 = *pc;
    if (whole) memcpy(all, g_ram_arr, RAM_SIZE);
    was = *c;
    for (int i = 0; i < N; i++) memcpy(keep[0][i], at[i].p, at[i].n);
    const s32 cost = rt_pieces(c, left, pc);
    int moved = 0;
    for (int i = 0; i < N; i++) {
        memcpy(keep[1][i], at[i].p, at[i].n);
        moved |= memcmp(keep[0][i], keep[1][i], at[i].n);
        memcpy(at[i].p, keep[0][i], at[i].n);
    }
    if ((whole && memcmp(all, g_ram_arr, RAM_SIZE)) || (!cost && (moved || memcmp(&was, c, sizeof was) || *pc != pc0))) {
        printf("routines MISMATCH pieces 8C02907A: %s\n", cost ? "a byte written elsewhere" : "declined, but something changed");
        exit(3);
    }
    if (!cost) return 0;
    RT_REF(RTN_PIECES, &was, pc0, left, cost, at[0], at[1], at[2], at[3], at[4], at[5]);
    for (int i = 0; i < N; i++) memcpy(at[i].p, keep[1][i], at[i].n);
    rt_cmp(RTN_PIECES, c, *pc, left - cost);
    return cost;
}
#define RT_DO_PIECES(c, left, pc) (UNLIKELY(g_rt_check) ? rt_pieces_checked(c, left, pc) : rt_pieces(c, left, pc))
#else
#define RT_DO_PIECES(c, left, pc) rt_pieces(c, left, pc)
#endif

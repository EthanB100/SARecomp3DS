/* A sheet of water as one thing: see water.h. */
#include "core/natives/water.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/game/sa_vars.h"
#include "core/keymix.h"
#include "core/natives/game_native2.h"
#include "core/natives/native_common.h"
#include "core/natives/ninja_native.h" /* recomp_code_ok, g_native_enabled */

int g_water;
WaterStats g_water_stats;
#ifndef __3DS__
int g_wa_plant;
void (*g_wa_watch)(Sh4 *c, u32 at, int what);
#endif

int water_say(char *line, u32 size) {
    const WaterStats *const s = &g_water_stats;
    if (!g_water && !s->made && !water_answers(s)) return 0;    /* (a mixed run may end with it off) */
    return snprintf(line, size, "water: key %d, flights %u, over a model %u, sheets renewed %u, near lists %u, six ways %u, heights %u,"
                    " left to the game %u, sheets learned %u, given up %u, made whole %u", g_water, (unsigned)s->flight, (unsigned)s->over,
                    (unsigned)s->made, (unsigned)s->near, (unsigned)s->ways, (unsigned)s->heights, (unsigned)s->declined,
                    (unsigned)s->learned, (unsigned)s->dropped, (unsigned)s->settled);
}

#if WATER_BUILT
/* ---- the game's words ---- */
#define WA_RECS 0x8C02D540u     /* the first free record */
#define WA_NODES 0x8C02D548u    /* the last node made: +0 the one before it, +8 the piece's model, +12 its flags, +16 its first
                                 * record, +20 the last, +28 the place of its first hit in the near list, +36 their number, +40 the
                                 * largest height of a triangle, +48 the centre */
#define WA_ANY 0x8C02D54Cu      /* what 0x8C02D2E0 gives back */
#define WA_POOL 0x8C6BB1BCu     /* 192 nodes and 8,192 records of 64 bytes: +0 the next, +4 the one before, +8 the middle, +20 the
                                 * radius squared, +24, +36, +48 the corners, +60 the material's word */
#define WA_POOL_RECS (WA_POOL + 192u * 64u)
#define WA_HITS 0x8C73E1BCu     /* the near list: how many, then the records */
#define WA_HITS_MAX 96u
#define WA_HITS_FULL 0x8C752B1Cu /* s8: at 0 or above the game says so with a message */
#define WA_LISTED 0x8C754E30u   /* s16: the pieces near, behind it 12 bytes each: +4 the model */
#define WA_BIG 0x8C73ED30u      /* the making's largest height of a triangle */
#define WA_MAX 0x8C88F5D8u      /* the matrix stack: the depth allowed, the depth, the slot in use */
#define WA_DEPTH 0x8C88F5DCu
#define WA_SP 0x8C88F538u
#define WA_REACHES 0x8C112398u  /* the pieces' reaches squared, a word for each of three sizes */
#define WA_UNIT 0x8C67C580u     /* the matrix that each piece starts from */
#define WA_THIRD 0x3EAAA64Cu
#define WA_ONE 0x3F800000u
#define WA_MOVES 0x08000000u    /* a piece's flags: made again in every step */
#define WA_CASINO 9             /* the level that stays as it is: no table is made there and no flight answered */

#define WA_OFF(a) ((a) & (RAM_SIZE - 1u))
#define WA_P(a) (g_ram_arr + WA_OFF(a))
static inline u32 wa_r(const u8 *p) { u32 v; memcpy(&v, __builtin_assume_aligned(p, 4), 4); return v; }
static inline u32 wa_r16(const u8 *p) { u16 v; memcpy(&v, __builtin_assume_aligned(p, 2), 2); return v; }
static inline f32 wa_f(const u8 *p) { f32 v; memcpy(&v, __builtin_assume_aligned(p, 4), 4); return v; }
static inline void wa_w(u8 *p, u32 v) { memcpy(__builtin_assume_aligned(p, 4), &v, 4); }
static inline void wa_wf(u8 *p, f32 v) { memcpy(__builtin_assume_aligned(p, 4), &v, 4); }
static inline int wa_casino(void) { return wa_r16(WA_P(SA_V_LEVEL)) == WA_CASINO && !WA_PLANT(16); }
static inline int wa_num(u32 v) { return (v & 0x7F800000u) != 0x7F800000u; }
/* n bytes at a, on four bytes and in main RAM */
static inline int wa_in(u32 a, u32 n) { return !(a & 3u) && ram_in(a, n); }
/* and plain to write */
static inline int wa_open(u32 a, u32 n) { return wa_in(a, n) && ram_unwatched(WA_OFF(a), n); }
/* a number as an integer that is ordered as the numbers are */
static inline s32 wa_key(f32 v) { const s32 i = (s32)f2u(v + 0.0f); return i ^ ((i >> 31) & 0x7FFFFFFF); }
static inline s32 wa_floor(f32 v) { const s32 i = (s32)v; return i - (v < (f32)i); }

/* ---- the tables ---- */
#define WA_TABS 10
#define WA_TRIS 384u            /* a piece's triangles at most */
#define WA_POINTS_AT (24u + 48u + 0x3040u - 64u) /* a making moves the points of a strip to this far below its r15 (pieces.h PC_WALK, PC_FRAME) */
#define WA_FEW 48u              /* a sheet has at least so many */
#define WA_POINTS 256u
#define WA_DEEP_POINTS 512u     /* a model with more of them would reach above WA_KEPT */
#define WA_ARENA (192u << 10)
#define WA_FAR 32000.0f         /* no coordinate beyond it: the boxes are 16 bit */
enum { WA_NONE, WA_SHEET, WA_STILL, WA_PLAIN };  /* (WA_PLAIN: a piece that stands still and that no table is made for) */

typedef struct WaMid { f32 x, y, z, r2; } WaMid;            /* a record's middle and radius */
typedef struct WaBox { s16 x0, x1, z0, z1; } WaBox;         /* the ground under it, widened */
typedef struct WaTall { s16 y0, y1; u32 can; } WaTall;      /* and its heights; WA_CAN_... */
typedef struct WaMade { f32 xx[3], zz[3]; u16 p[3], odd; } WaMade; /* a record's corners from its middle, squared; its points */
typedef struct WaTri { WaBox b; u16 p[3], odd; } WaTri;     /* a triangle in the model's order: its points as they stand in the strip */
/* Which triangles lie over a point: for every one of 32 slices of the ground (and of the heights) a bit for each triangle whose
 * box touches it, and a 33rd one for a point outside all of them. */
#define WA_SLICES 33u
#define WA_WORDS 12u            /* (WA_TRIS / 32) */
typedef struct WaGrid { s32 lo[3]; u32 shift[3]; u32 (*bit)[WA_SLICES][WA_WORDS]; } WaGrid;
/* A record's heights are written when somebody asks for it: at which making that was last, and how far its corners lie from its middle in the
 * plane, squared, in fours, rounded up (65535: nothing is known) */
typedef struct WaLate { u16 stamp, far; } WaLate;
typedef struct WaSum { u32 a, b; } WaSum;                   /* of many words */
typedef struct WaSet { u32 w[2], mat, bytes; WaSum sum; } WaSet; /* a set of the model: its words, its material's word, its strips */
#define WA_CAN_Z 1u     /* 0x8C029400: it can stand in the way before and behind, left and right, above and below */
#define WA_CAN_X 2u
#define WA_CAN_Y 4u
#define WA_CAN_ANY 3u   /* these bits higher: so it can, but its corners do not say where; it must be near enough */

typedef struct WaTab {
    int kind;
    u32 key, node, first, last, n;
    int now;                    /* the records are those that the arrays speak of */
    int held;                   /* and they were at the making before */
    int stale;                  /* records without their heights are among them: late[i].stamp != stamp */
    u16 stamp;
    /* the arrays go in the order of the piece's list */
    u32 *rec;
    s32 *up, *down;             /* the largest middle z up to here, the smallest from here on, as wa_key */
    WaMid *mid;
    WaBox *box;
    WaTall *tall;               /* a still piece's */
    u32 (*can)[WA_WORDS];       /* and which can stand in the way at all: Z, X, Y, or in one of them without a place */
    WaGrid grid;                /* box and tall */
    /* a sheet: its model */
    u32 model, w[8], npt, big, good;
    f32 px, pz;
    f32 span2;                  /* no corner lies farther above or below its middle than this, squared; below 0: not asked yet */
    WaMade *made;
    u32 *mat;                   /* a record's word of its material */
    WaTri *tri;                 /* in the model's order */
    u32 *xz;                    /* the points as the model has them */
    WaSum xzs;
    u32 end, r6;                /* the record of the model's last triangle, by its number; 12 for each point of its strip but the first */
    f32 *ys;                    /* their heights in the world at the making */
    WaSet *set;
    WaLate *late;
    WaGrid over;                /* tri's boxes */
    struct WaLine *line;        /* a still piece's (wa_lines) */
    u32 lines;
} WaTab;

static struct {
    int tabs;                   /* any of them in use */
    int live;                   /* a sheet held still twice: the natives stand */
    int late;                   /* a sheet's records wait for their heights (wa_settle) */
    u32 used;
    u8 *arena;
    WaTab t[WA_TABS];
    struct { u32 key, what, wait, fails; } tried[8]; /* pieces that did not hold still (by name and model): makings to leave them alone */
    u32 turn;
} g_wa;

static void *wa_room_for(u32 n) {
    n = (n + 7u) & ~7u;
    if (!g_wa.arena || n > WA_ARENA - g_wa.used) return NULL;
    void *const p = g_wa.arena + g_wa.used;
    g_wa.used += n;
    return p;
}

/* A sheet is given up. If it held still for a second or two, the next one with its name is looked at without a wait. */
static void wa_drop(WaTab *t) {
    t->kind = WA_NONE;
    g_water_stats.dropped++;
    for (u32 i = 0; t->good >= 64u && i < 8; i++)
        if (g_wa.tried[i].key == t->key) g_wa.tried[i].wait = g_wa.tried[i].fails = 0;
}

static void wa_drop_all(void) {
    for (u32 i = 0; i < WA_TABS; i++) {
        if (g_wa.t[i].kind == WA_SHEET) wa_drop(&g_wa.t[i]);
        g_wa.t[i].kind = WA_NONE;
    }
    g_wa.tabs = 0;
    g_wa.used = 0;
    g_wa.late = 0;
    if (g_wa.live) {
        g_wa.live = 0;
        g_whole_near = NULL;
        recomp_invalidate();    /* the look-up gives out what stood there before */
    }
}

void water_forget(void) {
    wa_drop_all();
    memset(g_wa.tried, 0, sizeof g_wa.tried);
}

static WaTab *wa_new(int kind) {
    if (!g_wa.arena && !(g_wa.arena = (u8 *)malloc(WA_ARENA))) return NULL;
    for (u32 i = 0; i < WA_TABS; i++) {
        WaTab *const t = &g_wa.t[i];
        if (t->kind) continue;
        memset(t, 0, sizeof *t);
        t->kind = kind;
        g_wa.tabs = 1;
        return t;
    }
    return NULL;
}

/* The table of the piece whose node is at N (host), if it speaks of the records that are there. */
static inline WaTab *wa_tab(const u8 *N) {
    const u32 key = wa_r(N + 8);
    for (u32 i = 0; i < WA_TABS; i++) {
        WaTab *const t = &g_wa.t[i];
        if (t->kind && t->key == key && t->now && ((t->first == wa_r(N + 16) && t->last == wa_r(N + 20)) || WA_PLANT(8))) return t;
    }
    return NULL;
}

/* How far a triangle's box is widened. The game asks on which side of a triangle's three edges a point lies, by products of
 * differences, each rounded: an answer is wrong by at most 8 * 2^-23 * L * D (L the longest edge, D how far the point is). A point outside the
 * triangle that passes all the same lies outside by at most 2 * L times that error, as a share of the triangle's double area in
 * the plane that is asked about. With twice the error, for a point at the triangle: k L, and a little more. Below 0: nothing can
 * be said, the triangle is always looked at. */
static f32 wa_room(f32 longest2, f32 area2) {
    const f32 k = 4e-6f * longest2 / (area2 + 1e-20f);
    return k < 0.2f ? 0.06f + 2.0f * k * sqrtf(longest2) : -1.0f;
}
static inline f32 wa_min3(f32 a, f32 b, f32 c) { const f32 m = a < b ? a : b; return m < c ? m : c; }
static inline f32 wa_max3(f32 a, f32 b, f32 c) { const f32 m = a > b ? a : b; return m > c ? m : c; }
static inline s16 wa_lo16(f32 v) { const s32 i = wa_floor(v) + (WA_PLANT(2) ? 4 : 0); return (s16)(i < -32768 ? -32768 : i); }
static inline s16 wa_hi16(f32 v) { const s32 i = wa_floor(v) + 1 - (WA_PLANT(2) ? 4 : 0); return (s16)(i > 32767 ? 32767 : i); }
static const WaBox k_everywhere = {-32768, 32767, -32768, 32767};

static f32 wa_longest2(const f32 *p) {
    f32 l = 0.0f;
    for (u32 k = 0; k < 3; k++) {
        const f32 *const a = p + 3 * k, *const b = p + 3 * ((k + 1) % 3);
        const f32 x = b[0] - a[0], y = b[1] - a[1], z = b[2] - a[2], d = x * x + y * y + z * z;
        if (d > l) l = d;
    }
    return l;
}

/* The order of the middles, for wa_first and wa_last */
static void wa_order(WaTab *t) {
    s32 m = (s32)0x80000000;
    for (u32 i = 0; i < t->n; i++) { const s32 k = wa_key(t->mid[i].z); if (k > m) m = k; t->up[i] = m; }
    m = 0x7FFFFFFF;
    for (u32 i = t->n; i--;) { const s32 k = wa_key(t->mid[i].z); if (k < m) m = k; t->down[i] = m; }
}
/* the first place whose middle is at k or above it; the number of places if there is none */
static inline u32 wa_first(const WaTab *t, s32 k) {
    u32 lo = 0, hi = t->n;
    while (lo < hi) { const u32 m = (lo + hi) >> 1; if (t->up[m] < k) lo = m + 1; else hi = m; }
    return lo;
}
/* the place behind the last one whose middle is below k; 0 if there is none */
static inline u32 wa_last(const WaTab *t, s32 k) {
    u32 lo = 0, hi = t->n;
    while (lo < hi) { const u32 m = (lo + hi) >> 1; if (t->down[m] < k) lo = m + 1; else hi = m; }
    return lo;
}

/* The slices of n boxes, each `step` bytes behind the one before; tall: their heights too. 0: no room. */
static int wa_grid(WaGrid *g, const WaBox *box, u32 step, const WaTall *tall, u32 n) {
    const u32 dims = tall ? 3u : 2u;
    if (!(g->bit = (u32 (*)[WA_SLICES][WA_WORDS])wa_room_for(dims * sizeof *g->bit))) return 0;
    memset(g->bit, 0, dims * sizeof *g->bit);
    for (u32 d = 0; d < dims; d++) {
        s32 lo = 32767, hi = -32768;
        for (u32 pass = 0; pass < 2; pass++) {
            for (u32 i = 0; i < n; i++) {
                const WaBox *const b = (const WaBox *)(const void *)((const u8 *)box + i * step);
                const s32 a = d == 0 ? b->x0 : d == 1 ? b->z0 : tall[i].y0, z = d == 0 ? b->x1 : d == 1 ? b->z1 : tall[i].y1;
                const int all = a == -32768 || z == 32767;
                if (!pass) { if (!all) { if (a < lo) lo = a; if (z > hi) hi = z; } continue; }
                const u32 from = all ? 0 : (u32)(a - lo) >> g->shift[d], to = all ? WA_SLICES - 1u : (u32)(z - lo) >> g->shift[d];
                for (u32 k = from; k <= to; k++) g->bit[d][k][i >> 5] |= 1u << (i & 31u);
            }
            if (!pass) {
                if (lo > hi) lo = hi = 0;
                g->lo[d] = lo;
                for (g->shift[d] = 0; (u32)(hi - lo) >> g->shift[d] > WA_SLICES - 2u;) g->shift[d]++;
            }
        }
    }
    return 1;
}
static inline const u32 *wa_slice(const WaGrid *g, u32 d, s32 v) {
    const u32 k = v < g->lo[d] ? WA_SLICES - 1u : (u32)(v - g->lo[d]) >> g->shift[d];
    return g->bit[d][k < WA_SLICES - 1u ? k : WA_SLICES - 1u];
}
static inline u32 wa_low(u32 m) { return 31u - (u32)__builtin_clz(m & -m); }    /* the first of a word's bits */

/* ---- a sheet's model ---- */

/* Two sums over words, each word with its place: a word that changed changes them */
static inline void wa_add(WaSum *s, u32 w) { s->a = (s->a << 5 | s->a >> 27) ^ w; s->b += s->a; }
static WaSum wa_sum(const u8 *q, u32 bytes) {
    WaSum s = {bytes, 0};
    if ((uintptr_t)q & 2u && bytes) { wa_add(&s, wa_r16(q)); q += 2; bytes -= 2; }
    for (; bytes >= 4u; bytes -= 4u, q += 4) wa_add(&s, wa_r(q));
    if (bytes) wa_add(&s, wa_r16(q));
    return s;
}

/* The points as they are now, their heights in the world to ys: x and z in one sum. 0: a height is no number. */
static inline int wa_points(const u8 *p, u32 n, const f32 py, f32 *restrict ys, WaSum *restrict out) {
    WaSum s = {n, 0};
    f32 sum = 0.0f;
    for (; n; n--, p += 12) {
        const f32 y = wa_f(p + 4);
        wa_add(&s, wa_r(p));
        *ys++ = y + py;
        wa_add(&s, wa_r(p + 8));
        sum += y;
    }
    *out = s;
    return wa_num(f2u(sum));
}
/* and are they the sheet's? */
static inline int wa_points_kept(const WaTab *t, const f32 py, f32 *restrict ys) {
    WaSum s;
    return wa_points(WA_P(t->w[0]), t->npt, py, ys, &s) && ((s.a == t->xzs.a && s.b == t->xzs.b) || WA_PLANT(12));
}

/* The words of the object and of its model, sets and strips against those that were looked at. over: as 0x8C02CA00 places it, whose flags may leave
 * the place out. */
static int wa_same(const WaTab *t, const u8 *o, const int over) {
    const u32 fl = wa_r(o), at = over && fl & 1u;
    if (wa_r(o + 4) != t->model) return 0;
    if ((wa_r(o + 20) | wa_r(o + 24) | wa_r(o + 28) | (over ? 0 : wa_r(o + 44))) ||
        (wa_r(o + 32) ^ WA_ONE) | (wa_r(o + 36) ^ WA_ONE) | (wa_r(o + 40) ^ WA_ONE)) return 0;
    if (WA_PLANT(13)) return 1;
    if ((at ? 0.0f : wa_f(o + 8) + 0.0f) != t->px || (at ? 0.0f : wa_f(o + 16) + 0.0f) != t->pz || !wa_num(wa_r(o + 12))) return 0;
    static const u32 k_unit[16] = {WA_ONE, 0, 0, 0, 0, WA_ONE, 0, 0, 0, 0, WA_ONE, 0, 0, 0, 0, WA_ONE};
    u32 other = 0;
    for (u32 i = 0; i < 16; i++) other |= wa_r(WA_P(WA_UNIT) + 4 * i) ^ k_unit[i];
    if (other) return 0;
    const u8 *const m = WA_P(t->model);
    if (wa_r(m) != t->w[0] || wa_r(m + 8) != t->npt || wa_r(m + 12) != t->w[1] || wa_r(m + 16) != t->w[2] ||
        wa_r16(m + 20) != t->w[3] || wa_r(m + 24) != t->w[4] || wa_r(m + 32) != t->w[5]) return 0;
    const u8 *s = WA_P(t->w[1]);
    for (const WaSet *k = t->set, *const end = k + t->w[3]; k < end; k++, s += 24) {
        if (wa_r(s) != k->w[0] || wa_r(s + 4) != k->w[1]) return 0;
        const WaSum now = wa_sum(WA_P(k->w[1]), k->bytes);
        if (now.a != k->sum.a || now.b != k->sum.b) return 0;
        if (t->w[2] && wa_r(WA_P(t->w[2] + 20u * (k->w[0] & 0x3FFFu)) + 16) != k->mat) return 0;
    }
    return 1;
}

typedef struct WaLearn { f32 x[WA_POINTS], z[WA_POINTS], cx[WA_TRIS], cz[WA_TRIS]; u32 mat[WA_TRIS]; u16 at[WA_TRIS]; } WaLearn;

/* The sets of the model at m; the triangles in t->tri. 0: not one for a sheet. */
static int wa_sets(WaTab *t, const u8 *m, WaLearn *g) {
    u32 n = 0;
    const u32 sets = wa_r(m + 12), mats = wa_r(m + 16), nset = wa_r16(m + 20);
    if (!nset || nset > 64u || !wa_in(sets, 24u * nset)) return 0;
    if (!(t->set = (WaSet *)wa_room_for(nset * sizeof(WaSet)))) return 0;
    for (u32 i = 0; i < nset; i++) {
        const u8 *const s = WA_P(sets) + 24u * i;
        const u32 w0 = wa_r16(s), strips = wa_r16(s + 2), ip0 = wa_r(s + 4), mat = mats + 20u * (w0 & 0x3FFFu);
        if ((mats && !wa_in(mat, 20)) || (ip0 & 1u) || !ram_in(ip0, 2)) return 0;
        const u8 *const q0 = WA_P(ip0), *q = q0, *const end = g_ram_arr + RAM_SIZE;
        const u32 word = mats ? wa_r(WA_P(mat) + 16) : 0;
        for (u32 j = 0; j < strips; j++) {
            u32 k = w0 & 0x4000u ? 4 : 3, turn = 0;
            if (w0 & 0x8000u) {
                if (q + 2 > end) return 0;
                k = wa_r16(q);
                turn = k >> 15;
                k &= 0x7FFFu;
                q += 2;
            }
            if (k > 1024u || q + 2 * k > end) return 0;
            const u32 n0 = n;
            for (u32 v = 0; v + 2 < k; v++) {
                if (n == WA_TRIS) return 0;
                for (u32 e = 0; e < 3; e++) {
                    const u32 pt = wa_r16(q + 2 * (v + e));
                    if (pt >= t->npt) return 0;
                    t->tri[n].p[e] = (u16)pt;
                }
                t->tri[n].odd = (u16)((v + turn) & 1u);
                g->mat[n++] = word;
            }
            q += 2 * k;
            if (k) t->r6 = n == n0 ? 0 : 12u * (k - 1u);
        }
        t->set[i] = (WaSet){{wa_r(s), ip0}, word, (u32)(q - q0), wa_sum(q0, (u32)(q - q0))};
    }
    t->n = n;
    return n >= WA_FEW && t->r6;        /* (0: the last strip has no triangle, and something else stays in the registers) */
}

/* One record against the triangle that ought to be there: all its words but the heights and the two places */
static int wa_right(const WaTab *t, const u8 *e, const WaLearn *g, u32 tri) {
    const WaTri *const q = &t->tri[tri];
    const u32 a = q->p[0], b = q->p[q->odd ? 2 : 1], d = q->p[q->odd ? 1 : 2];
    return f2u(g->cx[tri]) == wa_r(e + 8) && f2u(g->cz[tri]) == wa_r(e + 16) && f2u(g->x[a]) == wa_r(e + 24) &&
           f2u(g->z[a]) == wa_r(e + 32) && f2u(g->x[b]) == wa_r(e + 36) && f2u(g->z[b]) == wa_r(e + 44) &&
           f2u(g->x[d]) == wa_r(e + 48) && f2u(g->z[d]) == wa_r(e + 56) && g->mat[tri] == wa_r(e + 60);
}
static inline int wa_rec(u32 a) { return a - WA_POOL_RECS <= 8191u * 64u && !(a & 3u); }

/* The piece of the model at obj was just made, its node is at N: a table for it. 0: it is none, and nothing is kept. */
static int wa_learn(WaTab *t, u32 obj, const u8 *N) {
    static WaLearn s_g;
    WaLearn *const g = &s_g;
    static const u32 k_one[3] = {WA_ONE, WA_ONE, WA_ONE};
    if (!wa_in(obj, 52)) return 0;
    const u8 *const o = WA_P(obj);
    if ((wa_r(o + 20) | wa_r(o + 24) | wa_r(o + 28) | wa_r(o + 44)) || memcmp(o + 32, k_one, 12) || !wa_num(wa_r(o + 8)) ||
        !wa_num(wa_r(o + 12)) || !wa_num(wa_r(o + 16)) || !wa_in(wa_r(o + 4), 40)) return 0;
    const u8 *const m = WA_P(wa_r(o + 4));
    t->model = wa_r(o + 4);
    t->npt = wa_r(m + 8);
    if (t->npt - 3u > WA_POINTS - 3u || !wa_in(wa_r(m), 12u * t->npt) || !(t->ys = (f32 *)wa_room_for(4u * t->npt)) ||
        !wa_points(WA_P(wa_r(m)), t->npt, 0.0f, t->ys, &t->xzs)) return 0;
    t->w[0] = wa_r(m); t->w[1] = wa_r(m + 12); t->w[2] = wa_r(m + 16); t->w[3] = wa_r16(m + 20); t->w[4] = wa_r(m + 24); t->w[5] = wa_r(m + 32);
    t->px = wa_f(o + 8) + 0.0f;
    t->pz = wa_f(o + 16) + 0.0f;
    if (!(t->xz = (u32 *)wa_room_for(8u * t->npt)) || !(t->tri = (WaTri *)wa_room_for(WA_TRIS * sizeof(WaTri)))) return 0;
    if (!wa_sets(t, m, g)) return 0;
    const u32 n = t->n;
    if (!(t->rec = (u32 *)wa_room_for(4u * n)) || !(t->up = (s32 *)wa_room_for(4u * n)) || !(t->down = (s32 *)wa_room_for(4u * n)) ||
        !(t->mid = (WaMid *)wa_room_for(n * sizeof(WaMid))) || !(t->box = (WaBox *)wa_room_for(n * sizeof(WaBox))) ||
        !(t->made = (WaMade *)wa_room_for(n * sizeof(WaMade))) || !(t->mat = (u32 *)wa_room_for(4u * n)) ||
        !(t->late = (WaLate *)wa_room_for(n * sizeof(WaLate)))) return 0;
    memset(t->late, 0, n * sizeof(WaLate));
    const u8 *const p = WA_P(t->w[0]);
    for (u32 i = 0; i < t->npt; i++) {
        t->xz[2 * i] = wa_r(p + 12 * i);
        t->xz[2 * i + 1] = wa_r(p + 12 * i + 8);
        g->x[i] = u2f(t->xz[2 * i]) + t->px;
        g->z[i] = u2f(t->xz[2 * i + 1]) + t->pz;
        if (!(fabsf(g->x[i]) < WA_FAR) || !(fabsf(g->z[i]) < WA_FAR)) return 0;
    }
    /* the triangles, and in which of the 128 lists each one goes: the newest is a list's first */
    const f32 third = u2f(WA_THIRD), z0 = wa_f(N + 56);
    if (!wa_num(f2u(z0))) return 0;
    u16 head[128], next[WA_TRIS];
    memset(head, 0xFF, sizeof head);
    f32 big = 0.0f;
    for (u32 i = 0; i < n; i++) {
        WaTri *const q = &t->tri[i];
        const f32 xa = g->x[q->p[0]], xb = g->x[q->p[1]], xc = g->x[q->p[2]], za = g->z[q->p[0]], zb = g->z[q->p[1]], zc = g->z[q->p[2]];
        g->cx[i] = (xa + xb + xc) * third;
        g->cz[i] = (za + zb + zc) * third;
        const f32 a = fabsf(zb - za), b = fabsf(zc - zb), d = fabsf(za - zc);
        big = a > big ? a : big; big = b > big ? b : big; big = d > big ? d : big;
        s32 l = (s32)ftrc_val(g->cz[i] - z0) >> 4;
        l = (l < -64 ? -64 : l > 63 ? 63 : l) + 64;
        next[i] = head[l];
        head[l] = (u16)i;
        const f32 flat[9] = {xa, 0.0f, za, xb, 0.0f, zb, xc, 0.0f, zc};
        /* (the longest edge as it lies in the plane: only x and z are in the game's sums) */
        const f32 room = wa_room(wa_longest2(flat), fabsf((xb - xa) * (zc - za) - (zb - za) * (xc - xa)));
        if (room < 0.0f) q->b = k_everywhere;
        else q->b = (WaBox){wa_lo16(wa_min3(xa, xb, xc) - room), wa_hi16(wa_max3(xa, xb, xc) + room),
                            wa_lo16(wa_min3(za, zb, zc) - room), wa_hi16(wa_max3(za, zb, zc) + room)};
    }
    t->big = f2u(big);
    if (t->big != wa_r(N + 40)) return 0;
    u32 k = 0;
    for (u32 l = 0; l < 128; l++)
        for (u32 i = head[l]; i != 0xFFFFu; i = next[i]) g->at[k++] = (u16)i;
    /* the piece's list as it was made: is every record the triangle that is expected there? */
    u32 at = wa_r(N + 16);
    for (u32 i = 0; i < n; i++) {
        const u32 q = g->at[i];
        if (!wa_rec(at) || !wa_right(t, WA_P(at), g, q)) return 0;
        const u8 *const e = WA_P(at);
        const WaTri *const tri = &t->tri[q];
        WaMade *const w = &t->made[i];
        t->rec[i] = at;
        if (q == n - 1u) t->end = i;
        t->mat[i] = g->mat[q];
        t->mid[i] = (WaMid){g->cx[q], wa_f(e + 12), g->cz[q], wa_f(e + 20)};
        t->box[i] = tri->b;
        for (u32 v = 0; v < 3; v++) {
            const f32 ex = g->x[tri->p[v]] - g->cx[q], ez = g->z[tri->p[v]] - g->cz[q];
            w->xx[v] = ex * ex;
            w->zz[v] = ez * ez;
            w->p[v] = tri->p[v];
        }
        w->odd = tri->odd;
        const f32 far = wa_max3(w->xx[0] + w->zz[0], w->xx[1] + w->zz[1], w->xx[2] + w->zz[2]) * 0.2501f + 1.0f;
        t->late[i].far = (u16)(far < 65535.0f ? (u32)far : 65535u);
        at = wa_r(e);
    }
    if (at || t->rec[n - 1] != wa_r(N + 20)) return 0;
    wa_order(t);
    if (!wa_grid(&t->grid, t->box, sizeof(WaBox), NULL, n) || !wa_grid(&t->over, &t->tri[0].b, sizeof(WaTri), NULL, n)) return 0;
    t->key = obj;
    t->first = t->rec[0];
    t->last = t->rec[n - 1];
    t->now = 1;
    return 1;
}

/* The records of the list that begins at `first`: are they this sheet's, in its order, each knowing the one before it? Their places are taken over. */
static int wa_chain(WaTab *t, u32 first) {
    u32 at = first, before = 0;
    const u32 *const xz = t->xz;
    const f32 px = t->px, pz = t->pz;
    t->mid[0].r2 = 0.0f;                /* (if it breaks off: nothing is as it was) */
    for (u32 i = 0; i < t->n; i++) {
        if (!wa_rec(at)) return 0;
        const u8 *const e = WA_P(at);
        const WaMade *const w = &t->made[i];
        const u32 a = w->p[0], b = w->p[w->odd ? 2 : 1], d = w->p[w->odd ? 1 : 2];
        if (f2u(t->mid[i].x) != wa_r(e + 8) || f2u(t->mid[i].z) != wa_r(e + 16) || f2u(u2f(xz[2 * a]) + px) != wa_r(e + 24) ||
            f2u(u2f(xz[2 * a + 1]) + pz) != wa_r(e + 32) || f2u(u2f(xz[2 * b]) + px) != wa_r(e + 36) ||
            f2u(u2f(xz[2 * b + 1]) + pz) != wa_r(e + 44) || f2u(u2f(xz[2 * d]) + px) != wa_r(e + 48) ||
            f2u(u2f(xz[2 * d + 1]) + pz) != wa_r(e + 56) || t->mat[i] != wa_r(e + 60) || (i && wa_r(e + 4) != before)) return 0;
        t->rec[i] = before = at;
        at = wa_r(e);
    }
    return 1;
}

/* The heights of one record from the points', by the game's own steps (pieces.h PC_TRI): its middle's, its radius squared, its three corners'. The
 * rest of a record is not touched, not even read. */
static inline __attribute__((always_inline)) void wa_write_one(const WaTab *restrict t, const u32 i, const f32 *restrict ys) {
    const WaMade *const restrict w = &t->made[i];
    WaMid *const restrict m = &t->mid[i];
    u8 *const restrict e = WA_P(t->rec[i]);
    const f32 y0 = ys[w->p[0]], y1 = ys[w->p[1]], y2 = ys[w->p[2]];
    const f32 cy = (y0 + y1 + y2) * u2f(WA_THIRD);
    const f32 a = y0 - cy, b = y1 - cy, d = y2 - cy;
    const u32 fa = f2u(w->xx[0] + a * a + w->zz[0]), fb = f2u(w->xx[1] + b * b + w->zz[1]), fd = f2u(w->xx[2] + d * d + w->zz[2]);
    u32 far = fa;
    if (fb > far) far = fb;
    if (fd > far && !WA_PLANT(4)) far = fd;
    m->y = cy;
    m->r2 = u2f(far);
    wa_wf(e + 12, cy);
    wa_w(e + 20, far);
    wa_wf(e + 28, y0);
    wa_wf(e + (w->odd && !WA_PLANT(5) ? 52 : 40), y1);
    wa_wf(e + (w->odd && !WA_PLANT(5) ? 40 : 52), y2);
}
static void wa_renew(WaTab *restrict t) {
    for (u32 i = 0; i < t->n; i++) wa_write_one(t, i, t->ys);
}

/* ---- records without their heights ----
 *
 * Few of a sheet's triangles are ever asked about between two makings. So a making leaves the records' heights as they are, keeps the
 * points' (ys), and a record gets its own when a question comes to it: before its middle or a corner is looked at, and before it is named in the
 * near list. Every other way to the records leads through the pieces' nodes (0x8C02D548), and the game has six routines that go it: the three
 * questions, and three more (k_reader). At all six something stands while a sheet is known, and whoever goes on into the game's own code there
 * first has all that is missing written (wa_settle). */
static __attribute__((noinline)) void wa_one(WaTab *t, u32 i) {
    wa_write_one(t, i, t->ys);
    t->late[i].stamp = t->stamp;
}
static inline __attribute__((always_inline)) void wa_need(WaTab *t, u32 i) {
    if (t->stale && t->late[i].stamp != t->stamp) wa_one(t, i);
}
static inline u32 wa_rest(const WaTab *t) { return t->n - (WA_PLANT(9) ? 1u : 0u); }
static __attribute__((noinline)) void wa_settle_all(void) {
    u32 n = 0;
    g_wa.late = 0;
    for (u32 at = wa_r(WA_P(WA_NODES)); at && n < 193u && wa_in(at, 64); at = wa_r(WA_P(at)), n++) {
        WaTab *const t = wa_tab(WA_P(at));
        if (!t || !t->stale) continue;
        for (u32 i = 0; i < wa_rest(t); i++) if (t->late[i].stamp != t->stamp) wa_one(t, i);
        t->stale = 0;
        g_water_stats.settled++;
    }
}
static inline void wa_settle(void) { if (UNLIKELY(g_wa.late)) wa_settle_all(); }

/* No corner of a triangle lies farther above or below its middle than all points do from each other, and the rounding of the middle */
static f32 wa_span2(WaTab *t) {
    s32 lo = 0x7FFFFFFF, hi = (s32)0x80000000;
    for (u32 i = 0; i < t->npt; i++) { const s32 k = wa_key(t->ys[i]); if (k < lo) lo = k; if (k > hi) hi = k; }
    const f32 a = u2f((u32)(lo ^ ((lo >> 31) & 0x7FFFFFFF))), b = u2f((u32)(hi ^ ((hi >> 31) & 0x7FFFFFFF)));
    const f32 s = (b - a) + 0.01f + 2e-5f * (fabsf(a) + fabsf(b));
    return t->span2 = s * s;
}

/* ---- the making ---- */
/* What the game's own making leaves in the registers behind this piece: its last triangle (pieces.h pc_last), and in r6 the last point's place in
 * the frame. Nobody ought to read them, and as Big in Hot Shelter an object keeps them in its own memory all the same. */
static void wa_leave(Sh4 *c, const WaTab *t, const u8 *N, u32 *r6) {
    const WaMade *const w = &t->made[t->end];
    const u32 k = w->p[2];
    const f32 cx = t->mid[t->end].x, cz = t->mid[t->end].z, cy = (t->ys[w->p[0]] + t->ys[w->p[1]] + t->ys[k]) * u2f(WA_THIRD);
    const f32 dx = u2f(t->xz[2 * k]) + t->px - cx, dy = t->ys[k] - cy, dz = u2f(t->xz[2 * k + 1]) + t->pz - cz;
    u32 *const fr = c->fr;
    fr[1] = f2u(dx); fr[2] = f2u(cy); fr[5] = f2u(dy); fr[6] = f2u(dz);     /* (fr3: pieces.h pc_piece) */
    fr[0] = fr[4] = fr[7] = f2u(dx * dx + dy * dy + dz * dz + 0.0f);
    c->fpul = ftrc_val(cz - wa_f(N + 56));
    *r6 = c->r[15] - WA_POINTS_AT + t->r6;
}
static s32 water_near_whole(Sh4 *c, s32 left, u8 *sph, WholeFn fn);
static WaTab *wa_sheet(u32 obj) {
    for (u32 i = 0; i < WA_TABS; i++)
        if (g_wa.t[i].kind == WA_SHEET && g_wa.t[i].key == obj) return &g_wa.t[i];
    return NULL;
}

void water_pass(const Sh4 *c) {
    if (LIKELY(!g_wa.tabs)) return;
    wa_settle();                        /* (a piece that is made at every step is free by now, and nothing is written) */
    const u32 n = c->r[13], list = c->r[15] + 0x318u;
    if (n > 192u || (n && !wa_in(list, 4u * n))) { wa_drop_all(); return; }
    u32 sheets = 0;
    for (u32 i = 0; i < WA_TABS; i++) {
        WaTab *const t = &g_wa.t[i];
        if (!t->kind) continue;
        u32 in = 0;
        for (u32 k = 0; k < n; k++) in |= wa_r(WA_P(list) + 4u * k) == t->key;
        if (t->kind == WA_SHEET) {
            t->held = t->now;
            t->now = t->stale = 0;      /* until it has been made */
            sheets += in;
            if (!in) wa_drop(t);
        } else if (in && !WA_PLANT(8)) t->kind = WA_NONE;
    }
    if (!sheets) wa_drop_all();
}

u32 water_make(Sh4 *c, u32 obj, u8 *N, u32 *r6) {
    if (!g_wa.tabs || !g_fast) return 0;
    WaTab *const t = wa_sheet(obj);
    if (!t) return 0;
    const u8 *const o = WA_P(obj);
    if (UNLIKELY(t->now)) {             /* twice in one step: the first one's records stay, and nothing is known of two */
        wa_settle();
        wa_drop(t);
        return 0;
    }
    if (!wa_same(t, o, 0) || !wa_points_kept(t, wa_f(o + 12) + 0.0f, t->ys)) {
        wa_drop(t);
        return 0;
    }
    if (++t->good == 2 && !g_wa.live) {
        g_wa.live = 1;
        g_whole_near = water_near_whole;
        recomp_invalidate();            /* the natives come to stand at the questions */
    }
    if (!(g_water & WA_MAKE)) return 0;
    /* The list as it was freed: the free records are a stack of such lists, and only makings take from it, behind all that is freed
     * in a step. So if this one's first record is the first free one and nobody has made this piece since, all of it lies there as
     * it was. Only a new start of a stage lays the pool anew, and it sets every radius to 0. */
    const u32 free = wa_r(WA_P(WA_RECS));
    const int kept = t->held && free == t->rec[0] && wa_r(WA_P(free) + 20) == f2u(t->mid[0].r2) && t->mid[0].r2 > 0.0f;
    if (!kept && !wa_chain(t, free)) return 0;
    u8 *const last = WA_P(t->rec[t->n - 1]);
    const u32 behind = wa_r(last);
    if (!behind) return 0;              /* (the game leaves one record unused) */
    if ((g_water & (WA_LISTS | WA_LATE)) == (WA_LISTS | WA_LATE) && g_wa.live) {
        t->span2 = -1.0f;
        if (!++t->stamp) {
            for (u32 i = 0; i < t->n; i++) t->late[i].stamp = 0;
            t->stamp = 1;
        }
        t->stale = g_wa.late = 1;
        wa_one(t, 0);                   /* (by its radius the next making knows the list again) */
    } else wa_renew(t);
    wa_w(WA_P(t->rec[0]) + 4, 0);
    wa_w(last, 0);
    wa_w(WA_P(WA_RECS), behind);
    wa_w(WA_P(WA_BIG), t->big);
    wa_w(N + 16, t->first = t->rec[0]);
    wa_w(N + 20, t->last = t->rec[t->n - 1]);
    c->mem_stores++;
    if (!WA_PLANT(19)) wa_leave(c, t, N, r6);
    t->now = 1;
    g_water_stats.made++;
    return t->last;
}

void water_made(u32 obj, u8 *N) {
    if (!(g_water & (WA_OVER | WA_MAKE)) || !g_fast) return;
    WaTab *t = g_wa.tabs ? wa_sheet(obj) : NULL;
    if (t) {                            /* made the long way: its records are others now */
        if (g_water & WA_MAKE && wa_chain(t, wa_r(N + 16)) && t->rec[t->n - 1] == wa_r(N + 20)) {
            for (u32 i = 0; i < t->n; i++) {
                const u8 *const e = WA_P(t->rec[i]);
                t->mid[i].y = wa_f(e + 12);
                t->mid[i].r2 = wa_f(e + 20);
            }
            t->first = t->rec[0];
            t->last = t->rec[t->n - 1];
            t->now = 1;
        }
        return;
    }
    if (!(wa_r(N + 12) & WA_MOVES) || wa_casino()) return;
    const u32 model = wa_r(WA_P(obj) + 4), what = model ^ wa_r(WA_P(model) + 8) << 16;  /* (the making has looked at both) */
    u32 slot = 0;
    while (slot < 8 && !(g_wa.tried[slot].key == obj && g_wa.tried[slot].what == what)) slot++;
    if (slot == 8) {
        slot = g_wa.turn++ & 7u;
        g_wa.tried[slot].key = obj;
        g_wa.tried[slot].what = what;
        g_wa.tried[slot].wait = g_wa.tried[slot].fails = 0;
    }
    if (g_wa.tried[slot].wait) { g_wa.tried[slot].wait--; return; }
    const u32 used = g_wa.used, fails = g_wa.tried[slot].fails;
    const int none = !g_wa.tabs;
    /* the next time: at once only if this one is a sheet and stays one */
    g_wa.tried[slot].wait = 16u << (fails < 8u ? fails : 8u);
    g_wa.tried[slot].fails = fails + 1u;
    if (!(t = wa_new(WA_SHEET))) return;
    if (wa_learn(t, obj, N)) { g_water_stats.learned++; return; }
    t->kind = WA_NONE;
    g_wa.used = used;
    if (none) g_wa.tabs = 0;
}

static int wa_lines(WaTab *t);
/* A piece that stands still, asked about while a sheet is known: from its records as they are. */
static WaTab *wa_still(const u8 *N) {
    u32 n = 0;
    const u32 used = g_wa.used, first = wa_r(N + 16);
    if (wa_r(N + 12) & WA_MOVES) return NULL;
    WaTab *const t = wa_new(WA_STILL);
    if (!t) return NULL;
    t->key = wa_r(N + 8);
    t->first = first;
    t->last = wa_r(N + 20);
    t->now = 1;
    for (u32 at = first; at; at = wa_r(WA_P(at)), n++) if (n == WA_TRIS || !wa_rec(at)) goto none;
    if (n < 8u) goto none;
    t->n = n;
    if (!(t->rec = (u32 *)wa_room_for(4u * n)) || !(t->up = (s32 *)wa_room_for(4u * n)) || !(t->down = (s32 *)wa_room_for(4u * n)) ||
        !(t->mid = (WaMid *)wa_room_for(n * sizeof(WaMid))) || !(t->box = (WaBox *)wa_room_for(n * sizeof(WaBox))) ||
        !(t->tall = (WaTall *)wa_room_for(n * sizeof(WaTall))) || !(t->can = (u32 (*)[WA_WORDS])wa_room_for(4u * sizeof *t->can))) goto none;
    memset(t->can, 0, 4u * sizeof *t->can);
    u32 at = first;
    for (u32 i = 0; i < n; i++) {
        const u8 *const e = WA_P(at);
        f32 p[9];
        t->rec[i] = at;
        memcpy(&t->mid[i], e + 8, 16);
        memcpy(p, e + 24, 36);
        for (u32 k = 0; k < 9; k++) if (!(fabsf(p[k]) < WA_FAR)) goto none;
        if (!(fabsf(t->mid[i].x) < WA_FAR) || !(fabsf(t->mid[i].z) < WA_FAR) || !(t->mid[i].r2 >= 0.0f && t->mid[i].r2 < 1e10f)) goto none;
        /* the normal that 0x8C029400 works out: where its square is below a ten thousandth, that direction never answers */
        const f32 nx = (p[5] - p[2]) * (p[1] - p[7]) - (p[4] - p[1]) * (p[2] - p[8]);
        const f32 ny = (p[3] - p[0]) * (p[2] - p[8]) - (p[5] - p[2]) * (p[0] - p[6]);
        const f32 nz = (p[4] - p[1]) * (p[0] - p[6]) - (p[3] - p[0]) * (p[1] - p[7]);
        const f32 l2 = wa_longest2(p), no = u2f(0x38D1B716u);
        const f32 nn[3] = {nz, nx, ny};
        f32 room = 0.06f, lo[3], hi[3];
        u32 can = 0;
        for (u32 k = 0; k < 3; k++) {
            if (no > nn[k] * nn[k]) continue;
            const f32 r = wa_room(l2, fabsf(nn[k]));
            can |= 1u << (r < 0.0f ? k + WA_CAN_ANY : k);
            if (r > room) room = r;
        }
        /* 0x8C02D2E0 has a normal of its own and asks only about the ground: the same margin holds, or none */
        const f32 rg = wa_room(l2, fabsf(ny));
        if (rg > room) room = rg;
        for (u32 k = 0; k < 3; k++) {
            lo[k] = wa_min3(p[k], p[3 + k], p[6 + k]) - room;
            hi[k] = wa_max3(p[k], p[3 + k], p[6 + k]) + room;
            /* A needle, seen from where nothing can be said by its corners. The six ways look no farther than 220 from the first
             * corner, the heights no farther than this from the middle: that much holds for every triangle */
            const f32 by = sqrtf(t->mid[i].r2 + 900.0f) * 1.0001f + 0.2f, at_mid = k == 0 ? t->mid[i].x : t->mid[i].z;
            if (can >> WA_CAN_ANY) { lo[k] = fminf(lo[k], p[k] - 220.2f); hi[k] = fmaxf(hi[k], p[k] + 220.2f); }
            if (rg < 0.0f && k != 1) { lo[k] = fminf(lo[k], at_mid - by); hi[k] = fmaxf(hi[k], at_mid + by); }
        }
        t->tall[i] = (WaTall){wa_lo16(lo[1]), wa_hi16(hi[1]), can};
        t->box[i] = (WaBox){wa_lo16(lo[0]), wa_hi16(hi[0]), wa_lo16(lo[2]), wa_hi16(hi[2])};
        for (u32 k = 0; k < 3; k++) if (can >> k & 1u) t->can[k][i >> 5] |= 1u << (i & 31u);
        if (can >> WA_CAN_ANY) t->can[3][i >> 5] |= 1u << (i & 31u);
        at = wa_r(e);
    }
    if (t->rec[n - 1] != t->last || !wa_grid(&t->grid, t->box, sizeof(WaBox), t->tall, n)) goto none;
    wa_order(t);
    if (!wa_lines(t)) t->line = NULL;   /* (0x8C029400 is the game's here) */
    return t;
none:
    t->kind = WA_PLAIN;
    g_wa.used = used;
    return t;
}
static WaTab *wa_tab_or_still(const u8 *N) {
    WaTab *t = wa_tab(N);
    if (UNLIKELY(!t)) t = wa_still(N);
    return t && t->kind != WA_PLAIN ? t : NULL;
}

/* ---- an answer: what the game writes for the triangle it took last ---- */
typedef struct WaHit { f32 h, n[3]; int set; } WaHit;
/* The triangles that the game took on its way, in its order: for each one it works out two arcs, and their frames stay on the stack */
typedef struct WaTook { f32 h, n[3], edges; u32 rec, slot, way; } WaTook;
#define WA_TOOK 24u

static inline f32 wa_dot3(const f32 *a, const f32 *b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + 0.0f; }
static inline void wa_cross(const f32 *restrict a, const f32 *restrict b, const f32 *restrict d, f32 *restrict n) { /* 0x8C027360 */
    n[0] = (b[2] - a[2]) * (a[1] - d[1]) - (b[1] - a[1]) * (a[2] - d[2]);
    n[1] = (b[0] - a[0]) * (a[2] - d[2]) - (b[2] - a[2]) * (a[0] - d[0]);
    n[2] = (b[1] - a[1]) * (a[0] - d[0]) - (b[0] - a[0]) * (a[1] - d[1]);
}
/* made one long; (0, 1, 0) if it has no length */
static inline void wa_one_long(const f32 *restrict v, f32 *restrict n) {
    const f32 len2 = wa_dot3(v, v);
    n[0] = n[2] = 0.0f;
    n[1] = 1.0f;
    if (sqrtf(len2) != 0.0f) {
        const f32 rs = 1.0f / sqrtf(len2);
        for (u32 k = 0; k < 3; k++) n[k] = v[k] * rs;
    }
}

/* ---- the stack ----
 *
 * What a finished routine leaves below its caller's stack pointer is not nothing to this game: where there is no ground, the ground query
 * 0x8C091B60 hands on two words of its frame that it has never set, and a ring that somebody dropped goes on by them. So an answer leaves every
 * word there as the game's routine does, down to WA_KEPT bytes below its r15. Farther down lie only the moved points of a model and what is below
 * them (the three routines with a frame of 12 KB), and nothing that the game keeps on its stack reaches so deep: docs/design/natives.md. */
_Static_assert(48u + 0x3064u - 60u - 12u * WA_DEEP_POINTS >= WA_KEPT, "0x8C02BC60: the moved points");
_Static_assert(48u + 0x305Cu - 52u - 12u * WA_POINTS >= WA_KEPT, "0x8C02CA00: the moved points");
_Static_assert(WA_POINTS_AT - 12u * WA_POINTS >= WA_KEPT, "a making: the moved points");

/* the twelve registers that three of the routines save first */
static inline void wa_saved(const Sh4 *c, u8 *S) {
    const u32 *const r = c->r, *const fr = c->fr;
    const u32 w[12] = {c->pr, fr[12], fr[13], fr[14], fr[15], r[8], r[9], r[10], r[11], r[12], r[13], r[14]};
    memcpy(__builtin_assume_aligned(S - 48, 4), w, 48);
}
/* and behind them the words of the model at m (host), whose sets the walk has counted off */
static inline void wa_counted(u8 *S, const u8 *m) {
    u32 w[10];
    memcpy(w, __builtin_assume_aligned(m, 4), 40);
    if (!WA_PLANT(21)) w[3] += 24u * (w[5] & 0xFFFFu);
    w[5] &= 0xFFFF0000u;
    memcpy(__builtin_assume_aligned(S - 88, 4), w, 40);
}

/* The two arcs of a normal as the game calls them with its stack pointer at sp: 0x8C10CFE8 (tan2 != 0) or 0x8C10D038, 0x8C10CF98. pr: of the two calls.
 * Everything that the game holds in r13, r14 and fr12 to fr15 there is in c. 0: the arcs' own code is needed for one of them. */
static int wa_arcs(Sh4 *restrict c, const f32 *restrict n, const u32 sp, const u32 pr, const u32 pr2, const int tan2, const u32 scale, s32 *restrict a, s32 *restrict b) {
    u8 *const S = WA_P(sp);
    c->r[15] = sp;
    c->pr = pr;
    c->fr[4] = f2u(n[0]);
    c->fr[5] = f2u(n[1]);
    if (UNLIKELY(!g2_arc_tan2(c))) return 0;
    if (tan2) wa_w(S - 12, 0x8C10CFF2u);        /* (the same frame, another return address in it) */
    *a = (s32)ftrc_val(-(u2f(c->fr[0]) * u2f(scale)));
    c->r[15] = sp - 8u;
    c->pr = 0x8C10CFA2u;
    c->fr[4] = f2u(n[2]);
    if (UNLIKELY(!g2_arc_sin(c))) return 0;
    wa_w(S - 4, pr2);
    wa_w(S - 8, c->fr[0]);
    *b = (s32)ftrc_val(u2f(c->fr[0]) * u2f(scale));
    return 1;
}
/* A hit's words at to (host): its height, normal and two angles */
static inline void wa_write(u8 *restrict to, const f32 h, const f32 *restrict n, const s32 a, const s32 b, const u32 *flags) {
    wa_w(to, 1);
    if (flags && !WA_PLANT(14)) wa_w(to + 4, *flags);
    wa_w(to + 8, (u32)b);
    wa_w(to + 12, (u32)a);
    wa_wf(to + 16, h);
    wa_wf(to + 20, n[0]);
    wa_wf(to + 24, n[1]);
    wa_wf(to + 28, n[2]);
}

/* What the arcs' natives write into: put back behind them (the game's routines keep theirs, and nobody reads the others), also when
 * one of them says no after all */
typedef struct WaKeep { u32 r[16], fr[16], sr, fpul, pr, pc; } WaKeep;
static inline void wa_keep(const Sh4 *c, WaKeep *k) {
    memcpy(k->r, c->r, 64); memcpy(k->fr, c->fr, 64); k->sr = c->sr; k->fpul = c->fpul; k->pr = c->pr; k->pc = c->pc;
}
static void wa_put_back(Sh4 *c, const WaKeep *k) {
    memcpy(c->r, k->r, 64); memcpy(c->fr, k->fr, 64); c->sr = k->sr; c->fpul = k->fpul; c->pr = k->pr; c->pc = k->pc;
}

/* May a question be answered here: the FPU as the game keeps it, r4 the question with n bytes, the stack below r15 plain */
static inline int wa_may(const Sh4 *c, u32 n) {
    const u32 S = c->r[15];
    return (c->fpscr & (FPSCR_PR | FPSCR_SZ | FPSCR_RM)) == 1u && wa_open(c->r[4], n) && !(S & 3u) && MEM_RAM(S) && WA_OFF(S) >= 0x4000u &&
           ram_unwatched(WA_OFF(S) - 256u, 256u);
}
static inline int wa_near_by(f32 v) { return fabsf(v) < WA_FAR; } /* (no number: 0) */

/* ---- 0x8C02BC60: Tails in flight ----
 *
 * The routine moves all points of the piece's model and then asks of every triangle: is it farther from the point than the
 * piece's reach? But it takes the corner from the wrong words of its frame, addresses that are next to nothing as numbers. So it
 * asks how far the point is from the middle of the world, the same for every triangle, and the reaches of the smaller sizes come from a table read
 * behind its end. When that is too far, nothing is found: known before the first point is moved. Otherwise, and when a number is
 * none, the game's own walk.
 *
 * The two words of the question are 0, r0 is 0; the matrix is pushed and popped again. A model with more points than WA_DEEP_POINTS is the game's. */
static int wa_flight(Sh4 *restrict c) {
    u32 *const r = c->r;
    const u32 q = r[4], S = r[15], depth = wa_r(WA_P(WA_DEPTH)), sp = wa_r(WA_P(WA_SP));
    if (wa_casino() || !wa_may(c, 48) || (s32)depth < 1 || (s32)depth >= (s32)wa_r(WA_P(WA_MAX)) || !wa_open(sp, 64) || !wa_in(r[5], 8)) return 0;
    const u32 model = wa_r(WA_P(r[5]) + 4);
    if (!wa_in(model, 40) || wa_r(WA_P(model) + 8) > WA_DEEP_POINTS) return 0;
    const u32 at = WA_REACHES + (((r[6] & 0x60000000u) >> 13) << 2);
    const f32 reach = wa_f(WA_P(at)), w = u2f(S - 48u - 0x3064u + 60u);
    u8 *const Q = WA_P(q);
    const f32 x = FCANON(wa_f(Q) - w), y = FCANON(wa_f(Q + 4) - w), z = FCANON(wa_f(Q + 8) - w);
    f32 s = FCANON(y * y);
    s = FCANON(x * x + s);
    s = FCANON(z * z + s);
    if (!(s > (WA_PLANT(1) ? reach * 0.5f : WA_PLANT(26) ? reach * 0.9999995f : reach))) return 0;
    wa_w(Q + 12, 0);
    wa_w(Q + 44, 0);
    memcpy(WA_P(sp), c->xf, 64);
    wa_saved(c, WA_P(S));
    wa_counted(WA_P(S), WA_P(model));
    r[0] = 0;
    c->mem_stores += 40;
    g_water_stats.flight++;
    return 60;
}

/* ---- 0x8C02CA00: how high a model lies under and over a point, as it is now ---- */
static int wa_over(Sh4 *restrict c) {
    static f32 s_ys[WA_POINTS];
    const u32 obj = c->r[5];
    if (!wa_may(c, 76)) return 0;
    const WaTab *const t = wa_sheet(obj);
    if (!t || t->good < 2u) return 0;
    const u8 *const o = WA_P(obj);
    u8 *const Q = WA_P(c->r[4]);
    const f32 qx = wa_f(Q), qy = wa_f(Q + 4), qz = wa_f(Q + 8);
    const u32 depth = wa_r(WA_P(WA_DEPTH));
    if (!wa_near_by(qx) || !wa_near_by(qy) || !wa_near_by(qz) || (s32)depth < 1 || (s32)depth >= (s32)wa_r(WA_P(WA_MAX))) return 0;
    if (!wa_same(t, o, 1) || !wa_points_kept(t, wa_r(o) & 1u ? 0.0f : wa_f(o + 12) + 0.0f, s_ys)) return 0;
    const s32 ix = wa_floor(qx), iz = wa_floor(qz);
    const f32 px = t->px, pz = t->pz, no = u2f(0x38D1B716u);
    WaHit hit[2] = {{.set = 0}, {.set = 0}};
    const u32 *const in_x = wa_slice(&t->over, 0, ix), *const in_z = wa_slice(&t->over, 1, iz);
    for (u32 word = 0; word * 32u < t->n; word++) for (u32 m = in_x[word] & in_z[word]; m; m &= m - 1u) {
        const WaTri *const q = &t->tri[word * 32u + wa_low(m)];
        if (ix < q->b.x0 || ix > q->b.x1 || iz < q->b.z0 || iz > q->b.z1) continue;
        f32 p[3][3];
        for (u32 k = 0; k < 3; k++) {
            const u32 v = q->p[q->odd && k ? 3 - k : k];
            p[k][0] = u2f(t->xz[2 * v]) + px;
            p[k][1] = s_ys[v];
            p[k][2] = u2f(t->xz[2 * v + 1]) + pz;
        }
        const f32 *const a = p[0], *const b = p[1], *const d = p[2];
        const f32 e01 = (b[2] - a[2]) * (qx - a[0]) - (b[0] - a[0]) * (qz - a[2]);
        const f32 e12 = (d[2] - b[2]) * (qx - b[0]) - (d[0] - b[0]) * (qz - b[2]);
        const f32 e20 = (a[2] - d[2]) * (qx - d[0]) - (a[0] - d[0]) * (qz - d[2]);
        if (0.0f > e01 * e12 || 0.0f > e12 * e20 || 0.0f > e01 * e20) continue;
        f32 n[3];
        wa_cross(a, b, d, n);
        if (no > n[1] * n[1]) continue;
        const f32 D = -(n[0] * a[0]) - n[1] * a[1] - n[2] * a[2];
        const f32 h = (-(n[2] * qz) - n[0] * qx - D) / n[1];
        WaHit *const w = &hit[qy > h ? 0 : 1];
        if (w->set && (w == &hit[0] ? !(h > w->h) : !(w->h > h)) && !WA_PLANT(3)) continue;
        w->set = 1;
        w->h = h;
        memcpy(w->n, n, 12);
    }
    WaKeep keep;
    wa_keep(c, &keep);
    f32 n[2][3];
    s32 a[2], b[2];
    const u32 S = c->r[15];
    for (u32 k = 0; k < 2; k++) {
        if (!hit[k].set) continue;
        wa_one_long(hit[k].n, n[k]);
        if (!wa_arcs(c, n[k], S - 48u - 0x305Cu, 0x8C02CD8Cu, 0x8C02CD9Eu, 0, 0x4622F986u, &a[k], &b[k])) { wa_put_back(c, &keep); return 0; }
    }
    wa_put_back(c, &keep);
    for (u32 k = 0; k < 2; k++) {
        u8 *const to = Q + 12 + 32 * k;
        wa_w(to, 0);
        if (hit[k].set) wa_write(to, hit[k].h, n[k], a[k], b[k], NULL);
    }
    wa_saved(c, WA_P(S));
    wa_counted(WA_P(S), WA_P(t->model));
    c->mem_stores += 2;
    c->r[0] = (u32)(hit[0].set | hit[1].set);
    g_water_stats.over++;
    return 400;
}

/* the node of the piece `key`, the last one made first; NULL: none */
static u8 *wa_node(u32 key) {
    u32 n = 0;
    for (u32 at = wa_r(WA_P(WA_NODES)); at && n < 193u; at = wa_r(WA_P(at)), n++)
        if (wa_r(WA_P(at) + 8) == key) return WA_P(at);
    return NULL;
}

/* ---- 0x8C02D2E0: the heights in a piece's list, the next one above the point and the next one below it ---- */
static inline f32 wa_edge(const f32 *a, const f32 *b, f32 qx, f32 qz) { /* 0x8C02D2B2 */
    return (-a[0] + qx) * (b[2] - a[2]) - (-a[2] + qz) * (b[0] - a[0]);
}
typedef struct WaTaken { WaHit hit[2]; WaTook took[WA_TOOK]; u32 n; int edges; } WaTaken;
static inline __attribute__((always_inline)) void wa_height(const WaMid *restrict m, const u32 rec, const f32 *restrict q, WaTaken *restrict g) {
    const u8 *const e = WA_P(rec);
    const f32 lim = m->r2 + (WA_PLANT(10) ? 0.0f : 900.0f), dx = m->x - q[0], dy = m->y - q[1], dz = m->z - q[2];
    f32 s = dx * dx;
    if (s > lim) return;
    s = dy * dy + s;
    if (s > lim) return;
    s = dz * dz + s;
    if (s > lim) return;
    f32 p[9];
    memcpy(p, e + 24, 36);
    const f32 *const a = p, *const b = p + 3, *const d = p + 6;
    const f32 e01 = wa_edge(a, b, q[0], q[2]), e12 = wa_edge(b, d, q[0], q[2]);
    if (!(e01 * e12 > 0.0f)) return;
    const f32 e20 = wa_edge(d, a, q[0], q[2]);
    if (!(e12 * e20 > 0.0f)) return;
    g->edges = 1;
    const f32 ux = b[0] - a[0], uy = b[1] - a[1], uz = b[2] - a[2], vx = d[0] - a[0], vy = d[1] - a[1], vz = d[2] - a[2];
    const f32 n[3] = {uy * vz - uz * vy, uz * vx - ux * vz, ux * vy - uy * vx};
    if (!(n[1] * n[1] > u2f(0x38D1B717u))) return;
    const f32 D = -wa_dot3(n, a);
    const f32 h = -((q[0] * n[0] + q[2] * n[2]) + D) / n[1];
    WaHit *const w = &g->hit[h > q[1] ? 1 : 0];
    if (w->set && (w == &g->hit[1] ? h > w->h : !(h > w->h))) return;
    w->set = 1;
    w->h = h;
    WaTook *const k = &g->took[g->n < WA_TOOK ? g->n : 0];
    g->n++;
    k->h = h;
    k->edges = FCANON(e12 * e20);
    k->slot = h > q[1] ? 1 : 0;
    memcpy(k->n, n, 12);
}
/* No triangle has the point inside: is one of those that the game comes by at least near enough for it to look? */
static __attribute__((noinline)) int wa_looked(WaTab *t, const f32 *q, const u32 from, const u32 to) {
    const f32 span2 = !t->stale ? 0.0f : t->span2 < 0.0f ? wa_span2(t) : t->span2;
    for (u32 i = from; i < to; i++) {
        const WaMid *const m = &t->mid[i];
        const f32 x = m->x - q[0], z = m->z - q[2];
        if (t->stale && t->late[i].stamp != t->stamp) {
            const u32 far = t->late[i].far;
            if (x * x + z * z > (span2 + 4.0f * (f32)(s32)far) * 1.0001f + 900.2f && far != 65535u) continue;
            wa_one(t, i);
        }
        const f32 lim = m->r2 + 900.0f, y = m->y - q[1];
        f32 s = x * x;
        if (s > lim) continue;
        s = y * y + s;
        if (s > lim) continue;
        s = z * z + s;
        if (!(s > lim)) return 1;
    }
    return 0;
}

static int wa_heights(Sh4 *restrict c) {
    if (!wa_may(c, 76)) return 0;
    u8 *const Q = WA_P(c->r[4]), *const N = wa_node(c->r[5]);
    const f32 q[3] = {wa_f(Q), wa_f(Q + 4), wa_f(Q + 8)};
    if (!N || !wa_near_by(q[0]) || !wa_near_by(q[1]) || !wa_near_by(q[2]) || g_code_line[WA_OFF(WA_ANY) >> 5]) return 0;
    WaTab *const t = wa_tab_or_still(N);
    const f32 w = wa_f(N + 40), lo = q[2] - w, hi = q[2] + w;
    if (!t || !(lo <= hi) || !wa_near_by(w)) return 0;
    WaTaken g;
    g.hit[0].set = g.hit[1].set = 0;
    g.n = 0;
    g.edges = 0;
    const s32 ix = wa_floor(q[0]), iz = wa_floor(q[2]);
    const u32 n = t->n;
    const WaMid *const mid = t->mid;
    const WaBox *const box = t->box;
    const u32 *const in_x = wa_slice(&t->grid, 0, ix), *const in_z = wa_slice(&t->grid, 1, iz);
    const s32 klo = wa_key(lo), khi = wa_key(hi);
    const int forward = !(lo > mid[0].z) || mid[n - 1].z > hi;
    if (forward) {        /* forward, from wa_first(lo) up to the first middle beyond the window, wa_first(hi) */
        for (u32 word = 0; word * 32u < n; word++) for (u32 m = in_x[word] & in_z[word]; m; m &= m - 1u) {
            const u32 i = word * 32u + wa_low(m);
            const WaBox *const b = &box[i];
            if (ix < b->x0 || ix > b->x1 || iz < b->z0 || iz > b->z1 || t->up[i] < klo || t->up[i] >= khi) continue;
            wa_need(t, i);
            wa_height(&mid[i], t->rec[i], q, &g);
        }
    } else {                                            /* backward, down to the last one before it, wa_last(lo) */
        for (u32 word = (n + 31u) >> 5; word--;) for (u32 m = in_x[word] & in_z[word]; m;) {
            const u32 k = 31u - (u32)__builtin_clz(m), i = word * 32u + k;
            const WaBox *const b = &box[i];
            m ^= 1u << k;
            if (ix < b->x0 || ix > b->x1 || iz < b->z0 || iz > b->z1 || t->down[i] < klo) continue;
            wa_need(t, i);
            wa_height(&mid[i], t->rec[i], q, &g);
        }
    }
    if (UNLIKELY(g.n > WA_TOOK)) return 0;
    WaKeep keep;
    wa_keep(c, &keep);
    const u32 flags = wa_r(N + 12), S = c->r[15];
    f32 one[2][3];
    s32 a[2] = {0, 0}, b[2] = {0, 0};
    c->r[13] = flags;
    c->r[14] = c->r[4];
    c->fr[14] = f2u(w);
    for (u32 i = 0; i < g.n; i++) {
        const WaTook *const k = &g.took[i];
        c->fr[12] = f2u(k->edges);
        c->fr[15] = f2u(k->h);
        wa_one_long(k->n, one[k->slot]);
        if (!wa_arcs(c, one[k->slot], S - 64u, 0x8C02D4E0u, 0x8C02D4FAu, 1, 0x4622F800u, &a[k->slot], &b[k->slot])) { wa_put_back(c, &keep); return 0; }
    }
    wa_put_back(c, &keep);
    {                                                       /* the frame; each triangle that it looks at closely puts the same words behind it */
        const u32 *const r = c->r, *const fr = c->fr;
        const u32 f[9] = {fr[12], fr[13], fr[14], fr[15], c->pr, r[11], r[12], r[13], r[14]};
        const f32 inner[6] = {lo, hi, q[0], q[1], q[2], 900.0f};
        u8 *const s = WA_P(S);
        memcpy(__builtin_assume_aligned(s - 36, 4), f, 36);
        if (g.edges) memcpy(__builtin_assume_aligned(s - 64, 4), inner, 24);
        if (g.edges || (!WA_PLANT(22) && wa_looked(t, q, forward ? wa_first(t, klo) : wa_last(t, klo), forward ? wa_first(t, khi) : n)))
            wa_w(s - 40, forward ? 0x8C02D398u : 0x8C02D3E6u);
    }
    /* (the game puts the two limits where a height goes, and a hit over them) */
    wa_w(Q + 12, 0);
    wa_w(Q + 44, 0);
    wa_wf(Q + 28, q[1] + -220.0f);
    wa_wf(Q + 60, q[1] + 220.0f);
    for (u32 k = 0; k < 2; k++) if (g.hit[k].set) wa_write(Q + 12 + 32 * k, g.hit[k].h, one[k], a[k], b[k], &flags);
    c->r[0] = (u32)(g.hit[0].set | g.hit[1].set);
    wa_w(WA_P(WA_ANY), c->r[0]);
    c->mem_stores += 5;
    g_water_stats.heights++;
    return 400;
}

/* ---- 0x8C029400: what stands around a point, in six directions ---- */

typedef struct WaWays {
    WaHit hit[6];
    WaTook took[WA_TOOK];
    u32 n;
    /* and what stays in the routine's frame: the height of the last triangle with the point inside, for each of the three planes, the first
     * number of its normal in the second one, the normal of the last one of all */
    u32 seen;
    f32 at[3], x, last[3];
    int taken;                  /* it was taken: its normal is one long */
    const u8 *near;             /* the last triangle that was near enough to look at */
} WaWays;

/* One direction's test, u and v the plane, w across it: k of the six results is the one in front, k + 1 the one behind */
static inline __attribute__((always_inline)) void wa_way(const f32 *a, const f32 *b, const f32 *d, const f32 *q, const u32 u, const u32 v, const u32 w,
                                                         const u32 first, const u32 second, const u32 rec, WaWays *g) {
    const f32 e01 = (b[u] - a[u]) * (q[v] - a[v]) - (b[v] - a[v]) * (q[u] - a[u]);
    const f32 e12 = (d[u] - b[u]) * (q[v] - b[v]) - (d[v] - b[v]) * (q[u] - b[u]);
    const f32 e20 = (a[u] - d[u]) * (q[v] - d[v]) - (a[v] - d[v]) * (q[u] - d[u]);
    if (0.0f > e01 * e12 || 0.0f > e12 * e20 || 0.0f > e01 * e20) return;
    f32 *const n = g->last;
    wa_cross(a, b, d, n);
    g->taken = 0;
    g->seen |= 8u;
    if (w == 0) { g->x = n[0]; g->seen |= 16u; }
    if (u2f(0x38D1B716u) > n[w] * n[w]) return;
    const f32 D = -(n[0] * a[0]) - n[1] * a[1] - n[2] * a[2];
    const f32 h = (-(n[first] * q[first]) - n[second] * q[second] - D) / n[w];
    static const u8 k_at[3] = {0, 2, 4};
    const u32 slot = k_at[w] + (q[w] > h ? 0u : 1u);
    WaHit *const r = &g->hit[slot];
    g->at[w] = h;
    g->seen |= 1u << w;
    if (r->set && (q[w] > h ? !(h > r->h) : !(r->h > h))) return;
    r->set = 1;
    r->h = h;
    WaTook *const k = &g->took[g->n < WA_TOOK ? g->n : 0];
    g->n++;
    g->taken = 1;
    k->h = h;
    k->rec = rec;
    k->slot = slot;
    k->way = w;
    memcpy(k->n, n, 12);
}
static inline int wa_within(const u8 *e, const f32 *q) {     /* its first corner is near enough for the game to look at it */
    const f32 x = wa_f(e + 24) - q[0], y = wa_f(e + 28) - q[1], z = wa_f(e + 32) - q[2];
    f32 s = y * y;
    s = x * x + s;
    s = z * z + s;
    return !(s > u2f(0x473D1000u));
}
/* A triangle, in the directions (WA_CAN_...) in which it can pass */
static void wa_ways_one(const u32 rec, const f32 *restrict q, const u32 which, WaWays *restrict g) {
    const u8 *const e = WA_P(rec);
    f32 p[9];
    if (!wa_within(e, q)) return;
    memcpy(p, e + 24, 36);
    if (which & WA_CAN_Z) wa_way(p, p + 3, p + 6, q, 0, 1, 2, 0, 1, rec, g);
    if (which & WA_CAN_X) wa_way(p, p + 3, p + 6, q, 1, 2, 0, 1, 2, rec, g);
    if (which & WA_CAN_Y) wa_way(p, p + 3, p + 6, q, 2, 0, 1, 2, 0, rec, g);
}

/* A triangle that stands on its edge in one of the three planes is a line there: it never answers, but a point on that line can still pass the
 * three tests of its sides, and then the game works out the normal and keeps it in its frame. So a question on such a line looks at every triangle
 * near it. The tests' error is that of wa_room: 4 * 2^-24 of the longest side there times twice 220, and the double area is below a
 * hundredth: a point that passes lies no farther from the line than three times the one and once the other over the side's length. */
typedef struct WaLine { f32 u0, v0, a, b, far; u32 u; } WaLine;
#define WA_LINES 96u
static int wa_line(WaLine *l, const f32 *p, const u32 u) { /* u: the plane's first number, 0 for WA_CAN_Z, 1 for _X, 2 for _Y */
    const u32 v = u == 2u ? 0u : u + 1u;
    f32 most = 0.0f, a = 0.0f, b = 0.0f;
    for (u32 k = 0; k < 3; k++) {
        const f32 *const s = p + 3 * k, *const e = p + 3 * ((k + 1) % 3);
        const f32 du = e[u] - s[u], dv = e[v] - s[v], d = du * du + dv * dv;
        if (d > most) { most = d; a = -dv; b = du; }
    }
    const f32 len = sqrtf(most);
    if (!(len > 0.001f)) return 0;                          /* a point: no direction */
    *l = (WaLine){p[u], p[v], a / len, b / len, 0.0104f / len + 0.003f, u};
    return 1;
}
/* The lines of a piece, each one once. 0: no room, or one that is hardly a line. */
static int wa_lines(WaTab *t) {
    static WaLine s_line[WA_LINES];
    for (u32 i = 0; i < t->n; i++) for (u32 k = 0; k < 3; k++) {
        if ((t->tall[i].can | t->tall[i].can >> WA_CAN_ANY) >> k & 1u) continue;
        f32 p[9];
        memcpy(p, WA_P(t->rec[i]) + 24, 36);
        WaLine l;
        if (!wa_line(&l, p, k)) return 0;
        u32 j = 0;
        for (; j < t->lines; j++) {                         /* the same line, or the other way round: then the farther reach of the two */
            WaLine *const m = &s_line[j];
            if (m->u != l.u || fabsf(m->a * l.b - m->b * l.a) > 2e-6f || fabsf(m->a * (l.u0 - m->u0) + m->b * (l.v0 - m->v0)) > 0.001f) continue;
            if (l.far > m->far) m->far = l.far;
            break;
        }
        if (j < t->lines) continue;
        if (j == WA_LINES) return 0;
        s_line[t->lines++] = l;
    }
    if (!(t->line = (WaLine *)wa_room_for(t->lines * sizeof *t->line))) return 0;
    memcpy(t->line, s_line, t->lines * sizeof *t->line);
    return 1;
}

static inline int wa_near_box(const WaBox *b, const s32 ix, const s32 iz) { return ix + 222 >= b->x0 && ix - 222 <= b->x1 && iz + 222 >= b->z0 && iz - 222 <= b->z1; }
static void wa_ways_by_grid(const WaTab *restrict t, const f32 *restrict q, WaWays *restrict g) {
    const s32 ix = wa_floor(q[0]), iy = wa_floor(q[1]), iz = wa_floor(q[2]);
    const u32 *const in_x = wa_slice(&t->grid, 0, ix), *const in_z = wa_slice(&t->grid, 1, iz), *const in_y = wa_slice(&t->grid, 2, iy);
    for (u32 word = 0; word * 32u < t->n; word++)
    for (u32 xs = in_x[word], ys = in_y[word], zs = in_z[word], m = (xs & ys & t->can[0][word]) | (ys & zs & t->can[1][word]) |
             (zs & xs & t->can[2][word]) | (xs & ys & zs & t->can[3][word]); m; m &= m - 1u) {
        const u32 i = word * 32u + wa_low(m);
        const WaBox *const b = &t->box[i];
        const WaTall *const y = &t->tall[i];
        const u32 x_in = ix >= b->x0 && ix <= b->x1, y_in = iy >= y->y0 && iy <= y->y1, z_in = iz >= b->z0 && iz <= b->z1;
        const u32 which = (y->can & ((x_in & y_in ? WA_CAN_Z : 0u) | (y_in & z_in ? WA_CAN_X : 0u) | (z_in & x_in && !WA_PLANT(11) ? WA_CAN_Y : 0u))) |
                          (x_in & y_in & z_in ? y->can >> WA_CAN_ANY : 0u);
        if (which) wa_ways_one(t->rec[i], q, which, g);
    }
}

static int wa_ways(Sh4 *restrict c) {
    if (!wa_may(c, 204)) return 0;
    u8 *const Q = WA_P(c->r[4]), *const N = wa_node(c->r[5]);
    const f32 q[4] = {wa_f(Q), wa_f(Q + 4), wa_f(Q + 8), wa_f(Q)};
    if (!N || !wa_near_by(q[0]) || !wa_near_by(q[1]) || !wa_near_by(q[2])) return 0;
    const WaTab *const t = wa_tab_or_still(N);
    if (!t || t->kind != WA_STILL || !t->line) return 0;
    WaWays g;
    for (u32 k = 0; k < 6; k++) g.hit[k].set = 0;
    g.n = g.seen = 0;
    g.taken = 0;
    const s32 ix = wa_floor(q[0]), iz = wa_floor(q[2]);
    u32 l = 0;
    while (l < t->lines && fabsf(t->line[l].a * (q[t->line[l].u] - t->line[l].u0) + t->line[l].b * (q[t->line[l].u + 1u] - t->line[l].v0)) > t->line[l].far) l++;
    if (LIKELY(l == t->lines) || WA_PLANT(24)) wa_ways_by_grid(t, q, &g);
    else for (u32 i = 0; i < t->n; i++) if (wa_near_box(&t->box[i], ix, iz)) wa_ways_one(t->rec[i], q, WA_CAN_Z | WA_CAN_X | WA_CAN_Y, &g);
    if (UNLIKELY(g.n > WA_TOOK)) return 0;
    g.near = NULL;
    for (u32 i = t->n; i--;) {                              /* the list goes by z: soon found */
        const u8 *const e = WA_P(t->rec[i]);
        if (!wa_near_box(&t->box[i], ix, iz) || !wa_within(e, q)) continue;
        g.near = e;
        if (!WA_PLANT(23)) break;
    }
    WaKeep keep;
    wa_keep(c, &keep);
    static const u32 k_pr[3][2] = {{0x8C0298F4u, 0x8C029906u}, {0x8C029A84u, 0x8C029A96u}, {0x8C029714u, 0x8C029726u}};
    const u32 flags = wa_r(N + 12), S = c->r[15], sp = S - 100u;
    f32 one[6][3];
    s32 a[6], b[6];
    c->r[14] = c->r[4];
    c->fr[12] = 0x38D1B716u;
    c->fr[13] = WA_ONE;
    c->fr[14] = 0x4622F986u;
    c->fr[15] = 0;
    for (u32 i = 0; i < g.n; i++) {
        const WaTook *const k = &g.took[i];
        const u32 s = k->slot;
        c->r[13] = k->rec + 24u;
        wa_one_long(k->n, one[s]);
        if (g.taken && i == g.n - 1u) memcpy(g.last, one[s], 12);
        if (!wa_arcs(c, one[s], sp, k_pr[k->way][0], k_pr[k->way][1], 0, 0x4622F986u, &a[s], &b[s])) { wa_put_back(c, &keep); return 0; }
    }
    wa_put_back(c, &keep);
    {                                                       /* the frame */
        u8 *const f = WA_P(sp);
        wa_saved(c, WA_P(S));
        if (g.seen & 2u) wa_wf(f, g.at[1]);
        if (g.seen & 1u) wa_wf(f + 4, g.at[0]);
        if (g.seen & 4u) wa_wf(f + 8, g.at[2]);
        if (g.seen & 16u) wa_wf(f + 12, g.x);
        wa_w(f + 16, flags);
        wa_w(f + 20, 0);
        if (g.near) {
            wa_w(f + 24, wa_r(g.near + 48));
            wa_wf(f + 28, q[1]);
            wa_w(f + 32, wa_r(g.near + 56));
        }
        wa_w(f + 36, g.n != 0);
        if (g.seen & 8u) memcpy(__builtin_assume_aligned(f + 40, 4), g.last, 12);
    }
    for (u32 k = 0; k < 6; k++) {
        u8 *const to = Q + 12 + 32 * k;
        wa_w(to, 0);
        wa_wf(to + 16, q[k >> 1] + (k & 1u ? -220.0f : 220.0f));
        if (g.hit[k].set) wa_write(to, g.hit[k].h, one[k], a[k], b[k], &flags);
    }
    c->mem_stores += 12;
    c->r[0] = g.n != 0;
    g_water_stats.ways++;
    return 800;
}

/* ---- 0x8C028BFE: the triangles near a sphere ---- */
typedef struct WaNear { f32 q[3], r2; u32 n; int back; } WaNear; /* back: the last piece was gone through from its end */

static inline __attribute__((always_inline)) int wa_close(const WaMid *restrict m, const WaNear *restrict g) {
    const f32 lim = (g->r2 + m->r2) * 1.3f, x = m->x - g->q[0], y = m->y - g->q[1], z = m->z - g->q[2];
    f32 s = x * x;
    if (s > lim) return 0;
    s = y * y + s;
    if (s > lim) return 0;
    s = z * z + s;
    return !(s > lim);
}

/* The list's next place. 0: it is full. */
static inline __attribute__((always_inline)) int wa_hit(WaNear *restrict g, u8 *restrict N, u32 rec) {
    u8 *const at = WA_P(WA_HITS) + 4u + 4u * g->n;
    if (!wa_r(N + 28)) wa_w(N + 28, WA_HITS + 4u + 4u * g->n);
    wa_w(N + 36, wa_r(N + 36) + 1u);
    wa_w(at, rec);
    return ++g->n < WA_HITS_MAX;
}

/* One piece by its table: forward from the first middle in the window, or backward from the last triangle, as the game goes */
static inline __attribute__((always_inline)) int wa_near_one(WaNear *restrict g, u8 *restrict N, WaTab *t, const u32 i, const f32 most) {
    const WaMid *const m = &t->mid[i];
    if (t->stale && t->late[i].stamp != t->stamp) {     /* too far in the plane, whatever its heights are? */
        const f32 x = m->x - g->q[0], z = m->z - g->q[2];
        const u32 far = t->late[i].far;
        if (x * x + z * z > most + 5.201f * (f32)(s32)far && far != 65535u) return 1;
        if (!WA_PLANT(15) || g->n < 4) wa_one(t, i);
    }
    return LIKELY(!wa_close(m, g)) || wa_hit(g, N, t->rec[i]);
}
static int wa_near_tab(WaNear *restrict g, u8 *restrict N, WaTab *t, f32 lo, f32 hi) {
    const WaMid *const mid = t->mid;
    const u32 n = t->n;
    const f32 most = t->stale ? (g->r2 + (t->span2 < 0.0f ? wa_span2(t) : t->span2)) * 1.3001f : 0.0f;
    u32 i = 0;
    if (lo > mid[0].z && mid[n - 1].z > hi) i = wa_first(t, wa_key(lo) + 1);
    if (mid[i].z > lo) {
        for (const u32 end = wa_first(t, wa_key(WA_PLANT(7) ? hi - 24.0f : hi)); i < end; i++)
            if (UNLIKELY(!wa_near_one(g, N, t, i, most))) return 0;
    } else {
        const u32 end = wa_last(t, wa_key(lo) + 1);
        g->back = 1;
        for (i = n; i-- > end;)
            if (UNLIKELY(!wa_near_one(g, N, t, i, most))) return 0;
    }
    return 1;
}
/* and one without: the game's walk over its records */
static int wa_near_list(WaNear *restrict g, u8 *restrict N, f32 lo, f32 hi) {
    const u32 last = wa_r(N + 20);
    u32 at = wa_r(N + 16);
    WaMid m;
    if (lo > wa_f(WA_P(at) + 16) && wa_f(WA_P(last) + 16) > hi)
        while (at && !(wa_f(WA_P(at) + 16) > lo)) at = wa_r(WA_P(at));
    if (at && wa_f(WA_P(at) + 16) > lo) {
        for (; at && hi > wa_f(WA_P(at) + 16); at = wa_r(WA_P(at))) {
            memcpy(&m, WA_P(at) + 8, 16);
            if (UNLIKELY(wa_close(&m, g)) && !wa_hit(g, N, at)) return 0;
        }
    } else {
        g->back = 1;
        for (at = last; at && wa_f(WA_P(at) + 16) > lo; at = wa_r(WA_P(at) + 4)) {
            memcpy(&m, WA_P(at) + 8, 16);
            if (UNLIKELY(wa_close(&m, g)) && !wa_hit(g, N, at)) return 0;
        }
    }
    return 1;
}

/* All of the routine: its frame, its call for the pieces near (0x8C0522C0, a whole function), the walk. 0: left to the game, nothing done;
 * -1: the game goes on at c->pc with the state in c. */
static int wa_near(Sh4 *restrict c) {
    u32 *const r = c->r, *const fr = c->fr;
    const u32 q = r[4], S = r[15], sp = S - 40u, was_pr = c->pr;
    if (!wa_may(c, 28) || !whole_may(c, sp) || !g_whole_n) return 0;
    const u8 *const Q = WA_P(q);
    for (u32 k = 0; k < 7; k++) if (!wa_near_by(wa_f(Q + 4 * k))) return 0;
    const u32 hits = WA_OFF(WA_HITS);
    if (!ram_unwatched(hits, 4u + 4u * WA_HITS_MAX)) return 0;
    u32 at, count = 0;
    for (at = wa_r(WA_P(WA_NODES)); at; at = wa_r(WA_P(at)))
        if (++count > 192u || !wa_open(at, 64) || !wa_rec(wa_r(WA_P(at) + 16)) || !wa_rec(wa_r(WA_P(at) + 20)) ||
            !wa_near_by(wa_f(WA_P(at) + 40))) return 0;
    /* the frame, and what the game holds in its registers at the call */
    u8 *const f = WA_P(sp);
    const u32 kept[10] = {was_pr, fr[14], fr[15], r[8], r[9], r[10], r[11], r[12], r[13], r[14]};
    memcpy(f, kept, 40);
    WaNear g;
    const f32 v[3] = {wa_f(Q + 16), wa_f(Q + 20), wa_f(Q + 24)};
    const f32 reach = sqrtf(wa_dot3(v, v)) + wa_f(Q);
    memcpy(g.q, Q + 4, 12);
    g.r2 = reach * reach;
    g.n = 0;
    r[15] = sp;
    r[11] = 0; r[12] = q; r[13] = WA_HITS; r[14] = WA_HITS + 4u;
    fr[14] = f2u(reach); fr[15] = f2u(g.r2);
    fr[4] = f2u(g.q[0]); fr[5] = f2u(g.q[1]); fr[6] = f2u(g.q[2]); fr[7] = wa_r(Q);
    wa_w(WA_P(WA_HITS), 0);
    c->mem_stores += 11;
    c->pr = 0x8C028C3Eu;
    const s32 left = whole_out_at(c, 0x8C0522C0u, 0x8C028C3Eu, c->slice_left - 40);
    if (UNLIKELY(left == WHOLE_LEFT)) return -1;
    if (!WA_PLANT(20)) r[15] = sp;      /* (a whole function leaves r15 at its own frame: its caller sets it, and here that is this one) */
    c->slice_left = left;
    if (UNLIKELY(left < WHOLE_ROOM) || UNLIKELY(c->irq_dirty) || UNLIKELY(c->pr != 0x8C028C3Eu)) { c->pc = 0x8C028C3Eu; return -1; }

    const u8 *const L = WA_P(WA_LISTED);
    s16 listed;
    memcpy(&listed, L, 2);
    int room = 1;
    for (at = wa_r(WA_P(WA_NODES)); at && room; at = wa_r(WA_P(at))) {
        u8 *const N = WA_P(at);
        const u32 key = wa_r(N + 8);
        wa_w(N + 28, 0);
        wa_w(N + 36, 0);
        s32 k = 0;
        while (k < listed && wa_r(L + 8 + 12 * k) != key) k++;
        if (k >= listed) continue;
        const f32 w = wa_f(N + 40), lo = g.q[2] - w - reach, hi = w + reach + g.q[2];
        WaTab *const t = lo < hi ? wa_tab_or_still(N) : NULL;
        g.back = 0;
        room = t ? wa_near_tab(&g, N, t, lo, hi) : wa_near_list(&g, N, lo, hi);
        if (WA_PLANT(6) && g.n > 1) { u8 *const p = WA_P(WA_HITS); const u32 a = wa_r(p + 4); wa_w(p + 4, wa_r(p + 8)); wa_w(p + 8, a); }
    }
    wa_w(WA_P(WA_HITS), g.n);
    c->mem_stores += 2;
    g_water_stats.near++;
    if (UNLIKELY(!room) && (s8)*WA_P(WA_HITS_FULL) >= 0) {  /* the list is full: the game says so, and ends (each of its two walks has its own call) */
        r[8] = 0x8C640862u; r[9] = WA_HITS_FULL; r[10] = 0x20015u; r[14] = WA_HITS + 4u + 4u * g.n;
        c->pc = g.back ? 0x8C028DF6u : 0x8C028D32u;
        return -1;
    }
    fr[14] = kept[1]; fr[15] = kept[2];
    memcpy(&r[8], &kept[3], 28);
    r[15] = S;
    r[0] = g.n;
    c->pr = was_pr;
    return 400;
}

/* ---- the places ---- */

/* What stands at a question behind the native, as keymix_behind (keymix.c) */
static void wa_behind(Sh4 *restrict c) {
    static struct { RecompFront real; u32 gen; } behind[16];
    const u32 k = (c->pc >> 9 ^ c->pc >> 3) & 15u;      /* (a place of its own for each of the eight) */
    RecompFront *const real = &behind[k].real;
    if (real->pc != c->pc || behind[k].gen != c->code_gen) {
        recomp_lookup_behind(c->pc, real);
        if (real->n != RECOMP_NONE) real->fn = whole_pick(c->pc, real->fn);
        behind[k].gen = c->code_gen;
    }
    if (real->n <= c->slice_left) { const RecompFn f = real->fn; WH_SET(c, WH_GET(real)); RECOMP_MUSTTAIL return f(c); }
    const RecompFront *const fit = recomp_lookup_fit(c->pc, c->slice_left);
    if (fit) { const RecompFn f = fit->fn; WH_SET(c, WH_GET(fit)); RECOMP_MUSTTAIL return f(c); }
    WH_SET(c, WH_INT);
    sh4_step1(c);
}

/* A question's native: its answer is a return to the caller */
#define WA_DOOR(name, answer, at, bit) static void name(Sh4 *restrict c) { \
    WA_WATCH(c, at, WA_BEFORE); \
    const int n = (g_water & (bit)) && LIKELY(!NOFIT(c->slice_left < 1024)) ? answer(c) : 0; \
    if (UNLIKELY(n <= 0)) { \
        if (UNLIKELY(g_wa.late) && at != WA_AT_FLIGHT && at != WA_AT_OVER) wa_settle_all();   /* the game's own code goes on there */ \
        WA_WATCH(c, at, n ? WA_LEFT : WA_DECLINED); \
        if (n) RECOMP_NEXT(c); \
        g_water_stats.declined++; \
        RECOMP_MUSTTAIL return wa_behind(c); \
    } \
    c->slice_left -= n; \
    NATIVE_INSNS(c, n); \
    c->pc = c->pr; \
    WA_WATCH(c, at, WA_AFTER); \
    RECOMP_RPOPF(c); \
}
WA_DOOR(wa_near_door, wa_near, WA_AT_NEAR, WA_LISTS)
WA_DOOR(wa_ways_door, wa_ways, WA_AT_WAYS, WA_LISTS)
WA_DOOR(wa_heights_door, wa_heights, WA_AT_HEIGHTS, WA_LISTS)
WA_DOOR(wa_over_door, wa_over, WA_AT_OVER, WA_OVER)
WA_DOOR(wa_flight_door, wa_flight, WA_AT_FLIGHT, WA_FLIGHT)

/* The other three that go through a piece's records, and a question that has no answer here: every record is made whole, and the game goes on */
static void wa_reader_door(Sh4 *restrict c) {
    wa_settle();
    RECOMP_MUSTTAIL return wa_behind(c);
}

/* The near list called by a whole function in C (core/whole.h g_whole_near): as its door */
static s32 water_near_whole(Sh4 *c, s32 left, u8 *sph, WholeFn fn) {
    const u32 sp = 0x8C000000u + (u32)(sph - g_ram_arr);
    c->r[15] = sp;
    c->slice_left = left;
    c->pc = WA_AT_NEAR;
    WA_WATCH(c, WA_AT_NEAR, WA_BEFORE);
    const int n = g_water & WA_LISTS ? wa_near(c) : 0;
    if (UNLIKELY(n <= 0)) {
        wa_settle();
        WA_WATCH(c, WA_AT_NEAR, n ? WA_LEFT : WA_DECLINED);
        if (n) return WHOLE_LEFT;
        g_water_stats.declined++;
        return fn(c, left, sph);
    }
    c->slice_left -= n;
    NATIVE_INSNS(c, n);
    c->pc = c->pr;
    WA_WATCH(c, WA_AT_NEAR, WA_AFTER);
    return c->slice_left;
}

/* The game's code that the answers stand for: the native is there while all of it is the known one */
typedef struct WaCode { u32 lo, bytes, hash; } WaCode;
#define WA(what, lo, bytes, hash) {lo, bytes, hash}
static const WaCode k_wa_flight[] = {
    WA(the routine, 0x8C02BC60u, 0x4A0u, 0x66AB1A31u),
    WA(the matrix pushed, 0x8C639BB0u, 0x80u, 0xCCB17DEBu),
    WA(and popped, 0x8C639AD8u, 0x40u, 0x7ED0E4CFu),
};
static const WaCode k_wa_over[] = {
    WA(the routine, 0x8C02CA00u, 0x418u, 0x75F79D5Eu),
    WA(the normal, 0x8C027360u, 0x42u, 0xE5DABB6Fu),
    WA(the points moved, 0x8C0273A2u, 0x116u, 0x4DD01B62u),
    WA(the points copied, 0x8C0274B8u, 0x128u, 0xC6568E39u),
    WA(the points put elsewhere, 0x8C0275E0u, 0x120u, 0x7634C63Cu),
    WA(the matrix pushed, 0x8C639BB0u, 0x80u, 0xCCB17DEBu),
    WA(and popped, 0x8C639AD8u, 0x40u, 0x7ED0E4CFu),
    WA(the unit matrix, 0x8C63A820u, 0x20u, 0xAC1843B2u),
    WA(a place, 0x8C63A744u, 0x30u, 0x287D7E25u),
    WA(a scale, 0x8C63A52Cu, 0x40u, 0x2C75CA40u),
    WA(a point, 0x8C638E0Cu, 0x58u, 0x7F1DCED0u),
    WA(a length, 0x8C63A69Cu, 0x10u, 0x5A8895DCu),
    WA(made one, 0x8C63A88Cu, 0x20u, 0x73E97A99u),
};
static const WaCode k_wa_near[] = {
    WA(the routine, 0x8C028BFEu, 0x246u, 0x9F14A0B5u),
    WA(a length, 0x8C63A69Cu, 0x10u, 0x5A8895DCu),
};
static const WaCode k_wa_ways[] = {
    WA(the routine, 0x8C029400u, 0x24Cu, 0xD275279Bu),
    WA(the second part, 0x8C029660u, 0x4Eu, 0x7C7BB709u),
    WA(its constants, 0x8C0296C0u, 8u, 0xE81F6C70u),
    WA(the third part, 0x8C0296E0u, 0x1AAu, 0xD6A8AED5u),
    WA(the fourth part, 0x8C0298A0u, 0x22Cu, 0x80221697u),
    WA(its constants, 0x8C029AE0u, 0x14u, 0x500970EDu),
    WA(the normal, 0x8C027360u, 0x42u, 0xE5DABB6Fu),
    WA(a length, 0x8C63A69Cu, 0x10u, 0x5A8895DCu),
    WA(made one, 0x8C63A88Cu, 0x20u, 0x73E97A99u),
};
static const WaCode k_wa_heights[] = {
    WA(the routine and its three small ones, 0x8C02D278u, 0x2C8u, 0xA738BCB7u),
    WA(its constants, 0x8C02D960u, 0x10u, 0x23D411C6u),
};
static const WaCode k_wa_arcs[] = {
    WA(asin and atan2 with their error words, 0x8C10CF98u, 0xA0u, 0xE1B05D0Eu),
    WA(asin, 0x8C10E4ECu, 0xF4u, 0x977C5D5Fu),
    WA(atan2, 0x8C10E5E0u, 0x58u, 0x05D3F207u),
    WA(atan, 0x8C10EEC4u, 0x1E0u, 0x9D423D7Eu),
    WA(the scaling they call, 0x8C10E6F8u, 0xC0u, 0xA9157630u),
    WA(their polynomial and split, 0x8C10FAD4u, 0x128u, 0x5FD5A052u),
    WA(their floor, 0x8C16012Cu, 0x54u, 0x3039A1ACu),
    WA(their constants, 0x8C1602C4u, 0x30u, 0xA62DDEC0u),
};
#undef WA
#define WA_ROWS(a) (sizeof(a) / sizeof((a)[0]))
#define WA_MOST 13u
_Static_assert(WA_ROWS(k_wa_over) <= WA_MOST && WA_ROWS(k_wa_ways) <= WA_MOST && WA_ROWS(k_wa_arcs) <= WA_MOST, "k_place's verdicts");
static const struct { u32 pc; RecompFn fn; const WaCode *code; u8 n, bit, arcs; } k_place[] = {
    {WA_AT_FLIGHT, wa_flight_door, k_wa_flight, WA_ROWS(k_wa_flight), WA_FLIGHT, 0},
    {WA_AT_OVER, wa_over_door, k_wa_over, WA_ROWS(k_wa_over), WA_OVER, 1},
    {WA_AT_NEAR, wa_near_door, k_wa_near, WA_ROWS(k_wa_near), WA_LISTS, 0},
    {WA_AT_WAYS, wa_ways_door, k_wa_ways, WA_ROWS(k_wa_ways), WA_LISTS, 1},
    {WA_AT_HEIGHTS, wa_heights_door, k_wa_heights, WA_ROWS(k_wa_heights), WA_LISTS, 1},
};
#define WA_PLACES WA_ROWS(k_place)

/* and the readers': where they begin, and as much of them as makes the look-up ask again when other code comes there */
static const WaCode k_reader[] = {{0x8C02A680u, 16, 0}, {0x8C02B2D6u, 16, 0}, {0x8C02D060u, 16, 0}};
#define WA_READERS WA_ROWS(k_reader)

static int wa_known(const WaCode *code, u32 n, u32 *epoch, u8 *ok) {
    int all = 1;
    for (u32 i = 0; i < n; i++) all &= recomp_code_ok(code[i].lo, code[i].bytes, code[i].hash, &epoch[i], &ok[i]);
    return all;
}

int water_stands(u32 pc) {
    if (pc == WA_AT_MAKING) return 1;
    for (u32 i = 0; i < WA_PLACES; i++) if (k_place[i].pc == pc) return 1;
    for (u32 i = 0; i < WA_READERS; i++) if (k_reader[i].lo == pc) return 1;
    return 0;
}

#ifndef __3DS__
/* Does a look-up of all the places at which the records' heights matter give a door of this file, and the game's own code behind it, not the
 * door once more (that would stand for ever)? (0: all do; the place, and 1 more for the second question) */
static int wa_a_door(const RecompFront *fe) {
    return fe->fn == wa_reader_door || fe->fn == wa_near_door || fe->fn == wa_ways_door || fe->fn == wa_heights_door;
}
u32 water_open_door(void) {
    static const u32 k_pc[] = {WA_AT_NEAR, WA_AT_WAYS, WA_AT_HEIGHTS, 0x8C02A680u, 0x8C02B2D6u, 0x8C02D060u};
    if (!g_wa.live) return 0;
    for (u32 i = 0; i < WA_ROWS(k_pc); i++) {
        const RecompFront *const fe = recomp_lookup_slow(k_pc[i]);
        if (!fe || !wa_a_door(fe)) return k_pc[i];
        RecompFront behind;
        recomp_lookup_behind(k_pc[i], &behind);
        if (behind.n != RECOMP_NONE && wa_a_door(&behind)) return k_pc[i] + 1u;
    }
    return 0;
}
int water_ask(Sh4 *c, u32 at) {
    if (at == WA_AT_FLIGHT) {   /* (asked with or without a sheet) */
        const int n = g_fast ? wa_flight(c) : 0;
        if (n > 0) c->pc = c->pr;
        return n;
    }
    if (!g_wa.live || !g_fast) return 0;
    if (!at) { wa_settle(); return 1; }
    const int n = at == WA_AT_NEAR ? wa_near(c) : at == WA_AT_WAYS ? wa_ways(c) : at == WA_AT_HEIGHTS ? wa_heights(c) : wa_over(c);
    if (n > 0) c->pc = c->pr;
    return n;
}
#endif

#ifndef __3DS__
static const u8 k_height[5] = {12, 20, 28, 40, 52};
void water_true(int on) {
    static u32 s_was[WA_TABS][WA_TRIS][5];
    static u8 s_kept[WA_TABS];
    for (u32 k = 0; k < WA_TABS; k++) {
        WaTab *const t = &g_wa.t[k];
        if (on ? !(t->kind == WA_SHEET && t->now && t->stale) : !s_kept[k]) continue;
        s_kept[k] = (u8)on;
        for (u32 i = 0; i < t->n; i++) {
            u8 *const e = WA_P(t->rec[i]);
            const WaMid m = t->mid[i];
            for (u32 j = 0; j < 5; j++) if (on) s_was[k][i][j] = wa_r(e + k_height[j]); else wa_w(e + k_height[j], s_was[k][i][j]);
            if (on && t->late[i].stamp != t->stamp) { wa_write_one(t, i, t->ys); t->mid[i] = m; }
        }
    }
}
void water_spoil(u32 (*chance)(void)) {
    for (u32 k = 0; k < WA_TABS; k++) {
        const WaTab *const t = &g_wa.t[k];
        if (!(t->kind == WA_SHEET && t->now && t->stale)) continue;
        for (u32 i = 0; i < t->n; i++)
            for (u32 j = 0; j < 5 && t->late[i].stamp != t->stamp; j++) wa_w(WA_P(t->rec[i]) + k_height[j], chance() & 1u ? f2u((f32)(s32)(chance() % 4001u) - 2000.0f) : chance());
    }
}
#endif

int water_on(void) {
#if KEYMIX_BUILT
    if (keymix_mask() != 0) return !WA_PLANT(17);
#endif
#ifndef __3DS__
    if (g_wa_watch) return !WA_PLANT(17);   /* (the check counts the makings: off and on see the same ones) */
#endif
    return g_water != 0 && !WA_PLANT(17);
}

int water_lookup(u32 pc, RecompFront *fe) {
    static u32 epoch[WA_PLACES + 2][WA_MOST];
    static u8 ok[WA_PLACES + 2][WA_MOST];
    if (pc - WA_AT_NEAR > WA_AT_HEIGHTS - WA_AT_NEAR) return 0;
    for (u32 i = 0; i < WA_READERS; i++) {
        if (k_reader[i].lo != pc) continue;
        (void)recomp_code_ok(pc, k_reader[i].bytes, k_reader[i].hash, &epoch[WA_PLACES + 1][i], &ok[WA_PLACES + 1][i]);
        if (!g_wa.live || (!g_native_enabled && !WA_PLANT(18))) return 0;  /* (natives off: the door itself asks what stands behind it, recomp_lookup_behind) */
        fe->n = 1;
        fe->fn = wa_reader_door;
        return 1;
    }
    for (u32 i = 0; i < WA_PLACES; i++) {
        if (k_place[i].pc != pc) continue;
        int on = g_water;
#if KEYMIX_BUILT
        if (keymix_mask() != 0) on = WA_ALL; /* (in a mixed run they stand there always and ask the switch themselves) */
#endif
        if (!g_fast || !g_native_enabled) return 0;
        /* the code is asked for before the sheet is: an answer without a question about the code would be kept beyond the
         * emptying of the look-up (recomp.c recomp_lookup_slow, the second level), and then no native would come when a sheet does */
        int known = wa_known(k_place[i].code, k_place[i].n, epoch[i], ok[i]);
        if (k_place[i].arcs) known &= wa_known(k_wa_arcs, WA_ROWS(k_wa_arcs), epoch[WA_PLACES], ok[WA_PLACES]);
        if (pc != WA_AT_FLIGHT && !g_wa.live) return 0;
        if (known && (on & k_place[i].bit)) fe->fn = k_place[i].fn;
        else if (k_place[i].bit == WA_LISTS) fe->fn = wa_reader_door;
        else return 0;
        fe->n = 1; /* the native asks the slice itself */
        return 1;
    }
    return 0;
}
#else
int water_lookup(u32 pc, RecompFront *fe) { (void)pc; (void)fe; return 0; }
int water_stands(u32 pc) { (void)pc; return 0; }
int water_on(void) { return 0; }
void water_forget(void) {}
#endif /* WATER_BUILT */

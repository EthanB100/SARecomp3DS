/* The check of the pass "every object against every other" as a whole (paircheck.h, SA_PAIRS_FORGE; core natives/routines.h
 * rt_pairs, game_native.c gn_pairs).
 *
 * tests/routines_check.c forges the native's calls one by one, and answers a pair that is left to the game itself. That says
 * nothing about how the 19 loops and the game's own pair code go together: the return address in RAM's mirror and the word it
 * is pushed to, the lists that both write, a row that gets shorter while its loop runs. Here a case is one whole pass,
 * 0x8C0342E0 to 0x8C034316, run twice from the same state: by the interpreter alone, and by the native with the interpreter
 * for the pairs that it leaves. In the end the whole CPU, with the instruction and store counts and the idle detector, and main
 * RAM must be the same; and at every pair that is left to the game the registers, the stack and the lists' numbers must be
 * those the interpreter had there.
 *
 * The cases are made at a pass of the running game, out of its objects: copies of them, with their tasks, places and shapes,
 * stand in rows of any length, near each other, on the edge, 100 apart, in one place, with numbers that are none, with
 * pointers that they share or that are none; or it is the game's own objects, with the players among them. While a pass runs,
 * in a third of the cases, something changes after a pair that touches, in both runs the same: a row gets shorter, an object
 * moves, an interrupt writes under the stack. In a quarter the slice ends in the middle, in a fifth the native declines at some
 * of the places where it comes back.
 *
 * Then the planted faults of routines.h that a whole pass can show (k_plant): each must be found. (Not 27, 31 and 32: a pair
 * that is left to the game without need comes out the same, and no case watches code lines.) */
#include "paircheck.h"
#include "core/natives/game_native.h"
#include "core/natives/native_common.h"
#define RT_CHECK_ONLY
#include "core/natives/routines.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The pass and its data, written down here once more: the check does not stand on the native's own tables. */
#define PASS 0x8C0342E0u
#define PASS_END 0x8C034316u
#define PASS_OFF 0x8C19B3A8u                        /* s16: not 0 = no pass this time */
#define PLAYERS 0x8C78C548u                         /* the position blocks of the first and the second player */
enum { ROWS = 9, LISTS = 4, PAIR_FNS = 5 };
static const u32 k_pair[PAIR_FNS] = {0x8C0335D4u, 0x8C033800u, 0x8C033A10u, 0x8C033CDCu, 0x8C033DAEu};   /* what the loops call */
static const struct { u32 n, room; } k_row[ROWS] = {                          /* where its u16 number is, how many fit */
    {0x8C745618u, 8}, {0x8C74561Au, 128}, {0x8C752B18u, 128}, {0x8C752B1Au, 256}, {0x8C74561Cu, 512}, {0x8C74561Eu, 128},
    {0x8C745620u, 256}, {0x8C745622u, 256}, {0x8C745624u, 384}};
static u32 row_at(u32 r) {                          /* its pointers: they lie one row behind the other */
    u32 at = 0x8C745628u;
    while (r) at += 4u * k_row[--r].room;
    return at;
}
static const struct { u32 n, room; } k_list[LISTS] = {
    {0x8C747648u, 1160}, {0x8C74764Au, 512}, {0x8C74764Cu, 1160}, {0x8C74764Eu, 512}};
/* A record: +0 s16, 0 = a player's; +2 u16, 0x800 = may be aimed at; +4 how many shapes; +8 the radius; +12 the shapes, 52 bytes
 * each; +16 the task, whose word at +32 is the position block (its kind u8 at +2; x, y, z at +32). */

static const int k_plant[] = {28, 29, 30, 66, 67, 68};
enum { PLANTS = sizeof k_plant / sizeof k_plant[0] };

/* ---- what was met ---- */
enum {
    F_TRUE, F_LANDS, F_CLOSE, F_LONG, F_SPARSE, F_PLAYERS, F_EDGE, F_PLACE, F_ODD, F_TINY, F_SHARED, F_MIRROR, F_OFF,
    N_TOUCH, N_FAR, N_EDGE, N_EDGEX, N_ULP, N_AIM, N_NONUM, N_BOTH, N_INTO, N_FULL,
    N_LEFT, N_BACK, N_DECLINED, N_SLICE,
    N_CHANGE, N_CHANGES = N_CHANGE + 7,
    NN = N_CHANGES
};
static const char *const k_name[NN] = {
    "the game's own", "a player on an object", "the game's own, close together", "long rows", "few objects", "odd players",
    "distances to the point", "in one place", "odd numbers", "tiny ones", "shared pointers", "odd pointers", "no pass",
    "touching", "too far apart", "on the edge", "as far in x as the radii's sum", "next to the edge", "100 apart", "no number",
    "player against player", "into a list", "a list full",
    "left to the game", "come back", "declined there", "a slice cut",
    "a row shorter", "as long as before", "two pointers changed", "an object moved", "a radius and the flags",
    "the second player", "the stack written under"};
static u64 g_n[NN];
static int g_counts;                                /* not in a planted fault's cases */
static void met(int i, u64 n) { if (g_counts) g_n[i] += n; }

/* ---- random numbers, memory ---- */
static u64 g_rng = 0x9E3779B97F4A7C15ull;
static u32 rnd(void) {
    g_rng ^= g_rng >> 12;
    g_rng ^= g_rng << 25;
    g_rng ^= g_rng >> 27;
    return (u32)((g_rng * 0x2545F4914F6CDD1Dull) >> 32);
}
static u32 below(u32 n) { return n ? (u32)(((u64)rnd() * n) >> 32) : 0; }
static int one_in(u32 n) { return below(n) == 0; }
static f32 spread(f32 to) { return ((f32)below(20001) - 10000.0f) / 10000.0f * to; }

static u8 *g_true, *g_start, *g_want;              /* main RAM: the game's, a case's at its start, as the interpreter leaves it */
#define OFF(a) ((a) & (RAM_SIZE - 1u))
static u8 *ram(u32 a) { return g_ram_arr + OFF(a); }
static u32 rd32(u32 a) { u32 v; memcpy(&v, ram(a), 4); return v; }
static u32 rd16(u32 a) { u16 v; memcpy(&v, ram(a), 2); return v; }
static f32 rdf(u32 a) { f32 v; memcpy(&v, ram(a), 4); return v; }
static void wr32(u32 a, u32 v) { memcpy(ram(a), &v, 4); }
static void wr16(u32 a, u32 v) { const u16 h = (u16)v; memcpy(ram(a), &h, 2); }
static void wrf(u32 a, f32 v) { memcpy(ram(a), &v, 4); }
static int ptr_ok(u32 a) { return (a & 0xFF000003u) == 0x8C000000u && a >= 0x8C010000u && a < 0x8CFFFF00u; }
static u32 pos_of(u32 rec) {                        /* a record's position block; 0: a pointer on the way is none */
    const u32 task = ptr_ok(rec) ? rd32(rec + 16) : 0, pos = ptr_ok(task) ? rd32(task + 32) : 0;
    return ptr_ok(pos) ? pos : 0;
}

/* Copying 16 MB four times a case would take longer than the case: only the pages (4 KB) that such a pass writes are copied and
 * compared. Which ones they are is found out by comparing everything, in a visit's first three cases and in every tenth. */
static u8 g_page[RAM_SIZE >> 12];
static void page_mark(u32 a, u32 n) {
    for (u32 p = OFF(a) >> 12; p <= (OFF(a) + n - 1u) >> 12 && p < sizeof g_page; p++) g_page[p] = 1;
}
static void ram_copy(u8 *to, const u8 *from, int all) {
    if (all) { memcpy(to, from, RAM_SIZE); return; }
    for (u32 p = 0; p < sizeof g_page; p++) if (g_page[p]) memcpy(to + (p << 12), from + (p << 12), 4096);
}
static int ram_same(const u8 *a, const u8 *b, int all) {
    if (all) return !memcmp(a, b, RAM_SIZE);
    for (u32 p = 0; p < sizeof g_page; p++) if (g_page[p] && memcmp(a + (p << 12), b + (p << 12), 4096)) return 0;
    return 1;
}

/* ---- the forged objects ---- */
enum { OBJ_MAX = 600, OBJ_SIZE = 1024, SHAPES = 12, SRC_MAX = 1024 };
#define OBJ_AREA 0x8CD00000u
typedef struct Obj { u32 rec, task, pos, row; } Obj;
static Obj g_obj[OBJ_MAX];
static u32 g_objs, g_src[SRC_MAX], g_srcs;          /* the game's objects: their records */

static u32 obj_new(u32 row) {                       /* a copy of one of the game's objects, at a place of its own */
    const u32 src = g_src[below(g_srcs)], at = OBJ_AREA + g_objs * OBJ_SIZE;
    Obj *o = &g_obj[g_objs++];
    *o = (Obj){at, at + 64, at + 192, row};
    u32 task, pos, shp, n;
    memcpy(&task, g_true + OFF(src + 16), 4);
    memcpy(&shp, g_true + OFF(src + 12), 4);
    memcpy(&pos, g_true + OFF(task + 32), 4);
    memcpy(ram(o->rec), g_true + OFF(src), 64);
    memcpy(ram(o->task), g_true + OFF(task), 128);
    memcpy(ram(o->pos), g_true + OFF(pos), 128);
    n = rd16(o->rec + 4);
    memset(ram(at + 384), 0, 52u * SHAPES);
    if (!ptr_ok(shp) || OFF(shp) > RAM_SIZE - 52u * SHAPES) n = 0;
    else memcpy(ram(at + 384), g_true + OFF(shp), 52u * SHAPES);
    wr16(o->rec + 4, n < SHAPES ? n : SHAPES);
    wr32(o->rec + 12, at + 384);
    wr32(o->rec + 16, o->task);
    wr32(o->task + 32, o->pos);
    return g_objs - 1u;
}

static void put_at(u32 pos, f32 x, f32 y, f32 z) { wrf(pos + 32, x); wrf(pos + 36, y); wrf(pos + 40, z); }
static void put_near(u32 pos, u32 to, f32 off) {
    for (u32 k = 32; k < 44; k += 4) wrf(pos + k, rdf(to + k) + spread(off));
}

static u32 g_kinds;                                 /* of the case: a bit for each F_ */
static int kind(int f, u32 n) {
    if (!one_in(n)) return 0;
    g_kinds |= 1u << f;
    met(f, 1);
    return 1;
}

/* The next case, in RAM, which holds the game's own state. */
static void forge(void) {
    static const f32 k_far[] = {4, 12, 30, 60, 110, 400}, k_land[] = {1, 4, 9, 16, 30};
    static const u32 k_odd[] = {0x7FC00000u, 0x7FBFFFFFu, 0xFFBFFFFFu, 0x7F800000u, 0xFF800000u, 0, 0x80000000u, 1u,
        0x007FFFFFu, 0x807FFFFFu, 0x00800000u, 0x5F800000u, 0xDF800000u, 0x5F7FFFFFu, 0x5EFFFFFFu, 0x7F7FFFFFu, 0xFF7FFFFFu,
        0x7F000000u, 0x20000000u, 0x1F800000u, 0x3F800000u, 0xC2C80000u};
    const u32 p1 = rd32(PLAYERS), p2 = rd32(PLAYERS + 4);
    g_objs = g_kinds = 0;
    if (kind(F_TRUE, 12)) return;
    if (kind(F_LANDS, 8)) {                         /* the player, or both, as when he lands on one of them */
        const u32 to = pos_of(g_src[below(g_srcs)]);
        const f32 off = k_land[below(5)];
        if (ptr_ok(p1) && p1 != to) put_near(p1, to, off);
        if (ptr_ok(p2) && p2 != to && one_in(2)) put_near(p2, to, off);
        return;
    }
    if (kind(F_CLOSE, 6)) {
        const f32 off = one_in(2) ? 40.0f : 15.0f;
        for (u32 i = 0; i < g_srcs && ptr_ok(p1); i++) {
            const u32 e = pos_of(g_src[i]);
            if (e != p1 && !one_in(3)) put_near(e, p1, off);
        }
        return;
    }
    /* the rows. Long ones: so many that a list gets full; few objects: what the last pair of a loop leaves is seen in the end */
    const int big = kind(F_LONG, 30), few = !big && kind(F_SPARSE, 3);
    u32 n[ROWS];
    for (u32 r = 0; r < ROWS; r++) {
        if (r == 0) n[r] = one_in(20) ? below(9) : 1 + below(3);
        else if (r == 8) n[r] = one_in(4) ? below(3) : 0;                    /* (all its pairs are the game's own business) */
        else n[r] = one_in(4) ? 0 : below(one_in(5) ? 24 : 9);
        if (big && r && r != 8) n[r] = r == 3 ? 12 + below(20) : r == 5 ? below(20) : k_row[r].room - below(3);
        if (few && r && !one_in(5)) n[r] = 0;
        for (u32 i = 0; i < n[r]; i++) {
            const int fresh = !g_objs || (g_objs < (big ? 60u : OBJ_MAX) && (!big || !r || one_in(6)));
            wr32(row_at(r) + 4 * i, g_obj[fresh ? obj_new(r) : below(g_objs)].rec);
        }
        wr16(k_row[r].n, n[r]);
    }
    if (!g_objs) return;
    const f32 far = k_far[big ? 2 + below(2) : below(6)];
    const f32 x = one_in(3) ? 0.0f : (f32)below(4001) - 2000.0f, y = (f32)below(300);
    const f32 z = one_in(3) ? 0.0f : (f32)below(4001) - 2000.0f;
    u32 pl[8], pls = 0;                             /* the players' */
    for (u32 i = 0; i < g_objs; i++) {
        const Obj *o = &g_obj[i];
        u32 flags = rd16(o->rec + 2);
        if (o->row && (big || !one_in(3))) flags |= 0x800u;
        else if (one_in(3)) flags ^= 0x800u;
        wr16(o->rec + 2, flags);
        wr16(o->rec, one_in(40) ? below(10) : o->row);
        if (one_in(big ? 3 : 8)) ram(o->pos)[2] = 11;                        /* the kind that has lists of its own */
        const f32 dx = spread(far), dy = spread(far), dz = spread(far);
        put_at(o->pos, x + dx, y + dy, z + dz);
        if (big) wrf(o->rec + 8, (f32)below(8));
        else if (!one_in(4)) wrf(o->rec + 8, (f32)below(200) / 8.0f);
        if (!o->row && pls < 8) pl[pls++] = i;
    }
    wr32(PLAYERS, pls ? g_obj[pl[0]].pos : 0);
    wr32(PLAYERS + 4, pls > 1 && !one_in(3) ? g_obj[pl[1]].pos : 0);
    if (kind(F_PLAYERS, 10)) {                      /* one who is no player's object, or both the same, or none */
        const u32 to = one_in(4) ? 0 : g_obj[below(g_objs)].pos;
        wr32(PLAYERS + 4 * below(2), to);
    }
    if (kind(F_EDGE, 2)) {                          /* the radii's sum is the distance, or that is 100; or one bit more or less */
        for (u32 q = 1 + below(12); q; q--) {
            const Obj *a = &g_obj[one_in(2) && pls ? pl[below(pls)] : below(g_objs)], *b = &g_obj[below(g_objs)];
            if (a == b) continue;
            const f32 k = (f32)(1 + below(40)) / 8.0f, hx = ((f32)below(801) - 400.0f) / 8.0f;
            const f32 hy = (f32)below(400) / 8.0f, hz = ((f32)below(801) - 400.0f) / 8.0f;
            f32 d[3] = {3 * k, 4 * k, 0}, sum = 5 * k;
            const u32 how = below(5), turn = below(3);
            if (how == 1) { d[0] = 5 * k; d[1] = 0; }
            else if (how == 2) { d[0] = 60; d[1] = 80; sum = (f32)(1 + below(99)); }
            else if (how == 3) { d[0] = 100; d[1] = 0; sum = (f32)(1 + below(99)); }
            else if (how == 4) { d[0] = 5 * k; d[1] = d[2] = 1.0f / 65536.0f; }
            for (u32 i = 0; i < 3; i++) if (one_in(2)) d[i] = -d[i];
            const f32 ra = (f32)below((u32)(sum * 8.0f) + 1) / 8.0f;
            put_at(a->pos, hx, hy, hz);
            put_at(b->pos, hx + d[turn], hy + d[(turn + 1) % 3], hz + d[(turn + 2) % 3]);
            wrf(a->rec + 8, ra);
            wrf(b->rec + 8, sum - ra);
            if (one_in(2)) {
                const u32 at = one_in(2) ? b->pos + 32 + 4 * below(3) : b->rec + 8;
                wr32(at, rd32(at) + (one_in(2) ? 1u : 0xFFFFFFFFu));
            }
        }
    }
    if (kind(F_PLACE, 6)) {
        const u32 to = g_obj[below(g_objs)].pos;
        for (u32 q = 0; q < 6; q++) memmove(ram(g_obj[below(g_objs)].pos + 32), ram(to + 32), 12);
    }
    if (kind(F_ODD, 5)) {                           /* no numbers, ones that overflow, denormals */
        for (u32 q = 1 + below(6); q; q--) {
            const Obj *o = &g_obj[below(g_objs)];
            const u32 at = one_in(3) ? o->rec + 8 : o->pos + 32 + 4 * below(3);
            wr32(at, k_odd[below(sizeof k_odd / sizeof k_odd[0])]);
        }
    }
    if (kind(F_TINY, 8)) {                          /* so near 0 that the squares are lost */
        for (u32 i = 0; i < g_objs; i++) {
            if (one_in(2)) continue;
            for (u32 k = 32; k < 44; k += 4) {
                const u32 sign = rnd() & 0x80000000u;
                wr32(g_obj[i].pos + k, sign | (0x1C000000u + below(0x06000000u)));
            }
            wr32(g_obj[i].rec + 8, 0x1C000000u + below(0x06000000u));
        }
    }
    if (kind(F_SHARED, 6)) {                        /* one place or one task for two, no shapes, a record twice in a row */
        for (u32 q = 0; q < 4; q++) {
            const Obj *a = &g_obj[below(g_objs)], *b = &g_obj[below(g_objs)];
            const u32 how = below(5), r = below(8);
            if (how == 0) wr32(a->task + 32, b->pos);
            else if (how == 1) wr32(a->rec + 16, b->task);
            else if (how == 2) wr32(a->rec + 12, 0);
            else if (how == 3) wr16(a->rec + 4, 0);
            else if (n[r] > 1) { const u32 v = rd32(row_at(r) + 4 * below(n[r])); wr32(row_at(r) + 4 * below(n[r]), v); }
        }
    }
    if (kind(F_MIRROR, 8)) {                        /* a pointer into another of RAM's mirrors */
        for (u32 q = 0; q < 3; q++) {
            const Obj *o = &g_obj[below(g_objs)];
            const u32 how = below(4), flip = one_in(2) ? 0x20000000u : 0x80000000u, r = below(8);
            const u32 at = how == 0 ? o->task + 32 : how == 1 ? o->rec + 16 : how == 2 ? o->rec + 12 :
                n[r] ? row_at(r) + 4 * below(n[r]) : 0;
            if (at) wr32(at, rd32(at) ^ flip);
        }
    }
    if (kind(F_OFF, 40)) wr16(PASS_OFF, 1 + below(3));
}

/* ---- a run ---- */
typedef struct Case {
    u32 end_sp;                     /* r15 at the pass's end */
    u32 slice, declines, changes;   /* one in: 0 = never. slice: the longest one */
    u32 seed;                       /* of the changes */
    int plant;
    u32 row[ROWS], second;          /* the rows' numbers and the second player at the start */
} Case;

/* At each pair of the interpreter's run: how many instructions are left (no two pairs have the same), and the state there. */
typedef struct Note { s32 left; u32 hash; } Note;
enum { NOTES = 1 << 18, RUN_LEFT = 0x20000000, RUN_MAX = 60000000 };
static Note *g_note;
static u32 g_notes, g_note_at;
static struct { u32 pc, a, b; s32 left; int same_left; } g_off;            /* the first pair at which the native's run differed */

/* The registers, the counts, the idle detector, the stack about r15 and the lists' numbers; not on which way pr leads back. */
static u32 state_hash(const Sh4 *c) {
    u32 h = 2166136261u;
#define ADD(v) (h = (h ^ (u32)(v)) * 16777619u, h ^= h >> 15)
    for (int i = 0; i < 16; i++) { ADD(c->r[i]); ADD(c->fr[i]); }
    ADD(c->sr); ADD(c->gbr); ADD(c->mach); ADD(c->macl); ADD(c->fpul); ADD(c->fpscr); ADD(c->pr | 0x80000000u);
    ADD(c->mem_stores); ADD(c->idle_target); ADD(c->idle_stores); ADD(c->idle_valid); ADD(c->idle_passes);
    for (u32 a = c->r[15] - 128u; a != c->r[15] + 64u; a += 4) ADD(rd32(a));
    for (u32 i = 0; i < LISTS; i++) ADD(rd16(k_list[i].n));
#undef ADD
    return h;
}

/* Do the two touch? In the game's own order of the sum. */
static int pair_touch(const Sh4 *c, int count) {
    const u32 a = c->r[4], b = c->r[5], ea = pos_of(a), eb = pos_of(b);
    if (!ea || !eb) return 0;
    const f32 dx = FCANON(rdf(ea + 32) - rdf(eb + 32)), dy = FCANON(rdf(ea + 36) - rdf(eb + 36));
    const f32 dz = FCANON(rdf(ea + 40) - rdf(eb + 40));
    const f32 sum = FCANON(rdf(a + 8) + rdf(b + 8)), s2 = FCANON(sum * sum);
    f32 d = FCANON(dy * dy);
    d = FCANON(dx * dx + d);
    d = FCANON(dz * dz + d);
    if (count) {
        const int num = d - d == 0.0f && s2 - s2 == 0.0f;
        const u32 ulp = f2u(s2) - f2u(d);
        met(s2 > d ? N_TOUCH : N_FAR, 1);
        met(N_NONUM, !num);
        met(N_EDGE, s2 == d && d > 0.0f);
        met(N_ULP, num && s2 != d && ulp + 3u < 7u);
        met(N_EDGEX, num && dx != 0.0f && f2u(dx) << 1 == f2u(sum) << 1);
        met(N_AIM, d == 10000.0f);
        met(N_BOTH, ea == rd32(PLAYERS) && eb == rd32(PLAYERS + 4));
    }
    return s2 > d;
}

/* After the n-th pair that touches: the same thing in both runs, out of the case's own random numbers. */
static void change(const Sh4 *c, const Case *k, u32 n, int count) {
    u32 x = k->seed ^ (n + 1u) * 0x9E3779B9u;
    if (!x) x = 1;
#define NEXT() (x ^= x << 13, x ^= x >> 17, x ^= x << 5, x >> 3)
    for (int i = 0; i < 2; i++) (void)NEXT();
    if (NEXT() % k->changes) return;
    const u32 what = NEXT() % 7u, r = NEXT() % 8u, m = rd16(k_row[r].n), v = NEXT(), w = NEXT(), at = row_at(r);
    const u32 rec = m ? rd32(at + 4 * (v % m)) : 0, pos = pos_of(rec);
    if (count) met(N_CHANGE + (int)what, 1);
    switch (what) {
    case 0: if (m) wr16(k_row[r].n, m - 1u - (w % m) / 2u); break;
    case 1: wr16(k_row[r].n, k->row[r]); break;
    case 2: if (m > 1) { const u32 o = at + 4 * (w % m); wr32(at + 4 * (v % m), rd32(o)); wr32(o, rec); } break;
    case 3: if (pos) for (u32 i = 32; i < 44; i += 4) wrf(pos + i, rdf(pos + i) + ((f32)(NEXT() % 401u) - 200.0f) / 8.0f); break;
    case 4: if (ptr_ok(rec)) { wrf(rec + 8, (f32)(w % 300u) / 8.0f); wr16(rec + 2, rd16(rec + 2) ^ 0x800u); } break;
    case 5: wr32(PLAYERS + 4, rd32(PLAYERS + 4) ? 0 : k->second); break;
    default: for (u32 i = 4u + w % 14u; i; i--) wr32(c->r[15] - 4u * i, 0xDEAD0000u + i);
    }
#undef NEXT
}

static struct { u32 pc; RecompFn fn; } g_at[1 + 19];                        /* what the lookup gave this visit */
static u32 g_ats;
static RecompFn native_at(u32 pc) {
    for (u32 i = 0; i < g_ats; i++) if (g_at[i].pc == pc) return g_at[i].fn;
    RecompFront fe;
    memset(&fe, 0, sizeof fe);
    const RecompFn fn = game_native_lookup(pc, &fe) ? fe.fn : NULL;
    if (g_ats < sizeof g_at / sizeof g_at[0]) { g_at[g_ats].pc = pc; g_at[g_ats++].fn = fn; }
    return fn;
}

/* The native at c->pc, as the dispatcher would run it, but that it comes back here where it would go on in the game's blocks. */
static int native_run(Sh4 *c, const Case *k) {
    const RecompFn fn = native_at(c->pc);
    if (!fn) return 0;
    const int routines = g_routines, back = c->pc != PASS;
    s32 rest = 0;
    met(N_BACK, (u64)back);
    if (back && k->declines && one_in(k->declines)) { g_routines &= ~RTN_PAIRS; met(N_DECLINED, 1); }
    else if (k->slice && one_in(3)) {
        const s32 give = 1 + (s32)below(k->slice);
        if (give < c->slice_left) { rest = c->slice_left - give; c->slice_left = give; met(N_SLICE, 1); }
    }
    c->irq_dirty = 1;
    g_rt_plant = k->plant;
    fn(c);
    g_rt_plant = 0;
    g_routines = routines;
    c->slice_left += rest;
    return 1;
}

/* From 0x8C0342E0 to the pass's end. 0: it does not come there (with odd numbers the game's own code can turn without end). */
static int pass_run(Sh4 *c, const Case *k, int native) {
    u32 back = 0, back_sp = 0, touched = 0;         /* a pair that touches is on its way: where it returns to */
    c->slice_left = RUN_LEFT;
    g_note_at = 0;
    for (u32 n = 0; n < RUN_MAX; n++) {
        const u32 pc = c->pc;
        c->stop = 0;
        c->irq_dirty = 0;
        if (back && (pc | 0x80000000u) == back && c->r[15] == back_sp) {
            back = 0;
            change(c, k, touched++, !native);
        }
        if (pc == PASS_END && c->r[15] == k->end_sp) return 1;
        if (native && (pc == PASS || pc >> 28 == 0)) {
            if (!native_run(c, k)) return 0;
            for (int i = 0; i < PAIR_FNS; i++) met(N_LEFT, c->pc == k_pair[i]);
            continue;
        }
        if (pc >= k_pair[0] && pc <= k_pair[PAIR_FNS - 1]) {
            int pair = 0;
            for (int i = 0; i < PAIR_FNS; i++) pair |= pc == k_pair[i];
            if (pair) {
                if (pair_touch(c, !native) && k->changes) { back = c->pr | 0x80000000u; back_sp = c->r[15]; }
                if (!native) {
                    if (g_notes < NOTES) g_note[g_notes++] = (Note){c->slice_left, state_hash(c)};
                } else if (!g_off.pc) {
                    while (g_note_at < g_notes && g_note[g_note_at].left > c->slice_left) g_note_at++;
                    const int same = g_note_at < g_notes && g_note[g_note_at].left == c->slice_left;
                    if (same ? g_note[g_note_at].hash != state_hash(c) : g_note_at < g_notes || g_notes < NOTES) {
                        g_off.pc = pc; g_off.a = c->r[4]; g_off.b = c->r[5]; g_off.left = c->slice_left; g_off.same_left = same;
                    }
                }
            }
        }
        sh4_step1_body(c);
    }
    return 0;
}

/* ---- a case ---- */
static u64 g_passes, g_wrong, g_skipped, g_whole, g_pairs;
static u32 g_visits, g_gen;                         /* g_gen: the highest generation of the code watch in a visit */

static void tell(const Sh4 *want, const Sh4 *c, int came, int all, u64 seed, const Case *k) {
    if (g_wrong > 8) return;
    printf("pairs forge: WRONG pass %llu (visit %u, random number %016llX, slice %u, declines %u, changes %u):%s",
           (unsigned long long)g_passes, (unsigned)g_visits, (unsigned long long)seed, (unsigned)k->slice, (unsigned)k->declines,
           (unsigned)k->changes, came ? "" : " does not come to its end;");
    for (int i = 0; i < N_TOUCH; i++) if (g_kinds >> i & 1) printf(" %s;", k_name[i]);
    if (g_off.pc)
        printf(" first at the pair %08X %08X left to %08X, %d instructions left%s;", (unsigned)g_off.a, (unsigned)g_off.b,
               (unsigned)g_off.pc, (int)g_off.left, g_off.same_left ? "" : " (another count than the interpreter's)");
    int told = 0;
    for (u32 o = 0; o + 4 <= sizeof *c; o += 4) {
        u32 a, b;
        memcpy(&a, (const u8 *)want + o, 4);
        memcpy(&b, (const u8 *)c + o, 4);
        if (a != b && told++ < 12) printf(" cpu+%X %08X/%08X", (unsigned)o, (unsigned)a, (unsigned)b);
    }
    told = 0;
    for (u32 o = 0; o < RAM_SIZE; o += 4) {
        u32 a, b;
        if (!all && !g_page[o >> 12]) continue;
        memcpy(&a, g_want + o, 4);
        memcpy(&b, g_ram_arr + o, 4);
        if (a != b && told++ < 12) printf(" %08X %08X/%08X", (unsigned)(0x8C000000u + o), (unsigned)a, (unsigned)b);
    }
    printf(" (%d words of RAM; the interpreter's first)\n", told);
    fflush(stdout);
}

/* 1: the two runs differ, 0: they do not, -1: the interpreter's is no measure. all: every byte of main RAM is looked at. */
static int one_case(Sh4 *c, const Sh4 *c0, int all, int plant) {
    static Sh4 in, want;
    const u64 seed = g_rng;
    Case k = {.end_sp = c0->r[15] - 4u, .plant = plant};
    g_counts = !plant;
    ram_copy(g_ram_arr, g_true, all);
    sh4_fpu_host_end(0);
    forge();
    if (one_in(4)) k.slice = one_in(2) ? 400 : 6000;
    if (one_in(5)) k.declines = 2 + below(12);
    if (one_in(3)) k.changes = 1 + below(4);
    k.seed = rnd();
    for (u32 r = 0; r < ROWS; r++) k.row[r] = rd16(k_row[r].n);
    k.second = rd32(PLAYERS + 4);
    in = *c0;
    if (one_in(3)) in.fpscr ^= 1u;                  /* the other rounding */
    const int rz = (in.fpscr & FPSCR_RM) == 1;
    ram_copy(g_start, g_ram_arr, all);

    *c = in;
    sh4_fpu_host_end(rz);
    g_notes = 0;
    g_off.pc = 0;
    const int ok = pass_run(c, &k, 0);
    want = *c;
    if (all)
        for (u32 p = 0; p < sizeof g_page; p++)
            if (!g_page[p] && memcmp(g_ram_arr + (p << 12), g_start + (p << 12), 4096)) g_page[p] = 1;
    ram_copy(g_want, g_ram_arr, all);
    if (want.code_gen > g_gen) g_gen = want.code_gen;
    if (!ok || want.code_gen != in.code_gen) {     /* it does not end, or has written over code: also where nothing is put back */
        memcpy(g_ram_arr, g_true, RAM_SIZE);
        g_skipped += !plant;
        return -1;
    }
    if (!plant) {
        g_pairs += g_notes;
        for (u32 i = 0; i < LISTS; i++) { const u32 n = rd16(k_list[i].n); met(N_INTO, n); met(N_FULL, n >= k_list[i].room); }
    }

    ram_copy(g_ram_arr, g_start, all);
    *c = in;
    sh4_fpu_host_end(rz);
    const int came = pass_run(c, &k, 1);
    want.cur_pc = c->cur_pc;                        /* the last instruction interpreted; and how many a native has answered */
    want.native_insns = c->native_insns;
    const int bad = !came || g_off.pc || memcmp(&want, c, sizeof want) || !ram_same(g_ram_arr, g_want, all);
    if (plant) return bad;
    g_passes++;
    g_whole += (u64)all;
    if (bad) { g_wrong++; tell(&want, c, came, all, seed, &k); }
    return bad;
}

/* ---- a visit: at a pass of the running game ---- */
static int g_cases, g_every = 100;
static u32 g_tried[PLANTS], g_found[PLANTS];

static void visit(Sh4 *c) {
    static int since = 1 << 30;
    if (++since < g_every) return;
    g_srcs = 0;
    for (u32 r = 0; r < ROWS; r++) {
        const u32 n = rd16(k_row[r].n);
        for (u32 i = 0; i < n && i < k_row[r].room && g_srcs < SRC_MAX; i++) {
            const u32 rec = rd32(row_at(r) + 4 * i);
            if (pos_of(rec)) g_src[g_srcs++] = rec;
        }
    }
    if (g_srcs < 2) return;
    since = 0;
    g_visits++;
    static Sh4 c0;
    c0 = *c;
    memcpy(g_true, g_ram_arr, RAM_SIZE);
    memcpy(g_start, g_ram_arr, RAM_SIZE);
    memcpy(g_want, g_ram_arr, RAM_SIZE);
    page_mark(c0.r[15] - 0x1000u, 0x1100);
    page_mark(PASS_OFF, 2);
    page_mark(0x8C73E000u, 0xB000);                 /* the lists, the rows */
    page_mark(k_row[2].n, 4);
    page_mark(PLAYERS, 8);
    page_mark(OBJ_AREA, OBJ_MAX * OBJ_SIZE);
    for (u32 i = 0; i < g_srcs; i++) {
        page_mark(g_src[i], 64);
        page_mark(pos_of(g_src[i]), 128);
        if (ptr_ok(rd32(g_src[i] + 12))) page_mark(rd32(g_src[i] + 12), 52u * SHAPES);
    }
    g_ats = 0;
    g_gen = c0.code_gen;
    g_rt_pass = NULL;                               /* the native is asked from here now */
    for (int i = 0; i < g_cases; i++) one_case(c, &c0, i < 3 || i % 10 == 0, 0);
    for (int p = 0; p < PLANTS; p++)
        for (int i = 0; i < g_cases && !g_found[p]; i++) {
            g_tried[p]++;
            if (one_case(c, &c0, i == 0, k_plant[p]) > 0) g_found[p] = g_tried[p];
        }
    g_rt_pass = visit;
    memcpy(g_ram_arr, g_true, RAM_SIZE);
    *c = c0;
    if (g_gen != c0.code_gen) { c->code_gen = g_gen; c->irq_dirty = 1; }    /* (a forged pass has written over code) */
    sh4_fpu_host_end((c0.fpscr & FPSCR_RM) == 1);
}

void pair_check_open(void) {
    const char *e = getenv("SA_PAIRS_FORGE");
    unsigned seed = 1;
    if (!e || sscanf(e, "%d:%d:%u", &g_cases, &g_every, &seed) < 1 || g_cases < 1) { g_cases = 0; return; }
    g_rng ^= (u64)seed * 0xBF58476D1CE4E5B9ull;
    g_true = calloc(RAM_SIZE + 4096, 1);            /* (an object's copy may read past the end) */
    g_start = malloc(RAM_SIZE);
    g_want = malloc(RAM_SIZE);
    g_note = malloc(NOTES * sizeof *g_note);
    if (!g_true || !g_start || !g_want || !g_note) { printf("pairs forge: no memory\n"); exit(2); }
    g_rt_pass = visit;
}

long pair_check_close(void) {
    if (!g_cases) return 0;
    long bad = (long)g_wrong;
    g_rt_pass = NULL;
    printf("pairs forge: %llu passes at %u places of the game, %llu wrong, %llu no measure, all of main RAM compared in %llu; "
           "%llu pairs\n", (unsigned long long)g_passes, (unsigned)g_visits, (unsigned long long)g_wrong,
           (unsigned long long)g_skipped, (unsigned long long)g_whole, (unsigned long long)g_pairs);
    if (g_skipped * 100u > g_passes) { bad++; printf("pairs forge: too many passes are no measure\n"); }
    printf("pairs forge: met:");
    for (int i = 0; i < NN; i++) printf(" %s %llu%s", k_name[i], (unsigned long long)g_n[i], i + 1 < NN ? ";" : "\n");
    for (int i = 0; i < NN; i++) if (!g_n[i]) { bad++; printf("pairs forge: never met: %s\n", k_name[i]); }
    printf("pairs forge: planted faults, found in case:");
    for (int p = 0; p < PLANTS; p++) {
        if (!g_found[p]) bad++;
        if (g_found[p]) printf(" %d: %u", k_plant[p], (unsigned)g_found[p]);
        else printf(" %d: NOT in %u", k_plant[p], (unsigned)g_tried[p]);
        printf(p + 1 < PLANTS ? "," : "\n");
    }
    printf("pairs forge: %s\n", bad ? "FAIL" : "OK");
    fflush(stdout);
    return bad;
}

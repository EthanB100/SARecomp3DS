/* The placed objects that are too far away: see objfar.h. */
#include "core/natives/objfar.h"

#include <math.h>
#include <string.h>

#include "core/fast/fast.h"            /* g_fast */
#include "core/keymix.h"
#include "core/natives/game_native.h"  /* gn_cull */
#include "core/natives/native_common.h"
#include "core/natives/ninja_native.h" /* recomp_code_ok, g_native_enabled */

int g_objfar_on;
u32 g_objfar_left, g_objfar_seen;
#ifndef __3DS__
int g_of_plant;
void (*g_of_watch)(Sh4 *c, int what);
#define OF_WATCH(c, what) do { if (UNLIKELY(g_of_watch != NULL)) g_of_watch((c), (what)); } while (0)
#else
#define OF_WATCH(c, what) ((void)0)
#endif

#if FAST_RT && !defined(NO_NATIVE_GAME)
#define OF_NEVER 0xFFFFFFFFu    /* sleeps until all is thrown away */
#define OF_FULL 0x40000000u     /* the way at which all begins anew */
#define OF_SLACK 1e-6f          /* of a distance: above the rounding of the game's sums and of these */

typedef struct OfRoom { u32 a, b; } OfRoom; /* the ways of the player and of the other one from which on a place is asked for */
typedef struct OfGroup { u32 a, b, due; } OfGroup; /* sixteen places: the least of theirs; those looked at in every step, bit 31 the first */
static struct {
    int good;                   /* what follows holds */
    u32 form, count, owner, table, other;
    u32 way[2], at[2][3];       /* the ways gone, 1/64 of a unit; where the two were at the last step */
    u32 top;                    /* the places behind this one are dead */
    /* the walk under way: its form (0: none), the place it stands at, the stack, the places to bring in */
    u32 live, i, sp, n, w, nw;
    OfGroup group[(OF_MAX + 16u) / 16u];
    OfRoom place[OF_MAX + 1u];
    u16 want[OF_MAX + 1u];
} g_of;

void objfar_forget(void) {
    g_of.good = 0;
    g_of.live = 0;
}

static inline u32 of_r32(const u8 *p) { u32 v; memcpy(&v, p, 4); return v; }
static inline s32 of_s16(const u8 *p) { s16 v; memcpy(&v, p, 2); return v; }
static inline f32 of_f32(const u8 *p) { return u2f(of_r32(p)); }
#define OF_AT(a) (g_ram_arr + ((a) & (RAM_SIZE - 1u)))
/* n bytes at the guest's address a, aligned and in main RAM, or NULL */
static inline const u8 *of_ptr(u32 a, u32 n) { return (a & 3u) || !ram_in(a, n) ? NULL : OF_AT(a); }

/* From o to p, never too long; from there the room outside a range (squared), never too large, in 1/64 of a unit */
static inline f32 of_dist(f32 x, f32 y, f32 z) { return sqrtf(x * x + y * y + z * z); }
static inline u32 of_room(f32 dist, f32 range2) {
    const f32 v = (dist * (1.0f - OF_SLACK) - (range2 > 0.0f ? sqrtf(range2) * (1.0f + OF_SLACK) : 0.0f)) * 64.0f - 2.0f +
                  (OF_PLANT(1) ? 3840.0f : 0.0f);
    return !(v > 0.0f) ? 0u : v < 6.4e7f ? (u32)v : 64000000u;
}
/* The way from the place at to p, rounded up, or OF_NEVER: too far, or not a number */
static u32 of_way(const u32 *at, const u32 *p) {
    if (at[0] == p[0] && at[1] == p[1] && at[2] == p[2]) return 0; /* (also a place that is not a number: none was near) */
    const f32 d = of_dist(u2f(p[0]) - u2f(at[0]), u2f(p[1]) - u2f(at[1]), u2f(p[2]) - u2f(at[2]));
    if (OF_PLANT(10) && d > 100.0f) return 0;
    if (OF_PLANT(12) && d != d) return 0;
    return d < 1e6f ? (u32)(d * (64.0f * (1.0f + OF_SLACK))) + 2u : OF_NEVER;
}

/* The game's test of a place that is awake and has no living object, at e: 1 it comes in, 0 too far (and from which ways
 * on it is asked for again, in *k), -1 not one to answer here. o: the player, q: the other one or NULL. */
static int of_ask(const u8 *e, u32 table, int first, const f32 *o, const f32 *q, OfRoom *k) {
    const u32 record = of_r32(e + 8);
    const u8 *const rec = of_ptr(record, 20);
    if (UNLIKELY(!rec)) return -1;
    const u8 *const row = of_ptr(table + 20u * ((u32)of_s16(rec) & 0x7FFFu), 8);
    if (UNLIKELY(!row)) return -1;
    const s32 kind = of_s16(row + 2);
    f32 range = u2f(OF_RANGE);
    if (kind & 1) range = of_f32(row + 4);
    else if (kind & 2) return 1;                        /* always there */
    if ((kind & 4) && first) return 1;                  /* and so is this kind in the first search */
    const f32 x = of_f32(rec + 8), y = of_f32(rec + 12), z = of_f32(rec + 16);
    const f32 dx = o[0] - x, dy = o[1] - y, dz = o[2] - z;
    f32 d = dx * dx;                                    /* the game's sums and comparisons: not a number is near */
    if (!(d > range)) { d = dy * dy + d; if (!(d > range)) { d = dz * dz + d; if (!(d > range)) return 1; } }
    f32 other = 0.0f;
    if (q) {
        const f32 ex = x - q[0], ey = y - q[1], ez = z - q[2], r2 = u2f(OF_OTHER);
        d = ex * ex;
        if (!(d > r2)) { d = ey * ey + d; if (!(d > r2)) { d = ez * ez + d; if (!(d > r2)) return 1; } }
        other = of_dist(ex, ey, ez);
    }
    k->a = g_of.way[0] + of_room(of_dist(dx, dy, dz), range);
    k->b = q ? g_of.way[1] + of_room(other, u2f(OF_OTHER)) : OF_NEVER;
    return 0;
}

/* The search that begins at c, decided: what is to come in stands in g_of.want. 0: the game searches itself. */
static int of_decide(const Sh4 *c, const u32 form, const u32 n) {
    const u32 oth = form == 2 ? c->r[12] : 0, owner = of_r32(OF_AT(OF_OWNER));
    const u8 *const own = of_ptr(owner, 8), *const op = oth ? of_ptr(oth, 12) : NULL;
    if (UNLIKELY(!own || (oth && !op)) || (of_s16(OF_AT(OF_LEVEL)) == OF_CASINO && !OF_PLANT(9))) return 0;
    const u32 table = of_r32(own + 4), now[2][3] = {{c->fr[14], c->fr[13], c->fr[15]},
                                                    {op ? of_r32(op) : 0, op ? of_r32(op + 4) : 0, op ? of_r32(op + 8) : 0}};
    const int first = of_r32(OF_AT(OF_VISIBLE)) == 0;
    int all = !g_of.good || ((g_of.count != n || g_of.owner != owner || g_of.table != table || first) && !OF_PLANT(13)) ||
              ((g_of.form != form || g_of.other != (oth != 0)) && !OF_PLANT(5));
    if (!all) {
        const u32 a = of_way(g_of.at[0], now[0]), b = of_way(g_of.at[1], now[1]);
        if (a == OF_NEVER || b == OF_NEVER || g_of.way[0] > OF_FULL || g_of.way[1] > OF_FULL) all = 1;
        else {
            g_of.way[0] += a;
            if (!OF_PLANT(6)) g_of.way[1] += b;
        }
    }
    if (all) g_of.way[0] = g_of.way[1] = 0;
    memcpy(g_of.at, now, sizeof now);
    g_of.form = form;
    g_of.count = n;
    g_of.owner = owner;
    g_of.table = table;
    g_of.other = oth != 0;

    const f32 o[3] = {u2f(now[0][0]), u2f(now[0][1]), u2f(now[0][2])}, q[3] = {u2f(now[1][0]), u2f(now[1][1]), u2f(now[1][2])};
    const u8 *const list = OF_AT(OF_LIST);
    const u32 wa = g_of.way[0], wb = g_of.way[1];
    u32 nw = 0, seen = 0, /* asked in full */ top = all ? 0 : g_of.top;
    OfGroup *g = g_of.group;
    for (u32 i0 = 0; i0 < n; i0 += 16u, g++) {
        const u32 here = n - i0 < 16u ? n - i0 : 16u;
        const int open = all || wa >= g->a || wb >= g->b;
        u32 look = g->due;
        if (UNLIKELY(open)) {
            if (all) look = ~0u << (32u - here);
            else for (u32 j = 0; j < here; j++) if (wa >= g_of.place[i0 + j].a || wb >= g_of.place[i0 + j].b) look |= 0x80000000u >> j;
        }
        u32 due = 0;
        while (look) {                                  /* in the list's order */
            const u32 j = (u32)__builtin_clz(look), i = i0 + j, bit = 0x80000000u >> j;
            const u8 *const e = list + 16u * i;
            const s32 fl = of_s16(e + 2);
            look ^= bit;
            if (fl < 0 && i > top) top = i;
            if (fl < 0 && (fl & 1)) {                   /* its object lives */
                if (!OF_PLANT(4)) due |= bit;
                if (open) g_of.place[i].a = g_of.place[i].b = OF_NEVER;
                continue;
            }
            OfRoom k = {OF_NEVER, OF_NEVER};
            if (fl < 0) {                               /* (else dead) */
                const int near = fl & 2 ? -1 : of_ask(e, table, first, o, op ? q : NULL, &k);
                seen++;
                if (UNLIKELY(near < 0)) return 0;
                if (near) { g_of.want[nw++] = (u16)i; if (!OF_PLANT(7)) due |= bit; }
            }
            g_of.place[i] = k;
            if (k.a < g->a) g->a = k.a;
            if (k.b < g->b) g->b = k.b;
        }
        g->due = due;
        if (UNLIKELY(open)) {
            OfRoom least = {OF_NEVER, OF_NEVER};
            for (u32 j = 0; j < here; j++) {
                const OfRoom *const k = &g_of.place[i0 + j];
                if (k->a < least.a || OF_PLANT(11)) least.a = k->a;
                if (k->b < least.b || OF_PLANT(11)) least.b = k->b;
            }
            g->a = least.a;
            g->b = least.b;
        }
    }
    g_of.top = top;
    g_of.good = 1;
    g_of.n = n;
    g_of.nw = nw;
    g_of.w = 0;
    g_objfar_seen += seen;
    g_objfar_left += n - seen;
    return 1;
}

/* The game's own test of place i, a place that is awake and has no living object, with all that it leaves in the registers
 * and on the stack; the two registers that count the walk are the caller's. 1: it comes in. */
static int of_test(Sh4 *restrict c, const u32 form, const u32 i) {
    u32 *const r = c->r, *const fr = c->fr;
    const u8 *const e = OF_AT(OF_LIST) + 16u * i;
    const u32 record = of_r32(e + 8), fl = (u32)of_s16(e + 2);
    const u32 at = of_r32(OF_AT(of_r32(OF_AT(OF_OWNER))) + 4) + 20u * ((u32)of_s16(OF_AT(record)) & 0x7FFFu);
    const u8 *const row = OF_AT(at);
    const u32 kind = (u32)of_s16(row + 2);
    if (!OF_PLANT(8)) memcpy(OF_AT(r[15]), &(u32){fl & 2u}, 4);
    c->mem_stores++;
    r[1] = 0x7FFFu;
    r[2] = 2;
    if (form == 2) { r[9] = at; r[10] = record; r[3] = 1; }
    else { r[10] = at; r[11] = record; r[3] = kind; }
    if (kind & 1u) { r[0] = 4; fr[12] = of_r32(row + 4); }
    else if (kind & 2u) {
        r[0] = form == 2 ? 0x8C0912A4u : 0x8C0913E8u;
        fr[12] = OF_ALWAYS;
        r[4] = 1;
        return 1;
    } else { r[0] = form == 2 ? 0x8C0912A8u : 0x8C0913ECu; fr[12] = OF_RANGE; }
    r[3] = 4;
    if (kind & 4u) {
        r[2] = OF_VISIBLE;
        r[1] = of_r32(OF_AT(OF_VISIBLE));
        if (r[1] == 0) { r[4] = 1; return 1; }
    }
    r[3] = 0;                                               /* no kept position */
    fr[7] = fr[12]; fr[5] = fr[13]; fr[6] = fr[15];
    c->pr = form == 2 ? OF_TWO_PR : OF_ONE_PR;
    const u8 *const p = OF_AT(record) + 8;
    fr[8] = of_r32(p); fr[9] = of_r32(p + 4); fr[10] = of_r32(p + 8);
    const f32 far = u2f(fr[12]), dx = FCANON(u2f(fr[14]) - u2f(fr[8]));
    fr[3] = f2u(dx);
    f32 d = FCANON(dx * dx);
    int near = 0;
    if (!(d > far)) {
        const f32 dy = FCANON(u2f(fr[13]) - u2f(fr[9]));
        fr[5] = fr[0] = f2u(dy);
        d = FCANON(dy * dy + d);
        if (!(d > far)) {
            const f32 dz = FCANON(u2f(fr[15]) - u2f(fr[10]));
            fr[6] = fr[0] = f2u(dz);
            d = FCANON(dz * dz + d);
            near = !(d > far);
        }
    }
    r[0] = (u32)near;
    if (form == 2) {
        r[5] = r[12];
        if (!near && r[12]) {
            const u8 *const q = OF_AT(r[12]);
            const f32 r2 = u2f(OF_OTHER), ex = FCANON(u2f(fr[8]) - of_f32(q));
            fr[3] = of_r32(q);
            fr[7] = OF_OTHER;
            fr[8] = f2u(ex);
            r[5] += 4;
            d = FCANON(ex * ex);
            if (!(d > r2)) {
                const f32 ey = FCANON(u2f(fr[9]) - of_f32(q + 4));
                fr[3] = of_r32(q + 4);
                fr[9] = fr[0] = f2u(ey);
                r[5] += 4;
                d = FCANON(ey * ey + d);
                if (!(d > r2)) {
                    const f32 ez = FCANON(u2f(fr[10]) - of_f32(q + 8));
                    fr[3] = of_r32(q + 8);
                    fr[10] = fr[0] = f2u(ez);
                    d = FCANON(ez * ez + d);
                    near = !(d > r2);
                }
            }
            r[0] = (u32)near;
        }
    }
    fr[4] = f2u(d);
    r[4] = r[0];
    return near;
}

/* The registers behind the places lo to hi - 1, none of which comes in: what the last test left, and the places after it that
 * were not tested. (Only fr0 can be another one: a place that is too far by its first difference does not write it.) */
static void of_passed(Sh4 *restrict c, const u32 form, const u32 lo, const u32 hi) {
    const u8 *const list = OF_AT(OF_LIST);
    if (hi <= lo) return;
    const u32 fl = (u32)of_s16(list + 16u * (hi - 1u) + 2);
    u32 i = hi - 1u <= g_of.top ? hi : g_of.top + 1u;
    int lives = 0;
    for (; i > lo; i--) {
        const s32 f = of_s16(list + 16u * (i - 1u) + 2);
        if (f >= 0) continue;
        if (!(f & 1)) { of_test(c, form, i - 1u); break; }
        lives = 1;
    }
    if (i == hi) return;
    c->r[0] = c->r[4] = fl;
    if (lives) c->r[2] = 1;
}

/* From the place lo to the next one that is to come in, or to the end of the walk */
static void of_go(Sh4 *restrict c, const u32 form, u32 lo) {
    const u32 n = g_of.n, from = lo;
    for (;;) {
        const u32 hi = g_of.w < g_of.nw ? g_of.want[g_of.w++] : n;
        of_passed(c, form, lo, hi);
        lo = hi;
        if (hi == n || LIKELY(of_test(c, form, hi))) break;
        lo++;                       /* (its record or its row has changed since: then it was tested and is passed over) */
    }
    if (form == 2) { c->r[11] = OF_LIST + 16u * lo; c->r[8] = n - 1u - lo; }
    else { c->r[12] = OF_LIST + 16u * lo; c->r[9] = n - 1u - lo; }
    SET_T(c, 0);
    if (lo == n) {
        c->pc = form == 2 ? OF_TWO_END : OF_ONE_END;
        g_of.live = 0;
    } else {
        c->pc = form == 2 ? OF_TWO_YES : OF_ONE_YES;
        g_of.live = form;
        g_of.i = lo;
        g_of.sp = c->r[15];
    }
    const u32 cost = OF_CHARGE * (lo - from + (lo < n));
    c->slice_left -= (s32)cost;
    NATIVE_INSNS(c, cost);
}

/* One of the two loops, at its end where a search begins (OF_BEGIN), at its end behind a place that came in (OF_NEXT) or at its
 * branch back, on the place behind that one (OF_BACK): 1 answered, 0 the game goes on by itself */
enum { OF_BEGIN = -1, OF_NEXT = 0, OF_BACK = 1 };
static int of_walk(Sh4 *restrict c, const u32 form, const int from) {
    const u32 left = form == 2 ? c->r[8] : c->r[9], at = form == 2 ? c->r[11] : c->r[12];
    if (from != OF_BEGIN) {
        const u32 i = g_of.i + (u32)from;
        if (LIKELY(g_of.live == form && g_of.sp == c->r[15] && at == OF_LIST + 16u * i && left == g_of.n - 1u - i &&
                   !NOFIT(c->slice_left < (s32)(OF_CHARGE * (left + 2u))))) {
            OF_WATCH(c, OF_BEFORE);
            of_go(c, form, g_of.i + 1u);
            OF_WATCH(c, OF_AFTER);
            return 1;
        }
    } else {
        const u32 n = form == 2 ? left : left + 1u, S = c->r[15];
        if (n - 1u < OF_MAX && at == OF_LIST && (form == 2 || c->r[8] == 1u) && !(c->fpscr & (FPSCR_PR | FPSCR_SZ)) &&
            !(S & 3u) && ram_in(S, 4) && !g_code_line[(S & (RAM_SIZE - 1u)) >> 5] &&
            !NOFIT(c->slice_left < (s32)(OF_CHARGE * (n + 2u))) && (!KEYMIX_BUILT || g_objfar_on) && of_decide(c, form, n)) {
            OF_WATCH(c, OF_BEFORE);
            of_go(c, form, 0);
            OF_WATCH(c, OF_AFTER);
            return 1;
        }
    }
    if (from == OF_BEGIN || g_of.live) OF_WATCH(c, OF_DECLINED);
    objfar_forget();
    return 0;
}

/* 0x8C09125E, 0x8C091260, 0x8C091266 */
static void of_two_next(Sh4 *restrict c) {
    if (!of_walk(c, 2, OF_NEXT)) {        /* add #16,r11 ; add #-1,r8 ; cmp/pz r8 ; bf 8C09126A */
        c->r[11] += 16u;
        c->r[8] -= 1u;
        SET_T(c, (s32)c->r[8] >= 0);
        c->pc = (s32)c->r[8] >= 0 ? OF_TWO_BACK : OF_TWO_END;
        c->slice_left -= 4;
        NATIVE_INSNS(c, 4);
    }
    RECOMP_NEXT(c);
}
static void of_two(Sh4 *restrict c) {
    if (!of_walk(c, 2, OF_BEGIN)) {
        c->r[8] -= 1u;
        SET_T(c, (s32)c->r[8] >= 0);
        c->pc = (s32)c->r[8] >= 0 ? OF_TWO_BACK : OF_TWO_END;
        c->slice_left -= 3;
        NATIVE_INSNS(c, 3);
    }
    RECOMP_NEXT(c);
}
static void of_two_back(Sh4 *restrict c) {
    if (!of_walk(c, 2, OF_BACK)) {          /* bra 8C091120 ; nop */
        c->pc = OF_TWO_TOP;
        c->slice_left -= 2;
        NATIVE_INSNS(c, 2);
    }
    RECOMP_NEXT(c);
}

/* 0x8C0914BA, 0x8C0914BE, 0x8C0914C2: declined, the native of this loop goes on (game_native.c) */
static void of_one_next(Sh4 *restrict c) {
    if (!of_walk(c, 1, OF_NEXT)) RECOMP_MUSTTAIL return gn_cull(c);
    RECOMP_NEXT(c);
}
static void of_one(Sh4 *restrict c) {
    if (!of_walk(c, 1, OF_BEGIN)) RECOMP_MUSTTAIL return gn_cull(c);
    RECOMP_NEXT(c);
}
static void of_one_back(Sh4 *restrict c) {
    if (!of_walk(c, 1, OF_BACK)) RECOMP_MUSTTAIL return gn_cull(c);
    RECOMP_NEXT(c);
}

/* The heads of the routines that write the list: one instruction of theirs, as the interpreter does it */
static void of_list(Sh4 *restrict c) {
    if (!(OF_PLANT(13) || (c->pc == OF_RESET ? OF_PLANT(3) : OF_PLANT(2)))) objfar_forget();
    sh4_step1(c);
}

int objfar_lookup(u32 pc, RecompFront *fe) {
    static u32 epoch;
    static u8 ok;
    if (pc - OF_LO >= OF_BYTES) return 0;
    RecompFn fn;
    switch (pc) {
    case OF_TWO: fn = of_two; break;
    case OF_TWO_NEXT: fn = of_two_next; break;
    case OF_TWO_BACK: fn = of_two_back; break;
    case OF_ONE: fn = of_one; break;
    case OF_ONE_BACK: fn = of_one_back; break;
    case OF_ONE_NEXT: fn = of_one_next; break;
    case OF_CLEAR: case OF_ADD: case OF_RELEASE: case OF_COMPACT: case OF_RESET: fn = of_list; break;
    default: return 0;
    }
    int on = g_objfar_on;
#if KEYMIX_BUILT
    on |= keymix_mask() != 0; /* (in a mixed run they stand there always and ask the switch themselves) */
#endif
    if (!g_fast || !g_native_enabled || !on ||
        !recomp_code_ok(OF_LO, OF_BYTES, OF_HASH, &epoch, &ok)) {
        objfar_forget(); /* from here on nobody sees what happens to the list */
        return 0;
    }
    fe->n = 1; /* the native asks the slice itself */
    fe->fn = fn;
    return 1;
}
#else
int objfar_lookup(u32 pc, RecompFront *fe) { (void)pc; (void)fe; return 0; }
void objfar_forget(void) {}
#endif

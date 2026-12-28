/* The forged test of the glowing trails' natives (host only; source/core/natives/trails.h, plainmodel.h, included here): each case is a
 * constructed state; the native's function runs on it, then the reference runs from the same state, and everything is compared: the
 * whole CPU struct, the instruction and store counts, every byte of the test's regions of main RAM, the store queues and their two
 * registers (every 512th case: all of main RAM), and that a declined call changed nothing at all. A model that is given up late may leave points and words of the list: the reference then runs from there and
 * from the state before to the call's end, and all of main RAM must be the same. Whether a case must be answered or declined is worked out
 * by the test from what it built.
 *
 * The reference:
 *  - as tests/run.sh builds it (no game data): models that go step by step as the game's code does, through the same memory;
 *  - with -DTRAILS_REAL also the interpreter on the game's own code, out of a main-RAM dump (your own; never part of this
 *    repository): the models are then checked against it in the same run. After the cases each byte of the game's code that an
 *    answer rests on is changed once (guard): the lookup must refuse the native, and give it again with the byte back.
 *
 * The cases: polygons of 0 to 18 corners, lists, strips and fans of 0 to 40 triangles, plain and textured, see-through and opaque,
 * filled and not; before and behind both planes, exactly on them, cut by the near one once and in every corner; the corners, colours
 * and u v at 0x8C and 0x0C, on the caller's stack, beside and over the words written, not on 4 bytes, outside RAM; a textured polygon
 * without colours; the next place in either queue, the lowest and the last that RAM has, another one; numbers that are none; the
 * library's pointers and its mode changed; FPSCR.SZ and PR; a watched line under and beside each word written; the slice short;
 * both rounding modes and denormals flushed or not; any other register. And steps of Tails' trails: every age, the ones that are left to
 * the game (the first, the last, a strike), the quad drawn, cut and too far, the piece near the player and not, any colours, a watched
 * line under each word, and conditions that make one of the calls inside decline, or the test does (TR_REFUSE): then the step must stand at that very call. And
 * simple models: of 1 to 60 points, 1 to 3 sets, some of the same material, strips that begin either way, the three ways to a colour,
 * a point beyond each edge and plane, a sphere away from the picture, parts at 0x0C and over the words written, and one of each kind
 * that must be declined.
 *
 *   clang -O2 -std=gnu11 -w -ffp-contract=off -Isource tests/trails_check.c -o build/tests/trails.exe
 *   build/tests/trails.exe CASES [SEED] [PLANT]
 *
 *   H=source/platform/host; S="$(find source/core -name '[a-z]*.c') $H/dnstats.c $H/njcheck.c $H/walkcheck.c"
 *   clang -O2 -std=gnu11 -w -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource -DRECOMP_EMPTY -DTRAILS_REAL \
 *         tests/trails_check.c $S -o build/trails_real.exe
 *   build/trails_real.exe CASES SEED PLANT <main-RAM dump, 16 MB>
 *
 * PLANT k builds in a planted fault (trails.h TR_PLANT), and the run must find mismatches: that is its OK.
 *  1 inputs over the library's words not seen, 2 inputs over the place written not seen, 3 the library's watched lines ignored, 4 the
 *  stack's, 5 the list's, 6 a bit of the header's first word left in, 7 an opaque header sent as it is kept, 8 one queue left with the
 *  wrong corner, 9 the corners in their own order, 10 a corner exactly on the far plane taken for one beyond it, 11 the place in the
 *  frame not written, 12 the list's place not moved on, 13 a store too few, 14 a triangle that the near plane cuts sent whole, 15 a
 *  colour taken from the wrong corner, 16 a store too few for the triangles; for the steps 17 the first of two blending calls leaves its
 *  item out, 18 a strike left out, 19 their watched lines ignored, 20 one corner one bit off, 21 the colours one step wrong at one age;
 *  for the models 22 inputs over the points not seen, 23 the library's watched lines ignored, 24 the points', 25 a header too many
 *  where the material stays, 26 a colour not added, 27 a strip that begins the other way not seen, 28 a triangle seen from its edge
 *  sent, 29 a store too few, 30 a later header with the wrong rest of the queue, 31 strips over the place written not seen;
 *  32 the stack left as at a step's end when its second blending is declined, 33 a word written far behind the list by a model given up late
 * Without a plant every kind of case must have been met (the cells). Last line: "trails: OK ..." (exit 0) or "trails: FAIL ..."
 * (exit 1). */
static int g_plant;
#define RT_TEST
#define RT_PLANT(k) 0
#define TR_PLANT(k) (g_plant == (k))
static unsigned g_refuse;       /* the call of a step that declines: 1 the first blending, 2 the quad, 3 the second blending, 4 whether it leaves; 0 none */
#define TR_REFUSE(k) (g_refuse == (k))
#include "core/natives/trails.h"
#ifdef TRAILS_REAL
#include "core/natives/ninja_native.h"
#endif
#include <fenv.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64)
#include <xmmintrin.h>
#define FLUSH_ZERO(on) _mm_setcsr((_mm_getcsr() & ~0x8040u) | ((on) ? 0x8040u : 0))
#else
#define FLUSH_ZERO(on) ((void)(on))
#endif

#ifndef TRAILS_REAL
_Alignas(64) u8 g_ram_arr[RAM_SIZE + RAM_PAD];
u8 g_code_line[(RAM_SIZE >> 5) + MEM_LINES_OVER];
void (*g_io_write_hook)(u32 a, int size, u32 v);
u32 g_sq[16], g_p4[256][64], g_fsca_sin[0x4001];
int g_trails = TRL_BUILT;
#else
void dc_log(const char *fmt, ...) { va_list ap; va_start(ap, fmt); vprintf(fmt, ap); va_end(ap); } /* main.c's */
volatile int g_render_job_step;     /* render_job_host.c's */
#endif

/* ---- random ---- */
static u64 g_x;
static u32 rnd(void) { g_x ^= g_x << 13; g_x ^= g_x >> 7; g_x ^= g_x << 17; return (u32)(g_x >> 16); }
static u32 below(u32 n) { return (u32)(((u64)rnd() * n) >> 32); }
static int one_in(u32 n) { return below(n) == 0; }
static f32 rand_m(f32 to) { return (f32)((double)to * ((double)rnd() / 2147483648.0 - 1.0)); }
static u32 rand_odd(void) {
    const u32 s = rnd() & 0x80000000u, k = below(4);
    return s | (k == 0 ? 0u : k == 1 ? 1u + below(0x7FFFFFu) : k == 2 ? 0x7F800000u : 0x7F800001u + below(0x7FFFFEu));
}

/* ---- the memory the cases use ---- */
#define L0 0x0000E000u          /* the stack */
#define L1 0x0000F800u
#define A0 0x00A00000u          /* the inputs */
#define A1 0x00A04000u
#define D0 0x00B00000u          /* where it is sent */
#define D1 0x00B04000u
#define W0 0x00900000u          /* a trail's task, its work, its place */
#define W1 0x00900800u
#define PART(a, n) {0, (a), (a) + (n)}
static const struct { int kind; u32 lo, hi; } k_reg[] = {   /* 0 RAM, 1 the queues, 2 their registers */
    {0, L0, L1}, {0, A0, A1}, {0, D0, D1}, {0, W0, W1},
    PART(0x88F500u, 0x720u),    /* the library: the view and the drawing state */
    PART(0x890040u, 64u),       /* its block for polygons */
    PART(0x890160u, 0x60u),     /* its block for models */
    PART(0x8A31C0u, 0x140u),    /* its block for headers */
    PART(0x8A3300u, 64u),       /* the lists' next places */
    PART(0x8A2E70u, 4u), PART(0x671CA8u, 16u), PART(0x67BF40u, 0x160u), /* what a header is built from */
    PART(0x257A00u, 64u),       /* the trails' colours and quads */
    PART(0x7A2200u, 0xA0u),     /* their corners */
    PART(0x18B72Cu, 4u),        /* the first player's point */
    PART(0x7AC800u, 0x900u),    /* a model's points on the screen (of 71: the cases have fewer) */
    PART(0x8E9E60u, 64u), PART(0x8EA2E0u, 96u),     /* the view, its colours */
    PART(0x8B0000u, 0x2000u), PART(RAM_SIZE - 0x4000u, 0x4000u),    /* the lowest and the last places for a list */
    {1, 0, sizeof g_sq}, {2, 14 * 4, 16 * 4}};
#define NREG (sizeof k_reg / sizeof k_reg[0])
static u8 *reg_at(u32 i) { u8 *const m[] = {g_ram_arr, (u8 *)g_sq, (u8 *)g_p4}; return m[k_reg[i].kind] + k_reg[i].lo; }
static u32 reg_len(u32 i) { return k_reg[i].hi - k_reg[i].lo; }
typedef struct Img { u8 part[0x20000], *ram; } Img;
static Img g_before, g_after;
static void img_take(Img *m, int all) {
    for (u32 i = 0, o = 0; i < NREG; o += reg_len(i++)) memcpy(m->part + o, reg_at(i), reg_len(i));
    if (all) memcpy(m->ram, g_ram_arr, RAM_SIZE);
}
static void img_put(const Img *m, int all) {
    if (all) memcpy(g_ram_arr, m->ram, RAM_SIZE);
    for (u32 i = 0, o = 0; i < NREG; o += reg_len(i++)) memcpy(reg_at(i), m->part + o, reg_len(i));
}
static int img_same(const Img *m, int all, char *where) {
    static const char *const k_what[] = {"ram", "queues", "p4"};
    for (u32 i = 0, o = 0; i < NREG; o += reg_len(i++)) {
        const u8 *const is = reg_at(i), *const want = m->part + o;
        if (!memcmp(is, want, reg_len(i))) continue;
        u32 k = 0, x, y;
        while (!memcmp(is + k, want + k, 4)) k += 4;
        memcpy(&x, is + k, 4); memcpy(&y, want + k, 4);
        sprintf(where, "%s+%06X is %08X, not %08X", k_what[k_reg[i].kind], (unsigned)(k_reg[i].lo + k), (unsigned)x, (unsigned)y);
        return 0;
    }
    if (all && memcmp(g_ram_arr, m->ram, RAM_SIZE)) { strcpy(where, "ram outside the regions"); return 0; }
    return 1;
}

/* ---- the models: the game's code step by step, through main RAM ---- */
static u32 g_count;             /* its instructions */
static u8 *at(u32 a) { return g_ram_arr + (a & (RAM_SIZE - 1u)); }
static u32 ld32(u32 a) { u32 v; memcpy(&v, at(a), 4); return v; }
static f32 ldf(u32 a) { return u2f(ld32(a)); }
static s32 ld16s(u32 a) { s16 v; memcpy(&v, at(a), 2); return v; }
static void put32(u32 a, u32 v) { memcpy(at(a), &v, 4); }
static void putf(u32 a, f32 v) { put32(a, f2u(v)); }
static void st32(Sh4 *c, u32 a, u32 v) { put32(a, v); c->mem_stores++; }
static void st16(Sh4 *c, u32 a, u32 v) { const u16 h = (u16)v; memcpy(at(a), &h, 2); c->mem_stores++; }
static void st8(Sh4 *c, u32 a, u32 v) { *at(a) = (u8)v; c->mem_stores++; }
static void push(Sh4 *c, u32 v) { c->r[15] -= 4; st32(c, c->r[15], v); }
static u32 pop(Sh4 *c) { const u32 v = ld32(c->r[15]); c->r[15] += 4; return v; }
static f32 cn(f32 f) { return f != f ? u2f(0x7FC00000u) : f; }
#define OPS(k) (g_count += (k))
#define F(i) u2f(c->fr[i])
#define SF(i, v) (c->fr[i] = f2u(v))

/* a word or a line into the store queue at sq, and the queue sent */
static void sq32(Sh4 *c, u32 sq, u32 v) { g_sq[(sq >> 2) & 15u] = v; c->mem_stores++; }
static void sq_send(Sh4 *c, u32 sq) {
    const u32 to = (g_p4[0][14 + (sq >> 5 & 1u)] >> 2 & 7u) << 26 | (sq & 0x03FFFFE0u);
    for (u32 i = 0; i < 8; i++) st32(c, to + 4 * i, g_sq[(sq >> 2 & 8u) + i]);
}
/* 0x8C638E0C: a point */
static void m_point(Sh4 *c, u32 from, u32 to) {
    f32 v[4] = {ldf(from), ldf(from + 4), ldf(from + 8), 1.0f};
    OPS(12);
    for (u32 i = 0; i < 4; i++) SF(i, cn(u2f(c->xf[i]) * v[0] + u2f(c->xf[4 + i]) * v[1] + u2f(c->xf[8 + i]) * v[2] + u2f(c->xf[12 + i]) * v[3]));
    for (s32 i = 2; i >= 0; i--) st32(c, to + 4 * i, c->fr[i]);
}
/* 0x8C64F4FC: is every corner before the far plane? */
static int m_far(Sh4 *c, u32 set, u32 n) {
    u32 *const r = c->r;
    OPS(5); r[5] = n; r[7] = 0x8C88F554u; r[6] = 0; r[4] = ld32(set);
    while ((s32)r[6] < (s32)n) {
        OPS(5); SF(3, ldf(r[7])); SF(2, ldf(r[4] + 8)); r[0] = 8;
        if (F(2) > F(3)) { OPS(2); r[0] = 0; return 0; }
        OPS(4); r[6]++; r[4] += 12;
    }
    OPS(3); r[0] = 1;
    return 1;
}
/* 0x8C64F780: the cut at the near plane, from one set into the other */
static u32 m_cut(Sh4 *c, u32 from, u32 n, u32 to, u32 how) {
    u32 *const r = c->r;
    const u32 uv = how >> 31, was = r[15];
    u32 k = 0, before = n - 1;
    OPS(17);
    for (u32 i = 14; i >= 8; i--) push(c, r[i]);
    r[15] -= 36;
    r[4] = from; r[5] = n; r[6] = to;
    const u32 L = r[15];
    for (u32 i = 0; i < n; i++) {
        const u32 ip = ld32(from), ic = ld32(from + 4), op = ld32(to), oc = ld32(to + 4);
        const f32 near = ldf(0x8C88F550u);
        OPS(23);
        r[7] = ip; r[2] = ip + 12 * before;
        SF(2, cn(ldf(r[2] + 8) - near)); SF(1, cn(ldf(ip + 12 * i + 8) - near));
        SF(2, cn(F(2) * F(1))); SF(3, 0.0f);
        if (F(3) > F(2)) {
            const u32 p = ip + 12 * before, q = ip + 12 * i, o = op + 12 * k;
            OPS(67);
            st32(c, L, p); st32(c, L + 32, q);
            SF(4, ldf(p + 8)); SF(2, cn(near - F(4))); SF(1, cn(ldf(q + 8) - F(4)));
            SF(4, cn(F(2) / F(1))); SF(0, F(4));
            SF(5, ldf(p)); SF(2, cn(ldf(q) - F(5))); SF(1, cn(F(0) * F(2) + F(5)));
            st32(c, o, c->fr[1]); st32(c, L, ip); st32(c, L + 28, p);
            SF(5, ldf(p + 4)); SF(2, cn(ldf(q + 4) - F(5))); SF(1, cn(F(0) * F(2) + F(5)));
            st32(c, o + 4, c->fr[1]); st32(c, o + 8, f2u(near));
            if (uv) {
                const u32 iu = ld32(from + 8), ou = ld32(to + 8), a = iu + 4 * before, b = iu + 4 * i;
                OPS(48);
                st32(c, L + 24, a); st16(c, L, (u32)ld16s(a));
                SF(2, (f32)ld16s(a)); SF(1, (f32)(ld16s(b) - ld16s(a))); SF(2, cn(F(0) * F(1) + F(2)));
                st16(c, ou + 4 * k, ftrc_ref(F(2)));
                st32(c, L, iu); st32(c, L + 20, a);
                SF(2, (f32)ld16s(a + 2)); SF(1, (f32)(ld16s(b + 2) - ld16s(a + 2))); SF(2, cn(F(0) * F(1) + F(2)));
                st16(c, ou + 4 * k + 2, ftrc_ref(F(2)));
            }
            const u32 a = ic + 4 * before, b = ic + 4 * i;
            OPS(99);
            st32(c, L, ic);
            for (s32 j = 3; j >= 0; j--) {
                const s32 x = *at(a + j), y = *at(b + j);
                if (j == 2 || j == 0) { st32(c, L + 4 + 4 * j, a); st8(c, L, x); }      /* (12, 4) */
                else st32(c, L + 4 + 4 * j, a);                                         /* (16, 8) */
                SF(3, cn(F(0) * (f32)(y - x) + (f32)x));
                c->fpul = ftrc_ref(F(3));
                st8(c, oc + 4 * k + j, c->fpul);
                if (j == 2) st32(c, L, ic);
            }
            SF(2, (f32)(*at(b) - *at(a)));
            r[7] = oc + 4 * k;
            k++;
        } else OPS(2);
        OPS(12);
        r[2] = ip + 12 * i; SF(3, near); SF(2, ldf(r[2] + 8));
        if (!(F(3) > F(2))) {
            const u32 o = op + 12 * k;
            OPS(31 + 7);
            for (u32 j = 0; j < 12; j += 4) st32(c, o + j, ld32(ip + 12 * i + j));
            SF(3, ldf(ip + 12 * i + 8));
            if (uv) {
                const u32 iu = ld32(from + 8), ou = ld32(to + 8);
                OPS(12);
                st16(c, ou + 4 * k, (u32)ld16s(iu + 4 * i)); st16(c, ou + 4 * k + 2, (u32)ld16s(iu + 4 * i + 2));
            }
            r[7] = o; r[2] = ic + 4 * i;
            st32(c, oc + 4 * k, ld32(r[2]));
            k++;
        }
        OPS(4);
        if (i + 1 < n) OPS(2);
        before = i;
    }
    OPS(10);
    r[15] = was; r[0] = k;
    return k;
}
#define LB 0x8C890044u
/* 0x8C605CEC, 0x8C605D4A: the drawing context into the library's block and back */
static void m_load(Sh4 *c) {
    const u32 s = ld32(0x8C88FBF4u) + 0x90, n = ld32(0x8C88FC14u);
    OPS(41);
    for (u32 i = 0; i < 16; i += 4) st32(c, LB + i, ld32(s + i));
    st32(c, LB + 16, ld32(n)); st32(c, LB + 28, ld32(n + 4)); st32(c, LB + 32, ld32(n + 12));
    st32(c, LB + 20, ld32(n + 8)); st32(c, LB + 24, ld32(n + 16));
}
static void m_store(Sh4 *c) {
    u32 *const r = c->r;
    const u32 s = ld32(0x8C88FBF4u) + 0x90, n = ld32(0x8C88FC14u);
    OPS(41);
    for (u32 i = 0; i < 16; i += 4) st32(c, s + i, ld32(LB + i));
    st32(c, n, ld32(LB + 16)); st32(c, n + 4, ld32(LB + 28)); st32(c, n + 12, ld32(LB + 32));
    st32(c, n + 8, ld32(LB + 20)); st32(c, n + 16, ld32(LB + 24));
    r[0] = 0x9C; r[1] = n; r[2] = ld32(LB + 24); r[3] = 0x4000; r[4] = LB; r[5] = 0x8C88FC14u; r[6] = n; r[7] = ld32(LB + 20);
    SET_T(c, 1);
}
/* 0x8C606948 */
static void m_begin(Sh4 *c, u32 kind) {
    OPS(35);
    push(c, c->r[14]); push(c, c->r[13]);
    c->r[15] += 8;
    st32(c, LB, ((ld32(LB) & 0xFDFFFF00u) | (kind & 0x020000FFu)) & ~0x80u);
    st32(c, LB + 4, ld32(LB + 4));
    st32(c, LB + 8, (ld32(LB + 8) & 0xFFE7FFFFu) | (kind & 0x00180000u));
    st32(c, ld32(0x8C88FC10u), kind);
}
/* 0x8C605FBA, 0x8C605E7C, 0x8C605F0A, 0x8C605DA8: the header; returns the place behind it */
static u32 m_header(Sh4 *c, u32 uv, u32 clear) {
    const u32 way = LB + (clear ? 20 : 16), to = ld32(way), sq = (to & 0x03FFFFFFu) | 0xE0000000u;
    OPS((uv ? 36 : 34) + (clear ? 0 : 4));
    st32(c, 0x8C890068u, to & 0xFC000000u);
    g_p4[0][14] = g_p4[0][15] = to >> 24 & 28u; c->mem_stores += 2;
    if (uv) sq32(c, sq + 12, ld32(LB + 12));
    sq32(c, sq + 8, clear ? ld32(LB + 8) : (ld32(LB + 8) & 0x03EFFFFFu) | 0x20080000u);
    sq32(c, sq + 4, ld32(LB + 4));
    sq32(c, sq, ld32(LB));
    sq_send(c, sq);
    st32(c, 0x8C89006Cu, way);
    return sq + 32;
}
static u32 m_open(Sh4 *c, u32 how) {
    const u32 uv = how >> 31, clear = how & 0x40u;
    u32 to;
    OPS(3 + (uv ? clear ? 3 : 5 : 3));
    OPS(3); m_begin(c, (clear ? 0x02100002u : 0x00080002u) | (uv ? 8 : 0));
    OPS(3); to = m_header(c, uv, clear);
    if (uv) OPS(clear ? 2 : 0); else OPS(clear ? 2 : 0);
    OPS(uv ? 2 : 1);
    return to;
}
/* 0x8C64FA28, 0x8C64FBA8: the corners sent */
static void m_send(Sh4 *c, u32 n, u32 set, u32 where, u32 uv) {
    u32 *const r = c->r;
    const u32 was = r[15], V = 0x8C88F524u, ip = ld32(set), ic = ld32(set + 4), iu = uv ? ld32(set + 8) : 0;
    const f32 dist = ldf(V), kx = cn(dist * ldf(V + 52)), ky = cn(dist * ldf(V + 56));
    u32 to = ld32(where), lo = 0, hi = n - 1, i = 0;
    if (uv) { OPS(21); push(c, r[14]); push(c, r[13]); push(c, r[12]); push(c, r[10]); SF(5, 0.00390625f); SF(6, kx); SF(7, 1.0f); }
    else { OPS(22); push(c, r[14]); push(c, r[13]); push(c, r[12]); push(c, r[11]); push(c, r[10]); r[15] -= 4; SF(5, kx); SF(6, 1.0f); }
    SF(4, ky);
    for (int side = 0;;) {
        const int last = lo == hi;
        const f32 iz = cn(1.0f / ldf(ip + 12 * i + 8));
        if (uv) {
            OPS(last ? 61 : 58);
            SF(last ? 7 : 8, iz);
            sq32(c, to + 24, ld32(ic + 4 * i));
            sq32(c, to + 20, f2u(cn((f32)ld16s(iu + 4 * i + 2) * 0.00390625f)));
            c->fpul = (u32)ld16s(iu + 4 * i);
            sq32(c, to + 16, f2u(cn((f32)(s32)c->fpul * 0.00390625f)));
        } else {
            OPS(last ? 55 : side ? 48 : 53);
            if (last) { st32(c, r[15], 12 * i); SF(6, iz); } else SF(7, iz);
            sq32(c, to + 24, ld32(ic + 4 * i));
        }
        SF(0, iz);
        sq32(c, to + 12, f2u(iz));
        SF(3, cn(ldf(ip + 12 * i + 4) * ky)); SF(2, cn(iz * F(3) + ldf(V + 16)));
        sq32(c, to + 8, c->fr[2]);
        SF(3, cn(ldf(ip + 12 * i) * kx)); SF(2, cn(iz * F(3) + ldf(V + 12)));
        sq32(c, to + 4, c->fr[2]);
        sq32(c, to, last ? 0xF0000000u : 0xE0000000u);
        sq_send(c, to);
        to += 32;
        if (last) break;
        if (!side) { lo++; i = hi; } else { hi--; i = lo; }
        side = !side;
        if (lo == hi) i = lo;
    }
    st32(c, where, to);
    r[15] = was;
}
/* 0x8C6068E4: the list's place moved on */
static void m_commit(Sh4 *c, u32 to) { OPS(9); st32(c, ld32(0x8C89006Cu), (to & 0x03FFFFFFu) | ld32(0x8C890068u)); }

static void m_poly(Sh4 *c) {
    u32 *const r = c->r;
    const u32 how = r[6], uv = how >> 31, from = r[4], n = r[5];
    OPS(54);
    for (u32 i = 14; i >= 8; i--) push(c, r[i]);
    push(c, c->pr);
    r[15] -= 0x7F0;
    const u32 f = r[15], in = f + 0x7E0, out = f + 0x7D0;
    st32(c, in, f + 0x640); st32(c, in + 4, f + 0x434); st32(c, in + 8, f + 0x3B4);
    st32(c, out, f + 0x4B4); st32(c, out + 4, f + 0x330); st32(c, out + 8, f + 0x2AC);
    st32(c, f + 0x7C0, f + 0x114); st32(c, f + 0x7C4, f + 0x8C); st32(c, f + 0x7C8, f + 4);
    r[14] = from; r[12] = n; r[11] = how; r[10] = 0; r[9] = 0; r[8] = 0x8C638E0Cu;
    for (u32 i = 0; i < n; i++) { OPS(11); m_point(c, ld32(from) + 12 * i, f + 0x640 + 12 * i); r[9]++; }
    OPS(5);
    const int seen = m_far(c, in, n);
    r[2] = 0x8C64F4FCu; r[3] = f + 4;
    OPS(2);
    if (!seen) { OPS(2); SET_T(c, 1); goto out; }
    OPS(8); r[13] = how & 0x80000000u;
    for (u32 i = 0; i < n; i++) {
        if (uv) {
            OPS(25);
            st16(c, f + 0x3B4 + 4 * i, (u32)ld16s(ld32(from + 8) + 4 * i)); st16(c, f + 0x3B6 + 4 * i, (u32)ld16s(ld32(from + 8) + 4 * i + 2));
            if (ld32(from + 4)) { OPS(9); st32(c, f + 0x434 + 4 * i, ld32(ld32(from + 4) + 4 * i)); }
        } else { OPS(15); st32(c, f + 0x434 + 4 * i, ld32(ld32(from + 4) + 4 * i)); }
    }
    OPS(8);
    r[14] = m_cut(c, in, n, out, how);
    OPS(4); r[3] = 3;
    if (r[14] < 3) { SET_T(c, 0); goto out; }
    OPS(3); m_load(c);
    r[12] = 0x8C606948u;
    st32(c, f, m_open(c, how));
    OPS(4 + 2 + (uv ? 8 : 10));
    m_send(c, r[14], out, f, uv);
    OPS(3); m_commit(c, ld32(f));
    OPS(3); m_store(c);
out:
    OPS(11);
    r[15] += 0x7F0; r[1] = 0x7F0; c->pr = pop(c);
    for (u32 i = 8; i <= 14; i++) r[i] = pop(c);
}

static void m_tris(Sh4 *c) {
    u32 *const r = c->r;
    const u32 how = r[6], uv = how >> 31, from = r[4], n = r[5];
    OPS(41);
    for (u32 i = 14; i >= 8; i--) push(c, r[i]);
    push(c, c->pr);
    r[15] -= 0xCC;
    const u32 f = r[15], in = f + 0xBC, out = f + 0xAC;
    st32(c, f + 28, n); SF(4, ldf(0x8C88F524u));
    st32(c, in, f + 0x88); st32(c, in + 4, f + 0x4C); st32(c, in + 8, f + 0x40);
    st32(c, out, f + 0x58); st32(c, out + 4, f + 0x30); st32(c, out + 8, f + 0x20);
    r[14] = from; r[9] = how;
    m_load(c);
    OPS(2); r[13] = 0x8C606948u; r[11] = how & 0x80000000u;
    st32(c, f, m_open(c, how));
    OPS(8); st32(c, f + 8, how & 1);
    if (how & 2) { OPS(2); r[13] = 1; } else if (how & 1) { OPS(4); r[13] = 2; } else { OPS(3); r[13] = 3; }
    OPS(16); r[12] = 0x8C638E0Cu;
    st32(c, f + 4, 0); st32(c, f + 16, 1); st32(c, f + 20, 1); st32(c, f + 24, 1); st32(c, f + 12, how & 0x20);
    c->macl = 0;
    for (u32 k = 0; (s32)k < (s32)n;) {
        OPS(3);
        if (ld32(f + 8)) { OPS(2); r[10] = 0; } else { OPS(3); c->macl = r[10] = ld32(f + 4) * r[13]; }
        OPS(11); m_point(c, ld32(from) + 12 * r[10], f + 0x88);
        OPS(13); r[8] = ld32(f + 24); m_point(c, ld32(from) + 12 * r[8], f + 0x94);
        OPS(13); r[8]++; m_point(c, ld32(from) + 12 * r[8], f + 0xA0);
        OPS(5);
        const int seen = m_far(c, in, 3);
        OPS(2);
        if (seen) {
            const u32 at_[3] = {r[10], ld32(f + 20), ld32(f + 20) + 1};
            OPS(2);
            if (uv) {
                OPS(48);
                for (u32 i = 0; i < 3; i++) for (u32 j = 0; j < 4; j += 2) st16(c, f + 0x40 + 4 * i + j, (u32)ld16s(ld32(from + 8) + 4 * at_[i] + j));
            }
            OPS(35);
            for (u32 i = 0; i < 3; i++) st32(c, f + 0x4C + 4 * i, ld32(ld32(from + 4) + 4 * at_[i]));
            const u32 left = m_cut(c, in, 3, out, how);
            OPS(4);
            if (left >= 3) { OPS(3 + 2 + (uv ? 7 : 10)); m_send(c, left, out, f, uv); }
        } else OPS(2);
        OPS(16);
        st32(c, f + 4, ++k);
        for (u32 i = 16; i < 28; i += 4) st32(c, f + i, ld32(f + i) + r[13]);
        if (k != n) OPS(2);
    }
    OPS(3); m_commit(c, ld32(f));
    OPS(3); m_store(c);
    OPS(11);
    r[15] += 0xCC; r[1] = 0xCC; c->pr = pop(c);
    for (u32 i = 8; i <= 14; i++) r[i] = pop(c);
}

/* 0x8C0BFD40, 0x8C0C017E: a step of a trail that is neither its first nor its last and does not strike; goes on as far as a call
 * whose answer comes from somewhere else (stop: the place and pr there). The calls for the blending are rt_state's own answers: they have
 * their test and their interpreter in routines_check.c, and here too with -DTRAILS_REAL. */
static f32 m_on(Sh4 *c, u32 w, u32 i, f32 from, f32 k) {
    const f32 a = ldf(w + i), v = cn(k * cn(a - from) + a);
    st32(c, w + i, f2u(v));
    return v;
}
static int m_state(Sh4 *c, u32 side, u32 v, u32 back, u32 stop, u32 stop_pr) {
    c->r[4] = side; c->r[5] = v; c->pr = back;
    if (stop == 0x8C605568u && stop_pr == back) return 0;
    c->pc = 0x8C605568u;
    const s32 n = rt_state(c, 0x3FFFFFFF);
    if (!n) return 0;
    OPS(n);
    return 1;
}
static void m_step(Sh4 *c, int inner, u32 stop, u32 stop_pr) {
    u32 *const r = c->r;
    const u32 task = r[4], w = ld32(task + 32), q = ld32(task + 44), S = r[15], tab = inner ? 0x8C257A20u : 0x8C257A00u;
    const u32 P = inner ? 0x8C7A2250u : 0x8C7A2210u, C = P + 48, r13 = r[13], r14 = r[14], pr = c->pr;
    const f32 k = u2f(inner ? 0x3E4CCCCCu : 0x3C23D70Au);
    OPS(inner ? 8 : 9);
    push(c, r[14]); push(c, r[13]); push(c, c->pr);
    if (!inner) r[15] -= 12;
    OPS(inner ? 85 : 93);
    for (u32 i = 0; i < 12; i += 4) m_on(c, w, 44 + i, ldf(q + i), k);
    for (u32 i = 0; i < 12; i += 4) m_on(c, w, 32 + i, ldf(w + 8 + i), k);
    const u32 age = (u32)ld16s(w + 6) & 0xFFFFu;
    if (!inner && age >= 9) OPS(4);
    st16(c, w + 6, age + 1);
    OPS(265);
    const f32 by = u2f(inner ? 0x3DAAAAABu : 0x3D638E3Au), one = cn((f32)(s32)(age + 1) * by), two = cn((f32)(s32)(age + 2) * by);
    const f32 one_ = cn(1.0f - one), two_ = cn(1.0f - two);
    static const struct { u8 to, from, by_two; } k_corner[4] = {{0, 0, 1}, {4, 0, 0}, {12, 8, 1}, {8, 8, 0}};
    SF(4, one_); SF(5, two_); SF(6, one); SF(7, two);
    for (u32 i = 0; i < 4; i++)
        for (s32 j = 2; j >= 0; j--) {
            const u32 a = tab + k_corner[i].from + j;
            const f32 x = (f32)*at(a), y = (f32)*at(a + 4), f = k_corner[i].by_two ? two : one, g = k_corner[i].by_two ? two_ : one_;
            const f32 v = cn(x * g + cn(f * y));
            SF(0, x); SF(2, cn(g * v));
            if (!j && i == 2) SF(7, v);
            if (!j && i == 3) SF(6, v);
            c->fpul = ftrc_ref(F(2));
            st8(c, C + k_corner[i].to + j, c->fpul);
        }
    for (u32 i = 0; i < 24; i += 4) st32(c, P + i, ld32(w + 32 + i));
    for (u32 i = 0; i < 12; i += 4) st32(c, P + 24 + i, ld32(q + i));
    for (u32 i = 0; i < 12; i += 4) st32(c, P + 36 + i, ld32(w + 8 + i));
    c->fr[3] = ld32(w + 16);
    r[0] = 8; r[1] = ld32(w + 52); r[2] = ld32(w + 40); r[3] = q; r[6] = inner ? P + 36 : C; r[7] = inner ? tab + 8 : C + 8;
    r[inner ? 13 : 14] = 0x8C605568u; r[inner ? 14 : 13] = task;
    SET_T(c, 1);
    const u32 b = inner ? 0x8C0C0508u : 0x8C0C0152u;
    if (!m_state(c, 0, 10, b, stop, stop_pr)) return;
    OPS(3); if (!m_state(c, 1, 10, b + 6, stop, stop_pr)) return;
    OPS(5); r[3] = 0x8C63D354u; r[4] = tab + 16; r[5] = 4; r[6] = 96; c->pr = b + 16;
    if (stop == 0x8C63D354u) return;
    m_poly(c);
    OPS(3); if (!m_state(c, 0, 1, b + 22, stop, stop_pr)) return;
    OPS(3); if (!m_state(c, 1, 1, b + 28, stop, stop_pr)) return;
    r[2] = 0x8C09190Cu; r[4] = task;
    if (inner) { OPS(6); c->pr = pop(c); r[13] = pop(c); r[14] = pop(c); } else { OPS(3); c->pr = 0x8C0C0174u; }
    if (stop == 0x8C09190Cu) return;
    u32 to = 0;
    OPS(rt_range_if(c, 0x3FFFFFFF, &to, 1, 1));
    if (inner) return;
    OPS(5); r[15] += 12; c->pr = pop(c); r[13] = pop(c); r[14] = pop(c);
    (void)S; (void)r13; (void)r14; (void)pr;
}

/* 0x8C6214B4 and all it calls, for a simple model without textures and light whose sphere and points are in the picture */
#define COL 0x8C8EA2E0u
#define MUL 0x8C8E9E60u
static u32 m_half(u32 *p) { const u32 v = (u32)ld16s(*p) & 0xFFFFu; *p += 2; return v; }
static void set4(Sh4 *c, u32 a, const f32 *v) { for (u32 i = 0; i < 4; i++) st32(c, a + 4 * i, f2u(v[i])); }
/* 0x8C617B74 up to its call: the view times the light's matrix, the light's direction through it */
static void m_turn(Sh4 *c) {
    const u32 f = c->r[15], l = ld32(COL + 64);
    enum { SUMS, LIGHT, VIEW };
    static const struct { u8 at, base, plus; } k_w[] = {        /* the addresses it keeps, in the order it writes them */
        {12, VIEW, 16}, {0, LIGHT, 8}, {16, VIEW, 32}, {40, SUMS, 4}, {8, VIEW, 20}, {20, VIEW, 36}, {44, SUMS, 8}, {24, SUMS, 16}, {0, LIGHT, 24}, {4, LIGHT, 16}, {36, SUMS, 20},
        {28, SUMS, 24}, {32, SUMS, 32}, {0, LIGHT, 36}, {4, LIGHT, 40}, {8, SUMS, 40}};
    const u32 base[3] = {f + 48, l, MUL};
    for (u32 i = 0; i < sizeof k_w / sizeof k_w[0]; i++) st32(c, f + k_w[i].at, base[k_w[i].base] + k_w[i].plus);
    push(c, f + 80); (void)pop(c);
    for (u32 row = 0; row < 3; row++)
        for (u32 k = 0; k < 3; k++) {
            /* (the products are summed in an order of their own: 1 and 2 at a time from the third row on) */
            const int turned = row && k;
            f32 v = turned ? cn(ldf(l + 16 * row + 4) * ldf(MUL + 16 + 4 * k)) : cn(ldf(l + 16 * row + 8) * ldf(MUL + 32 + 4 * k));
            v = cn(turned ? ldf(MUL + 4 * k) * ldf(l + 16 * row) + v : ldf(MUL + 16 + 4 * k) * ldf(l + 16 * row + 4) + v);
            v = cn(turned ? ldf(MUL + 32 + 4 * k) * ldf(l + 16 * row + 8) + v : ldf(MUL + 4 * k) * ldf(l + 16 * row) + v);
            st32(c, f + 48 + 16 * row + 4 * k, f2u(v));
        }
    for (u32 k = 0; k < 3; k++) {
        f32 v = cn(ldf(f + 64 + 4 * k) * ldf(l + 80));
        v = cn(ldf(l + 76) * ldf(f + 48 + 4 * k) + v);
        st32(c, 0x8C89017Cu + 4 * k, f2u(cn(ldf(l + 84) * ldf(f + 80 + 4 * k) + v)));
    }
    st32(c, 0x8C890194u, ld32(l + 300)); st32(c, 0x8C890198u, ld32(l + 296));
}
/* 0x8C611116: the points, on 32 bytes each, by way of the queue */
static void m_points(Sh4 *c, u32 what, u32 normal) {
    const u32 n = ld32(what), to = ld32(what + 4);
    u32 from = ld32(what + 8), all = ld32(what + 16), any = ld32(what + 20);
    const f32 kx = ldf(what + 24), ky = ldf(what + 28);
    for (u32 i = 15; i >= 12; i--) push(c, c->fr[i]);
    push(c, 0x8C88F524u); push(c, 0x8C890178u); push(c, c->r[8]); push(c, what);
    OPS(55);
    g_p4[0][14] = g_p4[0][15] = to >> 24 & 28u; c->mem_stores += 2;
    f32 v[4];
    for (u32 i = 0;; i++, from += 12, normal += 12) {
        for (u32 k = 0; k < 4; k++)
            v[k] = cn(u2f(c->xf[k]) * ldf(from) + u2f(c->xf[4 + k]) * ldf(from + 4) + u2f(c->xf[8 + k]) * ldf(from + 8) + u2f(c->xf[12 + k]));
        if (i == n) break;
        OPS(53);
        const f32 z = v[2], iz = cn(1.0f / sqrtf(cn(z * z)));
        const f32 x = cn(cn(cn(v[0] * kx) * iz) + ldf(0x8C88F530u)), y = cn(cn(cn(v[1] * ky) * iz) + ldf(0x8C88F534u));
        const u32 edges = (u32)(y > ldf(what + 44)) << 5 | (u32)(ldf(what + 40) > y) << 4 | (u32)(x > ldf(what + 36)) << 3 | (u32)(ldf(what + 32) > x) << 2 |
                          (u32)(z > ldf(0x8C88F554u)) << 1 | (u32)(ldf(0x8C88F550u) > z);
        const u32 sq = 0xE0000000u | ((to + 32 * i) & 0x03FFFFFFu);
        sq32(c, sq + 24, f2u(iz)); sq32(c, sq + 20, f2u(y)); sq32(c, sq + 16, f2u(x)); sq32(c, sq + 12, edges);
        for (s32 k = 2; k >= 0; k--) sq32(c, sq + 4 * k, ld32(normal + 4 * k));
        sq_send(c, sq);
        all &= edges; any |= edges;
    }
    for (u32 k = 0; k < 4; k++) SF(k, v[k]);
    SF(6, kx); SF(7, ky); SF(8, ldf(0x8C88F550u)); SF(9, ldf(0x8C88F554u)); SF(10, ldf(what + 32)); SF(11, ldf(what + 36));
    OPS(12 - 1);
    st32(c, what + 16, all); st32(c, what + 20, any);
    c->r[15] += 32;
}
/* 0x8C611384: is the sphere in the picture; the light's direction once more; the points */
static void m_sphere(Sh4 *c, u32 model) {
    const u32 V = 0x8C88F524u, was = c->r[15];
    push(c, COL); push(c, MUL + 8); push(c, ld32(model + 12)); push(c, MUL + 24); push(c, MUL + 4); push(c, model); push(c, c->fr[14]); push(c, 0x8C6214EAu);
    c->r[15] -= 64;
    const u32 f = c->r[15];
    OPS(42 + 6 + 20 + 6 + 41 + 4 + 4 + 4 + 12 + 53 + 23 + 6);
    st32(c, f, model); st32(c, 0x8C890174u, 0); st32(c, 0x8C890178u, ld32(0x8C88F538u));
    const f32 kx = cn(ldf(V) * ldf(V + 52)), ky = cn(ldf(V) * ldf(V + 56));
    st32(c, 0x8C8901A0u, f2u(kx)); st32(c, 0x8C8901A4u, f2u(ky));
    for (s32 k = 2; k >= 0; k--)
        st32(c, f + 4 + 4 * k, f2u(cn(u2f(c->xf[k]) * ldf(model + 24) + u2f(c->xf[4 + k]) * ldf(model + 28) + u2f(c->xf[8 + k]) * ldf(model + 32) + u2f(c->xf[12 + k]))));
    const f32 high = cn(ldf(f + 8) + ldf(model + 36));
    st32(c, 0x8C88F594u, ld32(0x8C88F594u) + ld32(model + 8));
    const f32 d[3] = {ldf(0x8C89017Cu), ldf(0x8C890180u), ldf(0x8C890184u)}, k = ldf(0x8C890194u);
    f32 e[3];
    for (u32 i = 0; i < 3; i++) e[i] = cn(d[0] * u2f(c->xf[4 * i]) + d[1] * u2f(c->xf[4 * i + 1]) + d[2] * u2f(c->xf[4 * i + 2]) + 0.0f * u2f(c->xf[4 * i + 3]));
    const f32 by = cn(cn(1.0f / sqrtf(cn(e[0] * e[0] + e[1] * e[1] + e[2] * e[2] + 0.0f * k))) * k);
    for (s32 i = 2; i >= 0; i--) st32(c, 0x8C890188u + 4 * (u32)i, f2u(cn(e[i] * by)));
    st32(c, f + 16, ld32(model + 8)); st32(c, f + 20, ld32(0x8C88F58Cu)); st32(c, f + 24, ld32(model)); st32(c, f + 40, f2u(kx)); st32(c, f + 44, f2u(ky));
    st32(c, f + 32, ~0u); st32(c, f + 36, 0);
    static const u8 k_edge[4] = {28, 36, 32, 40};
    for (u32 i = 0; i < 4; i++) st32(c, f + 48 + 4 * i, ld32(V + k_edge[i]));
    st32(c, f + 28, ld32(model + 4));
    c->fr[14] = f2u(high);
    m_points(c, f + 16, ld32(model + 4));
    c->fr[14] = ld32(f + 64 + 4);
    OPS(2 + 4 + 3 + 3 + 14);
    st32(c, 0x8C890174u, ld32(f + 36));
    c->r[15] = was;
}
/* a corner sent: the point's place on the screen, the colour */
static void m_corner(Sh4 *c, u32 *to, u32 word, u32 point) {
    for (u32 i = 0; i < 4; i++) { c->fr[i] = ld32(COL + 16 + 4 * i); c->fr[4 + i] = ld32(point + 16 + 4 * i); }
    for (s32 i = 3; i >= 0; i--) sq32(c, *to + 16 + 4 * (u32)i, c->fr[i]);
    for (s32 i = 2; i >= 0; i--) sq32(c, *to + 4 + 4 * (u32)i, c->fr[4 + i]);
    sq32(c, *to, word);
    sq_send(c, *to);
    *to += 32;
}
/* 0x8C61FF24, 0x8C6148F4: the strips of a set */
static u32 m_strips(Sh4 *c, u32 set, u32 material, u32 model, u32 begun, u32 id, u32 to) {
    const u32 was = c->r[15], points = ld32(0x8C88F58Cu);
    u32 at_ = ld32(set + 4);
    push(c, COL); push(c, material); push(c, set); push(c, id); push(c, begun); push(c, model); push(c, 0x8C620CF8u);
    st32(c, 0x8C89019Cu, set);
    for (u32 i = 0; i < 4; i++) push(c, c->xf[i]);
    push(c, COL); push(c, at_); push(c, 0); push(c, 0x8C88F598u); push(c, begun); push(c, COL); push(c, 0x3B808080u);
    push(c, c->fr[14]); push(c, c->fr[13]); push(c, 0x8C62032Eu);
    c->r[15] -= 16;
    const u32 f = c->r[15];
    OPS(28 + 18 + 15 + 2 + 13);
    st32(c, f + 4, set); st32(c, f + 12, ld32(set) >> 16); st32(c, f + 8, 0); st32(c, f + 4, 0);
    for (;;) {
        u32 n = m_half(&at_);
        f32 side = 1.0f;
        OPS(8); st32(c, f, n);
        if (n & 0x8000u) { OPS(7); n &= 0x7FFFu; side = -1.0f; st32(c, f, n); }
        OPS(26); st32(c, f + 4, ld32(f + 4) + n); st32(c, f, n - 2);
        u32 a = points + 32 * m_half(&at_), b = points + 32 * m_half(&at_), run = to;
        int open = 0;
        do {
            const u32 e = points + 32 * m_half(&at_);
            const f32 ax = ldf(a + 16), ay = ldf(a + 20), bx = ldf(b + 16), by = ldf(b + 20), ex = ldf(e + 16), ey = ldf(e + 20);
            const f32 one = cn(bx - ax), two = cn(ey - by), three = cn(ex - bx), four = cn(by - ay);
            SF(1, three); SF(2, cn(four * three)); SF(3, 0.0f);
            const int seen = 0.0f > cn(cn(cn(one * two) - F(2)) * side);
            OPS(30 + 14);
            if (seen) {
                OPS(3);
                if (!open) { OPS(17); m_corner(c, &to, 0xE0000000u, a); }
                OPS(18); m_corner(c, &to, 0xE0000000u, b);
                open = 1;
            } else if (open) {
                OPS(29); m_corner(c, &to, 0xF0000000u, b);
                st32(c, f + 8, ld32(f + 8) + (to - run) + 32);
                run = to; open = 0;
            } else OPS(3);
            SF(4, bx); SF(5, by);
            side = -side;
            st32(c, f, --n - 2);
            a = b; b = e;
        } while (n > 2 && g_count < 1u << 20);      /* (a fault may have written over the strips: then their length is anything) */
        OPS(2);
        if (open) { OPS(24); m_corner(c, &to, 0xF0000000u, b); st32(c, f + 8, ld32(f + 8) + (to - run) + 32); }
        OPS(5);
        st32(c, f + 12, ld32(f + 12) - 1);
        if (!ld32(f + 12) || g_count >= 1u << 20) break;
        OPS(2);
    }
    OPS(25 + 14);
    st32(c, 0x8C88F59Cu, ld32(0x8C88F59Cu) + (ld32(f + 8) >> 5)); st32(c, 0x8C88F598u, ld32(0x8C88F598u) + ld32(f + 4));
    c->r[15] = was;
    return to;
}
/* 0x8C6208E8: the mesh sets */
static void m_sets(Sh4 *c, u32 model) {
    u32 *const r = c->r;
    const u32 l = ld32(COL + 64), mode = ld32(0x8C88F56Cu);
    push(c, r[15] + 12 + 48); push(c, MUL + 8); push(c, MUL + 40); push(c, MUL + 24); push(c, MUL + 4); push(c, l + 32); push(c, c->fr[15]); push(c, 0x8C62150Au);
    r[15] -= 12;
    const u32 f = r[15];
    OPS(16 + 4 + 8);
    push(c, 0x8C620916u); push(c, model); push(c, r[8]);
    m_sphere(c, model);
    OPS(9 + 2);
    st32(c, r[15] + 4, 0);
    r[15] += 12;
    OPS(4 + 5);
    st32(c, f, 0);
    u32 to = 0, begun = 0, attr = 0;
    for (;;) {
        const u32 k = ld32(f), set = ld32(model + 12) + 24 * k, old = (u32)ld16s(f + 4) & 0xFFFFu, id = ld32(set) & 0x3FFFu, m = ld32(model + 16) + 20 * id;
        OPS(7); st16(c, f + 4, id);
        if (k) OPS(5);
        if (k && id == old) { OPS(4); begun = 0x8C6068E4u; }
        else {
            attr = ld32(m + 16);
            OPS(16); st32(c, 0x8C890170u, attr);
            if (mode & 4) { OPS(9); st32(c, 0x8C890170u, attr &= ld32(0x8C88F5A0u)); st32(c, 0x8C890170u, attr |= ld32(0x8C88F5A4u)); }
            OPS(6 + 29 + 7);
            f32 v[4];
            for (u32 i = 0; i < 4; i++) v[i] = cn((f32)*at(m + 3 - i) * u2f(0x3B808080u));
            set4(c, COL + 16, v);
            if (mode & 16) { OPS(15); for (u32 i = 0; i < 4; i++) st32(c, COL + 16 + 4 * i, ld32(0x8C88F5A8u + 4 * i)); }
            else {
                OPS(3);
                if (mode & 32) { OPS(25); for (u32 i = 0; i < 4; i++) v[i] = cn(v[i] + ldf(0x8C88F5A8u + 4 * i)); set4(c, COL + 16, v); }
            }
            OPS(33);
            for (u32 i = 0; i < 3; i++) { c->fpul = *at(m + 6 - i); st32(c, COL + 36 + 4 * i, f2u(cn((f32)(s32)c->fpul * u2f(0x3B808080u)))); }
            st32(c, COL + 48, ld32(m + 8)); st32(c, f + 8, attr & 0x03600000u);
            OPS(9); st32(c, LB + 8, (ld32(LB + 8) & 0x03F800FFu) | (attr & 0xFC07FF00u));
            OPS(9 + 4 + 3); m_begin(c, 0x02100010u);
            begun = 0x8C606948u;
            OPS(2 + 3 + 2);
            to = m_header(c, 0, 0x40);
            OPS(5);
        }
        OPS(4 + 3 + 27 + 3 + (attr & 0x01000000u ? 3 : 0) + 4);
        to = m_strips(c, set, m, model, begun, id, to);
        OPS(2 + 2 + 3); m_commit(c, to);
        OPS(4 + 5);
        st32(c, f, k + 1);
        if (k + 1 >= ((u32)ld16s(model + 20) & 0xFFFFu)) break;
        OPS(3);
    }
    OPS(10);
    r[15] = f + 12 + 32;
}
static void m_model(Sh4 *c) {
    u32 *const r = c->r;
    const u32 S = r[15], model = r[4];
    OPS(5); push(c, c->pr); push(c, model); push(c, r[8]);
    m_load(c);
    OPS(5 + 250);
    for (u32 i = 14; i >= 9; i--) push(c, r[i]);
    push(c, 0x8C6214C8u);
    r[15] -= 112;
    m_turn(c);
    OPS(8); push(c, 0x8C617D74u); push(c, model); push(c, r[8]);
    m_sets(c, model);
    OPS(6 + 9 + 4 + 5);
    m_store(c);
    r[15] = S;
}

/* ---- the comparison ---- */
static u32 g_bad, g_told, g_case;
static void bad(const char *fmt, ...) {
    g_bad++;
    if (g_plant || ++g_told > 12) return;
    printf("case %u: ", (unsigned)g_case);
    va_list ap; va_start(ap, fmt); vprintf(fmt, ap); va_end(ap);
    printf("\n");
}
static int cpu_same(const Sh4 *a, const Sh4 *b, char *where) {
    Sh4 t = *b;
    t.pc = a->pc; t.cur_pc = a->cur_pc; t.slice_left = a->slice_left; t.cycles = a->cycles;
    /* loops that store in every pass: whatever the idle detector holds, its next question starts it anew */
    t.idle_target = a->idle_target; t.idle_stores = a->idle_stores; t.idle_valid = a->idle_valid; t.idle_passes = a->idle_passes;
    memcpy(t.idle_snap, a->idle_snap, sizeof t.idle_snap);
    for (u32 o = 0; o < sizeof t; o += 4)
        if (memcmp((const u8 *)a + o, (const u8 *)&t + o, 4)) {
            u32 x, y; memcpy(&x, (const u8 *)a + o, 4); memcpy(&y, (const u8 *)&t + o, 4);
            sprintf(where, "cpu+%X is %08X, not %08X", (unsigned)o, (unsigned)x, (unsigned)y);
            return 0;
        }
    return 1;
}
enum { K_POLY, K_TRIS, K_OUTER, K_INNER, K_MODEL, KINDS };
static const char *const k_kind[KINDS] = {"polygon", "triangles", "outer step", "inner step", "model"};
static const u32 k_pc[KINDS] = {TR_POLY_PC, TR_TRIS_PC, TR_OUTER_PC, TR_INNER_PC, PM_PC};
#ifdef TRAILS_REAL
static u8 g_used[RAM_SIZE >> 1];        /* the 16-bit words of the game's code that ran, or were loaded as its constants: a bit a native */
static void rests_on(u32 a, u32 n, u8 who) { for (u32 o = 0; o < n; o += 2) g_used[((a + o) & (RAM_SIZE - 1u)) >> 1] |= who; }
static void instruction(u32 pc, u8 who) {
    const u32 op = (u32)ld16s(pc) & 0xFFFFu;
    rests_on(pc, 2, who);
    if (op >> 12 == 9) rests_on(pc + 4 + 2 * (op & 255u), 2, who);
    if (op >> 12 == 13) rests_on((pc & ~3u) + 4 + 4 * (op & 255u), 4, who);
    if (op >> 8 == 0xC7) rests_on((pc & ~3u) + 4 + 4 * (op & 255u), 4, who);
    if (op >> 13 == 5 || (op & 0xFD00u) == 0x8D00u || (op & 0xF0FFu) == 0x400Bu || (op & 0xF0FFu) == 0x402Bu || op == 0x000Bu) instruction(pc + 2, who);
}
static int given(u32 pc) { RecompFront fe; return trails_lookup(pc, &fe); }
static void guard(void) {
    recomp_init();
    g_recomp_enabled = g_native_enabled = 1;
    for (u32 i = 0; i < KINDS; i++) {
        const u32 pc = k_pc[i];
        u32 bytes = 0;
        if (!given(pc)) { bad("the lookup gives no native at %08X", (unsigned)pc); continue; }
        for (u32 o = 0; o < RAM_SIZE; o++) {
            if (!(g_used[o >> 1] >> i & 1)) continue;
            const u8 was = g_ram_arr[o];
            bytes++;
            mem_write8(0x8C000000u + o, (u8)(was ^ 1u << (o & 7u)));
            if (given(pc)) bad("%08X is given with %08X changed", (unsigned)pc, (unsigned)(0x8C000000u + o));
            mem_write8(0x8C000000u + o, was);
            if (!given(pc)) bad("%08X is not given again after a change at %08X", (unsigned)pc, (unsigned)(0x8C000000u + o));
        }
        printf("guard: %08X: %u bytes of the game's code, each changed once\n", (unsigned)pc, (unsigned)bytes);
    }
}
#endif

/* A model given up late: the native has put points and words of the list in place, which the game's code, that now runs, writes again. So
 * from there and from the state before, the call must end the same: the CPU, the queues, main RAM. (The models draw a point beyond an edge as
 * they do any other, which the game does not: it is the form with -DTRAILS_REAL that takes the game's own way there.) */
static int g_whole;             /* the next case compares all of main RAM, as every 512th does */
static u32 g_late, g_late_not;
static int late_same(const Sh4 *c0, const Sh4 *a, int all, char *where) {
    static Img up;
    int same = 1;
    img_take(&up, 0);
    img_put(&g_before, 0);
    if (all && memcmp(g_ram_arr, g_before.ram, RAM_SIZE)) { strcpy(where, "ram outside the regions is written"); return 0; }
    g_late++;
#ifdef TRAILS_REAL
    static u8 *base, *end;
    if (!end) { base = malloc(RAM_SIZE); end = malloc(RAM_SIZE); }
    memcpy(base, g_ram_arr, RAM_SIZE);
    const u32 st0 = g_cpu.mem_stores;
    Sh4 q[2];
    u32 sq[2][16], ran[2];
    for (int w = 0; w < 2; w++) {
        if (w) { memcpy(end, g_ram_arr, RAM_SIZE); memcpy(g_ram_arr, base, RAM_SIZE); img_put(&up, 0); }
        q[w] = w ? *a : *c0;
        q[w].pc = PM_PC;
        q[w].slice_left = 0x3FFFFFFF;
        while (!(q[w].pc == c0->pr && q[w].r[15] == c0->r[15]) && q[w].slice_left > 0x3FFFFFFF - 3000000 && !q[w].stop) sh4_step1_body(&q[w]);
        ran[w] = 0x3FFFFFFF - q[w].slice_left;
        memcpy(sq[w], g_sq, sizeof sq[w]);
    }
    g_cpu.mem_stores = st0;
    if (q[0].pc != c0->pr || q[0].stop) { g_late--; g_late_not++; }     /* (it never comes back) */
    else if (!cpu_same(&q[1], &q[0], where)) same = 0;
    else if (ran[0] != ran[1] || memcmp(sq[0], sq[1], sizeof sq[0]) || memcmp(end, g_ram_arr, RAM_SIZE)) { strcpy(where, "ram, the queues or the count"); same = 0; }
    memcpy(g_ram_arr, base, RAM_SIZE);
#else
    static Img end;
    Sh4 was = *c0, is = *a;
    g_count = 0;
    m_model(&was);
    img_take(&end, 0);
    img_put(&up, 0);
    g_count = 0;
    m_model(&is);
    same = cpu_same(&is, &was, where) && img_same(&end, 0, where);
#endif
    img_put(&up, 0);
    return same;
}

/* expect: 1 it must answer, 0 it must decline, -1 either */
static u32 g_to, g_to_pr;       /* where the answer went, and pr there */
static s32 run_case(u32 kind, const Sh4 *c0, int expect) {
    char where[96];
    Sh4 a = *c0, b = *c0;
    const int all = (++g_case & 511u) == 0 || g_whole;
    const s32 left = c0->slice_left;
    u32 to = c0->pr;
    img_take(&g_before, all);
    const s32 n = kind == K_POLY ? tr_poly(&a, left) : kind == K_TRIS ? tr_tris(&a, left) : kind == K_OUTER ? tr_step(&a, left, &to, 0) :
                  kind == K_INNER ? tr_step(&a, left, &to, 1) : pm_model(&a, left);
    g_to = to;
    g_to_pr = a.pr;
    if (n <= 0) {
        if (kind == K_MODEL && cpu_same(&a, c0, where) && !img_same(&g_before, 0, where) && !late_same(c0, &a, all, where))
            bad("model given up late, and then the game's code ends in another way: %s", where);
        if (kind == K_MODEL) {          /* (it may have put the points and the list's next bytes there already, as the game's code will) */
            const u32 to_ = ld32(0x8C8A3308u) & (RAM_SIZE - 1u);
            for (u32 i = 0, o = 0; i < NREG; o += reg_len(i++))
                if (k_reg[i].kind == 0 && (k_reg[i].lo == 0x7AC800u || (to_ >= k_reg[i].lo && to_ < k_reg[i].hi))) {
                    const u32 from = k_reg[i].lo == 0x7AC800u ? 32 : to_ - k_reg[i].lo;
                    memcpy(reg_at(i) + from, g_before.part + o + from, reg_len(i) - from);
                }
        }
        if (!cpu_same(&a, c0, where) || !img_same(&g_before, all, where)) bad("%s declined, but %s", k_kind[kind], where);
        else if (expect == 1) bad("%s declined for no reason", k_kind[kind]);
        img_put(&g_before, all);
        return 0;
    }
    if (expect == 0) { bad("%s answered where it must decline", k_kind[kind]); img_put(&g_before, all); return 0; }
    img_take(&g_after, all);
    img_put(&g_before, all);
    g_count = 0;
    if (kind == K_POLY) m_poly(&b); else if (kind == K_TRIS) m_tris(&b); else if (kind == K_MODEL) m_model(&b); else m_step(&b, kind == K_INNER, to == c0->pr ? 0 : to, a.pr);
    if (g_count != (u32)n) bad("%s: %d instructions, the model %u (r5 %d r6 %08X, at %08X)", k_kind[kind], (int)n, (unsigned)g_count, (int)c0->r[5], (unsigned)c0->r[6], (unsigned)to);
    else if (!cpu_same(&a, &b, where) || !img_same(&g_after, all, where)) bad("%s: %s (at %08X)", k_kind[kind], where, (unsigned)to);
#ifdef TRAILS_REAL
    img_put(&g_before, all);
    Sh4 d = *c0;
    d.pc = k_pc[kind];
    const u32 st0 = g_cpu.mem_stores;   /* (a store queue sent into main RAM counts there) */
    d.slice_left = 0x3FFFFFFF;
    while (0x3FFFFFFF - d.slice_left < n && !d.stop) { instruction(d.pc, 1u << kind); sh4_step1_body(&d); }
    const s32 nd = 0x3FFFFFFF - d.slice_left;
    d.mem_stores += g_cpu.mem_stores - st0;
    g_cpu.mem_stores = st0;
    if (nd != n || d.pc != to) bad("%s: the interpreter is at %08X after %d, not at %08X after %d", k_kind[kind], (unsigned)d.pc, (int)nd, (unsigned)to, (int)n);
    else if (!cpu_same(&a, &d, where) || !img_same(&g_after, all, where)) bad("%s, against the interpreter: %s (at %08X)", k_kind[kind], where, (unsigned)to);
#endif
    img_put(&g_after, all);
    return n;
}

/* ---- cells: every kind of case must be met ---- */
enum {
    C_RZ, C_FZ, C_POLY, C_LIST, C_STRIP, C_FAN, C_FAN1, C_PLAIN, C_TEX, C_CLEAR, C_OPAQUE, C_FAR, C_ONFAR, C_CUT, C_CUTALL, C_FEW, C_ONNEAR, C_MIXED,
    C_NOCOL, C_Q0, C_Q1, C_LOW, C_FIRST, C_LAST, C_STACK, C_BESIDE, C_ODDF, C_LIB, C_OVERLIB, C_OVEROUT, C_MISAL, C_OUTSIDE, C_OUTLINE, C_NUMBER, C_FPU,
    C_WATCH, C_WBESIDE, C_SHORT, C_PLACE, C_HOOK, C_ALLFAR,
    C_OUTER, C_INNER, C_STRIKE, C_SFIRST, C_SLAST, C_STASK, C_SWATCH, C_SBESIDE, C_SFPU, C_SLEFT, C_SQUAD, C_SQUADFAR, C_SQUADCUT, C_SAWAY, C_SSHORT, C_SLOW,
    C_SODD,
    C_MODEL, C_MSETS, C_MSAME, C_MTURN, C_MPLAIN, C_MADD, C_MOWN, C_MNONE, C_MBIG, C_MODD, C_MLOW, C_MGONE, C_MAWAY, C_MNO, C_MOVER, C_MFPU, C_MWATCH, C_MBESIDE,
    C_MSHORT, C_STOP1, C_STOP2, C_STOP3, C_STOP4, C_MLATE, NCELL
};
static const char *const k_cell[NCELL] = {
    "rounding toward zero", "denormals flushed", "polygons", "lists", "strips", "fans", "fans by one", "plain", "textured", "see-through", "opaque",
    "too far", "on the far plane", "cut", "cut in every corner", "too few corners left", "on the near plane", "cut, whole and far in one call",
    "textured without colours", "in the first queue", "in the second", "inputs at 0x0C", "the lowest place", "the last place", "inputs on the stack",
    "inputs beside the words written", "no numbers", "the library not as always", "inputs over the library's words", "over the place written",
    "not on 4 bytes", "outside RAM", "an outline", "too many or none", "SZ or PR", "a watched line", "a watched line beside", "a slice too short",
    "an odd place", "the watch on slow stores", "all too far",
    "outer steps", "inner steps", "a strike", "the first step", "the last step", "a task, work or place that will not do", "a step's watched line",
    "a step's watched line beside", "a step with SZ or PR", "a step left at the blending", "a step left at its quad", "a step's quad too far",
    "a step's quad cut", "a piece that may have to leave", "a step's slice too short", "a step's pointers at 0x0C", "a step with no numbers",
    "models", "models of several sets", "sets of the same material", "strips that begin the other way", "their own colour", "a colour added", "one colour for all",
    "nothing of a model seen", "a model of many points", "a model with no numbers", "a model's parts at 0x0C", "a point that is not in the picture",
    "a sphere that is not", "a model that will not do", "a model over the place written", "a model with SZ or PR", "a model's watched line",
    "a model's watched line beside", "a model's slice too short",
    "a step stopped at its first blending", "at its quad", "at its second blending", "at the question whether it leaves", "a model given up late"};
static u64 g_cell[NCELL];

static void rand_cpu(Sh4 *c) {
    memset(c, 0, sizeof *c);
    for (u32 i = 0; i < 16; i++) { c->r[i] = rnd(); c->fr[i] = f2u(rand_m(100)); c->xf[i] = rnd(); }
    for (u32 i = 0; i < 8; i++) c->r_bank[i] = rnd();
    c->gbr = rnd(); c->vbr = rnd(); c->ssr = rnd(); c->spc = rnd(); c->sgr = rnd(); c->dbr = rnd(); c->mach = rnd(); c->macl = rnd();
    c->sr = 0x40000000u | (rnd() & 0x3F3u);
    c->fpscr = 0x00040000u | (rnd() & 0x0003FFFFu);
    c->fpul = rnd();
    c->pr = 0x8C010000u | (rnd() & 0xFFFEu);
    c->mem_stores = rnd();
    c->code_gen = 5;
    c->idle_target = 0xFFFFFFFFu;
}

static void one(void) {
    Sh4 c;
    rand_cpu(&c);
    int odd = 0, may = 0;
    const int fz = one_in(4), tris = one_in(2);
    if (fz) g_cell[C_FZ]++;
    const u32 S = 0x8C00F600u - 4 * below(512);
    const u32 kind = tris ? below(4) : 0;               /* bits 0 and 1 */
    u32 how = (rnd() & 0x7FFFFF1Cu) | 0x20u | kind | (one_in(2) ? 0x80000000u : 0) | (one_in(3) ? 0 : 0x40u);
    const u32 uv = how >> 31, clear = how & 0x40u, step = kind & 2 ? 1 : kind & 1 ? 2 : 3;
    u32 n = tris ? 1 + below(one_in(4) ? 40 : 8) : one_in(3) ? 3 + below(14) : 4;
    /* the camera: a turn and a shift; the corners where the near and the far plane show themselves */
    const f32 near = one_in(3) ? 1.0f : 0.5f + (f32)below(20), far = near + 100.0f + (f32)below(5000);
    static const f32 k_c[] = {1, 0.8f, 0.6f, 0, -0.6f, -0.8f, -1, 0.28f}, k_s[] = {0, 0.6f, -0.8f, 1, 0.8f, -0.6f, 0, -0.96f};
    const u32 turn = below(8);
    const int plain = one_in(3);        /* the matrix as it stands: the planes are met exactly */
    for (u32 i = 0; i < 16; i++) c.xf[i] = f2u(i % 5 == 0 ? 1.0f : 0.0f);
    if (!plain) {
        c.xf[0] = f2u(k_c[turn]); c.xf[2] = f2u(-k_s[turn]); c.xf[8] = f2u(k_s[turn]); c.xf[10] = f2u(k_c[turn]);
        for (u32 i = 12; i < 15; i++) c.xf[i] = f2u(rand_m(i == 14 ? 30.0f : 200.0f));
        c.xf[3] = f2u(rand_m(1)); c.xf[15] = f2u(rand_m(2));
    }
    put32(0x8C88F524u, f2u(200.0f + (f32)below(600)));
    putf(0x8C88F530u, 320.0f); putf(0x8C88F534u, 240.0f); putf(0x8C88F550u, near); putf(0x8C88F554u, far);
    putf(0x8C88F558u, one_in(3) ? 1.0f : 1.0f + rand_m(0.5f)); putf(0x8C88F55Cu, one_in(3) ? 1.0f : 1.0f + rand_m(0.5f));
    put32(0x8C88F56Cu, rnd() & ~0x5400u); put32(0x8C88FBF4u, 0x8C88F774u); put32(0x8C88FC10u, 0x8C88FBF8u); put32(0x8C88FC14u, 0x8C8A3300u);
    for (u32 i = 0; i < 4; i++) put32(0x8C88F804u + 4 * i, rnd());
    for (u32 i = 0; i < 16; i++) if (one_in(3)) g_sq[i] = rnd();
    /* where it goes */
    const u32 bytes = tris ? 32 + 128 * n : 32 + 64 * n;
    u32 to = D0 + 32 * below(64);
    if (one_in(12)) { to = 0x8B0000u; g_cell[C_FIRST]++; }
    else if (one_in(12) && bytes < 0x3000u) { to = RAM_SIZE - 256u - bytes; g_cell[C_LAST]++; }
    const u32 mir = one_in(2) ? 0x0C000000u : one_in(2) ? 0x8C000000u : 0xAC000000u;
    for (u32 i = 0; i < 5; i++) put32(0x8C8A3300u + 4 * i, 0x0C000000u | (rnd() & 0xFFFFE0u));
    const u32 place = 0x8C8A3300u + (clear ? 8 : 0);
    put32(place, mir | to);
    if (one_in(60)) { static const u32 k_no[] = {0x10800000u, 0xE0800000u, 0x8C800000u, 0x8CB00010u, 0x8CFFFFE0u, 0}; put32(place, k_no[below(6)]); odd = 1; g_cell[C_PLACE]++; }
    /* the inputs */
    const u32 most = tris ? (n - 1) * step + 3 : n, sizes[4] = {12 * most, 4 * most, 4 * most, 12};
    u32 a[4], o = A0;
    int low = 0, stack = 0;
    for (u32 i = 0; i < 4; i++) {
        const u32 m = one_in(6) ? 0x0C000000u : 0x8C000000u;
        o += 4 * below(20);
        a[i] = m + o;
        o += sizes[i];
        low |= m == 0x0C000000u;
    }
    if (one_in(10)) { a[3] = S; stack = 1; }            /* (on the caller's stack) */
    if (one_in(16) && !odd) { const u32 i = below(uv ? 4 : 2) == 3 ? 3 : below(uv ? 3 : 2); a[i] = 0x8C000000u + (one_in(2) ? to - sizes[i] : to + bytes); g_cell[C_BESIDE]++; if ((a[i] & 0xFFFFFFu) > RAM_SIZE - 64u - sizes[i]) odd = 1; for (u32 k = 0; k < 4; k++) if (k != i && !stack && a[k] == a[i]) odd = odd; }
    const u32 used = uv ? 3 : 2;
    if (!odd && one_in(40)) { a[below(used)] = 0x8C88F600u + 4 * below(0x100); odd = 1; g_cell[C_OVERLIB]++; may = 0; }
    else if (!odd && one_in(40)) { const u32 i = below(used); a[i] = 0x8C000000u + to + 4 * below(bytes / 4); odd = 1; g_cell[C_OVEROUT]++; }
    else if (!odd && one_in(60)) { a[one_in(4) ? 3 : below(used)] += 1 + below(3); odd = 1; g_cell[C_MISAL]++; }
    else if (!odd && one_in(60)) { static const u32 k_no[] = {0, 0xAC800000u, 0x8CFFFFF0u, 0x0C000100u, 0x04000000u, 0x8D000000u}; const u32 i = uv ? 2 * below(2) : below(2); a[i] = k_no[below(6)]; odd = 1; g_cell[C_OUTSIDE]++; }
    int nocol = 0;
    if (uv && !odd && !tris && one_in(8)) { nocol = 1; g_cell[C_NOCOL]++; }
    /* the corners: mostly in view, some at the planes */
    const u32 where = below(8);         /* 0 to 3 all in view, 4 some cut, 5 some too far, 6 any, 7 exact */
    int number = 0;
    if ((a[0] & 0x1C000003u) == 0x0C000000u && (a[0] & 0xFFFFFFu) >= 0x10000u && (a[0] & 0xFFFFFFu) + sizes[0] <= RAM_SIZE)
        for (u32 i = 0; i < most; i++) {
            f32 p[3] = {rand_m(300), rand_m(200), near + 1.0f + (f32)below(90)};
            if ((where == 4 || where == 6) && one_in(3)) p[2] = near - (f32)(1 + below(40));
            if ((where == 5 || where == 6) && one_in(5)) p[2] = far + (f32)(1 + below(40));
            if (where == 7 && plain) p[2] = one_in(3) ? near : one_in(3) ? far : one_in(4) ? u2f(f2u(far) + 1) : one_in(4) ? u2f(f2u(near) - 1) : p[2];
            if (!plain) {               /* back through the camera */
                const f32 x = p[0] - u2f(c.xf[12]), y = p[1] - u2f(c.xf[13]), z = p[2] - u2f(c.xf[14]);
                p[0] = k_c[turn] * x - k_s[turn] * z; p[1] = y; p[2] = k_s[turn] * x + k_c[turn] * z;
            }
            for (u32 k = 0; k < 3; k++) putf(a[0] + 12 * i + 4 * k, p[k]);
            if (one_in(400)) { put32(a[0] + 12 * i + 4 * below(3), rand_odd()); number = 1; }
        }
    for (u32 k = 1; k < 3; k++)
        if ((a[k] & 0x1C000003u) == 0x0C000000u && (a[k] & 0xFFFFFFu) >= 0x10000u && (a[k] & 0xFFFFFFu) + sizes[k] <= RAM_SIZE)
            for (u32 i = 0; i < most; i++) put32(a[k] + 4 * i, rnd());
    if (one_in(200)) { put32(0x8C88F524u + 4 * below(16) , rand_odd()); put32(0x8C88F56Cu, rnd() & ~0x5400u); number = 1; }
    if (one_in(200)) { c.xf[below(16)] = rand_odd(); number = 1; }
    if ((a[3] & 0x1C000003u) == 0x0C000000u && (a[3] & 0xFFFFFFu) + 12 <= RAM_SIZE && (a[3] & 0xFFFFFFu) >= 0x1000u) {
        put32(a[3], a[0]); put32(a[3] + 4, nocol ? 0 : a[1]); put32(a[3] + 8, uv ? a[2] : rnd());
    }
    c.r[4] = a[3]; c.r[5] = n; c.r[6] = how; c.r[15] = S;
    /* what it must decline */
    if (one_in(60)) { c.r[6] &= ~0x20u; odd = 1; g_cell[C_OUTLINE]++; }
    if (one_in(60)) { static const u32 k_n[] = {0, 1025, 0xFFFFFFFFu, 0x80000000u}, k_p[] = {0, 1, 2, 17}; c.r[5] = tris ? k_n[below(4)] : k_p[below(4)]; odd = 1; g_cell[C_NUMBER]++; }
    if (one_in(60)) { c.fpscr |= one_in(2) ? FPSCR_PR : FPSCR_SZ; odd = 1; g_cell[C_FPU]++; }
    if (one_in(50)) {
        const u32 k = below(4);
        if (k == 0) put32(0x8C88F56Cu, ld32(0x8C88F56Cu) | (0x400u << 2 * below(3)));
        else put32(k == 1 ? 0x8C88FBF4u : k == 2 ? 0x8C88FC10u : 0x8C88FC14u, 0x8C8A3320u);
        odd = 1; g_cell[C_LIB]++;
    }
    u32 wl = ~0u;
    if (one_in(20)) {
        const u32 frame = tris ? 0xEC : 0x810, so = S & 0xFFFFFFu;
        const u32 k_w[] = {so - 4 - 4 * below(frame / 4 + 7), 0x88F804u + 4 * below(4), 0x88FBF8u, 0x890044u + 4 * below(11), 0x8A3300u + 4 * below(5), to + 32 * below(4)};
        wl = k_w[below(6)] >> 5; odd = 1; g_cell[C_WATCH]++;
    } else if (one_in(20)) {
        const u32 k_w[] = {(S & 0xFFFFFFu) + 32, 0x88F820u, 0x88F7E0u, 0x88FC20u, 0x890020u, 0x890080u, 0x8A3320u, 0x8A32E0u, to - 32, to + bytes, a[0] & 0xFFFFFFu};
        wl = k_w[below(11)] >> 5; g_cell[C_WBESIDE]++;
        if (wl >= to >> 5 && wl < (to + bytes) >> 5) odd = 1;
        if (stack && wl == S >> 5) wl = ~0u;
    }
    if (wl != ~0u) g_code_line[wl] = 1;
    c.slice_left = 0x3FFFFFFF;
#ifndef SA_UNTIMED_NOSLICE
    if (one_in(30)) { c.slice_left = 1 + below(700); odd = 1; g_cell[C_SHORT]++; }
#endif
    if (one_in(100)) { g_io_write_hook = (void (*)(u32, int, u32))one; odd = 1; g_cell[C_HOOK]++; }
    if (fz) FLUSH_ZERO(1);
    const s32 done = run_case(tris ? K_TRIS : K_POLY, &c, odd ? 0 : may ? -1 : 1);
    FLUSH_ZERO(0);
    if (wl != ~0u) g_code_line[wl] = 0;
    g_io_write_hook = NULL;
    if (!done || odd) return;
    /* what it was */
    if (tris) g_cell[C_LIST + (kind == 0 ? 0 : kind == 2 ? 1 : kind == 1 ? 2 : 3)]++; else g_cell[C_POLY]++;
    g_cell[uv ? C_TEX : C_PLAIN]++; g_cell[clear ? C_CLEAR : C_OPAQUE]++; g_cell[to & 32 ? C_Q1 : C_Q0]++;
    g_cell[C_LOW] += low; g_cell[C_STACK] += stack; g_cell[C_ODDF] += number;
    u32 cut = 0, gone = 0, whole = 0;
    for (u32 k = 0; k < (tris ? n : 1); k++) {
        u32 nearer = 0, beyond = 0;
        for (u32 i = 0; i < (tris ? 3 : n); i++) {
            const u32 q = tris ? i || !(kind & 1) ? k * step + i : 0 : i;
            const f32 x = ldf(a[0] + 12 * q), y = ldf(a[0] + 12 * q + 4), z = ldf(a[0] + 12 * q + 8);
            const f32 d = u2f(c.xf[2]) * x + u2f(c.xf[6]) * y + u2f(c.xf[10]) * z + u2f(c.xf[14]);
            nearer += near > d; beyond += d > far; g_cell[C_ONFAR] += d == far; g_cell[C_ONNEAR] += d == near;
        }
        if (beyond) gone++;
        else if (!nearer) whole++;
        else { cut++; if (nearer == (tris ? 3 : n)) g_cell[C_CUTALL]++; else if (!tris && nearer * 2 >= n) g_cell[C_FEW]++; }
    }
    g_cell[C_FAR] += gone; g_cell[C_CUT] += cut; g_cell[C_MIXED] += cut && gone && whole; g_cell[C_ALLFAR] += tris && gone == n;
}

/* a step of a trail */
static void one_step(void) {
    Sh4 c;
    rand_cpu(&c);
    int odd = 0, part = 0, number = 0;
    const int fz = one_in(4), inner = one_in(2);
    if (fz) g_cell[C_FZ]++;
    const u32 S = 0x8C00F600u - 4 * below(512), ctx = 0x8C88F774u;
    const f32 near = 1.0f + (f32)below(3), far = 3000.0f + (f32)below(5000);
    /* the library: the view, the drawing state, the lists' places */
    put32(0x8C88F524u, f2u(200.0f + (f32)below(600)));
    putf(0x8C88F530u, 320.0f); putf(0x8C88F534u, 240.0f); putf(0x8C88F550u, near); putf(0x8C88F554u, far); putf(0x8C88F558u, 1.0f); putf(0x8C88F55Cu, 1.1f);
    put32(0x8C88F56Cu, rnd() & ~0x5400u); put32(0x8C88FC10u, 0x8C88FBF8u); put32(0x8C88FC14u, 0x8C8A3300u);
    for (u32 i = 0; i < 48; i++) put32(ctx + 4 * i, rnd());
    for (u32 i = 0; i < 0x40; i++) put32(0x8C8A31C0u + 4 * i, rnd());
    put32(0x8C88FBF4u, ctx);
    put32(ctx + 32, one_in(3) ? below(2) : 4 + below(200));
    if (!one_in(4)) put32(ctx + 160, rnd() & 0x9FFFFFFFu);
    put32(ctx + 0x90, (rnd() & ~0x07000000u) | 2 * below(4) << 24);
    for (u32 i = 0; i < 64; i++) put32(0x8C67BF94u + 4 * i, below(2));
    for (u32 i = 0; i < 4; i++) put32(0x8C671CA8u + 4 * i, one_in(6) ? rnd() : below(4));
    if (one_in(30)) { put32(0x8C8A2E70u, rnd()); part = 1; } else put32(0x8C8A2E70u, below(4));     /* (any: it may make the list a wrong one) */
    for (u32 i = 0; i < 16; i++) if (one_in(3)) g_sq[i] = rnd();
    const u32 to = D0 + 32 * below(64);
    for (u32 i = 0; i < 5; i++) put32(0x8C8A3300u + 4 * i, 0x0C000000u | (rnd() & 0xFFFFE0u));
    put32(0x8C8A3308u, (one_in(2) ? 0x0C000000u : 0x8C000000u) | to);
    /* the colours that a piece goes through (any), and its quad: where the corners and their colours are */
    for (u32 i = 0; i < 16; i++) put32(0x8C257A00u + 4 * i, one_in(3) ? 0 : rnd());
    put32(0x8C257A10u, 0x8C7A2210u); put32(0x8C257A14u, 0x8C7A2240u); put32(0x8C257A30u, 0x8C7A2250u); put32(0x8C257A34u, 0x8C7A2280u);
    for (u32 i = 0; i < 0x28; i++) put32(0x8C7A2200u + 4 * i, rnd());
    /* the piece: the task, its work, its place and the player it may have to stay near */
    const u32 low = one_in(8) ? 0x0C000000u : 0x8C000000u;
    u32 task = low + W0 + 4 * below(16), work = low + W0 + 0x100u + 4 * below(16), at_ = low + W0 + 0x200u + 4 * below(16), leaf = 0x8C000000u + W0 + 0x300u;
    const u32 man = 0x8C000000u + W0 + 0x400u;
    for (u32 i = 0; i < (W1 - W0) / 4; i++) put32(0x8C000000u + W0 + 4 * i, rnd());
    const u32 age = one_in(20) ? 0 : one_in(20) ? (inner ? 11 : 17) + below(3) : one_in(200) ? 0xFFFFu - below(3) : 1 + below(inner ? 10 : 16);
    const u32 first = age == 0, last = age >= (inner ? 11u : 17u), strike = !inner && age >= 9 && age < 12;
    if (first || last || strike) odd = 1;
    static const f32 k_c[] = {1, 0.8f, 0.6f, 0, -0.6f, -0.8f, -1, 0.28f}, k_s[] = {0, 0.6f, -0.8f, 1, 0.8f, -0.6f, 0, -0.96f};
    const u32 turn = below(8);
    for (u32 i = 0; i < 16; i++) c.xf[i] = f2u(i % 5 == 0 ? 1.0f : 0.0f);
    c.xf[0] = f2u(k_c[turn]); c.xf[2] = f2u(-k_s[turn]); c.xf[8] = f2u(k_s[turn]); c.xf[10] = f2u(k_c[turn]);
    c.xf[14] = f2u(one_in(8) ? rand_m(9000) : one_in(6) ? rand_m(30) : 100.0f + (f32)below(900));
    const f32 mid[3] = {rand_m(200), rand_m(200), rand_m(200)};
    for (u32 i = 0; i < 12; i++) putf(work + 8 + 4 * i, mid[i % 3] + rand_m(12));
    const u16 h = (u16)age; memcpy(at(work + 6), &h, 2);
    for (u32 i = 0; i < 3; i++) putf(at_ + 4 * i, mid[i] + rand_m(8));
    if (one_in(40)) { put32((one_in(3) ? at_ : work + 8) + 4 * below(3), rand_odd()); number = 1; }
    put32(task + 32, work); put32(task + 44, at_);
    put32(task + 28, one_in(2) ? 0 : leaf); *at(leaf + 2) &= ~8u; putf(leaf + 12, 10000.0f + (f32)below(100000));
    put32(0x8C18B72Cu, man);
    const f32 away = one_in(5) ? 2000.0f : 20.0f;
    for (u32 i = 0; i < 3; i++) putf(man + 32 + 4 * i, mid[i] + rand_m(away));
    c.r[4] = task; c.r[15] = S;
    if (one_in(40)) {           /* one that it must leave alone */
        const u32 k = below(9);
        if (k == 0) c.r[4] = task + 1 + below(3);
        else if (k == 1) c.r[4] = 0xAC900000u;
        else if (k == 2) put32(task + 32, work + 2);
        else if (k == 3) put32(task + 32, (inner ? 0x8C7A2250u : 0x8C7A2210u) - 52u);
        else if (k == 4) put32(task + 32, task + 8);
        else if (k == 5) put32(task + 32, at_ - 40);
        else if (k == 6) put32(task + 44, inner ? 0x8C7A2280u : 0x8C7A2240u);
        else if (k == 7) put32(task + 44, 0x0C002000u);
        else put32(task + 32, one_in(2) ? 0x8C257A00u - 48u : 0x8C67BF54u);
        const u32 w = ld32(task + 32);
        if (k != 0 && k != 1 && k != 2 && w != work) { const u16 h1 = 3; memcpy(at(w + 6), &h1, 2); }
        odd = 1; g_cell[C_STASK]++;
    }
    if (one_in(60)) { c.fpscr |= one_in(2) ? FPSCR_PR : FPSCR_SZ; odd = 1; g_cell[C_SFPU]++; }
    u32 wl = ~0u;
    if (one_in(20)) {
        const u32 so = S & 0xFFFFFFu, wo = work & 0xFFFFFFu, po = inner ? 0x7A2250u : 0x7A2210u;
        const u32 k_w[] = {so - 4, so - 12, wo + 6, wo + 32 + 4 * below(6), po + 4 * below(16)};
        wl = k_w[below(5)] >> 5; odd = 1; g_cell[C_SWATCH]++;
    } else if (one_in(12)) {    /* under a word of one of its calls: it goes as far as that call. Or beside them all */
        const u32 so = S & 0xFFFFFFu, frame = inner ? 12 : 24;
        const u32 k_w[] = {0x8A31D8u, 0x67BF54u, 0x88F7A0u, 0x890044u, to + 32 * below(5), so - frame - 0x810u, so - frame - 0x400u, 0x88FBF8u};
        const u32 k = below(8);
        wl = k_w[k] >> 5; part = 1; g_cell[k < 3 ? C_SLEFT : C_SQUAD]++;
    } else if (one_in(30)) {
        const u32 k_w[] = {(S & 0xFFFFFFu) + 32, 0x7A21E0u, 0x7A22C0u, 0x257A00u, W0 + 0x700u};
        const u32 k = below(5);
        wl = k_w[k] >> 5; g_cell[C_SBESIDE]++;
        part |= !k;             /* (rt_state looks at a line more than it writes) */
    }
    if (wl != ~0u) g_code_line[wl] = 1;
    c.slice_left = 0x3FFFFFFF;
    if (one_in(30)) { c.slice_left = 1 + below(5999); odd = 1; g_cell[C_SSHORT]++; }
    if (one_in(60)) { put32(0x8C88FBF4u, 0x8C8A3320u); part = 1; }
    const u32 no = one_in(6) ? 1 + below(4) : 0, alone = !part;    /* the test declines this call: the step stands there, if no other one stopped it before */
    if (no) part = 1;
    g_refuse = no;
    if (fz) FLUSH_ZERO(1);
    const s32 n = run_case(inner ? K_INNER : K_OUTER, &c, odd ? 0 : 1);
    FLUSH_ZERO(0);
    g_refuse = 0;
    if (wl != ~0u) g_code_line[wl] = 0;
    g_cell[C_SFIRST] += first; g_cell[C_SLAST] += last; g_cell[C_STRIKE] += strike;
    if (!n || odd) return;
    if (no && alone) {
        const u32 back = inner ? 0x8C0C0508u : 0x8C0C0152u;
        const u32 k_at[4] = {0x8C605568u, 0x8C63D354u, 0x8C605568u, 0x8C09190Cu}, k_pr[4] = {back, back + 16, back + 22, inner ? c.pr : 0x8C0C0174u};
        if (g_to == k_at[no - 1] && g_to_pr == k_pr[no - 1]) g_cell[C_STOP1 + no - 1]++;
        else bad("%s, its call %u declined, stands at %08X (pr %08X)", inner ? "inner step" : "outer step", (unsigned)no, (unsigned)g_to, (unsigned)g_to_pr);
    }
    if (!part && g_to != c.pr && g_to != 0x8C09190Cu) bad("%s stopped at %08X for no reason", inner ? "inner step" : "outer step", (unsigned)g_to);
    g_cell[inner ? C_INNER : C_OUTER]++; g_cell[C_SODD] += number; g_cell[C_SLOW] += low == 0x0C000000u; g_cell[C_SAWAY] += g_to == 0x8C09190Cu;
    if (!part) { const u32 end = ld32(0x8C8A3308u) & 0xFFFFFFu; g_cell[C_SQUADFAR] += end == to; g_cell[C_SQUADCUT] += end != to && end != to + 160; }
}

/* a simple model */
static void one_model(void) {
    Sh4 c;
    rand_cpu(&c);
    int odd = 0, number = 0;
    const int fz = one_in(4);
    if (fz) g_cell[C_FZ]++;
    const u32 S = 0x8C00F600u - 4 * below(512);
    /* the library: the view, the window, the drawing state, the lists' places, the light, the colours */
    const f32 near = one_in(3) ? 1.0f : 0.5f + (f32)below(20), far = near + 100.0f + (f32)below(5000), dist = 200.0f + (f32)below(600);
    putf(0x8C88F524u, dist); putf(0x8C88F530u, 320.0f); putf(0x8C88F534u, 240.0f); putf(0x8C88F550u, near); putf(0x8C88F554u, far);
    const f32 kx = one_in(3) ? 1.0f : 1.0f + rand_m(0.5f), ky = one_in(3) ? 1.0f : 1.0f + rand_m(0.5f);
    putf(0x8C88F558u, kx); putf(0x8C88F55Cu, ky);
    putf(0x8C88F540u, 0); putf(0x8C88F544u, 0); putf(0x8C88F548u, 640.0f); putf(0x8C88F54Cu, 480.0f);
    u32 mode = (one_in(2) ? rnd() & ~0x5400u : 0x36Cu) | 0x100u;
    mode &= ~2u;
    put32(0x8C88F56Cu, mode);
    put32(0x8C88FBF4u, 0x8C88F774u); put32(0x8C88FC10u, 0x8C88FBF8u); put32(0x8C88FC14u, 0x8C8A3300u);
    put32(0x8C88F58Cu, 0x8C7AC820u); put32(0x8C88F590u, 1024u);
    put32(0x8C88F5A0u, rnd() | 0x02700000u); put32(0x8C88F5A4u, rnd() & ~0x02600000u);
    for (u32 i = 0; i < 4; i++) { put32(0x8C88F804u + 4 * i, rnd()); putf(0x8C88F5A8u + 4 * i, rand_m(1)); }
    for (u32 i = 0; i < 12; i++) putf(MUL + 4 * i, rand_m(1));
    for (u32 i = 0; i < 16; i++) if (one_in(3)) g_sq[i] = rnd();
    u32 to = D0 + 32 * below(64);
    for (u32 i = 0; i < 5; i++) put32(0x8C8A3300u + 4 * i, 0x0C000000u | (rnd() & 0xFFFFE0u));
    put32(0x8C8A3308u, (one_in(2) ? 0x0C000000u : one_in(2) ? 0x8C000000u : 0xAC000000u) | to);
    if (one_in(60)) { static const u32 k_no[] = {0x10800000u, 0xE0800000u, 0x8C800000u, 0x8CB00010u, 0x8CFFFFE0u, 0, 0x8C8B0000u}; put32(0x8C8A3308u, k_no[below(7)]); odd = 1; g_cell[C_PLACE]++; }
    /* the camera */
    static const f32 k_c[] = {1, 0.8f, 0.6f, 0, -0.6f, -0.8f, -1, 0.28f}, k_s[] = {0, 0.6f, -0.8f, 1, 0.8f, -0.6f, 0, -0.96f};
    const u32 turn = below(8);
    for (u32 i = 0; i < 16; i++) c.xf[i] = f2u(i % 5 == 0 ? 1.0f : 0.0f);
    c.xf[0] = f2u(k_c[turn]); c.xf[2] = f2u(-k_s[turn]); c.xf[8] = f2u(k_s[turn]); c.xf[10] = f2u(k_c[turn]);
    for (u32 i = 12; i < 15; i++) c.xf[i] = f2u(rand_m(i == 14 ? 30.0f : 200.0f));
    if (one_in(3)) for (u32 i = 0; i < 4; i++) c.xf[4 * i + 3] = f2u(rand_m(1));
    /* the model */
    const u32 nb = 1 + below(one_in(8) ? 60 : 12), sets = 1 + (one_in(2) ? below(3) : 0), kinds = 1 + below(3);
    u32 o = A0, total = 0, room[7], a[7];               /* the model, its points, normals, sets, materials, strips, the light */
    u32 count[3][4], strips[3];
    for (u32 k = 0; k < sets; k++) { strips[k] = 1 + below(4); for (u32 s = 0; s < strips[k]; s++) total += count[k][s] = 3 + below(8); }
    const u32 sizes[7] = {40, 12 * nb + 12, 12 * nb, 24 * sets, 20 * kinds, (2 * total + 47) & ~3u, 304};
    for (u32 i = 0; i < 7; i++) { o += 4 * below(8); room[i] = o; a[i] = (one_in(8) ? 0x0C000000u : 0x8C000000u) + o; o += sizes[i]; if (a[i] < 0x10000000u) g_cell[C_MLOW]++; }
    o += 2 * PM_CORNERS + 64;       /* (a set's strips are taken to be as long as they may be) */
    const u32 bytes = 32 * sets + 64 * total;
    for (u32 i = 0; i < 76; i++) putf(a[6] + 4 * i, rand_m(1));
    put32(COL + 64, a[6]);
    int gone = 0;
    f32 mid[3] = {0, 0, 0};
    const f32 deep = near + 5.0f + (f32)below(80);
    for (u32 i = 0; i <= nb; i++) {     /* (one more is read) */
        f32 z = deep + rand_m(4), x = 10.0f + (f32)below(620), y = 10.0f + (f32)below(460);
        if (one_in(200) && i < nb) { const u32 k = below(6); if (k == 0) x = -9; else if (k == 1) x = 650; else if (k == 2) y = -9; else if (k == 3) y = 490; else if (k == 4) z = near - 0.25f; else z = far + 9; gone = 1; }
        f32 p[3] = {(x - 320.0f) * z / (dist * kx), (y - 240.0f) * z / (dist * ky), z};
        const f32 q[3] = {p[0] - u2f(c.xf[12]), p[1] - u2f(c.xf[13]), p[2] - u2f(c.xf[14])};
        p[0] = k_c[turn] * q[0] - k_s[turn] * q[2]; p[1] = q[1]; p[2] = k_s[turn] * q[0] + k_c[turn] * q[2];
        for (u32 k = 0; k < 3; k++) { putf(a[1] + 12 * i + 4 * k, p[k]); if (i < nb) { putf(a[2] + 12 * i + 4 * k, rand_m(1)); mid[k] = p[k]; } }
        if (one_in(300) && i < nb) { put32(a[one_in(2) ? 1 : 2] + 12 * i + 4 * below(3), rand_odd()); number = 1; }
    }
    put32(a[0], a[1]); put32(a[0] + 4, a[2]); put32(a[0] + 8, nb); put32(a[0] + 12, a[3]); put32(a[0] + 16, a[4]); put32(a[0] + 20, sets | rnd() << 16);
    for (u32 k = 0; k < 3; k++) putf(a[0] + 24 + 4 * k, mid[k]);
    putf(a[0] + 36, 1.0f + (f32)below(20));
    if (one_in(40)) { putf(a[0] + 24 + 4 * below(3), one_in(2) ? 1e6f : -1e6f); gone = 1; g_cell[C_MAWAY]++; }
    for (u32 k = 0; k < kinds; k++) {
        for (u32 i = 0; i < 16; i += 4) put32(a[4] + 20 * k + i, rnd());
        put32(a[4] + 20 * k + 16, (rnd() & ~0x02700000u) | 0x02100000u);
    }
    u32 p = a[5], same = 0, before = ~0u, turned = 0;
    for (u32 k = 0; k < sets; k++) {
        const u32 id = below(kinds);
        same += id == before; before = id;
        put32(a[3] + 24 * k, 0xC000u | id | strips[k] << 16); put32(a[3] + 24 * k + 4, p);
        for (u32 s = 0; s < strips[k]; s++) {
            const u32 flip = one_in(2);
            st16(&c, p, count[k][s] | flip << 15); p += 2; turned += flip;
            for (u32 i = 0; i < count[k][s]; i++, p += 2) st16(&c, p, below(nb));
        }
        if (p & 2 && one_in(2)) p += 2;
    }
    c.r[4] = a[0]; c.r[15] = S;
    /* what it must decline */
    if (one_in(12)) {
        const u32 k = one_in(4) ? 12 : below(13), set = a[3] + 24 * below(sets), m = a[4] + 20 * (ld32(set) & 0x3FFFu);
        odd = 1; g_cell[C_MNO]++;
        if (k == 0) put32(a[0] + 8, one_in(2) ? 0 : 1025);
        else if (k == 1) put32(a[0] + 20, one_in(2) ? 0 : 9);
        else if (k == 2) put32(a[0] + 4, 0);
        else if (k == 3) put32(set, ld32(set) ^ (one_in(2) ? 0x4000u : 0x8000u));
        else if (k == 4) { put32(0x8C88F56Cu, mode & ~4u); put32(m + 16, ld32(m + 16) ^ (one_in(2) ? 0x02000000u : 0x00100000u << below(3))); }
        else if (k == 5) st16(&c, ld32(set + 4), below(3));
        else if (k == 6) st16(&c, ld32(set + 4) + 2 + 2 * below(3), nb + below(4000));
        else if (k == 7) put32(0x8C88F56Cu, one_in(2) ? mode | 2 : mode & ~0x100u);
        else if (k == 8) put32(0x8C88F58Cu, 0x8C7AC840u);
        else if (k == 9) put32(0x8C88F590u, nb - 1);
        else if (k == 10) c.r[4] += 1 + below(3);
        else if (k == 11) { static const u32 k_at[] = {0, 4, 12, 16}; put32(a[0] + k_at[below(4)], one_in(2) ? 0xAC800000u : 0x8CFFFFF8u); }
        else if (one_in(2)) {           /* the points themselves where they go on the screen: each read before it is written over */
            const u32 t = 0x8C7AC820u + 20 * nb - 12;
            for (u32 i = 0; i < 12 * nb + 12; i += 4) put32(t + i, ld32(a[1] + i));
            put32(a[0], t);
        } else put32(a[0] + 4 * (one_in(2) ? 0 : 3), one_in(2) ? 0x8C7AC820u + 4 * below(8 * nb) : 0x8C890040u);
    }
    if (!odd && one_in(40)) { const u32 i = one_in(3) ? 5 : below(7); if (i == 0) c.r[4] = 0x8C000000u + to; else put32(i == 6 ? COL + 64 : i == 5 ? a[3] + 4 : a[0] + (i < 3 ? 4 * (i - 1) : 4 * i), 0x8C000000u + to);
        for (u32 k = 0; k < sizes[i]; k += 4) put32(0x8C000000u + to + k, ld32(a[i] + k)); odd = 1; g_cell[C_MOVER]++; }
    if (one_in(60)) { c.fpscr |= one_in(2) ? FPSCR_PR : FPSCR_SZ; odd = 1; g_cell[C_MFPU]++; }
    u32 wl = ~0u;
    if (one_in(20)) {
        const u32 so = S & 0xFFFFFFu;
        const u32 k_w[] = {so - 4 - 4 * below(86), 0x88F594u + 4 * below(3), 0x890170u + 4 * below(14), COL - 0x8C000000u + 16 + 4 * below(9), 0x7AC820u + 32 * below(nb), 0x88F804u + 4 * below(4),
                           0x88FBF8u, 0x890044u + 4 * below(11), 0x8A3300u + 4 * below(5), to + 32 * below(2)};
        wl = k_w[below(10)] >> 5; odd = 1; g_cell[C_MWATCH]++;
    } else if (one_in(20)) {
        const u32 k_w[] = {(S & 0xFFFFFFu) + 32, 0x88F820u, 0x88F7E0u, 0x7AC800u, 0x7AC820u + 32 * nb + 32, 0x890020u, 0x8901C0u, 0x8E9E60u, to - 32, to + bytes + 32, room[1]};
        wl = k_w[below(11)] >> 5; g_cell[C_MBESIDE]++;
    }
    if (wl != ~0u) g_code_line[wl] = 1;
    c.slice_left = 0x3FFFFFFF;
#ifndef SA_UNTIMED_NOSLICE
    if (one_in(30)) { c.slice_left = 1 + below(1500); odd = 1; g_cell[C_MSHORT]++; }
#endif
    const u32 sent = ld32(0x8C88F59Cu), late = g_late;
    g_whole = gone && (!g_plant || g_plant == 33) && one_in(4);
    if (fz) FLUSH_ZERO(1);
    const s32 n = run_case(K_MODEL, &c, odd ? 0 : number ? -1 : !gone);
    g_whole = 0;
    g_cell[C_MLATE] += g_late - late;
    FLUSH_ZERO(0);
    if (wl != ~0u) g_code_line[wl] = 0;
    g_cell[C_MGONE] += gone;
    if (!n || odd) return;
    g_cell[C_MODEL]++; g_cell[C_MSETS] += sets > 1; g_cell[C_MSAME] += same; g_cell[C_MTURN] += turned; g_cell[C_MODD] += number;
    g_cell[mode & 16 ? C_MOWN : mode & 32 ? C_MADD : C_MPLAIN]++; g_cell[C_MNONE] += ld32(0x8C88F59Cu) == sent; g_cell[C_MBIG] += nb > 32;
}

int main(int argc, char **argv) {
    const u32 cases = argc > 1 ? (u32)strtoul(argv[1], NULL, 0) : 20000;
    const u32 seed = argc > 2 ? (u32)strtoul(argv[2], NULL, 0) : 20261227u;
    g_plant = argc > 3 ? atoi(argv[3]) : 0;
    g_x = 0x9E3779B97F4A7C15ull ^ ((u64)seed << 20 | seed);
#ifdef TRAILS_REAL
    if (!mem_init()) { printf("trails: FAIL (mem_init)\n"); return 1; }
    sh4_init_tables();
    FILE *f = argc > 4 ? fopen(argv[4], "rb") : NULL;
    if (!f || fread(g_ram_arr, 1, RAM_SIZE, f) != RAM_SIZE) { printf("trails: FAIL (no 16 MB main-RAM dump)\n"); return 1; }
    fclose(f);
#endif
    g_before.ram = malloc(RAM_SIZE); g_after.ram = malloc(RAM_SIZE);
    if (!g_before.ram || !g_after.ram) { printf("trails: FAIL (out of memory)\n"); return 1; }
    for (u32 i = 0; i < NREG; i++) for (u32 o = 0; o < reg_len(i); o++) reg_at(i)[o] = (u8)rnd();
    for (u32 n = 0; n < cases; n++) {
        const int rz = one_in(3);
        if (rz) { fesetround(FE_TOWARDZERO); g_cell[C_RZ]++; }
        if (n % 4u == 3u) one_model(); else if (n % 4u == 2u) one_step(); else one();
        if (rz) fesetround(FE_TONEAREST);
    }
    if (g_plant) {
        printf("trails: %s planted fault %d: %u mismatches in %u calls\n", g_bad ? "OK" : "FAIL", g_plant, (unsigned)g_bad, (unsigned)cases);
        return !g_bad;
    }
#ifdef TRAILS_REAL
    guard();
#endif
    int empty = 0;
    printf("cells:");
    for (u32 i = 0; i < NCELL; i++) { printf(" %s %llu;", k_cell[i], (unsigned long long)g_cell[i]); empty += !g_cell[i]; }
    printf("\n");
    if (empty) printf("%d kinds of case never met\n", empty);
    printf("models given up late: %u run on to the call's end, %u not (it never comes back)\n", (unsigned)g_late, (unsigned)g_late_not);
    printf("trails: %s %u forged calls (seed %u), %u mismatches%s\n", g_bad || empty ? "FAIL" : "OK", (unsigned)cases, (unsigned)seed, (unsigned)g_bad,
#ifdef TRAILS_REAL
           ", against the interpreter on the game's code too"
#else
           ""
#endif
           );
    return g_bad || empty ? 1 : 0;
}

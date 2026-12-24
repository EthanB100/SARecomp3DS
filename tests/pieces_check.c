/* The forged test of the level's moving pieces (host only; source/core/natives/pieces.h, included here): each case is a
 * constructed state at 0x8C02907A: a few pieces with their models, both free lists, the matrix stack, the routine's frame. The
 * native runs on it, then the reference runs from the same state, and everything is compared: the place it leaves at, the whole
 * CPU struct, the instruction and store counts, every byte of both pools with the words behind them, of the lists, the matrix
 * stack, the stack and the models (every 128th case: all of main RAM), the lines of code told about, and that a declined call
 * changed nothing at all. How many of the pieces must be answered is worked out by the test from what it built.
 *
 * The reference:
 *  - as tests/run.sh builds it (no game data): a model that goes step by step as the game's code does, through the same memory;
 *  - with -DPIECES_REAL also the interpreter on the game's own code, out of a main-RAM dump (your own; never part of this
 *    repository): the model is then checked against it in the same run.
 *
 * The cases: 1 to 5 pieces of 1 to 9 models, children up to three deep (and too deep), models beside each other, with none,
 * one and all of the three turns; sets of the four kinds, without strips, with and without materials; strips of 0 to 40 points, of
 * 1,024 and of 1,025, either way round; the centre above the top list and below the lowest; points in one place, numbers that are
 * none (NaN, infinite, -0, denormal) in points, places, scales and the matrix; points named backwards, and near a border that one
 * may lead over; the free nodes and records as many as needed, one short, one more, running out in any triangle; free lists in
 * any order; names of memory at 0x0C; watched lines under a record, a node, the lists, the stacks; pointers that are none; slices too short.
 *
 *   clang -O2 -std=gnu11 -w -ffp-contract=off -Isource tests/pieces_check.c -o build/tests/pieces.exe
 *   build/tests/pieces.exe CASES [SEED] [PLANT]
 *
 *   H=source/platform/host; S="$(find source/core -name '[a-z]*.c') $H/dnstats.c $H/njcheck.c $H/walkcheck.c"
 *   clang -O2 -std=gnu11 -w -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource -DRECOMP_EMPTY -DPIECES_REAL \
 *         tests/pieces_check.c $S -o build/pieces_real.exe
 *   build/pieces_real.exe CASES SEED PLANT <main-RAM dump, 16 MB>
 *
 * PLANT k builds in a planted fault (RT_PLANT in pieces.h), and the run must find mismatches: that is its OK.
 *  101 a strip over 1,024 points taken, 102 the material's word missing, 103 the watched lines ignored, 104 the last free node not
 *  asked for, 105 a centre one step of rounding off, 106 the last free record taken, 107 a radius as large as the one before
 *  counted as larger, 108 the points of every other triangle not exchanged, 109 a new record not put in front of its list, 110 the
 *  lowest list missed by one, 111 the highest, 112 the last triangle's words left out, 113 the angle's word left out, 114 a point
 *  over the border not seen, 115 numbers that are none taken for numbers, 116 the tail of a list not joined to the next, 117 the
 *  stack taken where models may lie, 118 four bytes over a part's end, 119 a strip's numbers over it, 120 the slice's rest forgotten
 *  for the models further below
 * Without a plant every kind of case must have been met (the cells). Last line: "pieces: OK ..." (exit 0) or "pieces: FAIL ..."
 * (exit 1). */
static int g_plant;
#define RT_TEST
#define RT_PLANT(k) (g_plant == (k))
#include "core/natives/pieces.h"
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

static u8 g_told_of[RAM_SIZE >> 5];     /* the watched lines that a write was told about */
#ifndef PIECES_REAL
_Alignas(64) u8 g_ram_arr[RAM_SIZE + RAM_PAD];
u8 g_code_line[RAM_SIZE >> 5];
static u8 g_vram_arr[2 * VRAM_SIZE];
u8 *g_vram = g_vram_arr;
u8 g_vram_dirty[VRAM_SIZE >> 12];
void (*g_io_write_hook)(u32 a, int size, u32 v);
u32 g_sq[16], g_p4[256][64], g_fsca_sin[0x4001];
void mem_code_write_range(u32 off, u32 len) {
    for (u32 l = off >> 5; l <= (off + len - 1) >> 5; l++) if (g_code_line[l]) g_told_of[l] = 1;
}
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
/* 1 +-0, 2 a denormal, 3 an infinity, 4 a NaN, 5 as large as a number gets */
static u32 rand_odd(u32 kind) {
    const u32 s = rnd() & 0x80000000u;
    return s | (kind == 1 ? 0u : kind == 2 ? 1u + below(0x7FFFFFu) : kind == 3 ? 0x7F800000u : kind == 4 ? 0x7F800001u + below(0x7FFFFEu)
                                                                                             : 0x7F000000u + below(0x7FFFFFu));
}

/* ---- the memory the cases use ---- */
static u32 g_w = 0x00A00000u;   /* the models: in one of the three parts of main RAM that the routine only reads */
#define W0 g_w
#define W1 (g_w + 0x20000u)
static const u32 k_part[3] = {0x00200000u, 0x00780000u, 0x00A00000u};
#define MS0 0x007EC800u         /* the matrix stack's slots */
#define MS1 0x007ED000u
#define NWORK 6                 /* (k_reg's row of the models) */
#define TOP 0x00FF0000u         /* points at the end of RAM */
static struct { u32 lo, hi; } k_reg[] = {{0x00B000u, 0x00FC00u}, {0x02D540u, 0x02DE00u}, {0x67C580u, 0x67C5C0u},
    {0x6BA800u, 0x73F800u}, {MS0 - 0x400u, MS1}, {0x88F520u, 0x88F5E0u}, {0x00A00000u, 0x00A20000u}, {TOP, RAM_SIZE}};
#define NREG (sizeof k_reg / sizeof k_reg[0])
typedef struct Img { u8 part[0xE0000], *ram; } Img;
static Img g_before, g_after, g_model;
static void img_take(Img *m, int all) {
    u32 o = 0;
    for (u32 i = 0; i < NREG; i++) { memcpy(m->part + o, g_ram_arr + k_reg[i].lo, k_reg[i].hi - k_reg[i].lo); o += k_reg[i].hi - k_reg[i].lo; }
    if (all) memcpy(m->ram, g_ram_arr, RAM_SIZE);
}
static void img_put(const Img *m, int all) {
    u32 o = 0;
    for (u32 i = 0; i < NREG; i++) { memcpy(g_ram_arr + k_reg[i].lo, m->part + o, k_reg[i].hi - k_reg[i].lo); o += k_reg[i].hi - k_reg[i].lo; }
    if (all) memcpy(g_ram_arr, m->ram, RAM_SIZE);
}
static int img_same(const Img *m, int all, char *where) {
    u32 o = 0;
    for (u32 i = 0; i < NREG; i++) {
        const u32 n = k_reg[i].hi - k_reg[i].lo;
        const u8 *const p = g_ram_arr + k_reg[i].lo;
        if (memcmp(p, m->part + o, n)) {
            u32 k = 0, x, y;
            while (p[k] == m->part[o + k]) k++;
            k &= ~3u;
            memcpy(&x, p + k, 4); memcpy(&y, m->part + o + k, 4);
            sprintf(where, "8C%06X is %08X, not %08X", (unsigned)(k_reg[i].lo + k), (unsigned)y, (unsigned)x);
            return 0;
        }
        o += n;
    }
    if (all && memcmp(g_ram_arr, m->ram, RAM_SIZE)) { strcpy(where, "main RAM outside the regions differs"); return 0; }
    return 1;
}

/* ---- the model: the game's code step by step ---- */
static u32 g_count, g_lost;      /* the model's instructions; it met what a native has to leave alone */
static u8 *at(u32 a) { return g_ram_arr + (a & (RAM_SIZE - 1u)); }
static u32 ld32(u32 a) { u32 v; memcpy(&v, at(a), 4); return v; }
static u32 ld16s(u32 a) { s16 v; memcpy(&v, at(a), 2); return (u32)(s32)v; }
static void put32(u32 a, u32 v) { memcpy(at(a), &v, 4); }
static void put16(u32 a, u32 v) { const u16 h = (u16)v; memcpy(at(a), &h, 2); }
static void putf(u32 a, f32 v) { put32(a, f2u(v)); }
static void st32(Sh4 *c, u32 a, u32 v) {
    put32(a, v);
#ifndef PIECES_REAL
    mem_code_write_range(a & (RAM_SIZE - 1u), 4);
#endif
    c->mem_stores++;
}
static void push(Sh4 *c, u32 v) { c->r[15] -= 4; st32(c, c->r[15], v); }
static u32 pop(Sh4 *c) { const u32 v = ld32(c->r[15]); c->r[15] += 4; return v; }
static u32 canon(f32 f) { return f != f ? 0x7FC00000u : f2u(f); }
#define OPS(k) (g_count += (k))
#define F(i) u2f(c->fr[i])
#define FS(n, v) (c->fr[n] = canon(v))
#define FM(n, m) FS(n, F(n) * F(m))     /* fmul frm,frn */
#define FA(n, m) FS(n, F(n) + F(m))
#define FB(n, m) FS(n, F(n) - F(m))
#define MV(n, m) (c->fr[n] = c->fr[m])
#define FL(n, a) (c->fr[n] = ld32(a))
#define FT(n, a) st32(c, a, c->fr[n])
#define SETT(x) SET_T(c, x)
#define GETT (c->sr & 1u)

static void m_ftrv(Sh4 *c, u32 n) {
    const f32 v[4] = {F(n), F(n + 1), F(n + 2), F(n + 3)};
    for (u32 i = 0; i < 4; i++) FS(n + i, ((u2f(c->xf[i]) * v[0] + u2f(c->xf[4 + i]) * v[1]) + u2f(c->xf[8 + i]) * v[2]) + u2f(c->xf[12 + i]) * v[3]);
}
static void m_slot(Sh4 *c) {                            /* two movca, eight pairs from the end down */
    u32 *const r = c->r;
    st32(c, r[5], r[0]); r[5] += 32; st32(c, r[5], r[0]); r[5] += 32;
    for (u32 i = 8; i--;) { r[5] -= 8; st32(c, r[5], c->xf[2 * i]); st32(c, r[5] + 4, c->xf[2 * i + 1]); }
}
static void m_push(Sh4 *c) {                            /* 0x8C639BB0 */
    u32 *const r = c->r;
    OPS(6); r[1] = 0x8C88F5D8u; r[6] = 0x8C88F5DCu; r[3] = ld32(r[1]); r[2] = ld32(r[6]); SETT((s32)r[2] >= (s32)r[3]);
    if (GETT) { OPS(2); r[0] = 0; return; }
    OPS(22); r[2]++; r[1] = 0x8C88F538u; st32(c, r[6], r[2]); r[5] = ld32(r[1]); SETT(r[4] == 0);
    m_slot(c); r[5] += 64; st32(c, r[1], r[5]);
    if (GETT) { OPS(16); m_slot(c); }
    else { OPS(12); for (u32 i = 0; i < 16; i++) { c->xf[i] = ld32(r[4]); r[4] += 4; } }
    r[0] = 1;
}
static void m_pop(Sh4 *c) {                             /* 0x8C639AD8 */
    u32 *const r = c->r;
    OPS(6); r[5] = 0x8C88F5DCu; r[2] = 1; r[3] = ld32(r[5]) - r[4]; SETT(r[3] >= r[2]);
    if (!GETT) { OPS(2); r[0] = 0; return; }
    OPS(20); st32(c, r[5], r[3]); r[4] <<= 6; r[5] = 0x8C88F538u; r[1] = ld32(r[5]) - r[4]; st32(c, r[5], r[1]);
    for (u32 i = 0; i < 16; i++) { c->xf[i] = ld32(r[1]); r[1] += 4; }
    r[0] = 1;
}
static void m_move(Sh4 *c) {                            /* 0x8C63A744, r4 = 0 */
    u32 *const r = c->r;
    OPS(12); FL(4, r[5]); FL(5, r[5] + 4); FL(6, r[5] + 8); r[5] += 12; SETT(1); FS(7, 1.0f);
    m_ftrv(c, 4);
    for (u32 i = 0; i < 4; i++) c->xf[12 + i] = c->fr[4 + i];
}
static void m_sincos(Sh4 *c) { c->fpul = c->r[5]; c->fr[0] = fsca(c->fpul); c->fr[1] = fsca(c->fpul + 0x4000u); }
static void m_turn(Sh4 *c, int axis) {                  /* 0x8C63A10C (z, 2), 0x8C639E9C (y, 1), 0x8C639E08 (x, 0), r4 = 0 */
    static const u8 k_ops[3] = {21, 22, 23}, k_to[3][2] = {{4, 8}, {0, 8}, {0, 4}};
    OPS(k_ops[axis]); SETT(1); m_sincos(c);
    const u32 si = c->fr[0], co = c->fr[1], z = 0;
    u32 *const fr = c->fr;
    if (axis == 2) { fr[0] = co; fr[1] = si; fr[2] = z; fr[3] = z; fr[4] = si ^ 0x80000000u; fr[5] = co; fr[6] = z; fr[7] = z; }
    if (axis == 1) { fr[0] = co; fr[1] = z; fr[2] = si ^ 0x80000000u; fr[3] = z; fr[4] = si; fr[5] = z; fr[6] = co; fr[7] = z; }
    if (axis == 0) { fr[0] = z; fr[1] = co; fr[2] = si; fr[3] = z; fr[4] = z; fr[5] = si ^ 0x80000000u; fr[6] = co; fr[7] = z; }
    m_ftrv(c, 0); m_ftrv(c, 4);
    for (u32 i = 0; i < 4; i++) { c->xf[k_to[axis][0] + i] = fr[i]; c->xf[k_to[axis][1] + i] = fr[4 + i]; }
}
static void m_scale(Sh4 *c) {                           /* 0x8C63A52C, r4 = 0 */
    u32 *const r = c->r;
    OPS(38); SETT(1); FL(4, r[5]); FL(5, r[5] + 4); FL(6, r[5] + 8); r[5] += 12;
    for (u32 i = 0; i < 4; i++) { c->fr[i] = c->xf[i]; c->fr[8 + i] = c->xf[4 + i]; }
    for (u32 i = 0; i < 4; i++) { FM(i, 4); FM(8 + i, 5); }
    for (u32 i = 0; i < 4; i++) { c->xf[i] = c->fr[i]; c->xf[4 + i] = c->fr[8 + i]; c->fr[i] = c->xf[8 + i]; }
    for (u32 i = 0; i < 4; i++) { FM(i, 6); c->xf[8 + i] = c->fr[i]; }
}
static void m_point(Sh4 *c) {                           /* 0x8C638E0C, r4 = 0 */
    u32 *const r = c->r;
    OPS(12); SETT(1); FL(0, r[5]); FL(1, r[5] + 4); FL(2, r[5] + 8); r[5] += 12; FS(3, 1.0f);
    m_ftrv(c, 0);
    r[6] += 12; r[6] -= 4; FT(2, r[6]); r[6] -= 4; FT(1, r[6]); r[6] -= 4; FT(0, r[6]);
}
/* the place, the turns and the size of the model at o, as the routine and the walk call them; b: the return addresses' block */
static void m_place(Sh4 *c, u32 o, u32 b) {
    static const u8 k_word[3] = {28, 24, 20};
    static const u32 k_fn[3] = {0x8C63A10Cu, 0x8C639E9Cu, 0x8C639E08u};
    u32 *const r = c->r;
    r[4] = 0; r[5] = o + 8; c->pr = b; m_move(c);
    for (u32 i = 0; i < 3; i++) {
        OPS(4); r[3] = ld32(o + k_word[i]); SETT(r[3] == 0); st32(c, r[15], r[3]);
        if (!GETT) { OPS(4); r[3] = k_fn[i]; r[5] = ld32(r[15]); r[4] = 0; c->pr = b + 16 * (i + 1); m_turn(c, 2 - (int)i); }
    }
    OPS(5); r[3] = 0x8C63A52Cu; r[5] = o + 32; r[4] = 0; c->pr = b + 58; m_scale(c);
}
static void m_points(Sh4 *c) {                          /* 0x8C028666 */
    u32 *const r = c->r;
    OPS(12); push(c, r[14]); r[14] = r[4]; push(c, r[13]); push(c, r[12]); push(c, r[11]); push(c, r[10]); push(c, c->pr);
    r[0] = ld32(r[14]); r[13] = 0x8C638E0Cu; SETT(r[0] == 0); r[10] = 0;
    int heads = 0;
    if (!GETT) {
        OPS(3); r[1] = 0x4000; SETT(r[0] == r[1]);
        if (!GETT) {
            OPS(3); r[1] = 0x8000; SETT(r[0] == r[1]); heads = 1;
            if (!GETT) { OPS(3); r[1] = 0xC000; SETT(r[0] == r[1]); }
        }
    }
    if (heads) {
        OPS(10); r[3] = 0x7FFF; r[2] = ld16s(ld32(r[14] + 8)) & r[3]; st32(c, r[14] + 4, r[2]);
        r[1] = ld32(r[14] + 8); r[2] = ld16s(r[1]); r[1] = 0x8000; SETT((r[1] & r[2]) == 0);
        if (!GETT) { OPS(1); r[10] = 1; }
        OPS(4); r[3] = ld32(r[14] + 4); r[4] = 0x400; SETT((s32)r[3] > (s32)r[4]);
        if (GETT) g_lost = 1;                          /* (the game's message: a native leaves it alone) */
        OPS(8); r[3] = ld32(r[14] + 8); r[11] = r[14]; r[3] += 2; st32(c, r[14] + 8, r[3]);
    } else OPS(5);
    r[12] = ld32(r[14] + 4); r[11] = r[14] + 16; SETT((s32)r[12] > 0);
    if (GETT) {
        do {
            OPS(12); r[3] = ld32(r[14] + 8); r[6] = r[11]; r[5] = ld32(ld32(r[14] + 12));
            r[2] = ld16s(r[3]); r[3] = r[2]; r[2] = (r[2] * 2 + r[3]) * 4; r[5] += r[2]; r[4] = 0;
            c->pr = heads ? 0x8C02874Eu : 0x8C0286E2u; m_point(c);
            OPS(7); r[2] = ld32(r[14] + 8); r[12]--; SETT((s32)r[12] > 0); r[2] += 2; st32(c, r[14] + 8, r[2]); r[11] += 12;
        } while (GETT);
        if (!heads) OPS(2);
    }
    OPS(8); c->pr = pop(c); r[0] = r[10]; r[10] = pop(c); r[11] = pop(c); r[12] = pop(c); r[13] = pop(c); r[14] = pop(c);
}
static void m_record(Sh4 *c) {                          /* 0x8C02CFC0 */
    u32 *const r = c->r;
    OPS(8); c->fpul = ftrc_val(F(4)); r[4] = 0x8C02D560u; r[2] = (u32)-4; r[0] = (u32)((s32)c->fpul >> 4) + 64u; SETT((s32)r[0] >= 0);
    if (!GETT) { OPS(1); r[0] = 0; }
    OPS(3); r[2] = 127; SETT((s32)r[0] > (s32)r[2]);
    if (GETT) { OPS(1); r[0] = r[2]; }
    OPS(8); r[0] *= 8; r[4] += r[0]; r[1] = 0x8C02D540u; r[0] = ld32(r[1]); r[3] = ld32(r[0]); SETT(r[3] == 0);
    if (GETT) { OPS(2); r[0] = 0; return; }
    OPS(5); st32(c, r[1], r[3]); r[2] = ld32(r[4]); st32(c, r[0], r[2]); SETT(r[2] == 0);
    if (GETT) { OPS(1); st32(c, r[4] + 4, r[0]); } else { OPS(2); st32(c, r[2] + 4, r[0]); }
    OPS(4); st32(c, r[4], r[0]); r[3] = 0; st32(c, r[0] + 4, r[3]);
}
static void m_square(Sh4 *c) {                          /* 0x8C02CF68 */
    OPS(4); FS(7, 0.0f); FS(7, ((F(4) * F(4) + F(5) * F(5)) + F(6) * F(6)) + F(7) * F(7)); MV(0, 7);
}
static int m_triangle(Sh4 *c) {                         /* 0x8C028852 to 0x8C028A40; 0: no record */
    u32 *const r = c->r;
    const u32 s = r[15];
    OPS(59);
    FL(3, r[13]); r[4] = r[13] + 12; r[5] = r[13] + 24; FT(3, s + 20); FL(3, r[4]); FT(3, s + 16); FL(3, r[5]); FT(3, s + 12);
    FL(3, r[13] + 4); FT(3, s + 4); FL(3, r[4] + 4); FT(3, s); FL(12, r[5] + 4); FL(13, r[4] + 8); FL(15, r[5] + 8); FL(14, r[13] + 8);
    c->fr[4] = 0x3EAAA64Cu; FL(3, s + 16); FL(2, s + 20); FA(2, 3); FL(1, s + 12); r[3] = 0x8C73ED2Cu; r[2] = 0x8C02CFC0u;
    FA(2, 1); FM(2, 4); FT(2, s + 24); FL(0, s + 4); FL(3, s); MV(2, 14); FA(2, 13); FA(0, 3); FA(2, 15); FA(0, 12); FM(2, 4); FM(0, 4);
    MV(4, 2); FT(0, s + 28); r[0] = 8; FT(2, s + 8); FL(3, r[3]); FB(4, 3); c->pr = 0x8C0288C8u;
    m_record(c);
    OPS(3); SETT(r[0] == 0); r[14] = r[0];
    if (GETT) { OPS(4); r[0] = 0; return 0; }
    const u32 e = r[14];
    OPS(4); r[0] = ld32(s + 44) + r[12]; SETT((r[0] & 1u) == 0);
    FL(3, s + 20); FT(3, e + 24); FL(3, s + 4); FT(3, e + 28); FT(14, e + 32);
    if (GETT) {
        OPS(28); FL(3, s + 16); FT(3, e + 36); FL(3, s); FT(3, e + 40); FT(13, e + 44); FL(3, s + 12); FT(3, e + 48); FT(12, e + 52); FT(15, e + 56);
    } else {
        OPS(27); FL(3, s + 12); FT(3, e + 36); FT(12, e + 40); FT(15, e + 44); FL(3, s + 16); FT(3, e + 48); FL(3, s); FT(3, e + 52); FT(13, e + 56);
    }
    OPS(14); MV(3, 13); FB(3, 14); MV(2, 15); FB(2, 13); c->fr[3] &= 0x7FFFFFFFu; MV(4, 3); MV(3, 14); FB(3, 15); c->fr[2] &= 0x7FFFFFFFu; MV(5, 2);
    SETT(F(5) > F(4)); c->fr[3] &= 0x7FFFFFFFu; MV(6, 3);
    if (GETT) { OPS(1); MV(4, 5); }
    OPS(3); SETT(F(6) > F(4)); FL(3, r[8]);
    if (GETT) { OPS(1); MV(4, 6); }
    OPS(2); SETT(F(4) > F(3));
    if (GETT) { OPS(1); FT(4, r[8]); }
    OPS(63); FL(3, s + 24); FL(2, s + 20); FB(2, 3); FT(2, s + 20); FL(1, s + 28); FL(0, s + 4); FB(0, 1); FT(0, s + 4);
    FL(3, s + 8); FL(2, s + 24); FL(1, s + 16); FB(14, 3); FB(1, 2); FT(1, s + 16); FL(3, s + 28); FL(0, s); FB(0, 3); FT(0, s);
    FL(2, s + 8); FB(13, 2); MV(6, 14); FL(3, s + 24); FL(1, s + 12); FB(1, 3); FT(1, s + 12); FL(2, s + 28); FL(3, s + 8);
    FB(12, 2); FB(15, 3); FL(3, s + 24); FT(3, e + 8); FL(3, s + 28); FT(3, e + 12); FL(3, s + 8); FT(3, e + 16);
    FL(5, s + 4); r[0] = 20; FL(4, s + 20); c->pr = 0x8C0289F2u; m_square(c);
    OPS(6); FL(5, s); MV(14, 0); MV(6, 13); FL(4, s + 16); c->pr = 0x8C0289FEu; m_square(c);
    OPS(4); MV(4, 0); SETT(F(4) > F(14)); MV(6, 15);
    if (GETT) { OPS(1); MV(14, 4); }
    OPS(4); MV(5, 12); FL(4, s + 12); c->pr = 0x8C028A10u; m_square(c);
    OPS(4); MV(4, 0); SETT(F(4) > F(14)); r[0] = 20;
    if (GETT) { OPS(1); MV(14, 4); }
    OPS(6); FT(14, e + 20); r[4] = ld32(ld32(ld32(s + 36) + 4) + 16); SETT(r[4] == 0);
    if (!GETT) { OPS(12); r[3] = 0xFFFF3FFFu; r[2] = ld16s(r[10]) & 0xFFFFu & r[3]; r[1] = r[2]; r[2] *= 20; r[4] += r[2]; r[2] = ld32(r[4] + 16); st32(c, e + 60, r[2]); }
    else { OPS(2); st32(c, e + 60, r[9]); }
    return 1;
}
static void m_sets(Sh4 *c) {                            /* 0x8C0287A0 */
    u32 *const r = c->r;
    OPS(12); for (u32 i = 14; i >= 8; i--) push(c, r[i]);
    for (u32 i = 15; i >= 12; i--) push(c, c->fr[i]);
    push(c, c->pr);
    OPS(15); r[0] = 0xFFFFCFC0u; r[15] += r[0]; const u32 s = r[15];
    r[3] = r[4]; st32(c, s + 36, r[4]); r[2] = ld32(r[3] + 4); r[8] = 0x8C73ED30u; r[4] = r[2]; r[11] = 0x8C02CF68u; st32(c, s + 60, r[2]);
    r[0] = ld16s(r[4] + 20) & 0xFFFFu; st32(c, s + 40, r[0]); r[10] = ld32(r[4] + 12); r[9] = 0;
    int ok = 1;
    for (;;) {
        OPS(3); r[3] = ld32(s + 40); SETT((s32)r[3] > 0);
        if (!GETT) break;
        OPS(2 + 7); r[0] = ld16s(r[10]) & 0xFFFFu; r[3] = 0xC000; r[0] &= r[3]; SETT(r[0] == 0); st32(c, s + 48, r[0]);
        int kind = 0;
        if (!GETT) {
            kind = 1; OPS(3); r[1] = 0x4000; SETT(r[0] == r[1]);
            if (!GETT) { kind = 2; OPS(3); r[1] = 0x8000; SETT(r[0] == r[1]); if (!GETT) { OPS(3); r[1] = 0xC000; SETT(r[0] == r[1]); } }
        }
        if (kind < 2) { OPS(kind ? 2 : 3); r[2] = kind ? 4 : 3; st32(c, s + 52, r[2]); }
        OPS(8); r[0] = ld16s(r[10] + 2) & 0xFFFFu; st32(c, s + 32, r[0]); r[3] = ld32(r[10] + 4); st32(c, s + 56, r[3]); r[2] = ld32(s + 32); SETT((s32)r[2] > 0);
        if (!GETT) OPS(2);
        else for (;;) {
            OPS(3); r[4] = s + 48; c->pr = 0x8C02883Eu; m_points(c);
            OPS(8); st32(c, s + 44, r[0]); r[12] = r[9]; r[3] = ld32(s + 52) - 2; SETT((s32)r[3] > 0); r[13] = s + 64;
            if (!GETT) OPS(2);
            else for (;;) {
                if (!m_triangle(c)) { ok = 0; goto out; }
                OPS(6); r[2] = ld32(s + 52) - 2; r[12]++; SETT((s32)r[12] >= (s32)r[2]); r[13] += 12;
                if (GETT) break;
                OPS(2);
            }
            OPS(5); r[2] = ld32(s + 32) - 1; SETT((s32)r[2] > 0); st32(c, s + 32, r[2]);
            if (!GETT) break;
            OPS(2);
        }
        OPS(4); r[2] = ld32(s + 40) - 1; r[10] += 24; st32(c, s + 40, r[2]);
    }
    OPS(1); r[0] = 1;
out:
    (void)ok;
    OPS(15); r[1] = 0x3040; r[15] += r[1]; c->pr = pop(c);
    for (u32 i = 12; i < 16; i++) c->fr[i] = pop(c);
    for (u32 i = 8; i < 15; i++) r[i] = pop(c);
}
static u32 g_walks, g_deepest;
static void m_walk(Sh4 *c, u32 deep) {                  /* 0x8C028B00 */
    u32 *const r = c->r;
    if (deep > 40 || ++g_walks > 2000) { g_lost = 1; return; }
    if (deep > g_deepest) g_deepest = deep;
    OPS(12); for (u32 i = 14; i >= 11; i--) push(c, r[i]);
    push(c, c->pr); r[15] -= 4; r[3] = 0x8C639BB0u; r[11] = r[6]; r[14] = r[4]; r[12] = r[5]; r[4] = 0; c->pr = 0x8C028B18u; m_push(c);
    OPS(5); r[2] = 0x8C63A744u; m_place(c, r[14], 0x8C028B22u);
    OPS(3); r[13] = ld32(r[14] + 44); SETT(r[13] == 0);
    while (!GETT) {
        OPS(4); r[5] = r[12]; r[6] = r[11]; r[4] = r[13]; c->pr = 0x8C028B6Au; m_walk(c, deep + 1);
        OPS(3); r[13] = r[0]; SETT(r[13] == 0);
        if (g_lost) return;
    }
    OPS(4); r[5] = r[12]; r[6] = r[11]; r[4] = r[14]; c->pr = 0x8C028B78u; m_sets(c);
    OPS(2); SETT(r[0] == 0);
    OPS(3); r[4] = 1;
    if (GETT) { r[3] = 0x8C639AD8u; c->pr = 0x8C028B82u; m_pop(c); OPS(2); r[0] = 0; }
    else { r[2] = 0x8C639AD8u; c->pr = 0x8C028B8Cu; m_pop(c); OPS(1); r[0] = ld32(r[14] + 48); }
    OPS(7); r[15] += 4; c->pr = pop(c); for (u32 i = 11; i < 15; i++) r[i] = pop(c);
}
static void m_string(Sh4 *c) {                          /* 0x8C02D00E */
    u32 *const r = c->r;
    OPS(3); r[1] = 0x8C02D560u; r[7] = 128; r[5] = 0;
    for (;;) {
        OPS(3); r[0] = ld32(r[1]); SETT(r[0] == 0);
        if (!GETT) break;
        OPS(3); r[1] += 8; SETT(--r[7] == 0);
        if (GETT) { OPS(2); goto out; }
    }
    OPS(6); st32(c, r[4] + 16, r[0]); r[5] = ld32(r[1] + 4); r[1] += 8; r[7]--; SETT((s32)r[7] > 0);
    while (r[7]) {
        OPS(3); r[0] = ld32(r[1]); SETT(r[0] == 0);
        if (!GETT) { OPS(3); st32(c, r[5], r[0]); st32(c, r[0] + 4, r[5]); r[5] = ld32(r[1] + 4); }
        OPS(3); r[1] += 8; SETT(--r[7] == 0);
    }
out:
    OPS(3); st32(c, r[4] + 20, r[5]);
}
static void m_pieces(Sh4 *c, u32 *pc, u32 to) {         /* 0x8C02907A */
    u32 *const r = c->r;
    g_walks = g_deepest = 0;
    OPS(4); r[3] = 0x8C639BB0u; r[4] = 0x8C67C580u; c->pr = 0x8C029082u; m_push(c);
    OPS(10); r[3] = 0x8C67C580u; r[9] = r[15] + 24; r[10] = 0x318; st32(c, r[15] + 4, r[13]); st32(c, r[15] + 8, r[3]); r[2] = ld32(r[15] + 4);
    SETT((s32)r[2] > 0); r[10] += r[15];
    if (GETT) {
        OPS(2); r[8] = 0x8C73ED30u; c->fr[15] = 0;
        do {
            if (g_count >= to) { *pc = 0x8C02909Au; return; }
            OPS(3); r[2] = 0x8C02CEF4u; c->pr = 0x8C0290A0u;
            OPS(5); r[1] = 0x8C02D544u; r[0] = ld32(r[1]); r[3] = ld32(r[0]); SETT(r[3] == 0);
            if (GETT) { g_lost = 1; return; }           /* (no node: the game goes on with none; never answered) */
            OPS(6); st32(c, r[1], r[3]); r[4] = 0x8C02D548u; r[2] = ld32(r[4]); st32(c, r[0], r[2]); SETT(r[2] == 0);
            if (!GETT) { OPS(1); st32(c, r[2] + 4, r[0]); }
            OPS(4); st32(c, r[4], r[0]); r[4] = 0u - r[4]; st32(c, r[0] + 4, r[4]);
            OPS(3); r[3] = 0x8C02CFA4u; r[13] = r[0]; c->pr = 0x8C0290A6u;
            OPS(645); r[0] = 0; r[1] = 0x8C02D560u; for (r[7] = 128; r[7]; r[7]--) { st32(c, r[1], 0); st32(c, r[1] + 4, 0); r[1] += 8; }
            OPS(3); r[3] = 0x8C639BB0u; r[4] = ld32(r[15] + 8); c->pr = 0x8C0290ACu; m_push(c);
            OPS(6); r[11] = ld32(r[10]); r[2] = 0x8C63A744u; m_place(c, r[11], 0x8C0290B8u);
            OPS(22); r[2] = ld32(r[11] + 4); FL(3, r[2] + 24); FT(3, r[15] + 12); r[3] = ld32(r[11] + 4); FL(3, r[3] + 28); FT(3, r[15] + 16);
            r[3] = ld32(r[11] + 4); FL(3, r[3] + 32); r[0] = 20; r[3] = 0x8C638E0Cu; FT(3, r[15] + 20); r[5] = r[6] = r[15] + 12; r[4] = 0;
            c->pr = 0x8C02911Eu; m_point(c);
            OPS(19); r[3] = 0x8C73ED2Cu; FL(3, r[15] + 20); r[2] = 0x8C639AD8u; FT(3, r[3]); FL(3, r[15] + 12); FT(3, r[13] + 48);
            FL(3, r[15] + 16); FT(3, r[13] + 52); FL(3, r[15] + 20); r[0] = 56; FT(3, r[13] + 56); r[4] = 1; c->pr = 0x8C029144u; m_pop(c);
            OPS(18); r[3] = 0x8C73ED34u; r[6] = r[13]; FT(15, r[8]); FT(15, r[3]); r[2] = ld32(r[10]); st32(c, r[13] + 8, r[2]); r[2] = 0;
            r[1] = ld32(r[9]); st32(c, r[13] + 12, r[1]); r[1] = r[2]; st32(c, r[13] + 16, r[2]); st32(c, r[13] + 24, r[14]); st32(c, r[13] + 28, r[2]);
            r[2] = 0x8C028B00u; st32(c, r[13] + 36, r[14]); r[5] = ld32(r[9]); r[9] += 4; r[4] = ld32(r[10]); r[10] += 4; c->pr = 0x8C029168u; m_walk(c, 1);
            if (g_lost) return;
            OPS(3); r[3] = 0x8C02D00Eu; r[4] = r[13]; c->pr = 0x8C02916Eu; m_string(c);
            OPS(12); FL(3, r[8]); r[3] = 0x8C73ED34u; FT(3, r[13] + 40); r[0] = 44; FL(3, r[3]); FT(3, r[13] + 44); r[2] = ld32(r[15] + 4) - 1;
            SETT((s32)r[2] > 0); st32(c, r[15] + 4, r[2]);
            if (GETT) { c->idle_target = 0x8C02909Au; c->idle_stores = c->mem_stores; c->idle_valid = 0; c->idle_passes = 0; }
        } while (GETT);
    }
    OPS(3); r[3] = 0x8C639AD8u; r[4] = 1; c->pr = 0x8C02918Cu; m_pop(c);
    *pc = 0x8C02918Cu;
}

/* ---- the comparison ---- */
static u32 g_bad, g_said, g_case;
static void bad(const char *fmt, ...) {
    g_bad++;
    if (g_plant || ++g_said > 8) return;
    printf("case %u: ", (unsigned)g_case);
    va_list ap; va_start(ap, fmt); vprintf(fmt, ap); va_end(ap);
    printf("\n");
}
static int cpu_same(const Sh4 *a, const Sh4 *b, char *where) {
    Sh4 t = *b;
    t.pc = a->pc; t.cur_pc = a->cur_pc; t.slice_left = a->slice_left; t.cycles = a->cycles;
    if (a->idle_stores != a->mem_stores && t.idle_stores != t.mem_stores) {     /* the next question resets it on both sides */
        t.idle_target = a->idle_target; t.idle_stores = a->idle_stores; t.idle_valid = a->idle_valid; t.idle_passes = a->idle_passes;
        memcpy(t.idle_snap, a->idle_snap, sizeof t.idle_snap);
    }
    if (!a->idle_valid && !t.idle_valid) memcpy(t.idle_snap, a->idle_snap, sizeof t.idle_snap);
    if (!memcmp(a, &t, sizeof t)) return 1;
    for (u32 o = 0; o < sizeof t; o += 4)
        if (memcmp((const u8 *)a + o, (const u8 *)&t + o, 4)) {
            u32 x, y; memcpy(&x, (const u8 *)a + o, 4); memcpy(&y, (const u8 *)&t + o, 4);
            sprintf(where, "cpu+%X is %08X, not %08X", (unsigned)o, (unsigned)x, (unsigned)y);
            break;
        }
    return 0;
}

/* ---- the cells: every kind of case must be met ---- */
enum { C_ONE, C_MANY, C_PART, C_NONE, C_BELOW, C_DEEP3, C_TOODEEP, C_BESIDE, C_TURN0, C_TURN3, C_K0, C_K1, C_K2, C_K3, C_NOSTRIPS, C_NOSETS, C_NOMAT, C_MAT,
    C_S0, C_S2, C_S3, C_LONG, C_1024, C_1025, C_ROUND, C_OUT, C_OUTFIRST, C_OUTEVEN, C_OUTODD, C_EXACT, C_SHORT1, C_NODES, C_NODEX, C_LOWEST, C_TOPMOST, C_SAMELIST,
    C_FLATP, C_ODDP, C_ODDM, C_BACK, C_BORDER, C_OVERB, C_LOW, C_WREC, C_WNODE, C_WLIST, C_WSTACK, C_WMS, C_POINTER, C_SLICE, C_FPSCR, C_DEPTH, C_COUNT, C_HIGH, C_ENDFITS, C_ENDOVER,
    C_DEEP8, C_DEEPBAD, C_BADMS, C_SLICEIN, C_WHOLE, NCELL };
static const char *const k_cell[NCELL] = {"one piece", "several", "left at the loop's head", "declined", "models below", "three deep", "too deep", "beside each other",
    "no turn", "all three turns", "threes", "fours", "strips", "strips of the other kind", "a set without strips", "no sets", "no materials", "materials",
    "a strip of none", "of 1 or 2", "of 3", "of many", "of 1,024", "of 1,025", "the other way round", "the records run out", "at the first", "at an even one",
    "at an odd one", "exactly enough records", "one short", "too few nodes", "exactly enough nodes", "the lowest list", "the highest", "in one list",
    "points in one place", "a number that is none", "in the matrix", "named backwards", "near a border", "a point over it", "at 0x0C", "a watched record",
    "a watched node", "watched lists", "a watched stack", "a watched matrix stack", "a pointer that is none", "a slice too short", "another FPU mode",
    "the matrix stack full", "a count that is none", "the stack among the models", "at a part's end", "over it", "five to eight deep", "wrong far below",
    "a pointer into the matrices", "a slice that ends inside", "whole turns"};
static u64 g_cell[NCELL];

/* ---- building a case ---- */
static u32 g_sp;                        /* the matrix stack's slot in use */
static u32 g_bump, g_tris, g_deep_at;   /* (g_tris: the triangles of the pieces built so far) */
static u32 g_name;                      /* 0x8C000000 or, now and then, 0x0C000000 */
static u32 name(u32 off) { if (g_name && one_in(4)) { g_cell[C_LOW]++; return 0x0C000000u | off; } return 0x8C000000u | off; }
static u32 room(u32 n) { const u32 a = g_bump; g_bump += (n + 3) & ~3u; if (g_bump > W1) { printf("pieces: FAIL (the working area is too small)\n"); exit(1); } return a; }
static f32 g_size;                      /* how far the points lie apart */
static int g_oddp;                      /* odd numbers among the points */
typedef struct Spoil { u32 kind; } Spoil;
enum { SP_NO, SP_1025, SP_DEEP, SP_PTR, SP_BORDER, SP_MSG };

/* one structure of a piece at the end of the lowest part: it fits just so, or goes over it. g_over counts down to the one; g_hit: over. */
static u32 g_over, g_hit;
static u32 at_end(u32 n, u32 step) {
    const u32 d = step * below(4);
    g_hit = d != 0; g_cell[d ? C_ENDOVER : C_ENDFITS]++;
    return PC_OFF(PC_POOL) - n + d;
}
static u32 g_reach;                     /* a chain of children goes this deep in the piece (0: as chance has it, four at most) */
static u32 bad_name(void) {             /* an address that a native has to leave alone; also one of the matrices that it writes */
    const u32 k = below(3);
    if (k == 2) { g_cell[C_BADMS]++; return 0x8C000000u | (g_sp + 4 * below(16 * (PC_LEVELS + 3))); }
    return k ? 0x8C73ED00u : 0x9D000001u;
}
static u32 place(u32 n, u32 all) { return g_over && !--g_over ? at_end(n, 4) : room(all); }
static u32 make_model(int spoil) {
    const u32 np = 3 + below(one_in(4) ? 60 : 12), m = place(36, 48), at_ = spoil != SP_BORDER && one_in(24) ? TOP + below(200) * 12 : 0;
    /* the three parts' borders: the points behind a part's beginning, or in front of its end */
    const u32 edge = below(6), under = spoil == SP_BORDER && edge < 3;
    const u32 pts = at_ ? at_ : spoil != SP_BORDER ? room(np * 12) : edge == 0 ? 0x02D960u : edge == 1 ? 0x73ED38u : edge == 2 ? g_sp + 64 * (PC_LEVELS + 3)
                  : (edge == 3 ? 0x6BB1BCu : edge == 4 ? g_sp : RAM_SIZE) - np * 12;
    const int same = one_in(12), end = at_ && one_in(2);
    const u32 base = end ? RAM_SIZE - np * 12 : pts;
    g_cell[C_FLATP] += same; g_cell[C_BORDER] += at_ || spoil == SP_BORDER;
    for (u32 i = 0; i < np; i++)
        for (u32 k = 0; k < 3; k++) {
            putf(base + 12 * i + 4 * k, same && i ? u2f(ld32(base + 4 * k)) : one_in(20) ? 0.0f : rand_m(g_size));
            if (g_oddp && one_in(9)) { put32(base + 12 * i + 4 * k, rand_odd(1 + below(5))); g_cell[C_ODDP]++; }
        }
    const u32 mid = !at_ && spoil != SP_BORDER && one_in(4) ? below(np) : 0;            /* the model's pointer in the middle of them */
    g_cell[C_BACK] += mid != 0;
    put32(m, name(base + 12 * mid)); put32(m + 4, rnd()); put32(m + 8, np);
    const u32 nset = spoil ? 1 + below(3) : one_in(10) ? 0 : 1 + below(4), nmat = one_in(4) ? 0 : 1 + below(6);
    g_cell[C_NOSETS] += !nset; g_cell[nmat ? C_MAT : C_NOMAT]++;
    const u32 sets = nset ? place(24 * nset, 24 * nset + 4) : room(4), over = g_over, mats = !nmat ? 0 : nset ? place(20 * nmat, 20 * nmat) : room(20 * nmat);
    const int last = over && !g_over;                       /* the last of the materials lies at the end: it must be one that is read */
    put32(m + 12, spoil == SP_PTR ? (one_in(3) ? bad_name() : 0x8D000000u + 4 * below(99)) : name(sets));
    put32(m + 16, nmat ? name(mats) : 0); put16(m + 20, nset); put16(m + 22, nmat);
    for (u32 i = 0; i < 5 * nmat; i++) put32(mats + 4 * i, rnd());
    for (u32 k = 0; k < 3; k++) putf(m + 24 + 4 * k, rand_m(g_size * (one_in(3) ? 40.0f : 1.0f)));
    putf(m + 36, rand_m(100.0f));
    const u32 bad_set = below(nset ? nset : 1);
    for (u32 i = 0; i < nset; i++) {
        const int ill = spoil && spoil != SP_DEEP && spoil != SP_PTR && i == bad_set;
        const u32 kind = ill ? 2 + below(2) : below(4), t = sets + 24 * i, ns = ill ? 1 + below(3) : one_in(12) ? 0 : 1 + below(one_in(6) ? 20 : 4);
        g_cell[C_K0 + kind]++; g_cell[C_NOSTRIPS] += !ns;
        put16(t, kind << 14 | (nmat ? last && !i ? nmat - 1 : below(nmat) : rnd() & 0x3FFFu)); put16(t + 2, ns);
        for (u32 o = 8; o < 24; o += 4) put32(t + o, rnd());
        const u32 ip = g_bump + (one_in(3) ? 2 : 0), sick = below(ns ? ns : 1);
        u32 p = ip;
        put32(t + 4, name(ip));
        for (u32 s = 0; s < ns; s++) {
            u32 n = kind == 0 ? 3 : kind == 1 ? 4 : one_in(9) ? below(3) : one_in(3) ? 3 : 3 + below(one_in(5) ? 38 : 6);
            if (kind >= 2 && one_in(700)) { n = 1024; g_cell[C_1024]++; }
            if (ill && s == sick) { if (spoil == SP_1025) { n = 1025 + below(3); g_cell[C_1025]++; } else if (n < 3) n = 3; }
            if (kind >= 2) {
                const u32 turn = below(2);
                g_cell[C_ROUND] += turn; g_cell[n == 0 ? C_S0 : n < 3 ? C_S2 : n == 3 ? C_S3 : C_LONG]++;
                put16(p, turn << 15 | n); p += 2;
            }
            for (u32 k = 0; k < n; k++, p += 2) put16(p, below(np) - mid);
            if (ill && s == sick && spoil == SP_BORDER) { put16(p - 2, under ? 0u - 1u - below(9) : np + below(9)); g_cell[C_OVERB]++; }
            if (n > 2) g_tris += n - 2;
        }
        if (ns && g_over && !--g_over && p - ip <= 0x900) {
            const u32 q = at_end(p - ip, 2);
            memmove(at(q), at(ip), p - ip);
            put32(t + 4, name(q));
        }
        g_bump = (p + 3) & ~3u;
        if (g_bump > W1 - 4096) { printf("pieces: FAIL (the working area is too small)\n"); exit(1); }
    }
    return m;
}
static u32 make_object(u32 level, int spoil) {
    const u32 o = place(52, 52), reach = g_reach;
    const int down = spoil != SP_NO && spoil != SP_DEEP && level < reach && one_in(2);  /* what is wrong lies further below */
    const u32 ptr = spoil == SP_PTR && !down ? 1 + below(4) : 0;                        /* the model, its sets, the child, the one beside it */
    if (level > g_deep_at) g_deep_at = level;
    if (spoil != SP_NO && spoil != SP_DEEP && !down && level > 4) g_cell[C_DEEPBAD]++;
    const u32 turns = one_in(3) ? 0 : one_in(3) ? 7 : below(8);
    g_cell[C_TURN0] += !turns; g_cell[C_TURN3] += turns == 7;
    put32(o, rnd());
    put32(o + 4, ptr == 1 ? bad_name() : name(make_model(down || ptr > 2 || spoil == SP_DEEP ? SP_NO : spoil)));
    for (u32 k = 0; k < 3; k++) {
        putf(o + 8 + 4 * k, rand_m(one_in(4) ? 2000.0f : 60.0f));
        const int whole = (turns >> k & 1) && one_in(10);   /* whole turns: not 0, but the angle is */
        put32(o + 20 + 4 * k, whole ? (1 + below(0xFFFF)) << 16 : turns >> k & 1 ? (one_in(5) ? rnd() : 1 + below(0xFFFF)) : 0);
        g_cell[C_WHOLE] += whole;
        putf(o + 32 + 4 * k, one_in(2) ? 1.0f : rand_m(3.0f));
        if (g_oddp && one_in(12)) put32(o + (one_in(2) ? 8 : 32) + 4 * k, rand_odd(1 + below(5)));
    }
    u32 kid = 0;
    if (spoil == SP_DEEP) {
        if (level < 9 + below(2)) kid = make_object(level + 1, SP_DEEP); else g_cell[C_TOODEEP]++;
    } else if (down || (level < reach && g_bump < W0 + 0x14000u) || (level < 4 && one_in(3))) { kid = make_object(level + 1, down ? spoil : SP_NO); g_cell[C_BELOW]++; }
    put32(o + 44, ptr == 3 || (ptr == 4 && level == 1) ? bad_name() : kid ? name(kid) : 0);
    u32 next = 0;
    if (level > 1 && one_in(3) && g_bump < W0 + 0x16000u) {
        if (!one_in(3)) g_reach = 0;                        /* (the one beside it has a chain of its own now and then) */
        next = make_object(level, SP_NO); g_cell[C_BESIDE]++;
        g_reach = reach;
    }
    if (level == 1 && one_in(6)) next = 0xFFFFFF00u;        /* (beside the piece itself: not looked at) */
    put32(o + 48, ptr == 4 && level > 1 ? bad_name() : level == 1 ? next : next ? name(next) : 0);
    return o;
}

/* the free ones of a pool in a random order, n of them; the first; behind the last a 0 */
static u32 free_list(u32 pool, u32 all, u32 n, u32 *order) {
    const u32 step = one_in(3) ? 1 : 1 + 2 * below(all / 2 - 1);                        /* (all is a multiple of 64: odd steps meet each once ...) */
    u32 k = below(all);
    if (all % 3 == 0 && step % 3 == 0) k = 0;
    for (u32 i = 0; i < n; i++) { order[i] = pool + 64 * k; k = (k + (all % 3 == 0 && step % 3 == 0 ? 1 : step)) % all; }
    for (u32 i = 0; i < n; i++) put32(order[i], i + 1 < n ? order[i + 1] : 0);
    return n ? order[0] : 0;
}

static void one_case(void) {
    static u32 order[8192], nodes[192];
    char where[96];
    Sh4 c;
    const int all = (++g_case & 127u) == 0;
    g_w = k_part[below(3)]; k_reg[NWORK].lo = W0; k_reg[NWORK].hi = W1;
    g_sp = MS0 + 32 + 4 * below(8);
    g_bump = W0; g_tris = 0; g_deep_at = 0; g_name = one_in(6);
    g_size = one_in(4) ? 1500.0f : one_in(3) ? 1.0f : 100.0f;
    g_oddp = one_in(7);
    memset(&c, 0, sizeof c);
    for (u32 i = 0; i < 16; i++) { c.r[i] = rnd(); c.fr[i] = rnd(); c.xf[i] = f2u(rand_m(2.0f)); }
    for (u32 i = 0; i < 8; i++) c.r_bank[i] = rnd();
    c.gbr = rnd(); c.vbr = rnd(); c.ssr = rnd(); c.spc = rnd(); c.sgr = rnd(); c.dbr = rnd(); c.mach = rnd(); c.macl = rnd();
    c.sr = 0x40000000u | (rnd() & 0x3F3u);
    c.fpscr = 0x00040001u | (rnd() & 0x0003FFFCu & ~0x3u);
    c.fpul = rnd(); c.pr = 0x8C010000u | (rnd() & 0xFFFFEu); c.mem_stores = rnd(); c.code_gen = 5; c.idle_exits = 3; c.idle_target = 0xFFFFFFFFu;

    /* the pieces; from the one numbered `stop` on they are the game's */
    const u32 n = one_in(3) ? 1 : 1 + below(5), S = 0x00E800u + 4 * below(0x200);
    u32 stop = n, before[7];
    int odd = one_in(4) ? 1 + (int)below(12) : 0, spoil = odd == 1 ? SP_1025 : odd == 2 ? SP_DEEP : odd == 3 ? SP_PTR : odd == 4 ? SP_BORDER : SP_NO;
    if (spoil) stop = below(n);
    const u32 chain = spoil && spoil != SP_DEEP && one_in(2) ? stop : one_in(6) ? below(n) : n;     /* the piece with a long chain */
    u32 deepest = 0, chain_at = 0;
    for (u32 i = 0; i < n; i++) {
        before[i] = g_tris;
        g_reach = i == chain ? 5 + below(PC_LEVELS - 4) : 0;
        g_deep_at = 0;
        g_over = odd == 12 && i == n - 1 ? 1 + below(one_in(2) ? 6 : 40) : 0; g_hit = 0;
        if (g_over > 6 && one_in(2)) g_reach = PC_LEVELS;
        const u32 o = make_object(1, i == stop ? spoil : SP_NO);
        if (g_hit) stop = i;
        if (g_deep_at > deepest) deepest = g_deep_at;
        if (i == chain) chain_at = g_deep_at;
        put32(S + 24 + 4 * i, rnd()); put32(S + 0x318 + 4 * i, name(o));
    }
    before[n] = g_tris;
    g_cell[C_DEEP3] += deepest >= 3 && spoil != SP_DEEP;
    c.r[13] = n; c.r[15] = 0x8C000000u | S;

    /* the pools: any contents, then the free lists */
    for (u32 o = PC_POOL; o < PC_POOL + 256u * 64u; o += 4) put32(o, rnd());
    const u32 total = g_tris, k = below(8);
    u32 recs = k == 0 ? 1 + below(total + 1) : k == 1 ? total : k == 2 ? total + 1 : total + 2 + below(300);    /* (the last free one is never given) */
    if (recs > 8192) recs = 8192;
    if (recs < 1) recs = 1;
    u32 free_nodes = one_in(8) ? 1 + below(n + 1) : n + 1 + below(20);
    if (odd == 5) free_nodes = 1 + below(n);
    put32(PC_RECS, free_list(PC_POOL_RECS, 8192, recs, order));
    put32(PC_NODES, free_list(PC_POOL, 192, free_nodes, nodes));
    if (free_nodes <= n) { g_cell[C_NODES]++; if (free_nodes - 1 < stop) stop = free_nodes - 1; } else if (free_nodes == n + 1) g_cell[C_NODEX]++;
    for (u32 i = recs; i < recs + 8 && i < 8192 && recs < total; i++) order[i] = 0;
    const u32 made = one_in(3) ? 0 : 0x8C000000u | ((PC_POOL & 0xFFFFFFu) + 64 * below(192));
    put32(PC_MADE, made);
    for (u32 i = 0; i < 256; i++) put32(PC_LISTS + 4 * i, rnd());
    put32(0x8C73ED2Cu, rnd()); put32(0x8C73ED30u, rnd()); put32(0x8C73ED34u, rnd());

    /* the matrices */
    const u32 most = 16 + below(113), depth = odd == 6 ? most - below(PC_LEVELS + 3) : 1 + below(most - PC_LEVELS - 3);
    const u32 sp = g_sp;
    put32(PC_MAX, most); put32(PC_DEPTH, depth); put32(PC_SP, 0x8C000000u | sp);
    const f32 lift = one_in(3) ? rand_m(3000.0f) : 0.0f;
    for (u32 i = 0; i < 16; i++) putf(PC_MATRIX + 4 * i, i < 12 ? (i % 5 == 0 ? 1.0f : 0.0f) + (one_in(2) ? rand_m(0.7f) : 0.0f) : i < 15 ? rand_m(200.0f) : 1.0f);
    putf(PC_MATRIX + 56, lift);
    if (g_oddp && one_in(4)) { put32(PC_MATRIX + 4 * below(16), rand_odd(1 + below(5))); g_cell[C_ODDM]++; }
    if (odd == 6) { g_cell[C_DEPTH]++; stop = 0; }

    /* the rest that may be odd */
    int must = 1;                                           /* exactly `stop` pieces must be answered */
    u32 wl = ~0u;
    if (odd == 7) { c.fpscr ^= one_in(3) ? 1u : one_in(2) ? FPSCR_SZ : FPSCR_PR; stop = 0; g_cell[C_FPSCR]++; }
    if (odd == 8) { c.r[13] = one_in(2) ? 0 : 193 + below(1000); if (one_in(5)) c.r[13] = 0u - below(9); stop = 0; g_cell[C_COUNT]++; }
    if (odd == 9) {                                         /* a watched line */
        const u32 w = below(5);
        if (w == 0) { wl = PC_LISTS + 32 * below(32); stop = 0; g_cell[C_WLIST]++; }
        if (w == 1) { wl = 0x8C000000u | (S - PC_FRAME - 24 * (1 + below(8)) + 4 * below(30)); stop = 0; must = 0; g_cell[C_WSTACK]++; }
        if (w == 2) { wl = sp + 64 * below(4); stop = 0; g_cell[C_WMS]++; }
        if (w == 3) { const u32 i = below(n); if (free_nodes > n) { wl = nodes[i] + 32 * below(2); g_cell[C_WNODE]++;
            for (u32 j = n; j--;) if (nodes[j] >> 5 <= wl >> 5 && (nodes[j] + 63) >> 5 >= wl >> 5 && j < stop) stop = j;
            if (made && (made + 4) >> 5 == wl >> 5) stop = 0; } }
        if (w == 4 && recs > 1 && total) { wl = order[below(recs < total ? recs : total)] + 4 + 28 * below(3); g_cell[C_WREC]++; }
        if (wl != ~0u) { wl = (wl & (RAM_SIZE - 1u)) >> 5; g_code_line[wl] = 0xFF; }
    }
    if (odd == 11) {                                        /* the frame where models may lie */
        const u32 s = W1 - 0x700 - 4 * below(0x100);
        for (u32 o = 0; o < 0x640; o += 4) put32(s + o, ld32(S + o));
        c.r[15] = 0x8C000000u | s; stop = 0; g_cell[C_HIGH]++;
    }
    g_cell[C_POINTER] += spoil == SP_PTR;
    c.slice_left = 0x3FFFFFFF;
    if (odd == 10) { c.slice_left = (s32)below(1u << (12 + below(8))); must = 0; g_cell[C_SLICE]++; }

    FLUSH_ZERO(1);
    if (c.fpscr & 1u) fesetround(FE_TOWARDZERO);
    img_take(&g_before, all);
    if (odd == 10 && !one_in(3)) {                          /* the slice ends somewhere within what the call costs */
        Sh4 t = c;
        u32 pt = 0x8C02907Au;
        t.slice_left = 0x3FFFFFFF;
        const s32 whole = rt_pieces(&t, t.slice_left, &pt);
        img_put(&g_before, all);
        if (whole > 0) { c.slice_left = (s32)below((u32)whole + (u32)whole / 4u + 3000u); g_cell[C_SLICEIN]++; }
    }
    memset(g_told_of, 0, sizeof g_told_of);
    Sh4 a = c, b = c;
    u32 pa = 0x8C02907Au, pb = pa;
    const s32 cost = rt_pieces(&a, c.slice_left, &pa);
    if (cost <= 0) {
        Sh4 t = c;
        if (memcmp(&a, &t, sizeof t)) bad("declined, but the CPU changed");
        else if (pa != 0x8C02907Au) bad("declined, but the place moved");
        else if (!img_same(&g_before, all, where)) bad("declined, but %s", where);
        else if (must && stop) bad("declined, but %u of %u pieces are plain (odd %d)", (unsigned)stop, (unsigned)n, odd);
        g_cell[C_NONE]++;
        img_put(&g_before, all);
    } else {
        const u32 done = pa == PC_HEAD ? n - a.r[2] : n;
        if (must && done != stop) bad("%u pieces answered, not %u of %u (odd %d)", (unsigned)done, (unsigned)stop, (unsigned)n, odd);
        const int tell = wl != ~0u && g_told_of[wl];
        img_take(&g_after, all);
        img_put(&g_before, all);
        memset(g_told_of, 0, sizeof g_told_of);
        g_count = g_lost = 0;
        m_pieces(&b, &pb, (u32)cost);
        int ok = 0;
        if (g_lost) bad("answered, but it is one that a native has to leave alone");
        else if (g_count != (u32)cost) bad("%d instructions, the model %u (%u of %u pieces, %u triangles, %u records)", (int)cost, (unsigned)g_count, (unsigned)done, (unsigned)n, (unsigned)total, (unsigned)recs);
        else if (cost > c.slice_left) bad("%d instructions in a slice of %d", (int)cost, (int)c.slice_left);
        else if (pa != pb) bad("left at %08X, not %08X", (unsigned)pa, (unsigned)pb);
        else if (!cpu_same(&a, &b, where)) bad("%s (%u of %u pieces)", where, (unsigned)done, (unsigned)n);
        else if (!img_same(&g_after, all, where)) bad("%s (%u of %u pieces, %u triangles, %u records)", where, (unsigned)done, (unsigned)n, (unsigned)total, (unsigned)recs);
        else ok = 1;
#ifndef PIECES_REAL
        if (ok && wl != ~0u && tell != g_told_of[wl]) bad("the write to a watched line was %s", tell ? "told, but there was none" : "not told");
#else
        img_put(&g_before, all);
        Sh4 d = c;
        d.pc = 0x8C02907Au;
        const u32 st0 = g_cpu.mem_stores;
        while (c.slice_left - d.slice_left < cost && !d.stop) sh4_step1_body(&d);
        d.mem_stores += g_cpu.mem_stores - st0;
        g_cpu.mem_stores = st0;
        const s32 nd = c.slice_left - d.slice_left;
        if (d.pc != pa || nd != cost) bad("the interpreter is at %08X after %d, the native at %08X after %d", (unsigned)d.pc, (int)nd, (unsigned)pa, (int)cost);
        else if (!cpu_same(&a, &d, where)) bad("against the interpreter: %s", where);
        else if (!img_same(&g_after, all, where)) bad("against the interpreter: %s", where);
        else if (!ok) bad("the native is as the interpreter, the model is not");
#endif
        (void)ok; (void)tell;
        g_cell[pa == PC_HEAD ? C_PART : n == 1 ? C_ONE : C_MANY]++;
        g_cell[C_DEEP8] += chain < done && chain_at >= 5;
        const u32 tris = before[done];
        if (recs - 1 < tris) { g_cell[C_OUT]++; g_cell[C_OUTFIRST] += recs == 1; }
        g_cell[C_EXACT] += recs - 1 == tris && tris; g_cell[C_SHORT1] += recs == tris && tris > 1;
        if (recs - 1 < tris) g_cell[recs & 1 ? C_OUTEVEN : C_OUTODD]++;
        u32 lists = 0;
        for (u32 i = 0; i < 128; i++) lists += ld32(PC_LISTS + 8 * i) != 0;
        g_cell[C_LOWEST] += ld32(PC_LISTS) != 0; g_cell[C_TOPMOST] += ld32(PC_LISTS + 8 * 127) != 0; g_cell[C_SAMELIST] += lists == 1;
        img_put(&g_before, all);
    }
    fesetround(FE_TONEAREST);
    FLUSH_ZERO(0);
    if (wl != ~0u) g_code_line[wl] = 0;
}

int main(int argc, char **argv) {
    const u32 cases = argc > 1 ? (u32)strtoul(argv[1], NULL, 0) : 4000;
    const u32 seed = argc > 2 ? (u32)strtoul(argv[2], NULL, 0) : 20261224u;
    g_plant = argc > 3 ? atoi(argv[3]) : 0;
    g_x = 0x9E3779B97F4A7C15ull ^ ((u64)seed << 20 | seed);
#ifdef PIECES_REAL
    if (!mem_init()) { printf("pieces: FAIL (mem_init)\n"); return 1; }
    sh4_init_tables();
    FILE *f = argc > 4 ? fopen(argv[4], "rb") : NULL;
    if (!f || fread(g_ram_arr, 1, RAM_SIZE, f) != RAM_SIZE) { printf("pieces: FAIL (no 16 MB main-RAM dump)\n"); return 1; }
    fclose(f);
#else
    for (u32 i = 0; i <= 0x4000u; i++) g_fsca_sin[i] = f2u((f32)i * (1.0f / 16384.0f)); /* any table with 0 at 0 only */
#endif
    Img *const im[] = {&g_before, &g_after, &g_model};
    for (u32 i = 0; i < 3; i++)
        if (!(im[i]->ram = (u8 *)malloc(RAM_SIZE))) { printf("pieces: FAIL (out of memory)\n"); return 1; }
    u32 size = 0;
    for (u32 i = 0; i < NREG; i++) {
        size += k_reg[i].hi - k_reg[i].lo;
        for (u32 o = k_reg[i].lo; o < k_reg[i].hi; o++) g_ram_arr[o] = (u8)rnd();
    }
    if (size > sizeof g_before.part) { printf("pieces: FAIL (the regions are larger than their copy)\n"); return 1; }
    for (u32 i = 0; i < cases; i++) one_case();
    if (g_plant) {
        printf("pieces: %s planted fault %d: %u mismatches in %u cases\n", g_bad ? "OK" : "FAIL", g_plant, (unsigned)g_bad, (unsigned)cases);
        return !g_bad;
    }
    int empty = 0;
    printf("cells:");
    for (u32 i = 0; i < NCELL; i++) { printf(" %s %llu;", k_cell[i], (unsigned long long)g_cell[i]); empty += !g_cell[i]; }
    printf("\n");
    if (empty) printf("%d kinds of case never met\n", empty);
    printf("pieces: %s %u forged cases (seed %u), %u mismatches%s\n", g_bad || empty ? "FAIL" : "OK", (unsigned)cases, (unsigned)seed, (unsigned)g_bad,
#ifdef PIECES_REAL
           ", against the interpreter on the game's code too"
#else
           ""
#endif
           );
    return g_bad || empty ? 1 : 0;
}

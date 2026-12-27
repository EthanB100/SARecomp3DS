/* The forged test of the lights (host only; source/core/natives/lights.h, included here): each case is a constructed state at one
 * of the six routines: the library's table of lights, its queue, the lights' records, the material, the matrices, a corner with
 * its normal and its sums, the stack. The native runs on it, then the reference runs from the same state, and everything is
 * compared: the place it leaves at, the whole CPU struct, the instruction and store counts, every byte of the test's regions
 * (every 128th case: all of main RAM), the lines of code told about, and that a declined call changed nothing at all. Whether a
 * case must be answered or left to the game is worked out by the test from what it built.
 *
 * The reference:
 *  - as tests/run.sh builds it (no game data): a model that goes through all entries one by one as the game's code does, instruction
 *    after instruction, through the same memory: it knows nothing of entries that are the same;
 *  - with -DLIGHTS_REAL also the interpreter on the game's own code, out of a main-RAM dump (your own; never part of this
 *    repository): the model is then checked against it in the same run.
 *
 * The cases: 1 to 32 entries; one record in all of them, two and more in runs, in turns and mixed; records with the same contents at
 * two places; the first or the last entry another one; every kind that the routines tell apart and kinds they do not know; lights
 * switched off; a record changed between two of the routines; the spot light in and out of its cone, near, far and beyond;
 * powers of 0 to 20, -1, the least and the largest number, and any; corners that look at the light, away from it, exactly along
 * it; sums that are numbers and none (NaN, infinite, -0, denormal); more different records than are kept; records that overlap
 * each other or the library's words, lie on the last place in RAM, at 0x0C, below the stack's border; a watched line under each
 * word written; pointers that are none; counts and numbers out of range; the sums over the normal, a record or the stack;
 * slices too short; FPSCR.SZ and PR, both roundings.
 *
 *   clang -O2 -std=gnu11 -w -ffp-contract=off -Isource tests/lights_check.c -o build/tests/lights.exe
 *   build/tests/lights.exe CASES [SEED] [PLANT]
 *
 *   H=source/platform/host; S="$(find source/core -name '[a-z]*.c') $H/dnstats.c $H/njcheck.c $H/walkcheck.c"
 *   clang -O2 -std=gnu11 -w -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource -DRECOMP_EMPTY -DLIGHTS_REAL \
 *         tests/lights_check.c $S -o build/lights_real.exe
 *   build/lights_real.exe CASES SEED PLANT <main-RAM dump, 16 MB>
 *
 * PLANT k builds in a planted fault (RT_PLANT in lights.h), and the run must find mismatches: that is its OK.
 *  131 the watched lines ignored, 132 the queue's numbers mixed up, 133 records that overlap taken, 134 a light that is off taken
 *  for one that is on, 135 a direction always made one long, 136 one adding too few, 137 all ambient parts before the diffuse
 *  ones, 138 the parts multiplied instead of added up, 139 the power's words on the stack left out, 140 lights told apart by
 *  their routine instead of their address, 141 by what stands in them instead of their address, 142 the records taken in another
 *  order, 143 a kind that is not known taken for the main one, 144 the diffuse part added before the ambient one, 145 the power one
 *  too low, 146 the spot light's edge not looked at, 147 a corner at a right angle to the light lit, 148 a power of -1 taken for
 *  none asked for
 * Without a plant every kind of case must have been met (the cells). Last line: "lights: OK ..." (exit 0) or "lights: FAIL ..."
 * (exit 1). */
static int g_plant;
#define RT_TEST
#define RT_PLANT(k) (g_plant == (k))
#include "core/natives/lights.h"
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
#ifndef LIGHTS_REAL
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
static u32 rand_odd(void) {
    const u32 s = rnd() & 0x80000000u, kind = 1 + below(5);
    return s | (kind == 1 ? 0u : kind == 2 ? 1u + below(0x7FFFFFu) : kind == 3 ? 0x7F800000u : kind == 4 ? 0x7F800001u + below(0x7FFFFEu)
                                                                                             : 0x7F000000u + below(0x7FFFFFu));
}

/* ---- the memory the cases use ---- */
#define W0 0x00A00000u          /* records */
#define W1 0x00A02800u          /* a corner's sums, a normal, a centre */
#define W2 0x00A03000u
#define TOP 0x00FFF000u
static const struct { u32 lo, hi; } k_reg[] = {{0x00E000u, 0x010000u}, {0x0FFE00u, 0x100200u}, {0x673400u, 0x673700u}, {0x88FE00u, 0x890440u},
                                               {0x8E9D00u, 0x8EA620u}, {W0, W2}, {TOP, RAM_SIZE}};
#define NREG (sizeof k_reg / sizeof k_reg[0])
typedef struct Img { u8 part[0x8000], *ram; } Img;
static Img g_before, g_after;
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
static u32 g_count, g_strange;           /* its instructions; kinds of light that it does not know */
static u8 *at(u32 a) { return g_ram_arr + (a & (RAM_SIZE - 1u)); }
static u32 ld32(u32 a) { u32 v; memcpy(&v, at(a), 4); return v; }
static void put32(u32 a, u32 v) { memcpy(at(a), &v, 4); }
static void putf(u32 a, f32 v) { put32(a, f2u(v)); }
static void st32(Sh4 *c, u32 a, u32 v) {
    put32(a, v);
#ifndef LIGHTS_REAL
    mem_code_write_range(a & (RAM_SIZE - 1u), 4);
#endif
    c->mem_stores++;
}
static u32 canon(f32 f) { return f != f ? 0x7FC00000u : f2u(f); }
#define OPS(k) (g_count += (k))
#define F(i) u2f(c->fr[i])
#define FS(n, v) (c->fr[n] = canon(v))
#define FM(n, m) FS(n, F(n) * F(m))     /* fmul frm,frn */
#define FA(n, m) FS(n, F(n) + F(m))
#define FB(n, m) FS(n, F(n) - F(m))
#define FD(n, m) FS(n, F(n) / F(m))
#define FC(n, m) FS(n, F(0) * F(m) + F(n))      /* fmac fr0,frm,frn */
#define MV(n, m) (c->fr[n] = c->fr[m])
#define FL(n, a) (c->fr[n] = ld32(a))
#define FT(n, a) st32(c, a, c->fr[n])
#define FI(n, v) (c->fr[n] = f2u(v))
#define SETT(x) SET_T(c, x)
#define GETT (c->sr & 1u)
#define R c->r
static void push(Sh4 *c, u32 v) { R[15] -= 4; st32(c, R[15], v); }
static u32 pop(Sh4 *c) { const u32 v = ld32(R[15]); R[15] += 4; return v; }
static void m_fipr(Sh4 *c, u32 n, u32 m) { FS(n + 3, ((F(n) * F(m) + F(n + 1) * F(m + 1)) + F(n + 2) * F(m + 2)) + F(n + 3) * F(m + 3)); }

static void m_power(Sh4 *c) {                           /* 0x8C63AEE4 */
    static const s16 to[17] = {0x22, 0x26, 0x54, 0x2C, 0x52, 0x3E, 0x50, 0x3C, 0x4E, 0x3A, 0x4C, 0x38, 0x4A, 0x36, 0x48, 0x34, 0x46};
    const u32 n = R[4];
    R[1] = 17; SETT(n >= 17u); OPS(3);
    if (n < 17u) {
        SETT(n >> 31); R[4] = n << 1; R[0] = (u32)(s32)to[n]; OPS(5);
        if (n == 0) { FI(0, 1.0f); OPS(2); return; }
        if (n == 1) { MV(0, 4); FS(0, sqrtf(F(0))); OPS(3); return; }
        if (n == 3) { MV(0, 4); FS(4, sqrtf(F(4))); FM(0, 4); OPS(4); return; }
        if (n & 1u) {
            for (u32 k = 5; k < n; k += 2) { FM(4, 4); OPS(1); }
            MV(0, 4); FM(0, 4); FM(0, 4); OPS(4);
            return;
        }
        for (u32 k = 2; k < n; k += 2) { FM(4, 4); OPS(1); }
    } else for (u32 k = 0; k < 7; k++) { FM(4, 4); OPS(1); }
    MV(0, 4); OPS(3);
}
static void m_root(Sh4 *c) { FI(0, 0.0f); SETT(F(0) > F(4)); MV(0, 4); FS(0, sqrtf(F(0))); OPS(6); }   /* 0x8C63A904, of nothing below 0 */

static void m_chosen(Sh4 *c) {                          /* 0x8C63C5FA, for the kinds that are answered */
    push(c, R[14]); push(c, R[13]); push(c, R[12]);
    R[13] = LT_LIGHT; R[4] = LT_ROUTINE; R[12] = LT_TABLE; R[6] = LT_QUEUE; R[0] = 128; R[5] = ld32(LT_QUEUE + 128);
    OPS(10);
    for (;;) {
        SETT(!R[5]); OPS(2);
        if (GETT) break;
        OPS(2);
        R[5]--; R[14] = 4 * R[5]; R[7] = R[13] + R[14];
        R[3] = R[12] + 4 * ld32(R[6] + R[14]); R[2] = R[12];
        const u32 a = ld32(R[3]);
        st32(c, R[7], a);
        R[1] = 0x124; R[0] = ld32(a + R[1]);
        OPS(16);
        /* it compares the kind with 26 numbers, one after another: 2 instructions where the number stands in the compare, 3 where
         * it comes out of a table (r1 keeps it), 4 for 0x25 */
        u32 fn = 0;
        switch (R[0]) {
        case 0x04: OPS(4 * 2 + 3); R[1] = 0x82; fn = 0xB0B4; break;
        case 0xC8: OPS(5 * 2 + 5 * 3); R[1] = 0xC8; fn = 0xB3B4; break;
        case 0x13: OPS(11 * 2 + 11 * 3); R[1] = 0xC5; fn = 0xBB14; break;
        case 0x25: OPS(11 * 2 + 12 * 3 + 4); R[1] = 0x93; fn = 0xBCE8; break;
        default: g_strange++; break;
        }
        OPS(2);
        R[3] = 0x8C630000u | fn; R[0] = R[14];
        st32(c, R[0] + R[4], R[3]);
        OPS(5);
    }
    R[12] = pop(c); R[13] = pop(c); R[14] = pop(c); OPS(4);
}
static u32 m_queue(Sh4 *c) {                            /* 0x8C63CD18 */
    R[0] = 128; R[7] = LT_TABLE; R[6] = ld32(R[7] + R[0]); OPS(5);
    if ((s32)R[6] <= 0) { OPS(2); return c->pr; }
    R[4] = LT_QUEUE; R[5] = 0; OPS(4);
    do {
        R[1] = 88; R[0] = ld32(ld32(R[7] + 4 * R[5]) + R[1]); OPS(7);
        if (R[0] == 1) {
            R[0] = 128; R[3] = R[4]; R[2] = 4 * ld32(R[4] + 128) + R[3];
            st32(c, R[2], R[5]);
            R[2] = ld32(R[4] + 128) + 1; st32(c, R[4] + 128, R[2]);
            OPS(9);
        }
        R[5]++; OPS(3);
    } while ((s32)R[5] < (s32)R[6]);
    OPS(2);
    m_chosen(c);
    return c->pr;
}
static u32 m_reset(Sh4 *c) {                            /* 0x8C63ABC0 */
    FI(4, 1.0f); FI(3, 6.0f); FI(5, 0.5f); FI(6, 0.0f);
    static const u8 word[13] = {3, 5, 5, 5, 4, 5, 5, 5, 4, 6, 6, 6, 4};
    for (u32 k = 0; k < 13; k++) FT(word[k], LT_MAT + 48 - 4 * k);
    R[1] = LT_MAT; R[7] = LT_QUEUE; R[0] = 128; R[5] = ld32(LT_QUEUE + 128); R[6] = LT_TABLE; R[4] = R[5];
    SETT(!R[5]); OPS(29);
    if (!GETT) {
        R[7] += 4 * R[5]; R[3] = 0x88; R[2] = 0xC8; OPS(4);
        do {
            R[7] -= 4; R[4] = ld32(R[6] + 4 * ld32(R[7])); R[1] = ld32(R[4] + 0x124); R[0] = 0x74; OPS(10);
            if (R[1] != 0x88) OPS(2);
            if (R[1] == 0x88 || R[1] == 0xC8) {
                FL(3, R[4] + 0x74); FL(2, R[4] + 0x70); FB(2, 3); FM(2, 2); FS(2, 1.0f / sqrtf(F(2))); R[0] = 0x80; FT(2, R[4] + 0x80); OPS(8);
            }
            SETT(!--R[5]); OPS(2);
        } while (!GETT);
    }
    OPS(3);
    return c->pr;
}
static u32 m_matrices(Sh4 *c) {                         /* 0x8C63AC54 */
    const u32 pr = c->pr;
    R[2] = LT_QUEUE; R[0] = 128;
    push(c, R[14]); push(c, R[13]); push(c, R[12]); push(c, R[11]); R[13] = ld32(R[2] + 128); push(c, R[10]); push(c, R[8]);
    R[14] = 4 * R[13]; push(c, c->pr); SETT(!R[13]); OPS(14);
    if (!GETT) {
        R[11] = LT_VIEW; R[10] = LT_TABLE; R[14] += R[2]; R[8] = LT_WORK; OPS(4);
        do {
            R[14] -= 4; R[12] = ld32(R[10] + 4 * ld32(R[14])); OPS(9);
            for (u32 i = 0; i < 16; i++) st32(c, R[8] + 4 * i, ld32(R[11] + 4 * i));
            OPS(82);
            R[2] = 0x8C6398BCu; R[5] = R[12]; R[4] = R[8]; OPS(5 + 2);
            for (u32 k = 0; k < 4; k++) {                               /* the product: a column of the view's by the light's four rows */
                for (u32 i = 0; i < 4; i++) FL(8 + i, R[4] + 4 * k + 16 * i);
                for (u32 row = 0; row < 4; row++) {
                    const u32 n = row & 1 ? 4 : 0;
                    for (u32 i = 0; i < 4; i++) FL(n + i, R[5] + 16 * row + 4 * i);
                    m_fipr(c, n, 8);
                    push(c, c->fr[n + 3]);
                }
            }
            for (u32 half = 0; half < 2; half++) {
                for (u32 i = 0; i < 8; i++) c->fr[i < 4 ? 2 * i + 1 : 2 * i - 8] = pop(c);
                for (u32 i = 0; i < 8; i++) FT(i ^ 1u, R[4] + 60 - 8 * half - 16 * (i / 2) - 4 * (i & 1u));
            }
            OPS(179);
            R[6] = R[12] + 0x90; R[3] = 0x8C638E0Cu; R[5] = R[12] + 64; OPS(7);
            FL(0, R[5]); FL(1, R[5] + 4); FL(2, R[5] + 8); FI(3, 1.0f); R[5] += 12;
            for (u32 i = 0; i < 4; i++) FL(4 + i, R[4] + 16 * i);
            m_fipr(c, 4, 0);
            for (u32 i = 0; i < 4; i++) FL(8 + i, R[4] + 4 + 16 * i);
            FT(7, R[6]);
            m_fipr(c, 8, 0);
            for (u32 i = 0; i < 4; i++) FL(4 + i, R[4] + 8 + 16 * i);
            FT(11, R[6] + 4);
            m_fipr(c, 4, 0);
            FT(7, R[6] + 8);
            OPS(38);
            R[6] = R[12] + 0x9C; R[2] = 0x8C638E68u; R[5] = R[12] + 76; OPS(7);
            FL(0, R[5]); FL(1, R[5] + 4); FL(2, R[5] + 8); FI(3, 0.0f); R[5] += 12;
            for (u32 i = 0; i < 3; i++) FL(4 + i, R[4] + 16 * i);
            FI(7, 0.0f); m_fipr(c, 4, 0);
            for (u32 i = 0; i < 3; i++) FL(8 + i, R[4] + 4 + 16 * i);
            FI(11, 0.0f); m_fipr(c, 8, 0); MV(10, 7);
            for (u32 i = 0; i < 3; i++) FL(4 + i, R[4] + 8 + 16 * i);
            FI(7, 0.0f); m_fipr(c, 4, 0);
            MV(0, 10); MV(1, 11); MV(2, 7); FI(3, 0.0f); R[0] = 40; R[3] = ld32(LT_UNIT); OPS(6 + 28 + 5 + 4);
            if (R[3]) { m_fipr(c, 0, 0); FS(3, 1.0f / sqrtf(F(3))); FM(2, 3); FM(1, 3); FM(0, 3); OPS(5); }
            FT(2, R[6] + 8); FT(1, R[6] + 4); FT(0, R[6]);
            SETT(!--R[13]); OPS(2);
        } while (!GETT);
    }
    pop(c); R[8] = pop(c); R[10] = pop(c); R[11] = pop(c); R[12] = pop(c); R[13] = pop(c); R[14] = pop(c); OPS(8);
    return c->pr = pr;
}
static u32 g_way[12];                                   /* the ways through 0x8C63C9BC and 0x8C63C938 met */
static u32 m_distances(Sh4 *c) {                        /* 0x8C63C8AC */
    push(c, R[14]); push(c, R[13]); push(c, R[12]); push(c, R[11]); push(c, R[10]); push(c, c->fr[15]); push(c, c->fr[14]); push(c, c->pr);
    R[13] = R[4]; R[10] = LT_QUEUE; R[0] = 128; R[12] = ld32(LT_QUEUE + 128); OPS(13);
    for (;;) {
        SETT(!R[12]); OPS(2);
        if (GETT) break;
        OPS(2);
        R[12]--; R[4] = R[3] = LT_TABLE;
        const u32 L = R[14] = ld32(LT_TABLE + 4 * ld32(R[10] + 4 * R[12])), C = R[13];
        R[0] = ld32(L + 0x124); R[1] = 0xC4; R[11] = LT_SQRT; FI(15, 1.0f); OPS(18);
        if (R[0] != 0xC4) { R[1] = 0xE0; OPS(3); if (R[0] != 0xE0) { R[1] = 0xC5; OPS(3); if (R[0] != 0xC5) { R[1] = 0xE5; OPS(3); if (R[0] != 0xE5) { R[1] = 0xC8; OPS(3); if (R[0] != 0xC8) { OPS(2); continue; } } } } }
        if (R[1] != 0xC8) {
            FL(3, C); FL(6, L + 0x90); FL(0, C + 4); FB(6, 3); FL(4, L + 0x94); FL(2, C + 8); FB(4, 0); MV(0, 6); FL(5, L + 0x98); MV(3, 4); FM(3, 4); FB(5, 2);
            FC(3, 6); MV(0, 5); FC(3, 5); MV(14, 3); FL(3, L + 0x6C); OPS(25);
            if (!(F(3) > F(14))) { OPS(2 + 3); R[0] = 0x60; FI(4, 0.0f); FT(4, L + 0x60); g_way[0]++; continue; }
            MV(4, 14); OPS(2); m_root(c); MV(4, 15); FD(4, 0);
            for (u32 i = 0; i < 3; i++) { FL(3, C + 4 * i); FL(2, L + 0x90 + 4 * i); FB(2, 3); FM(2, 4); FT(2, L + 0xA8 + 4 * i); }
            FL(3, L + 0x68); OPS(29);
            R[0] = 0x60;
            if (F(14) > F(3)) { FL(3, L + 0x68); FD(3, 14); FT(3, L + 0x60); OPS(5); g_way[1]++; }
            else { FT(15, L + 0x60); OPS(3); g_way[2]++; }
            continue;
        }
        FL(3, C); FL(6, L + 0x90); FL(0, C + 4); FB(6, 3); FL(5, L + 0x94); FL(2, C + 8); FB(5, 0); MV(0, 6); FL(4, L + 0x98); MV(3, 5); FM(3, 5); FB(4, 2);
        FC(3, 6); MV(0, 4); FC(3, 4); MV(14, 3); OPS(21);
        MV(4, 3); OPS(2); m_root(c); MV(4, 15); FD(4, 0);
        for (u32 i = 0; i < 3; i++) { FL(3, C + 4 * i); FL(2, L + 0x90 + 4 * i); FB(2, 3); FM(2, 4); FT(2, L + 0xA8 + 4 * i); }
        FL(0, L + 0xA0); FL(3, L + 0xAC); FM(3, 0); FL(0, L + 0x9C); FL(2, L + 0xA8); FC(3, 2); FL(0, L + 0xA4); FL(2, L + 0xB0); FC(3, 2);
        MV(4, 3); FM(3, 4); FT(3, L + 0x64); FL(3, L + 0x6C); OPS(48);
        int lit = F(3) > F(14);
        g_way[3] += !lit;
        if (lit) { FI(3, 0.0f); lit = F(3) > F(4); OPS(3); g_way[4] += !lit; }
        if (lit) { FL(2, L + 0x74); FL(1, L + 0x64); lit = F(1) > F(2); OPS(6); g_way[5] += !lit; }
        if (!lit) { OPS(3); R[0] = 0x60; FI(4, 0.0f); FT(4, L + 0x60); continue; }
        FL(3, L + 0x68); OPS(4);
        if (F(14) > F(3)) { FL(3, L + 0x68); FD(3, 14); FT(3, L + 0x60); OPS(5); g_way[6]++; } else { FT(15, L + 0x60); OPS(2); g_way[7]++; }
        FL(3, L + 0x70); FL(2, L + 0x64); R[0] = 0x64; OPS(6);
        if (!(F(3) > F(2))) { g_way[8]++; continue; }
        g_way[9]++;
        R[1] = L + 0x64; FL(3, L + 0x74); FL(2, L + 0x64); R[0] = 0x60; R[2] = L + 0x80; FB(2, 3); FL(3, R[2]); FM(3, 2); FL(2, L + 0x60); FM(2, 3); FT(2, L + 0x60); OPS(17);
    }
    c->pr = pop(c); c->fr[14] = pop(c); c->fr[15] = pop(c); R[10] = pop(c); R[11] = pop(c); R[12] = pop(c); R[13] = pop(c); R[14] = pop(c); OPS(9);
    return c->pr;
}
static u32 m_materials(Sh4 *c) {                        /* 0x8C63CAC6 */
    push(c, R[14]); push(c, R[13]); push(c, R[12]); push(c, R[11]); push(c, R[10]); push(c, R[9]); push(c, c->fr[15]); push(c, c->pr);
    R[10] = 56; R[11] = LT_QUEUE; R[13] = LT_MAT; R[9] = LT_TABLE; R[12] = ld32(LT_QUEUE + 128); FI(15, 1.0f); OPS(16);
    for (;;) {
        SETT(!R[12]); OPS(2);
        if (GETT) break;
        R[12]--; R[3] = R[9];
        const u32 L = R[14] = ld32(R[9] + 4 * ld32(R[11] + 4 * R[12]));
        for (u32 k = 0; k < 9; k++) {
            const u32 g = 16 * (k / 3) + 4 * (k % 3);
            FL(3, L + 0xC8 + g); FL(2, R[13] + 4 + g); FM(2, 3); FT(2, L + 0xF8 + g);
        }
        FL(3, L + 0xE4); FT(3, L + 0x114);
        FL(3, R[13] + 48); c->fpul = ftrc_val(F(3)); R[4] = c->fpul; st32(c, L + 0x88, R[4]);
        R[0] = 0x124; R[4] = ld32(L + 0x124); R[3] = R[4]; OPS(88);
        if (!(R[3] & R[10])) continue;
        R[1] = 0x88; OPS(3);
        if (R[4] == 0x88) { R[2] = 0xC8; OPS(3); }
        R[4] = ld32(L + 0x88); R[3] = LT_POWER; FL(4, L + 0x70); OPS(6);
        m_power(c);
        MV(3, 15); FD(3, 0); R[0] = 0x80; FT(3, L + 0x80); OPS(4);
    }
    c->pr = pop(c); c->fr[15] = pop(c); R[9] = pop(c); R[10] = pop(c); R[11] = pop(c); R[12] = pop(c); R[13] = pop(c); R[14] = pop(c); OPS(9);
    return c->pr;
}
static u32 g_dark, g_lit, g_shine, g_powers, g_edges;       /* (g_edges: powers at the ends of the range) */
static void m_main(Sh4 *c) {                            /* 0x8C63BB14 */
    const u32 A = R[5], N = R[7], L = R[4];
    FL(0, A + 4); FL(1, L + 0xF8); FA(0, 1); FT(0, A + 4);
    FL(2, A + 8); FL(3, L + 0xFC); FA(2, 3); FT(2, A + 8);
    FL(4, A + 12); FL(5, L + 0x100); FA(4, 5); FT(4, A + 12);
    FI(7, 0.0f);
    for (u32 i = 0; i < 3; i++) { FL(8 + i, N + 4 * i); FL(4 + i, L + 0x9C + 4 * i); }
    R[2] = L + 0x108; R[3] = L + 0x70; R[0] = 4; R[1] = A + 4;
    m_fipr(c, 8, 4); MV(0, 11); SETT(F(7) > F(11)); OPS(38);
    if (!GETT) { OPS(2); g_dark++; return; }
    FM(11, 0); FL(8, L + 0x70); c->fr[0] ^= 0x80000000u; FL(9, L + 0x74);
    for (u32 i = 0; i < 3; i++) { FL(1 + i, L + 0x108 + 4 * i); FL(4 + i, A + 4 + 4 * i); }
    R[3] = A + 4; R[2] = A + 8; R[1] = A + 12;
    for (u32 i = 0; i < 3; i++) { FC(4 + i, 1 + i); }
    for (u32 i = 0; i < 3; i++) FT(4 + i, A + 4 + 4 * i);
    SETT(F(11) > F(9)); OPS(21);
    if (!GETT) { OPS(2); g_lit++; return; }
    FI(0, 1.0f); SETT(F(8) > F(11)); OPS(3); g_shine++;
    if (GETT) {
        g_powers++;
        g_edges |= 1u << (ld32(L + 0x88) == 0xFFFFFFFFu ? 0 : ld32(L + 0x88) == 0x80000000u ? 1 : ld32(L + 0x88) == 0x7FFFFFFFu ? 2 : 3);
        R[3] = LT_POWER; push(c, c->pr); FL(1, L + 0x80); push(c, R[4]); R[4] = ld32(L + 0x88); MV(4, 11); OPS(9);
        c->pr = 0x8C63BBA2u;
        m_power(c);
        R[4] = pop(c); FM(0, 1); c->pr = pop(c); R[0] = 4; OPS(4);
    }
    FL(8, A); FL(7, L + 0x114);
    for (u32 i = 0; i < 3; i++) { FL(1 + i, L + 0x118 + 4 * i); FL(4 + i, A + 20 + 4 * i); }
    R[3] = A + 20; R[2] = A + 24; R[1] = A + 28;
    for (u32 i = 0; i < 3; i++) FC(4 + i, 1 + i);
    FC(8, 7);
    for (u32 i = 0; i < 3; i++) FT(4 + i, A + 20 + 4 * i);
    FT(8, A); OPS(24 + 2);
}
static u32 m_corner(Sh4 *c) {                           /* 0x8C63C04E, up to a light of another kind */
    push(c, R[14]); push(c, R[13]); push(c, R[12]); push(c, c->pr);
    R[0] = LT_SUMS; R[1] = LT_SUMS + 4; R[2] = LT_SUMS + 8; R[5] = ld32(R[0]); R[6] = ld32(R[1]); R[7] = ld32(R[2]);
    R[3] = LT_QUEUE + 128; R[13] = LT_LIGHT; R[12] = LT_ROUTINE; R[14] = ld32(R[3]); SETT(!R[14]); OPS(16);
    while (!GETT) {
        if (ld32(R[12]) != LT_MAIN) return LT_CORNER_LOOP;
        FI(3, 0.0f); FI(11, 0.0f); R[3] = ld32(R[12]); R[4] = ld32(R[13]); c->pr = LT_CORNER_BACK; OPS(5);
        m_main(c);
        R[12] += 4; R[13] += 4; SETT(!--R[14]); OPS(4);
        if (R[14]) idle_check(c, LT_CORNER_LOOP, LT_CORNER_BACK + 6u);
    }
    c->pr = pop(c); R[12] = pop(c); R[13] = pop(c); R[14] = pop(c); OPS(5);
    return c->pr;
}

/* ---- the comparison ---- */
static u32 g_bad, g_said, g_case;
static const char *g_what = "";
static void bad(const char *fmt, ...) {
    g_bad++;
    if (g_plant || ++g_said > 12) return;
    va_list ap; va_start(ap, fmt);
    printf("case %u, %s: ", (unsigned)g_case, g_what); vprintf(fmt, ap); printf("\n");
    va_end(ap);
}
/* whatever the idle detector holds, its next question starts it anew (lights.h LT_IDLE) */
static int idle_over(const Sh4 *c) { return c->idle_stores != c->mem_stores || c->idle_target == LT_DIST_LOOP || c->idle_target == LT_RESET_LOOP; }
static int cpu_same(const Sh4 *a, const Sh4 *b, char *where) {
    Sh4 x = *a, y = *b;
    x.pc = y.pc = x.cur_pc = y.cur_pc = 0; x.slice_left = y.slice_left = 0;
    if (idle_over(&x) && idle_over(&y)) {
        x.idle_target = y.idle_target; x.idle_stores = y.idle_stores; x.idle_valid = y.idle_valid; x.idle_passes = y.idle_passes;
        memcpy(x.idle_snap, y.idle_snap, sizeof x.idle_snap);
    }
    if (!memcmp(&x, &y, sizeof x)) return 1;
    for (u32 i = 0; i < 16; i++) if (x.r[i] != y.r[i]) { sprintf(where, "r%u is %08X, not %08X", (unsigned)i, (unsigned)x.r[i], (unsigned)y.r[i]); return 0; }
    for (u32 i = 0; i < 16; i++) if (x.fr[i] != y.fr[i]) { sprintf(where, "fr%u is %08X, not %08X", (unsigned)i, (unsigned)x.fr[i], (unsigned)y.fr[i]); return 0; }
    sprintf(where, x.mem_stores != y.mem_stores ? "%d stores too many" : x.sr != y.sr ? "sr differs" : x.pr != y.pr ? "pr differs" : x.fpul != y.fpul ? "fpul differs" : "the CPU differs",
            (int)(x.mem_stores - y.mem_stores));
    return 0;
}

/* ---- the cases ---- */
enum { Q_QUEUE, Q_RESET, Q_MATRICES, Q_DISTANCES, Q_MATERIALS, Q_CORNER, Q_N };
static const char *const k_what[Q_N] = {"queue", "reset", "matrices", "distances", "materials", "corner"};
static const u32 k_pc[Q_N] = {LT_QUEUE_PC, LT_RESET_PC, LT_MATRICES_PC, LT_DISTANCES_PC, LT_MATERIALS_PC, LT_CORNER_PC};
enum { C_YES, C_NO = C_YES + Q_N, C_ONE = C_NO + Q_N, C_FULLSAME, C_RUNS, C_TURNS, C_MIXED, C_LASTOTHER, C_TWIN, C_MANY8, C_MANY9, C_LOW, C_TOPREC,
       C_NEXTTO, C_OVERLAP, C_SAMENAME, C_INTABLES, C_BELOW, C_BADPTR, C_WREC, C_WSTACK, C_WWORDS, C_WSUMS, C_FPSCR, C_COUNT, C_NUMBER, C_STACK,
       C_SLICE, C_SLICEIN, C_SUMSNORMAL, C_SUMSREC, C_SUMSSTACK, C_CENTREREC, C_CENTRESTACK, C_ODDNUM, C_PART, C_OTHERFIRST, C_CHANGED, C_NOTEMPTY,
       C_ALLOFF, C_SOMEOFF, C_SLOTS, C_STRANGE, C_WAY0, C_WAY9 = C_WAY0 + 9, C_DARK, C_LIT, C_SHINE, C_POWER, C_EDGE, C_EDGES = C_EDGE + 2,
       C_KIND0, C_KINDS = C_KIND0 + 4, C_POW0,
       C_POWS = C_POW0 + 18, NCELL };
static u64 g_cell[NCELL];
static const char *const k_cell[] = {"one entry", "32 the same", "runs", "in turns", "mixed", "the last another", "twins", "8 different", "9 and more", "at 0x0C",
    "last place in RAM", "next to the library's words", "overlapping", "two names of one", "in the library's words", "below the border", "no pointer",
    "watched record", "watched stack", "watched words", "watched sums", "FPSCR", "no such count", "no such number", "stack elsewhere", "slice", "slice in it",
    "sums on the normal", "sums on a record", "sums on the stack", "centre in a record", "centre on the stack", "odd numbers", "left at the loop", "another kind first",
    "changed in between", "queue not empty", "all off", "some off", "more than are kept", "a kind not answered"};
/* what the routines tell apart: the four that the queue is answered for, those with a place, 0x88, with and without a power, none */
#define KINDS 14
static const u16 k_kinds[KINDS] = {0x13, 0x04, 0x25, 0xC8, 0xC4, 0xE0, 0xC5, 0xE5, 0x88, 0x08, 0x10, 0x00, 0x40, 0x77};

static f32 g_scale;
static void fill_record(u32 o, u32 kind, int odd) {
    for (u32 i = 0; i < LT_REC; i += 4) putf(o + i, rand_m(one_in(3) ? 1.0f : g_scale));
    for (u32 i = 0; i < 16; i++) putf(o + 4 * i, (i % 5 ? 0.0f : 1.0f) + (one_in(2) ? rand_m(0.8f) : 0.0f));
    for (u32 i = 0; i < 3; i++) { putf(o + 0x40 + 4 * i, rand_m(g_scale)); putf(o + 0x4C + 4 * i, rand_m(1.0f)); putf(o + 0x90 + 4 * i, rand_m(g_scale)); }
    f32 d[3], l = 0;
    do { l = 0; for (u32 i = 0; i < 3; i++) { d[i] = rand_m(1.0f); l += d[i] * d[i]; } } while (l < 0.01f);
    for (u32 i = 0; i < 3; i++) putf(o + 0x9C + 4 * i, one_in(9) ? 0.0f : d[i] / sqrtf(l));
    for (u32 i = 0xC8; i < 0x124; i += 4) putf(o + i, one_in(8) ? 0.0f : 0.5f + rand_m(0.5f));
    putf(o + 0x60, 0.5f + rand_m(0.5f));
    const f32 edge = 0.5f + rand_m(0.5f), far = g_scale * g_scale * (0.02f + 1.5f * (0.5f + rand_m(0.5f)));
    putf(o + 0x74, one_in(5) ? 0.0f : edge * edge); putf(o + 0x70, one_in(6) ? 1.0f : 0.5f + rand_m(0.5f));
    putf(o + 0x68, far * (0.5f + rand_m(0.5f))); putf(o + 0x6C, one_in(8) ? 0.0f : far);
    putf(o + 0x80, 1.0f + rand_m(0.9f));
    static const u32 k_edge[3] = {0xFFFFFFFFu, 0x80000000u, 0x7FFFFFFFu};
    put32(o + 0x88, one_in(12) ? rnd() : one_in(16) ? k_edge[below(3)] : below(21));
    put32(o + 0x58, 1);
    put32(o + 0x124, kind);
    if (odd) for (u32 k = 1 + below(4); k--;) { const u32 i = 4 * below(LT_REC / 4 - 1); if (i != 0x58 && i != 0x88) put32(o + i, rand_odd()); }
}

static void one_case(void) {
    char where[128];
    Sh4 c;
    const int all = (++g_case & 127u) == 0, what = below(8) ? (int)below(Q_N) : Q_CORNER;
    g_what = k_what[what];
    memset(&c, 0, sizeof c);
    for (u32 i = 0; i < 16; i++) { c.r[i] = rnd(); c.fr[i] = rnd(); c.xf[i] = rnd(); }
    for (u32 i = 0; i < 8; i++) c.r_bank[i] = rnd();
    c.gbr = rnd(); c.vbr = rnd(); c.ssr = rnd(); c.spc = rnd(); c.sgr = rnd(); c.dbr = rnd(); c.mach = rnd(); c.macl = rnd();
    c.sr = 0x40000000u | (rnd() & 0x3F3u);
    c.fpscr = 0x00040000u | (rnd() & 0x0003FFFFu & ~2u);
    c.fpul = rnd(); c.pr = 0x8C010000u | (rnd() & 0xFFFFEu); c.mem_stores = rnd(); c.code_gen = 5; c.idle_exits = 3; c.idle_target = 0xFFFFFFFFu;
    g_scale = one_in(3) ? 1000.0f : one_in(2) ? 30.0f : 3.0f;

    int must = 1;                                       /* 1 to be answered, 0 to be left alone, -1 either */
    const int odd = one_in(3) ? 1 + (int)below(16) : 0, oddnum = one_in(6);
    g_cell[C_ODDNUM] += oddnum;

    /* the records: rec[] their offsets, all apart */
    const u32 most = one_in(3) ? 1 : one_in(3) ? 2 : one_in(5) ? 5 + below(8) : 2 + below(3);
    u32 rec[16], name[16], nrec = most, watch = ~0u;
    const int all13 = one_in(2), plainkind = what == Q_CORNER ? !one_in(4) : all13;
    for (u32 i = 0; i < nrec; i++) {
        rec[i] = W0 + i * 0x180 + 4 * below(0x14);
        name[i] = 0x8C000000u | rec[i];
        if (one_in(12)) { name[i] = 0x0C000000u | rec[i]; g_cell[C_LOW]++; }
        u32 kind = plainkind && !one_in(20) ? 0x13 : what == Q_QUEUE && !one_in(40) ? k_kinds[below(4)] : k_kinds[below(KINDS)];
        if (one_in(60)) kind = one_in(2) ? rnd() : 0x100 + k_kinds[below(KINDS)];
        fill_record(rec[i], kind, oddnum && one_in(2));
    }
    if (nrec > 1 && one_in(5)) { memcpy(at(rec[1]), at(rec[0]), LT_REC); if (one_in(2)) putf(rec[1] + 0x9C, -u2f(ld32(rec[0] + 0x9C))); g_cell[C_TWIN]++; }
    const u32 border = below(12);                       /* now and then a record on the last free place beside something */
    if (border < 6 && !one_in(3)) {
        static const u32 place[6] = {RAM_SIZE - LT_REC, 0x673548 - LT_REC, 0x6735C8, 0x88FFB0 - LT_REC, 0x89030C, 0x8E9E60 - LT_REC};
        const u32 i = below(nrec), was = rec[i];
        rec[i] = border == 5 && one_in(2) ? 0x8EA4E0 : border == 0 && one_in(3) ? LT_LOW : place[border];
        memcpy(at(rec[i]), at(was), LT_REC);
        name[i] = 0x8C000000u | rec[i];
        g_cell[border == 0 ? C_TOPREC : C_NEXTTO]++;
    }
    if (odd == 1) {                                     /* a pointer that is none */
        const u32 i = below(nrec), k = below(7);
        name[i] = k == 0 ? 0 : k == 1 ? name[i] + 1 + below(3) : k == 2 ? 0x05000000u + 4 * below(0x10000) : k == 3 ? 0x8C000000u | (RAM_SIZE - LT_REC + 4 + 4 * below(0x40))
                : k == 4 ? 0xFF000000u : k == 5 ? 0x8C000000u | (0x00E100u + 4 * below(64)) : 0x8C000000u | (LT_LOW - 4 - 4 * below(0x40));
        g_cell[k >= 5 ? C_BELOW : C_BADPTR]++;
        must = 0;
    }
    if (odd == 2 && nrec > 1) {                         /* two that overlap, or two names of one */
        if (one_in(3)) { rec[1] = rec[0]; name[1] = name[0] ^ 0x80000000u; g_cell[C_SAMENAME]++; }
        else {
            const u32 by = 4 + 4 * below(LT_REC / 4 - 1);
            rec[1] = rec[0] + by <= RAM_SIZE - LT_REC && rec[0] >= W0 && rec[0] < W1 ? rec[0] + by : rec[0] - by;
            name[1] = 0x8C000000u | rec[1];
            put32(rec[1] + 0x58, 1); put32(rec[0] + 0x58, 1);
            g_cell[C_OVERLAP]++;
        }
        must = what == Q_CORNER ? -1 : what == Q_QUEUE ? -1 : 0;
    }
    if (odd == 3) {                                     /* one that lies in the library's own words */
        static const u32 in[3][2] = {{0x673548, 0x6735C8}, {0x88FFB0, 0x89030C}, {0x8E9E60, 0x8EA4E0}};
        const u32 k = below(3), i = below(nrec);
        rec[i] = in[k][0] - LT_REC + 4 + 4 * below((in[k][1] - in[k][0] + LT_REC) / 4 - 1);
        name[i] = 0x8C000000u | rec[i];
        g_cell[C_INTABLES]++;
        must = 0;
    }

    /* the queue: which record each entry is */
    u32 n = one_in(4) ? 32 : one_in(4) ? 1 : 1 + below(32), ent[32];
    if (n < nrec && one_in(2)) n = nrec;
    const int way = below(5);
    u32 run = 0, cur = 0, used = 0;
    for (u32 i = 0; i < n; i++) {
        if (way == 0) ent[i] = 0;
        else if (way == 1) { if (!run) { run = 1 + below(12); cur = (cur + 1) % nrec; } ent[i] = cur; run--; }
        else if (way == 2) ent[i] = i % nrec;
        else if (way == 3) ent[i] = below(nrec);
        else ent[i] = i == n - 1 ? nrec - 1 : 0;
        used |= 1u << ent[i];
    }
    if (one_in(8)) { ent[0] = nrec - 1; used = 0; for (u32 i = 0; i < n; i++) used |= 1u << ent[i]; }
    const u32 different = (u32)__builtin_popcount(used);
    g_cell[C_ONE] += n == 1; g_cell[C_FULLSAME] += n == 32 && different == 1; g_cell[C_RUNS] += way == 1 && different > 1; g_cell[C_TURNS] += way == 2 && different > 1;
    g_cell[C_MIXED] += way == 3 && different > 2; g_cell[C_LASTOTHER] += way == 4 && different == 2; g_cell[C_MANY8] += different == 8; g_cell[C_MANY9] += different > 8;
    if (different > LT_MOST && what != Q_CORNER && what != Q_QUEUE) must = 0;
    if (odd == 1 || odd == 2 || odd == 3) {             /* (only what is in the queue counts) */
        int in = 0;
        if (odd == 1) { for (u32 i = 0; i < nrec; i++) in |= (used >> i & 1) && ((name[i] & 3) || !MEM_RAM(name[i]) || RT_OFF(name[i]) < LT_LOW || RT_OFF(name[i]) > RAM_SIZE - LT_REC); }
        if (odd == 2) in = nrec > 1 && (used & 3) == 3;
        if (odd == 3) { for (u32 i = 0; i < nrec; i++) in |= (used >> i & 1) && !lt_apart(rec[i], LT_REC); }
        if (!in) must = -1;
    }

    /* the library's words: any contents, then the table, the queue, the material, the matrix */
    for (u32 k = 2; k < 5; k++) for (u32 o = k_reg[k].lo; o < k_reg[k].hi; o += 4) {
        int mine = 0;
        for (u32 i = 0; i < nrec; i++) mine |= o - rec[i] < LT_REC;
        if (!mine) put32(o, rnd());
    }
    u32 number[32];
    const u32 turn = below(32);
    for (u32 i = 0; i < n; i++) {
        number[i] = what == Q_QUEUE ? i : (i * 5 + turn) & 31;
        put32(LT_TABLE + 4 * number[i], name[ent[i]]);
        put32(LT_QUEUE + 4 * i, number[i]);
        put32(LT_LIGHT + 4 * i, name[ent[i]]);
        put32(LT_ROUTINE + 4 * i, ld32(rec[ent[i]] + 0x124) == 0x13 ? LT_MAIN : 0x8C63B05Cu);
    }
    if (what != Q_QUEUE && one_in(3))                   /* numbers that lead to the same place twice */
        for (u32 i = 0; i < n; i++) for (u32 j = 0; j < i; j++) if (ent[i] == ent[j]) { put32(LT_QUEUE + 4 * i, number[j]); break; }
    put32(LT_TABLE + 128, what == Q_QUEUE ? n : 1 + below(32)); put32(LT_QUEUE + 128, what == Q_QUEUE ? 0 : n);
    for (u32 i = 0; i < 13; i++) putf(LT_MAT + 4 * i, one_in(6) ? 0.0f : 0.5f + rand_m(0.5f));
    putf(LT_MAT + 48, one_in(10) ? rand_m(100.0f) : (f32)below(21) + (one_in(3) ? 0.5f : 0.0f));
    for (u32 i = 0; i < 16; i++) putf(LT_VIEW + 4 * i, i < 12 ? rand_m(1.0f) : i < 15 ? rand_m(g_scale) : 1.0f);
    if (oddnum && one_in(2)) put32((one_in(2) ? LT_MAT : LT_VIEW) + 4 * below(13), rand_odd());
    put32(LT_UNIT, one_in(3) ? 0 : one_in(2) ? 1 : rnd());
    if (one_in(6)) {                                    /* the kind, or whether it is on, changed since the queue was made */
        const u32 i = below(nrec);
        if (one_in(2)) put32(rec[i] + 0x124, k_kinds[below(what == Q_QUEUE ? 4 : KINDS)]);
        g_cell[C_CHANGED]++;
    }
    const u32 S = 0x00E400u + 4 * below(0x200);
    c.r[15] = 0x8C000000u | S;

    /* a corner; a centre */
    u32 sums = W1 + 4 * below(0x40), normal = W1 + 0x200 + 4 * below(0x40);
    if (one_in(3)) normal = S + 4 * below(16);
    if (one_in(3)) sums = S + 0x100 + 4 * below(16);
    for (u32 i = 0; i < 8; i++) putf(sums + 4 * i, one_in(2) ? 0.0f : rand_m(3.0f));
    f32 v[3], l = 0;
    do { l = 0; for (u32 i = 0; i < 3; i++) { v[i] = rand_m(1.0f); l += v[i] * v[i]; } } while (l < 0.01f);
    if (one_in(3)) for (u32 i = 0; i < 3; i++) { v[i] = (one_in(4) ? 1.0f : -1.0f) * u2f(ld32(rec[ent[0]] + 0x9C + 4 * i)) + rand_m(0.2f); l = 1.0f; }
    for (u32 i = 0; i < 3; i++) putf(normal + 4 * i, one_in(9) ? 0.0f : v[i] / sqrtf(l));
    if (one_in(15)) for (u32 i = 0; i < 3; i++) put32(normal + 4 * i, 0);
    if (oddnum && one_in(3)) put32(normal + 4 * below(3), rand_odd());
    if (oddnum && one_in(3)) put32(sums + 4 * below(8), rand_odd());
    u32 centre = one_in(3) ? S + 4 * below(16) : W1 + 0x400 + 4 * below(0x40);
    for (u32 i = 0; i < 3; i++) putf(centre + 4 * i, one_in(3) ? u2f(ld32(rec[ent[0]] + 0x90 + 4 * i)) + rand_m(g_scale / 8) : rand_m(g_scale));

    /* the rest that may be odd */
    if (odd == 4 && what == Q_CORNER && one_in(2)) {    /* the sums over something that is read or the stack */
        const u32 k = below(3);
        if (k == 0) { sums = normal - 28 + 4 * below(10); must = 0; g_cell[C_SUMSNORMAL]++; }
        if (k == 1) { sums = rec[ent[0]] - 28 + 4 * below(LT_REC / 4 + 7); must = 0; g_cell[C_SUMSREC]++; }
        if (k == 2) { sums = S - 24 - 28 + 4 * below(6 + 7); must = 0; g_cell[C_SUMSSTACK]++; }
    }
    if (odd == 5 && what == Q_DISTANCES) {
        if (one_in(2)) { centre = rec[ent[0]] - 8 + 4 * below(LT_REC / 4 + 2); must = 0; g_cell[C_CENTREREC]++; }
        else { centre = S - 32 - 8 + 4 * below(8 + 2); must = 0; g_cell[C_CENTRESTACK]++; }
    }
    if (odd == 6) { c.fpscr ^= one_in(2) ? FPSCR_SZ : FPSCR_PR; must = 0; g_cell[C_FPSCR]++; }
    if (odd == 7) {
        const u32 k = one_in(2) ? 0 : one_in(2) ? 33 + below(100) : 0u - 1 - below(9);
        put32(what == Q_QUEUE ? LT_TABLE + 128 : LT_QUEUE + 128, k); must = 0; g_cell[C_COUNT]++;
    }
    if (odd == 8 && what != Q_QUEUE && what != Q_CORNER) { put32(LT_QUEUE + 4 * below(n), 32 + (one_in(2) ? below(4) : below(1000))); must = 0; g_cell[C_NUMBER]++; }
    if (odd == 8 && what == Q_QUEUE) { put32(LT_QUEUE + 128, 1 + below(3)); put32(LT_QUEUE, 0); must = 0; g_cell[C_NOTEMPTY]++; }
    if (odd == 9) { c.r[15] = one_in(3) ? 0x0C000000u | S : one_in(2) ? 0x8C000000u | (W1 + 0x700) : 0x8C000000u | S; if (c.r[15] != (0x8C000000u | S) && what != Q_RESET) must = 0; g_cell[C_STACK]++; }
    if (odd == 10 && what == Q_QUEUE) {                 /* lights that are off */
        u32 off = one_in(4) ? ~0u : rnd(), left = 0;
        for (u32 i = 0; i < nrec; i++) { if (off >> i & 1) put32(rec[i] + 0x58, one_in(2) ? 0 : 2 + below(5)); }
        for (u32 i = 0; i < n; i++) left += ld32(rec[ent[i]] + 0x58) == 1;
        if (!left) { must = 0; g_cell[C_ALLOFF]++; } else g_cell[C_SOMEOFF] += left < n;
    }
    if (what == Q_QUEUE && must == 1) {                 /* a light that is on, of a kind that is left to the game */
        for (u32 i = 0; i < n; i++) {
            const u32 kind = ld32(rec[ent[i]] + 0x124);
            if (ld32(rec[ent[i]] + 0x58) == 1 && kind != 0x13 && kind != 0x04 && kind != 0x25 && kind != 0xC8) must = 0;
        }
        g_cell[C_STRANGE] += !must;
    }
    if ((odd == 11 || odd == 12) && must == 1) {        /* a watched line */
        const u32 frame[Q_N] = {12, 0, 92, 32, 32, 24};
        u32 o = 0;
        const u32 k = below(3);
        if (k == 0 && what != Q_CORNER) { o = rec[ent[below(n)]] + 4 * below(LT_REC / 4); g_cell[C_WREC]++; }
        else if (k == 1 && frame[what]) { o = S - 4 - 4 * below(frame[what] / 4); g_cell[C_WSTACK]++; }
        else if (what == Q_QUEUE) { const u32 j = below(3); o = (j == 0 ? RT_OFF(LT_QUEUE) + 4 * below(33) : (j == 1 ? RT_OFF(LT_LIGHT) : RT_OFF(LT_ROUTINE)) + 4 * below(32)); g_cell[C_WWORDS]++; }
        else if (what == Q_RESET) { o = RT_OFF(LT_MAT) + 4 * below(13); g_cell[C_WWORDS]++; }
        else if (what == Q_MATRICES) { o = RT_OFF(LT_WORK) + 4 * below(16); g_cell[C_WWORDS]++; }
        else if (what == Q_CORNER) { o = sums + 4 * below(8); g_cell[C_WSUMS]++; }
        if (o) { watch = o >> 5; g_code_line[watch] = 0xFF; must = 0; }
    }
    put32(LT_SUMS, 0x8C000000u | sums); put32(LT_SUMS + 4, 0x8C000000u | (W1 + 0x600)); put32(LT_SUMS + 8, 0x8C000000u | normal);
    c.r[4] = what == Q_DISTANCES ? 0x8C000000u | centre : c.r[4];
    if (odd == 13 && what == Q_CORNER) { put32(LT_SUMS + (one_in(2) ? 0 : 8), one_in(2) ? 0x04000000u + 4 * below(99) : 0x8C000000u | sums | 1); must = 0; g_cell[C_BADPTR]++; }
    if (odd == 13 && what == Q_DISTANCES) { c.r[4] = one_in(2) ? 0x04000000u + 4 * below(99) : c.r[4] | 2; must = 0; g_cell[C_BADPTR]++; }
    if (what == Q_CORNER) {
        u32 k = 0, seen = 0, kinds = 0;
        while (k < 32 && k < n && ld32(LT_ROUTINE + 4 * k) == LT_MAIN) { if (!(seen >> ent[k] & 1)) kinds++; seen |= 1u << ent[k++]; }
        if (!k) { must = 0; g_cell[C_OTHERFIRST]++; }
        if (must == 0 && (odd == 1 || odd == 3)) { int in = 0; for (u32 i = 0; i < nrec; i++) if (seen >> i & 1) in |= odd == 3 ? !lt_apart(rec[i], LT_REC) : 1; if (!in && k) must = -1; else if (odd == 1 && k) must = -1; }
        g_cell[C_SLOTS] += kinds > LT_SLOTS;
    }
    c.slice_left = 0x3FFFFFFF;
    if (odd == 14) { c.slice_left = (s32)below(1u << (6 + below(9))); if (must == 1) must = -1; g_cell[C_SLICE]++; }

    FLUSH_ZERO(1);
    if (c.fpscr & 1u) fesetround(FE_TOWARDZERO);
    img_take(&g_before, all);
    memset(g_told_of, 0, sizeof g_told_of);
    Sh4 a = c, b = c;
    u32 pa = c.pr;
    s32 cost = 0;
    switch (what) {
    case Q_QUEUE: cost = lt_queue(&a, c.slice_left, &pa); break;
    case Q_RESET: cost = lt_reset(&a, c.slice_left, &pa); break;
    case Q_MATRICES: cost = lt_matrices(&a, c.slice_left, &pa); break;
    case Q_DISTANCES: cost = lt_distances(&a, c.slice_left, &pa); break;
    case Q_MATERIALS: cost = lt_materials(&a, c.slice_left, &pa); break;
    default: cost = lt_corner(&a, c.slice_left, &pa); break;
    }
    if (cost <= 0) {
        if (memcmp(&a, &c, sizeof c)) bad("declined, but the CPU changed");
        else if (!img_same(&g_before, all, where)) bad("declined, but %s", where);
        else if (must == 1) bad("declined, but it is plain (odd %d, %u entries, %u different)", odd, (unsigned)n, (unsigned)different);
        g_cell[C_NO + what]++;
        img_put(&g_before, all);
    } else {
        if (must == 0) bad("answered, but it is one that a native has to leave alone (odd %d)", odd);
        g_cell[C_YES + what]++;
        const int tell = watch != ~0u && g_told_of[watch];
        img_take(&g_after, all);
        img_put(&g_before, all);
        memset(g_told_of, 0, sizeof g_told_of);
        g_count = 0;
        g_dark = g_lit = g_shine = g_powers = g_edges = g_strange = 0;
        memset(g_way, 0, sizeof g_way);
        u32 pb = 0;
        switch (what) {
        case Q_QUEUE: pb = m_queue(&b); break;
        case Q_RESET: pb = m_reset(&b); break;
        case Q_MATRICES: pb = m_matrices(&b); break;
        case Q_DISTANCES: pb = m_distances(&b); break;
        case Q_MATERIALS: pb = m_materials(&b); break;
        default: pb = m_corner(&b); break;
        }
        int ok = 0;
        if (g_strange) bad("a kind of light that the model does not know");
        if (g_count != (u32)cost) bad("%d instructions, the model %u (%u entries, %u different)", (int)cost, (unsigned)g_count, (unsigned)n, (unsigned)different);
        else if (cost > c.slice_left) bad("%d instructions in a slice of %d", (int)cost, (int)c.slice_left);
        else if (pa != pb) bad("left at %08X, not %08X", (unsigned)pa, (unsigned)pb);
        else if (!cpu_same(&a, &b, where)) bad("%s (%u entries, %u different)", where, (unsigned)n, (unsigned)different);
        else if (!img_same(&g_after, all, where)) bad("%s (%u entries, %u different)", where, (unsigned)n, (unsigned)different);
        else ok = 1;
#ifndef LIGHTS_REAL
        if (ok && watch != ~0u && tell != g_told_of[watch]) bad("the write to a watched line was %s", tell ? "told, but there was none" : "not told");
#else
        img_put(&g_before, all);
        Sh4 d = c;
        d.pc = k_pc[what];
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
        g_cell[C_PART] += pa == LT_CORNER_LOOP;
        for (u32 i = 0; i < 10; i++) g_cell[C_WAY0 + i] += g_way[i];
        g_cell[C_DARK] += g_dark; g_cell[C_LIT] += g_lit; g_cell[C_SHINE] += g_shine; g_cell[C_POWER] += g_powers;
        for (u32 i = 0; i < 3; i++) g_cell[C_EDGE + i] += g_edges >> i & 1u;
        if (what == Q_QUEUE) for (u32 i = 0; i < n; i++) for (u32 k = 0; k < 4; k++) g_cell[C_KIND0 + k] += ld32(rec[ent[i]] + 0x124) == k_kinds[k];
        if (what == Q_MATERIALS) { const u32 w = ld32(rec[ent[0]] + 0x88); g_cell[C_POW0 + (w < 17 ? w : 17)]++; }
        img_put(&g_before, all);
    }
    fesetround(FE_TONEAREST);
    FLUSH_ZERO(0);
    if (watch != ~0u) g_code_line[watch] = 0;
}

int main(int argc, char **argv) {
    const u32 cases = argc > 1 ? (u32)strtoul(argv[1], NULL, 0) : 20000;
    const u32 seed = argc > 2 ? (u32)strtoul(argv[2], NULL, 0) : 20261226u;
    g_plant = argc > 3 ? atoi(argv[3]) : 0;
    g_x = 0x9E3779B97F4A7C15ull ^ ((u64)seed << 20 | seed);
#ifdef LIGHTS_REAL
    if (!mem_init()) { printf("lights: FAIL (mem_init)\n"); return 1; }
    sh4_init_tables();
    FILE *f = argc > 4 ? fopen(argv[4], "rb") : NULL;
    if (!f || fread(g_ram_arr, 1, RAM_SIZE, f) != RAM_SIZE) { printf("lights: FAIL (no 16 MB main-RAM dump)\n"); return 1; }
    fclose(f);
#endif
    Img *const im[] = {&g_before, &g_after};
    for (u32 i = 0; i < 2; i++)
        if (!(im[i]->ram = (u8 *)malloc(RAM_SIZE))) { printf("lights: FAIL (out of memory)\n"); return 1; }
    u32 size = 0;
    for (u32 i = 0; i < NREG; i++) {
        size += k_reg[i].hi - k_reg[i].lo;
        for (u32 o = k_reg[i].lo; o < k_reg[i].hi; o++) g_ram_arr[o] = (u8)rnd();
    }
    if (size > sizeof g_before.part) { printf("lights: FAIL (the regions are larger than their copy)\n"); return 1; }
    for (u32 i = 0; i < cases; i++) one_case();
    if (g_plant) {
        printf("lights: %s planted fault %d: %u mismatches in %u cases\n", g_bad ? "OK" : "FAIL", g_plant, (unsigned)g_bad, (unsigned)cases);
        return !g_bad;
    }
    int empty = 0;
    printf("cells:");
    for (u32 i = 0; i < NCELL; i++) {
        if (i == C_SLICEIN || i == C_KINDS || i == C_POWS) continue;
        if (i < C_NO) printf(" %s answered", k_what[i]);
        else if (i < C_ONE) printf(" %s declined", k_what[i - C_NO]);
        else if (i < C_WAY0) printf(" %s", k_cell[i - C_ONE]);
        else if (i <= C_WAY9) printf(" way %u", (unsigned)(i - C_WAY0));
        else if (i < C_KIND0) {
            static const char *const s[] = {"dark", "lit", "shining", "with a power", "power -1", "power 80000000", "power 7FFFFFFF"};
            printf(" %s", s[i - C_DARK]);
        }
        else if (i < C_POW0) printf(" kind %02X", k_kinds[i - C_KIND0]);
        else printf(" power %u", (unsigned)(i - C_POW0));
        printf(" %llu;", (unsigned long long)g_cell[i]);
        empty += !g_cell[i];
    }
    printf("\n");
    if (empty) printf("%d kinds of case never met\n", empty);
    printf("lights: %s %u forged cases (seed %u), %u mismatches%s\n", g_bad || empty ? "FAIL" : "OK", (unsigned)cases, (unsigned)seed, (unsigned)g_bad,
#ifdef LIGHTS_REAL
           ", against the interpreter on the game's code too"
#else
           ""
#endif
           );
    return g_bad || empty ? 1 : 0;
}

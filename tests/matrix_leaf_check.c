/* The forged test of the matrix library's lean forms (host only, no game data; source/core/natives/matrix_leaf.c): each
 * case is a constructed state; the lean form runs on it, then matrix_native.c's own block (the mx_ function) on the same
 * state, and everything is compared: the whole CPU (registers, both float banks, SR, FPUL, the slice, the store and
 * instruction counts, PC), the RAM the cases use (all 16 MB in every 4096th case), the watched-code flags, and which
 * return or interpreter step followed. Whether the lean form has to answer the call itself or to hand it over is worked
 * out by the test from the state, and compared too. The mx_ blocks themselves are checked against the game's code by
 * the gates native-exits and native-selftest (tools/gates.sh).
 *
 * The called form for the whole functions (matrix_called.c, the same text compiled once more: tests/matrix_called_part.c) runs
 * on the same state and is compared with the mx_ block as well: it gives back the slice that the block leaves, writes the same
 * but for PC and the slice, and calls nobody; or it refuses, exactly when the lean form has to, and has written nothing. The
 * three scalar helpers have a called form and no lean one: a loop of their own.
 *
 * The cases: the 15 routines, and the push called by the sphere query's loop and by the search along a line. Floats of every kind (zeros of both signs,
 * denormals, numbers near the smallest and the largest, infinities, quiet and signalling NaNs; most cases without the last
 * two), both rounding modes, flush to zero as the emulation has it. Pointers anywhere in a small area, at the end of RAM,
 * in the words of the matrix stack, over each other by any number of words; not aligned, in another mirror, outside RAM;
 * one in five named 0x0Cxxxxxx, which five of the routines answer when the key has the bit ML_LOW, and hand over without it.
 * The stack full, empty, its depth negative, its slot over its own pointer and depth, not on a 32-byte line. Watched
 * lines under what is written and under what is only read. The slice one short, exact, long, negative. PR and SZ set. The
 * matrix in memory (r4 not 0), the vector's flag set. An interrupt pending, the return linked or not.
 *
 * Where the switch mixer is built (core/keymix.h) one case in three enters by the door that a mixed run has in the
 * lookup's place, with only the routine's bit of the key set, and one with only that bit clear: then the door has to lead
 * to matrix_native.c's own block.
 *
 *   clang -O2 -std=gnu11 -w -ffp-contract=off -Isource -DSA_FAST_UNTIMED -DSA_FAST_SLICES -DSA_FAST_LINKS
 *         -DSA_FAST_CLINKS tests/matrix_leaf_check.c tests/matrix_called_part.c -o build/tests/matrix_leaf.exe
 *   build/tests/matrix_leaf.exe CASES [SEED] [PLANT]
 *
 * PLANT k builds in a planted fault (ML_PLANT in matrix_leaf.c). Tests left out of the gate: 1 the slice, 2 the FPU mode,
 * 3 the flags of all but the first written line, 4 the flag of the depth's line, 5 the alignment, 6 the second pointer, 7
 * the slot's 32-byte alignment, 8 the pop's empty stack. Words: 9 the push's second copy missing, 10 the stack pointer
 * not moved, 11 one scratch register missing, 12 the load's second half read before the first is written. Floats: 13 the
 * products with 0 left out, 14 minus sine as 0 - s. Counts: 15 one instruction too few, 16 no store, 17 T not set. Data named
 * 0x0Cxxxxxx: 18 answered although the key has no ML_LOW, 19 any other mirror taken too. The run
 * must then find mismatches: that is its OK. Last line: "matrix_leaf: OK ..." (exit 0) or "matrix_leaf: FAIL ..." (exit
 * 1). With no plant every routine must have been met both answered and handed over, for every reason it has. */
int g_plant;
#define ML_PLANT(k) (g_plant == (k))
#include "core/natives/matrix_native.c"

/* a call the lean form hands over arrives here first */
static unsigned g_over;
#define T_OVER(f) static void t_##f(Sh4 *restrict c) { g_over++; f(c); }
T_OVER(mx_push) T_OVER(mx_pop) T_OVER(mx_calc_point) T_OVER(mx_calc_vec) T_OVER(mx_rot_y) T_OVER(mx_rot_x) T_OVER(mx_rot_z)
T_OVER(mx_rot_zxy) T_OVER(mx_normalize) T_OVER(mx_length) T_OVER(mx_translate) T_OVER(mx_translate_v) T_OVER(mx_scale)
T_OVER(mx_get) T_OVER(mx_load)
#define mx_push t_mx_push
#define mx_pop t_mx_pop
#define mx_calc_point t_mx_calc_point
#define mx_calc_vec t_mx_calc_vec
#define mx_rot_y t_mx_rot_y
#define mx_rot_x t_mx_rot_x
#define mx_rot_z t_mx_rot_z
#define mx_rot_zxy t_mx_rot_zxy
#define mx_normalize t_mx_normalize
#define mx_length t_mx_length
#define mx_translate t_mx_translate
#define mx_translate_v t_mx_translate_v
#define mx_scale t_mx_scale
#define mx_get t_mx_get
#define mx_load t_mx_load
#include "core/natives/matrix_leaf.c"
#undef mx_push
#undef mx_pop
#undef mx_calc_point
#undef mx_calc_vec
#undef mx_rot_y
#undef mx_rot_x
#undef mx_rot_z
#undef mx_rot_zxy
#undef mx_normalize
#undef mx_length
#undef mx_translate
#undef mx_translate_v
#undef mx_scale
#undef mx_get
#undef mx_load
#include <stdio.h>
#include <stdlib.h>
#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64)
#include <xmmintrin.h>
#define SETCSR(x) _mm_setcsr(x)
#else
#define SETCSR(x) ((void)(x))   /* not x86: every case runs in the build's FPU mode */
#endif

/* ---- what the two files need of the rest ---- */
_Alignas(64) u8 g_ram_arr[RAM_SIZE + RAM_PAD];
u8 g_code_line[RAM_SIZE >> 5];
u32 g_fsca_sin[0x4001];
Sh4 g_cpu;
OpFn g_ops[65536];
int g_native_enabled = 1, g_fast = 1;
u64 g_rl_hits[3];
int (*g_rl_hook)(Sh4 *c, const struct Sh4RetLink *e);
RecompFront g_recomp_front[1 << RECOMP_FRONT_BITS];
static unsigned long g_doors, g_nodoor;         /* cases entered by a door (a mixed run), and doors that were missing */
static unsigned g_miss, g_hit, g_step, g_tri;   /* returns without a link, returns to a linked block, interpreter steps */
static int g_tri_yes;                           /* trifar_step's answer */
static unsigned g_long;                         /* calls of longline */
void recomp_rl_miss_k2(Sh4 *c) { (void)c; g_miss++; }
static void block_hit(Sh4 *restrict c) { g_hit++; c->r[7] ^= 0x5A5A5A5Au; }
const RecompFront *recomp_lookup_fit(u32 pc, s32 budget) { (void)pc; (void)budget; g_miss += 0x10000; return NULL; }
int recomp_code_ok(u32 lo, u32 bytes, u32 hash, u32 *epoch, u8 *ok) { (void)lo; (void)bytes; (void)hash; (void)epoch; (void)ok; return 1; }
u16 mem_read16_slow(u32 a) { (void)a; return 0; }     /* (the code word at PC: every one steps the same way) */
int trifar_code_ok(void) { return 1; }
int trifar_step(Sh4 *c) { (void)c; g_tri++; return g_tri_yes; }
void longline(Sh4 *c) { g_long++; c->fr[12] ^= 0x00200000u; }     /* (it goes on along the line, then the push runs) */
/* the work of a step that is not drawn (hidden.h) stays out of these calls: the gate `hidden` has it */
HidPlace g_hid_place[256];
int g_hidden_plant;
int hidden_code_ok(void) { return 0; }
int hidden_step(Sh4 *c) { (void)c; return 0; }
int hidden_inverse(Sh4 *c) { (void)c; return 0; }
int hidden_again(Sh4 *c) { (void)c; return 0; }
static void op_step(Sh4 *c, u16 op) { (void)op; g_step++; c->r[0] ^= 0x11111111u; }

/* ---- random ---- */
static u64 g_x;
static u32 rnd(void) { g_x ^= g_x << 13; g_x ^= g_x >> 7; g_x ^= g_x << 17; return (u32)(g_x >> 16); }
static u32 rn(u32 n) { return (u32)(((u64)rnd() * n) >> 32); }
static int one_in(u32 n) { return rn(n) == 0; }

static int g_odd;       /* this case has infinities and NaNs */
static u32 g_zeros;     /* of 16 floats so many are 0 */
static u32 rfl(void) {
    const u32 s = rnd() & 0x80000000u, m = rnd() & 0x7FFFFFu;
    if (rn(16) < g_zeros) return s;
    switch (rn(20)) {
    case 0: return s;
    case 1: return s | 0x3F800000u;
    case 2: return s | m >> rn(23);                         /* denormal */
    case 3: return s | (1 + rn(24)) << 23 | m;              /* its products are too small */
    case 4: return s | (56 + rn(16)) << 23 | m;             /* their products are near the smallest */
    case 5: return s | (190 + rn(64)) << 23 | m;            /* large, their products too large */
    case 6: if (g_odd) return s | 0x7F800000u; break;
    case 7: if (g_odd) return s | 0x7F800000u | (m | 1u); break;
    }
    return s | (110 + rn(32)) << 23 | m;
}

/* ---- the RAM the cases use ---- */
#define A0 0x00A00000u          /* an area for vectors, matrices and the stack */
#define A1 0x00A00800u
#define K0 0x0088F400u          /* the matrix stack's words and the vector's flag */
#define K1 0x00890000u
#define T0 0x00FDFE00u          /* the last slot the forms take */
#define T1 0x00FE0200u
#define E0 0x00FEFF80u          /* the last pointer */
#define E1 0x00FF00C0u
#define Z0 0x00FFFF00u          /* the end of RAM */
#define Z1 RAM_SIZE
static const struct { u32 lo, hi; } k_reg[] = {{A0, A1}, {K0, K1}, {T0, T1}, {E0, E1}, {Z0, Z1}};
#define NREG (sizeof k_reg / sizeof k_reg[0])
static u8 *g_before, *g_lean;
static u8 g_lines[RAM_SIZE >> 5];
static void ram_copy(u8 *to, const u8 *from, int all) {
    if (all) { memcpy(to, from, RAM_SIZE); return; }
    for (u32 i = 0; i < NREG; i++) memcpy(to + k_reg[i].lo, from + k_reg[i].lo, k_reg[i].hi - k_reg[i].lo);
}
static u32 ram_diff(const u8 *a, const u8 *b, int all) {    /* the first differing offset, ~0 none */
    for (u32 i = 0; i < NREG; i++) {
        const u32 lo = all ? 0 : k_reg[i].lo, hi = all ? RAM_SIZE : k_reg[i].hi;
        if (!memcmp(a + lo, b + lo, hi - lo)) continue;
        for (u32 o = lo; o < hi; o++) if (a[o] != b[o]) return o;
    }
    return ~0u;
}
static int lines_diff(int save) {   /* the areas' watched-code flags: saved, or compared with what was saved */
    int d = 0;
    for (u32 i = 0; i < NREG; i++) {
        const u32 lo = k_reg[i].lo >> 5, n = (k_reg[i].hi - k_reg[i].lo) >> 5;
        if (save) memcpy(g_lines + lo, g_code_line + lo, n);
        else d |= memcmp(g_lines + lo, g_code_line + lo, n) != 0;
    }
    return d;
}
static u32 gr(u32 o) { u32 v; memcpy(&v, g_ram_arr + o, 4); return v; }
static void gw(u32 o, u32 v) { memcpy(g_ram_arr + o, &v, 4); }
static void fill(u32 o, u32 words) { for (u32 i = 0; i < words; i++) if (o + 4 * i + 4 <= RAM_SIZE) gw(o + 4 * i, rfl()); }

/* a pointer to `bytes` bytes: mostly a plain one; `near`: another one of this case, to overlap it */
static u32 ptr(u32 bytes, u32 near) {
    u32 o;
    switch (rn(12)) {   /* (3 bytes further on it still lies in the area, or ends with RAM) */
    case 0: o = K0 + 4 * rn((K1 - K0 - bytes) / 4); break;
    case 1: o = E0 + 4 * rn((E1 - E0 - bytes) / 4); break;
    case 2: o = Z1 - bytes - 4 * rn((Z1 - Z0 - bytes) / 4 + 1); break;
    default: o = A0 + 4 * rn((A1 - A0 - bytes) / 4); break;
    }
    if (near && one_in(3)) {
        const u32 p = (near & (RAM_SIZE - 4)) + 4 * rn(33) - 64;
        for (u32 i = 0; i < NREG; i++) if (p >= k_reg[i].lo && p + bytes + 4 <= k_reg[i].hi) o = p;
    }
    fill(o, bytes / 4);
    if (one_in(12)) return 0x8C000000u + (o & ~3u) + 1 + rn(3);
    if ((!g_plant || g_plant == 19) && one_in(12)) {   /* (a planted fault must not write outside the array) */
        static const u32 k_other[] = {0x0C000000u, 0xAC000000u, 0x8D000000u, 0x8E000000u, 0x8B000000u, 0xA5000000u, 0x00000000u, 0xFF000000u};
        return k_other[rn(8)] + o;
    }
    if ((!g_plant || g_plant >= 18) && one_in(5)) return 0x0C000000u + o;
    return 0x8C000000u + o;
}

/* ---- the routines ---- */
enum { PUSH, PUSHFAR, POP, POINT, VEC, NORM, LEN, TRANS, TRANSV, SCALE, ROTX, ROTY, ROTZ, ZXY, GET, LOAD, NR };
static const struct { const char *name; RecompFn mx, ml; u32 pc; int n; } k_r[NR] = {
    {"push", mx_push, ml_push, 0x8C639BB0u, 44}, {"push from the loop", mx_push_far, ml_push_far, 0x8C639BB0u, 44},
    {"pop", mx_pop, ml_pop, 0x8C639AD8u, 26}, {"point", mx_calc_point, ml_calc_point, 0x8C638E0Cu, 12},
    {"vector", mx_calc_vec, ml_calc_vec, 0x8C638E68u, 18}, {"normalise", mx_normalize, ml_normalize, 0x8C63A88Cu, 16},
    {"length", mx_length, ml_length, 0x8C63A69Cu, 8}, {"translate", mx_translate, ml_translate, 0x8C63A7B8u, 9},
    {"translate by a vector", mx_translate_v, ml_translate_v, 0x8C63A744u, 12}, {"scale", mx_scale, ml_scale, 0x8C63A5DCu, 35},
    {"rotate X", mx_rot_x, ml_rot_x, 0x8C639E08u, 21}, {"rotate Y", mx_rot_y, ml_rot_y, 0x8C639E9Cu, 22},
    {"rotate Z", mx_rot_z, ml_rot_z, 0x8C63A10Cu, 23}, {"rotate ZXY", mx_rot_zxy, ml_rot_zxy, 0x8C639C34u, 67},
    {"store", mx_get, ml_get, 0x8C638ED4u, 22}, {"load", mx_load, ml_load, 0x8C63A6B0u, 37}};

/* why a call is handed over: bits, all that hold */
enum { W_SLICE = 1, W_MODE = 2, W_PTR = 4, W_LINE = 8, W_ASK = 16 };
static int far(u32 a) { return (a & 3) || a < 0x8C000000u || a > 0x8CFF0000u; }
/* a pointer of the five routines that take either name; g_low: a call with such a pointer */
static int g_low;
static int far2(u32 a) {
    if (a >> 24 != 0x0Cu) return far(a);
    g_low = 1;
    return !(g_mx_leaf & ML_LOW) || far(a | 0x80000000u);
}
static int lines4(u32 a) {
    const u32 l = (a & (RAM_SIZE - 1)) >> 5;
    return (g_code_line[l] | g_code_line[l + 1] | g_code_line[l + 2] | g_code_line[l + 3]) != 0;
}
#define SP_O (MX_SP & (RAM_SIZE - 1))
#define DEPTH_O (MX_DEPTH & (RAM_SIZE - 1))
#define MAX_O (MX_MAX & (RAM_SIZE - 1))
#define FLAG_O 0x0088FFB0u
static unsigned reasons(int k, const Sh4 *c) {
    const u32 *const r = c->r;
    unsigned w = 0;
    int n = k_r[k].n;
    u32 a;
    if (c->fpscr & (FPSCR_PR | FPSCR_SZ)) w |= W_MODE;
    switch (k) {
    case PUSH: case PUSHFAR:
        a = gr(SP_O);
        if (r[4]) { n = 40; if (far(r[4])) w |= W_PTR; }
        if ((s32)gr(DEPTH_O) >= (s32)gr(MAX_O)) w |= W_ASK;
        if ((a & 31) || a < 0x8C000000u || a > 0x8CFE0000u) w |= W_PTR;
        else if (lines4(a)) w |= W_LINE;
        if (g_code_line[SP_O >> 5] || g_code_line[DEPTH_O >> 5]) w |= W_LINE;
        break;
    case POP:
        a = gr(SP_O) - (r[4] << 6);
        if (gr(DEPTH_O) == r[4]) w |= W_ASK;
        if ((a & 31) || a < 0x8C000000u || a >= 0x8CFE0000u) w |= W_PTR;
        if (g_code_line[SP_O >> 5] || g_code_line[DEPTH_O >> 5]) w |= W_LINE;
        break;
    case POINT: case VEC:
        a = r[5];
        if (k == POINT && a >> 24 == 0x0Cu) a |= 0x80000000u;
        if (far2(a) | far2(r[6])) w |= W_PTR;
        else if (lines4(r[6])) w |= W_LINE;
        if (r[4] || (k == VEC && gr(FLAG_O))) w |= W_ASK;
        break;
    case NORM: case GET:
        if (k == GET ? far2(r[4]) : far(r[4])) w |= W_PTR;
        else if (lines4(r[4])) w |= W_LINE;
        break;
    case LEN: if (far(r[4])) w |= W_PTR; break;
    case TRANSV: if (far2(r[5])) w |= W_PTR; if (r[4]) w |= W_ASK; break;
    case LOAD:
        if (!r[4]) w |= W_ASK;
        else if (far2(r[4])) w |= W_PTR;
        else if (lines4(r[4])) w |= W_LINE;
        if (far2(r[5])) w |= W_PTR;
        break;
    default: if (r[4]) w |= W_ASK; break;
    }
    if (c->slice_left < n) w |= W_SLICE;
    return w;
}
static const unsigned k_can[NR] = { /* the reasons each routine has */
    [PUSH] = 31, [PUSHFAR] = 31, [POP] = 31, [POINT] = 31, [VEC] = 31, [NORM] = 15, [LEN] = 7, [TRANS] = 19, [TRANSV] = 23, [SCALE] = 19,
    [ROTX] = 19, [ROTY] = 19, [ROTZ] = 19, [ZXY] = 19, [GET] = 15, [LOAD] = 31};

static u32 angle(void) {
    switch (rn(4)) {
    case 0: return rnd();
    case 1: return (rnd() & 0xFFFF0000u) | rn(4) << 14;                         /* a quarter turn */
    case 2: return (rnd() & 0xFFFF0000u) | ((rn(4) << 14) + rn(5) - 2);
    default: return rn(0x10000);
    }
}

static void make(int k, Sh4 *c) {
    u32 *const r = c->r;
    memset(c, 0, sizeof *c);
    g_odd = one_in(4);
    g_zeros = one_in(3) ? rn(16) : 0;
    for (int i = 0; i < 16; i++) { r[i] = rnd(); c->fr[i] = rfl(); c->xf[i] = rfl(); }
    c->sr = rnd() & 0x700083F3u;
    c->pc = k_r[k].pc;
    c->pr = 0x8C010000u + 2 * rn(0x8000);
    if (k == PUSHFAR && one_in(2)) c->pr = one_in(3) ? LONGLINE_PUSH_RET : TRIFAR_PUSH_RET;
    c->gbr = rnd(); c->mach = rnd(); c->macl = rnd(); c->fpul = rnd();
    c->mem_stores = rnd(); c->native_insns = rnd(); c->code_gen = rnd() & 0xFFFF;
    c->rl_need = 64;
    c->irq_dirty = one_in(32);
    for (int i = 0; i < 32; i++) c->rl[i].pc = 1;
    if (one_in(2)) { struct Sh4RetLink *e = &c->rl[(c->pr >> 1) & 31u]; e->pc = c->pr; e->fn = block_hit; }
    g_tri_yes = one_in(2);
    int n = k_r[k].n;
    const int matrix_in_ram = one_in(12);
    r[4] = 0;
    switch (k) {
    case PUSH: case PUSHFAR: case POP: {
        u32 slot = one_in(4) ? K0 + 32 * rn((K1 - K0 - 256) / 32) : one_in(8) ? T0 + 32 * rn((T1 - T0 - 160) / 32) : A0 + 32 * rn((A1 - A0 - 512) / 32);
        slot += 0x8C000000u;
        const u32 max = one_in(16) ? rnd() : 32;
        const u32 depth = one_in(16) ? max + rn(3) - 1 : one_in(16) ? rnd() : 1 + rn(20);
        fill(slot & (RAM_SIZE - 1), 32);
        if (one_in(16)) slot += 4 * (1 + rn(7));
        if (one_in(24)) slot += 1 + rn(3);
        if (!g_plant && one_in(24)) slot ^= one_in(2) ? 0x20000000u : 0x80000000u;
        if (k == POP) {
            const u32 up = one_in(8) ? rn(5) : 1;
            r[4] = one_in(12) ? depth : up;
            if (r[4] > 64) r[4] = up;   /* (the slot stays in the areas) */
            gw(SP_O, slot + (r[4] << 6));
        } else {
            if (one_in(3)) { r[4] = ptr(64, slot); n = 40; }
            gw(SP_O, slot);
        }
        gw(MAX_O, max);
        gw(DEPTH_O, depth);
        break;
    }
    case POINT: case VEC:
        r[5] = ptr(12, 0);
        r[6] = ptr(12, r[5]);
        if (matrix_in_ram) { r[4] = ptr(64, r[6]); n = 48; }
        gw(FLAG_O, one_in(16) ? rfl() : 0);
        break;
    case NORM: case LEN: r[4] = ptr(12, 0); break;
    case TRANSV: r[5] = ptr(12, 0); if (matrix_in_ram) r[4] = ptr(64, r[5]); break;
    case GET: r[4] = ptr(64, 0); break;
    case LOAD: r[5] = ptr(64, 0); r[4] = matrix_in_ram && g_plant != 6 ? 0 : ptr(64, r[5]); break;
    case ROTX: case ROTY: case ROTZ: r[5] = angle(); if (matrix_in_ram) r[4] = ptr(64, 0); break;
    case ZXY:
        for (int i = 5; i < 8; i++) r[i] = one_in(3) ? 0 : angle();
        if (matrix_in_ram) r[4] = ptr(64, 0);
        n = one_in(2) ? 67 : 4 + (r[7] ? 22 : 3) + (r[6] ? 21 : 3) + (r[5] ? 20 : 3);
        break;
    default: if (matrix_in_ram) r[4] = ptr(64, 0); break;
    }
    c->slice_left = one_in(8) ? n - 1 : one_in(8) ? n : one_in(16) ? n - 1 - (s32)rn(80) : one_in(64) ? (s32)(rnd() | 0x80000000u) : n + 64 + (s32)rn(3000);
}

#if KEYMIX_BUILT
static u32 g_mixed;
u32 keymix_mask(void) { return g_mixed; }
#endif
/* how case `id` is entered: the lean form itself (0), its door with the routine's bit set (1), with it clear (2) */
static RecompFn entry(int k, u32 id, int *way) {
    const int low = one_in(4) ? 0 : ML_LOW;
    *way = 0;
    g_fast = 1;
#if KEYMIX_BUILT
    *way = (int)(id / NR % 3u);
    if (*way) {
        static int bit[NR];     /* the routine's bit: the one that alone makes the plain lookup give its lean form */
        RecompFront fe = {0};
        g_mixed = 0;
        g_fast = k != PUSH;
        for (int b = 1; !bit[k] && b <= ML_BUILT; b <<= 1)
            if (g_mx_leaf = b, matrix_native_lookup(k_r[k].pc, &fe) && fe.fn == k_r[k].ml) bit[k] = b;
        g_mixed = 1;
        g_mx_leaf = *way == 1 ? bit[k] | low : ML_BUILT & ~bit[k];
        if (matrix_native_lookup(k_r[k].pc, &fe) && fe.fn != k_r[k].ml && fe.fn != k_r[k].mx) { g_doors++; return fe.fn; }
        g_nodoor++;
        *way = 0;
    }
#endif
    g_mx_leaf = (ML_BUILT & ~ML_LOW) | low;     /* (a form reads no other bit) */
    return k_r[k].ml;
}

static void on_fpu(int rz) { SETCSR(0x1F80u | 0x8040u | (rz ? 0x6000u : 0)); }

static unsigned long g_bad, g_ans[NR], g_why[NR][5], g_named[NR][2];     /* the last: calls with data named 0x0Cxxxxxx, handed over and answered */

/* ---- the called forms ---- */
static const WholeCalled k_mc[NR] = {
    [PUSH] = mc_push, [PUSHFAR] = mc_push_far, [POP] = mc_pop, [POINT] = mc_calc_point, [VEC] = mc_calc_vec, [NORM] = mc_normalize,
    [LEN] = mc_length, [TRANS] = mc_translate, [TRANSV] = mc_translate_v, [SCALE] = mc_scale, [ROTX] = mc_rot_x, [ROTY] = mc_rot_y,
    [ROTZ] = mc_rot_z, [ZXY] = mc_rot_zxy, [GET] = mc_get, [LOAD] = mc_load};
static unsigned long g_cbad, g_cans, g_cref, g_cstep;   /* cases that differ, answered, refused, steps of the loop's push */

/* The called form `call` on `start`, RAM as in g_before; done and `ram`: what the block left. want: 0 an answer, 1 a refusal, 2 the
 * loop's step. NULL, or what differs. */
static const char *called(WholeCalled call, const Sh4 *start, const Sh4 *done, const u8 *ram, int want, int rz, int all, unsigned hits) {
    static Sh4 d, e;
    ram_copy(g_ram_arr, g_before, all);
    d = *start;
    g_over = g_miss = g_hit = g_step = 0;
    on_fpu(rz);
    const s32 v = call(&d, start->slice_left);
    on_fpu(0);
    e = want == 1 ? *start : *done;
    if (want == 1 && call == mc_push_far && start->pr == LONGLINE_PUSH_RET) longline(&e);   /* it went on along the line first: the same call, for a later point */
    if (want == 0) {            /* a called form writes neither, and no block ran behind it */
        e.pc = start->pc;
        e.slice_left = start->slice_left;
        if (hits) e.r[7] ^= 0x5A5A5A5Au;
    }
    if (g_over || g_miss || g_hit || g_step) return "somebody called";
    if (v != (want == 0 ? done->slice_left : want == 1 ? WHOLE_REFUSED : WHOLE_LEFT)) return "what it gives back";
    if (memcmp(&d, &e, sizeof d)) return "the CPU";
    if (ram_diff(want == 1 ? g_before : ram, g_ram_arr, all) != ~0u) return "RAM";
    if (lines_diff(0)) return "the watched lines";
    if (want == 0) g_cans++; else if (want == 1) g_cref++; else g_cstep++;
    return NULL;
}

static void one(int k, u32 id, int all) {
    static Sh4 a, b, start;
    int rz = 1;
    make(k, &start);
    if (one_in(4)) rz = 0;
    start.fpscr = 0x00040000u | (u32)rz | (one_in(4) ? FPSCR_FR : 0) | (one_in(16) ? FPSCR_PR : 0) | (one_in(16) ? FPSCR_SZ : 0);
    /* watched lines: under and after what the case may write, or somewhere */
    u32 lit[3], nl = 0;
    if (one_in(4)) {
        const u32 w = k == POINT || k == VEC ? start.r[6] : k <= POP ? gr(SP_O) : start.r[4];
        lit[nl++] = one_in(4) ? k_reg[rn(NREG)].lo + rn(256) : (w & (RAM_SIZE - 1)) + 32 * rn(6);
        if (one_in(8)) lit[nl++] = one_in(2) ? DEPTH_O : SP_O;
        if (one_in(8)) lit[nl++] = start.r[5] & (RAM_SIZE - 1);
        for (u32 i = 0; i < nl; i++) { lit[i] = lit[i] >> 5 & ((RAM_SIZE >> 5) - 1); g_code_line[lit[i]] = (u8)(1u << rn(8)); }
    }
    int way;
    const RecompFn first = entry(k, id, &way);  /* (it sets the key) */
    g_low = 0;
    const unsigned why = reasons(k, &start);
    const int loop = k == PUSHFAR && start.pr == TRIFAR_PUSH_RET;
    if (g_low && way != 2) g_named[k][!why]++;
    ram_copy(g_before, g_ram_arr, all);

    a = start;
    g_over = g_miss = g_hit = g_step = g_tri = g_long = 0;
    on_fpu(rz);
    first(&a);
    on_fpu(0);
    const unsigned over = g_over, la = g_miss ^ g_hit << 8 ^ g_step << 16 ^ g_tri << 24 ^ g_long << 28;
    lines_diff(1);
    ram_copy(g_lean, g_ram_arr, all);

    ram_copy(g_ram_arr, g_before, all);
    b = start;
    g_miss = g_hit = g_step = g_tri = g_long = 0;
    on_fpu(rz);
    k_r[k].mx(&b);
    on_fpu(0);
    const unsigned lb = g_miss ^ g_hit << 8 ^ g_step << 16 ^ g_tri << 24 ^ g_long << 28;

    const char *what = NULL;
    u32 at = 0;
    if (memcmp(&a, &b, sizeof a)) {
        what = "the CPU";
        for (at = 0; ((const u8 *)&a)[at] == ((const u8 *)&b)[at]; at++) ;
        at &= ~3u;
    } else if ((at = ram_diff(g_lean, g_ram_arr, all)) != ~0u) what = "RAM";
    else if (lines_diff(0)) what = "the watched lines";
    else if (la != lb) what = "what followed";
    else if (way != 2 && !(loop && (g_tri_yes || (why & W_MODE))) && over != (why != 0)) what = over ? "handed over, but it need not be" : "answered, but it must not be";
    if (what && g_bad++ < 6 && !g_plant)
        printf("  %s, case %u: %s differs at %X (reasons %X, slice %d, rz %d)\n", k_r[k].name, id, what, at, why, start.slice_left, rz);
    ram_copy(g_lean, g_ram_arr, all);   /* what the block left */
    const int step = loop && g_tri_yes && !(why & W_MODE) && start.slice_left >= 1;
    what = called(k_mc[k], &start, &b, g_lean, step ? 2 : why ? 1 : 0, rz, all, lb >> 8 & 0xFFu);
    if (what && g_cbad++ < 6 && !g_plant)
        printf("  %s, called, case %u: %s differs (reasons %X, slice %d, rz %d)\n", k_r[k].name, id, what, why, start.slice_left, rz);
    if (!why && way != 2) g_ans[k]++;
    for (int i = 0; i < 5; i++) if (why == 1u << i && way != 2) g_why[k][i]++;
    for (u32 i = 0; i < nl; i++) g_code_line[lit[i]] = 0;
}

/* the scalar helpers: the signed root, sine and cosine, the cosine */
static void scalar(int k, u32 id) {
    static const struct { const char *name; RecompFn mx; WholeCalled mc; int n; } k_s[3] = {
        {"signed root", mx_ssqrt, mc_ssqrt, 8}, {"sine and cosine", mx_sincos, mc_sincos, 4}, {"cosine", mx_cos, mc_cos, 5}};
    static Sh4 b, start;
    const int rz = !one_in(4);
    make(TRANS, &start);
    start.r[4] = angle();
    start.slice_left = one_in(4) ? k_s[k].n - (int)rn(9) : k_s[k].n + (s32)rn(3000);
    start.fpscr = 0x00040000u | (u32)rz | (one_in(8) ? FPSCR_PR : 0) | (one_in(8) ? FPSCR_SZ : 0);
    const int refuse = (start.fpscr & (FPSCR_PR | FPSCR_SZ)) || start.slice_left < k_s[k].n;
    ram_copy(g_before, g_ram_arr, 0);
    lines_diff(1);
    b = start;
    g_miss = g_hit = g_step = 0;
    on_fpu(rz);
    k_s[k].mx(&b);
    on_fpu(0);
    const unsigned hits = g_hit;
    const char *const what = refuse != (g_step != 0) ? "the block's answer" : called(k_s[k].mc, &start, &b, g_before, refuse, rz, 0, hits);
    if (what && g_cbad++ < 6 && !g_plant) printf("  %s, called, case %u: %s differs (slice %d, rz %d)\n", k_s[k].name, id, what, start.slice_left, rz);
}

/* the table of the called forms: every function that the lookup can give out, in every state of the key and with the doors */
static int table_check(void) {
    int bad = 0;
    for (u32 i = 0; i < MX_N; i++)
        for (int m = 0; m <= ML_BUILT; m++)
            for (int fast = 0; fast < 2; fast++)
                for (int mix = 0; mix < 1 + KEYMIX_BUILT; mix++) {
                    RecompFront fe = {0};
                    WholeCalled want = NULL, got = NULL;
                    g_mx_leaf = m;
                    g_fast = fast;
#if KEYMIX_BUILT
                    g_mixed = (u32)mix;
#endif
                    if (!matrix_native_lookup(k_mx[i].pc, &fe)) { bad++; continue; }
                    for (int k = 0; k < NR; k++)
                        if (k_r[k].pc == k_mx[i].pc && (k != PUSHFAR || fast) && (mix || (m & k_mx[i].bit))) want = k_mc[k];
                    if (k_mx[i].fn == mx_ssqrt) want = mc_ssqrt;
                    if (k_mx[i].fn == mx_sincos) want = mc_sincos;
                    if (k_mx[i].fn == mx_cos) want = mc_cos;
                    for (const WholeCalledRow *r = k_mx_called; r->fn; r++)
                        if (r->fn == fe.fn) { bad += got != NULL || r->pc; got = r->call; }
                    bad += got != want;
                }
    g_mx_leaf = ML_BUILT;
    g_fast = 1;
#if KEYMIX_BUILT
    g_mixed = 0;
#endif
    if (bad) printf("  the called forms' table: %d wrong\n", bad);
    return bad;
}

/* the lookup: which function each routine gets for each setting of the key */
static int lookup_check(void) {
    int bad = 0, bits = 0;
    static const struct { u32 pc; int bit; RecompFn mx, ml; } k_l[] = {
        {0x8C639BB0u, ML_PUSH, mx_push_far, ml_push_far}, {0x8C639AD8u, ML_POP, mx_pop, ml_pop}, {0x8C638E0Cu, ML_POINT, mx_calc_point, ml_calc_point},
        {0x8C638E68u, ML_VEC, mx_calc_vec, ml_calc_vec}, {0x8C639E9Cu, ML_ROT, mx_rot_y, ml_rot_y}, {0x8C639E08u, ML_ROT, mx_rot_x, ml_rot_x},
        {0x8C63A10Cu, ML_ROT, mx_rot_z, ml_rot_z}, {0x8C639C34u, ML_ROT, mx_rot_zxy, ml_rot_zxy}, {0x8C63A88Cu, ML_NORM, mx_normalize, ml_normalize},
        {0x8C63A69Cu, ML_NORM, mx_length, ml_length}, {0x8C63A7B8u, ML_MOVE, mx_translate, ml_translate},
        {0x8C63A744u, ML_MOVE, mx_translate_v, ml_translate_v}, {0x8C63A5DCu, ML_MOVE, mx_scale, ml_scale}, {0x8C638ED4u, ML_COPY, mx_get, ml_get},
        {0x8C63A6B0u, ML_COPY, mx_load, ml_load}, {0x8C638FFAu, 0, mx_inv_tail, NULL}, {0x8C63A8B0u, 0, mx_cos, NULL}, {0x8C63A8F8u, 0, mx_sincos, NULL},
        {0x8C63A904u, 0, mx_ssqrt, NULL}, {0x8C64F32Cu, 0, mx_det, NULL}};
    const u32 nl = sizeof k_l / sizeof k_l[0];
    for (u32 i = 0; i < nl; i++) {
        bits |= k_l[i].bit;
        for (int m = 0; m <= ML_BUILT; m++) {
            RecompFront fe = {0};
            g_mx_leaf = m;
            if (!matrix_native_lookup(k_l[i].pc, &fe) || fe.n != 1 || fe.fn != (m & k_l[i].bit ? k_l[i].ml : k_l[i].mx)) bad++;
        }
    }
    g_mx_leaf = ML_BUILT;
    g_fast = 0;     /* the exact engine: the plain push */
    RecompFront fe = {0};
    if (!matrix_native_lookup(0x8C639BB0u, &fe) || fe.fn != ml_push) bad++;
    g_fast = 1;
    if ((bits | ML_LOW) != ML_BUILT || nl != MX_N) bad++;
    if (bad) printf("  the lookup: %d wrong\n", bad);
    return bad;
}

int main(int argc, char **argv) {
    const u32 cases = argc > 1 ? (u32)strtoul(argv[1], NULL, 0) : 200000;
    const u32 seed = argc > 2 ? (u32)strtoul(argv[2], NULL, 0) : 20261222;
    g_plant = argc > 3 ? atoi(argv[3]) : 0;
    g_x = 0x9E3779B97F4A7C15ull ^ ((u64)seed << 20);
    for (int i = 0; i < 8; i++) rnd();
    g_before = malloc(RAM_SIZE);
    g_lean = malloc(RAM_SIZE);
    if (!g_before || !g_lean) { printf("matrix_leaf: FAIL: no memory\n"); return 1; }
    for (int i = 0; i < 65536; i++) g_ops[i] = op_step;
    for (u32 i = 0; i <= 0x4000u; i++) g_fsca_sin[i] = f2u((f32)i * (1.0f / 16384.0f)); /* any table with 0 at 0 only */
    for (u32 i = 0; i < NREG; i++) fill(k_reg[i].lo, (k_reg[i].hi - k_reg[i].lo) / 4);
    int bad = lookup_check() + table_check();
    for (u32 i = 0; i < cases; i++) one((int)(i % NR), i, i % 4096 == 0);
    for (u32 i = 0; i < cases / 16; i++) scalar((int)(i % 3), i);
    if (g_nodoor) { bad++; printf("  %lu cases found no door\n", g_nodoor); }
    if (g_plant) {
        const int found = g_bad && g_cbad;
        printf("matrix_leaf: %s planted fault %d %s: %lu of %u cases differ, %lu of the called forms\n", found ? "OK" : "FAIL", g_plant,
               found ? "found" : "NOT found", g_bad, cases, g_cbad);
        return !found;
    }
    unsigned long ans = 0, named = 0;
    for (int k = 0; k < NR; k++) {
        const int either = k == POINT || k == VEC || k == TRANSV || k == GET || k == LOAD;
        named += g_named[k][1];
        if (either ? !g_named[k][0] || !g_named[k][1] : g_named[k][0] || g_named[k][1]) { bad++; printf("  %s: data named 0x0C: %lu handed over, %lu answered\n", k_r[k].name, g_named[k][0], g_named[k][1]); }
        ans += g_ans[k];
        if (!g_ans[k]) { bad++; printf("  %s: no call answered\n", k_r[k].name); }
        for (int i = 0; i < 5; i++)
            if ((k_can[k] >> i & 1u) && !g_why[k][i]) { bad++; printf("  %s: never handed over for reason %d alone\n", k_r[k].name, 1 << i); }
    }
    if (!g_cans || !g_cref || !g_cstep) { bad++; printf("  a called form never answered, never refused, or the loop's push never stepped\n"); }
    if (g_bad || g_cbad || bad) { printf("matrix_leaf: FAIL %lu of %u cases differ, %lu of the called forms, %d other faults\n", g_bad, cases, g_cbad, bad); return 1; }
    printf("matrix_leaf: OK %u forged calls of 15 routines (%lu by a door), %lu answered by the lean form, %lu of them with data named 0x0C......, 0 differ from the block of matrix_native.c; the lookup right for all %d keys; the called forms: %lu answered, %lu refused, %lu steps, 0 differ\n",
           cases, g_doors, ans, named, ML_BUILT + 1, g_cans, g_cref, g_cstep);
    return 0;
}

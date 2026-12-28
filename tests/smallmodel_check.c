/* The forged test of a small see-through model drawn in one piece (host only, no game data; source/core/natives/smallmodel.h).
 *
 * Each case is a constructed model with everything around it (the matrix, the lights, the palette, the draw's own words,
 * Kamui's context, the list in main RAM), drawn twice from the same start by game_native2.c's g2_model, which this file
 * includes whole: once with ONEPASS_SMALL off, by the natives this form stands for, the real ones (the transform, the lights,
 * the strips of ninja_native.c, the sets and the context), once with it on. Compared: the whole CPU struct (registers, T, the
 * instruction and store counts, the idle detector), the store queues, QACR0/1, RAM (all that the case uses; all 16 MB in
 * every 64th case and where the list lies over the model itself), and what went to the TA.
 *
 * The cases: the three entries; 1 to 10 points, 1 or 2 sets; reflecting, plain, opaque and untextured ones; materials that
 * shine, do not, and are not asked; the masks; the alpha there or not, above 1, below 0, by byte and by word; strips of fixed
 * length and from the list, with bit 15, too short, too many, with an index that is no point; the list over the set, the
 * material, the lists and the normals, beside them, misaligned, at the TA; watched lines under all that is written; points at
 * the near plane, behind it and not numbers, normals that are none; matrices with a fourth row; another palette; the context's
 * two orders; short slices, a pending interrupt, stages that may not run; both rounding modes, with and without flush to zero;
 * and one case in twelve with whole numbers for the matrix, the points, the normals and the near plane, so that points lie
 * exactly on it.
 *
 *   clang -O2 -std=gnu11 -w -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource tests/smallmodel_check.c
 *       source/core/natives/ninja_native.c -o build/tests/smallmodel.exe
 *   build/tests/smallmodel.exe CASES [SEED] [PLANT [CASE]]      (CASE: that one alone, with all that differs)
 *
 * PLANT k builds in a planted fault: 1 an index that is no point, 2 the list over what is read later, 3 watched lines under the
 * vertices, the colours and the stack, 4 under the list, 5 the near plane, 6 the division of every other point, 7 a light that is not
 * a number, 8 the alpha compared without its sign, 9 the header's leftover words, 10 the clamped lights' instructions, 11 a
 * dead word of the stack, 12 the slice, 13 the fourth word of the point too many, 14 the idle detector's store count, 15 the
 * context's order, 16 QACR1, 17 a strip routine that may not run, 18 fpul after plain strips, 19 the registers behind the last normal, 20
 * the list's pointer in the other list's place, 21 a point exactly on the near plane taken as in front of it. The run must then find a mismatch: that is its OK, and its end.
 * Last line: "smallmodel: OK ..." (exit 0) or "smallmodel: FAIL ..." (exit 1). With no plant every way named in smallmodel.h
 * (SM_SEEN) must have been taken, and at least a third of the cases must have been drawn in one piece. */
static int g_plant;
#define SM_PLANT(k) (g_plant == (k))
static void way_taken(const char *name);
#define SM_SEEN(name) way_taken(name)
#include "core/natives/game_native2.c"
#include "core/video/drawglue.c"
#define g_native_enabled alone_native_enabled  /* ninja_native.c has it */
#include "game_native2_alone.h"
#undef g_native_enabled
#include "platform/host/njcheck.h"
#include <fenv.h>
#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64)
#include <xmmintrin.h>
#define FLUSH_ZERO(on) _mm_setcsr((_mm_getcsr() & ~0x8040u) | ((on) ? 0x8040u : 0))
#else
#define FLUSH_ZERO(on) ((void)(on))
#endif

/* ---- what the strip natives take from elsewhere (the game's TA is a hash here) ---- */
static u64 g_ta;
static void ta_note(u32 v) { g_ta = (g_ta ^ v) * 0x9E3779B97F4A7C15ull; g_ta ^= g_ta >> 29; }
int g_state_extra, g_ta_direct, g_ta_stripjob, g_ta_stripidx, g_nj_draw = NJD_DEFAULT, g_nj_clip, g_nj_lt_ok;
u64 g_rl_hits[3];
int (*g_rl_hook)(Sh4 *c, const struct Sh4RetLink *e);
void recomp_rl_miss_k2(Sh4 *c) {}
void recomp_rl_miss(Sh4 *c) {}
int ta_strip_fast(void) { return 0; }
int ta_strip_vertex(const u32 *p) { return 0; }
int ta_strips(const u32 (*w)[8], const u32 *len, u32 k) { return 0; }
u32 (*ta_strips_room(u32 **len))[8] { return NULL; }
int ta_tris_open(TaTris *t) { return 0; }
void ta_tris_close(const TaTris *t, u32 nv, u32 nt) {}
void ta_tris_hash(const u32 *o, u32 n) {}
int njc_txram(Sh4 *c, s32 *pleft, u32 gen, NjcTxFn fn) { return fn(c, pleft, gen); }
u32 njc_cwrun(Sh4 *c, s32 *pleft, u32 gen, u32 *pnp, u32 *pa0, u32 (*w)[8], NjcCwFn fn) { return fn(c, pleft, gen, pnp, pa0); }
u32 njc_ltclamp(Sh4 *c, s32 *pleft, u32 n, NjcLtFn fn) { return fn(c, pleft, n); }
void dc_log(const char *fmt, ...) {}
void dn_sq(u32 a) {}
void dn_tx_begin(const Sh4 *c) {}
void dn_tx_lists(const Sh4 *c) {}
void dn_tx_end(const Sh4 *c) {}
void dn_cw_close(u32 len, int at_end) {}
void sh4_set_sr(Sh4 *c, u32 v) {
    if ((c->sr ^ v) & SR_RB) for (int i = 0; i < 8; i++) { const u32 r = c->r[i]; c->r[i] = c->r_bank[i]; c->r_bank[i] = r; }
    c->sr = v;
}

static u32 io_read(u32 a) { return (a ^ 0x5A5A1234u) * 0x9E3779B1u; }
u8 mem_read8_slow(u32 a) { return (u8)io_read(a); }
u16 mem_read16_slow(u32 a) { return (u16)(a >= 0xE0000000u && a < 0xE4000000u ? g_sq[(a >> 2) & 15] : io_read(a)); }
u32 mem_read32_slow(u32 a) {
    if (a >= 0xE0000000u && a < 0xE4000000u) return g_sq[(a >> 2) & 15];
    return a - 0xFF000038u < 8u ? g_p4[0][(a & 0xFF) >> 2] : io_read(a);
}
void mem_code_write(u32 off) {
    if (!g_code_line[(off & (RAM_SIZE - 1)) >> 5]) return;
    g_code_line[(off & (RAM_SIZE - 1)) >> 5] = 0;
    g_cpu.code_gen++;
}
static u32 other(u32 a, u32 v, u32 n) {
    if (MEM_RAM(a)) { mem_code_write(a); memcpy(MEM_RAM_PTR(a), &v, n); return 0; }
    if (a - 0xFF000038u < 8u) g_p4[0][(a & 0xFF) >> 2] = v;
    else { ta_note(a); ta_note(v); }
    return 1;
}
u32 mem_w8_other(u32 a, u8 v) { return other(a, v, 1); }
u32 mem_w16_other(u32 a, u16 v) { return other(a, v, 2); }
u32 mem_w32_other(u32 a, u32 v) { return other(a, v, 4); }
void mem_sq_flush(u32 a) {              /* mem.c's */
    const u32 sq = a >> 5 & 1u, dst = (g_p4[0][14 + sq] >> 2 & 7u) << 26 | (a & 0x03FFFFE0u);
    const u32 *const src = &g_sq[sq * 8];
    if (LIKELY(MEM_STORE_FAST(dst))) { memcpy(MEM_RAM_PTR(dst), src, 32); g_cpu.mem_stores += 8; return; }
    if (MEM_RAM(dst)) { for (u32 i = 0; i < 8; i++) { g_cpu.mem_stores++; other(dst + 4 * i, src[i], 4); } return; }
    if ((src[0] & ~0x10000000u) == 0xE0000000u) ta_z_add(src[3]);   /* a vertex: the capture's range of depths */
    ta_note(dst);
    for (u32 i = 0; i < 8; i++) ta_note(src[i]);
}
static void t_op(Sh4 *c, u16 op) { ta_note(0x57E90000u | op); }

/* ---- random ---- */
static u64 g_x;
static u32 rnd(void) { g_x ^= g_x << 13; g_x ^= g_x >> 7; g_x ^= g_x << 17; return (u32)(g_x >> 16); }
static u32 below(u32 n) { return (u32)(((u64)rnd() * n) >> 32); }
static int one_in(u32 n) { return below(n) == 0; }
static f32 rf(f32 lo, f32 hi) { return lo + (hi - lo) * (f32)(rnd() >> 8) / 16777216.0f; }
#define PICK(...) ((const u32[]){__VA_ARGS__}[below(sizeof((const u32[]){__VA_ARGS__}) / 4)])

static struct { const char *name; u64 n; } g_seen[32];
static int g_count_ways;
static void way_taken(const char *name) {
    int i = 0;
    if (!g_count_ways) return;
    while (g_seen[i].name && strcmp(g_seen[i].name, name)) i++;
    g_seen[i].name = name;
    g_seen[i].n++;
}
static const char *const k_ways[] = {
    "near", "light: shining", "light: no shine", "light: not asked", "light: not a number", "alpha: written", "alpha: there",
    "its own offset colours", "another texture", "strips: reflecting", "strips: plain", "entry 0", "entry 1", "entry 2",
};

/* ---- the case ---- */
typedef struct { u32 lo, hi; } Reg;
#define DATA0 0x900000u
#define DATA1 0x013000u
#define LIST0 0x904000u     /* the list, behind the first data */
static const Reg k_reg[] = {
    {0x00F000u, 0x010100u}, {DATA1, DATA1 + 0x10000u}, {0x037900u, 0x037A00u}, {0x038F00u, 0x03D900u}, {0x673380u, 0x673400u},
    {0x680000u, 0x680100u}, {0x754E00u, 0x754E20u}, {0x7AC800u, 0x7ACC00u}, {0x88F500u, 0x88FC40u}, {0x890000u, 0x890100u},
    {0x8A3300u, 0x8A3340u}, {0x8FFDC0u, DATA0 + 0x10000u},
};
#define NREG (sizeof k_reg / sizeof k_reg[0])
static u8 *g_save, *g_after;
static void ram_copy(u8 *to, const u8 *from, int all) {
    if (all) { memcpy(to, from, RAM_SIZE); return; }
    for (u32 i = 0; i < NREG; i++) memcpy(to + k_reg[i].lo, from + k_reg[i].lo, k_reg[i].hi - k_reg[i].lo);
}
static u32 ram_diff(const u8 *a, const u8 *b, int all) {
    for (u32 i = 0; i < (all ? 1 : NREG); i++) {
        const u32 lo = all ? 0 : k_reg[i].lo, hi = all ? RAM_SIZE : k_reg[i].hi;
        if (!memcmp(a + lo, b + lo, hi - lo)) continue;
        for (u32 o = lo; o < hi; o++) if (a[o] != b[o]) return o & ~3u;
    }
    return ~0u;
}
static void w32(u32 o, u32 v) { memcpy(g_ram_arr + (o & (RAM_SIZE - 1)), &v, 4); }
static void w16(u32 o, u32 v) { const u16 h = (u16)v; memcpy(g_ram_arr + (o & (RAM_SIZE - 1)), &h, 2); }
static u32 r32(u32 o) { u32 v; memcpy(&v, g_ram_arr + (o & (RAM_SIZE - 1)), 4); return v; }
static void wf(u32 o, f32 v) { memcpy(g_ram_arr + (o & (RAM_SIZE - 1)), &v, 4); }
static u32 strange(void) { return PICK(0x7F800000u, 0xFF800000u, 0x7FC00000u, 0xFFC12345u, 0x7F7FFFFFu, 0x00000001u, 0x80000000u, 0x4F000000u); }

static Sh4 g_in;
static u32 g_in_sq[16], g_in_q[2], g_in_ok, g_line[8], g_nline, g_next;
static int g_rm, g_fz, g_wide;     /* g_wide: the list lies over the model's own words, so its draw may write anywhere */
/* a place for n bytes of model data, one after the other, in one of the two stretches and one of the two mirrors */
static u32 place(u32 n) {
    static u32 at[2];
    if (!n) { at[0] = DATA0 + 32u * below(8); at[1] = DATA1 + 32u * below(8); return 0; }
    const u32 k = below(4) == 0, o = at[k];
    at[k] = (o + n + 7u + 4u * below(6)) & ~3u;
    return (below(3) ? 0x8C000000u : 0x0C000000u) | o;
}

static void forge(void) {
    static const u32 G = 0x8FFE00u, P = 0x890040u, K = 0x88F530u;
    Sh4 *const c = &g_in;
    memset(c, 0, sizeof *c);
    for (u32 i = 0; i < NREG; i++) memset(g_ram_arr + k_reg[i].lo, 0, k_reg[i].hi - k_reg[i].lo);     /* a case stands for itself */
    for (u32 i = 0; i < 16; i++) { c->r[i] = rnd(); c->fr[i] = f2u(rf(-9, 9)); g_in_sq[i] = rnd(); }
    c->sr = 0x40000000u | below(2);
    c->macl = rnd(); c->mach = rnd(); c->fpul = rnd(); c->pr = 0x8C0B0000u + 4u * below(0x4000);
    c->gbr = 0x8C8FFE00u;
    c->mem_stores = rnd(); c->code_gen = rnd() & 0xFFFFu; c->native_insns = rnd();
    c->idle_target = rnd(); c->idle_stores = rnd(); c->idle_valid = below(2); c->idle_passes = below(9);
    c->slice_left = one_in(6) ? (s32)below(3000) : one_in(12) ? 1100 + (s32)below(600) : 40000;
    c->irq_dirty = one_in(40);
    g_rm = below(2);
    g_fz = below(2);
    c->fpscr = 0x00040000u * (u32)g_fz | (u32)g_rm;
    g_in_q[0] = 4u * below(8); g_in_q[1] = 4u * below(8);
    g_in_ok = one_in(30) ? one_in(2) ? rnd() : ~(1u << DG_TX) : 0xFFFFFFFFu;
    c->r[15] = 0x8C00F800u + 4u * below(0x100);

    /* the matrix: a turn and a place in front of the eye; now and then any numbers, or a fourth row */
    for (u32 i = 0; i < 16; i++) c->xf[i] = f2u(i < 12 && (i & 3) < 3 ? rf(-1.2f, 1.2f) : 0.0f);
    c->xf[15] = 0x3F800000u;
    c->xf[12] = f2u(rf(-30, 30)); c->xf[13] = f2u(rf(-20, 20)); c->xf[14] = f2u(one_in(6) ? rf(-1, 6) : rf(8, 300));
    if (one_in(6)) for (u32 i = 3; i < 16; i += 4) c->xf[i] = f2u(rf(-2, 2));
    if (one_in(60)) c->xf[below(16)] = strange();

    /* the constants, the palette, the draw's own words */
    wf(G, 320); wf(G + 4, 240); wf(G + 8, one_in(5) ? rf(100, 900) : 500.5f); wf(G + 12, one_in(5) ? rf(0.5f, 1.5f) : 1.0f);
    wf(G + 16, one_in(8) ? rf(-3, 9) : 1.0f);
    for (u32 i = 0x14; i < 0x90; i += 4) w32(G + i, rnd());
    const int masks = one_in(4);
    w32(G + 0x1C, masks);
    w32(G + 0x20, one_in(2) ? 0xFFFFFFFFu : rnd() | 0x00300000u);
    w32(G + 0x24, one_in(2) ? 0u : rnd() & (one_in(2) ? 0x00080000u : 0x02480000u));
    w32(G + 40, one_in(20) ? below(2) : 0xFFFFFFFFu);
    w32(G + 88, one_in(40) ? 0x8C038F64u : 0x8C038F60u);
    for (u32 i = 0; i < 1024; i++) w32(0x038F60u + 4 * i, one_in(3) ? rnd() : rnd() | 0xFF000000u);
    for (u32 i = 0; i < 64; i++) { w32(0x03CF60u + 4 * i, rnd()); w32(0x03D760u + 4 * i, rnd()); }
    w32(0x038F10u, 0x3B808083u); wf(0x038F14u, 0.5f); wf(0x038F18u, 127.5f); wf(0x038F1Cu, 255.0f);
    f32 l[3] = {rf(-1, 1), rf(-1, 1), rf(-1, 1)};
    const f32 len = sqrtf(l[0] * l[0] + l[1] * l[1] + l[2] * l[2]) * (one_in(3) ? 0.4f : 1.0f) + 0.001f;
    for (u32 i = 0; i < 3; i++) wf(0x038F24u + 4 * i, l[i] / len);
    w32(0x037980u, 3); w32(0x037984u, 4); w32(0x037988u, one_in(4) ? below(9) : 0); w32(0x03798Cu, 0);
    w32(0x754E08u, 0);
    wf(K, 320); wf(K + 4, 240); wf(K + 0x10, -1e30f); wf(K + 0x14, -1e30f); wf(K + 0x18, 1e30f); wf(K + 0x1C, 1e30f);
    wf(K + 0x24, 1e30f);
    w32(0x88F56Cu, 0x36Cu | (one_in(2) ? 0x4000u : 0u) | (one_in(6) ? rnd() & 0x34u : 0u));
    w32(K + 0x70, one_in(20) ? 1u : 0xFFFFFFFFu); w32(K + 0x74, rnd());
    const u32 vp = 0x8C7AC820u + (one_in(30) ? 4u * below(8) : 32u * below(3));
    w32(0x88F58Cu, vp);
    wf(0x88F5A8u, one_in(4) ? rf(-1.2f, 1.2f) : 0.0f);
    for (u32 i = 0; i < 0x100; i += 4) w32(0x7AC800u + i, rnd());

    /* the model */
    place(0);
    const u32 nv = one_in(12) ? 1 + below(10) : 3 + below(6), nset = one_in(30) ? 2 : 1;
    const u32 M = place(40), pts = place(12 * nv + 36), nrm = place(12 * nv + 36), S = place(24 * nset), A = place(80), L = place(700), U = place(800);
    const u32 matnum = below(4);
    w32(M, pts); w32(M + 4, nrm); w32(M + 8, nv); w32(M + 12, S); w32(M + 16, A); w16(M + 20, nset); w16(M + 22, 4);
    wf(M + 24, 0); wf(M + 28, 0); wf(M + 32, 0); wf(M + 36, one_in(9) ? 30.0f : 3.0f);
    for (u32 i = 0; i < 3 * nv + 9; i++) { wf(pts + 4 * i, rf(-3, 3)); wf(nrm + 4 * i, rf(-1, 1)); }
    if (one_in(25)) w32(pts + 4 * below(3 * nv + 3), strange());
    if (one_in(25)) w32(nrm + 4 * below(3 * nv), strange());
    if (one_in(9)) wf(nrm + 4 * below(3 * nv), rf(-9, 9));
    for (u32 i = 0; i < 4; i++) {
        const u32 m = A + 20 * i;
        w32(m, one_in(4) ? rnd() : 0xFF000000u | rnd());
        if (one_in(3)) g_ram_arr[((m + 3) & 0xFFFFFFu)] = (u8)PICK(0, 0x7F, 0x80, 0xFF, 0xB2);
        w32(m + 4, one_in(2) ? 0 : rnd() | 1u);
        w32(m + 8, rnd());
        w32(m + 12, below(3) | (one_in(5) ? 0x40000000u : 0u));
        w32(m + 16, (rnd() & 0xFC0FFFFFu & ~0x00080000u) | 0x00300000u | (one_in(2) ? 0x00080000u : 0u) |
                        (one_in(3) ? 0u : 0x00400000u) | (one_in(6) ? 0x02000000u : 0u));
        if (one_in(25)) w32(m + 16, r32(m + 16) & ~PICK(0x00100000u, 0x00200000u, 0x00300000u));
    }
    for (u32 k = 0, li = L; k < nset; k++) {
        const u32 s = S + 24 * k, kind = PICK(0, 0x4000u, 0x8000u, 0xC000u, 0xC000u, 0xC000u), nst = one_in(30) ? below(16) : 1 + below(one_in(3) ? 6 : 2);
        w16(s, kind | (matnum + k) % 4);
        w16(s + 2, nst);
        w32(s + 4, li);
        w32(s + 8, 0); w32(s + 12, 0); w32(s + 16, 0);
        w32(s + 20, U + 400 * k);
        const u32 fixed = r32(0x037980u + (kind >> 12));
        for (u32 j = 0; j < (nst & 15); j++) {
            const u32 h = fixed ? fixed : one_in(60) ? below(3) : 3 + below(one_in(3) ? 6 : 3);
            if (!fixed) { w16(li, h | (one_in(2) ? 0x8000u : 0u)); li += 2; }
            for (u32 i = 0; i < h; i++, li += 2) w16(li, one_in(400) ? nv + below(2) : below(nv));
        }
        for (u32 i = 0; i < 100; i++) w32(U + 400 * k + 4 * i, rnd());
    }

    if (one_in(8)) {                            /* the alpha is there already */
        const u32 a = below(0x80);
        for (u32 i = 0; i < 1024; i++) w32(0x038F60u + 4 * i, a << 24 | (one_in(2) ? 0xFFFFFFu : rnd() & 0xFFFFFFu));
        if (one_in(3)) for (u32 i = 0; i < 1024; i++) w32(0x038F60u + 4 * i, a << 24 | 0xFFFFFFu);
        for (u32 i = 0; i < 4; i++) g_ram_arr[(A + 20 * i + 3) & 0xFFFFFFu] = (u8)a;
        w32(0x88F5A8u, 0);
    }

    /* the texture list and the record */
    const u32 TL = place(8), TE = place(48), T = 0x8C680000u;
    w32(0x6733C0u, TL); w32(TL, TE);
    for (u32 i = 0; i < 3; i++) { w32(TE + 12 * i, rnd()); w32(TE + 12 * i + 4, rnd()); w32(TE + 12 * i + 8, T + 48 * i + 16); }
    for (u32 i = 0; i < 3; i++) { w32(T + 48 * i + 16, T + 48 * i + 20); for (u32 j = 20; j < 48; j += 4) w32(T + 48 * i + j, rnd()); }
    for (u32 i = 0; i < 3; i++) { w32(TE + 12 * i + 8, T + 48 * i + 16); w32(T + 48 * i + 16, 0x100u + i); }
    w32(0x6733CCu, one_in(2) ? 0x100u + below(3) : rnd());

    /* the polygon parameter and the context; the list */
    for (u32 i = 0; i < 0x40; i += 4) w32(P + i, rnd());
    const u32 ca = 0x8C88F774u, cb = 0x8C8A3300u;
    w32(0x88FBF4u, ca); w32(0x88FC14u, cb);
    u32 list = LIST0 + 32u * below(32);
    if (one_in(6)) list = (PICK(M, pts, nrm, S, A, L, U, L + 32u, U + 64u, nrm + 32u) & 0xFFFFE0u) - 32u * below(6);
    if (list < DATA0 && !one_in(5)) list = LIST0;
    u32 at = 0xAC000000u | list;
    if (one_in(20)) at = 0x10000000u | rnd() & 0x000FFFE0u;
    if (one_in(60)) at |= 4u * below(8);
    if (one_in(60)) at |= 0x01000000u;
    const u32 opq = 0x10000000u | (rnd() & 0x000FFFE0u);
    w32(P + 20, opq); w32(P + 24, at);
    for (u32 i = 0; i < 16; i += 4) w32(ca + 0x90u + i, rnd());
    for (u32 i = 0; i < 20; i += 4) w32(cb + i, rnd());
    const int t = !(r32(0x88F56Cu) & 0x4000u);
    w32(cb, opq); w32(cb + (t ? 8 : 16), at);

    g_wide = list < (M & 0xFFFFFFu) + 24u && list + 32u * 101u > (M & 0xFFFFFFu);
    c->r[4] = M;
    c->pc = PICK(0x8C03700Cu, 0x8C037098u, 0x8C037108u);
    g_nline = 0;
    if (one_in(7))
        for (u32 i = 1 + below(2); i; i--) {
            const u32 o = PICK(vp, vp + 32u * below(6), vp + 32u * below(4), 0x03D760u, 0x03D780u, c->r[15] - 4u, c->r[15] - 8u, list,
                               list + 32u * below(30), list + 32u * below(8), G, G + 96u, G + 128u, P, P + 32u, ca + 0x90u, cb, M, L);
            g_code_line[(o & (RAM_SIZE - 1)) >> 5] = 1;
            g_line[g_nline++] = (o & (RAM_SIZE - 1)) >> 5;
        }

    if (one_in(12)) {                           /* whole numbers: points exactly on the near plane, equal lights, clamps met */
        for (u32 i = 0; i < 12; i++) c->xf[i] = f2u((i & 3) == 3 ? 0.0f : (f32)((s32)below(3) - 1));
        for (u32 i = 12; i < 15; i++) c->xf[i] = f2u((f32)below(5));
        c->xf[15] = 0x3F800000u;
        for (u32 i = 0; i < 3 * nv + 9; i++) { wf(pts + 4 * i, (f32)((s32)below(5) - 2)); wf(nrm + 4 * i, (f32)((s32)below(3) - 1)); }
        wf(G + 16, (f32)((s32)below(4) - 1));
    }
}

static void run_case(int mask) {
    g_cpu = g_in;
    memcpy(g_sq, g_in_sq, sizeof g_sq);
    g_p4[0][14] = g_in_q[0];
    g_p4[0][15] = g_in_q[1];
    for (u32 i = 0; i < g_nline; i++) g_code_line[g_line[i]] = 1;
    g_drawglue = 1;
    g_dg_gen = g_cpu.code_gen;
    g_dg_ok = g_in_ok;
    g_dg_ret = 0;
    g_onepass = mask;
    g_offscreen = 7;
    g_ta_640 = 1;
    g_nj_out.on = 0;
    g_ta = 1;
    g2_model(&g_cpu);
}

static const char *cpu_word(u32 o) {
    static char b[32];
    if (o < 64) sprintf(b, "r%u", o / 4);
    else if (o >= offsetof(Sh4, fr) && o < offsetof(Sh4, fr) + 64) sprintf(b, "fr%u", (o - (u32)offsetof(Sh4, fr)) / 4);
    else {
#define F(f) if (o >= offsetof(Sh4, f) && o < offsetof(Sh4, f) + sizeof(((Sh4 *)0)->f)) return #f
        F(macl); F(sr); F(pr); F(pc); F(cur_pc); F(fpscr); F(fpul); F(xf); F(slice_left); F(irq_dirty); F(mem_stores); F(code_gen);
        F(idle_target); F(idle_stores); F(native_insns); F(idle_valid); F(idle_passes); F(idle_snap);
#undef F
        sprintf(b, "+%u", o);
    }
    return b;
}

int main(int argc, char **argv) {
    const long n = argc > 1 ? atol(argv[1]) : 40000;
    const u64 seed = argc > 2 ? strtoull(argv[2], NULL, 0) : 1;
    g_plant = argc > 3 ? atoi(argv[3]) : 0;
    const long only = argc > 4 ? atol(argv[4]) : -1;
    long bad = 0, one = 0, done = n;
    g_save = malloc(RAM_SIZE + RAM_PAD);
    g_after = malloc(RAM_SIZE + RAM_PAD);
    for (u32 i = 0; i < 65536; i++) g_ops[i] = t_op;
    for (u32 i = 0; i < RECOMP_FRONT; i++) g_recomp_front[i] = (RecompFront){1, RECOMP_NONE, NULL};  /* empty: no PC is odd */
    const int old = ONEPASS_BUILT & ~ONEPASS_SMALL;
    for (long i = only >= 0 ? only : 0; i < (only >= 0 ? only + 1 : n); i++) {
        g_x = ((seed << 32) + (u64)i) * 0x9E3779B97F4A7C15ull | 1u;
        for (int k = 0; k < 4; k++) rnd();
        forge();
        const int all = i % 64 == 63 || only >= 0 || g_wide;
        fesetround(g_rm ? FE_TOWARDZERO : FE_TONEAREST);
        FLUSH_ZERO(g_fz);
        ram_copy(g_save, g_ram_arr, all);
        run_case(old);
        const Sh4 a = g_cpu;
        u32 sq[16], qa[2] = {g_p4[0][14], g_p4[0][15]};
        const u64 ta = g_ta;
        memcpy(sq, g_sq, sizeof sq);
        ram_copy(g_after, g_ram_arr, all);
        ram_copy(g_ram_arr, g_save, all);
        for (u32 k = 0; k < g_nline; k++) g_code_line[g_line[k]] = 0;
        g_count_ways = 1;
        const u64 before = g_seen[0].n;
        u64 was = 0, is = 0;
        for (int k = 0; g_seen[k].name; k++) if (!strncmp(g_seen[k].name, "entry", 5)) was += g_seen[k].n;
        run_case(old | ONEPASS_SMALL);
        for (int k = 0; g_seen[k].name; k++) if (!strncmp(g_seen[k].name, "entry", 5)) is += g_seen[k].n;
        (void)before;
        one += is != was;
        g_count_ways = 0;
        FLUSH_ZERO(0);
        fesetround(FE_TONEAREST);
        const char *what = NULL;
        char text[200];
        if (memcmp(&a, &g_cpu, sizeof a)) {
            u32 o = 0;
            while (!memcmp((const u8 *)&a + o, (const u8 *)&g_cpu + o, 4)) o += 4;
            sprintf(text, "%s %08X, %08X", cpu_word(o), *(const u32 *)((const u8 *)&a + o), *(const u32 *)((const u8 *)&g_cpu + o));
            what = text;
        }
        const u32 o = what ? 0 : ram_diff(g_after, g_ram_arr, all);
        if (!what && o != ~0u) { u32 v[2]; memcpy(v, g_after + o, 4); memcpy(v + 1, g_ram_arr + o, 4); sprintf(text, "RAM %06X %08X, %08X", o, v[0], v[1]); what = text; }
        if (!what && memcmp(sq, g_sq, sizeof sq)) what = "the store queues";
        if (!what && (qa[0] != g_p4[0][14] || qa[1] != g_p4[0][15])) what = "QACR";
        if (!what && ta != g_ta) what = "what the TA got";
        if (!what && (g_dg_ret || g_nj_out.on)) what = "the glue's words";
        if (only >= 0) {
            printf("case %ld from %08X, slice %d, in one piece: %d\n", i, g_in.pc, g_in.slice_left, (int)(is != was));
            for (u32 k = 0; k < sizeof a; k += 4)
                if (memcmp((const u8 *)&a + k, (const u8 *)&g_cpu + k, 4))
                    printf("  %s %08X, %08X\n", cpu_word(k), *(const u32 *)((const u8 *)&a + k), *(const u32 *)((const u8 *)&g_cpu + k));
            for (u32 k = 0, m = 0; k < RAM_SIZE && m < 60; k += 4)
                if (memcmp(g_after + k, g_ram_arr + k, 4)) { printf("  RAM %06X %08X, %08X\n", k, *(u32 *)(g_after + k), *(u32 *)(g_ram_arr + k)); m++; }
            for (u32 k = 0; k < 16; k++) if (sq[k] != g_sq[k]) printf("  sq[%u] %08X, %08X\n", k, sq[k], g_sq[k]);
        }
        if (what && ++bad <= (g_plant ? 1 : 12))
            printf("case %ld (seed %llu) from %08X, slice %d: %s\n", i, (unsigned long long)seed, g_in.pc, g_in.slice_left, what);
        ram_copy(g_ram_arr, g_save, all);
        for (u32 k = 0; k < g_nline; k++) g_code_line[g_line[k]] = 0;
        if (g_plant && bad) { done = i + 1; break; }            /* found */
    }
    int missing = 0;
    for (u32 i = 0; i < sizeof k_ways / sizeof k_ways[0] && !g_plant && only < 0; i++) {
        int k = 0;
        while (g_seen[k].name && strcmp(g_seen[k].name, k_ways[i])) k++;
        if (!g_seen[k].name) { missing++; printf("way never taken: %s\n", k_ways[i]); }
    }
    if (!g_plant)
        for (int k = 0; g_seen[k].name; k++) printf("  %-28s %llu\n", g_seen[k].name, (unsigned long long)g_seen[k].n);
    const int few = !g_plant && only < 0 && one * 3 < n;
    const int ok = g_plant ? bad > 0 : !bad && !missing && !few;
    if (g_plant) printf("smallmodel: %s planted fault %d: %s %ld cases\n", ok ? "OK" : "FAIL", g_plant, ok ? "found after" : "not found in", done);
    else printf("smallmodel: %s %ld cases, %ld drawn in one piece, %ld mismatches, %d ways never taken\n", ok ? "OK" : "FAIL", n, one, bad, missing);
    return !ok;
}

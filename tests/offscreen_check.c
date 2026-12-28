/* What lies outside the picture (host only, no game data; docs/design/natives.md, "What lies outside the picture").
 *
 * 1. The question alone (source/core/natives/offscreen.h): off_code on every edge's floats and their neighbours, on zeros,
 *    denormals, infinities and NaNs and on random bits, against the same said in doubles; off_clear and off_near on
 *    models of points with all, all but one or none beyond an edge, the odd one first, last or anywhere. All of it with
 *    the sides 32 dots out and with the wide ones, 50 (g_off_wide: 3D above 15 px). And 3D: what an eye can see past the
 *    sides at up to 15 px lies beyond none of them, and with the slider at its top (21) beyond none of the wide ones.
 * 2. The strips of a model that lies outside (ninja_native.c tx_out, included here with the fused draw's build): the
 *    strip submit nj_tex_strips on forged states, plain and environment-mapped, twice from the same start: once as it is
 *    (the fused strips, or in a third of the cases the segments, a vertex at a time), once with g_nj_out.on. Compared at
 *    every return of the native: the registers, T, fr, xf, fpul, pc, the slice, the store counter, code_gen, irq_dirty,
 *    the store queues, a hash of every slow access; after the case all 16 MB of RAM and the code-line table. The TA is a
 *    model that keeps the vertices: what the second run sent is what the first one sent but for whole strips, whose
 *    triangles g_nj_out.tris counts, and the range of depths is the same.
 *    The states: counts in the list (2 to 25, 0, 1, bit 15, long strips) or fixed (also odd ones); the lists over the
 *    counter's word (gbr in the arena), a later strip's count or the last points' colour just on it among them; every
 *    register random that the strips do not read; the FIFO's end; slices around the first strip's cost and random ones;
 *    watched lines at the counter; interrupts; QACR and TA states that decline the fused form; entries at the strip head.
 *
 *   clang -O2 -std=gnu11 -w -ffp-contract=off -Isource -DSA_FAST_UNTIMED -DSA_FAST_SLICES -DSA_FAST_LINKS
 *         -DSA_FAST_CLINKS tests/offscreen_check.c -o build/tests/offscreen.exe
 *   build/tests/offscreen.exe CASES [SEED] [PLANT]
 * PLANT k builds in a fault: 50 to 53 and 57 to 59 of tx_out (ninja_native.c), 61 to 66 of offscreen.h, 67 and 68 a 3D
 * of 16 px with the narrow sides and one of 25 with the wide ones; it must be found.
 * Last line: "offscreen: OK ..." (exit 0) or "offscreen: FAIL ..." (exit 1). */
static int g_plant;
#define NJ_PLANT(k) (g_plant == (k))
#define OFF_PLANT(k) (g_plant == (k))
#include "core/natives/ninja_native.c"
#include "core/video/pvr_s3d.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

_Alignas(64) u8 g_ram_arr[RAM_SIZE + RAM_PAD];
u8 g_code_line[RAM_SIZE >> 5];
u32 g_sq[16];
u32 g_p4[256][64];
Sh4 g_cpu;
OpFn g_ops[65536];
int g_ta_direct = 1;
int g_nj_draw, g_nj_clip, g_nj_lt_ok, g_offscreen, g_off_wide, g_ta_640 = 1;
NjOut g_nj_out;
u64 g_rl_hits[3];
int (*g_rl_hook)(Sh4 *c, const struct Sh4RetLink *e);
void recomp_rl_miss_k2(Sh4 *c) { (void)c; }
void recomp_rl_miss(Sh4 *c) { (void)c; }
int recomp_code_ok(u32 lo, u32 bytes, u32 hash, u32 *epoch, u8 *ok) { (void)lo; (void)bytes; (void)hash; (void)epoch; (void)ok; return 1; }
const RecompFront *recomp_lookup_fit(u32 pc, s32 budget) { (void)pc; (void)budget; return NULL; }
void sh4_set_sr(Sh4 *c, u32 v) { c->sr = v; }
int njc_txram(Sh4 *c, s32 *pleft, u32 gen, NjcTxFn fn) { return fn(c, pleft, gen); }
u32 njc_cwrun(Sh4 *c, s32 *pleft, u32 gen, u32 *pnp, u32 *pa0, u32 (*w)[8], NjcCwFn fn) { (void)w; return fn(c, pleft, gen, pnp, pa0); }
u32 njc_ltclamp(Sh4 *c, s32 *pleft, u32 n, NjcLtFn fn) { return fn(c, pleft, n); }
void dc_log(const char *fmt, ...) { (void)fmt; }
u64 g_dn[DN_NB][DN_N];
unsigned g_dn_b;
int g_dn_site, g_dn_cw_opened;
void dn_sq(u32 a) { (void)a; }
void dn_tx_begin(const Sh4 *c) { (void)c; }
void dn_tx_lists(const Sh4 *c) { (void)c; }
void dn_tx_end(const Sh4 *c) { (void)c; }
void dn_cw_close(u32 len, int at_end) { (void)len; (void)at_end; }
int g_drawglue = 1;
u8 g_dg_ret;
u32 g_dg_gen, g_dg_ok;
u32 g_dg_wh[DG_N];
const u32 g_dg_pc[DG_N];
u64 g_dg_st[DG_N][4];
int dg_stage_check(const Sh4 *c, unsigned k) { (void)c; (void)k; return 0; }
int dg_run(Sh4 *c, unsigned k, u32 ret, u32 gen, s32 left0) { (void)c; (void)k; (void)ret; (void)gen; (void)left0; return 0; }

static u32 g_seed = 1;
static u32 rnd(void) { g_seed ^= g_seed << 13; g_seed ^= g_seed >> 17; g_seed ^= g_seed << 5; return g_seed; }
static u32 rn(u32 n) { return rnd() % n; }
static u32 f2b(f32 f) { u32 v; memcpy(&v, &f, 4); return v; }

/* ---- 1. the question ---- */
static int g_side = 32; /* how far out the two sides lie: 32 or 50 dots */
static u32 ref_code(const u32 *p) {
    const double x = u2f(p[0]), y = u2f(p[1]), w = u2f(p[2]);
    const int fx = isfinite(x), fy = isfinite(y);
    if (!isfinite(w) || w == 0) return 0;
    if (w > 0) return (u32)(fx && x < -g_side) | (u32)(fx && x > 640 + g_side) << 1 | (u32)(fy && y < -32) << 2 | (u32)(fy && y > 512) << 3;
    return (u32)(fx && x > -g_side) | (u32)(fx && x < 640 + g_side) << 1 | (u32)(fy && y > -32) << 2 | (u32)(fy && y < 512) << 3;
}
static u32 code_of(const u32 *p) { return g_side == 32 ? off_code((const OffU32 *)p) : off_code_wide((const OffU32 *)p); }
static u32 odd_float(void) {
    static const u32 k[] = {0, 1, 0x007FFFFFu, 0x00800000u, 0x7F7FFFFFu, 0x7F800000u, 0x7F800001u, 0x7FFFFFFFu, 0x3F800000u,
                            0x42000000u, 0x44280000u, 0x44000000u, 0x42480000u, 0x442C8000u}; /* the edges of the float's kinds, and the picture's */
    const u32 v = k[rn(sizeof k / sizeof k[0])] ^ rn(2) << 31;
    return rn(3) == 0 ? rnd() : rn(2) ? v : v + rn(5) - 2;
}
/* a point beyond edge e (or beyond none: e 4), in front of the near plane, or anywhere */
static void point(u32 *p, u32 e, int near) {
    f32 w = 0.0005f + (f32)rn(100000) / 100001.0f * 0.999f;
    if (near && rn(2)) w = rn(2) ? 1.0f / w : -w * (f32)(1 + rn(40));
    const f32 far = (f32)rn(300000) / 100.0f + 0.01f, in = (f32)rn(47900) / 100.0f;
    f32 v[2] = {in, in};
    if (e < 4) {
        const f32 at = (f32[]){(f32)-g_side, 640.0f + (f32)g_side, -32, 512}[e];
        v[e >> 1] = (e & 1) == (w > 0) ? at + far : at - far;
        v[!(e >> 1)] = (f32)rn(400000) / 100.0f - 2000.0f;
    }
    p[0] = f2b(v[0]); p[1] = f2b(v[1]); p[2] = f2b(w); p[3] = rnd();
}
static u64 g_outs, g_ins;
static u64 questions(int n, int wide) {
    u64 bad = 0;
    static const u32 at[] = {0xC2000000u, 0x44280000u, 0x44000000u, 0, 0x80000000u, 0x7F800000u, 0xFF800000u, 0xC2480000u, 0x442C8000u};
    u32 p[4] = {0};
    g_side = wide ? 50 : 32;
    for (u32 j = 0; j < 9; j++)
        for (int d = -2000; d <= 2000; d++)
            for (u32 k = 0; k < 6; k++) {
                p[0] = k & 1 ? at[j] + (u32)d : 0x43000000u;
                p[1] = k & 1 ? 0x43000000u : at[j] + (u32)d;
                p[2] = (u32[]){0x3F000000u, 0xBF000000u, 0x7F800000u}[k >> 1];
                bad += code_of(p) != ref_code(p);
                p[0] = p[1] = 0x45000000u; p[2] = at[j] + (u32)d;
                bad += code_of(p) != ref_code(p);
            }
    for (int i = 0; i < 40 * n; i++) {
        p[0] = odd_float(); p[1] = odd_float(); p[2] = odd_float();
        bad += code_of(p) != ref_code(p);
    }
    for (int i = 0; i < n; i++) {
        static u32 m[300][4];
        const u32 np = 1 + rn(rn(3) ? 40 : 299), e = rn(4), near = rn(2), kind = rn(4);
        for (u32 j = 0; j < np; j++) point(m[j], e, near);
        if (kind == 0) point(m[rn(3) ? rn(2) ? 0 : np - 1 : rn(np)], 4, near);              /* one inside */
        if (kind == 1 && rn(2)) m[rn(np)][2] = odd_float();
        if (kind == 1 && rn(2)) m[rn(np)][rn(2)] = odd_float();
        u32 all = 15, lo = 0xFFFFFFFFu, hi = 0, llo = 0, lhi = 0, rlo = 0xFFFFFFFFu, rhi = 0;
        for (u32 j = 0; j < np; j++) {
            const u32 w = m[j][2];
            all &= ref_code(m[j]);
            if (w < lo) lo = w;
            if (w > hi) hi = w;
            if (u2f(w) >= 1.17549435e-38f && w < 0x3F7FFFFFu) { if (w < rlo) rlo = w; if (w > rhi) rhi = w; }
        }
        if (near || kind == 1) {
            const int o = off_near((const OffU32 *)m, np, wide, &llo, &lhi);
            if (o != (all != 0) || (o && (llo != rlo || lhi != rhi))) bad++;
            if (o) g_outs++; else g_ins++;
        }
        if (!near) {    /* (its points are in front of the near plane, but for an odd one) */
            const u32 c0 = off_code((const OffU32 *)m);
            const int o = c0 && off_clear((const OffU32 *)m, np, c0, wide, &llo, &lhi), want = all && lo >= 0x00800000u && hi <= 0x7149F2CAu;
            if (o != want || (o && (llo != lo || lhi != hi))) bad++;
            if (o) g_outs++; else g_ins++;
        }
    }
    return bad;
}

/* the farthest that an eye sees past the sides: in the narrowest picture (4:3, 320 dots of the screen's 400) the most that is shown
 * with the narrow sides, and the slider's top against the wide ones */
static u64 reach_3d(void) {
    u64 bad = 0;
    for (int wide = 0; wide < 2; wide++) {
        const f32 px = g_plant == 67 + wide ? (wide ? 25.0f : 16.0f) : wide ? PVR_S3D_S_MAX : PVR_S3D_S_NARROW;
        const f32 pad = pvr_s3d_cull_pad(px, 640.0f, 320.0f);
        const u32 p[2][4] = {{f2b(-pad), f2b(240.0f), f2b(0.5f), 0}, {f2b(640.0f + pad), f2b(240.0f), f2b(0.5f), 0}};
        g_side = wide ? 50 : 32;
        const u64 b = (code_of(p[0]) != 0) + (code_of(p[1]) != 0);
        if (b) printf("  3D of %g px shows %g dots past the sides of a 4:3 picture: more than the edges leave\n", px, pad);
        bad += b;
    }
    return bad;
}

/* ---- 2. the strips ---- */
static u32 g_ev, g_steps;
static void ev(u32 x) { g_ev = (g_ev ^ x) * 16777619u; }
#define SNT_MAX 30000u
static u32 g_snt[2][SNT_MAX][8], g_sntn[2], g_z[2][2], g_open;
static int g_run, g_vf;
void ta_z_add(u32 z) {
    if (z - 0x00800000u > 0x7149F2CAu - 0x00800000u) return;
    if (z < g_z[g_run][0]) g_z[g_run][0] = z;
    if (z > g_z[g_run][1]) g_z[g_run][1] = z;
}
int ta_z_has(u32 lo, u32 hi) { return lo >= g_z[g_run][0] && hi <= g_z[g_run][1]; }
static void ta_vtx(const u32 *p) {
    u32 (*const s)[8] = g_snt[g_run];
    const u32 n = g_sntn[g_run];
    if (n < SNT_MAX) {
        memcpy(s[n], p, 32);
        g_sntn[g_run]++;
        if (g_open >= 2) for (u32 j = 0; j < 3 && j <= n; j++) ta_z_add(s[n - j][3]);
    }
    g_open = (p[0] >> 28) & 1 ? 0 : g_open + 1;
}
int ta_strip_fast(void) { return g_vf; }
int ta_strip_vertex(const u32 *p) { if ((p[0] >> 29) != 7 || !g_vf) return 0; ta_vtx(p); return 1; }
int g_ta_stripjob, g_ta_stripidx;
u32 (*ta_strips_room(u32 **len))[8] { (void)len; return NULL; }
int ta_tris_open(TaTris *t) { (void)t; return 0; }
void ta_tris_close(const TaTris *t, u32 nv, u32 nt) { (void)t; (void)nv; (void)nt; }
void ta_tris_hash(const u32 *o, u32 n) { (void)o; (void)n; }
int g_state_extra;
int ta_strips(const u32 (*w)[8], const u32 *len, u32 k) {
    if (!g_vf || g_open) return 0;
    for (u32 j = 0, i = 0; j < k; i += len[j++]) for (u32 m = 0; m < len[j]; m++) ta_vtx(w[i + m]);
    return 1;
}
u16 mem_read16_slow(u32 a) {
    if (a >= 0xE0000000u && a < 0xE4000000u) return (u16)g_sq[(a >> 2) & 15];
    ev(0x16000000u ^ a);
    return (u16)(a * 2654435761u >> 13);
}
u32 mem_read32_slow(u32 a) {
    if (a >= 0xE0000000u && a < 0xE4000000u) return g_sq[(a >> 2) & 15];
    ev(0x32000000u ^ a);
    return a * 2654435761u;
}
void mem_code_write(u32 off) {
    off &= RAM_SIZE - 1;
    if (!((g_code_line[off >> 5] >> ((off >> 2) & 7)) & 1)) return;
    g_code_line[off >> 5] = 0;
    g_cpu.code_gen++;
}
u32 mem_w32_other(u32 a, u32 v) {
    if (MEM_RAM(a)) { MEM_RAM_WATCH(a); memcpy(MEM_RAM_PTR(a), &v, 4); return 0; }
    ev(0x77000000u ^ a); ev(v);
    return 1;
}
void mem_sq_flush(u32 a) {
    const u32 *src = &g_sq[(a >> 5 & 1) * 8];
    const u32 dst = (((sh4_qacr(a >> 5 & 1) >> 2) & 7) << 26) | (a & 0x03FFFFE0u);
    if (dst >= 0x10000000u && dst < 0x14000000u) {
        if (!(dst & 0x01800000u) && (src[0] >> 29) == 7) ta_vtx(src);
        else { ev(0x7A000000u ^ dst); for (int i = 0; i < 8; i++) ev(src[i]); }
        return;
    }
    if (LIKELY(MEM_STORE_FAST(dst))) { memcpy(MEM_RAM_PTR(dst), src, 32); g_cpu.mem_stores += 8; return; }
    for (int i = 0; i < 8; i++) mem_write32(dst + i * 4, src[i]);
}
static void op_stub(Sh4 *c, u16 op) { (void)op; c->pc -= 2; c->slice_left += 1; g_steps++; }

static void w32(u32 off, u32 v) { memcpy(g_ram_arr + (off & (RAM_SIZE - 1)), &v, 4); }
static void w16(u32 off, u16 v) { memcpy(g_ram_arr + (off & (RAM_SIZE - 1)), &v, 2); }
#define PR_TARGET 0x8C100000u
typedef struct { u32 n, h[96], end_pc; } Trace;
static u32 state_hash(const Sh4 *c) {
    u32 h = 2166136261u;
#define HH(x) h = (h ^ (u32)(x)) * 16777619u
    for (int i = 0; i < 16; i++) { HH(c->r[i]); HH(c->fr[i]); HH(c->xf[i]); HH(g_sq[i]); }
    HH(c->pc); HH(c->pr); HH(c->sr); HH(c->fpul); HH(c->fpscr); HH(c->gbr); HH(c->mach); HH(c->macl);
    HH(c->slice_left); HH(c->mem_stores); HH(c->code_gen); HH(c->irq_dirty); HH(g_ev); HH(g_steps); HH(g_open);
#undef HH
    return h;
}
static int is_entry(u32 pc) {
    return pc == TX_ENTRY || pc == TX_STRIP || pc == TX_VERT || pc == TX_ENV || pc == TX_ESTRIP || pc == TX_EVERT;
}
static void run_case(int run, int fused, const Sh4 *c0, const u32 *sq0, u32 qa, u32 qb, const u32 *z0, const NjOut *out, u32 slice_seed, Trace *t) {
    Sh4 *c = &g_cpu;
    *c = *c0;
    memcpy(g_sq, sq0, sizeof g_sq);
    g_p4[0][14] = qa; g_p4[0][15] = qb;
    g_ev = 2166136261u; g_steps = 0; g_open = 0; g_run = run; g_sntn[run] = 0;
    memcpy(g_z[run], z0, 8);
    g_tx_fused = fused;
    g_nj_out = *out;
    u32 ss = slice_seed | 1;
    t->n = 0;
    for (int calls = 0; calls < 120; calls++) {
        const u32 st0 = g_steps;
        nj_tex_strips(c);
        if (t->n < 96) t->h[t->n] = state_hash(c);
        t->n++;
        if (c->pc == PR_TARGET || !is_entry(c->pc)) break;
        if (g_steps != st0) {                        /* nothing fitted: the next slice */
            ss ^= ss << 13; ss ^= ss >> 17; ss ^= ss << 5;
            c->slice_left = (ss & 7) == 0 ? 1 << 20 : 10 + (s32)(ss >> 8) % 900;
        }
    }
    t->end_pc = c->pc;
}
/* what run 1 sent against run 0: whole strips missing, tris of them */
static int sent_differs(u32 tris, u32 *strips) {
    u32 j = 0, left = 0;
    if (g_sntn[0] >= SNT_MAX) return 0;     /* a count of 0 or 1: the strip that never ends */
    for (u32 i = 0, e; i < g_sntn[0]; i = e + 1) {
        for (e = i; e + 1 < g_sntn[0] && !(g_snt[0][e][0] >> 28 & 1); e++) {}
        const u32 m = e + 1 - i;
        if (j + m <= g_sntn[1] && !memcmp(g_snt[0][i], g_snt[1][j], 32 * m)) j += m;
        else { left += m >= 2 ? m - 2 : 0x10000u; ++*strips; }
    }
    return (j != g_sntn[1]) | (left != tris) << 1 | (memcmp(g_z[0], g_z[1], 8) != 0) << 2;
}
static u8 *g_t, *g_r;
static u8 g_cl0[RAM_SIZE >> 5], g_cl1[RAM_SIZE >> 5];

enum { K_PLAIN, K_ENV, K_FIXED, K_FIX_ODD, K_BIT15, K_LONG, K_TWO, K_OVER, K_FIFO_END, K_SLICE, K_WATCH, K_IRQ, K_NOTFAST, K_STRIP_ENTRY, K_DEEP, K_N };
static const char *const k_kname[K_N] = {"plain", "env", "fixed", "fixed_odd", "bit15", "long", "strip_of_2", "lists_over_the_counter",
    "fifo_end", "slices", "watched_counter", "irq", "not_the_fast_ta", "entered_at_a_strip", "depths_added"};
static int k_need(int k) { return k == K_IRQ || k == K_NOTFAST ? 1 : k == K_WATCH || k == K_FIX_ODD ? 2 : 0; }   /* 1 never, 2 whatever */

int main(int argc, char **argv) {
    const int ncase = argc > 1 ? atoi(argv[1]) : 2000;
    const u32 seed = argc > 2 ? (u32)strtoul(argv[2], 0, 0) : 20261224u;
    g_plant = argc > 3 ? atoi(argv[3]) : 0;
    g_seed = seed;
    u64 qbad = questions(ncase * 10, 0);
    const u64 outs = g_outs, ins_n = g_ins;
    const u32 seed1 = g_seed;
    qbad += questions(ncase * 10, 1);
    g_seed = seed1;
    qbad += reach_3d();
    g_t = malloc(RAM_SIZE); g_r = malloc(RAM_SIZE);
    if (!g_t || !g_r) { printf("offscreen: FAIL out of memory\n"); return 1; }
    for (u32 i = 0; i < 65536; i++) g_ops[i] = op_stub;
    for (u32 i = 0; i < RAM_SIZE; i += 4) w32(i, rnd());
    memset(g_ram_arr + RAM_SIZE, RAM_PAD_FILL, RAM_PAD);
    u64 bad = 0, kind_n[K_N] = {0}, kind_out[K_N] = {0}, strips = 0, tris = 0, ended = 0;
    for (int k = 0; k < ncase && !(g_plant && (bad || qbad)); k++) {
        int kinds[K_N] = {0};
        Sh4 c0;
        memset(&c0, 0, sizeof c0);
        const u32 A = 0x140000u + (rn(0xC00) << 12);
        for (u32 i = 0; i < 0x10000u; i += 4) w32(A + i, rnd());
        const u32 M0 = (u32[]){0x8C000000u, 0x0C000000u, 0xAC000000u, 0x8D000000u}[rn(8) < 6 ? 0 : rn(4)];
        const u32 V = 8 + rn(56), il = A + 0x1000u + 2 * rn(64), ul = A + 0x5000u + 2 * rn(64), ct = A + 0x4000u + 4 * rn(64),
                  vb = A + 0x9000u + 4 * rn(64), nm = A + 0xB000u + 4 * rn(64), ms = A + 0x100u + 4 * rn(16), stk = A + 0x800u + 4 * rn(16);
        u32 gbr = 0x8C8FFE00u, fixed = 0;
        const int env = rn(3) == 0, arena = rn(6) == 0;
        if (arena) gbr = M0 | (A + 0x3000u + 4 * rn(128));
        const u32 nb = 1 + rn(12), pf = rn(100);
        if (pf < 12) fixed = 3; else if (pf < 20) fixed = 4; else if (pf < 23) fixed = 2 + rn(6);
        else if (pf < 27) fixed = (u32[]){1, 0x7FFF, 0x8000, 0x10000, 0x08000000u, 0x08888889u, 0xFFFFFFFFu}[rn(7)];
        if (fixed) kinds[fixed < 8 && fixed > 1 ? K_FIXED : K_FIX_ODD] = 1;
        /* the points: depths in front of the near plane, all of them drawn from [-4, V + 4) */
        NjOut out = {.on = 1, .zlo = 0xFFFFFFFFu};
        const f32 deep = rn(2) ? 1.0f : 0.01f;
        for (s32 i = -4; i < (s32)V + 4; i++) {
            const u32 w = f2b((0.0005f + (f32)rn(100000) / 100001.0f * 0.999f) * deep);
            w32(vb + 16 * (u32)i + 8, w);
            if (w < out.zlo) out.zlo = w;
            if (w > out.zhi) out.zhi = w;
        }
        w16(ms + 2, (u16)nb); w32(ms + 4, M0 | il); w32(ms + 20, M0 | ul);
        w32(gbr + 56, M0 | ct); w32(gbr + 60, M0 | vb); w32(gbr + 84, fixed);
        w32(0x038F10u, 0x3B808083u); w32(0x038F14u, 0x3F000000u);
        u32 n_first = 0, p = il, cw[12] = {0};     /* cw: where in the list each strip's count is */
        const int lng = rn(12) == 0;
        for (u32 s = 0; s < nb; s++) {
            u32 n = 2 + rn(24);
            const u32 pn = rn(300);
            if (pn < 3) n = 1; else if (pn < 6) n = 0; else if (pn < 60) n |= 0x8000u;
            if (lng && rn(3) == 0) n = 200 + rn(200);
            if ((n & 0x7FFFu) > 257) kinds[K_LONG] = 1;
            if (n & 0x8000u && !fixed) kinds[K_BIT15] = 1;
            if (n == 2 && !fixed) kinds[K_TWO] = 1;
            cw[s] = p - il;
            if (!fixed) { w16(p, (u16)n); p += 2; }
            const u32 cnt = fixed ? (fixed < 400 ? fixed : 8) : n & 0x7FFFu;
            if (!s) n_first = cnt;
            for (u32 i = 0; i < cnt && p < A + 0x2F00u; i++, p += 2) w16(p, (u16)(s16)((s32)rn(V + 8) - 4));
        }
        if (arena && rn(2)) {      /* a list over the counter's word */
            const u32 g = gbr + 68u, what = rn(4);
            u32 col = ct;
            if (what < 2) {        /* the index list, anywhere or with a later strip's count just on it */
                const u32 to = (what || fixed || nb == 1 ? g - 2 * rn(p - il) : g - cw[1 + rn(nb - 1)]) & (RAM_SIZE - 2);
                memmove(g_ram_arr + to, g_ram_arr + il, p - il);
                w32(ms + 4, M0 | to);
            } else if (what == 2) w32(ms + 20, M0 | (g - 4 * rn(p - il)));
            else col = g - 4 * (u32)ram_rds(g_ram_arr + p - 2 - 2 * rn(2));    /* the colour of one of the last two points */
            w32(gbr + 56, M0 | col); w32(gbr + 60, M0 | vb); w32(gbr + 84, fixed);
            kinds[K_OVER] = 1;
        }
        u32 r14 = 0xE0000000u | rn(2) << 25 | 32 * rn(0x30000), qa = 0x10, qb = 0x10;
        if (rn(10) == 0) { r14 = 0xE0800000u - 32 * (1 + rn(80)); kinds[K_FIFO_END] = 1; }
        if (rn(60) == 0) r14 += 4 * (1 + rn(7));
        if (rn(40) == 0) { if (rn(2)) qa = 0x0C; else qb = 0x0C; kinds[K_NOTFAST] = 1; }
        g_vf = rn(40) != 0;
        if (!g_vf) kinds[K_NOTFAST] = 1;
        if (kinds[K_NOTFAST]) r14 = 0xE0000000u | (A + 0x18000u + 32 * rn(0x100));
        memset(g_cl0, 0, sizeof g_cl0);
        if (rn(30) == 0) { g_cl0[(gbr + 68u & (RAM_SIZE - 1)) >> 5] = (u8)(1u << rn(8)); kinds[K_WATCH] = 1; }
        for (int i = 0; i < 14; i++) c0.r[i] = rnd();   /* so that a register wrongly kept shows */
        c0.r[2] = M0 | ms; c0.r[4] = M0 | (A + 0x200u); w32(A + 0x204u, M0 | nm);
        c0.r[6] = env ? 0x00400000u : rnd() & ~0x00400000u;
        kinds[K_ENV] = env;
        c0.r[14] = r14; c0.r[15] = M0 | (stk + 0x40u);
        for (int i = 0; i < 16; i++) { c0.fr[i] = rnd(); c0.xf[i] = f2b((f32)(s32)rn(2000) / 1000.0f - 1.0f); }
        for (u32 i = 0; i < 12 * (V + 8); i += 4) w32(nm - 48 + i, f2b((f32)(s32)rn(2000) / 1000.0f - 1.0f));
        c0.gbr = gbr; c0.pc = TX_ENTRY; c0.pr = PR_TARGET; c0.sr = 0x40000000u | (rnd() & 1);
        c0.fpscr = 0x00040001u; c0.fpul = rnd();
        c0.slice_left = rn(10) < 5 ? 1 << 20 : 10 + (s32)rn(1500);
        if (rn(5) == 0) {      /* slices at the first strip's cost */
            const s32 head = fixed ? 5 : 6;
            c0.slice_left = (env ? 3 + 9 + head + 5 + 39 * (s32)n_first : 14 + head + 5 + 30 * (s32)n_first) + (s32)rn(5) - 2;
            if (c0.slice_left < 20) c0.slice_left = 20;
        }
        if (c0.slice_left < 1 << 20) kinds[K_SLICE] = 1;
        if (rn(8) == 0) {      /* at a strip head, as after a slice's end */
            c0.pc = env ? TX_ESTRIP : TX_STRIP;
            c0.r[8] = ram_rdw(g_ram_arr + ms + 4); c0.r[9] = M0 | vb; c0.r[3] = M0 | ct; c0.r[1] = env ? M0 | nm : ram_rdw(g_ram_arr + ms + 20);
            c0.fr[11] = 0x3B808083u;
            w32(gbr + 68, nb);
            w32(stk + 0x40u, rnd());
            kinds[K_STRIP_ENTRY] = 1;
        }
        c0.irq_dirty = rn(50) == 0;
        if (c0.irq_dirty) kinds[K_IRQ] = 1;
        c0.mem_stores = rnd(); c0.code_gen = rnd();
        u32 sq0[16], z0[2] = {0xFFFFFFFFu, 0};
        for (int i = 0; i < 16; i++) sq0[i] = rnd();
        const u32 slice_seed = rnd(), pz = rn(4);
        if (pz == 1) { z0[0] = out.zlo; z0[1] = out.zhi; }
        else if (pz == 2) { z0[0] = out.zlo + 1; z0[1] = 0x3F800000u; }
        else if (pz == 3) { z0[0] = 0x00800000u; z0[1] = out.zhi - (out.zhi > 0x00800000u); }
        if (pz != 1) kinds[K_DEEP] = 1;
        int any = 0;
        for (int i = K_ENV; i < K_DEEP; i++) any |= kinds[i];
        kinds[K_PLAIN] = !any;
        /* lists that go on over other words, with indices of points that are not the model's: the states alone */
        int ins = !fixed || fixed < 8;
        {
            u32 q = ram_rdw(g_ram_arr + ms + 4) & (RAM_SIZE - 2);
            for (u32 s = 0; s < nb && ins; s++) {
                u32 n = fixed;
                if (!fixed) { n = (u32)ram_rds(g_ram_arr + q) & 0x7FFFu; q += 2; }
                if (n < 2 || n > 2000) ins = 0;
                for (; n && ins; n--, q += 2) if ((u32)(ram_rds(g_ram_arr + q) + 4) >= V + 8) ins = 0;
            }
        }
        memcpy(g_t, g_ram_arr, RAM_SIZE);
        const NjOut off = {0};
        Trace a, b;
        memcpy(g_code_line, g_cl0, sizeof g_cl0);
        run_case(0, rn(3) != 0, &c0, sq0, qa, qb, z0, &off, slice_seed, &a);
        const Sh4 cold = g_cpu;
        memcpy(g_r, g_ram_arr, RAM_SIZE);
        memcpy(g_cl1, g_code_line, sizeof g_cl1);
        memcpy(g_ram_arr, g_t, RAM_SIZE);
        memcpy(g_code_line, g_cl0, sizeof g_cl0);
        run_case(1, 1, &c0, sq0, qa, qb, z0, &out, slice_seed, &b);
        int why = 0;
        u32 gone = 0;
        /* (the segments and the fused form leave a native at other places: the returns are compared only for a run of one) */
        if (a.end_pc != b.end_pc || (a.n == 1 && b.n == 1 && a.h[0] != b.h[0])) why |= 1;
        if (memcmp(&cold.r, &g_cpu.r, sizeof cold.r) || memcmp(&cold.fr, &g_cpu.fr, sizeof cold.fr) || cold.fpul != g_cpu.fpul ||
            cold.sr != g_cpu.sr || cold.mem_stores != g_cpu.mem_stores || cold.code_gen != g_cpu.code_gen) why |= 2;
        if (a.n == b.n && memcmp(a.h, b.h, 4 * (a.n < 96 ? a.n : 96))) why |= 4;
        if (memcmp(g_r, g_ram_arr, RAM_SIZE)) why |= 8;
        if (memcmp(g_cl1, g_code_line, sizeof g_cl1)) why |= 16;
        if (ins) why |= sent_differs(g_nj_out.tris, &gone) << 5;
        if (why && bad++ < 8) {
            printf("MISMATCH case %d, kinds %X: env %d fixed %X nb %u gbr %08X r14 %08X slice %d returns %u / %u end pc %08X / %08X\n", k, why, env, fixed,
                   nb, gbr, r14, (int)c0.slice_left, a.n, b.n, a.end_pc, b.end_pc);
            u32 first = 0;
            while (first < a.n && first < b.n && first < 96 && a.h[first] == b.h[first]) first++;
            printf("   first differing return %u, sent %u / %u\n", first, g_sntn[0], g_sntn[1]);
            for (int i = 0; i < 16; i++) if (cold.r[i] != g_cpu.r[i]) printf("   r%d %08X / %08X\n", i, cold.r[i], g_cpu.r[i]);
            for (int i = 0; i < 16; i++) if (cold.fr[i] != g_cpu.fr[i]) printf("   fr%d %08X / %08X\n", i, cold.fr[i], g_cpu.fr[i]);
            if (cold.fpul != g_cpu.fpul) printf("   fpul %08X / %08X\n", cold.fpul, g_cpu.fpul);
            if (cold.slice_left != g_cpu.slice_left) printf("   slice %d / %d\n", (int)cold.slice_left, (int)g_cpu.slice_left);
            if (cold.mem_stores != g_cpu.mem_stores) printf("   stores +%u / +%u\n", cold.mem_stores - c0.mem_stores, g_cpu.mem_stores - c0.mem_stores);
        }
        strips += gone;
        tris += g_nj_out.tris;
        if (a.end_pc == PR_TARGET) ended++;
        for (int i = 0; i < K_N; i++) if (kinds[i]) { kind_n[i]++; if (g_nj_out.tris) kind_out[i]++; }
    }
    int cells = outs > 100 && ins_n > 100 && g_outs - outs > 100 && g_ins - ins_n > 100;
    printf("  the question: %llu models outside, %llu not, wrong %llu; cells (cases / with strips left out):", (unsigned long long)g_outs,
           (unsigned long long)g_ins, (unsigned long long)qbad);
    for (int i = 0; i < K_N; i++) {
        const int ok = kind_n[i] && (k_need(i) == 2 || (kind_out[i] != 0) == (k_need(i) == 0));
        printf(" %s %llu/%llu%s", k_kname[i], (unsigned long long)kind_n[i], (unsigned long long)kind_out[i], ok ? "" : " (!)");
        cells &= ok;
    }
    printf("\n");
    const int ok = g_plant ? bad + qbad > 0 : !bad && !qbad && cells;
    printf("offscreen: %s%s %d cases, %llu mismatches; %llu strips, %llu triangles left out, %llu cases to the return\n", ok ? "OK" : "FAIL",
           g_plant ? " (a planted fault)" : "", ncase, (unsigned long long)(bad + qbad), (unsigned long long)strips, (unsigned long long)tris,
           (unsigned long long)ended);
    return !ok;
}

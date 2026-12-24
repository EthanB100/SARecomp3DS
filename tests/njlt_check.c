/* The forged test of the lighting's clamp in integer (host only, no game data; core natives/ninja_native.h
 * NJD_LTCLAMP): the palette lighting nj_light (source/core/natives/ninja_native.c, included here) run on constructed
 * states twice from the same start, with g_nj_draw = 0 (every palette position clamped on the float, lut_index) and
 * NJD_LTCLAMP (one conversion and the clamp in integer, lt_clamp_loop), and everything compared: at every return of
 * the native the registers, T, fr, xf, fpul, pc, pr, the slice, the store counter, code_gen, irq_dirty, both store
 * queues and QACR, and a hash of every slow access in order; after the case all 16 MB of RAM and the code-line table.
 *
 * The states: an arena of random bytes with a model (its normals and their count), a material, a vertex buffer, the
 * palette (LUT) and gbr's words; entries at the native's head (the light vector and 127.5 from their fixed addresses,
 * the matrix in xf; specular or not) or at its loop head and tail with forged registers (r2, r5, r7 of 0, negative,
 * odd, large; r8 and r9 anywhere, unaligned; r10 not 3, r11 0, 0x800 or other, r12 not 255; fr7, fr8-fr11, fr12-fr15
 * random); positions spread over -60 to 320 (both clamps), with NaNs (in a normal, in the light, in 127.5), each
 * infinity, sums that overflow (127.5 replaced by numbers near the largest float), denormals; the normals over the
 * vertex buffer's outputs or over the offset-colour table, the two outputs over each other, the LUT over an output;
 * watched lines at the outputs; slices random and at the loop's edges; the host FPU in round to nearest and toward
 * zero, with and without flush to zero; and a boot sample that failed (the clamp must then stay off).
 *
 *   clang -O2 -std=gnu11 -w -ffp-contract=off -Isource -DSA_FAST_UNTIMED -DSA_FAST_SLICES -DSA_FAST_LINKS
 *         -DSA_FAST_CLINKS -DNO_DRAWGLUE tests/njlt_check.c -o build/tests/njlt.exe
 *   build/tests/njlt.exe CASES [SEED] [PLANT]
 * PLANT k builds in a planted fault (ninja_native.c NJ_PLANT_LT): 21 the recount of a batch with a NaN skipped, 22 the
 * overlap test left out. The run must then report mismatches. Last line: "njlt: OK ..." (exit 0) or "njlt: FAIL ..."
 * (exit 1). With no plant the line also says whether every kind of case was reached as it must be (the cells). */
static int g_plant;
#define NJ_PLANT_LT(k) (g_plant == (k))
#include "core/natives/ninja_native.c"
#include <stdio.h>
#include <stdlib.h>
#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64)
#include <xmmintrin.h>
#define NJLT_SETCSR(x) _mm_setcsr(x)
#else
#define NJLT_SETCSR(x) ((void)(x))   /* not x86: every case runs in the build's FPU mode (the mode cells only named) */
#endif

_Alignas(64) u8 g_ram_arr[RAM_SIZE + RAM_PAD];   /* as the runner's: the RAM sink assumes 32-byte lines */
u8 g_code_line[RAM_SIZE >> 5];
u32 g_sq[16];
u32 g_p4[256][64];
Sh4 g_cpu;
OpFn g_ops[65536];
int g_ta_direct = 1;
int g_nj_draw, g_nj_clip;
int g_nj_lt_ok;
u64 g_rl_hits[3];
int (*g_rl_hook)(Sh4 *c, const struct Sh4RetLink *e);
void recomp_rl_miss_k2(Sh4 *c) { (void)c; }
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
int ta_strip_fast(void) { return 0; }
int ta_strip_vertex(const u32 *p) { (void)p; return 0; }
int ta_strips(const u32 (*w)[8], const u32 *len, u32 k) { (void)w; (void)len; (void)k; return 0; }
int g_ta_stripjob, g_ta_stripidx;
u32 (*ta_strips_room(u32 **len))[8] { (void)len; return NULL; }
NjOut g_nj_out;
int ta_tris_open(TaTris *t) { (void)t; return 0; }
void ta_tris_close(const TaTris *t, u32 nv, u32 nt) { (void)t; (void)nv; (void)nt; }
void ta_tris_hash(const u32 *o, u32 n) { (void)o; (void)n; }
int g_state_extra;

static u32 g_ev;        /* the event log's hash: slow accesses */
static u32 g_steps;     /* stub interpreter steps (nothing fitted) */
static inline void ev(u32 x) { g_ev = (g_ev ^ x) * 16777619u; }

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
    if (((a & 0x1FFFFFFFu) >> 16) == 0x005Fu) g_cpu.irq_dirty = 1;
    return 1;
}
void mem_sq_flush(u32 a) { ev(0x5F000000u ^ a); }
static void op_stub(Sh4 *c, u16 op) { (void)op; c->pc -= 2; c->slice_left += 1; g_steps++; }

static u32 g_seed = 1;
static u32 rnd(void) { g_seed ^= g_seed << 13; g_seed ^= g_seed >> 17; g_seed ^= g_seed << 5; return g_seed; }
static u32 rn(u32 n) { return rnd() % n; }
static f32 rf(f32 lo, f32 hi) { return lo + (hi - lo) * (f32)(rnd() >> 8) * (1.0f / 16777216.0f); }
static void w32(u32 off, u32 v) { memcpy(g_ram_arr + (off & (RAM_SIZE - 1)), &v, 4); }
static void wf(u32 off, f32 f) { w32(off, f2u(f)); }

#define PR_TARGET 0x8C100000u
typedef struct { u32 n, h[64]; u32 end_pc; } Trace;

static u32 state_hash(const Sh4 *c) {
    u32 h = 2166136261u;
#define HH(x) h = (h ^ (u32)(x)) * 16777619u
    for (int i = 0; i < 16; i++) HH(c->r[i]);
    for (int i = 0; i < 16; i++) HH(c->fr[i]);
    for (int i = 0; i < 16; i++) HH(c->xf[i]);
    HH(c->pc); HH(c->pr); HH(c->sr); HH(c->fpul); HH(c->fpscr); HH(c->gbr); HH(c->mach); HH(c->macl);
    HH(c->slice_left); HH(c->mem_stores); HH(c->code_gen); HH(c->irq_dirty); HH(c->native_insns);
    for (int i = 0; i < 16; i++) HH(g_sq[i]);
    HH(g_p4[0][14]); HH(g_p4[0][15]); HH(g_ev); HH(g_steps);
#undef HH
    return h;
}

static int is_entry(u32 pc) { return pc == LT_ENTRY || pc == LT_LOOP || pc == LT_TAIL; }

static u64 g_new_runs, g_new_recounts, g_new_ovl;   /* the clamp's batches in the current run (its counters) */
static void run_case(int mode, const Sh4 *c0, u32 slice_seed, Trace *t) {
    Sh4 *c = &g_cpu;
    *c = *c0;
    g_ev = 2166136261u; g_steps = 0;
    g_nj_draw = mode ? NJD_LTCLAMP : 0;
    const u64 r0 = g_dn[0][DN_LTC_RUN], q0 = g_dn[0][DN_LTC_RECOUNT], o0 = g_dn[0][DN_LTC_NOK_OVL];
    u32 ss = slice_seed | 1;
    t->n = 0;
    for (int calls = 0; calls < 60; calls++) {
        const u32 st0 = g_steps;
        nj_light(c);
        if (t->n < 64) t->h[t->n] = state_hash(c);
        t->n++;
        if (c->pc == PR_TARGET) break;
        if (!is_entry(c->pc)) break;                 /* a mid-segment exit (a watched store) */
        if (g_steps != st0 || (ss & 3) == 0) {       /* nothing fitted: the next slice; or a new slice now and then */
            ss ^= ss << 13; ss ^= ss >> 17; ss ^= ss << 5;
            c->slice_left = (ss & 7) == 0 ? 1 << 20 : 30 + (s32)(ss >> 8) % 700;
        }
    }
    t->end_pc = c->pc;
    g_new_runs = g_dn[0][DN_LTC_RUN] - r0;
    g_new_recounts = g_dn[0][DN_LTC_RECOUNT] - q0;
    g_new_ovl = g_dn[0][DN_LTC_NOK_OVL] - o0;
}

/* the cells: kinds of case. need 0: the clamp ran in some of its cases; 1: never (it must stay off); 2: the clamp
 * recounted in some of its cases; 3: a batch was left to the first pass for an overlap in some of its cases; 4: only
 * reached */
enum { K_PLAIN, K_ENTRY, K_LOOP, K_TAIL, K_SPEC, K_NAN_N, K_NAN_L, K_NAN_K, K_INF_P, K_INF_N, K_OVF, K_DEN, K_OV_NV,
       K_OV_NT, K_OV_OO, K_LUT_OV, K_WATCH, K_UNAL, K_R10, K_R11, K_R12, K_R7, K_FR15, K_RN, K_RZ, K_FTZ, K_BADSAMPLE,
       K_SLICE_SMALL, K_N };
static const char *const k_kname[K_N] = {
    "plain", "entry", "loop", "tail", "specular", "nan_normal", "nan_light", "nan_127.5", "inf_pos", "inf_neg",
    "overflow", "denormal", "normals_over_vbuf", "normals_over_table", "outputs_over_each_other", "lut_over_output",
    "watched_output", "unaligned", "r10_not_3", "r11_other", "r12_not_255", "r7_edge", "fr15_not_0", "round_nearest",
    "round_zero", "ftz_daz", "sample_failed", "slice_small"};
static const char k_need[K_N + 1] = "0004022222203330444444000014";   /* one digit a cell, in k_kname's order */

static u8 *g_t, *g_r;                                /* the case's RAM, the first run's result */
static u8 g_cl0[RAM_SIZE >> 5], g_cl1[RAM_SIZE >> 5];

int main(int argc, char **argv) {
    const int ncase = argc > 1 ? atoi(argv[1]) : 2000;
    const u32 seed = argc > 2 ? (u32)strtoul(argv[2], 0, 0) : 20261117u;
    g_plant = argc > 3 ? atoi(argv[3]) : 0;
    g_seed = seed;
    g_t = malloc(RAM_SIZE); g_r = malloc(RAM_SIZE);
    if (!g_t || !g_r) { printf("njlt: FAIL out of memory\n"); return 1; }
    {   /* the boot sample, as native_lookup makes it */
        int n;
        const int good = lt_clamp_sample(&n);
        printf("njlt: boot sample %d of %d\n", good, n);
        if (good != n) { printf("njlt: FAIL the boot sample\n"); return 1; }
    }
    for (u32 i = 0; i < 65536; i++) g_ops[i] = op_stub;
    for (u32 i = 0; i < RAM_SIZE; i += 4) { u32 v = rnd(); memcpy(g_ram_arr + i, &v, 4); }
    memset(g_ram_arr + RAM_SIZE, RAM_PAD_FILL, RAM_PAD);
    u64 bad = 0, ran_cases = 0, ran_batches = 0, rec_cases = 0, ended = 0, multi = 0, dtrace = 0, dram = 0, dcl = 0;
    u64 kind_n[K_N] = {0}, kind_ran[K_N] = {0}, kind_rec[K_N] = {0}, kind_ovl[K_N] = {0};
    int ran = 0;
    for (int k = 0; k < ncase && !(g_plant && bad); k++) {   /* (a planted fault: found once is found) */
        ran = k + 1;
        int kinds[K_N] = {0};
        Sh4 c0;
        memset(&c0, 0, sizeof c0);
        u32 A = 0x100000u + (rn(0xE00) << 12);
        if (rn(20) == 0) A = 0xFC0000u + (rn(0x20) << 12);
        if (A + 0x20000u > RAM_SIZE) A = RAM_SIZE - 0x20000u;
        for (u32 i = 0; i < 0x20000u; i += 4) w32(A + i, rnd());
        const u32 mir[4] = {0x8C000000u, 0x0C000000u, 0xAC000000u, 0x8D000000u};
        const u32 M0 = mir[rn(8) < 6 ? 0 : rn(4)];
        const u32 TBL = 0x03D760u;                           /* the offset-colour table: r9 at the head */
        /* the numbers: the light (object space after xf), 127.5, the normals */
        const u32 pk = rn(100);
        f32 kk = 127.5f;
        if (pk < 4) { kk = u2f(0x7FC00000u | rnd()); kinds[K_NAN_K] = 1; }
        else if (pk < 9) { kk = rf(1e37f, 3.4e38f); kinds[K_OVF] = 1; }
        else if (pk < 12) kk = rf(-300.0f, 300.0f);
        f32 L[3] = {rf(-2.5f, 2.5f), rf(-2.5f, 2.5f), rf(-2.5f, 2.5f)};
        if (rn(40) == 0) { L[rn(3)] = u2f(0x7FC00000u | rnd()); kinds[K_NAN_L] = 1; }
        const u32 npt = rn(10) == 0 ? (u32[]){0, 1, 2, 3, 0xFFFFFFFFu, 0x80000000u, 0x7FFFFFFFu, 400}[rn(8)] : 1 + rn(160);
        if (npt > 0x10000u) kinds[K_R7] = 1;
        const u32 nn = npt < 400 ? npt + 2 : 402;            /* normals written (a pass may read one past the count) */
        u32 nrm = A + 0x8000u + 4 * rn(256), vb = A + 0x2000u + 4 * rn(64), lut = A + 0x10000u + 8 * rn(32);
        const u32 po = rn(100);
        u32 tbl = TBL;
        if (po < 7) { nrm = (vb + 12 + 32 * rn(nn) - 4 * rn(80)) & ~3u; kinds[K_OV_NV] = 1; }
        else if (po < 14) { nrm = (TBL + 8 * rn(nn) - 4 * rn(80)) & ~3u; kinds[K_OV_NT] = 1; }
        else if (po < 21) { vb = (TBL - 12 + 4 * rn(8 * nn) - 4 * rn(40)) & ~3u; kinds[K_OV_OO] = 1; }
        else if (po < 26) { lut = (vb + 12 + 4 * rn(8 * nn) - 4 * rn(512)) & ~3u; kinds[K_LUT_OV] = 1; }
        else if (po >= 40) kinds[K_PLAIN] = 1;
        {   /* the normals */
            const u32 pn = rn(100);
            for (u32 i = 0; i < 3 * nn; i++) {
                f32 v = rf(-1.2f, 1.2f);
                if (pn < 8 && rn(40) == 0) { v = u2f((rn(2) << 31) | 0x7F800000u | (1 + rn(0x7FFFFF))); kinds[K_NAN_N] = 1; }
                else if (pn >= 8 && pn < 13 && rn(40) == 0) { v = u2f(0x7F800000u); kinds[K_INF_P] = 1; }
                else if (pn >= 13 && pn < 18 && rn(40) == 0) { v = u2f(0xFF800000u); kinds[K_INF_N] = 1; }
                else if (pn >= 18 && pn < 22 && rn(8) == 0) { v = u2f((rn(2) << 31) | rn(0x800000)); kinds[K_DEN] = 1; }
                wf(nrm + 4 * i, v);
            }
        }
        /* the matrix's first three columns and the light: object space */
        for (int i = 0; i < 16; i++) c0.xf[i] = f2u(rf(-1.0f, 1.0f));
        wf(0x038F24u, L[0]); wf(0x038F28u, L[1]); wf(0x038F2Cu, L[2]);
        wf(0x038F18u, kk);
        /* gbr's words, the material, the model */
        const u32 gbr = M0 | (A + 0x18000u + 4 * rn(64));
        const u32 mat = A + 0x100u, mdl = A + 0x200u;
        w32(gbr + 52, M0 | mat); w32(gbr + 60, M0 | vb); w32(gbr + 88, M0 | lut);
        const u32 pa = rn(3);
        w32(gbr + 44, pa == 0 ? 0x00080000u | (rnd() & 0xFFF7FFFFu) : rnd() & ~0x00080000u);
        w32(mat + 4, pa == 1 ? 0 : 1 + rn(0xFFFF));
        if (pa == 2) kinds[K_SPEC] = 1;
        w32(mdl + 4, M0 | nrm); w32(mdl + 8, npt);
        c0.r[4] = M0 | mdl;
        for (int i = 0; i < 16; i++) if (i != 4) c0.r[i] = rnd();
        for (int i = 0; i < 16; i++) c0.fr[i] = rnd();
        c0.gbr = gbr; c0.pc = LT_ENTRY; c0.pr = PR_TARGET; c0.sr = 0x40000000u | (rnd() & 1);
        c0.fpscr = 0x00040001u; c0.fpul = rnd();
        kinds[K_ENTRY] = 1;
        const u32 pe = rn(100);
        if (pe < 35) {   /* the loop head (or the tail) with forged registers */
            kinds[K_ENTRY] = 0;
            c0.pc = pe < 31 ? LT_LOOP : LT_TAIL;
            kinds[c0.pc == LT_LOOP ? K_LOOP : K_TAIL] = 1;
            c0.r[2] = M0 | (nrm + 12); c0.r[5] = M0 | lut; c0.r[8] = M0 | (vb + 12); c0.r[9] = M0 | tbl;
            c0.r[7] = rn(6) == 0 ? (u32[]){0, 1, 2, 0xFFFFFFFFu, 0x80000000u, 0x7FFFFFFFu}[rn(6)] : rn(200);
            if (c0.r[7] == 0 || c0.r[7] > 0x10000u) kinds[K_R7] = 1;
            c0.r[10] = 3; c0.r[11] = rn(2) ? 0x800u : 0; c0.r[12] = 255;
            if (rn(25) == 0) { c0.r[10] = rn(8); if (c0.r[10] != 3) kinds[K_R10] = 1; }
            if (rn(25) == 0) { c0.r[11] = (u32[]){4, 0x7FC, 0x1000, 2}[rn(4)]; kinds[K_R11] = 1; }
            if (rn(25) == 0) { c0.r[12] = 254 + 2 * rn(2); kinds[K_R12] = 1; }
            if (rn(25) == 0) { c0.r[(u32[]){2, 8, 9, 5}[rn(4)]] += 1 + rn(3); kinds[K_UNAL] = 1; }
            c0.fr[7] = f2u(kk);
            for (int i = 8; i < 11; i++) c0.fr[i] = f2u(rf(-1.2f, 1.2f));
            c0.fr[11] = rn(4) ? 0x3F800000u : f2u(rf(-2.0f, 2.0f));
            for (int i = 12; i < 15; i++) c0.fr[i] = f2u(rf(-2.5f, 2.5f));
            c0.fr[15] = rn(4) ? 0 : f2u(rf(-1.0f, 1.0f));
            if (c0.fr[15]) kinds[K_FR15] = 1;
        }
        c0.slice_left = rn(10) < 4 ? 1 << 20 : 30 + (s32)rn(700);
        if (rn(10) == 0) { c0.slice_left = 40 + (s32)rn(60); kinds[K_SLICE_SMALL] = 1; }
        c0.mem_stores = rnd(); c0.code_gen = rnd();
        memset(g_cl0, 0, sizeof g_cl0);
        if (rn(12) == 0) {   /* a watched line at an output */
            const u32 o = rn(2) ? vb + 12 + 32 * rn(nn / 2 + 1) : tbl + 8 * rn(nn / 2 + 1);
            g_cl0[(o & (RAM_SIZE - 1)) >> 5] = (u8)(1u << ((o >> 2) & 7));
            kinds[K_WATCH] = 1;
        }
        const u32 pf = rn(4);   /* the host FPU: round to nearest or toward zero, flush to zero or not */
        const u32 csr = 0x1F80u | (pf & 1 ? 0x6000u : 0) | (pf & 2 ? 0x8040u : 0);
        kinds[pf & 1 ? K_RZ : K_RN] = 1;
        if (pf & 2) kinds[K_FTZ] = 1;
        g_nj_lt_ok = 1;
        if (rn(25) == 0) { g_nj_lt_ok = rn(2) ? -1 : 0; kinds[K_BADSAMPLE] = 1; }
        u32 sq0[16];
        for (int i = 0; i < 16; i++) sq0[i] = rnd();
        memcpy(g_sq, sq0, sizeof g_sq);
        g_p4[0][14] = 0x10; g_p4[0][15] = 0x10;
        const u32 slice_seed = rnd();

        memcpy(g_t, g_ram_arr, RAM_SIZE);
        Trace told, tnew;
        NJLT_SETCSR(csr);
        memcpy(g_code_line, g_cl0, sizeof g_cl0);
        run_case(0, &c0, slice_seed, &told);
        const Sh4 cold = g_cpu;
        if (g_new_runs) { NJLT_SETCSR(0x1F80u); printf("njlt: FAIL the clamp ran with g_nj_draw = 0\n"); return 1; }
        memcpy(g_r, g_ram_arr, RAM_SIZE);
        memcpy(g_cl1, g_code_line, sizeof g_cl1);
        memcpy(g_ram_arr, g_t, RAM_SIZE);
        memcpy(g_code_line, g_cl0, sizeof g_cl0);
        memcpy(g_sq, sq0, sizeof g_sq);
        run_case(1, &c0, slice_seed, &tnew);
        NJLT_SETCSR(0x1F80u);
        int b = 0;
        if (told.n != tnew.n || told.end_pc != tnew.end_pc || memcmp(told.h, tnew.h, sizeof(u32) * (told.n < 64 ? told.n : 64))) { b = 1; dtrace++; }
        if (memcmp(g_r, g_ram_arr, RAM_SIZE)) { b = 1; dram++; }
        if (memcmp(g_cl1, g_code_line, sizeof g_cl1)) { b = 1; dcl++; }
        if (b) {
            bad++;
            if (bad <= 8) {
                printf("MISMATCH case %d: A %06X gbr %08X entry %08X npt %X nrm %06X vb %06X lut %06X k %08X csr %04X returns %u / %u end pc %08X / %08X\n",
                       k, A, gbr, c0.pc, npt, nrm, vb, lut, f2u(kk), csr, told.n, tnew.n, told.end_pc, tnew.end_pc);
                for (int i = 0; i < 16; i++) if (cold.r[i] != g_cpu.r[i]) printf("   r%d %08X / %08X\n", i, cold.r[i], g_cpu.r[i]);
                for (int i = 0; i < 16; i++) if (cold.fr[i] != g_cpu.fr[i]) printf("   fr%d %08X / %08X\n", i, cold.fr[i], g_cpu.fr[i]);
                if (cold.fpul != g_cpu.fpul) printf("   fpul %08X / %08X\n", cold.fpul, g_cpu.fpul);
                if (cold.sr != g_cpu.sr) printf("   sr %08X / %08X\n", cold.sr, g_cpu.sr);
                if (cold.slice_left != g_cpu.slice_left) printf("   slice %d / %d\n", (int)cold.slice_left, (int)g_cpu.slice_left);
                if (cold.native_insns != g_cpu.native_insns) printf("   native insns %u / %u\n", (unsigned)cold.native_insns, (unsigned)g_cpu.native_insns);
                if (cold.mem_stores != g_cpu.mem_stores) printf("   stores +%u / +%u\n", cold.mem_stores - c0.mem_stores, g_cpu.mem_stores - c0.mem_stores);
                u32 shown = 0;
                for (u32 i = 0; i < RAM_SIZE && shown < 4; i++) if (g_r[i] != g_ram_arr[i]) { printf("   RAM %06X %02X / %02X\n", i, g_r[i], g_ram_arr[i]); shown++; }
            }
        }
        if (told.end_pc == PR_TARGET) ended++;
        if (told.n > 1) multi++;
        if (g_new_runs) { ran_cases++; ran_batches += g_new_runs; }
        if (g_new_recounts) rec_cases++;
        for (int i = 0; i < K_N; i++)
            if (kinds[i]) {
                kind_n[i]++;
                if (g_new_runs) kind_ran[i]++;
                if (g_new_recounts) kind_rec[i]++;
                if (g_new_ovl) kind_ovl[i]++;
            }
        /* the next case starts from the second run's RAM (any content will do) */
    }
    printf("njlt: %d cases (seed %u%s): the clamp ran %llu batches in %llu cases, recounted in %llu cases; %llu ran to "
           "the return, %llu had more than one native return; mismatches %llu (returns %llu, RAM %llu, code lines %llu)\n",
           ncase, seed, g_plant ? ", PLANTED FAULT" : "", (unsigned long long)ran_batches, (unsigned long long)ran_cases,
           (unsigned long long)rec_cases, (unsigned long long)ended, (unsigned long long)multi, (unsigned long long)bad,
           (unsigned long long)dtrace, (unsigned long long)dram, (unsigned long long)dcl);
    int cells_ok = 1;
    printf("  cells (cases / the clamp ran / recounted / left for an overlap):");
    for (int i = 0; i < K_N; i++) {
        printf(" %s %llu/%llu/%llu/%llu", k_kname[i], (unsigned long long)kind_n[i], (unsigned long long)kind_ran[i],
               (unsigned long long)kind_rec[i], (unsigned long long)kind_ovl[i]);
        const int nd = k_need[i] - '0';
        if (kind_n[i] == 0 || (nd == 0 && kind_ran[i] == 0) || (nd == 1 && kind_ran[i] != 0) || (nd == 2 && kind_rec[i] == 0) ||
            (nd == 3 && kind_ovl[i] == 0))
            cells_ok = 0;
    }
    printf("\n");
    if (g_plant) {
        const int ok = bad > 0;
        printf("njlt: %s planted fault %d: %llu mismatches in %d cases\n", ok ? "OK" : "FAIL", g_plant, (unsigned long long)bad, ran);
        return !ok;
    }
    const int ok = bad == 0 && cells_ok;
    printf("njlt: %s %d cases, 0 = %llu mismatches, the clamp ran %llu batches in %llu cases (%llu recounted), every cell %s\n",
           ok ? "OK" : "FAIL", ncase, (unsigned long long)bad, (unsigned long long)ran_batches, (unsigned long long)ran_cases,
           (unsigned long long)rec_cases, cells_ok ? "reached" : "NOT reached (or the clamp ran where it must stay off)");
    return !ok;
}

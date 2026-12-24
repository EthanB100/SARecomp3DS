/* The forged test of the draw natives' second pass (host only, no game data; core natives/ninja_native.h g_nj_draw):
 * the textured strip submit nj_tex_strips (source/core/natives/ninja_native.c, included here) run on constructed
 * states twice from the same start, with g_nj_draw = 0 (the segments, a flush a vertex) and NJD_TXRAM (strips bound
 * for a RAM list written straight to it) or, with the fourth argument, NJD_TXRAM and NJD_ONCE (texstrips.h: the call in one
 * piece; its way to the TA is tests/texstrips_check.c's), and everything compared: at every return of the native the registers,
 * T, fr, xf, fpul, pc, the slice, the store counter, code_gen, irq_dirty, both store queues and QACR, and a hash of
 * every slow access and TA send in order; after the case all 16 MB of RAM and the code-line table.
 *
 * The states: an arena of random bytes with a meshset, its index list (counts of 0, 1, 2 to 25, with bit 15, long
 * strips), UV list, vertex buffer, offset-colour table and stack; gbr at its usual place or inside the arena (also
 * unaligned); the fixed count gbr+84 (0, 3, 4, and 1, 2, 5, 0x7FFF, 0x8000, 0x8001, 2^16, 2^27, 2^27 + 1, odd
 * large, 2^32 - 1); the output (r14) over the index list, the UV list, the vertex buffer, the colour table, the
 * counter words, the stack word, the meshset, the 0.5 at 0x8C038F14 (with the environment-mapped submit too), at the
 * last lines of RAM (a mirror wrap), at the end of the store-queue area, unaligned; QACR0/1 on areas 3/3, 3/4, 4/3,
 * 4/4, 1/1, 3/7, 0/0; watched lines at the output span's start, middle and end, at the counter and the stack word;
 * slices of the first strip's cost - 1, cost and cost + 1, random ones, and pending interrupts.
 *
 *   clang -O2 -std=gnu11 -w -ffp-contract=off -Isource -DSA_FAST_UNTIMED -DSA_FAST_SLICES -DSA_FAST_LINKS
 *         -DSA_FAST_CLINKS -DNO_DRAWGLUE tests/njdraw_check.c -o build/tests/njdraw.exe
 *   build/tests/njdraw.exe CASES [SEED] [PLANT] [ONCE]
 * PLANT k (1 to 4; with ONCE 6, 9, 10, 16 and 19 of texstrips.h) builds in a planted fault of the RAM sink
 * (NJ_PLANT): the run must then report mismatches. Last line: "njdraw: OK ..." (exit 0) or "njdraw: FAIL ..." (exit 1). With no plant the line also
 * lists how often each kind of case let the RAM sink write; every kind must have done so (the cells). */
static int g_plant;
#define NJ_PLANT(k) (g_plant == (k))
#include "core/natives/ninja_native.c"
#include <stdio.h>
#include <stdlib.h>

_Alignas(64) u8 g_ram_arr[RAM_SIZE + RAM_PAD];   /* as the runner's: the RAM sink assumes 32-byte lines */
u8 g_code_line[RAM_SIZE >> 5];
u32 g_sq[16];
u32 g_p4[256][64];
Sh4 g_cpu;
OpFn g_ops[65536];
int g_ta_direct = 1;
int g_nj_draw, g_nj_clip;
u64 g_rl_hits[3];
int (*g_rl_hook)(Sh4 *c, const struct Sh4RetLink *e);
void recomp_rl_miss_k2(Sh4 *c) { (void)c; }
int recomp_code_ok(u32 lo, u32 bytes, u32 hash, u32 *epoch, u8 *ok) { (void)lo; (void)bytes; (void)hash; (void)epoch; (void)ok; return 1; }
const RecompFront *recomp_lookup_fit(u32 pc, s32 budget) { (void)pc; (void)budget; return NULL; }
void sh4_set_sr(Sh4 *c, u32 v) { c->sr = v; }
int njc_txram(Sh4 *c, s32 *pleft, u32 gen, NjcTxFn fn) { return fn(c, pleft, gen); }
u32 njc_cwrun(Sh4 *c, s32 *pleft, u32 gen, u32 *pnp, u32 *pa0, u32 (*w)[8], NjcCwFn fn) { (void)w; return fn(c, pleft, gen, pnp, pa0); }
u32 njc_ltclamp(Sh4 *c, s32 *pleft, u32 n, NjcLtFn fn) { return fn(c, pleft, n); }
int g_nj_lt_ok;
void dc_log(const char *fmt, ...) { (void)fmt; }
u64 g_dn[DN_NB][DN_N];
unsigned g_dn_b;
int g_dn_site, g_dn_cw_opened;
void dn_sq(u32 a) { (void)a; }
void dn_tx_begin(const Sh4 *c) { (void)c; }
void dn_tx_lists(const Sh4 *c) { (void)c; }
void dn_tx_end(const Sh4 *c) { (void)c; }
void dn_cw_close(u32 len, int at_end) { (void)len; (void)at_end; }

static u32 g_ev;        /* the event log's hash: slow accesses, TA sends */
static u32 g_steps;     /* stub interpreter steps (nothing fitted) */
static inline void ev(u32 x) { g_ev = (g_ev ^ x) * 16777619u; }

/* no TA path: tx_fuse_ok never holds, so a call takes the RAM sink or the segments */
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
    if (a == 0xFF000038u) g_p4[0][14] = v;
    if (a == 0xFF00003Cu) g_p4[0][15] = v;
    if (((a & 0x1FFFFFFFu) >> 16) == 0x005Fu) g_cpu.irq_dirty = 1;
    return 1;
}
/* mem.c's mem_sq_flush, with the TA area logged instead of parsed */
void mem_sq_flush(u32 a) {
    u32 sq = (a >> 5) & 1;
    u32 qacr = sh4_qacr(sq);
    u32 dst = (((qacr >> 2) & 7) << 26) | (a & 0x03FFFFE0u);
    const u32 *src = &g_sq[sq * 8];
    if (dst >= 0x10000000u && dst < 0x14000000u) { ev(0x7A000000u ^ dst); for (int i = 0; i < 8; i++) ev(src[i]); return; }
    if (LIKELY(MEM_STORE_FAST(dst))) { memcpy(MEM_RAM_PTR(dst), src, 32); g_cpu.mem_stores += 8; return; }
    for (int i = 0; i < 8; i++) mem_write32(dst + i * 4, src[i]);
}
static void op_stub(Sh4 *c, u16 op) { (void)op; c->pc -= 2; c->slice_left += 1; g_steps++; }

static u32 g_seed = 1;
static u32 rnd(void) { g_seed ^= g_seed << 13; g_seed ^= g_seed >> 17; g_seed ^= g_seed << 5; return g_seed; }
static u32 rn(u32 n) { return rnd() % n; }
static void w32(u32 off, u32 v) { memcpy(g_ram_arr + (off & (RAM_SIZE - 1)), &v, 4); }
static void w16(u32 off, u16 v) { memcpy(g_ram_arr + (off & (RAM_SIZE - 1)), &v, 2); }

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

static int is_entry(u32 pc) {
    return pc == TX_ENTRY || pc == TX_STRIP || pc == TX_VERT || pc == TX_ENV || pc == TX_ESTRIP || pc == TX_EVERT;
}

static int g_once;                       /* the fourth argument */
static u64 g_sink_runs, g_sink_strips;   /* the RAM sink in the current run (from its counters) */
static void run_case(int mode, const Sh4 *c0, const u32 *sq0, u32 qa, u32 qb, u32 slice_seed, Trace *t) {
    Sh4 *c = &g_cpu;
    *c = *c0;
    memcpy(g_sq, sq0, sizeof g_sq);
    g_p4[0][14] = qa; g_p4[0][15] = qb;
    g_ev = 2166136261u; g_steps = 0;
    g_nj_draw = !mode ? 0 : g_once ? NJD_TXRAM | NJD_ONCE : NJD_TXRAM;
    const int kr = g_once ? DN_TX_ONCE : DN_TXM_RUN, ks = g_once ? DN_TX_ORAM : DN_TXM_STRIP;
    const u64 r0 = g_dn[0][kr], s0 = g_dn[0][ks];
    u32 ss = slice_seed | 1;
    t->n = 0;
    for (int calls = 0; calls < 80; calls++) {
        const u32 st0 = g_steps;
        nj_tex_strips(c);
        if (t->n < 64) t->h[t->n] = state_hash(c);
        t->n++;
        if (c->pc == PR_TARGET) break;
        if (!is_entry(c->pc)) break;                 /* a mid-segment exit (a watched line, a pending interrupt, TX_LAST/TX_EXIT) */
        if (g_steps != st0) {                        /* nothing fitted: the next slice */
            ss ^= ss << 13; ss ^= ss >> 17; ss ^= ss << 5;
            c->slice_left = (ss & 7) == 0 ? 1 << 20 : 10 + (s32)(ss >> 8) % 600;
        }
    }
    t->end_pc = c->pc;
    g_sink_runs = g_dn[0][kr] - r0;
    g_sink_strips = g_dn[0][ks] - s0;
}

/* the cells: kinds of case, counted where the RAM sink wrote at least one strip */
enum { K_OV_IDX, K_OV_UV, K_OV_VB, K_OV_COL, K_OV_CNT, K_OV_STK, K_OV_MS, K_OV_HALF, K_RAMEND, K_SQEND, K_PLAIN,
       K_UNAL, K_GBR_ARENA, K_FIX_ODD, K_FIX_34, K_W_START, K_W_MID, K_W_END, K_W_OTHER, K_SL_M1, K_SL_0, K_SL_P1,
       K_Q33, K_Q34, K_Q43, K_QOTHER, K_ENV, K_IRQ, K_N };
static const char *const k_kname[K_N] = {
    "over_index", "over_uv", "over_vbuf", "over_colour", "over_counter", "over_stack", "over_meshset", "over_0.5",
    "ram_end", "sq_end", "plain", "unaligned", "gbr_in_arena", "fixed_odd", "fixed_3_4", "watch_start", "watch_mid",
    "watch_end", "watch_other", "slice_cost-1", "slice_cost", "slice_cost+1", "qacr_3_3", "qacr_3_4", "qacr_4_3",
    "qacr_other", "env", "irq_pending"};
/* what a cell needs: 0 the sink wrote in some of its cases; 1 the sink never wrote (it must decline every one: an
 * unaligned r14, a QACR not 3/3, the environment-mapped submit, an interrupt pending); 2 only reached (a watched line
 * at the first strip's start or middle, a slice one short: the segments take that strip and stop at the watch or
 * the slice, so the sink has nothing left to write in the case). In one piece the game's own gbr is asked for; a list
 * over the counter, or a watched line anywhere in the first strip, leaves the case to the other form. */
static int k_need(int k) {
    if (g_once && (k == K_GBR_ARENA || k == K_OV_CNT || k == K_W_END)) return k == K_GBR_ARENA ? 1 : 2;
    return k == K_UNAL || k == K_Q34 || k == K_Q43 || k == K_QOTHER || k == K_ENV || k == K_IRQ ? 1
         : k == K_W_START || k == K_W_MID || k == K_SL_M1 ? 2 : 0;
}

static u32 g_endpc[24], g_endn[24];
static void endpc(u32 pc) { for (int i = 0; i < 24; i++) { if (g_endn[i] && g_endpc[i] == pc) { g_endn[i]++; return; } if (!g_endn[i]) { g_endpc[i] = pc; g_endn[i] = 1; return; } } }
static u8 *g_t, *g_r;                                /* the case's RAM, the first run's result */
static u8 g_cl0[RAM_SIZE >> 5], g_cl1[RAM_SIZE >> 5];

int main(int argc, char **argv) {
    const int ncase = argc > 1 ? atoi(argv[1]) : 2000;
    const u32 seed = argc > 2 ? (u32)strtoul(argv[2], 0, 0) : 20261117u;
    g_plant = argc > 3 ? atoi(argv[3]) : 0;
    g_once = argc > 4 && atoi(argv[4]);
    g_seed = seed;
    g_t = malloc(RAM_SIZE); g_r = malloc(RAM_SIZE);
    if (!g_t || !g_r) { printf("njdraw: FAIL out of memory\n"); return 1; }
    for (u32 i = 0; i < 65536; i++) g_ops[i] = op_stub;
    for (u32 i = 0; i < RAM_SIZE; i += 4) { u32 v = rnd(); memcpy(g_ram_arr + i, &v, 4); }
    memset(g_ram_arr + RAM_SIZE, RAM_PAD_FILL, RAM_PAD);
    u64 bad = 0, sink_cases = 0, sink_strips = 0, ended = 0, multi = 0, dtrace = 0, dram = 0, dcl = 0;
    u64 kind_n[K_N] = {0}, kind_sink[K_N] = {0};
    int ran = 0;
    for (int k = 0; k < ncase && !(g_plant && bad); k++) {   /* (a planted fault: found once is found) */
        ran = k + 1;
        int kinds[K_N] = {0};
        Sh4 c0;
        memset(&c0, 0, sizeof c0);
        u32 A = 0x100000u + (rn(0xE00) << 12);
        const u32 pa = rn(100);
        if (pa < 8) A = 0xFC0000u + (rn(0x20) << 12);          /* the arena reaches the end of RAM */
        else if (pa < 12) A = rn(0x40) << 12;                    /* the windows below the arena leave RAM */
        if (A + 0x20000u > RAM_SIZE) A = RAM_SIZE - 0x20000u;
        for (u32 i = 0; i < 0x20000u; i += 4) w32(A + i, rnd());
        const u32 mir[4] = {0x8C000000u, 0x0C000000u, 0xAC000000u, 0x8D000000u};
        const u32 M0 = mir[rn(8) < 6 ? 0 : rn(4)];
        const u32 V = 8 + rn(56);
        const u32 il = A + 0x1000u + 2 * rn(64), ul = A + 0x2000u + 2 * rn(64), ct = A + 0x4000u + 4 * rn(64),
                  vb = A + 0x8000u + 4 * rn(64), ms = A + 0x100u + 4 * rn(16), stk = A + 0x800u + 4 * rn(16);
        u32 gbr = 0x8C8FFE00u;
        const u32 pg = rn(100);
        if (pg < 20) { gbr = M0 | (A + 0x3000u + 4 * rn(128)); kinds[K_GBR_ARENA] = 1; }
        else if (pg < 23) { gbr = M0 | (A + 0x3001u + rn(64)); kinds[K_GBR_ARENA] = 1; }
        const u32 nb = 1 + rn(6);
        u32 fixed = 0;
        const u32 pf = rn(100);
        if (pf < 15) fixed = 3; else if (pf < 25) fixed = 4;
        else if (pf < 32) {
            static const u32 odd[] = {1, 2, 5, 0x7FFF, 0x8000, 0x8001, 0x10000, 0x08000000u, 0x08000001u, 0x08888889u, 0xFFFFFFFFu};
            fixed = odd[rn(11)];
            kinds[K_FIX_ODD] = 1;
        }
        if (fixed == 3 || fixed == 4) kinds[K_FIX_34] = 1;
        w16(ms + 2, (u16)nb); w32(ms + 4, M0 | il); w32(ms + 20, (rn(40) == 0 ? 0xE0000000u : M0) | ul);
        w32(gbr + 56, M0 | ct); w32(gbr + 60, M0 | vb); w32(gbr + 84, fixed);
        w32(0x038F10u, 0x3B808083u);
        w32(0x038F14u, 0x3F000000u);
        u32 n_first = 0;
        {   /* the index list: counts and indices */
            u32 p = il;
            for (u32 s = 0; s < nb + 2; s++) {
                u32 n = 2 + rn(24);
                const u32 pn = rn(100);
                if (pn < 4) n = 1; else if (pn < 6) n = 0; else if (pn < 12) n |= 0x8000u; else if (pn < 14) n = 40 + rn(300);
                if (fixed == 0) { w16(p, (u16)n); p += 2; }
                const u32 cnt = fixed ? (fixed < 400 ? fixed : 8) : (n & 0x7FFFu);
                if (s == 0) n_first = fixed ? fixed : (n & 0x7FFFu);
                for (u32 i = 0; i < cnt && p < A + 0x1F00u; i++) { w16(p, (u16)(s16)((s32)rn(V + 8) - 4)); p += 2; }
            }
        }
        /* the output */
        u32 doff = A + 0x10000u + 32 * rn(0x400);
        const u32 pd = rn(100);
        if (pd < 6) { doff = (il & ~31u) - 32 * rn(5) + 32 * rn(3); kinds[K_OV_IDX] = 1; }
        else if (pd < 12) { doff = (ul & ~31u) - 32 * rn(5) + 32 * rn(3); kinds[K_OV_UV] = 1; }
        else if (pd < 18) { doff = (vb & ~31u) - 32 * rn(8) + 32 * rn(8); kinds[K_OV_VB] = 1; }
        else if (pd < 24) { doff = (ct & ~31u) - 32 * rn(6) + 32 * rn(6); kinds[K_OV_COL] = 1; }
        else if (pd < 27) { doff = ((gbr + 68) & (RAM_SIZE - 1) & ~31u) - 32 * rn(6); kinds[K_OV_CNT] = 1; }
        else if (pd < 30) {   /* the counter word in the first strip's last two vertex lines */
            const u32 nl = n_first >= 2 && n_first < 400 ? n_first : 2;
            doff = ((gbr + 68) & (RAM_SIZE - 1) & ~31u) - 32 * (nl - 1 - rn(2));
            kinds[K_OV_CNT] = 1;
        }
        else if (pd < 34) { doff = (stk & ~31u) - 32 * rn(4); kinds[K_OV_STK] = 1; }
        else if (pd < 37) { doff = (ms & ~31u) - 32 * rn(4); kinds[K_OV_MS] = 1; }
        else if (pd < 40) { doff = 0x038F00u - 32 * rn(4); kinds[K_OV_HALF] = 1; }
        else if (pd < 46) { doff = RAM_SIZE - 32 - 32 * rn(48); kinds[K_RAMEND] = 1; }
        else if (pd >= 50) kinds[K_PLAIN] = 1;
        doff &= RAM_SIZE - 1;
        u32 r14 = 0xE0000000u | (rn(4) << 24) | (doff & ~31u);
        if (pd >= 46 && pd < 50) { r14 = 0xE3FFFFE0u - 32 * rn(48); kinds[K_SQEND] = 1; }
        if (rn(40) == 0) { r14 += (u32[]){1, 4, 16, 28}[rn(4)]; kinds[K_UNAL] = 1; }
        u32 qa = 0x0C, qb = 0x0C;
        const u32 pq = rn(100);
        if (pq < 5) qb = 0x10; else if (pq < 10) qa = 0x10; else if (pq < 14) qa = qb = 0x10; else if (pq < 17) qa = qb = 0x04;
        else if (pq < 19) qb = 0x1C; else if (pq < 20) qa = qb = 0x00;
        kinds[qa == 0x0C && qb == 0x0C ? K_Q33 : qa == 0x0C && qb == 0x10 ? K_Q34 : qa == 0x10 && qb == 0x0C ? K_Q43 : K_QOTHER] = 1;
        memset(g_cl0, 0, sizeof g_cl0);
        if (rn(8) == 0) {
            const u32 nw = 1 + rn(3);
            const u32 span = 32 * (n_first < 200 ? (n_first ? n_first : 1) : 200);
            for (u32 i = 0; i < nw; i++) {
                const u32 pw = rn(6);
                u32 o;
                if (pw == 0) { o = doff; kinds[K_W_START] = 1; }
                else if (pw == 1) { o = doff + (span / 64) * 32; kinds[K_W_MID] = 1; }
                else if (pw == 2) { o = doff + span - 32; kinds[K_W_END] = 1; }
                else { o = pw == 3 ? (gbr + 68) & (RAM_SIZE - 1) : pw == 4 ? stk : doff + 32 * rn(200); kinds[K_W_OTHER] = 1; }
                g_cl0[(o & (RAM_SIZE - 1)) >> 5] = (u8)(1u << rn(8)) | (u8)(rn(4) == 0 ? rnd() : 0);
            }
        }
        c0.r[2] = M0 | ms; c0.r[3] = rnd(); c0.r[4] = M0 | (A + 0x200u);
        c0.r[6] = rn(20) == 0 ? 0x00400000u : rnd() & ~0x00400000u;
        if (c0.r[6] & 0x00400000u) kinds[K_ENV] = 1;
        c0.r[14] = r14; c0.r[15] = M0 | (stk + 0x40u);
        for (int i = 0; i < 16; i++) c0.fr[i] = rnd();
        for (int i = 0; i < 16; i++) c0.xf[i] = rnd();
        c0.gbr = gbr; c0.pc = TX_ENTRY; c0.pr = PR_TARGET; c0.sr = 0x40000000u | (rnd() & 1);
        c0.fpscr = 0x00040001u; c0.fpul = rnd();
        c0.slice_left = rn(10) < 3 ? 1 << 20 : 10 + (s32)rn(600);
        {   /* slices at the first strip's cost: ENTRY 14, then the strip head and setup, the vertices, LAST */
            const u32 ps = rn(100);
            if (ps < 12 && n_first >= 2 && n_first < 400) {
                const s32 head = fixed ? 5 : 6;      /* bit 15 cases give 8: left as they come */
                const s32 cost = 14 + head + 11 + 30 * ((s32)n_first - 1) + 24;
                const int d = (int)(ps % 3) - 1;
                c0.slice_left = cost + d;
                kinds[d < 0 ? K_SL_M1 : d == 0 ? K_SL_0 : K_SL_P1] = 1;
            }
        }
        c0.irq_dirty = rn(50) == 0;
        if (c0.irq_dirty) kinds[K_IRQ] = 1;
        c0.mem_stores = rnd(); c0.code_gen = rnd();
        u32 sq0[16];
        for (int i = 0; i < 16; i++) sq0[i] = rnd();
        const u32 slice_seed = rnd();

        memcpy(g_t, g_ram_arr, RAM_SIZE);
        Trace told, tnew;
        memcpy(g_code_line, g_cl0, sizeof g_cl0);
        run_case(0, &c0, sq0, qa, qb, slice_seed, &told);
        const Sh4 cold = g_cpu;
        if (g_sink_runs) { printf("njdraw: FAIL the RAM sink ran with g_nj_draw = 0\n"); return 1; }
        memcpy(g_r, g_ram_arr, RAM_SIZE);
        memcpy(g_cl1, g_code_line, sizeof g_cl1);
        memcpy(g_ram_arr, g_t, RAM_SIZE);
        memcpy(g_code_line, g_cl0, sizeof g_cl0);
        run_case(1, &c0, sq0, qa, qb, slice_seed, &tnew);
        int b = 0;
        if (told.n != tnew.n || told.end_pc != tnew.end_pc || memcmp(told.h, tnew.h, sizeof(u32) * (told.n < 64 ? told.n : 64))) { b = 1; dtrace++; }
        if (memcmp(g_r, g_ram_arr, RAM_SIZE)) { b = 1; dram++; }
        if (memcmp(g_cl1, g_code_line, sizeof g_cl1)) { b = 1; dcl++; }
        if (b) {
            bad++;
            if (bad <= 8) {
                printf("MISMATCH case %d: A %06X gbr %08X r14 %08X qacr %02X/%02X fixed %X nb %u slice %d returns %u / %u end pc %08X / %08X\n",
                       k, A, gbr, r14, qa, qb, fixed, nb, (int)c0.slice_left, told.n, tnew.n, told.end_pc, tnew.end_pc);
                for (int i = 0; i < 16; i++) if (cold.r[i] != g_cpu.r[i]) printf("   r%d %08X / %08X\n", i, cold.r[i], g_cpu.r[i]);
                for (int i = 0; i < 16; i++) if (cold.fr[i] != g_cpu.fr[i]) printf("   fr%d %08X / %08X\n", i, cold.fr[i], g_cpu.fr[i]);
                if (cold.fpul != g_cpu.fpul) printf("   fpul %08X / %08X\n", cold.fpul, g_cpu.fpul);
                if (cold.sr != g_cpu.sr) printf("   sr %08X / %08X\n", cold.sr, g_cpu.sr);
                if (cold.slice_left != g_cpu.slice_left) printf("   slice %d / %d\n", (int)cold.slice_left, (int)g_cpu.slice_left);
                if (cold.mem_stores != g_cpu.mem_stores) printf("   stores +%u / +%u\n", cold.mem_stores - c0.mem_stores, g_cpu.mem_stores - c0.mem_stores);
                if (cold.code_gen != g_cpu.code_gen) printf("   code_gen +%u / +%u\n", cold.code_gen - c0.code_gen, g_cpu.code_gen - c0.code_gen);
                u32 shown = 0;
                for (u32 i = 0; i < RAM_SIZE && shown < 4; i++) if (g_r[i] != g_ram_arr[i]) { printf("   RAM %06X %02X / %02X\n", i, g_r[i], g_ram_arr[i]); shown++; }
            }
        }
        endpc(told.end_pc);
        if (told.end_pc == PR_TARGET) ended++;
        if (told.n > 1) multi++;
        if (g_sink_strips) { sink_cases++; sink_strips += g_sink_strips; }
        for (int i = 0; i < K_N; i++) if (kinds[i]) { kind_n[i]++; if (g_sink_strips) kind_sink[i]++; }
        /* the next case starts from the second run's RAM (any content will do) */
    }
    printf("njdraw: %d cases (seed %u%s): the RAM sink wrote strips in %llu cases (%llu strips); %llu ran to the "
           "return, %llu had more than one native return; mismatches %llu (returns %llu, RAM %llu, code lines %llu)\n",
           ncase, seed, g_plant ? ", PLANTED FAULT" : "", (unsigned long long)sink_cases, (unsigned long long)sink_strips,
           (unsigned long long)ended, (unsigned long long)multi, (unsigned long long)bad, (unsigned long long)dtrace,
           (unsigned long long)dram, (unsigned long long)dcl);
    for (int i = 0; i < 24; i++) if (g_endn[i]) printf("  end pc %08X: %u cases\n", g_endpc[i], g_endn[i]);
    int cells_ok = 1;
    printf("  cells (cases / with the sink writing):");
    for (int i = 0; i < K_N; i++) {
        printf(" %s %llu/%llu", k_kname[i], (unsigned long long)kind_n[i], (unsigned long long)kind_sink[i]);
        if (kind_n[i] == 0 || (k_need(i) == 0 && kind_sink[i] == 0) || (k_need(i) == 1 && kind_sink[i] != 0)) cells_ok = 0;
    }
    printf("\n");
    if (g_plant) {
        const int ok = bad > 0;
        printf("njdraw: %s planted fault %d: %llu mismatches in %d cases\n", ok ? "OK" : "FAIL", g_plant, (unsigned long long)bad, ran);
        return !ok;
    }
    const int ok = bad == 0 && cells_ok;
    printf("njdraw: %s %d cases%s, 0 = %llu mismatches, the RAM sink wrote %llu strips in %llu cases, every cell %s\n",
           ok ? "OK" : "FAIL", ncase, g_once ? " in one piece" : "", (unsigned long long)bad, (unsigned long long)sink_strips,
           (unsigned long long)sink_cases, cells_ok ? "reached" : "NOT reached (or the sink wrote in a case it must decline)");
    return !ok;
}

/* The textured strip submit in one piece, on its way to the TA (host only, no game data; source/core/natives/texstrips.h,
 * docs/design/natives.md "The strip submit, once a call"). (The same submit into a list in RAM: tests/njdraw_check.c, its
 * fourth argument.)
 *
 * nj_tex_strips (source/core/natives/ninja_native.c, included here) with the capture it feeds (source/core/video/ta.c,
 * included too), on forged states, twice from the same start: once in parts (the fused strips, or in a third of the cases
 * the segments, a flush a vertex), once with NJD_ONCE. Compared at every return of the native: the registers, T, fr, xf,
 * fpul, pc, the slice, the store counter, code_gen, irq_dirty, the store queues, a hash of every slow access, the
 * capture's counts and its range of depths, the state log's hash of what the TA got; after the case all 16 MB of RAM, the
 * code-line table, every captured vertex and every triangle's polygon number. What lies behind the capture's arrays must
 * not be written.
 *
 * The states: counts in the list (3 to 25, 0, 1, 2, bit 15, long strips) or fixed (3, 4, 5 to 8, odd ones); the index and
 * the texture-coordinate list over the strip counter's word, and at the end of RAM; vertices and offset colours beside the
 * counter; depths of every kind (denormal, infinite, negative, beyond the greatest that counts); the FIFO's end; slices
 * around the call's costs and random ones; captures with room for a few triangles; opaque, translucent and punch-through
 * polygons; stripidx and stripjob; a strip left open; vertex formats, QACRs, registers and watched lines that decline.
 *
 *   clang -O2 -std=gnu11 -w -ffp-contract=off -Isource -DSA_FAST_UNTIMED -DSA_FAST_SLICES -DSA_FAST_LINKS
 *         -DSA_FAST_CLINKS tests/texstrips_check.c -o build/tests/texstrips.exe
 *   build/tests/texstrips.exe CASES [SEED] [PLANT]
 * PLANT k builds in a fault: 5 to 9 and 16 to 20 of texstrips.h, 122 to 124 of ta.c's part (SJ_PLANT 22 to 24); it must be
 * found. Last line: "texstrips: OK ..." (exit 0) or "texstrips: FAIL ..." (exit 1). With no plant the line before it lists
 * how often each kind of case was sent in one piece; every kind must have been, or never when it has to be declined. */
static int g_plant;
#define NJ_PLANT(k) (g_plant == (k))
#define SJ_PLANT(k) (g_plant == 100 + (k))
#include <stdlib.h>
static void *grown(void *p, size_t n);
#define realloc grown       /* the capture's arrays: looked at before they grow */
#include "core/video/ta.c"
#undef realloc
#include "core/natives/ninja_native.c"
#include <math.h>

_Alignas(64) u8 g_ram_arr[RAM_SIZE + RAM_PAD];
u8 g_code_line[RAM_SIZE >> 5];
u32 g_sq[16];
u32 g_p4[256][64];
Sh4 g_cpu;
OpFn g_ops[65536];
int g_nj_draw, g_nj_clip, g_nj_lt_ok, g_offscreen, g_off_wide;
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
/* the capture's */
static u32 g_regs[0x4000 / 4];
u32 *holly_reg_ptr(u32 addr) { return &g_regs[((addr - 0x005F8000u) & 0x3FFFu) >> 2]; }
void holly_raise(u32 bits) { (void)bits; }
int g_state_extra;
u64 (*g_prof_clock)(void);
u8 *g_vram;
u8 g_vram_dirty[VRAM_SIZE >> 12];
u32 vram_map32(u32 o) { return o; }
u8 *g_ram = g_ram_arr;
volatile int g_render_job_step;
volatile u32 g_emu_where, g_emu_wakes;
int sh4_fpu_host_begin(void) { return 0; }
void sh4_fpu_host_end(int s) { (void)s; }

static u32 g_seed = 1;
static u32 rnd(void) { g_seed ^= g_seed << 13; g_seed ^= g_seed >> 17; g_seed ^= g_seed << 5; return g_seed; }
static u32 rn(u32 n) { return rnd() % n; }
static u32 f2b(f32 f) { u32 v; memcpy(&v, &f, 4); return v; }

static u32 g_ev, g_steps, g_tahash;
static void ev(u32 x) { g_ev = (g_ev ^ x) * 16777619u; }
void dc_ta_hash_fifo(const u32 *p) { for (int i = 0; i < 8; i++) g_tahash = (g_tahash ^ p[i]) * 16777619u; }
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
        if (!(dst & 0x01800000u)) {
            if (g_state_extra) dc_ta_hash_fifo(src);
            ta_fifo_write(dst, (const u8 *)src, 32);
        } else { ev(0x7A000000u ^ dst); for (int i = 0; i < 8; i++) ev(src[i]); }
        return;
    }
    if (LIKELY(MEM_STORE_FAST(dst))) { memcpy(MEM_RAM_PTR(dst), src, 32); g_cpu.mem_stores += 8; return; }
    for (int i = 0; i < 8; i++) mem_write32(dst + i * 4, src[i]);
}
static void op_stub(Sh4 *c, u16 op) { (void)op; c->pc -= 2; c->slice_left += 1; g_steps++; }
static void w32(u32 off, u32 v) { memcpy(g_ram_arr + (off & (RAM_SIZE - 1)), &v, 4); }
static void w16(u32 off, u16 v) { memcpy(g_ram_arr + (off & (RAM_SIZE - 1)), &v, 2); }

/* ---- the capture, as it is when the call begins ---- */
typedef struct { u32 pcw, npre, cap, swl, seed; int idx, job, open, bright; } Begin;
#define GUARD 4096u
static u8 *g_v0, *g_p0;             /* the arrays that begin the run (g_p0 NULL: they have grown) */
static u32 g_c0;
static int g_over;                  /* something was written behind them */
static void behind(void) {
    if (g_p0) for (u32 i = 0; i < GUARD; i++) g_over |= g_v0[84u * g_c0 + i] != 0xEE || g_p0[4u * g_c0 + i] != 0xEE;
}
static void *grown(void *p, size_t n) {
    if (p && p == g_p0) { behind(); g_p0 = NULL; }
    return realloc(p, n);
}
static void send(u32 w0, u32 seed) {
    u32 p[8] = {w0};
    for (int i = 1; i < 8; i++) p[i] = seed = seed * 1664525u + 1013904223u;
    p[3] = f2b((f32)(seed >> 8) / 16777216.0f + 0.001f);
    ta_fifo_write(0x10000000u, (const u8 *)p, 32);
}
static void capture_begin(const Begin *b) {
    g_ta_stripidx = b->idx;
    g_ta_stripjob = b->job;
    g_ta_index_ok = 1;
    g_pvr_fullbright = 0;
    ta_list_init();
    memset(g_face, 0, sizeof g_face);   /* what a parameter of another kind (an odd r14 sends such) could still have from before */
    memset(g_face_ofs, 0, sizeof g_face_ofs);
    memset(g_strip, 0, sizeof g_strip);
    g_sprite_col = g_sprite_ofs = 0;
    TaCtx *const cx = g_cur;
    free(cx->verts);
    free(cx->tri_poly);
    g_c0 = b->cap;
    cx->cap_tris = b->cap;
    cx->verts = malloc(84u * b->cap + GUARD);
    cx->tri_poly = malloc(4u * b->cap + GUARD);
    g_v0 = (u8 *)cx->verts;
    g_p0 = (u8 *)cx->tri_poly;
    g_over = 0;
    memset(g_v0, 0xEE, 84u * b->cap + GUARD);
    memset(g_p0, 0xEE, 4u * b->cap + GUARD);
    g_frame_bytes = 0;
    send(b->pcw, b->seed);
    for (u32 i = 0; i < b->npre; i++) send(i % 5 == 4 || i + 1 == b->npre ? 0xF0000000u : 0xE0000000u, b->seed + i);
    if (b->open) send(0xE0000000u, b->seed);
    if (b->idx && b->swl && cx->swl > 8u * b->swl) cx->swl = 8u * b->swl;
    g_pvr_fullbright = b->bright;
}
/* the picture's triangles, whatever way they are kept; 1: something was written behind the arrays it began with */
typedef struct { u32 ntris, npolys, zlo, zhi, bytes, strip_n; } End;
static int capture_end(End *e) {
    TaCtx *const cx = g_cur;
    behind();
    if (cx->sv) ctx_strips_now(cx);
    *e = (End){cx->ntris, cx->npolys, cx->zlo, cx->zhi, g_frame_bytes, (u32)g_strip_n};
    return g_over;
}

#define PR_TARGET 0x8C100000u
typedef struct { u32 n, h[96], end_pc; } Trace;
static u32 state_hash(const Sh4 *c, int ta) {
    u32 h = 2166136261u;
#define HH(x) h = (h ^ (u32)(x)) * 16777619u
    for (int i = 0; i < 16; i++) { HH(c->r[i]); HH(c->fr[i]); HH(c->xf[i]); HH(g_sq[i]); }
    HH(c->pc); HH(c->pr); HH(c->sr); HH(c->fpul); HH(c->fpscr); HH(c->gbr); HH(c->mach); HH(c->macl);
    HH(c->slice_left); HH(c->mem_stores); HH(c->code_gen); HH(c->irq_dirty); HH(c->native_insns); HH(g_ev); HH(g_steps);
    HH(g_tahash); HH(g_cur->ntris); HH(g_frame_bytes); HH(g_strip_n);
    if (ta) { HH(g_cur->zlo); HH(g_cur->zhi); }     /* (a strip that waits for stripjob has not counted yet) */
#undef HH
    return h;
}
static int is_entry(u32 pc) {
    return pc == TX_ENTRY || pc == TX_STRIP || pc == TX_VERT || pc == TX_ENV || pc == TX_ESTRIP || pc == TX_EVERT;
}
static u64 g_once;                  /* the strips sent in one piece in this run */
static int g_endless;               /* a strip that takes 2^32 vertices (a count of 0 or 1): some slices of it are enough */
static void run_case(int once, int fused, const Sh4 *c0, const u32 *sq0, u32 qa, u32 qb, const Begin *b, u32 slice_seed, Trace *t) {
    Sh4 *c = &g_cpu;
    *c = *c0;
    memcpy(g_sq, sq0, sizeof g_sq);
    g_p4[0][14] = qa; g_p4[0][15] = qb;
    capture_begin(b);
    g_ev = g_tahash = 2166136261u; g_steps = 0;
    g_tx_fused = fused;
    g_nj_draw = once ? NJD_ONCE : 0;
    const u64 o0 = g_dn[0][DN_TX_OSTRIP];
    u32 ss = slice_seed | 1;
    t->n = 0;
    for (int calls = 0; calls < (g_endless ? 12 : 120); calls++) {
        const u32 st0 = g_steps;
        nj_tex_strips(c);
        if (t->n < 96) t->h[t->n] = state_hash(c, !b->job);
        t->n++;
        if (c->pc == PR_TARGET || !is_entry(c->pc)) break;
        if (g_steps != st0) {                        /* nothing fitted: the next slice */
            ss ^= ss << 13; ss ^= ss >> 17; ss ^= ss << 5;
            c->slice_left = (ss & 7) == 0 ? g_endless ? 1 << 14 : 1 << 20 : 10 + (s32)(ss >> 8) % 900;
        }
    }
    t->end_pc = c->pc;
    g_once = g_dn[0][DN_TX_OSTRIP] - o0;
}

enum { K_PLAIN, K_FIXED, K_FIX_ODD, K_BIT15, K_LONG, K_SHORT, K_OVER_IDX, K_OVER_UV, K_RAMEND, K_DEEP, K_FIFO_END, K_SLICE, K_COST, K_FULL,
       K_HASH, K_LIST, K_IDX, K_IDX_FULL, K_STK_CNT, K_VB_CNT, K_CT_CNT, K_ENV, K_GBR, K_STRIP_ENTRY, K_IRQ, K_FORMAT, K_OPEN, K_JOB, K_BRIGHT,
       K_WATCH_CNT, K_WATCH_STK, K_QACR, K_YUV, K_SQ, K_FPSCR, K_OUT, K_N };
static const char *const k_kname[K_N] = {"plain", "fixed", "fixed_odd", "bit15", "long", "strips_below_3", "index_over_counter", "uv_over_counter",
    "ram_end", "odd_depths", "fifo_end", "slices", "at_a_cost", "little_room", "state_log", "other_lists", "stripidx", "stripidx_full",
    "stack_at_counter", "vertices_by_counter", "colours_by_counter", "env", "gbr_elsewhere", "entered_at_a_strip", "irq", "vertex_format", "open_strip", "stripjob", "fullbright",
    "watched_counter", "watched_stack", "qacr", "beyond_the_fifo", "r14_no_queue", "fpscr", "outside"};
/* a cell: 0 some of its cases were sent in one piece; 1 none may be; 2 whatever */
static int k_need(int k) { return k >= K_VB_CNT ? 1 : k == K_FIX_ODD || k == K_IDX_FULL ? 2 : 0; }

static u8 *g_t, *g_r, *g_vv, *g_pp;
static u8 g_cl0[RAM_SIZE >> 5], g_cl1[RAM_SIZE >> 5];
static u32 depth(int odd) {
    static const u32 k[] = {0, 1, 0x007FFFFFu, 0x00800000u, 0x7149F2CAu, 0x7149F2CBu, 0x7F800000u, 0x7F800001u, 0x7FFFFFFFu, 0x80000000u, 0xFFFFFFFFu};
    if (!odd) return f2b(0.0005f + (f32)rn(100000) / 100001.0f * 0.999f);
    return rn(3) ? k[rn(11)] : rnd();
}

int main(int argc, char **argv) {
    const int ncase = argc > 1 ? atoi(argv[1]) : 2000;
    const u32 seed = argc > 2 ? (u32)strtoul(argv[2], 0, 0) : 20261224u;
    g_plant = argc > 3 ? atoi(argv[3]) : 0;
    g_seed = seed;
    g_t = malloc(RAM_SIZE); g_r = malloc(RAM_SIZE);
    if (!g_t || !g_r) { printf("texstrips: FAIL out of memory\n"); return 1; }
    for (u32 i = 0; i < 65536; i++) g_ops[i] = op_stub;
    for (u32 i = 0; i < RAM_SIZE; i += 4) w32(i, rnd());
    memset(g_ram_arr + RAM_SIZE, RAM_PAD_FILL, RAM_PAD);
    u64 bad = 0, kind_n[K_N] = {0}, kind_once[K_N] = {0}, strips = 0, tris = 0, ended = 0, whole = 0;
    for (int k = 0; k < ncase && !(g_plant && bad); k++) {
        int kinds[K_N] = {0};
        Sh4 c0;
        memset(&c0, 0, sizeof c0);
        const u32 A = 0x140000u + (rn(0x6C0) << 12);
        for (u32 i = 0; i < 0x10000u; i += 4) w32(A + i, rnd());
        const u32 M0 = (u32[]){0x8C000000u, 0x0C000000u, 0xAC000000u, 0x8D000000u}[rn(8) < 6 ? 0 : rn(4)];
        const u32 V = 8 + rn(56), ms = A + 0x100u + 4 * rn(16);
        u32 stk = A + 0x800u + 4 * rn(16);
        u32 il = A + 0x1000u + 2 * rn(64), ul = A + 0x5000u + 2 * rn(64), ct = A + 0x4000u + 4 * rn(64), vb = A + 0x9000u + 4 * rn(64);
        u32 gbr = 0x8C8FFE00u, fixed = 0;
        const u32 odd = rn(400);        /* most cases have at most one thing that declines */
        if (odd < 8) { gbr = M0 | (A + 0x3000u + 4 * rn(128)); kinds[K_GBR] = 1; }
        const u32 co = gbr + 68u & (RAM_SIZE - 1);
        if (odd >= 86 && odd < 92) { stk = co - 0x3Cu; kinds[K_STK_CNT] = 1; }     /* r3's place on the stack is the counter's word */
        const u32 nb = 1 + rn(12), pf = rn(100);
        if (pf < 12) fixed = 3; else if (pf < 20) fixed = 4; else if (pf < 23) fixed = 5 + rn(4);
        else if (pf < 27) fixed = (u32[]){1, 2, 0x7FFF, 0x8000, 0x10000, 0x08000000u, 0x08888889u, 0xFFFFFFFFu}[rn(8)];
        if (fixed) kinds[fixed < 9 && fixed > 2 ? K_FIXED : K_FIX_ODD] = 1;
        const int near = rn(60) == 0, near_ct = !near && rn(60) == 0, deep = rn(4) == 0;
        if (near) { vb = co - 16 * rn(V) - 4 * rn(4); kinds[K_VB_CNT] = 1; }
        if (near_ct) { ct = co - 4 * rn(V); kinds[K_CT_CNT] = 1; }
        if (deep) kinds[K_DEEP] = 1;
        for (s32 i = -4; i < (s32)V + 4; i++) w32(vb + 16 * (u32)i + 8, depth(deep));
        w16(ms + 2, (u16)(rn(200) == 0 ? 0u - rn(3) : nb));
        w32(0x038F10u, 0x3B808083u); w32(0x038F14u, 0x3F000000u);
        u32 p = il;
        const int lng = rn(12) == 0;
        s32 cost[14] = {14}, all = 14;
        for (u32 s = 0; s < nb; s++) {
            u32 n = 3 + rn(23);
            const u32 pn = rn(300);
            if (pn < 6) n = pn >> 1; else if (pn < 60) n |= 0x8000u;
            if (lng && rn(3) == 0) n = 200 + rn(200);
            const u32 cnt = fixed ? (fixed < 400 ? fixed : 8) : n & 0x7FFFu;
            if (!fixed) {
                if (cnt > 257) kinds[K_LONG] = 1;
                if (n & 0x8000u) kinds[K_BIT15] = 1;
                if (cnt < 3) kinds[K_SHORT] = 1;
                w16(p, (u16)n); p += 2;
            }
            for (u32 i = 0; i < cnt && p < A + 0x2F00u; i++, p += 2) w16(p, (u16)(s16)((s32)rn(V + 8) - 4));
            cost[s + 1] = all += 30 * (s32)cnt + (fixed ? 10 : n & 0x8000u ? 13 : 11);
        }
        /* a list over the counter's word, or at the end of RAM */
        const u32 place = rn(16), len = p - il, ulen = 2 * len;
        if (place == 0) { const u32 to = co - 2 * rn(len / 2 + 2) & (RAM_SIZE - 2); memmove(g_ram_arr + to, g_ram_arr + il, len); il = to; kinds[K_OVER_IDX] = 1; }
        else if (place == 1) { ul = co - 2 * rn(len + 2) & (RAM_SIZE - 2); kinds[K_OVER_UV] = 1; }
        else if (place == 2) {
            kinds[K_RAMEND] = 1;
            if (rn(2)) {
                const u32 to = RAM_SIZE - 2 * (1 + rn(len / 2 + 2)), n = RAM_SIZE - to < len ? RAM_SIZE - to : len;
                memmove(g_ram_arr + to, g_ram_arr + il, n);
                for (u32 i = n; i < len; i += 2) w16(i - n, ram_rds(g_ram_arr + il + i));
                il = to;
            } else ul = RAM_SIZE - 2 * (1 + rn(ulen / 2 + 2));
        }
        w32(ms + 4, M0 | il); w32(ms + 20, M0 | ul);
        w32(gbr + 56, M0 | ct); w32(gbr + 60, M0 | vb); w32(gbr + 84, fixed);
        u32 r14 = 0xE0000000u | rn(2) << 25 | 32 * rn(0x30000), qa = 0x10, qb = 0x10;
        if (rn(16) == 0) { r14 = 0xE0800000u - 32 * (1 + rn(80)); kinds[K_FIFO_END] = 1; }
        if (odd >= 8 && odd < 12) { r14 |= (u32[]){0x00800000u, 0x01000000u, 0x01800000u}[rn(3)]; kinds[K_YUV] = 1; }
        if (odd >= 12 && odd < 16) { if (rn(2)) r14 += 4 * (1 + rn(7)); else r14 = M0 | (A + 0x18000u + 32 * rn(0x100)); kinds[K_SQ] = 1; }
        if (odd >= 16 && odd < 22) { if (rn(2)) qa = 0x0C; else qb = 0x0C; r14 = 0xE0000000u | (A + 0x18000u + 32 * rn(0x100)); kinds[K_QACR] = 1; }
        memset(g_cl0, 0, sizeof g_cl0);
        if (odd >= 22 && odd < 28) { g_cl0[co >> 5] = (u8)(1u << rn(8)); kinds[K_WATCH_CNT] = 1; }
        if (odd >= 28 && odd < 34) { g_cl0[stk + 0x3Cu >> 5] = (u8)(1u << rn(8)); kinds[K_WATCH_STK] = 1; }
        const int env = odd >= 34 && odd < 40;
        kinds[K_ENV] = env;
        c0.r[2] = M0 | ms; c0.r[3] = rnd(); c0.r[4] = M0 | (A + 0x200u); w32(A + 0x204u, M0 | (A + 0xB000u));
        c0.r[6] = env ? 0x00400000u : rnd() & ~0x00400000u;
        c0.r[14] = r14; c0.r[15] = M0 | (stk + 0x40u);
        for (int i = 0; i < 16; i++) { c0.fr[i] = rnd(); c0.xf[i] = f2b((f32)(s32)rn(2000) / 1000.0f - 1.0f); }
        if (env) for (u32 i = 0; i < 12 * (V + 8); i += 4) w32(A + 0xB000u - 48 + i, f2b((f32)(s32)rn(2000) / 1000.0f - 1.0f));
        c0.gbr = gbr; c0.pc = TX_ENTRY; c0.pr = PR_TARGET; c0.sr = 0x40000000u | (rnd() & 1);
        c0.fpscr = 0x00040001u; c0.fpul = rnd();
        if (odd >= 40 && odd < 43) { c0.fpscr |= rn(2) ? FPSCR_PR : FPSCR_SZ; kinds[K_FPSCR] = 1; }
        c0.slice_left = rn(10) < 6 ? 1 << 20 : 10 + (s32)rn(1500);
        if (rn(6) == 0) {               /* at the cost of the first strips, or of the whole call and its return */
            const u32 s = rn(2) ? nb : 1 + rn(nb);
            c0.slice_left = cost[s] + (s32)rn(7) - 2;
            kinds[K_COST] = 1;
        } else if (c0.slice_left < 1 << 20) kinds[K_SLICE] = 1;
        g_endless = kinds[K_SHORT] || kinds[K_FIX_ODD] || kinds[K_OVER_IDX] || kinds[K_RAMEND];
        if (g_endless && c0.slice_left > 1 << 14) c0.slice_left = 1 << 14;
        if (odd >= 43 && odd < 50) {    /* at a strip head, as after a slice's end */
            c0.pc = TX_STRIP;
            c0.r[8] = M0 | il; c0.r[9] = M0 | vb; c0.r[3] = M0 | ct; c0.r[1] = M0 | ul;
            c0.fr[11] = 0x3B808083u;
            w32(gbr + 68, nb);
            w32(stk + 0x40u, rnd());
            kinds[K_STRIP_ENTRY] = 1;
        }
        if (odd >= 50 && odd < 55) { c0.irq_dirty = 1; kinds[K_IRQ] = 1; }
        c0.mem_stores = rnd(); c0.code_gen = rnd();
        u32 sq0[16];
        for (int i = 0; i < 16; i++) sq0[i] = rnd();
        Begin b = {.pcw = 0x80000008u | 2u, .npre = rn(3) ? rn(40) : 0, .cap = 4096, .seed = rnd()};
        const u32 pl = rn(10);
        if (pl < 3) { b.pcw |= (pl ? 2u : 4u) << 24; kinds[K_LIST] = 1; }
        if (odd >= 55 && odd < 65) { b.pcw = (u32[]){0x80000008u, 0x8000000Bu, 0x80000002u, 0x8000001Au, 0x8000002Au, 0xA000000Au, 0x8100000Au}[rn(7)]; kinds[K_FORMAT] = 1; }
        if (odd >= 65 && odd < 70) { b.open = 1; kinds[K_OPEN] = 1; }
        if (odd >= 70 && odd < 75) { b.bright = 1; kinds[K_BRIGHT] = 1; }
        if (odd >= 75 && odd < 82) { b.job = 1; kinds[K_JOB] = 1; }
        else if (rn(8) == 0) {
            b.idx = 1;
            kinds[K_IDX] = 1;
            if (rn(4) == 0) { b.swl = 1 + rn(200); kinds[K_IDX_FULL] = 1; }
        }
        if (rn(12) == 0) { b.cap = 8 + rn(240); kinds[K_FULL] = 1; }
        g_state_extra = rn(5) == 0;
        if (g_state_extra) kinds[K_HASH] = 1;
        const int out = odd >= 82 && odd < 86;
        kinds[K_OUT] = out;
        const u32 slice_seed = rnd();
        int any = 0;
        for (int i = K_FIXED; i < K_N; i++) any |= kinds[i];
        kinds[K_PLAIN] = !any;

        memcpy(g_t, g_ram_arr, RAM_SIZE);
        Trace x, y;
        End ex, ey;
        /* outside: nothing is to be left out (no triangle counts as outside with this range of depths) */
        g_nj_out = (NjOut){0};
        memcpy(g_code_line, g_cl0, sizeof g_cl0);
        run_case(0, rn(3) != 0, &c0, sq0, qa, qb, &b, slice_seed, &x);
        const Sh4 cold = g_cpu;
        memcpy(g_r, g_ram_arr, RAM_SIZE);
        memcpy(g_cl1, g_code_line, sizeof g_cl1);
        int why = capture_end(&ex) << 8;
        g_vv = realloc(g_vv, 84u * (size_t)ex.ntris + 1);
        g_pp = realloc(g_pp, 4u * (size_t)ex.ntris + 1);
        memcpy(g_vv, g_cur->verts, 84u * (size_t)ex.ntris);
        memcpy(g_pp, g_cur->tri_poly, 4u * (size_t)ex.ntris);
        memcpy(g_ram_arr, g_t, RAM_SIZE);
        memcpy(g_code_line, g_cl0, sizeof g_cl0);
        g_nj_out.on = out;
        run_case(1, 1, &c0, sq0, qa, qb, &b, slice_seed, &y);
        const u64 once = g_once;
        why |= capture_end(&ey) << 9;
        if (!out) {
            if (x.end_pc != y.end_pc || x.n != y.n || memcmp(x.h, y.h, 4 * (x.n < 96 ? x.n : 96))) why |= 1;
            if (memcmp(&ex, &ey, sizeof ex)) why |= 2;
            else if (memcmp(g_vv, g_cur->verts, 84u * (size_t)ex.ntris)) why |= 4;
            else if (memcmp(g_pp, g_cur->tri_poly, 4u * (size_t)ex.ntris)) why |= 8;
            if (memcmp(g_r, g_ram_arr, RAM_SIZE)) why |= 16;
            if (memcmp(g_cl1, g_code_line, sizeof g_cl1)) why |= 32;
        }
        if (why && bad++ < 8) {
            printf("MISMATCH case %d, kinds %X: fixed %X nb %u gbr %08X r14 %08X slice %d list %X idx %d job %d cap %u returns %u / %u end pc %08X / %08X\n", k,
                   why, fixed, nb, gbr, r14, (int)c0.slice_left, b.pcw, b.idx, b.job, b.cap, x.n, y.n, x.end_pc, y.end_pc);
            u32 first = 0;
            while (first < x.n && first < y.n && first < 96 && x.h[first] == y.h[first]) first++;
            printf("   first differing return %u; triangles %u / %u, depths %08X %08X / %08X %08X, bytes %u / %u, strips in one piece %llu\n", first,
                   ex.ntris, ey.ntris, ex.zlo, ex.zhi, ey.zlo, ey.zhi, ex.bytes, ey.bytes, (unsigned long long)once);
            for (int i = 0; i < 16; i++) if (cold.r[i] != g_cpu.r[i]) printf("   r%d %08X / %08X\n", i, cold.r[i], g_cpu.r[i]);
            for (int i = 0; i < 16; i++) if (cold.fr[i] != g_cpu.fr[i]) printf("   fr%d %08X / %08X\n", i, cold.fr[i], g_cpu.fr[i]);
            if (cold.fpul != g_cpu.fpul) printf("   fpul %08X / %08X\n", cold.fpul, g_cpu.fpul);
            if (cold.slice_left != g_cpu.slice_left) printf("   slice %d / %d\n", (int)cold.slice_left, (int)g_cpu.slice_left);
            if (cold.mem_stores != g_cpu.mem_stores) printf("   stores +%u / +%u\n", cold.mem_stores - c0.mem_stores, g_cpu.mem_stores - c0.mem_stores);
            if (why & 4) for (u32 i = 0; i < 21 * ex.ntris; i++) {
                const u32 a = ram_rdw(g_vv + 4 * i), d = ram_rdw((u8 *)g_cur->verts + 4 * i);
                if (a != d) { printf("   triangle %u corner %u word %u: %08X / %08X\n", i / 21, i / 7 % 3, i % 7, a, d); break; }
            }
        }
        strips += once;
        tris += once ? ey.ntris : 0;
        if (y.end_pc == PR_TARGET) ended++;
        if (y.end_pc == PR_TARGET && y.n == 1 && once == nb) whole++;
        for (int i = 0; i < K_N; i++) if (kinds[i]) { kind_n[i]++; if (once) kind_once[i]++; }
        memcpy(g_ram_arr, g_t, RAM_SIZE);
    }
    int cells = 1;
    printf("  cells (cases / with strips sent in one piece):");
    for (int i = 0; i < K_N; i++) {
        const int ok = kind_n[i] && (k_need(i) == 2 || (kind_once[i] != 0) == (k_need(i) == 0));
        printf(" %s %llu/%llu%s", k_kname[i], (unsigned long long)kind_n[i], (unsigned long long)kind_once[i], ok ? "" : " (!)");
        cells &= ok;
    }
    printf("\n");
    const int ok = g_plant ? bad > 0 : !bad && cells;
    printf("texstrips: %s%s %d cases, %llu mismatches; %llu strips and %llu triangles sent in one piece, %llu whole calls, %llu cases to the return\n",
           ok ? "OK" : "FAIL", g_plant ? " (a planted fault)" : "", ncase, (unsigned long long)bad, (unsigned long long)strips,
           (unsigned long long)tris, (unsigned long long)whole, (unsigned long long)ended);
    return !ok;
}

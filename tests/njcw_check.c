/* The forged test of the clip walk's runs of all-in triangles (host only, no game data; core natives/ninja_native.h
 * NJD_CWRUN): the near-clip strip walker nj_clip_walk (source/core/natives/ninja_native.c, included here) and the
 * triangle clipper it calls run on constructed states twice from the same start, with g_nj_draw = 0 (every emitted
 * vertex built in the store queue and sent by itself) and NJD_CWRUN (runs of all-in triangles kept pending and sent
 * at the strip's close), and everything compared: at every return of a native the registers, T, fr, xf, fpul, pc, pr,
 * the slice, the store counter, code_gen, irq_dirty, both store queues and QACR, the window words gbr+68..gbr+87, the
 * TA model's state (the open strip, the capture room) and a hash of every slow access and every TA parameter in order; after the case all 16 MB of RAM
 * and the code-line table.
 *
 * The build is the fused draw's (DG_BUILD 1, as the 3DS apps and the fast host runner): the walk calls the clipper as
 * a stage (cw_dg_clip), so a vertex left pending at the clipper call would reach the TA after the clipper's. The TA
 * is a model: ta_strip_vertex takes a vertex parameter on its inline path while ta_strip_fast() holds, on its
 * generic path while a second flag holds, else declines (mem_sq_flush then logs the store-queue line it gets);
 * ta_strips is the calls of ta_strip_vertex one by one when it accepts (ta_strip_fast, no strip open, every strip of
 * two or more, room in the capture), else declines, and it counts a call outside its contract (a PCW that is not a
 * vertex, an end flag anywhere but on each strip's last vertex) as a failure.
 *
 * The states: an arena of random bytes with a meshset, its index list (counts in the list or fixed at gbr+84; strips
 * of 0 to 25 vertices, with bit 15, longer than the 256-vertex buffer), UV list, offset-colour table and stack, the
 * vertex buffer elsewhere with 1/z mostly in (0, 1] and out by a share per case (0, -0, negative, 1 + ulp, large,
 * NaN, infinity, denormals); entries at the walker's head or at its triangle head with forged registers (r6 0, 1,
 * 0xFFFFFFFF, other; r7 not 0; r8 or r9 outside main RAM; r11 not 0xE0000000; r12 0 and 1); gbr at its usual place,
 * in the arena with the lists over the window words, or inside the vertex window; r14 at the FIFO's last vertices and
 * past them, unaligned; QACR 4/4, 3/3, 3/4, 4/3, other; TA direct off; vertices of 64 bytes (no inline path); a TA
 * strip open at the start; a full capture array; slices of 91, 92 and 93 at a triangle head and random ones; a watched
 * line at the window words; pending interrupts.
 *
 *   clang -O2 -std=gnu11 -w -ffp-contract=off -Isource -DSA_FAST_UNTIMED -DSA_FAST_SLICES -DSA_FAST_LINKS
 *         -DSA_FAST_CLINKS tests/njcw_check.c -o build/tests/njcw.exe
 *   build/tests/njcw.exe CASES [SEED] [PLANT] [DYN]
 * PLANT k (11 to 15) builds in a planted fault of the runs (ninja_native.c NJ_PLANT): 11 the pending vertices sent
 * after the clipper call, 12 the window words' test left out, 13 the r11 test left out, 14 the store-queue halves not
 * written after a send, 15 the fit test after the store to gbr+80. The run must then report mismatches. Last line:
 * "njcw: OK ..." (exit 0) or "njcw: FAIL ..." (exit 1). With no plant the line also lists how often each kind of case
 * let a run batch triangles; every kind must have done so, or never where it must not (the cells).
 * DYN 1 makes the TA model change state as the real parser does: a list end (closes the strip, leaves the inline path,
 * in a share of cases with its interrupt), a polygon header (sets the vertex format: 32 or 64 bytes), a 64-byte
 * vertex's first half (the next parameter is its second half); the cases then start more often at the triangle head
 * with a forged r11 of those kinds, so that today's code sends them inside the same native call, and some start with
 * a 64-byte vertex half sent. The cells' requirements do not hold under it (a run may start before a parameter
 * changes the parser's state: that is what it tests); every case must still match and the model must have changed
 * state. */
static int g_plant;
static int g_dyn;       /* DYN: the TA model changes state (list end, polygon header, 64-byte vertex halves) */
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
int g_nj_draw;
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
/* the fused draw's glue (drawglue.c): every stage may run when the slice and the CPU allow (or, per case, never) */
int g_drawglue = 1;
u8 g_dg_ret;
u32 g_dg_gen, g_dg_ok;
#if DG_BUILD
u32 g_dg_wh[DG_N];
const u32 g_dg_pc[DG_N];
u64 g_dg_st[DG_N][4];
#endif
static int g_dg_allow;
int dg_stage_check(const Sh4 *c, unsigned k) { (void)c; (void)k; return g_dg_allow; }
int dg_run(Sh4 *c, unsigned k, u32 ret, u32 gen, s32 left0) { (void)c; (void)k; (void)ret; (void)gen; (void)left0; return 0; }

static u32 g_ev;        /* the event log's hash: slow accesses, TA parameters */
static u32 g_steps;     /* stub interpreter steps (nothing fitted) */
static inline void ev(u32 x) { g_ev = (g_ev ^ x) * 16777619u; }

/* ---- the TA model ---- */
static int g_vf;        /* ta_strip_fast() */
static int g_v2;        /* ta_strip_vertex's generic path (32-byte vertices, no half pending) */
static u32 g_open;      /* vertices of the open strip (g_strip_n) */
static u32 g_cap;       /* triangles the capture array still has room for */
static int g_half;      /* DYN: a 64-byte vertex's first half was taken; the next parameter is its second half */
static int g_irqmode;   /* DYN: a list end raises its interrupt (irq_dirty) */
static u64 g_dyn_events;   /* DYN: parameters that changed the model's state */
static u64 g_ta_bad;    /* ta_strips called outside its contract */
static u64 g_ta_whole;  /* ta_strips calls that took their strips */
static void ta_vtx(const u32 *p, u32 tag) {
#ifdef TXF_TEST_DECLINE
    tag = 0x7B000000u;   /* the decline build sends the walk's batched vertices through mem_sq_flush, today's through
                            ta_strip_vertex: the same parse (ta.h), so the model does not tell the ways apart here */
#endif
    ev(tag);
    for (int i = 0; i < 8; i++) ev(p[i]);
    if (g_open >= 2 && g_cap) g_cap--;
    g_open = (p[0] >> 28) & 1 ? 0 : g_open + 1;
}
int ta_strip_fast(void) { return g_vf; }
int ta_strip_vertex(const u32 *p) {
    if (g_half) return 0;
    if ((p[0] >> 29) != 7) return 0;
    if (g_vf) { ta_vtx(p, 0x7B000000u); return 1; }
    if (g_v2) { ta_vtx(p, 0x7C000000u); return 1; }
    return 0;
}
int ta_strips(const u32 (*w)[8], const u32 *len, u32 k) {
    if (!g_vf) return 0;
    u32 n = 0, nt = 0;
    for (u32 j = 0; j < k; j++) {
        if (len[j] < 2) return 0;
        n += len[j];
        nt += len[j] - 2;
    }
    if (g_open != 0 || n == 0 || nt > g_cap) return 0;
    for (u32 j = 0, i = 0; j < k; j++)
        for (u32 m = 0; m < len[j]; m++, i++)
            if ((w[i][0] >> 29) != 7 || (((w[i][0] >> 28) & 1) != (m + 1 == len[j]))) g_ta_bad++;
    for (u32 i = 0; i < n; i++) ta_vtx(w[i], 0x7B000000u);
    g_ta_whole++;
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
u8 mem_read8_slow(u32 a) { ev(0x08000000u ^ a); return (u8)(a * 2654435761u >> 7); }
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
u32 mem_w16_other(u32 a, u16 v) {
    if (MEM_RAM(a)) { MEM_RAM_WATCH(a); memcpy(MEM_RAM_PTR(a), &v, 2); return 0; }
    ev(0x76000000u ^ a); ev(v);
    return 1;
}
u32 mem_w8_other(u32 a, u8 v) {
    if (MEM_RAM(a)) { MEM_RAM_WATCH(a); *MEM_RAM_PTR(a) = v; return 0; }
    ev(0x75000000u ^ a); ev(v);
    return 1;
}
/* mem.c's mem_sq_flush, with the TA area logged (and a vertex parameter taken by the model) instead of parsed */
void mem_sq_flush(u32 a) {
    u32 sq = (a >> 5) & 1;
    u32 qacr = sh4_qacr(sq);
    u32 dst = (((qacr >> 2) & 7) << 26) | (a & 0x03FFFFE0u);
    const u32 *src = &g_sq[sq * 8];
    const int fifo = dst >= 0x10000000u && dst < 0x14000000u && !(dst & 0x01800000u);
    if (g_dyn && fifo) {
        const u32 ty = src[0] >> 29;
        if (g_half) {                                   /* a 64-byte vertex's second half */
            ev(0x7E000000u); for (int i = 0; i < 8; i++) ev(src[i]);
            g_half = 0; g_dyn_events++; return;
        }
        if (ty == 7 && !g_vf && !g_v2) {                /* a 64-byte vertex: its first half */
            ev(0x7F000000u); for (int i = 0; i < 8; i++) ev(src[i]);
            g_half = 1; g_dyn_events++; return;
        }
        if (ty == 0) {                                  /* a list end: the strip closed, the inline path left */
            ev(0x70000000u); for (int i = 0; i < 8; i++) ev(src[i]);
            g_open = 0; g_vf = 0; g_v2 = (src[1] >> 3) & 1; g_dyn_events++;
            if (g_irqmode) g_cpu.irq_dirty = 1;          /* the list end's interrupt (exact mode) */
            return;
        }
        if (ty == 4) {                                  /* a polygon header: the vertex format */
            ev(0x74000000u); for (int i = 0; i < 8; i++) ev(src[i]);
            g_open = 0; g_vf = (src[1] >> 2) & 1; g_v2 = !g_vf && ((src[1] >> 4) & 1);
            g_half = ((src[1] >> 5) & 1) && !g_vf; g_dyn_events++;
            return;
        }
    }
    if (dst >= 0x10000000u && dst < 0x14000000u) {
        if (!(dst & 0x01800000u) && (src[0] >> 29) == 7) {
#ifndef TXF_TEST_DECLINE
            ev(0x7A000000u ^ dst);
#endif
            ta_vtx(src, 0x7D000000u);
        } else {
            ev(0x7A000000u ^ dst);
            for (int i = 0; i < 8; i++) ev(src[i]);
        }
        return;
    }
    if (LIKELY(MEM_STORE_FAST(dst))) { memcpy(MEM_RAM_PTR(dst), src, 32); g_cpu.mem_stores += 8; return; }
    for (int i = 0; i < 8; i++) mem_write32(dst + i * 4, src[i]);
}
/* An instruction the stub cannot run: nothing happens (the driver gives the next slice). Inside a stage call (the
 * clipper under the walk) it would repeat for ever, so the glue then lets no further stage run in this case. */
static void op_stub(Sh4 *c, u16 op) { (void)op; c->pc -= 2; c->slice_left += 1; g_steps++; if (g_dg_ret) g_dg_allow = 0; }

static u32 g_seed = 1;
static u32 rnd(void) { g_seed ^= g_seed << 13; g_seed ^= g_seed >> 17; g_seed ^= g_seed << 5; return g_seed; }
static u32 rn(u32 n) { return rnd() % n; }
static void w32(u32 off, u32 v) { memcpy(g_ram_arr + (off & (RAM_SIZE - 1)), &v, 4); }
static void w16(u32 off, u16 v) { memcpy(g_ram_arr + (off & (RAM_SIZE - 1)), &v, 2); }
static u32 f2b(float f) { u32 v; memcpy(&v, &f, 4); return v; }

#define PR_TARGET 0x8C100000u
typedef struct { u32 n, h[96]; u32 end_pc; } Trace;

static u32 state_hash(const Sh4 *c) {
    u32 h = 2166136261u;
#define HH(x) h = (h ^ (u32)(x)) * 16777619u
    for (int i = 0; i < 16; i++) HH(c->r[i]);
    for (int i = 0; i < 8; i++) HH(c->r_bank[i]);
    for (int i = 0; i < 16; i++) HH(c->fr[i]);
    for (int i = 0; i < 16; i++) HH(c->xf[i]);
    HH(c->pc); HH(c->pr); HH(c->sr); HH(c->fpul); HH(c->fpscr); HH(c->gbr); HH(c->mach); HH(c->macl);
    HH(c->slice_left); HH(c->mem_stores); HH(c->code_gen); HH(c->irq_dirty); HH(c->native_insns);
    for (int i = 0; i < 16; i++) HH(g_sq[i]);
    HH(g_p4[0][14]); HH(g_p4[0][15]); HH(g_ev); HH(g_steps); HH(g_open); HH(g_cap);
    for (u32 i = 0; i < 20; i += 4) { u32 v; memcpy(&v, g_ram_arr + ((c->gbr + 68u + i) & (RAM_SIZE - 1)), 4); HH(v); }   /* the window words */
#undef HH
    return h;
}

static int is_cw(u32 pc) { return pc == CW_ENTRY || pc == CW_STRIP || pc == CW_TRI || pc == CW_POST || pc == CW_SEND; }
static int is_cl(u32 pc) { return pc == CL_ENTRY || pc == CL_BODY || pc == CL_EDGE || pc == CL_EMIT || pc == CL_RET1 || pc == CL_RET2; }

typedef struct { int vf, v2, allow; u32 open, cap; int half, irqmode; } TaStart;
static u64 g_runs, g_tris, g_whole, g_wholedecl, g_each, g_noroom, g_cwrb[4];   /* the runs in the current case */
static void run_case(int mode, const Sh4 *c0, const u32 *sq0, u32 qa, u32 qb, const TaStart *ta, u32 slice_seed, Trace *t) {
    Sh4 *c = &g_cpu;
    *c = *c0;
    memcpy(g_sq, sq0, sizeof g_sq);
    g_p4[0][14] = qa; g_p4[0][15] = qb;
    g_ev = 2166136261u; g_steps = 0;
    g_vf = ta->vf; g_v2 = ta->v2; g_open = ta->open; g_cap = ta->cap; g_dg_allow = ta->allow;
    g_half = ta->half; g_irqmode = ta->irqmode;
    g_dg_gen = 0; g_dg_ok = 0;
    g_nj_draw = mode ? NJD_CWRUN : 0;
    u64 d0[DN_N];
    memcpy(d0, g_dn[0], sizeof d0);
    u32 ss = slice_seed | 1;
    t->n = 0;
    for (int calls = 0; calls < 120; calls++) {
        const u32 st0 = g_steps;
        if (is_cw(c->pc)) nj_clip_walk(c);
        else nj_clipper(c);
        if (t->n < 96) t->h[t->n] = state_hash(c);
        t->n++;
        if (c->pc == PR_TARGET) break;
        if (!is_cw(c->pc) && !is_cl(c->pc)) break;   /* a mid-segment exit, the env walk */
        if (g_steps != st0) {                        /* nothing fitted: the next slice */
            ss ^= ss << 13; ss ^= ss >> 17; ss ^= ss << 5;
            c->slice_left = (ss & 7) == 0 ? 1 << 16 : 10 + (s32)(ss >> 8) % 900;
        }
    }
    t->end_pc = c->pc;
    g_runs = g_dn[0][DN_CWR_RUN] - d0[DN_CWR_RUN];
    g_tris = g_dn[0][DN_CWR_TRI] - d0[DN_CWR_TRI];
    g_whole = g_dn[0][DN_CWR_WHOLE] - d0[DN_CWR_WHOLE];
    g_wholedecl = g_dn[0][DN_CWR_WHOLE_DECL] - d0[DN_CWR_WHOLE_DECL];
    g_each = g_dn[0][DN_CWR_EACH] - d0[DN_CWR_EACH];
    g_noroom = g_dn[0][DN_CWR_CLOSE_NOROOM] - d0[DN_CWR_CLOSE_NOROOM];
    for (int i = 0; i < 4; i++) g_cwrb[i] = g_dn[0][DN_CWRB0 + i] - d0[DN_CWRB0 + i];
}

/* the cells: kinds of case, counted where a run batched at least one triangle */
enum { K_PLAIN, K_TRI_ENTRY, K_R6_0, K_R6_1, K_R6_FF, K_R7, K_R89_OUT, K_R11, K_R12_0, K_R12_1, K_GBR_ARENA, K_LISTS_WIN,
       K_GBR_VWIN, K_FIFO_END, K_FIFO_PAST, K_UNAL, K_Q44, K_Q33, K_Q34, K_Q43, K_QOTHER, K_TA_DIRECT_OFF, K_V64,
       K_V64_GEN, K_TA_OPEN, K_CAP_FULL, K_LONG, K_SL91, K_SL92, K_SL93, K_WATCH, K_IRQ, K_ENV, K_NO_STAGE, K_OUT0,
       K_OUTMANY, K_N };
static const char *const k_kname[K_N] = {
    "plain", "tri_entry", "r6_0", "r6_1", "r6_ffffffff", "r7_not_0", "r8_r9_outside_ram", "r11_not_e0", "r12_0",
    "r12_1", "gbr_in_arena", "lists_over_window_words", "gbr_in_vertex_window", "fifo_end", "fifo_past", "unaligned",
    "qacr_4_4", "qacr_3_3", "qacr_3_4", "qacr_4_3", "qacr_other", "ta_direct_off", "vertex64", "vertex64_generic",
    "ta_strip_open", "capture_full", "long_strips", "slice_91", "slice_92", "slice_93", "watched_window", "irq_pending",
    "env", "clipper_not_a_stage", "no_vertex_out", "many_out"};
/* what a cell needs: 0 a run batched triangles in some of its cases; 1 never (a run must not start: gbr in the
 * vertex window, r14 past the FIFO or unaligned, a QACR not 4/4, TA direct off, no inline path, the walk's entry
 * test, an interrupt pending, the env walk); 2 only reached (a forged register that a later strip head sets right,
 * a slice that ends at the triangle head) */
static int k_need(int k) {
    return k == K_GBR_VWIN || k == K_FIFO_PAST || k == K_UNAL || k == K_Q33 || k == K_Q34 || k == K_Q43 ||
           k == K_QOTHER || k == K_TA_DIRECT_OFF || k == K_V64 || k == K_V64_GEN || k == K_WATCH || k == K_IRQ ||
           k == K_ENV ? 1
         : k == K_R7 || k == K_R11 || k == K_R89_OUT || k == K_SL91 || k == K_R12_0 ? 2 : 0;
}

static u32 g_endpc[24], g_endn[24];
static void endpc(u32 pc) { for (int i = 0; i < 24; i++) { if (g_endn[i] && g_endpc[i] == pc) { g_endn[i]++; return; } if (!g_endn[i]) { g_endpc[i] = pc; g_endn[i] = 1; return; } } }
static u8 *g_t, *g_r;
static u8 g_cl0[RAM_SIZE >> 5], g_cl1[RAM_SIZE >> 5];

/* a 1/z: in (0, 1] unless pout (per mille) says out, with the edge values */
static u32 zval(u32 pout) {
    if (rn(1000) < pout) {
        static const u32 out[] = {0x00000000u, 0x80000000u, 0xBF800000u, 0x3F800001u, 0x40400000u, 0x7FC00000u,
                                  0x7F800000u, 0xFF800000u, 0x80000001u, 0x00000001u, 0x7F7FFFFFu};
        return out[rn(11)];
    }
    if (rn(40) == 0) return 0x3F800000u;             /* exactly 1: in */
    if (rn(200) == 0) return 0x00800000u;            /* the smallest normal: in */
    return f2b(0.002f + (float)rn(100000) / 100000.0f * 0.99f);
}

int main(int argc, char **argv) {
    const int ncase = argc > 1 ? atoi(argv[1]) : 2000;
    const u32 seed = argc > 2 ? (u32)strtoul(argv[2], 0, 0) : 20261117u;
    g_plant = argc > 3 ? atoi(argv[3]) : 0;
    g_dyn = argc > 4 ? atoi(argv[4]) : 0;
    g_seed = seed;
    g_t = malloc(RAM_SIZE); g_r = malloc(RAM_SIZE);
    if (!g_t || !g_r) { printf("njcw: FAIL out of memory\n"); return 1; }
    for (u32 i = 0; i < 65536; i++) g_ops[i] = op_stub;
    for (u32 i = 0; i < RAM_SIZE; i += 4) { u32 v = rnd(); memcpy(g_ram_arr + i, &v, 4); }
    memset(g_ram_arr + RAM_SIZE, RAM_PAD_FILL, RAM_PAD);
    u64 bad = 0, run_cases = 0, runs = 0, tris = 0, ended = 0, multi = 0, dtrace = 0, dram = 0, dcl = 0;
    u64 whole = 0, wholedecl = 0, each = 0, noroom = 0, cwrb[4] = {0}, tabad = 0;
    u64 kind_n[K_N] = {0}, kind_run[K_N] = {0};
    for (int k = 0; k < ncase; k++) {
        int kinds[K_N] = {0};
        Sh4 c0;
        memset(&c0, 0, sizeof c0);
        /* the arena: meshset, lists, colour table, stack; the vertex buffer in an area of its own */
        u32 A = 0x100000u + (rn(0x600) << 12), B = 0x800000u + (rn(0x600) << 12);
        if (rn(2)) { const u32 t = A; A = B; B = t; }
        for (u32 i = 0; i < 0x20000u; i += 4) w32(A + i, rnd());
        const u32 mir[4] = {0x8C000000u, 0x0C000000u, 0xAC000000u, 0x8D000000u};
        const u32 M0 = mir[rn(8) < 6 ? 0 : rn(4)];
        const u32 V = 8 + rn(56);
        const u32 vb = B + 0x400u + 16 * rn(64);
        const u32 pout = (u32[]){0, 0, 20, 100, 400, 1000}[rn(6)];
        if (pout == 0) kinds[K_OUT0] = 1;
        if (pout >= 400) kinds[K_OUTMANY] = 1;
        for (s32 i = -8; i < (s32)V + 8; i++) {
            const u32 e = vb + 16 * (u32)i;
            w32(e, rnd()); w32(e + 4, rnd()); w32(e + 8, zval(pout)); w32(e + 12, rnd());
        }
        const u32 il = A + 0x1000u + 2 * rn(64), ul = A + 0x8000u + 4 * rn(64), ct = A + 0x5000u + 4 * rn(64),
                  ms = A + 0x100u + 4 * rn(16), stk = A + 0x800u + 4 * rn(16);
        u32 gbr = 0x8C8FFE00u;
        const u32 pg = rn(100);
        if (pg < 15) { gbr = M0 | (A + 0x3000u + 4 * rn(128)); kinds[K_GBR_ARENA] = 1; }
        else if (pg < 20) {   /* gbr+80 on a vertex entry's 1/z word: inside the vertex window */
            gbr = M0 | ((vb + 16 * rn(V) + 8 - 80) & (RAM_SIZE - 1));
            kinds[K_GBR_VWIN] = 1;
        }
        const u32 nb = 1 + rn(6);
        u32 fixed = 0;
        const u32 pf = rn(100);
        if (pf < 10) fixed = 3; else if (pf < 18) fixed = 4; else if (pf < 20) fixed = 2 + rn(6);
        w16(ms + 2, (u16)nb); w32(ms + 4, M0 | il); w32(ms + 20, M0 | ul);
        w32(gbr + 56, M0 | ct); w32(gbr + 60, M0 | vb); w32(gbr + 84, fixed);
        w32(0x038F10u, 0x3B808083u);
        /* the screen parameters the clipper reads (0x8C8FFE00..0x8C8FFE18) */
        if (pg >= 20 || rn(2)) for (u32 i = 0; i < 0x1Cu; i += 4) w32(0x8FFE00u + i, f2b(1.0f + (float)rn(600)));
        u32 ipend = il;
        {   /* the index list: counts and indices */
            u32 p = il;
            const int lng = rn(10) == 0;
            if (lng) kinds[K_LONG] = 1;
            for (u32 s = 0; s < nb + 2; s++) {
                u32 n = 3 + rn(22);
                const u32 pn = rn(100);
                if (pn < 2) n = 2; else if (pn < 3) n = 1; else if (pn < 4) n = 0; else if (pn < 10) n |= 0x8000u;
                if (lng && rn(2)) n = 257 + rn(400);
                if (fixed == 0) { w16(p, (u16)n); p += 2; }
                const u32 cnt = fixed ? fixed : (n & 0x7FFFu);
                for (u32 i = 0; i < cnt && p < A + 0x4F00u; i++) { w16(p, (u16)(s16)((s32)rn(V + 8) - 4)); p += 2; }
            }
            ipend = p;
        }
        for (u32 i = 0; i < 0x6000u; i += 2) w16(ul + i, (u16)rnd());
        /* the lists over the window words (gbr in the arena) */
        if (kinds[K_GBR_ARENA] && rn(3) == 0) {
            const u32 g = (gbr + 68u) & (RAM_SIZE - 1);
            if (rn(2)) { w32(ms + 4, M0 | (g - 2u * rn(6))); }
            else { w32(ms + 20, M0 | (g - 4u * rn(6))); }
            kinds[K_LISTS_WIN] = 1;
        }
        /* the store-queue pointer: the polygon FIFO's addresses (bits 0x01800000 clear) */
        u32 r14 = 0xE0000000u | (rn(2) << 25) | (32 * rn(0x30000));
        const u32 pd = rn(100);
        if (pd < 10) { r14 = 0xE0000000u | (0x00800000u - 32 * (1 + rn(rn(2) ? 4 : 12))); kinds[K_FIFO_END] = 1; }
        else if (pd < 12) { r14 = 0xE0000000u | (0x00800000u + 32 * rn(8)); kinds[K_FIFO_PAST] = 1; }
        if (rn(40) == 0) { r14 += (u32[]){1, 4, 16, 28}[rn(4)]; kinds[K_UNAL] = 1; }
        u32 qa = 0x10, qb = 0x10;
        const u32 pq = rn(100);
        if (pq < 4) qa = qb = 0x0C; else if (pq < 7) qb = 0x10, qa = 0x0C; else if (pq < 10) qa = 0x10, qb = 0x0C;
        else if (pq < 12) qa = qb = 0x1C;
        kinds[qa == 0x10 && qb == 0x10 ? K_Q44 : qa == 0x0C && qb == 0x0C ? K_Q33 : qa == 0x0C ? K_Q34 : qb == 0x0C ? K_Q43 : K_QOTHER] = 1;
        if (qa == 0x0C || qb == 0x0C) {   /* a RAM destination: keep it out of the arena's first half */
            r14 = (r14 & ~0x00FFFFFFu) | ((0x200000u + 32 * rn(0x10000)) & 0x00FFFFE0u) | (r14 & 31u);
        }
        g_ta_direct = rn(30) != 0;
        if (!g_ta_direct) kinds[K_TA_DIRECT_OFF] = 1;
        TaStart ta = {1, 0, 1, 0, 1u << 20, 0, 0};
        if (g_dyn) {   /* the list end's interrupt in a third of the cases; a 64-byte vertex's half sent before */
            ta.irqmode = rn(3) == 0;
            if (rn(40) == 0) { ta.vf = 0; ta.v2 = 0; ta.half = 1; }
        }
        const u32 pt = rn(100);
        if (pt < 6) { ta.vf = 0; ta.v2 = 0; kinds[K_V64] = 1; }
        else if (pt < 10) { ta.vf = 0; ta.v2 = 1; kinds[K_V64_GEN] = 1; }
        else if (pt < 16) { ta.open = 1 + rn(3); kinds[K_TA_OPEN] = 1; }
        else if (pt < 24) { ta.cap = rn(12); kinds[K_CAP_FULL] = 1; }
        if (rn(10) == 0) { ta.allow = 0; kinds[K_NO_STAGE] = 1; }
        memset(g_cl0, 0, sizeof g_cl0);
        if (rn(25) == 0) {   /* a watched line at the window words (the walk's entry test) */
            g_cl0[((gbr + 68u + 4u * rn(4)) & (RAM_SIZE - 1)) >> 5] = (u8)(1u << rn(8)) | (u8)(rn(4) == 0 ? rnd() : 0);
            kinds[K_WATCH] = 1;
        }
        if (rn(12) == 0) g_cl0[(il & (RAM_SIZE - 1)) >> 5] = 0xFF;   /* a watched line on a list: reads only */
        c0.r[2] = M0 | ms;
        c0.r[3] = rnd(); c0.r[4] = rnd(); c0.r[5] = rnd();
        c0.r[6] = rn(25) == 0 ? 0x00400000u : rnd() & ~0x00400000u;
        c0.r[14] = r14; c0.r[15] = M0 | (stk + 0x40u);
        for (int i = 0; i < 16; i++) c0.fr[i] = rnd();
        for (int i = 0; i < 16; i++) c0.xf[i] = rnd();
        for (int i = 0; i < 8; i++) c0.r_bank[i] = rnd();
        c0.gbr = gbr; c0.pc = CW_ENTRY; c0.pr = PR_TARGET; c0.sr = 0x40000000u | (rnd() & 1);
        c0.fpscr = 0x00040001u; c0.fpul = rnd();
        if (rn(100) < (g_dyn ? 60u : 30u)) {   /* at the triangle head, with the registers a strip head leaves (and forged ones) */
            kinds[K_TRI_ENTRY] = 1;
            c0.pc = CW_TRI;
            c0.r[3] = M0 | ct; c0.r[5] = M0 | vb;
            c0.r[4] = M0 | (il + 2 * rn(40)); c0.r[1] = M0 | (ul + 4 * rn(40));
            c0.r[8] = M0 | (vb + 16 * rn(V)); c0.r[9] = M0 | (vb + 16 * rn(V));
            c0.r[10] = rnd(); c0.r[11] = 0xE0000000u; c0.r[12] = 1 + rn(20); c0.r[7] = 0;
            c0.fr[11] = 0x3B808083u;
            const u32 p6 = rn(8);
            c0.r[6] = p6 < 3 ? 0 : p6 < 5 ? 1 : p6 < 7 ? 0xFFFFFFFFu : 2 + rn(30);
            kinds[p6 < 3 ? K_R6_0 : p6 < 5 ? K_R6_1 : p6 < 7 ? K_R6_FF : K_TRI_ENTRY] = 1;
            const u32 px = rn(100);
            if (px < 8) { c0.r[7] = (u32[]){1, 2, 16, 32, 17, 51}[rn(6)]; kinds[K_R7] = 1; }
            else if (px < 16) { c0.r[11] = (u32[]){0xF0000000u, 0xE0000001u, 0x80000000u, 0}[rn(4)]; kinds[K_R11] = 1; }
            else if (px < 22) { if (rn(2)) c0.r[8] = rnd() | 0x10000000u; else c0.r[9] = 0x00800000u + rn(0x1000); kinds[K_R89_OUT] = 1; }
            else if (px < 26) { c0.r[12] = 0; kinds[K_R12_0] = 1; }
            else if (px < 32) { c0.r[12] = 1; kinds[K_R12_1] = 1; }
            if (g_dyn && rn(3) == 0) {   /* DYN: an r11 of the kinds that change the parser's state */
                c0.r[11] = (u32[]){0xF0000000u, 0xE0000001u, 0x80000000u, 0, 0x80000000u, 0, 0x00000001u, 0x9FFFFFFFu}[rn(8)];
                kinds[K_R11] = 1;
            }
            w32(gbr + 68, 1 + rn(4)); w32(gbr + 72, rnd()); w32(gbr + 76, rnd()); w32(gbr + 80, rnd());
            /* the stack the walker's end pops: r3, r4, r7, r13, pr */
            const u32 sp = stk + 0x40u;
            for (u32 i = 0; i < 4; i++) w32(sp + 4 * i, rnd());
            w32(sp + 16, PR_TARGET);
        }
        if (c0.r[6] & 0x00400000u && c0.pc == CW_ENTRY) kinds[K_ENV] = 1;
        if (!kinds[K_TRI_ENTRY] && !kinds[K_ENV]) kinds[K_PLAIN] = 1;
        c0.slice_left = rn(10) < 3 ? 1 << 16 : 10 + (s32)rn(900);
        if (c0.pc == CW_TRI && rn(8) == 0) {
            const int d = (int)rn(3);
            c0.slice_left = 91 + d;
            kinds[d == 0 ? K_SL91 : d == 1 ? K_SL92 : K_SL93] = 1;
        }
        c0.irq_dirty = rn(60) == 0;
        if (c0.irq_dirty) kinds[K_IRQ] = 1;
        c0.mem_stores = rnd(); c0.code_gen = rnd();
        u32 sq0[16];
        for (int i = 0; i < 16; i++) sq0[i] = rnd();
        const u32 slice_seed = rnd();
        (void)ipend;

        memcpy(g_t, g_ram_arr, RAM_SIZE);
        Trace told, tnew;
        memcpy(g_code_line, g_cl0, sizeof g_cl0);
        run_case(0, &c0, sq0, qa, qb, &ta, slice_seed, &told);
        const Sh4 cold = g_cpu;
        const u32 open_old = g_open, cap_old = g_cap;
        if (g_runs) { printf("njcw: FAIL a run ran with g_nj_draw = 0\n"); return 1; }
        memcpy(g_r, g_ram_arr, RAM_SIZE);
        memcpy(g_cl1, g_code_line, sizeof g_cl1);
        memcpy(g_ram_arr, g_t, RAM_SIZE);
        memcpy(g_code_line, g_cl0, sizeof g_cl0);
        const u64 tab0 = g_ta_bad;
        run_case(1, &c0, sq0, qa, qb, &ta, slice_seed, &tnew);
        int b = 0;
        if (told.n != tnew.n || told.end_pc != tnew.end_pc || memcmp(told.h, tnew.h, sizeof(u32) * (told.n < 96 ? told.n : 96))) { b = 1; dtrace++; }
        if (memcmp(g_r, g_ram_arr, RAM_SIZE)) { b = 1; dram++; }
        if (memcmp(g_cl1, g_code_line, sizeof g_cl1)) { b = 1; dcl++; }
        if (g_ta_bad != tab0) { b = 1; tabad += g_ta_bad - tab0; }
        if (b) {
            bad++;
            if (bad <= 8) {
                printf("MISMATCH case %d: A %06X B %06X gbr %08X r14 %08X qacr %02X/%02X fixed %X nb %u pc %08X slice %d "
                       "returns %u / %u end pc %08X / %08X ta open %u/%u cap %u/%u runs %llu\n",
                       k, A, B, gbr, r14, qa, qb, fixed, nb, c0.pc, (int)c0.slice_left, told.n, tnew.n, told.end_pc,
                       tnew.end_pc, open_old, g_open, cap_old, g_cap, (unsigned long long)g_runs);
                u32 first = 0;
                while (first < told.n && first < tnew.n && first < 96 && told.h[first] == tnew.h[first]) first++;
                printf("   first differing return %u\n", first);
                for (int i = 0; i < 16; i++) if (cold.r[i] != g_cpu.r[i]) printf("   r%d %08X / %08X\n", i, cold.r[i], g_cpu.r[i]);
                for (int i = 0; i < 16; i++) if (cold.fr[i] != g_cpu.fr[i]) printf("   fr%d %08X / %08X\n", i, cold.fr[i], g_cpu.fr[i]);
                if (cold.fpul != g_cpu.fpul) printf("   fpul %08X / %08X\n", cold.fpul, g_cpu.fpul);
                if (cold.sr != g_cpu.sr) printf("   sr %08X / %08X\n", cold.sr, g_cpu.sr);
                if (cold.slice_left != g_cpu.slice_left) printf("   slice %d / %d\n", (int)cold.slice_left, (int)g_cpu.slice_left);
                if (cold.mem_stores != g_cpu.mem_stores) printf("   stores +%u / +%u\n", cold.mem_stores - c0.mem_stores, g_cpu.mem_stores - c0.mem_stores);
                u32 shown = 0;
                for (u32 i = 0; i < RAM_SIZE && shown < 4; i++) if (g_r[i] != g_ram_arr[i]) { printf("   RAM %06X %02X / %02X\n", i, g_r[i], g_ram_arr[i]); shown++; }
            }
        }
        endpc(told.end_pc);
        if (told.end_pc == PR_TARGET) ended++;
        if (told.n > 1) multi++;
        if (g_runs) { run_cases++; runs += g_runs; tris += g_tris; }
        whole += g_whole; wholedecl += g_wholedecl; each += g_each; noroom += g_noroom;
        for (int i = 0; i < 4; i++) cwrb[i] += g_cwrb[i];
        for (int i = 0; i < K_N; i++) if (kinds[i]) { kind_n[i]++; if (g_runs) kind_run[i]++; }
        /* the next case starts from the second run's RAM (any content will do) */
    }
    printf("njcw: %d cases (seed %u%s): runs in %llu cases (%llu runs, %llu triangles; ended: fit/budget/exit %llu, "
           "vertex out %llu, strip end %llu); strips sent whole %llu, ta_strips declined %llu, sends one by one %llu, "
           "closes without room %llu; %llu ran to the return, %llu had more than one native return; mismatches %llu "
           "(returns %llu, RAM %llu, code lines %llu, ta_strips outside its contract %llu)\n",
           ncase, seed, g_plant ? ", PLANTED FAULT" : "", (unsigned long long)run_cases, (unsigned long long)runs,
           (unsigned long long)tris, (unsigned long long)cwrb[1], (unsigned long long)cwrb[2], (unsigned long long)cwrb[3],
           (unsigned long long)whole, (unsigned long long)wholedecl, (unsigned long long)each, (unsigned long long)noroom,
           (unsigned long long)ended, (unsigned long long)multi, (unsigned long long)bad, (unsigned long long)dtrace,
           (unsigned long long)dram, (unsigned long long)dcl, (unsigned long long)tabad);
    for (int i = 0; i < 24; i++) if (g_endn[i]) printf("  end pc %08X: %u cases\n", g_endpc[i], g_endn[i]);
    int cells_ok = 1;
    printf("  cells (cases / with a run):");
    for (int i = 0; i < K_N; i++) {
        printf(" %s %llu/%llu", k_kname[i], (unsigned long long)kind_n[i], (unsigned long long)kind_run[i]);
        if (kind_n[i] == 0 || (k_need(i) == 0 && kind_run[i] == 0) || (k_need(i) == 1 && kind_run[i] != 0)) { cells_ok = 0; printf(" (!)"); }
    }
    printf("\n");
    if (!whole || !wholedecl || !each || !noroom) cells_ok = 0;
    if (g_dyn && !g_plant) {
        const int ok = bad == 0 && g_dyn_events > 0 && tris > 0;
        printf("njcw: %s %d cases with the TA model changing state, 0 = %llu mismatches, %llu state changes, runs batched "
               "%llu triangles in %llu cases\n", ok ? "OK" : "FAIL", ncase, (unsigned long long)bad,
               (unsigned long long)g_dyn_events, (unsigned long long)tris, (unsigned long long)run_cases);
        return !ok;
    }
    if (g_plant) {
        const int ok = bad > 0;
        printf("njcw: %s planted fault %d: %llu mismatches in %d cases\n", ok ? "OK" : "FAIL", g_plant, (unsigned long long)bad, ncase);
        return !ok;
    }
    const int ok = bad == 0 && cells_ok;
    printf("njcw: %s %d cases, 0 = %llu mismatches, runs batched %llu triangles in %llu cases, every cell %s\n",
           ok ? "OK" : "FAIL", ncase, (unsigned long long)bad, (unsigned long long)tris, (unsigned long long)run_cases,
           cells_ok ? "reached" : "NOT reached (or a run in a case where it must not start)");
    return !ok;
}

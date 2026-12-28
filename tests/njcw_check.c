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
 *   build/tests/njcw.exe CASES [SEED] [PLANT] [DYN] [CLIP] [MODE] [OUT]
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
 * state.
 *
 * CLIP m compares the near clip as plain code (g_nj_clip = m, natives/nearclip.h) with the walk and the clipper as they
 * are (0), both with NJD_CWRUN on. The states are then made for it: depths mostly plain ones on both sides of the near
 * plane, strips of every mixture (nothing out, single vertices out, runs out, all out), also 0, exactly 1, a value
 * whose reciprocal is exactly 1, denormal, infinite and NaN; the real sh4_set_sr with the register banks as the game
 * has them (and not, and with an interrupt mask); both rounding modes; watched lines at the window words, the
 * clipper's records and the stack; the stack over a list; slices that end anywhere; the ends of both vertex budgets;
 * and at random heads the plain form hands over to the old code (NC_HAND), which must go on as if nothing had been.
 * The whole CPU structure is compared at the end of a case. PLANT 21 on are the faults of nearclip.h; the last lines
 * say what each form took, and every one of them must have been taken. Each case runs with denormals flushed to 0 or
 * kept.
 *
 * MODE n (with CLIP) aims at one thing instead, at the game's places (PLANT 35 on are found by these):
 *    1 the slice ends at every instruction          2 every triple of 30 depths, both roundings
 *    3 one watched word, everywhere it can matter   4 the ends of the FIFO, of the capture's room and of long strips
 *    5 interrupts between the returns, short slices, odd values in r11
 *    6 odd screen parameters, places and UV scale   7 the places against each other and the ends of RAM
 *    8 a list over the window words, the records, the stack or the end of RAM
 *    9 any register bank and mode in SR; half of them with the other bank made so that a walk can go on with it
 *   10 a colour or a vertex on one of the clipper's stack words
 *   11 strips that end just before, at and past the batch's 256 vertices
 *   12 for OUT 4: a batch, a cut triangle that is left out at its place k, and a second batch that ends at its own place
 *      k: the last vertices are the second batch's, not the cut's (PLANT 60)
 *
 * OUT m (with CLIP): the second run leaves out what lies outside the picture (g_offscreen, natives/offscreen.h): 4 the cut
 * triangles whose corners lie beyond one same edge, 2 the whole walk of a model whose points all do (the points are then
 * made so in most cases). The TA model keeps the vertices of both runs instead of hashing them: what the second one sent
 * must be what the first one sent, in order, but for strips of which every triangle lies outside; the first strip of all is
 * never one of these with 4 alone; the depth ranges must be equal, and so must everything of the game's. PLANT 44 to 49, 54.
 * 8 as well: with the wide sides, 50 dots out (g_off_wide: 3D above 15 px). PLANT 55.
 * 16 as well: a picture of another size than 640 x 480 (g_ta_640 0), where nothing may be left out. PLANT 56.
 */
static int g_plant;
static int g_clip;      /* CLIP */
static int g_dyn;       /* DYN: the TA model changes state (list end, polygon header, 64-byte vertex halves) */
static int g_out;       /* OUT: g_offscreen in the second run (8: g_off_wide; 16: g_ta_640 0, taken off at the start) */
#define NJ_PLANT(k) (g_plant == (k))
enum { NC_DROPPED, NC_CUT3, NC_CUT4, NC_CUT_DECL, NC_STRIPS, NC_TRIS, NC_VERTS, NC_OUT_STRIP, NC_FLUSH, NC_NOTOK,
       NC_LEFT, NC_AGAIN, NC_FOUR, NC_TAIL, NC_N };
static const char *const k_ncname[NC_N] = {"dropped", "cut3", "cut4", "cut_declined", "strips", "triangles", "vertices",
    "odd_strips", "flushes", "not_ok", "cuts_left_out", "made_again", "a_four_first", "at_the_end"};
static unsigned long long g_nc[NC_N];
static unsigned g_hand;     /* one in g_hand heads is handed over (0: none) */
static unsigned nc_rnd(void) { static unsigned s = 77; s = s * 1103515245u + 12345u; return s >> 16; }
#define NC_COUNT(k, n) (g_nc[k] += (n))
#define NC_HAND() (g_hand && nc_rnd() % g_hand == 0)
/* the state at every strip and triangle head of the reference run, by its place in the slice; a head that the run with the
 * plain form comes to must have had there the same registers, banks, floats and window words */
#define NC_SEEN(c, left) nc_seen((c), (left))
struct Sh4;
static void nc_seen(const struct Sh4 *c, int left);
#include "core/natives/ninja_native.c"
#include <fenv.h>
#if defined(__SSE2__) || defined(_M_X64)
#include <pmmintrin.h>
#include <xmmintrin.h>
static void flush_zero(int on) {   /* denormals as 0, as the console and the runner have it */
    _MM_SET_FLUSH_ZERO_MODE(on ? _MM_FLUSH_ZERO_ON : _MM_FLUSH_ZERO_OFF);
    _MM_SET_DENORMALS_ZERO_MODE(on ? _MM_DENORMALS_ZERO_ON : _MM_DENORMALS_ZERO_OFF);
}
#else
static void flush_zero(int on) { (void)on; }
#endif
#include <stdio.h>
#include <stdlib.h>

_Alignas(64) u8 g_ram_arr[RAM_SIZE + RAM_PAD];   /* as the runner's: the RAM sink assumes 32-byte lines */
u8 g_code_line[RAM_SIZE >> 5];
u32 g_sq[16];
u32 g_p4[256][64];
Sh4 g_cpu;
OpFn g_ops[65536];
int g_ta_direct = 1;
int g_nj_draw, g_nj_clip, g_offscreen, g_off_wide, g_ta_640 = 1;
NjOut g_nj_out;
u64 g_rl_hits[3];
int (*g_rl_hook)(Sh4 *c, const struct Sh4RetLink *e);
void recomp_rl_miss_k2(Sh4 *c) { (void)c; }
void recomp_rl_miss(Sh4 *c) { (void)c; }
int recomp_code_ok(u32 lo, u32 bytes, u32 hash, u32 *epoch, u8 *ok) { (void)lo; (void)bytes; (void)hash; (void)epoch; (void)ok; return 1; }
const RecompFront *recomp_lookup_fit(u32 pc, s32 budget) { (void)pc; (void)budget; return NULL; }
void sh4_set_sr(Sh4 *c, u32 v) {   /* sh4.c's */
    if (!g_clip) { c->sr = v; return; }
    v &= SR_MASK;
    const u32 old = c->sr;
    if (((old & SR_MD) && (old & SR_RB)) != ((v & SR_MD) && (v & SR_RB)))
        for (int i = 0; i < 8; i++) { const u32 t = c->r[i]; c->r[i] = c->r_bank[i]; c->r_bank[i] = t; }
    c->sr = v;
    if (((old & SR_BL) && !(v & SR_BL)) || (v & SR_IMASK) < (old & SR_IMASK)) c->irq_dirty = 1;
}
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
/* OUT: the vertices each run sent, its depth range (as ta.c z_range counts it) */
#define SNT_MAX 60000u
static u32 g_snt[2][SNT_MAX][8], g_sntn[2], g_z[2][2];
static int g_sntrun;
void ta_z_add(u32 z) {
    if (z - 0x00800000u > 0x7149F2CAu - 0x00800000u) return;
    if (z < g_z[g_sntrun][0]) g_z[g_sntrun][0] = z;
    if (z > g_z[g_sntrun][1]) g_z[g_sntrun][1] = z;
}
int ta_z_has(u32 lo, u32 hi) { return lo >= g_z[g_sntrun][0] && hi <= g_z[g_sntrun][1]; }
static u64 g_outtris, g_outbad, g_outlong;  /* triangles left out; comparisons that failed; cases too long to compare */
static int tri_out(const u32 (*v)[8]) {     /* outside, with a little less room than the rule leaves (the clipper rounds) */
    f32 x[3], y[3];
    for (int i = 0; i < 3; i++) { memcpy(&x[i], &v[i][1], 4); memcpy(&y[i], &v[i][2], 4); }
    const f32 s = g_out & 8 ? 40 : 8;
    return (x[0] < -s && x[1] < -s && x[2] < -s) || (x[0] > 640 + s && x[1] > 640 + s && x[2] > 640 + s) ||
           (y[0] < -8 && y[1] < -8 && y[2] < -8) || (y[0] > 488 && y[1] > 488 && y[2] > 488);
}
static int out_cmp(u32 counted, int all, int odd) {
    const u32 n0 = g_sntn[0], n1 = g_sntn[1];
    u32 j = 0, left = 0;
    int b = 0;
    if (n0 >= SNT_MAX) { g_outlong++; return 0; }   /* a walk that went on over random lists: the states alone */
    for (u32 i = 0, e; i < n0; i = e + 1) {
        for (e = i; e + 1 < n0 && !(g_snt[0][e][0] >> 28 & 1); e++) {}
        const u32 m = e + 1 - i;
        if (j + m <= n1 && !memcmp(g_snt[0][i], g_snt[1][j], 32 * m)) { j += m; continue; }
        if (m < 3 || (!all && i == 0)) b |= 1;
        else for (u32 t = i; t + 2 <= e; t++) {
            left++;
            if (!odd && !tri_out((const u32 (*)[8])g_snt[0][t])) {
                b |= 2;
                for (u32 q = t; g_outbad < 8 && q < t + 3; q++) printf("  %g %g %g\n", u2f(g_snt[0][q][1]), u2f(g_snt[0][q][2]), u2f(g_snt[0][q][3]));
            }
        }
    }
    if (j != n1) b |= 4;
    if (left != counted) b |= 8;
    if (g_z[0][0] != g_z[1][0] || g_z[0][1] != g_z[1][1]) b |= 16;
    if (left && !g_ta_640) b |= 32;
    g_outtris += left;
    if (b && g_outbad++ < 8)
        printf("  what was sent: fault %d (1 no triangle or the first, 2 not outside, 4 more or other vertices, 8 the count %u is not "
               "%u, 16 the depths %08X-%08X / %08X-%08X, 32 the picture has another size)\n", b, counted, left, g_z[0][0], g_z[0][1],
               g_z[1][0], g_z[1][1]);
    return b;
}
static void ta_vtx(const u32 *p, u32 tag) {
    if (g_out) {
        u32 (*const s)[8] = g_snt[g_sntrun];
        const u32 n = g_sntn[g_sntrun];
        if (n < SNT_MAX) { memcpy(s[n], p, 32); g_sntn[g_sntrun]++; }
        if (g_open >= 2 && n < SNT_MAX) for (u32 j = 0; j < 3 && j <= n; j++) ta_z_add(s[n - j][3]);
        g_open = (p[0] >> 28) & 1 ? 0 : g_open + 1;
        return;
    }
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
int g_ta_stripjob, g_ta_stripidx;
u32 (*ta_strips_room(u32 **len))[8] { (void)len; return NULL; }
int ta_tris_open(TaTris *t) { (void)t; return 0; }
void ta_tris_close(const TaTris *t, u32 nv, u32 nt) { (void)t; (void)nv; (void)nt; }
void ta_tris_hash(const u32 *o, u32 n) { (void)o; (void)n; }
int g_state_extra;
int ta_strips(const u32 (*w)[8], const u32 *len, u32 k) {
    u32 n = 0, nt = 0;
    for (u32 j = 0; j < k; j++) n += len[j];
    if (w == (const u32 (*)[8])g_txf_w && n > TXF_MAX) g_ta_bad++;   /* past the batch's end */
    if (!g_vf) return 0;
    n = 0;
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
            if (!g_out) ev(0x7A000000u ^ dst);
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
/* OUT: the model lies outside; its depths; the range at the start; a depth so far off (or, MODE 6, a screen parameter, or a
 * list that goes on over random words, or, MODE 8, one that the walk itself stores into) that the clipper's own arithmetic
 * breaks down: then what is left out need not lie outside after it */
static struct { u32 on, lo, hi; u32 z[2]; int odd; } g_outcase;
static u64 g_outwhole;
static int g_mode;
/* every index of the meshset's lists is one of the points made (entered at its head: the walk ends with the last strip) */
static int lists_inside(const Sh4 *c, u32 V) {
    if (c->pc != CW_ENTRY) return 0;
    const u32 ms = c->r[2] & (RAM_SIZE - 1), fixed = ram_rdw(g_ram_arr + ((c->gbr + 84u) & (RAM_SIZE - 4)));
    u32 p = ram_rdw(g_ram_arr + ms + 4) & (RAM_SIZE - 2);
    for (u32 nb = (u32)ram_rds(g_ram_arr + ms + 2) & 0xFFFFu; nb; nb--) {
        u32 n = fixed;
        if (!fixed) { if (p >= RAM_SIZE) return 0; n = (u32)ram_rds(g_ram_arr + p) & 0x7FFFu; p += 2; }
        if (n < 3 || n > 2000 || p + 2 * n > RAM_SIZE) return 0;
        for (; n; n--, p += 2) if ((u32)(ram_rds(g_ram_arr + p) + 8) >= V + 16) return 0;
    }
    return 1;
}
static void out_case(const Sh4 *c, u32 vb, u32 V) {
    const u32 a = (vb - 128) & (RAM_SIZE - 1);
    if (!g_out) return;
    const int ins = lists_inside(c, V);
    g_outcase.on = (g_out & NJO_NEAR) && ins && off_near((const OffU32 *)(g_ram_arr + a), V + 16, g_out >> 3 & 1, &g_outcase.lo, &g_outcase.hi);
    g_outwhole += g_outcase.on;
    if (g_outcase.on && rn(3) == 0) {   /* the range so far has the model's points, but perhaps not the near plane */
        const u32 up = g_outcase.hi < 0x3F800000u ? 0x3F800000u - g_outcase.hi : 0;
        g_outcase.z[0] = g_outcase.lo - (rn(2) ? rn(1000) : 0);
        g_outcase.z[1] = g_outcase.hi + (rn(2) && up ? rn(up + 2) : 0);
    }
    g_outcase.odd = g_mode == 6 || g_mode == 8 || !ins;
    for (u32 i = 0; i < V + 16; i++) {
        const u32 e = ram_rdw(g_ram_arr + a + 16 * i + 8) >> 23 & 255u;
        g_outcase.odd |= e < 107 || e > 147;        /* 2^-20 .. 2^20 */
    }
}
static int g_irqcalls, g_firstcost;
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
    g_nj_draw = mode || g_clip ? NJD_CWRUN : 0;
    g_nj_clip = mode ? g_clip : 0;
    if (g_out) {
        g_sntrun = mode; g_sntn[mode] = 0;
        g_z[mode][0] = g_outcase.z[0]; g_z[mode][1] = g_outcase.z[1];
        g_offscreen = mode ? g_out & 7 : 0;
        g_off_wide = g_out >> 3 & 1;
        g_nj_out = (NjOut){.on = mode && g_outcase.on, .zlo = g_outcase.lo, .zhi = g_outcase.hi};
    }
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
        if (calls == 0) g_firstcost = c0->slice_left - c->slice_left;
        if (g_irqcalls) { ss = ss * 1103515245u + 12345u; c->irq_dirty = (ss >> 20) % 3 == 0; }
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

static struct { u32 left, r4, h; } g_seen[1 << 16];
static u32 g_seenn, g_seenat, g_seenmode;
static unsigned long long g_seenbad, g_seencmp, g_seennew;
static void nc_seen(const Sh4 *c, int left) {
    if (!g_clip) return;
    u32 h = 2166136261u;
#define HH(x) h = (h ^ (u32)(x)) * 16777619u
    if (g_seenmode && g_seenat >= g_seenn) return;
    for (int i = 0; i < 16; i++) { HH(c->r[i]); HH(c->fr[i]); }
    for (int i = 0; i < 8; i++) HH(c->r_bank[i]);
    HH(c->sr); HH(c->fpul); HH(c->mach); HH(c->macl); HH(c->pr); HH(c->mem_stores);
    if (MEM_RAM(c->gbr + 68u)) for (u32 i = 0; i < 5; i++) HH(ram_rd32((c->gbr & ~3u) + 68u + 4 * i));
#undef HH
    if (!g_seenmode) {
        if (g_seenn < 1 << 16) { g_seen[g_seenn].left = (u32)left; g_seen[g_seenn].r4 = c->r[4]; g_seen[g_seenn++].h = h; }
        return;
    }
    u32 i = g_seenat;
    while (i < g_seenn && (g_seen[i].left != (u32)left || g_seen[i].r4 != c->r[4])) i++;
    if (i == g_seenn) { g_seennew++; return; }      /* cw_run went over it in the other run: the return compares */
    g_seencmp++;
    g_seenbad += g_seen[i].h != h;
    g_seenat = i + 1;
}

/* a coordinate up to reach hundredths of a dot beyond the edge e of the picture (0 left, 1 right, 2 above, 3 below), of a point
 * in front of the eye or behind it */
static f32 beyond(u32 e, int behind, u32 reach) {
    const f32 far = (f32)rn(reach) / 100.0f + 0.01f;
    if (!(e & 1)) return behind ? -31.9f + far : -32.0f - far;
    return behind ? (e & 2 ? 511.9f : 671.9f) - far : (e & 2 ? 512.0f : 672.0f) + far;
}
static u32 g_endpc[24], g_endn[24];
static void endpc(u32 pc) { for (int i = 0; i < 24; i++) { if (g_endn[i] && g_endpc[i] == pc) { g_endn[i]++; return; } if (!g_endn[i]) { g_endpc[i] = pc; g_endn[i] = 1; return; } } }
static u8 *g_t, *g_r;
static u8 g_cl0[RAM_SIZE >> 5], g_cl1[RAM_SIZE >> 5];

/* a 1/z: in (0, 1] unless pout (per mille) says out, with the edge values */
static int g_clean;   /* CLIP: a case with plain depths only (both sides of the near plane) */
static u32 zval(u32 pout) {
    if (g_clip && rn(1000) < pout && (g_clean || rn(30))) {       /* CLIP: a plain vertex on the wrong side */
        const f32 z = 0.0005f + (f32)rn(100000) / 100000.0f * (rn(3) ? 0.9f : 0.01f);
        return f2b(rn(2) ? 1.0f / z : -z * (f32)(1 + rn(40)));
    }
    if (g_clean) return f2b(0.002f + (float)rn(100000) / 100000.0f * 0.99f);
    if (g_clip && rn(150) == 0) return 0x3F7FFFFFu;  /* its reciprocal is exactly 1 when rounded toward zero */
    if (rn(1000) < pout) {
        static const u32 out[] = {0x00000000u, 0x80000000u, 0xBF800000u, 0x3F800001u, 0x40400000u, 0x7FC00000u,
                                  0x7F800000u, 0xFF800000u, 0x80000001u, 0x00000001u, 0x7F7FFFFFu};
        return out[rn(11)];
    }
    if (rn(40) == 0) return 0x3F800000u;             /* exactly 1: in */
    if (rn(200) == 0) return 0x00800000u;            /* the smallest normal: in */
    return f2b(0.002f + (float)rn(100000) / 100000.0f * 0.99f);
}

/* ---- MODE: the aimed cases. Only the places a case can store to are compared and put back (g_rg); a store anywhere
 * else is a fault of its own (g_aout). ---- */
static struct { u32 o, n; } g_rg[12]; static int g_nrg;
static unsigned long long g_acmp, g_abad, g_aout;
static void rg_add(u32 o, u32 n) {
    if (o > RAM_SIZE) return;
    if (o + n > RAM_SIZE) n = RAM_SIZE - o;
    g_rg[g_nrg].o = o; g_rg[g_nrg++].n = n;
}
static void rg_restore(void) { for (int i = 0; i < g_nrg; i++) memcpy(g_ram_arr + g_rg[i].o, g_t + g_rg[i].o, g_rg[i].n); }
static int cmp2(const Sh4 *c0, const u32 *sq0, u32 qa, u32 qb, const TaStart *ta, u32 seed, const char *tag, int v) {
    static Trace a, b;
    memcpy(g_code_line, g_cl0, sizeof g_cl0); g_seenmode = 0; g_seenn = 0;
    run_case(0, c0, sq0, qa, qb, ta, seed, &a);
    const Sh4 cold = g_cpu; const int fc = g_firstcost;
    for (int i = 0; i < g_nrg; i++) memcpy(g_r + g_rg[i].o, g_ram_arr + g_rg[i].o, g_rg[i].n);
    memcpy(g_cl1, g_code_line, sizeof g_cl1);
    rg_restore();
    memcpy(g_code_line, g_cl0, sizeof g_cl0); g_seenmode = 1; g_seenat = 0;
    const unsigned long long sb = g_seenbad; const u64 tab = g_ta_bad;
    run_case(1, c0, sq0, qa, qb, ta, seed, &b);
    int bad = 0;
    if (g_out && out_cmp(g_nj_out.tris + g_nj_out.cuts, g_outcase.on, g_outcase.odd)) bad |= 64;
    if (g_seenbad != sb) bad |= 1;
    if (a.n != b.n || a.end_pc != b.end_pc || memcmp(a.h, b.h, 4 * (a.n < 96 ? a.n : 96))) bad |= 2;
    if (memcmp(&cold, &g_cpu, sizeof cold)) bad |= 4;
    for (int i = 0; i < g_nrg; i++) if (memcmp(g_r + g_rg[i].o, g_ram_arr + g_rg[i].o, g_rg[i].n)) bad |= 8;
    if (memcmp(g_cl1, g_code_line, sizeof g_cl1)) bad |= 16;
    if (g_ta_bad != tab) bad |= 32;
    rg_restore();
    g_firstcost = fc;
    g_acmp++;
    if (bad) {
        if (g_abad++ < 12) {
            printf("MISMATCH %s %d kinds %X returns %u/%u pc %08X/%08X r14 %08X r15 %08X slice %d\n",
                   tag, v, bad, a.n, b.n, a.end_pc, b.end_pc, c0->r[14], c0->r[15], (int)c0->slice_left);
            for (int i = 0; i < 16; i++) if (cold.r[i] != g_cpu.r[i]) printf("  r%d %08X/%08X", i, cold.r[i], g_cpu.r[i]);
            for (int i = 0; i < 16; i++) if (cold.fr[i] != g_cpu.fr[i]) printf("  fr%d %08X/%08X", i, cold.fr[i], g_cpu.fr[i]);
            for (int i = 0; i < 8; i++) if (cold.r_bank[i] != g_cpu.r_bank[i]) printf("  b%d %08X/%08X", i, cold.r_bank[i], g_cpu.r_bank[i]);
            printf("\n");
        }
    }
    return bad;
}
/* depths: both sides, the edges of every test of nearclip.h, denormal, infinite, NaN of both kinds and signs */
static const u32 k_z[] = {0x00000000u, 0x80000000u, 0x00000001u, 0x80000001u, 0x007FFFFFu, 0x807FFFFFu, 0x00800000u, 0x00800001u, 0x80800000u,
    0x3F000000u, 0x3F7FFFFDu, 0x3F7FFFFEu, 0x3F7FFFFFu, 0x3F800000u, 0x3F800001u, 0x3F800002u, 0x40000000u, 0x7E800001u, 0x7F7FFFFFu, 0x7F800000u,
    0x7F800001u, 0x7FC00000u, 0x7FFFFFFFu, 0xFF800000u, 0xFF7FFFFFu, 0xFFC00000u, 0xBF800000u, 0xBF7FFFFFu, 0x3C23D70Au, 0xC2C80000u};
#define NZ (sizeof k_z / sizeof k_z[0])
static const u32 k_odd[] = {0, 0x80000000u, 1, 0x80000001u, 0x007FFFFFu, 0x00800000u, 0x7F7FFFFFu, 0xFF7FFFFFu, 0x7F800000u, 0xFF800000u, 0x7F800001u, 0x7FC00000u,
    0xFFFFFFFFu, 0x3F800000u, 0xBF800000u, 0x3B808083u, 0x44200000u, 0xC4200000u, 0x5F000000u, 0x1F000000u};
#define NODD (sizeof k_odd / sizeof k_odd[0])
static u32 odd(void) { return rn(3) ? k_odd[rn(NODD)] : rnd(); }

int main(int argc, char **argv) {
    const int ncase = argc > 1 ? atoi(argv[1]) : 2000;
    const u32 seed = argc > 2 ? (u32)strtoul(argv[2], 0, 0) : 20261117u;
    g_plant = argc > 3 ? atoi(argv[3]) : 0;
    g_dyn = argc > 4 ? atoi(argv[4]) : 0;
    g_clip = argc > 5 ? atoi(argv[5]) : 0;
    g_seed = seed;
    g_mode = argc > 6 && g_clip ? atoi(argv[6]) : 0;
    g_out = argc > 7 && g_clip ? atoi(argv[7]) : 0;
    g_ta_640 = !(g_out & 16);
    g_out &= 15;
    int shots = 0;          /* MODE: cases drawn and not used */
    g_t = malloc(RAM_SIZE); g_r = malloc(RAM_SIZE);
    if (!g_t || !g_r) { printf("njcw: FAIL out of memory\n"); return 1; }
    for (u32 i = 0; i < 65536; i++) g_ops[i] = op_stub;
    for (u32 i = 0; i < RAM_SIZE; i += 4) { u32 v = rnd(); memcpy(g_ram_arr + i, &v, 4); }
    memset(g_ram_arr + RAM_SIZE, RAM_PAD_FILL, RAM_PAD);
    u64 bad = 0, run_cases = 0, runs = 0, tris = 0, ended = 0, multi = 0, dtrace = 0, dram = 0, dcl = 0;
    u64 whole = 0, wholedecl = 0, each = 0, noroom = 0, cwrb[4] = {0}, tabad = 0;
    u64 kind_n[K_N] = {0}, kind_run[K_N] = {0};
    int ran = 0;
    for (int k = 0; k < ncase && !(g_plant && bad); k++) {   /* (a planted fault: found once is found) */
        ran = k + 1;
        int kinds[K_N] = {0};
        Sh4 c0;
        memset(&c0, 0, sizeof c0);
        /* the arena: meshset, lists, colour table, stack; the vertex buffer in an area of its own */
        u32 A = 0x100000u + (rn(0x600) << 12), B = 0x800000u + (rn(0x600) << 12);
        if (rn(2)) { const u32 t = A; A = B; B = t; }
        if (g_clip && rn(8)) { A = 0x940000u + (rn(0x600) << 12); B = 0x100000u + (rn(0x640) << 12); }   /* the places apart, as in the game */
        for (u32 i = 0; i < 0x20000u; i += 4) w32(A + i, rnd());
        const u32 mir[4] = {0x8C000000u, 0x0C000000u, 0xAC000000u, 0x8D000000u};
        const u32 M0 = mir[rn(8) < 6 ? 0 : rn(4)];
        const u32 V = 8 + rn(56);
        const u32 vb = B + 0x400u + 16 * rn(64);
        const u32 pout = (u32[]){0, 0, 20, 100, 400, 1000}[rn(6)];
        g_clean = g_clip && rn(4);
        if (pout == 0) kinds[K_OUT0] = 1;
        if (pout >= 400) kinds[K_OUTMANY] = 1;
        for (s32 i = -8; i < (s32)V + 8; i++) {
            const u32 e = vb + 16 * (u32)i;
            w32(e, rnd()); w32(e + 4, rnd()); w32(e + 8, zval(pout)); w32(e + 12, rnd());
            if (g_clip && (g_out || rn(100))) { w32(e, f2b((f32)(s32)rn(400000) / 100.0f - 2000.0f)); w32(e + 4, f2b((f32)(s32)rn(400000) / 100.0f - 2000.0f)); }
        }
        if (g_clip && rn(2)) {   /* CLIP: runs of vertices on the wrong side, for strips dropped in part or whole */
            s32 i = 0;
            while (i < (s32)V) { i += rn(8); for (u32 k = 2 + rn(12); k && i < (s32)V; k--, i++) w32(vb + 16 * (u32)i + 8, zval(1000)); }
        }
        const u32 il = A + 0x1000u + 2 * rn(64), ul = A + 0x8000u + 4 * rn(64), ct = A + 0x5000u + 4 * rn(64),
                  ms = A + 0x100u + 4 * rn(16);
        u32 stk = A + 0x800u + 4 * rn(16);
        if (g_clip && rn(10)) stk = 0xE000u + 4 * rn(0x400);   /* CLIP: the game's place, away from the colour table's window */
        if (g_clip && rn(25) == 0) stk = rn(2) ? A + 0x1000u + 4 * rn(128) : A + 0x8000u + 4 * rn(128);   /* the stack over a list */
        u32 gbr = 0x8C8FFE00u;
        const u32 pg = rn(100);
        if (pg < 15) { gbr = M0 | (A + 0x3000u + 4 * rn(128)); kinds[K_GBR_ARENA] = 1; }
        else if (pg < 20) {   /* gbr+80 on a vertex entry's 1/z word: inside the vertex window */
            gbr = M0 | ((vb + 16 * rn(V) + 8 - 80) & (RAM_SIZE - 1));
            kinds[K_GBR_VWIN] = 1;
        }
        const u32 nb = 1 + rn(g_clip ? 24 : 6);
        u32 fixed = 0;
        const u32 pf = rn(100);
        if (pf < 10) fixed = 3; else if (pf < 18) fixed = 4; else if (pf < 20) fixed = 2 + rn(6);
        w16(ms + 2, (u16)nb); w32(ms + 4, M0 | il); w32(ms + 20, M0 | ul);
        w32(gbr + 56, M0 | ct); w32(gbr + 60, M0 | vb); w32(gbr + 84, fixed);
        w32(0x038F10u, 0x3B808083u);
        if (g_clip) w32(0x038F20u, rn(30) ? 0x47800000u : rn(2) ? 0x48000000u : rnd());   /* 65536 */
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
                s32 at = (s32)rn(V);
                const u32 seq = g_clip && rn(3);   /* CLIP: neighbours, as a mesh has them */
                for (u32 i = 0; i < cnt && p < A + 0x4F00u; i++) {
                    if (seq) at = rn(12) ? (at + 1) % (s32)V : (s32)rn(V);
                    w16(p, (u16)(s16)(seq ? at : (s32)rn(V + 8) - 4)); p += 2;
                }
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
        if (g_clip && rn(25) == 0) g_cl0[(0x8FFEC0u + rn(280)) >> 5] = 1u << rn(8);               /* at the records */
        if (g_clip && rn(25) == 0) g_cl0[((stk + 0x40u - 4 * rn(12)) & (RAM_SIZE - 1)) >> 5] = 1u << rn(8);   /* at the stack */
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
        if (g_clip) {
            c0.sr = 0x60000000u | (rnd() & 0x3F3u);
            if (rn(20) == 0) c0.sr = rnd();
            c0.r[7] = rnd(); c0.r[13] = rnd(); c0.mach = rnd(); c0.macl = rnd();
            fesetround(rn(4) ? FE_TOWARDZERO : FE_TONEAREST);
        }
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
            if (g_clip && rn(4)) {   /* CLIP: the window words the strip head stored, and the out codes of v0 and v1 */
                const u32 x8 = (c0.r[8] - (M0 | vb)) >> 2, x9 = (c0.r[9] - (M0 | vb)) >> 2;
                u32 v, z0, z1;
                memcpy(&v, g_ram_arr + ((ct + x8) & (RAM_SIZE - 1)), 4); w32(gbr + 72, v);
                memcpy(&v, g_ram_arr + ((ct + x9) & (RAM_SIZE - 1)), 4); w32(gbr + 76, v);
                memcpy(&z0, g_ram_arr + ((c0.r[8] + 8) & (RAM_SIZE - 1)), 4);
                memcpy(&z1, g_ram_arr + ((c0.r[9] + 8) & (RAM_SIZE - 1)), 4);
                const f32 f0 = u2f(z0), f1 = u2f(z1);
                c0.r[7] = (!(f0 > 0.0f) ? 1u : 0u) | (f0 > 1.0f ? 16u : 0u) | (!(f1 > 0.0f) ? 2u : 0u) | (f1 > 1.0f ? 32u : 0u);
                if (c0.r[7]) c0.r[6] = 0;
            }
        }
        if (c0.r[6] & 0x00400000u && c0.pc == CW_ENTRY) kinds[K_ENV] = 1;
        if (!kinds[K_TRI_ENTRY] && !kinds[K_ENV]) kinds[K_PLAIN] = 1;
        c0.slice_left = rn(10) < 3 ? 1 << 16 : 10 + (s32)rn(900);
        if (g_clip && rn(4)) c0.slice_left = rn(3) ? 1 << 24 : 10 + (s32)rn(40000);
        g_hand = (u32[]){0, 0, 3, 10, 50}[rn(5)];
        if (c0.pc == CW_TRI && rn(8) == 0) {
            const int d = (int)rn(3);
            c0.slice_left = 91 + d;
            kinds[d == 0 ? K_SL91 : d == 1 ? K_SL92 : K_SL93] = 1;
        }
        c0.irq_dirty = rn(60) == 0;
        if (c0.irq_dirty) kinds[K_IRQ] = 1;
        c0.mem_stores = rnd(); c0.code_gen = rnd();
        if (g_clip) flush_zero(rn(2));
        u32 sq0[16];
        for (int i = 0; i < 16; i++) sq0[i] = rnd();
        const u32 slice_seed = rnd();
        (void)ipend;
        if (g_out) {    /* the model's points beyond one edge in most cases; the range so far: none, some, any */
            const u32 z = rn(3);
            g_outcase.z[0] = z == 0 ? 0xFFFFFFFFu : z == 1 ? 0x00800000u : f2b(0.002f + (f32)rn(900) / 1000.0f);
            g_outcase.z[1] = z == 0 ? 0 : z == 1 ? 0x7149F2CAu : g_outcase.z[0] + rn(0x01000000u);
            const u32 edge = rn(4), a0 = (vb - 128) & (RAM_SIZE - 1), npt = ((g_out & NJO_NEAR) && rn(5)) || ((g_out & 8) && rn(2)) ? V + 16 : 0,
                      reach = (g_out & 8) && rn(2) ? 3000 : 300000; /* the wide sides: half the models close to them */
            for (u32 i = 0; i < npt; i++) {
                f32 w;
                memcpy(&w, g_ram_arr + a0 + 16 * i + 8, 4);
                w32(a0 + 16 * i + (edge & 2 ? 4 : 0), f2b(beyond(edge, w < 0, reach)));
            }
            ta.open = 0;    /* the polygon's header, sent right before, has closed the strip */
        }

        if (g_mode) {
            /* the aimed cases: the game's places, unless the mode is about the places */
            const int m = g_mode;
            if (gbr != 0x8C8FFE00u || kinds[K_LISTS_WIN] || kinds[K_ENV]) { k--; if (++shots > 100 * ncase) return 1; continue; }
            qa = qb = 0x10; g_ta_direct = 1; c0.irq_dirty = 0; memset(g_cl0, 0, sizeof g_cl0); g_hand = 0;
            if (c0.pc == CW_ENTRY) c0.sr = 0x60000000u | (c0.sr & 0x3F3u);
            w32(0x038F20u, 0x47800000u); w32(0x038F10u, 0x3B808083u);
            r14 = 0xE0000000u | (32 * rn(0x30000)); c0.r[14] = r14;
            if (m != 5) { ta.vf = 1; ta.v2 = 0; ta.open = 0; ta.half = 0; ta.allow = 1; ta.cap = 1u << 20; }
            g_irqcalls = 0;
            for (u32 i = 0; i < 0x1Cu; i += 4) w32(0x8FFE00u + i, f2b(1.0f + (float)rn(600)));
            if (m == 2) {   /* every triple of the edge depths: strips of 3, and of 5 behind two plain vertices */
                static u32 id; u32 p = il;
                for (u32 i = 0; i < NZ; i++) w32(vb + 16 * i + 8, k_z[i]);
                w32(gbr + 84, 0); w16(ms + 2, 24);
                for (u32 s = 0; s < 24; s++, id++) {
                    const u32 t[3] = {id % NZ, id / NZ % NZ, id / NZ / NZ % NZ};
                    const u32 lead = id / (NZ * NZ * NZ) % 3;      /* 0: alone, 1: behind two in, 2: two in after */
                    w16(p, (u16)(lead ? 5 : 3)); p += 2;
                    if (lead == 1) { w16(p, 9); w16(p + 2, 28); p += 4; }
                    for (u32 i = 0; i < 3; i++) { w16(p, (u16)t[i]); p += 2; }
                    if (lead == 2) { w16(p, 9); w16(p + 2, 28); p += 4; }
                }
                c0.pc = CW_ENTRY; c0.r[2] = M0 | ms; c0.r[6] = 0;
                fesetround(k & 1 ? FE_TOWARDZERO : FE_TONEAREST);
                c0.slice_left = 1 << 24;
            }
            if (m == 6) {   /* odd screen parameters, screen places, UV scale */
                for (u32 i = 0; i < 0x1Cu; i += 4) if (rn(3) == 0) w32(0x8FFE00u + i, odd());
                for (u32 i = 0; i < V; i++) for (u32 j = 0; j < 2; j++) if (rn(4) == 0) w32(vb + 16 * i + 4 * j, odd());
                if (rn(2)) w32(0x038F10u, odd());
                if (c0.pc == CW_TRI && rn(2)) c0.fr[11] = odd();
                c0.slice_left = 1 << 24;
            }
            u32 mil = il, mul = ul;
            g_nrg = 0;
            if (m == 11) {   /* strips whose vertices together end just before, at and past the batch's 256 */
                u32 p = il, at = 0; w32(gbr + 84, 0); w16(ms + 2, 3);
                const u32 n1 = 3 + rn(248), t2 = 252 + rn(10), n2 = t2 > n1 + 3 && t2 - n1 <= 250 ? t2 - n1 : 3 + rn(248), n3 = 3 + rn(50);
                for (u32 s = 0; s < 3; s++) { const u32 n = (u32[]){n1, n2, n3}[s]; w16(p, (u16)n); p += 2; for (u32 i = 0; i < n; i++, p += 2) w16(p, (u16)(at++ % V)); }
                for (u32 i = 0; i < V; i++) w32(vb + 16 * i + 8, f2b(0.01f + (f32)rn(900) / 1000.0f));
                if (rn(3) == 0) w32(vb + 16 * rn(V) + 8, f2b(-2.0f));
                c0.r[15] = M0 | (stk + 0x40u); c0.pc = CW_ENTRY; c0.r[2] = M0 | ms; c0.r[6] = 0; c0.slice_left = 1 << 24;
            }
            if (m == 12) {   /* the last cut is left out at place n1 of a batch, and the next one ends at its place n1 (or beside it) */
                const u32 n1 = 129 + rn(112), n2 = 3 + rn(3), n3 = n1 + (rn(4) ? 0 : 2 * rn(2) - 1), edge = rn(4), at = rn(3), two = rn(2);
                u32 p = il; w32(gbr + 84, 0); w16(ms + 2, 3);
                for (u32 s = 0; s < 3; s++) { const u32 n = (u32[]){n1, n2, n3}[s]; w16(p, (u16)n); p += 2; for (u32 i = 0; i < n; i++, p += 2) w16(p, (u16)(s == 1 ? V + i : i % V)); }
                for (u32 i = 0; i < V + n2; i++) {
                    f32 w = 0.01f + (f32)rn(900) / 1000.0f;
                    if (i >= V) {       /* a cut in every triangle: one of three corners in front of the near plane, or two */
                        if (((i - V) % 3 == at) == two) w = rn(2) ? 1.0f / w : -w * (f32)(1 + rn(40));
                        w32(vb + 16 * i + (edge & 2 ? 4 : 0), f2b(beyond(edge, w < 0, 300000)));
                    }
                    w32(vb + 16 * i + 8, f2b(w));
                }
                c0.r[15] = M0 | (stk + 0x40u); c0.pc = CW_ENTRY; c0.r[2] = M0 | ms; c0.r[6] = 0; c0.slice_left = 1 << 24;
            }
            if (m == 10) {   /* a colour or a vertex entry that is one of the clipper's stack words */
                stk = A + 0x18000u + 4 * rn(64); c0.r[15] = M0 | (stk + 0x40u); c0.pc = CW_ENTRY; c0.r[2] = M0 | ms; c0.r[6] = 0; c0.slice_left = 1 << 24;
                const u32 at = stk + 0x40u - 20u - 4 - 4 * rn(4);
                if (rn(2)) w32(gbr + 56, M0 | (at - 4 * rn(V)));
                else { const u32 nv = ((at & ~15u) - 16 * (1 + rn(V - 1))); memmove(g_ram_arr + nv, g_ram_arr + vb, 16 * V); w32(gbr + 60, M0 | nv); }
            }
            if (m == 9) {   /* any bank and mode */
                c0.sr = rnd() & SR_MASK;
                c0.slice_left = 1 << 18;
                if (rn(2)) {    /* after the clipper the walk goes on with these: lists it can read, tables it cannot take at once */
                    c0.sr &= ~(rn(2) ? SR_RB : SR_MD);
                    c0.r_bank[1] = M0 | (ul + 4 * rn(40)); c0.r_bank[4] = M0 | (il + 2 * rn(40));
                    c0.r_bank[3] = rn(3) ? rnd() & ~3u : M0 | ct; c0.r_bank[5] = rn(3) ? rnd() & ~15u : M0 | vb;
                    c0.r_bank[6] = 0; c0.r_bank[7] = (u32[]){17, 34, 51, 0}[rn(4)] << rn(2);
                    w32(gbr + 84, 0); w16(il, (u16)(8 + rn(12)));       /* a first strip long enough to go on in */
                    for (u32 i = 0; i < V; i++) w32(vb + 16 * i + 8, zval(rn(2) ? 500 : 900));
                    c0.pc = CW_ENTRY; c0.r[2] = M0 | ms; c0.r[6] = 0; c0.r[15] = M0 | (stk + 0x40u);
                }
            }
            if (m == 8) {   /* the index or UV list over the window words, the records or the stack */
                const u32 to = (u32[]){0x8FFE44u, 0x8FFEC0u, (stk + 0x30u), RAM_SIZE}[rn(4)];
                if (rn(3)) { mil = to - 2 * rn(60); memmove(g_ram_arr + mil, g_ram_arr + il, ipend - il < RAM_SIZE - mil ? ipend - il : RAM_SIZE - mil); w32(ms + 4, M0 | mil); w32(gbr + 84, rn(3) ? 0 : 3 + rn(30)); rg_add(mil & ~63u, 0x2000); }
                else { mul = to - 4 * rn(60); w32(ms + 20, M0 | mul); rg_add(mul & ~63u, 0x2000); }
                if (rn(2)) for (u32 i = 0; i < V; i++) if (rn(5)) w32(vb + 16 * i + 8, zval(1000));
                c0.r[15] = M0 | (stk + 0x40u); c0.pc = CW_ENTRY; c0.r[2] = M0 | ms; c0.r[6] = 0; c0.slice_left = 1 << 24;
            }
            if (m == 7) {   /* the places against each other and against the ends of RAM */
                const u32 w = rn(9);
                if (w == 0) stk = 0x8FFE00u - 0x40u - 40u + 4 * rn(20);          /* the stack up to the parameters */
                else if (w == 1) stk = 0x8FFFC0u - 0x40u + 4 * rn(40);          /* the stack past the records */
                else if (w == 2) { mil = 0x8FFE00u - (ipend - il) - 8 + 2 * rn(12); }   /* the index list's end */
                else if (w == 3) { mil = 0x8FFFF0u + 2 * rn(16); }
                else if (w == 4) { mul = 0x8FFE00u - 4 * rn(600); }
                else if (w == 5) { mul = 0x8FFFF0u + 4 * rn(8); }
                else if (w == 6) { mil = RAM_SIZE - (ipend - il) - 6 + 2 * rn(8); }
                else if (w == 7) { mul = RAM_SIZE - 4 * rn(600); }
                else { stk = rn(2) ? (mil - 0x40u - 24 + 4 * rn(8)) : (ipend - 0x40u - 8 + 4 * rn(12)); }
                if (mil != il) { mil &= RAM_SIZE - 2; memmove(g_ram_arr + mil, g_ram_arr + il, ipend - il < RAM_SIZE - mil ? ipend - il : RAM_SIZE - mil); w32(ms + 4, M0 | mil); rg_add(mil & ~63u, 0x2000); }
                if (mul != ul) { mul &= RAM_SIZE - 4; for (u32 i = 0; i < 0x1000 && mul + i < RAM_SIZE; i += 2) if (mul + i < 0x8FFE00u || mul + i >= 0x900000u) w16(mul + i, (u16)rnd()); w32(ms + 20, M0 | mul); rg_add(mul & ~63u, 0x2000); }
                stk &= RAM_SIZE - 4;
                c0.r[15] = M0 | (stk + 0x40u); c0.pc = CW_ENTRY; c0.r[2] = M0 | ms; c0.r[6] = 0;
                if (rn(12) == 0) c0.r[15] += 1 + rn(3);
                if (rn(12) == 0) w32(gbr + 60, (M0 | vb) + 1 + rn(3));
                if (rn(12) == 0) w32(gbr + 56, (M0 | ct) + 1 + rn(3));
                if (rn(12) == 0) w32(ms + 4, (M0 | mil) + 1);
                if (rn(12) == 0) w32(gbr + 56, M0 | (rn(2) ? 0x8FFE00u - 4 * rn(0x40) : 0x8FFFF0u + 4 * rn(8)) - 128);
                if (rn(12) == 0) c0.gbr ^= 0x20000000u;
                c0.slice_left = 1 << 24;
                rg_add((stk - 64) & ~63u, 0x200);
            }
            out_case(&c0, vb, V);
            rg_add(A, 0x20000); rg_add(B, 0x4000); rg_add(0x8F8000u, 0x10000); rg_add(0xE000u, 0x2000); rg_add(0x38000u, 0x2000);
            memcpy(g_t, g_ram_arr, RAM_SIZE);
            if (m == 1) {           /* the slice ends at every instruction */
                c0.slice_left = 1 << 24; cmp2(&c0, sq0, qa, qb, &ta, slice_seed, "slice", -1);
                const int tot = g_firstcost;
                for (int s = 1; s <= tot + 60; s += tot > 6000 && s > 3000 ? 1 + (int)rn(2 * (u32)(tot - 3000) / 3000 + 1) : 1) {
                    c0.slice_left = s; cmp2(&c0, sq0, qa, qb, &ta, slice_seed + (u32)s, "slice", s);
                }
            } else if (m == 3) {    /* one watched word, everywhere it can matter */
                c0.slice_left = 1 << 24;
                const u32 sp = c0.r[15] & (RAM_SIZE - 1);
                static const struct { u32 o, n; } k_w[] = {{0x8FFE00u, 0x200u}};
                for (u32 o = k_w[0].o; o < k_w[0].o + k_w[0].n; o += 4) { g_cl0[o >> 5] = 1u << ((o >> 2) & 7); cmp2(&c0, sq0, qa, qb, &ta, slice_seed, "watch", (int)o); g_cl0[o >> 5] = 0; }
                for (u32 o = sp - 64; o < sp + 48; o += 4) { g_cl0[o >> 5] = 1u << ((o >> 2) & 7); cmp2(&c0, sq0, qa, qb, &ta, slice_seed, "watch stack", (int)o); g_cl0[o >> 5] = 0; }
                for (int i = 0; i < 24; i++) { const u32 o = (u32[]){il, ul, ct, vb}[i & 3] + 4 * rn(200); g_cl0[o >> 5] = 0xFF; cmp2(&c0, sq0, qa, qb, &ta, slice_seed, "watch lists", (int)o); g_cl0[o >> 5] = 0; }
            } else if (m == 4) {    /* the ends of the vertex budgets: the FIFO's end, the capture's room, long strips */
                if (rn(2)) {
                    u32 p = il; w32(gbr + 84, 0); w16(ms + 2, 8);
                    for (u32 s = 0; s < 8; s++) { const u32 n = rn(3) ? 244 + rn(14) : 45 + rn(12); w16(p, (u16)n); p += 2; for (u32 i = 0; i < n; i++, p += 2) w16(p, (u16)((s * 7 + i) % V)); }
                    if (rn(2)) for (u32 i = 0; i < V; i++) w32(vb + 16 * i + 8, f2b(0.01f + (f32)rn(900) / 1000.0f));
                    if (rn(2)) w32(vb + 16 * rn(V) + 8, zval(1000));
                    c0.pc = CW_ENTRY; c0.r[2] = M0 | ms; c0.r[6] = 0; out_case(&c0, vb, V); memcpy(g_t, g_ram_arr, RAM_SIZE);
                }
                c0.slice_left = 1 << 24;
                for (u32 i = 0; i < 90; i++) { c0.r[14] = 0xE0800000u - 32 * i; cmp2(&c0, sq0, qa, qb, &ta, slice_seed, "fifo end", (int)i); }
                for (u32 i = 0; i < 40; i++) { c0.r[14] = 0xE0800000u - 32 * (90 + rn(700)); cmp2(&c0, sq0, qa, qb, &ta, slice_seed, "fifo end", (int)i); }
                c0.r[14] = r14;
                for (u32 i = 0; i < 60; i++) { ta.cap = i < 30 ? i : rn(900); cmp2(&c0, sq0, qa, qb, &ta, slice_seed, "room", (int)ta.cap); }
                ta.cap = 1u << 20;
            } else if (m == 5) {    /* interrupts between the returns, short slices, the parser's states, r11 of every kind */
                g_irqcalls = 1;
                for (int i = 0; i < 60; i++) {
                    c0.slice_left = rn(3) ? 90 + (s32)rn(5000) : 1 << 24; c0.irq_dirty = rn(6) == 0;
                    if (c0.pc == CW_TRI) c0.r[11] = (u32[]){0xE0000000u, 0xF0000000u, 0xE0000001u, 0x80000000u, 0, 0xA0000000u, 0xC0000000u, 0xFFFFFFFFu, 0x20000000u}[rn(9)];
                    cmp2(&c0, sq0, qa, qb, &ta, rnd(), "irq", i);
                }
                g_irqcalls = 0;
            } else cmp2(&c0, sq0, qa, qb, &ta, slice_seed, m == 2 ? "depth" : m == 6 ? "odd" : "places", k);
            if (memcmp(g_t, g_ram_arr, RAM_SIZE)) { g_aout++; memcpy(g_ram_arr, g_t, RAM_SIZE); }
            continue;
        }

        out_case(&c0, vb, V);
        memcpy(g_t, g_ram_arr, RAM_SIZE);
        Trace told, tnew;
        memcpy(g_code_line, g_cl0, sizeof g_cl0);
        g_seenmode = 0; g_seenn = 0;
        run_case(0, &c0, sq0, qa, qb, &ta, slice_seed, &told);
        const Sh4 cold = g_cpu;
        const u32 open_old = g_open, cap_old = g_cap;
        if (g_runs && !g_clip) { printf("njcw: FAIL a run ran with g_nj_draw = 0\n"); return 1; }
        memcpy(g_r, g_ram_arr, RAM_SIZE);
        memcpy(g_cl1, g_code_line, sizeof g_cl1);
        memcpy(g_ram_arr, g_t, RAM_SIZE);
        memcpy(g_code_line, g_cl0, sizeof g_cl0);
        const u64 tab0 = g_ta_bad;
        g_seenmode = 1; g_seenat = 0;
        const unsigned long long seen0 = g_seenbad;
        run_case(1, &c0, sq0, qa, qb, &ta, slice_seed, &tnew);
        int b = g_seenbad != seen0;
        if (g_out && out_cmp(g_nj_out.tris + g_nj_out.cuts, g_outcase.on, g_outcase.odd)) b = 1;
        if (told.n != tnew.n || told.end_pc != tnew.end_pc || memcmp(told.h, tnew.h, sizeof(u32) * (told.n < 96 ? told.n : 96))) { b = 1; dtrace++; }
        if (g_clip && memcmp(&cold, &g_cpu, sizeof cold)) b = 1;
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
                for (int i = 0; i < 8; i++) if (cold.r_bank[i] != g_cpu.r_bank[i]) printf("   bank r%d %08X / %08X\n", i, cold.r_bank[i], g_cpu.r_bank[i]);
                if (cold.macl != g_cpu.macl || cold.mach != g_cpu.mach) printf("   mac %08X %08X / %08X %08X\n", cold.mach, cold.macl, g_cpu.mach, g_cpu.macl);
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
    if (g_mode) {
        printf("  the plain form %d, mode %d, %llu comparisons:", g_clip, g_mode, g_acmp);
        for (int i = 0; i < NC_N; i++) printf(" %s %llu", k_ncname[i], g_nc[i]);
        printf("; heads compared %llu, different %llu\n", g_seencmp, g_seenbad);
        const int ok = g_plant ? g_abad > 0 : g_abad == 0 && g_aout == 0 && g_acmp > 0;
        printf("njcw: %s near clip %d mode %d (seed %u)%s: %llu mismatches in %llu comparisons, %llu cases with a store elsewhere\n",
               ok ? "OK" : "FAIL", g_clip, g_mode, seed, g_plant ? ", a planted fault" : "", g_abad, g_acmp, g_aout);
        return !ok;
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
    if (g_clip) {
        printf("  the plain form %d:", g_clip);
        int all = 1;
        for (int i = 0; i < NC_N; i++) {
            printf(" %s %llu", k_ncname[i], g_nc[i]);
            const int part = i == NC_DROPPED ? 1 : i <= NC_CUT_DECL ? 2 : i < NC_LEFT ? 4 : 0;
            if (part ? (g_clip & part) && !g_nc[i] : (g_nc[i] != 0) != (g_out && g_ta_640)) { all = 0; printf(" (!)"); }
        }
        if (g_out) printf("; outside: %llu cases with the whole model, %llu triangles left out, %llu cases too long",
                           (unsigned long long)g_outwhole, (unsigned long long)g_outtris, (unsigned long long)g_outlong);
        printf("; heads compared %llu, different %llu, only in one %llu\n", g_seencmp, g_seenbad, g_seennew);
        const int ok = g_plant ? bad > 0 : bad == 0 && all;
        printf("njcw: %s near clip %d%s: %llu mismatches in %d cases\n", ok ? "OK" : "FAIL", g_clip,
               g_plant ? ", a planted fault" : "", (unsigned long long)bad, ncase);
        return !ok;
    }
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
        printf("njcw: %s planted fault %d: %llu mismatches in %d cases\n", ok ? "OK" : "FAIL", g_plant, (unsigned long long)bad, ran);
        return !ok;
    }
    const int ok = bad == 0 && cells_ok;
    printf("njcw: %s %d cases, 0 = %llu mismatches, runs batched %llu triangles in %llu cases, every cell %s\n",
           ok ? "OK" : "FAIL", ncase, (unsigned long long)bad, (unsigned long long)tris, (unsigned long long)run_cases,
           cells_ok ? "reached" : "NOT reached (or a run in a case where it must not start)");
    return !ok;
}

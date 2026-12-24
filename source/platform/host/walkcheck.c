/* Host only: the proof instruments and counters of the searches in closed form (walkcheck.h; core natives/walkcf.h;
 * docs/design/natives.md, "The searches in closed form").
 *
 * The oracle (SA_WALK_ORACLE=1). The reference is the project's interpreter, which shares no line with the closed
 * form: before an answer is written, the whole CPU is copied and the interpreter runs on the copy for as many
 * instructions as the answer charges, bounded as sh4_run bounds a slice (no step at slice_left 0 or after a stop);
 * an answer that charges more than the entry's slice is a mismatch of its own. After the answer the answer's PC and
 * slice left must equal the copy's; then the copy's pc, cur_pc and slice_left are set to the CPU's (the native
 * publishes them only at its exit) and the two structs are compared byte for byte: every register and bank, the
 * idle detector with all 22 snapshot words valid or not, stop, irq_dirty, the store count, code_gen, idle_exits,
 * cycles, native_insns, the return links. A declined attempt is compared with the copy taken at the attempt.
 *
 * The forged test (SA_WALK_FUZZ=n). Real runs do not reach every ending, so this drives the natives themselves (the fit
 * test, the charge and the instructions after the loop are outside any helper) on forged data in a RAM area whose bytes are
 * saved first and put back, against the interpreter from the same state for as many instructions as the native charged
 * (slice-bounded as above), with the whole struct compared. A native is called as a C function on a local CPU with
 * irq_dirty = 1: every exit then returns after the run (RECOMP_RET's return-link pop and RECOMP_NEXT both test the flag;
 * the searches never read it). Each case runs in one host rounding mode, alternating, since outside sh4_run the host's mode
 * does not follow FPSCR. Cells: the oracle's (search, entry, ending, m class); declines and the runs with the switch off
 * are counted beside them. A decline that no condition of the closed form asks for is a mismatch too. Before a search's cases
 * its guard is tried: with any one instruction of its code changed there must be no native at any of its entries. */
#include "platform/host/walkcheck.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/hw/mem.h"
#include "core/natives/game_native.h"
#include "core/natives/game_native2.h"
#include "core/natives/native_common.h" /* sh4_step1_body */

int g_wcf_oracle, g_wcf_plant;
WcfCount g_wcf_n[WCF_NW][2];
u64 g_wcf_cells[WCF_NCELL];
u64 g_wcf_fam[WCF_NW];

static u64 g_wcfo_n[WCF_NW], g_wcfo_bad[WCF_NW], g_wcfo_decl[WCF_NW], g_wcfo_printed;

static const char *const k_wname[WCF_NW] = {"gn_listc", "gn_liste", "gn_listd", "g2_walk",
                                               "gn_keys", "gn_bsearch"};
static const int k_wbit[WCF_NW] = {WCF_LISTC, WCF_LISTE, WCF_LISTD, WCF_WALK, WCF_KEYS, WCF_BSEARCH};
static const char *const k_dname[WCF_ND] = {"switch", "memory", "cap", "slice", "detector"};

static const char *ent_name(int w, int e) {
    if (w == WCF_W_WALK) return e ? "loop B" : "loop A";
    if (w == WCF_W_BSEARCH) return e ? "inside a pass" : "head";
    return e ? "continue" : "head";
}
static const char *end_name(int w, int x) {
    if (w == WCF_W_WALK) return x == 0 ? "list end" : x == 1 ? "bound" : "exact test";
    if (w == WCF_W_KEYS) return x == 0 ? "first stream" : "second stream";
    if (w == WCF_W_BSEARCH) return "neighbours";
    return x == 0 ? "found" : x == 1 ? "list end" : "-";
}
static int ends_of(int w) { return w == WCF_W_WALK ? 3 : w == WCF_W_BSEARCH ? 1 : 2; }
static const char *const k_mname[3] = {"m0", "m1-4", "m5+"};

/* ---- field names for the mismatch lines ---- */
typedef struct WcfFld { const char *name; size_t off, size, elem; } WcfFld;
#define FLD(n) {#n, offsetof(Sh4, n), sizeof(((Sh4 *)0)->n), sizeof(((Sh4 *)0)->n)}
#define ARR(n) {#n, offsetof(Sh4, n), sizeof(((Sh4 *)0)->n), sizeof(((Sh4 *)0)->n[0])}
static const WcfFld k_fld[] = {
    ARR(r), ARR(r_bank), FLD(gbr), FLD(vbr), FLD(ssr), FLD(spc), FLD(sgr), FLD(dbr), FLD(mach), FLD(macl), FLD(sr),
    FLD(pr), FLD(pc), FLD(cur_pc), FLD(fpscr), FLD(fpul), ARR(fr), ARR(xf), FLD(expevt), FLD(intevt), FLD(tra),
    FLD(in_delay_slot), FLD(sleeping), FLD(cycles), FLD(slice_left), FLD(stop), FLD(irq_dirty), FLD(mem_stores),
    FLD(code_gen), FLD(idle_target), FLD(idle_stores),
#ifdef SA_FAST_LINKS
    FLD(rl_need), ARR(rl),
#endif
    FLD(native_insns), FLD(idle_valid), FLD(idle_passes), ARR(idle_snap), FLD(idle_exits),
};

static void fld_name(size_t off, char *buf, size_t n) {
    for (size_t i = 0; i < sizeof k_fld / sizeof k_fld[0]; i++) {
        const WcfFld *f = &k_fld[i];
        if (off < f->off || off >= f->off + f->size) continue;
        if (f->elem != f->size) snprintf(buf, n, "%s[%u]", f->name, (unsigned)((off - f->off) / f->elem));
        else snprintf(buf, n, "%s%s", f->name, f->size > 4 ? ((off - f->off) ? ".hi" : ".lo") : "");
        return;
    }
    snprintf(buf, n, "pad+%u", (unsigned)off);
}

/* The differing 32-bit words of two CPU structs, as "name a/b" (a: the native or the CPU, b: the reference). */
static void diff_line(const Sh4 *a, const Sh4 *b) {
    const u8 *pa = (const u8 *)a, *pb = (const u8 *)b;
    int k = 0;
    for (size_t o = 0; o + 4 <= sizeof(Sh4); o += 4) {
        u32 x, y;
        memcpy(&x, pa + o, 4);
        memcpy(&y, pb + o, 4);
        if (x == y) continue;
        if (++k > 14) { printf(" ..."); break; }
        char nm[40];
        fld_name(o, nm, sizeof nm);
        printf(" %s %08X/%08X", nm, (unsigned)x, (unsigned)y);
    }
    printf("\n");
}

/* ---- the switch and the counters ---- */
static void wcf_report(void);

void wcf_env(void) {
    static int done;
    if (done) return;
    done = 1;
    const char *m = getenv("SA_WALKCF");
    if (m) g_walkcf_on = (int)strtol(m, NULL, 0);
    const char *o = getenv("SA_WALK_ORACLE");
    g_wcf_oracle = o && strcmp(o, "0");
    const char *p = getenv("SA_WALK_PLANT");
    g_wcf_plant = p ? atoi(p) : 0;
    const char *v = getenv("SA_GAME_NATIVE_STATS"); /* on unless unset or "0" (host_env.h's rule) */
    if ((v && strcmp(v, "0")) || g_wcf_oracle) atexit(wcf_report);
    if (g_wcf_plant) printf("walkcf: PLANTED FAULT %d (SA_WALK_PLANT): a test of the instruments only\n", g_wcf_plant);
}

void wcf_decline(int w, int e, int why, const Sh4 *c, const Sh4 *entry) {
    g_wcf_n[w][e].decl[why]++;
    if (!entry) return;
    g_wcfo_decl[w]++;
    if (!memcmp(c, entry, sizeof *c)) return;
    g_wcfo_bad[w]++;
    if (++g_wcfo_printed > 20) return;
    printf("walk oracle MISMATCH %s %s: a declined attempt (%s) changed the CPU:", k_wname[w], ent_name(w, e),
           k_dname[why]);
    diff_line(c, entry);
}

void wcf_ref(Sh4 *ref, const Sh4 *c, s32 cost) {
    memcpy(ref, c, sizeof *ref);
    const s32 l0 = ref->slice_left;
    while (l0 - ref->slice_left < cost && ref->slice_left > 0 && !ref->stop) sh4_step1_body(ref);
}

void wcf_cmp(int w, int cell, const Sh4 *c, Sh4 *ref, s32 cost, u32 pc, s32 left) {
    g_wcfo_n[w]++;
    const s32 l0 = c->slice_left;
#ifdef SA_UNTIMED_NOSLICE
    const int past = 0;
#else
    const int past = cost > l0;
#endif
    const u32 rpc = ref->pc;
    const s32 rleft = ref->slice_left;
    const int pos = pc != rpc || left != rleft;
    ref->pc = c->pc;
    ref->cur_pc = c->cur_pc;
    ref->slice_left = c->slice_left;
    const int diff = memcmp(c, ref, sizeof *c) != 0;
    if (!past && !pos && !diff) return;
    g_wcfo_bad[w]++;
    if (++g_wcfo_printed > 20) return;
    const int e = (cell / 9) & 1, x = (cell / 3) % 3, mc = cell % 3;
    printf("walk oracle MISMATCH %s %s %s %s: cost %d, slice at entry %d%s; pc %08X/%08X, left %d/%d;", k_wname[w],
           ent_name(w, e), end_name(w, x), k_mname[mc], (int)cost, (int)l0, past ? " (ANSWERED PAST THE SLICE)" : "",
           (unsigned)pc, (unsigned)rpc, (int)left, (int)rleft);
    diff_line(c, ref);
}

static void wcf_report(void) {
    printf("walkcf: mask %d (built %d), oracle %d, plant %d\n", g_walkcf_on, WCF_BUILT, g_wcf_oracle, g_wcf_plant);
    for (int w = 0; w < WCF_NW; w++) {
        u64 runs = 0, ans = 0, ins = 0;
        for (int e = 0; e < 2; e++) {
            const WcfCount *n = &g_wcf_n[w][e];
            runs += n->runs;
            ans += n->answers;
            ins += n->insns;
            if (!n->runs && !(WCF_BUILT & k_wbit[w])) continue;
            printf("walkcf %s %s: runs %llu, answered %llu (%.2f%%), nodes %llu, insns %llu; declined", k_wname[w],
                   ent_name(w, e), (unsigned long long)n->runs, (unsigned long long)n->answers,
                   n->runs ? 100.0 * (double)n->answers / (double)n->runs : 0.0, (unsigned long long)n->nodes,
                   (unsigned long long)n->insns);
            for (int d = 0; d < WCF_ND; d++) printf(" %s %llu", k_dname[d], (unsigned long long)n->decl[d]);
            printf("; not attempted %llu\n", (unsigned long long)n->noatt);
        }
        if (!runs && !(WCF_BUILT & k_wbit[w])) continue;
        printf("walkcf %s: answered %llu of %llu runs (%.2f%%), insns %llu of the family's %llu (%.2f%%)\n", k_wname[w],
               (unsigned long long)ans, (unsigned long long)runs, runs ? 100.0 * (double)ans / (double)runs : 0.0,
               (unsigned long long)ins, (unsigned long long)g_wcf_fam[w],
               g_wcf_fam[w] ? 100.0 * (double)ins / (double)g_wcf_fam[w] : 0.0);
        if (g_wcf_oracle)
            printf("walk oracle: %s %llu compares, %llu mismatches, %llu declines checked\n", k_wname[w],
                   (unsigned long long)g_wcfo_n[w], (unsigned long long)g_wcfo_bad[w],
                   (unsigned long long)g_wcfo_decl[w]);
        for (int e = 0; e < 2; e++)
            for (int x = 0; x < ends_of(w); x++)
                for (int mc = 0; mc < 3; mc++)
                    printf("walk cell %s %s %s %s: %llu\n", k_wname[w], ent_name(w, e), end_name(w, x), k_mname[mc],
                           (unsigned long long)g_wcf_cells[((w * 2 + e) * 3 + x) * 3 + mc]);
    }
    fflush(stdout);
}

/* ---- the forged test --------------------------------------------------------------------------------------------- */

#define FZ_AREA 0x8CF00000u              /* main RAM used for the forged data (saved and put back) */
#define FZ_SIZE 0x20000u
#define FZ_SLOTS (FZ_SIZE / 12u)
#define FZ_VRAM_OFF 0x7F0000u            /* VRAM used for data outside main RAM (64-bit area: no mapping) */
#define FZ_VRAM_SIZE 0x10000u
#define FZ_VRAM_ADDR (0xA4000000u + FZ_VRAM_OFF)
#define FZ_TAIL 0x8CFFFE00u              /* the last 512 bytes of a mirror (saved and put back) */
#define FZ_TAIL_SIZE 0x200u
#define FZ_END 0x8CFFFFF8u               /* the last 8 bytes of a mirror */
#define FZ_ROM 0x80001000u               /* the boot ROM (absent: reads 0, no side effect) */
#define FZ_MAXL (WCF_MAX + 16u)

/* A search as the test sees it: its two entries, the backward branch and its target (the idle detector's), and its own code:
 * a run is over where the PC leaves that. pass: the instructions of its longest pass. */
typedef struct FzSearch {
    int w;
    u32 entry[2], br[2], head[2], code[2][2];
    s32 pass;
} FzSearch;
static const FzSearch k_fs[] = {
    {.w = WCF_W_LISTC, .entry = {0x8C02D2EEu, 0x8C02D2F4u}, .br = {0x8C02D2F8u, 0x8C02D2F8u}, .head = {0x8C02D2EEu, 0x8C02D2EEu},
     .code = {{0x8C02D2EEu, 0x8C02D2FEu}}, .pass = 6},
    {.w = WCF_W_LISTE, .entry = {0x8C029B58u, 0x8C029BA0u}, .br = {0x8C029BA4u, 0x8C029BA4u}, .head = {0x8C029B58u, 0x8C029B58u},
     .code = {{0x8C029B58u, 0x8C029B62u}, {0x8C029BA0u, 0x8C029BA6u}}, .pass = 6},
    {.w = WCF_W_LISTD, .entry = {0x8C028C5Eu, 0x8C028C6Au}, .br = {0x8C028C6Eu, 0x8C028C6Eu}, .head = {0x8C028C5Eu, 0x8C028C5Eu},
     .code = {{0x8C028C5Eu, 0x8C028C72u}}, .pass = 8},
    {.w = WCF_W_WALK, .entry = {0x8C02D398u, 0x8C02D3E6u}, .br = {0x8C02D39Eu, 0x8C02D3ECu}, .head = {0x8C02D368u, 0x8C02D3B6u},
     .code = {{0x8C02D368u, 0x8C02D406u}}, .pass = 26},
    {.w = WCF_W_KEYS, .entry = {0x8C057C1Cu, 0x8C057C26u}, .br = {0x8C057C2Au, 0x8C057C2Au}, .head = {0x8C057C1Cu, 0x8C057C1Cu},
     .code = {{0x8C057C1Cu, 0x8C057C2Cu}}, .pass = 8},
    {.w = WCF_W_BSEARCH, .entry = {0x8C03FEE0u, 0x8C03FEC6u}, .br = {0x8C03FEEAu, 0x8C03FEEAu}, .head = {0x8C03FEC6u, 0x8C03FEC6u},
     .code = {{0x8C03FEC6u, 0x8C03FEECu}}, .pass = 1},
};
#define FZ_NS (sizeof k_fs / sizeof k_fs[0])
#define FZ_WK_END 0x8C02D3EEu            /* g2_walk's epilogue, an entry of its own */
#define FZ_WK_R0 0x8C02D54Cu             /* the word the epilogue leaves in r0 */
#define FZ_WK_LIMIT (16 * (s32)WCF_MAX)  /* the longest walk answered, in instructions (game_native2.c WK_LIMIT), */
#define FZ_WK_PIECE 128u                 /* and the records of a piece of it (WK_PIECE) */

/* One forged case: what its builder says of it, for the driver (fz_go) and the mismatch lines. */
typedef struct FzCase {
    const FzSearch *s;
    RecompFn fn;
    int e;                   /* the entry (the counters' and cells' index) */
    int noatt;               /* entered where no attempt is made */
    int mode;                /* 1: the host rounds toward zero */
    int plain;               /* all a run can read lies where the plain loads reach: no decline for the memory's sake */
    u32 capm;                /* a cap decline is right from this many branches on, */
    s32 capn;                /* or above this many instructions */
    u32 nodes, nsize;        /* RAM the run must not change: g_fz_addr's nodes, */
    u32 lo, n;               /* and [lo, lo + n) */
    int detk, slk;
    s32 slice;
    char what[96];
} FzCase;

static u64 g_fz_rng = 0x9E3779B97F4A7C15ull;
static u32 rnd(void) {
    u64 x = g_fz_rng;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    g_fz_rng = x;
    return (u32)((x * 0x2545F4914F6CDD1Dull) >> 32);
}
static u32 rn(u32 n) { return rnd() % n; }          /* 0 .. n - 1 */
static int one_in(u32 n) { return rnd() % n == 0; }

/* A main RAM address in the mirror the areas below are named in; fz_mirror: the same byte through another mirror. */
static u32 fz_canon(u32 a) { return MEM_RAM(a) ? 0x8C000000u | (a & 0x00FFFFFFu) : a; }
static u32 fz_mirror_k(u32 a, u32 k) {
    switch (k) {
    case 0: return a ^ 0x80000000u;                 /* 0x0C.. */
    case 1: return a | 0x20000000u;                 /* 0xAC.. */
    case 2: return a + 0x01000000u;                 /* 0x8D.. */
    case 3: return (a & 0x1FFFFFFFu) | 0xC0000000u; /* 0xCC.. */
    default: return (a & 0x1CFFFFFFu) | 0x03000000u; /* 0x0F.. */
    }
}
static u32 fz_mirror(u32 a) { return fz_mirror_k(a, rn(5)); }
/* cases with unaligned data, with nodes in several mirrors, cycles closed through another mirror, back links, a data range that
 * reaches the end of main RAM */
static u64 g_fz_mir, g_fz_ua, g_fz_back, g_fz_cycmir, g_fz_rim;
static void fz_w32(u32 a, u32 v) {
    a = fz_canon(a);
    if (a >= FZ_AREA && a + 4u <= FZ_AREA + FZ_SIZE) { memcpy(MEM_RAM_PTR(a), &v, 4); return; }
    if (a >= FZ_TAIL && a + 4u <= FZ_TAIL + FZ_TAIL_SIZE) { memcpy(MEM_RAM_PTR(a), &v, 4); return; }
    if (a >= FZ_VRAM_ADDR && a + 4u <= FZ_VRAM_ADDR + FZ_VRAM_SIZE) {
        memcpy(g_vram + (a & (VRAM_SIZE - 1u)), &v, 4);
        return;
    }
    /* elsewhere (the boot ROM; past the mirror's end, which is RAM offset 0): nothing is written */
}
static u32 fz_val(void) { return one_in(8) ? rn(4) : rnd(); }   /* a word, now and then a small one */

static u16 g_fz_slot[FZ_SLOTS];
static u32 g_fz_addr[FZ_MAXL], g_fz_key[FZ_MAXL];
static u64 g_fz_cell[WCF_NCELL][2];
static u64 g_fz_decl[WCF_NW][WCF_ND], g_fz_cases[WCF_NW], g_fz_ans[WCF_NW], g_fz_off[WCF_NW];
static u64 g_fz_noatt[WCF_NW], g_fz_fpu[WCF_NW];
static u64 g_fz_bad, g_fz_needless, g_fz_ram, g_fz_printed, g_fz_badw[WCF_NW];

static u32 fz_len(void) {
    const u32 k = rn(1000);
    if (k < 3) return WCF_MAX + rn(12);      /* about the cap */
    if (k < 20) return rn(600);
    if (k < 150) return 1u;
    if (k < 400) return rn(9);
    return rn(41);
}

static u64 fz_hash(const FzCase *k) {
    u64 h = 1469598103934665603ull;
    for (u32 i = 0; i < k->nodes; i++)
        for (u32 j = 0; j < k->nsize; j += 4) h = (h ^ mem_read32(g_fz_addr[i] + j)) * 1099511628211ull;
    for (u32 j = 0; j < k->n; j += 4) h = (h ^ mem_read32(k->lo + j)) * 1099511628211ull;
    return h;
}

static int fz_inside(const FzSearch *s, u32 pc) {
    return (pc >= s->code[0][0] && pc < s->code[0][1]) || (pc >= s->code[1][0] && pc < s->code[1][1]);
}

/* The run by the interpreter without a slice end, from in to the first PC outside the search's code: its instructions (-1:
 * none within the bound, a cycle or an idle stop) and its backward branches. at_branch, when not NULL: stop at the first
 * backward branch and give the CPU there (1: it came). */
static s32 fz_prerun(const Sh4 *in, const FzSearch *s, int e, u32 *pm, Sh4 *at_branch) {
    Sh4 t;
    memcpy(&t, in, sizeof t);
    t.slice_left = 0x40000000;
    u32 m = 0;
    while (0x40000000 - t.slice_left <= s->pass * (s32)(WCF_MAX + 16u) + 64) {
        const u32 at = t.pc;
        sh4_step1_body(&t);
        if (t.stop) break;
        if (at == s->br[e] && t.pc == s->head[e]) {
            m++;
            if (at_branch) { memcpy(at_branch, &t, sizeof t); *pm = m; return 1; }
        }
        if (!fz_inside(s, t.pc)) { *pm = m; return 0x40000000 - t.slice_left; }
    }
    *pm = m;
    return -1;
}

static void fz_mismatch(const char *what, const FzCase *k, const Sh4 *a, const Sh4 *b) {
    const int w = k->s->w;
    g_fz_bad++;
    g_fz_badw[w]++;
    if (++g_fz_printed > 20) return;
    printf("walk fuzz MISMATCH %s %s %s: %s, detector kind %d, slice kind %d (%d), mode %s;", what, k_wname[w],
           ent_name(w, k->e), k->what, k->detk, k->slk, (int)k->slice, k->mode ? "rz" : "rn");
    if (a && b) diff_line(a, b);
    else printf("\n");
}

/* The state every case starts from: any registers (a quarter of them small), the detector's words. */
static void fz_state(Sh4 *in, const Sh4 *base) {
    memcpy(in, base, sizeof *in);
    for (int i = 0; i < 16; i++) in->r[i] = one_in(4) ? rn(16) : rnd();
    in->pr = 0x8C010000u | (rnd() & 0xFFFFEu);
    if ((in->pr & 0xFFFFF000u) == 0x8C02D000u || (in->pr & 0xFFFFF000u) == 0x8C029000u) in->pr ^= 0x00100000u; /* not a search */
    in->sr = (base->sr & ~0x303u) | (rnd() & 0x303u);
    in->gbr = rnd(); /* the detector's snapshot holds these too; the searches never touch them */
    in->mach = rnd();
    in->macl = rnd();
    in->fpul = rnd();
    in->mem_stores = rnd();
    in->idle_exits = rnd();
    in->idle_passes = one_in(4) ? rn(8) : rnd();
    in->idle_valid = (int)(rnd() & 1u);
    for (int i = 0; i < IDLE_WORDS; i++) in->idle_snap[i] = rnd();
}

/* The detector before the run: 0 another loop's target; 1 this loop, a store since; 2 this loop, no store, no valid snapshot;
 * 3 a valid one; 4 one equal to the entry registers; 5 the snapshot of the first branch with its compare due there: an
 * idle stop. */
static void fz_detector(FzCase *k, Sh4 *in) {
    const u32 head = k->s->head[k->e], dk = rn(16);
    k->detk = dk < 7 ? 0 : dk < 12 ? 1 : (int)dk - 10;
    in->idle_target = head;
    in->idle_stores = in->mem_stores;
    in->idle_valid = 1;
    switch (k->detk) {
    case 0: in->idle_target = rnd() | 1u; in->idle_stores = rnd(); in->idle_valid = (int)(rnd() & 1u); break;
    case 1: in->idle_stores = in->mem_stores - 1u - rn(3); in->idle_valid = (int)(rnd() & 1u); break;
    case 2: in->idle_valid = 0; break;
    case 3: break;
    case 4: in->idle_passes = rn(8); idle_state(in, in->idle_snap); break;
    default: {
        Sh4 b1, t;
        u32 m;
        in->idle_passes = rn(2) ? 3u : 7u;
        memcpy(&t, in, sizeof t);
        t.idle_target = 1u;      /* the first branch resets it: no stop before the registers are read off */
        if (fz_prerun(&t, k->s, k->e, &m, &b1) < 0 || !m) memcpy(&b1, in, sizeof b1);
        idle_state(&b1, in->idle_snap);
        break; }
    }
}

/* The slice, by kind, about the run's own length. */
static void fz_slice(FzCase *k, Sh4 *in, s32 precost) {
    const s32 p = precost < 0 ? 200 : precost;
    int sk = (int)rn(16);
    if (sk >= 8) sk = 5; /* a large slice more often: the answers' cells */
    s32 n;
    switch (sk) {
    case 0: n = p - 1; break;
    case 1: n = p; break;
    case 2: n = p + 1; break;
    case 3: n = 1; break;
    case 4: n = 2; break;
    case 5: n = precost < 0 && !one_in(4) ? 1 + (s32)rn(30000) : 1 << 20; break;
    case 6: n = 1 + (s32)rn((u32)(p + 8)); break;
    default: n = p + 2; break;
    }
    k->slk = sk;
    k->slice = in->slice_left = n < 1 ? 1 : n;
}

/* The case itself: the native against the interpreter, then what the attempt did and whether a decline was needed. */
static void fz_go(FzCase *k, Sh4 *in) {
    const int w = k->s->w, e = k->e;
    fz_detector(k, in);
    u32 prem = 0;
    const s32 precost = fz_prerun(in, k->s, e, &prem, NULL);
    fz_slice(k, in, precost);
    const int off = one_in(16), saved = g_walkcf_on;
    if (off) g_walkcf_on = 0;
    const u64 h0 = fz_hash(k);
    const WcfCount before = g_wcf_n[w][e];
    u64 cells[18];
    memcpy(cells, &g_wcf_cells[w * 18], sizeof cells);
    Sh4 cpu, ref;
    memcpy(&cpu, in, sizeof cpu);
    k->fn(&cpu);
    const s32 charged = in->slice_left - cpu.slice_left;
    memcpy(&ref, in, sizeof ref);
    while (in->slice_left - ref.slice_left < charged && ref.slice_left > 0 && !ref.stop) sh4_step1_body(&ref);
    sh4_fpu_host_end(0);
    g_walkcf_on = saved;
    const WcfCount *after = &g_wcf_n[w][e];
    const int answered = after->answers > before.answers;
    if (answered && (u64)(cpu.native_insns - in->native_insns) != (u64)charged) fz_mismatch("instructions counted", k, NULL, NULL);
    ref.native_insns = cpu.native_insns;
    ref.cur_pc = cpu.cur_pc;
    g_fz_cases[w]++;
    if (memcmp(&cpu, &ref, sizeof cpu)) fz_mismatch("native/interpreter", k, &cpu, &ref);
    if (fz_hash(k) != h0) { g_fz_ram++; fz_mismatch("RAM changed", k, NULL, NULL); }
    if (off) g_fz_off[w]++;
    if (w == WCF_W_WALK && (in->fpscr & (FPSCR_PR | FPSCR_SZ))) { g_fz_fpu[w]++; return; }
    if (k->noatt) { g_fz_noatt[w]++; return; }
    if (answered) {
        g_fz_ans[w]++;
        for (int i = 0; i < 18; i++)
            if (g_wcf_cells[w * 18 + i] != cells[i]) g_fz_cell[w * 18 + i][k->mode]++;
        return;
    }
    for (int d = 0; d < WCF_ND; d++) {
        if (after->decl[d] == before.decl[d]) continue;
        g_fz_decl[w][d]++;
        int ok = 1;
        if (d == WCF_D_SLICE) ok = precost < 0 || precost > k->slice;
        else if (d == WCF_D_DETECTOR) ok = (precost < 0 || prem >= 1) && !idle_resets(in, k->s->head[e]);
        else if (d == WCF_D_CAP) ok = precost < 0 || prem >= k->capm || precost > k->capn;
        else if (d == WCF_D_MEMORY) ok = !k->plain;
        if (ok) continue;
        g_fz_needless++;
        char what[48];
        snprintf(what, sizeof what, "needless decline (%s)", k_dname[d]);
        fz_mismatch(what, k, NULL, NULL);
    }
}

/* ---- the two key lists: nodes of 12 bytes (link +0, key +8) ---- */
static void fz_keycase(FzCase *k, const Sh4 *base) {
    const int lc = k->s->w == WCF_W_LISTC, rp = lc ? 1 : 4, rk = lc ? 0 : 3, rw = lc ? 5 : 6;
    const int e = k->e = (int)(rnd() & 1u);
    const u32 L = fz_len();
    /* the nodes: L distinct slots of the area (a partial shuffle), and now and then one outside main RAM */
    for (u32 i = 0; i < L; i++) {
        const u32 j = i + rn(FZ_SLOTS - i);
        const u16 t = g_fz_slot[i];
        g_fz_slot[i] = g_fz_slot[j];
        g_fz_slot[j] = t;
        g_fz_addr[i] = FZ_AREA + 12u * g_fz_slot[i];
    }
    k->plain = 1;
    {   /* now and then every node one to three bytes off alignment, all of them in another mirror of main RAM, or half of them */
        const u32 ua = one_in(3) ? 1u + rn(3) : 0u, mk = rn(12), mir = rn(5);
        if (ua) g_fz_ua++;
        if (mk == 0) { g_fz_mir++; k->plain = 0; }
        for (u32 i = 0; i < L; i++) {
            g_fz_addr[i] += ua;
            if (mk == 0 ? rn(2) : mk < 4) g_fz_addr[i] = fz_mirror_k(g_fz_addr[i], mir);
        }
    }
    if (L && one_in(12)) {
        const u32 i = rn(L);
        k->plain = 0;
        switch (rn(4)) {
        case 0: g_fz_addr[i] = FZ_VRAM_ADDR + 12u * rn(FZ_VRAM_SIZE / 12u); break;
        case 1: g_fz_addr[i] = FZ_ROM + 4u * rn(64); break;
        case 2: g_fz_addr[i] = FZ_END; break;          /* the key word is past the mirror's end */
        default: g_fz_addr[i] = FZ_END + 4u; break;    /* only the link word is inside the mirror */
        }
    }
    const u32 want = one_in(8) ? rn(4) : rnd();
    for (u32 i = 0; i < L; i++) g_fz_key[i] = fz_val();
    int q = -1;
    if (L > (u32)e && rn(L <= 5u ? 2u : 4u)) {
        q = e + (int)rn(L - (u32)e);
        g_fz_key[q] = want;
    }
    for (u32 i = (u32)e; i < (q < 0 ? L : (u32)q); i++)
        if (g_fz_key[i] == want) g_fz_key[i] ^= 1u;
    if (e && L && one_in(4)) g_fz_key[0] = want;  /* not read at the continue entry */
    const int cyc = L && one_in(12) ? (int)rn(L) : -1;
    u32 cyca = cyc >= 0 ? g_fz_addr[cyc] : 0u;
    if (cyc >= 0 && MEM_RAM(cyca) && rn(2)) { /* the cycle closes through another mirror */
        cyca = fz_mirror(cyca);
        k->plain = 0;
        g_fz_cycmir++;
    }
    for (u32 i = 0; i < L; i++) {
        const u32 a = g_fz_addr[i];
        fz_w32(a, i + 1 < L ? g_fz_addr[i + 1] : cyc >= 0 ? cyca : 0u);
        fz_w32(a + 4u, rnd());
        fz_w32(a + 8u, g_fz_key[i]);
    }
    if (!L) k->plain = 0;                         /* the first node is at address 0 */
    k->nodes = L;
    k->nsize = 12;
    Sh4 in;
    fz_state(&in, base);
    in.r[rp] = L ? g_fz_addr[0] : 0u;
    in.r[rw] = want;
    if (one_in(4)) in.r[rk] = want;
    in.pc = k->s->entry[e];
    snprintf(k->what, sizeof k->what, "%u nodes, the key at %d, cycle %d", (unsigned)L, q, cyc);
    fz_go(k, &in);
}

/* A place for a contiguous range of n bytes: the area, now and then off alignment, in another mirror, or so that it ends about
 * the end of main RAM (n small) or lies in VRAM. Sets plain to 0 when it does not lie whole in one mirror of main RAM. */
static u32 fz_place(FzCase *k, u32 n) {
    u32 a;
    const u32 kd = rn(24);
    if (kd == 0 && n + 16u <= FZ_VRAM_SIZE) { k->plain = 0; return FZ_VRAM_ADDR + (rn(FZ_VRAM_SIZE - n - 16u) & ~3u); }
    if (kd <= 2 && n <= FZ_TAIL_SIZE - 32u) {
        a = FZ_TAIL + FZ_TAIL_SIZE - n + rn(24) - 12u;      /* a little before the end, at it, or across it */
        g_fz_rim++;
        if (a + n > FZ_TAIL + FZ_TAIL_SIZE) k->plain = 0;
    } else a = FZ_AREA + (rn(FZ_SIZE - n - 16u) & ~3u);
    if (one_in(3)) { a = (a & ~3u) + 1u + rn(3); g_fz_ua++; if (a + n > FZ_TAIL + FZ_TAIL_SIZE) k->plain = 0; }
    return one_in(3) ? fz_mirror(a) : a;
}

/* ---- the item search: entries of 12 bytes, the key at +4; the wanted key at r5 + 8; the counter r4 ---- */
static void fz_itemcase(FzCase *k, const Sh4 *base) {
    const int e = k->e = (int)(rnd() & 1u);
    u32 L = fz_len();
    if (!L) L = 1;
    if (one_in(12)) L = 1;
    k->plain = 1;
    const u32 a = fz_place(k, 12u * L);
    if (fz_canon(a) >= FZ_TAIL) k->plain = 0;               /* the native looks a whole entry past the last key */
    const int near_end = k->plain == 0;
    u32 wa = FZ_AREA + FZ_SIZE - 16u + rn(12);              /* the wanted key's word (past the array's last place) */
    if (one_in(24)) { wa = FZ_VRAM_ADDR + 64u; k->plain = 0; }
    else if (one_in(3)) wa = fz_mirror(wa);
    const u32 want = one_in(8) ? rn(4) : rnd();
    int q = -1;
    if (L > (u32)e && rn(L <= 5u ? 2u : 4u)) q = e + (int)rn(L - (u32)e);
    for (u32 i = 0; i < L; i++) {
        u32 key = fz_val();
        if ((int)i == q || (i < (u32)e && one_in(4))) key = want;
        else if (key == want) key ^= 1u;
        fz_w32(a + 12u * i, rnd());
        fz_w32(a + 12u * i + 4u, key);
        fz_w32(a + 12u * i + 8u, rnd());
    }
    fz_w32(wa, want);
    Sh4 in;
    fz_state(&in, base);
    in.r[6] = a;
    in.r[5] = wa - 8u;
    in.r[4] = L > 1 || one_in(3) ? L : one_in(2) ? 0u : 0x80000001u + rn(0x7FFFFFFFu);    /* one entry: 1, 0 or below */
    if (one_in(64)) { in.r[4] = 0x80000000u >> rn(18); k->plain = 0; }     /* a counter far above the entries */
    k->capm = (s32)(in.r[4] - 1u) > 0 && in.r[4] > WCF_MAX + 1u ? 0u : WCF_MAX + 1u;   /* the counter alone decides */
    k->lo = near_end ? wa : a;
    k->n = near_end ? 4u : 12u * L;
    in.pc = k->s->entry[e];
    snprintf(k->what, sizeof k->what, "%u entries at %08X, r4 %08X, the key at %d", (unsigned)L, (unsigned)a,
             (unsigned)in.r[4], q);
    fz_go(k, &in);
}

/* ---- the motion keys: two streams of 16-byte keys, a run ends at the first A >= r6 or B > r6 ---- */
static void fz_streamcase(FzCase *k, const Sh4 *base) {
    const int e = k->e = (int)(rnd() & 1u);
    u32 p = fz_len();                                       /* the pass the run ends at (0: at the entry's tail, e = 1) */
    if (one_in(10)) p = rn(2);
    if (!p && !e) p = 1;
    k->plain = 1;
    /* the second stream beside the first (in the same keys) or at a place of its own */
    const int beside = 16u * p > FZ_SIZE / 4u || rn(2);
    const u32 n = 16u * p + 20u, a = fz_place(k, n), b = beside ? a + 4u * rn(4) : fz_place(k, n);
    if (beside && fz_canon(b) + 16u * p + 4u > 0x8D000000u) k->plain = 0;
    /* the native looks a whole key ahead of both streams' ends: near the end of main RAM it declines */
    if (fz_canon(a) >= FZ_TAIL || fz_canon(b) >= FZ_TAIL) k->plain = 0;
    u32 want = one_in(8) ? 1u + rn(4) : rnd();
    if (want == 0xFFFFFFFFu || !want) want = 0x80000000u;
    int tail = p ? (int)rn(2) : 1;
    const int none = one_in(40);                            /* no end written: the run goes on into what RAM holds */
    for (u32 i = 0; i <= p; i++) {
        const int last = i == p && !none;
        const u32 va = last && !tail ? want + (rn(2) ? 0u : rn(~want)) : one_in(8) ? want - 1u : rnd() % want;
        const u32 vb = last && tail ? want + 1u + (rn(2) ? 0u : rnd() % (~want)) : one_in(8) ? want : rnd() % want;
        if (beside && b == a) { fz_w32(a + 16u * i, last ? (tail ? want : want + 1u) : va); continue; }   /* one stream twice */
        fz_w32(a + 16u * i, va);
        fz_w32(b + 16u * i, vb);
    }
    Sh4 in;
    fz_state(&in, base);
    in.r[4] = a;
    in.r[5] = b;
    in.r[6] = want;
    k->capm = WCF_MAX;
    k->lo = k->plain ? a & ~3u : FZ_AREA;
    k->n = k->plain ? n & ~3u : 4u;
    in.pc = k->s->entry[e];
    snprintf(k->what, sizeof k->what, "%u passes, streams %08X %08X, ends at the %s", (unsigned)p, (unsigned)a, (unsigned)b,
             none ? "RAM's own words" : tail ? "second" : "first");
    fz_go(k, &in);
}

/* ---- the binary search: keys of 16 bytes at r4, between r14 and r5, r1 looked for ---- */
static void fz_halfcase(FzCase *k, const Sh4 *base) {
    const int e = k->e = one_in(10);
    k->noatt = e;
    k->plain = 1;
    const u32 kd = rn(40);
    u32 span = kd < 5 ? 1u : kd < 15 ? 2u + rn(15) : kd < 30 ? 17u + rn(4000) : 1u + rn(0x80000u);
    u32 lo = one_in(3) ? rn(4) : one_in(3) ? 0x7FF00000u + rn(0x80000) : rn(0x10000000);
    if (kd == 39) { span = one_in(2) ? 0u : 0u - rn(100); k->plain = 0; }     /* no search: it never closes */
    if (kd == 38) { span = 0x80001u + rn(1000); k->plain = 0; }
    if (one_in(24)) { lo = 0x7FFFFFFFu - rn(span < 0x80000u ? span + 2u : 2u); k->plain = 0; }   /* sums about 2^32 */
    else if (one_in(24)) { lo = 0u - 1u - rn(span < 0x80000u && span ? span : 2u); k->plain = 0; }  /* r14 above r5 */
    const u32 bytes = span <= 0x80000u ? 16u * span + 20u : 32u;
    /* the entry of r14: small tables in the area, large ones anywhere in main RAM over what it holds */
    u32 t;
    if (bytes <= FZ_SIZE - 32u) t = fz_place(k, bytes);
    else {
        t = 0x8C000000u + rn(0x01000000u - (bytes < 0x01000000u ? bytes : 0u));
        if (one_in(3)) t = fz_mirror(t);
        if (one_in(16)) { t = 0x8D000000u - rn(bytes); k->plain = 0; }
        if ((t & 0xFFFFFFu) + bytes > 0x01000000u) k->plain = 0;
    }
    const u32 want = one_in(8) ? rn(4) : rnd();
    /* the keys on the search's own way: up or down at random, ties up */
    for (u32 l = lo, h = lo + span, i = 0; h - l > 1u && i < 40u; i++) {
        const u32 mid = (h + l) >> 1, at = t + ((mid - lo) << 4);
        fz_w32(at, one_in(8) ? want : rn(2) ? want - (want ? rnd() % want : 0u) : want == 0xFFFFFFFFu ? want : want + 1u + rnd() % (~want));
        if (want >= mem_read32(at)) l = mid;
        else h = mid;
    }
    Sh4 in;
    fz_state(&in, base);
    in.r[1] = want;
    in.r[14] = lo;
    in.r[5] = lo + span;
    in.r[4] = t - (lo << 4);
    in.pc = k->s->entry[e];
    snprintf(k->what, sizeof k->what, "%u entries from %u at %08X", (unsigned)span, (unsigned)lo, (unsigned)t);
    fz_go(k, &in);
}

/* ---- g2_walk's forged cases ----
 *
 * Records of 24 bytes (link A at +0, link B at +4, x y z at +8, +12, +16, the radius at +20) in the same area, the
 * stack of the epilogue's nine words in the area's last 4 KB. Entries: the two continue points (the attempt), the
 * two heads (no attempt: the walk node by node, compared all the same) and the epilogue. Each case is steered
 * towards an ending (the list's end, the bound at record k, the exact test at record k; the records before k fail
 * one of the three distance tests) and drawn in one of four styles: small integers (ties on every compare), fractions (inexact
 * results: the two rounding modes differ), huge values (overflow: infinity in round-to-nearest, the largest finite
 * value toward zero), and specials (NaNs, infinities, denormals, signed zeros) in any word, the bounds and the query
 * registers included. The steering only picks values; the cells count what the native did. */
#define FZ_RN 5100u                      /* record slots of 24 bytes */
#define FZ_STACK (FZ_AREA + 0x1F000u)    /* the epilogue's stack words */
#define FZ_STACK_SIZE 0x100u

static u16 g_fz_rslot[FZ_RN];

static const u32 k_fz_special[] = {
    0x7FC00000u, 0xFFC00001u, 0x7F800001u, 0xFFBFFFFFu, 0x7F800000u, 0xFF800000u, 0x00000001u, 0x80000003u,
    0x007FFFFFu, 0x807FFFFFu, 0x00000000u, 0x80000000u, 0x7F7FFFFFu, 0xFF7FFFFFu, 0x00800000u, 0x80800000u,
};
#define FZ_NSPECIAL (sizeof k_fz_special / sizeof k_fz_special[0])

static f32 fz_f(u32 v) { f32 f; memcpy(&f, &v, 4); return f; }
static u32 fz_u(f32 f) { u32 v; memcpy(&v, &f, 4); return v; }

/* A value near q (d: how far) in style s: 0 small integers, 1 fractions, 2 huge, 3 mostly fractions with specials. */
static u32 fz_near(int s, f32 q, f32 d) {
    if (s == 3 && one_in(6)) return k_fz_special[rnd() % FZ_NSPECIAL];
    const f32 sg = rnd() & 1u ? 1.0f : -1.0f;
    switch (s) {
    case 0: return fz_u(q + sg * (f32)(int)(rnd() % (u32)(d < 1.0f ? 1.0f : d + 1.0f)));
    case 2: return fz_u(q + sg * d * 1e30f * (f32)(1 + rn(7)) / 7.0f);
    default: return fz_u(q + sg * d * (f32)rn(1000) / 997.0f);
    }
}

/* The ending a record leads to, by the walk's compares in the host's current mode (steering only): 0 the bound,
 * 1..3 the distance test that fails, 4 the exact test. */
static int fz_rec_end(int b, f32 lim, const f32 q[4], const u32 v[4]) {
    const f32 x = fz_f(v[0]), y = fz_f(v[1]), z = fz_f(v[2]), rad = fz_f(v[3]);
    const int t = lim > z;
    if (b ? t : !t) return 0;
    const f32 r = rad + q[3];
    f32 a = (x - q[0]) * (x - q[0]);
    if (a > r) return 1;
    a = (y - q[1]) * (y - q[1]) + a;
    if (a > r) return 2;
    a = (z - q[2]) * (z - q[2]) + a;
    if (a > r) return 3;
    return 4;
}

/* Record values wanted to end as `want` (0 the bound, 1..3 a failed test, 4 the exact test): a few draws. */
static void fz_rec_vals(int s, int b, f32 lim, const f32 q[4], int want, u32 v[4]) {
    for (int tries = 0; tries < 8; tries++) {
        const f32 rad = s == 0 ? (f32)rn(21) : s == 2 ? 1e30f : 20.0f + (f32)rn(4000) / 101.0f;
        const f32 far = s == 0 ? 40.0f : s == 2 ? 3.0f : 400.0f, near = s == 0 ? 2.0f : s == 2 ? 0.5f : 2.5f;
        v[3] = one_in(16) ? fz_near(s, 0.0f, far) : fz_u(rad);
        v[0] = fz_near(s, q[0], want == 1 ? far : near);
        v[1] = fz_near(s, q[1], want == 2 ? far : near);
        v[2] = fz_near(s, q[2], want == 3 ? far : near);
        if (want == 0)
            v[2] = one_in(4) ? fz_u(lim)
                   : b       ? fz_u(lim - (f32)(1 + rn(50)))
                             : fz_u(lim + (f32)rn(50));
        if (one_in(8)) v[rn(4)] = k_fz_special[rnd() % FZ_NSPECIAL];
        if (fz_rec_end(b, lim, q, v) == want) return;
    }
}

/* (unused in a -DNATIVE_SELFTEST build, where g2_walk is its self-test's wrapper) */
static __attribute__((unused)) void fz_walkcase(FzCase *kc, const Sh4 *base) {
    const int b = kc->e = (int)(rnd() & 1u);
    const u32 er = rn(20);
    const int ent = er < 16 ? 0 : er < 18 ? 1 : 2;   /* the continue point, the head, the epilogue */
    const int style = (int)rn(4);
    const u32 off = b ? 4u : 0u;
    u32 L = fz_len();
    if (L > FZ_RN - 1u) L = FZ_RN - 1u;
    if (one_in(16)) L = 0;   /* more empty lists: the cells "the list's end, m0" */
    else if (one_in(8)) L = 1u + rn(4);   /* and short ones: "the list's end, m1-4" */
    else if (one_in(10)) L = FZ_WK_PIECE / 2u + rn(2u * FZ_WK_PIECE);     /* and walks that go on from piece to piece */
    if (ent == 1 && !L) L = 1;
    kc->plain = 1;
    /* the ending: the list's end, the bound at record k or the exact test at record k */
    const u32 kr = rn(3);
    const int k = !L || kr == 0 ? -1 : (int)rn(L);
    const int how = k < 0 ? 1 : kr == 1 ? 2 : 3;
    /* the slots: L records and the record just left (prev) */
    for (u32 i = 0; i <= L; i++) {
        const u32 j = i + rn(FZ_RN - i);
        const u16 t = g_fz_rslot[i];
        g_fz_rslot[i] = g_fz_rslot[j];
        g_fz_rslot[j] = t;
        g_fz_addr[i] = FZ_AREA + 24u * g_fz_rslot[i];
    }
    {   /* now and then every record one to three bytes off alignment, all in another mirror of main RAM, or half of them */
        const u32 ua = one_in(12) ? 1u + rn(3) : 0u, mk = rn(12), mir = rn(5);
        if (ua) { g_fz_ua++; kc->plain = 0; }
        if (mk == 0) { g_fz_mir++; kc->plain = 0; }
        for (u32 i = 0; i <= L; i++) {
            g_fz_addr[i] += ua;
            if (mk == 0 ? rn(2) : mk < 4) g_fz_addr[i] = fz_mirror_k(g_fz_addr[i], mir);
        }
    }
    u32 prev = g_fz_addr[L];
    if (L && one_in(12)) {   /* a record outside main RAM, or at the very end of a mirror */
        const u32 x = rn(L);
        kc->plain = 0;
        switch (rn(4)) {
        case 0: g_fz_addr[x] = FZ_VRAM_ADDR + 24u * rn(FZ_VRAM_SIZE / 24u - 1u); break;
        case 1: g_fz_addr[x] = FZ_ROM + 4u * rn(64); break;
        case 2: g_fz_addr[x] = FZ_END - 16u; break;   /* its last byte is the mirror's last */
        default: g_fz_addr[x] = FZ_END - 4u * rn(4); break;   /* both links inside the mirror, floats past its end */
        }
    }
    if (one_in(40)) { prev = FZ_VRAM_ADDR + FZ_VRAM_SIZE - 48u; kc->plain = 0; }  /* the first link outside main RAM */
    /* the query: fr8-fr10, the margin fr11, the bounds fr6 (B) and fr7 (A) */
    f32 q[4];
    for (int i = 0; i < 3; i++)
        q[i] = style == 0 ? (f32)((int)rn(9) - 4) : (f32)((int)rn(20001) - 10000) / 7.0f;
    q[3] = style == 0 ? (f32)rn(5) : (f32)rn(1000) / 13.0f;
    f32 lim = b ? -1e6f : 1e6f;
    if (one_in(6)) lim = b ? q[2] - (f32)rn(8) : q[2] + (f32)rn(8);
    u32 qv[5] = {fz_u(q[0]), fz_u(q[1]), fz_u(q[2]), fz_u(q[3]), fz_u(lim)};
    if (style == 3 && one_in(3)) {   /* a special in the query or the bound */
        qv[rn(5)] = k_fz_special[rnd() % FZ_NSPECIAL];
        for (int i = 0; i < 4; i++) q[i] = fz_f(qv[i]);
        lim = fz_f(qv[4]);
    }
    const int cyc = L && one_in(12) ? (int)rn(L) : -1;
    const int back = L && cyc < 0 && one_in(10); /* the last record links back to the record just left */
    u32 cyca = cyc >= 0 ? g_fz_addr[cyc] : 0u;
    if (cyc >= 0 && MEM_RAM(cyca) && rn(2)) { cyca = fz_mirror(cyca); kc->plain = 0; g_fz_cycmir++; }
    if (back) g_fz_back++;
    u32 backa = prev;
    if (back && rn(2) && MEM_RAM(prev)) { backa = fz_mirror(prev); kc->plain = 0; }
    for (u32 i = 0; i < L; i++) {
        const u32 a = g_fz_addr[i];
        const u32 nxt = i + 1 < L ? g_fz_addr[i + 1] : cyc >= 0 ? cyca : back ? backa : 0u;
        u32 v[4];
        const int want = (int)i == k ? (how == 2 ? 0 : 4) : 1 + (int)rn(3);
        fz_rec_vals(style, b, lim, q, want, v);
        fz_w32(a + off, nxt);
        fz_w32(a + (4u - off), rnd());
        for (int j = 0; j < 4; j++) fz_w32(a + 8u + 4u * (u32)j, v[j]);
    }
    fz_w32(prev + off, L ? g_fz_addr[0] : 0u);
    fz_w32(prev + (4u - off), rnd());
    {   /* the record just left has floats of its own (reached again through a back link) */
        u32 v[4];
        fz_rec_vals(style, b, lim, q, (int)rn(5), v);
        for (int j = 0; j < 4; j++) fz_w32(prev + 8u + 4u * (u32)j, v[j]);
    }
    {   /* the word the epilogue reads into r0 (fz_w32 does not reach it; wcf_fuzz puts it back) */
        const u32 v = rnd();
        memcpy(MEM_RAM_PTR(FZ_WK_R0), &v, 4);
    }
    /* the stack: words that are no PC of the walk's own code */
    for (u32 i = 0; i < FZ_STACK_SIZE; i += 4) fz_w32(FZ_STACK + i, one_in(4) ? 0x8C010000u | (rnd() & 0xCFFCu) : rnd());
    u32 sp = FZ_STACK + 4u * rn(32);
    if (one_in(24)) { sp += 1u + rn(3); kc->plain = 0; }
    if (one_in(24)) { sp = 0x8D000000u - 4u * rn(10); if (sp > 0x8D000000u - 36u) kc->plain = 0; }   /* about the end of main RAM */
    else if (one_in(6)) sp = fz_mirror(sp);
    if (one_in(24)) { sp = FZ_VRAM_ADDR; kc->plain = 0; }
    /* the entry state */
    Sh4 in;
    fz_state(&in, base);
    for (int i = 0; i < 16; i++)
        in.fr[i] = one_in(4) ? k_fz_special[rnd() % FZ_NSPECIAL] : fz_u((f32)(int)rn(2001) / 3.0f);
    in.fr[8] = qv[0];
    in.fr[9] = qv[1];
    in.fr[10] = qv[2];
    in.fr[11] = qv[3];
    in.fr[b ? 6 : 7] = qv[4];
    if (rn(2)) in.fr[b ? 7 : 6] = rnd();
    in.r[15] = sp;
    in.r[12] = ent == 0 ? prev + 24u : ent == 1 ? g_fz_addr[0] : rnd();
    in.fpscr = base->fpscr & ~(FPSCR_PR | FPSCR_SZ);
    if (one_in(4)) in.fpscr ^= FPSCR_DN | (rnd() & 2u); /* bits the walk must not read */
    if (one_in(32)) in.fpscr |= rnd() & 1u ? FPSCR_PR : FPSCR_SZ;
    in.pc = ent == 0 ? kc->s->entry[b] : ent == 1 ? kc->s->head[b] : FZ_WK_END;
    kc->noatt = ent != 0;
    kc->capn = FZ_WK_LIMIT;
    kc->nodes = L + 1u;
    kc->nsize = 24;
    g_fz_addr[L] = prev;
    kc->lo = FZ_STACK;
    kc->n = FZ_STACK_SIZE;
    static const char *const k_ent[3] = {"continue", "head", "epilogue"};
    snprintf(kc->what, sizeof kc->what, "%s, %u records, k %d, ending %d, style %d, stack %08X", k_ent[ent], (unsigned)L, k, how,
             style, (unsigned)sp);
    fz_go(kc, &in);
}

/* A cell no run can reach: a key found at the other entry comes after a branch; so does the first stream's end there; g2_walk's
 * bound and exact test are at a record reached by a non-zero link; the binary search makes no attempt inside a pass. */
static int fz_never(int w, int e, int x, int mc) {
    if (w == WCF_W_WALK) return x != 0 && mc == 0;
    if (w == WCF_W_BSEARCH) return e == 1;
    return e == 1 && x == 0 && mc == 0;
}

/* The native at the search's five entries (g2_walk's heads and epilogue too): how many there are; *fn: theirs. */
static int fz_lookup(const FzSearch *s, RecompFn *fn, u32 *none) {
    const u32 pcs[5] = {s->entry[0], s->entry[1], s->head[0], s->head[1], s->w == WCF_W_WALK ? FZ_WK_END : s->entry[0]};
    int n = 0;
    for (int i = 0; i < 5; i++) {
        RecompFront fe;
        memset(&fe, 0, sizeof fe);
        if (!(s->w == WCF_W_WALK ? game_native2_lookup(pcs[i], &fe) : game_native_lookup(pcs[i], &fe)) || (*fn && fe.fn != *fn)) {
            *none = pcs[i];
            continue;
        }
        *fn = fe.fn;
        n++;
    }
    return n;
}

/* The guard: with one bit of any one instruction of the search's code changed (by a store, as the game would) there is no
 * native; with it back there is. Returns the instructions whose change went unnoticed. */
static int fz_guard(const FzSearch *s, RecompFn fn) {
    int bad = 0;
    for (int i = 0; i < 2; i++)
        for (u32 a = s->code[i][0]; a < s->code[i][1]; a += 2) {
            const u16 was = mem_read16(a);
            u32 none = 0;
            mem_write16(a, (u16)(was ^ 1u << rn(16)));
            const int left = fz_lookup(s, &fn, &none);
            mem_write16(a, was);
            if (!left && fz_lookup(s, &fn, &none) == 5) continue;
            printf("walk fuzz: %s: a change of its instruction at %08X goes unnoticed (%d entries)\n", k_wname[s->w], (unsigned)a, left);
            bad++;
        }
    return bad;
}

long wcf_fuzz(long n) {
    wcf_env();
    if (getenv("SA_WALK_SEED")) {   /* mixed, so that neighbouring numbers give other cases */
        u64 v = strtoull(getenv("SA_WALK_SEED"), NULL, 0) + g_fz_rng;
        v = (v ^ v >> 30) * 0xBF58476D1CE4E5B9ull;
        v = (v ^ v >> 27) * 0x94D049BB133111EBull;
        v ^= v >> 31;
        if (v) g_fz_rng = v;
    }
    printf("walk fuzz: %ld cases per walk, mask %d (built %d), plant %d\n", n, g_walkcf_on, WCF_BUILT, g_wcf_plant);
    static u8 save_area[FZ_SIZE], save_tail[FZ_TAIL_SIZE], save_vram[FZ_VRAM_SIZE];
    memcpy(save_area, MEM_RAM_PTR(FZ_AREA), FZ_SIZE);
    memcpy(save_tail, MEM_RAM_PTR(FZ_TAIL), FZ_TAIL_SIZE);
    memcpy(save_vram, g_vram + FZ_VRAM_OFF, FZ_VRAM_SIZE);
    u32 save_r0;
    memcpy(&save_r0, MEM_RAM_PTR(FZ_WK_R0), 4);
    for (u32 i = 0; i < FZ_SLOTS; i++) g_fz_slot[i] = (u16)i;
    for (u32 i = 0; i < FZ_RN; i++) g_fz_rslot[i] = (u16)i;
    long bad = 0;
    RecompFn fns[FZ_NS] = {0};
    for (size_t j = 0; j < FZ_NS; j++) {    /* the native at each entry, and what its guard covers */
        u32 none = 0;
        if (fz_lookup(&k_fs[j], &fns[j], &none) == 5) { bad += fz_guard(&k_fs[j], fns[j]); continue; }
        printf("walk fuzz: %s: no native at %08X\n", k_wname[k_fs[j].w], (unsigned)none);
        fns[j] = NULL;
        bad++;
    }
    Sh4 base;
    memcpy(&base, &g_cpu, sizeof base);
    base.irq_dirty = 1;
    base.stop = 0;
    for (size_t j = 0; j < FZ_NS; j++) {
        const FzSearch *s = &k_fs[j];
#ifdef NATIVE_SELFTEST /* there g2_walk is its self-test's wrapper, which runs the interpreter itself */
        if (s->w == WCF_W_WALK) continue;
#endif
        const RecompFn fn = fns[j];
        if (!fn) continue;
        for (long i = 0; i < n; i++) {
            FzCase k = {.s = s, .fn = fn, .mode = (int)(i & 1), .capm = WCF_MAX, .capn = 0x7FFFFFFF};
            sh4_fpu_host_end(k.mode);   /* the case's rounding, the steering's arithmetic included */
            switch (s->w) {
            case WCF_W_LISTD: fz_itemcase(&k, &base); break;
            case WCF_W_KEYS: fz_streamcase(&k, &base); break;
            case WCF_W_BSEARCH: fz_halfcase(&k, &base); break;
            case WCF_W_WALK: fz_walkcase(&k, &base); break;
            default: fz_keycase(&k, &base); break;
            }
        }
    }
    memcpy(MEM_RAM_PTR(FZ_AREA), save_area, FZ_SIZE);
    memcpy(MEM_RAM_PTR(FZ_TAIL), save_tail, FZ_TAIL_SIZE);
    memcpy(g_vram + FZ_VRAM_OFF, save_vram, FZ_VRAM_SIZE);
    memcpy(MEM_RAM_PTR(FZ_WK_R0), &save_r0, 4);
    sh4_fpu_host_end(0);
    /* the lines */
    int short_cells = 0;
    for (size_t j = 0; j < FZ_NS; j++) {
        const int w = k_fs[j].w;
        if (!g_fz_cases[w]) continue;
        printf("walk fuzz %s: %llu cases, %llu mismatches, answered %llu, declined", k_wname[w],
               (unsigned long long)g_fz_cases[w], (unsigned long long)g_fz_badw[w], (unsigned long long)g_fz_ans[w]);
        for (int d = 0; d < WCF_ND; d++) printf(" %s %llu", k_dname[d], (unsigned long long)g_fz_decl[w][d]);
        printf(" (pass by pass only, the switch off: %llu", (unsigned long long)g_fz_off[w]);
        if (g_fz_noatt[w]) printf("; at an entry without an attempt: %llu", (unsigned long long)g_fz_noatt[w]);
        if (g_fz_fpu[w]) printf("; FPSCR.PR or SZ set: %llu", (unsigned long long)g_fz_fpu[w]);
        printf(")\n");
        for (int e = 0; e < 2; e++)
            for (int x = 0; x < ends_of(w); x++)
                for (int mc = 0; mc < 3; mc++) {
                    const int cell = ((w * 2 + e) * 3 + x) * 3 + mc;
                    const int never = fz_never(w, e, x, mc);
                    const int low = !never && (g_fz_cell[cell][0] < 1000 || g_fz_cell[cell][1] < 1000);
                    if ((g_walkcf_on & k_wbit[w]) && low) short_cells++;
                    printf("walk fuzz cell %s %s %s %s: rn %llu rz %llu%s\n", k_wname[w], ent_name(w, e),
                           end_name(w, x), k_mname[mc], (unsigned long long)g_fz_cell[cell][0],
                           (unsigned long long)g_fz_cell[cell][1],
                           never ? " (cannot happen)" : low ? " (under 1000)" : "");
                }
    }
    bad += (long)g_fz_bad;
    printf("walk fuzz: cases with unaligned data %llu, with nodes in several mirrors %llu, cycles closed through a mirror %llu,"
           " back links to the record just left %llu, a range at the end of main RAM %llu\n",
           (unsigned long long)g_fz_ua, (unsigned long long)g_fz_mir, (unsigned long long)g_fz_cycmir,
           (unsigned long long)g_fz_back, (unsigned long long)g_fz_rim);
    printf("walk fuzz: %llu mismatches (%llu needless declines, %llu RAM changes), %d cells under 1000 in a mode\n",
           (unsigned long long)g_fz_bad, (unsigned long long)g_fz_needless, (unsigned long long)g_fz_ram, short_cells);
    fflush(stdout);
    return bad;
}

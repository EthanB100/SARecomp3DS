/* Host only: the proof instruments and counters of the collision list walks in closed form (walkcheck.h; core
 * natives/walkcf.h; docs/design/natives.md, "The list walks in closed form").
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
 * The forged test (SA_WALK_FUZZ=n). Real runs do not reach every ending, so this drives the natives themselves (the
 * fit test, the charge, the hand-over labels and tails are outside any helper) on forged lists in a RAM area whose
 * bytes are saved first and put back, against the interpreter from the same state for as many instructions as the
 * native charged (slice-bounded as above), with the whole struct compared. A native is called as a C function on a
 * local CPU with irq_dirty = 1: every exit then returns after the run (RECOMP_RET's return-link pop and RECOMP_NEXT
 * both test the flag; the walks never read it). Each case runs in one host rounding mode, alternating, since
 * outside sh4_run the host's mode does not follow FPSCR. Cells: the oracle's (walk, entry, ending, m class); declines
 * by cause, each slice, detector or cap decline checked against an unbounded interpreter run of the same walk (a
 * "needless" decline is one the conditions did not force). */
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

static const char *const k_wname[WCF_NW] = {"gn_listc", "gn_liste", "gn_listd", "g2_walk"};
static const int k_wbit[WCF_NW] = {WCF_LISTC, WCF_LISTE, WCF_LISTD, WCF_WALK};
static const char *const k_dname[WCF_ND] = {"switch", "memory", "cap", "slice", "detector"};

static const char *ent_name(int w, int e) {
    return w == WCF_W_WALK ? (e ? "loop B" : "loop A") : (e ? "continue" : "head");
}
static const char *end_name(int w, int x) {
    if (w == WCF_W_WALK) return x == 0 ? "list end" : x == 1 ? "bound" : "exact test";
    return x == 0 ? "found" : x == 1 ? "list end" : "-";
}
static int ends_of(int w) { return w == WCF_W_WALK ? 3 : 2; }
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

#define FZ_AREA 0x8CF00000u              /* main RAM used for forged nodes (saved and put back) */
#define FZ_SIZE 0x20000u
#define FZ_SLOTS (FZ_SIZE / 12u)
#define FZ_VRAM_OFF 0x7F0000u            /* VRAM used for nodes outside main RAM (64-bit area: no mapping) */
#define FZ_VRAM_SIZE 0x10000u
#define FZ_VRAM_ADDR (0xA4000000u + FZ_VRAM_OFF)
#define FZ_END 0x8CFFFFF8u               /* the last 8 bytes of a mirror (saved and put back) */
#define FZ_ROM 0x80001000u               /* the boot ROM (absent: reads 0, no side effect) */
#define FZ_MAXL (WCF_MAX + 4u)

static u64 g_fz_rng = 0x9E3779B97F4A7C15ull;
static u32 rnd(void) {
    u64 x = g_fz_rng;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    g_fz_rng = x;
    return (u32)((x * 0x2545F4914F6CDD1Dull) >> 32);
}

/* A main RAM address in the mirror the areas below are named in; fz_mirror: the same byte through another mirror. */
static u32 fz_canon(u32 a) { return MEM_RAM(a) ? 0x8C000000u | (a & 0x00FFFFFFu) : a; }
static u32 fz_mirror(u32 a) {
    switch (rnd() % 5u) {
    case 0: return a ^ 0x80000000u;                 /* 0x0C.. */
    case 1: return a | 0x20000000u;                 /* 0xAC.. */
    case 2: return a + 0x01000000u;                 /* 0x8D.. */
    case 3: return (a & 0x1FFFFFFFu) | 0xC0000000u; /* 0xCC.. */
    default: return (a & 0x1CFFFFFFu) | 0x03000000u; /* 0x0F.. */
    }
}
/* cases with unaligned nodes, with nodes in other mirrors, cycles closed through another mirror, back links */
static u64 g_fz_mir, g_fz_ua, g_fz_back, g_fz_cycmir;
static void fz_w32(u32 a, u32 v) {
    a = fz_canon(a);
    if (a >= FZ_AREA && a + 4u <= FZ_AREA + FZ_SIZE) { memcpy(MEM_RAM_PTR(a), &v, 4); return; }
    if (a >= FZ_END && a + 4u <= FZ_END + 8u) { memcpy(MEM_RAM_PTR(a), &v, 4); return; }
    if (a >= FZ_VRAM_ADDR && a + 4u <= FZ_VRAM_ADDR + FZ_VRAM_SIZE) {
        memcpy(g_vram + (a & (VRAM_SIZE - 1u)), &v, 4);
        return;
    }
    /* elsewhere (the boot ROM; past the mirror's end, which is RAM offset 0): nothing is written */
}

/* A key search's description: its walk, PCs and registers. */
typedef struct FzKw {
    int w;
    u32 head, next, br, found_pc, end_pc;
    int rp, rk, rw;
} FzKw;
static const FzKw k_kw[] = {
    {WCF_W_LISTC, 0x8C02D2EEu, 0x8C02D2F4u, 0x8C02D2F8u, 0x8C02D304u, 0x8C02D2FAu, 1, 0, 5},
    {WCF_W_LISTE, 0x8C029B58u, 0x8C029BA0u, 0x8C029BA4u, 0x8C029B5Eu, 0x8C029BA6u, 4, 3, 6},
};

static u16 g_fz_slot[FZ_SLOTS];
static u32 g_fz_addr[FZ_MAXL], g_fz_key[FZ_MAXL];
static u64 g_fz_cell[WCF_NCELL][2];
static u64 g_fz_decl[WCF_NW][WCF_ND], g_fz_cases[WCF_NW], g_fz_ans[WCF_NW], g_fz_off[WCF_NW];
static u64 g_fz_bad, g_fz_needless, g_fz_ram, g_fz_printed, g_fz_badw[WCF_NW];

static u32 fz_len(void) {
    const u32 k = rnd() % 1000u;
    if (k < 1) return WCF_MAX + 2u;          /* one above the cap: m = WCF_MAX + 1 at the list's end */
    if (k < 2) return WCF_MAX + 1u;          /* the cap itself */
    if (k < 3) return WCF_MAX;
    if (k < 20) return rnd() % 600u;
    if (k < 150) return 1u;
    if (k < 400) return rnd() % 9u;
    return rnd() % 41u;
}

static u64 fz_hash(u32 n) {
    u64 h = 1469598103934665603ull;
    for (u32 i = 0; i < n; i++)
        for (u32 k = 0; k < 12; k += 4) h = (h ^ mem_read32(g_fz_addr[i] + k)) * 1099511628211ull;
    return h;
}

/* The walk run by the interpreter without a slice end from in: its instructions to the hand-over (-1: none within
 * the bound, a cycle or an idle stop) and its backward branches. */
static s32 fz_prerun(const Sh4 *in, const FzKw *kw, u32 *pm) {
    Sh4 s;
    memcpy(&s, in, sizeof s);
    s.slice_left = 0x40000000;
    u32 m = 0;
    while (0x40000000 - s.slice_left <= (s32)(6u * (WCF_MAX + 4u) + 16u)) {
        sh4_step1_body(&s);
        if (s.stop) break;
        if (s.cur_pc == kw->br && s.pc == kw->head) m++;
        if (s.pc == kw->found_pc || s.pc == kw->end_pc) { *pm = m; return 0x40000000 - s.slice_left; }
    }
    *pm = m;
    return -1;
}

static void fz_mismatch(const char *what, const FzKw *kw, int e, u32 L, int q, int detk, int slk, s32 slice, int mode,
                        const Sh4 *a, const Sh4 *b) {
    g_fz_bad++;
    g_fz_badw[kw->w]++;
    if (++g_fz_printed > 20) return;
    printf("walk fuzz MISMATCH %s %s %s: L %u q %d detector kind %d slice kind %d (%d) mode %s;", what,
           k_wname[kw->w], ent_name(kw->w, e), (unsigned)L, q, detk, slk, (int)slice, mode ? "rz" : "rn");
    if (a && b) diff_line(a, b);
    else printf("\n");
}

static void fz_keycase(const FzKw *kw, RecompFn fn[2], const Sh4 *base, int mode) {
    const int w = kw->w;
    const int e = (int)(rnd() & 1u);
    const u32 L = fz_len();
    /* the nodes: L distinct slots of the area (a partial shuffle), and now and then one outside main RAM */
    for (u32 i = 0; i < L; i++) {
        const u32 j = i + rnd() % (FZ_SLOTS - i);
        const u16 t = g_fz_slot[i];
        g_fz_slot[i] = g_fz_slot[j];
        g_fz_slot[j] = t;
        g_fz_addr[i] = FZ_AREA + 12u * g_fz_slot[i];
    }
    {   /* now and then every node one to three bytes off alignment, or half of them in other mirrors of main RAM */
        const u32 ua = rnd() % 3u == 0 ? 1u + rnd() % 3u : 0u;
        const int mir = rnd() % 3u == 0;
        if (ua) g_fz_ua++;
        if (mir) g_fz_mir++;
        for (u32 i = 0; i < L; i++) {
            g_fz_addr[i] += ua;
            if (mir && rnd() % 2u) g_fz_addr[i] = fz_mirror(g_fz_addr[i]);
        }
    }
    if (L && rnd() % 12u == 0) {
        const u32 k = rnd() % L;
        switch (rnd() % 4u) {
        case 0: g_fz_addr[k] = FZ_VRAM_ADDR + 12u * (rnd() % (FZ_VRAM_SIZE / 12u)); break;
        case 1: g_fz_addr[k] = FZ_ROM + 4u * (rnd() % 64u); break;
        case 2: g_fz_addr[k] = FZ_END; break;          /* the key word is past the mirror's end */
        default: g_fz_addr[k] = FZ_END + 4u; break;    /* only the link word is inside the mirror */
        }
    }
    const u32 want = rnd() % 8u == 0 ? rnd() % 4u : rnd();
    for (u32 i = 0; i < L; i++) g_fz_key[i] = rnd() % 8u == 0 ? rnd() % 4u : rnd();
    int q = -1;
    if (L > (u32)e && rnd() % (L <= 5u ? 2u : 4u)) {
        q = e + (int)(rnd() % (L - (u32)e));
        g_fz_key[q] = want;
    }
    for (u32 i = (u32)e; i < (q < 0 ? L : (u32)q); i++)
        if (g_fz_key[i] == want) g_fz_key[i] ^= 1u;
    if (e && L && rnd() % 4u == 0) g_fz_key[0] = want;  /* not read at the continue entry */
    const int cyc = L && rnd() % 8u == 0 ? (int)(rnd() % L) : -1;
    u32 cyca = cyc >= 0 ? g_fz_addr[cyc] : 0u;
    if (cyc >= 0 && MEM_RAM(cyca) && rnd() % 2u) { /* the cycle closes through another mirror */
        cyca = fz_mirror(cyca);
        g_fz_cycmir++;
    }
    for (u32 i = 0; i < L; i++) {
        const u32 a = g_fz_addr[i];
        fz_w32(a, i + 1 < L ? g_fz_addr[i + 1] : cyc >= 0 ? cyca : 0u);
        fz_w32(a + 4u, rnd());
        fz_w32(a + 8u, g_fz_key[i]);
    }
    /* the entry state */
    Sh4 in;
    memcpy(&in, base, sizeof in);
    for (int i = 0; i < 16; i++) in.r[i] = rnd() % 4u == 0 ? rnd() % 16u : rnd();
    in.r[kw->rp] = L ? g_fz_addr[0] : 0u;
    in.r[kw->rw] = want;
    if (rnd() % 4u == 0) in.r[kw->rk] = want;
    in.pr = 0x8C010000u | (rnd() & 0xFFFFEu);
    in.sr = (base->sr & ~0x303u) | (rnd() & 0x303u);
    in.gbr = rnd(); /* the detector's snapshot holds these too; the walks never touch them */
    in.mach = rnd();
    in.macl = rnd();
    in.fpul = rnd();
    in.pc = e ? kw->next : kw->head;
    in.mem_stores = rnd();
    in.idle_exits = rnd();
    in.idle_passes = rnd() % 4u == 0 ? rnd() % 8u : rnd();
    in.idle_valid = (int)(rnd() & 1u);
    for (int i = 0; i < IDLE_WORDS; i++) in.idle_snap[i] = rnd();
    const u32 dk = rnd() % 10u;
    const int detk = dk < 4 ? 0 : dk < 6 ? 1 : (int)dk - 4;
    switch (detk) {
    case 0: /* another loop's target */
        in.idle_target = rnd() | 1u;
        in.idle_stores = rnd();
        break;
    case 1: /* this loop, a store since */
        in.idle_target = kw->head;
        in.idle_stores = in.mem_stores - 1u - rnd() % 3u;
        break;
    case 2: /* this loop, no store, no valid snapshot */
        in.idle_target = kw->head;
        in.idle_stores = in.mem_stores;
        in.idle_valid = 0;
        break;
    case 3: /* this loop, no store, a valid snapshot */
        in.idle_target = kw->head;
        in.idle_stores = in.mem_stores;
        in.idle_valid = 1;
        break;
    case 4: /* this loop, no store, the snapshot equal to the entry registers */
        in.idle_target = kw->head;
        in.idle_stores = in.mem_stores;
        in.idle_valid = 1;
        in.idle_passes = rnd() % 8u;
        idle_state(&in, in.idle_snap);
        break;
    default: /* this loop, no store, the snapshot of the first branch and its compare due there: an idle stop */
        in.idle_target = kw->head;
        in.idle_stores = in.mem_stores;
        in.idle_valid = 1;
        in.idle_passes = rnd() % 2u ? 3u : 7u;
        idle_state(&in, in.idle_snap);
        in.idle_snap[kw->rk] = e ? in.r[kw->rk] : (L ? mem_read32(g_fz_addr[0] + 8u) : 0u);
        in.idle_snap[kw->rp] = L ? mem_read32(g_fz_addr[0]) : 0u;
        in.idle_snap[16] &= ~1u;
        break;
    }
    u32 prem = 0;
    const s32 precost = fz_prerun(&in, kw, &prem);
    int slk = (int)(rnd() % 12u);
    if (slk >= 8) slk = 5; /* a large slice more often: the answers' cells */
    s32 slice;
    const s32 pc0 = precost < 0 ? 200 : precost;
    switch (slk) {
    case 0: slice = pc0 - 1; break;
    case 1: slice = pc0; break;
    case 2: slice = pc0 + 1; break;
    case 3: slice = 1; break;
    case 4: slice = 2; break;
    case 5: slice = 1 << 20; break;
    case 6: slice = 1 + (s32)(rnd() % (u32)(pc0 + 8)); break;
    default: slice = pc0 + 2; break;
    }
    if (slice < 1) slice = 1;
    in.slice_left = slice;
    const int off = rnd() % 16u == 0;
    const int saved = g_walkcf_on;
    if (off) g_walkcf_on = 0;
    /* the native */
    const u64 h0 = fz_hash(L);
    const WcfCount before = g_wcf_n[w][e];
    u64 cells[18];
    memcpy(cells, &g_wcf_cells[w * 18], sizeof cells);
    sh4_fpu_host_end(mode);
    Sh4 cpu;
    memcpy(&cpu, &in, sizeof cpu);
    fn[e](&cpu);
    const s32 charged = in.slice_left - cpu.slice_left;
    /* the reference */
    Sh4 ref;
    memcpy(&ref, &in, sizeof ref);
    while (in.slice_left - ref.slice_left < charged && ref.slice_left > 0 && !ref.stop) sh4_step1_body(&ref);
    sh4_fpu_host_end(0);
    g_walkcf_on = saved;
    ref.native_insns = cpu.native_insns;
    ref.cur_pc = cpu.cur_pc;
    g_fz_cases[w]++;
    if (memcmp(&cpu, &ref, sizeof cpu))
        fz_mismatch("native/interpreter", kw, e, L, q, detk, slk, slice, mode, &cpu, &ref);
    if (fz_hash(L) != h0) { g_fz_ram++; fz_mismatch("RAM changed", kw, e, L, q, detk, slk, slice, mode, NULL, NULL); }
    /* what the attempt did */
    const WcfCount *after = &g_wcf_n[w][e];
    if (off) g_fz_off[w]++;
    if (after->answers > before.answers) {
        g_fz_ans[w]++;
        for (int i = 0; i < 18; i++)
            if (g_wcf_cells[w * 18 + i] != cells[i]) g_fz_cell[w * 18 + i][mode]++;
        return;
    }
    for (int d = 0; d < WCF_ND; d++) {
        if (after->decl[d] == before.decl[d]) continue;
        g_fz_decl[w][d]++;
        int ok = 1;
        if (d == WCF_D_SLICE) ok = precost < 0 || precost > slice;
        else if (d == WCF_D_DETECTOR) ok = (precost < 0 || prem >= 1) && !idle_resets(&in, kw->head);
        else if (d == WCF_D_CAP) ok = precost < 0 || prem > WCF_MAX;
        if (!ok) {
            g_fz_needless++;
            fz_mismatch(d == WCF_D_SLICE ? "needless decline (slice)" : d == WCF_D_CAP ? "needless decline (cap)"
                                                                       : "needless decline (detector)",
                        kw, e, L, q, detk, slk, slice, mode, NULL, NULL);
        }
    }
}

/* ---- g2_walk's forged cases ----
 *
 * Records of 24 bytes (link A at +0, link B at +4, x y z at +8, +12, +16, the radius at +20) in the same area, the
 * stack of the epilogue's nine words in the area's last 4 KB. Entries: the two continue points (the attempt), the
 * two heads and the epilogue (no attempt: the walk node by node, compared all the same). Each case is steered
 * towards an ending (the list's end, the bound at record k, the exact test at record k; the records before k fail
 * one of the three distance tests) and drawn in one of four styles: small integers (ties on every compare), fractions (inexact
 * results: the two rounding modes differ), huge values (overflow: infinity in round-to-nearest, the largest finite
 * value toward zero), and specials (NaNs, infinities, denormals, signed zeros) in any word, the bounds and the query
 * registers included. The steering only picks values; the cells count what the native did. */
#define FZ_RN 5100u                      /* record slots of 24 bytes */
#define FZ_STACK (FZ_AREA + 0x1F000u)    /* the epilogue's stack words */
#define WK_A 0x8C02D368u
#define WK_A_NX 0x8C02D398u
#define WK_B 0x8C02D3B6u
#define WK_B_NX 0x8C02D3E6u
#define WK_END 0x8C02D3EEu
#define WK_ABRA 0x8C02D3A0u

static u16 g_fz_rslot[FZ_RN];
static u64 g_fz_noatt[WCF_NW], g_fz_fpu[WCF_NW];

static const u32 k_fz_special[] = {
    0x7FC00000u, 0xFFC00001u, 0x7F800001u, 0xFFBFFFFFu, 0x7F800000u, 0xFF800000u, 0x00000001u, 0x80000003u,
    0x007FFFFFu, 0x807FFFFFu, 0x00000000u, 0x80000000u, 0x7F7FFFFFu, 0xFF7FFFFFu, 0x00800000u, 0x80800000u,
};
#define FZ_NSPECIAL (sizeof k_fz_special / sizeof k_fz_special[0])

static f32 fz_f(u32 v) { f32 f; memcpy(&f, &v, 4); return f; }
static u32 fz_u(f32 f) { u32 v; memcpy(&v, &f, 4); return v; }

/* A value near q (d: how far) in style s: 0 small integers, 1 fractions, 2 huge, 3 mostly fractions with specials. */
static u32 fz_near(int s, f32 q, f32 d) {
    if (s == 3 && rnd() % 6u == 0) return k_fz_special[rnd() % FZ_NSPECIAL];
    const f32 sg = rnd() & 1u ? 1.0f : -1.0f;
    switch (s) {
    case 0: return fz_u(q + sg * (f32)(int)(rnd() % (u32)(d < 1.0f ? 1.0f : d + 1.0f)));
    case 2: return fz_u(q + sg * d * 1e30f * (f32)(1 + rnd() % 7u) / 7.0f);
    default: return fz_u(q + sg * d * (f32)(rnd() % 1000u) / 997.0f);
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
        const f32 rad = s == 0 ? (f32)(rnd() % 21u) : s == 2 ? 1e30f : 20.0f + (f32)(rnd() % 4000u) / 101.0f;
        const f32 far = s == 0 ? 40.0f : s == 2 ? 3.0f : 400.0f, near = s == 0 ? 2.0f : s == 2 ? 0.5f : 2.5f;
        v[3] = rnd() % 16u == 0 ? fz_near(s, 0.0f, far) : fz_u(rad);
        v[0] = fz_near(s, q[0], want == 1 ? far : near);
        v[1] = fz_near(s, q[1], want == 2 ? far : near);
        v[2] = fz_near(s, q[2], want == 3 ? far : near);
        if (want == 0)
            v[2] = rnd() % 4u == 0 ? fz_u(lim)
                   : b              ? fz_u(lim - (f32)(1 + rnd() % 50u))
                                    : fz_u(lim + (f32)(rnd() % 50u));
        if (rnd() % 8u == 0) v[rnd() % 4u] = k_fz_special[rnd() % FZ_NSPECIAL];
        if (fz_rec_end(b, lim, q, v) == want) return;
    }
}

static u64 fz_hash_rec(u32 n, u32 prev) {
    u64 h = 1469598103934665603ull;
    for (u32 i = 0; i <= n; i++) {
        const u32 a = i < n ? g_fz_addr[i] : prev;
        for (u32 k = 0; k < 24; k += 4) h = (h ^ mem_read32(a + k)) * 1099511628211ull;
    }
    for (u32 k = 0; k < 64; k += 4) h = (h ^ mem_read32(FZ_STACK + k)) * 1099511628211ull;
    return h;
}

/* The walk run by the interpreter without a slice end from in: its instructions to the hand-over (-1: none within
 * the bound, a cycle or an idle stop) and its backward branches. */
static s32 fz_walk_prerun(const Sh4 *in, int b, u32 *pm) {
    Sh4 s;
    memcpy(&s, in, sizeof s);
    s.slice_left = 0x40000000;
    const u32 head = b ? WK_B : WK_A, nx = b ? WK_B_NX : WK_A_NX;
    u32 m = 0;
    if (in->pc == WK_END) { *pm = 0; return 0; }
    while (0x40000000 - s.slice_left <= (s32)(26u * (WCF_MAX + 4u) + 40u)) {
        sh4_step1_body(&s);
        if (s.stop) break;
        if (s.cur_pc == nx + 6u && s.pc == head) m++;
        if (s.pc == WK_END || s.pc == head + 44u || (!b && s.pc == WK_ABRA)) {
            *pm = m;
            return 0x40000000 - s.slice_left;
        }
    }
    *pm = m;
    return -1;
}

static void fz_wmismatch(const char *what, int b, int ent, u32 L, int k, int how, int detk, int slk, s32 slice,
                         int mode, int style, const Sh4 *a, const Sh4 *bb) {
    g_fz_bad++;
    g_fz_badw[WCF_W_WALK]++;
    if (++g_fz_printed > 20) return;
    static const char *const k_ent[3] = {"continue", "head", "epilogue"};
    printf("walk fuzz MISMATCH %s g2_walk %s %s: L %u k %d ending %d detector kind %d slice kind %d (%d) mode %s"
           " style %d;", what, b ? "loop B" : "loop A", k_ent[ent], (unsigned)L, k, how, detk, slk, (int)slice,
           mode ? "rz" : "rn", style);
    if (a && bb) diff_line(a, bb);
    else printf("\n");
}

/* (unused in a -DNATIVE_SELFTEST build, where g2_walk is its self-test's wrapper) */
static __attribute__((unused)) void fz_walkcase(RecompFn fn[5], const Sh4 *base, int mode) {
    const int w = WCF_W_WALK;
    const int b = (int)(rnd() & 1u);
    const u32 er = rnd() % 20u;
    const int ent = er < 16 ? 0 : er < 19 ? 1 : 2;   /* the continue point, the head, the epilogue */
    const int style = (int)(rnd() % 4u);
    const u32 off = b ? 4u : 0u;
    const u32 head = b ? WK_B : WK_A, nx = b ? WK_B_NX : WK_A_NX;
    sh4_fpu_host_end(mode);   /* the steering's arithmetic in the case's mode */
    u32 L = fz_len();
    if (L > FZ_RN - 1u) L = FZ_RN - 1u;
    if (rnd() % 16u == 0) L = 0;   /* more empty lists: the cells "the list's end, m0" */
    else if (rnd() % 8u == 0) L = 1u + rnd() % 4u;   /* and short ones: "the list's end, m1-4" */
    if (ent == 1 && !L) L = 1;
    /* the ending: the list's end, the bound at record k or the exact test at record k */
    const u32 kr = rnd() % 3u;
    const int k = !L || kr == 0 ? -1 : (int)(rnd() % L);
    const int how = k < 0 ? 1 : kr == 1 ? 2 : 3;
    /* the slots: L records and the record just left (prev) */
    for (u32 i = 0; i <= L; i++) {
        const u32 j = i + rnd() % (FZ_RN - i);
        const u16 t = g_fz_rslot[i];
        g_fz_rslot[i] = g_fz_rslot[j];
        g_fz_rslot[j] = t;
        g_fz_addr[i] = FZ_AREA + 24u * g_fz_rslot[i];
    }
    {   /* now and then every node one to three bytes off alignment, or half of them in other mirrors of main RAM */
        const u32 ua = rnd() % 3u == 0 ? 1u + rnd() % 3u : 0u;
        const int mir = rnd() % 3u == 0;
        if (ua) g_fz_ua++;
        if (mir) g_fz_mir++;
        for (u32 i = 0; i <= L; i++) {
            g_fz_addr[i] += ua;
            if (mir && rnd() % 2u) g_fz_addr[i] = fz_mirror(g_fz_addr[i]);
        }
    }
    u32 prev = g_fz_addr[L];
    if (L && rnd() % 12u == 0) {   /* a record outside main RAM, or at the very end of a mirror */
        const u32 x = rnd() % L;
        switch (rnd() % 3u) {
        case 0: g_fz_addr[x] = FZ_VRAM_ADDR + 24u * (rnd() % (FZ_VRAM_SIZE / 24u - 1u)); break;
        case 1: g_fz_addr[x] = FZ_ROM + 4u * (rnd() % 64u); break;
        default: g_fz_addr[x] = FZ_END; break;   /* both links inside the mirror, the floats past its end */
        }
    }
    if (rnd() % 40u == 0) prev = FZ_VRAM_ADDR + FZ_VRAM_SIZE - 48u;   /* the first link word outside main RAM */
    /* the query: fr8-fr10, the margin fr11, the bounds fr6 (B) and fr7 (A) */
    f32 q[4];
    for (int i = 0; i < 3; i++)
        q[i] = style == 0 ? (f32)((int)(rnd() % 9u) - 4) : (f32)((int)(rnd() % 20001u) - 10000) / 7.0f;
    q[3] = style == 0 ? (f32)(rnd() % 5u) : (f32)(rnd() % 1000u) / 13.0f;
    f32 lim = b ? -1e6f : 1e6f;
    if (rnd() % 6u == 0) lim = b ? q[2] - (f32)(rnd() % 8u) : q[2] + (f32)(rnd() % 8u);
    u32 qv[5] = {fz_u(q[0]), fz_u(q[1]), fz_u(q[2]), fz_u(q[3]), fz_u(lim)};
    if (style == 3 && rnd() % 3u == 0) {   /* a special in the query or the bound */
        qv[rnd() % 5u] = k_fz_special[rnd() % FZ_NSPECIAL];
        for (int i = 0; i < 4; i++) q[i] = fz_f(qv[i]);
        lim = fz_f(qv[4]);
    }
    const int cyc = L && rnd() % 12u == 0 ? (int)(rnd() % L) : -1;
    const int back = L && cyc < 0 && rnd() % 10u == 0; /* the last record links back to the record just left */
    u32 cyca = cyc >= 0 ? g_fz_addr[cyc] : 0u;
    if (cyc >= 0 && MEM_RAM(cyca) && rnd() % 2u) { cyca = fz_mirror(cyca); g_fz_cycmir++; }
    if (back) g_fz_back++;
    const u32 backa = back && rnd() % 2u && MEM_RAM(prev) ? fz_mirror(prev) : prev;
    for (u32 i = 0; i < L; i++) {
        const u32 a = g_fz_addr[i];
        const u32 nxt = i + 1 < L ? g_fz_addr[i + 1] : cyc >= 0 ? cyca : back ? backa : 0u;
        u32 v[4];
        const int want = (int)i == k ? (how == 2 ? 0 : 4) : 1 + (int)(rnd() % 3u);
        fz_rec_vals(style, b, lim, q, want, v);
        fz_w32(a + off, nxt);
        fz_w32(a + (4u - off), rnd());
        for (int j = 0; j < 4; j++) fz_w32(a + 8u + 4u * (u32)j, v[j]);
    }
    fz_w32(prev + off, L ? g_fz_addr[0] : 0u);
    fz_w32(prev + (4u - off), rnd());
    {   /* the record just left has floats of its own (reached again through a back link) */
        u32 v[4];
        fz_rec_vals(style, b, lim, q, (int)(rnd() % 5u), v);
        for (int j = 0; j < 4; j++) fz_w32(prev + 8u + 4u * (u32)j, v[j]);
    }
    for (u32 i = 0; i < 64; i += 4) fz_w32(FZ_STACK + i, rnd() % 4u == 0 ? 0x8C010000u | (rnd() & 0xFFFCu) : rnd());
    /* the entry state */
    Sh4 in;
    memcpy(&in, base, sizeof in);
    for (int i = 0; i < 16; i++) in.r[i] = rnd() % 4u == 0 ? rnd() % 16u : rnd();
    for (int i = 0; i < 16; i++)
        in.fr[i] = rnd() % 4u == 0 ? k_fz_special[rnd() % FZ_NSPECIAL] : fz_u((f32)(int)(rnd() % 2001u) / 3.0f);
    in.fr[8] = qv[0];
    in.fr[9] = qv[1];
    in.fr[10] = qv[2];
    in.fr[11] = qv[3];
    in.fr[b ? 6 : 7] = qv[4];
    if (rnd() % 2u) in.fr[b ? 7 : 6] = rnd();
    in.r[15] = FZ_STACK + 4u * (rnd() % 4u);
    in.r[12] = ent == 0 ? prev + 24u : ent == 1 ? g_fz_addr[0] : rnd();
    in.pr = 0x8C010000u | (rnd() & 0xFFFFEu);
    in.sr = (base->sr & ~0x303u) | (rnd() & 0x303u);
    in.gbr = rnd(); /* the detector's snapshot holds these too; the walks never touch them */
    in.mach = rnd();
    in.macl = rnd();
    in.fpul = rnd();
    in.fpscr = base->fpscr & ~(FPSCR_PR | FPSCR_SZ);
    if (rnd() % 4u == 0) in.fpscr ^= FPSCR_DN | (rnd() & 2u); /* bits the walk must not read */
    if (rnd() % 32u == 0) in.fpscr |= rnd() & 1u ? FPSCR_PR : FPSCR_SZ;
    in.pc = ent == 0 ? nx : ent == 1 ? head : WK_END;
    in.mem_stores = rnd();
    in.idle_exits = rnd();
    in.idle_passes = rnd() % 4u == 0 ? rnd() % 8u : rnd();
    in.idle_valid = (int)(rnd() & 1u);
    for (int i = 0; i < IDLE_WORDS; i++) in.idle_snap[i] = rnd();
    const u32 dk = rnd() % 10u;
    const int detk = dk < 4 ? 0 : dk < 6 ? 1 : (int)dk - 4;
    switch (detk) {
    case 0: in.idle_target = rnd() | 1u; in.idle_stores = rnd(); break;
    case 1: in.idle_target = head; in.idle_stores = in.mem_stores - 1u - rnd() % 3u; break;
    case 2: in.idle_target = head; in.idle_stores = in.mem_stores; in.idle_valid = 0; break;
    case 3: in.idle_target = head; in.idle_stores = in.mem_stores; in.idle_valid = 1; break;
    case 4:
        in.idle_target = head;
        in.idle_stores = in.mem_stores;
        in.idle_valid = 1;
        in.idle_passes = rnd() % 8u;
        idle_state(&in, in.idle_snap);
        break;
    default: /* the snapshot of the first branch (r12 = the first record, T = 0) and its compare due: an idle stop */
        in.idle_target = head;
        in.idle_stores = in.mem_stores;
        in.idle_valid = 1;
        in.idle_passes = rnd() % 2u ? 3u : 7u;
        idle_state(&in, in.idle_snap);
        in.idle_snap[12] = L ? g_fz_addr[0] : 0u;
        in.idle_snap[16] &= ~1u;
        break;
    }
    u32 prem = 0;
    const s32 precost = fz_walk_prerun(&in, b, &prem);
    int slk = (int)(rnd() % 12u);
    if (slk >= 8) slk = 5;
    s32 slice;
    const s32 pc0 = precost < 0 ? 200 : precost;
    switch (slk) {
    case 0: slice = pc0 - 1; break;
    case 1: slice = pc0; break;
    case 2: slice = pc0 + 1; break;
    case 3: slice = 1; break;
    case 4: slice = 2; break;
    case 5: slice = 1 << 20; break;
    case 6: slice = 1 + (s32)(rnd() % (u32)(pc0 + 8)); break;
    default: slice = pc0 + 2; break;
    }
    if (slice < 1) slice = 1;
    in.slice_left = slice;
    const int soff = rnd() % 16u == 0;
    const int saved = g_walkcf_on;
    if (soff) g_walkcf_on = 0;
    /* the native */
    const u64 h0 = fz_hash_rec(L, prev);
    const WcfCount before = g_wcf_n[w][b];
    u64 cells[18];
    memcpy(cells, &g_wcf_cells[w * 18], sizeof cells);
    Sh4 cpu;
    memcpy(&cpu, &in, sizeof cpu);
    fn[ent == 0 ? b : ent == 1 ? 2 + b : 4](&cpu);
    const s32 charged = in.slice_left - cpu.slice_left;
    /* the reference */
    Sh4 ref;
    memcpy(&ref, &in, sizeof ref);
    while (in.slice_left - ref.slice_left < charged && ref.slice_left > 0 && !ref.stop) sh4_step1_body(&ref);
    sh4_fpu_host_end(0);
    g_walkcf_on = saved;
    ref.native_insns = cpu.native_insns;
    ref.cur_pc = cpu.cur_pc;
    g_fz_cases[w]++;
    if (memcmp(&cpu, &ref, sizeof cpu))
        fz_wmismatch("native/interpreter", b, ent, L, k, how, detk, slk, slice, mode, style, &cpu, &ref);
    if (fz_hash_rec(L, prev) != h0) {
        g_fz_ram++;
        fz_wmismatch("RAM changed", b, ent, L, k, how, detk, slk, slice, mode, style, NULL, NULL);
    }
    /* what the attempt did */
    const WcfCount *after = &g_wcf_n[w][b];
    if (soff) g_fz_off[w]++;
    if (in.fpscr & (FPSCR_PR | FPSCR_SZ)) { g_fz_fpu[w]++; return; }
    if (ent) { g_fz_noatt[w]++; return; }
    if (after->answers > before.answers) {
        g_fz_ans[w]++;
        for (int i = 0; i < 18; i++)
            if (g_wcf_cells[w * 18 + i] != cells[i]) g_fz_cell[w * 18 + i][mode]++;
        return;
    }
    for (int d = 0; d < WCF_ND; d++) {
        if (after->decl[d] == before.decl[d]) continue;
        g_fz_decl[w][d]++;
        int ok = 1;
        if (d == WCF_D_SLICE) ok = precost < 0 || precost > slice;
        else if (d == WCF_D_DETECTOR) ok = (precost < 0 || prem >= 1) && !idle_resets(&in, head);
        else if (d == WCF_D_CAP) ok = precost < 0 || prem > WCF_MAX;
        if (!ok) {
            g_fz_needless++;
            fz_wmismatch(d == WCF_D_SLICE ? "needless decline (slice)" : d == WCF_D_CAP ? "needless decline (cap)"
                                                                       : "needless decline (detector)",
                         b, ent, L, k, how, detk, slk, slice, mode, style, NULL, NULL);
        }
    }
}

long wcf_fuzz(long n) {
    wcf_env();
    if (getenv("SA_WALK_SEED")) g_fz_rng = strtoull(getenv("SA_WALK_SEED"), NULL, 0) | 1u;
    printf("walk fuzz: %ld cases per walk, mask %d (built %d), plant %d\n", n, g_walkcf_on, WCF_BUILT, g_wcf_plant);
    static u8 save_area[FZ_SIZE], save_end[8], save_vram[FZ_VRAM_SIZE];
    memcpy(save_area, MEM_RAM_PTR(FZ_AREA), FZ_SIZE);
    memcpy(save_end, MEM_RAM_PTR(FZ_END), 8);
    memcpy(save_vram, g_vram + FZ_VRAM_OFF, FZ_VRAM_SIZE);
    for (u32 i = 0; i < FZ_SLOTS; i++) g_fz_slot[i] = (u16)i;
    Sh4 base;
    memcpy(&base, &g_cpu, sizeof base);
    base.irq_dirty = 1;
    base.stop = 0;
    long bad = 0;
    for (size_t k = 0; k < sizeof k_kw / sizeof k_kw[0]; k++) {
        const FzKw *kw = &k_kw[k];
        RecompFn fn[2];
        RecompFront fe;
        memset(&fe, 0, sizeof fe);
        if (!game_native_lookup(kw->head, &fe)) {
            printf("walk fuzz: %s: no native at its head\n", k_wname[kw->w]);
            bad++;
            continue;
        }
        fn[0] = fe.fn;
        memset(&fe, 0, sizeof fe);
        if (!game_native_lookup(kw->next, &fe)) {
            printf("walk fuzz: %s: no native at its continue entry\n", k_wname[kw->w]);
            bad++;
            continue;
        }
        fn[1] = fe.fn;
        for (long i = 0; i < n; i++) fz_keycase(kw, fn, &base, (int)(i & 1));
    }
#ifndef NATIVE_SELFTEST /* there g2_walk is its self-test's wrapper, which runs the interpreter itself */
    {   /* g2_walk: the two continue points, the two heads, the epilogue */
        static const u32 k_wpc[5] = {WK_A_NX, WK_B_NX, WK_A, WK_B, WK_END};
        RecompFn fn[5];
        int ok = 1;
        for (int i = 0; i < 5; i++) {
            RecompFront fe;
            memset(&fe, 0, sizeof fe);
            if (!game_native2_lookup(k_wpc[i], &fe)) {
                printf("walk fuzz: g2_walk: no native at %08X\n", (unsigned)k_wpc[i]);
                ok = 0;
                break;
            }
            fn[i] = fe.fn;
        }
        if (!ok) bad++;
        else {
            for (u32 i = 0; i < FZ_RN; i++) g_fz_rslot[i] = (u16)i;
            for (long i = 0; i < n; i++) fz_walkcase(fn, &base, (int)(i & 1));
        }
    }
#endif
    memcpy(MEM_RAM_PTR(FZ_AREA), save_area, FZ_SIZE);
    memcpy(MEM_RAM_PTR(FZ_END), save_end, 8);
    memcpy(g_vram + FZ_VRAM_OFF, save_vram, FZ_VRAM_SIZE);
    sh4_fpu_host_end(0);
    /* the lines */
    int short_cells = 0;
    static const int k_fzw[] = {WCF_W_LISTC, WCF_W_LISTE, WCF_W_WALK};
    for (size_t k = 0; k < sizeof k_fzw / sizeof k_fzw[0]; k++) {
        const int w = k_fzw[k];
        if (!g_fz_cases[w]) continue;
        printf("walk fuzz %s: %llu cases, %llu mismatches, answered %llu, declined", k_wname[w],
               (unsigned long long)g_fz_cases[w], (unsigned long long)g_fz_badw[w], (unsigned long long)g_fz_ans[w]);
        for (int d = 0; d < WCF_ND; d++) printf(" %s %llu", k_dname[d], (unsigned long long)g_fz_decl[w][d]);
        printf(" (node by node only, the switch off: %llu", (unsigned long long)g_fz_off[w]);
        if (w == WCF_W_WALK)
            printf("; at a head or the epilogue: %llu; FPSCR.PR or SZ set: %llu", (unsigned long long)g_fz_noatt[w],
                   (unsigned long long)g_fz_fpu[w]);
        printf(")\n");
        for (int e = 0; e < 2; e++)
            for (int x = 0; x < ends_of(w); x++)
                for (int mc = 0; mc < 3; mc++) {
                    const int cell = ((w * 2 + e) * 3 + x) * 3 + mc;
                    /* key searches: found at the continue entry means q >= 1, so m >= 1; g2_walk: the bound and the
                     * exact test are at a record reached by a non-zero link, so m >= 1 */
                    const int never = w != WCF_W_WALK ? e == 1 && x == 0 && mc == 0 : x != 0 && mc == 0;
                    const int low = !never && (g_fz_cell[cell][0] < 1000 || g_fz_cell[cell][1] < 1000);
                    if ((g_walkcf_on & k_wbit[w]) && low) short_cells++;
                    printf("walk fuzz cell %s %s %s %s: rn %llu rz %llu%s\n", k_wname[w], ent_name(w, e),
                           end_name(w, x), k_mname[mc], (unsigned long long)g_fz_cell[cell][0],
                           (unsigned long long)g_fz_cell[cell][1],
                           never ? " (cannot happen)" : low ? " (under 1000)" : "");
                }
    }
    bad += (long)g_fz_bad;
    printf("walk fuzz: cases with unaligned nodes %llu, with mirrored nodes %llu, cycles closed through a mirror %llu,"
           " back links to the record just left %llu\n",
           (unsigned long long)g_fz_ua, (unsigned long long)g_fz_mir, (unsigned long long)g_fz_cycmir,
           (unsigned long long)g_fz_back);
    printf("walk fuzz: %llu mismatches (%llu needless declines, %llu RAM changes), %d cells under 1000 in a mode\n",
           (unsigned long long)g_fz_bad, (unsigned long long)g_fz_needless, (unsigned long long)g_fz_ram, short_cells);
    fflush(stdout);
    return bad;
}

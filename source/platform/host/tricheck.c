/* Host only: the proof instruments of the sphere query's far triangles (tricheck.h).
 *
 * The shadow. g_interp_hook sees every instruction before it runs. At the loop's matrix push the look-ahead of the native
 * (trifar_count) decides as it would there; nothing is stepped over, the game's code runs every candidate. For the
 * candidates that would have been stepped over every store is decoded: the table keeps the bytes each such word would
 * hold without it, until a candidate that runs in both writes it again. What still differs when the query ends is a word
 * that stepping over would leave different; a load of such a word by a candidate that runs in both is counted too.
 * Queries with an interrupt inside are only checked for hits (the handler uses the same stack). And every push is asked
 * a second time with nothing kept from the one before it.
 *
 * The forged test. The routine runs from its entry to its return on forged spheres, lists and triangle records in a RAM
 * area whose bytes are put back. Single triangles: the game's own verdict against trifar_far, most of them where a
 * margin ends and one in eight a needle; no hit may use more than half of a margin, and the most is printed. Whole
 * queries: the same query with and without the look-ahead; the registers a caller keeps, the return value and main RAM
 * must be equal, no answer may depend on what is kept, and no list may be looked through more than twice. And the
 * guard: a changed word of the code or of its constants turns the look-ahead off. */
#include "platform/host/tricheck.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/natives/trifar_guest.h"
#include "core/natives/trifar.h"
#include "platform/host/triforge.h" /* before native_common.h, whose sh4_ops.h forbids sin and cos from there on */

#include "core/game/sa_vars.h"
#include "core/natives/native_common.h" /* sh4_step1_body, ram_in */
#include "core/recomp.h"

#define HEAD0 0x8C029BEAu      /* the head of a query's first candidate */
#define DEBUG_DRAW 0x8C752B1Cu /* a byte: from 0 up every hit is drawn as a test picture */

void tri_env(void) {
    static int done;
    if (done) return;
    done = 1;
    const char *v = getenv("SA_TRIFAR_PLANT");
    if (v) g_trifar_plant = atoi(v);
}

static void rd_floats(u32 a, f32 *o, int n) {
    for (int i = 0; i < n; i++) { const u32 w = mem_read32(a + 4u * (u32)i); memcpy(&o[i], &w, 4); }
}

/* ==== the shadow ==================================================================================================== */

#define DT 4096u
typedef struct Word { u32 a, gen; u8 v[4]; } Word; /* a word some stepped-over candidate wrote, as it would be without */
static Word g_dt[DT];
static u32 g_dl[DT], g_ndl;

#define OFF_LO 256u                  /* the words around the frame that are counted: from r15 - 256 to its end */
#define OFF_N ((OFF_LO + TRIFAR_FRAME) / 4u)
#define NCLS 8

static struct {
    int on, irq, depth;              /* a query runs; an interrupt came; inside its handler */
    int at0;                         /* at the first candidate's head, which runs on into the later ones' */
    u32 fp, gen;                     /* the query's r15; its number */
    s32 idx, until;                  /* the candidate; the look-ahead stepped over those before this one */
    int skip, far, cls, hit;         /* this candidate would not run; trifar_far, trifar_class; it was hit */
    u32 r12, left;                   /* at the group's push: the loop's variables, what the loop's code must reach */
    u32 live[14], xf[16], fr12;      /* and the registers the head's code relies on */
    u32 pend[2][2]; int npend;       /* stores of the instruction before this one: address, size */
    u32 seen[4];                     /* words around the frame this candidate stored to (a bit each) */
    int errno_set;                   /* it stored to the error word */
    u32 ln;                          /* the row of the act and character */
} g_q;

typedef struct Row { u32 key; u64 q, cand, far, skip, run, hit, insn, saved; } Row;
static Row g_row[256];
static u32 g_nrow;
static struct {
    u64 q, cand, last, far1, far2, skip, groups, hit, zero, held, irq_q, many;
    u64 bad_hit, bad_left, bad_left_q, bad_read, bad_live, bad_place, bad_again, bad_class, bad_last, bad_kept;
    u64 insn, saved, stores;
    u32 max_list, max_hits;
    u64 drawn, two_sided;
} g_s;
static u64 g_ncls[NCLS + 1], g_off[NCLS + 1][OFF_N], g_errno[NCLS + 1], g_leftoff[OFF_N], g_left_other;
static u32 g_said;
static void (*g_prev)(u32 pc, int ctx);
static u32 g_qhits;

#define SAY(...) do { if (g_said++ < 24) { printf("tri shadow MISMATCH "); printf(__VA_ARGS__); } } while (0)

static Word *word_at(u32 a, int make) {
    a &= RAM_SIZE - 1;
    for (u32 h = (a >> 2) * 2654435761u >> 20, i = 0; i < DT; i++, h = (h + 1) & (DT - 1)) {
        Word *w = &g_dt[h];
        if (w->gen != g_q.gen) {
            if (!make) return NULL;
            w->gen = g_q.gen;
            w->a = a;
            memcpy(w->v, MEM_RAM_PTR(a), 4);
            g_dl[g_ndl++] = h;
            return w;
        }
        if (w->a == a) return w;
    }
    printf("tri shadow: the word table is full\n");
    exit(1);
}

/* the address and size of the store (st) or load op makes, or 0 (writers.c's decoder, with the loads) */
static int access_of(const Sh4 *c, u16 op, int st, u32 *a, u32 *sz) {
    const u32 n = (op >> 8) & 15, m = (op >> 4) & 15, *rg = c->r;
    const u32 fs = (c->fpscr & FPSCR_SZ) ? 8u : 4u;
#define HIT(x, y) do { *a = (x); *sz = (y); return 1; } while (0)
    switch (op >> 12) {
    case 0x0: {
        const u32 k = op & 15;
        if (st && k >= 4 && k <= 6) HIT(rg[0] + rg[n], 1u << (k - 4));
        if (!st && k >= 12 && k <= 14) HIT(rg[0] + rg[m], 1u << (k - 12));
        if (!st && k == 15) HIT(rg[n], 4);                    /* mac.l (its second operand next to it in practice) */
        if (st && (op & 0xFF) == 0xC3) HIT(rg[n], 4);         /* movca.l */
        return 0;
    }
    case 0x1: if (st) HIT(rg[n] + (op & 15u) * 4, 4); return 0;
    case 0x2: {
        const u32 k = op & 15;
        if (st && k <= 2) HIT(rg[n], 1u << k);
        if (st && k >= 4 && k <= 6) HIT(rg[n] - (1u << (k - 4)), 1u << (k - 4));
        return 0;
    }
    case 0x4: {
        const u32 k = op & 15;
        if (st && (k == 2 || k == 3)) HIT(rg[n] - 4, 4);      /* sts.l, stc.l */
        if (!st && (k == 6 || k == 7)) HIT(rg[n], 4);         /* lds.l, ldc.l */
        if ((op & 0xFF) == 0x1B) HIT(rg[n], 1);               /* tas.b */
        if (!st && k == 15) HIT(rg[n], 2);                    /* mac.w */
        return 0;
    }
    case 0x5: if (!st) HIT(rg[m] + (op & 15u) * 4, 4); return 0;
    case 0x6: {
        const u32 k = op & 15;
        if (!st && k <= 2) HIT(rg[m], 1u << k);
        if (!st && k >= 4 && k <= 6) HIT(rg[m], 1u << (k - 4));
        return 0;
    }
    case 0x8:
        if (st && n <= 1) HIT(rg[m] + (op & 15u) * (1 + n), 1 + n);
        if (!st && (n == 4 || n == 5)) HIT(rg[m] + (op & 15u) * (n - 3), n - 3);
        return 0;
    case 0xC:
        if (st && n <= 2) HIT(c->gbr + ((op & 0xFFu) << n), 1u << n);
        if (!st && n >= 4 && n <= 6) HIT(c->gbr + ((op & 0xFFu) << (n - 4)), 1u << (n - 4));
        if ((st && n >= 13) || (!st && n >= 12)) HIT(c->gbr + rg[0], 1);
        return 0;
    case 0xF:
        switch (op & 15) {
        case 0xA: if (st) HIT(rg[n], fs); return 0;
        case 0xB: if (st) HIT(rg[n] - fs, fs); return 0;
        case 0x7: if (st) HIT(rg[0] + rg[n], fs); return 0;
        case 0x8: case 0x9: if (!st) HIT(rg[m], fs); return 0;
        case 0x6: if (!st) HIT(rg[0] + rg[m], fs); return 0;
        default: return 0;
        }
    default: return 0;
    }
#undef HIT
}
static int delayed(u16 op) {
    const u32 hi = op >> 12;
    return hi == 0xA || hi == 0xB || (op & 0xFD00) == 0x8D00 || (op & 0xF0DF) == 0x0003 || (op & 0xF0DF) == 0x400B ||
           op == 0x000B || op == 0x002B;
}

/* one instruction of the query, before it runs */
static void access_step(u32 pc, u16 op, int slot) {
    u32 a, sz;
    if (access_of(&g_cpu, op, 1, &a, &sz)) {
        g_s.stores++;
        if (MEM_RAM(a)) {
            const u32 o = a - (g_q.fp - OFF_LO);
            for (u32 b = 0; b < sz; b += 4)
                if (o + b < OFF_N * 4u) g_q.seen[(o + b) >> 7] |= 1u << (((o + b) >> 2) & 31u);
            if ((a & (RAM_SIZE - 1)) == (TRIFAR_ERRNO_WORD & (RAM_SIZE - 1))) g_q.errno_set = 1;
            /* the loop's own end: the look-ahead makes its stores itself (checked where the loop goes on) */
            if (g_q.skip) {
                if (pc < TRIFAR_NEXT || pc >= TRIFAR_END)
                    for (u32 w = a & ~3u; w < a + sz; w += 4) word_at(w, 1);
            } else if (g_q.npend < 2) {
                g_q.pend[g_q.npend][0] = a;
                g_q.pend[g_q.npend++][1] = sz;
            }
        } else SAY("a store outside main RAM: %08X at %08X\n", (unsigned)a, (unsigned)pc);
    }
    if (!g_q.skip && access_of(&g_cpu, op, 0, &a, &sz) && MEM_RAM(a) && !g_q.irq)
        for (u32 i = 0; i < sz; i++) {
            const Word *w = word_at((a + i) & ~3u, 0);
            if (!w || w->v[(a + i) & 3] == *MEM_RAM_PTR(a + i)) continue;
            g_s.bad_read++;
            SAY("%08X%s reads %08X, which a stepped-over candidate left\n", (unsigned)pc, slot ? " (slot)" : "", (unsigned)a);
            break;
        }
}

static void cand_end(void) {
    const int k = g_q.hit ? NCLS : g_q.cls;
    g_ncls[k]++;
    g_errno[k] += (u64)g_q.errno_set;
    for (u32 i = 0; i < OFF_N; i++) g_off[k][i] += (g_q.seen[i >> 5] >> (i & 31)) & 1u;
    if (!g_q.hit && g_q.errno_set != ((g_q.cls & TRIFAR_ERRNO) != 0)) {
        g_s.bad_class++;
        SAY("class %d, error word stored: %d\n", g_q.cls, g_q.errno_set);
    }
}

static void query_end(void) {
    cand_end();
    if (g_q.skip) { g_s.bad_last++; SAY("the last candidate would have been stepped over\n"); }
    if (g_qhits > g_s.max_hits) g_s.max_hits = g_qhits;
    if (g_q.irq) g_s.irq_q++;
    else {
        int any = 0;
        for (u32 i = 0; i < g_ndl; i++) {
            const Word *w = &g_dt[g_dl[i]];
            if (!memcmp(w->v, MEM_RAM_PTR(w->a), 4)) continue;
            any = 1;
            g_s.bad_left++;
            const u32 o = w->a - ((g_q.fp - OFF_LO) & (RAM_SIZE - 1));
            if (o < OFF_N * 4u) g_leftoff[o >> 2]++;
            else g_left_other++;
        }
        g_s.bad_left_q += (u64)any;
    }
    g_q.on = 0;
}

static void live_regs(u32 *o) {
    const Sh4 *c = &g_cpu;
    memcpy(o, &c->r[8], 16);                                        /* r8-r11 */
    o[4] = c->r[13]; o[5] = c->r[14]; o[6] = c->r[15];
    memcpy(o + 7, &c->fr[13], 12);
    o[10] = c->gbr; o[11] = c->fpscr;
    o[12] = mem_read32(0x8C88F5DCu); o[13] = mem_read32(0x8C88F538u); /* the matrix stack's depth and pointer */
}

static void query_begin(void) {
    memset(&g_q, 0, sizeof g_q);
    static u32 gen;
    g_q.gen = ++gen;
    g_q.on = 1;
    g_q.idx = -1;
    g_q.fp = g_cpu.r[15];
    g_ndl = 0;
    g_qhits = 0;
    g_s.q++;
    const u32 key = (u32)mem_read16(SA_V_LEVEL) << 16 | (u32)mem_read16(SA_V_ACT) << 8 | (mem_read16(SA_V_CHAR) & 0xFFu);
    while (g_q.ln < g_nrow && g_row[g_q.ln].key != key) g_q.ln++;
    if (g_q.ln == g_nrow) { if (g_nrow < 255) g_nrow++; g_row[g_q.ln].key = key; }
    g_row[g_q.ln].q++;
    const u32 left = mem_read32(g_q.fp + TRIFAR_LEFT);
    if (left > g_s.max_list) g_s.max_list = left;
    g_s.many += left >= 16u;
}

/* a candidate's head */
static void head(void) {
    const Sh4 *c = &g_cpu;
    if (g_q.idx >= 0) cand_end();
    g_q.idx++;
    memset(g_q.seen, 0, sizeof g_q.seen);
    g_q.errno_set = g_q.hit = 0;
    f32 s[7], t[9];
    rd_floats(c->r[13], s, 7);
    rd_floats(mem_read32(c->r[12]) + 24u, t, 9);
    g_q.far = trifar_far(s, t);
    g_q.cls = trifar_class(t);
    const int was = g_q.skip;
    g_q.skip = g_q.idx < g_q.until;
    if (was && !g_q.skip) { /* the loop goes on here in both runs */
        u32 v[14];
        live_regs(v);
        if (memcmp(v, g_q.live, sizeof v) || memcmp(c->xf, g_q.xf, sizeof g_q.xf) || c->fr[12] != g_q.fr12) {
            g_s.bad_live++;
            SAY("a live register differs at the head after a group\n");
        }
        if (c->r[12] != g_q.r12 || mem_read32(g_q.fp + TRIFAR_LEFT) != g_q.left) {
            g_s.bad_place++;
            SAY("the loop is at another candidate\n");
        }
    }
    const u32 left = mem_read32(g_q.fp + TRIFAR_LEFT);
    Row *w = &g_row[g_q.ln];
    g_s.cand++; w->cand++;
    g_s.last += left <= 1;
    g_s.far1 += g_q.far == 1;
    g_s.far2 += g_q.far == 2;
    w->far += g_q.far != 0;
    g_s.zero += trifar_l1(s[4], s[5], s[6]) == 0.0f;
    g_s.two_sided += (mem_read32(mem_read32(c->r[12]) + 60u) & 0x00800000u) != 0;
}

/* the loop's matrix push: the look-ahead */
static void push(void) {
    const Sh4 *c = &g_cpu;
    if (g_q.skip) return;
    u32 fr12 = 0;
    const s32 anew = trifar_count_anew(c, &fr12), n = trifar_count(c, &g_q.fr12);
    if (n != anew || (n && fr12 != g_q.fr12)) {
        g_s.bad_kept++;
        SAY("the look-ahead steps over %d, with nothing kept %d\n", (int)n, (int)anew);
    }
    if (n && g_q.idx && g_q.idx == g_q.until) { g_s.bad_again++; SAY("the look-ahead goes on at the candidate it stopped at\n"); }
    if (!n) {
        g_row[g_q.ln].run++;
        g_s.held += g_q.far && mem_read32(g_q.fp + TRIFAR_LEFT) > 1;
        return;
    }
    g_s.groups++;
    g_s.skip += (u32)n;
    g_row[g_q.ln].skip += (u32)n;
    g_q.until = g_q.idx + n;
    g_q.skip = 1;
    live_regs(g_q.live);
    memcpy(g_q.xf, c->xf, sizeof g_q.xf);
    g_q.r12 = c->r[12] + 4u * (u32)n;
    g_q.left = mem_read32(g_q.fp + TRIFAR_LEFT) - (u32)n;
}

static void shadow_hook(u32 pc, int ctx) {
    if (!g_q.on && (pc & 0x1FFFFFFFu) == (HEAD0 & 0x1FFFFFFFu)) query_begin();
    if (g_q.on) {
        const u16 op = mem_fetch16(pc);
        const u32 v = g_cpu.vbr;
        if (pc == v + 0x600u || pc == v + 0x100u || pc == v + 0x400u) { g_q.depth++; g_q.irq = 1; }
        if (g_q.depth) { g_q.npend = 0; if (op == 0x002B) g_q.depth--; }
        else {
            for (int i = 0; i < g_q.npend; i++) /* the last instruction's stores: both runs hold them now */
                for (u32 a = g_q.pend[i][0]; a < g_q.pend[i][0] + g_q.pend[i][1]; a++) {
                    Word *w = word_at(a & ~3u, 0);
                    if (w) w->v[a & 3] = *MEM_RAM_PTR(a);
                }
            g_q.npend = 0;
            if (pc == TRIFAR_END || g_cpu.r[15] > g_q.fp) query_end();
            else {
                if (pc == HEAD0) { head(); g_q.at0 = 1; }
                else if (pc == TRIFAR_HEAD) { if (g_q.at0) g_q.at0 = 0; else head(); }
                else if (pc == TRIFAR_PUSH && g_cpu.pr == TRIFAR_PUSH_RET) push();
                else if (pc == TRIFAR_HIT) {
                    g_q.hit = 1;
                    g_qhits++;
                    g_s.hit++;
                    g_s.drawn += *MEM_RAM_PTR(DEBUG_DRAW) < 0x80u;
                    g_row[g_q.ln].hit++;
                    if (g_q.far || g_q.skip) {
                        g_s.bad_hit++;
                        SAY("a refused candidate is hit (%s; level %u act %u)\n", g_q.far == 1 ? "plane" : g_q.far ? "edge" : "stepped over",
                            (unsigned)(g_row[g_q.ln].key >> 16), (unsigned)(g_row[g_q.ln].key >> 8 & 0xFFu));
                    }
                }
                g_s.insn++;
                g_row[g_q.ln].insn++;
                if (g_q.skip) { g_s.saved++; g_row[g_q.ln].saved++; }
                access_step(pc, op, 0);
                if (delayed(op)) access_step(pc + 2, mem_fetch16(pc + 2), 1);
            }
        }
    }
    if (g_prev) g_prev(pc, ctx);
}

void tri_shadow_open(void) {
    tri_env();
    if (g_recomp_enabled) { g_recomp_enabled = 0; printf("tri shadow: runs the interpreter (recompiler off)\n"); }
    g_prev = g_interp_hook;
    g_interp_hook = shadow_hook;
}

long tri_shadow_report(void) {
#define U(x) ((unsigned long long)(x))
    printf("tri shadow: %llu queries, %llu candidates (%llu last), %llu hits, refused %llu (%llu by the plane, %llu by an"
           " edge), stepped over %llu in %llu groups, held back by a rule %llu, without motion %llu\n", U(g_s.q), U(g_s.cand),
           U(g_s.last), U(g_s.hit), U(g_s.far1 + g_s.far2), U(g_s.far1), U(g_s.far2), U(g_s.skip), U(g_s.groups),
           U(g_s.held), U(g_s.zero));
    if (g_s.drawn) printf("tri shadow: %llu hits with the debug drawing on\n", U(g_s.drawn));
    printf("tri shadow: two-sided %llu, longest list %u, lists of 16 or more %llu, most hits %u, instructions in the loop %llu, of them of"
           " stepped-over candidates %llu; look-ahead: %llu distance tests, %llu classes\n", U(g_s.two_sided), g_s.max_list, U(g_s.many),
           g_s.max_hits, U(g_s.insn), U(g_s.saved), U(g_trifar_note[0]), U(g_trifar_note[1]));
    for (u32 i = 0; i < g_nrow; i++) {
        const Row *w = &g_row[i];
        printf("tri shadow row level %u act %u char %u: queries %llu candidates %llu hits %llu refused %llu stepped %llu run"
               " %llu insns %llu saved %llu\n", (unsigned)(w->key >> 16), (unsigned)(w->key >> 8 & 0xFFu), (unsigned)(w->key & 0xFFu),
               U(w->q), U(w->cand), U(w->hit), U(w->far), U(w->skip), U(w->run), U(w->insn), U(w->saved));
    }
    /* what each class of candidate stores around the frame: every word by all or none, except a hit's */
    for (u32 i = 0; i < OFF_N; i++) {
        int part = 0, all = 1, none = 1;
        for (int k = 0; k < NCLS; k++) {
            if (!g_ncls[k]) continue;
            part |= g_off[k][i] && g_off[k][i] != g_ncls[k];
            all &= g_off[k][i] == g_ncls[k];
            none &= !g_off[k][i];
        }
        if (all || none) continue;
        printf("tri shadow word r15%+d%s:", (int)(4 * i) - (int)OFF_LO, part ? " NOT BY CLASS" : "");
        for (int k = 0; k <= NCLS; k++)
            if (g_ncls[k]) printf(" %d:%llu/%llu", k, U(g_off[k][i]), U(g_ncls[k]));
        printf("\n");
        g_s.bad_class += (u64)part;
    }
    for (u32 i = 0; i < OFF_N; i++)
        if (g_leftoff[i]) printf("tri shadow left r15%+d: %llu\n", (int)(4 * i) - (int)OFF_LO, U(g_leftoff[i]));
    if (g_left_other) printf("tri shadow left elsewhere: %llu\n", U(g_left_other));
    const u64 bad = g_s.bad_hit + g_s.bad_left + g_s.bad_read + g_s.bad_live + g_s.bad_place + g_s.bad_again + g_s.bad_class + g_s.bad_last +
                    g_s.bad_kept;
    printf("tri shadow: %llu mismatches: refused and hit %llu, words left %llu (in %llu queries), read %llu, live registers"
           " %llu, place %llu, again %llu, class %llu, last %llu, kept %llu; %llu queries with an interrupt inside checked for hits only\n",
           U(bad), U(g_s.bad_hit), U(g_s.bad_left), U(g_s.bad_left_q), U(g_s.bad_read), U(g_s.bad_live), U(g_s.bad_place),
           U(g_s.bad_again), U(g_s.bad_class), U(g_s.bad_last), U(g_s.bad_kept), U(g_s.irq_q));
#undef U
    fflush(stdout);
    return (long)bad;
}

/* ==== the forged test =============================================================================================== */

#define FZ_AREA 0x8CF00000u
#define FZ_SIZE 0x20000u
#define FZ_NODE FZ_AREA               /* the query's list node: +0 next, +8 key, +28 the list, +36 its length */
#define FZ_KEY 0x8CF000F0u
#define FZ_SPHERE (FZ_AREA + 0x100u)
#define FZ_LIST (FZ_AREA + 0x200u)
#define FZ_REC (FZ_AREA + 0x1000u)    /* triangle records of 64 bytes */
#define FZ_SP (FZ_AREA + 0x10000u)    /* r15 at the entry */
#define FZ_JUNK 0x400u                /* bytes under it filled with junk before a query */
#define FZ_MX (FZ_AREA + 0x18000u)    /* the matrix stack */
#define FZ_PR (FZ_AREA + 0x1FFF0u)    /* where the routine returns: not run */
#define FZ_MAX 48
#define LIST_HEAD 0x8C02D548u         /* the lists' first node */

static void w32(u32 a, u32 v) { memcpy(MEM_RAM_PTR(a), &v, 4); }
static void wf(u32 a, f32 f) { memcpy(MEM_RAM_PTR(a), &f, 4); }

/* The routine from its entry to its return; ahead: with the look-ahead, as the fast engine's push does it. 0: it did not
 * return. */
static u64 g_fz_insns[2], g_fz_kept;
static int fz_run(Sh4 *c, int ahead) {
    for (long n = 0; n < 4000000; n++) {
        if (c->pc == FZ_PR) { g_fz_insns[ahead] += (u64)n; return 1; }
        if (ahead && c->pc == TRIFAR_PUSH && c->pr == TRIFAR_PUSH_RET) {
            const u32 was = g_trifar_skipped, plain = c->fr[12];
            u32 fr12 = 0;
            const s32 anew = trifar_count_anew(c, &fr12);
            const int go = trifar_step(c);
            /* an answer that what is kept has changed (the planted fault 6 leaves the register as it was) */
            g_fz_kept += (s32)(g_trifar_skipped - was) != anew || (go && c->fr[12] != (TRIFAR_PLANT(6) ? plain : fr12));
            if (go) { c->pc = TRIFAR_HEAD; continue; }
        }
        sh4_step1_body(c);
    }
    return 0;
}
static void fz_cpu(Sh4 *c, const Sh4 *base) {
    memcpy(c, base, sizeof *c);
    c->pc = TRIFAR_LO;
    c->pr = FZ_PR;
    c->r[4] = FZ_SPHERE;
    c->r[5] = FZ_KEY;
    c->r[15] = FZ_SP;
    c->slice_left = 0x7FFFFFFF;
}
static void fz_query(const f32 *s, u32 n) {
    for (int i = 0; i < 7; i++) wf(FZ_SPHERE + 4u * (u32)i, s[i]);
    w32(FZ_NODE, 0);
    w32(FZ_NODE + 8, FZ_KEY);
    w32(FZ_NODE + 28, FZ_LIST);
    w32(FZ_NODE + 36, n);
}
static void fz_record(u32 i, const f32 *t) {
    const u32 a = FZ_REC + 64u * i;
    for (u32 k = 0; k < 6; k++) wf(a + 4u * k, (f32)us());      /* what a hit copies out */
    for (u32 k = 0; k < 9; k++) wf(a + 24u + 4u * k, t[k]);
    w32(a + 60u, rnd() % 3u ? 0u : 0x00800000u);                /* the two-sided flag */
    w32(FZ_LIST + 4u * i, a);
}

static long fz_singles(long n, const Sh4 *base) {
    static u64 cases[3], hits, bad, inside, near_[2][12], odd, endless;
    double worst[2] = {-1e30, -1e30};
    long said = 0;
    for (long i = 0; i < n; i++) {
        f32 t[9], s[7];
        const u32 z = rnd() % 16u;
        const double size = z == 0 ? ulog(1e-3, 0.5) : z == 1 ? ulog(1000, 20000) : ulog(0.5, 2000);
        const double r = rnd() % 8u ? ulog(0.5, 40) : ulog(0.01, 2000);
        if (rnd() % 8u == 0) forge_needle(s, t);
        else {
            forge_tri(t, size);
            forge_sphere(s, t, r);
        }
        const int special = rnd() % 64u == 0;
        if (special) {
            odd++;
            switch (rnd() % 5u) {
            case 0: SPECIAL(t[rnd() % 9u]); break;
            case 1: SPECIAL(s[rnd() % 7u]); break;
            case 2: memcpy(t + 3, t, 12); break;                 /* no area */
            case 3: s[4] = s[5] = s[6] = 0.0f; break;            /* no motion */
            default: s[0] = rnd() & 1u ? 0.0f : -s[0]; break;    /* no radius */
            }
        }
        fz_query(s, 1);
        fz_record(0, t);
        const int far = trifar_far(s, t);
        Sh4 c;
        fz_cpu(&c, base);
        const int done = fz_run(&c, 0);
        if (!done && !far) { endless++; continue; } /* the game's own steps do not end (an endless motion) */
        const u32 hit = done ? mem_read32(TRIFAR_HITS) : 1u;
        cases[far]++;
        hits += hit != 0;
        double used[2];
        margins_used(s, t, &used[0], &used[1]);
        const double most = fmax(used[0], used[1]);
        inside += most > 0.0 && most <= 1.0;
        if (!special)
            for (int k = 0; k < 2; k++) {
                if (!hit) continue;
                if (used[k] > worst[k]) worst[k] = used[k];
                near_[k][used[k] <= 0 ? 0 : used[k] >= 1 ? 11 : 1 + (int)(used[k] * 10)]++;
            }
        const int close = hit && !special && most > 0.5;
        if ((far && hit) || !done || close) {
            bad++;
            if (said++ < 12)
                printf("tri fuzz MISMATCH %s: verdict %d, sphere r %.9g at (%.9g %.9g %.9g) by (%.9g %.9g %.9g), triangle (%.9g %.9g %.9g)"
                       " (%.9g %.9g %.9g) (%.9g %.9g %.9g)\n", !done ? "did not return" : far ? "refused and hit" :
                       "a hit uses more than half of a margin", far, s[0], s[1], s[2], s[3], s[4],
                       s[5], s[6], t[0], t[1], t[2], t[3], t[4], t[5], t[6], t[7], t[8]);
        }
    }
#define U(x) ((unsigned long long)(x))
    printf("tri fuzz singles: %ld cases, refused %llu by the plane and %llu by an edge, not refused %llu; hits %llu; within a margin"
           " %llu; odd ones %llu (%llu for which the game's loop does not end)\n", n, U(cases[1]), U(cases[2]), U(cases[0]), U(hits),
           U(inside), U(odd), U(endless));
    for (int k = 0; k < 2; k++) {
        printf("tri fuzz hits by the part of the %s margin they use (none, tenths, all):", k ? "edge" : "plane");
        for (int i = 0; i < 12; i++) printf(" %llu", U(near_[k][i]));
        printf("; the most %.4f\n", worst[k]);
    }
    printf("tri fuzz singles: %llu mismatches\n", U(bad));
    return (long)bad;
}

static long fz_queries(long n, const Sh4 *base) {
    static u8 before[FZ_SIZE], after[FZ_SIZE], *ram0, *ram1;
    static const struct { u32 a, n; } k_out[] = {{0x8C73E300u, 0xE00u}, {0x8C7AC000u, 0x100u}, {0x8C88F500u, 0x100u}};
    static u8 out0[3][0x1000], out1[3][0x1000];
    u64 skipped = 0, run = 0, hits = 0, full = 0, sixteen = 0, bad = 0, dead = 0, whole = 0, deadr[23] = {0}, looks[2] = {0}, cands = 0;
    long said = 0;
    f32 s[7] = {0};
    ram0 = malloc(RAM_SIZE);
    ram1 = malloc(RAM_SIZE);
    if (!ram0 || !ram1) { printf("tri fuzz: out of memory\n"); return 1; }
    for (long i = 0; i < n; i++) {
        f32 t[9];
        const u32 lk = rnd() % 8u, cnt = lk < 5 ? 1u + rnd() % 8u : lk < 7 ? 1u + rnd() % 20u : 14u + rnd() % (FZ_MAX - 14u);
        const u32 hot = lk == 7 ? 5u + rnd() % 90u : rnd() % 6u == 0 ? 85u : rnd() % 30u; /* of a hundred: at the sphere */
        const int same = i && rnd() % 8u == 0;               /* the last query's sphere, on another list */
        const double r = same ? s[0] : ulog(0.5, 40);
        const int flat = rnd() % 3u == 0;                    /* lists of floors: no candidate leaves the deep words */
        const int level = rnd() % 8u == 0;                   /* walls in one plane with the centre: on which side is not sure */
        forge_tri(t, ulog(1, 500));
        if (!same) forge_sphere(s, t, r);
        const V3 c0 = v3(s[1], s[2], s[3]);
        for (u32 k = 0; k < cnt; k++) {
            if (k || rnd() % 2u) {
                forge_near(t, c0, r, hot, flat);
                if (level && rnd() % 8u) for (int j = 0; j < 3; j++) t[3 * j] = s[1];
                if (rnd() % 400u == 0) SPECIAL(t[rnd() % 9u]);
            }
            fz_record(k, t);
        }
        if (rnd() % 50u == 0) s[4] = s[5] = s[6] = 0.0f;
        if (rnd() % 400u == 0) SPECIAL(s[rnd() % 4u]);
        fz_query(s, cnt);
        for (u32 a = FZ_SP - FZ_JUNK; a < FZ_SP; a += 4) w32(a, rnd());
        static const u32 k_err[3] = {0u, 0x44Cu, TRIFAR_ERRNO_NAN};
        w32(TRIFAR_ERRNO_WORD, k_err[rnd() % 8u < 6 ? 2 : rnd() % 3u]);
        const u32 max = mem_read32(0x8C88F5D8u), dk = rnd() % 40u;
        w32(0x8C88F5DCu, dk == 0 ? max : dk == 1 ? 0u : dk == 2 ? max - 1u : 1u + rnd() % 20u);
        w32(0x8C88F538u, FZ_MX);
        memcpy(before, MEM_RAM_PTR(FZ_AREA), FZ_SIZE);
        for (int k = 0; k < 3; k++) memcpy(out0[k], MEM_RAM_PTR(k_out[k].a), k_out[k].n);
        const int all = i % 2048 == 0;
        if (all) memcpy(ram0, g_ram, RAM_SIZE);
        Sh4 a, b;
        fz_cpu(&a, base);
        const int da = fz_run(&a, 0);
        memcpy(after, MEM_RAM_PTR(FZ_AREA), FZ_SIZE);
        for (int k = 0; k < 3; k++) memcpy(out1[k], MEM_RAM_PTR(k_out[k].a), k_out[k].n);
        if (all) { memcpy(ram1, g_ram, RAM_SIZE); memcpy(g_ram, ram0, RAM_SIZE); whole++; }
        memcpy(MEM_RAM_PTR(FZ_AREA), before, FZ_SIZE);
        for (int k = 0; k < 3; k++) memcpy(MEM_RAM_PTR(k_out[k].a), out0[k], k_out[k].n);
        const u32 s0 = g_trifar_skipped, r0 = g_trifar_run;
        const u64 n0[2] = {g_trifar_note[0], g_trifar_note[1]}, k0 = g_fz_kept;
        fz_cpu(&b, base);
        const int db = fz_run(&b, 1);
        const u64 look[2] = {g_trifar_note[0] - n0[0], g_trifar_note[1] - n0[1]};
        for (int k = 0; k < 2; k++) looks[k] += look[k];
        cands += cnt;
        skipped += g_trifar_skipped - s0;
        run += g_trifar_run - r0;
        u32 hn;
        memcpy(&hn, out1[0] + (TRIFAR_HITS - k_out[0].a), 4);
        hits += hn;
        sixteen += hn >= 16;
        full += da && db;
        const char *what = NULL;
        if (!da || !db) what = "did not return";
        else if (memcmp(after, MEM_RAM_PTR(FZ_AREA), FZ_SIZE)) what = "the stack or the matrix stack differs";
        else if (memcmp(out1[0], MEM_RAM_PTR(k_out[0].a), k_out[0].n)) what = "the results differ";
        else if (memcmp(out1[1], MEM_RAM_PTR(k_out[1].a), k_out[1].n)) what = "the error word differs";
        else if (memcmp(out1[2], MEM_RAM_PTR(k_out[2].a), k_out[2].n)) what = "the matrix stack's words differ";
        else if (all && memcmp(ram1, g_ram, RAM_SIZE)) what = "main RAM differs";
        else if (memcmp(&a.r[8], &b.r[8], 32) || memcmp(&a.fr[12], &b.fr[12], 16) || memcmp(a.xf, b.xf, 64) || a.r[0] != b.r[0] ||
                 a.gbr != b.gbr || a.fpscr != b.fpscr || a.pr != b.pr || (a.sr ^ b.sr) & ~1u)
            what = "a register the caller keeps differs";
        else if (g_fz_kept != k0) what = "an answer depends on what was kept";
        else if (look[0] > 2u * cnt || look[1] > 2u * cnt) what = "its list was looked through more than twice";
        if (what) {
            bad++;
            if (said++ < 12) {
                printf("tri fuzz MISMATCH query of %u (%u hits): %s", cnt, hn, what);
                int shown = 0;
                for (u32 o = 0; o < FZ_SIZE && shown < 12; o += 4) {
                    u32 x;
                    memcpy(&x, after + o, 4);
                    if (x == mem_read32(FZ_AREA + o)) continue;
                    printf("%s r15%+d %08X/%08X", shown++ ? "," : ", at", (int)(FZ_AREA + o - (FZ_SP - 48u - TRIFAR_FRAME)), (unsigned)x,
                           (unsigned)mem_read32(FZ_AREA + o));
                }
                printf("; classes");
                for (u32 k = 0; k < cnt; k++) {
                    rd_floats(FZ_REC + 64u * k + 24u, t, 9);
                    printf(" %d%s", trifar_class(t), trifar_far(s, t) ? "" : "*");
                }
                printf("\n");
            }
        } else {
            u32 d = 0;
            for (int k = 0; k < 8; k++) d |= (u32)(a.r[k] != b.r[k]) << k;
            for (int k = 0; k < 12; k++) d |= (u32)(a.fr[k] != b.fr[k]) << (8 + k);
            d |= (u32)(a.macl != b.macl || a.mach != b.mach) << 20 | (u32)(a.fpul != b.fpul) << 21 | ((a.sr ^ b.sr) & 1u) << 22;
            dead += d != 0;
            for (int k = 0; k < 23; k++) deadr[k] += (d >> k) & 1u;
        }
    }
    free(ram0);
    free(ram1);
    printf("tri fuzz queries: %ld, with %llu hits (%llu queries with 16), %llu candidates stepped over, %llu run; whole RAM compared in %llu;"
           " a register nobody keeps differs in %llu; instructions %llu without, %llu with the look-ahead; its looks at a candidate: %.2f"
           " distance tests, %.2f classes\n", n, U(hits), U(sixteen), U(skipped), U(run), U(whole), U(dead), U(g_fz_insns[0]),
           U(g_fz_insns[1]), (double)looks[0] / (double)cands, (double)looks[1] / (double)cands);
    if (dead) {
        printf("tri fuzz queries: such registers (r0-r7, fr0-fr11, mac, fpul, T):");
        for (int k = 0; k < 23; k++) printf("%s%llu", k == 8 || k == 20 ? "; " : " ", U(deadr[k]));
        printf("\n");
    }
    printf("tri fuzz queries: %llu mismatches\n", U(bad + ((u64)n - full)));
#undef U
    return (long)bad;
}

/* a guest store into the routine, into a function it calls or into their constants */
static long fz_guard(void) {
    static const u32 k_at[] = {TRIFAR_LO, TRIFAR_PUSH, 0x8C10EEC4u, 0x8C16012Cu, 0x8C16017Cu, 0x8C1602C4u, 0x8C1602F0u};
    long bad = 0;
    for (unsigned i = 0; i < sizeof k_at / sizeof k_at[0]; i++) {
        const u32 was = mem_read32(k_at[i]);
        mem_write32(k_at[i], was ^ 1u);
        const int blind = trifar_code_ok();
        mem_write32(k_at[i], was);
        if (!blind && trifar_code_ok()) continue;
        bad++;
        printf("tri fuzz MISMATCH the guard %s at %08X\n", blind ? "does not see a change" : "stays off after one", (unsigned)k_at[i]);
    }
    printf("tri fuzz guard: %u changes, %ld mismatches\n", (unsigned)(sizeof k_at / sizeof k_at[0]), bad);
    return bad;
}

long tri_fuzz(long n) {
    tri_env();
    g_trifar_on = 1;
    if (getenv("SA_TRIFAR_SEED")) g_rng = strtoull(getenv("SA_TRIFAR_SEED"), NULL, 0) * 2654435769ull | 1u;
    for (int i = 0; i < 16; i++) rnd();
    printf("tri fuzz: %ld single triangles, %ld queries, plant %d\n", n, n / 8, g_trifar_plant);
    if (!trifar_code_ok()) { printf("tri fuzz: the routine's code is not the one the look-ahead knows\n"); return 1; }
    u8 *keep = malloc(RAM_SIZE);
    if (!keep) { printf("tri fuzz: out of memory\n"); return 1; }
    memcpy(keep, g_ram, RAM_SIZE);
    Sh4 base;
    memcpy(&base, &g_cpu, sizeof base);
    base.irq_dirty = 1;
    base.stop = 0;
    base.fpscr &= ~(FPSCR_PR | FPSCR_SZ);
    sh4_fpu_host_end((int)(base.fpscr & 1u));
    printf("tri fuzz: FPSCR %08X (rounds %s)\n", (unsigned)base.fpscr, base.fpscr & 1u ? "toward zero" : "to nearest");
    w32(LIST_HEAD, FZ_NODE);
    *MEM_RAM_PTR(DEBUG_DRAW) = 0xFFu;
    if (!(mem_read32(0x8C88F5DCu) - 1u < mem_read32(0x8C88F5D8u) - 1u)) w32(0x8C88F5DCu, 1);
    w32(0x8C88F538u, FZ_MX);
    long bad = fz_guard() + fz_singles(n, &base);
    g_fz_insns[0] = g_fz_insns[1] = 0;
    bad += fz_queries(n / 8, &base);
    sh4_fpu_host_end(0);
    memcpy(g_ram, keep, RAM_SIZE);
    free(keep);
    printf("tri fuzz: %ld mismatches\n", bad);
    fflush(stdout);
    return bad;
}

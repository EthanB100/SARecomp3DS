/* The glowing bands that the game draws as loose polygons, with less work: the switch, the natives and their lookup (trails.h has the
 * functions themselves). And, on the host only, their check against the interpreter. */
#pragma GCC diagnostic ignored "-Wunused-function" /* (routines.h has more than is needed here) */
#include "core/natives/trails.h"
#include "core/keymix.h"
#include "core/natives/ninja_native.h"
#include "core/recomp.h"

int g_trails = TRL_BUILT;

#ifndef __3DS__
/* SA_TRAILS=mask         what is answered (default TRL_BUILT; 0: nothing)
 * SA_TRAILS_CHECK=1      beside every answer the interpreter, which shares no line with it, runs as many instructions from the same
 *                        state on a copy of the CPU; the place, the whole CPU struct and the bytes that an answer writes must be equal, and
 *                        a call that is declined must have changed none. Every 256th time all of main RAM is compared too
 * SA_TRAILS_PLANT=k      a planted fault (trails.h TR_PLANT)
 * SA_TRAILS_STATS=1      (and any check) the "trails" lines at exit */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int g_tr_plant;
static int g_tr_check;
enum { TR_N_POLY, TR_N_TRIS, TR_N_OUTER, TR_N_INNER, TR_N_MODEL, TR_N };
static const char *const k_tr_name[TR_N] = {"polygon 8C63D354", "triangles 8C63D5AC", "outer step 8C0BFD40", "inner step 8C0C017E", "model 8C6214B4"};
static struct { u64 calls, answered, part, insns, checked, whole, bad; } g_tr_n[TR_N];
static u32 g_tr_said;

static void tr_report(void) {
    printf("trails: mask %d (built %d), check %d\n", g_trails, TRL_BUILT, g_tr_check);
    for (int i = 0; i < TR_N; i++)
        printf("trails: %s: calls %llu, answered %llu (%llu in part), instructions %llu; checked %llu (%llu with all memory), %llu mismatches\n",
               k_tr_name[i], (unsigned long long)g_tr_n[i].calls, (unsigned long long)g_tr_n[i].answered, (unsigned long long)g_tr_n[i].part,
               (unsigned long long)g_tr_n[i].insns, (unsigned long long)g_tr_n[i].checked, (unsigned long long)g_tr_n[i].whole,
               (unsigned long long)g_tr_n[i].bad);
    fflush(stdout);
}
static void tr_env(void) {
    static int done;
    if (done) return;
    done = 1;
    const char *m = getenv("SA_TRAILS"), *k = getenv("SA_TRAILS_CHECK"), *p = getenv("SA_TRAILS_PLANT"), *v = getenv("SA_TRAILS_STATS");
    if (m) g_trails = (int)strtol(m, NULL, 0) & TRL_BUILT;
    g_tr_check = k ? atoi(k) : 0;
    g_tr_plant = p ? atoi(p) : 0;
    if (g_tr_check || (v && strcmp(v, "0"))) atexit(tr_report);
}

/* what the answer being checked can write */
#define TR_SPANS 11
static Sh4 g_tr_c0;
static struct { u8 *p; u32 n; u8 was[0x30000], is[0x30000]; } g_tr_sp[TR_SPANS];
static u32 g_tr_spans;
static u8 *g_tr_was, *g_tr_is;          /* all of main RAM, every 256th time */
static int g_tr_all;
static u32 g_tr_points;                 /* a model's points: the words that a call given up late may have written, as the game will */
static u64 g_tr_asked;

static void tr_span(u32 o, u32 n) {
    if (o >= RAM_SIZE || !n) return;
    if (n > RAM_SIZE - o) n = RAM_SIZE - o;
    if (n > sizeof g_tr_sp[0].was) n = sizeof g_tr_sp[0].was;
    g_tr_sp[g_tr_spans].p = g_ram_arr + o;
    g_tr_sp[g_tr_spans++].n = n;
}
static u32 tr_word(u32 a) { u32 v; memcpy(&v, g_ram_arr + (a & (RAM_SIZE - 4u)), 4); return v; }
static void tr_before(int i, const Sh4 *c) {
    const u32 so = c->r[15] & (RAM_SIZE - 1u), sent = i == TR_N_TRIS && c->r[5] < 2048u ? 64u + 128u * c->r[5] : i == TR_N_MODEL ? 0x10000u : 0x800u;
    g_tr_all = (g_tr_asked++ & 255u) == 0;
    g_tr_c0 = *c;
    g_tr_spans = 0;
    tr_span(so - 0x8C0u, 0x8C0u);
    tr_span(TR_LIB_LO + 0x500u, 0x1600u);
    tr_span(0x8A31C0u, 0x180u);
    tr_span(tr_word(0x8A3300u) & (RAM_SIZE - 1u), sent);
    tr_span(tr_word(0x8A3308u) & (RAM_SIZE - 1u), sent);
    if (i == TR_N_MODEL) {
        g_tr_points = g_tr_spans;
        tr_span(PM_AT - 0x8C000000u, 32u * PM_POINTS);
        tr_span(PM_COL - 0x8C000000u, 0x60u);
    } else if (i >= TR_N_OUTER) {
        tr_span(0x7A2200u, 0xA0u);
        tr_span(0x67BF40u, 0x60u);
        tr_span(tr_word(c->r[4] + 32u) & (RAM_SIZE - 1u), 64u);
    }
    g_tr_sp[g_tr_spans].p = (u8 *)g_sq; g_tr_sp[g_tr_spans++].n = sizeof g_sq;
    g_tr_sp[g_tr_spans].p = (u8 *)&g_p4[0][14]; g_tr_sp[g_tr_spans++].n = 8u;
    for (u32 k = 0; k < g_tr_spans; k++) memcpy(g_tr_sp[k].was, g_tr_sp[k].p, g_tr_sp[k].n);
    if (g_tr_all) {
        if (!g_tr_was) { g_tr_was = malloc(RAM_SIZE); g_tr_is = malloc(RAM_SIZE); }
        if (!g_tr_was || !g_tr_is) { printf("trails: no memory for the check\n"); exit(2); }
        memcpy(g_tr_was, g_ram_arr, RAM_SIZE);
    }
}
static void tr_differ(int i, const char *what, u32 at, u32 is, u32 want) {
    g_tr_n[i].bad++;
    if (++g_tr_said <= 40) printf("trails: MISMATCH %s, check %llu: %s+%X is %08X, not %08X\n", k_tr_name[i],
                                  (unsigned long long)g_tr_n[i].checked, what, at, is, want);
}
/* the bytes at the spans' places against what is kept (was: before the answer) */
static int tr_bytes(int i, int was) {
    for (u32 k = 0; k < g_tr_spans; k++) {
        const u8 *const want = was ? g_tr_sp[k].was : g_tr_sp[k].is;
        if (!memcmp(g_tr_sp[k].p, want, g_tr_sp[k].n)) continue;
        if (was && i == TR_N_MODEL && (k == g_tr_points || k == 4u)) continue;  /* (and the list's: the same) */
        u32 o = 0, x, y;
        while (!memcmp(g_tr_sp[k].p + o, want + o, 4)) o += 4;
        memcpy(&x, g_tr_sp[k].p + o, 4); memcpy(&y, want + o, 4);
        if (was) tr_differ(i, "declined, but bytes", k << 20 | o, x, y);
        else tr_differ(i, "bytes", k << 20 | o, y, x);
        return 0;
    }
    return 1;
}
static void tr_after(int i, const Sh4 *c, s32 n, u32 pc) {
    g_tr_n[i].checked++;
    if (!n) {
        Sh4 t = *c;
        t.pc = g_tr_c0.pc;
        if (memcmp(&t, &g_tr_c0, sizeof t)) tr_differ(i, "declined, but cpu", 0, 0, 0);
        else (void)tr_bytes(i, 1);
        return;
    }
    for (u32 k = 0; k < g_tr_spans; k++) memcpy(g_tr_sp[k].is, g_tr_sp[k].p, g_tr_sp[k].n);      /* (spans may overlap) */
    if (g_tr_all) memcpy(g_tr_is, g_ram_arr, RAM_SIZE);
    for (u32 k = 0; k < g_tr_spans; k++) memcpy(g_tr_sp[k].p, g_tr_sp[k].was, g_tr_sp[k].n);
    if (g_tr_all) memcpy(g_ram_arr, g_tr_was, RAM_SIZE);
    Sh4 t = g_tr_c0;
    t.pc = i == TR_N_POLY ? TR_POLY_PC : i == TR_N_TRIS ? TR_TRIS_PC : i == TR_N_OUTER ? TR_OUTER_PC : i == TR_N_INNER ? TR_INNER_PC : PM_PC;
    t.slice_left = 0x3FFFFFFF;
    const u32 stores = g_cpu.mem_stores;
    while (0x3FFFFFFF - t.slice_left < n && !t.stop) sh4_step1_body(&t);
    t.mem_stores += g_cpu.mem_stores - stores;          /* a store queue's words are counted on the game's own CPU (mem_sq_flush) */
    g_cpu.mem_stores = stores;
    int ok = 1;
    if (t.pc != pc || 0x3FFFFFFF - t.slice_left != n) { tr_differ(i, "place, after", (u32)n, pc, t.pc); ok = 0; }
    t.pc = c->pc; t.cur_pc = c->cur_pc; t.slice_left = c->slice_left; t.cycles = c->cycles;
    /* loops that store in every pass: whatever the idle detector holds, its next question starts it anew */
    t.idle_target = c->idle_target; t.idle_stores = c->idle_stores; t.idle_valid = c->idle_valid; t.idle_passes = c->idle_passes;
    memcpy(t.idle_snap, c->idle_snap, sizeof t.idle_snap);
    for (u32 o = 0; ok && o < sizeof t; o += 4) {
        u32 x, y;
        memcpy(&x, (const u8 *)c + o, 4); memcpy(&y, (const u8 *)&t + o, 4);
        if (x != y) { tr_differ(i, "cpu", o, x, y); ok = 0; }
    }
    if (ok) ok = tr_bytes(i, 0);
    if (g_tr_all) {
        g_tr_n[i].whole++;
        if (ok && memcmp(g_ram_arr, g_tr_is, RAM_SIZE)) tr_differ(i, "main RAM elsewhere", 0, 0, 0);
        memcpy(g_ram_arr, g_tr_is, RAM_SIZE);
    }
    for (u32 k = 0; k < g_tr_spans; k++) memcpy(g_tr_sp[k].p, g_tr_sp[k].is, g_tr_sp[k].n);
}
#define TR_BEFORE(i, c) do { if (UNLIKELY(g_tr_check)) tr_before((i), (c)); } while (0)
#define TR_AFTER(i, c, n, pc) do { \
    g_tr_n[i].calls++; \
    if (n) { g_tr_n[i].answered++; g_tr_n[i].insns += (u64)(n); g_tr_n[i].part += (pc) != (c)->pr; } \
    if (UNLIKELY(g_tr_check)) tr_after((i), (c), (n), (pc)); \
} while (0)
#else
#define TR_BEFORE(i, c) ((void)0)
#define TR_AFTER(i, c, n, pc) ((void)0)
#endif

#if KEYMIX_BUILT
/* In a mixed run (core/keymix.h) the natives stand there always and read the switch themselves. */
#define TR_ASK(c, bit) if (!(g_trails & (bit))) RECOMP_MUSTTAIL return keymix_behind(c)
#else
#define TR_ASK(c, bit) ((void)0)
#endif

/* Whole calls, back at pr, and steps, which may stop at one of the calls they make; what is declined runs on in the game's code. */
#define TR_GO(name, bit, i, call) static void name(Sh4 *restrict c) { \
    TR_ASK(c, bit); \
    const s32 left = c->slice_left; \
    u32 pc = c->pr; \
    TR_BEFORE(i, c); \
    const s32 n = (call); \
    TR_AFTER(i, c, n, pc); \
    if (UNLIKELY(!n)) { sh4_step1(c); return; } \
    c->pc = pc; \
    c->slice_left = left - n; \
    NATIVE_INSNS(c, n); \
    RECOMP_RET(c); \
}
TR_GO(tr_poly_go, TRL_CALLS, TR_N_POLY, tr_poly(c, left))
TR_GO(tr_tris_go, TRL_CALLS, TR_N_TRIS, tr_tris(c, left))
TR_GO(tr_outer_go, TRL_STEPS, TR_N_OUTER, tr_step(c, left, &pc, 0))
TR_GO(tr_inner_go, TRL_STEPS, TR_N_INNER, tr_step(c, left, &pc, 1))
TR_GO(tr_model_go, TRL_MODELS, TR_N_MODEL, pm_model(c, left))

/* ---- the lookup ---- */
typedef struct TrRange { u32 lo, bytes, hash; } TrRange;
static const TrRange k_tr_code[] = {
    {0x8C63D354u, 0x564u, 0xF33F54B1u}, /* the two calls */
    {0x8C638E0Cu, 0x018u, 0x25FB2EE0u}, /* a point by the matrix */
    {0x8C64F4FCu, 0x02Cu, 0x8AFDAE52u}, /* the far plane */
    {0x8C64F780u, 0x5CCu, 0xA1B538B6u}, /* the cut at the near one, the corners sent */
    {0x8C605CECu, 0x3F4u, 0xCB7ED0A8u}, /* the drawing context, the headers */
    {0x8C6068E4u, 0x19Cu, 0x8A4725F5u}, /* the list's place moved on, the begin */
#define TR_FOR_CALLS 6u
    {0x8C0BFD40u, 0x82Cu, 0x1F837A87u}, /* the two steps with their literal pools */
    {0x8C605568u, 0x114u, 0x99900723u}, /* the blending, a header built, a header copied (game_native.c has the same three) */
    {0x8C654DA0u, 0x7ACu, 0x70385383u},
    {0x8C655560u, 0x2C8u, 0x89D254A9u},
    {0x8C09190Cu, 0x0C6u, 0xB8344DD0u}, /* whether an object stays, its leaf, its literal pool (the same) */
    {0x8C09105Au, 0x02Eu, 0x9823BA7Au},
    {0x8C091A00u, 0x018u, 0xD6BC08F9u},
#define TR_FOR_STEPS 13u    /* and these for the models, beside the calls' */
    {PM_PC, 0x0BCu, 0x38C08CE9u}, /* a simple model: its doors with their literal pool, */
    {0x8C617B74u, 0x280u, 0xE72D755Fu}, /* the light turned, */
    {0x8C611384u, 0x2C8u, 0x7D88E0DBu}, /* the sphere, */
    {PM_LOOP_PC, 0x10Au, 0xDAA711ABu}, /* the points, */
    {0x8C6208E8u, 0x584u, 0x89AF1597u}, /* the sets, */
    {0x8C606B96u, 0x06Cu, 0x655B4E0Bu}, /* a header's flags, */
    {0x8C61FF24u, 0x17Cu, 0x65C2BF4Au}, /* which kind of strips, */
    {0x8C62030Au, 0x05Eu, 0x2F5E259Fu}, /* these ones' colour, */
    {0x8C6148F4u, 0x24Cu, 0xEF17F9C2u}, /* the strips */
};
#define TR_ALL (sizeof k_tr_code / sizeof k_tr_code[0])

int trails_lookup(u32 pc, RecompFront *fe) {
    static u32 epoch[TR_ALL];
    static u8 ok[TR_ALL];
    RecompFn fn;
    int bit = TRL_CALLS;
#ifndef __3DS__
    tr_env();
#endif
    if (pc == TR_POLY_PC) fn = tr_poly_go;
    else if (pc == TR_TRIS_PC) fn = tr_tris_go;
    else if (pc == TR_OUTER_PC) { fn = tr_outer_go; bit = TRL_STEPS; }
    else if (pc == TR_INNER_PC) { fn = tr_inner_go; bit = TRL_STEPS; }
    else if (pc == PM_PC) { fn = tr_model_go; bit = TRL_MODELS; }
    else return 0;
    if (!g_native_enabled) return 0;
    int on = g_trails;
#if KEYMIX_BUILT
    if (keymix_mask()) on = TRL_BUILT;
#endif
    if (!(on & bit)) return 0;
    for (u32 i = 0; i < (bit == TRL_MODELS ? TR_ALL : bit == TRL_STEPS ? TR_FOR_STEPS : TR_FOR_CALLS); i++)
        if (!(bit == TRL_MODELS && i - TR_FOR_CALLS < TR_FOR_STEPS - TR_FOR_CALLS) && !recomp_code_ok(k_tr_code[i].lo, k_tr_code[i].bytes, k_tr_code[i].hash, &epoch[i], &ok[i])) return 0;
    fe->n = 1;  /* the native checks the slice itself */
    fe->fn = fn;
    return 1;
}

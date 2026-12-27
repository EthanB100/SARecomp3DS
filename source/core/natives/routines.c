/* The switch of the small routines answered with less work (game_native.h g_routines; routines.h), in a file of its own as
 * walkcf.c is: a new global moves no other code. And, on the host only, their check against the interpreter. */
#include "core/natives/game_native.h"

int g_routines = RTN_BUILT;

#ifndef __3DS__
/* SA_ROUTINES=mask         the routines answered (default RTN_BUILT; 0: none)
 * SA_ROUTINES_CHECK=1      beside every answer the interpreter, which shares no line with it, runs the same instructions from the
 *                          same state on a copy of the CPU; the PC and slice handed over, the whole CPU struct and the bytes the
 *                          answer writes must be equal. Every 256th time all of main RAM, video memory and its written marks
 *                          are compared too, so that a byte written anywhere else would show
 * (the pass of rt_pairs as a whole, with the game's own code for the pairs that touch: platform/host/paircheck.c)
 * SA_GAME_NATIVE_STATS=1   (and any check) the "routine" lines at exit: calls, answers, their SH-4 instructions, compares */
#define RT_CHECK_ONLY
#include "core/natives/routines.h"
#include <stdio.h>
#include <stdlib.h>

int g_rt_check;
int g_rt_plant;              /* a planted fault, and who looks at rt_pairs' pass: platform/host/paircheck.c */
void (*g_rt_pass)(Sh4 *c);
static const char *const k_name[] = {   /* in the order of the bits */
    "joint search 8C056678",
    "path walk 8C089738",
    "objects coming near 8C09133E",
    "objects staying 8C09190C",
    "video copy 8C652480",
    "record scan 8C664A3C",
    "unpacker 8C04C5E0", "record search 8C64E6EE", "header 8C654DA0", "header copy 8C655560",
    "pairs 8C0342E0", "long line 8C032D98", "state item 8C605568", "sprite 8C63EEB4", "pieces 8C02907A",
    "lights 8C63AC54",
};
#define RT_NB (int)(sizeof k_name / sizeof k_name[0])
static struct { u64 calls, answered, insns, checked, whole, bad; } g_n[RT_NB];
static u64 g_printed;

static void rt_report(void) {
    printf("routines: mask %d (built %d), check %d\n", g_routines, RTN_BUILT, g_rt_check);
    for (int i = 0; i < RT_NB; i++)
        if (RTN_BUILT >> i & 1)
            printf("routine %s: calls %llu, answered %llu, instructions %llu;"
                   " checked %llu (%llu with all memory), %llu mismatches\n",
                   k_name[i], (unsigned long long)g_n[i].calls, (unsigned long long)g_n[i].answered,
                   (unsigned long long)g_n[i].insns, (unsigned long long)g_n[i].checked, (unsigned long long)g_n[i].whole,
                   (unsigned long long)g_n[i].bad);
    fflush(stdout);
}

void rt_env(void) {
    static int done;
    if (done) return;
    done = 1;
    const char *m = getenv("SA_ROUTINES"), *k = getenv("SA_ROUTINES_CHECK"), *v = getenv("SA_GAME_NATIVE_STATS");
    if (m) g_routines = (int)strtol(m, NULL, 0) & RTN_BUILT;
    g_rt_check = k ? atoi(k) : 0;
    if (g_rt_check || (v && strcmp(v, "0"))) atexit(rt_report);
}

static int rt_index(int bit) { return __builtin_ctz((unsigned)bit); }

void rt_note(int bit, u32 n) {
    const int i = rt_index(bit);
    g_n[i].calls++;
    if (n) { g_n[i].answered++; g_n[i].insns += n; }
}

/* the interpreter's side of the answer being checked */
static Sh4 g_ref;
static struct { RtSpan s; u8 *was, *want; u32 cap; } g_sp[3 + RT_SPANS]; /* the bytes compared: before the answer, the interpreter's */
static int g_nsp;                                             /* so many of them */
static int g_whole;                                           /* all memory this time: the first three, then the answer's own */

static void rt_grow(u8 **p, u32 n) {
    u8 *q = realloc(*p, n ? n : 1);
    if (!q) { printf("routines: no memory for the check\n"); exit(2); }
    *p = q;
}

void rt_ref(int bit, const Sh4 *c, u32 pc, s32 left, s32 cost, const RtSpan *spans, int n_spans) {
    g_whole = (g_n[rt_index(bit)].checked & 255) == 0;
    g_nsp = 0;
    if (g_whole) {
        g_sp[g_nsp++].s = RT_SPAN(g_ram_arr, RAM_SIZE + RAM_PAD);
        g_sp[g_nsp++].s = RT_SPAN(g_vram, VRAM_SIZE);
        g_sp[g_nsp++].s = RT_SPAN(g_vram_dirty, sizeof g_vram_dirty);
    }
    for (int i = 0; i < n_spans; i++) g_sp[g_nsp++].s = spans[i];
    for (int i = 0; i < g_nsp; i++) {
        const u32 n = g_sp[i].s.n;
        if (n > g_sp[i].cap) { rt_grow(&g_sp[i].was, n); rt_grow(&g_sp[i].want, n); g_sp[i].cap = n; }
        if (n) memcpy(g_sp[i].was, g_sp[i].s.p, n);
    }
    memcpy(&g_ref, c, sizeof g_ref);
    g_ref.pc = pc;
    g_ref.slice_left = left;
    const u32 stores = g_cpu.mem_stores;
    while (left - g_ref.slice_left < cost && g_ref.slice_left > 0 && !g_ref.stop) sh4_step1_body(&g_ref);
    g_ref.mem_stores += g_cpu.mem_stores - stores;  /* a store queue's words are counted on the game's own CPU (mem_sq_flush) */
    g_cpu.mem_stores = stores;
    for (int i = 0; i < g_nsp; i++)             /* all kept first: with all memory the answer's own bytes are there twice */
        if (g_sp[i].s.n) memcpy(g_sp[i].want, g_sp[i].s.p, g_sp[i].s.n);
    for (int i = 0; i < g_nsp; i++)
        if (g_sp[i].s.n) memcpy(g_sp[i].s.p, g_sp[i].was, g_sp[i].s.n);
}

static void rt_words_diff(const char *what, const u8 *x, const u8 *y, u32 n) {
    int k = 0;
    for (u32 o = 0; o + 4 <= n && k < 8; o += 4) {
        u32 p, q;
        memcpy(&p, x + o, 4);
        memcpy(&q, y + o, 4);
        if (p != q) { printf(" %s+%X %08X/%08X", what, (unsigned)o, (unsigned)p, (unsigned)q); k++; }
    }
}

/* whatever the idle detector holds, its next question starts it anew: stores came after its last one, or it counts one of the two
 * loops of the lights that may go round without a store (lights.h LT_IDLE) */
static int rt_idle_over(const Sh4 *c) {
    return c->idle_stores != c->mem_stores || c->idle_target == 0x8C63C8C6u || c->idle_target == 0x8C63AC02u;
}

void rt_cmp(int bit, const Sh4 *c, u32 pc, s32 left) {
    const int i = rt_index(bit);
    g_n[i].checked++;
    const u32 rpc = g_ref.pc;
    const s32 rleft = g_ref.slice_left;
    int bad = rpc != pc || rleft != left;
    g_ref.pc = c->pc;
    g_ref.cur_pc = c->cur_pc;
    g_ref.slice_left = c->slice_left;
    if (((bit == RTN_COPY || bit == RTN_PIECES) && c->idle_stores != c->mem_stores &&
         (g_ref.idle_stores != g_ref.mem_stores || (bit == RTN_COPY && g_ref.idle_target == 0x8C652480u))) ||
        (bit == RTN_LIGHTS && rt_idle_over(c) && rt_idle_over(&g_ref))) {
        /* a loop that stores in every pass, or stores behind the last branch back: whatever the idle detector holds, its next
         * question resets it (game_native.c, pieces.h) */
        g_ref.idle_target = c->idle_target;
        g_ref.idle_stores = c->idle_stores;
        g_ref.idle_valid = c->idle_valid;
        g_ref.idle_passes = c->idle_passes;
        memcpy(g_ref.idle_snap, c->idle_snap, sizeof g_ref.idle_snap);
    }
    bad |= memcmp(c, &g_ref, sizeof g_ref) != 0;
    int mem = 0;
    if (g_whole) g_n[i].whole++;
    for (int k = 0; k < g_nsp; k++) mem |= g_sp[k].s.n && memcmp(g_sp[k].s.p, g_sp[k].want, g_sp[k].s.n) != 0;
    if (!bad && !mem) return;
    g_n[i].bad++;
    if (++g_printed > 20) return;
    printf("routines MISMATCH %s: pc %08X/%08X left %d/%d;", k_name[i], (unsigned)pc, (unsigned)rpc, (int)left, (int)rleft);
    rt_words_diff("cpu", (const u8 *)c, (const u8 *)&g_ref, sizeof g_ref);
    for (int k = 0; k < g_nsp; k++)
        if (g_sp[k].s.n)
            rt_words_diff(g_whole && k < 3 ? k == 0 ? "ram" : k == 1 ? "vram" : "marks" : "bytes", g_sp[k].s.p, g_sp[k].want, g_sp[k].s.n);
    printf("\n");
}
#endif

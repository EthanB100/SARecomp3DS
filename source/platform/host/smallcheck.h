#pragma once
/* Host only, a part of game_native2.c: a small model drawn in one piece (core natives/smallmodel.h sm_run) beside the draw it
 * stands for (md_draw), for every model of a running game.
 *
 *   SA_SMALL_CHECK=N   every model that sm_run takes is drawn twice from the same state, first by it, then by md_draw with the
 *                      real stages, and all that they leave is compared: the whole CPU struct, the store queues, QACR0/1, the
 *                      places in main RAM that a model's draw writes, and with every N-th model all 16 MB. The game goes on
 *                      from md_draw's. A model that sm_run declines must have left the CPU as it
 *                      was (what it may have written, the transform writes again: the forged test).
 *   SA_SMALL_COUNT=1   only the count of models taken and of the reasons why others were not
 *   SA_SMALL_PLANT=k   planted fault k of tests/smallmodel_check.c: the check must find it
 *
 * The last lines: "small models: ..." and "small check: C compared (W with all of RAM), B wrong". */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_smc_on;
static u32 g_smc_every;
static u64 g_smc_calls, g_smc_taken, g_smc_cmp, g_smc_all, g_smc_bad, g_smc_e[3];

typedef struct { u32 lo, n; } SmcReg;
#define SMC_REGS 10u
#define SMC_LIST (32u * (SM_CORNERS + 4u))
#define SMC_ROOM (0x1000u + SMC_LIST)
typedef struct { Sh4 cpu; u32 sq[16], qa[2]; u8 ram[SMC_ROOM]; } SmcState;

static void smc_get(SmcState *s, const Sh4 *c, const SmcReg *g) {
    u8 *p = s->ram;
    s->cpu = *c;
    memcpy(s->sq, g_sq, sizeof s->sq);
    s->qa[0] = g_p4[0][14]; s->qa[1] = g_p4[0][15];
    for (u32 i = 0; i < SMC_REGS; p += g[i++].n) memcpy(p, g_ram_arr + g[i].lo, g[i].n);
}
static void smc_put(const SmcState *s, Sh4 *c, const SmcReg *g) {
    const u8 *p = s->ram;
    *c = s->cpu;
    memcpy(g_sq, s->sq, sizeof s->sq);
    g_p4[0][14] = s->qa[0]; g_p4[0][15] = s->qa[1];
    for (u32 i = 0; i < SMC_REGS; p += g[i++].n) memcpy(g_ram_arr + g[i].lo, p, g[i].n);
}
/* a: the form in one piece, b: the draw it stands for */
static int smc_same(const SmcState *a, const SmcState *b, const SmcReg *g, const char *what) {
    char t[160] = "";
    const u32 *x = (const u32 *)&a->cpu, *y = (const u32 *)&b->cpu;
    if (memcmp(x, y, sizeof a->cpu)) {
        u32 i = 0;
        while (x[i] == y[i]) i++;
        snprintf(t, sizeof t, "the CPU's word %u: %08X, %08X", i, x[i], y[i]);
    } else if (memcmp(a->sq, b->sq, sizeof a->sq)) snprintf(t, sizeof t, "the store queues");
    else if (a->qa[0] != b->qa[0] || a->qa[1] != b->qa[1]) snprintf(t, sizeof t, "QACR");
    else {
        u32 at = 0;
        for (u32 i = 0; i < SMC_REGS && !*t; at += g[i++].n)
            for (u32 k = 0; k < g[i].n && !*t; k += 4)
                if (memcmp(a->ram + at + k, b->ram + at + k, 4))
                    snprintf(t, sizeof t, "main RAM %06X: %08X, %08X", g[i].lo + k, *(const u32 *)(a->ram + at + k), *(const u32 *)(b->ram + at + k));
    }
    if (!*t) return 1;
    if (g_smc_bad++ < 20) printf("small check: model %llu (%s): %s\n", (unsigned long long)g_smc_calls, what, t);
    return 0;
}

static int smc_run(Sh4 *c, unsigned e, u32 n) {
    static SmcState was, one, two;
    static u8 *ram0, *ram1;
    g_smc_calls++;
    if (!g_smc_every) {
        const int k = sm_run(c, e, n);
        g_smc_taken += (u64)k;
        g_smc_e[e] += (u64)k;
        return k;
    }
    /* what a model's draw writes: the stack, the colours, the texture, the vertices, the two halves of the context, the polygon
     * parameter, gbr's words, the list */
    const u32 M = RAM_SIZE - 1u, P = DW_POLY;
    const u32 ctx = dw_r32(g_ram_arr + KX_PB), at = e ? dw_r32(g_ram_arr + P + 24) : dw_r32(g_ram_arr + (OP_OFF(ctx) & ~3u) +
                                                    (dw_r32(g_ram_arr + KX_FL) & 0x4000u ? 16u : 8u));
#define SMC_AT(a, n) {((a) & M & ~31u) <= RAM_SIZE - (n) ? ((a) & M & ~31u) : RAM_SIZE - (n), (n)}
    const SmcReg g[SMC_REGS] = {
        SMC_AT(c->r[15] - 0x40u, 0x60u), SMC_AT(SM_TABLE, 0x200u), SMC_AT(DW_TEX, 0x20u), SMC_AT(dw_r32(g_ram_arr + 0x88F58Cu), 0x400u),
        SMC_AT(dw_r32(g_ram_arr + KX_PA) + 0x80u, 0x40u), SMC_AT(ctx, 0x40u), SMC_AT(P - 0x20u, 0x80u), SMC_AT(DW_GBR, 0x120u),
        SMC_AT(at, SMC_LIST), SMC_AT(0x8C89FFE0u, 0x20u)};
#undef SMC_AT
    const int all = g_smc_calls % g_smc_every == 0;
    if (all) {
        if (!ram0) { ram0 = malloc(RAM_SIZE); ram1 = malloc(RAM_SIZE); }
        if (!ram0 || !ram1) { printf("small check: no memory\n"); exit(1); }
        memcpy(ram0, g_ram_arr, RAM_SIZE);
    }
    smc_get(&was, c, g);
    const int k = sm_run(c, e, n);
    if (!k) {                                               /* declined: the CPU as it was */
        if ((memcmp(c, &was.cpu, sizeof was.cpu) || memcmp(g_sq, was.sq, sizeof was.sq)) && g_smc_bad++ < 20)
            printf("small check: model %llu: declined, but the CPU's words have changed\n", (unsigned long long)g_smc_calls);
        return 0;
    }
    g_smc_taken++;
    g_smc_e[e]++;
    smc_get(&one, c, g);
    if (all) { memcpy(ram1, g_ram_arr, RAM_SIZE); memcpy(g_ram_arr, ram0, RAM_SIZE); }
    smc_put(&was, c, g);
    const int d = md_draw(c, e, 0, n);
    smc_get(&two, c, g);
    g_smc_cmp++;
    const int good = d ? smc_same(&one, &two, g, e ? e == 1 ? "entry 1" : "entry 2" : "entry 0") : 0;
    if (!d && g_smc_bad++ < 20) printf("small check: model %llu: the general draw left on its way\n", (unsigned long long)g_smc_calls);
    if (all) {
        g_smc_all++;
        if (good && memcmp(ram1, g_ram_arr, RAM_SIZE)) {
            u32 o = 0;
            while (ram1[o] == g_ram_arr[o]) o++;
            if (g_smc_bad++ < 20) printf("small check: model %llu: main RAM %06X\n", (unsigned long long)g_smc_calls, o);
        }
    }
    return d;
}

static void smc_close(void) {
    static const char *const k_no[SMN_N] = {"size", "kind", "near", "list", "strips", "over", "watched", "place", "context", "slice", "not now", "light"};
    printf("small models: %llu seen, %llu in one piece (entries %llu %llu %llu); not:", (unsigned long long)g_smc_calls,
           (unsigned long long)g_smc_taken, (unsigned long long)g_smc_e[0], (unsigned long long)g_smc_e[1], (unsigned long long)g_smc_e[2]);
    for (u32 i = 0; i < SMN_N; i++) printf(" %s %llu", k_no[i], (unsigned long long)g_sm_no[i]);
    printf("\n");
    if (g_smc_every)
        printf("small check: %llu compared (%llu with all of RAM), %llu wrong\n", (unsigned long long)g_smc_cmp,
               (unsigned long long)g_smc_all, (unsigned long long)g_smc_bad);
    fflush(stdout);
}

static void smc_env(void) {
    const char *v = getenv("SA_SMALL_CHECK"), *n = getenv("SA_SMALL_COUNT"), *p = getenv("SA_SMALL_PLANT");
    if (v) g_smc_every = (u32)strtoul(v, NULL, 0);
    if (p) g_sm_plant = atoi(p);
    g_smc_on = g_smc_every || (n && strcmp(n, "0"));
    if (g_smc_on) atexit(smc_close);
}

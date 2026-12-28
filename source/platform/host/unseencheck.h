#pragma once
/* Host only, a part of game_native2.c: a model outside the picture left at once (core natives/unseen.h md_unseen) beside the
 * whole draw, for every such model of a running game.
 *
 *   SA_UNSEEN=1        the switch g_unseen_on (offscreen.h; it needs SA_OFFSCREEN with the bits 1 and 2)
 *   SA_UNSEEN_CHECK=N  every model that md_unseen leaves is drawn a second time, whole, from the same state, and what both
 *                      leave is compared: the registers, QACR0/1, the picture's range of depths, the draw's words, the stack,
 *                      the texture's, Kamui's context, and with every N-th all 16 MB. The game goes on from the whole draw's. What may differ is named in
 *                      unc_may and unc_cpu, and nothing else may
 *   SA_UNSEEN_POISON=1 every word that may differ gets nonsense behind a model left at once, the clip walk's and the
 *                      clipper's too, and 512 bytes behind the end of each list: a game that read one of them would go
 *                      another way
 *   SA_UNSEEN_STORM=1  every model whose points are all in front of the near plane is put beside the picture before it is
 *                      drawn, so with the switch on nearly all are left and the pictures are empty. To be compared with a
 *                      storm that has the switch off. In both every model is drawn to its end by md_draw (no small one in
 *                      one piece: that would not move it, and is tried by what is left of the slice), and the registers that
 *                      may differ get the same nonsense behind it: a thread that is changed there saves them
 *   SA_UNSEEN_COUNT=1  the count alone
 *   SA_UNSEEN_PLANT=k  planted fault k of unseen.h: the check must find it
 *
 * The last lines: "unseen: ..." and "unseen check: C compared (W with all of RAM), B wrong". */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_unc_poison, g_unc_storm;       /* (g_unc_on: unseen.h) */
static u32 g_unc_every, g_unc_z[2];         /* g_unc_z: the range of depths behind the last model compared, left at once */
static u64 g_unc_e[3], g_unc_cmp, g_unc_all, g_unc_bad, g_unc_steps, g_unc_insns;
static struct { const char *name; u64 n; } g_unc_seen[48];

static void unc_seen(const char *name) {
    int i = 0;
    while (g_unc_seen[i].name && strcmp(g_unc_seen[i].name, name)) i++;
    g_unc_seen[i].name = name;
    g_unc_seen[i].n++;
}

/* what the short way may write, and what the whole draw leaves there */
#define UNC_REGS 6u
typedef struct { u32 lo, n; } UncReg;
typedef struct { Sh4 cpu; u32 sq[16], qa[2], z[2]; u8 ram[UNC_REGS][0x240]; } UncState;
static void unc_get(UncState *s, const Sh4 *c, const UncReg *g) {
    s->cpu = *c;
    memcpy(s->sq, g_sq, sizeof s->sq);
    s->qa[0] = g_p4[0][14]; s->qa[1] = g_p4[0][15];
    ta_z_range(s->z, 0);
    for (u32 i = 0; i < UNC_REGS; i++) memcpy(s->ram[i], g_ram_arr + g[i].lo, g[i].n);
}
static void unc_put(UncState *s, Sh4 *c, const UncReg *g) {
    *c = s->cpu;
    memcpy(g_sq, s->sq, sizeof s->sq);
    g_p4[0][14] = s->qa[0]; g_p4[0][15] = s->qa[1];
    ta_z_range(s->z, 1);
    for (u32 i = 0; i < UNC_REGS; i++) memcpy(g_ram_arr + g[i].lo, s->ram[i], g[i].n);
}

/* The places in main RAM that may differ: a point's colour (its fourth word), the points' offset colours, the clip walk's
 * three words with such colours and its clipper's records, what the whole draw put into the two lists, and the words that
 * say how far those go. */
static u32 g_unc_vb, g_unc_nv, g_unc_ctx, g_unc_list[2][2];
static void unc_places(const u8 *mp) {
    g_unc_vb = dw_r32(g_ram_arr + 0x88F58Cu) & (RAM_SIZE - 1u);
    g_unc_nv = ((dw_r32(mp + 8) + 3u) & ~3u) + 4u;
    g_unc_ctx = dw_r32(g_ram_arr + KX_PB) & (RAM_SIZE - 1u);
}
static int unc_may(u32 o) {
    if (o - g_unc_vb < 16u * g_unc_nv) return (o - g_unc_vb & 15u) == 12u;
    if (o - 0x03D760u < 4u * g_unc_nv || o - (DW_GBR + 72u) < 12u || o - (DW_GBR + 0xC0u) < 280u) return 1;
    if (o == DW_POLY + 20 || o == DW_POLY + 24 || o == g_unc_ctx || o == g_unc_ctx + 8 || o == g_unc_ctx + 16) return 1;
    for (u32 i = 0; i < 2; i++) if (o - g_unc_list[i][0] < g_unc_list[i][1]) return 1;
    return 0;
}
/* The CPU's words that count: 1, or 0 for the instruction and store counts, the idle detector, fr0 to fr11, FPUL and what
 * only names the instruction that runs. */
static int unc_cpu(u32 o, unsigned e, u32 one, u32 two) {
    if (o >= offsetof(Sh4, fr) && o < offsetof(Sh4, fr) + 48) return 0;
    if (o == offsetof(Sh4, fpul) || o == offsetof(Sh4, cur_pc)) return 0;
    if (e == 0 && o == 28 && (one ^ two) < 0x00800000u) return 0;    /* r7: how far a list goes */
    return o < offsetof(Sh4, cycles) || o == offsetof(Sh4, irq_dirty) || o == offsetof(Sh4, code_gen);
}

static void unc_scratch(Sh4 *c) {
    for (u32 i = 0; i < 12; i++) c->fr[i] = 0x7F812345u + i;
    c->fpul = 0x5EED0001u;
}

static int unc_run_one(Sh4 *c, unsigned e, u32 n) {
    static UncState was, one, two;
    static u8 *ram;
    const u32 M = RAM_SIZE - 1u, left0 = g_unseen_left;
    const u32 mo = dw_at(c->r[4]);
    if (!DW_DATA(mo)) return md_draw(c, e, 0, n);
    const u8 *const mp = DW_BASE(DW_D) + (s32)mo;
#define UNC_AT(a, n) {((a) & M & ~31u) <= RAM_SIZE - (n) ? ((a) & M & ~31u) : RAM_SIZE - (n), (n)}
    const UncReg g[UNC_REGS] = {
        UNC_AT(c->r[15] - 0x80u, 0xA0u), UNC_AT(DW_TEX, 0x20u), UNC_AT(DW_POLY - 0x20u, 0x80u), UNC_AT(DW_GBR, 0x200u),
        UNC_AT(dw_r32(g_ram_arr + KX_PA) + 0x80u, 0x40u), UNC_AT(dw_r32(g_ram_arr + KX_PB), 0x40u)};
#undef UNC_AT
    if (!g_unc_every) {                                     /* the game's own setting, counted */
        unc_places(mp);
        const int k = md_draw(c, e, 0, n);
        if (g_unseen_left == left0) return k;
        g_unc_e[e]++;
        if (g_unc_poison) {
            unc_scratch(c);
            for (u32 i = 0; i < 16; i++) g_sq[i] = 0xBAD00000u + i;
            for (u32 i = 0; i < g_unc_nv; i++) {
                dw_w32(g_ram_arr + ((g_unc_vb + 16u * i + 12u) & M), 0x12345678u ^ i);
                dw_w32(g_ram_arr + 0x03D760u + 4u * i, 0x87654321u ^ i);
            }
            if (e == 0) c->r[7] += 0x40u;
            for (u32 o = DW_GBR + 72u; o < DW_GBR + 84u; o += 4) dw_w32(g_ram_arr + o, 0x55AA0000u ^ o);
            for (u32 o = DW_GBR + 0xC0u; o < DW_GBR + 0xC0u + 280u; o += 4) dw_w32(g_ram_arr + o, 0x7FC55AA0u ^ o);
            for (u32 i = 0; i < 2; i++) {
                const u32 end = dw_r32(g_ram_arr + DW_POLY + 20 + 4 * i), at = end & M & ~31u;
                if ((end & 0x1C000000u) != 0x0C000000u) continue; /* this list goes through the store queue */
                for (u32 q = 0; q < 512 && at + q + 4 <= RAM_SIZE; q += 4) dw_w32(g_ram_arr + at + q, 0xE0000000u ^ (q * 0x01010101u));
            }
        }
        return k;
    }
    const NjOut out0 = g_nj_out;
    const int on = g_unseen_on;
    unc_get(&was, c, g);
    g_unseen_on = 1;
    const int k = md_draw(c, e, 0, n);
    g_unseen_on = on;
    if (g_unseen_left == left0) return k;                   /* drawn as ever */
    g_unc_e[e]++;
    unc_get(&one, c, g);
    const int all = g_unc_cmp % g_unc_every == 0;
    if (all) {
        if (!ram && !(ram = malloc(RAM_SIZE))) { printf("unseen check: no memory\n"); exit(1); }
        memcpy(ram, g_ram_arr, RAM_SIZE);
    }
    unc_put(&was, c, g);
    g_nj_out = out0;
    g_unseen_on = 0;
    unc_places(mp);
    u32 at[2];
    for (u32 i = 0; i < 2; i++) at[i] = dw_r32(g_ram_arr + DW_POLY + 20 + 4 * i);
    if (e == 0) {                                           /* as the context has them */
        const u32 t = (dw_r32(g_ram_arr + KX_FL) >> 14 & 1u) ^ 1u;
        at[0] = dw_r32(g_ram_arr + g_unc_ctx);
        at[1] = dw_r32(g_ram_arr + g_unc_ctx + 16u - 8u * t);
    }
    int d = md_draw(c, e, 0, n);
    g_unseen_on = on;
#ifndef UNC_NO_STEPS                                        /* an untextured set's strips are the game's own code: its instructions */
    for (u32 i = 0; (c->pc != was.cpu.pr || c->r[15] != was.cpu.r[15]) && i < 4000000u && !c->stop; i++, g_unc_insns++) sh4_step1_body(c);
    d = 1;
#endif
    unc_get(&two, c, g);
    for (u32 i = 0; i < 2; i++) {
        const u32 to = dw_r32(g_ram_arr + DW_POLY + 20 + 4 * i);
        g_unc_list[i][0] = at[i] & M & ~31u;                /* whole store queues, whatever the pointer's last bits say */
        g_unc_list[i][1] = (at[i] & 0x1C000000u) == 0x0C000000u && to != at[i] ? to - (at[i] & ~31u) : 0u;
    }
    /* a list in RAM reaches the capture when the game sends it, in the same picture: its vertices count as well */
    u32 z[2];
    for (u32 i = 0; i < 2; i++)
        for (u32 q = 0; q < g_unc_list[i][1]; q += 32) {
            const u32 o = (g_unc_list[i][0] + q) & (M & ~31u);
            if ((dw_r32(g_ram_arr + o) & ~0x10000000u) == 0xE0000000u) ta_z_add(dw_r32(g_ram_arr + o + 12));
        }
    ta_z_range(z, 0);
    ta_z_range(two.z, 1);
    if ((at[0] | at[1]) & 31u) memcpy(z, one.z, 8);         /* (the forged test alone: a line sent askew has no depth in its place) */
    memcpy(g_unc_z, one.z, 8);
    char t[160] = "";
    if (!k || one.cpu.pc != was.cpu.pr) snprintf(t, sizeof t, "it did not come back to %08X", was.cpu.pr);
    else if (!d || c->pc != was.cpu.pr) { g_unc_steps++; return d; }    /* an interrupt or the slice's end, on the whole draw's way */
    g_unc_cmp++;
    for (u32 o = 0; o < sizeof(Sh4) && !*t; o += 4) {
        const u32 x = *(const u32 *)((const u8 *)&one.cpu + o), y = *(const u32 *)((const u8 *)&two.cpu + o);
        if (x != y && unc_cpu(o, e, x, y)) snprintf(t, sizeof t, "the CPU's word %u: %08X, %08X", o / 4, x, y);
    }
    if (!*t && (one.qa[0] != two.qa[0] || one.qa[1] != two.qa[1])) snprintf(t, sizeof t, "QACR");
    if (!*t && (one.z[0] != z[0] || one.z[1] != z[1]))
        snprintf(t, sizeof t, "the range of depths: %08X to %08X, %08X to %08X", one.z[0], one.z[1], z[0], z[1]);
    for (u32 i = 0; i < UNC_REGS && !*t; i++)
        for (u32 o = 0; o < g[i].n && !*t; o += 4)
            if (memcmp(one.ram[i] + o, two.ram[i] + o, 4) && !unc_may(g[i].lo + o))
                snprintf(t, sizeof t, "main RAM %06X: %08X, %08X", g[i].lo + o, dw_r32(one.ram[i] + o), dw_r32(two.ram[i] + o));
    if (all) {
        g_unc_all++;
        for (u32 o = 0; o < RAM_SIZE && !*t; o += 4096)
            if (memcmp(ram + o, g_ram_arr + o, 4096))
                for (u32 q = o; q < o + 4096 && !*t; q += 4)
                    if (memcmp(ram + q, g_ram_arr + q, 4) && !unc_may(q))
                        snprintf(t, sizeof t, "main RAM %06X: %08X, %08X (of all)", q, dw_r32(ram + q), dw_r32(g_ram_arr + q));
    }
    if (*t && g_unc_bad++ < 20) printf("unseen check: model %llu (entry %u): %s\n", (unsigned long long)g_unc_cmp, e, t);
    return d;
}

/* the storm: the model to its end, its scratch registers the same whichever way it went */
static int unc_end(Sh4 *c, unsigned e, u32 n) {
    const u32 pr = c->pr, sp = c->r[15];
    const int k = unc_run_one(c, e, n);
#ifndef UNC_NO_STEPS
    for (u32 i = 0; (c->pc != pr || c->r[15] != sp) && i < 4000000u && !c->stop; i++, g_unc_insns++) sh4_step1_body(c);
#endif
    if (c->pc != pr) return k;
    unc_scratch(c);
    return 1;
}

static int unc_run(Sh4 *c, unsigned e, u32 n) {
    const u32 mo = dw_at(c->r[4]);
    if (!g_unc_storm) return unc_run_one(c, e, n);
    if (!DW_DATA(mo)) return unc_end(c, e, n);
    const u8 *const mp = DW_BASE(DW_D) + (s32)mo;
    const u32 po = dw_at(dw_r32(mp)), nv = dw_r32(mp + 8), was = c->xf[12];
    const f32 m2 = u2f(c->xf[2]), m6 = u2f(c->xf[6]), m10 = u2f(c->xf[10]), m14 = u2f(c->xf[14]);
    const f32 near_ = u2f(dw_r32(g_ram_arr + DW_GBR + 16));
    f32 far_ = 0;
    if (!DW_DATA(po) || !nv || nv > 0x1000u) return unc_end(c, e, n);
    for (u32 i = 0; i < nv; i++) {
        const u8 *const p = DW_BASE(DW_D) + (s32)po + 12u * i;
        const f32 z = u2f(dw_r32(p)) * m2 + u2f(dw_r32(p + 4)) * m6 + u2f(dw_r32(p + 8)) * m10 + m14;
        if (!(z > near_)) return unc_end(c, e, n);
        if (z > far_) far_ = z;
    }
    c->xf[12] = f2u(u2f(was) - 8.0f * far_ - 1e5f);
    const int k = unc_end(c, e, n);
    c->xf[12] = was;
    return k;
}
static inline int unc_small(Sh4 *c, unsigned e, u32 n) { return !g_unc_storm && SM_RUN(c, e, n); }
#undef SM_RUN
#define SM_RUN(c, e, n) unc_small((c), (e), (n))

static void unc_close(void) {
    printf("unseen: %u models left at once (entries %llu %llu %llu)", g_unseen_left, (unsigned long long)g_unc_e[0],
           (unsigned long long)g_unc_e[1], (unsigned long long)g_unc_e[2]);
    for (u32 i = 0; g_unc_seen[i].name; i++) printf("; %s %llu", g_unc_seen[i].name, (unsigned long long)g_unc_seen[i].n);
    printf("\n");
    if (g_unc_every)
        printf("unseen check: %llu compared (%llu with all of RAM), %llu wrong; %llu not to their end, %llu instructions stepped\n",
               (unsigned long long)g_unc_cmp, (unsigned long long)g_unc_all, (unsigned long long)g_unc_bad,
               (unsigned long long)g_unc_steps, (unsigned long long)g_unc_insns);
    fflush(stdout);
}

static void unc_env(void) {
    const char *v = getenv("SA_UNSEEN_CHECK"), *n = getenv("SA_UNSEEN_COUNT"), *p = getenv("SA_UNSEEN_PLANT"),
               *x = getenv("SA_UNSEEN_POISON"), *w = getenv("SA_UNSEEN_STORM");
    if (v) g_unc_every = (u32)strtoul(v, NULL, 0);
    if (p) g_un_plant = atoi(p);
    g_unc_poison = x && atoi(x) != 0;
    g_unc_storm = w && atoi(w) != 0;
    g_unc_on = g_unc_every || g_unc_poison || g_unc_storm || (n && strcmp(n, "0"));
    if (g_unc_on) atexit(unc_close);
}

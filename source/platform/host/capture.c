/* capture.c - pictures of the game for the counts of the code layout (host only; docs/design/code-order.md).
 *
 * SA_CAPTURE=PREFIX     at the game's picture functions (0x8C04CA40 in a stage or a fight, 0x8C04DA20 in the towns and
 *                       their scenes: everything one picture computes and draws) the state goes to PREFIX<field>.cap;
 *                       tools/layout/armsim runs the finished 3DS program from there
 * SA_CAPTURE_AT=f,...   the first call at or after each of these fields, or
 * SA_CAPTURE_EVERY=n    the first call after every n fields (600) in which the level runs; with the warp bot (SA_WARP)
 *                       every n fields of the bot's own windows, the way to a target left out
 * SA_CAPTURE_MAX=n      at most n files
 * SA_CAPTURE_TOUR=1     after each file the player is put beside another object of the level, the kind visited least
 *                       first: the pictures come from the whole level, not only from where the bot gets by itself.
 *                       Never in a replay (it changes the game)
 * SA_CAPTURE_OUTSIDE=1  after each file, until the next picture begins, one more for each call of the main loop beside the
 *                       picture (k_out: the music server, the pads, the chip's start, ...) and for each interrupt, at its way in:
 *                       PREFIX<field>_<address>_<number>.cap. The interpreter's hook sees them (SA_NO_RECOMP=1)
 *
 * The recompiled engine meets the hook as a one-instruction block at the function's entry (as the step hash's two,
 * core/fast/stephash.c), the interpreter through g_interp_hook. Without the tour the game does not change: the same
 * fields, the same state. A file is 32 bytes of head, the CPU, the store queues, the P4 registers and main RAM, and
 * outside a picture the devices' state by names (dc_state_vars): the game's memory, never to be committed. */
#include "core/fast/stephash.h"
#include "core/game/sa_vars.h"
#include "core/hw/dc_hw.h"
#include "core/hw/mem.h"
#include "core/sh4.h"
#include "core/idle_skip.h"
#include "core/natives/ninja_native.h"  /* recomp_code_ok */
#include "core/natives/native_common.h" /* sh4_step1 */

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define IS_PICTURE(pc) ((pc) == 0x8C04CA40u || (pc) == 0x8C04DA20u) /* the main loop's modes 4 and 5; both begin alike */
#define CAP_CPU ((u32)offsetof(Sh4, irq_dirty)) /* the SH-4's own state: everything before the engine's fields */

extern int g_warpbot_active;
static const char *g_prefix;
static u32 g_at[4096], g_nat, g_iat, g_every, g_max = ~0u, g_made, g_seen, g_last_field = ~0u;
static int g_bot, g_tour, g_outside;
static u32 g_out_sp, g_out_ret, g_out_n; /* the files outside a picture: the call that goes on now, its r15 (0: none goes on, or no picture) and where it
                                           * returns to; how many files there are of this picture */
static int g_out_on;
static void (*g_prev_interp_hook)(u32 pc, int ctx);

static u32 rd32(u32 a) { u32 v; memcpy(&v, MEM_RAM_PTR(a), 4); return v; }
static u16 rd16(u32 a) { u16 v; memcpy(&v, MEM_RAM_PTR(a), 2); return v; }

/* The game's objects are eight lists (first pointers at 0x8C79EF8C); an object has the next one at +0, its routine at +16
 * and its work at +32, whose +32 is the place. */
static void tour(void) {
    static struct { u32 fn, place, n; } kind[4096];
    static u32 nkind, rng = 0x2545F491u;
    const u32 pl = rd32(SA_V_PLAYER0), place = (u32)rd16(SA_V_LEVEL) << 16 | rd16(SA_V_ACT);
    if (!MEM_RAM(pl) || rd16(SA_V_LSTATE) != 0xF) return;
    u32 best = ~0u, bk = 0, bfn = 0;
    float to[3];
    for (u32 l = 0; l < 8; l++) {
        u32 o = rd32(0x8C79EF8Cu + 4 * l);
        for (int g = 0; g < 1500 && MEM_RAM(o); g++, o = rd32(o)) {
            const u32 w = rd32(o + 32), fn = (rd32(o + 16) & 0x1FFFFFFFu) | 0x80000000u;
            float p[3];
            if (!MEM_RAM(w) || w == pl || fn < 0x8C010000u) continue;
            memcpy(p, MEM_RAM_PTR(w + 32), 12);
            int ok = p[0] != 0 || p[1] != 0 || p[2] != 0;
            for (int i = 0; i < 3; i++) {
                const float x = p[i] < 0 ? -p[i] : p[i];
                ok &= x == 0 || (x > 0.001f && x < 40000.f); /* a NaN fails too */
            }
            if (!ok) continue;
            u32 k = 0;
            while (k < nkind && (kind[k].fn != fn || kind[k].place != place)) k++;
            rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
            const u32 s = (k < nkind ? kind[k].n : 0) << 16 | (rng & 0xFFFF);
            if (s < best) { best = s; bk = k; bfn = fn; memcpy(to, p, 12); }
        }
    }
    if (best == ~0u || bk >= 4096) return;
    if (bk == nkind) { kind[bk].fn = bfn; kind[bk].place = place; kind[bk].n = 0; nkind++; }
    kind[bk].n++;
    to[0] += (float)(int)(rng >> 8 & 7) - 3.5f;
    to[1] += (float)(rng >> 12 & 7) + 2.f;
    to[2] += (float)(int)(rng >> 16 & 7) - 3.5f;
    memcpy(MEM_RAM_PTR(pl + 32), to, 12);
}

/* one file; what: the game mode, or outside a picture the address (then the devices too) */
static void cap_write(const Sh4 *c, const char *n, u32 what) {
    FILE *o = fopen(n, "wb");
    const u32 h[8] = {0x31504143u, (u32)dc_stats()->frames, CAP_CPU, sizeof g_sq, sizeof g_p4, RAM_SIZE,
                      rd16(SA_V_LEVEL) | (u32)rd16(SA_V_ACT) << 8 | (u32)rd16(SA_V_CHAR) << 16, what};
    int ok = o && fwrite(h, 1, sizeof h, o) == sizeof h && fwrite(c, 1, CAP_CPU, o) == CAP_CPU && fwrite(g_sq, 1, sizeof g_sq, o) == sizeof g_sq &&
             fwrite(g_p4, 1, sizeof g_p4, o) == sizeof g_p4 && fwrite(g_ram, 1, RAM_SIZE, o) == RAM_SIZE;
    if (what >= 0x8C000000u) {
        u32 k;
        for (const DcVar *v = dc_state_vars(&k); ok && k--; v++) {
            char name[28] = {0};
            strncpy(name, v->name, sizeof name - 1);
            ok = fwrite(name, 1, sizeof name, o) == sizeof name && fwrite(&v->bytes, 1, 4, o) == 4 && fwrite(v->at, 1, v->bytes, o) == v->bytes;
        }
    }
    if (!ok || fclose(o)) {
        fprintf(stderr, "capture: cannot write %s\n", n);
        exit(1);
    }
    g_made++;
    printf("capture: %s level %u act %u character %u mode %X state %X\n", n, h[6] & 0xFF, h[6] >> 8 & 0xFF, h[6] >> 16, h[7], rd16(SA_V_LSTATE));
}

/* what the main loop calls beside the picture, and where every interrupt comes in (its handlers do the rest: what the pads
 * sent, the vertical blank with the library's servers, the clock). 0x8C051790 calls three of them and waits in between */
static const u32 k_out[] = {0x8C644622u /* the music server */, 0x8C109CB2u, 0x8C0947E0u, 0x8C06C000u, 0x8C010B7Au,
                            0x8C601D6Au /* the pads */, 0x8C641E40u /* the chip's start */, 0x8C642380u};
#define IRQ_IN 0x8C65E898u
static void capture_outside(const Sh4 *c, u32 pc) {
    if (pc == g_out_ret && c->r[15] == g_out_sp) { g_out_sp = g_out_ret = 0; return; }
    int is = pc == IRQ_IN;
    for (u32 i = 0; !is && !g_out_sp && i < sizeof k_out / sizeof *k_out; i++) is = pc == k_out[i];
    if (!is || g_made >= g_max) return;
    if (pc != IRQ_IN) { g_out_sp = c->r[15]; g_out_ret = c->pr; } /* what it calls is in its own file */
    char n[640];
    snprintf(n, sizeof n, "%s%06u_%08X_%02u.cap", g_prefix, g_last_field, pc, g_out_n++);
    cap_write(c, n, pc);
}

static void capture_at(const Sh4 *c) {
    g_out_on = 0;
    const u32 f = (u32)dc_stats()->frames;
    if (f == g_last_field || g_made >= g_max) return; /* one a field */
    const u32 last = g_last_field;
    g_last_field = f;
    if (g_nat) {
        if (g_iat >= g_nat || f < g_at[g_iat]) return;
        while (g_iat < g_nat && g_at[g_iat] <= f) g_iat++;
    } else {
        if (g_bot && !g_warpbot_active) return;
        g_seen += last == ~0u || f - last > 60 ? 1 : f - last; /* (a load or a film does not count) */
        if (g_seen < g_every || rd16(SA_V_LSTATE) != 0xF) return; /* (a title card or a pause: when the level runs again) */
        g_seen = 0;
    }
    char n[600];
    snprintf(n, sizeof n, "%s%06u.cap", g_prefix, f);
    cap_write(c, n, rd32(SA_V_GAMEMODE));
    if (g_outside) { g_out_on = 1; g_out_sp = c->r[15]; g_out_ret = c->pr; g_out_n = 0; }
    if (g_tour) tour();
}

static void entry(Sh4 *c) {
    capture_at(c);
    sh4_step1(c); /* the function's first instruction, as the interpreter runs it */
}

static int lookup(u32 pc, RecompFront *fe) {
    if (!IS_PICTURE(pc)) return 0;
    static u32 ep[2];
    static u8 ok[2];
    const int k = pc == 0x8C04DA20u;
    if (!recomp_code_ok(pc, 2u, 0x20E54F02u, &ep[k], &ok[k])) return 0;
    fe->n = 1;
    fe->fn = entry;
    return 1;
}

static void interp_hook(u32 pc, int ctx) {
    if (UNLIKELY(IS_PICTURE(pc))) capture_at(&g_cpu);
    else if (UNLIKELY(g_out_on)) capture_outside(&g_cpu, pc);
    if (g_prev_interp_hook) g_prev_interp_hook(pc, ctx);
}

void capture_init(void) {
    const char *p = getenv("SA_CAPTURE");
    if (!p || !*p) return;
    g_prefix = p;
    g_every = getenv("SA_CAPTURE_EVERY") ? (u32)strtoul(getenv("SA_CAPTURE_EVERY"), NULL, 10) : 600;
    if (getenv("SA_CAPTURE_MAX")) g_max = (u32)strtoul(getenv("SA_CAPTURE_MAX"), NULL, 10);
    for (const char *a = getenv("SA_CAPTURE_AT"); a && *a && g_nat < 4096;) {
        char *e;
        g_at[g_nat++] = (u32)strtoul(a, &e, 10);
        if (e == a) { fprintf(stderr, "capture: SA_CAPTURE_AT: a number expected at \"%.20s\"\n", a); exit(1); }
        a = *e == ',' ? e + 1 : "";
    }
    g_bot = getenv("SA_WARP") != NULL;
    g_tour = getenv("SA_CAPTURE_TOUR") && atoi(getenv("SA_CAPTURE_TOUR")) && !getenv("SA_REPLAY");
    g_outside = getenv("SA_CAPTURE_OUTSIDE") && atoi(getenv("SA_CAPTURE_OUTSIDE"));
    g_prev_interp_hook = g_interp_hook;
    g_interp_hook = interp_hook;
    g_lookup_hook = lookup;
    printf("capture: pictures to %s*.cap%s\n", p, g_tour ? ", with the tour" : "");
}

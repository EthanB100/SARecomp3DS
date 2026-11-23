/* SA_WRITERS=path (host, interpreter only): a census of who writes where in main RAM, for the step
 * hash's mask (docs/design/step-hash.md). Before every interpreted instruction (g_interp_hook, chained)
 * a store's address is decoded from the opcode and the registers (a delayed branch's slot too); the
 * store is counted per 1 KiB page of main RAM and per writer: the code region of the storing
 * instruction, and whether it ran in an interrupt or exception handler (from the entry at VBR + 0x100,
 * 0x400 or 0x600 to its rte; the game runs with SR.RB = 1 all the time, so the bank says nothing). Device writes (GD-ROM and
 * Maple DMA, ...) do not pass here: the step hash's activity map (SA_STEPHASH_ACT) shows them as pages
 * that change with no CPU writer. Logging only. */
#include "core/sh4.h"
#include "core/hw/mem.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { W_SYS, W_GAME, W_NINJA_MODEL, W_LIBM, W_NINJA_LIB, W_KAMUI, W_ADX, W_OVERLAY, W_MOVIE, W_OTHER, W_N };
static const char *const k_wname[W_N] = {"sys", "game", "ninja_model", "shc_libm", "ninja_lib", "kamui_cri_maple",
                                         "adx_libs", "overlay", "movie", "other"};
#define PAGES (RAM_SIZE >> 10)
static u32 (*g_cnt)[2 * W_N];
static char g_wpath[512];
static void (*g_prev)(u32 pc, int ctx);
static u64 g_stores, g_outside;
static int g_depth; /* exception/interrupt handler nesting */

static int writer_of(u32 pc) {
    u32 p = ((pc & 0x1C000000u) == 0x0C000000u) ? 0x8C000000u | (pc & 0x00FFFFFFu) : pc;
    if (p >= 0x8C000000u && p < 0x8C010000u) return W_SYS;
    if (p >= 0x8C036B00u && p < 0x8C039000u) return W_NINJA_MODEL;
    if (p >= 0x8C10C99Cu && p < 0x8C1121D4u) return W_LIBM;
    if (p >= 0x8C010000u && p < 0x8C1121D4u) return W_GAME;
    if (p >= 0x8C5FAEA0u && p < 0x8C641000u) return W_NINJA_LIB;
    if (p >= 0x8C641000u && p < 0x8C658000u) return W_KAMUI;
    if (p >= 0x8C658000u && p < 0x8C66B3E8u) return W_ADX;
    if (p >= 0x8C900000u && p < 0x8CEB0000u) return W_OVERLAY;
    if (p >= 0x8CEB0000u && p < 0x8CEE0000u) return W_MOVIE;
    return W_OTHER;
}

/* the address and size of the store op makes, or 0 */
static int store_of(const Sh4 *c, u16 op, u32 *a, u32 *sz) {
    u32 n = (op >> 8) & 15, m = (op >> 4) & 15;
    const u32 *R = c->r;
    switch (op >> 12) {
    case 0x0:
        switch (op & 0xF) {
        case 4: *a = R[0] + R[n]; *sz = 1; return 1;
        case 5: *a = R[0] + R[n]; *sz = 2; return 1;
        case 6: *a = R[0] + R[n]; *sz = 4; return 1;
        default: break;
        }
        if ((op & 0xFF) == 0xC3) { *a = R[n]; *sz = 4; return 1; } /* movca.l r0,@rn */
        return 0;
    case 0x1: *a = R[n] + (op & 15u) * 4; *sz = 4; return 1;   /* mov.l rm,@(disp,rn) */
    case 0x2:
        switch (op & 0xF) {
        case 0: *a = R[n]; *sz = 1; return 1;
        case 1: *a = R[n]; *sz = 2; return 1;
        case 2: *a = R[n]; *sz = 4; return 1;
        case 4: *a = R[n] - 1; *sz = 1; return 1;
        case 5: *a = R[n] - 2; *sz = 2; return 1;
        case 6: *a = R[n] - 4; *sz = 4; return 1;
        default: return 0;
        }
    case 0x4:
        if ((op & 0xF) == 2 || (op & 0xF) == 3) { *a = R[n] - 4; *sz = 4; return 1; } /* sts.l / stc.l to @-rn */
        if ((op & 0xFF) == 0x1B) { *a = R[n]; *sz = 1; return 1; }                   /* tas.b @rn */
        return 0;
    case 0x8:
        if (n == 0) { *a = R[m] + (op & 15u); *sz = 1; return 1; }      /* mov.b r0,@(disp,rm) */
        if (n == 1) { *a = R[m] + (op & 15u) * 2; *sz = 2; return 1; }  /* mov.w r0,@(disp,rm) */
        return 0;
    case 0xC:
        switch (n) {
        case 0: *a = c->gbr + (op & 0xFFu); *sz = 1; return 1;
        case 1: *a = c->gbr + (op & 0xFFu) * 2; *sz = 2; return 1;
        case 2: *a = c->gbr + (op & 0xFFu) * 4; *sz = 4; return 1;
        case 0xD: case 0xE: case 0xF: *a = c->gbr + R[0]; *sz = 1; return 1; /* and.b / xor.b / or.b #imm,@(r0,gbr) */
        default: return 0;
        }
    case 0xF: {
        u32 s = (c->fpscr & FPSCR_SZ) ? 8u : 4u;
        switch (op & 0xF) {
        case 0xA: *a = R[n]; *sz = s; return 1;
        case 0xB: *a = R[n] - s; *sz = s; return 1;
        case 0x7: *a = R[0] + R[n]; *sz = s; return 1;
        default: return 0;
        }
    }
    default: return 0;
    }
}

static int delayed(u16 op) {
    u32 hi = op >> 12;
    if (hi == 0xA || hi == 0xB) return 1;
    if ((op & 0xFF00) == 0x8D00 || (op & 0xFF00) == 0x8F00) return 1;
    if ((op & 0xF0FF) == 0x0023 || (op & 0xF0FF) == 0x0003) return 1;
    if ((op & 0xF0FF) == 0x402B || (op & 0xF0FF) == 0x400B) return 1;
    return op == 0x000B || op == 0x002B;
}

static void count(u32 pc, u16 op) {
    u32 a, sz;
    if (!store_of(&g_cpu, op, &a, &sz)) return;
    g_stores++;
    if (!MEM_RAM(a)) { g_outside++; return; }
    int w = writer_of(pc) + (g_depth > 0 ? W_N : 0);
    u32 o = a & (RAM_SIZE - 1);
    g_cnt[o >> 10][w]++;
    if (((o + sz - 1) >> 10) != (o >> 10) && o + sz - 1 < RAM_SIZE) g_cnt[(o + sz - 1) >> 10][w]++;
}

static void hook(u32 pc, int ctx) {
    u16 op = mem_fetch16(pc);
    u32 v = g_cpu.vbr;
    if (pc == v + 0x600u || pc == v + 0x100u || pc == v + 0x400u) g_depth++;
    count(pc, op);
    if (delayed(op)) count(pc + 2, mem_fetch16(pc + 2));
    if (op == 0x002B && g_depth > 0) g_depth--; /* rte (its slot counted above, still in the handler) */
    if (g_prev) g_prev(pc, ctx);
}

int writers_open(const char *path) {
    g_cnt = calloc(PAGES, sizeof *g_cnt);
    if (!g_cnt) return 0;
    snprintf(g_wpath, sizeof g_wpath, "%s", path);
    g_prev = g_interp_hook;
    g_interp_hook = hook;
    return 1;
}

void writers_close(void) {
    if (!g_cnt) return;
    if (g_interp_hook == hook) g_interp_hook = g_prev;
    FILE *f = fopen(g_wpath, "w");
    if (f) {
        fprintf(f, "# stores %llu (%llu outside main RAM); per 1 KiB page: counts by writer, then the same in handlers"
                   " (VBR entry to rte)\n# page", (unsigned long long)g_stores, (unsigned long long)g_outside);
        for (int k = 0; k < 2 * W_N; k++) fprintf(f, " %s%s", k_wname[k % W_N], k >= W_N ? "/irq" : "");
        fputc('\n', f);
        for (u32 p = 0; p < PAGES; p++) {
            int any = 0;
            for (int k = 0; k < 2 * W_N; k++) any |= g_cnt[p][k] != 0;
            if (!any) continue;
            fprintf(f, "%08X", 0x8C000000u + (p << 10));
            for (int k = 0; k < 2 * W_N; k++) fprintf(f, " %u", g_cnt[p][k]);
            fputc('\n', f);
        }
        fclose(f);
    }
    free(g_cnt);
    g_cnt = NULL;
}

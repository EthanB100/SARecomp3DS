/* Host runner: SA_SCENELOG=path writes a scene map of the run: every frame
 * classified as movie, cutscene, gameplay, menu, loading or saving from the
 * game's own state, as 'start_frame end_frame category name' lines
 * (inclusive, frame N = the N-th emulated field, the numbering of the hash:,
 * bench: and perf: lines and of the frame dumps), the format
 * tools/reports/benchreport.py --scenes reads. SA_SCENELOG_RAW=path also writes
 * every change of the variables the rules read. Main RAM is only read,
 * after each frame, so emulated state and the hashes are the same with or
 * without it.
 *
 * The variables and the rules are in source/core/game/scene.c (scene.h), shared
 * with the warp machine. This file
 * keeps the map: runs shorter than 8 frames (the few frames between an
 * event's end and the next state) are merged into a neighbour, one of the
 * same category if there is one, else the previous one. */
#include "core/hw/mem.h"
#include "core/game/scene.h"

#include <stdio.h>
#include <stdlib.h>

#define MIN_RUN 8

typedef struct SceneRun { u32 a, b; int cat; char name[96]; } SceneRun;
static SceneRun *g_sr;
static u32 g_sr_n, g_sr_cap;
static FILE *g_sl, *g_sl_raw;
static SceneCtx g_sc = {0, 1};

void scenelog_open(const char *path, const char *raw) {
    g_sl = fopen(path, "w");
    if (!g_sl) { fprintf(stderr, "SA_SCENELOG: cannot write %s\n", path); exit(1); }
    if (raw && !(g_sl_raw = fopen(raw, "w"))) { fprintf(stderr, "SA_SCENELOG_RAW: cannot write %s\n", raw); exit(1); }
    if (g_sl_raw) fprintf(g_sl_raw, "# frame mode lstate level act event ctrl p1 demo pool vsync vms results -> category name\n");
}

/* After frame `frame` (1-based) has run. */
void scenelog_frame(u32 frame) {
    if (!g_sl) return;
    SceneInfo si;
    char name[96];
    scene_read(&g_sc, &si);
    scene_name(&si, name, sizeof name);
    int cat = si.cat;
    if (g_sl_raw) {
        static u32 last[14];
        static int have;
        u32 cur[14] = {si.mode, si.ls, si.lv, si.act, (u32)si.ev, si.ctrl, si.p1, si.demo, si.pool, si.vcb, si.vms,
                       (u32)si.results, (u32)cat, 0};
        if (!have || memcmp(cur, last, sizeof cur) != 0)
            fprintf(g_sl_raw, "%u %X %X %u %u %d %u %u %u %u %08X %u %d -> %s %s\n", frame, si.mode, si.ls, si.lv, si.act,
                    si.ev, si.ctrl, si.p1, si.demo, si.pool, si.vcb, si.vms, si.results, scene_cat_name(cat), name);
        memcpy(last, cur, sizeof cur);
        have = 1;
    }
    if (g_sr_n && g_sr[g_sr_n - 1].cat == cat && g_sr[g_sr_n - 1].b + 1 == frame && !strcmp(g_sr[g_sr_n - 1].name, name)) {
        g_sr[g_sr_n - 1].b = frame;
        return;
    }
    if (g_sr_n == g_sr_cap) {
        g_sr_cap = g_sr_cap ? g_sr_cap * 2 : 256;
        g_sr = (SceneRun *)realloc(g_sr, g_sr_cap * sizeof *g_sr);
        if (!g_sr) { fprintf(stderr, "SA_SCENELOG: out of memory\n"); exit(1); }
    }
    SceneRun *r = &g_sr[g_sr_n++];
    r->a = r->b = frame;
    r->cat = cat;
    snprintf(r->name, sizeof r->name, "%s", name);
}

/* Run i into its neighbour j, which keeps its category and name. */
static void sr_absorb(u32 i, u32 j) {
    if (g_sr[i].a < g_sr[j].a) g_sr[j].a = g_sr[i].a;
    if (g_sr[i].b > g_sr[j].b) g_sr[j].b = g_sr[i].b;
    memmove(&g_sr[i], &g_sr[i + 1], (g_sr_n - i - 1) * sizeof *g_sr);
    g_sr_n--;
}

void scenelog_close(void) {
    if (!g_sl) return;
    for (;;) { /* short runs into a neighbour, shortest first */
        u32 best = 0xFFFFFFFFu, bl = MIN_RUN;
        for (u32 i = 0; i < g_sr_n && g_sr_n > 1; i++)
            if (g_sr[i].b - g_sr[i].a + 1 < bl) { bl = g_sr[i].b - g_sr[i].a + 1; best = i; }
        if (best == 0xFFFFFFFFu) break;
        u32 i = best;
        int same_prev = i > 0 && g_sr[i - 1].cat == g_sr[i].cat, same_next = i + 1 < g_sr_n && g_sr[i + 1].cat == g_sr[i].cat;
        sr_absorb(i, same_prev ? i - 1 : same_next ? i + 1 : i > 0 ? i - 1 : i + 1);
    }
    for (u32 i = 1; i < g_sr_n;) /* neighbours left with the same category and name */
        if (g_sr[i].cat == g_sr[i - 1].cat && !strcmp(g_sr[i].name, g_sr[i - 1].name)) sr_absorb(i, i - 1);
        else i++;
    fprintf(g_sl, "# scene map from the game's state (host runner SA_SCENELOG, rules in source/core/game/scene.c)\n");
    fprintf(g_sl, "# start_frame end_frame category name (inclusive; frame N = the N-th emulated field)\n");
    for (u32 i = 0; i < g_sr_n; i++)
        fprintf(g_sl, "%u %u %s %s\n", g_sr[i].a, g_sr[i].b, scene_cat_name(g_sr[i].cat), g_sr[i].name);
    fclose(g_sl);
    g_sl = NULL;
    if (g_sl_raw) { fclose(g_sl_raw); g_sl_raw = NULL; }
}

/* Accuracy of the translucent draw order against the per-pixel reference (host only).
 *
 * The PVR sorts translucent fragments per pixel; ta.c orders whole triangles (docs/design/rendering.md, "Translucent sort"). This
 * renders saved frames (tools/research/tsort_dump.h; tools/research/ta_sort_check.c writes them during a run: SA_SORT_DUMP=dir
 * SA_SORT_DUMP_AT=...) with the host rasteriser (pvr_soft.c) twice over: once with the reference, SA_PVR_PIXSORT's
 * per-pixel blend, and once per draw order mode (ta_order_frame with g_ta_tsort = the mode), and scores each
 * mode by the pixels it gets wrong. The frames of a mode are exactly the ones a run with SA_TSORT=<mode> draws.
 *
 * Built in place of platform/host/main.c and pvr_soft.c (which it includes, for the pictures):
 *   S="$(find source/core source/recomp -name '[a-z]*.c') $(ls source/platform/host/[a-z]*.c | grep -v '/main.c\|/pvr_soft.c')"
 *   clang -O2 -std=c11 -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource $S tools/research/tsort_acc.c -o build/hostq/tsort_acc.exe
 * The generated recompiled blocks are only linked, never run: in a tree without them build as tools/run_host.sh
 * does (-DRECOMP_EMPTY, no source/recomp).
 *
 * usage: tsort_acc [--modes 0,2] [--local 0|1] [--reps N] [--ppm DIR] [--quiet] dump.bin ...
 * Per dump a line with, for each mode, the pixels whose largest channel differs from the reference by more than
 * 16 levels (px16) and by more than 8 (px8), and the sum of all channel differences (sum). Then the totals, the
 * totals by the refinement's result in the last mode (ta.c GsStats.result: 1 refined, 0 kept, negative: given up
 * to the key order) and the frames that are worse than in the first mode (more px16, or a sum more than 2% + 200
 * higher). --ppm DIR also writes the picture of every mode (m<mode>_<dump>.ppm) and the reference (ref_<dump>.ppm). */
#include "../../source/platform/host/pvr_soft.c"
#include "tsort_dump.h"

#include <intrin.h>
#include <stdarg.h>

void dc_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stdout, fmt, ap);
    va_end(ap);
    fflush(stdout);
}

typedef struct Score { u64 px16, px8, sum; } Score;

static u32 g_ref[MAX_W * MAX_H];
static u8 *g_vram0; /* the dump's video RAM: pvr_soft_render's output packing writes into g_vram */

static void ppm_write(const char *dir, const char *prefix, const char *tag, const u32 *px, int w, int h) {
    char path[600];
    snprintf(path, sizeof path, "%s/%s_%s.ppm", dir, prefix, tag);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int i = 0; i < w * h; i++) {
        u8 rgb[3] = {(u8)(px[i] >> 16), (u8)(px[i] >> 8), (u8)px[i]};
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

static Score score(const u32 *a, const u32 *b, int n) {
    Score s = {0, 0, 0};
    for (int i = 0; i < n; i++) {
        int mx = 0;
        for (int sh = 0; sh < 24; sh += 8) {
            int d = (int)((a[i] >> sh) & 0xFF) - (int)((b[i] >> sh) & 0xFF);
            if (d < 0) d = -d;
            s.sum += (u64)d;
            if (d > mx) mx = d;
        }
        s.px16 += mx > 16;
        s.px8 += mx > 8;
    }
    return s;
}

static const char *base_name(const char *path) {
    const char *b = path;
    for (const char *p = path; *p; p++)
        if (*p == '/' || *p == '\\') b = p + 1;
    return b;
}

int main(int argc, char **argv) {
    int modes[8], nm = 0, quiet = 0, reps = 1;
    const char *ppm_dir = NULL;
    g_ta_tlocal = 1; /* the pass is what this tool scores (the game's default is off); --local 0 leaves it out */
    const char *files[4096];
    int nf = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--modes") && i + 1 < argc) {
            for (const char *p = argv[++i]; *p && nm < 8;) {
                char *e;
                modes[nm++] = (int)strtol(p, &e, 10);
                if (e == p) break;
                p = e;
                while (*p == ',') p++;
            }
        } else if (!strcmp(argv[i], "--ppm") && i + 1 < argc) {
            ppm_dir = argv[++i];
        } else if (!strcmp(argv[i], "--quiet")) {
            quiet = 1;
        } else if (!strcmp(argv[i], "--local") && i + 1 < argc) {
            g_ta_tlocal = atoi(argv[++i]); /* the local-pair pass (modes 2 and 3): 1 on (default), 0 off */
        } else if (!strcmp(argv[i], "--reps") && i + 1 < argc) {
            reps = atoi(argv[++i]);
            if (reps < 1) reps = 1;
        } else if (nf < 4096) {
            files[nf++] = argv[i];
        }
    }
    if (!nm) { modes[0] = 0; modes[1] = 2; nm = 2; }
    if (!nf) {
        fprintf(stderr, "usage: %s [--modes 0,2] [--ppm DIR] [--quiet] dump.bin ...\n", argv[0]);
        return 2;
    }
    mem_init();
    g_vram0 = (u8 *)malloc(VRAM_SIZE);
    if (!g_vram0) return 3;

    Score tot[8], by_res_tot[8][128];
    u64 by_res_n[128], worse[8], worse_px[8];
    int done = 0;
    u64 lsum[4] = {0, 0, 0, 0}, lframes = 0, lcut = 0, ticks[8] = {0};
    u32 lmax[2] = {0, 0}, lcur[4] = {0, 0, 0, 0};
    u64 ldet[5] = {0};
    memset(tot, 0, sizeof tot);
    memset(by_res_tot, 0, sizeof by_res_tot);
    memset(by_res_n, 0, sizeof by_res_n);
    memset(worse, 0, sizeof worse);
    memset(worse_px, 0, sizeof worse_px);
    for (int fi = 0; fi < nf; fi++) {
        TsdFrame t;
        if (!tsd_read(files[fi], &t)) {
            fprintf(stderr, "tsort_acc: cannot read %s\n", files[fi]);
            continue;
        }
        memcpy(g_vram0, g_vram, VRAM_SIZE);
        PvrFrame *f = &t.f;
        u32 *ord = (u32 *)malloc(((size_t)t.h.ntris + 1) * 4);
        u32 counts[3];
        char tag[300];
        snprintf(tag, sizeof tag, "%s", base_name(files[fi]));
        char *dot = strrchr(tag, '.');
        if (dot) *dot = 0;

        /* the reference: every translucent fragment blended per pixel (the order only breaks depth ties) */
        g_ta_tsort = 0;
        ta_order_frame(f, ord, counts);
        f->order = ord;
        f->n_opaque = counts[0];
        f->n_punch = counts[1];
        f->n_trans = counts[2];
        g_pvr_soft_pixsort = 1;
        pvr_soft_render(f);
        const int w = g_w, h = g_h;
        memcpy(g_ref, g_col, (size_t)w * (size_t)h * 4);
        g_pvr_soft_pixsort = 0;
        if (ppm_dir) ppm_write(ppm_dir, "ref", tag, g_ref, w, h);

        Score sc[8];
        int res = 100;
        for (int k = 0; k < nm; k++) {
            memcpy(g_vram, g_vram0, VRAM_SIZE);
            g_ta_tsort = modes[k];
            unsigned long long best = ~0ull;
            for (int rep = 0; rep < reps; rep++) { /* the least of --reps runs: the PC is shared */
                unsigned long long tick0 = __rdtsc();
                res = ta_order_frame(f, ord, counts);
                unsigned long long dt = __rdtsc() - tick0;
                if (dt < best) best = dt;
            }
            ticks[k] += best;
            if (k == nm - 1) {
                u32 ls[4];
                ta_order_local_stats(ls);
                for (int q = 0; q < 4; q++) lsum[q] += ls[q];
                lframes += ls[0] != 0;
                if (ls[3]) lcut++;
                lmax[0] = ls[0] > lmax[0] ? ls[0] : lmax[0];
                lmax[1] = ls[1] > lmax[1] ? ls[1] : lmax[1];
                lcur[0] = ls[0]; lcur[1] = ls[1]; lcur[2] = ls[2]; lcur[3] = ls[3];
                { u32 dd[5]; ta_order_local_detail(dd); for (int q = 0; q < 5; q++) ldet[q] += dd[q]; }
            }
            f->order = ord;
            f->n_opaque = counts[0];
            f->n_punch = counts[1];
            f->n_trans = counts[2];
            pvr_soft_render(f);
            sc[k] = score(g_col, g_ref, w * h);
            if (ppm_dir) {
                char pre[16];
                snprintf(pre, sizeof pre, "m%d", modes[k]);
                ppm_write(ppm_dir, pre, tag, g_col, w, h);
            }
            tot[k].px16 += sc[k].px16;
            tot[k].px8 += sc[k].px8;
            tot[k].sum += sc[k].sum;
        }
        int slot = res < 0 ? 100 - res : res >= 100 ? 99 : res; /* 0, 1; given up: 101 ..; no refinement: 99 */
        if (slot > 127) slot = 127;
        by_res_n[slot]++;
        for (int k = 0; k < nm; k++) {
            by_res_tot[k][slot].px16 += sc[k].px16;
            by_res_tot[k][slot].px8 += sc[k].px8;
            by_res_tot[k][slot].sum += sc[k].sum;
        }
        for (int k = 1; k < nm; k++)
            if (sc[k].px16 > sc[0].px16 || sc[k].sum > sc[0].sum + sc[0].sum / 50 + 200) {
                worse[k]++;
                worse_px[k] += sc[k].px16 > sc[0].px16 ? sc[k].px16 - sc[0].px16 : 0;
            }
        if (!quiet) {
            printf("%-22s m %5u res %3d", tag, t.h.n_trans, res);
            for (int k = 0; k < nm; k++)
                printf(" | m%d px16 %6llu px8 %6llu sum %9llu", modes[k], (unsigned long long)sc[k].px16,
                       (unsigned long long)sc[k].px8, (unsigned long long)sc[k].sum);
            if (lcur[0]) printf(" | local slots %u exact %u moved %u cut %u", lcur[0], lcur[1], lcur[2], lcur[3]);
            printf("\n");
        }
        done++;
        free(ord);
        tsd_free(&t);
    }
    printf("tsort_acc: %d frames\n", done);
    for (int k = 0; k < nm; k++)
        printf("  mode %d: px16 %llu px8 %llu sum %llu\n", modes[k], (unsigned long long)tot[k].px16,
               (unsigned long long)tot[k].px8, (unsigned long long)tot[k].sum);
    for (int k = 0; k < nm; k++) /* rdtsc ticks (not scaled: about 3.9 GHz on the dev PC); a first look at the cost only */
        printf("  mode %d: ordering time %.1f Mticks per %d frames (%.0f kticks per frame)\n", modes[k], (double)ticks[k] / 1e6,
               done, done ? (double)ticks[k] / 1e3 / done : 0.0);
    for (int k = 1; k < nm; k++)
        printf("  mode %d worse than mode %d: %llu frames (+%llu px16)\n", modes[k], modes[0], (unsigned long long)worse[k],
               (unsigned long long)worse_px[k]);
    if (lframes)
        printf("  local pairs (mode %d): %llu frames, per frame window slots %llu exact tests %llu moved %llu; max %u slots, %u"
               " exact; %llu frames cut at the work limit\n",
               modes[nm - 1], (unsigned long long)lframes, (unsigned long long)(lsum[0] / lframes),
               (unsigned long long)(lsum[1] / lframes), (unsigned long long)(lsum[2] / lframes), lmax[0], lmax[1],
               (unsigned long long)lcut);
    if (lframes)
        printf("  local pairs per frame, how they ended: no shared pixel %llu, crossing %llu, in front %llu, behind %llu"
               " (in front by the z ranges alone %llu)\n",
               (unsigned long long)(ldet[0] / lframes), (unsigned long long)(ldet[1] / lframes), (unsigned long long)(ldet[2] / lframes),
               (unsigned long long)(ldet[3] / lframes), (unsigned long long)(ldet[4] / lframes));
    printf("  by the refinement's result in mode %d (frames, then px16 per mode):\n", modes[nm - 1]);
    for (int s = 0; s < 128; s++)
        if (by_res_n[s]) {
            int r = s >= 101 ? 100 - s : s;
            printf("    result %3d%s: %llu frames", s == 99 ? 100 : r, s == 99 ? " (no refinement)" : "", (unsigned long long)by_res_n[s]);
            for (int k = 0; k < nm; k++) printf(" | m%d %llu", modes[k], (unsigned long long)by_res_tot[k][s].px16);
            printf("\n");
        }
    return 0;
}

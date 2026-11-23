/* Exactness and speed check of the STARTRENDER draw order (host only).
 *
 * Built in place of source/core/video/ta.c, which it includes with TA_SORT_CHECK
 * (the host runner's sources otherwise):
 *   S="$(find source/core -name '[a-z]*.c' | grep -v /ta.c) $(ls source/recomp/[a-z]*.c source/platform/host/[a-z]*.c)"
 *   clang -O2 -g -std=c11 -ffp-contract=off -Isource $S tools/research/ta_sort_check.c -o build/hostq/sortcheck.exe
 *   SA_FTZ=1 SA_NO_RENDER=1 SA_REPLAY=build/trace/play3_log.txt build/hostq/sortcheck.exe <content> <gdi> 31835
 * SA_TSORT=0|1|2|3 picks the mode as in the runner (ta.c "Draw order"; default 2).
 *
 * At every STARTRENDER it builds the key order again with order_qsort (three
 * passes over the triangles and qsort with cmp_trans) and with order_radix,
 * compares both full arrays and times both with rdtsc, alternating which one
 * runs first. It classifies every translucent depth (NaN, infinite, zero, -0,
 * denormal, negative) and counts the neighbours whose depths are equal, so the
 * index order decides them.
 *   The cull (modes 1-3): every translucent triangle of the frame is tested
 * again with float compares (all corners x < 0, or x > Wc, or the same in y;
 * Wc, Hc = the render area, at least 640 x 480): the order must hold exactly
 * the triangles that test fails for.
 *   The refinement (modes 2 and 3, auto-sort frames, > 1 translucent triangle):
 * gs_refine runs again on a copy of the qsort key order (timed). The frame's
 * order must equal opaque + punch-through + that result, the result must be a
 * permutation of the key order, and equal to it whenever gs_refine gave up
 * (result < 0) or kept it (0); every kept edge that was not dropped to break a
 * cycle must have its source placed before its destination (ta.c counts the
 * ones that are not, under TA_SORT_CHECK). Without the refinement (modes 0, 1)
 * the frame's order must equal the key order. The report also counts the
 * changes between a repaired render and a given-up one in consecutive renders
 * (a repair that blinks).
 *   The local-pair pass (gs_local, modes 2 and 3, g_ta_tlocal / SA_TLOCAL): runs again on a copy of the refined
 * order (timed alone); the frame's order must be its result; its result must be a permutation, the same twice, and
 * for every pair it swapped the mover must not lie in front of the other at every shared pixel centre (a test by
 * pixel centres of 64 or more, not by corners as the pass does it); the synthetic screen frames get the same check.
 *   SA_SORT_LOG=path writes a line per refinement call (field, result, size,
 * work and the table counts; the file's first line names the columns), for
 * the per-scene counts of repaired, kept and given-up renders.
 *   SA_SORT_DUMP=dir SA_SORT_DUMP_AT=items saves the frames the items pick
 * (A, A-B: fields; rR[:N]: the first N refinement calls with result R;
 * eK[:N]: every K-th call that found a violation) in tools/research/tsort_dump.h's
 * format, which tools/research/tsort_acc.c renders again with each mode and scores
 * against the per-pixel reference.
 *   SA_SORT_SELFTEST=<frames> also runs that many synthetic frames at the
 * first render: z values from pools with many ties, +-0, denormals,
 * infinities, negatives and random bit patterns (depths without NaN, compared
 * with qsort), frames with NaN depths (compared with the documented order:
 * NaN first in index order, then the rest as qsort sorts them), and screen
 * frames for the refinement: random triangles of every size, slivers,
 * degenerate and NaN corners, equal depths, and one kind per limit (more than
 * GS_M triangles, more than GS_K hits at a sample, the work, edge, probe and
 * hit tables, a render area wider than GS_NS samples) and for a cycle, each
 * checked to end as intended (permutation, the same result twice, the key
 * order kept on every give-up), and the depth plane of a triangle with
 * corners millions of pixels away. A summary, with the outcomes per kind, is
 * printed at exit. */
#define TA_SORT_CHECK
#include "../../source/core/video/ta.c"

#include <float.h>
#include <intrin.h>
#include <math.h>
#include <stdio.h>
#include <time.h>

#include "tsort_dump.h"

enum { SG_RANDOM0, SG_RANDOM1, SG_RANDOM2, SG_NEAR, SG_DEGEN, SG_EQUAL, SG_PILE, SG_MANY, SG_DEEP, SG_WORK, SG_EDGES,
       SG_PROBES, SG_HITS, SG_WIDE, SG_CYCLE, SG_KINDS };
static const char *sg_name(int kind) {
    static const char *n[SG_KINDS] = {"random", "random (2)", "random (3)", "near-clipped", "degenerate", "equal-depth", "pile",
                                      "many (m > GS_M)", "deep (hits > GS_K at a sample)", "work (> GS_WORK)",
                                      "edges (> GS_EDGES)", "probes (> GS_PROBES)", "hits (> GS_HITS)",
                                      "wide area (> GS_NS samples)", "cycle"};
    return n[kind];
}

static struct {
    u64 renders, sorted, presort, tris, trans, mismatch, frame_mismatch, fallback;
    u64 key_nan, key_inf, key_zero, key_negzero, key_denorm, key_eq0, key_neg, ties;
    u64 outside, clamped; /* translucent triangles reaching outside the render area; depth != corner sum */
    u64 trans_all, culled, cull_bad; /* translucent before the cull, culled, cull test disagreements */
    u64 passes[5];
    u64 cyc_old, cyc_new, cyc_old_sorted, cyc_new_sorted;
    u64 g_frames, g_res[16], g_moved, g_perm_bad, g_kept_bad, g_cyc, g_cyc_max, g_edge_bad, g_cycles, g_cut;
    u32 g_max_m, g_max_work, g_max_hits, g_max_edges, g_max_probes, g_max_cyc_m;
    u32 max_tris, max_trans, buf_grows, last_cap;
    u64 st_frames, st_tris, st_trans, st_mismatch, st_nan_frames, st_nan_mismatch;
    u64 sg_frames, sg_res[16], sg_bad;
    u32 sg_plane_n;
    double sg_plane_new, sg_plane_old;
    u64 sg_kind_n[SG_KINDS], sg_kind_res[SG_KINDS][16], sg_kind_bad[SG_KINDS], sg_kind_cut[SG_KINDS], sg_kind_scc[SG_KINDS],
        sg_kind_skip[SG_KINDS];
    u64 l_frames, l_moved_frames, l_moved, l_cyc, l_cyc_max, l_perm_bad, l_det_bad, l_rule_bad, l_cut, l_slots, l_exact, l_pairs;
    u32 l_max_slots, l_max_exact, l_max_cyc_m;
    u64 l_mixed;                     /* pairs that went through gs_pair_clip */
    u32 l_max_mixed;
    u64 *l_lc;                       /* the time of every frame's local pass (rdtsc), for the percentiles */
    size_t l_lc_n, l_lc_cap;
    u64 sg_kind_lmax[SG_KINDS], sg_kind_lsum[SG_KINDS], sg_kind_lclip[SG_KINDS], sg_kind_lcut[SG_KINDS]; /* the local pass on the synthetic frames */
    u32 sg_kind_lclipmax[SG_KINDS];
    u64 sw_calls, sw_rg, sw_rg_big; /* refinement calls; repaired <-> given-up changes between consecutive renders */
    int sw_prev;                    /* the previous render's class: 'R' repaired, 'K' kept, 'G' given up, 'N' no call */
    u32 sw_prev_moved;
    u64 tsc0;
    struct timespec ts0;
} g_sc;

static u32 *g_sc_ref, *g_sc_alt, *g_sc_tmp, *g_sc_tmp2, *g_sc_tmp3;
static u32 g_sc_cap;
static FILE *g_sc_log; /* SA_SORT_LOG=path: one line per refinement call */

/* The game's default is the pass off; this check runs it unless SA_TLOCAL says otherwise (the host's main.c reads it later). */
static void __attribute__((constructor)) sc_tlocal_default(void) { g_ta_tlocal = 1; }

static int cmp_u64(const void *pa, const void *pb) {
    const u64 a = *(const u64 *)pa, b = *(const u64 *)pb;
    return a < b ? -1 : a > b;
}

/* SA_SORT_DUMP=dir, SA_SORT_DUMP_AT=item,item,...: frame dumps (tsort_dump.h) of the renders the items pick, for
 * tools/research/tsort_acc.c. Items: A or A-B, the renders of those fields (inclusive, the field numbering of the scene
 * maps); rR[:N], the first N (default 10) refinement calls that gave result R (GsStats.result: -9 cycle, 0 kept,
 * 1 refined, ...); eK[:N], every K-th refinement call that found a violation (up to N, default 1000). */
typedef struct ScDumpItem { int kind; long a, b, n, seen, done; } ScDumpItem; /* kind: 0 fields, 1 result, 2 every */
static ScDumpItem g_sc_dump_item[1024];
static int g_sc_dump_n;
static const char *g_sc_dump_dir;

static void sc_dump_parse(const char *dir, const char *at) {
    g_sc_dump_dir = dir;
    for (const char *p = at; p && *p && g_sc_dump_n < 1024;) {
        ScDumpItem *it = &g_sc_dump_item[g_sc_dump_n];
        char *e;
        memset(it, 0, sizeof *it);
        if (*p == 'r' || *p == 'e') {
            it->kind = *p == 'r' ? 1 : 2;
            it->a = strtol(p + 1, &e, 10);
            it->n = it->kind == 1 ? 10 : 1000;
            if (*e == ':') it->n = strtol(e + 1, &e, 10);
        } else {
            it->a = it->b = strtol(p, &e, 10);
            if (*e == '-') it->b = strtol(e + 1, &e, 10);
        }
        if (e == p) break;
        g_sc_dump_n++;
        p = e;
        while (*p == ',' || *p == ' ') p++;
    }
}

/* Does the render (field, result res, 1000: no refinement call; violations viol) get dumped? */
static int sc_dump_wanted(long field, int res, u32 viol) {
    int want = 0;
    for (int i = 0; i < g_sc_dump_n; i++) {
        ScDumpItem *it = &g_sc_dump_item[i];
        if (it->kind == 0) want |= field >= it->a && field <= it->b;
        else if (res == 1000) continue;
        else if (it->kind == 1) {
            if (res == it->a && it->done < it->n) { it->done++; want = 1; }
        } else if (viol > 0) {
            if (it->seen++ % (it->a > 0 ? it->a : 1) == 0 && it->done < it->n) { it->done++; want = 1; }
        }
    }
    return want;
}

static void sc_dump(const u32 *order, const u32 counts[3], long field, u64 render, int res) {
    PvrFrame f = g_frame;
    f.n_opaque = counts[0];
    f.n_punch = counts[1];
    f.n_trans = counts[2];
    f.order = order;
    read_background(&f);
    char path[600];
    snprintf(path, sizeof path, "%s/tsd_%05ld_r%llu.bin", g_sc_dump_dir, field, (unsigned long long)render);
    if (!tsd_write(path, &f, (u32)field, (u32)render, res)) fprintf(stderr, "sortcheck: cannot write %s\n", path);
}

static void sc_fit(u32 n) {
    if (n <= g_sc_cap) return;
    g_sc_ref = (u32 *)realloc(g_sc_ref, (size_t)n * 4);
    g_sc_alt = (u32 *)realloc(g_sc_alt, (size_t)n * 4);
    g_sc_tmp = (u32 *)realloc(g_sc_tmp, (size_t)n * 4);
    g_sc_tmp2 = (u32 *)realloc(g_sc_tmp2, (size_t)n * 4);
    g_sc_tmp3 = (u32 *)realloc(g_sc_tmp3, (size_t)n * 4);
    if (!g_sc_ref || !g_sc_alt || !g_sc_tmp || !g_sc_tmp2 || !g_sc_tmp3) { fprintf(stderr, "sortcheck: out of memory\n"); exit(3); }
    g_sc_cap = n;
}

/* the depth both orders sort by (trans_depth: the corner sum, or the visible
 * part's for a triangle that reaches outside the render area) */
static f32 sc_sum(const PvrVert *verts, u32 t) { return trans_depth(&verts[t * 3]); }

/* the cull with float compares (ta.c tri_offscreen does it on the bits) */
static int sc_offscreen(const PvrVert *v) {
    const f32 wc = u2f(g_cull_wb), hc = u2f(g_cull_hb);
    return (v[0].x < 0.0f && v[1].x < 0.0f && v[2].x < 0.0f) || (v[0].x > wc && v[1].x > wc && v[2].x > wc) ||
           (v[0].y < 0.0f && v[1].y < 0.0f && v[2].y < 0.0f) || (v[0].y > hc && v[1].y > hc && v[2].y > hc);
}

static int res_slot(int r) { return r < -9 ? 15 : r + 9; } /* GS_CYCLE (-9) .. GS_REFINED (1) */

static const char *res_name(int slot) {
    static const char *n[] = {"cycle", "over-probes", "over-work", "edges-full", "too-deep", "hits-full",
                              "too-wide", "too-many", "no-memory", "kept", "refined"};
    return slot <= 10 ? n[slot] : "?";
}

static void sc_report(void) {
    struct timespec ts1;
    timespec_get(&ts1, TIME_UTC);
    double secs = (double)(ts1.tv_sec - g_sc.ts0.tv_sec) + (double)(ts1.tv_nsec - g_sc.ts0.tv_nsec) * 1e-9;
    double tsc_hz = secs > 0 ? (double)(__rdtsc() - g_sc.tsc0) / secs : 0.0;
    double us = tsc_hz > 0 ? 1e6 / tsc_hz : 0.0;
    printf("sortcheck: mode %d; renders %llu (auto-sort with > 1 translucent: %llu, presort mode: %llu), triangles %llu, "
           "translucent %llu, max %u triangles / %u translucent per render\n",
           g_sort_mode, (unsigned long long)g_sc.renders, (unsigned long long)g_sc.sorted,
           (unsigned long long)g_sc.presort, (unsigned long long)g_sc.tris, (unsigned long long)g_sc.trans,
           g_sc.max_tris, g_sc.max_trans);
    printf("sortcheck: mismatches %llu (radix vs qsort renders), %llu (frame order vs expected), qsort fallbacks %llu, "
           "sort buffer allocations %u (capacity %u items)\n",
           (unsigned long long)g_sc.mismatch, (unsigned long long)g_sc.frame_mismatch,
           (unsigned long long)g_sc.fallback, g_sc.buf_grows, g_sc.last_cap);
    printf("sortcheck: cull: %llu of %llu translucent triangles culled (%.1f%%), %llu disagreements with the float test\n",
           (unsigned long long)g_sc.culled, (unsigned long long)g_sc.trans_all,
           g_sc.trans_all ? 100.0 * (double)g_sc.culled / (double)g_sc.trans_all : 0.0, (unsigned long long)g_sc.cull_bad);
    printf("sortcheck: translucent depths: NaN %llu, infinite %llu, zero %llu (of them -0 %llu), denormal %llu, "
           "== 0.0f %llu, negative %llu; equal-depth neighbours (index order decides) %llu\n",
           (unsigned long long)g_sc.key_nan, (unsigned long long)g_sc.key_inf, (unsigned long long)g_sc.key_zero,
           (unsigned long long)g_sc.key_negzero, (unsigned long long)g_sc.key_denorm, (unsigned long long)g_sc.key_eq0,
           (unsigned long long)g_sc.key_neg, (unsigned long long)g_sc.ties);
    printf("sortcheck: translucent triangles reaching outside the render area %llu, depth other than the corner sum "
           "%llu\n",
           (unsigned long long)g_sc.outside, (unsigned long long)g_sc.clamped);
    printf("sortcheck: radix passes per sorted render: 0:%llu 1:%llu 2:%llu 3:%llu 4:%llu\n",
           (unsigned long long)g_sc.passes[0], (unsigned long long)g_sc.passes[1], (unsigned long long)g_sc.passes[2],
           (unsigned long long)g_sc.passes[3], (unsigned long long)g_sc.passes[4]);
    if (g_sc.renders)
        printf("sortcheck: key order time per render (warm, rdtsc %.0f MHz): qsort %.1f us, radix %.1f us (x%.1f); "
               "sorted renders: qsort %.1f us, radix %.1f us (x%.1f)\n",
               tsc_hz / 1e6, g_sc.cyc_old * us / g_sc.renders, g_sc.cyc_new * us / g_sc.renders,
               g_sc.cyc_new ? (double)g_sc.cyc_old / g_sc.cyc_new : 0.0,
               g_sc.sorted ? g_sc.cyc_old_sorted * us / g_sc.sorted : 0.0,
               g_sc.sorted ? g_sc.cyc_new_sorted * us / g_sc.sorted : 0.0,
               g_sc.cyc_new_sorted ? (double)g_sc.cyc_old_sorted / g_sc.cyc_new_sorted : 0.0);
    if (g_sc.g_frames) {
        printf("sortcheck: refinement: %llu frames:", (unsigned long long)g_sc.g_frames);
        for (int i = 0; i < 16; i++)
            if (g_sc.g_res[i]) printf(" %s %llu", res_name(i), (unsigned long long)g_sc.g_res[i]);
        printf("; %llu positions moved; permutation errors %llu, changed order on keep/give-up %llu, kept edges "
               "not satisfied %llu; cycles broken in %llu frames, sampling cut short in %llu\n",
               (unsigned long long)g_sc.g_moved, (unsigned long long)g_sc.g_perm_bad, (unsigned long long)g_sc.g_kept_bad,
               (unsigned long long)g_sc.g_edge_bad, (unsigned long long)g_sc.g_cycles, (unsigned long long)g_sc.g_cut);
        printf("sortcheck: refinement maxima: m %u, work %u of %u + %u, hits %u of %u, edges %u of %u, probes %u of %u; "
               "time %.1f us per frame (max %.1f us, at m %u)\n",
               g_sc.g_max_m, g_sc.g_max_work, GS_WORK, GS_WORK_B, g_sc.g_max_hits, GS_HITS, g_sc.g_max_edges, GS_EDGES,
               g_sc.g_max_probes, GS_PROBES, g_sc.g_cyc * us / g_sc.g_frames, g_sc.g_cyc_max * us, g_sc.g_max_cyc_m);
        printf("sortcheck: refinement switches: repaired <-> given up between consecutive renders %llu (%llu with 8 or "
               "more positions moved in the repaired one)\n",
               (unsigned long long)g_sc.sw_rg, (unsigned long long)g_sc.sw_rg_big);
    }
    if (g_sc.l_frames) {
        printf("sortcheck: local pairs: %llu frames, %llu with a move (%llu triangles moved, %llu swapped pairs checked by pixel "
               "centres), %llu cut at the work limit; failures: not deterministic %llu, not a permutation %llu, a swapped pair "
               "the mover lies in front of %llu\n",
               (unsigned long long)g_sc.l_frames, (unsigned long long)g_sc.l_moved_frames, (unsigned long long)g_sc.l_moved,
               (unsigned long long)g_sc.l_pairs, (unsigned long long)g_sc.l_cut, (unsigned long long)g_sc.l_det_bad,
               (unsigned long long)g_sc.l_perm_bad, (unsigned long long)g_sc.l_rule_bad);
        printf("sortcheck: local pairs per frame: %.0f window slots, %.0f pairs whose boxes meet, %.1f triangles moved; max %u "
               "slots, %u pairs; time %.1f us per frame (max %.1f us, at m %u)\n",
               (double)g_sc.l_slots / (double)g_sc.l_frames, (double)g_sc.l_exact / (double)g_sc.l_frames,
               (double)g_sc.l_moved / (double)g_sc.l_frames, g_sc.l_max_slots, g_sc.l_max_exact,
               g_sc.l_cyc * us / (double)g_sc.l_frames, g_sc.l_cyc_max * us, g_sc.l_max_cyc_m);
        if (g_sc.l_lc_n) { /* the time of the pass per frame: where the slow frames are */
            qsort(g_sc.l_lc, g_sc.l_lc_n, sizeof(u64), cmp_u64);
            const size_t n = g_sc.l_lc_n;
            u64 over = 0;
            for (size_t i = 0; i < n; i++) over += g_sc.l_lc[i] * us > 300.0;
            printf("sortcheck: local pairs time per frame: median %.1f us, 90%% %.1f, 99%% %.1f, 99.9%% %.1f, max %.1f; %llu frames over 300 us; "
                   "pairs through gs_pair_clip %.1f per frame (max %u)\n",
                   g_sc.l_lc[n / 2] * us, g_sc.l_lc[n * 90 / 100] * us, g_sc.l_lc[n * 99 / 100] * us, g_sc.l_lc[n * 999 / 1000] * us,
                   g_sc.l_lc[n - 1] * us, (unsigned long long)over, (double)g_sc.l_mixed / (double)g_sc.l_frames, g_sc.l_max_mixed);
        }
    }
    if (g_sc_log) fclose(g_sc_log);
    if (g_sc.st_frames)
        printf("sortcheck: self-test %llu frames, %llu triangles, %llu translucent: %llu mismatches; "
               "NaN frames %llu: %llu mismatches\n",
               (unsigned long long)g_sc.st_frames, (unsigned long long)g_sc.st_tris,
               (unsigned long long)g_sc.st_trans, (unsigned long long)g_sc.st_mismatch,
               (unsigned long long)g_sc.st_nan_frames, (unsigned long long)g_sc.st_nan_mismatch);
    if (g_sc.sg_frames) {
        printf("sortcheck: refinement self-test %llu frames:", (unsigned long long)g_sc.sg_frames);
        for (int i = 0; i < 16; i++)
            if (g_sc.sg_res[i]) printf(" %s %llu", res_name(i), (unsigned long long)g_sc.sg_res[i]);
        printf("; %llu failures\n", (unsigned long long)g_sc.sg_bad);
        printf("sortcheck:   wide plane (corners millions of pixels away): %u sample depths, worst relative error %.2g with the "
               "double plane, %.2g with the float plane it replaced\n",
               g_sc.sg_plane_n, g_sc.sg_plane_new, g_sc.sg_plane_old);
        for (int k = 0; k < SG_KINDS; k++) {
            if (!g_sc.sg_kind_n[k]) continue;
            printf("sortcheck:   %-32s %4llu frames:", sg_name(k), (unsigned long long)g_sc.sg_kind_n[k]);
            for (int i = 0; i < 16; i++)
                if (g_sc.sg_kind_res[k][i]) printf(" %s %llu", res_name(i), (unsigned long long)g_sc.sg_kind_res[k][i]);
            printf("; sampling cut short %llu, edges left out %llu, cycles broken %llu, %llu failures",
                   (unsigned long long)g_sc.sg_kind_cut[k], (unsigned long long)g_sc.sg_kind_skip[k],
                   (unsigned long long)g_sc.sg_kind_scc[k], (unsigned long long)g_sc.sg_kind_bad[k]);
            if (local_wanted())
                printf("; local pass %.0f us mean, %.0f max, %llu cut at the work limit, clip calls %.0f mean (max %u)",
                       (double)g_sc.sg_kind_lsum[k] * us / (double)g_sc.sg_kind_n[k], g_sc.sg_kind_lmax[k] * us,
                       (unsigned long long)g_sc.sg_kind_lcut[k], (double)g_sc.sg_kind_lclip[k] / (double)g_sc.sg_kind_n[k],
                       g_sc.sg_kind_lclipmax[k]);
            printf("\n");
        }
    }
    fflush(stdout);
}

/* ---- synthetic frames ---------------------------------------------------- */

static u32 g_rng = 0x12345678u;
static u32 rnd(void) {
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return g_rng;
}

static f32 st_z(int dist) {
    static const f32 pool[] = {0.0f, -0.0f, 1e-40f, -1e-40f, 1.0f, -1.0f, INFINITY, -INFINITY,
                               0.5f, 2.0f, FLT_MIN, -FLT_MIN, 3.0f, 0.25f, FLT_MAX, -FLT_MAX};
    switch (dist) {
    case 0: return pool[rnd() % 16];
    case 1: { /* any bit pattern but NaN */
        u32 b;
        do b = rnd(); while ((b & 0x7FFFFFFFu) > 0x7F800000u);
        return u2f(b);
    }
    case 2: return (f32)((rnd() >> 8) + 1) * (1.0f / 16777216.0f); /* 1/w-like, (0, 1] */
    case 3: return u2f(0x3F800000u + rnd() % 8); /* close to 1: ties and rounding */
    case 4: { /* tiny: denormals and the smallest normals, both signs */
        u32 b = rnd() % 0x01000000u;
        return u2f(b | (rnd() & 0x80000000u));
    }
    default: { /* game-like with zeros and negatives mixed in */
        u32 r = rnd() % 10;
        if (r == 0) return 0.0f;
        if (r == 1) return -0.0f;
        f32 z = (f32)(rnd() % 100000) * 1e-5f;
        return r == 2 ? -z : z;
    }
    }
}

static int cmp_u32(const void *pa, const void *pb) {
    u32 a = *(const u32 *)pa, b = *(const u32 *)pb;
    return a < b ? -1 : a > b;
}

static void st_frame(int it) {
    u32 nt = it % 10 == 0 ? (u32)(it / 10 % 6) : 1 + rnd() % 6000;
    int dist = it % 6, nan_frame = it % 7 == 3;
    static PvrPoly polys[4];
    static const u8 lists[4] = {PVR_LIST_OPAQUE, PVR_LIST_PUNCH, PVR_LIST_TRANS, 6};
    for (int i = 0; i < 4; i++) polys[i].list = lists[i];
    u32 *tri_poly = (u32 *)malloc((size_t)(nt + 1) * 4);
    PvrVert *verts = (PvrVert *)calloc((size_t)nt * 3 + 3, sizeof(PvrVert));
    u32 p = 2;
    for (u32 t = 0; t < nt; t++) {
        if (rnd() % 4 == 0) p = rnd() % 8 < 5 ? 2 : rnd() % 4; /* runs, mostly translucent */
        tri_poly[t] = p;
        for (;;) {
            for (int k = 0; k < 3; k++) verts[t * 3 + k].z = st_z(dist);
            if (nan_frame && rnd() % 16 == 0) verts[t * 3 + rnd() % 3].z = u2f(rnd() & 1 ? 0x7FC00000u : 0xFFC00001u);
            f32 s = sc_sum(verts, t);
            if (s == s || nan_frame) break;
        }
    }
    TaCtx fake;
    memset(&fake, 0, sizeof(fake));
    fake.polys = polys;
    fake.npolys = 4;
    fake.verts = verts;
    fake.tri_poly = tri_poly;
    fake.ntris = nt;
    sc_fit(nt + 1);
    int sort = it % 13 != 5;
    u32 cn[3], co[3];
    if (!sort_buf_fit(nt)) { fprintf(stderr, "sortcheck: no sort buffer\n"); exit(3); }
    order_radix(&fake, sort, g_sc_alt, cn);
    order_qsort(&fake, sort, g_sc_ref, co);
    u32 total = co[0] + co[1] + co[2];
    int bad = memcmp(cn, co, sizeof(co)) != 0;
    if (!bad && nan_frame && sort && co[2] > 1) {
        /* expected: NaN depths first in index order, then qsort over the others */
        u32 *tr = g_sc_ref + co[0] + co[1], n = co[2], m = 0;
        u32 *tmp = (u32 *)malloc((size_t)n * 4 + 4), nn = 0;
        for (u32 i = 0; i < n; i++) {
            f32 s = sc_sum(verts, tr[i]);
            if (s != s) tmp[nn++] = tr[i];
        }
        for (u32 i = 0; i < n; i++) {
            f32 s = sc_sum(verts, tr[i]);
            if (s == s) tmp[nn + m++] = tr[i];
        }
        /* qsort permuted the indices: back to index order in each group */
        qsort(tmp, nn, 4, cmp_u32);
        u32 *rest = tmp + nn;
        qsort(rest, m, 4, cmp_u32);
        g_sort_verts = verts;
        qsort(rest, m, 4, cmp_trans);
        memcpy(tr, tmp, (size_t)n * 4);
        free(tmp);
        g_sc.st_nan_frames++;
        if (memcmp(g_sc_ref, g_sc_alt, (size_t)total * 4)) { g_sc.st_nan_mismatch++; bad = 1; }
    } else if (!bad) {
        bad = memcmp(g_sc_ref, g_sc_alt, (size_t)total * 4) != 0;
        if (bad) g_sc.st_mismatch++;
    } else {
        g_sc.st_mismatch++;
    }
    if (bad && g_sc.st_mismatch + g_sc.st_nan_mismatch <= 5)
        fprintf(stderr, "sortcheck: self-test frame %d (dist %d, %u triangles, nan %d, sort %d) differs\n", it, dist, nt,
                nan_frame, sort);
    g_sc.st_frames++;
    g_sc.st_tris += nt;
    g_sc.st_trans += co[2];
    free(tri_poly);
    free(verts);
}

/* The local-pair pass's checks on the refined order in[0..m) (translucent, m > 1): a permutation, the same result
 * twice, and for every pair it swapped (a before b going in, b before a coming out, so that b moved) b must not
 * lie in front of a at every pixel centre the two share: a test by pixel centres, not by corners as the pass
 * does it. Leaves the pass's order in out. *bad = 0, or 1 not deterministic, 2 not a permutation, 3 a swapped pair
 * that b lies in front of. Returns the number of swapped pairs. */
static u32 sc_local_check(const PvrVert *verts, const u32 *in, u32 m, u32 *out, int *bad) {
    *bad = 0;
    u32 *out2 = (u32 *)malloc((size_t)m * 4), *srt = (u32 *)malloc((size_t)m * 4);
    memcpy(out, in, (size_t)m * 4);
    gs_local(verts, out, m, (int)g_sort_w, (int)g_sort_h);
    memcpy(out2, in, (size_t)m * 4);
    gs_local(verts, out2, m, (int)g_sort_w, (int)g_sort_h);
    if (memcmp(out, out2, (size_t)m * 4)) *bad = 1;
    memcpy(out2, out, (size_t)m * 4);
    memcpy(srt, in, (size_t)m * 4);
    qsort(out2, m, 4, cmp_u32);
    qsort(srt, m, 4, cmp_u32);
    if (memcmp(out2, srt, (size_t)m * 4)) *bad = 2;
    free(out2);
    free(srt);
    if (*bad || !memcmp(in, out, (size_t)m * 4)) return 0;
    u32 hi = 0;
    for (u32 i = 0; i < m; i++) if (in[i] >= hi) hi = in[i] + 1;
    u32 *pos = (u32 *)malloc((size_t)hi * 4);
    for (u32 i = 0; i < m; i++) pos[in[i]] = i;
    u32 pairs = 0;
    for (u32 k = 0; k < m; k++) {
        const u32 tb = out[k];
        if (pos[tb] <= k) continue; /* not moved forward */
        const PvrVert *vb = &verts[tb * 3];
        for (u32 k2 = k + 1; k2 < m && k2 <= k + 64; k2++) {
            const u32 ta = out[k2];
            if (pos[ta] >= pos[tb]) continue; /* a was not before b: the pair kept its order */
            pairs++;
            const PvrVert *va = &verts[ta * 3];
            const f32 aa = (va[1].x - va[0].x) * (va[2].y - va[0].y) - (va[2].x - va[0].x) * (va[1].y - va[0].y);
            const f32 ab = (vb[1].x - vb[0].x) * (vb[2].y - vb[0].y) - (vb[2].x - vb[0].x) * (vb[1].y - vb[0].y);
            if (aa == 0.0f || ab == 0.0f || !isfinite(aa) || !isfinite(ab)) continue;
            f32 x0 = fmaxf(fminf(va[0].x, fminf(va[1].x, va[2].x)), fminf(vb[0].x, fminf(vb[1].x, vb[2].x)));
            f32 x1 = fminf(fmaxf(va[0].x, fmaxf(va[1].x, va[2].x)), fmaxf(vb[0].x, fmaxf(vb[1].x, vb[2].x)));
            f32 y0 = fmaxf(fminf(va[0].y, fminf(va[1].y, va[2].y)), fminf(vb[0].y, fminf(vb[1].y, vb[2].y)));
            f32 y1 = fminf(fmaxf(va[0].y, fmaxf(va[1].y, va[2].y)), fmaxf(vb[0].y, fmaxf(vb[1].y, vb[2].y)));
            if (!(x0 < x1 && y0 < y1) || x1 < 0 || y1 < 0 || x0 > 640 || y0 > 480) continue;
            int ix0 = (int)fmaxf(floorf(x0), 0.0f), ix1 = (int)fminf(ceilf(x1), 640.0f);
            int iy0 = (int)fmaxf(floorf(y0), 0.0f), iy1 = (int)fminf(ceilf(y1), 480.0f);
            u32 shared = 0, b_front = 0;
            for (int y = iy0; y < iy1; y++)
                for (int x = ix0; x < ix1; x++) {
                    const f32 px = (f32)x + 0.5f, py = (f32)y + 0.5f;
                    const f32 a0 = ((va[1].x - px) * (va[2].y - py) - (va[2].x - px) * (va[1].y - py)) / aa;
                    const f32 a1 = ((va[2].x - px) * (va[0].y - py) - (va[0].x - px) * (va[2].y - py)) / aa;
                    const f32 b0 = ((vb[1].x - px) * (vb[2].y - py) - (vb[2].x - px) * (vb[1].y - py)) / ab;
                    const f32 b1 = ((vb[2].x - px) * (vb[0].y - py) - (vb[0].x - px) * (vb[2].y - py)) / ab;
                    if (a0 < 0 || a1 < 0 || a0 + a1 > 1 || b0 < 0 || b1 < 0 || b0 + b1 > 1) continue;
                    const f32 za = a0 * va[0].z + a1 * va[1].z + (1 - a0 - a1) * va[2].z;
                    const f32 zb = b0 * vb[0].z + b1 * vb[1].z + (1 - b0 - b1) * vb[2].z;
                    shared++;
                    b_front += zb > za * (1.0f + 3.0e-4f);
                }
            if (shared >= 64 && b_front == shared) { /* b lies in front of a at every shared pixel (of 64 or more: a sliver's few centres miss most of the overlap): it must not have passed it */
                *bad = 3;
                static int shown;
                if (shown++ < 6)
                    fprintf(stderr, "sortcheck: local check: tri %u (was at %u, now at %u) passed tri %u (was before it, now at %u); shared %u px, all in front\n"
                            "   a (%.1f,%.1f,%.6f) (%.1f,%.1f,%.6f) (%.1f,%.1f,%.6f)\n"
                            "   b (%.1f,%.1f,%.6f) (%.1f,%.1f,%.6f) (%.1f,%.1f,%.6f)\n",
                            tb, pos[tb], k, ta, k2, shared, va[0].x, va[0].y, va[0].z, va[1].x, va[1].y, va[1].z, va[2].x, va[2].y, va[2].z,
                            vb[0].x, vb[0].y, vb[0].z, vb[1].x, vb[1].y, vb[1].z, vb[2].x, vb[2].y, vb[2].z);
            }
        }
    }
    free(pos);
    return pairs;
}

/* The refinement's checks on one key order ord[0..m) (translucent, m > 1):
 * permutation, the same result twice, the key order kept on keep/give-up.
 * Leaves the refined order in out. Returns the result; *bad = 1 on a failure. */
static int sg_check(const PvrVert *verts, const u32 *ord, u32 m, u32 *out, u32 *out2, int *bad) {
    memcpy(out, ord, (size_t)m * 4);
    int r = gs_refine(verts, out, m, (int)g_sort_w, (int)g_sort_h);
    memcpy(out2, ord, (size_t)m * 4);
    int r2 = gs_refine(verts, out2, m, (int)g_sort_w, (int)g_sort_h);
    *bad = 0;
    if (r != r2 || memcmp(out, out2, (size_t)m * 4)) *bad = 1; /* not deterministic */
    if (r <= 0 && memcmp(out, ord, (size_t)m * 4)) *bad = 2;    /* changed the order on keep/give-up */
    memcpy(out2, out, (size_t)m * 4);
    u32 *k = (u32 *)malloc((size_t)m * 4);
    memcpy(k, ord, (size_t)m * 4);
    qsort(out2, m, 4, cmp_u32);
    qsort(k, m, 4, cmp_u32);
    if (memcmp(out2, k, (size_t)m * 4)) *bad = 3; /* not a permutation */
    free(k);
    return r;
}

/* Screen frames for the refinement, one kind each (SG_*): random triangles of every size on a 640 x 480 area (some
 * reaching far off screen, slivers, degenerate and NaN corners, equal depths) and, for every limit of the
 * refinement, a frame built to reach it, whose outcome is checked: the table or work limit that gives up
 * (SG_DEEP, SG_WORK, SG_EDGES, SG_PROBES, SG_MANY, SG_WIDE), the hit table that ends the sampling early (SG_HITS)
 * and the cycle that is broken (SG_CYCLE). Huge triangles are rare in the random kinds (1 in 256: one covers
 * every sample and fills the tables alone). */

/* A triangle around the sample (sx, sy): its corners on a circle of radius r (6 to 7.5) round a centre up to 3
 * pixels off the sample, which it contains, and the plane z = zs + gx dx + gy dy (dx, dy from the sample). The
 * sample's depth is zs; the corner sum, the key, is that of the centre: off by the gradient times the offset. */
static void sg_round(PvrVert *v, f32 sx, f32 sy, f32 zs, f32 gmax) {
    const f32 r = 6.0f + (f32)(rnd() % 16) * 0.1f, rot = (f32)(rnd() % 628) * 0.01f;
    const f32 jx = (f32)((int)(rnd() % 5) - 2), jy = (f32)((int)(rnd() % 5) - 2); /* (|offset| < r / 2: the sample is inside) */
    const f32 gx = ((f32)(rnd() % 2001) - 1000.0f) * 1e-3f * gmax, gy = ((f32)(rnd() % 2001) - 1000.0f) * 1e-3f * gmax;
    for (int k = 0; k < 3; k++) {
        const f32 a = rot + (f32)k * 2.0943951f;
        v[k].x = sx + jx + r * cosf(a);
        v[k].y = sy + jy + r * sinf(a);
        v[k].z = zs + gx * (v[k].x - sx) + gy * (v[k].y - sy);
    }
}

/* A needle through the sample (sx, sy) along x, 3 pixels thick, depth zs there, gradient gx along it. */
static void sg_needle(PvrVert *v, f32 sx, f32 sy, f32 zs, f32 gx) {
    const f32 jx = (f32)((int)(rnd() % 5) - 2);
    const f32 xs[3] = {sx - 9.0f + jx, sx + 9.0f + jx, sx - 9.0f + jx}, ys[3] = {sy - 1.5f, sy, sy + 1.5f};
    for (int k = 0; k < 3; k++) {
        v[k].x = xs[k];
        v[k].y = ys[k];
        v[k].z = zs + gx * (xs[k] - sx);
    }
}

/* A plane through the depths za, zb, zc at the points (xa, ya), (xb, yb), (xc, yc), at the corner (x, y). */
static f32 sg_plane(f32 x, f32 y, const f32 *px, const f32 *py, const f32 *pz) {
    const f32 d1x = px[1] - px[0], d1y = py[1] - py[0], d2x = px[2] - px[0], d2y = py[2] - py[0];
    const f32 det = d1x * d2y - d2x * d1y;
    const f32 a = ((pz[1] - pz[0]) * d2y - (pz[2] - pz[0]) * d1y) / det;
    const f32 b = ((pz[2] - pz[0]) * d1x - (pz[1] - pz[0]) * d2x) / det;
    return pz[0] + a * (x - px[0]) + b * (y - py[0]);
}

static void sg_frame(int it) {
    const int kind = it % SG_KINDS;
    u32 nt = kind == SG_MANY ? 8300 : kind == SG_PILE ? 2000 : kind == SG_DEEP ? 1100 : kind == SG_WORK ? 1000 :
             kind == SG_EDGES ? 160 : kind == SG_PROBES ? 420 : kind == SG_HITS ? 40 : kind == SG_CYCLE ? 36 :
             2 + rnd() % 1500;
    if (kind == SG_WIDE) nt = 2 + rnd() % 600;
    static PvrPoly polys[2];
    polys[0].list = PVR_LIST_TRANS;
    polys[1].list = PVR_LIST_OPAQUE;
    u32 *tri_poly = (u32 *)calloc((size_t)nt + 1, 4);
    PvrVert *verts = (PvrVert *)calloc((size_t)nt * 3 + 3, sizeof(PvrVert));
    const f32 sx = 232.5f, sy = 168.5f; /* a sample centre (16 gx + 8.5, 16 gy + 8.5) */
    for (u32 t = 0; t < nt; t++) {
        PvrVert *v = &verts[t * 3];
        tri_poly[t] = 0;
        if (kind == SG_DEEP || kind == SG_WORK) { /* k needles over the one sample, depths there random and unrelated to the keys */
            sg_needle(v, sx, sy, 100.0f + (f32)(rnd() % 7000) * 1e-3f, ((f32)(rnd() % 2001) - 1000.0f) * 2e-3f);
            continue;
        }
        if (kind == SG_MANY) { /* small triangles on the screen: 8,300 translucent ones, the cull keeps them all */
            const f32 cxx = 40.0f + (f32)(rnd() % 560), cyy = 40.0f + (f32)(rnd() % 400);
            v[0].x = cxx; v[0].y = cyy; v[1].x = cxx + 6.0f; v[1].y = cyy; v[2].x = cxx; v[2].y = cyy + 6.0f;
            v[0].z = v[1].z = v[2].z = (f32)(rnd() % 1000 + 1) * 1e-3f;
            continue;
        }
        if (kind == SG_EDGES) { /* two clusters of 80, each within 2% in depth, 2% or more apart */
            sg_round(v, sx, sy, (t & 1 ? 40.0f : 30.0f) * (1.0f + 0.015f * (f32)(rnd() % 1000) * 1e-3f), 3.0f); /* (the keys overlap) */
            continue;
        }
        if (kind == SG_PROBES) { /* 120 needles over the sample, then 300 specks beside it (no sample, nearest to it) */
            if (t < 120) {
                sg_needle(v, sx, sy, 0.2f + (f32)(rnd() % 7000) * 1e-4f, ((f32)(rnd() % 2001) - 1000.0f) * 3e-5f);
            } else {
                const f32 px = sx + (f32)((int)(rnd() % 5) - 2), py = sy + 7.0f + (f32)((int)(rnd() % 3) - 1);
                v[0].x = px; v[0].y = py;
                v[1].x = px + 1.5f; v[1].y = py;
                v[2].x = px; v[2].y = py + 1.5f;
                v[0].z = v[1].z = v[2].z = 0.2f + (f32)(rnd() % 7000) * 1e-4f;
            }
            continue;
        }
        if (kind == SG_HITS) { /* 40 triangles that each cover over half the screen: 26,000 hits for a table of 10,240 */
            v[0].x = -50.0f + (f32)(rnd() % 100);
            v[0].y = -50.0f + (f32)(rnd() % 100);
            v[1].x = 650.0f + (f32)(rnd() % 100);
            v[1].y = -50.0f + (f32)(rnd() % 100);
            v[2].x = -50.0f + (f32)(rnd() % 100);
            v[2].y = 490.0f + (f32)(rnd() % 100);
            for (int k = 0; k < 3; k++) v[k].z = (f32)(rnd() % 1000 + 1) * 1e-3f;
            continue;
        }
        if (kind == SG_CYCLE) {
            if (t < 3) { /* A, B, C: each pair in the order A < B < C at one sample, B < C < A at the next, C < A < B at the third */
                static const f32 px[3] = {104.5f, 360.5f, 200.5f}, py[3] = {104.5f, 120.5f, 360.5f};
                static const f32 zs[3][3] = {{0.2f, 0.4f, 0.6f}, {0.6f, 0.2f, 0.4f}, {0.4f, 0.6f, 0.2f}}; /* [triangle][sample] */
                static const f32 cx[3] = {-100.0f, 800.0f, -100.0f}, cy[3] = {-100.0f, -100.0f, 700.0f};
                for (int k = 0; k < 3; k++) {
                    v[k].x = cx[k];
                    v[k].y = cy[k];
                    v[k].z = sg_plane(cx[k], cy[k], px, py, zs[t]);
                }
            } else { /* more of them, small, among the three */
                const f32 cxx = (f32)(rnd() % 640), cyy = (f32)(rnd() % 480);
                sg_round(v, cxx, cyy, 0.1f + (f32)(rnd() % 8000) * 1e-4f, 0.002f);
            }
            continue;
        }
        u32 sz = kind == SG_PILE ? 640 : rnd() % 256 == 0 ? 2000 : rnd() % 32 == 0 ? 200 : 24;
        f32 cx = (f32)(rnd() % 800) - 80.0f, cy = (f32)(rnd() % 640) - 80.0f, z0 = (f32)(rnd() % 1000 + 1) * 1e-4f;
        if (kind == SG_EQUAL) z0 = 0.05f; /* equal depths everywhere */
        for (int k = 0; k < 3; k++) {
            v[k].x = cx + (f32)((int)(rnd() % (2 * sz + 1)) - (int)sz);
            v[k].y = cy + (f32)((int)(rnd() % (2 * sz + 1)) - (int)sz);
            v[k].z = kind == SG_EQUAL ? z0 : z0 * (0.8f + (f32)(rnd() % 400) * 1e-3f);
        }
        if (kind == SG_DEGEN && rnd() % 8 == 0) v[1] = v[0];                      /* degenerate */
        if (kind == SG_DEGEN && rnd() % 16 == 0) v[2].x = u2f(0x7FC00000u);       /* NaN corner */
        if (kind == SG_NEAR && rnd() % 4 == 0) { v[0].x = -3.0e6f; v[0].z = 1.0f; } /* near-plane clipped */
        tri_poly[t] = rnd() % 16 == 0 ? 1 : 0;
    }
    TaCtx fake;
    memset(&fake, 0, sizeof(fake));
    fake.polys = polys;
    fake.npolys = 2;
    fake.verts = verts;
    fake.tri_poly = tri_poly;
    fake.ntris = nt;
    sc_fit(nt + 1);
    u32 cn[3];
    if (!sort_buf_fit(nt < GS_MIN_ITEMS ? GS_MIN_ITEMS : nt)) { fprintf(stderr, "sortcheck: no sort buffer\n"); exit(3); }
    order_radix(&fake, 1, g_sc_alt, cn);
    if (cn[2] > 1) {
        const f32 sw = g_sort_w, sh = g_sort_h;
        if (kind == SG_WIDE) { g_sort_w = 1024.0f; g_sort_h = 512.0f; } /* 64 x 32 samples: more than GS_NS */
        int bad;
        int r = sg_check(verts, g_sc_alt + cn[0] + cn[1], cn[2], g_sc_tmp, g_sc_tmp2, &bad);
        const GsStats gs = g_gs;
        g_sort_w = sw;
        g_sort_h = sh;
        /* the outcome the kind is built for */
        if (!bad) {
            int ok = 1;
            switch (kind) {
            case SG_MANY: ok = r == GS_TOO_MANY; break;
            case SG_DEEP: ok = r == GS_TOO_DEEP; break;
            case SG_WORK: ok = r == GS_OVER_WORK; break;
            case SG_EDGES: ok = r >= 0 && gs.skip > 0; break;
            case SG_PROBES: ok = r == GS_OVER_PROBES; break;
            case SG_WIDE: ok = r == GS_TOO_WIDE; break;
            case SG_HITS: ok = gs.cut > 0 && r != GS_HITS_FULL; break;
            case SG_CYCLE: ok = r >= 0 && gs.scc >= 3 && gs.dropped >= 1; break;
            default: break;
            }
            if (!ok) bad = 4;
        }
        if (!bad && gs.order_bad) bad = 5; /* a kept edge the order does not satisfy */
        if (!bad && g_ta_tlocal) { /* the local-pair pass on the refined order: timed, then checked */
            int lb;
            memcpy(g_sc_tmp3, g_sc_tmp, (size_t)cn[2] * 4);
            const u64 l0 = __rdtsc();
            gs_local(verts, g_sc_tmp3, cn[2], (int)g_sort_w, (int)g_sort_h);
            const u64 lc = __rdtsc() - l0;
            g_sc.sg_kind_lsum[kind] += lc;
            if (lc > g_sc.sg_kind_lmax[kind]) g_sc.sg_kind_lmax[kind] = lc;
            g_sc.sg_kind_lcut[kind] += g_gl.stopped != 0;
            g_sc.sg_kind_lclip[kind] += g_gl.mixed;
            if (g_gl.mixed > g_sc.sg_kind_lclipmax[kind]) g_sc.sg_kind_lclipmax[kind] = g_gl.mixed;
            sc_local_check(verts, g_sc_tmp, cn[2], g_sc_tmp3, &lb);
            if (lb) bad = 6 + lb;
        }
        g_sc.sg_res[res_slot(r)]++;
        g_sc.sg_kind_n[kind]++;
        g_sc.sg_kind_res[kind][res_slot(r)]++;
        g_sc.sg_kind_cut[kind] += gs.cut != 0;
        g_sc.sg_kind_scc[kind] += gs.scc != 0;
        g_sc.sg_kind_skip[kind] += gs.skip != 0;
        if (bad) {
            g_sc.sg_bad++;
            g_sc.sg_kind_bad[kind]++;
            if (g_sc.sg_bad <= 20)
                fprintf(stderr, "sortcheck: refinement self-test frame %d (kind %d %s, m %u) failure %d (result %d, cut %u, scc %u, dropped %u, skip %u, hits %u, viol %u)\n",
                        it, kind, sg_name(kind), cn[2], bad, r, gs.cut, gs.scc, gs.dropped, gs.skip, gs.hits, gs.viol);
        }
        g_sc.sg_frames++;
    }
    free(tri_poly);
    free(verts);
}

/* The depth plane of a triangle with corners millions of pixels away (a sheet the near plane clips). The sample hits
 * of such a triangle are checked against the plane through its corners by barycentric weights in double (another
 * formula), and against the plane in float from the first corner, which the first version of the refinement used: there
 * the sheet's depths at the screen are the difference of terms thousands of times larger. Frame: the sheet (rank 0),
 * a speck in front of it (rank 1, so that the key order is right and the hits stay in the arena). */
static void sg_wide_plane(void) {
    static PvrVert v[6];
    const double zc = 2.0e-5, gx = 3.0e-7, gy = -2.0e-7; /* the sheet's depth at (320, 240) and its gradient */
    const f32 X[3] = {-2.5e6f, 2.5e6f, 1.0e5f}, Y[3] = {-2.0e6f, -1.5e6f, 3.0e6f};
    for (int k = 0; k < 3; k++) {
        v[k].x = X[k];
        v[k].y = Y[k];
        v[k].z = (f32)(zc + gx * ((double)X[k] - 320.0) + gy * ((double)Y[k] - 240.0));
    }
    v[3].x = 200.0f; v[3].y = 100.0f; v[4].x = 300.0f; v[4].y = 100.0f; v[5].x = 200.0f; v[5].y = 200.0f;
    v[3].z = v[4].z = v[5].z = 1.0e-3f;
    u32 ord[2] = {0, 1};
    if (!sort_buf_fit(GS_MIN_ITEMS)) { fprintf(stderr, "sortcheck: no sort buffer\n"); exit(3); }
    const int r = gs_refine(v, ord, 2, 640, 480);
    GsArena *A = (GsArena *)(void *)g_sort_buf;
    const double x0 = v[0].x, y0 = v[0].y, x1 = v[1].x, y1 = v[1].y, x2 = v[2].x, y2 = v[2].y;
    const double area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
    const f32 fx0 = v[0].x, fy0 = v[0].y;
    const f32 farea = (v[1].x - fx0) * (v[2].y - fy0) - (v[2].x - fx0) * (v[1].y - fy0), finv = 1.0f / farea;
    const f32 fdzx = ((v[1].z - v[0].z) * (v[2].y - fy0) - (v[2].z - v[0].z) * (v[1].y - fy0)) * finv;
    const f32 fdzy = ((v[2].z - v[0].z) * (v[1].x - fx0) - (v[1].z - v[0].z) * (v[2].x - fx0)) * finv;
    u32 n = 0;
    double worst_new = 0.0, worst_old = 0.0;
    if (r == GS_KEPT) {
        for (u32 gyi = 0; gyi < 30; gyi++)
            for (u32 gxi = 0; gxi < 40; gxi++)
                for (u32 h = A->head[gyi * 40 + gxi]; h != GS_END; h = A->h.hit[h].next) {
                    if (A->h.hit[h].r != 0) continue;
                    const double px = 16.0 * gxi + 8.5, py = 16.0 * gyi + 8.5;
                    const double w0 = ((x1 - px) * (y2 - py) - (x2 - px) * (y1 - py)) / area;
                    const double w1 = ((x2 - px) * (y0 - py) - (x0 - px) * (y2 - py)) / area;
                    const double zexp = w0 * v[0].z + w1 * v[1].z + (1.0 - w0 - w1) * v[2].z;
                    const double e_new = fabs((double)A->h.hit[h].z - zexp) / fabs(zexp);
                    const f32 zold = v[0].z + fdzx * ((f32)px - fx0) + fdzy * ((f32)py - fy0);
                    const double e_old = fabs((double)zold - zexp) / fabs(zexp);
                    if (e_new > worst_new) worst_new = e_new;
                    if (e_old > worst_old) worst_old = e_old;
                    n++;
                }
    }
    g_sc.sg_plane_n = n;
    g_sc.sg_plane_new = worst_new;
    g_sc.sg_plane_old = worst_old;
    if (r != GS_KEPT || n < 100 || worst_new > 1e-6) {
        g_sc.sg_bad++;
        fprintf(stderr, "sortcheck: wide plane test failed (result %d, %u hits, worst relative error %g)\n", r, n, worst_new);
    }
}

/* ---- per render ---------------------------------------------------------- */

static void ta_sort_check(const TaCtx *c, int sort, const u32 *order, const u32 counts[3]) {
    if (!g_sc.renders) {
        g_sc.tsc0 = __rdtsc();
        timespec_get(&g_sc.ts0, TIME_UTC);
        atexit(sc_report);
        const char *lg = getenv("SA_SORT_LOG");
        if (lg && !(g_sc_log = fopen(lg, "w"))) fprintf(stderr, "sortcheck: cannot write %s\n", lg);
        if (g_sc_log)
            fprintf(g_sc_log, "# render field class result m work moved viol hits edges probes kept movable sampled cut scc dropped skip\n");
        if (getenv("SA_SORT_DUMP")) sc_dump_parse(getenv("SA_SORT_DUMP"), getenv("SA_SORT_DUMP_AT"));
        const char *st = getenv("SA_SORT_SELFTEST");
        if (st) {
            int n = atoi(st);
            float sw = g_sort_w, sh = g_sort_h;
            g_sort_w = 640.0f;
            g_sort_h = 480.0f;
            for (int i = 0; i < n; i++) st_frame(i);
            if (SORT_REFINE(g_sort_mode)) {
                sg_wide_plane();
                for (int i = 0; i < n; i++) sg_frame(i);
            }
            g_sort_w = sw;
            g_sort_h = sh;
            printf("sortcheck: self-test %llu frames: %llu mismatches, NaN frames %llu: %llu mismatches; refinement "
                   "frames %llu: %llu failures\n",
                   (unsigned long long)g_sc.st_frames, (unsigned long long)g_sc.st_mismatch,
                   (unsigned long long)g_sc.st_nan_frames, (unsigned long long)g_sc.st_nan_mismatch,
                   (unsigned long long)g_sc.sg_frames, (unsigned long long)g_sc.sg_bad);
        }
    }
    u32 nt = c->ntris;
    sc_fit(nt + 1);
    if (g_cap_sort != g_sc.last_cap) { g_sc.buf_grows++; g_sc.last_cap = g_cap_sort; }
    u32 co[3], cn[3];
    u64 t0, t1, t2, cyc_old, cyc_new;
    int fb = 0;
    if (g_sc.renders & 1) {
        t0 = __rdtsc();
        if (sort_buf_fit(nt)) order_radix(c, sort, g_sc_alt, cn); else { fb = 1; order_qsort(c, sort, g_sc_alt, cn); }
        t1 = __rdtsc();
        order_qsort(c, sort, g_sc_ref, co);
        t2 = __rdtsc();
        cyc_new = t1 - t0;
        cyc_old = t2 - t1;
    } else {
        t0 = __rdtsc();
        order_qsort(c, sort, g_sc_ref, co);
        t1 = __rdtsc();
        if (sort_buf_fit(nt)) order_radix(c, sort, g_sc_alt, cn); else { fb = 1; order_qsort(c, sort, g_sc_alt, cn); }
        t2 = __rdtsc();
        cyc_old = t1 - t0;
        cyc_new = t2 - t1;
    }
    u32 total = co[0] + co[1] + co[2];
    int bad = memcmp(co, cn, sizeof(co)) != 0 || memcmp(g_sc_ref, g_sc_alt, (size_t)total * 4) != 0;

    /* the cull: the order holds exactly the translucent triangles the float test keeps */
    {
        u32 all = 0, keep = 0, *mark = g_sc_tmp; /* 1 per kept triangle */
        memset(mark, 0, (size_t)nt * 4);
        for (u32 i = 0; i < co[2]; i++) mark[g_sc_ref[co[0] + co[1] + i]] = 1;
        for (u32 t = 0; t < nt; t++) {
            if (c->polys[c->tri_poly[t]].list != PVR_LIST_TRANS) continue;
            all++;
            int want = !SORT_CULL(g_sort_mode) || !sc_offscreen(&c->verts[t * 3]);
            keep += (u32)want;
            g_sc.cull_bad += (u64)(want != (int)mark[t]);
        }
        g_sc.trans_all += all;
        g_sc.culled += all - keep;
    }

    /* the frame's order: the key order, refined in mode 2 */
    int fbad, dres = 1000; /* dres: the refinement's result, 1000 if it did not run */
    u32 dviol = 0;
    if (SORT_REFINE(g_sort_mode) && sort && co[2] > 1 && !fb) {
        u32 m = co[2];
        const u32 *key = g_sc_ref + co[0] + co[1];
        u64 g0 = __rdtsc();
        memcpy(g_sc_tmp, key, (size_t)m * 4);
        int r = gs_refine(c->verts, g_sc_tmp, m, (int)g_sort_w, (int)g_sort_h);
        u64 gc = __rdtsc() - g0;
        GsStats gs = g_gs;
        if (r <= 0 && memcmp(g_sc_tmp, key, (size_t)m * 4)) g_sc.g_kept_bad++;
        if (local_wanted()) { /* the local-pair pass: timed on its own, then checked; the frame's order must be its result */
            memcpy(g_sc_tmp3, g_sc_tmp, (size_t)m * 4);
            u64 l0 = __rdtsc();
            gs_local(c->verts, g_sc_tmp3, m, (int)g_sort_w, (int)g_sort_h);
            u64 lc = __rdtsc() - l0;
            const GsLocalStats ls = g_gl;
            int lb;
            u32 pairs = sc_local_check(c->verts, g_sc_tmp, m, g_sc_tmp2, &lb);
            if (!lb && memcmp(g_sc_tmp2, g_sc_tmp3, (size_t)m * 4)) lb = 1; /* the check's run differs from the timed one */
            g_sc.l_frames++;
            g_sc.l_moved_frames += ls.moved != 0;
            g_sc.l_moved += ls.moved;
            g_sc.l_pairs += pairs;
            g_sc.l_cyc += lc;
            if (lc > g_sc.l_cyc_max) { g_sc.l_cyc_max = lc; g_sc.l_max_cyc_m = m; }
            g_sc.l_cut += ls.stopped != 0;
            g_sc.l_slots += ls.tests;
            g_sc.l_exact += ls.exact;
            g_sc.l_mixed += ls.mixed;
            if (ls.mixed > g_sc.l_max_mixed) g_sc.l_max_mixed = ls.mixed;
            if (g_sc.l_lc_n == g_sc.l_lc_cap) {
                g_sc.l_lc_cap = g_sc.l_lc_cap ? g_sc.l_lc_cap * 2 : 4096;
                g_sc.l_lc = (u64 *)realloc(g_sc.l_lc, g_sc.l_lc_cap * sizeof(u64));
            }
            g_sc.l_lc[g_sc.l_lc_n++] = lc;
            if (ls.tests > g_sc.l_max_slots) g_sc.l_max_slots = ls.tests;
            if (ls.exact > g_sc.l_max_exact) g_sc.l_max_exact = ls.exact;
            g_sc.l_det_bad += lb == 1;
            g_sc.l_perm_bad += lb == 2;
            g_sc.l_rule_bad += lb == 3;
            memcpy(g_sc_tmp, g_sc_tmp3, (size_t)m * 4); /* the frame's order from here on */
        }
        fbad = memcmp(co, counts, sizeof(co)) != 0 || memcmp(g_sc_ref, order, (size_t)(co[0] + co[1]) * 4) != 0 ||
               memcmp(g_sc_tmp, order + co[0] + co[1], (size_t)m * 4) != 0;
        memcpy(g_sc_tmp2, g_sc_tmp, (size_t)m * 4);
        memcpy(g_sc_tmp, key, (size_t)m * 4);
        qsort(g_sc_tmp2, m, 4, cmp_u32);
        qsort(g_sc_tmp, m, 4, cmp_u32);
        if (memcmp(g_sc_tmp, g_sc_tmp2, (size_t)m * 4)) g_sc.g_perm_bad++;
        g_sc.g_frames++;
        g_sc.g_res[res_slot(r)]++;
        g_sc.g_moved += gs.moved;
        g_sc.g_edge_bad += gs.order_bad;
        g_sc.g_cycles += gs.scc != 0;
        g_sc.g_cut += gs.cut != 0;
        g_sc.g_cyc += gc;
        if (gc > g_sc.g_cyc_max) { g_sc.g_cyc_max = gc; g_sc.g_max_cyc_m = m; }
        if (m > g_sc.g_max_m) g_sc.g_max_m = m;
        if (gs.work > g_sc.g_max_work) g_sc.g_max_work = gs.work;
        if (gs.hits > g_sc.g_max_hits) g_sc.g_max_hits = gs.hits;
        if (gs.edges > g_sc.g_max_edges) g_sc.g_max_edges = gs.edges;
        if (gs.probes > g_sc.g_max_probes) g_sc.g_max_probes = gs.probes;
        /* repaired <-> given-up changes between consecutive renders (a repair that blinks) */
        const int cls = r < 0 ? 'G' : r == GS_REFINED ? 'R' : 'K';
        if (g_sc.sw_prev == 'R' && cls == 'G') { g_sc.sw_rg++; g_sc.sw_rg_big += g_sc.sw_prev_moved >= 8; }
        if (g_sc.sw_prev == 'G' && cls == 'R') { g_sc.sw_rg++; g_sc.sw_rg_big += gs.moved >= 8; }
        g_sc.sw_prev = cls;
        g_sc.sw_prev_moved = gs.moved;
        g_sc.sw_calls++;
        dres = r;
        dviol = gs.viol;
        if (g_sc_log)
            fprintf(g_sc_log, "%llu %llu %c %d %u %u %u %u %u %u %u %u %u %u %u %u %u %u\n", (unsigned long long)g_sc.renders,
                    (unsigned long long)dc_stats()->frames + 1, cls, r, m, gs.work, gs.moved, gs.viol, gs.hits, gs.edges,
                    gs.probes, gs.kept, gs.movable, gs.sampled, gs.cut, gs.scc, gs.dropped, gs.skip);
    } else {
        fbad = memcmp(co, counts, sizeof(co)) != 0 || memcmp(g_sc_ref, order, (size_t)total * 4) != 0;
        g_sc.sw_prev = 'N';
    }
    if (g_sc_dump_n && sc_dump_wanted((long)dc_stats()->frames + 1, dres, dviol))
        sc_dump(order, counts, (long)dc_stats()->frames + 1, g_sc.renders, dres);
    g_sc.renders++;
    g_sc.fallback += (u64)fb;
    g_sc.tris += nt;
    g_sc.trans += co[2];
    g_sc.cyc_old += cyc_old;
    g_sc.cyc_new += cyc_new;
    if (nt > g_sc.max_tris) g_sc.max_tris = nt;
    if (co[2] > g_sc.max_trans) g_sc.max_trans = co[2];
    if (!sort) g_sc.presort++;
    if (bad || fbad) {
        g_sc.mismatch += (u64)bad;
        g_sc.frame_mismatch += (u64)fbad;
        if (g_sc.mismatch + g_sc.frame_mismatch <= 10) {
            u32 i = 0;
            while (i < total && g_sc_ref[i] == g_sc_alt[i]) i++;
            fprintf(stderr, "sortcheck: render %llu differs (radix %d, frame %d) at %u of %u (counts %u/%u/%u vs %u/%u/%u)\n",
                    (unsigned long long)g_sc.renders, bad, fbad, i, total, co[0], co[1], co[2], cn[0], cn[1], cn[2]);
        }
    }
    if (!sort || co[2] < 2) return;
    g_sc.sorted++;
    g_sc.cyc_old_sorted += cyc_old;
    g_sc.cyc_new_sorted += cyc_new;
    const u32 *tr = g_sc_ref + co[0] + co[1];
    u32 k0 = trans_key(&c->verts[tr[0] * 3]), diff = 0;
    for (u32 i = 0; i < co[2]; i++) {
        f32 s = sc_sum(c->verts, tr[i]);
        u32 b = f2u(s), mag = b & 0x7FFFFFFFu;
        if (mag > 0x7F800000u) g_sc.key_nan++;
        else if (mag == 0x7F800000u) g_sc.key_inf++;
        else if (mag == 0) { g_sc.key_zero++; g_sc.key_negzero += b >> 31; }
        else if (mag < 0x00800000u) g_sc.key_denorm++;
        if (s == 0.0f) g_sc.key_eq0++;
        if (s < 0.0f) g_sc.key_neg++;
        if (i && s == sc_sum(c->verts, tr[i - 1])) g_sc.ties++;
        const PvrVert *v = &c->verts[tr[i] * 3];
        if (!tri_inside(v)) {
            f32 corner = v[0].z + v[1].z + v[2].z;
            g_sc.outside++;
            g_sc.clamped += f2u(corner) != f2u(s);
        }
        diff |= trans_key(&c->verts[tr[i] * 3]) ^ k0;
    }
    int passes = 0;
    for (int d = 0; d < 4; d++) passes += ((diff >> (8 * d)) & 0xFF) != 0;
    g_sc.passes[passes]++;
}

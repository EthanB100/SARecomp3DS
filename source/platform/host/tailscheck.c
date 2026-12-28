/* Host only: the checks of Tails drawn once (core natives/tailsonce.h) on a run of the game.
 *
 * SA_TAILS_LISTS=path   every finished picture's triangles, each list in the order the game gave them (the order in which they
 *                       are drawn is the sort's, and that is another one with fewer triangles), two words for each: a hash of
 *                       all of the triangle and its polygon, and one of where it lies and what it shows (corners, picture,
 *                       colour without its alpha, white where the picture alone is shown), whose lowest bit says instead
 *                       whether it hides what lies behind it (it is solid, or its alpha is full). tools/research/tailsonce.py compares two such files, of a run with
 *                       SA_TAILS_ONCE=1 and one without: the first must be the second without some see-through triangles,
 *                       each of which lies on one that hides, comes before it, shows the same and is still there.
 * SA_TAILS_CHECK=1      (with SA_TAILS_ONCE=1) at every model that is left out: is it the same data that the first drawing had
 *                       (points, normals, materials, mesh sets), and is nothing on the 3D library's callback? The last line says
 *                       how many were looked at. */
#include "platform/host/tailscheck.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/hw/dc_hw.h"
#include "core/hw/mem.h"
#include "core/natives/tailsonce.h"
#include "core/video/ta.h"

static u32 fnv(u32 h, const void *p, size_t n) {
    const u8 *b = (const u8 *)p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 16777619u;
    return h;
}

/* ---- the lists ---- */
static FILE *g_lists;
static void (*g_next)(const PvrFrame *f);

static int by_number(const void *a, const void *b) {
    const u32 x = *(const u32 *)a, y = *(const u32 *)b;
    return x < y ? -1 : x > y;
}

static int hiding(const PvrPoly *q, const PvrVert *v) { /* of the see-through list: its alpha is full, all over */
    if (q->tsp >> 24 != 0x94u) return 0;
    if (q->pcw & 8u && !(q->tsp & 0x00080000u) && (q->tcw >> 27 & 7u) != 1u) return 0;
    return v[0].col >= 0xFE000000u && v[1].col >= 0xFE000000u && v[2].col >= 0xFE000000u;
}

static void lists_hook(const PvrFrame *f) {
    const u32 nd = f->n_opaque + f->n_punch + f->n_trans;
    u32 head[8] = {0x31544F54u /* "TOT1" */, (u32)f->frame_id, (u32)dc_stats()->frames, f->n_opaque, f->n_punch, f->n_trans,
                   fnv(fnv(2166136261u, f->bg, f->has_bg ? sizeof f->bg : 0), f->regs, sizeof f->regs), 0};
    u32 *const out = (u32 *)malloc((size_t)nd * 12 + 12), *const tri = out + 2 * (size_t)nd;
    if (!out) { fprintf(stderr, "SA_TAILS_LISTS: no memory\n"); exit(1); }
    for (u32 i = 0; i < nd; i++) tri[i] = f->order[i];
    qsort(tri, f->n_opaque, 4, by_number);
    qsort(tri + f->n_opaque, f->n_punch, 4, by_number);
    qsort(tri + f->n_opaque + f->n_punch, f->n_trans, 4, by_number);
    for (u32 i = 0; i < nd; i++) {
        const u32 t = tri[i];
        const PvrPoly *const q = &f->polys[f->tri_poly[t]];
        const PvrVert *const v = f->verts + (size_t)t * 3;
        u32 h = fnv(fnv(2166136261u, v, 3 * sizeof *v), &q->pcw, 16);
        out[2 * i] = fnv(fnv(h, &q->list, 1), q->clip, 8);
        h = fnv(2166136261u, &q->tcw, 4);
        /* drawn without light ("decal"): the picture's own colours, whatever the points have. One thing that he holds in a
         * scene, or shows after a hit, is first drawn so, and in the two drawings after it lit in full white: the same */
        const u32 plain = q->pcw & 8u && !(q->tsp & 0xC0u) ? 0xFFFFFFu : 0;
        for (u32 k = 0; k < 3; k++) {
            const u32 rgb = (v[k].col & 0xFFFFFFu) | plain;
            h = fnv(fnv(h, &v[k].x, 20), &rgb, 4);
        }
        out[2 * i + 1] = (h & ~1u) | (i < f->n_opaque || (i >= f->n_opaque + f->n_punch && hiding(q, v)));
    }
    fwrite(head, 4, 8, g_lists);
    fwrite(out, 8, nd, g_lists);
    free(out);
    if (g_next) g_next(f);
}

/* ---- the models ---- */
static u32 g_model[TO_MAX], g_seen, g_wrong, g_callback;

static u32 of_ram(u32 h, u32 a, u32 n) {
    if ((a & 0x1C000000u) != 0x0C000000u || (a & (RAM_SIZE - 1)) + (u64)n > RAM_SIZE) return h * 31u + 1u;
    return fnv(h, MEM_RAM_PTR(a), n);
}
static u32 model_hash(u32 m) { /* a model: points, normals, their number, mesh sets, materials, the numbers of both */
    const u32 nv = mem_read32(m + 8), sets = mem_read16(m + 20), mats = mem_read16(m + 22);
    u32 h = of_ram(2166136261u, m, 40);
    if (nv > 4096) return h;
    h = of_ram(h, mem_read32(m), nv * 12);
    if (mem_read32(m + 4)) h = of_ram(h, mem_read32(m + 4), nv * 12);
    return of_ram(of_ram(h, mem_read32(m + 12), sets * 24), mem_read32(m + 16), mats * 20);
}
static void saw(const Sh4 *c, int what, u32 i) {
    if (what == TO_SAW_DRAWN) return;
    if (mem_read32(0x8C88FFB4u)) g_callback++;
    if (i >= TO_MAX) return;
    if (what == TO_SAW_FIRST) { g_model[i] = model_hash(g_to.model[i]); return; }
    g_seen++;
    if (g_model[i] != model_hash(c->r[4])) g_wrong++;
}

int tails_check_open(void) {
    const char *p = getenv("SA_TAILS_LISTS"), *v = getenv("SA_TAILS_CHECK");
    if (v && atoi(v)) g_to_saw = saw;
    if (!p) return 1;
    if (!(g_lists = fopen(p, "wb"))) { fprintf(stderr, "cannot write %s\n", p); return 0; }
    g_next = g_pvr_render_hook;
    g_pvr_render_hook = lists_hook;
    return 1;
}

int tails_check_next(void (*h)(const PvrFrame *f)) {
    if (!g_lists) return 0;
    g_next = h;
    return 1;
}

int tails_check_close(void) {
    if (g_lists) { fclose(g_lists); g_lists = NULL; }
    if (!g_to_saw) return 0;
    const int bad = g_wrong || g_callback;
    printf("tails check: %s: %u models left out, %u of them with other data than at first, %u with a callback set\n",
           bad ? "FAULT" : "OK", g_seen, g_wrong, g_callback);
    return bad;
}

/* tsort_pairs.c: for a tsort dump (tools/research/tsort_dump.h; the order it was drawn in, as the run made it), every pair of
 * translucent triangles whose drawn order disagrees with the exact depth at some pixels they share: the 60 worst by
 * the pixels, with their polygons, textures, corners and depths. This is how the eye layers in a field of a recorded session
 * were found (the iris triangles drawn before the white's, 0.3% to 0.7% nearer: "ok 0 wrong 50").
 *   ok = pixels where the earlier-drawn triangle is farther or equal, wrong = where it is nearer (1/w larger).
 * Built like tools/research/tsort_acc.c without pvr_soft.c and hud_split.c:
 *   S="$(find source/core -name '[a-z]*.c') $(ls source/platform/host/[a-z]*.c | grep -v '/main.c\|/pvr_soft.c\|/hud_split.c')"
 *   clang -O2 -std=c11 -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource -DRECOMP_EMPTY $S tools/research/tsort_pairs.c -o build/hostq/pairs.exe
 * usage: pairs dump.bin [min_wrong_px] [x0,y0,x1,y1]   (the box: only pixels inside it count) */
#include "../../source/core/video/ta.h"
#include "../../source/core/hw/mem.h"
#include "tsort_dump.h"
#include <math.h>
#include <stdarg.h>

void dc_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stdout, fmt, ap);
    va_end(ap);
}

typedef struct { int x0, y0, x1, y1; f32 area, inv; } Bb;

typedef struct Pair { int a, b; u32 ok, wrong; double rel; } Pair;

static int cmp_pair(const void *pa, const void *pb) {
    const Pair *a = (const Pair *)pa, *b = (const Pair *)pb;
    return a->wrong < b->wrong ? 1 : a->wrong > b->wrong ? -1 : 0;
}

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    u32 minw = argc > 2 ? (u32)atoi(argv[2]) : 1;
    int rx0 = 0, ry0 = 0, rx1 = 640, ry1 = 480;
    if (argc > 3) sscanf(argv[3], "%d,%d,%d,%d", &rx0, &ry0, &rx1, &ry1);
    mem_init();
    TsdFrame t;
    if (!tsd_read(argv[1], &t)) { fprintf(stderr, "cannot read\n"); return 1; }
    PvrFrame *f = &t.f;
    u32 m = f->n_trans;
    const u32 *tr = f->order + f->n_opaque + f->n_punch;
    Bb *bb = (Bb *)calloc(m, sizeof(Bb));
    for (u32 i = 0; i < m; i++) {
        const PvrVert *v = &f->verts[tr[i] * 3];
        f32 area = (v[1].x - v[0].x) * (v[2].y - v[0].y) - (v[2].x - v[0].x) * (v[1].y - v[0].y);
        bb[i].area = area;
        bb[i].inv = 1.0f / area;
        f32 minx = fminf(v[0].x, fminf(v[1].x, v[2].x)), maxx = fmaxf(v[0].x, fmaxf(v[1].x, v[2].x));
        f32 miny = fminf(v[0].y, fminf(v[1].y, v[2].y)), maxy = fmaxf(v[0].y, fmaxf(v[1].y, v[2].y));
        if (area == 0.0f || !isfinite(area) || !isfinite(minx) || !isfinite(maxx) || !isfinite(miny) || !isfinite(maxy)) { bb[i].x0 = 1; bb[i].x1 = 0; continue; }
        bb[i].x0 = (int)fmaxf(floorf(minx), (f32)rx0);
        bb[i].x1 = (int)fminf(ceilf(maxx), (f32)rx1);
        bb[i].y0 = (int)fmaxf(floorf(miny), (f32)ry0);
        bb[i].y1 = (int)fminf(ceilf(maxy), (f32)ry1);
    }
    size_t cap = 1024, np = 0;
    Pair *P = (Pair *)malloc(cap * sizeof(Pair));
    for (u32 a = 0; a < m; a++) {
        if (bb[a].x0 >= bb[a].x1 || bb[a].y0 >= bb[a].y1) continue;
        const PvrVert *va = &f->verts[tr[a] * 3];
        for (u32 b = a + 1; b < m; b++) {
            if (bb[b].x0 >= bb[b].x1 || bb[b].y0 >= bb[b].y1) continue;
            int x0 = bb[a].x0 > bb[b].x0 ? bb[a].x0 : bb[b].x0, x1 = bb[a].x1 < bb[b].x1 ? bb[a].x1 : bb[b].x1;
            int y0 = bb[a].y0 > bb[b].y0 ? bb[a].y0 : bb[b].y0, y1 = bb[a].y1 < bb[b].y1 ? bb[a].y1 : bb[b].y1;
            if (x0 >= x1 || y0 >= y1) continue;
            const PvrVert *vb = &f->verts[tr[b] * 3];
            u32 ok = 0, wrong = 0;
            double rel = 0;
            for (int y = y0; y < y1; y++)
                for (int x = x0; x < x1; x++) {
                    f32 px = (f32)x + 0.5f, py = (f32)y + 0.5f;
                    f32 a0 = ((va[1].x - px) * (va[2].y - py) - (va[2].x - px) * (va[1].y - py)) * bb[a].inv;
                    f32 a1 = ((va[2].x - px) * (va[0].y - py) - (va[0].x - px) * (va[2].y - py)) * bb[a].inv;
                    f32 a2 = 1.0f - a0 - a1;
                    if (a0 < 0 || a1 < 0 || a2 < 0) continue;
                    f32 b0 = ((vb[1].x - px) * (vb[2].y - py) - (vb[2].x - px) * (vb[1].y - py)) * bb[b].inv;
                    f32 b1 = ((vb[2].x - px) * (vb[0].y - py) - (vb[0].x - px) * (vb[2].y - py)) * bb[b].inv;
                    f32 b2 = 1.0f - b0 - b1;
                    if (b0 < 0 || b1 < 0 || b2 < 0) continue;
                    f32 za = a0 * va[0].z + a1 * va[1].z + a2 * va[2].z;
                    f32 zb = b0 * vb[0].z + b1 * vb[1].z + b2 * vb[2].z;
                    if (za <= zb) ok++;
                    else { wrong++; rel += (za - zb) / za; }
                }
            if (wrong >= minw) {
                if (np == cap) { cap *= 2; P = (Pair *)realloc(P, cap * sizeof(Pair)); }
                P[np++] = (Pair){(int)a, (int)b, ok, wrong, wrong ? rel / wrong : 0};
            }
        }
    }
    qsort(P, np, sizeof(Pair), cmp_pair);
    printf("%s: m %u, %zu pairs with >= %u wrong px\n", argv[1], m, np, minw);
    for (size_t i = 0; i < np && i < 60; i++) {
        const Pair *p = &P[i];
        u32 ta = tr[p->a], tb = tr[p->b];
        const PvrPoly *pa = &f->polys[f->tri_poly[ta]], *pb = &f->polys[f->tri_poly[tb]];
        const PvrVert *va = &f->verts[ta * 3], *vb = &f->verts[tb * 3];
        printf("pos %4d -> %4d tri %5u %5u poly %4u %4u ok %5u wrong %5u meanrel %.4f  tcw %08X/%08X tsp %08X/%08X a %02X/%02X\n"
               "      A (%.0f,%.0f)(%.0f,%.0f)(%.0f,%.0f) z %.5f %.5f %.5f | B (%.0f,%.0f)(%.0f,%.0f)(%.0f,%.0f) z %.5f %.5f %.5f\n",
               p->a, p->b, ta, tb, f->tri_poly[ta], f->tri_poly[tb], p->ok, p->wrong, p->rel, pa->tcw, pb->tcw, pa->tsp, pb->tsp,
               va[0].col >> 24, vb[0].col >> 24, va[0].x, va[0].y, va[1].x, va[1].y, va[2].x, va[2].y, va[0].z, va[1].z,
               va[2].z, vb[0].x, vb[0].y, vb[1].x, vb[1].y, vb[2].x, vb[2].y, vb[0].z, vb[1].z, vb[2].z);
    }
    return 0;
}

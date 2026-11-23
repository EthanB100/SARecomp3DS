/* Frame dumps for the translucent order's accuracy check (host only).
 *
 * tools/research/ta_sort_check.c writes them during a run (SA_SORT_DUMP), tools/research/tsort_acc.c reads them and renders them
 * again with each draw order mode. One file per render holds what the renderer needs: the PVR register
 * window, the polygons, the vertices and the polygon of each triangle, the order the run drew, the background
 * plane and the video RAM (only its non-zero 4 KB pages). The files are game data (decoded textures are in
 * them): never commit them. About 1-4 MB each.
 *
 * Layout: TsdHdr, regs, polys, verts, tri_poly, order (n_opaque + n_punch + n_trans), bg_poly, bg[3],
 * 2048 page flags (VRAM_SIZE / 4096), then the flagged pages. */
#pragma once

#include "../../source/core/hw/mem.h"
#include "../../source/core/video/ta.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TSD_MAGIC 0x31445354u /* "TSD1" */

typedef struct TsdHdr {
    u32 magic, sz_poly, sz_vert, sz_regs, ntris, npolys, has_bg, frame_id;
    u32 field, render;     /* the field and the render (STARTRENDER count) of the run */
    s32 result;           /* the refinement's result in the run (ta.c GsStats.result) */
    u32 n_opaque, n_punch, n_trans, vram_size;
    f32 zmin, zmax;
} TsdHdr;

/* A loaded dump: the frame (arrays owned by the dump) and its header. The video RAM went to g_vram. */
typedef struct TsdFrame {
    PvrFrame f;
    TsdHdr h;
    PvrPoly *polys;
    PvrVert *verts;
    u32 *tri_poly, *order;
} TsdFrame;

/* Writes frame f (order: f->order, the three counts set) to path. 0 on a failure. */
static int tsd_write(const char *path, const PvrFrame *f, u32 field, u32 render, int result) {
    FILE *fp = fopen(path, "wb");
    if (!fp) return 0;
    u32 n = f->n_opaque + f->n_punch + f->n_trans, np = 0;
    for (u32 i = 0; i < f->ntris; i++)
        if (f->tri_poly[i] + 1 > np) np = f->tri_poly[i] + 1;
    TsdHdr h = {TSD_MAGIC, (u32)sizeof(PvrPoly), (u32)sizeof(PvrVert), PVR_REG_WINDOW, f->ntris, np, (u32)f->has_bg,
                f->frame_id, field, render, result, f->n_opaque, f->n_punch, f->n_trans, VRAM_SIZE, f->vert_zmin,
                f->vert_zmax};
    int ok = fwrite(&h, sizeof h, 1, fp) == 1;
    ok = ok && fwrite(f->regs, 1, PVR_REG_WINDOW, fp) == PVR_REG_WINDOW;
    ok = ok && (np == 0 || fwrite(f->polys, sizeof(PvrPoly), np, fp) == np);
    ok = ok && (f->ntris == 0 || fwrite(f->verts, sizeof(PvrVert), (size_t)f->ntris * 3, fp) == (size_t)f->ntris * 3);
    ok = ok && (f->ntris == 0 || fwrite(f->tri_poly, 4, f->ntris, fp) == f->ntris);
    ok = ok && (n == 0 || fwrite(f->order, 4, n, fp) == n);
    ok = ok && fwrite(&f->bg_poly, sizeof(PvrPoly), 1, fp) == 1 && fwrite(f->bg, sizeof(PvrVert), 3, fp) == 3;
    u8 flags[VRAM_SIZE >> 12];
    for (u32 p = 0; p < VRAM_SIZE >> 12; p++) {
        const u8 *pg = g_vram + ((size_t)p << 12);
        u32 any = 0;
        for (u32 i = 0; i < 4096; i += 8) {
            u64 w;
            memcpy(&w, pg + i, 8);
            any |= w != 0;
        }
        flags[p] = (u8)(any != 0);
    }
    ok = ok && fwrite(flags, 1, sizeof flags, fp) == sizeof flags;
    for (u32 p = 0; ok && p < VRAM_SIZE >> 12; p++)
        if (flags[p]) ok = fwrite(g_vram + ((size_t)p << 12), 4096, 1, fp) == 1;
    ok = fclose(fp) == 0 && ok;
    return ok;
}

/* Reads a dump (mem_init() first: the video RAM is written to g_vram). 0 on a failure. */
static int tsd_read(const char *path, TsdFrame *t) {
    memset(t, 0, sizeof *t);
    FILE *fp = fopen(path, "rb");
    if (!fp) return 0;
    TsdHdr *h = &t->h;
    if (fread(h, sizeof *h, 1, fp) != 1 || h->magic != TSD_MAGIC || h->sz_poly != sizeof(PvrPoly) ||
        h->sz_vert != sizeof(PvrVert) || h->sz_regs != PVR_REG_WINDOW || h->vram_size != VRAM_SIZE) {
        fclose(fp);
        return 0;
    }
    u32 n = h->n_opaque + h->n_punch + h->n_trans;
    t->polys = (PvrPoly *)calloc(h->npolys + 1, sizeof(PvrPoly));
    t->verts = (PvrVert *)calloc((size_t)h->ntris * 3 + 3, sizeof(PvrVert));
    t->tri_poly = (u32 *)calloc(h->ntris + 1, 4);
    t->order = (u32 *)calloc(n + 1, 4);
    PvrFrame *f = &t->f;
    int ok = t->polys && t->verts && t->tri_poly && t->order;
    ok = ok && fread(f->regs, 1, PVR_REG_WINDOW, fp) == PVR_REG_WINDOW;
    ok = ok && fread(t->polys, sizeof(PvrPoly), h->npolys, fp) == h->npolys;
    ok = ok && fread(t->verts, sizeof(PvrVert), (size_t)h->ntris * 3, fp) == (size_t)h->ntris * 3;
    ok = ok && fread(t->tri_poly, 4, h->ntris, fp) == h->ntris;
    ok = ok && fread(t->order, 4, n, fp) == n;
    ok = ok && fread(&f->bg_poly, sizeof(PvrPoly), 1, fp) == 1 && fread(f->bg, sizeof(PvrVert), 3, fp) == 3;
    u8 flags[VRAM_SIZE >> 12];
    ok = ok && fread(flags, 1, sizeof flags, fp) == sizeof flags;
    for (u32 p = 0; ok && p < VRAM_SIZE >> 12; p++) {
        u8 *pg = g_vram + ((size_t)p << 12);
        if (flags[p]) ok = fread(pg, 4096, 1, fp) == 1;
        else memset(pg, 0, 4096);
    }
    fclose(fp);
    if (!ok) return 0;
    f->polys = t->polys;
    f->verts = t->verts;
    f->tri_poly = t->tri_poly;
    f->order = t->order;
    f->ntris = h->ntris;
    f->n_opaque = h->n_opaque;
    f->n_punch = h->n_punch;
    f->n_trans = h->n_trans;
    f->vert_zmin = h->zmin;
    f->vert_zmax = h->zmax;
    f->frame_id = h->frame_id;
    f->has_bg = (int)h->has_bg;
    return 1;
}

static void tsd_free(TsdFrame *t) {
    free(t->polys);
    free(t->verts);
    free(t->tri_poly);
    free(t->order);
    memset(t, 0, sizeof *t);
}

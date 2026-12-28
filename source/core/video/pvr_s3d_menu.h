#pragma once
/* Stereo 3D: the game's menus (docs/design/stereo-3d.md, "The menus"). Of all their pages only the character select has
 * depth, in the story and in Trial; the title and every other page lie on the screen, both eyes the same picture. With
 * depth everywhere (0.5.1) the title strained the eyes of the one who played it.
 *
 * pvr_s3d_menu_picture is what the renderer calls: the game says whether its character select is there and how far away
 * it draws that page (PvrS3dSel, read by pvr_s3d_post.h). Without it the whole picture is one flat layer. With it,
 * pvr_s3d_menu_classes sorts the picture into layers, as below, and pvr_s3d_menu_only puts back on the screen all that
 * is not the character select's: while it fades in over another page, or out under one, each page keeps its own depth
 * from its first picture to its last, and nothing jumps.
 *
 * The layers. The game draws a menu page as flat layers, each at its own constant 1/w, one in front of the other, and a
 * character or the title's water as a model. The basic rule (pvr_s3d.h) puts every flat layer on the screen; this pass,
 * run after it, gives the layers depth, behind the screen only. It names no page, no picture and no texture (it was made
 * for all pages and still tells the layers of all apart): a polygon's layer comes from what it is and how it lies among
 * the picture's others.
 *   PVR_S3D_M_BACK   the backdrop: flat pieces of one 1/w that together cover the whole picture
 *   PVR_S3D_M_MESH   a model that reaches all four edges of the picture (the title's water)
 *   PVR_S3D_M_MODEL  any other model (the character of the character select); PVR_S3D_M_MODEL2 when at least half of
 *                    its corners are farther away than 1/w PVR_S3D_M_ZMODEL: the game shows its largest characters
 *                    from twice as far. The nearest corner does not tell: in some poses a large one's arm or rod
 *                    reaches as near as the small ones stand
 *   PVR_S3D_M_DEEP   flat layers behind the panels, and in a picture with neither a panel nor a backdrop the ones far
 *                    behind all others (the pictures of the instruction pages, with the text's box and before it opens)
 *   PVR_S3D_M_PANEL  a panel of the page: a box with round corners, as the game draws every one (pvr_s3d_menu_box);
 *                    a box in another one's place, in front of it, lies on the page
 *   PVR_S3D_M_PAGE   what lies on the page: texts, buttons, icons, bands
 *   PVR_S3D_M_WIN    the panel of a pop-up window
 *   PVR_S3D_SCREEN   what lies on a pop-up window: a flat piece nearer than the window's panel with its middle in the
 *                    panel's box, wherever the window stands (the one of the instruction pages is farther away than
 *                    the page's own title), and every flat piece from 1/w PVR_S3D_M_ZBOX on, which only windows have;
 *                    and all with 1/w 0.3 or more, as the basic rule has it
 * A page of which nothing is recognised is one layer, so nothing can come apart in it.
 *
 * The depth is a factor per class (t of pvr_s3d.h, 0 the screen, 1 infinity), the same in every picture, so a layer
 * keeps its place while a page fades, a window opens, a highlight pulses or the character is still being loaded. The
 * page's own layer lies a little behind the screen, because the character stands in front of the page and may not
 * stand in front of the screen (his arms would reach far out of it): his t is PVR_S3D_MT_MODEL * (1 - PVR_S3D_M_ZC z),
 * from the page's down to 0 (twice the PVR_S3D_M_ZC for PVR_S3D_M_MODEL2).
 * No layer opens at a side edge of the picture: the layers that can reach one (the backdrop, the mesh, the far
 * pictures, the page) are widened about the picture's middle by the most they are moved (the vector's fourth number,
 * pvr_s3d_vectors), so they reach it in both eyes; a box that reaches one stays on the page. The pieces of one layer
 * move and grow as one, so they do not open at their seams.
 *
 * Pure functions of the picture and of PvrS3dSel, no state and no game memory, for the 3DS renderer (the class pass of
 * its render build), the PC's eye pictures and the tests alike. */
#include "core/video/pvr_s3d.h"

#define PVR_S3D_M_ZPAGE 1e-3f /* a flat 1/w up to here: a layer of the page */
#define PVR_S3D_M_ZWIN 0.03f  /* ... from here to PVR_S3D_Z_NEAR: a pop-up window and its shadow; between: bands, and
                               * the window of the instruction pages, which its box tells from them */
#define PVR_S3D_M_ZBOX 0.055f /* ... from here: what can lie on a window (below: its shadow) */
#define PVR_S3D_M_ZMODEL 0.036f /* the middle 1/w of a model, half its corners nearer (the game's: 0.025 to 0.030, or
                                 * 0.043 to 0.056; their nearest corners overlap: up to 0.087, and from 0.051 on) */
#define PVR_S3D_M_FAR 1.5f    /* a flat layer lies far behind another one whose 1/w is this many times its own */
#define PVR_S3D_M_RUN 16      /* the most pieces a backdrop is looked for in (the game's have 8) */
#define PVR_S3D_M_BOXES 8     /* the most panels a page has (the game's: 2 and one inside); one more lies on the page */
#define PVR_S3D_M_WINS 4      /* the most windows farther away than PVR_S3D_M_ZWIN (the game's: 1); what lies on one
                               * more lies on the page */

#define PVR_S3D_M_APART 500.0f /* the game draws the character select from the farthest view distance of all its pages,
                                * the others from at least 1,000 nearer, and a page's pieces up to 14 nearer than it:
                                * what lies within this of the character select's distance is its own */

/* The character select as the game has it when a picture is posted (pvr_s3d_post.h pvr_s3d_sel_read). */
typedef struct PvrS3dSel {
    f32 z;   /* the view distance its page is drawn from (60000), 0: it is not there */
    int win; /* it is the open page and has faded in: a pop-up window is its own */
} PvrS3dSel;

/* A flat piece: an upright rectangle of one 1/w (a quad). */
typedef struct PvrS3dPiece {
    u32 poly, isp;
    f32 z, x0, y0, x1, y1;
} PvrS3dPiece;

/* A box found: its polygons first..last, its 1/w and its place. */
typedef struct PvrS3dBox {
    u32 first, last;
    f32 z, x0, y0, x1, y1;
} PvrS3dBox;

typedef struct PvrS3dMenu {
    f32 w, h;               /* the picture, in Dreamcast pixels */
    f32 mx0, my0, mx1, my1; /* the models' box (left as it is once it reaches all four edges) */
    u32 mpts, mnear;        /* the models' corners, and those of them from 1/w PVR_S3D_M_ZMODEL on (the same) */
    f32 z0;                 /* the least 1/w of the flat layers behind the windows, 0: none */
    u32 nmodel, nback;
    int nrun, nbox, nwin;
    PvrS3dPiece run[PVR_S3D_M_RUN];
    PvrS3dBox box[PVR_S3D_M_BOXES]; /* the page's (not the windows') */
    PvrS3dBox win[PVR_S3D_M_WINS];  /* the panels of the windows that stand farther away than PVR_S3D_M_ZWIN */
} PvrS3dMenu;

static inline int pvr_s3d_menu_eq(f32 a, f32 b) { return a - b < 0.5f && b - a < 0.5f; }

/* 1 and the piece's box when polygon v[0..3n-1] is a quad that fills its own box: two triangles, upright (a box that
 * is just opening has pieces of no height). */
static inline int pvr_s3d_menu_piece(const PvrVert *v, u32 n, PvrS3dPiece *q) {
    if (n != 2) return 0;
    q->x0 = q->x1 = v[0].x;
    q->y0 = q->y1 = v[0].y;
    for (int k = 1; k < 6; k++) {
        if (v[k].x < q->x0) q->x0 = v[k].x;
        if (v[k].x > q->x1) q->x1 = v[k].x;
        if (v[k].y < q->y0) q->y0 = v[k].y;
        if (v[k].y > q->y1) q->y1 = v[k].y;
    }
    f32 a = 0.0f, b = (q->x1 - q->x0) * (q->y1 - q->y0);
    for (int k = 0; k < 6; k += 3) {
        f32 c = (v[k + 1].x - v[k].x) * (v[k + 2].y - v[k].y) - (v[k + 2].x - v[k].x) * (v[k + 1].y - v[k].y);
        a += c < 0.0f ? -c : c;
    }
    a *= 0.5f;
    return a >= 0.999f * b && a <= 1.001f * b; /* NaN: 0 */
}

/* 1 when q[0..6] is a box with round corners as the game draws it: the corner pieces top left, top right, bottom left
 * and bottom right, the left and the right side between them, the middle over the whole height. */
static inline int pvr_s3d_menu_box(const PvrS3dPiece *q) {
    for (int k = 0; k < 2; k++) /* the left column, the right one */
        if (!pvr_s3d_menu_eq(q[k].x0, q[k + 2].x0) || !pvr_s3d_menu_eq(q[k].x1, q[k + 2].x1) ||
            !pvr_s3d_menu_eq(q[k].x0, q[k + 4].x0) || !pvr_s3d_menu_eq(q[k].x1, q[k + 4].x1) ||
            !pvr_s3d_menu_eq(q[k].y0, q[6].y0) || !pvr_s3d_menu_eq(q[k + 2].y1, q[6].y1))
            return 0;
    /* the middle from corner to corner; a box that is just opening is narrower than its two corners, which then cross */
    return (pvr_s3d_menu_eq(q[6].x0, q[0].x1) && pvr_s3d_menu_eq(q[6].x1, q[1].x0)) ||
           (pvr_s3d_menu_eq(q[6].x0, q[1].x0) && pvr_s3d_menu_eq(q[6].x1, q[0].x1));
}

/* 1 when no two of the n pieces lie over one another (by half a pixel or more). */
static inline int pvr_s3d_menu_apart(const PvrS3dPiece *q, int n) {
    for (int i = 1; i < n; i++)
        for (int j = 0; j < i; j++)
            if (q[i].x0 < q[j].x1 - 0.5f && q[j].x0 < q[i].x1 - 0.5f && q[i].y0 < q[j].y1 - 0.5f && q[j].y0 < q[i].y1 - 0.5f) return 0;
    return 1;
}

/* 1 when the models reach all four edges of the picture. */
static inline int pvr_s3d_menu_mesh(const PvrS3dMenu *m) {
    return m->mx0 <= 1.0f && m->my0 <= 1.0f && m->mx1 >= m->w - 1.0f && m->my1 >= m->h - 1.0f;
}

/* The run of pieces of one 1/w and one ISP word that has ended: the backdrops and the boxes in it. */
static inline void pvr_s3d_menu_flush(PvrS3dMenu *m, u8 *cls) {
    for (int i = 0, last; i < m->nrun; i = last + 1) {
        const PvrS3dPiece *const p = &m->run[i];
        last = i;
        if (p->z <= PVR_S3D_M_ZPAGE) { /* a backdrop: pieces from this one on that fill a box over the whole picture: as
                                        * large together as the box, and none over another */
            f32 x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f, a = 0.0f;
            int j = i;
            for (; j < m->nrun; j++) {
                const PvrS3dPiece *q = &m->run[j];
                if (q->x0 < x0) x0 = q->x0;
                if (q->y0 < y0) y0 = q->y0;
                if (q->x1 > x1) x1 = q->x1;
                if (q->y1 > y1) y1 = q->y1;
                a += (q->x1 - q->x0) * (q->y1 - q->y0);
                const f32 b = (x1 - x0) * (y1 - y0);
                if (x0 <= 0.0f && y0 <= 0.0f && x1 >= m->w && y1 >= m->h && a > 0.999f * b && a < 1.001f * b &&
                    pvr_s3d_menu_apart(p, j - i + 1))
                    break;
            }
            if (j < m->nrun) {
                for (last = j; j >= i; j--) cls[m->run[j].poly] = PVR_S3D_M_BACK;
                m->nback++;
                continue;
            }
        }
        if (m->nrun - i < 7 || !pvr_s3d_menu_box(p)) continue;
        last = i + 6;
        const PvrS3dBox o = {p[0].poly, p[6].poly, p[0].z, p[0].x0, p[6].y0, p[1].x1, p[6].y1};
        if (p->z > PVR_S3D_M_ZPAGE) {
            for (int k = i; k <= last; k++) cls[m->run[k].poly] = PVR_S3D_M_WIN;
            if (p->z < PVR_S3D_M_ZWIN && m->nwin < PVR_S3D_M_WINS) m->win[m->nwin++] = o;
        } else if (m->nbox < PVR_S3D_M_BOXES) m->box[m->nbox++] = o;
    }
    m->nrun = 0;
}

/* 1 when the flat polygon v[0..n-1] lies on one of the far windows: nearer than its panel, its middle in the panel's
 * box (a picture may be wider than the panel that it lies on). */
static inline int pvr_s3d_menu_on_win(const PvrS3dMenu *m, const PvrVert *v, u32 n) {
    f32 x0 = v[0].x, x1 = x0, y0 = v[0].y, y1 = y0;
    for (u32 k = 1; k < n; k++) {
        if (v[k].x < x0) x0 = v[k].x;
        if (v[k].x > x1) x1 = v[k].x;
        if (v[k].y < y0) y0 = v[k].y;
        if (v[k].y > y1) y1 = v[k].y;
    }
    const f32 x = (x0 + x1) * 0.5f, y = (y0 + y1) * 0.5f;
    for (int i = 0; i < m->nwin; i++) {
        const PvrS3dBox *b = &m->win[i];
        if (v[0].z > b->z && x >= b->x0 && x <= b->x1 && y >= b->y0 && y <= b->y1) return 1;
    }
    return 0;
}

/* The classes of a picture of the menus: cls holds the basic rule's (pvr_s3d_class_ex, one per polygon of np) and gets
 * the layers. v, tri_poly (not decreasing) and ntris are the picture's triangles, w and h its size in Dreamcast
 * pixels. m keeps what was found, for the caller's counts. */
static inline void pvr_s3d_menu_classes(PvrS3dMenu *m, const PvrVert *v, const u32 *tri_poly, u32 ntris, const PvrPoly *polys,
                                        u32 np, f32 w, f32 h, u8 *cls) {
    m->w = w;
    m->h = h;
    m->mx0 = m->my0 = 1e9f;
    m->mx1 = m->my1 = -1e9f;
    m->z0 = 0.0f;
    m->mpts = m->mnear = 0;
    m->nmodel = m->nback = 0;
    m->nrun = m->nbox = m->nwin = 0;
    for (u32 t = 0, e; t < ntris; t = e) {
        const u32 pi = tri_poly[t];
        for (e = t + 1; e < ntris && tri_poly[e] == pi;) e++;
        if (pi >= np) break;
        const PvrVert *q = &v[t * 3];
        const f32 z = q[0].z;
        int flat = 1;
        if (z >= PVR_S3D_Z_NEAR && q[1].z == z && q[2].z == z) { /* the basic rule's: the screen, or a light */
            pvr_s3d_menu_flush(m, cls);
            continue;
        }
        for (u32 k = 1; k < (e - t) * 3 && flat; k++) flat = q[k].z == z;
        if (!flat || (e - t == 1 && z > PVR_S3D_M_ZPAGE)) { /* a model's (no flat layer is one triangle) */
            pvr_s3d_menu_flush(m, cls);
            cls[pi] = PVR_S3D_M_MODEL;
            m->nmodel++;
            for (u32 k = 0; k < (e - t) * 3 && !pvr_s3d_menu_mesh(m); k++) { /* up to all four edges */
                m->mpts++;
                if (q[k].z >= PVR_S3D_M_ZMODEL) m->mnear++;
                if (q[k].x < m->mx0) m->mx0 = q[k].x;
                if (q[k].x > m->mx1) m->mx1 = q[k].x;
                if (q[k].y < m->my0) m->my0 = q[k].y;
                if (q[k].y > m->my1) m->my1 = q[k].y;
            }
            continue;
        }
        cls[pi] = z >= PVR_S3D_M_ZBOX ? PVR_S3D_SCREEN : z >= PVR_S3D_M_ZWIN ? PVR_S3D_M_WIN : PVR_S3D_M_PAGE;
        if (z < PVR_S3D_M_ZWIN && (m->z0 == 0.0f || z < m->z0)) m->z0 = z;
        PvrS3dPiece p;
        if (!pvr_s3d_menu_piece(q, e - t, &p)) {
            pvr_s3d_menu_flush(m, cls);
            continue;
        }
        p.poly = pi, p.isp = polys[pi].isp, p.z = z;
        if (m->nrun == PVR_S3D_M_RUN || (m->nrun && (m->run[0].z != z || m->run[0].isp != p.isp))) pvr_s3d_menu_flush(m, cls);
        m->run[m->nrun++] = p;
    }
    pvr_s3d_menu_flush(m, cls);
    /* what depends on the whole picture: a model over all of it or its distance, the panels, what lies on a far window,
     * and (with no backdrop) the far layers */
    const int mesh = pvr_s3d_menu_mesh(m), large = 2 * m->mnear <= m->mpts;
    const int model = mesh ? PVR_S3D_M_MESH : large ? PVR_S3D_M_MODEL2 : PVR_S3D_M_MODEL;
    f32 zpanel = 0.0f, zfar = 0.0f;
    for (int i = 0; i < m->nbox; i++) {
        const PvrS3dBox *b = &m->box[i];
        int in = 0; /* in another box's place, in front of it: it lies on that one */
        for (int j = 0; j < m->nbox && !in; j++) {
            const PvrS3dBox *o = &m->box[j];
            in = o->z < b->z && b->x0 >= o->x0 && b->y0 >= o->y0 && b->x1 <= o->x1 && b->y1 <= o->y1;
        }
        if (in) continue;
        if (zpanel == 0.0f || b->z < zpanel) zpanel = b->z;
        if (b->x0 > 0.0f && b->x1 < w) /* at a side of the picture it stays on the page, which is widened */
            for (u32 k = b->first; k <= b->last; k++) cls[k] = PVR_S3D_M_PANEL;
    }
    if (m->nback > 1) zpanel = 0.0f; /* two pages, one fading into the other: a panel says nothing of the other page */
    if (zpanel > 0.0f) zfar = zpanel; /* farther than this: DEEP */
    else if (!m->nback && m->z0 > 0.0f) {
        const f32 z1 = PVR_S3D_M_FAR * m->z0; /* only when another flat layer is as near as this */
        for (u32 t = 0; t < ntris && tri_poly[t] < np && zfar == 0.0f; t++)
            if (cls[tri_poly[t]] == PVR_S3D_M_PAGE && v[t * 3].z >= z1) zfar = z1;
    }
    if (model == PVR_S3D_M_MODEL && zfar == 0.0f && !m->nwin) return;
    for (u32 t = 0, e; t < ntris; t = e) {
        const u32 pi = tri_poly[t];
        for (e = t + 1; e < ntris && tri_poly[e] == pi;) e++;
        if (pi >= np) break;
        if (cls[pi] == PVR_S3D_M_MODEL) cls[pi] = (u8)model;
        else if (cls[pi] != PVR_S3D_M_PAGE) continue;
        else if (m->nwin && pvr_s3d_menu_on_win(m, &v[t * 3], (e - t) * 3)) cls[pi] = PVR_S3D_SCREEN;
        else if (v[t * 3].z < zfar) cls[pi] = PVR_S3D_M_DEEP;
    }
}

/* 1 when 1/w z belongs to the page of the character select. */
static inline int pvr_s3d_menu_sel(const PvrS3dSel *sel, f32 z) {
    return z * (sel->z + PVR_S3D_M_APART) > 1.0f && z * (sel->z - PVR_S3D_M_APART) < 1.0f;
}

/* After pvr_s3d_menu_classes: only the character select keeps its layers, the rest of the picture lies on the screen.
 * A flat layer is told by its distance; a model is the character, as no page that fades into or out of this one has any,
 * and only while a layer of this page is in the picture; so is a window, when it is this page's. */
static inline void pvr_s3d_menu_only(const PvrS3dSel *sel, const PvrVert *v, const u32 *tri_poly, u32 ntris, u32 np, u8 *cls) {
    int there = 0;
    for (u32 t = 0; t < ntris && tri_poly[t] < np && !there; t++) {
        const u8 c = cls[tri_poly[t]];
        there = c != PVR_S3D_SCREEN && c != PVR_S3D_M_MODEL && c != PVR_S3D_M_MODEL2 && pvr_s3d_menu_sel(sel, v[t * 3].z);
    }
    for (u32 t = 0; t < ntris && tri_poly[t] < np; t++) {
        u8 *const c = &cls[tri_poly[t]];
        if (*c == PVR_S3D_SCREEN) continue;
        const int own = *c == PVR_S3D_M_MODEL || *c == PVR_S3D_M_MODEL2 ? 1 : *c == PVR_S3D_M_WIN ? sel->win : pvr_s3d_menu_sel(sel, v[t * 3].z);
        if (!there || !own) *c = PVR_S3D_SCREEN;
    }
}

/* The classes of a picture of the menus (the game's, pvr_s3d_menus): cls holds the basic rule's, one per polygon of np;
 * the other arguments as pvr_s3d_menu_classes. */
static inline void pvr_s3d_menu_picture(const PvrS3dSel *sel, const PvrVert *v, const u32 *tri_poly, u32 ntris,
                                        const PvrPoly *polys, u32 np, f32 w, f32 h, u8 *cls) {
    if (!(sel->z > 0.0f)) { /* the title, the main menu, the lists, Options, the instruction pages */
        for (u32 i = 0; i < np; i++) cls[i] = PVR_S3D_SCREEN;
        return;
    }
    PvrS3dMenu m;
    pvr_s3d_menu_classes(&m, v, tri_poly, ntris, polys, np, w, h, cls);
    pvr_s3d_menu_only(sel, v, tri_poly, ntris, np, cls);
}

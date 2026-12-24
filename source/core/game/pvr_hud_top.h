#pragma once
/* The HUD on the top screen, larger (config hud_top_scale; rendering only, no emulation state). With the HUD left on
 * the top picture (hud=top) the game's own HUD comes at the picture's size, 400 of the Dreamcast's 640 pixels: small
 * on a 3DS. This rule draws the same polygons larger, by one rule for every kind of HUD element the classifier tags
 * (pvr_hud.h: the four corners, which hold the time, the rings, the lives and each character's own corner elements,
 * the race display and the boss gauge):
 *   - each kind is scaled as a whole (its elements keep their layout) about its anchor: per axis, the frame's edge
 *     its box is in the outer third of (0 or W, 0 or H), else the box's centre (a centred gauge, the race bar);
 *   - the scale is the wanted one, made smaller for a kind that would come closer than PVR_HUD_TOP_MARGIN to the
 *     frame's edge (never below 1: an element already past the margin, away from its anchor, keeps today's size);
 *   - two kinds that did not meet before and would meet after are both made smaller, step by step, until they do
 *     not (at worst back to 1, today's picture).
 * Everything happens in the frame's own coordinates (W x H = 640 x 480, the classifier's frames), so the top screen's
 * shapes (stretched, 4:3) and its 400 or 800 pixel modes map it as they map the picture. Depth (1/w) is untouched,
 * and a moved vertex lands on a whole frame pixel (the game's own HUD sits on whole pixels): so in a 3D picture the
 * HUD keeps its class (pvr_s3d.h: a flat layer on whole pixels stays at screen depth) and its depth. Edges that
 * touched before still touch (the same coordinate gives the same result).
 * Pure functions of the frame's vertices and the classifier's flags: tests/hudtop_check.c, the PC picture model
 * (hud_split.c SA_HUD_TOP_SCALE) and the 3DS renderer (pvr_c3d.c) share them. */
#include "core/game/pvr_hud.h"

#define PVR_HUD_TOP_MARGIN 16.0f /* frame pixels (10 top-screen pixels): SA's own TIME sits about this far in */
#define PVR_HUD_TOP_STEP 0.02f   /* the overlap pass's step */

typedef struct PvrHudTop {
    u32 mask;                            /* bit k: kind k has HUD polygons in the frame */
    f32 s[PVR_HUD_FIT_KINDS];            /* its scale (>= 1) */
    f32 ax[PVR_HUD_FIT_KINDS], ay[PVR_HUD_FIT_KINDS]; /* its anchor */
    f32 box[PVR_HUD_FIT_KINDS][4];       /* its box before (x0, y0, x1, y1) */
} PvrHudTop;

/* a tagged polygon's kind (PVR_HUD_FIT_*): the race display, the gauge, else its corner */
static inline u32 pvr_hud_top_kind(u8 fl) {
    if (pvr_hud_is_race(fl)) return PVR_HUD_FIT_RACE;
    if (fl & PVR_HUD_GAUGE) return PVR_HUD_FIT_GAUGE;
    return pvr_hud_fit_kind_of(fl);
}

static inline f32 pvr_hud_top_anchor(f32 lo, f32 hi, f32 size) {
    const f32 c = 0.5f * (lo + hi);
    return c < size / 3.0f ? 0.0f : c > 2.0f * size / 3.0f ? size : c;
}

static inline void pvr_hud_top_scaled_box(const PvrHudTop *p, u32 k, f32 s, f32 o[4]) {
    o[0] = p->ax[k] + (p->box[k][0] - p->ax[k]) * s;
    o[1] = p->ay[k] + (p->box[k][1] - p->ay[k]) * s;
    o[2] = p->ax[k] + (p->box[k][2] - p->ax[k]) * s;
    o[3] = p->ay[k] + (p->box[k][3] - p->ay[k]) * s;
}

static inline int pvr_hud_top_meet(const f32 a[4], const f32 b[4]) {
    return a[0] < b[2] && b[0] < a[2] && a[1] < b[3] && b[1] < a[3];
}

/* the largest scale <= want that keeps an edge e (anchored at a) inside [m, size - m]; 1 if even 1 does not */
static inline f32 pvr_hud_top_edge(f32 e, f32 a, f32 size, f32 want) {
    const f32 d = e - a, m = PVR_HUD_TOP_MARGIN;
    f32 lim = want;
    if (d > 0.0f) lim = (size - m - a) / d;
    else if (d < 0.0f) lim = (a - m) / -d;
    if (lim > want) lim = want;
    return lim < 1.0f ? 1.0f : lim;
}

/* The plan for a frame: boxes from the vertices of every triangle whose polygon carries PVR_HUD (flags[] by polygon,
 * cap entries; polygons past it are untagged), the anchors, the scales. scale <= 1: every s is 1. Returns mask. */
static inline u32 pvr_hud_top_plan(const PvrVert *v, const u32 *tri_poly, u32 ntris, const u8 *flags, u32 cap, f32 w,
                                   f32 h, f32 scale, PvrHudTop *p) {
    p->mask = 0;
    for (u32 k = 0; k < PVR_HUD_FIT_KINDS; k++) {
        p->s[k] = 1.0f, p->ax[k] = p->ay[k] = 0.0f;
        p->box[k][0] = p->box[k][1] = p->box[k][2] = p->box[k][3] = 0.0f;
    }
    for (u32 t = 0; t < ntris; t++) {
        const u32 pi = tri_poly[t];
        if (pi >= cap || !(flags[pi] & PVR_HUD)) continue;
        const u32 k = pvr_hud_top_kind(flags[pi]);
        for (u32 c = 0; c < 3; c++) {
            const PvrVert *q = &v[t * 3 + c];
            f32 *b = p->box[k];
            if (!((p->mask >> k) & 1u)) { b[0] = b[2] = q->x; b[1] = b[3] = q->y; p->mask |= 1u << k; continue; }
            if (q->x < b[0]) b[0] = q->x;
            if (q->x > b[2]) b[2] = q->x;
            if (q->y < b[1]) b[1] = q->y;
            if (q->y > b[3]) b[3] = q->y;
        }
    }
    if (!(scale > 1.0f)) return p->mask;
    for (u32 k = 0; k < PVR_HUD_FIT_KINDS; k++) {
        if (!((p->mask >> k) & 1u)) continue;
        const f32 *b = p->box[k];
        p->ax[k] = pvr_hud_top_anchor(b[0], b[2], w);
        p->ay[k] = pvr_hud_top_anchor(b[1], b[3], h);
        f32 s = scale, e;
        if ((e = pvr_hud_top_edge(b[0], p->ax[k], w, s)) < s) s = e;
        if ((e = pvr_hud_top_edge(b[2], p->ax[k], w, s)) < s) s = e;
        if ((e = pvr_hud_top_edge(b[1], p->ay[k], h, s)) < s) s = e;
        if ((e = pvr_hud_top_edge(b[3], p->ay[k], h, s)) < s) s = e;
        p->s[k] = s;
    }
    /* two kinds that would meet: both smaller, a step at a time (a fixed order: the same frame, the same plan) */
    for (int moved = 1, guard = 0; moved && guard < 1000; guard++) {
        moved = 0;
        for (u32 k = 0; k < PVR_HUD_FIT_KINDS; k++)
            for (u32 l = k + 1; l < PVR_HUD_FIT_KINDS; l++) {
                if (!((p->mask >> k) & 1u) || !((p->mask >> l) & 1u)) continue;
                if (p->s[k] == 1.0f && p->s[l] == 1.0f) continue;
                if (pvr_hud_top_meet(p->box[k], p->box[l])) continue; /* the game's own layout: not ours to part */
                f32 a[4], c[4];
                pvr_hud_top_scaled_box(p, k, p->s[k], a);
                pvr_hud_top_scaled_box(p, l, p->s[l], c);
                if (!pvr_hud_top_meet(a, c)) continue;
                p->s[k] = p->s[k] - PVR_HUD_TOP_STEP > 1.0f ? p->s[k] - PVR_HUD_TOP_STEP : 1.0f;
                p->s[l] = p->s[l] - PVR_HUD_TOP_STEP > 1.0f ? p->s[l] - PVR_HUD_TOP_STEP : 1.0f;
                moved = 1;
            }
    }
    return p->mask;
}

/* to the nearest whole pixel (halves up) */
static inline f32 pvr_hud_top_round(f32 v) {
    const f32 h = v + 0.5f;
    s32 i = (s32)h;
    if ((f32)i > h) i--;
    return (f32)i;
}

/* a vertex of a polygon with these flags, by the plan (other polygons, and a kind at today's size: untouched) */
static inline void pvr_hud_top_place(const PvrHudTop *p, u8 fl, f32 *x, f32 *y) {
    if (!(fl & PVR_HUD)) return;
    const u32 k = pvr_hud_top_kind(fl);
    if (p->s[k] == 1.0f) return;
    *x = pvr_hud_top_round(p->ax[k] + (*x - p->ax[k]) * p->s[k]);
    *y = pvr_hud_top_round(p->ay[k] + (*y - p->ay[k]) * p->s[k]);
}

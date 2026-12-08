#pragma once
/* Stereo 3D: the cutscene focus, lean form (a test key, OFF by default; docs/design/stereo-3d.md).
 *
 * In a cutscene the fixed glass (Zc 50) presses a close subject flat onto the screen. The focus pulls the glass in
 * to the nearest thing that covers a meaningful part of the picture, measured on the picture itself:
 *   - the statistic: the area of compact WORLD triangles per depth, in one histogram of -log2(1/w), 6 bins an
 *     octave over 12 octaves (bin b holds distances 2^(b/6) to 2^((b+1)/6)). A triangle counts when its polygon is
 *     WORLD, it is not additive (destination ONE), it is opaque or punch-through or translucent with a vertex alpha
 *     of 0x40 or more, its three 1/w differ (no billboards, smoke, sparkles), zmax / zmin <= 1.6 (no floor or wall
 *     running to the camera), zmax < 0.999 (not cut at the near plane), all values finite, it touches the frame and
 *     its area inside the frame's box (the bounding-box share) is 2 px or more; the area is capped at 64 x 64 and
 *     its bin is that of sqrt(zmin zmax). At most PVR_S3D_FOCUS_SAMPLES triangles: every k-th in capture order,
 *     areas times k (pvr_s3d_focus_stride).
 *   - Z_near: the distance where the area, summed from the near end, reaches 4% of the frame.
 *   - the target: 0.95 Z_near when that is under 0.8 of the fixed glass zc_hi (0.9 while it already pulls), held to
 *     3.3..zc_hi; else zc_hi (the picture as without the focus).
 *   - the controller, per post: it acts only in "dynamic" pictures (an event, the results latch outside the
 *     adventure fields, the menus), not while paused, dying or in a movie (Zc holds there), not on field dialogue
 *     (the results latch is set there too); it follows the nearest of the last four pictures' targets (a near
 *     thing that is measured in one picture and missed in the next, as the sampled statistic does, keeps the
 *     nearer glass: too near a glass only sets the scene a little deeper, too far a glass presses the subject
 *     flat; a farther target must hold four pictures); a change of the key (event, level, act, game mode) snaps Zc
 *     to it; a jump of more than 1.4 times held for two posts snaps; within 10% Zc holds; otherwise it glides 0.03
 *     log2 units a field. Outside dynamic pictures it glides back to zc_hi.
 * The statistic runs in the 3DS render job (core 2) beside the class pass; pvr_s3d_focus_step on the job's result.
 * The split (pvr_s3d_cut.h) is needed with it: a closer glass bends more floors at the subject's feet. */
#include "core/types.h"
#include "core/video/ta.h"
#include <math.h>

#define PVR_S3D_FOCUS_BINS 72
#define PVR_S3D_FOCUS_SAMPLES 4096
#define PVR_S3D_FOCUS_AMIN 0.04f   /* share of the frame */
#define PVR_S3D_FOCUS_RATIO 1.6f   /* compact: zmax / zmin at most */
#define PVR_S3D_FOCUS_CAP 4096.0f  /* area cap per triangle, px of the frame */
#define PVR_S3D_FOCUS_PULL 0.8f    /* pull when 0.95 Z_near < this * zc_hi ... */
#define PVR_S3D_FOCUS_HOLD 0.9f    /* ... and keep pulling while < this * zc_hi */
#define PVR_S3D_FOCUS_FLOOR 3.3f
#define PVR_S3D_FOCUS_BAND 0.1f    /* hold while within 10% */
#define PVR_S3D_FOCUS_JUMP 1.4f    /* a jump held two posts snaps */
#define PVR_S3D_FOCUS_GLIDE 0.03f  /* log2 units a field */
#define PVR_S3D_FOCUS_MINN 4       /* the controller follows the nearest of the last 4 pictures' targets */

typedef struct PvrS3dFocusHist {
    f32 a[PVR_S3D_FOCUS_BINS];
    u32 n;                         /* triangles counted */
} PvrS3dFocusHist;

static inline void pvr_s3d_focus_clear(PvrS3dFocusHist *h) {
    for (int b = 0; b < PVR_S3D_FOCUS_BINS; b++) h->a[b] = 0.0f;
    h->n = 0;
}

/* The sampling stride for a picture of n triangles: every k-th triangle in capture order, areas times k. */
static inline u32 pvr_s3d_focus_stride(u32 n) {
    return n > PVR_S3D_FOCUS_SAMPLES ? (n + PVR_S3D_FOCUS_SAMPLES - 1) / PVR_S3D_FOCUS_SAMPLES : 1;
}

/* The bin of a 1/w in (2^-12, 1): from the float's exponent and five compares on the mantissa (no libm). -1 when
 * out of range. */
static inline int pvr_s3d_focus_bin(f32 z) {
    if (!(z > 0.000244140625f && z < 1.0f)) return -1;
    union { f32 f; u32 u; } b;
    b.f = z;
    int e = (int)((b.u >> 23) & 0xFF) - 127; /* -12 .. -1 */
    union { u32 u; f32 f; } m;
    m.u = (b.u & 0x7FFFFFu) | 0x3F800000u;  /* the mantissa in [1, 2) */
    int j = (m.f >= 1.12246205f) + (m.f >= 1.25992105f) + (m.f >= 1.41421356f) + (m.f >= 1.58740105f) +
            (m.f >= 1.78179744f);
    int bin = -6 * e - j - 1;
    return bin >= 0 && bin < PVR_S3D_FOCUS_BINS ? bin : -1;
}

/* One triangle v[0..2] of a WORLD polygon with its list and TSP word, weight k (the stride), the frame fw x fh. */
static inline void pvr_s3d_focus_tri(PvrS3dFocusHist *h, const PvrVert *v, u32 list, u32 tsp, f32 fw, f32 fh, f32 k) {
    if (((tsp >> 26) & 7) == 1) return; /* additive */
    if (list == PVR_LIST_TRANS) {
        u32 am = v[0].col >> 24;
        if ((v[1].col >> 24) > am) am = v[1].col >> 24;
        if ((v[2].col >> 24) > am) am = v[2].col >> 24;
        if (am < 0x40) return;
    } else if (list != PVR_LIST_OPAQUE && list != PVR_LIST_PUNCH)
        return;
    f32 z0 = v[0].z, z1 = v[1].z, z2 = v[2].z;
    if (z0 == z1 && z1 == z2) return;
    f32 zmin = z0 < z1 ? z0 : z1, zmax = z0 < z1 ? z1 : z0;
    if (z2 < zmin) zmin = z2;
    if (z2 > zmax) zmax = z2;
    if (!(zmin > 0.0f && zmax < 0.999f && zmax <= PVR_S3D_FOCUS_RATIO * zmin)) return;
    f32 x0 = v[0].x, x1 = v[0].x, y0 = v[0].y, y1 = v[0].y;
    for (int i = 1; i < 3; i++) {
        if (v[i].x < x0) x0 = v[i].x;
        if (v[i].x > x1) x1 = v[i].x;
        if (v[i].y < y0) y0 = v[i].y;
        if (v[i].y > y1) y1 = v[i].y;
    }
    if (!(x0 > -1e30f && x1 < 1e30f && y0 > -1e30f && y1 < 1e30f)) return;
    if (!(x1 > 0.0f && x0 < fw && y1 > 0.0f && y0 < fh)) return;
    f32 area = 0.5f * ((v[1].x - v[0].x) * (v[2].y - v[0].y) - (v[2].x - v[0].x) * (v[1].y - v[0].y));
    if (area < 0.0f) area = -area;
    f32 bw = x1 - x0 > 1e-9f ? x1 - x0 : 1e-9f, bh = y1 - y0 > 1e-9f ? y1 - y0 : 1e-9f;
    f32 ox = ((x1 < fw ? x1 : fw) - (x0 > 0.0f ? x0 : 0.0f)) / bw, oy = ((y1 < fh ? y1 : fh) - (y0 > 0.0f ? y0 : 0.0f)) / bh;
    f32 sh = ox * oy;
    if (sh > 1.0f) sh = 1.0f;
    area *= sh;
    if (!(area >= 2.0f)) return;
    if (area > PVR_S3D_FOCUS_CAP) area = PVR_S3D_FOCUS_CAP;
    int b = pvr_s3d_focus_bin(sqrtf(zmin * zmax));
    if (b < 0) return;
    h->a[b] += area * k;
    h->n++;
}

/* Z_near of the histogram for a frame of fw x fh pixels, 0 when the area never reaches 4% of the frame. */
static inline f32 pvr_s3d_focus_znear(const PvrS3dFocusHist *h, f32 fw, f32 fh) {
    f32 amin = PVR_S3D_FOCUS_AMIN * fw * fh, cum = 0.0f;
    for (int b = 0; b < PVR_S3D_FOCUS_BINS; b++) {
        if (h->a[b] > 0.0f && cum + h->a[b] >= amin) {
            f32 frac = (amin - cum) / h->a[b];
            return exp2f(((f32)b + frac) / 6.0f);
        }
        cum += h->a[b];
    }
    return 0.0f;
}

/* The target of the focus: zn = Z_near (0 = none), zc_hi = the fixed glass, pulling = the controller pulls now. */
static inline f32 pvr_s3d_focus_target(f32 zn, f32 zc_hi, int pulling) {
    if (!(zn > 0.0f)) return zc_hi;
    f32 lim = pulling ? PVR_S3D_FOCUS_HOLD : PVR_S3D_FOCUS_PULL;
    if (zn * 0.95f < lim * zc_hi) {
        f32 t = zn * 0.95f;
        if (t < PVR_S3D_FOCUS_FLOOR) t = PVR_S3D_FOCUS_FLOOR;
        return t < zc_hi ? t : zc_hi;
    }
    return zc_hi;
}

/* What the controller sees per post. */
typedef struct PvrS3dFocusIn {
    int dynamic;     /* pvr_s3d_focus_dynamic() */
    int hold;        /* paused, dying, a movie: Zc holds */
    u32 key[4];      /* event, level, act, game mode */
    f32 zc_hi;       /* the look's Zc for this picture (the fixed glass) */
    f32 znear;       /* pvr_s3d_focus_znear() of this picture, 0 = none */
    u32 fields;      /* fields since the previous post (the glide's clock), at least 1 */
} PvrS3dFocusIn;

typedef struct PvrS3dFocusState {
    int have;
    f32 zc;          /* the focus's Zc */
    f32 hi;          /* the previous post's zc_hi */
    int pulling;
    int jump;        /* posts in a row with a jump above 1.4 times */
    u32 key[4];
    f32 recent[PVR_S3D_FOCUS_MINN]; /* the last pictures' targets (0 = none) */
    int nrecent;
} PvrS3dFocusState;

/* Dynamic: an event, the results latch outside the adventure fields (game mode 5: field dialogue sets it too), the
 * menus; never while paused (0x10), dying (6, 8) or in a movie. */
static inline int pvr_s3d_focus_dynamic(s32 ev, int results, int menus, u32 mode, u32 ls, int movie) {
    if (movie || ls == 0x10 || ls == 6 || ls == 8) return 0;
    return ev != -1 || (results && mode != 5) || menus;
}

/* One post: returns the Zc to use. While nothing pulls, that is exactly zc_hi (the look's glass), and never more. */
static inline f32 pvr_s3d_focus_step(PvrS3dFocusState *s, const PvrS3dFocusIn *in) {
    int keych = !s->have || s->key[0] != in->key[0] || s->key[1] != in->key[1] || s->key[2] != in->key[2] ||
                s->key[3] != in->key[3];
    for (int k = 0; k < 4; k++) s->key[k] = in->key[k];
    if (!s->have || s->zc >= s->hi || s->zc > in->zc_hi) s->zc = in->zc_hi; /* at the fixed glass: follow it */
    s->have = 1;
    s->hi = in->zc_hi;
    if (in->hold) return s->zc;
    f32 target = in->zc_hi;
    if (keych) s->nrecent = 0;
    if (in->dynamic) {
        if (!(in->znear > 0.0f)) return s->zc; /* nothing compact on screen (black, loading): hold */
        target = pvr_s3d_focus_target(in->znear, in->zc_hi, s->pulling);
        /* the nearest of the last PVR_S3D_FOCUS_MINN targets */
        for (int k = PVR_S3D_FOCUS_MINN - 1; k > 0; k--) s->recent[k] = s->recent[k - 1];
        s->recent[0] = target;
        if (s->nrecent < PVR_S3D_FOCUS_MINN) s->nrecent++;
        for (int k = 1; k < s->nrecent; k++)
            if (s->recent[k] < target) target = s->recent[k];
    } else
        s->nrecent = 0;
    s->pulling = target < in->zc_hi;
    f32 r = target > s->zc ? target / s->zc : s->zc / target;
    s->jump = r > PVR_S3D_FOCUS_JUMP ? s->jump + 1 : 0;
    if ((keych && in->dynamic) || s->jump >= 2) {
        s->zc = target;
        s->jump = 0;
        return s->zc;
    }
    if (s->pulling && r <= 1.0f + PVR_S3D_FOCUS_BAND) return s->zc; /* a still shot keeps a still Zc */
    f32 step = PVR_S3D_FOCUS_GLIDE * (f32)(in->fields ? in->fields : 1u), l = log2f(target / s->zc);
    if (l >= -step && l <= step) s->zc = target;
    else s->zc *= exp2f(l > 0.0f ? step : -step);
    if (s->zc > in->zc_hi) s->zc = in->zc_hi;
    return s->zc;
}

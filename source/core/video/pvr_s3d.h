#pragma once
/* Stereo 3D: the flat-layer rule and the shift of each vertex per eye (the top screen in 3D).
 *
 * Used by the 3DS renderer (source/platform/3ds/pvr_c3d.c: the classes in the render build, the shader's vectors
 * in the present) and by the host's reference (source/platform/host/pvr_soft.c and stereo_soft.c, SA_S3D_FLAT=3ds;
 * tests/s3d_check.c), so the two cannot differ. Pure functions of their arguments, no state, no game memory. Nothing
 * that the gates hash includes this file.
 *
 * The shift: a vertex with z = 1/w (1/(view distance); the near plane is 1.0) moves
 * horizontally by e * S * t screen pixels, e = -1 left eye, +1 right eye, S = the shift of a point at infinity (the
 * strength, 0..15 px of the 400-pixel top screen, 0..21 with the setting Stronger 3D), and t a factor per class of the
 * vertex's polygon:
 *   PVR_S3D_SCREEN  t = 0                   screen depth (menu pictures, movies, full-width bands, the lens flare)
 *   PVR_S3D_WORLD   t = max(1 - Zc z', -P') the 3D world: 1 at infinity, 0 at distance Zc, -P' at the pop-out clamp
 *   PVR_S3D_FRONT   t = -F P'               the front plane of the clamped world (HUD, subtitles, names)
 *   PVR_S3D_FAR     t = 1                   at infinity: additive near layers (the sun's glow and flare, light
 *                                           glare) with the key stereo_glow 1 (the default) or 2, else SCREEN
 *   PVR_S3D_M_*     the layers of the game's menus (pvr_s3d_menu.h, run after the rule below for a picture of the
 *                   menus): a flat layer t = PVR_S3D_MT_*, a model t = max(T (1 - ZC z'), 0)
 * z' = z clamped as the vertex shader does it (1e-6..1e6, NaN -> 1e-6). P' = min(P, 6 / S): P * S never exceeds
 * 6 px. Zc is 40 in the game's menus (the title's backdrop mesh sits near screen depth). F = the front plane's factor
 * (0..1; the PC tools' key, 1 in the game).
 *
 * In the shader (pvr_gpu3d.v.pica) the shift is one uniform vector per run of batches, (x, y, z, w): t = max(1 + y z',
 * z), ndc_y += x t (ndc_y is the screen's horizontal and decreases to the right; one screen pixel is 1/200 of it, so
 * WORLD's x is a = -e S / 200). The shader does not read w: it is what the renderer widens a layer of the menus by
 * (pvr_s3d_wide), 0 for every other class. The classes' vectors are pvr_s3d_vectors(); pvr_s3d_eval() computes what
 * the shader adds, for the host.
 *
 * Class 0 is SCREEN, so a zeroed class byte (a batch made by memset, a mono frame) means "no shift".
 *
 * The game itself has no pop-out: it always posts P = 0 (nothing in front of the screen, no frame in front) and
 * the look "by scene" (pvr_c3d.c s3d_post), and its strength comes from the 3D slider (pvr_s3d_slider_px). The
 * pop-out P, the frame in front and the other looks stay in these headers as pure functions for the PC tools, the
 * cut's proof and the tests, which still measure them. */
#include "core/types.h"
#include "core/video/ta.h"

enum {
    PVR_S3D_SCREEN = 0, PVR_S3D_WORLD = 1, PVR_S3D_FRONT = 2, PVR_S3D_FAR = 3,
    /* the menus' layers (pvr_s3d_menu.h gives them; no picture outside the menus has one) */
    PVR_S3D_M_BACK = 4, PVR_S3D_M_MESH = 5, PVR_S3D_M_MODEL = 6, PVR_S3D_M_DEEP = 7, PVR_S3D_M_PANEL = 8,
    PVR_S3D_M_PAGE = 9, PVR_S3D_M_WIN = 10, PVR_S3D_M_MODEL2 = 11,
    PVR_S3D_NCLASS = 12
};

#define PVR_S3D_ZC_MENUS 40.0f    /* Zc while the frame was posted in the game's menus (game mode 0xA / 0xB) */
#define PVR_S3D_POP_PX_MAX 6.0f   /* the pop-out P * S is held to this many pixels (P') */
#define PVR_S3D_S_MAX 15.0f       /* the strength with the 3D slider at its top, px per eye at infinity; more needs wider edges in
                                   * core/natives/offscreen.h: it is 30 dots of a 4:3 picture, and they lie 32 out */
#define PVR_S3D_STRONG_PX 21      /* ... with the setting Stronger 3D on: 1.4 times as much (the test key stereo_strong_px) */
#define PVR_S3D_STRONG_MIN 15     /* the test key's range; the higher end is the most that any picture is ever cut for */
#define PVR_S3D_STRONG_MAX 24     /* (48 dots of a 4:3 picture; offscreen.h's wide sides lie 50 out) */
#define PVR_S3D_Z_FAR 1e-4f       /* a constant 1/w at or below: the menu picture, its text, the movie quad */
#define PVR_S3D_Z_NEAR 0.3f       /* a constant 1/w at or above: the HUD, subtitles, names, fades, the lens flare */
/* The menus' layers (pvr_s3d_menu.h): their t, the screen 0 and infinity 1. */
#define PVR_S3D_MT_BACK 0.96f     /* the backdrop */
#define PVR_S3D_MT_DEEP 0.67f     /* a picture far behind the page's panels */
#define PVR_S3D_MT_PANEL 0.45f    /* a panel of the page */
#define PVR_S3D_MT_PAGE 0.29f     /* the page: its texts, buttons, icons */
#define PVR_S3D_MT_WIN 0.08f      /* a pop-up window's panel (what lies on it: 0, the screen) */
/* ... and the models: t = max(T (1 - ZC z), 0), T the most one can have. The title's water (1/w 0.0227 to 0.0273):
 * 0.85 to 0.77; the character (0.038 to 0.067): 0.29, the page's, to 0. Nothing in the menus passes 1. */
#define PVR_S3D_MT_MESH 1.20f
#define PVR_S3D_M_ZC_MESH 13.0f
#define PVR_S3D_MT_MODEL 0.67f
#define PVR_S3D_M_ZC 15.0f

/* z as the vertex shader clamps it: max(z, 1e-6) with NaN -> 1e-6, then min(z', 1e6). */
static inline f32 pvr_s3d_zclamp(f32 z) {
    if (!(z >= 1e-6f)) return 1e-6f; /* NaN lands here (the shader's max takes its second operand) */
    return z < 1e6f ? z : 1e6f;
}

/* P' = min(P, 6 / S): the pop-out never exceeds 6 px, whatever the keys say. */
static inline f32 pvr_s3d_pprime(f32 pop, f32 s) {
    if (!(pop >= 0.0f)) pop = 0.0f;
    if (s > 0.0f && pop * s > PVR_S3D_POP_PX_MAX) return PVR_S3D_POP_PX_MAX / s;
    return pop;
}

/* The pop-out the cut and the shader must share. The cut's knee (pvr_s3d_cut.h) is made at the FULL strength
 * (pvr_s3d_full in the game), the shader's vectors at the slider's strength; both take pvr_s3d_pop_eff(P, S_full)
 * (below), the pop-out held to 0.5 and to PVR_S3D_POP_PX_MAX / S_full, whose pvr_s3d_pprime is itself at every
 * strength up to S_full: the two bend on the same line at every slider position. Up to 12 px it is P. The looks
 * (pvr_s3d_look.h) give no more than 0.5, and the configured keys are held to it (pvr_s3d_look_key). A constant: it
 * must not follow the full strength. */
#define PVR_S3D_POP_MAX 0.5f
static inline f32 pvr_s3d_pop_max(f32 pop) {
    if (!(pop >= 0.0f)) return 0.0f;
    return pop > PVR_S3D_POP_MAX ? PVR_S3D_POP_MAX : pop;
}

/* The full strength, px per eye at infinity with the 3D slider at its top: PVR_S3D_S_MAX, or strong_px (held to its
 * range) with the setting Stronger 3D on (config stereo_strong). Every picture is classed and cut for one full strength,
 * and the slider's line, the filter, the cull's margin and what lies outside the picture (natives/offscreen.h) go by the
 * same number; when it may change is s3d_plan.h's s3d_full_step. */
static inline f32 pvr_s3d_full(int strong, int strong_px) {
    if (!strong) return PVR_S3D_S_MAX;
    if (strong_px < PVR_S3D_STRONG_MIN) strong_px = PVR_S3D_STRONG_MIN;
    if (strong_px > PVR_S3D_STRONG_MAX) strong_px = PVR_S3D_STRONG_MAX;
    return (f32)strong_px;
}

/* The strength from the 3D slider: 0 (a 2D picture) with the slider at its bottom; from PVR_S3D_SL_ON up a straight
 * line from PVR_S3D_S_LOW px per eye at infinity to PVR_S3D_S_MAX at the top (4.5 px is the middle of the earlier Low 3
 * and Medium 6, 15 px the middle of Very high 12 and Extra high 18), or the same line stretched to another full strength
 * (Stronger 3D: 21 px, so 1.4 times as much at every place of the slider, 6.3 at its low end). *on is the caller's
 * state: on from PVR_S3D_SL_ON, off again below PVR_S3D_SL_OFF, so that a reading that wavers just above the bottom does
 * not switch 3D on and off. sl is clamped to 0..1 (NaN: 0). Never above full, the strength the pictures are cut for. */
#define PVR_S3D_S_LOW 4.5f
#define PVR_S3D_SL_ON 0.03f
#define PVR_S3D_SL_OFF 0.015f
static inline f32 pvr_s3d_slider_px(f32 sl, int *on, f32 full) {
    if (!(sl >= 0.0f)) sl = 0.0f;
    if (sl > 1.0f) sl = 1.0f;
    *on = *on ? sl >= PVR_S3D_SL_OFF : sl >= PVR_S3D_SL_ON;
    if (!*on) return 0.0f;
    f32 t = (sl - PVR_S3D_SL_ON) / (1.0f - PVR_S3D_SL_ON); /* 1 exactly at the top */
    if (t < 0.0f) t = 0.0f; /* held between OFF and ON: the bottom of the line */
    const f32 low = PVR_S3D_S_LOW * (full / PVR_S3D_S_MAX), px = low + (full - low) * t; /* full 15: low is 4.5 to the bit */
    return px > full ? full : px;
}

/* The pop-out of a picture built for the full strength s_full: the one value the cut and the shader share. */
static inline f32 pvr_s3d_pop_eff(f32 pop, f32 s_full) { return pvr_s3d_pprime(pvr_s3d_pop_max(pop), s_full); }

/* zn = (1 + P) / Zc: from this constant 1/w on, WORLD's clamp is the front plane (P the picture's pop-out, not the
 * slider's P'; the post gives it through pvr_s3d_zn_eff below). */
static inline f32 pvr_s3d_zn(f32 pop, f32 zc) { return (1.0f + pop) / zc; }

/* The class rule's zn for a picture built for the full strength s_full: from the pop-out the cut and the shader share
 * (pvr_s3d_pop_eff), so that the rule's limit is the WORLD clamp's knee at every full strength, and two pop-outs
 * whose pop_eff is equal (0.25 and 0.5 at 24 px) classify alike. Up to 12 px it is pvr_s3d_zn(P, Zc) bit for bit for
 * P 0 to 0.5 (pop_eff is P there). */
static inline f32 pvr_s3d_zn_eff(f32 pop, f32 s_full, f32 zc) { return pvr_s3d_zn(pvr_s3d_pop_eff(pop, s_full), zc); }

/* The strength a picture is presented at: never above the full strength its cut and pop-out were made for (the
 * post's s_full). A picture shown above it would be shown at a strength where pvr_s3d_pprime could lower the
 * shader's pop-out below the cut's knee, and the cut's error grows with the strength; a forced test strength
 * (stereo_force) and the filter's dead band are held to it the same way. Not above 0 (NaN too): 0. */
static inline f32 pvr_s3d_present_px(f32 s, f32 s_full) {
    if (!(s > 0.0f)) return 0.0f;
    return s > s_full ? s_full : s;
}

/* Zc of WORLD polygons: the configured one, 40 in the menus. */
static inline f32 pvr_s3d_zc_at(f32 zc, int menus) { return menus ? PVR_S3D_ZC_MENUS : zc; }

/* A whole pixel coordinate (x == floor(x)): NaN is not, an infinity and |v| >= 2^23 are. */
static inline int pvr_s3d_whole(f32 v) {
    if (v > -8388608.0f && v < 8388608.0f) return (f32)(s32)v == v;
    return v == v;
}

/* ---- the class changes (docs/design/stereo-3d.md), through pvr_s3d_class_ex ----
 *
 * The Sky Chase lock-on cursor is drawn at one invented depth, 1/w = 1/150 (these exact float bits; no other
 * polygon outside the menus has them in the census). The whole-pixel test put one of its two squares on the glass
 * for single pictures when it rested; it now always takes PVR_S3D_CURSOR_CLASS: WORLD (its own depth, 4 px behind
 * the glass at S 6) by default, PVR_S3D_SCREEN to put it on the glass instead (the one-line choice). */
#define PVR_S3D_CURSOR_ZBITS 0x3BDA740Du
#define PVR_S3D_CURSOR_CLASS PVR_S3D_WORLD
/* The lens flare's light (stereo_glow=2): three of the flare's elements mark the light itself, by their exact 1/w
 * and words: 1/1.9 (bits 0x3F06BCA1, additive), 1/1.0 (0x3F800000, additive, textured, a 64x64 texture) and the
 * sun's disc at 1/3 (0x3EAAAAAA, the same). They go to infinity in the levels of PVR_S3D_SUN_LEVELS, where the
 * light is the sun over the sky; the rings stay on the glass. Elsewhere the flare's light is a lamp or a
 * searchlight on geometry (Chaos 0, 2, 4): those levels are left out. */
#define PVR_S3D_SUN_Z1 0x3F06BCA1u
#define PVR_S3D_SUN_Z2 0x3F800000u
#define PVR_S3D_SUN_DISC 0x3EAAAAAAu
#define PVR_S3D_TSP_SIZE_64 0x1Bu /* the TSP's texture size bits (5-0) of a 64x64 texture */
/* Levels (SADX ids, bit n = level n) where the census saw the sun's disc in the frame and mostly over the sky (the
 * depth under it below 1/w 0.002), as far as the census has seen: Emerald Coast (1: 43 of 47 kept frames), Windy
 * Valley (2: 33 of 40; it was seen only at its level start, the 7 others there too, over geometry) and Sky Chase
 * act 1 (36: 24 of 24). Left out: Red Mountain (5: 19 of 29), Ice Cap (8: 2 of 16) and the lamps of Chaos 0, 2 and
 * 4 (docs/design/stereo-3d.md). The rule acts only outside events (pvr_s3d_sun_at): in level 1's cutscene
 * EV0031 the low sun lies over land. */
#define PVR_S3D_SUN_LEVELS ((1ull << 1) | (1ull << 2) | (1ull << 36))

/* The float's bits. */
static inline u32 pvr_s3d_fbits(f32 f) {
    union { f32 f; u32 u; } b;
    b.f = f;
    return b.u;
}

/* The "menus" of the class rule: the game's menus (pvr_hud_menus(), game modes 0xA and 0xB) and also the Game
 * Instruction pages (game modes 0x12 and 0x13). A flag of the 3D rule's own: pvr_hud_menus() is not changed, as the
 * HUD classifier uses it. */
static inline int pvr_s3d_menus(int hud_menus, u32 game_mode) {
    return hud_menus || game_mode == 0x12u || game_mode == 0x13u;
}

/* 1 when the level's flare light is the sun (PVR_S3D_SUN_LEVELS). */
static inline int pvr_s3d_sun_level(u32 level) { return level < 64 && ((PVR_S3D_SUN_LEVELS >> level) & 1); }
/* PvrS3dClassIn.sun at the post: a sun level and no event running (event -1). */
static inline int pvr_s3d_sun_at(u32 level, s32 event) { return event == -1 && pvr_s3d_sun_level(level); }

/* The levels that are never shown in 3D, whatever the slider says: both acts of Sky Chase. The game draws the lock-on
 * cursor over the ships at one depth of its own, so in 3D it floats before or behind what it marks. The strength is 0
 * there (pvr_c3d.c s3d_sample) and every picture is the flat one, as with the slider down; behind them the slider
 * counts again. Only while the game is in a level (game modes 4, 5 and 9: a stage, a field, a trial): a number left
 * over from one must not keep the title and the menus flat. */
#define PVR_S3D_FLAT_LEVELS ((1ull << 36) | (1ull << 37))
static inline int pvr_s3d_flat_place(u32 game_mode, u32 level) {
    return (game_mode == 4u || game_mode == 5u || game_mode == 9u) && level < 64 && ((PVR_S3D_FLAT_LEVELS >> level) & 1);
}

/* One of the light's own elements: additive (SRC_ALPHA, ONE) and one of the three exact patterns. */
static inline int pvr_s3d_sun_light(f32 z, u32 isp, u32 tsp) {
    if (!((tsp >> 29) == 4 && ((tsp >> 26) & 7) == 1)) return 0;
    u32 b = pvr_s3d_fbits(z);
    if (b == PVR_S3D_SUN_Z1) return 1;
    return (b == PVR_S3D_SUN_Z2 || b == PVR_S3D_SUN_DISC) && ((isp >> 25) & 1) && (tsp & 0x3Fu) == PVR_S3D_TSP_SIZE_64;
}

/* What the class rule needs besides the triangle. */
typedef struct PvrS3dClassIn {
    int menus;    /* pvr_s3d_menus() at the post (the basic rule: pvr_hud_menus()) */
    f32 zn;       /* pvr_s3d_zn_eff(P, S_full, Zc), P and Zc as CONFIGURED (a look that moves the glass does not move it) */
    f32 frame_w;  /* the frame's width in Dreamcast pixels, at most 640 */
    int glow;     /* stereo_glow: 0 additive near layers on the glass, 1 at infinity, 2 the sun's light at infinity
                   * (only when sun is set), the rest on the glass */
    int sun;      /* pvr_s3d_sun_at() of the level and event at the post */
    int cursor;   /* 1: the Sky Chase cursor takes PVR_S3D_CURSOR_CLASS; 0: the basic rule */
} PvrS3dClassIn;

/* The flat-layer rule for one polygon, from its first triangle v[0..2] (the 3DS class pass takes the first
 * triangle of each run of tri_poly), its ISP and TSP words and in. */
static inline int pvr_s3d_class_ex(const PvrVert *v, u32 isp, u32 tsp, const PvrS3dClassIn *in) {
    if (!(v[0].z == v[1].z && v[1].z == v[2].z)) return PVR_S3D_WORLD; /* varying 1/w; NaN lands here */
    f32 z = v[0].z;
    f32 x0 = v[0].x, x1 = v[0].x;
    for (int k = 1; k < 3; k++) {
        if (v[k].x < x0) x0 = v[k].x;
        if (v[k].x > x1) x1 = v[k].x;
    }
    int wide = x0 <= 1.0f && x1 >= in->frame_w - 1.0f;
    if (z <= PVR_S3D_Z_FAR) return PVR_S3D_SCREEN;
    if (z >= PVR_S3D_Z_NEAR) {
        int additive = (tsp >> 29) == 4 && ((tsp >> 26) & 7) == 1; /* SRC_ALPHA, ONE: the lens flare, glows */
        if (in->glow == 2 && in->sun && pvr_s3d_sun_light(z, isp, tsp)) return PVR_S3D_FAR; /* before the wide test */
        if (wide) return PVR_S3D_SCREEN; /* a frame-wide flash or fade stays at screen depth */
        if (additive) return in->glow == 1 ? PVR_S3D_FAR : PVR_S3D_SCREEN;
        return PVR_S3D_FRONT;
    }
    if (in->menus) return PVR_S3D_SCREEN;
    if (z >= in->zn) return wide ? PVR_S3D_SCREEN : PVR_S3D_WORLD;
    if (in->cursor && pvr_s3d_fbits(z) == PVR_S3D_CURSOR_ZBITS) return PVR_S3D_CURSOR_CLASS;
    for (int k = 0; k < 3; k++)
        if (!pvr_s3d_whole(v[k].x) || !pvr_s3d_whole(v[k].y)) return PVR_S3D_WORLD;
    return PVR_S3D_SCREEN; /* title cards, tints, loading black */
}

/* The basic rule: pvr_s3d_class_ex without the class changes. Its TSP word,
 * menus = pvr_hud_menus() when the frame was posted, zn = pvr_s3d_zn(P, Zc), the frame's width in Dreamcast pixels
 * (the tile area's, at most 640: both callers cap it) and glow = the test key stereo_glow (non-zero: additive near
 * layers at infinity instead of screen depth). */
static inline int pvr_s3d_class(const PvrVert *v, u32 tsp, int menus, f32 zn, f32 frame_w, int glow) {
    PvrS3dClassIn in;
    in.menus = menus;
    in.zn = zn;
    in.frame_w = frame_w;
    in.glow = glow ? 1 : 0;
    in.sun = 0;
    in.cursor = 0;
    return pvr_s3d_class_ex(v, 0, tsp, &in);
}

/* The shader's vector per class for one eye (eye -1 left, +1 right), as (x, y, z, w) = vec[c][0..3]: s = the
 * strength in px (0 to the full strength), zc and pop = Zc and P as configured, flat = F (0..1), menus as at the post. */
static inline void pvr_s3d_vectors(f32 s, int eye, f32 zc, f32 pop, f32 flat, int menus, f32 vec[PVR_S3D_NCLASS][4]) {
    f32 a = (f32)(-eye) * s / 200.0f;
    f32 pp = pvr_s3d_pprime(pop, s);
    for (int c = 0; c < PVR_S3D_NCLASS; c++) vec[c][0] = vec[c][1] = vec[c][2] = vec[c][3] = 0.0f;
    vec[PVR_S3D_WORLD][0] = a;
    vec[PVR_S3D_WORLD][1] = -pvr_s3d_zc_at(zc, menus);
    vec[PVR_S3D_WORLD][2] = -pp;
    vec[PVR_S3D_FRONT][0] = -flat * pp * a;
    vec[PVR_S3D_FAR][0] = a; /* t = max(1 + 0 z', 0) = 1 */
    /* the menus' layers, in the order of their classes: T, ZC, whether it is widened */
    static const struct { f32 t, zc, wide; } m[PVR_S3D_NCLASS - PVR_S3D_M_BACK] = {
        {PVR_S3D_MT_BACK, 0.0f, 1.0f},
        {PVR_S3D_MT_MESH, PVR_S3D_M_ZC_MESH, 1.0f},
        {PVR_S3D_MT_MODEL, PVR_S3D_M_ZC, 0.0f},
        {PVR_S3D_MT_DEEP, 0.0f, 1.0f},
        {PVR_S3D_MT_PANEL, 0.0f, 0.0f},
        {PVR_S3D_MT_PAGE, 0.0f, 1.0f},
        {PVR_S3D_MT_WIN, 0.0f, 0.0f},
        {PVR_S3D_MT_MODEL, 2.0f * PVR_S3D_M_ZC, 0.0f},
    };
    for (int c = PVR_S3D_M_BACK; c < PVR_S3D_NCLASS; c++) {
        const f32 t = m[c - PVR_S3D_M_BACK].t, zcm = m[c - PVR_S3D_M_BACK].zc;
        vec[c][0] = a * t;
        if (zcm > 0.0f) vec[c][1] = -zcm;
        vec[c][3] = m[c - PVR_S3D_M_BACK].wide * t * s / 200.0f; /* pvr_s3d_wide */
    }
}

/* How much wider a menu layer is drawn, about the middle of the picture (1: as it is): by the most it is moved, over
 * half the picture's width topw on the 400-pixel screen, so that a layer over the whole picture reaches both side
 * edges in both eyes. The vertex shader has no word for it: pvr_c3d.c gives such a layer its own two numbers of the
 * placement (xform.x and kpos.y times this; the picture's middle is ndc_y 0). */
static inline f32 pvr_s3d_wide(const f32 vec[4], f32 topw) { return 1.0f + vec[3] * 400.0f / topw; }

/* What the shader adds to ndc_y for a vertex at 1/w z under the vector vec: x * max(1 + y z', z). In screen
 * pixels to the right that is -200 times it (the host's eye pictures: times the frame's width / the picture's). */
static inline f32 pvr_s3d_eval(const f32 vec[4], f32 z) {
    f32 t = 1.0f + vec[1] * pvr_s3d_zclamp(z);
    if (!(t >= vec[2])) t = vec[2];
    return vec[0] * t;
}

/* ---- the left and right edges (docs/design/stereo-3d.md "Edges") ----
 *
 * With no pop-out (the game) nothing is in front of the screen and the full picture is shown. With a pop-out (the
 * PC tools only), near things cut
 * by a side edge would stand in front of the frame that cuts them: the frame in front puts the frame on the front
 * plane. The left eye loses n screen pixels at its left edge, the right eye n at its right edge, n = 2 P' S rounded
 * up (a frame never behind the front plane), times pct / 100 (0 off), at most 12. The
 * frame's disparity is then -n = -2 P' S at both edges, exactly the front plane's. */
static inline int pvr_s3d_win_px(f32 s, f32 pop, int pct) {
    if (!(s > 0.0f)) return 0;
    f32 n = 2.0f * pvr_s3d_pprime(pvr_s3d_pop_max(pop), s) * s * (f32)(pct < 0 ? -pct : pct) / 100.0f;
    if (!(n > 0.0f)) return 0;
    int i = (int)n;
    if (n - (f32)i > 0.01f) i++; /* up, but not for a float's last bit */
    return i > 12 ? 12 : i;
}

/* The columns [*x0, *x1) of the picture (0..w screen pixels, left to right) that one eye shows: bars pixels off both
 * sides (the fixed test key stereo_edge), and win more off the left side for the left eye (eye -1) and off the right
 * side for the right eye (+1); swap the other way round, to check the direction. */
static inline void pvr_s3d_window(int w, int eye, int bars, int win, int swap, int *x0, int *x1) {
    int a = bars, b = w - bars;
    if ((eye < 0) != (swap != 0)) a += win;
    else b -= win;
    if (b < a) b = a;
    *x0 = a;
    *x1 = b;
}

/* The draw order's cull margin in a frame drawn as a pair (core/video/ta_cull.h, ta.h g_ta_cull_xpad): the largest
 * sideways shift of a vertex in frame pixels, S_full * (frame width / the picture's width on the 400-pixel screen)
 * (the pop-out side is never larger: P' <= P <= PVR_S3D_POP_MAX = 0.5), plus one pixel. */
static inline f32 pvr_s3d_cull_pad(f32 s_full, f32 frame_w, f32 topw) {
    if (!(s_full > 0.0f) || !(frame_w > 0.0f) || !(topw > 0.0f)) return 0.0f;
    return s_full * frame_w / topw + 1.0f;
}

/* The strength's filter: raw = the slider's strength in px, held to the full strength. S keeps its value until raw
 * differs from it by more than 0.2 px (but is never above full: Stronger 3D may just have been turned off); stereo turns
 * on when S >= 0.5 px and off again below 0.4 px. Returns the strength to use, 0 = off. */
typedef struct PvrS3dFilter {
    f32 s;  /* the filtered value */
    int on;
} PvrS3dFilter;
static inline f32 pvr_s3d_filter(PvrS3dFilter *fl, f32 raw, f32 full) {
    if (!(raw >= 0.0f)) raw = 0.0f;
    if (raw > full) raw = full;
    if (fl->s > full) fl->s = full;
    f32 d = raw - fl->s;
    if (d > 0.2f || d < -0.2f || raw == 0.0f) fl->s = raw;
    if (fl->on ? fl->s < 0.4f : fl->s >= 0.5f) fl->on ^= 1;
    return fl->on ? fl->s : 0.0f;
}

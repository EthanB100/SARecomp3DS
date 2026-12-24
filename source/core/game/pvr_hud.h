#pragma once
/* HUD polygon classifier for captured PowerVR frames (rendering only).
 *
 * Tags the polygons of Sonic Adventure's 2D gameplay HUD (TIME, timer, ring
 * counter, lives icon and count, boss "Target" gauge) so a platform renderer
 * can draw them on another screen (the 3DS bottom screen). It reads the
 * PvrFrame and, for the boss name, one game variable in main RAM; emulation
 * state is never touched, so replays stay deterministic. */
#include "core/video/ta.h"

enum {
    PVR_HUD = 1,        /* HUD polygon: draw on the bottom screen only */
    PVR_HUD_MIRROR = 2, /* full-screen fade drawn over the HUD on the Dreamcast:
                           draw it on the top screen as usual and again on the
                           bottom screen after the HUD (optional) */
    PVR_HUD_RIGHT = 4,  /* with PVR_HUD: rect centre in the right half of the frame */
    PVR_HUD_LOW = 8,    /* with PVR_HUD: rect centre in the lower half of the frame */
    PVR_HUD_GAUGE = 16, /* with PVR_HUD: a piece of SA's boss gauge (label, frame or
                           fill); the bottom screen places it as a whole (PvrHudInfo) */
    PVR_HUD_LABEL = 32, /* with PVR_HUD_GAUGE: the gauge's "Target:" label sprite; the
                           bottom screen may draw the boss name instead (hud_name);
                           without it: the race display (pvr_hud_is_race) */
    PVR_HUD_UNDER = 64, /* a tile of the game's menu picture, or (the title) a sprite of the
                           logo over it (PvrHudSnap.menus only): it stays on the top screen and
                           is drawn again on the bottom screen, in draw order, at its own place */
    PVR_HUD_MESH = 128, /* (the title) a triangle of the rippling mesh that shows the menu
                           picture: stays on top; the bottom screen gets PvrHudInfo.synth
                           instead, at the first one in draw order (only with the logo found:
                           the mesh's textures hold the logo's shadow) */
};

/* The game's menu picture (main menu, character select, options; the title as a mesh): one 640x512 picture of
 * eight tiles, four 256x256 at x 0 and 256, four 128x128 at x 512 (y 0, 128, 256, 384), UV 0..1 each. */
#define PVR_HUD_TILES 8

/* The bottom screen's guard (pvr_hud_fit_box): what a kind of moved element needs to stay inside the 320x240 screen,
 * applied by pvr_hud_place after its own placement: placed' = placed * s + t (pvr_hud_place's units, 2x bottom px).
 * Kinds: the four corners (index = PVR_HUD_RIGHT / PVR_HUD_LOW bits >> 2: 0 top-left, 1 top-right, 2 bottom-left,
 * 3 bottom-right; one fit per corner keeps its elements' layout), the race display, the boss gauge (with the
 * top-right corner's fit unless it is centred). */
typedef struct PvrHudFit { f32 s, tx, ty; } PvrHudFit;
enum { PVR_HUD_FIT_RACE = 4, PVR_HUD_FIT_GAUGE = 5, PVR_HUD_FIT_KINDS = 6 };
#define PVR_HUD_FIT_MARGIN 8.0f /* a moved element keeps this far from the edge, as SA's own HUD does (TIME at x 8) */
#define PVR_HUD_FITP_MAX 4      /* race heads moved one by one */
static inline u32 pvr_hud_fit_kind_of(u8 flags) { return ((u32)flags >> 2) & 3u; }

/* The guard's arithmetic. b: an element's box on the bottom screen (x0, y0, x1, y1, pixels). Inside the 320x240
 * screen: 0 and the identity. Else 1: a box wider (taller) than the screen minus two margins is scaled down to fit
 * (one factor for both axes); an edge past the screen goes to the margin (only the axis that leaves is moved). */
static inline int pvr_hud_fit_box(const f32 b[4], PvrHudFit *fit) {
    const f32 W = 320.0f, H = 240.0f, M = PVR_HUD_FIT_MARGIN;
    fit->s = 1.0f; fit->tx = 0.0f; fit->ty = 0.0f;
    if (b[0] >= 0.0f && b[1] >= 0.0f && b[2] <= W && b[3] <= H) return 0;
    f32 w = b[2] - b[0], h = b[3] - b[1], s = 1.0f;
    if (w > W - 2.0f * M) s = (W - 2.0f * M) / w;
    if (h * s > H - 2.0f * M) s = (H - 2.0f * M) / h;
    f32 nx = b[0], ny = b[1], nw = w * s, nh = h * s;
    if (nx < 0.0f) nx = M;
    if (nx + nw > W) nx = W - M - nw;
    if (ny < 0.0f) ny = M;
    if (ny + nh > H) ny = H - M - nh;
    fit->s = s;
    fit->tx = 2.0f * (nx - b[0] * s);
    fit->ty = 2.0f * (ny - b[1] * s);
    return 1;
}

/* Sky Chase (levels 36 and 37) has a HUD of its own beside the lives: the score at the top left (the label SCORE and
 * five digits), which the game draws at depths far outside the other HUD's, and the Tornado's gauge right of the lives,
 * which reaches 32 pixels nearer to the middle than any other corner element. In these levels both are HUD too
 * (pvr_hud.c). On the bottom screen the score goes about where the time is in the other levels (its digits to y 20-36),
 * this far from its corner place (bottom-screen pixels): there the frame of act 2's boss gauge (y 40-72, from x 96)
 * would lie on the digits. */
#define PVR_HUD_SCORE_DX (-16.0f)
#define PVR_HUD_SCORE_DY (-20.0f)
static inline int pvr_hud_sky_chase(s32 level) { return level == 36 || level == 37; }

/* Per-render result beside the flags (pvr_hud_classify). Bottom-screen
 * coordinates are pixels of the 320x240 screen. */
typedef struct PvrHudInfo {
    int gauge;          /* SA's boss gauge found: its pieces carry PVR_HUD_GAUGE */
    f32 gauge_dx, gauge_dy; /* bottom-screen pixel = frame pixel + d */
    f32 label_dx;       /* its "Target:" label alone, further along its row: from the gauge's left end, where the
                           game draws it, to its right end when it would touch the time; else 0 */
    f32 tl_dx, tl_dy;   /* the top-left corner's elements, further on the bottom screen: Sky Chase's score; else 0 */
    f32 box[4];         /* the full gauge's frame in the frame (x0, y0, x1, y1): from the label's left
                           edge to the right cap; the label row is the 32 px above y0 */
    s32 level;          /* SA's current level number (see pvr_hud_boss_name), -1 if no gauge */
    const char *name;   /* the boss's name, NULL = unknown level: keep the game's label */
    f32 name_cx, name_y; /* bottom screen: centre x and top of the name line (16 px) */
    u32 race;           /* the game's race display (Tails' races): its polygons, the bar and the heads, 0 none */
    u32 under;          /* polygons tagged PVR_HUD_UNDER, the title's logo included (0 outside the game's menus) */
    /* (the title) the mesh's picture as eight flat quads, frame coordinates, UV 0..1: polygon poly gives the
     * render words and the texture, col the colour (the mesh's mean vertex colour with its highest alpha: steady
     * from picture to picture, and the fade follows the top) */
    u32 nsynth;
    struct { u32 poly; f32 x0, y0, x1, y1; u32 col; } synth[PVR_HUD_TILES];
    /* the guard (PvrHudFit): bit k = kind k would leave the bottom screen and is moved by fit[k]; fit_box[k] its box
       before (bottom-screen pixels), for the log */
    u32 fit_mask;
    PvrHudFit fit[PVR_HUD_FIT_KINDS];
    f32 fit_box[PVR_HUD_FIT_KINDS][4];
    /* the race display's heads moved on their own (a head past an edge): polygon and x shift (pvr_hud_place's units) */
    u32 nfitp, fitp_poly[PVR_HUD_FITP_MAX];
    f32 fitp_dx[PVR_HUD_FITP_MAX];
    u32 black;          /* how far the game has faded the whole picture to black: the alpha of its black
                           PVR_HUD_MIRROR polygons together, 0 (none) to 255 (all black: also under the opaque
                           polygon that a scene's own fade becomes there); PVR_HUD_EMPTY: a picture without a
                           single polygon */
} PvrHudInfo;

/* A piece of the game's race display (Tails' races: the bar and the heads): PVR_HUD | PVR_HUD_LABEL without
 * PVR_HUD_GAUGE, a combination the gauge never uses (its label always carries PVR_HUD_GAUGE). Only the classifier
 * sets it, only in levels (not PvrHudSnap.menus). */
#define PVR_HUD_RACE_BITS (PVR_HUD | PVR_HUD_LABEL)
/* With the HUD on the bottom screen, the bottom's own progress bar stands aside while one of the last this many
 * renders had the race display (PvrHudInfo.race): a render it was missed in does not bring the second bar back. */
#define PVR_HUD_RACE_HOLD 4
static inline int pvr_hud_is_race(u8 flags) {
    return (flags & (PVR_HUD | PVR_HUD_GAUGE | PVR_HUD_LABEL)) == PVR_HUD_RACE_BITS;
}
/* The gauge's "Target:" label (PVR_HUD_LABEL with PVR_HUD_GAUGE), which the boss name may replace. */
static inline int pvr_hud_is_label(u8 flags) {
    return (flags & (PVR_HUD_GAUGE | PVR_HUD_LABEL)) == (PVR_HUD_GAUGE | PVR_HUD_LABEL);
}

/* Polygons that own triangles: tri_poly is non-decreasing, so this is the
 * last triangle's polygon index + 1. */
static inline u32 pvr_frame_npolys(const PvrFrame *f) {
    return f->ntris ? f->tri_poly[f->ntris - 1] + 1 : 0;
}

/* flags[i] = PVR_HUD (| PVR_HUD_RIGHT | PVR_HUD_LOW | PVR_HUD_GAUGE |
 * PVR_HUD_LABEL) / PVR_HUD_MIRROR / 0 for polygon i (cap = size of flags;
 * polygons beyond it stay untagged, i.e. on the top screen). Returns the
 * number of PVR_HUD polygons. A HUD element is a group of candidate rects at
 * one 1/w that touch or are at most 2 pixels apart, or a boss gauge's label and
 * frame; it is tagged only when the group lies entirely in one corner zone
 * (outside the central cross, see pvr_hud.c), so every element fits in its
 * corner, and only when it is not drawn on (nearer than and touching) an element
 * that stays on the top screen: a display moves whole or stays whole, as Big's
 * fishing gauge and Egg Viper's long one. info (may be NULL: no gauge
 * search) gets the boss gauge and name. In the game's menus (snap->menus)
 * the tiles of the menu picture get PVR_HUD_UNDER and the title's mesh
 * PVR_HUD_MESH with its logo PVR_HUD_UNDER (info->under, info->synth), when
 * the whole picture (on the title: with the logo) is found;
 * neither counts in the return value. Frames whose render area is not
 * 640x480, or with more than 128 candidates, get no PVR_HUD tags. Not
 * reentrant (static scratch for the grouping). Cost: one pass over tri_poly
 * plus a header test per polygon; vertices are read only for translucent
 * sprite-type polygons; grouping is O(candidates^2), <= 1,000 tests for SA,
 * the gauge search O(labels x candidates) on the top-right ones. */
u32 pvr_hud_classify(const PvrFrame *f, u8 *flags, u32 cap, PvrHudInfo *info);

/* SA's boss name for the current level (s16 at 0x8C7492FA, read from main
 * RAM): "Chaos 0" ... "E-101 mkII" for levels 15-25, NULL otherwise. */
const char *pvr_hud_boss_name(s32 *level);

/* Audit helper (host tools): t = first triangle of a polygon with exactly
 * two triangles. 1 if it is a screen-aligned rectangle at one 1/w (box =
 * x0, y0, x1, y1; *z = 1/w); *cand = 1 if it also passes the per-rect HUD
 * test that precedes the corner-zone grouping. */
int pvr_hud_rect_info(const PvrFrame *f, u32 t, f32 box[4], f32 *z, int *cand);

/* Bottom-screen placement of a vertex of a tagged polygon, in the frame's own
 * coordinates: the bottom screen shows the W x H render area the way the top
 * screen shows the picture (W x H -> 320 x 240), so a renderer maps the result
 * with the top projection minus the 40-pixel pillarbox. The HUD comes at the
 * Dreamcast's own pixel size (2x the top picture), each element moved toward
 * its corner: x - 8 or x - 288, y - 8 or y - 240 in bottom-screen pixels (Sky
 * Chase's score: + info->tl_dx, + info->tl_dy more); the
 * boss gauge (PVR_HUD_GAUGE): + info->gauge_dx, + info->gauge_dy (by default
 * the top-right corner, a little lower, clear of the time beside it; centred
 * with g_pvr_hud_gauge_center), and its label
 * + info->label_dx, so that a long gauge's does not lie on the time; the race display
 * (pvr_hud_is_race): - 152, - 296, which puts the bar at (32,128)-(288,144) and
 * the heads' centres at y 120, where the bottom screen's own progress bar
 * draws the same picture (bottom_info.c RACE_X, RACE_Y, RACE_HEAD_Y).
 * Fades (PVR_HUD_MIRROR) always cover the whole screen. Then the guard: a kind of element that would leave the
 * screen is moved (scaled) inside by info->fit (pvr_hud_fit_box), a race head past an edge alone (info->fitp, by
 * its polygon index poly; ~0u: none), never drawn cut off. */
static inline void pvr_hud_place(const PvrHudInfo *info, u32 poly, u8 flags, f32 *x, f32 *y) {
    if (!(flags & PVR_HUD)) return;
    u32 k;
    if (pvr_hud_is_race(flags)) {
        *x = 2.0f * (*x - 152.0f);
        *y = 2.0f * (*y - 296.0f);
        k = PVR_HUD_FIT_RACE;
        for (u32 i = 0; info && i < info->nfitp; i++)
            if (info->fitp_poly[i] == poly) *x += info->fitp_dx[i];
    } else if ((flags & PVR_HUD_GAUGE) && info) {
        *x = 2.0f * (*x + info->gauge_dx + (pvr_hud_is_label(flags) ? info->label_dx : 0.0f));
        *y = 2.0f * (*y + info->gauge_dy);
        k = PVR_HUD_FIT_GAUGE;
    } else {
        f32 ax = (flags & PVR_HUD_RIGHT) ? 288.0f : 8.0f;
        f32 ay = (flags & PVR_HUD_LOW) ? 240.0f : 8.0f;
        k = pvr_hud_fit_kind_of(flags);
        if (info && !k) ax -= info->tl_dx, ay -= info->tl_dy;
        *x = 2.0f * (*x - ax);
        *y = 2.0f * (*y - ay);
    }
    if (info && UNLIKELY((info->fit_mask >> k) & 1u)) {
        const PvrHudFit *t = &info->fit[k];
        *x = *x * t->s + t->tx;
        *y = *y * t->s + t->ty;
    }
}

/* ---- HUD sprites drawn from the game's own textures (bottom screen) ---- */

/* One screen-aligned textured rect in bottom-screen pixels (320x240): a
 * renderer draws it as two triangles of PvrVert (x2 for the 640x480 HUD
 * mapping), polygon words isp/tsp/tcw (translucent list, SRC_ALPHA /
 * INV_SRC_ALPHA, point sampling, no fog), colour col (ARGB). */
typedef struct PvrHudQuad {
    f32 x0, y0, x1, y1;
    f32 u0, v0, u1, v1;
    u32 col, isp, tsp, tcw;
} PvrHudQuad;
#define PVR_HUD_SPRITE_ISP 0xE6000000u /* depth always, no z write, textured */

/* Texture id `texid` of SA's HUD sprite list (texlist 0x8C1BF0E4 =
 * CON_REGULAR.PVM: 0-9 digits, 11 ring icon, 12-19 life icons) as a quad at
 * bottom-screen (x, y) of size w x h showing the whole texture. 0 if the
 * list or the texture's words are not as expected (then nothing is drawn). */
int pvr_hud_sprite(u32 texid, f32 x, f32 y, f32 w, f32 h, PvrHudQuad *q);

/* The ring counter in adventure fields (levels 26-34), which the game itself
 * does not show there: the ring icon and three digits as its HUD routine's
 * field branch (0x8C08A202) would draw them, placed like pvr_hud_place's
 * top-left element. Only while the field runs (game mode 5, level state 0xF,
 * no event) with the HUD on (s8 0x8C752B1D >= 0) and the game not drawing
 * its own counter (s8 0x8C752B1F < 0; else that one reaches the bottom
 * screen as HUD). At 0 rings the digits pulse red as in a stage (one pulse
 * per 32 frames of `frame`). Returns the number of quads (0 or 4). */
u32 pvr_hud_field_rings(u32 frame, PvrHudQuad *q);
extern int g_pvr_hud_field_rings; /* 1 (default): on (config bottom_rings, host SA_BOTTOM_RINGS) */

/* 1: the boss name replaces the game's "Target:" label (config hud_name=1,
 * host SA_HUD_NAME=1). Off by default: the game's own label
 * sprite is kept, which then stays at the top left of the centred gauge. */
extern int g_pvr_hud_boss_name;

/* 1: the boss gauge centred below the TIME/rings block (config hud_gauge=center,
 * host SA_HUD_GAUGE=center). Default 0: the top-right corner, where the game
 * draws it. */
extern int g_pvr_hud_gauge_center;

/* ---- the render job's share (docs/design/fast-apps.md "Render job") ----------------------------------------------
 *
 * pvr_hud_classify (and the renderer's collect of the HUD polygons) may run on the render job's thread, later than
 * the STARTRENDER, while the game runs on. What they need from the game and from the emulation thread's own state
 * is therefore taken at STARTRENDER, on the emulation thread, into a PvrHudSnap: the boss gauge's level and name,
 * and the extra sprites the game does not draw there (the field ring counter, the race bar's life icon). The
 * renderer then fills extra_tex (the texture of each extra: its own cache, the emulation thread's) and hands the
 * snapshot to the job. */
#define PVR_HUD_EXTRA_MAX 5
typedef struct PvrHudSnap {
    s32 level;                          /* SA's current level (pvr_hud_boss_name) */
    const char *boss;                   /* the boss's name, NULL = not a boss level */
    u32 nextra;                         /* the extra sprites: field rings (4 quads), life icon (1) */
    PvrHudQuad extra[PVR_HUD_EXTRA_MAX];
    void *extra_tex[PVR_HUD_EXTRA_MAX]; /* the renderer's texture of extra[i]; the renderer sets them */
    u32 vars[2];                        /* the HUD's shown numbers except the hundredths, for the bottom screen's redraw
                                           rule: [0] lives, minutes, seconds (3 bytes), [1] rings */
    int menus;                          /* pvr_hud_menus() at the snapshot: the classifier looks for the menu picture
                                           (PVR_HUD_UNDER, PVR_HUD_MESH); a renderer that does not want it clears it */
    /* for pvr_hud_dark, in_level also for Sky Chase's HUD: the bottom screen shows a level's or a field's picture
     * (bottom_scene; 0 in the menus and movies), and its level state (SA_V_LSTATE) */
    int in_level;
    u32 lstate;
} PvrHudSnap;
/* Takes the snapshot (emulation thread; reads main RAM and the stage progress). want_rings: the config
 * bottom_rings (the field ring counter), want_marker: the race bar's life icon. frame_id as pvr_hud_field_rings. */
void pvr_hud_snapshot(PvrHudSnap *s, u32 frame_id, int want_rings, int want_marker);
/* 1 in the game's menus (game mode 0xA or 0xB: the title, the main menu, the character select, ...), the only place
 * the menu picture is looked for, so levels and fields get no PVR_HUD_UNDER or PVR_HUD_MESH tag. Reads main RAM. */
int pvr_hud_menus(void);
/* pvr_hud_classify with the game's variables from snap instead of main RAM: the form a job runs. pvr_hud_classify
 * takes the snapshot itself at the call. */
u32 pvr_hud_classify_snap(const PvrFrame *f, u8 *flags, u32 cap, PvrHudInfo *info, const PvrHudSnap *snap);

#define PVR_HUD_EMPTY 256u /* PvrHudInfo.black of an empty picture: the top screen shows the game's background colour alone */

/* ---- the bottom screen goes dark with the top screen --------------------------------------------------------------
 *
 * The game leaves a place by fading its whole picture to black, loads, shows the stage's card, and fades in. All that
 * is on the bottom screen goes dark with it, the place's name and the fps too, and the new place's name and picture come
 * together when the top screen fades in. How dark the bottom screen is to be, 0 (not at all) to 255 (black):
 *
 * - In a level or a field as dark as the game makes its whole picture (PvrHudInfo.black): at every change of place, from
 *   one area of a field to the next too, at a death, in a scene's own fades, at GAME OVER.
 * - Black from the first black picture on, and while the game loads, begins a place or a new try, or shows the card
 *   (level states 0 to 3, 0x11, 0x15, 0x16), whatever is in its pictures, until the fade-in begins. Level state 4 may show
 *   a picture before that (the story's first scene does): still black. An empty picture is no fade-in either (a scene that
 *   begins in a field has one between the two fades): still black after a black one; else as bright as without it.
 * - 0 in the menus and movies, which have no place.
 *
 * With the HUD on the bottom screen the game's own fades are copied over its HUD polygons there (PVR_HUD_MIRROR); the
 * renderer lays this black itself over every other picture, wherever the HUD is.
 *
 * hud: the render has PVR_HUD polygons; black: PvrHudInfo.black. *st is the rule's memory from render to render (1: black,
 * the fade-in has not begun), 0 at the start; the caller keeps it (a render job gets it and gives it back). */
u32 pvr_hud_dark(u32 *st, int hud, u32 black, const PvrHudSnap *snap);

/* The boss name replaces the label: enabled and a known boss. */
static inline int pvr_hud_name_shown(const PvrHudInfo *info) {
    return g_pvr_hud_boss_name && info && info->gauge && info->name;
}

/* Where a renderer with libctru's 8x8 console font (both renderers use it)
 * draws the name: glyph scale 2 (16-px cells, as the fps
 * text) if the line fits in the screen width minus 4-px margins, else 1;
 * centred on name_cx (one glyph pixel to the left: the font draws in
 * columns 2-7 of its cells), kept on screen. Returns the number of
 * characters (0 = nothing to draw). */
static inline u32 pvr_hud_name_place(const PvrHudInfo *info, f32 *x, f32 *y, f32 *scale) {
    u32 n = 0;
    while (info->name[n]) n++;
    f32 s = (f32)n * 16.0f <= 312.0f ? 2.0f : 1.0f, w = (f32)n * 8.0f * s;
    f32 x0 = (f32)(s32)(info->name_cx - 0.5f * w) - s;
    if (x0 > 316.0f - w) x0 = 316.0f - w;
    if (x0 < 4.0f) x0 = 4.0f;
    *x = x0;
    *y = info->name_y + (s < 2.0f ? 4.0f : 0.0f);
    *scale = s;
    return n;
}

/* HUD polygon classifier, see pvr_hud.h.
 *
 * How SA (PAL v1.003) draws its HUD, measured with a call-stack-instrumented
 * host runner on the run40 replay:
 *  - The per-frame display routine ends with two calls: 0x8C08A3FA (TIME label,
 *    ring counter, lives icon and count) and 0x8C08A664 (timer digits); a
 *    level-transition display routine calls 0x8C08A3FA too. Bosses draw their
 *    "Target" gauge from their own display code (0x8C0F2040-0x8C0F2160).
 *  - All of it goes through Ninja's 2D sprite routine (the TA global parameter
 *    is written at 0x8C606540; the list is DMA'd to the TA at the end of the
 *    frame). Each element is one polygon: a 4-vertex strip forming a
 *    screen-aligned rectangle, PCW 0x828C0028 (translucent, textured, intensity
 *    colour, flat shaded), every vertex at 1/w = -1/pri. The HUD code passes
 *    pri -1.5 .. -1.504 (digits), -2 / -2.001 (icons, timer) and the gauge
 *    -3 / -2, so the HUD's 1/w is in [1/3, 2/3], and it is laid out on whole
 *    pixels of the 640x480 frame.
 *  - Other users of the same sprite routine sit outside that band: boss name
 *    and other titles pri -1 (1/w 1.0), demo "Press Start" -1.1 (0.909),
 *    perspective particles and billboards 1/w < 0.27 with fractional
 *    coordinates. Subtitles, menus, the title screen and the game-over screen
 *    use other primitives (PCW 0x828C000A / 0x828C0002). The exception is the
 *    lens flare (pri -1.0 .. -1.9, partly inside the band), which is additive
 *    (SRC_ALPHA, ONE) and has fractional coordinates.
 *  - Exception found in review: the level results screen ("Time / Rings /
 *    Enemy score ... Total score", "LEVEL C Completed") draws its blue panels
 *    with the same sprite PCW at pri -1.5 (1/w 0.6667) on whole pixels, from
 *    the level-transition routine that also calls the HUD code, so the
 *    call-stack ground truth counted them as HUD. The per-rect test alone
 *    tags them; the corner-zone grouping below leaves them on top.
 * On a recorded replay (9/9 hash
 * checks match) the per-rect test tags exactly the call-stack HUD
 * set; with the grouping, every tagged rect lies in SA's three HUD areas.
 *
 * The boss gauge (display routine 0x8C0F1FE0, one shared task that the
 * bosses create through 0x8C0F228E / 0x8C0F2340; Chaos 0 creates it twice, so
 * the game draws two identical copies per frame). Sprite 0x8C5901D8 with the
 * six texanims at 0x8C590160 and texture list 0x8C590158 = CHAOS_LIFEGAUGE.PVM:
 * texture 0 "target_hpbar" (64x64 ARGB4444: label in the top half, frame
 * pieces in the bottom half), texture 1 "target_hp" (the fill). All on whole
 * pixels, PCW 0x828C0028, white:
 *   label  texanim 5, 64x32 at (576 - 32 n, 16), uv (0,0)-(255,127)/256,
 *          pri -3 (1/w 1/3); n = the gauge's maximum (byte at 0x8C7A5034).
 *          Its left edge is the full gauge's left edge, its bottom edge the
 *          frame's top edge.
 *   frame  right cap 12x32 at (588, 48), pri -2; 16x32 segments leftwards
 *          (32 px per unit of the float at 0x8C7A5030, which grows when the
 *          gauge appears) and a 12x32 left cap, pri -3; v from 128/256 on.
 *   fill   16x18 pieces of "target_hp" at y 55, leftwards from 588 (32 px
 *          per unit of the float at 0x8C7A502C), pri -2, blend ONE, ONE.
 * Chaos 0 (n = 3): label (480,16)-(544,48), frame (480,48)-(600,80), TCW
 * 0x10059748 / fill 0x08059B48 in the play3 replay. The label is the same
 * sprite for every boss and every language of the PAL disc: the texanims are
 * static data that no code writes, the routine is the only user of the
 * sprite, and the disc has a single CHAOS_LIFEGAUGE.PRS (no per-language
 * copies, unlike e.g. CHAO_HYOUJI_E/F/G/S). The same gauge also appears
 * outside boss levels (the texture list is in the Sky Chase act 2 and Red
 * Mountain texture lists, e.g. Gamma's E-104 fight), where no name is known.
 * Sizes: the disc's boss screenshots (SSHOT_BOSS_*.GIF, DreamPassport pages)
 * show n = 3 (Chaos 0, Egg Hornet, ZERO, E-101 Beta), 4 (Chaos 2, Chaos 6,
 * E-101 mkII, E-105), 5 (Chaos 4, Egg Walker, E-103, E-104) and 6 (Perfect
 * Chaos: label x 384, the corner zone's edge). Egg Viper's has n = 7 (label
 * x 352): it reaches into the central cross and stays on the top screen,
 * whole (the elements' rules in pvr_hud_classify_snap). */
#include "core/game/pvr_hud.h"
#include "core/game/bottom_info.h"
#include "core/hw/mem.h"
#include "core/game/sa_vars.h"
#include "core/game/scene.h"

#include <math.h>
#include <string.h>

/* The classifier is a job part (job_part.h; docs/design/fast-apps.md "Render job"): it may run on the render job's
 * thread. It reads the frame and the PvrHudSnap it is given, config flags that do not change while a frame is
 * in flight (g_pvr_hud_gauge_center), and its own static scratch (one caller at a time); the game's variables
 * come from the snapshot, taken by pvr_hud_snapshot on the emulation thread. The compiler refuses the
 * accessors of the game's memory in these parts. */
#include "core/video/job_part.h"
#define HUD_INVW_MIN 0.32f  /* pri -3.125 */
#define HUD_INVW_MAX 0.67f  /* pri -1.4925 */

static int hud_header(const PvrPoly *p) {
    if (p->list != PVR_LIST_TRANS) return 0;
    if ((p->pcw >> 29) != 4) return 0;                 /* polygon (not sprite / modifier volume) */
    if ((p->pcw & 0x7Fu) != 0x28u) return 0;          /* textured, intensity colour, flat, no offset, 32-bit UV */
    u32 src = p->tsp >> 29, dst = (p->tsp >> 26) & 7;
    if (src == 4 && dst == 1) return 0;               /* SRC_ALPHA, ONE: lens flare / glows */
    return 1;
}

static int is_int(f32 v) { return v == (f32)(s32)v; }

/* Bounding box of a two-triangle polygon if it is a screen-aligned rectangle
 * at a single 1/w, else 0. */
static int flat_rect(const PvrVert *v, f32 *x0o, f32 *y0o, f32 *x1o, f32 *y1o) {
    f32 z = v[0].z, x0 = v[0].x, x1 = v[0].x, y0 = v[0].y, y1 = v[0].y;
    for (int k = 1; k < 6; k++) {
        if (v[k].z != z) return 0;
        if (v[k].x < x0) x0 = v[k].x;
        if (v[k].x > x1) x1 = v[k].x;
        if (v[k].y < y0) y0 = v[k].y;
        if (v[k].y > y1) y1 = v[k].y;
    }
    if (!(x1 > x0 && y1 > y0)) return 0;
    for (int k = 0; k < 6; k++) {                     /* every corner on the box: not rotated */
        if (v[k].x != x0 && v[k].x != x1) return 0;
        if (v[k].y != y0 && v[k].y != y1) return 0;
    }
    *x0o = x0; *y0o = y0; *x1o = x1; *y1o = y1;
    return 1;
}

int pvr_hud_rect_info(const PvrFrame *f, u32 t, f32 box[4], f32 *z, int *cand) {
    *cand = 0;
    if (t + 1 >= f->ntris) return 0;
    const PvrPoly *pp = &f->polys[f->tri_poly[t]];
    const PvrVert *v = &f->verts[t * 3];
    if (!flat_rect(v, &box[0], &box[1], &box[2], &box[3])) return 0;
    *z = v[0].z;
    *cand = hud_header(pp) && *z >= HUD_INVW_MIN && *z <= HUD_INVW_MAX && box[0] >= 0.0f && box[1] >= 0.0f &&
            box[2] <= 640.0f && box[3] <= 480.0f && is_int(box[0]) && is_int(box[1]) && is_int(box[2]) && is_int(box[3]);
    return 1;
}

/* Corner zones: a HUD element (a group of touching or nearly touching
 * candidate rects at one 1/w; a boss gauge) must lie entirely in one corner, outside the central cross
 * |x - W/2| < HUD_MID_X or |y - H/2| < HUD_MID_Y. SA's HUD keeps >= 64 px
 * (TIME/rings, right edge 192), >= 96 px (boss gauge, left edge 480) and
 * >= 112 px (lives, top edge 400) away from it. The results screen builds
 * its panels from the same sprite type and 1/w (pri -1.5) as the digits,
 * as 9-slice pieces whose corner pieces lie in the corner zones; grouping
 * the touching pieces makes the whole panel cross the middle, so it stays on
 * the top screen. */
#define HUD_MID_X 64.0f
#define HUD_MID_Y 48.0f
#define HUD_MAX_CAND 128   /* SA's HUD: <= 45 per frame; results screen adds 24 */
#define HUD_GROUP_GAP 2.0f /* rects this close (px) belong to one element */
#define SKY_GAUGE_MID_X 32.0f /* Sky Chase, bottom left: the corner zone reaches as far as the Tornado's gauge */

typedef struct { u32 poly, t; f32 x0, y0, x1, y1, z; u32 root; } HudCand;
static HudCand g_cand[HUD_MAX_CAND];  /* one caller at a time (the render thread) */

static u32 cand_root(u32 i) {
    while (g_cand[i].root != i) i = g_cand[i].root = g_cand[g_cand[i].root].root;
    return i;
}

static void cand_join(u32 i, u32 j) {
    u32 ra = cand_root(i), rb = cand_root(j);
    if (ra != rb) g_cand[rb].root = ra;
}

static int cand_touch(const HudCand *a, const HudCand *b) {
    return a->x0 <= b->x1 + HUD_GROUP_GAP && b->x0 <= a->x1 + HUD_GROUP_GAP &&
           a->y0 <= b->y1 + HUD_GROUP_GAP && b->y0 <= a->y1 + HUD_GROUP_GAP;
}

/* ---- Sky Chase's score ----
 * Its label (64x32 at 24,36) at 1/w 0.01, its five digits (16x16 from 104,48 on) at 1/1.1: outside the band above,
 * which keeps titles, the lens flare's rings and the split times out, so it is known by its place. The game draws the
 * label twice. Noted during the walk, tagged after it: a display of its own, which no other element takes along. */
#define SCORE_MAX 16
static u32 g_score[SCORE_MAX], g_nscore; /* one caller at a time, as g_cand */

static void score_poly(const PvrVert *v, u32 p) {
    const f32 z = v[0].z;
    const int label = z > 0.0099f && z < 0.0101f;
    f32 x0, y0, x1, y1;
    if (!label && !(z > 0.90f && z < 0.92f)) return;
    if (g_nscore == SCORE_MAX || !flat_rect(v, &x0, &y0, &x1, &y1)) return;
    if (label ? !(x0 == 24.0f && y0 == 36.0f && x1 == 88.0f && y1 == 68.0f)
              : !(x0 >= 104.0f && x1 <= 184.0f && is_int(x0) && x1 - x0 == 16.0f && y0 == 48.0f && y1 == 64.0f))
        return;
    g_score[g_nscore++] = p;
}

/* ---- boss gauge (see the top comment) ---- */

/* The gauge's place on the bottom screen, in bottom-screen pixels (320x240): centred
 * horizontally, the frame's top edge at y 120, so the label row above it
 * (88-120) starts where the TIME/rings element's box ends (y 96 - 8 = 88)
 * and the frame (120-152) ends 8 px above the lives element (160). The name
 * line (16 px) sits where the label's text is: 102-118. */
#define GAUGE_TOP 120.0f
#define GAUGE_NAME_GAP 18.0f
#define BOTTOM_W 320.0f
/* In the top-right corner (the default) the gauge hangs GAUGE_DROP lower than the corner's rule puts it: the game's own
 * height on its picture. By the rule alone the frame (then y 40-72) began on the row where the time's digits end (y
 * 25-41), and with n = 4, 5 and 6 (the fights are listed above) it lies under them: its corner touched the last digits.
 * Now it is y 48-80, with 7 px or more between its line and the digits' ink; the same drop for every gauge, so it is
 * at one place in every fight. It stays above the bottom screen's own bar (y 88 on).
 * The label's row (y 16-48) is still the time's too. The game draws the label at the gauge's left end, x = 288 - 32 n
 * here: with n = 3 it begins 8 px behind the time (eight digits of 16 px, x 56-184), with a longer gauge it lay on
 * the time. The game's own picture is twice as wide and keeps them apart. */
#define GAUGE_DROP 8.0f
#define TIME_X1 184.0f
#define GAUGE_LABEL_GAP 8.0f
#define GAUGE_LABEL_W 64.0f

static void uv_box(const PvrVert *v, f32 b[4]) {
    b[0] = b[2] = v[0].u;
    b[1] = b[3] = v[0].v;
    for (int k = 1; k < 6; k++) {
        if (v[k].u < b[0]) b[0] = v[k].u;
        if (v[k].u > b[2]) b[2] = v[k].u;
        if (v[k].v < b[1]) b[1] = v[k].v;
        if (v[k].v > b[3]) b[3] = v[k].v;
    }
}

/* Tagged, in the top-right corner zone (where SA draws its gauge). */
static int top_right(const u8 *flags, const HudCand *c) {
    return (flags[c->poly] & (PVR_HUD | PVR_HUD_RIGHT | PVR_HUD_LOW)) == (PVR_HUD | PVR_HUD_RIGHT);
}

/* The label: 64x32 showing the top half of its texture (texanim 5). */
static int gauge_label(const PvrFrame *f, const HudCand *c) {
    if (c->x1 - c->x0 != 64.0f || c->y1 - c->y0 != 32.0f) return 0;
    f32 uv[4];
    uv_box(&f->verts[c->t * 3], uv);
    return uv[0] == 0.0f && uv[1] == 0.0f && uv[2] == 255.0f / 256.0f && uv[3] == 127.0f / 256.0f;
}

/* A frame piece of the gauge with label l: same texture, its bottom half, 32 px tall, in the row right below the
 * label, not left of it. */
static int gauge_frame(const PvrFrame *f, const HudCand *l, const HudCand *c) {
    if (f->polys[c->poly].tcw != f->polys[l->poly].tcw || c->y0 != l->y1 || c->y1 - c->y0 != 32.0f || c->x0 < l->x0)
        return 0;
    f32 uv[4];
    uv_box(&f->verts[c->t * 3], uv);
    return uv[1] >= 0.5f;
}

/* A gauge = a label with at least one frame piece. The
 * gauge's box spans from the label's left edge (the full gauge's left end,
 * also while the frame grows in) to the right cap; the fill lies inside it.
 * Only tagged top-right rects are looked at, so a gauge the corner zones
 * left on top stays there whole. */
static void find_gauge(const PvrFrame *f, u8 *flags, u32 nc, PvrHudInfo *hi, const PvrHudSnap *snap) {
    f32 gx0 = 0.0f, gy0 = 0.0f, gx1 = 0.0f, gy1 = 0.0f;
    int found = 0;
    for (u32 i = 0; i < nc; i++) {
        const HudCand *l = &g_cand[i];
        if (!top_right(flags, l) || !gauge_label(f, l)) continue;
        f32 px1 = l->x1, py1 = 0.0f;
        for (u32 j = 0; j < nc; j++) {
            const HudCand *c = &g_cand[j];
            if (!top_right(flags, c) || !gauge_frame(f, l, c)) continue;
            flags[c->poly] |= PVR_HUD_GAUGE;
            if (c->x1 > px1) px1 = c->x1;
            if (c->y1 > py1) py1 = c->y1;
        }
        if (py1 == 0.0f) continue;                    /* no frame piece: not the gauge */
        flags[l->poly] |= PVR_HUD_GAUGE | PVR_HUD_LABEL;
        if (!found || l->x0 < gx0) gx0 = l->x0;
        if (!found || l->y1 < gy0) gy0 = l->y1;
        if (!found || px1 > gx1) gx1 = px1;
        if (!found || py1 > gy1) gy1 = py1;
        found = 1;
    }
    if (!found) return;
    for (u32 j = 0; j < nc; j++) {                    /* the fill (and the frame pieces again) */
        const HudCand *c = &g_cand[j];
        if (top_right(flags, c) && c->x0 >= gx0 && c->x1 <= gx1 && c->y0 >= gy0 && c->y1 <= gy1)
            flags[c->poly] |= PVR_HUD_GAUGE;
    }
    hi->gauge = 1;
    hi->box[0] = gx0; hi->box[1] = gy0; hi->box[2] = gx1; hi->box[3] = gy1;
    f32 w = gx1 - gx0;
    if (g_pvr_hud_gauge_center) {
        hi->gauge_dx = (f32)(s32)((BOTTOM_W - w) * 0.5f) - gx0;
        hi->gauge_dy = GAUGE_TOP - gy0;
    } else { /* default: where the game draws it, moved into the top-right corner like any top-right element */
        hi->gauge_dx = -288.0f;
        hi->gauge_dy = -8.0f + GAUGE_DROP;
        /* The label moves to the gauge's right end when it would touch the time. By the time's place, not by whether
         * the time is drawn just now, and by the full gauge's ends: in one fight it never changes sides. */
        if (gx0 + hi->gauge_dx < TIME_X1 + GAUGE_LABEL_GAP) hi->label_dx = gx1 - GAUGE_LABEL_W - gx0;
    }
    hi->name_cx = gx0 + hi->gauge_dx + 0.5f * w;
    hi->name_y = gy0 + hi->gauge_dy - GAUGE_NAME_GAP;
    hi->level = snap->level;
    hi->name = snap->boss;
}

/* ---- the game's menu picture (PVR_HUD_UNDER) ----
 * Measured with the PC runner: the main menu, the character select and Options draw one 640x512 picture (the frame
 * shows its top 480 lines) as eight flat textured tiles, two triangles each, at a far 1/w (about 2e-5), UV 0..1,
 * in the opaque list (the translucent one while they fade; a cross-fade draws two pictures there at once). The PVR
 * background plane is black in those frames. Other 2D sprites sit at the same 1/w, so a tile is recognised by its
 * place and size: exactly one of the eight rectangles, its texture that size, showing all of it. Only a complete
 * picture (all eight at one list and 1/w) is tagged. */
#define UNDER_INVW_MAX 1e-3f
#define UNDER_UV_EPS (1.0f / 128.0f)
#define UNDER_SETS 4                 /* pictures in one frame: a cross-fade has two */

/* Tile k's rectangle: 0-3 the 256x256 ones (x 0 / 256, y 0 / 256), 4-7 the 128x128 column at x 512. */
static void tile_rect(u32 k, f32 r[4]) {
    f32 s = k < 4 ? 256.0f : 128.0f;
    r[0] = k < 4 ? 256.0f * (f32)(k >> 1) : 512.0f;
    r[1] = k < 4 ? 256.0f * (f32)(k & 1) : 128.0f * (f32)(k - 4);
    r[2] = r[0] + s;
    r[3] = r[1] + s;
}

/* The tile a rectangle is exactly, -1 if none. */
static int tile_of(f32 x0, f32 y0, f32 x1, f32 y1) {
    for (u32 k = 0; k < PVR_HUD_TILES; k++) {
        f32 r[4];
        tile_rect(k, r);
        if (x0 == r[0] && y0 == r[1] && x1 == r[2] && y1 == r[3]) return (int)k;
    }
    return -1;
}

static int uv_whole(const f32 uv[4], f32 eps) {
    return fabsf(uv[0]) <= eps && fabsf(uv[1]) <= eps && fabsf(uv[2] - 1.0f) <= eps && fabsf(uv[3] - 1.0f) <= eps;
}

typedef struct { u8 list; f32 z; u32 mask; u32 poly[PVR_HUD_TILES]; } UnderSet;
static UnderSet g_uset[UNDER_SETS];  /* one caller at a time, as g_cand */
static u32 g_nuset;

/* A two-triangle polygon p (vertices v) that may be a tile: noted in its picture's set. */
static void under_tile(const PvrPoly *pp, const PvrVert *v, u32 p) {
    if (!((pp->isp >> 25) & 1) || (pp->list != PVR_LIST_OPAQUE && pp->list != PVR_LIST_TRANS)) return;
    f32 z = v[0].z, x0, y0, x1, y1, uv[4];
    if (!(z > 0.0f && z < UNDER_INVW_MAX) || !flat_rect(v, &x0, &y0, &x1, &y1)) return;
    int k = tile_of(x0, y0, x1, y1);
    if (k < 0 || (f32)pvr_tex_w(pp->tsp) != x1 - x0 || (f32)pvr_tex_h(pp->tsp) != y1 - y0) return;
    uv_box(v, uv);
    if (!uv_whole(uv, UNDER_UV_EPS)) return;
    u32 bit = 1u << k, s;
    for (s = 0; s < g_nuset; s++)
        if (g_uset[s].list == pp->list && g_uset[s].z == z && !(g_uset[s].mask & bit)) break;
    if (s == g_nuset) {
        if (g_nuset == UNDER_SETS) return;
        g_uset[s].list = pp->list;
        g_uset[s].z = z;
        g_uset[s].mask = 0;
        g_nuset++;
    }
    g_uset[s].mask |= bit;
    g_uset[s].poly[k] = p;
}

/* ---- the title: its picture is a rippling mesh (PVR_HUD_MESH) ----
 * About 4,000 translucent triangles at 1/w 0.024-0.027, 800 for each 256x256 texture and 200 for each 128x128, each
 * texture's triangles covering its tile of the same layout to within a few pixels, UV 0..1. Per texture the
 * triangles' box is gathered; when each of the eight tiles has exactly one texture that covers it, the mesh is
 * tagged and the bottom screen gets eight flat quads of those textures (a still picture: no ripple). Their colour
 * is the mesh's mean vertex colour (R, G, B; the ripple's shading moves its brightest vertex from frame to frame,
 * the mean stays put: 210.85-210.90 grey on every title picture measured), its alpha the highest vertex alpha (the
 * game fades the title through the alpha, the same on every vertex). */
#define MESH_TEX_MAX 32     /* textures of a size the tiles have, in the translucent list; more: not the title */
#define MESH_MIN_TRIS 8
#define MESH_TOL 24.0f      /* pixels between a texture's box and its tile */
#define MESH_UV_EPS 0.02f
typedef struct { u32 tcw, sz, tris, poly, last; f32 box[4], uv[4]; u32 cmax, csum[3], cn; } MeshTex;
static MeshTex g_mesh[MESH_TEX_MAX];
static u32 g_nmesh;
static int g_mesh_over;

static u32 col_max(u32 a, u32 b) {
    u32 o = 0;
    for (int s = 0; s < 32; s += 8) {
        u32 x = (a >> s) & 255, y = (b >> s) & 255;
        o |= (x > y ? x : y) << s;
    }
    return o;
}

/* Translucent polygon p (triangles t..t1-1) with a texture of a tile's size: gathered per texture. */
static void mesh_poly(const PvrFrame *f, const PvrPoly *pp, u32 p, u32 t, u32 t1) {
    int w = pvr_tex_w(pp->tsp);
    if (pp->list != PVR_LIST_TRANS || !((pp->isp >> 25) & 1) || w != pvr_tex_h(pp->tsp) || (w != 256 && w != 128))
        return;
    u32 sz = pp->tsp & 0x3F, i;
    for (i = 0; i < g_nmesh; i++)
        if (g_mesh[i].tcw == pp->tcw && g_mesh[i].sz == sz) break;
    if (i == g_nmesh) {
        if (g_nmesh == MESH_TEX_MAX) { g_mesh_over = 1; return; }
        MeshTex *m = &g_mesh[g_nmesh++];
        m->tcw = pp->tcw; m->sz = sz; m->tris = 0; m->poly = p; m->cmax = 0;
        m->csum[0] = m->csum[1] = m->csum[2] = 0; m->cn = 0; /* u32: about 12,000 vertices x 255 at most */
        m->box[0] = m->box[1] = 1e30f; m->box[2] = m->box[3] = -1e30f;
        m->uv[0] = m->uv[1] = 1e30f; m->uv[2] = m->uv[3] = -1e30f;
    }
    MeshTex *m = &g_mesh[i];
    m->tris += t1 - t;
    m->last = p;                                      /* polygons come in index order */
    for (const PvrVert *v = &f->verts[t * 3], *e = &f->verts[t1 * 3]; v < e; v++) {
        if (v->x < m->box[0]) m->box[0] = v->x;
        if (v->y < m->box[1]) m->box[1] = v->y;
        if (v->x > m->box[2]) m->box[2] = v->x;
        if (v->y > m->box[3]) m->box[3] = v->y;
        if (v->u < m->uv[0]) m->uv[0] = v->u;
        if (v->v < m->uv[1]) m->uv[1] = v->v;
        if (v->u > m->uv[2]) m->uv[2] = v->u;
        if (v->v > m->uv[3]) m->uv[3] = v->v;
        m->cmax = col_max(m->cmax, v->col);       /* its alpha byte is used */
        m->csum[0] += v->col & 255;
        m->csum[1] += (v->col >> 8) & 255;
        m->csum[2] += (v->col >> 16) & 255;
        m->cn++;
    }
}

/* The title's logo: the mesh's textures have the logo's shadow baked in, so the still picture alone shows a dark blot
 * where the logo sits; the logo goes to the bottom screen with it (PVR_HUD_UNDER, at its own place). Measured (PC
 * runner, every one of 236 title renders): two square flat sprites of two 256x256 textures side by side (the left
 * one's right edge is the right one's left edge, the same rows) at 1/w 1.667 to 2, after the mesh in polygon order,
 * drawn twice: a still pair (x 64-576, y 110-366) and a fading copy that zooms in at the start and out after START,
 * keeping that shape. The copyright row, the mark above the logo and "Press Start" have other texture sizes; the
 * main menu's tiles that fade in under the mesh after START lie at the picture's far 1/w. */
#define LOGO_MAX 8
#define LOGO_EPS 0.5f
typedef struct { u32 poly, tcw; f32 x0, y0, x1, y1; } LogoCand;
static LogoCand g_logo[LOGO_MAX];
static u32 g_nlogo;
static int g_logo_over;

/* A two-triangle polygon p (vertices v) that may be half of the logo: noted. */
static void logo_poly(const PvrPoly *pp, const PvrVert *v, u32 p) {
    if (pp->list != PVR_LIST_TRANS || !((pp->isp >> 25) & 1) || pvr_tex_w(pp->tsp) != 256 || pvr_tex_h(pp->tsp) != 256)
        return;
    f32 x0, y0, x1, y1, uv[4];
    /* nearer than the menu pictures (after START the main menu's 256x256 tiles fade in under the mesh) */
    if (!(v[0].z > UNDER_INVW_MAX) || !flat_rect(v, &x0, &y0, &x1, &y1) ||
        fabsf((x1 - x0) - (y1 - y0)) > LOGO_EPS + 0.01f * (x1 - x0))
        return;
    uv_box(v, uv);
    if (!uv_whole(uv, UNDER_UV_EPS)) return;
    if (g_nlogo == LOGO_MAX) { g_logo_over = 1; return; }
    LogoCand *c = &g_logo[g_nlogo++];
    c->poly = p; c->tcw = pp->tcw; c->x0 = x0; c->y0 = y0; c->x1 = x1; c->y1 = y1;
}

/* The logo's polygons after polygon `after` (the mesh's last), or 0 if they are not exactly the logo's shape: two
 * textures, and every sprite has a sprite of the other texture beside it on the same rows. */
static u32 logo_find(u32 after, u32 *polys) {
    if (g_logo_over) return 0;
    u32 n = 0, tcw[2], ntcw = 0;
    for (u32 i = 0; i < g_nlogo; i++) {
        const LogoCand *c = &g_logo[i];
        if (c->poly <= after) continue;
        u32 k;
        for (k = 0; k < ntcw && tcw[k] != c->tcw; k++) {}
        if (k == ntcw) {
            if (ntcw == 2) return 0;                  /* a third 256x256 texture: not the logo */
            tcw[ntcw++] = c->tcw;
        }
        int pair = 0;
        for (u32 j = 0; j < g_nlogo && !pair; j++) {
            const LogoCand *d = &g_logo[j];
            pair = d->poly > after && d->tcw != c->tcw && fabsf(d->y0 - c->y0) <= LOGO_EPS &&
                   fabsf(d->y1 - c->y1) <= LOGO_EPS &&
                   (fabsf(d->x0 - c->x1) <= LOGO_EPS || fabsf(d->x1 - c->x0) <= LOGO_EPS);
        }
        if (!pair) return 0;
        polys[n++] = c->poly;
    }
    return ntcw == 2 ? n : 0;
}

/* After the pass: the eight textures of the mesh and the logo over it, or nothing; then their polygons are tagged. */
static void mesh_find(const PvrFrame *f, u8 *flags, u32 n, PvrHudInfo *info) {
    if (g_mesh_over || !info) return;
    u32 pick[PVR_HUD_TILES] = {0}, cmax = 0, last = 0, csum[3] = {0, 0, 0}, cn = 0;
    for (u32 k = 0; k < PVR_HUD_TILES; k++) {
        f32 r[4];
        tile_rect(k, r);
        u32 found = 0;
        for (u32 i = 0; i < g_nmesh; i++) {
            const MeshTex *m = &g_mesh[i];
            if (m->tris < MESH_MIN_TRIS || (f32)(8 << ((m->sz >> 3) & 7)) != r[2] - r[0] ||
                !uv_whole(m->uv, MESH_UV_EPS))
                continue;
            if (fabsf(m->box[0] - r[0]) > MESH_TOL || fabsf(m->box[1] - r[1]) > MESH_TOL ||
                fabsf(m->box[2] - r[2]) > MESH_TOL || fabsf(m->box[3] - r[3]) > MESH_TOL)
                continue;
            pick[k] = i;
            found++;
        }
        if (found != 1) return;                       /* none, or not one picture: leave it */
        cmax = col_max(cmax, g_mesh[pick[k]].cmax);
        for (int c = 0; c < 3; c++) csum[c] += g_mesh[pick[k]].csum[c];
        cn += g_mesh[pick[k]].cn;
        if (g_mesh[pick[k]].last > last) last = g_mesh[pick[k]].last;
    }
    /* without its logo the picture shows the logo's shadow as a blot: then the title's bottom screen stays black */
    u32 logo[LOGO_MAX], nlogo = logo_find(last, logo);
    if (!nlogo) return;
    for (u32 i = 0; i < nlogo; i++) flags[logo[i]] |= PVR_HUD_UNDER; /* gathered only below n */
    info->under += nlogo;
    for (u32 t = 0; t < f->ntris;) {                  /* the mesh's polygons */
        u32 p = f->tri_poly[t], t1 = t + 1;
        while (t1 < f->ntris && f->tri_poly[t1] == p) t1++;
        const PvrPoly *pp = &f->polys[p];
        if (p < n && pp->list == PVR_LIST_TRANS && ((pp->isp >> 25) & 1))
            for (u32 k = 0; k < PVR_HUD_TILES; k++)
                if (pp->tcw == g_mesh[pick[k]].tcw && (pp->tsp & 0x3F) == g_mesh[pick[k]].sz) {
                    flags[p] |= PVR_HUD_MESH;
                    break;
                }
        t = t1;
    }
    /* the quads' colour: the mean vertex colour, rounded, with the highest alpha (the mesh's fade) */
    u32 col = cmax & 0xFF000000u;
    for (int c = 0; c < 3; c++) col |= (cn ? (csum[c] + cn / 2) / cn : (cmax >> (8 * c)) & 255) << (8 * c);
    for (u32 k = 0; k < PVR_HUD_TILES; k++) {
        f32 r[4];
        tile_rect(k, r);
        info->synth[k].poly = g_mesh[pick[k]].poly;
        info->synth[k].x0 = r[0]; info->synth[k].y0 = r[1];
        info->synth[k].x1 = r[2]; info->synth[k].y1 = r[3];
        info->synth[k].col = col;
    }
    info->nsynth = PVR_HUD_TILES;
}

/* ---- the game's race display (Tails' races; PVR_HUD_RACE_BITS) ----
 * Measured with the PC runner (Casinopolis act 2 as Tails, SA_HUD_LIST and SA_PVR_PICK): the race display
 * (0x8C081720) draws, in the translucent list with the HUD's sprite words (PCW 0x828C0028), the bar
 * 'tailsplay_bg' (a 16x16 texture stretched to (184,424)-(440,440), whole pixels, 1/w 0.499) and a 64x64 head
 * per racer (y 384-448, x fractional, 1/w 0.4997-0.5: Tails' and the rival's), whole-texture UVs. The bar crosses
 * the central cross and the heads are on fractional pixels, so the corner zones leave them all on the top screen;
 * they are recognised by these exact shapes instead, the heads only beside a bar. */
#define RACE_HEADS_MAX 4
static u32 g_race_bar, g_race_head[RACE_HEADS_MAX], g_nrace_head;
static int g_race_found;
static f32 g_race_hx[RACE_HEADS_MAX]; /* each head's left edge in the frame (the guard) */

/* A two-triangle polygon p (vertices v) with the HUD's words at the HUD's 1/w: the bar or a head, noted. */
static void race_poly(const PvrPoly *pp, const PvrVert *v, u32 p) {
    f32 x0, y0, x1, y1, uv[4];
    if (!flat_rect(v, &x0, &y0, &x1, &y1)) return;
    const int tw = pvr_tex_w(pp->tsp), th = pvr_tex_h(pp->tsp);
    uv_box(v, uv);
    if (!uv_whole(uv, UNDER_UV_EPS)) return;
    if (tw == 16 && th == 16 && x0 == 184.0f && y0 == 424.0f && x1 == 440.0f && y1 == 440.0f) {
        if (!g_race_found) g_race_bar = p;            /* one bar: the first */
        g_race_found = 1;
    } else if (tw == 64 && th == 64 && y0 == 384.0f && y1 == 448.0f && fabsf(x1 - x0 - 64.0f) < 0.01f &&
               x0 >= 120.0f && x0 <= 440.0f && g_nrace_head < RACE_HEADS_MAX) {
        g_race_hx[g_nrace_head] = x0;
        g_race_head[g_nrace_head++] = p;
    }
}

#include "core/video/job_part.h" /* the job part ends */

/* SA's level numbers (the order of SADX's LevelIDs, which kept the
 * Dreamcast numbering). The current level is the s16 at 0x8C7492FA, the act
 * the s16 after it (0x8C7492F6/F8 hold the previous level and act). Found by
 * comparing RAM over the play3 replay: 26 in Station Square (frames 2,700,
 * 5,000, 14,500, 16,000, 28,000, 31,000), 15 from the Chaos 0 cut-scene
 * through the fight (8,000-12,000), 1 in Emerald Coast (18,000-26,000, act 0
 * then 1). The level code (0x8C04C6F4-0x8C04FDC8, the only literal-pool
 * users) compares it with 19 (Perfect Chaos), 33/34/35 (Mystic Ruins, The
 * Past, Twinkle Circuit), 42 (Chao Race), 43 (none) and treats 15-25
 * (> 14, <= 25) as one range: the 11 boss levels. The disc's object layouts
 * SET1500S-SET1900S (Chaos 0-Perfect Chaos) fit; 20-25 have none, as in
 * SADX. Only Chaos 0 is seen in play3. (SA_V_LEVEL, sa_vars.h.) */
int g_pvr_hud_boss_name = 0;
int g_pvr_hud_gauge_center = 0;
const char *pvr_hud_boss_name(s32 *level) {
    const s16 lv = (s16)sa_rd16(SA_V_LEVEL);
    if (level) *level = lv;
    if (lv < 15 || lv > 25) return NULL;
    return scene_level_name((u32)lv); /* scene.c's table ("E-101 mkII") */
}

/* ---- HUD sprites from the game's own textures ----
 * The HUD's texture list 0x8C1BF0E4 {NJS_TEXNAME *textures; u32 count = 24}: entry i (12 bytes) +8
 * points to its NJS_TEXMEMLIST, whose +8 holds the TSP size bits and +12 the TCW the sprite routine
 * puts in its polygons (both checked against the play3 replay's HUD polygons). Texanims (20 bytes:
 * s16 sx, sy, cx, cy, u1, v1, u2, v2, texid, attr) at 0x8C1BF1C8; the field branch's ring icon is
 * sprite 0x8C1BF4F4 {f32 x, y, ...} with texanim 0x8C1BF4E0 (64x47, v 68..255 of texture 11). */
#define HUD_TEXLIST 0x8C1BF0E4u
#define HUD_TEXANIMS 0x8C1BF1C8u
#define FIELD_SPRITE 0x8C1BF4F4u
#define FIELD_TEXANIM 0x8C1BF4E0u
#define SA_V_HUD_ON 0x8C752B1Du    /* s8: -1 = no HUD (events) */
#define SA_V_HUD_RINGS 0x8C752B1Fu /* s8: >= 0 = the game draws its ring counter (stages) */
/* TSP: SRC_ALPHA / INV_SRC_ALPHA, no fog, use alpha, clamp u and v, point sampling, D adjust 4,
 * modulate alpha; the size bits come from the texture */
#define HUD_TSP 0x949184C0u

int g_pvr_hud_field_rings = 1;

static int ram_ok(u32 a, u32 n) {
    return ((a & 0x1FFFFFFFu) >> 24) == 0x0Cu && n <= RAM_SIZE - (a & (RAM_SIZE - 1));
}

int pvr_hud_sprite(u32 texid, f32 x, f32 y, f32 w, f32 h, PvrHudQuad *q) {
    u32 tl = sa_rd32(HUD_TEXLIST), cnt = sa_rd32(HUD_TEXLIST + 4);
    if (cnt != 24 || texid >= cnt || !ram_ok(tl, cnt * 12)) return 0;
    u32 ml = sa_rd32(tl + texid * 12 + 8);
    if (!ram_ok(ml, 16)) return 0;
    u32 sz = sa_rd32(ml + 8), tcw = sa_rd32(ml + 12);
    /* expected: 16x16 ARGB4444 digits, the 64x64 ARGB4444 ring icon, 32x32 RGB565 life icons; twiddled,
     * no mipmaps, no VQ, no stride, inside the 8 MB of VRAM */
    u32 want_sz = texid <= 10 ? 0x09u : texid == 11 ? 0x1Bu : texid <= 19 ? 0x12u : 0u;
    u32 want_fmt = texid <= 11 ? 2u : 1u, side = 8u << (sz & 7);
    if (!want_sz || sz != want_sz || (tcw & 0xC6000000u) || ((tcw >> 27) & 7) != want_fmt ||
        ((tcw & 0x1FFFFFu) << 3) + side * side * 2 > 8u * 1024 * 1024)
        return 0;
    q->x0 = x; q->y0 = y; q->x1 = x + w; q->y1 = y + h;
    q->u0 = 0.0f; q->v0 = 0.0f; q->u1 = 1.0f; q->v1 = 1.0f;
    q->col = 0xFFFFFFFFu;
    q->isp = PVR_HUD_SPRITE_ISP;
    q->tsp = HUD_TSP | sz;
    q->tcw = tcw;
    return 1;
}

static s32 texanim_s16(u32 a, u32 k) { return (s16)sa_rd16(a + 2 * k); }

u32 pvr_hud_field_rings(u32 frame, PvrHudQuad *q) {
    if (!g_pvr_hud_field_rings) return 0;
    s32 lv = (s16)sa_rd16(SA_V_LEVEL);
    if (lv < 26 || lv > 34 || sa_rd32(SA_V_GAMEMODE) != 5 || sa_rd16(SA_V_LSTATE) != 0xF || (s32)sa_rd32(SA_V_EVENT) != -1)
        return 0;
    if ((s8)sa_rd8(SA_V_HUD_ON) < 0 || (s8)sa_rd8(SA_V_HUD_RINGS) >= 0) return 0;
    /* the field branch's sprite and texanim as the HUD routine passes them */
    f32 sx, sy;
    u32 a = sa_rd32(FIELD_SPRITE), b = sa_rd32(FIELD_SPRITE + 4);
    memcpy(&sx, &a, 4);
    memcpy(&sy, &b, 4);
    if (sx != 16.0f || sy != 49.0f || sa_rd32(FIELD_SPRITE + 0x1C) != FIELD_TEXANIM) return 0;
    s32 tw = texanim_s16(FIELD_TEXANIM, 0), th = texanim_s16(FIELD_TEXANIM, 1), u1 = texanim_s16(FIELD_TEXANIM, 4),
        v1 = texanim_s16(FIELD_TEXANIM, 5), u2 = texanim_s16(FIELD_TEXANIM, 6), v2 = texanim_s16(FIELD_TEXANIM, 7);
    if (tw != 64 || th != 47 || texanim_s16(FIELD_TEXANIM, 8) != 11 || u2 <= u1 || v2 <= v1) return 0;
    for (u32 d = 0; d < 10; d++) /* the digits' texanims: 16x16, texture d */
        if (texanim_s16(HUD_TEXANIMS + 20 * d, 0) != 16 || texanim_s16(HUD_TEXANIMS + 20 * d, 1) != 16 ||
            texanim_s16(HUD_TEXANIMS + 20 * d, 8) != (s32)d)
            return 0;
    /* bottom-screen place: the frame position minus 8, 8 (pvr_hud_place's top-left corner) */
    if (!pvr_hud_sprite(11, sx - 8.0f, sy - 8.0f, (f32)tw, (f32)th, &q[0])) return 0;
    q[0].u0 = (f32)u1 / 256.0f; q[0].v0 = (f32)v1 / 256.0f;
    q[0].u1 = (f32)u2 / 256.0f; q[0].v1 = (f32)v2 / 256.0f;
    s32 rings = (s16)sa_rd16(SA_V_RINGS);
    if (rings < 0) rings = 0;
    if (rings > 999) rings = 999;
    u32 col = 0xFFFFFFFFu;
    if (!rings) { /* the stage HUD's warning: green and blue at 1 - sin^2, angle += 0x400 a frame */
        f32 s = sinf((f32)(frame & 63) * (3.14159265f / 32.0f)), g = 1.0f - s * s;
        u32 c = (u32)(g * 255.0f + 0.5f);
        col = 0xFFFF0000u | (c << 8) | c;
    }
    static const u32 k_pow[3] = {100, 10, 1};
    for (u32 k = 0; k < 3; k++) {
        u32 d = ((u32)rings / k_pow[k]) % 10;
        if (!pvr_hud_sprite(d, 46.0f + 16.0f * (f32)k - 8.0f, 52.0f - 8.0f, 16.0f, 16.0f, &q[1 + k])) return 0;
        q[1 + k].col = col;
    }
    return 4;
}

/* The extra sprites and the game's variables, taken on the emulation thread (pvr_hud.h). */
void pvr_hud_snapshot(PvrHudSnap *s, u32 frame_id, int want_rings, int want_marker) {
    memset(s, 0, sizeof *s);
    s->boss = pvr_hud_boss_name(&s->level);
    s->vars[0] = sa_rd32(SA_V_LIVES) & 0x00FFFFFFu; /* lives, minutes, seconds; not the frames byte (SA_V_TIME_FRAMES) */
    s->vars[1] = sa_rd16(SA_V_RINGS);
    u32 n = want_rings ? pvr_hud_field_rings(frame_id, s->extra) : 0, texid;
    s32 mx, my;
    if (want_marker && bottom_bar_marker(stage_progress(), &texid, &mx, &my) &&
        pvr_hud_sprite(texid, (f32)mx, (f32)my, 32.0f, 32.0f, &s->extra[n]))
        n++;
    s->nextra = n;
    s->menus = pvr_hud_menus();
    s32 lv, act;
    s->in_level = bottom_scene(&lv, &act);
    s->lstate = sa_rd16(SA_V_LSTATE);
}

/* Game modes 0xA and 0xB: the title, the main menu, the character select, Options (measured; scene.h). */
int pvr_hud_menus(void) {
    const u32 m = sa_rd32(SA_V_GAMEMODE);
    return m == 0xAu || m == 0xBu;
}

u32 pvr_hud_classify(const PvrFrame *f, u8 *flags, u32 cap, PvrHudInfo *info) {
    PvrHudSnap snap; /* the boss gauge's level and name, read now (only a frame with a gauge needs them) */
    memset(&snap, 0, sizeof snap);
    s32 lv, act;
    snap.boss = pvr_hud_boss_name(&snap.level);
    snap.menus = pvr_hud_menus();
    snap.in_level = bottom_scene(&lv, &act);
    return pvr_hud_classify_snap(f, flags, cap, info, &snap);
}

#include "core/video/job_part.h" /* the job part begins: the classifier */

/* The guard (pvr_hud.h PvrHudFit): each kind's box on the bottom screen as pvr_hud_place puts it, then the fit that
 * keeps it inside. A corner is one box (all its elements: the game's layout of that corner stays, e.g. Sand Hill's
 * "x" and its digit, two elements at different 1/w); the default boss gauge belongs to the top-right corner. */
static void fit_kind(PvrHudInfo *hi, u32 k, const f32 b[4]) {
    for (u32 i = 0; i < 4; i++) hi->fit_box[k][i] = b[i];
    if (pvr_hud_fit_box(b, &hi->fit[k])) hi->fit_mask |= 1u << k;
}

static void bb_add(f32 u[4], int *have, f32 x0, f32 y0, f32 x1, f32 y1) {
    if (!*have) { u[0] = x0; u[1] = y0; u[2] = x1; u[3] = y1; *have = 1; return; }
    if (x0 < u[0]) u[0] = x0;
    if (y0 < u[1]) u[1] = y0;
    if (x1 > u[2]) u[2] = x1;
    if (y1 > u[3]) u[3] = y1;
}

static void fit_pass(const u8 *flags, u32 nc, PvrHudInfo *hi) {
    f32 u[PVR_HUD_FIT_KINDS][4];
    int have[PVR_HUD_FIT_KINDS] = {0};
    for (u32 i = 0; i < nc; i++) {
        const HudCand *c = &g_cand[i];
        u8 fl = flags[c->poly];
        if (!(fl & PVR_HUD) || pvr_hud_is_race(fl) || (fl & PVR_HUD_GAUGE)) continue;
        u32 k = pvr_hud_fit_kind_of(fl);
        f32 ax = (fl & PVR_HUD_RIGHT) ? 288.0f : 8.0f, ay = (fl & PVR_HUD_LOW) ? 240.0f : 8.0f;
        if (!k) ax -= hi->tl_dx, ay -= hi->tl_dy; /* as pvr_hud_place */
        bb_add(u[k], &have[k], c->x0 - ax, c->y0 - ay, c->x1 - ax, c->y1 - ay);
    }
    int centre = 0;
    if (hi->gauge) { /* the full gauge: the label row above the frame, the frame and its fill */
        const f32 *g = hi->box;
        centre = g_pvr_hud_gauge_center;
        u32 k = centre ? PVR_HUD_FIT_GAUGE : 1u;
        bb_add(u[k], &have[k], g[0] + hi->gauge_dx, g[1] - 32.0f + hi->gauge_dy, g[2] + hi->gauge_dx, g[3] + hi->gauge_dy);
    }
    if (hi->race) /* the bar (always (32,128)-(288,144)); the heads below, each on its own */
        bb_add(u[PVR_HUD_FIT_RACE], &have[PVR_HUD_FIT_RACE], 184.0f - 152.0f, 424.0f - 296.0f, 440.0f - 152.0f,
               440.0f - 296.0f);
    for (u32 k = 0; k < PVR_HUD_FIT_KINDS; k++)
        if (have[k]) fit_kind(hi, k, u[k]);
    /* A top (bottom) corner moved inside that now meets the other top (bottom) corner goes below (above) it, when it
     * fits there: Twinkle Circuit's lap table, wider than the room right of TIME/BEST, goes under them. */
    for (u32 k = 1; k <= 3; k += 2) {
        const f32 *o = u[k ^ 1u];
        if (!((hi->fit_mask >> k) & 1u) || !have[k ^ 1u]) continue;
        const PvrHudFit *t = &hi->fit[k];
        f32 b[4] = {u[k][0] * t->s + 0.5f * t->tx, u[k][1] * t->s + 0.5f * t->ty, u[k][2] * t->s + 0.5f * t->tx,
                    u[k][3] * t->s + 0.5f * t->ty};
        if (!(b[0] < o[2] && o[0] < b[2] && b[1] < o[3] && o[1] < b[3])) continue;
        f32 h = b[3] - b[1], ny = k == 1 ? o[3] + PVR_HUD_FIT_MARGIN : o[1] - PVR_HUD_FIT_MARGIN - h;
        if (ny >= PVR_HUD_FIT_MARGIN && ny + h <= 240.0f - PVR_HUD_FIT_MARGIN) hi->fit[k].ty += 2.0f * (ny - b[1]);
    }
    /* a race head past an edge (the rival's at the start line reaches 2 px past the left): that head alone, to the edge */
    for (u32 i = 0; hi->race && i < g_nrace_head && hi->nfitp < PVR_HUD_FITP_MAX; i++) {
        f32 l = g_race_hx[i] - 152.0f, r = l + 64.0f, dx = l < 0.0f ? -l : r > 320.0f ? 320.0f - r : 0.0f;
        if (dx == 0.0f) continue;
        hi->fitp_poly[hi->nfitp] = g_race_head[i];
        hi->fitp_dx[hi->nfitp++] = 2.0f * dx;
        if (!((hi->fit_mask >> PVR_HUD_FIT_RACE) & 1u)) { /* for the log: the first such head's box */
            const f32 hb[4] = {l, 384.0f - 296.0f, r, 448.0f - 296.0f};
            for (u32 j = 0; j < 4; j++) hi->fit_box[PVR_HUD_FIT_RACE][j] = hb[j];
            hi->fit_mask |= 1u << PVR_HUD_FIT_RACE; /* fit[RACE] stays the bar's (the identity) */
        }
    }
    if (hi->gauge && !centre && (hi->fit_mask & 2u)) { /* the default gauge moves with its corner */
        hi->fit[PVR_HUD_FIT_GAUGE] = hi->fit[1];
        for (u32 i = 0; i < 4; i++) hi->fit_box[PVR_HUD_FIT_GAUGE][i] = hi->fit_box[1][i];
        hi->fit_mask |= 1u << PVR_HUD_FIT_GAUGE;
    }
}

/* The picture's blackness under one more full-screen polygon (PvrHudInfo.black): only a flat black one with the usual
 * blend counts; the game's flashes and tints over the picture have colours. */
static u32 black_over(u32 black, const PvrPoly *pp, const PvrVert *v) {
    const u32 c = v[0].col, a = (pp->tsp >> 20) & 1u ? c >> 24 : 255u; /* TSP: "use alpha" */
    if ((pp->tsp >> 26) != (4u << 3 | 5u) || (c & 0xFFFFFFu)) return black;
    for (int k = 1; k < 6; k++)
        if (v[k].col != c) return black;
    return 255u - ((255u - black) * (255u - a) + 127u) / 255u;
}

/* A full-screen polygon of the opaque list that hides the whole picture under black: a scene's own fade once it has reached
 * the full black (below that it is a translucent one, black_over). */
static int black_cover(const PvrPoly *pp, const PvrVert *v) {
    for (int k = 0; k < 6; k++)
        if (v[k].col & 0xFFFFFFu) return 0;
    return (pp->tsp >> 26) == (1u << 3 | 0u); /* the colour as it is: blend one, zero */
}

/* The bottom screen's darkness (pvr_hud.h). The game's fades stay at 0xF9 to 0xFF for some pictures at the dark end. */
u32 pvr_hud_dark(u32 *st, int hud, u32 black, const PvrHudSnap *snap) {
    const u32 ls = snap->lstate;
    if (!snap->in_level) return *st = 0;
    if (black == PVR_HUD_EMPTY) black = *st ? 255u : 0u; /* nothing is drawn: the dark goes on, or none begins */
    if (ls <= 3u || ls == 0x11u || ls == 0x15u || ls == 0x16u || black >= 0xF8u) *st = 1;
    else if (hud || black || ls != 4u) *st = 0; /* the fade-in, or a place that has none */
    return *st ? 255u : black;
}

u32 pvr_hud_classify_snap(const PvrFrame *f, u8 *flags, u32 cap, PvrHudInfo *info, const PvrHudSnap *snap) {
    u32 n = pvr_frame_npolys(f);
    if (n > cap) n = cap;
    memset(flags, 0, n);
    if (info) {
        memset(info, 0, sizeof(*info));
        info->level = -1;
        if (!n) info->black = PVR_HUD_EMPTY;
    }
    u32 tc = PVR_REG(f, 0x005F813Cu);                 /* GLOB_TILE_CLIP: render area */
    f32 w = (f32)(((tc & 0x3F) + 1) * 32), h = (f32)((((tc >> 16) & 0xF) + 1) * 32);
    if (w < 640.0f || h < 480.0f) return 0;           /* not the 640x480 game picture: leave it all on top */
    w = 640.0f; h = 480.0f;
    u32 nc = 0;
    int overflow = 0;
    const int menus = snap->menus; /* 0 in levels and fields: none of the menu code below runs there */
    g_nuset = 0;
    g_nmesh = 0;
    g_mesh_over = 0;
    g_nlogo = 0;
    g_logo_over = 0;
    g_race_found = 0;
    g_nrace_head = 0;
    const int sky = snap->in_level && pvr_hud_sky_chase(snap->level); /* 0 elsewhere: nothing of it below runs there */
    g_nscore = 0;
    for (u32 t = 0; t < f->ntris;) {
        u32 p = f->tri_poly[t], t1 = t + 1;
        while (t1 < f->ntris && f->tri_poly[t1] == p) t1++;
        if (UNLIKELY(menus) && p < n) {               /* the menu picture: flat tiles, or (the title) the mesh */
            if (t1 - t == 2) {
                under_tile(&f->polys[p], &f->verts[t * 3], p);
                logo_poly(&f->polys[p], &f->verts[t * 3], p);
            }
            mesh_poly(f, &f->polys[p], p, t, t1);
        }
        if (t1 - t == 2 && p < n) {
            const PvrPoly *pp = &f->polys[p];
            const PvrVert *v = &f->verts[t * 3];
            f32 x0, y0, x1, y1, z = v[0].z;
            if (hud_header(pp)) {
                if (!menus && z >= HUD_INVW_MIN && z <= HUD_INVW_MAX) race_poly(pp, v, p);
                if (UNLIKELY(sky)) score_poly(v, p);
                if (z >= HUD_INVW_MIN && z <= HUD_INVW_MAX && flat_rect(v, &x0, &y0, &x1, &y1) &&
                    x0 >= 0.0f && y0 >= 0.0f && x1 <= w && y1 <= h &&
                    is_int(x0) && is_int(y0) && is_int(x1) && is_int(y1)) {
                    if (nc == HUD_MAX_CAND) overflow = 1;
                    else {
                        HudCand *c = &g_cand[nc];
                        c->poly = p; c->t = t; c->x0 = x0; c->y0 = y0; c->x1 = x1; c->y1 = y1; c->z = z; c->root = nc;
                        nc++;
                    }
                }
            } else if ((pp->list == PVR_LIST_TRANS || pp->list == PVR_LIST_OPAQUE) && !(pp->pcw & 8u) && z > HUD_INVW_MAX &&
                       flat_rect(v, &x0, &y0, &x1, &y1) && x0 <= 0.0f && y0 <= 0.0f && x1 >= w && y1 >= h) {
                if (pp->list == PVR_LIST_TRANS) {
                    flags[p] = PVR_HUD_MIRROR;        /* untextured full-screen fade above the HUD */
                    if (info) info->black = black_over(info->black, pp, v);
                } else if (info && black_cover(pp, v)) info->black = 255u;
            }
        }
        t = t1;
    }
    if (UNLIKELY(menus)) { /* only whole pictures: a partial one stays on the top screen only */
        for (u32 s = 0; s < g_nuset; s++) {
            if (g_uset[s].mask != (1u << PVR_HUD_TILES) - 1u) continue;
            /* a tile joins the first set of its list and 1/w that lacks it, so a partial picture before a whole one
             * at the same key would be completed with the other's tiles: such a key is not trusted at all */
            u32 o;
            for (o = 0; o < g_nuset; o++)
                if (g_uset[o].list == g_uset[s].list && g_uset[o].z == g_uset[s].z &&
                    g_uset[o].mask != (1u << PVR_HUD_TILES) - 1u)
                    break;
            if (o < g_nuset) continue;
            for (u32 k = 0; k < PVR_HUD_TILES; k++) flags[g_uset[s].poly[k]] |= PVR_HUD_UNDER;
            if (info) info->under += PVR_HUD_TILES;
        }
        mesh_find(f, flags, n, info);
    }
    if (overflow) return 0;                           /* not SA's HUD: unsure, leave everything on top */
    /* Elements: candidates at the same 1/w whose rects overlap, touch or are
     * at most HUD_GROUP_GAP pixels apart (the results-screen protection
     * above must not depend on the 9-slice pieces touching exactly). */
    for (u32 i = 0; i < nc; i++)
        for (u32 j = i + 1; j < nc; j++)
            if (g_cand[i].z == g_cand[j].z && cand_touch(&g_cand[i], &g_cand[j])) cand_join(i, j);
    /* The boss gauge's label and frame are one element, also while the frame grows or shrinks away from the label. */
    for (u32 i = 0; i < nc; i++)
        for (u32 j = 0; j < nc && gauge_label(f, &g_cand[i]); j++)
            if (gauge_frame(f, &g_cand[i], &g_cand[j])) cand_join(i, j);
    /* Element bounding boxes, accumulated in the roots' own entries (a root
     * keeps its own rect as the start value, members are merged into it). */
    static f32 bb[HUD_MAX_CAND][4];
    for (u32 i = 0; i < nc; i++) { bb[i][0] = g_cand[i].x0; bb[i][1] = g_cand[i].y0; bb[i][2] = g_cand[i].x1; bb[i][3] = g_cand[i].y1; }
    for (u32 i = 0; i < nc; i++) {
        u32 r = cand_root(i);
        if (r == i) continue;
        if (g_cand[i].x0 < bb[r][0]) bb[r][0] = g_cand[i].x0;
        if (g_cand[i].y0 < bb[r][1]) bb[r][1] = g_cand[i].y0;
        if (g_cand[i].x1 > bb[r][2]) bb[r][2] = g_cand[i].x1;
        if (g_cand[i].y1 > bb[r][3]) bb[r][3] = g_cand[i].y1;
    }
    /* Each element's tag, at its root: its corner, or 0 when it reaches into the central cross: not HUD. */
    static u8 tag[HUD_MAX_CAND];
    int stays = 0;
    for (u32 i = 0; i < nc; i++) {
        if (cand_root(i) != i) continue;
        const f32 *b = bb[i];
        int left = b[2] <= 0.5f * w - HUD_MID_X, right = b[0] >= 0.5f * w + HUD_MID_X;
        int top = b[3] <= 0.5f * h - HUD_MID_Y, low = b[1] >= 0.5f * h + HUD_MID_Y;
        if (UNLIKELY(sky) && low) left = b[2] <= 0.5f * w - SKY_GAUGE_MID_X; /* the Tornado's gauge: x 104 to 288 */
        tag[i] = 0;
        if ((left || right) && (top || low)) tag[i] = PVR_HUD | (right ? PVR_HUD_RIGHT : 0) | (low ? PVR_HUD_LOW : 0);
        else stays = 1;
    }
    /* What is drawn ON a display that stays on the top screen is part of it, at whatever 1/w: the number and the crank
     * on Big's fishing gauge, the fill in a gauge of seven units. So a corner element that touches a staying one and is
     * nearer than it stays too, and so does what is drawn on that. Only nearer: the results screen's panels, the
     * nearest of the band, lie OVER the time, the rings and the lives, which are HUD there as in the level. */
    while (stays) {
        stays = 0;
        for (u32 i = 0; i < nc; i++)
            for (u32 j = 0; j < nc && tag[cand_root(i)]; j++)
                if (!tag[cand_root(j)] && g_cand[i].z > g_cand[j].z && cand_touch(&g_cand[i], &g_cand[j])) {
                    tag[cand_root(i)] = 0;
                    stays = 1;
                }
    }
    u32 count = 0;
    for (u32 i = 0; i < nc; i++) {
        const u8 k = tag[cand_root(i)];
        if (!k) continue;
        flags[g_cand[i].poly] = k;
        count++;
    }
    for (u32 i = 0; i < g_nscore; i++) flags[g_score[i]] = PVR_HUD; /* Sky Chase's score: the top-left corner */
    count += g_nscore;
    if (info && g_nscore) info->tl_dx = PVR_HUD_SCORE_DX, info->tl_dy = PVR_HUD_SCORE_DY;
    if (g_race_found) { /* the race display: its own place on the bottom screen (pvr_hud_place) */
        u32 nr = 1 + g_nrace_head;
        for (u32 i = 0; i < nr; i++) {
            u32 p = i ? g_race_head[i - 1] : g_race_bar;
            if (!(flags[p] & PVR_HUD)) count++;
            flags[p] = PVR_HUD_RACE_BITS;
        }
        if (info) info->race = nr;
    }
    if (info && count) find_gauge(f, flags, nc, info, snap);
    if (info && count) fit_pass(flags, nc, info);
    return count;
}
#include "core/video/job_part.h" /* the job part ends */

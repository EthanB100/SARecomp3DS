/* Host check of the 3DS HUD split (core/game/pvr_hud.c): which polygons leave the
 * top picture for the bottom screen, per HUD element, plus images of both
 * 3DS screens so misclassifications can be seen.
 *
 *   SA_HUD_SPLIT=N      enable; every N emulated frames write
 *                       build/host/hud_NNNNN_top.ppm  (640x480, HUD polygons removed)
 *                       build/host/hud_NNNNN_bot.ppm  (640x480 = the 320x240 bottom screen at 2x)
 *                       build/host/ds_NNNNN.ppm       (400x480: both 3DS screens, 2x2 box-filtered
 *                                                      like the supersampled top screen); 0 = no
 *                                                      periodic dumps
 *   SA_HUD_FAST=1       classify only; render nothing except on dump frames (long audits;
 *                       like SA_NO_RENDER otherwise)
 *   SA_HUD_TOP_SCALE=a,b,...  on every dump frame also the top picture WITH its HUD, as the 3DS draws it with
 *                       hud=top: build/host/hud_NNNNN_top100.ppm (today's), and per scale (percent of today's size,
 *                       config hud_top_scale) hud_NNNNN_topSSS.ppm (core/game/pvr_hud_top.h); 640x480 each, and a
 *                       line "TOP frame N scale S kind k box ... anchor ... s ..." per kind in hud_split.txt
 *   SA_HUD_AT=a,b,...   also dump these frames
 *   SA_HUD_LIST=a,b,... list every tagged or HUD-type rect of these frames (LIST lines:
 *                       rect, 1/w, uv box, flags, PCW/TSP/TCW)
 *   SA_HUD_FLAGS=1      a FLAGS line per render: the polygons tagged other than the race display's
 *                       (pvr_hud_is_race), a hash of their indices and flags, the race display's count,
 *                       the title's quad colour, the progress state (sp: shown, Tails' race) and the race
 *                       hold, so two builds' tags can be compared render by render
 *   SA_HUD_MEET=PERCENT a TOPMEET line for each sprite of the game that stays on top and that the HUD on top, at that
 *                       size, lies on while it did not at today's size (each place of a level once)
 *   SA_HUD_DARK=1       a DARK line for every render in which the bottom screen's darkness (pvr_hud_dark) has anything
 *                       new: the level state and place, whether it has HUD polygons, how black the game's fade makes
 *                       the top screen, the black that is laid over the bottom screen, and what that screen shows then
 *                       (0 the picture as it is, 255 black)
 * SA_HUD_AT and SA_HUD_LIST take the first render at or after each frame.
 *
 * The bottom images model bottom_c3d.c / pvr_c3d.c: the background picture
 * of the scene and the stage progress bar (core/game/bottom_info.c), then the HUD
 * polygons placed by pvr_hud_place(), and (known boss, SA_HUD_NAME=1) the
 * boss name instead of the gauge's label, in libctru's 8x8 console font at
 * the 3DS's size with its 1-px black shadow, drawn after the HUD and before
 * the mirrored fades; in a picture without HUD polygons, and with the HUD elsewhere, black that
 * makes this screen as dark as the top one (pvr_hud_dark). The fps text is not modelled.
 *   SA_BOTTOM_BG=dir        background pictures: the .bg files of tools/packaging/mkbottom.py
 *                           (the 3DS reads them from sdmc:/3ds/sarecomp/bottom/);
 *                           unset = black, as without pictures on the 3DS
 *   SA_BOTTOM_DIM=percent   the pictures' brightness (10-100, default 100: as converted;
 *                           the 3DS's bottom_dim)
 *   SA_BOTTOM_PROGRESS=0    no progress bar (default 1, as the 3DS's bottom_progress; the game's race
 *                           bar from the disc's MILESRACE.PRS, else the drawn one)
 *   SA_BOTTOM_NAMES=0       no place name caption (default 1, the 3DS's bottom_names; drawn after the HUD, under
 *                           the fades)
 *   SA_BOTTOM_RINGS=0       no field ring counter (default 1, the 3DS's bottom_rings; with the race bar's
 *                           life icon these extra sprites go before the fades, as pvr_c3d.c's hud_extra)
 *   SA_BOTTOM_FROGGY=0      no Froggy on the bottom screen (default 1, the 3DS's test key froggy: the game's
 *                           model from the disc, core/game/froggy.c, turning by the emulated clock, on Sand Hill on
 *                           his plain tone instead of the level's picture, on Big's stages as Big over the picture;
 *                           drawn by froggy_soft.h as the 3DS's pass draws it)
 *   SA_BOTTOM_HUD=0         the bottom image as with the HUD on the top screen (the 3DS's hud=top): no HUD on it,
 *                           Froggy in the middle of the screen; default 1
 *   SA_BOTTOM_PICTURES=0    the Pictures setting Off (the 3DS's bottom_bg 0): no picture, Froggy turns over black;
 *                           default 1 (On)
 *   SA_BOTTOM_GAME_BG=0     no game's menu picture on the bottom screen (default 1, the 3DS's bottom_bg: in the
 *                           game's menus its picture's tiles, PVR_HUD_UNDER, and the title's eight quads,
 *                           PVR_HUD_MESH, as pvr_c3d.c collects them; a default.bg in SA_BOTTOM_BG wins)
 *   SA_PROGRESS_LOG=path    the progress tracker's state (and the player's position) on every
 *                           frame it changes, each new route as a "# route level act: x y z ..."
 *                           line (also without SA_HUD_SPLIT)
 *
 * build/host/hud_split.txt gets a line whenever the per-render HUD summary changes, every
 * tagged rect outside SA's known HUD areas (NEWRECT: a misclassification),
 * every untagged HUD-type rect inside them (MISS), and per-element totals
 * every 500 renders and at exit. Boss gauge checks: GAUGE when the gauge
 * state (found, level, name, placement) changes, GAUGEMISS for a tagged rect
 * in the gauge area that is not part of a found gauge, GAUGENEW for a gauge
 * piece outside it, OVERLAP when the placed gauge or name
 * meets another placed element or leaves the screen. The main render runs
 * last, so VRAM ends as without the split. Rendering only: emulation state is
 * never touched. */
#include "core/video/ta.h"
#include "core/hw/dc_hw.h"
#include "core/game/pvr_hud.h"
#include "core/game/pvr_hud_top.h"
#include "core/game/sa_vars.h"
#include "core/game/bottom_info.h"
#include "core/game/froggy.h"
#include "core/game/froggy_soft.h"
#include "core/hw/mem.h"
#include "host_env.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void pvr_soft_render(const PvrFrame *f);
void pvr_soft_dump(const char *path);
const u32 *pvr_soft_pixels(int *w, int *h);
extern const u32 *g_pvr_soft_underlay;

#define BOTTOM_CLEAR_ARGB 0xFF000000u /* bottom_c3d.c's clear colour */

static u8 *g_fl;
static u32 g_fl_cap;
static u32 *g_ord;
static u32 g_ord_cap;
static PvrVert *g_bv;
static u32 *g_btp;
static u32 g_bcap;
static PvrPoly *g_bpoly; /* the frame's polygons + one for the name's quads */
static u32 g_bpoly_cap;
static FILE *g_txt;
static int g_every, g_fast, g_flags_log;
static const char *g_at, *g_list;
static u32 g_ds[400 * 480];
static PvrHudInfo g_info;
static u32 g_race_hold; /* pvr_c3d.c's: renders left in which the race display counts as on the bottom screen */

typedef struct { f32 x0, y0, x1, y1; } Rect;
/* SA's HUD elements (640x480) and the HUD-like popups that stay on top. */
enum { EL_TIME, EL_LIVES, EL_GAUGE, EL_RACE, EL_SPLIT, EL_ELSE, EL_N };
static const char *const k_el_name[EL_N] = {"time/timer/rings", "lives", "boss-gauge", "race", "split-time",
                                            "elsewhere"};
static const Rect k_el[EL_N - 1] = {
    {16, 32, 192, 96},    /* TIME label + ring icon, timer digits, ring digits */
    {16, 400, 81, 432},   /* lives icon and count */
    {480, 16, 600, 80},   /* boss "Target" gauge: label, frame, fill (16-px segments) */
    {120, 384, 504, 448}, /* Tails' race display: the bar (184,424)-(440,440) and 64x64 heads, x0 120-440 */
    {448, 392, 608, 440}  /* checkpoint split time (1/w 0.1: not HUD, stays on top) */
};
#define N_KNOWN 4 /* the first four are the HUD */

typedef struct {
    unsigned long long hud, cand_top, sprite_top; /* polygons: tagged; HUD-type rect left on top; other sprite rect on top */
    unsigned long long r_hud, r_top, r_mixed;     /* renders: element tagged; present only untagged; both (split) */
} ElStats;
static ElStats g_el[EL_N];
/* fade polygons: flagged PVR_HUD_MIRROR (any render); mirrored = flagged in a render with a HUD (only
 * those reach the bottom screen) */
static unsigned long long g_tot_frames, g_hud_frames, g_tot_hud, g_tot_flagged, g_tot_mirrored;
/* boss gauge: renders with a found gauge / with a name / gauge pieces / label pieces / problem lines */
static unsigned long long g_r_gauge, g_r_name, g_gauge_polys, g_label_polys, g_gauge_miss, g_gauge_new, g_overlap;

/* libctru's default console font (default_font_bin; libctru is zlib-licensed, notice in THIRD_PARTY_NOTICES.md),
 * characters 0x20-0x7E: 8 rows, MSB = left pixel. bottom_c3d.c draws with it. */
static const u8 k_font[95][8] = {
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}, /* ' ' */
    {0x0C, 0x0C, 0x0C, 0x0C, 0x0C, 0x00, 0x0C, 0x00}, /* '!' */
    {0x33, 0x33, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}, /* '"' */
    {0x36, 0x36, 0x7F, 0x36, 0x7F, 0x36, 0x36, 0x00}, /* '#' */
    {0x0C, 0x1F, 0x30, 0x1E, 0x03, 0x3E, 0x0C, 0x00}, /* '$' */
    {0x00, 0x33, 0x56, 0x6C, 0x1B, 0x35, 0x66, 0x00}, /* '%' */
    {0x38, 0x6C, 0x68, 0x76, 0xDC, 0xCE, 0x7B, 0x00}, /* '&' */
    {0x0C, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}, /* quote */
    {0x0C, 0x18, 0x30, 0x30, 0x30, 0x18, 0x0C, 0x00}, /* '(' */
    {0x30, 0x18, 0x0C, 0x0C, 0x0C, 0x18, 0x30, 0x00}, /* ')' */
    {0x00, 0x33, 0x1E, 0x3F, 0x1E, 0x33, 0x00, 0x00}, /* '*' */
    {0x00, 0x0C, 0x0C, 0x3F, 0x0C, 0x0C, 0x00, 0x00}, /* '+' */
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C, 0x18}, /* ',' */
    {0x00, 0x00, 0x00, 0x3F, 0x00, 0x00, 0x00, 0x00}, /* '-' */
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C, 0x00}, /* '.' */
    {0x03, 0x06, 0x0C, 0x18, 0x30, 0x60, 0xC0, 0x00}, /* '/' */
    {0x1E, 0x33, 0x37, 0x3F, 0x3B, 0x33, 0x1E, 0x00}, /* '0' */
    {0x0C, 0x1C, 0x3C, 0x0C, 0x0C, 0x0C, 0x0C, 0x00}, /* '1' */
    {0x1E, 0x33, 0x03, 0x06, 0x0C, 0x18, 0x3F, 0x00}, /* '2' */
    {0x1E, 0x33, 0x03, 0x0E, 0x03, 0x33, 0x1E, 0x00}, /* '3' */
    {0x0E, 0x1E, 0x36, 0x66, 0x7F, 0x06, 0x06, 0x00}, /* '4' */
    {0x3F, 0x30, 0x3E, 0x03, 0x03, 0x33, 0x1E, 0x00}, /* '5' */
    {0x0E, 0x18, 0x30, 0x3E, 0x33, 0x33, 0x1E, 0x00}, /* '6' */
    {0x3F, 0x03, 0x03, 0x06, 0x0C, 0x0C, 0x0C, 0x00}, /* '7' */
    {0x1E, 0x33, 0x33, 0x1E, 0x33, 0x33, 0x1E, 0x00}, /* '8' */
    {0x1E, 0x33, 0x33, 0x1F, 0x03, 0x06, 0x1C, 0x00}, /* '9' */
    {0x00, 0x0C, 0x0C, 0x00, 0x00, 0x0C, 0x0C, 0x00}, /* ':' */
    {0x00, 0x0C, 0x0C, 0x00, 0x00, 0x0C, 0x0C, 0x18}, /* ';' */
    {0x00, 0x00, 0x03, 0x0C, 0x30, 0x0C, 0x03, 0x00}, /* '<' */
    {0x00, 0x00, 0x00, 0x3F, 0x00, 0x3F, 0x00, 0x00}, /* '=' */
    {0x00, 0x00, 0x30, 0x0C, 0x03, 0x0C, 0x30, 0x00}, /* '>' */
    {0x1E, 0x33, 0x03, 0x06, 0x0C, 0x00, 0x0C, 0x00}, /* '?' */
    {0x3E, 0x63, 0x6F, 0x6B, 0x6F, 0x60, 0x3C, 0x00}, /* '@' */
    {0x1E, 0x33, 0x33, 0x3F, 0x33, 0x33, 0x33, 0x00}, /* 'A' */
    {0x3E, 0x33, 0x33, 0x3E, 0x33, 0x33, 0x3E, 0x00}, /* 'B' */
    {0x0F, 0x18, 0x30, 0x30, 0x30, 0x18, 0x0F, 0x00}, /* 'C' */
    {0x3C, 0x36, 0x33, 0x33, 0x33, 0x36, 0x3C, 0x00}, /* 'D' */
    {0x3F, 0x30, 0x30, 0x3C, 0x30, 0x30, 0x3F, 0x00}, /* 'E' */
    {0x3F, 0x30, 0x30, 0x3C, 0x30, 0x30, 0x30, 0x00}, /* 'F' */
    {0x1E, 0x33, 0x30, 0x37, 0x33, 0x33, 0x1F, 0x00}, /* 'G' */
    {0x33, 0x33, 0x33, 0x3F, 0x33, 0x33, 0x33, 0x00}, /* 'H' */
    {0x1E, 0x0C, 0x0C, 0x0C, 0x0C, 0x0C, 0x1E, 0x00}, /* 'I' */
    {0x03, 0x03, 0x03, 0x03, 0x03, 0x33, 0x1E, 0x00}, /* 'J' */
    {0x63, 0x66, 0x6C, 0x78, 0x6C, 0x66, 0x63, 0x00}, /* 'K' */
    {0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x3F, 0x00}, /* 'L' */
    {0x63, 0x77, 0x7F, 0x6B, 0x63, 0x63, 0x63, 0x00}, /* 'M' */
    {0x63, 0x73, 0x7B, 0x6F, 0x67, 0x63, 0x63, 0x00}, /* 'N' */
    {0x1E, 0x33, 0x33, 0x33, 0x33, 0x33, 0x1E, 0x00}, /* 'O' */
    {0x3E, 0x33, 0x33, 0x3E, 0x30, 0x30, 0x30, 0x00}, /* 'P' */
    {0x3C, 0x66, 0x66, 0x66, 0x66, 0x6E, 0x3F, 0x00}, /* 'Q' */
    {0x3E, 0x33, 0x33, 0x3E, 0x36, 0x33, 0x33, 0x00}, /* 'R' */
    {0x1E, 0x33, 0x38, 0x1E, 0x07, 0x33, 0x1E, 0x00}, /* 'S' */
    {0x3F, 0x0C, 0x0C, 0x0C, 0x0C, 0x0C, 0x0C, 0x00}, /* 'T' */
    {0x33, 0x33, 0x33, 0x33, 0x33, 0x33, 0x1E, 0x00}, /* 'U' */
    {0x33, 0x33, 0x33, 0x33, 0x1E, 0x1E, 0x0C, 0x00}, /* 'V' */
    {0x63, 0x63, 0x63, 0x6B, 0x7F, 0x77, 0x63, 0x00}, /* 'W' */
    {0xC3, 0x66, 0x3C, 0x18, 0x3C, 0x66, 0xC3, 0x00}, /* 'X' */
    {0xC3, 0x66, 0x3C, 0x18, 0x18, 0x18, 0x18, 0x00}, /* 'Y' */
    {0x3F, 0x06, 0x0C, 0x18, 0x30, 0x60, 0x7F, 0x00}, /* 'Z' */
    {0x1E, 0x18, 0x18, 0x18, 0x18, 0x18, 0x1E, 0x00}, /* '[' */
    {0xC0, 0x60, 0x30, 0x18, 0x0C, 0x06, 0x03, 0x00}, /* backslash */
    {0x1E, 0x06, 0x06, 0x06, 0x06, 0x06, 0x1E, 0x00}, /* ']' */
    {0x00, 0x0C, 0x33, 0x00, 0x00, 0x00, 0x00, 0x00}, /* '^' */
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x7F}, /* '_' */
    {0x0C, 0x0C, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00}, /* '`' */
    {0x00, 0x00, 0x1E, 0x03, 0x1F, 0x33, 0x1F, 0x00}, /* 'a' */
    {0x30, 0x30, 0x3E, 0x33, 0x33, 0x33, 0x3E, 0x00}, /* 'b' */
    {0x00, 0x00, 0x1E, 0x30, 0x30, 0x30, 0x1E, 0x00}, /* 'c' */
    {0x03, 0x03, 0x1F, 0x33, 0x33, 0x33, 0x1F, 0x00}, /* 'd' */
    {0x00, 0x00, 0x1E, 0x33, 0x3F, 0x30, 0x1E, 0x00}, /* 'e' */
    {0x0E, 0x18, 0x3E, 0x18, 0x18, 0x18, 0x18, 0x00}, /* 'f' */
    {0x00, 0x00, 0x1F, 0x33, 0x33, 0x1F, 0x03, 0x1E}, /* 'g' */
    {0x30, 0x30, 0x3E, 0x33, 0x33, 0x33, 0x33, 0x00}, /* 'h' */
    {0x0C, 0x00, 0x0C, 0x0C, 0x0C, 0x0C, 0x06, 0x00}, /* 'i' */
    {0x06, 0x00, 0x06, 0x06, 0x06, 0x06, 0x06, 0x3C}, /* 'j' */
    {0x30, 0x30, 0x33, 0x36, 0x3C, 0x36, 0x33, 0x00}, /* 'k' */
    {0x0C, 0x0C, 0x0C, 0x0C, 0x0C, 0x0C, 0x06, 0x00}, /* 'l' */
    {0x00, 0x00, 0x76, 0x7F, 0x6B, 0x63, 0x63, 0x00}, /* 'm' */
    {0x00, 0x00, 0x3E, 0x33, 0x33, 0x33, 0x33, 0x00}, /* 'n' */
    {0x00, 0x00, 0x1E, 0x33, 0x33, 0x33, 0x1E, 0x00}, /* 'o' */
    {0x00, 0x00, 0x3E, 0x33, 0x33, 0x3E, 0x30, 0x30}, /* 'p' */
    {0x00, 0x00, 0x1F, 0x33, 0x33, 0x1F, 0x03, 0x03}, /* 'q' */
    {0x00, 0x00, 0x3E, 0x33, 0x30, 0x30, 0x30, 0x00}, /* 'r' */
    {0x00, 0x00, 0x1E, 0x30, 0x1E, 0x03, 0x3E, 0x00}, /* 's' */
    {0x18, 0x18, 0x3E, 0x18, 0x18, 0x18, 0x0E, 0x00}, /* 't' */
    {0x00, 0x00, 0x33, 0x33, 0x33, 0x33, 0x1F, 0x00}, /* 'u' */
    {0x00, 0x00, 0x33, 0x33, 0x33, 0x1E, 0x0C, 0x00}, /* 'v' */
    {0x00, 0x00, 0x63, 0x63, 0x6B, 0x7F, 0x36, 0x00}, /* 'w' */
    {0x00, 0x00, 0x63, 0x36, 0x1C, 0x36, 0x63, 0x00}, /* 'x' */
    {0x00, 0x00, 0x33, 0x33, 0x33, 0x1E, 0x0C, 0x18}, /* 'y' */
    {0x00, 0x00, 0x3F, 0x06, 0x0C, 0x18, 0x3F, 0x00}, /* 'z' */
    {0x0C, 0x1C, 0x18, 0x38, 0x38, 0x18, 0x1C, 0x0C}, /* '{' */
    {0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18}, /* '|' */
    {0x30, 0x38, 0x18, 0x1C, 0x1C, 0x18, 0x38, 0x30}, /* '}' */
    {0x3F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}, /* '~' */
};
#define TEXT_MAX_TRIS (24u * 8u * 4u * 2u * 2u) /* 24 chars, 8 rows, 4 runs, 2 tris, shadow */

static int element_of(const f32 *b) {
    static const int order[EL_N - 1] = {EL_TIME, EL_LIVES, EL_GAUGE, EL_SPLIT, EL_RACE}; /* the split time first */
    for (int k = 0; k < EL_N - 1; k++) {
        const int i = order[k];
        if (b[0] >= k_el[i].x0 && b[1] >= k_el[i].y0 && b[2] <= k_el[i].x1 && b[3] <= k_el[i].y1) return i;
    }
    return EL_ELSE;
}

/* 1 if the comma list holds a frame in (lo, hi]: the first render at or
 * after a listed frame (the game renders every second frame or less). */
static int in_list(const char *list, u32 lo, u32 hi) {
    if (!list) return 0;
    for (const char *p = list; *p;) {
        char *e;
        unsigned long x = strtoul(p, &e, 10);
        if (e == p) break;
        if (x > lo && x <= hi) return 1;
        p = e;
        while (*p == ',' || *p == ' ') p++;
    }
    return 0;
}

/* One line of text as flat quads (one per run of lit font pixels) at bottom-screen
 * (x, y), glyph pixels of `scale` bottom pixels; the bottom render is 2x. */
static u32 text_tris(u32 n, const char *s, f32 x, f32 y, f32 scale, u32 col, u32 poly) {
    f32 px = 2.0f * scale; /* one font pixel in render pixels */
    for (; *s; s++, x += 8.0f * scale) {
        u32 c = (u8)*s;
        if (c < 0x20 || c > 0x7E) continue;
        for (int r = 0; r < 8; r++) {
            u8 bits = k_font[c - 0x20][r];
            for (int b = 0; b < 8;) {
                if (!(bits & (0x80u >> b))) { b++; continue; }
                int e = b;
                while (e < 8 && (bits & (0x80u >> e))) e++;
                f32 x0 = 2.0f * x + px * (f32)b, x1 = 2.0f * x + px * (f32)e;
                f32 y0 = 2.0f * y + px * (f32)r, y1 = y0 + px;
                static const int qx[6] = {0, 1, 0, 0, 1, 1}, qy[6] = {0, 0, 1, 1, 0, 1};
                if (n + 2 > g_bcap) return n;
                for (int k = 0; k < 6; k++) {
                    PvrVert *v = &g_bv[n * 3 + k]; /* triangles (0,0)(1,0)(0,1) and (0,1)(1,0)(1,1) */
                    v->x = qx[k] ? x1 : x0;
                    v->y = qy[k] ? y1 : y0;
                    v->z = 1.0f;
                    v->u = v->v = 0.0f;
                    v->col = col;
                    v->ofs = 0;
                }
                g_btp[n] = g_btp[n + 1] = poly;
                g_ord[n] = n;
                g_ord[n + 1] = n + 1;
                n += 2;
                b = e;
            }
        }
    }
    return n;
}

/* The boss name as bottom_c3d.c draws it: shadow (+1, +1, black), then white. */
static u32 name_tris(u32 n, u32 poly) {
    f32 x, y, s;
    if (!pvr_hud_name_place(&g_info, &x, &y, &s)) return n;
    n = text_tris(n, g_info.name, x + 1.0f, y + 1.0f, s, 0xFF000000u, poly);
    return text_tris(n, g_info.name, x, y, s, 0xFFFFFFFFu, poly);
}

/* The extra HUD sprites (pvr_c3d.c's hud_extra: the field ring counter, the race bar's life icon) as
 * triangles at g_bv[n], polygons np + 1 + i of g_bpoly (the 2x bottom render). */
#define EXTRA_MAX 5
static PvrHudQuad g_xq[EXTRA_MAX];
static u32 g_nxq;
static int g_game_bg = 1; /* SA_BOTTOM_GAME_BG */

static u32 under_col(u32 c);

/* The title: the mesh's picture as eight quads (pvr_c3d.c's hud_synth), polygons np + 1 + EXTRA_MAX + k. */
static u32 synth_tris(u32 n, u32 np) {
    static const int qx[6] = {0, 1, 0, 0, 1, 1}, qy[6] = {0, 0, 1, 1, 0, 1};
    for (u32 k = 0; k < g_info.nsynth && n + 2 <= g_bcap; k++) {
        for (int q = 0; q < 6; q++) {
            PvrVert *v = &g_bv[n * 3 + q];
            v->x = qx[q] ? g_info.synth[k].x1 : g_info.synth[k].x0;
            v->y = qy[q] ? g_info.synth[k].y1 : g_info.synth[k].y0;
            v->z = 0.5f;
            v->u = (f32)qx[q];
            v->v = (f32)qy[q];
            v->col = under_col(g_info.synth[k].col);
            v->ofs = 0;
        }
        g_btp[n] = g_btp[n + 1] = np + 1 + EXTRA_MAX + k;
        g_ord[n] = n;
        g_ord[n + 1] = n + 1;
        n += 2;
    }
    return n;
}

/* The bottom screen's dim (SA_BOTTOM_DIM, the 3DS's bottom_dim): the pictures, and the menu picture's colour as
 * pvr_c3d.c's under_col. */
static int g_bg_dim = 100;
static u32 under_col(u32 c) {
    if (g_bg_dim >= 100) return c;
    u32 o = c & 0xFF000000u;
    for (int s = 0; s < 24; s += 8) o |= ((((c >> s) & 255u) * (u32)g_bg_dim + 50u) / 100u) << s;
    return o;
}
static u32 extra_tris(u32 n, u32 np) {
    static const int qx[6] = {0, 1, 0, 0, 1, 1}, qy[6] = {0, 0, 1, 1, 0, 1};
    for (u32 i = 0; i < g_nxq && n + 2 <= g_bcap; i++) {
        const PvrHudQuad *q = &g_xq[i];
        for (int k = 0; k < 6; k++) {
            PvrVert *v = &g_bv[n * 3 + k];
            v->x = 2.0f * (qx[k] ? q->x1 : q->x0);
            v->y = 2.0f * (qy[k] ? q->y1 : q->y0);
            v->z = 0.5f;
            v->u = qx[k] ? q->u1 : q->u0;
            v->v = qy[k] ? q->v1 : q->v0;
            v->col = q->col;
            v->ofs = 0;
        }
        g_btp[n] = g_btp[n + 1] = np + 1 + i;
        g_ord[n] = n;
        g_ord[n + 1] = n + 1;
        n += 2;
    }
    return n;
}

/* Render the frame with only the triangles whose polygon passes the filter;
 * bottom = 1 also places them for the bottom screen over the clear colour. */
static void render_part(const PvrFrame *f, int bottom) {
    PvrFrame tmp = *f;
    u32 total = f->n_opaque + f->n_punch + f->n_trans, n = 0, cnt[3] = {0, 0, 0};
    int name = bottom && pvr_hud_name_shown(&g_info), name_done = !name, extra_done = !bottom;
    int synth_done = !bottom;
    u32 np = pvr_frame_npolys(f);
    if (total + TEXT_MAX_TRIS > g_ord_cap) { g_ord_cap = (total + TEXT_MAX_TRIS) * 2; g_ord = (u32 *)host_realloc(g_ord, g_ord_cap * 4); }
    if (bottom && total + TEXT_MAX_TRIS > g_bcap) {
        g_bcap = (total + TEXT_MAX_TRIS) * 2;
        g_bv = (PvrVert *)host_realloc(g_bv, (size_t)g_bcap * 3 * sizeof(PvrVert));
        g_btp = (u32 *)host_realloc(g_btp, (size_t)g_bcap * 4);
    }
    if (bottom) { /* one extra polygon for the name's quads (untextured, flat, ONE/ZERO, no fog), one per sprite */
        if (np + 1 + EXTRA_MAX + PVR_HUD_TILES > g_bpoly_cap) {
            g_bpoly_cap = np * 2 + 1 + EXTRA_MAX + PVR_HUD_TILES;
            g_bpoly = (PvrPoly *)host_realloc(g_bpoly, g_bpoly_cap * sizeof(PvrPoly));
        }
        if (np) memcpy(g_bpoly, f->polys, np * sizeof(PvrPoly));
        PvrPoly *tp = &g_bpoly[np];
        memset(tp, 0, sizeof(*tp));
        tp->pcw = 0x82000000u;
        tp->isp = 7u << 29;
        tp->tsp = (1u << 29) | (2u << 22);
        tp->list = PVR_LIST_TRANS;
        for (u32 i = 0; i < g_nxq; i++) {
            PvrPoly *xp = &g_bpoly[np + 1 + i];
            memset(xp, 0, sizeof(*xp));
            xp->pcw = 0x828C0028u;
            xp->isp = g_xq[i].isp;
            xp->tsp = g_xq[i].tsp;
            xp->tcw = g_xq[i].tcw;
            xp->list = PVR_LIST_TRANS;
        }
        for (u32 k = 0; k < g_info.nsynth; k++) { /* the title's quads: a mesh polygon's words, no offset, clamped */
            PvrPoly *sp = &g_bpoly[np + 1 + EXTRA_MAX + k];
            *sp = f->polys[g_info.synth[k].poly];
            sp->isp &= ~(1u << 24);
            sp->tsp |= 3u << 15;
            sp->list = PVR_LIST_TRANS;
        }
    }
    for (u32 i = 0; i < total; i++) {
        u32 t = f->order[i], p = f->tri_poly[t];
        u8 fl = p < g_fl_cap ? g_fl[p] : 0;
        int pass = i < f->n_opaque ? 0 : i < f->n_opaque + f->n_punch ? 1 : 2;
        if (bottom) {
            if (!(fl & (PVR_HUD | PVR_HUD_MIRROR | PVR_HUD_UNDER | PVR_HUD_MESH))) continue;
            if (fl & PVR_HUD_MESH) { /* the title's quads at the mesh's first triangle */
                if (!synth_done) {
                    u32 n1 = synth_tris(n, np);
                    cnt[2] += n1 - n;
                    n = n1;
                    synth_done = 1;
                }
                continue;
            }
            if (name && pvr_hud_is_label(fl)) continue; /* the name replaces the label */
            if (!extra_done && (fl & PVR_HUD_MIRROR)) { /* the extra sprites before the fades, as on the 3DS */
                u32 n1 = extra_tris(n, np);
                cnt[2] += n1 - n;
                n = n1;
                extra_done = 1;
            }
            if (!name_done && (fl & PVR_HUD_MIRROR)) { /* the name goes before the fades, as on the 3DS */
                u32 n1 = name_tris(n, np);
                cnt[2] += n1 - n;
                n = n1;
                name_done = 1;
            }
            for (int k = 0; k < 3; k++) {
                PvrVert v = f->verts[t * 3 + k];
                pvr_hud_place(&g_info, p, fl, &v.x, &v.y);
                if (fl & PVR_HUD_UNDER) v.col = under_col(v.col);
                g_bv[n * 3 + k] = v;
            }
            g_btp[n] = p;
            g_ord[n] = n;
        } else {
            if (fl & PVR_HUD) continue;
            g_ord[n] = t;
        }
        n++;
        cnt[pass]++;
    }
    if (!extra_done) {
        u32 n1 = extra_tris(n, np);
        cnt[2] += n1 - n;
        n = n1;
    }
    if (!name_done) {
        u32 n1 = name_tris(n, np);
        cnt[2] += n1 - n;
        n = n1;
    }
    tmp.order = g_ord;
    tmp.n_opaque = cnt[0]; tmp.n_punch = cnt[1]; tmp.n_trans = cnt[2];
    if (bottom) {
        tmp.verts = g_bv;
        tmp.tri_poly = g_btp;
        tmp.ntris = n;
        tmp.has_bg = 1;
        for (int k = 0; k < 3; k++) tmp.bg[k].col = BOTTOM_CLEAR_ARGB;
        tmp.polys = g_bpoly;
    }
    pvr_soft_render(&tmp);
}

/* 2x2 box filter of the last render into the composite at (ox, oy). */
static void blit_half(int ox, int oy) {
    int w, h;
    const u32 *px = pvr_soft_pixels(&w, &h);
    for (int y = 0; y < h / 2 && oy + y < 480; y++)
        for (int x = 0; x < w / 2 && ox + x < 400; x++) {
            u32 r = 0, g = 0, b = 0;
            for (int k = 0; k < 4; k++) {
                u32 c = px[(2 * y + (k >> 1)) * w + 2 * x + (k & 1)];
                r += (c >> 16) & 0xFF; g += (c >> 8) & 0xFF; b += c & 0xFF;
            }
            g_ds[(oy + y) * 400 + ox + x] = ((r / 4) << 16) | ((g / 4) << 8) | (b / 4);
        }
}

static void write_ds(const char *path) {
    FILE *o = fopen(path, "wb");
    if (!o) return;
    fprintf(o, "P6\n400 480\n255\n");
    for (int i = 0; i < 400 * 480; i++) {
        u8 rgb[3] = {(u8)(g_ds[i] >> 16), (u8)(g_ds[i] >> 8), (u8)g_ds[i]};
        fwrite(rgb, 1, 3, o);
    }
    fclose(o);
}

/* The guard's audit (pvr_hud.h PvrHudFit): per level and kind, the union of every placed HUD vertex on the bottom
 * screen over the run (after the guard), and the renders in which the guard moved that kind. */
static const char *const k_fit_kind[PVR_HUD_FIT_KINDS] = {"top-left", "top-right", "bottom-left", "bottom-right",
                                                          "race", "gauge"};
static f32 g_pb[64][PVR_HUD_FIT_KINDS][4];
static unsigned long long g_pb_n[64][PVR_HUD_FIT_KINDS], g_fit_n[64][PVR_HUD_FIT_KINDS];

static void placed_audit(const PvrFrame *f, s32 lv) {
    u32 l = lv >= 0 && lv < 63 ? (u32)lv : 63u;
    for (u32 k = 0; k < PVR_HUD_FIT_KINDS; k++)
        if ((g_info.fit_mask >> k) & 1u) {
            if (!g_fit_n[l][k]++ && g_txt)
                fprintf(g_txt, "FIT frame %u level %d %s: box (%g,%g)-(%g,%g) would leave the bottom screen: scale %g"
                               " shift %g %g\n", (u32)dc_stats()->frames, (int)lv, k_fit_kind[k], g_info.fit_box[k][0],
                        g_info.fit_box[k][1], g_info.fit_box[k][2], g_info.fit_box[k][3], g_info.fit[k].s,
                        0.5f * g_info.fit[k].tx, 0.5f * g_info.fit[k].ty);
        }
    for (u32 t = 0; t < f->ntris; t++) {
        u32 p = f->tri_poly[t];
        if (p >= g_fl_cap) break;
        u8 fl = g_fl[p];
        if (!(fl & PVR_HUD)) continue;
        u32 k = pvr_hud_is_race(fl) ? PVR_HUD_FIT_RACE : (fl & PVR_HUD_GAUGE) ? PVR_HUD_FIT_GAUGE : pvr_hud_fit_kind_of(fl);
        for (int i = 0; i < 3; i++) {
            f32 x = f->verts[t * 3 + i].x, y = f->verts[t * 3 + i].y;
            pvr_hud_place(&g_info, p, fl, &x, &y);
            x *= 0.5f; y *= 0.5f;
            f32 *b = g_pb[l][k];
            if (!g_pb_n[l][k]) { b[0] = b[2] = x; b[1] = b[3] = y; }
            if (x < b[0]) b[0] = x;
            if (y < b[1]) b[1] = y;
            if (x > b[2]) b[2] = x;
            if (y > b[3]) b[3] = y;
            g_pb_n[l][k]++;
        }
    }
}

static void totals(const char *tag) {
    if (!g_txt) return;
    for (u32 l = 0; l < 64 && !strcmp(tag, "FINAL"); l++)
        for (u32 k = 0; k < PVR_HUD_FIT_KINDS; k++)
            if (g_pb_n[l][k])
                fprintf(g_txt, "%s   placed level %u %-12s box (%g,%g)-(%g,%g) vertices %llu moved-renders %llu%s\n", tag, l,
                        k_fit_kind[k], g_pb[l][k][0], g_pb[l][k][1], g_pb[l][k][2], g_pb[l][k][3], g_pb_n[l][k],
                        g_fit_n[l][k], g_pb[l][k][0] < 0 || g_pb[l][k][1] < 0 || g_pb[l][k][2] > 320 || g_pb[l][k][3] > 240
                        ? " OUTSIDE" : "");
    fprintf(g_txt, "%s renders %llu with-hud %llu hud-polys %llu fade-polys flagged %llu mirrored %llu\n", tag,
            g_tot_frames, g_hud_frames, g_tot_hud, g_tot_flagged, g_tot_mirrored);
    for (int e = 0; e < EL_N; e++)
        fprintf(g_txt, "%s   element %-16s polys: hud %llu top-hudtype %llu top-sprite %llu | renders: hud %llu"
                       " top-only %llu split %llu\n",
                tag, k_el_name[e], g_el[e].hud, g_el[e].cand_top, g_el[e].sprite_top, g_el[e].r_hud, g_el[e].r_top,
                g_el[e].r_mixed);
    fprintf(g_txt, "%s   boss gauge: renders found %llu with-name %llu label-kept %llu | polys gauge %llu label %llu |"
                   " GAUGEMISS %llu GAUGENEW %llu OVERLAP %llu\n",
            tag, g_r_gauge, g_r_name, g_r_gauge - g_r_name, g_gauge_polys, g_label_polys, g_gauge_miss, g_gauge_new,
            g_overlap);
    fflush(g_txt);
}

static void at_exit(void) { totals("FINAL"); }

/* Bottom-screen box of a placed rect. */
static void placed_box(u8 fl, const f32 *b, f32 *o) {
    f32 x0 = b[0], y0 = b[1], x1 = b[2], y1 = b[3];
    pvr_hud_place(&g_info, ~0u, fl, &x0, &y0);
    pvr_hud_place(&g_info, ~0u, fl, &x1, &y1);
    o[0] = 0.5f * x0; o[1] = 0.5f * y0; o[2] = 0.5f * x1; o[3] = 0.5f * y1;
}

static void box_add(f32 *acc, int *has, const f32 *b) {
    if (!*has) { memcpy(acc, b, 4 * sizeof(f32)); *has = 1; return; }
    if (b[0] < acc[0]) acc[0] = b[0];
    if (b[1] < acc[1]) acc[1] = b[1];
    if (b[2] > acc[2]) acc[2] = b[2];
    if (b[3] > acc[3]) acc[3] = b[3];
}

static int box_meet(const f32 *a, const f32 *b) { return a[0] < b[2] && b[0] < a[2] && a[1] < b[3] && b[1] < a[3]; }

/* ---- background picture and progress bar (bottom_c3d.c's order: picture, bar, HUD) ---- */

/* The pictures, indexed as the 3DS resolves them (bottom_c3d.c's g_bg_have): per level 0-63 the
 * level's (slot 0) and acts 0-7 (slots 1-8), plus the default. Each is looked up once, when first
 * wanted; only a file that exists and is valid gets pixels. */
typedef struct { int looked; u32 *px; } HostBg; /* px NULL: no such file (or not a valid one) */
static HostBg g_bgc[64][9], g_bgc_def;
static int g_nbgc, g_bar_on = 1, g_bottom_init, g_bg_last = -2; /* g_nbgc: pictures loaded */
static int g_bar_race, g_names = 1; /* the atlas holds the game's race bar (bilinear); place names on */
static const char *g_bg_dir;
static FILE *g_plog;
static u32 g_bar_atlas[BAR_ATLAS_W * BAR_ATLAS_H];
static u32 g_under[640 * 480];
static Froggy *g_frog; /* his model (NULL: off, or it could not be made) */
static int g_pictures = 1; /* SA_BOTTOM_PICTURES: the 3DS's bottom_bg */
static int g_bot_hud = 1; /* SA_BOTTOM_HUD: the HUD is on the bottom screen */

static void bottom_init(void) {
    if (g_bottom_init) return;
    g_bottom_init = 1;
    g_bg_dir = getenv("SA_BOTTOM_BG");
    if (getenv("SA_BOTTOM_PROGRESS")) g_bar_on = atoi(getenv("SA_BOTTOM_PROGRESS")) != 0;
    if (getenv("SA_BOTTOM_DIM")) { /* the 3DS's bottom_dim (percent, 10-100) */
        g_bg_dim = atoi(getenv("SA_BOTTOM_DIM"));
        if (g_bg_dim < 10 || g_bg_dim > 100) g_bg_dim = 100;
    }
    if (getenv("SA_PROGRESS_LOG") && !(g_plog = fopen(getenv("SA_PROGRESS_LOG"), "w")))
        fprintf(stderr, "SA_PROGRESS_LOG: cannot write %s\n", getenv("SA_PROGRESS_LOG"));
    if (getenv("SA_BOTTOM_NAMES")) g_names = atoi(getenv("SA_BOTTOM_NAMES")) != 0;
    if (getenv("SA_BOTTOM_RINGS")) g_pvr_hud_field_rings = atoi(getenv("SA_BOTTOM_RINGS")) != 0;
    if (getenv("SA_BOTTOM_GAME_BG")) g_game_bg = atoi(getenv("SA_BOTTOM_GAME_BG")) != 0;
    if (getenv("SA_BOTTOM_PICTURES")) g_pictures = atoi(getenv("SA_BOTTOM_PICTURES")) != 0;
    if (!g_pictures) g_game_bg = 0; /* Off: no picture at all */
    if (getenv("SA_BOTTOM_HUD")) g_bot_hud = atoi(getenv("SA_BOTTOM_HUD")) != 0;
    g_bar_race = bottom_bar_art(g_bar_atlas);
    if (!getenv("SA_BOTTOM_FROGGY") || atoi(getenv("SA_BOTTOM_FROGGY")) != 0) {
        char why[200];
        g_frog = froggy_load(why, sizeof why);
        printf("bottom: Froggy on Sand Hill and Big's stages: %s%s\n", g_frog ? "on" : "off: ", g_frog ? "" : why); /* g_txt may not be open yet */
    }
    if (g_txt) fprintf(g_txt, "BOTTOM race bar %s names %d rings %d\n", g_bar_race ? "the game's (MILESRACE.PRS)" : "drawn",
                       g_names, g_pvr_hud_field_rings);
    stage_progress_reset();
}

/* Atlas texel (fu, fv in texels, centres at .5) of the bar's atlas: bilinear (straight alpha, as the
 * PICA filters RGBA8) for the race bar, else nearest. */
static u32 bar_texel(f32 fu, f32 fv) {
    if (!g_bar_race) {
        int x = (int)fu, y = (int)fv;
        if (x < 0) x = 0;
        if (y < 0) y = 0;
        if (x >= BAR_ATLAS_W) x = BAR_ATLAS_W - 1;
        if (y >= BAR_ATLAS_H) y = BAR_ATLAS_H - 1;
        return g_bar_atlas[y * BAR_ATLAS_W + x];
    }
    f32 x = fu - 0.5f, y = fv - 0.5f;
    int x0 = (int)floorf(x), y0 = (int)floorf(y);
    f32 ax = x - (f32)x0, ay = y - (f32)y0, acc[4] = {0, 0, 0, 0};
    for (int k = 0; k < 4; k++) {
        int tx = x0 + (k & 1), ty = y0 + (k >> 1);
        if (tx < 0) tx = 0;
        if (ty < 0) ty = 0;
        if (tx >= BAR_ATLAS_W) tx = BAR_ATLAS_W - 1;
        if (ty >= BAR_ATLAS_H) ty = BAR_ATLAS_H - 1;
        u32 c = g_bar_atlas[ty * BAR_ATLAS_W + tx];
        f32 w = ((k & 1) ? ax : 1.0f - ax) * ((k >> 1) ? ay : 1.0f - ay);
        for (int ch = 0; ch < 4; ch++) acc[ch] += w * (f32)((c >> (8 * ch)) & 255);
    }
    u32 o = 0;
    for (int ch = 0; ch < 4; ch++) o |= (u32)(acc[ch] + 0.5f) << (8 * ch);
    return o;
}

/* Texel of picture pixel (x, y) in the 512x256 texture (bottom_info.h's layout). */
static u32 bg_texel(u32 x, u32 y) {
    y = BG_TEX_H - 1 - y;
    u32 m = (x & 1) | ((y & 1) << 1) | ((x & 2) << 1) | ((y & 2) << 2) | ((x & 4) << 2) | ((y & 4) << 3);
    return ((y >> 3) * (BG_TEX_W >> 3) + (x >> 3)) * 64 + m;
}

/* The slot of a picture id (bg_id_level, bg_id_act or BG_ID_DEFAULT), NULL outside the 3DS's range. */
static HostBg *bg_slot(int id) {
    if (id == BG_ID_DEFAULT) return &g_bgc_def;
    if (id < 0 || (id >> 4) >= 64 || (id & 15) > 8) return NULL;
    return &g_bgc[id >> 4][id & 15];
}

/* A .bg file as 320x240 ARGB, decoded once (NULL = missing or invalid, as the 3DS treats it). */
static const u32 *bg_get(int id) {
    HostBg *c = bg_slot(id);
    if (!c || !g_bg_dir) return NULL;
    if (c->looked) return c->px;
    c->looked = 1;
    char name[32], path[1024];
    bg_file_name(id, name, sizeof name);
    snprintf(path, sizeof path, "%s/%s", g_bg_dir, name);
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    static u8 buf[BG_HDR_SIZE + BG_DATA_SIZE + 1];
    size_t n = fread(buf, 1, sizeof buf, f);
    fclose(f);
    BgHeader h;
    memcpy(&h, buf, sizeof h);
    if (n < BG_HDR_SIZE || !bg_header_ok(&h, (u32)n)) {
        fprintf(stderr, "SA_BOTTOM_BG: %s is not a valid .bg file\n", path);
        return NULL;
    }
    c->px = (u32 *)malloc(BG_PIC_W * BG_PIC_H * 4);
    if (!c->px) return NULL;
    g_nbgc++;
    for (u32 y = 0; y < BG_PIC_H; y++)
        for (u32 x = 0; x < BG_PIC_W; x++) {
            u32 o = BG_HDR_SIZE + bg_texel(x, y) * 2 - BG_TEX_OFFSET, v = buf[o] | (buf[o + 1] << 8);
            u32 r = v >> 11, g = (v >> 5) & 63, b = v & 31; /* the PICA widens by bit replication */
            c->px[y * BG_PIC_W + x] = 0xFF000000u | (((r << 3) | (r >> 2)) << 16) | (((g << 2) | (g >> 4)) << 8) | ((b << 3) | (b >> 2));
        }
    return c->px;
}

/* The picture the scene wants, with the 3DS's fallbacks: the act's, the level's, the default, none. */
static int bg_resolve(void) {
    s32 lv, act;
    if (bottom_scene(&lv, &act) && lv >= 0 && lv < 64) {
        if (act >= 0 && act < 8 && bg_get(bg_id_act(lv, act))) return bg_id_act(lv, act);
        if (bg_get(bg_id_level(lv))) return bg_id_level(lv);
    }
    return bg_get(BG_ID_DEFAULT) ? BG_ID_DEFAULT : BG_ID_NONE;
}

/* Bottom screen under the HUD (picture, then the bar's quads with straight
 * alpha, as bottom_c3d.c blends them), at 2x for the 640x480 bottom render. */
static int build_underlay(u32 frame) {
    static u32 s[BG_PIC_W * BG_PIC_H];
    s32 lv, act;
    /* the 3DS: Froggy instead of the picture on Sand Hill, over it on Big's stages as Big; with Pictures Off the same
     * Froggy over black */
    int sc = g_frog && bottom_scene(&lv, &act) ? froggy_scene(lv, act, bottom_character()) : FROG_NONE;
    int frog = sc == FROG_SAND_HILL;
    int id = frog || !g_pictures ? BG_ID_NONE : bg_resolve();
    const u32 *pic = id != BG_ID_NONE ? bg_get(id) : NULL;
    for (u32 i = 0; i < BG_PIC_W * BG_PIC_H; i++) {
        u32 c = frog && g_pictures ? 0xFF000000u | FROG_BG_RGB : pic ? pic[i] : BOTTOM_CLEAR_ARGB;
        if (pic && g_bg_dim < 100) /* bottom_c3d.c: the picture times the vertex colour bottom_dim / 100 */
            c = 0xFF000000u | ((((c >> 16) & 255) * (u32)g_bg_dim / 100) << 16) | ((((c >> 8) & 255) * (u32)g_bg_dim / 100) << 8) |
                ((c & 255) * (u32)g_bg_dim / 100);
        s[i] = c;
    }
    if (sc != FROG_NONE) { /* his turn by the emulated clock (the 3DS's is the wall clock) */
        static FrogVert v[FROG_MAX_CORNERS];
        static f32 depth[BG_PIC_W * BG_PIC_H];
        f32 cx, cy, sz;
        memset(depth, 0, sizeof depth);
        froggy_place(g_bot_hud, &cx, &cy, &sz);
        u32 n = froggy_transform(g_frog, froggy_angle((u64)frame * 1001u / 60u), cx, cy, sz, v);
        frogsoft_draw(g_frog, v, n, s, depth);
    }
    u32 nq = 0;
    if (g_bar_on) {
        BarQuad q[BAR_MAX_QUADS];
        /* the 3DS's rule (pvr_c3d_game_race_bar) with the HUD on this screen: the game's race display, found in
         * one of the last PVR_HUD_RACE_HOLD renders, is the bar */
        nq = g_race_hold ? 0 : bottom_bar_quads(stage_progress(), q);
        for (u32 k = 0; k < nq; k++) {
            u32 t = q[k].tint, ta = t >> 24, tr = (t >> 16) & 255, tg = (t >> 8) & 255, tb = t & 255;
            for (int j = 0; j < q[k].h; j++)
                for (int i = 0; i < q[k].w; i++) {
                    int sx = q[k].x + i, sy = q[k].y + j;
                    if (sx < 0 || sy < 0 || sx >= BG_PIC_W || sy >= BG_PIC_H) continue;
                    u32 c = bar_texel((f32)q[k].u + ((f32)i + 0.5f) * (f32)q[k].uw / (f32)q[k].w,
                                      (f32)q[k].v + ((f32)j + 0.5f) * (f32)q[k].vh / (f32)q[k].h);
                    u32 a = ((c >> 24) * ta + 127) / 255;
                    if (!a) continue;
                    u32 r = (((c >> 16) & 255) * tr + 127) / 255, g = (((c >> 8) & 255) * tg + 127) / 255, b = ((c & 255) * tb + 127) / 255;
                    u32 d = s[sy * BG_PIC_W + sx];
                    r = (r * a + ((d >> 16) & 255) * (255 - a) + 127) / 255;
                    g = (g * a + ((d >> 8) & 255) * (255 - a) + 127) / 255;
                    b = (b * a + (d & 255) * (255 - a) + 127) / 255;
                    s[sy * BG_PIC_W + sx] = 0xFF000000u | (r << 16) | (g << 8) | b;
                }
        }
    }
    for (u32 y = 0; y < 480; y++)
        for (u32 x = 0; x < 640; x++) g_under[y * 640 + x] = s[(y >> 1) * BG_PIC_W + (x >> 1)];
    g_bg_last = id;
    return (int)nq;
}

/* The place name caption as bottom_c3d.c draws it (after the HUD, under the fades): the game's subtitle font from main
 * RAM, bilinear at 0.625, five black shadow copies then white, on the 2x bottom render. The fps text is
 * not modelled: the caption is placed as if it read "nn.n fps". */
static u8 g_cap_atlas[CAP_ATLAS_W * CAP_ATLAS_H];
static int g_cap_font; /* 0 not built yet, 1 built, -1 the table did not match (no caption) */

static f32 cap_alpha(f32 tu, f32 tv) {
    f32 x = tu - 0.5f, y = tv - 0.5f;
    int x0 = (int)floorf(x), y0 = (int)floorf(y);
    f32 ax = x - (f32)x0, ay = y - (f32)y0, a = 0.0f;
    for (int k = 0; k < 4; k++) {
        int tx = x0 + (k & 1), ty = y0 + (k >> 1);
        if (tx < 0 || ty < 0 || tx >= CAP_ATLAS_W || ty >= CAP_ATLAS_H) continue;
        a += ((k & 1) ? ax : 1.0f - ax) * ((k >> 1) ? ay : 1.0f - ay) * (f32)g_cap_atlas[ty * CAP_ATLAS_W + tx];
    }
    return a / 255.0f;
}

static void caption_composite(u32 dark) { /* dark: how black the fades over it are (0 to 255) */
    s32 lv, act;
    const char *nm = g_names && bottom_scene(&lv, &act) ? bottom_place_name(lv, act) : NULL;
    if (!nm) return;
    if (!g_cap_font) {
        g_cap_font = bottom_font_build(g_cap_atlas) ? 1 : -1;
        if (g_txt) fprintf(g_txt, "CAPTION font %s\n", g_cap_font > 0 ? "the game's subtitle font" : "table mismatch: none");
    }
    int w, h;
    u32 *px = (u32 *)pvr_soft_pixels(&w, &h);
    if (g_cap_font < 0 || w != 640 || h != 480) return;
    CapGlyph g[CAP_MAX];
    u32 n = bottom_caption_glyphs(nm, 320.0f - 4.0f - 8.0f * 16.0f, g);
    for (int pass = 0; pass < 6; pass++) {
        f32 dx = pass < 5 ? (f32)k_cap_shadow[pass].dx : 0.0f, dy = pass < 5 ? (f32)k_cap_shadow[pass].dy : 0.0f;
        f32 pa = pass < 5 ? (f32)k_cap_shadow[pass].a / 255.0f : 1.0f, c = pass < 5 ? 0.0f : 255.0f - (f32)dark;
        for (u32 i = 0; i < n; i++) {
            f32 x0 = g[i].x0 + dx, y0 = g[i].y0 + dy, sx = 24.0f / (g[i].x1 - g[i].x0), sy = 24.0f / (g[i].y1 - g[i].y0);
            for (int Y = (int)floorf(2.0f * y0); Y < (int)ceilf(2.0f * (y0 + g[i].y1 - g[i].y0)) && Y < 480; Y++)
                for (int X = (int)floorf(2.0f * x0); X < (int)ceilf(2.0f * (x0 + g[i].x1 - g[i].x0)) && X < 640; X++) {
                    if (X < 0 || Y < 0) continue;
                    f32 tu = (f32)g[i].u + (((f32)X + 0.5f) * 0.5f - x0) * sx, tv = (f32)g[i].v + (((f32)Y + 0.5f) * 0.5f - y0) * sy;
                    if (tu < (f32)g[i].u || tv < (f32)g[i].v || tu > (f32)g[i].u + 24.0f || tv > (f32)g[i].v + 24.0f) continue;
                    f32 a = cap_alpha(tu, tv) * pa;
                    if (a <= 0.0f) continue;
                    u32 d = px[Y * 640 + X], o = 0xFF000000u;
                    for (int ch = 0; ch < 3; ch++) {
                        f32 v = c * a + (f32)((d >> (8 * ch)) & 255) * (1.0f - a);
                        o |= (u32)(v + 0.5f) << (8 * ch);
                    }
                    px[Y * 640 + X] = o;
                }
        }
    }
}

/* Host main: after every emulated frame (with SA_HUD_SPLIT or SA_PROGRESS_LOG), as
 * pvr_c3d.c calls the tracker once per present. Reads main RAM only. */
/* SA_FLATSCAN=1: the 3DS's flat-picture rule (pvr_c3d.c poly_pic, config mipflat) over every render: the
 * translucent, textured polygons with a mip-mapped texture (TCW bit 31), counted as the rule sees them (every vertex
 * at one 1/w, exactly) and as screen-parallel within a relative 1/w spread of 1e-4; a line per render with any
 * polygon that is the second but not the first, and the first few such polygons in full. */
static void flat_scan(const PvrFrame *f, u32 fr) {
    static int on = -1;
    if (on < 0) on = getenv("SA_FLATSCAN") ? atoi(getenv("SA_FLATSCAN")) : 0;
    if (!on || !g_txt) return;
    u32 n_exact = 0, n_near = 0, n_3d = 0, shown = 0;
    for (u32 t0 = 0; t0 < f->ntris;) {
        const u32 pi = f->tri_poly[t0];
        u32 t1 = t0;
        while (t1 < f->ntris && f->tri_poly[t1] == pi) t1++;
        const PvrPoly *pp = &f->polys[pi];
        if (on == 2 && ((pp->isp >> 25) & 1) && f->frame_id % 300 == 0) { /* every textured polygon, in full */
            f32 lo = f->verts[t0 * 3].z, hi = lo, x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
            for (u32 v = t0 * 3; v < t1 * 3; v++) {
                const PvrVert *q = &f->verts[v];
                if (q->z < lo) lo = q->z;
                if (q->z > hi) hi = q->z;
                if (q->x < x0) x0 = q->x;
                if (q->x > x1) x1 = q->x;
                if (q->y < y0) y0 = q->y;
                if (q->y > y1) y1 = q->y;
            }
            fprintf(g_txt, "FLATPOLY frame %u render %u poly %u list %u tris %u box %.1f %.1f %.1f %.1f z %.9g..%.9g "
                           "pcw %08X isp %08X tsp %08X tcw %08X\n", fr, f->frame_id, pi, pp->list, t1 - t0,
                    (double)x0, (double)y0, (double)x1, (double)y1, (double)lo, (double)hi, pp->pcw, pp->isp, pp->tsp,
                    pp->tcw);
        }
        if (pp->list == PVR_LIST_TRANS && ((pp->isp >> 25) & 1) && (pp->tcw >> 31)) {
            f32 lo = f->verts[t0 * 3].z, hi = lo;
            int exact = 1;
            for (u32 v = t0 * 3; v < t1 * 3; v++) {
                const f32 z = f->verts[v].z;
                if (z != lo) exact = 0;
                if (z < lo) lo = z;
                if (z > hi) hi = z;
            }
            const f32 rel = hi > 0.0f ? (hi - lo) / hi : 1.0f;
            if (exact) n_exact++;
            else if (rel < 1e-4f) {
                n_near++;
                if (shown++ < 4)
                    fprintf(g_txt, "FLATNEAR frame %u render %u poly %u tris %u z %.9g..%.9g rel %.3g tcw %08X tsp %08X\n", fr,
                            f->frame_id, pi, t1 - t0, (double)lo, (double)hi, (double)rel, pp->tcw, pp->tsp);
            } else n_3d++;
        }
        t0 = t1;
    }
    if (n_near || f->frame_id % 60 == 0)
        fprintf(g_txt, "FLATSCAN frame %u render %u exact %u near %u other %u\n", fr, f->frame_id, n_exact, n_near, n_3d);
}

/* SA_HUD_MEET=PERCENT: every render, the HUD on top at that size: a line for each textured rectangle on whole pixels of the
 * game's sprite routine, at whatever depth, that stays where the game draws it (not tagged: a display the classifier does
 * not know, a title, a panel) and that an enlarged kind lies on while it did not at today's size. Each place of a level
 * once. */
static void top_meets(const PvrFrame *f, u32 fr) {
    static int pc = -1;
    static struct { u32 lv, k; f32 b[4]; } seen[512];
    static u32 nseen;
    if (pc < 0) pc = getenv("SA_HUD_MEET") ? atoi(getenv("SA_HUD_MEET")) : 0;
    if (pc <= 100 || !g_txt || !f->ntris) return;
    PvrHudTop plan;
    pvr_hud_top_plan(f->verts, f->tri_poly, f->ntris, g_fl, g_fl_cap, 640.0f, 480.0f, (f32)pc / 100.0f, &plan);
    for (u32 t = 0; plan.mask && t + 1 < f->ntris; t++) {
        const u32 p = f->tri_poly[t];
        f32 b[4], z, o[4];
        int cand;
        if ((t && f->tri_poly[t - 1] == p) || f->tri_poly[t + 1] != p || (t + 2 < f->ntris && f->tri_poly[t + 2] == p) ||
            p >= g_fl_cap || (g_fl[p] & PVR_HUD) || !pvr_hud_rect_info(f, t, b, &z, &cand))
            continue;
        const PvrPoly *pp = &f->polys[p]; /* translucent, textured, flat, no offset colour, not additive: as the HUD's */
        if (pp->list != PVR_LIST_TRANS || (pp->pcw & 0x7Fu) != 0x28u || (pp->tsp >> 26) == (4u << 3 | 1u)) continue;
        int whole = 1;
        for (int k = 0; k < 4; k++) whole &= b[k] == (f32)(s32)b[k];
        if (!whole) continue;
        for (u32 k = 0; k < PVR_HUD_FIT_KINDS; k++) {
            if (!((plan.mask >> k) & 1u) || pvr_hud_top_meet(plan.box[k], b)) continue;
            pvr_hud_top_scaled_box(&plan, k, plan.s[k], o);
            if (!pvr_hud_top_meet(o, b)) continue;
            s32 lv;
            pvr_hud_boss_name(&lv);
            u32 i = 0;
            while (i < nseen && !(seen[i].lv == (u32)lv && seen[i].k == k && !memcmp(seen[i].b, b, sizeof b))) i++;
            if (i < nseen || nseen == 512) continue;
            seen[nseen].lv = (u32)lv, seen[nseen].k = k;
            memcpy(seen[nseen++].b, b, sizeof b);
            fprintf(g_txt, "TOPMEET frame %u level %d lstate %X kind %u %.0f %.0f %.0f %.0f lies on %.0f %.0f %.0f %.0f 1/w %.4f"
                           " tcw %08X\n", fr, lv, sa_rd16(SA_V_LSTATE), k, (double)o[0], (double)o[1], (double)o[2],
                    (double)o[3], (double)b[0], (double)b[1], (double)b[2], (double)b[3], (double)z, pp->tcw);
        }
    }
}

/* SA_HUD_TOP_SCALE: the whole top picture, HUD included, at today's size and at each scale asked for (percent) */
static void top_scaled_dumps(const PvrFrame *f, u32 fr) {
    const char *e = getenv("SA_HUD_TOP_SCALE");
    if (!e || !*e) return;
    static PvrVert *sv;
    static u32 scap;
    if (f->ntris * 3 > scap) { scap = f->ntris * 3 * 2; sv = (PvrVert *)host_realloc(sv, (size_t)scap * sizeof(PvrVert)); }
    char fname[96];
    pvr_soft_render(f);
    snprintf(fname, sizeof fname, "build/host/hud_%05u_top100.ppm", fr);
    pvr_soft_dump(fname);
    for (const char *q = e; *q;) {
        int pc = atoi(q);
        if (pc > 100 && f->ntris) {
            PvrHudTop plan;
            pvr_hud_top_plan(f->verts, f->tri_poly, f->ntris, g_fl, g_fl_cap, 640.0f, 480.0f, (f32)pc / 100.0f, &plan);
            memcpy(sv, f->verts, (size_t)f->ntris * 3 * sizeof(PvrVert));
            for (u32 t = 0; t < f->ntris; t++) {
                u32 p = f->tri_poly[t];
                u8 fl = p < g_fl_cap ? g_fl[p] : 0;
                for (int k = 0; k < 3; k++) pvr_hud_top_place(&plan, fl, &sv[t * 3 + k].x, &sv[t * 3 + k].y);
            }
            PvrFrame tmp = *f;
            tmp.verts = sv;
            pvr_soft_render(&tmp);
            snprintf(fname, sizeof fname, "build/host/hud_%05u_top%03d.ppm", fr, pc);
            pvr_soft_dump(fname);
            for (u32 k = 0; g_txt && k < PVR_HUD_FIT_KINDS; k++)
                if ((plan.mask >> k) & 1u)
                    fprintf(g_txt, "TOP frame %u scale %d kind %u box %.0f %.0f %.0f %.0f anchor %.0f %.0f s %.2f\n", fr,
                            pc, k, (double)plan.box[k][0], (double)plan.box[k][1], (double)plan.box[k][2],
                            (double)plan.box[k][3], (double)plan.ax[k], (double)plan.ay[k], (double)plan.s[k]);
        }
        while (*q && *q != ',') q++;
        if (*q == ',') q++;
    }
}

void hud_split_frame(u32 frame) {
    bottom_init();
    if (!g_bar_on && !g_plog) return;
    stage_progress_update();
    if (!g_plog) return;
    const StageProgress *s = stage_progress();
    static StageProgress last;
    static int have;
    int newroute = !have || s->npts != last.npts || s->level != last.level || s->act != last.act || s->kind != last.kind ||
                   s->ncp != last.ncp || s->goal != last.goal;
    if (newroute || s->visible != last.visible || s->frac != last.frac || s->raw != last.raw || s->seg != last.seg ||
        s->floor_pt != last.floor_pt || memcmp(s->pos, last.pos, sizeof s->pos)) {
        u32 ls = 0;
        memcpy(&ls, g_ram + 0x007492F4u, 2);
        fprintf(g_plog, "%u vis %d lv %d act %d ch %d frac %.4f raw %.4f seg %d floor %d ncp %u goal %d ls %X pos %.1f %.1f %.1f",
                frame, s->visible, (int)s->level, (int)s->act, (int)s->character, (double)s->frac, (double)s->raw,
                (int)s->seg, (int)s->floor_pt, s->ncp, s->goal, ls & 0xFFFF, (double)s->pos[0], (double)s->pos[1],
                (double)s->pos[2]);
        if (newroute) {
            fprintf(g_plog, " route %u %s cps", s->npts, s->kind ? s->kind : "none");
            for (u32 i = 0; i < s->ncp; i++) fprintf(g_plog, " %.4f", (double)s->cp[i]);
            if (s->route && s->npts) { /* the route itself, for plots */
                fprintf(g_plog, "\n# route %d %d:", (int)s->level, (int)s->act);
                for (u32 i = 0; i < s->npts; i++)
                    fprintf(g_plog, " %.0f %.0f %.0f", (double)s->route[3 * i], (double)s->route[3 * i + 1], (double)s->route[3 * i + 2]);
            }
        }
        fprintf(g_plog, "\n");
        last = *s;
        have = 1;
    }
}

/* The bottom screen's darkness (pvr_hud_dark), stepped at every render as the 3DS's render job does; the state from the
 * snapshot. Returns how dark it is; the game's own fades do it where they are copied over its HUD, else black is laid. */
static int hud_below(u32 nh) { return nh && g_bot_hud; }
static int g_dark_log;
static u32 change_of_place(const PvrFrame *f, u32 fr, u32 nh) {
    static u32 st, last[6] = {~0u};
    PvrHudSnap s;
    pvr_hud_snapshot(&s, f->frame_id, 0, 0);
    const u32 d = pvr_hud_dark(&st, nh > 0, g_info.black, &s), dark = hud_below(nh) ? g_info.black : d;
    s32 lv, act;
    const int in = bottom_scene(&lv, &act);
    const u32 now[6] = {s.lstate, in ? (u32)(lv * 16 + act) : ~0u, nh > 0, g_info.black, d, dark};
    if (g_dark_log && g_txt && memcmp(now, last, sizeof now))
        fprintf(g_txt, "DARK frame %u level %d act %d lstate %X hud %d top %u laid %u bottom %u polys %u\n", fr,
                in ? lv : -1, in ? act : -1, s.lstate, nh > 0, g_info.black, hud_below(nh) ? 0 : d, dark,
                pvr_frame_npolys(f));
    memcpy(last, now, sizeof last);
    return dark;
}

/* Black of this alpha over the bottom image, as pvr_c3d.c's hud_black. */
static void black_composite(u32 alpha) {
    int w, h;
    u32 *px = (u32 *)pvr_soft_pixels(&w, &h);
    if (!alpha) return;
    for (int i = 0; i < w * h; i++) {
        u32 d = px[i], o = 0xFF000000u;
        for (int s = 0; s < 24; s += 8) o |= ((((d >> s) & 255u) * (255u - alpha) + 127u) / 255u) << s;
        px[i] = o;
    }
}

void hud_split_hook(const PvrFrame *f) {
    static int init;
    if (!init) {
        init = 1;
        g_every = atoi(getenv("SA_HUD_SPLIT"));
        g_fast = env_on("SA_HUD_FAST");
        g_pvr_hud_gauge_center = getenv("SA_HUD_GAUGE") && !strcmp(getenv("SA_HUD_GAUGE"), "center");
        g_pvr_hud_boss_name = getenv("SA_HUD_NAME") && atoi(getenv("SA_HUD_NAME")) > 0; /* default: the game's label */
        g_at = getenv("SA_HUD_AT");
        g_list = getenv("SA_HUD_LIST");
        g_flags_log = env_on("SA_HUD_FLAGS");
        g_dark_log = env_on("SA_HUD_DARK");
        g_txt = fopen("build/host/hud_split.txt", "w");
        atexit(at_exit);
    }
    u32 fr = (u32)dc_stats()->frames;
    flat_scan(f, fr);
    u32 np = pvr_frame_npolys(f);
    if (np + 1 > g_fl_cap) { g_fl_cap = np * 2 + 1; g_fl = (u8 *)host_realloc(g_fl, g_fl_cap); }
    u32 nh = pvr_hud_classify(f, g_fl, g_fl_cap, &g_info);
    if (nh) {
        s32 lv;
        pvr_hud_boss_name(&lv);
        placed_audit(f, lv);
        top_meets(f, fr);
    }
    g_race_hold = g_info.race ? PVR_HUD_RACE_HOLD : g_race_hold ? g_race_hold - 1 : 0;
    const u32 dark = change_of_place(f, fr, nh);
    if (g_flags_log && g_txt) { /* SA_HUD_FLAGS: every render's tags apart from the race display's */
        u32 h = 2166136261u, nt = 0, nr = 0;
        for (u32 i = 0; i < np && i < g_fl_cap; i++) {
            if (!g_fl[i]) continue;
            if (pvr_hud_is_race(g_fl[i])) { nr++; continue; }
            h = (h ^ i) * 16777619u;
            h = (h ^ g_fl[i]) * 16777619u;
            nt++;
        }
        const StageProgress *sp = stage_progress();
        fprintf(g_txt, "FLAGS frame %u render %u tagged %u hash %08X race %u synthcol %08X sp %d %d hold %u\n",
                (u32)dc_stats()->frames, f->frame_id, nt, h, nr, g_info.nsynth ? g_info.synth[0].col : 0u,
                sp->visible, sp->race, g_race_hold);
    }
    u32 nm = 0, n_else_cand = 0;
    int el_hud[EL_N] = {0}, el_top[EL_N] = {0};
    static u32 prev_fr; /* frame of the previous render */
    int list = in_list(g_list, prev_fr, fr), at = in_list(g_at, prev_fr, fr);
    prev_fr = fr;
    int name = pvr_hud_name_shown(&g_info);
    /* placed boxes: 0 gauge as drawn (+ name), 1-4 the other HUD by corner zone; and each piece's own box */
    f32 pb[5][4] = {{0}};
    int pb_has[5] = {0};
    static f32 piece[128][4];
    static u8 piece_gauge[128];
    u32 npiece = 0;
    for (u32 t = 0; t < f->ntris;) { /* audit: every flat translucent rect, by element */
        u32 p = f->tri_poly[t], t1 = t + 1;
        while (t1 < f->ntris && f->tri_poly[t1] == p) t1++;
        u8 fl = p < g_fl_cap ? g_fl[p] : 0;
        if (fl & PVR_HUD_MIRROR) nm++;
        f32 b[4], z;
        int cand;
        if (t1 - t == 2 && f->polys[p].list == PVR_LIST_TRANS && pvr_hud_rect_info(f, t, b, &z, &cand)) {
            int e = element_of(b);
            const PvrPoly *pp = &f->polys[p];
            if (fl & PVR_HUD) {
                g_el[e].hud++;
                el_hud[e] = 1;
                if (e >= N_KNOWN && g_txt)
                    fprintf(g_txt, "NEWRECT frame %u poly %u (%g,%g)-(%g,%g) z %.6g pcw %08X tsp %08X tcw %08X\n", fr, p,
                            b[0], b[1], b[2], b[3], z, pp->pcw, pp->tsp, pp->tcw);
                if (fl & PVR_HUD_GAUGE) g_gauge_polys++;
                if (pvr_hud_is_label(fl)) g_label_polys++;
                if (g_info.gauge && e == EL_GAUGE && !(fl & PVR_HUD_GAUGE)) {
                    g_gauge_miss++;
                    if (g_txt && g_gauge_miss <= 200)
                        fprintf(g_txt, "GAUGEMISS frame %u poly %u (%g,%g)-(%g,%g) z %.6g tcw %08X\n", fr, p, b[0], b[1],
                                b[2], b[3], z, pp->tcw);
                }
                if ((fl & PVR_HUD_GAUGE) && e != EL_GAUGE) {
                    g_gauge_new++;
                    if (g_txt && g_gauge_new <= 200)
                        fprintf(g_txt, "GAUGENEW frame %u poly %u (%g,%g)-(%g,%g) z %.6g tcw %08X\n", fr, p, b[0], b[1],
                                b[2], b[3], z, pp->tcw);
                }
                if (!(name && pvr_hud_is_label(fl)) && !pvr_hud_is_race(fl)) { /* the race display: its own place */
                    f32 o[4];
                    placed_box(fl, b, o);
                    int k = (fl & PVR_HUD_GAUGE) ? 0 : 1 + ((fl & PVR_HUD_RIGHT) ? 1 : 0) + ((fl & PVR_HUD_LOW) ? 2 : 0);
                    box_add(pb[k], &pb_has[k], o);
                    if (npiece < 128) memcpy(piece[npiece], o, sizeof o), piece_gauge[npiece++] = !k;
                }
            } else if (cand) {
                g_el[e].cand_top++;
                el_top[e] = 1;
                if (e < N_KNOWN && g_txt)
                    fprintf(g_txt, "MISS frame %u poly %u (%g,%g)-(%g,%g) z %.6g pcw %08X tsp %08X tcw %08X\n", fr, p, b[0],
                            b[1], b[2], b[3], z, pp->pcw, pp->tsp, pp->tcw);
            } else if ((pp->isp >> 25) & 1) {
                g_el[e].sprite_top++; /* textured flat rect left on top (titles, subtitles, flare, popups) */
                if (e != EL_ELSE) el_top[e] = 1;
                static unsigned n_ts;
                if (e < N_KNOWN && g_txt && n_ts++ < 3000)
                    fprintf(g_txt, "TOPSPRITE frame %u el %s poly %u (%g,%g)-(%g,%g) z %.6g pcw %08X isp %08X tsp %08X tcw %08X\n",
                            fr, k_el_name[e], p, b[0], b[1], b[2], b[3], z, pp->pcw, pp->isp, pp->tsp, pp->tcw);
            }
            if (e == EL_ELSE && cand) n_else_cand++;
            if (list && g_txt && (cand || (fl & PVR_HUD))) {
                const PvrVert *v = &f->verts[t * 3];
                f32 u0 = v[0].u, u1 = v[0].u, v0 = v[0].v, v1 = v[0].v;
                for (int k = 1; k < 6; k++) {
                    if (v[k].u < u0) u0 = v[k].u;
                    if (v[k].u > u1) u1 = v[k].u;
                    if (v[k].v < v0) v0 = v[k].v;
                    if (v[k].v > v1) v1 = v[k].v;
                }
                fprintf(g_txt, "LIST frame %u poly %u fl %02X el %s (%g,%g)-(%g,%g) z %.6g uv (%.6g,%.6g)-(%.6g,%.6g) col %08X"
                               " pcw %08X tsp %08X tcw %08X\n",
                        fr, p, fl, k_el_name[e], b[0], b[1], b[2], b[3], z, u0, v0, u1, v1, v[0].col, pp->pcw, pp->tsp,
                        pp->tcw);
            }
        }
        t = t1;
    }
    g_tot_frames++;
    g_tot_hud += nh;
    g_tot_flagged += nm;
    if (nh) {
        g_hud_frames++;
        g_tot_mirrored += nm; /* as on the 3DS: fades are mirrored only over a HUD */
    }
    for (int e = 0; e < EL_N; e++) {
        if (el_hud[e]) g_el[e].r_hud++;
        if (el_top[e] && !el_hud[e]) g_el[e].r_top++;
        if (el_top[e] && el_hud[e]) g_el[e].r_mixed++;
    }
    /* boss gauge: state changes, and the placed boxes */
    f32 nbox[4] = {0, 0, 0, 0};
    f32 nx = 0.0f, ny = 0.0f, ns = 0.0f;
    if (g_info.gauge) {
        g_r_gauge++;
        if (name) {
            g_r_name++;
            u32 len = pvr_hud_name_place(&g_info, &nx, &ny, &ns);
            nbox[0] = nx; nbox[1] = ny;
            nbox[2] = nx + (f32)len * 8.0f * ns + 1.0f; nbox[3] = ny + 8.0f * ns + 1.0f; /* + shadow */
            box_add(pb[0], &pb_has[0], nbox);
        }
        int bad = 0;
        static const f32 screen[4] = {0.0f, 0.0f, 320.0f, 240.0f};
        if (pb_has[0] && (pb[0][0] < screen[0] || pb[0][1] < screen[1] || pb[0][2] > screen[2] || pb[0][3] > screen[3])) bad = 1;
        /* piece by piece: the boxes of a long gauge and of the time and rings together meet where nothing touches */
        for (u32 i = 0; i < npiece; i++)
            for (u32 k = 0; k < npiece && !piece_gauge[i]; k++)
                if (piece_gauge[k] && box_meet(piece[i], piece[k])) bad = 1;
        for (u32 i = 0; i < npiece && name; i++)
            if (!piece_gauge[i] && box_meet(piece[i], nbox)) bad = 1;
        if (bad) {
            g_overlap++;
            if (g_txt && g_overlap <= 200)
                fprintf(g_txt, "OVERLAP frame %u gauge+name (%g,%g)-(%g,%g) TL %d (%g,%g)-(%g,%g) TR %d BL %d (%g,%g)-(%g,%g) BR %d\n", fr,
                        pb[0][0], pb[0][1], pb[0][2], pb[0][3], pb_has[1], pb[1][0], pb[1][1], pb[1][2], pb[1][3], pb_has[2],
                        pb_has[3], pb[3][0], pb[3][1], pb[3][2], pb[3][3], pb_has[4]);
        }
    }
    {
        static int last_g = -1;
        static s32 last_lv = -2;
        static f32 last_box[4], last_gb[4];
        int changed = g_info.gauge != last_g || (g_info.gauge && (g_info.level != last_lv || memcmp(last_box, g_info.box, sizeof last_box) ||
                                                                   (pb_has[0] && memcmp(last_gb, pb[0], sizeof last_gb))));
        if (changed && g_txt) {
            if (g_info.gauge)
                fprintf(g_txt, "GAUGE frame %u found 1 level %d name %s box (%g,%g)-(%g,%g) placed+name (%g,%g)-(%g,%g)"
                               " name at (%g,%g) scale %g | TL (%g,%g)-(%g,%g) BL (%g,%g)-(%g,%g)\n",
                        fr, (int)g_info.level, g_info.name ? g_info.name : "(none: label kept)", g_info.box[0], g_info.box[1],
                        g_info.box[2], g_info.box[3], pb[0][0], pb[0][1], pb[0][2], pb[0][3], nx, ny, ns, pb[1][0], pb[1][1],
                        pb[1][2], pb[1][3], pb[3][0], pb[3][1], pb[3][2], pb[3][3]);
            else
                fprintf(g_txt, "GAUGE frame %u found 0\n", fr);
        }
        last_g = g_info.gauge;
        last_lv = g_info.level;
        memcpy(last_box, g_info.box, sizeof last_box);
        if (pb_has[0]) memcpy(last_gb, pb[0], sizeof last_gb);
    }
    static u32 last_nh = ~0u, last_nm = ~0u, last_ec = ~0u;
    if (g_txt && (nh != last_nh || nm != last_nm || n_else_cand != last_ec))
        fprintf(g_txt,
                "frame %u render %u polys %u hud %u mirror %u [time %d lives %d gauge %d race %d] hudtype-on-top %u\n",
                fr, f->frame_id, np, nh, nm, el_hud[EL_TIME], el_hud[EL_LIVES], el_hud[EL_GAUGE], el_hud[EL_RACE],
                n_else_cand);
    last_nh = nh;
    last_nm = nm;
    last_ec = n_else_cand;

    static u32 last_dump = ~0u;
    int dump = (g_every > 0 && (last_dump == ~0u || fr / (u32)g_every != last_dump / (u32)g_every)) || at;
    if (dump) {
        last_dump = fr;
        char fname[96];
        for (int i = 0; i < 400 * 480; i++) g_ds[i] = 0;
        render_part(f, 0);
        snprintf(fname, sizeof(fname), "build/host/hud_%05u_top.ppm", fr);
        pvr_soft_dump(fname);
        blit_half(40, 0);
        top_scaled_dumps(f, fr);
        bottom_init();
        /* the game's menu picture, as on the 3DS: unless switched off or a default.bg takes its place */
        int pic = g_info.under || g_info.nsynth;
        if (pic && (!g_game_bg || (g_bg_dir && bg_get(BG_ID_DEFAULT)))) {
            for (u32 i = 0; i < np && i < g_fl_cap; i++) g_fl[i] &= (u8)~(PVR_HUD_UNDER | PVR_HUD_MESH);
            g_info.under = g_info.nsynth = 0;
            pic = 0;
        }
        if ((!nh && !pic) || !g_bot_hud) /* as on the 3DS: fades are copied only over a HUD (or the menu picture); else `dark` */
            memset(g_fl, 0, np < g_fl_cap ? np : g_fl_cap);
        int nq = build_underlay(fr);
        g_nxq = pvr_hud_field_rings(f->frame_id, g_xq); /* the extra sprites, as pvr_c3d.c's hud_extra */
        u32 texid;
        s32 mx, my;
        if (bottom_bar_marker(stage_progress(), &texid, &mx, &my) &&
            pvr_hud_sprite(texid, (f32)mx, (f32)my, 32.0f, 32.0f, &g_xq[g_nxq]))
            g_nxq++;
        if (!g_bot_hud) g_nxq = 0;
        g_pvr_soft_underlay = g_under;
        render_part(f, 1);
        g_pvr_soft_underlay = NULL;
        if (!hud_below(nh)) black_composite(dark);
        caption_composite(dark);
        snprintf(fname, sizeof(fname), "build/host/hud_%05u_bot.ppm", fr);
        pvr_soft_dump(fname);
        blit_half(40, 240);
        snprintf(fname, sizeof(fname), "build/host/ds_%05u.ppm", fr);
        write_ds(fname);
        if (g_txt) {
            char bn[32] = "none";
            if (g_bg_last != BG_ID_NONE) bg_file_name(g_bg_last, bn, sizeof bn);
            fprintf(g_txt,
                    "DUMP frame %u hud %u mirror %u bg %s bar %d quads %d frac %.4f "
                    "menu-picture tiles %u title-quads %u synthcol %08X race %u\n",
                    fr, nh, nm, bn, stage_progress()->visible, nq, (double)stage_progress()->frac, g_info.under,
                    g_info.nsynth, g_info.nsynth ? g_info.synth[0].col : 0u, g_info.race);
        }
    }
    if (!g_fast || dump) pvr_soft_render(f); /* last: VRAM as without the split */
    if (g_tot_frames % 500 == 0) totals("TOTAL");
}

#pragma once
/* What the 3DS bottom screen shows besides the game's HUD (rendering only:
 * main RAM is read, never written, so replays and state hashes do not change):
 *
 *  - the background picture for the current scene (bottom_scene), loaded by
 *    the renderers from sdmc:/3ds/sarecomp/bottom/ (3DS, bottom_c3d.c) or
 *    SA_BOTTOM_BG=dir (host model, hud_split.c), files made by tools/packaging/mkbottom.py;
 *  - the stage progress bar (stage_progress_*): where the player is between
 *    the stage's start and its goal, from the game's own data (start-position
 *    tables, the loaded SET list's save points, goal and course objects such
 *    as rings and dash panels, Tails' race paths, the restart record), and its
 *    look (bottom_bar_*), one set of 1:1 sprite quads from a small atlas both
 *    renderers draw the same way.
 * See bottom_info.c for the game variables and the method. */
#include "core/types.h"

/* ---- background pictures ------------------------------------------------------------ */

/* .bg file (tools/packaging/mkbottom.py): a 64-byte header, then the picture as the
 * PICA200 samples it: RGB565 texels of a 512x256 texture in 8x8 Morton tiles,
 * image row y (from the top) at memory row 255 - y (pvr_c3d.c's layout). The
 * 320x240 picture fills memory tile rows 2-31, so the payload is those rows
 * (BG_DATA_SIZE bytes), to be read straight to BG_TEX_OFFSET of the texture;
 * texture coordinates (0, 0)-(320/512, 240/256) cover the picture. */
#define BG_PIC_W 320
#define BG_PIC_H 240
#define BG_TEX_W 512
#define BG_TEX_H 256
#define BG_HDR_SIZE 64
#define BG_TEX_OFFSET 16384u /* 2 tile rows x 64 tiles x 64 texels x 2 bytes */
#define BG_DATA_SIZE 245760u /* 30 tile rows */
typedef struct BgHeader {   /* little-endian, at offset 0 of the file */
    char magic[4];          /* "SABG" */
    u16 version;            /* 1 */
    u16 format;             /* 1 = RGB565 tiled as above */
    u16 pic_w, pic_h;       /* 320, 240 */
    u16 tex_w, tex_h;       /* 512, 256 */
    u32 data_offset;        /* BG_HDR_SIZE */
    u32 data_size;          /* BG_DATA_SIZE */
    u32 tex_offset;         /* BG_TEX_OFFSET */
    u16 dim_permille;       /* brightness factor used (informational) */
    u8 pad[2];
    char label[32];         /* what it is for (informational) */
} BgHeader;
int bg_header_ok(const BgHeader *h, u32 file_size); /* file_size 0 = not checked */

/* The picture the current scene wants. Returns 1 with SA's level number and
 * act (0-based, the game's index) in a level that can have its own picture,
 * also during a story cutscene (an event) inside that level; 0 for the
 * default picture: title screen and menus, logos and movies, story start,
 * unknown level numbers. */
int bottom_scene(s32 *level, s32 *act);
/* The character being played (the game's current character, 0x8C749308: 0 Sonic, 2 Tails, 3 Knuckles, 5 Amy,
 * 6 E-102, 7 Big). Reads main RAM only. */
s32 bottom_character(void);

/* ---- place name caption ------------------------------------------------------------- */

/* The caption for a level and act (shown with the level's picture,
 * bottom_scene): an adventure field's area the game names stands alone
 * (place_names.h: "Eggman's base"); else scene_level_name's name, no act,
 * with one name per place: "Egg Carrier" (29, 32), "Sky Chase" (36, 37),
 * "Chao Garden" (39-41). NULL if none. A static string: the same place gives
 * the same pointer (the renderers redraw when it changes). */
const char *bottom_place_name(s32 level, s32 act);

/* The game's subtitle font (1ST_READ.BIN's data in main RAM: 24x24 1-bit
 * glyphs, codes 0x20-0x7E) as an A8 atlas, row 0 at the top, row-major:
 * glyph c in the 24x24 cell at (CAP_CELL * (k % CAP_PER_ROW), CAP_CELL *
 * (k / CAP_PER_ROW)), k = c - 0x20, with a 1-texel empty gap right and below
 * (bilinear filtering does not bleed). Returns 0 (atlas untouched) if the
 * glyph table's CRC is not the PAL disc's or a width is out of range: the
 * renderers then use another font. Reads main RAM only. */
#define CAP_ATLAS_W 512
#define CAP_ATLAS_H 128
#define CAP_CELL 25
#define CAP_PER_ROW 20
int bottom_font_build(u8 *a8);

/* The caption's glyphs in the game's font: bottom-screen rect (scale 0.625 of
 * the 24-px cells, advance = width + 3, space 15, as the subtitles), atlas
 * cell (u, v: its top-left texel). Bottom-left: from x CAP_X, capitals' baseline at
 * y 233, or one line (18 px) higher when the caption would come within 6 px
 * of the fps text starting at fps_x. Needs bottom_font_build's widths in RAM
 * (call after it succeeded). Returns the number of glyphs (spaces have none). */
#define CAP_MAX 32
#define CAP_X 8.0f       /* the caption's left edge */
typedef struct CapGlyph { f32 x0, y0, x1, y1; s16 u, v; } CapGlyph;
u32 bottom_caption_glyphs(const char *s, f32 fps_x, CapGlyph *g);
/* The soft shadow under it: 5 black copies offset (dx, dy) with alpha a,
 * drawn in this order, then the white text. */
static const struct { s8 dx, dy; u8 a; } k_cap_shadow[5] = {
    {2, 2, 110}, {2, 1, 89}, {1, 2, 110}, {0, 1, 89}, {1, 1, 199}};

/* File names, in the order the renderers try them: "lvLLaA.bg" (that act),
 * "lvLL.bg" (the level), "default.bg". */
#define BG_ID_DEFAULT 0xFFF0
#define BG_ID_NONE (-1)
static inline int bg_id_level(s32 level) { return (int)(level << 4); }
static inline int bg_id_act(s32 level, s32 act) { return (int)((level << 4) | (act + 1)); }
void bg_file_name(int id, char *out, u32 n); /* id from bg_id_*() or BG_ID_DEFAULT */

/* ---- stage progress ---------------------------------------------------------------- */

#define SP_MAX_CP 24
typedef struct StageProgress {
    int visible;          /* draw the bar */
    s32 level, act, character;
    f32 frac;             /* the player's progress, 0 (start) .. 1 (goal) */
    u32 ncp;              /* save points on the course, in course order */
    f32 cp[SP_MAX_CP];    /* their places on the bar (0..1) */
    int goal;             /* 1: the goal's place is known; 0: the route's end is a guess (shown as 95% until the results) */
    int race;             /* Tails on his race's path: the game draws its own race display (bottom_bar_game_race) */
    /* diagnostics (host log) */
    f32 raw;              /* this frame's measured progress before the hold rules */
    s32 seg, floor_pt;    /* route segment the player is on; where the game would restart: 0 start, k save point k */
    f32 pos[3];           /* the player's position */
    u32 npts;             /* route points (start, course objects, save points, goal or guessed end) */
    const f32 *route;     /* npts x, y, z triples */
    const char *kind;     /* how the route was made: "course", "course, end guessed", "race path" */
} StageProgress;

/* Once per emulated frame, between frames (reads main RAM only). */
void stage_progress_update(void);
const StageProgress *stage_progress(void);
void stage_progress_reset(void);

/* ---- the bar's look ------------------------------------------------------------------ */

/* Atlas (ARGB8888, straight alpha, row 0 at the top) with every piece of the
 * bar; bottom_bar_art() fills it once. Preferably the game's own race bar
 * from Tails' stages (MILESRACE.PRS read from the disc with gd_read_file,
 * outside the disc counters: call it before the read-ahead worker starts):
 * returns 1 and the quads use it (draw it with bilinear filtering); else
 * (no disc, a file that does not decode) 0 and the drawn bar (nearest). */
#define BAR_ATLAS_W 256
#define BAR_ATLAS_H 64
int bottom_bar_art(u32 *argb);

/* One sprite: screen rect (bottom-screen pixels, 320x240, x right, y down)
 * showing the atlas rect (u, v, uw x vh) stretched over it, colour
 * multiplied by tint (ARGB). */
typedef struct BarQuad {
    s16 x, y, w, h;
    s16 u, v, uw, vh;
    u32 tint;
} BarQuad;
#define BAR_MAX_QUADS (8 + SP_MAX_CP)
/* The bar for this progress state, back to front; 0 quads when hidden. The
 * bar lies in the free band between the top HUD elements (TIME/rings, the
 * boss gauge: y < 88) and the lives (y >= 160), x 32-298. The game's race
 * bar: 'tailsplay_bg' stretched to (32,128)-(288,144) and the playing
 * character's head 64x64 centred at (32 + 255 * progress, 120): Sonic's and
 * Tails' from MILESRACE; the others get their life icon from the HUD's
 * textures instead (bottom_bar_marker, drawn by the HUD pass). */
u32 bottom_bar_quads(const StageProgress *sp, BarQuad *q);
/* The game's race bar is shown for a character without a head in MILESRACE:
 * 1 with the life icon's texture id in the HUD sprite list (12 + character)
 * and the 32x32 icon's top-left corner (bottom-screen pixels). */
int bottom_bar_marker(const StageProgress *sp, u32 *texid, s32 *x, s32 *y);
/* 1 while the game draws its own race display (Tails in one of his races; not Sonic's snowboard run, which
 * follows the same path without it), by the game's state. With hud=top the game's bar is then the one shown, on
 * the top screen, and the bottom draws none. With the HUD on the bottom screen the renders decide instead (the
 * display recognised there, pvr_hud.h PVR_HUD_RACE_BITS and PVR_HUD_RACE_HOLD), so the bar that moves and the
 * bar that stands aside cannot disagree. With the HUD off the bar of bottom_bar_quads always shows. */
int bottom_bar_game_race(const StageProgress *sp);
/* A hash of the quads (redraw the bottom screen when it changes). */
u32 bottom_bar_hash(const BarQuad *q, u32 n);

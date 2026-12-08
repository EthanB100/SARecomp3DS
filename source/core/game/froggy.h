#pragma once
/* Froggy turning on the bottom screen (Sand Hill; Big's stages as Big): the game's own model, about 30 turns a minute. Display only: nothing here reads or writes the emulated machine.
 *
 * The data is the game's own, read once at start from the player's disc image, never stored in this project:
 *  - the model, a basic Ninja object tree inside the main program 1ST_READ.BIN (loaded at 0x8C010000): the block
 *    FROG_BLOCK_ADDR .. + FROG_BLOCK_SIZE holds every node, point, normal, strip, UV and material, with the root
 *    object at FROG_ROOT; every pointer in it is an absolute address that must lie inside the block;
 *  - its eight textures, the PVM archive FROG_PVM_PATH (PRS-compressed), in the texture list's order.
 * Both are checked against a hash of the PAL v1.003 bytes (FNV-1a, the project's short hash); any other bytes
 * (another release, a modded disc) leave the model off and the level's picture shows, as before.
 *
 * froggy_load reads and decodes (the disc's own reads, outside the disc counters: call it before the read-ahead
 * worker starts, as bottom_bar_art); froggy_decode does the decoding alone (the PC check feeds it); froggy_transform
 * turns the bind pose by an angle into one vertex list for the bottom screen's 240x320 target, lit on the CPU. The
 * 3DS draws it (platform/3ds/bottom_c3d.c), the PC draws the same list in software (froggy_soft.h). */
#include "core/types.h"

/* ---- the game's data (PAL v1.003) ---- */
#define FROG_FILE_BASE  0x8C010000u /* where 1ST_READ.BIN is loaded: file offset = address - base */
#define FROG_BLOCK_ADDR 0x8C5661B0u /* the model's block in the main program */
#define FROG_BLOCK_SIZE 7852u
#define FROG_ROOT       0x8C568028u /* the root object (NJS_OBJECT) */
#define FROG_BLOCK_FNV  0x8DBAAA7Eu /* FNV-1a of the block's bytes */
#define FROG_PVM_PATH   "/SONICAD/BIG_KAERU.PRS"
#define FROG_PVM_SIZE   63264u      /* decompressed */
#define FROG_PVM_FNV    0x48554109u /* FNV-1a of the decompressed archive */
#define FROG_NTEX       8
#define FROG_LEVEL      38          /* Sand Hill (every act) */

/* ---- where he turns (froggy_scene) ----
 * Sand Hill, every act and character: on the plain tone, every top picture (as he was first made).
 * Big the Cat's action stages while the player is Big (warp_targets.c: Emerald Coast act 2, Twinkle Park act 1, Ice
 * Cap act 3, Hot Shelter act 0): over the stage's own bottom picture (or what the bottom screen shows there without
 * one), in the band between Big's HUD at the top and the lives and the place name at the bottom, and in steps
 * (FROG_BIG_STEPS a turn): Big's HUD barely changes, so the bottom screen is drawn only when his step changes. */
enum { FROG_NONE = 0, FROG_SAND_HILL = 1, FROG_BIG_STAGE = 2 };
int froggy_scene(s32 level, s32 act, s32 character); /* FROG_*: the character is the game's (7 = Big) */

/* ---- the look (one place to change) ---- */
#define FROG_TURN_MS    2000        /* one turn every 2.0 s (30 turns a minute), by the wall clock */
#define FROG_BG_RGB     0x18202Cu   /* the plain tone behind him (deep blue-grey), instead of the level's picture */
#define FROG_SIZE_PX    160.0f      /* the model's longest side on the screen, in bottom-screen pixels (half its width) */
#define FROG_CX         160.0f      /* the turning axis on the bottom screen (320x240, y down), through the middle */
#define FROG_CY         139.0f      /*   of his box (froggy_decode's pivot): his turn sweeps (79,92)-(241,202), centred
                                     *   left to right, below the time and rings and clear of the HUD's corners as
                                     *   Sand Hill places them (tests/froggy_check.c checks both) */
#define FROG_BIG_SIZE_PX 112.0f     /* on Big's stages: smaller, so that the level's picture shows around him */
#define FROG_BIG_CX      160.0f     /*   centred left to right; his turn sweeps (103,95)-(217,172), the band between */
#define FROG_BIG_CY      128.0f     /*   WEIGHT and the rings above and the lives below (tests/froggy_check.c checks
                                     *   every pose against Big's HUD, the place name and the fps text) */
#define FROG_BIG_STEPS   24         /* on Big's stages: 24 poses a turn (15 degrees each, 12 a second) */
#define FROG_TILT_DEG   18.0f       /* the camera looks down at him by this much */
#define FROG_CAM_DIST   4.0f        /* the camera's distance in model sizes (a mild perspective) */
/* The light, as the mockup turntable: one direction from the upper left in front, plus an ambient term; the
 * material's grey (0xB2) counts as neutral. Specular highlights are left out (most materials switch them off). */
#define FROG_LIGHT_X    (-0.45f)
#define FROG_LIGHT_Y    0.65f
#define FROG_LIGHT_Z    0.62f
#define FROG_AMBIENT    0.42f
#define FROG_DIFFUSE    0.78f
#define FROG_NEUTRAL    0.70f
#define FROG_ALPHA_REF  5           /* texels of the alpha pieces at or below this alpha (of 255) are not drawn */

/* ---- limits (the block holds 15 nodes, 144 points, 200 triangles) ---- */
#define FROG_MAX_VERTS   512
#define FROG_MAX_CORNERS 1536       /* 3 per triangle */
#define FROG_MAX_GROUPS  16

typedef struct FrogTex {
    u16 w, h;
    u8 fmt;  /* the PVR's pixel format: 0 ARGB1555, 1 RGB565, 2 ARGB4444 */
    u16 *px; /* the top level, untwiddled, row 0 at the top (w * h words) */
} FrogTex;

/* A run of corners drawn with one state, opaque groups first. */
typedef struct FrogGroup {
    u16 first, count; /* corners */
    s8 tex;           /* texture (0..FROG_NTEX-1), -1 untextured */
    u8 alpha;         /* 1: blended, after the opaque groups, no depth writes */
    u8 clamp_u, clamp_v, flip_u, flip_v;
    u8 lit;           /* 0: the material ignores the light */
    f32 col[3];       /* the material's diffuse colour over FROG_NEUTRAL */
} FrogGroup;

typedef struct Froggy {
    u32 nverts, ncorners, ngroups, ntris;
    f32 pivot[3];                      /* the turning axis goes through it (model space) */
    f32 size, radius;                  /* longest bounding-box side; farthest point from the pivot */
    f32 vpos[FROG_MAX_VERTS][3];       /* the bind pose, model space */
    f32 vnrm[FROG_MAX_VERTS][3];       /* unit normals */
    u16 cvert[FROG_MAX_CORNERS];       /* per corner: its point, three corners per triangle */
    f32 cuv[FROG_MAX_CORNERS][2];      /* per corner: texture coordinates (1.0 = the texture's width) */
    FrogGroup g[FROG_MAX_GROUPS];
    FrogTex tex[FROG_NTEX];
} Froggy;

/* The vertex the 3DS draws (bottom_c3d.c's QuadVert): clip position for the 240x320 target (x from the screen's
 * top, y from its left; z = -depth * w, depth 0 far .. 1 near; w > 0), texture coordinates, colour (RGB at half
 * strength: the draw doubles it, so lit parts may brighten the texture; alpha 1). */
typedef struct FrogVert {
    f32 pos[4];
    f32 uv[2];
    f32 col[4];
} FrogVert;

u32 frog_fnv(const u8 *p, u32 n);

/* Decodes the model block (FROG_BLOCK_SIZE bytes of the main program at FROG_BLOCK_ADDR) and the decompressed
 * texture archive into f. Checks every pointer and count; does NOT check the hashes (froggy_load does). Returns 1,
 * or 0 with a short reason in why. Allocates the textures (froggy_free). */
int froggy_decode(const u8 *block, u32 nblock, const u8 *pvm, u32 npvm, Froggy *f, char *why, u32 nwhy);
void froggy_free(Froggy *f);

/* Reads both from the disc (gd_read_file_part, gd_read_file; outside the disc counters), checks the two hashes,
 * decodes. Returns the model (free with froggy_free + free) or NULL with the reason in why ("the model's bytes
 * differ (hash ...)", "no disc", ...). */
Froggy *froggy_load(char *why, u32 nwhy);

/* Angle in radians (the turn; 0 = the head to the left, as stored). Writes f->ncorners vertices to out. Returns
 * the count. About 30 floating-point operations a point and 20 a corner. */
u32 froggy_transform(const Froggy *f, f32 angle, FrogVert *out);
/* The same with his own place: the turning axis at bottom-screen (cx, cy) and his longest side size_px pixels.
 * froggy_transform is this with FROG_CX, FROG_CY, FROG_SIZE_PX; froggy_place gives a scene's three. */
u32 froggy_transform_at(const Froggy *f, f32 angle, f32 cx, f32 cy, f32 size_px, FrogVert *out);
void froggy_place(int scene, f32 *cx, f32 *cy, f32 *size_px);

/* The turn at a wall-clock time in milliseconds: one turn every FROG_TURN_MS. */
f32 froggy_angle(u64 ms);
/* The pose at that time with steps poses a turn (0: no steps, the continuous turn): its index (0..steps-1; 0 without
 * steps) and angle. */
u32 froggy_step(u64 ms, u32 steps);
f32 froggy_step_angle(u64 ms, u32 steps);

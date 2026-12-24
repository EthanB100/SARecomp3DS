#pragma once
/* The level of detail of flat pictures (config mipflat; docs/design/rendering.md "Mip levels", "Flat pictures"): the
 * arithmetic of the rule, one copy for the 3DS renderer (pvr_c3d.c tex_lod, pic_flat_lod, poly_vtx, poly_pic), its PC
 * copy (rjcheck.c) and tests/picflat_check.c. A flat picture is one the game draws in 2D, such as the one that slides
 * in when an item box breaks, or a sprite that faces the screen. Pure. */
#include <math.h>
#include "core/types.h"

/* "One depth". The game draws a screen-facing picture with the same 1/w on every vertex, but it computes each vertex's
 * 1/w on its own, and float rounding can leave the values a few units in the last place apart (measured in Speed
 * Highway act 1: one textured translucent polygon at exactly one 1/w in one frame and 1.2e-7 apart in another; 95% of
 * every textured translucent polygon that is not exactly flat but within 1e-4 is within 1e-6). With an exact test such
 * a polygon lost the rule in some frames and the chip picked a level for a 400x240 target. So two 1/w values are one
 * depth when they differ by at most 2^-20 of the larger (about 8 units in the last place of a float): far below any
 * real tilt (a tilted picture's 1/w differ by 1e-4 and more of their size), far above the rounding. A NaN is never one
 * depth. (The item boxes' blur had another cause, pvr_pic_tsp below: their pictures have exactly one 1/w.) */
#define PVR_PIC_FLAT_REL (1.0f / 1048576.0f) /* 2^-20 */

static inline int pvr_pic_one_depth(f32 a, f32 b) {
    if (a == b) return 1;
    const f32 aa = a < 0 ? -a : a, ab = b < 0 ? -b : b;
    const f32 d = a > b ? a - b : b - a;
    return d <= (aa > ab ? aa : ab) * PVR_PIC_FLAT_REL; /* false for a NaN */
}

/* The TSP word an item box's picture is drawn with (the one that slides in when the box breaks): a level setting left
 * over from the last model is taken out. The drawing library's sprite routines (8C63EDF4 in 2D, 8C63EEB4 in the world;
 * PCW bits 0-6 = 28) take its current words and set only the size, blend and alpha bits and the texture, so the
 * mip-map D adjust (bits 8-11, pvr_dadj_bias) stays what the last model drawn asked for. The lamps on the building in
 * Speed Highway act 1 ask for 3.75, and the pictures drawn after them came from their 16x16 copy. So a value above
 * normal becomes normal (4). One below only sharpens and stays; in the trilinear modes (filter 2, 3) the bits are
 * something else and stay.
 * z: the polygon's one depth (1/w). The item display (8C05E2E0) draws its pictures in 2D at -10.0, a constant of its
 * own (8C05E448), so in every stage. A sprite in the world stands at its distance and keeps the game's word, as every
 * model does: the lights of Speed Highway have the same header and the same leftover. No other picture drawn in 2D was
 * seen with a leftover in 822,020 pictures of the whole game. */
#define PVR_PIC_ITEM_Z 0.1f

static inline u32 pvr_pic_tsp(u32 pcw, u32 tsp, f32 z) {
    if ((pcw & 0x7Fu) != 0x28u || ((tsp >> 13) & 3u) >= 2u || ((tsp >> 8) & 15u) <= 4u) return tsp;
    return pvr_pic_one_depth(z, PVR_PIC_ITEM_Z) ? (tsp & ~0xF00u) | 0x400u : tsp;
}

/* The level bias for the TSP's "mip-map D adjust" (bits 8-11), in the PICA's 1/256 level. The field is D in steps of
 * 0.25: 1 = 0.25 ... 4 = 1.00 (normal) ... 15 = 3.75, 0 not allowed (KallistiOS dc/pvr.h PVR_MIPBIAS_0_25 ..
 * PVR_MIPBIAS_3_75, PVR_MIPBIAS_NORMAL = 4; the names are those of Sega's documentation). The PVR multiplies its
 * level-selection value D by it, so the level moves by log2(D adjust): bias = log2(n / 4). flycast applies only the
 * values below 1 and doubles them ({0, -4, -2, -1, 0 ...}, "rough approximation", core/rend/TexCache.cpp
 * D_Adjust_LoD_Bias). SA: see docs/design/rendering.md "Mip levels" for what it uses. In the trilinear modes (filter
 * 2, 3) bits 8-9 are the blend fraction instead (flycast's trilinear_alpha): no bias there. */
static inline s32 pvr_dadj_bias(u32 tsp) {
    static const s16 k_dadj_bias[16] = {0, -512, -256, -106, 0, 82, 150, 207, 256, 300, 338, 374, 406, 435, 463, 488};
    return ((tsp >> 13) & 3) >= 2 ? 0 : k_dadj_bias[(tsp >> 8) & 15];
}

/* The PICA's LOD word (GPUREG_TEXUNIT0_LOD) for a texture with n levels below its full picture: the bias in bits 0-12
 * (two's complement), the last level in bits 16-19; 0 without levels. flat_lod: pvr_pic_flat_bias for a flat picture,
 * pvr_sharp_bias for any other polygon (0 as the game ships it); it is added in every filter mode, because it corrects
 * for the target's size, not for D adjust. */
static inline u32 pvr_lod_word(u32 n, u32 tsp, s32 flat_lod) {
    return n ? ((u32)(pvr_dadj_bias(tsp) + flat_lod) & 0x1FFFu) | n << 16 : 0;
}

/* The level bias that makes the GPU choose a flat picture's level as the Dreamcast does, in 1/256 level: the Dreamcast
 * picks it at the frame's size (w x h), the GPU at the target's (tw x th pixels for the same picture), so -log2 of the
 * larger of w / tw and h / th. Never above 0 (a smaller frame keeps the GPU's choice). */
static inline s32 pvr_pic_flat_bias(float w, float h, float tw, float th) {
    const float rx = w / tw, ry = h / th;
    const float ratio = rx > ry ? rx : ry;
    return ratio > 1.0f ? -(s32)lroundf(256.0f * log2f(ratio)) : 0;
}

/* The level bias of every other polygon (config texsharp), in 1/256 level: `sharp` 256ths of the way from the GPU's own
 * choice to the Dreamcast's, `full` (pvr_pic_flat_bias for the same target); a step of the key is PVR_SHARP_STEP of them, a
 * quarter of the way. On a target of 240 rows full is one level; where the target has the Dreamcast's rows it is 0. */
#define PVR_SHARP_STEP 64
static inline s32 pvr_sharp_bias(s32 full, int sharp) { return full * sharp / 256; }

/* A sharper level must neither slow the game down nor be seen coming and going. What it costs is the chip's time, and the
 * chip has the time from one picture to the next. So at each new picture, from the time pic_ms since the one before and the
 * chip's work gpu_ms on that one, the 256ths in force glide:
 * - PVR_SHARP_DOWN less when the work left under PVR_SHARP_FULL_LEFT of that time;
 * - PVR_SHARP_WAIT less when the processor had to wait for the chip: half a level is gone after four pictures. A wait for a
 *   picture that took the chip no longer than PVR_SHARP_BUSY_MS is none: on a console 372 of 377 waits while a level loads
 *   are such, for pictures drawn one right after the other;
 * - PVR_SHARP_UP more, up to the wanted number, once PVR_SHARP_ROOM_LEFT or more was left over for PVR_SHARP_CALM_MS
 *   without a break.
 * Between the two bounds nothing changes, so it comes to rest: what one picture changes costs far less than the 3 ms
 * between them. A picture that came sooner than PVR_SHARP_PIC_MS (the game's 30 a second) is judged as if it had that time.
 * After a gap of more than PVR_SHARP_GAP_MS (a level has loaded, the HOME Menu was open) the wanted number is there at once.
 * On a floor the end of the full detail moves by 1.1% a picture on the way back (4.4% after a wait), .3% on the way forth.
 * gpu_ms 0: not known, no reason to change. Returns 2 for a wait that counted, 1 for a lack of room, else 0. */
#define PVR_SHARP_PIC_MS 33.3f
#define PVR_SHARP_FULL_LEFT 6.3f
#define PVR_SHARP_ROOM_LEFT 9.3f
#define PVR_SHARP_BUSY_MS 12.0f
#define PVR_SHARP_CALM_MS 5000.0f
#define PVR_SHARP_GAP_MS 250.0f
#define PVR_SHARP_DOWN 8
#define PVR_SHARP_WAIT 32
#define PVR_SHARP_UP 2
typedef struct { int now; float calm; } SharpRoom; /* the 256ths in force, the time with room since it last lacked */
static inline int pvr_sharp_room(SharpRoom *r, int want, int waited, float gpu_ms, float pic_ms) {
    const float left = (pic_ms > PVR_SHARP_PIC_MS ? pic_ms : PVR_SHARP_PIC_MS) - gpu_ms;
    const int lack = waited && gpu_ms > PVR_SHARP_BUSY_MS ? 2 : left < PVR_SHARP_FULL_LEFT;
    if (pic_ms > PVR_SHARP_GAP_MS) {
        r->now = want;
        r->calm = 0.0f;
        return 0;
    }
    if (lack) {
        r->now -= lack == 2 ? PVR_SHARP_WAIT : PVR_SHARP_DOWN;
        if (r->now < 0) r->now = 0;
        r->calm = 0.0f;
    } else if (left < PVR_SHARP_ROOM_LEFT) r->calm = 0.0f;
    else if (r->calm < PVR_SHARP_CALM_MS) r->calm += pic_ms;
    else if (r->now < want) r->now = r->now + PVR_SHARP_UP < want ? r->now + PVR_SHARP_UP : want;
    return lack;
}


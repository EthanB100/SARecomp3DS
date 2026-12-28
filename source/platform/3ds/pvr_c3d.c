/* citro3d backend: draws captured PowerVR2 frames on the PICA200 (top screen).
 *
 * The STARTRENDER hook converts the frame on the CPU: every triangle becomes
 * three clip-space vertices (w = 1/z so the PICA interpolates UVs and colours
 * with perspective, z mapped from the frame's 1/w range into the depth
 * buffer), textures are decoded from VRAM into a cache of PICA-tiled C3D_Tex,
 * and a list of draw batches (one per PVR polygon run) is recorded. The main
 * loop then submits the batches with pvr_c3d_present().
 *
 * The 640x480 Dreamcast frame is stretched over the whole 400x240 screen
 * (config aspect=stretch, the default) or scaled to 320x240 and centred on it
 * (aspect=4:3; g_top_x0/g_top_w). When the game has not used the TA for a
 * while (movies, software-drawn screens) the VRAM framebuffer is shown instead.
 *
 * Table fog goes through the PICA fog LUT, rebuilt per frame from FOG_TABLE
 * over the frame's depth range.
 *
 * Offset (specular) colour: its brightness goes to texcoord1, which samples a
 * grey ramp on texture unit 1 that TexEnv stage 1 adds (84% of SA's offsets
 * are grey; coloured ones are rendered by their average).
 *
 * GPU buffer reuse: the GPU runs a submitted frame while the CPU emulates the
 * next one. Render always fills the buffers the GPU is not reading (the
 * index/background buffer set, flipped after each present; TA vertex arrays
 * the GPU draws from are "busy" until the next C3D_FrameBegin), and a cached
 * texture that the frame in
 * flight may sample is never rewritten or freed in place: it gets a new
 * C3D_Tex and the old one is freed after the next C3D_FrameBegin.
 *
 * Not handled yet: user tile clips. The game never uses modifier volumes, vertex fog or render-to-texture.
 *
 * The GPU vertex path: the vertex shader (pvr_gpu.v.pica) does the per-vertex
 * work (clip position, colours, offset brightness, table fog), reading the TA's
 * PvrVert array in place. The TA keeps those arrays in linear memory
 * (ta_set_vert_hooks), the frame's draw order becomes a u16 index buffer, and
 * render() no longer touches vertex data. PVR_RAW_CMDS (default 1) writes the
 * per-batch GPU state and draw commands straight into the command buffer
 * instead of going through citro3d's setters and C3D_DrawElements (each
 * citro3d draw re-scans all its state flags and 2 x 96 uniform dirty flags).
 *
 * Bottom screen (bottom_c3d.c, after main.c hands it over): the game's HUD
 * and the fps. pvr_hud_classify() tags SA's HUD polygons; the top pass skips
 * them and they are drawn on the bottom target in the same C3D frame (GPU
 * path only; config hud=bottom|top|off, a touch held 0.5 s cycles it).
 *
 * Supersampling (config ssaa, default off; auto = on for the New 3DS): the top target is
 * 480x800, twice the 240x400 screen in both directions, and the display
 * transfer averages each 2x2 block (GX_TRANSFER_SCALE_XY) into the screen,
 * so the game's 640x480 picture is rendered at its own resolution and thin
 * strokes (subtitle fonts) survive the scale to 320x240. Clip space is the
 * same either way (the viewport follows the target); only the scissor and
 * the target size change.
 *
 * Stereo 3D (core/video/pvr_s3d.h; the 3D slider): the render build gives every polygon a class (screen depth, the
 * 3D world, the front plane, infinity) and splits the batches where it changes; a pair frame is drawn twice in one C3D frame,
 * into the left target and a right 240x400 one (GFX_RIGHT), the raw batches writing the vertex shader's `stereo`
 * vector per class and eye; citro3d's own copy of it stays zero, so every citro3d draw is unshifted. With the slider
 * at zero (or stereo off or unavailable) nothing is classified and a frame is drawn exactly as before: one eye, the
 * same command words.
 *
 * 800 dots and 3D in one start (config top800; s3d_plan.h "each picture on the target of its kind"): a render built
 * with the slider down, and the framebuffer view, goes to the flat target (240x800, or 480x800 supersampled), which the
 * screen shows 800 dots across; a render built with the slider up to two plain 240x400 eyes (the left one g_target_eye)
 * in the screen's 3D mode. The left output (top_left_link) and the screen's mode (top_pic_mode) are set inside the
 * frame that draws the picture, so citro3d's swap at that frame's end takes the buffer together with its own mode.
 * Beside supersampling (config ssaa3d, default 1) the same without the 800 dots: the 480x800 target or the eyes. */
#include <3ds.h>
#include <citro3d.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/hw/dc_hw.h"
#include "core/video/ta.h"
#include "core/hw/hle.h" /* gd_keep_close */
#include "core/hw/mem.h"
#include "core/natives/offscreen.h" /* g_offscreen, g_nj_out: the rjob: lines */
#include "core/game/pvr_hud.h"
#include "core/game/pvr_hud_top.h"
#include "core/video/pvr_mipmake.h"
#include "core/video/pvr_picflat.h"
#include "core/video/pvr_yuv_need.h"
#include "core/game/bottom_info.h"
#include "hw.h" /* C3dStats, g_cfg */
#include "bottom_c3d.h"
#include "c3d_flush.h"
#include "core/video/render_job.h"
#include "core/video/pvr_s3d.h"
#include "core/video/ta_cull.h"
#include "core/video/ta_strip_idx.h" /* its first half; the loop where IDX_BATCH is named */
#include "core/video/pvr_layers.h"
#include "core/video/pvr_backdrop.h"
#include "core/video/pvr_s3d_cut.h"
#include "core/video/pvr_s3d_menu.h"
#include "core/video/pvr_s3d_look.h"
#include "core/video/pvr_s3d_post.h"
#include "core/video/pvr_s3d_focus.h"
#include "core/game/scene.h"
#include "core/game/sa_vars.h"

#ifndef PVR_RAW_CMDS
#define PVR_RAW_CMDS 1
#endif

/* Data cache flushes (c3d_flush.h): config flush 0 = the GSP IPC, 1 = svcFlushProcessDataCache
 * when the probe at init (flush_probe) saw it work. */
int g_c3d_flush_svc;
u32 g_c3d_flush_calls;
u64 g_c3d_flush_ticks;
u32 g_c3d_flush_fails;

/* The top target is cleared to colour only: the background quad that starts every frame (batch
 * 0: depth test ALWAYS, colour and depth written, over the whole scissor = the whole picture) rewrites every depth
 * value of the picture anyway, so clearing the 1.5 MB depth half as well (C3D_CLEAR_ALL) was a second memory fill
 * for nothing. The colour clear stays: the 4:3 side bars (outside the scissor) and a framebuffer-view frame whose
 * texture failed to fill (nothing is drawn) show it. The gpu_ab knob window "clear_all" clears both inside one run
 * (docs/design/gpu-ab.md). */
#define PVR_CLEAR_BITS C3D_CLEAR_COLOR

/* The GPU A/B knob table (config gpu_ab=1, the hardware test only; docs/design/gpu-ab.md): inside windows of 40
 * renders in two scenes of the play3b replay, one render-only switch at a time is flipped on (ABBA order) and the
 * GPU time of the frames drawn under it is logged per window ("gpu: ab win" lines, tools/reports/gpuab.py). Raw GPU path
 * only. */
#if HWTEST && PVR_RAW_CMDS
#define PVR_GPU_AB 1
#else
#define PVR_GPU_AB 0
#endif

#include "pvr_gpu_shbin.h"
#define PVR_SHBIN pvr_gpu_shbin
#define PVR_SHBIN_SIZE pvr_gpu_shbin_size
/* the 3D pair's program: pvr_gpu.v.pica plus the shift (pvr_gpu3d.v.pica), bound only for the two eyes of a pair */
#include "pvr_gpu3d_shbin.h"
/* the same two with the offset colour's own red, green and blue (config colofs), for the top screen's picture alone */
#include "pvr_gpu_rgb_shbin.h"
#include "pvr_gpu3d_rgb_shbin.h"
#include "s3d_pair.h"
#include "s3d_guard.h"
#include "s3d_plan.h" /* the start's decision "3D possible", the display modes */
#include "early_pic.h" /* a picture drawn before its turn: its copies and their swap */

#if HWTEST
/* The hardware test's yardsticks for "3D not shown draws the normal game" (the s3d: entries line at the run's end,
 * pvr_c3d_s3d_entries_line; frames.csv's topcmd and topw, pvr_c3d_topcmd_take). A count per 3D entry point: how
 * often each piece of the 3D code ran. In a build without 3D code the line has the same fields, all 0. Some run on the
 * render job's thread (classify, cut, focus): counted with atomic adds. The play apps count nothing (the macros are
 * empty there). */
#include "topcmd_hash.h"
#include "core/extrawork.h"
static struct {
    u32 post;     /* s3d_post: every post (STARTRENDER) */
    u32 postrun;  /* s3d_post in a pair frame (the look, the view and the focus read; with the slider down only the latch steps) */
    u32 cull;     /* s3d_cull_xpad: the draw order's margin hook (the core's g_ta_cull_xpad) */
    u32 sample;   /* s3d_sample: the slider's strength read */
    u32 classify; /* the render job's class pass (a frame posted with the strength above 0) */
    u32 focus;    /* s3d_build_focus */
    u32 cut;      /* a class pass that may cut (s3d_build_cut asked) */
    u32 pair;     /* s3d_draw_pair: a picture drawn with two eyes */
    u32 copy;     /* s3d_copy_left: the right eye's copied words */
    u32 unpair;   /* a shown pair taken back to one eye by present_bottom_only */
    u32 mode;     /* changes of the screen's mode after the start (top_pic_mode, pvr_c3d_stereo_off) ... */
    u32 to2d, to3d, to800; /* ... by the mode it went to (TOP_MODE_*) */
    u32 lcdwait;  /* changes that waited for the screen to leave the buffer the picture was about to be copied into */
    u32 dwell;    /* samples of the strength that the hold at the slider's bottom end kept at 0 (s3d_dwell) */
    u32 gread;    /* reads of the guard's file 3d_check.txt (a write's read-back included) */
    u32 gwrite;   /* writes and deletions of the guard's file */
} g_s3x;
#define S3X_ADD(f) ((void)__atomic_fetch_add(&g_s3x.f, 1u, __ATOMIC_RELAXED))
#else
#define S3X_ADD(f) ((void)0)
#endif

#define DISPLAY_TRANSFER_FLAGS_SCALE(s) \
    (GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(0) | GX_TRANSFER_RAW_COPY(0) | \
     GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) | GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB8) | \
     GX_TRANSFER_SCALING(s))
#define DISPLAY_TRANSFER_FLAGS DISPLAY_TRANSFER_FLAGS_SCALE(GX_TRANSFER_SCALE_NO)
/* 2x2 box filter: citro3d passes the target's size as both the input and
 * the output dimensions, and the transfer writes half of each (480x800 ->
 * the 240x400 screen) */
#define DISPLAY_TRANSFER_FLAGS_SSAA DISPLAY_TRANSFER_FLAGS_SCALE(GX_TRANSFER_SCALE_XY)

typedef struct Tex {
    u32 tcw, tsp_size;
    TexValid v;                 /* what VRAM and the palette held when it was decoded: per-page content signatures (pvr_tex.c) */
    u32 last_used;
    u32 probe;                  /* frame_clobbered: stamp of the pre-pass that checked it */
    int w, h;
    int valid;
    s16 hnext;                  /* next slot in the same hash bucket, -1 = end */
    u8 hashed;                  /* linked into g_tex_head under (tcw, tsp_size) */
    /* decodes into this slot: a new picture under the same TCW redraws the bottom (rj_apply) */
    u32 gen;
    u32 pa3;                    /* physical address of the texels >> 3 (raw binds) */
    u16 ycols, yrows;           /* movie pictures: the texel columns and image rows decoded (pvr_yuv_need) */
    PvrMade made;               /* config mipmake: the levels made for a texture without its own (tex_make). tex.maxLevel
                                 * stays 0: only a batch that asks for them (Batch.mk) is drawn with them */
    C3D_Tex tex;
} Tex;

typedef struct Batch {
    u32 first, count;   /* indices */
    u32 isp, tsp, tcw;
    u8 list;
    u8 s3d;         /* stereo class (PVR_S3D_*; 0 SCREEN = no shift): written by poly_batch on every new batch, 0 when the
                       frame was not classified; a new batch starts where it changes (rj_build) */
    u8 cut;         /* config tcut: a translucent card drawn as a cut-out (alpha test at 0x80, depth written) */
    u8 s3dv;        /* stereo 3D, the cut at the pop-out limit (rj_build): 0 every frame; S3DV_PIECES the pieces of cut
                       triangles (drawn in a pair only; their vertices in the build set's split buffer, base 0);
                       S3DV_PARENTS the same triangles whole (drawn with one eye only: a pair build presented mono) */
    s16 flat_lod;   /* the level bias for the target's size (1/256 level, <= 0): a flat picture's (config mipflat), or
                       every other polygon's (config texsharp: 0 by default) */
    u8 src;         /* stripidx, a frame drawn by index only (ta_idx_loop; stale in any other): 1 the indices count vertices
                       of the TA's strip arena (base 0), 0 of its vertex array */
    u8 mk;          /* config mipmake: drawn with the texture's made levels once it has them (poly_made) */
    int ofs;        /* offset colour enabled (textured polygon with the Offset bit) */
    Tex *tex;
    u32 base;                 /* indices count vertices from triangle `base` on */
    u32 depth, alpha, blend;  /* DEPTH_COLOR_MASK, FRAGOP_ALPHA_TEST, BLEND_FUNC values */
    u32 texenv;               /* TexEnv key (texenv_key()) */
} Batch;

/* Triangles per frame (config vbo_tris): 3 * vbo_tris vertices. A
 * play-session replay peaked at 15,540 triangles per frame (5,300 on
 * average). Two u16 index buffers (48K triangles = 2 x 0.33 MB, so 48K on
 * every model); the vertices are the TA's arrays. */
u32 g_c3d_maxverts = 3u * 48000u;
#define MAX_VERTS g_c3d_maxverts
#define MAX_BATCHES 8192 /* peak over a play-session replay: 3098 */
#define TEX_N 1024

static C3D_RenderTarget *g_target;
static int g_ssaa;              /* 1: g_target is 480x800, downscaled 2x2 by the display transfer */
/* Config top800 (hw.h): 1 when the flat pictures (a render built with the 3D slider down, the framebuffer view) are
 * shown at 800 dots across this start (libctru gfxSetWide). g_target then has 800 columns: 240x800, or with
 * supersampling 480x800 averaged down the screen's height only (GX_TRANSFER_SCALE_X: 2x1). Clip space, the viewport
 * (the whole target) and the shader's uniforms are the same at every size, so only what counts target pixels takes the
 * scale of the picture's own target (s3d_plan.h S3dScale): the scissor, the level biases, and the screenshots, which read
 * the screen's framebuffer. */
static int g_top800;
#define DISPLAY_TRANSFER_FLAGS_SSAA_X DISPLAY_TRANSFER_FLAGS_SCALE(GX_TRANSFER_SCALE_X)
/* g_target's display transfer: 2x2 average (supersampling), 2x1 (supersampling at 800 dots), or a plain copy */
static u32 top_transfer_flags(void) {
    return g_ssaa ? (g_top800 ? DISPLAY_TRANSFER_FLAGS_SSAA_X : DISPLAY_TRANSFER_FLAGS_SSAA) : DISPLAY_TRANSFER_FLAGS;
}
/* Stereo 3D beside a flat target that is not a plain 240x400 one itself (800 columns, or supersampled: s3d_plan.h
 * s3d_need_eye): the plain 240x400 left eye, made with the right one when armed; else NULL and the left eye is g_target
 * itself. A render built for 3D is drawn on it, everything else on g_target (s3d_plan.h s3d_show has the one case
 * between them). */
static C3D_RenderTarget *g_target_eye;
/* the target linked to the top screen's left output now (citro3d's one slot; top_left_link) */
static C3D_RenderTarget *g_left_out;
static u32 g_left_relinks; /* top_left_link's changes to or from the plain eye target (the s3d: entries line) */
/* The left output of the top screen goes to t (g_target with its own transfer, or a plain 240x400 or 240x800 target
 * with a plain copy), when it is not there already. Only inside a frame (after C3D_FrameBegin): citro3d's
 * C3D_RenderTargetSetOutput then only swaps its slot (inFrame: no wait for the GX queue), and the frame's end
 * transfers the target drawn into, linked now. The callers draw only into the target they linked before the frame's
 * end, so no target is left marked as drawn while unlinked. */
static void top_left_link(C3D_RenderTarget *t) {
    if (t == g_left_out) return;
    if (g_target_eye && (t == g_target_eye || g_left_out == g_target_eye)) g_left_relinks++;
    C3D_RenderTargetSetOutput(t, GFX_TOP, GFX_LEFT, t == g_target ? top_transfer_flags() : DISPLAY_TRANSFER_FLAGS);
    g_left_out = t;
}
/* the left eye's target: the plain eye where there is one, else the one top target */
static inline C3D_RenderTarget *s3d_left(void) { return g_target_eye ? g_target_eye : g_target; }
/* Stereo 3D: the right eye's 240x400 target, made and linked to GFX_TOP, GFX_RIGHT once at init when stereo is
 * available (never deleted or relinked: a delete inside a frame breaks, outside it waits unwatched), and why not. */
static C3D_RenderTarget *g_target_r;
static int g_s3d_state = S3D_NO_TARGET;
/* Stereo 3D is armed this start (s3d_plan.h said yes and its target, class buffer and program were made): every 3D
 * entry point of this file begins with this test (tests/s3d_src_check.c), so a start that is not armed runs the 2D
 * program's code and sends its words (the hardware test's s3d: entries line: all 0) */
static int g_s3d_armed;
static int g_top_mode;          /* TOP_MODE_* (s3d_plan.h): what pvr_c3d_top_mode last gave libctru; plain at start */
/* what the top screen has this start, for the one question about every picture (s3d_plan.h s3d_show) */
static inline S3dTop top_kinds(void) {
    const S3dTop t = {g_ssaa, g_top800, g_target_eye != NULL, g_s3d_armed};
    return t;
}
static u8 *g_s3d_cls;           /* the render build's class per polygon (RjTarget.s3d_cls), RJ_MAX_POLYS bytes */
#if PVR_GPU_AB
static C3D_RenderTarget *g_target_lo; /* the knob "ssaa_off": a 240x400 (or, at 800 dots, 240x800) target (config gpu_ab=1) */
#endif
static DVLB_s *g_dvlb;
static shaderProgram_s g_prog;
/* Stereo 3D: the pair's program (pvr_gpu3d.v.pica: the same uniforms and constants in the same registers, then
 * `stereo` and `eye`). Every frame that is not a pair, the bottom screen and the framebuffer view use g_prog, as the
 * 2D app does. */
static DVLB_s *g_dvlb3d;
static shaderProgram_s g_prog3d;
static int g_unif_eye;
/* Config colofs: the two again for the top screen's pictures whose offset colours keep their red, green and blue: [0] for
 * one eye, [1] for a pair (only while 3D is armed). Everything else uses the two above. */
static DVLB_s *g_dvlb_rgb[2];
static shaderProgram_s g_prog_rgb[2];
/* Per-frame GPU buffers in linear memory, double-buffered: render() fills
 * g_gb[g_build], present() draws it and flips g_build, so a render never
 * writes the set the GPU may still be reading. */
#define WIN_TRIS 21845u          /* u16 indices: 3 * 21845 = 65535 vertices per window */
typedef struct GpuBufs {
    PvrVert bg[6];               /* background quad / framebuffer quad */
    u32 pad[2];                  /* idx 16-byte aligned */
    u16 idx[];                   /* MAX_VERTS + 3 * MAX_BATCHES: the frame's triangles in draw order;
                                    batches start 8-byte aligned */
} GpuBufs;
#define GPUBUFS_BYTES ((u32)offsetof(GpuBufs, idx) + (MAX_VERTS + 3u * MAX_BATCHES) * (u32)sizeof(u16))
/* Stereo 3D: the cut's split vertex buffer of a build set sits right after its GpuBufs, in the same linear allocation
 * (so its offset from the attribute base gb->bg is positive, as the TA arrays' must be): PVR_S3D_CUT_VERTS records,
 * 16-byte aligned. Allocated only when the 3D target exists (g_s3d_split_ok). */
#define S3D_SPLIT_OFS ((GPUBUFS_BYTES + 15u) & ~15u)
#define S3D_SPLIT_BYTES ((u32)PVR_S3D_CUT_VERTS * (u32)sizeof(PvrVert))
#define S3D_SPLITV(gb) ((PvrVert *)((u8 *)(gb) + S3D_SPLIT_OFS))
/* Index room kept for the cut in a pair build: its pieces (3 indices each) and the parents (3 each) */
#define S3D_CUT_IDX ((u32)PVR_S3D_CUT_PIECES * 3u + (u32)PVR_S3D_CUT_TRIS * 3u)
static GpuBufs *g_gb[2];
static int g_build;
static const PvrVert *g_frame_verts;  /* TA vertex array of the pending frame */
static const void *g_pend_verts;      /* rendered, not yet presented */
static const void *g_flight_verts;    /* presented; the GPU may read it until the next FrameBegin */
/* stripidx (ta.h): the same three for the strip arena of a frame drawn by index; NULL: the frame has none */
static const u32 *g_frame_strips;
static const void *g_pend_strips, *g_flight_strips;
static int g_arena_word0;             /* config stripidx=2: how the chip is told of the arena's vertices (cmd_src) */
static int g_idx_first;               /* the run's first picture by index was drawn (its log line and flush come before it) */
static inline int stripidx_now(void) { return g_ta_stripidx ? 1 + g_arena_word0 : 0; } /* what is in force, for the log */
/* Stereo 3D: the vertex array of the pair on the top screen, and whether the TA may have written over it since (a
 * capture asked whether it is busy, or any vertex array was allocated): present_bottom_only draws that pair again
 * with one eye at an unpair only while this is 0. The emulation thread's (the TA's vertex hooks run there). */
static const void *g_s3d_shown_verts;
static int g_s3d_touched;
static int g_unif_xform, g_unif_kpos, g_unif_fogp, g_unif_octv, g_unif_fogt, g_unif_stereo;
static float g_xform[4];              /* this frame's shader uniforms */
static float g_fogt[65][4];
static float g_xform_set[4], g_fogt_set[65][4], g_dens_set; /* last sent to citro3d */
static int g_unif_valid;

/* HUD on the bottom screen: hud_classify() tags the HUD polygons, the top
 * pass skips them, and hud_collect() copies them (placed by pvr_hud_place())
 * into the bottom pass's own small vertex buffer, double-buffered like g_gb:
 * render fills [g_hud_build], a top present draws it and flips; bottom-only
 * presents (fps text, HOME menu) redraw [g_hud_shown]. The copy is needed
 * because the TA reuses its vertex arrays once a frame has been presented. */
#define HUD_MAX_TRIS 512      /* SA: <= 45 HUD polygons (90 triangles) + 2 fades */
#define HUD_MAX_BATCHES 64
static u8 g_hud_flags[64 * 1024];   /* per polygon; the TA keeps at most 64K */
static u8 g_pic_memo[64 * 1024];    /* per polygon: poly_vtx's verdicts (RjTarget.pic_memo) */
static PvrVert *g_hudv[2];
static Batch g_hudb[2][HUD_MAX_BATCHES];
static u32 g_hud_nb[2], g_hud_w[2], g_hud_h[2];
static u32 g_hud_key[2], g_hud_key_tex[2]; /* per buffer: the bottom pass's content hashes (hud_collect) */
static int g_hud_build, g_hud_shown = -1, g_hud_draw;
static u32 g_hud_dark;              /* the bottom screen is black, no fade-in yet (pvr_hud_dark's memory), from the last
                                     * build to the next */
static PvrHudInfo g_hud_info;       /* this render's boss gauge and name (hud_classify) */
/* Per HUD buffer: the boss name drawn instead of the gauge's label (NULL =
 * none; known boss), where (bottom-screen pixels, glyph
 * scale), and the first batch of the fades over the HUD (g_hud_nb: none):
 * the boss's and the place's name, the status line and the fps text are drawn
 * after the HUD and before them, so a fade darkens them with the HUD. */
static const char *g_hud_name[2];
static float g_hud_name_x[2], g_hud_name_y[2], g_hud_name_s[2];
static u32 g_hud_fade_b[2];
/* Per HUD buffer: its first batches up to the last one of the game's menu picture (PVR_HUD_UNDER tiles, the title's
 * quads; 0 elsewhere). Their textures are checked before a draw and their decodes are part of the redraw key. */
static u32 g_hud_under_nb[2];
/* Renders left in which the game's race display counts as on the bottom screen: PVR_HUD_RACE_HOLD after each render
 * that had it (rj_apply), so one render it was not recognised in does not bring the bottom's own bar back. */
static u32 g_race_hold;
static C3D_AttrInfo g_bottom_ai;   /* the PVR attribute layout, saved by bottom_pass */
enum { HUD_MODE_BOTTOM, HUD_MODE_TOP, HUD_MODE_OFF, HUD_MODE_N };
static int g_hud_mode = HUD_MODE_BOTTOM;
u64 g_c3d_bottom_ticks;     /* CPU time of the bottom pass (inside present) */
u64 g_hud_ticks;            /* CPU time of classify + collect (inside render) */
u32 g_c3d_bottom_frames;    /* bottom-screen frames drawn (running total) */
u32 g_hud_polys;            /* HUD polygons of the last render */
float g_c3d_gpu_ms;         /* GPU time of every frame (top or bottom-only), summed */
u32 g_c3d_gpu_frames;
u64 g_c3d_gpu_us_total;     /* the same in microseconds, never reset (frames.csv gpu_us: a field's share) */
u32 g_c3d_gpu_samples;      /* samples taken, never reset */
static Batch g_batches[MAX_BATCHES];
static u32 g_nbatches, g_nverts; /* g_nverts: indices */
static Tex g_tex[TEX_N];
static u32 g_use_counter;
static u32 g_render_use;        /* g_use_counter of the render in the back buffer */
static u32 g_inflight_use;      /* ... of the frame the GPU may still be drawing (0: none with textures) */
static int g_gpu_busy;          /* a frame was submitted and not waited for yet */
static C3D_Tex g_tex_defer[32]; /* textures to free once the GPU is idle */
static int g_ndefer;
int g_c3d_frameend_flush;       /* config frameend_flush: C3D_FrameEnd(GX_CMDLIST_FLUSH) */
static C3dStats g_st;
static int g_ramp_ok;
static int g_rgb_ok;        /* config colofs: its programs and ramps are there (ofs_rgb_make) */
static int g_ofs_rgb;       /* the offset colours of the pictures drawn now: 1 in their own red, green and blue, 0 as a brightness */

static int tex_in_flight(u32 used) { return g_gpu_busy && g_inflight_use && used >= g_inflight_use; }
static int tex_defer_free(C3D_Tex *t) {
    if (g_ndefer >= (int)(sizeof g_tex_defer / sizeof g_tex_defer[0])) return 0;
    g_tex_defer[g_ndefer++] = *t;
    g_st.tex_deferred++;
    return 1;
}
#define TEX_HASH 2048
static s16 g_tex_head[TEX_HASH]; /* (tcw, tsp size) -> first slot, -1 = empty */
u32 g_tex_decodes, g_tex_evictions; /* texture cache activity */
/* ARGB scratch for texture decodes: up to 1024x512 (a play-session replay
 * never used more than 512x512; larger textures are skipped and logged).
 * During present it holds the 640x480 framebuffer view and the screenshot
 * BMP. 2 MB instead of 4 MB of heap. */
#define DECODE_BYTES (1024u * 512u * 4u)
static u32 *g_decode;
static u32 g_tex_too_big;
static int g_pending;
/* present=flip (config present; see flip_at_render): the pending render waits for the game's flip */
static int g_held;
static u32 g_pend_w1;           /* FB_W_SOF1 of the pending render */
static u32 g_pend_field;        /* dc_stats()->frames at its STARTRENDER */
static int g_in_flip;           /* a present made by the render hook is running */
static int g_flip_shown;        /* such a present showed a picture (returned by the next pvr_c3d_present) */
static u32 g_flip_miss;         /* renders in a row whose FB_R_SOF1 was not the previous render's FB_W_SOF1 */
static u32 g_fbw[2], g_fbw_sig[2], g_nfbw; /* FB_W_SOF1 of the last two renders the hook saw, newest first, and
                                            * the VRAM page signature (fb_sig) of that buffer at the time */
u64 g_c3d_flip_ticks;
static u64 g_flip_t0;           /* the tick the flip that runs began at (the swap: clock of the gpu: line) */
/* What a top picture is for the screens: the mode it is shown in and why (the log), a pair (its right eye on a target of
 * its own), in 3D (taken back when the slider goes down), with a HUD, the framebuffer view. */
typedef struct TopPic {
    int mode;
    const char *why;
    u8 pair, in3d, hud, use_fb;
} TopPic;
/* The picture drawn before its turn (config present_early; "drawn early, shown in turn" below) */
static struct {
    int on;                     /* it is drawn, or the chip still draws it, and the game has not flipped to it */
    int lost;                   /* a frame for the bottom screen alone has drawn over the bottom target since */
    int over;                   /* one was dropped: its targets no longer hold the picture on the top screen */
    C3D_RenderTarget *left, *right, *bottom; /* what it is drawn on; right, bottom: or NULL */
    TopPic pic;
} g_early;
static int g_early_mode;        /* the config key, 0 where it cannot be */
static void early_poly(void);
enum { EARLY_NO_TRY, EARLY_NO_JOB, EARLY_NO_CHIP };
static int g_early_no;          /* why the held picture was not drawn early the last time it was tried */
static u32 g_dark_front;        /* g_hud_dark as it was for the picture on the top screen: a frame for the bottom screen
                                 * alone goes by it */
static u32 g_pt_ref;
static u32 g_fog_color; /* PICA order: 0x00BBGGRR */

/* Table fog folded per frame: FOG_DENSITY and the 128 FOG_TABLE entries as
 * visibility + slope, so a vertex costs a multiply, a clamp and a lerp. */
static float g_fog_dens;

/* Table fog (TSP fog control 0) on a 3D polygon. */
static inline int poly_fog(u32 list, u32 tsp) {
#ifdef PVR_NO_FOG
    (void)list; (void)tsp;
    return 0;
#else
    return list != 0xFF && ((tsp >> 22) & 3) == 0;
#endif
}

static u32 g_frame_w = 640, g_frame_h = 480;
static u32 g_last_render_frame;
static u32 g_renders;

/* Fallback framebuffer texture (VRAM display path). */
static C3D_Tex g_fbtex;
static C3D_Tex g_ramp;      /* 256x64: RGB = offset brightness along u, A = fog visibility along v */
static C3D_Tex g_ramp_b;    /* config colofs, instead of g_ramp on unit 1: B along u, A = fog visibility along v */
static C3D_Tex g_ramp_rg;   /* config colofs, on unit 2: R along u, G along v */
/* The two ramps of colofs are small for the chip's texture cache: a texel is five steps of a part, and the chip's smooth
 * filter makes the steps between. kr in the two *_rgb.v.pica holds 1 / (5 * OFS_RAMP) and half a texel. */
#define OFS_RAMP 64u
#define OFS_TEXEL(x) ((x) < 51u ? (x) * 5u : 255u)
static int g_fbtex_ok;

/* ---- screen mapping ---------------------------------------------------------
 * DC pixel (x, y) -> top screen pixel (g_top_x0 + x*g_top_w/W, y*240/H). The top
 * screen is a 240x400 buffer rotated 90 degrees: ndc_x = 1 - sy/120, ndc_y = 1 - sx/200.
 * Config aspect: stretch (default) x 0, w 400 (the whole screen); 4:3 x 40, w 320 (side bars). Set once
 * by pvr_c3d_init, before any uniform or scissor is made. The one place of the top picture's
 * placement: to_clip(), the shader uniforms (kpos.y = 1 - x0/200, xform.x = -(w/200)/W), the scissor
 * and the screenshots read these. (The bottom screen has its own mapping, draw_hud.) */
static int g_top_x0 = 40, g_top_w = 320;

static float g_zmin, g_zscale;

static inline void to_clip(float x, float y, float z, float *out) {
    float sx = (float)g_top_x0 + x * ((float)g_top_w / (float)g_frame_w);
    float sy = y * (240.0f / (float)g_frame_h);
    /* w = 1/z <= 1e6: the PICA keeps attributes as float24 (16-bit mantissa); and finite positions only, as
     * the GPU path's shader (pvr_gpu.v.pica klim: a NaN or infinite position stops the real PICA for good) */
    if (!(z > 1e-6f)) z = 1e-6f;
    if (z > 1e6f) z = 1e6f;
    float w = 1.0f / z;
    float d = (z - g_zmin) * g_zscale;
    if (d < 0.0f) d = 0.0f;
    if (d > 1.0f) d = 1.0f;
    float nx = 1.0f - sy / 120.0f, ny = 1.0f - sx / 200.0f;
    if (nx != nx || ny != ny) { /* NaN: behind the far plane, so its triangles are clipped away (pvr_gpu.v.pica klim) */
        out[0] = out[1] = 0.0f;
        out[2] = 1e6f * w;
        out[3] = w;
        return;
    }
    nx = nx > -1e6f ? (nx < 1e6f ? nx : 1e6f) : -1e6f;
    ny = ny > -1e6f ? (ny < 1e6f ? ny : 1e6f) : -1e6f;
    out[0] = nx * w;
    out[1] = ny * w;
    out[2] = -d * w;
    out[3] = w;
}

/* ---- textures ------------------------------------------------------------------ */

static inline u32 morton(u32 x, u32 y) {
    return (x & 1) | ((y & 1) << 1) | ((x & 2) << 1) | ((y & 2) << 2) | ((x & 4) << 2) | ((y & 4) << 3);
}

/* PICA textures are 8x8 Morton tiles and t = 0 is the last row in memory,
 * so image row y goes to memory row h-1-y (UVs then map as on the PVR). */
static inline u32 tile_offset(u32 x, u32 y, u32 w, u32 h) {
    y = h - 1 - y;
    return ((y >> 3) * (w >> 3) + (x >> 3)) * 64 + morton(x & 7, y & 7);
}

static GPU_TEXCOLOR tex_format(u32 tcw) {
    switch ((tcw >> 27) & 7) {
    case 0: return GPU_RGBA5551;
    case 1: return GPU_RGB565;
    case 2: return GPU_RGBA4;
    default: return GPU_RGBA8;
    }
}

/* One image (a mip level: w x h at data) of ARGB8 texels in the PICA's tiled layout; the caller flushes. */
static void tex_upload_img(void *data, int w, int h, GPU_TEXCOLOR fmt, const u32 *argb) {
    /* tile_offset(x, y, w, h) split into a part of x and a part of y (disjoint bits, so the sum is the same):
     * xoff[x] = (x >> 3) * 64 + morton(x & 7, 0); row = (yy >> 3) * (w >> 3) * 64 + morton(0, yy & 7), yy = h - 1 - y */
    static u32 xoff[1024];
    for (u32 x = 0; x < (u32)w; x++) xoff[x] = (x >> 3) * 64 + morton(x & 7, 0);
    if (fmt == GPU_RGBA8) {
        u32 *dst = (u32 *)data;
        for (int y = 0; y < h; y++) {
            u32 yy = (u32)(h - 1 - y);
            u32 *drow = dst + (yy >> 3) * ((u32)w >> 3) * 64 + morton(0, yy & 7);
            const u32 *src = argb + y * w;
            for (int x = 0; x < w; x++) {
                u32 c = src[x];
                drow[xoff[x]] = (c << 8) | (c >> 24); /* RGBA in a little-endian word: 0xRRGGBBAA */
            }
        }
    } else {
        u16 *dst = (u16 *)data;
        for (int y = 0; y < h; y++) {
            u32 yy = (u32)(h - 1 - y);
            u16 *drow = dst + (yy >> 3) * ((u32)w >> 3) * 64 + morton(0, yy & 7);
            const u32 *src = argb + y * w;
            for (int x = 0; x < w; x++) {
                u32 c = src[x];
                u32 a = c >> 24, r = (c >> 16) & 0xFF, g = (c >> 8) & 0xFF, b = c & 0xFF;
                u16 p;
                if (fmt == GPU_RGBA5551) p = (u16)(((r >> 3) << 11) | ((g >> 3) << 6) | ((b >> 3) << 1) | (a >> 7));
                else if (fmt == GPU_RGB565) p = (u16)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
                else p = (u16)(((r >> 4) << 12) | ((g >> 4) << 8) | ((b >> 4) << 4) | (a >> 4));
                drow[xoff[x]] = p;
            }
        }
    }
}

/* ---- the game's own mip levels (config mips; docs/design/rendering.md "Mip levels") ---------------------------------
 * Most of SA's textures carry a Dreamcast mip chain (TCW bit 31: 565 VQ and 565 twiddled mip-mapped are most of the
 * decodes). The PVR picks one level per pixel; at 400x240 nearly every surface is minified, so sampling only the top
 * level made distant sand, water and walls sparkle. A mip-mapped texture is now created with
 * maxLevel = log2(w) - 3 and every level of 8x8 and up is decoded into its place (the levels below 8x8 are left out:
 * the PICA's smallest level is 8x8, so the LOD is clamped there). Filters per batch: tex_param (mip filter) and
 * tex_lod (the TSP's D adjust as the LOD bias). */
u32 g_tex_mip_decodes;    /* mip-mapped textures decoded with their lower levels */
u64 g_tex_mip_texels;     /* texels of those lower levels (the extra decode work) */

static int tex_init(C3D_Tex *t, int w, int h, GPU_TEXCOLOR fmt, int nlv) {
    return C3D_TexInitWithParams(t, NULL, (C3D_TexInitParams){(u16)w, (u16)h, (u8)nlv, fmt, GPU_TEX_2D, false});
}

/* Levels 1 .. maxLevel of a texture whose level 0 was just written (the decode scratch g_decode is free again);
 * the caller flushes the whole texture. Square: a mip-mapped texture's h is its w. */
static void tex_levels(Tex *slot, const PvrFrame *f, u32 tcw, u32 tsp, GPU_TEXCOLOR fmt) {
    int n = slot->tex.maxLevel;
    if (!n) return;
    g_tex_mip_decodes++;
    for (int lv = 1; lv <= n; lv++) {
        void *p = C3D_Tex2DGetImagePtr(&slot->tex, lv, NULL);
        int s = slot->w >> lv;
        g_tex_mip_texels += (u32)s * (u32)s;
        if (fmt != GPU_RGBA8 && pvr_tex_decode_pica16_lv(f, tcw, tsp, (u32)lv, (u16 *)p)) continue;
        if (!pvr_tex_decode_lv(f, tcw, tsp, (u32)lv, g_decode)) memset(g_decode, 0xFF, (size_t)s * s * 4);
        tex_upload_img(p, s, s, fmt, g_decode);
    }
}

static u32 g_vram_epoch[VRAM_SIZE >> 12];

/* Turn this frame's VRAM write flags into page epochs; returns the number of pages written. */
static u32 vram_epochs_update(void) {
    u32 dirty = 0;
    for (u32 p = 0; p < (VRAM_SIZE >> 12); p += 4) {
        u32 four;
        memcpy(&four, &g_vram_dirty[p], 4); /* 4 pages' flags at once: almost every render writes one page */
        if (!four) continue;
        for (u32 k = p; k < p + 4; k++)
            if (g_vram_dirty[k]) { g_vram_dirty[k] = 0; g_vram_epoch[k]++; dirty++; }
    }
    return dirty;
}

/* Signature of the VRAM pages under the framebuffer at 32-bit offset a32 (FB_R_SIZE: lines x (words +
 * modulus - 1), both fields of an interlaced frame): it grows with every CPU or DMA write there (pending
 * write flags count until vram_epochs_update folds them in). Renders on the 3DS never write VRAM. The 32-bit
 * area interleaves its two 4 MB banks word by word in the 64-bit storage order, so a range within one bank
 * covers every page between the mapped ends (cut at the bank's end), and SA's two buffers (0x200000 and
 * 0x600000, one in each bank) share their pages: a write to either changes both signatures. */
static u32 fb_sig(u32 a32) {
    u32 sz = *holly_reg_ptr(0x005F805Cu);
    u32 words = (sz & 0x3FF) + 1, lines = ((sz >> 10) & 0x3FF) + 1, mod = (sz >> 20) & 0x3FF;
    u32 len = lines * (words + (mod ? mod - 1 : 0)) * 4u;
    if (len > 0x200000u) len = 0x200000u;
    a32 &= 0x007FFFFCu;
    u32 bank_end = (a32 | 0x003FFFFFu) + 1;
    u32 last = a32 + len - 4;
    if (last >= bank_end) last = bank_end - 4;
    u32 p0 = vram_map32(a32) >> 12, p1 = vram_map32(last) >> 12, sig = 0;
    for (u32 p = p0; p <= p1 && p < (VRAM_SIZE >> 12); p++) sig += g_vram_epoch[p] + g_vram_dirty[p];
    return sig;
}

/* A render the hook saw draws into FB_W_SOF1 = w1 (on the Dreamcast). */
static void fbw_note(u32 w1) {
    if (g_nfbw && g_fbw[0] == w1) {
        g_fbw_sig[0] = fb_sig(w1);
        return;
    }
    g_fbw[1] = g_fbw[0];
    g_fbw_sig[1] = g_fbw_sig[0];
    g_fbw[0] = w1;
    g_fbw_sig[0] = fb_sig(w1);
    if (g_nfbw < 2) g_nfbw++;
}

/* FB_R_SOF1 names a buffer one of the last two renders drew, and nothing has written it since: the TV
 * shows that render's picture, not what the VRAM holds on the 3DS. */
static int fb_is_render(void) {
    static u32 logged, last_r1 = ~0u;
    u32 r1 = *holly_reg_ptr(0x005F8050u) & 0x00FFFFFCu;
    for (u32 i = 0; i < g_nfbw; i++) {
        if (g_fbw[i] != r1) continue;
        if (fb_sig(r1) == g_fbw_sig[i]) return 1;
        if (r1 != last_r1 && logged < 8) { /* once per buffer in a row: the VRAM view is shown */
            logged++;
            dc_log("c3d: frame %lu FB_R_SOF1 %06lX was written after its render: VRAM framebuffer shown\n",
                   (unsigned long)dc_stats()->frames, (unsigned long)r1);
        }
        last_r1 = r1;
        return 0;
    }
    last_r1 = ~0u;
    return 0;
}

static inline u32 tex_bucket(u32 tcw, u32 sz) {
    return ((tcw ^ (sz << 26)) * 0x9E3779B1u) >> 21;
}

static void tex_unlink(Tex *t) {
    if (!t->hashed) return;
    s16 *p = &g_tex_head[tex_bucket(t->tcw, t->tsp_size)];
    s16 idx = (s16)(t - g_tex);
    while (*p != idx) p = &g_tex[*p].hnext;
    *p = t->hnext;
    t->hashed = 0;
}

static void tex_link(Tex *t) {
    u32 b = tex_bucket(t->tcw, t->tsp_size);
    t->hnext = g_tex_head[b];
    g_tex_head[b] = (s16)(t - g_tex);
    t->hashed = 1;
}

/* Out of linear memory (a texture, or on the GPU path a TA vertex array):
 * drop the textures not used by the last two renders, except those the
 * frame in flight may still sample (several renders can run between two
 * presents). The pending frame's textures were used by the latest render. */
/* Linear memory is short: the kept disc files (hle.h gd_keep_open) give theirs back, once. 1: there was some. */
static int lin_give(void) {
    void *const m = gd_keep_close();
    if (!m) return 0;
    linearFree(m);
    dc_log("c3d: linear memory short: the kept disc files gave theirs back (free now %luK)\n", (unsigned long)(linearSpaceFree() >> 10));
    return 1;
}

static void tex_evict_old(void) {
    g_tex_evictions++;
    for (int i = 0; i < TEX_N; i++)
        if (g_tex[i].valid && g_tex[i].last_used + 2 < g_use_counter && !tex_in_flight(g_tex[i].last_used)) {
            C3D_TexDelete(&g_tex[i].tex);
            g_tex[i].valid = 0;
            pvr_texv_drop(&g_tex[i].v);
        }
}

/* Text windows (config text_filter; docs/design/rendering.md "Text windows"): the game draws each subtitle line and each hint
 * window as ONE flat quad of a scan-order ARGB1555 picture of the text (font bitmap, 1 bit, one ink colour, the rest
 * 0x0000), one texel per Dreamcast pixel, point sampled. On the 400x240 top screen (0.625 x 0.5) point sampling skips
 * whole texel rows and columns and the letters break up. text_cand() (header: cheap, no vertices) and text_quad()
 * (the job: the quad is the texture's size at 1/w 0.8333) recognise them; the texture is then decoded under a key
 * with TCW_TEXT set (bits 21-24 of a TCW are unused for a non-palette format; the real TCW is passed on without it,
 * so the same VRAM texture drawn any other way is a separate, untouched cache entry) with the fully transparent
 * texels given the ink's colour, and the batch is drawn with bilinear filtering. Bilinear blends colour and alpha
 * separately, so transparent black next to ink would darken the edge; with the ink's colour in the transparent
 * texels the edge fades in coverage only (the text's colour is kept). */
#define TCW_TEXT (1u << 24)

#define TEXT_DBG_N 4
typedef struct TextDbg { /* the first candidates of a frame, for the "text:" log lines */
    u32 pcw, isp, tsp, tcw, tris;
    float x0, y0, x1, y1, z, u0, v0, u1, v1;
    int quad;
} TextDbg;

/* The PICA RGBA5551 texels of a text window's picture (A in bit 0): every texel with alpha 0 takes the colour of the
 * last ink texel before it in memory order (the first ink texel for those before any), alpha stays 0. */
static void text_fringe(u16 *px, u32 n) {
    u32 ink = 0, i = 0;
    while (i < n && !(px[i] & 1)) i++;
    if (i == n) return; /* no ink at all (an empty line): nothing to blend with */
    ink = px[i] & 0xFFFEu;
    for (i = 0; i < n; i++) {
        u32 t = px[i];
        if (t & 1) ink = t & 0xFFFEu;
        else px[i] = (u16)ink;
    }
}

static Tex *get_tex_body(const PvrFrame *f, u32 tcw, u32 tsp, int scan);
/* A texture of the frame's polygons (scan: a movie picture is decoded only where they can sample it). */
static Tex *get_tex(const PvrFrame *f, u32 tcw, u32 tsp) {
    u32 w = emu_where_set(EW_C3D_TEX);
    Tex *t = get_tex_body(f, tcw, tsp, 1);
    g_emu_where = w;
    return t;
}
/* ... for a quad that is not one of the frame's triangles (the whole of a movie picture). */
static Tex *get_tex_whole(const PvrFrame *f, u32 tcw, u32 tsp) {
    u32 w = emu_where_set(EW_C3D_TEX);
    Tex *t = get_tex_body(f, tcw, tsp, 0);
    g_emu_where = w;
    return t;
}

/* Decode a movie picture's region into the slot and flush those texels (its last rows * w * 4 bytes). */
static int yuv_decode(Tex *slot, const PvrFrame *f, u32 tcw, u32 tsp, u32 cols, u32 rows) {
    if (!pvr_tex_decode_yuv_pica_part(f, tcw, tsp, (u32 *)slot->tex.data, cols, rows)) return 0;
    const u32 w = (u32)slot->w, h = (u32)slot->h;
    cols = cols >= w ? w : (cols + 7) & ~7u;
    rows = rows >= h ? h : (rows + 7) & ~7u;
    slot->ycols = (u16)cols;
    slot->yrows = (u16)rows;
    if (rows == h) c3d_flush_tex(&slot->tex);
    else c3d_flush((u8 *)slot->tex.data + (size_t)(h - rows) * w * 4, (u32)rows * w * 4);
    return 1;
}

/* ---- made levels (config mipmake; core/video/pvr_mipmake.h; docs/design/rendering.md "Made levels") ----------------
 * A texture without a mip chain of its own gets one, made here from the decoded picture, once the game has drawn it on
 * something that is not flat and keeps it (pvr_made_due). The picture moves to new memory with room for the levels, so a
 * texture that never needs them costs nothing. MADE_BUDGET: once a render has worked through so many texels of full
 * pictures it starts no further texture (the one that crosses the line is finished). MADE_FREE: levels are made only
 * where so much linear memory stays free after them (later textures may take it); where less would be left the textures
 * no picture uses any more go first, at most once in MADE_EVICT renders. */
#define MADE_BUDGET (64 * 1024)
#define MADE_FREE (2u << 20)
#define MADE_EVICT 600u
static struct { u32 made, put_off, changed; u64 texels, ticks; } g_made; /* for the log; changed: contents that had levels */
static int g_made_left;                    /* of MADE_BUDGET, set at each post */
static int g_made_hide;                    /* config mipmake_ab: this picture is drawn as without them */

static void tex_make(Tex *t, u32 n, u32 prev_used) {
    static u32 evicted;
    const u32 w = (u32)t->w, h = (u32)t->h, full = w * h, low = pvr_made_texels(w, h, n);
    if (!n || t->tex.maxLevel || g_made_left <= 0) return; /* no budget left: at the next render */
    const u64 t0 = svcGetSystemTick();
    if (t->made.room < n) {
        const u32 need = (full + low) * 2 + MADE_FREE;
        if (linearSpaceFree() < need && g_use_counter - evicted > MADE_EVICT) {
            evicted = g_use_counter;
            tex_evict_old();
        }
        const int busy = tex_in_flight(prev_used);
        C3D_Tex nt;
        if (linearSpaceFree() < need || (busy && g_ndefer >= 16) || !tex_init(&nt, (int)w, (int)h, t->tex.fmt, (int)n)) {
            pvr_made_put_off(&t->made);
            g_made.put_off++;
            return;
        }
        nt.maxLevel = 0;
        memcpy(nt.data, t->tex.data, full * 2);
        if (!busy) C3D_TexDelete(&t->tex);
        else tex_defer_free(&t->tex); /* half the list is free (above) */
        t->tex = nt;
        t->pa3 = osConvertVirtToPhys(nt.data) >> 3;
        t->made.room = (u8)n;
    }
    u16 *src = (u16 *)t->tex.data;
    for (u32 lv = 1; lv <= n; lv++) {
        const u32 sw = w >> (lv - 1), sh = h >> (lv - 1);
        u16 *dst = src + sw * sh; /* the levels lie one behind the other */
        pvr_made_down(dst, src, sw, sh, (t->tcw >> 27) & 7, lv);
        src = dst;
    }
    c3d_flush(t->tex.data, (full + low) * 2);
    t->made.n = (u8)n;
    g_made_left -= (int)full;
    g_made.made++;
    g_made.texels += low;
    g_made.ticks += svcGetSystemTick() - t0;
}

static Tex *get_tex_body(const PvrFrame *f, u32 tcw, u32 tsp, int scan) {
    u32 sz = tsp & 0x3F;
    u32 key_tcw = tcw;   /* the cache key: with TCW_TEXT for a text window's picture (text_cand) */
    const int text = (tcw & TCW_TEXT) != 0;
    tcw &= ~TCW_TEXT;    /* the real TCW from here on */
    int w = pvr_tex_w(tsp), h = pvr_tex_h(tsp);
    if ((tcw >> 31) & 1) h = w;
    if ((u32)w * (u32)h * 4u > DECODE_BYTES) { /* larger than the decode scratch: drawn untextured */
        if (g_tex_too_big++ < 4) dc_log("c3d: texture %dx%d larger than the decode scratch, not drawn\n", w, h);
        return NULL;
    }
    int yuv = pvr_tex_yuv_scan(tcw);
    u32 ycols = 0, yrows = 0;
    if (yuv) pvr_yuv_need(f, tcw, sz, (u32)w, (u32)h, scan, &ycols, &yrows);
    Tex *slot = NULL;
    for (int i = g_tex_head[tex_bucket(key_tcw, sz)]; i >= 0; i = g_tex[i].hnext) {
        Tex *t = &g_tex[i];
        if (t->valid && t->tcw == key_tcw && t->tsp_size == sz) {
            /* Already checked this frame: VRAM cannot change during a render. A movie picture drawn wider than
             * it was decoded (never in the game's movies) gets the rest in place: no draw of an earlier frame
             * samples the texels that change. */
            if (t->last_used == g_use_counter) {
                if (yuv && (ycols > t->ycols || yrows > t->yrows))
                    yuv_decode(t, f, tcw, tsp, ycols > t->ycols ? ycols : t->ycols, yrows > t->yrows ? yrows : t->yrows);
                return t;
            }
            slot = t;
            break;
        }
    }
    u32 prev_used = slot ? slot->last_used : 0;
    if (slot) {
        /* Decode again exactly when the bytes it reads or its palette changed: pvr_texv_validate looks only at the
         * pages whose write epoch moved, and at the bytes of the texture in them (a page also holds other
         * textures). Movie pictures (scan-order YUV): every page write was a new picture, decoded exactly once
         * (1,149 of them over the play2 replay), so a page write always decodes again. */
        int redo = pvr_texv_validate(&slot->v, f, tcw, tsp, g_vram_epoch);
        slot->last_used = g_use_counter;
        if (!redo) {
            if (yuv && (ycols > slot->ycols || yrows > slot->yrows))  /* the same picture drawn wider (as above) */
                yuv_decode(slot, f, tcw, tsp, ycols > slot->ycols ? ycols : slot->ycols,
                           yrows > slot->yrows ? yrows : slot->yrows);
            if (g_cfg.mipmake && pvr_made_due(&slot->made)) tex_make(slot, pvr_made_levels(tcw, tsp), prev_used);
            return slot;
        }
        /* same texture, new contents: re-decode below */
        g_made.changed += slot->made.n != 0;
        pvr_made_changed(&slot->made);
    }
    int fresh = !slot;
    if (!slot) {
        for (int i = 0; i < TEX_N; i++)
            if (!g_tex[i].valid) { slot = &g_tex[i]; break; }
        if (!slot) {
            slot = &g_tex[0];
            for (int i = 1; i < TEX_N; i++)
                if (g_tex[i].last_used < slot->last_used) slot = &g_tex[i];
        }
        prev_used = slot->last_used;
    }
    GPU_TEXCOLOR fmt = tex_format(tcw);
    /* the game's own mip levels of 8x8 and up (config mips; levels below 8x8 are left out, the PICA's smallest) */
    int nlv = g_cfg.mips ? pvr_tex_mip_levels(tcw, tsp) : 0;
    /* A texture the frame on the GPU may sample is not rewritten in place:
     * it gets new memory and the old is freed after the next FrameBegin. */
    int busy = slot->valid && tex_in_flight(prev_used);
    int other = slot->valid && (slot->w != w || slot->h != h || slot->tex.fmt != fmt || slot->tex.maxLevel != nlv);
    if (slot->valid && (busy || other)) {
        if (!busy) { C3D_TexDelete(&slot->tex); slot->valid = 0; }
        else if (tex_defer_free(&slot->tex)) slot->valid = 0;
        else if (other) { C3D_TexDelete(&slot->tex); slot->valid = 0; }
        /* else: deferral list full, re-upload in place (a one-frame glitch at worst) */
    }
    if (!slot->valid) {
        if (!tex_init(&slot->tex, w, h, fmt, nlv) && !(lin_give() && tex_init(&slot->tex, w, h, fmt, nlv))) {
            tex_evict_old();
            if (!tex_init(&slot->tex, w, h, fmt, nlv) && !(nlv && tex_init(&slot->tex, w, h, fmt, 0))) {
                if (g_st.tex_fail++ < 8)
                    dc_log("c3d: texture %dx%d fmt %d does not fit (linear free %luK)\n", w, h, (int)fmt,
                           (unsigned long)(linearSpaceFree() >> 10));
                tex_unlink(slot); /* the slot is empty now */
                pvr_texv_drop(&slot->v);
                return NULL;
            }
        }
        slot->pa3 = osConvertVirtToPhys(slot->tex.data) >> 3;
        slot->valid = 1;
        slot->w = w;
        slot->h = h;
        slot->made.room = 0;
    }
    if (!slot->hashed || slot->tcw != key_tcw || slot->tsp_size != sz) {
        tex_unlink(slot);
        slot->tcw = key_tcw;
        slot->tsp_size = sz;
        tex_link(slot);
    }
    if (fresh) pvr_texv_fresh(&slot->v, f, tcw, tsp, g_vram_epoch); /* what this entry will hold */
    if (fresh) slot->made = (PvrMade){.room = slot->made.room};
    slot->last_used = g_use_counter;
    slot->gen++;
    g_tex_decodes++;
    /* YUV pictures go straight into the texture, the same words as the
     * generic decode + upload (tests/yuv_tex_check.c) at about 8 instead of
     * 62 ARM instructions a texel, and only where this frame's draws can
     * sample them (pvr_yuv_need: 328 x 456 of 512 x 512 in the movies) */
    if (yuv && fmt == GPU_RGBA8 && yuv_decode(slot, f, tcw, tsp, ycols, yrows)) return slot;
    slot->ycols = (u16)w;                           /* the decodes below write every texel */
    slot->yrows = (u16)h;
    /* 1555, 565 and 4444 (all the other textures SA decodes): the same 16-bit texels as the generic decode +
     * upload (tests/tex16_check.c) at about 2-5 instead of 59 ARM instructions a texel */
    if (fmt != GPU_RGBA8 && pvr_tex_decode_pica16(f, tcw, tsp, (u16 *)slot->tex.data)) {
        if (text && fmt == GPU_RGBA5551) text_fringe((u16 *)slot->tex.data, (u32)w * (u32)h);
        tex_levels(slot, f, tcw, tsp, fmt);
        c3d_flush_tex(&slot->tex);
        return slot;
    }
    if (!pvr_tex_decode(f, tcw, tsp, g_decode)) memset(g_decode, 0xFF, (size_t)w * h * 4);
    tex_upload_img(slot->tex.data, w, h, fmt, g_decode);
    tex_levels(slot, f, tcw, tsp, fmt);
    c3d_flush_tex(&slot->tex);
    return slot;
}

/* Tex hold. At a level load the game writes the next act's textures over the VRAM of cached ones, then
 * submits one more render of the old scene with unchanged TCWs: it would sample the new bytes with the
 * old formats (Emerald Coast act 1 -> 2: part of the cave rock flashes purple for a field). Such a
 * render is dropped before anything is built, and the previous picture stays on screen.
 * frame_clobbered(): how many distinct cached textures this frame draws whose VRAM content was
 * rewritten under the cache entry (the bytes it reads or its palette differ), counted up to
 * TEX_HOLD_MIN. It decodes nothing and changes no slot (get_tex does that if the frame is drawn).
 * At most two renders in a row are held. The rule runs only for a render that follows a bulk VRAM write
 * of TEX_HOLD_PAGES pages (256 KB) or more, as the level loads write. The game writes one page in every
 * render (37,744 of 38,267 renders of a 77,000-field play session wrote just that), so "pages were
 * written" says nothing; the swaps it makes while playing and in cutscenes (an NPC's or a face's textures:
 * 4 to 14 changed in one render) come with that page or with a periodic 18-page upload and must be drawn,
 * and held they froze a good picture for 2 renders. In four host replays (SA_TEXSTATS=1, pvr_soft.c) the
 * rule fires only on the title screen's first render, the first render of a cutscene (black) and the
 * Emerald Coast act 1 -> 2 render. */
#define TEX_HOLD_MIN 4
#define TEX_HOLD_PAGES 64
static u32 g_probe_stamp;
static u32 g_clobber_hold;

static u32 frame_clobbered(const PvrFrame *f) {
    u32 n = pvr_frame_npolys(f), cnt = 0, last_tcw = 0, last_sz = 0xFFFFFFFFu;
    g_probe_stamp++;
    for (u32 pi = 0; pi < n && cnt < TEX_HOLD_MIN; pi++) {
        const PvrPoly *pp = &f->polys[pi];
        if (!((pp->isp >> 25) & 1) || pvr_tex_yuv_scan(pp->tcw)) continue;
        u32 sz = pp->tsp & 0x3F;
        if (pp->tcw == last_tcw && sz == last_sz) continue; /* the polygon before had it */
        last_tcw = pp->tcw;
        last_sz = sz;
        Tex *t = NULL;
        for (int i = g_tex_head[tex_bucket(pp->tcw, sz)]; i >= 0; i = g_tex[i].hnext)
            if (g_tex[i].valid && g_tex[i].tcw == pp->tcw && g_tex[i].tsp_size == sz) { t = &g_tex[i]; break; }
        if (!t || t->probe == g_probe_stamp) continue;
        t->probe = g_probe_stamp;
        if (pvr_texv_dirty(&t->v, f, pp->tcw, pp->tsp, g_vram_epoch)) cnt++;
    }
    return cnt;
}

/* ---- STARTRENDER hook ------------------------------------------------------------ */

static inline void put_col(u8 *o, u32 c, int use_alpha) {
    o[0] = (u8)(c >> 16);
    o[1] = (u8)(c >> 8);
    o[2] = (u8)c;
    o[3] = use_alpha ? (u8)(c >> 24) : 255;
}

/* The perf line's tex: every 16th get_tex call (a texture other than the batch before's) is timed with two clock reads,
 * which are system calls (117-150 ticks each in Azahar), and scaled by 16, so the clock itself is most of what the line
 * shows (play: 580-660 such calls a render, 0.46 ms/render shown, an estimate). */
#define TEX_TIMED(n) (((n) & 15) == 0)

u64 g_c3d_render_ticks, g_c3d_present_ticks;
u64 g_c3d_wait_ticks; /* part of present spent waiting for the GPU (C3D_FrameBegin) */
u64 g_rt_tex, g_rt_tris; /* render breakdown */

/* Render statistics (hw.h C3dStats): verts = vertices drawn including the
 * background quad (GPU path: indices, same count), triangles left out because
 * the vertex/index buffer (vbo_tris) or the batch table was full. */
static void render_stats(u32 verts, u32 total, u32 drawn) {
    g_st.verts = verts;
    g_st.batches = g_nbatches;
    if (verts > g_st.verts_max) g_st.verts_max = verts;
    if (g_nbatches > g_st.batches_max) g_st.batches_max = g_nbatches;
    g_st.dropped += total - drawn;
}

static void pvr_c3d_render_inner(const PvrFrame *f);
static int pvr_c3d_present_inner(int force);
static void early_drop(void);
static void rj_join(void);                /* the render job in flight ends and its result is applied (emulation thread) */
static void rj_render(const PvrFrame *f); /* the render hook's second half */
void pvr_c3d_render(const PvrFrame *f) {
    u64 t0 = svcGetSystemTick(), fl0 = g_c3d_flip_ticks;
    hw_pmuph_mark(PP_EMU); /* hardware test: the counters per phase (hwsys.c): the emulation up to here */
    u32 where = emu_where_set(EW_C3D_RENDER);
    pvr_c3d_render_inner(f);
    g_emu_where = where;
    hw_pmuph_mark(PP_REN);
    u64 dt = svcGetSystemTick() - t0;
    g_c3d_render_ticks += dt - (g_c3d_flip_ticks - fl0); /* a flip present inside is present time */
    g_prof_exact += dt; /* runs inside sh4_run (STARTRENDER write) */
}

/* ---- display flips (config present) ---------------------------------------------------
 * The Dreamcast shows the buffer FB_R_SOF1 names. SA draws each render into FB_W_SOF1 and points FB_R_SOF1
 * at it only just before its next STARTRENDER (double buffering, 0x200000 / 0x600000: FB_R_SOF1 <= the
 * previous render's FB_W_SOF1, FB_W_SOF1 <= the other buffer, STARTRENDER, all on line 260), so a render is on
 * the TV from the next render on. present=flip (the default) does the same: a finished render is held
 * (g_held; its TA vertex array stays busy through g_pend_verts, so the TA captures the next frame into one
 * more array) and the next render first presents it when the FB_R_SOF1 of its STARTRENDER names the held
 * render's buffer. When it does not and the new render draws into the held render's buffer, the held one
 * is dropped (the Dreamcast never shows it); when it does not and the held render's buffer survives, a later
 * flip could still show it, and it is presented now (as present=now would have, one render later). The HUD
 * of a render goes to the bottom screen in that same present. A render the tex hold skips is never held:
 * the render after it finds FB_R_SOF1 naming the skipped render's buffer and nothing pending, so the
 * previous picture stays.
 * A held render is also shown without waiting for the next STARTRENDER when, at the end of a field, the live
 * FB_R_SOF1 already names its buffer (a game that points the display at a render without starting another,
 * or renders single-buffered with FB_R_SOF1 == FB_W_SOF1; pvr_c3d_present_inner). SA's double buffering points
 * FB_R_SOF1 at a render only just before the next STARTRENDER, so it is the flip above that shows its renders;
 * the live check fires for SA only when a field ends between that write and the STARTRENDER (3 of the 16,471
 * renders of the host replay play3b: the first, the one at the video init, one more), and then shows that
 * render the field or two earlier at which the TV flips.
 * present=now shows every render at the end of its own field, one render earlier than the Dreamcast: when the
 * game then stopped rendering (32 fields before a cutscene, after one render of the plaza with Sonic in his
 * default pose while the TV stays black) that render stayed on the screen for half a second, and the VRAM
 * framebuffer, black on the 3DS, for two fields (the fallback after 30 fields without a render, which flip
 * mode does not take while FB_R_SOF1 names a buffer our renders drew; fb_is_render).
 * After two renders in a row that do not follow the double buffering (FB_R_SOF1 is not the previous
 * render's FB_W_SOF1: a display the game fills some other way) renders are not held but shown at the end
 * of their field, as with present=now, until the game flips as above again.
 * With present_early (the default) the held render may be drawn already when the flip comes ("drawn early, shown in
 * turn" below): the rules here are the same for it, and showing it is then only a copy. */
static void flip_at_render(u32 r1, u32 w1) {
    if (r1 != g_pend_w1 && w1 == g_pend_w1) {
        if (g_early.on) early_drop();
        else g_pend_verts = g_pend_strips = NULL; /* the TA's again; a deferred release recycles at the next C3D_FrameBegin */
        g_pending = 0;
        g_held = 0;
        g_st.flip_drops++;
        return;
    }
    u64 t0 = svcGetSystemTick();
    u32 where = emu_where_set(EW_C3D_FLIP);
    g_flip_t0 = t0;
    g_in_flip = 1;
    if (pvr_c3d_present_inner(0)) g_flip_shown = 1;
    g_in_flip = 0;
    g_emu_where = where;
    u64 dt = svcGetSystemTick() - t0;
    g_c3d_flip_ticks += dt;
    g_c3d_present_ticks += dt;
    if (r1 == g_pend_w1) g_st.flips++;
    else g_st.flip_late++;
}

static void pvr_c3d_render_inner(const PvrFrame *f) {
    u32 tc = PVR_REG(f, 0x005F813Cu);
    u32 w = ((tc & 0x3F) + 1) * 32, h = (((tc >> 16) & 0xF) + 1) * 32;
    /* Skip small off-screen passes (render-to-texture is not supported). */
    if (w < 320 || h < 200) {
        ta_frame_release(f); /* the render job's protocol (ta.h): the hook ends every frame it gets */
        return;
    }
    /* the display flip of this STARTRENDER (FB_R_SOF1 as the game set it for it), before anything of the held
     * render (batches, uniforms, buffers) is touched */
    u32 r1 = PVR_REG(f, 0x005F8050u) & 0x00FFFFFCu, w1 = PVR_REG(f, 0x005F8060u) & 0x00FFFFFCu;
    rj_join(); /* the previous frame's job (render job: first, before any datum of the job is touched; rule 12) */
    if ((g_pending && g_held) || g_early.on) flip_at_render(r1, w1);
    g_flip_miss = g_nfbw && r1 == g_fbw[0] ? 0 : g_flip_miss + 1;
    g_frame_w = w > 640 ? 640 : w;
    g_frame_h = h > 480 ? 480 : h;
    g_use_counter++;
    g_renders++;
    u32 dirty_pages = vram_epochs_update();
    g_last_render_frame = (u32)dc_stats()->frames;
    fbw_note(w1);
    /* a render of cached textures that were just overwritten: skipped (see frame_clobbered), before the
     * batches and the index buffer a pending frame may still use are touched */
    if (dirty_pages >= TEX_HOLD_PAGES && g_cfg.tex_hold && g_clobber_hold < 2 && frame_clobbered(f) >= TEX_HOLD_MIN) {
        g_clobber_hold++;
        g_st.frames_held++;
        ta_frame_release(f);
        return;
    }
    g_clobber_hold = 0;

    rj_render(f); /* the texture lookups, the HUD's share of the game, then the build: here, or on the render-job worker */
    /* shown at the game's flip (see flip_at_render), or at the end of this field */
    g_held = g_cfg.present && g_flip_miss < 2;
    g_early_no = EARLY_NO_TRY;
    g_ta_poly_ask = g_early_mode >= 3 && g_held;
    g_pend_w1 = w1;
    g_pend_field = g_last_render_frame;
}

/* ---- GPU state per batch ------------------------------------------------------------ */

static const GPU_TESTFUNC k_depth_func[8] = {
    GPU_NEVER, GPU_LESS, GPU_EQUAL, GPU_LEQUAL, GPU_GREATER, GPU_NOTEQUAL, GPU_GEQUAL, GPU_ALWAYS,
};

static GPU_BLENDFACTOR blend_factor(u32 f, int is_src) {
    switch (f & 7) {
    case 0: return GPU_ZERO;
    case 1: return GPU_ONE;
    case 2: return is_src ? GPU_DST_COLOR : GPU_SRC_COLOR;
    case 3: return is_src ? GPU_ONE_MINUS_DST_COLOR : GPU_ONE_MINUS_SRC_COLOR;
    case 4: return GPU_SRC_ALPHA;
    case 5: return GPU_ONE_MINUS_SRC_ALPHA;
    case 6: return GPU_DST_ALPHA;
    default: return GPU_ONE_MINUS_DST_ALPHA;
    }
}

/* TEXUNIT0's LOD word for a batch: the texture's levels and the bias, the TSP's D adjust and the batch's own for the
 * target's size (Batch.flat_lod; core/video/pvr_picflat.h pvr_lod_word). flycast's GL renderer leaves punch-through polygons out
 * of mipmapping; SA draws no textured punch-through polygon in play3b (host SA_TEXSTATS "mipuse:"), so they are treated
 * as the others. */
static inline u32 tex_lod(Tex *t, u32 tsp, s32 flat_lod, int mk) {
    if (LIKELY(!mk)) return pvr_lod_word(t->tex.maxLevel, tsp, flat_lod);
    t->made.want = 1; /* config mipmake: the lookups to come make the levels; the full picture alone until then */
    return g_made_hide ? 0 : pvr_made_word(t->made.n, flat_lod);
}

/* the mip filter: the PVR's point and bilinear modes sample one level per pixel (NEAREST); its trilinear passes
 * (filter 2, 3) blend two (LINEAR) */
static inline GPU_TEXTURE_FILTER_PARAM tex_mip_filter(u32 tsp) { return ((tsp >> 13) & 3) >= 2 ? GPU_LINEAR : GPU_NEAREST; }

/* What bind_tex's texture state depends on (the batch caches compare it): filter, clamp and flip bits, D adjust, the
 * bias for the target's size */
static inline u32 tex_bind_key(const Batch *b) {
    return ((b->tsp >> 13) & 0x3F) | ((b->tsp >> 8) & 15) << 6 | ((u32)(u16)b->flat_lod << 16);
}

static void bind_tex(const Batch *b) {
    if (!b->tex) return;
    u32 tsp = b->tsp;
    int cu = (tsp >> 16) & 1, cv = (tsp >> 15) & 1, fu = (tsp >> 18) & 1, fv = (tsp >> 17) & 1;
    GPU_TEXTURE_WRAP_PARAM ws = cu ? GPU_CLAMP_TO_EDGE : fu ? GPU_MIRRORED_REPEAT : GPU_REPEAT;
    GPU_TEXTURE_WRAP_PARAM wt = cv ? GPU_CLAMP_TO_EDGE : fv ? GPU_MIRRORED_REPEAT : GPU_REPEAT;
    GPU_TEXTURE_FILTER_PARAM flt = ((tsp >> 13) & 3) ? GPU_LINEAR : GPU_NEAREST;
    C3D_TexSetWrap(&b->tex->tex, ws, wt);
    C3D_TexSetFilter(&b->tex->tex, flt, flt);
    C3D_TexSetFilterMipmap(&b->tex->tex, tex_mip_filter(tsp));
    /* the bias only (the texture's maxLevel stays: c3d_flush_tex sizes the flush by it) */
    if (b->tex->tex.maxLevel) b->tex->tex.lodBias = (u16)(tex_lod(b->tex, tsp, b->flat_lod, 0) & 0x1FFFu);
    C3D_TexBind(0, &b->tex->tex);
}

/* The VRAM framebuffer into g_fbtex (RGBA8, or RGB565 with fbtex16). The
 * 640x480 view goes through the decode scratch, idle during present.
 * Returns 0 (nothing to draw) without a texture or a framebuffer. */
static int fbtex_fill(int *pw, int *ph) {
    int w = 0, h = 0;
    u32 *pix = g_decode;
    if (!g_fbtex_ok || !dc_framebuffer_rgba(pix, 640, 480, &w, &h) || w <= 0 || h <= 0) return 0;
    if (g_fbtex.fmt == GPU_RGB565) { /* the Old 3DS default: half the linear memory */
        u16 *dst = (u16 *)g_fbtex.data;
        for (int y = 0; y < h && y < 512; y++)
            for (int x = 0; x < w && x < 1024; x++) {
                u32 c = pix[y * w + x]; /* 0xAABBGGRR */
                u32 r = c & 0xFF, g = (c >> 8) & 0xFF, b = (c >> 16) & 0xFF;
                dst[tile_offset((u32)x, (u32)y, 1024, 512)] = (u16)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
            }
    } else {
        u32 *dst = (u32 *)g_fbtex.data;
        for (int y = 0; y < h && y < 512; y++)
            for (int x = 0; x < w && x < 1024; x++) {
                u32 c = pix[y * w + x]; /* 0xAABBGGRR */
                u32 r = c & 0xFF, g = (c >> 8) & 0xFF, b = (c >> 16) & 0xFF;
                u32 o = tile_offset((u32)x, (u32)y, 1024, 512);
                dst[o] = (r << 24) | (g << 16) | (b << 8) | 0xFF;
            }
    }
    c3d_flush_tex(&g_fbtex);
    *pw = w;
    *ph = h;
    return 1;
}


/* ---- GPU vertex path: TexEnv --------------------------------------------------------
 * Stages 0-2 per key, plus the use-alpha rule: with TSP use-alpha off, the
 * vertex alpha is read as the constant 1 (alpha 255). */
typedef struct TexEnvSet { C3D_TexEnv e[3]; u8 valid; } TexEnvSet;
static TexEnvSet g_texenv[128];

/* bit 0 textured, 1-2 shading, 3 ignore tex alpha, 4 offset, 5 fog, 6 vertex alpha used.
 * Bits a stage does not read are left 0 (resp. 1 for bit 6) so fewer switches happen.
 * Offset and fog sample the ramp on unit 1: without it (g_ramp_ok 0) both are off. */
static u32 texenv_key(const Batch *b) {
    u32 tsp = b->tsp;
    u32 fog = g_ramp_ok ? (u32)poly_fog(b->list, tsp) : 0u, ua = (tsp >> 20) & 1;
    if (!b->tex) return (fog << 5) | (ua << 6);
    u32 shade = (tsp >> 6) & 3;
    if (shade < 2) ua = 1; /* decal, modulate: alpha from the texture or 1 */
    u32 ofs = b->ofs && g_ramp_ok;
    return 1u | (shade << 1) | (((tsp >> 19) & 1) << 3) | (ofs << 4) | (fog << 5) | (ua << 6);
}

static const TexEnvSet *texenv_get(u32 key) {
    TexEnvSet *s = &g_texenv[key & 127];
    if (s->valid) return s;
    int tex = key & 1, shade = (key >> 1) & 3, ignore_ta = (key >> 3) & 1, ofs = (key >> 4) & 1, fog = (key >> 5) & 1;
    GPU_TEVSRC va = ((key >> 6) & 1) ? GPU_PRIMARY_COLOR : GPU_CONSTANT; /* vertex alpha, or 1 */
    C3D_TexEnv *env = &s->e[0];
    C3D_TexEnvInit(env); /* constant colour 0xFFFFFFFF */
    if (!tex) {
        C3D_TexEnvSrc(env, C3D_RGB, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
        C3D_TexEnvSrc(env, C3D_Alpha, va, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
        C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);
    } else {
        GPU_TEVSRC talpha = ignore_ta ? GPU_CONSTANT : GPU_TEXTURE0;
        C3D_TexEnvColor(env, 0xFFFFFFFFu);
        switch (shade) {
        case 0: /* decal */
            C3D_TexEnvSrc(env, C3D_RGB, GPU_TEXTURE0, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
            C3D_TexEnvFunc(env, C3D_RGB, GPU_REPLACE);
            C3D_TexEnvSrc(env, C3D_Alpha, talpha, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
            C3D_TexEnvFunc(env, C3D_Alpha, GPU_REPLACE);
            break;
        case 1: /* modulate */
            C3D_TexEnvSrc(env, C3D_RGB, GPU_TEXTURE0, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
            C3D_TexEnvFunc(env, C3D_RGB, GPU_MODULATE);
            C3D_TexEnvSrc(env, C3D_Alpha, talpha, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
            C3D_TexEnvFunc(env, C3D_Alpha, GPU_REPLACE);
            break;
        case 2: /* decal alpha: tex * ta + base * (1 - ta), alpha = base */
            if (ignore_ta) {
                C3D_TexEnvSrc(env, C3D_RGB, GPU_TEXTURE0, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
                C3D_TexEnvFunc(env, C3D_RGB, GPU_REPLACE);
            } else {
                C3D_TexEnvSrc(env, C3D_RGB, GPU_TEXTURE0, GPU_PRIMARY_COLOR, GPU_TEXTURE0);
                C3D_TexEnvOpRgb(env, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_ALPHA);
                C3D_TexEnvFunc(env, C3D_RGB, GPU_INTERPOLATE);
            }
            C3D_TexEnvSrc(env, C3D_Alpha, va, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
            C3D_TexEnvFunc(env, C3D_Alpha, GPU_REPLACE);
            break;
        default: /* modulate alpha */
            C3D_TexEnvSrc(env, C3D_RGB, GPU_TEXTURE0, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
            C3D_TexEnvFunc(env, C3D_RGB, GPU_MODULATE);
            if (ignore_ta) {
                C3D_TexEnvSrc(env, C3D_Alpha, va, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
                C3D_TexEnvFunc(env, C3D_Alpha, GPU_REPLACE);
            } else {
                C3D_TexEnvSrc(env, C3D_Alpha, GPU_TEXTURE0, va, GPU_PRIMARY_COLOR);
                C3D_TexEnvFunc(env, C3D_Alpha, GPU_MODULATE);
            }
            break;
        }
    }
    /* Stage 1: offset colour, sampled from the grey ramp on unit 1. */
    env = &s->e[1];
    C3D_TexEnvInit(env);
    if (tex && ofs) {
        C3D_TexEnvSrc(env, C3D_RGB, GPU_PREVIOUS, GPU_TEXTURE1, GPU_PRIMARY_COLOR);
        C3D_TexEnvFunc(env, C3D_RGB, GPU_ADD);
    }
    /* Stage 2: fog, colour = previous * vis + fog colour * (1 - vis), vis from
     * the ramp's alpha (per-vertex visibility in texcoord1.v). The constant
     * (fog colour) is set when the stage is sent. */
    env = &s->e[2];
    C3D_TexEnvInit(env);
    if (fog) {
        C3D_TexEnvSrc(env, C3D_RGB, GPU_PREVIOUS, GPU_CONSTANT, GPU_TEXTURE1);
        C3D_TexEnvOpRgb(env, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_ALPHA);
        C3D_TexEnvFunc(env, C3D_RGB, GPU_INTERPOLATE);
    }
    s->valid = 1;
    return s;
}

/* Stages 0-2 through citro3d (background quad, framebuffer, PVR_RAW_CMDS=0). */
static void texenv_c3d(u32 key) {
    const TexEnvSet *s = texenv_get(key);
    C3D_TexEnv e2 = s->e[2];
    if ((key >> 5) & 1) e2.color = 0xFF000000u | g_fog_color;
    C3D_SetTexEnv(0, (C3D_TexEnv *)&s->e[0]);
    C3D_SetTexEnv(1, (C3D_TexEnv *)&s->e[1]);
    C3D_SetTexEnv(2, &e2);
}

/* Register values of a batch's depth test, alpha test and blending. */
static void batch_gpu_state(Batch *b, u32 pt_ref) {
    u32 isp = b->isp, tsp = b->tsp;
    int zmode = (isp >> 29) & 7;
    GPU_WRITEMASK wm = ((isp >> 26) & 1) ? GPU_WRITE_COLOR : GPU_WRITE_ALL;
    GPU_TESTFUNC dfunc;
    int alpha_on;
    GPU_BLENDFACTOR sf = GPU_ONE, df = GPU_ZERO;
    if (b->list == 0xFF) { /* background */
        dfunc = GPU_ALWAYS; wm = GPU_WRITE_ALL; alpha_on = 0;
    } else if (b->list == PVR_LIST_TRANS) { /* a cut-out (config tcut) writes depth and tests alpha at 0x80 */
        dfunc = GPU_GEQUAL; wm = b->cut ? GPU_WRITE_ALL : GPU_WRITE_COLOR; alpha_on = b->cut;
        sf = blend_factor(tsp >> 29, 1); df = blend_factor(tsp >> 26, 0);
    } else {
        dfunc = k_depth_func[zmode];
        alpha_on = b->list == PVR_LIST_PUNCH;
    }
    b->depth = 1u | (((u32)dfunc & 7) << 4) | ((u32)wm << 8);
    b->alpha = alpha_on ? (1u | ((u32)GPU_GEQUAL << 4) | ((b->cut ? 0x80u : pt_ref) << 8)) : ((u32)GPU_ALWAYS << 4);
    b->blend = (u32)GPU_BLEND_ADD | ((u32)GPU_BLEND_ADD << 8) | ((u32)sf << 16) | ((u32)df << 20) | ((u32)sf << 24) |
               ((u32)df << 28);
    b->texenv = texenv_key(b);
}

/* A cut-out's second pass (config tcut 1): the same triangles once more, where the texture's alpha is below 0x80,
 * blended without depth writes, as every translucent polygon is drawn without tcut. The first pass drops those
 * pixels; where every card at a pixel is below 0x80 (a card's soft edge, a hole between minified leaves) the wall
 * behind then showed undimmed: single bright pixels that came and went as the sampling moved. */
static inline u32 cut_soft_depth(u32 depth) { return (depth & ~(0x1Fu << 8)) | ((u32)GPU_WRITE_COLOR << 8); }
#define CUT_SOFT_ALPHA (1u | ((u32)GPU_LESS << 4) | (0x80u << 8))
static inline int cut_soft(const Batch *b) { return b->cut && g_cfg.tcut == 1; }

/* ---- GPU vertex path: TA vertex storage ---------------------------------------------
 * The TA captures straight into linear memory. An array still read by the
 * pending (rendered, not presented) or the in-flight frame is "busy": the
 * TA then captures into another one, and released busy arrays wait in
 * g_vdefer until present() has seen the GPU finish. Idle arrays are kept in
 * a small pool, so in steady state nothing is allocated.
 * The TA's strip arenas (stripjob, stripidx; g_ta_strip_block bytes each) come
 * from here too. One that a frame drawn by index reads is busy as an array is. */
#define VPOOL_N 6
#define VDEFER_N 32
static void *g_vpool[VPOOL_N], *g_vdefer[VDEFER_N];
static u32 g_nvpool, g_nvdefer;
u32 g_vert_leaks; /* released while busy with the defer list full (never expected) */
static u32 g_vert_lin, g_vert_lin_max; /* linear bytes of vertex arrays: in use, pooled, deferred */

static void vert_free(void *p) {
    g_vert_lin -= linearGetSize(p);
    linearFree(p);
}

static void vpool_put(void *p) {
    if (g_nvpool < VPOOL_N) g_vpool[g_nvpool++] = p;
    else vert_free(p);
}

static int vert_busy(const void *p) {
    if (UNLIKELY(p == g_s3d_shown_verts)) g_s3d_touched = 1; /* a capture into the pair's context, or its release */
    return p && (p == g_pend_verts || p == g_flight_verts || p == g_pend_strips || p == g_flight_strips);
}

/* A pooled block of s bytes for a request of n: arenas and vertex arrays do not take each other's (an array's size is
 * 344 KB times a power of two), so that each kind has the blocks it needs and no more. */
static inline int vert_fits(u32 s, u32 n) {
    return s >= n && (s - g_ta_strip_block < 4096u) == (n == g_ta_strip_block);
}

static void *vert_alloc(size_t bytes) {
    g_s3d_touched = 1; /* stereo 3D: the TA is capturing (and a texture may be evicted below) */
    int best = -1;
    u32 best_size = 0;
    for (u32 i = 0; i < g_nvpool; i++) {
        u32 s = linearGetSize(g_vpool[i]);
        if (vert_fits(s, bytes) && (best < 0 || s < best_size)) { best = (int)i; best_size = s; }
    }
    if (best >= 0) {
        void *p = g_vpool[best];
        g_vpool[best] = g_vpool[--g_nvpool];
        return p;
    }
    void *p = linearAlloc(bytes);
    if (!p) { /* drop the pool, then old textures */
        while (g_nvpool) vert_free(g_vpool[--g_nvpool]);
        p = linearAlloc(bytes);
        if (!p && lin_give()) p = linearAlloc(bytes);
    }
    if (!p && bytes != g_ta_strip_block) { /* (no texture goes for an arena: without one the triangles are made as ever) */
        tex_evict_old();
        p = linearAlloc(bytes);
    }
    if (p) {
        g_vert_lin += linearGetSize(p);
        if (g_vert_lin > g_vert_lin_max) g_vert_lin_max = g_vert_lin;
    }
    return p; /* NULL: the TA logs it and drops the triangles */
}

/* p's release was asked while it was busy: it waits in g_vdefer (recycled at the next C3D_FrameBegin) */
static int vert_deferred(const void *p) {
    for (u32 i = 0; i < g_nvdefer; i++)
        if (g_vdefer[i] == p) return 1;
    return 0;
}

static void vert_release(void *p) {
    if (!p) return;
    if (!vert_busy(p)) vpool_put(p);
    else if (g_nvdefer < VDEFER_N) g_vdefer[g_nvdefer++] = p;
    else g_vert_leaks++;
}

/* After C3D_FrameBegin: the GPU is idle, only the pending frame still counts. */
static void vert_recycle(void) {
    u32 n = 0;
    for (u32 i = 0; i < g_nvdefer; i++) {
        if (g_vdefer[i] == g_pend_verts || g_vdefer[i] == g_pend_strips) g_vdefer[n++] = g_vdefer[i];
        else vpool_put(g_vdefer[i]);
    }
    g_nvdefer = n;
}

/* ---- GPU vertex path: shader uniforms ------------------------------------------------ */

static void gpu_uniforms_upload(void) {
    if (!g_unif_valid || memcmp(g_xform, g_xform_set, sizeof(g_xform))) {
        C3D_FVUnifSet(GPU_VERTEX_SHADER, g_unif_xform, g_xform[0], g_xform[1], g_xform[2], g_xform[3]);
        memcpy(g_xform_set, g_xform, sizeof(g_xform));
    }
    if (!g_unif_valid || g_fog_dens != g_dens_set) {
        C3D_FVUnifSet(GPU_VERTEX_SHADER, g_unif_fogp, g_fog_dens, 1.0f, 255.9999f, 0.0f); /* fog_vis() clamps */
        g_dens_set = g_fog_dens;
    }
    if (!g_unif_valid || memcmp(g_fogt, g_fogt_set, sizeof(g_fogt))) {
        for (int r = 0; r < 65; r++)
            C3D_FVUnifSet(GPU_VERTEX_SHADER, g_unif_fogt + r, g_fogt[r][0], g_fogt[r][1], g_fogt[r][2], g_fogt[r][3]);
        memcpy(g_fogt_set, g_fogt, sizeof(g_fogt));
    }
    g_unif_valid = 1;
}

/* ---- GPU vertex path: render, in two parts (the render job) ---------------------------------------
 * The render build is the draw order, the batches and a u16 index buffer of it (the vertices stay where the TA wrote
 * them), the HUD, the shader-uniform inputs and the cache flushes. It reads the frame's snapshot and what the
 * emulation thread took for it (RjJob), and writes through RjTarget and RjResult only, so the same code runs
 *   - on the emulation thread, at the STARTRENDER (config render_job 0, or no worker): the texture lookups happen
 *     where the build asks for them, as they always did (tex_poly = rj_tex_lazy);
 *   - on the render-job worker (render_job 1), after the emulation thread has taken everything that needs the
 *     game's state (RjJob.snap, the texture of every polygon: tex_poly = rj_tex_arr) and posted the job;
 *   - in the verify mode (hardware-test builds, -DPVR_RJ_VERIFY): both, and the results are compared.
 * The names between the two includes of c3d_job_part.h are the job part: it cannot name the texture cache, the
 * pending-frame state, citro3d or the log (the compiler refuses them). docs/design/fast-apps.md "Render job". */
#define RJ_MAX_POLYS (64u * 1024u)
typedef struct RjJob RjJob;

#include "s3d_cutwork.h" /* S3dWork: the cut's working memory (one per build target) */

typedef struct RjTarget {          /* where a build writes: the renderer's buffers, or the verify mode's shadow */
    Batch *batches;                /* MAX_BATCHES */
    GpuBufs *gb;                   /* index buffer and background quad */
    PvrVert *hudv;                 /* HUD_MAX_TRIS * 3 vertices, NULL: no HUD buffer */
    Batch *hudb;                   /* HUD_MAX_BATCHES */
    u8 *hud_flags;                 /* RJ_MAX_POLYS */
    PvrHudInfo *hud_info;
    u8 *s3d_cls;                   /* RJ_MAX_POLYS: the stereo class of every polygon (written only when RjJob.s3d) */
    S3dWork *s3d_work;             /* the cut's working memory (NULL: no cut) */
    PvrVert *s3d_splitv;           /* the build set's split vertex buffer (S3D_SPLITV; the shadow's own; NULL: no cut) */
    u8 *pic_memo;                  /* RJ_MAX_POLYS: poly_vtx's verdicts, cleared per build while mipflat, tcut or mipmake acts */
    int flush;                     /* flush what was written (the shadow does not) */
} RjTarget;

typedef struct RjResult {          /* what a build reports; the emulation thread reads it after the join (rj_apply) */
    int ok;                        /* 0: the draw order could not be made (no memory): the frame is dropped */
    int async;                     /* the build runs on the worker: the TA's vertex array is flushed through the GSP */
    u32 total, nbatches, nidx, drawn;
    int by_index;                  /* stripidx: the batches of the arena's strips (Batch.src) */
    TaIdxAt idx_at;                /* stripidx: where the batch loop is, for poly_flat_idx */
    u32 hud_polys, hud_nb, hud_nv, hud_w, hud_h, hud_fade_b;
    u32 hud_under_nb;              /* the HUD buffer's batches up to the menu picture's last (g_hud_under_nb) */
    u32 hud_race;                  /* hud=bottom: the game's race display found in this render (PvrHudInfo.race) */
    u32 hud_dark;                  /* pvr_hud_dark's memory after this render, for the next post */
    const char *hud_name;
    float hud_name_x, hud_name_y, hud_name_s;
    u32 pt_ref, fog_color;
    float zmin, zscale, fog_dens;
    float xform[4], fogt[65][4];
    u32 order_crc;                 /* verify only */
    u32 nlayers, layers[PVR_LAYERS_MAX]; /* config layers: opaque polygons drawn in the translucent part of the order */
    u32 hud_key, hud_key_tex;      /* the bottom HUD pass's content (hud_collect): all of it / textures and UVs only */
    u32 s3d_moved;                 /* stereo: the batches i >= 1 with indices whose class moves (not SCREEN); 0 when not
                                      classified, and then the frame is drawn with one eye */
    /* stereo 3D (only when RjJob.s3d): the Zc the vectors and the cut use (the look's, or the focus's), the
     * focus's state for the next post and its Z_near; the cut: batches of pieces or parents (0: none, the frame is
     * drawn by main's loop with one eye), split vertices written, the cutter's counts (pvr_s3d_cut.h), batches the
     * table had no room for (their pieces dropped, the parents drawn in both eyes) */
    float s3d_zc, s3d_znear;
    PvrS3dFocusState s3d_fst;
    u32 s3d_nsplit, s3d_split_nv;
    u32 s3d_cut_tris, s3d_cut_pieces, s3d_cut_batches, s3d_cut_late, s3d_cut_over, s3d_cut_want, s3d_cut_drop;
    s32 s3d_cut_level;
    float s3d_cut_eps_px;
    u32 s3d_cullkept;              /* hardware test: translucent triangles in the order that only the margin kept */
    u64 ticks_s3d;                 /* the class pass, the focus and the cut's two passes (not the batch loop's share) */
    /* configs mipflat and tcut (poly_pic): batches made with the flat-picture bias / with a leftover D adjust set back
     * to normal (pvr_pic_tsp) / as cut-outs, polygon starts whose header asked for a vertex rule, polygons whose
     * vertices were scanned (once each per render: pic_memo) */
    u32 pic_flat, pic_dadj, pic_cut, pic_tests, pic_scans;
    u32 made;                     /* config mipmake: batches that ask for made levels */
    /* not part of the picture (the shadow's memcmp still compares them, except the ticks and flush counters it clears): */
    u32 hud_fit_mask;             /* hud=bottom: the kinds the guard moved inside the bottom screen (PvrHudInfo.fit_mask) */
    s32 hud_fit_level;
    float hud_fit_box[PVR_HUD_FIT_KINDS][4];
    u32 text_quads, text_miss, text_ndbg; /* text windows drawn bilinear / candidates that failed text_quad (config text_filter) */
    TextDbg text_dbg[TEXT_DBG_N];
    u64 ticks_tris, ticks_hud;
    u32 flush_calls;
    u64 flush_ticks;
    int flush_fail;                /* the SVC refused a range after a good probe */
} RjResult;

struct RjJob {
    const PvrFrame *f;
    PvrHudSnap snap;               /* the game's share of the HUD, taken on the emulation thread */
    Tex **ptex;                    /* per polygon (rj_tex_arr) */
    u32 npolys;
    Tex *(*tex_poly)(const RjJob *j, u32 pi);
    Tex *(*tex_extra)(const RjJob *j, u32 i);
    u32 frame_w, frame_h;
    int build, hud_build;          /* g_build, g_hud_build at the post */
    int hud;                       /* 0 none, 1 classify (hud=off), 2 classify and collect (hud=bottom) */
    float hud_top;                 /* hud 0 (the HUD on the top picture): config hud_top_scale / 100, > 1 draws it
                                    * larger (hud_top_scale below, core/game/pvr_hud_top.h); 1 today's size */
    /* snap.menus: the game's menu picture is wanted on the bottom screen too (any HUD mode; bottom_c3d_game_bg), and
     * the game is in its menus; then the frame is classified and its picture collected whatever j->hud says */
    int under_dim;                 /* config bottom_dim (percent) for the picture's colour */
    int dim;                       /* a level or a field, any HUD mode: the bottom screen goes dark with the top one
                                    * (pvr_hud_dark), so the frame is classified for its fades */
    u32 hud_dark;                  /* pvr_hud_dark's memory before this render */
    int order_here;                /* the build makes the draw order (ta.h, g_ta_job_deferred) */
    int by_index;                  /* stripidx: this frame is drawn by index (ta_frame_by_index gave an arena at the post) */
    int verify;
    int text_filter;               /* g_cfg.text_filter at the post */
    int backdrop;                  /* g_cfg.backdrop at the post */
    int layers;                    /* g_cfg.layers at the post; 0 for a frame drawn by index (its opaque triangles are not there) */
    /* stereo 3D, set at the post (rj_render): classify the polygons (the strength was above 0), the game's menus
     * (pvr_hud_menus(), a RAM read), zn of the rule (pvr_s3d_zn_eff of the configured pop-out, the full strength and
     * Zc), additive near layers at infinity (config stereo_glow), FRONT moves: never in the game (no pop-out), so FRONT
     * polygons are SCREEN and a frame of them alone stays a one-eye frame */
    int s3d, s3d_menus, s3d_glow, s3d_front;
    PvrS3dSel s3d_sel; /* in the menus: the character select as the game had it then, the one page with depth */
    float s3d_zn;
    /* set at the post (s3d_post; docs/design/stereo-3d.md): the sun rule may act (a sun level, no
     * event), the Sky Chase cursor's rule (stereo_cursor), the look's Zc (final: the menus' 40 included) and P; the
     * cut (stereo_split) with the full strength, its error (stereo_split_eps / 100) and the picture's
     * width on the 400-pixel screen; the focus (stereo_focus): its state in, dynamic, hold, key, fields since the last
     * post */
    int s3d_sun, s3d_cursor, s3d_split, s3d_focus, s3d_fdyn, s3d_fhold;
    float s3d_zc, s3d_pop, s3d_sfull, s3d_eps, s3d_topw;
    u32 s3d_fkey[4], s3d_fields;
    PvrS3dFocusState s3d_fst;
    /* the draw order of this frame was culled with a side margin (s3d_cull_xpad): the bits of the right edge without
     * it, max(W, 640) as ta_cull.h has it (0: no margin), so that the bottom screen's HUD collects only what a 2D frame
     * keeps (hud_collect) */
    u32 s3d_cull_wb;
    s16 flat_lod;                  /* config mipflat: the flat-picture bias of this frame's target (pic_flat_lod) */
    s16 sharp_lod;                 /* config texsharp: every other polygon's bias on that target (pic_sharp_lod) */
    int flat_tsp;                  /* config mipflat with levels (mips 1), whatever the target (flat_lod is 0 on the
                                    * supersampled one): an item box's picture goes through pvr_pic_tsp */
    int tcut;                      /* g_cfg.tcut at the post */
    int made;                      /* config mipmake, with mips 1: polygons ask for their texture's made levels (poly_made) */
    s16 made_lod;                  /* ... with this bias on this frame's target (pvr_made_bias) */
    RjTarget tgt;
    RjResult res;
    u64 e_tex_ticks;               /* the emulation thread's lookup time of this frame (sampled, see TEX_TIMED) */
#if HWTEST
    /* the measuring key keymix, 0 without it: the clock is read for this job; the kind of extra work at its start (core
     * extrawork.h), as it was at the post; the field it was posted in; the extra work's ticks and the whole job's */
    int timed;
    u32 extra, field;
    u64 extra_ticks, job_ticks;
#endif
};

/* The job's cache flush (c3d_flush.h without its globals: rule 11). own: written by the flushing thread. A range
 * the emulation thread wrote (the TA's vertex array) goes through the GSP whenever the build runs on another core:
 * the clean has to reach lines dirty in core 0's L1, which only the GSP route is known to do from another core;
 * svcFlushProcessDataCache only for what the flushing thread wrote itself. */
static void rj_flush(RjResult *r, const void *p, u32 n, int own) {
    if (!n) return;
#if HWTEST
    u64 t0 = svcGetSystemTick();
#endif
    if (g_c3d_flush_svc && (own || !r->async) && !r->flush_fail) {
        if (R_FAILED(svcFlushProcessDataCache(CUR_PROCESS_HANDLE, (u32)p, n))) {
            r->flush_fail = 1;
            GSPGPU_FlushDataCache(p, n);
        }
    } else {
        GSPGPU_FlushDataCache(p, n);
    }
#if HWTEST
    r->flush_ticks += svcGetSystemTick() - t0;
    r->flush_calls++;
#endif
}

/* ---- stereo 3D: the emulation thread's state (the job part may not name it: c3d_job_part.h) ---------------------- */
static PvrS3dFilter g_s3d_filter;      /* the slider's strength filter */
static float g_s3d_slider;             /* the last slider reading, clamped to 0..1 (the log) */
static int g_s3d_slider_on;            /* pvr_s3d_slider_px's state: the slider above its bottom (with hysteresis) */
static int g_s3d_job, g_s3d_menus_job; /* the applied job was classified (RjJob.s3d), and its menus flag */
static u32 g_s3d_moved;                /* ... and its RjResult.s3d_moved */
/* draw_frame_gpu: 0 a frame with one eye (draw_batches_raw, main's words); in a pair -1 the left eye (its batch words
 * S, draw_batches_raw_s3d), +1 the right eye's own loop (stereo_list 0 and 2), S3D_EYE_COPY the right eye as a copy of
 * S (stereo_list 1, the default) */
static int g_s3d_eye;
#define S3D_EYE_COPY 2
static float g_s3d_vec[PVR_S3D_NCLASS][4]; /* the shader's vector per class, the right eye's for both (pvr_s3d_vectors
                                            * with eye +1; the eye's sign is the uniform `eye`) */
/* Stereo 3D (the second eye, the guard, the LCD mode, the redraw at an unpair): the emulation thread's */
static struct {
    u32 *s0, *s1;          /* the left eye's batch words S of the pair being drawn: [s0, s1) */
    int list;              /* the pair's way (config stereo_list at its present): 0 two loops, 1 copy, 2 loop + compare */
    u32 keep;              /* the words kept after the pair for the bottom pass (BOTTOM_CMD_WORDS and the extra) */
    u32 shown_renders;     /* g_renders when the picture in 3D on the top screen was presented */
    u32 cmp_pairs, cmp_bad; /* stereo_list 2: pairs whose two loops were compared, and those that differed */
    u32 copy_short;        /* copies refused for lack of room (never expected: s3d_pair.h) */
    u32 redraws;           /* unpairs drawn again with one eye */
    S3dGuard guard;        /* s3d_guard.h; the SD card: s3d_guard_do */
    int guard_logged;      /* the guard's start line was written */
} g_s3e;
static u32 *g_s3d_left_lim;            /* the left eye's last command word */
static u32 g_s3d_stop;                 /* the batch index where the left eye stopped; the right eye stops there too */
static int g_s3d_pair_shown;           /* the top screen shows a pair, or (at 800 dots) any picture in 3D mode: taken back
                                        * when the strength goes to 0 while nothing new is rendered */
static int g_s3d_lcd;                  /* the strength was above 0 at the last top frame (the s3d: on and off lines) */
static u32 g_s3d_lines;                /* s3d: on and off lines written (at most 40 a run) */
static S3dDwell g_s3d_dwell;           /* the hold at the slider's bottom end, at 800 dots (s3d_plan.h s3d_dwell) */
static S3dFull g_s3d_full = {PVR_S3D_S_NARROW, PVR_S3D_S_NARROW, 0}; /* the full strength in force (s3d_full_step) */
static float g_s3d_ask;                /* the strength the last sample asked for, px, before the full strength held it */
static int g_s3d_first_pair;           /* the run's first pair was drawn (its log line and flush come before it) */
static int g_s3d_prev_pair;            /* the frame submitted last was a pair: the next GPU sample is its */
static float g_s3d_prev_px;
static float s3d_sample(void);         /* the strength now, px (0 = off); after the A/B section */
/* Stereo 3D (the emulation thread's; docs/design/stereo-3d.md) */
static int g_s3d_split_ok;             /* the split buffers (after each GpuBufs) and the cut's working memory exist */
static S3dWork *g_s3d_work;            /* the renderer's build's (the verify shadow has its own) */
static u32 g_s3d_nsplit;               /* the applied build's batches of pieces and parents (RjResult.s3d_nsplit) */
static float g_s3d_zc_job, g_s3d_pop_job; /* ... the Zc and P its classes and cut were made for (the present's vectors) */
static float g_s3d_sfull_job;           /* ... and the full strength its cut and P were made for (pvr_s3d_present_px) */
static float g_s3d_post_px;            /* the strength sampled at this STARTRENDER's cull hook (s3d_cull_xpad) ... */
static int g_s3d_post_have;            /* ... and that the post may take it (once) */
static float g_s3d_cull_last;          /* the last margin given (the s3d2: line) */
static float g_s3d_cull_w;             /* the render area's width the last margin was given for */
static int g_s3d_resumed;              /* the app's Menu closed since the last post (pvr_c3d_s3d_menu_closed) */
static struct {                        /* the look and the focus between posts (s3d_post) */
    PvrS3dLookState st;
    SceneCtx sc;                       /* the scene classifier's results latch, stepped once per post */
    int sc_init, have;
    u64 tick;                          /* the previous post's time (the look's dt) */
    u32 field;                         /* the previous post's field (the focus's clock) */
    PvrS3dFocusState fst;              /* the focus's state (the job steps a copy, rj_apply takes it back) */
    PvrS3dLook lk;                     /* the last post's look (the s3d2: line) */
} g_s3p;
static struct {                        /* the s3d2: line's second (pvr_c3d_s3d_line) */
    u32 posts, builds, cut, raised, gaveup, tris, tris_max, pieces, nv_max, nb_max, late, over, drop, nsplit_max;
    u32 focus_pulls, kind_last, cullkept, cullmis;
    float eps_max, zc_min, zc_max, zc_sum, d_last;
    u64 ticks_sum, ticks_max;
} g_s3s;
static void s3d_guard_start(void);     /* the guard's file at the start (s3d_arm) */
static void s3d_guard_stuck(u32 ms);   /* a pair on the GPU too long (before present_bottom_only) */

#include "c3d_job_part.h"
/* ---- the job part begins ------------------------------------------------------------------------------ */

typedef struct TexMemo { Tex *tex; u32 tcw, sz; int cand; } TexMemo; /* the last texture looked up (cand: as a text window's) */

/* ---- text windows (see TCW_TEXT): the recognition ---------------------------------------------------------------- */

/* The header of the game's text-window polygon (display routine 8C054A00: subtitles and hint windows): translucent,
 * textured, Gouraud, packed colour, 32-bit UVs (PCW 0x828C000A), point sampling (TSP filter 0: the game asks for it;
 * the intro's story-text pages have the same PCW and picture format but ask for bilinear and are drawn scaled), of a
 * scan-order ARGB1555 picture (TCW pixel format 0, scan order, not strided, not VQ, not mipmapped). No vertices
 * needed, so the emulation thread can ask this before the render job has made them (ta_defer, stripjob). */
static inline int text_cand(const PvrPoly *pp) {
    return pp->list == PVR_LIST_TRANS && ((pp->isp >> 25) & 1) && (pp->pcw & 0xE000007Fu) == 0x8000000Au &&
           (pp->tcw & 0xFE000000u) == 0x04000000u && !((pp->tsp >> 13) & 3);
}

/* The polygon is one text window drawn at the picture's own size: two triangles that form a screen-aligned rectangle
 * at one 1/w of 0.8333 (the game's pri -1.2, 8C054C4C), exactly the texture's size in frame pixels (one texel per
 * Dreamcast pixel), showing all of it (UV 0..1). Anything else (a 3D object that has such a texture, a scaled draw)
 * is not one. d: the numbers, for the log. */
static int text_quad(const PvrFrame *f, u32 pi, TextDbg *d) {
    const PvrPoly *pp = &f->polys[pi];
    u32 lo = 0, hi = f->ntris;
    while (lo < hi) { /* the polygon's first triangle (tri_poly is non-decreasing) */
        u32 m = (lo + hi) >> 1;
        if (f->tri_poly[m] < pi) lo = m + 1;
        else hi = m;
    }
    u32 n = 0;
    while (lo + n < f->ntris && f->tri_poly[lo + n] == pi && n < 3) n++;
    memset(d, 0, sizeof *d);
    d->pcw = pp->pcw; d->isp = pp->isp; d->tsp = pp->tsp; d->tcw = pp->tcw; d->tris = n;
    if (n != 2) return 0;
    const PvrVert *v = &f->verts[lo * 3];
    float z = v[0].z, x0 = v[0].x, x1 = x0, y0 = v[0].y, y1 = y0, u0 = v[0].u, u1 = u0, v0 = v[0].v, v1 = v0;
    int flat = 1;
    for (int k = 1; k < 6; k++) {
        if (v[k].z != z) flat = 0;
        if (v[k].x < x0) x0 = v[k].x;
        if (v[k].x > x1) x1 = v[k].x;
        if (v[k].y < y0) y0 = v[k].y;
        if (v[k].y > y1) y1 = v[k].y;
        if (v[k].u < u0) u0 = v[k].u;
        if (v[k].u > u1) u1 = v[k].u;
        if (v[k].v < v0) v0 = v[k].v;
        if (v[k].v > v1) v1 = v[k].v;
    }
    for (int k = 0; k < 6; k++) /* every corner on the box: not rotated */
        if ((v[k].x != x0 && v[k].x != x1) || (v[k].y != y0 && v[k].y != y1)) flat = 0;
    d->x0 = x0; d->y0 = y0; d->x1 = x1; d->y1 = y1; d->z = z; d->u0 = u0; d->v0 = v0; d->u1 = u1; d->v1 = v1;
    if (!flat) return 0;
    if (!(z > 0.8323f && z < 0.8343f)) return 0;
    if (x1 - x0 != (float)pvr_tex_w(pp->tsp) || y1 - y0 != (float)pvr_tex_h(pp->tsp)) return 0;
    if (!(u0 > -0.001f && u0 < 0.001f && v0 > -0.001f && v0 < 0.001f && u1 > 0.999f && u1 < 1.001f && v1 > 0.999f &&
          v1 < 1.001f))
        return 0;
    d->quad = 1;
    return 1;
}

/* ---- flat pictures (config mipflat) and cut-out cards (config tcut) ----------------------------------------------
 * Two rules that need a polygon's vertices, not only its header words; docs/design/rendering.md "Flat pictures" and
 * "Cut-out cards". Both act only while their config does (j->flat_lod and j->flat_tsp, j->tcut); off, poly_batch is
 * what it was. */
#define PIC_FLAT 0x01u   /* every vertex at one depth (1/w, core/video/pvr_picflat.h): screen-parallel, what the
                          * game draws in 2D */
#define PIC_OPAQUE 0x02u /* every vertex alpha 0xFF */
#define PIC_MADE 0x08u   /* poly_made's answer (made_again), translucent polygons only */

/* The vertex verdicts `need` (PIC_FLAT, PIC_OPAQUE) of polygon pi; its triangles are contiguous (tri_poly is
 * non-decreasing). Each verdict is the polygon's own, so it is scanned once per build however often the sorted order
 * comes back to the polygon: pic_memo keeps the known verdicts (bits 4-5) and their values (bits 0-1). Triangle tr
 * (the one the sorted order is at) is looked at first: a 3D polygon is settled there; only a polygon that passes it
 * is searched for and scanned whole (pic_scans), and a scan stops as soon as every verdict it looks for is false. */
static __attribute__((noinline)) u32 poly_vtx(const RjJob *j, RjResult *r, u32 pi, u32 tr, u32 need) {
    u8 *m = pi < RJ_MAX_POLYS ? &j->tgt.pic_memo[pi] : NULL;
    const u32 known = m ? (u32)*m >> 4 : 0;
    if ((known & need) == need) return *m & 0x0Fu;
    const PvrFrame *f = j->f;
    u32 v = need;
    {   /* the triangle the sorted order is at: one of the polygon's own, so a verdict it denies is denied (a 3D
         * polygon's first look ends here, without the search) */
        const PvrVert *q = &f->verts[tr * 3];
        for (int k = 0; k < 3; k++) {
            if (!pvr_pic_one_depth(q[k].z, q[0].z)) v &= ~PIC_FLAT;
            if ((q[k].col >> 24) != 0xFFu) v &= ~PIC_OPAQUE;
        }
    }
    if (!v) {
        const u32 vals = m ? *m & 0x0Fu & ~need : 0;
        if (m) *m = (u8)(((known | need) << 4) | vals);
        return vals;
    }
    u32 lo = 0, hi = f->ntris;
    while (lo < hi) { /* the polygon's first triangle */
        u32 k = (lo + hi) >> 1;
        if (f->tri_poly[k] < pi) lo = k + 1;
        else hi = k;
    }
    const float z = f->verts[lo * 3].z;
    for (u32 t = lo; v && t < f->ntris && f->tri_poly[t] == pi; t++) {
        const PvrVert *q = &f->verts[t * 3];
        for (int k = 0; k < 3; k++) {
            if (!pvr_pic_one_depth(q[k].z, z)) v &= ~PIC_FLAT;
            if ((q[k].col >> 24) != 0xFFu) v &= ~PIC_OPAQUE;
        }
    }
    r->pic_scans++;
    const u32 vals = (m ? *m & 0x0Fu & ~need : 0) | v;
    if (m) *m = (u8)(((known | need) << 4) | vals);
    return vals;
}

/* poly_vtx's PIC_FLAT for an opaque polygon of a frame drawn by index. No rule asks more of one, so the memo has no other
 * verdict of it; it is needed where a polygon lies in the arena and in verts and is reached twice. */
static __attribute__((noinline)) u32 poly_flat_idx(const RjJob *j, RjResult *r, u32 pi, u32 tr) {
    u8 *m = pi < RJ_MAX_POLYS ? &j->tgt.pic_memo[pi] : NULL;
    if (m && *m) return *m & PIC_FLAT;
    const u32 v = ta_idx_flat(j->f, &r->idx_at, pi, tr) ? PIC_FLAT : 0;
    if (m) *m = (u8)(PIC_FLAT << 4 | v);
    return v;
}

/* The header part of the cut-out rule (config tcut): a translucent, textured polygon blended SRC_ALPHA /
 * INV_SRC_ALPHA, with an ARGB1555 texture (1-bit alpha: TCW pixel format 0) whose alpha is used (TSP bit 19 clear),
 * shading not decal-alpha: the crossed leaf cards of the Mystic Ruins trees. The game's text pictures are left out:
 * text_cand's PCW and picture format (scan-order ARGB1555, not VQ, no levels) whatever the filter, so both the text
 * windows and the intro's bilinear story-text pages (one flat quad each, nothing to order, and their soft letter
 * edges would harden); the leaves' VQ, mip-mapped textures never match it. 0 no; 1 yes; 2 yes if every vertex alpha
 * is 0xFF (Use Alpha on: a fading polygon, e.g. E-101 mkII's ghosts, is left out). */
static inline int poly_cut_hdr(const PvrPoly *pp) {
    u32 tsp = pp->tsp;
    if (pp->list != PVR_LIST_TRANS || !((pp->isp >> 25) & 1) || ((tsp >> 29) & 7) != 4 || ((tsp >> 26) & 7) != 5 ||
        ((pp->tcw >> 27) & 7) != 0 || ((tsp >> 19) & 1) || ((tsp >> 6) & 3) == 2 ||
        ((pp->pcw & 0xE000007Fu) == 0x8000000Au && (pp->tcw & 0xFE000000u) == 0x04000000u))
        return 0;
    return (tsp >> 20) & 1 ? 2 : 1;
}

/* What the two rules make of polygon pi: for a flat picture (a translucent, textured polygon with a mip-mapped texture,
 * TCW bit 31, all at one depth) *flat the flat-picture bias, and for an item box's picture *tsp its TSP word without a
 * level setting left over from the last model (pvr_pic_tsp); *cut the cut-out flag. 3D polygons keep the GPU's level, or
 * the one config texsharp gives them all (RjJob.sharp_lod: *flat as it came).
 * The flat rule looks at the translucent list only: the game draws its 2D pictures and sprites there (on the PC
 * replays of the item-box and the trees recordings 4,905 of 4,909 and 4,449 of 4,449 flat batches), and leaving out
 * the opaque world halves the polygons it tests. Where the bias is 0 only an item picture with a leftover is tested. */
static __attribute__((noinline)) void poly_pic(const RjJob *j, RjResult *r, const PvrPoly *pp, u32 pi, u32 tr,
                                               s16 *flat, u32 *tsp, u8 *cut) {
    if (!((pp->isp >> 25) & 1)) return;
    const int mip = pp->list == PVR_LIST_TRANS && (pp->tcw >> 31);
    const u32 own = mip && j->flat_tsp ? pvr_pic_tsp(pp->pcw, pp->tsp, j->f->verts[tr * 3].z) : pp->tsp;
    const int want_flat = mip && (j->flat_lod || own != pp->tsp);
    const int want_cut = j->tcut ? poly_cut_hdr(pp) : 0;
    if (!want_flat && !want_cut) return;
    r->pic_tests++;
    const u32 need = (want_flat ? PIC_FLAT : 0u) | (want_cut == 2 ? PIC_OPAQUE : 0u);
    const u32 v = need ? poly_vtx(j, r, pi, tr, need) : 0;
    if (want_flat && (v & PIC_FLAT)) {
        *flat = j->flat_lod;
        *tsp = own;
    }
    if (want_cut == 1 || (want_cut == 2 && (v & PIC_OPAQUE))) *cut = 1;
}

/* Config mipmake: polygon pi asks for its texture's made levels: a texture that can have some (pvr_made_levels), drawn so
 * that they give the picture's own light (pvr_made_fits: not added to the scene whatever its alpha says), on anything but a
 * flat picture (one depth: the HUD, text, sprites that face the screen stay as sharp as they are). In a frame drawn by index
 * verts has no corners of opaque polygons, the arena has them (poly_flat_idx): the same polygons ask either way. */
static __attribute__((noinline)) int poly_made(const RjJob *j, RjResult *r, const PvrPoly *pp, u32 pi, u32 tr) {
    if (!((pp->isp >> 25) & 1) || !pvr_made_levels(pp->tcw, pp->tsp) || !pvr_made_fits(pp->list, pp->tcw, pp->tsp)) return 0;
    if (r->by_index && pp->list == PVR_LIST_OPAQUE) return !poly_flat_idx(j, r, pi, tr);
    return !(poly_vtx(j, r, pi, tr, PIC_FLAT) & PIC_FLAT);
}
/* poly_made's answer, worked out once a picture for a translucent polygon: the sorted order comes back to one many times (the
 * title page: 2,900 times to 17 polygons, a millisecond of the emulator's clock), and the answer is the polygon's own. In
 * pic_memo beside poly_vtx's verdicts, which keeps these two bits as it finds them. */
static inline int made_again(const RjJob *j, RjResult *r, const PvrPoly *pp, u32 pi, u32 tr) {
    u8 *const m = pp->list == PVR_LIST_TRANS && pi < RJ_MAX_POLYS ? &j->tgt.pic_memo[pi] : NULL;
    if (m && (*m & PIC_MADE << 4)) return (*m & PIC_MADE) != 0;
    const int mk = poly_made(j, r, pp, pi, tr);
    if (m) *m |= (u8)(PIC_MADE << 4 | (mk ? PIC_MADE : 0));
    return mk;
}

/* A polygon starts: the batch it joins (b if the render state is the same,
 * e.g. the next ring or sorted translucent triangles), or a new one starting
 * at index n rounded up to 4 (8-byte aligned index data; the caller moves
 * its write pointer to first). NULL when out of batches. */
static __attribute__((noinline)) Batch *poly_batch(const RjJob *j, RjResult *r, u32 pi, u32 tr, Batch *b, u32 n,
                                                   u32 base, TexMemo *tm) {
    const PvrPoly *pp = &j->f->polys[pi];
    PvrPoly lp;
    if (UNLIKELY(r->nlayers) && pvr_layers_moved(r->layers, r->nlayers, pi)) { /* config layers: as a translucent one */
        lp = *pp;
        lp.list = PVR_LIST_TRANS;
        pp = &lp;
    }
    /* the stereo class (0 when the frame is not classified: no batch is split, the table is as without stereo) */
    const u8 cls = !j->s3d ? (u8)PVR_S3D_SCREEN : pi < RJ_MAX_POLYS ? j->tgt.s3d_cls[pi] : (u8)PVR_S3D_WORLD;
    s16 flat = j->sharp_lod; /* what no flat picture's rule changes: 0 without texsharp */
    u8 cut = 0;
    u32 tsp = pp->tsp; /* the batch's word: compared and stored, so every path that draws the batch has it */
    if (j->flat_lod | j->flat_tsp | j->tcut) poly_pic(j, r, pp, pi, tr, &flat, &tsp, &cut);
    const u8 mk = j->made && made_again(j, r, pp, pi, tr); /* never a texture the rule above gives a bias */
    if (mk) flat = j->made_lod;
    if (b && pp->isp == b->isp && tsp == b->tsp && pp->tcw == b->tcw && pp->list == b->list && b->cut == cut &&
        b->flat_lod == flat && b->mk == mk && cls == b->s3d)
        return b;
    if (r->nbatches >= MAX_BATCHES) return NULL;
    if (b) b->count = n - b->first;
    b = &j->tgt.batches[r->nbatches++];
    b->first = (n + 3) & ~3u;
    b->count = 0;
    b->base = base;
    b->isp = pp->isp;
    b->tsp = tsp;
    b->tcw = pp->tcw;
    b->list = pp->list;
    b->s3d = cls; /* on every new batch: the table is reused, never cleared */
    b->s3dv = 0;
    b->cut = cut;
    b->flat_lod = flat;
    b->mk = mk;
    r->made += mk;
    r->pic_flat += !mk && flat != j->sharp_lod;
    r->pic_dadj += tsp != pp->tsp;
    r->pic_cut += cut;
    b->ofs = ((pp->isp >> 24) & 1) && ((pp->isp >> 25) & 1);
    int cand = j->text_filter && text_cand(pp);
    if (!((pp->isp >> 25) & 1)) b->tex = NULL;
    else if (tm->tex && pp->tcw == tm->tcw && (pp->tsp & 0x3F) == tm->sz && cand == tm->cand) b->tex = tm->tex;
    else {
        b->tex = tm->tex = j->tex_poly(j, pi);
        tm->tcw = pp->tcw;
        tm->sz = pp->tsp & 0x3F;
        tm->cand = cand;
    }
    if (cand && b->tex) { /* a text window: bilinear (its picture was decoded for it, see TCW_TEXT) */
        TextDbg d;
        if (text_quad(j->f, pi, &d)) {
            b->tsp = (b->tsp & ~(3u << 13)) | (1u << 13);
            r->text_quads++;
        } else {
            r->text_miss++;
        }
        if (r->text_ndbg < TEXT_DBG_N) r->text_dbg[r->text_ndbg++] = d;
    }
    batch_gpu_state(b, r->pt_ref);
    return b;
}

/* Triangle t is outside batch b's index window: recentre the window on t,
 * continuing in a new batch with the same state if b already has indices. */
static __attribute__((noinline)) Batch *window_move(const RjJob *j, RjResult *r, Batch *b, u32 t, u32 n, u32 *base) {
    *base = t > WIN_TRIS / 2 ? t - WIN_TRIS / 2 : 0;
    if (n != b->first) {
        if (r->nbatches >= MAX_BATCHES) return NULL;
        b->count = n - b->first;
        Batch *nb = &j->tgt.batches[r->nbatches++];
        *nb = *b;
        nb->first = (n + 3) & ~3u;
        nb->count = 0;
        b = nb;
    }
    b->base = *base;
    return b;
}

/* HUD sprites the game does not draw here, from its own textures (pvr_hud.h,
 * bottom-screen pixels): the field ring counter and the race bar's life icon
 * (bottom_info.h), one batch each, appended at out[*nv] / bs[*nb]. They are in j->snap (the emulation thread took
 * them), their textures from j->tex_extra. */
static void hud_extra(const RjJob *j, const RjResult *r, PvrVert *out, Batch *bs, u32 *nv, u32 *nb) {
    float sx = (float)j->frame_w / 320.0f, sy = (float)j->frame_h / 240.0f;
    for (u32 i = 0; i < j->snap.nextra && *nb < HUD_MAX_BATCHES && *nv + 6 <= HUD_MAX_TRIS * 3; i++) {
        const PvrHudQuad *q = &j->snap.extra[i];
        Batch *b = &bs[(*nb)++];
        memset(b, 0, sizeof(*b));
        b->first = *nv;
        b->count = 6;
        b->isp = q->isp;
        b->tsp = q->tsp;
        b->tcw = q->tcw;
        b->list = PVR_LIST_TRANS;
        b->tex = j->tex_extra(j, i);
        batch_gpu_state(b, r->pt_ref);
        static const u8 kx[6] = {0, 1, 0, 0, 1, 1}, ky[6] = {0, 0, 1, 1, 0, 1};
        for (int k = 0; k < 6; k++) {
            PvrVert *o = &out[(*nv)++];
            o->x = (kx[k] ? q->x1 : q->x0) * sx;
            o->y = (ky[k] ? q->y1 : q->y0) * sy;
            o->z = 0.5f;
            o->u = kx[k] ? q->u1 : q->u0;
            o->v = ky[k] ? q->v1 : q->v0;
            o->col = q->col;
            o->ofs = 0;
        }
    }
}

/* The bottom screen dark with the top one where no fade of the game's is copied (pvr_hud_dark): black of this alpha over
 * the whole bottom screen, as the game's own fade polygons lie over the HUD; appended at out[*nv] / bs[*nb]. */
static void hud_black(const RjJob *j, const RjResult *r, u32 alpha, PvrVert *out, Batch *bs, u32 *nv, u32 *nb) {
    if (*nb == HUD_MAX_BATCHES || *nv + 6 > HUD_MAX_TRIS * 3) return;
    Batch *b = &bs[(*nb)++];
    memset(b, 0, sizeof(*b));
    b->first = *nv;
    b->count = 6;
    b->isp = 0xE4000000u; /* depth always, no z write, no texture */
    b->tsp = 0x94900000u; /* SRC_ALPHA, INV_SRC_ALPHA, no fog, the vertices' alpha */
    b->list = PVR_LIST_TRANS;
    batch_gpu_state(b, r->pt_ref);
    static const u8 kx[6] = {0, 1, 0, 0, 1, 1}, ky[6] = {0, 0, 1, 1, 0, 1};
    for (int k = 0; k < 6; k++) {
        PvrVert *o = &out[(*nv)++];
        o->x = kx[k] ? (float)j->frame_w : 0.0f;
        o->y = ky[k] ? (float)j->frame_h : 0.0f;
        o->z = 1.0f;
        o->u = o->v = 0.0f;
        o->col = alpha << 24;
        o->ofs = 0;
    }
}

/* The game's menu picture on the bottom screen: its colour times config bottom_dim (the Brightness row). */
static u32 under_col(u32 c, int dim) {
    if (dim >= 100) return c;
    u32 o = c & 0xFF000000u;
    for (int s = 0; s < 24; s += 8) o |= ((((c >> s) & 255u) * (u32)dim + 50u) / 100u) << s;
    return o;
}

/* The title: its picture as eight flat quads (pvr_hud.h PvrHudInfo.synth) from the mesh's own textures, one
 * batch each, appended at out[*nv] / bs[*nb]: the render words of one mesh polygon of that texture, without the
 * offset colour and with u and v clamped (the quad shows the texture exactly once). */
static void hud_synth(const RjJob *j, const RjResult *r, const PvrHudInfo *hi, PvrVert *out, Batch *bs, u32 *nv,
                      u32 *nb) {
    for (u32 k = 0; k < hi->nsynth && *nb < HUD_MAX_BATCHES && *nv + 6 <= HUD_MAX_TRIS * 3; k++) {
        const u32 poly = hi->synth[k].poly;
        const PvrPoly *pp = &j->f->polys[poly];
        Batch *b = &bs[(*nb)++];
        memset(b, 0, sizeof(*b));
        b->first = *nv;
        b->count = 6;
        b->isp = pp->isp & ~(1u << 24);
        b->tsp = pp->tsp | (3u << 15);
        b->tcw = pp->tcw;
        b->list = PVR_LIST_TRANS;
        b->tex = j->tex_poly(j, poly);
        batch_gpu_state(b, r->pt_ref);
        const u32 col = under_col(hi->synth[k].col, j->under_dim);
        static const u8 kx[6] = {0, 1, 0, 0, 1, 1}, ky[6] = {0, 0, 1, 1, 0, 1};
        for (int q = 0; q < 6; q++) {
            PvrVert *o = &out[(*nv)++];
            o->x = kx[q] ? hi->synth[k].x1 : hi->synth[k].x0;
            o->y = ky[q] ? hi->synth[k].y1 : hi->synth[k].y0;
            o->z = 0.5f;
            o->u = (float)kx[q];
            o->v = (float)ky[q];
            o->col = col;
            o->ofs = 0;
        }
    }
}

/* Copy the frame's HUD polygons and the fades over them (translucent draw
 * order) into the HUD buffer, placed for the bottom screen; with a
 * boss name (known boss) without the gauge's label, and the
 * name's place for the bottom pass. The extra sprites (hud_extra) go before
 * the fades. count = 0: no HUD polygons go to this screen (only the extras). dark: black of this alpha over all of it
 * (pvr_hud_dark), where the game's own fades are not copied. The first fade, or that black, begins a batch
 * (r->hud_fade_b): the names, the status line and the fps text are drawn before it (draw_hud).
 * In the game's menus (hi->under, hi->nsynth) the walk covers the whole draw order: the menu picture's tiles
 * (PVR_HUD_UNDER, often opaque) are copied where they come, at their own place, and the title's mesh
 * (PVR_HUD_MESH) becomes its eight quads at its first triangle, its logo (PVR_HUD_UNDER) following; PVR_HUD
 * polygons only with the HUD on this screen (j->hud 2). Without them (levels, fields) the walk covers only the
 * translucent list. */
/* Stereo: all corners beyond the left or the right edge of a frame without the side margin (ta_cull.h's test at
 * m = 0; wb its right edge's bits). Only for triangles in the order, which passed the margin's test (the top and the
 * bottom are the same in both). */
static inline int s3d_cull_side(const PvrVert *v, u32 wb) {
    const u32 x0 = f2u(v[0].x), x1 = f2u(v[1].x), x2 = f2u(v[2].x);
    return (ta_cull_below(x0, 0x80000000u) && ta_cull_below(x1, 0x80000000u) && ta_cull_below(x2, 0x80000000u)) ||
           (ta_cull_above(x0, wb) && ta_cull_above(x1, wb) && ta_cull_above(x2, wb));
}

static void hud_collect(const RjJob *j, RjResult *r, const u8 *fl, const PvrHudInfo *hi, u32 count, u32 dark) {
    const PvrFrame *f = j->f;
    const RjTarget *t = &j->tgt;
    PvrVert *out = t->hudv;
    Batch *bs = t->hudb;
    u32 nb = 0, nv = 0, cur = 0xFFFFFFFFu, fade_b = 0xFFFFFFFFu, under_nb = 0;
    Batch *b = NULL;
    int name = j->hud == 2 && pvr_hud_name_shown(hi), extra_done = 0, synth_done = 0;
    const int pic = hi->under || hi->nsynth;
    u32 i0 = f->n_opaque + f->n_punch, i1 = count ? i0 + f->n_trans : i0;
    if (UNLIKELY(pic)) {
        i0 = 0;
        i1 = f->n_opaque + f->n_punch + f->n_trans;
    }
    const u32 t0 = f->n_opaque + f->n_punch; /* the translucent range: the one the draw order culls */
    for (u32 i = i0; i < i1 && nv + 3 <= HUD_MAX_TRIS * 3; i++) {
        u32 tr = f->order[i], pi = f->tri_poly[tr];
        u8 m = fl[pi];
        if (!(m & (PVR_HUD | PVR_HUD_MIRROR | PVR_HUD_UNDER | PVR_HUD_MESH))) continue;
        if (UNLIKELY(j->s3d_cull_wb) && i >= t0 && s3d_cull_side(&f->verts[tr * 3], j->s3d_cull_wb))
            continue; /* a pair frame's order: only the side margin kept it, a 2D frame leaves it out */
        if (UNLIKELY(m & PVR_HUD_MESH)) { /* the title's quads instead of the mesh */
            if (!synth_done && nv + 6 * PVR_HUD_TILES <= HUD_MAX_TRIS * 3) {
                hud_synth(j, r, hi, out, bs, &nv, &nb);
                under_nb = nb;
                b = NULL;
                cur = 0xFFFFFFFFu;
            }
            synth_done = 1;
            continue;
        }
        if ((m & PVR_HUD) && j->hud != 2) continue; /* the HUD stays on top (hud=top) or nowhere (hud=off) */
        if (name && pvr_hud_is_label(m)) continue; /* the name replaces it */
        const PvrPoly *pp = &f->polys[pi];
        if (pi != cur) {
            cur = pi;
            if (!extra_done && (m & PVR_HUD_MIRROR)) { /* the extras before the first fade */
                hud_extra(j, r, out, bs, &nv, &nb);
                extra_done = 1;
                b = NULL;
            }
            const int fade1 = (m & PVR_HUD_MIRROR) && fade_b == 0xFFFFFFFFu;
            if (!b || fade1 || pp->isp != b->isp || pp->tsp != b->tsp || pp->tcw != b->tcw) {
                if (nb == HUD_MAX_BATCHES) break;
                if (fade1) fade_b = nb;
                b = &bs[nb++];
                memset(b, 0, sizeof(*b));
                b->first = nv;
                b->isp = pp->isp;
                b->tsp = pp->tsp;
                b->tcw = pp->tcw;
                b->list = pp->list;
                b->ofs = ((pp->isp >> 24) & 1) && ((pp->isp >> 25) & 1);
                b->tex = ((pp->isp >> 25) & 1) ? j->tex_poly(j, pi) : NULL;
                batch_gpu_state(b, r->pt_ref);
            }
        }
        const PvrVert *v = &f->verts[tr * 3];
        for (int k = 0; k < 3; k++) {
            PvrVert o = v[k];
            pvr_hud_place(hi, pi, m, &o.x, &o.y);
            if (UNLIKELY(m & PVR_HUD_UNDER)) o.col = under_col(o.col, j->under_dim);
            out[nv++] = o;
        }
        b->count += 3;
        if (UNLIKELY(m & PVR_HUD_UNDER)) under_nb = nb;
    }
    if (!extra_done) hud_extra(j, r, out, bs, &nv, &nb);
    if (dark) {
        if (fade_b == 0xFFFFFFFFu) fade_b = nb;
        hud_black(j, r, dark, out, bs, &nv, &nb);
    }
    r->hud_under_nb = under_nb;
    r->hud_nb = nb;
    r->hud_nv = nv;
    r->hud_w = j->frame_w;
    r->hud_h = j->frame_h;
    r->hud_fade_b = fade_b < nb ? fade_b : nb;
    r->hud_name = NULL;
    float x, y, s;
    if (name && nb && pvr_hud_name_place(hi, &x, &y, &s)) {
        r->hud_name = hi->name;
        r->hud_name_x = x;
        r->hud_name_y = y;
        r->hud_name_s = s;
    }
    /* The bottom screen's redraw rule (bottom_c3d_wants_frame): a hash of what the bottom pass will draw, and one of
     * the textures and UVs alone (the timer's hundredths change only those). Per vertex: batch boundaries move when a
     * digit's texture changes. */
#define HK(h, w) ((h) = ((h) ^ (u32)(w)) * 16777619u)
#define HKF(h, f) do { float f_ = (f); u32 w_; memcpy(&w_, &f_, 4); HK(h, w_); } while (0)
    {
        u32 hk = 2166136261u, ht = 0x9E3779B1u;
        HK(hk, nv);
        for (u32 bi = 0; bi < nb; bi++) {
            const Batch *bb = &bs[bi];
            for (u32 k = bb->first; k < bb->first + bb->count && k < nv; k++) {
                const PvrVert *o = &out[k];
                HK(hk, bb->isp); /* per vertex: equal neighbours merge into one batch, which must not change the key */
                HK(hk, bb->tsp);
                HK(hk, bb->list);
                HK(ht, bb->tcw);
                HKF(hk, o->x);
                HKF(hk, o->y);
                HKF(hk, o->z);
                HK(hk, o->col);
                HK(hk, o->ofs);
                HKF(ht, o->u);
                HKF(ht, o->v);
            }
        }
        HK(hk, (u32)(uintptr_t)r->hud_name);
        if (r->hud_name) {
            HKF(hk, r->hud_name_x);
            HKF(hk, r->hud_name_y);
            HKF(hk, r->hud_name_s);
        }
        if (nv && j->hud == 2) { /* (elsewhere nothing here shows them: no redraw for a second or a ring) */
            HK(hk, j->snap.vars[0]);
            HK(hk, j->snap.vars[1]);
        }
        r->hud_key = hk;
        r->hud_key_tex = ht;
    }
#undef HK
#undef HKF
    if (nv && t->flush) rj_flush(r, out, nv * sizeof(PvrVert), 1);
}

/* hud_classify classifies the frame: the HUD leaves the top picture, the game's menu picture is wanted, the bottom
 * screen goes dark with the top one, or it has a sprite of its own (the progress bar's icon). */
static int hud_wanted(const RjJob *j) {
    return j->hud || j->snap.menus || j->dim || j->snap.nextra;
}

/* Classify the frame's polygons; NULL = nothing leaves the top picture.
 * hud=top (j->hud 0): the HUD stays there. hud=off: it leaves the top picture
 * and is not drawn anywhere (j->hud 1). In the game's menus with the menu picture wanted (j->snap.menus) the
 * frame is classified in every mode and the picture collected; in a level or a field (j->dim) also in every mode, for
 * the bottom screen's darkness; the HUD still leaves the top only with j->hud. */
static const u8 *hud_classify(const RjJob *j, RjResult *r) {
    r->hud_nb = 0;
    r->hud_under_nb = 0;
    r->hud_name = NULL;
    r->hud_polys = 0;
    r->hud_race = 0;
    r->hud_fit_mask = 0;
    r->hud_dark = j->dim ? j->hud_dark : 0;
    if (!hud_wanted(j)) return NULL;
    r->hud_polys = pvr_hud_classify_snap(j->f, j->tgt.hud_flags, RJ_MAX_POLYS, j->tgt.hud_info, &j->snap);
    if (j->hud == 2) r->hud_race = j->tgt.hud_info->race;
    r->hud_fit_mask = j->hud == 2 ? j->tgt.hud_info->fit_mask : 0;
    if (UNLIKELY(r->hud_fit_mask)) {
        r->hud_fit_level = j->snap.level;
        memcpy(r->hud_fit_box, j->tgt.hud_info->fit_box, sizeof r->hud_fit_box);
    }
    const u32 dark = j->dim ? pvr_hud_dark(&r->hud_dark, r->hud_polys > 0, j->tgt.hud_info->black, &j->snap) : 0;
    /* also without HUD polygons: the extra sprites (field rings, the bar's icon), the darkness; over the HUD the game's own
     * fades do it */
    const u32 count = j->hud == 2 ? r->hud_polys : 0;
    if (j->hud == 2 || j->tgt.hud_info->under || j->tgt.hud_info->nsynth || dark || j->snap.nextra)
        hud_collect(j, r, j->tgt.hud_flags, j->tgt.hud_info, count, count ? 0 : dark);
    return j->hud && r->hud_polys ? j->tgt.hud_flags : NULL;
}

/* hud=top with hud_top_scale above 100: the game's own HUD polygons, larger, in the frame's own vertices (by the rule
 * of core/game/pvr_hud_top.h: each kind of element about its corner, inside the picture, none over another), before
 * 3D's classes and cut and the batch loop read them; the flush after the loop sends them. A frame is scaled
 * once: the verify mode's second build of the same frame (and any later one) finds it done. The vertices are the
 * frame's own, decoded for this picture alone (ta.c, ta_defer), and nothing reads them for another screen with the
 * HUD on top. The classification is the bottom screen's (pvr_hud_classify_snap), into the build's own flags: where
 * hud_classify has just made it of the same frame (the game's menus), its answer is taken. */
static void hud_top_scale(const RjJob *j, const RjResult *r) {
    static const PvrVert *done_v;
    static u32 done_id, done_n;
    const PvrFrame *f = j->f;
    if (!(j->hud_top > 1.0f) || !f->ntris) return;
    if (done_v == f->verts && done_id == f->frame_id && done_n == f->ntris) return;
    done_v = f->verts, done_id = f->frame_id, done_n = f->ntris;
    const u32 np = hud_wanted(j) ? r->hud_polys
                                 : pvr_hud_classify_snap(f, j->tgt.hud_flags, RJ_MAX_POLYS, j->tgt.hud_info, &j->snap);
    if (!np) return;
    PvrHudTop plan;
    pvr_hud_top_plan(f->verts, f->tri_poly, f->ntris, j->tgt.hud_flags, RJ_MAX_POLYS, (f32)j->frame_w,
                     (f32)j->frame_h, j->hud_top, &plan);
    PvrVert *v = (PvrVert *)f->verts; /* the frame's own decoded vertices (see above) */
    const u8 *fl = j->tgt.hud_flags;
    for (u32 t = 0; t < f->ntris; t++) {
        const u32 pi = f->tri_poly[t];
        if (pi >= RJ_MAX_POLYS || !(fl[pi] & PVR_HUD)) continue;
        for (u32 c = 0; c < 3; c++) pvr_hud_top_place(&plan, fl[pi], &v[t * 3 + c].x, &v[t * 3 + c].y);
    }
}

/* render_inner's depth mapping and fog, and the shader uniforms of the frame (sent by present): pure functions of
 * the snapshot (the registers and the TA's z range). */
static void rj_uniforms(const RjJob *j, RjResult *r) {
    const PvrFrame *f = j->f;
    float zmin = u2f(PVR_REG(f, 0x005F8088u)), zmax = zmin;
    /* the range of the drawn lists' vertices, kept by the TA while it captured them (it also counts the
     * translucent triangles the order leaves out as off screen) */
    if (f->vert_zmin <= f->vert_zmax) {
        if (f->vert_zmin < zmin) zmin = f->vert_zmin;
        if (f->vert_zmax > zmax) zmax = f->vert_zmax;
    }
    if (!(zmin > 0.0f)) zmin = 0.0f;
    float range = zmax - zmin;
    r->zmin = zmin;
    r->zscale = range > 0.0f ? 0.98f / range : 0.0f;
    r->pt_ref = PVR_REG(f, 0x005F811Cu) & 0xFF;
    u32 fc = PVR_REG(f, 0x005F80B0u); /* FOG_COL_RAM, 0x00RRGGBB */
    r->fog_color = ((fc >> 16) & 0xFF) | (fc & 0xFF00) | ((fc & 0xFF) << 16); /* PICA order: 0x00BBGGRR */
    /* table fog folded per frame: FOG_DENSITY and the 128 FOG_TABLE entries as visibility + slope */
    u32 d = PVR_REG(f, 0x005F80B8u); /* FOG_DENSITY: 8-bit mantissa / 128, signed exponent */
    s32 e = (s8)(d & 0xFF);
    float dens = (float)((d >> 8) & 0xFF) / 128.0f;
    while (e > 0) { dens *= 2.0f; e--; }
    while (e < 0) { dens *= 0.5f; e++; }
    r->fog_dens = dens;
    float vis[128], step[128];
    for (u32 i = 0; i < 128; i++) {
        u32 entry = PVR_REG(f, 0x005F8200u + i * 4);
        float hi = (float)((entry >> 8) & 0xFF), lo = (float)(entry & 0xFF);
        vis[i] = 1.0f - hi / 255.0f;
        step[i] = (hi - lo) / 255.0f;
    }
    r->xform[0] = -((float)g_top_w / 200.0f) / (float)j->frame_w; /* ndc y = kpos.y - x * (w / 200) / W  (= 1 - sx / 200) */
    r->xform[1] = -2.0f / (float)j->frame_h; /* ndc x = 1 - y * 2 / H      (= 1 - sy / 120) */
    r->xform[2] = r->zscale;
    r->xform[3] = -r->zmin;
    for (int i = 0; i < 64; i++) {
        r->fogt[i][0] = vis[i];
        r->fogt[i][1] = step[i];
        r->fogt[i][2] = vis[i + 64];
        r->fogt[i][3] = step[i + 64];
    }
    r->fogt[64][0] = r->fogt[64][1] = r->fogt[64][3] = 0.0f;
    r->fogt[64][2] = vis[127] + step[127]; /* entry 127 at weight 1 (see pvr_gpu.v.pica) */
}

/* ---- stereo 3D: the focus and the cut in the build (a pair build only; docs/design/stereo-3d.md) ----
 *
 * The focus (core/video/pvr_s3d_focus.h): the histogram of every k-th captured triangle (t = 0, k, 2k, ...) of a WORLD
 * polygon that is in the draw order, as the PC model (stereo_soft.c) takes it; the controller's state comes in with the
 * job and goes back with the result (RjResult.s3d_fst), so a verify build's second run does not step it twice. */
static void s3d_build_focus(const RjJob *j, const RjTarget *t, RjResult *r, u32 np) {
    const PvrFrame *f = j->f;
    const float fw = (float)j->frame_w, fh = (float)j->frame_h;
    u8 *dr = t->s3d_work->drawn;
    const u32 nt = f->ntris < S3D_DRAWN_BITS ? f->ntris : S3D_DRAWN_BITS;
    const u32 total = f->n_opaque + f->n_punch + f->n_trans;
    memset(dr, 0, (nt + 7u) / 8u);
    for (u32 i = 0; i < total; i++) {
        u32 tr = f->order[i];
        if (tr < nt) dr[tr >> 3] |= (u8)(1u << (tr & 7u));
    }
    PvrS3dFocusHist h;
    pvr_s3d_focus_clear(&h);
    const u32 k = pvr_s3d_focus_stride(f->ntris);
    for (u32 tr = 0; tr < nt; tr += k) {
        u32 pi = f->tri_poly[tr];
        if (pi < np && t->s3d_cls[pi] == PVR_S3D_WORLD && ((dr[tr >> 3] >> (tr & 7u)) & 1u))
            pvr_s3d_focus_tri(&h, &f->verts[tr * 3], f->polys[pi].list, f->polys[pi].tsp, fw, fh, (f32)k);
    }
    PvrS3dFocusIn fi;
    fi.dynamic = j->s3d_fdyn;
    fi.hold = j->s3d_fhold;
    for (int q = 0; q < 4; q++) fi.key[q] = j->s3d_fkey[q];
    fi.zc_hi = j->s3d_zc;
    fi.znear = r->s3d_znear = pvr_s3d_focus_znear(&h, fw, fh);
    fi.fields = j->s3d_fields;
    r->s3d_zc = pvr_s3d_focus_step(&r->s3d_fst, &fi);
}

/* the cut's set-up, counting pass and batch loop (shared with the PC test tests/s3d_cutloop_check.c) */
#include "s3d_cutloop.h"

/* stripidx (ta.h): the batch loop of a frame drawn by index, shared with the PC's check of the job (rjcheck.c) */
#define IDX_BATCH Batch
#define IDX_PARAMS const RjJob *j, RjResult *r, TexMemo *tm
#define IDX_POLY(pi, tr, b, n, base, at) (r->idx_at = (at), poly_batch(j, r, pi, tr, b, n, base, tm))
#define IDX_WINDOW(b, tr, n, base) window_move(j, r, b, tr, n, base)
#define IDX_WIN_TRIS WIN_TRIS
#include "core/video/ta_strip_idx.h"

/* The whole build: the draw order (when the job makes it), the uniforms, the background quad, the HUD, the batches
 * and indices, the flushes. Writes only through t and r. */
static void rj_build(const RjJob *j, const RjTarget *t, RjResult *r) {
    const PvrFrame *f = j->f;
    const u64 rt0 = svcGetSystemTick();
    render_job_step(RJ_STEP_ORDER);
#ifdef PVR_RJ_FAIL_EVERY /* test builds: every n-th frame "runs out of memory" (the drop path) */
    if (j->order_here) {
        static u32 n_fail;
        if (++n_fail % PVR_RJ_FAIL_EVERY == 0) {
            r->ok = 0;
            return;
        }
    }
#endif
    if (j->order_here && !ta_frame_order(f)) { /* no memory for the draw order: nothing of this frame is built */
        r->ok = 0;
        return;
    }
    r->ok = 1;
    const u32 total = f->n_opaque + f->n_punch + f->n_trans;
    r->total = total;
    if (j->verify) {
        u32 h = 2166136261u;
        for (u32 i = 0; i < total; i++) h = (h ^ f->order[i]) * 16777619u;
        r->order_crc = h;
    }
    render_job_step(RJ_STEP_UNIFORMS);
    rj_uniforms(j, r);
    if (j->layers) { /* config layers: the order and its counts are this job's to change (ta.h ta_frame_order) */
        PvrFrame *const fo = (PvrFrame *)f;
        u32 cnt[3] = {f->n_opaque, f->n_punch, f->n_trans};
        r->nlayers = pvr_layers_order(f, r->zscale, (u32 *)f->order, cnt, r->layers);
        fo->n_opaque = cnt[0];
        fo->n_trans = cnt[2];
    }
    GpuBufs *gb = t->gb;
    u16 *ib = gb->idx;
    u32 n = 0;
    r->nbatches = 0;

    /* Background plane as a full-frame quad (batch 0, depth test ALWAYS). */
    {
        u32 c[4]; /* the colours of the picture's corners (config backdrop) */
        pvr_backdrop_corners(f, (float)j->frame_w, (float)j->frame_h, j->backdrop, c);
        float z = u2f(PVR_REG(f, 0x005F8088u));
        static const u8 q[6] = {0, 1, 2, 2, 1, 3}; /* bit 0: right, bit 1: below */
        for (int k = 0; k < 6; k++) {
            PvrVert *o = &gb->bg[k];
            o->x = (float)(q[k] & 1 ? j->frame_w : 0);
            o->y = (float)(q[k] & 2 ? j->frame_h : 0);
            o->z = z > 0 ? z : 1e-6f;
            o->u = o->v = 0.0f;
            o->col = c[q[k]];
            o->ofs = 0;
        }
        Batch *b = &t->batches[r->nbatches++];
        memset(b, 0, sizeof(*b));
        b->count = 6;
        b->isp = 7u << 29; /* always */
        b->tsp = 0x20800000u; /* ONE, ZERO */
        b->list = 0xFF;
        batch_gpu_state(b, r->pt_ref);
    }

    /* The loop runs per triangle; everything per polygon or rarer is in
     * poly_batch() / window_move() so the loop keeps its values in registers. */
    const u32 *order = f->order, *tri_poly = f->tri_poly;
    /* a pair build that cuts keeps index room for the pieces and their parents (S3D_CUT_IDX; see s3d_build_cut below) */
    S3dWork *const sw = j->s3d && j->s3d_split ? t->s3d_work : NULL;
    const int may_cut = sw && t->s3d_splitv;
    const u32 room = (MAX_VERTS - 6) / 3;
    u32 lim = total < room ? total : room;
    u32 cur_poly = 0xFFFFFFFFu, base = 0;
    Batch *b = NULL;
    TexMemo tm = {NULL, 0, 0, 0};
    if (j->flat_lod | j->flat_tsp | j->tcut | j->made) { /* poly_vtx's verdicts start unknown */
        u32 np = pvr_frame_npolys(f);
        memset(j->tgt.pic_memo, 0, np < RJ_MAX_POLYS ? np : RJ_MAX_POLYS);
    }
    u16 *p = ib;
    u32 i;
    render_job_step(RJ_STEP_HUD);
    const u8 *hud_skip;
    {
        u64 th = svcGetSystemTick();
        hud_skip = hud_classify(j, r);
        hud_top_scale(j, r);
        r->ticks_hud = svcGetSystemTick() - th;
    }
    /* Stereo: one class per polygon from its first triangle (tri_poly is non-decreasing), only when the frame was
     * posted with stereo wanted (core/video/pvr_s3d.h; the vertices are decoded by now, ta_defer's too); the
     * rule (pvr_s3d_class_ex: the 3D rule's own menus flag, the sun, the Sky Chase cursor); in the game's menus the
     * layers of the character select after it, and everything else flat (pvr_s3d_menu_picture). Then, in a pair build
     * only: the focus (stereo_focus) and the cut's two passes before the batch loop (s3d_build_cut). */
    int cutting = 0;
    r->s3d_zc = j->s3d_zc;
    r->s3d_fst = j->s3d_fst;
    if (j->s3d) {
        S3X_ADD(classify);
        const u64 ts0 = svcGetSystemTick();
        u32 np = pvr_frame_npolys(f), prev = 0xFFFFFFFFu;
        if (np > RJ_MAX_POLYS) np = RJ_MAX_POLYS;
        memset(t->s3d_cls, PVR_S3D_WORLD, np);
        const PvrS3dClassIn ci = {j->s3d_menus, j->s3d_zn, (float)j->frame_w, j->s3d_glow, j->s3d_sun, j->s3d_cursor};
        for (u32 tr = 0; tr < f->ntris; tr++) {
            u32 pi = tri_poly[tr];
            if (pi == prev) continue;
            prev = pi;
            if (pi < np) {
                int c = pvr_s3d_class_ex(&f->verts[tr * 3], f->polys[pi].isp, f->polys[pi].tsp, &ci);
                t->s3d_cls[pi] = (u8)(c == PVR_S3D_FRONT && !j->s3d_front ? PVR_S3D_SCREEN : c);
            }
        }
        if (j->s3d_menus)
            pvr_s3d_menu_picture(&j->s3d_sel, f->verts, tri_poly, f->ntris, f->polys, np, (float)j->frame_w, (float)j->frame_h, t->s3d_cls);
        if (j->s3d_focus && t->s3d_work) {
            S3X_ADD(focus);
            s3d_build_focus(j, t, r, np);
        }
#if HWTEST
        if (j->s3d_cull_wb) { /* the s3d2: line's "kept": the margin acted (ta.c passed it on) */
            const u32 t0 = f->n_opaque + f->n_punch, t1 = t0 + f->n_trans;
            for (u32 i = t0; i < t1; i++) r->s3d_cullkept += s3d_cull_side(&f->verts[order[i] * 3], j->s3d_cull_wb);
        }
#endif
        if (may_cut) {
            S3X_ADD(cut);
            cutting = s3d_build_cut(j, t, r, np, hud_skip, lim);
            /* a picture that cuts needs S3D_CUT_IDX of the index room: only one with more triangles than the rest
             * holds is counted again over fewer (the 2D build's triangles otherwise; with nothing to cut, all of them) */
            const u32 room_cut = room - S3D_CUT_IDX / 3u, lim_all = lim;
            if (cutting && lim > room_cut) {
                lim = room_cut;
                cutting = s3d_build_cut(j, t, r, np, hud_skip, lim);
                if (!cutting) lim = lim_all;
            }
        }
        r->ticks_s3d = svcGetSystemTick() - ts0;
    }
    render_job_step(RJ_STEP_LOOP);
    if (UNLIKELY(cutting)) { /* a pair build with cuts: the loop below with the pieces (s3d_loop_cut) */
        i = s3d_loop_cut(j, t, r, hud_skip, lim, &b, &p, &tm);
        goto loop_done;
    }
    TaFrameStrips st;
    r->by_index = j->by_index && ta_frame_strips(f, &st);
    if (r->by_index) { /* stripidx: the opaque strips from where the TA wrote them */
        i = ta_idx_loop(j, r, &tm, f, &st, hud_skip, lim, ib, &b, &p);
        goto loop_done;
    }
    for (i = 0; i < lim; i++) {
        u32 tr = order[i];
        u32 pi = tri_poly[tr];
        if (pi != cur_poly) {
            /* HUD polygon: drawn on the bottom screen (or hidden). cur_poly is
             * kept, so its other triangles come here too; the per-triangle
             * path below is unchanged. */
            if (UNLIKELY(hud_skip != NULL) && (hud_skip[pi] & PVR_HUD)) continue;
            cur_poly = pi;
            Batch *nb = poly_batch(j, r, pi, tr, b, (u32)(p - ib), base, &tm);
            if (!nb) break;
            if (nb != b) { b = nb; p = ib + b->first; }
        }
        u32 rel = tr - base;
        if (UNLIKELY(rel >= WIN_TRIS)) { /* outside the 16-bit window: move it */
            Batch *nb = window_move(j, r, b, tr, (u32)(p - ib), &base);
            if (!nb) break;
            b = nb;
            p = ib + b->first + b->count; /* b->count is 0 for a new batch */
            rel = tr - base;
        }
        u32 v = rel * 3;
        p[0] = (u16)v;
        p[1] = (u16)(v + 1);
        p[2] = (u16)(v + 2);
        p += 3;
    }
loop_done:
    n = (u32)(p - ib);
    if (b) b->count = n - b->first;
    if (UNLIKELY(cutting)) { /* the pieces' vertices into the build set's split buffer, and the cutter's counts */
        const PvrS3dCut *cx = &t->s3d_work->cut;
        memcpy(t->s3d_splitv, cx->v, cx->nv * sizeof(PvrVert));
        r->s3d_split_nv = cx->nv;
        r->s3d_cut_tris = cx->ntri;
        r->s3d_cut_pieces = cx->npieces;
        r->s3d_cut_batches = cx->nbatch;
        r->s3d_cut_late = cx->late;
        r->s3d_cut_over = cx->over;
    }
    r->s3d_moved = 0;
    if (j->s3d)
        for (u32 k = 1; k < r->nbatches; k++)
            r->s3d_moved += t->batches[k].count > 0 && t->batches[k].s3d != PVR_S3D_SCREEN;
    r->nidx = n;
    r->drawn = i; /* triangles indexed (index buffer or batch table full: fewer) */
    r->ticks_tris = svcGetSystemTick() - rt0;
    render_job_step(RJ_STEP_FLUSH);
    if (t->flush) {
        rj_flush(r, gb, offsetof(GpuBufs, idx) + n * sizeof(u16), 1);
        if (f->dfr_count) /* ta_defer, stripjob: the vertices this thread made (ta_frame_order) are its own writes: its own clean first */
            rj_flush(r, &f->verts[f->dfr_first * 3], f->dfr_count * 3 * sizeof(PvrVert), 1);
        if (r->by_index) { /* stripidx: core 0 wrote the arena, and of the array what it made there itself (as a rule nothing) */
            rj_flush(r, st.v, st.nv * TA_ARENA_STRIDE, 0);
            rj_flush(r, &f->verts[st.own0 * 3], st.nown * 3 * sizeof(PvrVert), 0);
        } else
        if (f->ntris) rj_flush(r, f->verts, f->ntris * 3 * sizeof(PvrVert), 0); /* written by core 0: the GSP route */
        if (r->s3d_split_nv) rj_flush(r, t->s3d_splitv, r->s3d_split_nv * sizeof(PvrVert), 1); /* the cut's: own writes */
    }
}

/* ---- the job part ends ------------------------------------------------------------------------------ */
#include "c3d_job_part.h"

/* ---- the emulation thread's side of the render job --------------------------------------------------- */

static RjJob g_rj;
static int g_rj_open;              /* a job is posted and its result not applied yet */
static int g_rj_async;             /* the worker runs (render_job 1 and it started) */
static int g_rj_verify;            /* hardware-test builds, -DPVR_RJ_VERIFY or render_job 2: the shadow build and the comparison */
static Tex **g_rj_ptex;            /* the per-polygon array, grown by the emulation thread after the join */
static u32 g_rj_ptex_cap;
static struct {                    /* statistics for the "rjob:" lines */
    u32 posted, inline_runs, dropped, no_array, verify_runs, verify_bad;
    u32 text_quads, text_miss, text_frames, text_logged, text_last; /* config text_filter: text windows drawn bilinear, candidates that were not one, frames with either */
    u32 violations;                /* a job in flight where none may be (log once each) */
    u64 apply_ticks;
    u64 pic_flat, pic_dadj, pic_cut, pic_tests, pic_scans, pic_renders; /* mipflat, tcut (RjResult.pic_*), renders with any */
} g_rjc;

static Tex *rj_tex_arr(const RjJob *j, u32 pi) { return j->ptex[pi]; }
static Tex *rj_extra_arr(const RjJob *j, u32 i) { return (Tex *)j->snap.extra_tex[i]; }

/* One texture lookup of the TEX_TIMED sample: timed on every 16th lookup and scaled (the clock is a system call). */
static Tex *rj_get_tex_timed(const PvrFrame *f, const PvrPoly *pp, u64 *acc) {
    static u32 tex_lookups;
    int timed = TEX_TIMED(++tex_lookups);
    u64 tt = timed ? svcGetSystemTick() : 0;
    Tex *tx = get_tex(f, g_cfg.text_filter && text_cand(pp) ? pp->tcw | TCW_TEXT : pp->tcw, pp->tsp);
    if (timed) {
        u64 d = 16 * (svcGetSystemTick() - tt);
        g_rt_tex += d;
        *acc += d;
    }
    return tx;
}
/* The lookups of render_job 0 (and the build's fallback on the emulation thread): where the build asks, in draw
 * order, as the renderer always did. */
static Tex *rj_tex_lazy(const RjJob *j, u32 pi) {
    return rj_get_tex_timed(j->f, &j->f->polys[pi], &g_rj.e_tex_ticks);
}
static Tex *rj_extra_lazy(const RjJob *j, u32 i) {
    const PvrHudQuad *q = &j->snap.extra[i];
    return get_tex_whole(j->f, q->tcw, q->tsp);
}

/* The polygon owns a triangle (tri_poly is non-decreasing): a polygon without one is not drawn and its texture
 * is not looked up (a lookup can decode, and a YUV picture is then decoded whole). */
static int poly_has_tri(const PvrFrame *f, u32 pi) {
    u32 lo = 0, hi = f->ntris;
    while (lo < hi) {
        u32 m = (lo + hi) >> 1;
        if (f->tri_poly[m] < pi) lo = m + 1;
        else hi = m;
    }
    return lo < f->ntris && f->tri_poly[lo] == pi;
}

/* render_job 1: the texture of every polygon, in polygon order, on the emulation thread (the texture cache is its
 * own), into the array the job reads. 0: no memory for the array (the frame is built on this thread then). */
static int rj_lookup_all(RjJob *j) {
    const PvrFrame *f = j->f;
    u32 np = pvr_frame_npolys(f);
    if (np > RJ_MAX_POLYS) np = RJ_MAX_POLYS;
    if (np > g_rj_ptex_cap) {
        u32 cap = (np + 1023u) & ~1023u;
        Tex **a = (Tex **)realloc(g_rj_ptex, cap * sizeof(Tex *));
        if (!a) return 0;
        g_rj_ptex = a;
        g_rj_ptex_cap = cap;
    }
    j->ptex = g_rj_ptex;
    j->npolys = np;
    Tex *last = NULL;
    u32 last_tcw = 0, last_sz = 0;
    int last_cand = 0;
    for (u32 pi = 0; pi < np; pi++) {
        const PvrPoly *pp = &f->polys[pi];
        if (!((pp->isp >> 25) & 1)) { j->ptex[pi] = NULL; continue; }
        int cand = g_cfg.text_filter && text_cand(pp);
        if (last && pp->tcw == last_tcw && (pp->tsp & 0x3F) == last_sz && cand == last_cand) { j->ptex[pi] = last; continue; }
        if (!poly_has_tri(f, pi)) { j->ptex[pi] = NULL; continue; }
        j->ptex[pi] = last = rj_get_tex_timed(f, pp, &j->e_tex_ticks);
        last_tcw = pp->tcw;
        last_sz = pp->tsp & 0x3F;
        last_cand = cand;
    }
    for (u32 i = 0; i < j->snap.nextra; i++) {
        const PvrHudQuad *q = &j->snap.extra[i];
        j->snap.extra_tex[i] = get_tex_whole(f, q->tcw, q->tsp);
    }
    return 1;
}

#if HWTEST
/* The verify mode (hardware-test builds; -DPVR_RJ_VERIFY, or render_job 2 where hwsys.c lets it through): at the
 * post the emulation thread builds the frame itself into shadow buffers, the worker builds it for real, and rj_apply
 * compares the two. What it can show on the console: a read that missed a barrier, or a datum the rules missed that
 * the emulation thread changed while the job ran. It cannot show GPU coherence. */
typedef struct RjShadow {
    RjTarget tgt;
    RjResult res;
    Batch hudb[HUD_MAX_BATCHES];
    PvrHudInfo info;
} RjShadow;
static RjShadow *g_rj_shadow;

static int rj_shadow_init(void) {
    RjShadow *s = (RjShadow *)calloc(1, sizeof *s);
    if (!s) return 0;
    s->tgt.batches = (Batch *)malloc(MAX_BATCHES * sizeof(Batch));
    s->tgt.gb = (GpuBufs *)malloc(GPUBUFS_BYTES);
    s->tgt.hudv = (PvrVert *)malloc(HUD_MAX_TRIS * 3 * sizeof(PvrVert));
    s->tgt.hud_flags = (u8 *)malloc(RJ_MAX_POLYS);
    s->tgt.pic_memo = (u8 *)malloc(RJ_MAX_POLYS);
    s->tgt.s3d_cls = g_s3d_armed ? (u8 *)malloc(RJ_MAX_POLYS) : NULL; /* its own classes, while 3D is armed */
    if (g_s3d_split_ok) { /* its own cut: working memory and split buffer (they build at the same time) */
        s->tgt.s3d_work = (S3dWork *)malloc(sizeof(S3dWork));
        s->tgt.s3d_splitv = (PvrVert *)malloc(S3D_SPLIT_BYTES);
    }
    if (!s->tgt.batches || !s->tgt.gb || !s->tgt.hudv || !s->tgt.hud_flags || !s->tgt.pic_memo || (g_s3d_armed && !s->tgt.s3d_cls) ||
        (g_s3d_split_ok && (!s->tgt.s3d_work || !s->tgt.s3d_splitv))) {
        free(s->tgt.batches); free(s->tgt.gb); free(s->tgt.hudv); free(s->tgt.hud_flags); free(s->tgt.pic_memo);
        free(s->tgt.s3d_cls); free(s->tgt.s3d_work); free(s->tgt.s3d_splitv); free(s);
        return 0;
    }
    s->tgt.hudb = s->hudb;
    s->tgt.hud_info = &s->info;
    s->tgt.flush = 0;
    g_rj_shadow = s;
    return 1;
}

static void rj_shadow_run(RjJob *j) {
    RjShadow *s = g_rj_shadow;
    RjJob sj = *j;
    sj.tgt = s->tgt;
    if (!j->tgt.s3d_work) sj.tgt.s3d_work = NULL, sj.tgt.s3d_splitv = NULL; /* no cut for the real build: none here */
    memset(&s->res, 0, sizeof s->res);
    memset(&s->info, 0, sizeof s->info);
    s->res.async = j->res.async;
    rj_build(&sj, &sj.tgt, &s->res);
    g_rjc.verify_runs++;
}

static int batch_eq(const Batch *a, const Batch *b) {
    return a->first == b->first && a->count == b->count && a->isp == b->isp && a->tsp == b->tsp && a->tcw == b->tcw &&
           a->list == b->list && a->cut == b->cut && a->flat_lod == b->flat_lod && a->s3d == b->s3d && a->s3dv == b->s3dv &&
           a->ofs == b->ofs && a->mk == b->mk &&
           a->tex == b->tex && a->base == b->base && a->depth == b->depth && a->alpha == b->alpha &&
           a->blend == b->blend && a->texenv == b->texenv;
}

/* The job's result (in the renderer's buffers) against the shadow's. */
static void rj_verify_compare(const RjJob *j) {
    const RjShadow *s = g_rj_shadow;
    RjResult x = j->res, y = s->res;
    x.ticks_tris = y.ticks_tris = x.ticks_hud = y.ticks_hud = 0;
    x.flush_calls = y.flush_calls = 0;
    x.flush_ticks = y.flush_ticks = 0;
    x.flush_fail = y.flush_fail = 0;
    x.ticks_s3d = y.ticks_s3d = 0;
    const char *what = NULL;
    u32 at = 0;
    if (memcmp(&x, &y, sizeof x)) {
        what = "result";
    } else {
        const GpuBufs *ga = g_gb[j->build], *gs = s->tgt.gb;
        for (u32 i = 0; i < x.nbatches && !what; i++) {
            if (!batch_eq(&g_batches[i], &s->tgt.batches[i]) || (x.by_index && g_batches[i].src != s->tgt.batches[i].src)) {
                what = "batch";
                at = i;
            } else if (i && memcmp(ga->idx + g_batches[i].first, gs->idx + g_batches[i].first, g_batches[i].count * 2u)) {
                what = "indices";
                at = i;
            }
        }
        if (!what && memcmp(ga->bg, gs->bg, sizeof ga->bg)) what = "background quad";
        if (!what && x.s3d_split_nv && j->tgt.s3d_splitv && s->tgt.s3d_splitv &&
            memcmp(j->tgt.s3d_splitv, s->tgt.s3d_splitv, x.s3d_split_nv * sizeof(PvrVert)))
            what = "the cut's split vertices";
        if (!what && x.hud_nv && memcmp(g_hudv[j->hud_build], s->tgt.hudv, x.hud_nv * sizeof(PvrVert))) what = "HUD vertices";
        for (u32 i = 0; i < x.hud_nb && !what; i++)
            if (!batch_eq(&g_hudb[j->hud_build][i], &s->hudb[i])) { what = "HUD batch"; at = i; }
        if (!what && (j->hud || j->snap.menus)) {
            u32 np = pvr_frame_npolys(j->f);
            if (np > RJ_MAX_POLYS) np = RJ_MAX_POLYS;
            if (memcmp(g_hud_flags, s->tgt.hud_flags, np)) what = "HUD flags";
            else if (memcmp(&g_hud_info, &s->info, sizeof s->info)) what = "HUD info";
        }
    }
    if (what) {
        if (g_rjc.verify_bad++ < 8)
            hwlog_printf("rjob: VERIFY MISMATCH frame %lu field %lu: %s %lu differs (total %lu batches %lu/%lu idx %lu/%lu)\n",
                         (unsigned long)j->f->frame_id, (unsigned long)g_last_render_frame, what, (unsigned long)at,
                         (unsigned long)x.total, (unsigned long)x.nbatches, (unsigned long)y.nbatches,
                         (unsigned long)x.nidx, (unsigned long)y.nidx);
    }
}
#endif /* HWTEST */

/* The bottom screen's guard (pvr_hud.h PvrHudFit): one log line per kind of element and level the first time it would
 * have left the bottom screen (emulation thread). */
static void hud_fit_log(const RjResult *r) {
    static const char *const k_kind[PVR_HUD_FIT_KINDS] = {"top-left HUD", "top-right HUD", "bottom-left HUD",
                                                          "bottom-right HUD", "race display", "boss gauge"};
    static u8 seen[64];
    const u32 lv = r->hud_fit_level >= 0 && r->hud_fit_level < 63 ? (u32)r->hud_fit_level : 63u;
    for (u32 k = 0; k < PVR_HUD_FIT_KINDS; k++) {
        if (!((r->hud_fit_mask >> k) & 1u) || ((seen[lv] >> k) & 1u)) continue;
        seen[lv] |= (u8)(1u << k);
        const float *b = r->hud_fit_box[k];
        hwlog_printf("bottom: the %s of level %ld would leave the bottom screen (x %.0f-%.0f, y %.0f-%.0f): moved inside "
                     "(frame %lu)\n", k_kind[k], (long)r->hud_fit_level, b[0], b[2], b[1], b[3],
                     (unsigned long)g_hw_frame);
    }
}

/* The job's result becomes the renderer's: what present reads (rules 7, 8). A job that could not build (no memory
 * for the draw order) drops its frame as flip_at_render's drop does: nothing stale is ever drawn. */
static void rj_apply(RjJob *j) {
    RjResult *r = &j->res;
    const int hb = j->hud_build;
    g_rt_tris += r->ticks_tris + j->e_tex_ticks; /* "tris" minus "tex" stays the build's own part */
    g_hud_ticks += r->ticks_hud;
#if HWTEST
    g_c3d_flush_calls += r->flush_calls;
    g_c3d_flush_ticks += r->flush_ticks;
#endif
    if (r->flush_fail && g_c3d_flush_svc) { /* c3d_flush_raw's rule, applied here: the SVC refused a range after a good probe */
        g_c3d_flush_svc = 0;
        g_c3d_flush_fails++;
    }
    if (!r->ok) {
        g_nbatches = 0;
        g_nverts = 0;
        g_hud_nb[hb] = 0;
        g_hud_under_nb[hb] = 0;
        g_hud_name[hb] = NULL;
        g_hud_polys = 0;
        g_s3d_job = g_s3d_menus_job = 0;
        g_s3d_moved = 0;
        g_s3d_nsplit = 0;
        g_pending = 0;
        g_held = 0;
        g_pend_verts = g_pend_strips = NULL; /* the TA's again; a deferred release recycles at the next C3D_FrameBegin */
        g_rjc.dropped++;
        g_st.flip_drops++;
        return;
    }
#if HWTEST
    if (j->verify && g_rj_shadow) rj_verify_compare(j);
#endif
    if (UNLIKELY(r->nlayers)) {
        static int said;
        if (!said++)
            dc_log("c3d: layers: the first picture with opaque pieces among the translucent ones: %lu, render %lu\n",
                   (unsigned long)r->nlayers, (unsigned long)j->f->frame_id);
    }
    g_nbatches = r->nbatches;
    g_nverts = r->nidx;
    g_s3d_job = j->s3d;
    g_s3d_menus_job = j->s3d_menus;
    g_s3d_moved = r->s3d_moved;
    g_s3d_nsplit = r->s3d_nsplit;
    g_s3d_zc_job = r->s3d_zc;
    g_s3d_pop_job = j->s3d_pop;
    g_s3d_sfull_job = j->s3d_sfull;
    if (j->s3d) {
        g_s3p.fst = r->s3d_fst; /* the focus's state, stepped by this build */
        g_s3s.builds++;
        g_s3s.ticks_sum += r->ticks_s3d;
        if (r->ticks_s3d > g_s3s.ticks_max) g_s3s.ticks_max = r->ticks_s3d;
        if (g_s3s.builds == 1 || r->s3d_zc < g_s3s.zc_min) g_s3s.zc_min = r->s3d_zc;
        if (r->s3d_zc > g_s3s.zc_max) g_s3s.zc_max = r->s3d_zc;
        g_s3s.zc_sum += r->s3d_zc;
        g_s3s.focus_pulls += r->s3d_zc < j->s3d_zc;
        if (r->s3d_cut_level >= 0 && j->s3d_split && r->s3d_cut_want) { /* a picture with triangles to cut */
            g_s3s.cut += r->s3d_cut_tris > 0;
            g_s3s.raised += r->s3d_cut_level > 0;
            if (r->s3d_cut_eps_px > g_s3s.eps_max) g_s3s.eps_max = r->s3d_cut_eps_px;
        } else if (j->s3d_split && r->s3d_cut_want && r->s3d_cut_level < 0) g_s3s.gaveup++;
        g_s3s.tris += r->s3d_cut_tris;
        if (r->s3d_cut_tris > g_s3s.tris_max) g_s3s.tris_max = r->s3d_cut_tris;
        g_s3s.pieces += r->s3d_cut_pieces;
        if (r->s3d_split_nv > g_s3s.nv_max) g_s3s.nv_max = r->s3d_split_nv;
        if (r->s3d_cut_batches > g_s3s.nb_max) g_s3s.nb_max = r->s3d_cut_batches;
        if (r->s3d_nsplit > g_s3s.nsplit_max) g_s3s.nsplit_max = r->s3d_nsplit;
        g_s3s.late += r->s3d_cut_late;
        g_s3s.over += r->s3d_cut_over;
        g_s3s.drop += r->s3d_cut_drop;
        g_s3s.cullkept += r->s3d_cullkept;
        if (UNLIKELY(r->s3d_cut_over || r->s3d_cut_drop)) {
            static u32 said;
            if (said++ < 4)
                hwlog_printf("s3d: frame %lu the cut's safety stop: over %lu drop %lu (both should stay 0)\n",
                             (unsigned long)g_hw_frame, (unsigned long)r->s3d_cut_over, (unsigned long)r->s3d_cut_drop);
        }
    }
    g_zmin = r->zmin;
    g_zscale = r->zscale;
    g_pt_ref = r->pt_ref;
    g_fog_color = r->fog_color;
    g_fog_dens = r->fog_dens;
    memcpy(g_xform, r->xform, sizeof g_xform);
    memcpy(g_fogt, r->fogt, sizeof g_fogt);
    g_hud_polys = r->hud_polys;
    g_hud_dark = r->hud_dark;
    if (UNLIKELY(r->hud_fit_mask)) hud_fit_log(r);
    g_race_hold = r->hud_race ? PVR_HUD_RACE_HOLD : g_race_hold ? g_race_hold - 1 : 0;
    g_hud_nb[hb] = r->hud_nb;
    g_hud_key[hb] = r->hud_key;
    g_hud_key_tex[hb] = r->hud_key_tex;
    g_hud_under_nb[hb] = r->hud_under_nb;
    /* The menu picture: a new picture can come under the same TCW (the title and the first screens share theirs), which
     * the key (made in the job, of the batches' words) cannot see; the slots' decode counts can (the cache is this
     * thread's). Nothing to fold elsewhere (0 batches), so the key of levels and fields has no decode counts. */
    for (u32 i = 0; i < r->hud_under_nb; i++)
        if (g_hudb[hb][i].tex) g_hud_key[hb] = (g_hud_key[hb] ^ g_hudb[hb][i].tex->gen) * 16777619u;
    g_hud_w[hb] = r->hud_w;
    g_hud_h[hb] = r->hud_h;
    g_hud_fade_b[hb] = r->hud_fade_b;
    g_hud_name[hb] = r->hud_name;
    g_hud_name_x[hb] = r->hud_name_x;
    g_hud_name_y[hb] = r->hud_name_y;
    g_hud_name_s[hb] = r->hud_name_s;
    if (r->pic_tests) {
        g_rjc.pic_flat += r->pic_flat;
        g_rjc.pic_dadj += r->pic_dadj;
        g_rjc.pic_cut += r->pic_cut;
        g_rjc.pic_tests += r->pic_tests;
        g_rjc.pic_scans += r->pic_scans;
        g_rjc.pic_renders++;
    }
    if (r->text_quads || r->text_miss) { /* the text windows of this frame (text_quad); a line whenever the counts change */
        g_rjc.text_quads += r->text_quads;
        g_rjc.text_miss += r->text_miss;
        g_rjc.text_frames++;
    }
    u32 tl = (r->text_quads << 8) | r->text_miss;
    if (tl != g_rjc.text_last) {
        g_rjc.text_last = tl;
        if (g_rjc.text_logged++ < 60) {
            hwlog_printf("text: frame %lu quads %lu miss %lu\n", (unsigned long)g_hw_frame, (unsigned long)r->text_quads,
                         (unsigned long)r->text_miss);
            for (u32 i = 0; i < r->text_ndbg; i++) {
                const TextDbg *d = &r->text_dbg[i];
                hwlog_printf("text:   %s pcw %08lX isp %08lX tsp %08lX tcw %08lX tris %lu box %.1f %.1f %.1f %.1f z %.5f uv %.3f %.3f %.3f %.3f\n",
                             d->quad ? "QUAD" : "miss", (unsigned long)d->pcw, (unsigned long)d->isp, (unsigned long)d->tsp,
                             (unsigned long)d->tcw, (unsigned long)d->tris, d->x0, d->y0, d->x1, d->y1, d->z, d->u0, d->v0,
                             d->u1, d->v1);
            }
        }
    }
    render_stats(6 + 3 * r->drawn, r->total, r->drawn);
}

#if HWTEST
/* Config keymix: the jobs that ended, for frames.csv's columns jobf, job_us and extra_us. A row takes one; the rare second
 * one of a field waits for the next row (jobf says which job it is). */
static struct { u32 field, job_us, extra_us; } g_rj_notes[4];
static u32 g_rj_note_w, g_rj_note_r;

static void rj_note(const RjJob *j) {
    const double us = 1000.0 / TICKS_PER_MS;
    if (g_rj_note_w - g_rj_note_r == 4) g_rj_note_r++;
    g_rj_notes[g_rj_note_w % 4].field = j->field;
    g_rj_notes[g_rj_note_w % 4].job_us = (u32)((double)j->job_ticks * us);
    g_rj_notes[g_rj_note_w++ % 4].extra_us = (u32)((double)j->extra_ticks * us);
}

void pvr_c3d_job_take(u32 *field, u32 *job_us, u32 *extra_us) {
    *field = *job_us = *extra_us = 0;
    if (g_rj_note_r == g_rj_note_w) return;
    *field = g_rj_notes[g_rj_note_r % 4].field;
    *job_us = g_rj_notes[g_rj_note_r % 4].job_us;
    *extra_us = g_rj_notes[g_rj_note_r++ % 4].extra_us;
}

/* the extra work's cleaning: the renderer's own, of a range this thread wrote */
static void rj_extra_clean(void *ctx, const void *p, u32 n) { rj_flush((RjResult *)ctx, p, n, 1); }
#endif

/* The job in flight ends and its result is applied. Every emulation-thread reader or writer of the job's data
 * calls this first (rule 12); ta.c's wait for a held slot or context is this too (g_ta_job_wait). */
static void rj_join(void) {
    if (!g_rj_open) return;
    u32 w = emu_where_set(EW_C3D_JOIN);
    render_job_join();
    g_emu_where = w;
    g_rj_open = 0;
#if HWTEST
    if (g_rj.timed) rj_note(&g_rj);
#endif
    rj_apply(&g_rj);
}

static void rj_job_main(void *arg) {
    RjJob *j = (RjJob *)arg;
#ifdef PVR_RJ_SLOW_MS
    svcSleepThread((s64)PVR_RJ_SLOW_MS * 1000000LL); /* test builds: the job straddles the next STARTRENDER */
#endif
#if HWTEST
    const u64 t0 = j->timed ? svcGetSystemTick() : 0;
    if (j->extra) { /* before everything else, where the strips are made */
        extrawork_run(j->extra, j->f, rj_extra_clean, &j->res);
        j->extra_ticks = svcGetSystemTick() - t0;
    }
#endif
    rj_build(j, &j->tgt, &j->res);
    render_job_step(RJ_STEP_RELEASE);
    ta_frame_release(j->f); /* last use of the frame: its slot, context and the draw order are the TA's again */
#if HWTEST
    if (j->timed) j->job_ticks = svcGetSystemTick() - t0; /* (the job itself is the emulation thread's after the join) */
#endif
}

static const char *rj_viol(const char *what) {
    if (g_rjc.violations++ < 4) hwlog_printf("rjob: ASSERT %s\n", what);
    return what;
}

/* The "rjob:" line (every FLUSH_LOG_EVERY top presents in the hardware test, and at exit): what the join
 * costs the emulation thread is the number the console run decides on (wait total / max, how often it waited). */
static void rj_log(const char *tag) {
    RenderJobStats rs;
    TaJobStats ts;
    render_job_stats(&rs);
    ta_job_stats(&ts);
    hwlog_printf("rjob: %s frame %lu posted %lu inline %lu dropped %lu no_array %lu | worker %lu jobs run %.1f ms max %.2f ms | "
                 "joins waited %lu, %.2f ms total max %.2f ms | ta waits %lu clashes %lu forced %lu late %lu/%lu | "
                 "defer %lu chunks %lu KB inline %lu decoded %lu buf %lu KB | "
                 "verify %lu bad %lu defer-verify %lu bad %lu | asserts %lu | stack %lu | text %lu quads %lu miss in %lu frames\n",
                 tag, (unsigned long)g_hw_frame, (unsigned long)g_rjc.posted, (unsigned long)g_rjc.inline_runs,
                 (unsigned long)g_rjc.dropped, (unsigned long)g_rjc.no_array, (unsigned long)rs.jobs, rs.run_us / 1000.0,
                 rs.run_max_us / 1000.0, (unsigned long)rs.join_waits, rs.wait_us / 1000.0, rs.wait_max_us / 1000.0,
                 (unsigned long)ts.waits, (unsigned long)ts.clashes, (unsigned long)ts.forced, (unsigned long)ts.late,
                 (unsigned long)ts.late_tris, (unsigned long)ts.defer_chunks, (unsigned long)(ts.defer_bytes >> 10),
                 (unsigned long)ts.defer_inline, (unsigned long)ts.defer_decoded, (unsigned long)ts.defer_buf_kb,
                 (unsigned long)g_rjc.verify_runs, (unsigned long)g_rjc.verify_bad, (unsigned long)ts.defer_verified,
                 (unsigned long)ts.defer_verify_bad, (unsigned long)g_rjc.violations, (unsigned long)rs.stack_used,
                 (unsigned long)g_rjc.text_quads, (unsigned long)g_rjc.text_miss, (unsigned long)g_rjc.text_frames);
    /* configs mipflat and tcut: batches made flat (dadj: with a leftover D adjust set back to normal, pvr_pic_tsp) /
     * cut-out, the polygon starts the rules tested and the vertex scans (once per polygon and render), over the
     * renders that had any */
    hwlog_printf("rjob: %s pic flat %llu dadj %llu cut %llu batches, tests %llu scans %llu in %llu renders\n", tag,
                 (unsigned long long)g_rjc.pic_flat, (unsigned long long)g_rjc.pic_dadj,
                 (unsigned long long)g_rjc.pic_cut, (unsigned long long)g_rjc.pic_tests,
                 (unsigned long long)g_rjc.pic_scans, (unsigned long long)g_rjc.pic_renders);
    /* config stripjob (ta.h): the strips whose triangles were left to the job, how full an arena was in the fullest
     * picture, and the calls whose strips went the old way, by reason */
    hwlog_printf("rjob: %s strips stripjob %d pictures %lu records %lu verts %lu, the most in a picture %lu of %lu verts %lu of "
                 "%lu records | the old way: drawn %lu yuv %lu full %lu nomem %lu | arenas %lu KB\n", tag, g_ta_stripjob,
                 (unsigned long)ts.strip_frames, (unsigned long)ts.strip_recs, (unsigned long)ts.strip_verts,
                 (unsigned long)ts.strip_vmax, (unsigned long)ts.strip_vcap, (unsigned long)ts.strip_rmax,
                 (unsigned long)ts.strip_rcap, (unsigned long)ts.strip_inline[TA_SI_DRAWN],
                 (unsigned long)ts.strip_inline[TA_SI_YUV], (unsigned long)ts.strip_inline[TA_SI_FULL],
                 (unsigned long)ts.strip_inline[TA_SI_NOMEM], (unsigned long)ts.strip_buf_kb);
    /* config stripidx (ta.h): the captures kept for it, the pictures drawn by index, the triangles in the arenas that did
     * not come as whole strips, the captures without a free arena, the most memory the vertex blocks took together */
    hwlog_printf("rjob: %s stripidx %d captures %lu pictures %lu loose %lu nospare %lu | vertex blocks %lu KB at most\n", tag,
                 stripidx_now(), (unsigned long)ts.idx_captures, (unsigned long)ts.idx_frames, (unsigned long)ts.idx_loose,
                 (unsigned long)ts.idx_nospare, (unsigned long)(g_vert_lin_max >> 10));
    /* config offscreen (core natives/offscreen.h): what was not sent since the start; a picture of another size than 640 x 480
     * after one of these would show a fault of the rule (ta.h g_ta_640) */
    hwlog_printf("rjob: %s offscreen %d models %lu with %lu triangles, cut triangles %lu | pictures of another size %lu |"
                 " unseen %d left at once %lu\n", tag,
                 g_offscreen, (unsigned long)g_nj_out.models, (unsigned long)g_nj_out.tris, (unsigned long)g_nj_out.cuts,
                 (unsigned long)g_ta_640_other, g_unseen_on, (unsigned long)g_unseen_left);
}

/* The second's own "rjob: frame" line (main.c, beside perf:): whether core 2 has room. The jobs whose end the
 * emulation thread came for in this second, their time, the longest; the least rest one had (render_job.h: from its end
 * to the moment it was wanted, 0 when the emulation thread waited), how many had less than 3 ms, how many were waited
 * for. Then what the TA left to them as strip records: records and vertices a picture, the most vertices a picture had
 * so far (an arena takes ts.strip_vcap), and the calls that went the old way in this second; the pictures drawn by index
 * (stripidx). */
void pvr_c3d_job_line(unsigned long fr, double t) {
    static u32 l_pics, l_recs, l_verts, l_old, l_idx;
    if (!g_rj_async) return;
    RenderJobSpan sp;
    TaJobStats ts;
    render_job_span(&sp);
    ta_job_stats(&ts);
    const u32 pics = ts.strip_frames - l_pics, recs = ts.strip_recs - l_recs, verts = ts.strip_verts - l_verts;
    u32 old = 0;
    for (int i = 0; i < TA_SI_N; i++) old += ts.strip_inline[i];
    if (sp.jobs)
        hwlog_printf("rjob: frame %lu t %.3f jobs %lu run_ms %.1f longest_ms %.2f rest_min_ms %.2f rest_under3 %lu waited %lu"
                     " strip_pics %lu recs %lu verts %lu most %lu old %lu by_index %lu\n",
                     fr, t, (unsigned long)sp.jobs, sp.run_us / 1000.0, sp.run_max_us / 1000.0, sp.rest_min_us / 1000.0,
                     (unsigned long)sp.tight, (unsigned long)sp.waits,
                     (unsigned long)pics, (unsigned long)(pics ? recs / pics : 0), (unsigned long)(pics ? verts / pics : 0),
                     (unsigned long)ts.strip_vmax, (unsigned long)(old - l_old), (unsigned long)(ts.idx_frames - l_idx));
    l_idx = ts.idx_frames;
    l_pics = ts.strip_frames;
    l_recs = ts.strip_recs;
    l_verts = ts.strip_verts;
    l_old = old;
}

/* Config mipflat: the level bias that makes the GPU choose a flat picture's level as the Dreamcast does, in the
 * PICA's 1/256 level (core/video/pvr_picflat.h pvr_pic_flat_bias): the Dreamcast picks it at the frame's size (w x h,
 * 640x480), the GPU at the size of the target the picture is drawn on (g_top_w x 240 dots of sc.sx x sc.sy pixels):
 * -256 on a plain target or eye (400x240: 1.6 and 2; 4:3, 320x240: 2 and 2) and at 800 dots (twice the columns, but the
 * rows decide), 0 on the supersampled one. 0 with mips=0 (no levels) or mipflat=0: then no batch changes at all.
 * sc: the scale of the target of this build's kind (s3d_plan.h s3d_scale). The value is set at each post for the job
 * (RjJob.flat_lod), never read by it from here. One log2f per post: no cache. */
static s16 pic_flat_lod(u32 w, u32 h, S3dScale sc) {
    if (!g_cfg.mipflat || !g_cfg.mips || !w || !h) return 0;
    const int sx = sc.sx, sy = sc.sy;
    return (s16)pvr_pic_flat_bias((float)w, (float)h, (float)(g_top_w * sx), (float)(240 * sy));
}

/* Config texsharp (0, the default: nothing is added): the level bias of every polygon that is no flat picture, `sharp`
 * 256ths of the way from the GPU's choice at the target's size to the Dreamcast's at 640x480 (pvr_picflat.h
 * pvr_sharp_bias): -1/256 level each at 400 and 800 dots and on an eye of 3D, always 0 on the supersampled target, which
 * has the Dreamcast's rows, and with mips=0. Set at each post for the job (RjJob.sharp_lod), as pic_flat_lod.
 * In force are the configured ones (SHARP_WANT) where the GPU has room for them, else less, down to none, gliding
 * (pvr_picflat.h pvr_sharp_room): sharp_room, at each new picture, with the time since the one before, this thread's wait
 * for the GPU (more than SHARP_LATE_TICKS is one) and the longest GPU time sampled since. */
#define SHARP_LATE_TICKS (u64)(TICKS_PER_MS / 2)
#define SHARP_WANT (g_cfg.texsharp * PVR_SHARP_STEP)
static SharpRoom g_sharp;                  /* starts as configured (pvr_c3d_init) */
static float g_sharp_ms;                   /* the longest GPU time since the last new picture (gpu_time_sample) */
static u64 g_sharp_at;                     /* the last new picture's tick */
static u32 g_sharp_late, g_sharp_full, g_sharp_less; /* for the log: waits, pictures with too little GPU time left, built with less */
static void sharp_room(u64 wait) {
    const u64 at = svcGetSystemTick();
    if (g_cfg.texsharp_drill) { /* hw.h: a test. The GPU's time and the picture's are acted out, by the picture's number */
        static int n;
        g_sharp_ms = ++n >= g_cfg.texsharp_drill && (n - g_cfg.texsharp_drill) % 450 < 150 ? 60.0f : 5.0f;
        g_sharp_at = at - (u64)(PVR_SHARP_PIC_MS * TICKS_PER_MS);
        wait = 0;
    }
    const int lack = pvr_sharp_room(&g_sharp, SHARP_WANT, wait > SHARP_LATE_TICKS, g_sharp_ms, (float)((at - g_sharp_at) / TICKS_PER_MS));
    g_sharp_at = at;
    g_sharp_ms = 0.0f;
    g_sharp_late += lack == 2;
    g_sharp_full += lack == 1;
}
/* The log's line of a second (main's status line) in which texsharp gave way; quiet while all of it is in force. */
void pvr_c3d_sharp_line(u64 frame) {
    static u32 late, full, less;
    if (g_cfg.texsharp && g_sharp_less != less)
        hwlog_printf("c3d: frame %llu texsharp gave way, now %d of %d/256: %lu waits for the GPU, %lu pictures that left it under %.1f ms,"
                     " %lu built with less\n", (unsigned long long)frame, g_sharp.now, SHARP_WANT, (unsigned long)(g_sharp_late - late),
                     (unsigned long)(g_sharp_full - full), (double)PVR_SHARP_FULL_LEFT, (unsigned long)(g_sharp_less - less));
    late = g_sharp_late;
    full = g_sharp_full;
    less = g_sharp_less;
}
/* The same second's line for config mipmake, when it did something: the textures that got levels, and with mipmake_ab
 * (hardware test) the chip's time with and without them. */
#if HWTEST
static struct { u32 pics, n[2]; float ms[2]; u8 sub; } g_made_ab; /* sub: the picture on the chip, 1 with, 2 without them, 0 neither */
static void made_ab_sample(float d) {
    if (!g_made_ab.sub) return;
    g_made_ab.n[g_made_ab.sub - 1]++;
    g_made_ab.ms[g_made_ab.sub - 1] += d;
}
#endif
/* Config colofs_ab (hardware test), as mipmake_ab: the chip's time for the pictures with the offset colours in their own red,
 * green and blue (sub 1) and as a brightness (2); 0: neither. */
#if HWTEST
static struct { u32 pics, n[2]; float ms[2]; u8 sub; } g_ofs_ab;
static void ofs_ab_sample(float d) {
    if (!g_ofs_ab.sub) return;
    g_ofs_ab.n[g_ofs_ab.sub - 1]++;
    g_ofs_ab.ms[g_ofs_ab.sub - 1] += d;
}
#endif
void pvr_c3d_ofs_line(u64 frame) {
#if HWTEST
    if (g_ofs_ab.n[0] | g_ofs_ab.n[1])
        hwlog_printf("c3d: frame %llu colofs_ab: with %lu pictures gpu %.2f ms, without %lu gpu %.2f ms\n", (unsigned long long)frame,
                     (unsigned long)g_ofs_ab.n[0], (double)(g_ofs_ab.n[0] ? g_ofs_ab.ms[0] / (float)g_ofs_ab.n[0] : 0.0f),
                     (unsigned long)g_ofs_ab.n[1], (double)(g_ofs_ab.n[1] ? g_ofs_ab.ms[1] / (float)g_ofs_ab.n[1] : 0.0f));
    g_ofs_ab.n[0] = g_ofs_ab.n[1] = 0;
    g_ofs_ab.ms[0] = g_ofs_ab.ms[1] = 0.0f;
#else
    (void)frame;
#endif
}
void pvr_c3d_made_line(u64 frame) {
    static u32 l_made, l_off, l_changed;
    static u64 l_ticks;
    if (g_made.made != l_made || g_made.put_off != l_off || g_made.changed != l_changed)
        hwlog_printf("c3d: frame %llu mipmake: levels made for %lu textures in %.2f ms, %lu put off (memory), %lu rewritten by the game\n",
                     (unsigned long long)frame, (unsigned long)(g_made.made - l_made), (double)(g_made.ticks - l_ticks) / TICKS_PER_MS,
                     (unsigned long)(g_made.put_off - l_off), (unsigned long)(g_made.changed - l_changed));
    l_made = g_made.made;
    l_off = g_made.put_off;
    l_changed = g_made.changed;
    l_ticks = g_made.ticks;
#if HWTEST
    if (g_made_ab.n[0] | g_made_ab.n[1])
        hwlog_printf("c3d: frame %llu mipmake_ab: with %lu pictures gpu %.2f ms, without %lu gpu %.2f ms\n", (unsigned long long)frame,
                     (unsigned long)g_made_ab.n[0], (double)(g_made_ab.n[0] ? g_made_ab.ms[0] / (float)g_made_ab.n[0] : 0.0f),
                     (unsigned long)g_made_ab.n[1], (double)(g_made_ab.n[1] ? g_made_ab.ms[1] / (float)g_made_ab.n[1] : 0.0f));
    g_made_ab.n[0] = g_made_ab.n[1] = 0;
    g_made_ab.ms[0] = g_made_ab.ms[1] = 0.0f;
#endif
}
static s16 pic_sharp_lod(u32 w, u32 h, S3dScale sc, int sharp) {
    if (!sharp || !g_cfg.mips || !w || !h) return 0;
    return (s16)pvr_sharp_bias(pvr_pic_flat_bias((float)w, (float)h, (float)(g_top_w * sc.sx), (float)(240 * sc.sy)), sharp);
}

/* Config mipmake: the level bias of the polygons drawn with made levels (pvr_mipmake.h pvr_made_bias), for the same target
 * as the two above; set at each post for the job (RjJob.made_lod). */
static s16 made_lod(u32 w, u32 h, S3dScale sc, int sharp) {
    if (!g_cfg.mipmake || !g_cfg.mips || !w || !h) return 0;
    return (s16)pvr_made_bias(g_cfg.mipmake, pvr_pic_flat_bias((float)w, (float)h, (float)(g_top_w * sc.sx), (float)(240 * sc.sy)), sharp);
}

/* ---- stereo 3D: the post (the emulation thread, at STARTRENDER: RAM reads allowed) -------------------------
 * The look (core/video/pvr_s3d_look.h) from the game's state read now (pvr_s3d_post.h), the scene classifier's results
 * latch (its own context, stepped once per post), the 3D rule's menus flag (the game's menus and the Game Instruction
 * pages), wall seconds since the last post, the app's Menu closed since; then the job's stereo inputs: the class rule's
 * (P = 0 and Zc's zn, glow, the sun, the cursor), the look's Zc ("by scene", the game's only look; final) and P (0),
 * the cut's (stereo_split, the full strength s3d_full_px, stereo_split_eps), the focus's (stereo_focus). Nothing
 * here writes game memory. */
static float s3d_full_px(void) { /* the full strength in force in px (15 or 21), or the forced one */
    const float full = g_s3d_full.now;
    return g_cfg.stereo_force > 0 && (float)g_cfg.stereo_force < full ? (float)g_cfg.stereo_force : full;
}
static float s3d_full_want(void) { return pvr_s3d_full(g_s3d_ask, g_s3d_full.want); } /* what the slider needs */

static void s3d_post(RjJob *j) {
    if (!g_s3d_armed) return;
    S3X_ADD(post);
    const float cpop = 0.0f, czc = (float)g_cfg.stereo_zc; /* the game's pop-out: none */
    j->s3d_sfull = s3d_full_px();
    j->s3d_zn = pvr_s3d_zn_eff(cpop, j->s3d_sfull, czc); /* the knee of the pop-out the cut and the shader share */
    j->s3d_glow = g_cfg.stereo_glow;
    j->s3d_cursor = g_cfg.stereo_cursor;
    j->s3d_split = g_cfg.stereo_split && g_s3d_split_ok;
    j->s3d_eps = (float)g_cfg.stereo_split_eps / 100.0f;
    j->s3d_topw = (float)g_top_w;
    j->s3d_focus = g_cfg.stereo_focus;
    j->s3d_fst = g_s3p.fst;
    j->s3d_menus = 0;
    j->s3d_sel = (PvrS3dSel){0.0f, 0};
    j->s3d_sun = 0;
    j->s3d_zc = czc;
    j->s3d_pop = pvr_s3d_pop_eff(cpop, j->s3d_sfull);
    j->s3d_front = 0;
    j->s3d_fdyn = j->s3d_fhold = 0;
    j->s3d_fields = 1;
    memset(j->s3d_fkey, 0, sizeof j->s3d_fkey);
    if (!g_s3d_cls || g_s3d_state != S3D_OK || !(g_cfg.stereo || g_cfg.stereo_force)) return;
    if (!j->s3d) {
        /* Not a pair (the slider down, or no strength yet): nothing of the look, the focus or the game's view is read,
         * as nothing of this post is used (the job, its result and the present use them only in a pair). The look is
         * "by scene" (PVR_S3D_LOOK_K), which keeps no state from post to post, so the first pair after the slider rises
         * gets the look it would have got anyway; the focus and the time step start afresh there (have 0). Only the
         * scene classifier's results latch is stepped (a few bytes of game RAM, at every post as its rule asks), so
         * that the first pair over a results screen is classified as one. This is the one piece of 3D work a start
         * that can show 3D does at each picture with the slider down, beside the slider's reading (s3d_cull_xpad,
         * s3d_sample) and this function's own stores above. */
        if (!g_s3p.sc_init) { scene_ctx_init(&g_s3p.sc); g_s3p.sc_init = 1; }
        SceneInfo si0;
        scene_read(&g_s3p.sc, &si0);
        g_s3p.have = 0;
        return;
    }
    S3X_ADD(postrun);
    PvrS3dPost p;
    memset(&p, 0, sizeof p);
    pvr_s3d_post_read(&p, g_ram, RAM_SIZE);
    if (!g_s3p.sc_init) { scene_ctx_init(&g_s3p.sc); g_s3p.sc_init = 1; }
    SceneInfo si;
    scene_read(&g_s3p.sc, &si);
    p.results = si.results;
    p.movie = si.movie;
    p.menus = pvr_s3d_menus(pvr_hud_menus(), p.mode);
    const u64 now = svcGetSystemTick();
    const u32 field = (u32)dc_stats()->frames;
    p.dt = g_s3p.have ? (float)((double)(now - g_s3p.tick) / (TICKS_PER_MS * 1000.0)) : 0.0f;
    p.resumed = g_s3d_resumed;
    g_s3d_resumed = 0;
    PvrS3dLookCfg cfg = g_cfg.stereo_lk;
    cfg.look = PVR_S3D_LOOK_K; /* "by scene", the game's only look */
    cfg.zc = czc;
    cfg.pop = cpop;
    const PvrS3dLook lk = pvr_s3d_look(&cfg, &p, &g_s3p.st);
    j->s3d_menus = p.menus;
    if (pvr_hud_menus()) j->s3d_sel = pvr_s3d_sel_read(g_ram, RAM_SIZE);
    j->s3d_sun = pvr_s3d_sun_at(p.lv, p.ev);
    j->s3d_zc = lk.zc;
    j->s3d_pop = pvr_s3d_pop_eff(lk.pop, j->s3d_sfull);
    j->s3d_front = 0; /* no pop-out: FRONT polygons stay on the glass */
    j->s3d_fdyn = pvr_s3d_focus_dynamic(p.ev, p.results, p.menus, p.mode, p.ls, p.movie);
    j->s3d_fhold = p.ls == 0x10 || p.ls == 6 || p.ls == 8 || p.movie;
    j->s3d_fkey[0] = (u32)p.ev, j->s3d_fkey[1] = p.lv, j->s3d_fkey[2] = p.act, j->s3d_fkey[3] = p.mode;
    j->s3d_fields = g_s3p.have && field > g_s3p.field ? field - g_s3p.field : 1u;
    g_s3p.lk = lk;
    g_s3p.tick = now;
    g_s3p.field = field;
    g_s3p.have = 1;
    g_s3s.posts++;
}

/* The draw order's cull margin (ta.h g_ta_cull_xpad; the emulation thread, at every STARTRENDER, before the post):
 * the strength is sampled here once for the post (g_s3d_post_px), so that the frame the margin was given for is the
 * frame classified as a pair. Then the full strength follows what the slider asks for (s3d_plan.h s3d_full_step), and
 * with it what the game leaves out beside the picture (natives/offscreen.h g_off_wide). stereo_cullpad 0, 3D not shown
 * or a build that cannot classify: margin 0 (the order is the 2D app's). w: the render area's width in frame pixels. */
static f32 s3d_cull_xpad(f32 w) {
    if (!g_s3d_armed) return 0.0f;
    S3X_ADD(cull);
    g_s3d_post_px = s3d_sample();
    g_s3d_post_have = 1;
    const float full0 = g_s3d_full.now;
    if (UNLIKELY(s3d_full_step(&g_s3d_full, s3d_full_want()) != full0)) {
        static u32 lines;
        if (lines++ < 40)
            hwlog_printf("s3d: frame %lu pictures made for %.0f px from now on (were for %.0f)\n", (unsigned long)g_hw_frame,
                         (double)g_s3d_full.now, (double)full0);
    }
    g_off_wide = s3d_full_wide(&g_s3d_full, PVR_S3D_S_NARROW);
    g_s3d_cull_w = w;
    g_s3d_cull_last = g_s3d_cls && g_s3d_post_px > 0.0f && g_cfg.stereo_cullpad
                          ? pvr_s3d_cull_pad(s3d_full_px(), w < 640.0f ? w : 640.0f, (float)g_top_w) : 0.0f;
    return g_s3d_cull_last;
}

/* main.c: the app's Menu closed (look E cuts at the next post) */
void pvr_c3d_s3d_menu_closed(void) {
    if (!g_s3d_armed) return;
    g_s3d_resumed = 1;
}

/* The s3d2: line of the second (main.c, beside gpu3d:): posts with the look, pair builds, cut pictures and those whose
 * threshold was raised or given up, cut triangles (sum and max a picture), pieces, the largest split vertex count and
 * extra batches, the largest threshold, late (triangles a raised threshold left whole: above 0 in a dense picture
 * such as the title's backdrop, not a fault), over (the safety stop: must stay 0), dropped cuts, the job's time for
 * the class pass, the focus and the cut's passes (avg and max us), the look's last kind, Zc (min, avg, max), the
 * character's view depth, the focus's pulls, the cull's last margin, the translucent triangles only the margin kept
 * in the order (kept: above 0 now and then shows that the draw order got the margin) and the frames that had the
 * margin without being built as a pair (mis: must stay 0). */
void pvr_c3d_s3d_line(unsigned long fr, double t) {
    if (!g_s3s.posts && !g_s3s.builds) return;
    const double us = 1000.0 / TICKS_PER_MS;
    hwlog_printf("s3d2: frame %lu t %.3f look %d posts %lu builds %lu cut %lu raised %lu gaveup %lu tris %lu max %lu pieces %lu "
                 "nv_max %lu nb_max %lu eps_max %.2f late %lu over %lu drop %lu splitb_max %lu job_us %.0f max %.0f kind %lu "
                 "zc %.1f %.1f %.1f d %.1f pulls %lu cullpad %.1f kept %lu mis %lu\n",
                 fr, t, PVR_S3D_LOOK_K, (unsigned long)g_s3s.posts, (unsigned long)g_s3s.builds, (unsigned long)g_s3s.cut,
                 (unsigned long)g_s3s.raised, (unsigned long)g_s3s.gaveup, (unsigned long)g_s3s.tris,
                 (unsigned long)g_s3s.tris_max, (unsigned long)g_s3s.pieces, (unsigned long)g_s3s.nv_max,
                 (unsigned long)g_s3s.nb_max, (double)(g_s3s.eps_max < 1e29f ? g_s3s.eps_max : -1.0f),
                 (unsigned long)g_s3s.late, (unsigned long)g_s3s.over, (unsigned long)g_s3s.drop,
                 (unsigned long)g_s3s.nsplit_max, g_s3s.builds ? (double)g_s3s.ticks_sum * us / g_s3s.builds : 0.0,
                 (double)g_s3s.ticks_max * us, (unsigned long)g_s3p.lk.kind,
                 (double)(g_s3s.builds ? g_s3s.zc_min : 0.0f),
                 (double)(g_s3s.builds ? g_s3s.zc_sum / (float)g_s3s.builds : 0.0f), (double)g_s3s.zc_max,
                 (double)g_s3p.lk.d, (unsigned long)g_s3s.focus_pulls, (double)g_s3d_cull_last,
                 (unsigned long)g_s3s.cullkept, (unsigned long)g_s3s.cullmis);
    memset(&g_s3s, 0, sizeof g_s3s);
}

/* The render hook's second half (the emulation thread): everything that needs the game, the texture cache or the
 * pending-frame state, then the build, here or on the worker. The caller has joined the previous job and
 * presented the previous frame (rule 6: the lookups come after the flip). */
static void rj_render(const PvrFrame *f) {
    RjJob *j = &g_rj;
    if (g_rj_open) { rj_viol("a job is open at the post"); rj_join(); }
    if (g_ta_job_deferred && f->order) rj_viol("a deferred frame is already ordered at the post");
    memset(&j->res, 0, sizeof j->res);
    j->f = f;
    j->frame_w = g_frame_w;
    j->frame_h = g_frame_h;
    j->build = g_build;
    j->hud_build = g_hud_build;
    j->order_here = g_ta_job_deferred;
    j->verify = 0;
    j->text_filter = g_cfg.text_filter;
    j->tcut = g_cfg.tcut;
    j->backdrop = g_cfg.backdrop;
    j->e_tex_ticks = 0;
    j->ptex = NULL;
    j->npolys = 0;
    j->tex_poly = rj_tex_lazy;
    j->tex_extra = rj_extra_lazy;
    j->hud = 0;
    if (g_hud_mode != HUD_MODE_TOP && !(g_hud_mode == HUD_MODE_BOTTOM && !bottom_c3d_live()))
        j->hud = g_hud_mode == HUD_MODE_BOTTOM ? 2 : 1;
    j->hud_top = !j->hud && g_cfg.hud_top_scale > 100 ? (float)g_cfg.hud_top_scale / 100.0f : 1.0f;
    memset(&j->snap, 0, sizeof j->snap);
    /* any HUD mode, needs both HUD buffers: the bottom screen goes dark with the top one, and the game's menu picture is
     * on the bottom screen too (bottom_c3d_game_bg) */
    const int below = g_hudv[0] && g_hudv[1] && bottom_c3d_live(), under = below && bottom_c3d_game_bg();
    /* the game's share of the HUD, now: the guest does not run, the bottom pass's progress is as the flip left it */
    if (j->hud || below || j->hud_top > 1.0f)
        /* the progress bar's icon (bottom_info.h bottom_bar_marker) goes with the bar, wherever the HUD is */
        pvr_hud_snapshot(&j->snap, f->frame_id, j->hud == 2 && g_cfg.bottom_rings, below && bottom_c3d_progress_on());
    j->snap.menus = under && j->snap.menus;
    j->dim = below && j->snap.in_level;
    j->under_dim = g_cfg.bottom_dim >= 10 && g_cfg.bottom_dim <= 100 ? g_cfg.bottom_dim : 100;
    j->hud_dark = g_hud_dark;
    /* stereo 3D: classify when the strength is above 0 now (taken at this STARTRENDER's cull hook, the same reading
     * the draw order's margin was decided by); the present decides with its own reading. The look and the focus
     * (s3d_post) are stepped at every post while 3D can be shown, also with the slider down. */
    j->s3d = 0;
    j->s3d_cull_wb = 0;
    if (g_s3d_armed) {
        const float px = g_s3d_post_have ? g_s3d_post_px : s3d_sample();
        const int margin = g_s3d_post_have && g_s3d_cull_last > 0.0f;
        g_s3d_post_have = 0;
        j->s3d = g_s3d_cls && px > 0.0f;
        j->s3d_cull_wb = margin ? f2u(g_s3d_cull_w > 640.0f ? g_s3d_cull_w : 640.0f) : 0u;
        if (UNLIKELY(margin && !j->s3d)) { /* never by construction (the same sample): a frame culled for a pair */
            j->s3d_cull_wb = 0;
            static int said;
            g_s3s.cullmis++;
            if (!said++) dc_log("s3d: the draw order had the 3D margin in a frame not built as a pair\n");
        }
        s3d_post(j);
    }
    /* the flat pictures' level bias for the target of this build's kind (s3d_plan.h s3d_scale: built for 3D a plain eye,
     * else the flat target; j->s3d is 0 when not armed) */
    j->flat_lod = pic_flat_lod(j->frame_w, j->frame_h, s3d_scale(g_ssaa, g_top800, j->s3d));
    j->sharp_lod = pic_sharp_lod(j->frame_w, j->frame_h, s3d_scale(g_ssaa, g_top800, j->s3d), g_sharp.now); /* everything else's */
    g_sharp_less += g_sharp.now < SHARP_WANT;
    j->flat_tsp = g_cfg.mipflat && g_cfg.mips; /* on every target: a leftover level setting blurs it on each */
    j->made = g_cfg.mipmake && g_cfg.mips;
    j->made_lod = made_lod(j->frame_w, j->frame_h, s3d_scale(g_ssaa, g_top800, j->s3d), j->sharp_lod);
    g_made_left = MADE_BUDGET;
    /* stripidx (ta.h): drawn by index when the TA kept this picture's strips for it and nothing here needs the vertices
     * of whole opaque triangles: not in a picture built for 3D (its classes, focus and cut read every one) nor one whose
     * menu picture goes to the bottom screen too (pvr_hud.c looks for it among them), nor one of the menus with config
     * layers (pvr_layers.h moves some of them), nor in a run of the A/B knobs. One rule a picture; the TA is told it for
     * the next capture, and what it kept in vain ta_frame_order makes triangles of */
    g_ta_index_ok = PVR_RAW_CMDS && g_ta_job_deferred && !j->s3d && !j->snap.menus && !g_cfg.gpu_ab &&
                    !(g_ta_stripidx && g_cfg.layers && pvr_hud_menus());
    g_frame_strips = g_ta_index_ok ? (const u32 *)ta_frame_by_index(f) : NULL;
    j->by_index = g_frame_strips != NULL;
    j->layers = g_cfg.layers && !j->by_index;
    int async = g_rj_async;
    if (async && !rj_lookup_all(j)) { /* no memory for the per-polygon array: this frame is built here */
        g_rjc.no_array++;
        async = 0;
    }
    if (async) {
        j->tex_poly = rj_tex_arr;
        j->tex_extra = rj_extra_arr;
    }
    j->tgt.batches = g_batches;
    j->tgt.gb = g_gb[j->build];
    j->tgt.hudv = g_hudv[j->hud_build];
    j->tgt.hudb = g_hudb[j->hud_build];
    j->tgt.hud_flags = g_hud_flags;
    j->tgt.hud_info = &g_hud_info;
    j->tgt.s3d_cls = g_s3d_cls;
    j->tgt.s3d_work = g_s3d_work;
    j->tgt.s3d_splitv = g_s3d_split_ok ? S3D_SPLITV(g_gb[j->build]) : NULL;
    j->tgt.pic_memo = g_pic_memo;
    j->tgt.flush = 1;
    j->res.async = async;
    /* the pending frame, as the build used to leave it (rule 8: set here, never by the job) */
    g_render_use = g_use_counter; /* textures this frame samples (see tex_in_flight) */
    g_pend_verts = f->verts;
    g_frame_verts = f->verts;
    g_pend_strips = g_frame_strips;
    g_pending = 1;
#if HWTEST
    if (g_rj_verify && g_rj_shadow && g_ta_job_deferred) {
        j->verify = 1;
        rj_shadow_run(j);
    }
#endif
#if HWTEST
    j->timed = async && g_cfg.keymix;
    j->extra = j->timed ? keymix_extra() : 0; /* the finished picture's: the mixer sets the next one's after this hook */
    j->field = (u32)dc_stats()->frames + 1u;  /* as frames.csv counts the field that is running */
    j->extra_ticks = j->job_ticks = 0;
#endif
    if (async) {
        g_rj_open = 1;
        g_rjc.posted++;
        render_job_post(rj_job_main, j);
        return;
    }
    g_rjc.inline_runs++;
    rj_build(j, &j->tgt, &j->res);
    if (j->order_here) ta_frame_release(f); /* a deferred frame is released by its build (no worker, or no array) */
    rj_apply(j);
}

/* The start of the worker (renderer init): config render_job. */
static void rj_init(void) {
    int want = g_cfg.render_job > 0;
#if HWTEST
#if defined(PVR_RJ_VERIFY)
    g_rj_verify = want;
#else
    g_rj_verify = want && g_cfg.render_job >= 2;
#endif
#endif
    if (!want) {
        dc_log("c3d: render job off (config render_job %d%s): the render is built inline\n", g_cfg.render_job,
               ""); /* an empty %s: the log line keeps its format */
        return;
    }
    if (render_job_init()) {
        g_rj_async = 1;
        g_ta_job_deferred = 1;
        g_ta_job_wait = rj_join;
#ifdef HW_CFG_TA_DEFER /* hw.h: config ta_defer, the TA's DMA parse without the vertex decode (ta.h); needs the worker */
        g_ta_defer = g_cfg.ta_defer > 0;
#endif
        g_ta_stripjob = g_cfg.stripjob > 0; /* the TA's strips made into triangles by the job (ta.h); needs the worker too */
        g_ta_stripidx = PVR_RAW_CMDS && g_cfg.stripidx > 0; /* ... the opaque ones drawn from where they are (ta.h) */
        g_arena_word0 = g_cfg.stripidx == 2;
        g_ta_index_ok = 0; /* the first post says */
    }
#if HWTEST
    if (g_rj_verify && !rj_shadow_init()) {
        dc_log("c3d: render job verify: no memory for the shadow buffers, off\n");
        g_rj_verify = 0;
    }
#endif
    dc_log("c3d: render job %s (config render_job %d%s), ta_defer %d, stripjob %d, stripidx %d\n",
           g_rj_async ? "ON: worker started" : "worker not started: inline", g_cfg.render_job, g_rj_verify ? ", verify" : "",
           g_ta_defer, g_ta_stripjob, stripidx_now());
}

/* The APT hook (main.c, suspend and sleep) and the exits: no job in flight, its result applied. */
void pvr_c3d_job_join(void) { rj_join(); }

static void rj_exit(void) {
    rj_join();
    if (g_rj_async) {
        rj_log("exit");
        render_job_exit();
        g_rj_async = 0;
    }
    g_ta_job_deferred = 0;
    g_ta_job_wait = NULL;
    g_ta_defer = 0;
    g_ta_stripjob = 0;
    g_ta_stripidx = 0;
#if HWTEST
    extrawork_close(); /* no job is left that could use its buffers */
    if (g_rj_shadow) {
        free(g_rj_shadow->tgt.batches); free(g_rj_shadow->tgt.gb); free(g_rj_shadow->tgt.hudv);
        free(g_rj_shadow->tgt.hud_flags); free(g_rj_shadow->tgt.pic_memo);
        free(g_rj_shadow->tgt.s3d_cls); free(g_rj_shadow->tgt.s3d_work); free(g_rj_shadow->tgt.s3d_splitv);
        free(g_rj_shadow);
        g_rj_shadow = NULL;
    }
#endif
    free(g_rj_ptex);
    g_rj_ptex = NULL;
    g_rj_ptex_cap = 0;
}

#if PVR_GPU_AB
/* ---- GPU A/B knobs (config gpu_ab=1, the hardware test; docs/design/gpu-ab.md, tools/reports/gpuab.py) ---------------------
 * One console run answers what each GPU cost (docs/design/gpu-ab.md) amounts to. In
 * windows of AB_WIN renders inside two scenes of the play3b replay, ONE render-only switch (a "knob") is on at a time,
 * in the order A B B A B B A ... (A = no knob: every knob's two B windows have an A window on both sides, so a drift
 * of the scene's cost cancels). The knobs change only how a picture is drawn; the emulation, its timing and the
 * replay do not depend on it. The GPU time of each frame (C3D_GetDrawingTime) is attributed to the knob state it was
 * built under and summed per window; each finished window is one log line:
 *   gpu: ab win 2003 scene ec1 w 2 role B knob fog_off n 40 gpu_ms 1821.30 mean 45.533 med 44.901 p90 58.100
 *        max 61.200 idx 779104 bat 25760 field 17021-17233
 * The knobs, in test order (the first ones are the most useful if a scene ends early): */
enum {
    AB_BASE,         /* no knob */
    AB_NOMIP,        /* every texture bound with maxLevel 0: the top level only (against config mips 1) */
    AB_SSAA_OFF,     /* 240x400 (at 800 dots: 240x800) target instead of 480x800 (the SSAA comparison) */
    AB_FOG_OFF,      /* TexEnv stage 2 (fog) neutral */
    AB_OFS_OFF,      /* TexEnv stage 1 (offset colour) neutral */
    AB_RAMP_OFF,     /* stages 1 and 2 neutral and texture unit 1 disabled: the ramp costs nothing */
    AB_BOTTOM_OFF,   /* no bottom-screen pass in the frame */
    AB_CLEAR_ALL,    /* colour and depth clear (against the colour-only clear) */
    AB_CLEAR_NONE,   /* no clear at all (the background quad still rewrites colour and depth): the clear's whole cost */
    AB_OPAQUE_ONLY,  /* translucent batches not drawn */
    AB_TRANS_ONLY,   /* opaque and punch-through batches not drawn */
    AB_TEX8,         /* every texture replaced by one 8x8 texture: the bound of texture fetch and cache cost */
    AB_NEAREST,      /* bilinear filter forced to nearest */
    AB_NTH2,         /* every second batch not drawn: cost per draw against cost per fragment */
    AB_EMPTY,        /* only the background quad: the fixed cost of a frame */
    AB_RESTATE,      /* depth, alpha, blend and TexEnv state written again before every batch, picture unchanged */
    AB_RETEX,        /* texture bind and texture cache clear written again before every batch, picture unchanged */
    AB_NOCACHECLR,   /* the texture cache is never cleared at a texture bind; stale texels may show */
    AB_N
};
static const char *const k_ab_name[AB_N] = {"base",     "nomip",       "ssaa_off",    "fog_off", "ofs_off",  "ramp_off", "bottom_off",
                                            "clear_all", "clear_none", "opaque_only", "trans_only", "tex8",   "nearest",
                                            "nth2",     "empty",       "restate", "retex",    "nocacheclr"};
#define AB_WIN 40 /* renders per window (a render = a top frame drawn from a render) */
/* The scenes (fields of the play3b replay, build/trace/play3_scenes.txt): the Station Square night cutscene and
 * Emerald Coast act 1. Outside them no knob is on and nothing is logged. */
typedef struct AbScene { const char *name; u32 f0, f1; } AbScene;
static const AbScene k_ab_scene[] = {{"ssn", 2605, 5423}, {"ec1", 16837, 21204}};
#define AB_NSCENES ((int)(sizeof k_ab_scene / sizeof k_ab_scene[0]))

typedef struct AbTag {
    u32 win;            /* 0: not in a window; else (scene + 1) * 1000 + window index + 1 */
    u8 scene, knob, role;
    u32 widx, field, idx, nb;
} AbTag;
static struct {
    int on;
    u8 list[AB_N];      /* the knobs that can run here, in test order */
    int nlist;
    int scene;          /* the scene the last render was in (-1: none) */
    u32 scene_renders;  /* renders in it so far */
    int done_logged;
    int knob;           /* the knob of the frame being drawn (AB_BASE: none) */
    AbTag cur, sub;     /* the frame being built / the frame on the GPU */
} g_ab;
/* the window whose GPU samples are being summed */
static struct {
    AbTag t;
    u32 n, f0, f1;
    double sum, max;
    float v[AB_WIN + 8];
    unsigned long idx, nb;
} g_abw;
static Tex g_ab_t8;     /* the knob "tex8" */
static int g_ab_t8_ok;

static void ab_init(void) {
    memset(&g_ab, 0, sizeof g_ab);
    g_ab.scene = -1;
    if (!g_cfg.gpu_ab) return;
    /* the knob's target is the flat one without supersampling: at 400 dots, armed, the plain eye is that target already
     * (the knob's run has no 3D: s3d_sample is 0 while g_ab.on); at 800 dots it has the 800 columns (240x800, plain
     * transfer). Beside the 480x800 target and two eyes a 240x800 one does not fit into the video memory: the knob is
     * then unavailable (the line below names it), and stereo=0 leaves it the room. */
    if (g_ssaa)
        g_target_lo = g_target_eye && !g_top800 ? g_target_eye
                                   : C3D_RenderTargetCreate(240, g_top800 ? 800 : 400, GPU_RB_RGBA8, GPU_RB_DEPTH24_STENCIL8);
    memset(&g_ab_t8, 0, sizeof g_ab_t8);
    g_ab_t8_ok = C3D_TexInit(&g_ab_t8.tex, 8, 8, GPU_RGBA8);
    if (g_ab_t8_ok) {
        u32 *p = (u32 *)g_ab_t8.tex.data;
        for (int i = 0; i < 64; i++) p[i] = 0x808080FFu; /* mid grey, opaque (RGBA) */
        c3d_flush_tex(&g_ab_t8.tex);
        C3D_TexSetFilter(&g_ab_t8.tex, GPU_LINEAR, GPU_LINEAR);
        C3D_TexSetWrap(&g_ab_t8.tex, GPU_REPEAT, GPU_REPEAT);
        g_ab_t8.pa3 = osConvertVirtToPhys(g_ab_t8.tex.data) >> 3;
    }
    char miss[160];
    int mn = 0;
    miss[0] = 0;
    for (int k = AB_BASE + 1; k < AB_N; k++) {
        int ok = 1;
        if (k == AB_SSAA_OFF) ok = g_target_lo != NULL;
        else if (k == AB_FOG_OFF || k == AB_OFS_OFF || k == AB_RAMP_OFF) ok = g_ramp_ok;
        else if (k == AB_TEX8) ok = g_ab_t8_ok;
        else if (k == AB_NOMIP) ok = g_cfg.mips != 0;
        if (ok) g_ab.list[g_ab.nlist++] = (u8)k;
        else mn += snprintf(miss + mn, sizeof miss - (size_t)mn, " %s", k_ab_name[k]);
    }
    g_ab.on = g_ab.nlist > 0;
    char sc[96];
    int sn = 0;
    sc[0] = 0;
    for (int i = 0; i < AB_NSCENES; i++)
        sn += snprintf(sc + sn, sizeof sc - (size_t)sn, " %s fields %lu-%lu", k_ab_scene[i].name,
                       (unsigned long)k_ab_scene[i].f0, (unsigned long)k_ab_scene[i].f1);
    dc_log("c3d: gpu_ab %s: %d knobs, windows of %d renders in%s; unavailable:%s (240x%d target %s, vram free %luK)\n",
           g_ab.on ? "on" : "OFF", g_ab.nlist, AB_WIN, sc, mn ? miss : " none", g_top800 ? 800 : 400,
           g_target_lo ? "ok" : "none", (unsigned long)(vramSpaceFree() >> 10));
}

/* Called for every top frame about to be drawn (after C3D_FrameBegin): decides its knob. fresh_top: the frame is
 * a render's (not the framebuffer view). The frame's tag goes to g_ab.sub when it is submitted. */
static void ab_begin_frame(u32 now, int fresh_top) {
    g_ab.knob = AB_BASE;
    memset(&g_ab.cur, 0, sizeof g_ab.cur);
    if (!g_ab.on || !fresh_top) return;
    int sc = -1;
    for (int i = 0; i < AB_NSCENES; i++)
        if (now >= k_ab_scene[i].f0 && now <= k_ab_scene[i].f1) sc = i;
    if (sc != g_ab.scene) {
        g_ab.scene = sc;
        g_ab.scene_renders = 0;
        g_ab.done_logged = 0;
        if (sc >= 0)
            hwlog_printf("gpu: ab scene %s begin field %lu (hw frame %lu): %d knobs, %d windows of %d renders\n",
                         k_ab_scene[sc].name, (unsigned long)now, (unsigned long)g_hw_frame, g_ab.nlist,
                         1 + 3 * g_ab.nlist, AB_WIN);
    }
    if (sc < 0) return;
    u32 widx = g_ab.scene_renders / AB_WIN;
    g_ab.scene_renders++;
    /* window 0: A; then per knob k (k = 0..): windows 1 + 3k, 2 + 3k = B, B and 3 + 3k = A */
    u32 k = widx ? (widx - 1) / 3 : 0, r = widx ? (widx - 1) % 3 : 2;
    if (widx && k >= (u32)g_ab.nlist) { /* the sequence is complete */
        if (!g_ab.done_logged) {
            g_ab.done_logged = 1;
            hwlog_printf("gpu: ab scene %s sequence complete at field %lu\n", k_ab_scene[sc].name, (unsigned long)now);
        }
        return;
    }
    int b = widx && r < 2;
    g_ab.knob = b ? g_ab.list[k] : AB_BASE;
    AbTag *t = &g_ab.cur;
    t->win = (u32)(sc + 1) * 1000u + widx + 1;
    t->scene = (u8)sc;
    t->knob = (u8)g_ab.knob;
    t->role = b ? 'B' : 'A';
    t->widx = widx;
    t->field = now;
    t->idx = g_nverts; /* the render being drawn (rendered, held, now shown) */
    t->nb = g_nbatches;
}

static void ab_emit(void) {
    if (!g_abw.t.win || !g_abw.n) {
        memset(&g_abw, 0, sizeof g_abw);
        return;
    }
    float s[AB_WIN + 8];
    u32 n = g_abw.n;
    memcpy(s, g_abw.v, n * sizeof(float));
    for (u32 i = 1; i < n; i++) { /* insertion sort: median and p90 */
        float x = s[i];
        u32 j = i;
        while (j && s[j - 1] > x) { s[j] = s[j - 1]; j--; }
        s[j] = x;
    }
    hwlog_printf("gpu: ab win %lu scene %s w %lu role %c knob %s n %lu gpu_ms %.2f mean %.3f med %.3f p90 %.3f max %.3f"
                 " idx %lu bat %lu field %lu-%lu\n",
                 (unsigned long)g_abw.t.win, k_ab_scene[g_abw.t.scene].name, (unsigned long)g_abw.t.widx, g_abw.t.role,
                 k_ab_name[g_abw.t.knob], (unsigned long)n, g_abw.sum, g_abw.sum / n, s[n / 2], s[(n * 9) / 10],
                 g_abw.max, g_abw.idx, g_abw.nb, (unsigned long)g_abw.f0, (unsigned long)g_abw.f1);
    memset(&g_abw, 0, sizeof g_abw);
}

/* A GPU time sample (ms) came in for the frame tagged g_ab.sub */
static void ab_sample(float d) {
    if (!g_ab.on) return;
    const AbTag *t = &g_ab.sub;
    if (!t->win) return; /* a bottom-only frame, the framebuffer view or a frame outside the windows */
    if (t->win != g_abw.t.win) { /* the previous window ended short (a scene ended): frames finish in order */
        ab_emit();
        g_abw.t = *t;
        g_abw.f0 = t->field;
    }
    if (g_abw.n < AB_WIN + 8) g_abw.v[g_abw.n++] = d;
    g_abw.sum += d;
    if (d > g_abw.max) g_abw.max = d;
    g_abw.idx += t->idx;
    g_abw.nb += t->nb;
    g_abw.f1 = t->field;
    if (g_abw.n >= AB_WIN) ab_emit(); /* every frame of the window is in */
}

/* "ab:ec1:w4:B:fog_off", "ab:-" (between windows) or "ab:off": for the log's per-second gpu: line (main.c may append it) */
const char *pvr_c3d_ab_state(void) {
    static char buf[48];
    if (!g_ab.on) return "ab:off";
    if (!g_ab.cur.win) return "ab:-";
    snprintf(buf, sizeof buf, "ab:%s:w%lu:%c:%s", k_ab_scene[g_ab.cur.scene].name, (unsigned long)g_ab.cur.widx,
             g_ab.cur.role, k_ab_name[g_ab.cur.knob]);
    return buf;
}

static void ab_exit(void) {
    if (g_ab.on) ab_emit();
    g_ab.on = 0;
    if (g_ab_t8_ok) C3D_TexDelete(&g_ab_t8.tex);
    g_ab_t8_ok = 0;
    if (g_target_lo && g_target_lo != g_target_eye) C3D_RenderTargetDelete(g_target_lo);
    g_target_lo = NULL;
}
#else
#if HWTEST
const char *pvr_c3d_ab_state(void) { return "ab:n/a"; } /* no knob table in this build (PVR_RAW_CMDS 0) */
#endif
#endif /* PVR_GPU_AB */

/* ---- stereo 3D: the strength --------------------------------------------------------------------------------
 * 0 when unavailable or during an A/B run, and in a level that is never shown in 3D (Sky Chase: s3d_flat_here); with
 * the test key top_switch=N on and off by itself every N renders, at the full strength; the forced strength
 * (stereo_force, the test builds: in an emulator always, on a console while the slider reads above 0.1); 0 with stereo
 * off; else the slider's own strength (pvr_s3d_slider_px: 0 at the bottom, 6.3 px just above it to 21 px at the top),
 * filtered (pvr_s3d_filter: a dead band of 0.2 px, on from 0.5 px, off below 0.4 px) and held to the full strength in
 * force. g_s3d_ask keeps what was asked for before that: from it the full strength follows (s3d_cull_xpad).
 * At 800 dots the screen changes its mode where the slider leaves its bottom end, so there the strength comes back only
 * half a second after it last went (s3d_plan.h s3d_dwell). The emulation thread's. */
static float s3d_held(float px) {
    if (!g_top800) return px;
    if (s3d_dwell(&g_s3d_dwell, px > 0.0f, (unsigned)(u64)(svcGetSystemTick() / TICKS_PER_MS))) return px;
    if (px > 0.0f) S3X_ADD(dwell);
    return 0.0f;
}

/* The game is in a level that is never shown in 3D (core/video/pvr_s3d.h pvr_s3d_flat_place). Reads main RAM. */
static int s3d_flat_here(void) { return pvr_s3d_flat_place(sa_rd32(SA_V_GAMEMODE), sa_rd16(SA_V_LEVEL)); }

static float s3d_sample(void) {
    if (!g_s3d_armed) return 0.0f;
    S3X_ADD(sample);
    g_s3d_ask = 0.0f;
    float sl = osGet3DSliderState();
    if (!(sl >= 0.0f)) sl = 0.0f; /* NaN */
    if (sl > 1.0f) sl = 1.0f;     /* Azahar reports up to 2.55 */
    g_s3d_slider = sl;
    if (g_s3d_state != S3D_OK) return 0.0f;
#if PVR_GPU_AB
    if (g_ab.on) return 0.0f; /* its knob owns the left output and its windows assume one eye */
#endif
    if (s3d_flat_here()) return s3d_held(pvr_s3d_filter(&g_s3d_filter, 0.0f, g_s3d_full.now)); /* Sky Chase: as with the slider down */
    if (g_cfg.top_switch > 0 || (g_cfg.stereo_force > 0 && (g_is_emu || sl > 0.1f))) {
        g_s3d_ask = g_cfg.stereo_force > 0 ? (float)g_cfg.stereo_force : PVR_S3D_S_MAX;
        if (g_cfg.top_switch > 0) return (g_renders / (u32)g_cfg.top_switch) & 1u ? s3d_full_px() : 0.0f;
        return s3d_held(s3d_full_px());
    }
    if (g_cfg.stereo) g_s3d_ask = pvr_s3d_slider_px(sl, &g_s3d_slider_on);
    /* never above the full strength in force, the one the pictures are cut for */
    return s3d_held(pvr_s3d_filter(&g_s3d_filter, g_s3d_ask, g_s3d_full.now));
}

/* The s3d: lines of the strength: one when it comes on and one when it goes, at most 40 a run (the screen's mode has
 * lines of its own: top_pic_mode); and while it is on, one whenever it has moved by S3D_LOG_STEP px since the last
 * line, at most once a second (60 fields) and 200 lines a run, so that a console log shows the slider's whole range. */
#define S3D_LOG_STEP 1.0f
static void s3d_log_state(float px) {
    static float logged_px;
    static unsigned long logged_fr, px_lines;
    int on = px > 0.0f;
    if (on && on == g_s3d_lcd) {
        float d = px - logged_px;
        if ((d >= S3D_LOG_STEP || d <= -S3D_LOG_STEP) && g_hw_frame - logged_fr >= 60 && px_lines < 200) {
            px_lines++;
            logged_px = px;
            logged_fr = g_hw_frame;
            hwlog_printf("s3d: frame %lu px %.2f slider %.2f\n", (unsigned long)g_hw_frame, (double)px,
                         (double)g_s3d_slider);
        }
        return;
    }
    if (on == g_s3d_lcd) return;
    g_s3d_lcd = on;
    if (on) {
        logged_px = px;
        logged_fr = g_hw_frame;
    }
    if (g_s3d_lines >= 40) return;
    g_s3d_lines++;
    if (on)
        hwlog_printf("s3d: frame %lu on px %.2f slider %.2f\n", (unsigned long)g_hw_frame, (double)px, (double)g_s3d_slider);
    else
        hwlog_printf("s3d: frame %lu off\n", (unsigned long)g_hw_frame);
}

/* ---- GPU vertex path: present -----------------------------------------------------------
 * Raw command writing (PVR_RAW_CMDS): the same register writes citro3d makes
 * for these state changes and for C3D_DrawElements, without its per-draw
 * walk over every state flag and uniform. citro3d's own state is re-set and
 * re-sent at the start of every frame, so it never relies on what these
 * writes left behind. */
#if PVR_RAW_CMDS
static u32 *g_cmd, *g_cmd_end;

static inline void cmd_open(void) {
    g_cmd = gpuCmdBuf + gpuCmdBufOffset;
    g_cmd_end = gpuCmdBuf + gpuCmdBufSize;
}
static inline void cmd_close(void) { gpuCmdBufOffset = (u32)(g_cmd - gpuCmdBuf); }

static inline void cmd_w(u32 reg, u32 mask, u32 val) {
    g_cmd[0] = val;
    g_cmd[1] = GPUCMD_HEADER(0, mask, reg);
    g_cmd += 2;
}

/* five consecutive registers from reg on: 6 words, no padding */
static inline void cmd_w5(u32 reg, const void *vals) {
    u32 v[5];
    memcpy(v, vals, sizeof(v));
    g_cmd[0] = v[0];
    g_cmd[1] = GPUCMD_HEADER(1, 0xF, reg) | (4u << 20);
    g_cmd[2] = v[1];
    g_cmd[3] = v[2];
    g_cmd[4] = v[3];
    g_cmd[5] = v[4];
    g_cmd += 6;
}

/* C3D_DrawElements(GPU_TRIANGLES, count, C3D_UNSIGNED_SHORT, ...), citro3d 1.7.1. All 30 words are needed: with the first
 * two, the fifth and the last two of these writes made once a list instead of in every call, a New 3DS XL drew some
 * calls wrong (docs/PERFORMANCE.md "What didn't work"). An emulator draws them right. */
static const u32 k_draw_elements[30] = {
    0x300, GPUCMD_HEADER(0, 0x2, GPUREG_PRIMITIVE_CONFIG),   /* geometry primitive */
    1,     GPUCMD_HEADER(0, 0xF, GPUREG_RESTART_PRIMITIVE),
    0,     GPUCMD_HEADER(0, 0xF, GPUREG_INDEXBUFFER_CONFIG), /* [4]: offset | u16 */
    0,     GPUCMD_HEADER(0, 0xF, GPUREG_NUMVERTICES),        /* [6]: count */
    0,     GPUCMD_HEADER(0, 0xF, GPUREG_VERTEX_OFFSET),
    0x100, GPUCMD_HEADER(0, 0x2, GPUREG_GEOSTAGE_CONFIG),
    0x100, GPUCMD_HEADER(0, 0x2, GPUREG_GEOSTAGE_CONFIG2),
    0,     GPUCMD_HEADER(0, 0x1, GPUREG_START_DRAW_FUNC0),
    1,     GPUCMD_HEADER(0, 0xF, GPUREG_DRAWELEMENTS),
    1,     GPUCMD_HEADER(0, 0x1, GPUREG_START_DRAW_FUNC0),
    0,     GPUCMD_HEADER(0, 0x2, GPUREG_GEOSTAGE_CONFIG),
    0,     GPUCMD_HEADER(0, 0x2, GPUREG_GEOSTAGE_CONFIG2),
    1,     GPUCMD_HEADER(0, 0xF, GPUREG_VTX_FUNC),            /* clear the post-vertex cache */
    0,     GPUCMD_HEADER(0, 0x8, GPUREG_PRIMITIVE_CONFIG),
    0,     GPUCMD_HEADER(0, 0x8, GPUREG_PRIMITIVE_CONFIG),
};

static inline void cmd_draw(u32 idx_off, u32 count) {
    /* word by word from the constant table: the words fold into the code (newlib's generic memcpy cost
     * ~140 ARM instructions per batch) */
    u32 *c = g_cmd;
    const u32 *k = k_draw_elements;
    c[0] = k[0];   c[1] = k[1];   c[2] = k[2];   c[3] = k[3];
    c[4] = idx_off | 0x80000000u; c[5] = k[5];
    c[6] = count;  c[7] = k[7];
    c[8] = k[8];   c[9] = k[9];   c[10] = k[10]; c[11] = k[11];
    c[12] = k[12]; c[13] = k[13]; c[14] = k[14]; c[15] = k[15];
    c[16] = k[16]; c[17] = k[17]; c[18] = k[18]; c[19] = k[19];
    c[20] = k[20]; c[21] = k[21]; c[22] = k[22]; c[23] = k[23];
    c[24] = k[24]; c[25] = k[25]; c[26] = k[26]; c[27] = k[27];
    c[28] = k[28]; c[29] = k[29];
    g_cmd = c + 30;
}

/* One vertex-shader float uniform vector, as C3D_UpdateUniforms writes it: the register in float32 mode, then the
 * four words in citro3d's memory order (w, z, y, x) and the padding to 8 bytes. 8 words. v = (x, y, z, w). */
static inline void cmd_unif(int reg, const float *v) {
    C3D_FVec f = FVec4_New(v[0], v[1], v[2], v[3]);
    u32 w[4];
    memcpy(w, &f, sizeof w);
    cmd_w(GPUREG_VSH_FLOATUNIFORM_CONFIG, 0xF, 0x80000000u | (u32)reg);
    g_cmd[0] = w[0];
    g_cmd[1] = GPUCMD_HEADER(0, 0xF, GPUREG_VSH_FLOATUNIFORM_DATA) | (3u << 20);
    g_cmd[2] = w[1];
    g_cmd[3] = w[2];
    g_cmd[4] = w[3];
    g_cmd[5] = 0;
    g_cmd += 6;
}

/* TEXUNIT0 parameters as bind_tex() sets them */
static inline u32 tex_param(const Tex *t, u32 tsp) {
    int cu = (tsp >> 16) & 1, cv = (tsp >> 15) & 1, fu = (tsp >> 18) & 1, fv = (tsp >> 17) & 1;
    GPU_TEXTURE_WRAP_PARAM ws = cu ? GPU_CLAMP_TO_EDGE : fu ? GPU_MIRRORED_REPEAT : GPU_REPEAT;
    GPU_TEXTURE_WRAP_PARAM wt = cv ? GPU_CLAMP_TO_EDGE : fv ? GPU_MIRRORED_REPEAT : GPU_REPEAT;
    GPU_TEXTURE_FILTER_PARAM flt = ((tsp >> 13) & 3) ? GPU_LINEAR : GPU_NEAREST;
    u32 p = t->tex.param & ~(GPU_TEXTURE_MAG_FILTER(GPU_LINEAR) | GPU_TEXTURE_MIN_FILTER(GPU_LINEAR) |
                             GPU_TEXTURE_MIP_FILTER(GPU_LINEAR) | GPU_TEXTURE_WRAP_S(3) | GPU_TEXTURE_WRAP_T(3));
    return p | GPU_TEXTURE_MAG_FILTER(flt) | GPU_TEXTURE_MIN_FILTER(flt) | GPU_TEXTURE_MIP_FILTER(tex_mip_filter(tsp)) |
           GPU_TEXTURE_WRAP_S(ws) | GPU_TEXTURE_WRAP_T(wt);
}

/* what C3Di_SetTex(0, ...) and the texture config update write; lod = tex_lod() (the LOD word) */
static inline void cmd_tex0(const Tex *t, u32 param, u32 lod) {
    u32 v[5] = {t->tex.border, t->tex.dim, param, lod, t->pa3};
    cmd_w5(GPUREG_TEXUNIT0_BORDER_COLOR, v);
    cmd_w(GPUREG_TEXUNIT0_TYPE, 0xF, (u32)t->tex.fmt & 0xF);
    cmd_w(GPUREG_TEXUNIT_CONFIG, 0x4, 0x10000); /* clear the texture cache */
}

/* Config colofs (docs/design/rendering.md, "The offset colour"): the part of a batch's words that depends on g_ofs_rgb.
 * At 0 they are the words of before: stage 1 adds the ramp's grey, stage 2 is the fog. At 1 stage 1 adds the blue of
 * unit 1's ramp, stage 2 the red and the green of unit 2's, stage 3 is the fog, and unit 2 is on for the batches with an
 * offset colour only. citro3d knows nothing of unit 2 and stage 3: cmd_ofs_open and cmd_ofs_close stand around every loop
 * below, and leave both as citro3d has them (off, and handing on what stage 2 made). */
#define UNITS_RGB(on) ((on) ? 7u : 3u) /* GPUREG_TEXUNIT_CONFIG's low byte: units 0 and 1, and 2 */
static C3D_TexEnv g_env_rg[2]; /* stage 2 without and with an offset colour (ofs_rgb_make) */
static inline void cmd_ofs_open(void) { /* 8 words */
    if (!g_ofs_rgb) return;
    const u32 v[5] = {g_ramp_rg.border, g_ramp_rg.dim, g_ramp_rg.param, g_ramp_rg.lodParam, osConvertVirtToPhys(g_ramp_rg.data) >> 3};
    cmd_w5(GPUREG_TEXUNIT2_BORDER_COLOR, v);
    cmd_w(GPUREG_TEXUNIT2_TYPE, 0xF, g_ramp_rg.fmt);
}
static inline void cmd_ofs(const TexEnvSet *te, u32 ofs) { /* 6 words, 14 at 1 */
    cmd_w5(GPUREG_TEXENV1_SOURCE, &te->e[1]);
    if (!g_ofs_rgb) return;
    cmd_w5(GPUREG_TEXENV2_SOURCE, &g_env_rg[ofs]);
    cmd_w(GPUREG_TEXUNIT_CONFIG, 0x1, UNITS_RGB(ofs));
}
static inline void cmd_fog(const TexEnvSet *te, u32 fog, u32 fogc) { /* 6 words */
    C3D_TexEnv e2 = te->e[2];
    if (fog) e2.color = fogc;
    cmd_w5(g_ofs_rgb ? GPUREG_TEXENV3_SOURCE : GPUREG_TEXENV2_SOURCE, &e2);
}
static inline void cmd_ofs_close(void) { /* 8 words */
    if (!g_ofs_rgb) return;
    cmd_w(GPUREG_TEXUNIT_CONFIG, 0x1, UNITS_RGB(0));
    cmd_w5(GPUREG_TEXENV3_SOURCE, &g_env_rg[0]);
}

/* config tnear: the translucent list a hair nearer than it is, by the depth map's scale and offset. The game lays pictures
 * such as Sky Deck's red arrows on a floor with a gap of a few millionths of their distance. The Dreamcast compares
 * depths as 32-bit floats and shows them whole; the vertex program here has 17 bits for a number and rounds the corners
 * of the two further apart than that: each triangle of such a picture came out before or behind the floor, another way in
 * every picture, so it flickered. Depth * (1 + 2^-14) + 4 steps of the buffer is more than those errors; at Sonic's feet
 * it is under a hundredth of a unit (docs/design/rendering.md, "Pictures on a surface"). Written once an eye, before the
 * first translucent batch; citro3d sends its own depth map again with the next depth test it is given, as it does for the
 * three registers the loops below leave changed. */
#define TNEAR_SCALE (-1.0f - 1.0f / 16384.0f)
#define TNEAR_OFFSET (4.0f / 16777216.0f)
static u32 g_tnear_scale, g_tnear_offset; /* as the chip takes them (pvr_c3d_init) */
static inline void cmd_tnear(void) { /* 4 words */
    g_cmd[0] = g_tnear_scale;
    g_cmd[1] = GPUCMD_HEADER(1, 0xF, GPUREG_DEPTHMAP_SCALE) | (1u << 20); /* and _OFFSET */
    g_cmd[2] = g_tnear_offset;
    g_cmd[3] = 0;
    g_cmd += 4;
}

static void draw_batches_raw(u32 voff, u32 ioff) {
    struct { u32 depth, alpha, blend, k0, k1, k2, tparam, tlod, base; const Tex *tex; } s;
    memset(&s, 0xFF, sizeof(s)); /* unknown: the first batch sends everything */
    u32 fogc = 0xFF000000u | g_fog_color;
    int near = !g_cfg.tnear;
    cmd_open();
    cmd_ofs_open();
    for (u32 i = 1; i < g_nbatches; i++) {
        const Batch *b = &g_batches[i];
        if (!b->count) continue;
        if (g_cmd + (cut_soft(b) ? 96 + 34 : 96) + 256 > g_cmd_end) { /* buffer full (room kept for C3D_FrameEnd) */
            for (; i < g_nbatches; i++) g_st.dropped += g_batches[i].count / 3; /* see cmdbuf_kb */
            break;
        }
        if (b->list == PVR_LIST_TRANS && !near) { cmd_tnear(); near = 1; }
        if (b->depth != s.depth) { cmd_w(GPUREG_DEPTH_COLOR_MASK, 0xF, b->depth); s.depth = b->depth; }
        if (b->alpha != s.alpha) { cmd_w(GPUREG_FRAGOP_ALPHA_TEST, 0xF, b->alpha); s.alpha = b->alpha; }
        if (b->blend != s.blend) { cmd_w(GPUREG_BLEND_FUNC, 0xF, b->blend); s.blend = b->blend; }
        u32 key = b->texenv;
        u32 k0 = key & 0x4F, k1 = (key & 0x11) == 0x11, k2 = (key >> 5) & 1;
        if (k0 != s.k0 || k1 != s.k1 || k2 != s.k2) {
            const TexEnvSet *te = texenv_get(key);
            if (k0 != s.k0) { cmd_w5(GPUREG_TEXENV0_SOURCE, &te->e[0]); s.k0 = k0; }
            if (k1 != s.k1) { cmd_ofs(te, k1); s.k1 = k1; }
            if (k2 != s.k2) { cmd_fog(te, k2, fogc); s.k2 = k2; }
        }
        if (b->tex) {
            u32 p = tex_param(b->tex, b->tsp), lod = tex_lod(b->tex, b->tsp, b->flat_lod, b->mk);
            if (b->tex != s.tex || p != s.tparam || lod != s.tlod) { cmd_tex0(b->tex, p, lod); s.tex = b->tex; s.tparam = p; s.tlod = lod; }
        }
        if (b->base != s.base) {
            cmd_w(GPUREG_ATTRIBBUFFER0_OFFSET, 0xF, voff + b->base * 3 * (u32)sizeof(PvrVert));
            s.base = b->base;
        }
        cmd_draw(ioff + b->first * 2, b->count);
        if (cut_soft(b)) { /* the soft pass: two registers and a draw, 34 words (the room test above) */
            s.depth = cut_soft_depth(b->depth);
            s.alpha = CUT_SOFT_ALPHA;
            cmd_w(GPUREG_DEPTH_COLOR_MASK, 0xF, s.depth);
            cmd_w(GPUREG_FRAGOP_ALPHA_TEST, 0xF, s.alpha);
            cmd_draw(ioff + b->first * 2, b->count);
        }
    }
    cmd_ofs_close();
    cmd_close();
}

/* stripidx (ta.h): the vertex buffer the batches read, its three registers at once (4 words). The arena's vertices are the
 * 32-byte vertex parameters as they came. The buffer starts at word 1 of the first: the 28 bytes of a PvrVert, then the
 * next one's control word, which the chip skips as a component of four padding bytes (0xC). With stripidx=2 it starts at
 * word 0 and the control word is skipped first: whatever the chip reads of a vertex is then one aligned block of 32 bytes,
 * not the ends of two. The components have to add up to the stride: the chip hangs otherwise, and no emulator shows it. */
#define SRC_CFG2(stride, comps) ((u32)(stride) << 16 | (u32)(comps) << 28)
_Static_assert(offsetof(PvrVert, u) == 12 && offsetof(PvrVert, col) == 20 && offsetof(PvrVert, ofs) == 24 && sizeof(PvrVert) == 28,
               "the four components of a vertex: 3 floats, 2 floats, 4 bytes, 4 bytes");
_Static_assert(TA_ARENA_STRIDE == sizeof(PvrVert) + 4, "the components of an arena vertex do not add up to its stride");
static inline void cmd_src(u32 off, int arena) {
    g_cmd[0] = off;
    g_cmd[1] = GPUCMD_HEADER(1, 0xF, GPUREG_ATTRIBBUFFER0_OFFSET) | (2u << 20); /* and _CONFIG1, _CONFIG2 */
    g_cmd[2] = !arena ? 0x3210u : g_arena_word0 ? 0x3210Cu : 0xC3210u;
    g_cmd[3] = arena ? SRC_CFG2(TA_ARENA_STRIDE, 5) : SRC_CFG2(sizeof(PvrVert), 4);
    g_cmd += 4;
}

/* A frame drawn by index: draw_batches_raw with two vertex buffers, the arena (aoff: where it starts) for the batches with
 * src 1. draw_batches_raw above stays what it is for every other frame. */
static __attribute__((noinline)) void draw_batches_raw_idx(u32 voff, u32 aoff, u32 ioff) {
    struct { u32 depth, alpha, blend, k0, k1, k2, tparam, tlod, base, src; const Tex *tex; } s;
    memset(&s, 0xFF, sizeof(s)); /* unknown: the first batch sends everything */
    u32 fogc = 0xFF000000u | g_fog_color;
    int near = !g_cfg.tnear;
    cmd_open();
    cmd_ofs_open();
    for (u32 i = 1; i < g_nbatches; i++) {
        const Batch *b = &g_batches[i];
        if (!b->count) continue;
        if (g_cmd + (cut_soft(b) ? 96 + 34 : 96) + 256 > g_cmd_end) { /* buffer full (room kept for C3D_FrameEnd) */
            for (; i < g_nbatches; i++) g_st.dropped += g_batches[i].count / 3; /* see cmdbuf_kb */
            break;
        }
        if (b->list == PVR_LIST_TRANS && !near) { cmd_tnear(); near = 1; }
        if (b->depth != s.depth) { cmd_w(GPUREG_DEPTH_COLOR_MASK, 0xF, b->depth); s.depth = b->depth; }
        if (b->alpha != s.alpha) { cmd_w(GPUREG_FRAGOP_ALPHA_TEST, 0xF, b->alpha); s.alpha = b->alpha; }
        if (b->blend != s.blend) { cmd_w(GPUREG_BLEND_FUNC, 0xF, b->blend); s.blend = b->blend; }
        u32 key = b->texenv;
        u32 k0 = key & 0x4F, k1 = (key & 0x11) == 0x11, k2 = (key >> 5) & 1;
        if (k0 != s.k0 || k1 != s.k1 || k2 != s.k2) {
            const TexEnvSet *te = texenv_get(key);
            if (k0 != s.k0) { cmd_w5(GPUREG_TEXENV0_SOURCE, &te->e[0]); s.k0 = k0; }
            if (k1 != s.k1) { cmd_ofs(te, k1); s.k1 = k1; }
            if (k2 != s.k2) { cmd_fog(te, k2, fogc); s.k2 = k2; }
        }
        if (b->tex) {
            u32 p = tex_param(b->tex, b->tsp), lod = tex_lod(b->tex, b->tsp, b->flat_lod, b->mk);
            if (b->tex != s.tex || p != s.tparam || lod != s.tlod) { cmd_tex0(b->tex, p, lod); s.tex = b->tex; s.tparam = p; s.tlod = lod; }
        }
        if (b->src != s.src) {
            cmd_src((b->src ? aoff : voff) + b->base * 3 * (u32)sizeof(PvrVert), b->src); /* (the arena's base is 0) */
            s.src = b->src;
            s.base = b->base;
        } else if (b->base != s.base) {
            cmd_w(GPUREG_ATTRIBBUFFER0_OFFSET, 0xF, voff + b->base * 3 * (u32)sizeof(PvrVert));
            s.base = b->base;
        }
        cmd_draw(ioff + b->first * 2, b->count);
        if (cut_soft(b)) { /* the soft pass: two registers and a draw, 34 words (the room test above) */
            s.depth = cut_soft_depth(b->depth);
            s.alpha = CUT_SOFT_ALPHA;
            cmd_w(GPUREG_DEPTH_COLOR_MASK, 0xF, s.depth);
            cmd_w(GPUREG_FRAGOP_ALPHA_TEST, 0xF, s.alpha);
            cmd_draw(ioff + b->first * 2, b->count);
        }
    }
    cmd_ofs_close();
    cmd_close();
}

/* Stereo 3D: a pair build drawn with one eye (the slider went down between its post and its present, a pair refused by
 * the guard or the command list's room, the redraw at an unpair): draw_batches_raw with the cut's pieces left out, so
 * the cut triangles are drawn whole from the parents' batches (S3DV_PARENTS). Those of the translucent list and of
 * every batch cut in place are drawn in their place; those of an opaque or punch-through batch that tests depth
 * greater or greater-equal and writes it are drawn after the rest of their batch (s3d_cutloop.h), so only where two
 * such triangles meet at an equal depth can this picture differ from the 2D one. Used only when the applied build has
 * such batches (g_s3d_nsplit); every other frame is drawn by draw_batches_raw itself. */
static void draw_batches_raw_parents(u32 voff, u32 ioff) {
    struct { u32 depth, alpha, blend, k0, k1, k2, tparam, tlod, base; const Tex *tex; } s;
    memset(&s, 0xFF, sizeof(s)); /* unknown: the first batch sends everything */
    u32 fogc = 0xFF000000u | g_fog_color;
    int near = !g_cfg.tnear;
    cmd_open();
    cmd_ofs_open();
    for (u32 i = 1; i < g_nbatches; i++) {
        const Batch *b = &g_batches[i];
        if (!b->count || b->s3dv == S3DV_PIECES) continue;
        if (g_cmd + (cut_soft(b) ? 96 + 34 : 96) + 256 > g_cmd_end) { /* buffer full (room kept for C3D_FrameEnd) */
            for (; i < g_nbatches; i++)
                if (g_batches[i].s3dv != S3DV_PIECES) g_st.dropped += g_batches[i].count / 3;
            break;
        }
        if (b->list == PVR_LIST_TRANS && !near) { cmd_tnear(); near = 1; }
        if (b->depth != s.depth) { cmd_w(GPUREG_DEPTH_COLOR_MASK, 0xF, b->depth); s.depth = b->depth; }
        if (b->alpha != s.alpha) { cmd_w(GPUREG_FRAGOP_ALPHA_TEST, 0xF, b->alpha); s.alpha = b->alpha; }
        if (b->blend != s.blend) { cmd_w(GPUREG_BLEND_FUNC, 0xF, b->blend); s.blend = b->blend; }
        u32 key = b->texenv;
        u32 k0 = key & 0x4F, k1 = (key & 0x11) == 0x11, k2 = (key >> 5) & 1;
        if (k0 != s.k0 || k1 != s.k1 || k2 != s.k2) {
            const TexEnvSet *te = texenv_get(key);
            if (k0 != s.k0) { cmd_w5(GPUREG_TEXENV0_SOURCE, &te->e[0]); s.k0 = k0; }
            if (k1 != s.k1) { cmd_ofs(te, k1); s.k1 = k1; }
            if (k2 != s.k2) { cmd_fog(te, k2, fogc); s.k2 = k2; }
        }
        if (b->tex) {
            u32 p = tex_param(b->tex, b->tsp), lod = tex_lod(b->tex, b->tsp, b->flat_lod, b->mk);
            if (b->tex != s.tex || p != s.tparam || lod != s.tlod) { cmd_tex0(b->tex, p, lod); s.tex = b->tex; s.tparam = p; s.tlod = lod; }
        }
        if (b->base != s.base) {
            cmd_w(GPUREG_ATTRIBBUFFER0_OFFSET, 0xF, voff + b->base * 3 * (u32)sizeof(PvrVert));
            s.base = b->base;
        }
        cmd_draw(ioff + b->first * 2, b->count);
        if (cut_soft(b)) { /* the soft pass: two registers and a draw, 34 words (the room test above) */
            s.depth = cut_soft_depth(b->depth);
            s.alpha = CUT_SOFT_ALPHA;
            cmd_w(GPUREG_DEPTH_COLOR_MASK, 0xF, s.depth);
            cmd_w(GPUREG_FRAGOP_ALPHA_TEST, 0xF, s.alpha);
            cmd_draw(ioff + b->first * 2, b->count);
        }
    }
    cmd_ofs_close();
    cmd_close();
}

/* Stereo 3D: the picture's placement (the program's xform and kpos) with its width times wide about the picture's middle
 * (screen column 200, where the shader's ndc_y is 0): a layer of the menus reaches the picture's sides in both eyes
 * (core/video/pvr_s3d.h pvr_s3d_wide). wide 1 is the placement itself, to the bit. 16 words. */
static void cmd_place_wide(float wide) {
    const float x[4] = {g_xform[0] * wide, g_xform[1], g_xform[2], g_xform[3]};
    const float k[4] = {1.0f, (1.0f - (float)g_top_x0 / 200.0f) * wide, 1e-6f, 1.0f / 765.0f};
    cmd_unif(g_unif_xform, x);
    cmd_unif(g_unif_kpos, k);
}

/* Stereo 3D: draw_batches_raw for an eye of a pair (g_s3d_eye -1 the left eye, +1 the right eye's own loop); draw_batches_raw
 * above stays main's, word for word, for every frame with one eye. Per batch as there, plus: the class's vector
 * (g_s3d_vec, the same for both eyes: the eye's sign is the uniform `eye`, set by citro3d in the eye's preamble)
 * whenever a batch's class differs from the last one written (unknown at the start), 104 words of room a batch and 8
 * for the closing zeros; the left eye up to g_s3d_left_lim (its share), the right eye's loop up to the batch index
 * where the left one stopped; then the GPU's `stereo` back to citro3d's zero, also after a stop. In a picture of the
 * menus the placement too (cmd_place_wide), where a class is as wide as another number than the last one, and back at
 * the end: 16 words more in a batch, which its 104 hold (a batch's most is 102, 94 without g_ofs_rgb), and 16 at the end.
 * The offset colour's state is put back there too (cmd_ofs_close, 8 words). The words depend on
 * nothing the eye changes (the batches, the textures, voff and ioff, the vectors), so the right eye's are the left
 * eye's: g_s3e.s0..s1 records them for the copy (s3d_copy_left) and the compare (stereo_list 2). */
static void draw_batches_raw_s3d(u32 voff, u32 ioff, u32 svoff) {
    struct { u32 depth, alpha, blend, k0, k1, k2, tparam, tlod, base; const Tex *tex; } s;
    memset(&s, 0xFF, sizeof(s)); /* unknown: the first batch sends everything */
    u32 fogc = 0xFF000000u | g_fog_color;
    int near = !g_cfg.tnear;
    cmd_open();
    u32 *const s0 = g_cmd;
    cmd_ofs_open();
    const int eye = g_s3d_eye;
    u32 *const lim = eye < 0 ? g_s3d_left_lim : g_cmd_end - 256 - 8;
    const u32 room_end = (g_s3d_menus_job ? 8 + 16 : 8) + (g_ofs_rgb ? 8 : 0); /* cmd_ofs_close */
    float wide = 0.0f; /* the vector's fourth number of the last class: 0 in every picture that is not of the menus */
    u32 cls = 0xFFFFFFFFu, i;
    for (i = 1; i < g_nbatches; i++) {
        const Batch *b = &g_batches[i];
        if (!b->count) continue;
        if (b->s3dv == S3DV_PARENTS) continue; /* the cut's triangles whole: their pieces are drawn instead */
        if (i >= g_s3d_stop) break; /* the right eye's loop: where the left one stopped */
        if (g_cmd + (cut_soft(b) ? 104 + 34 : 104) + room_end > lim) { /* the eye's share is full */
            if (eye < 0) {
                g_s3d_stop = i;
                for (u32 k = i; k < g_nbatches; k++) g_st.dropped += g_batches[k].count / 3; /* one eye counts */
            }
            break;
        }
        if (b->s3d != cls) {
            cls = b->s3d;
            const float *const vec = g_s3d_vec[cls < PVR_S3D_NCLASS ? cls : PVR_S3D_SCREEN];
            cmd_unif(g_unif_stereo, vec);
            if (UNLIKELY(vec[3] != wide)) {
                wide = vec[3];
                cmd_place_wide(pvr_s3d_wide(vec, (float)g_top_w));
            }
        }
        if (b->list == PVR_LIST_TRANS && !near) { cmd_tnear(); near = 1; }
        if (b->depth != s.depth) { cmd_w(GPUREG_DEPTH_COLOR_MASK, 0xF, b->depth); s.depth = b->depth; }
        if (b->alpha != s.alpha) { cmd_w(GPUREG_FRAGOP_ALPHA_TEST, 0xF, b->alpha); s.alpha = b->alpha; }
        if (b->blend != s.blend) { cmd_w(GPUREG_BLEND_FUNC, 0xF, b->blend); s.blend = b->blend; }
        u32 key = b->texenv;
        u32 k0 = key & 0x4F, k1 = (key & 0x11) == 0x11, k2 = (key >> 5) & 1;
        if (k0 != s.k0 || k1 != s.k1 || k2 != s.k2) {
            const TexEnvSet *te = texenv_get(key);
            if (k0 != s.k0) { cmd_w5(GPUREG_TEXENV0_SOURCE, &te->e[0]); s.k0 = k0; }
            if (k1 != s.k1) { cmd_ofs(te, k1); s.k1 = k1; }
            if (k2 != s.k2) { cmd_fog(te, k2, fogc); s.k2 = k2; }
        }
        if (b->tex) {
            u32 p = tex_param(b->tex, b->tsp), lod = tex_lod(b->tex, b->tsp, b->flat_lod, b->mk);
            if (b->tex != s.tex || p != s.tparam || lod != s.tlod) { cmd_tex0(b->tex, p, lod); s.tex = b->tex; s.tparam = p; s.tlod = lod; }
        }
        { /* the attribute offset itself is compared: a batch of the cut's pieces reads the split buffer (svoff) */
            const u32 off = (b->s3dv == S3DV_PIECES ? svoff : voff) + b->base * 3 * (u32)sizeof(PvrVert);
            if (off != s.base) {
                cmd_w(GPUREG_ATTRIBBUFFER0_OFFSET, 0xF, off);
                s.base = off;
            }
        }
        cmd_draw(ioff + b->first * 2, b->count);
        if (cut_soft(b)) { /* the soft pass: two registers and a draw, 34 words (the room test above) */
            s.depth = cut_soft_depth(b->depth);
            s.alpha = CUT_SOFT_ALPHA;
            cmd_w(GPUREG_DEPTH_COLOR_MASK, 0xF, s.depth);
            cmd_w(GPUREG_FRAGOP_ALPHA_TEST, 0xF, s.alpha);
            cmd_draw(ioff + b->first * 2, b->count);
        }
    }
    {
        static const float zero[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        cmd_unif(g_unif_stereo, zero); /* citro3d's copy is zero: every citro3d draw after this one is unshifted */
        if (wide != 0.0f) cmd_place_wide(1.0f); /* and the placement citro3d has */
    }
    cmd_ofs_close(); /* a part of the words the right eye copies */
    if (eye < 0) { /* S: what the right eye copies (or compares with) */
        g_s3e.s0 = s0;
        g_s3e.s1 = g_cmd;
    } else if (g_s3e.list == 2) { /* the check: the right eye's own loop against the left eye's words */
        u32 n = (u32)(g_s3e.s1 - g_s3e.s0);
        g_s3e.cmp_pairs++;
        if ((u32)(g_cmd - s0) != n || memcmp(s0, g_s3e.s0, n * sizeof(u32))) {
            if (!g_s3e.cmp_bad++) {
                u32 m = (u32)(g_cmd - s0) < n ? (u32)(g_cmd - s0) : n, k = 0;
                while (k < m && s0[k] == g_s3e.s0[k]) k++;
                hwlog_printf("s3d: frame %lu cmp: the right eye's own words differ from the left eye's: %lu against %lu "
                             "words, first difference at word %lu\n",
                             (unsigned long)g_hw_frame, (unsigned long)(g_cmd - s0), (unsigned long)n, (unsigned long)k);
            }
        }
    }
    cmd_close();
}

/* Stereo 3D, stereo_list 1: the right eye's batch words as a copy of the left eye's (g_s3e.s0..s1), after the right
 * eye's preamble (draw_frame_gpu: its target, scissor, uniform `eye` and background quad through citro3d). The copy
 * always fits (s3d_pair.h); a copy that would not (a preamble past S3D_PRE_WORDS, never seen) is left out, counted
 * and logged once, and the right eye shows its background alone. */
static void s3d_copy_left(void) {
    if (!g_s3d_armed) return;
    S3X_ADD(copy);
    cmd_open();
    u32 n = (u32)(g_s3e.s1 - g_s3e.s0);
    if (!g_s3e.s0 || !s3d_copy_fits((u32)(g_cmd_end - g_cmd), n, g_s3e.keep)) {
        if (!g_s3e.copy_short++)
            hwlog_printf("s3d: frame %lu the right eye's copy (%lu words) does not fit: drawn without it\n",
                         (unsigned long)g_hw_frame, (unsigned long)n);
        cmd_close();
        return;
    }
    memcpy(g_cmd, g_s3e.s0, n * sizeof(u32));
    g_cmd += n;
    cmd_close();
}

#if PVR_GPU_AB
/* draw_batches_raw with the frame's knob (g_ab.knob, never AB_BASE or one handled elsewhere: ssaa_off, bottom_off,
 * the clears, empty). A copy, so the loop above is the same code with and without the table. */
static void draw_batches_raw_ab(u32 voff, u32 ioff) {
    const int knob = g_ab.knob;
    struct { u32 depth, alpha, blend, k0, k1, k2, tparam, tlod, base; const Tex *tex; } s;
    memset(&s, 0xFF, sizeof(s));
    u32 key_and = ~0u;
    if (knob == AB_FOG_OFF) key_and = ~(1u << 5);
    else if (knob == AB_OFS_OFF) key_and = ~(1u << 4);
    else if (knob == AB_RAMP_OFF) key_and = ~((1u << 4) | (1u << 5));
    u32 fogc = 0xFF000000u | g_fog_color, nth = 0;
    int near = !g_cfg.tnear;
    cmd_open();
    cmd_ofs_open();
    if (knob == AB_RAMP_OFF) cmd_w(GPUREG_TEXUNIT_CONFIG, 0x1, 0x1); /* low byte: only texture unit 0 enabled */
    for (u32 i = 1; i < g_nbatches; i++) {
        const Batch *b = &g_batches[i];
        if (!b->count) continue;
        if (knob == AB_OPAQUE_ONLY && b->list == PVR_LIST_TRANS) continue;
        if (knob == AB_TRANS_ONLY && b->list != PVR_LIST_TRANS) continue;
        if (knob == AB_NTH2 && (++nth & 1)) continue;
        if (g_cmd + (cut_soft(b) ? 96 + 34 : 96) + 256 > g_cmd_end) break;
        if (knob == AB_RESTATE) s.depth = s.alpha = s.blend = s.k0 = s.k1 = s.k2 = ~0u;
        if (knob == AB_RETEX) { s.tex = NULL; s.tparam = s.tlod = ~0u; }
        if (b->list == PVR_LIST_TRANS && !near) { cmd_tnear(); near = 1; }
        if (b->depth != s.depth) { cmd_w(GPUREG_DEPTH_COLOR_MASK, 0xF, b->depth); s.depth = b->depth; }
        if (b->alpha != s.alpha) { cmd_w(GPUREG_FRAGOP_ALPHA_TEST, 0xF, b->alpha); s.alpha = b->alpha; }
        if (b->blend != s.blend) { cmd_w(GPUREG_BLEND_FUNC, 0xF, b->blend); s.blend = b->blend; }
        u32 key = b->texenv & key_and;
        u32 k0 = key & 0x4F, k1 = (key & 0x11) == 0x11, k2 = (key >> 5) & 1;
        if (k0 != s.k0 || k1 != s.k1 || k2 != s.k2) {
            const TexEnvSet *te = texenv_get(key);
            if (k0 != s.k0) { cmd_w5(GPUREG_TEXENV0_SOURCE, &te->e[0]); s.k0 = k0; }
            if (k1 != s.k1) {
                cmd_ofs(te, k1);
                if (g_ofs_rgb && knob == AB_RAMP_OFF) cmd_w(GPUREG_TEXUNIT_CONFIG, 0x1, 0x1); /* cmd_ofs has turned unit 1 on */
                s.k1 = k1;
            }
            if (k2 != s.k2) { cmd_fog(te, k2, fogc); s.k2 = k2; }
        }
        if (b->tex) {
            Tex *tx = knob == AB_TEX8 ? &g_ab_t8 : b->tex;
            u32 tsp = knob == AB_NEAREST ? b->tsp & ~(3u << 13) : b->tsp;
            u32 p = tex_param(tx, tsp);
            u32 lod = knob == AB_NOMIP ? 0 : tex_lod(tx, tsp, b->flat_lod, b->mk); /* nomip: maxLevel 0 */
            if (tx != s.tex || p != s.tparam || lod != s.tlod) {
                u32 v[5] = {tx->tex.border, tx->tex.dim, p, lod, tx->pa3};
                cmd_w5(GPUREG_TEXUNIT0_BORDER_COLOR, v);
                cmd_w(GPUREG_TEXUNIT0_TYPE, 0xF, (u32)tx->tex.fmt & 0xF);
                if (knob != AB_NOCACHECLR) cmd_w(GPUREG_TEXUNIT_CONFIG, 0x4, 0x10000); /* as cmd_tex0 */
                s.tex = tx;
                s.tparam = p;
                s.tlod = lod;
            }
        }
        if (b->base != s.base) {
            cmd_w(GPUREG_ATTRIBBUFFER0_OFFSET, 0xF, voff + b->base * 3 * (u32)sizeof(PvrVert));
            s.base = b->base;
        }
        cmd_draw(ioff + b->first * 2, b->count);
        if (cut_soft(b)) { /* as draw_batches_raw */
            s.depth = cut_soft_depth(b->depth);
            s.alpha = CUT_SOFT_ALPHA;
            cmd_w(GPUREG_DEPTH_COLOR_MASK, 0xF, s.depth);
            cmd_w(GPUREG_FRAGOP_ALPHA_TEST, 0xF, s.alpha);
            cmd_draw(ioff + b->first * 2, b->count);
        }
    }
    cmd_ofs_close();
    cmd_close();
}
#endif /* PVR_GPU_AB */
#else
/* the same through citro3d */
static void draw_batches_c3d(GpuBufs *gb) {
    struct { u32 depth, alpha, blend, key, tparam, base; const Tex *tex; } s;
    memset(&s, 0xFF, sizeof(s));
    C3D_BufInfo bi;
    int near = !g_cfg.tnear;
    for (u32 i = 1; i < g_nbatches; i++) {
        const Batch *b = &g_batches[i];
        if (!b->count) continue;
        if (b->list == PVR_LIST_TRANS && !near) { C3D_DepthMap(true, TNEAR_SCALE, TNEAR_OFFSET); near = 1; }
        if (b->depth != s.depth) {
            C3D_DepthTest(true, (GPU_TESTFUNC)((b->depth >> 4) & 7), (GPU_WRITEMASK)((b->depth >> 8) & 0x1F));
            s.depth = b->depth;
        }
        if (b->alpha != s.alpha) {
            C3D_AlphaTest(b->alpha & 1, (GPU_TESTFUNC)((b->alpha >> 4) & 7), (int)((b->alpha >> 8) & 0xFF));
            s.alpha = b->alpha;
        }
        if (b->blend != s.blend) {
            GPU_BLENDFACTOR sf = (GPU_BLENDFACTOR)((b->blend >> 16) & 0xF), df = (GPU_BLENDFACTOR)((b->blend >> 20) & 0xF);
            C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, sf, df, sf, df);
            s.blend = b->blend;
        }
        if (b->texenv != s.key) { texenv_c3d(b->texenv); s.key = b->texenv; }
        if (b->tex) {
            u32 params = tex_bind_key(b);
            if (b->tex != s.tex || params != s.tparam) { bind_tex(b); s.tex = b->tex; s.tparam = params; }
        }
        if (b->base != s.base) {
            BufInfo_Init(&bi);
            BufInfo_Add(&bi, g_frame_verts + b->base * 3, sizeof(PvrVert), 4, 0x3210);
            C3D_SetBufInfo(&bi);
            s.base = b->base;
        }
        C3D_DrawElements(GPU_TRIANGLES, (int)b->count, C3D_UNSIGNED_SHORT, gb->idx + b->first);
        if (cut_soft(b)) { /* as draw_batches_raw */
            s.depth = cut_soft_depth(b->depth);
            s.alpha = CUT_SOFT_ALPHA;
            C3D_DepthTest(true, (GPU_TESTFUNC)((s.depth >> 4) & 7), (GPU_WRITEMASK)((s.depth >> 8) & 0x1F));
            C3D_AlphaTest(true, GPU_LESS, 0x80);
            C3D_DrawElements(GPU_TRIANGLES, (int)b->count, C3D_UNSIGNED_SHORT, gb->idx + b->first);
        }
    }
    C3D_DepthMap(true, -1.0f, 0.0f);
}
#endif

#if HWTEST
/* the early depth probe (earlydepth.h, below): its pictures are drawn by draw_frame_gpu with a list of its own */
static int g_ed_on;
static void ed_list(u32 voff, u32 ioff);
#endif

static void draw_frame_gpu(void) {
    GpuBufs *gb = g_gb[g_build];
    gpu_uniforms_upload();
    C3D_BufInfo *bi = C3D_GetBufInfo();
    BufInfo_Init(bi);
    BufInfo_Add(bi, gb->bg, sizeof(PvrVert), 4, 0x3210);
    u32 base_pa = bi->base_paddr;
    if (g_ramp_ok) {
        C3D_TexBind(1, g_ofs_rgb ? &g_ramp_b : &g_ramp);
        C3D_TexBind(0, &g_ramp); /* keeps unit 0 enabled; batches bind their own textures */
    } else if (g_fbtex_ok) {
        C3D_TexBind(0, &g_fbtex); /* no ramp (texenv_key() leaves offset and fog off): any valid texture */
    }
    C3D_FogGasMode(GPU_NO_FOG, GPU_PLAIN_DENSITY, false); /* fog is done per vertex (TexEnv stage 2) */
    /* Background quad (batch 0) through citro3d: this sends all of citro3d's
     * pending state and marks the frame as drawn to. */
    C3D_DepthTest(true, GPU_ALWAYS, GPU_WRITE_ALL);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
    texenv_c3d(g_batches[0].texenv);
    C3D_DrawArrays(GPU_TRIANGLES, 0, 6);
    if (g_nbatches <= 1) return;
#if PVR_RAW_CMDS
#if HWTEST
    if (UNLIKELY(g_ed_on)) {
        ed_list(osConvertVirtToPhys(g_frame_verts) - base_pa, osConvertVirtToPhys(gb->idx) - base_pa);
        return;
    }
#endif
#if PVR_GPU_AB
    if (g_ab.knob == AB_EMPTY) return; /* the background quad alone */
    if (g_ab.knob != AB_BASE && g_ab.knob != AB_SSAA_OFF && g_ab.knob != AB_BOTTOM_OFF && g_ab.knob != AB_CLEAR_ALL &&
        g_ab.knob != AB_CLEAR_NONE) {
        draw_batches_raw_ab(osConvertVirtToPhys(g_frame_verts) - base_pa, osConvertVirtToPhys(gb->idx) - base_pa);
        return;
    }
#endif
    if (UNLIKELY(g_s3d_eye)) { /* an eye of a 3D pair (never with a knob: s3d_sample is 0 during an A/B run) */
        if (g_s3d_eye == S3D_EYE_COPY) s3d_copy_left();
        else
            draw_batches_raw_s3d(osConvertVirtToPhys(g_frame_verts) - base_pa, osConvertVirtToPhys(gb->idx) - base_pa,
                                 g_s3d_nsplit ? osConvertVirtToPhys(S3D_SPLITV(gb)) - base_pa : 0u);
        return;
    }
    if (UNLIKELY(g_s3d_nsplit)) { /* a pair build drawn with one eye: the cut triangles whole */
        draw_batches_raw_parents(osConvertVirtToPhys(g_frame_verts) - base_pa, osConvertVirtToPhys(gb->idx) - base_pa);
        return;
    }
    if (g_frame_strips) { /* stripidx: a frame built by index */
        draw_batches_raw_idx(osConvertVirtToPhys(g_frame_verts) - base_pa,
                             osConvertVirtToPhys(g_frame_strips + !g_arena_word0) - base_pa, osConvertVirtToPhys(gb->idx) - base_pa);
        return;
    }
    draw_batches_raw(osConvertVirtToPhys(g_frame_verts) - base_pa, osConvertVirtToPhys(gb->idx) - base_pa);
#else
    (void)base_pa;
    draw_batches_c3d(gb);
#endif
}

/* draw_frame_gpu for a picture with one eye: with g_ofs_rgb by its own program (a pair's: s3d_draw_pair), then the 2D
 * program again for everything after it. */
static void draw_frame_flat(void) {
    if (g_ofs_rgb) C3D_BindProgram(&g_prog_rgb[0]);
    draw_frame_gpu();
    if (g_ofs_rgb) C3D_BindProgram(&g_prog);
}

/* Bottom pass (bottom_c3d_draw callback): the HUD batches of g_hud_draw
 * through citro3d with the PVR program (still bound: the text pass comes
 * after), the bottom screen's mapping (kpos.y 1, xform.x -2 / W: no side
 * bars whatever the top picture's aspect, 320 pixels wide) and the depth test off (translucent, already in draw order). The
 * fog uniforms are those of the frame the HUD came from. The top pass's kpos
 * and xform are put back as they were, so its uniform cache (g_xform_set)
 * stays true and the next citro3d draw re-sends them.
 * A boss name (g_hud_name) is drawn by bottom_c3d_label() after the HUD
 * batches, and in a picture with fades bottom_c3d_over() draws the place's
 * name, the status line and the fps text there too, before the fade batches;
 * the PVR program, layout and state are bound again for the fades. */
static void hud_pass_state(const PvrVert *v) {
    C3D_BufInfo *bi = C3D_GetBufInfo();
    BufInfo_Init(bi);
    BufInfo_Add(bi, v, sizeof(PvrVert), 4, 0x3210);
    if (g_ramp_ok) {
        C3D_TexBind(1, &g_ramp);
        C3D_TexBind(0, &g_ramp); /* keeps unit 0 enabled for untextured batches */
    } else if (g_fbtex_ok) {
        C3D_TexBind(0, &g_fbtex);
    }
    C3D_FogGasMode(GPU_NO_FOG, GPU_PLAIN_DENSITY, false);
    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
}

/* nguard: the first batches (the menu picture's, g_hud_under_nb) are drawn only while their texture slot still holds
 * that texture: a bottom-only redraw can come after the cache gave the slot to another one. The slot's key is the
 * batch's TCW or, for a text window's picture, the TCW with TCW_TEXT (rj_get_tex_timed); bit 24 belongs to the
 * palette selector of a paletted texture, so it is compared whole, never masked. */
static void hud_pass_batches(const Batch *bs, u32 i0, u32 i1, u32 nguard) {
    u32 blend = ~0u, key = ~0u, tparam = ~0u;
    const Tex *tex = NULL;
    for (u32 i = i0; i < i1; i++) {
        const Batch *b = &bs[i];
        if (!b->count) continue;
        if (UNLIKELY(i < nguard) && b->tex &&
            (!b->tex->valid || (b->tex->tcw != b->tcw && b->tex->tcw != (b->tcw | TCW_TEXT)) ||
             b->tex->tsp_size != (b->tsp & 0x3Fu)))
            continue;
        if (b->blend != blend) {
            GPU_BLENDFACTOR sf = (GPU_BLENDFACTOR)((b->blend >> 16) & 0xF), df = (GPU_BLENDFACTOR)((b->blend >> 20) & 0xF);
            C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, sf, df, sf, df);
            blend = b->blend;
        }
        if (b->texenv != key) { texenv_c3d(b->texenv); key = b->texenv; }
        if (b->tex && (b->tex != tex || tex_bind_key(b) != tparam)) {
            bind_tex(b);
            tex = b->tex;
            tparam = tex_bind_key(b);
        }
        C3D_DrawArrays(GPU_TRIANGLES, (int)b->first, (int)b->count);
    }
}

static void draw_hud(void) {
    int s = g_hud_draw;
    const PvrVert *v = g_hudv[s];
    const Batch *bs = g_hudb[s];
    const C3D_FVec kp = C3D_FVUnif[GPU_VERTEX_SHADER][g_unif_kpos], xf = C3D_FVUnif[GPU_VERTEX_SHADER][g_unif_xform];
    const u32 nb = g_hud_nb[s], split = g_hud_fade_b[s] < nb ? g_hud_fade_b[s] : nb;
    if (bottom_c3d_under_drawn()) { /* the picture or the progress bar went first, with the text program */
        C3D_BindProgram(&g_prog);
        C3D_SetAttrInfo(&g_bottom_ai);
    }
    C3D_FVUnifSet(GPU_VERTEX_SHADER, g_unif_kpos, kp.x, 1.0f, kp.z, kp.w);
    C3D_FVUnifSet(GPU_VERTEX_SHADER, g_unif_xform, -2.0f / (float)g_hud_w[s], -2.0f / (float)g_hud_h[s], xf.z, xf.w);
    hud_pass_state(v);
    hud_pass_batches(bs, 0, split, g_hud_under_nb[s]);
    if (g_hud_name[s]) bottom_c3d_label(g_hud_name[s], g_hud_name_x[s], g_hud_name_y[s], g_hud_name_s[s]);
    if (split < nb) {
        bottom_c3d_over();
        C3D_BindProgram(&g_prog);
        C3D_SetAttrInfo(&g_bottom_ai);
        C3D_FVUnifSet(GPU_VERTEX_SHADER, g_unif_kpos, kp.x, 1.0f, kp.z, kp.w);
        C3D_FVUnifSet(GPU_VERTEX_SHADER, g_unif_xform, -2.0f / (float)g_hud_w[s], -2.0f / (float)g_hud_h[s], xf.z, xf.w);
        hud_pass_state(v);
        hud_pass_batches(bs, split, nb, g_hud_under_nb[s]);
    }
    *C3D_FVUnifWritePtr(GPU_VERTEX_SHADER, g_unif_kpos, 1) = kp;
    *C3D_FVUnifWritePtr(GPU_VERTEX_SHADER, g_unif_xform, 1) = xf;
}

/* ---- framebuffer fallback (GPU vertex path) ---------------------------------------- */

static void draw_framebuffer(void) {
    int w = 0, h = 0;
    if (g_rj_open) { /* present_inner joins first; this is the guard */
        rj_viol("draw_framebuffer with a job open");
        rj_join();
    }
    if (!fbtex_fill(&w, &h)) return;

    GpuBufs *gb = g_gb[g_build];
    g_frame_w = 640; g_frame_h = 480;
    g_zmin = 0.0f; g_zscale = 0.5f;
    static const float qx[6] = {0, 1, 0, 0, 1, 1}, qy[6] = {0, 0, 1, 1, 0, 1};
    for (int k = 0; k < 6; k++) {
        PvrVert *o = &gb->bg[k];
        o->x = qx[k] * 640.0f;
        o->y = qy[k] * 480.0f;
        o->z = 1.0f;
        o->u = qx[k] * (float)w / 1024.0f;
        o->v = qy[k] * (float)h / 512.0f;
        o->col = 0xFFFFFFFFu;
        o->ofs = 0;
    }
    c3d_flush(gb->bg, sizeof(gb->bg));
    g_xform[0] = -((float)g_top_w / 200.0f) / 640.0f;
    g_xform[1] = -2.0f / 480.0f;
    g_xform[2] = g_zscale;
    g_xform[3] = -g_zmin;
    gpu_uniforms_upload();
    C3D_BufInfo *bi = C3D_GetBufInfo();
    BufInfo_Init(bi);
    BufInfo_Add(bi, gb->bg, sizeof(PvrVert), 4, 0x3210);
    C3D_FogGasMode(GPU_NO_FOG, GPU_PLAIN_DENSITY, false);
    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
    texenv_c3d(0x41); /* textured decal, texture alpha */
    C3D_TexSetFilter(&g_fbtex, GPU_LINEAR, GPU_LINEAR);
    C3D_TexSetWrap(&g_fbtex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    C3D_TexBind(0, &g_fbtex);
    C3D_DrawArrays(GPU_TRIANGLES, 0, 6);
}


/* ---- public API -------------------------------------------------------------------- */

u32 g_c3d_cmdbuf_bytes, g_c3d_fbtex_bytes, g_c3d_vbo_bytes;

/* the GPU wait (see gpu_frame_begin) */
#define GPU_WAIT_LOG_MS 1000u
#define GPU_WAIT_KICK_MS 2000u
#define GPU_WAIT_STEP_MS 100u /* the most that one pause between two wakes counts (gpu_waited_ms) */
static void gpu_queue_find(void);
static gxCmdQueue_s *g_c3dq;     /* citro3d's GX queue, NULL if not found */
static u32 *g_gpu_kick_buf;      /* 128 bytes of VRAM for the recovery's memory fill */

/* Cache flush method (config flush, c3d_flush.h). flush=1 asks for svcFlushProcessDataCache: one call on a linear
 * buffer decides (a failure keeps the GSP IPC and says why in the log). The call is also timed against the IPC on
 * the same dirty range (the hardware test with flush=1 or probe=1: the numbers the console run is for), 4
 * rounds of 4 KB and of 256 KB each, the shortest of the rounds. Before any frame is drawn; lin is a linear buffer of at
 * least 256 KB (the index buffer), overwritten here. Azahar treats the
 * SVC as a no-op: its timings say nothing, and only the console's boot.txt does. */
static void flush_probe(void *lin, u32 size) {
    g_c3d_flush_svc = 0;
    const char *why = "flush=0";
    Result rc = 0;
    if (size > (256u << 10)) size = 256u << 10;
    if (g_cfg.flush) {
        memset(lin, 0xA5, 4096);
        rc = svcFlushProcessDataCache(CUR_PROCESS_HANDLE, (u32)lin, 4096);
        if (R_SUCCEEDED(rc)) {
            g_c3d_flush_svc = 1;
            why = "svc";
        } else why = "SVC failed: the GSP IPC stays";
    }
#if HWTEST
    if (g_cfg.flush || g_cfg.probe) { /* the timing runs the SVC even with flush=0: only when asked for */
        static const u32 k_sz[2] = {4096u, 256u << 10};
        u32 best_svc[2] = {0xFFFFFFFFu, 0xFFFFFFFFu}, best_ipc[2] = {0xFFFFFFFFu, 0xFFFFFFFFu};
        for (int s = 0; s < 2; s++) {
            u32 n = k_sz[s] <= size ? k_sz[s] : size;
            for (int round = 0; round < 4; round++) {
                memset(lin, 0x5A + round, n); /* dirty lines to write back */
                u64 t0 = svcGetSystemTick();
                GSPGPU_FlushDataCache(lin, n);
                u32 ti = (u32)(svcGetSystemTick() - t0);
                memset(lin, 0xA5 + round, n);
                t0 = svcGetSystemTick();
                Result r2 = svcFlushProcessDataCache(CUR_PROCESS_HANDLE, (u32)lin, n);
                u32 ts = (u32)(svcGetSystemTick() - t0);
                if (R_FAILED(r2)) ts = 0xFFFFFFFFu;
                if (ti < best_ipc[s]) best_ipc[s] = ti;
                if (ts < best_svc[s]) best_svc[s] = ts;
            }
        }
        double us = (double)TICKS_PER_MS / 1000.0;
        dc_log("c3d: flush probe: method %s (config flush %d, svc rc %08lX; %s); 4K svc %.1f us ipc %.1f us; 256K svc %.1f us ipc %.1f us\n",
               g_c3d_flush_svc ? "svc" : "ipc", g_cfg.flush, (unsigned long)rc, why,
               best_svc[0] == 0xFFFFFFFFu ? -1.0 : (double)best_svc[0] / us, (double)best_ipc[0] / us,
               best_svc[1] == 0xFFFFFFFFu ? -1.0 : (double)best_svc[1] / us, (double)best_ipc[1] / us);
    } else
#endif
    dc_log("c3d: flush method %s (config flush %d, svc rc %08lX; %s)\n", g_c3d_flush_svc ? "svc" : "ipc", g_cfg.flush,
           (unsigned long)rc, why);
}

/* The top framebuffer gfxGetFramebuffer gives now goes black, all the bytes libctru gave it (240 x 800 x bytes per
 * pixel whatever the mode: gfxSetScreenFormat). Black is right in every mode of the screen. A buffer in video memory
 * (fbvram.c) is for the chip alone to write: in an open frame (in_frame) it fills it first thing in the frame's queue,
 * and at the start, before the first picture, such a buffer still is black as it was made. */
static void top_fb_black(int in_frame) {
    const u32 bytes = 240u * 800u * gspGetBytesPerPixel(gfxGetScreenFormat(GFX_TOP));
    u8 *fb = gfxGetFramebuffer(GFX_TOP, GFX_LEFT, NULL, NULL);
    if (fbvram_is(fb)) {
        if (in_frame) C3D_SyncMemoryFill((u32 *)fb, 0, (u32 *)(fb + bytes), GX_FILL_TRIGGER | GX_FILL_32BIT_DEPTH, NULL, 0, NULL, 0);
        return;
    }
    memset(fb, 0, bytes);
    GSPGPU_FlushDataCache(fb, bytes);
}

/* The 800-dot mode on (at init, before the first picture; from then on each picture brings its own: top_pic_mode).
 * Both top framebuffers first go black, as the bottom screen's release does (bottom_c3d.c bottom_fb_clear:
 * gfxGetFramebuffer returns buffer cur ^ doublebuffered): anything that presents the top screen before the first
 * picture of the run (a console swap, gfxSwapBuffers) then shows black, not a 400-dot picture read at 800. gfxSetWide
 * only sets libctru's flag; the LCD takes it at the next present (gfxPresentFramebuffer: neither the 2D nor the 3D
 * format bit). */
static void top800_mode_on(void) {
    for (int db = 1; db >= 0; db--) {
        gfxSetDoubleBuffering(GFX_TOP, db);
        top_fb_black(0);
    }
    gfxSetDoubleBuffering(GFX_TOP, true);
    pvr_c3d_top_mode(TOP_MODE_WIDE);
}

/* The flat pictures' target, its display transfer and the 800-dot mode (config ssaa; s3d_plan.h s3d_top800 decides the
 * dots, before anything is made). At 800 dots: 480x800 averaged 2x1 when supersampling is on, else (or when that
 * target failed) 240x800; when that fails too, the 400-dot target. At 400: a 240x400 one, or a supersampled 480x800.
 * The log says which rule or which failure decided. The two eyes of 3D are made after it (s3d_make). Returns the
 * target's VRAM (colour + depth, 4 bytes each); g_target NULL: no target at all (logged). */
static u32 top_target_create(void) {
    int ssaa = g_cfg.ssaa >= 0 ? g_cfg.ssaa : g_is_new3ds;
    const S3dTop800In in = {R_SUCCEEDED(g_sys_model_rc) && g_sys_model != 0xFF, g_sys_model, g_is_new3ds, g_is_emu,
                            HWTEST, g_cfg.top800};
    const int rule = s3d_top800(&in), want = s3d_top800_on(rule);
    const char *why = s3d_top800_name(rule);
    g_top800 = 0;
    if (ssaa) {
        g_target = C3D_RenderTargetCreate(480, 800, GPU_RB_RGBA8, GPU_RB_DEPTH24_STENCIL8);
        if (!g_target)
            dc_log("c3d: 480x800 render target failed (vram free %luK): no supersampling\n",
                   (unsigned long)(vramSpaceFree() >> 10));
    }
    g_ssaa = g_target != NULL;
    if (want && !g_target) {
        g_target = C3D_RenderTargetCreate(240, 800, GPU_RB_RGBA8, GPU_RB_DEPTH24_STENCIL8);
        if (!g_target) why = "the 240x800 target failed";
    }
    g_top800 = want && g_target != NULL;
    if (!g_target) g_target = C3D_RenderTargetCreate(240, 400, GPU_RB_RGBA8, GPU_RB_DEPTH24_STENCIL8);
    if (!g_target) {
        dc_log("c3d: render target failed, vram free %luK\n", (unsigned long)(vramSpaceFree() >> 10));
        return 0;
    }
    C3D_RenderTargetSetOutput(g_target, GFX_TOP, GFX_LEFT, top_transfer_flags()); /* its slot is empty: no wait */
    g_left_out = g_target;
    if (g_top800) top800_mode_on();
    dc_log("c3d: top800 %s (config %d, cfg_model %u rc %08lX, %s): target %s, transfer %s, libctru wide %d\n",
           g_top800 ? "on, 800 dots" : "off, 400 dots", g_cfg.top800, (unsigned)g_sys_model,
           (unsigned long)g_sys_model_rc, why, g_ssaa ? "480x800" : g_top800 ? "240x800" : "240x400",
           g_ssaa ? (g_top800 ? "2x1" : "2x2") : "plain", (int)gfxIsWide());
    return (g_ssaa ? 480u * 800u : g_top800 ? 240u * 800u : 240u * 400u) * 8u;
}

/* The top screen's display mode, the one setter of libctru's mode byte (gfx.h: 2D, 3D or wide, one at a time;
 * gfxSet3D(false) and gfxSetWide(false) both write 2D): plain, 3D (the 3D slider's barrier; only while armed) or 800
 * dots across (top800). libctru reads the byte when it presents a buffer, so after the start it is set only inside the
 * frame that draws a picture of that mode (top_pic_mode); the console and the exit are the other two callers. */
void pvr_c3d_top_mode(int m) {
    if (m == g_top_mode) return;
    if (m == TOP_MODE_WIDE) gfxSetWide(true);
    else if (m == TOP_MODE_3D) gfxSet3D(true);
    else if (g_top_mode == TOP_MODE_WIDE) gfxSetWide(false);
    else gfxSet3D(false);
    g_top_mode = m;
}

/* What an armed start needs, taken back (a part that failed, or a decision that says no after it was made): at init,
 * outside a frame, the GPU idle; the targets were never linked (s3d_arm links the right one only on yes) */
static int g_prog3d_init; /* g_prog3d was set up (shaderProgramInit): freed with the rest */
static void s3d_unmake(int state) {
    if (g_target_r) C3D_RenderTargetDelete(g_target_r);
    if (g_target_eye) C3D_RenderTargetDelete(g_target_eye);
    g_target_r = g_target_eye = NULL;
    if (g_prog3d_init) shaderProgramFree(&g_prog3d);
    g_prog3d_init = 0;
    if (g_dvlb3d) DVLB_Free(g_dvlb3d);
    g_dvlb3d = NULL;
    free(g_s3d_cls);
    g_s3d_cls = NULL;
    g_s3d_armed = 0;
    g_s3d_state = state;
}

/* Everything an armed start needs, made before the guard's file is read, so that the file is read (and written) only
 * for a start that arms unless the guard itself says no: the class buffer; the right eye's 240x400 target with its own
 * depth (768,000 bytes of VRAM); where the flat target is not a plain 240x400 one (s3d_need_eye) the left eye's 240x400
 * target too (another 768,000). VRAM, of 6,291,456 bytes: the flat target 1,536,000 at 800 dots (3,072,000 with
 * supersampling), the eyes 1,536,000, the bottom target with Froggy 460,800 and 128 for the GPU kick buffer: 3,532,928
 * at 800 dots, 5,068,928 with supersampling (1194K left). Nothing of it is made or deleted while the game runs. Then
 * the 3D program, whose shared uniforms must sit where the 2D program's do (citro3d keeps one
 * copy per register for both programs: gpu_uniforms_upload writes them once; `stereo` and `eye` are registers no
 * uniform or constant of pvr_gpu.v.pica uses; nothing is set in citro3d's copies here: a frame with one eye sends
 * exactly the 2D program's words; the pair's present sets both copies after binding it, s3d_draw_pair). NULL: all
 * made; else why not (the caller takes back what was made, s3d_unmake). */
static const char *s3d_make(void) {
    if (!(g_s3d_cls = (u8 *)malloc(RJ_MAX_POLYS))) return "no memory for the class buffer";
    if (!(g_target_r = C3D_RenderTargetCreate(240, 400, GPU_RB_RGBA8, GPU_RB_DEPTH24_STENCIL8)))
        return "the right eye's target failed";
    if (s3d_need_eye(g_ssaa, g_top800) &&
        !(g_target_eye = C3D_RenderTargetCreate(240, 400, GPU_RB_RGBA8, GPU_RB_DEPTH24_STENCIL8)))
        return "the plain left eye's target failed";
    g_dvlb3d = DVLB_ParseFile((u32 *)pvr_gpu3d_shbin, pvr_gpu3d_shbin_size);
    if (!g_dvlb3d || g_dvlb3d->numDVLE < 1) return "the 3D program: not parsed";
    shaderProgramInit(&g_prog3d);
    g_prog3d_init = 1;
    shaderProgramSetVsh(&g_prog3d, &g_dvlb3d->DVLE[0]);
    shaderInstance_s *v3 = g_prog3d.vertexShader;
    g_unif_stereo = shaderInstanceGetUniformLocation(v3, "stereo");
    g_unif_eye = shaderInstanceGetUniformLocation(v3, "eye");
    if (shaderInstanceGetUniformLocation(v3, "xform") != g_unif_xform ||
        shaderInstanceGetUniformLocation(v3, "kpos") != g_unif_kpos ||
        shaderInstanceGetUniformLocation(v3, "fogp") != g_unif_fogp ||
        shaderInstanceGetUniformLocation(v3, "octv") != g_unif_octv ||
        shaderInstanceGetUniformLocation(v3, "fogt") != g_unif_fogt)
        return "the 3D program: its uniforms are not where the 2D program's are";
    if (g_unif_stereo < 0 || g_unif_eye < 0) return "the 3D program: stereo or eye not found";
    return NULL;
}

/* Config colofs: what the offset colour in its own red, green and blue needs beside today's: the programs, with every
 * uniform where today's have theirs (one copy in citro3d serves all four), the two ramps (16 KB of linear memory each)
 * and stage 2's two states. NULL: all made; else why not, and the offset colours stay a brightness (ofs_rgb_free takes
 * back what was made). */
static void ofs_rgb_free(void) {
    for (int k = 0; k < 2; k++) {
        shaderProgramFree(&g_prog_rgb[k]); /* nothing where none was set up */
        if (g_dvlb_rgb[k]) DVLB_Free(g_dvlb_rgb[k]);
        g_dvlb_rgb[k] = NULL;
    }
    memset(g_prog_rgb, 0, sizeof g_prog_rgb);
    if (g_ramp_b.data) C3D_TexDelete(&g_ramp_b);
    if (g_ramp_rg.data) C3D_TexDelete(&g_ramp_rg);
    memset(&g_ramp_b, 0, sizeof g_ramp_b);
    memset(&g_ramp_rg, 0, sizeof g_ramp_rg);
    g_rgb_ok = g_ofs_rgb = 0;
}
static const char *ofs_rgb_make(void) {
    static const char *const k_name[7] = {"xform", "kpos", "fogp", "octv", "fogt", "stereo", "eye"};
    const int at[7] = {g_unif_xform, g_unif_kpos, g_unif_fogp, g_unif_octv, g_unif_fogt, g_unif_stereo, g_unif_eye};
    if (!PVR_RAW_CMDS) return "the loop through citro3d knows the brightness only";
    if (!g_ramp_ok) return "there is no ramp";
    for (int k = 0; k < 1 + g_s3d_armed; k++) {
        g_dvlb_rgb[k] = k ? DVLB_ParseFile((u32 *)pvr_gpu3d_rgb_shbin, pvr_gpu3d_rgb_shbin_size)
                          : DVLB_ParseFile((u32 *)pvr_gpu_rgb_shbin, pvr_gpu_rgb_shbin_size);
        if (!g_dvlb_rgb[k] || g_dvlb_rgb[k]->numDVLE < 1) return "a program was not parsed";
        shaderProgramInit(&g_prog_rgb[k]);
        shaderProgramSetVsh(&g_prog_rgb[k], &g_dvlb_rgb[k]->DVLE[0]);
        for (int u = 0; u < (k ? 7 : 5); u++)
            if (shaderInstanceGetUniformLocation(g_prog_rgb[k].vertexShader, k_name[u]) != at[u])
                return "a program's uniforms are not where the other one's are";
    }
    if (!C3D_TexInit(&g_ramp_b, OFS_RAMP, 64, GPU_RGBA8)) { g_ramp_b.data = NULL; return "no memory for a ramp"; }
    if (!C3D_TexInit(&g_ramp_rg, OFS_RAMP, OFS_RAMP, GPU_RGBA8)) { g_ramp_rg.data = NULL; return "no memory for a ramp"; }
    for (u32 y = 0; y < 64; y++) /* the fog's side is g_ramp's */
        for (u32 x = 0; x < OFS_RAMP; x++) ((u32 *)g_ramp_b.data)[tile_offset(x, y, OFS_RAMP, 64)] = OFS_TEXEL(x) << 8 | (y * 255u / 63u);
    for (u32 y = 0; y < OFS_RAMP; y++)
        for (u32 x = 0; x < OFS_RAMP; x++)
            ((u32 *)g_ramp_rg.data)[tile_offset(x, y, OFS_RAMP, OFS_RAMP)] = OFS_TEXEL(x) << 24 | OFS_TEXEL(y) << 16 | 0xFFu;
    C3D_Tex *const t[2] = {&g_ramp_b, &g_ramp_rg};
    for (int k = 0; k < 2; k++) {
        c3d_flush_tex(t[k]);
        C3D_TexSetFilter(t[k], GPU_LINEAR, GPU_LINEAR);
        C3D_TexSetWrap(t[k], GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
        C3D_TexEnvInit(&g_env_rg[k]); /* hands on what the stage before made */
    }
    C3D_TexEnvSrc(&g_env_rg[1], C3D_RGB, GPU_PREVIOUS, GPU_TEXTURE2, GPU_PRIMARY_COLOR);
    C3D_TexEnvFunc(&g_env_rg[1], C3D_RGB, GPU_ADD);
    return NULL;
}

/* this start's s3d_make failed (out of video memory): 3D is not made, and no help sentence speaks of the slider
 * (pvr_c3d_console_3d) */
static int g_s3d_make_failed;

/* The start's decision (s3d_plan.h), once, after the flat target (its size and supersampling are known) and the 2D
 * program (the 3D program's uniforms are checked against it): when everything but the guard says yes, what arming
 * needs is made first (s3d_make), and only then is the guard's file read; on yes the right eye's target is linked to
 * the right half of the top screen now, while its output slot is empty (no wait); on any no, nothing of 3D is left
 * made, and the flat pictures stay as they are, at 800 dots where top800 is in use. */
static void s3d_arm(void) {
    S3dPlanIn in;
    memset(&in, 0, sizeof in);
    in.model_read = R_SUCCEEDED(g_sys_model_rc) && g_sys_model != 0xFF;
    in.model = g_sys_model;
    in.ssaa = g_ssaa;
    in.ssaa3d = g_cfg.ssaa3d;
    in.raw_cmds = PVR_RAW_CMDS;
    in.stereo = g_cfg.stereo;
    in.force = g_cfg.stereo_force > 0;
    in.guard = S3D_GUARD_UNREAD;
    int p = s3d_plan(&in);
    const char *bad = NULL;
    if (p == S3D_PLAN_ASK_GUARD) {
        bad = s3d_make();
        if (!bad) {
            s3d_guard_start();
            in.guard = g_s3e.guard.st == S3DG_STOPPED ? S3D_GUARD_STOPPED : S3D_GUARD_GO;
            p = s3d_plan(&in);
        }
    }
    static const int st[] = {S3D_OK, S3D_NO_TARGET, S3D_NO_SCREEN, S3D_OFF, S3D_SSAA, S3D_NO_TARGET, S3D_STOPPED,
                             S3D_NO_SCREEN};
    if (p == S3D_PLAN_YES) {
        C3D_RenderTargetSetOutput(g_target_r, GFX_TOP, GFX_RIGHT, DISPLAY_TRANSFER_FLAGS);
        g_s3d_state = S3D_OK;
        g_s3d_armed = 1;
        dc_log("c3d: stereo armed (right target 240x400%s, the slider down shows %d dots, vram free %luK)\n",
               g_target_eye ? ", a plain left eye 240x400 beside the flat target" : "", g_top800 ? 800 : 400,
               (unsigned long)(vramSpaceFree() >> 10));
    } else {
        if (bad) /* what was free when it failed, before the take-back */
            dc_log("c3d: stereo not armed: %s (vram free %luK, linear free %luK)\n", bad,
                   (unsigned long)(vramSpaceFree() >> 10), (unsigned long)(linearSpaceFree() >> 10));
        s3d_unmake(bad ? S3D_NO_TARGET : st[p]);
        g_s3d_make_failed = bad != NULL;
        if (!bad)
            dc_log("c3d: stereo not armed: %s (cfg_model %u rc %08lX)\n", s3d_plan_name(p), (unsigned)g_sys_model,
                   (unsigned long)g_sys_model_rc);
        if (p == S3D_PLAN_STOPPED)
            dc_log("c3d: stereo stopped by the guard (3d_check.txt): a 3D picture never finished before\n");
    }
}

int pvr_c3d_init(void) {
    memset(g_tex_head, 0xFF, sizeof(g_tex_head));
    g_top_x0 = g_cfg.aspect ? 0 : 40; /* config aspect: stretch over the whole 400x240, or 4:3 between side bars */
    g_top_w = g_cfg.aspect ? 400 : 320;
    /* Old 3DS (80/96 MB modes) budget: a 1 MB command buffer and an RGB565
     * framebuffer texture leave more for textures. The index buffers are
     * small (2 bytes per vertex): 48K triangles on every model. */
    int small = g_mem_memtype >= 1 && g_mem_memtype <= 5;
    u32 tris = g_cfg.vbo_tris > 0 ? (u32)g_cfg.vbo_tris : 48000u;
    g_c3d_maxverts = 3u * tris;
    g_c3d_frameend_flush = g_cfg.frameend_flush;
    g_c3d_cmdbuf_bytes = (g_cfg.cmdbuf_kb > 0 ? (u32)g_cfg.cmdbuf_kb : small ? 1024u : 2048u) << 10;
    if (!C3D_Init(g_c3d_cmdbuf_bytes)) {
        dc_log("c3d: C3D_Init (command buffer %lu bytes) failed, linear free %luK\n", (unsigned long)g_c3d_cmdbuf_bytes,
               (unsigned long)(linearSpaceFree() >> 10));
        return 0;
    }
    gpu_queue_find();
    u32 vram_top = top_target_create();
    if (!g_target) return 0;

    g_dvlb = DVLB_ParseFile((u32 *)PVR_SHBIN, PVR_SHBIN_SIZE);
    shaderProgramInit(&g_prog);
    shaderProgramSetVsh(&g_prog, &g_dvlb->DVLE[0]);
    C3D_BindProgram(&g_prog);

    C3D_AttrInfo *ai = C3D_GetAttrInfo();
    AttrInfo_Init(ai);
    /* the TA's PvrVert records, 28 bytes */
    AttrInfo_AddLoader(ai, 0, GPU_FLOAT, 3);         /* v0: x, y, 1/w */
    AttrInfo_AddLoader(ai, 1, GPU_FLOAT, 2);         /* v1: u, v */
    AttrInfo_AddLoader(ai, 2, GPU_UNSIGNED_BYTE, 4); /* v2: base colour, ARGB8888 = bytes B, G, R, A */
    AttrInfo_AddLoader(ai, 3, GPU_UNSIGNED_BYTE, 4); /* v3: offset colour */
    g_unif_xform = shaderInstanceGetUniformLocation(g_prog.vertexShader, "xform");
    g_unif_kpos = shaderInstanceGetUniformLocation(g_prog.vertexShader, "kpos");
    g_unif_fogp = shaderInstanceGetUniformLocation(g_prog.vertexShader, "fogp");
    g_unif_octv = shaderInstanceGetUniformLocation(g_prog.vertexShader, "octv");
    g_unif_fogt = shaderInstanceGetUniformLocation(g_prog.vertexShader, "fogt");
    if (g_unif_xform < 0 || g_unif_kpos < 0 || g_unif_fogp < 0 || g_unif_octv < 0 || g_unif_fogt < 0) {
        dc_log("c3d: vertex shader uniforms not found\n");
        return 0;
    }
    s3d_arm(); /* stereo 3D: the start's decision (s3d_plan.h) and, on yes, its targets, class buffer and program */
    /* constants of the clip transform and the offset brightness that
     * float24 cannot hold; z >= 1e-6 (w <= 1e6) */
    C3D_FVUnifSet(GPU_VERTEX_SHADER, g_unif_kpos, 1.0f, 1.0f - (float)g_top_x0 / 200.0f, 1e-6f, 1.0f / 765.0f);
    for (int e = 0; e < 8; e++) /* fog octave e: 16 / 2^e, 16 e */
        C3D_FVUnifSet(GPU_VERTEX_SHADER, g_unif_octv + e, 16.0f / (float)(1 << e), 16.0f * (float)e, 0.0f, 0.0f);
    /* Stereo 3D: the cut's split vertex buffers after the index buffers (S3D_SPLITV) and its working memory, while 3D
     * is armed; without them no cut. Not armed: the index buffers of the 2D program's size, as ever */
    int split = g_s3d_armed && (g_s3d_work = (S3dWork *)malloc(sizeof(S3dWork))) != NULL;
    for (;;) { /* with the split buffers if they fit; else again at the 2D size, without the cut */
        const u32 bytes = split ? S3D_SPLIT_OFS + S3D_SPLIT_BYTES : GPUBUFS_BYTES;
        int i;
        for (i = 0; i < 2; i++)
            if (!(g_gb[i] = (GpuBufs *)linearAlloc(bytes))) break;
        if (i == 2) break;
        dc_log("c3d: index buffer %d (%lu bytes) failed, linear free %luK%s\n", i, (unsigned long)bytes,
               (unsigned long)(linearSpaceFree() >> 10), split ? ": again without the 3D cut" : "");
        while (i-- > 0) {
            linearFree(g_gb[i]);
            g_gb[i] = NULL;
        }
        if (!split) return 0;
        split = 0;
        free(g_s3d_work);
        g_s3d_work = NULL;
    }
    g_c3d_vbo_bytes = 2u * GPUBUFS_BYTES;
    g_s3d_split_ok = split;
    if (g_s3d_armed) g_ta_cull_xpad = s3d_cull_xpad; /* the draw order's margin in pair frames (stereo_cullpad) */
    if (g_target_r)
        dc_log("c3d: stereo: the cut %s (split buffers 2 x %lu bytes, working memory %lu bytes)\n",
               split ? "ready" : "unavailable (no memory)", (unsigned long)S3D_SPLIT_BYTES, (unsigned long)sizeof(S3dWork));
    {
        TaVertHooks h = {vert_alloc, vert_release, vert_busy};
        ta_set_vert_hooks(&h);
    }
    for (int i = 0; i < 2; i++) { /* bottom-screen HUD copies (2 x 42 KB); without them the HUD stays on top */
        g_hudv[i] = (PvrVert *)linearAlloc(HUD_MAX_TRIS * 3 * sizeof(PvrVert));
        if (!g_hudv[i]) dc_log("c3d: HUD vertex buffer failed: the HUD stays on the top screen\n");
    }
    /* the cache flush method (before anything is drawn: the probe overwrites the first buffer) */
    flush_probe(g_gb[0], 256u << 10);
    /* One scratch for texture decodes (render hook), the framebuffer view and
     * screenshots (present): 640x480 RGBA, then the BMP after it. */
    g_decode = (u32 *)malloc(DECODE_BYTES);
    if (!g_decode) {
        dc_log("c3d: out of memory: decode scratch %u bytes (heap free %luK)\n", (unsigned)DECODE_BYTES,
               (unsigned long)(hw_heap_free() >> 10));
        return 0;
    }
#ifdef PVR_YUV_SELFTEST
    {
        u8 *sv = (u8 *)malloc(1u << 20);
        u32 *st = (u32 *)malloc(2u << 20);
        if (sv && st) {
            u64 t0 = svcGetSystemTick();
            u32 bad = pvr_tex_yuv_selftest(sv, st, g_decode);
            dc_log("c3d: yuv selftest: %lu of 33554432 texels differ (%lu ms)\n", (unsigned long)bad,
                   (unsigned long)((svcGetSystemTick() - t0) / (SYSCLOCK_ARM11 / 1000)));
        } else dc_log("c3d: yuv selftest: no memory\n");
        free(sv);
        free(st);
    }
#endif
    GPU_TEXCOLOR ffmt = (g_cfg.fbtex16 > 0 || (g_cfg.fbtex16 < 0 && small)) ? GPU_RGB565 : GPU_RGBA8;
    g_c3d_fbtex_bytes = 1024u * 512u * (ffmt == GPU_RGB565 ? 2u : 4u);
    g_fbtex_ok = C3D_TexInit(&g_fbtex, 1024, 512, ffmt);
    if (g_fbtex_ok) memset(g_fbtex.data, 0, g_c3d_fbtex_bytes);
    else {
        dc_log("c3d: framebuffer texture (%luK) failed: VRAM framebuffer view off\n", (unsigned long)(g_c3d_fbtex_bytes >> 10));
        g_c3d_fbtex_bytes = 0;
    }

    g_ramp_ok = C3D_TexInit(&g_ramp, 256, 64, GPU_RGBA8);
    if (g_ramp_ok) {
        u32 *rp = (u32 *)g_ramp.data;
        for (u32 y = 0; y < 64; y++)
            for (u32 x = 0; x < 256; x++)
                rp[tile_offset(x, y, 256, 64)] = (x << 24) | (x << 16) | (x << 8) | (y * 255u / 63u);
        c3d_flush_tex(&g_ramp);
        C3D_TexSetFilter(&g_ramp, GPU_LINEAR, GPU_LINEAR);
        C3D_TexSetWrap(&g_ramp, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    } else dc_log("c3d: ramp texture (64 KB) failed: no offset colour or fog\n");
    const char *const why = g_cfg.colofs ? ofs_rgb_make() : "colofs=0";
    if (why) ofs_rgb_free();
    g_rgb_ok = !why;
    dc_log("c3d: colofs %d: offset colours %s%s, a measuring change every %d pictures\n", g_cfg.colofs,
           why ? "as a brightness: " : "in their own red, green and blue", why ? why : "", g_cfg.colofs_ab);
    /* vbo: the index buffers (the vertices are the TA's arrays, also in
     * linear memory: mem: vertlin) */
    dc_log("c3d: path %s raw_cmds %d vbo 2 x %u verts (%luK each) cmdbuf %luK fbtex %luK%s ramp %d decode %uK"
           " frameend_flush %d linear free %luK\n",
           "gpu", PVR_RAW_CMDS, (unsigned)MAX_VERTS,
           (unsigned long)((g_c3d_vbo_bytes / 2u) >> 10), (unsigned long)(g_c3d_cmdbuf_bytes >> 10),
           (unsigned long)(g_c3d_fbtex_bytes >> 10), g_fbtex.fmt == GPU_RGB565 ? " (rgb565)" : "", g_ramp_ok,
           (unsigned)(DECODE_BYTES >> 10), g_c3d_frameend_flush, (unsigned long)(linearSpaceFree() >> 10));
    C3D_CullFace(GPU_CULL_NONE);
    C3D_DepthMap(true, -1.0f, 0.0f);
    g_tnear_scale = f32tof24(TNEAR_SCALE);
    g_tnear_offset = f32tof24(TNEAR_OFFSET);
    /* Bottom screen target (300 KB of VRAM, font and text buffer in linear
     * memory). Optional: without it the bottom screen stays the console. */
    u32 vram1 = vramSpaceFree();
    int bottom_ok = bottom_c3d_init();
    if (!bottom_ok) bottom_c3d_exit();
    g_hud_mode = g_cfg.hud >= 0 && g_cfg.hud < HUD_MODE_N ? g_cfg.hud : HUD_MODE_BOTTOM;
    if (!g_hudv[0] || !g_hudv[1]) g_hud_mode = HUD_MODE_TOP; /* logged above */
    g_pvr_hud_boss_name = g_cfg.hud_name > 0;
    g_pvr_hud_gauge_center = g_cfg.hud_gauge > 0;
    dc_log("c3d: top target %s (%luK vram) ssaa %d (config %d) picture x %d w %d (%s) bottom target %s (%luK vram) hud %d vram free %luK\n",
           g_ssaa ? "480x800" : g_top800 ? "240x800" : "240x400", (unsigned long)(vram_top >> 10), g_ssaa, g_cfg.ssaa,
           g_top_x0, g_top_w,
           g_cfg.aspect ? "stretch" : "4:3",
           bottom_ok ? "240x320" : "FAILED", (unsigned long)((vram1 - vramSpaceFree()) >> 10), g_hud_mode,
           (unsigned long)(vramSpaceFree() >> 10));
    dc_log("c3d: mips %d (%s)\n", g_cfg.mips,
           g_cfg.mips ? "the game's mip levels of 8x8 and up" : "top level only");
    dc_log("c3d: mipflat %d (flat pictures' level bias %d/256 at 640x480), tcut %d (cut-out cards %s), tnear %d (%06lX %06lX) layers %d backdrop %d\n",
           g_cfg.mipflat, (int)pic_flat_lod(640, 480, s3d_scale(g_ssaa, g_top800, 0)), g_cfg.tcut,
           g_cfg.tcut == 2 ? "on, without the soft pass" : g_cfg.tcut ? "on" : "off", g_cfg.tnear,
           (unsigned long)g_tnear_scale, (unsigned long)g_tnear_offset, g_cfg.layers, g_cfg.backdrop);
    if (g_c3dq) gxq_watch(g_c3dq);
    g_early_mode = g_c3dq && g_cfg.present && !g_cfg.gpu_ab ? g_cfg.present_early : 0;
    g_ta_poly_hook = early_poly;
    dc_log("c3d: present_early %d (%s)\n", g_early_mode, !g_early_mode ? "a held picture is drawn at the game's flip"
           : g_early_mode == 1 ? "a held picture is drawn from the end of a field on, shown at the game's flip"
           : g_early_mode == 2 ? "a held picture is drawn from the game's step wait on, shown at the game's flip"
                               : "a held picture is drawn from the game's next polygon on, shown at the game's flip");
    g_sharp.now = SHARP_WANT;
    dc_log("c3d: mipmake %d (level bias %d/256 at 640x480, %d/256 in 3D), a measuring change every %d pictures\n", g_cfg.mipmake,
           (int)made_lod(640, 480, s3d_scale(g_ssaa, g_top800, 0), 0), (int)made_lod(640, 480, s3d_scale(g_ssaa, g_top800, 1), 0),
           g_cfg.mipmake_ab);
    dc_log("c3d: texsharp %d (every other polygon's level bias %d/256 at 640x480, %d/256 in 3D), drill %d\n", g_cfg.texsharp,
           (int)pic_sharp_lod(640, 480, s3d_scale(g_ssaa, g_top800, 0), SHARP_WANT),
           (int)pic_sharp_lod(640, 480, s3d_scale(g_ssaa, g_top800, 1), SHARP_WANT), g_cfg.texsharp_drill);
    g_gpu_kick_buf = (u32 *)vramAlloc(128); /* the GPU wait's recovery (gpu_kick_queue) */
    dc_log("c3d: gx queue %s, recovery buffer %s (GPU wait: log after %u ms, recovery after %u ms)\n",
           g_c3dq ? "found" : "NOT FOUND (no recovery)", g_gpu_kick_buf ? "ok" : "NONE", GPU_WAIT_LOG_MS, GPU_WAIT_KICK_MS);
#if PVR_GPU_AB
    ab_init();
#else
    if (g_cfg.gpu_ab)
        dc_log("c3d: gpu_ab ignored (%s)\n", HWTEST ? "needs the GPU vertex path with raw commands" : "the hardware test only");
#endif
    g_pvr_render_hook = pvr_c3d_render;
    rj_init();
#ifdef SA_FULLBRIGHT
    g_pvr_fullbright = 1; /* debug build: see ta.h */
#endif
    return 1;
}

void pvr_c3d_exit(void) {
    rj_exit(); /* before anything a job reads is freed */
    /* the last picture may still be on its way to the screen: a pair arrives in 2D mode (its left eye: the same columns),
     * an 800-dot picture in its own mode, which goes only after C3D_Fini has waited for it (below) */
    if (g_top_mode == TOP_MODE_3D) pvr_c3d_top_mode(TOP_MODE_PLAIN);
    pvr_c3d_stereo_withdraw(); /* a normal exit: a "trying" of the guard is taken back (or made "ok") */
    dc_log("c3d: mips %d: %lu mip-mapped decodes with %llu lower-level texels, %lu decodes in all\n", g_cfg.mips,
           (unsigned long)g_tex_mip_decodes, (unsigned long long)g_tex_mip_texels, (unsigned long)g_tex_decodes);
    if (g_cfg.mipmake)
        dc_log("c3d: mipmake %d: levels made %lu times (%llu texels, %.1f ms), %lu put off (memory), %lu rewritten by the game later\n",
               g_cfg.mipmake, (unsigned long)g_made.made, (unsigned long long)g_made.texels, (double)g_made.ticks / TICKS_PER_MS,
               (unsigned long)g_made.put_off, (unsigned long)g_made.changed);
    if (g_cfg.texsharp)
        dc_log("c3d: texsharp %d: %lu waits for the GPU, %lu pictures that left it under %.1f ms, %lu built with less\n", g_cfg.texsharp,
               (unsigned long)g_sharp_late, (unsigned long)g_sharp_full, (double)PVR_SHARP_FULL_LEFT, (unsigned long)g_sharp_less);
    for (int i = 0; i < TEX_N; i++) if (g_tex[i].valid) C3D_TexDelete(&g_tex[i].tex);
    for (int i = 0; i < g_ndefer; i++) C3D_TexDelete(&g_tex_defer[i]);
    g_ndefer = 0;
    if (g_fbtex_ok) C3D_TexDelete(&g_fbtex);
    if (g_ramp_ok) C3D_TexDelete(&g_ramp);
    ofs_rgb_free();
    for (int i = 0; i < 2; i++) if (g_gb[i]) linearFree(g_gb[i]);
    for (int i = 0; i < 2; i++) if (g_hudv[i]) linearFree(g_hudv[i]);
    while (g_nvpool) vert_free(g_vpool[--g_nvpool]);
    while (g_nvdefer) vert_free(g_vdefer[--g_nvdefer]);
    free(g_decode);
#if PVR_GPU_AB
    ab_exit();
#endif
    if (g_gpu_kick_buf) vramFree(g_gpu_kick_buf);
    g_gpu_kick_buf = NULL;
    bottom_c3d_exit();
    shaderProgramFree(&g_prog);
    DVLB_Free(g_dvlb);
    if (g_dvlb3d) {
        shaderProgramFree(&g_prog3d);
        DVLB_Free(g_dvlb3d);
    }
    C3D_Fini();
    /* libctru's mode back to 2D (gfxExit does not reset it); the HOME Menu sets its own mode */
    pvr_c3d_top_mode(TOP_MODE_PLAIN);
    g_top800 = 0;
}

u32 pvr_c3d_renders(void) { return g_renders; }
int pvr_c3d_ssaa(void) { return g_ssaa; }
int pvr_c3d_stereo_state(void) { return g_s3d_state; }

/* ---- bottom screen: HUD and text --------------------------------------------------- */

/* Link the bottom target to the screen (main.c has muted the console).
 * 0 = unavailable: nothing changed, the bottom screen is still the console. */
int pvr_c3d_take_bottom_screen(void) { return bottom_c3d_take_screen(); }
/* Give the bottom screen back (end of a hardware-test run: the console
 * shows the result). Outside a frame; waits for the GPU. */
void pvr_c3d_release_bottom_screen(void) { bottom_c3d_release_screen(); }
void pvr_c3d_set_bottom_text(const char *s) { bottom_c3d_set_text(s); }

/* One word (log lines are word-separated). */
static const char *hud_mode_name(void) {
    if (!g_hudv[0] || !g_hudv[1]) return "top(no-buffers)";
    if (g_hud_mode == HUD_MODE_BOTTOM && !bottom_c3d_live()) return "top(no-bottom-renderer)";
    static const char *const names[HUD_MODE_N] = {"bottom", "top", "off"};
    return names[g_hud_mode];
}
const char *pvr_c3d_hud_mode(void) { return hud_mode_name(); }
int pvr_c3d_hud_on_bottom(void) { return g_hud_mode == HUD_MODE_BOTTOM && bottom_c3d_live(); }
/* 1 while the game's race display is the progress bar (Tails' races), so the bottom screen's own stands aside.
 * hud=bottom: the renders decide, the same ones that move the display to the bottom screen (g_race_hold), so the
 * bottom has exactly one bar, the game's, or its own when the display is not drawn or not recognised. hud=top: the
 * frames are not classified, game_race (bottom_bar_game_race) decides. hud=off: 0, the display goes with the HUD.
 * Emulation thread (present). */
int pvr_c3d_game_race_bar(int game_race) {
    if (g_hud_mode == HUD_MODE_OFF) return 0;
    if (g_hud_mode == HUD_MODE_BOTTOM && bottom_c3d_live()) return g_race_hold > 0;
    return game_race;
}

/* HUD placement, cycled by a touch held on the bottom screen (main.c; not in
 * a replay): bottom, top (as on the Dreamcast), off. Rendering only; it
 * applies from the next render. Returns the new mode's name. */
const char *pvr_c3d_cycle_hud(void) {
    if (g_hudv[0] && g_hudv[1]) g_hud_mode = (g_hud_mode + 1) % HUD_MODE_N;
    bottom_c3d_invalidate();
    return hud_mode_name();
}

#if SETTINGS_ON
/* The Menu's Settings rows (warpmenu.c): main thread, the game paused between fields. g_cfg keeps the value
 * the player chose (the log lines and the settings file read it); the module's copy is what runs. */

/* HUD row: the touch cycle's variable, so the two never disagree. The render job copies the mode at the post
 * (rj_render), so a change between fields is safe. Without both HUD buffers the HUD stays on the top screen, as
 * at init (the menu reads the mode in use from pvr_c3d_hud_mode). */
void pvr_c3d_set_hud(int mode) {
    if (mode < 0 || mode >= HUD_MODE_N) mode = HUD_MODE_BOTTOM;
    g_cfg.hud = mode;
    if (g_hudv[0] && g_hudv[1]) g_hud_mode = mode;
    bottom_c3d_invalidate();
}

/* Boss gauge row: the classifier reads g_pvr_hud_gauge_center inside the render job, which may still be open
 * while the menu shows, so the job is joined first. Meant for the menu's close. */
void pvr_c3d_set_hud_gauge(int centre) {
    rj_join();
    g_pvr_hud_gauge_center = centre != 0;
    g_cfg.hud_gauge = g_pvr_hud_gauge_center;
    bottom_c3d_invalidate();
}
#endif

/* Commands one bottom pass can add (64 HUD batches with full state, the
 * fps text and the boss name, the picture and the progress bar, the program
 * switches; plus bottom_c3d_extra_words(), Froggy's draws (Sand Hill, Big's stages) while
 * he is shown); the raw top pass only keeps room for C3D_FrameEnd. */
#define BOTTOM_CMD_WORDS (64u * 160u + 8192u)
_Static_assert(HUD_MAX_BATCHES <= 64, "BOTTOM_CMD_WORDS assumes at most 64 HUD batches");

/* ---- statistics and screenshots ------------------------------------------------------ */

static int g_last_fb_path;
int pvr_c3d_last_fb_path(void) { return g_last_fb_path; }

void pvr_c3d_stats(C3dStats *s, int reset) {
    u32 valid = 0, kb = 0;
    for (int i = 0; i < TEX_N; i++) {
        if (!g_tex[i].valid) continue;
        valid++;
        u32 bpp = g_tex[i].tex.fmt == GPU_RGBA8 ? 4 : 2;
        kb += ((u32)g_tex[i].w * (u32)g_tex[i].h * bpp) >> 10;
        if (g_tex[i].made.room) kb += (pvr_made_texels((u32)g_tex[i].w, (u32)g_tex[i].h, g_tex[i].made.room) * 2) >> 10;
    }
    g_st.tex_valid = valid;
    g_st.tex_kb = kb;
    g_st.vert_kb = g_vert_lin >> 10;
    g_st.vert_kb_max = g_vert_lin_max >> 10;
    g_st.vert_leaks = g_vert_leaks;
    static u32 swap_n0, swap_us0; /* the GSP thread's counts (early_pic.h) are running totals */
    const u32 swap_n = g_swap_n, swap_us = g_swap_us;
    g_st.swap_n = swap_n - swap_n0;
    g_st.swap_ms_sum = (float)(swap_us - swap_us0) / 1000.0f;
    *s = g_st;
    if (reset) {
        swap_n0 = swap_n;
        swap_us0 = swap_us;
        g_st.early = g_st.early_ready = g_st.early_nojob = g_st.early_nochip = 0;
        g_st.verts_max = g_st.batches_max = g_st.dropped = 0;
        g_st.presents = g_st.fb_frames = g_st.frames_held = 0;
        g_st.flips = g_st.flip_drops = g_st.flip_late = g_st.lat_sum = g_st.lat_n = 0;
        g_st.cmdbuf_max = g_st.draw_ms_max = g_st.draw_ms_sum = 0.0f;
        g_st.s3d_presents = 0;
        g_st.s3d_ms_sum = g_st.s3d_ms_max = g_st.s3d_px = 0.0f;
        g_st.s3d_pairs = 0;
        g_st.s3d_us_left = g_st.s3d_us_right = 0.0f;
    }
}

/* The top framebuffer that C3D_FrameEnd transferred the last frame into; it
 * is on screen, and complete, once the next C3D_FrameBegin has returned.
 * Read only: it may lie in video memory (fbvram.c, "THE RULE"). */
static const u8 *g_shown_fb;
static const u8 *g_shown_fb_r;  /* the right eye's buffer of a pair frame, else NULL */
static int g_shown_dots = 1;    /* screen dots per column of the 400-dot picture in that frame: 2 at 800 dots (its own mode) */
static int g_shown_fb_path;
static int g_shot_req, g_shot_ready, g_shot_fb_path, g_shot_ready_r;
u64 g_c3d_shot_ticks;
/* The shot is the top picture: g_top_w x 240 (400 wide with aspect=stretch, 320 at x 40..359 with aspect=4:3). */
/* A picture shown at 800 dots keeps every dot in its shot: twice the columns, and the file says the dots are half as
 * wide as they are tall (its horizontal resolution doubled), so a viewer that honours it shows the shape. Which it is
 * goes with each picture (g_shown_dots); a pair's eyes, and so the right eye's shot, are always 400 dots. */
#define SHOT_W_MAX 800
#define SHOT_H 240
#define SHOT_BYTES_MAX (54 + SHOT_W_MAX * SHOT_H * 3)
#define SHOT_R_BYTES_MAX (54 + 400 * SHOT_H * 3)
static inline u32 shot_bytes(int dots) { return (u32)(54 + g_top_w * dots * SHOT_H * 3); }
static int g_shot_dots = 1;     /* the captured shot's (g_shown_dots when it was taken) */

/* The BMP: its own buffer from the first request on (a present inside the render hook, present=flip, can
 * capture, and that render's texture decodes then use the scratch), else after the 640x480 framebuffer view
 * in the decode scratch (both used in present). */
static u8 *g_shot_buf, *g_shot_buf_r;
void pvr_c3d_request_shot(void) {
    if (!g_shot_buf) g_shot_buf = (u8 *)malloc(shot_bytes(g_top800 ? 2 : 1)); /* the largest of this start */
    if (!g_shot_buf_r && g_s3d_armed) g_shot_buf_r = (u8 *)malloc(shot_bytes(1)); /* the right eye's */
    g_shot_req = 1;
}

#define SHOT_OFFSET (640u * 480u * 4u)
_Static_assert(SHOT_OFFSET + SHOT_BYTES_MAX + SHOT_R_BYTES_MAX <= DECODE_BYTES, "screenshot staging must fit in the decode scratch");
static u8 *shot_bmp(void) { return g_shot_buf ? g_shot_buf : (u8 *)g_decode + SHOT_OFFSET; }
static u8 *shot_bmp_r(void) { return g_shot_buf_r ? g_shot_buf_r : (u8 *)g_decode + SHOT_OFFSET + SHOT_BYTES_MAX; }

static void shot_write(const u8 *fb, u8 *bmp, int dots);
static void shot_capture(void) {
    const u8 *fb = g_shown_fb;
    u8 *bmp = shot_bmp();
    g_shot_req = 0;
    g_shot_ready_r = 0;
    if (!fb || !bmp || gfxGetScreenFormat(GFX_TOP) != GSP_BGR8_OES) return;
    g_shot_dots = g_shown_dots;
    shot_write(fb, bmp, g_shot_dots);
    g_shot_fb_path = g_shown_fb_path;
    g_shot_ready = 1;
    if (g_shown_fb_r && shot_bmp_r()) { /* a pair frame: the right eye too, same size and layout */
        shot_write(g_shown_fb_r, shot_bmp_r(), 1);
        g_shot_ready_r = 1;
    }
}

/* dots: screen dots per column of the 400-dot picture (1, or 2 for a picture shown at 800 dots) */
static void shot_write(const u8 *fb, u8 *bmp, int dots) {
    GSPGPU_InvalidateDataCache(fb, 240u * 400u * 3u * (u32)dots); /* also in video memory: cached there or not, it is the chip's */
    memset(bmp, 0, 54);
    const u32 shot_w = (u32)(g_top_w * dots), x0 = (u32)(g_top_x0 * dots);
    u32 img = shot_w * SHOT_H * 3, size = shot_bytes(dots);
    bmp[0] = 'B'; bmp[1] = 'M';
#define P32(o, v) (bmp[o] = (u8)(v), bmp[(o) + 1] = (u8)((v) >> 8), bmp[(o) + 2] = (u8)((v) >> 16), bmp[(o) + 3] = (u8)((v) >> 24))
    P32(2, size); P32(10, 54); P32(14, 40); P32(18, shot_w); P32(22, SHOT_H);
    bmp[26] = 1; bmp[28] = 24; P32(34, img); P32(38, 2835 * dots); P32(42, 2835);
#undef P32
    /* The framebuffer is the 400x240 screen stored column by column, bottom
     * to top, bytes B,G,R: BMP row r (bottom-up), column x is at
     * ((x + x0) * 240 + r) * 3 for the picture at x0 .. x0 + w - 1 (0..399 stretched, 40..359 in 4:3).
     * A column at a time, by words: each read of a picture in video memory (fbvram.c) goes out to it. */
    for (u32 x = 0; x < shot_w; x++) {
        u32 col[SHOT_H * 3 / 4];
        const volatile u32 *s = (const volatile u32 *)(const void *)(fb + (x + x0) * SHOT_H * 3);
        for (u32 i = 0; i < SHOT_H * 3 / 4; i++) col[i] = s[i];
        const u8 *p = (const u8 *)col;
        u8 *d = bmp + 54 + x * 3;
        for (u32 r = 0; r < SHOT_H; r++, p += 3, d += shot_w * 3) { d[0] = p[0]; d[1] = p[1]; d[2] = p[2]; }
    }
}

int pvr_c3d_take_shot(const u8 **bmp, u32 *size, int *fb_path) {
    if (!g_shot_ready) return 0;
    g_shot_ready = 0;
    *bmp = shot_bmp();
    *size = shot_bytes(g_shot_dots);
    *fb_path = g_shot_fb_path;
    return 1;
}

/* The right eye of the shot pvr_c3d_take_shot just gave, when its frame was a pair. */
int pvr_c3d_take_shot_right(const u8 **bmp, u32 *size) {
    if (!g_s3d_armed) return 0;
    if (!g_shot_ready_r) return 0;
    g_shot_ready_r = 0;
    *bmp = shot_bmp_r();
    *size = shot_bytes(1);
    return 1;
}

/* ---- the screen's mode goes with each picture (s3d_plan.h s3d_show; tests/s3d_plan_check.c has a model of it) -------
 * libctru reads its one mode byte when it presents a buffer: the address, the stride and the format with the 2D, 3D or
 * wide bits leave as one entry, which the screen takes whole at its next vertical blank. citro3d presents the top
 * buffer when a frame's work is done, the copy into the buffer included. So the byte is set between the
 * C3D_FrameBegin and the C3D_FrameEnd of the frame that draws the picture, and nowhere else while the game runs:
 * FrameBegin returns only after the picture before was presented (in its own mode), and this picture's present comes
 * after FrameEnd. A picture drawn before its turn (config present_early) leaves the byte alone: it is set when the picture
 * is shown, before its copies (early_show), and the picture before it was presented before its frame began. An 800-dot buffer is then never shown in 3D or 2D mode, nor a 400-dot one or a pair in the wide
 * mode. A frame that only redraws the bottom screen presents no top buffer: buffer and mode stay as they are. */

/* The mode of the picture last put into each of the two top framebuffers. A buffer without one yet is black since the
 * start, which is right in every mode. */
static struct {
    const u8 *fb;
    int mode;
} g_fb_pic[2];
static int *top_back_pic(void) { /* of the back buffer: the next picture goes into it */
    const u8 *fb = (const u8 *)gfxGetFramebuffer(GFX_TOP, GFX_LEFT, NULL, NULL); /* the left one is the same in every mode */
    const int i = !g_fb_pic[0].fb || g_fb_pic[0].fb == fb ? 0 : 1;
    if (g_fb_pic[i].fb != fb) {
        g_fb_pic[i].fb = fb;
        g_fb_pic[i].mode = g_top800 ? TOP_MODE_WIDE : TOP_MODE_PLAIN;
    }
    return &g_fb_pic[i].mode;
}

/* a change of the screen's mode after the start: made, counted, and in the log (at most TOP_MODE_LINES a run) */
#define TOP_MODE_LINES 400u
static void top_mode_change(int mode, const char *why) {
    static const char *const name[] = {"2D", "3D", "800 dots"};
    static u32 n;
    const int from = g_top_mode;
    if (mode == from) return;
    pvr_c3d_top_mode(mode);
    S3X_ADD(mode);
    if (mode == TOP_MODE_PLAIN) S3X_ADD(to2d);
    else if (mode == TOP_MODE_3D) S3X_ADD(to3d);
    else S3X_ADD(to800);
    if (++n > TOP_MODE_LINES) return;
    hwlog_printf("s3d: frame %lu screen %s to %s: %s%s (slider %.2f, change %lu%s)\n", (unsigned long)g_hw_frame, name[from],
                 name[mode], why, s3d_flat_here() ? ", a level without 3D" : "", (double)g_s3d_slider, (unsigned long)n,
                 n == TOP_MODE_LINES ? ", the last one logged" : "");
}

/* The mode of the top picture of the frame that is open (after its C3D_FrameBegin, before its C3D_FrameEnd). When the
 * back buffer holds a picture of the other width and the screen still reads it (two pictures finished within one
 * vertical blank), the copy into it would show for the rest of that blank in the wrong mode: wait until the screen has
 * taken the buffer presented after it, at most one blank (17 ms). The bound is for a screen that takes nothing at all. */
#define LCD_WAIT_MS 50.0
static void top_pic_mode(int mode, const char *why) {
    if (!g_s3d_armed) return;
    int *const last = top_back_pic();
    if (s3d_lcd_wait(*last, mode) && gspIsPresentPending(GSP_SCREEN_TOP)) {
        const u64 t0 = svcGetSystemTick();
        S3X_ADD(lcdwait);
        while (gspIsPresentPending(GSP_SCREEN_TOP) && (svcGetSystemTick() - t0) / TICKS_PER_MS < LCD_WAIT_MS)
            svcSleepThread(250000);
        g_c3d_wait_ticks += svcGetSystemTick() - t0;
    }
    *last = mode;
    top_mode_change(mode, why);
}

/* After the GPU wait's recovery (gpu_kick_queue) the given-up frame's buffer is still presented, by the next frame's end
 * (citro3d keeps the swap it missed), also when that frame redraws only the bottom screen, and nobody knows whether the
 * picture ever got into it: it may hold an older one of the other width. At 800 dots it goes black (inside the frame
 * that has just begun: citro3d presents the buffer only when that frame's queue is done). */
static void top_fb_lost(void) {
    if (!g_s3d_armed) return;
    if (g_top800) top_fb_black(1);
}

/* ---- stereo 3D: the guard's file on the SD card (s3d_guard.h has the rules) ------------------------------------
 * sdmc:/3ds/sarecomp/3d_check.txt through an SD archive handle of its own (raw FS calls, as settings.c: stdio does not
 * commit). A write is one flushed write of the whole text over the old file, the size set after it, and a read back;
 * the guard counts a write that does not read back as not written. The emulation thread's. */
#define S3D_GUARD_PATH APP_DIR "/3d_check.txt"
static FS_Archive g_s3d_arch;
static int g_s3d_arch_open;

static int s3d_sd(void) {
    if (!g_s3d_arch_open) g_s3d_arch_open = R_SUCCEEDED(FSUSER_OpenArchive(&g_s3d_arch, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, "")));
    return g_s3d_arch_open;
}

/* the file: its length, -1 none, -2 cannot be read or larger than the guard's text */
static int s3d_sd_read(char *buf, int cap) {
    S3X_ADD(gread);
    if (!s3d_sd()) return -2;
    Handle fh;
    Result rc = FSUSER_OpenFile(&fh, g_s3d_arch, fsMakePath(PATH_ASCII, S3D_GUARD_PATH), FS_OPEN_READ, 0);
    if (R_FAILED(rc)) return R_MODULE(rc) == RM_FS && R_SUMMARY(rc) == RS_NOTFOUND ? -1 : -2;
    u64 size = 0;
    u32 got = 0;
    int r = -2;
    if (R_SUCCEEDED(FSFILE_GetSize(fh, &size)) && size <= (u64)(cap - 1) &&
        R_SUCCEEDED(FSFILE_Read(fh, &got, 0, buf, (u32)size)) && got == (u32)size)
        r = (int)got;
    FSFILE_Close(fh);
    if (r >= 0) buf[r] = 0;
    return r;
}

static int s3d_sd_write(const char *t, int n) {
    S3X_ADD(gwrite);
    if (!s3d_sd() || n <= 0) return 0;
    Handle fh;
    u32 w = 0;
    if (R_FAILED(FSUSER_OpenFile(&fh, g_s3d_arch, fsMakePath(PATH_ASCII, S3D_GUARD_PATH), FS_OPEN_WRITE | FS_OPEN_CREATE, 0)))
        return 0;
    Result rc = FSFILE_Write(fh, &w, 0, t, (u32)n, FS_WRITE_FLUSH);
    Result rc2 = FSFILE_SetSize(fh, (u64)n);
    Result rc3 = FSFILE_Close(fh);
    if (R_FAILED(rc) || R_FAILED(rc2) || R_FAILED(rc3) || w != (u32)n) return 0;
    char back[S3DG_TEXT_MAX + 1];
    return s3d_sd_read(back, sizeof back) == n && !memcmp(back, t, (size_t)n);
}

static int s3d_sd_delete(void) {
    S3X_ADD(gwrite);
    if (!s3d_sd()) return 0;
    Result rc = FSUSER_DeleteFile(g_s3d_arch, fsMakePath(PATH_ASCII, S3D_GUARD_PATH));
    return R_SUCCEEDED(rc) || (R_MODULE(rc) == RM_FS && R_SUMMARY(rc) == RS_NOTFOUND);
}

/* Carry out the guard's act (why: the log line's word), tell the guard the result, log one line. 1 done. */
static int s3d_guard_do(const S3dGuardAct *a, const char *why) {
    if (a->op == S3DG_ACT_NONE) return 1;
    u64 t0 = svcGetSystemTick();
    int ok;
    if (a->op == S3DG_ACT_DELETE) ok = s3d_sd_delete();
    else {
        char t[S3DG_TEXT_MAX];
        int n = s3d_guard_format(&a->f, t, sizeof t);
        ok = n > 0 && s3d_sd_write(t, n);
    }
    s3d_guard_written(&g_s3e.guard, a, ok);
    hwlog_printf("s3d: frame %lu guard %s: %s%s %s in %.1f ms; now %s\n", (unsigned long)g_hw_frame, why,
                 a->op == S3DG_ACT_DELETE ? "deleted" : "wrote ", a->op == S3DG_ACT_DELETE ? "" : s3d_guard_file_name(a->f.state),
                 ok ? "ok" : "FAILED", (double)(svcGetSystemTick() - t0) / (double)TICKS_PER_MS,
                 s3d_guard_state_name(g_s3e.guard.st));
    return ok;
}

/* pvr_c3d_init, while 3D can be shown: the file as this start finds it, and what the guard makes of it */
extern const char g_build_id[]; /* hwlog.c: build.sh's build id */
static int g_s3d_guard_read; /* this start read the guard's file (s3d_guard_start): its session state is the answer */
static void s3d_guard_start(void) {
    g_s3d_guard_read = 1;
    char t[S3DG_TEXT_MAX + 1];
    S3dGuardFile f;
    int n = s3d_sd_read(t, sizeof t);
    int found = n == -1 ? 0 : n >= 0 && s3d_guard_parse(t, n, &f) ? 1 : -1;
    S3dGuardAct a;
    s3d_guard_boot(&g_s3e.guard, g_build_id, found, found == 1 ? &f : NULL, g_cfg.stereo_retry, g_cfg.stereo_drill, &a);
    dc_log("c3d: stereo guard file %s%s%s build %s this %s -> %s%s%s\n",
           found == 1 ? s3d_guard_file_name(f.state) : found ? "damaged or unreadable" : "none",
           found == 1 && f.state == S3DG_FILE_FAILED ? (f.why == S3DG_WHY_GPU_WAIT ? " (gpu_wait)" : " (first)") : "",
           found == 1 && f.state == S3DG_FILE_FAILED && f.notice ? " notice due" : "", found == 1 ? f.build : "-",
           g_s3e.guard.build, s3d_guard_state_name(g_s3e.guard.st), g_cfg.stereo_retry ? " (stereo_retry)" : "",
           g_cfg.stereo_drill ? " (stereo_drill)" : "");
    s3d_guard_do(&a, "start");
}

/* After a 3D picture finished on the GPU (its sample taken): "ok" after four. */
static void s3d_guard_pair_finished(void) {
    if (!g_s3d_armed) return;
    S3dGuardAct a;
    s3d_guard_pair_done(&g_s3e.guard, &a);
    s3d_guard_do(&a, "four 3D pictures finished");
}

int pvr_c3d_stereo_stop_lasts(void) { return s3d_guard_stop_lasts(&g_s3e.guard); }
int pvr_c3d_stereo_notice_due(void) { return g_s3d_state == S3D_STOPPED && g_s3e.guard.notice; }

void pvr_c3d_stereo_notice_seen(void) {
    S3dGuardAct a;
    s3d_guard_notice_seen(&g_s3e.guard, &a);
    s3d_guard_do(&a, "notice seen");
}

/* Whether a start of this console can show 3D whatever the Picture rows say (s3d_plan.h s3d_can3d: the model read and
 * not the 2DS family, the build, the test keys stereo and stereo_force, and a stop of the guard that lasts to the next
 * start): what the Settings help may say about the 3D slider. Nothing a player of a 2DS, or of a console whose model
 * could not be read, sees mentions 3D or the slider. */
/* A start that did not read the guard's file (the decision said no before it: supersampling with ssaa3d=0, a target
 * that failed) looks at it once, read only, when the help asks (only on a console the rest of the rule lets show 3D:
 * never on a 2DS or an unread model): whether the next start that reads it stops 3D (s3d_guard_boot_stops). Nothing is
 * written. */
static int s3d_guard_peek_stops(void) {
    static int done, stops;
    if (done) return stops;
    done = 1;
    char t[S3DG_TEXT_MAX + 1];
    S3dGuardFile f;
    int n = s3d_sd_read(t, sizeof t);
    int found = n == -1 ? 0 : n >= 0 && s3d_guard_parse(t, n, &f) ? 1 : -1;
    stops = s3d_guard_boot_stops(g_build_id, found, found == 1 ? &f : NULL, g_cfg.stereo_retry, g_cfg.stereo_drill);
    dc_log("c3d: stereo guard file read for the help (%s, not armed at this start): the next start %s\n",
           found == 1 ? s3d_guard_file_name(f.state) : found ? "damaged or unreadable" : "none",
           stops ? "stops 3D" : "may show 3D");
    return stops;
}
int pvr_c3d_console_3d(void) {
    const int mr = R_SUCCEEDED(g_sys_model_rc) && g_sys_model != 0xFF;
    if (g_s3d_make_failed || !s3d_can3d(mr, g_sys_model, PVR_RAW_CMDS, g_cfg.stereo, g_cfg.stereo_force > 0, 0))
        return 0;
    const int stop = g_s3d_guard_read ? g_s3d_state == S3D_STOPPED && s3d_guard_stop_lasts(&g_s3e.guard)
                                      : s3d_guard_peek_stops();
    return s3d_can3d(mr, g_sys_model, PVR_RAW_CMDS, g_cfg.stereo, g_cfg.stereo_force > 0, stop);
}
int pvr_c3d_ssaa3d(void) { return g_cfg.ssaa3d; }

/* The run's end (main.c, before end:): the state, the guard, the pair's way and its counters. */
void pvr_c3d_stereo_end_line(void) {
    static const char *const st[] = {"ok", "no_screen", "ssaa", "unavailable", "stopped", "nowrite", "off"};
    hwlog_printf("s3d: end state %s guard %s list %d cmp %lu of %lu differ copy_short %lu redraws %lu\n",
                 (unsigned)g_s3d_state < 7u ? st[g_s3d_state] : "?", s3d_guard_state_name(g_s3e.guard.st),
                 g_cfg.stereo_list, (unsigned long)g_s3e.cmp_bad, (unsigned long)g_s3e.cmp_pairs,
                 (unsigned long)g_s3e.copy_short, (unsigned long)g_s3e.redraws);
}

/* HOME, sleep (main.c apt_cb) and the exit (pvr_c3d_exit): "trying" taken back, or "ok" when four finished. */
void pvr_c3d_stereo_withdraw(void) {
    if (!g_s3d_armed) return;
    S3dGuardAct a;
    s3d_guard_withdraw(&g_s3e.guard, &a);
    s3d_guard_do(&a, "withdrawn (HOME, sleep or exit)");
}

/* Draw the latest frame to the top screen. Returns 1 if something new was shown (here, or since the last
 * call by the render hook at a flip). */
int pvr_c3d_present(int force) {
    u64 t0 = svcGetSystemTick();
    u32 where = emu_where_set(EW_C3D_PRESENT);
    bottom_c3d_frame(); /* the bottom screen's picture and progress bar follow the game (RAM reads only) */
    int r = pvr_c3d_present_inner(force) | g_flip_shown;
    g_emu_where = where;
    g_flip_shown = 0;
    g_c3d_present_ticks += svcGetSystemTick() - t0;
    return r;
}

/* After C3D_FrameBegin: the GPU has finished the previous frame, so nothing
 * it read is busy any more; then the requested screenshot of that frame. */
static void gpu_idle(void) {
    g_gpu_busy = 0;
    for (int i = 0; i < g_ndefer; i++) C3D_TexDelete(&g_tex_defer[i]); /* nothing reads them any more */
    g_ndefer = 0;
    g_flight_verts = g_flight_strips = NULL;
    vert_recycle();
    if (g_shot_req) {
        u64 ts = svcGetSystemTick();
        shot_capture();
        g_c3d_shot_ticks += svcGetSystemTick() - ts;
    }
}

/* GPU time of the frame that just finished (after a C3D_FrameBegin, before gpu_idle clears g_gpu_busy).
 * 0 when no frame with GPU work was submitted since the last sample: the screenshot present with nothing to
 * draw submits an empty frame (present_bottom_only), and C3D_GetDrawingTime would give the frame before it
 * again, counted twice. */
static float gpu_time_sample(void) {
    if (!g_gpu_busy) return 0.0f;
    float d = C3D_GetDrawingTime();
    g_c3d_gpu_ms += d;
    g_c3d_gpu_frames++;
    g_c3d_gpu_us_total += (u64)(d * 1000.0f + 0.5f);
    g_c3d_gpu_samples++;
    if (d > g_sharp_ms) g_sharp_ms = d;
#if HWTEST
    made_ab_sample(d);
    ofs_ab_sample(d);
#endif
#if PVR_GPU_AB
    ab_sample(d);
#endif
    return d;
}

/* ---- the GPU wait ---------------------------------------------------------------------
 * C3D_FrameBegin(0) waits for citro3d's GX queue (the previous frame's memory fills, command list and
 * display transfers) with no deadline: libctru's gxCmdQueueWait(-1) loops on gspWaitForAnyEvent while
 * the queue runs, and the queue counts an entry done only at a completion interrupt (PSC0, PPF, P3D,
 * DMA). A New 3DS run (frame 18381 of the play3b replay) froze for
 * good inside a STARTRENDER write, whose only blocking wait is this one (the present at the game's flip);
 * Azahar runs every GX command at once, so it cannot show it.
 * gpu_frame_begin() is the same wait (a wake at every GSP interrupt, both screens' VBlanks included) with
 * a watch: after GPU_WAIT_LOG_MS one log line says which GX command never completed (and is on the card at
 * once); after GPU_WAIT_KICK_MS one recovery (gpu_kick_queue); then the wait goes on, and the watchdog's
 * hang report has the same facts. The slowest frame the New 3DS drew in that run took 83 ms of GPU time.
 * Both times are the app's own (gpu_waited_ms): Luma's menu stops the app's threads and GSP's, but neither the clock nor
 * the GPU. By the clock, a menu open for two seconds in such a wait looked like a GPU that hangs: a recovery nobody
 * needed, and in 3D the guard switched 3D off for good (tests/gpu_wait_check.c). */
/* citro3d 1.7.1's context: its GX queue is the first member (C3Di_WaitAndClearQueue passes the context to
 * gxCmdQueueWait as the queue). Checked at init (C3D_Init makes it 32 entries), else not used. */
extern u8 __C3D_Context[];
static volatile u64 g_gpu_wait_t0;  /* tick the wait in progress began (0: none), read by the watchdog */
static u32 g_gpu_waits_long, g_gpu_kicks, g_gpu_kicks_ok;

static void gpu_queue_find(void) {
    gxCmdQueue_s *q = (gxCmdQueue_s *)(void *)__C3D_Context;
    g_c3dq = q->entries && q->maxEntries == 32 && q->numEntries <= q->maxEntries ? q : NULL;
}

static const char *gx_cmd_name(u32 id) {
    static const char *const n[6] = {"RequestDma", "ProcessCommandList", "MemoryFill", "DisplayTransfer",
                                     "TextureCopy", "FlushCacheRegions"};
    return (id & 0xFF) < 6 ? n[id & 0xFF] : "unknown";
}

void pvr_c3d_gpu_diag(C3dGpuDiag *d) {
    memset(d, 0, sizeof *d);
    gxCmdQueue_s *q = g_c3dq;
    if (q) {
        d->ok = 1;
        d->entries = q->numEntries;
        d->submitted = q->curEntry;
        d->done = q->lastEntry;
        d->pending_cmd = d->done < d->entries && d->done < q->maxEntries ? q->entries[d->done].data[0] & 0xFF : 0xFF;
    }
    d->right = gspHasGpuRight();
    u64 t0 = g_gpu_wait_t0;
    d->wait_ms = t0 ? (u32)((svcGetSystemTick() - t0) / TICKS_PER_MS) : 0;
    d->waits_long = g_gpu_waits_long;
    d->kicks = g_gpu_kicks;
    d->kicks_ok = g_gpu_kicks_ok;
}

static void gpu_log_wait(const char *what, u32 ms) {
    C3dGpuDiag d;
    pvr_c3d_gpu_diag(&d);
    hwlog_printf("gpu: wait frame %lu: %s after %lu ms: GX queue %s entries %lu submitted %lu done %lu pending %s, gpu right %lu, "
                 "long waits %lu, recoveries %lu (worked %lu)\n",
                 (unsigned long)g_hw_frame, what, (unsigned long)ms, d.ok ? "ok" : "not found", (unsigned long)d.entries,
                 (unsigned long)d.submitted, (unsigned long)d.done, d.pending_cmd == 0xFF ? "none" : gx_cmd_name(d.pending_cmd),
                 (unsigned long)d.right, (unsigned long)d.waits_long, (unsigned long)d.kicks, (unsigned long)d.kicks_ok);
}

/* The stuck frame for offline study, once per run: every GX entry of the queue (8 words; a command list
 * entry holds its address and size, a transfer its buffers) as log lines, and the command list itself in
 * the run folder (gpu_cmdlist.bin: the words the GPU was given, still unchanged in our buffer). From the
 * GPU wait after 1 s, or from the watchdog's hang report while the emulation thread is in the GPU wait
 * (when no GSP event wakes the wait at all, the wait itself never gets there). */
void pvr_c3d_gpu_dump(void) {
    static u32 done;
    gxCmdQueue_s *q = g_c3dq;
    if (!q || __atomic_exchange_n(&done, 1u, __ATOMIC_ACQ_REL)) return;
    int saved = 0;
    for (u32 i = 0; i < q->numEntries && i < q->maxEntries; i++) {
        const u32 *e = q->entries[i].data;
        hwlog_printf("gpu: gx entry %lu %s%s: %08lX %08lX %08lX %08lX %08lX %08lX %08lX %08lX\n", (unsigned long)i,
                     gx_cmd_name(e[0]), i == q->lastEntry ? " (first not done)" : "", (unsigned long)e[0],
                     (unsigned long)e[1], (unsigned long)e[2], (unsigned long)e[3], (unsigned long)e[4],
                     (unsigned long)e[5], (unsigned long)e[6], (unsigned long)e[7]);
        if (!saved && (e[0] & 0xFF) == 1 && e[1] && e[2] && e[2] <= g_c3d_cmdbuf_bytes) {
            saved = hwlog_write_run_file("gpu_cmdlist.bin", (const void *)e[1], e[2]);
            hwlog_printf("gpu: command list %08lX (%lu bytes) %s\n", (unsigned long)e[1], (unsigned long)e[2],
                         saved ? "saved as gpu_cmdlist.bin" : "not saved");
        }
    }
}

/* GPU registers (GSPGPU_ReadHWRegs, offsets from 0x1EB00000): the memory fills (PSC0/1), the transfer engine
 * (PPF), the PICA's interrupt registers (0x0000-0x000F), its command list registers (0x0238-0x023D) and 0x022D (how many
 * finished vertices it keeps), raw, as one line "gpu regs @400000: ... @400C00: ...\n" (a failed read: "rc" and its
 * result). An IPC to GSP: it may block while the GPU is stuck, so the GPU wait reads them only once the recovery was
 * tried, and the watchdog only after its report is on the card. */
void pvr_c3d_gpu_regs(char *buf, u32 cap) {
    static const struct { u32 off, words; } k[5] = {{0x400000, 16}, {0x400C00, 12}, {0x401000, 16}, {0x4018E0, 6}, {0x4018B4, 1}};
    int n = snprintf(buf, cap, "gpu regs");
    for (int i = 0; i < 5 && n > 0 && (u32)n < cap; i++) {
        u32 v[16];
        memset(v, 0, sizeof v);
        Result rc = GSPGPU_ReadHWRegs(k[i].off, v, (u8)(k[i].words * 4));
        if (R_FAILED(rc)) {
            n += snprintf(buf + n, cap - (u32)n, " @%06lX: rc %08lX", (unsigned long)k[i].off, (unsigned long)rc);
            continue;
        }
        n += snprintf(buf + n, cap - (u32)n, " @%06lX:", (unsigned long)k[i].off);
        for (u32 j = 0; j < k[i].words && n > 0 && (u32)n < cap; j++)
            n += snprintf(buf + n, cap - (u32)n, " %08lX", (unsigned long)v[j]);
    }
    if (n > 0 && (u32)n < cap - 1) {
        buf[n] = '\n';
        buf[n + 1] = 0;
    } else if (cap >= 2) {
        buf[cap - 2] = '\n';
        buf[cap - 1] = 0;
    }
}

static void gpu_log_regs(void) {
    static char line[720];
    pvr_c3d_gpu_regs(line, sizeof line);
    hwlog_printf("gpu: %s", line);
}

/* Recovery from a GX command whose completion interrupt never came. libctru counts an entry done at each
 * counted interrupt, whatever its source: the queue is stopped (its next counted interrupt ends it) and
 * given one, a 128-byte memory fill in VRAM submitted to GSP directly, past the queue (PSC0). If only the
 * interrupt was lost (the GPU idle), the next frame begins and the game goes on, a top-screen swap short.
 * If the GPU itself is stuck, GSP runs the fill after the stuck command, so never, and the wait goes on as
 * before (the log and the hang report then show the recovery as tried and not worked). Never earlier than
 * GPU_WAIT_KICK_MS: an interrupt counted for a frame still on the GPU would let the next one overwrite its
 * command buffer. */
static void gpu_kick_queue(void) {
    g_gpu_kicks++;
    if (!g_c3dq || !g_gpu_kick_buf) {
        hwlog_printf("gpu: recovery not possible (queue %s, VRAM buffer %s)\n", g_c3dq ? "ok" : "not found",
                     g_gpu_kick_buf ? "ok" : "none");
        return;
    }
    gxCmdQueueStop(g_c3dq);
    u32 cmd[8] = {0x02, (u32)g_gpu_kick_buf, 0, (u32)(g_gpu_kick_buf + 32), 0, 0, 0, 1u /* start, 16-bit fill */};
    Result rc = gspSubmitGxCommand(cmd);
    hwlog_printf("gpu: recovery: queue stopped, memory fill submitted (rc %08lX)\n", (unsigned long)rc);
}

/* How long the wait has lasted in the app's own time. VBlank wakes it some 120 times a second, so a pause of more than
 * GPU_WAIT_STEP_MS between two wakes means that the app itself was stopped, and counts as no more than that. */
static u32 gpu_waited_ms(u64 *last, u64 *sum) {
    const u64 now = svcGetSystemTick(), d = now - *last, most = (u64)GPU_WAIT_STEP_MS * TICKS_PER_MS;
    *last = now;
    *sum += d < most ? d : most;
    return (u32)(*sum / TICKS_PER_MS);
}

/* C3D_FrameBegin(0), watched (see above). The hardware test marks it and C3D_FrameEnd (hw.h EW_C3D_FBEGIN,
 * EW_C3D_FEND) for the where: line's split of prs; the app's code is as before. */
#if HWTEST
static void gpu_frame_begin_body(void);
static void gpu_frame_begin(void) {
    u32 w = emu_where_set(EW_C3D_FBEGIN);
    gpu_frame_begin_body();
    g_emu_where = w;
}
static void gpu_frame_end(u8 flags) {
    u32 w = emu_where_set(EW_C3D_FEND);
    C3D_FrameEnd(flags);
    g_emu_where = w;
}
static void gpu_frame_begin_body(void) {
#else
#define gpu_frame_end(flags) C3D_FrameEnd(flags)
static void gpu_frame_begin(void) {
#endif
    if (C3D_FrameBegin(C3D_FRAME_NONBLOCK)) return;
    u32 where = emu_where_set(EW_C3D_GPU_WAIT);
    u64 last = svcGetSystemTick(), sum = 0;
    g_gpu_wait_t0 = last;
    int logged = 0, kicked = 0, regs = 0, idle = 0;
    u32 ms = 0;
    for (;;) {
        /* the queue done and C3D_FrameBegin still refusing: a frame already begun (never expected) */
        if (g_c3dq && g_c3dq->lastEntry >= g_c3dq->numEntries && ++idle > 3) {
            hwlog_printf("gpu: wait frame %lu: C3D_FrameBegin refused with the GX queue done (a frame already begun?)\n",
                         (unsigned long)g_hw_frame);
            break;
        }
        gspWaitForAnyEvent(); /* as gxCmdQueueWait itself */
        g_emu_wakes++;
        if (C3D_FrameBegin(C3D_FRAME_NONBLOCK)) break;
        ms = gpu_waited_ms(&last, &sum);
        if (!logged && ms >= GPU_WAIT_LOG_MS) {
            logged = 1;
            g_gpu_waits_long++;
            gpu_log_wait("the GPU has not finished the previous frame", ms);
            pvr_c3d_gpu_dump();
            hwlog_flush(); /* on the card now, in case it never does */
        }
        if (!kicked && ms >= GPU_WAIT_KICK_MS) {
            kicked = 1;
            /* stereo 3D: a pair that has not finished (HOME and sleep run only in aptMainLoop, never inside this
             * wait; g_hw_paused is checked all the same): the guard writes "failed" before the recovery */
            if (g_s3d_prev_pair && !g_hw_paused) s3d_guard_stuck(ms);
            gpu_kick_queue();
            hwlog_flush();
        }
        if (!regs && ms >= GPU_WAIT_KICK_MS + 1000u) {
            regs = 1;
            gpu_log_regs();
            hwlog_flush();
        }
    }
    if (logged) {
        ms = gpu_waited_ms(&last, &sum);
        if (kicked) g_gpu_kicks_ok++;
        gpu_log_wait(kicked ? "frame begun after the recovery" : "frame begun", ms);
    }
    if (kicked) top_fb_lost();
    if (kicked) {
        g_eswap.at = 0; /* the copies of a picture drawn early went with the queue that was given up */
        g_frame_t0 = 0;
    }
    g_gpu_wait_t0 = 0;
    g_emu_where = where;
}

/* The top screen ready for the text console (main.c console_restore; outside a frame). consoleInit presents the top
 * screen's back buffer once, so the mode must be that of the picture in it (s3d_plan.h s3d_still_mode: 800 dots, or 2D
 * for a picture of 400 and for a pair's left eye), and the last picture must have been presented in its own mode before
 * that: an empty frame waits for it, with the watch above, and presents nothing itself. Then the pair flag and the
 * right eye's shot. A start that is not armed has one mode for good. */
void pvr_c3d_stereo_off(void) {
    if (!g_s3d_armed) return;
    gpu_frame_begin();
    gpu_idle();
    top_mode_change(s3d_still_mode(*top_back_pic()), "the console");
    gpu_frame_end(g_c3d_frameend_flush ? GX_CMDLIST_FLUSH : 0);
    g_s3d_pair_shown = 0;
    g_shown_fb_r = NULL;
    g_s3d_lcd = 0;
}

/* Bottom screen inside a C3D frame. src = HUD buffer to draw (-1 = none); dark: g_hud_dark or g_dark_front, of the
 * picture it goes with. Skipped (and redrawn at the next present) when the command buffer is
 * nearly full. Afterwards the PVR program and vertex layout are bound
 * again, so the top pass never sees the text pass's pipeline. */
static void bottom_pass_body(int src, int hud, u32 dark);
static void bottom_pass(int src, int hud, u32 dark) {
    u32 w = emu_where_set(EW_C3D_BOTTOM);
    bottom_pass_body(src, hud, dark);
    g_emu_where = w;
}

static void bottom_pass_body(int src, int hud, u32 dark) {
    if (gpuCmdBufSize - gpuCmdBufOffset < BOTTOM_CMD_WORDS + bottom_c3d_extra_words()) { /* keep C3D_FrameEnd's room */
        bottom_c3d_invalidate();
        return;
    }
    u64 t0 = svcGetSystemTick();
    C3D_AttrInfo ai = *C3D_GetAttrInfo();
    g_bottom_ai = ai; /* draw_hud binds it again after the names */
    g_hud_draw = src;
    /* No HUD buffer while the picture's render left this screen black: a movie between two places, and the moment after it. */
    bottom_c3d_draw(hud ? draw_hud : NULL, hud, !hud && dark);
    C3D_BindProgram(&g_prog);
    C3D_SetAttrInfo(&ai);
    g_c3d_bottom_frames++;
    g_c3d_bottom_ticks += svcGetSystemTick() - t0;
}

/* ---- stereo 3D: a pair --------------------------------------------------------------------------------------------
 * Before a pair (present): the guard's "trying" on the card before the run's first 3D picture with these test keys
 * (s3d_guard.h). 0: no pair (3D stopped or the file could not be written; g_s3d_state says which from now on). */
static int s3d_guard_before_pair(void) {
    if (!g_s3d_armed) return 0;
    S3dGuardAct a;
    /* the keys that change a pair's words: also the look and the cut (more batches, a second vertex buffer); the frame
     * in front is a scissor as the fixed bars are */
    /* the game's pop-out (0), front plane (100) and look (by scene) are fixed now: the same numbers as the earlier
     * keys' defaults, so that a guard file of an earlier build with its own defaults stays "ok" */
    /* the eye bit: beside supersampling the pair is drawn on the plain eye, relinked inside frames, a GPU path plain 3D
     * never takes, so an "ok" of 3D with supersampling off is not taken for it (and the reverse); the wide bit: the same
     * for 3D beside the 800 dots, where the screen's mode changes with the pictures too */
    unsigned combo = s3d_guard_combo(0, 100, g_cfg.stereo_glow, g_cfg.stereo_edge, g_cfg.stereo_list, PVR_S3D_LOOK_K,
                                     g_cfg.stereo_split && g_s3d_split_ok, g_ssaa, g_top800);
    if (!s3d_guard_pair_next(&g_s3e.guard, combo, g_hw_frame, &a)) return 0;
    if (a.op == S3DG_ACT_NONE) return 1;
    s3d_guard_do(&a, "before a 3D picture");
    const int st = g_s3e.guard.st;
    if (st == S3DG_TRYING || st == S3DG_GOOD) return 1;
    g_s3d_state = st == S3DG_NOWRITE ? S3D_NOWRITE : S3D_STOPPED;
    if (g_s3e.guard.drill)
        hwlog_printf("s3d: frame %lu drill: \"trying\" written and left on the card, as a freeze leaves it; no 3D "
                     "this run, the next start comes up with 3D stopped\n", (unsigned long)g_hw_frame);
    else
        hwlog_printf("s3d: frame %lu 3D off for this session: the guard's file could not be written\n",
                     (unsigned long)g_hw_frame);
    return 0;
}

/* gpu_frame_begin, at its recovery point: the frame on the GPU is a pair and has not finished in GPU_WAIT_KICK_MS of
 * the app's own time (no HOME visit or sleep in it). "failed" with a notice; 3D off from now on. */
static void s3d_guard_stuck(u32 ms) {
    if (!g_s3d_armed) return;
    S3dGuardAct a;
    s3d_guard_gpu_stuck(&g_s3e.guard, g_hw_frame, &a);
    if (a.op == S3DG_ACT_NONE) return;
    hwlog_printf("s3d: frame %lu STOPPED: a 3D picture has been on the GPU for %lu ms\n", (unsigned long)g_hw_frame,
                 (unsigned long)ms);
    s3d_guard_do(&a, "gpu wait");
    g_s3d_state = S3D_STOPPED;
}

/* Both eyes of a pair, in one C3D frame and one command list (s3d_pair.h): the pair's program (pvr_gpu3d.v.pica);
 * per eye the colour clear, the target, the scissor after it (citro3d's viewport call disables the scissor), the
 * uniform `eye` (citro3d's copy: sent with the background quad) and draw_frame_gpu, whose citro3d part re-sends every
 * state the raw batches changed before the background quad. The batch words: the left eye's loop (the class vectors,
 * the right eye's for both eyes, sent when the class changes; `stereo` back to zero at the end), then for the right
 * eye a copy of them (stereo_list 1) or its own loop (0; 2 compares the two). What differs between the eyes is only in
 * the preambles: the target (colour and depth buffers), the clear, `eye`, and the scissor (the same for both). Then
 * the 2D program again for everything after the pair (the bottom pass, the next frame). share: the left eye's words
 * (s3d_left_share). */
static void s3d_draw_pair(float px, u32 share) {
    if (!g_s3d_armed) return;
    S3X_ADD(pair);
    const u64 t0 = svcGetSystemTick();
    u64 t1 = t0;
    g_s3e.list = g_cfg.stereo_list;
    g_s3e.keep = BOTTOM_CMD_WORDS + bottom_c3d_extra_words();
    g_s3e.s0 = g_s3e.s1 = NULL;
    g_s3d_left_lim = gpuCmdBuf + gpuCmdBufOffset + share;
    g_s3d_stop = g_nbatches;
    /* never above the full strength the job was cut for (s3d_full_px at its post) */
    px = pvr_s3d_present_px(px, g_s3d_sfull_job);
    /* the job's Zc and P (the look's, or the focus's: final, so menus 0), the ones its classes and cut were made for;
     * P is 0 in the game (no pop-out), so the front plane's factor F does not matter */
    pvr_s3d_vectors(px, +1, g_s3d_zc_job, g_s3d_pop_job, 1.0f, 0, g_s3d_vec);
    /* the left eye: the plain 240x400 target (s3d_left: its own eye target where there is one, which the present has
     * linked to the left output, top_left_link), so a pair sends the same words whatever the flat target is */
    C3D_RenderTarget *const left = s3d_left();
    C3D_BindProgram(g_ofs_rgb ? &g_prog_rgb[1] : &g_prog3d);
    C3D_FVUnifSet(GPU_VERTEX_SHADER, g_unif_stereo, 0.0f, 0.0f, 0.0f, 0.0f); /* citro3d's copy: zero, always */
    for (int eye = 0; eye < 2; eye++) {
        C3D_RenderTarget *tg = eye ? g_target_r : left;
        g_s3d_eye = !eye ? -1 : g_s3e.list == 1 ? S3D_EYE_COPY : 1;
        C3D_FVUnifSet(GPU_VERTEX_SHADER, g_unif_eye, s3d_eye_sign(eye), 0.0f, 0.0f, 0.0f);
        /* colour only (see PVR_CLEAR_BITS): the background quad of draw_frame_gpu rewrites the depth */
        C3D_RenderTargetClear(tg, (C3D_ClearBits)PVR_CLEAR_BITS, 0x000000FFu, 0);
        C3D_FrameDrawOn(tg); /* viewport = the whole target */
        {   /* the picture (both eyes are plain 240x400 targets): the whole width, or config stereo_edge pixels narrower on
             * each side (a test key). The target's long axis runs right to left (the shader's ndc_y = 1 - sx / 200):
             * screen columns [x0, x1) are the scissor's [400 - x1, 400 - x0) */
            int x0, x1;
            pvr_s3d_window(g_top_w, eye ? +1 : -1, g_cfg.stereo_edge, 0, 0, &x0, &x1);
            C3D_SetScissor(GPU_SCISSOR_NORMAL, 0, 400 - (g_top_x0 + x1), 240, 400 - (g_top_x0 + x0));
        }
        draw_frame_gpu();
        if (!eye) t1 = svcGetSystemTick();
    }
    g_s3d_eye = 0;
    C3D_BindProgram(&g_prog);
    const u64 t2 = svcGetSystemTick();
    g_st.s3d_pairs++;
    g_st.s3d_us_left += (float)((double)(t1 - t0) * 1000.0 / (double)TICKS_PER_MS);
    g_st.s3d_us_right += (float)((double)(t2 - t1) * 1000.0 / (double)TICKS_PER_MS);
}

#if HWTEST
/* The top screen's command words of each field (frames.csv's topcmd and topw; topcmd_hash.h says what is left out):
 * the words a top frame put into the command list between topcmd_begin (before its clear and draw) and topcmd_end
 * (before the bottom pass), both eyes of a pair. A field with several top frames hashes them one after another. They
 * count for the field that shows the picture (topcmd_shown), so a run reads the same with present_early on and off. The
 * hash's time is left out of the field's work (g_hw_excl) and summed for the run's end line. */
static u32 g_tc_o0, g_tc_hash = TOPCMD_FNV_BASIS, g_tc_words, g_tc_frames;
static u32 g_tc_pic_h, g_tc_pic_n;     /* the last top frame's hash and words */
static struct { u32 frames, hash; u64 words, ticks; } g_tc_run = {0, TOPCMD_FNV_BASIS, 0, 0};
static inline void topcmd_begin(void) { g_tc_o0 = gpuCmdBufOffset; }
static void topcmd_end(void) {
    const u64 t0 = svcGetSystemTick();
    const u32 o1 = gpuCmdBufOffset;
    const u32 n = o1 > g_tc_o0 ? o1 - g_tc_o0 : 0u;
    g_tc_pic_h = topcmd_hash(TOPCMD_FNV_BASIS, gpuCmdBuf + g_tc_o0, n);
    g_tc_pic_n = n;
    const u64 dt = svcGetSystemTick() - t0;
    g_tc_run.ticks += dt;
    g_hw_excl += dt;
}
static void topcmd_shown(void) {
    const u32 h = g_tc_pic_h, n = g_tc_pic_n;
    g_tc_hash = topcmd_mix(g_tc_hash, h);
    g_tc_words += n;
    g_tc_frames++;
    g_tc_run.hash = topcmd_mix(g_tc_run.hash, h);
    g_tc_run.words += n;
    g_tc_run.frames++;
}
/* main.c, at each field's frames.csv row: this field's hash (0 with no top frame) and words; the field's count resets */
void pvr_c3d_topcmd_take(u32 *hash, u32 *words) {
    *hash = g_tc_frames ? g_tc_hash : 0u;
    *words = g_tc_words;
    g_tc_hash = TOPCMD_FNV_BASIS;
    g_tc_words = g_tc_frames = 0;
}
#define TOPCMD_BEGIN() topcmd_begin()
#define TOPCMD_END() topcmd_end()
#define TOPCMD_SHOWN() topcmd_shown()

/* The run's end (main.c, before end:): the 3D entry points' counts (g_s3x) and what of 3D was made at the start (1 made:
 * the right eye's target, the class buffer, the 3D program, the cut's working memory, the cull hook installed; at the
 * line's end the plain left eye beside the flat target, the left output's relinks to or from it, the changes of the
 * screen's mode by the mode they went to, those that waited for the screen, and the strength's samples held at the
 * slider's bottom end), then the top command words' summary over the run. Every build prints both lines, a build
 * without 3D code with code 0 and every count 0, so that runs of either kind compare field for field
 * (tools/reports/hwlog.py). */
void pvr_c3d_s3d_entries_line(void) {
    const int code = 1, right = g_target_r != NULL, cls = g_s3d_cls != NULL, prog = g_dvlb3d != NULL,
              work = g_s3d_work != NULL, hook = g_ta_cull_xpad == s3d_cull_xpad;
    hwlog_printf("s3d: entries code %d made right %d cls %d prog %d work %d hook %d post %lu postrun %lu cull %lu sample %lu"
                 " classify %lu focus %lu cut %lu pair %lu copy %lu unpair %lu mode %lu gread %lu gwrite %lu eye %d"
                 " relink %lu to2d %lu to3d %lu to800 %lu lcdwait %lu dwell %lu\n",
                 code, right, cls, prog, work, hook, (unsigned long)g_s3x.post, (unsigned long)g_s3x.postrun,
                 (unsigned long)g_s3x.cull, (unsigned long)g_s3x.sample, (unsigned long)g_s3x.classify,
                 (unsigned long)g_s3x.focus, (unsigned long)g_s3x.cut, (unsigned long)g_s3x.pair, (unsigned long)g_s3x.copy,
                 (unsigned long)g_s3x.unpair, (unsigned long)g_s3x.mode, (unsigned long)g_s3x.gread,
                 (unsigned long)g_s3x.gwrite, g_target_eye != NULL, (unsigned long)g_left_relinks,
                 (unsigned long)g_s3x.to2d, (unsigned long)g_s3x.to3d, (unsigned long)g_s3x.to800,
                 (unsigned long)g_s3x.lcdwait, (unsigned long)g_s3x.dwell);
    hwlog_printf("topcmd: end frames %lu words %llu hash %08lX ms %.1f\n", (unsigned long)g_tc_run.frames,
                 (unsigned long long)g_tc_run.words, (unsigned long)g_tc_run.hash,
                 (double)g_tc_run.ticks / (double)TICKS_PER_MS);
}
#else
#define TOPCMD_BEGIN() ((void)0)
#define TOPCMD_END() ((void)0)
#define TOPCMD_SHOWN() ((void)0)
#endif /* HWTEST */
/* No new top frame: redraw the bottom screen alone if it needs it (fps
 * text, HOME menu), and, when a picture in 3D is taken back (the slider
 * pulled down), present the top once more. Never waits for the GPU:
 * if it is busy, the next present tries again. capture (a screenshot is
 * pending): waits for the GPU and captures what is on screen (gpu_idle), the
 * top keeping its picture. Returns 0 (nothing new on the top screen). */
static int present_bottom_only(int capture) {
    int src = g_hud_shown, hud = src >= 0 && g_hud_nb[src] > 0;
    int want = bottom_c3d_wants_frame(0, hud, hud ? g_hud_key[src] : 0, hud ? g_hud_key_tex[src] : 0);
    /* the top shows a picture in 3D and the strength is 0 now (the slider pulled down while nothing new is rendered):
     * it is presented again, flat (two pictures with the barrier off would show double); not from a target that a picture
     * drawn early and dropped has been drawn over: then the next picture brings the change */
    const int unpair = g_s3d_pair_shown && !g_early.over && !(s3d_sample() > 0.0f);
    if (capture) {
        u64 tw = svcGetSystemTick();
        gpu_frame_begin();
        g_c3d_wait_ticks += svcGetSystemTick() - tw;
    } else if ((!want && !unpair) || !C3D_FrameBegin(C3D_FRAME_NONBLOCK)) return 0;
    {
        float d = gpu_time_sample();
        if (g_s3d_prev_pair && d > 0.0f) { /* the sample of the pair submitted before, taken here: counted all the same */
            g_st.s3d_presents++;
            g_st.s3d_ms_sum += d;
            if (d > g_st.s3d_ms_max) g_st.s3d_ms_max = d;
            g_st.s3d_px = g_s3d_prev_px;
            s3d_guard_pair_finished();
        }
        g_s3d_prev_pair = 0; /* that sample was taken */
    }
    gpu_idle();
    int redrawn = 0;
    if (unpair) {
        S3X_ADD(unpair);
        /* The frame drawn again with one eye, exactly as a 2D frame (draw_frame_gpu, g_s3d_eye 0), when
         * nothing since its present can have changed what it draws: no render posted (its batches, index buffer,
         * uniforms and the textures it samples are as they were: every batch build and texture decode comes from a
         * render), and the TA has not captured since (g_s3d_touched: no vertex array allocated, so no texture
         * evicted for one either, and the pair's array never asked about, so its context was not captured into).
         * The case it is for: the slider pulled down with the Menu open (no field runs) under present=now, or in the
         * present-now mode after missed flips; with present=flip a render is held then, and pvr_c3d_present_inner
         * shows that one with one eye instead (unpair_held), and this redraw is for when none is held. It is drawn
         * where s3d_show says for a render built for 3D with the strength at 0: at 800 dots on the flat target, shown
         * at 800 dots. Else (or with stereo_redraw 0) no clear, no draw: the left eye's target keeps its picture, a few
         * pixels aside, and C3D_FrameEnd transfers it again, shown at 400 dots (s3d_show_left). */
        const S3dTop top = top_kinds();
        const int again = g_cfg.stereo_redraw && g_renders == g_s3e.shown_renders && !g_pending && !g_rj_open &&
                          g_frame_verts == g_s3d_shown_verts && !g_s3d_touched && g_nbatches > 1;
        const S3dShow w = again ? s3d_show(&top, 0, 1, 0) : s3d_show_left(&top);
        C3D_RenderTarget *const target = w.on_eye ? g_target_eye : g_target;
        top_left_link(target);
        top_pic_mode(w.mode, again ? "slider down, drawn again" : "slider down, the left eye's picture");
        if (again) {
            TOPCMD_BEGIN();
            C3D_RenderTargetClear(target, (C3D_ClearBits)PVR_CLEAR_BITS, 0x000000FFu, 0);
            C3D_FrameDrawOn(target);
            C3D_SetScissor(GPU_SCISSOR_NORMAL, 0, g_top_x0 * w.sc.sx, 240 * w.sc.sy, (g_top_x0 + g_top_w) * w.sc.sx);
            g_build ^= 1; /* the present flipped it after drawing this frame: its buffers are the other set */
            draw_frame_flat();
            TOPCMD_END();
            g_build ^= 1;
            g_flight_verts = g_frame_verts; /* the GPU reads them again (gpu_idle cleared it) */
            g_flight_strips = g_frame_strips;
            TOPCMD_SHOWN();
            g_s3e.redraws++;
            redrawn = 1;
        } else C3D_FrameDrawOn(target);
        g_s3d_shown_verts = NULL;
        g_shown_fb = gfxGetFramebuffer(GFX_TOP, GFX_LEFT, NULL, NULL);
        g_shown_dots = w.mode == TOP_MODE_WIDE ? 2 : 1;
    }
    /* The HUD drawn is that of the frame on the top screen (g_hud_shown), with the fog uniforms its top present
     * left in citro3d. Its textures are the cache's slots as they are now: with present=flip a render may be
     * held (rendered, not yet shown), and its get_tex calls may already have re-decoded a slot the shown HUD
     * samples (in place, when the GPU is idle), so this redraw can show the older HUD with newer texels until
     * the held render's flip redraws the bottom screen with its own HUD. Not deferred: it needs a rewrite of
     * a HUD texture between two renders and a text or HOME redraw in that window, for one bottom frame; and a
     * render can stay held for a long time (the game stopped rendering), which would freeze the fps text and
     * the HOME menu redraw for as long. */
    if (want) {
        bottom_pass(src, hud, g_dark_front);
        g_early.lost = 1; /* a picture drawn early has its bottom picture on the same target (early_show) */
    }
    gpu_frame_end(g_c3d_frameend_flush ? GX_CMDLIST_FLUSH : 0); /* the bottom target (if drawn) is transferred, and the
                                                                 * top one when a picture in 3D is taken back */
    if (unpair) {
        g_s3d_pair_shown = 0;
        g_shown_fb_r = NULL;
        s3d_log_state(0.0f);
    }
    if (want || redrawn) { /* a redraw samples the frame's textures again: in flight as at its present */
        g_gpu_busy = 1;
#if HWTEST
        g_made_ab.sub = 0; /* nor to a side of mipmake_ab */
        g_ofs_ab.sub = 0;  /* nor of colofs_ab */
#endif
#if PVR_GPU_AB
        memset(&g_ab.sub, 0, sizeof g_ab.sub); /* a bottom-only frame belongs to no window */
#endif
    }
    return 0;
}

#if HWTEST
/* "gpu: flush" lines, every FLUSH_LOG_EVERY top presents: what the cache flushes cost on the emulation thread
 * (c3d_flush: calls and ticks since the previous line), whichever method flush chose. */
#define FLUSH_LOG_EVERY 600
static void flush_log(void) {
    static u32 n, calls0;
    static u64 ticks0;
    if (++n < FLUSH_LOG_EVERY) return;
    n = 0;
    u32 calls = g_c3d_flush_calls - calls0;
    double ms = (double)(g_c3d_flush_ticks - ticks0) / (double)TICKS_PER_MS;
    calls0 = g_c3d_flush_calls;
    ticks0 = g_c3d_flush_ticks;
    if (g_rj_async) rj_log("periodic");
    hwlog_printf("gpu: flush frame %lu method %s calls %lu total %.2f ms avg %.1f us over %d presents (svc failures %lu)\n",
                 (unsigned long)g_hw_frame, g_c3d_flush_svc ? "svc" : "ipc", (unsigned long)calls, ms,
                 calls ? ms * 1000.0 / calls : 0.0, FLUSH_LOG_EVERY, (unsigned long)g_c3d_flush_fails);
}
#endif

/* The GPU time of the picture drawn before, once the chip is done with it (just after a C3D_FrameBegin) */
static void top_time_sample(void) {
    float d = gpu_time_sample();
    g_st.draw_ms_sum += d;
    if (d > g_st.draw_ms_max) g_st.draw_ms_max = d;
    if (g_s3d_prev_pair && d > 0.0f) { /* the sample of the pair submitted before (both eyes) */
        g_st.s3d_presents++;
        g_st.s3d_ms_sum += d;
        if (d > g_st.s3d_ms_max) g_st.s3d_ms_max = d;
        g_st.s3d_px = g_s3d_prev_px;
        s3d_guard_pair_finished(); /* "ok" after four */
    }
}

/* The top picture p is on its way to the screens: its mode is set (top_pic_mode), and its copy into the back buffer comes
 * after this, in C3D_FrameEnd or in early_copy. From here on it is the picture the screens show. */
static void top_shown(const TopPic *p) {
    g_shown_fb = gfxGetFramebuffer(GFX_TOP, GFX_LEFT, NULL, NULL);
    g_shown_dots = p->mode == TOP_MODE_WIDE ? 2 : 1;
    /* the right eye's buffer only in a pair frame, after gfxSet3D(true) (in 2D mode libctru gives the left one) */
    g_shown_fb_r = p->pair ? gfxGetFramebuffer(GFX_TOP, GFX_RIGHT, NULL, NULL) : NULL;
    TOPCMD_SHOWN();
    g_shown_fb_path = p->use_fb;
    g_last_fb_path = p->use_fb;
    g_s3d_pair_shown = p->in3d;
    g_early.over = 0;
    g_dark_front = g_hud_dark;
    g_hud_shown = p->hud ? g_hud_build : -1; /* the GPU reads it now; the next render fills the other */
    g_hud_build ^= 1;
    g_st.presents++;
    if (!p->use_fb) { /* STARTRENDER to here; the end of the render's own field counts 0 */
        const u32 now = (u32)dc_stats()->frames;
        g_st.lat_sum += (g_in_flip ? now : now - 1) - g_pend_field;
        g_st.lat_n++;
    }
}

/* ---- drawn early, shown in turn (config present_early) ---------------------------------------------------------------
 * A Dreamcast draws a picture from its STARTRENDER on and has it ready long before the game flips to it, at its next
 * STARTRENDER. Here the chip used to begin only at that flip, so the picture came to the screen later by the whole time
 * of its drawing (the commands' and the chip's). Now a held render is drawn before its flip, as soon as its build is
 * done and the chip has finished the picture before: at the game's step wait (pvr_c3d_step_wait: between the two logic
 * steps of a picture), at the end of a field, or with 3 before every eighth polygon of the next picture (early_poly: they
 * are all in the first step), whichever finds both first. Drawn, not shown: the C3D frame ends without a copy
 * (early_hold), and the picture stays on its drawing targets until the game's flip comes by the rules of flip_at_render.
 * Then only its copies are left to do, behind the drawing if the chip is still at it (early_pic.h), and the screens
 * change to it. So nothing is shown that a Dreamcast does not show, and nothing sooner; a picture that the game never
 * flips to is dropped unseen (at the start of a scene the game holds one for half a second).
 * One picture at a time is drawn ahead, and nobody waits for the chip on its account. What a present does goes with
 * either half: with the drawing the buffers, the textures, the vertices and the clock of the chip; with the show what the
 * screens show (top_shown), with the mode of the top screen.
 * The bottom screen's picture is drawn with it and shown with it. While it waits, the bottom screen may want a frame of
 * its own (the Menu, a line of text after a while: bottom_c3d_wants_frame): that is drawn as ever, with the HUD of the
 * picture on the screen, over the same target. The picture drawn early then gets its bottom screen anew when it is shown
 * (lost: early_show makes a frame of it, and waits for the chip as every flip did before). */
static void early_drop(void) {
    if (!g_early.on) return;
    g_early.on = 0;
    g_early.over = 1;
    if (g_early.bottom) bottom_c3d_hold_end(0);
}
/* It is a held render again, as if it had not been drawn: 1. 0: it stays as it is, as its vertices may be the TA's again (a
 * frame has begun since, and the chip no longer counts as reading them). */
static int early_undo(void) {
    if (!g_flight_verts || g_flight_verts != g_frame_verts) return 0;
    early_drop();
    g_pend_verts = g_flight_verts;
    g_pend_strips = g_flight_strips;
    g_build ^= 1; /* the drawing flipped it: its buffers are the other set */
    g_pending = g_held = 1;
    g_ta_poly_ask = g_early_mode >= 3;
    return 1;
}
/* The HOME Menu, sleep and the console at the end (main.c, between two fields): the targets lie in video memory, which the
 * system uses then. The picture is drawn again after it, or given up: then the one on the screen stays until the next. */
void pvr_c3d_early_undo(void) {
    if (g_early.on && !early_undo()) early_drop();
    g_early.over = 1; /* a picture in 3D on the screen is not taken from them again either (present_bottom_only) */
}

/* May the held picture be drawn now, before its turn? Its build is done and the chip is free: then the frame it is drawn
 * in has begun. Never waits. */
static int early_ready(void) {
    if (!g_early_mode || !g_pending || !g_held || bottom_c3d_wants_now()) return 0;
    /* a picture in 3D is on the screen and the slider is down: the present at the field's end shows the held one flat */
    if (UNLIKELY(g_s3d_pair_shown) && !(s3d_sample() > 0.0f)) return 0;
    if (g_rj_open) {
        if (render_job_busy()) {
            g_early_no = EARLY_NO_JOB;
            return 0;
        }
        rj_join();
        if (!g_pending) return 0; /* the job could not build it */
    }
    if (C3D_FrameBegin(C3D_FRAME_NONBLOCK)) return 1;
    g_early_no = EARLY_NO_CHIP;
    return 0;
}

/* Before the C3D_FrameEnd of the frame that drew it: citro3d copies the targets that were drawn on in the frame and swaps
 * their screens, so none of them may count as drawn on. */
static void early_hold(C3D_RenderTarget *target, const TopPic *p) {
    g_early.pic = *p;
    g_early.left = target;
    g_early.right = p->pair ? g_target_r : NULL;
    target->used = false;
    if (g_early.right) g_early.right->used = false;
    g_early.bottom = bottom_c3d_hold();
    g_early.lost = 0;
    g_early.on = 1;
}

/* Its turn has come. */
static void early_show(void) {
    const TopPic *const p = &g_early.pic;
    const u64 t0 = g_in_flip ? g_flip_t0 : 0;
    g_early.on = 0;
    g_st.early++;
    g_st.early_ready += (u32)gxq_idle(g_c3dq);
    const int own = g_early.lost || (u32)g_c3dq->numEntries + EARLY_COPIES > g_c3dq->maxEntries;
    if (UNLIKELY(own)) { /* a frame of its own, without anything drawn for the top screen */
        const u64 tw = svcGetSystemTick();
        gpu_frame_begin(); /* waits until the GPU has finished it */
        g_c3d_wait_ticks += svcGetSystemTick() - tw;
        top_time_sample();
        gpu_idle();
        g_s3d_prev_pair = 0; /* that sample was taken */
        if (g_early.bottom) bottom_c3d_hold_end(0); /* its pass anew */
    } else if (g_shot_req) { /* of the picture before it, which is whole: this one's drawing began after its copies */
        const u64 ts = svcGetSystemTick();
        shot_capture();
        g_c3d_shot_ticks += svcGetSystemTick() - ts;
    }
    top_pic_mode(p->mode, p->why);
    if (LIKELY(!own)) {
        top_shown(p);
        early_copy(g_c3dq, g_early.left, g_early.right, g_early.bottom, t0);
        if (g_early.bottom) bottom_c3d_hold_end(1);
        return;
    }
    C3D_FrameDrawOn(g_early.left); /* C3D_FrameEnd copies the targets named in the frame */
    if (g_early.right) C3D_FrameDrawOn(g_early.right);
    if (bottom_c3d_wants_frame(1, p->hud, p->hud ? g_hud_key[g_hud_build] : 0, p->hud ? g_hud_key_tex[g_hud_build] : 0))
        bottom_pass(g_hud_build, p->hud, g_hud_dark);
    top_shown(p);
    g_frame_t0 = t0;
    gpu_frame_end(g_c3d_frameend_flush ? GX_CMDLIST_FLUSH : 0);
    g_gpu_busy = 1;
}

/* A top picture drawn, and shown unless early (below) */
static int present_draw(int use_fb, int fresh, int unpair_held, int early);

/* The game waits for its second logic step (fast.h g_fast_step_hook; inside sh4_run): the first one is done, with all of
 * the next picture's drawing work, and the chip has had the time of it for the picture on the screen. */
void pvr_c3d_step_wait(void) {
    if (!g_pending || !g_held) return;
    const int fpu = sh4_fpu_host_begin(); /* as ta_start_render */
    hw_pmuph_mark(PP_EMU);
    const u64 t0 = svcGetSystemTick();
    const u32 where = emu_where_set(EW_C3D_FLIP);
    if (early_ready()) present_draw(0, 1, 0, 1);
    g_emu_where = where;
    const u64 dt = svcGetSystemTick() - t0;
    g_c3d_flip_ticks += dt;    /* a present inside sh4_run, as a flip's */
    g_c3d_present_ticks += dt;
    g_prof_exact += dt;
    hw_pmuph_mark(PP_REN);
    sh4_fpu_host_end(fpu);
}
/* The game begins a polygon of the next picture (core ta.h g_ta_poly_hook, present_early 3; every eighth of the 400 to 900
 * in its first step), and a held picture waits undrawn. A question costs a look at the job and at the chip's queue. The
 * first that finds both done draws the picture, or something else is in the way (the Menu, the slider): the step wait asks
 * again. */
static void early_poly(void) {
    if (g_pending && g_held) {
        if ((g_rj_open && render_job_busy()) || !gxq_idle(g_c3dq)) return;
        pvr_c3d_step_wait();
    }
    g_ta_poly_ask = 0;
}
int pvr_c3d_early_mode(void) { return g_early_mode; }

static int pvr_c3d_present_inner(int force) {
    u32 now = (u32)dc_stats()->frames;
    /* the VRAM framebuffer when the game has not rendered for a while (boot screens, pictures the CPU
     * draws), never at a flip, and with present=flip not while FB_R_SOF1 shows one of our renders */
    int use_fb = !g_in_flip && (g_renders == 0 || now - g_last_render_frame > 30);
    if (use_fb && g_renders && g_cfg.present && fb_is_render()) use_fb = 0;
    if (g_early.on) { /* the held render is drawn already: shown at its flip, or here by the rules below for a held one */
        const int named = !g_in_flip && (*holly_reg_ptr(0x005F8050u) & 0x00FFFFFCu) == g_pend_w1;
        const int flat = (UNLIKELY(g_s3d_pair_shown) || UNLIKELY(g_early.pic.in3d)) && !(s3d_sample() > 0.0f);
        if (use_fb) early_drop();
        else if (UNLIKELY(flat) && g_early.pic.in3d && early_undo()) {
            /* the slider went down since: held as before, and drawn again with one eye */
        } else if (g_in_flip || named || (flat && g_s3d_pair_shown)) {
            g_st.flips += named;
            early_show();
            return 1;
        }
    }
    /* a render to show now: one not held for the game's flip, or the held one at its flip */
    int fresh = g_pending && (!g_held || g_in_flip);
    /* A held render whose buffer the live FB_R_SOF1 names is on the TV already (the game pointed the display at
     * it without starting another render, or renders single-buffered: FB_R_SOF1 == FB_W_SOF1): shown now, as at
     * a flip, instead of the older picture staying until the next STARTRENDER. Not a render hook's present
     * (g_in_flip: the held render is shown there anyway). SA's double buffering points FB_R_SOF1 at a render only
     * just before the next STARTRENDER (see flip_at_render), so this fires for it only when a field ends between
     * that write and the STARTRENDER (3 renders in the 31,835 fields of play3b), a field or two before the flip. */
    if (g_pending && !fresh && !use_fb && (*holly_reg_ptr(0x005F8050u) & 0x00FFFFFCu) == g_pend_w1) {
        fresh = 1;
        g_st.flips++;
    }
    /* Stereo 3D: the top shows a picture in 3D and the strength is 0 now (the slider pulled down) while a render is
     * held for the game's flip. With present=flip that is the usual state: the pair was presented at the next render's
     * STARTRENDER (flip_at_render), and that next render is held from then on, so the top would keep the pair's left
     * eye, a few pixels aside, for as long as no render comes (the Menu open). The held render is shown now instead,
     * with one eye (main's 2D draw: px is 0 below), one render earlier than the Dreamcast's flip; the next STARTRENDER
     * then finds nothing pending. Sampling here and again below is safe: the strength is the same for the same slider
     * (the filter moves only on a change of 0.2 px or more), or it comes back between the two when the hold at the
     * slider's bottom end runs out (s3d_held), and then the held render is shown as the second reading says.
     * Counted in g_s3e.redraws. stereo_redraw 0: the old way (present_bottom_only keeps the left eye). */
    int unpair_held = 0;
    if (UNLIKELY(g_s3d_pair_shown) && g_pending && !fresh && !use_fb && g_cfg.stereo_redraw && !(s3d_sample() > 0.0f)) {
        fresh = 1;
        unpair_held = 1;
    }
    /* A frame about to be drawn (or the framebuffer view, which writes the index buffer's background quad) needs the
     * render job done and its result applied (rule 12); a job that could not build dropped its frame. A bottom-only
     * redraw reads the shown HUD buffer only and does not wait. */
    if (g_rj_open && (use_fb || fresh)) {
        rj_join();
        if (!g_pending) fresh = 0;
    }
    /* A frame is drawn once: its vertices belong to the TA again afterwards.
     * Nothing new with a screenshot pending (also forced, at the end of a
     * hardware-test run): wait for the GPU and capture what is on screen,
     * submitting no top frame, so the screen keeps its picture. */
    (void)force;
    if (use_fb || fresh) return present_draw(use_fb, fresh, unpair_held, 0);
    if (early_ready()) return present_draw(0, 1, 0, 1); /* the held one, before its turn */
    return present_bottom_only(g_shot_req);
}

/* The top picture is drawn, a render's (fresh) or the framebuffer view (use_fb), and the bottom screen's with it; returns
 * 1 when it is shown too. early: the held render before its turn, in the frame that early_ready began: drawn, and kept
 * for early_show (returns 0). */
#if HWTEST
#include "earlydepth.h" /* config earlydepth, earlydepth_grab: the probe of the chip's early depth test */
#endif

static int present_draw(int use_fb, int fresh, int unpair_held, int early) {
    int hud = !use_fb && g_hud_nb[g_hud_build] > 0; /* HUD of the frame drawn now */

    /* No SYNCDRAW: at emulation speed far below 60 fps the vsync wait is pure
     * loss; vertex/index buffers are double-buffered. */
    u64 tw = 0; /* a picture drawn before its turn has waited for nobody */
    if (!early) {
        tw = svcGetSystemTick();
        gpu_frame_begin(); /* waits until the GPU has finished the previous frame */
        tw = svcGetSystemTick() - tw;
        g_c3d_wait_ticks += tw;
        if (g_in_flip && g_early_mode) { /* why this one was not drawn early */
            g_st.early_nojob += g_early_no == EARLY_NO_JOB;
            g_st.early_nochip += g_early_no == EARLY_NO_CHIP;
        }
    }
    g_emu_where = EW_C3D_DRAW; /* the callers put it back */
    top_time_sample();
    sharp_room(tw); /* config texsharp: never at the game's expense */
    gpu_idle();
    /* Stereo 3D: the strength now; a pair when the frame is a render that was classified at its post
     * and has a batch that moves. A classified render in which nothing moves (a menu, a fade) is drawn with one eye and
     * shown in 3D mode all the same: libctru gives both eyes that picture (the right target is not used), and the
     * screen does not switch at a fade. Strength 0: main's one-eye frame. */
    float px = s3d_sample();
    int pair = !use_fb && fresh && g_s3d_job && g_s3d_moved > 0 && px > 0.0f;
    u32 share = 0;
    if (UNLIKELY(pair)) {
        /* the left eye's share of the command buffer; none (a buffer nearly full): this frame has one eye */
        share = s3d_left_share(gpuCmdBufSize - gpuCmdBufOffset, BOTTOM_CMD_WORDS + bottom_c3d_extra_words());
        pair = share > 0 && s3d_guard_before_pair(); /* the guard: "trying" on the card before the first one */
    }
    /* a pair is shown never above the full strength its job was cut for (s3d_draw_pair takes the same clamp): from
     * here on px is that shown strength, so the log lines and g_st.s3d_px name what the picture really had */
    if (pair) px = pvr_s3d_present_px(px, g_s3d_sfull_job);
    if (UNLIKELY(unpair_held) && !pair) g_s3e.redraws++; /* the held render shown with one eye at an unpair (above) */
    if (UNLIKELY(pair && !g_s3d_first_pair)) {
        /* The run's first two-eye picture is the first time the raw uniform writes reach the GPU: the log is on the
         * card before it, so that a GPU that hangs on it leaves a log that says how far the run got. */
        g_s3d_first_pair = 1;
        hwlog_printf("s3d: frame %lu first 3D picture next (px %.2f slider %.2f list %d): log flushed before it\n",
                     (unsigned long)g_hw_frame, (double)px, (double)g_s3d_slider, g_cfg.stereo_list);
        hwlog_flush_all();
    }
    s3d_log_state(px);
    if (g_frame_strips && UNLIKELY(!g_idx_first) && !use_fb) {
        /* stripidx: with this picture the chip is told for the first time of the arena's vertices (cmd_src). One that does
         * not take their layout stops at it, so the log is on the card before it, as before the first 3D picture */
        g_idx_first = 1;
        hwlog_printf("c3d: frame %lu first picture drawn by index next (stripidx %d): log flushed before it\n",
                     (unsigned long)g_hw_frame, stripidx_now());
        hwlog_flush_all();
    }
    /* Where this picture goes (s3d_plan.h s3d_show): its target, that target's scale and the screen's mode, asked once.
     * A render whose build was made for 3D (classified at its post: the slider up; a pair always is one) goes to the
     * plain eye, as a pair or with one eye, in 3D mode; every other picture (a render built with the slider down, the
     * framebuffer view) to g_target exactly as without 3D, at 800 dots in the wide mode. Without the eye target
     * (top800 0 without supersampling, or not armed) everything is on g_target, as ever. */
    const S3dTop top = top_kinds();
    const S3dShow w = s3d_show(&top, use_fb, g_s3d_job, px > 0.0f);
    /* at 800 dots a picture in 3D mode, with one eye too, is taken back like a pair when the slider goes down while
     * nothing new is rendered (present_bottom_only) */
    const int in3d = pair || (g_top800 && w.mode == TOP_MODE_3D);
    C3D_RenderTarget *target = w.on_eye ? g_target_eye : g_target;
    S3dScale sc = w.sc;
    u32 clear_bits = PVR_CLEAR_BITS;
    g_ofs_rgb = g_rgb_ok;
#if HWTEST
    g_made_hide = g_cfg.mipmake_ab && !use_fb && (g_made_ab.pics++ / (u32)g_cfg.mipmake_ab & 1u);
    if (g_cfg.colofs_ab && !use_fb) g_ofs_rgb = g_rgb_ok && !(g_ofs_ab.pics++ / (u32)g_cfg.colofs_ab & 1u);
#endif
#if PVR_GPU_AB
    ab_begin_frame((u32)dc_stats()->frames, !use_fb && fresh);
    if (g_ab.knob == AB_SSAA_OFF && target == g_target) { /* the flat target without supersampling, plain transfer */
        target = g_target_lo;
        sc = s3d_scale(0, g_top800, 0);
    }
    if (g_ab.knob == AB_CLEAR_ALL) clear_bits = C3D_CLEAR_ALL;
#endif
    const TopPic pic = {w.mode, pair ? "a pair" : use_fb ? "the framebuffer view" : !g_s3d_job ? "flat"
                                : w.mode == TOP_MODE_3D ? "one picture for both eyes" : "slider down",
                        (u8)pair, (u8)in3d, (u8)hud, (u8)use_fb};
    top_left_link(target); /* inside the frame: no wait for the GX queue (citro3d's inFrame) */
    if (!early) top_pic_mode(pic.mode, pic.why);
    TOPCMD_BEGIN(); /* the hardware test's hash of the top frame's command words (from here to the bottom pass) */
    if (UNLIKELY(in3d)) { /* for the redraw when it is taken back (present_bottom_only) */
        g_s3e.shown_renders = g_renders;
        g_s3d_shown_verts = g_frame_verts;
        /* a release of the frame's own array asked between its post and now (a capture into its context while it
         * was pending) was deferred and is recycled at the next C3D_FrameBegin: no redraw from it then */
        g_s3d_touched = vert_deferred(g_frame_verts);
    }
    if (UNLIKELY(pair)) {
        s3d_draw_pair(px, share); /* both eyes, the left on target; never the framebuffer view */
        g_inflight_use = g_render_use ? g_render_use : 1;
    } else {
    /* One eye: the 2D app's calls, as they are in main (the lines below are main's) */
    /* colour only (see PVR_CLEAR_BITS): the background quad of draw_frame_gpu rewrites the depth */
#if PVR_GPU_AB
    if (g_ab.knob != AB_CLEAR_NONE)
#endif
        C3D_RenderTargetClear(target, (C3D_ClearBits)clear_bits, 0x000000FFu, 0);
    C3D_FrameDrawOn(target); /* viewport = the whole target: clip space is the same at either size */
    /* the picture: 320x240 at x 40 (4:3) or the whole screen (stretch), in this target's pixels */
    C3D_SetScissor(GPU_SCISSOR_NORMAL, 0, g_top_x0 * sc.sx, 240 * sc.sy, (g_top_x0 + g_top_w) * sc.sx);

    if (use_fb) {
        draw_framebuffer();
        g_inflight_use = 0; /* no cached texture in this frame */
        g_st.fb_frames++;
    } else {
        draw_frame_flat();
        g_inflight_use = g_render_use ? g_render_use : 1;
#if HWTEST
        if (UNLIKELY(g_cfg.earlydepth_ngrab)) ed_grab();
#endif
    }
    }
    TOPCMD_END();
    /* Bottom screen in the same frame: when the HUD changed, appeared or vanished (a change of its textures alone,
     * the timer's hundredths, only every config bottom_redraw-th picture), or when the text changed. */
    if (g_dark_front && !g_hud_dark && !hud) bottom_c3d_invalidate(); /* bright at once, without a fade-in */
#if PVR_GPU_AB
    if (bottom_c3d_wants_frame(1, hud, hud ? g_hud_key[g_hud_build] : 0, hud ? g_hud_key_tex[g_hud_build] : 0) && g_ab.knob != AB_BOTTOM_OFF) bottom_pass(g_hud_build, hud, g_hud_dark);
#else
    if (bottom_c3d_wants_frame(1, hud, hud ? g_hud_key[g_hud_build] : 0, hud ? g_hud_key_tex[g_hud_build] : 0)) bottom_pass(g_hud_build, hud, g_hud_dark);
#endif
    if (early) early_hold(target, &pic);
    else {
        top_shown(&pic);
        g_frame_t0 = g_in_flip ? g_flip_t0 : 0;
    }
    /* GX_CMDLIST_FLUSH (config frameend_flush 1, the default): only the
     * command list is flushed; vertices, indices and textures are flushed
     * when they are written. 0: citro3d flushes the whole linear heap from
     * the CPU cache every frame (costly on hardware). */
    gpu_frame_end(g_c3d_frameend_flush ? GX_CMDLIST_FLUSH : 0);
    g_gpu_busy = 1;
    g_s3d_prev_pair = pair;
    g_s3d_prev_px = px;
    if (!in3d) g_s3d_shown_verts = NULL; /* nothing in 3D on the top screen: nothing to take back */
#if HWTEST
    g_made_ab.sub = (u8)(!g_cfg.mipmake_ab || use_fb ? 0 : 1 + g_made_hide);
    g_ofs_ab.sub = (u8)(!g_cfg.colofs_ab || !g_rgb_ok || use_fb ? 0 : 2 - g_ofs_rgb);
#endif
#if PVR_GPU_AB
    g_ab.sub = g_ab.cur; /* the frame on the GPU: its GPU time (the next C3D_FrameBegin) belongs to this window */
#endif
    g_flight_verts = use_fb ? NULL : g_frame_verts;
    g_flight_strips = use_fb ? NULL : g_frame_strips;
    g_pend_verts = g_pend_strips = NULL;
    g_build ^= 1;
    {
        float u = C3D_GetCmdBufUsage();
        if (u > g_st.cmdbuf_max) g_st.cmdbuf_max = u;
    }
#if HWTEST
    flush_log();
#endif
    g_pending = 0; /* a held render the framebuffer view replaced is dropped with it */
    g_held = 0;
    return !early;
}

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
 * Not handled yet: modifier volumes, vertex fog, user tile clips, render-to-texture.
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
 * Supersampling (config ssaa, default on for the New 3DS): the top target is
 * 480x800, twice the 240x400 screen in both directions, and the display
 * transfer averages each 2x2 block (GX_TRANSFER_SCALE_XY) into the screen,
 * so the game's 640x480 picture is rendered at its own resolution and thin
 * strokes (subtitle fonts) survive the scale to 320x240. Clip space is the
 * same either way (the viewport follows the target); only the scissor and
 * the target size change. */
#include <3ds.h>
#include <citro3d.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/hw/dc_hw.h"
#include "core/video/ta.h"
#include "core/hw/mem.h"
#include "core/game/pvr_hud.h"
#include "core/game/bottom_info.h"
#include "hw.h" /* C3dStats, g_cfg */
#include "bottom_c3d.h"
#include "c3d_flush.h"
#include "core/video/render_job.h"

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
    u16 ycols, yrows;           /* movie pictures: the texel columns and image rows decoded (yuv_need) */
    C3D_Tex tex;
} Tex;

typedef struct Batch {
    u32 first, count;   /* indices */
    u32 isp, tsp, tcw;
    u8 list;
    u8 cut;         /* config tcut: a translucent card drawn as a cut-out (alpha test at 0x80, depth written) */
    s16 flat_lod;   /* config mipflat: the flat-picture level bias (1/256 level, <= 0; 0 for every other polygon) */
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
#if PVR_GPU_AB
static C3D_RenderTarget *g_target_lo; /* the knob "ssaa_off": a 240x400 target (only with config gpu_ab=1) */
#endif
static DVLB_s *g_dvlb;
static shaderProgram_s g_prog;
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
static GpuBufs *g_gb[2];
static int g_build;
static const PvrVert *g_frame_verts;  /* TA vertex array of the pending frame */
static const void *g_pend_verts;      /* rendered, not yet presented */
static const void *g_flight_verts;    /* presented; the GPU may read it until the next FrameBegin */
static int g_unif_xform, g_unif_kpos, g_unif_fogp, g_unif_octv, g_unif_fogt;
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
static PvrHudInfo g_hud_info;       /* this render's boss gauge and name (hud_classify) */
/* Per HUD buffer: the boss name drawn instead of the gauge's label (NULL =
 * none; known boss), where (bottom-screen pixels, glyph
 * scale), and the first batch of the fades over the HUD: the name is drawn
 * after the HUD and before them, so a fade darkens it with the HUD. */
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

/* Movie pictures (scan-order YUV) are 512x512 textures of which the movies show 320x448: u to 319.5/512,
 * v to 448/512, clamped (TSP 2091A476). The texels the frame's triangles with this texture can sample:
 * columns [0, *cols) and image rows [0, *rows) of the w x h texture. Bilinear filtering at texel coordinate
 * s = u * w reads texels floor(s - 0.5) and the next one, so s <= umax reaches floor(umax * w) + 1 at most;
 * the region adds one texel to that and is rounded up to whole tiles by the decode (the movies: 328 x 456).
 * A coordinate below 0 reads texel 0 when it is clamped; a triangle without the clamp in U (V) can reach any
 * column (row): then all of them. A frame without such a triangle (scan 0) also gets all. */
static void yuv_need(const PvrFrame *f, u32 tcw, u32 sz, u32 w, u32 h, int scan, u32 *cols, u32 *rows) {
    float umax = 0.0f, vmax = 0.0f;
    int allu = !scan, allv = !scan, any = 0;
    for (u32 t = 0; scan && t < f->ntris; t++) {
        const PvrPoly *p = &f->polys[f->tri_poly[t]];
        if (p->tcw != tcw || (p->tsp & 0x3F) != sz || !((p->isp >> 25) & 1)) continue;
        any = 1;
        allu |= !((p->tsp >> 16) & 1);
        allv |= !((p->tsp >> 15) & 1);
        const PvrVert *v = &f->verts[t * 3];
        for (int k = 0; k < 3; k++) {
            if (!(v[k].u <= umax)) umax = v[k].u;   /* a NaN is not <= either: then it is not below 4096 below */
            if (!(v[k].v <= vmax)) vmax = v[k].v;
        }
    }
    if (!any || !(umax < 4096.0f) || !(vmax < 4096.0f)) allu = allv = 1;
    *cols = allu ? w : (u32)(umax * (float)w) + 2;
    *rows = allv ? h : (u32)(vmax * (float)h) + 2;
    if (*cols > w) *cols = w;
    if (*rows > h) *rows = h;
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
    if (yuv) yuv_need(f, tcw, sz, (u32)w, (u32)h, scan, &ycols, &yrows);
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
            return slot;
        }
        /* same texture, new contents: re-decode below */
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
        if (!tex_init(&slot->tex, w, h, fmt, nlv)) {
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
    }
    if (!slot->hashed || slot->tcw != key_tcw || slot->tsp_size != sz) {
        tex_unlink(slot);
        slot->tcw = key_tcw;
        slot->tsp_size = sz;
        tex_link(slot);
    }
    if (fresh) pvr_texv_fresh(&slot->v, f, tcw, tsp, g_vram_epoch); /* what this entry will hold */
    slot->last_used = g_use_counter;
    slot->gen++;
    g_tex_decodes++;
    /* YUV pictures go straight into the texture, the same words as the
     * generic decode + upload (tests/yuv_tex_check.c) at about 8 instead of
     * 62 ARM instructions a texel, and only where this frame's draws can
     * sample them (yuv_need: 328 x 456 of 512 x 512 in the movies) */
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
 * of their field, as with present=now, until the game flips as above again. */
static void flip_at_render(u32 r1, u32 w1) {
    if (r1 != g_pend_w1 && w1 == g_pend_w1) {
        g_pending = 0;
        g_held = 0;
        g_pend_verts = NULL; /* the TA's again; a deferred release recycles at the next C3D_FrameBegin */
        g_st.flip_drops++;
        return;
    }
    u64 t0 = svcGetSystemTick();
    u32 where = emu_where_set(EW_C3D_FLIP);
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
    if (g_pending && g_held) flip_at_render(r1, w1);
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

/* The LOD bias for the TSP's "mip-map D adjust" (bits 8-11), in the PICA's 1/256 units (13-bit two's
 * complement, GPUREG_TEXUNIT0_LOD bits 0-12). The field is D in steps of 0.25: 1 = 0.25 ... 4 = 1.00 (normal) ... 15
 * = 3.75, 0 not allowed (KallistiOS dc/pvr.h PVR_MIPBIAS_0_25 .. PVR_MIPBIAS_3_75, PVR_MIPBIAS_NORMAL = 4; the names
 * are those of Sega's documentation). The PVR multiplies its level-selection value D by it, so the level moves by
 * log2(D adjust): bias = log2(n / 4). flycast applies only the values below 1 and doubles them ({0, -4, -2, -1, 0 ...},
 * "rough approximation", core/rend/TexCache.cpp D_Adjust_LoD_Bias). SA: see docs/design/rendering.md "Mip levels" for what it
 * uses. In the trilinear modes (filter 2, 3) bits 8-9 are the blend fraction instead (flycast's trilinear_alpha):
 * no bias there. */
static const s16 k_dadj_bias[16] = {0, -512, -256, -106, 0, 82, 150, 207, 256, 300, 338, 374, 406, 435, 463, 488};

/* TEXUNIT0's LOD word for a batch: the texture's levels and the bias (0 for a texture without levels). flycast's GL
 * renderer leaves punch-through polygons out of mipmapping; SA draws no textured punch-through polygon in play3b
 * (host SA_TEXSTATS "mipuse:"), so they are treated as the others. flat_lod: the batch's flat-picture bias (Batch,
 * config mipflat; 0 for a 3D polygon), added in every filter mode: it corrects for the target's size, not for D
 * adjust. */
static inline u32 tex_lod(const Tex *t, u32 tsp, s32 flat_lod) {
    u32 n = t->tex.maxLevel;
    if (!n) return 0;
    s32 bias = ((tsp >> 13) & 3) >= 2 ? 0 : k_dadj_bias[(tsp >> 8) & 15];
    return ((u32)(bias + flat_lod) & 0x1FFFu) | n << 16;
}

/* the mip filter: the PVR's point and bilinear modes sample one level per pixel (NEAREST); its trilinear passes
 * (filter 2, 3) blend two (LINEAR) */
static inline GPU_TEXTURE_FILTER_PARAM tex_mip_filter(u32 tsp) { return ((tsp >> 13) & 3) >= 2 ? GPU_LINEAR : GPU_NEAREST; }

/* What bind_tex's texture state depends on (the batch caches compare it): filter, clamp and flip bits, D adjust, the
 * flat-picture bias */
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
    if (b->tex->tex.maxLevel) b->tex->tex.lodBias = (u16)(tex_lod(b->tex, tsp, b->flat_lod) & 0x1FFFu);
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
 * a small pool, so in steady state nothing is allocated. */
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

static int vert_busy(const void *p) { return p && (p == g_pend_verts || p == g_flight_verts); }

static void *vert_alloc(size_t bytes) {
    int best = -1;
    u32 best_size = 0;
    for (u32 i = 0; i < g_nvpool; i++) {
        u32 s = linearGetSize(g_vpool[i]);
        if (s >= bytes && (best < 0 || s < best_size)) { best = (int)i; best_size = s; }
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
    }
    if (!p) {
        tex_evict_old();
        p = linearAlloc(bytes);
    }
    if (p) {
        g_vert_lin += linearGetSize(p);
        if (g_vert_lin > g_vert_lin_max) g_vert_lin_max = g_vert_lin;
    }
    return p; /* NULL: the TA logs it and drops the triangles */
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
        if (g_vdefer[i] == g_pend_verts) g_vdefer[n++] = g_vdefer[i];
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

typedef struct RjTarget {          /* where a build writes: the renderer's buffers, or the verify mode's shadow */
    Batch *batches;                /* MAX_BATCHES */
    GpuBufs *gb;                   /* index buffer and background quad */
    PvrVert *hudv;                 /* HUD_MAX_TRIS * 3 vertices, NULL: no HUD buffer */
    Batch *hudb;                   /* HUD_MAX_BATCHES */
    u8 *hud_flags;                 /* RJ_MAX_POLYS */
    PvrHudInfo *hud_info;
    u8 *pic_memo;                  /* RJ_MAX_POLYS: poly_vtx's verdicts, cleared per build while mipflat or tcut acts */
    int flush;                     /* flush what was written (the shadow does not) */
} RjTarget;

typedef struct RjResult {          /* what a build reports; the emulation thread reads it after the join (rj_apply) */
    int ok;                        /* 0: the draw order could not be made (no memory): the frame is dropped */
    int async;                     /* the build runs on the worker: the TA's vertex array is flushed through the GSP */
    u32 total, nbatches, nidx, drawn;
    u32 hud_polys, hud_nb, hud_nv, hud_w, hud_h, hud_fade_b;
    u32 hud_under_nb;              /* the HUD buffer's batches up to the menu picture's last (g_hud_under_nb) */
    u32 hud_race;                  /* hud=bottom: the game's race display found in this render (PvrHudInfo.race) */
    const char *hud_name;
    float hud_name_x, hud_name_y, hud_name_s;
    u32 pt_ref, fog_color;
    float zmin, zscale, fog_dens;
    float xform[4], fogt[65][4];
    u32 order_crc;                 /* verify only */
    u32 hud_key, hud_key_tex;      /* the bottom HUD pass's content (hud_collect): all of it / textures and UVs only */
    /* configs mipflat and tcut (poly_pic): batches made with the flat-picture bias / as cut-outs, polygon starts whose
     * header asked for a vertex rule, polygons whose vertices were scanned (once each per render: pic_memo) */
    u32 pic_flat, pic_cut, pic_tests, pic_scans;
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
    /* snap.menus: the game's menu picture is wanted on the bottom screen too (any HUD mode; bottom_c3d_game_bg), and
     * the game is in its menus; then the frame is classified and its picture collected whatever j->hud says */
    int under_dim;                 /* config bottom_dim (percent) for the picture's colour */
    int order_here;                /* the build makes the draw order (ta.h, g_ta_job_deferred) */
    int verify;
    int text_filter;               /* g_cfg.text_filter at the post */
    s16 flat_lod;                  /* config mipflat: the flat-picture bias of this frame's target (pic_flat_lod) */
    int tcut;                      /* g_cfg.tcut at the post */
    RjTarget tgt;
    RjResult res;
    u64 e_tex_ticks;               /* the emulation thread's lookup time of this frame (sampled, see TEX_TIMED) */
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

#include "c3d_job_part.h"
/* ---- the job part begins ------------------------------------------------------------------------------ */

typedef struct TexMemo { Tex *tex; u32 tcw, sz; int cand; } TexMemo; /* the last texture looked up (cand: as a text window's) */

/* ---- text windows (see TCW_TEXT): the recognition ---------------------------------------------------------------- */

/* The header of the game's text-window polygon (display routine 8C054A00: subtitles and hint windows): translucent,
 * textured, Gouraud, packed colour, 32-bit UVs (PCW 0x828C000A), point sampling (TSP filter 0: the game asks for it;
 * the intro's story-text pages have the same PCW and picture format but ask for bilinear and are drawn scaled), of a
 * scan-order ARGB1555 picture (TCW pixel format 0, scan order, not strided, not VQ, not mipmapped). No vertices
 * needed, so the emulation thread can ask this before the render job has decoded them (ta_defer). */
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
 * "Cut-out cards". Both act only while their config does (j->flat_lod, j->tcut); off, poly_batch is what it was. */
#define PIC_FLAT 0x01u   /* every vertex at one depth (1/w): screen-parallel, what the game draws in 2D */
#define PIC_OPAQUE 0x02u /* every vertex alpha 0xFF */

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
            if (q[k].z != q[0].z) v &= ~PIC_FLAT;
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
            if (q[k].z != z) v &= ~PIC_FLAT;
            if ((q[k].col >> 24) != 0xFFu) v &= ~PIC_OPAQUE;
        }
    }
    r->pic_scans++;
    const u32 vals = (m ? *m & 0x0Fu & ~need : 0) | v;
    if (m) *m = (u8)(((known | need) << 4) | vals);
    return vals;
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

/* What the two rules make of polygon pi: *flat the flat-picture bias (a translucent, textured polygon with a
 * mip-mapped texture, TCW bit 31, all at one depth; 3D polygons keep the GPU's own level), *cut the cut-out flag.
 * The flat rule looks at the translucent list only: the game draws its 2D pictures and sprites there (on the PC
 * replays of the item-box and the trees recordings 4,905 of 4,909 and 4,449 of 4,449 flat batches), and leaving out
 * the opaque world halves the polygons it tests. */
static __attribute__((noinline)) void poly_pic(const RjJob *j, RjResult *r, const PvrPoly *pp, u32 pi, u32 tr,
                                               s16 *flat, u8 *cut) {
    if (!((pp->isp >> 25) & 1)) return;
    const int want_flat = j->flat_lod && pp->list == PVR_LIST_TRANS && (pp->tcw >> 31);
    const int want_cut = j->tcut ? poly_cut_hdr(pp) : 0;
    if (!want_flat && !want_cut) return;
    r->pic_tests++;
    const u32 need = (want_flat ? PIC_FLAT : 0u) | (want_cut == 2 ? PIC_OPAQUE : 0u);
    const u32 v = need ? poly_vtx(j, r, pi, tr, need) : 0;
    if (want_flat && (v & PIC_FLAT)) *flat = j->flat_lod;
    if (want_cut == 1 || (want_cut == 2 && (v & PIC_OPAQUE))) *cut = 1;
}

/* A polygon starts: the batch it joins (b if the render state is the same,
 * e.g. the next ring or sorted translucent triangles), or a new one starting
 * at index n rounded up to 4 (8-byte aligned index data; the caller moves
 * its write pointer to first). NULL when out of batches. */
static __attribute__((noinline)) Batch *poly_batch(const RjJob *j, RjResult *r, u32 pi, u32 tr, Batch *b, u32 n,
                                                   u32 base, TexMemo *tm) {
    const PvrPoly *pp = &j->f->polys[pi];
    s16 flat = 0;
    u8 cut = 0;
    if (j->flat_lod | j->tcut) poly_pic(j, r, pp, pi, tr, &flat, &cut);
    if (b && pp->isp == b->isp && pp->tsp == b->tsp && pp->tcw == b->tcw && pp->list == b->list && b->cut == cut &&
        b->flat_lod == flat)
        return b;
    if (r->nbatches >= MAX_BATCHES) return NULL;
    if (b) b->count = n - b->first;
    b = &j->tgt.batches[r->nbatches++];
    b->first = (n + 3) & ~3u;
    b->count = 0;
    b->base = base;
    b->isp = pp->isp;
    b->tsp = pp->tsp;
    b->tcw = pp->tcw;
    b->list = pp->list;
    b->cut = cut;
    b->flat_lod = flat;
    r->pic_flat += flat != 0;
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
 * the fades. count = 0: the frame has no HUD polygons (only the extras).
 * In the game's menus (hi->under, hi->nsynth) the walk covers the whole draw order: the menu picture's tiles
 * (PVR_HUD_UNDER, often opaque) are copied where they come, at their own place, and the title's mesh
 * (PVR_HUD_MESH) becomes its eight quads at its first triangle, its logo (PVR_HUD_UNDER) following; PVR_HUD
 * polygons only with the HUD on this screen (j->hud 2). Without them (levels, fields) the walk covers only the
 * translucent list. */
static void hud_collect(const RjJob *j, RjResult *r, const u8 *fl, const PvrHudInfo *hi, u32 count) {
    const PvrFrame *f = j->f;
    const RjTarget *t = &j->tgt;
    PvrVert *out = t->hudv;
    Batch *bs = t->hudb;
    u32 nb = 0, nv = 0, cur = 0xFFFFFFFFu, fade_b = 0xFFFFFFFFu, under_nb = 0;
    Batch *b = NULL;
    int name = pvr_hud_name_shown(hi), extra_done = 0, synth_done = 0;
    const int pic = hi->under || hi->nsynth;
    u32 i0 = f->n_opaque + f->n_punch, i1 = count ? i0 + f->n_trans : i0;
    if (UNLIKELY(pic)) {
        i0 = 0;
        i1 = f->n_opaque + f->n_punch + f->n_trans;
    }
    for (u32 i = i0; i < i1 && nv + 3 <= HUD_MAX_TRIS * 3; i++) {
        u32 tr = f->order[i], pi = f->tri_poly[tr];
        u8 m = fl[pi];
        if (!(m & (PVR_HUD | PVR_HUD_MIRROR | PVR_HUD_UNDER | PVR_HUD_MESH))) continue;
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
            /* with a name, the first fade starts a batch (the name goes before it) */
            int fade1 = name && (m & PVR_HUD_MIRROR) && fade_b == 0xFFFFFFFFu;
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
        if (nv) {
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

/* Classify the frame's polygons; NULL = nothing leaves the top picture.
 * hud=top: not even classified (j->hud 0). hud=off: the HUD leaves the top picture
 * and is not drawn anywhere (j->hud 1). In the game's menus with the menu picture wanted (j->snap.menus) the
 * frame is classified in every mode and the picture collected; the HUD still leaves the top only with j->hud. */
static const u8 *hud_classify(const RjJob *j, RjResult *r) {
    r->hud_nb = 0;
    r->hud_under_nb = 0;
    r->hud_name = NULL;
    r->hud_polys = 0;
    r->hud_race = 0;
    r->hud_fit_mask = 0;
    if (!j->hud && !j->snap.menus) return NULL;
    r->hud_polys = pvr_hud_classify_snap(j->f, j->tgt.hud_flags, RJ_MAX_POLYS, j->tgt.hud_info, &j->snap);
    if (j->hud == 2) r->hud_race = j->tgt.hud_info->race;
    r->hud_fit_mask = j->hud == 2 ? j->tgt.hud_info->fit_mask : 0;
    if (UNLIKELY(r->hud_fit_mask)) {
        r->hud_fit_level = j->snap.level;
        memcpy(r->hud_fit_box, j->tgt.hud_info->fit_box, sizeof r->hud_fit_box);
    }
    /* also without HUD polygons: the extra sprites (field rings) */
    if (j->hud == 2 || j->tgt.hud_info->under || j->tgt.hud_info->nsynth)
        hud_collect(j, r, j->tgt.hud_flags, j->tgt.hud_info, r->hud_polys);
    return j->hud && r->hud_polys ? j->tgt.hud_flags : NULL;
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
    GpuBufs *gb = t->gb;
    u16 *ib = gb->idx;
    u32 n = 0;
    r->nbatches = 0;

    /* Background plane as a full-frame quad (batch 0, depth test ALWAYS). */
    {
        u32 c = f->has_bg ? f->bg[0].col : 0xFF000000u;
        float z = u2f(PVR_REG(f, 0x005F8088u));
        static const float qx[6] = {0, 1, 0, 0, 1, 1}, qy[6] = {0, 0, 1, 1, 0, 1};
        for (int k = 0; k < 6; k++) {
            PvrVert *o = &gb->bg[k];
            o->x = qx[k] * (float)j->frame_w;
            o->y = qy[k] * (float)j->frame_h;
            o->z = z > 0 ? z : 1e-6f;
            o->u = o->v = 0.0f;
            o->col = c | 0xFF000000u;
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
    u32 lim = total < (MAX_VERTS - 6) / 3 ? total : (MAX_VERTS - 6) / 3;
    u32 cur_poly = 0xFFFFFFFFu, base = 0;
    Batch *b = NULL;
    TexMemo tm = {NULL, 0, 0, 0};
    if (j->flat_lod | j->tcut) { /* poly_vtx's verdicts start unknown */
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
        r->ticks_hud = svcGetSystemTick() - th;
    }
    render_job_step(RJ_STEP_LOOP);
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
    n = (u32)(p - ib);
    if (b) b->count = n - b->first;
    r->nidx = n;
    r->drawn = i; /* triangles indexed (index buffer or batch table full: fewer) */
    r->ticks_tris = svcGetSystemTick() - rt0;
    render_job_step(RJ_STEP_FLUSH);
    if (t->flush) {
        rj_flush(r, gb, offsetof(GpuBufs, idx) + n * sizeof(u16), 1);
        if (f->dfr_count) /* ta_defer: the vertices this thread decoded (ta_frame_order) are its own writes: its own clean first */
            rj_flush(r, &f->verts[f->dfr_first * 3], f->dfr_count * 3 * sizeof(PvrVert), 1);
        if (f->ntris) rj_flush(r, f->verts, f->ntris * 3 * sizeof(PvrVert), 0); /* written by core 0: the GSP route */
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
    u64 pic_flat, pic_cut, pic_tests, pic_scans, pic_renders; /* mipflat, tcut (RjResult.pic_*), renders with any */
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
    if (!s->tgt.batches || !s->tgt.gb || !s->tgt.hudv || !s->tgt.hud_flags || !s->tgt.pic_memo) {
        free(s->tgt.batches); free(s->tgt.gb); free(s->tgt.hudv); free(s->tgt.hud_flags); free(s->tgt.pic_memo);
        free(s);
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
    memset(&s->res, 0, sizeof s->res);
    memset(&s->info, 0, sizeof s->info);
    s->res.async = j->res.async;
    rj_build(&sj, &sj.tgt, &s->res);
    g_rjc.verify_runs++;
}

static int batch_eq(const Batch *a, const Batch *b) {
    return a->first == b->first && a->count == b->count && a->isp == b->isp && a->tsp == b->tsp && a->tcw == b->tcw &&
           a->list == b->list && a->cut == b->cut && a->flat_lod == b->flat_lod && a->ofs == b->ofs &&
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
    const char *what = NULL;
    u32 at = 0;
    if (memcmp(&x, &y, sizeof x)) {
        what = "result";
    } else {
        const GpuBufs *ga = g_gb[j->build], *gs = s->tgt.gb;
        for (u32 i = 0; i < x.nbatches && !what; i++) {
            if (!batch_eq(&g_batches[i], &s->tgt.batches[i])) { what = "batch"; at = i; }
            else if (i && memcmp(ga->idx + g_batches[i].first, gs->idx + g_batches[i].first, g_batches[i].count * 2u)) {
                what = "indices";
                at = i;
            }
        }
        if (!what && memcmp(ga->bg, gs->bg, sizeof ga->bg)) what = "background quad";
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
        g_pending = 0;
        g_held = 0;
        g_pend_verts = NULL; /* the TA's again; a deferred release recycles at the next C3D_FrameBegin */
        g_rjc.dropped++;
        g_st.flip_drops++;
        return;
    }
#if HWTEST
    if (j->verify && g_rj_shadow) rj_verify_compare(j);
#endif
    g_nbatches = r->nbatches;
    g_nverts = r->nidx;
    g_zmin = r->zmin;
    g_zscale = r->zscale;
    g_pt_ref = r->pt_ref;
    g_fog_color = r->fog_color;
    g_fog_dens = r->fog_dens;
    memcpy(g_xform, r->xform, sizeof g_xform);
    memcpy(g_fogt, r->fogt, sizeof g_fogt);
    g_hud_polys = r->hud_polys;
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

/* The job in flight ends and its result is applied. Every emulation-thread reader or writer of the job's data
 * calls this first (rule 12); ta.c's wait for a held slot or context is this too (g_ta_job_wait). */
static void rj_join(void) {
    if (!g_rj_open) return;
    u32 w = emu_where_set(EW_C3D_JOIN);
    render_job_join();
    g_emu_where = w;
    g_rj_open = 0;
    rj_apply(&g_rj);
}

static void rj_job_main(void *arg) {
    RjJob *j = (RjJob *)arg;
#ifdef PVR_RJ_SLOW_MS
    svcSleepThread((s64)PVR_RJ_SLOW_MS * 1000000LL); /* test builds: the job straddles the next STARTRENDER */
#endif
    rj_build(j, &j->tgt, &j->res);
    render_job_step(RJ_STEP_RELEASE);
    ta_frame_release(j->f); /* last use of the frame: its slot, context and the draw order are the TA's again */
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
    /* configs mipflat and tcut: batches made flat / cut-out, the polygon starts the rules tested and the vertex scans
     * (once per polygon and render), over the renders that had any */
    hwlog_printf("rjob: %s pic flat %llu cut %llu batches, tests %llu scans %llu in %llu renders\n", tag,
                 (unsigned long long)g_rjc.pic_flat, (unsigned long long)g_rjc.pic_cut,
                 (unsigned long long)g_rjc.pic_tests, (unsigned long long)g_rjc.pic_scans,
                 (unsigned long long)g_rjc.pic_renders);
}

/* Config mipflat: the level bias that makes the GPU choose a flat picture's level as the Dreamcast does, in the
 * PICA's 1/256 level: the Dreamcast picks it at the frame's size (w x h, 640x480), the GPU at the top target's, so
 * -log2 of the larger of w / target width and h / target height (the picture is g_top_w x 240 pixels, twice that
 * with SSAA): -256 without SSAA (400x240: 1.6 and 2; 4:3, 320x240: 2 and 2), 0 with it. Never above 0 (a smaller
 * frame keeps the GPU's choice). 0 with mips=0 (no levels) or mipflat=0: then no batch changes at all. The target is
 * chosen at start (ssaa, aspect: Settings apply them at the next start), so the value is set at each post for the job
 * (RjJob.flat_lod), never read by it from here. One log2f per post: no cache. */
static s16 pic_flat_lod(u32 w, u32 h) {
    if (!g_cfg.mipflat || !g_cfg.mips || !w || !h) return 0;
    const int s = g_ssaa ? 2 : 1;
    const float rx = (float)w / (float)(g_top_w * s), ry = (float)h / (float)(240 * s);
    const float ratio = rx > ry ? rx : ry;
    return ratio > 1.0f ? (s16)-(s32)lroundf(256.0f * log2f(ratio)) : 0;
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
    j->flat_lod = pic_flat_lod(j->frame_w, j->frame_h);
    j->tcut = g_cfg.tcut;
    j->e_tex_ticks = 0;
    j->ptex = NULL;
    j->npolys = 0;
    j->tex_poly = rj_tex_lazy;
    j->tex_extra = rj_extra_lazy;
    j->hud = 0;
    if (g_hud_mode != HUD_MODE_TOP && !(g_hud_mode == HUD_MODE_BOTTOM && !bottom_c3d_live()))
        j->hud = g_hud_mode == HUD_MODE_BOTTOM ? 2 : 1;
    memset(&j->snap, 0, sizeof j->snap);
    /* the game's menu picture on the bottom screen too: any HUD mode, needs both HUD buffers (bottom_c3d_game_bg) */
    const int under = g_hudv[0] && g_hudv[1] && bottom_c3d_game_bg();
    /* the game's share of the HUD, now: the guest does not run, the bottom pass's progress is as the flip left it */
    if (j->hud || under)
        pvr_hud_snapshot(&j->snap, f->frame_id, j->hud == 2 && g_cfg.bottom_rings, j->hud == 2);
    j->snap.menus = under && j->snap.menus;
    j->under_dim = g_cfg.bottom_dim >= 10 && g_cfg.bottom_dim <= 100 ? g_cfg.bottom_dim : 100;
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
    j->tgt.pic_memo = g_pic_memo;
    j->tgt.flush = 1;
    j->res.async = async;
    /* the pending frame, as the build used to leave it (rule 8: set here, never by the job) */
    g_render_use = g_use_counter; /* textures this frame samples (see tex_in_flight) */
    g_pend_verts = f->verts;
    g_frame_verts = f->verts;
    g_pending = 1;
#if HWTEST
    if (g_rj_verify && g_rj_shadow && g_ta_job_deferred) {
        j->verify = 1;
        rj_shadow_run(j);
    }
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
    }
#if HWTEST
    if (g_rj_verify && !rj_shadow_init()) {
        dc_log("c3d: render job verify: no memory for the shadow buffers, off\n");
        g_rj_verify = 0;
    }
#endif
    dc_log("c3d: render job %s (config render_job %d%s), ta_defer %d\n", g_rj_async ? "ON: worker started" : "worker not started: inline",
           g_cfg.render_job, g_rj_verify ? ", verify" : "", g_ta_defer);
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
#if HWTEST
    if (g_rj_shadow) {
        free(g_rj_shadow->tgt.batches); free(g_rj_shadow->tgt.gb); free(g_rj_shadow->tgt.hudv);
        free(g_rj_shadow->tgt.hud_flags); free(g_rj_shadow->tgt.pic_memo); free(g_rj_shadow);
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
    AB_SSAA_OFF,     /* 240x400 target instead of 480x800 (the SSAA comparison) */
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
static C3D_RenderTarget *g_cur_target;

static void ab_init(void) {
    memset(&g_ab, 0, sizeof g_ab);
    g_ab.scene = -1;
    if (!g_cfg.gpu_ab) return;
    if (g_ssaa)
        g_target_lo = C3D_RenderTargetCreate(240, 400, GPU_RB_RGBA8, GPU_RB_DEPTH24_STENCIL8);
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
    g_cur_target = g_target;
    char sc[96];
    int sn = 0;
    sc[0] = 0;
    for (int i = 0; i < AB_NSCENES; i++)
        sn += snprintf(sc + sn, sizeof sc - (size_t)sn, " %s fields %lu-%lu", k_ab_scene[i].name,
                       (unsigned long)k_ab_scene[i].f0, (unsigned long)k_ab_scene[i].f1);
    dc_log("c3d: gpu_ab %s: %d knobs, windows of %d renders in%s; unavailable:%s (240x400 target %s, vram free %luK)\n",
           g_ab.on ? "on" : "OFF", g_ab.nlist, AB_WIN, sc, mn ? miss : " none", g_target_lo ? "ok" : "none",
           (unsigned long)(vramSpaceFree() >> 10));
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
    if (g_target_lo) C3D_RenderTargetDelete(g_target_lo);
    g_target_lo = NULL;
}
#else
#if HWTEST
const char *pvr_c3d_ab_state(void) { return "ab:n/a"; } /* no knob table in this build (PVR_RAW_CMDS 0) */
#endif
#endif /* PVR_GPU_AB */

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

/* C3D_DrawElements(GPU_TRIANGLES, count, C3D_UNSIGNED_SHORT, ...), citro3d 1.7.1 */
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

static void draw_batches_raw(u32 voff, u32 ioff) {
    struct { u32 depth, alpha, blend, k0, k1, k2, tparam, tlod, base; const Tex *tex; } s;
    memset(&s, 0xFF, sizeof(s)); /* unknown: the first batch sends everything */
    u32 fogc = 0xFF000000u | g_fog_color;
    cmd_open();
    for (u32 i = 1; i < g_nbatches; i++) {
        const Batch *b = &g_batches[i];
        if (!b->count) continue;
        if (g_cmd + (cut_soft(b) ? 96 + 34 : 96) + 256 > g_cmd_end) { /* buffer full (room kept for C3D_FrameEnd) */
            for (; i < g_nbatches; i++) g_st.dropped += g_batches[i].count / 3; /* see cmdbuf_kb */
            break;
        }
        if (b->depth != s.depth) { cmd_w(GPUREG_DEPTH_COLOR_MASK, 0xF, b->depth); s.depth = b->depth; }
        if (b->alpha != s.alpha) { cmd_w(GPUREG_FRAGOP_ALPHA_TEST, 0xF, b->alpha); s.alpha = b->alpha; }
        if (b->blend != s.blend) { cmd_w(GPUREG_BLEND_FUNC, 0xF, b->blend); s.blend = b->blend; }
        u32 key = b->texenv;
        u32 k0 = key & 0x4F, k1 = (key & 0x11) == 0x11, k2 = (key >> 5) & 1;
        if (k0 != s.k0 || k1 != s.k1 || k2 != s.k2) {
            const TexEnvSet *te = texenv_get(key);
            if (k0 != s.k0) { cmd_w5(GPUREG_TEXENV0_SOURCE, &te->e[0]); s.k0 = k0; }
            if (k1 != s.k1) { cmd_w5(GPUREG_TEXENV1_SOURCE, &te->e[1]); s.k1 = k1; }
            if (k2 != s.k2) {
                C3D_TexEnv e2 = te->e[2];
                if (k2) e2.color = fogc;
                cmd_w5(GPUREG_TEXENV2_SOURCE, &e2);
                s.k2 = k2;
            }
        }
        if (b->tex) {
            u32 p = tex_param(b->tex, b->tsp), lod = tex_lod(b->tex, b->tsp, b->flat_lod);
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
    cmd_open();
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
        if (b->depth != s.depth) { cmd_w(GPUREG_DEPTH_COLOR_MASK, 0xF, b->depth); s.depth = b->depth; }
        if (b->alpha != s.alpha) { cmd_w(GPUREG_FRAGOP_ALPHA_TEST, 0xF, b->alpha); s.alpha = b->alpha; }
        if (b->blend != s.blend) { cmd_w(GPUREG_BLEND_FUNC, 0xF, b->blend); s.blend = b->blend; }
        u32 key = b->texenv & key_and;
        u32 k0 = key & 0x4F, k1 = (key & 0x11) == 0x11, k2 = (key >> 5) & 1;
        if (k0 != s.k0 || k1 != s.k1 || k2 != s.k2) {
            const TexEnvSet *te = texenv_get(key);
            if (k0 != s.k0) { cmd_w5(GPUREG_TEXENV0_SOURCE, &te->e[0]); s.k0 = k0; }
            if (k1 != s.k1) { cmd_w5(GPUREG_TEXENV1_SOURCE, &te->e[1]); s.k1 = k1; }
            if (k2 != s.k2) {
                C3D_TexEnv e2 = te->e[2];
                if (k2) e2.color = fogc;
                cmd_w5(GPUREG_TEXENV2_SOURCE, &e2);
                s.k2 = k2;
            }
        }
        if (b->tex) {
            const Tex *tx = knob == AB_TEX8 ? &g_ab_t8 : b->tex;
            u32 tsp = knob == AB_NEAREST ? b->tsp & ~(3u << 13) : b->tsp;
            u32 p = tex_param(tx, tsp);
            u32 lod = knob == AB_NOMIP ? 0 : tex_lod(tx, tsp, b->flat_lod); /* nomip: maxLevel 0 */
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
    cmd_close();
}
#endif /* PVR_GPU_AB */
#else
/* the same through citro3d */
static void draw_batches_c3d(GpuBufs *gb) {
    struct { u32 depth, alpha, blend, key, tparam, base; const Tex *tex; } s;
    memset(&s, 0xFF, sizeof(s));
    C3D_BufInfo bi;
    for (u32 i = 1; i < g_nbatches; i++) {
        const Batch *b = &g_batches[i];
        if (!b->count) continue;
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
}
#endif

static void draw_frame_gpu(void) {
    GpuBufs *gb = g_gb[g_build];
    gpu_uniforms_upload();
    C3D_BufInfo *bi = C3D_GetBufInfo();
    BufInfo_Init(bi);
    BufInfo_Add(bi, gb->bg, sizeof(PvrVert), 4, 0x3210);
    u32 base_pa = bi->base_paddr;
    if (g_ramp_ok) {
        C3D_TexBind(1, &g_ramp);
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
#if PVR_GPU_AB
    if (g_ab.knob == AB_EMPTY) return; /* the background quad alone */
    if (g_ab.knob != AB_BASE && g_ab.knob != AB_SSAA_OFF && g_ab.knob != AB_BOTTOM_OFF && g_ab.knob != AB_CLEAR_ALL &&
        g_ab.knob != AB_CLEAR_NONE) {
        draw_batches_raw_ab(osConvertVirtToPhys(g_frame_verts) - base_pa, osConvertVirtToPhys(gb->idx) - base_pa);
        return;
    }
#endif
    draw_batches_raw(osConvertVirtToPhys(g_frame_verts) - base_pa, osConvertVirtToPhys(gb->idx) - base_pa);
#else
    (void)base_pa;
    draw_batches_c3d(gb);
#endif
}

/* Bottom pass (bottom_c3d_draw callback): the HUD batches of g_hud_draw
 * through citro3d with the PVR program (still bound: the text pass comes
 * after), the bottom screen's mapping (kpos.y 1, xform.x -2 / W: no side
 * bars whatever the top picture's aspect, 320 pixels wide) and the depth test off (translucent, already in draw order). The
 * fog uniforms are those of the frame the HUD came from. The top pass's kpos
 * and xform are put back as they were, so its uniform cache (g_xform_set)
 * stays true and the next citro3d draw re-sends them.
 * A boss name (g_hud_name) is drawn by bottom_c3d_label() after the HUD
 * batches and before the fade batches; the PVR program, layout and state
 * are bound again for the fades. */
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
    u32 nb = g_hud_nb[s], split = g_hud_name[s] ? g_hud_fade_b[s] : nb;
    if (bottom_c3d_under_drawn()) { /* the picture or the progress bar went first, with the text program */
        C3D_BindProgram(&g_prog);
        C3D_SetAttrInfo(&g_bottom_ai);
    }
    C3D_FVec kp = C3D_FVUnif[GPU_VERTEX_SHADER][g_unif_kpos], xf = C3D_FVUnif[GPU_VERTEX_SHADER][g_unif_xform];
    C3D_FVUnifSet(GPU_VERTEX_SHADER, g_unif_kpos, kp.x, 1.0f, kp.z, kp.w);
    C3D_FVUnifSet(GPU_VERTEX_SHADER, g_unif_xform, -2.0f / (float)g_hud_w[s], -2.0f / (float)g_hud_h[s], xf.z, xf.w);
    hud_pass_state(v);
    hud_pass_batches(bs, 0, split, g_hud_under_nb[s]);
    if (g_hud_name[s]) {
        bottom_c3d_label(g_hud_name[s], g_hud_name_x[s], g_hud_name_y[s], g_hud_name_s[s]);
        if (split < nb) {
            C3D_BindProgram(&g_prog);
            C3D_SetAttrInfo(&g_bottom_ai);
            hud_pass_state(v);
            hud_pass_batches(bs, split, nb, g_hud_under_nb[s]);
        }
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
    /* Top target: 480x800 with supersampling (colour + depth 2 x 1.5 MB of
     * the 6 MB of VRAM, which holds only render targets here: textures and
     * the screen framebuffers are in linear memory), else 240x400. */
    int ssaa = g_cfg.ssaa >= 0 ? g_cfg.ssaa : g_is_new3ds;
    if (ssaa) {
        g_target = C3D_RenderTargetCreate(480, 800, GPU_RB_RGBA8, GPU_RB_DEPTH24_STENCIL8);
        if (!g_target)
            dc_log("c3d: 480x800 render target failed (vram free %luK): no supersampling\n",
                   (unsigned long)(vramSpaceFree() >> 10));
    }
    g_ssaa = g_target != NULL;
    if (!g_target) g_target = C3D_RenderTargetCreate(240, 400, GPU_RB_RGBA8, GPU_RB_DEPTH24_STENCIL8);
    if (!g_target) { dc_log("c3d: render target failed, vram free %luK\n", (unsigned long)(vramSpaceFree() >> 10)); return 0; }
    C3D_RenderTargetSetOutput(g_target, GFX_TOP, GFX_LEFT, g_ssaa ? DISPLAY_TRANSFER_FLAGS_SSAA : DISPLAY_TRANSFER_FLAGS);
    /* colour + depth, 4 bytes each (libctru's VRAM heap only exists after the
     * first allocation, so a free-space difference around it is meaningless) */
    u32 vram_top = (g_ssaa ? 480u * 800u : 240u * 400u) * 8u;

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
    /* constants of the clip transform and the offset brightness that
     * float24 cannot hold; z >= 1e-6 (w <= 1e6) */
    C3D_FVUnifSet(GPU_VERTEX_SHADER, g_unif_kpos, 1.0f, 1.0f - (float)g_top_x0 / 200.0f, 1e-6f, 1.0f / 765.0f);
    for (int e = 0; e < 8; e++) /* fog octave e: 16 / 2^e, 16 e */
        C3D_FVUnifSet(GPU_VERTEX_SHADER, g_unif_octv + e, 16.0f / (float)(1 << e), 16.0f * (float)e, 0.0f, 0.0f);
    for (int i = 0; i < 2; i++) {
        g_gb[i] = (GpuBufs *)linearAlloc(GPUBUFS_BYTES);
        if (!g_gb[i]) {
            dc_log("c3d: index buffer %d (%lu bytes) failed, linear free %luK\n", i, (unsigned long)GPUBUFS_BYTES,
                   (unsigned long)(linearSpaceFree() >> 10));
            return 0;
        }
    }
    g_c3d_vbo_bytes = 2u * GPUBUFS_BYTES;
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
           g_ssaa ? "480x800" : "240x400", (unsigned long)(vram_top >> 10), g_ssaa, g_cfg.ssaa, g_top_x0, g_top_w,
           g_cfg.aspect ? "stretch" : "4:3",
           bottom_ok ? "240x320" : "FAILED", (unsigned long)((vram1 - vramSpaceFree()) >> 10), g_hud_mode,
           (unsigned long)(vramSpaceFree() >> 10));
    dc_log("c3d: mips %d (%s)\n", g_cfg.mips,
           g_cfg.mips ? "the game's mip levels of 8x8 and up" : "top level only");
    dc_log("c3d: mipflat %d (flat pictures' level bias %d/256 at 640x480), tcut %d (cut-out cards %s)\n", g_cfg.mipflat,
           (int)pic_flat_lod(640, 480), g_cfg.tcut,
           g_cfg.tcut == 2 ? "on, without the soft pass" : g_cfg.tcut ? "on" : "off");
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
    dc_log("c3d: mips %d: %lu mip-mapped decodes with %llu lower-level texels, %lu decodes in all\n", g_cfg.mips,
           (unsigned long)g_tex_mip_decodes, (unsigned long long)g_tex_mip_texels, (unsigned long)g_tex_decodes);
    for (int i = 0; i < TEX_N; i++) if (g_tex[i].valid) C3D_TexDelete(&g_tex[i].tex);
    for (int i = 0; i < g_ndefer; i++) C3D_TexDelete(&g_tex_defer[i]);
    g_ndefer = 0;
    if (g_fbtex_ok) C3D_TexDelete(&g_fbtex);
    if (g_ramp_ok) C3D_TexDelete(&g_ramp);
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
    C3D_Fini();
}

u32 pvr_c3d_renders(void) { return g_renders; }
int pvr_c3d_ssaa(void) { return g_ssaa; }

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
    }
    g_st.tex_valid = valid;
    g_st.tex_kb = kb;
    g_st.vert_kb = g_vert_lin >> 10;
    g_st.vert_kb_max = g_vert_lin_max >> 10;
    g_st.vert_leaks = g_vert_leaks;
    *s = g_st;
    if (reset) {
        g_st.verts_max = g_st.batches_max = g_st.dropped = 0;
        g_st.presents = g_st.fb_frames = g_st.frames_held = 0;
        g_st.flips = g_st.flip_drops = g_st.flip_late = g_st.lat_sum = g_st.lat_n = 0;
        g_st.cmdbuf_max = g_st.draw_ms_max = g_st.draw_ms_sum = 0.0f;
    }
}

/* The top framebuffer that C3D_FrameEnd transferred the last frame into; it
 * is on screen, and complete, once the next C3D_FrameBegin has returned. */
static u8 *g_shown_fb;
static int g_shown_fb_path;
static int g_shot_req, g_shot_ready, g_shot_fb_path;
u64 g_c3d_shot_ticks;
/* The shot is the top picture: g_top_w x 240 (400 wide with aspect=stretch, 320 at x 40..359 with aspect=4:3). */
#define SHOT_W_MAX 400
#define SHOT_H 240
#define SHOT_BYTES_MAX (54 + SHOT_W_MAX * SHOT_H * 3)
#define SHOT_BYTES ((u32)(54 + g_top_w * SHOT_H * 3))

/* The BMP: its own buffer from the first request on (a present inside the render hook, present=flip, can
 * capture, and that render's texture decodes then use the scratch), else after the 640x480 framebuffer view
 * in the decode scratch (both used in present). */
static u8 *g_shot_buf;
void pvr_c3d_request_shot(void) {
    if (!g_shot_buf) g_shot_buf = (u8 *)malloc(SHOT_BYTES);
    g_shot_req = 1;
}

#define SHOT_OFFSET (640u * 480u * 4u)
_Static_assert(SHOT_OFFSET + SHOT_BYTES_MAX <= DECODE_BYTES, "screenshot staging must fit in the decode scratch");
static u8 *shot_bmp(void) { return g_shot_buf ? g_shot_buf : (u8 *)g_decode + SHOT_OFFSET; }

static void shot_capture(void) {
    const u8 *fb = g_shown_fb;
    u8 *bmp = shot_bmp();
    g_shot_req = 0;
    if (!fb || !bmp || gfxGetScreenFormat(GFX_TOP) != GSP_BGR8_OES) return;
    GSPGPU_InvalidateDataCache(fb, 240 * 400 * 3);
    memset(bmp, 0, 54);
    const u32 shot_w = (u32)g_top_w, x0 = (u32)g_top_x0;
    u32 img = shot_w * SHOT_H * 3, size = SHOT_BYTES;
    bmp[0] = 'B'; bmp[1] = 'M';
#define P32(o, v) (bmp[o] = (u8)(v), bmp[(o) + 1] = (u8)((v) >> 8), bmp[(o) + 2] = (u8)((v) >> 16), bmp[(o) + 3] = (u8)((v) >> 24))
    P32(2, size); P32(10, 54); P32(14, 40); P32(18, shot_w); P32(22, SHOT_H);
    bmp[26] = 1; bmp[28] = 24; P32(34, img); P32(38, 2835); P32(42, 2835);
#undef P32
    /* The framebuffer is the 400x240 screen stored column by column, bottom
     * to top, bytes B,G,R: BMP row r (bottom-up), column x is at
     * ((x + x0) * 240 + r) * 3 for the picture at x0 .. x0 + w - 1 (0..399 stretched, 40..359 in 4:3). */
    u8 *d = bmp + 54;
    for (u32 r = 0; r < SHOT_H; r++)
        for (u32 x = 0; x < shot_w; x++, d += 3) {
            const u8 *s = fb + ((x + x0) * 240 + r) * 3;
            d[0] = s[0]; d[1] = s[1]; d[2] = s[2];
        }
    g_shot_fb_path = g_shown_fb_path;
    g_shot_ready = 1;
}

int pvr_c3d_take_shot(const u8 **bmp, u32 *size, int *fb_path) {
    if (!g_shot_ready) return 0;
    g_shot_ready = 0;
    *bmp = shot_bmp();
    *size = SHOT_BYTES;
    *fb_path = g_shot_fb_path;
    return 1;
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
    g_flight_verts = NULL;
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
 * hang report has the same facts. The slowest frame the New 3DS drew in that run took 83 ms of GPU time. */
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
 * (PPF), the PICA's interrupt registers (0x0000-0x000F) and command list registers (0x0238-0x023D), raw, as
 * one line "gpu regs @400000: ... @400C00: ...\n" (a failed read: "rc" and its result). An IPC to GSP: it
 * may block while the GPU is stuck, so the GPU wait reads them only once the recovery was tried, and the
 * watchdog only after its report is on the card. */
void pvr_c3d_gpu_regs(char *buf, u32 cap) {
    static const struct { u32 off, words; } k[4] = {{0x400000, 16}, {0x400C00, 12}, {0x401000, 16}, {0x4018E0, 6}};
    int n = snprintf(buf, cap, "gpu regs");
    for (int i = 0; i < 4 && n > 0 && (u32)n < cap; i++) {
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
    u64 t0 = svcGetSystemTick();
    g_gpu_wait_t0 = t0;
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
        ms = (u32)((svcGetSystemTick() - t0) / TICKS_PER_MS);
        if (!logged && ms >= GPU_WAIT_LOG_MS) {
            logged = 1;
            g_gpu_waits_long++;
            gpu_log_wait("the GPU has not finished the previous frame", ms);
            pvr_c3d_gpu_dump();
            hwlog_flush(); /* on the card now, in case it never does */
        }
        if (!kicked && ms >= GPU_WAIT_KICK_MS) {
            kicked = 1;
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
        ms = (u32)((svcGetSystemTick() - t0) / TICKS_PER_MS);
        if (kicked) g_gpu_kicks_ok++;
        gpu_log_wait(kicked ? "frame begun after the recovery" : "frame begun", ms);
    }
    g_gpu_wait_t0 = 0;
    g_emu_where = where;
}

/* Bottom screen inside a C3D frame. src = HUD buffer to draw (-1 = none).
 * Skipped (and redrawn at the next present) when the command buffer is
 * nearly full. Afterwards the PVR program and vertex layout are bound
 * again, so the top pass never sees the text pass's pipeline. */
static void bottom_pass_body(int src, int hud);
static void bottom_pass(int src, int hud) {
    u32 w = emu_where_set(EW_C3D_BOTTOM);
    bottom_pass_body(src, hud);
    g_emu_where = w;
}

static void bottom_pass_body(int src, int hud) {
    if (gpuCmdBufSize - gpuCmdBufOffset < BOTTOM_CMD_WORDS + bottom_c3d_extra_words()) { /* keep C3D_FrameEnd's room */
        bottom_c3d_invalidate();
        return;
    }
    u64 t0 = svcGetSystemTick();
    C3D_AttrInfo ai = *C3D_GetAttrInfo();
    g_bottom_ai = ai; /* draw_hud binds it again after a boss name */
    g_hud_draw = src;
    bottom_c3d_draw(hud ? draw_hud : NULL, hud);
    C3D_BindProgram(&g_prog);
    C3D_SetAttrInfo(&ai);
    g_c3d_bottom_frames++;
    g_c3d_bottom_ticks += svcGetSystemTick() - t0;
}

/* No new top frame: redraw the bottom screen alone if it needs it (fps
 * text, HOME menu). Never waits for the GPU: if it is busy, the next
 * present tries again. capture (a screenshot is pending): waits for the GPU
 * and captures what is on screen (gpu_idle), the top keeping its picture.
 * Returns 0 (nothing new on the top screen). */
static int present_bottom_only(int capture) {
    int src = g_hud_shown, hud = src >= 0 && g_hud_nb[src] > 0;
    int want = bottom_c3d_wants_frame(0, hud, hud ? g_hud_key[src] : 0, hud ? g_hud_key_tex[src] : 0);
    if (capture) {
        u64 tw = svcGetSystemTick();
        gpu_frame_begin();
        g_c3d_wait_ticks += svcGetSystemTick() - tw;
    } else if (!want || !C3D_FrameBegin(C3D_FRAME_NONBLOCK)) return 0;
    gpu_time_sample();
    gpu_idle();
    /* The HUD drawn is that of the frame on the top screen (g_hud_shown), with the fog uniforms its top present
     * left in citro3d. Its textures are the cache's slots as they are now: with present=flip a render may be
     * held (rendered, not yet shown), and its get_tex calls may already have re-decoded a slot the shown HUD
     * samples (in place, when the GPU is idle), so this redraw can show the older HUD with newer texels until
     * the held render's flip redraws the bottom screen with its own HUD. Not deferred: it needs a rewrite of
     * a HUD texture between two renders and a text or HOME redraw in that window, for one bottom frame; and a
     * render can stay held for a long time (the game stopped rendering), which would freeze the fps text and
     * the HOME menu redraw for as long. */
    if (want) bottom_pass(src, hud);
    gpu_frame_end(g_c3d_frameend_flush ? GX_CMDLIST_FLUSH : 0); /* only the bottom target (if any) is transferred */
    if (want) {
        g_gpu_busy = 1;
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

static int pvr_c3d_present_inner(int force) {
    u32 now = (u32)dc_stats()->frames;
    /* the VRAM framebuffer when the game has not rendered for a while (boot screens, pictures the CPU
     * draws), never at a flip, and with present=flip not while FB_R_SOF1 shows one of our renders */
    int use_fb = !g_in_flip && (g_renders == 0 || now - g_last_render_frame > 30);
    if (use_fb && g_renders && g_cfg.present && fb_is_render()) use_fb = 0;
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
    if (!use_fb && !fresh) return present_bottom_only(g_shot_req);
    int hud = !use_fb && g_hud_nb[g_hud_build] > 0; /* HUD of the frame drawn now */

    /* No SYNCDRAW: at emulation speed far below 60 fps the vsync wait is pure
     * loss; vertex/index buffers are double-buffered. */
    u64 tw = svcGetSystemTick();
    gpu_frame_begin(); /* waits until the GPU has finished the previous frame */
    g_c3d_wait_ticks += svcGetSystemTick() - tw;
    g_emu_where = EW_C3D_DRAW; /* the callers put it back */
    {
        float d = gpu_time_sample();
        g_st.draw_ms_sum += d;
        if (d > g_st.draw_ms_max) g_st.draw_ms_max = d;
    }
    gpu_idle();
    C3D_RenderTarget *target = g_target;
    int ssaa = g_ssaa;
    u32 clear_bits = PVR_CLEAR_BITS;
#if PVR_GPU_AB
    ab_begin_frame(now, !use_fb && fresh);
    if (g_ab.knob == AB_SSAA_OFF) { /* the 240x400 target, plain transfer */
        target = g_target_lo;
        ssaa = 0;
    }
    if (target != g_cur_target) { /* inside a frame: no wait for the GX queue (citro3d's inFrame) */
        C3D_RenderTargetSetOutput(target, GFX_TOP, GFX_LEFT, target == g_target && g_ssaa ? DISPLAY_TRANSFER_FLAGS_SSAA : DISPLAY_TRANSFER_FLAGS);
        g_cur_target = target;
    }
    if (g_ab.knob == AB_CLEAR_ALL) clear_bits = C3D_CLEAR_ALL;
#endif
    /* colour only (see PVR_CLEAR_BITS): the background quad of draw_frame_gpu rewrites the depth */
#if PVR_GPU_AB
    if (g_ab.knob != AB_CLEAR_NONE)
#endif
        C3D_RenderTargetClear(target, (C3D_ClearBits)clear_bits, 0x000000FFu, 0);
    C3D_FrameDrawOn(target); /* viewport = the whole target: clip space is the same at either size */
    {   /* the picture: 320x240 at x 40 (4:3) or the whole screen (stretch); twice that in the supersampled target */
        int s = ssaa ? 2 : 1;
        C3D_SetScissor(GPU_SCISSOR_NORMAL, 0, g_top_x0 * s, 240 * s, (g_top_x0 + g_top_w) * s);
    }

    if (use_fb) {
        draw_framebuffer();
        g_inflight_use = 0; /* no cached texture in this frame */
        g_st.fb_frames++;
    } else {
        draw_frame_gpu();
        g_inflight_use = g_render_use ? g_render_use : 1;
    }
    g_shown_fb = (u8 *)gfxGetFramebuffer(GFX_TOP, GFX_LEFT, NULL, NULL);
    g_shown_fb_path = use_fb;
    g_last_fb_path = use_fb;
    /* Bottom screen in the same frame: when the HUD changed, appeared or vanished (a change of its textures alone,
     * the timer's hundredths, only every config bottom_redraw-th picture), or when the text changed. */
#if PVR_GPU_AB
    if (bottom_c3d_wants_frame(1, hud, hud ? g_hud_key[g_hud_build] : 0, hud ? g_hud_key_tex[g_hud_build] : 0) && g_ab.knob != AB_BOTTOM_OFF) bottom_pass(g_hud_build, hud);
#else
    if (bottom_c3d_wants_frame(1, hud, hud ? g_hud_key[g_hud_build] : 0, hud ? g_hud_key_tex[g_hud_build] : 0)) bottom_pass(g_hud_build, hud);
#endif
    /* GX_CMDLIST_FLUSH (config frameend_flush 1, the default): only the
     * command list is flushed; vertices, indices and textures are flushed
     * when they are written. 0: citro3d flushes the whole linear heap from
     * the CPU cache every frame (costly on hardware). */
    gpu_frame_end(g_c3d_frameend_flush ? GX_CMDLIST_FLUSH : 0);
    g_gpu_busy = 1;
#if PVR_GPU_AB
    g_ab.sub = g_ab.cur; /* the frame on the GPU: its GPU time (the next C3D_FrameBegin) belongs to this window */
#endif
    g_flight_verts = use_fb ? NULL : g_frame_verts;
    g_pend_verts = NULL;
    g_build ^= 1;
    g_hud_shown = hud ? g_hud_build : -1; /* the GPU reads it now; the next render fills the other */
    g_hud_build ^= 1;
    {
        float u = C3D_GetCmdBufUsage();
        if (u > g_st.cmdbuf_max) g_st.cmdbuf_max = u;
    }
    g_st.presents++;
    if (!use_fb && fresh) { /* STARTRENDER to here; the end of the render's own field counts 0 */
        g_st.lat_sum += (g_in_flip ? now : now - 1) - g_pend_field;
        g_st.lat_n++;
    }
#if HWTEST
    flush_log();
#endif
    g_pending = 0; /* a held render the framebuffer view replaced is dropped with it */
    g_held = 0;
    return 1;
}

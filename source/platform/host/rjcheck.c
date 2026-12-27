/* Host equality check of the render job (SA_RJ_CHECK; docs/design/fast-apps.md "Render job").
 *
 * What it proves. The render build has two parts (ta.h "the render job"): what has to see the guest's state at the
 * STARTRENDER (the emulation thread's part) and what reads only the snapshot (the job). The job may then run on
 * another core, later, while the guest runs on. This hook builds every render twice and compares:
 *   - INLINE: at the STARTRENDER, on the emulation thread, with the guest as it is then (the way the renderer has
 *     always built a frame: the HUD classifier reads the game's level itself, as pvr_hud_classify does);
 *   - DEFERRED: the same on the render-job worker (render_job_host.c), from the snapshot the emulation thread took
 *     (PvrHudSnap, the per-polygon texture array, ta.c's frame slot), started at the STARTRENDER (SA_RJ_CHECK=1:
 *     it runs while the guest goes on) or only at the next render (SA_RJ_CHECK=2: the guest has run a whole game
 *     frame, the capture went into other contexts, the registers, VRAM and RAM all moved on; the line "rjcheck:
 *     late:" counts the jobs for which that was so, and it must be all of them).
 * and memcmp's the draw order and counts (ta_frame_order), the HUD flags, info and collected HUD vertices and
 * batches, the shader-uniform inputs (z range, fog tables, alpha reference), and the batch table and index buffer
 * of the GPU path. The host has no citro3d, so the last two are a port of pvr_c3d.c's render_gpu (poly_batch,
 * window_move, hud_collect, hud_extra, fog_setup): the same code with the Tex pointer a token (a hash of the
 * texture's TCW and size, standing for what get_tex returns) and the GPU state words (batch_gpu_state: pure
 * functions of the batch's fields and the alpha reference) a mix of exactly the inputs they read. The copy is the
 * spec of the render job's copy of those functions in pvr_c3d.c (docs/design/fast-apps.md, "Render job").
 *
 * The render hook installed before this one (pvr_soft_render, or nothing under SA_NO_RENDER) runs after the
 * inline build, on the inline order, when SA_RJ_SOFT=1: the picture is what it always was; the final picture of a
 * run with and without the check must be the same bytes.
 *
 * SA_RJ_CHECK=1|2     on (early / late start of the deferred job)
 * SA_RJ_SOFT=1        run the downstream render hook too
 * SA_RJ_BREAK=hud     negative control: the deferred job reads the game itself (pvr_hud_classify, a new snapshot) instead of
 *                     using the snapshot; with SA_RJ_CHECK=2 the check must see differences
 * SA_RJ_BREAK=flip    negative control: one order entry of every 50th deferred result is changed
 * SA_RJ_BREAK=poke    negative control for the snapshot: in every render the game's level variable is set to a boss level
 *                     for a moment, the HUD is built again the legacy way (reading the game) and compared with the
 *                     snapshot-time build, then the variable is put back: the renders with a boss gauge must differ
 * SA_RJ_NO_FTZ=1      (render_job_host.c) the worker keeps the default FPU mode: a negative control for denormal depths
 * SA_RJ_SLOW=ms        the deferred job sleeps that long first (early mode): it straddles the next STARTRENDER, the joins wait
 * SA_RJ_JFIRST=1       ta_defer and stripjob (ta.h; SA_TA_DEFER=1|2, SA_STRIPJOB=1|2): the worker completes each frame (decodes the DMA
 *                     chunks, makes the triangles of the strips the TA kept) before the emulation thread's inline build touches it,
 *                     so that the decode runs on the job's thread, with its FPU mode; the inline build then runs on a completed
 *                     frame. With 2 what was made there is compared with the old way's vertices (ta.c, the host checks), chunk by
 *                     chunk and record by record; the reports print the verdicts.
 * SA_RJ_ALONE=path     no inline build and no comparison here: the job alone completes, orders and builds each frame, as on a
 *                     console, with nothing of it done at the STARTRENDER: beside the running guest (SA_RJ_CHECK=1, SA_RJ_SLOW), or
 *                     only when the next render comes (2: the TA has captured the next picture meanwhile). One line a render goes to
 *                     path: the hash of the completed capture (SA_PVRHASH's) and of everything the job built. Two runs whose
 *                     frames are made in other ways or at other times must write the same file (tools/gates.sh stripjob).
 *                     The line "rjcheck: cleaning:" counts the triangles the job made outside PvrFrame.dfr_first/dfr_count, the
 *                     range a console's renderer cleans for the GPU: it must be none.
 *                     With SA_PVRHASH_IN (main.c) a line leaves out the triangles that lie outside the picture, and has their
 *                     number at its end: two runs that differ in those alone are equal in their first 11 words.
 * SA_STRIPIDX=1|2      (ta.h "stripidx") the frames are drawn by index, as the 3DS renderer asks for it, but in the menus: the job
 *                     builds the list with the renderer's own loop (ta_strip_idx.h), and what it draws, triangle for triangle
 *                     (state and the 28 bytes of each corner, looked up through the index numbers), is compared with a build of
 *                     the same frame after its strips were made into triangles, here, from the records alone. Before that build
 *                     the slots that nobody filled are painted over: a look at one shows. SA_RJ_ALONE's lines say what is
 *                     drawn ("drawn"), and that and the capture's hash must be those of a run without.
 *                     A model of the console's GPU stands behind the vertex hooks: it reads a frame's arena and vertices until the
 *                     second render after it, and they must hold what the job left there ("rjcheck: gpu:").
 * SA_RJ_PLANT=busy     a fault: the hooks do not say that the GPU reads an arena. index: a wrong index number now and then. clean:
 *                     the end of the arena is not cleaned. plain: the triangles without a texture are in the arena alone. The checks
 *                     must find each (tools/gates.sh stripidx)
 * SA_RJ_FAIL=n         every n-th job gives its frame back untouched, as a job without memory does on a console: never completed
 * SA_RJ_QUIET=1       no per-mismatch lines
 * SA_RJ_FLAT_LOD=n    the flat-picture bias of pvr_c3d.c (config mipflat; RjJob.flat_lod) in 1/256 level: default
 *                     -256 (every top target without SSAA: 800x240 dots, 400x240 and each eye of 3D); 0 is SSAA on
 * SA_RJ_FLAT_TSP=0    the item boxes' pictures keep a level setting a model left in their TSP word (RjJob.flat_tsp 0);
 *                     default 1, as mipflat has it on every target. Both 0: mipflat=0 or mips=0
 * SA_RJ_SHARP_LOD=n   the level bias of every other polygon (config texsharp; RjJob.sharp_lod) in 1/256 level: default 0, as
 *                     texsharp; -64 .. -256 are its quarters of a level on those targets
 * SA_RJ_MIPMAKE=0     config mipmake 0 (RjJob.made): no polygon asks for its texture's made levels; default 1, as the apps
 * SA_RJ_TCUT=0        config tcut 0 (no cut-out cards); default on, as the apps
 * SA_RJ_PICLIST=1     list the textures of the flat batches against their size on the screen, and where a leftover
 *                     level setting was set back (pic_note)
 * Reports "rjcheck:" lines at the end of the run, with the host timing of each part. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <process.h>
#include <windows.h>
#undef FORCEINLINE /* core types.h has its own */

#include "host_env.h"
#include "core/extrawork.h"
#include "core/game/bottom_info.h"
#include "core/hw/dc_hw.h"
#include "core/hw/mem.h"
#include "core/game/pvr_hud.h"
#include "core/video/render_job.h"
#include "core/game/sa_vars.h"
#include "core/game/scene.h"
#include "core/video/ta.h"
#include "core/video/ta_strip_idx.h" /* its first half; the loop where IDX_BATCH is named */
#include "core/video/pvr_backdrop.h"
#include "core/video/pvr_mipmake.h"
#include "core/video/pvr_picflat.h"

/* main.c: SA_PVRHASH's hash of a completed and ordered frame, and its FNV-1a */
u32 pvr_frame_hash(const PvrFrame *f);
u32 host_fnv(u32 h, const void *p, size_t n);
extern f32 g_pvrhash_in; /* SA_PVRHASH_IN: the pictures without the triangles that lie outside of them */
u32 pvr_frame_hash_in(const PvrFrame *f, u32 *in, u32 *drawn);
int pvr_tri_outside(const PvrVert *v);

/* host-only clock of ta.c's slot_begin (the emulation thread's share of STARTRENDER) */
extern u64 (*g_ta_clock)(void);
extern u64 g_ta_prep_ticks, g_ta_prep_n;

#define RJ_MAX_POLYS (64u * 1024u)
#define RJ_MAX_TRIS (256u * 1024u)
#define RJ_MAX_VERTS (3u * 48000u) /* pvr_c3d.c g_c3d_maxverts */
#define RJ_MAX_BATCHES 8192
#define RJ_WIN_TRIS 21845u
#define RJ_HUD_MAX_TRIS 512
#define RJ_HUD_MAX_BATCHES 64
#define RJ_IDX_N (RJ_MAX_VERTS + 3u * RJ_MAX_BATCHES)

/* pvr_c3d.c's Batch with the GPU state words made of their inputs, the texture a token */
typedef struct RjBatch {
    u32 first, count;
    u32 isp, tsp, tcw;
    u8 list;
    u8 cut;
    u8 mk;
    s16 flat_lod;
    int ofs;
    void *tex;
    u32 base;
    u32 depth, alpha, blend, texenv;
    u32 src;                                  /* a frame drawn by index: 1 the arena */
} RjBatch;

typedef struct RjOut {
    int ok;                                   /* ta_frame_order succeeded */
    u32 counts[3];
    u32 *order;                               /* RJ_MAX_TRIS */
    /* render_inner's per-frame values and render_gpu's uniform inputs */
    u32 frame_w, frame_h, pt_ref, fog_color;
    float zmin, zscale, fog_dens;
    float fog_vis[128], fog_step[128];
    float xform[4], fogt[65][4];
    /* hud_classify / hud_collect */
    u8 *flags;                                /* RJ_MAX_POLYS */
    u32 npolys, hud_polys;
    PvrHudInfo info;
    PvrVert *hudv;                            /* RJ_HUD_MAX_TRIS * 3 */
    RjBatch hudb[RJ_HUD_MAX_BATCHES];
    u32 hud_nv, hud_nb, hud_fade_b, hud_under_nb;
    const char *hud_name;
    float name_x, name_y, name_s;
    /* render_gpu */
    PvrVert bgq[6];
    RjBatch *batches;                         /* RJ_MAX_BATCHES */
    u32 nb, nidx, drawn;
    u16 *idx;                                 /* RJ_IDX_N */
    u8 *memo;                                 /* RJ_MAX_POLYS: poly_vtx's verdicts */
    u32 pic_flat, pic_dadj, pic_cut, pic_tests, pic_scans, made; /* pvr_c3d.c RjResult.pic_*, .made */
    int by_index;                             /* stripidx: drawn by index, from ... */
    TaFrameStrips st;
    TaIdxAt idx_at;                           /* where the batch loop is */
} RjOut;

typedef struct RjJob {
    const PvrFrame *f;
    PvrHudSnap snap;
    void **ptex;                              /* per polygon: the texture token or NULL */
    u32 npolys;
    u32 frame_no;
    u64 field;                                /* the guest's field at the STARTRENDER */
    int cat;
    RjOut *def;                               /* where the deferred build goes */
    const PvrVert *before;                    /* SA_RJ_ALONE: the vertices at the STARTRENDER */
    const u32 *strips;                        /* stripidx: the arena (ta_frame_by_index); NULL: not drawn by index */
    const u8 *own;                            /* stripidx: a triangle: 1 made by the emulation thread, 0 left to the job */
    u32 extra;                                /* the kind of extra work at the job's start (SA_KEYMIX=2, 3; extrawork.h) */
} RjJob;

static int g_mode;                            /* 1 early, 2 late */
static int g_flat_lod = -256, g_flat_tsp = 1, g_tcut; /* SA_RJ_FLAT_LOD, SA_RJ_FLAT_TSP, SA_RJ_TCUT */
static int g_sharp_lod;                       /* SA_RJ_SHARP_LOD */
static int g_made;                            /* SA_RJ_MIPMAKE */
static u64 g_made_batches;                    /* the inline builds' batches that ask for made levels */
static u64 g_pic_flat, g_pic_dadj, g_pic_cut, g_pic_tests, g_pic_scans, g_pic_renders, g_pic_changes; /* the inline builds' sums */
static u64 g_pic_batches;                     /* the inline builds' batches (every list), for a mipflat on/off count */
static int g_piclist;                         /* SA_RJ_PICLIST: the flat batches' textures (pic_note) */
static u64 g_pic_hud, g_pic_hud_mip;          /* SA_RJ_PICLIST: HUD polygon starts left to the bottom screen, and
                                               * those the flat rule would test with hud=top (mip-mapped) */
static int g_soft, g_quiet, g_break, g_slow_ms, g_jfirst;          /* g_break: 1 hud, 2 flip */
static FILE *g_alone;                         /* SA_RJ_ALONE */
static int g_fail_every;                      /* SA_RJ_FAIL */
static void (*g_next)(const PvrFrame *);
static RjOut g_ref, g_def;
static RjJob g_jobs[2];                       /* ping-pong: the job in flight owns one while the next snapshot fills the other */
static void **g_ptexs[2];
static int g_jk;
static int g_have_job;                        /* a job is in flight */
/* The late mode's start. A job waits until it is called by its number (its render), never for a signal alone: the next render's
 * hook calls it, and so does whoever has to wait for it (join_previous, which the TA calls too when it needs what a job holds),
 * so a signal can be left over from the job before, and the next job would start at once. */
static void *g_gate;                          /* "look again": a job was called */
static volatile LONG g_called, g_begun;       /* the render whose job may start; the last one whose job did */
static u32 g_posted;                          /* the render whose job was posted last */
static u64 g_met, g_late;                     /* late mode: posted jobs a next render came for; of them, not begun until then */
static PvrVert *g_before[2];                  /* SA_RJ_ALONE: the capture's vertices as the emulation thread left them ... */
static u32 g_before_cap[2];                   /* ... (triangles there is room for; ping-pong as g_ptexs) */
static u64 g_range_pics, g_range_tris, g_range_out; /* pictures with a range to clean, its triangles, triangles made outside it */
static int g_plant;                           /* SA_RJ_PLANT: 1 busy, 2 index, 3 clean, 4 plain */
static u8 *g_owns[2];                         /* RjJob.own, ping-pong (RJ_MAX_TRIS) */
static u64 g_ix_pics, g_ix_menus, g_ix_tris, g_ix_arena, g_ix_bad, g_ix_src; /* stripidx: pictures by index, pictures left out in the
                                               * menus, triangles compared, of them from the arena, pictures that differ, changes of the source */
static u64 g_ix_own, g_ix_kb, g_ix_unclean;   /* triangles in the range of the emulation thread's own; bytes cleaned for it; corners
                                               * the GPU reads from memory that nobody cleaned */
static u64 g_ix_broken, g_ix_nan, g_ix_bpics, g_ix_uv; /* corners by index whose place is not finite, of them not a number in x or y (the
                                               * vertex programs hide those), the pictures with one; odd texture coordinates */
static u64 g_ix_plain, g_ix_plain_old;        /* triangles without a texture in the arena, of them not in verts as well */
static long long g_qf;
static SceneCtx g_sc;

static u64 g_renders, g_compared, g_bad_renders, g_bad[16], g_skipped_order;
static u64 g_hud_frames, g_gauge_frames, g_extra_frames, g_extra_quads, g_trans_frames;
static u64 g_poke_n, g_poke_diff, g_poke_gauge;
static u64 g_snap_level_changes, g_snap_extra_changes, g_snap_marker; /* the game's HUD variables moved between two renders */
static PvrHudSnap g_prev_snap;
static int g_prev_snap_valid;
static u64 g_max_tris, g_max_batches, g_max_idx, g_max_polys;
static u64 g_cat_renders[SC_NCAT];
enum { P_ORDER, P_COUNTS, P_UNIF, P_FLAGS, P_INFO, P_HUDV, P_HUDB, P_BG, P_BATCH, P_IDX, P_N };
static const char *k_part[P_N] = {"order", "counts", "uniforms", "hud flags", "hud info", "hud vertices", "hud batches",
                                  "background quad", "batches", "indices"};

/* ---- timing ---------------------------------------------------------------------------------------------- */
typedef struct Series { float *v; u32 n, cap; double sum; } Series;
enum { T_PREP, T_SNAP, T_ORDER, T_CLASSIFY, T_COLLECT, T_LOOP, T_UNIF, T_JOB, T_N };
static const char *k_tname[T_N] = {"TA prep (slot_begin)", "snapshot (HUD, texture array)", "draw order (ta_frame_order)",
                                   "HUD classify", "HUD collect", "index and batch loop", "uniform inputs", "job total"};
static Series g_t[T_N][SC_NCAT + 1];          /* by scene category; the last row: all */

static double now_us(void) {
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1e6 / (double)g_qf;
}
static u64 clock_ticks(void) {
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (u64)c.QuadPart;
}
static void series_add(Series *s, double us) {
    if (s->n == s->cap) {
        s->cap = s->cap ? s->cap * 2 : 4096;
        s->v = (float *)host_realloc(s->v, s->cap * sizeof(float));
    }
    s->v[s->n++] = (float)us;
    s->sum += us;
}
static void t_add(int t, int cat, double us) {
    series_add(&g_t[t][cat], us);
    series_add(&g_t[t][SC_NCAT], us);
}
static int cmp_f(const void *a, const void *b) {
    float x = *(const float *)a, y = *(const float *)b;
    return x < y ? -1 : x > y;
}
static double pct(Series *s, double p) {
    if (!s->n) return 0;
    qsort(s->v, s->n, sizeof(float), cmp_f);
    return s->v[(u32)((s->n - 1) * p)];
}

/* ---- the copy of pvr_c3d.c's job-side code ------------------------------------------------------------------- */

static void *tex_token(u32 tcw, u32 tsp) {
    return (void *)(uintptr_t)(((tcw ^ ((tsp & 0x3F) << 26)) * 2654435761u) | 1u);
}

/* batch_gpu_state: the words are functions of the batch's isp/tsp/list/ofs, whether it has a texture, and the alpha
 * reference (PT_ALPHA_REF); here a mix of exactly those. */
static u32 mix(u32 h, u32 v) { return (h ^ v) * 16777619u; }
static void batch_state(RjBatch *b, u32 pt_ref) {
    u32 h = mix(mix(mix(2166136261u, b->isp), b->tsp), b->list);
    b->depth = mix(mix(h, (b->isp >> 29) & 7), b->cut);
    b->alpha = mix(h, b->list == PVR_LIST_PUNCH ? pt_ref : b->cut ? 0x180u : 0);
    b->blend = mix(h, b->list == PVR_LIST_TRANS ? b->tsp >> 26 : 0);
    b->texenv = mix(mix(h, b->ofs), b->tex != NULL);
}

static void new_batch_from(RjBatch *b, const PvrPoly *pp, void *tex, u32 first, u32 base) {
    memset(b, 0, sizeof *b);
    b->first = first;
    b->base = base;
    b->isp = pp->isp;
    b->tsp = pp->tsp;
    b->tcw = pp->tcw;
    b->list = pp->list;
    b->ofs = ((pp->isp >> 24) & 1) && ((pp->isp >> 25) & 1);
    b->tex = ((pp->isp >> 25) & 1) ? tex : NULL;
}

/* render_inner's values from the snapshot, and fog_setup */
static void uniforms(const RjJob *j, RjOut *o) {
    const PvrFrame *f = j->f;
    u32 tc = PVR_REG(f, 0x005F813Cu);
    u32 w = ((tc & 0x3F) + 1) * 32, h = (((tc >> 16) & 0xF) + 1) * 32;
    o->frame_w = w > 640 ? 640 : w;
    o->frame_h = h > 480 ? 480 : h;
    float zmin = u2f(PVR_REG(f, 0x005F8088u)), zmax = zmin;
    if (f->vert_zmin <= f->vert_zmax) {
        if (f->vert_zmin < zmin) zmin = f->vert_zmin;
        if (f->vert_zmax > zmax) zmax = f->vert_zmax;
    }
    if (!(zmin > 0.0f)) zmin = 0.0f;
    float range = zmax - zmin;
    o->zmin = zmin;
    o->zscale = range > 0.0f ? 0.98f / range : 0.0f;
    o->pt_ref = PVR_REG(f, 0x005F811Cu) & 0xFF;
    u32 fc = PVR_REG(f, 0x005F80B0u);
    o->fog_color = ((fc >> 16) & 0xFF) | (fc & 0xFF00) | ((fc & 0xFF) << 16);
    u32 d = PVR_REG(f, 0x005F80B8u);
    s32 e = (s8)(d & 0xFF);
    float dens = (float)((d >> 8) & 0xFF) / 128.0f;
    while (e > 0) { dens *= 2.0f; e--; }
    while (e < 0) { dens *= 0.5f; e++; }
    o->fog_dens = dens;
    for (u32 i = 0; i < 128; i++) {
        u32 entry = PVR_REG(f, 0x005F8200u + i * 4);
        float hi = (float)((entry >> 8) & 0xFF), lo = (float)(entry & 0xFF);
        o->fog_vis[i] = 1.0f - hi / 255.0f;
        o->fog_step[i] = (hi - lo) / 255.0f;
    }
    const int top_w = 320;
    o->xform[0] = -((float)top_w / 200.0f) / (float)o->frame_w;
    o->xform[1] = -2.0f / (float)o->frame_h;
    o->xform[2] = o->zscale;
    o->xform[3] = -o->zmin;
    for (int r = 0; r < 64; r++) {
        o->fogt[r][0] = o->fog_vis[r];
        o->fogt[r][1] = o->fog_step[r];
        o->fogt[r][2] = o->fog_vis[r + 64];
        o->fogt[r][3] = o->fog_step[r + 64];
    }
    o->fogt[64][0] = o->fogt[64][1] = o->fogt[64][3] = 0.0f;
    o->fogt[64][2] = o->fog_vis[127] + o->fog_step[127];
}

/* hud_extra: the extras as batches of quads (the snapshot's quads and textures) */
static void hud_extra(const RjJob *j, const PvrHudSnap *snap, RjOut *o, u32 *nv, u32 *nb) {
    float sx = (float)o->frame_w / 320.0f, sy = (float)o->frame_h / 240.0f;
    for (u32 i = 0; i < snap->nextra && *nb < RJ_HUD_MAX_BATCHES && *nv + 6 <= RJ_HUD_MAX_TRIS * 3; i++) {
        const PvrHudQuad *q = &snap->extra[i];
        RjBatch *b = &o->hudb[(*nb)++];
        memset(b, 0, sizeof(*b));
        b->first = *nv;
        b->count = 6;
        b->isp = q->isp;
        b->tsp = q->tsp;
        b->tcw = q->tcw;
        b->list = PVR_LIST_TRANS;
        b->tex = snap->extra_tex[i];
        batch_state(b, o->pt_ref);
        static const u8 kx[6] = {0, 1, 0, 0, 1, 1}, ky[6] = {0, 0, 1, 1, 0, 1};
        for (int k = 0; k < 6; k++) {
            PvrVert *v = &o->hudv[(*nv)++];
            v->x = (kx[k] ? q->x1 : q->x0) * sx;
            v->y = (ky[k] ? q->y1 : q->y0) * sy;
            v->z = 0.5f;
            v->u = kx[k] ? q->u1 : q->u0;
            v->v = ky[k] ? q->v1 : q->v0;
            v->col = q->col;
            v->ofs = 0;
        }
    }
    (void)j;
}

/* under_col: the menu picture's colour times bottom_dim (the host has no config: 100) */
#define RJ_UNDER_DIM 100
static u32 under_col(u32 c, int dim) {
    if (dim >= 100) return c;
    u32 o = c & 0xFF000000u;
    for (int s = 0; s < 24; s += 8) o |= ((((c >> s) & 255u) * (u32)dim + 50u) / 100u) << s;
    return o;
}

/* hud_synth (the title): the mesh's picture as eight quads */
static void hud_synth(const RjJob *j, const PvrHudInfo *hi, RjOut *o, u32 *nv, u32 *nb) {
    for (u32 k = 0; k < hi->nsynth && *nb < RJ_HUD_MAX_BATCHES && *nv + 6 <= RJ_HUD_MAX_TRIS * 3; k++) {
        const u32 poly = hi->synth[k].poly;
        const PvrPoly *pp = &j->f->polys[poly];
        RjBatch *b = &o->hudb[(*nb)++];
        memset(b, 0, sizeof(*b));
        b->first = *nv;
        b->count = 6;
        b->isp = pp->isp & ~(1u << 24);
        b->tsp = pp->tsp | (3u << 15);
        b->tcw = pp->tcw;
        b->list = PVR_LIST_TRANS;
        b->tex = j->ptex[poly];
        batch_state(b, o->pt_ref);
        const u32 col = under_col(hi->synth[k].col, RJ_UNDER_DIM);
        static const u8 kx[6] = {0, 1, 0, 0, 1, 1}, ky[6] = {0, 0, 1, 1, 0, 1};
        for (int q = 0; q < 6; q++) {
            PvrVert *v = &o->hudv[(*nv)++];
            v->x = kx[q] ? hi->synth[k].x1 : hi->synth[k].x0;
            v->y = ky[q] ? hi->synth[k].y1 : hi->synth[k].y0;
            v->z = 0.5f;
            v->u = (float)kx[q];
            v->v = (float)ky[q];
            v->col = col;
            v->ofs = 0;
        }
    }
}

/* hud_collect (the HUD on the bottom screen, j->hud 2: PVR_HUD polygons always taken) */
static void hud_collect(const RjJob *j, const PvrHudSnap *snap, RjOut *o) {
    const PvrFrame *f = j->f;
    const u8 *fl = o->flags;
    const PvrHudInfo *hi = &o->info;
    PvrVert *out = o->hudv;
    RjBatch *bs = o->hudb;
    u32 nb = 0, nv = 0, cur = 0xFFFFFFFFu, fade_b = 0xFFFFFFFFu, under_nb = 0;
    RjBatch *b = NULL;
    int name = pvr_hud_name_shown(hi), extra_done = 0, synth_done = 0;
    u32 count = o->hud_polys;
    u32 i0 = f->n_opaque + f->n_punch, i1 = count ? i0 + f->n_trans : i0;
    if (hi->under || hi->nsynth) { /* the game's menu picture: the whole draw order */
        i0 = 0;
        i1 = f->n_opaque + f->n_punch + f->n_trans;
    }
    for (u32 i = i0; i < i1 && nv + 3 <= RJ_HUD_MAX_TRIS * 3; i++) {
        u32 t = f->order[i], pi = f->tri_poly[t];
        u8 m = fl[pi];
        if (!(m & (PVR_HUD | PVR_HUD_MIRROR | PVR_HUD_UNDER | PVR_HUD_MESH))) continue;
        if (m & PVR_HUD_MESH) {
            if (!synth_done && nv + 6 * PVR_HUD_TILES <= RJ_HUD_MAX_TRIS * 3) {
                hud_synth(j, hi, o, &nv, &nb);
                under_nb = nb;
                b = NULL;
                cur = 0xFFFFFFFFu;
            }
            synth_done = 1;
            continue;
        }
        if (name && pvr_hud_is_label(m)) continue;
        const PvrPoly *pp = &f->polys[pi];
        if (pi != cur) {
            cur = pi;
            if (!extra_done && (m & PVR_HUD_MIRROR)) {
                hud_extra(j, snap, o, &nv, &nb);
                extra_done = 1;
                b = NULL;
            }
            int fade1 = name && (m & PVR_HUD_MIRROR) && fade_b == 0xFFFFFFFFu;
            if (!b || fade1 || pp->isp != b->isp || pp->tsp != b->tsp || pp->tcw != b->tcw) {
                if (nb == RJ_HUD_MAX_BATCHES) break;
                if (fade1) fade_b = nb;
                b = &bs[nb++];
                new_batch_from(b, pp, j->ptex[pi], nv, 0);
                batch_state(b, o->pt_ref);
            }
        }
        const PvrVert *v = &f->verts[t * 3];
        for (int k = 0; k < 3; k++) {
            PvrVert p = v[k];
            pvr_hud_place(hi, f->tri_poly[t], m, &p.x, &p.y);
            if (m & PVR_HUD_UNDER) p.col = under_col(p.col, RJ_UNDER_DIM);
            out[nv++] = p;
        }
        b->count += 3;
        if (m & PVR_HUD_UNDER) under_nb = nb;
    }
    if (!extra_done) hud_extra(j, snap, o, &nv, &nb);
    o->hud_under_nb = under_nb;
    o->hud_nv = nv;
    o->hud_nb = nb;
    o->hud_fade_b = fade_b < nb ? fade_b : nb;
    o->hud_name = NULL;
    float x, y, s;
    if (name && nb && pvr_hud_name_place(hi, &x, &y, &s)) {
        o->hud_name = hi->name;
        o->name_x = x;
        o->name_y = y;
        o->name_s = s;
    }
}

/* pvr_c3d.c's flat pictures (config mipflat) and cut-out cards (config tcut): poly_vtx, poly_cut_hdr, poly_pic */
#define PIC_FLAT 0x01u
#define PIC_OPAQUE 0x02u
static u32 poly_vtx(RjOut *o, const PvrFrame *f, u32 pi, u32 tr, u32 need) {
    u8 *m = pi < RJ_MAX_POLYS ? &o->memo[pi] : NULL;
    const u32 known = m ? (u32)*m >> 4 : 0;
    if ((known & need) == need) return *m & 0x0Fu;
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
    while (lo < hi) {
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
    o->pic_scans++;
    const u32 vals = (m ? *m & 0x0Fu & ~need : 0) | v;
    if (m) *m = (u8)(((known | need) << 4) | vals);
    return vals;
}
static int poly_cut_hdr(const PvrPoly *pp) {
    u32 tsp = pp->tsp;
    /* text_cand's PCW and picture format whatever the filter: the text windows and the intro's story-text pages */
    const int text = (pp->pcw & 0xE000007Fu) == 0x8000000Au && (pp->tcw & 0xFE000000u) == 0x04000000u;
    if (pp->list != PVR_LIST_TRANS || !((pp->isp >> 25) & 1) || ((tsp >> 29) & 7) != 4 || ((tsp >> 26) & 7) != 5 ||
        ((pp->tcw >> 27) & 7) != 0 || ((tsp >> 19) & 1) || ((tsp >> 6) & 3) == 2 || text)
        return 0;
    return (tsp >> 20) & 1 ? 2 : 1;
}
static void poly_pic(RjOut *o, const PvrFrame *f, const PvrPoly *pp, u32 pi, u32 tr, s16 *flat, u32 *tsp, u8 *cut) {
    if (!((pp->isp >> 25) & 1)) return;
    const int mip = pp->list == PVR_LIST_TRANS && (pp->tcw >> 31);
    const u32 own = mip && g_flat_tsp ? pvr_pic_tsp(pp->pcw, pp->tsp, f->verts[tr * 3].z) : pp->tsp;
    const int want_flat = mip && (g_flat_lod || own != pp->tsp);
    const int want_cut = g_tcut ? poly_cut_hdr(pp) : 0;
    if (!want_flat && !want_cut) return;
    o->pic_tests++;
    const u32 need = (want_flat ? PIC_FLAT : 0u) | (want_cut == 2 ? PIC_OPAQUE : 0u);
    const u32 v = need ? poly_vtx(o, f, pi, tr, need) : 0;
    if (want_flat && (v & PIC_FLAT)) {
        *flat = (s16)g_flat_lod;
        *tsp = own;
    }
    if (want_cut == 1 || (want_cut == 2 && (v & PIC_OPAQUE))) *cut = 1;
}

/* pvr_c3d.c's made levels (config mipmake): which polygons ask for them */
static u32 poly_flat_idx(RjOut *o, const PvrFrame *f, u32 pi, u32 tr) {
    u8 *m = pi < RJ_MAX_POLYS ? &o->memo[pi] : NULL;
    if (m && *m) return *m & PIC_FLAT;
    const u32 v = ta_idx_flat(f, &o->idx_at, pi, tr) ? PIC_FLAT : 0;
    if (m) *m = (u8)(PIC_FLAT << 4 | v);
    return v;
}
static int poly_made(RjOut *o, const PvrFrame *f, const PvrPoly *pp, u32 pi, u32 tr) {
    if (!((pp->isp >> 25) & 1) || !pvr_made_levels(pp->tcw, pp->tsp) || !pvr_made_fits(pp->list, pp->tcw, pp->tsp)) return 0;
    if (o->by_index && pp->list == PVR_LIST_OPAQUE) return !poly_flat_idx(o, f, pi, tr);
    return !(poly_vtx(o, f, pi, tr, PIC_FLAT) & PIC_FLAT);
}

/* SA_RJ_PICLIST=1: which textures the flat rule reaches. For the first polygon of every flat batch of the inline
 * builds: its texture (TCW, TSP size) against its size on the screen (the polygon's box in frame pixels), so that a
 * small or moving sprite the bias samples one level finer than before can be found. One row per texture at the end:
 * batches, renders (first, last), the box's larger side (min, max), the Dreamcast's texels per pixel on that side
 * (min, max; the level it takes is about log2 of that, and the GPU's level with the bias), how often the box moved
 * (its centre by more than 2 pixels) or changed size from one render with it to the next, the scene kinds, and the
 * batches whose TSP word was set back by pvr_pic_tsp, with the fields of the first and the last. */
#define PIC_LIST_N 512
typedef struct PicRow {
    u32 tcw, tsz, pcw, batches, renders, first, last, last_seen, moves, rescales, cats, field0, field1, dadj, dadj0, dadj1;
    float smin, smax, rmin, rmax, cx, cy, side;
} PicRow;
static PicRow g_pic_rows[PIC_LIST_N];
static u32 g_pic_nrows, g_pic_lost;
static void pic_note(const PvrFrame *f, u32 pi, u32 frame_no, int cat, int dadj) {
    const PvrPoly *pp = &f->polys[pi];
    u32 lo = 0, hi = f->ntris;
    while (lo < hi) {
        u32 k = (lo + hi) >> 1;
        if (f->tri_poly[k] < pi) lo = k + 1;
        else hi = k;
    }
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (u32 t = lo; t < f->ntris && f->tri_poly[t] == pi; t++)
        for (int k = 0; k < 3; k++) {
            const PvrVert *q = &f->verts[t * 3 + k];
            if (q->x < x0) x0 = q->x;
            if (q->x > x1) x1 = q->x;
            if (q->y < y0) y0 = q->y;
            if (q->y > y1) y1 = q->y;
        }
    const u32 tw = 8u << ((pp->tsp >> 3) & 7), th = 8u << (pp->tsp & 7);
    const float w = x1 - x0, h = y1 - y0, side = w > h ? w : h;
    const float rw = w > 0.5f ? (float)tw / w : 0.0f, rh = h > 0.5f ? (float)th / h : 0.0f;
    const float ratio = rw > rh ? rw : rh, cx = (x0 + x1) * 0.5f, cy = (y0 + y1) * 0.5f;
    const u32 tsz = tw << 16 | th;
    PicRow *r = NULL;
    for (u32 i = 0; i < g_pic_nrows; i++)
        if (g_pic_rows[i].tcw == pp->tcw && g_pic_rows[i].tsz == tsz) { r = &g_pic_rows[i]; break; }
    if (!r) {
        if (g_pic_nrows >= PIC_LIST_N) { g_pic_lost++; return; }
        r = &g_pic_rows[g_pic_nrows++];
        memset(r, 0, sizeof *r);
        r->tcw = pp->tcw; r->tsz = tsz; r->pcw = pp->pcw; r->first = frame_no;
        r->smin = r->rmin = 1e9f;
        r->field0 = (u32)dc_stats()->frames;
    } else if (r->last_seen + 1 == frame_no) { /* the render before had it too */
        if (fabsf(cx - r->cx) > 2.0f || fabsf(cy - r->cy) > 2.0f) r->moves++;
        if (fabsf(side - r->side) > 1.0f) r->rescales++;
    }
    if (r->last_seen != frame_no) r->renders++;
    r->batches++;
    r->last = r->last_seen = frame_no;
    r->field1 = (u32)dc_stats()->frames;
    if (dadj) {
        if (!r->dadj++) r->dadj0 = r->field1;
        r->dadj1 = r->field1;
    }
    r->cx = cx; r->cy = cy; r->side = side;
    r->cats |= 1u << (cat & 31);
    if (side < r->smin) r->smin = side;
    if (side > r->smax) r->smax = side;
    if (ratio < r->rmin) r->rmin = ratio;
    if (ratio > r->rmax) r->rmax = ratio;
}
static int pic_row_cmp(const void *a, const void *b) {
    const PicRow *x = (const PicRow *)a, *y = (const PicRow *)b;
    return x->batches < y->batches ? 1 : x->batches > y->batches ? -1 : 0;
}
static void pic_list_print(void) {
    qsort(g_pic_rows, g_pic_nrows, sizeof(PicRow), pic_row_cmp);
    printf("rjcheck: piclist: %u textures in flat batches (%u not listed: table full); columns: TCW, texture, PCW, "
           "batches, renders (first-last, fields), screen side min-max (frame px), texels a pixel min-max, moves, "
           "rescales, scenes\n", g_pic_nrows, g_pic_lost);
    printf("rjcheck: piclist: HUD polygon starts (drawn on the bottom screen here): %llu, with a mip-mapped texture "
           "(the flat rule would test them with hud=top): %llu\n", (unsigned long long)g_pic_hud,
           (unsigned long long)g_pic_hud_mip);
    for (u32 i = 0; i < g_pic_nrows; i++) {
        const PicRow *r = &g_pic_rows[i];
        printf("rjcheck: piclist %08X %3ux%-3u pcw %08X %6u %5u (%5u-%-5u, f%u-%u) side %5.1f-%5.1f tpp %5.2f-%5.2f "
               "moves %5u rescales %5u scenes", r->tcw, r->tsz >> 16, r->tsz & 0xFFFF, r->pcw, r->batches, r->renders,
               r->first, r->last, r->field0, r->field1, r->smin, r->smax, r->rmin, r->rmax, r->moves, r->rescales);
        for (int c = 0; c < SC_NCAT; c++)
            if (r->cats >> c & 1) printf(" %s", scene_cat_name(c));
        if (r->dadj) printf(" set back %u (f%u-%u)", r->dadj, r->dadj0, r->dadj1);
        printf("\n");
    }
}

/* poly_batch / window_move of render_gpu */
static RjBatch *poly_batch(RjOut *o, const PvrFrame *f, u32 pi, u32 tr, void *tex, RjBatch *b, u32 n, u32 base) {
    const PvrPoly *pp = &f->polys[pi];
    s16 flat = (s16)g_sharp_lod;
    u8 cut = 0;
    u32 tsp = pp->tsp;
    if (g_flat_lod | g_flat_tsp | g_tcut) poly_pic(o, f, pp, pi, tr, &flat, &tsp, &cut);
    const u8 mk = g_made && poly_made(o, f, pp, pi, tr);
    if (mk) flat = (s16)pvr_made_bias(g_made, -256, g_sharp_lod);
    if (b && pp->isp == b->isp && tsp == b->tsp && pp->tcw == b->tcw && pp->list == b->list && b->cut == cut &&
        b->flat_lod == flat && b->mk == mk)
        return b;
    if (o->nb >= RJ_MAX_BATCHES) return NULL;
    if (b) b->count = n - b->first;
    b = &o->batches[o->nb++];
    new_batch_from(b, pp, tex, (n + 3) & ~3u, base);
    b->tsp = tsp;
    b->cut = cut;
    b->flat_lod = flat;
    b->mk = mk;
    o->made += mk;
    o->pic_flat += !mk && flat != g_sharp_lod;
    o->pic_dadj += tsp != pp->tsp;
    o->pic_cut += cut;
    batch_state(b, o->pt_ref);
    return b;
}
static RjBatch *window_move(RjOut *o, RjBatch *b, u32 t, u32 n, u32 *base) {
    *base = t > RJ_WIN_TRIS / 2 ? t - RJ_WIN_TRIS / 2 : 0;
    if (n != b->first) {
        if (o->nb >= RJ_MAX_BATCHES) return NULL;
        b->count = n - b->first;
        RjBatch *nb = &o->batches[o->nb++];
        *nb = *b;
        nb->first = (n + 3) & ~3u;
        nb->count = 0;
        b = nb;
    }
    b->base = *base;
    return b;
}

/* the loop of a frame drawn by index: the renderer's own */
#define IDX_BATCH RjBatch
#define IDX_PARAMS const RjJob *j, RjOut *o
#define IDX_POLY(pi, tr, b, n, base, at) (o->idx_at = (at), poly_batch(o, j->f, pi, tr, j->ptex[pi], b, n, base))
#define IDX_WINDOW(b, tr, n, base) window_move(o, b, tr, n, base)
#define IDX_WIN_TRIS RJ_WIN_TRIS
#include "core/video/ta_strip_idx.h"

/* render_gpu's batches and indices, with hud_classify first. legacy: the HUD classifier reads the game itself. */
static void build(const RjJob *j, RjOut *o, int legacy, int timed, int cat) {
    const PvrFrame *f = j->f;
    double t0 = timed ? now_us() : 0;
    memset(o->counts, 0, sizeof o->counts);
    o->ok = ta_frame_order(f);
    if (!o->ok) { o->nb = o->nidx = o->hud_nb = o->hud_under_nb = 0; return; }
    o->counts[0] = f->n_opaque;
    o->counts[1] = f->n_punch;
    o->counts[2] = f->n_trans;
    u32 total = f->n_opaque + f->n_punch + f->n_trans;
    memcpy(o->order, f->order, total * sizeof(u32));
    double t1 = timed ? now_us() : 0;
    if (timed) t_add(T_ORDER, cat, t1 - t0);

    uniforms(j, o);
    double t2 = timed ? now_us() : 0;
    if (timed) t_add(T_UNIF, cat, t2 - t1);

    /* hud_classify */
    o->npolys = pvr_frame_npolys(f);
    if (o->npolys > RJ_MAX_POLYS) o->npolys = RJ_MAX_POLYS;
    o->hud_nb = 0;
    o->hud_name = NULL;
    o->hud_polys = legacy ? pvr_hud_classify(f, o->flags, RJ_MAX_POLYS, &o->info)
                          : pvr_hud_classify_snap(f, o->flags, RJ_MAX_POLYS, &o->info, &j->snap);
    double t3 = timed ? now_us() : 0;
    if (timed) t_add(T_CLASSIFY, cat, t3 - t2);
    hud_collect(j, &j->snap, o);
    double t4 = timed ? now_us() : 0;
    if (timed) t_add(T_COLLECT, cat, t4 - t3);
    const u8 *hud_skip = o->hud_polys ? o->flags : NULL;

    /* render_gpu */
    u16 *ib = o->idx;
    o->nb = 0;
    {
        RjBatch *b = &o->batches[o->nb++];
        u32 c[4]; /* as the 3DS: the colours of the picture's corners */
        pvr_backdrop_corners(f, (float)o->frame_w, (float)o->frame_h, 1, c);
        float z = u2f(PVR_REG(f, 0x005F8088u));
        static const u8 q[6] = {0, 1, 2, 2, 1, 3};
        for (int k = 0; k < 6; k++) {
            PvrVert *v = &o->bgq[k];
            v->x = (float)(q[k] & 1 ? o->frame_w : 0);
            v->y = (float)(q[k] & 2 ? o->frame_h : 0);
            v->z = z > 0 ? z : 1e-6f;
            v->u = v->v = 0.0f;
            v->col = c[q[k]];
            v->ofs = 0;
        }
        memset(b, 0, sizeof(*b));
        b->count = 6;
        b->isp = 7u << 29;
        b->tsp = 0x20800000u;
        b->list = 0xFF;
        batch_state(b, o->pt_ref);
    }
    const u32 *order = f->order, *tri_poly = f->tri_poly;
    u32 lim = total < (RJ_MAX_VERTS - 6) / 3 ? total : (RJ_MAX_VERTS - 6) / 3;
    u32 cur_poly = 0xFFFFFFFFu, base = 0, i;
    RjBatch *b = NULL;
    u16 *p = ib;
    o->pic_flat = o->pic_dadj = o->pic_cut = o->pic_tests = o->pic_scans = o->made = 0;
    if (g_flat_lod | g_flat_tsp | g_tcut | g_made) memset(o->memo, 0, o->npolys);
    u32 changes = 0, last_hud = 0xFFFFFFFFu;
    o->by_index = j->strips && ta_frame_strips(f, &o->st);
    if (o->by_index) {
        i = ta_idx_loop(j, o, f, &o->st, hud_skip, lim, ib, &b, &p);
        if (g_plant == 2 && j->frame_no % 200 == 7 && p - ib > 40) p[-20] ^= 1;
        goto loop_done;
    }
    for (i = 0; i < lim; i++) {
        u32 t = order[i];
        u32 pi = tri_poly[t];
        if (pi != cur_poly) {
            if (UNLIKELY(hud_skip != NULL) && (hud_skip[pi] & PVR_HUD)) {
                if (timed && g_piclist && pi != last_hud) { /* what hud=top would draw on the top screen */
                    const PvrPoly *hp = &f->polys[pi];
                    g_pic_hud++;
                    g_pic_hud_mip += hp->list == PVR_LIST_TRANS && ((hp->isp >> 25) & 1) && (hp->tcw >> 31);
                    last_hud = pi;
                }
                continue;
            }
            cur_poly = pi;
            changes++;
            RjBatch *nb = poly_batch(o, f, pi, t, j->ptex[pi], b, (u32)(p - ib), base);
            if (!nb) break;
            const int dadj = nb->tsp != f->polys[pi].tsp;
            if (timed && g_piclist && nb != b && (nb->flat_lod != g_sharp_lod || dadj)) pic_note(f, pi, j->frame_no, cat, dadj);
            if (nb != b) { b = nb; p = ib + b->first; }
        }
        u32 rel = t - base;
        if (UNLIKELY(rel >= RJ_WIN_TRIS)) {
            RjBatch *nb = window_move(o, b, t, (u32)(p - ib), &base);
            if (!nb) break;
            b = nb;
            p = ib + b->first + b->count;
            rel = t - base;
        }
        u32 v = rel * 3;
        p[0] = (u16)v;
        p[1] = (u16)(v + 1);
        p[2] = (u16)(v + 2);
        p += 3;
    }
loop_done:
    o->nidx = (u32)(p - ib);
    if (b) b->count = o->nidx - b->first;
    o->drawn = i;
    if (timed) t_add(T_LOOP, cat, now_us() - t4);
    if (timed && o->pic_tests) {
        g_pic_flat += o->pic_flat;
        g_pic_dadj += o->pic_dadj;
        g_pic_cut += o->pic_cut;
        g_pic_tests += o->pic_tests;
        g_pic_scans += o->pic_scans;
        g_pic_renders++;
    }
    if (timed) {
        g_pic_changes += changes;
        g_made_batches += o->made;
        g_pic_batches += o->nb;
    }
}

/* ---- the comparison ---------------------------------------------------------------------------------------- */

static int same_batches(const RjBatch *a, const RjBatch *b, u32 n) {
    for (u32 i = 0; i < n; i++)
        if (memcmp(&a[i], &b[i], sizeof(RjBatch))) return 0;
    return 1;
}

static u32 compare(const RjOut *a, const RjOut *b, int *first_part, long *first_at) {
    u32 bad = 0;
#define DIFF(part, cond, at)                                      \
    do {                                                          \
        if (cond) {                                               \
            if (!bad) { *first_part = (part); *first_at = (long)(at); } \
            bad |= 1u << (part);                                  \
        }                                                         \
    } while (0)
    *first_part = -1;
    *first_at = 0;
    DIFF(P_COUNTS, a->ok != b->ok || memcmp(a->counts, b->counts, sizeof a->counts), 0);
    if (!a->ok || !b->ok) return bad;
    u32 total = a->counts[0] + a->counts[1] + a->counts[2];
    long at = 0;
    if (total == b->counts[0] + b->counts[1] + b->counts[2] && memcmp(a->order, b->order, total * 4)) {
        while (a->order[at] == b->order[at]) at++;
        DIFF(P_ORDER, 1, at);
    }
    DIFF(P_UNIF, a->frame_w != b->frame_w || a->frame_h != b->frame_h || a->pt_ref != b->pt_ref || a->fog_color != b->fog_color ||
                     memcmp(&a->zmin, &b->zmin, 4) || memcmp(&a->zscale, &b->zscale, 4) || memcmp(&a->fog_dens, &b->fog_dens, 4) ||
                     memcmp(a->fog_vis, b->fog_vis, sizeof a->fog_vis) || memcmp(a->fog_step, b->fog_step, sizeof a->fog_step) ||
                     memcmp(a->xform, b->xform, sizeof a->xform) || memcmp(a->fogt, b->fogt, sizeof a->fogt),
         0);
    DIFF(P_FLAGS, a->npolys != b->npolys || a->hud_polys != b->hud_polys || memcmp(a->flags, b->flags, a->npolys), 0);
    DIFF(P_INFO, memcmp(&a->info, &b->info, sizeof a->info), 0);
    DIFF(P_HUDV, a->hud_nv != b->hud_nv || a->hud_name != b->hud_name || a->hud_fade_b != b->hud_fade_b ||
                     memcmp(a->hudv, b->hudv, a->hud_nv * sizeof(PvrVert)) ||
                     (a->hud_name && (a->name_x != b->name_x || a->name_y != b->name_y || a->name_s != b->name_s)),
         0);
    DIFF(P_HUDB,
         a->hud_nb != b->hud_nb || a->hud_under_nb != b->hud_under_nb || !same_batches(a->hudb, b->hudb, a->hud_nb), 0);
    DIFF(P_BG, memcmp(a->bgq, b->bgq, sizeof a->bgq), 0);
    DIFF(P_BATCH, a->nb != b->nb || a->drawn != b->drawn || !same_batches(a->batches, b->batches, a->nb) ||
                      a->pic_flat != b->pic_flat || a->pic_dadj != b->pic_dadj || a->pic_cut != b->pic_cut ||
                      a->pic_tests != b->pic_tests || a->pic_scans != b->pic_scans || a->made != b->made,
         0);
    DIFF(P_IDX, a->nidx != b->nidx || memcmp(a->idx, b->idx, a->nidx * 2), 0);
#undef DIFF
    return bad;
}

/* ---- stripidx: a frame drawn by index against its triangles ---------------------------------------------------------- */

/* What the GPU draws of a build, however its batches name it: triangle by triangle the state (a hash) and the corners. */
typedef struct RjDrawn { PvrVert *v; u32 *state; u32 n; } RjDrawn; /* RJ_MAX_VERTS, a third of it */
static RjDrawn g_da, g_db;
static RjOut g_old;

static void drawn_of(const PvrFrame *f, const RjOut *o, RjDrawn *d) {
    d->n = 0;
    for (u32 k = 1; k < o->nb; k++) {
        const RjBatch *const b = &o->batches[k];
        u32 h = 2166136261u;
        h = mix(mix(mix(mix(h, b->isp), b->tsp), b->tcw), b->list);
        h = mix(mix(mix(mix(h, b->cut | (u32)b->mk << 8), (u32)b->flat_lod), (u32)b->ofs), (u32)(uintptr_t)b->tex);
        h = mix(mix(mix(mix(h, b->depth), b->alpha), b->blend), b->texenv);
        const u32 *const w = o->by_index ? o->st.v : NULL;
        const PvrVert *const v = f->verts + (size_t)b->base * 3;
        for (u32 i = 0; i < b->count; i++) {
            const u32 q = o->idx[b->first + i];
            if (i % 3 == 0) d->state[d->n / 3] = h;
            if (b->src) memcpy(&d->v[d->n++], w + (size_t)q * 8 + 1, sizeof(PvrVert));
            else d->v[d->n++] = v[q];
        }
    }
}

/* The records' slots of a frame drawn by index: painted over (nobody filled them, nobody may look), or filled with their
 * triangles, by the rule in ta_strip_idx.h's head. A polygon without a texture is another matter: pvr_hud.c looks at it, and
 * its slots have to hold its triangles already (ta.c loose_tri). They are not painted over, and compared when they are filled. */
static void slots_of_records(const PvrFrame *f, const TaFrameStrips *s, int fill) {
    PvrVert *const verts = (PvrVert *)f->verts;
    for (u32 i = 0; i < s->nr; i++) {
        const u32 *l = s->r[i].l, *const le = i + 1 < s->nr ? s->r[i + 1].l : s->lend;
        const u32 *w = s->r[i].w, *p = f->tri_poly + s->r[i].tri0;
        PvrVert *o = verts + (size_t)s->r[i].tri0 * 3;
        for (; l < le; w += 8 * *l++)
            for (u32 t = 0; t + 2 < *l; t++, o += 3, p++) {
                const int plain = !(f->polys[*p].pcw & 8u);
                PvrVert q[3];
                if (!fill) { if (!plain || g_plant == 4) memset(o, 0xFF, sizeof q); continue; }
                memcpy(&q[t & 1], w + 8 * t + 1, sizeof *q);
                memcpy(&q[1 - (t & 1)], w + 8 * (t + 1) + 1, sizeof *q);
                memcpy(&q[2], w + 8 * (t + 2) + 1, sizeof *q);
                if (plain) { g_ix_plain++; g_ix_plain_old += memcmp(o, q, sizeof q) != 0; }
                memcpy(o, q, sizeof q);
            }
    }
}

/* The GPU of a console reads memory, not a core's cache: every corner it draws has to lie where the renderer cleans (rj_build):
 * the arena as far as it is used, the range the job made (from the job's core), and the range of the triangles that the
 * emulation thread made in verts itself (from its core: the job's clean does not reach them). */
static void clean_check(const RjJob *j, const RjOut *o) {
    const PvrFrame *const f = j->f;
    const TaFrameStrips *const s = &o->st;
    const u32 nv = s->nv - (g_plant == 3 && s->nv > 32 ? 32 : 0);
    u32 bad = 0, first = 0;
    for (u32 k = 1; k < o->nb; k++) {
        const RjBatch *const b = &o->batches[k];
        for (u32 i = 0; i < b->count; i++) {
            const u32 q = o->idx[b->first + i], t = b->base + q / 3;
            const int ok = b->src ? q < nv : j->own[t] ? t - s->own0 < s->nown : t - f->dfr_first < f->dfr_count;
            if (!ok && !bad++) first = b->src ? q : t;
        }
    }
    g_ix_own += s->nown;
    g_ix_kb += (u64)s->nv * TA_ARENA_STRIDE + (u64)s->nown * 3 * sizeof(PvrVert);
    if (bad && !g_ix_unclean)
        printf("rjcheck: render %u: %u corners are drawn from memory that nobody cleaned (first %u of %u triangles, %u in the arena)\n",
               j->frame_no, bad, first, f->ntris, s->nv);
    g_ix_unclean += bad;
}

static void broken_corners(const RjDrawn *d) {
    const u64 was = g_ix_broken;
    for (u32 i = 0; i < d->n; i++) {
        const PvrVert *const v = &d->v[i];
        g_ix_broken += !isfinite(v->x) || !isfinite(v->y) || !isfinite(v->z);
        g_ix_nan += isnan(v->x) || isnan(v->y);
        g_ix_uv += !isfinite(v->u) || !isfinite(v->v);
    }
    g_ix_bpics += g_ix_broken != was;
}

/* The build o of a frame drawn by index against one of its triangles. The frame is complete after this, like any other. */
static void index_check(const RjJob *j, const RjOut *o) {
    const PvrFrame *const f = j->f;
    if (!o->ok || !o->by_index) return;
    g_ix_pics++;
    drawn_of(f, o, &g_da);
    broken_corners(&g_da);
    for (u32 k = 1, was = 2; k < o->nb; k++) {
        if (!o->batches[k].count) continue;
        if (o->batches[k].src) g_ix_arena += o->batches[k].count / 3;
        g_ix_src += o->batches[k].src != was && was != 2;
        was = o->batches[k].src;
    }
    clean_check(j, o);
    const u64 plain = g_ix_plain_old;
    slots_of_records(f, &o->st, 1);
    if (g_ix_plain_old != plain && g_ix_bad++ < 12)
        printf("rjcheck: render %u: %llu triangles without a texture are in the arena alone\n", j->frame_no,
               (unsigned long long)(g_ix_plain_old - plain));
    RjJob old = *j;
    old.strips = NULL;
    build(&old, &g_old, 0, 0, j->cat);
    drawn_of(f, &g_old, &g_db);
    g_ix_tris += g_db.n / 3;
    int part;
    long at;
    const u32 rest = compare(&g_old, o, &part, &at) & ~(1u << P_BATCH | 1u << P_IDX);
    u32 t = 0;
    const u32 n = g_da.n < g_db.n ? g_da.n / 3 : g_db.n / 3;
    while (t < n && g_da.state[t] == g_db.state[t] && !memcmp(&g_da.v[t * 3], &g_db.v[t * 3], 3 * sizeof(PvrVert))) t++;
    if (!rest && t == n && g_da.n == g_db.n && g_old.drawn == o->drawn) return;
    if (g_ix_bad++ < 12)
        printf("rjcheck: render %u: drawn by index %u triangles, from its triangles %u; the first that differs %u; the rest of the "
               "build: %s\n", j->frame_no, g_da.n / 3, g_db.n / 3, t, rest ? k_part[part] : "the same");
}

/* ---- the console's GPU behind the vertex hooks ---- */
typedef struct GpuPic { const void *verts, *strips; u32 vn, sn, vh, sh, no; } GpuPic;
static GpuPic g_gpu[2];                       /* rendered and not presented; on the GPU */
static void *g_pool[16], *g_dead[32];
static u32 g_npool, g_ndead, g_arenas, g_arenas_max;
static u64 g_gpu_pics, g_gpu_bad, g_gpu_spare;
static u32 words_hash(const void *p, u32 n) {
    const u64 *const w = (const u64 *)p;
    u64 h = 0x9E3779B97F4A7C15ull;
    for (u32 i = 0; i < n / 8; i++) h = (h ^ w[i]) * 0x100000001B3ull, h ^= h >> 29;
    return (u32)(h ^ h >> 32);
}
static int gpu_reads(const void *p) {
    for (int i = 0; i < 2; i++)
        if (p && (p == g_gpu[i].verts || (p == g_gpu[i].strips && g_plant != 1))) return 1;
    return 0;
}
static size_t gpu_size(const void *p) { return *(const size_t *)((const u8 *)p - 16); } /* a block's size stands before it */
static void *gpu_alloc(size_t n) {
    for (u32 i = 0; i < g_npool; i++)
        if (gpu_size(g_pool[i]) == n) {
            void *const p = g_pool[i];
            g_pool[i] = g_pool[--g_npool];
            return p;
        }
    u8 *const p = (u8 *)malloc(n + 16);
    if (!p) return NULL;
    *(size_t *)p = n;
    if (n == g_ta_strip_block && ++g_arenas > g_arenas_max) g_arenas_max = g_arenas;
    return p + 16;
}
static void gpu_free(void *p) {
    if (g_npool < 16) g_pool[g_npool++] = p;
    else {
        g_arenas -= gpu_size(p) == g_ta_strip_block;
        free((u8 *)p - 16);
    }
}
static void gpu_release(void *p) {
    if (!p) return;
    if (gpu_reads(p) && g_ndead < 32) { g_dead[g_ndead++] = p; g_gpu_spare++; }
    else gpu_free(p);
}
static u32 gpu_sum(const void *p, u32 n) { return p ? words_hash(p, n) : 0; }
static void gpu_look(const GpuPic *g, const char *when) {
    if (!g->no || (gpu_sum(g->strips, g->sn) == g->sh && gpu_sum(g->verts, g->vn) == g->vh)) return;
    if (g_gpu_bad++ < 12)
        printf("rjcheck: gpu: the %s of render %u changed while the GPU was to read it (%s)\n",
               gpu_sum(g->strips, g->sn) != g->sh ? "arena" : "vertex array", g->no, when);
}
/* at a render, its predecessor's job joined: the picture on the GPU is finished, the last one takes its place */
static void gpu_turn(const RjJob *next) {
    gpu_look(&g_gpu[1], "while it was drawn");
    gpu_look(&g_gpu[0], "before it was drawn");
    g_gpu[1] = g_gpu[0];
    memset(&g_gpu[0], 0, sizeof g_gpu[0]);
    g_gpu[0].verts = next->f->verts;
    g_gpu[0].strips = next->strips;
    u32 n = 0;
    for (u32 i = 0; i < g_ndead; i++)
        if (gpu_reads(g_dead[i])) g_dead[n++] = g_dead[i];
        else gpu_free(g_dead[i]);
    g_ndead = n;
}
/* the job's last act: what the GPU will read */
static void gpu_posted(const RjJob *j) {
    GpuPic *const g = &g_gpu[0];
    if (j->def->ok && j->def->by_index) g->sn = j->def->st.nv * TA_ARENA_STRIDE;
    else g->strips = NULL;
    g->vn = j->f->ntris * 3 * (u32)sizeof(PvrVert);
    g->sh = gpu_sum(g->strips, g->sn);
    g->vh = gpu_sum(g->verts, g->vn);
    g->no = j->frame_no;
    g_gpu_pics++;
}

/* ---- the deferred job ------------------------------------------------------------------------------------------ */

/* the same with SA_PVRHASH_IN: what is drawn inside the picture, and all of the build but its list of triangles */
static void alone_line_in(const RjJob *j) {
    const RjOut *o = j->def;
    u32 d = 2166136261u, n = 0, in, drawn;
#define H(p, n) d = host_fnv(d, p, n)
    H(&o->ok, 4);
    if (o->ok) {
        if (!o->by_index) drawn_of(j->f, o, &g_da);
        for (u32 t = 0; t < g_da.n / 3; t++) {
            if (pvr_tri_outside(&g_da.v[3 * t])) continue;
            H(&g_da.v[3 * t], 3 * sizeof(PvrVert));
            H(&g_da.state[t], 4);
            n++;
        }
        PvrHudInfo info = o->info;
        info.name = NULL;
        H(&o->frame_w, 4); H(&o->frame_h, 4); H(&o->pt_ref, 4); H(&o->fog_color, 4);
        H(&o->zmin, 4); H(&o->zscale, 4); H(&o->fog_dens, 4);
        H(o->fog_vis, sizeof o->fog_vis); H(o->fog_step, sizeof o->fog_step);
        H(o->xform, sizeof o->xform); H(o->fogt, sizeof o->fogt);
        /* the flags of the polygons with a triangle inside: the others have none in the capture when what lies outside is not
         * sent, and where the last ones are such, o->npolys ends before them */
        for (u32 t = 0, next = 0; t < j->f->ntris; t++) {
            const u32 p = j->f->tri_poly[t];
            if (p < next || p >= o->npolys || pvr_tri_outside(&j->f->verts[3 * t])) continue;
            H(&p, 4); H(&o->flags[p], 1);
            next = p + 1;
        }
        H(&o->hud_polys, 4); H(&info, sizeof info);
        if (o->info.name) H(o->info.name, strlen(o->info.name));
        H(o->hudv, o->hud_nv * sizeof(PvrVert)); H(o->hudb, o->hud_nb * sizeof(RjBatch)); H(o->bgq, sizeof o->bgq);
    }
#undef H
    const u32 c = pvr_frame_hash_in(j->f, &in, &drawn);
    fprintf(g_alone, "job %u field %llu in %u drawn %u %08X capture %08X out %u drawn %u batches %u polys %u\n", j->frame_no,
            (unsigned long long)j->field, in, n, d, c, j->f->ntris - in, o->drawn - n, o->nb, o->npolys);
}

/* SA_RJ_ALONE's line: the capture as the job left it, and what the job built of it */
static void alone_line(const RjJob *j) {
    if (g_pvrhash_in) { alone_line_in(j); return; }
    const RjOut *o = j->def;
    u32 h = 2166136261u;
#define H(p, n) h = host_fnv(h, p, n)
    H(&o->ok, 4);
    if (o->ok) {
        H(o->counts, sizeof o->counts);
        H(&o->frame_w, 4); H(&o->frame_h, 4); H(&o->pt_ref, 4); H(&o->fog_color, 4);
        H(&o->zmin, 4); H(&o->zscale, 4); H(&o->fog_dens, 4);
        H(o->fog_vis, sizeof o->fog_vis); H(o->fog_step, sizeof o->fog_step);
        H(o->xform, sizeof o->xform); H(o->fogt, sizeof o->fogt);
        PvrHudInfo info = o->info; /* (its name is a pointer) */
        info.name = NULL;
        H(o->flags, o->npolys); H(&o->hud_polys, 4); H(&info, sizeof info);
        if (o->info.name) H(o->info.name, strlen(o->info.name));
        H(o->hudv, o->hud_nv * sizeof(PvrVert)); H(o->hudb, o->hud_nb * sizeof(RjBatch));
        H(o->bgq, sizeof o->bgq); H(o->batches, o->nb * sizeof(RjBatch)); H(&o->drawn, 4);
        for (u32 k = 1; k < o->nb; k++) H(&o->idx[o->batches[k].first], o->batches[k].count * 2); /* not the gaps between them */
    }
#undef H
    u32 d = 2166136261u; /* the same however the triangles are named (stripidx) */
    if (o->ok) {
        if (!o->by_index) drawn_of(j->f, o, &g_da); /* (index_check has just made it) */
        d = host_fnv(host_fnv(d, g_da.v, g_da.n * sizeof(PvrVert)), g_da.state, g_da.n / 3 * 4);
        d = host_fnv(host_fnv(host_fnv(d, &o->xform, sizeof o->xform), o->hudv, o->hud_nv * sizeof(PvrVert)), o->bgq, sizeof o->bgq);
    }
    fprintf(g_alone, "job %u field %llu tris %u drawn %u %08X capture %08X batches %u built %08X\n", j->frame_no,
            (unsigned long long)j->field, j->f->ntris, o->drawn, d, pvr_frame_hash(j->f), o->nb, h);
}

/* SA_RJ_ALONE: the GPU of a console reads the vertex array from memory, and the renderer cleans the triangles in
 * [dfr_first, dfr_first + dfr_count) from the job's core. A triangle the job made outside that range would be drawn as it was
 * before. The copy the hook took shows which ones changed. */
static void range_check(const RjJob *j) {
    const PvrFrame *f = j->f;
    const u32 lo = f->dfr_first, hi = f->dfr_first + f->dfr_count;
    g_range_pics += f->dfr_count != 0;
    g_range_tris += f->dfr_count;
    for (u32 t = 0; t < f->ntris; t++) {
        if (t == lo && hi > lo) t = hi;
        if (t >= f->ntris) break;
        if (!memcmp(&f->verts[t * 3], &j->before[t * 3], 3 * sizeof(PvrVert))) continue;
        if (!g_range_out++)
            printf("rjcheck: render %u: triangle %u of %u was made by the job outside its range (%u from %u)\n", j->frame_no, t,
                   f->ntris, f->dfr_count, lo);
    }
}

static void deferred_job(void *arg) {
    RjJob *j = (RjJob *)arg;
    if (g_mode == 2) /* late: not before it is called, when the guest has run a game frame */
        while (InterlockedCompareExchange(&g_called, 0, 0) != (LONG)j->frame_no) WaitForSingleObject(g_gate, INFINITE);
    InterlockedExchange(&g_begun, (LONG)j->frame_no);
    if (g_slow_ms) Sleep((DWORD)g_slow_ms);
    if (extrawork_ready()) extrawork_run(j->extra, j->f, NULL, NULL); /* where pvr_c3d.c's job does it */
    if (g_fail_every && j->frame_no % (u32)g_fail_every == 0) { ta_frame_release(j->f); return; }
    const double t0 = now_us();
    if (g_alone) {
        if (j->strips && ta_frame_order(j->f) && ta_frame_strips(j->f, &j->def->st)) slots_of_records(j->f, &j->def->st, 0);
        build(j, j->def, 0, 0, j->cat);
        t_add(T_JOB, j->cat, now_us() - t0);
        if (!j->strips) range_check(j);
        index_check(j, j->def);
        gpu_posted(j);
        alone_line(j);
        ta_frame_release(j->f);
        return;
    }
    if (g_break == 2 && j->frame_no % 50 == 0) { /* flip: damage the order after it is made */
        build(j, j->def, 0, 0, j->cat);
        if (j->def->ok && j->def->counts[0] + j->def->counts[1] + j->def->counts[2] > 1) j->def->order[1] ^= 1;
    } else if (g_break == 1) { /* hud: reads the game now, not the snapshot */
        RjJob late = *j;
        pvr_hud_snapshot(&late.snap, j->f->frame_id, 1, 1);
        memcpy(late.snap.extra_tex, j->snap.extra_tex, sizeof late.snap.extra_tex);
        build(&late, j->def, 1, 0, j->cat);
    } else {
        build(j, j->def, 0, 0, j->cat);
    }
    t_add(T_JOB, j->cat, now_us() - t0);
    int part;
    long at;
    u32 bad = compare(&g_ref, j->def, &part, &at);
    g_compared++;
    if (bad) {
        g_bad_renders++;
        for (int i = 0; i < P_N; i++) if (bad >> i & 1) g_bad[i]++;
        if (!g_quiet && g_bad_renders <= 12)
            printf("rjcheck: render %u (field %llu) DIFFERS: first %s at %ld (mask %04X; ref %u/%u/%u, def %u/%u/%u)\n", j->frame_no,
                   (unsigned long long)dc_stats()->frames, k_part[part], at, bad, g_ref.counts[0], g_ref.counts[1], g_ref.counts[2],
                   j->def->counts[0], j->def->counts[1], j->def->counts[2]);
    }
    index_check(j, j->def);
    gpu_posted(j);
    ta_frame_release(j->f);
}

/* ---- the hook ------------------------------------------------------------------------------------------------------ */

/* SA_RJ_JFIRST: the frame completed (ta_defer's decode, stripjob's triangles) on the worker thread */
static void jfirst_job(void *arg) { ta_frame_order((const PvrFrame *)arg); }

/* Late mode: the job posted last may start now. */
static void call_job(void) {
    if (g_mode != 2) return;
    InterlockedExchange(&g_called, (LONG)g_posted);
    SetEvent(g_gate);
}

static void post_job(RjJob *j) {
    g_have_job = 1;
    g_posted = j->frame_no;
    render_job_post(deferred_job, j);
}

static void join_previous(void) { /* also the TA's wait for a held slot or context (g_ta_job_wait) */
    if (!g_have_job) return;
    call_job();
    render_job_join();
    g_have_job = 0;
}

static void hook(const PvrFrame *f) {
    if (g_have_job && g_mode == 2) { /* the job of the render before starts now, and runs while this thread takes its snapshot */
        g_met++;
        g_late += InterlockedCompareExchange(&g_begun, 0, 0) != (LONG)g_posted;
        call_job();
    }
    SceneInfo si;
    scene_read(&g_sc, &si);
    const int cat = si.cat;
    g_renders++;
    g_cat_renders[cat]++;

    /* the emulation thread's part: what the guest has now */
    double t0 = now_us();
    g_jk ^= 1;
    RjJob *j = &g_jobs[g_jk];
    memset(j, 0, sizeof *j);
    j->f = f;
    j->cat = cat;
    j->frame_no = (u32)g_renders;
    j->field = dc_stats()->frames;
    j->def = &g_def;
    j->extra = keymix_extra(); /* the finished picture's: the mixer sets the next one's after this hook */
    stage_progress_update(); /* the bar's progress, as the bottom screen's pass keeps it */
    pvr_hud_snapshot(&j->snap, f->frame_id, 1, 1);
    j->npolys = pvr_frame_npolys(f);
    if (j->npolys > RJ_MAX_POLYS) j->npolys = RJ_MAX_POLYS;
    j->ptex = g_ptexs[g_jk];
    for (u32 pi = 0; pi < j->npolys; pi++) {
        const PvrPoly *pp = &f->polys[pi];
        j->ptex[pi] = ((pp->isp >> 25) & 1) ? tex_token(pp->tcw, pp->tsp) : NULL;
    }
    for (u32 i = 0; i < j->snap.nextra; i++) j->snap.extra_tex[i] = tex_token(j->snap.extra[i].tcw, j->snap.extra[i].tsp);
    if (g_prev_snap_valid) { /* how often the variables the snapshot takes differ from one render to the next */
        if (g_prev_snap.level != j->snap.level) g_snap_level_changes++;
        if (g_prev_snap.nextra != j->snap.nextra || memcmp(g_prev_snap.extra, j->snap.extra, sizeof(PvrHudQuad) * j->snap.nextra))
            g_snap_extra_changes++;
    }
    g_prev_snap = j->snap;
    g_prev_snap_valid = 1;
    if (j->snap.nextra > 4) g_snap_marker++;
    t_add(T_SNAP, cat, now_us() - t0);

    /* the renderer's protocol: join the job before, then build */
    join_previous();
    if (!g_soft) { /* stripidx: the renderer's rule (rj_render); not here when the software renderer runs too: it looks at vertices */
        g_ta_index_ok = !j->snap.menus;
        g_ix_menus += j->snap.menus;
        j->strips = g_ta_index_ok ? (const u32 *)ta_frame_by_index(f) : NULL;
        if (j->strips && f->ntris <= RJ_MAX_TRIS) {
            j->own = g_owns[g_jk];
            for (u32 t = 0; t < f->ntris; t++) g_owns[g_jk][t] = !ta_tri_waits(f, t);
        }
    }
    gpu_turn(j);
    if (g_alone) {
        if (g_before_cap[g_jk] < f->ntris) {
            g_before_cap[g_jk] = f->ntris + (f->ntris >> 1);
            free(g_before[g_jk]);
            g_before[g_jk] = (PvrVert *)malloc((size_t)g_before_cap[g_jk] * 3 * sizeof(PvrVert));
            if (!g_before[g_jk]) { fprintf(stderr, "rjcheck: no memory for a copy of the vertices\n"); exit(1); }
        }
        if (f->ntris) memcpy(g_before[g_jk], f->verts, (size_t)f->ntris * 3 * sizeof(PvrVert));
        j->before = g_before[g_jk];
        post_job(j);
        return;
    }
    if (g_jfirst) { /* ta_defer, stripjob: the worker completes the frame (makes what the TA kept, orders it) first */
        render_job_post(jfirst_job, (void *)f);
        render_job_join();
    }
    if (j->strips && ta_frame_order(f) && ta_frame_strips(f, &g_ref.st)) slots_of_records(f, &g_ref.st, 0);

    /* inline: the render as it has always been built, here and now */
    build(j, &g_ref, 1, 1, cat);
    if (!g_ref.ok) g_skipped_order++;
    if (g_ref.ok) {
        if (g_ref.hud_polys) g_hud_frames++;
        if (g_ref.info.gauge) g_gauge_frames++;
        if (j->snap.nextra) { g_extra_frames++; g_extra_quads += j->snap.nextra; }
        if (g_ref.counts[2]) g_trans_frames++;
        if (f->ntris > g_max_tris) g_max_tris = f->ntris;
        if (g_ref.nb > g_max_batches) g_max_batches = g_ref.nb;
        if (g_ref.nidx > g_max_idx) g_max_idx = g_ref.nidx;
        if (j->npolys > g_max_polys) g_max_polys = j->npolys;
    }
    if (g_break == 3 && g_ref.ok) { /* the game's variable changes, the build reads the game again (legacy): the snapshot-time build must differ */
        u16 *lv = (u16 *)(void *)(g_ram + (SA_V_LEVEL & (RAM_SIZE - 1)));
        const u16 old_lv = *lv;
        *lv = 17;
        int part;
        long at;
        build(j, &g_def, 1, 0, cat);
        g_poke_n++;
        if (compare(&g_ref, &g_def, &part, &at)) g_poke_diff++;
        if (g_ref.info.gauge) g_poke_gauge++;
        *lv = old_lv;
    }
    if (g_soft && g_next) g_next(f); /* on the inline order; the deferred job re-makes the same one afterwards */

    /* deferred: the same from the snapshot, on the worker */
    post_job(j);
}

/* ---- open, report -------------------------------------------------------------------------------------------------- */

static void alloc_out(RjOut *o) {
    memset(o, 0, sizeof *o);
    o->order = (u32 *)calloc(RJ_MAX_TRIS, 4);
    o->flags = (u8 *)calloc(RJ_MAX_POLYS, 1);
    o->hudv = (PvrVert *)calloc(RJ_HUD_MAX_TRIS * 3, sizeof(PvrVert));
    o->batches = (RjBatch *)calloc(RJ_MAX_BATCHES, sizeof(RjBatch));
    o->idx = (u16 *)calloc(RJ_IDX_N, 2);
    o->memo = (u8 *)calloc(RJ_MAX_POLYS, 1);
}
static void alloc_drawn(RjDrawn *d) {
    d->v = (PvrVert *)malloc(RJ_MAX_VERTS * sizeof(PvrVert));
    d->state = (u32 *)malloc(RJ_MAX_VERTS / 3 * 4);
    if (!d->v || !d->state) { fprintf(stderr, "rjcheck: no memory\n"); exit(1); }
}

int rjcheck_open(void) {
    const char *v = getenv("SA_RJ_CHECK");
    if (!v || !strcmp(v, "0")) return 0;
    g_mode = atoi(v) == 2 ? 2 : 1;
    g_soft = env_on("SA_RJ_SOFT");
    g_quiet = env_on("SA_RJ_QUIET");
    g_slow_ms = getenv("SA_RJ_SLOW") ? atoi(getenv("SA_RJ_SLOW")) : 0;
    g_jfirst = env_on("SA_RJ_JFIRST");
    g_fail_every = getenv("SA_RJ_FAIL") ? atoi(getenv("SA_RJ_FAIL")) : 0;
    if (getenv("SA_RJ_ALONE") && !(g_alone = fopen(getenv("SA_RJ_ALONE"), "w"))) {
        fprintf(stderr, "rjcheck: cannot write %s\n", getenv("SA_RJ_ALONE"));
        return 0;
    }
    g_flat_lod = getenv("SA_RJ_FLAT_LOD") ? atoi(getenv("SA_RJ_FLAT_LOD")) : -256;
    g_flat_tsp = getenv("SA_RJ_FLAT_TSP") ? atoi(getenv("SA_RJ_FLAT_TSP")) != 0 : 1;
    g_sharp_lod = getenv("SA_RJ_SHARP_LOD") ? atoi(getenv("SA_RJ_SHARP_LOD")) : 0;
    g_made = getenv("SA_RJ_MIPMAKE") ? atoi(getenv("SA_RJ_MIPMAKE")) : 1;
    g_tcut = getenv("SA_RJ_TCUT") ? atoi(getenv("SA_RJ_TCUT")) != 0 : 1;
    g_piclist = env_on("SA_RJ_PICLIST");
    const char *br = getenv("SA_RJ_BREAK");
    g_break = br ? (!strcmp(br, "hud") ? 1 : !strcmp(br, "flip") ? 2 : !strcmp(br, "poke") ? 3 : 0) : 0;
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    g_qf = f.QuadPart;
    alloc_out(&g_ref);
    alloc_out(&g_def);
    alloc_out(&g_old);
    alloc_drawn(&g_da);
    alloc_drawn(&g_db);
    const char *pl = getenv("SA_RJ_PLANT");
    g_plant = !pl ? 0 : !strcmp(pl, "busy") ? 1 : !strcmp(pl, "index") ? 2 : !strcmp(pl, "clean") ? 3 : !strcmp(pl, "plain") ? 4 : 0;
    static const TaVertHooks vh = {gpu_alloc, gpu_release, gpu_reads};
    ta_set_vert_hooks(&vh);
    g_ptexs[0] = (void **)calloc(RJ_MAX_POLYS, sizeof(void *));
    g_ptexs[1] = (void **)calloc(RJ_MAX_POLYS, sizeof(void *));
    g_owns[0] = (u8 *)calloc(RJ_MAX_TRIS, 1);
    g_owns[1] = (u8 *)calloc(RJ_MAX_TRIS, 1);
    g_gate = CreateEventA(NULL, FALSE, FALSE, NULL);
    scene_ctx_init(&g_sc);
    if (!render_job_init()) {
        fprintf(stderr, "rjcheck: no worker thread\n");
        return 0;
    }
    g_next = g_pvr_render_hook;
    g_pvr_render_hook = hook;
    g_ta_job_deferred = 1;
    g_ta_job_wait = join_previous; /* render_job_join alone would wait for a late job that nobody calls */
    g_ta_clock = clock_ticks;
    printf("rjcheck: on, mode %d (%s), next hook %s%s%s%s\n", g_mode, g_mode == 2 ? "late: the job starts at the next render" : "early: the job starts at once",
           g_next && g_soft ? "called" : "not called", g_break ? ", BREAK " : "", g_break == 1 ? "hud" : g_break == 2 ? "flip" : g_break == 3 ? "poke" : "",
           g_alone ? ", the job alone" : "");
    return 1;
}

void rjcheck_close(void) {
    if (!g_mode) return;
    join_previous();
    RenderJobStats rs;
    RenderJobSpan sp;
    render_job_stats(&rs);
    render_job_span(&sp);
    render_job_exit();
    const int alone = g_alone != NULL;
    if (g_alone) { fclose(g_alone); g_alone = NULL; }
    TaJobStats ts;
    ta_job_stats(&ts);
    printf("rjcheck: %llu renders, %llu compared, %llu differ%s", (unsigned long long)g_renders, (unsigned long long)g_compared,
           (unsigned long long)g_bad_renders, g_bad_renders ? " (" : "\n");
    if (g_bad_renders) {
        for (int i = 0; i < P_N; i++) if (g_bad[i]) printf("%s %llu; ", k_part[i], (unsigned long long)g_bad[i]);
        printf(")\n");
    }
    if (g_mode == 2)
        printf("rjcheck: late: %llu of %llu jobs had not begun when the next render came\n", (unsigned long long)g_late,
               (unsigned long long)g_met);
    if (alone)
        printf("rjcheck: cleaning: %llu pictures with a range the job made, %llu triangles in them (%.0f KB a picture), %llu made outside\n",
               (unsigned long long)g_range_pics, (unsigned long long)g_range_tris,
               g_range_pics ? (double)g_range_tris * 3 * sizeof(PvrVert) / 1024.0 / (double)g_range_pics : 0.0,
               (unsigned long long)g_range_out);
    if (g_ix_pics || g_ta_stripidx)
        printf("rjcheck: by index: %llu pictures against their triangles, %llu differ; %llu triangles, %llu from the arena, %llu changes "
               "between the two buffers, %llu pictures in the menus; cleaned for the emulation thread %.0f KB a picture, %llu triangles "
               "of its own in the vertex array, %llu corners drawn that nobody cleaned\n",
               (unsigned long long)g_ix_pics, (unsigned long long)g_ix_bad, (unsigned long long)g_ix_tris,
               (unsigned long long)g_ix_arena, (unsigned long long)g_ix_src, (unsigned long long)g_ix_menus,
               g_ix_pics ? (double)g_ix_kb / 1024.0 / (double)g_ix_pics : 0.0, (unsigned long long)g_ix_own,
               (unsigned long long)g_ix_unclean);
    if (g_ix_pics)
        printf("rjcheck: by index: %llu triangles without a texture, %llu of them in the arena alone\n", (unsigned long long)g_ix_plain,
               (unsigned long long)g_ix_plain_old);
    if (g_ix_pics)
        printf("rjcheck: by index: %llu corners without a finite place in %llu pictures, %llu of them not a number in x or y; %llu corners "
               "with such a texture coordinate\n", (unsigned long long)g_ix_broken, (unsigned long long)g_ix_bpics,
               (unsigned long long)g_ix_nan, (unsigned long long)g_ix_uv);
    printf("rjcheck: gpu: %llu pictures read until two renders later, %llu changed meanwhile; %llu blocks given back while read, %u arenas "
           "at most\n", (unsigned long long)g_gpu_pics, (unsigned long long)g_gpu_bad, (unsigned long long)g_gpu_spare, g_arenas_max);
    printf("rjcheck: coverage: %llu with translucent triangles, %llu with HUD polygons, %llu with a boss gauge, %llu with extra HUD sprites "
           "(%llu quads); peaks %llu triangles, %llu polygons, %llu batches, %llu indices; %llu not ordered (no memory)\n",
           (unsigned long long)g_trans_frames, (unsigned long long)g_hud_frames, (unsigned long long)g_gauge_frames,
           (unsigned long long)g_extra_frames, (unsigned long long)g_extra_quads, (unsigned long long)g_max_tris,
           (unsigned long long)g_max_polys, (unsigned long long)g_max_batches, (unsigned long long)g_max_idx,
           (unsigned long long)g_skipped_order);
    printf("rjcheck: pic (flat bias %d, flat tsp %d, tcut %d): inline builds: %llu polygon starts, %llu tested by the "
           "rules, %llu vertex scans, %llu flat batches, %llu with a level setting set back, %llu cut-out, in %llu "
           "renders; %llu batches in all\n", g_flat_lod, g_flat_tsp, g_tcut, (unsigned long long)g_pic_changes,
           (unsigned long long)g_pic_tests, (unsigned long long)g_pic_scans, (unsigned long long)g_pic_flat,
           (unsigned long long)g_pic_dadj, (unsigned long long)g_pic_cut, (unsigned long long)g_pic_renders,
           (unsigned long long)g_pic_batches);
    if (g_made) printf("rjcheck: mipmake %d: %llu batches of the inline builds ask for made levels\n", g_made, (unsigned long long)g_made_batches);
    if (g_piclist) pic_list_print();
    printf("rjcheck: the game's HUD variables changed between consecutive renders: level %llu times, extra sprites %llu times; the race bar's "
           "life icon was in %llu renders\n", (unsigned long long)g_snap_level_changes, (unsigned long long)g_snap_extra_changes,
           (unsigned long long)g_snap_marker);
    if (g_break == 3)
        printf("rjcheck: poke: %llu renders with the level variable changed under a legacy build, %llu differ from the snapshot-time build "
               "(%llu renders had a boss gauge: those are the ones that must differ)\n", (unsigned long long)g_poke_n,
               (unsigned long long)g_poke_diff, (unsigned long long)g_poke_gauge);
    printf("rjcheck: by scene:");
    for (int c = 0; c < SC_NCAT; c++) printf(" %s %llu", scene_cat_name(c), (unsigned long long)g_cat_renders[c]);
    printf("\nrjcheck: ta: %u frames, %u ordered, %u waits, %u clashes, %u forced, %u late polygons, %u late-triangle contexts; executor: %u jobs, %u joins waited "
           "(%.2f ms total, max %.2f ms), job run %.1f ms total, max %.2f ms\n",
           ts.frames, ts.ordered, ts.waits, ts.clashes, ts.forced, ts.late, ts.late_tris, rs.jobs, rs.join_waits, rs.wait_us / 1000.0,
           rs.wait_max_us / 1000.0, rs.run_us / 1000.0, rs.run_max_us / 1000.0);
    printf("rjcheck: rest between a job's end and the join that wanted it (host): the least %.2f ms, under %u ms for %u of %u jobs, %u waited for\n",
           sp.rest_min_us / 1000.0, RENDER_JOB_TIGHT_US / 1000u, sp.tight, sp.jobs, sp.waits);
    if (ts.strip_frames)
        printf("rjcheck: strip records: %u pictures, %u records, %u vertices, the most in a picture %u of %u vertices and %u of %u records, "
               "arenas %u KB\n", ts.strip_frames, ts.strip_recs, ts.strip_verts, ts.strip_vmax, ts.strip_vcap, ts.strip_rmax, ts.strip_rcap,
               ts.strip_buf_kb);
    if (g_ta_defer) {
        printf("rjcheck: ta_defer %d%s: %u chunks (%u KB) kept for the job, %u parsed inline, %u decoded%s; verify build: %u frames decoded twice, %u differ\n",
               g_ta_defer, g_jfirst ? ", decoded on the worker" : "", ts.defer_chunks, ts.defer_bytes >> 10, ts.defer_inline, ts.defer_decoded,
               g_ta_defer == 2 ? " (compared with the old parse)" : "", ts.defer_verified, ts.defer_verify_bad);
        if (g_ta_defer == 2) {
            TaDeferCheck dc;
            ta_defer_check_stats(&dc);
            printf("rjcheck: ta_defer check: %u chunks parsed by the old code and the walk (%u not taken), %u decoded chunks compared: "
                   "differences: state %u, counts %u, polygon records %u, triangle index %u, interrupts %u, vertices %u, z range %u, other %u\n",
                   dc.chunks, dc.skipped, dc.frames_checked, dc.bad_state, dc.bad_counts, dc.bad_polys, dc.bad_tri_poly, dc.bad_irq,
                   dc.bad_verts, dc.bad_z, dc.bad_other);
        }
    }
    if (g_ta_prep_n) {
        double us = (double)g_ta_prep_ticks * 1e6 / (double)g_qf / (double)g_ta_prep_n;
        printf("rjcheck: timing (host, microseconds per render, inline build; p50 / p90 / mean):\n");
        printf("rjcheck:   %-30s %8s %8s %8s\n", "part", "p50", "p90", "mean");
        printf("rjcheck:   %-30s %8s %8s %8.1f   (%llu STARTRENDERs)\n", k_tname[T_PREP], "-", "-", us, (unsigned long long)g_ta_prep_n);
    }
    for (int t = T_SNAP; t < T_N; t++) {
        Series *s = &g_t[t][SC_NCAT];
        if (!s->n) continue;
        printf("rjcheck:   %-30s %8.1f %8.1f %8.1f   (job-side part: moves to core 2: %s)\n", k_tname[t], pct(s, 0.5), pct(s, 0.9), s->sum / s->n,
               t == T_SNAP ? "no, stays on core 0" : t == T_JOB ? "the deferred run" : "yes");
    }
    printf("rjcheck: timing by scene category (mean microseconds per render: order / HUD classify+collect / index loop / job total):\n");
    for (int c = 0; c < SC_NCAT; c++) {
        if (!g_t[T_ORDER][c].n) continue;
        double n = g_t[T_ORDER][c].n;
        printf("rjcheck:   %-9s %6.0f renders: %7.1f / %7.1f / %7.1f / %7.1f\n", scene_cat_name(c), n, g_t[T_ORDER][c].sum / n,
               (g_t[T_CLASSIFY][c].sum + g_t[T_COLLECT][c].sum) / n, g_t[T_LOOP][c].sum / n, g_t[T_JOB][c].sum / (g_t[T_JOB][c].n ? g_t[T_JOB][c].n : 1));
    }
}

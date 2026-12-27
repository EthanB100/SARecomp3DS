/* A picture drawn before its turn (config present_early; source/platform/3ds/pvr_c3d.c "drawn early, shown in turn").
 * Host only, no game data.
 *
 * The renderer's own functions are cut out unchanged by tests/cut_functions.py (the flip, the present and its two halves,
 * the drawing ahead, its show, its drop and its undoing, the frame for the bottom screen alone, the screen's mode; from
 * bottom_c3d.c the rules for a bottom frame) and run with the real early_pic.h and s3d_plan.h against a model of what
 * lies around them:
 *
 *   - citro3d and libctru: a frame, its targets, the GX queue with the chip behind it (each command in two halves, so that
 *     a picture half drawn or half copied exists), the callback when the queue runs dry, the swaps, the mode byte
 *   - the two screens, which take a presented buffer at their next blank
 *   - the game: its renders with FB_R_SOF1 and FB_W_SOF1 as it double buffers, also a render into the held one's buffer
 *     (that picture is never shown), one that follows no double buffering, and a register that names a held render before
 *     the next one; the polygons it begins, its step wait and the ends of its fields; its vertex arrays, each filled for the next picture while the
 *     chip reads another
 *   - the render job, which takes its time or fails; the HUD in its two buffers; the Menu, a line of text, a screenshot,
 *     the 3D slider, HOME and sleep, the framebuffer view after half a second without a render
 *
 * The chip goes on at every call of the model's library and at every EARLY_STEP, by its own dice; the game's script has
 * others. So each script is played with present_early 0 to 3, and with the chip slow, quick and in between:
 *
 *   - the pictures presented on the top screen are the same, in the same order; no picture is presented that the game has
 *     not flipped to, none half drawn or half copied, none in another mode than its own, and a pair has both eyes
 *   - the chip reads only what is still the picture's: its index set, its vertex array, its HUD buffer
 *   - the bottom screen never shows the HUD of a picture that is not on the top screen yet, and when all is quiet it shows
 *     what it shows with 0: the shown picture's HUD, or the dark, the last text, the Menu
 *   - the Menu and a status line are on the bottom screen at the next presents, whatever waits
 *   - a screenshot is of the picture that was on the screen when it was asked for
 *   - nobody waits for the chip on the early picture's account: the waits with 1, 2 and 3 are not more than with 0
 *
 * usage: early_pic_check [SCRIPTS]. tests/run.sh also builds copies with one fault planted each; they must fail. */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core/types.h"
#include "platform/3ds/s3d_plan.h"

static int g_fails;
static char g_where[160];
#define CHECK(c, ...) do { if (!(c) && g_fails++ < 12) { printf("FAIL %s: ", g_where); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ---- dice: the script's and the chip's apart */
static u32 g_dice = 1;
static u32 dice(u32 n) { g_dice ^= g_dice << 13; g_dice ^= g_dice >> 17; g_dice ^= g_dice << 5; return (g_dice >> 7) % n; }

/* ---- pictures, buffers, targets ------------------------------------------------------------------------------------- */
enum { HALF = -1, BLACK = 0, FBVIEW = -2, LOST = -3, BOTTOM = -4 };
typedef struct Img { /* what a target or a screen buffer holds */
    int id;          /* the render's number, BLACK, HALF (being written), FBVIEW, LOST (the system wrote over it), BOTTOM */
    int eye;         /* 0: one picture for both eyes, 1 left, 2 right */
    int wide;        /* drawn for 800 dots */
    int hud, key, tex, dark, text, menu; /* the bottom screen: the render whose HUD it has (0 none) and its keys */
} Img;
typedef struct { int width, height; Img img; } C3D_FrameBuf;
typedef struct C3D_RenderTarget_tag {
    C3D_FrameBuf frameBuf;
    bool used;
    int screen, side;
    u32 transferFlags;
} C3D_RenderTarget;
enum { GFX_TOP, GFX_BOTTOM };
enum { GFX_LEFT, GFX_RIGHT };
#define GSP_SCREEN_TOP 0
#define SYSCLOCK_ARM11 268111856u
#define TICKS_PER_MS (SYSCLOCK_ARM11 / 1000.0)
static C3D_RenderTarget t_flat, t_eye, t_right, t_bottom;

typedef struct { Img img[2]; } TopBuf; /* left, right */
static struct {
    TopBuf top[2];
    Img bot[2];
    int cur[2];                      /* the buffer presented last; the other is the back buffer */
    int byte;                        /* libctru's mode byte */
    int pend[2], pmode, pright;      /* presented, not taken yet */
    int lcd[2], mode, right;         /* what the screens read */
    int shown_id;                    /* the top picture presented last */
} S;

/* ---- the GX queue and the chip */
enum { GX_LIST, GX_COPY, GX_FILL };
typedef struct Op { C3D_RenderTarget *t; Img img; int build, verts, hudbuf; } Op; /* one drawing of a frame's list */
typedef struct { int kind, nop; Op op[6]; C3D_FrameBuf *src; Img *dst; } gxCmdEntry_s;
typedef struct gxCmdQueue_s {
    gxCmdEntry_s *entries;
    u16 maxEntries, numEntries, curEntry, lastEntry;
    void (*callback)(struct gxCmdQueue_s *);
    void *user;
} gxCmdQueue_s;
static gxCmdEntry_s g_entries[32];
static gxCmdQueue_s g_q;
static int q_active, q_half;           /* the queue is started; the command at lastEntry is half done */
static gxCmdQueue_s *g_c3dq = &g_q;
static int g_chip;                     /* how quick the chip is: of 100 calls, on how many it goes on */
static u64 g_clock;
static long g_waits, g_wait_calls;     /* calls that waited for the chip */

/* what the pictures are made of */
static int g_idx_id[2];                /* the render whose indices are in each set */
enum { VERTS = 6 };
static int g_verts_id[VERTS + 1];      /* the render whose vertices are in each array (1..) */
static int g_hudbuf_id[2];
static char g_dark_of[4096];           /* whether a render without a HUD leaves the bottom screen dark */
static u8 g_key_of[4096];             /* a render's HUD, 0: none */
static char g_back[4096];              /* renders shown before their flip, to take a picture in 3D back */
static char g_dropped[4096];           /* renders the game never flipped to: nobody sees what the chip reads for them */

static void chip_op(const Op *o, int half) {
    if (half) { o->t->frameBuf.img.id = HALF; return; }
    if (o->img.id > 0 && !g_dropped[o->img.id]) {
        CHECK(g_idx_id[o->build] == o->img.id, "render %d drawn from the indices of %d", o->img.id, g_idx_id[o->build]);
        CHECK(g_verts_id[o->verts] == o->img.id, "render %d drawn from the vertices of %d", o->img.id, g_verts_id[o->verts]);
    }
    if (o->hudbuf >= 0 && o->img.hud > 0 && !g_dropped[o->img.hud])
        CHECK(g_hudbuf_id[o->hudbuf] == o->img.hud, "the HUD of %d drawn from the buffer of %d", o->img.hud, g_hudbuf_id[o->hudbuf]);
    o->t->frameBuf.img = o->img;
}
/* half a command done; the interrupt after a whole one, and the GSP thread's callback when the queue has run dry */
static int chip_step(void) {
    if (!q_active || g_q.lastEntry >= g_q.numEntries) return 0;
    gxCmdEntry_s *e = &g_q.entries[g_q.lastEntry];
    q_half ^= 1;
    if (e->kind == GX_LIST) for (int i = 0; i < e->nop; i++) chip_op(&e->op[i], q_half);
    else if (e->kind == GX_FILL) {}
    else if (q_half) e->dst->id = HALF;
    else *e->dst = e->src->img;
    if (q_half) return 1;
    if (++g_q.lastEntry == g_q.numEntries && g_q.callback) g_q.callback(&g_q);
    return 1;
}
static void chip_some(void) { while (dice(100) < (u32)g_chip && chip_step()) {} }
static void chip_all(void) { while (chip_step()) {} }

static void gxCmdQueueRun(gxCmdQueue_s *q) { (void)q; q_active = 1; }
static void gx_add(const gxCmdEntry_s *e) {
    CHECK(g_q.numEntries < g_q.maxEntries, "the queue is full");
    if (g_q.numEntries < g_q.maxEntries) g_q.entries[g_q.numEntries++] = *e;
}

static u64 svcGetSystemTick(void) { chip_some(); return g_clock += 1 + dice(4000); }

/* ---- libctru's screens */
static void *gfxGetFramebuffer(int screen, int side, u16 *w, u16 *h) {
    (void)w, (void)h;
    const int back = S.cur[screen] ^ 1;
    if (screen == GFX_BOTTOM) return &S.bot[back];
    return &S.top[back].img[side == GFX_RIGHT && S.byte == TOP_MODE_3D];
}
static struct { int n, id[4096], mode[4096]; } g_seq; /* the top pictures presented */
static int g_flipped;                  /* the last render the game has flipped to (or that the rules show without a flip) */
static void gfxScreenSwapBuffers(int screen, bool stereo) {
    S.cur[screen] ^= 1;
    S.pend[screen] = 1;
    if (screen == GFX_BOTTOM) {
        const Img *b = &S.bot[S.cur[1]];
        CHECK(b->id != HALF && b->id != LOST, "a bottom picture presented that is %d", b->id);
        return;
    }
    S.pmode = S.byte;
    S.pright = S.byte == TOP_MODE_3D && stereo;
    const TopBuf *t = &S.top[S.cur[0]];
    const int id = t->img[0].id;
    CHECK(id != HALF && id != LOST && id != BLACK, "a top picture presented that is %d", id);
    CHECK(id < 0 || id <= g_flipped, "render %d presented, the game has flipped to %d", id, g_flipped);
    CHECK(id < 0 || !g_dropped[id], "render %d presented, which the game never flipped to", id);
    CHECK(t->img[0].wide == (S.byte == TOP_MODE_WIDE), "render %d, wide %d, presented in mode %d", id, t->img[0].wide, S.byte);
    CHECK(t->img[0].eye == (S.pright ? 1 : 0) || (t->img[0].eye == 1 && S.byte != TOP_MODE_3D),
          "render %d, eye %d, presented in mode %d, right eye %d", id, t->img[0].eye, S.byte, S.pright);
    if (S.pright) CHECK(t->img[1].id == id && t->img[1].eye == 2, "a pair of render %d and %d", id, t->img[1].id);
    if (g_seq.n < 4096 && (!g_seq.n || g_seq.id[g_seq.n - 1] != id || g_seq.mode[g_seq.n - 1] != S.byte)) {
        g_seq.id[g_seq.n] = id;
        g_seq.mode[g_seq.n++] = S.byte;
    }
    S.shown_id = id;
}
static int gspIsPresentPending(int screen) { chip_some(); return S.pend[screen]; }
static void blank(void) { /* both screens take what was presented */
    if (S.pend[0]) { S.lcd[0] = S.cur[0]; S.mode = S.pmode; S.right = S.pright; S.pend[0] = 0; }
    if (S.pend[1]) { S.lcd[1] = S.cur[1]; S.pend[1] = 0; }
    const Img *b = &S.bot[S.lcd[1]];
    CHECK(b->hud <= S.shown_id || S.shown_id < 0, "the bottom screen shows the HUD of render %d, the top one has %d", b->hud, S.shown_id);
    /* a HUD that appears, changes or goes away comes with its picture (its textures alone may follow later) */
    if (S.shown_id > 0 && !b->menu)
        CHECK(b->key == g_key_of[S.shown_id], "render %d is on the top screen, its HUD %d is not on the bottom one: %d", S.shown_id,
              g_key_of[S.shown_id], b->key);
}
static void svcSleepThread(long long ns) { (void)ns; chip_some(); if (!dice(3)) blank(); g_clock += 67000; }

/* ---- citro3d */
enum { C3D_FRAME_NONBLOCK = 1, GX_CMDLIST_FLUSH = 1, GPU_SCISSOR_NORMAL = 3 };
typedef int C3D_ClearBits;
#define PVR_CLEAR_BITS 1
static int c3_in, c3_swap_top, c3_swap_stereo, c3_swap_bot;
static gxCmdEntry_s c3_list;
static C3D_RenderTarget *c3_left, *c3_on;
static int g_frames;
static int waiting(void);
static int C3D_FrameBegin(u8 flags) {
    CHECK(!c3_in, "a frame begun inside a frame");
    chip_some();
    if (g_q.lastEntry < g_q.numEntries) {
        if (flags & C3D_FRAME_NONBLOCK) return 0;
        chip_all();
    }
    q_active = q_half = 0;
    g_q.numEntries = g_q.lastEntry = 0;
    g_q.maxEntries = 32;
    c3_in = 1;
    c3_list.kind = GX_LIST;
    c3_list.nop = 0;
    return 1;
}
static int C3D_FrameDrawOn(C3D_RenderTarget *t) {
    CHECK(c3_in, "a target outside a frame");
    t->used = true;
    c3_on = t;
    return 1;
}
static void c3_draw(C3D_RenderTarget *t, Img img, int build, int verts, int hudbuf) {
    CHECK(c3_in && c3_list.nop < 6, "a drawing outside a frame, or too many");
    c3_list.op[c3_list.nop++] = (Op){t, img, build, verts, hudbuf};
}
static void C3D_RenderTargetClear(C3D_RenderTarget *t, C3D_ClearBits b, u32 c, u32 d) { (void)t, (void)b, (void)c, (void)d; }
static void C3D_SetScissor(int m, int a, int b, int c, int d) { (void)m, (void)a, (void)b, (void)c, (void)d; }
static void C3D_RenderTargetSetOutput(C3D_RenderTarget *t, int screen, int side, u32 flags) {
    (void)screen, (void)side;
    c3_left = t;
    t->transferFlags = flags;
}
static void C3D_FrameBufTransfer(C3D_FrameBuf *fb, int screen, int side, u32 flags) {
    (void)flags;
    gx_add(&(gxCmdEntry_s){.kind = GX_COPY, .src = fb, .dst = gfxGetFramebuffer(screen, side, NULL, NULL)});
    chip_some();
}
static void C3D_FrameEnd(u8 flags) {
    (void)flags;
    CHECK(c3_in, "a frame ended that is not begun");
    if (c3_list.nop) gx_add(&c3_list);
    if (waiting() && !dice(8)) { /* a frame of more commands, and now and then no room behind them for three copies */
        for (int i = 0; i < 2; i++) gx_add(&(gxCmdEntry_s){.kind = GX_FILL});
        g_q.maxEntries = 5;
    }
    C3D_RenderTarget *const out[3] = {c3_left, &t_right, &t_bottom};
    for (int i = 0; i < 3; i++) {
        if (!out[i]->used) continue;
        out[i]->used = false;
        C3D_FrameBufTransfer(&out[i]->frameBuf, out[i]->screen, out[i]->side, out[i]->transferFlags);
        if (i < 2) c3_swap_top = 1;
        else c3_swap_bot = 1;
        if (i == 1) c3_swap_stereo = 1;
    }
    CHECK(!t_flat.used && !t_eye.used, "a target left marked as drawn on");
    c3_in = 0;
    g_frames++;
    gxCmdQueueRun(&g_q);
    chip_some();
}
static void c3_done(gxCmdQueue_s *q) { /* citro3d's own callback */
    (void)q;
    if (c3_swap_top) gfxScreenSwapBuffers(GFX_TOP, c3_swap_stereo);
    if (c3_swap_bot) gfxScreenSwapBuffers(GFX_BOTTOM, false);
    c3_swap_top = c3_swap_stereo = c3_swap_bot = 0;
}
static float C3D_GetCmdBufUsage(void) { return 0.1f; }
static u32 gpuCmdBufSize = 1000, gpuCmdBufOffset;

#define EARLY_STEP() chip_some()
#include "early_pic_h.inc" /* early_pic.h */

/* ---- the renderer's state and what the cut functions call ------------------------------------------------------------ */
#define HWTEST 0
#define PVR_GPU_AB 0
#define g_target (&t_flat)
#define g_target_eye (g_plan.eye ? &t_eye : NULL)
#define g_target_r (&t_right)
#define DISPLAY_TRANSFER_FLAGS 1u
#define BOTTOM_CMD_WORDS 10u
#define S3X_ADD(f) ((void)0)
#define TOPCMD_BEGIN() ((void)0)
#define TOPCMD_END() ((void)0)
#define TOPCMD_SHOWN() ((void)0)
enum { EW_C3D_FLIP, EW_C3D_DRAW, EW_C3D_PRESENT, PP_EMU, PP_REN };
static S3dTop g_plan;
static inline S3dTop top_kinds(void) { return g_plan; }
static int g_s3d_armed, g_top800;
static struct { int present, present_early, stereo_redraw, stereo_list, bottom_redraw; } g_cfg;
static struct { u32 presents, fb_frames, flips, flip_drops, flip_late, lat_sum, lat_n, early, early_ready, early_nojob, early_nochip;
                u32 s3d_presents; float cmdbuf_max, draw_ms_max, draw_ms_sum, s3d_ms_sum, s3d_ms_max, s3d_px; } g_st;
static struct { u64 frames; } g_dcs;
#define dc_stats() (&g_dcs)
static u32 g_emu_where, g_hw_frame;
static u32 emu_where_set(u32 w) { const u32 was = g_emu_where; g_emu_where = w; chip_some(); return was; }
static u64 g_c3d_present_ticks, g_c3d_wait_ticks, g_c3d_shot_ticks, g_prof_exact;
static int g_c3d_frameend_flush = 1;
static int sh4_fpu_host_begin(void) { return 1; }
static void sh4_fpu_host_end(int f) { (void)f; }
static void hw_pmuph_mark(int p) { (void)p; }
static void hwlog_printf(const char *f, ...) { (void)f; }
static void hwlog_flush_all(void) {}
static u32 g_fbr;                      /* FB_R_SOF1 */
static u32 *holly_reg_ptr(u32 a) { (void)a; return &g_fbr; }
static int g_fb_ours;
static int fb_is_render(void) { return g_fb_ours; }

static int g_pending, g_held, g_in_flip, g_flip_shown, g_flip_miss, g_gpu_busy, g_rj_open;
static u32 g_pend_w1, g_pend_field, g_renders, g_last_render_frame, g_render_use = 1, g_inflight_use;
static const void *g_pend_verts, *g_pend_strips, *g_flight_verts, *g_flight_strips, *g_frame_verts, *g_frame_strips;
static int g_build, g_nbatches = 9, g_idx_first = 1;
static int stripidx_now(void) { return 0; }
static u32 g_hud_nb[2], g_hud_key[2], g_hud_key_tex[2], g_hud_dark;
static int g_hud_build, g_hud_shown = -1;
static u8 *g_shown_fb, *g_shown_fb_r;
static int g_shown_dots, g_shown_fb_path, g_last_fb_path, g_shot_req;
static int g_top_x0, g_top_w = 400;
/* 3D */
static float g_s3d_slider, g_s3d_prev_px;
static int g_s3d_job, g_s3d_moved, g_s3d_prev_pair, g_s3d_pair_shown, g_s3d_touched, g_s3d_first_pair = 1;
static float g_s3d_sfull_job = 1.0f;
static const void *g_s3d_shown_verts;
static struct { u32 redraws, shown_renders; } g_s3e;
static float s3d_sample(void) { return g_s3d_armed ? g_s3d_slider : 0.0f; }
static void s3d_log_state(float px) { (void)px; }
static u32 s3d_left_share(u32 a, u32 b) { return a > b; }
static int s3d_guard_before_pair(void) { return 1; }
static void s3d_guard_pair_finished(void) {}
static float pvr_s3d_present_px(float a, float b) { return a < b ? a : b; }
static u32 bottom_c3d_extra_words(void) { return 0; }
static float gpu_time_sample(void) { return g_gpu_busy ? 1.0f : 0.0f; }
static int vert_deferred(const void *p) { (void)p; return 0; }

static C3D_RenderTarget *g_left_out;
static void pvr_c3d_top_mode(int m) { S.byte = m; }
static int g_top_mode;
static int early_in3d(void);
static void top_mode_change(int mode, const char *why) {
    (void)why;
    g_top_mode = mode;
    pvr_c3d_top_mode(mode);
    /* but for one drawn early that cannot be drawn again: a frame has begun since, and its vertices are given up */
    CHECK(mode != TOP_MODE_3D || s3d_sample() > 0.0f || !early_in3d() || !g_flight_verts, "a picture in 3D with the slider down");
}
static u32 top_transfer_flags(void) { return 2u; }
static int g_left_relinks;

static int g_shot_want, g_shot_got;    /* the render that was on the screen at the last request; how many were taken */
static void shot_capture(void) {
    const Img *p = (const Img *)(const void *)g_shown_fb;
    g_shot_req = 0;
    g_shot_got++;
    CHECK(p && p->id == g_shot_want, "a screenshot of render %d, asked for %d", p ? p->id : 0, g_shot_want);
}
static void sharp_room(u64 wait) { (void)wait; } /* config texsharp: its rule is picflat_check.c's */
static void gpu_idle(void) {
    CHECK(g_q.lastEntry >= g_q.numEntries, "gpu_idle while the chip is at work");
    g_gpu_busy = 0;
    g_flight_verts = g_flight_strips = NULL;
    if (g_shot_req) shot_capture();
}
static void gpu_frame_begin(void) {
    g_wait_calls++;
    if (C3D_FrameBegin(C3D_FRAME_NONBLOCK)) return;
    g_waits++;
    for (int i = 0; !C3D_FrameBegin(C3D_FRAME_NONBLOCK); i++) {
        chip_step();
        if (i < 1000) continue;
        CHECK(0, "the chip has stopped");
        exit(1);
    }
}
#define gpu_frame_end(f) C3D_FrameEnd(f)

/* the job */
typedef struct Render { int id, s3d, moved, hud, dark, fails, busy; u32 key, tex; int verts; } Render;
static Render g_job, g_cur;            /* the job posted; the render whose build is applied */
static int render_job_busy(void) { chip_some(); if (g_job.busy > 0 && dice(2)) g_job.busy--; return g_job.busy > 0; }
static void rj_join(void) {
    if (!g_rj_open) return;
    g_rj_open = 0;
    g_job.busy = 0;
    g_cur = g_job;
    if (g_job.fails) {
        g_pending = 0;
        g_pend_verts = g_pend_strips = NULL;
        return;
    }
    g_idx_id[g_build] = g_job.id;
    g_hudbuf_id[g_hud_build] = g_job.hud ? g_job.id : 0;
    g_hud_nb[g_hud_build] = (u32)g_job.hud;
    g_hud_key[g_hud_build] = g_job.key;
    g_hud_key_tex[g_hud_build] = g_job.tex;
    g_hud_dark = (u32)g_job.dark;
    g_s3d_job = g_job.s3d;
    g_s3d_moved = g_job.moved;
    g_frame_verts = &g_verts_id[g_job.verts];
}

static int eye_of(const C3D_RenderTarget *t) { return t == &t_right ? 2 : 1; }
static void draw_on(C3D_RenderTarget *t, int eye) {
    const int v = (int)((const int *)g_frame_verts - g_verts_id);
    c3_draw(t, (Img){.id = g_cur.id, .eye = eye, .wide = t == &t_flat && g_top800}, g_build, v, -1);
}
static int g_ofs_rgb, g_rgb_ok = 1; /* config colofs: not this check's */
static void draw_frame_flat(void) { draw_on(c3_on, 0); }
static void draw_framebuffer(void) { c3_draw(c3_on, (Img){.id = FBVIEW, .wide = c3_on == &t_flat && g_top800}, 0, 0, -1); }
static void s3d_draw_pair(float px, u32 share) {
    (void)px, (void)share;
    C3D_RenderTarget *const l = g_target_eye ? &t_eye : &t_flat;
    C3D_FrameDrawOn(l);
    draw_on(l, eye_of(l));
    C3D_FrameDrawOn(&t_right);
    draw_on(&t_right, eye_of(&t_right));
}

/* ---- the bottom screen (its rules are bottom_c3d.c's own, cut) */
#define ALONE_AFTER 4u
static C3D_RenderTarget *const g_bt = &t_bottom;
static int g_live = 1, g_dirty = 1, g_had_hud, g_unshown, g_bt_ahead, g_ui_show, g_line_now, g_keys_valid, g_frog_live, g_cur_hud, g_seen_hud;
static u32 g_wait, g_pics, g_cur_key, g_cur_key_tex, g_seen_key, g_drawn_key, g_drawn_key_tex, g_key_age;
static u32 g_bot_why_dirty, g_bot_why_frog, g_bot_why_key, g_bot_why_tex, g_bot_skip;
static int g_text;
static void bottom_c3d_invalidate(void) { g_dirty = 1; }
static void bottom_pass(int src, int hud, u32 dark) { /* what bottom_c3d_draw does to the rules, and the picture */
    Img b = {.id = BOTTOM, .text = g_text, .menu = g_ui_show};
    g_unshown = g_bt_ahead = 0;
    C3D_FrameDrawOn(g_bt);
    if (!g_ui_show) {
        b.dark = !hud && dark;
        if (hud) b.hud = g_hudbuf_id[src], b.key = (int)g_hud_key[src], b.tex = (int)g_hud_key_tex[src];
    }
    c3_draw(g_bt, b, 0, 0, b.hud ? src : -1);
    if (g_ui_show) g_had_hud = 1, g_keys_valid = 0;
    else {
        g_had_hud = hud;
        g_drawn_key = hud ? g_cur_key : 0;
        g_drawn_key_tex = hud ? g_cur_key_tex : 0;
        g_keys_valid = 1;
    }
    g_pics = 0;
    g_dirty = 0;
    g_wait = 0;
    g_line_now = 0;
}

static struct { const u8 *fb; int mode; } g_fb_pic[2];
static int *top_back_pic(void) {
    const u8 *fb = (const u8 *)gfxGetFramebuffer(GFX_TOP, GFX_LEFT, NULL, NULL);
    const int i = !g_fb_pic[0].fb || g_fb_pic[0].fb == fb ? 0 : 1;
    if (g_fb_pic[i].fb != fb) {
        g_fb_pic[i].fb = fb;
        g_fb_pic[i].mode = g_top800 ? TOP_MODE_WIDE : TOP_MODE_PLAIN;
    }
    return &g_fb_pic[i].mode;
}
#define LCD_WAIT_MS 50.0

static int pvr_c3d_present_inner(int force);
static int present_bottom_only(int capture);
static int g_ta_poly_ask;              /* core ta.h */
static int g_refused;                  /* the Menu or the slider was in the way at a polygon of this picture */
#include "early_pic_state.inc" /* pvr_c3d.c: TopPic, g_early and its companions */
#include "early_pic_bottom.inc" /* bottom_c3d.c: hold, hold_end, wants_now, wants_frame */
#include "early_pic_top.inc"   /* pvr_c3d.c: the functions */

static int waiting(void) { return g_early.on; }
static int early_in3d(void) { return g_early.pic.in3d; } /* a pair, or at 800 dots one picture in 3D mode */

/* ---- the game --------------------------------------------------------------------------------------------------------- */
enum { EV_RENDER, EV_RENDER_SAME, EV_RENDER_ODD, EV_NAMED, EV_STEP, EV_FIELD, EV_CAPTURE, EV_UP, EV_DOWN, EV_MENU, EV_TEXT,
       EV_LINE, EV_SHOT, EV_HOME, EV_QUIET, EV_POLY, EV_N };
typedef struct Ev { u8 ev, a, b, c; } Ev;
enum { MAX_EV = 1000 };
static Ev g_ev[MAX_EV];
static int g_nev;

static int g_next_id, g_cap;           /* the render that is being captured, and its array */
static u32 g_w;                        /* FB_W_SOF1 of the last render */
static int g_seen_what[12];            /* how often the runs came to what they are for */

static void capture(void) { /* the TA begins the next picture: an array that nobody reads */
    if (g_cap) return;
    for (int i = 1; i <= VERTS; i++) {
        const void *p = &g_verts_id[i];
        if (p == g_pend_verts || p == g_flight_verts || p == g_s3d_shown_verts) {
            if (p == g_s3d_shown_verts) g_s3d_touched = 1;
            if (p != g_s3d_shown_verts || p == g_pend_verts || p == g_flight_verts) continue;
        }
        g_cap = i;
        g_verts_id[i] = g_next_id;
        g_s3d_touched = 1;
        return;
    }
    CHECK(0, "no vertex array is free");
}

static int held_id(void) { /* the render that waits for its flip, 0: none */
    if (g_early.on) return g_cur.id;
    if (!g_pending || !g_held) return 0;
    return !g_rj_open ? g_cur.id : g_job.fails ? 0 : g_job.id;
}
static void field(void) { /* main.c: the field is over, the present, the screens' blank */
    g_dcs.frames++;
    g_hw_frame++;
    if (g_s3d_pair_shown && !(s3d_sample() > 0.0f) && held_id()) { /* a picture in 3D is taken back: the held one now */
        g_flipped = held_id();
        g_back[g_flipped] = 1;
        g_seen_what[3]++;
    }
    if (pvr_c3d_present_inner(0) | g_flip_shown) {}
    g_flip_shown = 0;
    chip_some();
    blank();
}

static void render(int kind, const Ev *e) { /* pvr_c3d_render_inner and rj_render: the flip, then the post */
    const u32 other = g_w == 0x200000u ? 0x600000u : 0x200000u;
    u32 r1 = g_w, w1 = other;
    if (kind == EV_RENDER_SAME) r1 = other, w1 = g_w;
    if (kind == EV_RENDER_ODD) r1 = 0x123400u, w1 = other;
    capture();
    const int id = held_id();
    rj_join();
    CHECK(((g_pending && g_held) || g_early.on) == (id != 0), "a held render is there %d, and %d", g_pending && g_held, id);
    if (id) {
        if (r1 != g_pend_w1 && w1 == g_pend_w1) g_dropped[id] = 1, g_seen_what[0]++;
        else g_flipped = id;
        flip_at_render(r1, w1);
    } else g_seen_what[1]++; /* nothing held, or its job had failed */
    g_flip_miss = r1 == g_w ? 0 : g_flip_miss + 1;
    g_renders++;
    g_last_render_frame = (u32)g_dcs.frames;
    /* the post */
    g_job = (Render){.id = g_next_id++, .s3d = g_s3d_armed && s3d_sample() > 0.0f, .moved = e->a % 5 != 0, .hud = e->a % 3 != 0,
                     .fails = e->b % (kind == EV_RENDER_SAME ? 4 : 41) == 0, .busy = e->b % 4, .verts = g_cap};
    g_job.dark = !g_job.hud && e->a % 2;
    g_dark_of[g_job.id] = (char)g_job.dark;
    g_job.key = g_job.hud ? 1u + e->c / 40u : 0;
    g_job.tex = g_job.hud ? 1u + e->c % 40u : 0;
    g_key_of[g_job.id] = (u8)g_job.key;
    CHECK(!(g_gpu_busy && g_q.lastEntry < g_q.numEntries && g_q.entries[0].kind == GX_LIST && g_q.lastEntry == 0 &&
            g_q.entries[0].op[0].img.id > 0 && !g_dropped[g_q.entries[0].op[0].img.id] &&
            g_q.entries[0].op[0].build == g_build), "render %d is built over the indices the chip reads", g_job.id);
    g_pending = 1;
    g_pend_verts = &g_verts_id[g_cap];
    g_rj_open = 1;
    g_cap = 0;
    if (e->b % 4 == 3 && e->a % 2) rj_join(); /* no job: built here */
    g_held = g_flip_miss < 2;
    if (!g_held) g_flipped = g_job.id; /* shown at the end of its field */
    g_early_no = EARLY_NO_TRY;
    g_ta_poly_ask = g_early_mode >= 3 && g_held;
    g_refused = 0;
    g_pend_w1 = w1;
    g_pend_field = g_last_render_frame;
    g_w = w1;
    g_fbr = r1;
}

static void at_once(const char *what) { /* on the screen after two presents, when the chip has nothing else to do */
    for (int i = 0; i < 2; i++) {
        chip_all();
        field();
    }
    chip_all();
    blank();
    const Img *b = &S.bot[S.lcd[1]];
    CHECK(b->menu == g_ui_show && b->text == g_text, "%s is not on the screen (Menu %d, text %d of %d)", what, b->menu, b->text, g_text);
}

static void play(const Ev *e) {
    switch (e->ev) {
    case EV_RENDER: case EV_RENDER_SAME: case EV_RENDER_ODD: render(e->ev, e); break;
    case EV_NAMED: /* the game points the display at the held render before its next one */
        if (held_id()) g_fbr = g_pend_w1, g_flipped = held_id(), g_seen_what[2]++;
        break;
    case EV_STEP: pvr_c3d_step_wait(); break;
    case EV_POLY: { /* a parameter of the next picture: its capture has begun */
        capture();
        const int done = g_pending && g_held && (!g_rj_open || (!g_job.busy && !g_job.fails)) && gxq_idle(&g_q);
        if (bottom_c3d_wants_now() || (g_s3d_pair_shown && !(s3d_sample() > 0.0f))) g_refused = 1;
        if (g_ta_poly_ask) early_poly();
        CHECK(g_early_mode < 3 || !done || g_refused || g_early.on, "a picture that is built, with the chip free, is not drawn at a polygon");
        break;
    }
    case EV_FIELD: field(); break;
    case EV_CAPTURE: capture(); break;
    case EV_UP: g_s3d_slider = 0.5f; break;
    case EV_DOWN: g_s3d_slider = 0.0f; break;
    case EV_MENU:
        g_ui_show ^= 1;
        g_dirty = 1;
        if (g_ui_show) at_once("the Menu");
        break;
    case EV_TEXT: g_text++; g_dirty = 1; break;
    case EV_LINE:
        g_text++;
        g_dirty = g_line_now = 1;
        if (!g_ui_show) at_once("a status line");
        break;
    case EV_SHOT: /* asked for by the main loop just before a present */
        if (!g_shown_fb || S.shown_id == 0) break;
        chip_all();
        g_shot_want = S.shown_id;
        g_shot_req = 1;
        if (e->a % 4 == 0 && held_id()) g_fbr = g_pend_w1, g_flipped = held_id(); /* the same present shows the held one */
        field();
        CHECK(!g_shot_req, "a screenshot that was not taken");
        if (g_shot_got % 2) { /* and of the bottom one: C3D_SyncDisplayTransfer outside a frame leaves the queue empty and stopped */
            chip_all();
            q_active = 0;
            g_q.numEntries = g_q.lastEntry = 0;
            const Img *t = &t_bottom.frameBuf.img, *b = &S.bot[S.cur[1]]; /* bottom_ui_capture: the target, or the screen's buffer */
            if (t->id == BOTTOM && b->id == BOTTOM) {
                g_seen_what[10] += g_bt_ahead;
                CHECK(g_bt_ahead || (t->hud == b->hud && t->text == b->text && t->menu == b->menu && t->dark == b->dark),
                      "a screenshot of a bottom picture that is not on the screen: HUD %d, not %d", t->hud, b->hud);
            }
        }
        break;
    case EV_HOME: /* the system waits for the chip, and writes over the targets */
        rj_join();
        g_seen_what[4] += g_early.on;
        g_seen_what[5] += g_early.on && g_early.lost;
        {
            const int had = g_early.on, id = g_cur.id;
            pvr_c3d_early_undo();
            if (had && !g_pending) g_dropped[id] = 2; /* it could not be kept: one picture less */
        }
        chip_all();
        t_flat.frameBuf.img.id = t_eye.frameBuf.img.id = t_right.frameBuf.img.id = t_bottom.frameBuf.img.id = LOST;
        g_dirty = 1; /* bottom_c3d.c on_apt */
        break;
    case EV_QUIET: for (int i = 0; i < 33; i++) field(); break;
    }
    chip_some();
}

typedef struct Out { int n, id[4096], mode[4096], dark; Img bot; long waits; u32 early, ready; char lost[4096], back[4096]; } Out;
enum { MODES = 4 };
static Out g_out[MODES];

static void run(int early, int chip, u32 seed, const S3dTop *plan) {
    memset(&S, 0, sizeof S);
    S.byte = g_top_mode = plan->top800 ? TOP_MODE_WIDE : TOP_MODE_PLAIN;
    S.lcd[0] = S.lcd[1] = 0;
    memset(g_entries, 0, sizeof g_entries);
    memset(&g_q, 0, sizeof g_q);
    g_q.entries = g_entries;
    g_q.maxEntries = 32;
    g_q.callback = c3_done;
    gxq_watch(&g_q);
    q_active = q_half = c3_in = c3_swap_top = c3_swap_stereo = c3_swap_bot = 0;
    memset(&t_flat, 0, sizeof t_flat);
    t_eye = t_right = t_bottom = t_flat;
    t_right.side = GFX_RIGHT;
    t_bottom.screen = GFX_BOTTOM;
    g_plan = *plan;
    g_s3d_armed = plan->armed;
    g_top800 = plan->top800;
    g_left_out = c3_left = plan->eye ? &t_eye : &t_flat;
    memset((void *)&g_eswap, 0, sizeof g_eswap);
    g_frame_t0 = 0;
    memset(&g_early, 0, sizeof g_early);
    memset(g_idx_id, 0, sizeof g_idx_id);
    memset(g_verts_id, 0, sizeof g_verts_id);
    memset(g_hudbuf_id, 0, sizeof g_hudbuf_id);
    memset(g_dropped, 0, sizeof g_dropped);
    memset(g_back, 0, sizeof g_back);
    memset(g_key_of, 0, sizeof g_key_of);
    memset(g_dark_of, 0, sizeof g_dark_of);
    memset(g_fb_pic, 0, sizeof g_fb_pic);
    memset(&g_st, 0, sizeof g_st);
    memset(&g_seq, 0, sizeof g_seq);
    memset(&g_job, 0, sizeof g_job);
    memset(&g_cur, 0, sizeof g_cur);
    g_cfg.present = 1;
    g_cfg.present_early = g_early_mode = early;
    g_cfg.stereo_redraw = 1;
    g_cfg.bottom_redraw = 3;
    g_dcs.frames = 40;
    g_pending = g_held = g_in_flip = g_flip_shown = g_flip_miss = g_gpu_busy = g_rj_open = 0;
    g_pend_w1 = g_pend_field = g_renders = g_last_render_frame = 0;
    g_pend_verts = g_pend_strips = g_flight_verts = g_flight_strips = g_frame_verts = g_frame_strips = g_s3d_shown_verts = NULL;
    g_build = g_hud_build = 0;
    g_hud_shown = -1;
    g_hud_dark = g_dark_front = 0;
    memset(g_hud_nb, 0, sizeof g_hud_nb);
    g_shown_fb = g_shown_fb_r = NULL;
    g_shot_req = g_shot_want = g_shot_got = 0;
    g_s3d_slider = 0;
    g_s3d_job = g_s3d_moved = g_s3d_prev_pair = g_s3d_pair_shown = g_s3d_touched = 0;
    memset(&g_s3e, 0, sizeof g_s3e);
    g_dirty = 1;
    g_had_hud = g_unshown = g_bt_ahead = g_ui_show = g_line_now = g_keys_valid = g_cur_hud = g_seen_hud = 0;
    g_ta_poly_ask = g_refused = 0;
    g_wait = g_pics = g_cur_key = g_cur_key_tex = g_seen_key = g_drawn_key = g_drawn_key_tex = g_key_age = 0;
    g_text = 1;
    g_fb_ours = 1;
    g_next_id = 1;
    g_cap = 0;
    g_w = 0x600000u;
    g_fbr = 0x200000u;
    g_flipped = 0;
    g_waits = g_wait_calls = 0;
    g_frames = 0;
    g_chip = chip;
    g_dice = seed;
    for (int i = 0; i < g_nev; i++) play(&g_ev[i]);
    if (g_ui_show) play(&(Ev){EV_MENU, 0, 0, 0});
    for (int i = 0; i < 14; i++) { /* quiet: the bottom screen comes to what it has to show */
        chip_all();
        field();
    }
    chip_all();
    blank();
    CHECK(!g_eswap.at, "a swap is still owed at the end");
    Out *o = &g_out[early];
    o->n = g_seq.n;
    memcpy(o->id, g_seq.id, sizeof o->id);
    memcpy(o->mode, g_seq.mode, sizeof o->mode);
    memcpy(o->lost, g_dropped, sizeof o->lost);
    memcpy(o->back, g_back, sizeof o->back);
    o->bot = S.bot[S.lcd[1]];
    o->dark = S.shown_id > 0 && g_dark_of[S.shown_id];
    o->waits = g_waits;
    o->early = g_st.early;
    o->ready = g_st.early_ready;
    g_seen_what[6] += (int)g_st.early;
    g_seen_what[7] += (int)g_st.early_ready;
    g_seen_what[8] += (int)g_s3e.redraws;
    g_seen_what[9] += g_shot_got;
}

/* A script: pictures as the game makes them (a render, the next capture, the step wait, one to three fields), and between
 * them everything else, rarely or often. */
static void script(u32 seed) {
    static u32 r;
    r = seed * 2654435761u + 12345u;
#define RND(n) ((r = r * 1664525u + 1013904223u, r >> 16) % (n))
    const u32 wild = RND(4); /* 0: only the game; 3: something else at every second step */
    g_nev = 0;
    memset(g_ev, 0, sizeof g_ev);
    while (g_nev < MAX_EV - 16) {
        const u32 k = RND(60);
        Ev e = {k == 0 ? EV_RENDER_SAME : k == 1 ? EV_RENDER_ODD : EV_RENDER, 0, 0, 0};
        e.a = (u8)RND(256);
        e.b = (u8)RND(256);
        e.c = (u8)RND(256);
        g_ev[g_nev++] = e;
        const u32 late = RND(3); /* the next picture's capture: at once, or late */
        if (late) g_ev[g_nev++].ev = EV_CAPTURE;
        u32 fields = 1 + RND(3);
        if (RND(40) == 0) fields += 9;
        const u32 at = RND(fields + 1);
        for (u32 f = 0; f < fields && g_nev < MAX_EV - 8; f++) {
            if (f <= at) /* the first step: what the game draws of the next picture */
                for (u32 k2 = RND(4); k2; k2--) g_ev[g_nev++].ev = EV_POLY;
            if (f == at) g_ev[g_nev++].ev = EV_STEP;
            if (wild && RND(8 - 2 * wild) == 0) {
                static const u8 other[] = {EV_UP, EV_UP, EV_UP, EV_DOWN, EV_DOWN, EV_MENU, EV_MENU, EV_TEXT, EV_TEXT, EV_LINE, EV_SHOT,
                                           EV_SHOT, EV_HOME, EV_HOME, EV_NAMED, EV_STEP};
                g_ev[g_nev].ev = other[RND(sizeof other)];
                g_ev[g_nev++].a = (u8)RND(256);
                if (!late) g_ev[g_nev++].ev = EV_CAPTURE;
            }
            g_ev[g_nev++].ev = EV_FIELD;
        }
        if (RND(150) == 0) g_ev[g_nev++].ev = EV_QUIET;
    }
#undef RND
}

int main(int argc, char **argv) {
    const int scripts = argc > 1 ? atoi(argv[1]) : 3000;
    static const S3dTop plans[4] = {{0, 1, 1, 1}, {0, 0, 0, 1}, {0, 1, 0, 0}, {1, 0, 1, 1}}; /* ssaa, top800, eye, armed */
    static const int chips[4] = {3, 12, 35, 90};
    long pictures = 0, early = 0, ready = 0, waits[MODES] = {0}, drawn[MODES] = {0}, done[MODES] = {0};
    for (int s = 0; s < scripts && g_fails < 12; s++) {
        script((u32)s);
        for (int m = 0; m < MODES; m++) {
            snprintf(g_where, sizeof g_where, "script %d, present_early %d", s, m);
            run(m, chips[s & 3], (u32)s * 7919u + 1u + (u32)m, &plans[s >> 2 & 3]);
            waits[m] += g_out[m].waits;
            drawn[m] += g_out[m].early;
            done[m] += g_out[m].ready;
        }
        for (int m = 1; m < MODES; m++) {
            const Out *a = &g_out[0], *b = &g_out[m];
            snprintf(g_where, sizeof g_where, "script %d, present_early %d against 0", s, m);
            /* the same pictures. One that HOME took away after a frame had begun may lack; and one that the game dropped, or
             * had not flipped to at the end, may be in one of them, when it took a picture in 3D back there: whether that
             * waits for the next render goes by the chip, with 0 too */
            int i = 0, j = 0;
            for (;;) {
                const int x = i < a->n ? a->id[i] : 0, y = j < b->n ? b->id[j] : 0;
                if (!x && !y) break;
                if (x == y) i++, j++;
                else if (x > 0 && (b->lost[x] == 2 || (a->back[x] && (y > x || !y)))) i++;
                else if (y > 0 && b->back[y] && (x > y || !x)) j++;
                else if (i && x == a->id[i - 1]) i++; /* the same one shown once more, flat */
                else if (j && y == b->id[j - 1]) j++;
                else break;
            }
            CHECK(i == a->n && j == b->n, "picture %d of %d is render %d, not %d", i, a->n, j < b->n ? b->id[j] : 0, i < a->n ? a->id[i] : 0);
            if (a->id[a->n - 1] == b->id[b->n - 1]) /* (unless HOME took the last one) */
                CHECK(a->bot.text == b->bot.text && a->bot.menu == b->bot.menu && (a->bot.dark == b->bot.dark || b->bot.dark == b->dark) &&
                      a->bot.key == b->bot.key &&
                      a->bot.tex == b->bot.tex, "the bottom screen at the end: text %d menu %d dark %d key %d,%d, not %d %d %d %d,%d",
                  b->bot.text, b->bot.menu, b->bot.dark, b->bot.key, b->bot.tex, a->bot.text, a->bot.menu, a->bot.dark, a->bot.key, a->bot.tex);
            early += b->early;
            ready += b->ready;
        }
        pictures += g_out[0].n;
    }
    snprintf(g_where, sizeof g_where, "all scripts");
    CHECK(waits[1] <= waits[0] && waits[2] <= waits[0] && waits[3] <= waits[0], "waits for the chip: %ld, with 1 %ld, with 2 %ld, with 3 %ld",
          waits[0], waits[1], waits[2], waits[3]);
    if (scripts >= 1000) /* asked for at every polygon, more pictures are drawn early and done at their flip */
        CHECK(done[3] > done[2] + done[2] / 8 && drawn[3] > drawn[2] + drawn[2] / 8, "drawn early and done at the flip: with 2 %ld and %ld, with 3 %ld and %ld",
              drawn[2], done[2], drawn[3], done[3]);
    if (scripts >= 1000)
        CHECK(early > pictures / 3 && ready > early / 10 && g_seen_what[0] > 100 && g_seen_what[2] > 100 && g_seen_what[3] > 100 &&
                  g_seen_what[4] > 100 && g_seen_what[5] > 5 && g_seen_what[8] > 100 && g_seen_what[9] > 1000,
              "the runs do not come to what they are for: drawn early %ld of %ld, ready %ld, dropped %d, named %d, slider %d, HOME %d (%d after a "
              "bottom frame), taken back %d, shots %d", early, pictures, ready, g_seen_what[0], g_seen_what[2], g_seen_what[3], g_seen_what[4],
              g_seen_what[5], g_seen_what[8], g_seen_what[9]);
    printf("%d scripts with present_early 0 to 3: the same %ld pictures; %ld, %ld, %ld drawn early, %ld, %ld, %ld of them done at the flip; "
           "the game dropped %d, HOME came to %d waiting ones; waits for the chip %ld, %ld, %ld, %ld; %d failures\n", scripts, pictures, drawn[1], drawn[2], drawn[3], done[1], done[2], done[3], g_seen_what[0],
           g_seen_what[4], waits[0], waits[1], waits[2], waits[3], g_fails);
    return g_fails != 0;
}

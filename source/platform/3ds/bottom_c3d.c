/* Bottom screen as a second citro3d render target.
 *
 * During boot the bottom screen is libctru's text console (main.c). Before
 * the main loop main.c mutes the console and calls bottom_c3d_take_screen()
 * (through pvr_c3d_take_bottom_screen): from then on the bottom screen is
 * drawn in the same C3D frame as the top, with the game's HUD polygons
 * (pvr_c3d.c passes a callback) and the fps text.
 *
 * citro3d transfers only the targets drawn on in a frame, so the bottom
 * screen keeps its last picture when it is not drawn. Redraw rule (config
 * bottom_redraw, default 3; bottom_c3d_wants_frame): with a top frame, at once
 * when the HUD's content changed, appeared or vanished (pvr_c3d.c hashes what
 * the pass will draw) or the text changed (once a second); a change of the
 * HUD's textures and UVs alone (the timer's hundredths) at most every N-th
 * picture; nothing when nothing changed. bottom_redraw 0: every picture while
 * a HUD is shown or was shown last time.
 *
 * Text: libctru's 8x8 console font (consoleGetDefault()->font, MSB = left
 * pixel) as a 128x128 A8 texture, one quad per character, own pass-through
 * shader (ui.v.pica: no uniforms, no constants, so it cannot clobber the PVR
 * shader's uniform registers). Two lines per frame: the fps (bottom right,
 * after the HUD) and a label that the HUD callback can draw in between
 * (bottom_c3d_label: the boss name over SA's boss gauge), each white with a
 * 1-pixel black shadow, in its own part of the vertex buffer (the GPU reads
 * both after C3D_FrameEnd). Every bottom pass but Froggy's runs with the depth
 * test off and colour-only writes; the target has a 16-bit depth buffer only
 * when his model loaded (below).
 *
 * Under the HUD (config bottom_bg, bottom_progress; core/game/bottom_info.h):
 *  - the scene's background picture instead of the black clear: .bg files
 *    from sdmc:/3ds/sarecomp/bottom/ (tools/packaging/mkbottom.py), listed once at init;
 *    the scene (core bottom_scene) picks lvLLaA.bg, lvLL.bg or default.bg.
 *    Two texture slots (512x256 RGB565, 256 KB of linear memory each, made
 *    at the first picture): the shown one stays while a loader thread (config
 *    bg_core: the default core, the main thread's, or core 0 to 2 (core 1 by default); above the
 *    main thread's priority; it only waits for the SD card) reads the next
 *    file straight into the other slot with one read. A load
 *    starts only inside a bottom pass, after C3D_FrameBegin: the GPU has
 *    finished every earlier frame then, and this frame draws the old slot.
 *    Cutscene and level pictures alternate without a reload (two slots).
 *    In the game's menus, without a default.bg, the game's own menu picture
 *    is drawn instead: pvr_c3d.c copies its tiles into the HUD pass
 *    (bottom_c3d_game_bg; pvr_hud.h PVR_HUD_UNDER), so it needs no file.
 *  - the stage progress bar: the tracker runs once per present
 *    (bottom_c3d_frame), its sprite quads (core bottom_bar_quads) come from a
 *    256x64 RGBA8 atlas made at init, all in one draw; the bottom screen is
 *    redrawn when they change.
 * Both use the text program with a per-vertex colour (QuadVert), before the
 * HUD callback (which binds the PVR program again) and the text.
 *  - Froggy on Sand Hill (core/game/froggy.h; test key froggy, default 1): the game's
 *    own model and textures, read from the disc once at init, turn once every
 *    FROG_TURN_MS by the wall clock on a plain tone (FROG_BG_RGB) INSTEAD of the
 *    level's picture (Pictures Off: on black), only while the scene is Sand Hill; drawn
 *    after the clear and before the bar and the HUD (frog_draw: the CPU turns and
 *    lights the 600 corners into a vertex list, the text program draws it with a
 *    16-bit depth buffer, 150 KB of VRAM, made with the target only when the model
 *    loaded). He counts as a change at every top picture (botwhy f), never alone, so
 *    he adds no bottom-only frames of his own (only when he appears or goes, the
 *    screen is dirty, and a dirty screen is drawn alone after ALONE_AFTER presents
 *    without a top picture, e.g. during the load, as the level's picture was); his
 *    angle is the wall clock's at each top picture, so he stands still while the
 *    game shows none and steps more coarsely when it slows; behind the menus the
 *    tone shows without him. If
 *    the model cannot be made (another disc, a failed read, memory), the target has
 *    no depth buffer, the level's picture shows as before, and the log says why.
 *    On Big's stages while the player is Big (froggy_scene) the same Froggy turns
 *    OVER the level's picture (black without one: the clear, then the picture,
 *    him, the bar, the HUD). His place (froggy_place) is the middle of the screen,
 *    or with the HUD on this screen (pvr_c3d_hud_on_bottom, asked at each pass) the
 *    middle of what it leaves free; a change of the HUD marks the screen dirty, so
 *    he moves with the next picture.
 *
 * System-font UI (the play app's Menu and status badge;
 * bottom_ui_*, initialised by the play app, and as the stand-in of the place
 * names' font): the 3DS system font
 * (fontEnsureMapped), its glyph sheets used in place as A4 textures as
 * citro2d does, with linear filtering, so text scales smoothly. A picture is
 * a list of rectangles (vertical gradients, alpha-blended) and glyph quads
 * that the caller builds between bottom_ui_begin and bottom_ui_end; it is
 * drawn only when it changed (its hash). While shown (bottom_ui_show) it
 * replaces the HUD, the progress bar and the fps text over the scene's
 * picture; the badge is a small pill above the fps during play. Glyphs are
 * drawn in groups of one colour (fixed attribute) and one sheet (texture).
 * If the system font cannot be mapped, the 8x8 console font stands in. */
#include <3ds.h>
#include <citro3d.h>

#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "core/game/bottom_info.h"
#include "core/game/froggy.h"
#include "bottom_c3d.h"
#include "c3d_flush.h" /* c3d_flush, c3d_flush_tex, c3d_flush_raw (config flush) */
#include "hw.h" /* g_cfg, hwlog_printf, DATA_DIR */
#include "ui_shbin.h"
#include "badge_fit.h" /* the status line: every sentence whole, in one or two lines */

#define DISPLAY_TRANSFER_FLAGS \
    (GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(0) | GX_TRANSFER_RAW_COPY(0) | \
     GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) | GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB8) | \
     GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO))

#define BOTTOM_CLEAR 0x000000FFu /* RGBA behind the HUD: black, as the top screen's pillarbox */

typedef struct UiVert {
    float pos[4]; /* clip space, w = 1 */
    float uv[2];
} UiVert;

#define UI_MAX_CHARS 24
#define UI_LINE_VERTS (UI_MAX_CHARS * 5 * 6) /* one line with its outline (four black copies) */
#define UI_SCALE 2.0f /* 8x8 glyphs at 16x16 bottom-screen pixels */
#define UI_MARGIN 4.0f

static C3D_RenderTarget *g_bt;
static DVLB_s *g_ui_dvlb;
static shaderProgram_s g_ui_prog;
static C3D_Tex g_font;
/* Written after C3D_FrameBegin (GPU idle): one buffer is enough. Lines:
 * 0 = the fps text, 1 = the label (bottom_c3d_label). */
static UiVert *g_ui_vbo;
static char g_text[UI_MAX_CHARS + 1];
static int g_ok, g_font_ok, g_live, g_dirty, g_had_hud, g_hooked;
static int g_unshown; /* the last pass was drawn with a picture that is not on the screens yet (bottom_c3d_hold) */
static int g_bt_ahead; /* the target holds what the screen has not got: such a pass, waiting or given up (a screenshot) */
static u32 g_wait;    /* presents without a top frame since g_dirty was set */
static int g_line_now; /* the status line (bottom_ui_badge) changed since the last pass: drawn at the next present even
                        * without a top frame (no ALONE_AFTER wait), so a line set while the game draws nothing (the
                        * warp's loading notice) shows while it is true, not as the wait ends */
/* The redraw rule (bottom_c3d_wants_frame). cur: what a draw now would show; drawn: what the last pass drew. */
static u32 g_cur_key, g_cur_key_tex, g_drawn_key, g_drawn_key_tex, g_seen_key;
static int g_cur_hud, g_seen_hud, g_keys_valid;
static u32 g_pics;    /* top frames since the last bottom pass */
static u32 g_key_age; /* top frames since the HUD's content (key) last changed, capped at 255 */
u32 g_bot_why_dirty, g_bot_why_key, g_bot_why_tex, g_bot_skip; /* bottom frames drawn for: dirty / a real HUD change / textures only; top frames that skipped it */
#define ALONE_AFTER 4 /* then the bottom is drawn on its own (non-blocking frame) */
static aptHookCookie g_apt_cookie;

/* ---- background pictures and progress bar ---- */
typedef struct QuadVert {
    float pos[4]; /* clip space, w = 1 */
    float uv[2];
    float col[4];
} QuadVert;
#define QUAD_VERTS ((1 + BAR_MAX_QUADS) * 6) /* the picture, then the bar */

enum { BG_EMPTY, BG_LOADING, BG_READY, BG_FAILED };
typedef struct BgSlot {
    C3D_Tex tex;
    int alloc;
    int id;             /* file (bg_id_*), set before the load starts */
    volatile int state; /* BG_*: written by the loader once a load ends */
    u32 used;           /* last bottom pass that drew it */
} BgSlot;
#define BG_SLOTS 2
static BgSlot g_bgs[BG_SLOTS];
static int g_bg_on, g_bar_on;
static float g_bg_dim = 1.0f;
static u16 g_bg_have[64];      /* per level: bit 0 lvLL.bg, bit 1 + a lvLLaA.bg */
static int g_bg_have_def, g_bg_files;
static int g_bg_want = BG_ID_NONE; /* the file the scene wants (resolved) */
static int g_bg_seen[BG_SLOTS];    /* slot states at the last bottom_c3d_frame ... */
static int g_bg_seen_id[BG_SLOTS]; /* ... and the pictures (BgSlot.id) they were the states of */
static u32 g_bg_pass;
static int g_bg_wait;              /* this pass has no picture yet, one is on its way: the place's name waits for it */
static Thread g_bg_thread;
static char g_bg_core_name[16] = "-"; /* where the loader runs, for the log line */
static LightEvent g_bg_ev;
static volatile int g_bg_quit, g_bg_req = -1;
static C3D_Tex g_bar_tex;
static int g_bar_ok, g_bar_race;
static BarQuad g_bar_q[BAR_MAX_QUADS];
static u32 g_bar_n, g_bar_hash;
static QuadVert *g_quad_vbo;

/* ---- Froggy on Sand Hill and Big's stages (core/game/froggy.h) ---- */
static Froggy *g_frog;              /* NULL: off (the test key, or the model could not be made) */
static C3D_Tex g_frog_tex[FROG_NTEX];
static int g_frog_ntex;             /* textures made (the first g_frog_ntex) */
static FrogVert *g_frog_vbo;        /* in the pass's arena */
static int g_frog_live, g_frog_drawn; /* shown now (his scene, Pictures On or Off); this pass drew him */
static int g_frog_scene;            /* froggy_scene's FROG_* while live: Sand Hill (the tone) or Big's stage (the picture) */
static int g_bt_depth;              /* the target was made with his depth buffer */
u32 g_bot_why_frog;                 /* bottom frames drawn because he is shown */
u64 g_frog_ticks;                   /* CPU time of his part of the bottom passes (in botms): the transform and the
                                     * draw calls, not his share of the pass's one cache flush */
/* Command-buffer words a bottom pass needs beyond pvr_c3d.c's BOTTOM_CMD_WORDS while he is shown (8 draws of about
 * 73 words, the layout, a program change: about 1,100 by citro3d's source; about twice that kept). 0 otherwise. */
u32 bottom_c3d_extra_words(void) { return g_frog_live ? 2048u : 0u; }

/* ---- place name caption (core bottom_place_name, bottom_caption_glyphs; config bottom_names) ----
 * The game's subtitle font as a 512x128 A8 texture (64 KB of linear memory), built once from main RAM
 * when the first caption is due; bilinear, so the 0.625 scale stays smooth. If its table does not
 * check out, the 3DS system font (bottom_ui_init) stands in. Drawn after the HUD, before the fps, under the
 * game's fades (bottom_c3d_over), and only together with the place's picture (g_bg_wait). */
#define CAP_VERTS (6 * CAP_MAX * 6) /* 5 shadow copies and the text */
static UiVert *g_cap_vbo;
static C3D_Tex g_cap_tex;
static int g_cap_on, g_cap_font, g_cap_tex_ok; /* g_cap_font: 0 not built yet, 1 the game's, -1 the system font */
static const char *g_cap_name;                  /* the caption due (static string, NULL none) */
static void cap_font_init(void);

/* ---- one cache flush per bottom pass ---------------------------------------------------------------------
 * The pass's vertex buffers (the fps text and label, the picture and the bar, Froggy's, the place name) live in one
 * linear block, g_bot_arena. A buffer is written while the pass records its draws and read by the GPU only after
 * C3D_FrameEnd, so bflush() just notes the range written and bottom_c3d_draw() flushes everything from the lowest
 * to the highest byte noted in ONE call at its end (before the caller's C3D_FrameEnd), not one flush call per
 * buffer (3 per pass with a caption, the GSP IPC each). Buffers outside the arena (the data
 * build's system-font lists) are flushed at once. */
static u8 *g_bot_arena;
static u32 g_bot_arena_size;
static const u8 *g_bfl_lo, *g_bfl_hi;
#define BOT_ALIGN(n) (((n) + 127u) & ~127u) /* linearAlloc's own alignment */

static void bflush(const void *p, u32 n) {
    const u8 *a = (const u8 *)p, *b = a + n;
    if (!n) return;
    if (g_bot_arena && a >= g_bot_arena && b <= g_bot_arena + g_bot_arena_size) {
        if (!g_bfl_hi) { g_bfl_lo = a; g_bfl_hi = b; }
        else {
            if (a < g_bfl_lo) g_bfl_lo = a;
            if (b > g_bfl_hi) g_bfl_hi = b;
        }
        return;
    }
    c3d_flush(p, n);
}

static void bflush_commit(void) {
    if (!g_bfl_hi) return;
    c3d_flush(g_bfl_lo, (u32)(g_bfl_hi - g_bfl_lo));
    g_bfl_hi = NULL;
}

static inline u32 ui_morton(u32 x, u32 y) {
    return (x & 1) | ((y & 1) << 1) | ((x & 2) << 1) | ((y & 2) << 2) | ((x & 4) << 2) | ((y & 4) << 3);
}

/* pvr_c3d.c's layout: 8x8 Morton tiles, image row y at memory row h-1-y. */
static inline u32 ui_tile_offset(u32 x, u32 y, u32 w, u32 h) {
    y = h - 1 - y;
    return ((y >> 3) * (w >> 3) + (x >> 3)) * 64 + ui_morton(x & 7, y & 7);
}

/* ---- background pictures: the folder, the loader --------------------------------------- */

/* Which pictures sdmc:/3ds/sarecomp/bottom/ holds (once, at init). */
static void bg_scan(void) {
    DIR *d = opendir(DATA_DIR "/bottom");
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        const char *n = e->d_name;
        if (!strcasecmp(n, "default.bg")) {
            g_bg_have_def = 1;
            g_bg_files++;
            continue;
        }
        if ((n[0] | 32) != 'l' || (n[1] | 32) != 'v' || n[2] < '0' || n[2] > '9' || n[3] < '0' || n[3] > '9') continue;
        u32 lv = (u32)(n[2] - '0') * 10u + (u32)(n[3] - '0');
        if (lv >= 64) continue;
        if (!strcasecmp(n + 4, ".bg")) {
            g_bg_have[lv] |= 1;
            g_bg_files++;
        } else if ((n[4] | 32) == 'a' && n[5] >= '0' && n[5] <= '7' && !strcasecmp(n + 6, ".bg")) {
            g_bg_have[lv] |= (u16)(2u << (n[5] - '0'));
            g_bg_files++;
        }
    }
    closedir(d);
}

/* The file the scene wants: the act's, the level's, the default, none. */
static int bg_resolve(void) {
    s32 lv, act;
    if (bottom_scene(&lv, &act) && lv >= 0 && lv < 64) {
        if (act >= 0 && act < 8 && (g_bg_have[lv] & (2u << act))) return bg_id_act(lv, act);
        if (g_bg_have[lv] & 1) return bg_id_level(lv);
    }
    return g_bg_have_def ? BG_ID_DEFAULT : BG_ID_NONE;
}

/* Loader thread: one file straight into a slot's texture (header check, one
 * read of the payload, cache flush). */
static int bg_read(int id, u8 *tex) {
    char name[32], path[96];
    bg_file_name(id, name, sizeof name);
    snprintf(path, sizeof path, "/3ds/sarecomp/bottom/%s", name);
    u64 t0 = svcGetSystemTick();
    Handle fh;
    Result rc = FSUSER_OpenFileDirectly(&fh, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""), fsMakePath(PATH_ASCII, path),
                                        FS_OPEN_READ, 0);
    if (R_FAILED(rc)) {
        hwlog_printf("bottom: picture %s: open rc %08lX\n", name, (unsigned long)rc);
        return 0;
    }
    u64 size = 0;
    u32 got = 0;
    BgHeader h;
    int ok = R_SUCCEEDED(FSFILE_GetSize(fh, &size)) && R_SUCCEEDED(FSFILE_Read(fh, &got, 0, &h, sizeof h)) &&
             got == sizeof h && bg_header_ok(&h, (u32)size);
    if (ok) ok = R_SUCCEEDED(FSFILE_Read(fh, &got, BG_HDR_SIZE, tex + BG_TEX_OFFSET, BG_DATA_SIZE)) && got == BG_DATA_SIZE;
    FSFILE_Close(fh);
    if (ok) c3d_flush_raw(tex + BG_TEX_OFFSET, BG_DATA_SIZE);
    u64 dt = svcGetSystemTick() - t0;
    hwlog_printf("bottom: picture %s %s in %.1f ms (frame %lu)\n", name,
                 ok ? "loaded" : "INVALID (not a tools/packaging/mkbottom.py .bg file)", (double)dt / TICKS_PER_MS,
                 (unsigned long)g_hw_frame);
    return ok;
}

static void bg_thread_fn(void *arg) {
    (void)arg;
    for (;;) {
        LightEvent_Wait(&g_bg_ev);
        if (g_bg_quit) break;
        int s = __atomic_exchange_n(&g_bg_req, -1, __ATOMIC_ACQ_REL);
        if (s < 0 || s >= BG_SLOTS) continue;
        BgSlot *b = &g_bgs[s];
        int ok = bg_read(b->id, (u8 *)b->tex.data);
        __atomic_store_n(&b->state, ok ? BG_READY : BG_FAILED, __ATOMIC_RELEASE);
    }
}

/* A slot's texture (256 KB of linear memory), black until its first picture is loaded. 1 = the slot has one. */
static int bg_tex_make(BgSlot *b) {
    if (b->alloc) return 1;
    if (!C3D_TexInit(&b->tex, BG_TEX_W, BG_TEX_H, GPU_RGB565)) return 0;
    memset(b->tex.data, 0, b->tex.size);
    c3d_flush(b->tex.data, b->tex.size);
    C3D_TexSetFilter(&b->tex, GPU_NEAREST, GPU_NEAREST);
    C3D_TexSetWrap(&b->tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    b->alloc = 1;
    return 1;
}

#define BG_CORE1_PCT 25 /* the app's CPU-time share of core 1 if nothing set one (main.c CORE1_BASE_PCT) */
static int bg_init(void) {
    if (!g_bg_files) return 0; /* bg_scan ran first */
    LightEvent_Init(&g_bg_ev, RESET_ONESHOT);
    s32 prio = 0x30;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    prio -= 1; /* above the main thread: it runs only while the SD card is not busy for it */
    if (prio < 0x18) prio = 0x18;
    g_bg_quit = 0;
    /* config bg_core: -2 = libctru's default core (the main thread's); 0 to 2 pins the
     * loader there (default core 1, off the emulation thread's core: at a scene change
     * the loader would preempt the main thread, prio above it, for the file read's CPU work and the texture flush;
     * on core 2 next to the sound worker it cost the sound waits (console runs).
     * Core 2 does not exist on an Old 3DS, and a failed pinned start falls back to the default core. A thread on
     * core 1 needs an app CPU-time share of that core: this init runs before the workers' start-ups, so it sets the
     * base share itself (25%, the movie worker's and the disc worker's value; never lowered here). */
    int core = g_cfg.bg_core;
    if (core == 2 && !g_is_new3ds) {
        hwlog_printf("bottom: bg_core 2 needs a New 3DS: the picture loader stays on the default core\n");
        core = -2;
    }
    if (core == 1) {
        u32 pct = 0;
        APT_GetAppCpuTimeLimit(&pct);
        if (pct < BG_CORE1_PCT) {
            const Result rc = APT_SetAppCpuTimeLimit(BG_CORE1_PCT); /* needs exheader MaxCpu >= limit */
            APT_GetAppCpuTimeLimit(&pct);
            if (R_FAILED(rc)) {
                hwlog_printf("bottom: bg_core 1: the core-1 CPU-time limit cannot be set (rc %08lX): the picture loader stays on the default core\n",
                             (unsigned long)rc);
                core = -2;
            }
        }
    }
    g_bg_thread = threadCreate(bg_thread_fn, NULL, 16 * 1024, prio, core, false);
    if (!g_bg_thread && core != -2) {
        hwlog_printf("bottom: picture loader thread on core %d failed: the default core\n", core);
        core = -2;
        g_bg_thread = threadCreate(bg_thread_fn, NULL, 16 * 1024, prio, core, false);
    }
    if (core == -2) snprintf(g_bg_core_name, sizeof g_bg_core_name, "default core");
    else snprintf(g_bg_core_name, sizeof g_bg_core_name, "core %d", core);
    if (!g_bg_thread) return 0;
    /* Both textures now, while tens of MB are free. Made at the first picture and at the second different one, they
     * could meet a moment in play without a free block of 256 KB, and the player's pictures went off for the session.
     * bg_service tries once more for a slot that got none here. */
    for (int s = 0; s < BG_SLOTS; s++)
        if (!bg_tex_make(&g_bgs[s])) hwlog_printf("bottom: picture texture %d (256 KB of linear memory) not made at the start\n", s);
    return 1;
}

static void bg_exit(void) {
    if (g_bg_thread) {
        g_bg_quit = 1;
        __sync_synchronize(); /* before the signal: with an older one still waiting LightEvent_Signal returns at once, without
                               * a barrier, and the loader could take that one, not see g_bg_quit yet and sleep for good */
        LightEvent_Signal(&g_bg_ev);
        threadJoin(g_bg_thread, U64_MAX);
        threadFree(g_bg_thread);
        g_bg_thread = NULL;
    }
    for (int s = 0; s < BG_SLOTS; s++) {
        if (g_bgs[s].alloc) C3D_TexDelete(&g_bgs[s].tex);
        memset(&g_bgs[s], 0, sizeof g_bgs[s]);
        g_bg_seen[s] = BG_EMPTY;
        g_bg_seen_id[s] = 0;
    }
    g_bg_want = BG_ID_NONE;
}

/* 1 when a load began or ended since the last call, so the bottom screen has to be drawn again. Both the slot's state
 * and its picture count: a load that begins in a pass and ends before the next present leaves the slot as ready as it
 * was with the picture before, and only the picture's number tells (without it the new place's picture and name stayed
 * away until something else on this screen changed). id is this thread's own (bg_service). */
static int bg_news(void) {
    int news = 0;
    for (int s = 0; s < BG_SLOTS; s++) {
        const int st = __atomic_load_n(&g_bgs[s].state, __ATOMIC_ACQUIRE), id = g_bgs[s].id;
        if (st == g_bg_seen[s] && id == g_bg_seen_id[s]) continue;
        g_bg_seen[s] = st;
        g_bg_seen_id[s] = id;
        news = 1;
    }
    return news;
}

/* Inside a bottom pass, after C3D_FrameBegin: the GPU has finished every
 * earlier frame, so a slot this pass does not draw may be refilled. Returns
 * the slot to draw (-1: black). If the wanted picture is in no slot (and no
 * load runs), the least recently drawn slot is refilled; until it is ready
 * neither the former place's picture nor the new place's name is shown
 * (g_bg_wait): the two come together. */
static int bg_service(void) {
    int want = g_bg_want;
    g_bg_wait = 0;
    if (!g_bg_on || want == BG_ID_NONE) return -1;
    int have = -1, busy = 0;
    for (int s = 0; s < BG_SLOTS; s++) {
        int st = __atomic_load_n(&g_bgs[s].state, __ATOMIC_ACQUIRE);
        if (st == BG_LOADING) busy = 1;
        if (g_bgs[s].alloc && st != BG_EMPTY && g_bgs[s].id == want) have = s;
    }
    if (have >= 0) {
        int st = __atomic_load_n(&g_bgs[have].state, __ATOMIC_ACQUIRE);
        if (st == BG_READY) return have;
        if (st == BG_FAILED) return -1;
    } else if (!busy) {
        int v = -1;
        for (int s = 0; s < BG_SLOTS && v < 0; s++)
            if (__atomic_load_n(&g_bgs[s].state, __ATOMIC_ACQUIRE) != BG_READY) v = s;
        if (v < 0) v = g_bgs[0].used <= g_bgs[1].used ? 0 : 1;
        BgSlot *b = &g_bgs[v];
        if (!bg_tex_make(b)) {
            hwlog_printf("bottom: picture texture (256 KB of linear memory) failed: pictures off\n");
            g_bg_on = 0;
            return -1;
        }
        b->id = want;
        b->used = 0;
        __atomic_store_n(&b->state, BG_LOADING, __ATOMIC_RELEASE);
        __atomic_store_n(&g_bg_req, v, __ATOMIC_RELEASE);
        LightEvent_Signal(&g_bg_ev);
    }
    g_bg_wait = 1;
    return -1;
}

/* The bar's atlas as an RGBA8 texture (64 KB of linear memory). */
static int bar_init(void) {
    u32 *art = (u32 *)malloc(BAR_ATLAS_W * BAR_ATLAS_H * 4);
    if (!art) return 0;
    g_bar_race = bottom_bar_art(art); /* the game's race bar from the disc, else the drawn one */
    if (!C3D_TexInit(&g_bar_tex, BAR_ATLAS_W, BAR_ATLAS_H, GPU_RGBA8)) {
        free(art);
        return 0;
    }
    u32 *dst = (u32 *)g_bar_tex.data;
    for (u32 y = 0; y < BAR_ATLAS_H; y++)
        for (u32 x = 0; x < BAR_ATLAS_W; x++) {
            u32 c = art[y * BAR_ATLAS_W + x]; /* ARGB -> the PICA's RGBA8 word */
            dst[ui_tile_offset(x, y, BAR_ATLAS_W, BAR_ATLAS_H)] = (c << 8) | (c >> 24);
        }
    free(art);
    c3d_flush_tex(&g_bar_tex);
    /* the race bar is stretched 16x (bilinear, as the game draws it); the heads are drawn 1:1 */
    C3D_TexSetFilter(&g_bar_tex, g_bar_race ? GPU_LINEAR : GPU_NEAREST, g_bar_race ? GPU_LINEAR : GPU_NEAREST);
    C3D_TexSetWrap(&g_bar_tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    return 1;
}

/* His textures in the PICA's own 16-bit formats (the PVR's ARGB1555, RGB565 and ARGB4444 bit for bit, the
 * channels in the PICA's order), tiled; the CPU copies are freed. 0 if one cannot be made. */
static int frog_tex_init(void) {
    for (int i = 0; i < FROG_NTEX; i++) {
        FrogTex *t = &g_frog->tex[i];
        GPU_TEXCOLOR fmt = t->fmt == 1 ? GPU_RGB565 : t->fmt == 2 ? GPU_RGBA4 : GPU_RGBA5551;
        if (!t->px || !C3D_TexInit(&g_frog_tex[i], t->w, t->h, fmt)) return 0;
        g_frog_ntex = i + 1;
        u16 *dst = (u16 *)g_frog_tex[i].data;
        for (u32 y = 0; y < t->h; y++)
            for (u32 x = 0; x < t->w; x++) {
                u32 v = t->px[y * t->w + x];
                if (t->fmt == 2) v = ((v << 4) | (v >> 12)) & 0xFFFFu;     /* ARGB4444 -> RGBA4444 */
                else if (t->fmt == 0) v = ((v << 1) | (v >> 15)) & 0xFFFFu; /* ARGB1555 -> RGBA5551 */
                dst[ui_tile_offset(x, y, t->w, t->h)] = (u16)v;
            }
        c3d_flush_tex(&g_frog_tex[i]);
        C3D_TexSetFilter(&g_frog_tex[i], GPU_LINEAR, GPU_LINEAR);
        free(t->px);
        t->px = NULL;
    }
    return 1;
}

static void frog_exit(void) {
    for (int i = 0; i < g_frog_ntex; i++) C3D_TexDelete(&g_frog_tex[i]);
    g_frog_ntex = 0;
    if (g_frog) {
        froggy_free(g_frog);
        free(g_frog);
    }
    g_frog = NULL;
    g_frog_vbo = NULL;
    g_frog_live = g_frog_drawn = g_frog_scene = 0;
}

int bottom_c3d_init(void) {
    /* Froggy first: with his model the target gets a depth buffer */
    char why[200];
    u64 ft0 = svcGetSystemTick();
    why[0] = 0;
    if (g_cfg.froggy > 0) g_frog = froggy_load(why, sizeof why); /* the disc's reads, before the read-ahead worker */
    else snprintf(why, sizeof why, "the test key froggy=0");
    double fms = (double)(svcGetSystemTick() - ft0) / TICKS_PER_MS;
    g_bt = g_frog ? C3D_RenderTargetCreate(240, 320, GPU_RB_RGBA8, GPU_RB_DEPTH16) : NULL; /* 300 + 150 KB of VRAM */
    g_bt_depth = g_bt != NULL;
    if (g_frog && !g_bt) {
        snprintf(why, sizeof why, "no video memory for his depth buffer (150 KB)");
        frog_exit();
    }
    if (!g_bt) g_bt = C3D_RenderTargetCreate(240, 320, GPU_RB_RGBA8, -1); /* 300 KB of VRAM */
    if (!g_bt) return 0;
    if (g_frog && !frog_tex_init()) {
        snprintf(why, sizeof why, "no linear memory for his textures (46 KB)");
        frog_exit();
    }
    if (g_frog) {
        u32 blended = 0;
        for (u32 i = 0; i < g_frog->ngroups; i++) blended += g_frog->g[i].alpha;
        hwlog_printf("bottom: Froggy on Sand Hill and Big's stages: on (the game's model from the disc: %lu points, %lu triangles in %lu "
                     "groups (%lu blended), %d textures; read and made in %.1f ms; 150 KB of video memory for the "
                     "depth)\n", (unsigned long)g_frog->nverts, (unsigned long)g_frog->ntris,
                     (unsigned long)g_frog->ngroups, (unsigned long)blended, g_frog_ntex, fms);
    } else
        hwlog_printf("bottom: Froggy on Sand Hill and Big's stages: off (%s): the levels' pictures show%s\n", why,
                     g_bt_depth ? " (the bottom target keeps its unused depth buffer, 150 KB of video memory)" : "");
    const PrintConsole *dc = consoleGetDefault(); /* reads the default font only; creates no console */
    const u8 *gfx = (const u8 *)dc->font.gfx;
    u32 first = dc->font.asciiOffset, count = dc->font.numChars;
    if (!gfx || !C3D_TexInit(&g_font, 128, 128, GPU_A8)) return 0;
    g_font_ok = 1;
    u8 *dst = (u8 *)g_font.data;
    memset(dst, 0, 128 * 128);
    for (u32 c = 0; c < 256; c++) {
        if (c < first || c - first >= count) continue;
        const u8 *g = gfx + (c - first) * 8;
        for (u32 r = 0; r < 8; r++)
            for (u32 b = 0; b < 8; b++)
                if (g[r] & (0x80u >> b)) dst[ui_tile_offset((c & 15) * 8 + b, (c >> 4) * 8 + r, 128, 128)] = 0xFF;
    }
    c3d_flush_tex(&g_font);
    C3D_TexSetFilter(&g_font, GPU_NEAREST, GPU_NEAREST);
    C3D_TexSetWrap(&g_font, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    g_ui_dvlb = DVLB_ParseFile((u32 *)ui_shbin, ui_shbin_size);
    if (!g_ui_dvlb) return 0;
    shaderProgramInit(&g_ui_prog);
    shaderProgramSetVsh(&g_ui_prog, &g_ui_dvlb->DVLE[0]);
    {   /* the pass's vertex buffers in one block: the fps text lines, the picture and bar quads, the place name
         * (bflush: one cache flush per pass) */
        u32 o_quad = BOT_ALIGN(2 * UI_LINE_VERTS * (u32)sizeof(UiVert));
        u32 o_frog = o_quad + BOT_ALIGN(QUAD_VERTS * (u32)sizeof(QuadVert)); /* Froggy's before the caption's: the */
        u32 o_cap = o_frog + (g_frog ? BOT_ALIGN(g_frog->ncorners * (u32)sizeof(FrogVert)) : 0u); /* flush ends at */
        u32 total = o_cap + (g_cfg.bottom_names > 0 ? BOT_ALIGN(CAP_VERTS * (u32)sizeof(UiVert)) : 0u); /* the last write */
        g_bot_arena = (u8 *)linearAlloc(total);
        if (!g_bot_arena) return 0;
        g_frog_vbo = g_frog ? (FrogVert *)(g_bot_arena + o_frog) : NULL;
        g_bot_arena_size = total;
        g_ui_vbo = (UiVert *)g_bot_arena;
        g_quad_vbo = (QuadVert *)(g_bot_arena + o_quad);
        g_cap_vbo = g_cfg.bottom_names > 0 ? (UiVert *)(g_bot_arena + o_cap) : NULL;
    }
    /* Under the HUD: pictures and the progress bar (optional: without them the screen is black, as before). */
    g_bar_on = g_quad_vbo && g_cfg.bottom_progress > 0 && (g_bar_ok = bar_init());
    g_bg_dim = (float)(g_cfg.bottom_dim >= 10 && g_cfg.bottom_dim <= 100 ? g_cfg.bottom_dim : 100) / 100.0f;
    bg_scan(); /* also with bottom_bg 0: the Pictures row says whether the player's pictures need the next start */
    g_bg_on = g_quad_vbo && g_cfg.bottom_bg > 0 && bg_init();
    stage_progress_reset();
    g_cap_on = g_cfg.bottom_names > 0 && g_cap_vbo != NULL;
    hwlog_printf("bottom: redraw %s\n",
                 g_cfg.bottom_redraw <= 0 ? "every picture while a HUD is shown (bottom_redraw 0)"
                 : g_cfg.bottom_redraw == 1 ? "only when something changes (bottom_redraw 1)"
                 : "on change (HUD textures alone, the timer's hundredths, every bottom_redraw-th picture)");
    hwlog_printf("bottom: pictures %s (%d files in " DATA_DIR "/bottom, default %s, dim %d%%, loader %s) progress bar %s names %s\n",
                 g_bg_on                ? "on"
                 : g_cfg.bottom_bg <= 0 ? "off (config)"
                 : g_bg_files           ? "FAILED (loader thread; the game's menu picture only)"
                                        : "on (no files: the game's menu picture only)",
                 g_bg_files, g_bg_have_def ? "yes" : "no", (int)(g_bg_dim * 100.0f + 0.5f), g_bg_core_name,
                 g_bar_on ? (g_bar_race ? "on (the game's race bar)" : "on (drawn: MILESRACE.PRS not read)")
                 : g_cfg.bottom_progress > 0 ? "FAILED" : "off (config)",
                 g_cap_on ? "on" : g_cfg.bottom_names > 0 ? "FAILED" : "off (config)");
    g_ok = 1;
    return 1;
}

static void ui_exit(void);

void bottom_c3d_exit(void) {
    if (g_hooked) aptUnhook(&g_apt_cookie);
    g_hooked = 0;
    ui_exit();
    bg_exit();
    frog_exit();
    g_bg_on = 0;
    if (g_bar_ok) C3D_TexDelete(&g_bar_tex);
    g_bar_ok = g_bar_on = 0;
    if (g_cap_tex_ok) C3D_TexDelete(&g_cap_tex);
    g_cap_vbo = NULL;
    g_cap_tex_ok = g_cap_on = g_cap_font = 0;
    g_cap_name = NULL;
    g_bar_n = 0;
    g_quad_vbo = NULL;
    if (g_bot_arena) linearFree(g_bot_arena); /* the three vertex buffers */
    g_bot_arena = NULL;
    g_bot_arena_size = 0;
    g_bfl_hi = NULL;
    if (g_ui_dvlb) {
        shaderProgramFree(&g_ui_prog);
        DVLB_Free(g_ui_dvlb);
    }
    if (g_font_ok) C3D_TexDelete(&g_font);
    g_font_ok = 0;
    if (g_bt) C3D_RenderTargetDelete(g_bt); /* unlinks it first if linked */
    g_ui_vbo = NULL;
    g_ui_dvlb = NULL;
    g_bt = NULL;
    g_ok = g_live = 0;
}

/* Back from the HOME menu or sleep: draw the bottom screen again soon. */
static void on_apt(APT_HookType hook, void *param) {
    (void)param;
    if (hook == APTHOOK_ONRESTORE || hook == APTHOOK_ONWAKEUP) g_dirty = 1;
}

/* The console left the bottom screen RGB565 and single-buffered;
 * gfxInitDefault sized both buffers for BGR8, so this allocates nothing.
 * The new format reaches the LCD with the first swap, together with the
 * first frame citro3d transfers into the buffer the console never showed. */
int bottom_c3d_take_screen(void) {
    if (!g_ok) return 0;
    if (g_live) return 1;
    gfxSetScreenFormat(GFX_BOTTOM, GSP_BGR8_OES);
    gfxSetDoubleBuffering(GFX_BOTTOM, true);
    C3D_RenderTargetSetOutput(g_bt, GFX_BOTTOM, GFX_LEFT, DISPLAY_TRANSFER_FLAGS);
    if (!g_hooked) aptHook(&g_apt_cookie, on_apt, NULL);
    g_hooked = 1;
    g_live = 1;
    g_dirty = 1;
    g_keys_valid = 0;
    return 1;
}

/* Both bottom framebuffers to black (0 in BGR8 and in RGB565). consoleInit
 * switches to RGB565 single-buffered and swaps (gfxSwapBuffersGpu) a VBlank
 * before it clears its buffer: without this, the last BGR8 frame shows read
 * as RGB565 for that VBlank. libctru's gfxGetFramebuffer returns buffer
 * cur ^ doublebuffered, and gfxSetDoubleBuffering only sets that flag, so
 * the two calls below reach the back and the shown buffer. Both were sized
 * for BGR8 by gfxInitDefault. */
static void bottom_fb_clear(void) {
    for (int db = 1; db >= 0; db--) {
        gfxSetDoubleBuffering(GFX_BOTTOM, db);
        u8 *fb = gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);
        memset(fb, 0, 240 * 320 * 3);
        GSPGPU_FlushDataCache(fb, 240 * 320 * 3);
    }
    gfxSetDoubleBuffering(GFX_BOTTOM, true);
}

void bottom_c3d_release_screen(void) {
    if (!g_live) return;
    C3D_RenderTargetSetOutput(NULL, GFX_BOTTOM, GFX_LEFT, 0); /* outside a frame: waits for the GPU queue */
    bottom_fb_clear(); /* nothing transfers into them any more */
    g_live = 0;
    g_had_hud = 0;
    g_keys_valid = 0;
}

int bottom_c3d_live(void) { return g_live; }
/* A player's default.bg is their choice for the menus: it wins over the game's picture there. */
int bottom_c3d_game_bg(void) { return g_live && g_cfg.bottom_bg > 0 && !(g_bg_on && g_bg_have_def); }
void bottom_c3d_invalidate(void) { g_dirty = 1; }

/* A pass drawn before its picture's turn (pvr_c3d.c "drawn early, shown in turn"). While it waits, the screen has not seen
 * what the pass drew (a new place's picture, a text), so it wants a frame of its own after the usual wait, as if nothing
 * had been drawn. */
C3D_RenderTarget *bottom_c3d_hold(void) {
    if (!g_bt || !g_bt->used) return NULL;
    g_bt->used = false;
    g_unshown = g_bt_ahead = 1;
    return g_bt;
}
void bottom_c3d_hold_end(int shown) {
    g_unshown = 0;
    if (shown) g_bt_ahead = 0;
    else g_dirty = 1;
}

/* The part of the fps line t that is drawn: all of it, or with config bottom_fps 0 the warning before the count
 * (main.c writes "[warning  ]NN.N fps"); its length. */
static int text_shown_len(const char *t) {
    int n = (int)strlen(t);
    if (g_cfg.bottom_fps > 0 || n < 3 || strcmp(t + n - 3, "fps")) return n;
    n -= 3;
    while (n > 0 && t[n - 1] == ' ') n--;
    while (n > 0 && ((t[n - 1] >= '0' && t[n - 1] <= '9') || t[n - 1] == '.' || t[n - 1] == '-')) n--;
    while (n > 0 && t[n - 1] == ' ') n--;
    return n;
}

void bottom_c3d_set_text(const char *s) {
    char t[UI_MAX_CHARS + 1];
    snprintf(t, sizeof t, "%s", s);
    if (strcmp(t, g_text)) {
        /* a hidden count changes nothing on the screen: redrawn only when the drawn part (its length or its
         * characters) changes; the warning sits at the right edge whatever the hidden count is */
        const int a = text_shown_len(g_text), b = text_shown_len(t);
        if (a != b || strncmp(g_text, t, (size_t)a)) g_dirty = 1;
        memcpy(g_text, t, sizeof g_text);
    }
}

void bottom_c3d_set_fps(int on) {
    g_cfg.bottom_fps = on != 0;
    g_dirty = 1;
}

static int g_ui_show; /* the system-font picture replaces the HUD (bottom_ui_show) */

/* What a frame of its own must bring at the next present: the Menu's picture, a status line. */
int bottom_c3d_wants_now(void) { return g_live && (g_ui_show || (g_dirty && g_line_now)); }

int bottom_c3d_wants_frame(int top, int hud, u32 key, u32 key_tex) {
    if (!g_live) return 0;
    if (g_ui_show) return g_dirty; /* the game is paused: draw a changed picture at once, even alone */
    hud = hud != 0;
    g_cur_key = key;
    g_cur_key_tex = key_tex;
    g_cur_hud = hud;
    int n = g_cfg.bottom_redraw;
    if (top) {
        g_wait = 0; /* top frames are coming: they carry the updates */
        g_pics++;
        if (key != g_seen_key || hud != g_seen_hud) {
            g_seen_key = key;
            g_seen_hud = hud;
            g_key_age = 0;
        } else if (g_key_age < 255) g_key_age++;
        if (g_dirty) {
            g_bot_why_dirty++;
            return 1;
        }
        /* he turns: every top picture redraws the bottom while he shows; never a bottom-only frame for him */
        if (g_frog_live) {
            g_bot_why_frog++;
            return 1;
        }
        if (n <= 0) return hud || g_had_hud; /* the old rule: every picture with a HUD */
        if (!g_keys_valid || hud != g_had_hud || (hud && key != g_drawn_key)) { /* appeared, vanished or a real change: at once */
            g_bot_why_key++;
            return 1;
        }
        if (!hud || key_tex == g_drawn_key_tex) { /* nothing changed */
            g_bot_skip++;
            return 0;
        }
        /* Only the textures changed (the timer's hundredths): at most every n-th picture; at once right after a real
         * change (the snapshot's numbers may lead the drawn digits by a picture). */
        if (g_key_age <= 1 || g_pics >= (u32)n) {
            g_bot_why_tex++;
            return 1;
        }
        g_bot_skip++;
        return 0;
    }
    /* No top frame: give the next renders (every 1-2 presents in game) a chance to carry the update before a
     * bottom-only frame. That frame also comes for a held-back HUD change, so a stale HUD never stays long. */
    int pending = n > 0 && (!g_keys_valid ? g_had_hud || hud
                                           : hud != g_had_hud || (hud && (key != g_drawn_key || key_tex != g_drawn_key_tex)));
    if (!(g_dirty || pending || g_unshown) || (++g_wait <= ALONE_AFTER && !g_line_now)) return 0;
    if (g_dirty) g_bot_why_dirty++;
    else if (!g_keys_valid || hud != g_had_hud || key != g_drawn_key) g_bot_why_key++;
    else g_bot_why_tex++;
    return 1;
}

/* Bottom-screen pixel (sx right, sy down; 320x240) -> clip space of the
 * 240x320 target, which the screen shows rotated by 90 degrees. */
static inline void ui_put(UiVert *o, float sx, float sy, float u, float v) {
    o->pos[0] = 1.0f - sy / 120.0f;
    o->pos[1] = 1.0f - sx / 160.0f;
    o->pos[2] = -0.5f;
    o->pos[3] = 1.0f;
    o->uv[0] = u;
    o->uv[1] = v;
}

/* At most UI_MAX_CHARS characters, glyph pixels of `scale` screen pixels. */
static int ui_quads(UiVert *o, const char *s, float x, float y, float scale) {
    int n = 0;
    for (int i = 0; *s && i < UI_MAX_CHARS; s++, i++, x += 8.0f * scale) {
        u32 c = (u8)*s;
        if (c == ' ') continue;
        /* glyph c is the 8x8 cell (c & 15, c >> 4) from the top left; with
         * ui_tile_offset's row flip, t counts image rows from the top (as on the PVR) */
        float u0 = (float)(c & 15) / 16.0f, u1 = u0 + 1.0f / 16.0f;
        float v0 = (float)(c >> 4) / 16.0f, v1 = v0 + 1.0f / 16.0f;
        float x1 = x + 8.0f * scale, y1 = y + 8.0f * scale;
        ui_put(&o[n++], x, y, u0, v0);
        ui_put(&o[n++], x1, y, u1, v0);
        ui_put(&o[n++], x, y1, u0, v1);
        ui_put(&o[n++], x, y1, u0, v1);
        ui_put(&o[n++], x1, y, u1, v0);
        ui_put(&o[n++], x1, y1, u1, v1);
    }
    return n;
}

/* One line of white text at bottom-screen (x, y), in vertex-buffer line `line`, with its shadow (+1, +1, black) or
 * (outline) a black copy at the four diagonal neighbours, which keeps it readable on a white picture (the game's
 * menu background). Binds the text program and state. */
static void ui_line(int line, const char *s, float x, float y, float scale, int outline) {
    static const s8 k_off[4][2] = {{1, 1}, {-1, -1}, {1, -1}, {-1, 1}}; /* the shadow is the first */
    const int ncopy = outline ? 4 : 1;
    UiVert *o = g_ui_vbo + line * UI_LINE_VERTS;
    int n = 0;
    for (int c = 0; c < ncopy; c++) n += ui_quads(o + n, s, x + k_off[c][0], y + k_off[c][1], scale);
    const int nw = ui_quads(o + n, s, x, y, scale);
    if (!nw) return;
    bflush(o, (u32)(n + nw) * sizeof(UiVert));

    C3D_BindProgram(&g_ui_prog);
    C3D_AttrInfo *ai = C3D_GetAttrInfo();
    AttrInfo_Init(ai);
    AttrInfo_AddLoader(ai, 0, GPU_FLOAT, 4); /* v0: clip position */
    AttrInfo_AddLoader(ai, 1, GPU_FLOAT, 2); /* v1: uv */
    AttrInfo_AddFixed(ai, 2);                /* v2: colour */
    C3D_BufInfo *bi = C3D_GetBufInfo();
    BufInfo_Init(bi);
    BufInfo_Add(bi, o, sizeof(UiVert), 2, 0x10);
    C3D_TexEnv *env = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_RGB, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
    C3D_TexEnvFunc(env, C3D_RGB, GPU_REPLACE);
    C3D_TexEnvSrc(env, C3D_Alpha, GPU_TEXTURE0, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
    C3D_TexEnvFunc(env, C3D_Alpha, GPU_MODULATE);
    C3D_TexEnvInit(C3D_GetTexEnv(1));
    C3D_TexEnvInit(C3D_GetTexEnv(2));
    C3D_TexBind(0, &g_font);
    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
    C3D_AlphaTest(true, GPU_GREATER, 0x7F);
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
    C3D_FogGasMode(GPU_NO_FOG, GPU_PLAIN_DENSITY, false);
    C3D_FixedAttribSet(2, 0.0f, 0.0f, 0.0f, 1.0f);
    C3D_DrawArrays(GPU_TRIANGLES, 0, n);
    C3D_FixedAttribSet(2, 1.0f, 1.0f, 1.0f, 1.0f);
    C3D_DrawArrays(GPU_TRIANGLES, n, nw);
}

/* Left edge of the part of the fps line that is drawn (the whole line, or with the counter hidden only its warning,
 * at the right edge); 320 when nothing is drawn. */
static float text_x(void) {
    const int n = text_shown_len(g_text);
    if (!n) return 320.0f;
    return 320.0f - UI_MARGIN - (float)n * 8.0f * UI_SCALE;
}

static void text_draw(void) {
    const int n = text_shown_len(g_text);
    if (!n) return;
    char t[UI_MAX_CHARS + 1];
    snprintf(t, sizeof t, "%.*s", n, g_text);
    float y = 240.0f - UI_MARGIN - 8.0f * UI_SCALE; /* bottom-right corner */
    ui_line(0, t, text_x(), y, UI_SCALE, 1);
}

void bottom_c3d_label(const char *s, float x, float y, float scale) {
    if (s && s[0]) ui_line(1, s, x, y, scale, 0);
}

void bottom_c3d_frame(void) {
    if (!g_live) return;
    {   /* Froggy: Sand Hill, or Big's stage as Big (froggy_scene), with Pictures On and Off (the Settings row) */
        s32 lv, act;
        int sc = g_frog && bottom_scene(&lv, &act) ? froggy_scene(lv, act, bottom_character()) : FROG_NONE;
        if (sc != g_frog_scene) {
            g_frog_scene = sc;
            g_frog_live = sc != FROG_NONE;
            g_dirty = 1;
        }
    }
    if (g_bg_on) {
        /* on Sand Hill he replaces the level's picture: it is not loaded; on Big's stages he turns over it */
        int w = g_frog_scene == FROG_SAND_HILL ? BG_ID_NONE : bg_resolve();
        if (w != g_bg_want) {
            g_bg_want = w;
            g_dirty = 1;
        }
        if (bg_news()) g_dirty = 1;
    }
    if (g_cap_on) { /* the caption goes with the level's picture */
        s32 lv, act;
        const char *nm = bottom_scene(&lv, &act) ? bottom_place_name(lv, act) : NULL;
        if (nm && !g_cap_font) cap_font_init();
        if (nm != g_cap_name) {
            g_cap_name = nm;
            g_dirty = 1;
        }
    }
    if (g_bar_on) {
        stage_progress_update();
        BarQuad q[BAR_MAX_QUADS];
        const StageProgress *sp = stage_progress();
        /* one race bar: in Tails' races the game's own (moved here with the HUD, or on the top screen with
         * hud=top) unless the HUD is off */
        u32 n = pvr_c3d_game_race_bar(bottom_bar_game_race(sp)) ? 0 : bottom_bar_quads(sp, q);
        u32 h = bottom_bar_hash(q, n);
        if (n != g_bar_n || h != g_bar_hash) {
            memcpy(g_bar_q, q, n * sizeof *q);
            g_bar_n = n;
            g_bar_hash = h;
            g_dirty = 1;
        }
    }
}

int bottom_c3d_progress_on(void) { return g_bar_on; }

#if SETTINGS_ON
/* The Menu's Settings rows (warpmenu.c). Main thread, the game paused between fields: everything below is read
 * by this thread's presents (bottom_c3d_frame, the bottom pass), never by the picture loader, so plain stores do.
 * g_cfg keeps the value the player chose (the log lines and the settings file read it); the flags here are what
 * runs. On needs what boot made (the loader thread, the bar's atlas, the caption buffer): nothing is started or
 * reserved here, so without them On waits for the next start (the menu asks *_can_on itself). */
/* On always shows the game's menu picture at once (bottom_c3d_game_bg); the player's .bg files need the loader thread,
 * which starts only when Pictures was on at boot, so with files and no thread they wait for the next start. */
int bottom_c3d_bg_can_on(void) { return g_ok && (g_bg_thread != NULL || g_bg_files == 0); }
void bottom_c3d_set_bg(int on) {
    g_cfg.bottom_bg = on != 0;
    /* the menu's presents run bottom_c3d_frame: it picks the scene's picture and notes its load */
    g_bg_on = on && g_quad_vbo && g_bg_thread;
    g_dirty = 1;
}

/* 10 to 100 percent; the next bottom pass draws the picture with it (also behind the menu). */
void bottom_c3d_set_dim(int pct) {
    if (pct < 10) pct = 10;
    if (pct > 100) pct = 100;
    g_cfg.bottom_dim = pct;
    g_bg_dim = (float)pct / 100.0f;
    g_dirty = 1;
}

int bottom_c3d_progress_can_on(void) { return g_quad_vbo && g_bar_ok; }
void bottom_c3d_set_progress(int on) {
    g_cfg.bottom_progress = on != 0;
    int now = on && bottom_c3d_progress_can_on();
    if (now && !g_bar_on) stage_progress_reset(); /* the tracker missed the fields while off: it starts again */
    if (!now) { /* under_draw draws g_bar_n quads whatever g_bar_on says */
        g_bar_n = 0;
        g_bar_hash = 0;
    }
    g_bar_on = now;
    g_dirty = 1;
}

int bottom_c3d_names_can_on(void) { return g_cap_vbo != NULL; }
void bottom_c3d_set_names(int on) {
    g_cfg.bottom_names = on != 0;
    g_cap_on = on && bottom_c3d_names_can_on();
    if (!g_cap_on) g_cap_name = NULL; /* bottom_c3d_frame sets it again when turned on */
    g_dirty = 1;
}
#endif

/* One sprite as two triangles: bottom-screen rect, texture rect (0..1), colour. */
static int quad_put(QuadVert *o, float x0, float y0, float x1, float y1, float s0, float t0, float s1, float t1,
                    const float *c) {
    static const u8 kx[6] = {0, 1, 0, 0, 1, 1}, ky[6] = {0, 0, 1, 1, 0, 1};
    for (int k = 0; k < 6; k++) {
        float sx = kx[k] ? x1 : x0, sy = ky[k] ? y1 : y0;
        o[k].pos[0] = 1.0f - sy / 120.0f; /* as ui_put: the 240x320 target shows the screen rotated */
        o[k].pos[1] = 1.0f - sx / 160.0f;
        o[k].pos[2] = -0.5f;
        o[k].pos[3] = 1.0f;
        o[k].uv[0] = kx[k] ? s1 : s0;
        o[k].uv[1] = ky[k] ? t1 : t0;
        memcpy(o[k].col, c, 4 * sizeof(float));
    }
    return 6;
}

static int g_under_bound; /* this pass bound the text program for the picture or the bar */
int bottom_c3d_under_drawn(void) { return g_under_bound || g_frog_drawn; }

static void frog_draw(void);

/* The text program with the quads' layout (QuadVert from o) and texture x vertex colour, no depth or alpha test. */
static void quad_state(QuadVert *o) {
    C3D_BindProgram(&g_ui_prog);
    C3D_AttrInfo *ai = C3D_GetAttrInfo();
    AttrInfo_Init(ai);
    AttrInfo_AddLoader(ai, 0, GPU_FLOAT, 4); /* v0: clip position */
    AttrInfo_AddLoader(ai, 1, GPU_FLOAT, 2); /* v1: uv */
    AttrInfo_AddLoader(ai, 2, GPU_FLOAT, 4); /* v2: colour */
    C3D_BufInfo *bi = C3D_GetBufInfo();
    BufInfo_Init(bi);
    BufInfo_Add(bi, o, sizeof(QuadVert), 3, 0x210);
    C3D_TexEnv *env = C3D_GetTexEnv(0); /* texture x vertex colour */
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
    C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
    C3D_TexEnvInit(C3D_GetTexEnv(1));
    C3D_TexEnvInit(C3D_GetTexEnv(2));
    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    C3D_FogGasMode(GPU_NO_FOG, GPU_PLAIN_DENSITY, false);
}

/* The picture (slot, -1 none), then the bar, under the HUD: two draws; with frog, Froggy between them (Big's
 * stages: over the picture, under the bar). */
static void under_draw(int slot, int frog) {
    g_under_bound = 0;
    if (slot < 0 && !g_bar_n) {
        if (frog) frog_draw();
        return;
    }
    QuadVert *o = g_quad_vbo;
    int n = 0;
    if (slot >= 0) {
        const float c[4] = {g_bg_dim, g_bg_dim, g_bg_dim, 1.0f};
        n += quad_put(o, 0.0f, 0.0f, 320.0f, 240.0f, 0.0f, 0.0f, (float)BG_PIC_W / BG_TEX_W, (float)BG_PIC_H / BG_TEX_H, c);
    }
    int nb = n;
    for (u32 k = 0; k < g_bar_n; k++) {
        const BarQuad *q = &g_bar_q[k];
        const float c[4] = {(float)((q->tint >> 16) & 255) / 255.0f, (float)((q->tint >> 8) & 255) / 255.0f,
                            (float)(q->tint & 255) / 255.0f, (float)(q->tint >> 24) / 255.0f};
        if (!q->w || !q->h) continue; /* a place holder (the life icon is drawn by the HUD pass) */
        n += quad_put(o + n, q->x, q->y, q->x + q->w, q->y + q->h, (float)q->u / BAR_ATLAS_W, (float)q->v / BAR_ATLAS_H,
                      (float)(q->u + q->uw) / BAR_ATLAS_W, (float)(q->v + q->vh) / BAR_ATLAS_H, c);
    }
    bflush(o, (u32)n * sizeof(QuadVert));
    quad_state(o);
    g_under_bound = 1;
    if (nb) {
        C3D_TexBind(0, &g_bgs[slot].tex);
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
        C3D_DrawArrays(GPU_TRIANGLES, 0, nb);
        g_bgs[slot].used = g_bg_pass;
    }
    if (frog) {
        frog_draw();
        if (n > nb) quad_state(o); /* the bar after him: the quads' buffer and stage again */
    }
    if (n > nb) {
        C3D_TexBind(0, &g_bar_tex);
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_ONE,
                       GPU_ONE_MINUS_SRC_ALPHA);
        C3D_DrawArrays(GPU_TRIANGLES, nb, n - nb);
    }
}

/* Froggy: the CPU turns and lights his corners (froggy_transform) into the arena, the text program draws them
 * group by group: texture x colour x 2 (the colour is at half strength), the depth test GREATER (the target's depth
 * cleared to 0; citro3d's depth map gives -z/w), the opaque groups writing the depth, then the blended ones (alpha
 * test, no depth writes). Leaves the depth test and the alpha test off, texture stage 0 plain. */
static void frog_draw(void) {
    u64 t0 = svcGetSystemTick();
    f32 cx, cy, sz;
    froggy_place(pvr_c3d_hud_on_bottom(), &cx, &cy, &sz);
    u32 n = froggy_transform(g_frog, froggy_angle(osGetTime()), cx, cy, sz, g_frog_vbo);
    bflush(g_frog_vbo, n * (u32)sizeof(FrogVert));
    C3D_BindProgram(&g_ui_prog);
    g_frog_drawn = 1;
    C3D_AttrInfo *ai = C3D_GetAttrInfo();
    AttrInfo_Init(ai);
    AttrInfo_AddLoader(ai, 0, GPU_FLOAT, 4); /* v0: clip position */
    AttrInfo_AddLoader(ai, 1, GPU_FLOAT, 2); /* v1: uv */
    AttrInfo_AddLoader(ai, 2, GPU_FLOAT, 4); /* v2: colour */
    C3D_BufInfo *bi = C3D_GetBufInfo();
    BufInfo_Init(bi);
    BufInfo_Add(bi, g_frog_vbo, sizeof(FrogVert), 3, 0x210);
    C3D_TexEnvInit(C3D_GetTexEnv(1));
    C3D_TexEnvInit(C3D_GetTexEnv(2));
    C3D_FogGasMode(GPU_NO_FOG, GPU_PLAIN_DENSITY, false);
    for (u32 gi = 0; gi < g_frog->ngroups; gi++) {
        const FrogGroup *g = &g_frog->g[gi];
        if ((u32)g->first + g->count > n) break;
        C3D_TexEnv *env = C3D_GetTexEnv(0);
        C3D_TexEnvInit(env);
        if (g->tex >= 0 && g->tex < g_frog_ntex) {
            C3D_Tex *t = &g_frog_tex[g->tex];
            C3D_TexSetWrap(t, g->clamp_u ? GPU_CLAMP_TO_EDGE : g->flip_u ? GPU_MIRRORED_REPEAT : GPU_REPEAT,
                           g->clamp_v ? GPU_CLAMP_TO_EDGE : g->flip_v ? GPU_MIRRORED_REPEAT : GPU_REPEAT);
            C3D_TexBind(0, t);
            C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
            C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
        } else { /* untextured: the colour alone */
            C3D_TexEnvSrc(env, C3D_Both, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
            C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);
        }
        C3D_TexEnvScale(env, C3D_RGB, GPU_TEVSCALE_2);
        if (g->alpha) {
            C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_COLOR);
            C3D_AlphaTest(true, GPU_GREATER, FROG_ALPHA_REF);
            C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_ONE,
                           GPU_ONE_MINUS_SRC_ALPHA);
        } else {
            C3D_DepthTest(true, GPU_GREATER, GPU_WRITE_ALL);
            C3D_AlphaTest(false, GPU_ALWAYS, 0);
            C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
        }
        C3D_DrawArrays(GPU_TRIANGLES, g->first, g->count);
    }
    C3D_TexEnvInit(C3D_GetTexEnv(0)); /* no doubling for what follows */
    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    g_frog_ticks += svcGetSystemTick() - t0;
}

/* ---- system-font UI ------------------------------------------------------------------------ */

typedef struct TextVert {
    float pos[3]; /* clip space; w = 1 (the PICA's default for a missing component) */
    float uv[2];
} TextVert;
typedef struct UiRect { float x0, y0, x1, y1; u32 c0, c1; } UiRect;
typedef struct UiGlyph { float x0, y0, x1, y1, s0, t0, s1, t1; u16 sheet, col; } UiGlyph;
#define UI_NCOL 16
#define UI_FALLBACK_SHEET 0xFFFFu /* the 8x8 console font texture (g_font) */
typedef struct UiList {
    UiRect *r;
    UiGlyph *g;
    int nr, ng, rcap, gcap, ncol, overflow;
    u32 col[UI_NCOL];
    u32 hash;
} UiList;

#define UI_MENU_GLYPHS 640
#define UI_MENU_RECTS 48
#define UI_BADGE_GLYPHS BADGE_GLYPHS /* both lines of the status line (badge_fit.h) */
#define UI_BADGE_RECTS 2
#define UI_CAP_GLYPHS (6 * CAP_MAX) /* the caption in the system font (its stand-in), with the shadow copies */

static int g_ui_ok, g_sf_ok, g_ui_nsheets;
static CFNT_s *g_sf;
static TGLP_s *g_sf_tglp;
static C3D_Tex *g_ui_sheets; /* wrappers of the font's sheets (no copy) */
static float g_sf_base, g_sf_line;
static UiList g_ui_build, g_ui_shown, g_ui_badge, g_ui_cap;
static TextVert *g_ui_tv;  /* linear: menu glyphs, then the badge's */
static QuadVert *g_ui_qv;  /* linear: menu rectangles, then the badge's */
static u8 *g_ui_done;      /* scratch: glyphs already emitted */
static char g_badge_text[BADGE_TEXT_MAX];
static u32 g_badge_col;
static int g_badge_in_dark; /* drawn over the game's fades: to be read while the rest of this screen is dark */

static void ink_init(void);

static int ui_list_alloc(UiList *l, int gcap, int rcap) {
    memset(l, 0, sizeof *l);
    l->g = (UiGlyph *)malloc((size_t)gcap * sizeof(UiGlyph));
    l->r = (UiRect *)malloc((size_t)rcap * sizeof(UiRect));
    l->gcap = gcap;
    l->rcap = rcap;
    return l->g && l->r;
}

static void ui_list_free(UiList *l) {
    free(l->g);
    free(l->r);
    memset(l, 0, sizeof *l);
}

static void ui_list_clear(UiList *l) { l->nr = l->ng = l->ncol = l->overflow = 0; }

static u32 fnv(u32 h, const void *p, u32 n) {
    const u8 *b = (const u8 *)p;
    for (u32 i = 0; i < n; i++) h = (h ^ b[i]) * 16777619u;
    return h;
}

static u32 ui_list_hash(const UiList *l) {
    u32 h = 2166136261u;
    h = fnv(h, l->r, (u32)l->nr * sizeof(UiRect));
    h = fnv(h, l->g, (u32)l->ng * sizeof(UiGlyph));
    h = fnv(h, l->col, (u32)l->ncol * sizeof(u32));
    return fnv(h, &l->nr, sizeof l->nr) ^ (u32)l->ng;
}

int bottom_ui_init(void) {
    if (g_ui_ok) return 1;
    if (!g_ok) return 0;
    Result rc = fontEnsureMapped();
    if (R_SUCCEEDED(rc) && (g_sf = fontGetSystemFont()) != NULL && (g_sf_tglp = fontGetGlyphInfo(g_sf)) != NULL &&
        g_sf_tglp->nSheets > 0) {
        g_ui_nsheets = g_sf_tglp->nSheets;
        g_ui_sheets = (C3D_Tex *)calloc((size_t)g_ui_nsheets, sizeof(C3D_Tex));
        if (g_ui_sheets) {
            for (int i = 0; i < g_ui_nsheets; i++) { /* citro2d's C2Di_TextEnsureLoad */
                C3D_Tex *t = &g_ui_sheets[i];
                t->data = fontGetGlyphSheetTex(g_sf, i);
                t->fmt = (GPU_TEXCOLOR)g_sf_tglp->sheetFmt;
                t->size = g_sf_tglp->sheetSize;
                t->width = g_sf_tglp->sheetWidth;
                t->height = g_sf_tglp->sheetHeight;
                t->param = GPU_TEXTURE_MAG_FILTER(GPU_LINEAR) | GPU_TEXTURE_MIN_FILTER(GPU_LINEAR) |
                           GPU_TEXTURE_WRAP_S(GPU_CLAMP_TO_BORDER) | GPU_TEXTURE_WRAP_T(GPU_CLAMP_TO_BORDER);
                t->border = 0;
                t->lodParam = 0;
            }
            g_sf_base = g_sf_tglp->baselinePos;
            g_sf_line = fontGetInfo(g_sf)->lineFeed;
            g_sf_ok = 1;
            ink_init(); /* letter spacing: a loose font advances by ink width (below) */
        }
    }
    if (!g_sf_ok) { /* the console font stands in (8x8, baseline at row 7) */
        g_sf_base = 7.0f;
        g_sf_line = 10.0f;
    }
    int ok = ui_list_alloc(&g_ui_build, UI_MENU_GLYPHS, UI_MENU_RECTS) &&
             ui_list_alloc(&g_ui_shown, UI_MENU_GLYPHS, UI_MENU_RECTS) &&
             ui_list_alloc(&g_ui_badge, UI_BADGE_GLYPHS, UI_BADGE_RECTS) && ui_list_alloc(&g_ui_cap, UI_CAP_GLYPHS, 1);
    g_ui_done = (u8 *)malloc(UI_MENU_GLYPHS);
    g_ui_tv = (TextVert *)linearAlloc((UI_MENU_GLYPHS + UI_BADGE_GLYPHS + UI_CAP_GLYPHS) * 6 * sizeof(TextVert));
    g_ui_qv = (QuadVert *)linearAlloc((UI_MENU_RECTS + UI_BADGE_RECTS) * 6 * sizeof(QuadVert));
    hwlog_printf("bottom: system font %s (rc %08lX sheets %d %ux%u fmt %u cell %ux%u baseline %u linefeed %u) ui buffers %s"
                 " (%lu KB linear)\n",
                 g_sf_ok ? "mapped" : "UNAVAILABLE: console font instead", (unsigned long)rc, g_ui_nsheets,
                 g_sf_ok ? g_sf_tglp->sheetWidth : 0, g_sf_ok ? g_sf_tglp->sheetHeight : 0,
                 g_sf_ok ? g_sf_tglp->sheetFmt : 0, g_sf_ok ? g_sf_tglp->cellWidth : 0,
                 g_sf_ok ? g_sf_tglp->cellHeight : 0, g_sf_ok ? g_sf_tglp->baselinePos : 0, (unsigned)g_sf_line,
                 ok && g_ui_done && g_ui_tv && g_ui_qv ? "ok" : "FAILED",
                 (unsigned long)(((UI_MENU_GLYPHS + UI_BADGE_GLYPHS + UI_CAP_GLYPHS) * 6 * sizeof(TextVert) +
                                  (UI_MENU_RECTS + UI_BADGE_RECTS) * 6 * sizeof(QuadVert)) >> 10));
    if (!ok || !g_ui_done || !g_ui_tv || !g_ui_qv) {
        ui_list_free(&g_ui_build);
        ui_list_free(&g_ui_shown);
        ui_list_free(&g_ui_badge);
        ui_list_free(&g_ui_cap);
        free(g_ui_done);
        g_ui_done = NULL;
        if (g_ui_tv) linearFree(g_ui_tv);
        if (g_ui_qv) linearFree(g_ui_qv);
        g_ui_tv = NULL;
        g_ui_qv = NULL;
        return 0;
    }
    g_ui_ok = 1;
    return 1;
}

static void ui_exit(void) {
    if (!g_ui_ok) return;
    ui_list_free(&g_ui_build);
    ui_list_free(&g_ui_shown);
    ui_list_free(&g_ui_badge);
    ui_list_free(&g_ui_cap);
    free(g_ui_done);
    free(g_ui_sheets);
    linearFree(g_ui_tv);
    linearFree(g_ui_qv);
    g_ui_done = NULL;
    g_ui_sheets = NULL;
    g_ui_tv = NULL;
    g_ui_qv = NULL;
    g_ui_ok = g_sf_ok = g_ui_show = 0;
}

int bottom_ui_ok(void) { return g_ui_ok; }
int bottom_ui_system_font(void) { return g_sf_ok; }

/* One code point from UTF-8 (1-3 byte forms; anything else is one byte). */
static u32 utf8_next(const char **ps) {
    const u8 *s = (const u8 *)*ps;
    u32 c = s[0];
    if (c >= 0xE0 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80) {
        *ps += 3;
        return ((c & 0x0F) << 12) | ((u32)(s[1] & 0x3F) << 6) | (s[2] & 0x3F);
    }
    if (c >= 0xC0 && (s[1] & 0xC0) == 0x80) {
        *ps += 2;
        return ((c & 0x1F) << 6) | (s[1] & 0x3F);
    }
    *ps += 1;
    return c;
}

int bottom_ui_has_glyph(u32 cp) {
    if (!g_sf_ok) return cp >= 32 && cp < 128;
    return fontGlyphIndexFromCodePoint(g_sf, cp) != fontGetInfo(g_sf)->alterCharIndex;
}

/* The console font's pixel size for a system-font scale: whole pixels only. */
static float fallback_px(float scale) { return scale >= 0.8f ? 2.0f : 1.0f; }

/* ---- letter spacing ----
 * Azahar without a dumped system archive draws its open-source replacement of the shared font,
 * whose advances leave 4-5 px between the inks of most letters at scale 1 ('S' charWidth 17 for
 * 11 px of ink, 'o' 16 for 11, 'n' 15 for 11): the menu's words read "S o n i c". The advance
 * formula is citro2d's (charWidth x scale); the font is loose. So at bottom_ui_init each printable
 * ASCII glyph's ink columns are measured in its A4 sheet cell (as fontCalcGlyphPos places the
 * cell; pvr_c3d.c's tiling), and when the font's mean (charWidth - ink width) over letters and
 * digits is above UI_LOOSE_PX, those glyphs advance by their ink width plus UI_INK_GAP (times the
 * scale) and are drawn with the ink at the pen. A tight font (the real system font, presumably)
 * keeps its own advances. The space and every other code point keep charWidth. */
#define UI_INK_GAP 2.0f
#define UI_LOOSE_PX 3.0f
#define UI_INK_FIRST 0x21
#define UI_INK_LAST 0x7E
static u8 g_ink_l[UI_INK_LAST - UI_INK_FIRST + 1], g_ink_w[UI_INK_LAST - UI_INK_FIRST + 1]; /* w 0: none */
static int g_ink_on;

/* Ink columns of glyph gi (relative to the glyph image's left edge): 1 if any ink. */
static int glyph_ink(int gi, int *l, int *w) {
    const TGLP_s *t = g_sf_tglp;
    charWidthInfo_s *cw = fontGetCharWidthInfo(g_sf, gi);
    if (!cw || !t || t->sheetFmt != GPU_A4 || !t->nRows || !t->nLines || (t->sheetWidth & 7) || (t->sheetHeight & 7))
        return 0;
    int per = t->nRows * t->nLines, sheet = gi / per, k = gi % per;
    if (sheet >= t->nSheets) return 0;
    const u8 *p = (const u8 *)fontGetGlyphSheetTex(g_sf, sheet);
    u32 x0 = (u32)(k % t->nRows) * (t->cellWidth + 1u) + 1u, y0 = (u32)(k / t->nRows) * (t->cellHeight + 1u) + 2u;
    int lo = -1, hi = -1;
    for (u32 x = 0; x < cw->glyphWidth; x++)
        for (u32 y = 0; y < t->cellHeight; y++) {
            u32 X = x0 + x, Y = y0 + y;
            if (X >= t->sheetWidth || Y >= t->sheetHeight) continue;
            u32 pix = ui_tile_offset(X, Y, t->sheetWidth, t->sheetHeight);
            if (((p[pix >> 1] >> ((pix & 1) * 4)) & 15) >= 3) { /* A4: the even texel in the low nibble */
                if (lo < 0) lo = (int)x;
                hi = (int)x;
                break;
            }
        }
    if (lo < 0) return 0;
    *l = lo;
    *w = hi - lo + 1;
    return 1;
}

static void ink_init(void) {
    int n = 0;
    float sum = 0.0f;
    for (u32 c = UI_INK_FIRST; c <= UI_INK_LAST; c++) {
        int gi = fontGlyphIndexFromCodePoint(g_sf, c), l = 0, w = 0;
        charWidthInfo_s *cw = fontGetCharWidthInfo(g_sf, gi);
        if (gi == fontGetInfo(g_sf)->alterCharIndex || !cw || !glyph_ink(gi, &l, &w) || w > 255) continue;
        g_ink_l[c - UI_INK_FIRST] = (u8)l;
        g_ink_w[c - UI_INK_FIRST] = (u8)w;
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) {
            sum += (float)cw->charWidth - (float)w;
            n++;
        }
    }
    float mean = n ? sum / (float)n : 0.0f;
    g_ink_on = n >= 50 && mean > UI_LOOSE_PX;
    int gs = fontGlyphIndexFromCodePoint(g_sf, 'S');
    charWidthInfo_s *ws = fontGetCharWidthInfo(g_sf, gs);
    hwlog_printf("bottom: letter spacing %s (mean charWidth - ink %.2f px over %d letters and digits; 'S' left %d"
                 " glyph %u char %u ink %u+%u)\n", g_ink_on ? "ink + 2 px (a loose font, e.g. Azahar's replacement)"
                 : "the font's own advances", (double)mean, n, ws ? (int)ws->left : 0,
                 ws ? (unsigned)ws->glyphWidth : 0u, ws ? (unsigned)ws->charWidth : 0u,
                 (unsigned)g_ink_l['S' - UI_INK_FIRST], (unsigned)g_ink_w['S' - UI_INK_FIRST]);
}

/* Ink spacing for this code point: its ink's left column (in font pixels), else -1. */
static int ink_left(u32 cp) {
    if (!g_ink_on || cp < UI_INK_FIRST || cp > UI_INK_LAST || !g_ink_w[cp - UI_INK_FIRST]) return -1;
    return g_ink_l[cp - UI_INK_FIRST];
}

static float glyph_advance(u32 cp, float scale) {
    if (!g_sf_ok) return 8.0f * fallback_px(scale);
    if (ink_left(cp) >= 0) return ((float)g_ink_w[cp - UI_INK_FIRST] + UI_INK_GAP) * scale;
    charWidthInfo_s *w = fontGetCharWidthInfo(g_sf, fontGlyphIndexFromCodePoint(g_sf, cp));
    return w ? w->charWidth * scale : 0.0f;
}

float bottom_ui_measure(const char *s, float scale) {
    float w = 0.0f;
    while (s && *s) w += glyph_advance(utf8_next(&s), scale);
    return w;
}

float bottom_ui_cap_height(float scale) {
    return g_sf_ok ? g_sf_base * 0.72f * scale : 7.0f * fallback_px(scale);
}

float bottom_ui_line_height(float scale) { return g_sf_ok ? g_sf_line * scale : 10.0f * fallback_px(scale); }

static int ui_col(UiList *l, u32 rgba) {
    for (int i = 0; i < l->ncol; i++)
        if (l->col[i] == rgba) return i;
    if (l->ncol == UI_NCOL) return 0;
    l->col[l->ncol] = rgba;
    return l->ncol++;
}

static float list_text(UiList *l, float x, float y, const char *s, float scale, u32 rgba, int align) {
    if (!s) return 0.0f;
    float w = bottom_ui_measure(s, scale);
    if (align == 1) x -= w * 0.5f;
    else if (align == 2) x -= w;
    x = floorf(x + 0.5f);
    int col = ui_col(l, rgba);
    if (!g_sf_ok) { /* console font: cells of 8x8 font pixels, baseline at row 7 */
        float px = fallback_px(scale), top = floorf(y - 7.0f * px + 0.5f);
        while (*s) {
            u32 c = utf8_next(&s);
            if (c > 32 && c < 256 && l->ng < l->gcap) {
                UiGlyph *g = &l->g[l->ng++];
                g->x0 = x;
                g->y0 = top;
                g->x1 = x + 8.0f * px;
                g->y1 = top + 8.0f * px;
                g->s0 = (float)(c & 15) / 16.0f; /* as ui_quads */
                g->t0 = (float)(c >> 4) / 16.0f;
                g->s1 = g->s0 + 1.0f / 16.0f;
                g->t1 = g->t0 + 1.0f / 16.0f;
                g->sheet = UI_FALLBACK_SHEET;
                g->col = (u16)col;
            } else if (c > 32) l->overflow = 1;
            x += 8.0f * px;
        }
        return w;
    }
    float top = floorf(y - g_sf_base * scale + 0.5f);
    while (*s) {
        u32 c = utf8_next(&s);
        int gi = fontGlyphIndexFromCodePoint(g_sf, c);
        fontGlyphPos_s gp;
        fontCalcGlyphPos(&gp, g_sf, gi, GLYPH_POS_CALC_VTXCOORD, scale, scale);
        int il = ink_left(c);
        /* ink spacing: the glyph's ink starts at the pen (vtxcoord.left is its left bearing) */
        float dx = il >= 0 ? -gp.vtxcoord.left - (float)il * scale : 0.0f;
        if (c != ' ' && gp.width > 0.0f) {
            if (l->ng < l->gcap) {
                UiGlyph *g = &l->g[l->ng++];
                g->x0 = x + dx + gp.vtxcoord.left;
                g->y0 = top + gp.vtxcoord.top;
                g->x1 = x + dx + gp.vtxcoord.right;
                g->y1 = top + gp.vtxcoord.bottom;
                g->s0 = gp.texcoord.left; /* the screen's top edge gets texcoord.top, as citro2d's C2D_DrawText */
                g->t0 = gp.texcoord.top;
                g->s1 = gp.texcoord.right;
                g->t1 = gp.texcoord.bottom;
                g->sheet = (u16)gp.sheetIndex;
                g->col = (u16)col;
            } else l->overflow = 1;
        }
        x += il >= 0 ? glyph_advance(c, scale) : gp.xAdvance;
    }
    return w;
}

static void list_rect(UiList *l, float x0, float y0, float x1, float y1, u32 c0, u32 c1) {
    if (l->nr >= l->rcap) { l->overflow = 1; return; }
    UiRect *r = &l->r[l->nr++];
    r->x0 = x0;
    r->y0 = y0;
    r->x1 = x1;
    r->y1 = y1;
    r->c0 = c0;
    r->c1 = c1;
}

void bottom_ui_begin(void) {
    if (g_ui_ok) ui_list_clear(&g_ui_build);
}
void bottom_ui_rect(float x0, float y0, float x1, float y1, u32 top, u32 bottom) {
    if (g_ui_ok) list_rect(&g_ui_build, x0, y0, x1, y1, top, bottom);
}
float bottom_ui_text(float x, float y, const char *s, float scale, u32 rgba, int align) {
    return g_ui_ok ? list_text(&g_ui_build, x, y, s, scale, rgba, align) : 0.0f;
}
int bottom_ui_end(void) {
    if (!g_ui_ok) return 0;
    UiList *b = &g_ui_build, *s = &g_ui_shown;
    b->hash = ui_list_hash(b);
    if (b->hash != s->hash || b->ng != s->ng || b->nr != s->nr) {
        memcpy(s->g, b->g, (size_t)b->ng * sizeof(UiGlyph));
        memcpy(s->r, b->r, (size_t)b->nr * sizeof(UiRect));
        memcpy(s->col, b->col, sizeof s->col);
        s->ng = b->ng;
        s->nr = b->nr;
        s->ncol = b->ncol;
        s->hash = b->hash;
        s->overflow = b->overflow;
        if (g_ui_show) g_dirty = 1;
    }
    return !b->overflow;
}

void bottom_ui_show(int on) {
    on = on && g_ui_ok;
    if (on == g_ui_show) return;
    g_ui_show = on;
    g_dirty = 1; /* the menu, or the HUD again */
}

/* Bottom-screen shots (hardware test, config shot_bottom; main.c): the bottom
 * target's last picture as a 320x240 BMP, read back with a display transfer
 * into linear memory. Outside a frame only (citro3d waits for its queue
 * first). The buffers are allocated at the first shot: test runs only. */
const u8 *bottom_ui_capture(u32 *size) {
    static u8 *lin, *bmp;
    const u32 w = 320, h = 240, img = w * h * 3;
    if (!g_bt) return NULL;
    if (!lin) lin = (u8 *)linearAlloc(240 * 320 * 3);
    if (!bmp) bmp = (u8 *)malloc(54 + img);
    if (!lin || !bmp) return NULL;
    C3D_SyncDisplayTransfer((u32 *)g_bt->frameBuf.colorBuf, GX_BUFFER_DIM(240, 320), (u32 *)lin, GX_BUFFER_DIM(240, 320),
                            DISPLAY_TRANSFER_FLAGS);
    GSPGPU_InvalidateDataCache(lin, 240 * 320 * 3);
    const u8 *pic = lin;
    if (g_bt_ahead) { /* the target holds a picture drawn before its turn: the screen's own buffer (as in bottom_fb_clear) */
        gfxSetDoubleBuffering(GFX_BOTTOM, false);
        pic = gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);
        gfxSetDoubleBuffering(GFX_BOTTOM, true);
        GSPGPU_InvalidateDataCache(pic, 240 * 320 * 3);
    }
    memset(bmp, 0, 54);
    bmp[0] = 'B'; bmp[1] = 'M';
#define P32(o, v) (bmp[o] = (u8)(v), bmp[(o) + 1] = (u8)((v) >> 8), bmp[(o) + 2] = (u8)((v) >> 16), bmp[(o) + 3] = (u8)((v) >> 24))
    P32(2, 54 + img); P32(10, 54); P32(14, 40); P32(18, w); P32(22, h);
    bmp[26] = 1; bmp[28] = 24; P32(34, img); P32(38, 2835); P32(42, 2835);
#undef P32
    /* as the screen's framebuffer: column by column, bottom to top, B,G,R */
    u8 *d = bmp + 54;
    for (u32 r = 0; r < h; r++)
        for (u32 x = 0; x < w; x++, d += 3) {
            const u8 *s = pic + (x * 240 + r) * 3;
            d[0] = s[0]; d[1] = s[1]; d[2] = s[2];
        }
    *size = 54 + img;
    return bmp;
}

/* badge_split's width: the first n bytes of s at the scale *ctx, by the real font */
static float badge_width_ui(const char *s, int n, void *ctx) {
    char b[BADGE_TEXT_MAX];
    snprintf(b, sizeof b, "%.*s", n, s);
    return bottom_ui_measure(b, *(const float *)ctx);
}

void bottom_ui_badge(const char *s, u32 rgba, int in_dark) {
    if (!g_ui_ok) return;
    if (!s) s = "";
    g_badge_in_dark = in_dark; /* goes with the text: the same line has the same answer */
    if (strcmp(s, g_badge_text) || rgba != g_badge_col) {
        snprintf(g_badge_text, sizeof g_badge_text, "%s", s);
        g_badge_col = rgba;
        ui_list_clear(&g_ui_badge);
        if (s[0]) { /* a pill right-aligned above the fps line: one line, or two (badge_fit.h: every sentence whole) */
            const float h1 = 18.0f, pitch = 14.0f, pad = 7.0f;
            float sc = 0.55f, x1 = 320.0f - UI_MARGIN, y1 = 240.0f - UI_MARGIN - 8.0f * UI_SCALE - 4.0f;
            const float room = 320.0f - 2.0f * UI_MARGIN - 2.0f * pad; /* never wider than the screen */
            char ln[2][BADGE_TEXT_MAX];
            int nl = 1, k = badge_split(s, room, badge_width_ui, &sc);
            if (k >= 0) { /* two lines at the same size, broken at the space that leaves the longer one narrowest */
                snprintf(ln[0], sizeof ln[0], "%.*s", k, s);
                snprintf(ln[1], sizeof ln[1], "%s", s + k + 1);
                nl = 2;
            } else snprintf(ln[0], sizeof ln[0], "%s", s);
            float w = 0.0f;
            for (int i = 0; i < nl; i++) {
                float wi = bottom_ui_measure(ln[i], sc);
                if (wi > w) w = wi;
            }
            if (w > room) { /* the last resort: still wider than the screen (no space to break at, or a long half) */
                static int said;
                if (!said++) hwlog_printf("bottom: the status line \"%s\" is wider than the bottom screen in %d line%s: drawn smaller\n",
                                          s, nl, nl > 1 ? "s" : "");
                sc *= room / w;
                w = room;
            }
            const float h = h1 + (float)(nl - 1) * pitch;
            float x0 = x1 - w - 2.0f * pad, y0 = y1 - h;
            list_rect(&g_ui_badge, x0, y0, x1, y1, 0x101828E0u, 0x0A101CE0u);
            list_rect(&g_ui_badge, x0, y0, x0 + 3.0f, y1, rgba | 0xFFu, rgba | 0xFFu);
            for (int i = 0; i < nl; i++)
                list_text(&g_ui_badge, x0 + pad + 1.0f, y0 + h1 * 0.5f + (float)i * pitch + bottom_ui_cap_height(sc) * 0.5f,
                          ln[i], sc, rgba, 0);
            if (g_ui_badge.overflow) hwlog_printf("bottom: the status line \"%s\" lost glyphs (list full)\n", s);
        }
        g_dirty = 1;
        g_line_now = 1;
    }
}

static inline void tv_put(TextVert *o, float sx, float sy, float u, float v) {
    o->pos[0] = 1.0f - sy / 120.0f; /* as ui_put: the 240x320 target shows the screen rotated */
    o->pos[1] = 1.0f - sx / 160.0f;
    o->pos[2] = -0.5f;
    o->uv[0] = u;
    o->uv[1] = v;
}

static void rgba_f(u32 c, float *f) {
    f[0] = (float)(c >> 24) / 255.0f;
    f[1] = (float)((c >> 16) & 255) / 255.0f;
    f[2] = (float)((c >> 8) & 255) / 255.0f;
    f[3] = (float)(c & 255) / 255.0f;
}

/* Rectangles (one draw), then the glyphs in groups of one colour and one
 * sheet. tv/qv: this list's part of the vertex buffers. */
static void ui_list_draw(const UiList *l, TextVert *tv, QuadVert *qv) {
    if (l->nr) {
        static const u8 kx[6] = {0, 1, 0, 0, 1, 1}, ky[6] = {0, 0, 1, 1, 0, 1};
        for (int i = 0; i < l->nr; i++) {
            const UiRect *r = &l->r[i];
            float c0[4], c1[4];
            rgba_f(r->c0, c0);
            rgba_f(r->c1, c1);
            for (int k = 0; k < 6; k++) {
                QuadVert *o = &qv[i * 6 + k];
                float sx = kx[k] ? r->x1 : r->x0, sy = ky[k] ? r->y1 : r->y0;
                o->pos[0] = 1.0f - sy / 120.0f;
                o->pos[1] = 1.0f - sx / 160.0f;
                o->pos[2] = -0.5f;
                o->pos[3] = 1.0f;
                o->uv[0] = o->uv[1] = 0.0f;
                memcpy(o->col, ky[k] ? c1 : c0, sizeof o->col);
            }
        }
        c3d_flush(qv, (u32)l->nr * 6 * sizeof(QuadVert));
        C3D_BindProgram(&g_ui_prog);
        C3D_AttrInfo *ai = C3D_GetAttrInfo();
        AttrInfo_Init(ai);
        AttrInfo_AddLoader(ai, 0, GPU_FLOAT, 4);
        AttrInfo_AddLoader(ai, 1, GPU_FLOAT, 2);
        AttrInfo_AddLoader(ai, 2, GPU_FLOAT, 4);
        C3D_BufInfo *bi = C3D_GetBufInfo();
        BufInfo_Init(bi);
        BufInfo_Add(bi, qv, sizeof(QuadVert), 3, 0x210);
        C3D_TexEnv *env = C3D_GetTexEnv(0); /* the vertex colour alone */
        C3D_TexEnvInit(env);
        C3D_TexEnvSrc(env, C3D_Both, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
        C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);
        C3D_TexEnvInit(C3D_GetTexEnv(1));
        C3D_TexEnvInit(C3D_GetTexEnv(2));
        C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
        C3D_AlphaTest(false, GPU_ALWAYS, 0);
        C3D_FogGasMode(GPU_NO_FOG, GPU_PLAIN_DENSITY, false);
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_ONE, GPU_ONE_MINUS_SRC_ALPHA);
        C3D_DrawArrays(GPU_TRIANGLES, 0, l->nr * 6);
    }
    if (!l->ng) return;
    C3D_BindProgram(&g_ui_prog);
    C3D_AttrInfo *ai = C3D_GetAttrInfo();
    AttrInfo_Init(ai);
    AttrInfo_AddLoader(ai, 0, GPU_FLOAT, 3); /* v0: clip position (w = 1) */
    AttrInfo_AddLoader(ai, 1, GPU_FLOAT, 2); /* v1: uv */
    AttrInfo_AddFixed(ai, 2);                /* v2: colour, per group */
    C3D_BufInfo *bi = C3D_GetBufInfo();
    BufInfo_Init(bi);
    BufInfo_Add(bi, tv, sizeof(TextVert), 2, 0x10);
    C3D_TexEnv *env = C3D_GetTexEnv(0); /* citro2d's text mode: colour from the vertex, alpha = glyph x vertex */
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_RGB, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
    C3D_TexEnvFunc(env, C3D_RGB, GPU_REPLACE);
    C3D_TexEnvSrc(env, C3D_Alpha, GPU_TEXTURE0, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
    C3D_TexEnvFunc(env, C3D_Alpha, GPU_MODULATE);
    C3D_TexEnvInit(C3D_GetTexEnv(1));
    C3D_TexEnvInit(C3D_GetTexEnv(2));
    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    C3D_FogGasMode(GPU_NO_FOG, GPU_PLAIN_DENSITY, false);
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_ONE, GPU_ONE_MINUS_SRC_ALPHA);
    memset(g_ui_done, 0, (size_t)l->ng);
    int nv = 0;
    for (int i = 0; i < l->ng; i++) {
        if (g_ui_done[i]) continue;
        u16 sheet = l->g[i].sheet, col = l->g[i].col;
        int start = nv;
        for (int j = i; j < l->ng; j++) {
            const UiGlyph *g = &l->g[j];
            if (g_ui_done[j] || g->sheet != sheet || g->col != col) continue;
            g_ui_done[j] = 1;
            TextVert *o = tv + nv;
            tv_put(&o[0], g->x0, g->y0, g->s0, g->t0);
            tv_put(&o[1], g->x1, g->y0, g->s1, g->t0);
            tv_put(&o[2], g->x0, g->y1, g->s0, g->t1);
            tv_put(&o[3], g->x0, g->y1, g->s0, g->t1);
            tv_put(&o[4], g->x1, g->y0, g->s1, g->t0);
            tv_put(&o[5], g->x1, g->y1, g->s1, g->t1);
            nv += 6;
        }
        if (sheet == UI_FALLBACK_SHEET) {
            if (!g_font_ok) continue;
            C3D_TexBind(0, &g_font);
        } else if (sheet < g_ui_nsheets) C3D_TexBind(0, &g_ui_sheets[sheet]);
        else continue;
        float c[4];
        rgba_f(l->col[col], c);
        C3D_FixedAttribSet(2, c[0], c[1], c[2], c[3]);
        C3D_DrawArrays(GPU_TRIANGLES, start, nv - start);
    }
    c3d_flush(tv, (u32)nv * sizeof(TextVert)); /* before C3D_FrameEnd submits the list */
}

/* ---- place name caption ---- */

/* The game's font into its texture (once); else the system font stands in. */
static void cap_font_init(void) {
    u8 *a8 = (u8 *)malloc(CAP_ATLAS_W * CAP_ATLAS_H);
    int ok = a8 && bottom_font_build(a8);
    if (ok && (g_cap_tex_ok = C3D_TexInit(&g_cap_tex, CAP_ATLAS_W, CAP_ATLAS_H, GPU_A8)) != 0) {
        u8 *dst = (u8 *)g_cap_tex.data;
        for (u32 y = 0; y < CAP_ATLAS_H; y++)
            for (u32 x = 0; x < CAP_ATLAS_W; x++) dst[ui_tile_offset(x, y, CAP_ATLAS_W, CAP_ATLAS_H)] = a8[y * CAP_ATLAS_W + x];
        c3d_flush_tex(&g_cap_tex);
        C3D_TexSetFilter(&g_cap_tex, GPU_LINEAR, GPU_LINEAR);
        C3D_TexSetWrap(&g_cap_tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    }
    free(a8);
    g_cap_font = ok && g_cap_tex_ok ? 1 : -1;
    if (g_cap_font < 0) bottom_ui_init(); /* the stand-in (the play app, with its Menu, has it already) */
    hwlog_printf("bottom: place names in %s\n", g_cap_font > 0 ? "the game's subtitle font"
                 : !ok ? (g_sf_ok ? "the 3DS system font (the game's font table did not match)" : "no font (none available)")
                 : "the 3DS system font (no texture memory for the game's font)");
}

/* After the HUD: the caption with its soft shadow, raised a line if the fps text reaches it. */
static void caption_draw(void) {
    if (!g_cap_on || !g_cap_name || g_bg_wait) return;
    float fps_x = text_x(); /* 320 with the counter hidden and no warning: no room to make */
    if (g_cap_font < 0) { /* the system font */
        if (!g_ui_ok || !g_sf_ok) return;
        float sc = 0.6f, y = 233.0f, cw = bottom_ui_measure(g_cap_name, sc);
        if (CAP_X + cw > 320.0f - CAP_X) sc *= (320.0f - 2.0f * CAP_X) / cw; /* the guard: inside the screen */
        if (CAP_X + bottom_ui_measure(g_cap_name, sc) + 6.0f > fps_x) y -= 18.0f;
        ui_list_clear(&g_ui_cap);
        for (int k = 0; k < 5; k++)
            list_text(&g_ui_cap, CAP_X + k_cap_shadow[k].dx, y + k_cap_shadow[k].dy, g_cap_name, sc, k_cap_shadow[k].a,
                      0);
        list_text(&g_ui_cap, CAP_X, y, g_cap_name, sc, 0xFFFFFFFFu, 0);
        ui_list_draw(&g_ui_cap, g_ui_tv + (UI_MENU_GLYPHS + UI_BADGE_GLYPHS) * 6, g_ui_qv);
        return;
    }
    CapGlyph g[CAP_MAX];
    u32 n = bottom_caption_glyphs(g_cap_name, fps_x, g);
    if (!n) return;
    UiVert *o = g_cap_vbo;
    int nv = 0;
    for (int pass = 0; pass < 6; pass++) {
        float dx = pass < 5 ? (float)k_cap_shadow[pass].dx : 0.0f, dy = pass < 5 ? (float)k_cap_shadow[pass].dy : 0.0f;
        for (u32 i = 0; i < n; i++) {
            float x0 = g[i].x0 + dx, y0 = g[i].y0 + dy, x1 = g[i].x1 + dx, y1 = g[i].y1 + dy;
            float u0 = (float)g[i].u / CAP_ATLAS_W, u1 = (float)(g[i].u + 24) / CAP_ATLAS_W;
            float v0 = (float)g[i].v / CAP_ATLAS_H, v1 = (float)(g[i].v + 24) / CAP_ATLAS_H;
            ui_put(&o[nv++], x0, y0, u0, v0);
            ui_put(&o[nv++], x1, y0, u1, v0);
            ui_put(&o[nv++], x0, y1, u0, v1);
            ui_put(&o[nv++], x0, y1, u0, v1);
            ui_put(&o[nv++], x1, y0, u1, v0);
            ui_put(&o[nv++], x1, y1, u1, v1);
        }
    }
    bflush(o, (u32)nv * sizeof(UiVert));
    C3D_BindProgram(&g_ui_prog);
    C3D_AttrInfo *ai = C3D_GetAttrInfo();
    AttrInfo_Init(ai);
    AttrInfo_AddLoader(ai, 0, GPU_FLOAT, 4); /* v0: clip position */
    AttrInfo_AddLoader(ai, 1, GPU_FLOAT, 2); /* v1: uv */
    AttrInfo_AddFixed(ai, 2);                /* v2: colour, per pass */
    C3D_BufInfo *bi = C3D_GetBufInfo();
    BufInfo_Init(bi);
    BufInfo_Add(bi, o, sizeof(UiVert), 2, 0x10);
    C3D_TexEnv *env = C3D_GetTexEnv(0); /* colour from the pass, alpha = glyph x pass alpha */
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_RGB, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
    C3D_TexEnvFunc(env, C3D_RGB, GPU_REPLACE);
    C3D_TexEnvSrc(env, C3D_Alpha, GPU_TEXTURE0, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
    C3D_TexEnvFunc(env, C3D_Alpha, GPU_MODULATE);
    C3D_TexEnvInit(C3D_GetTexEnv(1));
    C3D_TexEnvInit(C3D_GetTexEnv(2));
    C3D_TexBind(0, &g_cap_tex);
    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    C3D_FogGasMode(GPU_NO_FOG, GPU_PLAIN_DENSITY, false);
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_ONE, GPU_ONE_MINUS_SRC_ALPHA);
    for (int pass = 0; pass < 6; pass++) {
        float c = pass < 5 ? 0.0f : 1.0f, a = pass < 5 ? (float)k_cap_shadow[pass].a / 255.0f : 1.0f;
        C3D_FixedAttribSet(2, c, c, c, a);
        C3D_DrawArrays(GPU_TRIANGLES, pass * (int)n * 6, (int)n * 6);
    }
}

static void badge_draw(void) {
    if (g_ui_ok && g_ui_badge.nr) ui_list_draw(&g_ui_badge, g_ui_tv + UI_MENU_GLYPHS * 6, g_ui_qv + UI_MENU_RECTS * 6);
}

static int g_over_todo, g_over_dark; /* this pass still has to draw them; it shows nothing of a place */
void bottom_c3d_over(void) {
    if (!g_over_todo) return;
    g_over_todo = 0;
    if (!g_over_dark) caption_draw();
    if (!g_badge_in_dark) badge_draw();
    text_draw();
}

void bottom_c3d_draw(void (*hud_cb)(void), int hud, int dark) {
    /* with Froggy shown: the depth for him, and on Sand Hill his tone instead of black (the picture is not wanted
     * there; with Pictures Off black); on Big's stages black under the picture, as without him */
    dark = dark && !g_ui_show;
    g_unshown = g_bt_ahead = 0;
    if (g_frog_live && !dark)
        C3D_RenderTargetClear(g_bt, C3D_CLEAR_ALL,
                              g_frog_scene == FROG_SAND_HILL && g_cfg.bottom_bg > 0 ? (FROG_BG_RGB << 8) | 0xFFu
                                                                                    : BOTTOM_CLEAR, 0);
    else C3D_RenderTargetClear(g_bt, C3D_CLEAR_COLOR, BOTTOM_CLEAR, 0);
    g_frog_drawn = 0;
    C3D_FrameDrawOn(g_bt);
    C3D_SetScissor(GPU_SCISSOR_DISABLE, 0, 0, 0, 0); /* FrameDrawOn keeps the top pass's scissor */
    g_bg_pass++;
    if (g_ui_show) { /* the menu over the scene's picture: no HUD, no progress bar, no fps */
        u32 bar_n = g_bar_n;
        g_bar_n = 0;
        under_draw(bg_service(), 0);
        g_bar_n = bar_n;
        ui_list_draw(&g_ui_shown, g_ui_tv, g_ui_qv);
        g_had_hud = 1; /* the HUD's frame afterwards redraws everything */
        g_keys_valid = 0;
        g_pics = 0;
        g_dirty = 0;
        g_wait = 0;
        g_line_now = 0;
        bflush_commit();
        return;
    }
    const int slot = bg_service(); /* also in the dark: the new place's picture is fetched meanwhile */
    if (!dark) {
        if (g_frog_scene == FROG_SAND_HILL) frog_draw(); /* over the tone, under the bar and the HUD */
        under_draw(slot, g_frog_scene == FROG_BIG_STAGE); /* Big's stages: over the picture, under the bar */
    } else g_under_bound = 0;
    g_over_todo = 1;
    g_over_dark = dark;
    if (hud_cb) hud_cb();
    bottom_c3d_over(); /* unless hud_cb did, under a fade */
    if (g_badge_in_dark) badge_draw();
    g_had_hud = hud && hud_cb;
    g_drawn_key = g_had_hud ? g_cur_key : 0;
    g_drawn_key_tex = g_had_hud ? g_cur_key_tex : 0;
    g_keys_valid = 1;
    g_pics = 0;
    g_dirty = 0;
    g_wait = 0;
    g_line_now = 0;
    bflush_commit(); /* the pass's vertex buffers, in one call, before the caller's C3D_FrameEnd */
}

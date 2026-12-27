/* Bottom screen as a citro3d render target: the scene's background picture
 * and the stage progress bar (core/game/bottom_info.h; config bottom_bg,
 * bottom_dim, bottom_progress), the game's HUD (drawn by pvr_c3d.c through a
 * callback, which can add a label: the boss name) and a line of text, the
 * fps (bottom_c3d.c). */
#pragma once

#include <3ds/types.h>

int bottom_c3d_init(void);          /* after C3D_Init and hw_config_load; the target is not linked to the screen yet */
void bottom_c3d_exit(void);
/* Link the target to GFX_BOTTOM (switches the screen to BGR8, double-
 * buffered; the caller has muted the console). 0 if init failed: nothing
 * was touched. Outside a frame. */
int bottom_c3d_take_screen(void);
/* Unlink it again (waits for the GPU) and clear both bottom framebuffers to
 * black, e.g. to give the screen back to the console at the end of a
 * hardware-test run. Outside a frame. */
void bottom_c3d_release_screen(void);
int bottom_c3d_live(void);
/* Why bottom frames were drawn (dirty / a real HUD change / textures only) and top frames that skipped it. */
extern u32 g_bot_why_dirty, g_bot_why_key, g_bot_why_tex, g_bot_skip;
/* Froggy on Sand Hill and Big's stages (core/game/froggy.h): bottom frames drawn because he turns, and the CPU time of
 * his part of the bottom passes (svcGetSystemTick ticks; part of the screen: line's botms). */
extern u32 g_bot_why_frog;
extern u64 g_frog_ticks;
void bottom_c3d_invalidate(void);   /* redraw at the next present (mode change, skipped pass) */
/* A picture drawn before its turn (pvr_c3d.c "drawn early, shown in turn"). bottom_c3d_hold, before the C3D_FrameEnd of its
 * frame: the pass of this frame is not to be copied to the screen by it; the target, for its copy later (NULL: this frame
 * had no pass). bottom_c3d_hold_end: that copy is made (shown), or the picture is given up and the screen is redrawn. */
struct C3D_RenderTarget_tag *bottom_c3d_hold(void);
void bottom_c3d_hold_end(int shown);
/* 1: the screen must have a frame of its own at the next present (the Menu, a status line), so no picture takes the pass
 * with it before its turn. */
int bottom_c3d_wants_now(void);
void bottom_c3d_set_text(const char *s); /* the line at the bottom right; redrawn if it changed */
/* Once per present, between emulated frames: which picture the scene wants
 * (a load starts in the next bottom pass), the progress tracker; marks the
 * bottom screen for a redraw when either changes or a load ended. Reads main
 * RAM only. */
void bottom_c3d_frame(void);

/* The Menu's Settings rows (the play app only; main thread, the game paused). Each setter writes the player's
 * choice into g_cfg and marks the screen for a redraw; Off always works. *_can_on: On can work now (what it needs
 * was made at boot); else it waits for the next start. */
/* pictures: everything shows now: the bottom renderer is up, and the player has no .bg files or their loader thread
 * started at boot (0: the game's menu picture still comes at once, the player's own pictures at the next start) */
int bottom_c3d_bg_can_on(void);
void bottom_c3d_set_bg(int on);
void bottom_c3d_set_dim(int pct);      /* pictures' brightness, 10 to 100 percent */
int bottom_c3d_progress_on(void);      /* the bar's tracker runs: only then is stage_progress() of now, and its icon wanted */
int bottom_c3d_progress_can_on(void);  /* progress bar: its atlas was made at boot (bottom_progress=1) */
void bottom_c3d_set_progress(int on);
int bottom_c3d_names_can_on(void);     /* place names: the caption buffer was reserved at boot (bottom_names=1) */
void bottom_c3d_set_names(int on);
/* The fps text (config bottom_fps): shown or hidden at once, in every build. Hidden, a save warning before it
 * ("NO SAVE", "SAVE ERR") still shows, at the same place. */
void bottom_c3d_set_fps(int on);

/* Is the bottom screen drawn in this present? top = a top frame is drawn,
 * hud = the HUD source has batches; key / key_tex = hashes of what the HUD pass would draw: all of it / the
 * textures and UVs alone (pvr_c3d.c hud_collect; 0, 0 without a HUD). The rule is in bottom_c3d.c's top comment
 * (config bottom_redraw). Without a top frame, a pending update waits a few presents for one, so the emulation
 * thread never waits for the GPU for the fps text alone. Call it once per present. */
int bottom_c3d_wants_frame(int top, int hud, u32 key, u32 key_tex);
/* The game's own menu picture goes on the bottom screen too (pvr_c3d.c copies its tiles into the HUD pass): the
 * screen is live, config bottom_bg (the Pictures row) is on, and no default.bg of the player's takes its place.
 * Emulation thread (the renderer asks at each render). */
int bottom_c3d_game_bg(void);
/* Between C3D_FrameBegin and C3D_FrameEnd: clear, the picture and the bar,
 * hud_cb() (NULL = no HUD), then what bottom_c3d_over draws. dark: the game
 * shows nothing of a place (it went black, and no picture of it came since:
 * a movie), so neither the picture, the bar, Froggy nor the name. Leaves its
 * own program and attribute layout bound: the caller binds its own again. */
void bottom_c3d_draw(void (*hud_cb)(void), int hud, int dark);
/* From inside hud_cb: the place's name, the status line and the fps text now,
 * so that what hud_cb draws after it (the game's fades) covers them too. Once
 * a pass: bottom_c3d_draw calls it itself after hud_cb. Binds its own
 * program, layout and state. */
void bottom_c3d_over(void);
/* From inside hud_cb: 1 if this pass bound the text program and its layout
 * for the picture or the bar (hud_cb binds its own before drawing). */
int bottom_c3d_under_drawn(void);
/* Command-buffer words the next bottom pass needs beyond the fixed reserve (Froggy's draws while he is shown). */
u32 bottom_c3d_extra_words(void);
/* From inside hud_cb only: one line of text (at most 24 characters) in the
 * fps text's style (libctru's 8x8 font, white, 1-pixel black shadow) with its
 * top left at bottom-screen pixel (x, y), glyph pixels of `scale` screen
 * pixels. Binds the text program, layout and state: hud_cb binds its own
 * again before drawing more. */
void bottom_c3d_label(const char *s, float x, float y, float scale);

/* ---- system-font UI (the play app's Menu and badge) ----------------------------
 * Coordinates are bottom-screen pixels (320x240, y down); colours 0xRRGGBBAA.
 * Main thread, outside a frame. Nothing is allocated before bottom_ui_init. */
int bottom_ui_init(void);           /* after bottom_c3d_init: maps the system font, ~95 KB of linear memory */
int bottom_ui_ok(void);
int bottom_ui_system_font(void);    /* 0: the 8x8 console font stands in */
/* A new picture: rectangles (vertical gradient top -> bottom colour) and
 * text, then bottom_ui_end, which marks the screen for a redraw only if the
 * picture changed (so it can be rebuilt every vblank). Returns 0 if the
 * picture did not fit its buffers (the rest was dropped). */
void bottom_ui_begin(void);
void bottom_ui_rect(float x0, float y0, float x1, float y1, u32 top, u32 bottom);
/* UTF-8 text with its baseline at y; align 0 left (x = start), 1 centred, 2 right (x = end); returns the width. */
float bottom_ui_text(float x, float y, const char *utf8, float scale, u32 rgba, int align);
int bottom_ui_end(void);
float bottom_ui_measure(const char *utf8, float scale);
float bottom_ui_cap_height(float scale);  /* height of capitals above the baseline */
float bottom_ui_line_height(float scale);
int bottom_ui_has_glyph(u32 codepoint);   /* the system font has it (else its replacement glyph shows) */
/* 1: the picture replaces the HUD, the progress bar and the fps text, over the
 * scene's background picture; drawn at once, without a top frame. 0: the HUD again. */
void bottom_ui_show(int on);
/* The bottom screen's last picture as a 320x240 BMP (test shots; outside a frame). NULL if unavailable. */
const u8 *bottom_ui_capture(u32 *size);
/* A short status text in a pill above the fps during play ("" removes it). */
void bottom_ui_badge(const char *utf8, u32 rgba, int in_dark); /* in_dark: also to be read while the rest is dark */

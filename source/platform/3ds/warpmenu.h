/* The play app's Menu on the bottom screen, in the 3DS system
 * font (warpmenu.c; hw.h PLAYWARP). */
#pragma once

#include "core/types.h"

enum { WM_RESUME = 0, WM_APT_EXIT = 2 };

typedef struct WarpMenuCtx {
    u32 frame; /* the boundary the game is paused at (dc_stats()->frames) */
    int update_page; /* 1: not the Menu, but the update check's page that was not ready at the start (update.h
                      * update_late_page), in the same pause */
} WarpMenuCtx;

/* After bottom_handover and bottom_ui_init: 1 if the menu can be shown (the
 * bottom-screen renderer and the font are ready); enables opening. */
int warpmenu_init(void);
/* Input phase of every main-loop iteration, before the input is mapped, with
 * the raw keys: 1 when the menu opens now. SELECT held alone (no other
 * button, no touch; the circle pad does not count) for WARPMENU_HOLD_MS
 * after a fresh press, or ZL and ZR held together with one of them just
 * pressed; never while START is held (START+SELECT is the emergency exit).
 * After a close both need a new press: SELECT a new press, ZL and ZR both
 * released first. */
#define WARPMENU_HOLD_MS 500
int warpmenu_wants_open(u32 held, u32 down, u64 now_ms);
/* The paused loop: no field runs and the frame number stands still (the
 * caller excludes the time and resets its per-second figures). Sound stops
 * with a fade at the start (and refills after the close, audio_ctl.c);
 * g_hw_menu keeps the watchdog quiet. Commands go to playwarp.c, logged
 * with ctx->frame. Returns WM_RESUME or WM_APT_EXIT. */
int warpmenu_run(const WarpMenuCtx *ctx);
/* The first-start question ("Help improve the game?", settings.h): once, after warpmenu_init and before the first
 * field. Asked only when settings_question_due() says so and the system font is up; its own paused
 * loop, like warpmenu_run's (the answer is saved to settings.txt and applies at the next start; the answering key
 * stays masked until released). A page whose keys never read released gives up after 10 s: nothing stored, asked
 * again at the next start. -1: not asked; else WM_RESUME, or WM_APT_EXIT when the app is closing (the caller then
 * takes its own exit path). Nothing in the hardware test or the benchmark builds. */
int warpmenu_question(u32 frame);
/* Stereo 3D's notice (a start armed for 3D whose guard stopped it): "3D is switched off", once, at the start after a 3D picture never finished (the
 * guard: pvr_c3d_stereo_notice_due). After warpmenu_question, before the first field; its own paused loop with the
 * same key rules, one row (OK). -1: not shown; else WM_RESUME or WM_APT_EXIT. Nothing in the hardware test (its log
 * says it: "s3d: ... guard"). */
int warpmenu_s3d_notice(u32 frame);
/* The longer list of what is new, for the update page's row that opens it: the row's name, the list's title, its notes. */
typedef struct WarpMenuNotes {
    const char *row, *title;
    const char *const *text;
    int n;
} WarpMenuNotes;
/* The update check's page "A new version is out" (update.c update_slot): its texts given, one row (ok_text) or two
 * (ok_text preselected, then ok2_text: Not now and Update now, step 2), the question's key rules (shown Q_SHOWN_MIN
 * vblanks before A counts, keys seen released first, HOME and the lid serviced, the watchdog beaten, a key held 10 s
 * gives up). notes (or NULL): one more row at the end, which opens the longer list; B goes back from there with nothing
 * chosen. *ok: 0 none, 1 the first row, 2 the second. -1: not shown (no Menu drawing); else WM_RESUME or
 * WM_APT_EXIT. Play apps only (SETTINGS_ON). */
int warpmenu_update_page(u32 frame, const char *title, const char *p1, const char *p2, const char *p3,
                         const char *ok_text, const char *ok2_text, const WarpMenuNotes *notes, int *ok);
/* The bullet the update page's points start with: the system font's U+2022, or "-" without it. */
const char *warpmenu_bullet(void);
/* Update now's page (update.c step 2): starts it (update_install_begin) and shows it to its end. in_menu: called from
 * the open Menu (its bottom screen and watchdog rules already hold). WM_RESUME after a failure or a stop; WM_APT_EXIT
 * after the install (A closes the game) or when the app closes (update_install_exit). Play apps only. */
int warpmenu_install_page(u32 frame, int in_menu);
/* After a close, for the game's input: every 3DS key held at the close stays
 * masked until it is released, the circle pad until it is back near the
 * centre. The masked values are what input: logs, so a replay sees exactly
 * what the game saw. */
u32 warpmenu_filter_keys(u32 held);
void warpmenu_filter_stick(int *jx, int *jy);
/* The status pill above the fps (playwarp.c's warp state); call once per field. */
void warpmenu_badge(u32 frame);
/* The play app's stop page: the game's CPU ran outside main RAM for a field (core sh4.h cpu_lost_field), so no field
 * runs again. "The game has stopped", that the save file is as it was at the last save, START or HOME to close.
 * Returns when START is pressed (WM_RESUME: the caller ends the run) or the app closes (WM_APT_EXIT). */
int warpmenu_stopped(void);

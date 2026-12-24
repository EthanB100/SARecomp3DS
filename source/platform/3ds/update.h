/* The play app's update check (update.c; what the player is told about it: README, "Privacy").
 *
 * At each start a detached worker thread on core 2 asks the project's GitHub repository for one small signed file
 * (update_source.h, update_core.h) and publishes what it found; it never logs, draws, writes a file or touches
 * anything the game reads. The main thread only reads that result with one atomic load: at the slot before the first
 * field (update_slot), and once a field until it is seen (update_late_due, update_poll). It never calls a network
 * function (soc, ssl, ac, curl, Mbed TLS), never joins the worker and never waits for it, on any path. A worker still
 * running at the exit ends with the process: the apps' own __libctru_exit (hwsys.c) leaves the heaps, which hold the
 * worker's stack and memory, mapped until the kernel ends the process, instead of freeing them under the running
 * worker.
 *
 * Only in the play apps (SETTINGS_ON, hw.h): the hardware tests, the benchmark builds and the replays have none of it,
 * and their ELFs carry no network code (tools/packaging/build_cia.sh checks). */
#pragma once

#include "hw.h"

#if SETTINGS_ON
#include <stddef.h>

#include "update_dl.h"

/* main.c, right after aptHook: starts the worker when Check for updates is On and this build has an address and a key
 * (update_source.h); its soc buffer (256 KiB) is taken here. Never blocks. */
void update_start(void);

/* main.c, after the first-start question and the 3D notice, before the first field, on every start. ui: the Menu can
 * draw a page (its bottom screen is up); question_shown, notice3d_shown: either was shown at this start (then no page:
 * one page before play at most). Reads the worker's result once (no wait), logs it, shows the page "A new version is
 * out" when the rule says so, and writes update.txt if it changed. Returns WM_APT_EXIT (warpmenu.h) when the app was
 * closed on the page, else 0. */
int update_slot(int ui, int question_shown, int notice3d_shown, u32 frame);

/* The slot often comes a moment before the answer. Then the page still comes at this start, as long as nothing is being
 * played (config update_late).
 * update_late_due: main.c, once a field before update_poll, never in a replay; at: where the start stands (upd_place).
 * One load when there is nothing to do, one atomic load more while an answer may come. 1: the page is due now.
 * update_late_page: then, once, with the game paused as for the Menu (warpmenu.h WarpMenuCtx update_page): shows it, logs
 * it and writes update.txt if it changed. WM_APT_EXIT when the app was closed on it, else 0. */
int update_late_due(UpdPlace at);
int update_late_page(u32 frame);

/* main.c, once a field: one atomic load until a result that came after the slot is seen (unless its page may still come);
 * then it is logged, kept, and a newer version not announced yet gets the status line's note (warpmenu_badge). */
void update_poll(u32 frame);

/* A pause (the Menu opens, the HOME suspend or sleep in apt_cb, the normal exit): update.txt is written if an answer
 * that came after the slot, or Update now, changed it. Main thread only. */
void update_pause(void);

/* The note's text while it is due ("Version 0.5.1 is out: see the Menu"), else NULL. Once a session, 6 s of wall
 * time from the first field the status line could show it (warpmenu_badge calls update_note_shown then). */
const char *update_note_due(void);
void update_note_shown(void);

/* The Menu's first page: the reminder line while a newer version is known. 0: none. Like update_last_check, it first
 * takes a result that came while the Menu was open (logged, kept; no note). */
int update_menu_line(char *out, size_t cap);

/* 0: this build has no address or no key (update_source.h): the Settings row is greyed, its help says so. */
int update_in_build(void);

/* The Settings row "Check for updates": its help, and the "Last check" line for this start's result (shown below the
 * help on a line of its own). Each returns the length, -1 (out empty) if it does not fit. */
int update_help_text(char *out, size_t cap);
int update_last_check(char *out, size_t cap);
/* The "Last check" line as it would read for another result (an UpdResult), with the widest version and error code it
 * can name: for measuring the Settings help band, changes nothing. */
int update_last_check_as(int result, char *out, size_t cap);

/* ---- Check now (Settings > Game): the start's check once more, on request ----
 * update_check_now_ready: 1 when a check can start now (this build checks, the slot has run, neither a check nor
 * Update now is running). update_check_now: starts it on the worker (the main thread never waits); 1 = started.
 * update_checking: 1 while a check's worker runs. update_check_now_text: the row's help (on: Check for updates is
 * On now; result -1 for the present state, else that UpdResult's line or UPD_R_COUNT for "Checking...", for
 * measuring); update_check_now_row: the row's name; update_checking_word: its value while it runs. */
int update_check_now_ready(void);
int update_check_now(void);
int update_checking(void);
int update_check_now_text(int on, int result, char *out, size_t cap);
int update_check_now_row(char *out, size_t cap);
int update_checking_word(char *out, size_t cap);

/* ---- step 2: Update now (update.c's second half) ----
 * Offered only in a build with the install (./build.sh --release: SA_UPDATE_OFFICIAL; or a test build with
 * SA_UPDATE_TEST_INSTALL), running as the installed title of its flavour (not a .3dsx), when this start's own answer
 * named a newer version with its file (size, SHA-256, path), and while no step of it is running or done. */
int update_install_offered(void);
/* The Menu's row "Update to %v" (1 while offered) and the page it opens: title, the three paragraphs, the two rows. */
int update_install_row(char *out, size_t cap);
int update_install_ask(char *title, char *p1, char *p2, char *p3, char *no, char *yes, size_t cap);
/* The checks before (battery, free space), then the worker. Logs the start or the refusal; a refused check is a
 * failure state that update_install_view then shows. */
void update_install_begin(void);
/* Once a vblank from the page's loop: reads the worker's state, logs each change, holds HOME and sleep while the
 * system's installer writes (and gives them back after), fills the page. Returns the state (UpdInst). */
int update_install_view(UpdInstView *view);
/* The bar's bytes: done of total. */
void update_install_progress(uint64_t *done, uint64_t *total);
/* B on the page: the download or the check stops (the part stays). */
void update_install_stop(void);
/* 1 once the worker has ended (or never started). */
int update_install_ended(void);
/* The app closes (aptMainLoop false) while the page is up: the worker is told to stop; during the install it is waited
 * for (up to IX_EXIT_WAIT_MS), so that its import is cancelled, or a commit under way ends, before the process does. */
void update_install_exit(void);

#endif /* SETTINGS_ON */

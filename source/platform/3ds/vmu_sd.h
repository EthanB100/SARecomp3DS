#pragma once

#include "core/types.h"

/* The VMU's file on the SD card (vmu_sd.c). Nothing here depends on the
 * build switches: main.c, which holds it, says what kind of run this is. */

enum {
    VMU_SD_PLAY,   /* the player's card file, saved back */
    VMU_SD_BENCH,  /* benchmark build (SA_AUTOSTART, SA_STATELOG) without a replay: no VMU */
    VMU_SD_REPLAY, /* replay.txt: the VMU its "vmu:" line names, never written */
    VMU_SD_NOCARD, /* config card=0 (unattended test runs): no VMU, as VMU_SD_BENCH; vmu_a1.bin never touched */
};
typedef struct VmuSdBoot {
    int mode;      /* VMU_SD_* */
    int hwtest;    /* hardware test build: the boot image copy goes to the run folder */
    int rep_line;  /* replay.txt has a "vmu:" line: */
    int rep_kind;  /*   VMU_LOG_* */
    u32 rep_hash;
    int record;    /* the session log is a recording (config record): the play app copies the card's boot image
                      next to it as log_vmu.bin; the hardware test always copies it to its run folder */
} VmuSdBoot;

/* Before the first frame, after replay_load: plug the VMU and set its
 * image. Returns 1 when the player must be told before playing that this
 * session saves nothing (play mode, the card file cannot be used). */
int vmu_sd_boot(const VmuSdBoot *b);
/* Why (one line, for that message). */
const char *vmu_sd_reason(void);
/* Between frames: write a finished save (time goes to g_hw_excl). */
void vmu_sd_frame(u32 frame);
/* HOME, sleep, exit: write a finished pending save now (main thread only).
 * suspend: called from the APT hook on HOME/sleep, whose interval already
 * leaves the time out of the frame timing. exiting: the app is closing. */
void vmu_sd_flush(u32 frame, int suspend, int exiting);
/* The first warp of the play app (playwarp.c, at the boundary of its request):
 * the card file is closed for the session, so that warped play (out of the
 * story's order, with the character's upgrades) never reaches the player's
 * save. A finished save that is still pending (the player's, from before the
 * warp) is written first, and one the game is still writing at that moment is
 * written once it ends (at most 600 frames later, else it is logged as not
 * written); then the game's saves stay in the emulated card in
 * memory, where the game can load them, and are gone when the app closes.
 * Only in VMU_SD_PLAY; once per session. */
void vmu_sd_freeze(u32 frame);
/* 1 when the card file is never written this session: frozen at the first warp, card=0, the benchmark build, a
 * replay; 0 for the player's open file (also while it merely cannot be written now). The scene skip's rule
 * (core/game/sceneskip.h). */
int vmu_sd_closed(void);
/* 1 once vmu_sd_freeze closed the card file for the session (the stop page's wording). */
int vmu_sd_frozen(void);
/* The scene skip's guard (sceneskip_set_guard), between frames on the main thread: before the first skip of a session
 * on the player's own save, vmu_a1.bin is copied to vmu_a1_before_skip.bin (the copy of the session before kept as
 * vmu_a1_before_skip_old.bin; vmu_store.h vmu_store_copy has the rules). 1: the skip may be taken (copied now or
 * before, nothing to copy, or a temporary save); 0: the copy failed (logged), the skip is not taken. */
int vmu_sd_skip_copy(u32 frame);
/* A few characters for the bottom screen while saving has a problem
 * ("NO SAVE", "SAVE ERR"), else "". */
const char *vmu_sd_badge(void);

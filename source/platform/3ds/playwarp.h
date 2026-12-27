/* The Menu's session (playwarp.c): what main.c calls around the frame
 * loop in the play app (hw.h PLAYWARP), and the commands the Menu
 * (warpmenu.c) gives.
 *
 * Boundary N = after the N-th field ran (dc_stats()->frames == N), before
 * field N+1. At each boundary main.c calls data_boundary(N): the core's
 * warp_boundary, whose writes are each a logged "poke:". Menu commands come
 * in the next iteration's input phase, still with frame N, so the core first
 * acts on them at N+1. */
#pragma once

#include "core/hw/dc_hw.h"
#include "core/types.h"
/* the warp state machine and its target table */
#include "core/game/sawarp.h"
#include "core/game/warp.h"
#include "core/game/warp_targets.h"

/* per-field flag bits of the Menu (bench_frames.csv in a benchmark build; bits 16-23 are the render count) */
#define F_MENU (1u << 24) /* the field after a menu close */
#define F_POKE (1u << 25) /* this boundary wrote guest RAM */

/* After bottom_handover: starts the core's warp machine (warp_init with the
 * poke and log callbacks; no lives refill; the upgrades from the first warp
 * on, when the save file is closed for the session; the tails setting:
 * tails_follows 1 the game's behaviour, 0 Tails sent home at every level
 * start, warp.h warp_set_tails; the boss rings setting: boss_rings 0 the
 * game's behaviour, 1 the ring count 0 at a boss's start, warp.h
 * warp_set_boss_rings; a replay passes -1 for both: the machine keeps the
 * game's behaviour, the recording's poke: lines make its writes, and the log
 * says so instead of the two settings' lines). */
void data_session_start(int tails_follows, int boss_rings);
/* The hardware test (no Menu): the machine with the tails setting only (its test key tails_follows=0), so a
 * replay of a recording without the setting runs with it, for the console's A/B. Nothing else is set; the
 * recording's own poke: lines are applied before data_boundary, so a word already set is not written again. */
void data_tails_start(int tails_follows);
/* After the hash block: the warp machine's writes. */
void data_boundary(u32 fr);
/* F_POKE for this field's flag bits; cleared. */
u32 data_frame_flags(void);
/* Input phase of the iteration that runs field fr+1: neutral input while the
 * core asks for it (logged as input:). */
void data_input(u32 fr, DcInput *in);

/* ---- menu commands (all logged with the paused boundary's frame) ---- */
/* warp_arm_as's result: > 0 armed (req), <= 0 refused; as: the character played (-1: the game's own) */
int data_cmd_warp(u32 fr, int lv, int act, int as);
void data_cmd_cancel(u32 fr);
void data_cmd_lives(u32 fr, int on);
/* The Settings row "Tails follows Sonic" (live: the machine acts at the next level start; logged as
 * "warp: frame N tails follows on|off"). Nothing when the machine is not running or the value is unchanged. */
void data_cmd_tails(u32 fr, int follows);
/* The Settings row "Reset rings at bosses", the same way ("warp: frame N boss rings reset on|off"; the machine acts
 * at the next boss's level start). */
void data_cmd_boss_rings(u32 fr, int on);
void data_menu_closed(u32 fr);
/* The status pill's text for the current warp state ("" none) and its colour; a log that no longer
 * reaches the card ("LOG ERROR") comes first. */
const char *data_badge(u32 fr, u32 *rgba);

/* ---- for the menu ---- */
const char *data_char_name(int ch);          /* "Knuckles"; "?" for an unknown id */
const char *data_char_possessive(int ch);    /* "Amy's", "Knuckles'" */
/* the warp status after the last boundary or command */
const WarpStatus *data_status(void);

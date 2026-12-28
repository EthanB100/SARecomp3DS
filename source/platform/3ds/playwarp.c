/* The Menu's session (playwarp.h): the play app's Menu (hw.h PLAYWARP, warpmenu.c) on
 * the core's warp machine (source/core/game/warp.c).
 *
 * Determinism. The warp machine writes guest RAM only through sa_write() (sawarp.h: a direct main-RAM store
 * without the store-counter bump, then idle_skip_reset()), logs every write as a "poke:" line and every
 * decision as a "warp:" line through the log callback, and calls the poke callback just before each write.
 * Here the log callback puts the lines into log.txt verbatim, so a session with warps replays exactly on the
 * host runner (SA_REPLAY, warprun.c) and on the hardware test: a replay applies the poke lines verbatim
 * at the same boundary. Nothing here reads host time for an emulated decision.
 *
 * The session: the game's own character, or the menu's Character row's (a warp as another character waits for a story
 * start, where the machine writes it: warp_arm_as; no session character is set), the game's own lives
 * (the menu's Lives row turns the refill on), and the first warp's rule. At the boundary where the machine
 * first reports a request (WarpStatus.warped) the save file is closed for the session (vmu_sd_freeze: a save of
 * the player's still under way is let end, a pending one gets one write attempt, then the file is not written
 * again; the game goes on with the card
 * in memory). From the boundary after the file is closed (warp_set_file_open, told at each change before the
 * machine's boundary) the machine gives the character played its upgrades at every level start
 * (WARP_UPG_WARPED). Upgrades are story flags the game saves: none exists in RAM while the file can still be
 * written, so none can reach the player's file.
 *
 * The tails setting (Settings, Game, "Tails follows Sonic"; config tails_follows, Off by default in the play app):
 * the machine writes the game's "no follower now" word at every level start while Sonic plays (warp.h
 * warp_set_tails). The word is not part of the save, so the save file stays open for it.
 *
 * The boss rings setting (Settings, Game, "Reset rings at bosses"; config boss_rings, On by default in the play app):
 * the machine writes the ring count 0 at a boss's level start (warp.h warp_set_boss_rings), as the game does itself for an action
 * stage. The count in hand is not part of the save either. */
#include <3ds.h>

#include <stdio.h>
#include <string.h>

#include "core/hw/dc_hw.h"
#include "core/game/sawarp.h"
#include "core/sh4.h" /* g_cpu: where the SH-4 waits at the boundary (warp_set_cpu) */
#include "playwarp.h"
#include "hw.h"
#include "vmu_sd.h"

const char *data_char_name(int ch) {
    const char *n = warp_char_name(ch);
    return n ? n : "?";
}

const char *data_char_possessive(int ch) {
    static char b[2][24];
    static int k;
    const char *n = data_char_name(ch);
    size_t l = strlen(n);
    k ^= 1; /* two in one sentence */
    snprintf(b[k], sizeof b[k], "%s%s", n, l && n[l - 1] == 's' ? "'" : "'s");
    return b[k];
}

static int g_on;
static int g_file_open; /* what the machine was last told (warp_set_file_open; warp_init's default 0) */
static u32 g_flags;
static WarpStatus g_st;     /* after the last boundary or command */
static int g_st_ok;

/* ---- the callbacks ---------------------------------------------------------------------------- */

/* WarpPokeFn: just before each write of the machine (which logs the poke: line
 * and makes the write itself with sa_write). */
static void data_poke(u32 frame, u32 addr, int size, u32 val, u32 old, u32 req, const char *why) {
    (void)frame; (void)addr; (void)size; (void)val; (void)old; (void)req; (void)why;
    g_flags |= F_POKE;
}

/* WarpLogFn: the machine's warp: and poke: lines, verbatim. */
static void data_log(const char *line) {
    u32 n = (u32)strlen(line);
    char buf[352];
    if (n > sizeof buf - 2) n = sizeof buf - 2;
    memcpy(buf, line, n);
    buf[n++] = '\n';
    if (!hwlog_room(n + 64)) hwlog_flush(); /* a poke: line must not be dropped: a replay needs it */
    hwlog_write(buf, n);
}

/* ---- session ---------------------------------------------------------------------------------- */

static void refresh_status(void) {
    warp_status(&g_st);
    g_st_ok = 1;
}

void data_session_start(int tails_follows, int boss_rings) {
    g_on = 1;
    g_file_open = 0;
    warp_init(data_poke, data_log, 0);
    warp_set_extras(1);   /* the menu's "Outside the story" (Sonic's extra places the PC played); the story's own
                           * categories keep the combinations of the real game */
    warp_set_lives(0);    /* the game's own lives (menu: Lives) */
    warp_set_upgrades(WARP_UPG_WARPED); /* only after the first warp, when the save file is closed (below) */
    if (tails_follows >= 0) warp_set_tails(tails_follows); /* logged either way: a recording says which it had */
    else hwlog_printf("sys: tails follows: the recording's poke lines (replay)\n");
    if (boss_rings >= 0) warp_set_boss_rings(boss_rings); /* the same */
    else hwlog_printf("sys: boss rings: the recording's poke lines (replay)\n");
    refresh_status();
    g_crash_warp_set = 1;
    hwlog_flush();
}

void data_tails_start(int tails_follows) {
    g_on = 1;
    g_file_open = 0;
    warp_init(data_poke, data_log, 0);
    warp_set_tails(tails_follows);
    refresh_status();
    hwlog_flush();
}

void data_input(u32 fr, DcInput *in) {
    (void)fr;
    if (!g_on) return;
    if (g_st_ok && g_st.neutral) memset(in, 0, sizeof *in); /* no input while the level change begins */
    if (g_st_ok && g_st.drive_input) { /* a warp as another character on its way to the story start: the machine's
                                        * presses alone (logged by the machine, and as input: in a recording) */
        memset(in, 0, sizeof *in);
        in->buttons = (u16)g_st.pad;
    }
}

static void status_changes(u32 fr) {
    WarpStatus prev = g_st;
    refresh_status();
    const WarpStatus *s = &g_st;
    /* the boundary of the first request: the save file is closed for the session (vmu_sd.h; at once, or once a
     * save of the player's under way has ended); the upgrades wait for that close (data_boundary) */
    if (s->warped && !prev.warped) vmu_sd_freeze(fr);
    if (s->outcome_seq != prev.outcome_seq) { /* a request ended */
        switch (s->outcome) {
        case WARP_OUT_ARRIVED:
        case WARP_OUT_ARRIVED_OTHER:
        case WARP_OUT_REJECTED:
        case WARP_OUT_FAILED: hwlog_flush(); break; /* arrival, rejected and failed lines reach the card at once */
        default: break;
        }
    }
    if (s->hung && !prev.hung) hwlog_flush();
    g_crash_warp[0] = s->req;
    g_crash_warp[1] = (u32)s->state;
    g_crash_warp[2] = (u32)s->lv;
    g_crash_warp[3] = (u32)s->act;
    g_crash_warp[4] = (u32)s->outcome;
    g_crash_warp[5] = s->story_char < 0 ? 255u : (u32)s->story_char;
}

void data_boundary(u32 fr) {
    if (!g_on) return;
    u32 ph = g_hw_phase;
    g_hw_phase = PH_WARP;
    int open = !vmu_sd_closed(); /* the upgrades wait for the file's close (closed at the previous field's end) */
    if (open != g_file_open) {
        g_file_open = open;
        warp_set_file_open(open);
    }
    warp_set_cpu(g_cpu.pc, g_cpu.pr, g_cpu.r[15]); /* the game mode is written only between two game frames */
    warp_boundary(fr); /* the machine: its writes, each a poke: line */
    status_changes(fr);
    g_hw_phase = ph;
}

u32 data_frame_flags(void) {
    u32 f = g_flags;
    g_flags = 0;
    return f;
}

/* ---- menu commands (they never write guest RAM: the machine acts at the next boundary) ---------- */

int data_cmd_warp(u32 fr, int lv, int act, int as) {
    int r = warp_arm_as(fr, lv, act, as, WARP_VIA_MENU); /* logs "armed" or "refused" (" as C" with a character) */
    refresh_status();
    return r;
}

void data_cmd_cancel(u32 fr) {
    warp_cancel(fr);
    refresh_status();
}

void data_cmd_lives(u32 fr, int on) {
    (void)fr; /* the machine logs "warp: frame N lives refill on|off" with the paused boundary */
    warp_set_lives(on);
    refresh_status();
}

void data_cmd_tails(u32 fr, int follows) {
    (void)fr; /* the machine logs "warp: frame N tails follows on|off" with the paused boundary */
    if (!g_on || data_status()->tails_follows == (follows != 0)) return;
    warp_set_tails(follows);
    refresh_status();
}

void data_cmd_boss_rings(u32 fr, int on) {
    (void)fr; /* the machine logs "warp: frame N boss rings reset on|off" with the paused boundary */
    if (!g_on || data_status()->boss_rings == (on != 0)) return;
    warp_set_boss_rings(on);
    refresh_status();
}

void data_menu_closed(u32 fr) {
    (void)fr;
    if (g_on) refresh_status();
}

#define RESUMED_BADGE_FRAMES 600
#define DRIVE_FAILED_BADGE_FRAMES 600
/* emulated fields, so the wall time grows where the console is slow: 1.5 s at full speed, about 4 s at 21 work fps */
#define WAIT_TELL_FRAMES 90

/* the bottom screen's line for an armed warp that waits (WarpStatus.wait); NULL in free play (it goes within 30
 * boundaries there) */
static const char *wait_line(int w) {
    switch (w) {
    case WARP_WAIT_SAVE: return "Warp waits for the save to finish";
    case WARP_WAIT_MOVIE: return "Warp waits for the film to end";
    case WARP_WAIT_PAUSE: return "Warp goes when you unpause";
    case WARP_WAIT_DEATH: return "Warp waits for the restart";
    case WARP_WAIT_GAMEOVER: return "Warp waits for the Game Over to end";
    case WARP_WAIT_LOAD: return "Warp waits for the loading to finish";
    case WARP_WAIT_EVENT: return "Warp waits for the cutscene to end";
    case WARP_WAIT_RESULTS: return "Warp waits for the results to end";
    case WARP_WAIT_EXIT: return "Warp waits for the change of place";
    case WARP_WAIT_CONTROL: return "Warp goes when you can move again";
    case WARP_WAIT_MODE: case WARP_WAIT_START: return "Warp waits for the story to go on";
    default: return NULL;
    }
}

/* The loading notice: a warp on its way (armed, requested, or driving to a story start) and no picture from the game
 * for about a second (a level load, a save, the title's load: the fps count reads 0 there). Decided every field with
 * the field just run (its own pictures, dc_stats: the line is chosen before the field's present), so it goes down in
 * the field that draws. Once shown it stays until the game draws steadily again (a picture within half a second of the
 * one before) or the warp ends: a lone picture inside a long wait does not take it down. One rule for every phase. */
static int loading_notice(void) {
    static int on;
    const WarpStatus *st = data_status();
    const int pic = dc_stats()->renders != 0;
    if (st->state == WARP_IDLE || st->hung) on = 0;
    else if (!pic && g_nopic_ticks >= (u64)SYSCLOCK_ARM11) on = 1;
    else if (pic && g_nopic_ticks < (u64)SYSCLOCK_ARM11 / 2) on = 0;
    return on;
}

const char *data_badge(u32 fr, u32 *rgba) {
    *rgba = 0xFFFFFFFFu;
    if (!g_on) return "";
    const int loading = loading_notice(); /* (every field, whatever line wins below) */
    if (hwlog_write_failures() || g_log_drops) { /* the log no longer reaches the card in full */
        *rgba = 0xFF7A70FFu;
        return "LOG ERROR";
    }
    {   /* a save state was loaded (Azahar): the log goes on behind its resume: record (hwlog.c), shown for 10 s */
        u32 rf = 0;
        if (hwlog_resume_info(&rf) && fr >= rf && fr - rf < RESUMED_BADGE_FRAMES) {
            *rgba = 0x8FE3E3FFu;
            return "RESUMED";
        }
    }
    const WarpStatus *st = data_status();
    /* the loading notice (loading_notice): one word instead of the phase's line, so that the still screen does not
     * look like a hang; nothing outside a warp */
    if (loading) {
        *rgba = 0xFFC34DFFu;
        return "Loading...";
    }
    if (st->drive && !st->hung) { /* a warp as another character on its way to that story: one plain line */
        static char line[64];
        const char *n = data_char_name(st->as);
        if (st->drive == WARP_DRIVE_WAIT && st->routing)
            snprintf(line, sizeof line, "Warp as %s: to a Chao garden first", n);
        else if (st->drive == WARP_DRIVE_WAIT) snprintf(line, sizeof line, "Warp as %s at the next free play", n);
        else if (st->drive == WARP_DRIVE_TITLE)
            snprintf(line, sizeof line, "Warp as %s waits at the title (Menu)", n);
        else if (st->drive_free) snprintf(line, sizeof line, "Warp as %s: your buttons work, it goes on", n);
        else if (st->drive == WARP_DRIVE_START)
            snprintf(line, sizeof line, "Starting %s story", data_char_possessive(st->as));
        else snprintf(line, sizeof line, "Warp as %s: on the way to the story", n);
        *rgba = 0xFFC34DFFu;
        return line;
    }
    /* a warp as another character whose drive gave up (warp.c drive_bound): the buttons work again, say so */
    if (st->drive_failed && !st->hung && st->frame - st->outcome_frame < DRIVE_FAILED_BADGE_FRAMES) {
        *rgba = 0xFF7A70FFu;
        return "Warp stopped: your buttons work again";
    }
    /* an armed warp that has waited WAIT_TELL_FRAMES boundaries: what it waits for, in plain words, instead of the bare
     * WARP WAIT (a warp once waited "results" through minutes of play and the player saw only WARP WAIT) */
    if (st->state == WARP_ARMED && !st->hung && st->waited >= WAIT_TELL_FRAMES) {
        const char *w = wait_line(st->wait);
        if (w) {
            *rgba = 0xFFC34DFFu;
            return w;
        }
    }
    const char *b = warp_badge(); /* WARP WAIT, WARPING, WARP OK, WARP REJECTED/FAILED, GAME STUCK..., STORY RESTARTED */
    if (!b || !b[0]) return "";
    if (!strcmp(b, "WARP OK")) *rgba = 0x7CDB95FFu;
    else if (!strcmp(b, "WARP WAIT")) *rgba = 0xFFC34DFFu;
    else if (!strcmp(b, "WARPING")) *rgba = 0x8FB8FFFFu;
    else *rgba = 0xFF7A70FFu;
    return b;
}

const WarpStatus *data_status(void) {
    if (!g_st_ok) refresh_status();
    return &g_st;
}

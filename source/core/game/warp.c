/* The warp machine (warp.h). Built on the warp primitives of
 * sawarp.c (the game variables and sa_write) and the scene classifier
 * (scene.c, the results latch). Reads guest RAM and counts boundaries;
 * never host time, the RTC, the speed or the SD card.
 *
 * States: IDLE, ARMED (waiting for a safe moment), REQUESTED (the game's
 * level change is under way), back to IDLE with an outcome.
 *
 * ARMED to REQUESTED, at the first boundary where one holds:
 *   redirect  the game itself asks to leave (exit request 3, level state
 *             0xF, game mode 4/5, no VMS save, no movie): only the next level
 *             and act are written (the bot's most-used path, the safest);
 *   free      free play (game mode 4/5, level state 0xF, control and player
 *             1's controller on, no event, no exit request, no save, no
 *             movie, not in the results) for CALM_FRAMES boundaries in a
 *             row: next level, next act and exit request 3, the way
 *             SetNextLevelAndAct does;
 *   forced    no free play for FORCE_FRAMES boundaries, but the level runs
 *             (level state 0xF, no event, no exit request, no save, no
 *             movie, not in the results) and has for CALM_FRAMES boundaries
 *             in a row (not in a gap between two events): the same writes
 *             (Sky Chase, boss-free stretches with control off).
 *   A same-level warp (another act of the level the player is in) made
 *   directly skips the level load; only an adventure field's area changes
 *   that way, and only where a probe ran that step (warp_targets.h
 *   direct_from). Another section of a stage, a boss or a sub-game, and an
 *   unprobed area, go through a field first: Station Square area 1 (Mystic
 *   Ruins area 1 from Station Square), then the target from there with a
 *   level load, both logged (a stage's act change starts none of the
 *   section's own tasks: Twinkle Park 2 had no ground). With the upgrades assist's
 *   WARP_UPG_WARPED a probed same-level warp goes through the field too while
 *   an upgrade flag of the character is missing (it keeps the player object,
 *   so the flags would not reach the player).
 *
 * REQUESTED:
 *   neutral input from the request until the level state leaves 0xF (at
 *   most NEUTRAL_MAX fields; the platform applies it and logs it as input:);
 *   began     level state 9 or 0x11 seen, or the level or act changed in
 *             the level modes (a pause or a death on the request's field is
 *             not a change);
 *   lost      before began, the game no longer holds the request: the
 *             level state left free play for anything but the pause or the
 *             fade (a death, GAME OVER, a Quit, a restart), the exit request
 *             has not read 3 for LOST_FRAMES boundaries, or the game left the
 *             level modes: what is still ours is withdrawn and the same warp
 *             is armed again (request_lost has the rule);
 *   ended     after began, free play in a place that is neither the destination
 *             nor the one the request left, or any state after the destination
 *             was seen and left: the change is over elsewhere, failed at once;
 *             but a target whose own scene played and led the player on was
 *             reached (change_ended has the rule);
 *   the fade  in the fade of the level the request left, the next level and
 *             act are ours again if anything wrote over them (the load reads
 *             them at the fade's end);
 *   door      at the first boundary after began in the target, when it is a stage whose
 *             Quit returns to the previous level (warp_doors.h): the previous level and
 *             act are written as the stage's door for the character, each only when it
 *             differs (and entrance 0 where the character has no door record there);
 *             a request to a field writes entrance 0 with its other writes (only when
 *             it differs). Not for the warp bot's requests (door_step);
 *   place     a row that begins at a place inside an act: the character's own start
 *             of that act holds it from the request on until he has left the
 *             level (place_step);
 *   redirect  the game asks for another level on the way: the destination
 *             is written again;
 *   landed    after began, the destination runs (level state 0xF) or starts
 *             with a scene: only control is waited for, nothing of the machine's
 *             is left to do there. The scene skip takes the player's START from
 *             the scene's first boundary on (warp_busy 0), and in the target a new
 *             warp may be armed, which ends this one first (landed_step has the
 *             rule);
 *   arrived   began, level state 0xF in the target level (for a same-level
 *             target: in the target act), and control on or START_LATE
 *             boundaries there (long scenes, boss intros), or a new warp armed
 *             there; another act counts as arrived-other;
 *   rejected  not begun, level state 0xF, the request untouched (exit
 *             request 3 and the destination still in place) for
 *             REJECT_FRAMES boundaries: the old values are written back
 *             (withdrawn), so a stale request cannot fire later;
 *   failed    not arrived REQ_TIMEOUT boundaries after the request (not
 *             while stuck in a start or a load); withdrawn if not begun;
 *   Every end (finish) withdraws a request the game has not taken: nothing of
 *   the machine's is left where the game's next exit could read it;
 *   hung      level state 4 or 0x15/0x16 for HANG_FRAMES boundaries in game
 *             mode 4/5 (the badge says GAME STUCK; the Menu says how to quit);
 *   cancelled the game left the story (game mode 1, 8, 0xA, 0xB), an attract
 *             demo of the title screen runs (the demo flag, in game modes 4/5)
 *             or, while armed, by command. Nothing is written.
 * Demos are no story: no warp is armed and no assist writes there.
 *
 * Log lines (warp.h has the convention; N = boundary, K = request):
 *   commands (also fed to the machine again by the host's shadow check):
 *     warp: frame N req K char C chosen (applied at the story start)
 *     warp: frame N req K char C refused (why)
 *     warp: frame N req K armed level L act A char C at l,a mode M lstate S event E via V[ direct][ place][ as C]
 *       (L and A are the warp table's row; place: it begins at a place inside an act)
 *     warp: frame N req K refused level L act A via V[ direct] (why)
 *     warp: frame N req K cancelled by command | cancel ignored (why)
 *     warp: frame N lives refill on|off; extras on|off; upgrades on|off; upgrades after the first warp;
 *       bot mode on|off; follower on|off; tails follows on|off; boss rings reset on|off; end session
 *   boundary lines:
 *     warp: frame N req K char C applied at story start (was X)
 *     warp: frame N story start (character X)
 *     warp: frame N req K story restarted (character X, not written): end the session
 *     warp: frame N req K waiting <reason>        (once per change of reason)
 *     warp: frame N req K route via level L act A (why: another section of a stage: a level load starts it, or
 *       not probed (a field's area), or the upgrades need a level load, or
 *       "a Chao garden: the quit to the title starts there", a warp as another character from a stage)
 *     warp: frame N req K press START (pause) | UP (pause menu: Quit) | START (Quit) | START (story start: game
 *       mode M)   (a warp as another character, "the drive" below: the first field of each press)
 *     warp: frame N req K committed (the game took the Quit | the game left the story for the title): the warp goes
 *       on to the story start
 *     warp: frame N req K waiting (the title loads: the game is inside a frame)
 *     warp: frame N req K story start as C from the title (character X)   (then the pokes char_as, story_index and
 *       last_story where they differ, story_start)
 *     warp: frame N req K story begun (the story start taken | the player's own story start, game mode M)
 *     warp: frame N req K at the title (the title runs: no boundary between two frames of its load | the game sent
 *       the story start back to the title): the player's buttons until a story start as C
 *     warp: frame N req K buttons back to the player (T boundaries on the way to the title | before the story's
 *       first level, game mode M): the warp goes on
 *     warp: frame N req K cancelled (the story started as C)
 *     warp: frame N req K failed (the game did not pause | the pause menu did not answer | the game left the level
 *       while pausing | the game did not stay paused | the game did not take the Quit)
 *     warp: frame N req K request level L act A how free|forced|redirect|start
 *       (A is the act that is loaded; for a row that begins at a place inside an act the pokes start_x, start_y,
 *       start_z and start_ang come first, and back:start_x ... when he has left the level)
 *     warp: frame N req K level change began (level state S)
 *     warp: frame N req K redirect (the game asked for L,A) | (the game asked for L,A in the fade)
 *     warp: frame N req K the game took another exit first (why: level state S, exit request V, game mode M):
 *       withdrawn, the warp waits again
 *     warp: frame N req K route-arrived|arrived|arrived-other level L act A char C mode M after T[ ...]
 *       (" (no control yet)" when it arrived by START_LATE or by a new warp; then, as reached means played:)
 *     warp: frame N req K gameplay level L act A after T
 *     warp: frame N req K left level L act A without gameplay[ (another warp)]
 *     warp: frame N req K left level L act A without gameplay (its scene led on) now level l act a mode M lstate S
 *       (the end of a landed request: no arrived line before it)
 *     warp: frame N req K rejected (...): withdrawn
 *     warp: frame N req K failed (...) now level L act A mode M lstate S[: withdrawn]
 *     warp: frame N req K failed (the game took the player elsewhere | on from the destination) now level L act A
 *       mode M lstate S
 *     warp: frame N req K hung (level state S for 4800 frames) level L act A
 *     warp: frame N hang over (level state S)
 *     warp: frame N req K cancelled (left the story: mode M) | (story restarted)
 *       | (attract demo: mode M level L act A)
 *     warp: frame N upgrades applied char C (start|free|level, W writes)
 *       (start, free: WARP_UPG_ONCE, once; level: WARP_UPG_WARPED, at a level start that wrote any)
 *   poke: frame N wB AAAAAAAA VALUE old OLD req K why     (B = 8, 16, 32; why: next_level, next_act, exit_req and
 *       entrance at a request; prev_level, prev_act, entrance at its door, e.g.
 *       poke: frame N w16 8C7492F6 0021 old 001A req 2 prev_level; the follower setting's poke:
 *       poke: frame N w8 8C7998A8 01 old 00 req 0 follower:story_flag_48; the tails setting's:
 *       poke: frame N w32 8C78C18C 00000001 old 00000000 req 0 option:tails_home; the boss rings setting's:
 *       poke: frame N w16 8C752B24 0000 old 0030 req 0 option:boss_rings) */
#include "core/game/warp.h"
#include "core/game/warp_doors.h"
#include "core/game/warp_targets.h"
#include "core/game/warp_upgrades.h"
#include "core/game/sawarp.h"
#include "core/game/scene.h"
#include "core/game/sceneskip.h" /* the story movie (sceneskip_movie_on, SK_MV_STATE) */
#include "core/hw/dc_hw.h" /* DC_BTN_* (the drive's presses) */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CALM_FRAMES 30
#define FORCE_FRAMES 600
#define REJECT_FRAMES 600
#define REQ_TIMEOUT 4800
#define START_LATE 3600
#define HANG_FRAMES 4800
#define NEUTRAL_MAX 10
#define LIVES_MIN 4
#define BADGE_OK 180
#define BADGE_BAD 300
#define MAX_LEVEL 43
/* the drive of a warp as another character (drive_step): a press lasts PRESS_LEN fields; START every PAUSE_EVERY
 * boundaries until the game pauses; in the pause menu Up at MENU_UP, START at MENU_OK; at most DRIVE_TRIES of each;
 * at most DRIVE_ROUNDS returns from the pause to the wait for free play; a pause menu still up QUIT_AGAIN
 * boundaries after START on Quit: the menu again. Every phase in which the drive holds the player's input has a
 * bound of its own, in boundaries spent in the phase whatever the game does (drive_bound): the pause PAUSE_MAX, its
 * menu MENU_MAX, the quit to the title QUIT_MAX (a Chao garden's save takes 383), the story start START_MAX (one
 * boundary normally), the story's opening up to its first level start OPEN_MAX boundaries without a scene (an event
 * or a movie: Knuckles' opening movie takes 973; not counted there) and OPEN_ALL_MAX boundaries in all (five
 * minutes). Before the commit a bound ends the warp; after it, only the hold of the player's input */
#define PRESS_LEN 2
#define PAUSE_EVERY 60
#define MENU_UP 30
#define MENU_OK 50
#define DRIVE_TRIES 4
#define DRIVE_ROUNDS 4
#define PAUSE_MAX 600
#define MENU_MAX 600
#define QUIT_MAX 1200
#define START_MAX 600
#define OPEN_MAX 2400
#define OPEN_ALL_MAX 18000
#define QUIT_AGAIN 60

enum { HOW_FREE, HOW_FORCED, HOW_REDIRECT, HOW_START };
/* the upgrades assist in WARP_UPG_ONCE (once per session): before the first story start; waiting for the
 * first level start without a player; the fallback (a player existed first: at the first free play); done.
 * WARP_UPG_WARPED needs no state of its own: W.warped and the flag bytes themselves. */
enum { UPG_NONE, UPG_WAIT, UPG_FALLBACK, UPG_DONE };
static const char *const k_how[] = {"free", "forced", "redirect", "start"};

typedef struct Snap {
    SceneInfo si; /* mode, ls, lv, act, ev, ctrl, p1, vcb, vms, results, movie */
    u32 next_lv, next_act, ch, exitreq;
    s32 lives;
} Snap;

typedef struct Wrote { u32 addr; int size; u32 val, old; const char *why; } Wrote;

static struct {
    WarpPokeFn poke_cb;
    WarpLogFn log_cb;
    int on, dry, bot, lives, upgrades, extras, follower, ended;
    int no_tails;           /* the tails setting is off (warp_set_tails(0)): the word at every level start */
    int tails_wrote;        /* the word holds the 1 this machine wrote (cleared when it reads 0) */
    int boss_rings;         /* the boss rings setting is on (warp_set_boss_rings): the count to 0 at a boss's start */
    int ring_known;         /* boss_rings_step: a boundary outside a level start has been seen since it is on ... */
    u32 ring_before;        /* ... and the count there, the one the player brings */
    int ring_done;          /* this level start has been looked at (at its first boundary) */
    u32 frame, req_n, pokes;
    /* session character */
    int sess_char, char_state;
    u32 char_req, starts, prev_mode;
    int have_prev;
    /* the request */
    int state, via;
    u32 req;
    int lv, act;   /* the target: a row's act (warp_targets.h, WT_AGAIN) */
    const WarpPlace *place; /* the target begins at this place inside an act, NULL at the act's own start */
    struct {       /* the character's start in the game's table while it holds a place of ours (place_step) */
        u32 row;   /* its address, 0: none */
        int lv, going; /* its level; 1: the request that wrote it is still under way */
        u32 old[4], val[4]; /* x, y, z, the angle: the game's and ours */
    } pl;
    int dlv, dact; /* where the current leg goes (the field while routing) */
    int as;        /* the request's character (warp_arm_as), -1: the game's own */
    int as_start;  /* the armed warp waits for a story start, where the machine writes its character */
    int as_used;   /* a story start has been given a warp's character (the upgrades then follow the character played) */
    int drive;     /* while as_start: WARP_DRIVE_* (drive_step: the machine takes the game to that story start) */
    u32 dr_n;      /* boundaries in the drive's phase (its presses' timing) */
    int dr_ph;     /* drive_bound: the phase counted (WARP_DRIVE_*), its boundaries so far (the opening's without a
                      scene) and its boundaries in all */
    u32 dr_hold, dr_all;
    int dr_rounds; /* returns from PAUSE, MENU or an untaken Quit to WAIT (DRIVE_ROUNDS) */
    int dr_failed; /* the last outcome is the drive's failure (WarpStatus.drive_failed): its phase */
    int taken; /* the story start of this warp's character was taken (open_begin): that character + 1, 0 none; kept
                  * past the end of the warp (WarpStatus.failed_taken) until the next arming */
    int dr_tries;
    int dr_quits;  /* Quit pressed again after a pause menu that stayed up (DRIVE_TRIES) */
    int title_done; /* the story start was asked for at the title (the title's write set and game mode 0x10) */
    int committed; /* the game has taken the Quit (or left the story for the title): no limit drops the warp now */
    int hold_free; /* the phase's limit has given the buttons back (WarpStatus.drive_free) until the next phase */
    int title_logged; /* the "the title loads" line of this phase has been written */
    u32 cpu_pc, cpu_pr, cpu_r15; /* the SH-4 at this boundary (warp_set_cpu), cpu_set: given for this boundary */
    int cpu_set;
    u32 pad;       /* the buttons the drive presses in the next field (WarpStatus.pad) */
    int routing, routed;
    u32 calm, noplay, fcalm;
    int wait, wait_logged;
    u32 req_at, from_lv, from_act, in_level, untouched;
    u32 armed_at; /* the boundary the current wait began (the arming, or a routed warp's field): WarpStatus.waited */
    int how, same_level, began;
    int seen_free; /* the level state has read 0xF since the request (the request's life rule, request_lost) */
    int seen_target; /* after began: a boundary in the leg's destination (in the level modes) has been seen
                      * (change_ended) */
    int landed;    /* the request only waits for control in its leg's destination (landed_step) */
    int scene;     /* landed: a scene (an event) or a movie has been seen there */
    u32 land_act;  /* landed: the act the player is in there */
    u32 ok_at;     /* the boundary the last target was reached at (landed, or already there): the badge's WARP OK */
    u32 lost_n;    /* boundaries in a row since the request at which the exit request did not read 3 (not begun) */
    u32 losts;     /* this warp's requests the game did not take (request_lost; LOST_MAX) */
    int door_done; /* the request's door write (door_step) has run */
    Wrote wr[4];   /* next_level, next_act, exit_req, entrance */
    int nwr;
    u32 neutral;
    int outcome;
    u32 outcome_frame, outcome_seq;
    /* hang */
    u32 hang_n;
    int played;             /* the last arrival has seen gameplay (or the watch ended) */
    u32 watch_lv, watch_act, watch_req, watch_at;
    int hung;
    int upg;                /* the upgrades assist: UPG_* */
    int warped;             /* a boundary has ended with a request in flight (never cleared): WarpStatus.warped */
    int file_open;          /* the platform's save file is still written (warp_set_file_open): no upgrade yet */
    int movie_end;          /* the drive ends a story movie of its opening (warp_set_movie_end); 0 by default */
    SceneCtx sc;
    /* dry mode: what was "written" this boundary (the old value of a later write) */
    struct { u32 addr; int size; u32 val; } ov[24];
    int nov;
} W;

static void wlog(const char *fmt, ...) {
    char b[320];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (W.log_cb) W.log_cb(b);
}

static u32 rd(u32 a, int size) {
    if (W.dry)
        for (int i = W.nov - 1; i >= 0; i--)
            if (W.ov[i].addr == a && W.ov[i].size == size) return W.ov[i].val;
    return sa_rd(a, size);
}

static int allowed(u32 a, int size) {
    if (size == 2 && (a == SA_V_NEXT_LEVEL || a == SA_V_NEXT_ACT || a == SA_V_EXIT_REQ || a == SA_V_CHAR)) return 1;
    if (size == 2 && (a == SA_V_PREV_LEVEL || a == SA_V_PREV_ACT || a == SA_V_ENTRANCE)) return 1; /* door_step */
    if (size == 1 && (a == SA_V_LIVES || a == SA_V_EF_STORY_SONIC)) return 1;
    if (size == 4 && a == SA_V_GAMEMODE) return 1; /* title_start: 0x10 at the title, between two game frames only */
    if ((size == 1 && a == SA_V_STORY_IDX) || (size == 4 && a == SA_V_LAST_STORY)) return 1; /* title_start */
    if (size == 2 && (a == SA_V_LEVEL || a == SA_V_ACT)) return 1; /* title_start: SetLevelAndAct(0, 0) */
    if (size == 4 && a == SA_V_NO_FOLLOWER) return 1;
    if (size == 2 && a == SA_V_RINGS) return 1; /* boss_rings_step: 0 only */
    if (size == 4 && a >= SA_STARTS && a < SA_STARTS_END && a % 4 == 0 && (a - SA_STARTS) % SA_START_ROW >= 4)
        return 1; /* place_set: a start's place and angle, never its level and act */
    for (const WarpUpgrade *u = g_warp_upgrades; u->ch != 0xFF; u++)
        if (u->addr == a && u->size == size) return 1;
    return 0;
}

/* The machine's only write path: the callback, the log line, then sa_write. */
static void poke(u32 a, int size, u32 val, u32 req, const char *why) {
    if (!allowed(a, size)) { /* a bug in this file: never write outside the table */
        wlog("warp: frame %u poke refused (address %08X size %d is not a warp variable)", (unsigned)W.frame,
             (unsigned)a, size);
        return;
    }
    u32 mask = size == 1 ? 0xFFu : size == 2 ? 0xFFFFu : 0xFFFFFFFFu;
    val &= mask;
    u32 old = rd(a, size);
    if (W.poke_cb) W.poke_cb(W.frame, a, size, val, old, req, why);
    wlog("poke: frame %u w%d %08X %0*X old %0*X req %u %s", (unsigned)W.frame, size * 8, (unsigned)a, size * 2,
         (unsigned)val, size * 2, (unsigned)old, (unsigned)req, why);
    if (W.dry) {
        if (W.nov < (int)(sizeof W.ov / sizeof W.ov[0])) {
            W.ov[W.nov].addr = a;
            W.ov[W.nov].size = size;
            W.ov[W.nov].val = val;
            W.nov++;
        }
    } else sa_write(a, size, val);
    W.pokes++;
}

/* a write of the current request, remembered for a withdrawal. A second write of the same variable (the redirect: the
 * game had written its own value over ours) replaces the record: a withdrawal then puts back the game's value */
static void poke_req(u32 a, u32 val, const char *why) {
    int i = 0;
    while (i < W.nwr && W.wr[i].addr != a) i++;
    if (i < (int)(sizeof W.wr / sizeof W.wr[0])) {
        W.wr[i].addr = a;
        W.wr[i].size = 2;
        W.wr[i].val = val & 0xFFFFu;
        W.wr[i].old = rd(a, 2);
        W.wr[i].why = why;
        if (i == W.nwr) W.nwr++;
    }
    poke(a, 2, val, W.req, why);
}

static void snap(Snap *s) {
    scene_read(&W.sc, &s->si);
    s->next_lv = rd(SA_V_NEXT_LEVEL, 2);
    s->next_act = rd(SA_V_NEXT_ACT, 2);
    s->ch = rd(SA_V_CHAR, 2);
    s->exitreq = rd(SA_V_EXIT_REQ, 2);
    s->lives = (s8)rd(SA_V_LIVES, 1);
}

static int in_level_mode(u32 mode) { return mode == 4 || mode == 5; }
static int left_story_mode(u32 mode) { return mode == 1 || mode == 8 || mode == 0xA || mode == 0xB; }
/* In the player's story: a level or field (game mode 4/5) that is not an attract-mode demo. The
 * title screen's demos (after GAME OVER, Quit or an ending, or just left idle) run in game modes
 * 4/5 too, with the demo flag set (u32 0x8C1BFD60, scene.h): no warp, no assist writes there. The
 * flag is cleared when the title loads again, before any story start. */
static int in_story(const SceneInfo *si) { return in_level_mode(si->mode) && !si->demo; }
static int hang_state(const SceneInfo *si) {
    return in_story(si) && (si->ls == 4 || si->ls == 0x15 || si->ls == 0x16);
}

static const char *via_text(int via) {
    switch (via & WARP_VIA_MASK) {
    case WARP_VIA_MENU: return "menu";
    case WARP_VIA_SCRIPT: return "script";
    case WARP_VIA_BOT: return "bot";
    default: return "?";
    }
}

const char *warp_refusal_text(int ref) {
    static const char *const t[WARP_REF_N] = {
        "ok", "busy: a warp is in flight", "not in a story", "not offered for this character",
        "the character is applied at the story start", "story restarted: end the session", "already there",
        "no such level", "the character is already chosen", "not a character", "the story has started",
        "the session has ended", "the game is stuck: end the session"};
    return ref >= 0 && ref < WARP_REF_N ? t[ref] : "?";
}

const char *warp_wait_text(int w) {
    static const char *const t[WARP_WAIT_N] = {"-",     "free play", "story", "save",   "movie", "pause",   "death",
                                               "game over", "load", "event", "results", "exit", "control",
                                               "story start"};
    return w >= 0 && w < WARP_WAIT_N ? t[w] : "?";
}

void warp_init(WarpPokeFn poke_cb, WarpLogFn log_cb, int dry) {
    memset(&W, 0, sizeof W);
    W.poke_cb = poke_cb;
    W.log_cb = log_cb;
    W.dry = dry;
    W.on = 1;
    W.sess_char = -1;
    W.as = -1;
    W.played = 1;
    W.wait = W.wait_logged = -1;
    scene_ctx_init(&W.sc);
    g_warp_extras = 0;
}

void warp_set_bot_mode(int on) {
    W.bot = on != 0;
    wlog("warp: frame %u bot mode %s", (unsigned)W.frame, W.bot ? "on" : "off");
}

/* ---- commands (input phase; they never write) -------------------------------------- */

int warp_set_story_char(u32 frame, int ch) {
    u32 req = ++W.req_n;
    int ref = WARP_REF_OK;
    if (W.ended) ref = WARP_REF_ENDED;
    else if (W.char_state != WARP_CHAR_NONE) ref = WARP_REF_CHAR_SET;
    else if (!warp_char_name(ch)) ref = WARP_REF_BAD_CHAR;
    else if (W.starts > 0 && !(W.starts == 1 && W.have_prev && W.prev_mode == 0x10)) ref = WARP_REF_STARTED;
    if (ref) {
        wlog("warp: frame %u req %u char %d refused (%s)", (unsigned)frame, (unsigned)req, ch, warp_refusal_text(ref));
        return ref;
    }
    W.sess_char = ch;
    W.char_state = WARP_CHAR_PENDING;
    W.char_req = req;
    wlog("warp: frame %u req %u char %d chosen (applied at the story start)", (unsigned)frame, (unsigned)req, ch);
    return 0;
}

int warp_arm(u32 frame, int lv, int act, int via) { return warp_arm_as(frame, lv, act, -1, via); }

static int row_here(int ch, u32 lv, u32 act) {
    WarpRestart r = {sa_rd16(SA_V_RESTART), sa_rd32(SA_V_RESTART + 8) == 1, {0, 0, 0}};
    for (u32 i = 0; i < 3; i++) r.pos[i] = u2f(sa_rd32(SA_V_RESTART + 0xC + 4 * i));
    return warp_row_act(ch, (int)lv, (int)act, &r);
}
int warp_here(void) { return row_here((int)sa_rd16(SA_V_CHAR), sa_rd16(SA_V_LEVEL), sa_rd16(SA_V_ACT)); }

/* The rows that begin at a place inside an act are the player's (the Menu, a script): the warp bot and a script's
 * direct warp go by the game's acts alone, as their recordings do. */
static int places_on(int via) { return (via & WARP_VIA_MASK) != WARP_VIA_BOT && !(via & WARP_VIA_DIRECT); }

/* in the target (lv, act) already: its act is the one he is in, and for a row that begins at a place the act he is in
 * is also the one it begins in (on Ice Cap 3's snowboard its beginning lies behind him, in the act before) */
static int in_row(int via, const WarpPlace *p, int ch, int lv, int act, u32 clv, u32 cact) {
    if (clv != (u32)lv) return 0;
    if (!places_on(via)) return cact == (u32)act;
    return row_here(ch, clv, cact) == act && (!p || p->in == cact);
}

static int arm(u32 frame, int lv, int act, int as, int via, int places);
int warp_arm_as(u32 frame, int lv, int act, int as, int via) { return arm(frame, lv, act, as, via, places_on(via)); }

static void arrive(const Snap *s);
/* the act the target's level load asks for */
static int load_act(void) { return W.place ? W.place->in : W.act; }
/* the request is in its target (not in a field on the way) and only waits for control there (landed_step) */
static int landed_there(void) { return W.state == WARP_REQUESTED && W.landed && !W.routing; }

/* places: 0, the target's own start whatever the table says (a recording from before it had places) */
static int arm(u32 frame, int lv, int act, int as, int via, int places) {
    u32 req = ++W.req_n;
    u32 mode = sa_rd32(SA_V_GAMEMODE), ls = sa_rd16(SA_V_LSTATE), clv = sa_rd16(SA_V_LEVEL), cact = sa_rd16(SA_V_ACT);
    u32 ch = sa_rd16(SA_V_CHAR);
    s32 ev = (s32)sa_rd32(SA_V_EVENT);
    const char *direct = (via & WARP_VIA_DIRECT) ? " direct" : "";
    char ast[16] = "";
    if (as >= 0) snprintf(ast, sizeof ast, " as %d", as);
    const int who = as >= 0 ? as : (int)ch;
    const WarpPlace *place = places ? warp_place(who, lv, act) : NULL;
    if (place && !sa_start_row(who, lv, place->in)) place = NULL; /* (never in the game: no start of the act to write to) */
    const char *at = place ? " place" : "";
    int ref = WARP_REF_OK;
    if (W.ended) ref = WARP_REF_ENDED;
    else if (lv < 0 || lv > MAX_LEVEL || act < 0 || (act > 7 && !place)) ref = WARP_REF_BAD_TARGET;
    else if (as >= 0 && !warp_char_name(as)) ref = WARP_REF_BAD_CHAR;
    else if (W.state != WARP_IDLE && !landed_there()) ref = WARP_REF_BUSY;
    else if (W.char_state == WARP_CHAR_RESTARTED) ref = WARP_REF_RESTARTED;
    else if (W.char_state == WARP_CHAR_PENDING) ref = WARP_REF_CHAR_PENDING;
    /* a menu warp from a hung level would wait for ever (a script or the bot may still try: the bot
     * forces a request out of a level start) */
    else if (W.hung && (via & WARP_VIA_MASK) == WARP_VIA_MENU) ref = WARP_REF_HUNG;
    else if (!in_level_mode(mode) || sa_rd32(SA_V_DEMO)) ref = WARP_REF_NOT_STORY; /* a title demo is no story */
    else if ((via & WARP_VIA_MASK) == WARP_VIA_MENU && !warp_target_offered(as >= 0 ? as : (int)ch, lv, act))
        ref = WARP_REF_NOT_OFFERED;
    else if (in_row(via, place, (int)ch, lv, act, clv, cact) && (as < 0 || (u32)as == ch)) ref = WARP_REF_THERE;
    if (ref) {
        wlog("warp: frame %u req %u refused level %d act %d via %s%s%s (%s)%s", (unsigned)frame, (unsigned)req, lv, act,
             via_text(via), direct, at, warp_refusal_text(ref), ast);
        return -ref;
    }
    if (W.state == WARP_REQUESTED) { /* landed: the last warp ends here, as after START_LATE boundaries there */
        Snap s;
        memset(&s, 0, sizeof s);
        s.si.mode = mode;
        s.si.ls = ls;
        s.si.lv = clv;
        s.si.act = cact;
        s.si.ctrl = sa_rd8(SA_V_CTRL);
        s.si.p1 = sa_rd8(SA_V_CTRL_P1);
        s.ch = ch;
        arrive(&s);
    }
    W.state = WARP_ARMED;
    W.req = req;
    W.lv = W.dlv = lv;
    W.act = act;
    W.place = place;
    W.dact = load_act();
    W.as = as;
    W.as_start = as >= 0 && (u32)as != ch; /* another character: through the game's own story start */
    W.drive = W.as_start ? WARP_DRIVE_WAIT : WARP_DRIVE_NONE;
    W.dr_n = W.dr_hold = W.dr_all = 0;
    W.dr_ph = WARP_DRIVE_NONE;
    W.dr_rounds = W.dr_tries = W.dr_quits = W.dr_failed = 0;
    W.taken = 0;
    W.losts = 0;
    W.title_done = W.committed = W.hold_free = W.title_logged = 0;
    W.pad = 0;
    W.via = via;
    W.calm = W.noplay = W.fcalm = 0;
    W.wait = W.wait_logged = -1;
    W.routing = W.routed = 0;
    W.neutral = 0;
    W.armed_at = frame;
    wlog("warp: frame %u req %u armed level %d act %d char %u at %u,%u mode %X lstate %X event %d via %s%s%s%s",
         (unsigned)frame, (unsigned)req, lv, act, (unsigned)ch, (unsigned)clv, (unsigned)cact, (unsigned)mode,
         (unsigned)ls, (int)ev, via_text(via), direct, at, ast);
    return (int)req;
}

static void withdraw(void);

/* The end of a warp. Nothing of the machine's outlives its request: a request the game has not taken (the change has
 * not begun) is withdrawn here, whatever ends it (failed, rejected, hung, cancelled); the writes of a change that
 * began were read by the game's load (the next level and act then name the level the player is in, as after the
 * game's own level change; the door writes are the stage's door, door_step) */
static void finish(u32 frame, int outcome) {
    if (W.state == WARP_REQUESTED && !W.began) withdraw();
    W.nwr = 0;
    W.state = WARP_IDLE;
    W.outcome = outcome;
    W.outcome_frame = frame;
    W.outcome_seq++;
    W.neutral = 0;
    W.routing = 0;
    W.as_start = 0;
    W.drive = WARP_DRIVE_NONE;
    W.title_done = W.committed = W.hold_free = W.title_logged = 0;
    W.pad = 0;
    W.dr_failed = 0;
}

void warp_cancel(u32 frame) {
    /* a warp as another character can be cancelled until the machine pauses the game (from then on it is in flight:
     * the quit, the title and the story start follow), and again at the title with the player's buttons
     * (WARP_DRIVE_TITLE). Only a drive that gives up in the pause menu (drive_bound, MENU_MAX) leaves it open, its
     * cursor maybe on Quit: the buttons are the player's again, and the player chooses */
    if (W.state == WARP_ARMED && W.as_start && W.drive != WARP_DRIVE_WAIT && W.drive != WARP_DRIVE_TITLE)
        wlog("warp: frame %u req %u cancel ignored (in flight)", (unsigned)frame, (unsigned)W.req);
    else if (W.state == WARP_ARMED) {
        wlog("warp: frame %u req %u cancelled by command", (unsigned)frame, (unsigned)W.req);
        finish(frame, WARP_OUT_CANCELLED);
    } else
        wlog("warp: frame %u req %u cancel ignored (%s)", (unsigned)frame, (unsigned)W.req,
             W.state == WARP_REQUESTED ? "in flight" : "nothing armed");
}

void warp_set_lives(int on) {
    W.lives = on != 0;
    wlog("warp: frame %u lives refill %s", (unsigned)W.frame, W.lives ? "on" : "off");
}

void warp_set_upgrades(int mode) {
    if (mode == WARP_UPG_WARPED) {
        W.upgrades = WARP_UPG_WARPED;
        wlog("warp: frame %u upgrades after the first warp", (unsigned)W.frame);
        return;
    }
    W.upgrades = mode != 0 ? WARP_UPG_ONCE : WARP_UPG_OFF;
    wlog("warp: frame %u upgrades %s", (unsigned)W.frame, W.upgrades ? "on" : "off");
}

void warp_set_file_open(int open) {
    W.file_open = open != 0;
    wlog("warp: frame %u save file %s", (unsigned)W.frame, W.file_open ? "open" : "closed");
}

void warp_set_extras(int on) {
    W.extras = on != 0;
    g_warp_extras = W.extras;
    wlog("warp: frame %u extras %s", (unsigned)W.frame, W.extras ? "on" : "off");
}

void warp_set_follower(int on) {
    W.follower = on != 0;
    wlog("warp: frame %u follower %s", (unsigned)W.frame, W.follower ? "on" : "off");
}

void warp_set_tails(int follows) {
    W.no_tails = follows == 0;
    wlog("warp: frame %u tails follows %s", (unsigned)W.frame, W.no_tails ? "off" : "on");
}

void warp_set_boss_rings(int on) {
    W.boss_rings = on != 0;
    W.ring_known = W.ring_done = 0;
    wlog("warp: frame %u boss rings reset %s", (unsigned)W.frame, W.boss_rings ? "on" : "off");
}

void warp_set_movie_end(int on) {
    W.movie_end = on != 0;
    wlog("warp: frame %u movie end %s", (unsigned)W.frame, W.movie_end ? "on" : "off");
}

void warp_end(u32 frame) {
    if (W.ended) return;
    W.ended = 1;
    wlog("warp: frame %u end session", (unsigned)frame);
}

/* ---- boundary steps ------------------------------------------------------------------ */

static int wait_reason(const Snap *s) {
    const SceneInfo *si = &s->si;
    if (!in_story(si)) return WARP_WAIT_MODE;
    if (si->vms) return WARP_WAIT_SAVE;
    if (si->movie) return WARP_WAIT_MOVIE;
    if (s->exitreq == 3 && si->ls == 0xF) return WARP_WAIT_EXIT; /* the game asks to leave: redirect */
    if (si->ls == 0x10) return WARP_WAIT_PAUSE;
    if (si->ls == 6 || si->ls == 8) return WARP_WAIT_DEATH;
    if (si->ls == 0x12 || si->ls == 0x13) return WARP_WAIT_GAMEOVER;
    if (si->ls != 0xF) return WARP_WAIT_LOAD;
    if (si->ev != -1) return WARP_WAIT_EVENT;
    /* Results stand only in a stage (game mode 4). In an adventure field, a Chao garden or the Chao Race (mode 5) scene.c's results
     * latch means that the game has taken the controls for something of its own, such as the race's menu: the warp then
     * goes when the player can move again (the latch ends with the controls: ctrl and p1 are not both on here). */
    if (si->results && si->mode != 5) return WARP_WAIT_RESULTS;
    if (s->exitreq != 0) return WARP_WAIT_EXIT;
    if (!(si->ctrl && si->p1)) return WARP_WAIT_CONTROL;
    return WARP_WAIT_FREE;
}

static int forced_ok(const Snap *s) {
    const SceneInfo *si = &s->si;
    return in_story(si) && (si->ls == 0xF || (W.bot && si->ls == 4)) && si->ev == -1 && s->exitreq == 0 &&
           !si->vms && !si->movie && !si->results;
}

static void left_unplayed(const char *why);

/* the character whose upgrades the assist writes: the session character once applied, else the game's own */
static int upg_char(const Snap *s) {
    return W.char_state == WARP_CHAR_APPLIED && !W.as_used ? W.sess_char : (int)s->ch;
}

/* WARP_UPG_WARPED: the number of ch's upgrade flags that do not read their value yet */
static void send_request(const Snap *s, int how);

static int upg_missing(int ch) {
    int n = 0;
    for (const WarpUpgrade *u = g_warp_upgrades; u->ch != 0xFF; u++)
        if (u->ch == (u32)ch && rd(u->addr, u->size) != u->bits) n++;
    return n;
}

/* The door and entrance writes (warp_doors.h) are for the player's warps (the menu, a script); the warp bot chains
 * stages and never quits, so its runs and recordings (the yardstick) stay as they were. */
static int doors_on(void) { return (W.via & WARP_VIA_MASK) != WARP_VIA_BOT; }

/* After a warp into a stage, the game's previous level and act still name where the player came from, and its
 * pause-menu Quit returns there (another stage, a wrong area, or a level that does not exist: "Red Mountain act 5"
 * from Twinkle Park, which loads for ever). At the first boundary of the request in the target stage (the load has
 * copied current to previous there; nothing reads them before a Quit, and deaths, Restart and Game Over keep them)
 * they are written as the stage's door (warp_doors.c), each only when it differs; for a character without a door
 * record there, the entrance 0 too. Not withdrawn (the level change has happened). */
static void door_step(const Snap *s) {
    W.door_done = 1;
    int field = 0, area = 0, d = warp_door((int)s->ch, W.dlv, &field, &area);
    if (d == WARP_DOOR_NONE) return;
    if (rd(SA_V_PREV_LEVEL, 2) != (u32)field) poke(SA_V_PREV_LEVEL, 2, (u32)field, W.req, "prev_level");
    if (rd(SA_V_PREV_ACT, 2) != (u32)area) poke(SA_V_PREV_ACT, 2, (u32)area, W.req, "prev_act");
    if (d == WARP_DOOR_NORECORD && rd(SA_V_ENTRANCE, 2) != 0) poke(SA_V_ENTRANCE, 2, 0, W.req, "entrance");
}

static void request(const Snap *s, int how) {
    const SceneInfo *si = &s->si;
    if (!W.played) left_unplayed(" (another warp)");
    W.dlv = W.lv;
    W.dact = load_act();
    if (in_row(W.via, W.place, (int)s->ch, W.lv, W.act, si->lv, si->act) && !W.routing) { /* the player walked in by themselves */
        wlog("warp: frame %u req %u arrived level %u act %u char %u mode %X after 0 (already there)", (unsigned)W.frame,
             (unsigned)W.req, (unsigned)si->lv, (unsigned)si->act, (unsigned)s->ch, (unsigned)si->mode);
        finish(W.frame, WARP_OUT_ARRIVED);
        W.ok_at = W.frame;
        return;
    }
    if (!W.routed && si->lv == (u32)W.lv && !(W.via & WARP_VIA_DIRECT) && (W.via & WARP_VIA_MASK) != WARP_VIA_BOT) {
        const WarpTarget *t = warp_target_find(W.lv, W.act);
        /* Only an adventure field's area changes directly. In a stage, a boss or a sub-game the game's act change
         * (level state 9 -> 4, no level load) starts none of the section's own tasks: Twinkle Park 2 from Twinkle
         * Park 1 had no ground (its block-mask task never ran), Ice Cap 2 from Ice Cap 3 dropped Sonic from the sky,
         * the pinball table from Casinopolis' sewers had no ball: such a warp goes through a field and a
         * level load of the target, as the game itself enters a section */
        int stage = t && t->cat != WT_FIELD;
        int direct = t && !stage && si->act < 8 && (t->direct_from & (1u << si->act));
        /* a direct same-level warp keeps the player object (no level start, no player-work init): with
         * WARP_UPG_WARPED and an upgrade flag still missing it goes through a field, whose level start writes the
         * flags before the player is made again */
        int upg = direct && W.upgrades == WARP_UPG_WARPED && upg_missing(upg_char(s)) > 0;
        if (!direct || upg) { /* through a field */
            W.routing = 1;
            W.dlv = si->lv == 26 ? 33 : 26;
            W.dact = 0;
            if (upg)
                wlog("warp: frame %u req %u route via level %d act %d (same-level warp: the upgrades need a level load)",
                     (unsigned)W.frame, (unsigned)W.req, W.dlv, W.dact);
            else if (stage)
                wlog("warp: frame %u req %u route via level %d act %d (another section of a stage: a level load "
                     "starts it)", (unsigned)W.frame, (unsigned)W.req, W.dlv, W.dact);
            else
                wlog("warp: frame %u req %u route via level %d act %d (same-level warp from act %u not probed)",
                     (unsigned)W.frame, (unsigned)W.req, W.dlv, W.dact, (unsigned)si->act);
        }
    }
    send_request(s, how);
}

/* ---- a place inside an act ----------------------------------------------------------------------------------
 * A row of the table may begin at a place inside an act (warp_targets.h WarpPlace). The game itself puts the player at
 * the beginning of a level load, in the game frame that also clears the restart point and the clock: at the restart
 * point if it has one for the act, else at the character's own start of the act, a row of a table in main RAM
 * (sawarp.h sa_start_row). It then puts the follower behind him, makes that place the restart point and starts the
 * act's program, which looks where he is. So the machine writes the place and the direction into that row, with the
 * request, and does nothing else: no boundary lies between the clearing and the placing, and a player moved afterwards
 * would have been somewhere else first (the ground, the camera, the act's own first step).
 *   place_set   with the request of the last leg (send_request), before its other writes;
 *   place_step  the game's own values back, at the first boundary at which the request that wrote them is over and the
 *               player is not in the level: it never got him there, or he has left the level, or the story.
 * The row stays ours while he is in the level: GAME OVER's Continue loads the level once more, without a restart
 * point, and is to begin where this section began. A death, the pause menu's Restart and a save point he touches go by
 * the restart point, as in the game. The table is no part of the save. */
static const char *const k_start_why[4] = {"start_x", "start_y", "start_z", "start_ang"};

static void place_back(void) {
    for (int i = 3; i >= 0; i--) {
        const u32 a = W.pl.row + 4 + 4 * (u32)i;
        if (W.pl.old[i] == W.pl.val[i] || rd(a, 4) != W.pl.val[i]) continue;
        char why[24];
        snprintf(why, sizeof why, "back:%s", k_start_why[i]);
        poke(a, 4, W.pl.old[i], W.req, why);
    }
    W.pl.row = 0;
}

static void place_set(const Snap *s) {
    if (W.pl.row) place_back(); /* (another place's: the level it belongs to is being left) */
    const u32 row = sa_start_row((int)s->ch, W.dlv, W.dact);
    if (!row) return;
    W.pl.row = row;
    W.pl.lv = W.dlv;
    W.pl.going = 1;
    for (u32 i = 0; i < 4; i++) {
        const u32 a = row + 4 + 4 * i;
        W.pl.old[i] = rd(a, 4);
        W.pl.val[i] = i < 3 ? f2u(W.place->pos[i]) : W.place->ang;
        if (W.pl.val[i] != W.pl.old[i]) poke(a, 4, W.pl.val[i], W.req, k_start_why[i]);
    }
}

static void place_step(const Snap *s) {
    if (!W.pl.row) return;
    const int there = in_story(&s->si) && s->si.lv == (u32)W.pl.lv;
    if (W.state != WARP_REQUESTED || W.routing) W.pl.going = 0; /* arrived, lost, failed, cancelled: over or waiting */
    if (!there && !W.pl.going) place_back();
}

/* the request of the current leg (W.dlv, W.dact): its line and writes */
static void send_request(const Snap *s, int how) {
    const SceneInfo *si = &s->si;
    wlog("warp: frame %u req %u request level %d act %d how %s", (unsigned)W.frame, (unsigned)W.req, W.dlv, W.dact,
         k_how[how]);
    W.nwr = 0;
    if (W.place && !W.routing) place_set(s);
    poke_req(SA_V_NEXT_LEVEL, (u32)W.dlv, "next_level");
    poke_req(SA_V_NEXT_ACT, (u32)W.dact, "next_act");
    if (how != HOW_REDIRECT) poke_req(SA_V_EXIT_REQ, 3, "exit_req");
    /* a field: its area's main way in (entrance 0), whatever the last door, train or story code left there */
    if (doors_on() && warp_field_level(W.dlv) && rd(SA_V_ENTRANCE, 2) != 0) poke_req(SA_V_ENTRANCE, 0, "entrance");
    W.state = WARP_REQUESTED;
    W.door_done = 0;
    W.how = how;
    W.req_at = W.frame;
    W.began = 0;
    W.seen_free = si->ls == 0xF;
    W.seen_target = 0;
    W.landed = W.scene = 0;
    W.lost_n = 0;
    W.in_level = 0;
    W.untouched = 0;
    W.from_lv = si->lv;
    W.from_act = si->act;
    W.same_level = si->lv == (u32)W.dlv;
    W.neutral = how != HOW_REDIRECT ? NEUTRAL_MAX : 0;
}

/* a write of the current request still reads our value */
static int ours_left(void) {
    for (int i = 0; i < W.nwr; i++)
        if (rd(W.wr[i].addr, W.wr[i].size) == W.wr[i].val && W.wr[i].old != W.wr[i].val) return 1;
    return 0;
}

/* the current request's writes back where they are still ours (finish calls it for a request not taken). The exit
 * request's 3 only while every other write of ours is still there too: a 3 beside a next level or act of the game's
 * own is the game's own request (a Quit, a door), and it stays */
static void withdraw(void) {
    int intact = 1;
    for (int i = 0; i < W.nwr; i++)
        if (rd(W.wr[i].addr, W.wr[i].size) != W.wr[i].val) intact = 0;
    for (int i = W.nwr - 1; i >= 0; i--) {
        Wrote *w = &W.wr[i];
        if (rd(w->addr, w->size) != w->val || w->old == w->val) continue; /* (not ours any more, or nothing to undo) */
        if (w->addr == SA_V_EXIT_REQ && !intact) continue;
        char why[40];
        snprintf(why, sizeof why, "withdraw:%s", w->why);
        poke(w->addr, w->size, w->old, W.req, why);
    }
    W.nwr = 0;
}

/* ---- the drive of a warp as another character ---------------------------------------------------------------
 * The game loads a character's motions and textures only at a story start (game mode 0x10, ChangeCharacter), so a
 * warp as another character goes through one, and the machine takes the game there by the game's own paths, with no
 * button from the player (the player's input is replaced by the drive's from its first press to the request).
 * It rests on rules about the game's flow, not on a list of the screens it shows:
 *   - the commit: until the game takes the Quit (level state 0x14, or the game leaves the level modes), every limit
 *     gives up and leaves the player where he was, as who he was; from then on no limit drops the warp: a limit only
 *     gives the buttons back (hold_free, until the next phase) and the warp goes on when the game gets there;
 *   - the game mode is written only between two game frames (between_frames): the game's mode handlers load their
 *     module blocking, across field boundaries, then write mode + 1, so a write inside one is lost (with no card the
 *     title's load began in the field the quit ended, and a write there left the title's module running in the
 *     story start's mode: a black screen for ever);
 *   - the story start gets what the title's Adventure writes (title_start), not half of it (the recap of the story so
 *     far follows the story index, not the character: Sonic's recap as Big);
 *   - progress is the game taking a write (any game mode but the title's after the story start), not a state seen
 *     at a boundary (on the console the story start's game mode 0x10 lasted less than one field);
 *   - between the story start and its first level start, whatever the game shows outside the level modes and the
 *     title (its recap) gets START every PAUSE_EVERY boundaries, as a player leaves it.
 * The phases:
 *   WAIT   in the story. In a field (or the garden) at free play for CALM_FRAMES boundaries in a row: PAUSE. In an
 *          action stage, a boss or a sub-game (where Quit leads back into the story, not to the title): a request to
 *          a Chao garden (route_field, logged as a route), and on from there. Cancellable.
 *   PAUSE  START (PRESS_LEN fields, every PAUSE_EVERY boundaries) until the level state reads 0x10; back to WAIT if
 *          free play ends first (at most DRIVE_ROUNDS times from PAUSE, MENU or QUIT).
 *   MENU   the pause menu (cursor u16 0x8C74930C, 0 when it opens): Up at MENU_UP (wraps to the last item, Quit),
 *          START at MENU_OK once the cursor has left 0.
 *   QUIT   until the game takes the Quit (the commit: level state 0x14 or out of the level modes; a pause menu still
 *          up QUIT_AGAIN boundaries later: the menu again, at most DRIVE_TRIES times; free play again: WAIT; any other
 *          level state is not the Quit), then on to the title: the game saves (NOW SAVING,
 *          into the temporary save: the play app closed the file at the arming) and loads the title (game mode 0xA).
 *          At the first boundary in 0xA between two game frames: title_start, START. The title running (0xB) without
 *          one, or a soft reset under way (its latch): TITLE.
 *   START  the story start written: the next boundary shows the game took it (OPEN: any game mode but the title's,
 *          the story start 0x10, its recap 0x11 or the story's level), or the title (TITLE).
 *   OPEN   the story has begun: START on its own screens; at its first level start (level state 4, no event) the
 *          warp is requested (how start), before the opening scenes; at its free play the warp goes on as any warp.
 *          The title again (the game sent the story start back): TITLE.
 *   TITLE  the title with the player's buttons (cancellable); the machine writes nothing there (a later game mode
 *          0xA may follow a title demo whose flag the level's teardown clears): a story start of the player's own
 *          as the warp's character's own story (our_story: the character, the story index, not the last story)
 *          goes on as OPEN; any other story start, or the player's choice of Trial (game mode 9), cancels the warp.
 *          A card that has not unlocked the character cannot start his story: the player cancels.
 * A player who quits by himself while the drive waits gets the same steps from the title on (the commit).
 * PAUSE, MENU, QUIT, START and OPEN hold the player's input; each has a limit in boundaries spent in it (drive_bound:
 * PAUSE_MAX, MENU_MAX, QUIT_MAX, START_MAX; OPEN: OPEN_MAX outside its scenes and OPEN_ALL_MAX in all), counted
 * whatever the game does. Past it, before the commit, the drive fails ("failed (the game did not pause | the pause
 * menu did not answer | the game left the level while pausing | the game did not stay paused | the game did not take
 * the Quit)") and the buttons are the player's again (WarpStatus.drive_failed); after the commit only the buttons go
 * back ("buttons back to the player ...", WarpStatus.drive_free). Boundaries, not host time: on the console a still
 * screen stretches a limit in seconds, never in fields, and a recording replays. Every press is a line ("press START
 * (pause)", ...) and the input itself is logged by the platform (input:), so a recording replays; the dry machine of
 * the shadow check makes the same lines from the same state (and the same SH-4 position, warp_set_cpu). */
static void drive_press(u32 btn, int first, const char *what) {
    W.pad = btn;
    if (first) wlog("warp: frame %u req %u press %s", (unsigned)W.frame, (unsigned)W.req, what);
}

void warp_set_cpu(u32 pc, u32 pr, u32 r15) {
    W.cpu_pc = pc;
    W.cpu_pr = pr;
    W.cpu_r15 = r15;
    W.cpu_set = 1;
}

/* The SH-4 waits between two game frames: in the main loop's frame wait (its spin, called from the main loop) or in
 * the render wait the frame wait calls next (its saved return address at @(8,r15), and the frame wait's own saved
 * return address, the main loop's, above it): every mode handler of the frame that ended has returned, and the next
 * frame's dispatch reads the game mode afresh. Both tests name the main loop as the frame wait's caller (its second
 * caller runs after the main loop has ended, before the game writes game mode 0). Not given for this boundary
 * (warp_set_cpu): never. */
static int between_frames(void) {
    if (!W.cpu_set) return 0;
    if (W.cpu_pc >= SA_PC_FRAME_WAIT_LO && W.cpu_pc < SA_PC_FRAME_WAIT_HI && W.cpu_pr == SA_PC_FRAME_WAIT_RET) return 1;
    return W.cpu_pc >= SA_PC_RENDER_WAIT_LO && W.cpu_pc < SA_PC_RENDER_WAIT_HI &&
           sa_rd32(W.cpu_r15 + 8u) == SA_PC_RENDER_WAIT_RET &&
           sa_rd32(W.cpu_r15 + SA_RENDER_WAIT_FW_PR) == SA_PC_FRAME_WAIT_RET;
}

/* the title's story index of a character (SA_V_STORY_IDX), -1 none */
static int story_index(int ch) {
    switch (ch) {
    case SA_CHAR_SONIC: return 0;
    case SA_CHAR_TAILS: return 1;
    case SA_CHAR_KNUCKLES: return 2;
    case SA_CHAR_AMY: return 3;
    case SA_CHAR_BIG: return 4;
    case SA_CHAR_GAMMA: return 5;
    default: return -1;
    }
}

static void drive_set(int d) {
    W.drive = d;
    W.dr_n = 0;
    W.title_logged = 0;
    W.hold_free = 0; /* (a new phase holds the input again; its bound counts afresh, drive_bound) */
}

/* the drive gives up (before the commit only): the buttons are the player's again from the next field
 * (WarpStatus.drive_input 0; the play app says so on the bottom screen, WarpStatus.drive_failed) */
static void drive_fail(const char *why) {
    int ph = W.drive;
    wlog("warp: frame %u req %u failed (%s)", (unsigned)W.frame, (unsigned)W.req, why);
    finish(W.frame, WARP_OUT_FAILED);
    W.dr_failed = ph;
}

static void drive_commit(const char *how) {
    if (W.committed) return;
    W.committed = 1;
    wlog("warp: frame %u req %u committed (%s): the warp goes on to the story start", (unsigned)W.frame,
         (unsigned)W.req, how);
}

/* back from the pause, its menu or a Quit the game did not take to the wait for free play (an event, a death or a
 * load came first, or the pause ended without the quit): at most DRIVE_ROUNDS times, then the drive gives up (it
 * would press START for ever) */
static void drive_rewait(void) {
    if (++W.dr_rounds > DRIVE_ROUNDS) {
        drive_fail("the game did not stay paused");
        return;
    }
    drive_set(WARP_DRIVE_WAIT);
    W.committed = 0;
    W.calm = W.noplay = W.fcalm = 0;
    W.wait_logged = -1;
}

/* the drive is done: the warp goes on as any armed warp (requested at once, or at the next free play) */
static void drive_done(void) {
    W.as_start = 0;
    W.drive = WARP_DRIVE_NONE;
    W.pad = 0;
    W.routed = 0;
    W.calm = W.noplay = W.fcalm = 0;
    W.wait = W.wait_logged = -1;
}

/* The bound of every phase in which the drive holds the player's input (PAUSE, MENU, QUIT, START, OPEN): the
 * boundaries spent in the phase, counted at every boundary whatever the game does (a level mode or not, a title
 * demo, a save, a still screen), never host time (a recording replays, and the shadow check makes the same lines).
 * OPEN counts only its boundaries without a scene (an event or a movie, which play out: a story resumed from a
 * played card may start with a long one), and stops holding at OPEN_ALL_MAX boundaries in all. Past the phase's
 * bound: before the commit the warp has failed and the input is the player's again (returns 1); after it the input
 * is the player's until the next phase and the warp goes on (hold_free). */
static int drive_bound(const Snap *s) {
    int ph = W.as_start ? W.drive : WARP_DRIVE_NONE;
    if (ph != W.dr_ph) {
        W.dr_ph = ph;
        W.dr_hold = W.dr_all = 0;
        W.hold_free = 0;
    }
    if (ph <= WARP_DRIVE_WAIT || ph == WARP_DRIVE_TITLE || W.hold_free) return 0;
    static const u32 k_max[] = {0, 0, PAUSE_MAX, MENU_MAX, QUIT_MAX, START_MAX, OPEN_MAX, 0};
    int scene = ph == WARP_DRIVE_OPEN && (s->si.ev != -1 || s->si.movie);
    W.dr_all++;
    if (!scene) W.dr_hold++;
    if (W.dr_hold < k_max[ph] && (ph != WARP_DRIVE_OPEN || W.dr_all < OPEN_ALL_MAX)) return 0;
    if (W.committed) {
        W.hold_free = 1;
        W.pad = 0;
        wlog("warp: frame %u req %u buttons back to the player (%u boundaries %s, game mode %X): the warp goes on",
             (unsigned)W.frame, (unsigned)W.req, (unsigned)W.dr_all,
             ph == WARP_DRIVE_QUIT ? "on the way to the title" : "before the story's first level",
             (unsigned)s->si.mode);
        return 0;
    }
    const char *away = in_level_mode(s->si.mode) ? NULL : "the game left the level while pausing";
    drive_fail(ph == WARP_DRIVE_PAUSE  ? (away ? away : "the game did not pause")
               : ph == WARP_DRIVE_MENU ? (away ? away : "the pause menu did not answer")
                                       : "the game did not take the Quit");
    return 1;
}

/* in an action stage, a boss or a sub-game: on to a Chao garden (a route leg; route-arrived brings the drive back).
 * A garden is a field without story events (an adventure field of a story that has just started plays its next
 * event there: Amy's in Station Square ran 4,700 boundaries on the PC); its pause menu's Quit goes to the title as a
 * field's does. The garden the real game gives the character played: Station Square's (Sonic, Tails, Knuckles,
 * Amy), the Egg Carrier's (Gamma), Mystic Ruins' (Big). From a garden: another one. */
static void route_field(const Snap *s, int how) {
    if (!W.played) left_unplayed(" (another warp)");
    W.routing = 1;
    W.dlv = s->ch == SA_CHAR_GAMMA ? 40 : s->ch == SA_CHAR_BIG ? 41 : 39;
    if (s->si.lv == (u32)W.dlv) W.dlv = s->ch == SA_CHAR_BIG ? 39 : 41;
    W.dact = 0;
    wlog("warp: frame %u req %u route via level %d act %d (a Chao garden: the quit to the title starts there)",
         (unsigned)W.frame, (unsigned)W.req, W.dlv, W.dact);
    W.nwr = 0;
    send_request(s, how);
}

/* The title (game mode 0xA, its module not loaded yet) at a boundary between two game frames: the story start as the
 * title's Adventure makes it, then game mode 0x10: the next frame runs the story start instead of the title's load.
 * The title's Adventure (advertise.prs, read from a run's dump): the character, the story index, the last-story word,
 * SetLevelAndAct (0x8C04F76C) with level and act 0,0 (its table's pair; the remaps beside it apply when u8 0x8C78B391
 * is 1, a Trial byte: every reader of it in 1ST_READ tests game mode 9 or the Sand Hill sub-game first). That function
 * only copies the level and act into the previous level and act (two level loads compare that level with 34, the
 * Past) and then writes the new level and act; it calls nothing. The Adventure then frees the level's resources
 * (0x8C098FC0: the level's exit did so already) and calls the title module's exit (not loaded yet here), as calls of
 * its own. Not written: the session option u8 0x8C788B50, which the title sets from the file and the
 * player's button flips in play (0x8C049206); after a warp it keeps the session's value. Each write only where the
 * value differs. Once per warp (the game may send the story start back to the title: Knuckles' story on some cards,
 * the recap's way back). Never while the game has a way to the title of its own under way (the soft reset's latch,
 * SA_V_RESET_LATCH: the game would leave the written story start for the title again, as it left the story): the
 * title with the player's buttons then (TITLE). Returns 1 when written. */
static void to_title(const char *why);
static int title_start(const Snap *s) {
    const SceneInfo *si = &s->si;
    if (si->mode != 0xA || si->vms || si->movie || W.title_done) return 0;
    if (rd(SA_V_RESET_LATCH, 1) != 0) {
        to_title("a soft reset is under way: the game goes to the title by itself");
        return 0;
    }
    if (!between_frames()) {
        if (!W.title_logged)
            wlog("warp: frame %u req %u waiting (the title loads: the game is inside a frame)", (unsigned)W.frame,
                 (unsigned)W.req);
        W.title_logged = 1;
        return 0;
    }
    int idx = story_index(W.as);
    wlog("warp: frame %u req %u story start as %d from the title (character %u)", (unsigned)W.frame, (unsigned)W.req,
         W.as, (unsigned)s->ch);
    poke(SA_V_CHAR, 2, (u32)W.as, W.req, "char_as");
    if (idx >= 0 && rd(SA_V_STORY_IDX, 1) != (u32)idx) poke(SA_V_STORY_IDX, 1, (u32)idx, W.req, "story_index");
    if (rd(SA_V_LAST_STORY, 4) != 0) poke(SA_V_LAST_STORY, 4, 0, W.req, "last_story");
    { /* SetLevelAndAct(0, 0): the level and act into the previous ones, then 0,0 */
        u32 lv = rd(SA_V_LEVEL, 2), act = rd(SA_V_ACT, 2);
        if (rd(SA_V_PREV_LEVEL, 2) != lv) poke(SA_V_PREV_LEVEL, 2, lv, W.req, "prev_level");
        if (rd(SA_V_PREV_ACT, 2) != act) poke(SA_V_PREV_ACT, 2, act, W.req, "prev_act");
        if (lv != 0) poke(SA_V_LEVEL, 2, 0, W.req, "level");
        if (act != 0) poke(SA_V_ACT, 2, 0, W.req, "act");
    }
    poke(SA_V_GAMEMODE, 4, 0x10, W.req, "story_start");
    W.title_done = 1;
    drive_set(WARP_DRIVE_START);
    return 1;
}

/* the title with the player's buttons: the warp waits for a story start (the machine's own once, or the player's) */
static void to_title(const char *why) {
    W.committed = 1;
    drive_set(WARP_DRIVE_TITLE);
    W.pad = 0;
    wlog("warp: frame %u req %u at the title (%s): the player's buttons until a story start as %d", (unsigned)W.frame,
         (unsigned)W.req, why, W.as);
}

static void open_step(const Snap *s);

/* the story start has been taken: the story of the warp's character (the upgrades follow the character played) */
static void open_begin(const Snap *s, const char *how) {
    W.committed = 1;
    W.as_used = 1;
    drive_set(WARP_DRIVE_OPEN);
    W.taken = W.as + 1;
    W.calm = W.noplay = W.fcalm = 0;
    W.wait = W.wait_logged = -1;
    wlog("warp: frame %u req %u story begun (%s, game mode %X)", (unsigned)W.frame, (unsigned)W.req, how,
         (unsigned)s->si.mode);
    open_step(s);
}

/* Which story runs is what the title's Adventure wrote for it (title_start's write set), not the character alone: the
 * character, the story index and the last-story word. The last story is Sonic's character with index 6 and the word
 * 1, a story of its own, not Sonic's. Returns 1 when the running story is the warp character's own story; else it
 * cancels the warp with the reason ("the story started as C", or the index or word that differ) and returns 0. */
static int our_story(const Snap *s) {
    u32 idx = rd(SA_V_STORY_IDX, 1), last = rd(SA_V_LAST_STORY, 4);
    if (s->ch == (u32)W.as && idx == (u32)story_index(W.as) && last == 0) return 1;
    if (s->ch != (u32)W.as)
        wlog("warp: frame %u req %u cancelled (the story started as %u)", (unsigned)W.frame, (unsigned)W.req,
             (unsigned)s->ch);
    else
        wlog("warp: frame %u req %u cancelled (the story started as %u but is not that character's story: story "
             "index %u, last story %u)",
             (unsigned)W.frame, (unsigned)W.req, (unsigned)s->ch, (unsigned)idx, (unsigned)last);
    finish(W.frame, WARP_OUT_CANCELLED);
    return 0;
}

/* a story start nobody asked for at this boundary (the player's own Adventure, or one no boundary saw begin): the
 * story it began decides (our_story) */
static void own_story(const Snap *s) {
    if (our_story(s)) open_begin(s, "the player's own story start");
}

/* OPEN: from the story start to its first level start */
static void open_step(const Snap *s) {
    const SceneInfo *si = &s->si;
    if (si->mode == 0xA || si->mode == 0xB) {
        to_title("the game sent the story start back to the title");
        return;
    }
    if (!in_level_mode(si->mode)) { /* the story start's own screens (the recap of the story so far): START */
        u32 k = W.dr_n++ % PAUSE_EVERY;
        if (!W.hold_free && k < PRESS_LEN) {
            char what[48];
            snprintf(what, sizeof what, "START (story start: game mode %X)", (unsigned)si->mode);
            drive_press(DC_BTN_START, k == 0, what);
        }
        return;
    }
    if (si->demo) return;
    if (!our_story(s)) return; /* (the title's own choice, or a story that did not begin as ours) */
    if (si->ls == 4 && si->ev == -1) { /* its first level start: on to the target from here */
        drive_done();
        request(s, HOW_START);
        return;
    }
    if (si->ls == 0xF) {
        drive_done(); /* no level start seen: at its free play, as any warp */
        return;
    }
    /* A story movie of the opening (Knuckles' 450 pictures, 915 boundaries): the drive presses START, the press a
     * player makes, and the scene skip (sceneskip.h) takes it as his: it ends the movie by its own stop at the first
     * moment its rules allow. Only after the commit (the drive is past the story start), only while the platform
     * reports its save file closed (the warp's temporary save: no file of the player's is open or written), only
     * while the movie has not been asked to stop (player state 0 or 1), and only in a session that says so
     * (warp_set_movie_end, a logged command line: a recording made without it replays without it). The press comes
     * within PAUSE_EVERY boundaries of the movie being seen (the opening's counter, which the recap's presses above
     * also advance) and again every PAUSE_EVERY boundaries: the skip takes a press only after it has seen the button
     * up in that movie. A press the skip does not take reaches the game, as a player's would. The commit holds by
     * construction here (open_begin sets it; only a return to the wait for free play clears it); tests/warp_check.c
     * ("movie end") checks every other condition, each by a case that fails without it. */
    if (W.movie_end && W.committed && !W.file_open && !W.hold_free && sceneskip_movie_on() &&
        sa_rd32(SK_MV_STATE) <= 1) {
        u32 k = W.dr_n++ % PAUSE_EVERY;
        if (k >= 1 && k < 1 + PRESS_LEN) drive_press(DC_BTN_START, k == 1, "START (the story's movie)");
    }
}

/* QUIT: until the game takes the Quit (the commit), then on to the title */
static void quit_step(const Snap *s) {
    const SceneInfo *si = &s->si;
    u32 mode = si->mode;
    if (W.dr_n++ < PRESS_LEN) W.pad = DC_BTN_START; /* the press goes on */
    if (in_level_mode(mode) && !si->demo && si->ls != 0x14) {
        if (si->ls == 0x10 && !W.committed) { /* the pause menu is still up: the menu again */
            if (W.dr_n > QUIT_AGAIN) {
                if (++W.dr_quits > DRIVE_TRIES) {
                    drive_fail("the game did not take the Quit");
                    return;
                }
                drive_set(WARP_DRIVE_MENU);
            }
            return;
        }
        /* free play again: the Quit led back into the story (or was never taken), as who he was */
        if (wait_reason(s) == WARP_WAIT_FREE) {
            if (++W.calm >= CALM_FRAMES) drive_rewait();
        } else W.calm = 0;
        /* any other level state is not the Quit (before the commit: free play, a death, a restart chosen instead, a
         * load of the story; after it: the level's own teardown on the way to the title). The commit is level state
         * 0x14, which lasts through NOW SAVING (11 fields with no card, more with one), or the game leaving the level
         * modes */
        return;
    }
    if (in_level_mode(mode) && si->demo) return; /* a title demo: the title comes back after it */
    W.calm = 0;
    drive_commit(in_level_mode(mode) ? "the game took the Quit" : "the game left the story for the title");
    if (mode == 0xA) title_start(s);
    else if (mode == 0xB) to_title("the title runs: no boundary between two frames of its load");
    else if (mode == 0x10 || mode == 0x11) own_story(s);
}

static void drive_step(const Snap *s) {
    const SceneInfo *si = &s->si;
    u32 mode = si->mode;
    int title = mode == 0xA || mode == 0xB;
    W.wait = WARP_WAIT_START;
    switch (W.drive) {
    case WARP_DRIVE_QUIT: quit_step(s); return;
    case WARP_DRIVE_START: /* the story start written at the last boundary: the game takes it, or sends it back */
        if (title) to_title("the game sent the story start back to the title");
        else open_begin(s, "the story start taken");
        return;
    case WARP_DRIVE_OPEN: open_step(s); return;
    case WARP_DRIVE_TITLE: /* the title, its menus and demos are the player's; nothing written */
        if (title || (in_level_mode(mode) && si->demo)) return;
        if (mode == 9) { /* the player chose Trial over the waiting warp (a choice of his: a story start much later,
                          * after a Trial, would otherwise still be taken by a warp chosen long before) */
            wlog("warp: frame %u req %u cancelled (the player chose Trial at the title)", (unsigned)W.frame,
                 (unsigned)W.req);
            finish(W.frame, WARP_OUT_CANCELLED);
            return;
        }
        if (in_level_mode(mode) || mode == 0x10 || mode == 0x11) own_story(s);
        return;
    default: break; /* WAIT, PAUSE, MENU: in the story, before the commit */
    }
    if (!in_level_mode(mode)) { /* the game left the level without the drive's Quit (the player's own, a game over) */
        if (title || mode == 0x10 || mode == 0x11) {
            drive_set(WARP_DRIVE_QUIT);
            W.dr_n = PRESS_LEN; /* (no press of the drive's to go on) */
            quit_step(s);
        }
        return;
    }
    if (si->demo) return; /* a title demo (the player left the title idle): the drive waits for the title */
    int w = wait_reason(s);
    switch (W.drive) {
    case WARP_DRIVE_WAIT: {
        int field = si->mode == 5;
        if (w == WARP_WAIT_EXIT && s->exitreq == 3 && !field) { /* the game asks to leave: to a Chao garden instead */
            route_field(s, HOW_REDIRECT);
            return;
        }
        if (w == WARP_WAIT_FREE) {
            W.noplay = W.fcalm = 0;
            if (++W.calm >= CALM_FRAMES) {
                if (!field) {
                    route_field(s, HOW_FREE);
                    return;
                }
                drive_set(WARP_DRIVE_PAUSE);
                W.dr_tries = 0;
                drive_step(s);
                return;
            }
        } else {
            W.calm = 0;
            W.noplay++;
            if (forced_ok(s)) W.fcalm++;
            else W.fcalm = 0;
            if (W.noplay >= FORCE_FRAMES && W.fcalm >= CALM_FRAMES) { /* no free play: on to a(nother) field */
                route_field(s, HOW_FORCED);
                return;
            }
        }
        if (w != W.wait_logged) {
            wlog("warp: frame %u req %u waiting %s", (unsigned)W.frame, (unsigned)W.req, warp_wait_text(w));
            W.wait_logged = w;
        }
        break;
    }
    case WARP_DRIVE_PAUSE:
        if (si->ls == 0x10) { /* paused */
            drive_set(WARP_DRIVE_MENU);
            W.dr_tries = 0;
            break;
        }
        if (w != WARP_WAIT_FREE) { /* an event, a death or a load came first: wait again */
            drive_rewait();
            break;
        }
        if (W.dr_n % PAUSE_EVERY == 0 && ++W.dr_tries > DRIVE_TRIES) {
            drive_fail("the game did not pause");
            return;
        }
        if (W.dr_n % PAUSE_EVERY < PRESS_LEN) drive_press(DC_BTN_START, W.dr_n % PAUSE_EVERY == 0, "START (pause)");
        W.dr_n++;
        break;
    case WARP_DRIVE_MENU: {
        if (si->ls != 0x10) { /* the pause ended without the quit */
            drive_rewait();
            break;
        }
        u32 cur = rd(SA_V_PAUSE_SEL, 2), n = W.dr_n++;
        if (n >= MENU_UP && n < MENU_UP + PRESS_LEN && cur == 0)
            drive_press(DC_BTN_UP, n == MENU_UP, "UP (pause menu: Quit)");
        else if (n == MENU_OK) {
            if (cur != 0) {
                drive_press(DC_BTN_START, 1, "START (Quit)");
                drive_set(WARP_DRIVE_QUIT);
                W.calm = 0;
                W.dr_n = 1;
            } else if (++W.dr_tries >= DRIVE_TRIES) {
                drive_fail("the pause menu did not answer");
                return;
            } else W.dr_n = MENU_UP - 10; /* Up again */
        }
        break;
    }
    default: break;
    }
}

static void armed_step(const Snap *s) {
    if (drive_bound(s)) return;
    if (W.as_start) { /* another character: the drive to its story start, and on to that story's first level */
        drive_step(s);
        if (W.as_start || W.state != WARP_ARMED) return;
    }
    int w = wait_reason(s);
    if (w == WARP_WAIT_EXIT && s->exitreq == 3) {
        request(s, HOW_REDIRECT);
        return;
    }
    if (w == WARP_WAIT_FREE) {
        W.noplay = W.fcalm = 0;
        if (++W.calm >= CALM_FRAMES) {
            request(s, HOW_FREE);
            return;
        }
    } else {
        W.calm = 0;
        W.noplay++;
        if (forced_ok(s)) W.fcalm++; /* not in a one-field gap between two events */
        else W.fcalm = 0;
        if (W.noplay >= FORCE_FRAMES && W.fcalm >= CALM_FRAMES) {
            request(s, HOW_FORCED);
            return;
        }
        if (w != W.wait_logged) {
            wlog("warp: frame %u req %u waiting %s", (unsigned)W.frame, (unsigned)W.req, warp_wait_text(w));
            W.wait_logged = w;
        }
    }
    W.wait = w;
}

static void arrive(const Snap *s) {
    const SceneInfo *si = &s->si;
    u32 after = W.frame - W.req_at;
    if (W.routing) { /* the field of a routed warp: on to the target from here */
        wlog("warp: frame %u req %u route-arrived level %u act %u char %u mode %X after %u", (unsigned)W.frame,
             (unsigned)W.req, (unsigned)si->lv, (unsigned)si->act, (unsigned)s->ch, (unsigned)si->mode,
             (unsigned)after);
        W.routing = 0;
        W.routed = 1;
        W.state = WARP_ARMED;
        W.armed_at = W.frame;
        W.dlv = W.lv;
        W.dact = load_act();
        W.calm = W.noplay = W.fcalm = 0;
        W.wait = W.wait_logged = -1;
        W.neutral = 0;
        W.nwr = 0;
        return;
    }
    int other = si->act != (u32)W.dact;
    int play = si->ctrl && si->p1;
    if (other)
        wlog("warp: frame %u req %u arrived-other level %u act %u char %u mode %X after %u (target act %d)%s",
             (unsigned)W.frame, (unsigned)W.req, (unsigned)si->lv, (unsigned)si->act, (unsigned)s->ch,
             (unsigned)si->mode, (unsigned)after, W.dact, play ? "" : " (no control yet)");
    else
        wlog("warp: frame %u req %u arrived level %u act %u char %u mode %X after %u%s", (unsigned)W.frame,
             (unsigned)W.req, (unsigned)si->lv, (unsigned)si->act, (unsigned)s->ch, (unsigned)si->mode,
             (unsigned)after, play ? "" : " (no control yet)");
    finish(W.frame, other ? WARP_OUT_ARRIVED_OTHER : WARP_OUT_ARRIVED);
    /* reached means played: an arrival without control (a long intro, a scene of more than START_LATE
     * boundaries before the fight as Perfect Chaos', a new warp chosen in the scene) is followed by a
     * gameplay line once the player has control there, or a left-without line */
    W.played = play;
    W.watch_lv = si->lv;
    W.watch_act = si->act;
    W.watch_req = W.req;
    W.watch_at = W.req_at;
}

static void left_unplayed(const char *why) {
    wlog("warp: frame %u req %u left level %u act %u without gameplay%s", (unsigned)W.frame, (unsigned)W.watch_req,
         (unsigned)W.watch_lv, (unsigned)W.watch_act, why);
    W.played = 1;
}

/* after an arrival without control: the first gameplay in that level, or leaving it */
static void gameplay_step(const Snap *s) {
    const SceneInfo *si = &s->si;
    if (W.played) return;
    if (si->lv != W.watch_lv || !in_story(si)) left_unplayed("");
    else if (si->ls == 0xF && si->ctrl && si->p1 && si->ev == -1) {
        wlog("warp: frame %u req %u gameplay level %u act %u after %u", (unsigned)W.frame, (unsigned)W.watch_req,
             (unsigned)si->lv, (unsigned)si->act, (unsigned)(W.frame - W.watch_at));
        W.played = 1;
    }
}

/* The request's life (the rule; the cases follow from it). The game's level-state handler takes whatever the exit
 * request u16 holds in its next game frame, and taking it clears the word and sets the next level state in the same
 * step: our 3 gives the fade (9), or, while the game's no-fade flag (u32 0x8C7492F0, set from the end of an event that
 * changes the level to the next level start) is set, level state 0x11 or 4 at once, with no fade and so no boundary
 * for the fade's guard. The fade's end only chooses between the act change and the load; the load reads the next
 * level and act a picture later, in level state 0x11. So a request is the game's to take only while the game still
 * holds what the machine wrote, and until the change it asked for has begun. At a boundary before "began":
 *   - the level state, once it has read 0xF since the request, reads anything but 0xF, 0x10 (the pause: the handler
 *     does not run, the word waits) or the fade: the handler has taken another value (a death's 2: 6 or 8, then GAME
 *     OVER 0x12/0x13; the pause's Quit in a field or a boss, 0x14; a restart) or some code of the game moved the level
 *     state itself. (A stage's Quit, levels 0-14, 35 and 38, is not 0x14: it sets level state 0xF, the stage's door as
 *     the next level and exit request 3, and an armed warp takes it as a redirect.);
 *   - the word has not read 3 at LOST_FRAMES boundaries in a row (one boundary is spared, so that a take of ours
 *     split by a boundary between its two stores is never read as lost): something wrote over it or cleared it;
 *   - the game has left the level modes, or a title demo runs (a warp as another character, whose route legs the
 *     left-the-story cancel does not end; a plain warp is cancelled before this step).
 * Any of them: the game has taken (or dropped) another exit first. The machine withdraws what is still its own (the
 * next level and act, the word, the entrance: finish/withdraw put back the old value only where ours is still
 * there) and goes back to the armed state of the same warp: it waits for free play again (after a death: the restart;
 * the player loses the life as watching) and asks again, or, if the game has left the story, the armed warp's own
 * rules end it (a plain warp: cancelled; a warp as another character: the drive's rules at the title). The LOST_MAX-th
 * loss of one warp ends it as failed instead (a game that kept dropping it would get a request and its neutral input
 * every few seconds for ever). The exits that
 * write the word with a level of their own (a door, a goal, a boss's end, a scene's exit) keep the level state at
 * 0xF until the handler runs: seen first at a boundary they get our destination written again (the redirect below);
 * taken in the same game frame as ours they start the fade with their destination in the next level, which the
 * fade's own guard (below) writes back to ours before the load reads it. Returns 1 when the request was lost. */
#define LOST_FRAMES 2
#define LOST_MAX 3 /* the losses of one warp after which it fails (each loss needs a new free play first) */
static int request_lost(const Snap *s) {
    const SceneInfo *si = &s->si;
    if (W.began) return 0;
    if (si->ls == 0xF) W.seen_free = 1;
    W.lost_n = s->exitreq == 3 ? 0 : W.lost_n + 1;
    const char *why = !in_story(si)                                          ? "the game left the level"
                      : W.seen_free && si->ls != 0xF && si->ls != 0x10        ? "the level state left free play"
                      : W.lost_n >= LOST_FRAMES                               ? "the exit request was taken or cleared"
                                                                              : NULL;
    if (!why) return 0;
    if (++W.losts >= LOST_MAX) { /* a game that drops every request (it never happened in a run): no request again,
                                  * no neutral input every few seconds; the player is where the game put him */
        wlog("warp: frame %u req %u failed (the game took another exit first %u times: %s, level state %X, exit "
             "request %u)%s",
             (unsigned)W.frame, (unsigned)W.req, (unsigned)W.losts, why, (unsigned)si->ls, (unsigned)s->exitreq,
             ours_left() ? ": withdrawn" : "");
        finish(W.frame, WARP_OUT_FAILED);
        return 1;
    }
    wlog("warp: frame %u req %u the game took another exit first (%s: level state %X, exit request %u, game mode %X): "
         "withdrawn, the warp waits again",
         (unsigned)W.frame, (unsigned)W.req, why, (unsigned)si->ls, (unsigned)s->exitreq, (unsigned)si->mode);
    withdraw();
    W.state = WARP_ARMED;
    /* the request is asked again from wherever the game has put the player: a routed warp's second leg lost may leave
     * him in the target's own level, where only the route through a field (request) avoids the bare act change */
    W.routing = W.routed = 0;
    W.neutral = 0;
    W.armed_at = W.frame;
    W.calm = W.noplay = W.fcalm = 0;
    W.wait = W.wait_logged = -1;
    return 1;
}

/* The request's life after "began" (the same rule one step later): the request is over once the change it asked for
 * has ended, wherever the game has put the player. In the level modes, at a boundary that is not in the leg's
 * destination (its level; for a same-level leg, its act):
 *   - free play (level state 0xF) in a place that is neither the destination nor the one the request left: the change
 *     went elsewhere (the game's own destination taken at once on the no-fade path; a load that ended elsewhere);
 *   - any level state once the destination has been seen: the game has taken the player on from there by an exit of
 *     its own before the arrival (an area that hands him to the Chao garden before control comes).
 * Then the request ends at once as failed and nothing of it stays live: no redirect of the game's next exit, Cancel
 * and a new warp are taken, warp_busy() is 0 (before, it stayed in flight until REQ_TIMEOUT and rewrote the game's next
 * level change to the old destination). Its writes were read by the game's change (began): nothing to withdraw. Free
 * play in the place the request left is no end here (the change has not left it: the redirect and the timeout keep
 * their rules there). A target whose own scene played before the game took the player on was reached: the request
 * ends as arrived, watched or cut short alike, with the line of a place left without gameplay (watched for more than
 * START_LATE boundaries it arrived before it left). A field on the way is not the target: failed, as without a scene.
 * Returns 1 when the request ended. */
static int in_destination(const SceneInfo *si) {
    return W.began && in_level_mode(si->mode) && si->lv == (u32)W.dlv && (!W.same_level || si->act == (u32)W.dact);
}

static int change_ended(const Snap *s) {
    const SceneInfo *si = &s->si;
    if (!W.began || !in_level_mode(si->mode)) return 0;
    if (in_destination(si)) {
        W.seen_target = 1;
        return 0;
    }
    if (!W.seen_target && (si->ls != 0xF || (si->lv == W.from_lv && si->act == W.from_act))) return 0;
    if (landed_there() && W.scene) {
        wlog("warp: frame %u req %u left level %d act %u without gameplay (its scene led on) now level %u act %u "
             "mode %X lstate %X", (unsigned)W.frame, (unsigned)W.req, W.dlv, (unsigned)W.land_act, (unsigned)si->lv,
             (unsigned)si->act, (unsigned)si->mode, (unsigned)si->ls);
        finish(W.frame, WARP_OUT_ARRIVED);
        return 1;
    }
    wlog("warp: frame %u req %u failed (the game took the player %s) now level %u act %u mode %X lstate %X",
         (unsigned)W.frame, (unsigned)W.req, W.seen_target ? "on from the destination" : "elsewhere", (unsigned)si->lv,
         (unsigned)si->act, (unsigned)si->mode, (unsigned)si->ls);
    finish(W.frame, WARP_OUT_FAILED);
    return 1;
}

/* Landed: the last stretch of a request's life. The change has ended in the leg's destination: the level runs there
 * (level state 0xF), or starts with a scene (level state 4, an event or a movie on), and only control is waited for.
 * Nothing of the machine's is left to do in that place: a stage's door is written at the first boundary in the level
 * (door_step); the upgrades, the lives and the tails word go by the level starts, not by the request; no exit is
 * turned back to the destination from inside it. So the place is the player's from here on, however long a scene
 * holds the controls there (Perfect Chaos: 8,774 fields, 2 minutes 26 seconds at full speed), and what the machine
 * still waits for must not hold back what he does:
 *   - warp_busy() is 0: the scene skip takes his START as in any other scene (before, each press waited 120 fields for
 *     the arrival and was dropped: for the first minute of a long scene, or all of a shorter one). A press in the
 *     level's start waits for the level to run by the skip's own rule (docs/design/scene-skip.md);
 *   - in the target (not in a field on the way) a new warp is taken as in any other scene: arming it ends this request
 *     first, as arrived (warp_arm_as), and the new one waits for free play;
 *   - the badge says WARP OK from the first of these boundaries, not WARPING until the scene is over.
 * The log's arrival line stays where it was, at control or after START_LATE boundaries: a session in which the player
 * does neither has the lines it always had. Landed holds until the request ends (a scene that leads the player on
 * ends it in change_ended). */
static void landed_step(const SceneInfo *si) {
    if (!in_destination(si)) return;
    const int scene = si->ev != -1 || si->movie;
    if (!W.landed && (si->ls == 0xF || (si->ls == 4 && scene))) {
        W.landed = 1;
        if (!W.routing) W.ok_at = W.frame;
    }
    if (!W.landed) return;
    W.scene |= scene;
    W.land_act = si->act;
}

static void requested_step(const Snap *s) {
    const SceneInfo *si = &s->si;
    u32 el = W.frame - W.req_at;
    if (W.neutral) {
        if (si->ls != 0xF) W.neutral = 0;
        else W.neutral--;
    }
    /* began: the fade (or 0x11), or another level or act in the level modes (a change toward our destination never
     * leaves them before its fade) */
    if (!W.began && (si->ls == 9 || si->ls == 0x11 ||
                     (in_level_mode(si->mode) && (si->lv != W.from_lv || si->act != W.from_act)))) {
        W.began = 1;
        W.neutral = 0;
        wlog("warp: frame %u req %u level change began (level state %X)", (unsigned)W.frame, (unsigned)W.req,
             (unsigned)si->ls);
    }
    if (request_lost(s) || change_ended(s)) return;
    landed_step(si);
    /* the fade's guard: the load reads the next level and act at the fade's end (seen on the PC: a write of them in
     * the fade decides where the game goes), so an exit of the game's taken with ours, or written in the fade, would
     * send the player elsewhere while the machine counts the change as its own: in the fade of the level the request
     * left, our destination again */
    if (W.began && si->ls == 9 && in_level_mode(si->mode) && si->lv == W.from_lv && si->act == W.from_act &&
        (s->next_lv != (u32)W.dlv || s->next_act != (u32)W.dact)) {
        wlog("warp: frame %u req %u redirect (the game asked for %u,%u in the fade)", (unsigned)W.frame,
             (unsigned)W.req, (unsigned)s->next_lv, (unsigned)s->next_act);
        if (s->next_lv != (u32)W.dlv) poke_req(SA_V_NEXT_LEVEL, (u32)W.dlv, "next_level");
        if (s->next_act != (u32)W.dact) poke_req(SA_V_NEXT_ACT, (u32)W.dact, "next_act");
        if (doors_on() && warp_field_level(W.dlv) && rd(SA_V_ENTRANCE, 2) != 0) poke_req(SA_V_ENTRANCE, 0, "entrance");
        return;
    }
    if (W.began && !W.door_done && !W.routing && doors_on() && in_level_mode(si->mode) && si->lv == (u32)W.dlv &&
        warp_quit_level(W.dlv))
        door_step(s);
    int at = in_destination(si) && si->ls == 0xF;
    if (at) {
        W.in_level++;
        /* (a destination that runs was reached: a slow load and a long scene together are no "not reached") */
        if ((si->ctrl && si->p1) || W.in_level >= START_LATE || el >= REQ_TIMEOUT) {
            arrive(s);
            return;
        }
    } else if ((!W.began || si->lv != (u32)W.dlv) && s->exitreq == 3 && si->ls == 0xF && in_level_mode(si->mode) &&
               (s->next_lv != (u32)W.dlv || s->next_act != (u32)W.dact) && !si->vms && !si->movie) {
        /* the game asks for another level change on the way: the destination again */
        wlog("warp: frame %u req %u redirect (the game asked for %u,%u)", (unsigned)W.frame, (unsigned)W.req,
             (unsigned)s->next_lv, (unsigned)s->next_act);
        poke_req(SA_V_NEXT_LEVEL, (u32)W.dlv, "next_level"); /* (recorded: a withdrawal puts the game's back) */
        poke_req(SA_V_NEXT_ACT, (u32)W.dact, "next_act");
        /* (the game's exit set an entrance for its own destination) */
        if (doors_on() && warp_field_level(W.dlv) && rd(SA_V_ENTRANCE, 2) != 0) poke_req(SA_V_ENTRANCE, 0, "entrance");
        W.untouched = 0;
        return;
    }
    int untouched = s->exitreq == 3 && s->next_lv == (u32)W.dlv && s->next_act == (u32)W.dact;
    if (!W.began && si->ls == 0xF && untouched) {
        if (++W.untouched >= REJECT_FRAMES) {
            wlog("warp: frame %u req %u rejected (level state F for %u frames, request untouched): withdrawn",
                 (unsigned)W.frame, (unsigned)W.req, (unsigned)REJECT_FRAMES);
            withdraw();
            finish(W.frame, WARP_OUT_REJECTED);
            return;
        }
    } else W.untouched = 0;
    if (el >= REQ_TIMEOUT && !hang_state(si)) {
        wlog("warp: frame %u req %u failed (not reached in %u frames) now level %u act %u mode %X lstate %X%s",
             (unsigned)W.frame, (unsigned)W.req, (unsigned)el, (unsigned)si->lv, (unsigned)si->act, (unsigned)si->mode,
             (unsigned)si->ls, !W.began && ours_left() ? ": withdrawn" : "");
        finish(W.frame, WARP_OUT_FAILED); /* (a request not taken: withdrawn there) */
    }
}

static void story_step(const Snap *s) {
    u32 mode = s->si.mode;
    int entered = mode == 0x10 && (!W.have_prev || W.prev_mode != 0x10);
    if (entered) W.starts++;
    if (entered && W.starts == 1 && W.upg == UPG_NONE) W.upg = UPG_WAIT; /* the assist's moment comes after it */
    if (mode != 0x10) return;
    /* a warp as another character (warp_arm_as): the drive takes its story start (drive_step: the machine's own from
     * the title, with the title's whole write set; a player's own Adventure is left as the title made it, its
     * character decides). The story is a new one (the session's card, as the game keeps it): no restart rule. */
    if (W.state == WARP_ARMED && W.as_start) return;
    if (W.char_state == WARP_CHAR_PENDING && W.starts == 1) {
        wlog("warp: frame %u req %u char %d applied at story start (was %u)", (unsigned)W.frame, (unsigned)W.char_req,
             W.sess_char, (unsigned)s->ch);
        poke(SA_V_CHAR, 2, (u32)W.sess_char, W.char_req, "char");
        W.char_state = WARP_CHAR_APPLIED;
    } else if (entered && W.starts > 1 && W.char_state == WARP_CHAR_APPLIED) {
        wlog("warp: frame %u req %u story restarted (character %u, not written): end the session", (unsigned)W.frame,
             (unsigned)W.char_req, (unsigned)s->ch);
        W.char_state = WARP_CHAR_RESTARTED;
        if (W.state != WARP_IDLE) {
            wlog("warp: frame %u req %u cancelled (story restarted)", (unsigned)W.frame, (unsigned)W.req);
            finish(W.frame, WARP_OUT_CANCELLED);
        }
    } else if (entered)
        wlog("warp: frame %u story start (character %u)", (unsigned)W.frame, (unsigned)s->ch);
}

static void hang_step(const Snap *s) {
    const SceneInfo *si = &s->si;
    if (!hang_state(si)) {
        if (W.hung) wlog("warp: frame %u hang over (level state %X)", (unsigned)W.frame, (unsigned)si->ls);
        W.hung = 0;
        W.hang_n = 0;
        return;
    }
    if (++W.hang_n != HANG_FRAMES) return;
    W.hung = 1;
    wlog("warp: frame %u req %u hung (level state %X for %u frames) level %u act %u", (unsigned)W.frame,
         (unsigned)(W.state != WARP_IDLE ? W.req : 0), (unsigned)si->ls, (unsigned)HANG_FRAMES, (unsigned)si->lv,
         (unsigned)si->act);
    if (W.state != WARP_IDLE) finish(W.frame, WARP_OUT_HUNG);
}

/* The upgrades assist (verified on host runs): a character's upgrade flags are bytes of the story's
 * event-flag array (warp_upgrades.c), which the player-work init turns into the player's upgrade bits
 * whenever the player object is created (the first level, every level load, every death restart). Each
 * is written exactly 1 (the save packer keeps a flag only if its byte is 1) at a boundary where the game
 * mode is 4/5, the level state is 4 (level start) and no player exists yet (u32 0x8C78C5A8 = 0): after
 * the save-record unpacker has rewritten the whole array (a poke at the story start is lost two fields
 * later) and after the story-start location chooser (Gamma's Jet Booster set earlier starts him in the
 * Egg Carrier), and two or more fields before the player is created. Every level load, death restart
 * and story start passes that moment; a direct same-level warp does not (request() routes it).
 *
 * WARP_UPG_ONCE (upgrades_give): the session character's rows, once per session, at the first such
 * moment after the first story start. Fallback, if a player exists before that moment: at the first
 * free play (the bits then come with the next level load or death). Never after a story restart.
 *
 * WARP_UPG_WARPED (upgrades_level): from the boundary after the session's first request on (W.warped,
 * set at the end of warp_boundary, after this step) and only while the platform reports its save file
 * closed (warp_set_file_open: the play app closes it after that request, once a save of the player's under
 * way has ended), at every such moment, the rows of the character played that do not read their value yet;
 * nothing before. So no flag written here is in RAM while the player's file can still be written. */
static void upgrades_give(const Snap *s, const char *how) {
    int ch = upg_char(s), n = 0;
    for (const WarpUpgrade *u = g_warp_upgrades; u->ch != 0xFF; u++) {
        if (u->ch != (u32)ch) continue;
        char why[48];
        snprintf(why, sizeof why, "upgrade:%s", u->name ? u->name : "?");
        poke(u->addr, u->size, u->bits, 0, why); /* even if it reads 1 already: the old value is logged */
        n++;
    }
    wlog("warp: frame %u upgrades applied char %d (%s, %d writes)", (unsigned)W.frame, ch, how, n);
    W.upg = UPG_DONE;
}

static void upgrades_level(const Snap *s) {
    int ch = upg_char(s), n = 0;
    for (const WarpUpgrade *u = g_warp_upgrades; u->ch != 0xFF; u++) {
        if (u->ch != (u32)ch || rd(u->addr, u->size) == u->bits) continue;
        char why[48];
        snprintf(why, sizeof why, "upgrade:%s", u->name ? u->name : "?");
        poke(u->addr, u->size, u->bits, 0, why);
        n++;
    }
    if (n) wlog("warp: frame %u upgrades applied char %d (level, %d writes)", (unsigned)W.frame, ch, n);
}

/* The tails setting at the upgrades' moment (a level start, no player yet: after the save-record unpacker and
 * before the player loader's follower check). Twinkle Park's and Lost World's stage code and the follower loader
 * clear the word, so it is written at every such moment, not once. Our 1 seen gone (0) is forgotten, so a 1 the game
 * writes itself later (Twinkle Park act 0's story condition) is never cleared by the switch back. */
static void tails_step(const Snap *s) {
    u32 word = rd(SA_V_NO_FOLLOWER, 4);
    if (word == 0) W.tails_wrote = 0;
    if (s->si.ls != 4 || rd(SA_V_PLAYER1, 4) != 0) return;
    if (W.no_tails) {
        if (s->ch == 0 && word == 0) { /* Sonic: only he has a follower to send home */
            poke(SA_V_NO_FOLLOWER, 4, 1, 0, "option:tails_home");
            W.tails_wrote = 1;
        }
    } else if (W.tails_wrote && word == 1) { /* switched back: our 1 out, once; the game decides again */
        poke(SA_V_NO_FOLLOWER, 4, 0, 0, "option:tails_follows");
        W.tails_wrote = 0;
    }
}

/* The boss rings setting. The game's own check at a level load (8C04E3AA) puts the ring count to 0 for the levels up to
 * 14, Twinkle Circuit and Sand Hill and leaves it for the bosses (levels 15 to 25); the level state becomes 4 in the
 * same game frame. This is that check for the bosses, at the first boundary after it: level state 4, no player yet (he
 * is made in a later game frame), nothing of the boss's own has run. Once a level start and only while the count is the
 * one the player brought, so rings a boss gives itself (Super Sonic's 50, given by Perfect Chaos' program when the
 * fight begins) are never touched. A change of act inside a boss keeps the player object and is no level start; after a
 * death or a restart the game has put the count to 0 itself. */
static void boss_rings_step(const Snap *s) {
    const u32 rings = rd(SA_V_RINGS, 2);
    if (s->si.ls != 4 || rd(SA_V_PLAYER1, 4) != 0) {
        W.ring_known = 1;
        W.ring_before = rings;
        W.ring_done = 0;
        return;
    }
    if (!W.ring_known || W.ring_done) return;
    W.ring_done = 1;
    if (s->si.lv >= SA_LEVEL_BOSS_FIRST && s->si.lv <= SA_LEVEL_BOSS_LAST && rings != 0 && rings == W.ring_before)
        poke(SA_V_RINGS, 2, 0, 0, "option:boss_rings");
}

static void assist_step(const Snap *s) {
    const SceneInfo *si = &s->si;
    if (!in_story(si)) return; /* menus, loads between modes, the title's attract demos: no assist writes */
    if (W.lives && s->lives < LIVES_MIN) poke(SA_V_LIVES, 1, LIVES_MIN, 0, "lives");
    if (W.upgrades == WARP_UPG_ONCE && W.char_state != WARP_CHAR_RESTARTED) {
        u32 player = rd(SA_V_PLAYER1, 4);
        if (W.upg == UPG_WAIT) {
            if (si->ls == 4 && player == 0) upgrades_give(s, "start");
            else if (player != 0) W.upg = UPG_FALLBACK;
        }
        if (W.upg == UPG_FALLBACK && si->ls == 0xF && si->ctrl && si->p1 && si->ev == -1) upgrades_give(s, "free");
    }
    /* no restarted-story test: the character is read at each level start */
    if (W.upgrades == WARP_UPG_WARPED && W.warped && !W.file_open && si->ls == 4 && rd(SA_V_PLAYER1, 4) == 0)
        upgrades_level(s);
    /* The follower setting (warp.h): event flag 0x48 at the upgrades' moment, a level start before the player
     * exists. After the save-record unpacker (a write at the story start is lost two fields later) and before the
     * player loader asks for the follower (the check reads the flag when player 1 is made), so the act starting
     * now already has him. The flag stays set (nothing in the six slow acts clears it): one poke a session. */
    if (W.follower && si->ls == 4 && rd(SA_V_PLAYER1, 4) == 0 && rd(SA_V_EF_STORY_SONIC, 1) != 1)
        poke(SA_V_EF_STORY_SONIC, 1, 1, 0, "follower:story_flag_48");
    /* The tails setting (warp.h): nothing is read while it is at the game's behaviour and no 1 of ours is left. */
    if (W.no_tails || W.tails_wrote) tails_step(s);
    if (W.boss_rings) boss_rings_step(s); /* off: nothing read, nothing written */
}

void warp_boundary(u32 frame) {
    if (!W.on || W.ended) return;
    W.frame = frame;
    W.nov = 0;
    W.pad = 0; /* the drive's press of the next field, if any, is set below */
    Snap s;
    snap(&s);
    story_step(&s);
    if (W.as_start) {
        /* the warp as another character waits through the title and its demos for the story start */
    } else if (left_story_mode(s.si.mode) && W.state != WARP_IDLE) {
        wlog("warp: frame %u req %u cancelled (left the story: mode %X)", (unsigned)frame, (unsigned)W.req,
             (unsigned)s.si.mode);
        finish(frame, WARP_OUT_CANCELLED);
    } else if (s.si.demo && W.state != WARP_IDLE) { /* the title's attract demo: not the player's story */
        wlog("warp: frame %u req %u cancelled (attract demo: mode %X level %u act %u)", (unsigned)frame,
             (unsigned)W.req, (unsigned)s.si.mode, (unsigned)s.si.lv, (unsigned)s.si.act);
        finish(frame, WARP_OUT_CANCELLED);
    }
    hang_step(&s);
    if (W.state != WARP_REQUESTED) gameplay_step(&s);
    if (W.state == WARP_ARMED) armed_step(&s);
    else if (W.state == WARP_REQUESTED) requested_step(&s);
    place_step(&s);
    assist_step(&s);
    W.prev_mode = s.si.mode;
    W.have_prev = 1;
    /* the latch, last and after assist_step: the boundary of the first request writes no upgrade flag; the play
     * app asks to close its save file at this boundary (when it sees warped) and reports it closed
     * (warp_set_file_open) before the upgrades start */
    /* also a warp as another character from its arming on (the save file is closed before the quit to the title and
     * the story start, which the game saves) */
    if (W.state == WARP_REQUESTED || W.as_start || W.as_used) W.warped = 1;
    W.cpu_set = 0; /* (the platform gives the SH-4's position again before the next boundary) */
}

int warp_apply_logged(u32 addr, int size, u32 val, u32 old) {
    if ((size != 1 && size != 2 && size != 4) || (addr & (u32)(size - 1)) || (addr & 0x1C000000u) != 0x0C000000u ||
        addr >= 0xE0000000u)
        return 0;
    int ok = sa_rd(addr, size) == old;
    sa_write(addr, size, val);
    return ok;
}

void warp_status(WarpStatus *o) {
    memset(o, 0, sizeof *o);
    o->state = W.state;
    o->req = W.req;
    o->lv = W.lv;
    o->act = W.act;
    o->as = W.state != WARP_IDLE ? W.as : -1;
    /* (the machine's phase after the story start, OPEN, is reported as START: "starting that story") */
    /* (a route leg of the drive, a request to a Chao garden, keeps its phase: WAIT with routing) */
    o->drive = W.state == WARP_IDLE || !W.as_start ? WARP_DRIVE_NONE
               : W.drive == WARP_DRIVE_OPEN        ? WARP_DRIVE_START
                                                   : W.drive;
    o->pad = W.pad;
    /* the drive's presses replace the player's input (from the pause to the request), except at the title with the
     * player's buttons and after a phase's limit has given them back */
    int held = o->drive > WARP_DRIVE_WAIT && o->drive != WARP_DRIVE_TITLE;
    o->drive_input = held && !W.hold_free;
    o->drive_free = held && W.hold_free;
    o->routing = W.routing;
    o->landed = landed_there();
    o->drive_failed = W.state == WARP_IDLE && W.outcome == WARP_OUT_FAILED ? W.dr_failed : 0;
    o->failed_taken = W.state == WARP_IDLE && W.outcome == WARP_OUT_FAILED && W.taken ? W.taken - 1 : -1;
    o->wait = W.state == WARP_ARMED ? W.wait : WARP_WAIT_NONE;
    o->waited = W.state == WARP_ARMED && W.frame > W.armed_at ? W.frame - W.armed_at : 0;
    o->outcome = W.outcome;
    o->outcome_frame = W.outcome_frame;
    o->outcome_seq = W.outcome_seq;
    o->char_state = W.char_state;
    o->story_char = W.sess_char;
    o->game_char = (int)sa_rd16(SA_V_CHAR);
    o->lives = W.lives;
    o->upgrades = W.upgrades;
    o->follower = W.follower;
    o->tails_follows = !W.no_tails;
    o->boss_rings = W.boss_rings;
    o->warped = W.warped;
    o->extras = W.extras;
    o->hung = W.hung;
    o->neutral = W.neutral;
    o->frame = W.frame;
    o->pokes = W.pokes;
    o->ended = W.ended;
    o->played = W.played;
    o->demo = in_level_mode(sa_rd32(SA_V_GAMEMODE)) && sa_rd32(SA_V_DEMO) != 0;
    /* not in the GAME STUCK state either: a menu warp armed in a hung level would wait for ever
     * (the bot forces its requests out of a level start, so its chains keep going) */
    o->on = W.on;
    o->bot = W.bot;
    o->mode = sa_rd32(SA_V_GAMEMODE);
    o->can_arm = warp_why(o) == WARP_WHY_OK;
}

int warp_why(const WarpStatus *s) {
    if (!s->on) return WARP_WHY_OFF;
    if (s->ended) return WARP_WHY_ENDED;
    if (s->char_state == WARP_CHAR_RESTARTED) return WARP_WHY_RESTARTED;
    if (s->state != WARP_IDLE && !s->landed) return WARP_WHY_BUSY;
    if (s->char_state == WARP_CHAR_PENDING) return WARP_WHY_CHAR_PENDING;
    if (s->hung && !s->bot) return WARP_WHY_HUNG;
    if (!in_level_mode(s->mode)) {
        switch (s->mode) {
        case 1: case 8: return WARP_WHY_STARTING;                    /* the logos, the opening movie */
        case 0xA: case 0xB: return WARP_WHY_MENUS;                   /* the title and its menus */
        case 9: return WARP_WHY_TRIAL;
        case 0x10: case 0x11: return WARP_WHY_STORY_START;           /* a story's start, its recap */
        default: return WARP_WHY_BETWEEN;
        }
    }
    if (s->demo) return WARP_WHY_DEMO;
    return WARP_WHY_OK;
}

int warp_why_refused(int ref, const WarpStatus *s) {
    switch (ref) {
    case WARP_REF_OK: return WARP_WHY_OK;
    case WARP_REF_BUSY: return WARP_WHY_BUSY;
    case WARP_REF_NOT_STORY: { /* where the game is; a refusal the status no longer explains reads as between */
        int w = s ? warp_why(s) : WARP_WHY_OK;
        return w >= WARP_WHY_STARTING && w <= WARP_WHY_DEMO ? w : WARP_WHY_BETWEEN;
    }
    case WARP_REF_NOT_OFFERED: return WARP_WHY_NOT_OFFERED;
    case WARP_REF_CHAR_PENDING: return WARP_WHY_CHAR_PENDING;
    case WARP_REF_RESTARTED: return WARP_WHY_RESTARTED;
    case WARP_REF_THERE: return WARP_WHY_THERE;
    case WARP_REF_ENDED: return WARP_WHY_ENDED;
    case WARP_REF_HUNG: return WARP_WHY_HUNG;
    default: return WARP_WHY_OTHER;
    }
}

const char *warp_why_text(int why) {
    static const char *const t[WARP_WHY_N] = {
        [WARP_WHY_OK] = "",
        [WARP_WHY_OFF] = "Warps are not available in this session.",
        [WARP_WHY_ENDED] = "Warps are over until you start the game again.",
        [WARP_WHY_RESTARTED] = "Warps are over until you start the game again.",
        [WARP_WHY_BUSY] = "A warp is already under way.",
        [WARP_WHY_CHAR_PENDING] = "The character you chose takes over when the story starts: start it, then warp.",
        [WARP_WHY_HUNG] = "The game is stuck in a level start or load. Hold START and SELECT for 2 s to quit.",
        [WARP_WHY_STARTING] = "The game is still starting: warps work once you play in a level or a field.",
        [WARP_WHY_MENUS] = "You are in the game's menus: start or continue a story (Adventure), then warp from a "
                           "level or a field.",
        [WARP_WHY_TRIAL] = "Warps work in Adventure only, not in Trial.",
        [WARP_WHY_STORY_START] = "A story is starting: warps work once you can move in a level or a field.",
        [WARP_WHY_BETWEEN] = "The game is loading or between levels: warps work once you can move in a level or a "
                             "field.",
        [WARP_WHY_DEMO] = "A title-screen demo is playing: no warps here.",
        [WARP_WHY_NOT_OFFERED] = "This character cannot warp there.",
        [WARP_WHY_THERE] = "You are already there.",
        [WARP_WHY_OTHER] = "The warp cannot start now. Try again from a level or a field.",
    };
    return why >= 0 && why < WARP_WHY_N && t[why] ? t[why] : t[WARP_WHY_OTHER];
}

int warp_busy(void) {
    if (sa_rd32(SA_V_GAMEMODE) == 0x10) return 1;
    if (!W.on) return 0;
    if (W.state == WARP_REQUESTED) return !W.landed; /* landed: only control is waited for (landed_step) */
    if (W.neutral) return 1;
    /* its drive presses the buttons (not at the title with the player's buttons, nor once a limit gave them back) */
    return W.state == WARP_ARMED && W.as_start && W.drive > WARP_DRIVE_WAIT && W.drive != WARP_DRIVE_TITLE &&
           !W.hold_free;
}

int warp_status_line(char *buf, int n) {
    static const char *const st[] = {"idle", "armed", "requested"};
    static const char *const ch[] = {"none", "pending", "applied", "restarted"};
    if (!buf || n <= 0) return 0;
    return snprintf(buf, (size_t)n, "warp state %s req %u target %d,%d%s wait %s outcome %d char %s %d lives %d hung %d"
                    " pokes %u frame %u", st[W.state % 3], (unsigned)W.req, W.lv, W.act, W.routing ? " (routing)" : "",
                    W.state == WARP_ARMED ? warp_wait_text(W.wait) : "-", W.outcome, ch[W.char_state % 4], W.sess_char,
                    W.lives, W.hung, (unsigned)W.pokes, (unsigned)W.frame);
}

const char *warp_badge(void) {
    if (W.hung) return "GAME STUCK";
    if (W.char_state == WARP_CHAR_RESTARTED) return "STORY RESTARTED";
    if (W.state == WARP_ARMED) return "WARP WAIT";
    if (W.state == WARP_REQUESTED && !landed_there()) return "WARPING";
    /* once, from the boundary the target was reached (landed_step), whatever scene still holds the arrival line back */
    if (W.state == WARP_REQUESTED ||
        (W.outcome_seq && (W.outcome == WARP_OUT_ARRIVED || W.outcome == WARP_OUT_ARRIVED_OTHER)))
        return W.frame - W.ok_at < BADGE_OK ? "WARP OK" : "";
    u32 since = W.frame - W.outcome_frame;
    if (W.outcome_seq && W.outcome == WARP_OUT_REJECTED && since < BADGE_BAD) return "WARP REJECTED";
    if (W.outcome_seq && W.outcome == WARP_OUT_FAILED && since < BADGE_BAD) return "WARP FAILED";
    return "";
}

/* ---- command lines (shadow check) ----------------------------------------------------- */

static int via_code(const char *w) {
    if (!strcmp(w, "menu")) return WARP_VIA_MENU;
    if (!strcmp(w, "script")) return WARP_VIA_SCRIPT;
    if (!strcmp(w, "bot")) return WARP_VIA_BOT;
    return -1;
}

int warp_command_line(const char *line, u32 *frame) {
    unsigned fr, req;
    int n = 0;
    if (sscanf(line, "warp: frame %u %n", &fr, &n) != 1 || !n) return 0;
    const char *p = line + n;
    int m = 0;
    if (sscanf(p, "req %u %n", &req, &m) == 1 && m) {
        const char *q = p + m;
        int ch;
        if (sscanf(q, "char %d", &ch) == 1 && (strstr(q, ") chosen") || strstr(q, " chosen (") || strstr(q, " refused (")))
            goto yes;
        if (!strncmp(q, "armed level ", 12) || !strncmp(q, "refused level ", 14) ||
            !strncmp(q, "cancelled by command", 20) || !strncmp(q, "cancel ignored", 14))
            goto yes;
        return 0;
    }
    if (!strncmp(p, "lives refill o", 14) || !strncmp(p, "extras o", 8) || !strncmp(p, "upgrades on", 11) ||
        !strncmp(p, "upgrades off", 12) || !strncmp(p, "upgrades after", 14) || !strncmp(p, "end session", 11) ||
        !strncmp(p, "bot mode o", 10) || !strncmp(p, "follower on", 11) || !strncmp(p, "follower off", 12) ||
        !strncmp(p, "tails follows on", 16) || !strncmp(p, "tails follows off", 17) ||
        !strncmp(p, "boss rings reset o", 18) || !strncmp(p, "save file o", 11) ||
        !strncmp(p, "save file closed", 16) || !strncmp(p, "movie end on", 12) || !strncmp(p, "movie end off", 13))
        goto yes;
    return 0;
yes:
    if (frame) *frame = fr;
    return 1;
}

void warp_feed_command(const char *line) {
    unsigned fr, req;
    int n = 0;
    if (sscanf(line, "warp: frame %u %n", &fr, &n) != 1 || !n) return;
    const char *p = line + n;
    int m = 0, ch, lv, act;
    char vw[16];
    if (sscanf(p, "req %u %n", &req, &m) == 1 && m) {
        const char *q = p + m;
        if (sscanf(q, "char %d", &ch) == 1) { warp_set_story_char(fr, ch); return; }
        const char *v = strstr(q, " via ");
        if ((sscanf(q, "armed level %d act %d", &lv, &act) == 2 || sscanf(q, "refused level %d act %d", &lv, &act) == 2) &&
            v && sscanf(v, " via %15s", vw) == 1) {
            int via = via_code(vw);
            if (via < 0) return;
            if (!strncmp(v + 5 + strlen(vw), " direct", 7)) via |= WARP_VIA_DIRECT;
            const char *a = strstr(v, " as "); /* warp_arm_as: the line's last words */
            int as = -1;
            if (a && sscanf(a, " as %d", &as) != 1) as = -1;
            arm(fr, lv, act, as, via, strstr(v, " place") != NULL);
            return;
        }
        if (!strncmp(q, "cancelled by command", 20) || !strncmp(q, "cancel ignored", 14)) warp_cancel(fr);
        return;
    }
    if (!strncmp(p, "lives refill on", 15)) warp_set_lives(1);
    else if (!strncmp(p, "lives refill off", 16)) warp_set_lives(0);
    else if (!strncmp(p, "extras on", 9)) warp_set_extras(1);
    else if (!strncmp(p, "extras off", 10)) warp_set_extras(0);
    else if (!strncmp(p, "upgrades on", 11)) warp_set_upgrades(1);
    else if (!strncmp(p, "upgrades off", 12)) warp_set_upgrades(0);
    else if (!strncmp(p, "upgrades after", 14)) warp_set_upgrades(WARP_UPG_WARPED);
    else if (!strncmp(p, "end session", 11)) warp_end(fr);
    else if (!strncmp(p, "bot mode on", 11)) warp_set_bot_mode(1);
    else if (!strncmp(p, "bot mode off", 12)) warp_set_bot_mode(0);
    else if (!strncmp(p, "follower on", 11)) warp_set_follower(1);
    else if (!strncmp(p, "follower off", 12)) warp_set_follower(0);
    else if (!strncmp(p, "tails follows on", 16)) warp_set_tails(1);
    else if (!strncmp(p, "tails follows off", 17)) warp_set_tails(0);
    else if (!strncmp(p, "boss rings reset on", 19)) warp_set_boss_rings(1);
    else if (!strncmp(p, "boss rings reset off", 20)) warp_set_boss_rings(0);
    else if (!strncmp(p, "save file open", 14)) warp_set_file_open(1);
    else if (!strncmp(p, "save file closed", 16)) warp_set_file_open(0);
    else if (!strncmp(p, "movie end on", 12)) warp_set_movie_end(1);
    else if (!strncmp(p, "movie end off", 13)) warp_set_movie_end(0);
}

/* ---- scripted commands ------------------------------------------------------------------ */

enum { SC_CHAR, SC_WARP, SC_WARPD, SC_MENU_WARP, SC_CANCEL, SC_LIVES, SC_EXTRAS, SC_UPGRADES, SC_FOLLOWER, SC_TAILS,
       SC_BOSSRINGS, SC_BTN, SC_SKIP, SC_END };

int warp_script_parse(WarpScript *s, const char *text) {
    memset(s, 0, sizeof *s);
    const char *p = text;
    while (p && *p) {
        while (*p == ';' || *p == ' ') p++;
        if (!*p) break;
        if (s->n >= WARP_SCRIPT_MAX) return -1;
        char *e;
        unsigned long f = strtoul(p, &e, 10);
        if (e == p || *e != ':') return -1;
        p = e + 1;
        while (*p == ' ') p++;
        WarpScriptCmd *c = &s->cmd[s->n];
        c->frame = (u32)f;
        int a = 0, b = 0, cc = -1, k = -1, used = 0;
        if (sscanf(p, "char %d%n", &a, &used) == 1) k = SC_CHAR;
        else if (sscanf(p, "warpd %d,%d,%d%n", &a, &b, &cc, &used) == 3) k = SC_WARPD;
        else if (sscanf(p, "warp %d,%d,%d%n", &a, &b, &cc, &used) == 3) k = SC_WARP;
        else if (sscanf(p, "menu %d,%d,%d%n", &a, &b, &cc, &used) == 3) k = SC_MENU_WARP;
        else if ((cc = -1, sscanf(p, "warpd %d,%d%n", &a, &b, &used) == 2)) k = SC_WARPD;
        else if (sscanf(p, "warp %d,%d%n", &a, &b, &used) == 2) k = SC_WARP;
        else if (sscanf(p, "menu %d,%d%n", &a, &b, &used) == 2) k = SC_MENU_WARP;
        else if (!strncmp(p, "cancel", 6)) { k = SC_CANCEL; used = 6; }
        else if (sscanf(p, "lives %d%n", &a, &used) == 1) k = SC_LIVES;
        else if (sscanf(p, "extras %d%n", &a, &used) == 1) k = SC_EXTRAS;
        else if (sscanf(p, "upgrades %d%n", &a, &used) == 1) k = SC_UPGRADES;
        else if (sscanf(p, "follower %d%n", &a, &used) == 1) k = SC_FOLLOWER;
        else if (sscanf(p, "tails %d%n", &a, &used) == 1) k = SC_TAILS;
        else if (sscanf(p, "bossrings %d%n", &a, &used) == 1) k = SC_BOSSRINGS;
        else if (sscanf(p, "btn %x,%d%n", (unsigned *)&a, &b, &used) == 2) k = SC_BTN;
        else if (!strncmp(p, "end", 3)) { k = SC_END; used = 3; }
        else if (!strncmp(p, "skip", 4)) { k = SC_SKIP; used = 4; }
        if (k < 0) return -1;
        p += used;
        while (*p == ' ') p++;
        if (*p && *p != ';') return -1;
        c->kind = k;
        c->a = a;
        c->b = b;
        c->c = cc;
        s->n++;
    }
    /* stable order by frame */
    for (int i = 1; i < s->n; i++) {
        WarpScriptCmd t = s->cmd[i];
        int j = i - 1;
        while (j >= 0 && s->cmd[j].frame > t.frame) { s->cmd[j + 1] = s->cmd[j]; j--; }
        s->cmd[j + 1] = t;
    }
    return s->n;
}

int warp_script_run(WarpScript *s, u32 frame) {
    int end = 0;
    while (s->i < s->n && s->cmd[s->i].frame < frame) s->i++; /* missed frames (should not happen) */
    while (s->i < s->n && s->cmd[s->i].frame == frame) {
        WarpScriptCmd *c = &s->cmd[s->i++];
        switch (c->kind) {
        case SC_CHAR: warp_set_story_char(frame, c->a); break;
        case SC_WARP: warp_arm_as(frame, c->a, c->b, c->c, WARP_VIA_SCRIPT); break;
        case SC_WARPD: warp_arm_as(frame, c->a, c->b, c->c, WARP_VIA_SCRIPT | WARP_VIA_DIRECT); break;
        case SC_MENU_WARP: warp_arm_as(frame, c->a, c->b, c->c, WARP_VIA_MENU); break;
        case SC_CANCEL: warp_cancel(frame); break;
        case SC_LIVES: warp_set_lives(c->a); break;
        case SC_EXTRAS: warp_set_extras(c->a); break;
        case SC_UPGRADES: warp_set_upgrades(c->a); break;
        case SC_FOLLOWER: warp_set_follower(c->a); break;
        case SC_TAILS: warp_set_tails(c->a); break;
        case SC_BOSSRINGS: warp_set_boss_rings(c->a); break;
        case SC_BTN: s->btn = (u32)c->a; s->btn_until = frame + (u32)(c->b > 0 ? c->b : 0); break;
        case SC_SKIP: s->skip_at = frame + 1u; break;
        case SC_END: warp_end(frame); end = 1; break;
        }
    }
    return end;
}

u32 warp_script_buttons(const WarpScript *s, u32 frame) { return frame < s->btn_until ? s->btn : 0; }

int warp_script_skip(const WarpScript *s, u32 frame) { return s->skip_at == frame + 1u; }

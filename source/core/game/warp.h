#pragma once
/* The warp machine. It takes Sonic Adventure to a chosen level
 * and act with the game's own level change, writes the session character at
 * the story start, keeps the lives up and gives the upgrades (the assists),
 * from guest RAM and boundary counts alone (no host time, no I/O), so a
 * session replays exactly from its log.
 *
 * Shared by the 3DS Menu (the play app's menu commands), the
 * host runner (SA_WARP_SCRIPT, SA_WARP_SHADOW) and the host warp bot
 * (warpbot.c).
 *
 * Boundary N = after the N-th field ran (dc_stats()->frames == N), before
 * field N+1; every log line's "frame N" is that number. In each iteration:
 *   1. checks of boundary N (hash:, replay check:, arrival checks, scene),
 *      all before any write of this boundary;
 *   2. warp_boundary(N): the machine's writes (or, in a replay, the logged
 *      pokes of frame N: warp_apply_logged, in log order);
 *   3. the input phase of field N+1: commands (warp_arm, warp_cancel,
 *      warp_set_story_char, warp_set_lives, ...) carry frame N; a command
 *      is acted on from boundary N+1 on. Commands never write RAM.
 * Then dc_set_input() and dc_run_frame().
 *
 * Every write goes through the poke callback and sa_write() (sawarp.h), and
 * every write and decision is a log line handed to log_cb, complete and
 * without a newline:
 *   poke: frame N w16 8C749302 0005 old 001A req 3 next_level
 *   warp: frame N req 3 armed level 5 act 2 char 3 at 26,1 mode 5 lstate F event -1 via menu
 *   warp: frame N req 3 request level 5 act 2 how free
 *   warp: frame N req 3 arrived level 5 act 2 char 3 mode 4 after 241
 * (the full list is in warp.c). The platform writes them verbatim into the
 * session log (the replay file) and nothing else in it may start with
 * "warp:" or "poke:". The poke callback runs just before each write, with
 * the state still unwritten (a forced hash before a request's first poke
 * goes there); it must not log the poke itself. */
#include "core/types.h"

/* Called just before a write: boundary, guest address, size (1, 2, 4), new
 * value, the value it replaces, request number (0 = an assist) and what it
 * is ("char", "next_level", "next_act", "exit_req", "entrance", "prev_level",
 * "prev_act", "lives", "upgrade:...", "withdraw:..."). In dry mode the write
 * does not happen. */
typedef void (*WarpPokeFn)(u32 frame, u32 addr, int size, u32 val, u32 old, u32 req, const char *why);
/* One complete log line, without a newline. */
typedef void (*WarpLogFn)(const char *line);

/* dry: compute and log every poke without writing it (the host's shadow
 * check against a replayed log, SA_WARP_SHADOW). Resets everything: no
 * session character, lives refill off, extras off, upgrades off. */
void warp_init(WarpPokeFn poke_cb, WarpLogFn log_cb, int dry);

/* Command sources (warp_arm's via; logged as "via menu|script|bot"). A
 * menu warp must be offered to the character (warp_targets.h); a script or
 * the bot may ask for any level. WARP_VIA_DIRECT (with a script or the bot)
 * makes a same-level warp directly instead of through a field. */
enum { WARP_VIA_MENU = 0, WARP_VIA_SCRIPT = 1, WARP_VIA_BOT = 2, WARP_VIA_MASK = 3, WARP_VIA_DIRECT = 0x10 };

/* The session character (sawarp.h ids), written at the first story start
 * (game mode 0x10), before the game's ChangeCharacter(GetCharacter()) runs.
 * Never written at a later story start: that is a story restarted after
 * GAME OVER, Quit or an ending (a continued story; warps are refused from
 * then on: end the session). Returns 0, or a WARP_REF_* code. */
int warp_set_story_char(u32 frame, int ch);
/* Arm a warp to level lv act act. Returns the request number (> 0), or
 * -WARP_REF_* when refused (busy, not in a story or in a title demo, not
 * offered, a menu warp while the game is stuck, ...; logged). */
int warp_arm(u32 frame, int lv, int act, int via);
/* The same, played as character ch (sawarp.h ids; -1: the game's own, as warp_arm). A menu warp must be offered to
 * ch. The armed (or refused) line ends in " as C". When ch is not the game's character the warp goes through a story
 * start of ch (the game loads a character's motions and textures only there, in ChangeCharacter: a write at a level
 * change skips them, and Big hangs), and the machine takes the game there by itself (WarpStatus.drive, warp.c
 * "the drive"): from an action stage, a boss or a sub-game it first warps to a Chao garden; in a field (or the
 * garden) at free play it presses START, Up and START (pause, Quit; the game saves and goes to the title); at the
 * title's first boundary it writes ch (u16 0x8C749308, poke "char_as") and game mode 0x10 (u32 0x8C7608B0, poke
 * "story_start"), as the title's Adventure does; ch's story starts from the card the game holds, and at its first
 * level start, before its opening scenes, the warp is requested ("how start"). The presses replace the player's
 * input from the pause on (WarpStatus.drive_input, pad) and are lines ("press START (pause)", ...). It can be
 * cancelled until the pause. A player who quits and starts Adventure by themselves gets the same story start (the
 * character is then written at game mode 0x10, line "char C applied at story start"). Leaving the story and the
 * title's demos do not cancel it.
 * The latch WarpStatus.warped is set at the boundary after the arming (the play app closes its save file there,
 * before the quit and the story start, which the game saves), and the upgrades assist follows the character
 * played. */
int warp_arm_as(u32 frame, int lv, int act, int ch, int via);
/* WarpStatus.drive: WAIT for free play in a field (or warping to one), PAUSE pressing START, MENU choosing Quit,
 * QUIT on the way to the title, START the story start (until the request at its first level start). WARP_DRIVE_OPEN
 * only in WarpStatus.drive_failed: the story had started, the drive gave up in its opening (WarpStatus.drive says
 * WARP_DRIVE_START while the opening runs) */
enum {
    WARP_DRIVE_NONE,
    WARP_DRIVE_WAIT,
    WARP_DRIVE_PAUSE,
    WARP_DRIVE_MENU,
    WARP_DRIVE_QUIT,
    WARP_DRIVE_START,
    WARP_DRIVE_OPEN
};
/* Cancel an armed warp (one already requested in the game is in flight and
 * cannot be cancelled; logged as ignored). */
void warp_cancel(u32 frame);
/* Once per boundary (after the checks of that boundary). */
void warp_boundary(u32 frame);
/* Lives refill (an assist): lives (s8 0x8C752B20) back to 4 when below, in
 * game modes 4/5 (never in the title's attract demos). The host's scripted
 * sessions turn it on at boot; the 3DS Menu's Lives row turns it on and
 * off. Logged with the frame of the last boundary. */
void warp_set_lives(int on);
/* Upgrades assist (warp_upgrades.c: the confirmed upgrade flags of a
 * character), never in a demo. Three modes:
 *   WARP_UPG_OFF     nothing (warp_init's default);
 *   WARP_UPG_ONCE    the session character's flags, once per session, just
 *                    before the first player object of the story is created
 *                    (fallback: the first free play); never after a story
 *                    restart. The host's scripted sessions;
 *   WARP_UPG_WARPED  from the boundary after the session's first request
 *                    (WarpStatus.warped) on, at every level start without a
 *                    player object, the flags of the character played that
 *                    are not set yet; nothing before that request. The play
 *                    app (playwarp.c), whose save file is closed for the
 *                    session at that request.
 * Logged as "upgrades off", "upgrades on", "upgrades after the first warp";
 * any other value counts as WARP_UPG_ONCE. */
enum { WARP_UPG_OFF, WARP_UPG_ONCE, WARP_UPG_WARPED };
void warp_set_upgrades(int mode);
/* The extras setting: warp_targets also offers the extra entries (warp_targets.h). */
void warp_set_extras(int on);
/* The end of a run (a host script's `end`; logged; nothing is written afterwards). */
void warp_end(u32 frame);
/* The warp bot's behaviour (host): a forced request also from a level stuck
 * in its start (level state 4), as the bot did to move on along a chain. */
void warp_set_bot_mode(int on);
/* The follower setting (a test setting: the host's script and bot sessions, SA_WARP_FOLLOWER=1; never the play
 * app, whose save would keep the flag): at every level start without a player object (game mode 4/5, level state
 * 4, u32 0x8C78C5A8 = 0, never in a title demo), when event flag 0x48 (SA_V_EF_STORY_SONIC) does not read 1, it is
 * written 1, logged as "poke: frame N w8 8C7998A8 01 old 00 req 0 follower:story_flag_48". The game then lets
 * Tails follow Sonic in every act its table gives him (with a blank card only Windy Valley, Sky Deck, Ice Cap 1-2
 * and Casinopolis have him). Once per session in practice: nothing in the game was seen clearing the flag. Logged
 * as "warp: frame N follower on|off" (a command line: the shadow check feeds it back). */
void warp_set_follower(int on);
/* The tails setting (the play app's Settings row "Tails follows Sonic", settings key tails_follows; the host's
 * SA_WARP_TAILS and script command "tails 0|1"; the hardware test's test key). warp_init's default is follows = 1,
 * the game's own behaviour: nothing is read or written. With follows = 0, at every level start without a player
 * object (game mode 4/5, level state 4, u32 0x8C78C5A8 = 0, never in a title demo, never at the story start) while
 * the game's character is Sonic and the game's "no follower now" word (u32 SA_V_NO_FOLLOWER) reads 0, the word is
 * written 1, logged as "poke: frame N w32 8C78C18C 00000001 old 00000000 req 0 option:tails_home": the act that
 * starts there gets no Tails behind Sonic. Every level start, because Twinkle Park's and Lost World's stage code and
 * the follower loader clear it. Set back to follows = 1, the machine's own 1 (if it is still there) is written 0
 * once, at the next such moment ("option:tails_follows"); a 1 the game wrote itself is never touched. The word is
 * not part of the save. Logged as "warp: frame N tails follows on|off" (a command line). */
void warp_set_tails(int follows);

/* Replays: apply a logged poke (with sa_write). Returns 1 when the value it
 * replaces was `old`, 0 on a mismatch (written anyway). */
int warp_apply_logged(u32 addr, int size, u32 val, u32 old);

enum { WARP_IDLE, WARP_ARMED, WARP_REQUESTED };
enum { WARP_OUT_NONE, WARP_OUT_ARRIVED, WARP_OUT_ARRIVED_OTHER, WARP_OUT_REJECTED, WARP_OUT_FAILED, WARP_OUT_HUNG,
       WARP_OUT_CANCELLED };
enum { WARP_CHAR_NONE, WARP_CHAR_PENDING, WARP_CHAR_APPLIED, WARP_CHAR_RESTARTED };
/* why a warp is refused (warp_arm, warp_set_story_char) */
enum { WARP_REF_OK, WARP_REF_BUSY, WARP_REF_NOT_STORY, WARP_REF_NOT_OFFERED, WARP_REF_CHAR_PENDING,
       WARP_REF_RESTARTED, WARP_REF_THERE, WARP_REF_BAD_TARGET, WARP_REF_CHAR_SET, WARP_REF_BAD_CHAR,
       WARP_REF_STARTED, WARP_REF_ENDED, WARP_REF_HUNG, WARP_REF_N };
/* what an armed warp waits for (WarpStatus.wait) */
enum { WARP_WAIT_NONE, WARP_WAIT_FREE, WARP_WAIT_MODE, WARP_WAIT_SAVE, WARP_WAIT_MOVIE, WARP_WAIT_PAUSE,
       WARP_WAIT_DEATH, WARP_WAIT_GAMEOVER, WARP_WAIT_LOAD, WARP_WAIT_EVENT, WARP_WAIT_RESULTS, WARP_WAIT_EXIT,
       WARP_WAIT_CONTROL, WARP_WAIT_START, WARP_WAIT_N };

typedef struct WarpStatus {
    int state;           /* WARP_IDLE, WARP_ARMED, WARP_REQUESTED */
    u32 req;             /* the request in flight, or the last one */
    int lv, act;         /* its target */
    int as;              /* its character (warp_arm_as), -1: the game's own */
    int drive;           /* a warp as another character on its way to that story start: WARP_DRIVE_* */
    int drive_input;     /* 1: the next field's input is `pad` alone (no button or stick of the player's) */
    u32 pad;             /* the buttons the drive presses in the next field (DC_BTN_*), as logged ("press ...") */
    int routing;         /* 1: on the way to the field a same-level warp goes through (or the drive's Chao garden) */
    int drive_failed;    /* the last warp (idle, outcome WARP_OUT_FAILED) was a warp as another character whose drive
                            gave up: the WARP_DRIVE_* phase it was in (WARP_DRIVE_OPEN: the story's opening);
                            the buttons are the player's again. 0 otherwise */
    int wait;            /* WARP_ARMED: WARP_WAIT_* (WARP_WAIT_FREE: free play, counting the calm frames) */
    u32 waited;          /* WARP_ARMED: boundaries since the arming (or since a routed warp's field), 0 otherwise */
    int outcome;         /* the last request's end: WARP_OUT_* */
    u32 outcome_frame;   /* the boundary of that end */
    u32 outcome_seq;     /* +1 at every end (badge timers, forced hashes) */
    int char_state;      /* WARP_CHAR_* */
    int story_char;      /* the session character, -1 none */
    int game_char;       /* the game's character now (u16 0x8C749308) */
    int can_arm;         /* a warp may be armed now (in a story, not a demo, not busy, not restarted, not hung) */
    int demo;            /* game mode 4/5 with the attract-demo flag set (the title's demos): no warps, no assists */
    int lives, extras;
    int upgrades;        /* the upgrades assist's mode: WARP_UPG_* */
    int follower;        /* the follower setting (warp_set_follower) */
    int tails_follows;   /* the tails setting (warp_set_tails): 1 the game's behaviour (default), 0 no Tails */
    int warped;          /* a request has been made this session, or a warp as another character armed (set at the
                            end of that boundary; never cleared): WARP_UPG_WARPED writes from the next boundary on */
    int hung;            /* the game has been stuck in a level start or load for 4800 boundaries */
    u32 neutral;         /* > 0: give the next field neutral input (no buttons, stick centred), as logged */
    u32 frame;           /* the last boundary */
    u32 pokes;           /* writes so far */
    int ended;           /* warp_end ran */
    int played;          /* the last arrival has had gameplay (0: arrived without control, still watching) */
} WarpStatus;
void warp_status(WarpStatus *s);
/* The machine drives the game now (the scene skip waits, core/game/sceneskip.h): a request in flight, its neutral
 * pad, the drive of a warp as another character pressing buttons, or the story start (game mode 0x10). An armed
 * warp that only waits for free play does not count. */
int warp_busy(void);

/* The status badge for the bottom screen ("" when there is none): "WARP WAIT",
 * "WARPING", "WARP OK" (180 boundaries after an arrival), "WARP REJECTED" /
 * "WARP FAILED" (300), "GAME STUCK", "STORY RESTARTED". */
const char *warp_badge(void);
/* Short texts for menus and logs */
const char *warp_refusal_text(int ref);
const char *warp_wait_text(int wait);
/* The machine's state in one line (crash.txt, hang.txt): "warp state armed req 3
 * target 5,2 wait event outcome 1 char applied 3 lives 1 hung 0 pokes 13". */
int warp_status_line(char *buf, int n);

/* Host shadow check (SA_WARP_SHADOW): if `line` is a command line of a
 * session log (char chosen, armed, refused, cancelled by command, cancel
 * ignored, lives/extras/upgrades/bot mode/follower on|off, tails follows
 * on|off, upgrades after the first warp, end session), store its frame in
 * *frame and return 1; warp_feed_command then runs it on the machine. */
int warp_command_line(const char *line, u32 *frame);
void warp_feed_command(const char *line);

/* Scripted commands (host SA_WARP_SCRIPT):
 * "F:cmd;F:cmd;..." with cmd one of
 *   char C          warp_set_story_char
 *   warp L,A        warp_arm via script (any level; same-level through a field)
 *   warpd L,A       the same, same-level warps direct (WARP_VIA_DIRECT)
 *   menu L,A        warp_arm via menu (only what the menu offers)
 *   warp L,A,C      (also warpd, menu) the same as character C (warp_arm_as)
 *   cancel          warp_cancel
 *   lives 0|1, extras 0|1, upgrades 0|1|2 (WARP_UPG_*), follower 0|1,
 *   tails 0|1 (warp_set_tails: 0 no Tails behind Sonic, 1 the game's behaviour)
 *   btn MASK,N      hold Dreamcast buttons MASK (hex, DC_BTN_*: 8 = START,
 *                   4 = A) for the inputs of frames F..F+N-1 (tests: pause)
 *   skip            a press of the scene skip (core/game/sceneskip.h; the host's SA_SKIP=1): warp_script_skip
 *   end             warp_end; warp_script_run returns 1 (end the run)
 * Commands of frame F run in the input phase of field F+1 (as a menu command
 * at frame F would), in the order given. */
#define WARP_SCRIPT_MAX 128
typedef struct WarpScriptCmd { u32 frame; int kind, a, b, c; } WarpScriptCmd;
typedef struct WarpScript { WarpScriptCmd cmd[WARP_SCRIPT_MAX]; int n, i; u32 btn, btn_until, skip_at; } WarpScript;
/* Returns the number of commands, or -1 (bad syntax: nothing is kept). */
int warp_script_parse(WarpScript *s, const char *text);
/* Runs the commands of frame `frame` (call once per input phase with
 * dc_stats()->frames); returns 1 when an "end" command ran. */
int warp_script_run(WarpScript *s, u32 frame);
/* The buttons a "btn" command holds for the input of frame `frame` (OR them in). */
u32 warp_script_buttons(const WarpScript *s, u32 frame);
/* 1 when a "skip" command ran for the input of frame `frame` */
int warp_script_skip(const WarpScript *s, u32 frame);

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
 * "prev_act", "start_x", "back:start_x", "lives", "upgrade:...", "withdraw:..."). In dry mode the write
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
 * title's first boundary, when the SH-4 waits between two game frames (warp_set_cpu), it writes what the title's
 * Adventure writes: ch (u16 0x8C749308, poke "char_as"), the story index (u8 SA_V_STORY_IDX, "story_index"), the
 * last-story word (SA_V_LAST_STORY, "last_story"), level and act 0,0 as its SetLevelAndAct leaves them ("prev_level",
 * "prev_act", "level", "act", where they differ) and game mode 0x10 (u32 0x8C7608B0, poke "story_start"); ch's
 * story starts from the card the game holds; whatever the game shows before that story's first level start (its
 * recap of the story so far) gets START every 60 boundaries, a story movie it plays before that level start
 * (Knuckles' opening) gets START when warp_set_movie_end is on, for the scene skip to end it, and at that first level
 * start, before its opening scenes, the warp is requested ("how start"). The presses replace the player's input from the pause on
 * (WarpStatus.drive_input, pad) and are lines ("press START (pause)", ...). It can be cancelled until the pause, and
 * again at the title with the player's buttons.
 * Once the game has taken the Quit (the commit) no time limit drops the warp: a limit only gives the buttons back
 * (WarpStatus.drive_free). When the title runs without such a boundary, or the game sends the story start back to
 * the title, the buttons are the player's (WARP_DRIVE_TITLE; the machine writes nothing there): the player's own
 * story start as ch goes on to the target, one as another character (or the last story, which is not Sonic's story:
 * the story index and the last-story word decide, not the character alone) cancels the warp, and so does the player's
 * choice of Trial (game mode 9); a card that has not unlocked ch cannot start his story, so the player cancels it.
 * A soft reset under way when the game reaches the title (SA_V_RESET_LATCH) gets no write: the title with the
 * player's buttons. Leaving the story and the title's demos do not cancel it.
 * The latch WarpStatus.warped is set at the boundary after the arming (the play app closes its save file there,
 * before the quit and the story start, which the game saves), and the upgrades assist follows the character
 * played. */
int warp_arm_as(u32 frame, int lv, int act, int ch, int via);
/* The row of the warp table the player is in now (warp_targets.h warp_row_act): the game's act, or the act of the row
 * whose place he began at, so that a stretch reads the same number however he came there. */
int warp_here(void);
/* WarpStatus.drive: WAIT for free play in a field (or warping to one), PAUSE pressing START, MENU choosing Quit,
 * QUIT on the way to the title, START the story start (until the request at its first level start; the machine's
 * own phase after the story start, WARP_DRIVE_OPEN, is reported as WARP_DRIVE_START), TITLE at the title with the
 * player's buttons, waiting for the player's own story start (cancellable). WarpStatus.drive_failed holds PAUSE, MENU
 * or QUIT only: the game was not paused or did not take the Quit, and the player is where he was. */
enum {
    WARP_DRIVE_NONE,
    WARP_DRIVE_WAIT,
    WARP_DRIVE_PAUSE,
    WARP_DRIVE_MENU,
    WARP_DRIVE_QUIT,
    WARP_DRIVE_START,
    WARP_DRIVE_OPEN,
    WARP_DRIVE_TITLE
};
/* The SH-4 at the coming boundary (the platform, just before warp_boundary): pc, pr and r15. The machine writes the
 * game mode only while the SH-4 waits between two game frames (the main loop's frame wait or the render wait it
 * calls, fps60.h): the game's mode handlers load their module blocking, across field boundaries, and then write
 * mode + 1, so a write at a boundary inside one is lost (a black screen that never ends). Without this call before a
 * boundary the machine never writes the game mode there. */
void warp_set_cpu(u32 pc, u32 pr, u32 r15);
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
 *                    (WarpStatus.warped) on, while the save file is reported
 *                    closed (warp_set_file_open), at every level start
 *                    without a player object, the flags of the character
 *                    played that are not set yet; nothing before that. The
 *                    play app (playwarp.c), whose save file is closed for the
 *                    session after that request.
 * Logged as "upgrades off", "upgrades on", "upgrades after the first warp";
 * any other value counts as WARP_UPG_ONCE. */
enum { WARP_UPG_OFF, WARP_UPG_ONCE, WARP_UPG_WARPED };
void warp_set_upgrades(int mode);
/* The platform's save file: open = 1 while it can still be written (the play app before its first warp has closed it,
 * vmu_sd_closed), 0 once it is not (warp_init's default: the host and every 3DS session whose card is not written;
 * a 3DS session with a card it writes, a hardware test's included, reports it open at its first boundary).
 * WARP_UPG_WARPED writes no flag while it is open. Logged as "warp: frame N save file open|closed" (a command line: the shadow check feeds
 * it back); the play app calls it only when the state changes, before the boundary's warp_boundary. */
void warp_set_file_open(int open);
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
/* The boss rings setting (the play app's Settings row "Reset rings at bosses", settings key boss_rings; the host's
 * SA_WARP_BOSS_RINGS and script command "bossrings 0|1"). warp_init's default is off, the game's own behaviour:
 * nothing is read or written. The game puts the ring count (s16 SA_V_RINGS) to 0 as it loads an action stage,
 * Twinkle Circuit or Sand Hill, and keeps it for a boss. On, the count is written 0 for a boss too, at the first
 * boundary of the level start (game mode 4/5, level state 4, no player object yet, never in a title demo) when the
 * level is a boss's (SA_LEVEL_BOSS_FIRST to SA_LEVEL_BOSS_LAST) and the count is still the one the player brought,
 * logged as "poke: frame N w16 8C752B24 0000 old 0030 req 0 option:boss_rings". Once a level start, so rings the
 * boss itself gives (Super Sonic's 50 against Perfect Chaos) and rings of the fight stay; an act change inside a
 * boss is no level start; fields are not touched. Logged as "warp: frame N boss rings reset on|off" (a command
 * line). */
void warp_set_boss_rings(int on);

/* The drive of a warp as another character ends a story movie of the opening it plays through (on: the play app and
 * the PC runner's live sessions; off, the default: a session that never set it, so a recording from before the rule
 * replays as it was made). While on, after the commit, with the save file reported closed (warp_set_file_open) and
 * the buttons still the drive's, a story movie whose player has not been asked to stop gets the drive's START every
 * PAUSE_EVERY boundaries, and the scene skip takes it as a player's press. Logged as "warp: frame N movie end on|off"
 * (a command line). */
void warp_set_movie_end(int on);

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
    int drive_free;      /* 1: on its way after the commit (drive QUIT or START), but a time limit has given the
                            buttons back to the player (a screen the machine does not know waits for them); the warp
                            goes on when the game gets there */
    u32 pad;             /* the buttons the drive presses in the next field (DC_BTN_*), as logged ("press ...") */
    int routing;         /* 1: on the way to the field a same-level warp goes through (or the drive's Chao garden) */
    int landed;          /* 1 (state WARP_REQUESTED): the player is in the target, whose scene or intro still holds the
                            controls; the machine only waits for them (the log's arrival line). For the player the
                            warp is over: a new one may be armed (can_arm; it ends this one first, as arrived) */
    int drive_failed;    /* the last warp (idle, outcome WARP_OUT_FAILED) was a warp as another character whose drive
                            gave up before the game took the Quit: the WARP_DRIVE_* phase it was in (PAUSE, MENU,
                            QUIT); the player is where he was, as who he was, with his buttons. 0 otherwise */
    int failed_taken;    /* the last warp (idle, outcome WARP_OUT_FAILED) was a warp as another character that failed
                            after the game took its story start: that character (the player is now him, in his
                            story); -1 otherwise */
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
    int on;              /* the machine is on (warp_init with warps offered) */
    int bot;             /* the warp bot drives it (its requests leave a hung level start) */
    u32 mode;            /* the game mode now (u32 0x8C... SA_V_GAMEMODE): why a warp cannot start (warp_why) */
    int lives, extras;
    int upgrades;        /* the upgrades assist's mode: WARP_UPG_* */
    int follower;        /* the follower setting (warp_set_follower) */
    int tails_follows;   /* the tails setting (warp_set_tails): 1 the game's behaviour (default), 0 no Tails */
    int boss_rings;      /* the boss rings setting (warp_set_boss_rings): 0 the game's behaviour (default), 1 reset */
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
/* Why a warp cannot be asked for now, one reason from one table (the Menu's Warp page says it in plain words;
 * tests/warp_check.c pins every sentence). WarpStatus.can_arm is warp_why(s) == WARP_WHY_OK. The order is the
 * order of the checks: off, ended, restarted, busy (not once landed), a character waiting for its story start,
 * stuck, then the game mode (where the game is), then a title-screen demo. */
enum { WARP_WHY_OK, WARP_WHY_OFF, WARP_WHY_ENDED, WARP_WHY_RESTARTED, WARP_WHY_BUSY, WARP_WHY_CHAR_PENDING,
       WARP_WHY_HUNG, WARP_WHY_STARTING, WARP_WHY_MENUS, WARP_WHY_TRIAL, WARP_WHY_STORY_START, WARP_WHY_BETWEEN,
       WARP_WHY_DEMO, WARP_WHY_NOT_OFFERED, WARP_WHY_THERE, WARP_WHY_OTHER, WARP_WHY_N };
int warp_why(const WarpStatus *s);
/* the reason of a refusal (WARP_REF_*, warp_arm and its kin), the status giving where the game is for NOT_STORY */
int warp_why_refused(int ref, const WarpStatus *s);
/* the player's sentence for a WARP_WHY_* ("" for OK) */
const char *warp_why_text(int why);
/* The machine drives the game now (the scene skip waits, core/game/sceneskip.h): a request in flight until its
 * destination is reached, its neutral pad, the drive of a warp as another character pressing buttons, or the story
 * start (game mode 0x10). An armed warp that only waits for free play does not count, nor a request that only waits
 * for control in its destination: the scene that plays there is the player's from its first boundary, in the level's
 * start (warp.c landed_step), in the target and in a field on the way alike. */
int warp_busy(void);

/* The status badge for the bottom screen ("" when there is none): "WARP WAIT",
 * "WARPING", "WARP OK" (for 180 boundaries from the one the target was reached
 * at, whatever scene plays there), "WARP REJECTED" / "WARP FAILED" (300),
 * "GAME STUCK", "STORY RESTARTED". */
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
 * on|off, boss rings reset on|off, upgrades after the first warp, end session), store its frame in
 * *frame and return 1; warp_feed_command then runs it on the machine. */
int warp_command_line(const char *line, u32 *frame);
void warp_feed_command(const char *line);

/* Scripted commands (host SA_WARP_SCRIPT):
 * "F:cmd;F:cmd;..." with cmd one of
 *   char C          warp_set_story_char
 *   warp L,A        warp_arm via script (any level; same-level through a field). A row that begins at a place inside an
 *                   act begins there, as from the Menu: warp 8,2 as Sonic is the tunnel to Ice Cap 3, warpd 8,2 the
 *                   act's own start on the snowboard (warp_targets.h WarpPlace)
 *   warpd L,A       the same, same-level warps direct (WARP_VIA_DIRECT), and to the game's act itself, never to a place
 *   menu L,A        warp_arm via menu (only what the menu offers)
 *   warp L,A,C      (also warpd, menu) the same as character C (warp_arm_as)
 *   cancel          warp_cancel
 *   lives 0|1, extras 0|1, upgrades 0|1|2 (WARP_UPG_*), follower 0|1,
 *   tails 0|1 (warp_set_tails: 0 no Tails behind Sonic, 1 the game's behaviour)
 *   bossrings 0|1   (warp_set_boss_rings: 1 the rings to 0 at a boss's start)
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

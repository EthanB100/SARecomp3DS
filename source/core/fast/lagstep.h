#pragma once
/* The lag step (docs/design/lag-step.md): the game's own way of keeping its speed when a picture is late, let fire in
 * the fast runtime. The player's option "Keep game speed" (settings key keep_speed; the hardware test's test keys
 * keep_speed and keep_speed_rule; host SA_LAGSTEP). Fast mode only (core fast.h).
 *
 * The game. GameFrame (0x8C04E95A; its twin 0x8C04EA4A) runs N logic bodies per picture (gameplay: N = 2, P = 2
 * vsyncs per picture). After body 1 it reads TMU1 (0x8C06C0F2: the time since TMU1's restart after the frame wait,
 * 1/60000 s units) and, at 1900 or more (31.7 ms; the twin 1850, 30.8 ms), runs a third body in the same picture:
 *   i = 0; extra = 0; while (i < N + extra) { body; if (i == 1 && elapsed() >= 1900) extra++; i++;
 *                                            if (i < N + extra) step_wait(N + extra - i); }
 * step_wait(r4) (0x8C0517F6) spins while the vsync countdown C (0x8C754E00) > r4; the frame wait (0x8C051790) spins
 * while C > 0, then C = P. On a lagging Dreamcast the third body catches up a field already lost: picture rate and
 * game speed come apart.
 *
 * TMU1 is restarted at the top of the main loop (0x8C06C000, from 0x8C05396A), after the frame wait. In the fast
 * runtime a gameplay picture goes: the frame wait's spin passes at a vsync (C = P = 2), Kamui's render wait waits for
 * the next one (C = 1), TMU1 restarts, body 0, step_wait(1) returns at once (C = 1), body 1, the check reads about 0
 * (the CPU runs in no time), the frame wait waits for the next vsync: 2 fields, 2 bodies, and the step never fires.
 *
 * The vsync callback (0x8C051810) does C = C - 1 and, only when C reaches exactly 0, runs the per-level vsync function
 * (game modes 4, 5, 9: table 0x8C19E324; Windy Valley 1, Sky Deck 1-3, Lost World 2, level 33 act 3) and the sound
 * library's server 0x8C643ED8 (the driver's status, then the queued sound commands by AICA DMA into its window).
 *
 * The step (step 2) makes a late picture happen with emulated time itself, as on a lagging Dreamcast, zero
 * crossing included:
 *   - at step_wait(1) before body 1 (i == 1, N == P == 2, GameFrame's or the twin's call) the wait's threshold r4 = -1
 *     (it spins while C > r4, cmp/gt): C = 1 there (the render wait took the picture's first vsync), so the wait runs
 *     until C <= -1: two vsyncs, 1 -> 0 (the callback's zero branch runs: the sound server, the per-level function)
 *     and 0 -> -1 (the spin passes); three if the render wait took none (C = 2). The check after body 1 then reads
 *     about 2028 of TMU1 (the game's own read of the emulated clock, nothing intercepted; 1900 needed, the twin 1850)
 *     and the game runs body 2;
 *   - body 2's step_wait(1) passes at once (C = -1), the frame wait passes at once (C > 0 fails) and sets C = P: the
 *     extra field was caught up, as on a lagging Dreamcast, whose frame wait finds its vsync already passed.
 * A lag picture then spans 3 fields with 3 bodies and one zero crossing: emulated time stays one field per body, and
 * the frame limiter paces 3 bodies per 3 fields. r4 after the spin (checked statically over the RAM snapshot, every
 * path from 0x8C051800 through 0x8C601D6A, which returns with r4 = -1 when *8C66C570 == 0 and else sets r4 = 0,
 * 0x8C0947E0, GameFrame's and the twin's rest and their callers' return points): written before any read on every
 * path.
 *
 * Step 1 wrote C instead: C reached 0 by a store, never by a vsync, so in a
 * run of lag pictures the callback's zero branch never ran (no sound commands: sound effects silent). The mode line
 * names the step; a replay refuses a recording made with another step.
 *
 * The write happens at the step wait's E point, which every engine runs in the interpreter (fast_sync.def: no
 * compiled code in a sync range), at the same instruction in every engine: interpreter == recompiled. The two E points
 * become heads of the fast runtime only when a mode is in effect (fast_epoints_on): with mode 0 nothing is added and
 * nothing is written, and every gate is unchanged. If the game does not take body 2 after the write (its check read
 * under its threshold: never seen), C = -1 lets the frame wait pass at once: that picture spans 3 fields with 2 bodies
 * ("missed", counted at the frame wait).
 *
 * Modes: 0 off; 1 every gameplay picture (A/B tests); 2 selective (the policy: only where 2 bodies run under 24
 * pictures a second and 3 bodies reach 90% of full speed); 3 behind (the policy: wherever 2 bodies run under about
 * 28; the play app's "Keep game speed" until 0.5.1). Modes 2 and 3 follow the platform's wish (lagstep_want), logged
 * and replayed like fps60's. 4 clock (the play app's "Keep game speed"): the step for single pictures, as many as the
 * wall clock asks for (the account below, LagClock). Its wish is for one field: lagstep_want(F, 1) before field F, and
 * the picture whose decision falls into F uses it up. Mode 4 has a narrower idea of play than the others
 * (lagstep_play).
 *
 * Any order of 2 and 3 bodies: both kinds of picture leave the same state behind them. A picture begins with C = P = 2
 * just after a vsync (the frame wait writes it: at once after the vsync that ended its spin, or, after a lag picture,
 * at once after the vsync that ended the step wait's), the render wait takes it to 1, the next vsync to 0, and only
 * then the kinds part: the frame wait passes there, or the step wait goes on to -1. So every picture has exactly one
 * vsync at which C becomes 0, whatever came before it (tests/lagclock_check.c walks all orders; the gate lag-clock
 * counts the sound server's runs picture by picture).
 *
 * Log lines (the platform's log; the replays read them):
 *   lag: mode M effective E code ok|other step S       at init (a replay takes M from it and refuses another step S;
 *                                                      a line without "step" is step 1's)
 *   lag: frame F want 1|0                              modes 2, 3: the platform's wish from field F on
 *   lag: field F line L on|off total N                 the step's decisions change (the first picture of a run of
 *                                                      lag pictures, or of 2-body pictures after one); N = lag
 *                                                      pictures so far, this one included. A replay checks every
 *                                                      one in order (replog_lag_switch).
 *   lag: third F line L total N                        mode 4: the picture whose decision fell into field F, line L got
 *                                                      the third body; N = lag pictures so far, this one included. One
 *                                                      line a lag picture (about 30 bytes, at most 20 a second), wish
 *                                                      and decision in one: a replay wishes the step for field F and
 *                                                      checks the line it writes itself. There are no want, on or off
 *                                                      lines in this mode.
 *   lag: field F line L missed ...                     the step was applied but the game did not run body 2 (the
 *                                                      first few; counted)
 * Effects: game state differs from a run without the step with the same inputs (as on a lagging Dreamcast): the game's
 * once-per-picture work (the draw, effect timers gated on the picture, the frame total 0x8C752B28, which adds N per
 * picture) runs once per 3 bodies. A player option, on by default since 0.5.2. */
#include "core/types.h"
#include "core/sh4.h"

enum { LAG_OFF = 0, LAG_ALWAYS = 1, LAG_SELECTIVE = 2, LAG_BEHIND = 3, LAG_CLOCK = 4, LAG_MODES };

#define LAG_C_ADDR 0x8C754E00u  /* s32 the vsync countdown */
#define LAG_P_ADDR 0x8C754DFCu  /* u32 vsyncs per picture */
#define LAG_N_ADDR 0x8C754E04u  /* u32 bodies per picture */
#define LAG_I_ADDR 0x8C754E08u  /* u32 the body index */
#define LAG_EP_FRAME 0x8C051790u /* the frame wait's E point (a picture's end) */
#define LAG_EP_STEP 0x8C0517F6u  /* the step wait's E point */
#define LAG_STEP 2               /* the step this build runs (the mode line's "step S"; see above) */

/* After fast_init (and fast_start or a fast replay's set-up), before the first field or between two fields (the play
 * app arms it when the player turns it on; armed without a wish it writes nothing and its counts start at 0, so a
 * replay may arm it from the start): mode 1-4 needs fast mode (g_fast) and the game's code at the check (PAL v1.003's
 * bytes; a mod or another version: 0). Returns the mode in effect. Logs the mode line (none for mode 0 with the game's
 * code). A mode in effect adds the two E points to the fast runtime's heads. Once per session. */
int lagstep_init(int mode);
int lagstep_mode(void);
/* Modes 2 and 3: the wish for the pictures from field `frame` on (dc_stats()->frames, before that field runs): 1 = the
 * lag step, 0 = the game's 2 bodies. Logs a want line when it changes. Ignored in modes 0 and 1. Mode 4: for a picture
 * decided in field `frame` and no other; no line (the decision writes it). */
void lagstep_want(u32 frame, int on);
/* The wish that stands: mode 1 always 1; mode 4 1 only until its field has run, whether a picture used it or not. */
int lagstep_wanted(void);
/* 1 while the game runs gameplay's cadence (P == N == 2, game mode 4, 5 or 9): the pictures the step applies to. */
int lagstep_cadence(void);
/* Mode 4's play, asked for the account and again at the decision: the cadence, and the level runs (level state 0xF: no
 * pause, no death, no results, no start of a level), no cutscene runs, somebody plays (no demonstration of the title: it
 * is a recording of the pad, one reading a step, and with third steps Sonic loses his way in it), the video mode is the
 * 60 Hz one, and the place is none with a pace of its own: Twinkle Circuit (1 step a field: the cadence says so too), Sky
 * Chase, the Chao gardens and races (2 steps in 2 fields like the stages; left out by their level numbers). */
int lagstep_play(void);
/* the same whatever the mode (host traces) */
int lagstep_gameplay(void);
/* Where the lines go (default dc_log, with a newline added). */
void lagstep_set_log(void (*fn)(const char *line));

typedef struct LagStats {
    u32 pictures;   /* GameFrame pictures with N == P == 2 (decisions made) */
    u32 steps;      /* of them with the lag step applied */
    u32 twin;       /* of the steps, in the twin GameFrame (0x8C04EA4A; Station Square, for one) */
    u32 fired;      /* lag pictures in which the game ran body 2 */
    u32 missed;     /* lag pictures in which it did not (the check read less than its threshold) */
    u32 natural;    /* body 2 without the step (the game's own lag: time passed inside a body, a yield) */
    u32 runs;       /* runs of lag pictures (on lines) */
    u32 wants;      /* changes of the wish */
} LagStats;
const LagStats *lagstep_stats(void);

/* fast.c: the CPU is at an E point head (LAG_EP_FRAME, LAG_EP_STEP) in fast mode, about to execute it */
extern int g_lag_on; /* mode in effect != 0 */
void lagstep_epoint(Sh4 *c, u32 pc);

/* ---- the policy (modes 2 and 3, platform side, wall time; the calmer rule) ----
 * Fed once per field: the field's work (ms, the platform's time without logging and sleep), whether a picture was
 * rendered in it, whether the game ran gameplay's cadence (lagstep_cadence), the core's lag step count
 * (lagstep_stats()->steps), the field's length (ms) and the scene (fps60_scene's key). The work between two renders is
 * one picture's: 2 bodies (W2) or, when the step count rose, 3 bodies (W3). It keeps a slow mean of the current kind
 * (of the first LAG_AVG pictures, then an EMA of 1 / LAG_AVG) and predicts the other with a fixed ratio W3 / W2 =
 * LAG_RATIO (the console's samples 1.09-1.11, Azahar's Sky Deck 3 A/B 1.11, all measured with step 1, whose lag
 * pictures had no sound-server work: the true ratio with step 2 may be a few % higher; mode 2 tolerates up to about
 * 1.26 before it switches off).
 *   - Full speed is 2 fields per 2-body picture (B2) and 3 per 3-body picture (B3).
 *   - Mode 2 (selective) goes to the lag step when 2 bodies are under 24 pictures a second (W2 > LAG2_ON x B2) and 3
 *     reach 90% speed (W3 <= B3 / LAG2_FULL_ON); back when 2 bodies would hold 27 (W2 < LAG2_OFF x B2) or 3 fall
 *     under 80% (W3 > B3 / LAG2_FULL_OFF). Mode 3 (behind): on when 2 bodies are under 27.8 pictures a second
 *     (LAG3_ON), back when they would hold 30 with 3% to spare (LAG3_OFF).
 *   - A change needs its condition in LAG_PERSIST pictures in a row (after the state's first LAG_NEED pictures), and a
 *     state that a change began lasts at least the minimum: LAG_MIN fields of game time (5 s), doubled for a change
 *     that undoes the previous one within LAG_FLIP fields (so in practice up to 1,200 fields, 20 s: a state of the
 *     doubled minimum is already longer than LAG_FLIP; LAG_MIN_MAX is the formal cap); back to LAG_MIN after a state
 *     of LAG_GOOD fields.
 *   - A scene change (level or act) clears the wish, the means and the minimum; so do LAG_AWAY fields outside
 *     gameplay. A load stall (a picture over 8 fields) forgets only the means: the state keeps its minimum. The first
 *     LAG_SETTLE pictures after any of them teach nothing.
 *   - The player's switch (lagstep_policy_enable): off, the wish is 0 and nothing is learnt; on again, the policy
 *     starts afresh (as at a scene start).
 * Pure (no guest state): its wishes are logged by the core's want line, so replays repeat them exactly. */
#define LAG_RATIO 1.12
#define LAG2_ON 1.25
#define LAG2_OFF 1.11
#define LAG2_FULL_ON 0.90
#define LAG2_FULL_OFF 0.80
#define LAG3_ON 1.08
#define LAG3_OFF 0.97
#define LAG_AVG 30u
#define LAG_NEED 15u
#define LAG_PERSIST 30u
#define LAG_MIN 300u
#define LAG_MIN_MAX 3600u
#define LAG_FLIP 900u
#define LAG_GOOD 3600u
#define LAG_AWAY 30u
#define LAG_SETTLE 10u
typedef struct LagPolicy {
    int mode, want;
    int off;                /* the player's switch is off: the wish stays 0 */
    const char *why;        /* the reason of the last change of the wish */
    double acc;             /* the picture being summed (ms) */
    u32 acc_fields;
    u32 steps0;             /* the core's step count at the last picture's end */
    double w2, w3;          /* the means (ms) in the current state; 0: none */
    u32 n2, n3;             /* their samples since the state or the scene began */
    double ratio;           /* W3 / W2 (LAG_RATIO) */
    double pred2, pred3;    /* the last predictions (ms) */
    double b2, b3;          /* the full-speed budgets (ms) */
    u32 pics, fields;       /* pictures and fields of game time in the current state */
    u32 persist;            /* pictures in a row in which a change's condition held */
    int changed;            /* the current state came from a change (not from a scene start) */
    u32 min;                /* fields the state a change begins lasts at least */
    u32 away, settle;       /* fields outside gameplay in a row; pictures still to skip */
    u32 scene;
    u32 ups, downs, flips, clears, samples;
} LagPolicy;
void lagstep_policy_init(LagPolicy *p, int mode);
/* The player's switch (the play app's "Keep game speed"): 0 off (the wish goes to 0 at once, reason "the option is
 * off"), 1 on (the policy starts afresh). Returns 1 if it changed. */
int lagstep_policy_enable(LagPolicy *p, int on);
int lagstep_policy_field(LagPolicy *p, int cadence, int rendered, double work_ms, double field_ms, u32 steps,
                         u32 scene);

/* ---- mode 4's account (platform side, wall time) ----
 * How far the game is behind the wall clock, and when a whole step of the game is owed (one field, 16.7 ms), the next
 * picture carries a third body; the account goes down by what that picture won back (its three fields less the time it
 * took). So the game keeps its speed with as few lag pictures as that takes, spread evenly: at 36 ms a picture about
 * every fifth, at 45 ms and more every one.
 *
 * Fed once a field, after the frame limiter's sleep, with the field's wall time without what is not the game's (the
 * Menu, HOME, the closed lid, hashes, the log), in any unit; the length of a field in the same unit; whether the game
 * is in play (lagstep_play) and the core's counts of pictures and of lag pictures. The limiter sleeps whenever the
 * game is ahead of the clock, so the account of a console that keeps up stays near 0 and nothing is ever wished.
 *   - A picture is entered when its last field has passed (2, or 3 with the step). It counts for at most LAGC_MOST of a
 *     field, however long it took: one hitch alone, with nothing owed before it, never brings a third body.
 *   - The account lies between 0 (what is saved up is not kept) and LAGC_CAP fields: when a heavy place ends, at most
 *     two more pictures get the step. The game never runs ahead of the clock in any case: the limiter does not let it.
 *   - Three bodies do not reach full speed: the account stays at its cap and every picture has the step, as in mode 3.
 *   - It is cleared, and stays at 0 for LAGC_SETTLE pictures: outside play (a load, a cutscene, a film, a demonstration,
 *     the pause, a menu, another cadence, 50 Hz), at a new scene (level or act), when no picture began for LAGC_NOPIC fields, by the
 *     platform (lagstep_clock_clear: the Menu, HOME, the closed lid) and by the player's switch. */
#define LAGC_CAP 2        /* fields */
#define LAGC_MOST_10TH 9  /* tenths of a field */
#define LAGC_SETTLE 10u
#define LAGC_NOPIC 8u
typedef struct LagClock {
    int off;                /* the player's switch */
    int want;               /* the picture that begins next gets the step */
    s64 owed;               /* the account */
    s64 pic;                /* the picture that runs: its time so far less its fields' */
    u32 left;               /* its fields still to come */
    u32 idle;               /* fields since a picture began */
    u32 settle;             /* pictures for which the account stays at 0 */
    u32 scene;
    u32 pictures, steps;    /* the core's counts at the last field */
    int clean;              /* nothing to clear (the counts below) */
    u32 clears;             /* how often something was cleared */
    u32 hitches;            /* pictures that counted for LAGC_MOST */
} LagClock;
void lagstep_clock_init(LagClock *k);
/* The player's switch: 0 off (nothing is counted, nothing wished), 1 on (starts afresh). Returns 1 if it changed. */
int lagstep_clock_enable(LagClock *k, int on);
void lagstep_clock_clear(LagClock *k);
/* Returns k->want. */
int lagstep_clock_field(LagClock *k, int play, s64 spent, s64 field, u32 pictures, u32 steps, u32 scene);

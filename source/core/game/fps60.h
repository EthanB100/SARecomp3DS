#pragma once
/* The 60 fps option (config fps60=0|1|2, host SA_FPS60; docs/design/fps60.md "The 60 fps option").
 *
 * The game paces itself with SetFrameRate (0x8C051760, r4 = vsyncs per game frame P, r5 = logic
 * steps per frame N; state: P 0x8C754DFC, countdown C 0x8C754E00, N 0x8C754E04, step index i
 * 0x8C754E08). Gameplay runs (2,2): 60 logic steps a second, but only step 0 of each frame draws
 * (the draw entries return unless i is 0), so 30 pictures. Cutscenes run (2,1), title and menus
 * (1,1). Both (2,2) and (1,1) are one logic step per vsync, so turning the game's (2,2) into (1,1)
 * draws every step at the same game speed.
 *
 * Mode 1 does that for every (2,2) the game sets. Mode 2 (adaptive) does it while the platform
 * says the console keeps up (fps60_want), and goes back to (2,2) when it falls behind. Every switch
 * is made at a game-frame boundary: at a line start while the SH-4 waits in the main loop's frame
 * wait (the spin at 0x8C051794, called from 0x8C053998) for the vsync that starts the next frame,
 * or (back to 30, where that spin is usually passed at once) in the render wait the frame wait calls
 * next, at the vsync line. There only P, N (and C in the render wait) change: every step of the frame
 * that ended has run, none of the next has, so game time stays one step per vsync (fps60.c).
 * Mode 2 can therefore go back to 30 only where the emulated SH-4 waits: when the game's step
 * overruns a vsync at (1,1), the switch waits until it idles again (the 3DS's own slowness does not
 * delay it; GameFrame's step wait 0x8C0517F6 is no third point: (1,1) has one step per frame).
 * Only in gameplay's game modes (4, 5, 9): the game's own (1,1) (title, menus) has the same P and N
 * as ours, so a converted (1,1) found outside gameplay is the game's from then on.
 * All of it reads and writes guest RAM between instructions at line starts, the same in every engine
 * (interpreter == recompiled), and nothing runs in mode 0 (every earlier result is unchanged).
 *
 * The game updates some state inside its once-per-frame draw gate (i == 0) or in per-frame code; at
 * (1,1) those would run twice as fast. While the converted (1,1) is in effect, the sites listed in
 * fps60.c are patched in guest RAM (same-size instruction patches: the update tests a parity word,
 * FPS60_PARITY_ADDR, 0 every other vsync, instead of i, or adds half the step), only when the code
 * around them matches (an overlay that is not loaded, a mod or another version is left alone), and
 * restored when the cadence changes back. A patched block fails its hash check, so those few
 * instructions run in the interpreter: the same result in every engine.
 *
 * Log lines (the platform's log; the host replay reads them):
 *   fps60: mode M video V from F effective E [why]         at init (replays take M and F from it)
 *   fps60: frame F want 60|30 ...                          mode 2: the platform's wish before field F
 *   fps60: field F line L cadence 1,1 from 2,2 ...         a switch, inside field F (0-based), at line L
 *   fps60: field F patch|unpatch N sites ...                the effect fixes
 * Mode 1 needs no want lines (deterministic from the config); mode 2's want lines come from wall
 * time, so a replay feeds them back at their frames (fps60_want) and checks every switch line. */
#include "core/types.h"

enum { FPS60_OFF = 0, FPS60_ON = 1, FPS60_ADAPTIVE = 2 };

#define FPS60_P_ADDR 0x8C754DFCu      /* u32 vsyncs per game frame */
#define FPS60_C_ADDR 0x8C754E00u      /* s32 vsync countdown to the next frame */
#define FPS60_N_ADDR 0x8C754E04u      /* u32 logic steps per frame */
#define FPS60_I_ADDR 0x8C754E08u      /* u32 step index (the draw gate) */
#define FPS60_PARITY_ADDR 0x8C754E0Cu /* u32 the patched sites' gate (no game code reads or writes it) */

/* Before the first field, after dc_set_video_mode. from: the first field it acts in (0 = all;
 * experiments). Returns the mode in effect: 0 for mode 0, a bad mode or video 50 (logged why). */
int fps60_init(int mode, int video_hz, u32 from);
int fps60_mode(void);          /* in effect */
/* Mode 2: the wish for the fields from `frame` on (dc_stats()->frames, before that field runs):
 * 1 = draw every step, 0 = every other. Logs a want line when it changes. Ignored in modes 0/1. */
void fps60_want(u32 frame, int draw60);
int fps60_wanted(void);
/* The cadence now: 0 = not gameplay's (cutscene, menu, or mode 0), 1 = the game's (2,2) or ours
 * (30 pictures), 2 = the converted (1,1) (60 pictures). */
int fps60_cadence(void);
/* Debug (host SA_FPS60_SITES=F: after field F): one line per effect-fix site with its code hash as RAM holds it
 * now (patched, original or other code). */
void fps60_sites_dump(void);
/* Experiments (host SA_FPS60_NOFIX=1): 0 = the effect fixes are never applied. Before fps60_init. */
void fps60_set_fixes(int on);
/* Where the lines go (default dc_log, with a newline added). */
void fps60_set_log(void (*fn)(const char *line));

typedef struct Fps60Stats {
    u32 to60, to30;       /* switches made */
    u32 lost;             /* converted cadences the game replaced itself (SetFrameRate) */
    u32 patched, unpatched; /* site writes */
    u32 wants;            /* want changes */
    u32 field_toggles;    /* parity toggles */
} Fps60Stats;
const Fps60Stats *fps60_stats(void);

/* The adaptive policy (mode 2, platform side, wall time): feed each field's work (ms, 3DS time
 * without logging and sleep), the cadence (fps60_cadence), whether the field rendered a picture, the
 * field's length (ms) and the scene (fps60_scene); returns the wish. It predicts instead of trying blind:
 *   - At 30 it measures the work of the drawn and of the undrawn fields (a game frame is one of each);
 *     their mean times the scene's 60/30 cost ratio is the predicted work of a field at 60. It goes up
 *     when that fits in FPS60_UP_MARGIN of a field (a scene's first try, which learns its ratio:
 *     FPS60_PROBE_MARGIN), the lag is gone and the scene's hold has passed.
 *   - The ratio is learned per scene (level and act, FPS60_SCENES remembered): at each try, the first
 *     FPS60_TRY_N steady fields at 60 (at least 3) over the 30 work just before; a higher sample is
 *     taken at once (up to +0.2 a try), a lower one halfway (conservative). Until a scene has one, FPS60_RATIO0
 *     (measured: 1.33-1.56).
 *   - A virtual frame limiter turns work into lag behind real time; the real limiter makes lag up
 *     at full speed and forgets it only past 4 fields. At 60 it falls back early and softly: when the
 *     lag passes a field while the work at 60 is near the budget (1.5 fields after a lone spike), or when
 *     the work at 60 stays over the budget (before and with this field: not for a lone spike) and the
 *     lag grows past 0.3 field.
 *   - The hold (fields at 30 before the next try) is per scene: 1 s after a try that held 60 for 2 s,
 *     2 s doubling to 30 s after one that failed (within 0.5 s, or over the budget from its start),
 *     unchanged (at least 2 s) in between; at least FPS60_AWAY fields.
 *   - FPS60_AWAY fields outside gameplay (cutscene, menu, load) set the wish to 30: a scene starts at
 *     30 and goes up when its prediction says so.
 * Only steady gameplay counts: the FPS60_SETTLE fields after a game cadence change, a scene change or a
 * limiter resync (a load stall) and converted fields without a picture (loading) neither feed the
 * costs nor trigger, and their lag is forgotten. The policy's own switches (30 <-> 60) keep the lag (it
 * is real) but the first 2 fields after one teach nothing (the switch field, the effect fixes' patch).
 * Pure: tools can feed it recorded timings. Each change of the wish is logged by the platform (the
 * core's want line), so replays stay exact whatever the policy does. */
#define FPS60_SETTLE 10
#define FPS60_SCENES 24
#define FPS60_TRY_N 30
#define FPS60_AWAY 30
#define FPS60_RATIO0 1.45
#define FPS60_RATIO_MIN 1.2 /* a sample below it comes from a transient (a level start: the game still idle) */
#define FPS60_UP_MARGIN 0.93
#define FPS60_PROBE_MARGIN 1.0 /* a scene's first try (no ratio learned yet) */
typedef struct Fps60Scene {
    u32 key;              /* level << 8 | act, plus 1 (0: free) */
    u32 used;             /* the policy's field count at the last use */
    double ratio;         /* learned work per field at 60 / at 30 (0: none yet) */
    u32 hold;             /* fields at 30 before the next try (0: none yet) */
    u32 tries, fails;
} Fps60Scene;
typedef struct Fps60Policy {
    int want;
    const char *why;      /* the reason of the last change of the wish */
    double t, next;       /* the virtual limiter (ms) */
    double d30, u30;      /* work of the drawn and the undrawn fields at 30 (ms; mean of the first 10, then EMA 0.1) */
    u32 nd30, nu30;
    int drawn_before;     /* the previous field was a drawn one at 30 that taught */
    double c60;           /* work of the fields at 60 (ms; mean of the first 5, then EMA 0.2) */
    u32 n60;              /* steady fields at 60 since the last change to 60 */
    double c60_down;      /* c60 before the field that made it go down */
    double base_up;       /* the 30 work per field when it went up */
    double try_sum;       /* the first FPS60_TRY_N steady fields of a try */
    u32 try_n;
    double pred;          /* the last prediction of the work of a field at 60 (ms) */
    int last_cad;         /* the previous field's cadence (-1: none yet) */
    u32 settle, short_settle; /* fields still to skip (settle: their lag is forgotten too) */
    u32 scene;            /* the current scene's key (fps60_scene) */
    int si;               /* its memory (-1: none yet) */
    u32 away;             /* fields outside gameplay in a row */
    u32 at30;             /* steady gameplay fields at 30 since the wish became 30 */
    u32 n;                /* fields seen */
    u32 downs, ups, fails;
    Fps60Scene sc[FPS60_SCENES];
} Fps60Policy;
void fps60_policy_init(Fps60Policy *p);
int fps60_policy_field(Fps60Policy *p, int cadence, int rendered, double work_ms, double field_ms, u32 scene);
double fps60_policy_lag(const Fps60Policy *p);
/* the 30 work per field the prediction uses (0: not measured yet) and the scene's ratio in use */
double fps60_policy_base30(const Fps60Policy *p);
double fps60_policy_ratio(const Fps60Policy *p);
/* the scene key the policy takes: level << 8 | act (guest RAM, read only) */
u32 fps60_scene(void);

/* dc_hw.c */
extern int g_fps60_on;    /* mode in effect != 0: fps60_field_start at every field start */
extern int g_fps60_lines; /* fps60_line at every line start (a switch is pending, or the parity runs) */
void fps60_field_start(u32 field);
void fps60_line(u32 line, u32 vbin);

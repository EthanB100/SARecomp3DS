/* Host runner: the warp machine (core/game/warp.c) in scripted sessions, and the
 * replay of session logs with warps (core/game/replog.c). docs:
 * docs/COVERAGE.md.
 *
 *   SA_WARP_SCRIPT="F:cmd;F:cmd;..."  scripted menu commands at frames (warp.h
 *                 has the syntax: char C, warp L,A, warpd L,A, menu L,A,
 *                 cancel, lives 0|1, extras 0|1, upgrades 0|1|2, follower 0|1,
 *                 tails 0|1, bossrings 0|1, btn MASK,N, end), run in
 *                 the input phase of field F+1 as the 3DS menu would. The
 *                 lives refill and the upgrades assist are on
 *                 (SA_WARP_LIVES=0, SA_WARP_UPGRADES=0 turn them off;
 *                 SA_WARP_UPGRADES=2 gives the play app's mode instead: the
 *                 character's upgrades from the first warp on, warp.h). The
 *                 machine runs at every boundary.
 *   SA_WARP=...   the warp bot (warpbot.c) drives the same machine.
 *   SA_WARP_FOLLOWER=1 (script and bot sessions) the follower setting
 *                 (warp.h warp_set_follower): event flag 0x48 written at the
 *                 first level start without a player, so Tails follows Sonic
 *                 in every act the game's table gives him. A test setting:
 *                 the play app never has it. A replay ignores it (the
 *                 recording's poke: line makes the write).
 *   SA_WARP_TAILS=0 (script and bot sessions) the tails setting off (warp.h
 *                 warp_set_tails): the game's "no follower now" word written
 *                 at every level start without a player while Sonic plays, so
 *                 Tails follows him nowhere (the play app's default). Unset or
 *                 1: the game's behaviour, nothing written. A replay ignores it
 *                 (the recording's poke: lines make the writes).
 *   SA_WARP_BOSS_RINGS=1 (script and bot sessions) the boss rings setting on
 *                 (warp.h warp_set_boss_rings): the ring count written 0 at
 *                 a boss's level start. Unset or 0: the game's behaviour,
 *                 nothing written. A replay ignores it, as above.
 *   SA_TEST_RINGS=N (tests, script and bot sessions) the player comes to
 *                 every boss with N rings: the count written N once in each
 *                 boss level's load (level state 1), a logged poke: line, so
 *                 a replay makes it too. "rings:" lines on stdout, in replays
 *                 too, name the count when the player is made, at his first
 *                 control and when the level is left (test_rings below).
 *   SA_TEST_GO="L,A;wL,A;..." (tests, script sessions) after half a second of
 *                 free play on to the next place of the list: "L,A" by the
 *                 words the game's own story writes for a level change (the
 *                 next level and act, exit request 3; logged poke: lines),
 *                 "wL,A" by a script's warp (not to the place he is in),
 *                 "mL,A" by the Menu's (only what it offers him), "sL,A" by
 *                 nothing: the story goes there itself, "aL,A:X,Y,Z" by
 *                 the game's own gate or door: the player is put at X,Y,Z
 *                 (logged poke: lines; again after every second of free
 *                 play in which the game has not gone on, 12 times at
 *                 most; in the act he is in: put there once), "rL,A:X,Y,Z" on foot: the stick is held towards
 *                 X,Z until he has been there or the act has changed to
 *                 L,A, "kL,A" by a death, "tL,A" by the pause menu's
 *                 Restart, "oL,A" by his last life, GAME OVER and Continue
 *                 (SA_WARP_LIVES=0 with it), "qL,A" by the pause menu's
 *                 Quit: the exit request the game itself writes for it,
 *                 and he comes back in L,A. The session ends after the
 *                 last (test_go below).
 *   SA_GO_LOG=N   (tests) every N fields of a level "at:" with the player's
 *                 place, the level's state, the time, rings, lives, the
 *                 player's mode, the music and the restart point.
 *   SA_REPLAY=log every poke: line is applied at its boundary (after the
 *                 hash checks, in log order; the value it replaces is
 *                 checked), every arrival line is checked against the game's
 *                 level, act, character and mode at its boundary, and the
 *                 verdict counts them (exit code 3 on any mismatch).
 *   SA_WARP_SHADOW=1 (with SA_REPLAY) the machine also runs in dry mode, fed
 *                 with the log's command lines at their frames: every
 *                 warp: and poke: line it makes must equal the log's, in
 *                 order (a difference is a bug in the machine, including an
 *                 ARM-versus-x86 one).
 *   SA_SPAN_PROBE=N (host test) the console's wpk: query at every N-th
 *                 boundary, every stretch with rows; the state it must not
 *                 touch is compared (span_probe below).
 *   SA_FRAMELOG   log.txt gets a data: line, the warp: and poke: lines (a
 *                 replay copies the replayed ones), a hash before the first
 *                 poke of a boundary and one at the boundary after an
 *                 arrival, so a scripted or bot run replays itself.
 *   SA_SKIP=1     the scene skip (core/game/sceneskip.h) live: presses come only from the script's "skip"
 *                 command (the pad's own START taps never skip); the card counts as closed (a temporary save)
 *                 unless SA_SKIP_REAL=1. With SA_SKIP the drive of a warp as another character also ends a story
 *                 movie of its opening (warp.h warp_set_movie_end), as the play apps do; SA_WARP_MOVIE_END=0 turns
 *                 that off for a comparison. SA_SKIP_PAD=1 takes presses from the pad word too (tests of the press
 *                 rules), refused together with SA_PRESS_START and SA_PRESS_START40. Off: nothing of it runs
 *                 but the watch a replay needs for the stop fence. SA_SKIP_ROWS=CM (two digits, default 11) the
 *                 switches (cutscenes, movies; the 3DS apps keep both on). A replay applies the log's skip records.
 *                 SA_SKIP_AUTO=N (tests) a script press N fields after each scene or movie begins.
 *                 SA_SKIP_TRACE=1 the watched words' changes; 2 also the proving trace (skip_trace2 below).
 *                 SA_SKIP_NODEFER=1 (research: the proving tool's negative control) a press in a scene's start-up
 *                 is taken at once instead of waiting for the start task (sceneskip_set_defer).
 *   SA_IPROF_DIR=dir (build with -DSA_INTERP_PROFILE) the interpreted-PC
 *                 profile (core/iprof.c) per window: dir/WWW_lvLLaA.txt at
 *                 each (game mode, level, act) change, dir/WWW_exit.txt at
 *                 the end (tools/recomp/interp_report.py reads them). */
#include "core/hw/dc_hw.h"
#include "core/hw/mem.h"
#include "core/game/warp.h"
#include "core/game/warp_targets.h"
#include "core/game/replog.h"
#include "core/game/sawarp.h"
#include "core/game/sceneskip.h"
#include "core/game/fps60.h"
#include "core/fast/lagstep.h"
#include "core/recomp.h"
#include "core/sh4.h"
#include "core/natives/movie_native.h"
#ifdef SA_INTERP_PROFILE
#include "core/iprof.h"
#include "host_env.h"
#endif

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void host_vmu_log_line(FILE *f);
void sceneprove_open(void);           /* sceneprove.c: the scene skip's proving log (SA_PROVE, SA_PROVE_RACE) */
void sceneprove_boundary(u32 frame);
int chaos7bot_rings(u32 *addr, u32 *val); /* chaos7bot.c: the last fight's bot (SA_CHAOS7_RINGS) */

static FILE *g_dl;              /* the framelog's log.txt, or NULL */
static int g_live, g_shadow, g_replaying;
static WarpScript g_script;
static int g_have_script;
static RepLog g_rl;
static u32 g_last_hash = 0xFFFFFFFFu, g_hash_due = 0xFFFFFFFFu;
static u32 g_boundary;
static u32 g_sp_every, g_sp_passes, g_sp_bad; /* SA_SPAN_PROBE (span_probe below) */
static u64 g_sp_kind[3], g_sp_buckets;
static RecompSpanWork g_sp_work;
/* SA_SKIP, the card closed (not SA_SKIP_REAL), SA_SKIP_PAD, SA_SKIP_TRACE, SA_SKIP_AUTO and its next press */
static int g_skip, g_skip_closed = 1, g_skip_pad, g_skip_trace, g_skip_auto = -1;
/* SA_PROVE_WARP_IDLE=1 (sceneprove research only): the skip never waits for a warp in flight, not even on its way (in
 * the place it goes to the skip does not wait anyhow: warp_busy) */
static int g_prove_warp_idle;
/* SA_PROVE_TITLE_SET=1 (sceneprove research only): a script's "char C" story start gets the rest of what the title's
 * Adventure writes for that character (the warp machine writes the character word alone): the story index u8
 * 0x8C78B39D and the last-story word u32 0x8C1BFF5C = 0, in the same boundary, as logged pokes ("prove:"), so a
 * replay makes them too and the shadow check passes them by */
static int g_prove_title, g_prove_title_done;
static u32 g_skip_ctx, g_skip_auto_at = 0xFFFFFFFFu;
static int g_test_rings = -1; /* SA_TEST_RINGS, -1 off */
static struct { int lv, act; char how; f32 at[3]; } g_go[48]; /* SA_TEST_GO: its places, how 0, 'w', 'm', 's', 'a', 'r', 'k', 't', 'o' or 'q' */
static int g_go_n, g_go_i = -1, g_go_arm, g_go_end; /* ... the one under way, 1 = arm its warp, 1 = the list's end */
static int g_go_run, g_go_start; /* 1: on foot to g_go[g_go_i].at (test_walk); 1: START held (GAME OVER) */

/* the replayed log's warp:/poke: lines, in order (shadow check, framelog copy) */
typedef struct LLine { u32 frame; int cmd, skip; char *text; } LLine;
static LLine *g_ll;
static u32 g_ll_n, g_ll_cap, g_ll_i, g_ll_copy, g_cmd_i;
static u32 g_sh_ok, g_sh_bad, g_sh_extra, g_sh_first;
static char g_sh_want[200], g_sh_got[200];

/* arrival checks and bad pokes, as they happen */
static void rep_report(const char *line) { printf("%s\n", line); }

static void hash_line(u32 frame) {
    if (!g_dl || g_last_hash == frame) return;
    u32 h[3];
    dc_state_hash(&h[0], &h[1], &h[2]);
    fprintf(g_dl, "hash: frame %u %08X %08X %08X\n", (unsigned)frame, h[0], h[1], h[2]);
    g_last_hash = frame;
}

/* main.c: it wrote a hash line for this boundary */
void datarun_hashed(u32 frame) { g_last_hash = frame; }
/* main.c: a hash is due at this boundary (the one after an arrival) */
int datarun_hash_due(u32 frame) { return g_hash_due == frame; }

static void live_log(const char *line) {
    printf("%s\n", line);
    if (g_dl) fprintf(g_dl, "%s\n", line);
    if (strstr(line, " arrived ") || strstr(line, " arrived-other ") || strstr(line, " route-arrived "))
        g_hash_due = g_boundary + 1;
}

static void live_poke(u32 frame, u32 addr, int size, u32 val, u32 old, u32 req, const char *why) {
    (void)addr; (void)size; (void)val; (void)old; (void)req; (void)why;
    hash_line(frame); /* the state before the boundary's first write */
}

/* the scene skip's lines: the state before its first write is hashed, as for the warp machine's */
static void skip_log(const char *line) {
    if (!strncmp(line, "poke: ", 6)) hash_line(g_boundary);
    printf("%s\n", line);
    if (g_dl) fprintf(g_dl, "%s\n", line);
}
#if MOVIE_NATIVE_ON
static void skip_fence(int on) { movie_native_stop_fence(on); }
#else
#define skip_fence NULL
#endif
static void skip_replay_stop(void) { sceneskip_replay_stop(); }
static int skip_cpu(u32 *pc, u32 *r15) {
    *pc = g_cpu.pc;
    *r15 = g_cpu.r[15];
    return 1;
}
static int is_skip_line(const char *line) {
    return !strncmp(line, "skip: ", 6) || strstr(line, " scene_skip:") || strstr(line, " movie_skip:") ||
           strstr(line, " prove:") || strstr(line, " chaos7:") || strstr(line, " test:");
}

/* SA_PROVE_TITLE_SET: after the warp machine's boundary, once, at the story start (game mode 0x10) of a character
 * other than Sonic */
static void prove_poke(u32 frame, u32 a, int size, u32 val, const char *why) {
    u32 old = sa_rd(a, size);
    if (old == val) return;
    char line[160];
    snprintf(line, sizeof line, "poke: frame %u w%d %08X %0*X old %0*X req 0 %s", (unsigned)frame, size * 8,
             (unsigned)a, size * 2, (unsigned)val, size * 2, (unsigned)old, why);
    hash_line(frame);
    printf("%s\n", line);
    if (g_dl) fprintf(g_dl, "%s\n", line);
    sa_write(a, size, val);
}
static void prove_title_set(u32 frame) {
    if (g_prove_title_done || sa_rd32(SA_V_GAMEMODE) != 0x10) return;
    u32 ch = sa_rd(SA_V_CHAR, 2);
    int idx = ch == 2 ? 1 : ch == 3 ? 2 : ch == 5 ? 3 : ch == 7 ? 4 : ch == 6 ? 5 : -1; /* warp.c story_index */
    if (idx < 0) return; /* Sonic (index 0, the title's own) or not written yet */
    prove_poke(frame, 0x8C78B39Du, 1, (u32)idx, "prove:story_index");
    prove_poke(frame, 0x8C1BFF5Cu, 4, 0, "prove:last_story");
    g_prove_title_done = 1;
}

/* SA_TEST_RINGS=N, at each boundary: the count to N at the first one of a boss's load (level state 1; live only, a
 * replay has the poke), and the lines the gate boss-rings reads: "made" the first boundary with a player object,
 * "control" the first with the controls his, "left" the count when the level is over */
static void test_rings(u32 frame) {
    static u32 was_ls, was_rings, lv, act;
    static int made, control;
    const u32 ls = sa_rd16(SA_V_LSTATE), rings = sa_rd16(SA_V_RINGS), mode = sa_rd32(SA_V_GAMEMODE);
    const int play = (mode == 4 || mode == 5) && sa_rd32(SA_V_PLAYER1) != 0;
    if (made && (!play || lv != sa_rd16(SA_V_LEVEL) || act != sa_rd16(SA_V_ACT))) {
        printf("rings: frame %u level %u act %u left with %u\n", (unsigned)frame, lv, act, was_rings);
        made = control = 0;
    }
    if (play && !made) {
        lv = sa_rd16(SA_V_LEVEL);
        act = sa_rd16(SA_V_ACT);
        made = 1;
        printf("rings: frame %u level %u act %u made with %u\n", (unsigned)frame, lv, act, rings);
    }
    if (made && !control && ls == 0xF && sa_rd8(SA_V_CTRL) && sa_rd8(SA_V_CTRL_P1) && sa_rd32(SA_V_EVENT) == 0xFFFFFFFFu) {
        control = 1;
        printf("rings: frame %u level %u act %u control with %u\n", (unsigned)frame, lv, act, rings);
    }
    const u32 to = sa_rd16(SA_V_LEVEL);
    if (g_live && ls == 1 && was_ls != 1 && to >= SA_LEVEL_BOSS_FIRST && to <= SA_LEVEL_BOSS_LAST)
        prove_poke(frame, SA_V_RINGS, 2, (u32)g_test_rings, "test:rings");
    was_ls = ls;
    was_rings = rings;
}

/* SA_TEST_GO: its list, and at each boundary the next place once the last one has been loaded and has had 30 fields of
 * free play in a row (SA_PRESS_START40 pauses and goes on every 40; a warp is armed in the next input phase,
 * datarun_input, as the script's are) */
static void test_go_parse(const char *p) {
    while (*p) {
        int used = 0, more = 0;
        const int w = *p && strchr("wmsarktoq", *p) != NULL, at = *p == 'a' || *p == 'r';
        if (g_go_n >= (int)(sizeof g_go / sizeof *g_go) ||
            sscanf(p + w, "%d,%d%n", &g_go[g_go_n].lv, &g_go[g_go_n].act, &used) != 2 ||
            (at && sscanf(p + w + used, ":%f,%f,%f%n", &g_go[g_go_n].at[0], &g_go[g_go_n].at[1],
                           &g_go[g_go_n].at[2], &more) != 3)) {
            fprintf(stderr, "SA_TEST_GO: \"%s\" (L,A;wL,A;mL,A;sL,A;aL,A:X,Y,Z;rL,A:X,Y,Z;kL,A;tL,A;oL,A;qL,A;... at most %d)\n", p,
                    (int)(sizeof g_go / sizeof *g_go));
            exit(1);
        }
        g_go[g_go_n++].how = w ? *p : 0;
        p += w + used + more;
        while (*p == ';' || *p == ' ') p++;
    }
}
/* "aL,A:X,Y,Z": the player's place (his object's three floats, sa_vars.h SA_V_PLAYER0) written, so that the gate or the
 * door that stands there takes him on */
static void test_put(u32 frame, const f32 *at) {
    const u32 w = sa_rd32(SA_V_PLAYER0);
    for (u32 i = 0; i < 3; i++) {
        u32 v;
        memcpy(&v, &at[i], 4);
        prove_poke(frame, w + 0x20 + 4 * i, 4, v, "test:put");
    }
}
static f32 rdf(u32 a) {
    const u32 v = sa_rd32(a);
    f32 f;
    memcpy(&f, &v, 4);
    return f;
}
/* "rL,A:X,Y,Z": the stick towards X,Z, as seen from the camera */
#define CAM_VIEW 0x8C788910u /* f32[3]: the camera's view as a unit vector (chaos7bot.c) */
static void test_walk(DcInput *in) {
    const u32 w = sa_rd32(SA_V_PLAYER0);
    if (!g_go_run || !w || g_go_i < 0 || g_go_i >= g_go_n) return;
    const f32 dx = g_go[g_go_i].at[0] - rdf(w + 0x20), dz = g_go[g_go_i].at[2] - rdf(w + 0x28), dl = sqrtf(dx * dx + dz * dz);
    const f32 vx = rdf(CAM_VIEW), vz = rdf(CAM_VIEW + 8), vl = sqrtf(vx * vx + vz * vz);
    if (dl > 1 && vl > 0.05f) {
        in->joyx = (s8)lrintf(127 * (dz * vx - dx * vz) / (dl * vl));
        in->joyy = (s8)lrintf(-127 * (dx * vx + dz * vz) / (dl * vl));
    }
}
/* SA_GO_LOG=N */
static void test_at(u32 frame) {
    static int every = -1;
    if (every < 0) every = getenv("SA_GO_LOG") ? atoi(getenv("SA_GO_LOG")) : 0;
    const u32 w = sa_rd32(SA_V_PLAYER0), mode = sa_rd32(SA_V_GAMEMODE);
    if (every <= 0 || frame % (u32)every || !w || (mode != 4 && mode != 5)) return;
    printf("at: frame %u lv %u act %u state %X xyz %.1f %.1f %.1f ang %04X mode %d time %d:%02d.%02d %s rings %d lives %d"
           " ctrl %u%u ev %d music %d cam %.0f %.0f %.0f restart %04X %u %.1f %.1f %.1f\n",
           (unsigned)frame, sa_rd16(SA_V_LEVEL), sa_rd16(SA_V_ACT), sa_rd16(SA_V_LSTATE), rdf(w + 0x20), rdf(w + 0x24),
           rdf(w + 0x28), sa_rd16(w + 0x18), (int)(s8)sa_rd8(w), (int)(s8)sa_rd8(SA_V_TIME_MIN), (int)(s8)sa_rd8(SA_V_TIME_SEC),
           (int)(s8)sa_rd8(SA_V_TIME_FRAMES), sa_rd32(0x8C1BF0D8u) ? "runs" : "stands", (int)(s16)sa_rd16(SA_V_RINGS),
           (int)(s8)sa_rd8(SA_V_LIVES), sa_rd8(SA_V_CTRL), sa_rd8(SA_V_CTRL_P1), (int)sa_rd32(SA_V_EVENT),
           (int)sa_rd32(0x8C5FB9F0u), rdf(CAM_VIEW - 12), rdf(CAM_VIEW - 8), rdf(CAM_VIEW - 4), sa_rd16(SA_V_RESTART),
           sa_rd32(SA_V_RESTART + 8), rdf(SA_V_RESTART + 12), rdf(SA_V_RESTART + 16), rdf(SA_V_RESTART + 20));
}
static int go_warps(int i) { return g_go[i].how == 'w' || g_go[i].how == 'm'; }
/* the act of the game an entry is in: a warp's row may be a place inside another act (warp_targets.h) */
static int go_act(int i) {
    const WarpPlace *p = warp_place((int)sa_rd16(SA_V_CHAR), g_go[i].lv, g_go[i].act);
    return go_warps(i) && p ? p->in : g_go[i].act;
}
static void test_go(u32 frame) {
    static int calm, loaded, near, wait, puts, dead;
    const u32 ls = sa_rd16(SA_V_LSTATE), mode = sa_rd32(SA_V_GAMEMODE);
    if (g_go_i >= g_go_n) return;
    if (g_go_i < 0 && g_go[0].how == 's') g_go_i = 0;
    /* (-1: the story's first place, wherever that is) */
    const int here = g_go_i < 0 || (sa_rd16(SA_V_LEVEL) == g_go[g_go_i].lv && (int)sa_rd16(SA_V_ACT) == go_act(g_go_i));
    if (g_go_i < 0 || (here && (ls == 1 || ls == 0x16))) loaded = 1;
    const int free_play = (mode == 4 || mode == 5) && ls == 0xF && sa_rd8(SA_V_CTRL) && sa_rd8(SA_V_CTRL_P1) &&
                          sa_rd32(SA_V_EVENT) == 0xFFFFFFFFu && sa_rd32(SA_V_PLAYER1) && !sa_rd16(SA_V_EXIT_REQ);
    if (near && here) loaded = 1;
    if (!here && g_go[g_go_i].how == 'a' && free_play && ++wait >= 60 && puts < 12) {
        wait = 0;
        puts++;
        test_put(frame, g_go[g_go_i].at);
    }
    if (here && !near && !loaded && g_go_i >= 0 && g_go[g_go_i].how == 'a' && free_play) { /* the act he is in: once */
        loaded = 1;
        test_put(frame, g_go[g_go_i].at);
    }
    if (g_go_i >= 0 && g_go[g_go_i].how == 'r') {
        const u32 w = sa_rd32(SA_V_PLAYER0);
        const f32 dx = w ? g_go[g_go_i].at[0] - rdf(w + 0x20) : 1e9f, dz = w ? g_go[g_go_i].at[2] - rdf(w + 0x28) : 0;
        if (here && !near && dx * dx + dz * dz < 20 * 20) loaded = 1;
        g_go_run = !loaded && free_play;
    }
    if (g_go_i >= 0 && (g_go[g_go_i].how == 'k' || g_go[g_go_i].how == 't' || g_go[g_go_i].how == 'o' ||
                         g_go[g_go_i].how == 'q')) {
        if (free_play && !dead && !loaded && ++wait >= 30) { /* the level's end as the game asks for it (test_go's head) */
            if (g_go[g_go_i].how == 'o') prove_poke(frame, SA_V_LIVES, 1, 0, "test:lives");
            prove_poke(frame, SA_V_EXIT_REQ, 2, g_go[g_go_i].how == 't' ? 4 : g_go[g_go_i].how == 'q' ? 6 : 2, "test:exit_req");
            wait = 0;
        }
        if (ls != 0xF && ls != 0x10 && ls != 4) dead = 1;
        if (dead && here && ls == 4) { loaded = 1; dead = 0; }
        g_go_start = ls == 0x13 && frame % 60 < 6; /* GAME OVER: Continue */
    }
    calm = loaded && here && free_play ? calm + 1 : 0;
    if (calm < 30) return;
    calm = loaded = wait = puts = 0;
    if (g_go_i >= 0) { /* what a player reads for it (tools/gates.sh section-order) */
        const int c = (int)sa_rd16(SA_V_CHAR), l = g_go[g_go_i].lv, a = g_go[g_go_i].act, row = warp_here();
        int n = 0, k = warp_section(c, l, row, &n);
        printf("go: frame %u char %d %c%d,%d section %d of %d \"%s\"\n", (unsigned)frame, c,
               g_go[g_go_i].how ? g_go[g_go_i].how : ' ', l, a, k, n, warp_place_name(c, l, row));
    }
    if (++g_go_i >= g_go_n) {
        g_go_end = 1;
        return;
    }
    /* another act of the same level: a field's area and a stage's next act come without a level load */
    near = sa_rd16(SA_V_LEVEL) == g_go[g_go_i].lv && (int)sa_rd16(SA_V_ACT) != go_act(g_go_i);
    if (g_go[g_go_i].how && !go_warps(g_go_i)) return;
    if (go_warps(g_go_i)) {
        g_go_arm = 1;
        return;
    }
    prove_poke(frame, SA_V_NEXT_LEVEL, 2, (u32)g_go[g_go_i].lv, "test:next_level");
    prove_poke(frame, SA_V_NEXT_ACT, 2, (u32)g_go[g_go_i].act, "test:next_act");
    prove_poke(frame, SA_V_EXIT_REQ, 2, 3, "test:exit_req");
}

static void shadow_log(const char *line) {
    while (g_ll_i < g_ll_n && g_ll[g_ll_i].skip) g_ll_i++; /* the scene skip's lines: not the machine's */
    if (g_ll_i >= g_ll_n) {
        g_sh_extra++;
        if (!g_sh_first) {
            g_sh_first = g_boundary ? g_boundary : 1;
            snprintf(g_sh_want, sizeof g_sh_want, "(end of the log)");
            snprintf(g_sh_got, sizeof g_sh_got, "%s", line);
        }
        return;
    }
    const char *want = g_ll[g_ll_i].text;
    if (!strcmp(want, line)) g_sh_ok++;
    else {
        g_sh_bad++;
        if (!g_sh_first) {
            g_sh_first = g_ll[g_ll_i].frame ? g_ll[g_ll_i].frame : 1;
            snprintf(g_sh_want, sizeof g_sh_want, "%s", want);
            snprintf(g_sh_got, sizeof g_sh_got, "%s", line);
        }
        if (g_sh_bad <= 20) printf("shadow: MISMATCH want '%s'\n        got  '%s'\n", want, line);
    }
    g_ll_i++;
}

static void add_line(const char *line) {
    unsigned fr;
    if (sscanf(line, "warp: frame %u", &fr) != 1 && sscanf(line, "poke: frame %u", &fr) != 1 &&
        sscanf(line, "skip: frame %u", &fr) != 1)
        return;
    size_t l = strlen(line);
    if (!l || line[l - 1] != '\n') return; /* a line cut by closing the emulator */
    if (g_ll_n == g_ll_cap) {
        g_ll_cap = g_ll_cap ? g_ll_cap * 2 : 1024;
        g_ll = (LLine *)realloc(g_ll, g_ll_cap * sizeof *g_ll);
        if (!g_ll) { fprintf(stderr, "warprun: out of memory\n"); exit(1); }
    }
    LLine *x = &g_ll[g_ll_n++];
    x->frame = fr;
    x->text = (char *)malloc(l);
    memcpy(x->text, line, l - 1);
    x->text[l - 1] = 0;
    u32 cf;
    x->cmd = !strncmp(line, "warp: ", 6) && warp_command_line(line, &cf);
    x->skip = is_skip_line(line);
}

#ifdef SA_INTERP_PROFILE
static const char *g_ip_dir;
static char *g_ip_buf;
static void iprof_write(const IprofWindow *w, const char *suffix) {
    char path[600], hdr[300];
    snprintf(hdr, sizeof hdr, "# sarecomp interp profile v1 build host-runner session host window %03u frames %u-%u level %u"
             " act %u char %u mode %X", w->win, w->from, w->to, w->lv, w->act, w->ch, w->mode);
    int need = iprof_dump_size();
    g_ip_buf = (char *)host_realloc(g_ip_buf, (size_t)need + 1);
    int len = iprof_dump(g_ip_buf, need + 1, hdr);
    if (len > need) len = need;
    if (suffix) snprintf(path, sizeof path, "%s/%03u_%s.txt", g_ip_dir, w->win, suffix);
    else snprintf(path, sizeof path, "%s/%03u_lv%02ua%u.txt", g_ip_dir, w->win, w->lv, w->act);
    FILE *f = fopen(path, "wb");
    if (f) { fwrite(g_ip_buf, 1, (size_t)len, f); fclose(f); }
}
#endif

/* After the framelog is open (flog may be NULL). Returns 1 when anything here is active. */
int datarun_open(const char *replay, FILE *flog) {
    g_dl = flog;
    sceneprove_open();
    const char *script = getenv("SA_WARP_SCRIPT");
    const char *bot = getenv("SA_WARP");
    g_shadow = getenv("SA_WARP_SHADOW") && getenv("SA_WARP_SHADOW")[0] != '0';
#ifdef SA_INTERP_PROFILE
    if ((g_ip_dir = getenv("SA_IPROF_DIR")) != NULL) {
        if (!iprof_init()) { fprintf(stderr, "SA_IPROF_DIR: out of memory\n"); exit(1); }
        printf("iprof: interpreted-PC profile windows -> %s\n", g_ip_dir);
    }
#else
    if (getenv("SA_IPROF_DIR")) { fprintf(stderr, "SA_IPROF_DIR needs a build with -DSA_INTERP_PROFILE\n"); exit(1); }
#endif
    if (getenv("SA_SPAN_PROBE")) {
        g_sp_every = (u32)atoi(getenv("SA_SPAN_PROBE"));
        if (g_sp_every) printf("span probe: every %u boundaries (host test, SA_SPAN_PROBE)\n", (unsigned)g_sp_every);
    }
    g_skip = getenv("SA_SKIP") && getenv("SA_SKIP")[0] && getenv("SA_SKIP")[0] != '0';
    g_skip_closed = !(getenv("SA_SKIP_REAL") && getenv("SA_SKIP_REAL")[0] == '1');
    g_skip_pad = getenv("SA_SKIP_PAD") && getenv("SA_SKIP_PAD")[0] == '1';
    g_skip_trace = getenv("SA_SKIP_TRACE") ? atoi(getenv("SA_SKIP_TRACE")) : 0;
    g_prove_warp_idle = getenv("SA_PROVE_WARP_IDLE") && getenv("SA_PROVE_WARP_IDLE")[0] == '1';
    g_prove_title = getenv("SA_PROVE_TITLE_SET") && getenv("SA_PROVE_TITLE_SET")[0] == '1';
    if (getenv("SA_SKIP_AUTO")) g_skip_auto = atoi(getenv("SA_SKIP_AUTO"));
    if (getenv("SA_TEST_RINGS")) g_test_rings = atoi(getenv("SA_TEST_RINGS"));
    if (getenv("SA_TEST_GO")) test_go_parse(getenv("SA_TEST_GO"));
    if (g_skip_pad && (getenv("SA_PRESS_START") || getenv("SA_PRESS_START40"))) {
        fprintf(stderr, "SA_SKIP_PAD takes skip presses from the pad: not with SA_PRESS_START or SA_PRESS_START40\n");
        exit(1);
    }
    g_replog_cpu = skip_cpu;
    g_replog_movie_stop = skip_replay_stop;
    sceneskip_init(skip_log, skip_fence, g_skip && !replay);
    if (g_skip) {
        const char *rows = getenv("SA_SKIP_ROWS");
        if (rows && strlen(rows) == 2) sceneskip_set_rows(rows[0] == '1', rows[1] == '1');
        if (getenv("SA_SKIP_NODEFER") && getenv("SA_SKIP_NODEFER")[0] == '1') {
            sceneskip_set_defer(0);
            printf("skip: SA_SKIP_NODEFER: a press in a scene's start-up is taken at once (research)\n");
        }
        if (replay) printf("SA_SKIP: ignored in a replay (the recording's skip records make the writes)\n");
        else printf("skip: live, card %s, presses from %s\n", g_skip_closed ? "closed" : "real (SA_SKIP_REAL)",
                    g_skip_pad ? "the pad and the script (SA_SKIP_PAD)" : "the script's skip commands");
    }
    const char *fo = getenv("SA_WARP_FOLLOWER");
    const int follower = fo && fo[0] && fo[0] != '0';
    const char *ta = getenv("SA_WARP_TAILS");
    const int no_tails = ta && ta[0] == '0';
    const char *br = getenv("SA_WARP_BOSS_RINGS");
    const int boss_rings = br && br[0] && br[0] != '0';
    if (replay) {
        if (follower) printf("SA_WARP_FOLLOWER: ignored in a replay (the recording's poke: line makes the write)\n");
        if (no_tails) printf("SA_WARP_TAILS: ignored in a replay (the recording's poke: lines make the writes)\n");
        if (boss_rings) printf("SA_WARP_BOSS_RINGS: ignored in a replay (the recording's poke: lines make the writes)\n");
        if (script || bot) { fprintf(stderr, "SA_REPLAY replays a session's warps; SA_WARP_SCRIPT/SA_WARP make new ones\n"); exit(1); }
        FILE *f = fopen(replay, "r");
        if (!f) return 0;
        replog_init(&g_rl);
        char line[512];
        while (fgets(line, sizeof line, f)) {
            replog_line(&g_rl, line);
            if (g_shadow || flog) add_line(line);
        }
        fclose(f);
        replog_finish(&g_rl);
        if (g_rl.oom) { fprintf(stderr, "replay: out of memory reading %s\n", replay); exit(1); }
        g_replaying = 1;
        u32 ncmd = 0;
        for (u32 i = 0; i < g_ll_n; i++) ncmd += g_ll[i].cmd;
        printf("replay: %u hash lines, %u pokes, %u arrivals%s\n", g_rl.nhash, g_rl.npoke, g_rl.narr,
               g_shadow ? "; shadow check of the warp machine on" : "");
        if (g_shadow) {
            warp_init(NULL, shadow_log, 1);
            printf("shadow: %u warp:/poke: lines, %u commands\n", g_ll_n, ncmd);
        }
        return 1;
    }
    if (g_shadow) { fprintf(stderr, "SA_WARP_SHADOW needs SA_REPLAY\n"); exit(1); }
#ifdef SA_INTERP_PROFILE
    if (!script && !bot) return g_iprof != NULL || g_skip; /* the profile windows only */
#else
    if (!script && !bot) return g_skip; /* SA_SKIP alone: the module's watch, no press */
#endif
    g_live = 1;
    warp_init(live_poke, live_log, 0);
    if (flog) {
        fprintf(flog, "data: session host script \"%s\" bot \"%s\" extras 0 build host-runner %s\n", script ? script : "",
                bot ? bot : "", __DATE__);
    }
    if (script) {
        if (warp_script_parse(&g_script, script) < 0) {
            fprintf(stderr, "SA_WARP_SCRIPT: bad syntax (F:cmd;... with char C, warp L,A[,C], warpd L,A[,C],"
                            " menu L,A[,C], cancel, lives 0|1, extras 0|1, upgrades 0|1|2, follower 0|1, tails 0|1,"
                            " bossrings 0|1, btn MASK,N, end)\n");
            exit(1);
        }
        g_have_script = 1;
        const char *lv = getenv("SA_WARP_LIVES");
        warp_set_lives(!(lv && lv[0] == '0')); /* on unless SA_WARP_LIVES=0 */
        const char *up = getenv("SA_WARP_UPGRADES");
        /* on unless SA_WARP_UPGRADES=0; SA_WARP_UPGRADES=2: from the first warp on (the play app's mode) */
        warp_set_upgrades(up && !strcmp(up, "2") ? WARP_UPG_WARPED : !(up && up[0] == '0'));
        printf("data script: %d commands\n", g_script.n);
    }
    if (follower) warp_set_follower(1); /* "warp: frame 0 follower on" (a command line), before the bot's lines */
    if (no_tails) warp_set_tails(0);    /* "warp: frame 0 tails follows off" (a command line) */
    if (boss_rings) warp_set_boss_rings(1); /* "warp: frame 0 boss rings reset on" (a command line) */
    /* the drive ends a story movie of its opening (warp.h warp_set_movie_end), as the play app's always does: here
     * only where the scene skip is live to take its press (SA_SKIP), unless SA_WARP_MOVIE_END=0 (the comparison
     * without it). "warp: frame 0 movie end on" is a command line: a replay sets it from the recording */
    const char *me = getenv("SA_WARP_MOVIE_END");
    if (g_skip && !(me && me[0] == '0')) warp_set_movie_end(1);
    else if (me && me[0] != '0') printf("SA_WARP_MOVIE_END: needs SA_SKIP (the scene skip takes the drive's press)\n");
    return 1;
}

/* Input phase of field f+1 (dc_stats()->frames == f): the commands of frame f,
 * then the machine's neutral input. Returns 1 when the script ended the session. */
int datarun_input(int f, DcInput *in) {
    int end = 0;
    if (g_shadow) {
        while (g_cmd_i < g_ll_n && (!g_ll[g_cmd_i].cmd || g_ll[g_cmd_i].frame < (u32)f)) g_cmd_i++;
        for (; g_cmd_i < g_ll_n && g_ll[g_cmd_i].frame == (u32)f; g_cmd_i++)
            if (g_ll[g_cmd_i].cmd) {
                /* the command's line must be the next one the machine makes */
                char tmp[520];
                snprintf(tmp, sizeof tmp, "%s\n", g_ll[g_cmd_i].text);
                warp_feed_command(tmp);
            }
    }
    if (!g_live) {
        if (g_skip && !g_replaying) sceneskip_input((u32)f, in, 0, g_skip_closed, g_skip_pad);
        return 0;
    }
    if (g_have_script) {
        if (warp_script_run(&g_script, (u32)f)) end = 1;
        in->buttons |= (u16)warp_script_buttons(&g_script, (u32)f); /* "btn" (tests: pause) */
    }
    if (g_go_arm) { /* SA_TEST_GO: a warp of its list, or its end */
        warp_arm((u32)f, g_go[g_go_i].lv, g_go[g_go_i].act, g_go[g_go_i].how == 'm' ? WARP_VIA_MENU : WARP_VIA_SCRIPT);
        g_go_arm = 0;
    }
    test_walk(in); /* SA_TEST_GO: on foot */
    if (g_go_start) in->buttons |= DC_BTN_START;
    /* (SA_PRESS_START40's last tap, field 2,470, may have paused the game: nobody else goes on) */
    if (g_go_n && f >= 2500 && f % 40 >= 30 && f % 40 < 36 && sa_rd16(SA_V_LSTATE) == 0x10) in->buttons |= DC_BTN_START;
    if (g_go_end && !end) {
        warp_end((u32)f);
        end = 1;
    }
    WarpStatus st;
    warp_status(&st);
    if (st.neutral) memset(in, 0, sizeof *in);
    if (st.drive_input) { /* a warp as another character on its way to the story start: the machine's presses only */
        memset(in, 0, sizeof *in);
        in->buttons = (u16)st.pad;
    }
    if (g_skip) { /* after the machine's pad: a pad it has neutralised carries no press */
        if ((g_have_script && warp_script_skip(&g_script, (u32)f)) || (u32)f == g_skip_auto_at)
            sceneskip_request((u32)f, g_skip_closed);
        /* the drive's pad is a player's pad, as on the console (its presses: warp.c drive_press) */
        sceneskip_input((u32)f, in, 0, g_skip_closed, g_skip_pad || st.drive_input);
    }
    return end;
}

/* SA_SPAN_PROBE=N (host test of the console's wpk: query, recomp.c recomp_span_kind): at every N-th boundary of a
 * script, bot or replay session, every 64-byte stretch of main RAM that has table rows is asked its kind, as the
 * console's main loop asks for its listed buckets between two fields; the digest of the state the lookups read
 * (recomp_span_state_digest) must be the same before and after every pass, and a run with the probe must give the
 * state and hash lines of a run without it. The "span probe:" line at the end has the passes, the kinds and the work
 * (PCs and rows examined, code bytes hashed) a stretch. */
static void span_probe(u32 frame) {
    if (!g_sp_every || frame % g_sp_every || !g_recomp_block_count) return; /* (RECOMP_EMPTY: no directory) */
    const u64 d0 = recomp_span_state_digest();
    for (u32 p = 0; p < RECOMP_DIR; p++) {
        if (g_recomp_dir[p] == g_recomp_dir[p + 1]) continue;
        g_sp_kind[recomp_span_kind(0x8C000000u + (p << RECOMP_DIR_SHIFT), &g_sp_work)]++;
        g_sp_buckets++;
    }
    g_sp_passes++;
    if (recomp_span_state_digest() != d0) {
        if (!g_sp_bad)
            printf("span probe: MISMATCH: the lookups' state changed in the pass at frame %u\n", (unsigned)frame);
        g_sp_bad++;
    }
}

/* SA_SKIP_TRACE=2 (the scene skip's proofs, docs/design/scene-skip.md "The player's own save"; stdout only, reads only): at every
 * boundary while a scene or a movie runs, "skipb: F ev E st S park P run R gbr G" (S the scene thread's state, P 1
 * when it is parked in the frame wait, R 1 when it runs at this boundary, G 1 for the skip's GBR); every change of
 * the control byte, "skipc: F ctrl C mode M lv L act A"; and every byte of the saved state's sources that changed
 * since the last boundary, "skips: F ev E ADDR OLD NEW" (the record's checksum and step total left out). */
static void skip_trace2(u32 frame, u32 ev, u32 mv) {
    static const u32 reg[][2] = {{0x8C7988DCu, 0x8C7988E0u}, {0x8C7988E8u, 0x8C798E40u}, {0x8C799708u, 0x8C799CC8u},
                                 {0x8C752B20u, 0x8C752B21u}};
    static u8 prev[0x564 + 0x5C0 + 8];
    static int have;
    static u32 lctrl = 0x100;
    u32 k = 0;
    for (u32 r = 0; r < 4; r++)
        for (u32 a = reg[r][0]; a < reg[r][1]; a++, k++) {
            u8 v = sa_rd8(a);
            if (have && v != prev[k]) printf("skips: %u ev %X %08X %02X %02X\n", (unsigned)frame, ev, a, prev[k], v);
            prev[k] = v;
        }
    have = 1;
    u32 ctrl = sa_rd8(SA_V_CTRL);
    if (ctrl != lctrl)
        printf("skipc: %u ctrl %u mode %X lv %u act %u\n", (unsigned)frame, ctrl, sa_rd32(SA_V_GAMEMODE),
               sa_rd16(SA_V_LEVEL), sa_rd16(SA_V_ACT));
    lctrl = ctrl;
    if ((s32)ev < 0 && !mv) return;
    u32 t = sa_rd32(SK_HANDLE) == SK_DESC ? sa_rd32(SK_DESC + 4) : 0, st = 0, park = 0, run = 0;
    if (t && (t & 0x1C000000u) == 0x0C000000u) {
        u32 top = sa_rd32(t + 20), sp = sa_rd32(t + 16), m = RAM_SIZE - 1;
        st = sa_rd32(t + 32);
        run = (sa_rd32(SK_CURTHR) & m) == (t & m) || ((g_cpu.r[15] & m) >= (t & m) && (g_cpu.r[15] & m) <= (top & m)) ||
              ((g_cpu.pc & m) >= (SK_THRLIB_LO & m) && (g_cpu.pc & m) < (SK_THRLIB_HI & m));
        park = (top & 0x1C000000u) == 0x0C000000u && (sp & m) + 64 <= (top & m) &&
               (sa_rd32(sp + 60) & m) == (SK_FRAMEWAIT & m);
    }
    printf("skipb: %u ev %X st %u park %u run %u gbr %u\n", (unsigned)frame, ev, st, park, run, g_cpu.gbr == SK_GBR);
}

/* Boundary `frame`, after main.c's hash checks of that boundary. */
void datarun_boundary(u32 frame) {
    g_boundary = frame;
    span_probe(frame);
    if (g_live) {
        warp_set_cpu(g_cpu.pc, g_cpu.pr, g_cpu.r[15]); /* the game mode is written only between two game frames */
        warp_boundary(frame);
    }
    if (g_live && g_prove_title) prove_title_set(frame);
    u32 ca, cv;
    if (g_live && chaos7bot_rings(&ca, &cv)) prove_poke(frame, ca, 2, cv, "chaos7:rings");
    if (g_test_rings >= 0) test_rings(frame);
    if (g_live && g_go_n) test_go(frame);
    test_at(frame);
    if (g_skip || g_replaying) { /* live: the watch and a request's writes; a replay: the watch (the stop fence) */
        SkipCpu c = {g_cpu.pc, g_cpu.r[15], g_cpu.gbr, g_cpu.mach, g_cpu.macl, g_cpu.fr[12], g_cpu.fr[13],
                     g_cpu.fr[14], g_cpu.fr[15]};
        sceneskip_boundary(frame, &c, g_skip_closed, g_live && !g_prove_warp_idle ? warp_busy() : 0, 1);
        if (g_skip_auto >= 0 && sceneskip_context() != g_skip_ctx) { /* SA_SKIP_AUTO: a new scene or movie */
            g_skip_ctx = sceneskip_context();
            g_skip_auto_at = frame + (u32)g_skip_auto;
        }
        if (g_skip_trace) { /* SA_SKIP_TRACE=1: the watched words' changes (to stdout only) */
            static u32 lev = 1, lh = 1, lmv = 9, lmode = 99, lst = 99;
            u32 ev = sa_rd32(SA_V_EVENT), h = sa_rd32(SK_HANDLE), mv = (u32)sceneskip_movie_on(),
                mode = sa_rd32(SA_V_GAMEMODE), st = mv ? sa_rd32(SK_MV_STATE) : 99;
            if (ev != lev || h != lh || mv != lmv || mode != lmode || st != lst)
                printf("skiptrace: frame %u mode %X event %X handle %08X movie %u state %u possible %d entry %08X"
                       " w64 %08X w256 %08X\n", (unsigned)frame, mode, ev, h, mv, st, sceneskip_possible(g_skip_closed),
                       h ? sa_rd32(SK_DESC) : 0, h ? sceneskip_fnv(sa_rd32(SK_DESC), 64) : 0,
                       h ? sceneskip_fnv(sa_rd32(SK_DESC), 256) : 0);
            /* the level's camera: in its first frames, past them, or lost (its place no number: nothing is drawn);
             * its first region's mode, "bare" when that has no place without parameters (SK_CAMSTART) */
            static int lcam = -1;
            int cam = sa_rd32(SK_CAMFRAMES) > SK_CAMSTART;
            for (u32 i = 0; i < 3; i++)
                if ((sa_rd32(0x8C6B6E0Cu + i * 4) & 0x7FFFFFFFu) > 0x7F800000u) cam = 2;
            if (cam != lcam) {
                u32 reg = sa_rd32(SK_CAMREGIONS), m = (reg & 0x1C000000u) == 0x0C000000u ? sa_rd8(reg) : 0xFF;
                printf("skipcam: %u ev %X lstate %X frames %u %s mode %02X%s\n", (unsigned)frame, ev,
                       sa_rd16(SA_V_LSTATE), sa_rd32(SK_CAMFRAMES), cam == 2 ? "LOST" : cam ? "runs" : "starts", m,
                       m != 0xFF && sa_rd32(SK_CAMMODES) && sa_rd32(sa_rd32(SK_CAMMODES) + m * 16 + 12) ? " bare" : "");
            }
            lcam = cam;
            lev = ev; lh = h; lmv = mv; lmode = mode; lst = st;
            if (g_skip_trace >= 2) skip_trace2(frame, ev, mv);
        }
    }
    if (g_replaying) {
        if (g_shadow) { /* dry: sees the state before the logged pokes, as the session did */
            warp_set_cpu(g_cpu.pc, g_cpu.pr, g_cpu.r[15]);
            warp_boundary(frame);
        }
        replog_boundary(&g_rl, frame, rep_report);
        if (g_dl) /* the replayed lines, so this run's log replays too */
            for (; g_ll_copy < g_ll_n && g_ll[g_ll_copy].frame <= frame; g_ll_copy++)
                fprintf(g_dl, "%s\n", g_ll[g_ll_copy].text);
    }
#ifdef SA_INTERP_PROFILE
    if (g_iprof) {
        IprofWindow w;
        if (iprof_window(frame, &w)) {
            iprof_write(&w, NULL);
            iprof_reset(frame);
        }
    }
#endif
    sceneprove_boundary(frame);
}

/* The 60 fps option in a replay: the logged wishes before field `frame` runs, and each switch this
 * run makes checked against the log's (core/game/replog.c). */
void datarun_fps60_input(u32 frame) {
    if (g_replaying) replog_fps60_wants(&g_rl, frame, fps60_want);
}
int datarun_fps60_switch(const char *line) { return g_replaying ? replog_fps60_switch(&g_rl, line, rep_report) : 1; }

/* The lag step in a replay (core/fast/lagstep.h): the logged wishes before field `frame` runs, and each decision line
 * this run makes checked against the log's. */
void datarun_lag_input(u32 frame) {
    if (g_replaying) replog_lag_wants(&g_rl, frame, lagstep_want);
}
int datarun_lag_switch(const char *line) { return g_replaying ? replog_lag_switch(&g_rl, line, rep_report) : 1; }

/* The replay's hash checkpoints of boundary frame. */
const RepHash *datarun_hashes(u32 frame, u32 *n) {
    if (!g_replaying) { *n = 0; return NULL; }
    return replog_hashes(&g_rl, frame, n);
}
u32 datarun_hash_lines(void) { return g_replaying ? g_rl.nhash : 0; }

/* End of the run (the last boundary): verdict parts. Returns the mismatches. */
int datarun_close(u32 last, u32 *first_bad, char *summary, int n) {
    if (g_sp_every) {
        const double nb = g_sp_buckets ? (double)g_sp_buckets : 1.0;
        printf("span probe: %u passes, %llu stretches (v %llu, t %llu, n %llu), a stretch %.2f PCs %.2f rows %.1f bytes"
               " hashed, map %d, state %s\n", (unsigned)g_sp_passes, (unsigned long long)g_sp_buckets,
               (unsigned long long)g_sp_kind[RECOMP_SPAN_V2], (unsigned long long)g_sp_kind[RECOMP_SPAN_THR],
               (unsigned long long)g_sp_kind[RECOMP_SPAN_NONE], g_sp_work.pcs / nb, g_sp_work.rows / nb,
               g_sp_work.bytes / nb, recomp_span_map(), g_sp_bad ? "CHANGED" : "unchanged");
    }
#ifdef SA_INTERP_PROFILE
    if (g_iprof) {
        IprofWindow w;
        iprof_window(last, &w);
        w.to = last;
        w.win = g_iprof->win; w.from = g_iprof->from; w.mode = g_iprof->mode; w.lv = g_iprof->lv; w.act = g_iprof->act;
        w.ch = g_iprof->ch;
        iprof_write(&w, "exit");
    }
#endif
    if (g_live) {
        WarpStatus st;
        warp_status(&st);
        printf("data: %u pokes, %u requests, last outcome %d\n", st.pokes, st.req, st.outcome);
    }
    if (g_skip && !g_replaying) {
        const SkipStats *k = sceneskip_stats();
        printf("skip: %u presses, %u scenes, %u movies skipped, %u refused\n", k->presses, k->scenes, k->movies,
               k->refused);
    }
    if (g_replaying && (g_rl.nskip || g_rl.movie_stops))
        printf("replay skip: %u scene records (%u written, %u refused), %u movie stops\n", g_rl.nskip, g_rl.skip_ok,
               g_rl.skip_bad, g_rl.movie_stops);
    if (!g_replaying) { if (summary && n) summary[0] = 0; return 0; }
    /* logged fps60 switches this run did not make before its end: missing */
    u32 fsw_after = replog_fps60_switches_after(&g_rl, last), fsw_missing = g_rl.nfsw - g_rl.ifsw - fsw_after;
    if (fsw_missing) {
        printf("replay fps60 MISMATCH: %u logged switches before frame %u not made\n", fsw_missing, (unsigned)last);
        if (!g_rl.first_bad) g_rl.first_bad = g_rl.fsw[g_rl.ifsw].frame ? g_rl.fsw[g_rl.ifsw].frame : 1;
    }
    /* the same for the lag step's decision lines */
    u32 lsw_after = replog_lag_switches_after(&g_rl, last), lsw_missing = g_rl.nlsw - g_rl.ilsw - lsw_after;
    if (lsw_missing) {
        printf("replay lag MISMATCH: %u logged decision lines before frame %u not made\n", lsw_missing, (unsigned)last);
        if (!g_rl.first_bad) g_rl.first_bad = g_rl.lsw[g_rl.ilsw].frame ? g_rl.lsw[g_rl.ilsw].frame : 1;
    }
    int bad = (int)(g_rl.poke_bad + g_rl.arr_bad + g_rl.fsw_bad + fsw_missing + g_rl.lsw_bad + lsw_missing);
    u32 fb = g_rl.first_bad;
    u32 pa = replog_pokes_after(&g_rl, last), aa = replog_arrivals_after(&g_rl, last);
    int k = snprintf(summary, (size_t)n, ", %u pokes (%u bad), %u arrivals (%u bad)", g_rl.poke_ok + g_rl.poke_bad,
                     g_rl.poke_bad, g_rl.arr_ok + g_rl.arr_bad, g_rl.arr_bad);
    if ((g_rl.nfsw || g_rl.fsw_ok || g_rl.fsw_bad) && k > 0 && k < n)
        k += snprintf(summary + k, (size_t)(n - k), ", %u fps60 switches (%u bad)", g_rl.fsw_ok + g_rl.fsw_bad + fsw_missing,
                      g_rl.fsw_bad + fsw_missing);
    if ((g_rl.nlsw || g_rl.lsw_ok || g_rl.lsw_bad || g_rl.have_lag) && k > 0 && k < n)
        k += snprintf(summary + k, (size_t)(n - k), ", %u lag switches (%u bad)",
                      g_rl.lsw_ok + g_rl.lsw_bad + lsw_missing, g_rl.lsw_bad + lsw_missing);
    if ((pa || aa) && k > 0 && k < n) snprintf(summary + k, (size_t)(n - k), " (%u pokes, %u arrivals after the end)", pa, aa);
    if (g_shadow) {
        /* A line the machine should have made by the last boundary is missing; a command
         * logged at the last boundary (a script's end) belongs to the input phase of a field
         * this run does not have: after the end, like the lines beyond it. */
        u32 missing = 0;
        for (u32 i = g_ll_i; i < g_ll_n; i++) /* the scene skip's lines are not the machine's */
            missing += !g_ll[i].skip && (g_ll[i].frame < last || (g_ll[i].frame == last && !g_ll[i].cmd));
        if (missing && !g_sh_first) {
            for (u32 i = g_ll_i; i < g_ll_n; i++)
                if (!g_ll[i].skip && (g_ll[i].frame < last || (g_ll[i].frame == last && !g_ll[i].cmd))) {
                    g_sh_first = g_ll[i].frame ? g_ll[i].frame : 1;
                    snprintf(g_sh_want, sizeof g_sh_want, "%s", g_ll[i].text);
                    snprintf(g_sh_got, sizeof g_sh_got, "(nothing)");
                    break;
                }
        }
        u32 sbad = g_sh_bad + g_sh_extra + missing;
        if (sbad) {
            printf("shadow: MISMATCH, %u of %u lines identical, %u differ, %u extra, %u missing; first at frame %u:\n"
                   "  log:     %s\n  machine: %s\n", g_sh_ok, g_sh_ok + g_sh_bad + missing, g_sh_bad, g_sh_extra, missing,
                   g_sh_first, g_sh_want, g_sh_got);
            bad += (int)sbad;
            if (!fb || g_sh_first < fb) fb = g_sh_first;
        } else {
            u32 after = 0;
            for (u32 i = g_ll_i; i < g_ll_n; i++) after += !g_ll[i].skip;
            printf("shadow: OK, %u lines identical (%u after the end not reached)\n", g_sh_ok, after);
        }
    }
    if (first_bad) *first_bad = fb;
    return bad;
}

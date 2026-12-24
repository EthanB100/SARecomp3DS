/* Unit check of the scene skip (source/core/game/sceneskip.c) and its replay (replog.c) on a fake main RAM: the
 * waits and drops of the design's sections 1.2 and 1.3, the press rules (held, released, A+B+X, SELECT, the
 * two-field settle, the masks, the 120-field limit), the neutral pad, the restart frame's 11 words, a repair row, the
 * closed-card rule (an open card: nothing taken, masked or written; one note a scene), attract mode, the movie stop
 * and its fence, the movies open on an open card by their file index (2 to 7 and 9, not movie 7's 8, read again at
 * the stop), the platform's guard (the card copy), and the replay of the record (pass, a failing check, a
 * scene_skip: poke without its record). Host only, no game data; the check has a table of its own (not sceneskip_table.c), so a repair row with a known code window:
 *   clang -O2 -std=c11 -D_CRT_SECURE_NO_WARNINGS -Isource tests/sceneskip_check.c source/core/game/sceneskip.c
 *     source/core/game/sawarp.c source/core/game/replog.c source/core/game/warp.c source/core/game/scene.c
 *     source/core/game/warp_targets.c source/core/game/warp_doors.c source/core/game/warp_upgrades.c
 * Prints one line per check and "sceneskip_check: N checks, 0 failed" (exit 1 on a failure). */
#include "../source/core/game/sceneskip.h"
#include "../source/core/game/sawarp.h"
#include "../source/core/game/replog.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

u8 g_ram_arr[RAM_SIZE + RAM_PAD];
u8 *g_ram = g_ram_arr;
u8 g_code_line[RAM_SIZE >> 5];
void mem_code_write(u32 a) { (void)a; }
void idle_skip_reset(void) {}
void dc_log(const char *fmt, ...) { (void)fmt; }

/* the check's table: EV0042 a repair row (flag 0x30 := 5) over a 32-byte code window at its entry */
#define ENTRY 0x8CB80020u
const u16 g_skip_denied[] = {0x0053, 0xFFFF};
/* the window: bytes i * 7 + 1 (scene_setup), FNV-1a 368D1AC5 */
const SkipRepair g_skip_repair[] = {{0x0042, 0x030, 5, 0, 32, 0x368D1AC5u}, {0x0043, 0x031, 1, 0, 0, 0},
                                    {0xFFFF, 0, 0, 0, 0, 0}};
/* EV0044 proven for character 0 over the same window, its context two saved bytes at 0; EV0045 proven with a wrong
 * hash; EV0046 proven with two contexts (the byte CTXB at 1, or at 2) */
#define CTXA 0x8C799A60u
#define CTXB 0x8C7998EDu
static const SkipCtx k_c44[] = {{CTXB, 0x00}, {CTXA, 0x00}};
static const SkipCtx k_c46a[] = {{CTXB, 0x01}}, k_c46b[] = {{CTXB, 0x02}};
const SkipProven g_skip_proven[] = {{0x0044, 0, 32, 0x368D1AC5u, 2, k_c44}, {0x0045, 0, 32, 0x12345678u, 0, 0},
                                    {0x0046, 0, 32, 0x368D1AC5u, 1, k_c46a}, {0x0046, 0, 32, 0x368D1AC5u, 1, k_c46b},
                                    {0xFFFF, 0, 0, 0, 0, 0}};
/* the story movies' file indices open on an open card: as sceneskip_table.c (2 to 7 and 9; not 8, movie 7) */
const u16 g_skip_movies_open = 1u << 2 | 1u << 3 | 1u << 4 | 1u << 5 | 1u << 6 | 1u << 7 | 1u << 9;
/* MOVIE.BIN's bytes: 16 zero bytes at each place (FNV-1a 69691905) */
const struct SkipSig g_skip_movie_sig[2] = {{0x00ECF91Cu, 0x69691905u}, {0x00ECF9FAu, 0x69691905u}};

static int g_checks, g_fails;
static void check(int ok, const char *what) {
    g_checks++;
    if (!ok) g_fails++;
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
}

static char g_log[512][200];
static int g_nlog, g_fence[2];
static void log_cb(const char *line) {
    if (g_nlog < 512) snprintf(g_log[g_nlog++], sizeof g_log[0], "%s", line);
}
static void fence_cb(int on) { g_fence[on ? 1 : 0]++; }
static int has(const char *s) {
    for (int i = 0; i < g_nlog; i++)
        if (strstr(g_log[i], s)) return 1;
    return 0;
}
static int count(const char *s) {
    int n = 0;
    for (int i = 0; i < g_nlog; i++) n += strstr(g_log[i], s) != NULL;
    return n;
}
/* no line but the note's (sceneskip_note: START in a scene closed on the own save) */
static int only_note(void) { return count("not open on the player's own save") == g_nlog; }

static void w8(u32 a, u32 v) { g_ram[a & (RAM_SIZE - 1)] = (u8)v; }
static void w32(u32 a, u32 v) { memcpy(g_ram + (a & (RAM_SIZE - 1)), &v, 4); }

#define T 0x8C826620u
#define TOP 0x8C827620u
#define SP0 0x8C8275A0u
#define MAINT 0x8C7A094Cu
static SkipCpu g_c = {0x8C641F98u, 0x8C7F0000u, SK_GBR, 0, 0x784, 0x11, 0x22, 0x33, 0x44};
static u32 g_f;
static int g_closed = 1, g_busy;

/* a scene ev running with its thread parked in the frame wait (registered at the next boundary) */
static void scene_setup(u32 ev) {
    w32(SA_V_GAMEMODE, 5);
    w32(SA_V_DEMO, 0);
    w32(SA_V_EVENT, ev);
    w32(SK_DESC, ENTRY);
    w32(SK_DESC + 4, T);
    w32(T + 16, SP0);
    w32(T + 20, TOP);
    w32(T + 32, 1);
    w32(SP0 + 60, SK_FRAMEWAIT);
    w32(SK_CURTHR, MAINT);
    for (u32 i = 0; i < 32; i++) w8(ENTRY + i, i * 7 + 1);
}
static void bnd(void) { sceneskip_boundary(++g_f, &g_c, g_closed, g_busy, 1); }
static u16 input(u16 btn, int select) {
    DcInput in;
    memset(&in, 0, sizeof in);
    in.buttons = btn;
    in.joyx = 50;
    sceneskip_input(g_f, &in, select, g_closed, 1);
    return in.buttons;
}
/* boot, the story start (game mode 0x10), then the field */
static void fresh(void) {
    memset(g_ram, 0, RAM_SIZE);
    sceneskip_init(log_cb, fence_cb, 1);
    g_nlog = 0;
    g_fence[0] = g_fence[1] = 0;
    g_f = 100;
    g_closed = 1;
    g_busy = 0;
    w32(SA_V_EVENT, 0xFFFFFFFFu);
    w32(SA_V_GAMEMODE, 0x10);
    bnd();
    w32(SA_V_GAMEMODE, 5);
    bnd();
}
/* a scene started and registered: two boundaries (handle 0, then the descriptor) */
static void scene_start(u32 ev) {
    scene_setup(ev);
    w32(SK_HANDLE, 0);
    bnd();
    w32(SK_HANDLE, SK_DESC);
    bnd();
}
static void press_start(void) {
    input(0, 0);
    input(DC_BTN_START, 0);
}
/* the mode of the level's first camera region, -1: the level has none; of the modes here only 0x1F, Perfect Chaos',
 * has a start function */
static void camera(int mode) {
    w32(SK_CAMMODES, 0x8C195250u);
    w32(0x8C195250u + 0x1F * 16 + 12, 0x8C01E92Au);
    w32(SK_CAMREGIONS, mode < 0 ? 0 : 0x0CB50040u);
    w8(0x0CB50040u, (u32)mode);
}
static u32 rd32(u32 a) { return sa_rd32(a); }
/* the platform's guard (sceneskip_set_guard): its answer and the calls */
static int g_guard_ok = 1, g_guard_n;
static int guard_cb(u32 frame) {
    (void)frame;
    g_guard_n++;
    return g_guard_ok;
}

int main(void) {
    char b[160];
    scene_setup(0x42);
    check(sceneskip_fnv(ENTRY, 32) == 0x368D1AC5u, "the check's code window");

    /* 1. a skip, step by step */
    fresh();
    scene_start(0x10);
    check(sceneskip_possible(1) == SKIP_SCENE, "a registered scene in the story can be skipped on a closed card");
    check(input(DC_BTN_START, 0) == DC_BTN_START && !has("press"), "START held since the scene began: no press, "
          "reaches the game");
    check(input(0, 0) == 0, "released");
    check(input(DC_BTN_START | DC_BTN_UP, 0) == DC_BTN_UP && has("press scene EV0010"),
          "a new press is taken and masked");
    check(input(DC_BTN_START, 0) == 0, "held: still masked");
    bnd();
    bnd();
    check(!has("scene EV0010 char"), "two fields of settle: nothing written yet");
    g_c.gbr = 0;
    bnd();
    check(!has("scene EV0010 char"), "GBR other: waits");
    g_c.gbr = SK_GBR;
    w32(SK_CURTHR, T);
    bnd();
    check(!has("scene EV0010 char"), "the scene thread is the current one: waits");
    w32(SK_CURTHR, MAINT);
    g_c.r15 = T + 0x100;
    bnd();
    check(!has("scene EV0010 char"), "r15 on the scene thread's stack: waits");
    g_c.r15 = 0x8C7F0000u;
    g_c.pc = 0x8C099A00u;
    bnd();
    check(!has("scene EV0010 char"), "the PC in the thread library: waits");
    g_c.pc = 0x8C641F98u;
    w32(SP0 + 60, 0x8C051794u);
    bnd();
    check(!has("scene EV0010 char"), "the thread not parked in the frame wait (a voice load): waits");
    w32(SP0 + 60, SK_FRAMEWAIT);
    g_busy = 1;
    bnd();
    check(!has("scene EV0010 char"), "the warp machine drives: waits");
    g_busy = 0;
    u32 before = rd32(T + 16);
    bnd();
    snprintf(b, sizeof b, "skip: frame %u scene EV0010 char 0 thread 8C826620 top 8C827620 sp 8C8275DC oldsp 8C8275A0"
             " pokes 11", g_f);
    check(has(b), "the record line");
    check(count("scene_skip:frame") == 10 && count("scene_skip:sp") == 1 && !has("scene_skip:flag"),
          "ten frame words and the saved sp");
    u32 a[11], v[11];
    int n = sceneskip_frame_words(T, TOP, ENTRY, &g_c, a, v);
    int same = n == 11;
    for (int i = 0; i < n; i++) same &= rd32(a[i]) == v[i];
    check(same && rd32(TOP - 4) == SK_THREXIT && rd32(TOP - 8) == SK_ENDFN && rd32(TOP - 12) == SK_GBR &&
          rd32(TOP - 20) == 0x784 && rd32(TOP - 52) == ENTRY && rd32(TOP - 56) == 0x44 && rd32(TOP - 68) == 0x11 &&
          rd32(T + 16) == TOP - 68 && before == SP0, "the 11 words as the game's routine writes them");
    DcInput in;
    memset(&in, 0, sizeof in);
    in.buttons = DC_BTN_A;
    in.joyx = 90;
    sceneskip_input(g_f, &in, 0, 1, 1);
    check(!in.buttons && !in.joyx, "the neutral pad while the skipped scene ends");
    w32(SA_V_EVENT, 0xFFFFFFFFu);
    bnd();
    check(input(DC_BTN_A, 0) == DC_BTN_A, "the event changed: the player's pad again");
    check(sceneskip_stats()->scenes == 1, "one scene skipped");

    /* 2. an open card: nothing taken, masked, logged or written */
    fresh();
    g_closed = 0;
    scene_start(0x10);
    u32 h0 = sceneskip_fnv(0x8C000000u, 0x00100000u);
    input(0, 0);
    check(input(DC_BTN_START, 0) == DC_BTN_START && only_note(), "open card: START reaches the game, no line but the note's");
    sceneskip_request(g_f, 0);
    for (int i = 0; i < 10; i++) bnd();
    check(only_note() && sceneskip_fnv(0x8C000000u, 0x00100000u) == h0 && sceneskip_possible(0) == SKIP_NONE,
          "open card: a script's press is not taken either, RAM unchanged");
    /* the card is read again at the writing boundary */
    fresh();
    scene_start(0x10);
    press_start();
    g_closed = 0;
    bnd(); bnd(); bnd();
    check(has("refused not-listed") && !has("scene_skip"), "a card that is open at the writing boundary: dropped");

    /* 2b. an open card and the proven list: the row's event, character and window */
    fresh();
    g_closed = 0;
    scene_setup(0x44);
    w32(SK_HANDLE, 0);
    bnd();
    check(sceneskip_possible(0) == SKIP_NONE, "open card, a proven scene before its registration: not yet");
    w32(SK_HANDLE, SK_DESC);
    bnd();
    check(sceneskip_possible(0) == SKIP_SCENE, "open card, a proven scene registered: can be skipped");
    press_start();
    bnd(); bnd(); bnd();
    check(has("scene EV0044 char 0") && count("scene_skip:frame") == 10, "open card, a proven scene: skipped");
    fresh();
    g_closed = 0;
    scene_setup(0x44);
    sa_write(SA_V_CHAR, 2, 5); /* another character than the proof's */
    w32(SK_HANDLE, 0);
    bnd();
    w32(SK_HANDLE, SK_DESC);
    bnd();
    input(0, 0);
    check(sceneskip_possible(0) == SKIP_NONE && input(DC_BTN_START, 0) == DC_BTN_START && only_note(),
          "open card, a proven scene with another character: START reaches the game, no line but the note's");
    fresh();
    g_closed = 0;
    scene_start(0x45);
    input(0, 0);
    check(sceneskip_possible(0) == SKIP_NONE && input(DC_BTN_START, 0) == DC_BTN_START && only_note(),
          "open card, a proven row whose code window differs: not skippable");
    fresh();
    g_closed = 0;
    scene_start(0x10);
    check(sceneskip_possible(0) == SKIP_NONE && sceneskip_possible(1) == SKIP_SCENE,
          "an unlisted scene: only on a closed card");

    /* 2b2. the note: START in a scene or movie closed on the own save, once per scene, nothing kept from the game */
    {
        int kind = 0;
        fresh();
        g_closed = 0;
        scene_start(0x10);
        u32 n0 = sceneskip_note(&kind);
        input(0, 0);
        u16 got = input(DC_BTN_START, 0);
        check(sceneskip_note(&kind) == n0 + 1 && kind == SKIP_SCENE && got == DC_BTN_START &&
                  has("skip: frame") && has("not open on the player's own save: scene EV0010") && !has("press"),
              "the note: START in a scene closed on the own save, START reaches the game, one line");
        input(0, 0);
        input(DC_BTN_START, 0);
        input(DC_BTN_START, 0);
        check(sceneskip_note(NULL) == n0 + 1 && count("not open") == 1, "the note: once per scene");
        w32(SA_V_EVENT, 0x11); /* the next scene */
        w32(SK_HANDLE, 0);
        bnd();
        w32(SK_HANDLE, SK_DESC);
        bnd();
        input(0, 0);
        input(DC_BTN_START, 0);
        check(sceneskip_note(NULL) == n0 + 2 && has("scene EV0011"), "the note: again in the next scene");
        input(0, 0);
        input(DC_BTN_A, 0);
        check(sceneskip_note(NULL) == n0 + 2, "the note: A in a scene says nothing");
        fresh();
        scene_start(0x10);
        u32 n1 = sceneskip_note(NULL);
        input(0, 0);
        input(DC_BTN_START, 0);
        check(sceneskip_note(NULL) == n1 && !has("not open"), "the note: never on a closed card (the press is taken)");
        fresh();
        g_closed = 0;
        sceneskip_set_rows(0, 1);
        scene_start(0x10);
        input(0, 0);
        input(DC_BTN_START, 0);
        check(sceneskip_note(NULL) == n1 && !has("not open"), "the note: not with the row Skip cutscenes Off");
        fresh();
        g_closed = 0;
        scene_start(0x44);
        input(0, 0);
        input(DC_BTN_START, 0);
        check(sceneskip_note(NULL) == n1 && has("press scene EV0044"), "the note: not for a scene open on the own save");
        fresh();
        g_closed = 0;
        w32(SA_V_VSYNC_CB, 0x8CEB1000u);
        w32(SK_MV_STATE, 1);
        w32(SK_MV_FILE, 8);
        bnd();
        input(0, 0);
        got = input(DC_BTN_START, 0);
        check(sceneskip_note(&kind) == n1 + 1 && kind == SKIP_MOVIE && got == DC_BTN_START &&
                  has("not open on the player's own save: movie file 8"),
              "the note: movie 7 on the own save");
        fresh();
        g_closed = 0;
        scene_start(0x10);
        input(0, 0);
        input(DC_BTN_START, 1);
        check(sceneskip_note(NULL) == 0, "the note: not with SELECT held");
    }

    /* 2c. the platform's guard (the 3DS: the card copy before the first skip on the own save) */
    fresh();
    sceneskip_set_guard(guard_cb);
    g_guard_ok = 0;
    g_guard_n = 0;
    scene_start(0x10);
    press_start();
    bnd(); bnd(); bnd();
    check(has("scene EV0010") && g_guard_n == 0, "a closed card: no guard, skipped");
    fresh();
    sceneskip_set_guard(guard_cb);
    g_closed = 0;
    scene_start(0x44);
    u32 hg = sceneskip_fnv(0x8C000000u, 0x00100000u);
    press_start();
    bnd(); bnd(); bnd();
    check(g_guard_n == 1 && has("refused card-copy") && !has("scene_skip") &&
              sceneskip_fnv(0x8C000000u, 0x00100000u) == hg,
          "open card, a proven scene, the guard says no: not taken, nothing written, asked once");
    g_guard_ok = 1;
    input(0, 0);
    input(DC_BTN_START, 0);
    bnd(); bnd(); bnd();
    check(g_guard_n == 2 && has("scene EV0044 char 0"), "a new press: the guard says yes, skipped");
    fresh();
    sceneskip_set_guard(guard_cb);
    g_guard_ok = 0;
    g_guard_n = 0;
    g_closed = 0;
    w32(SA_V_VSYNC_CB, 0x8CEB1000u);
    w32(SK_MV_STATE, 0);
    w32(SK_MV_FILE, 5);
    bnd();
    press_start();
    bnd(); bnd(); bnd();
    check(g_guard_n == 0, "open card, a movie in start-up: the guard waits with the stop");
    w32(SK_MV_STATE, 1);
    bnd();
    check(g_guard_n == 1 && has("refused card-copy") && !has("movie_skip") && rd32(SK_MV_STATE) == 1 && !g_fence[1],
          "open card, a movie, the guard says no: not stopped, no fence");

    /* 2d. a proven row's context: the saved bytes as the proof had them when the scene begins */
    fresh();
    g_closed = 0;
    scene_setup(0x44);
    w8(CTXB, 1); /* one byte of the context other than the proof's */
    w32(SK_HANDLE, 0);
    bnd();
    w32(SK_HANDLE, SK_DESC);
    bnd();
    input(0, 0);
    check(sceneskip_possible(0) == SKIP_NONE && input(DC_BTN_START, 0) == DC_BTN_START && only_note() &&
              has("scene EV0044 (saved byte 8C7998ED is 01, the proof had 00)"),
          "open card, a proven scene whose context differs: plays, the note's line names the byte");
    check(sceneskip_possible(1) == SKIP_SCENE, "the same scene on a temporary save: open (no context there)");
    fresh();
    g_closed = 0;
    scene_setup(0x44);
    w32(SK_HANDLE, 0);
    bnd();
    w32(SK_HANDLE, SK_DESC);
    bnd();
    w8(CTXB, 1); /* the scene writes it after it began: the context is taken when it begins */
    check(sceneskip_possible(0) == SKIP_SCENE, "open card, a context byte written after the scene began: open");
    fresh();
    g_closed = 0;
    scene_setup(0x46);
    w8(CTXB, 2);
    w32(SK_HANDLE, 0);
    bnd();
    w32(SK_HANDLE, SK_DESC);
    bnd();
    check(sceneskip_possible(0) == SKIP_SCENE, "open card, a row with two contexts: the second matches, open");
    fresh();
    g_closed = 0;
    scene_setup(0x46);
    w32(SK_HANDLE, 0);
    bnd();
    w32(SK_HANDLE, SK_DESC);
    bnd();
    input(0, 0);
    input(DC_BTN_START, 0);
    check(sceneskip_possible(0) == SKIP_NONE && has("scene EV0046 (saved byte 8C7998ED is 00, the proof had 01)"),
          "open card, a row with two contexts, neither matches: plays, the first row's byte named");

    /* 2e. a press in a scene's start-up: kept while the start task runs, the cut after it has gone */
#define TASK0 0x8C900100u
#define TASK1 0x8C900200u
    for (int open = 0; open < 2; open++) {
        fresh();
        g_closed = !open;
        scene_start(open ? 0x44 : 0x10);
        w32(SK_TASKS, TASK1); /* list 0: another task, then the start task */
        w32(TASK1, TASK0);
        w32(TASK1 + 16, 0x8C02E398u);
        w32(TASK0, 0);
        w32(TASK0 + 16, SK_STARTTASK);
        press_start();
        for (int i = 0; i < 200; i++) bnd(); /* longer than SKIP_WAIT_MAX: the wait for the start task not counted */
        check(has(open ? "press scene EV0044" : "press scene EV0010") && !has("scene_skip") && !has("refused"),
              open ? "open card, a press in the start-up: kept, nothing written while the start task runs"
                   : "a press in the start-up: kept, nothing written while the start task runs, never timed out");
        w32(TASK1, 0); /* the start task deletes itself */
        bnd();
        check(count("scene_skip:frame") == 10 && !has("refused"), open ? "open card: the cut once the start task has gone"
                                                                        : "the cut once the start task has gone");
    }
    fresh();
    scene_start(0x10);
    w32(SK_TASKS + 3 * 4, TASK0); /* the start task in another list */
    w32(TASK0, 0);
    w32(TASK0 + 16, SK_STARTTASK);
    press_start();
    for (int i = 0; i < 5; i++) bnd();
    check(!has("scene_skip"), "the start task in any list: kept");
    w32(SA_V_EVENT, 0x11); /* another scene before the start task has gone */
    bnd();
    bnd();
    check(has("refused scene-changed") && !has("scene_skip"), "the scene changed while kept: dropped");
    fresh();
    scene_start(0x10);
    sa_write(SA_V_LSTATE, 2, SK_LSTATE_START); /* no start task, the level in its start */
    press_start();
    for (int i = 0; i < 150; i++) bnd();
    check(has("press scene EV0010") && !has("scene_skip") && !has("refused"),
          "a press while the level is in its start: kept, never timed out");
    sa_write(SA_V_LSTATE, 2, 0xF); /* the level runs */
    bnd();
    check(count("scene_skip:frame") == 10, "the cut once the level runs");
    /* 2f. a level whose camera has no place without parameters: kept until its first frames are over, whatever the
     * warp machine does */
    for (int open = 0; open < 2; open++) {
        fresh();
        camera(0x1F);
        g_closed = !open;
        scene_start(open ? 0x44 : 0x10);
        press_start();
        u32 cam = 48; /* as measured where the level state leaves 4: one more every second field */
        int at = -1;
        for (int i = 0; i < 60 && at < 0; i++) {
            w32(SK_CAMFRAMES, cam + (u32)i / 2);
            bnd();
            if (has("scene_skip")) at = i;
        }
        check(at == 26 && count("scene_skip:frame") == 10 && !has("refused"),
              open ? "open card: the cut at the first boundary after the camera's 60 first frames"
                   : "the cut at the first boundary after the camera's 60 first frames, not before");
    }
    static const int other[] = {0, 4, -1}; /* modes that begin where the camera stands, no camera regions at all */
    for (int i = 0; i < 3; i++) {
        fresh();
        camera(other[i]);
        w32(SK_CAMFRAMES, 48);
        scene_start(0x10);
        press_start();
        for (int k = 0; k <= SKIP_SETTLE; k++) bnd();
        check(count("scene_skip:frame") == 10, "any other camera: the cut at once, in its first frames too");
    }
    fresh();
    camera(0x1F);
    scene_start(0x10);
    w32(SK_CAMFRAMES, SK_CAMSTART); /* a camera that stands still in them */
    press_start();
    for (int i = 0; i < SKIP_CAM_MAX + SKIP_SETTLE; i++) bnd();
    check(!has("scene_skip") && !has("refused"), "a camera that stands still: kept for SKIP_CAM_MAX boundaries");
    bnd();
    check(count("scene_skip:frame") == 10 && !has("refused"), "then the cut: such a press is not held for ever");
    w32(SA_V_EVENT, 0xFFFFFFFFu);
    w32(SK_HANDLE, 0);
    bnd();
    scene_start(0x11);
    press_start();
    for (int i = 0; i < 20; i++) bnd();
    check(count("press scene") == 2 && count("scene_skip:frame") == 10, "the next scene's press has the whole limit again");
    fresh();
    camera(0x1F);
    scene_start(0x10);
    sa_write(SA_V_LSTATE, 2, SK_LSTATE_START); /* the level's start does not use the camera's limit up */
    w32(SK_CAMFRAMES, 5);
    press_start();
    for (int i = 0; i < 2 * SKIP_CAM_MAX; i++) bnd();
    sa_write(SA_V_LSTATE, 2, 0xF);
    for (int i = 0; i < 20; i++) bnd();
    check(!has("scene_skip") && !has("refused"), "a long level start, then the camera's frames: still kept");
    w32(SK_CAMFRAMES, SK_CAMSTART + 1);
    bnd();
    check(count("scene_skip:frame") == 10, "and the cut after them");
    fresh();
    scene_start(0x10);
    press_start();
    for (int i = 0; i < SKIP_SETTLE; i++) bnd();
    g_busy = 1; /* another wait keeps its own limit */
    for (int i = 0; i < 125; i++) bnd();
    check(has("refused timeout warp"), "the warp machine drives: its wait counts as before");
    fresh();
    sceneskip_set_defer(0); /* the proving tool's negative control */
    camera(0x1F);
    scene_start(0x10);
    w32(SK_TASKS, TASK0);
    w32(TASK0, 0);
    w32(TASK0 + 16, SK_STARTTASK);
    w32(SK_CAMFRAMES, 5);
    press_start();
    bnd(); bnd(); bnd();
    check(count("scene_skip:frame") == 10, "the deferral off (research): taken in the start-up");
    fresh();
    w32(SK_TASKS, TASK0); /* a task list walk that loops on itself stops */
    w32(TASK0, TASK0);
    w32(TASK0 + 16, 0x8C02E398u);
    scene_start(0x10);
    press_start();
    bnd(); bnd(); bnd();
    check(count("scene_skip:frame") == 10, "a looping task list: the walk stops, no start task, the cut");

    /* 3. drops */
    fresh();
    w32(SK_HANDLE, SK_DESC); /* left over from a scene before */
    bnd();
    scene_setup(0x10);
    bnd();
    press_start();
    for (int i = 0; i < 3; i++) bnd();
    check(has("refused stale-registration"), "a stale registration: dropped");
    fresh();
    scene_start(0x10);
    w32(T + 32, 2);
    press_start();
    for (int i = 0; i < 3; i++) bnd();
    check(has("refused ending"), "the end function already runs: dropped");
    fresh();
    scene_start(0x53);
    press_start();
    check(!has("press") && sceneskip_possible(1) == SKIP_NONE, "a scene that never registers: no press");
    fresh();
    scene_start(0x43);
    check(sceneskip_possible(1) == SKIP_NONE, "a repair row not measured: not skippable");
    fresh();
    scene_start(0x10);
    press_start();
    w32(SA_V_EVENT, 0x11);
    for (int i = 0; i < 3; i++) bnd();
    check(has("refused scene-changed"), "another scene at the writing boundary: dropped");
    fresh();
    scene_start(0x10);
    press_start();
    w32(SP0 + 60, 0);
    for (int i = 0; i < 125; i++) bnd();
    check(has("refused timeout not-parked") && !has("scene_skip"), "a request forgotten after 120 fields");
    fresh();
    scene_start(0x10);
    press_start();
    input(DC_BTN_START, 1);
    for (int i = 0; i < 4; i++) bnd();
    check(has("refused select") && !has("scene_skip"), "SELECT in the settle: dropped (START+SELECT quits)");
    fresh();
    scene_start(0x10);
    input(0, 0);
    check(input(DC_BTN_START | DC_BTN_A | DC_BTN_B | DC_BTN_X, 0) == (DC_BTN_START | DC_BTN_A | DC_BTN_B | DC_BTN_X)
          && !has("press"), "the reset combination: not taken, nothing masked");
    /* attract mode: the latch is clear without a story start; and the demo flag */
    memset(g_ram, 0, RAM_SIZE);
    sceneskip_init(log_cb, fence_cb, 1);
    g_nlog = 0;
    w32(SA_V_GAMEMODE, 1);
    bnd();
    scene_start(0x10);
    press_start();
    check(!has("press") && sceneskip_possible(1) == SKIP_NONE, "attract mode (no story start seen): no press");
    fresh();
    scene_start(0x10);
    w32(SA_V_DEMO, 1);
    press_start();
    check(!has("press"), "the demo flag: no press");
    /* the story start's 0x10 inside one field (the console): the title, then the story's level at the next boundary */
    memset(g_ram, 0, RAM_SIZE);
    sceneskip_init(log_cb, fence_cb, 1);
    g_nlog = 0;
    w32(SA_V_EVENT, 0xFFFFFFFFu);
    w32(SA_V_GAMEMODE, 0xB);
    bnd();
    w32(SA_V_GAMEMODE, 5);
    bnd();
    scene_start(0x10);
    check(sceneskip_possible(1) == SKIP_SCENE, "no boundary at 0x10: the story's level straight after the title latches");
    memset(g_ram, 0, RAM_SIZE); /* ... but not a title demo (its flag set from the title on) */
    sceneskip_init(log_cb, fence_cb, 1);
    g_nlog = 0;
    w32(SA_V_EVENT, 0xFFFFFFFFu);
    w32(SA_V_GAMEMODE, 0xB);
    bnd();
    w32(SA_V_DEMO, 1);
    w32(SA_V_GAMEMODE, 4);
    bnd();
    w32(SA_V_DEMO, 0); /* (the level's teardown clears it before the mode leaves) */
    scene_start(0x10);
    check(sceneskip_possible(1) == SKIP_NONE, "a title demo's level: no latch");
    fresh();
    sceneskip_set_rows(0, 1);
    scene_start(0x10);
    press_start();
    check(!has("press"), "the row Off: no press");

    /* 4. a repair row */
    fresh();
    scene_start(0x42);
    press_start();
    for (int i = 0; i < 3; i++) bnd();
    check(has("pokes 12") && has("w8 8C799890 05 old 00 req 0 scene_skip:flag_30") &&
          sa_rd8(SA_V_EVFLAGS + 0x30) == 5, "a repair row: the flag written with the skip");
    fresh();
    scene_setup(0x42);
    w8(ENTRY + 3, 0xEE); /* other code there */
    w32(SK_HANDLE, 0);
    bnd();
    w32(SK_HANDLE, SK_DESC);
    bnd();
    check(sceneskip_possible(1) == SKIP_NONE, "a repair row's code window differs: not skippable");

    /* 5. the movie */
    fresh();
    w32(SA_V_VSYNC_CB, 0x8CEB1000u);
    w32(SK_MV_STATE, 0);
    w32(SK_MV_FILE, 8); /* movie 7 */
    bnd();
    check(sceneskip_possible(1) == SKIP_MOVIE, "a story movie can be skipped");
    g_closed = 0;
    input(0, 0);
    check(sceneskip_possible(0) == SKIP_NONE && input(DC_BTN_A, 0) == DC_BTN_A && g_nlog == 0,
          "open card, movie 7 (file index 8): not taken, nothing masked or logged");
    {
        static const u32 idx[] = {0, 1, 8, 10, 15, 16, 0xFFFFFFFFu};
        int none = 1;
        for (int i = 0; i < 7; i++) {
            w32(SK_MV_FILE, idx[i]);
            none &= sceneskip_possible(0) == SKIP_NONE;
        }
        static const u32 open[] = {2, 3, 4, 5, 6, 7, 9};
        int all = 1;
        for (int i = 0; i < 7; i++) {
            w32(SK_MV_FILE, open[i]);
            all &= sceneskip_possible(0) == SKIP_MOVIE;
        }
        check(none && all, "open card: file indices 2 to 7 and 9 open, 0, 1, 8, 10, 15, 16 and -1 not");
    }
    w32(SK_MV_FILE, 5); /* movie 4 */
    input(0, 0);
    check(input(DC_BTN_START, 0) == 0 && has("press movie"), "open card, movie 4: taken");
    w32(SK_MV_STATE, 1);
    bnd(); bnd(); bnd();
    check(has("w32 8CECF044 00000004 old 00000001 req 0 movie_skip:stop") && rd32(SK_MV_STATE) == 4,
          "open card, movie 4: the stop");
    fresh();
    w32(SA_V_VSYNC_CB, 0x8CEB1000u);
    w32(SK_MV_STATE, 1);
    w32(SK_MV_FILE, 5);
    bnd();
    g_closed = 0;
    press_start();
    w32(SK_MV_FILE, 8); /* another file by the boundary that would stop it */
    bnd(); bnd(); bnd();
    check(has("press movie") && has("refused not-listed") && !has("movie_skip") && rd32(SK_MV_STATE) == 1,
          "open card: a movie whose file index is no longer open at the stop is not stopped");
    fresh();
    w32(SA_V_VSYNC_CB, 0x8CEB1000u);
    w32(SK_MV_STATE, 0);
    w32(SK_MV_FILE, 8);
    bnd();
    g_closed = 1;
    input(0, 0);
    check(input(DC_BTN_A, 0) == 0 && has("press movie"), "A ends a story movie too (taken, masked)");
    bnd(); bnd(); bnd();
    check(!has("movie_skip"), "start-up (state 0): waits");
    w32(SK_MV_STATE, 1);
    bnd();
    check(has("skip: frame") && has("w32 8CECF044 00000004 old 00000001 req 0 movie_skip:stop") &&
          rd32(SK_MV_STATE) == 4 && g_fence[1] == 1 && !g_fence[0], "state 1: the stop, after the fence");
    w32(SA_V_VSYNC_CB, 0x8C051810u);
    bnd();
    check(g_fence[0] == 1, "the movie gone: the fence lifted");
    fresh();
    w32(SA_V_VSYNC_CB, 0x8CEB1000u);
    w32(SK_MV_STATE, 1);
    bnd();
    press_start();
    w32(SK_MV_STATE, 2);
    bnd(); bnd(); bnd();
    check(has("refused ending") && !g_fence[1], "a movie already ending: dropped");
    fresh();
    w32(SA_V_GAMEMODE, 8);
    w32(SA_V_VSYNC_CB, 0x8CEB1000u);
    bnd();
    check(sceneskip_possible(1) == SKIP_NONE, "the boot's movies: never");

    /* 5b. the buttons after a press: kept from the game only until released, once the press is spent or its scene
     * or movie has ended (the pause and the jump in the play that follows) */
    fresh();
    scene_start(0x10);
    press_start();
    for (int i = 0; i < 3; i++) bnd();
    w32(SA_V_EVENT, 0xFFFFFFFFu);
    bnd();
    check(input(0, 0) == 0 && input(DC_BTN_START, 0) == DC_BTN_START && count("press") == 1,
          "after a scene skip and its end: START (the pause) reaches the game");
    fresh();
    scene_start(0x10);
    press_start();
    for (int i = 0; i < 3; i++) bnd();
    w32(SA_V_EVENT, 0xFFFFFFFFu);
    bnd();
    check(input(DC_BTN_START, 0) == 0, "a START held through the end of the skipped scene: still kept from the game");
    check(input(0, 0) == 0 && input(DC_BTN_START, 0) == DC_BTN_START, "released, then pressed: reaches the game");
    fresh();
    scene_start(0x10);
    press_start();
    input(DC_BTN_START, 1);
    for (int i = 0; i < 4; i++) bnd();
    check(input(0, 0) == 0 && input(DC_BTN_START, 0) == 0 && count("press scene") == 2 &&
          sceneskip_possible(1) == SKIP_SCENE, "after a refused press: a new press is taken (the hint tells the truth)");
    for (int i = 0; i < 3; i++) bnd();
    check(has("scene_skip:sp"), "the second press skips");
    fresh();
    scene_start(0x10);
    press_start();
    w32(SP0 + 60, 0);
    for (int i = 0; i < 125; i++) bnd();
    w32(SA_V_EVENT, 0xFFFFFFFFu);
    bnd();
    check(input(0, 0) == 0 && input(DC_BTN_START, 0) == DC_BTN_START, "after a time-out and the scene's end: START "
          "reaches the game");
    fresh();
    w32(SA_V_VSYNC_CB, 0x8CEB1000u);
    w32(SK_MV_STATE, 1);
    bnd();
    input(0, 0);
    input(DC_BTN_A, 0);
    bnd(); bnd(); bnd();
    check(input(DC_BTN_A, 0) == 0 && has("movie_skip:stop"), "a movie skipped: A held is kept from the game");
    w32(SA_V_VSYNC_CB, 0x8C051810u);
    bnd();
    check(input(0, 0) == 0 && input(DC_BTN_A, 0) == DC_BTN_A && input(0, 0) == 0 &&
          input(DC_BTN_START, 0) == DC_BTN_START, "after the movie's end: A (the jump) and START reach the game");
    fresh();
    scene_start(0x10);
    press_start();
    for (int i = 0; i < 3; i++) bnd();
    int left = 0;
    for (int i = 0; i < SKIP_NEUTRAL_MAX + 1; i++) left = input(DC_BTN_A, 0) == DC_BTN_A;
    check(left && has("neutral pad ended"), "a skipped scene that does not end: the neutral pad ends after 600 fields");
    /* the allow list: a frame that would overlap the thread's own words is refused, nothing written */
    fresh();
    scene_start(0x10);
    w32(T + 20, T + 40);
    w32(T + 16, T - 24);
    w32(T + 36, SK_FRAMEWAIT);
    u32 hb0 = sceneskip_fnv(0x8C000000u, RAM_SIZE);
    press_start();
    for (int i = 0; i < 3; i++) bnd();
    check(has("bug: a write outside the allow list") && has("refused bug") && !has("poke:") &&
          sceneskip_fnv(0x8C000000u, RAM_SIZE) == hb0, "a write outside the allow list: refused, nothing written");

    /* 6. the replay of a recorded skip */
    fresh();
    scene_start(0x42);
    u8 *snap = malloc(RAM_SIZE);
    memcpy(snap, g_ram, RAM_SIZE);
    SkipCpu c0 = g_c;
    press_start();
    for (int i = 0; i < 3; i++) bnd();
    u32 skf = g_f;
    u32 hlive = sceneskip_fnv(0x8C000000u, RAM_SIZE);
    int nrec = g_nlog;
    static char rec[512][200];
    memcpy(rec, g_log, sizeof rec);
    RepLog rl;
    replog_init(&rl);
    for (int i = 0; i < nrec; i++) {
        char l[210];
        snprintf(l, sizeof l, "%s\n", rec[i]);
        replog_line(&rl, l);
    }
    replog_finish(&rl);
    check(rl.nskip == 1 && rl.npoke == 12, "the log parsed: one record, 12 pokes");
    memcpy(g_ram, snap, RAM_SIZE);
    g_c = c0;
    int bad = replog_boundary(&rl, skf, NULL);
    check(bad == 0 && rl.skip_ok == 1 && rl.poke_ok == 12 && sceneskip_fnv(0x8C000000u, RAM_SIZE) == hlive,
          "replayed: the same writes (RAM equal to the live run's)");
    replog_free(&rl);
    /* a failing check: nothing written */
    replog_init(&rl);
    for (int i = 0; i < nrec; i++) {
        char l[210];
        snprintf(l, sizeof l, "%s\n", rec[i]);
        replog_line(&rl, l);
    }
    replog_finish(&rl);
    memcpy(g_ram, snap, RAM_SIZE);
    w32(T + 16, SP0 + 8); /* the thread moved on */
    u32 hb = sceneskip_fnv(0x8C000000u, RAM_SIZE);
    bad = replog_boundary(&rl, skf, NULL);
    check(bad == 1 && rl.skip_bad == 1 && sceneskip_fnv(0x8C000000u, RAM_SIZE) == hb,
          "a drifted replay: MISMATCH, nothing written");
    replog_free(&rl);
    /* a scene_skip: poke without its record */
    replog_init(&rl);
    for (int i = 0; i < nrec; i++) {
        char l[210];
        if (!strncmp(rec[i], "skip: frame", 11) && strstr(rec[i], " scene EV")) continue;
        snprintf(l, sizeof l, "%s\n", rec[i]);
        replog_line(&rl, l);
    }
    replog_finish(&rl);
    memcpy(g_ram, snap, RAM_SIZE);
    hb = sceneskip_fnv(0x8C000000u, RAM_SIZE);
    bad = replog_boundary(&rl, skf, NULL);
    check(bad == 1 && sceneskip_fnv(0x8C000000u, RAM_SIZE) == hb, "a scene_skip: poke without its record: INVALID");
    replog_free(&rl);
    /* a record without its writes (a log cut short): counted as bad */
    replog_init(&rl);
    for (int i = 0; i < nrec; i++) {
        char l[210];
        if (strstr(rec[i], " scene_skip:")) continue;
        snprintf(l, sizeof l, "%s\n", rec[i]);
        replog_line(&rl, l);
    }
    replog_finish(&rl);
    memcpy(g_ram, snap, RAM_SIZE);
    bad = replog_boundary(&rl, skf, NULL);
    check(bad == 1 && rl.skip_bad == 1 && rl.poke_bad == 1 && sceneskip_fnv(0x8C000000u, RAM_SIZE) == hb,
          "a skip record without its writes: counted as bad");
    replog_free(&rl);
    /* another event running at the record's boundary, and a frame word moved to a slot the frame does not write */
    for (int v = 0; v < 2; v++) {
        replog_init(&rl);
        for (int i = 0; i < nrec; i++) {
            char l[210];
            snprintf(l, sizeof l, "%s\n", rec[i]);
            if (v && strstr(l, "8C82760C") && strstr(l, "scene_skip:frame")) /* TOP-20 -> TOP-24 */
                memcpy(strstr(l, "8C82760C"), "8C827608", 8);
            replog_line(&rl, l);
        }
        replog_finish(&rl);
        memcpy(g_ram, snap, RAM_SIZE);
        if (!v) w32(SA_V_EVENT, 0x41);
        hb = sceneskip_fnv(0x8C000000u, RAM_SIZE);
        bad = replog_boundary(&rl, skf, NULL);
        check(bad == 1 && rl.skip_bad == 1 && sceneskip_fnv(0x8C000000u, RAM_SIZE) == hb,
              v ? "a frame word outside the ten slots: MISMATCH, nothing written"
                : "another event at the record's boundary: MISMATCH, nothing written");
        replog_free(&rl);
    }
    /* the movie stop in a replay: the fence first */
    int nfence = 0;
    replog_init(&rl);
    replog_line(&rl, "poke: frame 7 w32 8CECF044 00000004 old 00000001 req 0 movie_skip:stop\n");
    replog_finish(&rl);
    w32(SK_MV_STATE, 1);
    g_fence[1] = 0;
    sceneskip_init(log_cb, fence_cb, 0);
    g_replog_movie_stop = sceneskip_replay_stop;
    bad = replog_boundary(&rl, 7, NULL);
    nfence = g_fence[1];
    check(bad == 0 && nfence == 1 && rd32(SK_MV_STATE) == 4 && rl.movie_stops == 1, "a replayed movie stop: fenced");
    replog_free(&rl);
    free(snap);

    printf("sceneskip_check: %d checks, %d failed\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}

static int cpu_cb(u32 *pc, u32 *r15) {
    *pc = g_c.pc;
    *r15 = g_c.r15;
    return 1;
}
__attribute__((constructor)) static void hooks(void) { g_replog_cpu = cpu_cb; }

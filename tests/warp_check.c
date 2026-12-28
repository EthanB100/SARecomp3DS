/* Unit check of the warp machine (source/core/game/warp.c) on a fake
 * main RAM: the paths a scripted game session cannot easily provoke
 * (rejected, failed and withdrawn, hung, left the story, a restarted story,
 * the save and movie guards, the lives refill, the upgrades assist in both
 * of its modes, the follower setting, the tails setting), dry mode against live mode
 * (the shadow check's premise), the command lines, the script parser and the
 * replay log's parser (partial lines), the state a replay runs the far
 * triangles in, and a warp to a place that begins with a scene, with the scene
 * skip beside the machine as the apps run them (t_landed). Host only, no game
 * data (run from the checkout's root: the last part reads two source files that
 * do not build here):
 *   clang -O2 -std=c11 -D_CRT_SECURE_NO_WARNINGS -Isource tests/warp_check.c source/core/game/warp.c source/core/game/sawarp.c
 *     source/core/game/scene.c source/core/game/warp_targets.c source/core/game/warp_doors.c
 *     source/core/game/sceneskip.c source/core/game/sceneskip_table.c source/core/game/replog.c
 *     -o build/host/warp_check.exe && build/host/warp_check.exe
 * (not warp_upgrades.c: the check has an upgrades table of its own, so the
 * assist's path does not depend on the real table's rows)
 * Prints one line per check and "warp_check: N checks, 0 failed" (exit 1 on a failure). */
#include "../source/core/game/warp.h"
#include "../source/core/game/warp_targets.h"
#include "../source/core/game/warp_doors.h"
#include "../source/core/game/sawarp.h"
#include "../source/core/game/replog.h"
#include "../source/core/game/sceneskip.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* an upgrades table of its own (built without source/core/game/warp_upgrades.c): two fake flag bytes for
 * Knuckles, one for Amy (a second character for the upgrades after the first warp) */
#include "../source/core/game/warp_upgrades.h"
#define UPG_ADDR 0x8C7A0000u
const WarpUpgrade g_warp_upgrades[] = {{3, 1, UPG_ADDR, 0x01, "test_claws"}, {3, 1, UPG_ADDR + 1, 0x01, "test_gloves"},
                                       {5, 1, UPG_ADDR + 2, 0x01, "test_hammer"}, {0xFF, 0, 0, 0, NULL}};

/* the parts of mem.c / idle_skip.c the machine links against */
u8 g_ram_arr[RAM_SIZE + RAM_PAD];
u8 *g_ram = g_ram_arr;
u8 g_code_line[RAM_SIZE >> 5];
void mem_code_write(u32 a) { (void)a; }
static int g_resets;
void idle_skip_reset(void) { g_resets++; }
void dc_log(const char *fmt, ...) { (void)fmt; }

static int g_checks, g_fails;
static void check(int ok, const char *what) {
    g_checks++;
    if (!ok) g_fails++;
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
}

/* the log the machine writes */
static char g_log[4096][200];
static int g_nlog;
static void log_cb(const char *line) {
    if (g_nlog < 4096) snprintf(g_log[g_nlog++], sizeof g_log[0], "%s", line);
}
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

static void w8(u32 a, u32 v) { g_ram[a & (RAM_SIZE - 1)] = (u8)v; }
static void w16(u32 a, u32 v) { u16 x = (u16)v; memcpy(g_ram + (a & (RAM_SIZE - 1)), &x, 2); }
static void w32(u32 a, u32 v) { memcpy(g_ram + (a & (RAM_SIZE - 1)), &v, 4); }

/* a game in a level: mode, level state, level, act, control on, no event */
static void game(u32 mode, u32 ls, u32 lv, u32 act) {
    w32(SA_V_GAMEMODE, mode);
    w16(SA_V_LSTATE, ls);
    w16(SA_V_LEVEL, lv);
    w16(SA_V_ACT, act);
    w32(SA_V_EVENT, 0xFFFFFFFFu);
    w8(SA_V_CTRL, 1);
    w8(SA_V_CTRL_P1, 1);
    w32(SA_V_VSYNC_CB, 0x8C64162Cu);
}

static u32 F;
/* the SH-4 at each boundary (warp_set_cpu): between two game frames (the main loop's frame wait) unless a check
 * puts it inside a frame (a mode handler's blocking load) */
static int g_inside;
static void cpu(void) {
    if (g_inside) warp_set_cpu(0x8C09DA00u, 0x8C054004u, 0x8CFFFF00u);
    else warp_set_cpu(SA_PC_FRAME_WAIT_LO, SA_PC_FRAME_WAIT_RET, 0x8CFFFF00u);
}
static void run(int n) { /* n boundaries */
    for (int i = 0; i < n; i++) {
        cpu();
        warp_boundary(++F);
    }
}
static void reset(int dry) {
    memset(g_ram_arr, 0, sizeof g_ram_arr);
    g_nlog = 0;
    F = 0;
    g_inside = 0;
    warp_init(NULL, log_cb, dry);
}
/* to the story start with character ch, then in a field */
static void story(int ch) {
    game(0xB, 0x15, 0, 0);
    warp_set_story_char(F, ch);
    run(5);
    game(0x10, 0x15, 0, 0);
    run(2);
    game(5, 0x15, 26, 3);
    run(50);
    game(5, 0xF, 26, 3);
    run(5);
}

static void t_story(void) {
    reset(0);
    story(3);
    check(sa_rd16(SA_V_CHAR) == 3 && has("req 1 char 3 applied at story start (was 0)"), "character written at the story start");
    check(warp_set_story_char(F, 5) == WARP_REF_CHAR_SET, "a second character is refused");
    /* GAME OVER: the title, then a new story start */
    game(0xA, 0x15, 0, 0);
    run(10);
    w16(SA_V_CHAR, 0);
    game(0x10, 0x15, 0, 0);
    run(2);
    check(sa_rd16(SA_V_CHAR) == 0 && has("story restarted (character 0, not written)"), "no write at a later story start");
    game(5, 0xF, 26, 3);
    run(5);
    check(warp_arm(F, 1, 0, WARP_VIA_SCRIPT) == -WARP_REF_RESTARTED, "warps refused after a restarted story");
    check(!strcmp(warp_badge(), "STORY RESTARTED"), "badge STORY RESTARTED");
}

static void t_refusals(void) {
    reset(0);
    game(0xB, 0x15, 0, 0);
    check(warp_arm(F, 1, 0, WARP_VIA_SCRIPT) == -WARP_REF_NOT_STORY, "refused before the story");
    warp_set_story_char(F, 0);
    run(1);
    game(5, 0xF, 26, 3);
    check(warp_arm(F, 1, 0, WARP_VIA_SCRIPT) == -WARP_REF_CHAR_PENDING, "refused while the character is pending");
    reset(0);
    story(0);
    check(warp_arm(F, 12, 0, WARP_VIA_MENU) == -WARP_REF_NOT_OFFERED, "menu: Hot Shelter not offered to Sonic");
    warp_set_extras(1);
    check(warp_arm(F, 12, 0, WARP_VIA_MENU) > 0, "menu: Hot Shelter offered to Sonic with extras");
    check(warp_arm(F, 1, 0, WARP_VIA_MENU) == -WARP_REF_BUSY, "refused while busy");
    warp_cancel(F);
    check(has("cancelled by command"), "cancel while armed");
    warp_cancel(F);
    check(has("cancel ignored (nothing armed)"), "cancel with nothing armed");
    check(warp_arm(F, 0, 0, WARP_VIA_MENU) == -WARP_REF_NOT_OFFERED, "menu: Hedgehog Hammer never offered to Sonic");
    check(warp_arm(F, 3, 2, WARP_VIA_MENU) == -WARP_REF_NOT_OFFERED, "menu: Amy's Twinkle Park 2 never offered to Sonic");
    check(warp_arm(F, 26, 3, WARP_VIA_SCRIPT) == -WARP_REF_THERE, "refused: already there");
    check(warp_arm(F, 50, 0, WARP_VIA_SCRIPT) == -WARP_REF_BAD_TARGET, "refused: no such level");
}

static void t_rejected(void) {
    reset(0);
    story(0);
    int req = warp_arm(F, 1, 0, WARP_VIA_SCRIPT);
    run(30);
    check(sa_rd16(SA_V_EXIT_REQ) == 3 && sa_rd16(SA_V_NEXT_LEVEL) == 1 && has("request level 1 act 0 how free"),
          "free play 30 boundaries: requested");
    run(5);
    WarpStatus st;
    warp_status(&st);
    check(st.neutral > 0 && st.neutral <= 10, "neutral input after the request");
    run(600);
    check(has("rejected (level state F for 600 frames, request untouched): withdrawn"), "rejected after 600");
    check(sa_rd16(SA_V_EXIT_REQ) == 0 && sa_rd16(SA_V_NEXT_LEVEL) == 0, "withdrawn: the old values are back");
    warp_status(&st);
    check(st.state == WARP_IDLE && st.outcome == WARP_OUT_REJECTED && st.req == (u32)req, "status: rejected");
    {
        char b[200];
        warp_status_line(b, sizeof b);
        const char *want = "warp state idle req 2 target 1,0 wait - outcome 3 char applied 0 lives 0 hung 0";
        check(!strncmp(b, want, strlen(want)), "status line");
    }
    check(!strcmp(warp_badge(), "WARP REJECTED"), "badge WARP REJECTED");
}

static void t_failed(void) {
    reset(0);
    story(0);
    warp_arm(F, 1, 0, WARP_VIA_SCRIPT);
    run(30);
    w16(SA_V_LSTATE, 0x10); /* paused on the request's field: not a change */
    run(100);
    WarpStatus st;
    warp_status(&st);
    check(st.state == WARP_REQUESTED && !has("level change began"), "a pause is not a level change");
    run(4800);
    check(has("failed (not reached in 4800 frames) now level 26 act 3 mode 5 lstate 10: withdrawn"), "failed, untouched: withdrawn");
    warp_status(&st);
    check(st.outcome == WARP_OUT_FAILED && st.failed_taken == -1, "failed: no story start taken (failed_taken -1)");
    check(sa_rd16(SA_V_EXIT_REQ) == 0, "failed: exit request withdrawn");
    /* failed after the change began, the game somewhere else (change_ended): at its first free play there, no writes */
    reset(0);
    story(0);
    warp_arm(F, 1, 0, WARP_VIA_SCRIPT);
    run(30);
    w16(SA_V_LSTATE, 9);
    w16(SA_V_EXIT_REQ, 0);
    run(10);
    game(5, 0xF, 33, 0); /* the game went to Mystic Ruins */
    int pokes0 = count("poke:");
    run(1);
    warp_status(&st);
    check(has("failed (the game took the player elsewhere) now level 33 act 0 mode 5 lstate F") && !has(": withdrawn") &&
              st.state == WARP_IDLE && st.outcome == WARP_OUT_FAILED,
          "failed elsewhere: at once, at the first free play there");
    run(4800);
    check(!has("failed (not reached") && count("poke:") == pokes0, "failed elsewhere: no writes");
}

static void t_arrive_route(void) {
    reset(0);
    story(0);
    game(4, 0xF, 8, 1);
    run(5);
    warp_arm(F, 8, 2, WARP_VIA_SCRIPT);
    run(30);
    check(has("route via level 26 act 0 (another section of a stage: a level load starts it)") &&
              sa_rd16(SA_V_NEXT_LEVEL) == 26,
          "Ice Cap 2 to 3: routed through Station Square");
    w16(SA_V_LSTATE, 9);
    w16(SA_V_EXIT_REQ, 0);
    run(3);
    game(5, 0xF, 26, 0);
    run(1);
    check(has("route-arrived level 26 act 0"), "route-arrived");
    run(30);
    check(has("request level 8 act 2 how free") && sa_rd16(SA_V_NEXT_LEVEL) == 8 && sa_rd16(SA_V_NEXT_ACT) == 2,
          "then the target from the field");
    w16(SA_V_LSTATE, 0x11);
    w16(SA_V_EXIT_REQ, 0);
    run(3);
    game(4, 0xF, 8, 2);
    w8(SA_V_CTRL, 0); /* the boss-intro case: control off */
    run(3599);
    WarpStatus st;
    warp_status(&st);
    check(st.state == WARP_REQUESTED, "no arrival with control off before START_LATE");
    run(1);
    check(has("arrived level 8 act 2 char 0 mode 4 after") && has("(no control yet)"), "arrived at START_LATE, no control yet");
    warp_status(&st);
    check(!st.played, "status: not played yet");
    run(10);
    w8(SA_V_CTRL, 1);
    run(1);
    check(has("gameplay level 8 act 2 after"), "then the first gameplay is logged");
    warp_status(&st);
    check(st.played, "status: played");
    /* another section of a stage is never direct, probed or not (the act change starts none of the
     * section's tasks): Twinkle Park 1 to 2 (no ground), Ice Cap 3 to 2 (a fall from the sky), Casinopolis' sewers to the
     * pinball table (no ball), Emerald Coast 1 to 2; through Station Square and a level load, as the menu asks */
    static const struct { int lv, from, to; const char *what; } k_sec[] = {
        {3, 0, 1, "Twinkle Park 1 to 2: routed through Station Square (a level load starts the section)"},
        {8, 2, 1, "Ice Cap 3 to 2: routed through Station Square"},
        {9, 1, 2, "Casinopolis' sewers to the pinball table: routed through Station Square"},
        {1, 0, 1, "Emerald Coast 1 to 2: routed through Station Square"},
    };
    for (size_t i = 0; i < sizeof k_sec / sizeof k_sec[0]; i++) {
        reset(0);
        story(0);
        game(4, 0xF, (u32)k_sec[i].lv, (u32)k_sec[i].from);
        run(5);
        warp_arm(F, k_sec[i].lv, k_sec[i].to, i == 0 ? WARP_VIA_MENU : WARP_VIA_SCRIPT);
        run(30);
        check(has("route via level 26 act 0 (another section of a stage: a level load starts it)") &&
                  sa_rd16(SA_V_NEXT_LEVEL) == 26 && sa_rd16(SA_V_NEXT_ACT) == 0 &&
                  has("request level 26 act 0 how free"),
              k_sec[i].what);
    }
    /* then the section by a level load from the field (the last of the four, Emerald Coast 2) */
    w16(SA_V_LSTATE, 9);
    w16(SA_V_EXIT_REQ, 0);
    run(3);
    game(5, 0xF, 26, 0);
    run(1);
    run(30);
    check(has("route-arrived level 26 act 0") && has("request level 1 act 1 how free") &&
              sa_rd16(SA_V_NEXT_LEVEL) == 1 && sa_rd16(SA_V_NEXT_ACT) == 1,
          "a stage's section: then the target from the field");
    /* a script's warpd still makes it directly (WARP_VIA_DIRECT: tests, the bot's chains) */
    reset(0);
    story(0);
    game(4, 0xF, 3, 0);
    run(5);
    warp_arm(F, 3, 1, WARP_VIA_SCRIPT | WARP_VIA_DIRECT);
    run(30);
    check(!has("route via") && sa_rd16(SA_V_NEXT_LEVEL) == 3 && sa_rd16(SA_V_NEXT_ACT) == 1,
          "Twinkle Park 1 to 2 with warpd: direct");
    /* a probed area of an adventure field is direct */
    reset(0);
    story(0);
    game(5, 0xF, 26, 0);
    run(5);
    warp_arm(F, 26, 1, WARP_VIA_MENU);
    run(30);
    check(!has("route via") && sa_rd16(SA_V_NEXT_LEVEL) == 26 && sa_rd16(SA_V_NEXT_ACT) == 1,
          "Station Square 1 to 2: direct");
    /* the take (the word cleared with the fade), then the old area again: no arrival there */
    w16(SA_V_EXIT_REQ, 0);
    w16(SA_V_LSTATE, 9);
    run(2);
    game(5, 0xF, 26, 0); /* back at area 1: not the target area */
    run(10);
    warp_status(&st);
    check(st.state == WARP_REQUESTED, "same-level target: the old act is no arrival");
    w16(SA_V_ACT, 1);
    run(1);
    check(has("arrived level 26 act 1"), "same-level target: arrival at the act");
    /* began by the act alone: the word cleared and the act changed at one boundary, no level state 9 or 0x11 */
    reset(0);
    story(0);
    game(5, 0xF, 26, 0);
    run(5);
    warp_arm(F, 26, 1, WARP_VIA_MENU);
    run(30);
    w16(SA_V_EXIT_REQ, 0);
    w16(SA_V_LSTATE, 4);
    w16(SA_V_ACT, 1);
    run(1);
    check(has("level change began (level state 4)") && !has("took another exit"), "same-level target: began by the act");
    w16(SA_V_LSTATE, 0xF);
    run(1);
    check(has("arrived level 26 act 1"), "same-level target: then arrival at the act");
}

/* ---- a place inside an act (warp.c, warp_targets.h WarpPlace) ---- */
static void wf(u32 a, f32 v) { w32(a, f2u(v)); }
static void start_at(u32 row, u32 lv, u32 act, f32 x, f32 y, f32 z, u32 ang) {
    w16(row, lv);
    w16(row + 2, act);
    wf(row + 4, x);
    wf(row + 8, y);
    wf(row + 12, z);
    w32(row + 16, ang);
}
#define ICE1 (SA_STARTS + SA_START_ROW)   /* Sonic's start of Ice Cap's second act in the made-up table */
#define ICE2 (ICE1 + SA_START_ROW)
#define TP1 0x8C19D2D4u                   /* Amy's of Twinkle Park's second act */
static void starts(void) {
    start_at(SA_STARTS, 8, 0, 1, 2, 3, 0);
    start_at(ICE1, 8, 1, 1060, 336, 280, 0);
    start_at(ICE2, 8, 2, 120, 375, -40, 0x8800);
    start_at(ICE2 + SA_START_ROW, 43, 0, 0, 0, 0, 0);
    start_at(TP1, 3, 1, 723, 70, -358, 0xC000);
    start_at(TP1 + SA_START_ROW, 43, 0, 0, 0, 0, 0);
}
static int start_is(u32 row, f32 x, f32 y, f32 z, u32 ang) {
    return u2f(sa_rd32(row + 4)) == x && u2f(sa_rd32(row + 8)) == y && u2f(sa_rd32(row + 12)) == z && sa_rd32(row + 16) == ang;
}
static int ice_ours(void) { return start_is(ICE1, 700, 335, -203, 0x96C0); }
static int ice_theirs(void) { return start_is(ICE1, 1060, 336, 280, 0); }
static void record(u32 lv, u32 act, f32 x, f32 y, f32 z) {
    w16(SA_V_RESTART, lv << 8 | act);
    w32(SA_V_RESTART + 8, 1);
    wf(SA_V_RESTART + 12, x);
    wf(SA_V_RESTART + 16, y);
    wf(SA_V_RESTART + 20, z);
}
/* the game takes the request: the fade, the load of (lv, act), free play there */
static void taken(u32 lv, u32 act) {
    w16(SA_V_EXIT_REQ, 0);
    w16(SA_V_LSTATE, 9);
    run(3);
    game(lv >= 26 ? 5 : 4, 4, lv, act);
    run(2);
    game(lv >= 26 ? 5 : 4, 0xF, lv, act);
    run(2);
}
static void to_ice3(int via) { /* from a field to the end of the cave */
    reset(0);
    starts();
    story(0);
    warp_arm(F, 8, 2, via);
    run(30);
}
static void t_place(void) {
    WarpStatus st;
    to_ice3(WARP_VIA_MENU);
    check(has("armed level 8 act 2 char 0 at 26,3 mode 5 lstate F event -1 via menu place") && has("request level 8 act 1 how free") &&
              sa_rd16(SA_V_NEXT_LEVEL) == 8 && sa_rd16(SA_V_NEXT_ACT) == 1,
          "a place: Ice Cap 3 loads the act that holds the end of the cave");
    check(ice_ours() && start_is(ICE2, 120, 375, -40, 0x8800) && start_is(TP1, 723, 70, -358, 0xC000) &&
              sa_rd16(ICE1) == 8 && sa_rd16(ICE1 + 2) == 1 && count("start_") == 4,
          "a place: the act's start holds it with the request, no other start");
    taken(8, 1);
    record(8, 1, 700, 335, -203);
    warp_status(&st);
    check(has("arrived level 8 act 1 char 0") && !has("arrived-other") && st.outcome == WARP_OUT_ARRIVED && st.act == 2,
          "a place: arrived, the status names the row");
    check(warp_here() == 2, "a place: he is in Ice Cap 3");
    static const u8 k_ls[] = {6, 4, 0xF, 0x10, 0xB, 4, 0xF, 8, 0x12, 0x13, 1, 4, 0xF}; /* a death, Restart, GAME OVER */
    int held = 1;
    for (size_t i = 0; i < sizeof k_ls; i++) {
        w16(SA_V_LSTATE, k_ls[i]);
        run(20);
        held &= ice_ours();
    }
    w16(SA_V_ACT, 2);
    record(8, 2, 120, 375, -40);
    run(20);
    check(held && ice_ours() && count("start_") == 4 && warp_here() == 2, "a place: the start stays while he is in the stage");
    /* on the board: the section's beginning lies in the act before, so it is not "already there" */
    check(warp_arm(F, 8, 1, WARP_VIA_MENU) > 0, "a place: from the board to Ice Cap 2");
    warp_cancel(F);
    check(warp_arm(F, 8, 2, WARP_VIA_MENU) > 0, "a place: from the board to the end of the cave");
    run(30);
    check(has("route via level 26 act 0") && ice_ours() && sa_rd16(SA_V_NEXT_LEVEL) == 26, "a place: by way of a field");
    taken(26, 0);
    check(ice_theirs() && has("back:start_x") && count("start_") == 8, "a place: out of the stage the game's own start is back");
    run(30);
    check(ice_ours() && sa_rd16(SA_V_NEXT_LEVEL) == 8 && sa_rd16(SA_V_NEXT_ACT) == 1 && count("start_") == 12,
          "a place: and the place again with the request for it");
    taken(8, 1);
    record(8, 1, 706, 335, -200);
    check(warp_arm(F, 8, 2, WARP_VIA_MENU) == -WARP_REF_THERE, "a place: at the end of the cave he is there already");
    record(8, 1, 1060, 336, 280);
    check(warp_here() == 1 && warp_arm(F, 8, 1, WARP_VIA_MENU) == -WARP_REF_THERE, "a place: come from Ice Cap 1 he is in Ice Cap 2");
    check(warp_arm(F, 8, 2, WARP_VIA_MENU) > 0, "a place: and may warp to the end of the cave");
    warp_cancel(F);
    record(8, 1, 700, 335, -203);
    check(warp_arm(F, 8, 1, WARP_VIA_MENU) > 0, "a place: from the end of the cave to Ice Cap 2");
    run(30);
    taken(26, 0);
    run(30);
    check(ice_theirs() && has("request level 8 act 1 how free") && sa_rd16(SA_V_NEXT_ACT) == 1, "a place: Ice Cap 2 at the game's own start");
    /* the story left: the title */
    to_ice3(WARP_VIA_SCRIPT);
    taken(8, 1);
    game(0xA, 0x15, 0, 0);
    run(2);
    check(ice_theirs() && count("start_") == 8, "a place: the title: the game's own start is back");
    /* requests that end without it */
    to_ice3(WARP_VIA_SCRIPT);
    run(700);
    check(has("rejected") && ice_theirs(), "a place: rejected: back");
    to_ice3(WARP_VIA_SCRIPT);
    w16(SA_V_LSTATE, 0x10);
    run(4900);
    check(has("failed (not reached") && ice_theirs(), "a place: not reached: back");
    to_ice3(WARP_VIA_SCRIPT);
    w16(SA_V_EXIT_REQ, 0); /* a death takes the exit */
    w16(SA_V_LSTATE, 6);
    run(1);
    check(has("took another exit") && ice_theirs(), "a place: lost to a death: back");
    warp_cancel(F);
    run(40);
    check(ice_theirs() && count("start_") == 8, "a place: cancelled then: nothing more");
    to_ice3(WARP_VIA_SCRIPT);
    taken(33, 0); /* somewhere else */
    run(30);
    check(has("failed (the game took the player elsewhere)") && ice_theirs(), "a place: taken elsewhere: back");
    /* who has a place, and who has none */
    to_ice3(WARP_VIA_SCRIPT | WARP_VIA_DIRECT);
    check(!has("start_") && sa_rd16(SA_V_NEXT_ACT) == 2 && !has(" place"), "a place: a script's direct warp goes to the act itself");
    to_ice3(WARP_VIA_BOT);
    check(!has("start_") && sa_rd16(SA_V_NEXT_ACT) == 2, "a place: the bot too");
    reset(0);
    starts();
    story(2);
    warp_arm(F, 8, 2, WARP_VIA_MENU);
    run(30);
    check(!has("start_") && sa_rd16(SA_V_NEXT_ACT) == 2, "a place: Tails' Ice Cap is his race");
    check(warp_arm(F, 3, 1 | WT_AGAIN, WARP_VIA_SCRIPT) < 0, "a place: Amy's castle is no target for Tails");
    /* Amy's castle: once before the hall of mirrors, once after it */
    for (int again = 0; again < 2; again++) {
        reset(0);
        starts();
        story(5);
        warp_arm(F, 3, again ? 1 | WT_AGAIN : 1, WARP_VIA_MENU);
        run(30);
        check(sa_rd16(SA_V_NEXT_LEVEL) == 3 && sa_rd16(SA_V_NEXT_ACT) == 1 &&
                  (again ? start_is(TP1, 350, 100, 550, 0xC000) : start_is(TP1, 723, 70, -358, 0xC000)),
              again ? "Amy: section 3 begins after the hall" : "Amy: section 1 at the castle's front");
        taken(3, 1);
        record(3, 1, again ? 350.0f : 723.0f, again ? 100.0f : 70.0f, again ? 550.0f : -358.0f);
        warp_status(&st);
        check(st.outcome == WARP_OUT_ARRIVED && warp_here() == (again ? 1 | WT_AGAIN : 1), "Amy: and she is in that section");
    }
    check(warp_arm(F, 3, 1, WARP_VIA_MENU) > 0, "Amy: from section 3 to section 1");
    warp_cancel(F);
    record(3, 1, 723, 70, -358);
    check(warp_arm(F, 3, 1 | WT_AGAIN, WARP_VIA_MENU) > 0, "Amy: from section 1 to section 3");
    /* the recordings: the armed line's word "place" tells the shadow check; one from before it has none */
    for (int old = 0; old < 2; old++) {
        reset(0);
        starts();
        story(0);
        char l[160];
        snprintf(l, sizeof l, "warp: frame %u req 2 armed level 8 act 2 char 0 at 26,3 mode 5 lstate F event -1 via script%s\n",
                 (unsigned)F, old ? "" : " place");
        warp_feed_command(l);
        run(30);
        check(old ? sa_rd16(SA_V_NEXT_ACT) == 2 && !has("start_") && !has(" place") : ice_ours() && has("via script place"),
              old ? "a place: an older recording's warp goes to the act itself" : "a place: a recording's warp goes there");
    }
}
/* dry mode writes the same lines: the pokes applied as a replay does */
static void t_place_dry(void) {
    static char live[4096][200];
    int nl = 0, same = 1;
    for (int dry = 0; dry < 2; dry++) {
        reset(dry);
        starts();
        int k = 0;
        game(0xB, 0x15, 0, 0);
        warp_set_story_char(F, 0);
        for (int phase = 0; phase < 7; phase++) {
            static const u8 k_n[7] = {5, 2, 55, 30, 3, 40, 10};
            if (phase == 1) game(0x10, 0x15, 0, 0);
            if (phase == 2) game(5, 0xF, 26, 3);
            if (phase == 3) warp_arm(F, 8, 2, WARP_VIA_MENU);
            if (phase == 4) { w16(SA_V_EXIT_REQ, 0); w16(SA_V_LSTATE, 9); }
            if (phase == 5) game(4, 0xF, 8, 1);
            if (phase == 6) game(5, 0xF, 33, 1);
            for (int i = 0; i < k_n[phase]; i++) {
                cpu();
                warp_boundary(++F);
                for (; dry && k < g_nlog; k++) {
                    unsigned fr, bits, a, v, o;
                    if (sscanf(g_log[k], "poke: frame %u w%u %x %x old %x", &fr, &bits, &a, &v, &o) == 5)
                        warp_apply_logged(a, (int)bits / 8, v, o);
                }
            }
        }
        if (!dry) memcpy(live, g_log, sizeof live), nl = g_nlog;
    }
    for (int i = 0; i < nl; i++) same &= !strcmp(live[i], g_log[i]);
    check(same && nl == g_nlog && count("start_") == 8 && ice_theirs(), "a place: dry mode makes the live run's lines");
}

static void t_redirect_guards(void) {
    reset(0);
    story(0);
    w32(SA_V_EVENT, 1); /* the intro event */
    warp_arm(F, 1, 0, WARP_VIA_SCRIPT);
    run(100);
    check(has("waiting event") && !has("request level"), "waits during an event");
    w16(SA_V_EXIT_REQ, 3); /* the game leaves for Chaos 0 */
    w16(SA_V_NEXT_LEVEL, 15);
    w32(SA_V_VMS_SAVE, 1);
    run(5);
    check(has("waiting save") && sa_rd16(SA_V_NEXT_LEVEL) == 15, "no redirect during a VMS save");
    w32(SA_V_VMS_SAVE, 0);
    w32(SA_V_VSYNC_CB, SA_MOVIE_LO + 0x100);
    run(5);
    check(has("waiting movie") && sa_rd16(SA_V_NEXT_LEVEL) == 15, "no redirect during a movie");
    w32(SA_V_VSYNC_CB, 0x8C64162Cu);
    run(1);
    check(has("request level 1 act 0 how redirect") && sa_rd16(SA_V_NEXT_LEVEL) == 1 && !has("exit_req"),
          "redirect: only the destination is written");
    /* the game asks for another level on the way */
    w16(SA_V_NEXT_LEVEL, 20);
    run(1);
    check(has("redirect (the game asked for 20,0)") && sa_rd16(SA_V_NEXT_LEVEL) == 1, "redirect on the way");
}

static void t_forced_hung_left(void) {
    reset(0);
    story(0);
    game(4, 0xF, 36, 0);
    w8(SA_V_CTRL, 0); /* Sky Chase-like: control off, no event */
    warp_arm(F, 26, 0, WARP_VIA_SCRIPT);
    run(599);
    check(!has("request level"), "no forced request before 600");
    run(1);
    check(has("request level 26 act 0 how forced"), "forced request after 600 without free play");
    w16(SA_V_LSTATE, 9);
    w16(SA_V_EXIT_REQ, 0);
    run(2);
    game(4, 4, 0, 0); /* stuck in a level start */
    run(4800);
    check(has("hung (level state 4 for 4800 frames) level 0 act 0"), "hung after 4800 in a level start");
    check(!strcmp(warp_badge(), "GAME STUCK"), "badge GAME STUCK");
    WarpStatus st;
    warp_status(&st);
    check(st.outcome == WARP_OUT_HUNG && st.hung, "status: hung");
    check(!st.can_arm && warp_arm(F, 26, 0, WARP_VIA_MENU) == -WARP_REF_HUNG,
          "hung: no menu warp (can_arm 0, refused)");
    check(warp_arm(F, 26, 0, WARP_VIA_SCRIPT) > 0, "hung: a script may still arm");
    /* no forced request in a short gap between two events */
    reset(0);
    story(0);
    w8(SA_V_CTRL, 0);
    w32(SA_V_EVENT, 7);
    warp_arm(F, 1, 0, WARP_VIA_SCRIPT);
    run(700);
    w32(SA_V_EVENT, 0xFFFFFFFFu);
    run(5);
    w32(SA_V_EVENT, 8);
    run(100);
    check(!has("request level"), "no forced request in a gap between events");
    w32(SA_V_EVENT, 0xFFFFFFFFu);
    run(29);
    check(!has("request level"), "forced needs 30 boundaries of a running level");
    run(1);
    check(has("request level 1 act 0 how forced"), "then forced");
    /* armed, then the game leaves the story */
    reset(0);
    story(0);
    w32(SA_V_EVENT, 5);
    warp_arm(F, 1, 0, WARP_VIA_SCRIPT);
    run(10);
    game(0xA, 0x15, 0, 0);
    run(1);
    check(has("cancelled (left the story: mode A)"), "cancelled when the game leaves the story");
}

/* Perfect Chaos, watched: its first scene (8,774 fields) outlasts START_LATE, so the arrival is logged inside it (two
 * scenes play, then the fight: the gameplay line, t_landed). Here the game leaves before any play. */
static void t_unplayed(void) {
    reset(0);
    story(0);
    warp_arm(F, 19, 0, WARP_VIA_SCRIPT);
    run(30);
    w16(SA_V_LSTATE, 9);
    w16(SA_V_EXIT_REQ, 0);
    run(2);
    game(4, 0xF, 19, 0);
    w8(SA_V_CTRL, 0);
    w32(SA_V_EVENT, 0xFD);
    run(3600);
    check(has("arrived level 19 act 0 char 0 mode 4 after") && has("(no control yet)"), "a long first scene: arrived late");
    game(5, 0x15, 26, 0); /* the game leaves before the fight */
    run(1);
    check(has("req 2 left level 19 act 0 without gameplay"), "left without gameplay");
}

/* A warp to a place that begins with a scene (warp.c landed_step), the warp machine and the scene skip together as the
 * apps run them: at every boundary the machine's step, then the skip's, told whether the machine drives (warp_busy);
 * START from the pad in the input phase. The scene's thread is planted parked in the game's frame wait. */
#define SC_T 0x8C826620u
#define SC_TOP 0x8C827620u
#define SC_SP 0x8C8275A0u
static int g_closed = 1; /* the card closed for the session, as after every warp's request (0: the player's own save) */
static void both(int n) {
    static const SkipCpu c = {SA_PC_FRAME_WAIT_LO, 0x8CFFFF00u, SK_GBR, 0, 0, 0, 0, 0, 0};
    for (int i = 0; i < n; i++) {
        run(1);
        sceneskip_boundary(F, &c, g_closed, warp_busy(), 1);
    }
}
static u16 pad_field(u16 buttons) { /* one input phase: what the game gets of the buttons */
    DcInput in;
    memset(&in, 0, sizeof in);
    in.buttons = buttons;
    sceneskip_input(F, &in, 0, g_closed, 1);
    return in.buttons;
}
static u16 press_start(void) {
    pad_field(0);
    return pad_field(DC_BTN_START);
}
static void scene_on(u32 ev) { /* a scene from its first boundary: the event, then its registration */
    w32(SA_V_EVENT, ev);
    w8(SA_V_CTRL, 0);
    w32(SK_HANDLE, 0);
    both(1);
    w32(SK_DESC, 0x8CB80020u);
    w32(SK_DESC + 4, SC_T);
    w32(SC_T + 16, SC_SP);
    w32(SC_T + 20, SC_TOP);
    w32(SC_T + 32, 1);
    w32(SC_SP + 60, SK_FRAMEWAIT);
    w32(SK_CURTHR, 0x8C7A094Cu);
    w32(SK_HANDLE, SK_DESC);
    both(1);
}
static void scene_off(void) { /* its end: control */
    w32(SA_V_EVENT, 0xFFFFFFFFu);
    w32(SK_HANDLE, 0);
    w8(SA_V_CTRL, 1);
}
/* story() with the skip beside the machine (it takes nothing before it has seen a story start) */
static void story_both(int dry, int ch) {
    reset(dry);
    sceneskip_init(log_cb, NULL, 1);
    g_closed = 1;
    game(0xB, 0x15, 0, 0);
    warp_set_story_char(F, ch);
    both(5);
    game(0x10, 0x15, 0, 0);
    both(2);
    w16(SA_V_CHAR, (u32)ch); /* (the machine's own write; not made in dry mode) */
    game(5, 0xF, 26, 3);
    both(5);
}
/* from a field: a warp to lv, act, its request, the fade and the load, to the level's start (level state 4) without
 * control and before any scene; returns 1 when the machine drove all the way */
static int fly(int dry, int ch, int lv, int act) {
    story_both(dry, ch);
    warp_arm(F, lv, act, WARP_VIA_MENU);
    both(30);
    int drove = warp_busy();
    w16(SA_V_EXIT_REQ, 0);
    w16(SA_V_LSTATE, 9);
    for (int i = 0; i < 20; i++) both(1), drove &= warp_busy();
    for (u32 ls = 0x11; ls < 0x17; ls += ls == 0x11 ? 4 : 1) { /* 0x11 in the old level, 0x15 and 0x16 in the new one */
        w16(SA_V_LSTATE, ls);
        if (ls == 0x15) game(4, 0x15, (u32)lv, (u32)act), w8(SA_V_CTRL, 0);
        for (int i = 0; i < 30; i++) both(1), drove &= warp_busy();
    }
    w16(SA_V_LSTATE, 4);
    both(3);
    return drove && warp_busy();
}

static void t_landed(void) {
    WarpStatus st;
    char b[160];
    /* 1. START one second into the scene Perfect Chaos begins with: it starts in the level's start (level state 4) */
    int drove = fly(0, 0, 19, 0);
    check(drove && press_start() == DC_BTN_START && !has("press scene") && !strcmp(warp_badge(), "WARPING"),
          "landed: before the scene the machine drives, a START is the game's");
    pad_field(0);
    scene_on(0xFD);
    warp_status(&st);
    check(st.state == WARP_REQUESTED && st.landed && !warp_busy() && sceneskip_possible(1) == SKIP_SCENE,
          "landed: from the scene's first boundary on the machine no longer drives (START and its hint)");
    check(st.can_arm && !strcmp(warp_badge(), "WARP OK"), "landed: the page offers places, the badge says WARP OK");
    both(58);
    check(press_start() == 0 && has("press scene EV00FD"), "landed: START one second in is taken");
    both(35);
    check(!has("scene EV00FD char"), "landed: the level's start still defers the cut (the start-up rule)");
    w16(SA_V_LSTATE, 0xF);
    both(1);
    snprintf(b, sizeof b, "skip: frame %u scene EV00FD char 0", (unsigned)F);
    check(has(b) && !has("refused"), "landed: the scene is cut at the first boundary of the running level");
    check(!has("arrived"), "landed: no arrival before control");
    both(2);
    scene_off();
    both(1);
    snprintf(b, sizeof b, "warp: frame %u req 2 arrived level 19 act 0 char 0 mode 4 after ", (unsigned)F);
    check(has(b) && !has("no control yet"), "landed: the arrival at control, its line as ever");
    both(3);
    scene_on(0xFF); /* the second scene */
    both(60);
    press_start();
    both(3);
    check(has("scene EV00FF char") && count("skip: frame") == 4 && !has("refused"), "landed: the scene after it too");
    scene_off();
    both(60);
    warp_status(&st);
    check(st.state == WARP_IDLE && !st.landed && st.outcome == WARP_OUT_ARRIVED && st.played && st.routing == 0,
          "landed: over at the arrival");
    /* 2. watched: every line as it was: arrived without control START_LATE boundaries into the level, then the gameplay
     * line at the first control; START works before and after that arrival */
    fly(0, 0, 19, 0);
    scene_on(0xFD);
    both(90);
    w16(SA_V_LSTATE, 0xF);
    both(3599);
    warp_status(&st);
    check(st.state == WARP_REQUESTED && st.landed && !has("arrived") && !strcmp(warp_badge(), ""),
          "landed, watched: no arrival line yet, the badge quiet after its three seconds");
    both(1);
    warp_status(&st);
    check(has("arrived level 19 act 0 char 0 mode 4 after") && has("(no control yet)") && st.state == WARP_IDLE &&
              !st.landed && !strcmp(warp_badge(), ""),
          "landed, watched: arrived after START_LATE boundaries, no second WARP OK");
    both(1000);
    press_start();
    both(3);
    check(has("scene EV00FD char") && !has("refused"), "landed, watched: START after that arrival too");
    scene_off();
    both(1);
    check(has("gameplay level 19 act 0 after"), "landed, watched: then the gameplay line");
    /* 3. the player's own save (a card that is not closed): nothing more may be skipped than without a warp */
    fly(0, 0, 19, 0);
    g_closed = 0;
    scene_on(0xFD);
    both(100);
    check(sceneskip_possible(0) == SKIP_NONE && press_start() == DC_BTN_START && !has("press scene"),
          "landed on the player's own save: START reaches the game");
    g_closed = 1;
    /* 4. another warp chosen in the scene: the first ends there, as reached; the new one waits for free play */
    fly(0, 0, 19, 0);
    scene_on(0xFD);
    both(100);
    check(warp_arm(F, 19, 0, WARP_VIA_MENU) == -WARP_REF_THERE && warp_arm(F, 11, 0, WARP_VIA_MENU) < 0 &&
              !has("arrived"),
          "landed: a warp refused leaves the first one as it is");
    int r = warp_arm(F, 15, 0, WARP_VIA_MENU);
    warp_status(&st);
    check(r > 0 && has("req 2 arrived level 19 act 0 char 0 mode 4 after") && has("(no control yet)") &&
              has("armed level 15 act 0") && st.state == WARP_ARMED && st.req == (u32)r && st.outcome == WARP_OUT_ARRIVED,
          "landed: a second warp in the scene, the first one ends as arrived");
    both(700);
    w16(SA_V_LSTATE, 0xF);
    both(700);
    check(!has("request level 15") && has("waiting event"), "landed: the second warp waits for the scene");
    press_start();
    both(3);
    check(has("scene EV00FD char"), "landed: START takes the scene while it waits");
    scene_off();
    both(30);
    check(has("gameplay level 19 act 0") && has("request level 15 act 0 how free") && warp_busy(),
          "landed: then the second warp's request, and the machine drives again");
    /* 5. the scene of a field on the way: START takes it, but the machine is not done: no other warp, WARPING */
    story_both(0, 0);
    game(4, 0xF, 8, 1);
    both(5);
    warp_arm(F, 8, 2, WARP_VIA_SCRIPT);
    both(30);
    w16(SA_V_EXIT_REQ, 0);
    w16(SA_V_LSTATE, 9);
    both(3);
    game(5, 4, 26, 0);
    scene_on(0x20);
    warp_status(&st);
    check(!warp_busy() && !st.landed && !st.can_arm && warp_arm(F, 1, 0, WARP_VIA_SCRIPT) == -WARP_REF_BUSY &&
              !strcmp(warp_badge(), "WARPING"),
          "a scene in the field on the way: START, but no other warp");
    press_start();
    both(50);
    w16(SA_V_LSTATE, 0xF);
    both(3);
    check(has("scene EV0020 char") && !has("refused (") , "a scene in the field on the way: cut");
    scene_off();
    both(31);
    check(has("route-arrived level 26 act 0") && has("request level 8 act 2 how free") && warp_busy(),
          "a scene in the field on the way: then the target");
    /* the second leg lands anew: the first leg's scene does not count for it */
    w16(SA_V_EXIT_REQ, 0);
    w16(SA_V_LSTATE, 9);
    both(3);
    game(4, 4, 8, 2);
    w8(SA_V_CTRL, 0);
    both(20);
    check(warp_busy(), "the target's load after it: the machine drives");
    /* 6. a scene that leads the player on (an exit of the game's at its end): reached, watched or cut */
    fly(0, 2, 26, 4);
    scene_on(0x32);
    w16(SA_V_LSTATE, 0xF);
    both(500);
    w16(SA_V_EXIT_REQ, 3);
    w16(SA_V_NEXT_LEVEL, 33);
    both(1);
    check(!has("redirect") && sa_rd16(SA_V_NEXT_LEVEL) == 33, "a scene that leads on: its exit is the game's");
    w16(SA_V_EXIT_REQ, 0);
    w16(SA_V_LSTATE, 9);
    both(20);
    w32(SA_V_EVENT, 0xFFFFFFFFu);
    game(5, 0x15, 33, 0);
    both(1);
    warp_status(&st);
    check(has("left level 26 act 4 without gameplay (its scene led on) now level 33 act 0 mode 5 lstate 15") &&
              !has("failed") && st.state == WARP_IDLE && st.outcome == WARP_OUT_ARRIVED && strcmp(warp_badge(), "WARP FAILED"),
          "a scene that leads on: the warp got there");
    /* without a scene it is still a failure (the garden's hand-over, t_lost_more A2), the level running or not */
    fly(0, 0, 32, 5);
    w16(SA_V_LSTATE, 0xF);
    both(20);
    game(5, 0x15, 40, 0);
    both(1);
    warp_status(&st);
    check(has("failed (the game took the player on from the destination) now level 40") && !has("led on") &&
              st.outcome == WARP_OUT_FAILED && !strcmp(warp_badge(), "WARP FAILED"),
          "taken on from the target without a scene: the warp failed");
    /* nor is a field on the way the target, whatever its scene does */
    story_both(0, 0);
    game(4, 0xF, 8, 1);
    both(5);
    warp_arm(F, 8, 2, WARP_VIA_SCRIPT);
    both(30);
    w16(SA_V_EXIT_REQ, 0);
    w16(SA_V_LSTATE, 9);
    both(3);
    game(5, 0xF, 26, 0);
    scene_on(0x20);
    both(50);
    w16(SA_V_LSTATE, 9);
    both(5);
    game(5, 0x15, 33, 0);
    both(1);
    warp_status(&st);
    check(has("failed (the game took the player on from the destination) now level 33") && !has("its scene led on") &&
              st.outcome == WARP_OUT_FAILED,
          "a scene that leads on from a field on the way: the warp failed");
    /* 7. a slow load and a long scene together outlast REQ_TIMEOUT: reached, not failed */
    fly(0, 0, 19, 0);
    both(1500);
    scene_on(0xFD);
    w16(SA_V_LSTATE, 0xF);
    both(3300);
    check(!has("failed") && has("arrived level 19 act 0") && has("(no control yet)"),
          "landed: a slow load before a long scene is no failure");
    /* 8. a movie there counts as a scene (the hint, and a movie that leads on) */
    fly(0, 0, 32, 0);
    w32(SA_V_VSYNC_CB, 0x8CEB1000u);
    both(1);
    warp_status(&st);
    check(st.landed && !warp_busy(), "landed: a movie at the level's start as a scene");
    /* 9. a warp the player walked into the target before: reached too, for the badge */
    story_both(0, 0);
    warp_arm(F, 26, 4, WARP_VIA_MENU);
    both(10);
    w16(SA_V_ACT, 4);
    both(400);
    check(has("(already there)") && !strcmp(warp_badge(), ""), "already there: the badge is over after three seconds");
    warp_arm(F, 26, 3, WARP_VIA_MENU);
    both(10);
    w16(SA_V_ACT, 3);
    both(30);
    check(count("(already there)") == 2 && !strcmp(warp_badge(), "WARP OK"), "already there: the badge says WARP OK");
}

/* the same session in dry mode (the shadow check of a replay): the arrival a second warp makes, and the scene that
 * leads on, line by line as live */
static void landed_session(int dry) {
    fly(1, 0, 19, 0); /* (both passes with the machine dry: only its lines count; the writes are made by hand) */
    scene_on(0xFD);
    both(100);
    char line[200];
    snprintf(line, sizeof line,
             "warp: frame %u req 3 armed level 26 act 4 char 0 at 19,0 mode 4 lstate 4 event 253 via menu\n", (unsigned)F);
    if (!dry) warp_arm(F, 26, 4, WARP_VIA_MENU);
    else warp_feed_command(line);
    w16(SA_V_LSTATE, 0xF);
    scene_off();
    both(31);
    w16(SA_V_NEXT_LEVEL, 26);
    w16(SA_V_NEXT_ACT, 4);
    w16(SA_V_LSTATE, 9);
    both(5);
    game(5, 4, 26, 4);
    scene_on(0x32);
    w16(SA_V_LSTATE, 0xF);
    both(50);
    w32(SA_V_EVENT, 0xFFFFFFFFu);
    game(5, 0x15, 33, 0);
    both(5);
}
static void t_landed_dry(void) {
    static char live[4096][200];
    landed_session(0);
    int nl = g_nlog;
    memcpy(live, g_log, sizeof live);
    int armed = has("armed level 26 act 4 char 0 at 19,0 mode 4 lstate 4 event 253 via menu");
    landed_session(1);
    int same = g_nlog == nl;
    for (int i = 0; same && i < nl; i++) same = !strcmp(live[i], g_log[i]);
    check(armed && same && has("req 2 arrived level 19 act 0") && has("its scene led on"),
          "landed: the shadow check makes the live run's lines from its command lines");
}

/* The remarks of the confirmation page ("Warp to"): each in one or two lines of its place (warpmenu.c draws it above the
 * sentence that has three), at 40 characters a line (the width of 272 px holds about 47 of the system font's at that
 * size), and Perfect Chaos' true (two scenes, then the fight: what plays there was measured on the PC). */
static int lines_at(const char *s, int room) {
    int n = 1, x = 0;
    while (*s) {
        int k = (int)strcspn(s, " ");
        if (x && x + 1 + k > room) n++, x = 0;
        x += (x ? 1 : 0) + k;
        s += k;
        while (*s == ' ') s++;
    }
    return n;
}
static void t_notes(void) {
    int n = 0, ok = 1;
    for (int lv = 0; lv < 43; lv++)
        for (int act = 0; act < 8; act++) {
            const WarpTarget *t = warp_target_find(lv, act);
            if (!t || !t->note) continue;
            n++;
            if (lines_at(t->note, 40) > 2) ok = 0, printf("     \"%s\" needs %d lines\n", t->note, lines_at(t->note, 40));
        }
    check(ok && n >= 8, "notes: every remark fits its two lines");
    check(lines_at("aaaa bbbb cccc", 9) == 2 && lines_at("aaaa bbbb cccc", 8) == 3, "notes: the measure itself");
    const WarpTarget *pc = warp_target_find(19, 0);
    check(pc && pc->note && strstr(pc->note, "then the fight") && !strstr(pc->note, "no fight"),
          "notes: Perfect Chaos has its fight");
}

/* to the story start with character ch (the assist on first); the game then in mode 5, level state 0x15 */
static void story_upg(int ch) {
    reset(0);
    warp_set_upgrades(1);
    game(0xB, 0x15, 0, 0);
    warp_set_story_char(F, ch);
    run(5);
    game(0x10, 0x15, 0, 0);
    run(2);
    game(5, 0x15, 26, 3); /* mode 5 and no player, but no level start yet (the location chooser runs here) */
    run(3);
}

static void t_upgrades(void) {
    story_upg(3);
    check(sa_rd8(UPG_ADDR) == 0 && !has("upgrade:"), "upgrades: nothing before the first level start");
    w16(SA_V_LSTATE, 4); /* the level start, no player yet: the moment */
    run(1);
    check(sa_rd8(UPG_ADDR) == 1 && sa_rd8(UPG_ADDR + 1) == 1 && has("w8 8C7A0000 01 old 00 req 0 upgrade:test_claws") &&
              has("w8 8C7A0001 01 old 00 req 0 upgrade:test_gloves") && has("upgrades applied char 3 (start, 2 writes)"),
          "upgrades: each flag byte written 1 at the first level start without a player, logged");
    int n = count("upgrade:");
    w8(UPG_ADDR, 0);
    run(5);
    game(5, 0xF, 26, 3);
    w32(SA_V_PLAYER1, 0x8C800000u);
    run(40);
    check(count("upgrade:") == n && sa_rd8(UPG_ADDR) == 0, "upgrades: once per session");
    /* fallback: a player exists before a level start without one */
    story_upg(3);
    w32(SA_V_PLAYER1, 0x8C800000u);
    w16(SA_V_LSTATE, 4);
    run(3);
    check(!has("upgrade:"), "upgrades fallback: not at a level start with a player");
    game(5, 0xF, 26, 3);
    w32(SA_V_EVENT, 7);
    run(3);
    check(!has("upgrade:"), "upgrades fallback: not during an event");
    w8(UPG_ADDR, 1); /* already set: written anyway, the old value logged */
    w32(SA_V_EVENT, 0xFFFFFFFFu);
    run(1);
    check(sa_rd8(UPG_ADDR) == 1 && sa_rd8(UPG_ADDR + 1) == 1 && has("w8 8C7A0000 01 old 01 req 0 upgrade:test_claws") &&
              has("upgrades applied char 3 (free, 2 writes)"), "upgrades fallback: at the first free play, written even if set");
    /* only the session character's rows */
    story_upg(0);
    w16(SA_V_LSTATE, 4);
    run(2);
    check(sa_rd8(UPG_ADDR) == 0 && sa_rd8(UPG_ADDR + 1) == 0 && has("upgrades applied char 0 (start, 0 writes)"),
          "upgrades: only the session character's entries");
    /* off: nothing */
    reset(0);
    story(3);
    w16(SA_V_LSTATE, 4);
    run(3);
    check(sa_rd8(UPG_ADDR) == 0 && !has("upgrade"), "upgrades: nothing while the assist is off");
}

/* The play app's way (no session character): the game's character ch at the story start, then in a field. */
static void story_game(int ch) {
    game(0xB, 0x15, 0, 0);
    w16(SA_V_CHAR, (u32)ch);
    run(5);
    game(0x10, 0x15, 0, 0);
    run(2);
    game(5, 0x15, 26, 3);
    run(50);
    game(5, 0xF, 26, 3);
    run(5);
}

/* the frame of the first log line holding s (0 none) */
static unsigned frame_of(const char *s) {
    for (int i = 0; i < g_nlog; i++) {
        unsigned fr;
        if (strstr(g_log[i], s) && (sscanf(g_log[i], "warp: frame %u", &fr) == 1 || sscanf(g_log[i], "poke: frame %u", &fr) == 1))
            return fr;
    }
    return 0;
}

/* WARP_UPG_WARPED (the play app): nothing before the first request; from the boundary after it, at every level
 * start without a player, the missing flags of the character played */
static void t_upgrades_warped(void) {
    WarpStatus st;
    reset(0);
    warp_set_upgrades(WARP_UPG_WARPED);
    check(has("warp: frame 0 upgrades after the first warp"), "warped: the mode's line");
    warp_set_file_open(1); /* the play app with its card: the file is written until the first warp has closed it */
    check(has("warp: frame 0 save file open"), "warped: the file's line");
    story_game(3);
    for (int i = 0; i < 3; i++) { /* level starts without a player, before any warp */
        w16(SA_V_LSTATE, 4);
        run(4);
        game(5, 0xF, 26, 3);
        run(2);
    }
    warp_status(&st);
    check(sa_rd8(UPG_ADDR) == 0 && !has("upgrade:") && !st.warped && st.upgrades == WARP_UPG_WARPED,
          "warped: nothing at level starts before a warp");
    /* an armed warp that ends "already there" (the player walked in first): no request, the latch stays 0, so the
     * play app keeps its save file open */
    warp_arm(F, 5, 2, WARP_VIA_SCRIPT);
    run(5);
    game(5, 0xF, 5, 2);
    run(30);
    warp_status(&st);
    check(has("(already there)") && !has("request level") && !st.warped, "warped: already there, the latch stays 0");
    w16(SA_V_LSTATE, 4);
    run(3);
    check(sa_rd8(UPG_ADDR) == 0 && !has("upgrade:"), "warped: already there, no upgrade at the next level start");
    game(5, 0xF, 26, 3);
    run(5);
    warp_arm(F, 5, 2, WARP_VIA_SCRIPT);
    run(29);
    warp_status(&st);
    check(!st.warped && !has("request level"), "warped: latch 0 while the warp waits");
    run(1);
    warp_status(&st);
    check(has("request level 5 act 2 how free") && st.warped && !has("upgrade:"),
          "warped: latch 1 after the request's boundary, no upgrade written there");
    w16(SA_V_LSTATE, 9);
    w16(SA_V_EXIT_REQ, 0);
    run(3);
    game(4, 4, 5, 2); /* the level start, no player yet */
    run(1);
    check(sa_rd8(UPG_ADDR) == 0 && !has("upgrade:"), "warped: no upgrade while the save file is still open");
    warp_set_file_open(0); /* the platform has closed it (a save of the player's under way has ended) */
    check(has("save file closed"), "warped: the close's line");
    run(1);
    check(sa_rd8(UPG_ADDR) == 1 && sa_rd8(UPG_ADDR + 1) == 1 && sa_rd8(UPG_ADDR + 2) == 0 &&
              has("w8 8C7A0000 01 old 00 req 0 upgrade:test_claws") && has("w8 8C7A0001 01 old 00 req 0 upgrade:test_gloves") &&
              has("upgrades applied char 3 (level, 2 writes)"),
          "warped: the character's flags at the next level start, logged");
    int n = count("upgrade:");
    run(3);
    check(count("upgrade:") == n && count("upgrades applied") == 1, "warped: the same window writes nothing more");
    w32(SA_V_PLAYER1, 0x8C800000u);
    game(4, 0xF, 5, 2);
    run(5);
    check(has("arrived level 5 act 2"), "warped: arrived");
    w8(UPG_ADDR, 0); /* a flag lost (a story loaded from the card): with a player, nothing yet */
    run(3);
    check(count("upgrade:") == n, "warped: no write in play");
    w16(SA_V_LSTATE, 4); /* a level start that keeps the player (a direct same-level warp: level state 9, 4, F) */
    run(3);
    check(count("upgrade:") == n && sa_rd8(UPG_ADDR) == 0, "warped: no write at a level start while a player exists");
    w32(SA_V_PLAYER1, 0); /* a death restart */
    w16(SA_V_LSTATE, 4);
    run(1);
    check(sa_rd8(UPG_ADDR) == 1 && has("upgrades applied char 3 (level, 1 writes)") && count("upgrade:") == n + 1,
          "warped: a missing flag again at the next level start");
    run(1);
    w16(SA_V_LSTATE, 0xF);
    run(1);
    w16(SA_V_LSTATE, 4); /* all in place: no line */
    run(3);
    check(count("upgrades applied") == 2, "warped: a level start with every flag in place logs nothing");
    /* a title demo: nothing */
    w8(UPG_ADDR, 0);
    game(0xA, 0x15, 0, 0);
    run(10);
    w32(SA_V_DEMO, 1);
    game(4, 4, 5, 2);
    run(3);
    check(sa_rd8(UPG_ADDR) == 0 && count("upgrades applied") == 2, "warped: nothing in a title demo");
    /* another character from the title: a story start, then only its rows at its first level start */
    w32(SA_V_DEMO, 0);
    game(0xA, 0x15, 0, 0);
    run(5);
    w16(SA_V_CHAR, 5);
    game(0x10, 0x15, 0, 0);
    run(2);
    game(5, 0x15, 26, 3);
    run(3);
    check(sa_rd8(UPG_ADDR + 2) == 0, "warped: second character, nothing before its level start");
    w16(SA_V_LSTATE, 4);
    run(1);
    check(sa_rd8(UPG_ADDR + 2) == 1 && sa_rd8(UPG_ADDR) == 0 && has("upgrade:test_hammer") &&
              has("upgrades applied char 5 (level, 1 writes)"),
          "warped: a second character gets only its own rows");
    /* the request's boundary itself is a level start without a player (the bot's forced request): no write there,
     * the next boundary writes (the latch is set after the assist) */
    reset(0);
    warp_set_upgrades(WARP_UPG_WARPED);
    warp_set_bot_mode(1);
    story_game(3);
    game(4, 4, 1, 0);
    w8(SA_V_CTRL, 0);
    warp_arm(F, 26, 0, WARP_VIA_SCRIPT);
    run(700);
    unsigned rq = frame_of("request level 26 act 0 how forced"), up = frame_of("upgrade:test_claws");
    check(rq && up == rq + 1 && frame_of("(level, 2 writes)") == rq + 1,
          "warped: the request's boundary writes no flag, the next one does");
    /* a rejected request: the latch stays, the next level start writes */
    reset(0);
    warp_set_upgrades(WARP_UPG_WARPED);
    story_game(3);
    warp_arm(F, 1, 0, WARP_VIA_SCRIPT);
    run(30 + 600);
    warp_status(&st);
    check(has("rejected (level state F") && st.warped && !has("upgrade:"), "warped: rejected, the latch stays");
    w16(SA_V_LSTATE, 4);
    run(1);
    check(has("upgrades applied char 3 (level, 2 writes)"), "warped: after a rejection, the next level start writes");
}

/* a probed same-level warp (a field's area) keeps the player object: in WARP_UPG_WARPED with a flag missing it goes
 * through the other field; with the flags in place, and in the other modes, it stays direct. A stage's section is
 * routed in every mode (t_arrive_route), with its own reason. */
static void t_upgrades_route(void) {
    for (int k = 0; k < 5; k++) {
        reset(0);
        warp_set_upgrades(k == 2 ? WARP_UPG_ONCE : k == 3 ? WARP_UPG_OFF : WARP_UPG_WARPED);
        story_game(3);
        if (k == 4) game(4, 0xF, 1, 0);
        else game(5, 0xF, 26, 0);
        if (k == 1 || k == 4) {
            w8(UPG_ADDR, 1);
            w8(UPG_ADDR + 1, 1);
        }
        run(5);
        if (k == 4) warp_arm(F, 1, 1, WARP_VIA_SCRIPT);
        else warp_arm(F, 26, 1, WARP_VIA_SCRIPT);
        run(30);
        if (k == 0)
            check(has("route via level 33 act 0 (same-level warp: the upgrades need a level load)") &&
                      sa_rd16(SA_V_NEXT_LEVEL) == 33,
                  "warped: Station Square 1 to 2 with a flag missing goes through Mystic Ruins");
        else if (k == 3)
            check(!has("route via") && sa_rd8(UPG_ADDR) == 0 && sa_rd16(SA_V_NEXT_LEVEL) == 26 &&
                      sa_rd16(SA_V_NEXT_ACT) == 1,
                  "upgrades off: Station Square 1 to 2 direct (a flag missing)");
        else if (k == 4)
            check(has("route via level 26 act 0 (another section of a stage: a level load starts it)") &&
                      !has("the upgrades need") && sa_rd16(SA_V_NEXT_LEVEL) == 26,
                  "warped: Emerald Coast 1 to 2 with the flags in place: routed (a stage's section)");
        else
            check(!has("route via") && sa_rd16(SA_V_NEXT_LEVEL) == 26 && sa_rd16(SA_V_NEXT_ACT) == 1,
                  k == 1 ? "warped: Station Square 1 to 2 with the flags in place: direct"
                         : "upgrades on: Station Square 1 to 2 direct (a flag missing)");
    }
}

/* the mode's line is a command and feeds the mode; the outcome line is not; dry mode makes the live lines */
static int g_apply, g_applied;
static void run_apply(int n) {
    for (int i = 0; i < n; i++) {
        warp_boundary(++F);
        for (; g_apply && g_applied < g_nlog; g_applied++) {
            unsigned fr, bits, a, v, o;
            if (sscanf(g_log[g_applied], "poke: frame %u w%u %x %x old %x", &fr, &bits, &a, &v, &o) == 5)
                warp_apply_logged(a, (int)bits / 8, v, o);
        }
    }
}
static void session_warped(int dry) {
    memset(g_ram_arr, 0, sizeof g_ram_arr);
    g_nlog = 0;
    F = 0;
    g_apply = dry;
    g_applied = 0;
    warp_init(NULL, log_cb, dry);
    warp_set_upgrades(WARP_UPG_WARPED);
    game(0xB, 0x15, 0, 0);
    warp_set_story_char(F, 3);
    run_apply(5);
    game(0x10, 0x15, 0, 0);
    run_apply(2);
    game(5, 0x15, 26, 3);
    run_apply(50);
    game(5, 0xF, 26, 3);
    run_apply(5);
    warp_arm(F, 5, 2, WARP_VIA_SCRIPT);
    run_apply(30);
    w16(SA_V_LSTATE, 9);
    w16(SA_V_EXIT_REQ, 0);
    run_apply(2);
    game(4, 4, 5, 2);
    run_apply(3);
}
static void t_warped_lines(void) {
    u32 fr;
    check(warp_command_line("warp: frame 0 upgrades after the first warp\n", &fr) && fr == 0 &&
              !warp_command_line("warp: frame 12173 upgrades applied char 3 (level, 2 writes)\n", &fr) &&
              !warp_command_line("warp: frame 12030 req 2 route via level 33 act 0 (same-level warp: the upgrades need a "
                                 "level load)\n", &fr),
          "warped: the mode's line is a command, the outcome and route lines are not");
    reset(1);
    warp_feed_command("warp: frame 0 upgrades after the first warp\n");
    WarpStatus st;
    warp_status(&st);
    check(st.upgrades == WARP_UPG_WARPED && has("warp: frame 0 upgrades after the first warp"),
          "warped: the fed line sets the mode and logs the same line");
    static char live[4096][200];
    session_warped(0);
    int nl = g_nlog;
    memcpy(live, g_log, sizeof live);
    session_warped(1);
    int same = g_nlog == nl;
    for (int i = 0; same && i < nl; i++) same = !strcmp(live[i], g_log[i]);
    check(same && has("upgrades applied char 3 (level, 2 writes)"), "warped: dry mode makes the live run's lines");
}

/* The follower setting (a test setting): event flag 0x48 written 1 once, at the first level start without a player
 * after the story start (never at the story start itself, never with a player, never in a title demo, never without
 * the setting); the command line feeds it back; dry mode makes the live lines. */
static void follower_session(int dry, int on) {
    memset(g_ram_arr, 0, sizeof g_ram_arr);
    g_nlog = 0;
    F = 0;
    g_apply = dry;
    g_applied = 0;
    warp_init(NULL, log_cb, dry);
    if (on) warp_set_follower(1);
    game(0xB, 0x15, 0, 0);
    warp_set_story_char(F, 0);
    run_apply(5);
    game(0x10, 0x15, 0, 0); /* the story start: mode 0x10, before the save unpack */
    w16(SA_V_LSTATE, 4);
    run_apply(2);
    game(5, 0x15, 26, 3); /* the location chooser */
    run_apply(3);
    w16(SA_V_LSTATE, 4); /* the field's level start, no player yet: the moment */
    run_apply(3);
    w32(SA_V_PLAYER1, 0x8C800000u);
    game(5, 0xF, 26, 3);
    run_apply(5);
    warp_arm(F, 6, 2, WARP_VIA_SCRIPT);
    run_apply(30);
    w16(SA_V_LSTATE, 9);
    w16(SA_V_EXIT_REQ, 0);
    run_apply(2);
    w32(SA_V_PLAYER1, 0);
    game(4, 4, 6, 2); /* the next level start: the flag is still 1, nothing written */
    run_apply(3);
}
static void t_follower(void) {
    follower_session(0, 1);
    unsigned st = frame_of("applied at story start"), fp = frame_of("follower:story_flag_48");
    check(has("warp: frame 0 follower on") && sa_rd8(SA_V_EF_STORY_SONIC) == 1 &&
              count("follower:story_flag_48") == 1 &&
              has("poke: frame 11 w8 8C7998A8 01 old 00 req 0 follower:story_flag_48"),
          "follower: one logged poke of event flag 0x48 at the first level start without a player");
    check(st && fp > st + 2, "follower: none at the story start (the save unpack would undo it)");
    static char live[4096][200];
    int nl = g_nlog;
    memcpy(live, g_log, sizeof live);
    follower_session(1, 1);
    int same = g_nlog == nl;
    for (int i = 0; same && i < nl; i++) same = !strcmp(live[i], g_log[i]);
    check(same && sa_rd8(SA_V_EF_STORY_SONIC) == 1, "follower: dry mode with the logged pokes makes the live lines");
    /* cleared again (a story loaded from a card): written again at the next level start without a player */
    follower_session(0, 1);
    w8(SA_V_EF_STORY_SONIC, 0);
    w32(SA_V_PLAYER1, 0x8C800000u);
    run(3);
    check(count("follower:story_flag_48") == 1, "follower: no write while a player exists");
    w32(SA_V_PLAYER1, 0);
    run(1);
    check(count("follower:story_flag_48") == 2 && sa_rd8(SA_V_EF_STORY_SONIC) == 1,
          "follower: written again at the next level start when cleared");
    /* off (the default, and the play app): nothing */
    follower_session(0, 0);
    check(!has("follower") && sa_rd8(SA_V_EF_STORY_SONIC) == 0, "follower: nothing without the setting");
    follower_session(0, 1);
    warp_set_follower(0);
    w8(SA_V_EF_STORY_SONIC, 0);
    w32(SA_V_PLAYER1, 0);
    w16(SA_V_LSTATE, 4);
    run(3);
    check(has("follower off") && count("follower:story_flag_48") == 1 && sa_rd8(SA_V_EF_STORY_SONIC) == 0,
          "follower: off again, nothing more");
    /* a title demo: nothing */
    reset(0);
    warp_set_follower(1);
    w32(SA_V_DEMO, 1);
    game(4, 4, 5, 2);
    run(3);
    check(sa_rd8(SA_V_EF_STORY_SONIC) == 0 && !has("follower:"), "follower: nothing in a title demo");
    /* the lines and the script */
    u32 fr;
    WarpScript s;
    check(warp_command_line("warp: frame 41 save file open\n", &fr) && fr == 41 &&
              warp_command_line("warp: frame 900 save file closed\n", &fr) && fr == 900,
          "the save file's lines are command lines");
    check(warp_command_line("warp: frame 0 follower on\n", &fr) && fr == 0 &&
              warp_command_line("warp: frame 7 follower off\n", &fr) && fr == 7 &&
              !warp_command_line("poke: frame 11 w8 8C7998A8 01 old 00 req 0 follower:story_flag_48\n", &fr),
          "follower: its lines are commands, its poke is not");
    reset(1);
    warp_feed_command("warp: frame 0 follower on\n");
    WarpStatus ws;
    warp_status(&ws);
    check(ws.follower == 1 && has("warp: frame 0 follower on"),
          "follower: the fed line sets it and logs the same line");
    reset(0);
    check(warp_script_parse(&s, "0:follower 1;100:char 0;5000:follower 0") == 3 && s.cmd[0].kind != s.cmd[1].kind,
          "follower: the script command parses");
    warp_script_run(&s, 0);
    warp_status(&ws);
    check(ws.follower == 1 && has("warp: frame 0 follower on"), "follower: the script command turns it on");
}

/* The tails setting (the play app's "Tails follows Sonic", Off by default there): the game's "no follower now" word
 * written 1 at every level start without a player while Sonic plays (never at the story start, never with a player,
 * never for another character, never in a title demo); nothing at all at the game's behaviour (warp_init's default);
 * switched back, the machine's own 1 out once and a 1 the game wrote kept; never a byte of the event-flag array (the
 * part of RAM the save packer writes to the card); dry mode makes the live lines; the command line and the script. */
static void tails_session(int dry, int follows, int ch, int set) {
    memset(g_ram_arr, 0, sizeof g_ram_arr);
    g_nlog = 0;
    F = 0;
    g_apply = dry;
    g_applied = 0;
    warp_init(NULL, log_cb, dry);
    if (set) warp_set_tails(follows);
    game(0xB, 0x15, 0, 0);
    w16(SA_V_CHAR, (u32)ch);
    run_apply(5);
    game(0x10, 0x15, 0, 0); /* the story start: mode 0x10, level state 4, no player: not a level start */
    w16(SA_V_LSTATE, 4);
    run_apply(3);
    game(5, 0x15, 26, 3);   /* the location chooser */
    run_apply(3);
    w16(SA_V_LSTATE, 4);    /* the field's level start, no player yet: the moment */
    run_apply(3);
    w32(SA_V_PLAYER1, 0x8C800000u);
    game(5, 0xF, 26, 3);
    run_apply(5);
    warp_arm(F, 6, 2, WARP_VIA_SCRIPT);
    run_apply(30);
    w16(SA_V_LSTATE, 9);
    w16(SA_V_EXIT_REQ, 0);
    run_apply(2);
    w32(SA_V_NO_FOLLOWER, 0); /* the follower loader or a stage cleared it on the way */
    w32(SA_V_PLAYER1, 0);
    game(4, 4, 6, 2);       /* the next level start: written again */
    run_apply(3);
    w32(SA_V_PLAYER1, 0x8C800000u);
    game(4, 0xF, 6, 2);
    run_apply(5);
}
static int evflags_clear(void) {
    for (u32 i = 0; i < 512; i++)
        if (sa_rd8(SA_V_EVFLAGS + i)) return 0;
    return 1;
}
static void t_tails(void) {
    /* the game's behaviour: warp_init's default, and the setting given as On */
    tails_session(0, 1, 0, 0);
    check(!has("tails") && !has("8C78C18C") && sa_rd32(SA_V_NO_FOLLOWER) == 0,
          "tails: nothing read or written at the game's behaviour (the default)");
    WarpStatus ws;
    warp_status(&ws);
    check(ws.tails_follows == 1, "tails: the default status is the game's behaviour");
    tails_session(0, 1, 0, 1);
    check(has("warp: frame 0 tails follows on") && !has("8C78C18C") && sa_rd32(SA_V_NO_FOLLOWER) == 0,
          "tails: On logs its line and writes nothing");
    /* Off */
    tails_session(0, 0, 0, 1);
    unsigned st = frame_of("story start"), fp = frame_of("option:tails_home");
    check(has("warp: frame 0 tails follows off") && count("option:tails_home") == 2 &&
              has("poke: frame 12 w32 8C78C18C 00000001 old 00000000 req 0 option:tails_home") &&
              sa_rd32(SA_V_NO_FOLLOWER) == 1,
          "tails: Off writes the word at each level start without a player (the field's, and the next after a clear)");
    check(st && fp > st + 3, "tails: never at the story start (mode 0x10, level state 4, no player)");
    int only = 1;
    for (int i = 0; i < g_nlog; i++) {
        unsigned fr, bits, a, v, o;
        if (sscanf(g_log[i], "poke: frame %u w%u %x %x old %x", &fr, &bits, &a, &v, &o) == 5 &&
            a != SA_V_NO_FOLLOWER && strstr(g_log[i], "option:"))
            only = 0;
    }
    check(only && evflags_clear() && sa_rd8(UPG_ADDR) == 0 && sa_rd8(SA_V_EF_STORY_SONIC) == 0,
          "tails: the save packer's area untouched (no event flag, no upgrade byte; only the word is written)");
    check(SA_V_NO_FOLLOWER + 4 <= SA_V_EVFLAGS || SA_V_NO_FOLLOWER >= SA_V_EVFLAGS + 512,
          "tails: the word lies outside the event-flag array");
    /* dry mode with the logged pokes applied makes the live lines (the shadow check) */
    static char live[4096][200];
    int nl = g_nlog;
    memcpy(live, g_log, sizeof live);
    tails_session(1, 0, 0, 1);
    int same = g_nlog == nl;
    for (int i = 0; same && i < nl; i++) same = !strcmp(live[i], g_log[i]);
    check(same && sa_rd32(SA_V_NO_FOLLOWER) == 1, "tails: dry mode with the logged pokes makes the live lines");
    /* a word the game set itself (Twinkle Park act 0): not written again */
    tails_session(0, 0, 0, 1);
    w32(SA_V_NO_FOLLOWER, 1);
    w32(SA_V_PLAYER1, 0);
    game(4, 4, 7, 0);
    int n0 = count("option:");
    run(3);
    check(count("option:") == n0, "tails: no write while the word reads 1 already");
    /* no write while a player exists */
    w32(SA_V_NO_FOLLOWER, 0);
    w32(SA_V_PLAYER1, 0x8C800000u);
    run(3);
    check(count("option:") == n0 && sa_rd32(SA_V_NO_FOLLOWER) == 0, "tails: no write while a player exists");
    /* another character: nothing */
    tails_session(0, 0, 3, 1);
    check(!has("option:") && sa_rd32(SA_V_NO_FOLLOWER) == 0, "tails: nothing for another character (Knuckles)");
    /* switched back On: our 1 out once at the next level start, then nothing */
    tails_session(0, 0, 0, 1);
    warp_set_tails(1);
    w32(SA_V_PLAYER1, 0);
    game(4, 4, 5, 1);
    run(3);
    check(has("tails follows on") && count("option:tails_follows") == 1 &&
              has("w32 8C78C18C 00000000 old 00000001 req 0 option:tails_follows") && sa_rd32(SA_V_NO_FOLLOWER) == 0,
          "tails: switched back On, the machine's 1 written 0 once at the next level start");
    w32(SA_V_NO_FOLLOWER, 1); /* the game's own 1 later */
    w32(SA_V_PLAYER1, 0x8C800000u);
    game(4, 0xF, 5, 1);
    run(3);
    w32(SA_V_PLAYER1, 0);
    game(4, 4, 3, 0);
    run(3);
    check(count("option:tails_follows") == 1 && sa_rd32(SA_V_NO_FOLLOWER) == 1, "tails: then nothing more");
    /* switched back after the game cleared ours and set its own: the game's 1 is kept */
    tails_session(0, 0, 0, 1);
    w32(SA_V_NO_FOLLOWER, 0);
    run(1);                   /* seen 0: ours is gone */
    w32(SA_V_NO_FOLLOWER, 1); /* Twinkle Park act 0's own set */
    warp_set_tails(1);
    w32(SA_V_PLAYER1, 0);
    game(4, 4, 3, 1);
    run(3);
    check(!has("option:tails_follows") && sa_rd32(SA_V_NO_FOLLOWER) == 1, "tails: a 1 the game wrote is never cleared");
    /* a title demo: nothing */
    reset(0);
    warp_set_tails(0);
    w32(SA_V_DEMO, 1);
    game(4, 4, 5, 2);
    run(3);
    check(sa_rd32(SA_V_NO_FOLLOWER) == 0 && !has("option:"), "tails: nothing in a title demo");
    /* the lines and the script */
    u32 fr;
    WarpScript s;
    check(warp_command_line("warp: frame 0 tails follows off\n", &fr) && fr == 0 &&
              warp_command_line("warp: frame 9 tails follows on\n", &fr) && fr == 9 &&
              !warp_command_line("poke: frame 12 w32 8C78C18C 00000001 old 00000000 req 0 option:tails_home\n", &fr),
          "tails: its lines are commands, its poke is not");
    reset(1);
    warp_feed_command("warp: frame 0 tails follows off\n");
    warp_status(&ws);
    check(ws.tails_follows == 0 && has("warp: frame 0 tails follows off"),
          "tails: the fed line sets it and logs the same line");
    reset(0);
    check(warp_script_parse(&s, "0:tails 0;100:char 0;5000:tails 1") == 3 && s.cmd[0].kind != s.cmd[1].kind &&
              s.cmd[0].kind == s.cmd[2].kind,
          "tails: the script command parses");
    warp_script_run(&s, 0);
    warp_status(&ws);
    check(ws.tails_follows == 0 && has("warp: frame 0 tails follows off"), "tails: the script command turns it off");
}

/* The boss rings setting (the play app's "Reset rings at bosses", On by default there): the ring count written 0 at the
 * first boundary of a boss's level start (level state 4, no player yet, levels 15 to 25), once, and only while it is
 * still the count the player brought; never for a stage, a field or a title demo, never on an act change inside a boss
 * (the player object stays) or for rings the boss gave; nothing at all while off (warp_init's default); dry mode makes
 * the live lines; the command line and the script. */
static void rings_level(int lv, int act, int before) { /* free play with `before` rings, the load, the level start */
    w32(SA_V_PLAYER1, 0x8C800000u);
    w16(SA_V_RINGS, (u32)before);
    run_apply(3);
    w32(SA_V_PLAYER1, 0);
    game(4, 0, lv, act);
    run_apply(2);
    game(4, 1, lv, act);
    run_apply(4);
    game(4, 4, lv, act);
}
static void rings_session(int dry, int on) { /* on: 1 or 0 set, -1 never set */
    memset(g_ram_arr, 0, sizeof g_ram_arr);
    g_nlog = 0;
    F = 0;
    g_apply = dry;
    g_applied = 0;
    warp_init(NULL, log_cb, dry);
    if (on >= 0) warp_set_boss_rings(on);
    game(5, 0xF, 26, 3);
    w32(SA_V_PLAYER1, 0x8C800000u);
    run_apply(5);
}
static int rings_now(void) { return (int)sa_rd16(SA_V_RINGS); }
static void rings_walk(int dry, int on) { /* every level 0 to 42 with 48 rings, then what a boss does itself */
    rings_session(dry, on);
    for (int lv = 0; lv <= 42; lv++) {
        rings_level(lv, 0, 48);
        run_apply(3);
    }
    rings_level(19, 0, 48); /* Perfect Chaos: Super Sonic's 50, given while the player is there */
    run_apply(3);
    w32(SA_V_PLAYER1, 0x8C800000u);
    game(4, 0xF, 19, 0);
    run_apply(4);
    w16(SA_V_RINGS, 50);
    run_apply(4);
}
static void t_boss_rings(void) {
    WarpStatus ws;
    int bad = 0, n = 0;
    char want[96];
    rings_walk(0, -1);
    warp_status(&ws);
    check(!has("option:boss_rings") && !has("boss rings") && ws.boss_rings == 0 && rings_now() == 50,
          "boss rings: the default is the game's behaviour, nothing written or logged");
    rings_session(0, 0);
    for (int lv = 0; lv <= 42; lv++) {
        rings_level(lv, 0, 48);
        run_apply(3);
        bad += rings_now() != 48;
    }
    check(!bad && has("warp: frame 0 boss rings reset off") && !has("option:"), "boss rings: off logs its line, writes nothing");
    /* on: each boss level once, at the first boundary; no other level */
    rings_session(0, 1);
    check(has("warp: frame 0 boss rings reset on"), "boss rings: on logs its line");
    for (int lv = 0; lv <= 42; lv++) {
        const int boss = lv >= 15 && lv <= 25;
        rings_level(lv, 0, 48);
        run_apply(1);
        bad += rings_now() != (boss ? 0 : 48);
        n += boss;
        snprintf(want, sizeof want, "poke: frame %u w16 8C752B24 0000 old 0030 req 0 option:boss_rings", (unsigned)F);
        bad += has(want) != boss;
        run_apply(3);
        bad += count("option:boss_rings") != n;
    }
    check(!bad && n == 11, "boss rings: on, 0 at the first boundary of each of the eleven boss levels, no other level");
    /* rings of the fight, an act change inside the boss (the player object stays), a restart (the game's own 0) */
    rings_session(0, 1);
    rings_level(18, 0, 48);
    run_apply(2);
    w32(SA_V_PLAYER1, 0x8C800000u);
    game(4, 0xF, 18, 0);
    run_apply(3);
    w16(SA_V_RINGS, 7);
    run_apply(3);
    game(4, 4, 18, 1);
    run_apply(4);
    game(4, 0xF, 18, 1);
    run_apply(4);
    check(rings_now() == 7 && count("option:boss_rings") == 1, "boss rings: the fight's rings stay, over an act change too");
    w16(SA_V_RINGS, 0);
    w32(SA_V_PLAYER1, 0);
    game(4, 3, 18, 1);
    run_apply(2);
    game(4, 4, 18, 1);
    run_apply(3);
    check(rings_now() == 0 && count("option:boss_rings") == 1, "boss rings: a restart, nothing to write");
    /* rings the boss gives itself: in the start's own field, and later in the start */
    rings_level(19, 0, 48);
    w16(SA_V_RINGS, 50);
    run_apply(3);
    check(rings_now() == 50 && count("option:boss_rings") == 1, "boss rings: rings given in the load's last field stay");
    rings_level(19, 0, 48);
    run_apply(1);
    w16(SA_V_RINGS, 50);
    run_apply(5);
    check(rings_now() == 50 && count("option:boss_rings") == 2, "boss rings: rings given after the first boundary stay");
    /* no rings: nothing to write; turned on inside a level start: from the next one on; a title demo: nothing */
    rings_session(0, 1);
    rings_level(20, 0, 0);
    run_apply(3);
    check(!has("option:"), "boss rings: no write with no rings");
    rings_session(0, 0);
    rings_level(20, 0, 48);
    run_apply(1);
    warp_set_boss_rings(1);
    run_apply(4);
    check(!has("option:") && rings_now() == 48, "boss rings: turned on inside a level start, nothing in this one");
    rings_level(21, 0, 48);
    run_apply(1);
    check(rings_now() == 0, "boss rings: ... and in the next one yes");
    warp_set_boss_rings(0);
    rings_level(22, 0, 48);
    run_apply(3);
    check(rings_now() == 48 && has("boss rings reset off"), "boss rings: turned off again");
    rings_session(0, 1);
    w32(SA_V_DEMO, 1);
    rings_level(15, 0, 48);
    run_apply(3);
    check(rings_now() == 48 && !has("option:"), "boss rings: nothing in a title demo");
    /* dry mode with the logged pokes applied makes the live lines (the shadow check) */
    static char live[4096][200];
    rings_walk(0, 1);
    int nl = g_nlog;
    memcpy(live, g_log, sizeof live);
    check(count("option:boss_rings") == 12 && rings_now() == 50, "boss rings: the walk's twelve writes, Super Sonic's 50 stay");
    rings_walk(1, 1);
    int same = g_nlog == nl;
    for (int i = 0; same && i < nl; i++) same = !strcmp(live[i], g_log[i]);
    check(same, "boss rings: dry mode with the logged pokes makes the live lines");
    /* the lines and the script */
    u32 fr;
    WarpScript s;
    check(warp_command_line("warp: frame 0 boss rings reset off\n", &fr) && fr == 0 &&
              warp_command_line("warp: frame 9 boss rings reset on\n", &fr) && fr == 9 &&
              !warp_command_line("poke: frame 12 w16 8C752B24 0000 old 0030 req 0 option:boss_rings\n", &fr),
          "boss rings: its lines are commands, its poke is not");
    reset(1);
    warp_feed_command("warp: frame 0 boss rings reset on\n");
    warp_status(&ws);
    check(ws.boss_rings == 1 && has("warp: frame 0 boss rings reset on"), "boss rings: the fed line sets it, same line");
    warp_feed_command("warp: frame 0 boss rings reset off\n");
    warp_status(&ws);
    check(ws.boss_rings == 0, "boss rings: ... and off");
    reset(0);
    check(warp_script_parse(&s, "0:bossrings 1;100:char 0;5000:bossrings 0") == 3 && s.cmd[0].kind == s.cmd[2].kind &&
              s.cmd[0].kind != s.cmd[1].kind,
          "boss rings: the script command parses");
    warp_script_run(&s, 0);
    warp_status(&ws);
    check(ws.boss_rings == 1, "boss rings: the script command turns it on");
}

static void t_lives(void) {
    reset(0);
    story(0);
    warp_set_lives(1);
    w8(SA_V_LIVES, 3);
    game(4, 6, 1, 0);
    run(1);
    check((s8)sa_rd8(SA_V_LIVES) == 4 && has("poke: frame") && has("w8 8C752B20 04 old 03 req 0 lives"), "lives refill");
    w8(SA_V_LIVES, 7);
    run(5);
    check((s8)sa_rd8(SA_V_LIVES) == 7, "lives above 4 untouched");
    warp_set_lives(0);
    w8(SA_V_LIVES, 1);
    run(2);
    check((s8)sa_rd8(SA_V_LIVES) == 1, "refill off");
}

/* the title screen's attract demos (game mode 4/5 with the demo flag) are no story: no warp, no
 * assist write (a GAME OVER or Quit leaves the title running its demos) */
static void t_demo(void) {
    reset(0);
    story(3);
    warp_set_lives(1);
    warp_set_upgrades(1);
    game(0xA, 0x15, 0, 0); /* GAME OVER: back to the title */
    run(10);
    w32(SA_V_DEMO, 1);     /* the Red Mountain demo */
    game(5, 0x15, 33, 0);
    run(3);
    game(4, 0xF, 5, 2);
    w8(SA_V_LIVES, 3);
    int n0 = g_nlog;
    run(5);
    check((s8)sa_rd8(SA_V_LIVES) == 3 && g_nlog == n0, "demo: no lives refill, no line");
    w16(SA_V_LSTATE, 4);   /* a level start without a player: the upgrades' moment, but a demo */
    run(3);
    check(sa_rd8(UPG_ADDR) == 0 && !has("upgrade:"), "demo: no upgrades");
    WarpStatus st;
    warp_status(&st);
    check(st.demo && !st.can_arm, "demo: status demo, can_arm 0");
    w16(SA_V_LSTATE, 0xF);
    check(warp_arm(F, 1, 0, WARP_VIA_SCRIPT) == -WARP_REF_NOT_STORY && has("(not in a story)"), "demo: warp refused");
    /* a warp armed in the story, then the game shows a demo: cancelled, nothing written */
    reset(0);
    story(0);
    w32(SA_V_EVENT, 5);
    warp_arm(F, 1, 0, WARP_VIA_SCRIPT);
    run(10);
    w32(SA_V_DEMO, 1);
    game(4, 0xF, 4, 0);
    run(40);
    check(has("cancelled (attract demo: mode 4 level 4 act 0)") && !has("request level"), "demo: an armed warp is cancelled");
    w32(SA_V_DEMO, 0); /* the title, then a story again */
    game(5, 0xF, 26, 3);
    run(1);
    check(warp_arm(F, 1, 0, WARP_VIA_SCRIPT) > 0, "after the demo: warps again");
}

/* a warp as another character (warp_arm_as, the play app's Character row) when the player quits by themselves before
 * the drive pauses the game (armed in an event, so no free play comes) and the title is already running (game mode
 * 0xB): the warp is committed, the buttons are the player's at the title (WARP_DRIVE_TITLE), the title and its demos
 * do not cancel it, nothing is written over the title's own choice; the player's own story start as the warp's
 * character goes on to the target (requested at its first level start), as another character cancels it; a cancel
 * at the title is honoured */
static void as_quit_to_title(void) {
    reset(0);
    warp_set_upgrades(WARP_UPG_WARPED);
    story_game(0);
    w32(SA_V_EVENT, 5); /* an event: no free play */
    warp_arm_as(F, 3, 2, 5, WARP_VIA_MENU);
    run(10);
    game(0xB, 0x15, 0, 0); /* the title, already running (its 0xA was never seen between two frames) */
    run(10);
    w32(SA_V_DEMO, 1); /* a title demo */
    game(4, 0xF, 4, 0);
    run(20);
    w32(SA_V_DEMO, 0);
    game(0xB, 0x15, 0, 0);
    run(5);
}
static void t_as(void) {
    WarpStatus st;
    reset(0);
    warp_set_upgrades(WARP_UPG_WARPED);
    story_game(0);
    check(warp_arm_as(F, 12, 1, 0, WARP_VIA_MENU) == -WARP_REF_NOT_OFFERED, "as: Hot Shelter 2 never offered to Sonic");
    check(warp_arm_as(F, 3, 2, 4, WARP_VIA_MENU) == -WARP_REF_BAD_CHAR && has(" as 4"), "as: not a character");
    w32(SA_V_EVENT, 5); /* an event: no free play */
    check(warp_arm_as(F, 3, 2, 5, WARP_VIA_MENU) == 3 && has("via menu as 5"), "as: armed, the line ends in as 5");
    check(warp_arm_as(F, 1, 0, 6, WARP_VIA_MENU) == -WARP_REF_BUSY, "as: busy");
    run(2);
    warp_status(&st);
    check(st.state == WARP_ARMED && st.wait == WARP_WAIT_START && st.as == 5 && st.drive == WARP_DRIVE_WAIT &&
              !st.drive_input && has("waiting event"),
          "as: waits (the drive in WAIT, the player's input kept)");
    check(st.warped, "as: the session is warped from the boundary after the arming (the save file closes)");
    run(40);
    check(!has("request level") && !has("press ") && sa_rd16(SA_V_CHAR) == 0,
          "as: no request, press or write in an event");
    game(0xB, 0x15, 0, 0); /* the player quit: the title, already running */
    run(10);
    warp_status(&st);
    check(st.state == WARP_ARMED && st.drive == WARP_DRIVE_TITLE && !st.drive_input && !st.drive_free &&
              has("committed (the game left the story for the title)") &&
              has("at the title (the title runs: no boundary between two frames of its load): the player's buttons "
                  "until a story start as 5") &&
              !warp_busy(),
          "as: a running title: committed, the player's buttons (TITLE)");
    w32(SA_V_DEMO, 1); /* a title demo */
    game(4, 0xF, 4, 0);
    run(20);
    w32(SA_V_DEMO, 0);
    game(0xB, 0x15, 0, 0);
    run(5);
    warp_status(&st);
    check(st.state == WARP_ARMED && st.drive == WARP_DRIVE_TITLE && !has("cancelled") && !has("press ") &&
              sa_rd32(SA_V_GAMEMODE) == 0xB && !has("char_as"),
          "as: not cancelled by the title or its demos, nothing written, the title left to the player");
    w16(SA_V_CHAR, 5); /* Adventure as Amy: the title's own choice (the character and its story index) */
    w8(SA_V_STORY_IDX, 3);
    game(0x10, 0x15, 0, 0);
    run(1);
    warp_status(&st);
    check(has("req 3 story begun (the player's own story start, game mode 10)") && !has("char_as") &&
              st.drive == WARP_DRIVE_START && st.drive_input,
          "as: the player's own story start as Amy: on to the target, nothing written");
    game(0x11, 0x15, 0, 0); /* the recap of the story so far: START, as a player leaves it */
    run(1);
    warp_status(&st);
    check(has("req 3 press START (story start: game mode 10)") && st.pad == 8 && st.drive_input,
          "as: START on the story start's screens (game mode 0x10, then its recap 0x11)");
    run(57);
    warp_status(&st);
    check(st.pad == 0 && count("press START (story start") == 1, "as: ... released");
    run(2);
    warp_status(&st);
    check(st.pad == 8 && has("req 3 press START (story start: game mode 11)"), "as: ... again 60 boundaries later");
    w16(SA_V_CHAR, 5);
    game(5, 0x15, 26, 0);
    run(4);
    w16(SA_V_LSTATE, 4);
    run(1); /* its first level start, no player: the request and Amy's flag (the character played) */
    check(sa_rd8(UPG_ADDR + 2) == 1 && !sa_rd8(UPG_ADDR), "as: the upgrades of the character played");
    check(has("req 3 request level 3 act 2 how start") && sa_rd16(SA_V_NEXT_LEVEL) == 3 && sa_rd16(SA_V_EXIT_REQ) == 3,
          "as: the warp at the story's first level start, as Amy");
    /* the player's own story start as another character: the warp is cancelled, nothing written */
    as_quit_to_title();
    w16(SA_V_CHAR, 0); /* Adventure as Sonic */
    game(0x10, 0x15, 0, 0);
    run(1);
    warp_status(&st);
    check(has("req 1 cancelled (the story started as 0)") && st.state == WARP_IDLE && st.outcome == WARP_OUT_CANCELLED &&
              sa_rd16(SA_V_CHAR) == 0 && !has("char_as"),
          "as: the player's own story start as Sonic cancels it");
    /* (the fast engine: no boundary sees game mode 0x10; the first one after the title is the story's level) */
    as_quit_to_title();
    w16(SA_V_CHAR, 0);
    game(5, 0x15, 26, 0);
    run(1);
    check(has("req 1 cancelled (the story started as 0)"), "as: ... also when the first boundary is the story's level");
    /* a cancel at the title */
    as_quit_to_title();
    warp_cancel(F);
    warp_status(&st);
    check(has("req 1 cancelled by command") && st.state == WARP_IDLE, "as: a cancel at the title is honoured");
}

/* The drive (warp.c): a scripted game for a warp as Amy armed in field free play, the same in live and dry mode
 * (dry: the command fed as its line, the logged pokes applied after each boundary, as a replay does).
 * stage: armed in an action stage (the drive warps to a Chao garden first). */
static int g_dk; /* dry: the next log line to apply */
static void drive_run(int dry, int n) {
    for (int i = 0; i < n; i++) {
        cpu();
        warp_boundary(++F);
        if (!dry) continue;
        for (; g_dk < g_nlog; g_dk++) {
            unsigned fr, bits, a, v, o;
            if (sscanf(g_log[g_dk], "poke: frame %u w%u %x %x old %x", &fr, &bits, &a, &v, &o) == 5)
                warp_apply_logged(a, (int)bits / 8, v, o);
        }
    }
}
static void drive_session(int dry, int stage) {
    reset(dry);
    warp_set_upgrades(WARP_UPG_WARPED);
    story_game(0);
    if (stage) game(4, 0xF, 1, 0);
    run(1);
    char line[200];
    snprintf(line, sizeof line,
             "warp: frame %u req 1 armed level 3 act 2 char 0 at 26,3 mode 5 lstate F event -1 via menu as 5\n",
             (unsigned)F);
    if (!dry) warp_arm_as(F, 3, 2, 5, WARP_VIA_MENU);
    else warp_feed_command(line);
    g_dk = g_nlog;
    if (stage) { /* the route to a field, as any warp's leg */
        drive_run(dry, 31);
        game(5, 0x15, 39, 0);
        drive_run(dry, 5);
        game(5, 0xF, 39, 0);
        w16(SA_V_EXIT_REQ, 0); /* (the game clears the request) */
        drive_run(dry, 2);
    }
    drive_run(dry, 31); /* free play for 30 boundaries: START */
    w16(SA_V_LSTATE, 0x10); /* paused; the menu's cursor on Continue */
    w16(SA_V_PAUSE_SEL, 0);
    drive_run(dry, 35); /* Up at MENU_UP */
    w16(SA_V_PAUSE_SEL, 1);
    drive_run(dry, 20); /* START on Quit at MENU_OK */
    w16(SA_V_LSTATE, 0x14);
    drive_run(dry, 10);
    game(0xA, 0x15, 0, 0); /* the title's first boundary */
    drive_run(dry, 1);
    game(0x10, 0x15, 0, 0);
    drive_run(dry, 1);
    game(5, 0x15, 26, 0);
    drive_run(dry, 4);
    w16(SA_V_LSTATE, 4);
    drive_run(dry, 1);
    game(5, 0x15, 3, 2);
    drive_run(dry, 5);
    game(5, 0xF, 3, 2);
    drive_run(dry, 2);
}

/* The drive ends a story movie of the opening it plays through (warp_set_movie_end, warp.c open_step): the rule's
 * conditions, each by a case that breaks without it. The movie is seen by the scene skip's own test
 * (sceneskip_movie_on: the vsync callback in MOVIE.BIN and two 16-byte signatures of its code), so the check plants
 * bytes whose FNV-1a equals each signature's: made here by meeting in the middle, no byte of the game. */
#define PAUSE_EVERY_CHECK 60 /* warp.c PAUSE_EVERY */
static int sig_cmp(const void *a, const void *b) {
    u32 x = *(const u32 *)a, y = *(const u32 *)b;
    return x < y ? -1 : x > y;
}
static int plant_sig(u32 addr, u32 target) {
    static u32 back[65536][2]; /* the state before byte 14 for each choice of bytes 14 and 15, and that choice */
    const u32 P = 0x01000193u;
    u32 pi = P;
    for (int i = 0; i < 5; i++) pi *= 2 - P * pi; /* P's inverse mod 2^32 */
    for (u32 b = 0; b < 65536; b++) {
        u32 h = (target * pi) ^ (b & 0xFF);
        back[b][0] = (h * pi) ^ (b >> 8);
        back[b][1] = b;
    }
    qsort(back, 65536, sizeof back[0], sig_cmp);
    u8 buf[16];
    for (int i = 0; i < 16; i++) buf[i] = (u8)(0x5A ^ i);
    for (u32 b11 = 0; b11 < 256; b11++) {
        buf[11] = (u8)b11;
        u32 h0 = 0x811C9DC5u;
        for (int i = 0; i < 12; i++) h0 = (h0 ^ buf[i]) * P;
        for (u32 f = 0; f < 65536; f++) {
            u32 h = (((h0 ^ (f & 0xFF)) * P) ^ (f >> 8)) * P;
            int lo = 0, hi = 65535;
            while (lo < hi) {
                int m = (lo + hi) / 2;
                if (back[m][0] < h) lo = m + 1;
                else hi = m;
            }
            if (back[lo][0] != h) continue;
            buf[12] = (u8)f, buf[13] = (u8)(f >> 8), buf[14] = (u8)(back[lo][1] >> 8), buf[15] = (u8)back[lo][1];
            for (int i = 0; i < 16; i++) w8(addr + (u32)i, buf[i]);
            return 1;
        }
    }
    return 0;
}
static int g_sig_ok;
static void movie_plays(void) { /* a story movie on, its player playing (state 1) */
    for (int i = 0; i < 2; i++)
        g_sig_ok += plant_sig(0x8C000000u | g_skip_movie_sig[i].off, g_skip_movie_sig[i].fnv);
    w32(SA_V_VSYNC_CB, SA_MOVIE_LO + 0x100);
    w32(SK_MV_STATE, 1);
}
/* a warp as Amy armed in free play, driven through the pause, Quit and the title to the story begun (OPEN) */
static void movie_open(int movie_end, int file_open) {
    reset(0);
    warp_set_upgrades(WARP_UPG_WARPED);
    if (movie_end) warp_set_movie_end(1);
    if (file_open) warp_set_file_open(1);
    story_game(0);
    warp_arm_as(F, 3, 2, 5, WARP_VIA_MENU);
    run(30);
    w16(SA_V_LSTATE, 0x10);
    w16(SA_V_PAUSE_SEL, 0);
    run(32);
    w16(SA_V_PAUSE_SEL, 1);
    run(20);
    w16(SA_V_LSTATE, 0x14);
    run(10);
    game(0xA, 0x15, 0, 0);
    run(1);
    game(5, 0x15, 26, 0);
    run(4);
}
#define MV_PRESS "press START (the story's movie)"
static void t_drive_movie(void) {
    WarpStatus st;
    g_sig_ok = 0;
    /* the rule on, the file closed: the drive presses START for the movie, and again while it plays */
    movie_open(1, 0);
    check(has("story begun") && has("committed") && !has(MV_PRESS), "movie end: the story begun, no press yet");
    movie_plays();
    check(sceneskip_movie_on() && g_sig_ok == 2, "movie end: the skip's own test sees the movie");
    run(PAUSE_EVERY_CHECK);
    warp_status(&st);
    check(count(MV_PRESS) == 1 && st.drive_input, "movie end: START within a press interval of the movie");
    run(PAUSE_EVERY_CHECK * 4);
    check(count(MV_PRESS) == 5, "movie end: START again every 60 boundaries while it plays");
    {
        int seen8 = 0;
        for (int i = 0; i < PAUSE_EVERY_CHECK; i++) {
            run(1);
            warp_status(&st);
            seen8 |= st.pad == 8;
        }
        check(seen8, "movie end: the press is the drive's pad (START), the player's press path");
    }
    w32(SK_MV_STATE, 4); /* the skip has asked the player to stop: no more presses */
    int n = count(MV_PRESS);
    run(PAUSE_EVERY_CHECK * 3);
    check(count(MV_PRESS) == n, "movie end: no press once the movie's player was asked to stop (state 4)");
    w32(SA_V_VSYNC_CB, 0x8C64162Cu);
    w16(SA_V_LSTATE, 4);
    run(1);
    check(has("req 1 request level 3 act 2 how start"), "movie end: then the request at the first level start");
    /* the rule off (the default, and every recording made without its line): the movie plays out */
    movie_open(0, 0);
    movie_plays();
    run(PAUSE_EVERY_CHECK * 5);
    warp_status(&st);
    check(!has(MV_PRESS) && st.pad == 0 && !has("movie end on"), "movie end: off, no press (the movie plays out)");
    /* the player's save file still open (the play app before the first warp has closed it): no press */
    movie_open(1, 1);
    movie_plays();
    run(PAUSE_EVERY_CHECK * 5);
    warp_status(&st);
    check(!has(MV_PRESS) && st.pad == 0, "movie end: the save file open, no press");
    warp_set_file_open(0);
    run(PAUSE_EVERY_CHECK);
    check(count(MV_PRESS) == 1, "movie end: the file reported closed, then the press");
    /* the buttons given back (OPEN's bound: 2,400 boundaries of the opening with no scene), then a movie: no press */
    movie_open(1, 0);
    int back = 0;
    for (int i = 0; i < 3000 && !back; i++) {
        run(1);
        back = has("buttons back to the player");
    }
    movie_plays();
    run(PAUSE_EVERY_CHECK * 5);
    warp_status(&st);
    check(back && !has(MV_PRESS) && st.pad == 0 && !st.drive_input,
          "movie end: no press once the buttons are the player's again");
    /* before the commit (a movie while the drive waits for free play): no press */
    reset(0);
    warp_set_upgrades(WARP_UPG_WARPED);
    warp_set_movie_end(1);
    story_game(0);
    game(5, 0x15, 26, 3); /* (not free play: the drive waits) */
    warp_arm_as(F, 3, 2, 5, WARP_VIA_MENU);
    movie_plays();
    run(PAUSE_EVERY_CHECK * 5);
    warp_status(&st);
    check(!has(MV_PRESS) && !has("committed") && st.pad == 0, "movie end: before the commit, no press");
    /* no warp at all: nothing */
    reset(0);
    warp_set_movie_end(1);
    story_game(0);
    movie_plays();
    run(PAUSE_EVERY_CHECK * 5);
    warp_status(&st);
    check(!has(MV_PRESS) && st.pad == 0 && !st.drive_input, "movie end: no warp, no press");
}

static void t_drive(void) {
    static char live[4096][200];
    WarpStatus st;
    /* the steps, one by one */
    reset(0);
    warp_set_upgrades(WARP_UPG_WARPED);
    story_game(0);
    check(warp_arm_as(F, 3, 2, 5, WARP_VIA_MENU) > 0, "drive: armed in free play");
    run(29);
    warp_status(&st);
    check(!has("press ") && st.drive == WARP_DRIVE_WAIT && !st.drive_input, "drive: free play for 30 boundaries first");
    run(1);
    warp_status(&st);
    check(has("press START (pause)") && st.drive == WARP_DRIVE_PAUSE && st.drive_input && st.pad == 8,
          "drive: then START, the player's input replaced");
    run(1);
    warp_status(&st);
    check(st.pad == 8 && count("press START (pause)") == 1, "drive: START held two fields, one line");
    run(1);
    warp_status(&st);
    check(st.pad == 0 && st.drive_input, "drive: then released");
    warp_cancel(F);
    warp_status(&st);
    check(has("cancel ignored (in flight)") && st.state == WARP_ARMED, "drive: no cancel once the game is paused");
    run(60);
    check(count("press START (pause)") == 2, "drive: START again while the game has not paused");
    w16(SA_V_LSTATE, 0x10);
    w16(SA_V_PAUSE_SEL, 0);
    run(32);
    warp_status(&st);
    check(st.drive == WARP_DRIVE_MENU && has("press UP (pause menu: Quit)") && st.pad == 0x10,
          "drive: Up in the pause menu");
    w16(SA_V_PAUSE_SEL, 1);
    run(1);
    warp_status(&st);
    check(st.pad == 0, "drive: Up stops once the cursor moved");
    run(19);
    warp_status(&st);
    check(st.drive == WARP_DRIVE_QUIT && has("press START (Quit)") && st.pad == 8, "drive: START on Quit");
    w16(SA_V_LSTATE, 0x14);
    run(10);
    check(sa_rd16(SA_V_CHAR) == 0 && sa_rd32(SA_V_GAMEMODE) == 5, "drive: nothing written before the title");
    game(0xA, 0x15, 0, 0);
    run(1);
    warp_status(&st);
    check(sa_rd16(SA_V_CHAR) == 5 && sa_rd32(SA_V_GAMEMODE) == 0x10 && sa_rd8(SA_V_STORY_IDX) == 3 &&
              has("story start as 5 from the title (character 0)") && has("w8 8C78B39D 03 old 00 req 1 story_index") &&
              !has("last_story") && has("committed (the game took the Quit)") &&
              has("w32 8C7608B0 00000010 old 0000000A req 1 story_start") && st.drive == WARP_DRIVE_START,
          "drive: the title's first boundary: the character and game mode 0x10");
    game(5, 0x15, 26, 0); /* (no boundary at game mode 0x10) */
    run(4);
    warp_status(&st);
    check(count("char_as") == 1 && st.drive == WARP_DRIVE_START && st.drive_input && !has("request level"),
          "drive: the story start runs, no second write");
    w32(SA_V_VSYNC_CB, SA_MOVIE_LO + 0x100); /* its opening movie (Knuckles'): it plays, no press */
    run(30);
    warp_status(&st);
    check(!has("press START (skip") && !has("press START (story") && st.pad == 0 && !has("request level") &&
              st.drive_input,
          "drive: a story's opening movie plays out (a level mode: no press)");
    w32(SA_V_VSYNC_CB, 0x8C64162Cu);
    w16(SA_V_LSTATE, 4);
    run(1);
    warp_status(&st);
    check(has("req 1 request level 3 act 2 how start") && st.state == WARP_REQUESTED && sa_rd8(UPG_ADDR + 2) == 1,
          "drive: the request at the story's first level start, with Amy's upgrades");
    game(5, 0x15, 3, 2);
    run(5);
    game(5, 0xF, 3, 2);
    run(2);
    check(has("req 1 arrived level 3 act 2 char 5"), "drive: arrived as Amy");
    /* the title's write set: the story index and the last-story word where they differ */
    reset(0);
    story_game(0);
    w8(SA_V_STORY_IDX, 6);
    w32(SA_V_LAST_STORY, 1);
    warp_arm_as(F, 3, 2, 7, WARP_VIA_SCRIPT);
    game(0xA, 0x15, 0, 0); /* the player quit by themselves */
    run(1);
    check(has("w8 8C78B39D 04 old 06 req 1 story_index") && has("w32 8C1BFF5C 00000000 old 00000001 req 1 last_story") &&
              sa_rd16(SA_V_CHAR) == 7 && sa_rd32(SA_V_GAMEMODE) == 0x10,
          "drive: the title's write set for Big (index 4, not the last story)");
    /* the title's load inside a frame (a blocking load across the boundary: a write there would be lost): no write
     * until a boundary between two game frames */
    reset(0);
    story_game(0);
    warp_arm_as(F, 3, 2, 5, WARP_VIA_MENU);
    g_inside = 1;
    game(0xA, 0x15, 0, 0);
    run(3);
    check(!has("story_start") && !has("char_as") && count("waiting (the title loads: the game is inside a frame)") == 1 &&
              sa_rd32(SA_V_GAMEMODE) == 0xA,
          "drive: no write while the title loads inside a frame");
    g_inside = 0;
    run(1);
    check(has("story start as 5 from the title") && sa_rd32(SA_V_GAMEMODE) == 0x10, "drive: then between two frames");
    /* ... and when the title runs before such a boundary (0xB): TITLE; a later 0xA (a title demo's end) is the
     * player's: nothing written there; the player's choice of Trial (game mode 9) cancels the waiting warp */
    reset(0);
    story_game(0);
    warp_arm_as(F, 3, 2, 5, WARP_VIA_MENU);
    g_inside = 1;
    game(0xA, 0x15, 0, 0);
    run(3);
    g_inside = 0;
    game(0xB, 0x15, 0, 0);
    run(3);
    warp_status(&st);
    check(st.drive == WARP_DRIVE_TITLE && !st.drive_input && !has("story_start"), "drive: the title ran first: TITLE");
    w32(SA_V_DEMO, 1);
    game(5, 0xF, 1, 0);
    run(30);
    w32(SA_V_DEMO, 0);
    game(0xA, 0x15, 0, 0);
    run(3);
    warp_status(&st);
    check(!has("story_start") && !has("char_as") && sa_rd32(SA_V_GAMEMODE) == 0xA && st.drive == WARP_DRIVE_TITLE &&
              !st.drive_input && st.state == WARP_ARMED && !has("cancelled"),
          "drive: at the title after a title demo: nothing written, the player's buttons, still waiting");
    game(9, 0xF, 1, 0); /* Trial (game mode 9) */
    run(1);
    warp_status(&st);
    check(has("req 1 cancelled (the player chose Trial at the title)") && st.state == WARP_IDLE &&
              st.outcome == WARP_OUT_CANCELLED && !has("story_start"),
          "drive: the player's Trial at the title cancels the waiting warp");
    w16(SA_V_CHAR, 5); /* ... so a story start as Amy after the Trial is the player's own, not the warp's */
    w8(SA_V_STORY_IDX, 3);
    game(0x10, 0x15, 0, 0);
    run(1);
    check(!has("story begun") && !has("press "), "drive: ... and a story start after it is not taken");
    /* the title's SetLevelAndAct(0, 0): the level and act into the previous ones, then 0,0 (a quit that left the
     * level's numbers, from the Past: the first level load compares the previous level with 34) */
    reset(0);
    story_game(0);
    warp_arm_as(F, 3, 2, 5, WARP_VIA_MENU);
    game(0xA, 0x15, 34, 2);
    w16(SA_V_PREV_LEVEL, 33);
    w16(SA_V_PREV_ACT, 0);
    run(1);
    check(has("w16 8C7492F6 0022 old 0021 req 1 prev_level") && has("w16 8C7492F8 0002 old 0000 req 1 prev_act") &&
              has("w16 8C7492FA 0000 old 0022 req 1 level") && has("w16 8C7492FC 0000 old 0002 req 1 act") &&
              sa_rd16(SA_V_LEVEL) == 0 && sa_rd16(SA_V_ACT) == 0 && sa_rd32(SA_V_GAMEMODE) == 0x10,
          "drive: the title's SetLevelAndAct(0, 0) with the story start");
    reset(0); /* the usual case: the quit's teardown left 0,0 (its own SetLevelAndAct): the previous level only */
    story_game(0);
    warp_arm_as(F, 3, 2, 5, WARP_VIA_MENU);
    game(0xA, 0x15, 0, 0);
    w16(SA_V_PREV_LEVEL, 26);
    w16(SA_V_PREV_ACT, 3);
    run(1);
    check(has("w16 8C7492F6 0000 old 001A req 1 prev_level") && has("w16 8C7492F8 0000 old 0003 req 1 prev_act") &&
              !has("req 1 level") && !has("req 1 act") && sa_rd16(SA_V_PREV_LEVEL) == 0,
          "drive: ... after the quit's own 0,0: the previous level and act become 0,0 as the title leaves them");
    /* the render wait counts as between two frames only when the main loop called the frame wait (its second caller
     * runs after the main loop has ended) */
    reset(0);
    story_game(0);
    warp_arm_as(F, 3, 2, 5, WARP_VIA_MENU);
    game(0xA, 0x15, 0, 0);
    w32(0x8CFFFF00u + 8u, SA_PC_RENDER_WAIT_RET);
    w32(0x8CFFFF00u + SA_RENDER_WAIT_FW_PR, 0x8C053AE8u); /* the frame wait's second caller */
    warp_set_cpu(SA_PC_RENDER_WAIT_LO, 0x8C641FA0u, 0x8CFFFF00u);
    warp_boundary(++F);
    check(!has("story_start") && has("waiting (the title loads: the game is inside a frame)"),
          "drive: the render wait under the frame wait's second caller: no write");
    w32(0x8CFFFF00u + SA_RENDER_WAIT_FW_PR, SA_PC_FRAME_WAIT_RET); /* under the main loop */
    warp_set_cpu(SA_PC_RENDER_WAIT_LO, 0x8C641FA0u, 0x8CFFFF00u);
    warp_boundary(++F);
    check(has("story start as 5 from the title"), "drive: the render wait under the main loop: the write");
    /* the frame wait's spin under its second caller (after the main loop has ended: a soft reset in 0xA) is not
     * between two frames either */
    reset(0);
    story_game(0);
    warp_arm_as(F, 3, 2, 5, WARP_VIA_MENU);
    game(0xA, 0x15, 0, 0);
    warp_set_cpu(SA_PC_FRAME_WAIT_LO, 0x8C053AE8u, 0x8CFFFF00u);
    warp_boundary(++F);
    check(!has("story_start") && !has("char_as") && has("waiting (the title loads: the game is inside a frame)"),
          "drive: the frame wait's spin under its second caller: no write");
    run(1);
    check(has("story start as 5 from the title"), "drive: ... under the main loop: the write");
    /* a soft reset (A+B+X+Y+START) while the warp waits: the game goes to the title by itself, its latch set until the
     * title runs; a story start written there would be thrown back by the same reset. No write: the title with the
     * player's buttons, and his own story start as the warp's character goes on */
    reset(0);
    story_game(0);
    warp_arm_as(F, 3, 1, 7, WARP_VIA_MENU);
    w32(SA_V_EVENT, 1); /* an event: the drive waits */
    run(5);
    w8(SA_V_RESET_LATCH, 1);
    game(0xA, 0x15, 0, 0);
    run(1);
    warp_status(&st);
    check(!has("story_start") && !has("char_as") && sa_rd32(SA_V_GAMEMODE) == 0xA && st.state == WARP_ARMED &&
              st.drive == WARP_DRIVE_TITLE && !st.drive_input &&
              has("at the title (a soft reset is under way: the game goes to the title by itself)"),
          "reset: no story start written while the soft reset is under way: TITLE");
    run(3);
    w8(SA_V_RESET_LATCH, 0); /* the title runs */
    game(0xB, 0x15, 0, 0);
    run(5);
    check(!has("story_start") && !has("cancelled"), "reset: ... nothing written at the title either");
    w16(SA_V_CHAR, 7);
    w8(SA_V_STORY_IDX, 4);
    game(0x10, 0x15, 0, 0);
    run(1);
    check(has("story begun (the player's own story start, game mode 10)"), "reset: then the player's own Adventure as Big");
    /* which story runs is the title's write set, not the character alone: the last story (Sonic, story index 6, the
     * last-story word 1) is not Sonic's story; a warp as Sonic waiting at the title is cancelled by it */
    reset(0);
    story_game(7);
    warp_arm_as(F, 3, 1, 0, WARP_VIA_MENU);
    game(0xB, 0x15, 0, 0); /* the title, already running */
    run(5);
    warp_status(&st);
    check(st.drive == WARP_DRIVE_TITLE, "last story: a warp as Sonic waits at the title");
    w16(SA_V_CHAR, 0);
    w8(SA_V_STORY_IDX, 6);
    w32(SA_V_LAST_STORY, 1);
    game(0x10, 0x15, 0, 0);
    run(1);
    warp_status(&st);
    check(has("req 1 cancelled (the story started as 0 but is not that character's story: story index 6, last story 1)") &&
              st.state == WARP_IDLE && st.outcome == WARP_OUT_CANCELLED && !has("story begun") && !has("press "),
          "last story: the last story chosen cancels a warp as Sonic");
    game(5, 0x15, 0, 0);
    run(30);
    w16(SA_V_LSTATE, 4);
    run(1);
    check(!has("request level"), "last story: ... and no request at its level start");
    reset(0); /* ... the same when the first boundary is already the last story's level (fast engine) */
    story_game(7);
    warp_arm_as(F, 3, 1, 0, WARP_VIA_MENU);
    game(0xB, 0x15, 0, 0);
    run(5);
    w16(SA_V_CHAR, 0);
    w8(SA_V_STORY_IDX, 6);
    w32(SA_V_LAST_STORY, 1);
    game(5, 0x15, 0, 0);
    run(1);
    check(has("req 1 cancelled (the story started as 0 but is not that character's story"),
          "last story: ... also at its level as the first boundary");
    reset(0); /* Sonic's own story (index 0, not the last story) goes on */
    story_game(7);
    w8(SA_V_STORY_IDX, 4);
    warp_arm_as(F, 3, 1, 0, WARP_VIA_MENU);
    game(0xB, 0x15, 0, 0);
    run(5);
    w16(SA_V_CHAR, 0);
    w8(SA_V_STORY_IDX, 0);
    game(0x10, 0x15, 0, 0);
    run(1);
    check(has("req 1 story begun (the player's own story start, game mode 10)") && !has("cancelled"),
          "last story: Sonic's own story as Sonic goes on");
    /* a request that never arrives after the story start: the status says the character changed (the Menu then
     * says "you are now X, in X's story") */
    reset(0);
    story_game(0);
    warp_arm_as(F, 3, 1, 7, WARP_VIA_MENU);
    game(0xA, 0x15, 0, 0);
    run(1);
    w16(SA_V_CHAR, 7);
    game(5, 0x15, 33, 2);
    run(2);
    w16(SA_V_LSTATE, 4);
    run(1);
    check(has("req 1 request level 3 act 1 how start"), "failed after the story start: requested");
    w16(SA_V_LSTATE, 0xF); /* the request taken (the fade), but the game goes on elsewhere: never arrives */
    run(1);
    w16(SA_V_LSTATE, 9);
    w16(SA_V_EXIT_REQ, 0);
    run(2);
    game(5, 0xF, 26, 0);
    run(4850);
    warp_status(&st);
    check(has("req 1 failed (the game took the player elsewhere)") && st.state == WARP_IDLE && st.outcome == WARP_OUT_FAILED &&
              st.failed_taken == 7 && st.drive_failed == 0,
          "failed after the story start: the status names the character the player now is");
    /* The owner's case (2026-12-03): the story start written at the title, and the next boundary is already the recap
     * (game mode 0x11: on the console the story start's 0x10 lasted less than one field) */
    reset(0);
    story_game(0);
    warp_arm_as(F, 3, 1, 7, WARP_VIA_MENU);
    run(30);
    w16(SA_V_LSTATE, 0x10);
    w16(SA_V_PAUSE_SEL, 0);
    run(31);
    w16(SA_V_PAUSE_SEL, 1);
    run(21);
    w16(SA_V_LSTATE, 0x14);
    run(5);
    game(0xA, 0x15, 0, 0);
    run(1);
    check(has("story start as 7 from the title") && has("w8 8C78B39D 04 old 00 req 1 story_index"),
          "recap first: the story start as Big written at the title");
    game(0x11, 0x15, 0, 0); /* the recap, no boundary at 0x10 */
    run(1);
    warp_status(&st);
    check(has("req 1 story begun (the story start taken, game mode 11)") && st.drive == WARP_DRIVE_START &&
              st.drive_input && st.pad == 8 && has("req 1 press START (story start: game mode 11)"),
          "recap first: the story begun at game mode 0x11, START at once");
    run(57);
    warp_status(&st);
    check(st.pad == 0 && count("press START (story start") == 1, "recap first: ... released");
    run(3);
    warp_status(&st);
    check(st.pad == 8 && count("press START (story start") == 2, "recap first: ... again 60 boundaries later");
    run(300);
    check(!has("buttons back") && !has("failed (") && !has("cancelled"), "recap first: no give-up while it presses");
    w16(SA_V_CHAR, 7);
    game(5, 0x15, 33, 2); /* the recap ended: Big's story where the card holds it */
    run(4);
    w16(SA_V_LSTATE, 4);
    run(1);
    check(has("req 1 request level 3 act 1 how start") && sa_rd16(SA_V_NEXT_LEVEL) == 3,
          "recap first: then the request at the story's first level start, as Big");
    game(5, 0x15, 3, 1);
    run(5);
    game(5, 0xF, 3, 1);
    run(2);
    check(has("req 1 arrived level 3 act 1 char 7"), "recap first: arrived as Big");
    /* ... the same when the title ran first and the player started Big's story himself: the recap first */
    reset(0);
    story_game(0);
    warp_arm_as(F, 3, 1, 7, WARP_VIA_MENU);
    game(0xB, 0x15, 0, 0); /* the title, already running */
    run(5);
    warp_status(&st);
    check(st.drive == WARP_DRIVE_TITLE, "recap first (title): at the title with the player's buttons");
    w16(SA_V_CHAR, 7); /* the player's Adventure as Big */
    w8(SA_V_STORY_IDX, 4);
    game(0x11, 0x15, 0, 0);
    run(1);
    warp_status(&st);
    check(has("req 1 story begun (the player's own story start, game mode 11)") && st.pad == 8 && st.drive_input &&
              has("req 1 press START (story start: game mode 11)") && !has("char_as"),
          "recap first (title): the player's own story start at 0x11: START, nothing written");
    game(5, 0x15, 33, 2);
    run(4);
    w16(SA_V_LSTATE, 4);
    run(1);
    check(has("req 1 request level 3 act 1 how start"), "recap first (title): then the request");
    /* ... and a recap that never ends: by OPEN_MAX the buttons go back, the warp waits; then the story's level start */
    reset(0);
    story_game(0);
    warp_arm_as(F, 3, 1, 7, WARP_VIA_MENU);
    game(0xA, 0x15, 0, 0);
    run(1);
    game(0x11, 0x15, 0, 0);
    run(2350);
    warp_status(&st);
    check(st.drive_input && !has("buttons back") && count("press START (story start: game mode 11)") > 30,
          "recap first: a recap that does not end: still pressing at 2,350 boundaries");
    run(60);
    warp_status(&st);
    check(st.state == WARP_ARMED && st.drive_free && !st.drive_input && st.pad == 0 && !has("failed (") &&
              has("buttons back to the player (2400 boundaries before the story's first level, game mode 11)"),
          "recap first: by 2,400 the buttons go back (game mode 11), the warp waits");
    int presses = count("press START (story start");
    run(200);
    check(count("press START (story start") == presses, "recap first: no press after the buttons went back");
    w16(SA_V_CHAR, 7);
    game(5, 0x15, 33, 2);
    run(2);
    w16(SA_V_LSTATE, 4);
    run(1);
    check(has("req 1 request level 3 act 1 how start"), "recap first: then the story's level start: the request");
    /* a title that comes back instead of a story start (the game sends the story start back): TITLE, no second
     * write (the game would send it back again), the player's own story start goes on */
    reset(0);
    story_game(0);
    warp_arm_as(F, 3, 2, 5, WARP_VIA_MENU);
    game(0xA, 0x15, 0, 0); /* the player quit by themselves */
    run(1);
    game(0xB, 0x15, 0, 0);
    run(3);
    game(0xA, 0x15, 0, 0);
    run(1);
    warp_status(&st);
    check(has("story start as 5 from the title") &&
              has("at the title (the game sent the story start back to the title)") && st.state == WARP_ARMED &&
              st.drive == WARP_DRIVE_TITLE && !st.drive_input && count("story_start") == 1 && !has("failed"),
          "drive: one story start asked for, the title came back: the player's buttons, no second write");
    w16(SA_V_CHAR, 5);
    game(5, 0x15, 26, 0);
    run(2);
    w16(SA_V_LSTATE, 4);
    run(1);
    check(has("story begun (the player's own story start, game mode 5)") && has("req 1 request level 3 act 2 how start"),
          "drive: then the player's own story start as Amy: the request");
    /* the quit reaches a title already running (game mode 0xB, no boundary at 0xA): the player's buttons at once */
    reset(0);
    story_game(0);
    warp_arm_as(F, 3, 2, 5, WARP_VIA_MENU);
    run(30);
    w16(SA_V_LSTATE, 0x10);
    w16(SA_V_PAUSE_SEL, 0);
    run(31);
    w16(SA_V_PAUSE_SEL, 1);
    run(25);
    warp_status(&st);
    check(st.drive == WARP_DRIVE_QUIT && has("press START (Quit)"), "drive: quitting");
    w16(SA_V_LSTATE, 0x14);
    run(5);
    game(0xB, 0x15, 0, 0);
    run(1100);
    warp_status(&st);
    check(st.drive == WARP_DRIVE_TITLE && !st.drive_input && !has("failed") && st.state == WARP_ARMED,
          "drive: at the title (0xB): the player's buttons, the warp waits for his story start");
    /* a pause menu that stays up after START on Quit: the menu again, at most DRIVE_TRIES times, then given up with
     * the player where he was */
    reset(0);
    story_game(0);
    warp_arm_as(F, 3, 2, 5, WARP_VIA_MENU);
    run(30);
    w16(SA_V_LSTATE, 0x10);
    w16(SA_V_PAUSE_SEL, 0);
    run(31);
    w16(SA_V_PAUSE_SEL, 1);
    run(700);
    warp_status(&st);
    check(count("press START (Quit)") == 5 && has("failed (the game did not take the Quit)") && st.state == WARP_IDLE &&
              st.drive_failed == WARP_DRIVE_QUIT && !st.drive_input && !has("committed"),
          "drive: a Quit the game does not take: four more tries, then given up before the commit");
    /* the Quit led back into play (never taken): back to the wait, as who he was */
    reset(0);
    story_game(0);
    warp_arm_as(F, 3, 2, 5, WARP_VIA_MENU);
    run(30);
    w16(SA_V_LSTATE, 0x10);
    w16(SA_V_PAUSE_SEL, 0);
    run(31);
    w16(SA_V_PAUSE_SEL, 1);
    run(21);
    w16(SA_V_LSTATE, 0xF);
    run(30);
    warp_status(&st);
    check(st.drive == WARP_DRIVE_WAIT && !has("committed") && !st.drive_input,
          "drive: play resumed after the Quit: back to the wait, the player's input");
    run(30);
    warp_status(&st);
    check(st.drive == WARP_DRIVE_PAUSE && count("press START (pause)") == 2, "drive: ... and the pause again");
    /* after START on Quit, a level state that is not the Quit (a death, a restart chosen instead, a load): no commit;
     * the drive's bound then gives up with the player where he was */
    reset(0);
    story_game(0);
    warp_arm_as(F, 3, 2, 5, WARP_VIA_MENU);
    run(30);
    w16(SA_V_LSTATE, 0x10);
    w16(SA_V_PAUSE_SEL, 0);
    run(31);
    w16(SA_V_PAUSE_SEL, 1);
    run(21);
    w16(SA_V_LSTATE, 6); /* a death */
    run(10);
    w16(SA_V_LSTATE, 7); /* a restart */
    run(10);
    w16(SA_V_LSTATE, 0x15); /* a load */
    run(10);
    check(!has("committed") && sa_rd16(SA_V_CHAR) == 0, "drive: a death, a restart or a load after the Quit: no commit");
    run(1200);
    warp_status(&st);
    check(has("failed (the game did not take the Quit)") && !has("committed") && st.state == WARP_IDLE &&
              st.drive_failed == WARP_DRIVE_QUIT,
          "drive: ... and by QUIT_MAX given up before the commit, the player where he was");
    /* a missed level state 0x14 (shorter than a field): the game out of the level modes commits */
    reset(0);
    story_game(0);
    warp_arm_as(F, 3, 2, 5, WARP_VIA_MENU);
    run(30);
    w16(SA_V_LSTATE, 0x10);
    w16(SA_V_PAUSE_SEL, 0);
    run(31);
    w16(SA_V_PAUSE_SEL, 1);
    run(21);
    w16(SA_V_LSTATE, 0x15); /* the level's teardown, 0x14 never seen */
    run(3);
    check(!has("committed"), "drive: no 0x14 seen: no commit in the level");
    game(0xA, 0x15, 0, 0);
    run(1);
    check(has("committed (the game left the story for the title)") && has("story start as 5 from the title"),
          "drive: ... the title commits and starts the story");
    /* the drive's route leg to a Chao garden keeps its phase in the status (WAIT with routing) */
    reset(0);
    story_game(0);
    game(4, 0xF, 1, 0); /* an action stage */
    run(1);
    warp_arm_as(F, 3, 2, 5, WARP_VIA_MENU);
    run(31);
    warp_status(&st);
    check(st.state == WARP_REQUESTED && st.routing && st.drive == WARP_DRIVE_WAIT && !st.drive_input && st.as == 5,
          "drive: the route leg to a garden: the status says WAIT with routing");
    /* paused, then out of a level mode before the quit (not seen in the game): the menu's bound gives the input back
     * (MENU_MAX, 600 boundaries in the phase) */
    reset(0);
    story_game(0);
    warp_arm_as(F, 3, 2, 5, WARP_VIA_MENU);
    run(30);
    w16(SA_V_LSTATE, 0x10);
    run(2);
    warp_status(&st);
    check(st.drive == WARP_DRIVE_MENU && st.drive_input, "drive: in the pause menu");
    game(9, 0x15, 0, 0);
    run(550);
    warp_status(&st);
    check(st.drive == WARP_DRIVE_MENU && st.drive_input && !has("failed"), "drive: out of a level mode, still waiting");
    run(60);
    warp_status(&st);
    check(has("failed (the game left the level while pausing)") && st.state == WARP_IDLE && !st.drive_input &&
              st.drive_failed == WARP_DRIVE_MENU && !strcmp(warp_badge(), "WARP FAILED"),
          "drive: out of a level mode in the pause, the time-out ends the drive's input by 600");
    /* a cancel while it waits for free play */
    reset(0);
    story_game(0);
    warp_arm_as(F, 3, 2, 5, WARP_VIA_MENU);
    run(10);
    warp_cancel(F);
    run(40);
    warp_status(&st);
    check(has("cancelled by command") && !has("press ") && st.state == WARP_IDLE, "drive: cancelled before the pause");
    /* a stage: a warp to a Chao garden first */
    drive_session(0, 1);
    check(has("route via level 39 act 0 (a Chao garden: the quit to the title starts there)") && has("how free") &&
              has("route-arrived level 39 act 0") && has("press START (Quit)") && has("how start") &&
              has("arrived level 3 act 2 char 5"),
          "drive: from a stage through a Chao garden, to the target as Amy");
    /* live against dry (the shadow check's premise), in a field and from a stage */
    for (int stage = 0; stage < 2; stage++) {
        drive_session(0, stage);
        int nl = g_nlog;
        for (int i = 0; i < nl; i++) snprintf(live[i], sizeof live[i], "%s", g_log[i]);
        drive_session(1, stage);
        int same = g_nlog == nl;
        for (int i = 0; same && i < nl; i++) same = !strcmp(live[i], g_log[i]);
        check(same && nl > 15,
              stage ? "drive: dry makes the live lines (from a stage)" : "drive: dry makes the live lines");
    }
}

/* Every phase in which the drive holds the player's input ends by its bound (drive_bound), whatever the game does
 * meanwhile; each case below held the input for ever without the bound (a "freeze" on the console: a still screen with
 * the drive's line on the bottom screen and no button answering). Helpers: armed as Amy in Station Square free play,
 * then to the phase. */
static void bound_to_pause(void) {
    reset(0);
    story_game(0);
    warp_arm_as(F, 3, 2, 5, WARP_VIA_MENU);
    run(30); /* PAUSE: START pressed */
}
static void bound_to_quit(void) {
    bound_to_pause();
    w16(SA_V_LSTATE, 0x10);
    w16(SA_V_PAUSE_SEL, 0);
    run(31);
    w16(SA_V_PAUSE_SEL, 1);
    run(21); /* START on Quit */
    w16(SA_V_LSTATE, 0x14);
}
static void bound_to_start(void) {
    bound_to_quit();
    run(5);
    game(0xA, 0x15, 0, 0);
    run(1); /* the title's first boundary: character and game mode 0x10 written */
}
/* 1 when the drive has given up in phase ph with the reason why, the buttons back, the status saying so */
static int bound_failed(int ph, const char *why) {
    WarpStatus st;
    warp_status(&st);
    char b[160];
    snprintf(b, sizeof b, "failed (%s)", why);
    return has(b) && count("failed (") == 1 && st.state == WARP_IDLE && !st.drive_input && st.pad == 0 &&
           st.drive == WARP_DRIVE_NONE && st.drive_failed == ph && st.outcome == WARP_OUT_FAILED;
}
static int bound_holding(int ph) {
    WarpStatus st;
    warp_status(&st);
    return !has("failed (") && st.state == WARP_ARMED && st.drive_input && st.drive == ph;
}
static void t_drive_bounds(void) {
    /* PAUSE: the game neither pauses nor leaves free play, and a title demo's flag hides it from the drive's own
     * counts: PAUSE_MAX */
    bound_to_pause();
    w32(SA_V_DEMO, 1);
    run(560);
    check(bound_holding(WARP_DRIVE_PAUSE), "bound PAUSE: still pressing at 560 boundaries");
    run(50);
    check(bound_failed(WARP_DRIVE_PAUSE, "the game did not pause"), "bound PAUSE: given up by 600, buttons back");
    /* PAUSE and WAIT in turn: the game leaves free play at every START (control off), comes back, the drive presses
     * again: at most DRIVE_ROUNDS returns */
    bound_to_pause();
    int rounds = 0;
    for (int i = 0; i < 8 && !has("failed ("); i++) {
        w8(SA_V_CTRL, 0); /* the START took control away */
        run(1);
        w8(SA_V_CTRL, 1);
        run(31); /* free play again: PAUSE again */
        rounds++;
    }
    check(bound_failed(WARP_DRIVE_PAUSE, "the game did not stay paused") && rounds == 5,
          "bound PAUSE-WAIT rounds: given up at the fifth return, buttons back");
    /* MENU: paused with a title demo's flag set: MENU_MAX */
    bound_to_pause();
    w16(SA_V_LSTATE, 0x10);
    run(2);
    w32(SA_V_DEMO, 1);
    run(560);
    check(bound_holding(WARP_DRIVE_MENU), "bound MENU: still in the menu at 560 boundaries");
    run(50);
    check(bound_failed(WARP_DRIVE_MENU, "the pause menu did not answer"), "bound MENU: given up by 600, buttons back");
    /* QUIT: a long save (a Chao garden's 383 boundaries) is within the bound and the story starts */
    bound_to_quit();
    run(383);
    game(0xA, 0x15, 0, 0);
    run(1);
    {
        WarpStatus st;
        warp_status(&st);
        check(!has("failed (") && has("press START (Quit)") && !has("waiting load") &&
                  has("story start as 5 from the title") && st.drive == WARP_DRIVE_START,
              "bound QUIT: a 383-boundary save, then the story start");
    }
    /* after the commit no bound ends the warp: a bound gives the buttons back only (a screen the machine does not know
     * waits for them), and the warp goes on when the game gets there. QUIT: NOW SAVING never ends (a memory-card
     * message during the save) */
    bound_to_quit();
    run(1150);
    check(bound_holding(WARP_DRIVE_QUIT) && has("committed (the game took the Quit)"),
          "bound QUIT: committed, still holding at 1,150 boundaries");
    run(60);
    {
        WarpStatus st;
        warp_status(&st);
        check(st.state == WARP_ARMED && st.drive == WARP_DRIVE_QUIT && !st.drive_input && st.drive_free &&
                  st.pad == 0 && !has("failed (") && !warp_busy() &&
                  has("buttons back to the player (1200 boundaries on the way to the title, game mode 5): the warp "
                      "goes on"),
              "bound QUIT: after the commit, by 1,200 only the buttons go back; the warp waits");
    }
    run(3000);
    game(0xA, 0x15, 0, 0); /* the player answered the message: the title */
    run(1);
    {
        WarpStatus st;
        warp_status(&st);
        check(has("story start as 5 from the title") && st.drive == WARP_DRIVE_START && st.drive_input &&
                  !st.drive_free,
              "bound QUIT: then the title: the story start, the hold again");
    }
    /* START: the story start written, the game sends it back to the title: TITLE (no bound, the player's buttons) */
    bound_to_start();
    game(0xB, 0x15, 0, 0);
    run(2000);
    {
        WarpStatus st;
        warp_status(&st);
        check(st.state == WARP_ARMED && st.drive == WARP_DRIVE_TITLE && !st.drive_input && !has("failed ("),
              "bound START: the title came back: the player's buttons, the warp waits for his story start");
    }
    /* the story's opening (OPEN): a long opening movie (Knuckles' 973 boundaries) is within the bound */
    bound_to_start();
    game(0x10, 0x15, 0, 0);
    run(1);
    game(5, 0x15, 26, 0);
    w32(SA_V_VSYNC_CB, SA_MOVIE_LO + 0x100);
    run(1000);
    w32(SA_V_VSYNC_CB, 0x8C64162Cu);
    w16(SA_V_LSTATE, 4);
    run(1);
    check(!has("failed (") && !has("buttons back") && has("request level 3 act 2 how start"),
          "bound opening: a 1,000-boundary movie, then the request");
    /* the story's opening: the game never reaches its first level start nor free play (level state 9, no hang
     * state): OPEN_MAX gives the buttons back, the warp waits; then its level start: the request */
    bound_to_start();
    game(0x10, 0x15, 0, 0);
    run(1);
    game(5, 9, 26, 0);
    run(2350);
    check(bound_holding(WARP_DRIVE_START), "bound opening: still holding at 2,350 boundaries");
    run(60);
    {
        WarpStatus st;
        warp_status(&st);
        check(st.state == WARP_ARMED && st.drive_free && !st.drive_input && !has("failed (") &&
                  has("buttons back to the player (2400 boundaries before the story's first level, game mode 5)"),
              "bound opening: by 2,400 the buttons go back, the warp waits");
    }
    w16(SA_V_LSTATE, 4);
    run(1);
    check(has("request level 3 act 2 how start"), "bound opening: then its first level start: the request");
    /* the story's opening: a story resumed from a played card begins with a long scene (an event set, 3,000
     * boundaries): not counted, then the request */
    bound_to_start();
    game(0x10, 0x15, 0, 0);
    run(1);
    game(5, 9, 26, 0);
    run(100);
    w32(SA_V_EVENT, 0x2Au);
    run(3000);
    check(bound_holding(WARP_DRIVE_START), "bound opening: a 3,000-boundary scene is not counted");
    w32(SA_V_EVENT, 0xFFFFFFFFu);
    w16(SA_V_LSTATE, 4);
    run(1);
    check(!has("failed (") && has("request level 3 act 2 how start"),
          "bound opening: after a 3,000-boundary scene, the request");
    /* the story's opening: a scene that never ends: OPEN_ALL_MAX in all gives the buttons back */
    bound_to_start();
    game(0x10, 0x15, 0, 0);
    run(1);
    game(5, 9, 26, 0);
    w32(SA_V_EVENT, 0x2Au);
    run(17950);
    check(bound_holding(WARP_DRIVE_START), "bound opening: still holding at 17,950 boundaries in a scene");
    run(60);
    {
        WarpStatus st;
        warp_status(&st);
        check(st.state == WARP_ARMED && st.drive_free && !has("failed ("),
              "bound opening: a scene that never ends: by 18,000 the buttons go back, the warp waits");
    }
    /* a failure before the commit: then a warp can be armed again */
    bound_to_pause();
    w32(SA_V_DEMO, 1);
    run(610);
    w32(SA_V_DEMO, 0);
    {
        WarpStatus st;
        warp_status(&st);
        check(st.can_arm && !strcmp(warp_badge(), "WARP FAILED"), "bound: then a warp can be armed again");
    }
    /* the next warp clears drive_failed */
    warp_arm(F, 1, 0, WARP_VIA_SCRIPT);
    {
        WarpStatus st;
        warp_status(&st);
        check(st.drive_failed == 0 && st.state == WARP_ARMED, "bound: drive_failed cleared by the next warp");
    }
}

/* dry mode on a replayed state reproduces the live lines (the shadow check's premise) */
static void t_dry(void) {
    static char live[4096][200];
    reset(0);
    story(3);
    warp_set_lives(1);
    warp_arm(F, 5, 2, WARP_VIA_SCRIPT);
    run(30);
    int nl = g_nlog;
    memcpy(live, g_log, sizeof live);
    /* the replay: the same commands, the logged pokes applied after each dry boundary */
    memset(g_ram_arr, 0, sizeof g_ram_arr);
    g_nlog = 0;
    F = 0;
    warp_init(NULL, log_cb, 1);
    game(0xB, 0x15, 0, 0);
    warp_set_story_char(F, 3);
    int k = 0;
    for (int phase = 0; phase < 5; phase++) {
        int n = phase == 0 ? 5 : phase == 1 ? 2 : phase == 2 ? 50 : phase == 3 ? 5 : 30;
        if (phase == 1) game(0x10, 0x15, 0, 0);
        if (phase == 2) game(5, 0x15, 26, 3);
        if (phase == 3) game(5, 0xF, 26, 3);
        if (phase == 4) { warp_set_lives(1); warp_arm(F, 5, 2, WARP_VIA_SCRIPT); }
        for (int i = 0; i < n; i++) {
            warp_boundary(++F);
            for (; k < g_nlog; k++) { /* apply this boundary's pokes as a replay would */
                unsigned fr, bits, a, v, o;
                if (sscanf(g_log[k], "poke: frame %u w%u %x %x old %x", &fr, &bits, &a, &v, &o) == 5)
                    warp_apply_logged(a, (int)bits / 8, v, o);
            }
        }
    }
    int same = g_nlog == nl;
    for (int i = 0; same && i < nl; i++) same = !strcmp(live[i], g_log[i]);
    check(same && nl > 5, "dry mode makes the live run's lines");
}

/* The door writes (warp_doors.h): a warp of character ch from the field area 26,3 (the game's previous level and act
 * there: prevlv,prevact) to lv,act; the load seen as the game makes it (level state 0x11 at the old level, then the
 * new level at its start with the previous ones copied), then the arrival. */
static void door_warp(int ch, int lv, int act, int via, u32 entrance, int *ls11_pokes) {
    reset(0);
    story(ch);
    warp_set_extras(1);
    w16(SA_V_PREV_LEVEL, 33);
    w16(SA_V_PREV_ACT, 2);
    w16(SA_V_ENTRANCE, entrance);
    warp_arm(F, lv, act, via);
    run(30);
    int p0 = count("poke:");
    w16(SA_V_LSTATE, 0x11);
    w16(SA_V_EXIT_REQ, 0);
    run(1); /* began, still the old level */
    if (ls11_pokes) *ls11_pokes = count("poke:") - p0;
    w16(SA_V_PREV_LEVEL, 26); /* the load: current to previous, then next to current */
    w16(SA_V_PREV_ACT, 3);
    game(lv >= 26 && lv <= 34 ? 5 : 4, 4, (u32)lv, (u32)act);
    run(2);
    game(lv >= 26 && lv <= 34 ? 5 : 4, 0xF, (u32)lv, (u32)act);
    run(5);
}

static void t_doors(void) {
    int ls11 = -1;
    door_warp(3, 5, 2, WARP_VIA_SCRIPT, 0, &ls11);
    check(ls11 == 0, "doors: nothing written at the old level's load boundary");
    check(has("w16 8C7492F6 0021 old 001A req 2 prev_level") && has("w16 8C7492F8 0001 old 0003 req 2 prev_act") &&
              sa_rd16(SA_V_PREV_LEVEL) == 33 && sa_rd16(SA_V_PREV_ACT) == 1,
          "doors: Knuckles' Red Mountain 3: Mystic Ruins 2");
    check(has("arrived level 5 act 2") && !has(" entrance"), "doors: arrived, no entrance write for a door record");
    run(600);
    check(count("prev_level") == 1 && count("prev_act") == 1, "doors: written once");
    door_warp(3, 4, 2, WARP_VIA_SCRIPT, 0, NULL);
    check(sa_rd16(SA_V_PREV_LEVEL) == 26 && sa_rd16(SA_V_PREV_ACT) == 0 && count("prev_level") == 0 &&
              has("w16 8C7492F8 0000 old 0003 req 2 prev_act"),
          "doors: Knuckles' Speed Highway: Station Square 1 (only the act differs)");
    door_warp(0, 4, 0, WARP_VIA_SCRIPT, 0, NULL);
    check(sa_rd16(SA_V_PREV_LEVEL) == 26 && sa_rd16(SA_V_PREV_ACT) == 3 && !has("prev_"),
          "doors: Sonic's Speed Highway: Station Square 4, already there: no line");
    door_warp(3, 6, 2, WARP_VIA_SCRIPT, 0, NULL);
    check(sa_rd16(SA_V_PREV_LEVEL) == 29 && sa_rd16(SA_V_PREV_ACT) == 5,
          "doors: Knuckles' Sky Deck: Egg Carrier out 6");
    door_warp(2, 6, 0, WARP_VIA_SCRIPT, 0, NULL);
    check(sa_rd16(SA_V_PREV_LEVEL) == 29 && sa_rd16(SA_V_PREV_ACT) == 1, "doors: Tails' Sky Deck: Egg Carrier out 2");
    door_warp(0, 3, 1, WARP_VIA_SCRIPT, 2, NULL);
    check(sa_rd16(SA_V_PREV_LEVEL) == 26 && sa_rd16(SA_V_PREV_ACT) == 5 && sa_rd16(SA_V_ENTRANCE) == 2 &&
              !has(" entrance"),
          "doors: Sonic's Twinkle Park 2: Station Square 6, the entrance left alone");
    door_warp(5, 0, 0, WARP_VIA_SCRIPT, 2, NULL);
    check(sa_rd16(SA_V_PREV_LEVEL) == 26 && sa_rd16(SA_V_PREV_ACT) == 5 &&
              has("w16 8C749306 0000 old 0002 req 2 entrance") && sa_rd16(SA_V_ENTRANCE) == 0,
          "doors: Amy's Hedgehog Hammer (no record): Station Square 6 and entrance 0");
    door_warp(0, 12, 0, WARP_VIA_SCRIPT, 1, NULL);
    check(sa_rd16(SA_V_PREV_LEVEL) == 29 && sa_rd16(SA_V_PREV_ACT) == 4 && sa_rd16(SA_V_ENTRANCE) == 0,
          "doors: Sonic's Hot Shelter (no record): Egg Carrier out 5 and entrance 0");
    door_warp(0, 12, 0, WARP_VIA_SCRIPT, 0, NULL);
    check(has("prev_level") && !has(" entrance"), "doors: entrance already 0: no line");
    door_warp(3, 16, 0, WARP_VIA_SCRIPT, 0, NULL);
    check(has("arrived level 16") && !has("prev_"), "doors: a boss: nothing");
    door_warp(0, 36, 0, WARP_VIA_SCRIPT, 0, NULL);
    check(has("arrived level 36") && !has("prev_"), "doors: Sky Chase: nothing");
    door_warp(0, 33, 0, WARP_VIA_SCRIPT, 0, NULL);
    check(has("arrived level 33") && !has("poke: frame 31 w16 8C7492F6") && !has("prev_") && !has(" entrance"),
          "doors: a field, entrance 0 already: nothing");
    door_warp(3, 5, 2, WARP_VIA_BOT, 3, NULL);
    check(has("arrived level 5 act 2") && !has("prev_") && !has(" entrance"), "doors: the bot's warps: nothing");
    door_warp(5, 10, 0, WARP_VIA_MENU, 0, NULL);
    check(sa_rd16(SA_V_PREV_LEVEL) == 33 && sa_rd16(SA_V_PREV_ACT) == 3, "doors: a menu warp: Amy's Final Egg, Mystic "
                                                                        "Ruins 4");
    /* a direct act step inside the stage afterwards (a script's warpd: the menu routes it): a new request, the values
     * already right: no line */
    game(4, 0xF, 10, 0);
    run(5);
    warp_set_extras(1);
    warp_arm(F, 10, 1, WARP_VIA_SCRIPT | WARP_VIA_DIRECT);
    run(30);
    w16(SA_V_EXIT_REQ, 0);
    w16(SA_V_ACT, 1);
    run(3);
    check(has("arrived level 10 act 1") && count("prev_level") == 1, "doors: a direct act step: no line");
    /* a routed same-level warp (Ice Cap 2 to 3): the field leg writes nothing of the door, the stage leg does */
    reset(0);
    story(0);
    game(4, 0xF, 8, 1);
    w16(SA_V_PREV_LEVEL, 26);
    run(5);
    warp_arm(F, 8, 2, WARP_VIA_SCRIPT);
    run(30);
    w16(SA_V_LSTATE, 9);
    w16(SA_V_EXIT_REQ, 0);
    run(3);
    w16(SA_V_PREV_LEVEL, 8);
    w16(SA_V_PREV_ACT, 1);
    game(5, 0xF, 26, 0);
    run(1);
    check(has("route-arrived level 26 act 0") && !has("prev_"), "doors: the route's field leg: nothing");
    run(30);
    w16(SA_V_LSTATE, 0x11);
    w16(SA_V_EXIT_REQ, 0);
    run(1);
    w16(SA_V_PREV_LEVEL, 26);
    w16(SA_V_PREV_ACT, 0);
    game(4, 0xF, 8, 2);
    run(1);
    check(sa_rd16(SA_V_PREV_LEVEL) == 33 && sa_rd16(SA_V_PREV_ACT) == 1 && has("arrived level 8 act 2"),
          "doors: then Ice Cap 3: Mystic Ruins 2");
}

/* The entrance of a field request: written with the request (only when it differs), withdrawn with it */
static void t_entrance(void) {
    reset(0);
    story(6);
    w16(SA_V_ENTRANCE, 1);
    warp_arm(F, 33, 0, WARP_VIA_SCRIPT);
    run(30);
    check(has("w16 8C749306 0000 old 0001 req 2 entrance") && sa_rd16(SA_V_ENTRANCE) == 0,
          "entrance: a field request writes entrance 0");
    run(600);
    check(has("rejected") && has("withdraw:entrance") && sa_rd16(SA_V_ENTRANCE) == 1, "entrance: withdrawn with the "
                                                                                       "request");
    reset(0);
    story(6);
    warp_arm(F, 33, 0, WARP_VIA_SCRIPT);
    run(30);
    check(has("request level 33") && !has(" entrance"), "entrance: already 0: no line");
    reset(0);
    story(6);
    w16(SA_V_ENTRANCE, 1);
    warp_arm(F, 5, 1, WARP_VIA_SCRIPT);
    run(30);
    check(has("request level 5") && !has(" entrance"), "entrance: a stage request: none");
    reset(0);
    story(6);
    w16(SA_V_ENTRANCE, 1);
    warp_arm(F, 26, 1, WARP_VIA_SCRIPT); /* same field, not probed from area 4: through Mystic Ruins 1 */
    run(30);
    check(has("route via level 33 act 0") && has("w16 8C749306 0000 old 0001 req 2 entrance"),
          "entrance: the route's field leg");
    w16(SA_V_LSTATE, 9);
    w16(SA_V_EXIT_REQ, 0);
    run(3);
    w16(SA_V_ENTRANCE, 2); /* the game's own value on the way */
    game(5, 0xF, 33, 0);
    run(31);
    check(count("req 2 entrance") == 2 && sa_rd16(SA_V_ENTRANCE) == 0, "entrance: and the target's leg");
    /* no warp armed: a stage and a field with a non-zero entrance and the previous level elsewhere: no write */
    for (int c = 0; c < 6; c++) {
        static const int chars[6] = {0, 2, 3, 5, 6, 7};
        reset(0); /* a story the player started (no story character set through the machine) */
        w16(SA_V_CHAR, (u32)chars[c]);
        game(0xB, 0x15, 0, 0);
        run(5);
        game(0x10, 0x15, 0, 0);
        run(2);
        game(5, 0xF, 26, 3);
        run(50);
        w16(SA_V_ENTRANCE, 1);
        w16(SA_V_PREV_LEVEL, 9);
        w16(SA_V_PREV_ACT, 2);
        game(4, 0xF, 5, 1);
        run(600);
        game(5, 0xF, 33, 0);
        run(600);
        game(4, 0xF, 3, 1);
        run(600);
        if (has("poke:") || sa_rd16(SA_V_ENTRANCE) != 1 || sa_rd16(SA_V_PREV_LEVEL) != 9 ||
            sa_rd16(SA_V_PREV_ACT) != 2) {
            for (int i = 0; i < g_nlog; i++)
                if (strstr(g_log[i], "poke:")) printf("     %s\n", g_log[i]);
            check(0, "entrance: no warp armed: nothing written");
            return;
        }
    }
    check(1, "entrance: no warp armed, six characters, stages and a field: no poke line, nothing written");
}

/* every stage the menu offers to any character (story and extras) whose Quit returns to the story has a door */
static void t_door_table(void) {
    static const int chars[6] = {0, 2, 3, 5, 6, 7};
    int ok = 1, norec = 0, n = 0;
    g_warp_extras = 1;
    for (int c = 0; c < 6; c++)
        for (int cat = 0; cat < WT_EXTRA; cat++) {
            int k = 0;
            const WarpTarget *t = warp_targets(chars[c], cat, &k);
            for (int i = 0; i < k; i++) {
                if (!warp_quit_level(t[i].level)) continue;
                int f = -1, a = -1, d = warp_door(chars[c], t[i].level, &f, &a);
                n++;
                if (d == WARP_DOOR_NONE || !warp_field_level(f) || a < 0 || a > 5) {
                    ok = 0;
                    printf("     no door: char %d level %d act %d\n", chars[c], t[i].level, t[i].act);
                }
                if (d == WARP_DOOR_NORECORD) {
                    norec++;
                    if (!((chars[c] == 0 && t[i].level == 12) || (chars[c] == 5 && t[i].level == 0))) {
                        ok = 0;
                        printf("     no record: char %d level %d\n", chars[c], t[i].level);
                    }
                }
            }
        }
    g_warp_extras = 0;
    check(ok && n > 50 && norec >= 2, "door table: every offered stage has a door; no record only Sonic's Hot "
                                      "Shelter, Amy's Hedgehog Hammer");
    check(warp_door(0, 15, NULL, NULL) == WARP_DOOR_NONE && warp_door(0, 26, NULL, NULL) == WARP_DOOR_NONE &&
              warp_door(2, 5, NULL, NULL) == WARP_DOOR_NORECORD,
          "door table: no row for a boss or a field; another character's stage has no record");
}

/* dry mode makes the door lines of the live run */
static void t_doors_dry(void) {
    static char live[4096][200];
    door_warp(3, 5, 2, WARP_VIA_SCRIPT, 0, NULL);
    int nl = g_nlog;
    memcpy(live, g_log, sizeof live);
    reset(1);
    game(0xB, 0x15, 0, 0);
    warp_set_story_char(F, 3);
    int k = 0;
    for (int phase = 0; phase < 8; phase++) {
        static const int len[8] = {5, 2, 50, 5, 30, 1, 2, 5};
        if (phase == 1) game(0x10, 0x15, 0, 0);
        if (phase == 2) game(5, 0x15, 26, 3);
        if (phase == 3) game(5, 0xF, 26, 3);
        if (phase == 4) {
            warp_set_extras(1);
            w16(SA_V_PREV_LEVEL, 33);
            w16(SA_V_PREV_ACT, 2);
            warp_arm(F, 5, 2, WARP_VIA_SCRIPT);
        }
        if (phase == 5) {
            w16(SA_V_LSTATE, 0x11);
            w16(SA_V_EXIT_REQ, 0);
        }
        if (phase == 6) {
            w16(SA_V_PREV_LEVEL, 26);
            w16(SA_V_PREV_ACT, 3);
            game(4, 4, 5, 2);
        }
        if (phase == 7) game(4, 0xF, 5, 2);
        for (int i = 0; i < len[phase]; i++) {
            warp_boundary(++F);
            for (; k < g_nlog; k++) {
                unsigned fr, bits, a, v, o;
                if (sscanf(g_log[k], "poke: frame %u w%u %x %x old %x", &fr, &bits, &a, &v, &o) == 5)
                    warp_apply_logged(a, (int)bits / 8, v, o);
            }
        }
    }
    int same = g_nlog == nl;
    for (int i = 0; same && i < nl; i++) same = !strcmp(live[i], g_log[i]);
    check(same && count("prev_level") == 1, "doors: dry mode makes the live run's lines");
}

static void t_lines(void) {
    u32 fr;
    const char *cmds[] = {"warp: frame 1100 req 1 char 3 chosen (applied at the story start)\n",
                          "warp: frame 5 req 1 char 9 refused (not a character)\n",
                          "warp: frame 41250 req 3 armed level 5 act 2 char 3 at 26,1 mode 5 lstate F event -1 via menu\n",
                          "warp: frame 54000 req 8 refused level 5 act 2 via script direct (busy: a warp is in flight)\n",
                          "warp: frame 53000 req 7 cancelled by command\n", "warp: frame 53001 req 7 cancel ignored (in flight)\n",
                          "warp: frame 0 lives refill on\n", "warp: frame 7 extras off\n", "warp: frame 7 upgrades on\n",
                          "warp: frame 9 end session\n", "warp: frame 0 bot mode on\n"};
    const char *outs[] = {"warp: frame 1295 req 1 char 3 applied at story start (was 0)\n",
                          "warp: frame 41281 req 3 request level 5 act 2 how free\n",
                          "warp: frame 41522 req 3 arrived level 5 act 2 char 3 mode 4 after 241\n",
                          "warp: frame 2 req 3 cancelled (left the story: mode A)\n",
                          "warp: frame 2 upgrades applied char 3 (start, 2 writes)\n","warp: frame 2 story start (character 0)\n"};
    int ok = 1;
    for (size_t i = 0; i < sizeof cmds / sizeof cmds[0]; i++) ok &= warp_command_line(cmds[i], &fr);
    for (size_t i = 0; i < sizeof outs / sizeof outs[0]; i++) ok &= !warp_command_line(outs[i], &fr);
    check(ok, "command lines told from outcome lines");
    WarpScript s;
    check(warp_script_parse(&s, "1100:char 3;12000:warp 5,2; 16000:warpd 7,1;20000:menu 16,0;24000:cancel;1:lives 0;"
                                "2:btn 8,6;30000:end") == 8 && s.cmd[0].frame == 1 && s.cmd[7].frame == 30000,
          "script parsed and ordered");
    check(warp_script_parse(&s, "100:warp 5") < 0 && warp_script_parse(&s, "x:char 3") < 0, "bad scripts refused");
    RepLog r;
    replog_init(&r);
    replog_line(&r, "hash: frame 3000 CEF98D62 A103AF92 E2CF0E4A\n");
    replog_line(&r, "poke: frame 1295 w16 8C749308 0003 old 0000 req 1 char\n");
    replog_line(&r, "poke: frame 12030 w16 8C749302 0005 old 00"); /* cut by closing the emulator */
    replog_line(&r, "warp: frame 12270 req 2 arrived level 5 act 2 char 3 mode 4 after 240\n");
    replog_line(&r, "warp: frame 12270 req 2 request level 5 act 2 how free\n");
    replog_finish(&r);
    check(r.nhash == 1 && r.npoke == 1 && r.narr == 1, "replay log: complete lines only");
    check(!r.have_trifar && !r.trifar, "replay log: without the far triangles' line they are off");
    replog_free(&r);
    /* the sphere query's far triangles (core/natives/trifar_guest.h): the log's first line decides; a run in the other
     * state counts other instructions, so its checkpoints compare without the CPU's hash, and only without that */
    replog_init(&r);
    replog_line(&r, "fast: trifar: 12 candidate triangles run, 30 stepped over\n");
    replog_line(&r, "fast: trifar on\n");
    replog_line(&r, "fast: trifar off\n");
    replog_line(&r, "hash: frame 3000 CEF98D62 A103AF92 E2CF0E4A\n");
    replog_finish(&r);
    check(r.have_trifar && r.trifar == 1, "replay log: the far triangles' first line");
    u32 n = 0;
    const RepHash *h = replog_hashes(&r, 3000, &n);
    check(n == 1 && replog_hash_ok(h, 0xCEF98D62u, 0xA103AF92u, 0xE2CF0E4Au, 0) && !replog_hash_ok(h, 1, 0xA103AF92u, 0xE2CF0E4Au, 0),
          "a checkpoint compares the CPU, main RAM and sound RAM");
    check(n == 1 && replog_hash_ok(h, 1, 0xA103AF92u, 0xE2CF0E4Au, 1) && !replog_hash_ok(h, 0xCEF98D62u, 1, 0xE2CF0E4Au, 1) &&
          !replog_hash_ok(h, 0xCEF98D62u, 0xA103AF92u, 1, 1), "in the other state it leaves out the CPU alone");
    check(n == 1 && replog_hash_ok(h, 1, 1, 0xE2CF0E4Au, 2) && !replog_hash_ok(h, 0xCEF98D62u, 0xA103AF92u, 1, 2),
          "and main RAM too where the work of a step that is not drawn is in the other state");
    check(!r.have_hidden && !r.hidden, "replay log: without its line that work is not left out");
    check(!r.have_unseen && !r.unseen, "replay log: without its line a model outside the picture is drawn whole");
    replog_free(&r);
    /* the game's Sound Output at the start (core/hw/dc_hw.h): the first line alone, whole, and stereo without it */
    replog_init(&r);
    replog_line(&r, "sound: driver stuck? frame 12: 9.0 ARM7 instructions a sample\n");
    replog_line(&r, "sound: output mon"); /* cut by closing the emulator */
    replog_line(&r, "sound: frame 700 output mono kept in settings.txt took 40.0 ms\n");
    check(!r.have_sound && !r.sound, "replay log: without the sound output's line it is stereo");
    replog_line(&r, "sound: output mono\r\n");
    replog_line(&r, "sound: output stereo\n");
    check(r.have_sound && r.sound == 1, "replay log: the sound output's first line");
    replog_free(&r);
    /* the work of a step that is not drawn (core/natives/hidden.h): its first line decides, on its own */
    replog_init(&r);
    replog_line(&r, "fast: hidden: 12 pieces left out, 3 refused by a check\n");
    replog_line(&r, "fast: trifar off\n");
    replog_line(&r, "fast: hidden on\n");
    replog_line(&r, "fast: hidden off\n");
    replog_finish(&r);
    check(r.have_hidden && r.hidden == 1 && r.have_trifar && !r.trifar, "replay log: that work's first line");
    check(!r.have_unseen, "replay log: that work's line says nothing of the models outside the picture");
    check(!r.have_tails_once && !r.tails_once, "replay log: without its line Tails is not drawn once");
    check(!r.have_busword && !r.busword, "replay log: without its line the controller bus's list is read the old way");
    replog_free(&r);
    /* the placed objects that are too far away (core/natives/objfar.h): the same */
    for (int on = 0; on < 2; on++) {
        replog_init(&r);
        check(!r.have_objfar && !r.objfar, "replay log: without its line every placed object is asked for");
        replog_line(&r, "sys: objfar 1 config -1 replay -\n");
        replog_line(&r, "fast: objfar: 9 placed objects passed over, 1 asked for in full\n");
        replog_line(&r, on ? "fast: objfar on\n" : "fast: objfar off\n");
        replog_line(&r, "fast: objfar on\n");
        replog_finish(&r);
        check(r.have_objfar && r.objfar == on && !r.have_hidden, "replay log: the far objects, their first line");
        replog_free(&r);
    }
    /* a model outside the picture left at once (core/natives/unseen.h): its first line decides, on its own */
    replog_init(&r);
    replog_line(&r, "fast: unseen: 1200 models left at once\n");
    replog_line(&r, "fast: unseen o"); /* cut by closing the emulator */
    check(!r.have_unseen, "replay log: neither the count nor a cut line is the state of the models outside the picture");
    replog_line(&r, "fast: unseen on\r\n");
    replog_line(&r, "fast: unseen off\n");
    replog_finish(&r);
    check(r.have_unseen && r.unseen == 1 && !r.have_hidden && !r.have_trifar, "replay log: the models outside the picture, first line");
    replog_free(&r);
    /* Tails drawn once (core/natives/tailsonce.h): the same */
    for (int on = 0; on < 2; on++) {
        replog_init(&r);
        replog_line(&r, "sys: tails_once 1 config -1 replay -\n");
        replog_line(&r, "fast: tails once: 9 models left out, 1 drawn again\n");
        replog_line(&r, on ? "fast: tails once on\n" : "fast: tails once off\n");
        replog_line(&r, "fast: tails once on\n");
        replog_finish(&r);
        check(r.have_tails_once && r.tails_once == on && !r.have_hidden, "replay log: Tails drawn once, its first line");
        replog_free(&r);
    }
    /* a sheet of water as one thing (core/natives/water.h): the first line's number, its parts; other lines that begin so are none */
    replog_init(&r);
    check(!r.have_water && !r.water, "replay log: without its line a sheet of water is made as every piece");
    replog_line(&r, "sys: water 15 config -1 replay -1 (a sheet of water as one thing)\n");
    replog_line(&r, "water: key 15, flights 11380\n");
    replog_line(&r, "fast: water 7\n");
    replog_line(&r, "fast: water 15\n");
    replog_finish(&r);
    check(r.have_water && r.water == 7 && !r.have_hidden, "replay log: the sheet of water, its first line");
    replog_free(&r);
    for (int rec = -1; rec < 16; rec++)
        check(replog_water_state(-1, 0, rec, 15) == 15 && replog_water_state(-1, 1, rec, 15) == (rec > 0 ? rec : 0) &&
              replog_water_state(3, 0, rec, 15) == 3 && replog_water_state(3, 1, rec, 0) == 3 && replog_water_state(0, 1, rec, 15) == 0,
              "the sheet of water: the key decides, else a replay's recording, else the program");
    /* the controller bus's list (core/hw/dc_hw.h g_busword): its first line decides, in a log of either engine */
    for (int on = 0; on < 2; on++) {
        replog_init(&r);
        replog_line(&r, "sys: busword 1 config -1 replay -\n");
        replog_line(&r, on ? "maple: busword on\n" : "maple: busword off\n");
        replog_line(&r, on ? "maple: busword off\n" : "maple: busword on\n");
        replog_finish(&r);
        check(r.have_busword && r.busword == on && !r.have_trifar, "replay log: the bus's list's first line");
        replog_free(&r);
    }
}

/* Which state the sphere query's far triangles are in (replog.h; the work of a step that is not drawn has the same
 * rule). With them a load can end a field sooner, so an old
 * recording replayed with them on lost its inputs' places: a replay takes the recording's state unless a key names one.
 * The 3DS's half cannot be built here: its two lines are looked for in the source. */
static int src_has(const char *path, const char *line) {
    FILE *f = fopen(path, "rb");
    if (!f) { printf("%s: not found (run from the checkout's root)\n", path); return 0; }
    char b[512];
    int n = 0;
    while (fgets(b, sizeof b, f)) n += strstr(b, line) != NULL;
    fclose(f);
    return n;
}
static void t_replay_state(void) {
    for (int dflt = 0; dflt < 2; dflt++) {
        check(replog_trifar_state(-1, 0, -1, dflt) == dflt && !replog_trifar_no_cpu(dflt, 0, -1),
              "far triangles: a run that is no replay has the build's default");
        check(replog_trifar_state(-1, 1, -1, dflt) == 0, "far triangles: off for a recording from before the rule");
        check(replog_trifar_state(-1, 1, 0, dflt) == 0 && replog_trifar_state(-1, 1, 1, dflt) == 1,
              "far triangles: a replay runs in its recording's state");
        int named = 1, cpu = 1;
        for (int key = 0; key < 2; key++)
            for (int rec = -1; rec < 2; rec++) {
                named &= replog_trifar_state(key, 1, rec, dflt) == key && replog_trifar_state(key, 0, rec, dflt) == key;
                cpu &= replog_trifar_no_cpu(key, 1, rec) == (key != (rec > 0)) && !replog_trifar_no_cpu(key, 0, rec);
            }
        check(named, "far triangles: a key that names a state holds, in a replay too");
        check(cpu, "far triangles: the CPU's hash is left out only by a replay in the other state");
        for (int rec = -1; rec < 2; rec++)
            check(!replog_trifar_no_cpu(replog_trifar_state(-1, 1, rec, dflt), 1, rec),
                  "far triangles: a replay that names nothing compares the CPU too");
    }
    check(src_has("source/platform/3ds/hwsys.c", "g_cfg.trifar = -1;") == 1 &&
          src_has("source/platform/3ds/main.c", "g_trifar_on = replog_trifar_state(g_cfg.trifar, replaying, tri_rec, 1);") == 1 &&
          src_has("source/platform/3ds/main.c", "g_trifar_on = ") == 1 && !src_has("source/platform/3ds/hwsys.c", "g_trifar_on"),
          "far triangles: the apps name no state by themselves, and one line sets it");
    check(src_has("source/platform/3ds/hwsys.c", "g_cfg.busword = -1;") == 1 &&
          src_has("source/platform/3ds/main.c", "g_busword = replog_trifar_state(g_cfg.busword, replaying, bus_rec, 1);") == 1 &&
          src_has("source/platform/3ds/main.c", "g_busword = ") == 1 && !src_has("source/platform/3ds/hwsys.c", "g_busword ="),
          "the controller bus's list: the apps name no state by themselves, and one line sets it");
    check(src_has("source/platform/3ds/hwsys.c", "g_cfg.hidden_draw = -1;") == 1 &&
          src_has("source/platform/3ds/main.c",
                  "g_hidden_on = replog_trifar_state(g_cfg.hidden_draw, replaying, hid_rec, 1) && g_hid_nmain;") == 1 &&
          src_has("source/platform/3ds/main.c", "g_hidden_on = ") == 1 && !src_has("source/platform/3ds/hwsys.c", "g_hidden_on"),
          "the work of a step that is not drawn: the same");
    check(src_has("source/platform/3ds/hwsys.c", "g_cfg.objfar = -1;") == 1 &&
          src_has("source/platform/3ds/main.c", "g_objfar_on = replog_trifar_state(g_cfg.objfar, replaying, far_rec, 1);") == 1 &&
          src_has("source/platform/3ds/main.c", "g_objfar_on = ") == 1 && !src_has("source/platform/3ds/hwsys.c", "g_objfar_on"),
          "the placed objects that are too far away: the same");
    check(src_has("source/platform/3ds/hwsys.c", "g_cfg.unseen = -1;") == 1 &&
          src_has("source/platform/3ds/main.c", "g_unseen_on = replog_trifar_state(g_cfg.unseen, replaying, un_rec, 1) && (g_cfg.offscreen & NJO_MODELS) == NJO_MODELS;") == 1 &&
          src_has("source/platform/3ds/main.c", "g_unseen_on = ") == 1 && !src_has("source/platform/3ds/hwsys.c", "g_unseen_on") &&
          src_has("source/platform/3ds/main.c", "if (un_other) g_rep_without = 2;") == 1,
          "a model outside the picture left at once: the same, and in the other state sound RAM alone is compared");
    check(src_has("source/platform/3ds/hwsys.c", "g_cfg.tails_once = -1;") == 1 &&
          src_has("source/platform/3ds/main.c", "g_tails_once = replog_trifar_state(g_cfg.tails_once, replaying, to_rec, 1);") == 1 &&
          src_has("source/platform/3ds/main.c", "g_tails_once = ") == 1 && !src_has("source/platform/3ds/hwsys.c", "g_tails_once"),
          "Tails drawn once: the same");
    check(src_has("source/platform/3ds/hwsys.c", "g_cfg.water = -1;") == 1 &&
          src_has("source/platform/3ds/main.c", "g_water = replog_water_state(g_cfg.water, replaying, wat_rec, WA_ALL);") == 1 &&
          !src_has("source/platform/3ds/hwsys.c", "g_water"), "a sheet of water as one thing: the same");
}

/* The results latch (scene.c): player 1's controller off with control on in a running level reads as a results
 * screen only while it stays off. Twinkle Park act 0 turns it off for about 100 fields of play and gives it back
 * (a warp then waited "results" for 2,300 fields until a pause); a real results screen keeps it off until
 * control goes too and the level ends. In an adventure field there are no results: the same reading is a menu there (the
 * Chao Race's). The bottom screen's wait line needs WarpStatus.waited. */
static void t_results_latch(void) {
    WarpStatus st;
    reset(0);
    story(0);
    game(4, 0xF, 3, 0);
    run(40);
    w8(SA_V_CTRL_P1, 0); /* the game's own stretch without the controller */
    run(100);
    w8(SA_V_CTRL_P1, 1);
    run(5);
    game(4, 0xF, 3, 1); /* on into act 1 without a level state change */
    run(5);
    warp_arm(F, 3, 0, WARP_VIA_SCRIPT);
    run(40);
    check(!has("waiting results") && has("request level 26 act 0 how free"),
          "the controller given back ends the results reading: the warp goes at free play");
    /* a real results screen: the controller off, then control off, then the level's end */
    reset(0);
    story(0);
    game(4, 0xF, 1, 0);
    run(40);
    w8(SA_V_CTRL_P1, 0);
    run(2);
    warp_arm(F, 2, 0, WARP_VIA_SCRIPT);
    run(700);
    warp_status(&st);
    check(has("waiting results") && !has("request level") && st.wait == WARP_WAIT_RESULTS && st.waited >= 600,
          "a results screen: no request, forced neither, the wait counted");
    w8(SA_V_CTRL, 0); /* the score tally: control off too */
    run(100);
    check(!has("request level") && count("waiting ") == 1, "still the results with control off");
    w16(SA_V_LSTATE, 5); /* the level's end */
    run(5);
    warp_status(&st);
    check(has("waiting load") && !has("request level") && st.state == WARP_ARMED, "then the level's end");
    warp_cancel(F);
    warp_status(&st);
    check(st.waited == 0 && st.wait == WARP_WAIT_NONE, "no wait once cancelled");
    /* no results in a field: the Chao Race's own menu holds the controller, the bottom screen must not speak of results */
    reset(0);
    story(0);
    game(5, 0xF, 42, 0);
    run(40);
    w8(SA_V_CTRL_P1, 0);
    run(2);
    warp_arm(F, 19, 0, WARP_VIA_SCRIPT);
    run(700);
    warp_status(&st);
    check(has("waiting control") && !has("waiting results") && !has("request level") && st.wait == WARP_WAIT_CONTROL &&
          st.waited >= 600, "a menu of a field: the warp waits for the controls, not for results");
    w8(SA_V_CTRL, 0);
    run(100);
    check(!has("request level") && count("waiting ") == 1, "and with control off too");
    w8(SA_V_CTRL, 1);
    run(100);
    check(!has("request level") && count("waiting ") == 1, "nor does it go when only that comes back");
    w8(SA_V_CTRL_P1, 1); /* BACK */
    run(40);
    check(has("request level 19 act 0 how free"), "and it goes when the player can move again");
}

/* The request's life (warp.c request_lost): a request is live only while the game still holds what the machine wrote,
 * until the change began. Each case fails without the rule. In Chaos 0 (15,0), next level 15 before the request. */
static void lost_setup(void) {
    reset(0);
    story_game(0);
    game(4, 0xF, 15, 0);
    w16(SA_V_NEXT_LEVEL, 15);
    run(5);
}
static void respawn(void) { /* a death's restart: level states 2, 3, 4, then free play again */
    w16(SA_V_LSTATE, 2);
    run(2);
    w16(SA_V_LSTATE, 3);
    run(10);
    w16(SA_V_LSTATE, 4);
    run(100);
    w16(SA_V_LSTATE, 0xF);
}
static void t_lost(void) {
    WarpStatus st;
    /* a death takes the exit word in the frame after the request: the life is lost as watching, the warp waits again */
    lost_setup();
    warp_arm(F, 1, 0, WARP_VIA_SCRIPT);
    run(30);
    check(sa_rd16(SA_V_EXIT_REQ) == 3 && sa_rd16(SA_V_NEXT_LEVEL) == 1, "lost: requested");
    w16(SA_V_EXIT_REQ, 0); /* the handler took the death's 2: the word cleared, level state 6 */
    w16(SA_V_LSTATE, 6);
    run(1);
    warp_status(&st);
    check(has("req 1 the game took another exit first (the level state left free play: level state 6") &&
              st.state == WARP_ARMED && !warp_busy(),
          "lost: a death after the request: the warp is armed again, not in flight");
    check(sa_rd16(SA_V_NEXT_LEVEL) == 15 && sa_rd16(SA_V_EXIT_REQ) == 0 && has("withdraw:next_level"),
          "lost: the next level withdrawn, the word left as the game made it");
    run(5);
    warp_status(&st);
    check(st.wait == WARP_WAIT_DEATH && !has("level change began"), "lost: it waits for the restart");
    respawn();
    run(30);
    check(count("request level 1 act 0 how free") == 2, "lost: requested again at the next free play");
    w16(SA_V_EXIT_REQ, 0);
    w16(SA_V_LSTATE, 9);
    run(2);
    game(4, 0xF, 1, 0);
    run(1);
    check(has("req 1 arrived level 1 act 0") && !has(" req 0 lives"),
          "lost: then it arrives; no lives written (the death's life stays lost)");
    /* cancellable once lost; the game's own exit afterwards goes where the game asked (the stale request is gone) */
    lost_setup();
    warp_arm(F, 1, 0, WARP_VIA_SCRIPT);
    run(30);
    w16(SA_V_EXIT_REQ, 0);
    w16(SA_V_LSTATE, 6);
    run(1);
    warp_cancel(F);
    check(has("req 1 cancelled by command"), "lost: Cancel is honoured (no longer in flight)");
    check(warp_arm(F, 1, 0, WARP_VIA_SCRIPT) > 0, "lost: a new warp is not refused as busy");
    warp_cancel(F);
    respawn();
    run(5);
    int pk = count("poke:");
    w16(SA_V_NEXT_LEVEL, 26); /* a stand-in exit of the game's own */
    w16(SA_V_EXIT_REQ, 3);
    run(5);
    check(!has("redirect") && sa_rd16(SA_V_NEXT_LEVEL) == 26 && count("poke:") == pk,
          "lost: the game's next exit of its own is not sent to the old destination");
    /* the death's 2 seen before its take (the word not 3, the level state still F), then the take */
    lost_setup();
    warp_arm(F, 1, 0, WARP_VIA_SCRIPT);
    run(30);
    w16(SA_V_EXIT_REQ, 2);
    run(1);
    check(!has("took another exit") && !has("redirect"), "lost: one boundary without our 3 is spared");
    w16(SA_V_EXIT_REQ, 0);
    w16(SA_V_LSTATE, 6);
    run(1);
    check(has("took another exit first (the level state left free play: level state 6"), "lost: ... then the take");
    /* the word cleared with no level state change: lost after LOST_FRAMES boundaries */
    lost_setup();
    warp_arm(F, 1, 0, WARP_VIA_SCRIPT);
    run(30);
    w16(SA_V_EXIT_REQ, 0);
    run(2);
    check(has("took another exit first (the exit request was taken or cleared: level state F, exit request 0"),
          "lost: the word cleared for two boundaries");
    /* the last life: the death, GAME OVER, the title: cancelled, nothing of ours left */
    lost_setup();
    warp_arm(F, 1, 0, WARP_VIA_SCRIPT);
    run(30);
    w16(SA_V_EXIT_REQ, 0);
    w16(SA_V_LSTATE, 8);
    run(1);
    w16(SA_V_LSTATE, 0x12);
    run(50);
    game(0xA, 0x15, 0, 0);
    run(1);
    warp_status(&st);
    check(has("took another exit first") && has("req 1 cancelled (left the story: mode A)") && st.state == WARP_IDLE &&
              sa_rd16(SA_V_NEXT_LEVEL) == 15 && sa_rd16(SA_V_EXIT_REQ) == 0,
          "lost: the last life: GAME OVER as watching, then cancelled at the title, nothing left");
    /* a pause holds the request; a Quit from it does not: withdrawn whole when untouched */
    lost_setup();
    warp_arm(F, 1, 0, WARP_VIA_SCRIPT);
    run(30);
    w16(SA_V_LSTATE, 0x10);
    run(20);
    warp_status(&st);
    check(st.state == WARP_REQUESTED && !has("took another exit"), "lost: a pause holds the request");
    w16(SA_V_LSTATE, 0x14);
    run(1);
    check(has("took another exit first (the level state left free play: level state 14") &&
              sa_rd16(SA_V_EXIT_REQ) == 0 && sa_rd16(SA_V_NEXT_LEVEL) == 15,
          "lost: a Quit from the pause: the request withdrawn whole");
    /* a Quit (or a door) that wrote a request of its own over ours: its 3 stays, our next level is not put back */
    lost_setup();
    warp_arm(F, 1, 0, WARP_VIA_SCRIPT);
    run(30);
    w16(SA_V_LSTATE, 0x10);
    run(2);
    w16(SA_V_NEXT_LEVEL, 26);
    w16(SA_V_LSTATE, 0x14);
    run(1);
    check(has("took another exit first") && sa_rd16(SA_V_EXIT_REQ) == 3 && sa_rd16(SA_V_NEXT_LEVEL) == 26,
          "lost: the game's own request over ours is left whole");
    /* the game leaves the story with our request untaken (no level state change: a soft reset): withdrawn */
    lost_setup();
    warp_arm(F, 1, 0, WARP_VIA_SCRIPT);
    run(30);
    game(0xA, 0xF, 0, 0);
    run(1);
    check(has("req 1 cancelled (left the story: mode A)") && sa_rd16(SA_V_EXIT_REQ) == 0 &&
              sa_rd16(SA_V_NEXT_LEVEL) == 15,
          "every end withdraws a request not taken (cancelled)");
    /* the fade's guard: taken with a destination of the game's in the next level: ours again before the load */
    lost_setup();
    warp_arm(F, 1, 0, WARP_VIA_SCRIPT);
    run(30);
    w16(SA_V_EXIT_REQ, 0);
    w16(SA_V_LSTATE, 9);
    w16(SA_V_NEXT_LEVEL, 26);
    run(1);
    check(has("req 1 redirect (the game asked for 26,0 in the fade)") && sa_rd16(SA_V_NEXT_LEVEL) == 1,
          "the fade: the next level ours again");
    run(3);
    check(count("in the fade") == 1, "the fade: written once");
    game(4, 0xF, 1, 0);
    run(1);
    check(has("req 1 arrived level 1 act 0"), "the fade: then the arrival");
    /* LOST_MAX: a game that drops every request: failed, withdrawn, not asked again */
    lost_setup();
    warp_arm(F, 1, 0, WARP_VIA_SCRIPT);
    for (int i = 0; i < 3; i++) {
        run(31);
        w16(SA_V_EXIT_REQ, 0);
        w16(SA_V_LSTATE, 6);
        run(1);
        respawn();
    }
    warp_status(&st);
    check(has("req 1 failed (the game took another exit first 3 times") && st.state == WARP_IDLE &&
              st.outcome == WARP_OUT_FAILED && sa_rd16(SA_V_NEXT_LEVEL) == 15 && count("how free") == 3,
          "lost: the third loss fails the warp, withdrawn");
    /* a warp as another character: its route leg to a Chao garden eaten by a death on the last life. The leg is not
     * left in flight through GAME OVER into the title's demos: armed again, and the drive's rule at the title (the
     * game left the story for the title: the story start as the character) */
    lost_setup();
    warp_arm_as(F, 3, 1, 7, WARP_VIA_SCRIPT);
    run(31);
    check(has("route via level 39 act 0 (a Chao garden") && sa_rd16(SA_V_NEXT_LEVEL) == 39, "lost as: the route leg");
    w16(SA_V_EXIT_REQ, 0);
    w16(SA_V_LSTATE, 8);
    run(1);
    warp_status(&st);
    check(has("took another exit first") && st.state == WARP_ARMED && st.drive == WARP_DRIVE_WAIT && !st.routing &&
              sa_rd16(SA_V_NEXT_LEVEL) == 15,
          "lost as: the leg withdrawn, the drive waits again");
    w16(SA_V_LSTATE, 0x12);
    run(50);
    game(0xA, 0x15, 0, 0);
    run(1);
    check(has("req 1 committed (the game left the story for the title)") && has("req 1 story start as 7 from the title") &&
              !has("level change began"),
          "lost as: GAME OVER, then the title: the story start as Big, no stale leg");
}

/* the lost request and the fade's guard in dry mode (the shadow check): the same lines as live */
static void lost_session(int dry) {
    reset(dry);
    story_game(0);
    game(4, 0xF, 15, 0);
    w16(SA_V_NEXT_LEVEL, 15);
    run(5);
    char line[200];
    snprintf(line, sizeof line,
             "warp: frame %u req 1 armed level 1 act 0 char 0 at 15,0 mode 4 lstate F event -1 via script\n", (unsigned)F);
    if (!dry) warp_arm(F, 1, 0, WARP_VIA_SCRIPT);
    else warp_feed_command(line);
    g_dk = g_nlog;
    drive_run(dry, 30);
    w16(SA_V_EXIT_REQ, 0);
    w16(SA_V_LSTATE, 6);
    drive_run(dry, 3);
    w16(SA_V_LSTATE, 4);
    drive_run(dry, 20);
    w16(SA_V_LSTATE, 0xF);
    drive_run(dry, 31);
    w16(SA_V_EXIT_REQ, 0);
    w16(SA_V_LSTATE, 9);
    w16(SA_V_NEXT_LEVEL, 26);
    drive_run(dry, 2);
    game(4, 0xF, 1, 0);
    drive_run(dry, 2);
}
static void t_lost_dry(void) {
    static char live[4096][200];
    lost_session(0);
    int nl = g_nlog;
    memcpy(live, g_log, sizeof live);
    lost_session(1);
    int same = g_nlog == nl;
    for (int i = 0; same && i < nl; i++) same = !strcmp(live[i], g_log[i]);
    check(same && has("took another exit first") && has("in the fade") && has("req 1 arrived level 1 act 0"),
          "lost and the fade's guard: dry mode makes the live run's lines");
}

/* The request's life, more: guards against false losses and withdrawals (G1-G9), and the change's end after began and
 * the lost routed leg (A1-A3: each fails without change_ended or without request_lost's W.routed = 0) */
static void t_lost_more(void) {
    WarpStatus st;
    /* G1: a request at a level start (how start, level state 4) is held through the level start: never a loss */
    as_quit_to_title();
    w16(SA_V_CHAR, 5);
    w8(SA_V_STORY_IDX, 3);
    game(0x10, 0x15, 0, 0);
    run(1);
    game(5, 0x15, 26, 0);
    run(4);
    w16(SA_V_LSTATE, 4);
    run(1);
    check(has("request level 3 act 2 how start"), "G1: how start requested at level state 4");
    run(300);
    warp_status(&st);
    check(st.state == WARP_REQUESTED && !has("took another exit") && sa_rd16(SA_V_EXIT_REQ) == 3,
          "G1: 300 boundaries of level start with our 3 untaken: no loss");
    w16(SA_V_LSTATE, 0xF);
    run(1);
    w16(SA_V_EXIT_REQ, 0);
    w16(SA_V_LSTATE, 9);
    run(1);
    check(has("level change began (level state 9)") && !has("took another exit"), "G1: then taken at the first free play");
    /* G2: a redirect request (the game's own exit, our destination) lost to a death: the game's next level back */
    lost_setup();
    warp_arm(F, 1, 0, WARP_VIA_SCRIPT);
    w16(SA_V_NEXT_LEVEL, 26);
    w16(SA_V_NEXT_ACT, 3);
    w16(SA_V_EXIT_REQ, 3);
    run(1);
    check(has("request level 1 act 0 how redirect") && sa_rd16(SA_V_NEXT_LEVEL) == 1, "G2: redirect request");
    w16(SA_V_EXIT_REQ, 0);
    w16(SA_V_LSTATE, 6);
    run(1);
    check(has("took another exit first") && sa_rd16(SA_V_NEXT_LEVEL) == 26 && sa_rd16(SA_V_NEXT_ACT) == 3 &&
              sa_rd16(SA_V_EXIT_REQ) == 0,
          "G2: lost: the game's own next level and act are back, the word as the game left it");
    /* G3: paused with the request untaken for REQ_TIMEOUT: failed, withdrawn whole */
    lost_setup();
    warp_arm(F, 1, 0, WARP_VIA_SCRIPT);
    run(30);
    w16(SA_V_LSTATE, 0x10);
    run(4800);
    warp_status(&st);
    check(st.state == WARP_IDLE && st.outcome == WARP_OUT_FAILED && sa_rd16(SA_V_EXIT_REQ) == 0 &&
              sa_rd16(SA_V_NEXT_LEVEL) == 15,
          "G3: 4,800 boundaries in the pause: failed, the request withdrawn whole");
    w16(SA_V_LSTATE, 0xF);
    run(40);
    check(!has("level change began") && sa_rd16(SA_V_EXIT_REQ) == 0, "G3: Continue afterwards: nothing fires");
    /* G4: the fade's guard: only in the level the request left; never once the level variables moved */
    lost_setup();
    warp_arm(F, 1, 0, WARP_VIA_SCRIPT);
    run(30);
    w16(SA_V_EXIT_REQ, 0);
    w16(SA_V_LSTATE, 9);
    run(3);
    w16(SA_V_LSTATE, 0x11);
    run(1);
    game(4, 0x15, 1, 0); /* the load: the level is ours, the game's own next level differs (say its load wrote it) */
    w16(SA_V_NEXT_LEVEL, 26);
    w16(SA_V_LSTATE, 9);
    run(2);
    check(!has("in the fade") && sa_rd16(SA_V_NEXT_LEVEL) == 26, "G4: no guard write outside the level the request left");
    /* G5: a routed plain warp (another section of a stage) whose field leg is lost: routed again, arrives */
    reset(0);
    story_game(0);
    game(4, 0xF, 3, 0);
    w16(SA_V_NEXT_LEVEL, 3);
    run(5);
    warp_arm(F, 3, 1, WARP_VIA_MENU);
    run(31);
    check(has("route via level 26 act 0 (another section of a stage") && sa_rd16(SA_V_NEXT_LEVEL) == 26, "G5: the field leg");
    w16(SA_V_EXIT_REQ, 0);
    w16(SA_V_LSTATE, 6);
    run(1);
    warp_status(&st);
    check(has("took another exit first") && st.state == WARP_ARMED && !st.routing && sa_rd16(SA_V_NEXT_LEVEL) == 3,
          "G5: the leg lost: withdrawn, armed, not routing");
    respawn();
    run(31);
    check(count("route via level 26 act 0") == 2 && sa_rd16(SA_V_NEXT_LEVEL) == 26 && sa_rd16(SA_V_EXIT_REQ) == 3,
          "G5: the leg asked again after the restart");
    /* G6: a leg of a warp as another character, the game leaves the level modes with it untaken (a soft reset) */
    lost_setup();
    warp_arm_as(F, 3, 1, 7, WARP_VIA_SCRIPT);
    run(31);
    game(0xA, 0xF, 15, 0);
    run(1);
    warp_status(&st);
    check(has("took another exit first (the game left the level") && sa_rd16(SA_V_NEXT_LEVEL) == 15 &&
              sa_rd16(SA_V_EXIT_REQ) == 0 && st.state == WARP_ARMED,
          "G6: as-warp leg, the game left the level: withdrawn whole, armed");
    /* G7: the same-level direct warp (a field's area): began by the fade, the guard writes the act only */
    reset(0);
    story_game(0);
    game(5, 0xF, 26, 0);
    w16(SA_V_NEXT_LEVEL, 26);
    run(5);
    warp_arm(F, 26, 1, WARP_VIA_SCRIPT | WARP_VIA_DIRECT);
    run(31);
    w16(SA_V_EXIT_REQ, 0);
    w16(SA_V_LSTATE, 9);
    w16(SA_V_NEXT_ACT, 4); /* a door's act written with ours */
    run(1);
    check(has("redirect (the game asked for 26,4 in the fade)") && sa_rd16(SA_V_NEXT_ACT) == 1 && count("poke:") > 0,
          "G7: same level: the act ours again in the fade");

    /* G8: a field target: the entrance written with the request is back after a loss */
    lost_setup();
    w16(SA_V_ENTRANCE, 2);
    warp_arm(F, 26, 1, WARP_VIA_MENU);
    run(31);
    check(sa_rd16(SA_V_ENTRANCE) == 0 && sa_rd16(SA_V_NEXT_LEVEL) == 26 && has(" entrance"), "G8: entrance 0 with the request");
    w16(SA_V_EXIT_REQ, 0);
    w16(SA_V_LSTATE, 6);
    run(1);
    check(sa_rd16(SA_V_ENTRANCE) == 2 && sa_rd16(SA_V_NEXT_LEVEL) == 15 && sa_rd16(SA_V_NEXT_ACT) == 0,
          "G8: lost: the entrance, the next level and act as before the request");
    /* G9: the third loss: failed, not busy, no neutral input left, nothing asked again at the next free play */
    lost_setup();
    warp_arm(F, 1, 0, WARP_VIA_SCRIPT);
    for (int i = 0; i < 3; i++) {
        run(31);
        w16(SA_V_EXIT_REQ, 0);
        w16(SA_V_LSTATE, 6);
        run(1);
        respawn();
    }
    run(100);
    warp_status(&st);
    check(st.state == WARP_IDLE && !warp_busy() && st.neutral == 0 && count("how free") == 3 && sa_rd16(SA_V_EXIT_REQ) == 0,
          "G9: after the third loss nothing is asked again, no neutral input, not busy");

    /* A1 (RUN on the PC: Egg Carrier inside area 6, level 32 act 5, sends the player on to the Chao garden 40 by an
     * exit of its own at the arrival): the change began, the game took the player on before free play was seen in the
     * target, and the request stays in flight for REQ_TIMEOUT: Cancel ignored, busy, the game's next exit redirected */
    reset(0);
    story_game(0);
    game(5, 0xF, 32, 4);
    w16(SA_V_NEXT_LEVEL, 32);
    w16(SA_V_NEXT_ACT, 4);
    run(5);
    warp_arm(F, 32, 5, WARP_VIA_SCRIPT | WARP_VIA_DIRECT);
    run(31);
    w16(SA_V_EXIT_REQ, 0);
    w16(SA_V_LSTATE, 9);
    run(100);
    game(5, 4, 32, 5); /* the act change: level start in the target */
    run(60);
    w16(SA_V_NEXT_LEVEL, 40); /* the area's own exit (its transporter): the game's request, held through the start */
    w16(SA_V_NEXT_ACT, 0);
    w16(SA_V_EXIT_REQ, 3);
    run(90);
    w16(SA_V_EXIT_REQ, 0); /* taken in the first free-play frame: no boundary sees free play there */
    w16(SA_V_LSTATE, 9);
    run(100);
    w16(SA_V_LSTATE, 0x11);
    run(1);
    game(5, 0x15, 40, 0);
    run(100);
    game(5, 0xF, 40, 0);
    run(60);
    warp_status(&st);
    check(st.state == WARP_IDLE, "A1: after the game took the player on from the target, the warp is over (not in flight)");
    warp_cancel(F);
    check(!has("cancel ignored (in flight)"), "A1: Cancel is not ignored there");
    check(!warp_busy(), "A1: warp_busy() is 0 there (the cutscene skip's START works)");
    w16(SA_V_NEXT_LEVEL, 29); /* the player leaves the garden by its own exit */
    w16(SA_V_NEXT_ACT, 0);
    w16(SA_V_EXIT_REQ, 3);
    run(2);
    check(!has("redirect (the game asked for 29,0)") && sa_rd16(SA_V_NEXT_LEVEL) == 29,
          "A1: the player's own exit from the garden is not sent back to the old target");
    /* A2 (READ: the handlers' no-fade path, flag u32 0x8C7492F0: free play to level state 0x11 in one step, the game's
     * own destination): counted as "began", no guard in 0x11 */
    reset(0);
    story_game(0);
    game(5, 0xF, 26, 0);
    w16(SA_V_NEXT_LEVEL, 26);
    run(5);
    warp_arm(F, 1, 0, WARP_VIA_SCRIPT);
    run(31);
    w16(SA_V_EXIT_REQ, 0); /* the game's exit 1 written over our 3 and taken at once: its own next level */
    w16(SA_V_NEXT_LEVEL, 33);
    w16(SA_V_LSTATE, 0x11);
    run(1);
    game(5, 0x15, 33, 0);
    run(100);
    game(5, 0xF, 33, 0);
    run(60);
    warp_status(&st);
    check(st.state != WARP_REQUESTED, "A2: after a change that went to the game's own level, the request is not in flight");
    w16(SA_V_NEXT_LEVEL, 26);
    w16(SA_V_NEXT_ACT, 3);
    w16(SA_V_EXIT_REQ, 3);
    run(2);
    check(!has("redirect (the game asked for 26,3)"), "A2: the game's next exit is not sent to the old destination");

    /* A3 (READ + this test): request_lost keeps W.routed. A routed warp (another section of a stage) whose second
     * leg is lost in the field asks again "direct" from wherever the player then is. If the exit the game took put
     * him in the target's own level, the machine makes the same-level act change with no level load: the case the
     * route through a field exists for (Twinkle Park 2 from Twinkle Park 1 had no ground) */
    reset(0);
    story_game(0);
    game(4, 0xF, 3, 0);
    w16(SA_V_NEXT_LEVEL, 3);
    run(5);
    warp_arm(F, 3, 1, WARP_VIA_MENU);
    run(31);
    w16(SA_V_EXIT_REQ, 0);
    w16(SA_V_LSTATE, 9);
    run(2);
    game(5, 0x15, 26, 0);
    run(20);
    game(5, 0xF, 26, 0);
    run(1);
    check(has("route-arrived level 26 act 0"), "A3: the field leg arrived");
    run(31);
    check(count("request level 3 act 1 how free") == 1 && sa_rd16(SA_V_NEXT_LEVEL) == 3, "A3: the second leg asked");
    w16(SA_V_EXIT_REQ, 0); /* the game took another exit first (a level-clear or story exit: level state 5) ... */
    w16(SA_V_LSTATE, 5);
    run(1);
    check(has("took another exit first"), "A3: the second leg lost");
    game(4, 0x15, 3, 0); /* ... and its own level change put the player in the target's stage, section 1 */
    w16(SA_V_NEXT_LEVEL, 3);
    w16(SA_V_NEXT_ACT, 0);
    run(20);
    w16(SA_V_LSTATE, 4);
    run(50);
    w16(SA_V_LSTATE, 0xF);
    run(31);
    check(count("route via level 26 act 0") == 2 && sa_rd16(SA_V_NEXT_LEVEL) == 26,
          "A3: asked again from the target's own level: through a field again, never the bare act change");
}

/* Why a warp cannot be asked for (warp_why, warp_why_refused, warp_why_text): one table, every sentence pinned word for
 * word (the Menu's Warp page shows them; a new reason needs its words here), can_arm is "no reason", the checks'
 * order, every game mode outside a level, and every refusal code maps to a reason with a sentence. */
static void t_why(void) {
    static const char *const want[WARP_WHY_N] = {
        "",
        "Warps are not available in this session.",
        "Warps are over until you start the game again.",
        "Warps are over until you start the game again.",
        "A warp is already under way.",
        "The character you chose takes over when the story starts: start it, then warp.",
        "The game is stuck in a level start or load. Hold START and SELECT for 2 s to quit.",
        "The game is still starting: warps work once you play in a level or a field.",
        "You are in the game's menus: start or continue a story (Adventure), then warp from a level or a field.",
        "Warps work in Adventure only, not in Trial.",
        "A story is starting: warps work once you can move in a level or a field.",
        "The game is loading or between levels: warps work once you can move in a level or a field.",
        "A title-screen demo is playing: no warps here.",
        "This character cannot warp there.",
        "You are already there.",
        "The warp cannot start now. Try again from a level or a field.",
    };
    char what[160];
    for (int w = 0; w < WARP_WHY_N; w++) {
        const char *t = warp_why_text(w);
        snprintf(what, sizeof what, "why: sentence %d word for word", w);
        check(t && !strcmp(t, want[w]), what);
        if (w) {
            size_t n = strlen(t);
            snprintf(what, sizeof what, "why: sentence %d is one plain sentence (ends with a full stop, <= 110)", w);
            check(n > 0 && n <= 110 && t[n - 1] == '.', what);
        }
    }
    check(!strcmp(warp_why_text(-1), want[WARP_WHY_OTHER]) && !strcmp(warp_why_text(WARP_WHY_N), want[WARP_WHY_OTHER]),
          "why: an unknown reason reads as the general one");
    WarpStatus s;
    memset(&s, 0, sizeof s);
    s.on = 1, s.state = WARP_IDLE, s.mode = 4;
    check(warp_why(&s) == WARP_WHY_OK, "why: a level in a story is OK");
    s.mode = 5;
    check(warp_why(&s) == WARP_WHY_OK, "why: a field in a story is OK");
    static const struct { u32 mode; int why; } modes[] = {{1, WARP_WHY_STARTING}, {8, WARP_WHY_STARTING},
        {0xA, WARP_WHY_MENUS}, {0xB, WARP_WHY_MENUS}, {9, WARP_WHY_TRIAL}, {0x10, WARP_WHY_STORY_START},
        {0x11, WARP_WHY_STORY_START}, {0x12, WARP_WHY_BETWEEN}, {0x13, WARP_WHY_BETWEEN}, {0, WARP_WHY_BETWEEN},
        {6, WARP_WHY_BETWEEN}, {7, WARP_WHY_BETWEEN}, {0xC, WARP_WHY_BETWEEN}, {0x7F, WARP_WHY_BETWEEN}};
    for (unsigned i = 0; i < sizeof modes / sizeof modes[0]; i++) {
        s.mode = modes[i].mode;
        snprintf(what, sizeof what, "why: game mode %X gives reason %d", (unsigned)modes[i].mode, modes[i].why);
        check(warp_why(&s) == modes[i].why, what);
    }
    s.mode = 4, s.demo = 1;
    check(warp_why(&s) == WARP_WHY_DEMO, "why: a title-screen demo");
    s.demo = 0, s.hung = 1;
    check(warp_why(&s) == WARP_WHY_HUNG, "why: stuck");
    s.bot = 1;
    check(warp_why(&s) == WARP_WHY_OK, "why: stuck, but the bot's requests leave a hung start");
    s.bot = 0, s.hung = 0, s.char_state = WARP_CHAR_PENDING;
    check(warp_why(&s) == WARP_WHY_CHAR_PENDING, "why: a character waits for its story start");
    s.char_state = 0, s.state = WARP_ARMED, s.mode = 0xB;
    check(warp_why(&s) == WARP_WHY_BUSY, "why: a warp on its way wins over where the game is");
    s.char_state = WARP_CHAR_RESTARTED;
    check(warp_why(&s) == WARP_WHY_RESTARTED, "why: restarted wins over busy");
    s.ended = 1;
    check(warp_why(&s) == WARP_WHY_ENDED, "why: ended wins over restarted");
    s.on = 0;
    check(warp_why(&s) == WARP_WHY_OFF, "why: off wins over everything");
    for (int r = 0; r < WARP_REF_N + 2; r++) {
        memset(&s, 0, sizeof s);
        s.on = 1, s.mode = 0xA;
        int w = warp_why_refused(r, &s);
        snprintf(what, sizeof what, "why: refusal %d has a reason with a sentence", r);
        check(w >= 0 && w < WARP_WHY_N && (r == WARP_REF_OK) == (w == WARP_WHY_OK) &&
                  (w == WARP_WHY_OK || warp_why_text(w)[0]),
              what);
    }
    memset(&s, 0, sizeof s);
    s.on = 1, s.mode = 0xA;
    check(warp_why_refused(WARP_REF_NOT_STORY, &s) == WARP_WHY_MENUS, "why: not in a story, in the menus");
    s.mode = 4;
    check(warp_why_refused(WARP_REF_NOT_STORY, &s) == WARP_WHY_BETWEEN, "why: not in a story the status cannot explain");
    check(warp_why_refused(WARP_REF_NOT_STORY, NULL) == WARP_WHY_BETWEEN, "why: not in a story, no status");
    check(warp_why_refused(WARP_REF_THERE, &s) == WARP_WHY_THERE && warp_why_refused(WARP_REF_BUSY, &s) == WARP_WHY_BUSY &&
              warp_why_refused(WARP_REF_HUNG, &s) == WARP_WHY_HUNG &&
              warp_why_refused(WARP_REF_NOT_OFFERED, &s) == WARP_WHY_NOT_OFFERED,
          "why: refusals with their own reasons");
}

int main(void) {
    t_story();
    t_refusals();
    t_rejected();
    t_failed();
    t_arrive_route();
    t_place();
    t_place_dry();
    t_redirect_guards();
    t_results_latch();
    t_forced_hung_left();
    t_lost();
    t_lost_more();
    t_unplayed();
    t_landed();
    t_landed_dry();
    t_notes();
    t_upgrades();
    t_upgrades_warped();
    t_upgrades_route();
    t_warped_lines();
    t_follower();
    t_tails();
    t_boss_rings();
    t_lives();
    t_demo();
    t_as();
    t_drive();
    t_drive_movie();
    t_drive_bounds();
    t_dry();
    t_lost_dry();
    t_doors();
    t_entrance();
    t_door_table();
    t_doors_dry();
    t_lines();
    t_replay_state();
    t_why();
    printf("warp_check: %d checks, %d failed\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}

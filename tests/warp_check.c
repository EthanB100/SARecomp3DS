/* Unit check of the warp machine (source/core/game/warp.c) on a fake
 * main RAM: the paths a scripted game session cannot easily provoke
 * (rejected, failed and withdrawn, hung, left the story, a restarted story,
 * the save and movie guards, the lives refill, the upgrades assist in both
 * of its modes, the follower setting, the tails setting), dry mode against live mode
 * (the shadow check's premise), the command lines, the script parser and the
 * replay log's parser (partial lines). Host only, no game data:
 *   clang -O2 -std=c11 -D_CRT_SECURE_NO_WARNINGS -Isource tests/warp_check.c source/core/game/warp.c source/core/game/sawarp.c
 *     source/core/game/scene.c source/core/game/warp_targets.c source/core/game/replog.c
 *     -o build/host/warp_check.exe && build/host/warp_check.exe
 * (not warp_upgrades.c: the check has an upgrades table of its own, so the
 * assist's path does not depend on the real table's rows)
 * Prints one line per check and "warp_check: N checks, 0 failed" (exit 1 on a failure). */
#include "../source/core/game/warp.h"
#include "../source/core/game/warp_targets.h"
#include "../source/core/game/warp_doors.h"
#include "../source/core/game/sawarp.h"
#include "../source/core/game/replog.h"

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
static void run(int n) { /* n boundaries */
    for (int i = 0; i < n; i++) warp_boundary(++F);
}
static void reset(int dry) {
    memset(g_ram_arr, 0, sizeof g_ram_arr);
    g_nlog = 0;
    F = 0;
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
    check(sa_rd16(SA_V_EXIT_REQ) == 0, "failed: exit request withdrawn");
    /* failed after the change began, the game somewhere else: no writes */
    reset(0);
    story(0);
    warp_arm(F, 1, 0, WARP_VIA_SCRIPT);
    run(30);
    w16(SA_V_LSTATE, 9);
    w16(SA_V_EXIT_REQ, 0);
    run(10);
    game(5, 0xF, 33, 0); /* the game went to Mystic Ruins */
    int pokes0 = count("poke:");
    run(4800);
    check(has("failed (not reached") && !has(": withdrawn") && count("poke:") == pokes0, "failed elsewhere: no writes");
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
     * section's tasks): Twinkle Park 1 to 2 (no ground), Ice Cap 3 to 2 (a fall from the sky), Casinopolis 2 to the
     * pinball table (no ball), Emerald Coast 1 to 2; through Station Square and a level load, as the menu asks */
    static const struct { int lv, from, to; const char *what; } k_sec[] = {
        {3, 0, 1, "Twinkle Park 1 to 2: routed through Station Square (a level load starts the section)"},
        {8, 2, 1, "Ice Cap 3 to 2: routed through Station Square"},
        {9, 1, 2, "Casinopolis 2 to the pinball table: routed through Station Square"},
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
    /* same level, act changes without level state 9 or 0x11: began by the act */
    w16(SA_V_EXIT_REQ, 0);
    w16(SA_V_LSTATE, 4);
    run(2);
    game(5, 0xF, 26, 0); /* back at area 1: not the target area */
    run(10);
    warp_status(&st);
    check(st.state == WARP_REQUESTED, "same-level target: the old act is no arrival");
    w16(SA_V_ACT, 1);
    run(1);
    check(has("arrived level 26 act 1"), "same-level target: arrival at the act");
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

static void t_unplayed(void) {
    reset(0);
    story(0);
    warp_arm(F, 19, 0, WARP_VIA_SCRIPT); /* Perfect Chaos: cutscenes only */
    run(30);
    w16(SA_V_LSTATE, 9);
    w16(SA_V_EXIT_REQ, 0);
    run(2);
    game(4, 0xF, 19, 0);
    w8(SA_V_CTRL, 0);
    w32(SA_V_EVENT, 0xFD);
    run(3600);
    check(has("arrived level 19 act 0 char 0 mode 4 after") && has("(no control yet)"), "cutscene boss: arrived late");
    game(5, 0x15, 26, 0); /* the game leaves without a fight */
    run(1);
    check(has("req 2 left level 19 act 0 without gameplay"), "left without gameplay");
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
 * the drive pauses the game (armed in an event, so no free play comes): the title already running (game mode 0xB)
 * and its demos do not cancel it, the character is written at the player's own story start (before the game's
 * ChangeCharacter), the session is latched as warped, and the warp is requested at that story's first level start */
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
    game(0xB, 0x15, 0, 0); /* the title, already running */
    run(10);
    w32(SA_V_DEMO, 1); /* a title demo */
    game(4, 0xF, 4, 0);
    run(20);
    w32(SA_V_DEMO, 0);
    game(0xB, 0x15, 0, 0);
    run(5);
    warp_status(&st);
    check(st.state == WARP_ARMED && !has("cancelled") && !has("press ") && sa_rd32(SA_V_GAMEMODE) == 0xB,
          "as: not cancelled by the title or its demos, and a running title is left to the player");
    game(0x10, 0x15, 0, 0); /* Adventure: the story start */
    run(1);
    check(sa_rd16(SA_V_CHAR) == 5 && has("req 3 char 5 applied at story start (was 0)") &&
              has("w16 8C749308 0005 old 0000 req 3 char_as"),
          "as: the character written at the story start");
    run(1);
    check(count("char_as") == 1, "as: written once");
    game(5, 0x15, 26, 0);
    run(4);
    w16(SA_V_LSTATE, 4);
    run(1); /* its first level start, no player: the request and Amy's flag (the character played) */
    check(sa_rd8(UPG_ADDR + 2) == 1 && !sa_rd8(UPG_ADDR), "as: the upgrades of the character played");
    check(has("req 3 request level 3 act 2 how start") && sa_rd16(SA_V_NEXT_LEVEL) == 3 && sa_rd16(SA_V_EXIT_REQ) == 3,
          "as: the warp at the story's first level start, as Amy");
}

/* The drive (warp.c): a scripted game for a warp as Amy armed in field free play, the same in live and dry mode
 * (dry: the command fed as its line, the logged pokes applied after each boundary, as a replay does).
 * stage: armed in an action stage (the drive warps to a Chao garden first). */
static int g_dk; /* dry: the next log line to apply */
static void drive_run(int dry, int n) {
    for (int i = 0; i < n; i++) {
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
    check(sa_rd16(SA_V_CHAR) == 5 && sa_rd32(SA_V_GAMEMODE) == 0x10 &&
              has("story start as 5 from the title (character 0)") &&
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
    check(!has("press START (skip") && st.pad == 0 && !has("request level") && has("waiting movie"),
          "drive: a story's opening movie plays out");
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
    /* a title that comes back instead of a story start */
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
    check(has("story start as 5 from the title") && has("failed (the story did not start: the title came back)") &&
              st.state == WARP_IDLE && count("story_start") == 1,
          "drive: one story start asked for, then failed");
    /* the quit reaches a title already running (game mode 0xB, no boundary at 0xA): the time-out still counts there,
     * so the drive's input (no button of the player's) ends */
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
    game(0xB, 0x15, 0, 0);
    run(1100);
    warp_status(&st);
    check(st.drive == WARP_DRIVE_QUIT && st.drive_input && !has("failed"), "drive: at the title (0xB), still quitting");
    run(100);
    warp_status(&st);
    check(has("failed (the quit did not reach the title)") && st.state == WARP_IDLE && !st.drive_input,
          "drive: at a running title the quit's time-out ends the drive's input");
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
    /* QUIT: the title runs its attract demos (game mode 5, the demo flag) and the quit never reaches game mode 0xA:
     * QUIT_MAX counts through the demos */
    bound_to_quit();
    run(10);
    game(0xB, 0x15, 0, 0);
    run(100);
    game(5, 0xF, 1, 0);
    w32(SA_V_DEMO, 1);
    run(1000);
    check(bound_holding(WARP_DRIVE_QUIT), "bound QUIT: still quitting at 1,110 boundaries (title, then its demo)");
    run(100);
    check(bound_failed(WARP_DRIVE_QUIT, "the quit did not reach the title"),
          "bound QUIT: given up by 1,200 during a title demo, buttons back");
    /* START: game mode 0x10 written, but the game stays in another mode (never 0x10, never a level): START_MAX */
    bound_to_start();
    game(0xB, 0x15, 0, 0);
    run(560);
    check(bound_holding(WARP_DRIVE_START), "bound START: still starting at 560 boundaries");
    run(50);
    check(bound_failed(WARP_DRIVE_START, "the story did not start"), "bound START: given up by 600, buttons back");
    /* the story's opening (W.open): a long opening movie (Knuckles' 973 boundaries) is within the bound */
    bound_to_start();
    game(0x10, 0x15, 0, 0);
    run(1);
    game(5, 0x15, 26, 0);
    w32(SA_V_VSYNC_CB, SA_MOVIE_LO + 0x100);
    run(1000);
    w32(SA_V_VSYNC_CB, 0x8C64162Cu);
    w16(SA_V_LSTATE, 4);
    run(1);
    check(!has("failed (") && has("request level 3 act 2 how start"),
          "bound opening: a 1,000-boundary movie, then the request");
    /* the story's opening: the game never reaches its first level start nor free play (level state 9, no hang
     * state): OPEN_MAX */
    bound_to_start();
    game(0x10, 0x15, 0, 0);
    run(1);
    game(5, 9, 26, 0);
    run(2350);
    check(bound_holding(WARP_DRIVE_START), "bound opening: still holding at 2,350 boundaries");
    run(60);
    check(bound_failed(WARP_DRIVE_OPEN, "the story did not reach its first level"),
          "bound opening: given up by 2,400, buttons back, the opening named");
    /* the story's opening: a story resumed from a played card begins with a long scene (an event set, 3,000
     * boundaries, which the player cannot skip while the drive holds the input): not counted, then the request */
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
    /* the story's opening: a scene that never ends: OPEN_ALL_MAX in all */
    bound_to_start();
    game(0x10, 0x15, 0, 0);
    run(1);
    game(5, 9, 26, 0);
    w32(SA_V_EVENT, 0x2Au);
    run(17950);
    check(bound_holding(WARP_DRIVE_START), "bound opening: still holding at 17,950 boundaries in a scene");
    run(60);
    check(bound_failed(WARP_DRIVE_OPEN, "the story did not reach its first level"),
          "bound opening: a scene that never ends, given up by 18,000, buttons back");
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
    replog_free(&r);
}

/* The results latch (scene.c): player 1's controller off with control on in a running level reads as a results
 * screen only while it stays off. Twinkle Park act 0 turns it off for about 100 fields of play and gives it back
 * (a warp then waited "results" for 2,300 fields until a pause); a real results screen keeps it off until
 * control goes too and the level ends. The bottom screen's wait line needs WarpStatus.waited. */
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
}

int main(void) {
    t_story();
    t_refusals();
    t_rejected();
    t_failed();
    t_arrive_route();
    t_redirect_guards();
    t_results_latch();
    t_forced_hung_left();
    t_unplayed();
    t_upgrades();
    t_upgrades_warped();
    t_upgrades_route();
    t_warped_lines();
    t_follower();
    t_tails();
    t_lives();
    t_demo();
    t_as();
    t_drive();
    t_drive_bounds();
    t_dry();
    t_doors();
    t_entrance();
    t_door_table();
    t_doors_dry();
    t_lines();
    printf("warp_check: %d checks, %d failed\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}

/* Check of the stage progress bar's route (source/core/game/bottom_info.c) in sections a character enters or leaves
 * elsewhere than another: the bar must stand at its start when he comes in and be full at his own goal. Host only, no
 * game data: stages made up here in a fake RAM (a row of rings, the object lists' functions and names, the start tables),
 * walked in small steps. Only the exits that the module knows by place are at the game's places.
 * tests/run.sh builds copies with a fault, which must fail. Prints a line per check and "progress_check: N checks, 0
 * failed" (exit 1 on a failure). */
#include "core/game/bottom_info.h"
#include "core/game/sa_vars.h"
#include "core/hw/mem.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static u8 g_ram_arr[RAM_SIZE + RAM_PAD];
u8 *g_ram = g_ram_arr;
/* what the rest of bottom_info.c, scene.c and prs.c link to; nothing here uses it */
u8 g_code_line[RAM_SIZE >> 5];
void mem_code_write(u32 a) { (void)a; }
void idle_skip_reset(void) {}
void dc_log(const char *fmt, ...) { (void)fmt; }
void gd_quiet(int on) { (void)on; }
int gd_read_file(const char *path, u8 **data, u32 *size) { (void)path, (void)data, (void)size; return 0; }

static int g_checks, g_fails;
static void check(int ok, const char *what) {
    g_checks++;
    if (!ok) g_fails++;
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
}

static void put(u32 a, const void *v, u32 n) { memcpy(g_ram + (a & 0x00FFFFFFu), v, n); }
static void w32(u32 a, u32 v) { put(a, &v, 4); }
static void w16(u32 a, u32 v) { u16 x = (u16)v; put(a, &x, 2); }
static void w8(u32 a, u32 v) { u8 x = (u8)v; put(a, &x, 1); }
static void wv(u32 a, const f32 *v) { put(a, v, 12); }

enum { RING, SAVE, CAPSULE, BALLOON, CHANGER, FROG, TARGET, ROBOT, NKIND };
static const struct { u32 fn; const char *name; } k_kind[NKIND] = {
    {0x0C086928u, "RING    "}, {SA_FN_SAVE_POINT, "O Save Point"}, {SA_FN_CAPSULE, "O RELEASE"},
    {SA_FN_BALLOON, "O BALOON"}, {0x0C0349CCu, "C SCENECHANGER"}, {0x0C900100u, "O FROG  "},
    {0x0C900200u, "O Target "}, {0x0C900300u, "E E105"},
};
#define LIST 0x8C100000u
#define NAMES 0x8C101000u
#define SETS 0x8C110000u
#define PLAYER 0x8C120000u

typedef struct { int kind; u32 z; f32 at[3]; } Obj;
static f32 g_at[3];
static u32 g_n;

static void step(const f32 *at) {
    memcpy(g_at, at, sizeof g_at);
    wv(PLAYER + 0x20, at);
    stage_progress_update();
}
static void obj(int kind, u32 z, f32 x, f32 y, f32 zz) {
    const f32 v[3] = {x, y, zz};
    const u32 e = SETS + 0x20 * g_n++;
    w16(e, (u32)kind);
    w16(e + 6, z);
    wv(e + 8, v);
}
/* rings from a to b, 100 apart, none on the ends */
static void rings(const f32 *a, const f32 *b) {
    const f32 d = sqrtf((b[0] - a[0]) * (b[0] - a[0]) + (b[1] - a[1]) * (b[1] - a[1]) + (b[2] - a[2]) * (b[2] - a[2]));
    const int k = (int)(d / 100.0f);
    for (int i = 1; i < k; i++)
        obj(RING, 0, a[0] + (b[0] - a[0]) * (f32)i / (f32)k, a[1] + (b[1] - a[1]) * (f32)i / (f32)k,
            a[2] + (b[2] - a[2]) * (f32)i / (f32)k);
}
/* the start table of ch: one row (lv, act) */
static void start_row(int ch, int lv, int act, const f32 *at) {
    const u32 t = ch == 0 ? 0x8C19C438u : ch == 5 ? 0x8C19D2D4u : ch == 6 ? 0x8C19D608u : ch == 3 ? 0x8C19CD0Cu : 0x8C19D018u;
    w16(t, (u32)lv);
    w16(t + 2, (u32)act);
    wv(t + 4, at);
    w16(t + 0x14, 43);
}
/* the place: outside == 1: as after a level load (the bar has seen a field in between) */
static void place(int outside, int ch, int lv, int act) {
    if (outside) {
        w32(SA_V_GAMEMODE, 5);
        stage_progress_update();
        g_n = 0;
    }
    w32(SA_V_GAMEMODE, 4);
    w16(SA_V_LSTATE, 0xF);
    w32(SA_V_EVENT, 0xFFFFFFFFu);
    w8(SA_V_CTRL, 1);
    w8(SA_V_CTRL_P1, 1);
    w16(SA_V_LEVEL, (u32)lv);
    w16(SA_V_ACT, (u32)act);
    w8(PLAYER + 9, (u32)ch);
    w32(SA_V_PLAYER0, PLAYER);
    w32(LIST, NKIND);
    w32(LIST + 4, LIST + 0x100);
    for (u32 i = 0; i < NKIND; i++) {
        w32(LIST + 0x100 + 0x14 * i + 0xC, k_kind[i].fn);
        w32(LIST + 0x100 + 0x14 * i + 0x10, NAMES + 0x20 * i);
        put(NAMES + 0x20 * i, k_kind[i].name, (u32)strlen(k_kind[i].name) + 1);
    }
    w32(SA_V_OBJLIST, LIST);
}
static void set_done(void) {
    w32(SA_V_SET_FIRST, SETS);
    w32(SA_V_SET_COUNT, g_n);
}
/* the restart record: where the game would start him again in (lv, act); saved at 7 minutes */
static void restart_at(int lv, int act, const f32 *at) {
    w16(SA_V_RESTART, (u32)(lv << 8 | act));
    w8(SA_V_RESTART + 2, 7);
    w32(SA_V_RESTART + 8, 1);
    wv(SA_V_RESTART + 0xC, at);
}
/* a death: the player record is empty while the game starts him again */
static void die(void) {
    static const f32 none[3] = {0, 0, 0};
    w16(SA_V_LSTATE, 7);
    for (int i = 0; i < 20; i++) step(none);
    w16(SA_V_LSTATE, 0xF);
}
static f32 bar(void) { return stage_progress()->visible ? stage_progress()->frac : -1.0f; }

/* he comes in at a (a few fields for the new list) and walks to b: the bar on arrival, at the end, and whether it ever
 * fell or stood above its share of the way by more than a quarter */
static int walk(const char *what, const f32 *a, const f32 *b, f32 lo, f32 hi) {
    for (int i = 0; i < 30; i++) step(a);
    const f32 from = bar();
    const f32 d = sqrtf((b[0] - a[0]) * (b[0] - a[0]) + (b[1] - a[1]) * (b[1] - a[1]) + (b[2] - a[2]) * (b[2] - a[2]));
    const int k = (int)(d / 10.0f) + 1;
    f32 last = from;
    int fell = 0, ran = 0;
    for (int i = 1; i <= k; i++) {
        const f32 t = (f32)i / (f32)k, x[3] = {a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t};
        step(x);
        fell |= bar() < last;
        ran |= bar() > from + (hi - lo) * t + 0.25f;
        last = bar();
    }
    const int ok = fabsf(from - lo) < 0.03f && fabsf(last - hi) < 0.03f && !fell && !ran;
    printf("     %-34s %.3f on arrival, %.3f at the end%s%s\n", what, (double)from, (double)last, fell ? ", fell" : "",
           ran ? ", ran ahead" : "");
    return ok;
}

static const f32 k_door[3] = {80, 0, -300}, k_out[3] = {350, 100, 550}; /* Amy's two gates in Twinkle Park */

/* Amy's Twinkle Park: the castle front to the door, the hall of mirrors, back into the castle up to the balloon */
static void castle(int outside) { /* outside: a new visit, else back from the hall */
    static const f32 bal[3] = {1500, 200, 1400};
    static const f32 start[3] = {723, 70, -358};
    place(outside, 5, 3, 1);
    g_n = 0;
    start_row(5, 3, 1, start);
    rings(k_out, bal);
    obj(SAVE, 0, 351, 100, 555);
    obj(BALLOON, 0, bal[0], bal[1], bal[2]);
    set_done();
    if (outside) restart_at(3, 1, start); /* on the way back the record comes later: t_amy */
}
static void hall(void) {
    static const f32 start[3] = {75, 0, -390}, turn[3] = {-900, 0, 100};
    place(0, 5, 3, 2);
    g_n = 0;
    start_row(5, 3, 2, start);
    rings(k_door, turn);
    rings(turn, k_out);
    obj(RING, 0, turn[0], turn[1], turn[2]);
    obj(SAVE, 0, turn[0], turn[1], turn[2]);
    set_done();
    restart_at(3, 2, start);
}
static void t_amy(void) {
    static const f32 start[3] = {723, 70, -358}, turn[3] = {-900, 0, 100}, bal[3] = {1500, 200, 1400};
    castle(1);
    check(walk("the castle, to the hall's door", start, k_door, 0.0f, 1.0f), "Amy: a bar for the way to the hall of mirrors");
    hall();
    for (int i = 0; i < 30; i++) step(k_door);
    check(bar() >= 0.0f && bar() < 0.05f, "Amy: the hall of mirrors begins at its start");
    walk("the hall, halfway", k_door, turn, 0.0f, 0.5f);
    walk("the hall, to its way out", turn, k_out, 0.5f, 1.0f);
    check(bar() > 0.97f, "Amy: full at the hall's way out");
    castle(0); /* the game names the castle's front for two fields as the place to start again, then her way in */
    f32 most = 0;
    for (int i = 0; i < 6; i++) {
        restart_at(3, 1, i < 2 ? start : k_out);
        step(k_out);
        if (bar() > most && bar() < 1.0f) most = bar(); /* 1: the hall, shown as done until the new list is there */
    }
    check(most < 0.05f, "Amy: back in the castle no field of the first part's route");
    check(walk("the castle again, to the balloon", k_out, bal, 0.0f, 1.0f), "Amy: back in the castle from 0 to her balloon");
    /* the same act's list anew (as a new try may bring it): still the second part */
    obj(RING, 0, 1450, 200, 1350);
    set_done();
    for (int i = 0; i < 5; i++) step(k_out);
    check(bar() >= 0.0f && bar() < 0.05f, "Amy: the list built again in the second part: its start, not the first part's");
    /* a death: back at her way in, still the second part; put back to the front of the castle: the first part again */
    for (int i = 0; i < 40; i++) step(bal);
    die();
    for (int i = 0; i < 5; i++) step(k_out);
    check(walk("after a death, to the balloon", k_out, bal, 0.0f, 1.0f), "Amy: after a death still the way to her balloon");
    restart_at(3, 1, start);
    die();
    check(walk("back at the front, to the hall's door", start, k_door, 0.0f, 1.0f), "Amy: put back to the front: the first part");
    castle(1);
    for (int i = 0; i < 30; i++) step(start);
    check(bar() >= 0.0f && bar() < 0.05f, "Amy: a new visit begins with the first part");
    check(walk("a new visit, to the hall's door", start, k_door, 0.0f, 1.0f), "Amy: and is full at the door again");
    /* a warp to the castle after the hall: the game's start table holds that place (warp.c "a place inside an act"),
     * the restart point a few fields later too */
    static const f32 door[3] = {80, 0, -290};
    castle(1);
    start_row(5, 3, 1, k_out);
    w32(SA_V_RESTART + 8, 0);
    for (int i = 0; i < 5; i++) step(k_out);
    restart_at(3, 1, k_out);
    check(walk("begun after the hall, to the balloon", k_out, bal, 0.0f, 1.0f), "Amy: a warp to the castle after the hall");
    check(stage_progress()->ncp == 1, "Amy: with the castle's save point on the bar");
    for (int n = 0; n < 2; n++) { /* a death, and GAME OVER's Continue: both begin there again */
        die();
        check(walk("there again, to the balloon", k_out, bal, 0.0f, 1.0f), "Amy: and there again after a death");
    }
    die();
    for (int i = 0; i < 5; i++) step(k_out);
    walk("back to the hall's door", k_out, door, 0.0f, 0.0f);
    check(bar() >= 0.0f && bar() < 0.6f, "Amy: the hall's door is no goal after the hall");
}

/* Ice Cap act 2, the cave, as Sonic: its save points are on the bar; a warp to Ice Cap 3 begins in the tunnel at its end
 * (the start table holds that place): the bar begins at 0 and has none of them. Amy's castle after the hall is a stretch of
 * the act itself: its save point stays (t_amy) */
static void t_tunnel(void) {
    static const f32 own[3] = {1060, 336, 280}, tunnel[3] = {700, 335, -203};
    for (int warp = 0; warp < 2; warp++) {
        const f32 *a = warp ? tunnel : own;
        place(1, 0, 8, 1);
        start_row(0, 8, 1, a);
        rings(own, tunnel);
        obj(SAVE, 0, 1000, 336, 200);
        obj(SAVE, 0, 2500, 336, 200);
        obj(RING, 0, 3500, 336, 200);
        set_done();
        restart_at(8, 1, a);
        for (int i = 0; i < 30; i++) step(a);
        printf("     the cave%s: %.3f, %u save points\n", warp ? ", from the tunnel" : "", (double)bar(), stage_progress()->ncp);
        if (!warp) check(bar() >= 0.0f && bar() < 0.05f && stage_progress()->ncp == 2, "Sonic: the cave's two save points are on its bar");
        else {
            check(bar() >= 0.0f && bar() < 0.05f && stage_progress()->ncp == 0, "Sonic: none of them on the bar in the tunnel");
            for (int n = 0; n < 2; n++) { /* a new list for the act, a death: still none */
                if (n) die();
                else obj(RING, 0, 3600, 336, 200), set_done();
                for (int i = 0; i < 5; i++) step(a);
                check(bar() >= 0.0f && bar() < 0.05f && stage_progress()->ncp == 0, n ? "Sonic: nor after a death there" : "Sonic: nor with the list built again");
            }
        }
    }
}

/* Emerald Coast act 1: Sonic goes on to act 2 at its end, Gamma is done at Froggy, halfway */
static void t_coast(void) {
    static const f32 a[3] = {0, 10, 0}, end[3] = {5746, 406, 655}, frog[3] = {2873, 208, 327.5f};
    for (int ch = 0; ch <= 6; ch += 6) {
        place(1, ch, 1, 0);
        start_row(ch, 1, 0, a);
        rings(a, end);
        obj(FROG, 0, frog[0], frog[1], frog[2]);
        set_done();
        if (ch == 0) check(walk("Sonic, to act 2", a, end, 0.0f, 1.0f), "Sonic: Emerald Coast 1 to its end");
        else check(walk("Gamma, to Froggy", a, frog, 0.0f, 1.0f), "Gamma: Emerald Coast is full at Froggy, not at Sonic's exit");
    }
}

/* Gamma's other goals */
static void t_gamma(void) {
    static const f32 a[3] = {0, 10, 0}, far[3] = {6000, 10, 0}, goal[3] = {3000, 10, 0};
    static const struct { int lv, act, kind; const char *what; } g[] = {
        {10, 2, TARGET, "Gamma: Final Egg is full at the last target"},
        {12, 2, ROBOT, "Gamma: Hot Shelter is full at the robot he frees"},
    };
    for (int i = 0; i < 2; i++) {
        place(1, 6, g[i].lv, g[i].act);
        start_row(6, g[i].lv, g[i].act, a);
        rings(a, far);
        obj(g[i].kind, 0, goal[0], goal[1], goal[2]);
        set_done();
        check(walk("Gamma, to his goal", a, goal, 0.0f, 1.0f), g[i].what);
    }
}

/* a way into another act of the stage by a scene changer (Amy's Hot Shelter 1, Sonic's Final Egg 1): the goal, also with a
 * capsule on the way; one that leads into another level is none */
static void t_changer(void) {
    static const f32 a[3] = {0, 10, 0}, end[3] = {4000, 10, 0};
    static const struct { int ch, lv; u32 to; int capsule; f32 hi; const char *what; } c[] = {
        {5, 12, 0x0C01, 0, 1.0f, "Amy: Hot Shelter 1 is full at the way to 2"},
        {0, 10, 0x0A01, 1, 1.0f, "Sonic: Final Egg 1 is full at the way to 2, not at a capsule before it"},
        {5, 12, 0x1601, 0, 0.66f, "a changer into another level is no goal"},
        {5, 12, 0x0C00, 0, 0.66f, "nor one into the act itself"},
    };
    for (size_t i = 0; i < sizeof c / sizeof c[0]; i++) {
        static const f32 far[3] = {5800, 10, 0};
        place(1, c[i].ch, c[i].lv, 0);
        start_row(c[i].ch, c[i].lv, 0, a);
        rings(a, c[i].hi < 1.0f ? far : end);
        if (c[i].capsule) obj(CAPSULE, 0, 1000, 10, 0);
        obj(CHANGER, c[i].to, end[0], end[1], end[2]);
        set_done();
        check(walk("to the scene changer", a, end, 0.0f, c[i].hi), c[i].what);
    }
}

/* a death: he is back at the last save point, and the bar with him, in every act of a stage */
static void t_death(void) {
    static const f32 a[3] = {0, 10, 0}, last[3] = {12000, 10, 0}, far[3] = {13000, 10, 0}, end[3] = {15000, 10, 0},
                     away[3] = {500, 9000, 0};
    int ok = 1, ride = 1;
    for (int act = 0; act < 3; act++) {
        place(1, 0, 4, act);
        start_row(0, 4, act, a);
        rings(a, end);
        for (int k = 1; k <= 6; k++) obj(SAVE, 0, 2000.0f * (f32)k, 10, 0);
        obj(CAPSULE, 0, end[0], end[1], end[2]);
        set_done();
        restart_at(4, act, a);
        walk("past the sixth save point", a, far, 0.0f, 13.0f / 15.0f);
        restart_at(4, act, last);
        die();
        for (int i = 0; i < 20; i++) step(last);
        printf("     after a death in act %d: %.3f\n", act + 1, (double)bar());
        ok &= fabsf(bar() - 0.8f) < 0.03f;
        /* a ride far from every course object (Gamma's cargo train): the save point he passes counts */
        restart_at(4, act, a);
        die();
        for (int i = 0; i < 20; i++) step(a);
        const f32 before = bar();
        restart_at(4, act, last);
        for (int i = 0; i < 5; i++) step(away);
        printf("     on a ride in act %d: %.3f, then %.3f\n", act + 1, (double)before, (double)bar());
        ride &= before < 0.05f && bar() > 0.77f;
    }
    check(ride, "a save point passed on a ride away from the course counts, in every act");
    check(ok, "after a death the bar stands at the last save point, in every act");
}

/* Knuckles and Big look for things: no bar */
static void t_none(void) {
    static const f32 a[3] = {0, 10, 0}, end[3] = {4000, 10, 0};
    int ok = 1;
    for (int ch = 3; ch <= 7; ch += 4) {
        place(1, ch, 12, 0);
        rings(a, end);
        obj(CAPSULE, 0, end[0], end[1], end[2]);
        set_done();
        for (int i = 0; i < 30; i++) step(a);
        ok &= bar() < 0.0f;
    }
    check(ok, "Knuckles and Big: no bar");
}

int main(void) {
    t_amy();
    t_tunnel();
    t_coast();
    t_gamma();
    t_changer();
    t_death();
    t_none();
    printf("progress_check: %d checks, %d failed\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}

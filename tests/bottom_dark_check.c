/* Check of the bottom screen's darkness (source/core/game/pvr_hud.c: pvr_hud_dark, and the picture's blackness,
 * PvrHudInfo.black, from pvr_hud_classify_snap). Host only, no game data.
 *
 * The bottom screen goes dark with the top screen. What a player sees on it is, with the HUD there and in a picture with
 * HUD polygons, the game's own fade over them, and in every other picture (and with the HUD on the top screen or off) the
 * black that pvr_hud_dark asks for. Without that rule a picture without HUD polygons was never dark, so the picture of the
 * place flashed up between the fade-out and the fade-in.
 *
 * 1. Changes of place as the game draws them (level state, HUD polygons or not, blackness; taken from recordings with
 *    SA_HUD_DARK=1, hud_split.c): from a stage to a stage over its card, to the next act, a new try after a death, from a
 *    stage to a field, through its areas and back, a boss that begins with a scene, a scene whose fade-in goes on after
 *    the level's start, the story's first scene, which shows one picture before its fade-in begins, fades inside a scene,
 *    a scene that begins in a field, with an empty picture between its two fades, GAME OVER. Every picture's darkness is compared, with the HUD on the bottom screen and elsewhere, and: from the first
 *    black picture to the fade-in the bottom screen never lights up. The menus stay as they are.
 * 2. Random pictures (3,000,000, fixed seed): never dark outside a level, never brighter than the top screen in one; while
 *    a level runs as dark as the top screen, and black only when that one is.
 * 3. The blackness of a picture: black polygons over the whole picture, one or two; white and tinted ones, ones that do
 *    not cover it, another blend and two different corners do not count; a picture without a polygon is told apart. The
 *    opaque polygon that a scene's own fade becomes at full black counts, and gets no flag; a coloured, smaller, textured
 *    or blended one does not.
 * tests/run.sh also builds five copies of pvr_hud.c with a part of the rule taken out; each must fail.
 * Exit code: 1 if any check failed. */
#include <stdio.h>
#include <string.h>

#include "core/game/bottom_info.h"
#include "core/game/pvr_hud.h"
#include "core/hw/mem.h"

/* what the rest of pvr_hud.c links to; nothing here uses it */
u8 *g_ram;
int bottom_bar_marker(const StageProgress *sp, u32 *texid, s32 *x, s32 *y) { (void)sp, (void)texid, (void)x, (void)y; return 0; }
const StageProgress *stage_progress(void) { return NULL; }
int bottom_scene(s32 *level, s32 *act) { *level = *act = 0; return 0; }
const char *scene_level_name(u32 lv) { (void)lv; return NULL; }

static int g_fail, g_checks;
#define CHECK(cond, ...)                                                                                              \
    do {                                                                                                              \
        g_checks++;                                                                                                   \
        if (!(cond)) {                                                                                                \
            if (g_fail++ < 20) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); }          \
        }                                                                                                             \
    } while (0)

/* ---- 1 ---- */
static u32 g_st;
static const char *g_what;
static int g_n, g_black; /* pictures so far; the bottom screen has been black and the fade-in has not begun */
/* One picture: the level state (-1: no level), HUD polygons, the top's blackness; want: how dark the bottom screen is to
 * be (0xF8 and more: black). */
static void pic(int ls, int hud, u32 black, u32 want) {
    PvrHudSnap s;
    memset(&s, 0, sizeof s);
    s.in_level = ls >= 0, s.lstate = ls >= 0 ? (u32)ls : 0;
    const u32 laid = pvr_hud_dark(&g_st, hud, black, &s), got = hud && ls >= 0 ? black : laid;
    g_n++;
    CHECK(got == want, "%s, picture %d (level state %X, HUD %d, top %u): the bottom screen's darkness is %u, want %u", g_what, g_n,
          ls, hud, black, got, want);
    CHECK(laid == (want >= 0xF8 ? 0xFF : want), "%s, picture %d (level state %X, HUD %d, top %u): with the HUD elsewhere %u, "
          "want %u", g_what, g_n, ls, hud, black, laid, want);
    if (got >= 0xF8) g_black = 1;
    else if (black > 0 && black < 0xF8) g_black = 0; /* the top screen fades in */
    else CHECK(!g_black, "%s, picture %d: it lights up (darkness %u) before the fade-in", g_what, g_n, got);
}
static void begin(const char *what) { g_what = what, g_n = g_black = 0, g_st = 0; }
/* The game's fades: 6 a picture, the dark end for two pictures out and seven in. */
static void fade_out(int ls, int hud) {
    for (int k = 0; k < 3; k++) pic(ls, hud, 0, 0);
    for (u32 a = 6; a < 0xF8; a += 6) pic(ls, hud, a, a);
    pic(ls, hud, 0xFC, hud ? 0xFC : 0xFF);
    pic(ls, hud, 0xFF, 0xFF);
}
static void fade_in(int ls, int hud) {
    for (u32 a = 0xFF; a >= 0xF9; a--) pic(ls, hud, a, hud ? a : 0xFF);
    for (u32 a = 0xF3; a >= 9 && a < 0xF8; a -= 6) pic(ls, hud, a, a);
    pic(ls, hud, 0, 0);
}
static void run(int n, int ls, int hud, u32 black, u32 want) {
    while (n--) pic(ls, hud, black, want);
}
static void load_with_card(void) {
    run(1, 0x11, 0, 0xFF, 0xFF);
    run(1, 0x15, 0, 0xFF, 0xFF);
    run(7, 0x16, 0, 0, 0xFF); /* an empty picture, then the card alone: no fade polygon */
    run(1, 4, 0, 0xFF, 0xFF);
}
static void load_of_a_boss(void) {
    run(1, 0x11, 0, 0xFF, 0xFF);
    run(1, 0, 0, 0xFF, 0xFF);
    run(5, 1, 0, 0xFF, 0xFF);
    run(2, 4, 0, 0xFF, 0xFF);
}

static void changes(void) {
    begin("from a stage to a stage");
    run(5, 0xF, 1, 0, 0);
    fade_out(9, 1);
    load_with_card();
    fade_in(4, 1);
    run(5, 0xF, 1, 0, 0);

    begin("to the next act");
    run(5, 0xF, 1, 0, 0);
    fade_out(9, 1);
    run(1, 4, 0, 0xFF, 0xFF);
    fade_in(4, 1);
    run(5, 0xF, 1, 0, 0);

    begin("a new try");
    fade_out(6, 1);
    run(1, 2, 0, 0xFF, 0xFF);
    run(5, 3, 0, 0xFF, 0xFF);
    run(1, 4, 0, 0xFF, 0xFF);
    fade_in(4, 1);
    run(5, 0xF, 1, 0, 0);

    begin("from a stage to a field, on foot through it, and into a stage");
    fade_out(9, 1);
    load_with_card();
    fade_in(4, 0);
    run(50, 0xF, 0, 0, 0);
    fade_out(9, 0); /* the next area */
    run(1, 4, 0, 0xFF, 0xFF);
    fade_in(4, 0);
    run(50, 0xF, 0, 0, 0);
    fade_out(9, 0);
    load_with_card();
    fade_in(4, 1);
    run(5, 0xF, 1, 0, 0);

    begin("a boss that begins with a scene");
    fade_out(9, 1);
    load_of_a_boss();
    for (u32 a = 0xB7; a >= 9 && a < 0xF8; a -= 6) pic(4, 0, a, a);
    pic(4, 0, 0, 0);
    run(100, 0xF, 0, 0, 0);
    for (u32 a = 3; a < 0xF8; a += 6) pic(0xF, 0, a, a); /* a fade inside the scene, and the scene goes on at once */
    run(20, 0xF, 0, 0xFF, 0xFF);
    g_black = 0;
    run(20, 0xF, 0, 0, 0);
    run(5, 0xF, 1, 0, 0);

    begin("a scene whose fade-in goes on while the level runs");
    fade_out(9, 1);
    load_of_a_boss();
    for (u32 a = 0xE5; a > 0xB6; a--) pic(4, 0, a, a);
    for (u32 a = 0xB5; a; a--) pic(0xF, 0, a, a);
    run(100, 0xF, 0, 0, 0);
    run(800, 0xF, 0, 101, 101); /* a scene the game darkens by two fifths for a while */
    run(5, 0xF, 0, 0, 0);

    begin("the story's first scene");
    run(20, -1, 0, 0, 0);
    run(7, 0x16, 0, 0, 0xFF);
    run(1, 4, 0, 0xFF, 0xFF);
    run(1, 4, 1, 0xFF, 0xFF);
    run(2, 4, 0, 0xFF, 0xFF);
    run(1, 4, 0, 0, 0xFF); /* the place, for one picture */
    for (u32 a = 0xB1; a >= 9 && a < 0xF8; a -= 6) pic(4, 0, a, a);
    run(1, 4, 0, 0, 0);
    run(100, 0xF, 0, 0, 0);

    begin("a scene that begins in a field");
    fade_out(0xF, 0);
    run(10, 0xF, 0, 0xFF, 0xFF);
    run(1, 0xF, 0, PVR_HUD_EMPTY, 0xFF); /* nothing is drawn, for five fields */
    fade_in(0xF, 0);
    run(50, 0xF, 0, 0, 0);
    run(1, 0xF, 0, PVR_HUD_EMPTY, 0); /* and one in the light: nothing goes dark for it */
    run(5, 0xF, 0, 0, 0);

    begin("a level without a fade-in");
    fade_out(9, 1);
    load_of_a_boss();
    g_black = 0;
    run(5, 0xF, 0, 0, 0);

    begin("GAME OVER");
    run(40, 8, 1, 0, 0);
    run(1, 0x12, 1, 0, 0);
    run(300, 0x13, 0, 0xFF, 0xFF);
    g_black = 0;
    run(100, -1, 0, 0, 0);

    begin("quitting to the menus");
    fade_out(0xD, 1);
    pic(0x14, 1, 0xFF, 0xFF);
    g_black = 0;
    run(30, -1, 0, 0xF0, 0);
}

/* ---- 2 ---- */
static u32 g_rng = 20261223u;
static u32 rnd(u32 n) {
    g_rng ^= g_rng << 13; g_rng ^= g_rng >> 17; g_rng ^= g_rng << 5;
    return g_rng % n;
}
static void random_pictures(void) {
    PvrHudSnap s;
    u32 st = 0;
    memset(&s, 0, sizeof s);
    for (int i = 0; i < 3000000; i++) {
        if (!rnd(6)) s.lstate = rnd(3) ? rnd(0x18) : 0xF;
        if (!rnd(40)) s.in_level = rnd(6) != 0;
        const int hud = rnd(3) != 0;
        const u32 black = rnd(3) ? 0 : rnd(3) ? rnd(256) : 255, d = pvr_hud_dark(&st, hud, black, &s);
        CHECK(s.in_level ? d >= black : !d, "random picture %d: %u over a top of %u, level %d", i, d, black, s.in_level);
        CHECK(!s.in_level || s.lstate != 0xF || d == (black >= 0xF8 ? 255 : black),
              "random picture %d: %u over a top of %u while the level runs", i, d, black);
    }
}

/* ---- 3 ---- */
typedef struct { f32 x1; u32 col, corner, tsp; } Over; /* a polygon from (0,0) to (x1,480), one corner's colour apart */
static u32 g_list = PVR_LIST_TRANS, g_pcw = 0x82840000u, g_flag; /* its list and first word; the last picture's first flag */
static u32 blackness(const Over *o, int n) {
    static PvrPoly polys[4];
    static PvrVert verts[24];
    static u32 tri[8];
    PvrFrame f;
    PvrHudSnap snap;
    PvrHudInfo info;
    u8 flags[4];
    for (int i = 0; i < n; i++) {
        memset(&polys[i], 0, sizeof polys[i]);
        polys[i].pcw = g_pcw, polys[i].tsp = o[i].tsp, polys[i].list = g_list;
        for (int k = 0; k < 6; k++) {
            const int r = k == 1 || k == 3 || k == 5, b = k == 2 || k == 4 || k == 5;
            verts[6 * i + k] = (PvrVert){.x = r ? o[i].x1 : 0, .y = b ? 480.0f : 0, .z = 1.0f, .col = k == 5 ? o[i].corner : o[i].col};
        }
        tri[2 * i] = tri[2 * i + 1] = (u32)i;
    }
    memset(&f, 0, sizeof f);
    memset(&snap, 0, sizeof snap);
    f.polys = polys, f.verts = verts, f.tri_poly = tri, f.ntris = 2u * (u32)n;
    f.regs[(0x005F813Cu - 0x005F8000u) >> 2] = (640 / 32 - 1) | (480 / 32 - 1) << 16;
    flags[0] = 0;
    pvr_hud_classify_snap(&f, flags, 4, &info, &snap);
    g_flag = flags[0];
    return info.black;
}
static void blackness_of_pictures(void) {
    const u32 T = 0x9411A4C9u; /* the game's own word: SRC_ALPHA, INV_SRC_ALPHA, the vertices' alpha */
    CHECK(blackness(NULL, 0) == PVR_HUD_EMPTY, "an empty picture is told apart: the rule goes by the picture before it there");
    for (u32 a = 0; a < 256; a++) {
        const Over one = {640, a << 24, a << 24, T}, two[2] = {one, {640, 0x80000000u, 0x80000000u, T}};
        const u32 b = blackness(&one, 1), c = blackness(two, 2);
        CHECK(b == a, "one black polygon of alpha %u: %u", a, b);
        const f32 want = 255.0f - (255.0f - (f32)a) * 127.0f / 255.0f;
        CHECK((f32)c - want < 1.0f && want - (f32)c < 1.0f, "two, %u and 128: %u, want %g", a, c, (double)want);
    }
    const Over no[] = {{640, 0xFFFFFFFFu, 0xFFFFFFFFu, T}, {640, 0x80102000u, 0x80102000u, T}, {320, 0xFF000000u, 0xFF000000u, T},
                       {640, 0xFF000000u, 0xFF000000u, (T & 0x03FFFFFFu) | 0x84000000u}, {640, 0xFF000000u, 0x40000000u, T}};
    for (u32 i = 0; i < sizeof no / sizeof *no; i++) CHECK(blackness(&no[i], 1) == 0, "polygon %u counts as black", i);
    const Over opaque = {640, 0, 0, T & ~(1u << 20)};
    CHECK(blackness(&opaque, 1) == 255, "a black polygon that does not use its alpha hides the picture: %u", blackness(&opaque, 1));
    /* the opaque list: the game's own words for a scene's fade at full black */
    const u32 C = 0x2009A4C9u;
    const Over cover = {640, 0xFF000000u, 0xFF000000u, C};
    const Over none[] = {{640, 0xFF000001u, 0xFF000001u, C}, {640, 0xFF000000u, 0xFF400000u, C}, {639, 0xFF000000u, 0xFF000000u, C},
                         {640, 0xFF000000u, 0xFF000000u, T}};
    g_list = PVR_LIST_OPAQUE, g_pcw = 0x808C0002u;
    CHECK(blackness(&cover, 1) == 255 && !g_flag, "a scene's fade at full black: %u, flag %X", blackness(&cover, 1), g_flag);
    for (u32 i = 0; i < sizeof none / sizeof *none; i++) CHECK(blackness(&none[i], 1) == 0, "opaque polygon %u counts as black", i);
    g_pcw |= 8u;
    CHECK(blackness(&cover, 1) == 0, "a textured opaque polygon counts as black");
    g_list = PVR_LIST_TRANS, g_pcw = 0x82840000u;
}

int main(void) {
    changes();
    random_pictures();
    blackness_of_pictures();
    printf("bottom_dark_check: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail != 0;
}

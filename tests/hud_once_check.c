/* Check of the HUD's classification in the render job (source/platform/3ds/pvr_c3d.c: hud_wanted, hud_classify and
 * hud_top_scale, cut out unchanged by tests/cut_functions.py into hud_once_frag.inc). Host only, no game data.
 *
 * One frame is classified at most once in a build: for the bottom screen (the HUD goes there or away, the game's menu
 * picture does, in a level it goes dark with the top screen, or it has a sprite of its own to draw, such as the progress
 * bar's icon), else for the larger HUD on the top screen. At the title and in a level with the HUD on top both want it. The three functions run with the
 * real classifier (core/game/pvr_hud.c) on pictures made here (HUD pieces in the corners, some reaching into the middle,
 * fades, whole and torn menu pictures) with every place of the HUD, in and outside the game's menus, at three sizes; a
 * model classifies the frame anew for each of the two uses, as earlier versions did. Compared: the flags, the info, the
 * count, what the bottom screen's collector is given, and every vertex; a second build of the same frame (the verify
 * mode's) must leave the vertices as they are. tests/run.sh also builds two copies that must fail: one that classifies
 * twice in the menus, and one that takes the first answer where there is none.
 * usage: hud_once_check [PICTURES]   (default 40000). Exit code: 1 if any check failed. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/game/bottom_info.h"
#include "core/game/pvr_hud.h"
#include "core/game/pvr_hud_top.h"

/* what the rest of pvr_hud.c links to; the classifier uses none of it */
u8 *g_ram;
int bottom_bar_marker(const StageProgress *sp, u32 *texid, s32 *x, s32 *y) { (void)sp, (void)texid, (void)x, (void)y; return 0; }
const StageProgress *stage_progress(void) { return NULL; }
int bottom_scene(s32 *level, s32 *act) { *level = *act = 0; return 0; }
const char *scene_level_name(u32 lv) { (void)lv; return NULL; }

/* ---- pvr_c3d.c's job, as far as the three functions know it ---- */
#define RJ_MAX_POLYS 256u
typedef struct { u8 *hud_flags; PvrHudInfo *hud_info; } RjTarget;
typedef struct {
    u32 hud_polys, hud_nb, hud_under_nb, hud_race, hud_fit_mask, hud_dark;
    const char *hud_name;
    s32 hud_fit_level;
    float hud_fit_box[PVR_HUD_FIT_KINDS][4];
} RjResult;
typedef struct {
    const PvrFrame *f;
    PvrHudSnap snap;
    u32 frame_w, frame_h, hud_dark;
    int hud, dim;
    float hud_top;
    RjTarget tgt;
} RjJob;

static u32 g_calls, g_given; /* the classifier's calls; a hash of what the collector was given (0: not called) */
static u32 counted(const PvrFrame *f, u8 *flags, u32 cap, PvrHudInfo *info, const PvrHudSnap *snap) {
    g_calls++;
    return pvr_hud_classify_snap(f, flags, cap, info, snap);
}
static u32 hash(u32 h, const void *p, size_t n) {
    for (const u8 *b = (const u8 *)p; n; n--) h = (h ^ *b++) * 16777619u;
    return h;
}
static u32 g_npolys;
static u32 given(const u8 *fl, const PvrHudInfo *hi, u32 count, u32 dark) {
    return hash(hash(hash(hash(2166136261u, fl, g_npolys), hi, sizeof *hi), &count, 4), &dark, 4) | 1u;
}
static void hud_collect(const RjJob *j, RjResult *r, const u8 *fl, const PvrHudInfo *hi, u32 count, u32 dark) {
    (void)j, (void)r;
    g_given = given(fl, hi, count, dark);
}
#define pvr_hud_classify_snap counted
#include "hud_once_frag.inc"
#undef pvr_hud_classify_snap

/* ---- the pictures ---- */
static u32 g_rng = 20261223u;
static u32 rnd(u32 n) {
    g_rng ^= g_rng << 13; g_rng ^= g_rng >> 17; g_rng ^= g_rng << 5;
    return g_rng % n;
}
static PvrPoly g_polys[RJ_MAX_POLYS];
static PvrVert g_verts[RJ_MAX_POLYS * 6], g_mine[RJ_MAX_POLYS * 6], g_model[RJ_MAX_POLYS * 6];
static u32 g_tri[RJ_MAX_POLYS * 2];
static void quad(f32 x0, f32 y0, f32 x1, f32 y1, f32 z, u32 pcw, u32 isp, u32 tsp, u32 list) {
    if (g_npolys == RJ_MAX_POLYS) return;
    const u32 i = g_npolys++;
    g_polys[i] = (PvrPoly){.pcw = pcw, .isp = isp, .tsp = tsp, .tcw = 0x1000u + rnd(4), .list = (u8)list};
    for (int k = 0; k < 6; k++) {
        const int r = k == 1 || k == 3 || k == 5, b = k == 2 || k == 4 || k == 5; /* two triangles */
        g_verts[6 * i + k] = (PvrVert){.x = r ? x1 : x0, .y = b ? y1 : y0, .z = z, .u = (f32)r, .v = (f32)b, .col = ~0u};
    }
    g_tri[2 * i] = g_tri[2 * i + 1] = i;
}
static void make(void) {
    g_npolys = 0;
    for (u32 set = rnd(3); set; set--) { /* menu pictures of eight tiles, one in four of them torn */
        const f32 z = 2e-5f * (f32)(1 + rnd(2));
        const u32 list = rnd(2) ? PVR_LIST_OPAQUE : PVR_LIST_TRANS, torn = rnd(4) ? 8 : rnd(8);
        for (u32 k = 0; k < 8; k++) {
            const f32 s = k < 4 ? 256.0f : 128.0f, x = k < 4 ? 256.0f * (f32)(k >> 1) : 512.0f;
            const f32 y = k < 4 ? 256.0f * (f32)(k & 1) : 128.0f * (f32)(k - 4);
            const u32 sz = k < 4 ? 5 : 4; /* 256 or 128 texels */
            if (k != torn) quad(x, y, x + s, y + s, z, 0x808C0028u, 1u << 25, 0x20800000u | sz << 3 | sz, list);
        }
    }
    static const f32 pri[4] = {0.5f, 1 / 1.502f, 1 / 2.001f, 1 / 3.0f};
    for (u32 n = rnd(40); n; n--) { /* the HUD's pieces: mostly near a corner, some in the middle */
        const u32 w = 8 + rnd(80), h = 8 + rnd(60), c = rnd(9);
        const u32 x = c == 8 ? rnd(640 - w) : c & 1 ? 640 - w - rnd(200) : rnd(200);
        const u32 y = c == 8 ? rnd(480 - h) : c & 2 ? 480 - h - rnd(120) : rnd(120);
        quad((f32)x, (f32)y, (f32)(x + w), (f32)(y + h), pri[rnd(4)], 0x828C0028u, 0, 0x94000000u, PVR_LIST_TRANS);
    }
    if (!rnd(4)) quad(0, 0, 640, 480, 1.0f, 0x82840020u, 0, 0x94000000u, PVR_LIST_TRANS); /* a fade */
}

static int g_fail, g_checks;
#define CHECK(cond, ...)                                                                                              \
    do {                                                                                                              \
        g_checks++;                                                                                                   \
        if (!(cond) && g_fail++ < 20) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); }    \
    } while (0)

int main(int argc, char **argv) {
    const int pictures = argc > 1 ? atoi(argv[1]) : 40000;
    static const float size[3] = {1.0f, 1.4f, 2.0f};
    static u8 flags[RJ_MAX_POLYS], flags_m[RJ_MAX_POLYS];
    static PvrHudInfo info, info_m;
    static PvrFrame f;
    u32 larger = 0, both = 0, collected = 0, once = 0, dimmed = 0, sprites = 0;
    for (int i = 0; i < pictures; i++) {
        make();
        memset(&f, 0, sizeof f);
        f.polys = g_polys; f.verts = g_mine; f.tri_poly = g_tri; f.ntris = 2u * g_npolys; f.frame_id = (u32)i + 1;
        f.regs[(0x005F813Cu - 0x005F8000u) >> 2] = (640 / 32 - 1) | (480 / 32 - 1) << 16; /* the picture: 640x480 */
        RjJob j;
        memset(&j, 0, sizeof j);
        j.f = &f; j.frame_w = 640; j.frame_h = 480;
        j.snap.menus = (int)rnd(2);
        j.dim = !j.snap.menus && rnd(3); /* in a level: some while the game loads, fades or begins, most in play */
        j.snap.in_level = j.dim;
        j.snap.lstate = rnd(3) ? 0xF : rnd(2) ? 4 : 0x16;
        j.snap.nextra = !j.snap.menus && !rnd(4) ? 1 + rnd(5) : 0; /* the field's rings, the progress bar's icon */
        j.hud_dark = rnd(2);
        j.hud = (int)rnd(3);
        j.hud_top = j.hud ? 1.0f : size[rnd(3)]; /* as the post sets it: larger only with the HUD on top */
        j.tgt.hud_flags = flags; j.tgt.hud_info = &info;
        const size_t nv = sizeof(PvrVert) * 6 * g_npolys;
        memcpy(g_mine, g_verts, nv);
        memcpy(g_model, g_verts, nv);
        memset(flags, 0xEE, sizeof flags); memset(flags_m, 0xEE, sizeof flags_m);
        memset(&info, 0xEE, sizeof info); memset(&info_m, 0xEE, sizeof info_m);

        /* the model: a classification of its own for each use */
        PvrFrame fm = f;
        fm.verts = g_model;
        u32 polys_m = 0, given_m = 0, st_m = j.hud_dark, dark_m = 0;
        const int bottom = j.hud || j.snap.menus || j.dim || j.snap.nextra, top = j.hud_top > 1.0f && f.ntris;
        if (bottom) {
            polys_m = pvr_hud_classify_snap(&fm, flags_m, RJ_MAX_POLYS, &info_m, &j.snap);
            if (j.dim) dark_m = pvr_hud_dark(&st_m, polys_m > 0, info_m.black, &j.snap);
            const u32 below = j.hud == 2 ? polys_m : 0; /* over the HUD's polygons the game's own fades are copied */
            if (j.hud == 2 || info_m.under || info_m.nsynth || dark_m || j.snap.nextra)
                given_m = given(flags_m, &info_m, below, below ? 0 : dark_m);
        }
        if (!j.dim) st_m = 0;
        dimmed += j.dim && dark_m && !j.hud;
        sprites += j.snap.nextra && !dark_m && j.hud != 2;
        if (top && pvr_hud_classify_snap(&fm, flags_m, RJ_MAX_POLYS, &info_m, &j.snap)) {
            PvrHudTop plan;
            pvr_hud_top_plan(g_model, g_tri, fm.ntris, flags_m, RJ_MAX_POLYS, 640.0f, 480.0f, j.hud_top, &plan);
            for (u32 v = 0; v < 6 * g_npolys; v++) pvr_hud_top_place(&plan, flags_m[v / 6], &g_model[v].x, &g_model[v].y);
        }

        RjResult r;
        memset(&r, 0xEE, sizeof r);
        g_calls = g_given = 0;
        const u8 *skip = hud_classify(&j, &r);
        hud_top_scale(&j, &r);
        CHECK(g_calls == (u32)(bottom || top), "picture %d (hud %d, menus %d, size %g): classified %u times", i, j.hud,
              j.snap.menus, j.hud_top, g_calls);
        CHECK(r.hud_polys == polys_m && !!skip == (j.hud && polys_m), "picture %d: %u HUD polygons, want %u", i, r.hud_polys, polys_m);
        CHECK(!memcmp(flags, flags_m, sizeof flags) && !memcmp(&info, &info_m, sizeof info), "picture %d: other flags or info", i);
        CHECK(g_given == given_m, "picture %d: the bottom screen's collector was given something else", i);
        CHECK(r.hud_dark == st_m, "picture %d: the darkness's memory is %u, want %u", i, r.hud_dark, st_m);
        CHECK(!memcmp(g_mine, g_model, nv), "picture %d (hud %d, menus %d, size %g): other vertices", i, j.hud, j.snap.menus, j.hud_top);
        larger += memcmp(g_mine, g_verts, nv) != 0;
        both += bottom && top && memcmp(g_mine, g_verts, nv);
        collected += given_m != 0;
        once += bottom && top;

        hud_classify(&j, &r); /* the verify mode's second build of the same frame */
        hud_top_scale(&j, &r);
        CHECK(!memcmp(g_mine, g_model, nv), "picture %d: the second build moved the HUD again", i);
    }
    CHECK(larger > (u32)pictures / 20 && both > (u32)pictures / 100 && collected > (u32)pictures / 20 && dimmed > (u32)pictures / 100 &&
          sprites > (u32)pictures / 100,
          "too few pictures reach the rules: %u with a larger HUD, %u of them for both uses, %u collected, %u dark below a HUD on "
          "top, %u with a sprite alone", larger, both, collected, dimmed, sprites);
    printf("hud_once_check: %d checks, %d failed (%d pictures: %u with a larger HUD, %u of them for both uses; %u that both uses "
           "want, classified once; %u dark below a HUD on top, %u with the bottom screen's own sprite alone)\n", g_checks, g_fail,
           pictures, larger, both, once, dimmed, sprites);
    return g_fail ? 1 : 0;
}

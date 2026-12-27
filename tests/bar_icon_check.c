/* Check of the progress bar's icon on the bottom screen (source/platform/3ds/pvr_c3d.c: hud_wanted, hud_classify,
 * hud_collect, hud_extra, hud_black, cut out unchanged by tests/cut_functions.py into bar_icon_frag.inc). Host only, no
 * game data.
 *
 * The bar of Sonic's and Tails' stages has their heads from the game's race bar; the others have their life icon, a sprite
 * of the HUD's that the HUD pass draws (bottom_info.h bottom_bar_marker). It belongs to the bar: it must stand there with
 * the HUD on the bottom screen, on the top screen and off. Until 0.5.1 it stood there only with the HUD on the bottom
 * screen, and the bar was empty with the HUD elsewhere.
 *
 * Pictures made here (HUD pieces in the corners, with and without a fade), every place of the HUD, with and without the
 * icon, light and dark, through the real classifier: the icon is drawn exactly once, at its place, before any black; with
 * the HUD elsewhere nothing of the HUD is drawn with it; without it nothing is drawn but the black. The content's hash
 * follows the icon, and the numbers of the HUD (a second, a ring) only where the HUD is. The two lines that ask for the
 * icon are read as text: with the bar, and only with it. tests/run.sh also builds copies with a fault, which must fail.
 * usage: bar_icon_check [REPOSITORY]   (default .). Exit code: 1 if any check failed. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/game/bottom_info.h"
#include "core/game/pvr_hud.h"

/* what the rest of pvr_hud.c links to; nothing here uses it */
u8 *g_ram;
int bottom_bar_marker(const StageProgress *sp, u32 *texid, s32 *x, s32 *y) { (void)sp, (void)texid, (void)x, (void)y; return 0; }
const StageProgress *stage_progress(void) { return NULL; }
int bottom_scene(s32 *level, s32 *act) { *level = *act = 0; return 0; }
const char *scene_level_name(u32 lv) { (void)lv; return NULL; }

/* ---- pvr_c3d.c's job, as far as these functions know it ---- */
#define RJ_MAX_POLYS 64u
#define HUD_MAX_BATCHES 64u
#define HUD_MAX_TRIS 256u
typedef struct Tex { int x; } Tex;
typedef struct { u32 first, count, isp, tsp, tcw; u8 list; int ofs; Tex *tex; } Batch;
typedef struct { PvrVert *hudv; Batch *hudb; u8 *hud_flags; PvrHudInfo *hud_info; int flush; } RjTarget;
typedef struct {
    u32 hud_polys, hud_nb, hud_nv, hud_w, hud_h, hud_fade_b, hud_under_nb, hud_race, hud_fit_mask, hud_dark, pt_ref;
    const char *hud_name;
    float hud_name_x, hud_name_y, hud_name_s;
    s32 hud_fit_level;
    float hud_fit_box[PVR_HUD_FIT_KINDS][4];
    u32 hud_key, hud_key_tex;
} RjResult;
typedef struct RjJob RjJob;
struct RjJob {
    const PvrFrame *f;
    PvrHudSnap snap;
    u32 frame_w, frame_h, hud_dark, s3d_cull_wb;
    int hud, dim, under_dim;
    RjTarget tgt;
    Tex *(*tex_poly)(const RjJob *j, u32 pi);
    Tex *(*tex_extra)(const RjJob *j, u32 i);
};
static Tex g_tex;
static Tex *tex_poly(const RjJob *j, u32 pi) { (void)j, (void)pi; return &g_tex; }
static Tex *tex_extra(const RjJob *j, u32 i) { (void)j, (void)i; return &g_tex; }
static void batch_gpu_state(Batch *b, u32 pt_ref) { (void)b, (void)pt_ref; }
static int s3d_cull_side(const PvrVert *v, u32 wb) { (void)v, (void)wb; return 0; }
static void rj_flush(RjResult *r, const void *p, size_t n, int own) { (void)r, (void)p, (void)n, (void)own; }
#include "bar_icon_frag.inc"

/* ---- the pictures ---- */
static u32 g_rng = 20261226u;
static u32 rnd(u32 n) {
    g_rng ^= g_rng << 13; g_rng ^= g_rng >> 17; g_rng ^= g_rng << 5;
    return g_rng % n;
}
static u32 g_npolys;
static PvrPoly g_polys[RJ_MAX_POLYS];
static PvrVert g_verts[RJ_MAX_POLYS * 6];
static u32 g_tri[RJ_MAX_POLYS * 2], g_order[RJ_MAX_POLYS * 2];
static void quad(f32 x0, f32 y0, f32 x1, f32 y1, f32 z, u32 col) {
    const u32 i = g_npolys++;
    g_polys[i] = (PvrPoly){.pcw = col == ~0u ? 0x828C0028u : 0x82840020u, .isp = col == ~0u ? 0x82000000u : 0xE4000000u,
                           .tsp = 0x94900000u, .tcw = 0x100u + rnd(4), .list = PVR_LIST_TRANS};
    for (int k = 0; k < 6; k++) {
        const int r = k == 1 || k == 3 || k == 5, b = k == 2 || k == 4 || k == 5;
        g_verts[6 * i + k] = (PvrVert){.x = r ? x1 : x0, .y = b ? y1 : y0, .z = z, .u = (f32)r, .v = (f32)b, .col = col};
    }
    g_tri[2 * i] = g_tri[2 * i + 1] = i;
}

static int g_fail, g_checks;
#define CHECK(cond, ...)                                                                                              \
    do {                                                                                                              \
        g_checks++;                                                                                                   \
        if (!(cond) && g_fail++ < 12) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); }    \
    } while (0)

static char *source(const char *root, const char *file) {
    char path[600];
    snprintf(path, sizeof path, "%s/%s", root, file);
    FILE *f = fopen(path, "rb");
    if (!f) { printf("FAIL cannot read %s\n", path); exit(1); }
    fseek(f, 0, SEEK_END);
    const long n = ftell(f);
    rewind(f);
    char *t = (char *)calloc(1, (size_t)n + 1);
    if (!t || fread(t, 1, (size_t)n, f) != (size_t)n) exit(1);
    fclose(f);
    return t;
}
static int count(const char *t, const char *what) {
    int n = 0;
    for (const char *p = t; (p = strstr(p, what)); p++) n++;
    return n;
}

#define ICON_TCW 0x08012345u /* a word that no other polygon here has */

int main(int argc, char **argv) {
    static u8 flags[RJ_MAX_POLYS];
    static PvrHudInfo info;
    static Batch hb[HUD_MAX_BATCHES];
    static PvrVert hv[HUD_MAX_TRIS * 3];
    static PvrFrame f;
    u32 seen[3] = {0, 0, 0}, blacks = 0, under_black = 0, with_hud = 0;
    for (int i = 0; i < 30000; i++) {
        g_npolys = 0;
        for (u32 n = rnd(6); n; n--) { /* TIME, rings, lives: the top left and the bottom left corner */
            const f32 y = rnd(2) ? 32.0f + 16.0f * (f32)rnd(3) : 400.0f, x = 16.0f * (f32)(1 + rnd(8));
            quad(x, y, x + 16.0f, y + 16.0f, 0.5f, ~0u);
        }
        const u32 fade = rnd(3) ? 0 : 8 + rnd(248);
        if (fade) quad(0, 0, 640, 480, 1.0f, fade << 24);
        memset(&f, 0, sizeof f);
        f.polys = g_polys; f.verts = g_verts; f.tri_poly = g_tri; f.ntris = 2u * g_npolys; f.frame_id = (u32)i + 1;
        for (u32 t = 0; t < f.ntris; t++) g_order[t] = t;
        f.order = g_order;
        f.n_trans = f.ntris;
        f.regs[(0x005F813Cu - 0x005F8000u) >> 2] = (640 / 32 - 1) | (480 / 32 - 1) << 16;
        RjJob j;
        memset(&j, 0, sizeof j);
        j.f = &f; j.frame_w = 640; j.frame_h = 480; j.under_dim = 100;
        j.tex_poly = tex_poly; j.tex_extra = tex_extra;
        j.dim = j.snap.in_level = 1;
        j.snap.lstate = 0xF;
        const int icon = rnd(3) != 0;
        const f32 x = (f32)rnd(289), y = 200.0f;
        if (icon) {
            j.snap.nextra = 1;
            j.snap.extra[0] = (PvrHudQuad){.x0 = x, .y0 = y, .x1 = x + 32, .y1 = y + 32, .u1 = 1, .v1 = 1, .col = ~0u,
                                           .isp = PVR_HUD_SPRITE_ISP, .tsp = 0x949184D2u, .tcw = ICON_TCW};
        }
        j.tgt = (RjTarget){hv, hb, flags, &info, 1};
        for (j.hud = 0; j.hud < 3; j.hud++) {
            RjResult r, r2;
            memset(&r, 0, sizeof r);
            hud_classify(&j, &r);
            u32 icons = 0, at = 0, black = ~0u, others = 0;
            for (u32 b = 0; b < r.hud_nb; b++) {
                if (hb[b].tcw == ICON_TCW) { icons++, at = b; continue; }
                if (b >= r.hud_fade_b) { black = black == ~0u ? b : black; continue; }
                others++;
            }
            CHECK(icons == (u32)icon, "picture %d, HUD mode %d: %u icons, want %d", i, j.hud, icons, icon);
            if (icons == 1 && icon) {
                const PvrVert *v = &hv[hb[at].first];
                CHECK(hb[at].count == 6 && v[0].x == 2 * x && v[0].y == 2 * y && v[5].x == 2 * x + 64 && v[5].y == 2 * y + 64,
                      "picture %d, HUD mode %d: the icon is at (%g,%g)-(%g,%g)", i, j.hud, v[0].x, v[0].y, v[5].x, v[5].y);
                CHECK(hb[at].tex == &g_tex && v[0].u == 0 && v[0].v == 0 && v[5].u == 1 && v[5].v == 1,
                      "picture %d, HUD mode %d: the icon without its picture, or turned", i, j.hud);
                CHECK(at < r.hud_fade_b, "picture %d, HUD mode %d: the icon lies over the black", i, j.hud);
                seen[j.hud]++;
                under_black += black != ~0u;
            }
            if (j.hud != 2) {
                CHECK(!others, "picture %d, HUD mode %d: %u pieces of the HUD on the bottom screen", i, j.hud, others);
                CHECK((black != ~0u) == (fade != 0), "picture %d, HUD mode %d: black %d with a fade of %u", i, j.hud,
                      black != ~0u, fade);
            } else with_hud += others > 0 && icon;
            blacks += black != ~0u;
            /* the redraw's hash: the HUD's numbers only where the HUD is, the icon's place everywhere */
            j.snap.vars[0]++;
            memset(&r2, 0, sizeof r2);
            hud_classify(&j, &r2);
            CHECK((r2.hud_key != r.hud_key) == (j.hud == 2 && r.hud_nv > 0), "picture %d, HUD mode %d: a second went by and the bottom "
                  "screen is drawn %s", i, j.hud, r2.hud_key != r.hud_key ? "again" : "not again");
            j.snap.vars[0]--;
            if (icon) {
                j.snap.extra[0].x0 += 1, j.snap.extra[0].x1 += 1;
                memset(&r2, 0, sizeof r2);
                hud_classify(&j, &r2);
                CHECK(r2.hud_key != r.hud_key, "picture %d, HUD mode %d: the icon moved and the bottom screen is not drawn again", i, j.hud);
                j.snap.extra[0].x0 = x, j.snap.extra[0].x1 = x + 32;
            }
        }
    }
    CHECK(seen[0] > 5000 && seen[1] > 5000 && seen[2] > 5000 && blacks > 5000 && under_black > 5000 && with_hud > 5000,
          "too few pictures: icons %u %u %u, black %u, both %u, beside the HUD %u", seen[0], seen[1], seen[2], blacks, under_black, with_hud);
    const char *root = argc > 1 ? argv[1] : ".";
    char *pvr = source(root, "source/platform/3ds/pvr_c3d.c"), *bot = source(root, "source/platform/3ds/bottom_c3d.c");
    CHECK(count(pvr, "pvr_hud_snapshot(&j->snap, f->frame_id, j->hud == 2 && g_cfg.bottom_rings, below && bottom_c3d_progress_on());") == 1 &&
          count(pvr, "pvr_hud_snapshot(") == 1 && count(pvr, "    if (j->hud || below || j->hud_top > 1.0f)\n") == 1,
          "pvr_c3d.c does not ask for the icon with the bar, in every place of the HUD");
    CHECK(count(bot, "\nint bottom_c3d_progress_on(void) { return g_bar_on; }\n") == 1 &&
          count(bot, "    if (g_bar_on) {\n        stage_progress_update();\n") == 1,
          "bottom_c3d.c: the icon is wanted while the bar's tracker does not run");
    printf("bar_icon_check: %d checks, %d failed (30000 pictures in the HUD's three places: the icon %u, %u and %u times, %u times "
           "under a fade's black)\n", g_checks, g_fail, seen[0], seen[1], seen[2], under_black);
    return g_fail ? 1 : 0;
}

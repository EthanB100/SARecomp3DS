/* Check of stereo 3D's class changes, looks and focus (host only, no game data). Standalone:
 *   clang -O2 -std=c11 -Wall -ffp-contract=off -Isource tests/s3d_look_check.c -o build/tests/s3d_look.exe
 *   build/tests/s3d_look.exe
 *
 * 1. The class changes (source/core/video/pvr_s3d.h, pvr_s3d_class_ex): the basic pvr_s3d_class gives what
 *    pvr_s3d_class_ex gives with the changes off, on random first triangles (the 3DS's call keeps its meaning); the
 *    Sky Chase cursor's exact 1/w on whole pixels is WORLD (SCREEN without the change), a neighbouring float is not
 *    affected; the Game Instruction modes 0x12 and 0x13 count as menus, other modes not; stereo_glow=2 sends the
 *    light's three elements to infinity in a sun level only (also when frame-wide), leaves the rings (other 1/w),
 *    non-additive layers, other texture sizes and untextured ones as glow 0, and the sun level list. The levels that
 *    are never shown in 3D (pvr_s3d_flat_place): the two of Sky Chase, and only while the game is in one.
 * 2. The looks (pvr_s3d_look.h): the kinds of scene from the game's state; A and K's Zc and P per kind; the keys;
 *    E's view depth and validity (behind the camera, not a unit direction, NaN, no player), its target and limits,
 *    the dead band, the time constant and the slew limit, cuts (depth ratio, camera move, level, kind, the menu
 *    closed), the one-post delay, the fallbacks and the pause.
 * 3. The focus (pvr_s3d_focus.h): the bins against -log2 in double, the triangle filter, Z_near, the target's pull
 *    and hysteresis, the controller (the nearest of the last four targets, snap on a key change and on a held jump,
 *    hold in the band, glide 0.03 log2 a field, an alternating near thing held steady, back to the fixed glass
 *    outside dynamic pictures, hold while paused), the dynamic test (Station Square's dialogue is not dynamic).
 * Exit code: 1 if any check failed. */
#include "core/video/pvr_s3d.h"
#include "core/video/pvr_s3d_look.h"
#include "core/video/pvr_s3d_focus.h"
#include "core/natives/offscreen.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int g_fail, g_checks;
#define CHECK(cond, ...) \
    do { \
        g_checks++; \
        if (!(cond)) { \
            g_fail++; \
            printf("FAIL: " __VA_ARGS__); \
            printf("\n"); \
        } \
    } while (0)

static u32 g_rng = 777u;
static u32 rnd(void) {
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return g_rng;
}
static f32 bitsf(u32 u) {
    union { u32 u; f32 f; } b;
    b.u = u;
    return b.f;
}

#define TSP_ADD64 (0x84000000u | 0x1Bu)
#define TSP_ADD32 (0x84000000u | 0x12u)
#define ISP_TEX (1u << 25)

static void tri(PvrVert *v, f32 x0, f32 y0, f32 x1, f32 y1, f32 z) {
    memset(v, 0, 3 * sizeof *v);
    v[0].x = x0, v[0].y = y0, v[1].x = x1, v[1].y = y0, v[2].x = x0, v[2].y = y1;
    v[0].z = v[1].z = v[2].z = z;
}

static void check_classes(void) {
    /* the basic call = the new rule with the changes off */
    int diff = 0;
    for (int it = 0; it < 300000; it++) {
        PvrVert v[3];
        static const f32 zs[] = {1e-5f, 1e-4f, 1.0001e-4f, 0.001f, 0.0067f, 0.02f, 0.03f, 0.1f, 0.2999f, 0.3f, 0.5f, 1.0f};
        f32 z = zs[rnd() % 12];
        for (int k = 0; k < 3; k++) {
            v[k].x = (rnd() & 1) ? (f32)(rnd() % 700) : (f32)(rnd() % 70000) / 100.0f;
            v[k].y = (rnd() & 1) ? (f32)(rnd() % 500) : (f32)(rnd() % 50000) / 100.0f;
            v[k].z = (rnd() % 8) ? z : z * 1.01f;
        }
        u32 tsp = rnd(), isp = rnd();
        int menus = rnd() & 1, glow = rnd() % 3;
        f32 zn = pvr_s3d_zn((rnd() % 3) * 0.25f, 50.0f), fw = (rnd() & 1) ? 640.0f : 320.0f;
        PvrS3dClassIn in = {menus, zn, fw, glow ? 1 : 0, (int)(rnd() & 1), 0};
        if (pvr_s3d_class(v, tsp, menus, zn, fw, glow) != pvr_s3d_class_ex(v, isp, tsp, &in)) diff++;
    }
    CHECK(diff == 0, "the basic pvr_s3d_class differs from pvr_s3d_class_ex without the changes in %d cases", diff);
    PvrVert v[3];
    PvrS3dClassIn in = {0, pvr_s3d_zn(0.0f, 50.0f), 640.0f, 0, 0, 1};
    /* the cursor: whole pixels at 1/150 */
    tri(v, 48, 48, 112, 112, bitsf(PVR_S3D_CURSOR_ZBITS));
    CHECK(pvr_s3d_class_ex(v, 0, 0x24000000u, &in) == PVR_S3D_CURSOR_CLASS, "the cursor at rest: not the cursor's class");
    in.cursor = 0;
    CHECK(pvr_s3d_class_ex(v, 0, 0x24000000u, &in) == PVR_S3D_SCREEN, "the cursor without the change: not SCREEN");
    in.cursor = 1;
    tri(v, 48, 48, 112, 112, bitsf(PVR_S3D_CURSOR_ZBITS + 1));
    CHECK(pvr_s3d_class_ex(v, 0, 0x24000000u, &in) == PVR_S3D_SCREEN, "a neighbouring 1/w on whole pixels: not SCREEN");
    tri(v, 48.5f, 48, 112, 112, bitsf(PVR_S3D_CURSOR_ZBITS));
    CHECK(pvr_s3d_class_ex(v, 0, 0x24000000u, &in) == PVR_S3D_WORLD, "the cursor moving: not WORLD");
    /* the menus */
    CHECK(pvr_s3d_menus(1, 4) && pvr_s3d_menus(0, 0x12) && pvr_s3d_menus(0, 0x13) && !pvr_s3d_menus(0, 0x11) &&
          !pvr_s3d_menus(0, 4) && !pvr_s3d_menus(0, 0x14), "the menus flag");
    tri(v, 10.5f, 10.5f, 100.5f, 50.5f, 1.0f / 96.0f);
    in.menus = pvr_s3d_menus(0, 0x13);
    CHECK(pvr_s3d_class_ex(v, 0, 0x94000000u, &in) == PVR_S3D_SCREEN, "a Game Instruction page's text: not SCREEN");
    in.menus = pvr_s3d_menus(0, 5);
    CHECK(pvr_s3d_class_ex(v, 0, 0x94000000u, &in) == PVR_S3D_WORLD, "the same in a field: not WORLD");
    in.menus = 0;
    /* the sun */
    CHECK(pvr_s3d_sun_level(1) && pvr_s3d_sun_level(2) && pvr_s3d_sun_level(36) && !pvr_s3d_sun_level(5) &&
          !pvr_s3d_sun_level(8) && !pvr_s3d_sun_level(15) && !pvr_s3d_sun_level(16) && !pvr_s3d_sun_level(17) &&
          !pvr_s3d_sun_level(9) && !pvr_s3d_sun_level(70), "the sun levels");
    CHECK(pvr_s3d_sun_at(1, -1) && !pvr_s3d_sun_at(1, 0x31) && !pvr_s3d_sun_at(5, -1), "the sun outside events only");
    /* no 3D in Sky Chase: every game mode and level number; the menus after it (modes 0xA, 0xB) are in 3D again */
    {
        int bad = 0;
        for (u32 mode = 0; mode < 32; mode++)
            for (u32 lv = 0; lv < 0x10000; lv++) {
                const int want = (lv == 36 || lv == 37) && (mode == 4 || mode == 5 || mode == 9);
                if (pvr_s3d_flat_place(mode, lv) != want) bad++;
            }
        CHECK(!bad, "the levels without 3D: %d of 32 x 65536 wrong", bad);
    }
    in.glow = 2, in.sun = 1;
    static const u32 lz[3] = {PVR_S3D_SUN_Z1, PVR_S3D_SUN_Z2, PVR_S3D_SUN_DISC};
    for (int k = 0; k < 3; k++) {
        tri(v, 300, 200, 364, 264, bitsf(lz[k]));
        u32 tsp = k ? TSP_ADD64 : TSP_ADD32;
        CHECK(pvr_s3d_class_ex(v, ISP_TEX, tsp, &in) == PVR_S3D_FAR, "light element %d: not FAR", k);
        tri(v, 0, 0, 640, 480, bitsf(lz[k]));
        CHECK(pvr_s3d_class_ex(v, ISP_TEX, tsp, &in) == PVR_S3D_FAR, "light element %d frame-wide: not FAR", k);
        tri(v, 300, 200, 364, 264, bitsf(lz[k]));
        in.sun = 0;
        CHECK(pvr_s3d_class_ex(v, ISP_TEX, tsp, &in) == PVR_S3D_SCREEN, "light element %d outside a sun level", k);
        in.sun = 1;
        CHECK(pvr_s3d_class_ex(v, ISP_TEX, tsp & ~0x04000000u, &in) == PVR_S3D_FRONT, "element %d not additive", k);
    }
    tri(v, 300, 200, 364, 264, bitsf(PVR_S3D_SUN_Z2));
    CHECK(pvr_s3d_class_ex(v, 0, TSP_ADD64, &in) == PVR_S3D_SCREEN, "an untextured flash at 1.0: not SCREEN");
    CHECK(pvr_s3d_class_ex(v, ISP_TEX, TSP_ADD32, &in) == PVR_S3D_SCREEN, "a 32x32 texture at 1.0: not SCREEN");
    CHECK(pvr_s3d_class_ex(v, ISP_TEX, 0x24000000u | 0x1Bu, &in) == PVR_S3D_FRONT, "ONE/ONE at 1.0: not FRONT");
    tri(v, 300, 200, 364, 264, 1.0f / 1.3f); /* a ring */
    CHECK(pvr_s3d_class_ex(v, ISP_TEX, TSP_ADD64, &in) == PVR_S3D_SCREEN, "a ring: not SCREEN with glow 2");
    in.glow = 1;
    CHECK(pvr_s3d_class_ex(v, ISP_TEX, TSP_ADD64, &in) == PVR_S3D_FAR, "a ring: not FAR with glow 1");
}

static PvrS3dPost post(u32 mode, u32 ls, u32 lv) {
    PvrS3dPost p;
    memset(&p, 0, sizeof p);
    p.mode = mode, p.ls = ls, p.lv = lv, p.ev = -1, p.ctrl = 1, p.p1 = 1;
    p.cam_ok = 1, p.player_ok = 1;
    p.dir[2] = 1.0f;
    p.pos[2] = 80.0f;
    p.dt = 0.05f;
    return p;
}

static void check_looks(void) {
    PvrS3dLookCfg c;
    pvr_s3d_look_defaults(&c);
    PvrS3dPost p = post(4, 0xF, 1);
    CHECK(pvr_s3d_kind(&p) == PVR_S3D_KIND_STAGE, "Emerald Coast: not a stage");
    p.lv = 15; CHECK(pvr_s3d_kind(&p) == PVR_S3D_KIND_BOSS, "Chaos 0: not a boss");
    p.mode = 5, p.lv = 26; CHECK(pvr_s3d_kind(&p) == PVR_S3D_KIND_FIELD, "Station Square: not a field");
    p.results = 1; CHECK(pvr_s3d_kind(&p) == PVR_S3D_KIND_FIELD, "field dialogue: not the field");
    p.mode = 4, p.lv = 1; CHECK(pvr_s3d_kind(&p) == PVR_S3D_KIND_RESULTS, "a results screen: not results");
    p.results = 0, p.lv = 39; CHECK(pvr_s3d_kind(&p) == PVR_S3D_KIND_GARDEN, "a garden");
    p.lv = 36; CHECK(pvr_s3d_kind(&p) == PVR_S3D_KIND_SUBGAME, "Sky Chase");
    p.lv = 38; CHECK(pvr_s3d_kind(&p) == PVR_S3D_KIND_SANDHILL, "Sand Hill");
    p.lv = 1, p.ls = 0x10; CHECK(pvr_s3d_kind(&p) == PVR_S3D_KIND_PAUSE, "paused");
    p.ls = 0xF, p.ev = 0x30; CHECK(pvr_s3d_kind(&p) == PVR_S3D_KIND_CUTSCENE, "an event");
    p.ev = -1, p.ctrl = 0; CHECK(pvr_s3d_kind(&p) == PVR_S3D_KIND_CUTSCENE, "a boss intro");
    p.ctrl = 1, p.menus = 1; CHECK(pvr_s3d_kind(&p) == PVR_S3D_KIND_MENUS, "the menus");
    p.menus = 0, p.mode = 0x10; CHECK(pvr_s3d_kind(&p) == PVR_S3D_KIND_OTHER, "a story start");
    p.mode = 4, p.movie = 1; CHECK(pvr_s3d_kind(&p) == PVR_S3D_KIND_OTHER, "a movie");
    /* A and K */
    PvrS3dLookState st;
    memset(&st, 0, sizeof st);
    static const struct { u32 mode, ls, lv; int menus; f32 a, k; } tab[] = {
#define CASE(...) {__VA_ARGS__}
        CASE(4, 0xF, 1, 0, 50, 30),     /* a stage */
        CASE(5, 0xF, 33, 0, 50, 30),    /* a field */
        CASE(4, 0xF, 16, 0, 50, 20),    /* a boss */
        CASE(5, 0xF, 40, 0, 50, 20),    /* a garden */
        CASE(4, 0xF, 37, 0, 50, 45),    /* Sky Chase act 2 */
        CASE(4, 0xF, 38, 0, 50, 30),    /* Sand Hill */
        CASE(4, 0x10, 5, 0, 50, 20),    /* paused */
        CASE(0xA, 0x15, 0, 1, 40, 40),  /* the menus */
        CASE(4, 0x15, 3, 0, 50, 30),    /* a level loading: the level's kind */
        CASE(1, 0, 0, 0, 50, 50)};      /* the SEGA logo */
#undef CASE
    for (unsigned i = 0; i < sizeof tab / sizeof tab[0]; i++) {
        PvrS3dPost q = post(tab[i].mode, tab[i].ls, tab[i].lv);
        q.menus = tab[i].menus;
        c.look = PVR_S3D_LOOK_A;
        PvrS3dLook o = pvr_s3d_look(&c, &q, &st);
        CHECK(o.zc == tab[i].a && o.pop == 0.0f, "A, case %u: Zc %g P %g", i, o.zc, o.pop);
        c.look = PVR_S3D_LOOK_K;
        o = pvr_s3d_look(&c, &q, &st);
        CHECK(o.zc == tab[i].k && o.pop == 0.0f, "K, case %u: Zc %g, want %g", i, o.zc, tab[i].k);
    }
    /* keys */
    CHECK(pvr_s3d_look_key(&c, "stereo_k_stage", "25") && c.k_zc[PVR_S3D_KIND_STAGE] == 25.0f, "key stereo_k_stage");
    CHECK(pvr_s3d_look_key(&c, "stereo_k_cutscene", "12") && c.k_zc[PVR_S3D_KIND_CUTSCENE] == 12.0f, "key stereo_k_cutscene");
    CHECK(pvr_s3d_look_key(&c, "stereo_look", "2") && c.look == PVR_S3D_LOOK_E, "key stereo_look");
    CHECK(pvr_s3d_look_key(&c, "stereo_e_frac", "55") && fabsf(c.e_frac - 0.55f) < 1e-6f, "key stereo_e_frac");
    CHECK(pvr_s3d_look_key(&c, "stereo_pop", "25") && c.pop == 0.25f, "key stereo_pop");
    CHECK(!pvr_s3d_look_key(&c, "stereo_k_nothing", "1") && !pvr_s3d_look_key(&c, "stereo_zz", "1") &&
          !pvr_s3d_look_key(&c, "stereo_look", "x"), "unknown keys taken");
    /* the pop-outs held to 0.5 (the cut's knee and the shader's agree); no Zc of 0 from a fraction or a bound */
    CHECK(pvr_s3d_look_key(&c, "stereo_pop", "75") && c.pop == PVR_S3D_POP_MAX, "stereo_pop 75 not held: %g", c.pop);
    CHECK(pvr_s3d_look_key(&c, "stereo_e_pop", "90") && c.e_pop == PVR_S3D_POP_MAX, "stereo_e_pop 90 not held: %g", c.e_pop);
    CHECK(!pvr_s3d_look_key(&c, "stereo_e_frac", "0") && fabsf(c.e_frac - 0.55f) < 1e-6f, "stereo_e_frac 0 taken");
    CHECK(!pvr_s3d_look_key(&c, "stereo_e_min", "0") && !pvr_s3d_look_key(&c, "stereo_e_max", "-5") &&
          !pvr_s3d_look_key(&c, "stereo_e_dmax", "0"), "a bound of 0 or less taken");
    /* the filter's keys: no negative time, band or move, no slew or time step of 0, no cut ratio under 100% */
    {
        PvrS3dLookCfg k0 = c;
        CHECK(!pvr_s3d_look_key(&c, "stereo_e_ms", "-1") && !pvr_s3d_look_key(&c, "stereo_e_slew", "0") &&
              !pvr_s3d_look_key(&c, "stereo_e_slew", "-140") && !pvr_s3d_look_key(&c, "stereo_e_band", "-1") &&
              !pvr_s3d_look_key(&c, "stereo_e_cut", "99") && !pvr_s3d_look_key(&c, "stereo_e_cut", "-160") &&
              !pvr_s3d_look_key(&c, "stereo_e_dtcap", "0") && !pvr_s3d_look_key(&c, "stereo_e_cutmove", "-1") &&
              !pvr_s3d_look_key(&c, "stereo_e_cutmovek", "-1") && memcmp(&k0, &c, sizeof c) == 0,
              "a filter key out of range taken");
        CHECK(pvr_s3d_look_key(&c, "stereo_e_ms", "0") && c.e_tc == 0.0f && pvr_s3d_look_key(&c, "stereo_e_cut", "100") &&
              c.e_cut_ratio == 1.0f && pvr_s3d_look_key(&c, "stereo_e_slew", "70") && fabsf(c.e_slew - 0.7f) < 1e-6f,
              "a filter key in range refused");
        c = k0;
    }
    /* the four values that had no key */
    CHECK(pvr_s3d_look_key(&c, "stereo_e_dtcap", "100") && fabsf(c.e_dt_cap - 0.1f) < 1e-6f &&
          pvr_s3d_look_key(&c, "stereo_e_cutmove", "55") && c.e_cut_move == 55.0f &&
          pvr_s3d_look_key(&c, "stereo_e_cutmovek", "45") && fabsf(c.e_cut_movek - 0.45f) < 1e-6f &&
          pvr_s3d_look_key(&c, "stereo_e_dmax", "5000") && c.e_dmax == 5000.0f, "the keys e_dtcap, e_cutmove(k), e_dmax");
    /* a look's P is at most PVR_S3D_POP_MAX even when the configuration says more */
    c.look = PVR_S3D_LOOK_A, c.pop = 0.9f;
    {
        PvrS3dPost q0 = post(4, 0xF, 1);
        PvrS3dLookState s0;
        memset(&s0, 0, sizeof s0);
        CHECK(pvr_s3d_look(&c, &q0, &s0).pop == PVR_S3D_POP_MAX, "A with P 0.9 not held to 0.5");
    }
    /* the defaults: A on the PC (the basic picture), K for the 3DS builds; an explicit stereo_look=0 wins */
    pvr_s3d_look_defaults(&c);
    CHECK(c.look == PVR_S3D_LOOK_A && PVR_S3D_LOOK_DEFAULT_3DS == PVR_S3D_LOOK_K, "the defaults: look %d", c.look);
    c.look = PVR_S3D_LOOK_DEFAULT_3DS;
    CHECK(pvr_s3d_look_key(&c, "stereo_look", "0") && c.look == PVR_S3D_LOOK_A, "stereo_look=0 over the 3DS default");
    pvr_s3d_look_defaults(&c);
    c.look = PVR_S3D_LOOK_E;
    /* E: valid depth; the first read waits for a second that agrees, then snaps to 0.70 D */
    memset(&st, 0, sizeof st);
    p = post(4, 0xF, 1);
    PvrS3dLook o = pvr_s3d_look(&c, &p, &st);
    CHECK(!o.focus && o.zc == 50.0f && o.pop == 0.25f, "E first read: Zc %g, want the fallback 50", o.zc);
    o = pvr_s3d_look(&c, &p, &st);
    CHECK(o.focus && fabsf(o.zc - 56.0f) < 0.01f && o.pop == 0.25f, "E second read: Zc %g, want 56", o.zc);
    /* a stale read after a load: invalid, then a far-off read, then the real one: the far one is never shown */
    {
        PvrS3dLookState s1;
        memset(&s1, 0, sizeof s1);
        PvrS3dPost a = post(4, 0xF, 1), b;
        a.player_ok = 0;
        pvr_s3d_look(&c, &a, &s1);
        b = post(4, 0xF, 1);
        b.pos[2] = 1000.0f; /* stale: 0.7 D = 700, held to 100 */
        PvrS3dLook o1 = pvr_s3d_look(&c, &b, &s1);
        b.pos[2] = 80.0f;   /* the real depth: a cut against the stale read */
        PvrS3dLook o2 = pvr_s3d_look(&c, &b, &s1);
        PvrS3dLook o3 = pvr_s3d_look(&c, &b, &s1);
        CHECK(o1.zc == 50.0f && o2.zc == 50.0f && fabsf(o3.zc - 56.0f) < 0.01f && o3.focus,
              "E after a stale read: Zc %g %g %g, want 50 50 56", o1.zc, o2.zc, o3.zc);
    }
    /* behind the camera, not unit, NaN, no player */
    PvrS3dPost q = p;
    q.pos[2] = -5.0f; CHECK(pvr_s3d_view_depth(&c, &q) == 0.0f, "E: behind the camera taken");
    q = p; q.dir[2] = 2.0f; CHECK(pvr_s3d_view_depth(&c, &q) == 0.0f, "E: a direction that is not a unit vector taken");
    q = p; q.cam[0] = NAN; CHECK(pvr_s3d_view_depth(&c, &q) == 0.0f, "E: NaN taken");
    q = p; q.player_ok = 0; CHECK(pvr_s3d_view_depth(&c, &q) == 0.0f, "E: no player taken");
    q = p; q.pos[0] = 300.0f; CHECK(fabsf(pvr_s3d_view_depth(&c, &q) - 80.0f) < 1e-4f, "E: the depth is not along the view");
    /* the delay: a gradual change shows one post later; the time constant and the slew limit */
    memset(&st, 0, sizeof st);
    p.pos[2] = 80.0f;
    pvr_s3d_look(&c, &p, &st);                 /* 56 */
    p.pos[2] = 100.0f;                          /* target 70 */
    o = pvr_s3d_look(&c, &p, &st);
    CHECK(fabsf(o.zc - 56.0f) < 0.01f, "E: the new depth used at once (delay): Zc %g", o.zc);
    o = pvr_s3d_look(&c, &p, &st);
    f32 want = expf(logf(56.0f) + (logf(70.0f) - logf(56.0f)) * (1.0f - expf(-0.05f / 0.5f)));
    if (want > 56.0f * expf(1.4f * 0.05f)) want = 56.0f * expf(1.4f * 0.05f);
    CHECK(fabsf(o.zc - want) < 0.01f, "E: one step of the filter: Zc %g, want %g", o.zc, want);
    for (int i = 0; i < 200; i++) o = pvr_s3d_look(&c, &p, &st);
    CHECK(fabsf(logf(o.zc / 70.0f)) <= c.e_band + 1e-4f, "E: settled at %g, want 70 within the band", o.zc);
    /* the slew limit: a big target change without a cut */
    memset(&st, 0, sizeof st);
    c.e_cut_ratio = 1e9f, c.e_cut_move = 1e9f;
    p.pos[2] = 20.0f;
    pvr_s3d_look(&c, &p, &st);
    pvr_s3d_look(&c, &p, &st);                 /* 14 */
    p.pos[2] = 140.0f;                          /* 98 */
    pvr_s3d_look(&c, &p, &st);
    p.dt = 0.25f;
    o = pvr_s3d_look(&c, &p, &st);
    CHECK(fabsf(logf(o.zc / 14.0f) - 1.4f * 0.25f) < 1e-3f, "E: the slew limit: Zc %g, want %g", o.zc, 14.0f * expf(0.35f));
    pvr_s3d_look_defaults(&c);
    c.look = PVR_S3D_LOOK_E;
    /* the dead band */
    memset(&st, 0, sizeof st);
    p = post(4, 0xF, 1);
    pvr_s3d_look(&c, &p, &st);
    p.pos[2] = 81.5f;                           /* 1.9%: inside the band */
    pvr_s3d_look(&c, &p, &st);
    o = pvr_s3d_look(&c, &p, &st);
    CHECK(fabsf(o.zc - 56.0f) < 0.001f, "E: moved inside the dead band: %g", o.zc);
    /* a cut by the depth ratio: lands one post later, at once */
    p.pos[2] = 200.0f;
    o = pvr_s3d_look(&c, &p, &st);
    CHECK(fabsf(o.zc - 56.0f) < 0.001f && !o.cut, "E: the cut a post early: %g", o.zc);
    o = pvr_s3d_look(&c, &p, &st);
    CHECK(fabsf(o.zc - 100.0f) < 0.01f && o.cut, "E: the cut: %g (cut %d), want 100 (the cap)", o.zc, o.cut);
    /* a cut by the camera moving more than max(40, 0.6 D) = 60 at D 100; 50 is not one */
    for (int mv = 0; mv < 2; mv++) {
        memset(&st, 0, sizeof st);
        p = post(4, 0xF, 1);
        p.pos[2] = 100.0f;
        pvr_s3d_look(&c, &p, &st);
        pvr_s3d_look(&c, &p, &st);
        p.cam[2] = mv ? 70.0f : 50.0f, p.pos[2] = p.cam[2] + 100.0f;
        pvr_s3d_look(&c, &p, &st);
        o = pvr_s3d_look(&c, &p, &st);
        CHECK(o.cut == mv, "E: a camera move of %d: cut %d", mv ? 70 : 50, o.cut);
    }
    /* not following: menus -> 40, cutscene -> A, pause holds, back in play snaps */
    memset(&st, 0, sizeof st);
    p = post(4, 0xF, 1);
    pvr_s3d_look(&c, &p, &st);
    pvr_s3d_look(&c, &p, &st);
    q = p; q.ls = 0x10;
    o = pvr_s3d_look(&c, &q, &st);
    CHECK(fabsf(o.zc - 56.0f) < 0.01f, "E: the pause did not hold: %g", o.zc);
    q = p; q.ev = 0x30;
    o = pvr_s3d_look(&c, &q, &st);
    CHECK(o.zc == 50.0f && o.pop == 0.0f && !o.focus, "E in an event: Zc %g P %g", o.zc, o.pop);
    q = p; q.menus = 1;
    o = pvr_s3d_look(&c, &q, &st);
    CHECK(o.zc == 40.0f, "E in the menus: Zc %g", o.zc);
    p.pos[2] = 30.0f;
    o = pvr_s3d_look(&c, &p, &st);
    CHECK(o.zc == 50.0f, "E back in play, first read: Zc %g, want the fallback 50", o.zc);
    o = pvr_s3d_look(&c, &p, &st);
    CHECK(fabsf(o.zc - 21.0f) < 0.01f, "E back in play: Zc %g, want 21 at the second read", o.zc);
    q = p; q.player_ok = 0;
    o = pvr_s3d_look(&c, &q, &st);
    o = pvr_s3d_look(&c, &q, &st);
    CHECK(o.zc == 50.0f && o.pop == 0.25f && !o.focus, "E with no player: Zc %g P %g", o.zc, o.pop);
    /* a pause and back: the glass held through the pause, then taken up again with no picture at the fallback and
     * no jump (the first picture after the pause shows the last read before it, then the filter glides) */
    {
        PvrS3dLookState s2;
        memset(&s2, 0, sizeof s2);
        PvrS3dPost a = post(4, 0xF, 1), pz;
        a.pos[2] = 80.0f;                                    /* 56 */
        for (int i = 0; i < 4; i++) pvr_s3d_look(&c, &a, &s2);
        pz = a;
        pz.ls = 0x10;
        pz.ctrl = 0;
        pz.cam[2] = 5.0f;                                    /* the pause menu's camera may move: not read */
        f32 zmin = 1e9f, zmax = 0.0f;
        int nofocus = 0;
        for (int i = 0; i < 30; i++) {
            PvrS3dLook ol = pvr_s3d_look(&c, &pz, &s2);
            if (ol.zc < zmin) zmin = ol.zc;
            if (ol.zc > zmax) zmax = ol.zc;
            nofocus += !ol.focus;
        }
        CHECK(fabsf(zmin - 56.0f) < 0.01f && fabsf(zmax - 56.0f) < 0.01f && !nofocus, "E paused: Zc %g..%g, %d without focus", zmin, zmax, nofocus);
        a.pos[2] = 84.0f;                                    /* he moved a little while the game resumed: target 58.8 */
        PvrS3dLook u1 = pvr_s3d_look(&c, &a, &s2);
        PvrS3dLook u2 = pvr_s3d_look(&c, &a, &s2);
        PvrS3dLook u3 = pvr_s3d_look(&c, &a, &s2);
        CHECK(u1.focus && fabsf(u1.zc - 56.0f) < 0.01f && !u1.cut, "E after the pause, first picture: Zc %g focus %d cut %d, want 56",
              u1.zc, u1.focus, u1.cut);
        CHECK(u2.focus && !u2.cut && !u3.cut && u2.zc >= 56.0f - 0.01f && u3.zc >= u2.zc && u3.zc < 58.8f,
              "E after the pause: Zc %g %g (cut %d %d), want a glide from 56 towards 58.8", u2.zc, u3.zc, u2.cut, u3.cut);
        /* the old behaviour (a pause cleared the reads) put the first picture at the fallback 50: */
        CHECK(u1.zc != 50.0f, "E after the pause: the fallback picture is back");
        /* a pause while nothing followed (no valid read yet): the pause shows A's Zc and P, as before */
        memset(&s2, 0, sizeof s2);
        PvrS3dLook ol = pvr_s3d_look(&c, &pz, &s2);
        CHECK(ol.zc == 50.0f && ol.pop == 0.0f && !ol.focus, "E paused with nothing held: Zc %g P %g", ol.zc, ol.pop);
        /* a pause in play with nothing held (no valid read: the player not found): P stays play's (E's), so the
         * frame in front does not come and go with the pause */
        memset(&s2, 0, sizeof s2);
        PvrS3dPost nq = a, nz;
        nq.player_ok = 0;
        PvrS3dLook np1 = pvr_s3d_look(&c, &nq, &s2), np2 = pvr_s3d_look(&c, &nq, &s2);
        nz = nq;
        nz.ls = 0x10;
        nz.ctrl = 0;
        PvrS3dLook nzl = pvr_s3d_look(&c, &nz, &s2), nb = pvr_s3d_look(&c, &nq, &s2);
        CHECK(np1.pop > 0.0f && np2.pop == np1.pop && nzl.pop == np1.pop && nb.pop == np1.pop && nzl.zc == 50.0f && !nzl.focus,
              "E paused in play with nothing held: P %g %g, paused %g (Zc %g), after %g", np1.pop, np2.pop, nzl.pop, nzl.zc,
              nb.pop);
        /* a level change during the pause is still a cut after it */
        memset(&s2, 0, sizeof s2);
        for (int i = 0; i < 4; i++) pvr_s3d_look(&c, &a, &s2);
        for (int i = 0; i < 5; i++) pvr_s3d_look(&c, &pz, &s2);
        PvrS3dPost b = a;
        b.lv = 2, b.pos[2] = 30.0f;
        PvrS3dLook v1 = pvr_s3d_look(&c, &b, &s2);
        PvrS3dLook v2 = pvr_s3d_look(&c, &b, &s2);
        PvrS3dLook v3 = pvr_s3d_look(&c, &b, &s2);
        CHECK(v3.focus && fabsf(v3.zc - 21.0f) < 0.01f, "E after a pause and a level change: Zc %g %g %g, want 21 at the end",
              v1.zc, v2.zc, v3.zc);
    }
    /* the app's menu closed: a cut */
    memset(&st, 0, sizeof st);
    p = post(4, 0xF, 1);
    pvr_s3d_look(&c, &p, &st);
    pvr_s3d_look(&c, &p, &st);
    p.pos[2] = 90.0f, p.resumed = 1;
    pvr_s3d_look(&c, &p, &st);
    p.resumed = 0;
    o = pvr_s3d_look(&c, &p, &st);
    CHECK(fabsf(o.zc - 63.0f) < 0.01f && o.cut, "E: the menu closed: Zc %g cut %d", o.zc, o.cut);
}

static void check_focus(void) {
    int bad = 0;
    for (int it = 0; it < 200000; it++) {
        f32 z = (f32)pow(2.0, -12.0 * ((rnd() & 0xFFFFFF) / 16777216.0));
        int b = pvr_s3d_focus_bin(z);
        double e = floor(-log2((double)z) * 6.0);
        double frac = -log2((double)z) * 6.0 - e;
        if (z >= 1.0f || z <= 0.000244140625f) { if (b != -1) bad++; continue; }
        if (b != (int)e && frac > 1e-5 && frac < 1 - 1e-5) bad++;
    }
    CHECK(bad == 0, "focus bins: %d of 200,000 differ from floor(-6 log2 z)", bad);
    CHECK(pvr_s3d_focus_bin(1.0f) == -1 && pvr_s3d_focus_bin(0.0f) == -1 && pvr_s3d_focus_bin(NAN) == -1, "focus bin range");
    PvrS3dFocusHist h;
    pvr_s3d_focus_clear(&h);
    PvrVert v[3];
    memset(v, 0, sizeof v);
    /* a compact triangle 60 px a side at about 10 units */
    v[0].x = 300, v[0].y = 200, v[0].z = 0.1f;
    v[1].x = 360, v[1].y = 200, v[1].z = 0.11f;
    v[2].x = 300, v[2].y = 260, v[2].z = 0.105f;
    for (int k = 0; k < 3; k++) v[k].col = 0xFF000000u;
    pvr_s3d_focus_tri(&h, v, PVR_LIST_OPAQUE, 0x94000000u, 640, 480, 1.0f);
    CHECK(h.n == 1, "focus: a compact triangle not counted");
    pvr_s3d_focus_tri(&h, v, PVR_LIST_OPAQUE, 0x84000000u, 640, 480, 1.0f);
    CHECK(h.n == 1, "focus: an additive triangle counted");
    for (int k = 0; k < 3; k++) v[k].col = 0x30000000u;
    pvr_s3d_focus_tri(&h, v, PVR_LIST_TRANS, 0x94000000u, 640, 480, 1.0f);
    CHECK(h.n == 1, "focus: a faint translucent triangle counted");
    v[2].z = 0.5f;
    pvr_s3d_focus_tri(&h, v, PVR_LIST_OPAQUE, 0x94000000u, 640, 480, 1.0f);
    CHECK(h.n == 1, "focus: a floor running to the camera counted");
    v[0].z = v[1].z = v[2].z = 0.1f;
    pvr_s3d_focus_tri(&h, v, PVR_LIST_OPAQUE, 0x94000000u, 640, 480, 1.0f);
    CHECK(h.n == 1, "focus: a billboard counted");
    /* Z_near: 4% of 640 x 480 = 12,288 px at 10 units */
    pvr_s3d_focus_clear(&h);
    int b10 = pvr_s3d_focus_bin(0.1f);
    h.a[b10] = 12288.0f;
    f32 zn = pvr_s3d_focus_znear(&h, 640, 480);
    CHECK(zn > 9.0f && zn < 11.3f, "focus: Z_near %g, want about 10", zn);
    h.a[b10] = 12000.0f;
    CHECK(pvr_s3d_focus_znear(&h, 640, 480) == 0.0f, "focus: Z_near found under 4%%");
    /* target */
    CHECK(pvr_s3d_focus_target(10.0f, 50.0f, 0) == 9.5f, "focus target 10 -> 9.5");
    CHECK(pvr_s3d_focus_target(44.0f, 50.0f, 0) == 50.0f, "focus target: 41.8 >= 40 pulled");
    CHECK(pvr_s3d_focus_target(44.0f, 50.0f, 1) == 41.8f, "focus target: the hysteresis");
    CHECK(pvr_s3d_focus_target(2.0f, 50.0f, 0) == 3.3f, "focus target: the floor");
    CHECK(pvr_s3d_focus_target(0.0f, 50.0f, 0) == 50.0f, "focus target: none");
    /* controller */
    CHECK(pvr_s3d_focus_dynamic(0x30, 0, 0, 4, 0xF, 0) && !pvr_s3d_focus_dynamic(-1, 1, 0, 5, 0xF, 0) &&
          pvr_s3d_focus_dynamic(-1, 1, 0, 4, 0xF, 0) && !pvr_s3d_focus_dynamic(0x30, 0, 0, 4, 0x10, 0) &&
          !pvr_s3d_focus_dynamic(0x30, 0, 0, 4, 0xF, 1) && pvr_s3d_focus_dynamic(-1, 0, 1, 0xA, 0x15, 0),
          "focus: the dynamic test");
    PvrS3dFocusState s;
    memset(&s, 0, sizeof s);
    PvrS3dFocusIn in = {1, 0, {0x30, 26, 0, 4}, 50.0f, 10.0f, 2};
    f32 z = pvr_s3d_focus_step(&s, &in);
    CHECK(z == 9.5f, "focus: no snap on the first post: %g", z);
    in.znear = 10.3f;
    z = pvr_s3d_focus_step(&s, &in);
    CHECK(z == 9.5f, "focus: moved inside the band: %g", z);
    in.znear = 13.0f; /* 12.35: 30% farther: it must be the nearest of four pictures first */
    for (int i = 0; i < 3; i++) z = pvr_s3d_focus_step(&s, &in);
    CHECK(z == 9.5f, "focus: a farther target acted before four pictures: %g", z);
    z = pvr_s3d_focus_step(&s, &in);
    CHECK(fabsf(z - 9.5f * exp2f(0.06f)) < 1e-3f, "focus: glide: %g, want %g", z, 9.5f * exp2f(0.06f));
    in.znear = 40.0f; /* 38: a jump of 3x, held: four pictures to be the nearest, then two to snap */
    for (int i = 0; i < 4; i++) z = pvr_s3d_focus_step(&s, &in);
    CHECK(z < 12.0f, "focus: snapped too early: %g", z);
    z = pvr_s3d_focus_step(&s, &in);
    CHECK(z == 38.0f, "focus: no snap on the held jump: %g", z);
    /* a near thing measured in every other picture only (the sampled statistic's flicker): the nearer glass holds */
    for (int i = 0; i < 40; i++) {
        in.znear = (i & 1) ? 100.0f : 10.0f;
        z = pvr_s3d_focus_step(&s, &in);
    }
    CHECK(z == 9.5f, "focus: an alternating near thing: Zc %g, want 9.5 steady", z);
    in.key[0] = 0x31, in.znear = 5.0f;
    z = pvr_s3d_focus_step(&s, &in);
    CHECK(z == 4.75f, "focus: no snap on a key change: %g", z);
    in.hold = 1, in.znear = 30.0f;
    z = pvr_s3d_focus_step(&s, &in);
    CHECK(z == 4.75f, "focus: moved while held: %g", z);
    in.hold = 0, in.dynamic = 0;
    for (int i = 0; i < 2000 && z < 50.0f; i++) z = pvr_s3d_focus_step(&s, &in);
    CHECK(z == 50.0f, "focus: not back at the fixed glass: %g", z);
    in.zc_hi = 20.0f;
    z = pvr_s3d_focus_step(&s, &in);
    CHECK(z == 20.0f, "focus: not following the look's glass when idle: %g", z);
    in.dynamic = 1, in.znear = 300.0f; /* nothing near: the fixed glass */
    z = pvr_s3d_focus_step(&s, &in);
    CHECK(z == 20.0f, "focus: pulled with nothing near: %g", z);
}

/* 4. The edges (pvr_s3d.h): the frame in front's width (0 at Pop-out Off; 2 P' S rounded up, never below it; the
 *    percent key; at most 12), the columns each eye shows (the left eye loses its left side, the right eye its right,
 *    the fixed bars on both, swap flips, never negative), the cull's margin. */
static void check_edges(void) {
    CHECK(pvr_s3d_win_px(6.0f, 0.0f, 100) == 0 && pvr_s3d_win_px(12.0f, 0.0f, 100) == 0, "frame in front at Pop-out Off");
    CHECK(pvr_s3d_win_px(6.0f, 0.5f, 100) == 6 && pvr_s3d_win_px(12.0f, 0.5f, 100) == 12 &&
              pvr_s3d_win_px(9.0f, 0.25f, 100) == 5 && pvr_s3d_win_px(3.0f, 0.25f, 100) == 2 &&
              pvr_s3d_win_px(6.0f, 0.25f, 100) == 3,
          "frame in front: %d %d %d %d %d", pvr_s3d_win_px(6.0f, 0.5f, 100), pvr_s3d_win_px(12.0f, 0.5f, 100),
          pvr_s3d_win_px(9.0f, 0.25f, 100), pvr_s3d_win_px(3.0f, 0.25f, 100), pvr_s3d_win_px(6.0f, 0.25f, 100));
    CHECK(pvr_s3d_win_px(6.0f, 0.5f, 0) == 0 && pvr_s3d_win_px(6.0f, 0.5f, -100) == 6 && pvr_s3d_win_px(6.0f, 0.5f, 50) == 3,
          "frame in front: the percent key");
    CHECK(pvr_s3d_win_px(0.0f, 0.5f, 100) == 0 && pvr_s3d_win_px(6.0f, 2.0f, 100) == 6, "frame in front: no strength, pop held");
    int below = 0, over = 0;
    for (int i = 0; i < 20000; i++) { /* any strength, any pop-out: never behind the front plane, at most 1 px more */
        f32 s = 0.5f + 23.5f * (f32)(rnd() & 0xFFFF) / 65535.0f, pop = 0.5f * (f32)(rnd() & 0xFFFF) / 65535.0f;
        f32 want = 2.0f * pvr_s3d_pprime(pop, s) * s;
        int n = pvr_s3d_win_px(s, pop, 100);
        if ((f32)n < want - 0.0101f) below++;
        if ((f32)n > want + 1.0f || n > 12) over++;
    }
    CHECK(!below && !over, "frame in front: %d below 2 P' S, %d too wide", below, over);
    /* the stronger Depth steps: the frame in front at the slider's top and below it, from the shared pop-out */
    CHECK(pvr_s3d_win_px(24.0f, 0.25f, 100) == 12 && pvr_s3d_win_px(24.0f, 0.5f, 100) == 12 &&
              pvr_s3d_win_px(18.0f, pvr_s3d_pop_eff(0.5f, 18.0f), 100) == 12 &&
              pvr_s3d_win_px(12.0f, pvr_s3d_pop_eff(0.5f, 24.0f), 100) == 6,
          "frame in front at 18 and 24 px: %d %d %d %d", pvr_s3d_win_px(24.0f, 0.25f, 100), pvr_s3d_win_px(24.0f, 0.5f, 100),
          pvr_s3d_win_px(18.0f, pvr_s3d_pop_eff(0.5f, 18.0f), 100), pvr_s3d_win_px(12.0f, pvr_s3d_pop_eff(0.5f, 24.0f), 100));
    int x0, x1;
    pvr_s3d_window(400, -1, 0, 6, 0, &x0, &x1);
    CHECK(x0 == 6 && x1 == 400, "the left eye's columns: %d..%d", x0, x1);
    pvr_s3d_window(400, +1, 0, 6, 0, &x0, &x1);
    CHECK(x0 == 0 && x1 == 394, "the right eye's columns: %d..%d", x0, x1);
    pvr_s3d_window(400, -1, 0, 6, 1, &x0, &x1);
    CHECK(x0 == 0 && x1 == 394, "swapped: the left eye's columns: %d..%d", x0, x1);
    pvr_s3d_window(320, +1, 4, 6, 0, &x0, &x1);
    CHECK(x0 == 4 && x1 == 310, "bars and the frame: %d..%d", x0, x1);
    pvr_s3d_window(10, -1, 6, 12, 0, &x0, &x1);
    CHECK(x0 == 18 && x1 == 18, "never negative: %d..%d", x0, x1);
    pvr_s3d_window(400, -1, 0, 0, 0, &x0, &x1);
    CHECK(x0 == 0 && x1 == 400, "Pop-out Off: the full picture: %d..%d", x0, x1);
    CHECK(fabsf(pvr_s3d_cull_pad(6.0f, 640.0f, 400.0f) - 10.6f) < 1e-4f && fabsf(pvr_s3d_cull_pad(12.0f, 640.0f, 320.0f) - 25.0f) < 1e-4f &&
              fabsf(pvr_s3d_cull_pad(24.0f, 640.0f, 400.0f) - 39.4f) < 1e-4f &&
              pvr_s3d_cull_pad(0.0f, 640.0f, 400.0f) == 0.0f && pvr_s3d_cull_pad(6.0f, 640.0f, 0.0f) == 0.0f,
          "the cull's margin");
    /* what the game leaves out beside the picture (natives/offscreen.h) lies past all that an eye sees, in both shapes:
     * the narrow sides at the slider's top, the wide ones at Stronger 3D's and at the most the test key takes */
    const f32 narrow = u2f(OFF_X1 - 1u) - 640.0f, wide = u2f(OFF_WX1 - 1u) - 640.0f;
    CHECK(narrow == 32.0f && wide == 50.0f && u2f(OFF_LO - 1u) == -narrow && u2f(OFF_WLO - 1u) == -wide, "the sides: %g and %g dots",
          (double)narrow, (double)wide);
    for (int s = 0; s < 2; s++) {
        const f32 topw = s ? 320.0f : 400.0f;
        CHECK(pvr_s3d_cull_pad(pvr_s3d_full(0, PVR_S3D_STRONG_PX), 640.0f, topw) <= narrow, "Off, width %g: an eye sees past the narrow side", (double)topw);
        CHECK(pvr_s3d_cull_pad(pvr_s3d_full(1, PVR_S3D_STRONG_PX), 640.0f, topw) <= wide &&
                  pvr_s3d_cull_pad(pvr_s3d_full(1, PVR_S3D_STRONG_MAX), 640.0f, topw) <= wide, "On, width %g: an eye sees past the wide side", (double)topw);
        CHECK(pvr_s3d_cull_pad(pvr_s3d_full(1, PVR_S3D_STRONG_PX), 640.0f, topw) > narrow, "On, width %g: the narrow side would do", (double)topw);
    }
}

int main(void) {
    check_classes();
    check_looks();
    check_focus();
    check_edges();
    printf("s3d_look: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}

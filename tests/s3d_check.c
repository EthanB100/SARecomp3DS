/* Check of the stereo 3D rule (source/core/video/pvr_s3d.h; host only, no game data). Standalone:
 *   clang -O2 -std=c11 -Wall -ffp-contract=off -Isource tests/s3d_check.c -o build/tests/s3d.exe
 *   build/tests/s3d.exe
 *
 * 1. The classes (pvr_s3d_class) of synthetic first triangles: varying and NaN 1/w (WORLD), the far bound 1e-4
 *    (SCREEN at it, not above), the near bound 0.3 (FRONT at it, SCREEN when frame-wide or additive, FAR when
 *    additive with stereo_glow, and the additive test on the blend words only), the x range over all three
 *    vertices, the menus (SCREEN between the bounds, the near and far rules first),
 *    zn = (1 + P) / Zc (WORLD from it on whatever the pixels, SCREEN when frame-wide), whole against fractional pixels
 *    below zn, the frame's width as given (a 320-wide frame).
 * 2. The shift: the shader's clamp of z (NaN, 0, 1e7), WORLD's factor at infinity, at Zc, at the clamp, the
 *    vectors' signs (far points left in the left eye and right in the right eye; near ones crossed over), FRONT at
 *    -F P', FAR at the shift of infinity for every z, SCREEN zero, the menus' Zc 40, P' = min(P, 6 / S) (12 px:
 *    0.5 -> 0.5, 12 px with P 1: 0.5), no shift at S 0 and pvr_s3d_eval of a zero vector exactly 0 for every z.
 *    The pop-outs: P 0 (the game's: zn = 1 / Zc, nothing nearer than Zc moves, FRONT's vector zero), and the PC
 *    tools' P 0.25 and P 0.5 (the worked example).
 * 3. The strength's filter: the dead band of 0.2 px (0.19 ignored, 0.21 taken), on at 0.5 px (not at 0.49), off
 *    below 0.4 px (not at 0.4), the clamps (NaN, < 0, > the full strength), 15 px passed, 18 and 24 held to 15;
 *    with Stronger 3D the same at 21, and down to 15 when it is turned off.
 * 4. The slider's strength (pvr_s3d_slider_px), with the setting Stronger 3D off: 0 at the bottom and up
 *    to PVR_S3D_SL_ON, 4.5 px exactly at PVR_S3D_SL_ON, 15 px exactly at the top, a straight line between (checked at
 *    every 1/4096 of the slider), never decreasing, every value 0 or in 4.5..15; the hysteresis (on from
 *    PVR_S3D_SL_ON, off below PVR_S3D_SL_OFF, held at 4.5 between); NaN and values above 1 clamped; the filter after
 *    it never shows a strength under 4.5 or above 15; to the bit 0.5.0's. With Stronger 3D (pvr_s3d_full: 21 px, the
 *    test key's 15 to 24) the same line stretched: 1.4 times as much at every place, and after it is turned off
 *    nothing above 15 again. PVR_S3D_POP_MAX the constant 0.5, pvr_s3d_pop_eff 0 for the
 *    game's P 0 at every strength (and the PC tools' pop-outs: P held to 6 px, Low and High alike at 24 px); the class
 *    rule's zn (pvr_s3d_zn_eff): the WORLD clamp's knee (1 + pop_eff) / Zc at every strength, pvr_s3d_zn(P, Zc) bit
 *    for bit up to 12 px, and a frame-wide layer between the two old limits classed alike under Low and High at
 *    24 px; the present's strength (pvr_s3d_present_px): never above the full strength the picture was cut for
 *    (the slider's top), so that the shader's P' stays on the cut's knee at every slider position.
 * Exit code: 1 if any check failed. */
#include "core/video/pvr_s3d.h"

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

#define TSP_PLAIN 0x94000000u /* SRC_ALPHA, INV_SRC_ALPHA */
#define TSP_ADD 0x84000000u   /* SRC_ALPHA, ONE: additive (the lens flare) */
#define TSP_ONEONE 0x24000000u /* ONE, ONE: not "additive" by the rule (the boss gauge's fill) */

static const char *cname(int c) {
    return c == PVR_S3D_SCREEN ? "SCREEN" : c == PVR_S3D_WORLD ? "WORLD" : c == PVR_S3D_FRONT ? "FRONT" : c == PVR_S3D_FAR ? "FAR" : "?";
}

/* a triangle (x0, y0) (x1, y0) (x0, y1) at one 1/w z, stereo_glow 0 */
static int cls(f32 x0, f32 y0, f32 x1, f32 y1, f32 z, u32 tsp, int menus, f32 zn, f32 fw) {
    PvrVert v[3] = {{0}};
    v[0].x = x0, v[0].y = y0, v[1].x = x1, v[1].y = y0, v[2].x = x0, v[2].y = y1;
    v[0].z = v[1].z = v[2].z = z;
    return pvr_s3d_class(v, tsp, menus, zn, fw, 0);
}

/* a triangle of three given x at y 10, 10, 20, at one 1/w z, outside the menus */
static int cls3(f32 xa, f32 xb, f32 xc, f32 z, u32 tsp, f32 zn, f32 fw, int glow) {
    PvrVert v[3] = {{0}};
    v[0].x = xa, v[1].x = xb, v[2].x = xc;
    v[0].y = v[1].y = 10.0f, v[2].y = 20.0f;
    v[0].z = v[1].z = v[2].z = z;
    return pvr_s3d_class(v, tsp, 0, zn, fw, glow);
}

#define EXPECT(want, got, what) CHECK((got) == (want), "%s: %s, want %s", what, cname(got), cname(want))

static void check_classes(void) {
    const f32 zn = pvr_s3d_zn(0.5f, 50.0f), W = 640.0f;
    CHECK(fabsf(zn - 0.03f) < 1e-7f, "zn %g, want 0.03", zn);
    /* varying and NaN 1/w */
    {
        PvrVert v[3] = {{0}};
        v[0].z = 0.5f, v[1].z = 0.5f, v[2].z = 0.50001f;
        EXPECT(PVR_S3D_WORLD, pvr_s3d_class(v, TSP_PLAIN, 0, zn, W, 0), "varying 1/w");
        v[0].z = v[1].z = v[2].z = NAN;
        EXPECT(PVR_S3D_WORLD, pvr_s3d_class(v, TSP_PLAIN, 0, zn, W, 0), "constant NaN 1/w");
        v[0].z = v[1].z = v[2].z = 1e-5f;
        v[0].x = NAN;
        EXPECT(PVR_S3D_SCREEN, pvr_s3d_class(v, TSP_PLAIN, 0, zn, W, 0), "far, a NaN x");
    }
    /* the far bound */
    EXPECT(PVR_S3D_SCREEN, cls(10.5f, 10.5f, 100.5f, 50.5f, 1e-4f, TSP_PLAIN, 0, zn, W), "1/w 1e-4, fractional");
    EXPECT(PVR_S3D_SCREEN, cls(10.5f, 10.5f, 100.5f, 50.5f, 1.53e-5f, TSP_PLAIN, 0, zn, W), "the movie's 1/w");
    EXPECT(PVR_S3D_WORLD, cls(10.5f, 10.5f, 100.5f, 50.5f, 1.0001e-4f, TSP_PLAIN, 0, zn, W), "just above 1e-4, fractional");
    EXPECT(PVR_S3D_SCREEN, cls(10, 10, 100, 50, 1.0001e-4f, TSP_PLAIN, 0, zn, W), "just above 1e-4, whole");
    EXPECT(PVR_S3D_SCREEN, cls(-2, 0, 642, 480, 0.0f, TSP_PLAIN, 0, zn, W), "1/w 0");
    /* the near bound */
    EXPECT(PVR_S3D_FRONT, cls(20, 20, 120, 40, 0.3f, TSP_PLAIN, 0, zn, W), "1/w 0.3, HUD-sized");
    EXPECT(PVR_S3D_FRONT, cls(20.25f, 20.5f, 120.5f, 40.5f, 0.8333f, TSP_PLAIN, 0, zn, W), "a subtitle, fractional");
    EXPECT(PVR_S3D_WORLD, cls(20.25f, 20.5f, 120.5f, 40.5f, 0.2999f, TSP_PLAIN, 0, zn, W), "just below 0.3 (>= zn)");
    EXPECT(PVR_S3D_SCREEN, cls(0, 0, 640, 480, 1.0f, TSP_PLAIN, 0, zn, W), "a full-screen fade");
    EXPECT(PVR_S3D_SCREEN, cls(1, 400, 639, 480, 0.8333f, TSP_PLAIN, 0, zn, W), "a band from x 1 to 639");
    EXPECT(PVR_S3D_FRONT, cls(1.5f, 400, 639, 480, 0.8333f, TSP_PLAIN, 0, zn, W), "a band from x 1.5");
    EXPECT(PVR_S3D_FRONT, cls(1, 400, 638.5f, 480, 0.8333f, TSP_PLAIN, 0, zn, W), "a band to x 638.5");
    EXPECT(PVR_S3D_SCREEN, cls(300.5f, 200.5f, 340.5f, 230.5f, 0.714f, TSP_ADD, 0, zn, W), "a lens-flare ring (additive)");
    EXPECT(PVR_S3D_FRONT, cls(300.5f, 200.5f, 340.5f, 230.5f, 0.6f, TSP_ONEONE, 0, zn, W), "ONE, ONE is not additive");
    EXPECT(PVR_S3D_FRONT, cls(300.5f, 200.5f, 340.5f, 230.5f, 0.6f, 0x80000000u, 0, zn, W), "SRC_ALPHA, ZERO");
    EXPECT(PVR_S3D_FRONT, cls(-64, 0, 704, 480, 15.0f, TSP_PLAIN, 0, zn, 1280.0f), "wide by 640, in a 1280 frame");
    /* stereo_glow: additive near layers at infinity; frame-wide ones and the rest as without it */
    EXPECT(PVR_S3D_FAR, cls3(300.5f, 340.5f, 300.5f, 0.714f, TSP_ADD, zn, W, 1), "glow: a lens-flare ring");
    EXPECT(PVR_S3D_SCREEN, cls3(0, 640, 0, 0.714f, TSP_ADD, zn, W, 1), "glow: a frame-wide additive flash");
    EXPECT(PVR_S3D_FRONT, cls3(300.5f, 340.5f, 300.5f, 0.714f, TSP_PLAIN, zn, W, 1), "glow: a plain near layer");
    EXPECT(PVR_S3D_WORLD, cls3(300.5f, 310.5f, 300.5f, 0.012f, TSP_ADD, zn, W, 1), "glow: a far additive billboard");
    EXPECT(PVR_S3D_WORLD, cls3(300.5f, 310.5f, 300.5f, 0.1f, TSP_ADD, zn, W, 1), "glow: additive between zn and 0.3");
    /* the x range over all three vertices: the third alone reaching either side */
    EXPECT(PVR_S3D_SCREEN, cls3(0, 300, 639, 0.8333f, TSP_PLAIN, zn, W, 0), "the third vertex alone at x >= w - 1");
    EXPECT(PVR_S3D_SCREEN, cls3(300, 640, 1, 0.8333f, TSP_PLAIN, zn, W, 0), "the third vertex alone at x <= 1");
    EXPECT(PVR_S3D_FRONT, cls3(0, 300, 638.75f, 0.8333f, TSP_PLAIN, zn, W, 0), "the third vertex to x 638.75");
    EXPECT(PVR_S3D_FRONT, cls3(300, 640, 1.25f, 0.8333f, TSP_PLAIN, zn, W, 0), "the third vertex from x 1.25");
    EXPECT(PVR_S3D_SCREEN, cls(0, 0, 320, 240, 1.0f, TSP_PLAIN, 0, zn, 320.0f), "full width of a 320 frame");
    /* the menus */
    EXPECT(PVR_S3D_SCREEN, cls(100.5f, 100.5f, 200.5f, 150.5f, 0.0625f, TSP_PLAIN, 1, zn, W), "a menu box, fractional");
    EXPECT(PVR_S3D_SCREEN, cls(100.5f, 100.5f, 200.5f, 150.5f, 0.01f, TSP_PLAIN, 1, zn, W), "the menus below zn");
    EXPECT(PVR_S3D_FRONT, cls(100, 100, 200, 150, 2.0f, TSP_PLAIN, 1, zn, W), "the menus, near (NOW SAVING)");
    EXPECT(PVR_S3D_SCREEN, cls(100, 100, 200, 150, 2.0f, TSP_ADD, 1, zn, W), "the menus, near and additive");
    EXPECT(PVR_S3D_SCREEN, cls(100.5f, 100, 200, 150, 1e-5f, TSP_PLAIN, 1, zn, W), "the menus, far");
    {
        PvrVert v[3] = {{0}};
        v[0].z = 0.04f, v[1].z = 0.05f, v[2].z = 0.06f;
        EXPECT(PVR_S3D_WORLD, pvr_s3d_class(v, TSP_PLAIN, 1, zn, W, 0), "the menus, varying 1/w (a model)");
    }
    /* zn: from it on WORLD whatever the pixels, below it whole pixels are SCREEN */
    EXPECT(PVR_S3D_WORLD, cls(500, 40, 564, 104, 0.1f, TSP_PLAIN, 0, zn, W), "an icon at 0.1, whole pixels");
    EXPECT(PVR_S3D_WORLD, cls(500.5f, 40.5f, 560.25f, 100.75f, 0.1f, TSP_PLAIN, 0, zn, W), "an icon at 0.1, fractional");
    EXPECT(PVR_S3D_WORLD, cls(500, 40, 564, 104, zn, TSP_PLAIN, 0, zn, W), "whole pixels at zn");
    EXPECT(PVR_S3D_SCREEN, cls(-64, 0, 704, 480, 0.1f, TSP_PLAIN, 0, zn, W), "frame-wide at 0.1 (the item flash)");
    EXPECT(PVR_S3D_SCREEN, cls(500, 40, 564, 104, 0.0299f, TSP_PLAIN, 0, zn, W), "whole pixels just below zn");
    EXPECT(PVR_S3D_WORLD, cls(500.5f, 40, 564, 104, 0.0299f, TSP_PLAIN, 0, zn, W), "one fractional x below zn");
    EXPECT(PVR_S3D_WORLD, cls(500, 40, 564, 104.5f, 0.0299f, TSP_PLAIN, 0, zn, W), "one fractional y below zn");
    EXPECT(PVR_S3D_SCREEN, cls(0, 0, 640, 480, 0.001f, TSP_PLAIN, 0, zn, W), "a title card / the night tint");
    EXPECT(PVR_S3D_WORLD, cls(300.5f, 200.5f, 310.5f, 210.5f, 0.012f, TSP_ADD, 0, zn, W), "a billboard (sparkle)");
    EXPECT(PVR_S3D_SCREEN, cls(1e9f, 0, 1e9f, 10, 0.01f, TSP_PLAIN, 0, zn, W), "huge whole coordinates");
    EXPECT(PVR_S3D_WORLD, cls(INFINITY, 0, NAN, 10, 0.01f, TSP_PLAIN, 0, zn, W), "a NaN coordinate below zn");
    /* the pop-out moves zn: at P 0 (the default) it is 1 / Zc = 0.02, at P 0.25 0.025 */
    {
        const f32 zn0 = pvr_s3d_zn(0.0f, 50.0f), zn25 = pvr_s3d_zn(0.25f, 50.0f);
        CHECK(fabsf(zn0 - 0.02f) < 1e-7f && fabsf(zn25 - 0.025f) < 1e-7f, "zn at P 0 %g and 0.25 %g", zn0, zn25);
        EXPECT(PVR_S3D_WORLD, cls(500, 40, 564, 104, 0.025f, TSP_PLAIN, 0, zn0, W), "P 0: whole pixels at 0.025");
        EXPECT(PVR_S3D_SCREEN, cls(500, 40, 564, 104, 0.025f, TSP_PLAIN, 0, zn, W), "P 0.5: whole pixels at 0.025");
        EXPECT(PVR_S3D_SCREEN, cls(500, 40, 564, 104, 0.0199f, TSP_PLAIN, 0, zn0, W), "P 0: just below zn");
    }
    /* another Zc moves zn */
    EXPECT(PVR_S3D_SCREEN, cls(500, 40, 564, 104, 0.09f, TSP_PLAIN, 0, pvr_s3d_zn(0.5f, 15.0f), W), "Zc 15: 0.09 below zn 0.1");
    /* the whole-pixel test */
    CHECK(pvr_s3d_whole(3.0f) && pvr_s3d_whole(-3.0f) && pvr_s3d_whole(0.0f) && pvr_s3d_whole(-0.0f), "whole: small integers");
    CHECK(!pvr_s3d_whole(3.5f) && !pvr_s3d_whole(-0.25f) && !pvr_s3d_whole(NAN), "whole: fractions and NaN");
    CHECK(pvr_s3d_whole(8388608.0f) && pvr_s3d_whole(-1e20f) && pvr_s3d_whole(INFINITY), "whole: >= 2^23 and infinity");
    CHECK(pvr_s3d_whole(8388607.0f) && !pvr_s3d_whole(8388607.5f), "whole: just below 2^23");
}

static int near_eq(f32 a, f32 b) { return fabsf(a - b) <= 1e-5f * (1.0f + fabsf(b)); }

static void check_shift(void) {
    f32 vec[PVR_S3D_NCLASS][4], ve[PVR_S3D_NCLASS][4];
    CHECK(pvr_s3d_zclamp(NAN) == 1e-6f && pvr_s3d_zclamp(0.0f) == 1e-6f && pvr_s3d_zclamp(-5.0f) == 1e-6f, "z clamp, low");
    CHECK(pvr_s3d_zclamp(1e7f) == 1e6f && pvr_s3d_zclamp(INFINITY) == 1e6f && pvr_s3d_zclamp(0.5f) == 0.5f, "z clamp, high");
    /* WORLD's factor t = max(1 - Zc z', -P'): what the shader adds under a WORLD vector whose x is 1 */
    {
        const f32 wv[4] = {1.0f, -50.0f, -0.5f, 0.0f};
        CHECK(fabsf(pvr_s3d_eval(wv, 1e-9f) - 1.0f) < 1e-4f, "factor at infinity %g", pvr_s3d_eval(wv, 1e-9f));
        CHECK(fabsf(pvr_s3d_eval(wv, 0.02f)) < 1e-6f, "factor at Zc %g", pvr_s3d_eval(wv, 0.02f));
        CHECK(pvr_s3d_eval(wv, 0.1f) == -0.5f && pvr_s3d_eval(wv, 1.0f) == -0.5f, "factor at the clamp");
        CHECK(near_eq(pvr_s3d_eval(wv, 0.0125f), 0.375f), "factor of Sonic at 0.0125");
        CHECK(pvr_s3d_eval(wv, NAN) == pvr_s3d_eval(wv, 1e-6f), "factor of NaN = of 1e-6");
    }
    /* P' */
    CHECK(pvr_s3d_pprime(0.5f, 6.0f) == 0.5f && pvr_s3d_pprime(0.5f, 12.0f) == 0.5f, "P' at 6 and 12 px");
    CHECK(pvr_s3d_pprime(1.0f, 12.0f) == 0.5f && near_eq(pvr_s3d_pprime(1.0f, 9.0f), 6.0f / 9.0f), "P' holds P S to 6 px");
    CHECK(pvr_s3d_pprime(NAN, 6.0f) == 0.0f && pvr_s3d_pprime(1.0f, 0.0f) == 1.0f, "P' of NaN and at S 0");
    /* the design's worked example: S 6, Zc 50, P 0.5 (a PC tool's pop-out); screen x = 200 (1 - ndc_y), so the move to
     * the right is -200 eval */
    pvr_s3d_vectors(6.0f, -1, 50.0f, 0.5f, 1.0f, 0, vec); /* left */
    pvr_s3d_vectors(6.0f, +1, 50.0f, 0.5f, 1.0f, 0, ve);  /* right */
    f32 l = -200.0f * pvr_s3d_eval(vec[PVR_S3D_WORLD], 0.002f), r = -200.0f * pvr_s3d_eval(ve[PVR_S3D_WORLD], 0.002f);
    CHECK(near_eq(l, -5.4f) && near_eq(r, 5.4f), "far wall: left %+g right %+g, want -5.4 +5.4", l, r);
    l = -200.0f * pvr_s3d_eval(vec[PVR_S3D_WORLD], 0.0125f), r = -200.0f * pvr_s3d_eval(ve[PVR_S3D_WORLD], 0.0125f);
    CHECK(near_eq(r - l, 4.5f), "Sonic at 0.0125: R - L %+g, want +4.5", r - l);
    l = -200.0f * pvr_s3d_eval(vec[PVR_S3D_WORLD], 0.1f), r = -200.0f * pvr_s3d_eval(ve[PVR_S3D_WORLD], 0.1f);
    CHECK(near_eq(l, 3.0f) && near_eq(r, -3.0f), "near floor: left %+g right %+g, want +3 -3", l, r);
    l = -200.0f * pvr_s3d_eval(vec[PVR_S3D_FRONT], 0.5f), r = -200.0f * pvr_s3d_eval(ve[PVR_S3D_FRONT], 0.5f);
    CHECK(near_eq(l, 3.0f) && near_eq(r, -3.0f), "FRONT: left %+g right %+g, want +3 -3 (= the clamp)", l, r);
    l = -200.0f * pvr_s3d_eval(vec[PVR_S3D_FRONT], 1e-6f);
    CHECK(near_eq(l, 3.0f), "FRONT does not depend on z: %+g", l);
    l = -200.0f * pvr_s3d_eval(vec[PVR_S3D_FAR], 0.714f), r = -200.0f * pvr_s3d_eval(ve[PVR_S3D_FAR], 1e-6f);
    CHECK(near_eq(l, -6.0f) && near_eq(r, 6.0f), "FAR: left %+g right %+g, want -6 +6 (infinity) at any z", l, r);
    CHECK(vec[PVR_S3D_FAR][1] == 0.0f && vec[PVR_S3D_FAR][2] == 0.0f && vec[PVR_S3D_FAR][3] == 0.0f, "FAR's other lanes are 0");
    for (int c = 0; c < 4; c++) CHECK(vec[PVR_S3D_SCREEN][c] == 0.0f, "SCREEN's vector is zero");
    CHECK(vec[PVR_S3D_WORLD][0] > 0.0f && ve[PVR_S3D_WORLD][0] < 0.0f, "a = -e S / 200: + left, - right");
    CHECK(vec[PVR_S3D_WORLD][3] == 0.0f && vec[PVR_S3D_FRONT][1] == 0.0f && vec[PVR_S3D_FRONT][2] == 0.0f, "the unused lanes are 0");
    /* the pop-outs: P 0 (the game's) moves nothing nearer than Zc and leaves FRONT at screen depth;
     * Low (P 0.25) clamps at a quarter of S */
    pvr_s3d_vectors(6.0f, -1, 50.0f, 0.0f, 1.0f, 0, vec);
    pvr_s3d_vectors(6.0f, +1, 50.0f, 0.0f, 1.0f, 0, ve);
    CHECK(pvr_s3d_pprime(0.0f, 6.0f) == 0.0f && vec[PVR_S3D_WORLD][2] == 0.0f, "P 0: P' and the clamp lane are 0");
    CHECK(-200.0f * pvr_s3d_eval(vec[PVR_S3D_WORLD], 0.1f) == 0.0f &&
              -200.0f * pvr_s3d_eval(ve[PVR_S3D_WORLD], 0.1f) == 0.0f &&
              -200.0f * pvr_s3d_eval(vec[PVR_S3D_WORLD], 1.0f) == 0.0f &&
              -200.0f * pvr_s3d_eval(ve[PVR_S3D_WORLD], 1.0f) == 0.0f,
          "P 0: near the camera at screen depth");
    l = -200.0f * pvr_s3d_eval(vec[PVR_S3D_WORLD], 1e-9f), r = -200.0f * pvr_s3d_eval(ve[PVR_S3D_WORLD], 1e-9f);
    CHECK(fabsf(l + 6.0f) < 1e-3f && fabsf(r - 6.0f) < 1e-3f, "P 0: infinity left %+g right %+g, want -6 +6", l, r);
    for (int c = 0; c < 4; c++)
        CHECK(vec[PVR_S3D_FRONT][c] == 0.0f && ve[PVR_S3D_FRONT][c] == 0.0f, "P 0: FRONT moves");
    CHECK(pvr_s3d_eval(vec[PVR_S3D_FRONT], 0.5f) == 0.0f, "P 0: FRONT not at screen depth");
    pvr_s3d_vectors(6.0f, -1, 50.0f, 0.25f, 1.0f, 0, vec);
    l = -200.0f * pvr_s3d_eval(vec[PVR_S3D_WORLD], 1.0f);
    r = -200.0f * pvr_s3d_eval(vec[PVR_S3D_FRONT], 0.5f);
    CHECK(near_eq(l, 1.5f) && near_eq(r, 1.5f), "P 0.25: clamp %+g FRONT %+g, want +1.5 +1.5", l, r);
    /* F, the menus' Zc, P' in the vectors */
    pvr_s3d_vectors(6.0f, -1, 50.0f, 0.5f, 0.0f, 0, vec);
    CHECK(pvr_s3d_eval(vec[PVR_S3D_FRONT], 0.5f) == 0.0f, "F 0: FRONT at screen depth");
    pvr_s3d_vectors(6.0f, -1, 50.0f, 0.5f, 0.5f, 0, vec);
    CHECK(near_eq(-200.0f * pvr_s3d_eval(vec[PVR_S3D_FRONT], 0.5f), 1.5f), "F 0.5: half the front plane");
    pvr_s3d_vectors(6.0f, -1, 50.0f, 0.5f, 1.0f, 1, vec);
    CHECK(vec[PVR_S3D_WORLD][1] == -40.0f, "the menus: Zc 40");
    CHECK(fabsf(pvr_s3d_eval(vec[PVR_S3D_WORLD], 0.025f)) < 1e-6f, "the menus: 1/w 0.025 at screen depth");
    pvr_s3d_vectors(12.0f, +1, 50.0f, 1.0f, 1.0f, 0, vec);
    CHECK(near_eq(-200.0f * pvr_s3d_eval(vec[PVR_S3D_WORLD], 1.0f), -6.0f), "12 px with P 1: the clamp at 6 px");
    CHECK(near_eq(-200.0f * pvr_s3d_eval(vec[PVR_S3D_FRONT], 1.0f), -6.0f), "12 px with P 1: FRONT at 6 px");
    /* zero strength: every vector's x zero, so every shift exactly +-0; the zero vector (citro3d's copy) too */
    pvr_s3d_vectors(0.0f, -1, 50.0f, 0.5f, 1.0f, 0, vec);
    for (int c = 0; c < PVR_S3D_NCLASS; c++) {
        CHECK(vec[c][0] == 0.0f, "S 0: class %d's x is zero", c);
        CHECK(pvr_s3d_eval(vec[c], 0.1f) == 0.0f && pvr_s3d_eval(vec[c], 1e-6f) == 0.0f, "S 0: class %d moves nothing", c);
    }
    static const f32 zs[] = {0.0f, 1e-7f, 1e-4f, 0.02f, 0.5f, 1.0f, 15.0f, 1e7f};
    f32 z0[4] = {0, 0, 0, 0};
    for (unsigned i = 0; i < sizeof zs / sizeof zs[0]; i++) CHECK(pvr_s3d_eval(z0, zs[i]) == 0.0f, "zero vector at z %g", zs[i]);
    CHECK(pvr_s3d_eval(z0, NAN) == 0.0f, "zero vector at NaN");
}

static void check_filter(void) {
    PvrS3dFilter fl = {0, 0};
    CHECK(pvr_s3d_filter(&fl, 0.0f, 15.0f) == 0.0f, "filter: 0 off");
    CHECK(pvr_s3d_filter(&fl, 0.45f, 15.0f) == 0.0f, "filter: 0.45 px still off");
    CHECK(pvr_s3d_filter(&fl, 0.5f, 15.0f) == 0.0f && fl.s == 0.45f, "filter: 0.5 px within the band of 0.45: S stays 0.45, off");
    CHECK(pvr_s3d_filter(&fl, 0.7f, 15.0f) == 0.7f && fl.on, "filter: 0.7 px on");
    CHECK(pvr_s3d_filter(&fl, 0.75f, 15.0f) == 0.7f, "filter: a change of 0.05 px is ignored");
    CHECK(pvr_s3d_filter(&fl, 0.85f, 15.0f) == 0.7f, "filter: 0.15 px ignored");
    CHECK(pvr_s3d_filter(&fl, 0.95f, 15.0f) == 0.95f, "filter: 0.25 px taken");
    CHECK(pvr_s3d_filter(&fl, 0.42f, 15.0f) == 0.42f && fl.on, "filter: 0.42 px stays on (hysteresis)");
    CHECK(pvr_s3d_filter(&fl, 0.35f, 15.0f) == 0.42f, "filter: 0.35 within the band of 0.42");
    CHECK(pvr_s3d_filter(&fl, 0.2f, 15.0f) == 0.0f && !fl.on, "filter: 0.2 px off");
    CHECK(pvr_s3d_filter(&fl, NAN, 15.0f) == 0.0f && fl.s == 0.0f, "filter: NaN is 0");
    CHECK(pvr_s3d_filter(&fl, 100.0f, 15.0f) == 15.0f, "filter: clamped to 15 px");
    CHECK(pvr_s3d_filter(&fl, -1.0f, 15.0f) == 0.0f && fl.s == 0.0f, "filter: negative is 0");
    /* the bounds themselves, each from a filter set up for it */
    PvrS3dFilter a = {0, 0};
    CHECK(pvr_s3d_filter(&a, 0.49f, 15.0f) == 0.0f && !a.on, "filter: 0.49 px stays off");
    a = (PvrS3dFilter){0, 0};
    CHECK(pvr_s3d_filter(&a, 0.5f, 15.0f) == 0.5f && a.on, "filter: 0.5 px turns on");
    CHECK(pvr_s3d_filter(&a, 0.75f, 15.0f) == 0.75f, "filter: 0.25 px taken");
    CHECK(pvr_s3d_filter(&a, 0.94f, 15.0f) == 0.75f, "filter: a change of 0.19 px is ignored");
    CHECK(pvr_s3d_filter(&a, 0.96f, 15.0f) == 0.96f, "filter: a change of 0.21 px is taken");
    a = (PvrS3dFilter){1.0f, 1};
    CHECK(pvr_s3d_filter(&a, 0.4f, 15.0f) == 0.4f && a.on, "filter: from on, 0.4 px stays on");
    a = (PvrS3dFilter){1.0f, 1};
    CHECK(pvr_s3d_filter(&a, 0.39f, 15.0f) == 0.0f && !a.on, "filter: from on, 0.39 px turns off");
    a = (PvrS3dFilter){0, 0};
    CHECK(pvr_s3d_filter(&a, 15.0f, 15.0f) == 15.0f && pvr_s3d_filter(&a, 18.0f, 15.0f) == 15.0f && pvr_s3d_filter(&a, 24.0f, 15.0f) == 15.0f,
          "filter: 15 px passed, 18 and 24 held to 15");
    /* Stronger 3D: the same up to its own top; and when it is turned off, the strength held by the band comes down too */
    a = (PvrS3dFilter){0, 0};
    CHECK(pvr_s3d_filter(&a, 21.0f, 21.0f) == 21.0f && pvr_s3d_filter(&a, 24.0f, 21.0f) == 21.0f, "filter: 21 passed, 24 held to 21");
    CHECK(pvr_s3d_filter(&a, 21.0f, 15.0f) == 15.0f && a.s == 15.0f, "filter: from 21 with the top at 15 again");
    a = (PvrS3dFilter){15.1f, 1};
    CHECK(pvr_s3d_filter(&a, 15.0f, 15.0f) == 15.0f, "filter: a held 15.1 within the band stays above a top of 15");
}

/* 4. the slider's strength and the pop-out the cut and the shader share */
static void check_steps(void) {
    CHECK(PVR_S3D_S_MAX == 15.0f && PVR_S3D_S_LOW == 4.5f, "the strength's range is %g..%g, not 4.5..15",
          (double)PVR_S3D_S_LOW, (double)PVR_S3D_S_MAX);
    CHECK(PVR_S3D_SL_OFF < PVR_S3D_SL_ON && PVR_S3D_SL_ON > 0.0f && PVR_S3D_SL_ON < 0.1f, "the slider's on and off points");
    /* pinned: just above the slider's bottom (whether 0.03 is the console's first reading there is a console question) */
    CHECK(PVR_S3D_SL_ON == 0.03f && PVR_S3D_SL_OFF == 0.015f, "the slider's on and off points moved");
    CHECK(PVR_S3D_POP_MAX == 0.5f, "PVR_S3D_POP_MAX is %g, not 0.5", (double)PVR_S3D_POP_MAX);
    CHECK(PVR_S3D_STRONG_PX == 21 && PVR_S3D_STRONG_MIN == 15 && PVR_S3D_STRONG_MAX == 24, "Stronger 3D's strengths moved");
    CHECK(pvr_s3d_full(0, 21) == 15.0f && pvr_s3d_full(0, 24) == 15.0f && pvr_s3d_full(1, 21) == 21.0f && pvr_s3d_full(1, 24) == 24.0f &&
              pvr_s3d_full(1, 15) == 15.0f && pvr_s3d_full(1, 14) == 15.0f && pvr_s3d_full(1, 99) == 24.0f && pvr_s3d_full(1, -3) == 15.0f,
          "the full strength: Off 15 whatever the key, On the key held to 15..24");
    /* the line for the setting Off (15 at the top) and On (21, and every value of the test key) */
    for (int fi = 15; fi <= 24; fi++) {
        const f32 full = (f32)fi, low = 4.5f * full / 15.0f;
        {   /* the line: from off, a sweep up and down at every 1/4096 of the slider */
            int on = 0, bad = 0, off15 = 0;
            f32 last = 0.0f;
            for (int k = 0; k <= 4096; k++) {
                const f32 sl = (f32)k / 4096.0f, v = pvr_s3d_slider_px(sl, &on, full);
                const int want_on = sl >= PVR_S3D_SL_ON;
                const f32 want = want_on ? low + (full - low) * (sl - PVR_S3D_SL_ON) / (1.0f - PVR_S3D_SL_ON) : 0.0f;
                if (on != want_on || fabsf(v - want) > 1e-4f || v < last || (v != 0.0f && (v < low - 1e-6f || v > full))) {
                    if (!bad++) printf("FAIL: top %d: slider %g up: %g px (on %d), want %g\n", fi, sl, v, on, want);
                }
                /* Off: to the bit what 0.5.0 made (its line, written out as it stood there) */
                if (fi == 15) {
                    f32 t = (sl - PVR_S3D_SL_ON) / (1.0f - PVR_S3D_SL_ON);
                    if (t < 0.0f) t = 0.0f;
                    const f32 was = want_on ? PVR_S3D_S_LOW + (PVR_S3D_S_MAX - PVR_S3D_S_LOW) * t : 0.0f;
                    off15 += memcmp(&was, &v, 4) != 0;
                }
                last = v;
            }
            CHECK(!bad, "top %d: the slider's line going up: %d values off", fi, bad);
            CHECK(!off15, "Stronger 3D off: %d strengths are not 0.5.0's", off15);
            bad = 0;
            for (int k = 4096; k >= 0; k--) { /* down: on until below PVR_S3D_SL_OFF, held at the low end between */
                const f32 sl = (f32)k / 4096.0f, v = pvr_s3d_slider_px(sl, &on, full);
                const int want_on = sl >= PVR_S3D_SL_OFF;
                const f32 want = !want_on ? 0.0f : sl < PVR_S3D_SL_ON ? low
                                 : low + (full - low) * (sl - PVR_S3D_SL_ON) / (1.0f - PVR_S3D_SL_ON);
                if (on != want_on || fabsf(v - want) > 1e-4f) {
                    if (!bad++) printf("FAIL: top %d: slider %g down: %g px (on %d), want %g\n", fi, sl, v, on, want);
                }
            }
            CHECK(!bad, "top %d: the slider's line going down: %d values off", fi, bad);
        }
        {   /* the ends exactly, the middle, the clamps; and everywhere full / 15 times the strength with the setting Off */
            int on = 0, bad = 0;
            CHECK(pvr_s3d_slider_px(0.0f, &on, full) == 0.0f && !on, "slider at the bottom: not 0");
            CHECK(fabsf(pvr_s3d_slider_px(PVR_S3D_SL_ON, &on, full) - low) < 1e-6f && on, "slider just above the bottom: not %g px", (double)low);
            CHECK(fi != 15 || pvr_s3d_slider_px(PVR_S3D_SL_ON, &on, full) == PVR_S3D_S_LOW, "Off, just above the bottom: not 4.5 px");
            CHECK(fi != 21 || fabsf(pvr_s3d_slider_px(PVR_S3D_SL_ON, &on, full) - 6.3f) < 1e-5f, "On, just above the bottom: not 6.3 px");
            CHECK(pvr_s3d_slider_px(1.0f, &on, full) == full, "slider at the top: %g px, not %d",
                  (double)pvr_s3d_slider_px(1.0f, &on, full), fi);
            const f32 mid = pvr_s3d_slider_px(PVR_S3D_SL_ON + 0.5f * (1.0f - PVR_S3D_SL_ON), &on, full);
            CHECK(fabsf(mid - 0.5f * (low + full)) < 1e-4f, "top %d: slider half way up the line: %g px", fi, (double)mid);
            CHECK(pvr_s3d_slider_px(2.55f, &on, full) == full, "a reading above 1 (Azahar) is not held to the top");
            for (int k = 0; k <= 512; k++) {
                int a = 0, b = 0;
                const f32 sl = (f32)k / 512.0f;
                bad += fabsf(pvr_s3d_slider_px(sl, &a, full) - pvr_s3d_slider_px(sl, &b, 15.0f) * full / 15.0f) > 1e-4f;
            }
            CHECK(!bad, "top %d: %d places of the slider are not %g times the line of the setting Off", fi, bad, (double)(full / 15.0f));
            CHECK(pvr_s3d_slider_px(NAN, &on, full) == 0.0f && !on, "NaN is not the bottom");
            on = 0;
            CHECK(pvr_s3d_slider_px(-1.0f, &on, full) == 0.0f && !on, "a negative reading is not the bottom");
        }
        {   /* through the filter, as pvr_c3d.c's s3d_sample: never between 0 and the low end, never above the top; from the
             * middle on the setting is turned off, and nothing above 15 is shown any more */
            PvrS3dFilter fl = {0, 0};
            int on = 0, bad = 0;
            for (int r = 0; r < 4; r++)
                for (int k = 0; k <= 2 * 2048; k++) {
                    const int kk = k <= 2048 ? k : 4096 - k;
                    const f32 top = r < 2 || (r == 2 && k < 2048) ? full : 15.0f, lo = 4.5f * top / 15.0f - 1e-6f;
                    const f32 out = pvr_s3d_filter(&fl, pvr_s3d_slider_px((f32)kk / 2048.0f, &on, top), top);
                    if (out != 0.0f && (out < lo || out > top)) bad++;
                }
            CHECK(!bad, "top %d: the filtered strength: %d values outside 0 and the line", fi, bad);
        }
    }
    static const f32 pops[] = {0.0f, 0.25f, 0.5f, 0.9f};
    static const f32 strengths[] = {3.0f, 4.5f, 6.0f, 9.0f, 9.75f, 12.0f, 15.0f, 18.0f, 21.0f, 24.0f};
    const int nstr = (int)(sizeof strengths / sizeof *strengths);
    for (int d = 0; d < nstr; d++) {
        const f32 e0 = pvr_s3d_pop_eff(0.0f, strengths[d]);
        CHECK(e0 == 0.0f, "the game's P 0 at %g px: pop_eff %g", (double)strengths[d], (double)e0);
        if (strengths[d] <= 12.0f)
            for (int i = 0; i < 4; i++) {
                f32 e = pvr_s3d_pop_eff(pops[i], strengths[d]), h = pvr_s3d_pop_max(pops[i]);
                CHECK(memcmp(&e, &h, sizeof e) == 0, "%g px, P %g: pop_eff %.9g, held %.9g", (double)strengths[d],
                      (double)pops[i], (double)e, (double)h);
            }
    }
    CHECK(pvr_s3d_pop_eff(0.25f, 18.0f) == 0.25f && pvr_s3d_pop_eff(0.5f, 18.0f) == 6.0f / 18.0f,
          "18 px: Low %g High %g", (double)pvr_s3d_pop_eff(0.25f, 18.0f), (double)pvr_s3d_pop_eff(0.5f, 18.0f));
    CHECK(pvr_s3d_pop_eff(0.25f, 24.0f) == 0.25f && pvr_s3d_pop_eff(0.5f, 24.0f) == 0.25f,
          "24 px: Low %g High %g", (double)pvr_s3d_pop_eff(0.25f, 24.0f), (double)pvr_s3d_pop_eff(0.5f, 24.0f));
    CHECK(pvr_s3d_pop_eff(NAN, 24.0f) == 0.0f && pvr_s3d_pop_eff(0.0f, 24.0f) == 0.0f, "pop_eff of NaN and Off");
    /* the class rule's zn follows the shared pop-out: bit for bit pvr_s3d_zn(P, Zc) up to 12 px, the WORLD clamp's
     * knee (1 + pop_eff) / Zc at every strength, and Low and High at 24 px classify alike */
    static const f32 zcs[] = {15.0f, 40.0f, 50.0f, 100.0f};
    for (int d = 0; d < nstr; d++)
        for (int i = 0; i < 3; i++)
            for (int k = 0; k < 4; k++) {
                const f32 S = strengths[d], e = pvr_s3d_zn_eff(pops[i], S, zcs[k]);
                const f32 knee = (1.0f + pvr_s3d_pop_eff(pops[i], S)) / zcs[k], old = pvr_s3d_zn(pops[i], zcs[k]);
                CHECK(memcmp(&e, &knee, sizeof e) == 0, "%g px, P %g, Zc %g: zn %.9g, knee %.9g", (double)S,
                      (double)pops[i], (double)zcs[k], (double)e, (double)knee);
                if (S <= 12.0f)
                    CHECK(memcmp(&e, &old, sizeof e) == 0, "%g px, P %g, Zc %g: zn %.9g, held %.9g", (double)S,
                          (double)pops[i], (double)zcs[k], (double)e, (double)old);
            }
    {   /* a frame-wide layer of one 1/w between 1.25 / 50 and 1.5 / 50 (fractional pixels): the same class under Low
         * and High at 24 px (with zn of the configured P it is SCREEN under Low and WORLD under High) */
        const f32 zl = pvr_s3d_zn_eff(0.25f, 24.0f, 50.0f), zh = pvr_s3d_zn_eff(0.5f, 24.0f, 50.0f);
        const int cl = cls(0.5f, 0.5f, 639.5f, 400.5f, 0.028f, TSP_PLAIN, 0, zl, 640.0f);
        const int ch = cls(0.5f, 0.5f, 639.5f, 400.5f, 0.028f, TSP_PLAIN, 0, zh, 640.0f);
        CHECK(zl == zh && cl == ch, "24 px: zn Low %g High %g, a wide layer %s and %s", (double)zl, (double)zh,
              cname(cl), cname(ch));
    }
    /* the present's strength (pvr_s3d_present_px): a picture cut for the full strength (the game's PVR_S3D_S_MAX, or a
     * forced test strength) and shown at any slider strength bends on the cut's line (the shader's P' is the job's
     * pop_eff); a strength at or below the job's full one is passed as it is */
    int bad = 0, n = 0;
    static const f32 fulls[] = {3.0f, 6.0f, 12.0f, 15.0f, 21.0f, 24.0f};
    for (int f = 0; f < 6; f++)
        for (int i = 0; i < 3; i++)
            for (int k = 0; k <= 1024; k++) {
                const f32 fo = fulls[f], pe = pvr_s3d_pop_eff(pops[i], fo);
                const f32 s = (f32)k / 1024.0f * 24.0f, sp = pvr_s3d_present_px(s, fo);
                const f32 pp = pvr_s3d_pprime(pe, sp);
                n++;
                if (memcmp(&pp, &pe, sizeof pp) != 0 || sp > fo || (s <= fo && sp != s)) {
                    if (!bad++)
                        printf("FAIL: cut for %g, shown %g, P %g: present %g, P' %.9g, cut's %.9g\n", (double)fo,
                               (double)s, (double)pops[i], (double)sp, (double)pp, (double)pe);
                }
            }
    CHECK(!bad, "the present's strength: %d of %d cases off the cut's line", bad, n);
    CHECK(pvr_s3d_present_px(NAN, 15.0f) == 0.0f && pvr_s3d_present_px(-1.0f, 15.0f) == 0.0f &&
              pvr_s3d_present_px(15.2f, 15.0f) == 15.0f,
          "the present's strength: NaN, below 0, the filter's dead band");
}

int main(void) {
    check_classes();
    check_shift();
    check_filter();
    check_steps();
    if (g_fail)
        printf("%d of %d checks FAILED\n", g_fail, g_checks);
    else
        printf("%d checks: classes, shifts, vectors and the strength filter and the slider's strength as specified\n", g_checks);
    return g_fail ? 1 : 0;
}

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
 *    The Pop-out row's steps: P 0 (Off, the default: zn = 1 / Zc, nothing nearer than Zc moves, FRONT's vector
 *    zero), P 0.25 (Low) and P 0.5 (High, the worked example).
 * 3. The strength's filter: the dead band of 0.2 px (0.19 ignored, 0.21 taken), on at 0.5 px (not at 0.49), off
 *    below 0.4 px (not at 0.4), the clamps (NaN, < 0, > 12).
 * Exit code: 1 if any check failed. */
#include "core/video/pvr_s3d.h"

#include <math.h>
#include <stdio.h>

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
    /* the design's worked example: S 6, Zc 50, P 0.5 (Pop-out High); screen x = 200 (1 - ndc_y), so the move to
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
    /* the Pop-out row's steps: Off (P 0, the default) moves nothing nearer than Zc and leaves FRONT at screen depth;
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
    CHECK(pvr_s3d_filter(&fl, 0.0f) == 0.0f, "filter: 0 off");
    CHECK(pvr_s3d_filter(&fl, 0.45f) == 0.0f, "filter: 0.45 px still off");
    CHECK(pvr_s3d_filter(&fl, 0.5f) == 0.0f && fl.s == 0.45f, "filter: 0.5 px within the band of 0.45: S stays 0.45, off");
    CHECK(pvr_s3d_filter(&fl, 0.7f) == 0.7f && fl.on, "filter: 0.7 px on");
    CHECK(pvr_s3d_filter(&fl, 0.75f) == 0.7f, "filter: a change of 0.05 px is ignored");
    CHECK(pvr_s3d_filter(&fl, 0.85f) == 0.7f, "filter: 0.15 px ignored");
    CHECK(pvr_s3d_filter(&fl, 0.95f) == 0.95f, "filter: 0.25 px taken");
    CHECK(pvr_s3d_filter(&fl, 0.42f) == 0.42f && fl.on, "filter: 0.42 px stays on (hysteresis)");
    CHECK(pvr_s3d_filter(&fl, 0.35f) == 0.42f, "filter: 0.35 within the band of 0.42");
    CHECK(pvr_s3d_filter(&fl, 0.2f) == 0.0f && !fl.on, "filter: 0.2 px off");
    CHECK(pvr_s3d_filter(&fl, NAN) == 0.0f && fl.s == 0.0f, "filter: NaN is 0");
    CHECK(pvr_s3d_filter(&fl, 100.0f) == 12.0f, "filter: clamped to 12 px");
    CHECK(pvr_s3d_filter(&fl, -1.0f) == 0.0f && fl.s == 0.0f, "filter: negative is 0");
    /* the bounds themselves, each from a filter set up for it */
    PvrS3dFilter a = {0, 0};
    CHECK(pvr_s3d_filter(&a, 0.49f) == 0.0f && !a.on, "filter: 0.49 px stays off");
    a = (PvrS3dFilter){0, 0};
    CHECK(pvr_s3d_filter(&a, 0.5f) == 0.5f && a.on, "filter: 0.5 px turns on");
    CHECK(pvr_s3d_filter(&a, 0.75f) == 0.75f, "filter: 0.25 px taken");
    CHECK(pvr_s3d_filter(&a, 0.94f) == 0.75f, "filter: a change of 0.19 px is ignored");
    CHECK(pvr_s3d_filter(&a, 0.96f) == 0.96f, "filter: a change of 0.21 px is taken");
    a = (PvrS3dFilter){1.0f, 1};
    CHECK(pvr_s3d_filter(&a, 0.4f) == 0.4f && a.on, "filter: from on, 0.4 px stays on");
    a = (PvrS3dFilter){1.0f, 1};
    CHECK(pvr_s3d_filter(&a, 0.39f) == 0.0f && !a.on, "filter: from on, 0.39 px turns off");
}

int main(void) {
    check_classes();
    check_shift();
    check_filter();
    if (g_fail)
        printf("%d of %d checks FAILED\n", g_fail, g_checks);
    else
        printf("%d checks: classes, shifts, vectors and the strength filter as specified\n", g_checks);
    return g_fail ? 1 : 0;
}

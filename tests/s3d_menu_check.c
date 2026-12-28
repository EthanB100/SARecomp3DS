/* Stereo 3D in the game's menus: which page has depth, its layers (source/core/video/pvr_s3d_menu.h) and where they stand
 * (pvr_s3d.h pvr_s3d_vectors, pvr_s3d_wide), and how the game is asked for it (pvr_s3d_post.h pvr_s3d_sel_read).
 *
 * The pages here are made up, with the build and the 1/w of the game's own: the backdrop of 8 tiles of 256, a title
 * band, boxes with round corners of 7 pieces, texts and buttons on them, a window with its shadow, the far window of the
 * instruction pages, a character as near and as far as each of the game's in every pose measured, the title's water, the
 * pictures of the instruction pages. Checked:
 *  - only the character select has depth: without it every page is one flat layer, the title's water and a page's models
 *    included; with it, alone, with its character, with a window of its own, each of its layers is what the layer rule
 *    says; while another page fades into it or out of it, in both orders, that one stays flat and this one keeps its depth;
 *    a model or a window without the character select's own layers in the picture has none;
 *  - the game's state: the page that is open and the one that fades out, in a made up main RAM; no task, a pointer that is
 *    none, another page, a distance that is none give no page;
 *  - every layer of every page is what it should be, in any place on the picture and in any state of its opening;
 *  - no layer changes while a window opens, a page fades into another one, the character is still missing or reaches out
 *    with an arm or a rod, a highlight pulses, or one instruction picture fades into the next;
 *  - what lies on a window is never behind its panel, and what lies beside it stays on the page;
 *  - at every strength up to 24 px nothing stands in front of the screen; the layers stand one behind the other in the
 *    order backdrop, water, far picture, panel, page, window, and the character is between the page and the screen;
 *  - a layer over the whole picture covers it in both eyes, at both widths of the picture (400 and 320 dots), and the
 *    pieces of a layer stay closed at their seams;
 *  - the classes of a picture that is not of the menus have nothing to be widened by, and their vectors are the ones of
 *    before the menus had layers;
 *  - random pictures: classes in range, polygons without triangles and near layers left alone, no write past the end, and
 *    on the screen exactly what a slow search of its own finds on a window.
 * tests/run.sh also builds it against copies of the headers with one fault each: every copy must fail. */
#include "core/video/pvr_s3d_menu.h"
#include "core/video/pvr_s3d_post.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static long g_n, g_bad;
#define CHECK(c, ...) do { g_n++; if (!(c)) { if (g_bad++ < 12) { printf("  "); printf(__VA_ARGS__); printf("\n"); } } } while (0)

#define MAXT 4096
#define MAXP 1024
static PvrVert g_v[MAXT * 3];
static u32 g_tp[MAXT];
static PvrPoly g_p[MAXP];
static u8 g_want[MAXP], g_got[MAXP + 16];
static u32 g_nt, g_np;
#define ANY 255 /* no wish */

static void start(void) { g_nt = g_np = 0; memset(g_p, 0, sizeof g_p); }
static void tri(f32 x0, f32 y0, f32 z0, f32 x1, f32 y1, f32 z1, f32 x2, f32 y2, f32 z2) {
    PvrVert *v = &g_v[g_nt * 3];
    memset(v, 0, 3 * sizeof *v);
    v[0].x = x0, v[0].y = y0, v[0].z = z0, v[1].x = x1, v[1].y = y1, v[1].z = z1, v[2].x = x2, v[2].y = y2, v[2].z = z2;
    g_tp[g_nt++] = g_np - 1;
}
static void poly(u32 isp, int want) { g_p[g_np].isp = isp; g_want[g_np++] = (u8)want; }
/* a flat quad as the game's strips give it */
static void quad(f32 x0, f32 y0, f32 x1, f32 y1, f32 z, u32 isp, int want) {
    poly(isp, want);
    tri(x0, y0, z, x1, y0, z, x0, y1, z);
    tri(x0, y1, z, x1, y0, z, x1, y1, z);
}
/* a box with round corners of r: 4 corners, the left and right side, the middle over the whole height */
static void box(f32 x0, f32 y0, f32 x1, f32 y1, f32 r, f32 z, int want) {
    const f32 ym = y0 + r, yn = y1 - r;
    quad(x0, y0, x0 + r, ym, z, 0x100, want);
    quad(x1 - r, y0, x1, ym, z, 0x100, want);
    quad(x0, yn, x0 + r, y1, z, 0x100, want);
    quad(x1 - r, yn, x1, y1, z, 0x100, want);
    quad(x0, ym, x0 + r, yn, z, 0x100, want);
    quad(x1 - r, ym, x1, yn, z, 0x100, want);
    quad(x0 + r, y0, x1 - r, y1, z, 0x100, want);
}
static void sky(f32 z) { /* the tiles of 256 over 640 x 512 */
    for (int y = 0; y < 512; y += 256) {
        quad(0, (f32)y, 256, (f32)y + 256, z, 0x200, PVR_S3D_M_BACK);
        quad(256, (f32)y, 512, (f32)y + 256, z, 0x200, PVR_S3D_M_BACK);
        quad(512, (f32)y, 576, (f32)y + 256, z, 0x200, PVR_S3D_M_BACK);
        quad(576, (f32)y, 640, (f32)y + 256, z, 0x200, PVR_S3D_M_BACK);
    }
}
/* a model: a grid of n x n quads over a box, its 1/w from z0 (the sides) to z1 (the middle) */
static void model(f32 x0, f32 y0, f32 x1, f32 y1, f32 z0, f32 z1, int n, int want) {
    for (int j = 0; j < n; j++) {
        poly(0x300, want);
        for (int i = 0; i < n; i++) {
            f32 x[2], y[2], z[2][2];
            for (int k = 0; k < 2; k++) {
                x[k] = x0 + (x1 - x0) * (f32)(i + k) / (f32)n;
                y[k] = y0 + (y1 - y0) * (f32)(j + k) / (f32)n;
            }
            for (int a = 0; a < 2; a++)
                for (int b = 0; b < 2; b++) {
                    const f32 u = fabsf((f32)(i + b) * 2.0f / (f32)n - 1.0f), w = fabsf((f32)(j + a) * 2.0f / (f32)n - 1.0f);
                    z[a][b] = z0 + (z1 - z0) * (1.0f - (u > w ? u : w) * 0.97f - 0.03f * u * w);
                }
            tri(x[0], y[0], z[0][0], x[1], y[0], z[0][1], x[0], y[1], z[1][0]);
            tri(x[0], y[1], z[1][0], x[1], y[0], z[0][1], x[1], y[1], z[1][1]);
        }
    }
    const f32 xm = (x0 + x1) * 0.5f, ym = (y0 + y1) * 0.5f; /* parts whose first triangle has one 1/w: a triangle alone, two */
    poly(0x300, want);
    tri(xm, ym, z1, xm + 9, ym, z1, xm, ym + 9, z1);
    poly(0x300, want);
    tri(xm, ym, z1, xm + 9, ym, z1, xm, ym + 9, z1);
    tri(xm, ym + 9, z1, xm + 9, ym, z1, xm + 9, ym + 9, z1 * 0.99f);
}

/* a figure whose corners' 1/w are spread as q says: n points (share of the corners, 1/w), both rising, from 0 to 1 */
static void figure(const f32 (*q)[2], int n, int want) {
    enum { P = 60, M = P * 9 };
    for (int p = 0, i = 0; p < P; p++) {
        poly(0x300, want);
        for (int t = 0; t < 3; t++) {
            f32 z[3];
            for (int k = 0; k < 3; k++, i++) {
                const f32 u = (f32)i / (f32)(M - 1);
                int j = 1;
                while (j < n - 1 && u > q[j][0]) j++;
                z[k] = q[j - 1][1] + (q[j][1] - q[j - 1][1]) * (u - q[j - 1][0]) / (q[j][0] - q[j - 1][0]);
            }
            const f32 x = 240.0f + (f32)(p % 10) * 15.0f, y = (z[0] > 0.04f ? -40.0f : 80.0f) + (f32)(p / 10) * 40.0f;
            tri(x, y, z[0], x + 15, y, z[1], x, y + 30, z[2]);
        }
    }
}

/* the picture's classes as the renderer makes them: the basic rule, then the menus' */
static PvrS3dMenu g_m;
static void basic(void) {
    const PvrS3dClassIn ci = {1, pvr_s3d_zn_eff(0.0f, PVR_S3D_S_MAX, 40.0f), 640.0f, 1, 0, 1};
    memset(g_got, PVR_S3D_WORLD, sizeof g_got);
    for (u32 t = 0, prev = ~0u; t < g_nt; t++) {
        const u32 pi = g_tp[t];
        if (pi == prev) continue;
        prev = pi;
        const int c = pvr_s3d_class_ex(&g_v[t * 3], g_p[pi].isp, g_p[pi].tsp, &ci);
        g_got[pi] = (u8)(c == PVR_S3D_FRONT ? PVR_S3D_SCREEN : c);
    }
}
static void classify(void) {
    basic();
    pvr_s3d_menu_classes(&g_m, g_v, g_tp, g_nt, g_p, g_np, 640.0f, 480.0f, g_got);
}
static void page(const char *what, f32 arg) {
    classify();
    for (u32 i = 0; i < g_np; i++)
        CHECK(g_got[i] < PVR_S3D_NCLASS && (g_want[i] == ANY || g_got[i] == g_want[i]), "%s (%g): polygon %u is %u, should be %u", what, (double)arg, i, g_got[i], g_want[i]);
}

/* the game's own numbers: page layers from 1/60,000 on (the character select's; g_dist: another page's), each 2 nearer than
 * the last one */
static f32 g_dist = 60000.0f;
static f32 layer(int k) { return 1.0f / (g_dist - 2.0f * (f32)k); }
static void title_band(int want) {
    quad(0, 32, 256, 64, layer(20), 0x400, want);
    quad(256, 32, 560, 64, layer(20), 0x400, want);
    quad(30, 34, 250, 62, layer(21), 0x400, want); /* its text */
}
static void window(f32 x0, f32 y0, f32 x1, f32 y1) {
    box(x0 + 8, y0 + 8, x1 + 8, y1 + 8, 16, 0.0493f, PVR_S3D_M_WIN); /* the shadow */
    box(x0, y0, x1, y1, 16, 0.0625f, PVR_S3D_M_WIN);
    const f32 m = (y0 + y1) * 0.5f;
    quad(x0 + 20, m - 10, x1 - 20, m + 10, 0.0714f, 0x400, PVR_S3D_SCREEN);
    quad(x0 + 24, m - 8, x1 - 24, m + 8, 0.0833f, 0x400, PVR_S3D_SCREEN);
    quad(x0 + 18, m - 12, x1 - 18, m + 12, 0.1f, 0x400, PVR_S3D_SCREEN); /* the highlight */
}
/* the Options page: a panel, icons and names on it, one of the icons a box itself, a button beside it, maybe a window */
static void options(f32 dx, f32 dy, f32 win) {
    start();
    sky(layer(0));
    title_band(PVR_S3D_M_PAGE);
    box(54 + dx, 88 + dy, 588 + dx, 390 + dy, 16, layer(2), PVR_S3D_M_PANEL);
    for (int i = 0; i < 6; i++) {
        const f32 x = 108 + dx + (f32)(i % 3) * 160, y = 96 + dy + (f32)(i / 3) * 150;
        if (i == 4) box(x, y, x + 96, y + 96, 16, layer(5), PVR_S3D_M_PAGE);
        else quad(x, y, x + 96, y + 96, layer(5), 0x400, PVR_S3D_M_PAGE);
        quad(x - 20, y + 104, x + 120, y + 126, layer(6), 0x400, PVR_S3D_M_PAGE);
        quad(x - 10, y + 106, x + 110, y + 124, layer(8), 0x400, PVR_S3D_M_PAGE);
    }
    quad(214, 404, 426, 428, layer(6), 0x400, PVR_S3D_M_PAGE);
    if (win > 0.0f) window(320 - 280 * win, 320 - 45 * win, 320 + 280 * win, 320 + 45 * win);
}
/* the character select: the ring, names on it, the character (missing: 0), a bar below */
static void character(int there, f32 z0, f32 z1, int cls) {
    start();
    sky(layer(0));
    title_band(PVR_S3D_M_PAGE);
    quad(164, 90, 460, 400, layer(3), 0x400, PVR_S3D_M_PAGE);
    for (int i = 0; i < 6; i++) quad(40 + (f32)i * 90, 100 + (f32)(i % 3) * 60, 130 + (f32)i * 90, 130 + (f32)(i % 3) * 60, layer(5), 0x400, PVR_S3D_M_PAGE);
    if (there) model(240, 80, 400, 340, z0, z1, 12, cls);
    quad(0, 390, 640, 440, layer(7), 0x400, PVR_S3D_M_PAGE);
    quad(170, 392, 470, 420, layer(9), 0x400, PVR_S3D_M_PAGE);
}
/* a window 100 units away with two buttons, as at the end of the instruction pages: its panel farther away than the page's
 * title. y: its middle; open: its size, over 1 for a moment while it opens; x: how far it lies aside */
static f32 far_z(f32 n) { return 1.0f / (100.0f - n); }
static void far_window(f32 x, f32 y, f32 open) {
    const f32 h = 44 * open;
    x += 320;
    box(x - 240 * open, y - h, x + 240 * open, y + h, h > 16 ? 16 : h, far_z(4), PVR_S3D_M_WIN);
    for (int i = 0; i < 2; i++) {
        const f32 m = x + (i ? 120.0f : -120.0f) * open, w = (i ? 52.0f : 62.0f) * open, b = (i ? 26.0f : 31.0f) * open;
        quad(m - w, y - b, m + w, y + b, far_z(6.3f), 0x400, PVR_S3D_SCREEN);
        quad(m - w, y - b, m + w, y + b, far_z(6.6f), 0x400, PVR_S3D_SCREEN);
        quad(m - 1.24f * w, y - b * 0.3f, m + 1.24f * w, y + b * 0.3f, far_z(8), 0x400, PVR_S3D_SCREEN);
        if (!i) quad(m - w, y - b, m + w, y + b, far_z(10), 0x400, PVR_S3D_SCREEN); /* the highlight */
    }
}
/* an instruction page: no backdrop, a picture far behind (or two, one fading into the other), a box that opens */
static void instruction(int pictures, f32 open) {
    start();
    if (pictures) {
        quad(20, 185, 276, 441, 5e-5f, 0x400, PVR_S3D_M_DEEP);
        quad(276, 185, 532, 441, 5e-5f, 0x400, PVR_S3D_M_DEEP);
        if (pictures > 1) {
            quad(20, 185, 276, 441, 5.0025e-5f, 0x400, PVR_S3D_M_DEEP);
            quad(276, 185, 532, 441, 5.0025e-5f, 0x400, PVR_S3D_M_DEEP);
        }
    }
    if (open > 0.0f) box(400 - 206 * open, 170 - 90 * open, 400 + 206 * open, 170 + 90 * open, open > 0.18f ? 16 : 90 * open, 1e-4f, PVR_S3D_M_PANEL);
    if (open >= 1.0f)
        for (int i = 0; i < 4; i++) quad(210, 90 + (f32)i * 40, 600, 120 + (f32)i * 40, 1.001e-4f, 0x400, PVR_S3D_M_PAGE);
    quad(0, 32, 560, 64, 0.01f, 0x400, PVR_S3D_M_PAGE);
    quad(260, 410, 620, 440, 0.0125f, 0x400, PVR_S3D_M_PAGE);
    quad(32, 42, 288, 74, far_z(10), 0x400, PVR_S3D_M_PAGE); /* the title: as near as a far window's highlight */
}
static void title(void) {
    start();
    model(-20, -10, 660, 490, 0.0227f, 0.0273f, 16, PVR_S3D_M_MESH);
    quad(96, 100, 580, 330, 1.0f, 0x400, PVR_S3D_SCREEN); /* the logo */
    quad(200, 370, 440, 392, 1.0f, 0x400, PVR_S3D_SCREEN);
}

static void pages(void) {
    title();
    page("title", 0);
    for (int i = -2; i <= 2; i++) {
        options((f32)i * 10, (f32)i * 5, 0);
        page("Options", (f32)i);
    }
    for (int i = 1; i <= 40; i++) { /* a window that opens */
        options(0, 0, (f32)i / 40.0f);
        page("Options, a window opens", (f32)i / 40.0f);
    }
    character(0, 0, 0, 0);
    page("character select before the character", 0);
    for (int i = 0; i <= 20; i++) {
        character(1, 0.0372f + 0.0001f * (f32)i, 0.058f + 0.0005f * (f32)i, PVR_S3D_M_MODEL);
        page("character select", (f32)i);
        character(1, 0.0185f, 0.032f + 0.0001f * (f32)i, PVR_S3D_M_MODEL2);
        page("character select, a large one", (f32)i);
    }
    for (int pics = 0; pics <= 2; pics++)
        for (int i = 0; i <= 40; i++) {
            instruction(pics, (f32)i / 40.0f);
            page(pics > 1 ? "instruction page, two pictures" : "instruction page", (f32)i / 40.0f);
        }
    instruction(0, 1.0f);
    page("instruction page without a picture", 1);
    for (int pics = 0; pics <= 2; pics++) /* the window at the end of the pages, over the text's box and below it */
        for (int i = 1; i <= 44; i++)
            for (int k = 0; k < 3; k++) {
                instruction(pics, 1.0f);
                far_window((f32)(k - 1) * 40, 170 + (f32)k * 70, (f32)i / 40.0f);
                page("instruction page, a window opens", (f32)i / 40.0f);
            }
    { /* on a far window: wider than its panel; not on it: farther away than its panel, or with the middle beside it */
        instruction(1, 1.0f);
        far_window(0, 240, 1);
        quad(120, 230, 632, 250, far_z(8), 0x400, PVR_S3D_SCREEN);
        quad(200, 180, 300, 230, far_z(8), 0x400, PVR_S3D_SCREEN);
        quad(100, 220, 300, 260, 0.0103f, 0x400, PVR_S3D_M_PAGE);
        quad(500, 200, 630, 280, far_z(8), 0x400, PVR_S3D_M_PAGE);
        quad(20, 200, 130, 280, far_z(8), 0x400, PVR_S3D_M_PAGE);
        quad(200, 150, 300, 230, far_z(8), 0x400, PVR_S3D_M_PAGE);
        quad(200, 250, 300, 330, far_z(8), 0x400, PVR_S3D_M_PAGE);
        page("on a far window and beside it", 0);
        start(); /* a page with neither a panel nor a backdrop: its far bands go behind, the window stays whole */
        quad(0, 32, 560, 64, 0.01f, 0x400, PVR_S3D_M_DEEP);
        quad(0, 400, 560, 440, 0.0299f, 0x400, PVR_S3D_M_PAGE);
        far_window(0, 240, 1);
        page("a far window and far bands", 0);
        character(1, 0.0376f, 0.0586f, PVR_S3D_M_MODEL);
        far_window(0, 240, 1);
        page("a far window over the character select", 0);
        start(); /* the windows that are kept, and one more */
        sky(layer(0));
        for (int i = 0; i < PVR_S3D_M_WINS + 2; i++) {
            const f32 y = 10 + (f32)i * 70, z = 0.0101f + 0.001f * (f32)i;
            box(100, y, 500, y + 60, 16, z, PVR_S3D_M_WIN);
            quad(200, y + 20, 400, y + 40, z + 0.0005f, 0x400, i < PVR_S3D_M_WINS ? PVR_S3D_SCREEN : PVR_S3D_M_PAGE);
        }
        page("many far windows", 0);
    }
    { /* the figures: corners' 1/w (share, 1/w) as measured over their poses, the game's nearest, farthest and middle ones */
        static const struct { const char *who; int cls, n; f32 q[5][2]; } f[] = {
            {"a large one", PVR_S3D_M_MODEL2, 3, {{0, 0.0184f}, {0.5f, 0.0255f}, {1, 0.0339f}}},
            {"a large one with a rod held out", PVR_S3D_M_MODEL2, 4, {{0, 0.0190f}, {0.5f, 0.0269f}, {0.88f, 0.0355f}, {1, 0.0866f}}},
            {"a large one with an arm held out", PVR_S3D_M_MODEL2, 4, {{0, 0.0207f}, {0.5f, 0.0249f}, {0.93f, 0.0355f}, {1, 0.0537f}}},
            {"the question mark", PVR_S3D_M_MODEL2, 3, {{0, 0.0285f}, {0.5f, 0.0299f}, {1, 0.0327f}}},
            {"a small one, turned away", PVR_S3D_M_MODEL, 3, {{0, 0.0376f}, {0.5f, 0.0436f}, {1, 0.0511f}}},
            {"a small one, turned here", PVR_S3D_M_MODEL, 3, {{0, 0.0449f}, {0.5f, 0.0551f}, {1, 0.0673f}}},
            {"a small one with a fist held out", PVR_S3D_M_MODEL, 3, {{0, 0.0361f}, {0.5f, 0.0469f}, {1, 0.0772f}}},
            /* farther than the game goes: nearly half of it held out, or an arm behind it */
            {"a large one, much of it held out", PVR_S3D_M_MODEL2, 4, {{0, 0.0184f}, {0.5f, 0.0269f}, {0.55f, 0.0355f}, {1, 0.0866f}}},
            {"a small one with an arm behind it", PVR_S3D_M_MODEL, 4, {{0, 0.0190f}, {0.3f, 0.0350f}, {0.5f, 0.0450f}, {1, 0.0600f}}},
        };
        for (int i = 0; i < (int)(sizeof f / sizeof *f); i++) {
            start();
            sky(layer(0));
            quad(164, 90, 460, 400, layer(3), 0x400, PVR_S3D_M_PAGE);
            figure(f[i].q, f[i].n, f[i].cls);
            page(f[i].who, 0);
            f32 v[PVR_S3D_NCLASS][4];
            pvr_s3d_vectors(PVR_S3D_S_MAX, 1, 40.0f, 0.0f, 1.0f, 0, v);
            const f32 mid = f[i].q[0][0] < 0.5f && f[i].q[1][0] == 0.5f ? f[i].q[1][1] : f[i].q[2][1];
            CHECK(pvr_s3d_eval(v[g_got[g_np - 1]], mid) > 0.85f * pvr_s3d_eval(v[PVR_S3D_M_PAGE], 1e-4f), "%s: does not stand before the page",
                  f[i].who);
        }
        for (int i = 1; i <= 40; i++) { /* the rod comes nearer and goes back: no jump */
            const f32 q[4][2] = {{0, 0.0185f}, {0.5f, 0.0260f}, {0.88f, 0.0330f}, {1, 0.0330f + 0.0014f * (f32)i}};
            start();
            sky(layer(0));
            figure(q, 4, PVR_S3D_M_MODEL2);
            page("a large one holds out a rod", q[3][1]);
        }
    }
    { /* the limits between the kinds, as their constants name them */
        start();
        sky(layer(0));
        box(50, 50, 200, 200, 16, 0.00099f, PVR_S3D_M_PANEL);
        box(250, 50, 400, 200, 16, 0.00101f, PVR_S3D_M_WIN);
        quad(50, 300, 90, 320, 0.0299f, 0x400, PVR_S3D_M_PAGE);
        quad(100, 300, 140, 320, 0.0301f, 0x400, PVR_S3D_M_WIN);
        quad(150, 300, 190, 320, 0.0549f, 0x400, PVR_S3D_M_WIN);
        quad(200, 300, 240, 320, 0.0551f, 0x400, PVR_S3D_SCREEN);
        page("the limits", 0);
    }
    { /* one page fades into the next: both are there, and the layers of each are what they were alone */
        options(0, 0, 0);
        const u32 np = g_np;
        sky(layer(40));
        quad(0, 32, 560, 64, layer(60), 0x400, PVR_S3D_M_PAGE);
        quad(60, 200, 580, 300, layer(1), 0x400, PVR_S3D_M_PAGE); /* farther than the other page's panel */
        page("a page fades into the next", (f32)np);
        CHECK(g_m.nback == 2, "two backdrops: %u", g_m.nback);
    }
    { /* what a panel stands before is not in front of it */
        options(0, 0, 0);
        quad(80, 70, 300, 100, layer(1), 0x400, PVR_S3D_M_DEEP);
        page("a picture behind a panel", 0);
    }
    { /* a box at the picture's side stays on the page, whose layer is widened */
        start();
        sky(layer(0));
        box(0, 100, 300, 300, 16, layer(2), PVR_S3D_M_PAGE);
        box(330, 100, 640, 300, 16, layer(3), PVR_S3D_M_PAGE);
        box(200, 310, 440, 400, 16, layer(4), PVR_S3D_M_PANEL);
        page("boxes at the sides", 0);
    }
    { /* tiles that do not cover the picture are no backdrop, and a page of which nothing is known is one layer */
        for (int miss = 0; miss < 8; miss++) {
            start();
            sky(layer(0));
            for (u32 t = 0; t < g_nt; t++) if (g_tp[t] == (u32)miss) for (int k = 0; k < 3; k++) g_v[t * 3 + k].x += 8.0f;
            memset(g_want, PVR_S3D_M_PAGE, 8);
            title_band(PVR_S3D_M_PAGE);
            page("a backdrop with a gap", (f32)miss);
        }
    }
    { /* near layers keep the basic rule's class: SCREEN, and a light (added to the picture) FAR */
        start();
        sky(layer(0));
        quad(100, 100, 400, 200, 0.5f, 0x400, PVR_S3D_SCREEN);
        quad(100, 100, 400, 200, 10.0f, 0x400, PVR_S3D_SCREEN);
        page("near layers", 0);
    }
}

/* ---- only the character select has depth ---- */
/* the picture as the renderer classes it; what: 0 all of it on the screen, else as g_want says */
static void whole(const PvrS3dSel *sel, int depth, const char *what, f32 arg) {
    basic();
    pvr_s3d_menu_picture(sel, g_v, g_tp, g_nt, g_p, g_np, 640.0f, 480.0f, g_got);
    for (u32 i = 0; i < g_np; i++)
        CHECK(g_got[i] == (depth ? g_want[i] : PVR_S3D_SCREEN), "%s (%g): polygon %u is %u, should be %u", what, (double)arg, i, g_got[i],
              depth ? g_want[i] : 0);
    CHECK(g_got[g_np] == PVR_S3D_WORLD, "%s: written past the end", what);
}
static void flat_from(u32 a, u32 b) { memset(g_want + a, PVR_S3D_SCREEN, b - a); }
/* the pages of g_dist appended to the picture that is there: k 0 a list as the main menu or Options has it, 1 also a panel */
static void other_page(int k) {
    const u32 a = g_np;
    sky(layer(2));
    title_band(0);
    if (k) box(54, 88, 588, 390, 16, layer(3), 0);
    for (int i = 0; i < 5; i++) quad(100, 100 + (f32)i * 50, 540, 140 + (f32)i * 50, layer(4 + i % 3), 0x400, 0);
    flat_from(a, g_np);
}
static void only_one_page(void) {
    const PvrS3dSel none = {0.0f, 0}, fading = {60000.0f, 0}, open = {60000.0f, 1};
    title();
    whole(&none, 0, "the title", 0);
    options(0, 0, 1);
    whole(&none, 0, "Options, a window", 0);
    for (int pics = 0; pics <= 2; pics++) {
        instruction(pics, 1.0f);
        far_window(0, 240, 1);
        whole(&none, 0, "an instruction page", (f32)pics);
    }
    character(1, 0.0376f, 0.0586f, 0);
    poly(0x400, 0), g_p[g_np - 1].tsp = 4u << 29 | 1u << 26; /* a light over it */
    tri(100, 100, 0.5f, 200, 100, 0.5f, 100, 200, 0.5f);
    whole(&none, 0, "a page with a figure that is not the character select", 0);
    for (int w = 0; w < 2; w++) {
        const PvrS3dSel *const s = w ? &open : &fading;
        character(0, 0, 0, 0);
        whole(s, 1, "the character select, no character yet", (f32)w);
        character(1, 0.0376f, 0.0586f, PVR_S3D_M_MODEL);
        whole(s, 1, "the character select", (f32)w);
        character(1, 0.0185f, 0.0330f, PVR_S3D_M_MODEL2);
        const u32 a = g_np;
        window(40, 140, 600, 220);
        if (!w) flat_from(a, g_np); /* it has not faded in, or fades out: the window is another page's */
        whole(s, 1, "the character select, a window", (f32)w);
    }
    static const f32 at[] = {59000.0f, 58000.0f, 57000.0f, 53000.0f, 51000.0f, 61000.0f}; /* the other pages' distances; none is
                                                                                          * farther in the game */
    for (int i = 0; i < 6; i++)
        for (int k = 0; k < 2; k++)
            for (int first = 0; first < 2; first++)
                for (int there = 0; there < 2; there++) {
                    if (first) { /* the other page's polygons before this one's */
                        start();
                        g_dist = at[i];
                        other_page(k);
                        g_dist = 60000.0f;
                        const u32 b = g_np;
                        sky(layer(2));
                        title_band(PVR_S3D_M_PAGE);
                        quad(164, 90, 460, 400, layer(3), 0x400, PVR_S3D_M_PAGE);
                        if (there) model(240, 80, 400, 340, 0.0376f, 0.0586f, 12, PVR_S3D_M_MODEL);
                        CHECK(b > 8, "the other page is empty");
                    } else {
                        character(there, 0.0376f, 0.0586f, PVR_S3D_M_MODEL);
                        g_dist = at[i];
                        other_page(k);
                        g_dist = 60000.0f;
                    }
                    const u32 a = g_np; /* the other page's window goes out over this one that comes */
                    window(200, 136, 430, 336);
                    flat_from(a, g_np);
                    whole(&fading, 1, "another page and the character select", at[i]);
                }
    for (int i = 0; i < 6; i++) { /* the game's state stays for a moment, and the picture has none of its layers */
        start();
        g_dist = at[i];
        other_page(1);
        g_dist = 60000.0f;
        model(240, 80, 400, 340, 0.0376f, 0.0586f, 12, 0);
        window(200, 136, 430, 336);
        whole(&open, 0, "another page alone", at[i]);
    }
    character(1, 0.0376f, 0.0586f, PVR_S3D_M_MODEL); /* the picture's end before its polygons' */
    basic();
    const u32 np = g_np / 2;
    memset(g_got + np, 77, sizeof g_got - np);
    pvr_s3d_menu_picture(&open, g_v, g_tp, g_nt, g_p, np, 640.0f, 480.0f, g_got);
    for (u32 i = np; i < sizeof g_got; i++) CHECK(g_got[i] == 77, "written past the end: %u", i);
}

/* ---- the game's state ---- */
#define RAM 0x1000000u
static void w32(u8 *r, u32 a, u32 v) { memcpy(r + (a & (RAM - 1)), &v, 4); }
static void game_state(void) {
    u8 *const r = calloc(1, RAM);
    if (!r) { CHECK(0, "no memory"); return; }
    enum { MT = 0x8C400100, MD = 0x8C400200, ST = 0x8C500100, SD = 0x8C500200 };
    PvrS3dSel s = pvr_s3d_sel_read(r, RAM);
    CHECK(s.z == 0.0f && !s.win, "empty memory");
    union { f32 f; u32 u; } b;
    b.f = 60000.0f;
#define SET() (w32(r, 0x8C960AE8, MT), w32(r, MT + 0x2C, MD), w32(r, 0x8C960DC0, ST), w32(r, ST + 0x2C, SD), w32(r, SD + 0xC, b.u))
    SET();
    for (u32 open = 0; open <= 16; open++)
        for (u32 last = 0; last <= 16; last++)
            for (u32 shown = 0; shown <= 16; shown++) {
                w32(r, MD + 4, open), w32(r, MD + 8, last), w32(r, MD + 12, shown);
                s = pvr_s3d_sel_read(r, RAM);
                CHECK(s.z == (open == 1 || last == 1 ? 60000.0f : 0.0f) && s.win == (open == 1 && shown == 1), "open %u, before %u, faded in %u: %g %d",
                      open, last, shown, (double)s.z, s.win);
            }
    w32(r, MD + 4, 1), w32(r, MD + 8, 7), w32(r, MD + 12, 1);
    static const u32 where[4] = {0x8C960AE8, MT + 0x2C, 0x8C960DC0, ST + 0x2C};
    static const u32 no[] = {0, 0xFFFFFFFFu, 0x3F800000u, 0x8D000000u, 0x8C400101u, 0x8C400102u, 0x0B000000u, 0xA05F8000u};
    for (int k = 0; k < 4; k++)
        for (int i = 0; i < (int)(sizeof no / sizeof *no); i++) {
            SET();
            w32(r, where[k], no[i]);
            s = pvr_s3d_sel_read(r, RAM);
            CHECK(s.z == 0.0f && !s.win, "the pointer %d as %08X", k, no[i]);
        }
    static const u32 to[4] = {MT, MD, ST, SD}, area[] = {0x80000000u, 0x8D000000u, 0x8BC00000u, 0xFF000000u};
    for (int k = 0; k < 4; k++)
        for (int i = 0; i < 4; i++) { /* outside main RAM, and its low bits name the right place */
            SET();
            w32(r, where[k], (area[i] & 0xFF000000u) | (to[k] & 0xFFFFFFu));
            s = pvr_s3d_sel_read(r, RAM);
            CHECK(s.z == 0.0f && !s.win, "the pointer %d into %08X", k, area[i]);
        }
    static const u32 dist[] = {0, 0x7FC00000u, 0x7F800000u, 0xC76A6000u, 0x3F800000u, 0x43FA0000u, 0x4B000000u}; /* NaN, inf, -60000, 1, 500, 8M */
    for (int i = 0; i < (int)(sizeof dist / sizeof *dist); i++) {
        SET();
        w32(r, SD + 0xC, dist[i]);
        s = pvr_s3d_sel_read(r, RAM);
        CHECK(s.z == 0.0f && !s.win, "the distance %08X", dist[i]);
    }
    SET();
    w32(r, 0x8C960AE8, 0x0C400100), w32(r, MT + 0x2C, 0xAC400200); /* the same memory by its other names */
    s = pvr_s3d_sel_read(r, RAM);
    CHECK(s.z == 60000.0f && s.win, "the memory's other names");
    free(r);
}

/* ---- where the layers stand ---- */
static f32 shift(const f32 vec[4], f32 z, int eye) { return -200.0f * pvr_s3d_eval(vec, z) * (f32)eye; } /* px behind the screen */
static void depths(void) {
    for (int i = 1; i <= 48; i++) {
        const f32 s = (f32)i * 0.5f;
        for (int eye = -1; eye <= 1; eye += 2) {
            f32 v[PVR_S3D_NCLASS][4];
            pvr_s3d_vectors(s, eye, 40.0f, 0.0f, 1.0f, 0, v);
            const f32 back = shift(v[PVR_S3D_M_BACK], 1e-5f, eye), deep = shift(v[PVR_S3D_M_DEEP], 5e-5f, eye),
                      panel = shift(v[PVR_S3D_M_PANEL], 1e-4f, eye), pg = shift(v[PVR_S3D_M_PAGE], 1e-4f, eye),
                      win = shift(v[PVR_S3D_M_WIN], 0.06f, eye);
            CHECK(back > deep && deep > panel && panel > pg && pg > win && win > 0.0f, "S %g: the order of the layers", (double)s);
            CHECK(back <= s && shift(v[PVR_S3D_SCREEN], 0.08f, eye) == 0.0f, "S %g: the backdrop's and the screen's place", (double)s);
            CHECK(back - panel > 0.25f * s, "S %g: the backdrop is clearly behind a panel", (double)s);
            for (int c = 0; c < PVR_S3D_NCLASS; c++)
                for (int k = 0; k <= 100; k++) {
                    const f32 z = 1e-5f * powf(10.0f, (f32)k * 0.08f);
                    CHECK(shift(v[c], z, eye) >= 0.0f, "S %g: class %d at %g stands in front of the screen", (double)s, c, (double)z);
                }
            f32 last = 1e9f;
            for (f32 z = 0.0227f; z <= 0.0273f; z += 0.0002f) {
                const f32 m = shift(v[PVR_S3D_M_MESH], z, eye);
                CHECK(m < back && m > deep && m <= last, "S %g: the water at %g", (double)s, (double)z);
                CHECK(m <= v[PVR_S3D_M_MESH][3] * 200.0f, "S %g: the water at %g moves more than it is widened", (double)s, (double)z);
                last = m;
            }
            for (int far2 = 0; far2 < 2; far2++) {
                const int c = far2 ? PVR_S3D_M_MODEL2 : PVR_S3D_M_MODEL;
                last = 1e9f;
                for (f32 z = 0.0672f; z <= 0.18f; z += 0.002f) /* an arm or a rod held out: up to the screen, not before it */
                    CHECK(shift(v[c], far2 ? z * 0.5f : z, eye) == 0.0f, "S %g: the character at %g is not on the screen", (double)s, (double)z);
                for (f32 z = 0.0372f; z <= 0.0672f; z += 0.0005f) {
                    const f32 m = shift(v[c], far2 ? z * 0.5f : z, eye);
                    CHECK(m >= 0.0f, "S %g: the character at %g is in front of the screen", (double)s, (double)z);
                    CHECK(m <= pg + 0.01f * s, "S %g: the character at %g is behind the page", (double)s, (double)z);
                    CHECK(m <= last, "S %g: the character at %g: nearer is not nearer", (double)s, (double)z);
                    last = m;
                }
                const f32 depth = shift(v[c], far2 ? 0.0186f : 0.0372f, eye) - shift(v[c], far2 ? 0.0336f : 0.0672f, eye);
                CHECK(depth > 0.1f * s, "S %g: the character is flat (%g)", (double)s, (double)depth);
            }
            /* the classes outside the menus: as before the menus had layers */
            const f32 a = (f32)(-eye) * s / 200.0f;
            const f32 old[4][4] = {{0}, {a, -40.0f, -0.0f, 0}, {-0.0f * a, 0, 0, 0}, {a, 0, 0, 0}};
            for (int c = 0; c < 4; c++)
                for (int k = 0; k < 4; k++) CHECK(v[c][k] == old[c][k], "S %g: class %d's vector, number %d", (double)s, c, k);
        }
    }
}

/* ---- the edges and the seams: the placement as the renderer and the chip make it, in dots of the 400 ---- */
static f32 place(const f32 vec[4], f32 x, f32 z, f32 topw, int eye) {
    const f32 x0 = (400.0f - topw) * 0.5f, wide = pvr_s3d_wide(vec, topw);
    const f32 xform = -(topw / 200.0f) / 640.0f * wide, kpos = (1.0f - x0 / 200.0f) * wide;
    const f32 ndc = kpos + xform * x + (f32)eye * pvr_s3d_eval(vec, z);
    return 200.0f * (1.0f - ndc);
}
static void edges(void) {
    static const f32 tw[2] = {400.0f, 320.0f};
    for (int w = 0; w < 2; w++)
        for (int i = 0; i <= 48; i++) {
            const f32 s = (f32)i * 0.5f, l = (400.0f - tw[w]) * 0.5f, r = 400.0f - l;
            f32 v[PVR_S3D_NCLASS][4];
            pvr_s3d_vectors(s, +1, 40.0f, 0.0f, 1.0f, 0, v); /* the right eye's for both: the chip gives the sign */
            static const int cl[4] = {PVR_S3D_M_BACK, PVR_S3D_M_MESH, PVR_S3D_M_DEEP, PVR_S3D_M_PAGE};
            static const f32 most[4] = {PVR_S3D_MT_BACK, PVR_S3D_MT_MESH, PVR_S3D_MT_DEEP, PVR_S3D_MT_PAGE};
            for (int c = 0; c < 4; c++)
                for (int eye = -1; eye <= 1; eye += 2)
                    for (int k = 0; k < 6; k++) {
                        const f32 z = cl[c] == PVR_S3D_M_MESH ? 0.0227f + 0.0009f * (f32)k : 1e-5f * (f32)(k + 1);
                        const f32 a = place(v[cl[c]], 0.0f, z, tw[w], eye), b = place(v[cl[c]], 640.0f, z, tw[w], eye);
                        CHECK(a <= l + 0.001f && b >= r - 0.001f, "S %g, class %d, %g dots: the picture opens at a side (%g .. %g)",
                              (double)s, cl[c], (double)tw[w], (double)a, (double)b);
                        const f32 out = 2.0f * most[c] * s + 0.001f; /* widened by the most it moves, and moved by it */
                        CHECK(a >= l - out && b <= r + out, "S %g, class %d: widened too much", (double)s, cl[c]);
                    }
            for (int c = 0; c < PVR_S3D_NCLASS; c++) {
                CHECK(c >= PVR_S3D_M_BACK || v[c][3] == 0.0f, "class %d is not of the menus and is widened", c);
                if (v[c][3] == 0.0f) CHECK(pvr_s3d_wide(v[c], tw[w]) == 1.0f, "class %d: not to be widened, and is", c);
            }
        }
}

/* ---- random pictures ---- */
static u32 g_seed = 1;
static u32 rnd(u32 n) { g_seed = g_seed * 1664525u + 1013904223u; return (g_seed >> 8) % n; }
/* what the rule must say of polygon pi, a flat one behind the windows (1/w under PVR_S3D_M_ZWIN): 1 when it lies on one of
 * the first far windows, found from the panels' own classes: 7 polygons a panel, in the order of the picture, the first
 * at its left side, the second at its right one, the last over its whole height (a small panel's corners are higher) */
static int on_a_window(const f32 (*bb)[4], const f32 *pz, const u8 *has, u32 np, u32 pi) {
    const f32 x = (bb[pi][0] + bb[pi][2]) * 0.5f, y = (bb[pi][1] + bb[pi][3]) * 0.5f;
    f32 b[4] = {0};
    int k = 0, wins = 0;
    for (u32 i = 0; i < np && wins < PVR_S3D_M_WINS; i++) {
        if (!has[i] || g_got[i] != PVR_S3D_M_WIN || !(pz[i] < 0.03f)) continue;
        if (k == 0) b[0] = bb[i][0];
        if (k == 1) b[2] = bb[i][2];
        b[1] = bb[i][1], b[3] = bb[i][3];
        if (++k < 7) continue;
        k = 0, wins++;
        if (pz[pi] > pz[i] && x >= b[0] && x <= b[2] && y >= b[1] && y <= b[3]) return 1;
    }
    return 0;
}
static void random_pictures(int count) {
    static f32 bb[MAXP][4], pz[MAXP];
    long on = 0;
    static const f32 zs[12] = {1.6e-5f, 1.7e-5f, 5e-5f, 1e-4f, 1e-3f, 0.01f, 0.0299f, 0.03f, 0.055f, 0.0625f, 0.3f, 10.0f};
    for (int n = 0; n < count; n++) {
        start();
        const u32 np = 1 + rnd(60);
        for (u32 i = 0; i < np; i++) {
            const f32 z = zs[rnd(12)], x = (f32)rnd(700) - 30.0f, y = (f32)rnd(500) - 10.0f;
            switch (rnd(7)) {
            case 0: sky(z); break;
            case 1: box(x, y, x + (f32)rnd(400), y + (f32)rnd(300), (f32)rnd(20), z, ANY); break;
            case 2: poly(rnd(4), ANY); break; /* no triangle */
            case 3: poly(rnd(4), ANY); tri(x, y, z, x + 9, y, z, x, y + 9, z); break;
            case 4: model(x, y, x + (f32)rnd(700), y + (f32)rnd(500), 0.02f, 0.07f, 3, ANY); break;
            default: quad(x, y, x + (f32)rnd(300), y + (f32)rnd(60), z, rnd(3), ANY); break;
            }
            if (rnd(200) == 0 && g_nt) g_v[rnd(g_nt * 3)].x = NAN;
            if (rnd(200) == 0 && g_nt) g_v[rnd(g_nt * 3)].z = NAN;
        }
        u32 cut = rnd(4) ? g_np : g_np / 2 + 1; /* the renderer's class table can end before the picture's polygons */
        const u32 all = g_np;
        g_np = cut;
        classify();
        g_np = all;
        for (u32 i = cut; i < cut + 16 && i < MAXP; i++) CHECK(i < all ? 1 : g_got[i] == PVR_S3D_WORLD, "random %d: written past the end", n);
        static u8 has[MAXP];
        memset(has, 0, sizeof has);
        for (u32 t = 0; t < g_nt; t++) {
            const u32 pi = g_tp[t];
            if (has[pi]) continue;
            has[pi] = 1;
            if (pi >= cut) continue;
            const PvrVert *q = &g_v[t * 3];
            CHECK(g_got[pi] < PVR_S3D_NCLASS, "random %d: class %u", n, g_got[pi]);
            const int nearl = q[0].z >= PVR_S3D_Z_NEAR && q[1].z == q[0].z && q[2].z == q[0].z;
            const int c = g_got[pi];
            CHECK(nearl ? c == PVR_S3D_SCREEN || c == PVR_S3D_FAR : c >= PVR_S3D_M_BACK || (c == PVR_S3D_SCREEN && q[0].z > 0.01f),
                  "random %d: polygon %u at %g is %u", n, pi, (double)q[0].z, g_got[pi]);
        }
        memset(has, 0, sizeof has); /* now 1: with triangles of one 1/w, no NaN */
        for (u32 t = 0; t < g_nt; t++) {
            const u32 pi = g_tp[t];
            for (int k = 0; k < 3; k++) {
                const PvrVert *q = &g_v[t * 3 + (u32)k];
                if (!has[pi]) has[pi] = 1, bb[pi][0] = bb[pi][2] = q->x, bb[pi][1] = bb[pi][3] = q->y, pz[pi] = q->z;
                if (q->z != pz[pi] || q->x != q->x || pz[pi] != pz[pi]) has[pi] = 2;
                bb[pi][0] = fminf(bb[pi][0], q->x), bb[pi][2] = fmaxf(bb[pi][2], q->x);
                bb[pi][1] = fminf(bb[pi][1], q->y), bb[pi][3] = fmaxf(bb[pi][3], q->y);
            }
        }
        for (u32 pi = 0; pi < cut; pi++) {
            if (has[pi] != 1 || !(pz[pi] < 0.03f) || (g_got[pi] != PVR_S3D_SCREEN && g_got[pi] != PVR_S3D_M_PAGE && g_got[pi] != PVR_S3D_M_DEEP)) continue;
            const int w = on_a_window((const f32(*)[4])bb, pz, has, cut, pi);
            on += w;
            CHECK(w == (g_got[pi] == PVR_S3D_SCREEN), "random %d: polygon %u at %g is %u, on a far window: %d", n, pi, (double)pz[pi], g_got[pi], w);
        }
        memset(has, 0, sizeof has);
        for (u32 t = 0; t < g_nt; t++) has[g_tp[t]] = 1;
        for (u32 i = 0; i < cut; i++) CHECK(has[i] || g_got[i] == PVR_S3D_WORLD, "random %d: a polygon without triangles", n);
    }
    CHECK(on > count / 20, "random: only %ld pieces on a far window", on);
}

int main(void) {
    pages();
    only_one_page();
    game_state();
    depths();
    edges();
    random_pictures(20000);
    printf("s3d_menu: %ld checks, %ld failed\n", g_n, g_bad);
    return g_bad != 0;
}

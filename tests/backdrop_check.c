/* The backdrop's colours (config backdrop, core/video/pvr_backdrop.h; docs/design/rendering.md "Backdrop").
 * usage: backdrop ROOT [PLANES]
 * 1. The rule against the Dreamcast's chip, worked out dot by dot in doubles: random planes given by three corners at the
 *    picture's own, far outside and inside it, in any order and turning either way; the picture's four corners drawn as
 *    the renderer's two triangles give the plane's colour at every dot looked at, to a step of the 8 bits, wherever the
 *    plane stays inside 0..255 at all four; a channel that leaves the range ends at its limit there.
 * 2. One colour: with the key at 0, without a backdrop, three equal colours, three corners on one line and corners that are
 *    no numbers, every corner is the first one's, opaque, as before the rule.
 * 3. The renderer and its copy on the PC (neither builds here): their source is read. */
#include "core/video/pvr_backdrop.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_n, g_bad;
#define CHECK(c, ...) do { g_n++; if (!(c)) { if (g_bad++ < 20) { printf("FAIL: " __VA_ARGS__); printf("\n"); } } } while (0)
static u32 g_seed = 1;
static u32 rnd(u32 n) { g_seed = g_seed * 1664525u + 1013904223u; return (u32)(((u64)(g_seed >> 8) * n) >> 24); }

static PvrFrame g_f;
static double plane(double x, double y, int sh) { /* the chip: the colour goes on evenly from the three corners */
    const PvrVert *b = g_f.bg;
    const double ax = b[1].x - b[0].x, ay = b[1].y - b[0].y, bx = b[2].x - b[0].x, by = b[2].y - b[0].y, det = ax * by - bx * ay;
    const double s = ((x - b[0].x) * by - (y - b[0].y) * bx) / det, t = ((y - b[0].y) * ax - (x - b[0].x) * ay) / det;
    const double c0 = b[0].col >> sh & 255, c1 = b[1].col >> sh & 255, c2 = b[2].col >> sh & 255;
    return c0 + s * (c1 - c0) + t * (c2 - c0);
}
static double drawn(const u32 c[4], double x, double y, int sh) { /* the renderer's two triangles: 0 1 2 and 2 1 3 */
    const double c0 = c[0] >> sh & 255, c1 = c[1] >> sh & 255, c2 = c[2] >> sh & 255, c3 = c[3] >> sh & 255;
    return x + y <= 1 ? c0 + x * (c1 - c0) + y * (c2 - c0) : c3 + (1 - x) * (c2 - c3) + (1 - y) * (c1 - c3);
}

static void corner(PvrVert *v, double x, double y) { v->x = (f32)x, v->y = (f32)y, v->col = rnd(0x1000000) | rnd(256) << 24; }
static int planes(int n) {
    static const struct { double x, y; } k_own[4] = {{0, 0}, {1, 0}, {0, 1}, {1, 1}};
    int even = 0;
    double worst = 0;
    for (int i = 0; i < n; i++) {
        const f32 w = i & 1 ? 640 : 320, h = i & 2 ? 480 : 240;
        u32 c[4];
        const int kind = (int)rnd(3), off = (int)rnd(4), way = rnd(2) ? 1 : 3;
        const double grow = kind == 1 ? 2 + rnd(6) : 1;
        memset(&g_f, 0, sizeof g_f);
        g_f.has_bg = 1;
        for (int k = 0; k < 3; k++) { /* three of the four corners, either way round; or anywhere */
            const int at = (off + k * way) & 3;
            if (kind < 2) corner(&g_f.bg[k], k_own[at].x * w * grow, k_own[at].y * h * grow);
            else corner(&g_f.bg[k], (double)rnd(3000) - 1000, (double)rnd(3000) - 1000);
        }
        const PvrVert *b = g_f.bg;
        const double det = ((double)b[1].x - b[0].x) * (b[2].y - b[0].y) - ((double)b[2].x - b[0].x) * (b[1].y - b[0].y);
        if (fabs(det) < 20000) continue;
        pvr_backdrop_corners(&g_f, w, h, 1, c);
        int in[3] = {1, 1, 1};
        for (int q = 0; q < 4; q++) {
            CHECK(c[q] >> 24 == 255, "a corner is not opaque: %08X", c[q]);
            for (int ch = 0; ch < 3; ch++) {
                const double want = plane(k_own[q].x * w, k_own[q].y * h, ch * 8), got = c[q] >> (ch * 8) & 255;
                const double lim = want < 0 ? 0 : want > 255 ? 255 : want;
                if (want < 0 || want > 255) in[ch] = 0;
                CHECK(fabs(got - lim) <= .51, "plane %d corner %d channel %d: %g, the chip has %g", i, q, ch, got, want);
            }
        }
        for (int ch = 0; ch < 3; ch++) {
            if (!in[ch]) continue;
            even++;
            for (int d = 0; d < 12; d++) {
                const double x = (rnd(400) + .5) / 400, y = (rnd(240) + .5) / 240;
                const double e = fabs(drawn(c, x, y, ch * 8) - plane(x * w, y * h, ch * 8));
                if (e > worst) worst = e;
                CHECK(e <= 1, "plane %d channel %d at %.3f, %.3f: %g away from the chip", i, ch, x, y, e);
            }
        }
    }
    CHECK(n < 1000 || even > n / 4, "only %d channels of %d planes were looked at inside", even, n);
    return even;
}

static void one_colour(void) {
    static const char *const k_what[] = {"key 0", "no backdrop", "equal colours", "one line", "one place", "not a number", "infinity"};
    for (int t = 0; t < 7; t++)
        for (int i = 0; i < 50; i++) {
            u32 c[4];
            memset(&g_f, 0, sizeof g_f);
            g_f.has_bg = t != 1;
            corner(&g_f.bg[0], 0, 0), corner(&g_f.bg[1], 640, 0), corner(&g_f.bg[2], 0, 480);
            if (t == 2) g_f.bg[1].col = g_f.bg[0].col ^ 0x55000000u, g_f.bg[2].col = g_f.bg[0].col;
            if (t == 3) g_f.bg[2].x = 320, g_f.bg[2].y = 0;
            if (t == 4) g_f.bg[1].x = g_f.bg[2].y = 0;
            if (t == 5) g_f.bg[i % 3].x = NAN;
            if (t == 6) g_f.bg[i % 3].y = INFINITY;
            const u32 want = t == 1 ? 0xFF000000u : g_f.bg[0].col | 0xFF000000u;
            pvr_backdrop_corners(&g_f, 640, 480, t != 0, c);
            for (int k = 0; k < 4; k++) CHECK(c[k] == want, "%s: corner %d is %08X, not %08X", k_what[t], k, c[k], want);
        }
}

/* ---- the source, without blanks ---- */
static char *slurp(const char *root, const char *name) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", root, name);
    FILE *f = fopen(path, "rb");
    CHECK(f, "cannot read %s", path);
    char *s = calloc(1, 4u << 20), *o = s;
    for (int ch; f && (ch = fgetc(f)) != EOF && o < s + (4u << 20) - 1;)
        if (ch != ' ' && ch != '\n' && ch != '\r' && ch != '\t') *o++ = (char)ch;
    if (f) fclose(f);
    return s;
}
static int count(const char *s, const char *line) {
    char sq[512], *o = sq;
    for (const char *p = line; *p; p++)
        if (*p != ' ') *o++ = *p;
    *o = 0;
    int c = 0;
    for (const char *p = s; (p = strstr(p, sq)) != NULL; p += o - sq) c++;
    return c;
}
static void sources(const char *root) {
    char *a = slurp(root, "source/platform/3ds/pvr_c3d.c"), *b = slurp(root, "source/platform/host/rjcheck.c"),
         *k = slurp(root, "source/platform/3ds/hwsys.c");
    CHECK(count(a, "j->backdrop = g_cfg.backdrop;") == 1 && count(a, "pvr_backdrop_corners(") == 1 &&
              count(a, "pvr_backdrop_corners(f, (float)j->frame_w, (float)j->frame_h, j->backdrop, c);") == 1,
          "the renderer does not ask for the corners' colours by the key, once");
    CHECK(count(a, "static const u8 q[6] = {0, 1, 2, 2, 1, 3};") == 1 && count(a, "o->x = (float)(q[k] & 1 ? j->frame_w : 0);"
                   "o->y = (float)(q[k] & 2 ? j->frame_h : 0);") == 1 && count(a, "o->col = c[q[k]];") == 1,
          "the renderer's two triangles are not the ones of this check");
    CHECK(count(b, "pvr_backdrop_corners(f, (float)o->frame_w, (float)o->frame_h, 1, c);") == 1 &&
              count(b, "static const u8 q[6] = {0, 1, 2, 2, 1, 3};") == 1 && count(b, "v->x = (float)(q[k] & 1 ? o->frame_w : 0);"
                   "v->y = (float)(q[k] & 2 ? o->frame_h : 0);") == 1 && count(b, "v->col = c[q[k]];") == 1,
          "the PC's copy does not do what the renderer does");
    CHECK(count(k, "g_cfg.backdrop = 1;") == 1 &&
              count(k, "else if (!strcasecmp(k, \"backdrop\")) { if (!strcmp(v, \"0\") || !strcmp(v, \"1\")) g_cfg.backdrop = x;") == 1,
          "the key backdrop is not read, or not on without a line");
    free(a), free(b), free(k);
}

int main(int argc, char **argv) {
    const int n = argc > 2 ? atoi(argv[2]) : 20000;
    const int even = planes(n);
    one_colour();
    sources(argc > 1 ? argv[1] : ".");
    printf("backdrop: %d checks, %d failed: %d planes, %d channels dot by dot\n", g_n, g_bad, n, even);
    return g_bad != 0;
}

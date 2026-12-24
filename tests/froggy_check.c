/* Check of Froggy on the bottom screen, Sand Hill and Big's stages (source/core/game/froggy.c, froggy_soft.h). Standalone:
 *   clang -O2 -std=c11 -Wall -ffp-contract=off -Isource tests/froggy_check.c source/core/game/froggy.c \
 *       source/core/hw/prs.c -o build/tests/froggy.exe
 *   build/tests/froggy.exe [GDI [OUTDIR]]
 *
 * 1. The decoder on a model made here (no game data): a root object at FROG_ROOT with one model of four points and
 *    one strip, a texture archive of eight 8x8 textures: two triangles, six corners, one group, the pivot and size;
 *    then broken copies (a pointer outside the block, a point count out of range, a strip past the block, a missing
 *    texture, a material index out of range) must each be refused, and froggy_free leaves nothing.
 * 2. The turn's arithmetic (froggy_transform, froggy_angle): every vertex at 0..359 degrees, at both of his places,
 *    against a computation in double precision (position, depth, w, colour); the pivot lands on the place with w 1 and
 *    depth 0.5, his longest side has the place's pixels; depth and w in range; the lit side and the other side swap
 *    after half a turn; one turn every FROG_TURN_MS, a new angle at every picture; froggy_scene for every level, act
 *    and character.
 * 3. With the disc image (GDI, the player's own; else SKIP): froggy_load through this file's own small ISO 9660
 *    reader of the .gdi's data track (gd_read_file, gd_read_file_part: the same calls the app makes), the two
 *    hashes, the counts (15 nodes' 144 points, 200 triangles, 8 textures); on the pixels froggy_soft.h draws (the
 *    3DS's pass in software) his two rules: IN THE MIDDLE, the middle of the drawn pixels against his place, over the
 *    whole turn and in the worst pose (centre_of), and CLEAR, every degree of the turn against the HUD's boxes on Sand
 *    Hill and on Big's stages, the place name and the fps text (hits_at); a planted fault of each (the old axis, the
 *    old places and sizes) must be found; the time of one transform on this PC;
 *    with OUTDIR, pictures: sheet.ppm (eight views 45 degrees apart), turn_NN.ppm (60 pictures of one turn, 30 a
 *    second) and hud_NN.ppm (the same with the HUD on the bottom screen).
 * 4. The loader's refusals: without a disc froggy_load says the main program could not be read; with it, this
 *    file's reader changes or fails each read in turn (one bit of the model's block, its last byte, one bit of the
 *    texture file, half of it, either read failing) and each must be refused with its own reason.
 * 5. Where he shows, by the sources of the 3DS's bottom pass and of the PC's model of it: with Pictures On and Off in
 *    the same scenes, at the same place, by the same redraw rule (every picture the game draws); his tone and the
 *    stage's picture only with On. The look that was chosen for him (size, turn, tone) and the help of the Settings row
 *    Pictures, as numbers and words. The old rules planted into the sources' text must be found.
 * The last line says OK or FAIL; exit code 1 if any check failed. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "core/game/froggy.h"
#include "core/game/froggy_soft.h"
#include "core/hw/hle.h"

static int g_fail, g_checks;
#define CHECK(cond, ...)                                                                                              \
    do {                                                                                                              \
        g_checks++;                                                                                                   \
        if (!(cond)) {                                                                                                \
            if (g_fail++ < 30) { printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); }          \
        }                                                                                                             \
    } while (0)

/* ---- a small .gdi reader: the data track's ISO 9660 (the app's gd_* calls, for froggy_load) ---- */

static FILE *g_trk;
static u32 g_trk_lba, g_trk_ss;
void gd_quiet(int on) { (void)on; }

static int sec_read(u32 lba, u32 n, u8 *dst) {
    for (u32 i = 0; i < n; i++) {
        if (lba + i < g_trk_lba) return 0;
        long off = (long)(lba + i - g_trk_lba) * (long)g_trk_ss + (g_trk_ss == 2352 ? 16 : 0);
        if (fseek(g_trk, off, SEEK_SET) || fread(dst + 2048 * i, 1, 2048, g_trk) != 2048) return 0;
    }
    return 1;
}

static int gdi_open(const char *gdi) {
    FILE *f = fopen(gdi, "r");
    if (!f) return 0;
    char line[1024], dir[1024];
    snprintf(dir, sizeof dir, "%s", gdi);
    char *s1 = strrchr(dir, '/'), *s2 = strrchr(dir, '\\');
    if (s2 > s1) s1 = s2;
    if (s1) s1[1] = 0; else dir[0] = 0;
    int ok = 0;
    while (fgets(line, sizeof line, f)) {
        unsigned no, lba, ctrl, ss;
        char name[512];
        int k = 0;
        if (sscanf(line, "%u %u %u %u %n", &no, &lba, &ctrl, &ss, &k) != 4) continue;
        const char *p = line + k;
        if (*p == '"') { p++; size_t i = 0; while (*p && *p != '"' && i + 1 < sizeof name) name[i++] = *p++; name[i] = 0; }
        else if (sscanf(p, "%511s", name) != 1) continue;
        if (lba < 45000 || ctrl != 4) continue; /* the high-density data track */
        char path[1600];
        snprintf(path, sizeof path, "%s%s", dir, name);
        if ((g_trk = fopen(path, "rb")) != NULL) { g_trk_lba = lba; g_trk_ss = ss; ok = 1; }
        break;
    }
    fclose(f);
    return ok;
}

static int iso_lookup(const char *path, u32 *plba, u32 *psz) {
    u8 sec[2048];
    if (!sec_read(45016, 1, sec) || memcmp(sec + 1, "CD001", 5)) return 0;
    u32 lba, sz;
    memcpy(&lba, sec + 158, 4);
    memcpy(&sz, sec + 166, 4);
    int is_dir = 1;
    const char *p = path;
    while (*p) {
        while (*p == '/') p++;
        const char *e = p;
        while (*e && *e != '/') e++;
        if (e == p) break;
        size_t nl = (size_t)(e - p);
        int found = 0;
        for (u32 off = 0; off < sz && !found; off += 2048) {
            if (!is_dir || !sec_read(lba + off / 2048, 1, sec)) return 0;
            for (u32 q = 0; q < 2048 && sec[q];) {
                u32 len = sec[q], n = sec[q + 32];
                const char *en = (const char *)sec + q + 33;
                size_t el = n;
                for (size_t i = 0; i < n; i++) if (en[i] == ';') { el = i; break; }
                if (el && en[el - 1] == '.') el--;
                if (el == nl && !strncmp(en, p, nl)) {
                    memcpy(&lba, sec + q + 2, 4);
                    memcpy(&sz, sec + q + 10, 4);
                    is_dir = (sec[q + 25] & 2) != 0;
                    found = 1;
                    break;
                }
                q += len;
            }
        }
        if (!found) return 0;
        p = e;
    }
    if (is_dir) return 0;
    *plba = lba;
    *psz = sz;
    return 1;
}

/* The loader's refusals (check_loader): the reads below fail or change bytes on the way, by g_tamper. */
enum { T_NONE, T_BLK_BIT, T_BLK_LAST, T_BLK_FAIL, T_PVM_BIT, T_PVM_HALF, T_PVM_FAIL };
static int g_tamper;

static int read_part(const char *path, u32 offset, u32 size, u8 **data) {
    u32 lba, sz;
    *data = NULL;
    if (!g_trk || !iso_lookup(path, &lba, &sz) || offset > sz || size > sz - offset) return 0;
    u32 first = offset / 2048, n = (offset % 2048 + size + 2047) / 2048;
    u8 *b = (u8 *)malloc((size_t)n * 2048);
    if (!b || !sec_read(lba + first, n, b)) { free(b); return 0; }
    memmove(b, b + offset % 2048, size);
    *data = b;
    return 1;
}

int gd_read_file_part(const char *path, u32 offset, u32 size, u8 **data) { /* the app reads the model's block so */
    *data = NULL;
    if (g_tamper == T_BLK_FAIL) return 0;
    if (!read_part(path, offset, size, data)) return 0;
    if (g_tamper == T_BLK_BIT && size > 100) (*data)[100] ^= 0x04;
    if (g_tamper == T_BLK_LAST && size) (*data)[size - 1] ^= 0x01;
    return 1;
}

int gd_read_file(const char *path, u8 **data, u32 *size) { /* and the texture file so */
    u32 lba, sz;
    *data = NULL;
    *size = 0;
    if (g_tamper == T_PVM_FAIL || !g_trk || !iso_lookup(path, &lba, &sz)) return 0;
    if (!read_part(path, 0, sz, data)) return 0;
    if (g_tamper == T_PVM_BIT && sz > 600) (*data)[600] ^= 0x10;
    if (g_tamper == T_PVM_HALF) sz /= 2;
    *size = sz;
    return 1;
}

/* ---- 1. a model made here ---- */

static void w32(u8 *b, u32 o, u32 v) { b[o] = (u8)v; b[o + 1] = (u8)(v >> 8); b[o + 2] = (u8)(v >> 16); b[o + 3] = (u8)(v >> 24); }
static void w16(u8 *b, u32 o, u32 v) { b[o] = (u8)v; b[o + 1] = (u8)(v >> 8); }
static void wf(u8 *b, u32 o, f32 v) { w32(b, o, f2u(v)); }
#define A(o) (FROG_BLOCK_ADDR + (o))
#define ROOT_OFF (FROG_ROOT - FROG_BLOCK_ADDR)

/* Four points along x (0..4) at y 1, z 0, a strip 0 1 2 3, texture 1, clamped. */
static void make_block(u8 *b) {
    memset(b, 0, FROG_BLOCK_SIZE);
    static const f32 P[4][3] = {{0, 1, 0}, {4, 1, 0}, {0, 1, 1}, {4, 1, 1}};
    for (int i = 0; i < 4; i++)
        for (int k = 0; k < 3; k++) {
            wf(b, 0x00 + 12 * i + 4 * k, P[i][k]);
            wf(b, 0x40 + 12 * i + 4 * k, k == 1 ? 1.0f : 0.0f); /* normals up */
        }
    w16(b, 0x80, 4);
    for (int i = 0; i < 4; i++) w16(b, 0x82 + 2 * i, (u32)i);
    for (int i = 0; i < 4; i++) { w16(b, 0xA0 + 4 * i, (u32)((i & 1) * 255)); w16(b, 0xA2 + 4 * i, (u32)((i >> 1) * 255)); }
    w32(b, 0xC0, 0xFFA0A0A0u);       /* diffuse: a plain grey */
    w32(b, 0xC4, 0xFFFFFFFFu);
    wf(b, 0xC8, 0.0f);               /* no specular exponent */
    w32(b, 0xCC, 1);                 /* texture 1 */
    w32(b, 0xD0, 0x00218000u | 0x10000u); /* texture, clamp u and v */
    w16(b, 0x100, (3u << 14) | 0);   /* strips, material 0 */
    w16(b, 0x102, 1);
    w32(b, 0x104, A(0x80));
    w32(b, 0x114, A(0xA0));
    w32(b, 0x140, A(0x00));
    w32(b, 0x144, A(0x40));
    w32(b, 0x148, 4);
    w32(b, 0x14C, A(0x100));
    w32(b, 0x150, A(0xC0));
    w16(b, 0x154, 1);
    w16(b, 0x156, 1);
    w32(b, ROOT_OFF, 0);             /* flags */
    w32(b, ROOT_OFF + 4, A(0x140));
    for (int k = 0; k < 3; k++) wf(b, ROOT_OFF + 32 + 4 * k, 1.0f);
}

static u32 make_pvm(u8 *b) {
    memcpy(b, "PVMH", 4);
    w32(b, 4, 8);
    u32 q = 16;
    for (int t = 0; t < FROG_NTEX; t++) {
        memcpy(b + q, "PVRT", 4);
        w32(b, q + 4, 8 + 128);
        b[q + 8] = 1; /* RGB565 */
        b[q + 9] = 1; /* twiddled */
        w16(b, q + 12, 8);
        w16(b, q + 14, 8);
        for (int i = 0; i < 64; i++) w16(b, q + 16 + 2 * i, (u32)(t * 1000 + i));
        q += 16 + 128;
    }
    return q;
}

static void check_decoder(void) {
    static u8 blk[FROG_BLOCK_SIZE], bad[FROG_BLOCK_SIZE], pvm[4096];
    u32 np = make_pvm(pvm);
    make_block(blk);
    static Froggy f;
    char why[160];
    int ok = froggy_decode(blk, FROG_BLOCK_SIZE, pvm, np, &f, why, sizeof why);
    CHECK(ok, "the made model does not decode: %s", why);
    if (!ok) return;
    CHECK(f.nverts == 4 && f.ntris == 2 && f.ncorners == 6 && f.ngroups == 1, "counts %u %u %u %u", f.nverts, f.ntris,
          f.ncorners, f.ngroups);
    CHECK(f.g[0].tex == 1 && f.g[0].clamp_u && f.g[0].clamp_v && !f.g[0].alpha && f.g[0].lit, "the group's state");
    CHECK(f.pivot[0] == FROG_AXIS_X && f.pivot[1] == FROG_AXIS_Y && f.pivot[2] == FROG_AXIS_Z && f.size == 4.0f,
          "pivot %g %g %g size %g", f.pivot[0], f.pivot[1], f.pivot[2], f.size);
    /* strip 0 1 2 3: (0 1 2), then (2 1 3) as the odd triangle's corners are swapped */
    CHECK(f.cvert[0] == 0 && f.cvert[1] == 1 && f.cvert[2] == 2 && f.cvert[3] == 2 && f.cvert[4] == 1 && f.cvert[5] == 3,
          "strip order %u %u %u %u %u %u", f.cvert[0], f.cvert[1], f.cvert[2], f.cvert[3], f.cvert[4], f.cvert[5]);
    CHECK(fabsf(f.cuv[1][0] - 255.0f / 256.0f) < 1e-6f && f.cuv[2][1] == 255.0f / 256.0f, "uv");
    CHECK(f.tex[3].w == 8 && f.tex[3].fmt == 1 && f.tex[3].px[0] == 3000 && f.tex[3].px[1] == 3002 && f.tex[3].px[8] == 3001,
          "untwiddle %u %u %u", f.tex[3].px[0], f.tex[3].px[1], f.tex[3].px[8]);
    froggy_free(&f);
    CHECK(!f.tex[0].px && !f.tex[7].px, "froggy_free");
    /* broken copies */
    struct { u32 off, val; const char *what; } br[] = {
        {0x144, A(FROG_BLOCK_SIZE - 8), "normals past the block"},
        {0x148, 100000, "a point count out of range"},
        {0x104, 0x8C000000u, "a strip pointer outside the block"},
        {0xCC, 9, "texture 9"},
        {0x100, (3u << 14) | 5, "material 5"},
        {ROOT_OFF + 4, A(FROG_BLOCK_SIZE - 0x10), "a model past the block"},
        {0x80, 0x7000, "a strip of 28672 corners"},
        {ROOT_OFF + 44, FROG_ROOT, "a loop (the root its own child)"},
    };
    for (u32 i = 0; i < sizeof br / sizeof br[0]; i++) {
        memcpy(bad, blk, sizeof bad);
        if (br[i].off == 0x80) w16(bad, br[i].off, br[i].val);
        else if (br[i].off == 0x100) w16(bad, br[i].off, br[i].val);
        else w32(bad, br[i].off, br[i].val);
        int r = froggy_decode(bad, FROG_BLOCK_SIZE, pvm, np, &f, why, sizeof why);
        CHECK(!r && why[0], "%s was taken", br[i].what);
        if (r) froggy_free(&f);
    }
    int r = froggy_decode(blk, FROG_BLOCK_SIZE, pvm, np - 50, &f, why, sizeof why);
    CHECK(!r, "a short texture archive was taken");
    if (r) froggy_free(&f);
}

/* ---- 2. the turn ---- */

/* His place with the HUD elsewhere (hud 0) and on the bottom screen (1), as froggy_place gives it. */
typedef struct { f32 cx, cy, size; } Place;
static Place place(int hud) {
    Place p;
    froggy_place(hud, &p.cx, &p.cy, &p.size);
    return p;
}

static void reference(const Froggy *f, Place at, double ang, u32 vi, double *pos, double *scr, double *nl) {
    double t = FROG_TILT_DEG * 3.14159265358979 / 180.0, ct = cos(t), st = sin(t), ca = cos(ang), sa = sin(ang);
    double x = f->vpos[vi][0] - f->pivot[0], y = f->vpos[vi][1] - f->pivot[1], z = f->vpos[vi][2] - f->pivot[2];
    /* turn about y, then tilt about x */
    double x1 = ca * x + sa * z, z1 = -sa * x + ca * z;
    double py = ct * y - st * z1, pz = st * y + ct * z1, px = x1;
    double s = at.size / f->size, D = FROG_CAM_DIST * f->size, w = (D - pz) / D;
    scr[0] = at.cx + px * s / w;
    scr[1] = at.cy - py * s / w;
    pos[3] = w;
    pos[0] = (1.0 - scr[1] / 120.0) * w;
    pos[1] = (1.0 - scr[0] / 160.0) * w;
    pos[2] = -(0.5 + pz * 0.45 / f->radius) * w;
    const f32 *n = f->vnrm[vi];
    double nx = ca * n[0] + sa * n[2], nz1 = -sa * n[0] + ca * n[2];
    double ny = ct * n[1] - st * nz1, nz = st * n[1] + ct * nz1;
    double lx = FROG_LIGHT_X, ly = FROG_LIGHT_Y, lz = FROG_LIGHT_Z, ll = sqrt(lx * lx + ly * ly + lz * lz);
    *nl = (nx * lx + ny * ly + nz * lz) / ll;
}

static void check_turn(const Froggy *f, int hud, const char *tag) {
    const Place at = place(hud);
    static FrogVert v[FROG_MAX_CORNERS];
    double worst = 0.0, worstc = 0.0;
    for (int deg = 0; deg < 360; deg++) {
        double ang = deg * 3.14159265358979 / 180.0;
        u32 n = froggy_transform(f, (f32)ang, at.cx, at.cy, at.size, v);
        CHECK(n == f->ncorners, "%s: %u vertices", tag, n);
        for (u32 gi = 0; gi < f->ngroups; gi++)
            for (u32 c = f->g[gi].first; c < (u32)f->g[gi].first + f->g[gi].count; c += 3) {
                double scr[3][2], pos[3][4], nl[3];
                for (int j = 0; j < 3; j++) reference(f, at, ang, f->cvert[c + j], pos[j], scr[j], &nl[j]);
                double area = (scr[1][0] - scr[0][0]) * (scr[2][1] - scr[0][1]) - (scr[2][0] - scr[0][0]) * (scr[1][1] - scr[0][1]);
                for (int j = 0; j < 3; j++) {
                    const FrogVert *q = &v[c + j];
                    for (int k = 0; k < 4; k++) {
                        double e = fabs(q->pos[k] - pos[j][k]);
                        if (e > worst) worst = e;
                    }
                    CHECK(q->pos[3] > 0.0f && q->pos[2] <= 0.0f && q->pos[2] >= -q->pos[3], "%s: w or depth out of range", tag);
                    /* the colour: the lit side, or the other one seen from behind (skip triangles seen edge-on) */
                    if (fabs(area) > 1e-2) {
                        double l = area > 0.0 ? -nl[j] : nl[j];
                        double sh = f->g[gi].lit ? FROG_AMBIENT + FROG_DIFFUSE * (l > 0.0 ? l : 0.0) : 1.0;
                        double want = f->g[gi].col[0] * sh * 0.5;
                        if (want > 1.0) want = 1.0;
                        double e = fabs(q->col[0] - want);
                        if (e > worstc) worstc = e;
                    }
                    CHECK(q->col[3] == 1.0f, "%s: alpha", tag);
                }
            }
    }
    CHECK(worst < 2e-4, "%s: position off by %g", tag, worst);
    CHECK(worstc < 2e-4, "%s: colour off by %g", tag, worstc);
    printf("%s at (%g,%g) %g px: 360 angles, worst position %.2g, worst colour %.2g\n", tag, at.cx, at.cy, at.size, worst,
           worstc);
}

static void check_arith(void) {
    static u8 blk[FROG_BLOCK_SIZE], pvm[4096];
    u32 np = make_pvm(pvm);
    make_block(blk);
    static Froggy f;
    char why[160];
    if (!froggy_decode(blk, FROG_BLOCK_SIZE, pvm, np, &f, why, sizeof why)) { CHECK(0, "decode: %s", why); return; }
    check_turn(&f, 0, "made model");
    check_turn(&f, 1, "made model");
    /* the pivot and the size: two extra points through the pivot (its y and z) at x = pivot +- size/2 */
    f.vpos[0][0] = f.pivot[0] - f.size / 2; f.vpos[0][1] = f.pivot[1]; f.vpos[0][2] = f.pivot[2];
    f.vpos[1][0] = f.pivot[0] + f.size / 2; f.vpos[1][1] = f.pivot[1]; f.vpos[1][2] = f.pivot[2];
    f.vpos[2][0] = f.pivot[0]; f.vpos[2][1] = f.pivot[1]; f.vpos[2][2] = f.pivot[2];
    static FrogVert v[FROG_MAX_CORNERS];
    for (int hud = 0; hud < 2; hud++) {
        const Place at = place(hud);
        froggy_transform(&f, 0.0f, at.cx, at.cy, at.size, v);
        const FrogVert *a = &v[1], *b = &v[0], *c = &v[2]; /* corners 0 1 2 are points 0 1 2 */
        f32 ax = (1.0f - a->pos[1] / a->pos[3]) * 160.0f, bx = (1.0f - b->pos[1] / b->pos[3]) * 160.0f;
        f32 cx = (1.0f - c->pos[1] / c->pos[3]) * 160.0f, cy = (1.0f - c->pos[0] / c->pos[3]) * 120.0f;
        CHECK(fabsf(cx - at.cx) < 1e-3f && fabsf(cy - at.cy) < 1e-3f && fabsf(c->pos[3] - 1.0f) < 1e-6f &&
              fabsf(-c->pos[2] / c->pos[3] - 0.5f) < 1e-6f, "the pivot at %g %g w %g", cx, cy, c->pos[3]);
        CHECK(fabsf((ax - bx) - at.size) < 1e-3f, "the size: %g px, wanted %g", ax - bx, at.size);
        /* a quarter turn takes the head (-x) toward the viewer: larger depth */
        froggy_transform(&f, 3.14159265f / 2, at.cx, at.cy, at.size, v);
        CHECK(-v[0].pos[2] / v[0].pos[3] > 0.5f + 0.1f && -v[1].pos[2] / v[1].pos[3] < 0.5f - 0.1f,
              "a quarter turn: depths %g %g", -v[0].pos[2] / v[0].pos[3], -v[1].pos[2] / v[1].pos[3]);
    }
    /* the clock */
    CHECK(froggy_angle(0) == 0.0f && froggy_angle(FROG_TURN_MS) == 0.0f &&
          fabsf(froggy_angle(FROG_TURN_MS / 4) - 3.14159265f / 2) < 1e-5f &&
          fabsf(froggy_angle(3ull * FROG_TURN_MS + FROG_TURN_MS / 2) - 3.14159265f) < 1e-5f, "froggy_angle");
    /* smooth: whenever two pictures come 33 ms apart (30 a second), he has turned on by 5.94 degrees, never by less or
     * by more (in steps of a 24th of a turn he stood still in most of them and jumped 15 degrees in the others) */
    {
        f32 lo = 1e9f, hi = -1e9f;
        for (u64 ms = 0; ms < 2ull * FROG_TURN_MS; ms++) {
            f32 d = froggy_angle(ms + 33) - froggy_angle(ms);
            if (d < 0.0f) d += 2.0f * 3.14159265f;
            if (d < lo) lo = d;
            if (d > hi) hi = d;
        }
        const f32 want = 33.0f / FROG_TURN_MS * 2.0f * 3.14159265f;
        CHECK(fabsf(lo - want) < 1e-4f && fabsf(hi - want) < 1e-4f, "33 ms turn him by %g to %g, wanted %g", lo, hi, want);
    }
    /* where he turns: Sand Hill for anyone, Big's four stages only as Big */
    {
        static const int big[4][2] = {{1, 2}, {3, 1}, {8, 3}, {12, 0}};
        int ok = 1;
        for (int ch = 0; ch < 8; ch++) {
            for (int a = 0; a < 8; a++) ok &= froggy_scene(FROG_LEVEL, a, ch) == FROG_SAND_HILL;
            for (int lv = 0; lv < 64; lv++)
                for (int a = 0; a < 8; a++) {
                    if (lv == FROG_LEVEL) continue;
                    int want = FROG_NONE;
                    for (int k = 0; k < 4; k++)
                        if (ch == 7 && lv == big[k][0] && a == big[k][1]) want = FROG_BIG_STAGE;
                    ok &= froggy_scene(lv, a, ch) == want;
                }
        }
        CHECK(ok, "froggy_scene");
    }
    froggy_free(&f);
}

/* ---- the loader's refusals ---- */

/* froggy_load must give NULL and a reason that contains want. */
static void refused(const char *tag, const char *want) {
    char why[200];
    Froggy *f = froggy_load(why, sizeof why);
    CHECK(!f && strstr(why, want), "the loader with %s: %s (%s)", tag, f ? "took it" : "refused", why);
    if (f) { froggy_free(f); free(f); }
}

/* Without a disc the first read fails; with it, every changed or failed read is refused by its own check. */
static void check_loader(int disc) {
    if (!disc) { refused("no disc", "could not be read"); return; }
    g_tamper = T_BLK_FAIL; refused("the main program unread", "could not be read");
    g_tamper = T_BLK_BIT;  refused("one bit of the model's block changed", "the model's bytes differ");
    g_tamper = T_BLK_LAST; refused("the block's last byte changed", "the model's bytes differ");
    g_tamper = T_PVM_FAIL; refused("the texture file unread", "could not be read");
    g_tamper = T_PVM_BIT;  refused("one bit of the texture file changed", "the textures differ");
    g_tamper = T_PVM_HALF; refused("half the texture file", "the textures differ");
    g_tamper = T_NONE;
}

/* ---- 3. the player's disc ---- */

static void ppm(const char *path, const u32 *px, int w, int h) {
    FILE *o = fopen(path, "wb");
    if (!o) { printf("cannot write %s\n", path); return; }
    fprintf(o, "P6\n%d %d\n255\n", w, h);
    for (int i = 0; i < w * h; i++) { u8 c[3] = {(u8)(px[i] >> 16), (u8)(px[i] >> 8), (u8)px[i]}; fwrite(c, 1, 3, o); }
    fclose(o);
}

#define FROG_TONE (0xFF000000u | FROG_BG_RGB)
static void picture(const Froggy *f, Place at, f32 ang, u32 *img) {
    static FrogVert v[FROG_MAX_CORNERS];
    static f32 depth[320 * 240];
    for (int i = 0; i < 320 * 240; i++) { img[i] = FROG_TONE; depth[i] = 0.0f; }
    u32 n = froggy_transform(f, ang, at.cx, at.cy, at.size, v);
    frogsoft_draw(f, v, n, img, depth);
}

/* IN THE MIDDLE. The middle (mean) of the pixels he covers, measured from the place's middle (cx, cy), in every third
 * degree of a turn, each pose with the same weight: its mean over the turn, its root mean square and the farthest pose.
 * The rule at 160 px: on the place's middle over the turn (each way within 0.5 px) and never more than 5 px from it. */
typedef struct { f32 mx, my, rms, worst; } Centre;
static Centre centre_of(const Froggy *f, Place at) {
    static u32 img[320 * 240];
    double sx = 0, sy = 0, sq = 0, worst = 0;
    int n = 0;
    for (int deg = 0; deg < 360; deg += 3, n++) {
        picture(f, at, (f32)deg * 3.14159265f / 180.0f, img);
        double px = 0, py = 0, c = 0;
        for (int y = 0; y < 240; y++)
            for (int x = 0; x < 320; x++)
                if (img[y * 320 + x] != FROG_TONE) px += x + 0.5, py += y + 0.5, c += 1;
        px = c ? px / c - at.cx : 999.0;
        py = c ? py / c - at.cy : 999.0;
        sx += px, sy += py, sq += px * px + py * py;
        if (sqrt(px * px + py * py) > worst) worst = sqrt(px * px + py * py);
    }
    return (Centre){(f32)(sx / n), (f32)(sy / n), (f32)sqrt(sq / n), (f32)worst};
}
static int centred(Centre c) { return fabsf(c.mx) <= 0.5f && fabsf(c.my) <= 0.5f && c.worst <= 5.0f; }

/* CLEAR. The boxes he must stay off (bottom-screen pixels, x0 y0 x1 y1): the HUD's elements as the bottom screen's guard
 * places them there (hud_split.c's "placed level" boxes of a warp-bot run: 38, and 1, 3, 8, 12 as Big joined), only with
 * the HUD on the bottom screen; the place name (its line, or one line higher when the fps text is wide) and the fps
 * text, always. */
static const int k_hud_sand[][4] = {{8, 24, 184, 88}, {248, 24, 312, 56}, {8, 160, 73, 192}}; /* time and rings, the gates, the lives */
static const int k_hud_big[][4] = {{8, 24, 216, 88}, {8, 176, 73, 208}}; /* WEIGHT with its "g" and the rings, the lives */
static const int k_text[][4] = {{0, 203, 224, 240}, {120, 216, 320, 240}}; /* the name (as long as "Emerald Coast"), the fps */
static int in_box(const u32 *img, const int *b) {
    int hit = 0;
    for (int y = b[1]; y < b[3]; y++)
        for (int x = b[0]; x < b[2]; x++) hit += img[y * 320 + x] != FROG_TONE;
    return hit;
}
/* The pixels of those boxes he covers, summed over the turn, one pose a degree; the rows and columns he sweeps. */
static int hits_at(const Froggy *f, Place at, int hud, int box[4]) {
    static u32 img[320 * 240];
    int hit = 0;
    box[0] = 320, box[1] = 240, box[2] = box[3] = 0;
    for (int deg = 0; deg < 360; deg++) {
        picture(f, at, (f32)deg * 3.14159265f / 180.0f, img);
        for (int b = 0; b < 2; b++) hit += in_box(img, k_text[b]);
        for (int b = 0; hud && b < 3; b++) hit += in_box(img, k_hud_sand[b]);
        for (int b = 0; hud && b < 2; b++) hit += in_box(img, k_hud_big[b]);
        for (int y = 0; y < 240; y++)
            for (int x = 0; x < 320; x++)
                if (img[y * 320 + x] != FROG_TONE) {
                    if (x < box[0]) box[0] = x;
                    if (y < box[1]) box[1] = y;
                    if (x >= box[2]) box[2] = x + 1;
                    if (y >= box[3]) box[3] = y + 1;
                }
    }
    return hit;
}

static void check_place(Froggy *f) {
    int box[4];
    for (int hud = 0; hud < 2; hud++) {
        const Place at = place(hud);
        const char *w = hud ? "the HUD on the bottom screen" : "the HUD on the top screen or off";
        const Centre c = centre_of(f, at);
        const int hit = hits_at(f, at, hud, box);
        printf("disc: %s: place (%g,%g), %g px; the middle of his pixels over the turn (%+.2f,%+.2f), rms %.2f, worst %.2f; "
               "he sweeps (%d,%d)-(%d,%d), %d pixels of the HUD, the name and the fps\n", w, at.cx, at.cy, at.size, c.mx, c.my,
               c.rms, c.worst, box[0], box[1], box[2], box[3], hit);
        CHECK(centred(c), "%s: not in the middle: mean (%.2f,%.2f), worst %.2f", w, c.mx, c.my, c.worst);
        CHECK(hit == 0, "%s: he covers %d pixel-pictures of the HUD, the name or the fps", w, hit);
        CHECK(box[0] > 0 && box[1] > 0 && box[2] < 320 && box[3] < 240, "%s: the turn meets the screen's edge", w);
    }
    CHECK(place(0).cx == 160.0f && place(0).cy == 120.0f, "without the HUD his place is not the screen's middle");
    /* the smaller size beside the HUD is the largest that fits there */
    Place big = place(1);
    big.size += 2.0f;
    CHECK(hits_at(f, big, 1, box) > 0, "%g px would fit beside the HUD too: make him larger", big.size);
    /* the axis: no other one near it brings the middle of his pixels nearer to the place */
    const f32 keep[3] = {f->pivot[0], f->pivot[1], f->pivot[2]};
    const f32 best = centre_of(f, place(0)).rms;
    for (int k = 0; k < 6; k++) {
        f->pivot[k / 2] = keep[k / 2] + ((k & 1) ? 0.1f : -0.1f);
        const f32 r = centre_of(f, place(0)).rms;
        CHECK(r > best, "an axis %s%d by 0.1 is nearer to the middle: rms %.3f against %.3f", (k & 1) ? "+" : "-", k / 2, r, best);
        f->pivot[k / 2] = keep[k / 2];
    }
    /* planted faults: each rule must find its own */
    f32 lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};
    for (u32 i = 0; i < f->nverts; i++)
        for (int r = 0; r < 3; r++) {
            if (f->vpos[i][r] < lo[r]) lo[r] = f->vpos[i][r];
            if (f->vpos[i][r] > hi[r]) hi[r] = f->vpos[i][r];
        }
    for (int r = 0; r < 3; r++) f->pivot[r] = (lo[r] + hi[r]) * 0.5f;
    const Centre old = centre_of(f, place(0));
    CHECK(!centred(old), "planted: the axis through the box's middle passes the middle rule");
    printf("disc: planted, the old axis (the box's middle): mean (%+.2f,%+.2f), rms %.2f, worst %.2f: found\n", old.mx, old.my,
           old.rms, old.worst);
    memcpy(f->pivot, keep, sizeof keep);
    static const struct { Place at; int hud; const char *what; } bad[] = {
        {{160.0f, 120.0f, 160.0f}, 1, "the place without the HUD, with the HUD there"},
        {{160.0f, 133.0f, 160.0f}, 1, "160 px beside the HUD"},
        {{160.0f, 139.0f, 160.0f}, 1, "Sand Hill's old place, beside the HUD"},
        {{160.0f, 160.0f, 160.0f}, 0, "a place 40 px lower, over the name"},
    };
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        const int hit = hits_at(f, bad[i].at, bad[i].hud, box);
        CHECK(hit > 0, "planted: %s is called clear", bad[i].what);
        printf("disc: planted, %s: %d pixels: found\n", bad[i].what, hit);
    }
}

static int check_disc(const char *gdi, const char *out) {
    if (!gdi || !gdi[0] || !gdi_open(gdi)) return 0;
    char why[200];
    Froggy *f = froggy_load(why, sizeof why);
    CHECK(f != NULL, "froggy_load: %s", why);
    if (!f) return 1;
    u32 ntex = 0;
    for (int i = 0; i < FROG_NTEX; i++) ntex += f->tex[i].px != NULL;
    CHECK(f->nverts == 144 && f->ntris == 200 && ntex == 8, "counts: %u points, %u triangles, %u textures", f->nverts,
          f->ntris, ntex);
    u32 alpha = 0;
    for (u32 g = 0; g < f->ngroups; g++) alpha += f->g[g].alpha;
    printf("disc: model %u points, %u triangles in %u groups (%u blended), 8 textures, size %.3f radius %.3f\n",
           f->nverts, f->ntris, f->ngroups, alpha, f->size, f->radius);
    check_turn(f, 0, "disc model");
    check_turn(f, 1, "disc model");
    check_place(f);
    /* the time of one transform (the 3DS's per-picture CPU work, without the copy and the flush) */
    static FrogVert v[FROG_MAX_CORNERS];
    clock_t t0 = clock();
    u32 iters = 20000;
    f32 sink = 0.0f;
    for (u32 i = 0; i < iters; i++) {
        froggy_transform(f, (f32)i * 0.01f, FROG_CX, FROG_CY, FROG_SIZE_PX, v);
        sink += v[i % f->ncorners].pos[0];
    }
    double us = (double)(clock() - t0) / CLOCKS_PER_SEC * 1e6 / iters;
    printf("disc: one transform %.2f us on this PC (%u points, %u corners, %u bytes of vertices a picture)%s\n", us,
           f->nverts, f->ncorners, f->ncorners * (u32)sizeof(FrogVert), sink == 12345.0f ? " " : "");
    if (out && out[0]) {
        static u32 img[320 * 240], sheet[(4 * 324) * (2 * 244)];
        for (int i = 0; i < 4 * 324 * 2 * 244; i++) sheet[i] = 0xFF282828u;
        for (int k = 0; k < 8; k++) {
            picture(f, place(0), (f32)k * 3.14159265f / 4.0f, img);
            for (int y = 0; y < 240; y++)
                memcpy(&sheet[((k / 4) * 244 + y) * (4 * 324) + (k % 4) * 324], &img[y * 320], 320 * 4);
        }
        char p[1200];
        snprintf(p, sizeof p, "%s/sheet.ppm", out);
        ppm(p, sheet, 4 * 324, 2 * 244);
        for (int k = 0; k < 60; k++) { /* 30 pictures a second, one turn in 2 s: the 3DS's clock at those times */
            for (int hud = 0; hud < 2; hud++) {
                picture(f, place(hud), froggy_angle((u64)k * FROG_TURN_MS / 60), img);
                snprintf(p, sizeof p, "%s/%s_%02d.ppm", out, hud ? "hud" : "turn", k);
                ppm(p, img, 320, 240);
            }
        }
        printf("disc: pictures in %s (sheet.ppm, turn_00..59.ppm, hud_00..59.ppm)\n", out);
    }
    froggy_free(f);
    free(f);
    return 1;
}

/* ---- 5. where he shows, by the 3DS's sources (source/platform/3ds/bottom_c3d.c does not build on the PC) ----
 * With Pictures On and Off (g_cfg.bottom_bg) the large Froggy turns in the same scenes, at the same place and by the
 * same redraw rule; only what is behind him differs: On, his tone on Sand Hill and the stage's picture on Big's stages;
 * Off, black. The rules' own lines, in the text without comments and white space, with the line of pvr_c3d.c that says
 * whether the HUD is on this screen, and the same rules in the PC model of the bottom screen
 * (source/platform/host/hud_split.c). Run from the checkout's root. */
static char *src_text(const char *rel) {
    FILE *f = fopen(rel, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *s = (char *)malloc((size_t)n + 1);
    if (!s) { fclose(f); return NULL; }
    s[fread(s, 1, (size_t)n, f)] = 0;
    fclose(f);
    char *o = s; /* comments and white space out; a literal kept as it is */
    for (const char *p = s; *p;) {
        if (p[0] == '/' && p[1] == '/') {
            while (*p && *p != '\n') p++;
        } else if (p[0] == '/' && p[1] == '*') {
            p += 2;
            while (*p && !(p[0] == '*' && p[1] == '/')) p++;
            if (*p) p += 2;
        } else if (*p == '"' || *p == '\'') {
            const char q = *p;
            *o++ = *p++;
            while (*p && *p != q) {
                if (*p == '\\' && p[1]) *o++ = *p++;
                *o++ = *p++;
            }
            if (*p) *o++ = *p++;
        } else if (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        else *o++ = *p++;
    }
    *o = 0;
    return s;
}
/* how often s holds line (spaces removed); an assignment pin ("x =") counts only where no second "=" follows */
static int src_count(const char *s, const char *line) {
    char pat[512];
    size_t k = 0;
    for (const char *p = line; *p && k + 1 < sizeof pat; p++)
        if (*p != ' ' && *p != '\t') pat[k++] = *p;
    pat[k] = 0;
    const int assign = k && pat[k - 1] == '=';
    int c = 0;
    for (const char *p = s; (p = strstr(p, pat)) != NULL; p += k) c += !assign || p[k] != '=';
    return c;
}

#define C3D_SRC "source/platform/3ds/bottom_c3d.c"
#define PVR_SRC "source/platform/3ds/pvr_c3d.c"
#define PC_SRC "source/platform/host/hud_split.c"
enum { N_SRC = 3 };
static const char *const k_src[N_SRC] = {C3D_SRC, PVR_SRC, PC_SRC};
#define MENU_SRC "source/platform/3ds/warpmenu.c"
static const struct {
    const char *file, *line;
    int n;
    const char *why;
} k_pins[] = {
    {C3D_SRC, "int sc = g_frog && bottom_scene(&lv, &act) ? froggy_scene(lv, act, bottom_character()) : FROG_NONE;", 1,
     "his scene with Pictures On and Off, only with his model"},
    {C3D_SRC, "if (g_cfg.froggy > 0) g_frog = froggy_load(why, sizeof why);", 1, "the key froggy=0: no model"},
    {C3D_SRC, "g_frog =", 2, "the model set only by that load and cleared at the exit"},
    {C3D_SRC, "g_frog_live = sc != FROG_NONE;", 1, "he shows exactly in his scenes"},
    {C3D_SRC, "g_frog_live =", 2, "set only there and cleared at the exit"},
    {C3D_SRC, "C3D_RenderTargetClear(g_bt, C3D_CLEAR_ALL, g_frog_scene == FROG_SAND_HILL && g_cfg.bottom_bg > 0 ? "
              "(FROG_BG_RGB << 8) | 0xFFu : BOTTOM_CLEAR, 0);", 1, "his tone on Sand Hill with Pictures On, else black"},
    {C3D_SRC, "int w = g_frog_scene == FROG_SAND_HILL ? BG_ID_NONE : bg_resolve();", 1, "no picture on Sand Hill"},
    {C3D_SRC, "if (!g_bg_on || want == BG_ID_NONE) return -1;", 1, "no picture with Pictures Off"},
    {C3D_SRC, "g_cfg.bottom_bg = on != 0; g_bg_on = on && g_quad_vbo && g_bg_thread;", 1, "the Menu's row: On or Off"},
    {C3D_SRC, "g_cfg.bottom_bg =", 1, "the running value written only there"},
    {C3D_SRC, "if (g_frog_scene == FROG_SAND_HILL) frog_draw();", 1, "on Sand Hill over the clear, under the bar"},
    {C3D_SRC, "under_draw(slot, g_frog_scene == FROG_BIG_STAGE);", 1, "on Big's stages over the picture"},
    {C3D_SRC, "frog_draw();", 3, "drawn at no other place (that one, and under_draw's two)"},
    {C3D_SRC, "if (g_frog_live) { g_bot_why_frog++; return 1; }", 1, "his one redraw rule: every top picture, in every scene"},
    {C3D_SRC, "g_bot_why_frog++", 1, "and no second one"},
    {C3D_SRC, "froggy_place(pvr_c3d_hud_on_bottom(), &cx, &cy, &sz);", 1, "his place by the HUD's place alone, asked at each pass"},
    {PVR_SRC, "int pvr_c3d_hud_on_bottom(void) { return g_hud_mode == HUD_MODE_BOTTOM && bottom_c3d_live(); }", 1,
     "the HUD's place: the mode in use (the touch and the Menu change it), not the one configured"},
    {C3D_SRC, "u32 n = froggy_transform(g_frog, froggy_angle(osGetTime()), cx, cy, sz, g_frog_vbo);", 1,
     "there, at the clock's angle"},
    {C3D_SRC, "froggy_transform(", 1, "and transformed at no other place"},
    {PC_SRC, "froggy_place(g_bot_hud, &cx, &cy, &sz);", 1, "the PC model's place"},
    {PC_SRC, "int sc = g_frog && bottom_scene(&lv, &act) ? froggy_scene(lv, act, bottom_character()) : FROG_NONE;", 1,
     "the PC model's scene"},
    {PC_SRC, "int id = frog || !g_pictures ? BG_ID_NONE : bg_resolve();", 1, "the PC model's picture"},
    {PC_SRC, "u32 c = frog && g_pictures ? 0xFF000000u | FROG_BG_RGB : pic ? pic[i] : BOTTOM_CLEAR_ARGB;", 1,
     "the PC model's tone, picture and black"},
};
/* How many of those lines the texts (one per k_src) do not hold as often as they should; say: name each. */
static int pins_bad(char *const text[N_SRC], int say) {
    int bad = 0;
    for (size_t i = 0; i < sizeof k_pins / sizeof *k_pins; i++) {
        int f = 0;
        while (strcmp(k_pins[i].file, k_src[f])) f++;
        const int c = src_count(text[f], k_pins[i].line);
        if (c == k_pins[i].n) continue;
        bad++;
        if (say) printf("  %s: \"%s\" found %d times, wanted %d: %s\n", k_pins[i].file, k_pins[i].line, c, k_pins[i].n, k_pins[i].why);
    }
    return bad;
}
/* s with its one a (spaces removed) replaced by b: NULL when a is not there exactly once. */
static char *planted(const char *s, const char *a, const char *b) {
    const char *p = strstr(s, a);
    if (!p || strstr(p + 1, a)) return NULL;
    char *o = (char *)malloc(strlen(s) + strlen(b) + 1);
    if (o) sprintf(o, "%.*s%s%s", (int)(p - s), s, b, p + strlen(a));
    return o;
}

static void check_sources(void) {
    CHECK(FROG_SIZE_PX == 160.0f && FROG_HUD_SIZE_PX == 155.0f, "his size: %g px, beside the HUD %g, chosen 160 and 155",
          (double)FROG_SIZE_PX, (double)FROG_HUD_SIZE_PX);
    CHECK(FROG_TURN_MS == 2000, "one turn takes %d ms, chosen 2000", (int)FROG_TURN_MS);
    CHECK(FROG_BG_RGB == 0x18202Cu, "the tone behind him: %06X, chosen 18202C", (unsigned)FROG_BG_RGB);
    /* a literal keeps its spaces in src_text's text */
    char *menu = src_text(MENU_SRC);
    CHECK(menu && strstr(menu, "{G_HUD,SK_BOTTOM_BG,\"Pictures\",OPT(o_on_off),\"Pictures on this screen: the game's menu "
                               "background, and your own level pictures.\"}"),
          MENU_SRC ": the row Pictures or its help is not the one written here");
    free(menu);
    char *text[N_SRC];
    int read = 1;
    for (int f = 0; f < N_SRC; f++) {
        text[f] = src_text(k_src[f]);
        CHECK(text[f] != NULL, "%s cannot be read (run from the checkout's root)", k_src[f]);
        read &= text[f] != NULL;
    }
    if (read) {
        const int bad = pins_bad(text, 1);
        CHECK(bad == 0, "%d of the lines above are not in the sources as written here", bad);
        /* planted faults: the redraw only at a new step on Big's stages, a place of its own there, a clock in steps;
         * the two places the wrong way round, the place by the configured value */
        static const struct { int f; const char *a, *b; } old[] = {
            {0, "if(g_frog_live){g_bot_why_frog++;return1;}",
             "if(g_frog_live&&(g_frog_scene!=FROG_BIG_STAGE||step!=g_frog_drawn_step)){g_bot_why_frog++;return1;}"},
            {0, "froggy_place(pvr_c3d_hud_on_bottom(),&cx,&cy,&sz);",
             "froggy_place(g_frog_scene==FROG_BIG_STAGE,&cx,&cy,&sz);"},
            {0, "froggy_angle(osGetTime())", "froggy_angle(osGetTime()/83*83)"},
            {1, "{returng_hud_mode==HUD_MODE_BOTTOM&&bottom_c3d_live();}",
             "{returng_hud_mode!=HUD_MODE_BOTTOM&&bottom_c3d_live();}"},
            {1, "{returng_hud_mode==HUD_MODE_BOTTOM&&bottom_c3d_live();}", "{returng_cfg.hud==0&&bottom_c3d_live();}"},
        };
        for (size_t i = 0; i < sizeof old / sizeof *old; i++) {
            char *right = text[old[i].f], *t = planted(right, old[i].a, old[i].b);
            if (t) text[old[i].f] = t;
            CHECK(t && pins_bad(text, 0) > 0, "planted: \"%s\" %s", old[i].b, t ? "is not found" : "could not be planted");
            text[old[i].f] = right;
            free(t);
        }
    }
    for (int f = 0; f < N_SRC; f++) free(text[f]);
}

int main(int argc, char **argv) {
    check_decoder();
    check_arith();
    check_sources();
    int disc = check_disc(argc > 1 ? argv[1] : NULL, argc > 2 ? argv[2] : NULL);
    check_loader(disc);
    printf("froggy_check: %d checks, %d failed: the decoder (a made model, 9 broken copies refused), the turn's "
           "arithmetic, his scenes, Pictures On and Off, the loader's refusals (%s); %s\n", g_checks, g_fail,
           disc ? "6 changed or failed reads" : "no disc",
           disc ? "the player's disc: the hashes, the counts, the turn, in the middle and clear of the HUD"
                : "the disc: SKIP (no disc image)");
    return g_fail != 0;
}

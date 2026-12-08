/* Check of Froggy on the bottom screen, Sand Hill and Big's stages (source/core/game/froggy.c, froggy_soft.h). Standalone:
 *   clang -O2 -std=c11 -Wall -ffp-contract=off -Isource tests/froggy_check.c source/core/game/froggy.c \
 *       source/core/hw/prs.c -o build/tests/froggy.exe
 *   build/tests/froggy.exe [GDI [OUTDIR]]
 *
 * 1. The decoder on a model made here (no game data): a root object at FROG_ROOT with one model of four points and
 *    one strip, a texture archive of eight 8x8 textures: two triangles, six corners, one group, the pivot and size;
 *    then broken copies (a pointer outside the block, a point count out of range, a strip past the block, a missing
 *    texture, a material index out of range) must each be refused, and froggy_free leaves nothing.
 * 2. The turn's arithmetic (froggy_transform, froggy_angle): every vertex at 0..359 degrees against a computation
 *    in double precision (position, depth, w, colour); the pivot lands on (FROG_CX, FROG_CY) with w 1 and depth
 *    0.5; a point on the axis of length size/2 lands FROG_SIZE_PX/2 from it at angle 0; depth and w in range; the
 *    lit side and the other side swap after half a turn; one turn every FROG_TURN_MS. Big's stages: froggy_transform
 *    is froggy_transform_at at Sand Hill's place bit for bit; at Big's place (froggy_place) the pivot and the size;
 *    froggy_step's FROG_BIG_STEPS poses a turn in order; froggy_scene for every level, act and character.
 * 3. With the disc image (GDI, the player's own; else SKIP): froggy_load through this file's own small ISO 9660
 *    reader of the .gdi's data track (gd_read_file, gd_read_file_part: the same calls the app makes), the two
 *    hashes, the counts (15 nodes' 144 points, 200 triangles, 8 textures), the swept box of the turn on the bottom
 *    screen (centred: its middle at x 160) and the HUD's boxes clear of it, the same at Big's place for every pose
 *    against Big's HUD, the place name and the fps text, the time of one transform on this PC;
 *    with OUTDIR, pictures drawn by froggy_soft.h (the 3DS's pass in
 *    software): sheet.ppm (eight views 45 degrees apart), turn_NN.ppm (60 pictures of one turn, 30 a second) and
 *    big_NN.ppm (Big's stages: his FROG_BIG_STEPS poses).
 * 4. The loader's refusals: without a disc froggy_load says the main program could not be read; with it, this
 *    file's reader changes or fails each read in turn (one bit of the model's block, its last byte, one bit of the
 *    texture file, half of it, either read failing) and each must be refused with its own reason.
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
    CHECK(fabsf(f.pivot[0] - 2.0f) < 1e-6f && fabsf(f.pivot[1] - 1.0f) < 1e-6f && fabsf(f.pivot[2] - 0.5f) < 1e-6f &&
              f.size == 4.0f,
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

static void reference(const Froggy *f, double ang, u32 vi, double *pos, double *scr, double *nl) {
    double t = FROG_TILT_DEG * 3.14159265358979 / 180.0, ct = cos(t), st = sin(t), ca = cos(ang), sa = sin(ang);
    double x = f->vpos[vi][0] - f->pivot[0], y = f->vpos[vi][1] - f->pivot[1], z = f->vpos[vi][2] - f->pivot[2];
    /* turn about y, then tilt about x */
    double x1 = ca * x + sa * z, z1 = -sa * x + ca * z;
    double py = ct * y - st * z1, pz = st * y + ct * z1, px = x1;
    double s = FROG_SIZE_PX / f->size, D = FROG_CAM_DIST * f->size, w = (D - pz) / D;
    scr[0] = FROG_CX + px * s / w;
    scr[1] = FROG_CY - py * s / w;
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

static void check_turn(const Froggy *f, const char *tag) {
    static FrogVert v[FROG_MAX_CORNERS];
    double worst = 0.0, worstc = 0.0;
    for (int deg = 0; deg < 360; deg++) {
        double ang = deg * 3.14159265358979 / 180.0;
        u32 n = froggy_transform(f, (f32)ang, v);
        CHECK(n == f->ncorners, "%s: %u vertices", tag, n);
        for (u32 gi = 0; gi < f->ngroups; gi++)
            for (u32 c = f->g[gi].first; c < (u32)f->g[gi].first + f->g[gi].count; c += 3) {
                double scr[3][2], pos[3][4], nl[3];
                for (int j = 0; j < 3; j++) reference(f, ang, f->cvert[c + j], pos[j], scr[j], &nl[j]);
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
    printf("%s: 360 angles, worst position %.2g, worst colour %.2g\n", tag, worst, worstc);
}

static void check_arith(void) {
    static u8 blk[FROG_BLOCK_SIZE], pvm[4096];
    u32 np = make_pvm(pvm);
    make_block(blk);
    static Froggy f;
    char why[160];
    if (!froggy_decode(blk, FROG_BLOCK_SIZE, pvm, np, &f, why, sizeof why)) { CHECK(0, "decode: %s", why); return; }
    check_turn(&f, "made model");
    /* the pivot and the size: two extra points through the pivot (its y and z) at x = pivot +- size/2 */
    f.vpos[0][0] = f.pivot[0] - f.size / 2; f.vpos[0][1] = f.pivot[1]; f.vpos[0][2] = f.pivot[2];
    f.vpos[1][0] = f.pivot[0] + f.size / 2; f.vpos[1][1] = f.pivot[1]; f.vpos[1][2] = f.pivot[2];
    f.vpos[2][0] = f.pivot[0]; f.vpos[2][1] = f.pivot[1]; f.vpos[2][2] = f.pivot[2];
    static FrogVert v[FROG_MAX_CORNERS];
    froggy_transform(&f, 0.0f, v);
    const FrogVert *a = &v[1], *b = &v[0], *c = &v[2]; /* corners 0 1 2 are points 0 1 2 */
    f32 ax = (1.0f - a->pos[1] / a->pos[3]) * 160.0f, bx = (1.0f - b->pos[1] / b->pos[3]) * 160.0f;
    f32 cx = (1.0f - c->pos[1] / c->pos[3]) * 160.0f, cy = (1.0f - c->pos[0] / c->pos[3]) * 120.0f;
    CHECK(fabsf(cx - FROG_CX) < 1e-3f && fabsf(cy - FROG_CY) < 1e-3f && fabsf(c->pos[3] - 1.0f) < 1e-6f &&
          fabsf(-c->pos[2] / c->pos[3] - 0.5f) < 1e-6f, "the pivot at %g %g w %g", cx, cy, c->pos[3]);
    CHECK(fabsf((ax - bx) - FROG_SIZE_PX) < 1e-3f, "the size: %g px", ax - bx);
    /* a quarter turn takes the head (-x) toward the viewer: larger depth */
    froggy_transform(&f, 3.14159265f / 2, v);
    CHECK(-v[0].pos[2] / v[0].pos[3] > 0.5f + 0.1f && -v[1].pos[2] / v[1].pos[3] < 0.5f - 0.1f,
          "a quarter turn: depths %g %g", -v[0].pos[2] / v[0].pos[3], -v[1].pos[2] / v[1].pos[3]);
    /* the clock */
    CHECK(froggy_angle(0) == 0.0f && froggy_angle(FROG_TURN_MS) == 0.0f &&
          fabsf(froggy_angle(FROG_TURN_MS / 4) - 3.14159265f / 2) < 1e-5f &&
          fabsf(froggy_angle(3ull * FROG_TURN_MS + FROG_TURN_MS / 2) - 3.14159265f) < 1e-5f, "froggy_angle");
    /* Sand Hill's transform is the placed one at Sand Hill's place, bit for bit */
    {
        static FrogVert w[FROG_MAX_CORNERS];
        f32 cx, cy, sz;
        froggy_place(FROG_SAND_HILL, &cx, &cy, &sz);
        CHECK(cx == FROG_CX && cy == FROG_CY && sz == FROG_SIZE_PX, "Sand Hill's place");
        for (int deg = 0; deg < 360; deg += 7) {
            u32 n1 = froggy_transform(&f, (f32)deg * 0.0174533f, v), n2 = froggy_transform_at(&f, (f32)deg * 0.0174533f, cx, cy, sz, w);
            CHECK(n1 == n2 && !memcmp(v, w, n1 * sizeof *v), "froggy_transform != froggy_transform_at at %d degrees", deg);
        }
        /* Big's place: the pivot on (FROG_BIG_CX, FROG_BIG_CY) with w 1, his longest side FROG_BIG_SIZE_PX */
        froggy_place(FROG_BIG_STAGE, &cx, &cy, &sz);
        CHECK(cx == FROG_BIG_CX && cy == FROG_BIG_CY && sz == FROG_BIG_SIZE_PX, "Big's place");
        froggy_transform_at(&f, 0.0f, cx, cy, sz, w);
        const FrogVert *pa = &w[1], *pb = &w[0], *pc = &w[2];
        f32 px = (1.0f - pc->pos[1] / pc->pos[3]) * 160.0f, py = (1.0f - pc->pos[0] / pc->pos[3]) * 120.0f;
        f32 qa = (1.0f - pa->pos[1] / pa->pos[3]) * 160.0f, qb = (1.0f - pb->pos[1] / pb->pos[3]) * 160.0f;
        CHECK(fabsf(px - FROG_BIG_CX) < 1e-3f && fabsf(py - FROG_BIG_CY) < 1e-3f && fabsf(pc->pos[3] - 1.0f) < 1e-6f,
              "Big's pivot at %g %g", px, py);
        CHECK(fabsf((qa - qb) - FROG_BIG_SIZE_PX) < 1e-3f, "Big's size: %g px", qa - qb);
    }
    /* the steps on Big's stages: FROG_BIG_STEPS poses a turn, each FROG_TURN_MS / FROG_BIG_STEPS long, in order */
    {
        u32 last = 0, changes = 0;
        int ok = froggy_step(0, FROG_BIG_STEPS) == 0 && froggy_step(FROG_TURN_MS - 1, FROG_BIG_STEPS) == FROG_BIG_STEPS - 1 &&
                 froggy_step(FROG_TURN_MS, FROG_BIG_STEPS) == 0 && froggy_step(12345, 0) == 0;
        for (u64 ms = 0; ms < 3ull * FROG_TURN_MS; ms++) {
            u32 s = froggy_step(ms, FROG_BIG_STEPS);
            f32 want = (f32)s * (2.0f * 3.14159265f / FROG_BIG_STEPS);
            if (s >= FROG_BIG_STEPS || fabsf(froggy_step_angle(ms, FROG_BIG_STEPS) - want) > 1e-5f) ok = 0;
            if (ms && s != last) {
                changes++;
                if (s != (last + 1) % FROG_BIG_STEPS) ok = 0;
            }
            last = s;
            if (froggy_step_angle(ms, 0) != froggy_angle(ms)) ok = 0;
        }
        CHECK(ok && changes == 3 * FROG_BIG_STEPS - 1, "froggy_step: %u changes in three turns", changes);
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

static void picture(const Froggy *f, f32 ang, u32 *img) {
    static FrogVert v[FROG_MAX_CORNERS];
    static f32 depth[320 * 240];
    for (int i = 0; i < 320 * 240; i++) { img[i] = 0xFF000000u | FROG_BG_RGB; depth[i] = 0.0f; }
    u32 n = froggy_transform(f, ang, v);
    frogsoft_draw(f, v, n, img, depth);
}

/* The same at Big's place (on the plain tone, to see which pixels he covers). */
static void picture_big(const Froggy *f, f32 ang, u32 *img) {
    static FrogVert v[FROG_MAX_CORNERS];
    static f32 depth[320 * 240];
    f32 cx, cy, sz;
    froggy_place(FROG_BIG_STAGE, &cx, &cy, &sz);
    for (int i = 0; i < 320 * 240; i++) { img[i] = 0xFF000000u | FROG_BG_RGB; depth[i] = 0.0f; }
    u32 n = froggy_transform_at(f, ang, cx, cy, sz, v);
    frogsoft_draw(f, v, n, img, depth);
}

/* What must stay clear of him on Big's stages (bottom-screen pixels, x0 y0 x1 y1): the HUD as the bottom screen's
 * guard places it there (hud_split.c's "placed level 1, 3, 8, 12" boxes of a warp-bot run as Big, joined over the
 * four stages), the place name at the bottom left (its line, or one line higher when the fps text is wide) and
 * the fps text at the bottom right. */
static const int k_big_clear[][4] = {
    {8, 24, 216, 88},   /* WEIGHT, the weight in grams and the rings: placed (8,24)-(184,88), the weight's "g" to x ~205 */
    {8, 176, 73, 208},  /* the lives: placed (8,176)-(73,208) */
    {8, 196, 224, 240}, /* the place name, on its line or one line higher, as long as "Emerald Coast" or longer */
    {120, 216, 320, 240}, /* the fps text, with a warning before it */
};
#define BIG_CLEAR_N ((int)(sizeof k_big_clear / sizeof k_big_clear[0]))

static void check_big(const Froggy *f) {
    static FrogVert v[FROG_MAX_CORNERS];
    f32 cx, cy, sz;
    froggy_place(FROG_BIG_STAGE, &cx, &cy, &sz);
    f32 bx0 = 1e9f, by0 = 1e9f, bx1 = -1e9f, by1 = -1e9f;
    for (int deg = 0; deg < 360; deg++) {
        u32 n = froggy_transform_at(f, (f32)deg * 3.14159265f / 180.0f, cx, cy, sz, v);
        for (u32 i = 0; i < n; i++) {
            f32 x = (1.0f - v[i].pos[1] / v[i].pos[3]) * 160.0f, y = (1.0f - v[i].pos[0] / v[i].pos[3]) * 120.0f;
            if (x < bx0) bx0 = x;
            if (x > bx1) bx1 = x;
            if (y < by0) by0 = y;
            if (y > by1) by1 = y;
        }
    }
    CHECK(bx0 >= 0.0f && by0 >= 0.0f && bx1 <= 320.0f && by1 <= 240.0f, "Big's stages: the turn leaves the screen");
    CHECK(fabsf((bx0 + bx1) * 0.5f - 160.0f) <= 1.0f, "Big's stages: the turn's middle is x %.1f", (bx0 + bx1) * 0.5f);
    printf("disc: on Big's stages the turn sweeps (%.0f,%.0f)-(%.0f,%.0f)\n", bx0, by0, bx1, by1);
    /* every pose he is drawn in there (FROG_BIG_STEPS a turn) stays off the HUD, the place name and the fps */
    static u32 img[320 * 240];
    int hit = 0;
    for (u32 k = 0; k < FROG_BIG_STEPS; k++) {
        picture_big(f, froggy_step_angle((u64)k * FROG_TURN_MS / FROG_BIG_STEPS, FROG_BIG_STEPS), img);
        for (int b = 0; b < BIG_CLEAR_N; b++)
            for (int y = k_big_clear[b][1]; y < k_big_clear[b][3]; y++)
                for (int x = k_big_clear[b][0]; x < k_big_clear[b][2]; x++) hit += img[y * 320 + x] != (0xFF000000u | FROG_BG_RGB);
    }
    CHECK(hit == 0, "Big's stages: his poses cover %d pixel-pictures of the HUD's, the name's and the fps's boxes", hit);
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
    check_turn(f, "disc model");
    /* the swept box of the turn on the bottom screen */
    static FrogVert v[FROG_MAX_CORNERS];
    f32 bx0 = 1e9f, by0 = 1e9f, bx1 = -1e9f, by1 = -1e9f;
    for (int deg = 0; deg < 360; deg++) {
        u32 n = froggy_transform(f, (f32)deg * 3.14159265f / 180.0f, v);
        for (u32 i = 0; i < n; i++) {
            f32 x = (1.0f - v[i].pos[1] / v[i].pos[3]) * 160.0f, y = (1.0f - v[i].pos[0] / v[i].pos[3]) * 120.0f;
            if (x < bx0) bx0 = x;
            if (x > bx1) bx1 = x;
            if (y < by0) by0 = y;
            if (y > by1) by1 = y;
        }
    }
    CHECK(bx0 >= 0.0f && by0 >= 0.0f && bx1 <= 320.0f && by1 <= 240.0f, "the turn leaves the screen");
    /* centred left to right: the middle of what he sweeps in a whole turn on the screen's middle, x 160 */
    CHECK(fabsf((bx0 + bx1) * 0.5f - 160.0f) <= 1.0f, "the turn's middle is x %.1f, not 160", (bx0 + bx1) * 0.5f);
    printf("disc: the turn sweeps (%.0f,%.0f)-(%.0f,%.0f) of the 320x240 bottom screen\n", bx0, by0, bx1, by1);
    /* the pixels he covers in a whole turn (drawn, 2 degrees apart) stay clear of Sand Hill's HUD as the bottom
     * screen's guard places it (hud_split.c's "placed level 38" boxes: time and rings, the gate counter, the lives) */
    {
        static const int hud[3][4] = {{8, 24, 184, 88}, {248, 24, 312, 56}, {8, 160, 73, 192}};
        static u32 img[320 * 240];
        int hit = 0;
        for (int deg = 0; deg < 360; deg += 2) {
            picture(f, (f32)deg * 3.14159265f / 180.0f, img);
            for (int b = 0; b < 3; b++)
                for (int y = hud[b][1]; y < hud[b][3]; y++)
                    for (int x = hud[b][0]; x < hud[b][2]; x++) hit += img[y * 320 + x] != (0xFF000000u | FROG_BG_RGB);
        }
        CHECK(hit == 0, "his turn covers %d pixel-pictures of the HUD's boxes", hit);
    }
    check_big(f);
    /* the time of one transform (the 3DS's per-picture CPU work, without the copy and the flush) */
    clock_t t0 = clock();
    u32 iters = 20000;
    f32 sink = 0.0f;
    for (u32 i = 0; i < iters; i++) {
        froggy_transform(f, (f32)i * 0.01f, v);
        sink += v[i % f->ncorners].pos[0];
    }
    double us = (double)(clock() - t0) / CLOCKS_PER_SEC * 1e6 / iters;
    printf("disc: one transform %.2f us on this PC (%u points, %u corners, %u bytes of vertices a picture)%s\n", us,
           f->nverts, f->ncorners, f->ncorners * (u32)sizeof(FrogVert), sink == 12345.0f ? " " : "");
    if (out && out[0]) {
        static u32 img[320 * 240], sheet[(4 * 324) * (2 * 244)];
        for (int i = 0; i < 4 * 324 * 2 * 244; i++) sheet[i] = 0xFF282828u;
        for (int k = 0; k < 8; k++) {
            picture(f, (f32)k * 3.14159265f / 4.0f, img);
            for (int y = 0; y < 240; y++)
                memcpy(&sheet[((k / 4) * 244 + y) * (4 * 324) + (k % 4) * 324], &img[y * 320], 320 * 4);
        }
        char p[1200];
        snprintf(p, sizeof p, "%s/sheet.ppm", out);
        ppm(p, sheet, 4 * 324, 2 * 244);
        for (int k = 0; k < 60; k++) { /* 30 pictures a second, one turn in 2 s: the 3DS's clock at those times */
            picture(f, froggy_angle((u64)k * FROG_TURN_MS / 60), img);
            snprintf(p, sizeof p, "%s/turn_%02d.ppm", out, k);
            ppm(p, img, 320, 240);
        }
        for (u32 k = 0; k < FROG_BIG_STEPS; k++) { /* Big's stages: his poses */
            picture_big(f, froggy_step_angle((u64)k * FROG_TURN_MS / FROG_BIG_STEPS, FROG_BIG_STEPS), img);
            snprintf(p, sizeof p, "%s/big_%02u.ppm", out, (unsigned)k);
            ppm(p, img, 320, 240);
        }
        printf("disc: pictures in %s (sheet.ppm, turn_00..59.ppm, big_00..%02d.ppm)\n", out, FROG_BIG_STEPS - 1);
    }
    froggy_free(f);
    free(f);
    return 1;
}

int main(int argc, char **argv) {
    check_decoder();
    check_arith();
    int disc = check_disc(argc > 1 ? argv[1] : NULL, argc > 2 ? argv[2] : NULL);
    check_loader(disc);
    printf("froggy_check: %d checks, %d failed: the decoder (a made model, 9 broken copies refused), the turn's "
           "arithmetic, Big's place, steps and stages, the loader's refusals (%s); %s\n", g_checks, g_fail,
           disc ? "6 changed or failed reads" : "no disc",
           disc ? "the player's disc: the hashes, the counts, the turn, Big's stages clear of the HUD"
                : "the disc: SKIP (no disc image)");
    return g_fail != 0;
}

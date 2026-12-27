/* The made levels (config mipmake; core/video/pvr_mipmake.h): which textures get them, over every word that decides it;
 * every level of random and of awkward pictures, in the PICA's layout, against a plain average worked out texel by texel
 * from the picture above it (all three formats, square and not, up to 1024 texels); that the last level is still as light,
 * as red, green and blue, and as solid as the picture; that no edge takes on the colour behind a hole; who may be drawn with
 * them: every way to blend, worked out on pictures with holes, where the levels must give the light of the picture (and the
 * check must see it when the rule for that is taken out); when they are made; and the word the chip gets, on every target of the top screen. What the renderer does with them (the memory, the chip, the
 * batches, the keys) is run by tests/mipmake_run_check.c; that it does so at the right places, and only with the key, is
 * held by tests/s3d_src_check.c. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core/video/pvr_mipmake.h"
#include "core/video/pvr_picflat.h"

static int g_n, g_bad;
#define CHECK(c, ...) do { g_n++; if (!(c)) { if (g_bad++ < 20) { printf("FAIL: " __VA_ARGS__); printf("\n"); } } } while (0)

static unsigned g_s = 1;
static u32 rnd(void) { g_s ^= g_s << 13; g_s ^= g_s >> 17; g_s ^= g_s << 5; return g_s >> 8; }

/* ---- the PICA's layout, as the renderer writes it (pvr_c3d.c tile_offset): row 0 is the picture's last ---- */
static u32 at(u32 x, u32 y, u32 w, u32 h) {
    y = h - 1 - y;
    u32 m = 0;
    for (int b = 0; b < 3; b++) m |= (x >> b & 1u) << (2 * b) | (y >> b & 1u) << (2 * b + 1);
    return ((y >> 3) * (w >> 3) + (x >> 3)) * 64 + m;
}
/* a texel's channels, red, green, blue, alpha, and back */
static const u8 k_sh[3][4] = {{11, 6, 1, 0}, {11, 5, 0, 0}, {12, 8, 4, 0}}, k_bits[3][4] = {{5, 5, 5, 1}, {5, 6, 5, 0}, {4, 4, 4, 4}};
static u32 chan(u32 fmt, u32 c, int k) { return c >> k_sh[fmt][k] & ((1u << k_bits[fmt][k]) - 1u); }

/* one level's texel from the four above it, by the rule's words and with nothing clever */
static u32 plain(u32 fmt, const u32 *c, u32 lv, u32 tie) {
    const u32 up = lv & 1u ? 2 : 1;
    u32 a = 0, wt[4], same = 1, out = 0;
    for (int i = 0; i < 4; i++) a += wt[i] = fmt == 1 ? 1 : chan(fmt, c[i], 3);
    for (int i = 1; i < 4; i++) same &= wt[i] == wt[0];
    if (same) wt[0] = wt[1] = wt[2] = wt[3] = 1;
    for (int k = 0; k < 3; k++) {
        u32 s = 0, d = 0;
        for (int i = 0; i < 4; i++) s += chan(fmt, c[i], k) * wt[i], d += wt[i];
        const u32 r = same ? up : fmt == 0 && d == 2 ? up - 1 : d / 2; /* a mixed texel is rounded to the nearest */
        out |= (s + r) / d << k_sh[fmt][k];
    }
    if (fmt == 0) out |= a > 2 || (a == 2 && tie);
    if (fmt == 2) out |= (a + up) / 4;
    return out;
}

/* ---- which textures ------------------------------------------------------------------------------------------------- */
static void check_which(void) {
    for (u32 hi = 0; hi < 64; hi++) /* TCW bits 26-31: scan order, format, VQ, levels of its own */
        for (u32 sz = 0; sz < 64; sz++) {
            const u32 fmt = hi >> 1 & 7u, vq = hi >> 4 & 1u, own = hi >> 5, scan = hi & 1u && !vq;
            const u32 w = 8u << (sz >> 3), h = 8u << (sz & 7u), n = pvr_made_levels(hi << 26 | 0x12345u, 0x9410A4C0u | sz);
            if (own || fmt > 2 || scan) CHECK(!n, "TCW %08X gets levels", hi << 26);
            else CHECK((w < h ? w : h) >> n == 8, "TCW %08X, %ux%u: %u levels", hi << 26, w, h, n);
        }
}

/* ---- the levels ----------------------------------------------------------------------------------------------------- */
enum { NOISE, SMOOTH, ONE, HOLES, MESH, NKIND };
static u32 texel(u32 fmt, int kind, u32 x, u32 y, u32 col) {
    const u32 full = fmt == 0 ? 1u : fmt == 2 ? 15u : 0u;
    switch (kind) {
    case NOISE: return rnd() & 0xFFFFu;
    case SMOOTH: {
        u32 c = 0;
        for (int k = 0; k < 3; k++) {
            const u32 top = (1u << k_bits[fmt][k]) - 1u;
            c |= (u32)(((float)top) * (0.5f + 0.5f * sinf((float)(x * (k + 1) + 3 * y) * 0.031f))) << k_sh[fmt][k];
        }
        return c | (fmt == 2 ? (x + y) >> 2 & 15u : full);
    }
    case ONE: return col;
    case HOLES: return (x / 5 + y / 7) & 1u ? (col & ~full) | full : 0u; /* black behind the holes, as the game has it */
    default: return (x + y) & 1u ? (col & ~full) | full : 0u;
    }
}

static void check_picture(u32 fmt, u32 lw, u32 lh, int kind, u32 col) {
    const u32 w = 8u << lw, h = 8u << lh, n = lw < lh ? lw : lh, low = pvr_made_texels(w, h, n);
    u16 *const p = malloc((w * h + low + 64) * 2);
    double sum0[4] = {0};
    if (!p) return;
    memset(p, 0xA5, (w * h + low + 64) * 2);
    for (u32 y = 0; y < h; y++)
        for (u32 x = 0; x < w; x++) p[at(x, y, w, h)] = (u16)texel(fmt, kind, x, y, col);
    const u16 *src = p;
    u32 off = 0;
    for (u32 lv = 0; lv <= n; lv++) {
        const u32 dw = w >> lv, dh = h >> lv;
        double sum[4] = {0};
        u32 bad = 0, dark = 0;
        const u16 *d = p + off;
        if (lv) {
            const u32 sw = dw * 2, sh = dh * 2;
            d = src + sw * sh;
            pvr_made_down((u16 *)d, src, sw, sh, fmt, lv);
            for (u32 y = 0; y < dh; y++)
                for (u32 x = 0; x < dw; x++) {
                    const u32 c[4] = {src[at(2 * x, 2 * y, sw, sh)], src[at(2 * x + 1, 2 * y, sw, sh)],
                                      src[at(2 * x, 2 * y + 1, sw, sh)], src[at(2 * x + 1, 2 * y + 1, sw, sh)]};
                    bad += d[at(x, y, dw, dh)] != plain(fmt, c, lv, (x ^ (dh - 1 - y)) & 1u);
                }
            CHECK(!bad, "format %u, %ux%u, picture %d, level %u: %u texels differ from the plain average", fmt, w, h, kind, lv, bad);
            src = d;
        }
        const u32 full = fmt == 0 ? 1u : 0u;
        for (u32 i = 0; i < dw * dh; i++) {
            for (int k = 0; k < 4; k++) sum[k] += (double)chan(fmt, d[i], k) / (dw * dh);
            dark += kind == HOLES && fmt == 0 && (d[i] & full) && (u32)(d[i] & 0xFFFEu) != (col & 0xFFFEu);
        }
        CHECK(!dark, "%ux%u, level %u: %u solid texels took on the colour of the holes", w, h, lv, dark);
        if (!lv) memcpy(sum0, sum, sizeof sum0);
        else if (kind != HOLES && kind != MESH && (fmt != 0 || kind != NOISE))
            for (int k = 0; k < (fmt == 2 && kind != ONE ? 0 : 3); k++) /* 4444's colours are weighted, no plain mean */
                CHECK(fabs(sum[k] - sum0[k]) < 0.5 || dw * dh < 256, "format %u, %ux%u, picture %d, level %u, channel %d: mean %.2f, was %.2f",
                      fmt, w, h, kind, lv, k, sum[k], sum0[k]);
        if (fmt == 2) CHECK(fabs(sum[3] - sum0[3]) < 0.6 || dw * dh < 256, "4444, %ux%u, picture %d, level %u: mean alpha %.2f, was %.2f",
                            w, h, kind, lv, sum[3], sum0[3]);
        if (fmt == 0 && kind != ONE && (kind != HOLES || lv < 2) && dw * dh >= 256) /* after that a hole is about a texel */
            CHECK(fabs(sum[3] - sum0[3]) < 0.1, "%ux%u, level %u: solid part %.2f, was %.2f", w, h, lv, sum[3], sum0[3]);
        off += dw * dh;
    }
    CHECK(off == w * h + low, "%ux%u: %u texels in all, room for %u", w, h, off, w * h + low);
    for (u32 i = 0; i < 64; i++) CHECK(p[w * h + low + i] == 0xA5A5u, "%ux%u: written past the last level", w, h);
    free(p);
}

static void check_levels(void) {
    for (u32 fmt = 0; fmt < 3; fmt++)
        for (u32 lw = 0; lw < 8; lw++)
            for (u32 lh = 0; lh < 8; lh++) {
                if (lw + lh > 12 && lw != lh) continue; /* the biggest: square ones only, for the time */
                for (int k = 0; k < NKIND; k++) check_picture(fmt, lw, lh, k, k == ONE && (lw & 1u) ? 0xFFFFu : rnd() & 0xFFFFu);
            }
    /* one colour stays that colour in every format, whatever it is; every sum of four alphas divides as it should */
    for (u32 fmt = 0; fmt < 3; fmt++)
        for (u32 c = 0; c < 0x10000u; c++) {
            const u16 s[4] = {(u16)c, (u16)c, (u16)c, (u16)c};
            for (u32 lv = 1; lv < 3; lv++) {
                const u32 up = 3 - lv, r = fmt == 1 ? made_565(s, up) : fmt == 0 ? made_5551(s, up, lv & 1u) : made_4444(s, up);
                CHECK(r == c, "format %u: %04X becomes %04X", fmt, c, r);
            }
        }
    for (u32 a = 1; a <= 60; a++)
        for (u32 v = 0; v <= 15 * a + a / 2; v++) CHECK(v * (65536u / a + 1) >> 16 == v / a, "%u / %u", v, a);
}

/* ---- who may be drawn with them ----------------------------------------------------------------------------------------- */
/* What a texel puts on the screen, one channel, by the PVR's words (shading, TSP 7-6; the texture's alpha used or not,
 * 19; the two factors of a translucent polygon, 31-26; an alpha test for punch-through; an opaque one covers). */
#define BASE 0.8
#define BASE_A 0.9
#define BEHIND 0.3 /* the screen before, and its alpha */
#define BEHIND_A 0.6
static double factor(u32 f, int dst, double c, double a) {
    const double other = dst ? c : BEHIND, v[4] = {0, other, a, BEHIND_A};
    return f == 0 ? 0 : f == 1 ? 1 : f & 1u ? 1 - v[f >> 1] : v[f >> 1];
}
static double on_screen(u32 list, u32 tsp, double t, double ta) {
    const u32 shade = tsp >> 6 & 3u;
    if (tsp >> 19 & 1u) ta = 1;
    const double c = shade == 0 ? t : shade == 2 ? t * ta + BASE * (1 - ta) : t * BASE, a = shade < 2 ? ta : shade == 2 ? BASE_A : ta * BASE_A;
    if (list == PVR_LIST_PUNCH) return a >= 0.5 ? c : BEHIND;
    if (list != PVR_LIST_TRANS) return c;
    return c * factor(tsp >> 29, 0, c, a) + BEHIND * factor(tsp >> 26 & 7u, 1, c, a);
}
/* the light of a picture (n texels) on the screen, drawn that way */
static double light(const u16 *p, u32 n, u32 fmt, u32 list, u32 tsp) {
    double s = 0;
    for (u32 i = 0; i < n; i++) s += on_screen(list, tsp, chan(fmt, p[i], 0) / (double)((1u << k_bits[fmt][0]) - 1u), fmt == 1 ? 1 : fmt == 0 ? p[i] & 1u : (p[i] & 15u) / 15.0);
    return s / n;
}

typedef int Fits(u32 list, u32 tcw, u32 tsp);
static int fits_all(u32 list, u32 tcw, u32 tsp) { (void)list, (void)tcw, (void)tsp; return 1; }
static int fits_no_ignore(u32 list, u32 tcw, u32 tsp) { return pvr_made_fits(list, tcw, tsp & ~(1u << 19)); }
static int fits_no_opaque(u32 list, u32 tcw, u32 tsp) { return list == PVR_LIST_OPAQUE || pvr_made_fits(list, tcw, tsp); }
static int fits_no_dst(u32 list, u32 tcw, u32 tsp) { return pvr_made_fits(list, tcw, (tsp >> 28 & 1u) ? tsp : tsp & ~(1u << 27)); }
static int fits_added(u32 list, u32 tcw, u32 tsp) { return tsp >> 26 == (1u << 3 | 1u) || pvr_made_fits(list, tcw, tsp); }
static int fits_565(u32 list, u32 tcw, u32 tsp) { return pvr_made_fits(list, tcw & ~(7u << 27), tsp); }

#define FW 128u
/* every way to draw a picture that is half holes (black behind them, as the game has it): how many of those the rule lets
 * use the levels show another light than the picture; *kept: ways the rule leaves out although no level changes the light */
static int other_light(Fits *fits, int *allowed, int *kept) {
    static u16 pic[3][3][FW * FW]; /* format, level */
    static int made;
    int bad = 0;
    for (u32 fmt = 0; fmt < 3 && !made; fmt++) {
        for (u32 i = 0; i < FW * FW; i++) {
            const u32 c = rnd() & 0xFFFFu;
            pic[fmt][0][i] = (u16)(fmt == 1 ? c : rnd() & 1u ? 0u : fmt == 0 ? c | 1u : c);
        }
        for (u32 lv = 1; lv < 3; lv++) pvr_made_down(pic[fmt][lv], pic[fmt][lv - 1], FW >> (lv - 1), FW >> (lv - 1), fmt, lv);
    }
    made = 1;
    *allowed = *kept = 0;
    static const u32 lists[] = {PVR_LIST_OPAQUE, PVR_LIST_TRANS, PVR_LIST_PUNCH};
    for (u32 fmt = 0; fmt < 3; fmt++)
        for (int l = 0; l < 3; l++)
            for (u32 hi = 0; hi < (lists[l] == PVR_LIST_TRANS ? 64u : 1u); hi++) /* both factors */
                for (u32 k = 0; k < 8; k++) { /* the shading, the texture's alpha used or not */
                    const u32 tsp = hi << 26 | (k >> 2) << 19 | (k & 3u) << 6 | 0x100000u;
                    if (lists[l] == PVR_LIST_PUNCH && fmt == 2) continue; /* a test of soft alphas: no plain light to compare */
                    double off = 0;
                    for (u32 lv = 1; lv < 3; lv++) {
                        const double d = fabs(light(pic[fmt][lv], (FW >> lv) * (FW >> lv), fmt, lists[l], tsp) - light(pic[fmt][0], FW * FW, fmt, lists[l], tsp));
                        if (d > off) off = d;
                    }
                    if (fits(lists[l], fmt << 27, tsp)) ++*allowed, bad += off > 0.03;
                    else *kept += off <= 0.03;
                }
    return bad;
}
static void check_fits(void) {
    int allowed, kept, a, k;
    const int bad = other_light(pvr_made_fits, &allowed, &kept);
    CHECK(!bad, "%d of the %d ways to draw that may use the levels show another light than the picture", bad, allowed);
    /* the game's own ways: water and cut-outs by their alpha, glows by it, a solid picture; and the rings, whatever it is */
    CHECK(pvr_made_fits(PVR_LIST_TRANS, 0, 0x949004D2u) && pvr_made_fits(PVR_LIST_TRANS, 2u << 27, 0x849004D2u) && pvr_made_fits(PVR_LIST_PUNCH, 0, 0x209004D2u) &&
          pvr_made_fits(PVR_LIST_OPAQUE, 1u << 27, 0x209004D2u) && pvr_made_fits(PVR_LIST_TRANS, 1u << 27, 0x249004D2u), "a picture whose light the levels give is left out");
    CHECK(!pvr_made_fits(PVR_LIST_TRANS, 0, 0x249004D2u) && !pvr_made_fits(PVR_LIST_TRANS, 2u << 27, 0x249004D2u), "light added whatever its alpha");
    /* the same with the rule taken out, whole or in part: it must be seen */
    static Fits *const plants[] = {fits_all, fits_no_ignore, fits_no_opaque, fits_no_dst, fits_added};
    for (int i = 0; i < 5; i++) CHECK(other_light(plants[i], &a, &k) > 0, "planted fault %d of the rule is not found", i);
    CHECK(other_light(fits_565, &a, &k) == 0 && k > kept, "565 left out where its light is right: not found");
    printf("mipmake_check: who may be drawn with them: %d ways allowed, %d with another light; %d left out for nothing; 6 planted faults\n", allowed, bad, kept);
}

/* ---- when ------------------------------------------------------------------------------------------------------------ */
static void check_when(void) {
    PvrMade m = {0};
    CHECK(!pvr_made_due(&m), "not drawn with them: never made");
    m.want = 1;
    CHECK(pvr_made_due(&m), "drawn with them and kept: made at the next look");
    m.n = 3;
    for (int i = 0; i < 1000; i++) CHECK(!pvr_made_due(&m), "made once");
    CHECK(m.calm == 255, "the looks are counted up to 255");
    pvr_made_changed(&m);
    CHECK(!m.n && !m.want && !m.calm && !m.wait, "new contents after a long rest: as at the start");
    /* a texture rewritten every `every` pictures and always drawn: how many of 3000 pictures make levels */
    for (int every = 1; every <= 200; every++) {
        PvrMade a = {0};
        int made = 0;
        for (int i = 0; i < 3000; i++) {
            if (i && i % every == 0) pvr_made_changed(&a);
            else if (i && pvr_made_due(&a)) a.n = 1, made++;
            a.want = 1;
        }
        const int times = (3000 + every - 1) / every;
        CHECK(every < 2 ? !made : every <= PVR_MADE_WAIT_MAX + 1 ? made <= 5 : made >= times - 1 && made <= times,
              "rewritten every %d pictures: made %d times", every, made);
    }
    PvrMade b = {.want = 1};
    pvr_made_put_off(&b);
    int looks = 1;
    while (!pvr_made_due(&b) && looks < 1000) looks++;
    CHECK(looks == PVR_MADE_WAIT_MAX + 1, "no memory: tried again after %d looks", looks);
}

/* ---- the chip's word ------------------------------------------------------------------------------------------------ */
static void check_word(void) {
    static const struct { float w, h; s32 bias; } tg[] = {{400, 240, -256}, {320, 240, -256}, {800, 240, -256}, {640, 240, -256}, {800, 480, 0}, {640, 480, 0}};
    for (int t = 0; t < 6; t++) {
        const s32 full = pvr_pic_flat_bias(640, 480, tg[t].w, tg[t].h);
        CHECK(pvr_made_bias(1, full, 0) == tg[t].bias && pvr_made_bias(2, full, 0) == tg[t].bias / 2, "target %d", t);
        for (int q = 0; q <= 4; q++) {
            const s32 sharp = pvr_sharp_bias(full, PVR_SHARP_STEP * q), b1 = pvr_made_bias(1, full, sharp), b2 = pvr_made_bias(2, full, sharp);
            CHECK(b1 == full && b2 == (sharp < full / 2 ? sharp : full / 2), "target %d with texsharp=%d", t, q);
        }
        /* a surface seen from the front: whatever a Dreamcast shows at .75 of its size or more is the full picture */
        for (float size = 0.75f; size < 8.0f; size *= 1.03f) {
            const float dx = 640.0f / (tg[t].w * size), dy = 480.0f / (tg[t].h * size);
            const float v = log2f(dx > dy ? dx : dy) + (float)pvr_made_bias(1, full, 0) / 256.0f;
            CHECK(v < 0.5f, "target %d, size %.2f: level %.2f", t, size, v);
        }
    }
    for (u32 n = 0; n <= 7; n++)
        for (s32 b = -512; b <= 0; b++) {
            const u32 w = pvr_made_word(n, b);
            s32 got = (s32)(w & 0x1FFFu);
            if (got & 0x1000) got -= 0x2000;
            CHECK(n ? got == b && w >> 16 == n && !(w & 0xE000u) : !w, "%u levels, bias %d: word %08X", n, (int)b, w);
            CHECK(w == pvr_lod_word(n, 0x2400u, b), "not the word of a texture with levels of its own");
        }
}

int main(void) {
    check_which();
    check_levels();
    check_fits();
    check_when();
    check_word();
    printf("mipmake_check: %d checks, %d failed\n", g_n, g_bad);
    return g_bad != 0;
}

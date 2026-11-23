#pragma once
/* The PC's drawing of froggy_transform's vertices (the host runner's bottom screen, platform/host/hud_split.c, and
 * the check tests/froggy_check.c): the 3DS's bottom pass (platform/3ds/bottom_c3d.c frog_draw) in software, at the
 * bottom screen's own 320x240 pixels, one sample per pixel as the 3DS target has: the clip position as the target
 * maps it (rotated a quarter turn), the depth test GREATER against a buffer cleared to 0, the opaque groups writing
 * the depth and the alpha groups not, texture coordinates and colours interpolated perspective-correct, the
 * texture bilinear with the group's clamp or repeat, texture x colour x 2 (the draw's scale), the alpha groups
 * tested against FROG_ALPHA_REF and blended over. Header only, for PC tools: static functions. */
#include "core/game/froggy.h"

#include <math.h>

static u32 frogsoft_texel(const FrogTex *t, int x, int y) {
    u32 v = t->px[y * t->w + x], a, r, g, b;
    if (t->fmt == 0) { a = v & 0x8000u ? 255 : 0; r = (v >> 10) & 31; g = (v >> 5) & 31; b = v & 31; r = r << 3 | r >> 2; g = g << 3 | g >> 2; b = b << 3 | b >> 2; }
    else if (t->fmt == 1) { a = 255; r = (v >> 11) & 31; g = (v >> 5) & 63; b = v & 31; r = r << 3 | r >> 2; g = g << 2 | g >> 4; b = b << 3 | b >> 2; }
    else { a = ((v >> 12) & 15) * 17; r = ((v >> 8) & 15) * 17; g = ((v >> 4) & 15) * 17; b = (v & 15) * 17; }
    return a << 24 | r << 16 | g << 8 | b;
}

static int frogsoft_wrap(int i, int n, int clamp, int flip) {
    if (clamp) return i < 0 ? 0 : i >= n ? n - 1 : i;
    if (flip) {
        int p = ((i % (2 * n)) + 2 * n) % (2 * n);
        return p < n ? p : 2 * n - 1 - p;
    }
    return ((i % n) + n) % n;
}

/* Bilinear sample (straight alpha), out[4] = a, r, g, b in 0..1. */
static void frogsoft_sample(const FrogTex *t, const FrogGroup *g, f32 u, f32 v, f32 *out) {
    f32 x = u * t->w - 0.5f, y = v * t->h - 0.5f;
    int x0 = (int)floorf(x), y0 = (int)floorf(y);
    f32 ax = x - (f32)x0, ay = y - (f32)y0;
    out[0] = out[1] = out[2] = out[3] = 0.0f;
    for (int k = 0; k < 4; k++) {
        int tx = frogsoft_wrap(x0 + (k & 1), t->w, g->clamp_u, g->flip_u);
        int ty = frogsoft_wrap(y0 + (k >> 1), t->h, g->clamp_v, g->flip_v);
        u32 c = frogsoft_texel(t, tx, ty);
        f32 w = ((k & 1) ? ax : 1.0f - ax) * ((k >> 1) ? ay : 1.0f - ay);
        out[0] += w * (f32)(c >> 24);
        out[1] += w * (f32)((c >> 16) & 255);
        out[2] += w * (f32)((c >> 8) & 255);
        out[3] += w * (f32)(c & 255);
    }
    for (int i = 0; i < 4; i++) out[i] /= 255.0f;
}

/* Draws n vertices (groups as f->g) over argb (320x240, row 0 at the top); depth: 320x240 floats, the caller
 * clears them to 0 once per picture. */
static void frogsoft_draw(const Froggy *f, const FrogVert *v, u32 n, u32 *argb, f32 *depth) {
    for (u32 gi = 0; gi < f->ngroups; gi++) {
        const FrogGroup *g = &f->g[gi];
        const FrogTex *tex = g->tex >= 0 ? &f->tex[g->tex] : NULL;
        for (u32 c = g->first; c + 3 <= (u32)g->first + g->count && c + 3 <= n; c += 3) {
            f32 sx[3], sy[3], iw[3], dz[3];
            for (int j = 0; j < 3; j++) {
                const FrogVert *p = &v[c + j];
                iw[j] = 1.0f / p->pos[3];
                f32 X = p->pos[0] * iw[j], Y = p->pos[1] * iw[j];
                sy[j] = (1.0f - X) * 120.0f; /* the target's x runs down the screen, its y to the left */
                sx[j] = (1.0f - Y) * 160.0f;
                dz[j] = -p->pos[2] * iw[j];
            }
            f32 area = (sx[1] - sx[0]) * (sy[2] - sy[0]) - (sx[2] - sx[0]) * (sy[1] - sy[0]);
            if (fabsf(area) < 1e-9f) continue;
            int x0 = (int)floorf(fminf(sx[0], fminf(sx[1], sx[2]))), x1 = (int)ceilf(fmaxf(sx[0], fmaxf(sx[1], sx[2])));
            int y0 = (int)floorf(fminf(sy[0], fminf(sy[1], sy[2]))), y1 = (int)ceilf(fmaxf(sy[0], fmaxf(sy[1], sy[2])));
            if (x0 < 0) x0 = 0;
            if (y0 < 0) y0 = 0;
            if (x1 > 319) x1 = 319;
            if (y1 > 239) y1 = 239;
            for (int y = y0; y <= y1; y++)
                for (int x = x0; x <= x1; x++) {
                    f32 px = (f32)x + 0.5f, py = (f32)y + 0.5f;
                    f32 b0 = ((sx[1] - px) * (sy[2] - py) - (sx[2] - px) * (sy[1] - py)) / area;
                    f32 b1 = ((sx[2] - px) * (sy[0] - py) - (sx[0] - px) * (sy[2] - py)) / area;
                    f32 b2 = 1.0f - b0 - b1;
                    if (b0 < 0.0f || b1 < 0.0f || b2 < 0.0f) continue;
                    f32 z = b0 * dz[0] + b1 * dz[1] + b2 * dz[2];
                    f32 *dp = &depth[y * 320 + x];
                    if (!(z > *dp)) continue;
                    /* perspective-correct weights */
                    f32 q0 = b0 * iw[0], q1 = b1 * iw[1], q2 = b2 * iw[2], qs = 1.0f / (q0 + q1 + q2);
                    q0 *= qs;
                    q1 *= qs;
                    q2 *= qs;
                    f32 col[4], t[4] = {1.0f, 1.0f, 1.0f, 1.0f};
                    for (int k = 0; k < 4; k++) col[k] = q0 * v[c].col[k] + q1 * v[c + 1].col[k] + q2 * v[c + 2].col[k];
                    if (tex)
                        frogsoft_sample(tex, g, q0 * v[c].uv[0] + q1 * v[c + 1].uv[0] + q2 * v[c + 2].uv[0],
                                        q0 * v[c].uv[1] + q1 * v[c + 1].uv[1] + q2 * v[c + 2].uv[1], t);
                    f32 a = g->alpha ? t[0] * col[3] : 1.0f;
                    if (g->alpha && a * 255.0f <= (f32)FROG_ALPHA_REF) continue;
                    u32 d = argb[y * 320 + x], o = 0xFF000000u;
                    for (int k = 0; k < 3; k++) {
                        f32 s = t[k + 1] * col[k] * 2.0f;
                        if (s > 1.0f) s = 1.0f;
                        f32 dst = (f32)((d >> (16 - 8 * k)) & 255) / 255.0f;
                        f32 r = s * a + dst * (1.0f - a);
                        o |= (u32)(r * 255.0f + 0.5f) << (16 - 8 * k);
                    }
                    argb[y * 320 + x] = o;
                    if (!g->alpha) *dp = z;
                }
        }
    }
}

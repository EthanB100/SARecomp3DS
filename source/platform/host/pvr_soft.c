/* Simple software rasteriser for captured PowerVR2 frames (host runner).
 *
 * Draws a PvrFrame into a W x H ARGB accumulation buffer (W, H from
 * GLOB_TILE_CLIP) with a float 1/w depth buffer, then packs the result into
 * VRAM at FB_W_SOF1 using FB_W_CTRL / FB_W_LINESTRIDE, so the normal display
 * path (FB_R_SOF1) shows it. Opaque, punch-through and translucent lists,
 * perspective-correct texturing, the four texture/shading instructions,
 * offset colour, table and vertex fog and the full blend factor set are
 * supported; modifier volumes are not. Translucent triangles are drawn in
 * ta.c's per-triangle order; SA_PVR_PIXSORT=1 sorts them per pixel instead,
 * as the PVR does (a reference picture, see frags_resolve). */
#include "core/video/ta.h"
#include "core/video/pvr_s3d.h"
#include "core/video/pvr_s3d_cut.h"
#include "core/hw/mem.h"
#include "host_env.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define MAX_W 2048
#define MAX_H 512

static u32 g_col[MAX_W * MAX_H];
static f32 g_depth[MAX_W * MAX_H];
static int g_w, g_h;
/* Stereo research (stereo_soft.c, SA_S3D_*): when set, every colour write also stores 1 + the polygon index of the
 * triangle that made it (the per-pixel translucent sort excepted). NULL (default): nothing is stored. */
u32 *g_pvr_soft_owner;
static u32 g_owner_val;
/* 640x480 picture that replaces the background plane of 640x480 renders
 * while set (hud_split.c: the 3DS bottom screen's picture and progress bar
 * under the HUD); NULL = the frame's own background. */
const u32 *g_pvr_soft_underlay;

/* ---- per-frame texture cache ---------------------------------------------- */

typedef struct Tex { u32 tcw, tsp_size, frame; int w, h, ok; u32 *px; } Tex;
#define TEX_N 512
static Tex g_tex[TEX_N];
static int g_ntex;
static u32 g_cur_frame;

/* SA_TEXSTATS=1: the 3DS texture cache replayed (texstats.c) */
void texstats_render(const PvrFrame *f);
extern int g_texstats;

static const Tex *get_tex(const PvrFrame *f, u32 tcw, u32 tsp) {
    u32 sz = tsp & 0x3F;
    for (int i = 0; i < g_ntex; i++)
        if (g_tex[i].tcw == tcw && g_tex[i].tsp_size == sz) return &g_tex[i];
    if (g_ntex >= TEX_N) return NULL;
    Tex *t = &g_tex[g_ntex++];
    t->tcw = tcw;
    t->tsp_size = sz;
    t->w = pvr_tex_w(tsp);
    t->h = pvr_tex_h(tsp);
    if ((tcw >> 31) & 1) t->h = t->w;
    t->px = (u32 *)malloc((size_t)t->w * t->h * 4);
    t->ok = t->px && pvr_tex_decode(f, tcw, tsp, t->px);
    if (t->ok && env_on("SA_TEX_DUMP")) { /* build/host/tex_<tcw>_<tsp>.ppm */
        char name[96];
        snprintf(name, sizeof(name), "build/host/tex_%08X_%02X.ppm", tcw, sz);
        FILE *fp = fopen(name, "wb");
        if (fp) {
            fprintf(fp, "P6 %d %d 255 ", t->w, t->h);
            for (int i = 0; i < t->w * t->h; i++) {
                u8 rgb[3] = {(u8)(t->px[i] >> 16), (u8)(t->px[i] >> 8), (u8)t->px[i]};
                fwrite(rgb, 1, 3, fp);
            }
            fclose(fp);
        }
    }
    return t;
}

static void tex_cache_reset(void) {
    for (int i = 0; i < g_ntex; i++) free(g_tex[i].px);
    g_ntex = 0;
}

static inline int wrap_coord(int c, int n, int clamp, int flip) {
    if (clamp) return c < 0 ? 0 : c >= n ? n - 1 : c;
    if (flip) {
        int p = c & (2 * n - 1);
        return p >= n ? 2 * n - 1 - p : p;
    }
    return c & (n - 1);
}

static inline u32 lerp_argb(u32 a, u32 b, u32 t /*0..256*/) {
    u32 rb = (((a & 0x00FF00FFu) * (256 - t) + (b & 0x00FF00FFu) * t) >> 8) & 0x00FF00FFu;
    u32 ag = ((((a >> 8) & 0x00FF00FFu) * (256 - t) + ((b >> 8) & 0x00FF00FFu) * t)) & 0xFF00FF00u;
    return rb | ag;
}

static u32 sample(const Tex *t, u32 tsp, f32 u, f32 v) {
    int cu = (tsp >> 16) & 1, cv = (tsp >> 15) & 1, fu = (tsp >> 18) & 1, fv = (tsp >> 17) & 1;
    if ((tsp >> 13) & 3) { /* bilinear */
        f32 fx = u * (f32)t->w - 0.5f, fy = v * (f32)t->h - 0.5f;
        f32 flx = floorf(fx), fly = floorf(fy);
        int x0 = (int)flx, y0 = (int)fly;
        u32 tx = (u32)((fx - flx) * 256.0f), ty = (u32)((fy - fly) * 256.0f);
        int xa = wrap_coord(x0, t->w, cu, fu), xb = wrap_coord(x0 + 1, t->w, cu, fu);
        int ya = wrap_coord(y0, t->h, cv, fv), yb = wrap_coord(y0 + 1, t->h, cv, fv);
        u32 top = lerp_argb(t->px[ya * t->w + xa], t->px[ya * t->w + xb], tx);
        u32 bot = lerp_argb(t->px[yb * t->w + xa], t->px[yb * t->w + xb], tx);
        return lerp_argb(top, bot, ty);
    }
    int x = wrap_coord((int)floorf(u * (f32)t->w), t->w, cu, fu);
    int y = wrap_coord((int)floorf(v * (f32)t->h), t->h, cv, fv);
    return t->px[y * t->w + x];
}

/* ---- pixel pipeline ------------------------------------------------------------ */

static inline u32 blend_factor(int f, u32 src, u32 dst, int is_src, int ch) {
    /* returns 0..256 for channel ch (0=b,1=g,2=r,3=a) */
    u32 other = is_src ? dst : src;
    u32 v;
    switch (f) {
    case 0: return 0;
    case 1: return 256;
    case 2: v = (other >> (ch * 8)) & 0xFF; break;
    case 3: v = 255 - ((other >> (ch * 8)) & 0xFF); break;
    case 4: v = src >> 24; break;
    case 5: v = 255 - (src >> 24); break;
    case 6: v = dst >> 24; break;
    default: v = 255 - (dst >> 24); break;
    }
    return v + (v >> 7);
}

static inline u32 blend(u32 tsp, u32 src, u32 dst) {
    int sf = (tsp >> 29) & 7, df = (tsp >> 26) & 7;
    if (sf == 1 && df == 0) return src;
    u32 out = 0;
    for (int ch = 0; ch < 4; ch++) {
        u32 s = (src >> (ch * 8)) & 0xFF, d = (dst >> (ch * 8)) & 0xFF;
        u32 v = (s * blend_factor(sf, src, dst, 1, ch) + d * blend_factor(df, src, dst, 0, ch)) >> 8;
        if (v > 255) v = 255;
        out |= v << (ch * 8);
    }
    return out;
}

static inline u32 mul8(u32 a, u32 b) { return (a * b + 255) >> 8; }

static inline u32 shade(u32 isp, u32 tsp, u32 base, u32 ofs, const u32 *texel) {
    if (!((tsp >> 20) & 1)) base |= 0xFF000000u; /* Use Alpha off */
    u32 r, g, b, a;
    if (!texel) {
        a = base >> 24; r = (base >> 16) & 0xFF; g = (base >> 8) & 0xFF; b = base & 0xFF;
    } else {
        u32 t = *texel;
        if ((tsp >> 19) & 1) t |= 0xFF000000u; /* Ignore Tex Alpha */
        u32 ta = t >> 24, tr = (t >> 16) & 0xFF, tg = (t >> 8) & 0xFF, tb = t & 0xFF;
        u32 ba = base >> 24, br = (base >> 16) & 0xFF, bg = (base >> 8) & 0xFF, bb = base & 0xFF;
        switch ((tsp >> 6) & 3) {
        case 0: r = tr; g = tg; b = tb; a = ta; break;
        case 1: r = mul8(tr, br); g = mul8(tg, bg); b = mul8(tb, bb); a = ta; break;
        case 2:
            r = (tr * ta + br * (255 - ta)) / 255;
            g = (tg * ta + bg * (255 - ta)) / 255;
            b = (tb * ta + bb * (255 - ta)) / 255;
            a = ba;
            break;
        default: r = mul8(tr, br); g = mul8(tg, bg); b = mul8(tb, bb); a = mul8(ta, ba); break;
        }
        if ((isp >> 24) & 1) {
            r += (ofs >> 16) & 0xFF; g += (ofs >> 8) & 0xFF; b += ofs & 0xFF;
            if (r > 255) r = 255;
            if (g > 255) g = 255;
            if (b > 255) b = 255;
        }
    }
    return (a << 24) | (r << 16) | (g << 8) | b;
}

static inline int depth_pass(int mode, f32 z, f32 old) {
    switch (mode) {
    case 0: return 0;
    case 1: return z < old;
    case 2: return z == old;
    case 3: return z <= old;
    case 4: return z > old;
    case 5: return z != old;
    case 6: return z >= old;
    default: return 1;
    }
}

/* ---- per-pixel translucent sort (SA_PVR_PIXSORT=1) ------------------------------
 *
 * The PVR's auto-sort mode sorts translucent fragments per pixel; the normal
 * path (and the 3DS) draws whole triangles in the order of ta.c's per-triangle
 * depth. With SA_PVR_PIXSORT=1 an auto-sort frame instead collects every
 * translucent fragment that passes the depth test (pixel, 1/w, shaded and
 * fogged colour, blend word) and blends each pixel's fragments far to near,
 * equal depths in capture order: the Dreamcast rule, as a reference picture
 * for the per-triangle order. */
typedef struct Frag { u32 idx, seq; f32 z; u32 col, tsp; } Frag;
static Frag *g_frags;
static size_t g_nfrags, g_cap_frags;
static int g_pixsort_frame; /* this frame collects translucent fragments */
/* SA_PVR_PIXSORT=1, read at the first render (-1: not yet); tools/research/tsort_acc.c sets it per render. */
int g_pvr_soft_pixsort = -1;
static u32 g_frag_seq;      /* capture index of the triangle being drawn */

static void frag_add(u32 idx, f32 z, u32 col, u32 tsp) {
    if (g_nfrags == g_cap_frags) {
        size_t n = g_cap_frags ? g_cap_frags * 2 : 1u << 20;
        Frag *nf = (Frag *)realloc(g_frags, n * sizeof(Frag));
        if (!nf) return;
        g_frags = nf;
        g_cap_frags = n;
    }
    Frag *o = &g_frags[g_nfrags++];
    o->idx = idx;
    o->seq = g_frag_seq;
    o->z = z;
    o->col = col;
    o->tsp = tsp;
}

static int cmp_frag(const void *pa, const void *pb) {
    const Frag *a = (const Frag *)pa, *b = (const Frag *)pb;
    if (a->idx != b->idx) return a->idx < b->idx ? -1 : 1;
    if (a->z < b->z) return -1; /* far (small 1/w) first */
    if (a->z > b->z) return 1;
    return a->seq < b->seq ? -1 : a->seq > b->seq;
}

static void frags_resolve(void) {
    qsort(g_frags, g_nfrags, sizeof(Frag), cmp_frag);
    for (size_t i = 0; i < g_nfrags; i++) {
        const Frag *fr = &g_frags[i];
        g_col[fr->idx] = blend(fr->tsp, fr->col, g_col[fr->idx]);
    }
    g_nfrags = 0;
}

/* ---- triangle setup ------------------------------------------------------------ */

static void draw_tri(const PvrFrame *f, const PvrPoly *pp, const PvrVert *v, int cx0, int cy0, int cx1, int cy1) {
    f32 x0 = v[0].x, y0 = v[0].y, x1 = v[1].x, y1 = v[1].y, x2 = v[2].x, y2 = v[2].y;
    f32 area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
    if (area == 0.0f || !isfinite(area)) return;

    if (pp->user_clip == 2) {
        if (pp->clip[0] > cx0) cx0 = pp->clip[0];
        if (pp->clip[1] > cy0) cy0 = pp->clip[1];
        if (pp->clip[2] < cx1) cx1 = pp->clip[2];
        if (pp->clip[3] < cy1) cy1 = pp->clip[3];
    }
    f32 minx = fminf(x0, fminf(x1, x2)), maxx = fmaxf(x0, fmaxf(x1, x2));
    f32 miny = fminf(y0, fminf(y1, y2)), maxy = fmaxf(y0, fmaxf(y1, y2));
    int bx0 = (int)floorf(minx), bx1 = (int)ceilf(maxx), by0 = (int)floorf(miny), by1 = (int)ceilf(maxy);
    if (bx0 < cx0) bx0 = cx0;
    if (by0 < cy0) by0 = cy0;
    if (bx1 > cx1) bx1 = cx1;
    if (by1 > cy1) by1 = cy1;
    if (bx0 >= bx1 || by0 >= by1) return;

    u32 isp = pp->isp, tsp = pp->tsp;
    int textured = (isp >> 25) & 1;
    const Tex *tex = textured ? get_tex(f, pp->tcw, tsp) : NULL;
    if (tex && !tex->ok) tex = NULL;
    int list = pp->list;
    int zmode = (isp >> 29) & 7;
    int zwrite = !((isp >> 26) & 1);
    if (list == PVR_LIST_TRANS) { zmode = 6; zwrite = 0; }
    u32 pt_ref = PVR_REG(f, 0x005F811Cu) & 0xFF;
    int fogmode = (tsp >> 22) & 3;
    u32 fogcol = fogmode == 1 ? PVR_REG(f, 0x005F80B4u) : PVR_REG(f, 0x005F80B0u);

    f32 inv = 1.0f / area;
    f32 z0 = v[0].z, z1 = v[1].z, z2 = v[2].z;
    /* Per-vertex attributes pre-multiplied by 1/w for perspective correction. */
    f32 at[3][10];
    for (int k = 0; k < 3; k++) {
        f32 z = v[k].z;
        u32 c = v[k].col, o = v[k].ofs;
        at[k][0] = v[k].u * z; at[k][1] = v[k].v * z;
        for (int ch = 0; ch < 4; ch++) at[k][2 + ch] = (f32)((c >> (ch * 8)) & 0xFF) * z;
        for (int ch = 0; ch < 4; ch++) at[k][6 + ch] = (f32)((o >> (ch * 8)) & 0xFF) * z;
    }
    int flat_ofs = !((isp >> 24) & 1) && fogmode != 1; /* vertex fog needs the offset alpha */

    for (int y = by0; y < by1; y++) {
        f32 py = (f32)y + 0.5f;
        for (int x = bx0; x < bx1; x++) {
            f32 px = (f32)x + 0.5f;
            f32 w0 = ((x1 - px) * (y2 - py) - (x2 - px) * (y1 - py)) * inv;
            f32 w1 = ((x2 - px) * (y0 - py) - (x0 - px) * (y2 - py)) * inv;
            f32 w2 = 1.0f - w0 - w1;
            if (w0 < 0.0f || w1 < 0.0f || w2 < 0.0f) continue;
            f32 z = w0 * z0 + w1 * z1 + w2 * z2;
            int idx = y * g_w + x;
            if (!depth_pass(zmode, z, g_depth[idx])) continue;
            f32 rz = z != 0.0f ? 1.0f / z : 0.0f;
            f32 a[10];
            int na = flat_ofs ? 6 : 10;
            for (int k = 0; k < na; k++) a[k] = (w0 * at[0][k] + w1 * at[1][k] + w2 * at[2][k]) * rz;
            u32 base = 0, ofs = 0;
            for (int ch = 0; ch < 4; ch++) {
                f32 cv = a[2 + ch];
                u32 c = cv <= 0.0f ? 0 : cv >= 255.0f ? 255 : (u32)(cv + 0.5f);
                base |= c << (ch * 8);
            }
            if (!flat_ofs)
                for (int ch = 0; ch < 4; ch++) {
                    f32 cv = a[6 + ch];
                    u32 c = cv <= 0.0f ? 0 : cv >= 255.0f ? 255 : (u32)(cv + 0.5f);
                    ofs |= c << (ch * 8);
                }
            u32 texel = 0;
            if (tex) texel = sample(tex, tsp, a[0], a[1]);
            u32 c = shade(isp, tsp, base, ofs, tex ? &texel : NULL);
            if (fogmode != 2) {
                u32 fa;
                if (fogmode == 1) fa = ofs >> 24;
                else fa = (u32)(pvr_fog_table(f, z) * 255.0f + 0.5f);
                if (fogmode == 3) c = (c & 0xFF000000u) | (fogcol & 0x00FFFFFFu); /* table mode 2 */
                else if (fa) c = (c & 0xFF000000u) | (lerp_argb(c, fogcol, fa + (fa >> 7)) & 0x00FFFFFFu);
            }
            if (list == PVR_LIST_PUNCH) {
                if ((c >> 24) < pt_ref) continue;
                c |= 0xFF000000u;
            } else if (list == PVR_LIST_TRANS) {
                if (g_pixsort_frame) { frag_add((u32)idx, z, c, tsp); continue; }
                c = blend(tsp, c, g_col[idx]);
            }
            g_col[idx] = c;
            if (g_pvr_soft_owner) g_pvr_soft_owner[idx] = g_owner_val;
            if (zwrite) g_depth[idx] = z;
        }
    }
}

/* ---- frame ------------------------------------------------------------------------ */

static void write_out(const PvrFrame *f) {
    u32 ctrl = PVR_REG(f, 0x005F8048u);
    u32 stride = (PVR_REG(f, 0x005F804Cu) & 0x1FF) * 8;
    u32 sof = PVR_REG(f, 0x005F8060u) & 0x00FFFFFCu;
    u32 xclip = PVR_REG(f, 0x005F8068u), yclip = PVR_REG(f, 0x005F806Cu);
    u32 scaler = PVR_REG(f, 0x005F80F4u);
    int xmin = (int)(xclip & 0x7FF), xmax = (int)((xclip >> 16) & 0x7FF);
    int ymin = (int)(yclip & 0x3FF), ymax = (int)((yclip >> 16) & 0x3FF);
    int hscale = (scaler >> 16) & 1;
    u32 vscale = scaler & 0xFFFF;
    int vhalf = vscale == 0x800;
    int out_w = hscale ? g_w / 2 : g_w;
    int out_h = vhalf ? g_h / 2 : g_h;
    if (xmax >= out_w) xmax = out_w - 1;
    if (ymax >= out_h) ymax = out_h - 1;
    int mode = (int)(ctrl & 7);
    u32 kval = (ctrl >> 16) & 0xFF, athr = (ctrl >> 24) & 0xFF;
    static const int bpp_tab[8] = {2, 2, 2, 2, 3, 4, 4, 4};
    int bpp = bpp_tab[mode];
    if (!stride) stride = (u32)(out_w * bpp);
    for (int y = ymin; y <= ymax; y++) {
        for (int x = xmin; x <= xmax; x++) {
            u32 c;
            int sx = hscale ? x * 2 : x, sy = vhalf ? y * 2 : y;
            c = g_col[sy * g_w + sx];
            if (hscale) c = lerp_argb(c, g_col[sy * g_w + sx + 1], 128);
            if (vhalf) {
                u32 c2 = g_col[(sy + 1) * g_w + sx];
                if (hscale) c2 = lerp_argb(c2, g_col[(sy + 1) * g_w + sx + 1], 128);
                c = lerp_argb(c, c2, 128);
            }
            u32 a = c >> 24, r = (c >> 16) & 0xFF, g = (c >> 8) & 0xFF, b = c & 0xFF;
            u32 addr = sof + (u32)y * stride + (u32)x * (u32)bpp;
            u32 px;
            switch (mode) {
            case 0: px = ((kval & 0x80) << 8) | (r >> 3) << 10 | (g >> 3) << 5 | (b >> 3); break;
            case 1: px = (r >> 3) << 11 | (g >> 2) << 5 | (b >> 3); break;
            case 2: px = (a >> 4) << 12 | (r >> 4) << 8 | (g >> 4) << 4 | (b >> 4); break;
            case 3: px = (a >= athr ? 0x8000u : 0) | (r >> 3) << 10 | (g >> 3) << 5 | (b >> 3); break;
            case 4:
                g_vram[vram_map32(addr) & (VRAM_SIZE - 1)] = (u8)b;
                g_vram[vram_map32(addr + 1) & (VRAM_SIZE - 1)] = (u8)g;
                g_vram[vram_map32(addr + 2) & (VRAM_SIZE - 1)] = (u8)r;
                continue;
            case 5: px = (kval << 24) | (r << 16) | (g << 8) | b; break;
            default: px = c; break;
            }
            u32 o = vram_map32(addr & 0x7FFFFFu) & (VRAM_SIZE - 1);
            memcpy(g_vram + o, &px, (size_t)bpp);
        }
    }
}

static u32 bg_color(const PvrFrame *f, f32 px, f32 py) {
    const PvrVert *v = f->bg;
    if (v[0].col == v[1].col && v[1].col == v[2].col) return v[0].col;
    f32 area = (v[1].x - v[0].x) * (v[2].y - v[0].y) - (v[2].x - v[0].x) * (v[1].y - v[0].y);
    if (area == 0.0f) return v[0].col;
    f32 w0 = ((v[1].x - px) * (v[2].y - py) - (v[2].x - px) * (v[1].y - py)) / area;
    f32 w1 = ((v[2].x - px) * (v[0].y - py) - (v[0].x - px) * (v[2].y - py)) / area;
    f32 w2 = 1.0f - w0 - w1;
    u32 out = 0;
    for (int ch = 0; ch < 4; ch++) {
        f32 c = w0 * ((v[0].col >> (ch * 8)) & 0xFF) + w1 * ((v[1].col >> (ch * 8)) & 0xFF) +
                w2 * ((v[2].col >> (ch * 8)) & 0xFF);
        u32 ci = c <= 0 ? 0 : c >= 255 ? 255 : (u32)c;
        out |= ci << (ch * 8);
    }
    return out;
}

int g_pvr_soft_debug;

/* SA_PVR_PICK=x,y (debugging): print every drawn triangle that covers pixel
 * (x, y), in draw order, with its polygon words and vertices. */
static void pick_print(const PvrFrame *f, const char *spec) {
    float px, py;
    if (sscanf(spec, "%f,%f", &px, &py) != 2) return;
    px += 0.5f;
    py += 0.5f;
    u32 n = f->n_opaque + f->n_punch + f->n_trans;
    printf("pick: frame %u at %.0f,%.0f (op %u pt %u tr %u)\n", f->frame_id, px - 0.5f, py - 0.5f, f->n_opaque, f->n_punch,
           f->n_trans);
    for (u32 i = 0; i < n; i++) {
        u32 t = f->order[i];
        const PvrVert *v = &f->verts[t * 3];
        f32 area = (v[1].x - v[0].x) * (v[2].y - v[0].y) - (v[2].x - v[0].x) * (v[1].y - v[0].y);
        if (area == 0.0f || !isfinite(area)) continue;
        f32 w0 = ((v[1].x - px) * (v[2].y - py) - (v[2].x - px) * (v[1].y - py)) / area;
        f32 w1 = ((v[2].x - px) * (v[0].y - py) - (v[0].x - px) * (v[2].y - py)) / area;
        f32 w2 = 1.0f - w0 - w1;
        if (w0 < 0.0f || w1 < 0.0f || w2 < 0.0f) continue;
        u32 pi = f->tri_poly[t];
        const PvrPoly *p = &f->polys[pi];
        printf(" #%u tri %u poly %u list %u pcw %08X isp %08X tsp %08X tcw %08X z %.5g\n", i, t, pi, p->list, p->pcw,
               p->isp, p->tsp, p->tcw, w0 * v[0].z + w1 * v[1].z + w2 * v[2].z);
        for (int k = 0; k < 3; k++)
            printf("    (%.1f,%.1f,%.5g uv %.3f,%.3f c %08X o %08X)\n", v[k].x, v[k].y, v[k].z, v[k].u, v[k].v, v[k].col,
                   v[k].ofs);
    }
}

void pvr_soft_render(const PvrFrame *f) {
    u32 tc = PVR_REG(f, 0x005F813Cu); /* GLOB_TILE_CLIP */
    g_w = (int)((tc & 0x3F) + 1) * 32;
    g_h = (int)(((tc >> 16) & 0xF) + 1) * 32;
    if (g_w > MAX_W) g_w = MAX_W;
    if (g_h > MAX_H) g_h = MAX_H;
    g_cur_frame = f->frame_id;
    tex_cache_reset();
    texstats_render(f);
    static int only = -1; /* SA_TEXSTATS_ONLY=1: the cache replay without drawing (the pictures are not needed) */
    if (only < 0) only = g_texstats > 0 && env_on("SA_TEXSTATS_ONLY");
    if (only) return;

    f32 bgd = u2f(PVR_REG(f, 0x005F8088u));
    const u32 *ul = g_w == 640 && g_h == 480 ? g_pvr_soft_underlay : NULL;
    for (int y = 0; y < g_h; y++)
        for (int x = 0; x < g_w; x++) {
            g_col[y * g_w + x] = ul ? ul[y * 640 + x] | 0xFF000000u : f->has_bg ? bg_color(f, x + 0.5f, y + 0.5f) : 0xFF000000u;
            g_depth[y * g_w + x] = bgd;
        }
    if (g_pvr_soft_owner) memset(g_pvr_soft_owner, 0, (size_t)g_w * g_h * 4);

    if (getenv("SA_PVR_PICK")) pick_print(f, getenv("SA_PVR_PICK"));
    /* SA_PVR_SKIP_TSP=hex (debugging): leave out the polygons with this TSP word */
    u32 skip_tsp = getenv("SA_PVR_SKIP_TSP") ? (u32)strtoul(getenv("SA_PVR_SKIP_TSP"), NULL, 16) : 0;
    u32 n = f->n_opaque + f->n_punch + f->n_trans;
    if (g_pvr_soft_pixsort < 0) g_pvr_soft_pixsort = env_on("SA_PVR_PIXSORT");
    g_pixsort_frame = g_pvr_soft_pixsort && !(PVR_REG(f, 0x005F8098u) & 1); /* auto-sort mode (ISP_FEED_CFG bit 0 clear) */
    for (u32 i = 0; i < n; i++) {
        u32 t = f->order[i];
        if (skip_tsp && f->polys[f->tri_poly[t]].tsp == skip_tsp) continue;
        g_frag_seq = t;
        g_owner_val = f->tri_poly[t] + 1;
        draw_tri(f, &f->polys[f->tri_poly[t]], &f->verts[t * 3], 0, 0, g_w, g_h);
    }
    if (g_pixsort_frame) frags_resolve();
    write_out(f);

    if (g_pvr_soft_debug && f->frame_id % (u32)g_pvr_soft_debug == 0) {
        void pvr_soft_print_frame(const PvrFrame *f);
        if (env_on("SA_PVR_TRIS")) pvr_soft_print_frame(f);
        void pvr_soft_print_fog(const PvrFrame *f);
        if (env_on("SA_PVR_FOG")) pvr_soft_print_fog(f);
        printf("pvr: frame %u tris %u (op %u pt %u tr %u) area %dx%d sof1=%06X ctrl=%08X stride=%u scaler=%08X "
               "xclip=%08X yclip=%08X bg isp=%08X tsp=%08X col=%08X d=%g feed=%08X textures=%d\n",
               f->frame_id, f->ntris, f->n_opaque, f->n_punch, f->n_trans, g_w, g_h,
               PVR_REG(f, 0x005F8060u), PVR_REG(f, 0x005F8048u), PVR_REG(f, 0x005F804Cu), PVR_REG(f, 0x005F80F4u),
               PVR_REG(f, 0x005F8068u), PVR_REG(f, 0x005F806Cu), f->bg_poly.isp, f->bg_poly.tsp, f->bg[0].col, bgd,
               PVR_REG(f, 0x005F8098u), g_ntex);
    }
}

/* Write the last rendered accumulation buffer (before packing) as a PPM. */
void pvr_soft_dump(const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", g_w, g_h);
    for (int i = 0; i < g_w * g_h; i++) {
        u8 rgb[3] = {(u8)(g_col[i] >> 16), (u8)(g_col[i] >> 8), (u8)g_col[i]};
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

/* Print every triangle of a frame (debugging). */
void pvr_soft_print_frame(const PvrFrame *f) {
    u32 n = f->n_opaque + f->n_punch + f->n_trans;
    u32 last = 0xFFFFFFFFu;
    for (u32 i = 0; i < n; i++) {
        u32 t = f->order[i];
        u32 pi = f->tri_poly[t];
        const PvrPoly *p = &f->polys[pi];
        if (pi != last) {
            printf(" poly %u list %u pcw %08X isp %08X tsp %08X tcw %08X clip %u\n", pi, p->list, p->pcw, p->isp, p->tsp,
                   p->tcw, p->user_clip);
            last = pi;
        }
        const PvrVert *v = &f->verts[t * 3];
        printf("   tri %u:", t);
        for (int k = 0; k < 3; k++)
            printf(" (%.1f,%.1f,%.4g uv %.3f,%.3f c %08X o %08X)", v[k].x, v[k].y, v[k].z, v[k].u, v[k].v, v[k].col, v[k].ofs);
        printf("\n");
    }
}

void pvr_soft_print_fog(const PvrFrame *f) {
    printf("fog: density %08X col_ram %08X col_vert %08X clamp %08X/%08X\n", PVR_REG(f, 0x005F80B8u),
           PVR_REG(f, 0x005F80B0u), PVR_REG(f, 0x005F80B4u), PVR_REG(f, 0x005F80BCu), PVR_REG(f, 0x005F80C0u));
    for (int i = 0; i < 128; i++) printf("%04X%c", PVR_REG(f, 0x005F8200u + i * 4) & 0xFFFF, (i % 16) == 15 ? '\n' : ' ');
}

/* ---- stereo pictures (stereo_soft.c, SA_S3D_*; research and the 3DS's 3D reference, never called otherwise) ----
 *
 * pvr_soft_draw_eye draws the frame of the last pvr_soft_render again into the accumulation buffer, every vertex
 * moved horizontally by what the 3DS vertex shader adds for its polygon's class (core/video/pvr_s3d.h): the class
 * cls[poly] (polygons at or past ncls: WORLD) picks the eye's vector vec[class], the shift is pvr_s3d_eval(vec, z)
 * in ndc, -200 * px_scale frame pixels per unit (px_scale = the frame's width / the picture's width on the 400-pixel
 * screen: 1.6 stretched). A menu layer's vector also widens it about the picture's middle first (its fourth number,
 * core/video/pvr_s3d_menu.h). If vz > 0, WORLD vertices with z >= vz do not move (the per-vertex test of the research).
 * The background plane is not moved. VRAM is not touched; pvr_soft_save / pvr_soft_restore keep the normal picture
 * and its depth around it. */
void pvr_soft_draw_eye_cut(const PvrFrame *f, const f32 (*vec)[4], const u8 *cls, u32 ncls, f32 px_scale, f32 vz,
                           const PvrS3dCutParams *cp, PvrS3dCut *ctx);
void pvr_soft_draw_eye(const PvrFrame *f, const f32 (*vec)[4], const u8 *cls, u32 ncls, f32 px_scale, f32 vz) {
    pvr_soft_draw_eye_cut(f, vec, cls, ncls, px_scale, vz, NULL, NULL);
}

/* The same with the cut at the pop-out limit (core/video/pvr_s3d_cut.h): when cp is not NULL and on, every
 * WORLD triangle the cutter selects is drawn as its pieces, in its own place in the draw order (the host draws
 * opaque pieces in place too: the 3DS may put them after their batch, which differs only where two triangles of
 * one batch tie in depth), each piece's vertices moved like any vertex. ctx: the cutter's buffers (the caller's);
 * pvr_s3d_cut_begin, the counting pass and pvr_s3d_cut_plan_end run here, so its counts after the call are this
 * eye's (both eyes cut alike). With cp NULL
 * the picture is the basic one, bit for bit. */
void pvr_soft_draw_eye_cut(const PvrFrame *f, const f32 (*vec)[4], const u8 *cls, u32 ncls, f32 px_scale, f32 vz,
                           const PvrS3dCutParams *cp, PvrS3dCut *ctx) {
    f32 bgd = u2f(PVR_REG(f, 0x005F8088u));
    const u32 *ul = g_w == 640 && g_h == 480 ? g_pvr_soft_underlay : NULL;
    for (int y = 0; y < g_h; y++)
        for (int x = 0; x < g_w; x++) {
            g_col[y * g_w + x] = ul ? ul[y * 640 + x] | 0xFF000000u : f->has_bg ? bg_color(f, x + 0.5f, y + 0.5f) : 0xFF000000u;
            g_depth[y * g_w + x] = bgd;
        }
    u32 skip_tsp = getenv("SA_PVR_SKIP_TSP") ? (u32)strtoul(getenv("SA_PVR_SKIP_TSP"), NULL, 16) : 0;
    u32 n = f->n_opaque + f->n_punch + f->n_trans;
    u32 *owner = g_pvr_soft_owner;
    g_pvr_soft_owner = NULL;
    int cutting = cp && ctx && cp->on;
    u32 batch = 0, lw[4] = {0, 0, 0, 0};
    int lc = -1;
    if (cutting) { /* the counting pass: the same triangles, batches and places as the drawing loop below */
        pvr_s3d_cut_begin(ctx, cp);
        for (u32 i = 0; i < n && !(vz > 0.0f); i++) {
            u32 t = f->order[i], pi = f->tri_poly[t];
            if (skip_tsp && f->polys[pi].tsp == skip_tsp) continue;
            int c = pi < ncls ? cls[pi] : PVR_S3D_WORLD;
            if (c >= PVR_S3D_NCLASS) c = PVR_S3D_WORLD;
            const PvrPoly *pp = &f->polys[pi];
            if (pp->isp != lw[0] || pp->tsp != lw[1] || pp->tcw != lw[2] || pp->list != lw[3] || c != lc)
                batch++, lw[0] = pp->isp, lw[1] = pp->tsp, lw[2] = pp->tcw, lw[3] = pp->list, lc = c;
            if (c != PVR_S3D_WORLD) continue;
            PvrS3dCutWhere wh = {batch, i, pvr_s3d_cut_inplace(pp->list, pp->isp, 0)};
            pvr_s3d_cut_plan(ctx, &f->verts[t * 3], &wh);
        }
        pvr_s3d_cut_plan_end(ctx);
        batch = 0, lw[0] = lw[1] = lw[2] = lw[3] = 0, lc = -1;
    }
    for (u32 i = 0; i < n; i++) {
        u32 t = f->order[i], pi = f->tri_poly[t];
        if (skip_tsp && f->polys[pi].tsp == skip_tsp) continue;
        PvrVert v[3];
        int c = pi < ncls ? cls[pi] : PVR_S3D_WORLD;
        if (c >= PVR_S3D_NCLASS) c = PVR_S3D_WORLD;
        g_frag_seq = t;
        if (cutting) {
            const PvrPoly *pp = &f->polys[pi];
            if (pp->isp != lw[0] || pp->tsp != lw[1] || pp->tcw != lw[2] || pp->list != lw[3] || c != lc)
                batch++, lw[0] = pp->isp, lw[1] = pp->tsp, lw[2] = pp->tcw, lw[3] = pp->list, lc = c;
            int m = c == PVR_S3D_WORLD && !(vz > 0.0f) ? pvr_s3d_cut_mask(&ctx->p, &f->verts[t * 3]) : 0;
            PvrS3dCutOut co;
            PvrS3dCutWhere wh = {batch, i, pvr_s3d_cut_inplace(pp->list, pp->isp, 0)};
            int np = m ? pvr_s3d_cut_tri(ctx, &f->verts[t * 3], m, &wh, &co) : 0;
            for (int k = 0; k < np; k++) {
                for (int j = 0; j < 3; j++) {
                    v[j] = ctx->v[co.vfirst + ctx->idx[co.ifirst + k * 3 + j]];
                    v[j].x += -200.0f * px_scale * pvr_s3d_eval(vec[c], v[j].z);
                }
                draw_tri(f, pp, v, 0, 0, g_w, g_h);
            }
            if (np) continue;
        }
        const f32 wide = vec[c][3] != 0.0f ? pvr_s3d_wide(vec[c], (f32)g_w / px_scale) : 0.0f;
        for (int k = 0; k < 3; k++) {
            v[k] = f->verts[t * 3 + k];
            if (wide != 0.0f) v[k].x = 0.5f * (f32)g_w + (v[k].x - 0.5f * (f32)g_w) * wide;
            if (c == PVR_S3D_WORLD && vz > 0.0f && v[k].z >= vz) continue;
            v[k].x += -200.0f * px_scale * pvr_s3d_eval(vec[c], v[k].z);
        }
        draw_tri(f, &f->polys[pi], v, 0, 0, g_w, g_h);
    }
    if (g_pixsort_frame) frags_resolve();
    g_pvr_soft_owner = owner;
}

static u32 *g_save_col;
static f32 *g_save_depth;
void pvr_soft_save(void) {
    size_t n = (size_t)g_w * g_h;
    if (!g_save_col) { g_save_col = (u32 *)malloc(sizeof g_col); g_save_depth = (f32 *)malloc(sizeof g_depth); }
    if (!g_save_col || !g_save_depth) return;
    memcpy(g_save_col, g_col, n * 4);
    memcpy(g_save_depth, g_depth, n * 4);
}
void pvr_soft_restore(void) {
    size_t n = (size_t)g_w * g_h;
    if (!g_save_col || !g_save_depth) return;
    memcpy(g_col, g_save_col, n * 4);
    memcpy(g_depth, g_save_depth, n * 4);
}
const f32 *pvr_soft_depth(void) { return g_depth; }

/* The last render's accumulation buffer (ARGB, g_w x g_h), for host-side composites (hud_split.c). */
const u32 *pvr_soft_pixels(int *w, int *h) {
    *w = g_w;
    *h = g_h;
    return g_col;
}

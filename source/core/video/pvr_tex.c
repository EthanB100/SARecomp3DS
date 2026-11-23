/* PowerVR2 texture decoder: twiddled / linear / VQ, ARGB1555, RGB565,
 * ARGB4444, YUV422 and 4/8-bit palette textures, read from VRAM in its
 * 64-bit storage order (texture addresses are 64-bit-area offsets). */
#include "core/video/ta.h"
#include "core/hw/mem.h"

enum { FMT_1555 = 0, FMT_565 = 1, FMT_4444 = 2, FMT_YUV = 3, FMT_BUMP = 4, FMT_PAL4 = 5, FMT_PAL8 = 6 };

/* Offsets of the mip level of size 2^k from the texture's base address, indexed by k: in texels (k_mip_other, times
 * the texel size; the levels go from 1x1 up to the top one) or in VQ index bytes after the 2 KB codebook (k_mip_vq).
 * The values are the PVR's mip storage layout: in texels, 3 texels of pad, then level k takes 4^k; in VQ index bytes,
 * the 1x1 level takes one byte, then level k >= 1 takes 4^(k-1) (one index per 2x2 block). Flycast tabulates the same
 * values as OtherMipPoint / VQMipPoint
 * (core/rend/TexCache.cpp, GPL-2.0-or-later; see THIRD_PARTY_NOTICES.md). A mip-mapped texture is square:
 * the top level has the TSP's U size; level L (0 = top) is the one of size 2^(k - L). */
static const u32 k_mip_other[11] = {0x3, 0x4, 0x8, 0x18, 0x58, 0x158, 0x558, 0x1558, 0x5558, 0x15558, 0x55558};
static const u32 k_mip_vq[11] = {0x0, 0x1, 0x2, 0x6, 0x16, 0x56, 0x156, 0x556, 0x1556, 0x5556, 0x15556};

static u32 g_tw[1024];
static int g_tw_init;

static void tw_init(void) {
    for (u32 i = 0; i < 1024; i++) {
        u32 v = 0;
        for (int b = 0; b < 10; b++) v |= ((i >> b) & 1u) << (2 * b);
        g_tw[i] = v;
    }
    g_tw_init = 1;
}

/* Twiddled texel index: y in bit 0, x in bit 1, square blocks of min(w,h). */
static inline u32 twiddle(u32 x, u32 y, u32 w, u32 h) {
    u32 m = w < h ? w : h;
    u32 sh = (u32)__builtin_ctz(m); /* m is a power of two (4 << n): x / m == x >> sh, and * m * m == << (2 * sh) */
    u32 sq = ((g_tw[x & (m - 1)] << 1) | g_tw[y & (m - 1)]);
    return sq + (((x >> sh) + (y >> sh)) << (2 * sh));
}

static inline u32 vram16(u32 off) { u16 v; memcpy(&v, g_vram + (off & (VRAM_SIZE - 1) & ~1u), 2); return v; }
static inline u32 vram8(u32 off) { return g_vram[off & (VRAM_SIZE - 1)]; }

static inline u32 c1555(u32 p) {
    u32 r = (p >> 10) & 31, g = (p >> 5) & 31, b = p & 31;
    return ((p & 0x8000) ? 0xFF000000u : 0) | ((r << 3 | r >> 2) << 16) | ((g << 3 | g >> 2) << 8) | (b << 3 | b >> 2);
}
static inline u32 c565(u32 p) {
    u32 r = (p >> 11) & 31, g = (p >> 5) & 63, b = p & 31;
    return 0xFF000000u | ((r << 3 | r >> 2) << 16) | ((g << 2 | g >> 4) << 8) | (b << 3 | b >> 2);
}
static inline u32 c4444(u32 p) {
    return (((p >> 12) & 15) * 0x11u << 24) | (((p >> 8) & 15) * 0x11u << 16) | (((p >> 4) & 15) * 0x11u << 8) |
           ((p & 15) * 0x11u);
}
static inline u32 c16(int fmt, u32 p) {
    switch (fmt) {
    case FMT_1555: return c1555(p);
    case FMT_565: return c565(p);
    case FMT_4444: return c4444(p);
    case FMT_BUMP: return 0xFF808080u;
    default: return c565(p);
    }
}
static inline u32 clamp8(int v) { return v < 0 ? 0 : v > 255 ? 255 : (u32)v; }
static u32 yuv(int y, int u, int v) {
    u -= 128; v -= 128;
    int r = y + (v * 11) / 8, g = y - (u * 11 + v * 23) / 32, b = y + (u * 110) / 64;
    return 0xFF000000u | (clamp8(r) << 16) | (clamp8(g) << 8) | clamp8(b);
}

static u32 pal_entry(const PvrFrame *f, u32 idx) {
    u32 p = PVR_REG(f, 0x005F9000u + (idx & 1023) * 4);
    switch (PVR_REG(f, 0x005F8108u) & 3) { /* PAL_RAM_CTRL */
    case 0: return c1555(p & 0xFFFF);
    case 1: return c565(p & 0xFFFF);
    case 2: return c4444(p & 0xFFFF);
    default: return p;
    }
}

typedef struct TexInfo {
    u32 addr, w, h, fmt, vq, twiddled, stride, data_bytes, pal_base;
    u32 start; /* the first byte the texture reads: the codebook of a VQ texture, the smallest level of a mip-mapped
                * one (both sit at the base address, before the top level), else addr */
} TexInfo;

/* The texture's layout; for mip level `level` of a mip-mapped texture (0 = the top level; a level past the
 * smallest, 1x1, gives the 1x1 one) addr, w, h, stride and data_bytes describe that level. start is the same for
 * every level. */
static void tex_info_lv(const PvrFrame *f, u32 tcw, u32 tsp, u32 level, TexInfo *ti) {
    if (!g_tw_init) tw_init();
    ti->w = (u32)pvr_tex_w(tsp);
    ti->h = (u32)pvr_tex_h(tsp);
    ti->fmt = (tcw >> 27) & 7;
    ti->vq = (tcw >> 30) & 1;
    int mip = (tcw >> 31) & 1;
    ti->addr = (tcw & 0x1FFFFFu) << 3;
    ti->start = ti->addr;
    ti->pal_base = 0;
    if (ti->fmt == FMT_PAL4) ti->pal_base = ((tcw >> 21) & 0x3F) << 4;
    if (ti->fmt == FMT_PAL8) ti->pal_base = ((tcw >> 25) & 0x3) << 8;
    int pal = ti->fmt == FMT_PAL4 || ti->fmt == FMT_PAL8;
    ti->twiddled = pal || ti->vq || !((tcw >> 26) & 1);
    ti->stride = ti->w;
    if (!ti->twiddled && ((tcw >> 25) & 1)) {
        u32 s = (PVR_REG(f, 0x005F80E4u) & 31) * 32; /* TEXT_CONTROL */
        if (s) ti->stride = s;
    }
    if (mip) {
        ti->h = ti->w; /* mipmapped textures are square */
        u32 lv = 0;
        while ((1u << lv) < ti->w && lv < 10) lv++;
        lv = level < lv ? lv - level : 0;
        if (level) ti->w = ti->h = ti->stride = 1u << lv; /* a lower level (twiddled or VQ: the stride is its width) */
        if (ti->vq) ti->addr += k_mip_vq[lv];
        else if (ti->fmt == FMT_PAL4) ti->addr += k_mip_other[lv] / 2;
        else if (ti->fmt == FMT_PAL8) ti->addr += k_mip_other[lv];
        else ti->addr += k_mip_other[lv] * 2;
    }
    u32 texels = ti->stride * ti->h;
    if (ti->vq) ti->data_bytes = 2048 + texels / 4;
    else if (ti->fmt == FMT_PAL4) ti->data_bytes = texels / 2;
    else if (ti->fmt == FMT_PAL8) ti->data_bytes = texels;
    else ti->data_bytes = texels * 2;
}

static inline void tex_info(const PvrFrame *f, u32 tcw, u32 tsp, TexInfo *ti) { tex_info_lv(f, tcw, tsp, 0, ti); }

int pvr_tex_mip_levels(u32 tcw, u32 tsp) {
    if (!((tcw >> 31) & 1)) return 0;
    u32 fmt = (tcw >> 27) & 7;
    if (fmt == 7) return 0;
    if (fmt != FMT_PAL4 && fmt != FMT_PAL8 && !((tcw >> 30) & 1) && ((tcw >> 26) & 1)) return 0; /* scan order */
    return (int)((tsp >> 3) & 7); /* w = 8 << U size: levels of w/2 .. 8 */
}

/* pvr_tex_decode's loop for the 16-bit formats 1555, 565 and 4444, with fmt
 * a constant at each call so the conversion is fixed. */
static inline __attribute__((always_inline)) void decode16(const TexInfo *ti, u32 w, u32 h, u32 *out, int fmt) {
    for (u32 y = 0; y < h; y++)
        for (u32 x = 0; x < w; x++) {
            u32 i = ti->twiddled ? twiddle(x, y, w, h) : y * ti->stride + x;
            out[y * w + x] = c16(fmt, vram16(ti->addr + i * 2));
        }
}

int pvr_tex_decode(const PvrFrame *f, u32 tcw, u32 tsp, u32 *out) { return pvr_tex_decode_lv(f, tcw, tsp, 0, out); }

int pvr_tex_decode_lv(const PvrFrame *f, u32 tcw, u32 tsp, u32 level, u32 *out) {
    TexInfo ti;
    tex_info_lv(f, tcw, tsp, level, &ti);
    u32 w = ti.w, h = ti.h;
    int fmt = (int)ti.fmt;
    if (fmt == 7) return 0;
    if (ti.vq) {
        u32 cb = (tcw & 0x1FFFFFu) << 3; /* codebook sits at the base address */
        u32 idx_base = ti.addr + 2048;
        /* one code per 2x2 block (w and h are even); texel (x, y) of the
         * block is codebook entry word sub = (x & 1) << 1 | (y & 1) */
        for (u32 y = 0; y < h; y += 2)
            for (u32 x = 0; x < w; x += 2) {
                u32 code = vram8(idx_base + twiddle(x >> 1, y >> 1, w >> 1, h >> 1));
                u32 e = cb + code * 8;
                u32 *o = out + y * w + x;
                if (fmt == FMT_YUV) { o[0] = o[w] = o[1] = o[w + 1] = 0xFF808080u; continue; }
                o[0] = c16(fmt, vram16(e));         /* sub 0: x even, y even */
                o[w] = c16(fmt, vram16(e + 2));     /* sub 1: x even, y odd */
                o[1] = c16(fmt, vram16(e + 4));     /* sub 2: x odd, y even */
                o[w + 1] = c16(fmt, vram16(e + 6)); /* sub 3: x odd, y odd */
            }
        return 1;
    }
    if (fmt == FMT_1555) { decode16(&ti, w, h, out, FMT_1555); return 1; }
    if (fmt == FMT_565) { decode16(&ti, w, h, out, FMT_565); return 1; }
    if (fmt == FMT_4444) { decode16(&ti, w, h, out, FMT_4444); return 1; }
    /* the palette converted once: pal[k] = pal_entry(f, ti.pal_base + k) */
    static u32 pal[256];
    if (fmt == FMT_PAL4 || fmt == FMT_PAL8)
        for (u32 k = 0; k < (fmt == FMT_PAL4 ? 16u : 256u); k++) pal[k] = pal_entry(f, ti.pal_base + k);
    for (u32 y = 0; y < h; y++) {
        for (u32 x = 0; x < w; x++) {
            u32 i = ti.twiddled ? twiddle(x, y, w, h) : y * ti.stride + x;
            u32 c;
            if (fmt == FMT_PAL4) {
                u32 b = vram8(ti.addr + (i >> 1));
                c = pal[(i & 1) ? (b >> 4) : (b & 15)];
            } else if (fmt == FMT_PAL8) {
                c = pal[vram8(ti.addr + i)];
            } else if (fmt == FMT_YUV) {
                /* A UYVY pair covers two horizontally adjacent texels. */
                u32 x0 = x & ~1u;
                u32 i0 = ti.twiddled ? twiddle(x0, y, w, h) : y * ti.stride + x0;
                u32 i1 = ti.twiddled ? twiddle(x0 + 1, y, w, h) : i0 + 1;
                u32 p0 = vram16(ti.addr + i0 * 2), p1 = vram16(ti.addr + i1 * 2);
                int yy = (int)((x & 1) ? (p1 >> 8) : (p0 >> 8));
                c = yuv(yy, (int)(p0 & 0xFF), (int)(p1 & 0xFF));
            } else {
                c = c16(fmt, vram16(ti.addr + i * 2));
            }
            out[y * w + x] = c;
        }
    }
    return 1;
}

/* ---- scan-order YUV422 straight into the PICA200 layout ---------------------------
 *
 * Sofdec movies upload every picture through the YUV converter (420
 * macroblocks) as a 512x512 scan-order YUV422 texture with stride 320. For
 * those the generic path costs about 59 ARM instructions per texel on the 3DS
 * (42 in pvr_tex_decode, 17 in the backend's tiled upload), 15.5 M a picture.
 * pvr_tex_decode_yuv_pica() writes the backend's words directly:
 *
 *  - Per UYVY pair the chroma gives three channel offsets dr, dg, db (the
 *    integer maths of yuv()). Their positive parts go into the bytes of `pos`
 *    and their negative parts into `neg`, in the RGBA8 order 0xRRGGBBAA (0xFF
 *    in the alpha byte of pos). A texel is uqsub8(uqadd8(Y * 0x01010100, pos),
 *    neg): one part of each channel is 0 and both are at most 220, so the two
 *    saturating byte steps clamp Y + offset to 0..255 exactly as clamp8() does.
 *  - It works on 2x2 blocks, which Morton order keeps in four consecutive
 *    words, and computes the chroma terms once when both rows carry the same
 *    U and V (always inside a 420 picture).
 *  - Texels past the stride re-read pairs of the next image row; they are
 *    copied from the texels already written (37% of a movie picture).
 *
 * About 11 ARM instructions per converted texel and 1.7 per copied one,
 * 2.0 M a movie picture. tests/yuv_tex_check.c compares the result with the
 * generic path for every (Y, U, V) and every size, stride and address.
 *
 * R and B depend on one chroma byte each, G on (11u + 23v) / 32 with C's
 * truncation (-136..134). One 32-byte entry per byte value holds Y * 0x01010100
 * (at offset 0, so a luma lookup is one scaled load), the B parts and 11u
 * (read by U) and the R parts and 23v (read by V). */
typedef struct YuvEnt { u32 y, posb, negb, posr, negr; s32 ku, kv, pad; } YuvEnt;
static YuvEnt g_yuv_tab[256];
static int g_yuv_init;

static inline u32 yuv_part(int d, int sh, int pos) { return (u32)(pos ? (d > 0 ? d : 0) : (d < 0 ? -d : 0)) << sh; }

static void yuv_tables_init(void) {
    for (int c = 0; c < 256; c++) {
        int u = c - 128, v = c - 128;
        int db = (u * 110) / 64, dr = (v * 11) / 8;
        YuvEnt *e = &g_yuv_tab[c];
        e->y = (u32)c * 0x01010100u;
        e->posb = yuv_part(db, 8, 1) | 0xFFu;
        e->negb = yuv_part(db, 8, 0);
        e->posr = yuv_part(dr, 24, 1);
        e->negr = yuv_part(dr, 24, 0);
        e->ku = u * 11;
        e->kv = v * 23;
    }
    g_yuv_init = 1;
}

#if defined(__ARM_FEATURE_SIMD32) && __ARM_FEATURE_SIMD32
#include <arm_acle.h>
static inline u32 yuv_uqadd8(u32 a, u32 b) { return __uqadd8(a, b); }
static inline u32 yuv_uqsub8(u32 a, u32 b) { return __uqsub8(a, b); }
#else
/* The ARMv6 instructions in portable C: per byte min(a + b, 255) and max(a - b, 0). */
static inline u32 yuv_uqadd8(u32 a, u32 b) {
    u32 s = ((a & 0x7F7F7F7Fu) + (b & 0x7F7F7F7Fu)) ^ ((a ^ b) & 0x80808080u);
    u32 carry = ((a & b) | ((a | b) & ~s)) & 0x80808080u;
    return s | ((carry >> 7) * 0xFFu);
}
static inline u32 yuv_uqsub8(u32 a, u32 b) {
    u32 d = ((a | 0x80808080u) - (b & 0x7F7F7F7Fu)) ^ (~(a ^ b) & 0x80808080u);
    u32 borrow = ((~a & b) | (~(a ^ b) & d)) & 0x80808080u;
    return d & ~((borrow >> 7) * 0xFFu);
}
#endif

static inline void yuv_terms(const YuvEnt *t, u32 uyvy, u32 *pos, u32 *neg) {
    const YuvEnt *a = &t[uyvy & 0xFF], *b = &t[(uyvy >> 16) & 0xFF];
    s32 dg = (a->ku + b->kv) / 32; /* G = clamp(Y - dg) */
    u32 ng = dg > 0 ? (u32)dg : 0, pg = ng - (u32)dg; /* max(dg, 0), max(-dg, 0) */
    *pos = a->posb | b->posr | pg << 16;
    *neg = a->negb | b->negr | ng << 16;
}

static inline u32 yuv_px(const YuvEnt *t, u32 y, u32 pos, u32 neg) { return yuv_uqsub8(yuv_uqadd8(t[y].y, pos), neg); }

/* A 2x2 block: lo = the pair of the even memory row, hi = the pair of the
 * row above it in memory (the image row before it). Morton order puts the
 * four texels in consecutive words: lo x0, lo x0+1, hi x0, hi x0+1. 420
 * pictures repeat each chroma pair on two rows, so the terms are often shared. */
static inline void yuv_quad(const YuvEnt *t, u32 *d, u32 lo, u32 hi) {
    u32 pos, neg;
    yuv_terms(t, lo, &pos, &neg);
    d[0] = yuv_px(t, (lo >> 8) & 0xFF, pos, neg);
    d[1] = yuv_px(t, lo >> 24, pos, neg);
    if ((lo ^ hi) & 0x00FF00FFu) yuv_terms(t, hi, &pos, &neg);
    d[2] = yuv_px(t, (hi >> 8) & 0xFF, pos, neg);
    d[3] = yuv_px(t, hi >> 24, pos, neg);
}

static inline u32 ld32(const u8 *p) { u32 v; memcpy(&v, p, 4); return v; }
/* Two texels between 8-byte aligned words (ldrd/strd or ldm/stm on the 3DS). */
static inline void cp_pair(u32 *d, const u32 *s) { memcpy(__builtin_assume_aligned(d, 8), __builtin_assume_aligned(s, 8), 8); }

/* Word offset of memory row k (texel 0) in the tiled texture: 8x8 tiles in
 * rows of w/8, Morton order inside (x bits 0-2 -> 0, 2, 4; y bits -> 1, 3, 5). */
static inline u32 pica_row(u32 k, u32 tiles) {
    return (k >> 3) * tiles * 64 + ((k & 1) << 1) + ((k & 2) << 2) + ((k & 4) << 3);
}

int pvr_tex_decode_yuv_pica(const PvrFrame *f, u32 tcw, u32 tsp, u32 *dst) {
    return pvr_tex_decode_yuv_pica_part(f, tcw, tsp, dst, 0xFFFFFFFFu, 0xFFFFFFFFu);
}

/* Movies draw a 320x448 picture from the 512x512 texture (u to 319.5/512, v to 448/512, clamped): the 3DS
 * backend passes the texels its draws can reach (pvr_c3d.c yuv_need) and only those are decoded. */
int pvr_tex_decode_yuv_pica_part(const PvrFrame *f, u32 tcw, u32 tsp, u32 *dst, u32 cols, u32 rows) {
    TexInfo ti;
    tex_info(f, tcw, tsp, &ti);
    if (ti.fmt != FMT_YUV || ti.vq || ti.twiddled) return 0;
    u32 w = ti.w, h = ti.h, stride = ti.stride;
    u32 start = ti.addr & (VRAM_SIZE - 1);
    if (start + ((h - 1) * stride + w) * 2 > VRAM_SIZE) return 0; /* the generic path wraps the reads */
    if (!g_yuv_init) yuv_tables_init();
    const YuvEnt *tab = g_yuv_tab;
    const u8 *src = g_vram + start;
    u32 tiles = w >> 3, line = stride * 2;
    const u32 ntile = cols < w ? (cols + 7) >> 3 : tiles;  /* tile columns written */
    const u32 m0 = rows < h ? (h - rows) & ~7u : 0;     /* the first memory row written */
    /* Memory row m is image row h-1-m (t = 0 is the last row in memory). For
     * x >= stride, texel (m, x) reads the same pair as texel (m-1, x - stride):
     * image row h-1-m continues `stride` texels into the row after it. Those
     * texels are copied from the tiles already written (stride is a multiple
     * of 32, so x - stride keeps x & 7). The first memory row written (row 0
     * of the whole texture) has no row before it: all its texels are converted. */
    u32 conv = stride < w ? stride >> 3 : tiles; /* tile columns converted per row */
    if (conv > ntile) conv = ntile;
    for (u32 m = m0; m < h; m += 2) {
        const u8 *slo = src + (h - 1 - m) * line, *shi = slo - line; /* image rows of memory rows m, m+1 */
        u32 *row = dst + pica_row(m, tiles); /* row m + 1 is at row + 2 */
        u32 n = m != m0 ? conv : ntile;
        u32 *d = row, *end = row + n * 64;
        for (; d != end; slo += 16, shi += 16, d += 64) {
            yuv_quad(tab, d + 0, ld32(slo + 0), ld32(shi + 0));
            yuv_quad(tab, d + 4, ld32(slo + 4), ld32(shi + 4));
            yuv_quad(tab, d + 16, ld32(slo + 8), ld32(shi + 8));
            yuv_quad(tab, d + 20, ld32(slo + 12), ld32(shi + 12));
        }
        if (n == ntile) continue;
        /* (m, x) from (m-1, x - stride), (m+1, x) from (m, x - stride): tile t - conv */
        const u32 *s = row, *sp = dst + pica_row(m - 1, tiles);
        for (end = row + ntile * 64; d != end; d += 64, s += 64, sp += 64) {
            cp_pair(d + 0, sp + 0); cp_pair(d + 2, s + 0);   /* x & 7 = 0, 1 */
            cp_pair(d + 4, sp + 4); cp_pair(d + 6, s + 4);   /* 2, 3 */
            cp_pair(d + 16, sp + 16); cp_pair(d + 18, s + 16); /* 4, 5 */
            cp_pair(d + 20, sp + 20); cp_pair(d + 22, s + 20); /* 6, 7 */
        }
    }
    return 1;
}

#ifdef PVR_YUV_SELFTEST
u32 pvr_tex_yuv_selftest(u8 *vram, u32 *tiled, u32 *argb) {
    static PvrFrame f; /* TEXT_CONTROL 0 */
    const u32 W = 1024, H = 512;
    u32 tcw = (3u << 27) | (1u << 26), tsp = (7u << 3) | 6u, bad = 0; /* scan-order YUV, 1024x512 at 0 */
    u8 *save = g_vram;
    g_vram = vram;
    /* 32 textures of 2048 (U, V) with all 256 Y each, U = 8T + c / 256 and
     * V = c % 256; layout 0 gives the two rows of every 2x2 block different
     * chroma, layout 1 the same (420) */
    for (u32 layout = 0; layout < 2; layout++)
        for (u32 T = 0; T < 32; T++) {
            for (u32 y = 0; y < H; y++)
                for (u32 p = 0; p < W / 2; p++) {
                    u32 c, y0;
                    if (!layout) { u32 i = y * (W / 2) + p; c = i >> 7; y0 = (i & 127) * 2; }
                    else { u32 b = (y >> 1) * (W / 2) + p; c = b >> 6; y0 = (b & 63) * 4 + (y & 1) * 2; }
                    u32 word = (8 * T + (c >> 8)) | (y0 << 8) | ((c & 255) << 16) | ((y0 + 1) << 24);
                    memcpy(vram + (y * W + p * 2) * 2, &word, 4);
                }
            if (!pvr_tex_decode_yuv_pica(&f, tcw, tsp, tiled) || !pvr_tex_decode(&f, tcw, tsp, argb)) {
                bad += W * H;
                continue;
            }
            for (u32 y = 0; y < H; y++)
                for (u32 x = 0; x < W; x++) { /* the backend's tile_offset() and RGBA8 upload */
                    u32 c = argb[y * W + x], m = H - 1 - y;
                    u32 o = ((m >> 3) * (W >> 3) + (x >> 3)) * 64 + (x & 1) + ((m & 1) << 1) + ((x & 2) << 1) +
                            ((m & 2) << 2) + ((x & 4) << 2) + ((m & 4) << 3);
                    bad += tiled[o] != ((c << 8) | (c >> 24));
                }
        }
    g_vram = save;
    return bad;
}
#endif

/* ---- 16-bit textures straight into the PICA200 layout -----------------------------------------------
 *
 * The 3DS backend's generic path decodes a texture to ARGB8 (pvr_tex_decode, about 42 ARM instructions a
 * texel) and tex_upload repacks it into the PICA's 8x8 Morton tiles (about 17 more). For the formats 1555, 565
 * and 4444 the texture is a 16-bit PICA format of the same bits: the 8-bit expansions keep the top bits, so
 * RGB565 is the PVR value, RGBA5551 the 1555 value rotated left by 1 bit and RGBA4 the 4444 value rotated left
 * by 4. pvr_tex_decode_pica16() writes those words directly, two texels a word:
 *  - Twiddled: square blocks are at least 8x8, so a PICA tile is 64 consecutive texels of the PVR texture.
 *    In both orders a 2x2 block is four consecutive texels, PVR (x, y) = (0,0) (0,1) (1,0) (1,1), PICA (0,1)
 *    (1,1) (0,0) (1,0) (t = 0 is the last row): two words, rearranged with two halfword packs (pk16_blk). The
 *    16 blocks of a tile keep their place up to a fixed permutation (PK16_BLK).
 *  - VQ: a codebook entry is a 2x2 block in the twiddled order, and the 16 codes of a tile are consecutive.
 *  - Scan order (also strided): a PICA word is two adjacent texels of a row, one word of the PVR row.
 * About 2 (565 twiddled) to 5 (4444 VQ) ARM instructions a texel. tests/tex16_check.c compares the words with the generic
 * path for every format, size, layout, stride select, mipmap and address. Returns 0 (nothing written) for the
 * other formats and for a twiddled or scan-order texture whose reads wrap around the end of VRAM. */

/* Two PVR texels (a word) as PICA ones, per halfword: 1555 -> RGBA5551, 565 -> RGB565, 4444 -> RGBA4. */
static inline u32 pk16_cvt(u32 v, int fmt) {
    if (fmt == FMT_1555) return ((v << 1) & 0xFFFEFFFEu) | ((v >> 15) & 0x00010001u);
    if (fmt == FMT_4444) return ((v << 4) & 0xFFF0FFF0u) | ((v >> 12) & 0x000F000Fu);
    return v;
}

/* A 2x2 block from its PVR words a = (0,0) | (0,1) << 16 and b = (1,0) | (1,1) << 16: the PICA word of image
 * row 1 (memory row 0) first, then that of row 0. */
static inline void pk16_blk(u32 *d, u32 a, u32 b, int fmt) {
    d[0] = pk16_cvt((a >> 16) | (b & 0xFFFF0000u), fmt);
    d[1] = pk16_cvt((a & 0xFFFFu) | (b << 16), fmt);
}

/* PVR block q of a tile (bits: y1 x1 y2 x2 from bit 0, the twiddled order) -> PICA block (x1 ~y1 x2 ~y2), in words */
#define PK16_BLK(q) (2u * ((((q) >> 1 & 5u) | ((q) << 1 & 10u)) ^ 10u))
#define PK16_TILE(BLK)                                                                                     \
    BLK(0) BLK(1) BLK(2) BLK(3) BLK(4) BLK(5) BLK(6) BLK(7) BLK(8) BLK(9) BLK(10) BLK(11) BLK(12) BLK(13) \
    BLK(14) BLK(15)

static inline __attribute__((always_inline)) void pk16_twiddled(const TexInfo *ti, u32 *dst, int fmt) {
    u32 w = ti->w, h = ti->h, m = w < h ? w : h, sh = (u32)__builtin_ctz(m), tiles = w >> 3, trows = h >> 3;
    const u8 *src = g_vram + (ti->addr & (VRAM_SIZE - 1));
    for (u32 ty = 0; ty < trows; ty++) {
        u32 *d = dst + (trows - 1 - ty) * tiles * 32; /* image tile row ty is memory tile row trows-1-ty */
        u32 ytw = g_tw[(ty << 3) & (m - 1)], yblk = (ty << 3) >> sh;
        for (u32 tx = 0; tx < tiles; tx++, d += 32) {
            /* twiddle(8tx, 8ty, w, h): the tile's first texel */
            u32 base = ((g_tw[(tx << 3) & (m - 1)] << 1) | ytw) + ((((tx << 3) >> sh) + yblk) << (2 * sh));
            const u8 *s = src + base * 2;
#define PK16_TW(q) pk16_blk(d + PK16_BLK(q), ld32(s + 8 * (q)), ld32(s + 8 * (q) + 4), fmt);
            PK16_TILE(PK16_TW)
#undef PK16_TW
        }
    }
}

static inline __attribute__((always_inline)) void pk16_vq(const TexInfo *ti, u32 cb, u32 *dst, int fmt) {
    u32 hw = ti->w >> 1, hh = ti->h >> 1, m = hw < hh ? hw : hh, sh = (u32)__builtin_ctz(m), tiles = ti->w >> 3,
        trows = ti->h >> 3, ib = ti->addr + 2048;
    for (u32 ty = 0; ty < trows; ty++) {
        u32 *d = dst + (trows - 1 - ty) * tiles * 32;
        u32 ytw = g_tw[(ty << 2) & (m - 1)], yblk = (ty << 2) >> sh;
        for (u32 tx = 0; tx < tiles; tx++, d += 32) {
            /* twiddle(4tx, 4ty, w/2, h/2): the tile's first code, one per 2x2 block */
            u32 base = ib + ((g_tw[(tx << 2) & (m - 1)] << 1) | ytw) + ((((tx << 2) >> sh) + yblk) << (2 * sh));
            const u8 *e;
#define PK16_VQ(q)                                                          \
    e = g_vram + ((cb + vram8(base + (q)) * 8) & (VRAM_SIZE - 1));          \
    pk16_blk(d + PK16_BLK(q), ld32(e), ld32(e + 4), fmt);
            PK16_TILE(PK16_VQ)
#undef PK16_VQ
        }
    }
}

static inline __attribute__((always_inline)) void pk16_scan(const TexInfo *ti, u32 *dst, int fmt) {
    u32 w = ti->w, h = ti->h, tiles = w >> 3, line = ti->stride * 2;
    const u8 *src = g_vram + (ti->addr & (VRAM_SIZE - 1));
    for (u32 k = 0; k < h; k++) { /* memory row k is image row h-1-k */
        const u8 *s = src + (h - 1 - k) * line;
        u32 *d = dst + (k >> 3) * tiles * 32 + (k & 1) + ((k & 2) << 1) + ((k & 4) << 2);
        for (u32 t = 0; t < tiles; t++, s += 16, d += 32) { /* the row's texel pairs 0-1, 2-3, 4-5, 6-7 of the tile */
            d[0] = pk16_cvt(ld32(s), fmt);
            d[2] = pk16_cvt(ld32(s + 4), fmt);
            d[8] = pk16_cvt(ld32(s + 8), fmt);
            d[10] = pk16_cvt(ld32(s + 12), fmt);
        }
    }
}

#define PK16_FMT(call)                                       \
    do {                                                     \
        if (ti.fmt == FMT_1555) call(FMT_1555);              \
        else if (ti.fmt == FMT_565) call(FMT_565);           \
        else call(FMT_4444);                                 \
    } while (0)

int pvr_tex_decode_pica16(const PvrFrame *f, u32 tcw, u32 tsp, u16 *dst16) {
    return pvr_tex_decode_pica16_lv(f, tcw, tsp, 0, dst16);
}

int pvr_tex_decode_pica16_lv(const PvrFrame *f, u32 tcw, u32 tsp, u32 level, u16 *dst16) {
    TexInfo ti;
    tex_info_lv(f, tcw, tsp, level, &ti);
    if (ti.fmt > FMT_4444) return 0;
    u32 *dst = (u32 *)__builtin_assume_aligned(dst16, 4), start = ti.addr & (VRAM_SIZE - 1);
    if (ti.vq) {
        u32 cb = (tcw & 0x1FFFFFu) << 3; /* the codebook sits at the base address; its entries do not wrap (8 bytes, aligned) */
#define PK16_CALL(F) pk16_vq(&ti, cb, dst, F)
        PK16_FMT(PK16_CALL);
#undef PK16_CALL
        return 1;
    }
    if (ti.twiddled) {
        if (start + ti.w * ti.h * 2 > VRAM_SIZE) return 0;
#define PK16_CALL(F) pk16_twiddled(&ti, dst, F)
        PK16_FMT(PK16_CALL);
#undef PK16_CALL
        return 1;
    }
    if (start + ((ti.h - 1) * ti.stride + ti.w) * 2 > VRAM_SIZE) return 0;
#define PK16_CALL(F) pk16_scan(&ti, dst, F)
    PK16_FMT(PK16_CALL);
#undef PK16_CALL
    return 1;
}

void pvr_tex_range(const PvrFrame *f, u32 tcw, u32 tsp, u32 *start, u32 *len) {
    TexInfo ti;
    tex_info(f, tcw, tsp, &ti);
    u32 s = ti.start; /* a VQ codebook and the lower mip levels sit before the top level */
    *start = s;
    *len = ti.addr + ti.data_bytes - s;
}

/* One step of the texture hashes: rotate the state, xor the word in, multiply by the FNV prime. With the plain
 * FNV step ((h ^ w) * p) a difference confined to the top byte of a word stays in the top byte (the multiply only
 * carries upward), so changes to the top bytes of two words cancel with probability 1/256 and a texture whose pixels'
 * high bits changed would not be decoded again (tests/texpg_check.c found one). The rotate brings the top bits down to
 * be multiplied up again. Every step is still a bijection of the state, so a change to one word always changes the
 * hash. On ARM it is one eor with a rotated operand and one mul, as the plain step was. */
#define TEX_HSTEP(h, w, p) (((((h) >> 19) | ((h) << 13)) ^ (w)) * (p))

u32 pvr_tex_hash(const PvrFrame *f, u32 tcw, u32 tsp) {
    TexInfo ti;
    tex_info(f, tcw, tsp, &ti);
    u32 h = 2166136261u ^ tcw ^ (tsp * 31u);
    u32 start = ti.start;
    u32 end = ti.addr + ti.data_bytes;
    /* The FNV prime through a register: GCC (-mtune=mpcore) would otherwise
     * expand each multiply into five shift-adds. Same arithmetic. */
    u32 prime = 16777619u;
#if defined(__GNUC__) || defined(__clang__)
    __asm__("" : "+r"(prime));
#endif
    u32 s0 = start & ~3u, nw = (end - s0 + 3) >> 2, so = s0 & (VRAM_SIZE - 1);
    if (so + nw * 4 <= VRAM_SIZE) { /* no wrap: the same words in the same order, without the mask */
        const u8 *p = g_vram + so;
        u32 i = 0;
        for (; i + 4 <= nw; i += 4, p += 16) {
            u32 a, b, c, d;
            memcpy(&a, p, 4); memcpy(&b, p + 4, 4); memcpy(&c, p + 8, 4); memcpy(&d, p + 12, 4);
            h = TEX_HSTEP(h, a, prime); h = TEX_HSTEP(h, b, prime); h = TEX_HSTEP(h, c, prime); h = TEX_HSTEP(h, d, prime);
        }
        for (; i < nw; i++, p += 4) {
            u32 v;
            memcpy(&v, p, 4);
            h = TEX_HSTEP(h, v, prime);
        }
    } else {
        for (u32 o = s0; o < end; o += 4) {
            u32 v;
            memcpy(&v, g_vram + (o & (VRAM_SIZE - 1)), 4);
            h = TEX_HSTEP(h, v, prime);
        }
    }
    if (ti.fmt == FMT_PAL4 || ti.fmt == FMT_PAL8) {
        u32 n = ti.fmt == FMT_PAL4 ? 16 : 256;
        h ^= PVR_REG(f, 0x005F8108u) * 0x9E3779B9u;
        for (u32 i = 0; i < n; i++) h = TEX_HSTEP(h, PVR_REG(f, 0x005F9000u + ((ti.pal_base + i) & 1023) * 4), prime);
    }
    return h;
}

/* ---- per-page content signatures of cached textures ------------------------------------------
 *
 * A texture cache re-decodes a texture exactly when the bytes it reads changed. VRAM page write epochs
 * (the cache's g_vram_epoch) say a page was written; they do not say the texture's bytes in it changed (the
 * page holds other textures too), so pvr_tex_hash() read the whole texture whenever any page under it was
 * written (rare: play3b and az-0001 hash 230-250 words a render, 2/3 of them for new cache entries). A TexPg
 * keeps, for each page the texture reads, the page epoch it was last checked at and the hash of the texture's
 * bytes in that page, so only the written pages are read again and the verdict is the same: changed = any
 * page's hash differs from the one recorded at the last decode. The bytes are pvr_tex_hash()'s (texpg_geom).
 * The palette is not part of it (texv_pal_sig).
 *
 * The state of up to 1,024 textures is bounded: blocks of 4, 16, 64 and 256 pages (8 bytes a page) from
 * fixed pools; a texture without a free block (or over 256 pages) has no TexPg and the caller keeps
 * pvr_tex_hash() for it, with the same verdicts. */
#define TP_PAGES (VRAM_SIZE >> 12)
#define TP_CLASSES 4
static const u16 k_tp_block[TP_CLASSES] = {4, 16, 64, 256};
static const u16 k_tp_count[TP_CLASSES] = {1024, 256, 48, 8};
static u32 g_tp_pool0[1024 * 4 * 2], g_tp_pool1[256 * 16 * 2], g_tp_pool2[48 * 64 * 2], g_tp_pool3[8 * 256 * 2];
static u32 *const g_tp_pool[TP_CLASSES] = {g_tp_pool0, g_tp_pool1, g_tp_pool2, g_tp_pool3};
static u16 g_tp_free0[1024], g_tp_free1[256], g_tp_free2[48], g_tp_free3[8];
static u16 *const g_tp_free[TP_CLASSES] = {g_tp_free0, g_tp_free1, g_tp_free2, g_tp_free3};
static u16 g_tp_nfree[TP_CLASSES];
static int g_tp_init;
/* Counters for the host test mirror (host/texstats.c SA_TEXSTATS, built with -DPVR_TEXV_STATS); nothing on the 3DS. */
#ifdef PVR_TEXV_STATS
#define TPSTAT(x) x
u32 g_texpg_words;          /* words hashed by pvr_texpg_check since the start */
u32 g_texpg_pages_hashed;   /* pages hashed (their epoch differed) */
u32 g_texpg_pages_seen;     /* pages looked at */
u32 g_texpg_attach_fail;    /* textures that got no block */
u32 g_texpg_used[TP_CLASSES], g_texpg_peak[TP_CLASSES]; /* blocks in use now / at most */
u32 g_texv_sig_pages;       /* page epochs summed by the whole-texture signature */
u32 g_texv_pal_entries;     /* palette entries read by the palette fingerprint */
u32 g_texv_hash_words;      /* words hashed by pvr_tex_hash on behalf of texv_* (textures without a block) */
#else
#define TPSTAT(x)
#endif

static void tp_init(void) {
    for (int c = 0; c < TP_CLASSES; c++) {
        for (u32 i = 0; i < k_tp_count[c]; i++) g_tp_free[c][i] = (u16)(k_tp_count[c] - 1 - i); /* block 0 first */
        g_tp_nfree[c] = k_tp_count[c];
    }
    g_tp_init = 1;
}

/* The word range pvr_tex_hash() reads: s = its first byte (word aligned, inside VRAM), len = bytes. */
static void texpg_geom(const PvrFrame *f, u32 tcw, u32 tsp, u32 *s, u32 *len) {
    TexInfo ti;
    tex_info(f, tcw, tsp, &ti);
    u32 start = ti.start;
    u32 end = ti.addr + ti.data_bytes;
    u32 s0 = start & ~3u;
    *s = s0 & (VRAM_SIZE - 1);
    *len = ((end - s0 + 3) >> 2) << 2;
}

/* The steps of pvr_tex_hash() over nw words at p (a stored page signature, so any constant seed). */
static u32 texpg_hash(const u8 *p, u32 nw) {
    u32 h = 2166136261u, prime = 16777619u;
#if defined(__GNUC__) || defined(__clang__)
    __asm__("" : "+r"(prime)); /* see pvr_tex_hash */
#endif
    u32 i = 0;
    for (; i + 4 <= nw; i += 4, p += 16) {
        u32 a, b, c, d;
        memcpy(&a, p, 4); memcpy(&b, p + 4, 4); memcpy(&c, p + 8, 4); memcpy(&d, p + 12, 4);
        h = TEX_HSTEP(h, a, prime); h = TEX_HSTEP(h, b, prime); h = TEX_HSTEP(h, c, prime); h = TEX_HSTEP(h, d, prime);
    }
    for (; i < nw; i++, p += 4) {
        u32 v;
        memcpy(&v, p, 4);
        h = TEX_HSTEP(h, v, prime);
    }
    return h;
}

void pvr_texpg_release(TexPg *g) {
    if (!g->pe) return;
    int c = g->cls;
    g_tp_free[c][g_tp_nfree[c]++] = (u16)((g->pe - g_tp_pool[c]) / (k_tp_block[c] * 2u));
    TPSTAT(g_texpg_used[c]--;)
    g->pe = NULL;
    g->n = 0;
}

int pvr_texpg_attach(TexPg *g, const PvrFrame *f, u32 tcw, u32 tsp) {
    if (!g_tp_init) tp_init();
    pvr_texpg_release(g);
    u32 s, len;
    texpg_geom(f, tcw, tsp, &s, &len);
    u32 n = ((s + len - 1) >> 12) - (s >> 12) + 1;
    for (int c = 0; c < TP_CLASSES; c++) {
        if (n > k_tp_block[c] || !g_tp_nfree[c]) continue; /* too small a block, or a class used up: try the next */
        u32 b = g_tp_free[c][--g_tp_nfree[c]];
        g->pe = g_tp_pool[c] + b * (k_tp_block[c] * 2u);
        g->cls = (u16)c;
        g->n = (u16)n;
        g->s = s;
        g->len = len;
        for (u32 k = 0; k < n; k++) { g->pe[2 * k] = 0xFFFFFFFFu; g->pe[2 * k + 1] = 0; } /* no epoch is ~0: read on first use */
        TPSTAT(if (++g_texpg_used[c] > g_texpg_peak[c]) g_texpg_peak[c] = g_texpg_used[c];)
        return 1;
    }
    TPSTAT(g_texpg_attach_fail++;)
    return 0;
}

int pvr_texpg_check(TexPg *g, const PvrFrame *f, u32 tcw, u32 tsp, const u32 *epoch, int commit) {
    u32 s, len;
    texpg_geom(f, tcw, tsp, &s, &len);
    if (s != g->s || len != g->len) { /* the range moved (TEXT_CONTROL's stride): nothing recorded applies */
        if (commit && pvr_texpg_attach(g, f, tcw, tsp)) pvr_texpg_check(g, f, tcw, tsp, epoch, 1);
        return 1; /* with commit and no block now, g->pe is NULL: the caller falls back */
    }
    u32 first = s >> 12, n = g->n, changed = 0;
    u32 *pe = g->pe;
    TPSTAT(g_texpg_pages_seen += n;)
    for (u32 k = 0; k < n; k++, pe += 2) {
        u32 e = epoch[(first + k) & (TP_PAGES - 1)];
        if (pe[0] == e) continue;
        u32 base = (first + k) << 12; /* unwrapped, like s */
        u32 lo = s > base ? s : base, hi = s + len < base + 4096 ? s + len : base + 4096;
        u32 nw = (hi - lo) >> 2;
        u32 h = texpg_hash(g_vram + (lo & (VRAM_SIZE - 1)), nw);
        TPSTAT(g_texpg_words += nw; g_texpg_pages_hashed++;)
        if (h != pe[1]) changed = 1;
        if (commit) { pe[0] = e; pe[1] = h; }
    }
    return changed;
}

#ifdef PVR_TEXV_STATS
/* Debug: every page whose bytes differ from the recorded ones, with the epoch it was recorded at and the current one
 * (equal epochs: the bytes changed without a write flag). Prints through printf; stops after max lines. */
#include <stdio.h>
void pvr_texpg_debug(const TexPg *g, const PvrFrame *f, u32 tcw, u32 tsp, const u32 *epoch, int max) {
    u32 s, len;
    texpg_geom(f, tcw, tsp, &s, &len);
    printf("texpg debug: tcw %08X tsp %08X s %06X len %u n %u (recorded s %06X len %u n %u)\n", tcw, tsp, s, len,
           ((s + len - 1) >> 12) - (s >> 12) + 1, g->s, g->len, g->n);
    if (!g->pe) { printf("  no block\n"); return; }
    u32 first = g->s >> 12;
    for (u32 k = 0; k < g->n && max > 0; k++) {
        u32 base = (first + k) << 12;
        u32 lo = g->s > base ? g->s : base, hi = g->s + g->len < base + 4096 ? g->s + g->len : base + 4096;
        u32 h = texpg_hash(g_vram + (lo & (VRAM_SIZE - 1)), (hi - lo) >> 2);
        u32 e = epoch[(first + k) & (TP_PAGES - 1)];
        if (h != g->pe[2 * k + 1] || g->pe[2 * k] != e) {
            printf("  page %u (%03X): recorded epoch %u now %u, bytes %s%s\n", k, (first + k) & (TP_PAGES - 1), g->pe[2 * k], e,
                   h != g->pe[2 * k + 1] ? "DIFFER" : "same", h != g->pe[2 * k + 1] && g->pe[2 * k] == e ? " (UNFLAGGED WRITE)" : "");
            max--;
        }
    }
}
#endif

/* ---- cache validity (TexValid) ------------------------------------------------------------- */

/* pvr_tex_hash() of a texture without a block. Its seed holds the TSP word, but the decode reads only the size
 * bits (tsp & 0x3F, the cache key): the same texture asked for with another blend or filter mode must not look
 * changed (the earlier cache decoded it again for nothing, 284 times in the 77,000-field az-0001). */
static u32 texv_hash(const PvrFrame *f, u32 tcw, u32 tsp) {
#ifdef PVR_TEXV_STATS
    u32 s, len;
    texpg_geom(f, tcw, tsp, &s, &len);
    g_texv_hash_words += len >> 2;
#endif
    return pvr_tex_hash(f, tcw, tsp & 0x3Fu);
}

/* Sum over the VRAM pages the texture reads of their write epochs (tex_vram_sig of the 3DS cache). */
static u32 texv_vram_sig(const PvrFrame *f, u32 tcw, u32 tsp, const u32 *epoch) {
    u32 start, len;
    pvr_tex_range(f, tcw, tsp, &start, &len);
    u32 sig = 0;
    u32 p0 = (start & (VRAM_SIZE - 1)) >> 12, p1 = ((start + (len ? len : 1) - 1) & (VRAM_SIZE - 1)) >> 12;
    for (u32 p = p0;; p = (p + 1) & (TP_PAGES - 1)) {
        sig = sig * 31u + epoch[p] + p;
        TPSTAT(g_texv_sig_pages++;)
        if (p == p1) break;
    }
    return sig;
}

/* Fingerprint of the palette a PAL4/PAL8 texture reads (PAL_RAM_CTRL and its entries); 0 for other formats. */
static u32 texv_pal_sig(const PvrFrame *f, u32 tcw) {
    u32 fmt = (tcw >> 27) & 7;
    if (fmt != 5 && fmt != 6) return 0;
    u32 base = fmt == 5 ? ((tcw >> 21) & 0x3F) << 4 : ((tcw >> 25) & 3) << 8, n = fmt == 5 ? 16 : 256;
    u32 h = PVR_REG(f, 0x005F8108u) * 0x9E3779B9u;
    TPSTAT(g_texv_pal_entries += n;)
    for (u32 i = 0; i < n; i++) h = TEX_HSTEP(h, PVR_REG(f, 0x005F9000u + ((base + i) & 1023) * 4), 16777619u);
    return h;
}

void pvr_texv_fresh(TexValid *v, const PvrFrame *f, u32 tcw, u32 tsp, const u32 *epoch) {
    pvr_texpg_release(&v->pg);
    v->pal_sig = texv_pal_sig(f, tcw);
    int yuv = pvr_tex_yuv_scan(tcw);
    if (!yuv && pvr_texpg_attach(&v->pg, f, tcw, tsp)) {
        pvr_texpg_check(&v->pg, f, tcw, tsp, epoch, 1); /* reads every page once: all unknown */
        v->vram_sig = v->hash = 0;
        return;
    }
    v->vram_sig = texv_vram_sig(f, tcw, tsp, epoch);
    v->hash = yuv ? 0 : texv_hash(f, tcw, tsp);
}

int pvr_texv_validate(TexValid *v, const PvrFrame *f, u32 tcw, u32 tsp, const u32 *epoch) {
    u32 psig = texv_pal_sig(f, tcw);
    int yuv = pvr_tex_yuv_scan(tcw);
    if (v->pg.pe) {
        int changed = pvr_texpg_check(&v->pg, f, tcw, tsp, epoch, 1);
        if (v->pg.pe) { /* still a block (it was attached again if the byte range moved) */
            changed |= psig != v->pal_sig;
            v->pal_sig = psig;
            return changed;
        }
        /* the byte range moved and no block was free: from here on the whole-texture hash */
        v->vram_sig = texv_vram_sig(f, tcw, tsp, epoch);
        v->hash = texv_hash(f, tcw, tsp);
        v->pal_sig = psig;
        return 1;
    }
    u32 vsig = texv_vram_sig(f, tcw, tsp, epoch);
    if (v->vram_sig == vsig && v->pal_sig == psig) return 0; /* no page it reads was written */
    /* Movie pictures (scan-order YUV): every page write is a new picture, decoded exactly once, so the
     * content hash (0.9 M ARM instructions a picture) is not computed and a page write always decodes. */
    u32 hash = yuv ? 0 : texv_hash(f, tcw, tsp);
    v->vram_sig = vsig;
    v->pal_sig = psig;
    if (!yuv && v->hash == hash) return 0;
    v->hash = hash;
    if (!yuv && pvr_texpg_attach(&v->pg, f, tcw, tsp)) pvr_texpg_check(&v->pg, f, tcw, tsp, epoch, 1); /* a block is free now */
    return 1;
}

int pvr_texv_dirty(const TexValid *v, const PvrFrame *f, u32 tcw, u32 tsp, const u32 *epoch) {
    u32 psig = texv_pal_sig(f, tcw);
    if (v->pg.pe) return pvr_texpg_check((TexPg *)&v->pg, f, tcw, tsp, epoch, 0) || psig != v->pal_sig;
    if (v->vram_sig == texv_vram_sig(f, tcw, tsp, epoch) && v->pal_sig == psig) return 0;
    return texv_hash(f, tcw, tsp) != v->hash;
}

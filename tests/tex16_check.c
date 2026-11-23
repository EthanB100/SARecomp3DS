/* Exactness and speed check of the 3DS 16-bit texture path (host only).
 *
 * pvr_tex_decode_pica16() (source/core/video/pvr_tex.c) decodes 1555, 565 and 4444 textures (twiddled, VQ, scan
 * order, strided, mipmapped) straight into the citro3d backend's 16-bit texture layout. This compares it,
 * texel for texel, with the generic path it replaces there: pvr_tex_decode() and the 16-bit branch of
 * tex_upload() in source/platform/3ds/pvr_c3d.c (copied below as ref_upload16). Standalone, no game data:
 *   clang -O2 -g -std=c11 -D_CRT_SECURE_NO_WARNINGS -Isource tests/tex16_check.c -o build/hostq/tex16check.exe
 *   build/hostq/tex16check.exe [rounds] [seed]      (rounds of part 3, default 3)
 *
 *  1. Every 16-bit value of every format: 256x256 textures holding all 65,536 values, twiddled and scan order,
 *     and VQ textures whose codebooks hold them all (64 codebooks of 1,024 values, every code used).
 *  2. Layout, on random VRAM: every format 0-7 (3-7 must be refused: return 0, nothing written), every size
 *     8..1024 x 8..1024, twiddled, twiddled mipmapped, VQ, VQ mipmapped, scan order, stride select with every
 *     TEXT_CONTROL stride (0..31: 0 keeps the width), random addresses over the 16 MB TCW range, addresses at
 *     the end of VRAM (twiddled and scan-order reads that wrap must be refused; VQ wraps per access and must be
 *     taken), random TSP bits above the size and random TCW bits the format does not read.
 *  3. Rounds of random textures (kinds, sizes, addresses, contents, flat and repeated areas).
 * Every taken texture is written twice over two different fills and must equal the reference both times (so
 * every texel is written), and the words after the texture must stay untouched. Then the host time per texel
 * of both paths on a few typical kinds. Exit code 0 when everything matches.
 *
 * Mip levels: in parts 2 and 3 every level of a mip-mapped texture down to 8x8
 * (pvr_tex_mip_levels) goes through pvr_tex_decode_pica16_lv and is compared with pvr_tex_decode_lv + the
 * upload, and, because both share tex_info_lv's level geometry, also with an independent reference written
 * here from the PVR layout (indep_level: closed-form level offsets, a bit-interleave twiddle, the PICA tile
 * order and the 16-bit rotations). pvr_tex_range must start at the base address and end at the top level's end
 * (the lower levels and the VQ codebook sit before it), and pvr_tex_mip_levels must be 0 for a scan-order or
 * non-mipmapped texture. */
#include "../source/core/video/pvr_tex.c"

#include <stdio.h>
#include <stdlib.h>
#include <time.h>

u8 *g_vram;
u8 g_vram_dirty[VRAM_SIZE >> 12];

/* ---- the generic path, as get_tex()/tex_upload() run it for a 16-bit texture ---- */

static inline u32 morton(u32 x, u32 y) {
    return (x & 1) | ((y & 1) << 1) | ((x & 2) << 1) | ((y & 2) << 2) | ((x & 4) << 2) | ((y & 4) << 3);
}

/* GPU_TEXCOLOR values of the 16-bit formats tex_format() picks (citro3d) */
enum { GPU_RGBA5551 = 2, GPU_RGB565 = 3, GPU_RGBA4 = 4, GPU_RGBA8 = 0 };
static int tex_format(u32 tcw) {
    switch ((tcw >> 27) & 7) {
    case 0: return GPU_RGBA5551;
    case 1: return GPU_RGB565;
    case 2: return GPU_RGBA4;
    default: return GPU_RGBA8;
    }
}

static u32 *g_argb;

/* the size of level `level` (0: the top one; only a mip-mapped texture has others) */
static void tex_size(u32 tcw, u32 tsp, u32 level, u32 *w, u32 *h) {
    *w = (u32)pvr_tex_w(tsp);
    *h = (u32)pvr_tex_h(tsp);
    if ((tcw >> 31) & 1) { *h = *w; *w >>= level; *h >>= level; }
}

/* get_tex's generic path (tex_levels for a lower level): pvr_tex_decode_lv (0xFF fill when refused) and
 * tex_upload_img's 16-bit branch */
static void ref_upload16(const PvrFrame *f, u32 tcw, u32 tsp, u32 level, u16 *dst) {
    u32 uw, uh;
    tex_size(tcw, tsp, level, &uw, &uh);
    int w = (int)uw, h = (int)uh, fmt = tex_format(tcw);
    if (!pvr_tex_decode_lv(f, tcw, tsp, level, g_argb)) memset(g_argb, 0xFF, (size_t)w * h * 4);
    static u32 xoff[1024];
    for (u32 x = 0; x < (u32)w; x++) xoff[x] = (x >> 3) * 64 + morton(x & 7, 0);
    for (int y = 0; y < h; y++) {
        u32 yy = (u32)(h - 1 - y);
        u16 *drow = dst + (yy >> 3) * ((u32)w >> 3) * 64 + morton(0, yy & 7);
        const u32 *src = g_argb + y * w;
        for (int x = 0; x < w; x++) {
            u32 c = src[x];
            u32 a = c >> 24, r = (c >> 16) & 0xFF, g = (c >> 8) & 0xFF, b = c & 0xFF;
            u16 p;
            if (fmt == GPU_RGBA5551) p = (u16)(((r >> 3) << 11) | ((g >> 3) << 6) | ((b >> 3) << 1) | (a >> 7));
            else if (fmt == GPU_RGB565) p = (u16)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
            else p = (u16)(((r >> 4) << 12) | ((g >> 4) << 8) | ((b >> 4) << 4) | (a >> 4));
            drow[xoff[x]] = p;
        }
    }
}

/* ---- helpers ---------------------------------------------------------------------- */

static u64 g_rng = 0x9E3779B97F4A7C15ull;
static u32 rnd(void) {
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 7;
    g_rng ^= g_rng << 17;
    return (u32)(g_rng >> 16);
}

static double now_s(void) {
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

#define MAXT (1024u * 1024u)
#define GUARD 64u
static PvrFrame g_frame;
static u16 *g_ref, *g_new;
static u64 g_fail, g_texels, g_textures, g_refused, g_kind[8];
static u64 g_lv_levels, g_lv_texels, g_lv_indep, g_lv_ranges; /* lower mip levels compared, their texels, independent checks, ranges */

static void set_stride_reg(u32 text_control) { PVR_REG(&g_frame, 0x005F80E4u) = text_control; }

/* kinds: 0 twiddled, 1 twiddled mipmapped, 2 VQ, 3 VQ mipmapped, 4 scan, 5 scan stride select */
static u32 make_tcw(u32 fmt, int kind, u32 addr) {
    u32 t = (fmt & 7) << 27 | ((addr >> 3) & 0x1FFFFFu);
    if (kind == 1 || kind == 3) t |= 1u << 31;
    if (kind == 2 || kind == 3) t |= 1u << 30;
    if (kind >= 4) t |= 1u << 26;
    if (kind == 5) t |= 1u << 25;
    return t;
}
static u32 tsp_size(u32 lw, u32 lh) { return (lw << 3) | lh; } /* w = 8 << lw, h = 8 << lh */

/* Do the texture's (level's) reads (twiddled or scan order, not VQ) wrap around the end of VRAM? */
static int reads_wrap(u32 tcw, u32 tsp, u32 level) {
    TexInfo ti;
    tex_info_lv(&g_frame, tcw, tsp, level, &ti);
    u32 start = ti.addr & (VRAM_SIZE - 1);
    if (ti.vq) return 0;
    if (ti.twiddled) return start + ti.w * ti.h * 2 > VRAM_SIZE;
    return start + ((ti.h - 1) * ti.stride + ti.w) * 2 > VRAM_SIZE;
}

/* Compare both paths on one texture. Returns 1 if the new path took it. A texture of another format or whose
 * reads wrap must be refused without a write; any other must be taken. */
static int check_lv(u32 tcw, u32 tsp, u32 level, const char *what) {
    u32 w, h;
    tex_size(tcw, tsp, level, &w, &h);
    size_t n = (size_t)w * h;
    u32 fmt = (tcw >> 27) & 7;
    int must_refuse = fmt > 2 || reads_wrap(tcw, tsp, level);
    ref_upload16(&g_frame, tcw, tsp, level, g_ref);
    int took = 0;
    for (int pass = 0; pass < 2; pass++) {
        u16 fill = pass ? 0x5AA5 : 0xC33C;
        for (size_t i = 0; i < n + GUARD; i++) g_new[i] = (u16)(fill ^ i);
        int t = pvr_tex_decode_pica16_lv(&g_frame, tcw, tsp, level, g_new);
        if (pass && t != took) {
            if (g_fail++ < 10) printf("MISMATCH %s: tcw %08X tsp %08X: taken on one pass only\n", what, tcw, tsp);
        }
        took = t;
        if (t == must_refuse) {
            if (g_fail++ < 10)
                printf("MISMATCH %s: tcw %08X tsp %08X tc %08X: %s (fmt %u, wraps %d)\n", what, tcw, tsp,
                       PVR_REG(&g_frame, 0x005F80E4u), t ? "taken" : "refused", fmt, reads_wrap(tcw, tsp, level));
            return t;
        }
        size_t bad = 0, first = 0;
        for (size_t i = 0; i < n; i++)
            if (t ? g_new[i] != g_ref[i] : g_new[i] != (u16)(fill ^ i)) { if (!bad++) first = i; }
        for (size_t i = n; i < n + GUARD; i++)
            if (g_new[i] != (u16)(fill ^ i)) { if (!bad++) first = i; }
        if (bad) {
            if (g_fail++ < 10)
                printf("MISMATCH %s: tcw %08X tsp %08X tc %08X %ux%u pass %d: %zu texels differ, first %zu: new %04X ref %04X\n",
                       what, tcw, tsp, PVR_REG(&g_frame, 0x005F80E4u), w, h, pass, bad, first, g_new[first],
                       first < n ? g_ref[first] : 0);
            return t;
        }
    }
    if (level) {
        if (took) { g_lv_levels++; g_lv_texels += n; }
        return took;
    }
    if (took) {
        g_textures++;
        g_texels += n;
    } else g_refused++;
    return took;
}

/* ---- mip levels: an independent reference ------------------------------------------- */

static u32 ilv(u32 x, u32 y) { /* the PVR twiddle of a square: y in bit 0, x in bit 1, then the next bits */
    u32 r = 0;
    for (int b = 0; b < 11; b++) r |= ((y >> b) & 1u) << (2 * b) | ((x >> b) & 1u) << (2 * b + 1);
    return r;
}
static u32 q4(u32 k) { return 1u << (2 * k); }                        /* 4^k */
static u32 off_tw(u32 k) { return 3 + (q4(k) - 1) / 3; }            /* texels before the 2^k level: 1x1 at 3, 2x2 at 4 ... */
static u32 off_vq(u32 k) { return k ? 1 + (q4(k - 1) - 1) / 3 : 0; } /* index bytes after the codebook: 2x2 at 1, 4x4 at 2 ... */
static u32 v16(u32 a) { u16 v; memcpy(&v, g_vram + (a & (VRAM_SIZE - 1) & ~1u), 2); return v; }
static u32 cvt16(u32 p, u32 fmt) {
    if (fmt == 0) return ((p << 1) | (p >> 15)) & 0xFFFF;  /* ARGB1555 -> RGBA5551 */
    if (fmt == 2) return ((p << 4) | (p >> 12)) & 0xFFFF;  /* ARGB4444 -> RGBA4 */
    return p;                                              /* RGB565 */
}

/* g_new holds level `level` of a mip-mapped 16-bit texture as pvr_tex_decode_pica16_lv wrote it: compare it with the
 * PVR layout computed here (base B, top level 2^K, this level 2^k) */
static void indep_level(u32 tcw, u32 tsp, u32 level, const char *what) {
    u32 K = 3 + ((tsp >> 3) & 7), k = K - level, s = 1u << k, B = (tcw & 0x1FFFFFu) << 3, fmt = (tcw >> 27) & 7;
    int vq = (tcw >> 30) & 1;
    size_t bad = 0;
    u32 bx = 0, by = 0, got = 0, want = 0;
    for (u32 y = 0; y < s; y++)
        for (u32 x = 0; x < s; x++) {
            u32 p;
            if (vq) {
                u32 code = g_vram[(B + 2048 + off_vq(k) + ilv(x >> 1, y >> 1)) & (VRAM_SIZE - 1)];
                p = v16(B + code * 8 + 2 * (((x & 1) << 1) | (y & 1)));
            } else p = v16(B + 2 * (off_tw(k) + ilv(x, y)));
            u32 yy = s - 1 - y; /* t = 0 is the last row in memory */
            u32 o = ((yy >> 3) * (s >> 3) + (x >> 3)) * 64 + morton(x & 7, yy & 7);
            if (g_new[o] != cvt16(p, fmt) && !bad++) { bx = x; by = y; got = g_new[o]; want = cvt16(p, fmt); }
        }
    g_lv_indep++;
    if (bad && g_fail++ < 10)
        printf("MISMATCH %s/indep: tcw %08X tsp %08X level %u (%ux%u): %zu texels differ from the PVR layout, first (%u,%u) new %04X want %04X\n",
               what, tcw, tsp, level, s, s, bad, bx, by, got, want);
}

/* pvr_tex_range of a mip-mapped texture: from the base to the end of the top level */
static void range_check(u32 tcw, u32 tsp, const char *what) {
    u32 K = 3 + ((tsp >> 3) & 7), B = (tcw & 0x1FFFFFu) << 3, fmt = (tcw >> 27) & 7, st, len;
    if (fmt > 2) return;
    u32 end = (tcw >> 30) & 1 ? B + 2048 + off_vq(K) + q4(K - 1) : B + 2 * (off_tw(K) + q4(K));
    pvr_tex_range(&g_frame, tcw, tsp, &st, &len);
    g_lv_ranges++;
    if ((st != B || st + len != end) && g_fail++ < 10)
        printf("MISMATCH %s/range: tcw %08X tsp %08X: range %06X+%u, want %06X+%u\n", what, tcw, tsp, st, len, B, end - B);
}

/* check_lv on the top level and, for a mip-mapped texture, on every level down to 8x8, each also against the
 * independent layout (the top level is decoded again for that: g_new holds the last level checked) */
static int check_one(u32 tcw, u32 tsp, const char *what) {
    int took = check_lv(tcw, tsp, 0, what);
    u32 fmt = (tcw >> 27) & 7;
    int mip = (tcw >> 31) & 1, scan = !((tcw >> 30) & 1) && ((tcw >> 26) & 1) && fmt != 5 && fmt != 6;
    int n = pvr_tex_mip_levels(tcw, tsp), want = mip && !scan && fmt != 7 ? (int)((tsp >> 3) & 7) : 0;
    if (n != want && g_fail++ < 10) printf("MISMATCH %s: tcw %08X tsp %08X: %d mip levels, want %d\n", what, tcw, tsp, n, want);
    if (!n) return took;
    range_check(tcw, tsp, what);
    if (fmt > 2) return took;
    if (took) indep_level(tcw, tsp, 0, what);
    for (u32 lv = 1; lv <= (u32)n; lv++)
        if (check_lv(tcw, tsp, lv, what)) indep_level(tcw, tsp, lv, what);
    return took;
}

static void fill_random(void) {
    for (u32 i = 0; i < VRAM_SIZE; i += 4) {
        u32 r = rnd();
        memcpy(g_vram + i, &r, 4);
    }
    memset(g_vram + 0x100000, 0, 0x40000); /* flat areas */
    memset(g_vram + 0x200000, 0xFF, 0x40000);
    for (u32 i = 0x300000; i < 0x340000; i += 2) { u16 v = (u16)(i >> 7); memcpy(g_vram + i, &v, 2); }
}

/* ---- 1. every 16-bit value -------------------------------------------------------- */

static void test_values(void) {
    u64 t0 = g_textures, f0 = g_fail;
    set_stride_reg(0);
    for (u32 i = 0; i < 65536; i++) { u16 v = (u16)i; memcpy(g_vram + 0x10000 + i * 2, &v, 2); }
    for (u32 fmt = 0; fmt < 3; fmt++) {
        check_one(make_tcw(fmt, 0, 0x10000), tsp_size(5, 5), "values/twiddled");
        check_one(make_tcw(fmt, 4, 0x10000), tsp_size(5, 5), "values/scan");
        for (u32 cb = 0; cb < 64; cb++) { /* codebook: values 1024 cb .. 1024 cb + 1023; 64x64 indices use every code */
            for (u32 k = 0; k < 1024; k++) { u16 v = (u16)(cb * 1024 + k); memcpy(g_vram + 0x40000 + k * 2, &v, 2); }
            for (u32 k = 0; k < 1024; k++) g_vram[0x40000 + 2048 + k] = (u8)(k * 37 + cb);
            check_one(make_tcw(fmt, 2, 0x40000), tsp_size(3, 3), "values/vq");
        }
    }
    printf("1. every 16-bit value, 1555/565/4444, twiddled, scan and VQ: %llu textures, %llu mismatches\n",
           (unsigned long long)(g_textures - t0), (unsigned long long)(g_fail - f0));
}

/* ---- 2. formats, sizes, layouts, strides, addresses -------------------------------- */

static u32 junk_bits(u32 fmt, int kind) {
    /* TCW bits the decode of this format and kind does not read: palette selector (21-26) for 16-bit, the stride
     * select (25) for twiddled and VQ, the scan bit (26) for VQ */
    u32 j = 0;
    if (fmt <= 4 && kind < 4) j |= rnd() & (kind >= 2 ? 0x06000000u : 0x02000000u);
    return j;
}

static void test_layout(void) {
    fill_random();
    u64 t0 = g_textures, f0 = g_fail, r0 = g_refused;
    for (u32 fmt = 0; fmt < 8; fmt++)
        for (u32 lw = 0; lw < 8; lw++)
            for (u32 lh = 0; lh < 8; lh++)
                for (u32 variant = 0; variant < 37; variant++) { /* 0-4 kinds 0-4, 5.. stride select with TEXT_CONTROL stride variant-5 */
                    int kind = variant < 5 ? (int)variant : 5;
                    if (fmt > 2 && variant > 5 && (variant & 7)) continue; /* other formats: fewer strides */
                    u32 tc = kind == 5 ? variant - 5 : (rnd() & 31);
                    set_stride_reg(tc | (rnd() & ~31u & 0xFFFF00u)); /* other TEXT_CONTROL bits do not matter */
                    u32 tsp = tsp_size(lw, lh) | (rnd() & ~0x3Fu);
                    for (int a = 0; a < 5; a++) {
                        u32 addr;
                        if (a < 2) addr = rnd() & 0xFFFFF8u; /* 16 MB TCW range, wraps mod 8 MB */
                        else {
                            /* at the end: the last read lands exactly on, just past or well past VRAM's end */
                            TexInfo ti;
                            u32 probe = make_tcw(fmt, kind, 0);
                            tex_info(&g_frame, probe, tsp, &ti);
                            u32 span = ti.twiddled && !ti.vq ? ti.w * ti.h * 2 : ti.vq ? 2048 + ti.w * ti.h / 4 : ((ti.h - 1) * ti.stride + ti.w) * 2;
                            span += ti.addr;
                            addr = (VRAM_SIZE - span + (a == 3 ? 8 : a == 4 ? (rnd() & 0x7F8u) + 8 : 0)) & 0x7FFFF8u;
                            if (span > VRAM_SIZE) addr = rnd() & 0x7FFFF8u;
                            if (rnd() & 1) addr |= VRAM_SIZE; /* the same through the upper alias */
                        }
                        u32 tcw = make_tcw(fmt, kind, addr) | junk_bits(fmt, kind);
                        check_one(tcw, tsp, "layout");
                        g_kind[kind]++;
                    }
                }
    printf("2. formats 0-7, sizes 8..1024 x 8..1024, twiddled/mip/VQ/VQ mip/scan/stride 0..31, addresses: %llu textures"
           " taken, %llu refused (other formats, reads that wrap), %llu mismatches\n",
           (unsigned long long)(g_textures - t0), (unsigned long long)(g_refused - r0), (unsigned long long)(g_fail - f0));
}

/* ---- 3. random textures ---------------------------------------------------------- */

static void test_random(int rounds) {
    u64 t0 = g_textures, f0 = g_fail, r0 = g_refused;
    for (int r = 0; r < rounds; r++) {
        fill_random();
        /* repeated blocks and copies, as texture archives have */
        for (int k = 0; k < 64; k++) {
            u32 src = rnd() & 0x7FFFF8u, dst = rnd() & 0x7FFFF8u, len = (rnd() & 0x3FF8u) + 8;
            if (src + len <= VRAM_SIZE && dst + len <= VRAM_SIZE) memmove(g_vram + dst, g_vram + src, len);
        }
        for (int i = 0; i < 4000; i++) {
            u32 fmt = rnd() % 10;
            if (fmt > 7) fmt = rnd() % 3; /* mostly the 16-bit formats */
            int kind = (int)(rnd() % 6);
            u32 lw = rnd() % 8, lh = rnd() % 8;
            if (rnd() & 1) { lw = rnd() % 5; lh = rnd() % 5; } /* mostly small, as the game's */
            set_stride_reg(rnd());
            u32 tsp = tsp_size(lw, lh) | (rnd() & ~0x3Fu);
            u32 addr = rnd() & 0xFFFFF8u;
            if ((rnd() & 15) == 0) addr = (VRAM_SIZE - (rnd() & 0xFFFF8u)) & 0x7FFFF8u;
            check_one(make_tcw(fmt, kind, addr) | (rnd() & 0x06000000u & (kind < 4 ? ~0u : 0)), tsp, "random");
        }
    }
    printf("3. %d rounds of random textures: %llu taken, %llu refused, %llu mismatches\n", rounds,
           (unsigned long long)(g_textures - t0), (unsigned long long)(g_refused - r0), (unsigned long long)(g_fail - f0));
}

/* ---- 4. host time ---------------------------------------------------------------- */

static void test_time(void) {
    static const struct { u32 fmt; int kind; u32 lw, lh; const char *name; } k[] = {
        {1, 3, 6, 6, "565 VQ mip 512x512"}, {1, 1, 5, 5, "565 twiddled mip 256x256"}, {0, 4, 6, 5, "1555 scan 512x256"},
        {2, 0, 4, 4, "4444 twiddled 128x128"}, {0, 0, 4, 4, "1555 twiddled 128x128"}, {2, 2, 3, 3, "4444 VQ 64x64"},
    };
    fill_random();
    set_stride_reg(0);
    volatile u32 sink = 0;
    printf("4. host time per texel, generic decode + upload vs direct:\n");
    for (u32 i = 0; i < sizeof k / sizeof k[0]; i++) {
        u32 tcw = make_tcw(k[i].fmt, k[i].kind, 0x123400), tsp = tsp_size(k[i].lw, k[i].lh), w, h;
        tex_size(tcw, tsp, 0, &w, &h);
        double best_old = 1e9, best_new = 1e9;
        int reps = (int)(4000000u / (w * h)) + 1;
        for (int round = 0; round < 5; round++) {
            double t = now_s();
            for (int j = 0; j < reps; j++) ref_upload16(&g_frame, tcw, tsp, 0, g_ref);
            double to = (now_s() - t) / reps;
            t = now_s();
            for (int j = 0; j < reps; j++) sink += (u32)pvr_tex_decode_pica16(&g_frame, tcw, tsp, g_new);
            double tn = (now_s() - t) / reps;
            if (to < best_old) best_old = to;
            if (tn < best_new) best_new = tn;
        }
        printf("   %-26s old %.2f ns, new %.2f ns (%.1fx)\n", k[i].name, best_old * 1e9 / (w * h), best_new * 1e9 / (w * h),
               best_old / best_new);
    }
    (void)sink;
}

int main(int argc, char **argv) {
    int rounds = argc > 1 ? atoi(argv[1]) : 3;
    if (argc > 2) { /* the seed through a splitmix step: never the all-zero state xorshift stays in */
        u64 z = (u64)strtoull(argv[2], NULL, 0) + 0x9E3779B97F4A7C15ull;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        g_rng = (z ^ (z >> 31)) | 1;
    }
    g_vram = (u8 *)calloc(1, VRAM_SIZE);
    g_argb = (u32 *)malloc(MAXT * 4u);
    g_ref = (u16 *)malloc((MAXT + GUARD) * 2u);
    g_new = (u16 *)malloc((MAXT + GUARD) * 2u);
    if (!g_vram || !g_argb || !g_ref || !g_new) return 2;
    test_values();
    test_layout();
    test_random(rounds);
    printf("   kinds in part 2 (twiddled, mip, VQ, VQ mip, scan, stride select): %llu %llu %llu %llu %llu %llu\n",
           (unsigned long long)g_kind[0], (unsigned long long)g_kind[1], (unsigned long long)g_kind[2],
           (unsigned long long)g_kind[3], (unsigned long long)g_kind[4], (unsigned long long)g_kind[5]);
    printf("   mip levels: %llu lower levels compared (%llu texels), %llu levels against the independent PVR layout,"
           " %llu ranges checked\n", (unsigned long long)g_lv_levels, (unsigned long long)g_lv_texels,
           (unsigned long long)g_lv_indep, (unsigned long long)g_lv_ranges);
    if (!g_fail) test_time();
    printf("%s: %llu textures, %llu texels compared, %llu refused, %llu mismatches\n", g_fail ? "TEX16CHECK FAIL" : "TEX16CHECK OK",
           (unsigned long long)g_textures, (unsigned long long)g_texels, (unsigned long long)g_refused, (unsigned long long)g_fail);
    return g_fail ? 1 : 0;
}

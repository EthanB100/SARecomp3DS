/* Exactness and speed check of the 3DS movie texture path (host only).
 *
 * pvr_tex_decode_yuv_pica() (source/core/video/pvr_tex.c) decodes scan-order
 * YUV422 straight into the citro3d backend's texture layout. This compares
 * it, word for word, with the generic path it replaces there: pvr_tex_decode()
 * and the RGBA8 upload of get_tex() in source/platform/3ds/pvr_c3d.c (copied
 * below as ref_upload). Standalone, no game data needed:
 *   clang -O2 -g -std=c11 -Isource tests/yuv_tex_check.c -o build/hostq/yuvcheck.exe
 *   build/hostq/yuvcheck.exe [vram.bin tcw tsp text_control]...
 *
 *  1. The portable uqadd8/uqsub8 (the host stand-ins for the ARMv6
 *     instructions) against their per-byte definition: every byte pair in
 *     every lane, over random other lanes.
 *  2. Every (Y, U, V): 16 textures of 1024x1024 hold each (U, V) with all 256
 *     Y values, once with different chroma on the two rows of every 2x2 block
 *     and once with it repeated (the 420 case, where the terms are shared).
 *     Then pvr_tex_yuv_selftest(), the check that a 3DS build with
 *     -DPVR_YUV_SELFTEST runs at init on the ARMv6 code (logged as
 *     "c3d: yuv selftest: ..."), must find no difference here either.
 *  3. Layout: random VRAM, every power-of-two size 8..1024 x 8..1024, plain,
 *     mipmapped, stride select with every TEXT_CONTROL stride (32..992), random
 *     addresses and addresses at the end of VRAM. A texture whose reads would
 *     wrap around VRAM must be refused (return 0); twiddled and VQ ones too.
 *  4. Each VRAM dump given (8 MB, e.g. taken at a movie frame) with the texture
 *     words the game used: exactness, the 2x2 blocks whose chroma is shared,
 *     and the host time per picture of the old path (content hash, decode,
 *     upload) and the new one.
 *  5. pvr_tex_decode_yuv_pica_part(): for every size, plain, mipmapped, stride
 *     320 (the movies) and random strides, and column and row counts around
 *     the tile edges and the movie picture's (320, 448): the texels of the
 *     region rounded up to whole tiles equal the full decode's, every other
 *     word is left as it was.
 * Exit code 0 when everything matches. */
#define PVR_YUV_SELFTEST
#include "../source/core/video/pvr_tex.c"

#include <stdio.h>
#include <stdlib.h>
#include <time.h>

u8 *g_vram;
u8 g_vram_dirty[VRAM_SIZE >> 12];

/* ---- the generic path, as get_tex()/tex_upload() run it for a YUV texture ---- */

static inline u32 morton(u32 x, u32 y) {
    return (x & 1) | ((y & 1) << 1) | ((x & 2) << 1) | ((y & 2) << 2) | ((x & 4) << 2) | ((y & 4) << 3);
}
static inline u32 tile_offset(u32 x, u32 y, u32 w, u32 h) {
    y = h - 1 - y;
    return ((y >> 3) * (w >> 3) + (x >> 3)) * 64 + morton(x & 7, y & 7);
}

static u32 *g_argb;

static void tex_size(u32 tcw, u32 tsp, u32 *w, u32 *h) {
    *w = (u32)pvr_tex_w(tsp);
    *h = (u32)pvr_tex_h(tsp);
    if ((tcw >> 31) & 1) *h = *w;
}

static void ref_upload(const PvrFrame *f, u32 tcw, u32 tsp, u32 *dst) {
    u32 w, h;
    tex_size(tcw, tsp, &w, &h);
    if (!pvr_tex_decode(f, tcw, tsp, g_argb)) memset(g_argb, 0xFF, (size_t)w * h * 4);
    for (u32 y = 0; y < h; y++)
        for (u32 x = 0; x < w; x++) {
            u32 c = g_argb[y * w + x];
            dst[tile_offset(x, y, w, h)] = (c << 8) | (c >> 24);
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

static PvrFrame g_frame;
static u32 *g_ref, *g_new;
static u64 g_fail, g_words, g_textures, g_refused;

static void set_stride_reg(u32 text_control) { PVR_REG(&g_frame, 0x005F80E4u) = text_control; }

static u32 tcw_yuv(u32 addr, int stride_sel, int mip) {
    return (mip ? 0x80000000u : 0) | (3u << 27) | (1u << 26) | (stride_sel ? 1u << 25 : 0) | ((addr >> 3) & 0x1FFFFFu);
}
static u32 tsp_size(u32 lw, u32 lh) { return (lw << 3) | lh; } /* w = 8 << lw, h = 8 << lh */

/* Compare both paths on one texture; returns 1 if the new path took it. */
static int check_one(u32 tcw, u32 tsp, const char *what) {
    u32 w, h;
    tex_size(tcw, tsp, &w, &h);
    size_t n = (size_t)w * h;
    for (size_t i = 0; i < n; i++) g_new[i] = 0xA5A5A5A5u ^ (u32)i;
    if (!pvr_tex_decode_yuv_pica(&g_frame, tcw, tsp, g_new)) return 0;
    ref_upload(&g_frame, tcw, tsp, g_ref);
    g_textures++;
    g_words += n;
    for (size_t i = 0; i < n; i++)
        if (g_new[i] != g_ref[i]) {
            if (g_fail++ < 10)
                printf("MISMATCH %s: tcw %08X tsp %08X tc %08X word %zu: new %08X ref %08X\n", what, tcw, tsp,
                       PVR_REG(&g_frame, 0x005F80E4u), i, g_new[i], g_ref[i]);
        }
    return 1;
}

/* ---- 1. the byte-saturating helpers -------------------------------------------- */

static void test_simd(void) {
    u64 bad = 0, n = 0;
    for (int lane = 0; lane < 4; lane++)
        for (u32 a = 0; a < 256; a++)
            for (u32 b = 0; b < 256; b++)
                for (int k = 0; k < 4; k++) {
                    u32 ra = rnd(), rb = rnd();
                    u32 sh = (u32)lane * 8;
                    u32 A = (ra & ~(0xFFu << sh)) | (a << sh), B = (rb & ~(0xFFu << sh)) | (b << sh);
                    u32 add = 0, sub = 0;
                    for (int l = 0; l < 4; l++) {
                        u32 x = (A >> (l * 8)) & 0xFF, y = (B >> (l * 8)) & 0xFF;
                        add |= (x + y > 255 ? 255 : x + y) << (l * 8);
                        sub |= (x > y ? x - y : 0) << (l * 8);
                    }
                    if (yuv_uqadd8(A, B) != add || yuv_uqsub8(A, B) != sub) {
                        if (bad++ < 5) printf("MISMATCH simd %08X %08X: add %08X/%08X sub %08X/%08X\n", A, B,
                                              yuv_uqadd8(A, B), add, yuv_uqsub8(A, B), sub);
                    }
                    n++;
                }
    printf("1. uqadd8/uqsub8 model: %llu operand pairs, %llu mismatches\n", (unsigned long long)n,
           (unsigned long long)bad);
    g_fail += bad;
}

/* ---- 2. every (Y, U, V) ----------------------------------------------------------- */

static void test_all_yuv(void) {
    const u32 W = 1024, H = 1024;
    u32 tcw = tcw_yuv(0, 0, 0), tsp = tsp_size(7, 7);
    set_stride_reg(0);
    u64 t0 = g_textures, w0 = g_words, f0 = g_fail;
    for (int layout = 0; layout < 2; layout++)
        for (u32 T = 0; T < 16; T++) {
            /* 4096 (U, V) per texture: U = 16T + c / 256, V = c % 256 */
            for (u32 y = 0; y < H; y++)
                for (u32 p = 0; p < W / 2; p++) {
                    u32 c, y0, y1;
                    if (layout == 0) { /* pairs in order: rows of a 2x2 block differ in chroma */
                        u32 i = y * (W / 2) + p;
                        c = i >> 7;
                        y0 = (i & 127) * 2;
                        y1 = y0 + 1;
                    } else { /* image rows 2j, 2j+1 share chroma per pair column (420) */
                        u32 b = (y >> 1) * (W / 2) + p;
                        c = b >> 6;
                        y0 = (b & 63) * 4 + (y & 1) * 2;
                        y1 = y0 + 1;
                    }
                    u32 U = 16 * T + (c >> 8), V = c & 255;
                    u32 word = U | (y0 << 8) | (V << 16) | (y1 << 24);
                    memcpy(g_vram + (y * W + p * 2) * 2, &word, 4);
                }
            if (!check_one(tcw, tsp, layout ? "all-yuv/shared" : "all-yuv/separate")) {
                printf("MISMATCH all-yuv: texture refused\n");
                g_fail++;
            }
        }
    printf("2. every (Y, U, V), separate and shared chroma: %llu textures, %llu texels, %llu mismatches\n",
           (unsigned long long)(g_textures - t0), (unsigned long long)(g_words - w0), (unsigned long long)(g_fail - f0));
    u8 *sv = (u8 *)malloc(1u << 20);
    u32 bad = sv ? pvr_tex_yuv_selftest(sv, g_new, g_ref) : 1;
    free(sv);
    printf("   pvr_tex_yuv_selftest (the 3DS self-check): %u of 33554432 texels differ\n", bad);
    g_fail += bad;
}

/* ---- 3. sizes, strides, mipmaps, addresses --------------------------------------- */

static void test_layout(void) {
    for (u32 i = 0; i < VRAM_SIZE; i += 4) {
        u32 r = rnd();
        memcpy(g_vram + i, &r, 4);
    }
    /* some flat areas, as in letterboxed pictures */
    memset(g_vram + 0x100000, 0, 0x40000);
    memset(g_vram + 0x200000, 0x80, 0x40000);
    u64 t0 = g_textures, w0 = g_words, f0 = g_fail, r0 = g_refused, wrap_bad = 0;
    for (u32 lw = 0; lw < 8; lw++)
        for (u32 lh = 0; lh < 8; lh++)
            for (u32 variant = 0; variant < 33; variant++) { /* 0 plain, 1 mipmapped, 2.. stride 32 * (variant - 1) */
                int mip = variant == 1, ssel = variant >= 2;
                if (mip && lh != lw) continue; /* h follows w */
                u32 tc = ssel ? variant - 1 : (rnd() & 31);
                set_stride_reg(tc | (rnd() & ~31u & 0xFFFF00u)); /* other TEXT_CONTROL bits do not matter */
                u32 tsp = tsp_size(lw, lh) | (rnd() & ~0x3Fu);
                for (int a = 0; a < 4; a++) {
                    u32 addr;
                    if (a < 2) addr = rnd() & 0xFFFFF8u; /* 16 MB address space, wraps mod 8 MB */
                    else {
                        /* right at the end: the last read lands exactly on or just past VRAM's end */
                        TexInfo ti;
                        u32 probe = tcw_yuv(0, ssel, mip);
                        tex_info(&g_frame, probe, tsp, &ti);
                        u32 span = ((ti.h - 1) * ti.stride + ti.w) * 2 + ti.addr;
                        addr = (VRAM_SIZE - span + (a == 3 ? 8 : 0)) & 0x7FFFF8u;
                        if (span > VRAM_SIZE) addr = rnd() & 0x7FFFF8u;
                    }
                    u32 tcw = tcw_yuv(addr, ssel, mip);
                    TexInfo ti;
                    tex_info(&g_frame, tcw, tsp, &ti);
                    int wraps = (ti.addr & (VRAM_SIZE - 1)) + ((ti.h - 1) * ti.stride + ti.w) * 2 > VRAM_SIZE;
                    int took = check_one(tcw, tsp, "layout");
                    if (took == wraps) {
                        if (wrap_bad++ < 5) printf("MISMATCH layout: tcw %08X tsp %08X took %d wraps %d\n", tcw, tsp, took, wraps);
                    }
                    if (!took) g_refused++;
                }
            }
    /* not this path: twiddled (scan bit clear) and VQ YUV, other formats */
    u32 others[] = {(3u << 27) | 0x1000u, (3u << 27) | (1u << 26) | (1u << 30) | 0x1000u, (1u << 27) | (1u << 26) | 0x1000u};
    for (u32 i = 0; i < 3; i++)
        if (pvr_tex_decode_yuv_pica(&g_frame, others[i], tsp_size(3, 3), g_new)) {
            printf("MISMATCH layout: tcw %08X taken\n", others[i]);
            wrap_bad++;
        }
    g_fail += wrap_bad;
    printf("3. sizes 8..1024, plain/mipmap/stride 32..992, addresses: %llu textures, %llu texels, %llu refused (reads wrap), %llu mismatches\n",
           (unsigned long long)(g_textures - t0), (unsigned long long)(g_words - w0),
           (unsigned long long)(g_refused - r0), (unsigned long long)(g_fail - f0));
}

/* ---- 5. the partial decode (pvr_tex_decode_yuv_pica_part) ------------------------- */

/* Columns [0, cols) and image rows [0, rows), rounded up to whole tiles, must hold the full decode's words
 * and every other word must stay as it was. */
static void test_part(void) {
    for (u32 i = 0; i < VRAM_SIZE; i += 4) {
        u32 r = rnd();
        memcpy(g_vram + i, &r, 4);
    }
    u64 f0 = g_fail, n0 = 0, words = 0;
    static const u32 vals[] = {0, 1, 7, 8, 9, 16, 63, 64, 320, 321, 327, 328, 329, 448, 449, 456, 457, 511, 512, 513,
                               1023, 1024, 4096, 0xFFFFFFFFu};
    for (u32 lw = 0; lw < 8; lw++)
        for (u32 lh = 0; lh < 8; lh++)
            for (u32 variant = 0; variant < 4; variant++) { /* 0 plain, 1 stride 320 (the movies), 2 random stride, 3 mip */
                int mip = variant == 3, ssel = variant == 1 || variant == 2;
                if (mip && lh != lw) continue;
                set_stride_reg(variant == 1 ? 10 : (rnd() & 31));
                u32 tsp = tsp_size(lw, lh);
                u32 tcw = tcw_yuv(rnd() & 0x3FFFF8u, ssel, mip);
                u32 w, h;
                tex_size(tcw, tsp, &w, &h);
                if (!pvr_tex_decode_yuv_pica(&g_frame, tcw, tsp, g_ref)) continue;
                const u32 nv = sizeof(vals) / sizeof(vals[0]);
                for (u32 a = 0; a < nv + 4; a++)
                    for (u32 b = 0; b < nv + 4; b++) {
                        if ((lw + lh) > 10 && (a % 3 || b % 3)) continue; /* fewer pairs on the big ones */
                        u32 cols = a < nv ? vals[a] : rnd() % (w + 9), rows = b < nv ? vals[b] : rnd() % (h + 9);
                        size_t n = (size_t)w * h;
                        for (size_t i = 0; i < n; i++) g_new[i] = 0x5A5A5A5Au ^ (u32)(i * 2654435761u);
                        if (!pvr_tex_decode_yuv_pica_part(&g_frame, tcw, tsp, g_new, cols, rows)) {
                            if (g_fail++ < 10) printf("MISMATCH part: tcw %08X tsp %08X refused\n", tcw, tsp);
                            continue;
                        }
                        u32 wc = cols >= w ? w : (cols + 7) & ~7u, wr = rows >= h ? h : (rows + 7) & ~7u;
                        if (wc > w) wc = w;
                        if (wr > h) wr = h;
                        n0++;
                        for (u32 y = 0; y < h; y++)
                            for (u32 x = 0; x < w; x++) {
                                const u32 o = tile_offset(x, y, w, h);
                                const int in = x < wc && y < wr;
                                const u32 want = in ? g_ref[o] : 0x5A5A5A5Au ^ (u32)(o * 2654435761u);
                                words++;
                                if (g_new[o] != want && g_fail++ < 10)
                                    printf("MISMATCH part: tcw %08X tsp %08X tc %08X cols %u rows %u texel %u,%u (%s)\n",
                                           tcw, tsp, PVR_REG(&g_frame, 0x005F80E4u), cols, rows, x, y,
                                           in ? "inside" : "outside written");
                            }
                    }
            }
    printf("5. partial decode: %llu (texture, columns, rows) cases, %llu texels, %llu mismatches\n",
           (unsigned long long)n0, (unsigned long long)words, (unsigned long long)(g_fail - f0));
}

/* ---- 4. VRAM dumps ---------------------------------------------------------------- */

static void test_dump(const char *path, u32 tcw, u32 tsp, u32 tc) {
    FILE *fp = fopen(path, "rb");
    if (!fp || fread(g_vram, 1, VRAM_SIZE, fp) != VRAM_SIZE) {
        printf("cannot read %s\n", path);
        g_fail++;
        if (fp) fclose(fp);
        return;
    }
    fclose(fp);
    set_stride_reg(tc);
    u64 f0 = g_fail;
    if (!check_one(tcw, tsp, path)) {
        printf("MISMATCH %s: refused\n", path);
        g_fail++;
        return;
    }
    TexInfo ti;
    tex_info(&g_frame, tcw, tsp, &ti);
    /* 2x2 blocks the converter computes, and how many share their chroma */
    u32 conv = ti.stride < ti.w ? ti.stride : ti.w, shared = 0, blocks = 0;
    const u8 *src = g_vram + (ti.addr & (VRAM_SIZE - 1));
    for (u32 m = 0; m < ti.h; m += 2)
        for (u32 x = 0; x < (m ? conv : ti.w); x += 2) {
            u32 lo = ld32(src + ((ti.h - 1 - m) * ti.stride + x) * 2), hi = ld32(src + ((ti.h - 2 - m) * ti.stride + x) * 2);
            blocks++;
            shared += !((lo ^ hi) & 0x00FF00FFu);
        }
    /* time: best of several rounds of 20 pictures each */
    double best_old = 1e9, best_hash = 1e9, best_new = 1e9;
    volatile u32 sink = 0;
    for (int round = 0; round < 5; round++) {
        double t = now_s();
        for (int i = 0; i < 20; i++) sink += pvr_tex_hash(&g_frame, tcw, tsp);
        double th = (now_s() - t) / 20;
        t = now_s();
        for (int i = 0; i < 20; i++) ref_upload(&g_frame, tcw, tsp, g_ref);
        double to = (now_s() - t) / 20;
        t = now_s();
        for (int i = 0; i < 20; i++) pvr_tex_decode_yuv_pica(&g_frame, tcw, tsp, g_new);
        double tn = (now_s() - t) / 20;
        if (th < best_hash) best_hash = th;
        if (to < best_old) best_old = to;
        if (tn < best_new) best_new = tn;
    }
    (void)sink;
    printf("4. %s: %ux%u stride %u, %u texels, %llu mismatches; 2x2 blocks converted %u (%.1f%% share chroma), copied texels %u\n",
           path, ti.w, ti.h, ti.stride, ti.w * ti.h, (unsigned long long)(g_fail - f0), blocks,
           100.0 * shared / (blocks ? blocks : 1), ti.w * ti.h - blocks * 4);
    printf("   host time per picture: old %.3f ms (hash %.3f + decode/upload %.3f), new %.3f ms (%.1fx)\n",
           (best_hash + best_old) * 1e3, best_hash * 1e3, best_old * 1e3, best_new * 1e3,
           (best_hash + best_old) / best_new);
}

int main(int argc, char **argv) {
    g_vram = (u8 *)calloc(1, VRAM_SIZE);
    g_argb = (u32 *)malloc(1024u * 1024u * 4u);
    g_ref = (u32 *)malloc(1024u * 1024u * 4u);
    g_new = (u32 *)malloc(1024u * 1024u * 4u);
    if (!g_vram || !g_argb || !g_ref || !g_new) return 2;
    if (argc < 2 || strcmp(argv[1], "--dumps-only") != 0) {
        test_simd();
        test_all_yuv();
        test_layout();
        test_part();
    }
    for (int i = (argc > 1 && strcmp(argv[1], "--dumps-only") == 0) ? 2 : 1; i + 3 < argc; i += 4)
        test_dump(argv[i], (u32)strtoul(argv[i + 1], NULL, 16), (u32)strtoul(argv[i + 2], NULL, 16),
                  (u32)strtoul(argv[i + 3], NULL, 16));
    printf("%s: %llu textures, %llu texels compared, %llu mismatches\n", g_fail ? "YUVCHECK FAIL" : "YUVCHECK OK",
           (unsigned long long)g_textures, (unsigned long long)g_words, (unsigned long long)g_fail);
    return g_fail ? 1 : 0;
}

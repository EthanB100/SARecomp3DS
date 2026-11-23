/* SA_TEXSTATS=1: the 3DS renderer's texture cache replayed on the host (pvr_c3d.c get_tex / frame_clobbered:
 * 1024 slots, the least recently used one is the victim, VRAM page write epochs, then the content by the per-page
 * signatures of pvr_tex.c, pvr_texv_validate), to count what it would have to redo, once per render over the
 * frame's polygons (not only the textures pvr_soft.c reaches).
 * Also the 3DS's tex_hold rule (frame_clobbered): a render is held, dropped so the previous picture stays, when
 * it is the 1st or 2nd in a row that has at least SA_TEXSTATS_PAGES (default 64, TEX_HOLD_PAGES) dirty VRAM pages
 * and at least SA_TEXSTATS_THRESH (default 4, TEX_HOLD_MIN) cached textures whose VRAM content changed
 * (pvr_texv_dirty). A held render validates none of its textures (the 3DS returns before get_tex), so the cache
 * follows the 3DS's. The rasteriser still draws every frame; SA_TEXSTATS_ONLY=1 skips the drawing (the replay is
 * then fast and its checkpoints are the same). One "texhold:" line per render with a nonzero count or 9 or more
 * dirty pages, totals at exit; at exit also the "mipuse:" lines (what the game asks of the mip machinery) and the
 * "texkind:" lines (the decodes and their texels by format and layout; play3b and az-0001: the YUV movie pictures
 * and 1555/565/4444 only). Build the runner with -DPVR_TEXV_STATS for the work counters. tests/texpg_check.c
 * checks the verdicts against the truth on random data. */
#include "core/video/ta.h"
#include "core/hw/mem.h"
#include "core/hw/dc_hw.h"
#include "core/game/pvr_hud.h"
#include "host_env.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TS_N 1024
#define TS_HASH 2048

typedef struct {
    u32 tcw, sz, last_used, probe;
    int valid;
    short hnext;
    TexValid v;
} TsEnt;

static struct {
    u64 calls, early, uses;                 /* get_tex calls (a texture other than the polygon before's), repeats in a render, first uses */
    u64 newslot, decodes;
    u64 clob, clob_words;                   /* pre-pass runs: textures counted as changed, words hashed (PVR_TEXV_STATS) */
} g_tc;
int g_texstats = -1;       /* -1 not read yet, 0 off, 1 on (SA_TEXSTATS) */
static u32 g_epoch[VRAM_SIZE >> 12];
static TsEnt g_ts[TS_N];
static short g_ts_head[TS_HASH];
static u32 g_ts_use, g_ts_stamp, g_ts_thresh = 4, g_ts_hold, g_ts_pmin = 64;
static u32 g_ts_frames;
/* totals for the exit line */
static u32 g_tt_renders, g_tt_dirty, g_tt_pre, g_tt_held, g_tt_pre_polys, g_tt_pre_polys_ee;
static u32 g_ts_ndist;  /* cached textures the last pre-pass looked at */
static u64 g_tt_checked, g_tt_pages; /* ... in total, and the VRAM pages they read */
static u32 g_tt_hist[18]; /* dirty renders by count (the last: 17 and more) */
static u32 g_tt_dhist[12]; /* renders by dirty pages: 0, 1, 2, 3, 4, 5-8, 9-16, 17-32, 33-64, 65-128, 129-256, more */
#ifdef PVR_TEXV_STATS
static u32 g_whist[2][6]; /* [render decoded something][words hashed: 0, <1K, <4K, <16K, <64K, more] */
static u64 g_wmax, g_wsum[2]; /* peak words in a render; total words over renders without / with a decode */
#endif
/* decodes by kind: key = format | VQ << 3 | twiddled << 4 | stride select << 5 | mipmapped << 6 */
static u64 g_kind_dec[128], g_kind_texels[128];

static u32 ts_kind(u32 tcw) {
    u32 fmt = (tcw >> 27) & 7, vq = (tcw >> 30) & 1, pal = fmt == 5 || fmt == 6;
    u32 tw = pal || vq || !((tcw >> 26) & 1);
    return fmt | vq << 3 | tw << 4 | ((!tw && ((tcw >> 25) & 1)) << 5) | ((tcw >> 31) << 6);
}

static inline u32 ts_bucket(u32 tcw, u32 sz) { return ((tcw ^ (sz << 26)) * 0x9E3779B1u) >> 21; }

static TsEnt *ts_find(u32 tcw, u32 sz) {
    for (int i = g_ts_head[ts_bucket(tcw, sz)]; i >= 0; i = g_ts[i].hnext)
        if (g_ts[i].valid && g_ts[i].tcw == tcw && g_ts[i].sz == sz) return &g_ts[i];
    return NULL;
}

#ifdef PVR_TEXV_STATS
static u64 new_words(void) { return (u64)g_texpg_words + g_texv_hash_words; }
#endif

static const char *g_trace_name;
static u32 g_trace_tcw;

/* pvr_c3d.c get_tex(): validate (and, if the contents changed, "re-decode") one texture of this render */
static void texstats_use(const PvrFrame *f, u32 tcw, u32 tsp) {
    u32 sz = tsp & 0x3F;
    int w = pvr_tex_w(tsp), h = pvr_tex_h(tsp);
    if ((tcw >> 31) & 1) h = w;
    if ((u32)w * (u32)h * 4u > 1024u * 512u * 4u) return;
    TsEnt *e = ts_find(tcw, sz);
    g_tc.calls++;
    if (e && e->last_used == g_ts_use) { g_tc.early++; return; }
    g_tc.uses++;
    int dn, isnew = !e;
    if (e) {
        e->last_used = g_ts_use;
        dn = pvr_texv_validate(&e->v, f, tcw, tsp, g_epoch); /* the verdict the 3DS takes */
    } else {
        TsEnt *v = NULL;
        for (int i = 0; i < TS_N; i++)
            if (!g_ts[i].valid) { v = &g_ts[i]; break; }
        if (!v) {
            v = &g_ts[0];
            for (int i = 1; i < TS_N; i++)
                if (g_ts[i].last_used < v->last_used) v = &g_ts[i];
        }
        if (v->valid) { /* unlink the old key */
            short *pp = &g_ts_head[ts_bucket(v->tcw, v->sz)];
            while (*pp != (short)(v - g_ts)) pp = &g_ts[*pp].hnext;
            *pp = v->hnext;
        }
        v->valid = 1;
        v->tcw = tcw;
        v->sz = sz;
        v->last_used = g_ts_use;
        v->probe = 0;
        v->hnext = g_ts_head[ts_bucket(tcw, sz)];
        g_ts_head[ts_bucket(tcw, sz)] = (short)(v - g_ts);
        pvr_texv_fresh(&v->v, f, tcw, tsp, g_epoch);
        dn = 1;
        g_tc.newslot++;
    }
    if (dn) { u32 k = ts_kind(tcw); g_kind_dec[k]++; g_kind_texels[k] += (u64)w * (u32)h; }
    g_tc.decodes += dn;
    if (g_trace_tcw && g_trace_tcw == tcw)
        printf("texv-trace: field %u render %u tcw %08X tsp %08X %s decode %d\n", (unsigned)dc_stats()->frames,
               f->frame_id, tcw, tsp, isnew ? "new" : "found", dn);
}

/* pvr_c3d.c frame_clobbered(): the cached textures this frame draws whose VRAM content changed under the
 * cache entry. No state is changed. Counted over all of the frame (the 3DS stops at the threshold: *ee_polys
 * is the polygons it walks); pre: the 3DS runs this pre-pass for this render (its work goes into the totals).
 * keys: the first few, for the line. */
static u32 ts_clobbered(const PvrFrame *f, char *keys, size_t kcap, u32 *ee_polys, int pre) {
    u32 np = pvr_frame_npolys(f), cnt = 0, last_tcw = 0, last_sz = 0xFFFFFFFFu;
    int ee_done = 0;
    size_t kn = 0;
    g_ts_stamp++;
    g_ts_ndist = 0;
    keys[0] = 0;
    *ee_polys = np;
    for (u32 pi = 0; pi < np; pi++) {
        const PvrPoly *pp = &f->polys[pi];
        if (!((pp->isp >> 25) & 1) || pvr_tex_yuv_scan(pp->tcw)) continue;
        u32 sz = pp->tsp & 0x3F;
        if (pp->tcw == last_tcw && sz == last_sz) continue;
        last_tcw = pp->tcw;
        last_sz = sz;
        TsEnt *e = ts_find(pp->tcw, sz);
        if (!e || e->probe == g_ts_stamp) continue;
        e->probe = g_ts_stamp;
        u32 start, len;
        pvr_tex_range(f, pp->tcw, pp->tsp, &start, &len);
        g_ts_ndist++;
        g_tt_pages += (len >> 12) + 1;
#ifdef PVR_TEXV_STATS
        u64 w0 = new_words();
#endif
        int ch = pvr_texv_dirty(&e->v, f, pp->tcw, pp->tsp, g_epoch);
#ifdef PVR_TEXV_STATS
        if (pre) g_tc.clob_words += new_words() - w0;
#endif
        if (!ch) continue;
        cnt++;
        if (pre) g_tc.clob++;
        if (kn + 16 < kcap && cnt <= 8) kn += (size_t)snprintf(keys + kn, kcap - kn, " %08X/%02X", pp->tcw, sz);
        if (cnt == g_ts_thresh && !ee_done) { ee_done = 1; *ee_polys = pi + 1; }
    }
    g_tt_checked += g_ts_ndist;
    return cnt;
}

/* The mip levels: what the game asks of the PVR's mip machinery. Textured triangles drawn (non-held renders) and
 * polygons, by TCW bit 31 (mip-mapped), the TSP filter mode (bits 13-14: 0 point, 1 bilinear, 2/3 trilinear pass A/B),
 * the super-sample bit (12), the mip-map D adjust (bits 8-11) and the list (punch-through or not). "mipuse:" lines. */
static u64 g_mu_tris[512], g_mu_polys[512];
static inline u32 mu_bin(const PvrPoly *pp) {
    return ((pp->tcw >> 31) & 1) << 8 | ((pp->tsp >> 13) & 3) << 6 | ((pp->tsp >> 12) & 1) << 5 | ((pp->tsp >> 8) & 15) << 1 |
           (pp->list == PVR_LIST_PUNCH);
}

static void mipuse_summary(void) {
    u64 tt = 0, tm = 0;
    for (int k = 0; k < 512; k++) { tt += g_mu_tris[k]; if (k & 256) tm += g_mu_tris[k]; }
    printf("mipuse: textured triangles %llu, of them on mip-mapped textures %llu (%.1f%%)\n", (unsigned long long)tt,
           (unsigned long long)tm, 100.0 * tm / (tt ? tt : 1));
    for (int k = 0; k < 512; k++)
        if (g_mu_tris[k] || g_mu_polys[k])
            printf("mipuse: %s filter %d ss %d dadj %2d %s: triangles %llu (%.2f%%) polygons %llu\n", k & 256 ? "mip  " : "nomip",
                   (k >> 6) & 3, (k >> 5) & 1, (k >> 1) & 15, k & 1 ? "punch" : "other", (unsigned long long)g_mu_tris[k],
                   100.0 * g_mu_tris[k] / (tt ? tt : 1), (unsigned long long)g_mu_polys[k]);
}

static void texstats_summary(void) {
    mipuse_summary();
    double r = g_tt_renders ? (double)g_tt_renders : 1.0;
    printf("texv: renders %u; get_tex calls %llu (%.1f per render; repeats of a texture already seen in the render %llu = %.1f per render),"
           " first uses %llu (%.1f per render), new cache entries %llu, decodes %llu\n",
           g_tt_renders, (unsigned long long)g_tc.calls, g_tc.calls / r, (unsigned long long)g_tc.early, g_tc.early / r,
           (unsigned long long)g_tc.uses, g_tc.uses / r, (unsigned long long)g_tc.newslot, (unsigned long long)g_tc.decodes);
#ifdef PVR_TEXV_STATS
    printf("texv: page signatures: pages looked at %u (%.1f per render), pages hashed %u, words hashed %u in pages + %u whole-texture"
           " (%.1f per render); whole-texture signature pages %u, palette entries %u\n",
           g_texpg_pages_seen, g_texpg_pages_seen / r, g_texpg_pages_hashed, g_texpg_words, g_texv_hash_words, new_words() / r,
           g_texv_sig_pages, g_texv_pal_entries);
    printf("texv: pool blocks at most in use (4, 16, 64, 256 pages): %u %u %u %u; attach failures (textures without a block): %u\n",
           g_texpg_peak[0], g_texpg_peak[1], g_texpg_peak[2], g_texpg_peak[3], g_texpg_attach_fail);
    printf("texv: pre-pass: textures counted as changed %llu, words hashed %llu\n", (unsigned long long)g_tc.clob,
           (unsigned long long)g_tc.clob_words);
    printf("texv: renders by words hashed in get_tex 0 / <1K / <4K / <16K / <64K / more, without and with a decode:");
    for (int d = 0; d < 2; d++) {
        printf(d ? " |" : "");
        for (int k = 0; k < 6; k++) printf(" %u", g_whist[d][k]);
    }
    printf("  (peak %llu words; total %llu without a decode, %llu with)\n", (unsigned long long)g_wmax,
           (unsigned long long)g_wsum[0], (unsigned long long)g_wsum[1]);
#endif
    printf("texhold: totals: renders %u, with dirty pages %u, pre-pass runs %u (polygons walked %u, with the threshold's"
           " early exit %u; cached textures looked at %llu, their VRAM pages %llu), held %u (threshold %u)\n",
           g_tt_renders, g_tt_dirty, g_tt_pre, g_tt_pre_polys, g_tt_pre_polys_ee, (unsigned long long)g_tt_checked,
           (unsigned long long)g_tt_pages, g_tt_held, g_ts_thresh);
    {
        static const char *fn[8] = {"1555", "565", "4444", "yuv", "bump", "pal4", "pal8", "fmt7"};
        u64 td = 0, tt = 0;
        for (int k = 0; k < 128; k++) { td += g_kind_dec[k]; tt += g_kind_texels[k]; }
        printf("texkind: decodes %llu, texels %llu; by kind, the most texels first:\n", (unsigned long long)td, (unsigned long long)tt);
        for (int n = 0; n < 128; n++) {
            int best = -1;
            for (int k = 0; k < 128; k++)
                if (g_kind_dec[k] && (best < 0 || g_kind_texels[k] > g_kind_texels[best])) best = k;
            if (best < 0) break;
            printf("texkind: %-4s %s%s%s%s decodes %llu (%.1f%%) texels %llu (%.1f%%)\n", fn[best & 7], best & 8 ? "vq " : "",
                   best & 16 ? "twiddled" : "scan", best & 32 ? " strided" : "", best & 64 ? " mip" : "",
                   (unsigned long long)g_kind_dec[best], 100.0 * g_kind_dec[best] / (td ? td : 1),
                   (unsigned long long)g_kind_texels[best], 100.0 * g_kind_texels[best] / (tt ? tt : 1));
            g_kind_dec[best] = 0;
        }
    }
    printf("texhold: renders by dirty pages (0 1 2 3 4 5-8 9-16 17-32 33-64 65-128 129-256 more):");
    for (int i = 0; i < 12; i++) printf(" %u", g_tt_dhist[i]);
    printf("\n");
    printf("texhold: dirty renders by count:");
    for (int i = 0; i < 18; i++) printf(" %d%s:%u", i, i == 17 ? "+" : "", g_tt_hist[i]);
    printf("\n");
    fflush(stdout);
}

/* SA_TEXSTATS_SHADOW=N: for the first N renders, a VRAM page whose bytes changed since the last render while its
 * write flag was not set (a write that bypassed g_vram_dirty) is reported */
static void shadow_check(const PvrFrame *f) {
    static u8 *shadow;
    static long shadow_n = -1;
    if (shadow_n < 0) {
        const char *t = getenv("SA_TEXSTATS_SHADOW");
        shadow_n = t ? atol(t) : 0;
        if (shadow_n) shadow = (u8 *)calloc(1, VRAM_SIZE);
    }
    if (shadow_n <= 0 || !shadow) return;
    shadow_n--;
    for (u32 p = 0; p < (VRAM_SIZE >> 12); p++)
        if (memcmp(shadow + p * 4096, g_vram + p * 4096, 4096) && !g_vram_dirty[p]) {
            u32 first = 0;
            while (shadow[p * 4096 + first] == g_vram[p * 4096 + first]) first++;
            printf("texv: UNFLAGGED VRAM change field %u render %u page %03X (first byte %03X)\n", (unsigned)dc_stats()->frames,
                   f->frame_id, p, first);
        }
    memcpy(shadow, g_vram, VRAM_SIZE);
}

/* Every render: page epochs, the hold rule, then the textures of the polygons in draw order (as
 * render_gpu's loop) unless the render is held. */
void texstats_render(const PvrFrame *f) {
    if (g_texstats < 0) {
        g_texstats = env_on("SA_TEXSTATS");
        if (!g_texstats) return;
        memset(g_ts_head, 0xFF, sizeof g_ts_head);
        const char *t = getenv("SA_TEXSTATS_THRESH");
        if (t) g_ts_thresh = (u32)strtoul(t, NULL, 0);
        t = getenv("SA_TEXSTATS_PAGES"); /* the pre-pass runs from this many dirty pages on */
        if (t) g_ts_pmin = (u32)strtoul(t, NULL, 0);
        g_trace_name = getenv("SA_TEXSTATS_TRACE"); /* hex tcw: a line per use of that texture */
        if (g_trace_name) g_trace_tcw = (u32)strtoul(g_trace_name, NULL, 16);
        atexit(texstats_summary);
    }
    if (g_texstats <= 0) return;
    shadow_check(f);
    u32 dirty = 0;
    for (u32 p = 0; p < (VRAM_SIZE >> 12); p++)
        if (g_vram_dirty[p]) { g_vram_dirty[p] = 0; g_epoch[p]++; dirty++; }
    g_ts_frames++;
    g_ts_use++;
    g_tt_renders++;
    int held = 0;
    g_tt_dhist[dirty <= 4 ? dirty : dirty <= 8 ? 5 : dirty <= 16 ? 6 : dirty <= 32 ? 7 : dirty <= 64 ? 8 : dirty <= 128 ? 9 : dirty <= 256 ? 10 : 11]++;
    if (dirty) {
        char keys[160];
        u32 ee_polys;
        g_tt_dirty++;
        int pre = dirty >= g_ts_pmin && g_ts_hold < 2; /* the 3DS runs the pre-pass only then */
        u32 n = ts_clobbered(f, keys, sizeof keys, &ee_polys, pre);
        g_tt_hist[n > 17 ? 17 : n]++;
        if (pre) {
            g_tt_pre++;
            g_tt_pre_polys += pvr_frame_npolys(f);
            g_tt_pre_polys_ee += ee_polys;
        }
        if (pre && n >= g_ts_thresh) { held = 1; g_ts_hold++; g_tt_held++; }
        else g_ts_hold = 0;
        if (n || dirty >= 9) {
            printf("texhold: field %u render %u dirty_pages %u count %u of %u hold %u%s polys %u keys%s\n",
                   (unsigned)dc_stats()->frames, f->frame_id, dirty, n, g_ts_ndist, g_ts_hold, held ? " HELD" : "",
                   pvr_frame_npolys(f), keys);
            fflush(stdout);
        }
    } else g_ts_hold = 0;
    if (!held) {
        u32 total = f->n_opaque + f->n_punch + f->n_trans, cur = 0xFFFFFFFFu, last_tcw = 0, last_sz = 0;
        int have_last = 0;
#ifdef PVR_TEXV_STATS
        u64 nw0 = new_words(), dec0 = g_tc.decodes;
#endif
        for (u32 i = 0; i < total; i++) {
            u32 pi = f->tri_poly[f->order[i]];
            if ((f->polys[pi].isp >> 25) & 1) g_mu_tris[mu_bin(&f->polys[pi])]++;
            if (pi == cur) continue;
            cur = pi;
            const PvrPoly *pp = &f->polys[pi];
            if (!((pp->isp >> 25) & 1)) continue;
            g_mu_polys[mu_bin(pp)]++;
            if (have_last && pp->tcw == last_tcw && (pp->tsp & 0x3F) == last_sz) continue; /* the renderer keeps the last texture */
            have_last = 1;
            last_tcw = pp->tcw;
            last_sz = pp->tsp & 0x3F;
            texstats_use(f, pp->tcw, pp->tsp);
        }
#ifdef PVR_TEXV_STATS
        u64 w = new_words() - nw0;
        int decoded = g_tc.decodes != dec0;
        int k = w == 0 ? 0 : w < 1024 ? 1 : w < 4096 ? 2 : w < 16384 ? 3 : w < 65536 ? 4 : 5;
        g_whist[decoded][k]++;
        g_wsum[decoded] += w;
        if (w > g_wmax) g_wmax = w;
#endif
    }
}

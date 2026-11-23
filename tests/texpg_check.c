/* Exactness check of the texture cache's per-page content signatures (host only, no game data).
 *
 * The 3DS cache (source/platform/3ds/pvr_c3d.c get_tex / frame_clobbered) judges whether a cached texture
 * must be decoded again with pvr_texv_validate / pvr_texv_dirty (source/core/video/pvr_tex.c, TexValid / TexPg):
 * per VRAM page it reads, the page epoch last seen and the hash of the texture's bytes in that page. The
 * rule it replaces (ref_* below, copied from the earlier get_tex) took a sum of the page epochs and, when it
 * moved, the hash of the whole texture. Both must give the same answer ("decode again" or "reuse") at
 * every step. Standalone:
 *   clang -O2 -g -std=c11 -D_CRT_SECURE_NO_WARNINGS -Isource tests/texpg_check.c -o build/hostq/texpgcheck.exe
 *   build/hostq/texpgcheck.exe [steps] [seed]
 *
 * A random VRAM and up to 1,024 random textures (every format, VQ, twiddled and scan order, strided,
 * mipmapped, 8..1024 texels a side, addresses all over the 16 MB texture address space so reads wrap around
 * the end of VRAM, many over several pages, some over the 256-page block and many more than the pools
 * hold). Each step writes bytes at random places (inside a texture, on its first and last word and byte,
 * just outside it, the same value again, whole pages), moves the page epochs the way the cache does (one
 * more for each page written since the last step), now and then changes a palette entry, PAL_RAM_CTRL or
 * TEXT_CONTROL's stride, replaces a texture (fresh) and runs the verdict of a random subset of the
 * textures both ways. Also checks that the pool counters return to zero when everything is dropped. Exit
 * code 0 when every verdict agreed. */
#define PVR_TEXV_STATS
#include "../source/core/video/pvr_tex.c"

#include <stdio.h>
#include <stdlib.h>

u8 *g_vram;
u8 g_vram_dirty[VRAM_SIZE >> 12];

static u64 g_rng = 0x2545F4914F6CDD1Dull;
static u32 rnd(void) {
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 7;
    g_rng ^= g_rng << 17;
    return (u32)(g_rng >> 16);
}

static PvrFrame g_frame;
static u32 g_epoch[VRAM_SIZE >> 12];

/* ---- the earlier rule (pvr_c3d.c get_tex / frame_clobbered before the page signatures) ---- */
typedef struct { u32 vsig, hash, psig; } Ref;

static u32 ref_vsig(const PvrFrame *f, u32 tcw, u32 tsp) {
    u32 start, len;
    pvr_tex_range(f, tcw, tsp, &start, &len);
    u32 sig = 0;
    u32 p0 = (start & (VRAM_SIZE - 1)) >> 12, p1 = ((start + (len ? len : 1) - 1) & (VRAM_SIZE - 1)) >> 12;
    for (u32 p = p0;; p = (p + 1) & ((VRAM_SIZE >> 12) - 1)) {
        sig = sig * 31u + g_epoch[p] + p;
        if (p == p1) break;
    }
    return sig;
}
static u32 ref_psig(const PvrFrame *f, u32 tcw) {
    u32 fmt = (tcw >> 27) & 7;
    if (fmt != 5 && fmt != 6) return 0;
    u32 base = fmt == 5 ? ((tcw >> 21) & 0x3F) << 4 : ((tcw >> 25) & 3) << 8, n = fmt == 5 ? 16 : 256;
    u32 h = PVR_REG(f, 0x005F8108u) * 0x9E3779B9u;
    for (u32 i = 0; i < n; i++) h = (h ^ PVR_REG(f, 0x005F9000u + ((base + i) & 1023) * 4)) * 16777619u;
    return h;
}
static void ref_fresh(Ref *r, const PvrFrame *f, u32 tcw, u32 tsp) {
    r->vsig = ref_vsig(f, tcw, tsp);
    r->psig = ref_psig(f, tcw);
    r->hash = pvr_tex_yuv_scan(tcw) ? 0 : pvr_tex_hash(f, tcw, tsp & 0x3Fu);
}
static int ref_validate(Ref *r, const PvrFrame *f, u32 tcw, u32 tsp) {
    u32 vsig = ref_vsig(f, tcw, tsp), psig = ref_psig(f, tcw);
    if (r->vsig == vsig && r->psig == psig) return 0;
    int yuv = pvr_tex_yuv_scan(tcw);
    u32 hash = yuv ? 0 : pvr_tex_hash(f, tcw, tsp & 0x3Fu);
    r->vsig = vsig;
    r->psig = psig;
    if (!yuv && r->hash == hash) return 0;
    r->hash = hash;
    return 1;
}
static int ref_dirty(const Ref *r, const PvrFrame *f, u32 tcw, u32 tsp) {
    if (r->vsig == ref_vsig(f, tcw, tsp) && r->psig == ref_psig(f, tcw)) return 0;
    return pvr_tex_hash(f, tcw, tsp & 0x3Fu) != r->hash;
}

/* ---- the truth: what the decode reads, compared byte for byte (no hash) ----
 * A cached texture must be decoded again exactly when the words pvr_tex_hash() covers, the byte range itself
 * (TEXT_CONTROL's stride moves it) or, for a palette texture, PAL_RAM_CTRL or its entries differ from what the last decode
 * saw. The range comes from pvr_tex_range(), not from the code under test. */
typedef struct { u8 *data; u32 start, len, nbytes, palctrl, npal, pal[256]; } Truth;
static void truth_pal(const PvrFrame *f, u32 tcw, u32 *ctrl, u32 *n, u32 *pal) {
    u32 fmt = (tcw >> 27) & 7;
    *n = 0;
    *ctrl = 0;
    if (fmt != 5 && fmt != 6) return;
    u32 base = fmt == 5 ? ((tcw >> 21) & 0x3F) << 4 : ((tcw >> 25) & 3) << 8;
    *n = fmt == 5 ? 16 : 256;
    *ctrl = PVR_REG(f, 0x005F8108u);
    for (u32 i = 0; i < *n; i++) pal[i] = PVR_REG(f, 0x005F9000u + ((base + i) & 1023) * 4);
}
static void truth_save(Truth *t, const PvrFrame *f, u32 tcw, u32 tsp) {
    pvr_tex_range(f, tcw, tsp, &t->start, &t->len);
    u32 b0 = t->start & ~3u, b1 = (t->start + t->len + 3) & ~3u;
    t->nbytes = b1 - b0;
    t->data = (u8 *)realloc(t->data, t->nbytes);
    for (u32 i = 0; i < t->nbytes; i++) t->data[i] = g_vram[(b0 + i) & (VRAM_SIZE - 1)];
    truth_pal(f, tcw, &t->palctrl, &t->npal, t->pal);
}
static int truth_changed(const Truth *t, const PvrFrame *f, u32 tcw, u32 tsp) {
    u32 start, len;
    pvr_tex_range(f, tcw, tsp, &start, &len);
    if (start != t->start || len != t->len) return 1;
    u32 b0 = start & ~3u;
    for (u32 i = 0; i < t->nbytes; i++)
        if (t->data[i] != g_vram[(b0 + i) & (VRAM_SIZE - 1)]) return 1;
    u32 ctrl, n, pal[256];
    truth_pal(f, tcw, &ctrl, &n, pal);
    return ctrl != t->palctrl || n != t->npal || memcmp(pal, t->pal, n * 4) != 0;
}

/* ---- random textures ---- */
#define NTEX 1024
typedef struct { u32 tcw, tsp; int live; Ref ref; Truth truth; TexValid v; u32 s, len; } Ent;
static Ent g_ent[NTEX];

static void random_tex(u32 *tcw, u32 *tsp, int big) {
    u32 fmt = rnd() % 7, vq = rnd() % 10 == 0, mip = rnd() % 7 == 0, scan = rnd() & 1, strd = rnd() & 1;
    u32 lw = rnd() % (big ? 8 : 6), lh = rnd() % (big ? 8 : 6);
    u32 addr = (rnd() % 8 == 0 ? (0x800000u - (rnd() % 0x8000u) * 8u) : (rnd() & 0xFFFFF8u)) >> 3; /* 21 bits; near the end of VRAM often */
    u32 t = (addr & 0x1FFFFFu) | (fmt << 27) | (vq << 30) | (mip << 31) | (scan << 26);
    if (fmt == 5) t |= (rnd() & 0x3F) << 21;
    else if (fmt == 6) t |= (rnd() & 3) << 25;
    else t |= strd << 25;
    *tcw = t;
    *tsp = (lw << 3) | lh;
}

static void touch(u32 off, u32 len) {
    for (u32 i = 0; i < len; i++) g_vram[(off + i) & (VRAM_SIZE - 1)] = (u8)rnd();
    vram_mark(off, len);
}

static u64 g_cmp, g_fail, g_decodes, g_dirtycmp, g_old_wrong, g_old_extra, g_old_missed;

static void fail(const char *what, int step, int i, int a, int b) {
    if (g_fail++ < 20) printf("DIFFERENT %s step %d texture %d tcw %08X tsp %08X: reference %d, pages %d\n", what, step, i, g_ent[i].tcw, g_ent[i].tsp, a, b);
    if (g_fail == 1) { /* the first one in detail */
        const Truth *t = &g_ent[i].truth;
        u32 start, len;
        pvr_tex_range(&g_frame, g_ent[i].tcw, g_ent[i].tsp, &start, &len);
        printf("  truth range %X+%u, now %X+%u, TEXT_CONTROL %X\n", t->start, t->len, start, len, PVR_REG(&g_frame, 0x005F80E4u));
        u32 b0 = t->start & ~3u;
        for (u32 k = 0; k < t->nbytes; k++)
            if (t->data[k] != g_vram[(b0 + k) & (VRAM_SIZE - 1)]) {
                printf("  first differing byte at +%u (VRAM %06X, page %03X)\n", k, (b0 + k) & (VRAM_SIZE - 1), ((b0 + k) & (VRAM_SIZE - 1)) >> 12);
                break;
            }
        pvr_texpg_debug(&g_ent[i].v.pg, &g_frame, g_ent[i].tcw, g_ent[i].tsp, g_epoch, 8);
        for (u32 k = 0, shown = 0; k < t->nbytes / 4 && shown < 6; k++) { /* the words that differ */
            u32 w1, w2;
            memcpy(&w1, t->data + k * 4, 4);
            for (int q = 0; q < 4; q++) ((u8 *)&w2)[q] = g_vram[(b0 + k * 4 + q) & (VRAM_SIZE - 1)];
            if (w1 != w2) { printf("    word %u: saved %08X now %08X\n", k, w1, w2); shown++; }
        }
        printf("  legacy state: vram_sig %08X (now %08X), hash %08X (now %08X, ref's %08X)\n", g_ent[i].v.vram_sig,
               texv_vram_sig(&g_frame, g_ent[i].tcw, g_ent[i].tsp, g_epoch), g_ent[i].v.hash, pvr_tex_hash(&g_frame, g_ent[i].tcw, g_ent[i].tsp & 0x3Fu),
               g_ent[i].ref.hash);
    }
}

static void refresh(int i, int big) {
    Ent *e = &g_ent[i];
    random_tex(&e->tcw, &e->tsp, big);
    e->live = 1;
    u32 tspx = e->tsp | (rnd() & ~0x3Fu); /* the cache key holds only the size bits: the rest of the TSP word varies with the polygon */
    ref_fresh(&e->ref, &g_frame, e->tcw, tspx);
    pvr_texv_fresh(&e->v, &g_frame, e->tcw, tspx, g_epoch);
    truth_save(&e->truth, &g_frame, e->tcw, e->tsp);
    texpg_geom(&g_frame, e->tcw, e->tsp, &e->s, &e->len);
}

int main(int argc, char **argv) {
    int steps = argc > 1 ? atoi(argv[1]) : 3000;
    if (argc > 2) g_rng ^= (u64)strtoull(argv[2], NULL, 0) * 0x9E3779B97F4A7C15ull;
    g_vram = (u8 *)malloc(VRAM_SIZE + 4);
    if (!g_vram) return 2;
    for (u32 i = 0; i < VRAM_SIZE; i++) g_vram[i] = (u8)rnd();
    for (u32 i = 0; i < 1024; i++) PVR_REG(&g_frame, 0x005F9000u + i * 4) = rnd();
    PVR_REG(&g_frame, 0x005F8108u) = 0;
    PVR_REG(&g_frame, 0x005F80E4u) = 8;
    int nlive = 64;
    for (int i = 0; i < NTEX; i++) {
        g_ent[i].v.pg.pe = NULL;
        if (i < nlive) refresh(i, i % 8 == 0);
    }
    for (int step = 0; step < steps; step++) {
        if (step == steps / 3) nlive = NTEX; /* then the pools run out */
        for (int i = 0; i < nlive; i++)
            if (!g_ent[i].live) refresh(i, i % 5 == 0);
        /* writes */
        int nw = rnd() % 6;
        for (int k = 0; k < nw; k++) {
            Ent *e = &g_ent[rnd() % nlive];
            u32 s = e->s, len = e->len;
            switch (rnd() % 9) {
            case 0: touch(s + rnd() % len, 1 + rnd() % 8); break;                       /* inside */
            case 1: touch(s, 1); break;                                                /* first byte */
            case 2: touch(s + len - 1, 1); break;                                      /* last byte read */
            case 3: touch(s + len, 1 + rnd() % 4); break;                              /* just after */
            case 4: touch(s - 1 - rnd() % 4, 1 + rnd() % 4); break;                    /* just before */
            case 5: { u32 off = (s + rnd() % len) & ~0xFFFu; touch(off, 4096); break; } /* a whole page */
            case 6: { u32 off = (s + rnd() % len) & ~3u; u32 v; memcpy(&v, g_vram + (off & (VRAM_SIZE - 1)), 4); vram_mark(off, 4); (void)v; break; } /* same bytes, flagged written */
            case 7: touch((rnd() & 0x7FFFFFu), 1 + rnd() % 64); break;                 /* anywhere */
            default: touch(s + rnd() % len, 4 + rnd() % 400); break;
            }
        }
        if (rnd() % 20 == 0) PVR_REG(&g_frame, 0x005F9000u + (rnd() % 1024) * 4) = rnd();          /* a palette entry */
        if (rnd() % 200 == 0) PVR_REG(&g_frame, 0x005F8108u) = rnd() & 3;                          /* PAL_RAM_CTRL */
        if (rnd() % 150 == 0) PVR_REG(&g_frame, 0x005F80E4u) = (rnd() % 32);                       /* TEXT_CONTROL stride */
        /* the cache's page epochs: one more for each page written since the last render */
        for (u32 p = 0; p < (VRAM_SIZE >> 12); p++)
            if (g_vram_dirty[p]) { g_vram_dirty[p] = 0; g_epoch[p]++; }
        /* verdicts */
        for (int i = 0; i < nlive; i++) {
            Ent *e = &g_ent[i];
            if (rnd() % 3) continue; /* not every render draws every texture */
            int yuv = pvr_tex_yuv_scan(e->tcw);
            u32 tspx = e->tsp | (rnd() & ~0x3Fu);
            /* the earlier rule (a sum of page epochs, then the whole-texture hash) and the truth */
            int tr = truth_changed(&e->truth, &g_frame, e->tcw, e->tsp);
            if (!yuv) {
                int rd = ref_dirty(&e->ref, &g_frame, e->tcw, tspx);
                int nd = pvr_texv_dirty(&e->v, &g_frame, e->tcw, tspx, g_epoch);
                g_dirtycmp++;
                if (tr != nd) fail("pre-pass", step, i, tr, nd);
                (void)rd;
            }
            int a = ref_validate(&e->ref, &g_frame, e->tcw, tspx);
            int b = pvr_texv_validate(&e->v, &g_frame, e->tcw, tspx, g_epoch);
            g_cmp++;
            g_decodes += b;
            /* a scan-order YUV picture is decoded again after any page write (no hash): the earlier rule is the truth for it */
            int want = yuv ? a : tr;
            if (want != b) fail("validate", step, i, want, b);
            if (!yuv && a != tr) { g_old_wrong++; if (a) g_old_extra++; else g_old_missed++; } /* the earlier rule against the truth */
            if (b) truth_save(&e->truth, &g_frame, e->tcw, e->tsp);
            if (rnd() % 400 == 0) { /* the entry is dropped (evicted) and its slot used again */
                pvr_texv_drop(&e->v);
                e->live = 0;
            } else if (rnd() % 300 == 0) {
                refresh(i, i % 5 == 0); /* the slot takes another texture without a drop first (the least recently used victim) */
            }
        }
    }
    /* everything dropped: all blocks back */
    for (int i = 0; i < NTEX; i++) pvr_texv_drop(&g_ent[i].v);
    u32 used = 0, freed_ok = 1;
    for (int c = 0; c < TP_CLASSES; c++) {
        used += g_texpg_used[c];
        if (g_tp_nfree[c] != k_tp_count[c]) freed_ok = 0;
    }
    printf("texpg_check: the earlier rule (page epoch sum, then a whole-texture hash with the TSP size bits as seed) disagreed with the truth %llu times: %llu decodes of unchanged inputs, %llu changes missed (a moved TEXT_CONTROL stride under unmoved pages)\n",
           (unsigned long long)g_old_wrong, (unsigned long long)g_old_extra, (unsigned long long)g_old_missed);
    printf("texpg_check: %llu verdicts (%llu decode), %llu pre-pass verdicts, %llu differences from the truth; pool blocks at most in use %u %u %u %u, without a block %u; after the drop %u blocks in use, free lists %s\n",
           (unsigned long long)g_cmp, (unsigned long long)g_decodes, (unsigned long long)g_dirtycmp, (unsigned long long)g_fail,
           g_texpg_peak[0], g_texpg_peak[1], g_texpg_peak[2], g_texpg_peak[3], g_texpg_attach_fail, used, freed_ok ? "full" : "NOT full");
    int ok = !g_fail && !used && freed_ok;
    printf(ok ? "OK\n" : "FAILED\n");
    return ok ? 0 : 1;
}

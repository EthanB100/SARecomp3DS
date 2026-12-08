/* Stereo 3D census (research, host runner only; off unless SA_S3D_CENSUS is set). Reads the captured frame and main
 * RAM, never writes either: the emulated state is the same with and without it.
 *
 * SA_S3D_CENSUS=dir          turn it on; everything goes into dir (it must exist)
 * SA_S3D_CENSUS_KEEP=N       keep a full frame every N fields (default 600; x4 in movies and loading)
 * SA_S3D_CENSUS_SCENE=D      and D fields after every change of the scene's name (default 20; 0 = never), at most
 *                            one such frame per 120 fields
 * SA_S3D_CENSUS_AT=F1,F2,... and the first picture at or after each listed field (at most 256)
 * SA_S3D_CENSUS_MAX=K        at most K kept frames in the run (default 4000)
 *
 * Every picture (STARTRENDER of a frame at least 320 x 200, as the 3DS renderer draws; smaller passes are
 * render-to-texture and only counted) gives one record in pics.bin, and every polygon whose first triangle (as the
 * 3DS class pass picks it: the first triangle of the polygon's last run in tri_poly order) has one 1/w on its three
 * corners gives one record in cand.bin: the exact inputs of pvr_s3d_class (the three corners, the TSP word through
 * the word set, the menus flag and the frame width in the picture's record) and the class it gives, for the 3DS
 * build's defaults (P 0, Zc 50, no glow) and for Pop-out High (P 0.5). A kept frame (full/F<field>_<frame>.s3f) has
 * every polygon, triangle, vertex, the draw order, the register window and the VRAM pages its textures read (a
 * store of distinct 4 KB pages per run, pages.bin / pages.idx), so it can be drawn again offline
 * (tools/research/s3d_render.c). The layouts are in tools/research/s3d_census.py, which reads them. */
#include "core/video/ta.h"
#include "core/video/pvr_s3d.h"
#include "core/game/pvr_hud.h"
#include "core/game/scene.h"
#include "core/game/sa_vars.h"
#include "core/hw/dc_hw.h"
#include "core/hw/mem.h"
#include "host_env.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#define MKDIR(p) _mkdir(p)
#else
#include <sys/stat.h>
#define MKDIR(p) mkdir(p, 0777)
#endif

#define CEN_VERSION 1u
#define RJ_MAX_POLYS_CENSUS (64u * 1024u) /* the 3DS render job's class table (pvr_c3d.c RJ_MAX_POLYS) */
#define PAGE 4096u
#define NPAGES (VRAM_SIZE / PAGE)

/* flags of a picture record */
enum {
    PF_MENUS = 1, PF_OFFSCREEN = 2, PF_KEPT = 4, PF_DEMO = 8, PF_RESULTS = 16, PF_MOVIE = 32, PF_HAS_BG = 64,
    PF_CTRL = 128, PF_P1 = 256, PF_VMS = 512, PF_IN_MENUS = 1024, PF_KNOWN = 2048, PF_NONMONO = 4096,
    PF_OVERCAP = 8192
};
/* flags of a candidate record and of a kept frame's polygon record */
enum { CF_WHOLE = 1, CF_CONST = 2, CF_DRAWN = 4, CF_TEX = 8, CF_SPRITE = 16, CF_WIDE = 32, CF_RUNS = 64, CF_FIRSTC = 128 };

typedef struct PicRec {
    u32 field, frame_id, flags;
    u16 tile_w, tile_h, frame_w;
    u8 cat, character;
    u32 mode;
    u16 ls, lv, act, hud_n;
    s32 ev;
    u32 npolys, ntris, n_op, n_pt, n_tr, ncand;
    f32 vert_zmin, vert_zmax;
    f32 ninja[5];   /* 0x8C8FFE00: cx, cy, dist, aspect, near */
    f32 farclip;    /* 0x8C88F554 */
    f32 pos[3];     /* playertwp[0] (0x8C78C548) +0x20 */
    u32 ang[3];     /* playertwp[0] +0x14, raw */
    u32 cand_first; /* index of this picture's first record in cand.bin */
    u32 nonmono;    /* polygons whose triangles come in more than one run of tri_poly */
    u32 bgd;        /* ISP_BACKGND_D, the background plane's depth (float bits) */
} PicRec;
typedef char pic_size_check[sizeof(PicRec) == 128 ? 1 : -1];

typedef struct CandRec {
    u32 field, poly, wordset;
    u16 ntri, ndrawn;
    u64 texkey;
    f32 x[3], y[3], z;
    f32 zmin, zmax, bx0, by0, bx1, by1;
    u8 hud, cls0, cls5, cflags;
} CandRec;
typedef char cand_size_check[sizeof(CandRec) == 80 ? 1 : -1];

static void (*g_next)(const PvrFrame *f);
static char g_dir[400];
static FILE *g_pics, *g_cand, *g_words, *g_kept, *g_scenes, *g_pages, *g_pidx;
static u32 g_keep = 600, g_scene_delay = 20, g_max = 4000, g_nkept;
static u32 g_at[256], g_nat, g_at_i;
static u32 g_npics, g_ncand_total, g_noff, g_last_bucket = 0xFFFFFFFFu, g_scene_due = 0xFFFFFFFFu, g_last_scene_keep;
static int g_have_scene_keep;
static SceneCtx g_scene;
static SceneInfo g_si;
static u32 g_si_field = 0xFFFFFFFFu;
static char g_scene_name[128];

/* per polygon of the current picture */
typedef struct PolyC {
    u32 first, runs, ntri, ndrawn;
    f32 zmin, zmax, x0, y0, x1, y1;
    u8 cls0, cls5, cflags;
    u64 texkey;
} PolyC;
static PolyC *g_pc;
static u8 *g_hud;
static u32 g_cap;

/* ---- 64-bit hash (FNV-1a over words with a final shift-xor per step) ---- */
#define H64_SEED 0xCBF29CE484222325ull
#define H64_P 0x100000001B3ull
static inline u64 h64_step(u64 h, u32 w) {
    h = (h ^ w) * H64_P;
    return h ^ (h >> 29);
}
static u64 h64_vram(u64 h, u32 start, u32 len) {
    u32 s0 = start & ~3u, end = start + len;
    for (u32 o = s0; o < end; o += 4) {
        u32 v;
        memcpy(&v, g_vram + (o & (VRAM_SIZE - 1)), 4);
        h = h64_step(h, v);
    }
    return h;
}

/* ---- word sets ---- */
typedef struct WordSet { u32 pcw, isp, tsp, tcw, lc, id; } WordSet; /* lc = list | user_clip << 8 */
static WordSet *g_ws;
static u32 g_ws_cap, g_ws_n; /* open addressing, g_ws_cap a power of two */
static u32 wordset_id(const PvrPoly *p) {
    u32 lc = (u32)p->list | (u32)p->user_clip << 8;
    if (g_ws_n * 2 >= g_ws_cap) {
        u32 nc = g_ws_cap ? g_ws_cap * 2 : 4096;
        WordSet *n = (WordSet *)calloc(nc, sizeof *n);
        if (!n) { fprintf(stderr, "s3d-census: out of memory\n"); exit(1); }
        for (u32 i = 0; i < g_ws_cap; i++)
            if (g_ws[i].id) {
                u32 h = (u32)h64_step(h64_step(h64_step(h64_step(h64_step(H64_SEED, g_ws[i].pcw), g_ws[i].isp), g_ws[i].tsp),
                                               g_ws[i].tcw), g_ws[i].lc);
                for (u32 k = h & (nc - 1);; k = (k + 1) & (nc - 1))
                    if (!n[k].id) { n[k] = g_ws[i]; break; }
            }
        free(g_ws);
        g_ws = n;
        g_ws_cap = nc;
    }
    u32 h = (u32)h64_step(h64_step(h64_step(h64_step(h64_step(H64_SEED, p->pcw), p->isp), p->tsp), p->tcw), lc);
    for (u32 k = h & (g_ws_cap - 1);; k = (k + 1) & (g_ws_cap - 1)) {
        WordSet *w = &g_ws[k];
        if (!w->id) {
            w->pcw = p->pcw; w->isp = p->isp; w->tsp = p->tsp; w->tcw = p->tcw; w->lc = lc;
            w->id = ++g_ws_n;
            fprintf(g_words, "%u\t%08X\t%08X\t%08X\t%08X\t%u\t%u\n", w->id - 1, p->pcw, p->isp, p->tsp, p->tcw, p->list,
                    p->user_clip);
            return w->id - 1;
        }
        if (w->pcw == p->pcw && w->isp == p->isp && w->tsp == p->tsp && w->tcw == p->tcw && w->lc == lc) return w->id - 1;
    }
}

/* ---- texture keys: the bytes the texture reads, its mode and size bits, its palette; not its VRAM address ---- */
typedef struct TexMemo { u32 tcw, tsp; u64 key; } TexMemo;
static TexMemo g_tm[1024];
static u32 g_ntm;
static u64 tex_key(const PvrFrame *f, u32 tcw, u32 tsp) {
    tsp &= 0x3Fu;
    for (u32 i = 0; i < g_ntm; i++)
        if (g_tm[i].tcw == tcw && g_tm[i].tsp == tsp) return g_tm[i].key;
    u32 start, len;
    pvr_tex_range(f, tcw, tsp, &start, &len);
    u32 fmt = (tcw >> 27) & 7;
    int pal = fmt == 5 || fmt == 6;
    u64 h = h64_step(h64_step(H64_SEED, tcw & (pal ? 0xF8000000u : 0xFE000000u)), tsp);
    if (len > VRAM_SIZE) len = VRAM_SIZE;
    h = h64_vram(h, start, len);
    if (pal) {
        u32 n = fmt == 5 ? 16 : 256, base = fmt == 5 ? ((tcw >> 21) & 0x3F) << 4 : ((tcw >> 25) & 3) << 8;
        h = h64_step(h, PVR_REG(f, 0x005F8108u) & 3);
        for (u32 i = 0; i < n; i++) h = h64_step(h, PVR_REG(f, 0x005F9000u + ((base + i) & 1023) * 4));
    }
    if (!h) h = 1; /* 0 = untextured */
    if (g_ntm < 1024) { g_tm[g_ntm].tcw = tcw; g_tm[g_ntm].tsp = tsp; g_tm[g_ntm].key = h; g_ntm++; }
    return h;
}

/* ---- the run's page store ---- */
static u64 *g_ph;   /* open addressing on the page hash; value = id + 1 in g_pid */
static u32 *g_pid;
static u32 g_ph_cap, g_np;
static u32 page_id(u32 page) {
    const u8 *p = g_vram + (size_t)page * PAGE;
    u64 h = H64_SEED;
    for (u32 o = 0; o < PAGE; o += 4) {
        u32 v;
        memcpy(&v, p + o, 4);
        h = h64_step(h, v);
    }
    if (!h) h = 1;
    if (g_np * 2 >= g_ph_cap) {
        u32 nc = g_ph_cap ? g_ph_cap * 2 : 65536;
        u64 *nh = (u64 *)calloc(nc, 8);
        u32 *ni = (u32 *)calloc(nc, 4);
        if (!nh || !ni) { fprintf(stderr, "s3d-census: out of memory\n"); exit(1); }
        for (u32 i = 0; i < g_ph_cap; i++)
            if (g_ph[i])
                for (u32 k = (u32)g_ph[i] & (nc - 1);; k = (k + 1) & (nc - 1))
                    if (!nh[k]) { nh[k] = g_ph[i]; ni[k] = g_pid[i]; break; }
        free(g_ph); free(g_pid);
        g_ph = nh; g_pid = ni; g_ph_cap = nc;
    }
    for (u32 k = (u32)h & (g_ph_cap - 1);; k = (k + 1) & (g_ph_cap - 1)) {
        if (g_ph[k] == h) return g_pid[k];
        if (!g_ph[k]) {
            g_ph[k] = h;
            g_pid[k] = g_np;
            fwrite(p, 1, PAGE, g_pages);
            fwrite(&h, 8, 1, g_pidx);
            return g_np++;
        }
    }
}

static FILE *open_out(const char *name, const char *mode) {
    char path[512];
    snprintf(path, sizeof path, "%s/%s", g_dir, name);
    FILE *fp = fopen(path, mode);
    if (!fp) { fprintf(stderr, "s3d-census: cannot write %s\n", path); exit(1); }
    return fp;
}

static void census_close(void) {
    FILE **all[] = {&g_pics, &g_cand, &g_words, &g_kept, &g_scenes, &g_pages, &g_pidx};
    for (unsigned i = 0; i < sizeof all / sizeof all[0]; i++)
        if (*all[i]) { fclose(*all[i]); *all[i] = NULL; }
    printf("s3d-census: pictures %u (off-screen passes %u), candidates %u, word sets %u, kept frames %u, pages %u\n",
           g_npics, g_noff, g_ncand_total, g_ws_n, g_nkept, g_np);
}

static void census_hook(const PvrFrame *f);

/* Called by main.c after the other render hooks are chosen: 1 when the census is on (its hook is then first). */
int s3d_census_init(void (**hook)(const PvrFrame *f)) {
    const char *d = getenv("SA_S3D_CENSUS");
    if (!d || !*d) return 0;
    if (getenv("SA_BOT_SHOTS") || env_on("SA_RENDER_SPARSE")) {
        fprintf(stderr, "s3d-census: SA_S3D_CENSUS does not go with SA_BOT_SHOTS or SA_RENDER_SPARSE (they replace the render hook)\n");
        exit(1);
    }
    snprintf(g_dir, sizeof g_dir, "%s", d);
    if (getenv("SA_S3D_CENSUS_KEEP")) g_keep = (u32)strtoul(getenv("SA_S3D_CENSUS_KEEP"), NULL, 10);
    if (getenv("SA_S3D_CENSUS_SCENE")) g_scene_delay = (u32)strtoul(getenv("SA_S3D_CENSUS_SCENE"), NULL, 10);
    if (getenv("SA_S3D_CENSUS_MAX")) g_max = (u32)strtoul(getenv("SA_S3D_CENSUS_MAX"), NULL, 10);
    if (getenv("SA_S3D_CENSUS_AT"))
        for (const char *p = getenv("SA_S3D_CENSUS_AT"); *p && g_nat < 256;) {
            char *e;
            u32 v = (u32)strtoul(p, &e, 10);
            if (e == p) break;
            g_at[g_nat++] = v;
            p = e;
            while (*p == ',' || *p == ' ') p++;
        }
    for (u32 i = 1; i < g_nat; i++) /* sort (small) */
        for (u32 j = i; j > 0 && g_at[j - 1] > g_at[j]; j--) { u32 t = g_at[j]; g_at[j] = g_at[j - 1]; g_at[j - 1] = t; }
    g_pics = open_out("pics.bin", "wb");
    g_cand = open_out("cand.bin", "wb");
    g_words = open_out("words.tsv", "w");
    g_kept = open_out("kept.tsv", "w");
    g_scenes = open_out("scenes_census.tsv", "w");
    g_pages = open_out("pages.bin", "wb");
    g_pidx = open_out("pages.idx", "wb");
    char path[512];
    snprintf(path, sizeof path, "%s/full", g_dir);
    MKDIR(path);
    u32 hdr[4] = {0x50443353u /* "S3DP" */, CEN_VERSION, (u32)sizeof(PicRec), 0};
    fwrite(hdr, 4, 4, g_pics);
    u32 hc[4] = {0x43443353u /* "S3DC" */, CEN_VERSION, (u32)sizeof(CandRec), 0};
    fwrite(hc, 4, 4, g_cand);
    fprintf(g_words, "id\tpcw\tisp\ttsp\ttcw\tlist\tuser_clip\n");
    fprintf(g_kept, "field\tframe_id\treason\tfile\tscene\n");
    fprintf(g_scenes, "field\tframe_id\tcat\tscene\n");
    scene_ctx_init(&g_scene);
    atexit(census_close);
    g_next = *hook;
    *hook = census_hook;
    printf("s3d-census: into %s, a full frame every %u fields, %u after a scene change, %u listed, at most %u\n", g_dir,
           g_keep, g_scene_delay, g_nat, g_max);
    return 1;
}

static void grow(u32 np) {
    if (np <= g_cap) return;
    g_cap = np + 1024;
    g_pc = (PolyC *)host_realloc(g_pc, (size_t)g_cap * sizeof *g_pc);
    g_hud = (u8 *)host_realloc(g_hud, g_cap);
}

static inline int ram_ptr(u32 a) { return (a & 0xFF000000u) == 0x8C000000u; }

static void write_poly(FILE *fp, const PvrPoly *p) {
    u32 w[7];
    w[0] = p->pcw; w[1] = p->isp; w[2] = p->tsp; w[3] = p->tcw;
    w[4] = (u32)p->list | (u32)p->user_clip << 8;
    w[5] = (u32)p->clip[0] | (u32)p->clip[1] << 16;
    w[6] = (u32)p->clip[2] | (u32)p->clip[3] << 16;
    fwrite(w, 4, 7, fp);
}

static void keep_frame(const PvrFrame *f, const PicRec *pr, u32 np, const char *why) {
    char name[64], path[512];
    snprintf(name, sizeof name, "full/F%07u_%07u.s3f", pr->field, pr->frame_id);
    snprintf(path, sizeof path, "%s/%s", g_dir, name);
    FILE *fp = fopen(path, "wb");
    if (!fp) { fprintf(stderr, "s3d-census: cannot write %s\n", path); return; }
    /* the pages the drawn polygons' textures read */
    static u8 used[NPAGES];
    memset(used, 0, sizeof used);
    for (u32 i = 0; i < np; i++) {
        const PvrPoly *p = &f->polys[i];
        if (!((p->isp >> 25) & 1) || !g_pc[i].ntri) continue;
        u32 s, len;
        pvr_tex_range(f, p->tcw, p->tsp, &s, &len);
        if (len > VRAM_SIZE) len = VRAM_SIZE;
        u32 p0 = (s & (VRAM_SIZE - 1)) / PAGE, n = ((s & (PAGE - 1)) + len + PAGE - 1) / PAGE;
        for (u32 k = 0; k < n && k < NPAGES; k++) used[(p0 + k) % NPAGES] = 1;
    }
    u32 npg = 0;
    for (u32 k = 0; k < NPAGES; k++) npg += used[k];
    u32 nord = f->n_opaque + f->n_punch + f->n_trans;
    u32 hdr[16] = {0x46443353u /* "S3DF" */, CEN_VERSION, 64, pr->field, pr->frame_id, np, f->ntris, nord,
                   f->n_opaque, f->n_punch, f->n_trans, npg, (u32)f->has_bg, (u32)sizeof(PicRec), PVR_REG_WINDOW, 0};
    fwrite(hdr, 4, 16, fp);
    fwrite(pr, sizeof *pr, 1, fp);
    fwrite(f->regs, 1, PVR_REG_WINDOW, fp);
    write_poly(fp, &f->bg_poly);
    fwrite(f->bg, sizeof(PvrVert), 3, fp);
    for (u32 i = 0; i < np; i++) write_poly(fp, &f->polys[i]);
    for (u32 i = 0; i < np; i++) {
        const PolyC *c = &g_pc[i];
        u32 w[4];
        u64 k = (f->polys[i].isp >> 25) & 1 ? (c->texkey ? c->texkey : tex_key(f, f->polys[i].tcw, f->polys[i].tsp)) : 0;
        memcpy(w, &k, 8);
        w[2] = c->first;
        w[3] = (u32)g_hud[i] | (u32)c->cls0 << 8 | (u32)c->cls5 << 16 | (u32)c->cflags << 24;
        fwrite(w, 4, 4, fp);
    }
    fwrite(f->verts, sizeof(PvrVert), (size_t)f->ntris * 3, fp);
    fwrite(f->tri_poly, 4, f->ntris, fp);
    fwrite(f->order, 4, nord, fp);
    for (u32 k = 0; k < NPAGES; k++)
        if (used[k]) {
            u32 w[2] = {k, page_id(k)};
            fwrite(w, 4, 2, fp);
        }
    fclose(fp);
    fprintf(g_kept, "%u\t%u\t%s\t%s\t%s\n", pr->field, pr->frame_id, why, name, g_scene_name);
    fflush(g_kept);
    fflush(g_pages);
    fflush(g_pidx);
    g_nkept++;
}

static void census_hook(const PvrFrame *f) {
    if (g_next) g_next(f);
    u32 field = (u32)dc_stats()->frames;
    PicRec pr;
    memset(&pr, 0, sizeof pr);
    pr.field = field;
    pr.frame_id = f->frame_id;
    u32 tc = PVR_REG(f, 0x005F813Cu);
    u32 w = ((tc & 0x3F) + 1) * 32, h = (((tc >> 16) & 0xF) + 1) * 32;
    pr.tile_w = (u16)w;
    pr.tile_h = (u16)h;
    pr.frame_w = (u16)(w > 640 ? 640 : w);
    /* the scene, read once per field (scene_read steps the results latch) */
    if (field != g_si_field) {
        scene_read(&g_scene, &g_si);
        g_si_field = field;
        char nm[128];
        scene_name(&g_si, nm, sizeof nm);
        if (strcmp(nm, g_scene_name)) {
            snprintf(g_scene_name, sizeof g_scene_name, "%s", nm);
            fprintf(g_scenes, "%u\t%u\t%s\t%s\n", field, f->frame_id, scene_cat_name(g_si.cat), nm);
            fflush(g_scenes);
            if (g_scene_delay && field > 0) g_scene_due = field + g_scene_delay;
        }
    }
    int menus = pvr_hud_menus();
    pr.cat = (u8)g_si.cat;
    pr.mode = g_si.mode;
    pr.ls = (u16)g_si.ls;
    pr.lv = (u16)g_si.lv;
    pr.act = (u16)g_si.act;
    pr.ev = g_si.ev;
    pr.flags = (menus ? PF_MENUS : 0) | (g_si.demo ? PF_DEMO : 0) | (g_si.results ? PF_RESULTS : 0) |
               (g_si.movie ? PF_MOVIE : 0) | (f->has_bg ? PF_HAS_BG : 0) | (g_si.ctrl ? PF_CTRL : 0) |
               (g_si.p1 ? PF_P1 : 0) | (g_si.vms ? PF_VMS : 0) | (g_si.in_menus ? PF_IN_MENUS : 0) |
               (g_si.known ? PF_KNOWN : 0);
    for (int k = 0; k < 5; k++) { u32 v = sa_rd32(0x8C8FFE00u + 4u * (u32)k); memcpy(&pr.ninja[k], &v, 4); }
    { u32 v = sa_rd32(0x8C88F554u); memcpy(&pr.farclip, &v, 4); }
    u32 pl = sa_rd32(0x8C78C548u);
    pr.character = 0xFF;
    if (ram_ptr(pl)) {
        pr.character = (u8)sa_rd8(pl + 9u);
        for (int k = 0; k < 3; k++) {
            u32 v = sa_rd32(pl + 0x20u + 4u * (u32)k);
            memcpy(&pr.pos[k], &v, 4);
            pr.ang[k] = sa_rd32(pl + 0x14u + 4u * (u32)k);
        }
    }
    pr.npolys = pvr_frame_npolys(f);
    pr.ntris = f->ntris;
    pr.n_op = f->n_opaque;
    pr.n_pt = f->n_punch;
    pr.n_tr = f->n_trans;
    pr.vert_zmin = f->vert_zmin;
    pr.vert_zmax = f->vert_zmax;
    pr.bgd = PVR_REG(f, 0x005F8088u);
    pr.cand_first = g_ncand_total;
    g_npics++;
    if (w < 320 || h < 200) { /* render-to-texture: the 3DS renderer skips it (pvr_c3d_render_inner) */
        pr.flags |= PF_OFFSCREEN;
        g_noff++;
        fwrite(&pr, sizeof pr, 1, g_pics);
        return;
    }
    u32 np = pr.npolys;
    grow(np);
    g_ntm = 0;
    for (u32 i = 0; i < np; i++) {
        PolyC *c = &g_pc[i];
        c->first = 0xFFFFFFFFu;
        c->runs = c->ntri = c->ndrawn = 0;
        c->zmin = INFINITY; c->zmax = -INFINITY;
        c->x0 = c->y0 = INFINITY; c->x1 = c->y1 = -INFINITY;
        c->cls0 = c->cls5 = (u8)PVR_S3D_WORLD;
        c->cflags = 0;
        c->texkey = 0;
    }
    /* the 3DS class pass's walk (pvr_c3d.c): a new run of tri_poly starts a polygon's classification */
    u32 prev = 0xFFFFFFFFu;
    for (u32 t = 0; t < f->ntris; t++) {
        u32 pi = f->tri_poly[t];
        if (pi >= np) continue;
        PolyC *c = &g_pc[pi];
        if (pi != prev) {
            if (c->runs++) c->cflags |= CF_RUNS;
            c->first = t;
            prev = pi;
        }
        c->ntri++;
        for (int k = 0; k < 3; k++) {
            const PvrVert *v = &f->verts[t * 3 + k];
            if (!isfinite(v->x) || !isfinite(v->y) || !isfinite(v->z)) continue;
            if (v->z < c->zmin) c->zmin = v->z;
            if (v->z > c->zmax) c->zmax = v->z;
            if (v->x < c->x0) c->x0 = v->x;
            if (v->x > c->x1) c->x1 = v->x;
            if (v->y < c->y0) c->y0 = v->y;
            if (v->y > c->y1) c->y1 = v->y;
        }
    }
    u32 nord = f->n_opaque + f->n_punch + f->n_trans;
    for (u32 i = 0; i < nord; i++) {
        u32 pi = f->tri_poly[f->order[i]];
        if (pi < np) g_pc[pi].ndrawn++;
    }
    memset(g_hud, 0, np);
    pvr_hud_classify(f, g_hud, np, NULL);
    const f32 fw = (f32)pr.frame_w, zn0 = pvr_s3d_zn(0.0f, 50.0f), zn5 = pvr_s3d_zn(0.5f, 50.0f);
    u32 ncand = 0, nonmono = 0, nhud = 0;
    for (u32 i = 0; i < np; i++) {
        PolyC *c = &g_pc[i];
        nhud += (g_hud[i] & PVR_HUD) != 0;
        if (!c->ntri) continue;
        nonmono += (c->cflags & CF_RUNS) != 0;
        const PvrPoly *pp = &f->polys[i];
        const PvrVert *v = &f->verts[c->first * 3];
        int c1 = v[0].z == v[1].z && v[1].z == v[2].z;
        if (i < RJ_MAX_POLYS_CENSUS) { /* the 3DS leaves the rest WORLD */
            c->cls0 = (u8)pvr_s3d_class(v, pp->tsp, menus, zn0, fw, 0);
            c->cls5 = (u8)pvr_s3d_class(v, pp->tsp, menus, zn5, fw, 0);
        }
        if ((pp->isp >> 25) & 1) c->cflags |= CF_TEX;
        if ((pp->pcw >> 29) == 5) c->cflags |= CF_SPRITE;
        if (c->ndrawn) c->cflags |= CF_DRAWN;
        if (c->zmin == c->zmax) c->cflags |= CF_CONST;
        if (c1) c->cflags |= CF_FIRSTC;
        int whole = 1;
        f32 x0 = v[0].x, x1 = v[0].x;
        for (int k = 0; k < 3; k++) {
            if (!pvr_s3d_whole(v[k].x) || !pvr_s3d_whole(v[k].y)) whole = 0;
            if (v[k].x < x0) x0 = v[k].x;
            if (v[k].x > x1) x1 = v[k].x;
        }
        if (whole) c->cflags |= CF_WHOLE;
        if (x0 <= 1.0f && x1 >= fw - 1.0f) c->cflags |= CF_WIDE;
        if (!c1) continue;
        CandRec r;
        memset(&r, 0, sizeof r);
        r.field = field;
        r.poly = i;
        r.wordset = wordset_id(pp);
        r.ntri = (u16)(c->ntri > 65535 ? 65535 : c->ntri);
        r.ndrawn = (u16)(c->ndrawn > 65535 ? 65535 : c->ndrawn);
        if (c->cflags & CF_TEX) c->texkey = r.texkey = tex_key(f, pp->tcw, pp->tsp);
        for (int k = 0; k < 3; k++) { r.x[k] = v[k].x; r.y[k] = v[k].y; }
        r.z = v[0].z;
        r.zmin = c->zmin; r.zmax = c->zmax;
        r.bx0 = c->x0; r.by0 = c->y0; r.bx1 = c->x1; r.by1 = c->y1;
        r.hud = g_hud[i];
        r.cls0 = c->cls0;
        r.cls5 = c->cls5;
        r.cflags = c->cflags;
        fwrite(&r, sizeof r, 1, g_cand);
        ncand++;
    }
    g_ncand_total += ncand;
    pr.ncand = ncand;
    pr.nonmono = nonmono;
    pr.hud_n = (u16)(nhud > 65535 ? 65535 : nhud);
    if (nonmono) pr.flags |= PF_NONMONO;
    if (np > RJ_MAX_POLYS_CENSUS) pr.flags |= PF_OVERCAP;
    /* a kept frame? */
    const char *why = NULL;
    u32 every = g_keep ? g_keep * (g_si.cat == SC_MOVIE || g_si.cat == SC_LOADING || g_si.cat == SC_SAVING ? 4u : 1u) : 0;
    while (g_at_i < g_nat && field >= g_at[g_at_i]) { g_at_i++; why = "listed"; }
    if (!why && every && field / every != g_last_bucket) why = "period";
    if (!why && g_scene_due != 0xFFFFFFFFu && field >= g_scene_due) {
        g_scene_due = 0xFFFFFFFFu;
        if (!g_have_scene_keep || field - g_last_scene_keep >= 120) why = "scene";
    }
    if (why && g_nkept < g_max) {
        if (every) g_last_bucket = field / every;
        if (!strcmp(why, "scene")) { g_have_scene_keep = 1; g_last_scene_keep = field; }
        pr.flags |= PF_KEPT;
        keep_frame(f, &pr, np, why);
    } else if (why && !strcmp(why, "period") && every)
        g_last_bucket = field / every;
    fwrite(&pr, sizeof pr, 1, g_pics);
    if ((g_npics & 255) == 0) { fflush(g_pics); fflush(g_cand); fflush(g_words); }
}

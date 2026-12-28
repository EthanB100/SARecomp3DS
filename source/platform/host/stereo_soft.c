/* Stereo 3D research on the host runner (off by default; nothing here runs unless an SA_S3D_* switch is set).
 *
 * The render hook below sits in front of the normal one (main.c) and, for chosen renders, writes:
 *   SA_S3D_TABLE=path      a text table of every polygon of a render: list, type (p polygon, s sprite), textured,
 *                          triangles (captured, drawn), 1/w minimum and maximum, constant 1/w, the screen box,
 *                          whole-pixel corners, the HUD classifier's tag (pvr_hud_classify), the polygon words.
 *                          One table per SA_S3D_TABLE_EVERY=N fields (default 300) and for every shot.
 *   SA_S3D_SHOTS=F1,F2,... the first render at or after each field Fi: into SA_S3D_DIR (default .) the normal
 *                          picture (s3d_<field>_mono.ppm), the 1/w depth buffer (_depth.f32, W x H floats), the
 *                          owner map (_owner.u32: 1 + the polygon index that wrote each pixel, 0 = background),
 *                          and per strength S in SA_S3D_S (default "3,6", in pixels of the 400-pixel screen at
 *                          infinity) the left and right eye (_S<S>_L.ppm, _R.ppm).
 *   The eyes: each vertex moves by e * S * (W / 400) * max(1 - Zc z, -P) frame pixels, e = -1 left, +1 right,
 *   SA_S3D_ZC=Zc (default 50: the view distance, in 1/w's units, that stays at screen depth), SA_S3D_POP=P
 *   (default 0, as the game's 3D, which has no pop-out; 0.25 and 0.5 for comparison); polygons the flat rule picks
 *   move by e * S * (W / 400) * SA_S3D_FLATFAC (default 0: screen depth).
 *   SA_S3D_ZC_AUTO=1: per shot, Zc = 1 / the median 1/w of the depth buffer's centre (160 x 120, 1/w > 1e-4),
 *   limited to [5, 200] (a per-frame choice, for comparison).
 *   SA_S3D_FLAT="hud+sprite+const+zge0.3+zle0.0001+cz0.3+cle0.0001+fz0.3+fle0.0001" (any token: flat; ci:
 *   constant 1/w on whole pixels; cm: constant 1/w in the game's menus; cz/cle: constant 1/w over the polygon at
 *   or above / at or below; fz/fle: the same test on the first triangle only) and SA_S3D_VZ=z (per vertex: z >=
 *   that keeps its place, as a vertex shader could test). SA_S3D_SPARSE=1: no normal render except at shots.
 *   SA_S3D_FLAT=3ds: the 3DS's 3D rule and shifts instead (core/video/pvr_s3d.h: the classes SCREEN, WORLD,
 *   FRONT and FAR from the first triangle, Zc 40 in the menus, P' = min(P, 6 / S), FRONT at -F P' with SA_S3D_F=F,
 *   default 1; SA_S3D_GLOW as the key stereo_glow, default 1 as there: additive near layers FAR); the eyes are then the 3DS
 *   build's reference. SA_S3D_TOPW=w: the picture's width on the 400-pixel screen
 *   (default 400; 320 for aspect=4:3). SA_S3D_TABLE_RANGE=A-B: a table for every render of fields A to B as well.
 *   Every table row ends with the first triangle's x range, its whole-pixel flag and that 3DS 3D class (0 screen,
 *   1 world, 2 front, 3 far; from 4 on the menus' layers), whatever SA_S3D_FLAT says.
 * The 3DS's 3D options (docs/design/stereo-3d.md), each mirroring a 3DS key; all off by default, and then every
 * picture is the basic one, bit for bit:
 *   SA_S3D_EX=1          the extended class rule, pvr_s3d_class_ex (stereo_cursor: the Sky Chase cursor; the
 *                        Game Instruction pages as menus; the character select's layers, core/video/pvr_s3d_menu.h) with
 *                        SA_S3D_GLOW=0/1/2 (stereo_glow; 2: the sun's light at infinity in sun levels)
 *   SA_S3D_SPLIT=1       the cut at the pop-out limit (stereo_split), SA_S3D_SPLIT_EPS=px (stereo_split_eps, 0.12),
 *                        SA_S3D_SFULL=S the full strength the cut is made for (the game's 3D: 15 up to 15 px, else 21; default:
 *                        the largest of SA_S3D_S)
 *   SA_S3D_LOOK=0/1/2    the look A, K or E (the game's 3D always uses K, by scene); the looks' other keys as
 *                        SA_S3D_<KEY> (SA_S3D_K_STAGE=25 is the 3DS's test key stereo_k_stage=25; SA_S3D_E_FRAC=60,
 *                        ...). The look is stepped at every render from the same RAM values the 3DS reads
 *                        (core/video/pvr_s3d_post.h), with the emulated time between renders as its clock.
 *   SA_S3D_FOCUS=1       the cutscene focus (stereo_focus), stepped at every render on its statistic
 *   SA_S3D_LOOKLOG=path  one line per render: field, kind, the character's view depth, the look's Zc and P, cut,
 *                        the focus's Z_near and Zc, the Zc used (also turns the hook on)
 * Nothing changes VRAM or the emulated state: the shots are drawn after the normal picture was packed into VRAM,
 * and the normal accumulation buffer is put back afterwards; the look's values are read from RAM, never written. */
#include "core/video/ta.h"
#include "core/video/pvr_s3d.h"
#include "core/video/pvr_s3d_cut.h"
#include "core/video/pvr_s3d_menu.h"
#include "core/video/pvr_s3d_look.h"
#include "core/video/pvr_s3d_post.h"
#include "core/video/pvr_s3d_focus.h"
#include "core/hw/mem.h"
#include "core/game/pvr_hud.h"
#include "core/game/scene.h"
#include "core/hw/dc_hw.h"
#include "host_env.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void pvr_soft_render(const PvrFrame *f);
void pvr_soft_draw_eye(const PvrFrame *f, const f32 (*vec)[4], const u8 *cls, u32 ncls, f32 px_scale, f32 vz);
void pvr_soft_draw_eye_cut(const PvrFrame *f, const f32 (*vec)[4], const u8 *cls, u32 ncls, f32 px_scale, f32 vz,
                           const PvrS3dCutParams *cp, PvrS3dCut *ctx);
void pvr_soft_save(void);
void pvr_soft_restore(void);
const f32 *pvr_soft_depth(void);
const u32 *pvr_soft_pixels(int *w, int *h);
extern u32 *g_pvr_soft_owner;

static void (*g_next)(const PvrFrame *f);
static FILE *g_table;
static u32 g_table_every = 300, g_table_last = 0xFFFFFFFFu;
static u32 g_table_from = 1, g_table_to = 0; /* SA_S3D_TABLE_RANGE=A-B: a table for every render of fields A..B too */
static u32 g_shots[256], g_nshots, g_shot_i;
static const char *g_dir = ".";
static f32 g_s[8];
static int g_ns;
static f32 g_zc = 50.0f, g_pop = 0.0f, g_vz, g_flatfac, g_flatf = 1.0f, g_topw = 400.0f;
static int g_zc_auto;
static int g_glow; /* SA_S3D_GLOW=0/1/2: the 3DS's 3D stereo_glow (default 1, as there) */
static char g_rule[256];
static int g_sparse;
static int g_rule3ds; /* SA_S3D_FLAT=3ds: the 3DS's 3D rule (core/video/pvr_s3d.h), else the tokens below */
static int g_menus; /* pvr_hud_menus() at the render (the game's menus: game mode 0xA or 0xB) */
static SceneCtx g_scene;
/* the 3DS's 3D options */
static int g_ex, g_split, g_focus;
static f32 g_split_eps = PVR_S3D_CUT_EPS, g_sfull;
static PvrS3dLookCfg g_look;
static PvrS3dLookState g_look_st;
static PvrS3dFocusState g_focus_st;
static FILE *g_looklog;
static u32 g_last_field;
static u64 g_last_cyc; /* emulated time at the previous post: dt follows the video mode's field rate */
static int g_have_field;
static PvrS3dLook g_cur;     /* this render's look */
static f32 g_cur_zc;         /* the Zc used (the look's, after the focus) */
static SceneInfo g_si;       /* this render's scene */
static PvrS3dCut g_cut;

typedef struct PolyStat {
    u32 ntri, ndrawn;
    f32 zmin, zmax, x0, y0, x1, y1;
    int intxy, bad;
    int c1;   /* the first triangle's three vertices share one 1/w (z1): the cheap per-polygon test */
    f32 z1;
    u32 t1;   /* the first triangle (the one pvr_s3d_class reads) */
    f32 tx0, tx1;
    int tw;   /* the first triangle's x range, and its six coordinates whole */
} PolyStat;
static PolyStat *g_ps;
static u8 *g_hud, *g_flat, *g_cls; /* g_cls: the 3DS's 3D class of every polygon (pvr_s3d_class, or with SA_S3D_EX the 3DS's whole rule) */
static u32 g_cap;
static u32 *g_owner;

static int cmp_u32(const void *a, const void *b) {
    u32 x = *(const u32 *)a, y = *(const u32 *)b;
    return x < y ? -1 : x > y;
}

static int cmp_f32(const void *a, const void *b) {
    f32 x = *(const f32 *)a, y = *(const f32 *)b;
    return x < y ? -1 : x > y;
}

static void s3d_hook(const PvrFrame *f);

/* Called by main.c once its render hook is chosen: 1 when stereo research is on (the hook is then installed). */
int s3d_init(void (**hook)(const PvrFrame *f)) {
    const char *tp = getenv("SA_S3D_TABLE"), *sh = getenv("SA_S3D_SHOTS"), *ll = getenv("SA_S3D_LOOKLOG");
    if (!tp && !sh && !ll) return 0;
    if (ll && !(g_looklog = fopen(ll, "w"))) { fprintf(stderr, "s3d: cannot write %s\n", ll); exit(1); }
    if (tp && !(g_table = fopen(tp, "w"))) { fprintf(stderr, "s3d: cannot write %s\n", tp); exit(1); }
    if (getenv("SA_S3D_TABLE_EVERY")) g_table_every = (u32)strtoul(getenv("SA_S3D_TABLE_EVERY"), NULL, 10);
    if (sh)
        for (const char *p = sh; *p && g_nshots < 256;) {
            g_shots[g_nshots++] = (u32)strtoul(p, (char **)&p, 10);
            while (*p == ',' || *p == ' ') p++;
        }
    qsort(g_shots, g_nshots, 4, cmp_u32);
    if (getenv("SA_S3D_DIR")) g_dir = getenv("SA_S3D_DIR");
    const char *s = getenv("SA_S3D_S") ? getenv("SA_S3D_S") : "3,6";
    for (const char *p = s; *p && g_ns < 8;) {
        g_s[g_ns++] = strtof(p, (char **)&p);
        while (*p == ',' || *p == ' ') p++;
    }
    if (getenv("SA_S3D_ZC")) g_zc = strtof(getenv("SA_S3D_ZC"), NULL);
    if (getenv("SA_S3D_POP")) g_pop = strtof(getenv("SA_S3D_POP"), NULL);
    if (getenv("SA_S3D_VZ")) g_vz = strtof(getenv("SA_S3D_VZ"), NULL);
    if (getenv("SA_S3D_FLATFAC")) g_flatfac = strtof(getenv("SA_S3D_FLATFAC"), NULL);
    if (getenv("SA_S3D_F")) g_flatf = strtof(getenv("SA_S3D_F"), NULL);
    if (getenv("SA_S3D_TOPW")) g_topw = strtof(getenv("SA_S3D_TOPW"), NULL);
    if (getenv("SA_S3D_TABLE_RANGE")) {
        char *e;
        g_table_from = (u32)strtoul(getenv("SA_S3D_TABLE_RANGE"), &e, 10);
        g_table_to = *e == '-' ? (u32)strtoul(e + 1, NULL, 10) : g_table_from;
    }
    g_zc_auto = env_on("SA_S3D_ZC_AUTO");
    g_glow = 1; /* the 3DS's default stereo_glow=1; SA_S3D_GLOW below sets 0, 1 or 2 */
    snprintf(g_rule, sizeof g_rule, "%s", getenv("SA_S3D_FLAT") ? getenv("SA_S3D_FLAT") : "");
    g_rule3ds = !strcmp(g_rule, "3ds");
    g_sparse = env_on("SA_S3D_SPARSE");
    g_ex = env_on("SA_S3D_EX");
    if (getenv("SA_S3D_GLOW")) g_glow = atoi(getenv("SA_S3D_GLOW"));
    g_split = env_on("SA_S3D_SPLIT");
    if (getenv("SA_S3D_SPLIT_EPS")) g_split_eps = strtof(getenv("SA_S3D_SPLIT_EPS"), NULL);
    for (int k = 0; k < g_ns; k++)
        if (g_s[k] > g_sfull) g_sfull = g_s[k];
    if (getenv("SA_S3D_SFULL")) g_sfull = strtof(getenv("SA_S3D_SFULL"), NULL);
    g_focus = env_on("SA_S3D_FOCUS");
    pvr_s3d_look_defaults(&g_look);
    g_look.zc = g_zc;
    g_look.pop = pvr_s3d_pop_max(g_pop); /* as pvr_c3d.c's s3d_post: the configured P held to its range */
    { /* every SA_S3D_<KEY> that is a look key: stereo_<key> */
        static const char *const keys[] = {"LOOK", "E_FRAC", "E_POP", "E_MIN", "E_MAX", "E_MS", "E_SLEW", "E_BAND", "E_CUT",
                                           "E_DTCAP", "E_CUTMOVE", "E_CUTMOVEK", "E_DMAX",
                                           "K_OTHER", "K_STAGE", "K_FIELD", "K_BOSS", "K_GARDEN", "K_SUBGAME", "K_SANDHILL",
                                           "K_PAUSE", "K_RESULTS", "K_MENUS", "K_CUTSCENE"};
        for (unsigned i = 0; i < sizeof keys / sizeof keys[0]; i++) {
            char ev[64], key[64];
            snprintf(ev, sizeof ev, "SA_S3D_%s", keys[i]);
            if (!getenv(ev)) continue;
            snprintf(key, sizeof key, "stereo_%s", keys[i]);
            for (char *q = key; *q; q++)
                if (*q >= 'A' && *q <= 'Z') *q = (char)(*q - 'A' + 'a');
            if (!pvr_s3d_look_key(&g_look, key, getenv(ev))) fprintf(stderr, "s3d: %s=%s not taken\n", ev, getenv(ev));
        }
    }
    if (g_looklog)
        fprintf(g_looklog, "field\tcat\tkind\tev\tlv\tact\td\tlook_zc\tpop\tcut\tfocus_znear\tzc\n");
    scene_ctx_init(&g_scene);
    g_next = *hook;
    *hook = s3d_hook;
    printf("s3d: table %s every %u, %u shots into %s, Zc %g pop %g vz %g flat \"%s\"%s\n", tp ? tp : "-", g_table_every,
           g_nshots, g_dir, g_zc, g_pop, g_vz, g_rule, g_sparse ? ", sparse" : "");
    if (g_ex || g_split || g_focus || g_look.look || g_looklog)
        printf("s3d: options: ex %d glow %d split %d eps %g S %g look %d focus %d\n", g_ex, g_glow, g_split, g_split_eps,
               g_sfull, g_look.look, g_focus);
    return 1;
}

static u32 sa_mode(void) { return pvr_s3d_rd(g_ram, RAM_SIZE, 0x8C7608B0u, 4); }
static u32 sa_level(void) { return pvr_s3d_rd(g_ram, RAM_SIZE, 0x8C7492FAu, 2); }

static void stats(const PvrFrame *f, u32 np) {
    if (np > g_cap) {
        g_cap = np + 1024;
        g_ps = (PolyStat *)host_realloc(g_ps, g_cap * sizeof *g_ps);
        g_hud = (u8 *)host_realloc(g_hud, g_cap);
        g_flat = (u8 *)host_realloc(g_flat, g_cap);
        g_cls = (u8 *)host_realloc(g_cls, g_cap);
    }
    for (u32 i = 0; i < np; i++) {
        PolyStat *p = &g_ps[i];
        p->ntri = p->ndrawn = 0;
        p->zmin = INFINITY; p->zmax = -INFINITY;
        p->x0 = p->y0 = INFINITY; p->x1 = p->y1 = -INFINITY;
        p->intxy = 1; p->bad = 0;
    }
    for (u32 t = 0; t < f->ntris; t++) {
        PolyStat *p = &g_ps[f->tri_poly[t]];
        if (!p->ntri++) {
            const PvrVert *v = &f->verts[t * 3];
            p->c1 = v[0].z == v[1].z && v[1].z == v[2].z;
            p->z1 = v[0].z;
            p->t1 = t;
            p->tx0 = p->tx1 = v[0].x;
            p->tw = 1;
            for (int k = 0; k < 3; k++) {
                if (v[k].x < p->tx0) p->tx0 = v[k].x;
                if (v[k].x > p->tx1) p->tx1 = v[k].x;
                if (!pvr_s3d_whole(v[k].x) || !pvr_s3d_whole(v[k].y)) p->tw = 0;
            }
        }
        for (int k = 0; k < 3; k++) {
            const PvrVert *v = &f->verts[t * 3 + k];
            if (!isfinite(v->x) || !isfinite(v->y) || !isfinite(v->z)) { p->bad++; continue; }
            if (v->z < p->zmin) p->zmin = v->z;
            if (v->z > p->zmax) p->zmax = v->z;
            if (v->x < p->x0) p->x0 = v->x;
            if (v->x > p->x1) p->x1 = v->x;
            if (v->y < p->y0) p->y0 = v->y;
            if (v->y > p->y1) p->y1 = v->y;
            if (v->x != floorf(v->x) || v->y != floorf(v->y)) p->intxy = 0;
        }
    }
    u32 n = f->n_opaque + f->n_punch + f->n_trans;
    for (u32 i = 0; i < n; i++) g_ps[f->tri_poly[f->order[i]]].ndrawn++;
    g_menus = pvr_hud_menus();
    memset(g_hud, 0, np);
    pvr_hud_classify(f, g_hud, np, NULL);
    /* the 3DS's 3D classes, as its render build makes them (first triangle, TSP word, menus at the post, the
     * frame's width capped at 640 as pvr_c3d.c's g_frame_w) */
    u32 tc = PVR_REG(f, 0x005F813Cu);
    f32 fw = (f32)(((tc & 0x3F) + 1) * 32);
    if (fw > 640.0f) fw = 640.0f;
    f32 zn = pvr_s3d_zn_eff(g_pop, g_sfull, g_zc); /* as pvr_c3d.c's s3d_post: the knee of the effective P */
    if (g_ex) { /* the extended rule (the cursor, the Game Instruction pages, glow 2 in sun levels) */
        PvrS3dClassIn ci = {pvr_s3d_menus(g_menus, sa_mode()), zn, fw, g_glow, pvr_s3d_sun_at(sa_level(), (s32)pvr_s3d_rd(g_ram, RAM_SIZE, 0x8C19C030u, 4)), 1};
        for (u32 i = 0; i < np; i++)
            g_cls[i] = g_ps[i].ntri ? (u8)pvr_s3d_class_ex(&f->verts[g_ps[i].t1 * 3], f->polys[i].isp, f->polys[i].tsp, &ci)
                                    : (u8)PVR_S3D_WORLD;
        if (ci.menus) { /* the layers of the character select, all else flat (core/video/pvr_s3d_menu.h) */
            const u32 fh = (((tc >> 16) & 0xF) + 1) * 32;
            const PvrS3dSel sel = g_menus ? pvr_s3d_sel_read(g_ram, RAM_SIZE) : (PvrS3dSel){0.0f, 0};
            pvr_s3d_menu_picture(&sel, f->verts, f->tri_poly, f->ntris, f->polys, np, fw, fh > 480 ? 480.0f : (f32)fh, g_cls);
        }
        return;
    }
    for (u32 i = 0; i < np; i++)
        g_cls[i] = g_ps[i].ntri ? (u8)pvr_s3d_class(&f->verts[g_ps[i].t1 * 3], f->polys[i].tsp, g_menus, zn, fw, g_glow)
                                : (u8)PVR_S3D_WORLD;
}

/* The flat rule: any token that matches makes the polygon flat. */
static int rule_flat(const PvrFrame *f, u32 i) {
    const PvrPoly *pp = &f->polys[i];
    const PolyStat *p = &g_ps[i];
    for (const char *r = g_rule; *r;) {
        char tok[32];
        int n = 0;
        while (*r && *r != '+' && n < 31) tok[n++] = *r++;
        tok[n] = 0;
        if (*r == '+') r++;
        if (!strcmp(tok, "hud") && (g_hud[i] & (PVR_HUD | PVR_HUD_UNDER | PVR_HUD_MESH))) return 1;
        if (!strcmp(tok, "sprite") && (pp->pcw >> 29) == 5) return 1;
        if (!strcmp(tok, "const") && p->ntri && p->zmin == p->zmax) return 1;
        if (!strncmp(tok, "zge", 3) && p->ntri && p->zmin >= strtof(tok + 3, NULL)) return 1;
        if (!strncmp(tok, "zle", 3) && p->ntri && p->zmax <= strtof(tok + 3, NULL)) return 1;
        if (!strncmp(tok, "cz", 2) && p->ntri && p->zmin == p->zmax && p->zmin >= strtof(tok + 2, NULL)) return 1;
        if (!strncmp(tok, "cle", 3) && p->ntri && p->zmin == p->zmax && p->zmax <= strtof(tok + 3, NULL)) return 1;
        if (!strncmp(tok, "fz", 2) && p->ntri && p->c1 && p->z1 >= strtof(tok + 2, NULL)) return 1;
        if (!strncmp(tok, "fle", 3) && p->ntri && p->c1 && p->z1 <= strtof(tok + 3, NULL)) return 1;
        if (!strcmp(tok, "ci") && p->ntri && p->zmin == p->zmax && p->intxy) return 1;
        if (!strcmp(tok, "cm") && p->ntri && p->zmin == p->zmax && g_menus) return 1;
    }
    return 0;
}

static void write_ppm(const char *path, const u32 *px, int w, int h) {
    FILE *fp = fopen(path, "wb");
    if (!fp) return;
    fprintf(fp, "P6\n%d %d\n255\n", w, h);
    for (int i = 0; i < w * h; i++) {
        u8 rgb[3] = {(u8)(px[i] >> 16), (u8)(px[i] >> 8), (u8)px[i]};
        fwrite(rgb, 1, 3, fp);
    }
    fclose(fp);
}

static void write_raw(const char *path, const void *p, size_t n) {
    FILE *fp = fopen(path, "wb");
    if (!fp) return;
    fwrite(p, 1, n, fp);
    fclose(fp);
}

/* At every render while one of those keys or the log is on: the scene, the look, the focus (as the 3DS steps them
 * at every post), and one log line. */
static int g_stepped;
static void s3d_post(const PvrFrame *f, u32 field) {
    PvrS3dPost p;
    memset(&p, 0, sizeof p);
    pvr_s3d_post_read(&p, g_ram, RAM_SIZE);
    scene_read(&g_scene, &g_si); /* the results latch: stepped once per render, here */
    g_stepped = 1;
    p.results = g_si.results;
    p.movie = g_si.movie;
    p.menus = pvr_s3d_menus(pvr_hud_menus(), p.mode);
    p.dt = g_have_field ? (f32)((double)(dc_stats()->emu_cycles - g_last_cyc) / (double)DC_CPU_HZ) : 0.0f;
    g_cur = pvr_s3d_look(&g_look, &p, &g_look_st);
    g_cur_zc = g_cur.zc;
    f32 znear = 0.0f;
    if (g_focus) {
        u32 np = pvr_frame_npolys(f);
        stats(f, np);
        u32 tc = PVR_REG(f, 0x005F813Cu);
        f32 fw = (f32)(((tc & 0x3F) + 1) * 32), fh = (f32)((((tc >> 16) & 0xF) + 1) * 32);
        if (fw > 640.0f) fw = 640.0f;
        if (fh > 480.0f) fh = 480.0f;
        PvrS3dFocusHist h;
        pvr_s3d_focus_clear(&h);
        u32 n = f->n_opaque + f->n_punch + f->n_trans, k = pvr_s3d_focus_stride(f->ntris);
        static u8 *drawn;
        static u32 dcap;
        if (f->ntris > dcap) { dcap = f->ntris + 4096; drawn = (u8 *)host_realloc(drawn, dcap); }
        memset(drawn, 0, f->ntris);
        for (u32 i = 0; i < n; i++) drawn[f->order[i]] = 1;
        for (u32 t = 0; t < f->ntris; t += k) {
            u32 pi = f->tri_poly[t];
            if (pi < np && g_cls[pi] == PVR_S3D_WORLD && drawn[t])
                pvr_s3d_focus_tri(&h, &f->verts[t * 3], f->polys[pi].list, f->polys[pi].tsp, fw, fh, (f32)k);
        }
        znear = pvr_s3d_focus_znear(&h, fw, fh);
        PvrS3dFocusIn fi;
        fi.dynamic = pvr_s3d_focus_dynamic(p.ev, p.results, p.menus, p.mode, p.ls, p.movie);
        fi.hold = p.ls == 0x10 || p.ls == 6 || p.ls == 8 || p.movie;
        fi.key[0] = (u32)p.ev, fi.key[1] = p.lv, fi.key[2] = p.act, fi.key[3] = p.mode;
        fi.zc_hi = g_cur.zc;
        fi.znear = znear;
        fi.fields = g_have_field ? field - g_last_field : 1u;
        g_cur_zc = pvr_s3d_focus_step(&g_focus_st, &fi);
    }
    if (g_looklog)
        fprintf(g_looklog, "%u\t%d\t%d\t%d\t%u\t%u\t%.3f\t%.3f\t%.2f\t%d\t%.3f\t%.3f\n", field, g_si.cat, g_cur.kind, p.ev, p.lv,
                p.act, g_cur.d, g_cur.zc, g_cur.pop, g_cur.cut, znear, g_cur_zc);
    g_last_field = field;
    g_last_cyc = dc_stats()->emu_cycles;
    g_have_field = 1;
}

static void s3d_hook(const PvrFrame *f) {
    u32 field = (u32)dc_stats()->frames;
    /* the look always gives the picture's Zc and P (A by default: 50, 40 in the 3D rule's menus, Game
     * Instruction pages included, as the 3DS takes it) */
    int st2 = g_ex || g_look.look != PVR_S3D_LOOK_A || g_focus || g_looklog;
    g_stepped = 0;
    if (st2) s3d_post(f, field);
    int shot = 0;
    while (g_shot_i < g_nshots && field >= g_shots[g_shot_i]) { g_shot_i++; shot = 1; }
    int table = g_table && (shot || field / g_table_every != g_table_last || (field >= g_table_from && field <= g_table_to));
    if (shot) {
        if (!g_owner) g_owner = (u32 *)malloc(2048 * 512 * 4);
        g_pvr_soft_owner = g_owner;
        pvr_soft_render(f);
        g_pvr_soft_owner = NULL;
        if (g_next && g_next != pvr_soft_render) g_next(f);
    } else if (g_next && !g_sparse) g_next(f);
    if (!table && !shot) return;
    u32 np = pvr_frame_npolys(f);
    stats(f, np);
    u32 tc = PVR_REG(f, 0x005F813Cu);
    int w = (int)((tc & 0x3F) + 1) * 32, h = (int)(((tc >> 16) & 0xF) + 1) * 32;
    if (table) {
        g_table_last = field / g_table_every;
        SceneInfo si;
        char name[96];
        if (g_stepped) si = g_si; /* already stepped at this render (the look) */
        else scene_read(&g_scene, &si);
        scene_name(&si, name, sizeof name);
        u32 nh = 0;
        for (u32 i = 0; i < np; i++) nh += (g_hud[i] & PVR_HUD) != 0;
        fprintf(g_table, "R field %u render %u area %dx%d tris %u op %u pt %u tr %u zmin %.6g zmax %.6g bg %d bgz %.6g polys %u hud %u "
                         "menus %d shot %d cat %s scene %s\n",
                field, f->frame_id, w, h, f->ntris, f->n_opaque, f->n_punch, f->n_trans, f->vert_zmin, f->vert_zmax, f->has_bg,
                u2f(PVR_REG(f, 0x005F8088u)), np, nh, g_menus, shot, scene_cat_name(si.cat), name);
        for (u32 i = 0; i < np; i++) {
            const PvrPoly *pp = &f->polys[i];
            const PolyStat *p = &g_ps[i];
            if (!p->ntri) continue;
            fprintf(g_table, "P %u %u %c %d %u %u %.6g %.6g %d %.1f %.1f %.1f %.1f %d %u %d %08X %08X %08X %08X %u %d %.6g %.1f %.1f %d %u\n",
                    i, pp->list, (pp->pcw >> 29) == 5 ? 's' : (pp->pcw >> 29) == 4 ? 'p' : 'o', (int)((pp->isp >> 25) & 1), p->ntri,
                    p->ndrawn, p->zmin, p->zmax, p->zmin == p->zmax, p->x0, p->y0, p->x1, p->y1, p->intxy, g_hud[i], p->bad, pp->pcw,
                    pp->isp, pp->tsp, pp->tcw, pp->user_clip, p->c1, p->z1, p->tx0, p->tx1, p->tw, g_cls[i]);
        }
        fflush(g_table);
    }
    if (!shot) return;
    int pw, ph;
    const u32 *px = pvr_soft_pixels(&pw, &ph);
    char path[512];
    snprintf(path, sizeof path, "%s/s3d_%05u_mono.ppm", g_dir, field);
    write_ppm(path, px, pw, ph);
    snprintf(path, sizeof path, "%s/s3d_%05u_depth.f32", g_dir, field);
    write_raw(path, pvr_soft_depth(), (size_t)pw * ph * 4);
    snprintf(path, sizeof path, "%s/s3d_%05u_owner.u32", g_dir, field);
    write_raw(path, g_owner, (size_t)pw * ph * 4);
    u32 nflat = 0, ncls[PVR_S3D_NCLASS] = {0};
    if (g_rule3ds) {
        for (u32 i = 0; i < np; i++) g_flat[i] = g_cls[i];
    } else
        for (u32 i = 0; i < np; i++) g_flat[i] = rule_flat(f, i) ? PVR_S3D_FRONT : PVR_S3D_WORLD;
    for (u32 i = 0; i < np; i++)
        if (g_ps[i].ntri) ncls[g_flat[i]]++, nflat += g_flat[i] != PVR_S3D_WORLD;
    /* the effective pop-out of a picture cut for the full strength (pvr_s3d_pop_eff), as pvr_c3d.c's post gives the
     * job: the cut and the shader then bend at the same line as on the console at every strength */
    f32 zc = g_zc, pop = pvr_s3d_pop_eff(g_pop, g_sfull);
    int vmenus = g_menus; /* the menus' Zc 40 of the basic rule; the look's Zc is final (pvr_s3d_look.h) */
    if (st2) zc = g_cur_zc, pop = pvr_s3d_pop_eff(g_cur.pop, g_sfull), vmenus = 0; /* the look (and focus): Zc of WORLD polygons, already 40 in the menus */
    if (g_zc_auto && pw == 640 && ph == 480) {
        static f32 win[160 * 120];
        const f32 *dz = pvr_soft_depth();
        int nw = 0;
        for (int y = 180; y < 300; y++)
            for (int x = 240; x < 400; x++)
                if (dz[y * pw + x] > 1e-4f && isfinite(dz[y * pw + x])) win[nw++] = dz[y * pw + x];
        if (nw > 100) {
            qsort(win, (size_t)nw, 4, cmp_f32);
            zc = 1.0f / win[nw / 2];
            if (zc < 5.0f) zc = 5.0f;
            if (zc > 200.0f) zc = 200.0f;
        }
    }
    pvr_soft_save();
    for (int k = 0; k < g_ns; k++)
        for (int e = -1; e <= 1; e += 2) {
            /* the eye's vectors: the 3DS's 3D (pvr_s3d_vectors), or for the token rules WORLD as there (no menus'
             * Zc) and the flat polygons moved by SA_S3D_FLATFAC times the shift at infinity */
            f32 vec[PVR_S3D_NCLASS][4];
            if (g_rule3ds)
                pvr_s3d_vectors(g_s[k], e, zc, pop, g_flatf, vmenus, vec);
            else {
                pvr_s3d_vectors(g_s[k], e, zc, pvr_s3d_pop_eff(g_pop, g_sfull), 0.0f, 0, vec);
                vec[PVR_S3D_FRONT][0] = vec[PVR_S3D_WORLD][0] * g_flatfac;
            }
            PvrS3dCutParams cp;
            if (g_split)
                pvr_s3d_cut_setup(&cp, g_sfull, pvr_s3d_zc_at(zc, vmenus), pop, g_split_eps, (f32)pw, (f32)ph, (f32)pw / g_topw);
            pvr_soft_draw_eye_cut(f, (const f32(*)[4])vec, g_flat, np, (f32)pw / g_topw, g_vz, g_split ? &cp : NULL, &g_cut);
            snprintf(path, sizeof path, "%s/s3d_%05u_S%g_%c.ppm", g_dir, field, g_s[k], e < 0 ? 'L' : 'R');
            write_ppm(path, px, pw, ph);
        }
    pvr_soft_restore();
    printf("s3d: shot field %u render %u %dx%d polys %u flat %u (screen %u front %u far %u world %u) Zc %g%s\n", field,
           f->frame_id, pw, ph, np, nflat, ncls[PVR_S3D_SCREEN], ncls[PVR_S3D_FRONT], ncls[PVR_S3D_FAR], ncls[PVR_S3D_WORLD],
           g_rule3ds ? pvr_s3d_zc_at(zc, vmenus) : zc,
           g_menus ? " (menus)" : "");
}

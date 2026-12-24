/* Draw a kept census frame again, offline: the normal picture and both eyes of the 3DS's 3D top screen with
 * chosen settings, by the host's software rasteriser (source/platform/host/pvr_soft.c) and the 3DS's 3D own rule
 * and shifts (source/core/video/pvr_s3d.h). Research only; never part of an app or of the runner.
 *
 * Built and called by tools/research/s3d_census.py (commands "render" and "reclass"), which unpacks a kept frame
 * (.s3f) and appends the VRAM pages it references (an .s3u file). By hand:
 *   s3d_render IN.s3u OUTDIR [--s 6[,12...]] [--zc 50] [--pop 0] [--flat 100] [--glow 0] [--topw 400]
 *                            [--menus auto|0|1] [--rule 3ds|world|screen|cls:FILE] [--prefix NAME] [--mono]
 *                            [--reclass]
 *   OUTDIR/<prefix>_mono.ppm, _depth.f32 (W x H floats, 1/w), _owner.u32 (1 + polygon index per pixel, 0 background),
 *   _cls.u8 (the class of every polygon used for the eyes), and per strength S: _S<S>_L.ppm, _S<S>_R.ppm.
 *   --rule 3ds (default): the class pass of the 3DS renderer (pvr_c3d.c: one class per run of tri_poly from its
 *   first triangle, FRONT drawn as SCREEN without the pop-out); world: every polygon WORLD; screen: every polygon
 *   SCREEN (a flat picture); cls:FILE: one byte per polygon from FILE (any rule an analysis wants to try).
 *   --reclass: no pictures; compare the classes at P 0 and P 0.5 (Zc 50, no glow) that the census stored with the
 *   ones this build of pvr_s3d.h gives, print "reclass: N polygons, M differ" (exit 3 if any differ).
 * The shift of a vertex is the 3DS shader's: e * S * (frame width / topw) frame pixels times t of its class.
 * The 3DS's 3D options (docs/design/stereo-3d.md):
 *   --ex 1          the extended class rule (pvr_s3d_class_ex: the Sky Chase cursor, the Game Instruction pages as
 *                   menus; --glow 2 the sun's light at infinity in the sun levels)
 *   --split EPS     cut at the pop-out limit (pvr_s3d_cut.h) with EPS px per eye (0.12 is the 3DS's), the full
 *                   strength --sfull (default: the largest of --s)
 *   --look A|K|E    the look (pvr_s3d_look.h): A Zc as --zc; K Zc per kind of scene from the frame's record; E
 *                   Zc as --zc (no camera in a kept frame: give the following value) with P --pop (default 0.25)
 *   --focus 1       the cutscene focus's target from this frame's statistic (pvr_s3d_focus.h), capped at the look's
 *                   Zc (one frame: no controller); printed as "focus: Z_near ... target ..."
 *   --flatcut 1     also _flat.ppm and _flatcut.ppm: the picture with no shift drawn whole and drawn cut (the cut's
 *                   effect on the flat picture), and "flatcut: N pixels differ, largest step M" */
#include "core/video/ta.h"
#include "core/video/pvr_s3d.h"
#include "core/video/pvr_s3d_cut.h"
#include "core/video/pvr_s3d_look.h"
#include "core/video/pvr_s3d_focus.h"
#include "core/hw/mem.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* what pvr_soft.c and pvr_tex.c need from the runner */
u8 *g_vram;
int g_texstats = 0;
void texstats_render(const PvrFrame *f) { (void)f; }
u32 vram_map32(u32 offset32) { /* as core/hw/mem.c */
    const u32 bank_bit = 0x400000u;
    u32 bank = (offset32 & bank_bit) ? 1u : 0u;
    u32 rv = offset32 & ((VRAM_SIZE - 1) & ~(bank_bit * 2 - 1));
    rv |= (offset32 & ((bank_bit - 1) & ~3u)) * 2;
    rv |= bank * 4;
    rv |= offset32 & 3u;
    return rv;
}

/* the fog table's lookup: a copy of core/video/ta.c's pvr_fog_table (ta.c itself is the whole TA) */
f32 pvr_fog_table(const PvrFrame *f, f32 invw) {
    u32 d = PVR_REG(f, 0x005F80B8u);
    s32 e = (s8)(d & 0xFF);
    f32 dens = (f32)((d >> 8) & 0xFF) / 128.0f;
    while (e > 0) { dens *= 2.0f; e--; }
    while (e < 0) { dens *= 0.5f; e++; }
    f32 z = invw * dens;
    if (!(z >= 1.0f)) z = 1.0f;
    if (z > 255.9999f) z = 255.9999f;
    int ex = 0;
    f32 p = 1.0f;
    while (ex < 7 && z >= p * 2.0f) { p *= 2.0f; ex++; }
    f32 m = z * 16.0f / p - 16.0f;
    int mi = (int)m;
    if (mi > 15) mi = 15;
    f32 fr = m - (f32)mi;
    u32 entry = PVR_REG(f, 0x005F8200u + (u32)(ex * 16 + mi) * 4);
    f32 hi = (f32)((entry >> 8) & 0xFF), lo = (f32)(entry & 0xFF);
    return (hi + (lo - hi) * fr) / 255.0f;
}

void pvr_soft_render(const PvrFrame *f);
void pvr_soft_draw_eye(const PvrFrame *f, const f32 (*vec)[4], const u8 *cls, u32 ncls, f32 px_scale, f32 vz);
void pvr_soft_draw_eye_cut(const PvrFrame *f, const f32 (*vec)[4], const u8 *cls, u32 ncls, f32 px_scale, f32 vz,
                           const PvrS3dCutParams *cp, PvrS3dCut *ctx);
const f32 *pvr_soft_depth(void);
const u32 *pvr_soft_pixels(int *w, int *h);
extern u32 *g_pvr_soft_owner;

static void die(const char *m) { fprintf(stderr, "s3d_render: %s\n", m); exit(2); }

static void rd(FILE *fp, void *p, size_t n) { if (n && fread(p, 1, n, fp) != n) die("short file"); }

static void read_poly(FILE *fp, PvrPoly *p) {
    u32 w[7];
    rd(fp, w, 28);
    p->pcw = w[0]; p->isp = w[1]; p->tsp = w[2]; p->tcw = w[3];
    p->list = (u8)w[4]; p->user_clip = (u8)(w[4] >> 8);
    p->clip[0] = (u16)w[5]; p->clip[1] = (u16)(w[5] >> 16); p->clip[2] = (u16)w[6]; p->clip[3] = (u16)(w[6] >> 16);
}

static void write_ppm(const char *path, const u32 *px, int w, int h) {
    FILE *fp = fopen(path, "wb");
    if (!fp) die("cannot write a picture");
    fprintf(fp, "P6\n%d %d\n255\n", w, h);
    u8 *row = (u8 *)malloc((size_t)w * 3);
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            u32 c = px[y * w + x];
            row[x * 3] = (u8)(c >> 16); row[x * 3 + 1] = (u8)(c >> 8); row[x * 3 + 2] = (u8)c;
        }
        fwrite(row, 1, (size_t)w * 3, fp);
    }
    free(row);
    fclose(fp);
}

static void write_raw(const char *path, const void *p, size_t n) {
    FILE *fp = fopen(path, "wb");
    if (!fp) die("cannot write a file");
    fwrite(p, 1, n, fp);
    fclose(fp);
}

int main(int argc, char **argv) {
    if (argc < 3) die("usage: s3d_render IN.s3u OUTDIR [options] (tools/research/s3d_render.c)");
    const char *in = argv[1], *out = argv[2], *rule = "3ds", *prefix = NULL, *menus_opt = "auto";
    f32 ss[8] = {6.0f};
    int ns = 1, mono = 0, reclass = 0;
    f32 zc = 50.0f, pop = 0.0f, flat = 100.0f, topw = 400.0f;
    int glow = 0, ex_rule = 0, focus = 0, flatcut = 0;
    f32 split = -1.0f, sfull = 0.0f;
    char look = 'A';
    for (int i = 3; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "--mono")) { mono = 1; continue; }
        if (!strcmp(a, "--reclass")) { reclass = 1; continue; }
        if (!v) die("an option without its value");
        i++;
        if (!strcmp(a, "--s")) {
            ns = 0;
            for (const char *p = v; *p && ns < 8;) {
                char *e;
                ss[ns++] = strtof(p, &e);
                if (e == p) die("--s: a number list");
                p = e;
                while (*p == ',') p++;
            }
        } else if (!strcmp(a, "--zc")) zc = strtof(v, NULL);
        else if (!strcmp(a, "--pop")) pop = strtof(v, NULL);
        else if (!strcmp(a, "--flat")) flat = strtof(v, NULL);
        else if (!strcmp(a, "--glow")) glow = atoi(v);
        else if (!strcmp(a, "--ex")) ex_rule = atoi(v);
        else if (!strcmp(a, "--split")) split = strtof(v, NULL);
        else if (!strcmp(a, "--sfull")) sfull = strtof(v, NULL);
        else if (!strcmp(a, "--look")) look = v[0];
        else if (!strcmp(a, "--focus")) focus = atoi(v);
        else if (!strcmp(a, "--flatcut")) flatcut = atoi(v);
        else if (!strcmp(a, "--topw")) topw = strtof(v, NULL);
        else if (!strcmp(a, "--menus")) menus_opt = v;
        else if (!strcmp(a, "--rule")) rule = v;
        else if (!strcmp(a, "--prefix")) prefix = v;
        else die("unknown option");
    }
    /* the full strength the picture is cut for (default: the largest of --s), before the classes: the near limit and
     * the effective pop-out depend on it (pvr_s3d_zn_eff, pvr_s3d_pop_eff), as in pvr_c3d.c's post */
    if (!(sfull > 0.0f)) for (int k = 0; k < ns; k++) if (ss[k] > sfull) sfull = ss[k];
    FILE *fp = fopen(in, "rb");
    if (!fp) die("cannot read the input");
    u32 hdr[16];
    rd(fp, hdr, 64);
    if (hdr[0] != 0x46443353u || hdr[1] != 1u || hdr[2] != 64u || hdr[13] != 128u || hdr[14] != PVR_REG_WINDOW)
        die("not a census frame of version 1");
    const u32 field = hdr[3], frame_id = hdr[4], np = hdr[5], ntris = hdr[6], nord = hdr[7], npg = hdr[11];
    u8 pic[128];
    rd(fp, pic, 128);
    u32 pflags;
    memcpy(&pflags, pic + 8, 4);
    u16 frame_w;
    memcpy(&frame_w, pic + 16, 2);
    static PvrFrame fr; /* regs: 8 KB */
    PvrFrame *f = &fr;
    rd(fp, f->regs, PVR_REG_WINDOW);
    read_poly(fp, &f->bg_poly);
    rd(fp, f->bg, sizeof(PvrVert) * 3);
    PvrPoly *polys = (PvrPoly *)calloc(np ? np : 1, sizeof *polys);
    u32 *px = (u32 *)malloc((size_t)(np ? np : 1) * 16);
    PvrVert *verts = (PvrVert *)malloc((size_t)(ntris ? ntris : 1) * 3 * sizeof(PvrVert));
    u32 *tri_poly = (u32 *)malloc((size_t)(ntris ? ntris : 1) * 4), *order = (u32 *)malloc((size_t)(nord ? nord : 1) * 4);
    u32 *pref = (u32 *)malloc((size_t)(npg ? npg : 1) * 8);
    g_vram = (u8 *)calloc(VRAM_SIZE, 1);
    if (!polys || !px || !verts || !tri_poly || !order || !pref || !g_vram) die("out of memory");
    for (u32 i = 0; i < np; i++) read_poly(fp, &polys[i]);
    rd(fp, px, (size_t)np * 16);
    rd(fp, verts, (size_t)ntris * 3 * sizeof(PvrVert));
    rd(fp, tri_poly, (size_t)ntris * 4);
    rd(fp, order, (size_t)nord * 4);
    rd(fp, pref, (size_t)npg * 8);
    for (u32 k = 0; k < npg; k++) {
        u32 pg = pref[k * 2];
        if (pg >= VRAM_SIZE / 4096u) die("a page out of VRAM");
        rd(fp, g_vram + (size_t)pg * 4096u, 4096);
    }
    fclose(fp);
    f->polys = polys;
    f->verts = verts;
    f->tri_poly = tri_poly;
    f->order = order;
    f->ntris = ntris;
    f->n_opaque = hdr[8];
    f->n_punch = hdr[9];
    f->n_trans = hdr[10];
    f->has_bg = (int)hdr[12];
    f->frame_id = frame_id;
    f->vert_zmin = 1.0f;
    f->vert_zmax = 0.0f;
    int menus = !strcmp(menus_opt, "auto") ? (int)(pflags & 1u) : atoi(menus_opt);
    const f32 fw = (f32)frame_w;
    u32 gmode;
    u16 pls, plv, pact, ptile_h;
    s32 pev;
    memcpy(&gmode, pic + 20, 4);
    memcpy(&pls, pic + 24, 2);
    memcpy(&plv, pic + 26, 2);
    memcpy(&pact, pic + 28, 2);
    memcpy(&pev, pic + 32, 4);
    memcpy(&ptile_h, pic + 14, 2);
    /* the extended rule: the menus flag of the 3D rule, the look's Zc and P */
    f32 cls_pop = pop, cls_zc = zc;
    if (ex_rule) {
        menus = pvr_s3d_menus(menus, gmode);
        PvrS3dPost post;
        memset(&post, 0, sizeof post);
        post.mode = gmode, post.ls = pls, post.lv = plv, post.act = pact, post.ev = pev;
        post.ctrl = (pflags >> 7) & 1, post.p1 = (pflags >> 8) & 1, post.results = (pflags >> 4) & 1;
        post.menus = menus, post.movie = (pflags >> 5) & 1;
        PvrS3dLookCfg lc;
        pvr_s3d_look_defaults(&lc);
        lc.zc = zc, lc.pop = pvr_s3d_pop_max(pop);
        int kind = pvr_s3d_kind(&post);
        cls_zc = 50.0f;
        if (look == 'K') zc = pvr_s3d_look_kzc(&lc, kind);
        else if (look == 'E') cls_pop = 0.0f; /* E: --zc is the following value, --pop its P; the classes as Off */
        else zc = pvr_s3d_look_fixed(&lc, kind);
        printf("look: %c kind %d Zc %g P %g\n", look, kind, zc, pop);
    }

    /* the 3DS class pass (pvr_c3d.c) for a given zn, glow and pop-out */
    u8 *cls = (u8 *)malloc(np ? np : 1);
    if (!cls) die("out of memory");
    if (reclass) {
        u32 bad = 0, n = 0;
        for (int pass = 0; pass < 2; pass++) {
            f32 zn = pvr_s3d_zn(pass ? 0.5f : 0.0f, 50.0f);
            memset(cls, PVR_S3D_WORLD, np);
            u32 prev = 0xFFFFFFFFu;
            for (u32 t = 0; t < ntris; t++) {
                u32 pi = tri_poly[t];
                if (pi == prev) continue;
                prev = pi;
                if (pi < np && pi < 65536u) cls[pi] = (u8)pvr_s3d_class(&verts[t * 3], polys[pi].tsp, (int)(pflags & 1u), zn, fw, 0);
            }
            for (u32 i = 0; i < np; i++) {
                u8 stored = (u8)(px[i * 4 + 3] >> (pass ? 16 : 8));
                u32 used = px[i * 4 + 3] >> 24; /* cflags: the polygon has triangles when it was walked */
                (void)used;
                n++;
                if (stored != cls[i]) {
                    if (bad < 10)
                        printf("reclass: field %u poly %u P %s stored %u now %u\n", field, i, pass ? "0.5" : "0", stored, cls[i]);
                    bad++;
                }
            }
        }
        printf("reclass: field %u, %u polygon classes, %u differ\n", field, n, bad);
        return bad ? 3 : 0;
    }
    if (!strcmp(rule, "world")) memset(cls, PVR_S3D_WORLD, np);
    else if (!strcmp(rule, "screen")) memset(cls, PVR_S3D_SCREEN, np);
    else if (!strncmp(rule, "cls:", 4)) {
        FILE *cf = fopen(rule + 4, "rb");
        if (!cf) die("cannot read the class file");
        memset(cls, PVR_S3D_WORLD, np);
        size_t got = fread(cls, 1, np, cf);
        fclose(cf);
        if (got != np) die("the class file has fewer bytes than polygons");
    } else if (!strcmp(rule, "3ds")) {
        f32 zn = pvr_s3d_zn_eff(cls_pop, sfull, cls_zc);
        int front = pop > 0.0f && flat > 0.0f;
        PvrS3dClassIn ci = {menus, zn, fw, glow, pvr_s3d_sun_level(plv), 1};
        memset(cls, PVR_S3D_WORLD, np);
        u32 prev = 0xFFFFFFFFu;
        for (u32 t = 0; t < ntris; t++) {
            u32 pi = tri_poly[t];
            if (pi == prev) continue;
            prev = pi;
            if (pi < np && pi < 65536u) {
                int c = ex_rule ? pvr_s3d_class_ex(&verts[t * 3], polys[pi].isp, polys[pi].tsp, &ci)
                               : pvr_s3d_class(&verts[t * 3], polys[pi].tsp, menus, zn, fw, glow);
                cls[pi] = (u8)(c == PVR_S3D_FRONT && !front ? PVR_S3D_SCREEN : c);
            }
        }
    } else die("--rule: 3ds, world, screen or cls:FILE");

    char base[600], path[700];
    if (prefix) snprintf(base, sizeof base, "%s/%s", out, prefix);
    else snprintf(base, sizeof base, "%s/s3d_%07u", out, field);
    static u32 owner[2048 * 512];
    g_pvr_soft_owner = owner;
    pvr_soft_render(f);
    g_pvr_soft_owner = NULL;
    int pw, ph;
    const u32 *pix = pvr_soft_pixels(&pw, &ph);
    snprintf(path, sizeof path, "%s_mono.ppm", base);
    write_ppm(path, pix, pw, ph);
    snprintf(path, sizeof path, "%s_depth.f32", base);
    write_raw(path, pvr_soft_depth(), (size_t)pw * ph * 4);
    snprintf(path, sizeof path, "%s_owner.u32", base);
    write_raw(path, owner, (size_t)pw * ph * 4);
    snprintf(path, sizeof path, "%s_cls.u8", base);
    write_raw(path, cls, np);
    u32 ncls[PVR_S3D_NCLASS] = {0};
    for (u32 i = 0; i < np; i++) ncls[cls[i] < PVR_S3D_NCLASS ? cls[i] : PVR_S3D_WORLD]++;
    /* the cutscene focus: this frame's statistic and target (no controller: one frame) */
    if (focus) {
        PvrS3dFocusHist hh;
        pvr_s3d_focus_clear(&hh);
        u32 k = pvr_s3d_focus_stride(ntris);
        u8 *drawn = (u8 *)calloc(ntris ? ntris : 1, 1);
        if (!drawn) die("out of memory");
        for (u32 i = 0; i < nord; i++)
            if (order[i] < ntris) drawn[order[i]] = 1;
        for (u32 t = 0; t < ntris; t += k) {
            u32 pi = tri_poly[t];
            if (pi < np && cls[pi] == PVR_S3D_WORLD && drawn[t])
                pvr_s3d_focus_tri(&hh, &verts[t * 3], polys[pi].list, polys[pi].tsp, (f32)pw, (f32)ph, (f32)k);
        }
        free(drawn);
        f32 zhi = pvr_s3d_zc_at(zc, menus), znr = pvr_s3d_focus_znear(&hh, (f32)pw, (f32)ph);
        f32 tg = pvr_s3d_focus_target(znr, zhi, 0);
        printf("focus: Z_near %g target %g (glass %g, %u triangles)\n", znr, tg, zhi, hh.n);
        zc = tg;
    }
    static PvrS3dCut cutctx;
    PvrS3dCutParams cp;
    const f32 pope = pvr_s3d_pop_eff(pop, sfull); /* the job's P (pvr_c3d.c's s3d_post): the cut and the shader */
    pvr_s3d_cut_setup(&cp, sfull, pvr_s3d_zc_at(zc, menus), pope, split >= 0.0f ? split : 0.0f, (f32)pw, (f32)ph, (f32)pw / topw);
    const PvrS3dCutParams *cpp = split >= 0.0f ? &cp : NULL;
    if (flatcut) {
        f32 zero[PVR_S3D_NCLASS][4];
        memset(zero, 0, sizeof zero);
        static u32 a[2048 * 512];
        pvr_soft_draw_eye(f, (const f32(*)[4])zero, cls, np, (f32)pw / topw, 0.0f);
        memcpy(a, pix, (size_t)pw * ph * 4);
        snprintf(path, sizeof path, "%s_flat.ppm", base);
        write_ppm(path, pix, pw, ph);
        pvr_soft_draw_eye_cut(f, (const f32(*)[4])zero, cls, np, (f32)pw / topw, 0.0f, &cp, &cutctx);
        snprintf(path, sizeof path, "%s_flatcut.ppm", base);
        write_ppm(path, pix, pw, ph);
        u32 nd = 0, mx = 0;
        for (int i = 0; i < pw * ph; i++)
            if (a[i] != pix[i]) {
                nd++;
                for (int sh = 0; sh < 24; sh += 8) {
                    int d = (int)((a[i] >> sh) & 0xFF) - (int)((pix[i] >> sh) & 0xFF);
                    if (d < 0) d = -d;
                    if ((u32)d > mx) mx = (u32)d;
                }
            }
        printf("flatcut: %u pixels differ, largest step %u; cut %u triangles\n", nd, mx, cutctx.ntri);
    }
    if (!mono)
        for (int k = 0; k < ns; k++)
            for (int e = -1; e <= 1; e += 2) {
                f32 vec[PVR_S3D_NCLASS][4];
                pvr_s3d_vectors(ss[k], e, zc, pope, flat / 100.0f, menus, vec);
                pvr_soft_draw_eye_cut(f, (const f32(*)[4])vec, cls, np, (f32)pw / topw, 0.0f, cpp, &cutctx);
                snprintf(path, sizeof path, "%s_S%g_%c.ppm", base, ss[k], e < 0 ? 'L' : 'R');
                write_ppm(path, pix, pw, ph);
            }
    if (cpp) printf("cut: Zc %g zl %g, %u triangles, %u pieces, %u vertices, %u extra batches, %u past the budget, %u late, "
                    "threshold %g px\n", pvr_s3d_zc_at(zc, menus), cp.zl, cutctx.ntri, cutctx.npieces, cutctx.nv, cutctx.nbatch,
                    cutctx.over, cutctx.late, cutctx.level < 0 ? -1.0 : (double)cutctx.eps_px);
    printf("render: field %u frame %u %dx%d polys %u tris %u menus %d rule %s Zc %g pop %g flat %g classes screen %u "
           "world %u front %u far %u\n", field, frame_id, pw, ph, np, ntris, menus, rule, pvr_s3d_zc_at(zc, menus), pop,
           flat, ncls[0], ncls[1], ncls[2], ncls[3]);
    return 0;
}

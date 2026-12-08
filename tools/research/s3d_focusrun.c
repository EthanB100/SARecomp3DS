/* The cutscene focus over consecutive census frames (research; tools/research/s3d_focusrun.py).
 *
 * Reads census frames in field order (as s3d_cutproof: each an .s3f preceded by its length as a u32) and runs the
 * focus exactly as the 3DS will: the extended rule's classes, the statistic over at most 4,096 sampled WORLD triangles
 * (pvr_s3d_focus_tri), Z_near, and the controller (pvr_s3d_focus_step) with the look's fixed glass (A: 50, 40 in
 * the menus) and the fields between pictures as its clock. One line per frame:
 *   field ev lv act mode dynamic hold znear target zc n cut_tris
 * target: the frame's own target without the controller; zc: the controller's output; cut_tris: triangles the cut
 * would cut at that Zc (Pop-out Off, S 6). usage: s3d_focusrun FRAMES.bin OUT.tsv */
#include "core/video/ta.h"
#include "core/video/pvr_s3d.h"
#include "core/video/pvr_s3d_cut.h"
#include "core/video/pvr_s3d_look.h"
#include "core/video/pvr_s3d_focus.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void die(const char *m) { fprintf(stderr, "s3d_focusrun: %s\n", m); exit(2); }

int main(int argc, char **argv) {
    if (argc < 3) die("usage: s3d_focusrun FRAMES.bin OUT.tsv");
    FILE *in = fopen(argv[1], "rb"), *out = fopen(argv[2], "w");
    if (!in || !out) die("cannot open the files");
    u8 *buf = NULL, *cls = NULL, *drawn = NULL;
    size_t cap = 0, ccap = 0, dcap = 0;
    u32 len, lastfield = 0;
    int first = 1;
    PvrS3dFocusState st;
    memset(&st, 0, sizeof st);
    static PvrS3dCut cut;
    fprintf(out, "field\tev\tlv\tact\tmode\tdynamic\thold\tznear\ttarget\tzc\tn\tcut_tris\n");
    while (fread(&len, 4, 1, in) == 1) {
        if (len > cap) { cap = len; buf = (u8 *)realloc(buf, cap); if (!buf) die("out of memory"); }
        if (fread(buf, 1, len, in) != len) die("short file");
        const u32 *h = (const u32 *)buf;
        u32 field = h[3], np = h[5], nt = h[6], nord = h[7];
        const u8 *pic = buf + 64;
        u32 pflags, mode;
        u16 tile_h, frame_w, ls, lv, act;
        s32 ev;
        memcpy(&pflags, pic + 8, 4);
        memcpy(&tile_h, pic + 14, 2);
        memcpy(&frame_w, pic + 16, 2);
        memcpy(&mode, pic + 20, 4);
        memcpy(&ls, pic + 24, 2);
        memcpy(&lv, pic + 26, 2);
        memcpy(&act, pic + 28, 2);
        memcpy(&ev, pic + 32, 4);
        size_t o = 64 + 128 + 8192 + 28 + 84;
        const u32 *pw = (const u32 *)(buf + o);
        o += 28 * (size_t)np + 16 * (size_t)np;
        const PvrVert *v = (const PvrVert *)(buf + o);
        o += 84 * (size_t)nt;
        const u32 *tri_poly = (const u32 *)(buf + o);
        o += 4 * (size_t)nt;
        const u32 *order = (const u32 *)(buf + o);
        if (np > ccap) { ccap = np + 1024; cls = (u8 *)realloc(cls, ccap); if (!cls) die("out of memory"); }
        if (nt > dcap) { dcap = nt + 1024; drawn = (u8 *)realloc(drawn, dcap); if (!drawn) die("out of memory"); }
        int menus = pvr_s3d_menus((int)(pflags & 1u), mode);
        f32 fw = (f32)frame_w, fh = (f32)(tile_h < 480 ? tile_h : 480);
        PvrS3dClassIn ci = {menus, pvr_s3d_zn(0.0f, 50.0f), fw, 0, 0, 1};
        memset(cls, PVR_S3D_WORLD, np);
        u32 prev = 0xFFFFFFFFu;
        for (u32 t = 0; t < nt; t++) {
            u32 pi = tri_poly[t];
            if (pi == prev) continue;
            prev = pi;
            if (pi < np) cls[pi] = (u8)pvr_s3d_class_ex(&v[t * 3], pw[pi * 7 + 1], pw[pi * 7 + 2], &ci);
        }
        memset(drawn, 0, nt);
        for (u32 i = 0; i < nord; i++)
            if (order[i] < nt) drawn[order[i]] = 1;
        PvrS3dFocusHist hh;
        pvr_s3d_focus_clear(&hh);
        u32 k = pvr_s3d_focus_stride(nt);
        for (u32 t = 0; t < nt; t += k) {
            u32 pi = tri_poly[t];
            if (pi < np && cls[pi] == PVR_S3D_WORLD && drawn[t])
                pvr_s3d_focus_tri(&hh, &v[t * 3], pw[pi * 7 + 4] & 0xFF, pw[pi * 7 + 2], fw, fh, (f32)k);
        }
        f32 zhi = menus ? 40.0f : 50.0f;
        f32 znr = pvr_s3d_focus_znear(&hh, fw, fh);
        PvrS3dFocusIn fi;
        fi.dynamic = pvr_s3d_focus_dynamic(ev, (int)((pflags >> 4) & 1), menus, mode, ls, (int)((pflags >> 5) & 1));
        fi.hold = ls == 0x10 || ls == 6 || ls == 8 || ((pflags >> 5) & 1);
        fi.key[0] = (u32)ev, fi.key[1] = lv, fi.key[2] = act, fi.key[3] = mode;
        fi.zc_hi = zhi;
        fi.znear = znr;
        fi.fields = first ? 1 : field - lastfield;
        f32 tg = pvr_s3d_focus_target(znr, zhi, st.pulling);
        f32 zc = pvr_s3d_focus_step(&st, &fi);
        /* what the cut does at that Zc (Pop-out Off, S 6) */
        PvrS3dCutParams cp;
        pvr_s3d_cut_setup(&cp, 6.0f, zc, 0.0f, PVR_S3D_CUT_EPS, fw, fh, fw / 400.0f);
        pvr_s3d_cut_begin(&cut, &cp);
        for (int pass = 0; pass < 2; pass++) { /* the counting pass, then the cut */
            if (pass) pvr_s3d_cut_plan_end(&cut);
            for (u32 i = 0; i < nord; i++) {
                u32 t = order[i], pi = tri_poly[t];
                if (pi >= np || cls[pi] != PVR_S3D_WORLD) continue;
                PvrS3dCutWhere wh = {pi, i, 1};
                if (!pass) {
                    pvr_s3d_cut_plan(&cut, &v[t * 3], &wh);
                    continue;
                }
                int m = pvr_s3d_cut_mask(&cut.p, &v[t * 3]);
                if (!m) continue;
                PvrS3dCutOut co;
                pvr_s3d_cut_tri(&cut, &v[t * 3], m, &wh, &co);
            }
        }
        fprintf(out, "%u\t%d\t%u\t%u\t%u\t%d\t%d\t%.3f\t%.3f\t%.3f\t%u\t%u\n", field, ev, lv, act, mode, fi.dynamic, fi.hold,
                znr, tg, zc, hh.n, cut.ntri);
        lastfield = field;
        first = 0;
    }
    fclose(in);
    fclose(out);
    return 0;
}

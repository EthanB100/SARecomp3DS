/* The extended class rule (pvr_s3d_class_ex) compiled, over the census's candidate records (research;
 * tools/research/s3d_reclass2.py).
 *
 * usage: s3d_reclass2 IN.bin OUT.bin
 * IN: records of 14 u32/f32: x[3], y[3], z (the polygon's first triangle, one 1/w), isp, tsp, game mode, level,
 * pvr_hud_menus() at the post, the frame's width, the event (-1 none). OUT: 4 bytes per record, the class of
 *   0  the base rule (pvr_s3d_class: P 0, Zc 50, glow 0)
 *   1  the extended rule, the cursor change and the Game Instruction pages (pvr_s3d_class_ex, glow 0)
 *   2  the extended rule with stereo_glow=2 (the sun's light at infinity in the sun levels, outside events)
 *   3  the extended rule at P 0.5 with stereo_glow=2 (the near bound and FRONT move with the pop-out)
 * as the 3DS takes them (pvr_s3d.h compiled), for the Python port to compare. */
#include "core/video/ta.h"
#include "core/video/pvr_s3d.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Rec { f32 x[3], y[3], z; u32 isp, tsp, mode, lv, menus; f32 fw; s32 ev; } Rec;

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: s3d_reclass2 IN.bin OUT.bin\n"); return 2; }
    FILE *in = fopen(argv[1], "rb"), *out = fopen(argv[2], "wb");
    if (!in || !out) { fprintf(stderr, "s3d_reclass2: cannot open the files\n"); return 2; }
    Rec r;
    while (fread(&r, sizeof r, 1, in) == 1) {
        PvrVert v[3];
        memset(v, 0, sizeof v);
        for (int k = 0; k < 3; k++) v[k].x = r.x[k], v[k].y = r.y[k], v[k].z = r.z;
        u8 c[4];
        c[0] = (u8)pvr_s3d_class(v, r.tsp, (int)r.menus, pvr_s3d_zn(0.0f, 50.0f), r.fw, 0);
        PvrS3dClassIn in2 = {pvr_s3d_menus((int)r.menus, r.mode), pvr_s3d_zn(0.0f, 50.0f), r.fw, 0,
                             pvr_s3d_sun_at(r.lv, r.ev), 1};
        c[1] = (u8)pvr_s3d_class_ex(v, r.isp, r.tsp, &in2);
        in2.glow = 2;
        c[2] = (u8)pvr_s3d_class_ex(v, r.isp, r.tsp, &in2);
        in2.zn = pvr_s3d_zn(0.5f, 50.0f);
        c[3] = (u8)pvr_s3d_class_ex(v, r.isp, r.tsp, &in2);
        fwrite(c, 1, 4, out);
    }
    fclose(in);
    fclose(out);
    return 0;
}

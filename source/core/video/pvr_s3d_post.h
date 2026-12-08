#pragma once
/* Stereo 3D: the game values the looks (pvr_s3d_look.h) read at the post, from main RAM. Shared by the 3DS (the
 * emulation thread at STARTRENDER, where RAM reads are allowed) and the host's model (stereo_soft.c), so both read
 * the same addresses the same way. Reads only.
 *
 *   0x8C7608B0 u32 game mode, 0x8C7492F4 u16 level state, 0x8C7492FA u16 level, 0x8C7492FC u16 act,
 *   0x8C19C030 s32 event (-1 none), 0x8C19E2E8 u8 control on, 0x8C19E2E9 u8 player 1's controller on
 *   (core/game/scene.h);
 *   0x8C788904 f32[3] the camera's position, 0x8C788910 f32[3] its unit view direction (the depth row of Ninja's
 *   view matrix at 0x8C8E9E60); 0x8C78C548 u32 the first player object, its position at +0x20 f32[3].
 * The results latch, the menus flag (pvr_s3d_menus), a movie, the time step and the app's menu are the caller's:
 * pvr_s3d_post_read leaves them as they are. */
#include "core/types.h"
#include "core/video/pvr_s3d_look.h"
#include <string.h>

#define PVR_S3D_A_CAMPOS 0x8C788904u
#define PVR_S3D_A_CAMDIR 0x8C788910u
#define PVR_S3D_A_PLAYER 0x8C78C548u

static inline u32 pvr_s3d_rd(const u8 *ram, u32 size, u32 a, int n) {
    u32 v = 0;
    u32 o = a & (size - 1);
    if (o + (u32)n > size) return 0;
    memcpy(&v, ram + o, (size_t)n);
    return v;
}

static inline f32 pvr_s3d_rdf(const u8 *ram, u32 size, u32 a) {
    u32 u = pvr_s3d_rd(ram, size, a, 4);
    f32 f;
    memcpy(&f, &u, 4);
    return f;
}

/* ram: main RAM (size bytes, a power of two; 0x0C000000 and its mirrors map to offset 0). */
static inline void pvr_s3d_post_read(PvrS3dPost *p, const u8 *ram, u32 size) {
    p->mode = pvr_s3d_rd(ram, size, 0x8C7608B0u, 4);
    p->ls = pvr_s3d_rd(ram, size, 0x8C7492F4u, 2);
    p->lv = pvr_s3d_rd(ram, size, 0x8C7492FAu, 2);
    p->act = pvr_s3d_rd(ram, size, 0x8C7492FCu, 2);
    p->ev = (s32)pvr_s3d_rd(ram, size, 0x8C19C030u, 4);
    p->ctrl = pvr_s3d_rd(ram, size, 0x8C19E2E8u, 1) != 0;
    p->p1 = pvr_s3d_rd(ram, size, 0x8C19E2E9u, 1) != 0;
    for (int k = 0; k < 3; k++) {
        p->cam[k] = pvr_s3d_rdf(ram, size, PVR_S3D_A_CAMPOS + 4u * (u32)k);
        p->dir[k] = pvr_s3d_rdf(ram, size, PVR_S3D_A_CAMDIR + 4u * (u32)k);
    }
    p->cam_ok = 1;
    u32 pl = pvr_s3d_rd(ram, size, PVR_S3D_A_PLAYER, 4);
    p->player_ok = ((pl & 0x1FFFFFFFu) >> 24) == 0x0Cu && (pl & (size - 1)) + 0x2Cu <= size;
    for (int k = 0; k < 3; k++) p->pos[k] = p->player_ok ? pvr_s3d_rdf(ram, size, pl + 0x20u + 4u * (u32)k) : 0.0f;
}

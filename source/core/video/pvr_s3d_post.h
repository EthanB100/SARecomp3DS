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
 * pvr_s3d_post_read leaves them as they are.
 *
 * In the game's menus only (game modes 0xA and 0xB), pvr_s3d_sel_read: the character select, by the game's own state.
 *   0x8C960AE8 u32 the task that runs the menus, 0x8C960DC0 u32 the character select's; each task's own data is at
 *   [+0x2C]. The menus' data: +4 u32 the page that is open (1: the character select), +8 u32 the one before it, which
 *   fades out, +0xC u32 the last one that has faded in. The character select's: +0xC f32 the view distance of its page.
 * (The addresses from the rebuilt game code, github.com/reshaped/sonic-adventure, checked against recorded walks.) */
#include "core/types.h"
#include "core/video/pvr_s3d_look.h"
#include "core/video/pvr_s3d_menu.h"
#include <string.h>

#define PVR_S3D_A_CAMPOS 0x8C788904u
#define PVR_S3D_A_CAMDIR 0x8C788910u
#define PVR_S3D_A_PLAYER 0x8C78C548u
#define PVR_S3D_A_MENUTASK 0x8C960AE8u
#define PVR_S3D_A_SELTASK 0x8C960DC0u
#define PVR_S3D_PAGE_SEL 1u /* the character select's number among the pages */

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

/* The own data of the task that the pointer at a names, 0 when there is none (both in main RAM and on whole words). */
static inline u32 pvr_s3d_task_data(const u8 *ram, u32 size, u32 a) {
    const u32 t = pvr_s3d_rd(ram, size, a, 4);
    if (((t & 0x1FFFFFFFu) >> 24) != 0x0Cu || (t & 3u)) return 0;
    const u32 d = pvr_s3d_rd(ram, size, t + 0x2Cu, 4);
    return ((d & 0x1FFFFFFFu) >> 24) != 0x0Cu || (d & 3u) ? 0 : d;
}

/* The character select as the game has it now (pvr_s3d_menu.h PvrS3dSel). Only while it is the open page or the one
 * that fades out; what else may lie at those addresses while the menus are not loaded (the title) says no page. */
static inline PvrS3dSel pvr_s3d_sel_read(const u8 *ram, u32 size) {
    PvrS3dSel sel = {0.0f, 0};
    const u32 menus = pvr_s3d_task_data(ram, size, PVR_S3D_A_MENUTASK), own = pvr_s3d_task_data(ram, size, PVR_S3D_A_SELTASK);
    if (!menus || !own) return sel;
    const u32 open = pvr_s3d_rd(ram, size, menus + 4u, 4), last = pvr_s3d_rd(ram, size, menus + 8u, 4);
    if (open != PVR_S3D_PAGE_SEL && last != PVR_S3D_PAGE_SEL) return sel;
    const f32 z = pvr_s3d_rdf(ram, size, own + 0xCu);
    if (!(z > 2.0f * PVR_S3D_M_APART && z < 1e6f)) return sel;
    sel.z = z;
    sel.win = open == PVR_S3D_PAGE_SEL && pvr_s3d_rd(ram, size, menus + 0xCu, 4) == PVR_S3D_PAGE_SEL;
    return sel;
}

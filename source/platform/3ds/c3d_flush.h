/* Data cache flush for what the GPU reads (vertex and index buffers, textures, command data), shared by the
 * renderer (pvr_c3d.c) and the bottom screen (bottom_c3d.c).
 *
 * Two methods, config flush (hw.h; pvr_c3d.c decides at init, g_c3d_flush_svc):
 *   0  GSPGPU_FlushDataCache: an IPC to the GSP module, which flushes the range in our process
 *      (svcFlushProcessDataCache on its side); the caller blocks until the module has run (today's behaviour).
 *   1  svcFlushProcessDataCache(CUR_PROCESS_HANDLE, ...): the same kernel flush, called directly (our exheader
 *      allows SVC 84, cia/sarecomp3ds.rsf), no round trip. Taken only when the probe at renderer init
 *      (flush_probe in pvr_c3d.c) saw the call succeed; otherwise the IPC stays.
 * C3D_TexFlush is the IPC in citro3d's code: c3d_flush_tex() does its job with either method.
 *
 * c3d_flush() also counts calls and ticks in the hardware test (g_c3d_flush_calls/_ticks, the
 * "gpu: flush" lines); c3d_flush_raw() does not (other threads: the picture loader). */
#pragma once

#include <3ds.h>
#include <citro3d.h>

#include "hw.h"

extern int g_c3d_flush_svc;    /* 1: svcFlushProcessDataCache, 0: GSPGPU_FlushDataCache */
extern u32 g_c3d_flush_calls;  /* the hardware test: flushes made through c3d_flush (running total) */
extern u64 g_c3d_flush_ticks;  /* ... and the ticks they took */
extern u32 g_c3d_flush_fails;  /* svcFlushProcessDataCache calls that failed after a good probe (flush then stays on the IPC) */

static inline void c3d_flush_raw(const void *p, u32 n) {
    if (g_c3d_flush_svc) {
        if (!n) return;
        if (R_SUCCEEDED(svcFlushProcessDataCache(CUR_PROCESS_HANDLE, (u32)p, n))) return;
        /* the SVC worked at init but refuses this range: this and every later flush goes through the GSP */
        g_c3d_flush_svc = 0;
        g_c3d_flush_fails++;
    }
    GSPGPU_FlushDataCache(p, n);
}

#if HWTEST
static inline void c3d_flush(const void *p, u32 n) {
    u64 t0 = svcGetSystemTick();
    c3d_flush_raw(p, n);
    g_c3d_flush_ticks += svcGetSystemTick() - t0;
    g_c3d_flush_calls++;
}
#else
#define c3d_flush c3d_flush_raw
#endif

/* C3D_TexFlush: the texture's texels (all mip levels), not for a texture in VRAM */
static inline void c3d_flush_tex(C3D_Tex *t) {
    if (!g_c3d_flush_svc) {
#if HWTEST
        u64 t0 = svcGetSystemTick();
        C3D_TexFlush(t);
        g_c3d_flush_ticks += svcGetSystemTick() - t0;
        g_c3d_flush_calls++;
#else
        C3D_TexFlush(t);
#endif
        return;
    }
    if ((u32)t->data - 0x1F000000u < 0x600000u) return; /* VRAM: nothing to flush (as C3D_TexFlush) */
    c3d_flush(t->data, C3D_TexCalcTotalSize(t->size, t->maxLevel));
}

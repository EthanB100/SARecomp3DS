#pragma once
/* A picture drawn before its turn: its way from the drawing targets to the screens (config present_early; pvr_c3d.c
 * "drawn early, shown in turn", docs/design/rendering.md). Included by pvr_c3d.c and by tests/early_pic_check.c, which
 * runs it against a model of the queue, the chip and the screens.
 *
 * Such a picture's C3D frame ends without a copy (its targets are not marked as drawn on any more), so nothing of it has
 * reached a screen's buffer when its turn comes. Its copies then go straight into citro3d's GX queue, behind whatever the
 * chip still has to do for it: libctru takes a command for a queue that runs, and starts one that has run dry. The
 * emulation thread never waits there. The screens' buffers are swapped when the last copy is done.
 *
 * The swap is made on libctru's GSP thread, from the queue's callback, as citro3d makes its own. That thread runs on the
 * emulation thread's core with a higher priority: a callback can come between any two steps of early_copy, but the
 * emulation thread never sees one half done. The queue counts its finished commands (lastEntry), and the swap is due from
 * the count on that includes the last copy: when the drawing ends in the middle of early_copy, nothing is swapped. */

typedef struct EarlySwap {
    u32 at;           /* the queue's count of finished commands at which the swap is due; 0: none is owed */
    u8 pair, bottom;  /* the picture has a right eye; the bottom screen's picture goes with it */
    u64 t0;           /* the tick of the game's flip to it (0: not timed) */
} EarlySwap;
static volatile EarlySwap g_eswap;
static volatile u64 g_frame_t0;            /* the same of a picture that citro3d copies and swaps itself, in its frame */
static volatile u32 g_swap_n, g_swap_us;   /* pictures timed, and their microseconds from the game's flip to the swap */
static void (*g_gxq_citro)(gxCmdQueue_s *); /* citro3d's own callback: its clock and its swaps */

#ifndef EARLY_STEP
#define EARLY_STEP() ((void)0) /* the test: here the GSP thread may run */
#endif
#define EARLY_COPIES 3u        /* the most one picture has: two eyes and the bottom screen */

static void swap_timed(u64 t0) {
    if (!t0) return;
    g_swap_us += (u32)((svcGetSystemTick() - t0) * 1000u / (SYSCLOCK_ARM11 / 1000u));
    g_swap_n++;
}

/* The GSP thread, whenever the queue has run dry. */
static void gxq_done(gxCmdQueue_s *q) {
    if (g_gxq_citro) g_gxq_citro(q);
    if (g_frame_t0) { /* set just before the C3D_FrameEnd that starts the queue: all of the frame is done */
        swap_timed(g_frame_t0);
        g_frame_t0 = 0;
    }
    const u32 at = __atomic_load_n(&g_eswap.at, __ATOMIC_ACQUIRE);
    if (!at || q->lastEntry < at) return;
    g_eswap.at = 0;
    gfxScreenSwapBuffers(GFX_TOP, g_eswap.pair);
    if (g_eswap.bottom) gfxScreenSwapBuffers(GFX_BOTTOM, false);
    swap_timed(g_eswap.t0);
}

/* once, after C3D_Init: the queue tells us too */
static void gxq_watch(gxCmdQueue_s *q) {
    if (q->callback == gxq_done) return;
    g_gxq_citro = q->callback;
    q->callback = gxq_done;
}

/* nothing is left for the chip to do (a look, no wait) */
static inline int gxq_idle(const gxCmdQueue_s *q) {
    const volatile gxCmdQueue_s *v = q;
    return v->lastEntry >= v->numEntries;
}

static void early_copy_one(C3D_RenderTarget *t) {
    C3D_FrameBufTransfer(&t->frameBuf, t->screen, t->side, t->transferFlags); /* as C3D_FrameEnd copies a target */
    EARLY_STEP();
}

/* The copies of a picture that is drawn, or that the chip still draws, and the swap after them. left: the top screen's
 * target; right: the right eye's, or NULL; bottom: the bottom screen's, or NULL. The queue has room for them (EARLY_COPIES),
 * and the screen's mode is set already: the addresses of its buffers go by it. */
static void early_copy(gxCmdQueue_s *q, C3D_RenderTarget *left, C3D_RenderTarget *right, C3D_RenderTarget *bottom, u64 t0) {
    gxCmdQueueRun(q); /* a copy that citro3d waited for outside a frame (a shot of the bottom screen) has stopped it */
    g_eswap.pair = right != NULL;
    g_eswap.bottom = bottom != NULL;
    g_eswap.t0 = t0;
    EARLY_STEP();
    /* before the copies: the last one may be done before its call is back */
    __atomic_store_n(&g_eswap.at, (u32)q->numEntries + 1u + (right != NULL) + (bottom != NULL), __ATOMIC_RELEASE);
    EARLY_STEP();
    if (bottom) early_copy_one(bottom);
    if (right) early_copy_one(right);
    early_copy_one(left);
}

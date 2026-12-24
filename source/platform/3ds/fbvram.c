/* The top screen's two pictures in video memory (config fbvram, docs/design/rendering.md "The top screen's pictures").
 *
 * libctru makes the screens' buffers in main memory, or with gfxInit's flag all four in video memory. This wants only the
 * top screen's there: the screen reads its picture 60 times a second, 34.5 MB a second at 800 dots or in 3D, and in main
 * memory every one of those reads stands in the way of the processors. The bottom screen's stay in main memory, where the
 * text console and bottom_c3d.c write them with the processor.
 *
 * THE RULE: only the chip writes a top buffer. An installed title may read video memory but not write it
 * (cia/sarecomp3ds.rsf, MemoryMapping "1f000000-1f5fffff:r"; Luma3DS maps it the same way for a .3dsx), so on a console
 * one processor write to a top buffer ends the program. Azahar lets the write pass, so no run on the PC finds one.
 * tests/fbvram_check.py knows every place in the sources that takes a top buffer's address and fails at a new one.
 *
 * How: gfxInitDefault takes its buffers with linearAlloc and gives them back with linearFree, so the apps link with
 * -Wl,--wrap for both (Makefile). While fbvram_gfx_init runs gfxInitDefault, a request of exactly a top buffer's size is
 * answered with one buffer from each bank of video memory; every other call of the program passes unchanged. The chip
 * makes the two black before libctru shows the first of them. Taken before every other piece of video memory, they lie at
 * the start of the banks, clear of the three places the system copies the screens to for the HOME Menu. */
#include "hw.h"

#include <stdio.h>

#define FB_TOP_BYTES (240u * 800u * 3u) /* what gfxInitDefault asks for: BGR8, 800 columns in every mode */
#define FB_FILL_MS 100                  /* longest wait for the chip's two fills (well under 1 ms each) */

void *__real_linearAlloc(size_t size);
void __real_linearFree(void *mem);
Result __real_GSPGPU_FlushDataCache(const void *adr, u32 size);
bool __real_gspPresentBuffer(unsigned screen, unsigned swap, const void *fb_a, const void *fb_b, u32 stride, u32 mode);

static int g_fbv_asked;          /* gfxInitDefault runs and the top buffers are to go into video memory */
static void *g_fbv[2];           /* the two buffers in video memory, NULL while they lie in main memory */
static int g_fbv_given;          /* how many of them gfxInitDefault has had */
static const char *g_fbv_why = "not made yet"; /* for the log: why they lie in main memory */
static u32 g_fbv_fill_us;        /* how long the chip's fills took, 0: one did not report in time */
static volatile u32 g_fbv_filled;

/* the GSP thread */
static void fbv_fill_cb(void *unused) { (void)unused; __atomic_store_n(&g_fbv_filled, 1u, __ATOMIC_RELEASE); }

/* Both buffers black by the chip: gspInit has run (gfxInit calls it first) and no GX queue is bound yet, so a command
 * goes straight to GSP. One after the other: a fill of one buffer reports as PSC0, a fill of two at once may report as
 * PSC0 alone (it does in Azahar, and libctru's own queue never counts PSC1). With a time limit: a start must not hang
 * here, and the worst of an unfinished fill is what another title left in video memory, shown until the first picture. */
static void fbv_black(void) {
    const u64 t0 = svcGetSystemTick();
    u64 t = t0;
    int done = 0;
    for (int i = 0; i < 2; i++) {
        u32 *a = (u32 *)g_fbv[i];
        __atomic_store_n(&g_fbv_filled, 0u, __ATOMIC_RELEASE);
        gspSetEventCallback(GSPGPU_EVENT_PSC0, fbv_fill_cb, NULL, true);
        GX_MemoryFill(a, 0, a + FB_TOP_BYTES / 4u, GX_FILL_TRIGGER | GX_FILL_32BIT_DEPTH, NULL, 0, NULL, 0);
        while (!__atomic_load_n(&g_fbv_filled, __ATOMIC_ACQUIRE) && (t - t0) / TICKS_PER_MS < FB_FILL_MS) {
            svcSleepThread(100000);
            t = svcGetSystemTick();
        }
        done += __atomic_load_n(&g_fbv_filled, __ATOMIC_ACQUIRE) != 0;
    }
    gspSetEventCallback(GSPGPU_EVENT_PSC0, NULL, NULL, true);
    g_fbv_fill_us = done == 2 ? (u32)((double)(t - t0) * 1000.0 / TICKS_PER_MS) + 1u : 0;
}

void *__wrap_linearAlloc(size_t size) {
    if (!g_fbv_asked || size != FB_TOP_BYTES || g_fbv_given >= 2) return __real_linearAlloc(size);
    if (!g_fbv_given) { /* both or none */
        g_fbv[0] = vramAllocAt(FB_TOP_BYTES, VRAM_ALLOC_A);
        g_fbv[1] = vramAllocAt(FB_TOP_BYTES, VRAM_ALLOC_B);
        if (!g_fbv[0] || !g_fbv[1]) {
            if (g_fbv[0]) vramFree(g_fbv[0]);
            if (g_fbv[1]) vramFree(g_fbv[1]);
            g_fbv[0] = g_fbv[1] = NULL;
            g_fbv_asked = 0;
            g_fbv_why = "no room in video memory";
            return __real_linearAlloc(size);
        }
        fbv_black();
    }
    return g_fbv[g_fbv_given++];
}

void __wrap_linearFree(void *mem) {
    if (!fbvram_is(mem)) {
        __real_linearFree(mem);
        return;
    }
    vramFree(mem); /* gfxExit's */
    for (int i = 0; i < 2; i++)
        if (g_fbv[i] == mem) g_fbv[i] = NULL;
}

/* libctru flushes the processor's cache for both screens' buffers (gfxFlushBuffers, a newline on the text console). The
 * processor never wrote a buffer in video memory, so nothing of it waits in the cache: nothing to ask of GSP. */
Result __wrap_GSPGPU_FlushDataCache(const void *adr, u32 size) {
    if (fbvram_is(adr)) return 0;
    return __real_GSPGPU_FlushDataCache(adr, size);
}

/* The screen's read bursts: libctru sets bits 8 and 9 of the mode for buffers in video memory and bit 8 alone for main
 * memory, by its one flag for all four buffers. Here each buffer gets its own. */
bool __wrap_gspPresentBuffer(unsigned screen, unsigned swap, const void *fb_a, const void *fb_b, u32 stride, u32 mode) {
    if (fbvram_is(fb_a)) mode |= 3u << 8;
    return __real_gspPresentBuffer(screen, swap, fb_a, fb_b, stride, mode);
}

/* Where this start wants them: NULL video memory, else why main memory. Before hw_sys_detect has run, so the model is
 * asked for here (libctru remembers the answer). */
static const char *fbv_plan(void) {
    bool n3 = false;
    APT_CheckNew3DS(&n3);
    if (g_cfg.fbvram == 0) return "fbvram=0";
    if (g_cfg.fbvram < 0 && !n3) return "not a New 3DS";
    /* 480 x 800 targets, two eyes and these do not fit into the two banks (pvr_c3d.c top_target_create, s3d_make) */
    if (g_cfg.ssaa >= 0 ? g_cfg.ssaa : n3) return "supersampling needs the room";
    return NULL;
}

void fbvram_gfx_init(void) {
    g_fbv_why = fbv_plan();
    g_fbv_asked = !g_fbv_why;
    g_fbv_given = 0;
    g_fbv[0] = g_fbv[1] = NULL;
    g_fbv_fill_us = 0;
    gfxInitDefault();
    if (g_fbv_asked && g_fbv_given != 2 && !g_fbv_why) g_fbv_why = "libctru did not ask for them"; /* never expected */
    g_fbv_asked = 0;
}

int fbvram_moved(void) { return (g_fbv[0] != NULL) != (fbv_plan() == NULL); }

void fbvram_log(void) {
    if (g_fbv[0] && g_fbv[1]) {
        char fill[40];
        if (g_fbv_fill_us) snprintf(fill, sizeof fill, "in %lu us", (unsigned long)g_fbv_fill_us);
        else snprintf(fill, sizeof fill, "NOT REPORTED in %d ms", FB_FILL_MS);
        hwlog_printf("sys: top screen's pictures in video memory (%08lX, %08lX; black by the chip %s), %luK of it left, "
                     "config fbvram %d\n", (unsigned long)g_fbv[0], (unsigned long)g_fbv[1], fill,
                     (unsigned long)(vramSpaceFree() >> 10), g_cfg.fbvram);
    } else hwlog_printf("sys: top screen's pictures in main memory: %s, config fbvram %d\n", g_fbv_why ? g_fbv_why : "?",
                        g_cfg.fbvram);
}

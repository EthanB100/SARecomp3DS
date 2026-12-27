/* Check of the player's own bottom pictures (source/platform/3ds/bottom_c3d.c) when memory is short in play, run on the
 * PC: host only, no game data. A picture needs a texture of 256 KB, and two are kept. Both are made at the start, while
 * tens of MB are free; earlier versions made each at its first use, where a moment without a free block of that size
 * switched the player's pictures off.
 *
 * The second part: when the bottom screen is drawn again, and that the new place's name and picture come together. It is
 * drawn only when something on it changed (bg_news, asked at every present), so a new picture that nobody notices never
 * comes. Until it is there neither the former place's picture nor the new name shows (g_bg_wait).
 *
 * The third part: the app closed while the loader still has a request before it. An older signal that waits makes
 * libctru's LightEvent_Signal return at once, without a barrier: the loader may take that one, not see yet that it is to
 * end, and sleep for good, and the exit waits for it without a limit.
 *
 * bottom_bg_frag.inc is cut out of bottom_c3d.c unchanged by tests/cut_functions.py: bg_tex_make, bg_init, bg_exit,
 * bg_news and bg_service, the call of each bottom pass. The memory (a number of free blocks), the loader thread (it reads
 * a picture between two passes), the cores and the log are models here. tests/run.sh also builds a copy without the
 * start's textures, one that compares the slots' states alone, one whose name does not wait and one without the barrier at the
 * exit, as before: all must fail.
 * usage: bottom_bg     exit code: 1 if any check failed. */
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/types.h"
#include "core/game/bottom_info.h"

/* ---- the system calls ---- */
typedef int32_t Result;
#define R_FAILED(r) ((r) < 0)
typedef struct { void *data; u32 size; } C3D_Tex;
typedef struct { int set; } LightEvent;
typedef int *Thread;
enum { GPU_RGB565, GPU_NEAREST, GPU_CLAMP_TO_EDGE, RESET_ONESHOT };
#define CUR_THREAD_HANDLE 0
#define U64_MAX UINT64_MAX
static int g_blocks;               /* free blocks of 256 KB */
static int g_thread_fails;         /* thread starts that fail */
static int g_threads, g_made;      /* threads alive, textures alive */
static char g_log[4096];
static void hwlog_printf(const char *fmt, ...) {
    va_list ap;
    const size_t n = strlen(g_log);
    va_start(ap, fmt);
    vsnprintf(g_log + n, sizeof g_log - n, fmt, ap);
    va_end(ap);
}
static bool C3D_TexInit(C3D_Tex *t, u32 w, u32 h, int fmt) {
    (void)fmt;
    if (g_blocks <= 0) return false;
    g_blocks--, g_made++;
    t->size = w * h * 2;
    t->data = malloc(t->size);
    return t->data != NULL;
}
static void C3D_TexDelete(C3D_Tex *t) { free(t->data); g_blocks++, g_made--; }
static void C3D_TexSetFilter(C3D_Tex *t, int a, int b) { (void)t, (void)a, (void)b; }
static void C3D_TexSetWrap(C3D_Tex *t, int a, int b) { (void)t, (void)a, (void)b; }
static void c3d_flush(const void *p, u32 n) { (void)p, (void)n; }
static void LightEvent_Init(LightEvent *e, int t) { (void)t; e->set = 0; }
static volatile int g_bg_quit; /* bottom_c3d.c's, below; what the loader's core surely sees of it: at the last barrier */
static int g_quit_seen, g_sleeps; /* g_sleeps: the loader took an older signal, saw nothing of the exit and sleeps */
static void t_sync(void) { g_quit_seen = g_bg_quit; }
#define __sync_synchronize() t_sync()
static void LightEvent_Signal(LightEvent *e) {
    if (e->set && g_quit_seen != g_bg_quit) g_sleeps = 1;
    e->set = 1;
}
static Result svcGetThreadPriority(s32 *p, int h) { (void)h; *p = 0x30; return 0; }
static u32 g_cpu_pct;
static Result APT_GetAppCpuTimeLimit(u32 *p) { *p = g_cpu_pct; return 0; }
static Result APT_SetAppCpuTimeLimit(u32 p) { g_cpu_pct = p; return 0; }
static Thread threadCreate(void (*fn)(void *), void *arg, size_t stack, s32 prio, int core, bool detached) {
    static int alive;
    (void)fn, (void)arg, (void)stack, (void)prio, (void)core, (void)detached;
    if (g_thread_fails > 0) { g_thread_fails--; return NULL; }
    g_threads++;
    return &alive;
}
static Result threadJoin(Thread t, u64 ns) { (void)t, (void)ns; g_threads--; return 0; }
static void threadFree(Thread t) { (void)t; }

/* ---- bottom_c3d.c's own state, as there ---- */
enum { BG_EMPTY, BG_LOADING, BG_READY, BG_FAILED };
typedef struct BgSlot {
    C3D_Tex tex;
    int alloc;
    int id;
    volatile int state;
    u32 used;
} BgSlot;
#define BG_SLOTS 2
#define BG_CORE1_PCT 25
static BgSlot g_bgs[BG_SLOTS];
static int g_bg_on, g_bg_files, g_bg_want = BG_ID_NONE, g_bg_seen[BG_SLOTS], g_bg_seen_id[BG_SLOTS], g_bg_wait;
static Thread g_bg_thread;
static char g_bg_core_name[16];
static LightEvent g_bg_ev;
static volatile int g_bg_req = -1;
static int g_is_new3ds = 1;
static struct { int bg_core; } g_cfg;
static void bg_thread_fn(void *arg) { (void)arg; }
#include "bottom_bg_frag.inc"

/* ---- the check ---- */
static int g_checks, g_fail;
#define CHECK(c, ...)                                          \
    do {                                                       \
        g_checks++;                                            \
        if (!(c)) {                                            \
            g_fail++;                                          \
            printf("FAIL %d: ", __LINE__);                     \
            printf(__VA_ARGS__);                               \
            printf("\n");                                      \
        }                                                      \
    } while (0)

/* the picture the bottom screen shows after some passes with the scene wanting id (BG_ID_NONE: black) */
static int shows(int id) {
    static u32 pass;
    int s = -1;
    g_bg_want = id;
    for (int i = 0; i < 6; i++) {
        s = bg_service();
        if (s >= 0) g_bgs[s].used = ++pass; /* as the pass that draws it */
        const int r = g_bg_req; /* the loader, between two passes */
        if (r >= 0) {
            g_bg_req = -1;
            CHECK(g_bg_ev.set && g_bgs[r].alloc, "the loader was asked to fill a slot without a texture");
            g_bg_ev.set = 0;
            g_bgs[r].state = BG_READY;
        }
    }
    return s >= 0 ? g_bgs[s].id : BG_ID_NONE;
}
/* The presents after a change of place: bottom_c3d_frame's and the bottom pass's rule for the picture (a pass only when the
 * wanted picture changed or bg_news has something), the loader ready after `late` presents (0: before the next one).
 * Returns the picture on the screen after 20 presents in which nothing else changes; *n: presents until it came. */
static int g_screen = BG_ID_NONE;
static int presents(int id, int late, int *n) {
    static u32 pass = 1000;
    int due = -1;
    *n = 0;
    for (int i = 0; i < 20; i++) {
        int dirty = 0;
        if (id != g_bg_want) g_bg_want = id, dirty = 1;
        if (bg_news()) dirty = 1;
        if (dirty) {
            const int s = bg_service();
            if (s >= 0) g_bgs[s].used = ++pass;
            CHECK(s >= 0 ? g_bgs[s].id == id && !g_bg_wait : g_bg_wait,
                  "place %d, present %d: picture %d, the name %s", id, i, s >= 0 ? g_bgs[s].id : BG_ID_NONE,
                  g_bg_wait ? "waits" : "shows");
            const int was = g_screen;
            g_screen = s >= 0 ? g_bgs[s].id : BG_ID_NONE;
            if (g_screen != was) *n = i;
        }
        if (g_bg_req >= 0 && due < 0) due = i + late;
        if (due >= 0 && i >= due) {
            g_bgs[g_bg_req].state = BG_READY;
            g_bg_req = -1, g_bg_ev.set = 0, due = -1;
        }
    }
    return g_screen;
}
static void start(int files, int blocks, int thread_fails) {
    g_log[0] = 0;
    g_bg_files = files, g_blocks = blocks, g_thread_fails = thread_fails;
    g_cfg.bg_core = 1;
    g_cpu_pct = 0;
    g_bg_req = -1;
    g_quit_seen = g_sleeps = 0;
    g_bg_on = bg_init();
}
static void end(const char *what, int blocks) {
    bg_exit();
    CHECK(!g_threads && !g_made && g_blocks == blocks, "%s: after the exit %d threads, %d textures, %d of %d blocks", what,
          g_threads, g_made, g_blocks, blocks);
    CHECK(!g_sleeps, "%s: the exit waits for ever: the loader sleeps", what);
}

int main(void) {
    const int a = bg_id_level(8), b = bg_id_act(8, 1), c = BG_ID_DEFAULT;

    /* a player with pictures: memory at the start, none in play */
    start(3, 100, 0);
    CHECK(g_bg_on && g_made == 2, "the start made %d textures of 2", g_made);
    g_blocks = 0;
    CHECK(shows(a) == a && shows(b) == b && shows(c) == c && shows(a) == a && g_bg_on,
          "without a free block in play the player's pictures are gone: %s", g_log);
    CHECK(!g_log[0], "it said: %s", g_log);
    g_blocks = 98;
    end("three pictures", 100);

    /* one block at the start: that slot serves the first picture, the other is tried again at the second */
    start(3, 1, 0);
    CHECK(g_bg_on && g_made == 1 && strstr(g_log, "not made at the start"), "one block: %d textures, %s", g_made, g_log);
    CHECK(shows(a) == a, "one block: the first picture does not show");
    g_blocks = 5;
    CHECK(shows(b) == b && g_made == 2 && g_bg_on, "one block, more in play: the second picture does not show");
    end("one block, then more", 6);
    start(3, 1, 0);
    CHECK(shows(a) == a && shows(b) == BG_ID_NONE && !g_bg_on && strstr(g_log, "pictures off"),
          "no block for the second picture in play either: %s", g_log);
    end("one block", 1);

    /* a player without pictures pays nothing; no loader, no textures */
    start(0, 100, 0);
    CHECK(!g_bg_on && g_made == 0 && g_threads == 0, "no pictures on the card, but %d textures, %d threads", g_made, g_threads);
    end("no pictures", 100);
    start(3, 100, 2);
    CHECK(!g_bg_on && g_made == 0, "no loader, but %d textures", g_made);
    end("no loader", 100);
    start(3, 100, 1); /* the pinned start fails, the default core takes it */
    CHECK(g_bg_on && g_made == 2 && shows(b) == b, "the loader on the default core");
    end("the default core", 100);

    /* the picture of the new place comes on the screen by itself, however soon or late its load ends */
    for (int late = 0; late < 6; late++) {
        const int tour[] = {a, b, c, a, c, b, a, b, c};
        start(3, 100, 0);
        g_screen = BG_ID_NONE;
        for (u32 i = 0; i < sizeof tour / sizeof *tour; i++) {
            int n;
            const int on = presents(tour[i], late, &n);
            CHECK(on == tour[i] && n <= late + 1,
                  "a load of %d presents, place %u: picture %d on the screen instead of %d (changed after %d presents)", late, i,
                  on, tour[i], n);
        }
        CHECK(!bg_news() && !bg_news(), "nothing changed, but the bottom screen would be drawn again");
        end("a tour", 100);
    }

    /* closed right after a picture was asked for: the loader has not begun */
    start(3, 100, 0);
    g_bg_want = a;
    CHECK(bg_service() < 0 && g_bg_ev.set && g_bg_req >= 0, "the first picture was not asked for");
    end("closed while a picture is asked for", 100);

    printf("bottom_bg: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail != 0;
}

/* Nintendo 3DS front end.
 *
 * Top screen: the game's PowerVR2 frames drawn with citro3d (pvr_c3d.c),
 * scaled to 320x240; the VRAM framebuffer when the TA is idle.
 * Bottom screen: the boot console; once the game runs, a citro3d target with
 * the game's HUD and the fps (bottom_c3d.c; a touch held 0.5 s cycles the HUD
 * between bottom, top and off, except in a replay). Everything the old
 * status console showed is in the perf: lines of the log. config console=2
 * keeps the old status console (HUD on the top screen); if the bottom
 * renderer is unavailable the console shows one fps line.
 *
 * Expected SD card layout (see README.md, docs/CONSOLE_TESTING.md):
 *   sdmc:/3ds/sarecomp/postpal-main-ram.bin
 *   sdmc:/3ds/sarecomp/<game>.gdi + track01.bin, track02.raw, track03.bin
 *   sdmc:/3ds/sarecomp/config.txt   (optional: see hw.h / CONSOLE_TESTING.md)
 *   sdmc:/3ds/sarecomp/vmu_a1.bin   (the VMU with the saves; created at the first save, vmu_sd.c;
 *                                    vmu_a1.bak: the file as it was before a session's first save)
 *   sdmc:/3ds/sarecomp/replay.txt   (optional, the hardware test and the benchmark builds only: replays a
 *                                    recorded session; the play app ignores it, hw.h REPLAY_ON)
 *
 * One emulated frame is one field of the game's video mode (config video=):
 * 1/59.94 s in its 60 Hz NTSC mode (default), 1/50 s in its 50 Hz PAL mode.
 * The frame limiter and the speed figures follow emulated time.
 *
 * The hardware test (-DSA_HWTEST, ./build.sh --hwtest) replays replay.txt uncapped, records
 * every frame's timing (frames.csv), screenshots and system data to a new
 * folder sdmc:/3ds/sarecomp/logs/NNNN/ and stops at the end of the replay
 * with "DONE - safe to power off". Logging never touches emulated state, and
 * its time is measured and left out of the frame timing.
 *
 * The play app (-DSA_FAST_BUILD without -DSA_HWTEST, ./build.sh) has the
 * Menu (SELECT held 0.5 s or ZL+ZR; warpmenu.c). Its warps are the core's,
 * every write a logged poke (playwarp.c), so a session replays exactly. */
#include <3ds.h>
#include <citro3d.h>

#include <dirent.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "core/hw/dc_hw.h"
#include "core/sh4.h"
#include "core/recomp.h"
#include "core/recomp_func.h"
#include "core/whole.h"
#include "core/sound/aica.h"
#include "core/sound/arm7.h" /* g_arm, g_arm7_far: the aud: line */
#include "core/hw/hle.h"
#include "core/video/ta.h"
#include "core/natives/ninja_native.h"
#include "core/natives/game_native.h"
#include "core/natives/hidden.h" /* hidden_draw: the same */
#include "core/natives/objfar.h" /* objfar: the same */
#include "core/natives/tailsonce.h" /* tails_once: the same */
#include "core/natives/trifar_guest.h" /* trifar: the replay's state, the perf: line's counts */
#include "core/natives/water.h" /* water: the same */
#include "core/video/drawglue.h"
#include "core/hw/vmu.h"
#include "core/idle_skip.h"
#include "core/game/replog.h"
#include "core/hw/gameid.h"
#include "core/hw/gameid_tab.h"
#include "core/hw/coldboot.h"
#include "core/hw/snapcopy.h"
#include "core/game/fps60.h"
#include "core/fast/lagstep.h"
#include "core/natives/movie_native.h"
#include "core/where.h"
#include "core/game/sa_vars.h"
#include "core/game/bottom_info.h"
#include "hw.h"
#include "fastapp.h"
#include "vmu_sd.h"
#include "bottom_c3d.h"
#include "playwarp.h"
#include "warpmenu.h"
#include "padlatch.h" /* hold_passed */
#if PLAYWARP
#include "settings.h"
#endif
#include "update.h" /* the update check (play apps only: SETTINGS_ON) */
#include "core/game/sceneskip.h"
#include "core/game/scene.h"
#include "core/game/start_rush.h"
#include "core/extrawork.h"
#include "core/game/warp.h"

const char g_flavour_main[] = SA_FLAVOUR;

/* hwprobe.c (the CPU probes and the config scan) and hwlog.c, used below */
#if HWTEST
void hwprobe_run(void);                  /* config probe=1: core 3, scheduler, flush SVC and CPU probes (boot.txt "probe:" lines) */
void hwprobe_layout(void);               /* what code that never runs costs behind a branch (one "probe: code" line) */
#endif
int hwlog_writer_core(void);             /* the log writer thread's core, -1: none */

static PrintConsole g_console; /* log, rows 0-17 */
static PrintConsole g_status;  /* live stats, rows 19-29 (console=2) */
/* dc_log also prints to the bottom screen: the test builds only (off in their loop); the play app's boot screen shows
 * only its own lines and errors (a failed boot still shows the core's last line, g_dc_last) */
static int g_console_log = LOG_ALWAYS;
/* Bottom screen owner: the console during boot; then the HUD renderer, a
 * one-line console fps (renderer unavailable) or the old status console. */
enum { CON_BOOT, CON_HUD, CON_FPS, CON_STATUS };
static int g_con_mode = CON_BOOT;
static int con_live(void) { return g_con_mode == CON_BOOT || g_con_mode == CON_STATUS; }
#define TOUCH_HOLD_MS 500 /* a touch held this long cycles the HUD (not in a replay) */
static u64 prof_ticks(void) { return svcGetSystemTick(); }

extern u64 g_c3d_render_ticks, g_c3d_present_ticks, g_c3d_wait_ticks;
extern u64 g_rt_tex, g_rt_tris;
extern u32 g_tex_decodes, g_tex_evictions;
extern u32 g_tex_mip_decodes; /* the mip levels (pvr_c3d.c tex_levels): mip-mapped decodes and their lower-level texels */
extern u64 g_tex_mip_texels;
extern int g_in_emu;
extern const char g_build_id[];

/* The main thread's last dc_log line: shown under "Boot failed" (the core's reason, even with console=0). */
static char g_dc_last[256];

void dc_log(const char *fmt, ...) {
    u64 t0 = svcGetSystemTick();
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    if (n >= (int)sizeof buf) { /* cut, but still a line (the next one is not glued on) */
        n = sizeof buf - 1;
        buf[n - 1] = '\n';
    }
    u32 tid = 0;
    svcGetThreadId(&tid, CUR_THREAD_HANDLE);
    int main = tid == g_main_tid || !g_main_tid;
    if (main) memcpy(g_dc_last, buf, (size_t)n + 1);
    if (g_console_log && g_cfg.console && main && con_live()) {
        consoleSelect(&g_console);
        fputs(buf, stdout);
    }
    if (main && RUNDIRS) {
        /* Exactly timed (not scaled by the 1-in-8 line sampling) and left out
         * of the frame timing (Δg_log_ticks); no console output in the loop.
         * An inline flush in hwlog_write accounts for itself. */
        u64 dt = svcGetSystemTick() - t0;
        g_log_ticks += dt;
        g_prof_exact += dt;
    }
    hwlog_write(buf, (u32)n);
}

/* the fast runtime's wall clock (its logging-only watchdog) and its summary lines (core fast.h) */
static u64 fast_wall_ms(void) { return osGetTime(); }
static void fast_log_line(const char *line) { hwlog_printf("%s\n", line); }

/* Bottom-screen messages. The log is the complete record: every message
 * also goes there. say() is informational and follows the one switch
 * g_cfg.console (config console=0); shout() is for fatal errors and the end
 * of a run, which always show. colour: 0, 31 red, 32 green, 33 yellow. The
 * library's plain red is half as bright (0x8000, hard to read on black), so
 * red asks for its bright one (0xF800) with the bold flag, which changes
 * nothing else of the letters. */
static void ui_msg(int always, int colour, const char *fmt, va_list ap) {
    char buf[384];
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    if (n <= 0) return;
    if ((always || g_cfg.console) && con_live()) {
        consoleSelect(&g_console);
        if (colour) printf("\x1b[%d%sm%s\x1b[0m", colour, colour == 31 ? ";1" : "", buf);
        else fputs(buf, stdout);
        gfxFlushBuffers();
    }
    hwlog_printf("ui: %s%s", buf, buf[strlen(buf) - 1] == '\n' ? "" : "\n");
}
static void say(int colour, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void say(int colour, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    ui_msg(0, colour, fmt, ap);
    va_end(ap);
}
static void shout(int colour, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void shout(int colour, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    ui_msg(1, colour, fmt, ap);
    va_end(ap);
}
/* The file whose log= line decides the play app's log at the next start: settings.txt (read after config.txt)
 * once it holds one, which the first-start answer and the menu's Session log row write. */
static const char *log_switch_file(void) {
#if SETTINGS_ON
    if (settings_is_set(SK_LOG)) return "settings.txt";
#endif
    return "config.txt";
}
/* Where a failure's reason is: the log, or (the play app's log is off by default) how to keep one next time.
 * 40-column lines on the boot console. */
static const char *see_log(void) {
#if SETTINGS_ON
    if (!g_cfg.log)
        return settings_is_set(SK_LOG)
                   ? "the log is off:\nthe menu, Settings, Log, or log=1 in\nsettings.txt keeps one next time"
                   : "the log is off:\nthe menu, Settings, Log, or log=1 in\nconfig.txt keeps one next time";
#endif
    return "see the log";
}

/* The disc: config gdi= if set (it must exist); else sa.gdi if present; else the only .gdi in DATA_DIR.
 * Names starting with '.' are skipped (macOS writes "._sa.gdi" next to sa.gdi). With several .gdi files
 * and none of these, they are listed and the boot refuses: which disc boots must not depend on the
 * order of the directory entries. 1: out is the path; 0: no .gdi; -1: refused (said). */
enum { GDI_COUNT, GDI_LOG_OTHERS, GDI_LIST };
#define GDI_LIST_MAX 8 /* names on the screen */

/* The .gdi files in DATA_DIR (names starting with '.' skipped): their number (-1: no folder), the first
 * name, whether sa.gdi is one; GDI_LOG_OTHERS logs the ones that are not sa.gdi, GDI_LIST lists every one
 * in the log and on the screen. */
static int gdi_scan(char *first, size_t cap, int *sa, int what) {
    DIR *d = opendir(DATA_DIR);
    if (!d) return -1;
    struct dirent *e;
    int n = 0;
    while ((e = readdir(d)) != NULL) {
        const char *name = e->d_name;
        size_t len = strlen(name);
        if (name[0] == '.' || len <= 4 || strcasecmp(name + len - 4, ".gdi") != 0) continue;
        if (sa && !strcasecmp(name, "sa.gdi")) *sa = 1;
        if (!n && first) snprintf(first, cap, "%s", name);
        n++;
        if (what == GDI_LOG_OTHERS && strcasecmp(name, "sa.gdi")) hwlog_printf("disc: also in the folder, not used: %s\n", name);
        if (what == GDI_LIST) {
            hwlog_printf("disc: candidate %s\n", name);
            if (n <= GDI_LIST_MAX) shout(0, "  %.36s\n", name);
        }
    }
    closedir(d);
    if (what == GDI_LIST && n > GDI_LIST_MAX) shout(0, "  and %d more\n", n - GDI_LIST_MAX);
    return n;
}

static int find_gdi(char *out, size_t outsz) {
    if (g_cfg.gdi_bad || g_cfg.gdi[0]) {
        struct stat st;
        snprintf(out, outsz, "%s/%s", DATA_DIR, g_cfg.gdi);
        if (!g_cfg.gdi_bad && stat(out, &st) == 0 && !S_ISDIR(st.st_mode)) {
            hwlog_printf("disc: %s (%d .gdi files in the folder; config gdi=)\n", g_cfg.gdi,
                         gdi_scan(NULL, 0, NULL, GDI_COUNT));
            return 1;
        }
        shout(31, "gdi=%s %s\n", g_cfg.gdi, g_cfg.gdi_bad ? "is not a file name" : "not found");
        shout(0, "The gdi= line of %s\nnames the disc's .gdi file (its name,\nno folders) in %s.\n", hw_config_name(),
              DATA_DIR);
        hwlog_printf("error: gdi=%s in %s: %s\n", g_cfg.gdi, hw_config_path(),
                     g_cfg.gdi_bad ? "not a plain file name in " DATA_DIR : "not found in " DATA_DIR);
        return -1;
    }
    char first[256] = "";
    int have_sa = 0, n_gdi = gdi_scan(first, sizeof first, &have_sa, GDI_COUNT);
    if (n_gdi <= 0) return 0;
    if (have_sa || n_gdi == 1) {
        const char *name = have_sa ? "sa.gdi" : first;
        snprintf(out, outsz, "%s/%s", DATA_DIR, name);
        hwlog_printf("disc: %s (%d .gdi files in the folder)\n", name, n_gdi);
        if (n_gdi > 1) gdi_scan(NULL, 0, NULL, GDI_LOG_OTHERS); /* the others, in the log */
        return 1;
    }
    shout(31, "%d .gdi files in %s:\n", n_gdi, DATA_DIR);
    hwlog_printf("error: %d .gdi files in %s and no sa.gdi: set gdi= in %s\n", n_gdi, DATA_DIR, hw_config_path());
    gdi_scan(NULL, 0, NULL, GDI_LIST);
    shout(0, "Set gdi=<file name> in\n%s\n(or name the disc sa.gdi).\n", hw_config_path());
    return -1;
}

/* The game shows a menu (scene.h's menu rule without the results): the title and its menus (game modes A/B), a
 * level's pause menu (level state 0x10) and its GAME OVER screen (0x12/0x13). RAM after the last field. */
static int game_in_menu(void) {
    u32 mode = sa_rd32(SA_V_GAMEMODE);
    if (mode == 0xA || mode == 0xB) return 1;
    if (mode != 4 && mode != 5 && mode != 9) return 0;
    u32 ls = sa_rd16(SA_V_LSTATE);
    return ls == 0x10 || ls == 0x12 || ls == 0x13;
}

/* "pos:" (the play app, once a second): where the game is, so a log's slow stretches are places that can be
 * compared across sessions. Game mode, level, act, level state,
 * event, character, control (all, player 1), player 1's position (playertwp[0] +0x20) and the bottom screen's
 * stage progress (0..1, "-" without a bar). RAM reads only. */
static void pos_line(u32 fr) {
    u32 mode = sa_rd32(SA_V_GAMEMODE), ls = sa_rd16(SA_V_LSTATE), ch = sa_rd16(SA_V_CHAR);
    s32 lv = (s16)sa_rd16(SA_V_LEVEL), act = (s16)sa_rd16(SA_V_ACT), ev = (s32)sa_rd32(SA_V_EVENT);
    u32 ctrl = sa_rd8(SA_V_CTRL), p1 = sa_rd8(SA_V_CTRL_P1), pl = sa_rd32(SA_V_PLAYER0);
    char xyz[48] = "-";
    if (((pl & 0x1FFFFFFFu) >> 24) == 0x0Cu && (pl & 0x00FFFFFFu) + 0x2Cu <= RAM_SIZE) {
        float v[3];
        for (int i = 0; i < 3; i++) {
            u32 w = sa_rd32(pl + 0x20u + 4u * (u32)i);
            memcpy(&v[i], &w, 4);
        }
        if (isfinite(v[0]) && isfinite(v[1]) && isfinite(v[2]))
            snprintf(xyz, sizeof xyz, "%.0f %.0f %.0f", (double)v[0], (double)v[1], (double)v[2]);
    }
    const StageProgress *sp = stage_progress();
    char bar[12] = "-";
    if (sp->visible) snprintf(bar, sizeof bar, "%.3f", (double)sp->frac);
    hwlog_printf("pos: frame %lu mode %lX lv %ld act %ld ls %lX ev %ld ch %lu ctrl %lu%lu xyz %s bar %s\n", (unsigned long)fr,
                 (unsigned long)mode, (long)lv, (long)act, (unsigned long)ls, (long)ev, (unsigned long)ch, (unsigned long)ctrl,
                 (unsigned long)p1, xyz, bar);
}

#if SETTINGS_ON
/* Where the start stands, for the update page that was not ready at it. RAM after the last field; once a field. */
static UpdPlace start_place(void) {
    static UpdPlace at; /* UPD_AT_START */
    return at = upd_place(at, sa_rd32(SA_V_GAMEMODE), sa_rd32(SA_V_DEMO) != 0);
}
#endif

/* The 3DS buttons as the Dreamcast pad's. config buttons=1 (default): in
 * play A and B are the DC A button (jump), X and Y the DC B button (the action: spin dash); in the game's menus
 * (game_in_menu) A is OK and B is back (DC A and DC B), X and Y back too. B held as the game enters or leaves a
 * menu counts only after a release (a jump held into the pause would otherwise close it at once).
 * buttons=0: by name (A as A, B as B, X as X, Y as Y), the only way to press DC X or Y. Replays record the DC
 * buttons, so this choice never changes a replay. */
static u16 map_buttons(u32 held) {
    u16 b = 0;
    if (g_cfg.buttons) {
        static int menu_prev = -1;
        static u32 b_mask;
        int menu = game_in_menu();
        if (menu != menu_prev) {
            b_mask = menu_prev >= 0 ? held & KEY_B : 0;
            menu_prev = menu;
        }
        b_mask &= held; /* a release ends the mask */
        held &= ~b_mask;
        if (held & (menu ? KEY_A : KEY_A | KEY_B)) b |= DC_BTN_A;
        if (held & (menu ? KEY_B | KEY_X | KEY_Y : KEY_X | KEY_Y)) b |= DC_BTN_B;
    } else {
        if (held & KEY_A) b |= DC_BTN_A;
        if (held & KEY_B) b |= DC_BTN_B;
        if (held & KEY_X) b |= DC_BTN_X;
        if (held & KEY_Y) b |= DC_BTN_Y;
    }
    if (held & KEY_START) b |= DC_BTN_START;
    if (held & KEY_DUP) b |= DC_BTN_UP;
    if (held & KEY_DDOWN) b |= DC_BTN_DOWN;
    if (held & KEY_DLEFT) b |= DC_BTN_LEFT;
    if (held & KEY_DRIGHT) b |= DC_BTN_RIGHT;
    return b;
}

static void wait_exit(void) {
    shout(0, "\nPress START to exit.\n");
    while (aptMainLoop()) {
        hidScanInput();
        if (hidKeysDown() & KEY_START) break;
        gfxFlushBuffers();
        gfxSwapBuffers();
        gspWaitForVBlank();
    }
}

/* The copy of the disc on the card is cut off or damaged (core gameid.h): what to do about it; the log has the technical line. */
static void disc_copy_page(int copy) {
    if (copy == GAMEID_COPY_CUT) shout(31, "The copy of your disc on the SD card is\nnot complete.\n");
    else shout(31, "The copy of your disc on the SD card\nseems to be damaged or not complete.\n");
    shout(0, "Copy the .gdi and all of its tracks to\nthe SD card again.\n");
}

/* The first start's progress (cold_make_file calls it after every emulated field): the share done, by the
 * instruction count the preparation stops at. The HOME Menu keeps working; 0 ends the preparation when the app
 * is being closed. */
static int prepare_progress(u32 fields, void *ctx) {
    (void)ctx;
    if (!aptMainLoop()) return 0;
    if (fields % 4 == 0 && con_live()) {
        u64 pct = g_cpu.cycles * 100u / GAMEID_COLD_CYCLES;
        consoleSelect(&g_console);
        printf("\r  %u%% done", (unsigned)(pct > 99u ? 99u : pct));
        gfxFlushBuffers();
        gfxSwapBuffers();
    }
    return 1;
}
/* The first start's saving (core coldboot.h g_cold_saving): a line while the image is written and read back, and the
 * HOME Menu serviced between its pieces (0 ends the saving when the app is being closed). */
static int prepare_saving(int step) {
    if (step == 0) {
        if (con_live()) {
            consoleSelect(&g_console);
            printf("\r  Saving it on the SD card...");
            gfxFlushBuffers();
            gfxSwapBuffers();
        }
        return 1;
    }
    if (!aptMainLoop()) return 0;
    if (con_live()) { /* shown again after a visit to the HOME Menu (one present a MiB) */
        gfxFlushBuffers();
        gfxSwapBuffers();
    }
    return 1;
}

#if MOVIE_NATIVE_ON && HWTEST
/* ---- the native movie bench (config movie_bench=1; the hardware test) ----------------------
 * Before the emulation starts: the boot movies' video (SLH448_1.SFD whole, the first 3 MB of SAH448_6.SFD)
 * read through the disc layer, decoded natively (core movie_native.c, pl_mpeg) and converted as the app
 * would (macroblocks, the YUV converter's UYVY, the movie texture's PICA decode); ms per picture logged,
 * first on this thread (core 0), then on a worker thread on core 1. Then the run ends. */
static u64 mb_clock_us(void) { return (u64)((double)svcGetSystemTick() / (SYSCLOCK_ARM11 / 1000000.0)); }
typedef struct { const u8 *es; u32 n, max; MnBenchRes *res; volatile s32 core; } MbJob;
static void mb_thread(void *arg) {
    MbJob *j = (MbJob *)arg;
    j->core = svcGetProcessorID();
    mn_bench_es(j->es, j->n, j->max, mb_clock_us, j->res);
}
static double mb_mean(const MnBenchRes *r, int conv) {
    double s = 0;
    for (u32 i = 0; i < r->n; i++) s += r->dec_us[i] + (conv ? r->conv_us[i] : 0);
    return r->n ? s / r->n / 1000.0 : 0.0;
}
static void movie_bench(void) {
    static MnBenchRes res;
    /* the heap has about 10 MB free here (mem: stage dc_boot): the file and its video stream are held together,
     * so movie 2 is read only in part (3 MB: about 110 pictures) */
    static const struct { const char *name; u32 bytes, pics; } files[] = {{"SLH448_1.SFD", 4u << 20, 2048}, {"SAH448_6.SFD", 3u << 20, 300}};
    s32 prio = 0x30;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    hwlog_printf("mnbench: start, new3ds %d, core1_limit config %d\n", g_is_new3ds, g_cfg.core1_limit);
    say(0, "Movie bench: native decode of the boot movies\n");
    for (int i = 0; i < 2; i++) {
        u8 *es = NULL;
        u32 n = 0;
        u64 t0 = svcGetSystemTick();
        if (!mn_bench_load("SONICAD", files[i].name, files[i].bytes, &es, &n)) {
            hwlog_printf("mnbench: %s not loaded\n", files[i].name);
            continue;
        }
        hwlog_printf("mnbench: %s video %lu bytes (read and demuxed in %.0f ms)\n", files[i].name, (unsigned long)n,
                     (svcGetSystemTick() - t0) / TICKS_PER_MS);
        char what[48];
        snprintf(what, sizeof what, "%s core0", files[i].name);
        mn_bench_es(es, n, files[i].pics, mb_clock_us, &res);
        mn_bench_log(what, &res, 1);
        say(0, "%s core 0: %.1f ms, +conv %.1f ms\n", files[i].name, mb_mean(&res, 0), mb_mean(&res, 1));
        hwlog_flush();
        /* core 1: the app needs a CPU-time share there (the log writer may have set one) */
        u32 pct = 0;
        Result rc = APT_SetAppCpuTimeLimit((u32)g_cfg.core1_limit);
        APT_GetAppCpuTimeLimit(&pct);
        MbJob job = {es, n, files[i].pics, &res, -1};
        res.n = 0;
        Thread th = threadCreate(mb_thread, &job, 64 * 1024, prio, 1, false);
        if (th) {
            threadJoin(th, U64_MAX);
            threadFree(th);
            snprintf(what, sizeof what, "%s core1", files[i].name);
            hwlog_printf("mnbench: %s: thread on core %ld, limit rc %08lX pct %lu\n", what, (long)job.core, (unsigned long)rc,
                         (unsigned long)pct);
            mn_bench_log(what, &res, 1);
            say(0, "%s core 1 (%lu%%): %.1f ms, +conv %.1f\n", files[i].name, (unsigned long)pct, mb_mean(&res, 0), mb_mean(&res, 1));
        } else {
            hwlog_printf("mnbench: %s: no thread on core 1 (limit rc %08lX pct %lu)\n", files[i].name, (unsigned long)rc,
                         (unsigned long)pct);
        }
        free(es);
        hwlog_flush();
    }
    hwlog_printf("mnbench: done\n");
}
#endif

/* ---- bottom screen ------------------------------------------------------------------ */

/* The console (RGB565, single-buffered, log rows 0-17, status rows 19-29). */
static void console_open(void) {
    consoleInit(GFX_BOTTOM, &g_console);
    g_status = g_console;
    consoleSetWindow(&g_console, 0, 0, 40, 18);
    consoleSetWindow(&g_status, 0, 19, 40, 11);
    consoleSelect(&g_console);
}

/* PrintChar returning true makes libctru skip drawing, cursor moves and the
 * per-newline gfxFlushBuffers: a stray printf cannot draw into citro3d's
 * bottom-screen buffers. */
static bool con_swallow(void *con, int c) {
    (void)con;
    (void)c;
    return true;
}

static void console_mute(int on) {
    g_console.PrintChar = g_status.PrintChar = on ? con_swallow : NULL;
}

/* After boot: the bottom screen shows the game's HUD and the fps
 * (pvr_c3d.c, bottom_c3d.c), or with config console=2 the old status
 * console. Everything goes on to the log. */
static void bottom_handover(void) {
    if (g_cfg.console == 2) { /* the test builds' dc_log keeps printing (not in the hwtest loop); the play app's never
                                * prints */
        g_con_mode = CON_STATUS;
        hwlog_printf("ui: bottom screen: status console (config console=2), HUD %s\n", pvr_c3d_hud_mode());
        return;
    }
    g_console_log = 0; /* dc_log: the log only */
    console_mute(1); /* nothing may print between the format switch and the first frame */
    if (pvr_c3d_take_bottom_screen()) {
        g_con_mode = CON_HUD;
        hwlog_printf("ui: bottom screen: HUD %s and fps (a touch held %d ms cycles the HUD: bottom, top, off;"
                     " ignored in a replay)\n", pvr_c3d_hud_mode(), TOUCH_HOLD_MS);
        return;
    }
    console_mute(0);
    g_con_mode = CON_FPS;
    consoleSelect(&g_console);
    consoleSetWindow(&g_console, 0, 0, 40, 30);
    consoleClear();
    consoleSetWindow(&g_console, 15, 14, 10, 1); /* one centred line, see bottom_fps() */
    hwlog_printf("error: bottom screen renderer unavailable: console fps line, HUD %s\n", pvr_c3d_hud_mode());
}

/* The fps on the bottom screen, once a second: the game's finished pictures
 * (STARTRENDERs) per wall second, the frame rate a player sees (the value
 * Azahar shows). Full speed is about 30 in normal
 * play (the game draws every second field) and about 60 with fps60. The perf:
 * line keeps the emulated fields per second (59.94 at full speed). */
static void bottom_fps(double fps) {
    if (g_con_mode == CON_HUD) {
        char t[32];
        const char *badge = vmu_sd_badge(); /* "NO SAVE" / "SAVE ERR" while saving has a problem */
        snprintf(t, sizeof t, "%s%s%.1f fps", badge, badge[0] ? "  " : "", fps);
        pvr_c3d_set_bottom_text(t);
    } else if (g_con_mode == CON_FPS && g_cfg.bottom_fps > 0) {
        /* redrawn in place: no newline (that would flush both screens), then
         * only the bottom framebuffer is flushed */
        consoleSelect(&g_console);
        printf("\x1b[1;1H%5.1f fps", fps);
        GSPGPU_FlushDataCache(g_console.frameBuffer, 320 * 240 * 2);
    }
}

/* The console back on the bottom screen (end of a hardware-test run). */
static void console_restore(void) {
    pvr_c3d_early_undo(); /* a picture drawn before its turn stays unseen */
    /* the top screen's mode first: consoleInit swaps the buffers of both screens once, so the top shows the picture before
     * the last, which must be shown in its own mode (800 dots or 400), and in 3D mode it would show a stale right half */
    pvr_c3d_stereo_off();
    if (g_con_mode == CON_HUD) pvr_c3d_release_bottom_screen(); /* waits for the GPU, clears both framebuffers */
    console_open();
    g_con_mode = CON_BOOT;
}
#if HWTEST
static void early_say(const char *line) { shout(0, "%s", line); } /* the early depth probe's progress */
#endif

static double now_s(void) { return (svcGetSystemTick() - g_hw_t0) / (double)SYSCLOCK_ARM11; }

static void mem_stage(const char *stage) {
    hwlog_printf("mem: stage %s linfree %luK heapfree %luK heapused %luK vramfree %luK\n", stage,
                 (unsigned long)(linearSpaceFree() >> 10), (unsigned long)(hw_heap_free() >> 10),
                 (unsigned long)(hw_heap_used() >> 10), (unsigned long)(vramSpaceFree() >> 10));
}

/* ---- sound worker ------------------------------------------------------------------- */

static LightEvent g_snd_ev;
/* One try per core: a thread that never starts keeps its own go 0 and returns whenever it runs (go -1), so it can never
 * become a second worker (the log writer's and the disc worker's scheme). g_snd_core: the accepted worker's core. */
typedef struct { volatile s32 core, go; } SndTry;
static SndTry g_snd_try[3];
static volatile s32 g_snd_core = -1;
/* Timed: a kick lost between two cores costs at most 20 ms, never the worker (aica.c looks again). */
static void snd_park(void) { LightEvent_WaitTimeout(&g_snd_ev, 20000000LL); }
static void snd_kick(void) { LightEvent_Signal(&g_snd_ev); }
static void snd_wait(void) { svcSleepThread(20000); } /* let a worker on this core run */
static volatile int g_snd_rt; /* the real-time sound clock (core aica.h): the worker runs audio.c's loop */
static void aica_thread_fn(void *arg) {
    SndTry *t = (SndTry *)arg;
    hw_crash_install(1); /* exception handlers are per thread */
    t->core = svcGetProcessorID();
    while (t->go == 0) svcSleepThread(1000000);
    if (t->go < 0) return;
    if (g_snd_rt) {
        audio_rt_run(g_cfg.fast_audio_hold_ms > 0 ? (u32)g_cfg.fast_audio_hold_ms : 250u);
        return;
    }
    aica_worker(NULL);
}

/* The app's CPU-time share of core 1 at start-up when a worker needs that core and nothing set more: the disc, log and
 * where: threads mostly wait, and core 1 is shared with the system modules (GSP, FS, DSP ...), which the app takes time
 * from. No thread can be created on core 1 while the share is 0. The sound worker's fallback to core 1 (Old 3DS) sets
 * core1_limit itself, as before. */
#define CORE1_BASE_PCT 25

/* ---- native movie decoding (core movie_native.h; config movie_decode, movie_core) -----------------
 * ahead (default): a worker thread decodes each movie picture while the emulation goes on; the CH2 DMA that
 * shows a picture, every state hash and the fourth field after it wait for it. Core 1 (under the app's
 * CPU-time limit core1_limit, next to the disc and log workers, which mostly wait), else core 2 (shared with
 * the render job, at its priority; the sound worker is on core 3), else sync. Azahar at 100% (real-time sound clock, the
 * boot movies): core 1 decoded all 3,407 pictures with none dropped (30.0 pictures a second, 28.1 ms a
 * picture); core 2, behind the real-time sound worker, dropped 754 of 3,405 (42.5 ms a picture).
 * sync: decoded inside the call on the emulation thread. game: the game's own decoder (as before).
 *
 * The core-1 CPU-time limit (measured on a console): the worker's decode needs core1_limit (80%) of core 1
 * (18.8 ms a picture, 30 pictures a second), but raised for the whole session that limit cost the game 7% (core 1
 * is shared with GSP and the other system modules; the emulation thread waited longer for the GPU). The limit is
 * therefore CORE1_BASE_PCT from start-up (as before native movies) and goes up to core1_limit only while a movie
 * plays: mv_busy, called by the core (movie_native_set_busy_hook) before a movie's first picture job is queued
 * and once no job has been queued for MN_IDLE_FIELDS (120) fields, puts it back to the value it replaced. */
static LightEvent g_mv_ev;
static volatile int g_mv_quit;
static int g_mv_prev_pct = -1; /* the limit mv_busy replaced when it raised it (-1: not raised by it) */
static volatile int g_mv_awake;   /* the worker, for the hang report: 0 asleep, 1 at the queue; and since when */
static volatile u64 g_mv_since;
#if HWTEST
/* Config movie_lose=PICTURE,KICKS (the hardware test only): from that picture on so many kicks are lost as the console's
 * system might lose them: the event says "signalled" and nobody is woken. The film must go on all the same. */
static int mv_lose(void) {
    u32 queued, done, begun, helped;
    movie_native_queue(&queued, &done, &begun, &helped);
    if (g_cfg.movie_lose_n <= 0 || queued <= (u32)g_cfg.movie_lose_at) return 0;
    g_cfg.movie_lose_n--;
    hwlog_printf("movie: movie_lose: the kick for picture %lu is lost on purpose (worker %s), %d to go\n",
                 (unsigned long)(queued - 1u), g_mv_awake ? "awake" : "asleep", g_cfg.movie_lose_n);
    __sync_synchronize();
    g_mv_ev.state = 0; /* a one-shot event's "signalled" (LightEvent_Signal writes the same, then calls the system) */
    return 1;
}
#endif
static void mv_kick(void) {
    LightEvent_Clear(&g_mv_ev); /* a signal is given only to a clear event: after one lost wake-up every later kick would do nothing */
#if HWTEST
    if (mv_lose()) return;
#endif
    LightEvent_Signal(&g_mv_ev);
}
static void mv_wait(void) { svcSleepThread(200000); } /* a fence: 0.2 ms steps while the worker finishes */
static void mv_busy(int on, u32 field) {
    u32 before = 0, after = 0;
    APT_GetAppCpuTimeLimit(&before);
    if (on) {
        if (before >= (u32)g_cfg.core1_limit) { /* already there (the sound worker on core 1, or an earlier raise that stayed) */
            hwlog_printf("movie: core-1 limit stays %lu%% at field %lu (first picture; core1_limit %d)\n", (unsigned long)before,
                         (unsigned long)field, g_cfg.core1_limit);
            return;
        }
        const u64 t0 = svcGetSystemTick();
        const Result rc = APT_SetAppCpuTimeLimit((u32)g_cfg.core1_limit);
        const u64 t1 = svcGetSystemTick();
#if !LOG_ALWAYS
        if (g_cfg.log) /* the line below is its only reader */
#endif
        APT_GetAppCpuTimeLimit(&after);
        if (R_SUCCEEDED(rc)) g_mv_prev_pct = (int)before;
        hwlog_printf("movie: core-1 limit %lu -> %lu at field %lu (first picture), rc %08lX, %.2f ms\n", (unsigned long)before,
                     (unsigned long)after, (unsigned long)field, (unsigned long)rc, (t1 - t0) / TICKS_PER_MS);
    } else {
        if (g_mv_prev_pct < 0) return; /* nothing of ours to put back */
        const u64 t0 = svcGetSystemTick();
        const Result rc = APT_SetAppCpuTimeLimit((u32)g_mv_prev_pct);
        const u64 t1 = svcGetSystemTick();
#if !LOG_ALWAYS
        if (g_cfg.log) /* the line below is its only reader */
#endif
        APT_GetAppCpuTimeLimit(&after);
        if (R_SUCCEEDED(rc)) g_mv_prev_pct = -1; /* else the next idle point tries again */
        hwlog_printf("movie: core-1 limit %lu -> %lu at field %lu (movie idle), rc %08lX, %.2f ms\n", (unsigned long)before,
                     (unsigned long)after, (unsigned long)field, (unsigned long)rc, (t1 - t0) / TICKS_PER_MS);
    }
}
static void mv_thread_fn(void *arg) {
    (void)arg;
    while (!g_mv_quit) {
        g_mv_since = svcGetSystemTick();
        g_mv_awake = 0;
        LightEvent_Wait(&g_mv_ev); /* no time limit: the emulation helps itself (core movie_native.c mn_wait_done) */
        g_mv_since = svcGetSystemTick();
        g_mv_awake = 1;
        mn_worker_run();
    }
}
static u64 mv_clock_us(void) { return (u64)((double)svcGetSystemTick() / (SYSCLOCK_ARM11 / 1000000.0)); }
static int g_mv_core = -1; /* the movie worker's core (-1: none; the thread-cores line) */
void hw_movie_diag(MovieWorkerDiag *d) { /* for the hang report (the watchdog's thread) */
    d->on = g_mv_core >= 0;
    movie_native_queue(&d->queued, &d->done, &d->begun, &d->helped);
    d->signalled = g_mv_ev.state == 0;
    d->awake = (u32)g_mv_awake;
    d->since_ms = (u32)((svcGetSystemTick() - g_mv_since) / (SYSCLOCK_ARM11 / 1000));
}
static Thread start_movie_worker(int snd_core) {
    g_mn_clock_us = mv_clock_us;
    const int mode = g_cfg.movie_decode; /* 0 game, 1 sync, 2 ahead */
    if (!g_fast || mode <= 0) {
        g_movie_native = MN_OFF;
        hwlog_printf("movie: the game's decoder (%s)\n", g_fast ? "config movie_decode=game" : "fast mode off");
        return NULL;
    }
    g_movie_native = MN_SYNC;
    if (mode == 1) {
        hwlog_printf("movie: native decode, sync on the main thread (config movie_decode=sync)\n");
        return NULL;
    }
    s32 prio = 0x30;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    prio = prio < 0x3F ? prio + 1 : 0x3F; /* below the sound worker (which has the main thread's, wherever it runs) */
    LightEvent_Init(&g_mv_ev, RESET_ONESHOT);
    g_mv_quit = 0;
    int tries[2];
    tries[0] = g_cfg.movie_core == 2 ? 2 : 1;
    tries[1] = g_cfg.movie_core == 2 ? 1 : 2;
    const char *why = "no worker thread";
    for (int k = 0; k < 2; k++) {
        const int c = tries[k];
        if (c == 2 && !g_is_new3ds) { why = "core 2 not on an Old 3DS"; continue; }
        u32 pct = 0;
        if (c == 1) { /* a thread on core 1 needs an app CPU-time share: the base one; more only while a movie plays (mv_busy) */
            APT_GetAppCpuTimeLimit(&pct);
            if (pct < CORE1_BASE_PCT) APT_SetAppCpuTimeLimit(CORE1_BASE_PCT);
#if !LOG_ALWAYS
            if (g_cfg.log) /* the movie: line is its only reader */
#endif
            APT_GetAppCpuTimeLimit(&pct);
        }
        Thread th = threadCreate(mv_thread_fn, NULL, 64 * 1024, prio, c, false);
        if (!th) { why = c == 2 ? "threadCreate on core 2 failed" : "threadCreate on core 1 failed"; continue; }
        movie_native_set_worker(mv_kick, mv_wait);
        if (c == 1) movie_native_set_busy_hook(mv_busy);
        g_movie_native = MN_AHEAD;
        g_mv_core = c;
        hwlog_printf("movie: native decode ahead on core %d (prio 0x%lX, core-1 limit %lu%%%s; sound worker on core %d)\n", c,
                     (unsigned long)prio, (unsigned long)pct,
                     c != 1 ? "" : pct >= (u32)g_cfg.core1_limit ? ", already at core1_limit" : ", raised to core1_limit only while a movie plays",
                     snd_core);
        return th;
    }
    hwlog_printf("movie: native decode, sync on the main thread (%s)\n", why);
    return NULL;
}
static void stop_movie_worker(Thread th) {
    movie_native_fence_all();
    if (!th) return;
    g_mv_quit = 1;
    __sync_synchronize(); /* before the signal: with an older one still waiting LightEvent_Signal returns at once, without a
                           * barrier, and the worker could take that one, not see g_mv_quit yet and sleep for good */
    LightEvent_Signal(&g_mv_ev);
    if (R_SUCCEEDED(threadJoin(th, 2000000000ULL))) threadFree(th);
    g_movie_native = MN_SYNC;
}

/* Sound (AICA + ARM7) on another core, see aica.c: on a New 3DS core 3 first
 * (alone there: a console run showed the main thread's sound waits tripling when the worker shared core 2 with
 * the render job and the helper threads), then core 2, then core 1; on an Old 3DS core 1 with a CPU-time limit.
 * The worker reports the core it really runs on; if it never runs or shares the main thread's core (Azahar in Old
 * 3DS mode puts the "core 1" thread on core 0), the next core is tried (sound_core auto on a New 3DS), else sound
 * stays on the main thread. An explicit sound_core=1/2/3 tries that core only (core 3 and 2 on a New 3DS only; on an
 * Old 3DS core 1). */
static Thread start_sound(int *core_out) {
    s32 prio = 0x30;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    if (prio < 0x18) prio = 0x18;
    if (prio > 0x3F) prio = 0x3F;
    int want = g_cfg.sound_core, req = -1;
    Result rc_cpu = 0;
    u32 pct = 0;
    Thread th = NULL;
    const char *why = "config: main thread";
    LightEvent_Init(&g_snd_ev, RESET_ONESHOT);
    aica_set_hooks(snd_park, snd_kick, snd_wait);
    /* the cores to try, in order */
    int tries[3], nt = 0;
    int next_on_bad = 0; /* a created but unusable thread (never ran / main core) goes on to the next core, not to the main thread */
    if (want != 0) {
        if (!g_is_new3ds) {
            if (want == 2 || want == 3) hwlog_printf("Sound: core %d not tried (Old 3DS)\n", want);
            tries[nt++] = 1; /* auto, 1, and a core a New 3DS has and this one does not */
        } else if (want == -1) {
            tries[nt++] = 3;
            tries[nt++] = 2;
            next_on_bad = 1;
            tries[nt++] = 1; /* after a thread that could not be created or was unusable */
        } else tries[nt++] = want;
        why = "no worker thread: main thread"; /* until one is accepted */
    }
    int actual = -1;
    for (int k = 0; k < nt && !th; k++) {
        const int c = tries[k];
        SndTry *t = &g_snd_try[k];
        t->core = -1;
        t->go = 0;
        req = c;
        if (c == 1) {
            rc_cpu = APT_SetAppCpuTimeLimit((u32)g_cfg.core1_limit); /* needs exheader MaxCpu >= limit (0xD9) */
#if !LOG_ALWAYS
            if (g_cfg.log) /* the Sound: core req line is its only reader */
#endif
            APT_GetAppCpuTimeLimit(&pct);
            if (R_FAILED(rc_cpu)) {
                hwlog_printf("Sound: core 1 not available (limit rc %08lX)\n", (unsigned long)rc_cpu);
                continue;
            }
        }
        Thread x = threadCreate(aica_thread_fn, t, 64 * 1024, prio, c, false);
        if (!x) {
            hwlog_printf("Sound: threadCreate on core %d failed\n", c);
            why = "no worker thread: main thread";
            continue;
        }
        u64 t0 = svcGetSystemTick();
        while (t->core < 0 && svcGetSystemTick() - t0 < SYSCLOCK_ARM11 / 2) svcSleepThread(1000000);
        s32 main_core = svcGetProcessorID();
        actual = t->core;
        if (t->core < 0) {
            t->go = -1; /* returns whenever it runs; not joined */
            why = "worker never ran: main thread";
            hwlog_printf("Sound: the worker on core %d never ran\n", c);
            if (next_on_bad) continue;
            break;
        }
        if (t->core == main_core) {
            t->go = -1;
            if (R_SUCCEEDED(threadJoin(x, 1000000000ULL))) threadFree(x);
            why = "worker shares the main core: main thread";
            hwlog_printf("Sound: the worker requested on core %d reports the main thread's core %ld\n", c, (long)t->core);
            if (next_on_bad) continue;
            break;
        }
        th = x;
        /* an emulator does not report the core (Azahar leaves svcGetProcessorID's result unset: stale values, "actual 2"
         * for a thread created on core 3): there the core it was created on is the one logged and passed on */
        g_snd_core = g_is_emu ? c : t->core;
        if (g_is_emu)
            hwlog_printf("Sound: emulator: the worker reports core id %ld, which is not real; it was created on core %d and ran\n",
                         (long)t->core, c);
        aica_set_threaded(1);
        /* the real-time sound clock (fastapp.h): needs the worker, the DSP and the fast runtime */
        if (fast_audio_clock_real()) {
            if (!audio_ok()) fast_audio_clock_fallback("no DSP (ndsp did not start)");
            else if (!g_fast) fast_audio_clock_fallback("the fast runtime is off");
            else {
                if (!g_cfg.audio_runs) aica_set_quiet(3);
                aica_rt_set(1);
                audio_rt_enable();
                g_snd_rt = 1;
            }
        }
        t->go = 1;
        why = k ? "worker (an earlier core did not work)" : "worker";
    }
    int core = th ? (int)g_snd_core : -1;
    hwlog_printf("Sound: core req %d actual %ld cpulimit rc %08lX pct %lu prio 0x%lX decision %s\n", req, (long)(th ? g_snd_core : actual),
                 (unsigned long)rc_cpu, (unsigned long)pct, (unsigned long)prio, why);
    if (core >= 0) dc_log("Sound: worker thread on core %d\n", core);
    else dc_log("Sound: on the main thread\n");
    if (core < 0 && fast_audio_clock_real()) fast_audio_clock_fallback("no sound worker thread");
    hwlog_printf("sys: audio_clock %s%s\n", g_snd_rt ? "real" : "emulated",
                 g_snd_rt ? ": the sound side runs by wall time on the worker; this session is not exactly replayable" : "");
    *core_out = core;
    return th;
}

/* ---- disc read-ahead worker --------------------------------------------------------- */

/* One attempt per core tried: a thread that never starts keeps its own
 * go = -1 and returns whenever it runs, so it can never become a second worker. */
typedef struct { volatile s32 core, go; } DiscTry;
static DiscTry g_disc_try[2];
static LightEvent g_disc_work_ev, g_disc_done_ev;
/* Timed, as snd_park: hle.c's loops look again after a timeout, so a lost signal costs 50 / 20 ms at most. */
static void disc_park(void) {
    g_core1_beat[C1_DISC]++;
    LightEvent_WaitTimeout(&g_disc_work_ev, 50000000LL);
}
static void disc_kick(void) { LightEvent_Signal(&g_disc_work_ev); }
static void disc_wait(void) { LightEvent_WaitTimeout(&g_disc_done_ev, 20000000LL); }
static void disc_done(void) { LightEvent_Signal(&g_disc_done_ev); }
static void disc_thread_fn(void *arg) {
    DiscTry *t = (DiscTry *)arg;
    hw_crash_install(3); /* exception handlers are per thread */
    t->core = svcGetProcessorID();
    while (t->go == 0) svcSleepThread(1000000);
    if (t->go < 0) return;
    gd_worker();
}

#define DISC_CORE1_PCT CORE1_BASE_PCT /* app CPU-time share on core 1 if nothing set more: the worker mostly waits for the card */

/* Disc read-ahead (hle.c) on another core: on a New 3DS core 1, else core 2
 * next to the sound worker (it preempts it briefly between reads: higher
 * priority, and it never spins). The worker only issues SD reads through its
 * own file handles and waits for them, so it needs little CPU time. It reports
 * the core it really runs on; if it never starts or shares the main thread's
 * core, every disc read stays on the main thread (synchronous, as before), as
 * on the Old 3DS (its core 1 belongs to sound) unless config disc_core says
 * otherwise. Emulation is identical either way. */
static Thread start_disc(int sound_core, int *core_out) {
    s32 prio = 0x30;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    prio -= 1; /* above the main thread and the sound worker */
    if (prio < 0x18) prio = 0x18;
    if (prio > 0x3F) prio = 0x3F;
    int tries[2], nt = 0, want = g_cfg.disc_core;
    if (want == -1 && g_is_new3ds) {
        /* core 1 first (the base CPU-time share), core 2 if core 1 refuses. The read-ahead stays on core 1 with
         * the other helper threads: core 2 holds the render job alone and the sound worker has core 3 (a console run:
         * the sound waits tripled with the helpers on the sound worker's core, and the read-ahead's priority is above
         * the sound worker's). disc_core=1 or 2 in config.txt still picks one core only. */
        tries[nt++] = 1;
        tries[nt++] = 2;
    } else if (want == 1 || want == 2) tries[nt++] = want;
    Thread th = NULL;
    int core = -1, req = -1;
    const char *why = want == 0 ? "config: main thread" : "Old 3DS: main thread";
    u32 pct = 0;
    Result rc_cpu = 0;
    s32 main_core = svcGetProcessorID();
    LightEvent_Init(&g_disc_work_ev, RESET_ONESHOT);
    LightEvent_Init(&g_disc_done_ev, RESET_ONESHOT);
    if (nt && !gd_async_open(disc_park, disc_kick, disc_wait, disc_done)) { nt = 0; why = "no read-ahead cache: main thread"; }
    for (int k = 0; k < nt && !th; k++) {
        int c = tries[k];
        DiscTry *t = &g_disc_try[k];
        t->core = -1;
        t->go = 0;
        req = c;
        if (c == 2 && !g_is_new3ds) { why = "core 2 not tried (Old 3DS): main thread"; continue; }
        if (c == 1) { /* threads on core 1 need an app CPU-time share (the sound worker may have set one) */
            APT_GetAppCpuTimeLimit(&pct);
            if (pct < DISC_CORE1_PCT) {
                rc_cpu = APT_SetAppCpuTimeLimit(DISC_CORE1_PCT); /* needs exheader MaxCpu >= limit */
#if !LOG_ALWAYS
                if (g_cfg.log) /* the disc read-ahead line is its only reader */
#endif
                APT_GetAppCpuTimeLimit(&pct);
                if (R_FAILED(rc_cpu)) {
                    hwlog_printf("sys: disc read-ahead: core 1 not available (limit rc %08lX)\n", (unsigned long)rc_cpu);
                    why = "core 1 not available: main thread";
                    continue;
                }
            }
        }
        Thread x = threadCreate(disc_thread_fn, t, 32 * 1024, prio, c, false);
        if (!x) {
            hwlog_printf("sys: disc read-ahead: threadCreate on core %d failed\n", c);
            why = "no worker thread: main thread";
            continue;
        }
        u64 t0 = svcGetSystemTick();
        while (t->core < 0 && svcGetSystemTick() - t0 < SYSCLOCK_ARM11 / 2) svcSleepThread(1000000);
        if (t->core < 0) {
            t->go = -1; /* returns whenever it runs; not joined */
            why = "worker never ran: main thread";
        } else if (t->core == main_core) {
            t->go = -1;
            if (R_SUCCEEDED(threadJoin(x, 1000000000ULL))) threadFree(x);
            why = "worker shares the main core: main thread";
        } else {
            th = x;
            core = t->core;
            gd_async_set(1);
            t->go = 1;
            why = core == sound_core ? "worker (shares the sound core)" : "worker";
        }
    }
    if (!th && nt) gd_async_close();
    hwlog_printf("sys: disc read-ahead core req %d actual %d cpulimit rc %08lX pct %lu prio 0x%lX decision %s\n", req, core,
                 (unsigned long)rc_cpu, (unsigned long)pct, (unsigned long)prio, why);
    if (core >= 0) dc_log("Disc: read-ahead worker on core %d\n", core);
    else dc_log("Disc: read on the main thread\n");
    *core_out = core;
    return th;
}

/* ---- the sound while the game is left (audio.c, "Quiet") ------------------------------- */

#define QUIET_WAIT_MS 100 /* HOME and the lid wait for silence at most this long (it takes about 40 ms). Too short a wait
                             costs the crack at the way back that there was without it, nothing else */
static u64 g_left_t[2]; /* when the game was left: for HOME or the lid, for a page */
static float g_left_wait;
static void sound_left(u32 why) {
    g_left_t[why == AUDIO_QUIET_PAGE] = svcGetSystemTick();
    audio_quiet(why, 1);
}
/* HOME and the lid: when the hook returns the console stops the DSP, which goes on with what is queued now. */
static void sound_left_wait(void) {
    const u64 t0 = svcGetSystemTick();
    while (!audio_quiet_done() && svcGetSystemTick() - t0 < (u64)(QUIET_WAIT_MS * TICKS_PER_MS)) svcSleepThread(1000000);
    g_left_wait = (float)((svcGetSystemTick() - t0) / TICKS_PER_MS);
}
static void sound_back(u32 why) {
    const int page = why == AUDIO_QUIET_PAGE;
    const u64 t0 = g_left_t[page];
    g_left_t[page] = 0;
    audio_quiet(why, 0);
    if (!t0 || !g_snd_rt || !g_cfg.audio_quiet) return;
    float queued, silent;
    audio_quiet_stats(&queued, &silent);
    hwlog_printf("audio: frame %lu quiet %.2f s (%s): %.0f ms were queued, silent after %.0f ms, waited %.0f ms\n",
                 (unsigned long)g_hw_frame, (svcGetSystemTick() - t0) / (double)SYSCLOCK_ARM11, page ? "page" : "away",
                 queued, silent, page ? 0.0f : g_left_wait);
}

/* ---- APT events ------------------------------------------------------------------- */

/* libctru 2.x runs every hook on the main thread, inside aptMainLoop (HOME, sleep). APTHOOK_ONEXIT is
 * not handled: libctru calls it from aptExit after main returns, and every return of main after aptHook
 * unhooks first (the exits save and flush on their own). */
static aptHookCookie g_apt_cookie;
static volatile u64 g_apt_since, g_apt_excl;
static volatile u32 g_apt_events;
static void apt_cb(APT_HookType hook, void *param) {
    (void)param;
    static const char *const names[] = {"suspend", "restore", "sleep", "wakeup", "exit"};
    u64 now = svcGetSystemTick();
    if (hook == APTHOOK_ONSUSPEND || hook == APTHOOK_ONSLEEP) {
        g_apt_since = now;
        g_hw_paused = 1;
        sound_left(AUDIO_QUIET_AWAY); /* first: what follows here gives it the time it takes */
    } else if ((hook == APTHOOK_ONRESTORE || hook == APTHOOK_ONWAKEUP) && g_apt_since) {
        g_apt_excl += now - g_apt_since; /* not run time: left out of the frame timing */
        g_apt_since = 0;
        g_hw_paused = 0;
    }
    g_apt_events++;
    hwlog_printf("apt: frame %lu t %.3f event %s\n", (unsigned long)g_hw_frame, now_s(),
                 (unsigned)hook < 5 ? names[hook] : "?");
    if (hook == APTHOOK_ONRESTORE || hook == APTHOOK_ONWAKEUP) sound_back(AUDIO_QUIET_AWAY);
    if (hook == APTHOOK_ONSUSPEND || hook == APTHOOK_ONSLEEP) {
        /* the player may power off from HOME: a finished save first. Their time is part of the
         * paused interval (g_apt_excl): neither adds to g_hw_excl while g_hw_paused is set. */
        pvr_c3d_job_join(); /* no render job (a flush on core 2) in flight while the GPU right goes (render_job 1) */
        pvr_c3d_early_undo(); /* a picture drawn before its turn lies in video memory, which the system uses too */
        vmu_sd_flush(g_hw_frame, 1, 0);
#if SETTINGS_ON
        update_pause(); /* update.txt, if an answer that came in play changed it (main thread: hooks run here) */
#endif
        pvr_c3d_stereo_withdraw(); /* stereo 3D: a power-off from HOME must not leave the guard's "trying" behind */
        hwlog_flush_all(); /* bench_frames.csv too */
        sound_left_wait();
    }
}

/* ---- replay ------------------------------------------------------------------------ */

/* The replayed log's hash checkpoints, the warp machine's poke: lines and
 * its arrival lines (core/game/replog.c, growable: a long session has more than
 * the 256 hash lines a fixed array would keep). At boundary N, after the
 * hash block: the arrival checks of N, then its pokes, applied verbatim in
 * log order (the value each replaces is checked and written anyway), exactly
 * where the warp machine wrote them. */
typedef struct { u32 frame; DcInput in; } Rep;
static Rep *g_rep;
static u32 g_rep_n, g_rep_i;
static RepLog g_rl;
static u32 g_hash_ok, g_hash_bad, g_rep_last, g_rep_end;
static int g_rep_video; /* the session's "video: mode N" (core log line), 0 if none */
static int g_rep_vmu_line, g_rep_vmu_kind; /* the replayed session's "vmu:" line */
static u32 g_rep_vmu_hash;

static void replay_load(void) {
    if (!REPLAY_ON) return; /* the play app ignores replay.txt (hw.h REPLAY_ON): no message, no log line */
    {   /* the app replays only its own engine's recordings (fastapp.h) */
        const char *why = fast_replay_refusal(DATA_DIR "/replay.txt");
        if (why) {
            char one[200]; /* the log's line on one line */
            snprintf(one, sizeof one, "%s", why);
            for (char *c = one; *c; c++)
                if (*c == '\n') *c = ' ';
            shout(33, "replay.txt not used:\n%s\n", why);
            hwlog_printf("sys: replay.txt refused: %s\n", one);
            return;
        }
    }
    FILE *rf = fopen(DATA_DIR "/replay.txt", "r");
    if (!rf) return;
    char line[1024]; /* the logger's lines are at most HWLOG_LINE_MAX (767) characters */
    u32 cap = 0, bytes = 0, fnv = 2166136261u;
    int have_rtc = 0;
    replog_init(&g_rl);
    while (fgets(line, sizeof(line), rf)) {
        for (const char *c = line; *c; c++) { fnv = (fnv ^ (u8)*c) * 16777619u; bytes++; }
        unsigned long base;
        unsigned fr, btn, lt, rt;
        int jx, jy, vm;
        if (replog_line(&g_rl, line) != REPLOG_NONE) continue; /* hash:, poke: and arrival lines (complete ones only) */
        if ((sscanf(line, "perf: frame %u", &fr) == 1 || sscanf(line, "end: frame %u", &fr) == 1) && fr > g_rep_end)
            g_rep_end = fr; /* the session's length, for the benchmark report (tools/reports/benchreport.py) */
        else if (sscanf(line, "rtc: base %lu", &base) == 1) { aica_set_rtc_base((u32)base); have_rtc = 1; }
        else if (sscanf(line, "video: mode %d", &vm) == 1) { if (!g_rep_video) g_rep_video = vm; }
        else if (!g_rep_vmu_line && vmu_parse_log_line(line, &g_rep_vmu_kind, &g_rep_vmu_hash)) g_rep_vmu_line = 1;
        else if (strchr(line, '\n') && /* a line cut by closing the emulator is not an input */
                 sscanf(line, "input: frame %u btn %x lt %u rt %u jx %d jy %d", &fr, &btn, &lt, &rt, &jx, &jy) == 6) {
            if (g_rep_n == cap) {
                cap = cap ? cap * 2 : 1024;
                Rep *nr = (Rep *)realloc(g_rep, cap * sizeof(Rep));
                if (!nr) { hwlog_printf("replay: out of memory at %lu inputs\n", (unsigned long)g_rep_n); break; }
                g_rep = nr;
            }
            Rep *r = &g_rep[g_rep_n++];
            r->frame = fr;
            r->in.buttons = (u16)btn; r->in.ltrig = (u8)lt; r->in.rtrig = (u8)rt;
            r->in.joyx = (s8)jx; r->in.joyy = (s8)jy;
            if (fr > g_rep_last) g_rep_last = fr;
        }
    }
    fclose(rf);
    if (!have_rtc) { /* no start time: a play log made without config record=1 (hw.h), which cannot be replayed */
        replog_free(&g_rl); /* empty again (replog_init's state) */
        free(g_rep);
        g_rep = NULL;
        g_rep_n = g_rep_last = g_rep_end = 0;
        g_rep_video = g_rep_vmu_line = 0;
        shout(33, "replay.txt not used: not a recording\n(a log is one only with record=1)\n");
        hwlog_printf("sys: replay.txt refused: not a recording (no rtc: base line), bytes %lu fnv %08lX\n",
                     (unsigned long)bytes, (unsigned long)fnv);
        return;
    }
    replog_finish(&g_rl); /* sorted by frame, log order within a frame */
    say(0, "Replaying %lu inputs from replay.txt\n", (unsigned long)g_rep_n);
    if (g_rl.npoke || g_rl.narr) say(0, "with %lu warp pokes, %lu arrivals\n", (unsigned long)g_rl.npoke, (unsigned long)g_rl.narr);
    hwlog_printf("replay: %lu inputs, %lu hash lines, %lu pokes, %lu arrivals%s\n", (unsigned long)g_rep_n,
                 (unsigned long)g_rl.nhash, (unsigned long)g_rl.npoke, (unsigned long)g_rl.narr,
                 g_rl.oom ? " (OUT OF MEMORY: lines dropped)" : "");
    /* session_end: the last frame of the recorded session (its last perf: or end: line) */
    hwlog_printf("sys: replay bytes %lu fnv %08lX inputs %lu last_input %lu hashes %lu last_hash %lu session_end %lu"
                 " pokes %lu arrivals %lu\n",
                 (unsigned long)bytes, (unsigned long)fnv, (unsigned long)g_rep_n, (unsigned long)g_rep_last,
                 (unsigned long)g_rl.nhash, (unsigned long)(g_rl.nhash ? g_rl.hash[g_rl.nhash - 1].frame : 0),
                 (unsigned long)g_rep_end, (unsigned long)g_rl.npoke, (unsigned long)g_rl.narr);
}

static int g_rep_without; /* what the checkpoints leave out where this run's state of trifar, objfar, unseen, hidden_draw,
                           * tails_once or water is not the recording's, or the mixer changes it (keymix): replog_hash_ok */

/* 'check:' against the recorded session's hash lines of this boundary (rh[n], from replog_hashes). */
static int replay_check(u32 fr, const RepHash *rh, u32 n, u32 hc, u32 hr, u32 ha) {
    int res = 0;
    for (u32 k = 0; k < n; k++) {
        int ok = replog_hash_ok(&rh[k], hc, hr, ha, g_rep_without);
        if (ok) g_hash_ok++; else g_hash_bad++;
        hwlog_printf("check: frame %lu replay %s\n", (unsigned long)fr, ok ? "match" : "MISMATCH");
        if (!ok) res = -1;
        else if (!res) res = 1;
    }
    return res;
}

/* replog_boundary's arrival checks and bad pokes */
static void replay_report(const char *line) { hwlog_printf("%s\n", line); }

/* ---- the scene skip (core/game/sceneskip.h, docs/design/scene-skip.md), always on: START ends a story cutscene,
 * START or A a story movie (on the player's own save only the proven scenes and open movies: sceneskip.h;
 * vmu_sd_closed). Live in the play app's own sessions only: compiled out of the benchmark build (its START taps fall
 * inside Sonic's first scene) and of the hardware test (it plays on the real card); a replay applies the log's skip
 * records instead (replog.h), with the same stop fence. All of the 3DS's part is here, but for three calls in main()
 * and the hint. */
#if PLAYWARP && !defined(SA_AUTOSTART)
#define SKIP_LIVE 1
#else
#define SKIP_LIVE 0
#endif
static int g_skip_live;
static void skip_log(const char *line) { /* skip: and poke: lines must not be dropped: a replay needs them */
    u32 n = (u32)strlen(line);
    char buf[256];
    if (n > sizeof buf - 2) n = sizeof buf - 2;
    memcpy(buf, line, n);
    buf[n++] = '\n';
    if (!hwlog_room(n + 64)) hwlog_flush();
    hwlog_write(buf, n);
}
static void skip_fence(int on) { movie_native_stop_fence(on); }
static void skip_replay_stop(void) { sceneskip_replay_stop(); }
static int skip_cpu(u32 *pc, u32 *r15) {
    *pc = g_cpu.pc;
    *r15 = g_cpu.r[15];
    return 1;
}
static void skip_start(int replaying) {
    g_replog_cpu = skip_cpu;
    g_replog_movie_stop = skip_replay_stop;
    g_skip_live = SKIP_LIVE && !replaying && g_con_mode == CON_HUD;
    sceneskip_init(skip_log, skip_fence, g_skip_live);
    sceneskip_set_rows(g_cfg.skip_cutscenes, g_cfg.skip_movies);
#if SKIP_LIVE
    sceneskip_set_guard(vmu_sd_skip_copy); /* the card file copied aside before the first skip on the own save */
#endif
    hwlog_printf("sys: scene skip %s cutscenes %d movies %d\n", g_skip_live ? "live" : replaying ? "replay" : "off",
                 g_cfg.skip_cutscenes, g_cfg.skip_movies);
}
#if PLAYWARP
static void skip_input(DcInput *in, u32 held) {
#if SKIP_LIVE
    if (!g_skip_live) return;
    sceneskip_set_rows(g_cfg.skip_cutscenes, g_cfg.skip_movies); /* both always 1 (hw.h): no row turns them off */
    sceneskip_input((u32)dc_stats()->frames, in, (held & KEY_SELECT) != 0, vmu_sd_closed(), 1);
#else
    (void)in; (void)held;
#endif
}
#endif
/* Room for the lines of a switch that a replay repeats (a skip, the lag step, 60 fps), or the switch waits for a later field.
 * Only a recording is replayed: in any other session the game does not wait for a log that takes no more (a full card). */
static int log_takes(u32 n) {
    return !g_cfg.record || hwlog_room(n);
}
static void skip_boundary(u32 fr) { /* after the warp machine's writes of boundary fr */
    SkipCpu c = {g_cpu.pc, g_cpu.r[15], g_cpu.gbr, g_cpu.mach, g_cpu.macl, g_cpu.fr[12], g_cpu.fr[13], g_cpu.fr[14],
                 g_cpu.fr[15]};
    sceneskip_boundary(fr, &c, vmu_sd_closed(), warp_busy(), log_takes(1024));
    const SkipStats *k = sceneskip_stats();
    g_crash_skip[0] = k->last_frame;
    g_crash_skip[1] = (u32)k->last_kind << 16 | ((u32)k->last_ev & 0xFFFFu);
}

/* The 60 fps option's lines (core fps60.c): the log; in a replay every switch is checked against the
 * recorded one (replog_fps60_switch). */
static int g_fps60_replay;
static Fps60Policy g_fps60_pol; /* mode 2's adaptive policy (live play) */
static void fps60_log_line(const char *line) {
    hwlog_printf("%s\n", line);
    if (g_fps60_replay && !strncmp(line, "fps60: field ", 13) && strstr(line, " cadence ")) {
        if (!replog_fps60_switch(&g_rl, line, replay_report)) hwlog_flush(); /* a divergence: on the card at once */
    }
}

/* The lag step's lines (core/fast/lagstep.c, "Keep game speed"): the log; in a replay every decision line is checked
 * against the recorded one (replog_lag_switch). */
static int g_lag_replay;
static int g_lag_rule; /* the play app's mode (keep_speed_rule: clock, behind or selective) */
static int g_video_hz = 60; /* the session's video mode (60 or 50; Settings "Video mode", config video=, a replay's) */
static int g_lag_late; /* the play app started unarmed: the row's first On arms the step (lag_arm_late) */
static LagPolicy g_lag_pol; /* modes 2 and 3's policy (live play) */
static LagClock g_lag_clk;  /* mode 4's account (live play) */
static void lag_log_line(const char *line) {
    if (!hwlog_room(512)) hwlog_flush(); /* a decision line must not be dropped: a replay checks each one */
    hwlog_printf("%s\n", line);
    if (g_lag_replay && (!strncmp(line, "lag: third ", 11) ||
                         (!strncmp(line, "lag: field ", 11) && strstr(line, " total ")))) {
        if (!replog_lag_switch(&g_rl, line, replay_report)) hwlog_flush(); /* a divergence: on the card at once */
    }
}

/* ---- per-frame record (frames.csv) ------------------------------------------------- */

/* One row per field (tools/reports/hwlog.py, benchreport.py and audio_sim.c read them).
 * The hardware test writes frames v2 (about 145 bytes a row, so the
 * SD writes weigh little on the measurement): every time in microseconds (the
 * header's tick_hz is 1000000, 3ds_hz the 3DS tick; t0_us the end of field
 * 0), flags in hex without leading zeros. A field's wall is the difference of
 * its end and the previous field's end, both converted, so a field's end is
 * t0_us + the walls so far, exactly; the parts are each rounded down (within
 * 1 us). gpu_us is the GPU time of the frames that finished since the
 * previous row (bit 27, F_GPU, says one did; 0 without it). topcmd and topw
 * are the field's hash of the top screen's command words with addresses
 * masked (0: no top frame in the field) and their count (pvr_c3d_topcmd_take,
 * topcmd_hash.h): two builds that draw the same pictures give the same
 * values. With config keymix=1, 2 or 3 there are five more columns, the last
 * ones: mix says in hex which of the mixed switches are on when the field
 * ends (core keymix.h; the bits are named in the log's "keymix: pattern"
 * line), extra the kind of extra work that the job of the picture being drawn
 * will do (core extrawork.h; 0 none); jobf, job_us and extra_us are about a
 * render job that has ended: the field it was posted in (0: none ended), its
 * time and the extra work's part of it. (Frames v1, which
 * older tools still read, had the times in 3DS ticks, a t_end column and
 * flags as 8 hex digits.) */
#ifdef SA_STAMPS
/* the stamps' columns (core where.h; docs/CONSOLE_TESTING.md "Stamps"), after gpu_us: microseconds inside sh4_run and
 * inside dc_fast_advance, in the runtime's own per-field work (field begin and end), the number of sh4_run and
 * dc_fast_advance calls, the spin passes of the frame, step and render waits, the clock reads (the stamps' cost), the
 * microseconds inside the level's task and the event list */
#define STAMP_COLS ",st_run,st_adv,st_fix,st_nrun,st_nadv,st_pf,st_ps,st_pk,st_po,st_rd,st_lvl,st_ev"
#else
#define STAMP_COLS ""
#endif
/* the top screen's command words of the field (the hardware test, which alone writes frames.csv) */
#if HWTEST
#define TOPCMD_COLS ",topcmd,topw"
#else
#define TOPCMD_COLS ""
#endif
static const char k_csv_cols[] =
    "frame,wall,emu,sh4,rnd,tex,aica,gd,syncw,qfull,prs,gpuw,snd,sleep,excl,wrk,insns,rins,nins,"
    "chash,pc,verts,batches,texdec,gdsec,flags,ccnt,pmn0,pmn1,gpu_us" TOPCMD_COLS STAMP_COLS "\n";
enum { F_RENDER = 1, F_PRESENT = 2, F_FBPATH = 4, F_HASH = 8, F_SHOT = 16, F_FLUSH = 32, F_MIX = 64, F_PLAY = 128,
       F_REPLAY = 256, F_APT = 512, F_MARK = 1024, F_QFULL = 2048 };
/* bit 26: the field ran in the 60 fps option's converted cadence (a picture every field; core fps60.h) */
#define F_FPS60 (1u << 26)
/* bit 27: a GPU time sample came in since the previous row (gpu_us is their sum) */
#define F_GPU (1u << 27)

/* u64 in decimal: u32 arithmetic once below 2^32 (a u64 division is a library call per digit; the same digits) */
static char *put_u(char *p, u64 v) {
    char t[24];
    int n = 0;
    while (v >> 32) {
        t[n++] = (char)('0' + v % 10);
        v /= 10;
    }
    u32 w = (u32)v;
    do t[n++] = (char)('0' + w % 10); while ((w /= 10) && n < 24);
    while (n) *p++ = t[--n];
    *p++ = ',';
    return p;
}
static char *put_x(char *p, u32 v) {
    for (int s = 28; s >= 0; s -= 4) *p++ = "0123456789ABCDEF"[(v >> s) & 15];
    *p++ = ',';
    return p;
}
/* hex without leading zeros */
static char *put_xs(char *p, u32 v) {
    int s = 28;
    while (s > 0 && !(v >> s)) s -= 4;
    for (; s >= 0; s -= 4) *p++ = "0123456789ABCDEF"[(v >> s) & 15];
    *p++ = ',';
    return p;
}
/* 3DS ticks to microseconds, rounded down, exact for every u64 (the field ends since the session start) */
static u64 tk_us(u64 t) { return t / SYSCLOCK_ARM11 * 1000000u + t % SYSCLOCK_ARM11 * 1000000u / SYSCLOCK_ARM11; }
/* a field's part: one multiply below 2^32 ticks (16 s), within 1 us of tk_us (2^32 * 10^6 / SYSCLOCK_ARM11 = 16019311.3) */
static u64 part_us(u64 t) { return t >> 32 ? tk_us(t) : (t * 16019311ull) >> 32; }
#define CSV_T(x) part_us(x)

#ifdef SA_STAMPS
/* ---- stamps, the platform's side (core where.h "stamps"; docs/CONSOLE_TESTING.md "Stamps") ---------------------------
 * The core fills g_sfield during dc_run_frame (fast.c, dc_hw.c); here a field starts with a clean record and, once it
 * is run, its totals go into the second's and its columns into frames.csv. Config whereprof=0 turns the clock off
 * (g_sfield_clock NULL): the core's stamp sites then cost one load and a branch, and the columns read zero. */
#include <stddef.h>
static u32 stamp_clock(void) { return (u32)svcGetSystemTick(); }
static double g_stamp_tick_cost; /* ticks per clock read, measured at start (the stamps' own cost) */
static struct {
    u64 fields, run, adv, fix, nrun, nadv, reads, ev, drop, pass_f, pass_s, pass_k, pass_o, sr, sr_ticks, nlvl, lvl;
} g_stsec;

static void stamp_start(void) {
    if (!g_cfg.whereprof) {
        hwlog_printf("sys: stamps off (config whereprof=0)\n");
        return;
    }
    u64 a = svcGetSystemTick();
    u32 sink = 0;
    for (int i = 0; i < 2000; i++) sink += stamp_clock();
    g_stamp_tick_cost = (double)(svcGetSystemTick() - a) / 2000.0 + (double)(sink & 0);
    g_sfield_clock = stamp_clock;
    hwlog_printf("sys: stamps on: %d events a field at most, clock read %.1f ticks\n", SE_EV_MAX, g_stamp_tick_cost);
}
static void stamp_field_begin(u32 t0) {
    if (!g_sfield_clock) return;
    memset(&g_sfield, 0, offsetof(StampField, ev_t)); /* the scalars; the arrays are filled as far as n_ev */
    g_sfield.reads = 0;
    g_sfield.t0 = t0;
}
static void stamp_field_end(void) {
    if (!g_sfield_clock) return;
    const StampField *f = &g_sfield;
    g_stsec.fields++;
    g_stsec.run += f->run_t;
    g_stsec.adv += f->adv_t;
    g_stsec.fix += f->fix_t;
    g_stsec.nrun += f->n_run;
    g_stsec.nadv += f->n_adv;
    g_stsec.reads += f->reads;
    g_stsec.ev += f->n_ev;
    g_stsec.drop += f->n_drop;
    g_stsec.pass_f += f->pass_f;
    g_stsec.pass_s += f->pass_s;
    g_stsec.pass_k += f->pass_k;
    g_stsec.pass_o += f->pass_o;
    g_stsec.nlvl += f->n_lvl;
    g_stsec.lvl += f->lvl_t;
    for (u32 i = 0; i < f->n_ev; i++) { /* STARTRENDER: the handler's time (R to T) */
        if (f->ev_c[i] == SE_SR) {
            g_stsec.sr++;
            if (i + 1 < f->n_ev && f->ev_c[i + 1] == SE_SR_END) g_stsec.sr_ticks += f->ev_t[i + 1] - f->ev_t[i];
        }
    }
}
static char *put_dec(char *p, u32 v) {
    char t[10];
    int n = 0;
    do { t[n++] = (char)('0' + v % 10u); v /= 10u; } while (v);
    while (n) *p++ = t[--n];
    return p;
}
/* the columns after gpu_us (STAMP_COLS), each followed by ','; st_ev: "<code><us>[:<instructions>]" joined by '/',
 * "-" when empty, a trailing "+N" counts the events that did not fit */
static char *put_stamp_cols(char *p) {
    const StampField *f = &g_sfield;
    const int on = g_sfield_clock != NULL;
    p = put_u(p, on ? CSV_T((u64)f->run_t) : 0);
    p = put_u(p, on ? CSV_T((u64)f->adv_t) : 0);
    p = put_u(p, on ? CSV_T((u64)f->fix_t) : 0);
    p = put_u(p, on ? f->n_run : 0);
    p = put_u(p, on ? f->n_adv : 0);
    p = put_u(p, on ? f->pass_f : 0);
    p = put_u(p, on ? f->pass_s : 0);
    p = put_u(p, on ? f->pass_k : 0);
    p = put_u(p, on ? f->pass_o : 0);
    p = put_u(p, on ? f->reads : 0);
    p = put_u(p, on ? CSV_T((u64)f->lvl_t) : 0);
    if (!on || !f->n_ev) *p++ = '-';
    for (u32 i = 0; on && i < f->n_ev; i++) {
        if (i) *p++ = '/';
        *p++ = (char)f->ev_c[i];
        p = put_dec(p, (u32)CSV_T((u64)f->ev_t[i]));
        if (f->ev_n[i]) {
            *p++ = ':';
            p = put_dec(p, f->ev_n[i]);
        }
    }
    if (on && f->n_drop) {
        *p++ = '+';
        p = put_dec(p, f->n_drop);
    }
    *p++ = ',';
    return p;
}
#endif /* SA_STAMPS */

/* ---- per-field timing of the benchmark builds (bench_frames.csv) ------------------- */

/* SA_AUTOSTART builds without SA_HWTEST (whose frames.csv has all of this)
 * write sdmc:/3ds/sarecomp/bench_frames.csv, one line per emulated field:
 *   frame  the field's number (1 = the first; the numbering of hash:, perf:,
 *          bench: and check: lines and of host frame dumps)
 *   work   its 3DS time in ticks (tick_hz in the header), without logging,
 *          SD flushes, hashes, screenshots, saves and sleep: the time that
 *          bench: lines add up as "work"
 *   wall   the whole field in ticks (work + the excluded time + sleep)
 *   fcyc   its emulated length in SH-4 cycles at 200 MHz (3336375 in the
 *          game's 60 Hz mode = 59.945 fields/s, 4000000 in the 50 Hz mode)
 *   flags  hex, the frames.csv bits: 1 rendered (STARTRENDER in this field),
 *          2 presented (a new picture shown), 4 framebuffer path, 8 hash,
 *          16 shot, 32 SD flush after the previous field, 0x100 replaying,
 *          0x200 HOME/sleep event; bits 16-23 the number of renders
 * The line is formatted after the field's timing is taken, into a 32 KB
 * buffer that hwlog_flush writes once half full (every 4-15 s); like the
 * other logging its time (and the write's, part of the flush) is left out of
 * the next field's work. "benchframes:" log lines every 2,500 fields give the
 * cost. config csv=0 turns the file off. tools/reports/benchreport.py reads it. */
#if defined(SA_AUTOSTART) && !HWTEST
#define BENCH_FRAMES 1
static char g_bf_buf[32u << 10];
#else
#define BENCH_FRAMES 0
#endif
static u32 g_bf_lines;
static u64 g_bf_ticks; /* formatting and buffering the lines */

#if BENCH_FRAMES
/* u32 decimal. v / 10 as a multiply (exact for every u32): with v / 10 and
 * v % 10 side by side GCC 16 calls __aeabi_uidivmod for each digit. */
static char *put_d(char *p, u32 v, char sep) {
    char t[10];
    int n = 0;
    do {
        u32 q = (u32)(((u64)v * 0xCCCCCCCDu) >> 35);
        t[n++] = (char)('0' + (v - q * 10u));
        v = q;
    } while (v && n < 10);
    while (n) *p++ = t[--n];
    *p++ = sep;
    return p;
}
static char *put_h(char *p, u32 v, char sep) { /* hex without leading zeros */
    int s = 28;
    while (s > 0 && !(v >> s)) s -= 4;
    for (; s >= 0; s -= 4) *p++ = "0123456789abcdef"[(v >> s) & 15];
    *p++ = sep;
    return p;
}
static u32 clamp32(u64 v) { return v > 0xFFFFFFFFu ? 0xFFFFFFFFu : (u32)v; }
#endif

static void bench_frames_line(u32 fr) {
    hwlog_printf("benchframes: frame %lu lines %lu bytes %llu writes %lu drops %lu rec_us %.2f rec_ms %.1f write_ms %.1f\n",
                 (unsigned long)fr, (unsigned long)g_bf_lines, (unsigned long long)g_aux_bytes, (unsigned long)g_aux_writes,
                 (unsigned long)g_aux_drops, g_bf_lines ? (double)g_bf_ticks / g_bf_lines / (TICKS_PER_MS / 1000.0) : 0.0,
                 (double)g_bf_ticks / TICKS_PER_MS, (double)g_aux_ticks / TICKS_PER_MS);
}

/* ---- end of run --------------------------------------------------------------------- */

static u64 g_sum_excl, g_sum_sleep, g_sum_wall; /* since frame 1 */
static u32 g_stop_at;

/* suffix: NULL (periodic) or "mark". 1 if a shot was written. */
static int write_shot_if_ready(u32 frame, u32 req_frame, const char *suffix) {
    const u8 *bmp;
    u32 size;
    int fbp;
    if (!pvr_c3d_take_shot(&bmp, &size, &fbp)) return 0;
    u64 t0 = svcGetSystemTick();
    char name[48];
    if (suffix) snprintf(name, sizeof name, "shots/f%06lu_%s.bmp", (unsigned long)req_frame, suffix);
    else snprintf(name, sizeof name, "shots/f%06lu.bmp", (unsigned long)req_frame);
    int ok = hwlog_put_file(name, bmp, size, NULL, 0);
    u64 dt = svcGetSystemTick() - t0;
    g_hw_excl += dt;
    hwlog_printf("shot: frame %lu file %s src %s captured_at %lu ok %d ms %.1f\n", (unsigned long)req_frame, name,
                 fbp ? "fb" : "rt", (unsigned long)frame, ok, dt / TICKS_PER_MS);
    { /* stereo 3D: a pair frame's right eye; the file above is the left eye */
        const u8 *rb;
        u32 rsize;
        if (pvr_c3d_take_shot_right(&rb, &rsize)) {
            u64 tr = svcGetSystemTick();
            if (suffix) snprintf(name, sizeof name, "shots/f%06lu_%s_r.bmp", (unsigned long)req_frame, suffix);
            else snprintf(name, sizeof name, "shots/f%06lu_r.bmp", (unsigned long)req_frame);
            int rok = hwlog_put_file(name, rb, rsize, NULL, 0);
            u64 dtr = svcGetSystemTick() - tr;
            g_hw_excl += dtr;
            hwlog_printf("shot: frame %lu file %s right ok %d ms %.1f\n", (unsigned long)req_frame, name, rok,
                         dtr / TICKS_PER_MS);
        }
    }
    if (g_cfg.shot_bottom > 0 && bottom_c3d_live()) { /* the bottom target's last picture (= the bottom LCD); config shot_bottom */
        const u8 *bb;
        u32 bsize = 0;
        u64 tb = svcGetSystemTick();
        if (suffix) snprintf(name, sizeof name, "shots/f%06lu_%s_b.bmp", (unsigned long)req_frame, suffix);
        else snprintf(name, sizeof name, "shots/f%06lu_b.bmp", (unsigned long)req_frame);
        bb = bottom_ui_capture(&bsize);
        int bok = bb && hwlog_put_file(name, bb, bsize, NULL, 0);
        u64 dtb = svcGetSystemTick() - tb;
        g_hw_excl += dtb;
        hwlog_printf("shot: frame %lu file %s bottom ok %d ms %.1f\n", (unsigned long)req_frame, name, bok, dtb / TICKS_PER_MS);
    }
    return 1;
}

#if HWTEST
/* ---- the run selector (the hardware test only) -----------------------------------------------------------
 * A test's four runs are one title and one config file (test_config.txt when it exists, else config.txt), plus
 * runA.txt .. runD.txt next to it. At start, before
 * anything is logged or booted, the bottom screen asks "Run A, B, C or D: press A, B, X or Y" and lists each run with
 * the label its file gives itself (the first "#" comment line: the parser skips it), so a test describes its own runs; B,
 * X or Y held while the title starts counts (A must be a new press: it is the button that starts the title). Nothing
 * pressed for 10 s: Run A. run<letter>.txt is read over the config file (its keys win, same parser and checks); a
 * missing file leaves it alone. The letter, the file and the label are logged in boot.txt ("sys: run selector"). Keys
 * that main() has already used before the screen exists (linear_cap_mb) belong in the config file (test_config.txt
 * when it exists, else config.txt); the draw-order and function-tier switches are applied again after the choice.
 * Platform side only: no emulation state depends on it. */
#define RUN_SELECT_S 10
#define RUN_LABEL_MAX 33 /* the bottom console's 40 columns, less the "   A  " in front and one (no wrap) */
static char g_run_letter = 'A';
static char g_run_by[8] = "timeout";
static int g_run_lines = -1;      /* key lines in the run file, -1: file missing */
static u32 g_run_wait_ms;
static char g_run_labels[4][RUN_LABEL_MAX + 1];

/* The label of run `letter`: the first comment line of its file ("# Run C: ssaa on"), printable ASCII, cut to the
 * screen; else what the run reads. */
static void run_label(char letter, char *out) {
    char path[64], line[128];
    snprintf(path, sizeof path, DATA_DIR "/run%c.txt", letter);
    FILE *f = fopen(path, "r");
    if (!f) { /* "test_config.txt only, no runA.txt": 33 characters */
        snprintf(out, RUN_LABEL_MAX + 1, "%s only, no run%c.txt", hw_config_name(), letter);
        return;
    }
    out[0] = 0;
    for (int first = 1; !out[0] && fgets(line, sizeof line, f); first = 0) {
        size_t n = strlen(line);
        int whole = n && line[n - 1] == '\n';
        const char *t = line;
        if (first && (u8)t[0] == 0xEF && (u8)t[1] == 0xBB && (u8)t[2] == 0xBF) t += 3; /* a UTF-8 BOM (Notepad) */
        while (*t == ' ' || *t == '\t') t++;
        if (*t == '#') {
            while (*t == '#' || *t == ' ' || *t == '\t') t++;
            size_t k = 0;
            for (; t[k] && t[k] != '\r' && t[k] != '\n' && k < RUN_LABEL_MAX; k++)
                out[k] = t[k] >= 0x20 && t[k] < 0x7F ? t[k] : '?';
            while (k && out[k - 1] == ' ') k--;
            out[k] = 0;
        }
        if (!whole) { /* the rest of a longer line is not a line of its own */
            int c;
            while ((c = fgetc(f)) != EOF && c != '\n') {}
        }
    }
    fclose(f);
    if (!out[0]) snprintf(out, RUN_LABEL_MAX + 1, "run%c.txt over %s", letter, hw_config_name());
}

static void run_selector(void) {
    for (int i = 0; i < 4; i++) run_label((char)('A' + i), g_run_labels[i]);
    consoleSelect(&g_console);
    printf("\x1b[0m\n  Run A, B, C or D:\n  press A, B, X or Y\n  (A after %d seconds)\n\n"
           "   A  %s\n   B  %s\n   C  %s\n   D  %s\n\n", RUN_SELECT_S, g_run_labels[0], g_run_labels[1], g_run_labels[2],
           g_run_labels[3]);
    gfxFlushBuffers();
    const u64 t0 = svcGetSystemTick();
    int left = -1;
    char pick = 0;
    while (aptMainLoop()) {
        hidScanInput();
        const u32 held = hidKeysHeld(), down = hidKeysDown();
        const u32 ms = (u32)((svcGetSystemTick() - t0) / TICKS_PER_MS);
        /* B, X and Y count while held (hold one while the title starts); A needs a new press after the first second,
         * since the title is usually started with A and that press is still down at the first scan. */
        if (held & KEY_B) { pick = 'B'; strcpy(g_run_by, "B"); }
        else if (held & KEY_X) { pick = 'C'; strcpy(g_run_by, "X"); }
        else if (held & KEY_Y) { pick = 'D'; strcpy(g_run_by, "Y"); }
        else if ((down & KEY_A) && ms >= 1000) { pick = 'A'; strcpy(g_run_by, "A"); }
        if (pick) { g_run_wait_ms = ms; break; }
        if (ms >= RUN_SELECT_S * 1000u) { pick = 'A'; g_run_wait_ms = ms; break; }
        const int l = RUN_SELECT_S - (int)(ms / 1000u);
        if (l != left) { left = l; printf("\r  Run A in %2d s  ", l); }
        gfxFlushBuffers();
        gfxSwapBuffers();
        gspWaitForVBlank();
    }
    if (!pick) pick = 'A'; /* the application is closing: nothing to choose */
    g_run_letter = pick;
    char path[64];
    snprintf(path, sizeof path, DATA_DIR "/run%c.txt", pick);
    g_run_lines = hw_config_overlay(path);
    printf("\r\x1b[32m  Run %c\x1b[0m (run%c.txt %s)        \n\n", pick, pick, g_run_lines >= 0 ? "read" : "missing");
    gfxFlushBuffers();
    g_ta_tsort = g_cfg.tsort; /* the switches main() copied from config.txt before the screen was up */
    g_ta_tlocal = g_cfg.tlocal;
    g_recomp_func_enabled = g_cfg.functier;
    g_cwi_on = g_cfg.cwindex; /* the collision world index (config cwindex) */
    g_aica_bulk = g_cfg.aica_bulk; /* see hw.h */
    g_ta_pld = g_cfg.ta_pld;
    g_clinks_on = g_cfg.calllink;
#ifdef RECOMP_RLINKS_ON
    recomp_rl_set(g_cfg.retlink); /* the return links (hw.h retlink) */
#endif
#if DG_BUILD
    g_drawglue = g_cfg.drawglue; /* the draw glue (hw.h) */
#endif
    g_draw_skip = g_cfg.draw_skip; /* the measuring key draw_skip (core ninja_native.h); 0 unless a file sets it */
    g_hw_t0 = svcGetSystemTick(); /* log times start after the question */
}

static void *extra_take(u32 bytes) { return linearAlloc(bytes); } /* the extra work's buffers: where the vertices are */

/* The measuring key keymix (core keymix.h): the switch mixer takes the renderer's hook, once everything a switch asks
 * for at the start is there; the log says which bit of frames.csv's column mix is which switch, and what is left out. */
static void keymix_begin(void) {
    char line[HWLOG_LINE_MAX - 8];
    if (g_cfg.keymix & KEYMIX_EXTRA) /* its buffers go back when the renderer has stopped its jobs (pvr_c3d.c rj_exit) */
        extrawork_open(extra_take, linearFree, svcGetSystemTick, SYSCLOCK_ARM11 / 1000);
    if (!keymix_start(g_cfg.keymix)) {
        hwlog_printf("keymix: nothing to mix: %s\n", g_cfg.keymix & KEYMIX_EXTRA ? "no memory for the extra work" :
                     "every switch of the table is off");
        g_cfg.keymix = 0;
        return;
    }
    for (int i = 0; i < KEYMIX_LINES; i++)
        if (keymix_say(i, line, sizeof line)) hwlog_printf("%s\n", line);
    if (keymix_counts() <= g_rep_without) return;
    g_rep_without = keymix_counts();
    hwlog_printf("keymix: the checkpoints compare %s\n", g_rep_without > 1 ? "sound RAM alone" :
                 "main and sound RAM, not the CPU's hash");
}
/* Its scenes: a line at every change, "scene: frame N category name", as the PC runner's scene map names them, so that
 * tools/reports/keymix.py finds the acts in the log itself (benchreport.py --scenes reads the same lines). */
static void keymix_scene(u32 fr) {
    static SceneCtx ctx = {0, 1};
    static int last_cat = -1;
    static char last[96];
    SceneInfo si;
    char name[sizeof last];
    scene_read(&ctx, &si);
    scene_name(&si, name, sizeof name);
    if (si.cat == last_cat && !strcmp(name, last)) return;
    last_cat = si.cat;
    strcpy(last, name);
    hwlog_printf("scene: frame %lu %s %s\n", (unsigned long)fr, scene_cat_name(si.cat), name);
}
#endif /* HWTEST */

/* make does not track EXTRA_CFLAGS: objects of the other app or of a benchmark build linked from a reused
 * build directory would mix logging rules. Every object of this layer whose rules depend on the build switches
 * exports the build's name (hw.h SA_FLAVOUR); boot refuses a mix. */
static int flavour_mix(void) {
    return strcmp(g_flavour_main, g_flavour_hwlog) || strcmp(g_flavour_main, g_flavour_hwsys);
}

/* ---- main --------------------------------------------------------------------------- */

/* For the packed copy of the start-up image (core snapcopy.h): a file's size and the time the card gives it, 0 when it gives none
 * that can tell two files apart (before 2011, when the console came out: a clock never set, a tool that writes no time), and the
 * card's free bytes. */
static int start_image_stat(const char *path, u64 *size, u64 *time) {
    struct stat st;
    if (stat(path, &st) || R_FAILED(archive_getmtime(path, time)) || *time < 1293840000u) return 0;
    *size = (u64)st.st_size;
    return 1;
}
static u64 start_copy_room(void) {
    FS_ArchiveResource r;
    if (R_FAILED(FSUSER_GetArchiveResource(&r, SYSTEM_MEDIATYPE_SD))) return ~0ull;
    return (u64)r.clusterSize * r.freeClusters;
}

/* The boot's steps for the log (core g_boot_step): their names with their milliseconds, one line after the boot */
static char g_boot_line[320];
static u64 g_boot_t;
static void boot_step_ends(const char *done) {
    const size_t n = strlen(g_boot_line);
    snprintf(g_boot_line + n, sizeof g_boot_line - n, "%s%s %.1f", n ? "; " : "", done,
             (svcGetSystemTick() - g_boot_t) / TICKS_PER_MS);
    g_boot_t = svcGetSystemTick();
}

#if SETTINGS_ON
/* The player chose Stereo or Mono in the game's own Options (the core has seen the game write it into the console's flash,
 * which ends with the app): into settings.txt at once, between two fields as a save on the memory card. When the card
 * cannot be written the choice holds until the app closes, and the next save of the Menu's Settings tries again. */
static void sound_output_keep(u32 fr) {
    const int now = dc_sound_output();
    if (LIKELY(now == g_cfg.sound_output)) return;
    g_cfg.sound_output = now;
    settings_set(SK_SOUND_OUTPUT, now);
    if (!settings_dirty()) return;
    const u64 t0 = svcGetSystemTick();
    g_hw_beat++;
    settings_save(fr); /* logs its result */
    g_hw_beat++;
    const u64 dt = svcGetSystemTick() - t0;
    g_hw_excl += dt;
    hwlog_printf("sound: frame %lu output %s kept in settings.txt took %.1f ms\n", (unsigned long)fr, now ? "mono" : "stereo",
                 dt / TICKS_PER_MS);
}
#endif

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    g_hw_t0 = svcGetSystemTick();
    hw_config_load();  /* sdmc is mounted before main; the defaults (cores, render_job, flush) are in hw_config_defaults */
    g_ta_tsort = g_cfg.tsort; /* translucent draw order (config tsort) */
    g_ta_tlocal = g_cfg.tlocal; /* its local-pair pass (config tlocal) */
    g_recomp_func_enabled = g_cfg.functier; /* the function tier (config functier): read by recomp_init, inside dc_boot below */
    g_cwi_on = g_cfg.cwindex; /* the collision world index (config cwindex; core game_native.h): read at every run of its blocks */
    g_aica_bulk = g_cfg.aica_bulk; /* hw.h: the AICA DMA in one piece, the TA walk's prefetch, the call links */
    g_ta_pld = g_cfg.ta_pld;
    g_clinks_on = g_cfg.calllink;
#if DG_BUILD
    g_drawglue = g_cfg.drawglue; /* the draw glue (hw.h): the fused model draw */
#endif
#ifdef RECOMP_RLINKS_ON
    recomp_rl_set(g_cfg.retlink); /* the return links (hw.h retlink): recomp_init, inside dc_boot below, keeps it */
    whole_host_stack((const char *)g_mem_stack); /* this thread's, 32 KiB (hwsys.c) */
#endif
    hw_linear_cap();   /* before anything takes linear memory */
    osSetSpeedupEnable(true);
    fbvram_gfx_init(); /* gfxInitDefault, the top screen's pictures in video memory (config fbvram) */
    console_open();

    say(33, "%s\n", SA_FLAVOUR_TITLE);
#if HWTEST
    run_selector();
    if (fbvram_moved()) { /* the run file asks for the other place: the screens made again */
        gfxExit();
        fbvram_gfx_init();
        console_open();
        say(33, "%s\n", SA_FLAVOUR_TITLE);
        say(32, "Run %c\n", g_run_letter);
    }
#endif
    u32 lin_after_gfx = linearSpaceFree();
    hw_sys_detect();
    if (flavour_mix()) {
        int logged = hwlog_open();
        /* the parts' names go only to the log line below (dropped when the play app's log is off): a developer's
         * matter, the player needs only the sentence */
        shout(31,
              "Mixed build: this app's parts come from\ndifferent builds. Rebuild it from a\nclean build directory.\n");
        if (logged) {
            hwlog_printf("error: mixed builds: main %s hwlog %s hwsys %s (rebuild in a clean build directory)\n",
                         g_flavour_main, g_flavour_hwlog, g_flavour_hwsys);
            hwlog_close();
        }
        wait_exit();
        gfxExit();
        return 0;
    }
    say(0, "Model: %s, %s\n", g_is_new3ds ? "New 3DS" : "Old 3DS", g_is_emu ? "emulator" : g_is_luma ? "Luma3DS" : "stock");
    if (g_mem_short) {
        int logged = hwlog_open();
        if (logged && (LOG_ALWAYS || g_cfg.log)) hw_sys_header(); /* hwlog_open returns 1 with the log off too */
        if (g_mem_short == 2) shout(31, "The console refused the memory at %08lX.\n", (unsigned long)g_mem_refused);
        else shout(31, "Not enough memory: memtype %lu, %luK free.\n", (unsigned long)g_mem_memtype,
                   (unsigned long)(g_mem_remaining >> 10));
        /* What helps depends on the model: the New 3DS runs the CIA in its 124 MB mode; the Old 3DS's
         * 80 MB mode holds only an image built with the smaller tables (a manual recipe, docs/design/recompiler-blocks.md). */
        const char *why;
        if (g_mem_short == 2) { /* never another place: the address is compiled in (hwsys.c fixed_map) */
            why = "a block at a fixed address was refused";
            shout(0, "Restart the console, then start the game\nagain.\n");
        } else if (g_is_new3ds && envIsHomebrew()) {
            why = "install the CIA (124 MB mode)";
            shout(0, "Install and launch the CIA: it runs in\nthe New 3DS's 124 MB mode, which a .3dsx\nstarted this way does not get.\n");
        } else if (g_is_new3ds) {
            why = "this memory mode is too small (the CIA asks for the 124 MB mode)";
            shout(0, "This memory mode is too small: the CIA\nruns in the New 3DS's 124 MB mode.\n");
        } else if (!hw_old3ds_80mb_fits()) {
            why = "this release needs a New 3DS (an Old 3DS table build is a manual recipe: docs/design/recompiler-blocks.md)";
            shout(0, "This release needs a New 3DS.\n");
        } else if (envIsHomebrew()) {
            why = "install the CIA (80 MB mode)";
            shout(0, "Install and launch the CIA: the Old 3DS\nneeds its 80 MB mode, which a .3dsx from\nthe Homebrew Launcher does not get.\n");
        } else {
            why = "this memory mode is too small (the CIA asks for the 80 MB mode)";
            shout(0, "This memory mode is too small: the CIA\nruns in the Old 3DS's 80 MB mode.\n");
        }
        if (logged) {
            hwlog_printf("error: not enough memory (memtype %lu, %luK, image %luK, refused %08lX): %s\n", (unsigned long)g_mem_memtype,
                         (unsigned long)(g_mem_remaining >> 10), (unsigned long)(hw_image_size() >> 10), (unsigned long)g_mem_refused, why);
            hwlog_boot_commit(1);
            hwlog_close();
        }
        wait_exit();
        gfxExit();
        return 0;
    }
    /* libctru does not block HOME in a non-standard memory layout (Old 3DS
     * 96 MB mode), where HOME Menu cannot run. */
    u32 mt = g_mem_memtype;
    int home_blocked = (mt >= 1 && mt <= 5) || mt == 7 || !g_cfg.home;
    if (home_blocked) aptSetHomeAllowed(false);

    if (!hwlog_open()) shout(31, "Cannot write logs to the SD card!\n");
    hw_crash_install(0);
    g_hw_phase = PH_BOOT;
#if !LOG_ALWAYS
    /* hw_sys_header's system queries and hw_config_log feed only the log: none while it is off, the play app's
     * default. hw_sys_header also repeats the New 3DS speed-up (osSetSpeedupEnable above already set it) and makes
     * the first, cached fast_audio_clock_real() call for its engine line; the Audio line and start_sound below make
     * that call with the same inputs, so skipping both is safe. */
    if (g_cfg.log) {
#endif
    hw_sys_header();
#if HWTEST
    hwlog_printf("sys: run selector %c file run%c.txt found %d lines %d chosen by %s after %lu ms label \"%s\"\n", g_run_letter,
                 g_run_letter, g_run_lines >= 0, g_run_lines >= 0 ? g_run_lines : 0, g_run_by, (unsigned long)g_run_wait_ms,
                 g_run_labels[g_run_letter - 'A']);
#endif
    hw_config_log();
#if !LOG_ALWAYS
    }
#endif
    hwlog_printf("sys: home %s sleep %s\n", home_blocked ? "blocked" : "allowed", "allowed");
    fbvram_log();
    mem_stage("gfx");
    hwlog_boot_commit(0); /* boot.txt: if the run dies during boot, this is on the card */
    aptHook(&g_apt_cookie, apt_cb, NULL);
#if SETTINGS_ON
    /* The update check's worker (update.h): detached, never waited for, never joined; the main thread calls no
     * network function on any path, the early returns below included. A worker still busy ends with the process:
     * hwsys.c's own __libctru_exit keeps the heaps it runs on mapped until then (libctru's would free them first). */
    update_start();
#endif
    g_gd_log_max = (u32)g_cfg.log_gd;
    if (HWTEST && g_cfg.probes) {
        say(0, "Running boot probes...\n");
        hw_probes_cpu();
#if HWTEST
        hwprobe_layout();
#endif
    }
#if HWTEST
    if (g_cfg.probe) { /* config probe=1 (hwprobe.c): core 3, the scheduler, the flush SVC and the CPU probes */
        say(0, "Running the CPU probes...\n");
        hwprobe_run();
    }
#endif

    char gdi[512];
    int gdi_found = find_gdi(gdi, sizeof(gdi));
    if (gdi_found <= 0) { /* -1: refused, find_gdi said why */
        if (!gdi_found) {
            shout(31, "No .gdi found in %s\n", DATA_DIR);
            shout(0, "Copy your Sonic Adventure disc there:\nthe .gdi file and its track files.\n");
            hwlog_printf("error: no .gdi in %s\n", DATA_DIR);
        }
        aptUnhook(&g_apt_cookie); /* every return after aptHook unhooks (apt_cb) */
        hwlog_close();
        wait_exit();
        gfxExit();
        return 0;
    }
    /* The first start: no start-up image (postpal-main-ram.bin) on the card. It is prepared from the disc by the
     * game's own start-up code (core coldboot.h), checked against its expected hash, written to the card, and the
     * start goes on from it as from a file that was there; when the card cannot take it, from memory (and the next
     * start prepares it again). Only when the file certainly is not there: one that is there but cannot be read
     * goes to dc_boot, which says so. With the file there nothing of this runs. */
    int from_memory = 0;
    if (cold_image_absent(DATA_DIR)) {
        u64 t0 = svcGetSystemTick();
        shout(33, "Preparing the game from your disc.\nOnce it is saved on the SD card, later\nstarts skip this.\n");
        hwlog_printf("prepare: no %s/postpal-main-ram.bin: preparing the game from the disc%s\n", DATA_DIR,
                     g_cfg.disc_check ? "" : " (disc_check=0: a modified disc cannot be prepared, docs/MODS.md)");
        u32 fnv = 0;
        g_dc_last[0] = 0;
        g_cold_saving = prepare_saving;
        int st = cold_make_file(DATA_DIR, gdi, prepare_progress, NULL, &fnv);
        g_cold_saving = NULL;
        if (st == COLD_ENDED) { /* closed from the HOME Menu: no message, the next start prepares again */
            hwlog_printf("prepare: ended early: the app was closed\n");
            aptUnhook(&g_apt_cookie);
            hwlog_close();
            gfxExit();
            return 0;
        }
        printf("\n");
        hwlog_printf("prepare: %s in %.0f ms, fnv %08X, expected %08X\n",
                     st == COLD_WRITTEN ? "written" : st == COLD_IN_MEMORY ? "not written (kept in memory)" : "FAILED",
                     (svcGetSystemTick() - t0) / TICKS_PER_MS, (unsigned)fnv, (unsigned)GAMEID_COLD_FNV);
        if (st == COLD_FAILED || st == COLD_MISMATCH || st == COLD_NO_MEMORY) {
            char why[sizeof g_dc_last]; /* the reason as of now: the look at the copy logs lines of its own */
            memcpy(why, g_dc_last, sizeof why);
            const int copy = st == COLD_FAILED ? gameid_copy(gdi) : GAMEID_COPY_UNKNOWN;
            if (copy != GAMEID_COPY_UNKNOWN) {
                disc_copy_page(copy);
                if (copy == GAMEID_COPY_DAMAGED && g_cfg.disc_check)
                    shout(0, "A modified disc cannot be prepared:\nstart once with the unmodified disc.\n");
                hwlog_printf("error: the game could not be prepared from the disc\n");
            } else if (st == COLD_FAILED) {
                shout(31, "The game could not be prepared from\nthis disc - %s\n", see_log());
                /* the disc layer's or the boot file's own reason (a missing track, a bad .gdi line), as dc_boot's
                 * failure shows it */
                if (why[0]) shout(0, "%s%s", why, why[strlen(why) - 1] == '\n' ? "" : "\n");
                shout(0, "It needs the European Sonic Adventure,\ncopied whole (the .gdi and its tracks).\n");
                hwlog_printf("error: the game could not be prepared from the disc\n");
            } else if (st == COLD_NO_MEMORY) {
                shout(31, "Not enough memory to prepare the game\n- %s\n", see_log());
                hwlog_printf("error: not enough memory to prepare the game\n");
            } else { /* the disc's boot files passed: not blamed; the prepare: lines say which MiB differs */
                shout(31, "The game could not be prepared on\nthis console - %s\n", see_log());
                shout(0, "The disc's boot files passed their\nchecks.\n");
                /* a question: another file of the disc may be changed (a mod) or damaged, or this console computed
                 * something differently; nothing here can tell which (disc_check=0 says its own sentence below) */
                if (g_cfg.disc_check) shout(0, "Is your disc modified? Then start once\nwith the unmodified disc.\n");
                hwlog_printf("error: the disc's boot files passed their checks, but the image prepared here is not the "
                             "expected one\n");
            }
            if (!g_cfg.disc_check && st != COLD_NO_MEMORY) {
                shout(0, "A modified disc cannot be prepared:\nstart once with the unmodified disc, or\ncopy the image file to the card.\n");
                hwlog_printf("prepare: disc_check=0: a modified disc cannot be prepared; start once with the "
                             "unmodified disc, or copy postpal-main-ram.bin to the card (docs/MODS.md)\n");
            }
            aptUnhook(&g_apt_cookie);
            hwlog_close();
            wait_exit();
            gfxExit();
            return 0;
        }
        if (st == COLD_IN_MEMORY) {
            from_memory = 1;
            shout(0, "Ready. It could not be saved on the SD\ncard, so the next start prepares it\nagain.\n");
        } else shout(0, "Ready. The next start skips this.\n");
    }
    say(0, "Disc: %s\nLoading the RAM snapshot and disc...\n", gdi);
    {
        u64 t0 = svcGetSystemTick();
        g_dc_last[0] = 0;
        gameid_set_check(g_cfg.disc_check); /* config disc_check=0|1|2 (docs/MODS.md) */
        gameid_set_hint("disc_check"); /* the refusals' hint names disc_check=0 */
        if (g_cfg.start_copy) { /* the image from its packed copy, or one made now (core snapcopy.h) */
            g_snapcopy_stat = start_image_stat;
            g_snapcopy_room = start_copy_room;
            g_snapcopy_path = DATA_DIR "/postpal-main-ram.packed";
        }
        g_boot_step = boot_step_ends;
        g_boot_t = svcGetSystemTick();
        int ok = from_memory ? dc_boot_ram(gdi) : dc_boot(DATA_DIR, gdi);
        hwlog_printf("boot: dc_boot %s in %.0f ms\n", ok ? "ok" : "FAILED", (svcGetSystemTick() - t0) / TICKS_PER_MS);
        g_boot_step = NULL;
        hwlog_printf("boot: ms a step: %s\n", g_boot_line);
        if (!ok) {
            if (gameid_copy_cut()) disc_copy_page(GAMEID_COPY_CUT);
            else {
                shout(31, "Boot failed - %s\n", see_log());
                /* the core's last word on it (shown even with console=0) */
                if (g_dc_last[0]) shout(0, "%s%s", g_dc_last, g_dc_last[strlen(g_dc_last) - 1] == '\n' ? "" : "\n");
            }
            hwlog_printf("error: dc_boot failed\n");
            aptUnhook(&g_apt_cookie);
            hwlog_close();
            wait_exit();
            gfxExit();
            return 0;
        }
    }
    mem_stage("dc_boot");
#if MOVIE_NATIVE_ON && HWTEST
    if (g_cfg.movie_bench) { /* the native movie bench, then the run ends (no emulation) */
        movie_bench();
        shout(32, "Movie bench done: the results are in the log.\n");
        hwlog_printf("exit: reason movie_bench\n");
        hwlog_printf("exit: done\n"); /* the Azahar driver (tools/azahar/azfx.ps1) ends the run at this line */
        hwlog_flush_all();
        aptUnhook(&g_apt_cookie);
        hwlog_close();
        wait_exit();
        gfxExit();
        return 0;
    }
#endif
    /* the function tier as recomp_init left it (recomp_func_active: 0 with config functier=0, or an image without the tier) */
    hwlog_printf("sys: function tier config %d active %u of %u functions\n", g_cfg.functier, (unsigned)recomp_func_active(),
                 (unsigned)g_recomp_func_count);
    if (!pvr_c3d_init()) {
        shout(31, "citro3d init failed - %s\n", see_log());
        hwlog_printf("error: pvr_c3d_init failed\n");
        aptUnhook(&g_apt_cookie);
        hwlog_close();
        wait_exit();
        gfxExit();
        return 0;
    }
    mem_stage("pvr_c3d");
#if HWTEST
    { /* the chip's registers before the first picture; @4018B4, how many finished vertices it keeps, is what the console's
       * start left: nobody here writes it (docs/CONSOLE_TESTING.md, "The first pictures drawn by index") */
        static char regs[720];
        pvr_c3d_gpu_regs(regs, sizeof regs);
        hwlog_printf("c3d: at the start: %s", regs);
    }
#endif
    Result rc_audio = audio_init();
    int audio = audio_ok();
    hwlog_printf("audio: ndspInit rc %08lX %s\n", (unsigned long)rc_audio, audio ? "ok" : "off");
    { /* config ndsp_core (audio.c): where libctru's sound thread was made */
        int req, made, seen;
        audio_ndsp_core(&req, &made, &seen);
        hwlog_printf("sys: ndsp thread core req %d %s\n", req,
                     !req ? "(libctru's default core)" : made > 0 ? "made there"
                     : made < 0 ? "refused: the default core" : "not made");
    }
    say(0, "Audio: %s\n", !audio ? "off (no DSP firmware?)"
                           : fast_audio_clock_real() ? "ndsp ready, real-time sound clock"
                           : g_cfg.audio_gate ? "ndsp ready (plays at >= 50% speed)" : "ndsp ready (plays at any speed)");
    if (audio) {
        /* audio.c / audio_ctl.c: each field's samples (882 at 50 fields/s,
         * 735.7 at 59.94) go into a queue held at the target depth by the
         * playback rate (slower by up to stretch while the game runs slow);
         * an aud: line per second below */
        float at, am, as, au;
        audio_config(&at, &am, &as, &au);
        hwlog_printf("audio: queue target %.0f ms (up to %.0f after repeated underruns), rate control -%.1f%%/+%.1f%%\n",
                     (double)at, (double)am, (double)as * 100.0, (double)au * 100.0);
    }
    mem_stage("audio");
    if (HWTEST && g_cfg.probes) hw_probes_sd();

#if defined(SA_STATELOG) || defined(SA_AUTOSTART)
    aica_set_rtc_base(2400000000u); /* same as SA_RTC_BASE=2400000000 on the host */
#endif
#ifdef SA_STATELOG
    g_state_extra = 1; /* TA and mixer hashes for the state lines (dc_line_hash) */
#endif
    /* A recording (config record=1, always in the test builds; hw.h): the RTC
     * base plus every controller change make a play session replayable on the
     * host (SA_REPLAY=log.txt), since emulation is deterministic. Without it
     * the log has neither. A perf: line follows every second either way. */
    /* Replay: if replay.txt (a log.txt from an earlier session) is on the SD
     * card, its RTC base and inputs drive the game instead of the controller,
     * which turns a recorded play session into a repeatable benchmark. */
    replay_load();
    int replaying = g_rep_n > 0;
    if (g_cfg.record) hwlog_printf("rtc: base %lu\n", (unsigned long)aica_get_rtc_base());
    {   /* Video mode: config video= (60 default). A replay runs in its session's
         * mode (the core logs "video: mode N" at the first frame); a log from
         * before video modes has none and runs in 50, the game's own choice in
         * those sessions (recorded with 60 fields per emulated second in every
         * mode, so they no longer replay exactly anyway). */
        int video = replaying ? (g_rep_video ? g_rep_video : 50) : g_cfg.video;
        if (!dc_set_video_mode(video)) { /* a replay with another value */
            video = g_cfg.video;
            dc_set_video_mode(video);
        }
        g_video_hz = video; /* 50: the lag step stays off (below) and fps60 too (fps60_init) */
        hwlog_printf("sys: video mode %d config %d replay %s\n", video, g_cfg.video,
                     !replaying ? "-" : g_rep_video ? "recorded" : "none-recorded(old log: 50)");
        say(0, "Video: %s\n", video == 60 ? "60 Hz (the game's NTSC mode)" : "50 Hz (the game's PAL mode)");
        /* Sound Output of the game's own Options (config sound_output, core dc_hw.h): as the player left it; a replay
         * starts as its session did (its "sound: output" line, this one; a log from before it: stereo) */
        const int mono = replaying ? g_rl.have_sound && g_rl.sound : g_cfg.sound_output;
        dc_set_sound_output(mono);
        hwlog_printf("sound: output %s\n", mono ? "mono" : "stereo");
        if (replaying) hwlog_printf("sys: sound output %d config %d replay %s\n", mono, g_cfg.sound_output,
                                    g_rl.have_sound ? "recorded" : "none-recorded(0)");
        /* The controller bus's list (config busword, core dc_hw.h g_busword): on, but a replay reads it as its session did
         * (its "maple: busword on|off" line; a log from before the rule: off), unless a file names the key. The first line
         * is the log's own state, for its replay */
        const int bus_rec = g_rl.have_busword ? g_rl.busword : -1;
        g_busword = replog_trifar_state(g_cfg.busword, replaying, bus_rec, 1);
        hwlog_printf("maple: busword %s\n", g_busword ? "on" : "off");
        hwlog_printf("sys: busword %d config %d replay %s%s\n", g_busword, g_cfg.busword,
                     !replaying ? "-" : bus_rec < 0 ? "none-recorded(0)" : bus_rec ? "recorded(1)" : "recorded(0)",
                     replaying && g_busword != (bus_rec > 0)
                         ? ": not as recorded: checkpoints after the first use of the memory card may differ" : "");
        /* The 60 fps option (config fps60=, core fps60.h): a replay runs in its session's mode (its
         * "fps60: mode" line; a log from before the option: 0) and feeds back mode 2's logged wishes. */
        int f60 = replaying ? (g_rl.have_fps60 ? g_rl.fps60_mode : 0) : g_cfg.fps60;
        g_fps60_replay = replaying;
        fps60_policy_init(&g_fps60_pol);
        fps60_set_log(fps60_log_line);
        int f60e = fps60_init(f60, video, replaying ? g_rl.fps60_from : 0);
        hwlog_printf("sys: fps60 mode %d config %d replay %s effective %d\n", f60, g_cfg.fps60,
                     !replaying ? "-" : g_rl.have_fps60 ? "recorded" : "none-recorded(0)", f60e);
        if (f60e) say(0, "60 fps: %s\n", f60e == FPS60_ON ? "on (gameplay draws every step)" : "adaptive (60, or 30 when behind)");
        else if (f60) say(33, "60 fps: off (%s)\n", video != 60 ? "needs video=60" : "not this game version");
    }
    {   /* the fast runtime (core fast.h, docs/design/fast-runtime.md): fast mode from the first field. Its wall-time watchdog
         * only logs a field that runs longer than 500 ms (it never changes guest state). */
        g_fast_clock_ms = fast_wall_ms;
        g_fast_watchdog_ms = 500;
        /* the proven waits (config proven_waits, core fast.h): a replay runs in its session's state (its "fast: proven
         * waits on|off" line; a log from before the rule: off), as for the video mode. fast_init logs the state in force */
        g_fast_proven = replaying ? (g_rl.have_proven ? g_rl.proven : 0) : g_cfg.proven_waits;
        hwlog_printf("sys: proven waits %d config %d replay %s\n", g_fast_proven, g_cfg.proven_waits,
                     !replaying ? "-" : g_rl.have_proven ? "recorded" : "none-recorded(0)");
        const u64 tl = svcGetSystemTick();
        if (fast_init()) {
            const u64 tm = svcGetSystemTick();
            fast_start();
            hwlog_printf("boot: ms a step: links and their self-check %.1f; links again %.1f\n", (tm - tl) / TICKS_PER_MS,
                         (svcGetSystemTick() - tm) / TICKS_PER_MS);
            hwlog_printf("sys: fast runtime on (engine abi %d)\n", FAST_ENGINE_ABI);
            if (pvr_c3d_early_mode() >= 2) { /* config present_early: a held picture is drawn from the game's step wait on */
                g_fast_step_hook = pvr_c3d_step_wait;
                fast_epoints_on();
            }
        } else
            hwlog_printf("sys: fast runtime refused: the exact engine runs\n");
        /* the sphere query's far triangles (config trifar, core natives/trifar_guest.h): on, but a replay runs in its
         * session's state, as above, unless a file names the key (to compare the two states on one recording): then the
         * checkpoints leave the CPU's hash out, which has the instruction count in it (replay_check). The first line is
         * the log's own state, for its replay */
        const int tri_rec = g_rl.have_trifar ? g_rl.trifar : -1;
        g_trifar_on = replog_trifar_state(g_cfg.trifar, replaying, tri_rec, 1);
        const int tri = g_fast && g_recomp_enabled && g_trifar_on;
        g_rep_without = replog_trifar_no_cpu(tri, replaying, tri_rec);
        hwlog_printf("fast: trifar %s\n", tri ? "on" : "off");
        hwlog_printf("sys: trifar %d config %d replay %s%s\n", tri, g_cfg.trifar,
                     !replaying ? "-" : tri_rec < 0 ? "none-recorded(0)" : tri_rec ? "recorded(1)" : "recorded(0)",
                     g_rep_without ? ": not as recorded: the checkpoints compare main and sound RAM, not the CPU's hash" : "");
        /* the placed objects that are too far away (config objfar, core natives/objfar.h): the same */
        const int far_rec = g_rl.have_objfar ? g_rl.objfar : -1;
        g_objfar_on = replog_trifar_state(g_cfg.objfar, replaying, far_rec, 1);
        const int far = g_fast && g_native_enabled && g_objfar_on, far_other = replog_trifar_no_cpu(far, replaying, far_rec);
        if (far_other && !g_rep_without) g_rep_without = 1;
        hwlog_printf("fast: objfar %s\n", far ? "on" : "off");
        hwlog_printf("sys: objfar %d config %d replay %s%s\n", far, g_cfg.objfar,
                     !replaying ? "-" : far_rec < 0 ? "none-recorded(0)" : far_rec ? "recorded(1)" : "recorded(0)",
                     far_other ? ": not as recorded: the checkpoints compare main and sound RAM, not the CPU's hash" : "");
        /* a model outside the picture left at once (config unseen, core natives/unseen.h): the same, but in the other state
         * the draw's own words in main RAM are not the recording's either: sound RAM alone is compared then */
        const int un_rec = g_rl.have_unseen ? g_rl.unseen : -1;
        g_unseen_on = replog_trifar_state(g_cfg.unseen, replaying, un_rec, 1) && (g_cfg.offscreen & NJO_MODELS) == NJO_MODELS;
        const int un = g_fast && g_recomp_enabled && g_unseen_on;
        const int un_other = replog_trifar_no_cpu(un, replaying, un_rec);
        if (un_other) g_rep_without = 2;
        hwlog_printf("fast: unseen %s\n", un ? "on" : "off");
        hwlog_printf("sys: unseen %d config %d replay %s%s\n", un, g_cfg.unseen,
                     !replaying ? "-" : un_rec < 0 ? "none-recorded(0)" : un_rec ? "recorded(1)" : "recorded(0)",
                     un_other ? ": not as recorded: the checkpoints compare sound RAM alone" : "");
        /* the drawing work of a step that is not drawn (config hidden_draw, core natives/hidden.h): the same */
        const int hid_rec = g_rl.have_hidden ? g_rl.hidden : -1;
        g_hidden_on = replog_trifar_state(g_cfg.hidden_draw, replaying, hid_rec, 1) && g_hid_nmain; /* 0: no table */
        const int hid = g_fast && g_recomp_enabled && g_hidden_on, hid_other = replog_trifar_no_cpu(hid, replaying, hid_rec);
        if (hid_other) g_rep_without = 2;
        hwlog_printf("fast: hidden %s\n", hid ? "on" : "off");
        hwlog_printf("sys: hidden_draw %d config %d replay %s%s%s\n", hid, g_cfg.hidden_draw,
                     !replaying ? "-" : hid_rec < 0 ? "none-recorded(0)" : hid_rec ? "recorded(1)" : "recorded(0)",
                     g_hid_nmain ? "" : ": this build has no table (source/recomp/hidden_table.inc)",
                     hid_other ? ": not as recorded: the checkpoints compare sound RAM alone" : "");
        /* Tails drawn once (config tails_once, core natives/tailsonce.h): the same */
        const int to_rec = g_rl.have_tails_once ? g_rl.tails_once : -1;
        g_tails_once = replog_trifar_state(g_cfg.tails_once, replaying, to_rec, 1);
        const int to = g_fast && g_recomp_enabled && g_tails_once, to_other = replog_trifar_no_cpu(to, replaying, to_rec);
        if (to_other) g_rep_without = 2;
        hwlog_printf("fast: tails once %s\n", to ? "on" : "off");
        hwlog_printf("sys: tails_once %d config %d replay %s%s\n", to, g_cfg.tails_once,
                     !replaying ? "-" : to_rec < 0 ? "none-recorded(0)" : to_rec ? "recorded(1)" : "recorded(0)",
                     to_other ? ": not as recorded: the checkpoints compare sound RAM alone" : "");
        /* a sheet of water as one thing (config water, core natives/water.h): the same, a number for its parts */
        const int wat_rec = g_rl.have_water ? g_rl.water : -1;
        g_water = replog_water_state(g_cfg.water, replaying, wat_rec, WA_ALL);
        if (!WATER_BUILT || !g_fast || !g_recomp_enabled) g_water = 0;
        const int wat_other = replaying && g_water != (wat_rec > 0 ? wat_rec : 0);
        if (wat_other) g_rep_without = 2;
        hwlog_printf("fast: water %d\n", g_water);
        hwlog_printf("sys: water %d config %d replay %d%s (a sheet of water as one thing: 1 flight, 2 height over a model, 4 new heights"
                     " for kept records, 8 near list, six ways, heights in the lists, 16 a record's height when it is asked for; built %d)\n", g_water, g_cfg.water, wat_rec,
                     wat_other ? ": not as recorded: the checkpoints compare sound RAM alone" : "", WATER_BUILT ? WA_ALL : 0);
    }
    {   /* "Keep game speed", the lag step (config keep_speed=, core/fast/lagstep.h): a replay runs in its session's
         * mode (its "lag: mode" line, wherever it is; none: 0) and feeds back modes 2 to 4's logged wishes. The play
         * app arms the step in its rule (keep_speed_rule: clock, behind or selective; "always" has no policy to turn off,
         * so the play app takes clock for it) only while the setting is on: at the start with keep_speed=1, else at the
         * first field after the player turns the row On (lag_arm_late). Off, nothing is armed and the engine runs as
         * without it. Once armed, the row turns the policy on and off live (lagstep_clock_enable, every field), and off it
         * wishes nothing. A replay arms from its start: armed without a wish, the game runs as unarmed (the step
         * writes nothing and its counts start at 0), so a recording armed late replays. The hardware test and the
         * benchmark builds arm it only with keep_speed=1, in keep_speed_rule's mode. */
        /* In the 50 Hz mode the step is never armed in live play: the game runs its own make-up steps there (two in
         * every five pictures in action, 2-2-3-2-3), and the step is checked in the 60 Hz cadence only
         * (tools/gates.sh lag-replay) */
        g_lag_rule = g_cfg.keep_speed_rule >= LAG_SELECTIVE ? g_cfg.keep_speed_rule : LAG_CLOCK;
        int lm = replaying ? (g_rl.have_lag ? g_rl.lag_mode : 0)
                 : !g_cfg.keep_speed || g_video_hz != 60 ? 0
                 : SETTINGS_ON ? g_lag_rule : g_cfg.keep_speed_rule;
        g_lag_replay = replaying;
        g_lag_late = SETTINGS_ON && !replaying && !lm && g_video_hz == 60; /* may still be armed by the row */
        if (!replaying && g_video_hz != 60 && g_cfg.keep_speed) hwlog_printf("sys: lag step off: needs video=60\n");
        lagstep_set_log(lag_log_line);
        int le = lm ? lagstep_init(lm) : 0;
        lagstep_policy_init(&g_lag_pol, le);
        lagstep_policy_enable(&g_lag_pol, SETTINGS_ON ? g_cfg.keep_speed : 1);
        lagstep_clock_init(&g_lag_clk);
        lagstep_clock_enable(&g_lag_clk, SETTINGS_ON ? g_cfg.keep_speed : 1);
        hwlog_printf("sys: lag step mode %d keep_speed %d rule %d replay %s effective %d\n", lm, g_cfg.keep_speed,
                     g_cfg.keep_speed_rule, !replaying ? "-" : g_rl.have_lag ? "recorded" : "none-recorded(0)", le);
        if (le && (!SETTINGS_ON || replaying))
            say(0, "Keep game speed: %s\n", le == LAG_ALWAYS ? "every gameplay picture (test)"
                                            : le == LAG_SELECTIVE ? "selective (test)"
                                            : le == LAG_BEHIND    ? "behind (test)" : "on");
    }
    {   /* VMU (saves): sdmc:/3ds/sarecomp/vmu_a1.bin, or what a replay names, or none (a benchmark build, config
         * card=0); logged as "vmu:". The kind of run is decided here. */
#if defined(SA_AUTOSTART) || defined(SA_STATELOG)
        const int bench = 1; /* no card without a replay: the path of earlier benchmark runs */
#else
        const int bench = 0;
#endif
        const int mode = replaying ? VMU_SD_REPLAY : bench ? VMU_SD_BENCH : !g_cfg.card ? VMU_SD_NOCARD : VMU_SD_PLAY;
        if (mode == VMU_SD_NOCARD) shout(33, "No memory card (card=0): no saves.\n"); /* also with console=0 */
        VmuSdBoot vb = {mode, HWTEST, g_rep_vmu_line, g_rep_vmu_kind, g_rep_vmu_hash, g_cfg.record};
        if (vmu_sd_boot(&vb)) { /* the card file cannot be used: the player decides before playing */
            shout(31, "\nMemory card: %s\n", vmu_sd_reason());
            shout(31, "NOTHING WILL BE SAVED this session.\nThe card files are left as they are.\n");
            shout(0, "Press A to play without saving.\n");
            hwlog_flush();
            while (aptMainLoop()) {
                hidScanInput();
                if (hidKeysDown() & KEY_A) break;
                gfxFlushBuffers();
                gspWaitForVBlank();
            }
            hwlog_printf("ui: playing without saving\n");
        }
    }
    if (HWTEST) {
        g_stop_at = g_cfg.stop_at ? g_cfg.stop_at : g_rl.nhash ? g_rl.hash[g_rl.nhash - 1].frame : replaying ? g_rep_last + 600 : 0;
        if (!replaying) say(33, "No replay.txt: normal play, not a benchmark.\n");
    }
    if (replaying) aptSetSleepAllowed(false); /* closing the lid must not pause a replay */

    g_prof_clock = prof_ticks;
    int aica_core = -1;
    Thread aica_th = start_sound(&aica_core);
    Thread movie_th = start_movie_worker(aica_core);
    int disc_core = -1;
    Thread disc_th = start_disc(aica_core, &disc_core); /* after the SD probes: they measure the synchronous path */
#if !LOG_ALWAYS
    /* the counters feed only the log's pmu: lines (frames.csv is the hardware test's): off with the log, g_pmu 0 */
    if (g_cfg.log)
#endif
    hw_pmu_init(aica_core);
    int whp_core = whp_start(); /* the where: sampler (whereprof.c) */
#if HWTEST
    hw_swait_init(); /* the swait: lines (hwsys.c) */
#endif
#ifdef SA_STAMPS
    stamp_start();          /* the logic/draw stamps of the fast runtime (core where.h) */
#endif
    hw_watchdog_start();
    g_gd_big = g_cfg.gd_big;
    if (g_cfg.gd_keep) {    /* the files every level load reads again (core hle.h); the renderer takes the memory back when it is short */
        const u32 bytes = 2u << 20, room = linearSpaceFree();
        void *m = room >= bytes + (8u << 20) ? linearAlloc(bytes) : NULL;
        const int on = m && gd_keep_open(m, bytes);
        if (m && !on) linearFree(m);
        hwlog_printf("sys: gd_big %d gd_keep %d (%luK of linear memory for disc files read again, %luK free before)\n", g_gd_big, on,
                     (unsigned long)(on ? bytes >> 10 : 0), (unsigned long)(room >> 10));
    } else hwlog_printf("sys: gd_big %d gd_keep 0\n", g_gd_big);
    {
        extern u8 *g_ram, *g_vram, *g_aram;
        hwlog_printf("sys: ptr g_ram %08lX g_vram %08lX g_aram %08lX heap %08lX-%08lX linear %08lX-%08lX\n",
                     (unsigned long)g_ram, (unsigned long)g_vram, (unsigned long)g_aram, (unsigned long)__ctru_heap,
                     (unsigned long)(__ctru_heap + __ctru_heap_size), (unsigned long)__ctru_linear_heap,
                     (unsigned long)(__ctru_linear_heap + __ctru_linear_heap_size));
    }
    /* Benchmark conditions (hwtest): no frame limiter while replaying and
     * AICA mixing always on, so the worker load is the same everywhere. */
#ifdef SA_AUTOSTART
    int limiter = g_cfg.limiter >= 0 ? g_cfg.limiter : 0;
#else
    int limiter = g_cfg.limiter >= 0 ? g_cfg.limiter : (HWTEST ? !replaying : 1);
#endif
    /* The black start without waiting (core/game/start_rush.h): not in a replay nor in a recording (the test builds
     * always record), which keep their pace. */
    int rush_over = g_cfg.start_wait || replaying || g_cfg.record;
    u32 rush_fields = 0, rush_in_second = 0; /* the fields that did not wait; as many at the last fps update */
    int film_seen = 0;
    int mix_mode = g_cfg.mix >= 0 ? g_cfg.mix : (HWTEST ? 1 : -1);
    hwlog_printf("sys: run replay %d stop_at %lu limiter %d mix %d sound_core %d sleep %s\n", replaying,
                 (unsigned long)g_stop_at, limiter, mix_mode, aica_core, replaying ? "blocked" : "allowed");
    mem_stage("run");
    {   /* where the application memory went (Old 3DS 80 MB mode is tight) */
        u32 image = (hw_image_size() + 0xFFFu) & ~0xFFFu, lin = __ctru_linear_heap_size;
        u32 gfx = lin - g_linear_ballast - lin_after_gfx, linfree = linearSpaceFree();
        u32 known = gfx + g_c3d_vbo_bytes + g_c3d_cmdbuf_bytes + g_c3d_fbtex_bytes + g_linear_ballast;
        u32 used = lin - linfree;
        /* vbo is the two index buffers, and the TA's vertex arrays come out
         * of the same free linear memory as the textures once the game draws
         * (none yet; mem: vertlin has the real figure). Estimate: two capture
         * contexts plus two spares for busy arrays at 16384 triangles x 84
         * bytes (replay peak 15,540 triangles). */
        u32 taverts_est = 4u * 16384u * 84u;
        hwlog_printf("sys: budget app %luK image %luK remaining %luK heap %luK used %luK free %luK | linear %luK = gfx %luK"
                     " vbo %luK cmdbuf %luK fbtex %luK other %luK ballast %luK free %luK | path %s taverts_est %luK"
                     " free_for_textures %luK\n",
                     (unsigned long)(osGetMemRegionSize(MEMREGION_APPLICATION) >> 10), (unsigned long)(image >> 10),
                     (unsigned long)(g_mem_remaining >> 10), (unsigned long)(__ctru_heap_size >> 10),
                     (unsigned long)(hw_heap_used() >> 10), (unsigned long)(hw_heap_free() >> 10), (unsigned long)(lin >> 10),
                     (unsigned long)(gfx >> 10), (unsigned long)(g_c3d_vbo_bytes >> 10), (unsigned long)(g_c3d_cmdbuf_bytes >> 10),
                     (unsigned long)(g_c3d_fbtex_bytes >> 10), (unsigned long)((used > known ? used - known : 0) >> 10),
                     (unsigned long)(g_linear_ballast >> 10), (unsigned long)(linfree >> 10), "gpu",
                     (unsigned long)(taverts_est >> 10),
                     (unsigned long)((linfree > taverts_est ? linfree - taverts_est : 0) >> 10));
    }
#if HWTEST
    if (g_cfg.keymix) keymix_begin();
#endif
    hwlog_boot_commit(1);
    hwlog_async_start(); /* after the workers (core 1 has its CPU-time share): the log writer thread (hwlog.c) */
#if !LOG_ALWAYS
    if (g_cfg.log) /* the limit is asked only for this line */
#endif
    {   /* where every thread of ours runs: a core number is the one the thread reported, -1 none; Azahar's ids are not real */
        u32 lim = 0;
        APT_GetAppCpuTimeLimit(&lim);
        int mvc = g_mv_core;
        hwlog_printf("sys: thread cores: main %ld sound %d disc %d log %d where %d movie %d | config sound_core %d disc_core %d"
                     " log_core %d whp_core %d bg_core %d movie_core %d | core-1 limit %lu%% (core1_limit %d)\n", (long)svcGetProcessorID(),
                     aica_core, disc_core, hwlog_writer_core(), whp_core, mvc, g_cfg.sound_core, g_cfg.disc_core, g_cfg.log_core,
                     g_cfg.whp_core, g_cfg.bg_core, g_cfg.movie_core, (unsigned long)lim, g_cfg.core1_limit);
        int req, made, seen;
        audio_ndsp_core(&req, &made, &seen);
        hwlog_printf("sys: ndsp thread core %d (reported at its first DSP frame; -1: none yet) asked %d made %d"
                     " config ndsp_core %d\n", seen, req, made, g_cfg.ndsp_core);
    }
    /* the bottom-screen console is 40 columns wide: one line each */
    say(32, PLAYWARP ? "Running. Hold START+SELECT 2 s to quit.\n" : "Game code running. START+SELECT quits.\n");
    if (RUNDIRS) say(0, "Logs: sdmc:%s\n", hwlog_dir());
    else if (!g_cfg.log)
        say(0, "Log: off. To turn it on: the menu\n  (hold SELECT), Settings, Log; or\n  log=1 in %s\n", log_switch_file());
    else say(0, "Log: on (log.txt on your SD card)%s\n", g_cfg.record ? "\n  with your inputs (record=1)" : "");
    if (HWTEST) {
        if (replaying) say(0, "Replay ends at frame %lu, then DONE.\n", (unsigned long)g_stop_at);
        say(0, "SELECT+R (or L+R in a replay): mark + shot\n");
    }
    if (RUNDIRS) g_console_log = 0; /* the loop logs to the SD card only */
    bottom_handover();

    DcInput rep_cur, last_in;
    memset(&rep_cur, 0, sizeof(rep_cur));
    memset(&last_in, 0xFF, sizeof(last_in));
    float speed = 0.0f;
    const char *end_reason = "apt-exit";
    int done = 0;
    int guard_off = -1; /* the guard gap's first changed byte (hw_guard_check), -1 intact */
    skip_start(replaying); /* the scene skip: live in the play app's own sessions, else the replay's watch */
#if PLAYWARP
    /* The play app's Menu (hw.h PLAYWARP): warps use the game's own character (playwarp.c). */
    u64 quit_t0 = 0;
    int q_exit = 0; /* the app was closed during the first-start question */
    int ui_up = 0, q_shown = 0, n3d_shown = 0; /* the update check's slot: the Menu can draw; either page was shown */
    if (g_con_mode == CON_HUD && bottom_ui_init()) {
        ui_up = 1;
        warpmenu_init();
        /* the tails setting (Settings "Tails follows Sonic", config tails_follows) and the boss rings setting (Settings
         * "Reset rings at bosses", config boss_rings): a replay keeps the game's behaviour in the machine (-1: the
         * recording's poke: lines make its writes) */
        data_session_start(replaying ? -1 : g_cfg.tails_follows, replaying ? -1 : g_cfg.boss_rings);
        /* a warp as another character ends a story movie of its opening (warp.h warp_set_movie_end): only where the
         * scene skip is live (the play app's own sessions), as the PC runner only with its skip; a replay takes the
         * recording's input and its skip records, and the benchmark build has no live skip to take the press */
        if (g_skip_live) warp_set_movie_end(1);
        if (replaying) hwlog_printf("sys: warp menu closed for this replay (a warp or Lives would make it diverge)\n");
        else hwlog_printf("sys: warp menu on (hold SELECT or press ZL+ZR)\n");
        /* The first-start question, before the first field (warpmenu.h). Its time is before the frame timing starts;
         * a HOME visit inside it is left out of the first field too (g_apt_excl is cleared where the timing starts). */
        int qa = warpmenu_question((u32)dc_stats()->frames);
        q_shown = qa >= 0;
        q_exit = qa == WM_APT_EXIT;
        /* stereo 3D: "3D is switched off" when the guard stopped it at this start (a 3D picture never finished) */
        if (!q_exit) {
            int na = warpmenu_s3d_notice((u32)dc_stats()->frames);
            n3d_shown = na >= 0;
            q_exit = na == WM_APT_EXIT;
        }
    } else hwlog_printf("sys: warp menu off (no bottom-screen UI)\n");
#if SETTINGS_ON
    /* The update check's slot, on every start whatever the bottom screen: its result if the worker has one (no wait),
     * the page "A new version is out" when update.h's rule says so (one page before play at most); a replay gets no
     * page after this, for its times */
    if (replaying) g_cfg.update_late = 0;
    if (update_slot(ui_up && !q_exit && bottom_ui_system_font(), q_shown, n3d_shown, (u32)dc_stats()->frames) == WM_APT_EXIT)
        q_exit = 1;
#else
    (void)ui_up;
    (void)q_shown;
    (void)n3d_shown;
#endif
#else
    /* The hardware test's test key tails_follows=0 (the console's A/B of "Tails follows Sonic"): the warp machine runs
     * with that setting alone and writes the game's "no follower now" word at every level start while Sonic plays
     * (warp.h warp_set_tails; each write a logged poke: line). A replay then diverges from its checkpoints from the
     * first such write, by design (the hash covers the word); its arrivals and pokes are still checked. */
    const int tails_machine = !g_cfg.tails_follows;
    if (tails_machine) {
        data_tails_start(0);
        say(33, "Tails follows Sonic: off (test key)\n");
    }
#endif
    /* every pad sample since the last field, each press and release held long enough for the game (padsample.c);
     * a replay delivers its logged input untouched */
    int pad_reset = 1;
    if (!replaying) pad_start();

    /* per-second accumulators (deltas of cumulative counters) */
    u64 t_last = osGetTime(), instr_last = 0, emu_last = 0; /* emu_last: DcStats.emu_cycles */
    u32 frames_since = 0;
    u32 renders_since = 0; /* the game's finished pictures (STARTRENDERs) since the last fps update */
    u64 l_sh4 = g_prof_sh4, l_aica = g_prof_aica, l_rnd = g_c3d_render_ticks, l_prs = g_c3d_present_ticks,
        l_flip = g_c3d_flip_ticks, l_wait = g_c3d_wait_ticks, l_tex = g_rt_tex, l_tris = g_rt_tris, l_emu = 0, l_syncw = g_aica_wait_ticks,
        l_qf = g_aica_qfull_ticks, l_qfp = g_aica_qfull_post_ticks, l_log = 0, l_worker = 0, l_insns = 0,
        l_total = 0, l_excl = 0, l_sleep = 0, l_flush_t = svcGetSystemTick();
    u32 l_decodes = g_tex_decodes, l_syncs = g_aica_syncs, l_waits = g_aica_sync_waits, l_naps = g_aica_naps,
        l_kicks = g_aica_kicks, l_qfn = g_aica_qfull, l_drops = g_aica_ring_drops, l_late = aica_stats()->late_irqs,
        l_irqs = aica_stats()->sh4_irqs, l_apt = g_apt_events, l_apt_flush = g_apt_events, l_flushes = g_flushes;
    u64 l_skip = 0;
    u32 l_skipver = 0;
    RecompStats l_rs = g_recomp_stats; /* the front cache per second (perf: lk l2 fl cw cwd) */
    RecompFuncStats l_fs = g_func_stats; /* the function tier per second (perf: fnpick fnfail) */
    u32 l_trirun = g_trifar_run, l_trifar = g_trifar_skipped; /* the sphere query's triangles per second (perf: tri trifar) */
    /* the work of steps not drawn per second (perf: hid hidrun hidinv), and Tails' models left out (perf: tails) */
    u32 l_hid = g_hidden_left, l_hidrun = g_hidden_ran, l_hidinv = g_hidden_inv, l_tails = g_to_left;
    u32 l_far = g_objfar_left, l_farask = g_objfar_seen; /* placed objects passed over and asked for in full (perf: objfar objask) */
    WaterStats l_wat = g_water_stats; /* a sheet of water (perf: wat watnew watno) */
    GdStats l_gd;
    gd_stats(&l_gd);
    u64 emu_total = 0, logx_total = 0; /* logx_total: logging inside dc_run_frame */
    u32 ft_min = 0xFFFFFFFFu, ft_max = 0, ft_worst = 0, ft_wpc = 0, sec_n = 0, bat_sec = 0;
    u64 ft_sum = 0;
    u32 linmin = 0xFFFFFFFFu, heapmin = 0xFFFFFFFFu;
    u32 flags_next = 0, shot_req_frame = 0;
    const char *shot_req_suffix = NULL;
    int shot_pending = 0;
    u64 bench_t0 = 0, t_prev = svcGetSystemTick();
    const u64 t_first = t_prev;
    u64 touch_t0 = 0; /* osGetTime() of the touch-down */
    int touch_armed = 0;
    /* The per-second figures start again (after the Menu, whose paused
     * time is no second of play: perf: and frames.csv never count it as slow
     * frames). The same resets as the per-second block's. */
#define SECOND_RESTART()                                                                                         \
    do {                                                                                                         \
        l_sh4 = g_prof_sh4; l_aica = g_prof_aica; l_rnd = g_c3d_render_ticks; l_prs = g_c3d_present_ticks;       \
        l_flip = g_c3d_flip_ticks; l_wait = g_c3d_wait_ticks; l_tex = g_rt_tex; l_tris = g_rt_tris; l_emu = emu_total;                       \
        l_syncw = g_aica_wait_ticks; l_qf = g_aica_qfull_ticks; l_qfp = g_aica_qfull_post_ticks;                  \
        l_log = logx_total; l_worker = __atomic_load_n(&g_aica_worker_ticks, __ATOMIC_RELAXED);                   \
        l_insns = g_recomp_stats.insns; l_total = dc_stats()->instructions; l_excl = g_sum_excl;                  \
        l_sleep = g_sum_sleep; l_decodes = g_tex_decodes; l_syncs = g_aica_syncs; l_waits = g_aica_sync_waits;    \
        l_naps = g_aica_naps; l_kicks = g_aica_kicks; l_qfn = g_aica_qfull; l_drops = g_aica_ring_drops;          \
        l_late = aica_stats()->late_irqs; l_irqs = aica_stats()->sh4_irqs; gd_stats(&l_gd);                       \
        l_skip = g_is_stats.skipped; l_skipver = g_is_stats.verifies;                                            \
        l_rs = g_recomp_stats; l_fs = g_func_stats; l_trirun = g_trifar_run; l_trifar = g_trifar_skipped;         \
        l_hid = g_hidden_left; l_hidrun = g_hidden_ran; l_hidinv = g_hidden_inv; l_tails = g_to_left;             \
        l_far = g_objfar_left; l_farask = g_objfar_seen; l_wat = g_water_stats;                                   \
        ft_min = 0xFFFFFFFFu; ft_max = 0; ft_sum = 0; sec_n = 0;                                                  \
        instr_last = dc_stats()->instructions; emu_last = dc_stats()->emu_cycles;                                 \
        t_last = osGetTime(); frames_since = 0; renders_since = 0;                                                \
    } while (0)
    /* frames.csv: the GPU samples so far (gpu_us is what each field adds); v2: the end of field 0 */
    u64 l_gpu_us = g_c3d_gpu_us_total;
    u32 l_gpu_n = g_c3d_gpu_samples;
    u64 l_end_us = tk_us(t_prev - g_hw_t0);
    if (RUNDIRS && g_cfg.csv) {
        char hdr[256];
        int n = snprintf(hdr, sizeof hdr, "# sarecomp frames v2 build %s tick_hz 1000000 3ds_hz %lu model %s run %04d t0_us %llu\n",
                         g_build_id, (unsigned long)SYSCLOCK_ARM11, g_is_new3ds ? "New3DS" : "Old3DS", hwlog_run_number(),
                         (unsigned long long)l_end_us);
        hwlog_csv(hdr, (u32)n);
#if HWTEST
        if (g_cfg.keymix) { /* the switch mixer's columns, the last */
            static const char k_mix_cols[] = ",mix,extra,jobf,job_us,extra_us\n";
            hwlog_csv(k_csv_cols, sizeof k_csv_cols - 2);
            hwlog_csv(k_mix_cols, sizeof k_mix_cols - 1);
        } else
#endif
        hwlog_csv(k_csv_cols, sizeof k_csv_cols - 1);
    }
#if BENCH_FRAMES
    int bf_on = g_cfg.csv && hwlog_aux_open("bench_frames.csv", g_bf_buf, sizeof g_bf_buf);
    if (bf_on) {
        char hdr[256];
        int n = snprintf(hdr, sizeof hdr, "# sarecomp bench_frames v1 build %s tick_hz %lu cpu_hz %lu model %s replay %d\n"
                         "frame,work,wall,fcyc,flags\n", g_build_id, (unsigned long)SYSCLOCK_ARM11,
                         (unsigned long)DC_CPU_HZ, g_is_new3ds ? "New3DS" : "Old3DS", replaying);
        hwlog_aux(hdr, (u32)n);
    }
    hwlog_printf("sys: bench_frames %s\n", bf_on ? "sdmc:" LOG_DIR "/bench_frames.csv" : g_cfg.csv ? "FAILED" : "off (csv=0)");
#endif
    g_hw_excl = 0;
    /* The frame timing starts here: no HOME visit before the first field is the first field's, wherever it happened
     * (the first start's preparation and its saving, the card prompt, the first-start question). Left in g_apt_excl it
     * would be charged to the first field (its perf: line's excl, the end: line's excl and work). Log only: the first
     * field resets the pad anyway (pad_reset starts at 1). */
    g_apt_excl = 0;

    for (;;) {
#if PLAYWARP
        if (q_exit) { end_reason = "apt-exit"; break; }
#endif
        if (!aptMainLoop()) { end_reason = "apt-exit"; break; }
        if (g_apt_excl) { g_hw_excl += g_apt_excl; g_apt_excl = 0; pad_reset = 1; /* nothing pressed on HOME reaches the game */ }
        g_hw_phase = PH_INPUT;
        hidScanInput();
        u32 held = hidKeysHeld(), down = hidKeysDown();
#if PLAYWARP
        {
            /* START+SELECT held 2 s: the exit; while START is held a SELECT hold never opens the menu */
            if ((held & KEY_START) && (held & KEY_SELECT)) {
                if (!quit_t0) quit_t0 = osGetTime();
                else if (hold_passed(osGetTime(), quit_t0, 2000)) { end_reason = "quit"; break; }
            } else quit_t0 = 0;
            u32 fr0 = (u32)dc_stats()->frames;
            /* never during a replay: a warp or Lives adds pokes the replayed log does not hold */
            const int menu = !replaying && warpmenu_wants_open(held, down, osGetTime());
            int late = 0;
#if SETTINGS_ON
            /* the update page that was not ready at the start (update.h): then a pause like the Menu's, else nothing */
            const UpdPlace at = start_place();
            if (!menu) late = update_late_due(at);
#endif
            if (menu || late) {
                /* paused at boundary fr0: no field runs until it closes, field fr0+1 comes next */
                WarpMenuCtx mc = {fr0, late};
                u64 m0 = svcGetSystemTick(), apt0 = g_apt_excl, x0 = g_hw_excl;
#if SETTINGS_ON
                if (menu) update_pause(); /* update.txt, if an answer that came in play changed it (inside the menu's time) */
#endif
                sound_left(AUDIO_QUIET_PAGE);
                int r = warpmenu_run(&mc);
                sound_back(AUDIO_QUIET_PAGE);
                pvr_c3d_s3d_menu_closed(); /* stereo 3D: the look that follows the character cuts at the next post */
                u64 dt = svcGetSystemTick() - m0, apt = g_apt_excl - apt0;
                /* The whole menu time (a HOME visit inside it included) is this
                 * field's excluded time, taken out of g_apt_excl again: left there it would be folded
                 * in a field later. All hooks run on this thread. What the menu's
                 * own flushes added to g_hw_excl is part of dt. */
                g_hw_excl = x0 + dt;
                g_apt_excl -= apt;
                flags_next |= F_MENU;
                SECOND_RESTART();
                l_excl += g_hw_excl; /* the menu's time goes into g_sum_excl at this field's record: not in the next perf: line */
                if (r == WM_APT_EXIT) { end_reason = "apt-exit"; break; }
                hidScanInput();
                held = hidKeysHeld();
                down = 0;
                pad_reset = 1; /* the menu's own presses never reach the game */
            }
            if (!replaying) { held = pad_take(held, pad_reset); pad_reset = 0; } /* the delivered keys from here on */
            held = warpmenu_filter_keys(held); /* keys held at a menu close stay masked until released */
#if SETTINGS_ON
            update_poll(fr0); /* one atomic load until the update check's result is seen (update.h) */
#endif
        }
#else
        if ((held & KEY_START) && (held & KEY_SELECT)) { end_reason = "quit"; break; }
        if (!replaying) { held = pad_take(held, pad_reset); pad_reset = 0; } /* the delivered keys from here on */
#endif
        /* HUD bottom / top / off: rendering only, not a game input. One step per
         * touch held TOUCH_HOLD_MS (a stray tap does nothing); touches are ignored
         * in a replay, so a replay or benchmark keeps one rendering cost. */
        if (!replaying) {
            if (down & KEY_TOUCH) { touch_t0 = osGetTime(); touch_armed = 1; }
            if (!(held & KEY_TOUCH)) touch_armed = 0;
            else if (touch_armed && hold_passed(osGetTime(), touch_t0, TOUCH_HOLD_MS)) {
                touch_armed = 0; /* the next step needs a new touch */
                const char *m = pvr_c3d_cycle_hud();
                hwlog_printf("ui: frame %lu hud %s\n", (unsigned long)dc_stats()->frames, m);
            }
        }

        DcInput in;
        memset(&in, 0, sizeof(in));
        in.buttons = map_buttons(held & ~KEY_SELECT);
#ifdef SA_AUTOSTART
        /* Test builds: tap START every 40 frames until frame 2500 (skips the
         * movies, gets through title and character select, then leaves the
         * game running unpaused). The same inputs as the host's
         * SA_PRESS_START40, so hash: lines match a host run. With no more
         * input Sonic loses the Chaos 0 fight: GAME OVER near frame 11,500,
         * the title again near 14,000 (sound.md, "Debug view"). */
        {
            u32 fr = (u32)dc_stats()->frames;
            if (fr < 2500 && fr % 40 >= 30 && fr % 40 < 36) in.buttons |= DC_BTN_START;
        }
#endif
        circlePosition cp;
        hidCircleRead(&cp);
        int jx = cp.dx * 127 / 156, jy = -cp.dy * 127 / 156;
        if (jx > 127) jx = 127;
        if (jx < -128) jx = -128;
        if (jy > 127) jy = 127;
        if (jy < -128) jy = -128;
#if PLAYWARP
        warpmenu_filter_stick(&jx, &jy); /* the circle pad stays masked after a menu close until centred */
#endif
        in.joyx = (s8)jx; in.joyy = (s8)jy;
        in.ltrig = (held & KEY_L) ? 255 : 0;
        in.rtrig = (held & KEY_R) ? 255 : 0;
        if (replaying) { /* replayed inputs hold until the next recorded change */
            u32 fr = (u32)dc_stats()->frames;
            while (g_rep_i < g_rep_n && g_rep[g_rep_i].frame <= fr) rep_cur = g_rep[g_rep_i++].in;
            in = rep_cur;
        }
        int mark = HWTEST && (((held & KEY_SELECT) && (down & KEY_R)) ||
                              (replaying && (held & KEY_L) && (held & KEY_R) && (down & (KEY_L | KEY_R))));
#if PLAYWARP
        data_input((u32)dc_stats()->frames, &in); /* neutral input while a warp begins */
        skip_input(&in, held); /* the scene skip's press, masks and neutral pad, on what the game would see */
#endif
        if (fps60_mode() == FPS60_ADAPTIVE) { /* the wish for this field: the policy's (live) or the session's (replay) */
            u32 fr = (u32)dc_stats()->frames;
            if (replaying) replog_fps60_wants(&g_rl, fr, fps60_want);
            /* A change of the wish happens only on a field whose lines the log can take (the want line is what
             * a replay repeats); otherwise it waits for a later field. */
            else if (g_fps60_pol.want != fps60_wanted() && log_takes(512)) {
                const Fps60Policy *pp = &g_fps60_pol;
                const Fps60Scene *sc = pp->si >= 0 ? &pp->sc[pp->si] : NULL;
                /* why (wall time; the want line itself is the core's) */
                hwlog_printf("sys: fps60 policy frame %lu %s lag %.1f ms pred %.2f base30 %.2f (drawn %.2f undrawn %.2f) ratio %.2f%s"
                             " c60 %.2f n60 %lu scene %lu.%lu hold %lu tries %lu fails %lu downs %lu ups %lu\n",
                             (unsigned long)fr, pp->why, fps60_policy_lag(pp), pp->want ? pp->pred : 0.0, fps60_policy_base30(pp),
                             pp->d30, pp->u30, fps60_policy_ratio(pp), sc && sc->ratio > 0.0 ? "" : " (default)",
                             pp->want ? 0.0 : pp->c60_down, (unsigned long)pp->n60, (unsigned long)(pp->scene >> 8),
                             (unsigned long)(pp->scene & 0xFFu), (unsigned long)(sc ? sc->hold : 0),
                             (unsigned long)(sc ? sc->tries : 0), (unsigned long)(sc ? sc->fails : 0),
                             (unsigned long)pp->downs, (unsigned long)pp->ups);
                fps60_want(fr, pp->want);
            }
        }
        if (g_lag_late && g_cfg.keep_speed && log_takes(512)) { /* the row turned On: arm the step before this field */
            u32 fr = (u32)dc_stats()->frames;
            g_lag_late = 0; /* one try (another game version: "code other", never armed) */
            int le = lagstep_init(g_lag_rule);
            lagstep_policy_init(&g_lag_pol, le);
            lagstep_clock_init(&g_lag_clk);
            hwlog_printf("sys: lag step mode %d armed frame %lu by the setting effective %d\n", g_lag_rule,
                         (unsigned long)fr, le);
        }
        if (lagstep_mode() >= LAG_SELECTIVE) { /* the lag step's wish for this field: the policy's or the session's */
            u32 fr = (u32)dc_stats()->frames;
            if (replaying) replog_lag_wants(&g_rl, fr, lagstep_want);
            else if (lagstep_mode() == LAG_CLOCK) { /* the account's wish, for this field alone (nothing is logged for it) */
                if (SETTINGS_ON && lagstep_clock_enable(&g_lag_clk, g_cfg.keep_speed))
                    hwlog_printf("sys: lag clock frame %lu the option is %s\n", (unsigned long)fr,
                                 g_lag_clk.off ? "off" : "on");
                /* a lag picture only when the log can take its line: that line is what a replay repeats */
                if (g_lag_clk.want && log_takes(256)) lagstep_want(fr, 1);
            } else {
                /* the player's switch (the Settings row sets g_cfg.keep_speed live; the test builds keep it on) */
                if (SETTINGS_ON && lagstep_policy_enable(&g_lag_pol, g_cfg.keep_speed))
                    hwlog_printf("sys: lag policy frame %lu %s\n", (unsigned long)fr, g_lag_pol.why);
                /* as fps60's: a change only on a field whose lines the log can take (the want line is what a replay
                 * repeats) */
                if (g_lag_pol.want != lagstep_wanted() && log_takes(512)) {
                    const LagPolicy *lp = &g_lag_pol;
                    hwlog_printf("sys: lag policy frame %lu %s pred2 %.2f pred3 %.2f budgets %.2f %.2f ratio %.3f"
                                 " min %lu ups %lu downs %lu flips %lu clears %lu scene %lu.%lu\n",
                                 (unsigned long)fr, lp->why, lp->pred2, lp->pred3, lp->b2, lp->b3, lp->ratio,
                                 (unsigned long)lp->min, (unsigned long)lp->ups, (unsigned long)lp->downs,
                                 (unsigned long)lp->flips, (unsigned long)lp->clears,
                                 (unsigned long)(lp->scene >> 8 & 0xFFu), (unsigned long)(lp->scene & 0xFFu));
                    lagstep_want(fr, lp->want);
                }
            }
        }
        dc_set_input(&in);
        if (memcmp(&in, &last_in, sizeof(in)) != 0) {
            if (g_cfg.record) /* a recording only (config record, hw.h) */
                hwlog_printf("input: frame %lu btn %04X lt %u rt %u jx %d jy %d\n", (unsigned long)dc_stats()->frames,
                             in.buttons, in.ltrig, in.rtrig, in.joyx, in.joyy);
            last_in = in;
        }

        /* ---- emulate one frame ---- */
        /* s_flip, s_fwait, s_shot: a present the render hook makes (present=flip) is present time, its GPU wait
         * and screenshot capture those of this field */
        u64 s_flip = g_c3d_flip_ticks, s_fwait = g_c3d_wait_ticks, s_shot = g_c3d_shot_ticks;
        u64 s_sh4 = g_prof_sh4, s_aica = g_prof_aica, s_rnd = g_c3d_render_ticks, s_tex = g_rt_tex,
            s_syncw = g_aica_wait_ticks, s_qf = g_aica_qfull_ticks, s_qfp = g_aica_qfull_post_ticks, s_log = g_log_ticks,
            s_wrk = __atomic_load_n(&g_aica_worker_ticks, __ATOMIC_RELAXED), s_i = g_cpu.cycles,
            s_ri = g_recomp_stats.insns, s_ni = g_native_insns;
        GdStats s_gd;
        gd_stats(&s_gd);
        u32 s_dec = g_tex_decodes;
        g_hw_phase = PH_EMU;
        g_in_emu = 1;
        HW_WH(WH_OTH);
        hw_pmuph_mark(PP_NONE); /* hardware test: the counters per phase start here (the render hook adds its own marks) */
        u64 tk0 = svcGetSystemTick();
#ifdef SA_STAMPS
        stamp_field_begin((u32)tk0);
#endif
        dc_run_frame();
        movie_native_field_end(); /* a movie picture queued four fields ago has landed */
        u64 tk1 = svcGetSystemTick();
#ifdef SA_STAMPS
        stamp_field_end();
#endif
        hw_pmuph_mark(PP_EMU);
        HW_WH(WH_OTH);
        g_in_emu = 0;
        u64 logx = g_log_ticks - s_log; /* logging (and inline flushes) inside the emulation */
        u64 emu_wait = g_c3d_wait_ticks - s_fwait; /* GPU waits of the render hook's presents */
        u32 fr = (u32)dc_stats()->frames;
        g_hw_frame = fr;
        g_crash_guest_pc = g_cpu.pc;
        { /* the game's CPU lost in empty memory this field (core sh4.h cpu_lost_field): the play app stops the game
           * with a page on the bottom screen (warpmenu_stopped) instead of crawling; the hardware test logs it and
           * goes on */
            u32 nl = cpu_lost_field();
            if (nl && cpu_lost_fields() <= 20)
                hwlog_printf("error: frame %lu: the CPU ran outside main RAM: %lu illegal instructions there this field"
                             " (pc %08lX pr %08lX)%s\n", (unsigned long)fr, (unsigned long)nl, (unsigned long)g_cpu.pc,
                             (unsigned long)g_cpu.pr, PLAYWARP ? "; the game is stopped" : "");
#if PLAYWARP
            if (nl) {
                hwlog_flush();
                end_reason = warpmenu_stopped() == WM_APT_EXIT ? "apt-exit" : "lost";
                break;
            }
#endif
        }
        if (hle_left()) { /* A+B+X+Y+START on the title screen: to the Dreamcast's own menu (hle.h); here the app closes */
            hwlog_printf("exit: frame %lu: the game left for the console's menu\n", (unsigned long)fr);
            end_reason = "left";
            break;
        }
        u32 flags = flags_next;
        flags_next = 0;
        if (mark) {
            flags |= F_MARK;
            hwlog_printf("user: frame %lu t %.3f mark\n", (unsigned long)fr, now_s());
        }
        u64 emu = tk1 - tk0;
        emu_total += emu;
        logx_total += logx;
        if (fr == 1) bench_t0 = svcGetSystemTick();

        /* ---- state hash checkpoints (excluded) ---- */
        {
            u32 nlisted = 0;
            const RepHash *listed = replaying ? replog_hashes(&g_rl, fr, &nlisted) : NULL;
            if ((g_cfg.hash_every > 0 && fr % (u32)g_cfg.hash_every == 0) || nlisted) {
                g_hw_phase = PH_HASH;
                u64 h0 = svcGetSystemTick();
                u32 hc, hr, ha;
                movie_native_fence_all(); /* the hash sees every movie picture that has been decoded */
                dc_state_hash(&hc, &hr, &ha);
                hwlog_printf("hash: frame %lu %08lX %08lX %08lX\n", (unsigned long)fr, (unsigned long)hc, (unsigned long)hr,
                             (unsigned long)ha);
                int chk = replay_check(fr, listed, nlisted, hc, hr, ha);
                g_hw_excl += svcGetSystemTick() - h0;
                hw_pmuph_mark(PP_NONE);
                flags |= F_HASH;
                if (chk < 0) hwlog_flush(); /* a divergence: on the card at once */
            }
        }
#ifdef SA_STATELOG
        {
            DcLineHash l;
            dc_line_hash(&l); /* (RAM after frame 0 for a diff: the host runner's build/host/ram_f0.bin) */
            /* the host runner's SA_STATELOG line, ta/ex fields included */
            hwlog_printf("state %lu %08lX %08lX %08lX pc %08lX ta %08lX ex %08lX\n", (unsigned long)(dc_stats()->frames - 1),
                         (unsigned long)l.cpu, (unsigned long)l.ram, (unsigned long)l.aram, (unsigned long)g_cpu.pc,
                         (unsigned long)l.ta, (unsigned long)l.ex);
        }
#endif
        /* ---- replay of a session with warps: boundary fr's arrival checks, then its logged pokes (excluded) ---- */
        if (replaying && (g_rl.npoke || g_rl.narr)) {
            u64 b0 = svcGetSystemTick();
            u32 before = g_rl.poke_ok + g_rl.poke_bad;
            if (replog_boundary(&g_rl, fr, replay_report)) hwlog_flush(); /* a divergence: on the card at once */
            if (g_rl.poke_ok + g_rl.poke_bad != before) flags |= F_POKE;
            g_hw_excl += svcGetSystemTick() - b0;
        }
#if PLAYWARP
        /* ---- boundary fr: the warp machine's logged writes ---- */
        data_boundary(fr);
        flags |= data_frame_flags();
        warpmenu_badge(fr);
#else
        if (tails_machine) { /* the test key tails_follows=0 (above): after the replay's own pokes of boundary fr */
            data_boundary(fr);
            flags |= data_frame_flags();
        }
#endif
        skip_boundary(fr); /* the scene skip: its watch, and a request's writes after the warp machine's */
#if HWTEST
        if (g_cfg.keymix) { /* the switch mixer's scene lines (excluded) */
            u64 b0 = svcGetSystemTick();
            keymix_scene(fr);
            g_hw_excl += svcGetSystemTick() - b0;
        }
#endif
        frames_since++;

        /* ---- present ---- */
        g_hw_phase = PH_PRESENT;
        u64 p0 = svcGetSystemTick(), gw0 = g_c3d_wait_ticks;
        HW_WH(WH_PRS);
        int shown = pvr_c3d_present(0);
        HW_WH(WH_OTH);
        hw_pmuph_mark(PP_PRS);
        u64 p1 = svcGetSystemTick();
        u64 shot_t = g_c3d_shot_ticks - s_shot, flip_t = g_c3d_flip_ticks - s_flip;
        g_hw_excl += shot_t;
        if (shown) flags |= F_PRESENT;
        if (pvr_c3d_last_fb_path()) flags |= F_FBPATH;
        /* captured in this present */
        if (shot_pending && shot_t && write_shot_if_ready(fr, shot_req_frame, shot_req_suffix)) {
            shot_pending = 0;
            flags |= F_SHOT;
        }

        /* ---- audio ---- */
        g_hw_phase = PH_AUDIO;
        int play = audio && (!g_cfg.audio_gate || speed >= 0.5f); /* audio_gate 0 (default): always */
        if (g_snd_rt) play = 1; /* the real-time clock: the worker plays at any speed */
        g_aica_mix = mix_mode >= 0 ? mix_mode : play; /* mixing is wasted while audio is not played */
        audio_pump(play, tk0);
        u64 p2 = svcGetSystemTick();
        if (g_aica_mix) flags |= F_MIX;
        if (play) flags |= F_PLAY;

        /* ---- frame limiter ---- */
        u64 slept = 0;
        if (limiter) {
            /* Never run ahead of real time (light scenes would play fast):
             * each emulated field lasts its emulated time, field_cycles at
             * 200 MHz (1/59.94 s in the game's 60 Hz mode, 1/50 s in its
             * 50 Hz mode; the video registers decide, see dc_run_frame). */
            static u64 next_tick;
            const u64 frame_ticks = (u64)SYSCLOCK_ARM11 * dc_stats()->field_cycles / DC_CPU_HZ;
            u64 now = svcGetSystemTick();
            /* Behind real time: never sleep. The deadline advances one field per
             * field; when the game is more than LAG_FIELDS behind it, the deadline
             * is pulled up to now - LAG_FIELDS fields, so the lag is capped but
             * kept. (It used to be reset to now, so the cheap field
             * after a heavy one slept almost a whole field while the game was
             * still behind: about 10% of every slow second on the console.)
             * A long stall therefore costs at most LAG_FIELDS fields of catch-up
             * (about 67 ms run faster than real time) once the game is light. */
            enum { LAG_FIELDS = 4 };
            if (!rush_over && start_rush(&rush_over, fr, movie_native_pictures(), aica_stats()->key_ons)) {
                next_tick = now; /* the next field's time begins now: nothing to sleep, and nothing saved up for later */
                rush_fields++;
            } else if (!next_tick) next_tick = now;
            else {
                next_tick += frame_ticks;
                if (now > next_tick + LAG_FIELDS * frame_ticks) next_tick = now - LAG_FIELDS * frame_ticks;
            }
            if (now < next_tick) {
                g_hw_phase = PH_SLEEP;
                HW_WH(WH_IDLE);
                svcSleepThread((s64)((next_tick - now) * 1000000000ull / SYSCLOCK_ARM11));
                HW_WH(WH_OTH);
                slept = svcGetSystemTick() - now;
            }
        }

        /* ---- frame record ---- */
        u64 t_end = svcGetSystemTick();
        if (!film_seen && movie_native_pictures()) { /* the start's last line: the field must be the same with start_wait=1 */
            film_seen = 1;
            hwlog_printf("boot: the first film picture in field %lu, %.2f s after the first field began (%lu fields without"
                         " waiting, start_wait %d)\n", (unsigned long)fr, (double)(t_end - t_first) / SYSCLOCK_ARM11,
                         (unsigned long)rush_fields, g_cfg.start_wait);
        }
        u64 wall = t_end - t_prev;
        t_prev = t_end;
        u64 excl = g_hw_excl + logx;
        g_hw_excl = 0;
        u64 rnd = g_c3d_render_ticks - s_rnd, syncw = g_aica_wait_ticks - s_syncw, qf = g_aica_qfull_ticks - s_qf,
            qfp = g_aica_qfull_post_ticks - s_qfp;
        GdStats e_gd;
        gd_stats(&e_gd);
        u64 gd = e_gd.ticks - s_gd.ticks;
        s64 sh4 = (s64)(g_prof_sh4 - s_sh4) - (s64)rnd - (s64)flip_t - (s64)gd - (s64)syncw - (s64)(qf - qfp) - (s64)logx;
        s64 aic = (s64)(g_prof_aica - s_aica) - (s64)qfp;
        if (qf) flags |= F_QFULL;
        if (replaying && g_rep_i <= g_rep_n) flags |= F_REPLAY;
        if (g_apt_events != l_apt) { flags |= F_APT; l_apt = g_apt_events; }
        u32 renders = dc_stats()->renders;
        renders_since += renders;
        /* the warp's loading notice (playwarp.c data_badge): run time since the game's last finished picture; a menu
         * or HOME visit (in excl) does not count */
        g_nopic_ticks = renders ? 0 : g_nopic_ticks + (wall > excl ? wall - excl : 0);
        if (renders) flags |= F_RENDER;
        flags |= (renders & 0xFFu) << 16;
        u64 work = wall > excl + slept ? wall - excl - slept : 0;
        if (fr >= 1) { g_sum_wall += wall; g_sum_excl += excl; g_sum_sleep += slept; }
        {   /* the 60 fps option: this field's cadence; mode 2's policy learns from its work (live play only:
             * a replay takes the session's logged wishes) */
            int cad = fps60_cadence();
            if (cad == 2) flags |= F_FPS60;
            if (fps60_mode() == FPS60_ADAPTIVE && !replaying) {
                double fms = 1000.0 * (double)dc_stats()->field_cycles / DC_CPU_HZ;
                fps60_policy_field(&g_fps60_pol, cad, renders != 0, 1000.0 * (double)work / SYSCLOCK_ARM11, fms, fps60_scene());
            }
        }
        if (lagstep_mode() == LAG_CLOCK && !replaying) { /* the account: this field's time on the wall, the sleep in it */
            const s64 ft = (s64)((u64)SYSCLOCK_ARM11 * dc_stats()->field_cycles / DC_CPU_HZ);
            /* time that was not the game's (the Menu, HOME, the closed lid) is not owed, and what was owed before it is
             * forgotten */
            if ((s64)excl > ft) lagstep_clock_clear(&g_lag_clk);
            lagstep_clock_field(&g_lag_clk, lagstep_play(), wall > excl ? (s64)(wall - excl) : 0, ft,
                                lagstep_stats()->pictures, lagstep_stats()->steps, fps60_scene());
        } else if (lagstep_mode() >= LAG_SELECTIVE && !replaying) { /* modes 2, 3: the policy learns from the field's work */
            double fms = 1000.0 * (double)dc_stats()->field_cycles / DC_CPU_HZ;
            lagstep_policy_field(&g_lag_pol, lagstep_cadence(), renders != 0, 1000.0 * (double)work / SYSCLOCK_ARM11,
                                 fms, lagstep_stats()->steps, fps60_scene());
        }
        {   /* per-second frame-time statistics on work time */
            u32 ft = (u32)work;
            if (ft < ft_min) ft_min = ft;
            if (ft > ft_max) { ft_max = ft; ft_worst = fr; ft_wpc = g_cpu.pc; }
            ft_sum += ft;
            sec_n++;
        }
        if (RUNDIRS && g_cfg.csv) {
            g_hw_phase = PH_CSV;
            HW_WH(WH_LOG);
            u64 c0 = svcGetSystemTick();
            u64 ccnt, pmn0, pmn1;
            hw_pmu_read(&ccnt, &pmn0, &pmn1);
            if (g_pmu) flags |= (g_pmu_set & 0xF) << 12;
            C3dStats cs;
            pvr_c3d_stats(&cs, 0);
            u64 gpu_us = g_c3d_gpu_us_total - l_gpu_us; /* the GPU frames that finished since the previous row */
            l_gpu_us = g_c3d_gpu_us_total;
            if (g_c3d_gpu_samples != l_gpu_n) flags |= F_GPU;
            l_gpu_n = g_c3d_gpu_samples;
#ifdef SA_STAMPS
            char line[1104], *p = line; /* the stamps' event list is up to 48 tokens of about 12 characters */
#else
            char line[400], *p = line;
#endif
            p = put_u(p, fr);
            {
                u64 end_us = tk_us(t_end - g_hw_t0);
                p = put_u(p, end_us - l_end_us); /* wall: the walls add up to the end exactly */
                l_end_us = end_us;
            }
            p = put_u(p, CSV_T(emu));
            p = put_u(p, CSV_T(sh4 > 0 ? (u64)sh4 : 0));
            p = put_u(p, CSV_T(rnd));
            p = put_u(p, CSV_T(g_rt_tex - s_tex));
            p = put_u(p, CSV_T(aic > 0 ? (u64)aic : 0));
            p = put_u(p, CSV_T(gd));
            p = put_u(p, CSV_T(syncw));
            p = put_u(p, CSV_T(qf));
            p = put_u(p, CSV_T((p1 - p0) + flip_t > shot_t ? (p1 - p0) + flip_t - shot_t : 0)); /* a Menu shot is in neither */
            p = put_u(p, CSV_T((g_c3d_wait_ticks - gw0) + emu_wait));
            p = put_u(p, CSV_T(p2 - p1));
            p = put_u(p, CSV_T(slept));
            p = put_u(p, CSV_T(excl));
            p = put_u(p, CSV_T(__atomic_load_n(&g_aica_worker_ticks, __ATOMIC_RELAXED) - s_wrk));
            p = put_u(p, g_cpu.cycles - s_i);
            p = put_u(p, g_recomp_stats.insns - s_ri);
            p = put_u(p, g_native_insns - s_ni);
            p = put_x(p, dc_cpu_hash());
            p = put_x(p, g_cpu.pc);
            p = put_u(p, renders ? cs.verts : 0);
            p = put_u(p, renders ? cs.batches : 0);
            p = put_u(p, g_tex_decodes - s_dec);
            p = put_u(p, e_gd.sectors - s_gd.sectors);
            p = put_xs(p, flags);
            p = put_u(p, ccnt);
            p = put_u(p, pmn0);
            p = put_u(p, pmn1);
            p = put_u(p, gpu_us);
#if HWTEST
            {
                u32 tch, tcw;
                pvr_c3d_topcmd_take(&tch, &tcw);
                p = put_x(p, tch);
                p = put_u(p, tcw);
            }
#endif
#ifdef SA_STAMPS
            p = put_stamp_cols(p);
#endif
#if HWTEST
            if (g_cfg.keymix) {
                u32 jobf, job_us, extra_us;
                pvr_c3d_job_take(&jobf, &job_us, &extra_us);
                p = put_xs(p, keymix_word());
                p = put_u(p, keymix_extra());
                p = put_u(p, jobf);
                p = put_u(p, job_us);
                p = put_u(p, extra_us);
            }
#endif
            p[-1] = '\n';
            hwlog_csv(line, (u32)(p - line));
            g_hw_excl += svcGetSystemTick() - c0;
        }
#if BENCH_FRAMES
        if (bf_on) { /* after work is taken: this time goes to the next field's excl */
            u64 c0 = svcGetSystemTick();
            char line[64], *p = line;
            p = put_d(p, fr, ',');
            p = put_d(p, clamp32(work), ',');
            p = put_d(p, clamp32(wall), ',');
            p = put_d(p, dc_stats()->field_cycles, ',');
            p = put_h(p, flags, '\n');
            hwlog_aux(line, (u32)(p - line));
            u64 dt = svcGetSystemTick() - c0;
            g_hw_excl += dt;
            g_bf_ticks += dt;
            g_bf_lines++;
            HW_WH(WH_OTH);
        }
#endif
        if (fr % 250 == 0 && bench_t0) {
            /* Benchmark marks: emulation is deterministic, so runs can be
             * compared by the time at which they reach the same frame;
             * work leaves out logging, flushes, hashes, shots and sleep.
             * emu: emulated seconds so far (frames of the two video modes
             * differ in length: compare emu / work across modes, not frames). */
            u64 bx0 = svcGetSystemTick();
            hwlog_printf("bench: frame %lu at %.1f s work %.1f s emu %.1f s\n", (unsigned long)fr,
                         (double)(svcGetSystemTick() - bench_t0) / SYSCLOCK_ARM11,
                         (double)(g_sum_wall - g_sum_excl - g_sum_sleep) / SYSCLOCK_ARM11,
                         (double)dc_stats()->emu_cycles / DC_CPU_HZ);
            if (BENCH_FRAMES && fr % 2500 == 0) bench_frames_line(fr);
            g_hw_excl += svcGetSystemTick() - bx0;
        }

        /* ---- once per second (excluded) ---- */
        u64 now = osGetTime();
        if ((s64)(now - t_last) < 0) t_last = now; /* the clock steps back at times (padlatch.h): the second begins again */
        if (now - t_last >= 1000) {
            u64 sx0 = svcGetSystemTick();
            u32 ph = g_hw_phase;
            g_hw_phase = PH_LOG;
            HW_WH(WH_LOG);
            const DcStats *s = dc_stats();
            double secs = (double)(now - t_last) / 1000.0;
            double mips = (double)(s->instructions - instr_last) / secs / 1e6;
            double fps = frames_since / secs; /* emulated fields per wall second */
            /* speed: emulated seconds per wall second (1 = the Dreamcast's speed) */
            double spd = (double)(s->emu_cycles - emu_last) / DC_CPU_HZ / secs;
            double tms = (double)SYSCLOCK_ARM11 / 1000.0;
            GdStats gds;
            gd_stats(&gds);
            u64 d_rnd = g_c3d_render_ticks - l_rnd, d_gd = gds.ticks - l_gd.ticks, d_syncw = g_aica_wait_ticks - l_syncw,
                d_qf = g_aica_qfull_ticks - l_qf, d_qfp = g_aica_qfull_post_ticks - l_qfp, d_log = logx_total - l_log;
            u64 d_flip = g_c3d_flip_ticks - l_flip; /* presents inside the render hook (part of prs) */
            s64 d_sh4 = (s64)(g_prof_sh4 - l_sh4) - (s64)d_rnd - (s64)d_flip - (s64)d_gd - (s64)d_syncw - (s64)(d_qf - d_qfp) -
                        (s64)d_log;
            double ms_sh4 = (double)(d_sh4 > 0 ? d_sh4 : 0) / tms / secs;
            s64 d_aica = (s64)(g_prof_aica - l_aica) - (s64)d_qfp;
            double ms_aica = (double)(d_aica > 0 ? d_aica : 0) / tms / secs;
            u64 wt = __atomic_load_n(&g_aica_worker_ticks, __ATOMIC_RELAXED);
            if (g_aica_threaded) ms_aica = (double)(wt - l_worker) / tms / secs; /* worker busy time, other core */
            double ms_rnd = (double)d_rnd / tms / secs;
            double ms_prs = (double)(g_c3d_present_ticks - l_prs) / tms / secs;
            double ms_wait = (double)(g_c3d_wait_ticks - l_wait) / tms / secs;
            double ms_tex = (double)(g_rt_tex - l_tex) / tms / secs;
            /* signed: the texture time (every 16th lookup timed, x16) can exceed the triangle
             * time it is part of in a second; in u64 that wrapped to ~6.6e13 */
            s64 d_tris = (s64)(g_rt_tris - l_tris) - (s64)(g_rt_tex - l_tex);
            double ms_tris = (double)(d_tris > 0 ? d_tris : 0) / tms / secs;
            double ms_other = (double)((s64)(emu_total - l_emu) - (s64)(g_prof_sh4 - l_sh4) - (s64)(g_prof_aica - l_aica)) / tms / secs;
            u32 decodes = g_tex_decodes - l_decodes;
            u32 linfree = linearSpaceFree(), heapfree = hw_heap_free();
            if (linfree < linmin) linmin = linfree;
            if (heapfree < heapmin) heapmin = heapfree;
            u64 insn_d = g_recomp_stats.insns - l_insns, tot_d = s->instructions - l_total;
            double rpct = tot_d ? 100.0 * (double)insn_d / (double)tot_d : 0.0;
            u32 syncs = g_aica_syncs - l_syncs, waits = g_aica_sync_waits - l_waits;
            double excl_ms = (double)(g_sum_excl - l_excl) / tms, sleep_ms = (double)(g_sum_sleep - l_sleep) / tms;

            if (rush_fields == rush_in_second) /* not for a second with fields of the black start: it would be some 200 */
                bottom_fps(renders_since / secs); /* the game's pictures per second (30 at full speed), not fields */
            rush_in_second = rush_fields;
            {   /* bottom screen and GPU: HUD polygons of the last render, classify+collect ms/s (part
                 * of rnd), bottom frames (running total) and their CPU ms/s (part of prs), GPU busy
                 * ms/s and per frame (C3D_GetDrawingTime of every frame, top or bottom-only) */
                static u64 l_hudt, l_bott;
                static u32 l_botf, l_bwd, l_bwk, l_bwt, l_bsk, l_bwf;
                static u64 l_frog;
                float gms = g_c3d_gpu_ms;
                u32 gfr = g_c3d_gpu_frames;
                g_c3d_gpu_ms = 0.0f;
                g_c3d_gpu_frames = 0;
                hwlog_printf("screen: frame %llu hud %s hudpolys %lu hudms %.2f bot %lu botfps %lu botms %.2f gpu %.1f"
                             " gpuframes %lu gpuavg %.2f ssaa %d botwhy d%lu k%lu t%lu f%lu skip%lu frogms %.2f\n",
                             (unsigned long long)s->frames, pvr_c3d_hud_mode(), (unsigned long)g_hud_polys,
                             (double)(g_hud_ticks - l_hudt) / tms / secs, (unsigned long)g_c3d_bottom_frames,
                             (unsigned long)(g_c3d_bottom_frames - l_botf), (double)(g_c3d_bottom_ticks - l_bott) / tms / secs,
                             gms / secs, (unsigned long)gfr, gfr ? gms / gfr : 0.0, pvr_c3d_ssaa(),
                             (unsigned long)(g_bot_why_dirty - l_bwd), (unsigned long)(g_bot_why_key - l_bwk),
                             (unsigned long)(g_bot_why_tex - l_bwt), (unsigned long)(g_bot_why_frog - l_bwf),
                             (unsigned long)(g_bot_skip - l_bsk), (double)(g_frog_ticks - l_frog) / tms / secs);
                pvr_c3d_sharp_line(s->frames);
                pvr_c3d_made_line(s->frames);
                pvr_c3d_ofs_line(s->frames);
                l_bwf = g_bot_why_frog;
                l_frog = g_frog_ticks;
                l_bwd = g_bot_why_dirty;
                l_bwk = g_bot_why_key;
                l_bwt = g_bot_why_tex;
                l_bsk = g_bot_skip;
                l_hudt = g_hud_ticks;
                l_bott = g_c3d_bottom_ticks;
                l_botf = g_c3d_bottom_frames;
            }
            if (home_blocked && g_con_mode != CON_STATUS && aptCheckHomePressRejected())
                hwlog_printf("ui: frame %llu HOME is disabled in this memory mode\n", (unsigned long long)s->frames);
            if (!done && g_con_mode == CON_STATUS) { /* everything shown here is also in the perf: line */
                consoleSelect(&g_status);
                consoleClear();
                printf("\x1b[36m----------------------------------------\x1b[0m");
                printf("emu frame %-8llu %5.1f fps (%3.0f%%)\n", (unsigned long long)s->frames, fps, spd * 100.0);
                if (HWTEST) {
                    double eta = (g_stop_at > fr && fps > 0.1) ? (g_stop_at - fr) / fps / 60.0 : 0.0;
                    printf("run %04d %s stop %lu ETA %.0f min\n", hwlog_run_number(), replaying ? "replay" : "play",
                           (unsigned long)g_stop_at, eta);
                    printf("hashes ok %lu bad %lu  snd core %d\n", (unsigned long)g_hash_ok, (unsigned long)g_hash_bad,
                           aica_core);
                } else {
                    printf("SH-4 %5.1f MIPS executed (idle skipped)\n", mips);
                    printf("pc %08lX  disc sectors %-7lu\n", (unsigned long)s->last_pc, (unsigned long)s->gd_reads);
                }
                printf("ms/s sh4 %3.0f %s %3.0f rnd %3.0f prs %3.0f\n", ms_sh4, g_aica_threaded ? "snd2" : "aica", ms_aica,
                       ms_rnd, ms_prs);
                printf("rnd: tex %3.0f tris %3.0f gpuwait %3.0f other %3.0f\n", ms_tex, ms_tris, ms_wait,
                       ms_other > 0 ? ms_other : 0.0);
                printf("tex: %lu decodes/s, %lu evictions, linear free %luK\n", (unsigned long)(decodes / secs),
                       (unsigned long)g_tex_evictions, (unsigned long)(linfree / 1024));
                printf("blocks %u, %3.0f%% of insns, %llu bad", g_recomp_block_count, rpct,
                       (unsigned long long)g_recomp_stats.rejects);
                if (home_blocked && aptCheckHomePressRejected()) printf("\nHOME is disabled in this memory mode");
                consoleSelect(&g_console);
                gfxFlushBuffers();
            }
            /* existing perf: format up to linfree, new fields appended; with
             * them the log has everything the status screen shows. Disc, per
             * second: gdhit sectors from the read-ahead cache, gdmiss SD reads
             * by the main thread, gdwait/gdwaitms its waits for a read in
             * flight, gdahead worker reads, gdwaste of them evicted unused.
             * tri: the sphere query's candidate triangles, trifar: of them
             * stepped over (core natives/trifar_guest.h). hid: pieces of
             * drawing work left out in steps that are not drawn, hidrun:
             * pieces refused by a check, hidinv: inverses left out that
             * nobody reads (core natives/hidden.h). tails: models of him
             * left out, as they lie there already (core natives/tailsonce.h).
             * wat: questions about a level's sheet of water answered from
             * its table, watnew: sheets given new heights, watno: questions
             * left to the game's own code (core natives/water.h). */
            hwlog_printf("perf: frame %llu fps %.1f sh4 %.0f aica %.0f rnd %.0f prs %.0f recomp %.1f%% bad %llu pc %08lX gpuwait %.0f"
                         " sndsync %lu wait %lu linfree %luK heapfree %luK t %.3f excl %.1f sleep %.1f ftmin %.1f ftavg %.1f"
                         " ftmax %.1f worst %lu wpc %08lX gd %.0f syncw %.0f qfull %.0f log %.0f mips %.1f tex %.0f tris %.0f"
                         " other %.0f dec %lu evict %lu sectors %lu renders %lu ta_lists %lu ta_bytes %lu arm7k %llu speed %.0f%%"
                         " gdhit %lu gdmiss %lu gdwait %lu gdwaitms %.1f gdahead %lu gdwaste %lu skip %.1f%% skipver %lu"
                         " lk %lu l2 %lu fl %lu cw %lu cwd %lu fnpick %lu fnfail %lu tri %lu trifar %lu hid %lu hidrun %lu"
                         " hidinv %lu objfar %lu objask %lu tails %lu wat %lu watnew %lu watno %lu\n",
                         (unsigned long long)s->frames, fps, ms_sh4, ms_aica, ms_rnd, ms_prs, rpct,
                         (unsigned long long)g_recomp_stats.rejects, (unsigned long)s->last_pc, ms_wait,
                         (unsigned long)syncs, (unsigned long)waits, (unsigned long)(linfree / 1024),
                         (unsigned long)(heapfree / 1024), now_s(), excl_ms, sleep_ms,
                         sec_n ? ft_min / tms : 0.0, sec_n ? (double)ft_sum / sec_n / tms : 0.0, ft_max / tms,
                         (unsigned long)ft_worst, (unsigned long)ft_wpc, (double)d_gd / tms / secs,
                         (double)d_syncw / tms / secs, (double)d_qf / tms / secs, (double)d_log / tms / secs, mips,
                         ms_tex, ms_tris, ms_other > 0 ? ms_other : 0.0, (unsigned long)(decodes / secs),
                         (unsigned long)g_tex_evictions, (unsigned long)s->gd_reads, (unsigned long)pvr_c3d_renders(),
                         (unsigned long)s->ta_lists, (unsigned long)s->ta_bytes,
                         (unsigned long long)(aica_stats()->arm_instructions / 1000), spd * 100.0,
                         (unsigned long)(gds.hits - l_gd.hits), (unsigned long)(gds.fsreads - l_gd.fsreads),
                         (unsigned long)(gds.waits - l_gd.waits), (double)(gds.wait_ticks - l_gd.wait_ticks) / tms / secs,
                         (unsigned long)(gds.ahead - l_gd.ahead), (unsigned long)(gds.unused - l_gd.unused),
                         tot_d ? 100.0 * (double)(g_is_stats.skipped - l_skip) / (double)tot_d : 0.0,
                         (unsigned long)(g_is_stats.verifies - l_skipver),
                         (unsigned long)(g_recomp_stats.lookups - l_rs.lookups),
                         (unsigned long)(g_recomp_stats.l2hits - l_rs.l2hits),
                         (unsigned long)(g_recomp_stats.flushes - l_rs.flushes),
                         (unsigned long)(g_recomp_stats.cwrites - l_rs.cwrites),
                         (unsigned long)(g_recomp_stats.cw_dma - l_rs.cw_dma),
                         (unsigned long)(g_func_stats.picks - l_fs.picks), (unsigned long)(g_func_stats.fails - l_fs.fails),
                         (unsigned long)(g_trifar_run - l_trirun + (g_trifar_skipped - l_trifar)),
                         (unsigned long)(g_trifar_skipped - l_trifar), (unsigned long)(g_hidden_left - l_hid),
                         (unsigned long)(g_hidden_ran - l_hidrun), (unsigned long)(g_hidden_inv - l_hidinv),
                         (unsigned long)(g_objfar_left - l_far), (unsigned long)(g_objfar_seen - l_farask),
                         (unsigned long)(g_to_left - l_tails),
                         (unsigned long)(water_answers(&g_water_stats) - water_answers(&l_wat)),
                         (unsigned long)(g_water_stats.made - l_wat.made), (unsigned long)(g_water_stats.declined - l_wat.declined));
            whp_log((u32)s->frames, now_s()); /* where the emulation thread's time went this second (whereprof.c) */
            if (lagstep_mode()) { /* the lag step this second (lagstep.h): gameplay pictures, of them lag pictures */
                static u32 l_lpic, l_lstep, l_lmiss;
                static int l_lwant;
                const LagStats *ls = lagstep_stats();
                /* mode 4: whether the account asks for the step in the next picture (a wish of its lasts one field) */
                const int lw = lagstep_mode() == LAG_CLOCK ? g_lag_clk.want : lagstep_wanted();
                /* a second with nothing to say (the play app's step armed, its policy off or not wishing): no line */
                if (ls->steps != l_lstep || ls->missed != l_lmiss || lw || l_lwant)
                    hwlog_printf("lagps: frame %lu want %d pictures %lu lagpics %lu missed %lu owed_ms %.1f\n",
                                 (unsigned long)s->frames, lw, (unsigned long)(ls->pictures - l_lpic),
                                 (unsigned long)(ls->steps - l_lstep), (unsigned long)(ls->missed - l_lmiss),
                                 1000.0 * (double)g_lag_clk.owed / SYSCLOCK_ARM11); /* mode 4's account; else 0 */
                l_lpic = ls->pictures;
                l_lstep = ls->steps;
                l_lmiss = ls->missed;
                l_lwant = lw;
            }
            /* idle-pass skip (idle_skip.c): share of the second's instructions not run, verifications */
            l_skip = g_is_stats.skipped;
            l_skipver = g_is_stats.verifies;
            l_rs = g_recomp_stats;
            l_fs = g_func_stats;
            l_trirun = g_trifar_run;
            l_trifar = g_trifar_skipped;
            l_hid = g_hidden_left;
            l_hidrun = g_hidden_ran;
            l_hidinv = g_hidden_inv;
            l_far = g_objfar_left;
            l_farask = g_objfar_seen;
            l_tails = g_to_left;
            l_wat = g_water_stats;
            /* audio output (audio_ctl.h): queue depth after the pumps of this
             * second, playback rate (1 = 44.1 kHz; below 1 while the game runs
             * slow), underruns: hard = the DSP ran dry (a cut), soft = ended
             * with a fade; restarts = fade-ins after a refill; stalls = one-frame
             * drops of the queue, rebuilt slowly unless they recur (less than
             * 12 s apart: recurring raises the target; kept = recurring losses
             * rebuilt like slowness) */
            AudioStats aus;
            audio_stats(&aus, 1);
            if (g_snd_rt) { /* the real-time clock: the worker's queue (audio.c) and the sound side's accesses (aica.h) */
                AudioRtStats rs;
                audio_rt_stats(&rs, 1);
                static AicaRtStats l_rt;
                static AicaRtWorkerStats l_rw;
                static u32 l_dma_n, l_dma_f; /* the AICA DMA in one piece (aica.h aica_aram_write_bulk): taken, not taken */
                static u64 l_dma_b;
                const AicaRtStats *r = &g_aica_rt_stats;
                const AicaRtWorkerStats *w = &g_aica_rt_wstats;
                /* chunks queued with under one DSP frame left (audio.c rt_put: a short gap likely); the worker's
                 * pieces (aica.c aica_rt_produce): ms a second inside pieces, the longest piece of the second, pieces
                 * over 3 ms and their ms a second; then the 3D slider (0.00-1.00); then the mixer's channels a sample
                 * (aica.h AicaStats: all, of them quiet, of those lazy), the nibbles a second the lazy ones' owed
                 * decoding took when paid, key-ons a second, and the ARM7's accesses a second at 0x810000 and above
                 * (arm7.h g_arm7_far: the sound driver's walk after a refused program change). Log only (the
                 * worker's counters, read without a lock). */
                static u32 l_busy, l_stalls, l_stallt, l_far;
                const u32 busy = __atomic_load_n(&g_aica_rt_wstats.busy_ticks, __ATOMIC_RELAXED);
                const u32 stalls = __atomic_load_n(&g_aica_rt_wstats.stalls, __ATOMIC_RELAXED);
                const u32 stallt = __atomic_load_n(&g_aica_rt_wstats.stall_ticks, __ATOMIC_RELAXED);
                const u32 pmax = __atomic_exchange_n(&g_aica_rt_wstats.piece_max_ticks, 0u, __ATOMIC_RELAXED);
                const u32 far_n = __atomic_load_n(&g_arm7_far, __ATOMIC_RELAXED);
                static AicaStats l_as; /* the mixer's counters at the last line */
                const AicaStats *as = aica_stats();
                const double mixn = as->samples > l_as.samples ? (double)(as->samples - l_as.samples) : 1.0;
                /* a sound driver that runs its whole budget (128 instructions a sample) for a whole second is stuck
                 * in a loop: its pc, lr and r2 once, so that one log names the loop */
                static int l_stuck_said;
                if (!l_stuck_said && as->samples - l_as.samples > 22050u &&
                    as->arm_instructions - l_as.arm_instructions >= (as->samples - l_as.samples) * 127u) {
                    l_stuck_said = 1;
                    hwlog_printf("sound: driver stuck? frame %llu: %.1f ARM7 instructions a sample, pc %08lX lr %08lX r2 %08lX\n",
                                 (unsigned long long)s->frames,
                                 (double)(as->arm_instructions - l_as.arm_instructions) / mixn,
                                 (unsigned long)g_arm.r[15], (unsigned long)g_arm.r[14], (unsigned long)g_arm.r[2]);
                }
                hwlog_printf("aud: frame %llu clock real queued %.0f ms/s depth %.0f-%.0f ms target %.0f underruns %lu holds %lu"
                             " fadeins %lu muted %lu reads %lu own %lu other %lu regs %lu waits %lu waitms %.1f qfull %lu"
                             " gain %d limited %lu peak %.1f dB dma %lu dmakb %lu dmafall %lu"
                             " late %lu busy %.0f piecemax %.1f stalls %lu stallms %.0f slider3d %.2f"
                             " ch %.1f quiet %.1f lazy %.1f paid %.0f keyons %lu far %lu dspfr %.0f/s dspdrop %lu\n",
                             (unsigned long long)s->frames, (double)rs.frames / 44.1 / secs, (double)rs.depth_min_ms,
                             (double)rs.depth_max_ms, (double)rs.target_ms, (unsigned long)rs.underruns,
                             (unsigned long)(w->holds - l_rw.holds), (unsigned long)(w->starts - l_rw.starts),
                             (unsigned long)(r->stale_entries - l_rt.stale_entries),
                             (unsigned long)(r->win_reads - l_rt.win_reads), (unsigned long)(r->win_own - l_rt.win_own),
                             (unsigned long)(r->other_reads - l_rt.other_reads), (unsigned long)(r->reg_access - l_rt.reg_access),
                             (unsigned long)(r->hold_waits - l_rt.hold_waits),
                             (double)(r->hold_wait_ticks - l_rt.hold_wait_ticks) / tms, (unsigned long)(r->qfull - l_rt.qfull),
                             rs.gain_db, (unsigned long)rs.limited, (double)rs.peak_db,
                             (unsigned long)(g_aica_bulk_n - l_dma_n), (unsigned long)((g_aica_bulk_bytes - l_dma_b) >> 10),
                             (unsigned long)(g_aica_bulk_fall - l_dma_f), (unsigned long)rs.late,
                             (double)(u32)(busy - l_busy) / tms / secs, (double)pmax / tms,
                             (unsigned long)(stalls - l_stalls), (double)(u32)(stallt - l_stallt) / tms / secs,
                             (double)osGet3DSliderState(),
                             (double)(as->channel_samples - l_as.channel_samples) / mixn,
                             (double)(as->quiet_samples - l_as.quiet_samples) / mixn,
                             (double)(as->lazy_samples - l_as.lazy_samples) / mixn,
                             (double)(as->lazy_decoded - l_as.lazy_decoded) / secs,
                             (unsigned long)(as->key_ons - l_as.key_ons), (unsigned long)(far_n - l_far),
                             (double)aus.dsp_frames / secs, (unsigned long)aus.dsp_dropped);
                l_as = *as;
                l_far = far_n;
                l_busy = busy;
                l_stalls = stalls;
                l_stallt = stallt;
                l_rt = *r;
                l_rw = *w;
                l_dma_n = g_aica_bulk_n; l_dma_b = g_aica_bulk_bytes; l_dma_f = g_aica_bulk_fall;
            } else
            if (audio)
                hwlog_printf("aud: frame %llu state %d depth %.0f ms (%.0f-%.0f) target %.0f rate %.4f (%.4f-%.4f) dev %.2f%%"
                             " hard %lu soft %lu restarts %lu drops %lu stalls %lu recurring %lu kept %lu"
                             " gain %d limited %lu peak %.1f dB dspfr %.0f/s dspdrop %lu\n",
                             (unsigned long long)s->frames, aus.state, (double)aus.depth_ms, (double)aus.depth_min_ms,
                             (double)aus.depth_max_ms, (double)aus.target_ms, (double)aus.rate, (double)aus.rate_min,
                             (double)aus.rate_max, (double)aus.dev_pct, (unsigned long)aus.hard, (unsigned long)aus.soft,
                             (unsigned long)aus.restarts, (unsigned long)aus.drops, (unsigned long)aus.steps,
                             (unsigned long)aus.recur, (unsigned long)aus.kept, aus.gain_db, (unsigned long)aus.limited,
                             (double)aus.peak_db, (double)aus.dsp_frames / secs, (unsigned long)aus.dsp_dropped);
            if (RUNDIRS) {
                double t = now_s();
                const AicaStats *as = aica_stats();
                u32 qw, qr, pk;
#if AICA_BULK
                static u32 l_sdma_n, l_sdma_f;
                static u64 l_sdma_b;
#endif
                aica_debug_queue(&qw, &qr, &pk);
                hwlog_printf("snd: frame %lu t %.3f worker_core %d busy %.0f naps %lu kicks %lu syncs %lu waits %lu waitms %.1f"
                             " qfull %lu qfullms %.1f qmax %lu late %lu sh4irqs %lu mix %d play %d ringdrops %lu under %lu"
                             " soft %lu depthmin_ms %.0f out %lu dspfr %lu dspdrop %lu queue %lu\n",
                             (unsigned long)fr, t, aica_core, (double)(wt - l_worker) / tms / secs,
                             (unsigned long)(g_aica_naps - l_naps), (unsigned long)(g_aica_kicks - l_kicks),
                             (unsigned long)syncs, (unsigned long)waits, (double)d_syncw / tms, (unsigned long)(g_aica_qfull - l_qfn),
                             (double)d_qf / tms, (unsigned long)g_aica_qmax, (unsigned long)(as->late_irqs - l_late),
                             (unsigned long)(as->sh4_irqs - l_irqs), g_aica_mix, audio && speed >= 0.5f,
                             (unsigned long)(g_aica_ring_drops - l_drops), (unsigned long)aus.hard, (unsigned long)aus.soft,
                             (double)aus.depth_min_ms, (unsigned long)aus.frames_out, (unsigned long)aus.dsp_frames,
                             (unsigned long)aus.dsp_dropped, (unsigned long)(qw - qr));
#if AICA_BULK
                /* the AICA DMA in one piece (aica.h aica_aram_write_bulk; config aica_bulk): transfers taken, KB, not taken */
                hwlog_printf("sdma: frame %lu bulk %d dma %lu dmakb %lu dmafall %lu\n", (unsigned long)fr, g_aica_bulk,
                             (unsigned long)(g_aica_bulk_n - l_sdma_n), (unsigned long)((g_aica_bulk_bytes - l_sdma_b) >> 10),
                             (unsigned long)(g_aica_bulk_fall - l_sdma_f));
                l_sdma_n = g_aica_bulk_n; l_sdma_b = g_aica_bulk_bytes; l_sdma_f = g_aica_bulk_fall;
#endif
                g_aica_qmax = 0;
                /* fsreads, seeks: the main thread's own reads; the rest: read-ahead (hle.h GdStats) */
                hwlog_printf("disc: frame %lu t %.3f calls %lu fsreads %lu sectors %lu kb %lu ms %.1f maxms %.1f seeks %lu errors %lu"
                             " hits %lu waits %lu waitms %.1f ahead %lu unused %lu cancels %lu busyms %.1f core %d kept %lu keptsec %lu\n",
                             (unsigned long)fr, t, (unsigned long)(gds.calls - l_gd.calls), (unsigned long)(gds.fsreads - l_gd.fsreads),
                             (unsigned long)(gds.sectors - l_gd.sectors), (unsigned long)((gds.sectors - l_gd.sectors) * 2),
                             (double)d_gd / tms, (double)gds.max_ticks / tms, (unsigned long)(gds.seeks - l_gd.seeks),
                             (unsigned long)gds.errors, (unsigned long)(gds.hits - l_gd.hits), (unsigned long)(gds.waits - l_gd.waits),
                             (double)(gds.wait_ticks - l_gd.wait_ticks) / tms, (unsigned long)(gds.ahead - l_gd.ahead),
                             (unsigned long)(gds.unused - l_gd.unused), (unsigned long)(gds.cancels - l_gd.cancels),
                             (double)(gds.busy_ticks - l_gd.busy_ticks) / tms, disc_core,
                             (unsigned long)(gds.kept - l_gd.kept), (unsigned long)(gds.kept_sectors - l_gd.kept_sectors));
                u32 tab, tvert, tfail, tdrop;
                ta_mem_stats(&tab, &tvert, &tfail, &tdrop);
                C3dStats cs;
                pvr_c3d_stats(&cs, 1);
                /* ta: TA capture memory in the heap (polygons and indices; the
                 * vertex arrays are linear memory: vertlin, with the pooled
                 * and deferred ones; tavert: the TA's share) */
                u32 ta_heap = tab - tvert;
                hwlog_printf("mem: frame %lu t %.3f linfree %luK linmin %luK heapfree %luK heapmin %luK heapused %luK vramfree %luK"
                             " ta %luK tafail %lu tadrop %lu texslots %lu texK %lu texfail %lu evict %lu dec %lu deferred %lu"
                             " tavert %luK vertlin %luK vertlinmax %luK vleaks %lu\n",
                             (unsigned long)fr, t, (unsigned long)(linfree >> 10), (unsigned long)(linmin >> 10),
                             (unsigned long)(heapfree >> 10), (unsigned long)(heapmin >> 10), (unsigned long)(hw_heap_used() >> 10),
                             (unsigned long)(vramSpaceFree() >> 10), (unsigned long)(ta_heap >> 10), (unsigned long)tfail,
                             (unsigned long)tdrop, (unsigned long)cs.tex_valid, (unsigned long)cs.tex_kb,
                             (unsigned long)cs.tex_fail, (unsigned long)g_tex_evictions, (unsigned long)decodes,
                             (unsigned long)cs.tex_deferred, (unsigned long)(tvert >> 10), (unsigned long)cs.vert_kb,
                             (unsigned long)cs.vert_kb_max, (unsigned long)cs.vert_leaks);
                hwlog_printf("gpu: frame %lu t %.3f draw_avg %.2f draw_max %.2f cmdbuf_max %.0f verts_max %lu batches_max %lu"
                             " dropped %lu presents %lu fbframes %lu held %lu flips %lu fdrops %lu flate %lu lat %lu/%lu"
                             " early %lu ready %lu nojob %lu nochip %lu swap %.2f/%lu%s%s\n",
                             (unsigned long)fr, t, cs.presents ? cs.draw_ms_sum / cs.presents : 0.0f, cs.draw_ms_max,
                             cs.cmdbuf_max * 100.0f, (unsigned long)cs.verts_max, (unsigned long)cs.batches_max,
                             (unsigned long)cs.dropped, (unsigned long)cs.presents, (unsigned long)cs.fb_frames,
                             (unsigned long)cs.frames_held, (unsigned long)cs.flips, (unsigned long)cs.flip_drops,
                             (unsigned long)cs.flip_late, (unsigned long)cs.lat_sum, (unsigned long)cs.lat_n,
                             (unsigned long)cs.early, (unsigned long)cs.early_ready, (unsigned long)cs.early_nojob,
                             (unsigned long)cs.early_nochip, cs.swap_n ? cs.swap_ms_sum / (float)cs.swap_n : 0.0f,
                             (unsigned long)cs.swap_n,
#if HWTEST
                             " ", pvr_c3d_ab_state()); /* the GPU A/B knob state (gpu_ab=1: the knob on this second) */
#else
                             "", "");
#endif
                if (cs.s3d_presents || cs.s3d_pairs) /* stereo 3D: the second's pair frames, their own GPU time (both
                                                      * eyes), and the emulation thread's time per eye (us a pair) */
                    hwlog_printf("gpu3d: frame %lu t %.3f pairs %lu of %lu px %.2f draw_avg %.2f draw_max %.2f "
                                 "drawn %lu cpu_left_us %.0f cpu_right_us %.0f list %d\n",
                                 (unsigned long)fr, t, (unsigned long)cs.s3d_presents, (unsigned long)cs.presents,
                                 (double)cs.s3d_px,
                                 (double)(cs.s3d_presents ? cs.s3d_ms_sum / cs.s3d_presents : 0.0f),
                                 (double)cs.s3d_ms_max, (unsigned long)cs.s3d_pairs,
                                 (double)(cs.s3d_pairs ? cs.s3d_us_left / cs.s3d_pairs : 0.0f),
                                 (double)(cs.s3d_pairs ? cs.s3d_us_right / cs.s3d_pairs : 0.0f), g_cfg.stereo_list);
                pvr_c3d_s3d_line((unsigned long)fr, t); /* stereo 3D: the look and the cut (s3d2:) */
#ifdef SA_STAMPS
                if (g_sfield_clock) { /* the logic/draw stamps, per second (the per-field detail is in frames.csv) */
                    const double nf = g_stsec.fields ? (double)g_stsec.fields : 1.0;
                    const double cost = (double)g_stsec.reads * g_stamp_tick_cost;
                    hwlog_printf("stamp: frame %lu t %.3f fields %lu | ms/s run %.1f adv %.1f fix %.1f | per field ms run %.3f adv %.3f fix %.3f"
                                 " | calls run %.2f adv %.2f events %.1f dropped %lu | spin passes per field frame %.2f step %.2f render %.2f"
                                 " other %.2f | startrender %lu handler %.3f ms | level's task %lu calls %.3f ms each | clock reads %.1f"
                                 " a field, %.3f ms/s = %.3f%% of the emulation\n",
                                 (unsigned long)fr, t, (unsigned long)g_stsec.fields, g_stsec.run / tms / secs, g_stsec.adv / tms / secs,
                                 g_stsec.fix / tms / secs, g_stsec.run / tms / nf, g_stsec.adv / tms / nf, g_stsec.fix / tms / nf,
                                 g_stsec.nrun / nf, g_stsec.nadv / nf, g_stsec.ev / nf, (unsigned long)g_stsec.drop, g_stsec.pass_f / nf,
                                 g_stsec.pass_s / nf, g_stsec.pass_k / nf, g_stsec.pass_o / nf, (unsigned long)g_stsec.sr,
                                 g_stsec.sr ? g_stsec.sr_ticks / tms / (double)g_stsec.sr : 0.0, (unsigned long)g_stsec.nlvl,
                                 g_stsec.nlvl ? g_stsec.lvl / tms / (double)g_stsec.nlvl : 0.0, g_stsec.reads / nf,
                                 cost / tms / secs, (emu_total - l_emu) ? 100.0 * cost / (double)(emu_total - l_emu) : 0.0);
                    memset(&g_stsec, 0, sizeof g_stsec);
                }
#endif
#if HWTEST
                hw_pmuph_log(fr); /* before the pair rotates */
                hw_swait_log(fr); /* every 10 s: the sound waits' histogram */
#endif
                hw_pmu_next_set(fr);
                if (++bat_sec >= 60) { bat_sec = 0; hw_battery_line(fr); }
            } else { /* the play app (one log.txt): where the game is and the CPU counters, once a second
                      * (a few RAM reads and the counter reads; hw_pmu_next_set returns at once without them) */
#if !LOG_ALWAYS
                if (g_cfg.log) /* the line is its only reader */
#endif
                pos_line(fr);
                hw_pmu_next_set(fr);
            }
            pvr_c3d_job_line((unsigned long)fr, now_s()); /* the render job: the room its core has left (rjob: frame) */
            l_sh4 = g_prof_sh4; l_aica = g_prof_aica; l_rnd = g_c3d_render_ticks; l_prs = g_c3d_present_ticks;
            l_flip = g_c3d_flip_ticks; l_wait = g_c3d_wait_ticks; l_tex = g_rt_tex; l_tris = g_rt_tris; l_emu = emu_total; l_syncw = g_aica_wait_ticks;
            l_qf = g_aica_qfull_ticks; l_qfp = g_aica_qfull_post_ticks; l_log = logx_total; l_worker = wt;
            l_insns = g_recomp_stats.insns; l_total = s->instructions; l_excl = g_sum_excl; l_sleep = g_sum_sleep;
            l_decodes = g_tex_decodes; l_syncs = g_aica_syncs; l_waits = g_aica_sync_waits; l_naps = g_aica_naps;
            l_kicks = g_aica_kicks; l_qfn = g_aica_qfull; l_drops = g_aica_ring_drops; l_late = aica_stats()->late_irqs;
            l_irqs = aica_stats()->sh4_irqs; l_gd = gds;
            ft_min = 0xFFFFFFFFu; ft_max = 0; ft_sum = 0; sec_n = 0;
            speed = (float)spd;
            instr_last = s->instructions;
            emu_last = s->emu_cycles;
            t_last = now;
            frames_since = 0;
            renders_since = 0;
            /* The guard gaps (hwsys.c): the one after the emulated RAM changed by a guest access past its end, the one
             * below the main stack (offset 4096 on) by a stack that overflowed. The run stops. */
            guard_off = hw_guard_check();
            if (guard_off >= 0) {
                hwlog_printf("error: %s into the guard gap (offset %d)\n", guard_off < (int)HW_GUARD_BYTES ? "RAM-end overrun" : "main stack overflow", guard_off);
                hwlog_flush();
            }
            g_hw_phase = ph;
            HW_WH(WH_OTH);
            g_hw_excl += svcGetSystemTick() - sx0;
            if (guard_off >= 0) { end_reason = "guard"; break; }
        }
        /* ---- SD flush (between frames, excluded) ---- */
        if (svcGetSystemTick() - l_flush_t >= (u64)g_cfg.flush_s * SYSCLOCK_ARM11 || hwlog_wants_flush() ||
            g_apt_events != l_apt_flush) {
            hwlog_flush();
            l_flush_t = svcGetSystemTick();
            l_apt_flush = g_apt_events;
        }
        if (g_flushes != l_flushes) { flags_next |= F_FLUSH; l_flushes = g_flushes; }
        vmu_sd_frame(fr); /* saves (VMU file) between frames, excluded */
#if SETTINGS_ON
        sound_output_keep(fr); /* the same for the game's own Sound Output */
#endif

        /* ---- screenshots: captured at the next present ---- */
        if (RUNDIRS && !shot_pending) {
            const char *suffix = NULL;
            int due = (g_cfg.shot_every > 0 && fr % (u32)g_cfg.shot_every == 0) || mark;
            for (int i = 0; i < g_cfg.shot_nranges && !due; i++) due = fr >= g_cfg.shot_from[i] && fr <= g_cfg.shot_to[i];
            if (mark) suffix = "mark";
            if (due) {
                pvr_c3d_request_shot();
                shot_pending = 1;
                shot_req_frame = fr;
                shot_req_suffix = suffix;
            }
        }

        /* ---- end of the replay ---- */
        if (HWTEST && g_stop_at && fr >= g_stop_at) { end_reason = "done"; done = 1; break; }
    }

    /* ---- end of run ---- */
    g_hw_phase = done ? PH_DONE : PH_EXIT;
    vmu_sd_flush(g_hw_frame, 0, 1); /* a finished save only: one cut short is logged, not written */
#if SETTINGS_ON
    sound_output_keep(g_hw_frame); /* a choice made in the last field */
    update_pause(); /* update.txt, if an answer that came in play changed it; the worker is left alone (hwsys.c's
                       __libctru_exit keeps its memory mapped until the process ends) */
#endif
    if (shot_pending) { pvr_c3d_present(1); write_shot_if_ready(g_hw_frame, shot_req_frame, shot_req_suffix); }
    /* stereo 3D: the guard's "trying" taken back (or made "ok") before any screen says it is safe to power off (DONE,
     * or the memory guard's stop); the exit's call (pvr_c3d_exit) then finds nothing to do */
    pvr_c3d_stereo_withdraw();
#if HWTEST
    int chip_stopped = 0; /* by the early depth probe */
#endif
    u32 fps60_bad = 0; /* a replay: the 60 fps option's switches made elsewhere or not made (host: datarun_close) */
    u32 lag_bad = 0;   /* a replay: the lag step's decision lines made elsewhere or not made */
    {
        double t = now_s(), work = (double)(g_sum_wall - g_sum_excl - g_sum_sleep) / SYSCLOCK_ARM11;
        if (replaying && (g_rl.npoke || g_rl.narr)) /* a session with warps: the host runner's verdict parts */
            hwlog_printf("replay: frame %lu %lu of %lu hash lines checked, %lu pokes (%lu bad), %lu arrivals (%lu bad),"
                         " %lu pokes and %lu arrivals after the end, first bad %lu\n",
                         (unsigned long)g_hw_frame, (unsigned long)(g_hash_ok + g_hash_bad), (unsigned long)g_rl.nhash,
                         (unsigned long)(g_rl.poke_ok + g_rl.poke_bad), (unsigned long)g_rl.poke_bad,
                         (unsigned long)(g_rl.arr_ok + g_rl.arr_bad), (unsigned long)g_rl.arr_bad,
                         (unsigned long)replog_pokes_after(&g_rl, g_hw_frame), (unsigned long)replog_arrivals_after(&g_rl, g_hw_frame),
                         (unsigned long)g_rl.first_bad);
        if (fps60_mode()) { /* the 60 fps option's switches (a replay: checked against the session's) */
            const Fps60Stats *fs = fps60_stats();
            u32 after = replaying ? replog_fps60_switches_after(&g_rl, g_hw_frame) : 0;
            u32 missing = replaying ? g_rl.nfsw - g_rl.ifsw - after : 0;
            fps60_bad = replaying ? g_rl.fsw_bad + missing : 0;
            hwlog_printf("fps60: end frame %lu mode %d to60 %lu to30 %lu lost %lu wants %lu patched %lu unpatched %lu"
                         " replay_switches %lu bad %lu missing %lu after_end %lu\n",
                         (unsigned long)g_hw_frame, fps60_mode(), (unsigned long)fs->to60, (unsigned long)fs->to30,
                         (unsigned long)fs->lost, (unsigned long)fs->wants, (unsigned long)fs->patched,
                         (unsigned long)fs->unpatched, (unsigned long)(g_rl.fsw_ok + g_rl.fsw_bad),
                         (unsigned long)g_rl.fsw_bad, (unsigned long)missing, (unsigned long)after);
        }
        if (lagstep_mode() || (replaying && g_rl.have_lag)) { /* the lag step (a replay: its decision lines checked) */
            const LagStats *ls = lagstep_stats();
            u32 after = replaying ? replog_lag_switches_after(&g_rl, g_hw_frame) : 0;
            u32 missing = replaying ? g_rl.nlsw - g_rl.ilsw - after : 0;
            lag_bad = replaying ? g_rl.lsw_bad + missing : 0;
            if (lagstep_mode() == LAG_CLOCK && !replaying)
                hwlog_printf("sys: lag clock end: cleared %lu times, %lu pictures over the most one may count for\n",
                             (unsigned long)g_lag_clk.clears, (unsigned long)g_lag_clk.hitches);
            hwlog_printf("lag: end frame %lu mode %d pictures %lu steps %lu twin %lu fired %lu missed %lu natural %lu"
                         " runs %lu wants %lu replay_lines %lu bad %lu missing %lu after_end %lu\n",
                         (unsigned long)g_hw_frame, lagstep_mode(), (unsigned long)ls->pictures,
                         (unsigned long)ls->steps, (unsigned long)ls->twin, (unsigned long)ls->fired,
                         (unsigned long)ls->missed,
                         (unsigned long)ls->natural, (unsigned long)ls->runs, (unsigned long)ls->wants,
                         (unsigned long)(g_rl.lsw_ok + g_rl.lsw_bad), (unsigned long)g_rl.lsw_bad,
                         (unsigned long)missing, (unsigned long)after);
        }
        /* the function tier over the whole run: picks = front-cache lookups that gave a function, fails = lookups whose
         * members did not all match (function entries themselves are not counted on the 3DS: no counter in the hot path) */
        hwlog_printf("functier: end frame %lu config %d active %u of %u picks %llu fails %llu\n", (unsigned long)g_hw_frame,
                     g_cfg.functier, (unsigned)recomp_func_active(), (unsigned)g_recomp_func_count,
                     (unsigned long long)g_func_stats.picks, (unsigned long long)g_func_stats.fails);
        if (g_whole_row_count) { /* the whole functions (core whole.h) */
            char line[200];
            if (whole_say(line, sizeof line)) hwlog_printf("%s\n", line);
        }
        if (g_fast) fast_report(fast_log_line); /* the fast runtime's counters (fast.h) */
        /* core sh4.h cpu_lost_field; the host runner prints the same line */
        hwlog_printf("cpu: lost fields %lu, illegal instructions outside main RAM %lu\n",
                     (unsigned long)cpu_lost_fields(), (unsigned long)g_illegal_out);
        pvr_c3d_stereo_end_line(); /* stereo 3D: the run's s3d: end line */
#if HWTEST
        pvr_c3d_s3d_entries_line(); /* both hardware tests: the 3D entry points' counts, the top command words' summary */
#endif
        /* vmuclock: the VMU's clock reads (core vmu.h: a replay difference across the clock change may come from them) */
        hwlog_printf("end: frame %lu t %.3f work %.3f excl %.3f sleep %.3f avgfps %.2f hashes %lu/%lu bad %lu pokes %lu"
                     " pokesbad %lu arrivals %lu arrivalsbad %lu fps60bad %lu vmuclock %lu reason %s\n",
                     (unsigned long)g_hw_frame, t, work, (double)g_sum_excl / SYSCLOCK_ARM11,
                     (double)g_sum_sleep / SYSCLOCK_ARM11, work > 0 ? g_hw_frame / work : 0.0,
                     (unsigned long)g_hash_ok, (unsigned long)(g_hash_ok + g_hash_bad), (unsigned long)g_hash_bad,
                     (unsigned long)(g_rl.poke_ok + g_rl.poke_bad), (unsigned long)g_rl.poke_bad,
                     (unsigned long)(g_rl.arr_ok + g_rl.arr_bad), (unsigned long)g_rl.arr_bad, (unsigned long)fps60_bad,
                     (unsigned long)vmu_clock_reads(), end_reason);
        if (g_replog_image_differs && g_hash_bad) /* replog.c game_compare: the reason, in plain words */
            hwlog_printf("replay: the checkpoints differ because the start-up image on the card is not the one this "
                         "recording was made on\n");
        hwlog_printf("c3d: end mips %d: %lu mip-mapped decodes with %llu lower-level texels, %lu decodes in all\n", g_cfg.mips,
                     (unsigned long)g_tex_mip_decodes, (unsigned long long)g_tex_mip_texels, (unsigned long)g_tex_decodes);
        if (BENCH_FRAMES) bench_frames_line(g_hw_frame);
#if HWTEST
        if (done && g_cfg.earlydepth) { /* the early depth probe, last: whatever it does, the run's log is on the card */
            hwlog_flush_all();
            console_restore();
            shout(0, "The run is over. Now the early depth\nprobe: the top screen shows test\npictures for about a minute. Wait for\n"
                     "DONE. If nothing new comes for a whole\nminute, hold POWER until it is off.\n\n");
            chip_stopped = pvr_c3d_early_depth(early_say) < 0;
        }
#endif
        if (done) hwlog_printf("DONE - safe to power off\n");
        hwlog_flush_all(); /* on the card before the screen says DONE */
    }
    if (done) {
#if HWTEST
        if (chip_stopped) consoleClear(); /* the console is there already, and console_restore waits for the chip */
        else
#endif
        console_restore(); /* the bottom screen is the console again, cleared */
        shout(32, "DONE - safe to power off\n\n");
        shout(0, "Frame %lu, hashes ok %lu bad %lu\n", (unsigned long)g_hw_frame, (unsigned long)g_hash_ok,
              (unsigned long)g_hash_bad);
        if (replaying && fps60_mode())
            shout(0, "60 fps switches %lu, bad or missing %lu\n", (unsigned long)(g_rl.fsw_ok + g_rl.fsw_bad),
                  (unsigned long)fps60_bad);
        if (replaying && g_rl.have_lag)
            shout(0, "Keep game speed lines %lu, bad or missing %lu\n", (unsigned long)(g_rl.lsw_ok + g_rl.lsw_bad),
                  (unsigned long)lag_bad);
        if (g_rl.npoke || g_rl.narr)
            shout(0, "Warp pokes %lu bad %lu, arrivals %lu bad %lu\n", (unsigned long)(g_rl.poke_ok + g_rl.poke_bad),
                  (unsigned long)g_rl.poke_bad, (unsigned long)(g_rl.arr_ok + g_rl.arr_bad), (unsigned long)g_rl.arr_bad);
        shout(0, "Logs: sdmc:%s\n\n", hwlog_dir());
        /* After a crash only this app's Luma dump is wanted: Luma numbers its dumps of every title in one folder, and
         * the file time of ours is the crash's (its run folder's crash.txt). 40 columns a line. */
        shout(0, "Copy this run folder to the PC (or all\nof sdmc:%s).\nAfter a crash, copy this app's Luma\n"
                 "dump too: the crash_dump_*.dmp of that\ntime in sdmc:/luma/dumps/arm11/, not\nthe whole folder.\n\n",
              RUN_BASE);
#if HWTEST
        if (chip_stopped) { /* HOME and START need the chip too */
            shout(31, "The early depth probe has stopped the\ngraphics chip (the log says where). Hold\nPOWER until the console is off.\n");
            hwlog_flush_all();
            static char regs[720];
            pvr_c3d_gpu_regs(regs, sizeof regs); /* last: it may block while the chip is stuck */
            hwlog_printf("gpu: %s", regs);
            hwlog_flush_all();
            for (;;) svcSleepThread(1000000000LL);
        }
#endif
        shout(0, "START exits.\n");
        hwlog_flush_all();
        while (aptMainLoop()) {
            hidScanInput();
            if (hidKeysDown() & KEY_START) break;
            gfxFlushBuffers();
            gspWaitForVBlank();
        }
    }
    if (guard_off >= 0) { /* a fatal error: shown whatever config console says */
        console_restore();
        shout(31, "Stopped: a memory guard changed\n(offset %d): a main stack overflow or\na RAM-end overrun.%s\n\n", guard_off,
              g_cfg.log ? " See the log." : "");
        shout(0, "START exits.\n");
        hwlog_flush_all();
        while (aptMainLoop()) {
            hidScanInput();
            if (hidKeysDown() & KEY_START) break;
            gfxFlushBuffers();
            gspWaitForVBlank();
        }
    }

    /* ---- exit: stop threads, then tear down, log closed last ---- */
    g_hw_phase = PH_EXIT;
    hwlog_printf("exit: reason %s frame %lu\n", end_reason, (unsigned long)g_hw_frame);
    stop_movie_worker(movie_th); /* no picture may land after this */
    if (aica_th) {
        aica_stop_worker();
        Result jr = threadJoin(aica_th, 2000000000ULL);
        if (R_FAILED(jr)) hwlog_printf("exit: sound worker join rc %08lX\n", (unsigned long)jr);
        else threadFree(aica_th);
    }
    if (disc_th) {
        gd_async_stop(); /* a read in flight finishes first */
        Result jr = threadJoin(disc_th, 2000000000ULL);
        if (R_FAILED(jr)) hwlog_printf("exit: disc worker join rc %08lX\n", (unsigned long)jr);
        else {
            threadFree(disc_th);
            gd_async_close();
        }
    }
    whp_stop();
    pad_stop();
    hw_watchdog_stop();
    aptUnhook(&g_apt_cookie);
    audio_exit();
    pvr_c3d_exit();
    hwlog_printf("exit: done\n");
    hwlog_close();
    gfxExit();
    return 0;
}

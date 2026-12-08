/* Boot-time memory layout, configuration file, system information, boot
 * probes and ARM11 performance counters (see hw.h). */
#include "hw.h"
#include "fastapp.h"
#include "settings.h"

#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "core/hw/hle.h"
#include "core/hw/mem.h"
#include "core/natives/game_native.h" /* WCF_BUILT (walkcf) */
#include "core/natives/ninja_native.h" /* g_draw_skip (the draw_skip line); NJD_DEFAULT, NJD_BUILT (njdraw) */
#include "core/recomp.h"
#include "core/sound/aica.h" /* g_aica_wait_note (the hardware test's swait: lines) */
#include "core/video/drawglue.h"

/* ---- memory layout (runs before main) ------------------------------------------
 *
 * libctru's default split cannot work here: the program image is large (with
 * the whole game's recompiled tables about 48 MiB of text and rodata), the
 * emulated main RAM takes another 16 MiB, and the old
 * fixed 48 MiB linear heap left about 2 MiB of malloc in the Old 3DS 96 MB
 * mode (and crashed before main in 64 MB mode). The heap allocation starts
 * with the 16 MiB main RAM at a fixed address (mem.h MEM_RAM_ADDR_3DS; it
 * was .bss until the image outgrew the code region, which ends at
 * 0x04000000), then the newlib heap gets a fixed
 * SA_HEAP_MB (8 MB VRAM + 2 MB sound RAM + 2 MB renderer decode scratch + the
 * TA capture contexts + recompiler index + thread stacks) and the linear
 * (GPU) heap everything else: about 28 MiB on the Old 3DS, about 56 MiB on
 * the New 3DS. The TA's vertex arrays (84 bytes per triangle, about 95% of
 * its capture memory) are allocated in linear memory, next to the textures;
 * the heap keeps its polygons and triangle/draw-order indices (~0.3 MB per
 * context at SA's peaks). If even that does not fit (a .3dsx under the Homebrew
 * Launcher on an Old 3DS runs in 64 MB mode), the memory is split in half
 * and main() explains that the CIA is needed, instead of a crash before main. */
#ifndef SA_HEAP_MB
/* New 3DS: spare heap (its linear heap is ample for textures plus the TA
 * vertex arrays). */
#define SA_HEAP_MB 22
#endif
#ifndef SA_HEAP_MB_O3DS
/* Old 3DS 80/96 MB modes: every MB here is a MB less for textures. A
 * play-session replay with heap-allocated vertex arrays needed about 15.5 MB
 * (VRAM 8 + sound RAM 2 + decode scratch 2 + TA capture 3.1 at its peak +
 * recompiler index + stacks) plus TA realloc transients. The vertex arrays in
 * linear memory move ~2.8 MB of that capture (two contexts' vertex arrays at
 * 16384 triangles) plus the realloc transients out of the heap: 16 (about
 * 13 MB needed). Not measured on an Old 3DS; the mem: lines log heapmin and
 * vertlin. */
#define SA_HEAP_MB_O3DS 16
#endif
#ifndef SA_LINEAR_CAP_MB
#define SA_LINEAR_CAP_MB 0 /* default for config linear_cap_mb */
#endif

u32 __ctru_heap_size = 0;
u32 __ctru_linear_heap_size = 0;
bool __ctru_speedup = true; /* libctru re-applies 804 MHz + L2 on every APT wake-up */
extern char *fake_heap_start, *fake_heap_end;
u32 g_mem_remaining, g_mem_memtype, g_mem_short;
u32 g_mem_ram_bytes; /* emulated main RAM at the front of the heap allocation (0 in the short case) */
u32 g_mem_guard_bytes; /* the guard gap after it (hw.h; 0 in the short case) */
_Static_assert(MEM_RAM_ADDR_3DS == OS_HEAP_AREA_BEGIN, "mem.h puts main RAM at the start of the heap area");
_Static_assert((HW_GUARD_BYTES & 0xFFFu) == 0, "the guard gap keeps the heap page-aligned");

/* The fixed-address tables (mem.h "Fixed-address tables", docs/design/fixed-tables.md "Fixed tables and the CPU struct"):
 * the code watch's byte per 32 bytes of RAM, the front cache and the RAM-test table, each its own MEMOP_ALLOC at
 * the address generated code has compiled in. They are far above the RAM + guard + newlib heap allocation
 * (which ends at 0x0A601000 at the most) and apart from each other, so no uncommitted hole costs anything.
 * Each address must be an ARM modified immediate (an 8-bit value rotated right by an even amount): the
 * generated code builds a base with one `mov rN, #imm`. */
#if SA_FIXED_TABLES
#define HW_ARM_ROL_(x, r) (((x) << (r)) | ((x) >> ((32 - (r)) & 31)))
#define HW_ARM_IMM4_(x, r) \
    (HW_ARM_ROL_(x, r) < 256u || HW_ARM_ROL_(x, (r) + 2) < 256u || HW_ARM_ROL_(x, (r) + 4) < 256u || HW_ARM_ROL_(x, (r) + 6) < 256u)
#define HW_ARM_IMM_OK(x) (HW_ARM_IMM4_(x, 0) || HW_ARM_IMM4_(x, 8) || HW_ARM_IMM4_(x, 16) || HW_ARM_IMM4_(x, 24))
_Static_assert(HW_ARM_IMM_OK(MEM_CODE_LINE_ADDR_3DS), "MEM_CODE_LINE_ADDR_3DS is not an ARM immediate");
_Static_assert(HW_ARM_IMM_OK(MEM_FRONT_ADDR_3DS), "MEM_FRONT_ADDR_3DS is not an ARM immediate");
_Static_assert(HW_ARM_IMM_OK(MEM_TOP_ADDR_3DS), "MEM_TOP_ADDR_3DS is not an ARM immediate");
/* g_ram_top: 256 bytes in a page of its own; the fast engine adds the call links' table after it (mem.h
 * MEM_CLINK_OFF_3DS, recomp.h g_recomp_clink_fe) */
#define HW_TOP_PAGE (MEM_CLINK_OFF_3DS + MEM_CLINK_ENTRIES * 16u)
#define HW_TABLES_BYTES (MEM_CODE_LINE_BYTES + MEM_FRONT_BYTES + HW_TOP_PAGE)
typedef struct { u32 addr, bytes; const char *name; } HwFixedTable;
static const HwFixedTable g_fixed_tables[3] = {
    {MEM_CODE_LINE_ADDR_3DS, MEM_CODE_LINE_BYTES, "code_line"},
    {MEM_FRONT_ADDR_3DS, MEM_FRONT_BYTES, "front"},
    {MEM_TOP_ADDR_3DS, HW_TOP_PAGE, "ram_top"},
};
/* the tables lie inside the heap area, beyond the RAM + guard + newlib heap allocation, and do not overlap */
_Static_assert(MEM_CODE_LINE_ADDR_3DS >= OS_HEAP_AREA_BEGIN && MEM_TOP_ADDR_3DS + HW_TOP_PAGE <= OS_HEAP_AREA_END,
               "the fixed tables must lie in the heap area");
_Static_assert(MEM_CODE_LINE_ADDR_3DS + MEM_CODE_LINE_BYTES <= MEM_FRONT_ADDR_3DS &&
               MEM_FRONT_ADDR_3DS + MEM_FRONT_BYTES <= MEM_TOP_ADDR_3DS, "the fixed tables overlap");
_Static_assert(OS_HEAP_AREA_BEGIN + RAM_SIZE + 0x1000u + ((u32)SA_HEAP_MB << 20) <= MEM_CODE_LINE_ADDR_3DS &&
               OS_HEAP_AREA_BEGIN + RAM_SIZE + 0x1000u + ((u32)SA_HEAP_MB_O3DS << 20) <= MEM_CODE_LINE_ADDR_3DS,
               "the newlib heap runs into the fixed tables");
#else
/* -DSA_NO_FIXED_TABLES (mem.h): the tables are arrays in the image, nothing extra is mapped here */
#define HW_TABLES_BYTES 0u
#endif

/* What __system_allocateHeaps needs besides the program image: the emulated RAM, the guard gap, the
 * newlib heap, the fixed tables and at least 8 MiB of linear memory. */
static u32 alloc_need(u32 heap) { return RAM_SIZE + HW_GUARD_BYTES + heap + HW_TABLES_BYTES + (8u << 20); }

void __system_allocateHeaps(void) {
    /* No services, malloc or stdio here: only svc calls and the kernel config page. */
    Handle rl = 0;
    ResourceLimitType t = RESLIMIT_COMMIT;
    s64 lim = 0, cur = 0;
    if (R_FAILED(svcGetResourceLimit(&rl, CUR_PROCESS_HANDLE))) svcBreak(USERBREAK_PANIC);
    svcGetResourceLimitLimitValues(&lim, rl, &t, 1);
    svcGetResourceLimitCurrentValues(&cur, rl, &t, 1);
    svcCloseHandle(rl);
    g_mem_memtype = osGetApplicationMemType();
    u32 rem = (u32)(lim - cur) & ~0xFFFu;
    u32 heap = (u32)(g_mem_memtype >= 1 && g_mem_memtype <= 5 ? SA_HEAP_MB_O3DS : SA_HEAP_MB) << 20;
    /* The emulated main RAM is the first 16 MiB of the heap allocation, at
     * the fixed address mem.h compiles in (MEM_RAM_ADDR_3DS): it left .bss
     * so the program image fits the code region (below 0x04000000). The
     * commit total is what it was with the RAM in .bss (the image is 16 MiB
     * smaller, the heap allocation 16 MiB larger). After the RAM, a 4 KiB
     * guard gap (hw.h), then the newlib heap, whose front initSystem carves
     * into the 32 KiB main stack: a stack that overflows, or a guest access
     * that runs past the end of RAM, lands in the gap's pattern instead of
     * silently in the other (main.c checks it once per second). */
    u32 ram = RAM_SIZE, gap = HW_GUARD_BYTES;
    g_mem_remaining = rem;
    if (rem < alloc_need(heap)) { g_mem_short = 1; ram = 0; gap = 0; heap = (rem / 2) & ~0xFFFu; } /* main() explains, before any RAM use */
    u32 tabs = g_mem_short ? 0 : HW_TABLES_BYTES; /* the fixed tables (below): none in the short case, where main() explains and stops */
    u32 lin = rem - ram - gap - heap - tabs;
    __ctru_heap_size = ram + gap + heap;   /* libctru's exit frees __ctru_heap .. + __ctru_heap_size */
    __ctru_linear_heap_size = lin;
    if (R_FAILED(svcControlMemory(&__ctru_heap, OS_HEAP_AREA_BEGIN, 0, ram + gap + heap, MEMOP_ALLOC,
                                  MEMPERM_READ | MEMPERM_WRITE)))
        svcBreak(USERBREAK_PANIC);
    if (__ctru_heap != MEM_RAM_ADDR_3DS) svcBreak(USERBREAK_PANIC); /* g_ram_arr would point elsewhere */
#if SA_FIXED_TABLES
    if (!g_mem_short) {
        /* the fixed tables, each at the address the generated code has compiled in (the kernel returns the
         * address it mapped: anything else would leave the code reading and writing another place) */
        for (u32 i = 0; i < 3; i++) {
            u32 got = 0;
            if (R_FAILED(svcControlMemory(&got, g_fixed_tables[i].addr, 0, g_fixed_tables[i].bytes, MEMOP_ALLOC,
                                          MEMPERM_READ | MEMPERM_WRITE)) || got != g_fixed_tables[i].addr)
                svcBreak(USERBREAK_PANIC);
        }
        volatile u8 *top = (volatile u8 *)MEM_TOP_ADDR_3DS; /* g_ram_top (mem.h MEM_TOP_RAM): 1 for the top bytes of main RAM */
        for (u32 i = 0; i < MEM_TOP_BYTES; i++) top[i] = (u8)MEM_TOP_RAM(i);
    }
#endif
    if (R_FAILED(svcControlMemory(&__ctru_linear_heap, 0, 0, lin, MEMOP_ALLOC_LINEAR, MEMPERM_READ | MEMPERM_WRITE)))
        svcBreak(USERBREAK_PANIC);
    mappableInit(OS_MAP_AREA_BEGIN, OS_MAP_AREA_END);
    g_mem_ram_bytes = ram;
    g_mem_guard_bytes = gap;
    {   /* the pattern, word by word (no library call this early) */
        volatile u32 *g = (volatile u32 *)(__ctru_heap + ram);
        for (u32 i = 0; i < gap / 4; i++) g[i] = HW_GUARD_FILL * 0x01010101u;
    }
    fake_heap_start = (char *)__ctru_heap + ram + gap; /* initSystem carves the 32 KiB main stack off the front */
    fake_heap_end = fake_heap_start + heap;
}

#if SA_FIXED_TABLES
/* Boot self-check of the fixed tables (mem_init, mem.c): each one is a mapped, read/write block that starts at
 * the address asked for and is big enough, and g_ram_top holds the table. Returns the number of failures. */
int mem_fixed_tables_check(void) {
    int bad = 0;
    for (u32 i = 0; i < 3; i++) {
        MemInfo mi;
        PageInfo pi;
        if (R_FAILED(svcQueryMemory(&mi, &pi, g_fixed_tables[i].addr)) || mi.base_addr != g_fixed_tables[i].addr ||
            mi.size < g_fixed_tables[i].bytes || (mi.perm & (MEMPERM_READ | MEMPERM_WRITE)) != (MEMPERM_READ | MEMPERM_WRITE)) {
            dc_log("mem: fixed table %s at %08X: NOT as asked (base %08X size %X perm %X)\n", g_fixed_tables[i].name,
                   (unsigned)g_fixed_tables[i].addr, (unsigned)mi.base_addr, (unsigned)mi.size, (unsigned)mi.perm);
            bad++;
        }
    }
    const volatile u8 *top = (const volatile u8 *)MEM_TOP_ADDR_3DS;
    for (u32 i = 0; i < MEM_TOP_BYTES; i++)
        if (top[i] != (u8)MEM_TOP_RAM(i)) {
            dc_log("mem: g_ram_top[%02X] = %u, expected %u\n", (unsigned)i, (unsigned)top[i], (unsigned)MEM_TOP_RAM(i));
            bad++;
            break;
        }
    return bad;
}
#endif /* SA_FIXED_TABLES */

int hw_guard_check(void) {
    const volatile u8 *g = (const volatile u8 *)(__ctru_heap + g_mem_ram_bytes);
    for (u32 i = 0; i < g_mem_guard_bytes; i += 4)
        if (*(const volatile u32 *)(g + i) != HW_GUARD_FILL * 0x01010101u) {
            u32 k = i;
            while (g[k] == HW_GUARD_FILL) k++; /* the first changed byte of the word */
            return (int)k;
        }
    return -1;
}

int hw_old3ds_80mb_fits(void) {
    /* 80 MiB of commit in that mode; the image's pages and the 16 KiB initial stack (cia/sarecomp3ds.rsf) are
     * committed before __system_allocateHeaps runs (approximate: TLS and kernel objects are left out). */
    u32 image = (hw_image_size() + 0xFFFu) & ~0xFFFu;
    return image + 0x4000u + alloc_need((u32)SA_HEAP_MB_O3DS << 20) <= (80u << 20);
}

u32 hw_heap_free(void) {
    struct mallinfo mi = mallinfo();
    return (u32)(fake_heap_end - (char *)sbrk(0)) + (u32)mi.fordblks;
}
u32 hw_heap_used(void) { return (u32)mallinfo().uordblks; }

/* Optional cap on the usable linear heap (config linear_cap_mb), so texture
 * eviction behaves the same on every model: the excess is taken by one
 * block allocated before anything else. */
u32 g_linear_ballast;
static void *g_ballast_ptr;
void hw_linear_cap(void) {
    if (g_cfg.linear_cap_mb <= 0 || g_ballast_ptr) return;
    u32 cap = (u32)g_cfg.linear_cap_mb << 20, total = __ctru_linear_heap_size;
    u32 used = total - linearSpaceFree();
    if (used + linearSpaceFree() <= cap) return;
    u32 want = total - cap;
    if (want > linearSpaceFree()) return;
    g_ballast_ptr = linearAlloc(want);
    if (g_ballast_ptr) g_linear_ballast = want;
}

/* ---- configuration --------------------------------------------------------------- */

HwConfig g_cfg;
static int g_cfg_lines, g_cfg_found;
static char g_cfg_unknown[96];
static char g_cfg_ignored[64]; /* keys the apps refuse (listed on the sys: fast config line) */
static char g_cfg_always[24];  /* log=0 / record=0 lines a test build ignores (LOG_ALWAYS; hw_config_log says so) */
static int g_cfg_hash_set;     /* a hash_every= line was read: it wins over the record rule (cfg_log_rules) */
/* Where the log choice came from, for cfg_log_rules and the first-start question (settings.h): the file being
 * read (1 config.txt or a hardware-test run file, 2 settings.txt), the file of the last accepted log= line (0
 * none: log=maybe counts as none), the value of the last accepted record= line (-1 none). */
static int g_cfg_src = 1, g_cfg_log_src, g_cfg_record_line = -1;
static int g_cfg_refused;      /* cfg_key: the line's value (or key) was not accepted */
const char g_flavour_hwsys[] = SA_FLAVOUR;

const char *hw_config_path(void) {
#if HWTEST
    /* the hardware test: test_config.txt when it exists, so a test's runs do not depend on the player's config.txt */
    FILE *f = fopen(DATA_DIR "/test_config.txt", "r");
    if (f) { fclose(f); return DATA_DIR "/test_config.txt"; }
#endif
    return DATA_DIR "/config.txt";
}

int hw_config_found(void) { return g_cfg_found; }

/* the file's own name, for the log and the run selector */
const char *hw_config_name(void) {
    const char *p = hw_config_path(), *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

void hw_config_defaults(void) {
    memset(&g_cfg, 0, sizeof g_cfg);
    g_cfg.fast_audio_clock = -1; /* the app's default (main.c) */
    g_cfg.card = 1;
    /* The play app keeps no log unless the player asks (log=1, the first-start question, the Menu's
     * Settings) or a config asks for a recording (record=1 without a log= line: cfg_log_rules). */
    g_cfg.log = SETTINGS_ON ? 0 : 1;
    g_cfg.record = LOG_ALWAYS; /* a play session's log is no recording unless record=1 (hw.h) */
    g_cfg.sound_core = -1;
    g_cfg.core1_limit = 80;
    g_cfg.frameend_flush = 1; /* the renderer flushes what the GPU reads when it writes it */
    g_cfg.shot_every = HWTEST ? 1500 : 0;
    g_cfg.flush_s = HWTEST ? 2 : 1;
    g_cfg.log_thread = 1;
    g_cfg.stop_at = 0;
    g_cfg.movie_bench = 0;
    g_cfg.movie_decode = 2;
    g_cfg.movie_core = 1;
    g_cfg.linear_cap_mb = SA_LINEAR_CAP_MB;
    g_cfg.hang_s = RUNDIRS ? 20 : 0;
    g_cfg.pmu = -1;
    g_cfg.whereprof = 1; /* the play app too (whereprof.c) */
    g_cfg.probes = HWTEST;
    g_cfg.limiter = -1;
    g_cfg.mix = -1;
    g_cfg.crash_action = 1;
    g_cfg.csv = 1;
    /* A state checkpoint every 3000 fields, so a replay of the session can be checked along the way. Each costs a
     * 106-162 ms freeze on a New 3DS (every ~50 s at full speed), and without the session's inputs it checks
     * nothing: a play session that is not a recording (record=0) has none unless a hash_every= line asks
     * (cfg_log_rules). hash_every=0 turns them off everywhere. */
    g_cfg.hash_every = 3000;
    g_cfg.vbo_tris = 0;
    g_cfg.cmdbuf_kb = 0;
    g_cfg.fbtex16 = -1;
    g_cfg.log_gd = HWTEST ? 100000 : 400;
    g_cfg.home = 1;
    g_cfg.console = 1;
    g_cfg.hud = 0;
    g_cfg.hud_name = 0;
    g_cfg.hud_gauge = 0;
    g_cfg.bottom_bg = 1;
    g_cfg.bottom_dim = 100;
    g_cfg.bottom_progress = 1;
    g_cfg.bottom_names = 1;
    g_cfg.bottom_redraw = 3;
    g_cfg.shot_bottom = 0;
    g_cfg.bottom_rings = 1;
    g_cfg.bottom_fps = 1;
    g_cfg.froggy = 1;
    g_cfg.ssaa = -1;
    g_cfg.text_filter = 1;
    g_cfg.mips = 1;
    g_cfg.mipflat = 1;
    g_cfg.tcut = 1;
    g_cfg.video = 60;
    g_cfg.fps60 = 0;
    g_cfg.keep_speed = 0;      /* hw.h: off by default */
    g_cfg.keep_speed_rule = 3; /* behind (core/fast/lagstep.h LAG_BEHIND) */
    g_cfg.tails_follows = SETTINGS_ON ? 0 : 1; /* hw.h: the play app Off, test builds the game's */
    g_cfg.skip_cutscenes = g_cfg.skip_movies = 1; /* hw.h: On (the design's recommendation) */
    g_cfg.disc_core = -1;
    g_cfg.audio_ms = 0;
    g_cfg.audio_stretch = -1;
    g_cfg.audio_gain_db = 6;
    g_cfg.audio_gate = 0;
    /* The defaults (a config line overrides each). The
     * render build runs as a job on core 2 (render_job), the cache flush is the direct SVC (flush; the renderer's
     * init probe falls back to the GSP IPC by itself). One purpose per core (on the console the
     * main thread's sound waits tripled when the sound worker, the render job, the log writer, the disc read-ahead
     * and the sampler shared core 2): the sound worker goes to core 3 (sound_core auto: core 3,
     * then 2, then 1; start_sound), the render job stays alone on core 2, and the helper threads (log writer, where
     * sampler, bottom-screen picture loader, disc read-ahead through disc_core auto) are on core 1, under
     * the base CPU-time share (CORE1_BASE_PCT, 25%). SSAA is off (ssaa 0: the top target is
     * 240x400, 26 instead of 45 ms of GPU time in the busiest scenes; "ssaa=auto" or 1 turns it back on). */
    g_cfg.render_job = 1;
    g_cfg.ta_defer = 1;
    g_cfg.flush = 1;
    g_cfg.gpu_ab = 0;
    g_cfg.log_core = 1;
    g_cfg.whp_core = 1;
    g_cfg.bg_core = 1;
    g_cfg.ssaa = 0;
    g_cfg.probe = 0;
    g_cfg.aica_bulk = 1; /* see hw.h */
    g_cfg.ta_pld = 1;
    g_cfg.calllink = 1;
    g_cfg.retlink = 1; /* the return links (hw.h) */
    g_cfg.drawglue = 1; /* the draw glue (hw.h) */
    g_cfg.proven_waits = 1; /* the proven waits (hw.h) */
    g_cfg.njdraw = NJD_DEFAULT; /* the draw natives' second pass (hw.h) */
    g_cfg.cwindex = 1;
    g_cfg.walkcf = WCF_BUILT; /* the list walks in closed form (hw.h) */
    g_cfg.tex_hold = 1;
    g_cfg.present = 1;
    g_cfg.shot_nranges = 0;
    g_cfg.tsort = 2;
    g_cfg.tlocal = 2;
    g_cfg.functier = 1;
    g_cfg.buttons = 1;
    g_cfg.aspect = 1;
    g_cfg.disc_check = 1;
#ifdef SA_3D
    g_cfg.stereo = 1; /* stereo 3D (hw.h): the slider decides */
    g_cfg.stereo_depth = 2;
    g_cfg.stereo_force = 0;
    g_cfg.stereo_edge = 0;
    g_cfg.stereo_zc = 50;
    g_cfg.stereo_pop = 0; /* Off: nothing comes out of the screen */
    g_cfg.stereo_flat = 100;
    g_cfg.stereo_glow = 1; /* additive near layers (the sun, its glow, the lens flare's rings) at the sky's depth */
    g_cfg.stereo_list = 1; /* the right eye's batch words: a copy of the left eye's */
    g_cfg.stereo_redraw = 1;
    g_cfg.stereo_drill = 0;
    g_cfg.stereo_retry = 0;
    g_cfg.stereo_look = PVR_S3D_LOOK_DEFAULT_3DS; /* by the kind of scene */
    g_cfg.stereo_split = 1;
    g_cfg.stereo_split_eps = 12; /* PVR_S3D_CUT_EPS, 0.12 px */
    g_cfg.stereo_focus = 0;
    g_cfg.stereo_cursor = 1;
    g_cfg.stereo_window = 100;
    g_cfg.stereo_cullpad = 1;
    pvr_s3d_look_defaults(&g_cfg.stereo_lk);
#endif /* SA_3D */
}

static void cfg_ignored(const char *k) {
    size_t n = strlen(g_cfg_ignored), lk = strlen(k);
    if (n + 1 + lk >= sizeof g_cfg_ignored) return;
    g_cfg_ignored[n] = ' ';
    memcpy(g_cfg_ignored + n + 1, k, lk + 1);
}

static int word_val(const char *v) {
    if (!strcasecmp(v, "auto")) return -1;
    if (!strcasecmp(v, "main") || !strcasecmp(v, "off") || !strcasecmp(v, "no") || !strcasecmp(v, "false")) return 0;
    if (!strcasecmp(v, "on") || !strcasecmp(v, "yes") || !strcasecmp(v, "true")) return 1;
    if (!strcasecmp(v, "errf")) return 0;
    if (!strcasecmp(v, "break")) return 1;
    if (!strcasecmp(v, "exit")) return 2;
    return (int)strtol(v, NULL, 0);
}

/* hud=: bottom (also auto, on, yes, true), top, off (also no, false, 0);
 * -1 for anything else (logged as unknown, the default stays). */
static int hud_val(const char *v) {
    if (!strcasecmp(v, "bottom") || !strcasecmp(v, "auto") || !strcasecmp(v, "on") || !strcasecmp(v, "yes") ||
        !strcasecmp(v, "true"))
        return 0;
    if (!strcasecmp(v, "top")) return 1;
    if (!strcasecmp(v, "off") || !strcasecmp(v, "no") || !strcasecmp(v, "false") || !strcmp(v, "0")) return 2;
    return -1;
}

/* log=0 / record=0 in a test build (LOG_ALWAYS): ignored, and said on a config: line of its own */
static void cfg_always(const char *k) {
    size_t n = strlen(g_cfg_always), lk = strlen(k);
    if (n + 1 + lk + 2 >= sizeof g_cfg_always) return;
    g_cfg_always[n] = ' ';
    memcpy(g_cfg_always + n + 1, k, lk);
    memcpy(g_cfg_always + n + 1 + lk, "=0", 3);
}

/* The sys: config line's unknown list: "key" or "key=value" (a known key
 * with a value it does not accept). Entries that do not fit are left out. */
static void cfg_unknown(const char *k, const char *v) {
    size_t n = strlen(g_cfg_unknown), lk = strlen(k), lv = v ? strlen(v) : 0;
    g_cfg_refused = 1;
    if (n + 1 + lk + (v ? 1 + lv : 0) >= sizeof g_cfg_unknown) return;
    char *p = g_cfg_unknown + n; /* fits (checked above): plain copies, no snprintf truncation warning */
    *p++ = ' ';
    memcpy(p, k, lk);
    p += lk;
    if (v) {
        *p++ = '=';
        memcpy(p, v, lv);
        p += lv;
    }
    *p = 0;
}

/* Lines longer than the reader's buffer (CFG_LINE - 1 characters): ignored whole, their numbers logged by
 * hw_config_log (the log is not open yet while the file is read). */
#define CFG_LINE 320
#define CFG_LONG_MAX 8
static int g_cfg_long[CFG_LONG_MAX], g_cfg_nlong;

/* After fgets filled the whole buffer without a '\n': 1 if the line goes on (the rest is read and dropped),
 * 0 if it ended exactly there (the end of the file, or "\n" / "\r\n" next). */
static int cfg_line_goes_on(FILE *f) {
    int c = fgetc(f);
    if (c == '\r') {
        c = fgetc(f);
        if (c == EOF || c == '\n') return 0;
    } else if (c == EOF || c == '\n') return 0;
    while (c != EOF && c != '\n') c = fgetc(f);
    return 1;
}

/* gdi=: a plain file name in DATA_DIR (no folders, nothing outside it), copied to out; 0 if not one. */
static int cfg_gdi_name(const char *v, char *out, size_t cap) {
    size_t lv = strlen(v);
    size_t n = lv < cap - 1 ? lv : cap - 1;
    memcpy(out, v, n);
    out[n] = 0;
    for (const char *p = v; *p; p++) /* a file name only: no "/", no "\", no ".." */
        if (*p == '/' || *p == '\\' || (p[0] == '.' && p[1] == '.')) return 0;
    return lv <= 255 && lv < cap;
}

/* shot_ranges=A-B,C-D,...: field ranges (A <= B) into g_cfg.shot_from/shot_to; 0 (and none kept) on a malformed
 * value or more than SHOT_RANGES_MAX ranges. */
static int cfg_shot_ranges(const char *v) {
    u32 from[SHOT_RANGES_MAX], to[SHOT_RANGES_MAX];
    int n = 0;
    const char *p = v;
    while (*p) {
        u32 a = 0, b = 0;
        int da = 0, db = 0;
        while (*p >= '0' && *p <= '9' && da < 9) a = a * 10u + (u32)(*p++ - '0'), da++;
        if (!da || *p++ != '-') return 0;
        while (*p >= '0' && *p <= '9' && db < 9) b = b * 10u + (u32)(*p++ - '0'), db++;
        if (!db || b < a || n == SHOT_RANGES_MAX) return 0;
        from[n] = a;
        to[n++] = b;
        if (*p == ',') p++;
        else if (*p) return 0;
    }
    for (int i = 0; i < n; i++) g_cfg.shot_from[i] = from[i], g_cfg.shot_to[i] = to[i];
    g_cfg.shot_nranges = n;
    return n > 0;
}

/* One key line (config.txt, a hardware-test run file or settings.txt) over g_cfg: the value parser. Sets
 * g_cfg_refused when the key or its value is not accepted. */
static void cfg_key(const char *k, const char *v) {
    g_cfg_refused = 0;
    int x = word_val(v);
    if (!strcasecmp(k, "log") || !strcasecmp(k, "record")) {
        /* 0|1 (also off/no/false, on/yes/true) exactly: anything else keeps the default */
        int b = !strcmp(v, "0") || !strcasecmp(v, "off") || !strcasecmp(v, "no") || !strcasecmp(v, "false") ? 0
                : !strcmp(v, "1") || !strcasecmp(v, "on") || !strcasecmp(v, "yes") || !strcasecmp(v, "true") ? 1 : -1;
        int is_log = !strcasecmp(k, "log");
        if (b < 0) cfg_unknown(k, v);
        else if (LOG_ALWAYS && !b) cfg_always(is_log ? "log" : "record");
        else if (is_log) g_cfg.log = b, g_cfg_log_src = g_cfg_src;
        else g_cfg.record = b, g_cfg_record_line = b;
    }
    else if (!strcasecmp(k, "sound_core")) {
        if (x >= -1 && x <= 3) g_cfg.sound_core = x; /* 3: core 3, New 3DS only */
        else cfg_unknown(k, v);
    }
    else if (!strcasecmp(k, "core1_limit")) g_cfg.core1_limit = x;
    else if (!strcasecmp(k, "frameend_flush")) g_cfg.frameend_flush = x;
    else if (!strcasecmp(k, "shot_every")) g_cfg.shot_every = x;
    else if (!strcasecmp(k, "flush_s")) g_cfg.flush_s = x;
    else if (!strcasecmp(k, "log_thread")) g_cfg.log_thread = x;
    else if (!strcasecmp(k, "stop_at")) g_cfg.stop_at = (u32)x;
    else if (!strcasecmp(k, "linear_cap_mb")) g_cfg.linear_cap_mb = x;
    else if (!strcasecmp(k, "hang_s")) g_cfg.hang_s = x;
    else if (!strcasecmp(k, "pmu")) g_cfg.pmu = x;
    else if (!strcasecmp(k, "whereprof")) g_cfg.whereprof = x;
    else if (!strcasecmp(k, "probes")) g_cfg.probes = x;
    else if (!strcasecmp(k, "limiter")) g_cfg.limiter = x;
    else if (!strcasecmp(k, "mix")) g_cfg.mix = x;
    else if (!strcasecmp(k, "crash")) g_cfg.crash_action = x;
    else if (!strcasecmp(k, "csv")) g_cfg.csv = x;
    else if (!strcasecmp(k, "hash_every")) { g_cfg.hash_every = x; g_cfg_hash_set = 1; }
    else if (!strcasecmp(k, "vbo_tris")) g_cfg.vbo_tris = x;
    else if (!strcasecmp(k, "cmdbuf_kb")) g_cfg.cmdbuf_kb = x;
    else if (!strcasecmp(k, "fbtex16")) g_cfg.fbtex16 = x;
    else if (!strcasecmp(k, "log_gd")) g_cfg.log_gd = x;
    else if (!strcasecmp(k, "movie_bench")) g_cfg.movie_bench = x;
    else if (!strcasecmp(k, "movie_decode"))
        g_cfg.movie_decode = !strcasecmp(v, "ahead") ? 2 : !strcasecmp(v, "sync") ? 1 : !strcasecmp(v, "game") ? 0 : x;
    else if (!strcasecmp(k, "movie_core")) g_cfg.movie_core = x == 2 ? 2 : 1;
    else if (!strcasecmp(k, "home")) g_cfg.home = x;
    else if (!strcasecmp(k, "console")) g_cfg.console = x;
    else if (!strcasecmp(k, "hud")) {
        int h = hud_val(v);
        if (h >= 0) g_cfg.hud = h;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "hud_name")) g_cfg.hud_name = x > 0;
    else if (!strcasecmp(k, "hud_gauge")) g_cfg.hud_gauge = !strcasecmp(v, "center") || !strcasecmp(v, "centre") || x > 0;
    else if (!strcasecmp(k, "bottom_bg")) g_cfg.bottom_bg = x > 0;
    else if (!strcasecmp(k, "bottom_progress")) g_cfg.bottom_progress = x > 0;
    else if (!strcasecmp(k, "bottom_names")) g_cfg.bottom_names = x > 0;
    else if (!strcasecmp(k, "bottom_redraw")) {
        if (x >= 0 && x <= 60) g_cfg.bottom_redraw = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "shot_bottom")) g_cfg.shot_bottom = x > 0;
    else if (!strcasecmp(k, "bottom_rings")) g_cfg.bottom_rings = x > 0;
    else if (!strcasecmp(k, "bottom_fps")) g_cfg.bottom_fps = x > 0;
    else if (!strcasecmp(k, "tex_hold")) g_cfg.tex_hold = x > 0;
    else if (!strcasecmp(k, "present")) {
        if (!strcasecmp(v, "flip")) g_cfg.present = 1;
        else if (!strcasecmp(v, "now")) g_cfg.present = 0;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "shot_ranges")) {
        if (!cfg_shot_ranges(v)) cfg_unknown(k, v);
    } else if (!strcasecmp(k, "bottom_dim")) {
        if (x >= 10 && x <= 100) g_cfg.bottom_dim = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "ssaa")) g_cfg.ssaa = x;
    else if (!strcasecmp(k, "text_filter")) g_cfg.text_filter = x;
    else if (!strcasecmp(k, "mips")) {
        if (x >= 0 && x <= 1) g_cfg.mips = x;
        else cfg_unknown(k, v);
    }
    else if (!strcasecmp(k, "mipflat")) {
        if (!strcmp(v, "0") || !strcmp(v, "1")) g_cfg.mipflat = x;
        else cfg_unknown(k, v);
    }
    else if (!strcasecmp(k, "tcut")) {
        if (!strcmp(v, "0") || !strcmp(v, "1") || !strcmp(v, "2")) g_cfg.tcut = x;
        else cfg_unknown(k, v);
    }
    else if (!strcasecmp(k, "disc_core")) {
        if (x >= -1 && x <= 2) g_cfg.disc_core = x;
        else cfg_unknown(k, v);
    }
    else if (!strcasecmp(k, "video")) {
        if (x == 50 || x == 60) g_cfg.video = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "fps60")) {
        if (x >= 0 && x <= 2) g_cfg.fps60 = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "keep_speed")) { /* 0|1 (also off/no/false, on/yes/true) exactly: a typo keeps it off */
        if (!strcmp(v, "0") || !strcasecmp(v, "off") || !strcasecmp(v, "no") || !strcasecmp(v, "false"))
            g_cfg.keep_speed = 0;
        else if (!strcmp(v, "1") || !strcasecmp(v, "on") || !strcasecmp(v, "yes") || !strcasecmp(v, "true"))
            g_cfg.keep_speed = 1;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "tails_follows")) { /* 0|1 (also the words), exactly: a typo keeps the default */
        if (!strcmp(v, "0") || !strcasecmp(v, "off") || !strcasecmp(v, "no") || !strcasecmp(v, "false"))
            g_cfg.tails_follows = 0;
        else if (!strcmp(v, "1") || !strcasecmp(v, "on") || !strcasecmp(v, "yes") || !strcasecmp(v, "true"))
            g_cfg.tails_follows = 1;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "skip_cutscenes") || !strcasecmp(k, "skip_movies")) { /* 0|1 (also the words) */
        int *f = !strcasecmp(k, "skip_movies") ? &g_cfg.skip_movies : &g_cfg.skip_cutscenes;
        if (!strcmp(v, "0") || !strcasecmp(v, "off") || !strcasecmp(v, "no") || !strcasecmp(v, "false")) *f = 0;
        else if (!strcmp(v, "1") || !strcasecmp(v, "on") || !strcasecmp(v, "yes") || !strcasecmp(v, "true")) *f = 1;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "keep_speed_rule")) { /* a test key (hw.h): behind | selective | always */
        if (!strcasecmp(v, "behind")) g_cfg.keep_speed_rule = 3;
        else if (!strcasecmp(v, "selective")) g_cfg.keep_speed_rule = 2;
        else if (!strcasecmp(v, "always")) g_cfg.keep_speed_rule = 1;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "audio_ms")) {
        if (x >= 20 && x <= 300) g_cfg.audio_ms = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "audio_stretch")) {
        if (x >= 0 && x <= 20) g_cfg.audio_stretch = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "audio_gain_db")) {
        if (x >= 0 && x <= 12) g_cfg.audio_gain_db = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "audio_gate")) {
        if (x >= 0 && x <= 1) g_cfg.audio_gate = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "render_job")) g_cfg.render_job = x;
    else if (!strcasecmp(k, "ta_defer")) g_cfg.ta_defer = x;
    /* native3: a switch of older builds (a third native set), not in this version. A line of an old config.txt
     * does nothing: 0 is quiet, any other value is listed as unknown (the sys: config line) */
    else if (!strcasecmp(k, "native3")) { if (x) cfg_unknown(k, v); }
    else if (!strcasecmp(k, "cwindex")) g_cfg.cwindex = x;
    /* a mask; a word (on, yes, true, auto) means every walk that is built, off, no, false none */
    else if (!strcasecmp(k, "walkcf"))
        g_cfg.walkcf = (*v >= '0' && *v <= '9') || *v == '-' || *v == '+' ? x : x ? WCF_BUILT : 0;
    else if (!strcasecmp(k, "flush")) g_cfg.flush = x;
    else if (!strcasecmp(k, "gpu_ab")) g_cfg.gpu_ab = x;
    else if (!strcasecmp(k, "log_core")) g_cfg.log_core = x;
    else if (!strcasecmp(k, "whp_core")) g_cfg.whp_core = x;
    else if (!strcasecmp(k, "bg_core")) g_cfg.bg_core = x;
    else if (!strcasecmp(k, "probe")) g_cfg.probe = x;
    else if (!strcasecmp(k, "aica_bulk")) g_cfg.aica_bulk = x;
    else if (!strcasecmp(k, "ta_pld")) g_cfg.ta_pld = x;
    else if (!strcasecmp(k, "calllink")) g_cfg.calllink = x;
    else if (!strcasecmp(k, "retlink")) g_cfg.retlink = x;
    else if (!strcasecmp(k, "drawglue")) g_cfg.drawglue = x;
    else if (!strcasecmp(k, "proven_waits")) g_cfg.proven_waits = x;
    else if (!strcasecmp(k, "njdraw")) /* a number is the mask; a word is all or nothing: on = the default bits */
        g_cfg.njdraw = (*v >= '0' && *v <= '9') || *v == '-' || *v == '+' ? x : x ? NJD_DEFAULT : 0;
    /* lagstep: the key of older builds (its numbers were other rules); keep_speed replaces it. A line of an old
     * config.txt does nothing: 0 is quiet, any other value is logged as refused (the sys: fast config line) */
    else if (!strcasecmp(k, "lagstep")) { if (x) cfg_ignored("lagstep"); }
    else if (!strcasecmp(k, "tsort")) {
        if (!strcmp(v, "0") || !strcmp(v, "1") || !strcmp(v, "2") || !strcmp(v, "3")) g_cfg.tsort = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "tlocal")) {
        if (!strcmp(v, "0") || !strcmp(v, "1") || !strcmp(v, "2")) g_cfg.tlocal = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "functier")) {
        /* 0|1 (also off/no/false, on/yes/true) exactly: a typo keeps the tier on */
        if (!strcmp(v, "0") || !strcasecmp(v, "off") || !strcasecmp(v, "no") || !strcasecmp(v, "false")) g_cfg.functier = 0;
        else if (!strcmp(v, "1") || !strcasecmp(v, "on") || !strcasecmp(v, "yes") || !strcasecmp(v, "true")) g_cfg.functier = 1;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "buttons")) { /* 1: A,B jump and X,Y spin dash (menus: A OK, B back); 0: by name */
        if (!strcmp(v, "0") || !strcmp(v, "1")) g_cfg.buttons = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "aspect")) { /* stretch: the picture fills the 400x240 top screen; 4:3 (or 43): bars */
        if (!strcasecmp(v, "stretch")) g_cfg.aspect = 1;
        else if (!strcmp(v, "4:3") || !strcmp(v, "43")) g_cfg.aspect = 0;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "gdi")) { /* empty: the automatic choice */
        g_cfg.gdi[0] = 0;
        g_cfg.gdi_bad = *v && !cfg_gdi_name(v, g_cfg.gdi, sizeof g_cfg.gdi);
        if (g_cfg.gdi_bad) cfg_unknown(k, v);
    } else if (!strcasecmp(k, "disc_check")) {
        /* 0|1|2 (also off/no/false, on/yes/true) exactly: anything else keeps the default, so a typo never
         * turns the checks off. */
        int d = !strcmp(v, "0") || !strcasecmp(v, "off") || !strcasecmp(v, "no") || !strcasecmp(v, "false") ? 0
                : !strcmp(v, "1") || !strcasecmp(v, "on") || !strcasecmp(v, "yes") || !strcasecmp(v, "true") ? 1
                : !strcmp(v, "2") ? 2 : -1;
        if (d < 0) cfg_unknown(k, v);
        else g_cfg.disc_check = d;
    }
    else if (!strcasecmp(k, "froggy")) { /* 0|1 exactly (a test key): Sand Hill's turning model */
        if (!strcmp(v, "0") || !strcmp(v, "1")) g_cfg.froggy = x;
        else cfg_unknown(k, v);
    }
    else if (!strcasecmp(k, "card")) { /* 0|1 exactly: a typo keeps the card */
        if (!strcmp(v, "0") || !strcmp(v, "1")) g_cfg.card = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "replay_any")) g_cfg.replay_any = x > 0;
    else if (!strcasecmp(k, "audio_clock")) { /* real | emulated (core aica.h) */
        if (!strcasecmp(v, "real")) g_cfg.fast_audio_clock = 1;
        else if (!strcasecmp(v, "emulated")) g_cfg.fast_audio_clock = 0;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "audio_hold_ms")) {
        if (x >= 50 && x <= 5000) g_cfg.fast_audio_hold_ms = x;
        else cfg_unknown(k, v);
    }
#ifdef SA_3D
    /* stereo 3D (hw.h): stereo, stereo_depth and stereo_pop (also settings.txt's), and five test keys; a value out of
     * range keeps the default */
    else if (!strcasecmp(k, "stereo")) {
        if (!strcmp(v, "0") || !strcmp(v, "1")) g_cfg.stereo = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "stereo_depth")) {
        if (v[0] >= '1' && v[0] <= '4' && !v[1]) g_cfg.stereo_depth = x; /* exactly 1 to 4, no words */
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "stereo_force")) {
        if (x >= 0 && x <= 12) g_cfg.stereo_force = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "stereo_edge")) {
        if (x >= 0 && x <= 16) g_cfg.stereo_edge = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "stereo_zc")) {
        if (x >= 5 && x <= 200) g_cfg.stereo_zc = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "stereo_pop")) { /* the Settings row's three steps exactly: Off, Low, High */
        if (!strcmp(v, "0") || !strcmp(v, "25") || !strcmp(v, "50")) g_cfg.stereo_pop = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "stereo_flat")) {
        if (x >= 0 && x <= 100) g_cfg.stereo_flat = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "stereo_glow")) {
        if (!strcmp(v, "0") || !strcmp(v, "1") || !strcmp(v, "2")) g_cfg.stereo_glow = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "stereo_list")) {
        if (!strcmp(v, "0") || !strcmp(v, "1") || !strcmp(v, "2")) g_cfg.stereo_list = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "stereo_redraw")) {
        if (!strcmp(v, "0") || !strcmp(v, "1")) g_cfg.stereo_redraw = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "stereo_drill")) {
        if (!strcmp(v, "0") || !strcmp(v, "1")) g_cfg.stereo_drill = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "stereo_retry")) {
        if (!strcmp(v, "0") || !strcmp(v, "1")) g_cfg.stereo_retry = x;
        else cfg_unknown(k, v);
    }
    /* the look (also settings.txt's), the cut, the focus, the cursor, the frame in front, the cull's margin;
     * and the looks' table values (stereo_k_<kind>, stereo_e_<name>: pvr_s3d_look_key's words) */
    else if (!strcasecmp(k, "stereo_look")) {
        if (!strcmp(v, "0") || !strcmp(v, "1") || !strcmp(v, "2")) g_cfg.stereo_look = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "stereo_split")) {
        if (!strcmp(v, "0") || !strcmp(v, "1")) g_cfg.stereo_split = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "stereo_split_eps")) {
        if (v[0] >= '0' && v[0] <= '9' && x >= 0 && x <= 800) g_cfg.stereo_split_eps = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "stereo_focus")) {
        if (!strcmp(v, "0") || !strcmp(v, "1")) g_cfg.stereo_focus = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "stereo_cursor")) {
        if (!strcmp(v, "0") || !strcmp(v, "1")) g_cfg.stereo_cursor = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "stereo_window")) {
        if (((v[0] >= '0' && v[0] <= '9') || v[0] == '-') && x >= -100 && x <= 100) g_cfg.stereo_window = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "stereo_cullpad")) {
        if (!strcmp(v, "0") || !strcmp(v, "1")) g_cfg.stereo_cullpad = x;
        else cfg_unknown(k, v);
    } else if (!strncasecmp(k, "stereo_k_", 9) || !strncasecmp(k, "stereo_e_", 9)) {
        char lk[40];
        size_t n = strlen(k);
        if (n >= sizeof lk) n = sizeof lk - 1;
        for (size_t i = 0; i < n; i++) lk[i] = (char)(k[i] >= 'A' && k[i] <= 'Z' ? k[i] - 'A' + 'a' : k[i]);
        lk[n] = 0;
        if (!pvr_s3d_look_key(&g_cfg.stereo_lk, lk, v)) cfg_unknown(k, v);
    }
#endif /* SA_3D */
#if HWTEST
    else if (!strcasecmp(k, "ndsp_core")) { /* 0, 2 or 3 exactly (audio.c); the app does not know the key */
        if (!strcmp(v, "0") || !strcmp(v, "2") || !strcmp(v, "3")) g_cfg.ndsp_core = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "draw_skip")) { /* 0, 1, 2 or 3 exactly (core ninja_native.h): a measuring key */
        if (!strcmp(v, "0") || !strcmp(v, "1") || !strcmp(v, "2") || !strcmp(v, "3")) g_cfg.draw_skip = x;
        else cfg_unknown(k, v);
    }
#endif
    else cfg_unknown(k, NULL);
}

/* After a file: the app's refusals and the range checks. */
static void cfg_finish(void) {
    /* The app refuses the 60 fps option (docs/design/fast-runtime.md): it changes the field cadence the fast engine is
     * built around. The refusal is logged (hw_config_log). The 50 Hz mode (video=50, Settings "Video mode") is the
     * game's own cadence and is taken (docs/design/video-timing.md); the two exclude each other anyway (fps60.c). */
    if (g_cfg.fps60) { cfg_ignored("fps60"); g_cfg.fps60 = 0; }
    if (g_cfg.video != 50) g_cfg.video = 60;
#ifdef SA_3D
    /* A forced 3D strength is a test key: the apps share config.txt, and one left there after a test would follow the
     * player. The play app refuses it. */
    if (!LOG_ALWAYS && g_cfg.stereo_force) { cfg_ignored("stereo_force"); g_cfg.stereo_force = 0; }
    /* the guard's drill turns 3D off at the next start of either app: the hardware test's only */
    if (!LOG_ALWAYS && g_cfg.stereo_drill) { cfg_ignored("stereo_drill"); g_cfg.stereo_drill = 0; }
    /* the guard's retry key deletes its file at every start: left in the shared config.txt it would bring 3D back
     * after every hang. The play app has the Settings row ("Stopped", A tries again) instead */
    if (!LOG_ALWAYS && g_cfg.stereo_retry) { cfg_ignored("stereo_retry"); g_cfg.stereo_retry = 0; }
#endif /* SA_3D */
    if (g_cfg.core1_limit < 5) g_cfg.core1_limit = 5;
    if (g_cfg.core1_limit > 89) g_cfg.core1_limit = 89;
    if (g_cfg.render_job < 0) g_cfg.render_job = 0;
    if (g_cfg.render_job > 1) g_cfg.render_job = 1;
    if (g_cfg.ta_defer < 0) g_cfg.ta_defer = 0;
    if (g_cfg.ta_defer > 1) g_cfg.ta_defer = 1;
    g_cfg.aica_bulk = g_cfg.aica_bulk != 0;
    g_cfg.ta_pld = g_cfg.ta_pld != 0;
    g_cfg.calllink = g_cfg.calllink != 0;
    g_cfg.retlink = g_cfg.retlink != 0;
    g_cfg.drawglue = g_cfg.drawglue != 0;
    g_cfg.proven_waits = g_cfg.proven_waits != 0;
    if (g_cfg.njdraw < 0) g_cfg.njdraw = 0;
    g_cfg.njdraw &= NJD_BUILT; /* only the changes that are built: the log shows no bit that does nothing */
    g_nj_draw = g_cfg.njdraw; /* in force from here (read at every run of the natives; exact whichever value) */
    g_cfg.cwindex = g_cfg.cwindex != 0;
    if (g_cfg.walkcf < 0) g_cfg.walkcf = 0;
    g_cfg.walkcf &= WCF_BUILT; /* only the walks that are built: the log shows no bit that does nothing */
    g_walkcf_on = g_cfg.walkcf; /* in force from here (read at every run of the walks; exact whichever value) */
    if (g_cfg.flush < 0) g_cfg.flush = 0;
    if (g_cfg.flush > 1) g_cfg.flush = 1;
    if (g_cfg.gpu_ab < 0) g_cfg.gpu_ab = 0;
    if (g_cfg.gpu_ab > 1) g_cfg.gpu_ab = 1;
    if (g_cfg.log_core < 0) g_cfg.log_core = 0;
    if (g_cfg.log_core > 2) g_cfg.log_core = 2;
    if (g_cfg.whp_core < 0) g_cfg.whp_core = 0;
    if (g_cfg.whp_core > 2) g_cfg.whp_core = 2;
    if (g_cfg.bg_core < -2) g_cfg.bg_core = -2;
    if (g_cfg.bg_core > 2) g_cfg.bg_core = 2;
    if (g_cfg.probe < 0) g_cfg.probe = 0;
    if (g_cfg.probe > 1) g_cfg.probe = 1;
    if (g_cfg.flush_s < 1) g_cfg.flush_s = 1;
    if (g_cfg.hash_every < 0) g_cfg.hash_every = 0;
    if (g_cfg.vbo_tris > 0 && g_cfg.vbo_tris < 2000) g_cfg.vbo_tris = 2000;
    if (g_cfg.vbo_tris > 64000) g_cfg.vbo_tris = 64000;
    if (g_cfg.cmdbuf_kb > 0 && g_cfg.cmdbuf_kb < 256) g_cfg.cmdbuf_kb = 256;
    if (g_cfg.cmdbuf_kb > 4096) g_cfg.cmdbuf_kb = 4096;
    if (g_cfg.hud < 0 || g_cfg.hud > 2) g_cfg.hud = 0;
    if (g_cfg.ssaa > 1) g_cfg.ssaa = 1;
    if (g_cfg.ssaa < -1) g_cfg.ssaa = -1;
    if (g_cfg.text_filter < 0) g_cfg.text_filter = 0;
    if (g_cfg.text_filter > 1) g_cfg.text_filter = 1;
}

/* Reads one config file over g_cfg (the defaults, or what an earlier file set): the line parser and the range
 * checks after it. Returns the number of key lines read, -1 if the file cannot be opened (nothing is changed then). */
static int cfg_read(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    const int lines0 = g_cfg_lines;
    char line[CFG_LINE];
    int lineno = 0;
    while (fgets(line, sizeof line, f)) {
        size_t len = strlen(line);
        lineno++;
        if (len == sizeof line - 1 && line[len - 1] != '\n' && cfg_line_goes_on(f)) {
            if (g_cfg_nlong < CFG_LONG_MAX) g_cfg_long[g_cfg_nlong] = lineno;
            g_cfg_nlong++;
            continue; /* never parsed in pieces: its tail would read as a line of its own */
        }
        char *s = line;
        if (lineno == 1 && (u8)s[0] == 0xEF && (u8)s[1] == 0xBB && (u8)s[2] == 0xBF) s += 3; /* a UTF-8 BOM (Notepad) */
        char *h = strchr(s, '#');
        if (h) *h = 0;
        char *eq = strchr(s, '=');
        if (!eq) continue;
        *eq = 0;
        char *k = s, *v = eq + 1;
        while (*k == ' ' || *k == '\t') k++;
        for (char *e = k + strlen(k); e > k && (e[-1] == ' ' || e[-1] == '\t'); e--) e[-1] = 0;
        while (*v == ' ' || *v == '\t') v++;
        for (char *e = v + strlen(v); e > v && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n'); e--) e[-1] = 0;
        if (!*k) continue;
        g_cfg_lines++;
        cfg_key(k, v);
    }
    fclose(f);
    cfg_finish();
    return g_cfg_lines - lines0;
}

/* log and record (hw.h), after every file is read or found missing: the test builds always log and record; a log=
 * line wins; with none in any file an explicit record=1 turns the log on (a recording lives in the log, so an older
 * config.txt with record=1 keeps working now that the play app's log is off by default); without a log nothing is
 * recorded; a session that is not a recording has no checkpoints unless a hash_every= line asks for them. */
static void cfg_log_rules(void) {
    if (LOG_ALWAYS) g_cfg.log = g_cfg.record = 1;
    else if (!g_cfg_log_src && g_cfg_record_line == 1) g_cfg.log = 1;
    if (!g_cfg.log) g_cfg.record = 0;
    if (!g_cfg.record && !g_cfg_hash_set) g_cfg.hash_every = 0;
}

#if SETTINGS_ON
/* settings.txt over config.txt (settings.h): the same value parser, but only the menu's keys; a file without
 * its "# end" line is not read at all. Marks in held[] the keys it set. */
static void cfg_read_settings(unsigned char *held) {
    static char buf[SETTINGS_FILE_MAX];
    SettingsPair p[SETTINGS_PAIRS_MAX];
    int nlong = 0, len = settings_boot_read(buf, (int)sizeof buf);
    if (len < 0) return; /* none, unreadable or incomplete: settings_boot_log says which */
    int n = settings_parse(buf, len, p, SETTINGS_PAIRS_MAX, &nlong);
    settings_boot_note(SN_LONG, NULL, nlong);
    if (n <= 0) return;
    g_cfg_src = 2;
    for (int i = 0; i < n; i++) {
        if (p[i].id < 0) { /* card, gdi, fps60, ...: never from this file */
            settings_boot_note(SN_IGNORED, p[i].key, 0);
            continue;
        }
        size_t u = strlen(g_cfg_unknown);
        cfg_key(p[i].key, p[i].value);
        if (g_cfg_refused) { /* named on the settings line only: the sys: config line's unknown list is config.txt's */
            g_cfg_unknown[u] = 0;
            settings_boot_note(SN_REFUSED, p[i].key, 0);
        } else held[p[i].id] = 1;
    }
    g_cfg_src = 1;
    cfg_finish();
}

/* The settings model (settings.h): config.txt's values, what the file holds, what this session runs with. */
static void cfg_settings(void) {
    unsigned char held[SK_COUNT] = {0};
    settings_model_clear();
    /* g_cfg after config.txt alone: the model keeps these values ("config.txt says", Reset) */
    for (int i = 0; i < SK_COUNT; i++) settings_model_config(i, settings_cfg_get(&g_cfg, i));
    cfg_read_settings(held);
    for (int i = 0; i < SK_COUNT; i++) /* before the log rules: log=0 forcing record=0 is not what the file holds */
        if (held[i]) settings_model_hold(i, settings_cfg_get(&g_cfg, i));
    settings_model_log_off(); /* the file's log=0 with record=1: the model only, this session runs as read */
    cfg_log_rules();
    for (int i = 0; i < SK_COUNT; i++) settings_model_boot(i, settings_cfg_get(&g_cfg, i));
    settings_boot_done(g_cfg_log_src, g_cfg_record_line);
}
#endif

void hw_config_load(void) {
    hw_config_defaults();
    if (cfg_read(hw_config_path()) >= 0) g_cfg_found = 1;
#if SETTINGS_ON
    cfg_settings(); /* settings.txt, then the log rules */
#else
    cfg_log_rules();
#endif
}

#if HWTEST
/* The run selector's file (main.c run_selector): runA.txt .. runD.txt, read after config.txt (or test_config.txt) so
 * that its keys override. Same parser and checks. Returns the number of key lines, -1 if the file is not there. */
int hw_config_overlay(const char *path) {
    int n = cfg_read(path);
    cfg_log_rules();
    return n;
}
#endif

void hw_config_log(void) {
    hwlog_printf("sys: config file %s lines %d sound_core %d core1_limit %d frameend_flush %d shot_every %d flush_s %d"
                 " stop_at %lu linear_cap_mb %d hang_s %d pmu %d probes %d limiter %d mix %d crash %d csv %d"
                 " hash_every %d vbo_tris %d cmdbuf_kb %d fbtex16 %d log_gd %d home %d console %d hud %d hud_name %d hud_gauge %d"
                 " bottom_bg %d bottom_dim %d bottom_progress %d bottom_names %d bottom_rings %d bottom_redraw %d shot_bottom %d ssaa %d text_filter %d mips %d video %d fps60 %d disc_core %d audio_ms %d audio_stretch %d audio_gain_db %d"
                 " tex_hold %d present %s shot_ranges %d disc_check %d tsort %d tlocal %d functier %d buttons %d aspect %s log_thread %d audio_gate %d render_job %d ta_defer %d flush %d gpu_ab %d log_core %d whp_core %d bg_core %d probe %d unknown%s\n",
                 g_cfg_found ? hw_config_name() : "none", g_cfg_lines, g_cfg.sound_core, g_cfg.core1_limit,
                 g_cfg.frameend_flush, g_cfg.shot_every, g_cfg.flush_s, (unsigned long)g_cfg.stop_at,
                 g_cfg.linear_cap_mb, g_cfg.hang_s, g_cfg.pmu, g_cfg.probes, g_cfg.limiter, g_cfg.mix,
                 g_cfg.crash_action, g_cfg.csv, g_cfg.hash_every, g_cfg.vbo_tris, g_cfg.cmdbuf_kb, g_cfg.fbtex16,
                 g_cfg.log_gd, g_cfg.home, g_cfg.console, g_cfg.hud, g_cfg.hud_name, g_cfg.hud_gauge,
                 g_cfg.bottom_bg, g_cfg.bottom_dim, g_cfg.bottom_progress, g_cfg.bottom_names, g_cfg.bottom_rings, g_cfg.bottom_redraw, g_cfg.shot_bottom, g_cfg.ssaa, g_cfg.text_filter, g_cfg.mips, g_cfg.video,
                 g_cfg.fps60, g_cfg.disc_core, g_cfg.audio_ms, g_cfg.audio_stretch, g_cfg.audio_gain_db, g_cfg.tex_hold,
                 g_cfg.present ? "flip" : "now", g_cfg.shot_nranges, g_cfg.disc_check, g_cfg.tsort, g_cfg.tlocal,
                 g_cfg.functier, g_cfg.buttons, g_cfg.aspect ? "stretch" : "4:3", g_cfg.log_thread, g_cfg.audio_gate, g_cfg.render_job, g_cfg.ta_defer, g_cfg.flush, g_cfg.gpu_ab, g_cfg.log_core, g_cfg.whp_core, g_cfg.bg_core, g_cfg.probe, g_cfg_unknown[0] ? g_cfg_unknown : " -");
    /* The sys: config line is within a few characters of HWLOG_LINE_MAX: nothing more goes on it, and its unknown
     * list (which may be cut there) is written whole on a line of its own. */
    if (g_cfg_unknown[0]) hwlog_printf("config: unknown keys:%s\n", g_cfg_unknown);
    hwlog_printf("sys: bottom fps %d\n", g_cfg.bottom_fps);
#ifdef SA_3D
    hwlog_printf("sys: stereo %d depth %d force %d edge %d zc %d pop %d flat %d glow %d list %d redraw %d drill %d "
                 "retry %d\n", g_cfg.stereo, g_cfg.stereo_depth, g_cfg.stereo_force, g_cfg.stereo_edge, g_cfg.stereo_zc,
                 g_cfg.stereo_pop, g_cfg.stereo_flat, g_cfg.stereo_glow, g_cfg.stereo_list, g_cfg.stereo_redraw,
                 g_cfg.stereo_drill, g_cfg.stereo_retry);
    {   /* the look and its table (Zc per kind: stage field boss garden subgame sandhill pause results menus),
         * E's values, the cut, the focus, the cursor, the frame in front, the cull's margin */
        const PvrS3dLookCfg *l = &g_cfg.stereo_lk;
        hwlog_printf("sys: stereo2 look %d split %d eps %d focus %d cursor %d window %d cullpad %d k %g %g %g %g %g %g "
                     "%g %g %g e frac %g pop %g min %g max %g ms %g slew %g band %g cut %g dtcap %g move %g %g dmax %g\n",
                     g_cfg.stereo_look, g_cfg.stereo_split, g_cfg.stereo_split_eps, g_cfg.stereo_focus,
                     g_cfg.stereo_cursor, g_cfg.stereo_window, g_cfg.stereo_cullpad,
                     (double)l->k_zc[PVR_S3D_KIND_STAGE], (double)l->k_zc[PVR_S3D_KIND_FIELD],
                     (double)l->k_zc[PVR_S3D_KIND_BOSS], (double)l->k_zc[PVR_S3D_KIND_GARDEN],
                     (double)l->k_zc[PVR_S3D_KIND_SUBGAME], (double)l->k_zc[PVR_S3D_KIND_SANDHILL],
                     (double)l->k_zc[PVR_S3D_KIND_PAUSE], (double)l->k_zc[PVR_S3D_KIND_RESULTS],
                     (double)l->k_zc[PVR_S3D_KIND_MENUS], (double)l->e_frac, (double)l->e_pop, (double)l->e_min,
                     (double)l->e_max, (double)(l->e_tc * 1000.0f), (double)l->e_slew, (double)l->e_band,
                     (double)l->e_cut_ratio, (double)(l->e_dt_cap * 1000.0f), (double)l->e_cut_move,
                     (double)l->e_cut_movek, (double)l->e_dmax);
    }
#endif /* SA_3D */
    hwlog_printf("sys: keep game speed %d rule %s\n", g_cfg.keep_speed,
                 g_cfg.keep_speed_rule == 1 ? "always" : g_cfg.keep_speed_rule == 2 ? "selective" : "behind");
    hwlog_printf("sys: tails follows %d\n", g_cfg.tails_follows);
    hwlog_printf("sys: fast levers aica_bulk %d ta_pld %d calllink %d (call links %s in this build)\n", g_cfg.aica_bulk,
                 g_cfg.ta_pld, g_cfg.calllink,
#ifdef RECOMP_CLINKS_ON
                 "compiled"
#else
                 "not compiled"
#endif
                 );
    hwlog_printf("sys: exits retlink %d (return links %s in this build), native counter %s\n", g_cfg.retlink,
#ifdef RECOMP_RLINKS_ON
                 "compiled",
#else
                 "not compiled",
#endif
                 "in Sh4"
                 );
    hwlog_printf("sys: drawglue %d (the fused model draw %s in this build)\n", g_cfg.drawglue,
#if DG_BUILD
                 "compiled"
#else
                 "not compiled"
#endif
                 );
    hwlog_printf("sys: cwindex %d (the collision world's search index)\n", g_cfg.cwindex);
#if HWTEST
    /* the switch in force (core ninja_native.h), not only the config field */
    hwlog_printf("sys: draw_skip %d config %d (a measuring key: bit 1 no lighting, bit 2 no fused strip vertices;"
                 " the picture is wrong while it is on)\n", g_draw_skip, g_cfg.draw_skip);
#endif
    /* the switch in force, not the config field: the line cannot say what does not run */
    hwlog_printf("sys: walkcf %d (the collision list walks in closed form; bits 1 2 4)\n", g_walkcf_on);
    hwlog_printf("sys: njdraw %d (the draw natives' second pass; bits 1 2 4, built %d)\n", g_nj_draw, NJD_BUILT);
    /* a line of its own: the sys: config line is close to HWLOG_LINE_MAX */
    hwlog_printf("sys: session log %d record %d%s (record 1: the start time, the inputs, the card copy and the"
                 " checkpoints make this log a replay)\n", g_cfg.log, g_cfg.record, LOG_ALWAYS ? " (test build: always)" : "");
    if (g_cfg_always[0]) hwlog_printf("config:%s ignored: test build (it always logs and records)\n", g_cfg_always);
#if SETTINGS_ON
    settings_boot_log();
#endif
    for (int i = 0; i < g_cfg_nlong && i < CFG_LONG_MAX; i++)
        hwlog_printf("config: line %d longer than %d characters ignored\n", g_cfg_long[i], CFG_LINE - 1);
    if (g_cfg_nlong > CFG_LONG_MAX)
        hwlog_printf("config: %d more lines longer than %d characters ignored\n", g_cfg_nlong - CFG_LONG_MAX, CFG_LINE - 1);
    hwlog_printf("sys: fast config card %d replay_any %d audio_clock %s audio_hold_ms %d refused%s\n", g_cfg.card,
                 g_cfg.replay_any,
                 g_cfg.fast_audio_clock < 0 ? (HWTEST ? "emulated(default)" : "real(default)")
                                            : g_cfg.fast_audio_clock ? "real" : "emulated",
                 g_cfg.fast_audio_hold_ms, g_cfg_ignored[0] ? g_cfg_ignored : " -");
}

/* ---- system information -------------------------------------------------------- */

int g_is_new3ds, g_is_emu, g_is_luma;
#ifdef SA_3D
u8 g_sys_model = 0xFF;
Result g_sys_model_rc;
#endif /* SA_3D */
static Result g_env_rc;
static s64 g_env_out;

void hw_sys_detect(void) {
    bool n3ds = false;
    APT_CheckNew3DS(&n3ds);
    g_is_new3ds = n3ds;
    /* Luma3DS answers 0x20000 with rc 1 (out 0); Azahar/Citra with rc 0 and
     * out = emulator id; stock firmware with an error. (0x10000 is useless as
     * a test: Azahar answers every 0x10000 query with success.) */
    g_env_out = 0;
    g_env_rc = svcGetSystemInfo(&g_env_out, 0x20000, 0);
    g_is_luma = g_env_rc == 1;
    g_is_emu = g_env_rc == 0 && g_env_out != 0;
#ifdef SA_3D
    /* the console model (stereo 3D: the 2DS family has no 3D screen); its own cfgu session, as the boot header's was */
    g_sys_model = 0xFF;
    g_sys_model_rc = cfguInit();
    if (R_SUCCEEDED(g_sys_model_rc)) {
        if (R_FAILED(CFGU_GetSystemModel(&g_sys_model))) g_sys_model = 0xFF;
        cfguExit();
    }
#endif /* SA_3D */
}

void hw_luma_clock(s64 *mhz, s64 *l2) {
    *mhz = 0;
    *l2 = 0;
    if (!g_is_luma) return;
    if (R_FAILED(svcGetSystemInfo(mhz, 0x10001, 0))) *mhz = -1;
    if (R_FAILED(svcGetSystemInfo(l2, 0x10001, 2))) *l2 = -1;
}

static const char *const k_memtype[9] = {"64MB", "?", "96MB", "80MB", "72MB", "32MB", "124MB", "178MB", "124MB-dev"};
extern const char g_build_id[], g_build_flags[];
extern char __start__[], __end__[];

/* Program image (text to end of bss). Kept to this plain difference: with
 * an added constant the compiler folded it into a relocation below the
 * image start, which 3dsxtool rejects; noinline, so a caller in this file
 * (hw_old3ds_80mb_fits rounds it up) cannot fold one in either. */
__attribute__((noinline)) u32 hw_image_size(void) { return (u32)(__end__ - __start__); }

void hw_sys_header(void) {
    u64 tid = 0;
    Result rt = APT_GetProgramID(&tid);
    hwlog_printf("sys: build %s flags \"%s\" hwtest %d recomp_blocks %u recomp %d launch %s title %016llX rc %08lX run %04d"
                 " flavour %s\n",
                 g_build_id, g_build_flags, HWTEST, g_recomp_block_count, g_recomp_enabled,
                 envIsHomebrew() ? "3dsx" : "cia", (unsigned long long)tid, (unsigned long)rt, hwlog_run_number(),
                 SA_FLAVOUR);
    {   /* the engine of this session: the app replays only recordings that name it (fastapp.h) */
        char el[96];
        fast_engine_line(el, sizeof el);
        hwlog_write(el, (u32)strlen(el));
    }
#ifndef SA_3D
    u8 model = 0xFF;
    Result rc = cfguInit();
    if (R_SUCCEEDED(rc)) { CFGU_GetSystemModel(&model); cfguExit(); }
#endif /* ! SA_3D */
    hwlog_printf("sys: model %s cfg_model %u (rc %08lX) running_hw %u unit_info %u env_info %u\n",
#ifndef SA_3D
                 g_is_new3ds ? "New3DS" : "Old3DS", model, (unsigned long)rc, OS_SharedConfig->running_hw,
#else /* SA_3D */
                 g_is_new3ds ? "New3DS" : "Old3DS", g_sys_model, (unsigned long)g_sys_model_rc, OS_SharedConfig->running_hw,
#endif /* SA_3D */
                 OS_KernelConfig->unit_info, OS_KernelConfig->env_info);
    {
        s64 lv = 0, cm = 0, mhz = 0, mmax = 0, l2 = 0;
        Result r0 = svcGetSystemInfo(&lv, 0x10000, 0), r1 = svcGetSystemInfo(&cm, 0x10000, 1);
        Result r2 = svcGetSystemInfo(&mhz, 0x10001, 0), r3 = svcGetSystemInfo(&mmax, 0x10001, 1);
        Result r4 = svcGetSystemInfo(&l2, 0x10001, 2);
        hwlog_printf("sys: env %s (0x20000 rc %08lX out %lld) luma %lu.%lu.%lu rc %08lX commit %08lX rc %08lX"
                     " clk_mhz %lld rc %08lX max_mhz %lld rc %08lX l2 %lld rc %08lX\n",
                     g_is_luma ? "luma" : g_is_emu ? "emulator" : "stock", (unsigned long)g_env_rc, (long long)g_env_out,
                     (unsigned long)GET_VERSION_MAJOR((u32)lv), (unsigned long)GET_VERSION_MINOR((u32)lv),
                     (unsigned long)GET_VERSION_REVISION((u32)lv), (unsigned long)r0, (unsigned long)(u32)cm,
                     (unsigned long)r1, (long long)mhz, (unsigned long)r2, (long long)mmax, (unsigned long)r3,
                     (long long)l2, (unsigned long)r4);
    }
    {
        u32 kv = osGetKernelVersion(), fv = osGetFirmVersion(), fpscr;
        __asm__ volatile("vmrs %0, fpscr" : "=r"(fpscr));
        char s[64] = "?";
        Result r = osGetSystemVersionDataString(NULL, NULL, s, sizeof s);
        hwlog_printf("sys: kernel %lu.%lu.%lu firm %lu.%lu.%lu sysver %s rc %08lX fpscr %08lX\n",
                     (unsigned long)GET_VERSION_MAJOR(kv), (unsigned long)GET_VERSION_MINOR(kv),
                     (unsigned long)GET_VERSION_REVISION(kv), (unsigned long)GET_VERSION_MAJOR(fv),
                     (unsigned long)GET_VERSION_MINOR(fv), (unsigned long)GET_VERSION_REVISION(fv),
                     R_SUCCEEDED(r) ? s : "?", (unsigned long)r, (unsigned long)fpscr);
    }
    if (g_is_new3ds) { /* osSetSpeedupEnable() drops this result */
        Result ri = ptmSysmInit(), rs = -1;
        if (R_SUCCEEDED(ri)) { rs = PTMSYSM_ConfigureNew3DSCPU(3); ptmSysmExit(); }
        hwlog_printf("sys: speedup ptmsysm rc %08lX ConfigureNew3DSCPU(3) rc %08lX\n", (unsigned long)ri, (unsigned long)rs);
    }
    u32 mt = g_mem_memtype;
    hwlog_printf("sys: memtype %lu (%s) app %luK sys %luK base %luK remaining_at_start %luK short %lu image %luK"
                 " image_end %08lX\n",
                 (unsigned long)mt, mt < 9 ? k_memtype[mt] : "?",
                 (unsigned long)(osGetMemRegionSize(MEMREGION_APPLICATION) >> 10),
                 (unsigned long)(osGetMemRegionSize(MEMREGION_SYSTEM) >> 10),
                 (unsigned long)(osGetMemRegionSize(MEMREGION_BASE) >> 10), (unsigned long)(g_mem_remaining >> 10),
                 (unsigned long)g_mem_short, (unsigned long)(hw_image_size() >> 10), (unsigned long)(u32)__end__);
    /* size: the whole heap allocation, the emulated RAM (ram) and the guard gap after it included */
    hwlog_printf("sys: heap %08lX size %luK free %luK used %luK linear %08lX size %luK free %luK ballast %luK vramfree %luK"
                 " ram %luK guard %luK at %08lX\n",
                 (unsigned long)__ctru_heap, (unsigned long)(__ctru_heap_size >> 10), (unsigned long)(hw_heap_free() >> 10),
                 (unsigned long)(hw_heap_used() >> 10), (unsigned long)__ctru_linear_heap,
                 (unsigned long)(__ctru_linear_heap_size >> 10), (unsigned long)(linearSpaceFree() >> 10),
                 (unsigned long)(g_linear_ballast >> 10), (unsigned long)(vramSpaceFree() >> 10),
                 (unsigned long)(g_mem_ram_bytes >> 10), (unsigned long)(g_mem_guard_bytes >> 10),
                 (unsigned long)(__ctru_heap + g_mem_ram_bytes));
    {
        s32 prio = 0;
        svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
        s64 threads = 0, priv = 0;
        svcGetProcessInfo(&threads, CUR_PROCESS_HANDLE, 7);
        svcGetProcessInfo(&priv, CUR_PROCESS_HANDLE, 2);
        hwlog_printf("sys: main prio 0x%lX tid %lu core %ld threads %lld private %lldK\n", (unsigned long)prio,
                     (unsigned long)g_main_tid, (long)svcGetProcessorID(), (long long)threads, (long long)(priv >> 10));
    }
    {
        FS_ArchiveResource ar;
        FS_SdMmcSpeedInfo si;
        Result r1 = FSUSER_GetSdmcArchiveResource(&ar), r2 = FSUSER_GetSdmcSpeedInfo(&si);
        hwlog_printf("sys: sd rc %08lX cluster %lu free %luM total %luM speed rc %08lX hs %d maxclk %d clkctrl %04X\n",
                     (unsigned long)r1, R_SUCCEEDED(r1) ? (unsigned long)ar.clusterSize : 0ul,
                     R_SUCCEEDED(r1) ? (unsigned long)((u64)ar.freeClusters * ar.clusterSize >> 20) : 0ul,
                     R_SUCCEEDED(r1) ? (unsigned long)((u64)ar.totalClusters * ar.clusterSize >> 20) : 0ul,
                     (unsigned long)r2, R_SUCCEEDED(r2) ? si.highSpeedModeEnabled : -1,
                     R_SUCCEEDED(r2) ? si.usesHighestClockRate : -1, R_SUCCEEDED(r2) ? si.sdClkCtrl : 0);
    }
    {
        struct stat st;
        int have = stat("sdmc:/3ds/dspfirm.cdc", &st) == 0;
        hwlog_printf("sys: dspfirm %s size %ld slider3d %.2f\n", have ? "present" : "MISSING",
                     have ? (long)st.st_size : 0L, (double)osGet3DSliderState());
    }
    hw_battery_line(0);
}

void hw_battery_line(u32 frame) {
    u8 lvl = 0, chg = 0, pct = 0, pctf = 0, volt = 0;
    s8 temp = 0;
    bool ad = false;
    Result r1 = ptmuInit();
    if (R_SUCCEEDED(r1)) { PTMU_GetBatteryLevel(&lvl); PTMU_GetBatteryChargeState(&chg); PTMU_GetAdapterState(&ad); ptmuExit(); }
    Result r2 = mcuHwcInit();
    if (R_SUCCEEDED(r2)) {
        MCUHWC_ReadRegister(0x0A, &temp, 1);
        MCUHWC_ReadRegister(0x0B, &pct, 1);
        MCUHWC_ReadRegister(0x0C, &pctf, 1);
        MCUHWC_GetBatteryVoltage(&volt);
        mcuHwcExit();
    }
    hwlog_printf("bat: frame %lu t %.3f level %u charging %u adapter %d pct %u.%02u mv %u temp_c %d led %02X rc %08lX %08lX\n",
                 (unsigned long)frame, (svcGetSystemTick() - g_hw_t0) / (double)SYSCLOCK_ARM11, lvl, chg, (int)ad, pct,
                 (unsigned)(pctf * 100 / 256), (unsigned)(volt * 5000 / 256), (int)temp, OS_SharedConfig->led_battery,
                 (unsigned long)r1, (unsigned long)r2);
}

/* ---- boot probes (timings only) ----------------------------------------------------- */

static void __attribute__((naked, noinline)) spin(u32 n) {
    (void)n;
    __asm__ volatile("1: subs r0, r0, #1\n\tbne 1b\n\tbx lr");
}

void hw_probes_cpu(void) {
    u64 a = svcGetSystemTick();
    for (int i = 0; i < 10000; i++) svcGetSystemTick();
    hwlog_printf("probe: tick_cost %.1f ticks/call\n", (svcGetSystemTick() - a) / 10000.0);
    a = svcGetSystemTick();
    spin(50000000);
    double ms = (svcGetSystemTick() - a) / TICKS_PER_MS;
    hwlog_printf("probe: spin 50M %.1f ms (%.0f MHz at 1 loop per cycle)\n", ms, 50000.0 / ms);
    {   /* tick rate against the wall clock (should be 268111856 Hz on every model) */
        u64 t0 = svcGetSystemTick(), m0 = osGetTime();
        svcSleepThread(200000000LL);
        u64 t1 = svcGetSystemTick(), m1 = osGetTime();
        hwlog_printf("probe: ticks_per_ms %.0f over %llu ms\n", m1 > m0 ? (double)(t1 - t0) / (double)(m1 - m0) : 0.0,
                     (unsigned long long)(m1 - m0));
    }
    u32 *buf = (u32 *)malloc(8u << 20);
    if (!buf) { hwlog_printf("probe: no 8 MB for the memory probes\n"); return; }
    u32 *perm = buf + (6u << 20) / 4; /* test area up to 4 MB, permutation after 6 MB */
    static const u32 k_sz[] = {4u << 10, 16u << 10, 32u << 10, 128u << 10, 512u << 10, 1u << 20, 2u << 20, 4u << 20};
    char out[256];
    int o = 0;
    u32 seed = 12345, sink = 0;
    for (unsigned s = 0; s < sizeof k_sz / sizeof k_sz[0]; s++) {
        u32 lines = k_sz[s] / 32;
        for (u32 i = 0; i < lines; i++) perm[i] = i;
        for (u32 i = lines - 1; i > 0; i--) {
            seed = seed * 1103515245u + 12345u;
            u32 j = (seed >> 8) % (i + 1), t = perm[i];
            perm[i] = perm[j];
            perm[j] = t;
        }
        for (u32 i = 0; i < lines; i++) buf[perm[i] * 8] = perm[(i + 1) % lines] * 8; /* one random cycle */
        u32 idx = perm[0] * 8, n = 1u << 18;
        a = svcGetSystemTick();
        for (u32 i = 0; i < n; i++) idx = buf[idx];
        u64 b = svcGetSystemTick();
        sink += idx;
        o += snprintf(out + o, sizeof out - (size_t)o, " %luK %.1f", (unsigned long)(k_sz[s] >> 10),
                      (b - a) * 1e9 / SYSCLOCK_ARM11 / n);
    }
    hwlog_printf("probe: lat_ns%s (sink %lu)\n", out, (unsigned long)(sink & 1));
    a = svcGetSystemTick();
    for (int i = 0; i < 4; i++) memcpy(buf, buf + (2u << 20) / 4, 2u << 20);
    hwlog_printf("probe: memcpy %.1f MB/s\n", 8.0 / ((svcGetSystemTick() - a) / (double)SYSCLOCK_ARM11));
    free(buf);
}

void hwlog_probe_sd_write(u8 *blk, u32 n);

void hw_probes_sd(void) {
    u8 *blk = (u8 *)malloc(64u << 10);
    if (!blk) { hwlog_printf("probe: no 64 KB for the SD probe\n"); return; }
    u32 seed = 7;
    u64 a = svcGetSystemTick();
    for (int i = 0; i < 64; i++) { /* the game's own disc path, random single sectors */
        seed = seed * 1103515245u + 12345u;
        gd_read_sectors(45150 + (seed >> 8) % 500000u, 1, blk);
    }
    u64 b = svcGetSystemTick();
    for (int i = 0; i < 128; i++) gd_read_sectors(300000 + (u32)i * 16, 16, blk); /* 4 MB sequential, 32 KB reads */
    u64 c = svcGetSystemTick();
    hwlog_printf("probe: sd rand_sector %.2f ms seq_4M %.1f ms (%.2f MB/s)\n", (b - a) / TICKS_PER_MS / 64,
                 (c - b) / TICKS_PER_MS, 4.0 / ((c - b) / (double)SYSCLOCK_ARM11));
    hwlog_probe_sd_write(blk, 64u << 10);
    free(blk);
}

/* ---- performance counters ------------------------------------------------------------ */

int g_pmu;
u32 g_pmu_set;
static u64 g_pmu_last[3];
static u64 g_pmu_t_set;
/* The event pairs, one a second in turn. The app rotates the first four; the hardware test all ten (sets 4 to 9:
 * docs/CONSOLE_TESTING.md "More measuring lines (the hardware test)"), so each of the first four gets one second in ten
 * there. */
#if HWTEST
#define PMU_SETS 10
#else
#define PMU_SETS 4
#endif
static const u32 k_pmu_ev[PMU_SETS][2] = {
    {PERFCOUNTEREVT_CORE_INST_EXECUTED, PERFCOUNTEREVT_CORE_INST_CACHE_MISS},
    {PERFCOUNTEREVT_CORE_DATA_CACHE_READ_MISS, PERFCOUNTEREVT_CORE_DATA_CACHE_WRITE_MISS},
    {PERFCOUNTEREVT_CORE_MAIN_TLB_MISS, PERFCOUNTEREVT_CORE_BRANCH_MISS_PREDICTED},
    {PERFCOUNTEREVT_CORE_STALL_BY_LACK_OF_INST, PERFCOUNTEREVT_CORE_STALL_BY_DATA_HAZARD},
#if HWTEST
    {PERFCOUNTEREVT_CORE_INST_MICRO_TLB_MISS, PERFCOUNTEREVT_CORE_DATA_MICRO_TLB_MISS},
    {PERFCOUNTEREVT_CORE_BRANCH_INST, PERFCOUNTEREVT_CORE_BRANCH_NOT_PREDICTED},
    {PERFCOUNTEREVT_CORE_PC_CHANGED, PERFCOUNTEREVT_CORE_FOLDED_INST_EXECUTED},
    {PERFCOUNTEREVT_CORE_STALL_BY_LSU_FULL, PERFCOUNTEREVT_CORE_STORE_BUFFER_DRAIN},
    {PERFCOUNTEREVT_CORE_DATA_CACHE_LINE_EVICTION, PERFCOUNTEREVT_CORE_MERGE_IN_STORE_BUFFER},
    {PERFCOUNTEREVT_CORE_DATA_CACHE_READ, PERFCOUNTEREVT_CORE_DATA_CACHE_WRITE},
#endif
};
static const char *const k_pmu_name[PMU_SETS][2] = {
    {"inst", "icmiss"}, {"dcrmiss", "dcwmiss"}, {"tlbmiss", "brmiss"}, {"stall_inst", "stall_data"},
#if HWTEST
    {"itlbmiss", "dtlbmiss"}, {"br", "brnp"}, {"pcchg", "folded"}, {"lsufull", "sbdrain"},
    {"dcevict", "sbmerge"}, {"dcread", "dcwrite"},
#endif
};
#if HWTEST
/* The New 3DS's four more SCU counters (svc.h: SCU_4 .. SCU_7, "Prod-N3DS only. IRQ line missing"), set once at
 * init and never reset: plain 32-bit counters, so the pmu: line prints the difference from the reading at the last
 * rotation (one wrap at most: the largest SCU rate seen is 21 M a second). g_pmu_scu47: they answered at init. */
static const u32 k_pmu_scu47_ev[4] = {
    PERFCOUNTEREVT_SCU_LINEFILL_HIT_FROM_CORE0, PERFCOUNTEREVT_SCU_LINE_MIGRATION,
    PERFCOUNTEREVT_SCU_LINEFILL_MISS_FROM_CORE2, PERFCOUNTEREVT_SCU_LINEFILL_HIT_FROM_CORE2};
static int g_pmu_scu47;
static u32 g_pmu_scu47_last[4];
#endif

#if HWTEST
/* The counters per phase (hw_pmuph_mark): raw readings at the previous mark, and the sums per phase this second. */
static u64 g_pph_prev[3];
static u64 g_pph_acc[PP_N][3];
static int g_pph_have;
#endif

static Result pmu_op(u64 *out, PerfCounterOperation op, u32 p1, u64 p2) {
    u64 v = 0;
    Result r = svcControlPerformanceCounter(&v, op, p1, p2);
    if (out) *out = v;
    return r;
}
static u64 pmu_get(u32 reg) { u64 v = 0; pmu_op(&v, PERFCOUNTEROP_GET_VALUE, reg, 0); return v; }

static void pmu_select(u32 set) {
#if HWTEST
    g_pmu_set = set % PMU_SETS;
    if (g_pmu_scu47)
        for (int i = 0; i < 4; i++) g_pmu_scu47_last[i] = (u32)pmu_get(PERFCOUNTERREG_SCU_4 + i);
#else
    g_pmu_set = set & 3;
#endif
    pmu_op(NULL, PERFCOUNTEROP_SET_EVENT, PERFCOUNTERREG_CORE_COUNT_REG_0, k_pmu_ev[g_pmu_set][0]);
    pmu_op(NULL, PERFCOUNTEROP_SET_EVENT, PERFCOUNTERREG_CORE_COUNT_REG_1, k_pmu_ev[g_pmu_set][1]);
    pmu_op(NULL, PERFCOUNTEROP_RESET, 0xF0007, 0xF0007); /* PMN0, PMN1, CCNT, SCU0-3: values and overflow flags */
    g_pmu_last[0] = g_pmu_last[1] = g_pmu_last[2] = 0;
    g_pmu_t_set = svcGetSystemTick();
#if HWTEST
    g_pph_have = 0; /* the counters were reset: no baseline, nothing accumulated for the old pair */
    memset(g_pph_acc, 0, sizeof g_pph_acc);
#endif
}

void hw_pmu_init(int worker_core) {
    /* Azahar has no SVC 0x3E (it would return stale registers that look like
     * success), so the counters are only used outside emulators. */
    if (g_cfg.pmu == 0 || (g_cfg.pmu < 0 && g_is_emu)) {
        hwlog_printf("sys: pmu off (%s)\n", g_cfg.pmu == 0 ? "config" : "emulator");
        return;
    }
    Result r = pmu_op(NULL, PERFCOUNTEROP_ENABLE, 0, 0), r2 = -1, r3 = -1;
    if (R_SUCCEEDED(r)) {
        r2 = pmu_op(NULL, PERFCOUNTEROP_SET_VIRTUAL_COUNTER_ENABLED, 1, 0);
        r3 = pmu_op(NULL, PERFCOUNTEROP_SET_EVENT, PERFCOUNTERREG_CORE_CYCLE_COUNTER, PERFCOUNTEREVT_CORE_CYCLE_COUNT);
        pmu_op(NULL, PERFCOUNTEROP_SET_EVENT, PERFCOUNTERREG_SCU_0, PERFCOUNTEREVT_SCU_LINEFILL_MISS_FROM_CORE0);
        pmu_op(NULL, PERFCOUNTEROP_SET_EVENT, PERFCOUNTERREG_SCU_1,
               worker_core == 3   ? PERFCOUNTEREVT_SCU_LINEFILL_MISS_FROM_CORE3
               : worker_core == 2 ? PERFCOUNTEREVT_SCU_LINEFILL_MISS_FROM_CORE2
                                  : PERFCOUNTEREVT_SCU_LINEFILL_MISS_FROM_CORE1);
        pmu_op(NULL, PERFCOUNTEROP_SET_EVENT, PERFCOUNTERREG_SCU_2, PERFCOUNTEREVT_SCU_EXTERNAL_READ);
        pmu_op(NULL, PERFCOUNTEROP_SET_EVENT, PERFCOUNTERREG_SCU_3, PERFCOUNTEREVT_SCU_EXTERNAL_WRITE);
#if HWTEST
        if (g_is_new3ds) {
            Result rs[4];
            int ok = 1;
            for (int i = 0; i < 4; i++) {
                rs[i] = pmu_op(NULL, PERFCOUNTEROP_SET_EVENT, PERFCOUNTERREG_SCU_4 + i, k_pmu_scu47_ev[i]);
                if (R_FAILED(rs[i])) ok = 0;
            }
            g_pmu_scu47 = ok;
            hwlog_printf("sys: pmu scu4-7 rc %08lX %08lX %08lX %08lX active %d (scu4 linefill hit core 0, scu5 line"
                         " migration, scu6 linefill miss core 2, scu7 linefill hit core 2)\n", (unsigned long)rs[0],
                         (unsigned long)rs[1], (unsigned long)rs[2], (unsigned long)rs[3], ok);
        }
#endif
        pmu_select(0);
        g_pmu = 1;
    }
    hwlog_printf("sys: pmu enable rc %08lX virtual rc %08lX ccnt rc %08lX active %d\n", (unsigned long)r,
                 (unsigned long)r2, (unsigned long)r3, g_pmu);
}

void hw_pmu_read(u64 *ccnt, u64 *pmn0, u64 *pmn1) {
    if (!g_pmu) { *ccnt = *pmn0 = *pmn1 = 0; return; }
    u64 v[3] = {pmu_get(PERFCOUNTERREG_CORE_CYCLE_COUNTER), pmu_get(PERFCOUNTERREG_CORE_COUNT_REG_0),
                pmu_get(PERFCOUNTERREG_CORE_COUNT_REG_1)};
    *ccnt = v[0] - g_pmu_last[0];
    *pmn0 = v[1] - g_pmu_last[1];
    *pmn1 = v[2] - g_pmu_last[2];
    memcpy(g_pmu_last, v, sizeof v);
}

void hw_pmu_next_set(u32 frame) {
    if (!g_pmu) return;
    u64 c = pmu_get(PERFCOUNTERREG_CORE_CYCLE_COUNTER), m0 = pmu_get(PERFCOUNTERREG_CORE_COUNT_REG_0),
        m1 = pmu_get(PERFCOUNTERREG_CORE_COUNT_REG_1);
    u64 s0 = pmu_get(PERFCOUNTERREG_SCU_0), s1 = pmu_get(PERFCOUNTERREG_SCU_1), s2 = pmu_get(PERFCOUNTERREG_SCU_2),
        s3 = pmu_get(PERFCOUNTERREG_SCU_3);
    u64 dt = svcGetSystemTick() - g_pmu_t_set;
    s64 mhz = 0, l2 = 0;
    hw_luma_clock(&mhz, &l2);
#if HWTEST
    char scu47[64] = "";
    if (g_pmu_scu47) {
        u32 s[4];
        for (int i = 0; i < 4; i++) s[i] = (u32)pmu_get(PERFCOUNTERREG_SCU_4 + i) - g_pmu_scu47_last[i];
        snprintf(scu47, sizeof scu47, " scu4 %lu scu5 %lu scu6 %lu scu7 %lu", (unsigned long)s[0], (unsigned long)s[1],
                 (unsigned long)s[2], (unsigned long)s[3]);
    }
#define PMU_SCU47_FMT "%s"
#define PMU_SCU47_ARG scu47,
#else
#define PMU_SCU47_FMT
#define PMU_SCU47_ARG
#endif
    hwlog_printf("pmu: frame %lu t %.3f set %lu %s %llu %s %llu ccnt %llu mhz %.1f scu0 %llu scu1 %llu scu2 %llu scu3 %llu"
                 PMU_SCU47_FMT " clk %lld l2 %lld\n",
                 (unsigned long)frame, (svcGetSystemTick() - g_hw_t0) / (double)SYSCLOCK_ARM11, (unsigned long)g_pmu_set,
                 k_pmu_name[g_pmu_set][0], (unsigned long long)m0, k_pmu_name[g_pmu_set][1], (unsigned long long)m1,
                 (unsigned long long)c, dt ? (double)c * (SYSCLOCK_ARM11 / 1e6) / (double)dt : 0.0,
                 (unsigned long long)s0, (unsigned long long)s1, (unsigned long long)s2, (unsigned long long)s3,
                 PMU_SCU47_ARG (long long)mhz, (long long)l2);
    pmu_select(g_pmu_set + 1);
}

#if HWTEST
/* ---- the main thread's waits for the sound side, as a histogram (hardware-test build; docs/CONSOLE_TESTING.md
 * "More measuring lines (the hardware test)") ----
 * core aica.c calls swait_note after each timed wait of the emulation thread (aica_sync's wait for the worker,
 * the real-time clock's hold, a full sound queue) with its length; every SWAIT_EVERY seconds the swait: lines give
 * per kind the count, the total and the longest, and the count per bucket (lower edge in microseconds). The emulation
 * thread both notes and logs: no lock. Logging only. */
#define SWAIT_EVERY 10
static const u32 k_swait_edge_us[] = {0, 50, 100, 200, 300, 400, 500, 600, 700, 800, 900, 1000, 1100, 1200, 1400,
                                      1700, 2000, 3000, 5000, 10000};
#define SWAIT_NB (sizeof k_swait_edge_us / sizeof k_swait_edge_us[0])
static u32 g_swait_n[AICA_WAIT_KINDS][SWAIT_NB];
static u64 g_swait_us[AICA_WAIT_KINDS];
static u32 g_swait_max[AICA_WAIT_KINDS];

static void swait_note(u32 kind, u64 ticks) {
    if (kind >= AICA_WAIT_KINDS) return;
    const u32 us = (u32)(ticks / (SYSCLOCK_ARM11 / 1000000u));
    u32 b = SWAIT_NB - 1;
    while (b && us < k_swait_edge_us[b]) b--;
    g_swait_n[kind][b]++;
    g_swait_us[kind] += us;
    if (us > g_swait_max[kind]) g_swait_max[kind] = us;
}

void hw_swait_init(void) {
    g_aica_wait_note = swait_note;
    hwlog_printf("sys: sound wait histogram on: swait: lines every %d s\n", SWAIT_EVERY);
}

void hw_swait_log(u32 frame) {
    static u32 secs;
    if (++secs < SWAIT_EVERY) return;
    secs = 0;
    static const char *const kn[AICA_WAIT_KINDS] = {"sync", "hold", "qfull"};
    const double t = (svcGetSystemTick() - g_hw_t0) / (double)SYSCLOCK_ARM11;
    for (int k = 0; k < AICA_WAIT_KINDS; k++) {
        u32 n = 0;
        for (u32 b = 0; b < SWAIT_NB; b++) n += g_swait_n[k][b];
        if (!n) continue;
        char line[400], *p = line;
        p += snprintf(p, sizeof line, "swait: frame %lu t %.3f secs %d kind %s waits %lu ms %.2f max_us %lu",
                      (unsigned long)frame, t, SWAIT_EVERY, kn[k], (unsigned long)n, g_swait_us[k] / 1000.0,
                      (unsigned long)g_swait_max[k]);
        for (u32 b = 0; b < SWAIT_NB; b++)
            if (g_swait_n[k][b] && p < line + sizeof line - 24)
                p += snprintf(p, (size_t)(line + sizeof line - p), " %lu:%lu", (unsigned long)k_swait_edge_us[b],
                              (unsigned long)g_swait_n[k][b]);
        *p++ = '\n';
        hwlog_write(line, (u32)(p - line));
        memset(g_swait_n[k], 0, sizeof g_swait_n[k]);
        g_swait_us[k] = 0;
        g_swait_max[k] = 0;
    }
}

/* ---- the counters per phase (hardware-test build; docs/CONSOLE_TESTING.md) ---- */

void hw_pmuph_mark(int phase) {
    if (!g_pmu || !g_cfg.whereprof) return;
    u64 v[3] = {pmu_get(PERFCOUNTERREG_CORE_CYCLE_COUNTER), pmu_get(PERFCOUNTERREG_CORE_COUNT_REG_0),
                pmu_get(PERFCOUNTERREG_CORE_COUNT_REG_1)};
    if (phase >= 0 && phase < PP_N && g_pph_have)
        for (int i = 0; i < 3; i++) g_pph_acc[phase][i] += v[i] - g_pph_prev[i];
    memcpy(g_pph_prev, v, sizeof v);
    g_pph_have = 1;
}

void hw_pmuph_log(u32 frame) {
    if (!g_pmu || !g_cfg.whereprof) return;
    static const char *const nm[PP_N] = {"emu", "ren", "prs"};
    char line[320], *p = line;
    p += snprintf(p, sizeof line, "pmuph: frame %lu set %lu", (unsigned long)frame, (unsigned long)g_pmu_set);
    for (int k = 0; k < PP_N; k++) {
        p += snprintf(p, (size_t)(line + sizeof line - p), " %s %llu %llu %llu", nm[k], (unsigned long long)g_pph_acc[k][0],
                      (unsigned long long)g_pph_acc[k][1], (unsigned long long)g_pph_acc[k][2]);
        if (p > line + sizeof line - 2) p = line + sizeof line - 2; /* (a line of 60-bit sums is 250 characters at most) */
    }
    *p++ = '\n';
    hwlog_write(line, (u32)(p - line));
    memset(g_pph_acc, 0, sizeof g_pph_acc);
}
#endif

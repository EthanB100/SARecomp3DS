/* Boot-time memory layout, configuration file, system information, boot
 * probes and ARM11 performance counters (see hw.h). */
#include "hw.h"
#include "fastapp.h"
#include "settings.h"
#include "version.h" /* SA_VERSION (the sys: build line) */

#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "core/hw/hle.h"
#include "core/hw/mem.h"
#include "core/natives/game_native.h" /* WCF_BUILT (walkcf), RTN_BUILT (routines) */
#include "core/natives/trails_on.h" /* TRL_BUILT (trails) */
#include "core/natives/game_native2.h" /* ONEPASS_BUILT (onepass) */
#include "core/natives/matrix_leaf.h" /* ML_BUILT (leaves) */
#include "core/whole.h" /* g_whole_on (whole) */
#include "core/natives/ninja_native.h" /* g_draw_skip (the draw_skip line); NJD_DEFAULT, NJD_BUILT (njdraw) */
#include "core/natives/water.h" /* WA_ALL (water) */
#include "core/recomp.h"
#include "core/sound/aica.h" /* g_aica_wait_note (the hardware test's swait: lines) */
#include "core/video/drawglue.h"

/* ---- memory layout (runs before main) ------------------------------------------
 *
 * libctru's default split cannot work here: the program image is large (with
 * the whole game's recompiled tables about 48 MiB of text and rodata), the
 * emulated main RAM takes another 16 MiB, and the old
 * fixed 48 MiB linear heap left about 2 MiB of malloc in the Old 3DS 96 MB
 * mode (and crashed before main in 64 MB mode). The 16 MiB main RAM lies at a
 * fixed address of the heap area (mem.h MEM_RAM_ADDR_3DS; it was .bss until
 * the image outgrew the code region, which ends at 0x04000000), the newlib
 * heap at the area's start gets a fixed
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
u32 g_mem_refused; /* g_mem_short 2: the address the console did not give (main() says so and stops) */
u32 g_mem_ram_bytes; /* emulated main RAM (0 in the short case) */
u32 g_mem_guard_bytes; /* the guard gap after it, and the one below the main stack (hw.h; 0 in the short case) */
u32 g_mem_stack; /* the main stack's lowest byte: the front of the newlib heap */
_Static_assert((HW_GUARD_BYTES & 0xFFFu) == 0, "the guard gap keeps the heap page-aligned");

/* The fixed-address tables (mem.h "Fixed-address tables", docs/design/fixed-tables.md "Fixed tables and the CPU struct"):
 * the code watch's byte per 32 bytes of RAM, the front cache and the RAM-test table.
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
#if MEM_RAM_AT_GUEST
_Static_assert(HW_ARM_IMM_OK(MEM_LINE_B_ADDR_3DS), "MEM_LINE_B_ADDR_3DS is not an ARM immediate");
#endif
/* the code watch's table and a page of zeros after it: a group's store test reads four of its bytes at once (mem.h mem_host_store) */
#define HW_LINE_PAGES (MEM_CODE_LINE_BYTES + 0x1000u)
/* g_ram_top: 256 bytes in a page of its own; the fast engine adds the call links' table after it (mem.h
 * MEM_CLINK_OFF_3DS, recomp.h g_recomp_clink_fe) */
#define HW_TOP_PAGE (MEM_CLINK_OFF_3DS + MEM_CLINK_ENTRIES * 16u)
#define HW_TABLES_BYTES (HW_LINE_PAGES + MEM_FRONT_BYTES + HW_TOP_PAGE)
#else
/* -DSA_NO_FIXED_TABLES (mem.h): the tables are arrays in the image, nothing extra is mapped here */
#define HW_TABLES_BYTES 0u
#endif

/* The blocks at addresses the code has compiled in, each its own MEMOP_ALLOC: main RAM, first and alone in its block (16 MiB on a 16 MiB
 * address, so that the kernel can map it in large pages), its guard gap, the tables. All lie in the heap area and apart from the newlib
 * heap's block, which is at the area's start (with main RAM there, mem.h -DSA_NO_GUEST_RAM: behind it). */
typedef struct { u32 addr, bytes; const char *name; } HwFixed;
static const HwFixed g_fixed[] = {
    {MEM_RAM_ADDR_3DS, RAM_SIZE, "main RAM"},
    {MEM_RAM_ADDR_3DS + RAM_SIZE, HW_GUARD_BYTES, "guard"},
#if SA_FIXED_TABLES
    {MEM_CODE_LINE_ADDR_3DS, HW_LINE_PAGES, "code_line"},
    {MEM_FRONT_ADDR_3DS, MEM_FRONT_BYTES, "front"},
    {MEM_TOP_ADDR_3DS, HW_TOP_PAGE, "ram_top"},
#endif
};
#define HW_FIXED_N ((u32)(sizeof g_fixed / sizeof *g_fixed))
#define HW_FIXED_BYTES (RAM_SIZE + HW_GUARD_BYTES + HW_TABLES_BYTES)
#define HW_HEAP_ADDR (MEM_RAM_AT_GUEST ? (u32)OS_HEAP_AREA_BEGIN : 0x0A000000u)
#define HW_HEAP_BLOCK(mb) (HW_GUARD_BYTES + ((u32)(mb) << 20))
#define HW_APART(a, n, b, m) ((a) + (n) <= (b) || (b) + (m) <= (a))
#define HW_IN_AREA(a, n) ((a) >= OS_HEAP_AREA_BEGIN && (a) + (n) <= OS_HEAP_AREA_END && \
                          HW_APART(a, n, HW_HEAP_ADDR, HW_HEAP_BLOCK(SA_HEAP_MB)) && HW_APART(a, n, HW_HEAP_ADDR, HW_HEAP_BLOCK(SA_HEAP_MB_O3DS)))
_Static_assert(HW_IN_AREA(MEM_RAM_ADDR_3DS, RAM_SIZE + HW_GUARD_BYTES), "main RAM must lie in the heap area, apart from the newlib heap");
#if SA_FIXED_TABLES
_Static_assert(HW_IN_AREA(MEM_CODE_LINE_ADDR_3DS, HW_LINE_PAGES) && HW_IN_AREA(MEM_FRONT_ADDR_3DS, MEM_FRONT_BYTES) &&
               HW_IN_AREA(MEM_TOP_ADDR_3DS, HW_TOP_PAGE), "the fixed tables must lie in the heap area, apart from the newlib heap");
_Static_assert(MEM_RAM_ADDR_3DS + RAM_SIZE + HW_GUARD_BYTES <= MEM_CODE_LINE_ADDR_3DS && MEM_CODE_LINE_ADDR_3DS + HW_LINE_PAGES <= MEM_FRONT_ADDR_3DS &&
               MEM_FRONT_ADDR_3DS + MEM_FRONT_BYTES <= MEM_TOP_ADDR_3DS, "main RAM and the fixed tables overlap");
#endif

/* The fixed blocks given back: for a loader that goes on in this process (__libctru_exit below), or when one was refused. */
static void fixed_unmap(u32 n) {
    u32 tmp;
    while (n--) svcControlMemory(&tmp, g_fixed[n].addr, 0, g_fixed[n].bytes, MEMOP_FREE, 0);
}
/* All of them, or none and 0. The kernel returns the address it mapped: anywhere else the code would read and write another place, so no
 * other place is ever tried. */
static int fixed_map(void) {
    for (u32 i = 0; i < HW_FIXED_N; i++) {
        u32 got = 0;
        if (R_FAILED(svcControlMemory(&got, g_fixed[i].addr, 0, g_fixed[i].bytes, MEMOP_ALLOC, MEMPERM_READ | MEMPERM_WRITE)) || got != g_fixed[i].addr) {
            g_mem_refused = g_fixed[i].addr;
            fixed_unmap(i);
            return 0;
        }
    }
    return 1;
}

/* What __system_allocateHeaps needs besides the program image: the fixed blocks, the newlib heap with its
 * guard gap, and at least 8 MiB of linear memory. */
static u32 alloc_need(u32 heap) { return HW_FIXED_BYTES + HW_GUARD_BYTES + heap + (8u << 20); }

/* guard gap j: 0 after main RAM, 1 below the main stack */
static u32 hw_gap(u32 j) { return j ? g_mem_stack - g_mem_guard_bytes : MEM_RAM_ADDR_3DS + g_mem_ram_bytes; }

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
    /* The emulated main RAM left .bss so the program image fits the code
     * region (below 0x04000000). After it lies a 4 KiB guard gap (hw.h), and
     * one below the newlib heap, whose front initSystem carves into the
     * 32 KiB main stack: a guest access that runs past the end of RAM, or a
     * stack that overflows, lands in a gap's pattern (main.c checks both
     * once per second). */
    u32 fixed = HW_FIXED_BYTES, gap = HW_GUARD_BYTES;
    g_mem_remaining = rem;
    g_mem_short = rem < alloc_need(heap) ? 1 : fixed_map() ? 0 : 2;
    if (g_mem_short) { fixed = 0; gap = 0; heap = (rem / 2) & ~0xFFFu; } /* main() explains and stops, before any RAM use */
    u32 lin = rem - fixed - gap - heap;
    __ctru_heap_size = gap + heap;   /* the exit frees __ctru_heap .. + size (__libctru_exit below) */
    if (R_FAILED(svcControlMemory(&__ctru_heap, HW_HEAP_ADDR, 0, gap + heap, MEMOP_ALLOC,
                                  MEMPERM_READ | MEMPERM_WRITE)))
        svcBreak(USERBREAK_PANIC);
#if SA_FIXED_TABLES
    if (!g_mem_short) {
        volatile u8 *top = (volatile u8 *)MEM_TOP_ADDR_3DS; /* g_ram_top (mem.h MEM_TOP_RAM): 1 for the top bytes of main RAM */
        for (u32 i = 0; i < MEM_TOP_BYTES; i++) top[i] = (u8)MEM_TOP_RAM(i);
    }
#endif
    __ctru_linear_heap_size = lin;
    if (R_FAILED(svcControlMemory(&__ctru_linear_heap, 0, 0, lin, MEMOP_ALLOC_LINEAR, MEMPERM_READ | MEMPERM_WRITE)))
        svcBreak(USERBREAK_PANIC);
    mappableInit(OS_MAP_AREA_BEGIN, OS_MAP_AREA_END);
    g_mem_ram_bytes = g_mem_short ? 0 : RAM_SIZE;
    g_mem_guard_bytes = gap;
    g_mem_stack = __ctru_heap + gap;
    for (u32 j = 0; j < 2; j++) { /* the pattern, word by word (no library call this early) */
        volatile u32 *g = (volatile u32 *)hw_gap(j);
        for (u32 i = 0; i < gap / 4; i++) g[i] = HW_GUARD_FILL * 0x01010101u;
    }
    fake_heap_start = (char *)g_mem_stack; /* initSystem carves the 32 KiB main stack off the front */
    fake_heap_end = fake_heap_start + heap;
}

/* ---- the process exit, of both apps ----
 * libctru 2.7's __libctru_exit (weak), read from its object: free the linear heap, free the application heap,
 * envDestroyHandles, __sync_fini, __system_retAddr if set (aptExitProcess for an installed title), svcExitProcess.
 * Here the same without the frees, which only a 3dsx loader that goes on in this process needs (envIsHomebrew
 * with a return address; then the fixed blocks too); the kernel frees an ending process's memory after its threads
 * are gone, so the update's worker (update.c) never runs on unmapped memory. Main thread only, at the very end;
 * nothing here waits for a worker. */
extern void (*__system_retAddr)(void);
void envDestroyHandles(void);
void __sync_fini(void);
void __libctru_exit(int rc);

void __libctru_exit(int rc) {
    (void)rc;
    if (envIsHomebrew() && __system_retAddr) { /* a loader that goes on in this process needs its memory back */
        u32 tmp = 0;
        svcControlMemory(&tmp, __ctru_linear_heap, 0, __ctru_linear_heap_size, MEMOP_FREE, 0);
        svcControlMemory(&tmp, __ctru_heap, 0, __ctru_heap_size, MEMOP_FREE, 0);
        if (!g_mem_short) fixed_unmap(HW_FIXED_N);
    }
    envDestroyHandles();
    __sync_fini();
    if (__system_retAddr) __system_retAddr();
    svcExitProcess();
}

#if SA_FIXED_TABLES
/* Boot self-check of the fixed blocks (mem_init, mem.c): each one is mapped, readable and writable from the
 * address asked for to its end (the kernel shows neighbours as one), and g_ram_top holds the table. Returns the
 * number of failures. */
int mem_fixed_tables_check(void) {
    int bad = 0;
    for (u32 i = 0; i < HW_FIXED_N; i++) {
        const HwFixed *f = &g_fixed[i];
        MemInfo mi;
        PageInfo pi;
        if (R_FAILED(svcQueryMemory(&mi, &pi, f->addr)) || mi.base_addr > f->addr || mi.base_addr + mi.size < f->addr + f->bytes ||
            (mi.perm & (MEMPERM_READ | MEMPERM_WRITE)) != (MEMPERM_READ | MEMPERM_WRITE)) {
            dc_log("mem: fixed block %s at %08X: NOT as asked (base %08X size %X perm %X)\n", f->name,
                   (unsigned)f->addr, (unsigned)mi.base_addr, (unsigned)mi.size, (unsigned)mi.perm);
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
    for (u32 j = 0; j < 2; j++) {
        const volatile u8 *g = (const volatile u8 *)hw_gap(j);
        for (u32 i = 0; i < g_mem_guard_bytes; i += 4)
            if (*(const volatile u32 *)(g + i) != HW_GUARD_FILL * 0x01010101u) {
                u32 k = i;
                while (g[k] == HW_GUARD_FILL) k++; /* the first changed byte of the word */
                return (int)(j * HW_GUARD_BYTES + k);
            }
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
    void *first = linearAlloc(128); /* libctru sets the pool up at the first call; until then it says that nothing is free */
    if (first) linearFree(first);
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
    g_cfg.hud_top_scale = 140;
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
    g_cfg.mipmake = 1; /* hw.h: levels made for textures without any */
    g_cfg.mipmake_ab = 0;
    g_cfg.texsharp = 0; /* hw.h: the GPU's own level on 3D polygons */
    g_cfg.texsharp_drill = 0;
    g_cfg.tcut = 1;
    g_cfg.tnear = 1;
    g_cfg.layers = 1;
    g_cfg.backdrop = 1;
    g_cfg.colofs = 1;
    g_cfg.colofs_ab = 0;
    g_cfg.video = 60;
    g_cfg.fps60 = 0;
    g_cfg.keep_speed = SETTINGS_ON ? KEEP_SPEED_DEFAULT : 0; /* hw.h: test builds run the game's own 2 steps */
    g_cfg.keep_speed_rule = 4; /* clock (core/fast/lagstep.h LAG_CLOCK) */
    g_cfg.tails_follows = SETTINGS_ON ? 0 : 1; /* hw.h: the play app Off, test builds the game's */
    g_cfg.boss_rings = SETTINGS_ON ? 1 : 0;    /* hw.h: the play app On, test builds the game's */
    g_cfg.skip_cutscenes = g_cfg.skip_movies = 1; /* hw.h: always 1, no key changes them */
    g_cfg.update_check = 1; /* hw.h: the play apps check at each start unless the row says Off */
    g_cfg.update_rcvbuf = 0; /* plain sockets (hw.h) */
    g_cfg.update_late = 1; /* the page may come a moment after the start's slot (hw.h) */
    g_cfg.update_wait = 20; /* short waits while a connection comes about (hw.h) */
    g_cfg.disc_core = -1;
    g_cfg.start_copy = 1; /* the start-up image from its packed copy (hw.h) */
    g_cfg.start_wait = 0; /* no waiting in front of the black picture at the start (hw.h) */
    g_cfg.gd_big = 1;  /* long disc commands with long requests (hw.h) */
    g_cfg.gd_keep = 1; /* the common files kept in memory (hw.h) */
    g_cfg.audio_ms = 0;
    g_cfg.audio_stretch = -1;
    g_cfg.audio_gain_db = 6;
    g_cfg.audio_gate = 0;
    g_cfg.audio_quiet = 1; /* silent out of HOME, the lid and the Menu (hw.h) */
    g_cfg.audio_runs = 1;  /* the mixer by channel (hw.h) */
    g_cfg.sound_output = 0; /* stereo, until the player chooses Mono in the game's own Options (hw.h) */
    /* The defaults (a config line overrides each). The
     * render build runs as a job on core 2 (render_job), the cache flush is the direct SVC (flush; the renderer's
     * init probe falls back to the GSP IPC by itself). One purpose per core (on the console the
     * main thread's sound waits tripled when the sound worker, the render job, the log writer, the disc read-ahead
     * and the sampler shared core 2): the sound worker goes to core 3 (sound_core auto: core 3,
     * then 2, then 1; start_sound), the render job stays alone on core 2, and the helper threads (log writer, where
     * sampler, bottom-screen picture loader, disc read-ahead through disc_core auto) are on core 1, under
     * the base CPU-time share (CORE1_BASE_PCT, 25%). SSAA is off (ssaa 0: without it the
     * busiest scenes took 26 instead of 45 ms of GPU time, measured at 400 dots; "ssaa=auto" or 1 turns it back on). */
    g_cfg.render_job = 1;
    g_cfg.ta_defer = 1;
    g_cfg.stripjob = 0; /* the strips' triangles made on core 0: by the render job they gained nothing (hw.h) */
    g_cfg.stripidx = HW_CFG_STRIPIDX; /* the opaque triangles drawn by index (hw.h) */
    g_cfg.flush = 1;
    g_cfg.gpu_ab = 0;
    g_cfg.log_core = 1;
    g_cfg.whp_core = 1;
    g_cfg.bg_core = 1;
    g_cfg.ndsp_core = -1; /* libctru's sound thread off the game's core: core 2 on a New 3DS (hw.h) */
    g_cfg.ssaa = 0;
    g_cfg.fbvram = -1; /* the top screen's pictures in video memory on a New 3DS (hw.h) */
    g_cfg.top800 = -1; /* no line: s3d_plan.h s3d_top800 decides (the game at 800 dots on a console, 400 in an emulator) */
    g_cfg.probe = 0;
    g_cfg.aica_bulk = 1; /* see hw.h */
    g_cfg.ta_pld = 1;
    g_cfg.calllink = 1;
    g_cfg.retlink = 1; /* the return links (hw.h) */
    g_cfg.drawglue = 1; /* the draw glue (hw.h) */
    g_cfg.proven_waits = 1; /* the proven waits (hw.h) */
    g_cfg.trifar = -1; /* the sphere query's far triangles (hw.h): not named, so on, or as the replayed recording */
    g_cfg.objfar = -1; /* the placed objects that are too far away (hw.h): the same */
    g_cfg.hidden_draw = -1; /* the drawing work of a step that is not drawn (hw.h): the same */
    g_cfg.tails_once = -1; /* Tails drawn once (hw.h): the same */
    g_cfg.water = -1; /* a sheet of water as one thing (hw.h): the same */
    g_cfg.busword = -1; /* the controller bus's list (hw.h): the same */
    g_cfg.njdraw = NJD_DEFAULT; /* the draw natives' second pass (hw.h) */
    g_cfg.njclip = NJC_DEFAULT; /* the near clip as plain code (hw.h) */
    g_cfg.offscreen = NJO_BUILT; /* what lies outside the picture is not sent (hw.h) */
    g_cfg.unseen = -1; /* a model there is left at once (hw.h): not named, so on, or as the replayed recording */
    g_cfg.leaves = ML_BUILT; /* the matrix library's leaves (hw.h) */
    g_cfg.whole = !HWTEST;   /* the whole functions (hw.h): the game runs them, the hardware test when its run file asks */
    g_cfg.cwindex = 1;
    g_cfg.walkcf = WCF_BUILT; /* the searches in closed form (hw.h) */
    g_cfg.onepass = ONEPASS_BUILT; /* the routines answered in one go (hw.h) */
    g_cfg.routines = RTN_BUILT; /* the small routines answered with less work (hw.h) */
    g_cfg.trails = TRL_BUILT; /* the glowing trails (hw.h) */
    g_cfg.tex_hold = 1;
    g_cfg.present = 1;
    g_cfg.present_early = 3; /* a held picture drawn before its turn (hw.h) */
    g_cfg.shot_nranges = 0;
    g_cfg.tsort = 2;
    g_cfg.tlocal = 2;
    g_cfg.functier = 1;
    g_cfg.buttons = 1;
    g_cfg.aspect = 1;
    g_cfg.disc_check = 1;
    g_cfg.stereo = 1; /* stereo 3D (hw.h): the slider decides */
    g_cfg.stereo_force = 0;
    g_cfg.top_switch = 0;
    g_cfg.stereo_edge = 0;
    g_cfg.stereo_zc = 50;
    g_cfg.stereo_glow = 1; /* additive near layers (the sun, its glow, the lens flare's rings) at the sky's depth */
    g_cfg.stereo_list = 1; /* the right eye's batch words: a copy of the left eye's */
    g_cfg.stereo_redraw = 1;
    g_cfg.ssaa3d = 1; /* 3D beside supersampling */
    g_cfg.stereo_drill = 0;
    g_cfg.stereo_retry = 0;
    g_cfg.stereo_split = 1;
    g_cfg.stereo_split_eps = 12; /* PVR_S3D_CUT_EPS, 0.12 px */
    g_cfg.stereo_focus = 0;
    g_cfg.stereo_cursor = 1;
    g_cfg.stereo_cullpad = 1;
    pvr_s3d_look_defaults(&g_cfg.stereo_lk);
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

#if HWTEST
/* earlydepth_grab=F,F,...: rising fields; 0 (and none kept) on anything else */
static int cfg_earlydepth_grab(const char *v) {
    u32 f[EARLYDEPTH_GRABS];
    int n = 0;
    for (const char *p = v;; p++) {
        u32 a = 0;
        int d = 0;
        while (*p >= '0' && *p <= '9' && d < 9) a = a * 10u + (u32)(*p++ - '0'), d++;
        if (!d || n == EARLYDEPTH_GRABS || (n && a <= f[n - 1]) || (*p && *p != ',')) {
            g_cfg.earlydepth_ngrab = 0;
            return 0;
        }
        f[n++] = a;
        if (!*p) break;
    }
    memcpy(g_cfg.earlydepth_field, f, (size_t)n * sizeof f[0]);
    g_cfg.earlydepth_ngrab = n;
    return 1;
}
/* Config movie_lose: PICTURE,KICKS, two numbers of at most 6 digits. 1 if v is one, else nothing is lost. */
static int cfg_movie_lose(const char *v) {
    int f[2] = {0, 0};
    for (int i = 0; i < 2; i++, v++) {
        int d = 0;
        while (*v >= '0' && *v <= '9' && d < 7) f[i] = f[i] * 10 + (*v++ - '0'), d++;
        if (!d || d == 7 || *v != (i ? 0 : ',')) { f[1] = 0; break; }
    }
    g_cfg.movie_lose_at = f[0];
    g_cfg.movie_lose_n = f[1];
    return f[1] > 0;
}
#endif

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
    else if (!strcasecmp(k, "hud_top_scale")) {
        if (x >= 100 && x <= 200) g_cfg.hud_top_scale = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "hud_gauge")) g_cfg.hud_gauge = !strcasecmp(v, "center") || !strcasecmp(v, "centre") || x > 0;
    else if (!strcasecmp(k, "bottom_bg")) /* 2, "froggy" and "normal" are values of earlier test builds: On */
        g_cfg.bottom_bg = x > 0 || !strcasecmp(v, "froggy") || !strcasecmp(v, "normal");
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
    } else if (!strcasecmp(k, "present_early")) { /* a held picture drawn before its turn (hw.h): 0 to 3 exactly */
        if (!strcmp(v, "0") || !strcmp(v, "1") || !strcmp(v, "2") || !strcmp(v, "3")) g_cfg.present_early = x;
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
    else if (!strcasecmp(k, "top800")) { /* the 800-dot top screen (hw.h): 0 or 1 exactly */
        if (!strcmp(v, "0") || !strcmp(v, "1")) g_cfg.top800 = x;
        else cfg_unknown(k, v);
    }
    else if (!strcasecmp(k, "fbvram")) { /* the top screen's pictures in video memory (hw.h): 0, 1 or auto exactly */
        if (!strcmp(v, "0") || !strcmp(v, "1") || !strcasecmp(v, "auto")) g_cfg.fbvram = x;
        else cfg_unknown(k, v);
    }
    else if (!strcasecmp(k, "mipflat")) {
        if (!strcmp(v, "0") || !strcmp(v, "1")) g_cfg.mipflat = x;
        else cfg_unknown(k, v);
    }
    else if (!strcasecmp(k, "mipmake")) { /* hw.h: 0, 1 or 2 exactly */
        if (v[0] >= '0' && v[0] <= '2' && !v[1]) g_cfg.mipmake = v[0] - '0';
        else cfg_unknown(k, v);
    }
    else if (!strcasecmp(k, "mipmake_ab")) {
        if (v[0] >= '0' && v[0] <= '9' && strlen(v) <= 4 && x >= 0) g_cfg.mipmake_ab = x;
        else cfg_unknown(k, v);
    }
    else if (!strcasecmp(k, "texsharp")) { /* quarters of a level (hw.h): 0 to 4 exactly */
        if (v[0] >= '0' && v[0] <= '4' && !v[1]) g_cfg.texsharp = v[0] - '0';
        else cfg_unknown(k, v);
    }
    else if (!strcasecmp(k, "texsharp_drill")) {
        if (v[0] >= '0' && v[0] <= '9' && strlen(v) <= 6 && x >= 0) g_cfg.texsharp_drill = x;
        else cfg_unknown(k, v);
    }
    else if (!strcasecmp(k, "tcut")) {
        if (!strcmp(v, "0") || !strcmp(v, "1") || !strcmp(v, "2")) g_cfg.tcut = x;
        else cfg_unknown(k, v);
    }
    else if (!strcasecmp(k, "tnear")) {
        if (!strcmp(v, "0") || !strcmp(v, "1")) g_cfg.tnear = x;
        else cfg_unknown(k, v);
    }
    else if (!strcasecmp(k, "layers")) {
        if (!strcmp(v, "0") || !strcmp(v, "1")) g_cfg.layers = x;
        else cfg_unknown(k, v);
    }
    else if (!strcasecmp(k, "backdrop")) {
        if (!strcmp(v, "0") || !strcmp(v, "1")) g_cfg.backdrop = x;
        else cfg_unknown(k, v);
    }
    else if (!strcasecmp(k, "colofs")) {
        if (!strcmp(v, "0") || !strcmp(v, "1")) g_cfg.colofs = x;
        else cfg_unknown(k, v);
    }
    else if (!strcasecmp(k, "colofs_ab")) {
        if (v[0] >= '0' && v[0] <= '9' && strlen(v) <= 4 && x >= 0) g_cfg.colofs_ab = x;
        else cfg_unknown(k, v);
    }
    else if (!strcasecmp(k, "start_copy")) g_cfg.start_copy = x != 0;
    else if (!strcasecmp(k, "start_wait")) {
        if (!strcmp(v, "0") || !strcmp(v, "1")) g_cfg.start_wait = x;
        else cfg_unknown(k, v);
    }
    else if (!strcasecmp(k, "gd_big")) g_cfg.gd_big = x != 0;
    else if (!strcasecmp(k, "gd_keep")) g_cfg.gd_keep = x != 0;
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
    } else if (!strcasecmp(k, "boss_rings")) { /* 0|1 (also the words), exactly: a typo keeps the default */
        if (!strcmp(v, "0") || !strcasecmp(v, "off") || !strcasecmp(v, "no") || !strcasecmp(v, "false"))
            g_cfg.boss_rings = 0;
        else if (!strcmp(v, "1") || !strcasecmp(v, "on") || !strcasecmp(v, "yes") || !strcasecmp(v, "true"))
            g_cfg.boss_rings = 1;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "update_check")) { /* 0|1 (also the words), exactly: a typo keeps the default */
        if (!strcmp(v, "0") || !strcasecmp(v, "off") || !strcasecmp(v, "no") || !strcasecmp(v, "false"))
            g_cfg.update_check = 0;
        else if (!strcmp(v, "1") || !strcasecmp(v, "on") || !strcasecmp(v, "yes") || !strcasecmp(v, "true"))
            g_cfg.update_check = 1;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "update_late")) { /* 0|1 exactly */
        if (!strcmp(v, "0") || !strcmp(v, "1")) g_cfg.update_late = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "update_wait")) { /* 0, or 5 to 1000 ms */
        if ((x == 0 && !strcmp(v, "0")) || (x >= 5 && x <= 1000)) g_cfg.update_wait = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "update_test_version")) { /* a test key (hw.h): N.N.N, digits and two dots */
        size_t n = strlen(v);
        int ok = n > 0 && n < sizeof g_cfg.update_test_version, dots = 0;
        for (size_t i = 0; ok && i < n; i++) {
            if (v[i] == '.') ok = ++dots <= 2 && i > 0 && v[i - 1] != '.' && i + 1 < n;
            else ok = v[i] >= '0' && v[i] <= '9';
        }
        if (ok && dots == 2) memcpy(g_cfg.update_test_version, v, n + 1);
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "update_install_overwrite")) { /* a test key (hw.h): 0|1 exactly */
        if (!strcmp(v, "0")) g_cfg.update_install_overwrite = 0;
        else if (!strcmp(v, "1")) g_cfg.update_install_overwrite = 1;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "update_rcvbuf")) { /* a test key (hw.h): 0, or 1 KB to 1 MB */
        if ((x == 0 && !strcmp(v, "0")) || (x >= 1024 && x <= 0x100000))
            g_cfg.update_rcvbuf = x, g_cfg.update_rcvbuf_given = 1;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "keep_speed_rule")) { /* a test key (hw.h): clock | behind | selective | always */
        if (!strcasecmp(v, "clock")) g_cfg.keep_speed_rule = 4;
        else if (!strcasecmp(v, "behind")) g_cfg.keep_speed_rule = 3;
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
    else if (!strcasecmp(k, "stripjob")) g_cfg.stripjob = x;
    else if (!strcasecmp(k, "stripidx")) g_cfg.stripidx = x;
    /* native3: a switch of older builds (a third native set), not in this version. A line of an old config.txt
     * does nothing: 0 is quiet, any other value is listed as unknown (the sys: config line) */
    else if (!strcasecmp(k, "native3")) { if (x) cfg_unknown(k, v); }
    else if (!strcasecmp(k, "cwindex")) g_cfg.cwindex = x;
    /* a mask; a word (on, yes, true, auto) means every search that is built, off, no, false none */
    else if (!strcasecmp(k, "walkcf"))
        g_cfg.walkcf = (*v >= '0' && *v <= '9') || *v == '-' || *v == '+' ? x : x ? WCF_BUILT : 0;
    else if (!strcasecmp(k, "onepass")) /* the same: a mask, or a word for all or none */
        g_cfg.onepass = (*v >= '0' && *v <= '9') || *v == '-' || *v == '+' ? x : x ? ONEPASS_BUILT : 0;
    else if (!strcasecmp(k, "routines")) /* the same: a mask, or a word for all or none */
        g_cfg.routines = (*v >= '0' && *v <= '9') || *v == '-' || *v == '+' ? x : x ? RTN_BUILT : 0;
    else if (!strcasecmp(k, "trails")) /* the same: a mask, or a word for all or none */
        g_cfg.trails = (*v >= '0' && *v <= '9') || *v == '-' || *v == '+' ? x : x ? TRL_BUILT : 0;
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
    else if (!strcasecmp(k, "trifar")) g_cfg.trifar = x;
    else if (!strcasecmp(k, "objfar")) g_cfg.objfar = x;
    else if (!strcasecmp(k, "hidden_draw")) g_cfg.hidden_draw = x;
    else if (!strcasecmp(k, "tails_once")) g_cfg.tails_once = x;
    else if (!strcasecmp(k, "water")) g_cfg.water = !strcasecmp(v, "on") ? WA_ALL : x; /* a number is the mask */
    else if (!strcasecmp(k, "busword")) g_cfg.busword = x;
    else if (!strcasecmp(k, "njdraw")) /* a number is the mask; a word is all or nothing: on = the default bits */
        g_cfg.njdraw = (*v >= '0' && *v <= '9') || *v == '-' || *v == '+' ? x : x ? NJD_DEFAULT : 0;
    else if (!strcasecmp(k, "njclip")) /* the same */
        g_cfg.njclip = (*v >= '0' && *v <= '9') || *v == '-' || *v == '+' ? x : x ? NJC_DEFAULT : 0;
    else if (!strcasecmp(k, "offscreen")) /* the same */
        g_cfg.offscreen = (*v >= '0' && *v <= '9') || *v == '-' || *v == '+' ? x : x ? NJO_BUILT : 0;
    else if (!strcasecmp(k, "unseen")) g_cfg.unseen = x;
    else if (!strcasecmp(k, "leaves")) /* the same: on = every form that is built */
        g_cfg.leaves = (*v >= '0' && *v <= '9') || *v == '-' || *v == '+' ? x : x ? ML_BUILT : 0;
    else if (!strcasecmp(k, "whole")) g_cfg.whole = x;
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
    } else if (!strcasecmp(k, "aspect")) { /* stretch: the picture fills the top screen; 4:3 (or 43): bars */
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
    } else if (!strcasecmp(k, "audio_quiet")) { /* 0|1 exactly */
        if (!strcmp(v, "0") || !strcmp(v, "1")) g_cfg.audio_quiet = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "sound_output")) { /* the game's own Sound Output (hw.h) */
        if (!strcasecmp(v, "stereo") || !strcasecmp(v, "mono")) g_cfg.sound_output = !strcasecmp(v, "mono");
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "audio_runs")) { /* 0|1 exactly */
        if (!strcmp(v, "0") || !strcmp(v, "1")) g_cfg.audio_runs = x;
        else cfg_unknown(k, v);
    }
    /* stereo 3D (hw.h): stereo (also settings.txt's) and the test keys; a value out of range keeps the default. The
     * keys of the earlier 3D settings (stereo_depth, stereo_pop, stereo_look, stereo_strong) and their test keys
     * (stereo_flat, stereo_window, stereo_e_*, stereo_strong_px) are gone: a line of them is an unknown key, named in the
     * log and otherwise ignored */
    else if (!strcasecmp(k, "stereo")) {
        if (!strcmp(v, "0") || !strcmp(v, "1")) g_cfg.stereo = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "stereo_force")) { /* (held to the slider's top when used: pvr_c3d.c s3d_full_px) */
        if (x >= 0 && x <= 24) g_cfg.stereo_force = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "top_switch")) {
        if (!strcmp(v, "0") || (x >= 2 && x <= 3600)) g_cfg.top_switch = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "stereo_edge")) {
        if (x >= 0 && x <= 16) g_cfg.stereo_edge = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "stereo_zc")) {
        if (x >= 5 && x <= 200) g_cfg.stereo_zc = x;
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
    } else if (!strcasecmp(k, "ssaa3d")) {
        if (!strcmp(v, "0") || !strcmp(v, "1")) g_cfg.ssaa3d = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "stereo_drill")) {
        if (!strcmp(v, "0") || !strcmp(v, "1")) g_cfg.stereo_drill = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "stereo_retry")) {
        if (!strcmp(v, "0") || !strcmp(v, "1")) g_cfg.stereo_retry = x;
        else cfg_unknown(k, v);
    }
    /* the cut, the focus, the cursor, the cull's margin; and the look's table values (stereo_k_<kind>:
     * pvr_s3d_look_key's words) */
    else if (!strcasecmp(k, "stereo_split")) {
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
    } else if (!strcasecmp(k, "stereo_cullpad")) {
        if (!strcmp(v, "0") || !strcmp(v, "1")) g_cfg.stereo_cullpad = x;
        else cfg_unknown(k, v);
    } else if (!strncasecmp(k, "stereo_k_", 9)) {
        char lk[40];
        size_t n = strlen(k);
        if (n >= sizeof lk) n = sizeof lk - 1;
        for (size_t i = 0; i < n; i++) lk[i] = (char)(k[i] >= 'A' && k[i] <= 'Z' ? k[i] - 'A' + 'a' : k[i]);
        lk[n] = 0;
        if (!pvr_s3d_look_key(&g_cfg.stereo_lk, lk, v)) cfg_unknown(k, v);
    }
    else if (!strcasecmp(k, "ndsp_core")) { /* 0, 2, 3 or auto exactly (audio.c) */
        if (!strcmp(v, "0") || !strcmp(v, "2") || !strcmp(v, "3") || !strcasecmp(v, "auto")) g_cfg.ndsp_core = x;
        else cfg_unknown(k, v);
    }
#if HWTEST
    else if (!strcasecmp(k, "draw_skip")) { /* 0, 1, 2 or 3 exactly (core ninja_native.h): a measuring key */
        if (!strcmp(v, "0") || !strcmp(v, "1") || !strcmp(v, "2") || !strcmp(v, "3")) g_cfg.draw_skip = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "keymix")) { /* 0, 1, 2 or 3 exactly (core keymix.h): the switch mixer, a measuring key */
        if (!strcmp(v, "0") || !strcmp(v, "1") || !strcmp(v, "2") || !strcmp(v, "3")) g_cfg.keymix = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "earlydepth")) { /* 0 to 4 exactly: the early depth probe (earlydepth.h) */
        if (v[0] >= '0' && v[0] <= '4' && !v[1]) g_cfg.earlydepth = x;
        else cfg_unknown(k, v);
    } else if (!strcasecmp(k, "earlydepth_grab")) {
        if (!cfg_earlydepth_grab(v)) cfg_unknown(k, v);
    } else if (!strcasecmp(k, "movie_lose")) {
        if (!cfg_movie_lose(v)) cfg_unknown(k, v);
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
    /* A forced 3D strength is a test key: the apps share config.txt, and one left there after a test would follow the
     * player. The play app refuses it. */
    if (!LOG_ALWAYS && g_cfg.stereo_force) { cfg_ignored("stereo_force"); g_cfg.stereo_force = 0; }
    if (!LOG_ALWAYS && g_cfg.top_switch) { cfg_ignored("top_switch"); g_cfg.top_switch = 0; } /* the same */
    /* the guard's drill turns 3D off at the next start of either app: the hardware test's only */
    if (!LOG_ALWAYS && g_cfg.stereo_drill) { cfg_ignored("stereo_drill"); g_cfg.stereo_drill = 0; }
    if (!LOG_ALWAYS && g_cfg.mipmake_ab) { cfg_ignored("mipmake_ab"); g_cfg.mipmake_ab = 0; }
    if (!LOG_ALWAYS && g_cfg.colofs_ab) { cfg_ignored("colofs_ab"); g_cfg.colofs_ab = 0; }
    if (!LOG_ALWAYS && g_cfg.texsharp_drill) { cfg_ignored("texsharp_drill"); g_cfg.texsharp_drill = 0; }
    /* the guard's retry key deletes its file at every start: left in the shared config.txt it would bring 3D back
     * after every hang. In the play app a stop lasts until another build tries 3D again, or the file is deleted */
    if (!LOG_ALWAYS && g_cfg.stereo_retry) { cfg_ignored("stereo_retry"); g_cfg.stereo_retry = 0; }
    if (g_cfg.core1_limit < 5) g_cfg.core1_limit = 5;
    if (g_cfg.core1_limit > 89) g_cfg.core1_limit = 89;
    if (g_cfg.render_job < 0) g_cfg.render_job = 0;
    if (g_cfg.render_job > 1) g_cfg.render_job = 1;
    if (g_cfg.ta_defer < 0) g_cfg.ta_defer = 0;
    if (g_cfg.ta_defer > 1) g_cfg.ta_defer = 1;
    g_cfg.stripjob = g_cfg.stripjob > 0;
    if (g_cfg.stripidx < 0) g_cfg.stripidx = 0;
    if (g_cfg.stripidx > 2) g_cfg.stripidx = 2;
    g_cfg.aica_bulk = g_cfg.aica_bulk != 0;
    g_cfg.ta_pld = g_cfg.ta_pld != 0;
    g_cfg.calllink = g_cfg.calllink != 0;
    g_cfg.retlink = g_cfg.retlink != 0;
    g_cfg.drawglue = g_cfg.drawglue != 0;
    g_cfg.proven_waits = g_cfg.proven_waits != 0;
    g_cfg.trifar = g_cfg.trifar < 0 ? -1 : g_cfg.trifar != 0;
    g_cfg.objfar = g_cfg.objfar < 0 ? -1 : g_cfg.objfar != 0;
    g_cfg.hidden_draw = g_cfg.hidden_draw < 0 ? -1 : g_cfg.hidden_draw != 0;
    g_cfg.tails_once = g_cfg.tails_once < 0 ? -1 : g_cfg.tails_once != 0;
    g_cfg.water = g_cfg.water < 0 ? -1 : g_cfg.water & WA_ALL;
    g_cfg.busword = g_cfg.busword < 0 ? -1 : g_cfg.busword != 0;
    if (g_cfg.njdraw < 0) g_cfg.njdraw = 0;
    g_cfg.njdraw &= NJD_BUILT; /* only the changes that are built: the log shows no bit that does nothing */
    if (g_cfg.njclip < 0) g_cfg.njclip = 0;
    g_cfg.njclip &= NJC_BUILT;
    g_nj_clip = g_cfg.njclip; /* the same */
    if (g_cfg.offscreen < 0) g_cfg.offscreen = 0;
    g_cfg.offscreen &= NJO_BUILT;
    g_offscreen = g_cfg.offscreen; /* the same (read at every model) */
    g_cfg.unseen = g_cfg.unseen < 0 ? -1 : g_cfg.unseen != 0; /* (main.c decides it, with the replay's state) */
    g_nj_draw = g_cfg.njdraw; /* in force from here (read at every run of the natives; exact whichever value) */
    if (g_cfg.leaves < 0) g_cfg.leaves = 0;
    g_cfg.leaves &= ML_BUILT;
    g_mx_leaf = g_cfg.leaves; /* in force from here (read when a block is looked up; exact whichever value) */
    g_cfg.whole = g_cfg.whole != 0;
    g_whole_on = g_cfg.whole; /* the same */
    g_cfg.cwindex = g_cfg.cwindex != 0;
    if (g_cfg.walkcf < 0) g_cfg.walkcf = 0;
    g_cfg.walkcf &= WCF_BUILT; /* only the searches that are built: the log shows no bit that does nothing */
    g_walkcf_on = g_cfg.walkcf; /* in force from here (read at every run of the searches; exact whichever value) */
    if (g_cfg.onepass < 0) g_cfg.onepass = 0;
    g_cfg.onepass &= ONEPASS_BUILT;
    g_onepass = g_cfg.onepass; /* the same */
    if (g_cfg.routines < 0) g_cfg.routines = 0;
    g_cfg.routines &= RTN_BUILT;
    g_routines = g_cfg.routines; /* the same; bits 2, 8, 256, 512, 1024 and those from 4096 up are read when the game first enters those routines */
    if (g_cfg.trails < 0) g_cfg.trails = 0;
    g_cfg.trails &= TRL_BUILT;
    g_trails = g_cfg.trails; /* the same (read when a routine is looked up) */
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
    cfg_finish(); /* the defaults in force too: with no file to read (the very first start) nothing below would do it */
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
    hwlog_printf("sys: bottom fps %d hud top scale %d%%\n", g_cfg.bottom_fps, g_cfg.hud_top_scale);
    int slider_on = 0; /* the slider's line as it is now: its low end and its top */
    hwlog_printf("sys: stereo %d slider %.1f..%.0f px force %d edge %d zc %d glow %d list %d redraw %d drill %d "
                 "retry %d ssaa3d %d switch %d\n", g_cfg.stereo, (double)pvr_s3d_slider_px(PVR_S3D_SL_ON, &slider_on),
                 (double)pvr_s3d_slider_px(1.0f, &slider_on), g_cfg.stereo_force,
                 g_cfg.stereo_edge, g_cfg.stereo_zc, g_cfg.stereo_glow, g_cfg.stereo_list, g_cfg.stereo_redraw,
                 g_cfg.stereo_drill, g_cfg.stereo_retry, g_cfg.ssaa3d, g_cfg.top_switch);
    {   /* the look ("by scene", always) and its table (Zc per kind: stage field boss garden subgame sandhill pause
         * results menus), the cut, the focus, the cursor, the cull's margin */
        const PvrS3dLookCfg *l = &g_cfg.stereo_lk;
        hwlog_printf("sys: stereo2 look %d split %d eps %d focus %d cursor %d cullpad %d k %g %g %g %g %g %g %g %g %g\n",
                     PVR_S3D_LOOK_K, g_cfg.stereo_split, g_cfg.stereo_split_eps, g_cfg.stereo_focus,
                     g_cfg.stereo_cursor, g_cfg.stereo_cullpad,
                     (double)l->k_zc[PVR_S3D_KIND_STAGE], (double)l->k_zc[PVR_S3D_KIND_FIELD],
                     (double)l->k_zc[PVR_S3D_KIND_BOSS], (double)l->k_zc[PVR_S3D_KIND_GARDEN],
                     (double)l->k_zc[PVR_S3D_KIND_SUBGAME], (double)l->k_zc[PVR_S3D_KIND_SANDHILL],
                     (double)l->k_zc[PVR_S3D_KIND_PAUSE], (double)l->k_zc[PVR_S3D_KIND_RESULTS],
                     (double)l->k_zc[PVR_S3D_KIND_MENUS]);
    }
    hwlog_printf("sys: keep game speed %d rule %s\n", g_cfg.keep_speed,
                 g_cfg.keep_speed_rule == 1 ? "always" : g_cfg.keep_speed_rule == 2 ? "selective"
                 : g_cfg.keep_speed_rule == 3 ? "behind" : "clock");
    hwlog_printf("sys: tails follows %d\n", g_cfg.tails_follows);
    hwlog_printf("sys: boss rings %d\n", g_cfg.boss_rings);
    hwlog_printf("sys: update check %d rcvbuf %d late page %d wait %d%s%s%s\n", g_cfg.update_check, g_cfg.update_rcvbuf,
                 g_cfg.update_late, g_cfg.update_wait, g_cfg.update_test_version[0] ? " test version " : "",
                 g_cfg.update_test_version,
                 g_cfg.update_install_overwrite ? " install overwrite" : "");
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
    hwlog_printf("sys: stripjob %d (the strips' triangles made by the render job) stripidx %d (the opaque ones drawn by index);"
                 " the c3d: render job line says what is in force\n", g_cfg.stripjob, g_cfg.stripidx);
#if HWTEST
    /* the switch in force (core ninja_native.h), not only the config field */
    hwlog_printf("sys: draw_skip %d config %d (a measuring key: bit 1 no lighting, bit 2 no fused strip vertices;"
                 " the picture is wrong while it is on)\n", g_draw_skip, g_cfg.draw_skip);
    hwlog_printf("sys: keymix %d (a measuring key: 1 turns the switches of its table on or off from picture to picture,"
                 " 2 gives the render job extra work, 3 both)\n", g_cfg.keymix);
    hwlog_printf("sys: earlydepth %d (the early depth probe after the run) pictures to write %d\n", g_cfg.earlydepth, g_cfg.earlydepth_ngrab);
    if (g_cfg.movie_lose_n)
        hwlog_printf("sys: movie_lose %d,%d (a test: so many wake-ups of the film worker are lost on purpose from that picture on)\n",
                     g_cfg.movie_lose_at, g_cfg.movie_lose_n);
#endif
    /* the switch in force, not the config field: the line cannot say what does not run */
    hwlog_printf("sys: walkcf %d (searches answered in one go: 1 2 key lists, 4 objects near, 8 items, 16 motion keys,"
                 " 32 key table; built %d)\n", g_walkcf_on, WCF_BUILT);
    hwlog_printf("sys: onepass %d (routines answered in one go: 1 vertex normals, 2 draw context, 4 mesh sets, 8 models,"
                 " 16 asin and atan2, 32 small see-through models; built %d)\n", g_onepass, ONEPASS_BUILT);
    hwlog_printf("sys: routines %d (small routines with less work: 1 joint search, 2 path walk, 4 objects coming near,"
                 " 8 objects staying, 16 video memory copy, 32 record scan, 64 unpacker, 128 record search, 256 polygon header,"
                 " 512 the header handed over, 1024 pairs of objects, 2048 long lines, 4096 one item of a sprite's state, 8192 a sprite"
                 " drawn, 16384 level pieces that move, 32768 lights entered many times; built %d)\n", g_routines, RTN_BUILT);
    hwlog_printf("sys: trails %d (glowing trails: 1 their polygons, 2 the steps of Tails' own, 4 plain models; built %d)\n", g_trails, TRL_BUILT);
    hwlog_printf("sys: njdraw %d (the draw natives' second pass; bits 1 2 4 8, built %d)\n", g_nj_draw, NJD_BUILT);
    hwlog_printf("sys: njclip %d (the near clip as plain code: 1 triangles in front skipped, 2 the cutting, 4 whole strips;"
                 " built %d)\n", g_nj_clip, NJC_BUILT);
    hwlog_printf("sys: offscreen %d (what lies outside the picture is not sent: 1 models, 2 models at the near plane,"
                 " 4 triangles cut by it; built %d)\n", g_offscreen, NJO_BUILT);
    hwlog_printf("sys: leaves %d (the matrix library's short routines, lean; built %d)\n", g_mx_leaf, ML_BUILT);
    hwlog_printf("sys: whole %d (routines translated in one piece; in this build %u)\n", g_whole_on, g_whole_row_count);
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
    hwlog_printf("sys: fast config card %d replay_any %d audio_clock %s audio_hold_ms %d audio_quiet %d audio_runs %d refused%s\n", g_cfg.card,
                 g_cfg.replay_any,
                 g_cfg.fast_audio_clock < 0 ? (HWTEST ? "emulated(default)" : "real(default)")
                                            : g_cfg.fast_audio_clock ? "real" : "emulated",
                 g_cfg.fast_audio_hold_ms, g_cfg.audio_quiet, g_cfg.audio_runs, g_cfg_ignored[0] ? g_cfg_ignored : " -");
}

/* ---- system information -------------------------------------------------------- */

int g_is_new3ds, g_is_emu, g_is_luma;
u8 g_sys_model = 0xFF;
Result g_sys_model_rc;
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
    /* the console model (stereo 3D: the 2DS family has no 3D screen); its own cfgu session, as the boot header's was */
    g_sys_model = 0xFF;
    g_sys_model_rc = cfguInit();
    if (R_SUCCEEDED(g_sys_model_rc)) {
        if (R_FAILED(CFGU_GetSystemModel(&g_sys_model))) g_sys_model = 0xFF;
        cfguExit();
    }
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
                 " flavour %s version %s\n",
                 g_build_id, g_build_flags, HWTEST, g_recomp_block_count, g_recomp_enabled,
                 envIsHomebrew() ? "3dsx" : "cia", (unsigned long long)tid, (unsigned long)rt, hwlog_run_number(),
                 SA_FLAVOUR, SA_VERSION);
    {   /* the engine of this session: the app replays only recordings that name it (fastapp.h) */
        char el[96];
        fast_engine_line(el, sizeof el);
        hwlog_write(el, (u32)strlen(el));
    }
    hwlog_printf("sys: model %s cfg_model %u (rc %08lX) running_hw %u unit_info %u env_info %u\n",
                 g_is_new3ds ? "New3DS" : "Old3DS", g_sys_model, (unsigned long)g_sys_model_rc, OS_SharedConfig->running_hw,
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
    /* size: the newlib heap's block with its guard gap; ram, guard at: the emulated RAM's own block and the gap after it */
    hwlog_printf("sys: heap %08lX size %luK free %luK used %luK linear %08lX size %luK free %luK ballast %luK vramfree %luK"
                 " ram %luK guard %luK at %08lX\n",
                 (unsigned long)__ctru_heap, (unsigned long)(__ctru_heap_size >> 10), (unsigned long)(hw_heap_free() >> 10),
                 (unsigned long)(hw_heap_used() >> 10), (unsigned long)__ctru_linear_heap,
                 (unsigned long)(__ctru_linear_heap_size >> 10), (unsigned long)(linearSpaceFree() >> 10),
                 (unsigned long)(g_linear_ballast >> 10), (unsigned long)(vramSpaceFree() >> 10),
                 (unsigned long)(g_mem_ram_bytes >> 10), (unsigned long)(g_mem_guard_bytes >> 10),
                 (unsigned long)(MEM_RAM_ADDR_3DS + g_mem_ram_bytes));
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

/* What one request to the card costs by its size, from 12 places all over the disc image; then 512 sectors in a row in
 * requests of that size (the MB/s count the 2,048 bytes the game takes of a sector). */
static void probe_sd_requests(u32 seed) {
    static const u32 k_n[] = {16, 64, 128};
    u8 *raw = (u8 *)malloc(128 * 2352);
    if (!raw) { hwlog_printf("probe: no 294 KB for the SD requests\n"); return; }
    for (unsigned s = 0; s < sizeof k_n / sizeof k_n[0]; s++) {
        const u32 n = k_n[s];
        u32 places = 0, rows = 0;
        u64 sum = 0, most = 0;
        for (int i = 0; i < 12; i++) {
            seed = seed * 1103515245u + 12345u;
            const u64 a = svcGetSystemTick();
            const int ok = gd_probe_read(45150 + (seed >> 8) % 500000u, n, raw);
            const u64 t = svcGetSystemTick() - a;
            if (!ok) continue;
            places++;
            sum += t;
            if (t > most) most = t;
        }
        seed = seed * 1103515245u + 12345u;
        const u32 at = 45150 + (seed >> 8) % 500000u;
        const u64 a = svcGetSystemTick();
        for (u32 k = 0; k < 512; k += n) rows += gd_probe_read(at + k, n, raw) ? n : 0;
        const double row = (svcGetSystemTick() - a) / TICKS_PER_MS, one = places ? sum / TICKS_PER_MS / places : 0.0;
        hwlog_printf("probe: sd request %lu sectors: %lu places, mean %.2f ms, longest %.2f ms (%.2f MB/s); %lu in a row %.1f ms"
                     " (%.2f MB/s)\n", (unsigned long)n, (unsigned long)places, one, most / TICKS_PER_MS,
                     one > 0 ? n / 512.0 / one * 1000.0 : 0.0, (unsigned long)rows, row, row > 0 ? rows / 512.0 / row * 1000.0 : 0.0);
    }
    free(raw);
}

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
    probe_sd_requests(seed);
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

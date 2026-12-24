#include "core/hw/mem.h"
#include "core/recomp.h" /* MEM_FRONT_BYTES (the boot log of the 3DS's fixed tables) */
#include "core/census.h"
#include "core/hw/dc_hw.h"
#include "core/sh4.h"
#include "core/sound/arm7.h"
#include "core/sound/aica.h"

#include <stdlib.h>

#ifndef __3DS__
/* 3DS: at a fixed heap address instead (mem.h). 64-byte aligned (the native
 * blocks' 32-byte vector loads), and RAM_PAD bytes of RAM_PAD_FILL after it:
 * every access masks only its start address, so a misaligned access at the
 * last 1-3 bytes of RAM (only crafted guest code does that) touches the
 * padding, not the host data that follows the array, and reads what the 3DS
 * reads from its guard gap there (mem.h). */
#if !MEM_RAM_AT_GUEST
_Alignas(64) u8 g_ram_arr[RAM_SIZE + RAM_PAD];
#endif

int mem_pad_check(void) {
    for (u32 i = 0; i < RAM_PAD; i++)
        if (g_ram_arr[RAM_SIZE + i] != RAM_PAD_FILL) return (int)i;
    return -1;
}
#endif
u8 *g_ram = g_ram_arr;
u8 *g_vram;
u8 *g_aram;
u8 g_vram_dirty[VRAM_SIZE >> 12];

u32 g_sq[16];  /* two 32-byte store queues */
#ifndef __3DS__
u32 *g_aica_acc_hist; /* host SA_AICA_ACCESS: SH-4 accesses per 16 bytes of AICA space, writes at +0x40000 */
#define AICA_ACC(p, w) do { if (g_aica_acc_hist) g_aica_acc_hist[((((p) - 0x00700000u) >> 4) & 0x3FFFFu) | ((w) ? 0x40000u : 0u)]++; } while (0)
#else
#define AICA_ACC(p, w) ((void)0)
#endif

int mem_init(void) { return mem_init_keep(0); }

/* keep_ram: main RAM is not cleared (dc_boot_ram: it holds the prepared image) */
int mem_init_keep(int keep_ram) {
    g_ram = g_ram_arr;
#if MEM_RAM_AT_GUEST && !defined(__3DS__)
    if (!mem_host_map()) return 0;
#endif
    if (!keep_ram) memset(g_ram_arr, 0, RAM_SIZE);
#ifndef __3DS__
    memset(g_ram_arr + RAM_SIZE, RAM_PAD_FILL, RAM_PAD); /* the 3DS: its guard gap's fill (hwsys.c) */
#endif
    /* 4 bytes more than each area: an access masks only its start address and
     * then copies up to 4 bytes, so one at the last 1-3 bytes stays inside. */
    /* A second boot in one process (after the preparation from the disc, coldboot.c) reuses the areas, cleared. */
    if (g_vram) memset(g_vram, 0, VRAM_SIZE + 4);
    else g_vram = (u8 *)calloc(1, VRAM_SIZE + 4);
    if (g_aram) memset(g_aram, 0, ARAM_SIZE + 4);
    else g_aram = (u8 *)calloc(1, ARAM_SIZE + 4);
    if (!g_ram || !g_vram || !g_aram) {
        dc_log("mem: out of memory: vram %u bytes %s, aram %u bytes %s\n", (unsigned)VRAM_SIZE, g_vram ? "ok" : "FAILED",
               (unsigned)ARAM_SIZE, g_aram ? "ok" : "FAILED");
        return 0;
    }
#if SA_FIXED_TABLES
    /* The fixed-address tables (mem.h) are mapped by __system_allocateHeaps (hwsys.c); the boot log shows
     * where, and a table that is not where the generated code expects it fails the boot instead of corrupting
     * memory at some other address. The expectation is also checked from here, through the same constants the
     * generated code uses (MEM_FIXED_BASE), with the 256 table bytes compared in full. */
    int bad = mem_fixed_tables_check();
    for (u32 i = 0; i < MEM_TOP_BYTES; i++)
        if (g_ram_top[i] != (u8)MEM_TOP_RAM(i)) bad++;
    dc_log("mem: fixed tables %s: code_line %08X (%u KiB), front %08X (%u KiB), ram_top %08X (%u bytes), main RAM %08X\n", bad ? "FAILED" : "ok",
           (unsigned)MEM_CODE_LINE_ADDR_3DS, (unsigned)(MEM_CODE_LINE_BYTES >> 10), (unsigned)MEM_FRONT_ADDR_3DS,
           (unsigned)(MEM_FRONT_BYTES >> 10), (unsigned)MEM_TOP_ADDR_3DS, (unsigned)MEM_TOP_BYTES, (unsigned)MEM_RAM_ADDR_3DS);
    if (bad) return 0;
#endif
    return 1;
}

/* 32-bit VRAM area (0x05000000) to 64-bit storage offset. */
u32 vram_map32(u32 offset32) {
    const u32 bank_bit = 0x400000u;
    u32 bank = (offset32 & bank_bit) ? 1u : 0u;
    u32 rv = offset32 & ((VRAM_SIZE - 1) & ~(bank_bit * 2 - 1)); /* 0 for 8MB */
    rv |= (offset32 & ((bank_bit - 1) & ~3u)) * 2;
    rv |= bank * 4;
    rv |= offset32 & 3u;
    return rv;
}

/* The range tests are written `len <= SIZE - off` (off < SIZE, so no
 * wrap): `off + len <= SIZE` wraps for a guest length near 2^32 (the DMA
 * length registers hold what the guest wrote) and let such a range through. */
u8 *mem_phys_ptr(u32 a, u32 len) {
    u32 p = a & 0x1FFFFFFFu;
    if (p >= 0x0C000000u && p < 0x10000000u) {
        u32 off = p & (RAM_SIZE - 1);
        u32 n = len ? len : 1;
        /* callers may write through the pointer (a range past the end of RAM
         * gets NULL, and the callers then store byte by byte) */
        if (n <= RAM_SIZE - off) { CS(cs_ramw(off, n)); mem_code_write_range(off, n); }
        if (len <= RAM_SIZE - off) return g_ram + off;
    } else if (p >= 0x04000000u && p < 0x05000000u) {
        u32 off = p & (VRAM_SIZE - 1);
        vram_mark(off, len);
        if (len <= VRAM_SIZE - off) return g_vram + off;
    } else if (p >= 0x00800000u && p < 0x00A00000u) {
        u32 off = p & (ARAM_SIZE - 1);
#if AICA_RT
        if (g_aica_rt) return NULL; /* the real-time sound clock: no pointer into the producer's memory (aica.h) */
#endif
        aica_sync();
        g_arm_wake = 1; /* callers may write through the pointer */
        if (off < g_arm7_code_end) g_arm7_recheck = 1;
        if (len <= ARAM_SIZE - off) return g_aram + off;
    }
    return NULL;
}

/* For a DMA that only reads its source (ch2_dma). Reading main RAM changes
 * no byte, so every cached verdict (front cache, block checks, watched
 * lines) stays true: invalidating would only force checks that give the
 * same answers. Other areas keep mem_phys_ptr's side effects (ARAM needs
 * its aica_sync before a read anyway). */
u8 *mem_phys_ptr_ro(u32 a, u32 len) {
    u32 p = a & 0x1FFFFFFFu;
    if (p >= 0x0C000000u && p < 0x10000000u) {
        u32 off = p & (RAM_SIZE - 1);
        return len <= RAM_SIZE - off ? g_ram + off : NULL;
    }
    return mem_phys_ptr(a, len);
}

static int g_unmapped_logs;
static void log_unmapped(const char *what, u32 a, u32 v) {
    if (g_unmapped_logs < 64) {
        g_unmapped_logs++;
        dc_log("unmapped %s %08X = %08X (pc %08X)\n", what, a, v, g_cpu.cur_pc);
    }
}

/* ---- generic area decode ------------------------------------------------
 *
 * Only for addresses outside main RAM: mem_readN_slow, mem_writeN_slow and
 * their callers (mem.h, idle_skip.c) take every main-RAM access inline
 * (MEM_RAM covers area 3 in every segment below P4). One exception: where
 * main RAM lies at its guest address (mem.h MEM_RAM_AT_GUEST), a read
 * through one of its rarer mirrors comes here too. */

static u32 area_read_dev(u32 a, int size);
#ifndef __3DS__
/* Host only: sees every guest read outside main RAM after the device answered it, and returns the value
 * the guest gets (the host runner's SA_FAST_SNDPHASE diagnosis). NULL normally. */
u32 (*g_io_read_hook)(u32 a, int size, u32 v);
/* Host only: sees every guest write outside main RAM before the device takes it (the cold boot's access
 * report, platform/host/coldboot.c). NULL normally. */
void (*g_io_write_hook)(u32 a, int size, u32 v);
#endif
/* The operand cache used as RAM (CCR.ORA), 8 KiB at 0x7C000000-0x7FFFFFFF (repeating), which IP.BIN's bootstrap
 * uses for its work data. Only the preparation from the disc sets it (dc_boot_cold, coldboot.c); NULL otherwise,
 * and those addresses then go to the area 7 mirror as before. */
u8 *g_cold_ocram;
static u32 area_read(u32 a, int size) {
    u32 v = area_read_dev(a, size);
#ifndef __3DS__
    if (UNLIKELY(g_io_read_hook != NULL)) v = g_io_read_hook(a, size, v);
#endif
    return v;
}

static u32 area_read_dev(u32 a, int size) {
#if MEM_RAM_AT_GUEST
    if (UNLIKELY(MEM_RAM(a))) { u32 v = 0; memcpy(&v, MEM_RAM_PTR(a), (size_t)size); return v; }
#endif
    if (a >= 0xE0000000u) {
        if (a < 0xE4000000u) {
            return g_sq[(a >> 2) & 15];
        }
        if (a >= 0xFF000000u) return p4_read(a, size);
        return 0; /* cache/TLB arrays */
    }
    u32 p = a & 0x1FFFFFFFu;
    if (UNLIKELY(g_cold_ocram != NULL) && a >= 0x7C000000u && a < 0x80000000u) {
        u32 v = 0;
        memcpy(&v, g_cold_ocram + (a & 0x1FFFu), (size_t)size); /* the array has 4 bytes of slack */
        return v;
    }
    if (p >= 0x1C000000u) return p4_read(p | 0xE0000000u, size); /* area 7 mirror */
    if (p < 0x00200000u) return 0;                           /* boot ROM (absent) */
    if (p < 0x00220000u) return flash_read(p - 0x00200000u, size);
    if (p >= 0x005F0000u && p < 0x00600000u) return holly_read(p, size);
    if (p >= 0x00700000u && p < 0x00800000u) {
        AICA_ACC(p, 0);
        if (p - 0x00710000u >= 0x10u) aica_sync(); /* the RTC needs no wait */
        return aica_read(p, size);
    }
    if (p >= 0x00800000u && p < 0x01000000u) {
        AICA_ACC(p, 0);
#if AICA_RT
        if (g_aica_rt) return aica_rt_aram_read(p & (ARAM_SIZE - 1), size);
#endif
        aica_sync();
        u32 off = p & (ARAM_SIZE - 1);
        u32 v = 0;
        memcpy(&v, g_aram + off, size);
        return v;
    }
    if (p >= 0x04000000u && p < 0x08000000u) {
        u32 off;
        if (p & 0x01000000u) off = vram_map32(p & 0x00FFFFFFu) & (VRAM_SIZE - 1);
        else off = p & (VRAM_SIZE - 1);
        u32 v = 0;
        memcpy(&v, g_vram + off, size);
        return v;
    }
    log_unmapped(size == 4 ? "read32" : size == 2 ? "read16" : "read8", a, 0);
    return 0;
}

static void area_write(u32 a, u32 v, int size) {
#ifndef __3DS__
    if (UNLIKELY(g_io_write_hook != NULL)) g_io_write_hook(a, size, v);
#endif
    if (a >= 0xE0000000u) {
        if (a < 0xE4000000u) {
            u32 idx = (a >> 2) & 15;
            if (size == 4) g_sq[idx] = v;
            else {
                /* aligned down to the store's size (a no-op for aligned
                 * stores): a 2-byte store at offset 63 would write one byte
                 * past g_sq */
                u8 *b = (u8 *)&g_sq[0];
                a &= ~(u32)(size - 1);
                memcpy(b + (a & 63), &v, size);
            }
            return;
        }
        if (a >= 0xFF000000u) { p4_write(a, v, size); return; }
        return;
    }
    u32 p = a & 0x1FFFFFFFu;
    if (UNLIKELY(g_cold_ocram != NULL) && a >= 0x7C000000u && a < 0x80000000u) {
        memcpy(g_cold_ocram + (a & 0x1FFFu), &v, (size_t)size);
        return;
    }
    if (p >= 0x1C000000u) { p4_write(p | 0xE0000000u, v, size); return; }
    if (p < 0x00200000u) return;
    if (p < 0x00220000u) { flash_write(p - 0x00200000u, v, size); return; }
    if (p >= 0x005F0000u && p < 0x00600000u) { holly_write(p, v, size); return; }
    if (p >= 0x00700000u && p < 0x00800000u) { AICA_ACC(p, 1); aica_sync(); aica_write(p, v, size); return; }
    if (p >= 0x00800000u && p < 0x01000000u) {
        AICA_ACC(p, 1);
        aica_aram_write(p & (ARAM_SIZE - 1), v, size);
        return;
    }
    if (p >= 0x04000000u && p < 0x08000000u) {
        u32 off;
        if (p & 0x01000000u) off = vram_map32(p & 0x00FFFFFFu) & (VRAM_SIZE - 1);
        else off = p & (VRAM_SIZE - 1);
        g_vram_dirty[(off & (VRAM_SIZE - 1)) >> 12] = 1;
        memcpy(g_vram + off, &v, size);
        return;
    }
    if (p >= 0x10000000u && p < 0x14000000u) {
        /* Direct TA area writes outside the store queues are rare. */
        ta_area_write(p, (const u8 *)&v, (u32)size);
        return;
    }
    log_unmapped(size == 4 ? "write32" : size == 2 ? "write16" : "write8", a, v);
}

u8  mem_read8_slow(u32 a)  { return (u8)area_read(a, 1); }
u16 mem_read16_slow(u32 a) { return (u16)area_read(a, 2); }
u32 mem_read32_slow(u32 a) { return area_read(a, 4); }
void mem_write8_slow(u32 a, u8 v)   { area_write(a, v, 1); }
void mem_write16_slow(u32 a, u16 v) { area_write(a, v, 2); }
void mem_write32_slow(u32 a, u32 v) { area_write(a, v, 4); }

/* mem_wN when MEM_STORE_FAST failed (and, for 32 bits, not the store queue):
 * a main-RAM store, whose line is then watched (mem_code_write, then the
 * store; returns 0), else the slow path (returns 1). */
u32 mem_w8_other(u32 a, u8 v) {
    if (MEM_RAM(a)) { MEM_RAM_WATCH(a); *MEM_RAM_PTR(a) = v; return 0; }
    mem_write8_slow(a, v);
    return 1;
}
u32 mem_w16_other(u32 a, u16 v) {
    if (MEM_RAM(a)) { MEM_RAM_WATCH(a); memcpy(MEM_RAM_PTR(a), &v, 2); return 0; }
    mem_write16_slow(a, v);
    return 1;
}
u32 mem_w32_other(u32 a, u32 v) {
    if (MEM_RAM(a)) { MEM_RAM_WATCH(a); memcpy(MEM_RAM_PTR(a), &v, 4); return 0; }
    mem_write32_slow(a, v);
    return 1;
}

/* The plain accesses, out of line: an address group's accesses when its check failed (mem.h). */
#ifndef __3DS__
u64 g_mem_grp_plain;
#define GRP_PLAIN() (g_mem_grp_plain++)
#else
#define GRP_PLAIN() ((void)0)
#endif
u8  mem_read8_nf(u32 a)  { GRP_PLAIN(); return mem_read8(a); }
u16 mem_read16_nf(u32 a) { GRP_PLAIN(); return mem_read16(a); }
u32 mem_read32_nf(u32 a) { GRP_PLAIN(); return mem_read32(a); }
u32 mem_w8_nf(u32 a, u8 v)   { GRP_PLAIN(); return mem_w8(a, v); }
u32 mem_w16_nf(u32 a, u16 v) { GRP_PLAIN(); return mem_w16(a, v); }
u32 mem_w32_nf(u32 a, u32 v) { GRP_PLAIN(); return mem_w32(a, v); }

void mem_sq_flush(u32 a) {
    u32 sq = (a >> 5) & 1;
    u32 qacr = sh4_qacr(sq);
    u32 dst = (((qacr >> 2) & 7) << 26) | (a & 0x03FFFFE0u);
    const u32 *src = &g_sq[sq * 8];
    if (dst >= 0x10000000u && dst < 0x14000000u) {
        /* the polygon FIFO (sub-address below 0x00800000) with no state hash: what
         * ta_area_write (dc_hw.c) would do, without its call and register frame */
        if (LIKELY(!g_state_extra) && !(dst & 0x01800000u)) { ta_fifo_write(dst, (const u8 *)src, 32); return; }
        ta_area_write(dst, (const u8 *)src, 32);
        return;
    }
    /* Main RAM, line not watched (the movie decoder's output, the game's
     * store-queue copies): the 8 mem_write32 below would each count one store
     * and take the fast path into this one 32-byte line (dst is 32-byte
     * aligned). */
    if (LIKELY(MEM_STORE_FAST(dst))) {
        memcpy(MEM_RAM_PTR(dst), src, 32);
        g_cpu.mem_stores += 8;
        return;
    }
    for (int i = 0; i < 8; i++) mem_write32(dst + i * 4, src[i]);
}

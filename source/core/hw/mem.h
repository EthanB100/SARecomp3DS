#pragma once

#include "core/types.h"
#include "core/sh4.h" /* g_cpu.mem_stores: mem_write8/16/32 below */

/* The 3DS maps three tables at fixed addresses ("Fixed-address tables" below). -DSA_NO_FIXED_TABLES is the
 * fallback for a console that refuses the three extra MEMOP_ALLOCs (the boot would end in a black screen, a panic in
 * __system_allocateHeaps): the tables are ordinary arrays again, as on the host. The same
 * generated code and the same results; the code loads the tables' addresses from literal pools again, and the image
 * grows by 1 MiB of .bss (docs/design/fixed-tables.md "Fixed tables and the CPU struct"). SA_FIXED_TABLES is 1 where the fixed
 * addresses are in use. */
#if defined(__3DS__) && !defined(SA_NO_FIXED_TABLES)
#define SA_FIXED_TABLES 1
#else
#define SA_FIXED_TABLES 0
#endif
/* Main RAM lies at its own guest address 0x0C000000 on the 3DS ("Main RAM's address" below): 1 there. -DSA_NO_GUEST_RAM
 * is the layout until 2026-12-24, RAM at 0x08000000 and a table look-up at every access, to compare the two.
 * -DSA_GUEST_RAM: a PC runner that reaches main RAM as the 3DS does (platform/host/guest_ram.c maps it there), so
 * that the PC's checks run through the same tests and pointers. */
#if defined(__3DS__) ? !defined(SA_NO_GUEST_RAM) : defined(SA_GUEST_RAM)
#define MEM_RAM_AT_GUEST 1
#else
#define MEM_RAM_AT_GUEST 0
#endif
#define MEM_CLINK_ENTRIES 4096u  /* recomp.h RECOMP_CLINK_MAX, tools/recomp/sh4gen_v2.py CLINK_MAX (64 KiB of entries) */

#define RAM_SIZE  (16u * 1024u * 1024u)
#define VRAM_SIZE (8u * 1024u * 1024u)
#define ARAM_SIZE (2u * 1024u * 1024u)

extern u8 *g_ram;    /* 16 MB main RAM (0x0C000000) */
extern u8 *g_vram;   /* 8 MB video RAM, stored in 64-bit-bus order (0x04000000) */
extern u8 *g_aram;   /* 2 MB AICA wave RAM (0x00800000) */

/* The count of guest stores (any size, any area), which idle-loop detection
 * uses, is the CPU's mem_stores (sh4.h). */
/* The code watch (recomp.h): per 32-byte line of main RAM, the words that a
 * cached recompiled-code verdict depends on, bit w = word w; 0 = nothing
 * watched in the line (the only case the store fast path and the natives
 * test for). Defined in recomp.c. */
#ifdef __3DS__
/* A constant in a register: GCC sees an opaque value and keeps it there for the whole function ("A base is made by" below) */
#define MEM_FIXED_BASE(T, addr) __extension__({ T mem_b_; __asm__("mov %0, %1" : "=r"(mem_b_) : "i"(addr)); mem_b_; })
#endif
#if SA_FIXED_TABLES
/* Fixed-address tables (docs/design/fixed-tables.md "Fixed tables and the CPU struct"). The 3DS maps these three tables
 * at fixed addresses inside the heap area (platform/3ds/hwsys.c __system_allocateHeaps, one MEMOP_ALLOC each,
 * after the RAM + guard allocation), so that generated code builds a table's base with one `mov rN, #imm`
 * instead of a literal-pool load (an ARM immediate is an 8-bit value rotated right by an even amount; every
 * address below is one, checked at compile time in hwsys.c). They were .bss arrays (g_code_line, the front
 * cache) and a `static const` array in every translation unit that includes this header (g_ram_top: 25
 * copies in the fast ELF); the first two leave the program image (-1 MiB), which must end below 0x04000000.
 * The host keeps real arrays.
 *
 * A base is made by MEM_FIXED_BASE, an asm that only moves the constant into a register. A plain constant
 * pointer is worse: GCC folds the constant into every use (`lsr; add rN, rN, #imm; ldrb rN, [rN]`, two more
 * instructions per access than `ldrb rN, [rBase, rIdx, lsr #24]`), where it keeps an opaque value in one
 * register for the whole function, as it did the literal-pool load (measured on recomp_blocks_00.c of the
 * fast set: hot code +2.6% with the plain constant, -1.2% with the asm, which has no pool load left). The
 * asm is not volatile, so GCC may merge, hoist or drop it like any value. */
#define MEM_TABLES_ADDR_3DS    (MEM_RAM_AT_GUEST ? 0x0D800000u : 0x0C000000u)
#define MEM_CODE_LINE_ADDR_3DS MEM_TABLES_ADDR_3DS                /* g_code_line: RAM_SIZE >> 5 bytes (512 KiB) */
#define MEM_FRONT_ADDR_3DS     (MEM_TABLES_ADDR_3DS + 0x100000u)  /* g_recomp_front (recomp.h): RECOMP_FRONT * 16 bytes (512 KiB) */
#define MEM_TOP_ADDR_3DS       (MEM_TABLES_ADDR_3DS + 0x200000u)  /* g_ram_top: 256 bytes (one 4 KiB page) */
#define MEM_CODE_LINE_BYTES    (RAM_SIZE >> 5)
#define MEM_TOP_BYTES          256u
/* the call links' table (recomp.h g_recomp_clink_fe): in the 3DS apps the ram_top allocation is
 * MEM_CLINK_OFF_3DS + MEM_CLINK_ENTRIES * 16 bytes and the table starts after its first page (hwsys.c) */
#define MEM_CLINK_OFF_3DS      0x1000u
#define g_code_line MEM_FIXED_BASE(u8 *, MEM_CODE_LINE_ADDR_3DS)
int mem_fixed_tables_check(void); /* hwsys.c: the number of fixed tables not mapped as asked (0 = all right); mem_init logs it */
#else
#define MEM_LINES_OVER (MEM_RAM_AT_GUEST ? 4 : 0) /* mem_host_store reads four at once */
extern u8 g_code_line[(RAM_SIZE >> 5) + MEM_LINES_OVER];
#endif
void mem_code_write(u32 off);  /* store into a watched 32-byte line (recomp.c) */
void mem_code_write_range(u32 off, u32 len);  /* DMA-style write over main-RAM offsets (recomp.c) */

/* The two 32-byte store queues (0xE0000000-0xE3FFFFFF, flushed by PREF). */
extern u32 g_sq[16];

int mem_init(void);
int mem_init_keep(int keep_ram); /* mem_init without clearing main RAM when keep_ram */

u8  mem_read8_slow(u32 a);
u16 mem_read16_slow(u32 a);
u32 mem_read32_slow(u32 a);
void mem_write8_slow(u32 a, u8 v);
void mem_write16_slow(u32 a, u16 v);
void mem_write32_slow(u32 a, u32 v);

/* Store queue prefetch (PREF to 0xE0000000-0xE3FFFFFF). */
void mem_sq_flush(u32 a);

/* Per-4KB "written" flags for VRAM in its 64-bit storage order (texture
 * caches use them to skip re-hashing unchanged textures). */
extern u8 g_vram_dirty[VRAM_SIZE >> 12];
static inline void vram_mark(u32 off, u32 len) {
    off &= VRAM_SIZE - 1;
    u32 last = (off + (len ? len : 1) - 1) & (VRAM_SIZE - 1);
    for (u32 p = off >> 12;; p = (p + 1) & ((VRAM_SIZE >> 12) - 1)) {
        g_vram_dirty[p] = 1;
        if (p == last >> 12) break;
    }
}

/* Physical-address helpers for DMA style copies. mem_phys_ptr is for a
 * caller that may write through the pointer: in main RAM it counts as a
 * store into every byte of the range (mem_code_write_range). A caller that
 * only reads uses mem_phys_ptr_ro: in main RAM nothing is invalidated, and
 * other areas behave as with mem_phys_ptr. */
u8 *mem_phys_ptr(u32 a, u32 len);
u8 *mem_phys_ptr_ro(u32 a, u32 len);
u32 vram_map32(u32 offset32);

/* Main RAM's address is a compile- or link-time constant, so an access is
 * base + offset with no pointer load. Area 3 (0x0C000000-0x0FFFFFFF) in every
 * segment below P4 maps to it. Host: a static array. 3DS: 16 MiB of the heap
 * area, which __system_allocateHeaps (platform/3ds/hwsys.c) maps before main
 * at the guest's own address, so that an access needs no translation, only its
 * mirror bits cleared (mem_host below). Not .bss: the 3DS loads text + rodata +
 * data + bss into the code region at 0x00100000, which ends at 0x04000000
 * (64,512 KiB; the IPC buffer mapping area follows), and with the whole game's
 * tables 16 MiB of .bss ended about 790 KiB past it. */
#define MEM_RAM_ADDR_3DS (MEM_RAM_AT_GUEST ? 0x0C000000u : 0x08000000u)
#ifdef __3DS__
#define g_ram_arr ((u8 *)MEM_RAM_ADDR_3DS)
#else
/* Host: RAM_SIZE bytes of guest RAM, then RAM_PAD bytes that a misaligned
 * access at the last 1-3 bytes of RAM touches (every access masks only its
 * start address; mem.c, 64-byte aligned there). Both platforms give such an
 * access the same bytes: the pad holds RAM_PAD_FILL (0xA5), the fill of the
 * 3DS's 4 KiB guard gap after its RAM (platform/3ds/hw.h HW_GUARD_FILL,
 * hwsys.c). A store there differs: the host runner logs the first one
 * (mem_pad_check, once per field) and runs on, the 3DS's guard check (once
 * per second) ends the run with end reason "guard". The stock game never
 * does either (it would be an SH-4 address error); only modded or crafted
 * code can. A harness that defines its own g_ram_arr gives it this size. */
#define RAM_PAD 64u
#define RAM_PAD_FILL 0xA5u
#if MEM_RAM_AT_GUEST
#define g_ram_arr ((u8 *)(uintptr_t)MEM_RAM_ADDR_3DS)
int mem_host_map(void); /* platform/host/guest_ram.c: RAM and its pad there, 0 if the PC refuses the place (mem_init ends the run) */
#else
extern u8 g_ram_arr[RAM_SIZE + RAM_PAD];
#endif
/* The first pad byte that no longer holds RAM_PAD_FILL (0..RAM_PAD-1), or -1. */
int mem_pad_check(void);
#endif
#define MEM_IS_RAM(a) ((((a) & 0x1C000000u) == 0x0C000000u) && (a) < 0xE0000000u)

/* Main-RAM test by top address byte: 1 for every byte MEM_IS_RAM accepts.
 * The game uses three mirrors heavily (0x8C, 0x0C and 0x8E); one table load
 * (ARM: ldrb with the address shifted right by 24) covers them all. The
 * table is a compile-time constant (MEM_IS_RAM only looks at address bits
 * 26-28 and at a < 0xE0000000, all in the top byte), so MEM_RAM of a
 * constant address folds away: every PC-relative literal load in the
 * generated code (mov.l @(disp,PC)) becomes a plain load. */
#if defined(__GNUC__) || defined(__clang__)
#define MEM_UNUSED __attribute__((unused))
#else
#define MEM_UNUSED
#endif
#define MEM_TOP_RAM(i) ((((i) & 0x1Cu) == 0x0Cu && (i) < 0xE0u) ? 1 : 0)
#define MEM_T4_(i) MEM_TOP_RAM(i), MEM_TOP_RAM((i) + 1u), MEM_TOP_RAM((i) + 2u), MEM_TOP_RAM((i) + 3u)
#define MEM_T16_(i) MEM_T4_(i), MEM_T4_((i) + 4u), MEM_T4_((i) + 8u), MEM_T4_((i) + 12u)
#define MEM_T64_(i) MEM_T16_(i), MEM_T16_((i) + 16u), MEM_T16_((i) + 32u), MEM_T16_((i) + 48u)
#if SA_FIXED_TABLES
/* The table at its fixed address (filled by __system_allocateHeaps). A constant address needs no table: the
 * test folds at compile time, as the old per-file array did (every PC-relative literal load in generated code
 * has a constant address). */
#define g_ram_top MEM_FIXED_BASE(const u8 *, MEM_TOP_ADDR_3DS)
#define MEM_RAM(a) (__builtin_constant_p(a) ? (u8)MEM_TOP_RAM((u32)(a) >> 24) : g_ram_top[(u32)(a) >> 24])
#else
static const u8 g_ram_top[256] MEM_UNUSED = { MEM_T64_(0u), MEM_T64_(64u), MEM_T64_(128u), MEM_T64_(192u) };
#define MEM_RAM(a) (g_ram_top[(a) >> 24])
#endif
#define MEM_RAM_PTR(a) (g_ram_arr + ((a) & (RAM_SIZE - 1)))
#define MEM_RAM_WATCH(a) do { if (UNLIKELY(g_code_line[((a) & (RAM_SIZE - 1)) >> 5])) mem_code_write(a); } while (0)

/* Store fast path, one compare: main RAM and the 32-byte line holds no
 * watched code. g_ram_top holds only 0 or 1 and g_code_line a word mask
 * (0-255), so `top > line` is exactly "top == 1 && line == 0" (no watched
 * word in the line). (a << 8) >> 13 is the line index
 * (a & 0xFFFFFF) >> 5 (on ARM a shifted-register ldrb, no mask constant).
 * Every other store does what it did before: a RAM store into a watched
 * line calls mem_code_write and then stores (mem_wN_other, out of line),
 * a store-queue store fills the queue, anything else takes the slow path
 * (the three cases exclude each other). */
#define MEM_STORE_FAST(a) (MEM_RAM(a) > g_code_line[((a) << 8) >> 13])

/* An access is written once, on a place: MEM_PLACE(a), a test of it, and its host pointer. */
#if MEM_RAM_AT_GUEST
/* The place is the host address if a is in main RAM: a without bits 31, 29, 25 and 24, one `bic`. Its top byte is then 0x0C for the
 * tops 0C-0F, 2C-2F, 8C-8F and AC-AF, and never for anything else; the other mirrors of main RAM (4C-4F, 6C-6F, CC-CF), which the
 * game has no pointer to, take the slow way, which knows main RAM too (mem.c). MEM_KEY: `cmp key, p, lsr #24`, no table. */
FORCEINLINE u32 mem_host(u32 a) {
    u32 p = a & 0x5CFFFFFFu;
    if (!__builtin_constant_p(a)) __asm__("" : "+r"(p)); /* else GCC masks again at every use */
    return p;
}
#ifdef __3DS__
#define MEM_KEY MEM_FIXED_BASE(u32, 0x0Cu)
#else
#define MEM_KEY 0x0Cu
#endif
#define MEM_HOST_OK(p) (__builtin_constant_p(p) ? ((p) >> 24) == 0x0Cu : MEM_KEY == ((p) >> 24))
/* the code watch's byte of the line at host address p is MEM_LINE_B[p >> 5] */
#if SA_FIXED_TABLES
#define MEM_LINE_B_ADDR_3DS (MEM_CODE_LINE_ADDR_3DS - (MEM_RAM_ADDR_3DS >> 5))
#define MEM_LINE_B MEM_FIXED_BASE(const u8 *, MEM_LINE_B_ADDR_3DS)
#else
#define MEM_LINE_B ((const u8 *)((uintptr_t)g_code_line - (MEM_RAM_ADDR_3DS >> 5)))
#endif
typedef u8 MemLines[(MEM_RAM_ADDR_3DS + RAM_SIZE) >> 5];
/* Main RAM and no watched line, one branch: t = the host address of the last access, q = that of the first store, d = from there to the
 * last store's (at most 96: four lines, whose bytes one unaligned load reads; the table has room for the 3 bytes past its end). */
FORCEINLINE int mem_host_store(u32 t, u32 q, u32 d) {
    if (__builtin_constant_p(t)) {
        const u8 *const l = MEM_LINE_B;
        return MEM_HOST_OK(t) && !(l[q >> 5] | l[(q + d) >> 5] | l[(q + (d > 32 ? 32 : 0)) >> 5] | l[(q + (d > 64 ? 64 : 0)) >> 5]);
    }
    const u8 *const l = MEM_LINE_B;
    u32 w;
#ifndef __3DS__
    if (!MEM_HOST_OK(t)) return 0;                      /* what the assembly below does, byte for byte */
    if (d == 0) return !l[q >> 5];
    memcpy(&w, l + (q >> 5), 4);
    return !(d <= 32 ? w << 16 : d <= 64 ? w << 8 : w);
#else
    int no;
#define MEM_HOST_STORE_(load) __asm__("cmp %2, %3, lsr #24\n\t" load : "=@ccne"(no), "=r"(w) : "r"(MEM_KEY), "r"(t), "r"(l), "r"(q), "m"(*(const MemLines *)l))
    if (d == 0) MEM_HOST_STORE_("ldreqb %1, [%4, %5, lsr #5]\n\tcmpeq %1, #0");
    else if (d <= 32) MEM_HOST_STORE_("ldreq %1, [%4, %5, lsr #5]\n\tmoveqs %1, %1, lsl #16");
    else if (d <= 64) MEM_HOST_STORE_("ldreq %1, [%4, %5, lsr #5]\n\tmoveqs %1, %1, lsl #8");
    else MEM_HOST_STORE_("ldreq %1, [%4, %5, lsr #5]\n\tcmpeq %1, #0");
#undef MEM_HOST_STORE_
    return !no;
#endif
}
#define MEM_PLACE(a) mem_host(a)
#define MEM_PLACE_RAM(p) MEM_HOST_OK(p)
#define MEM_PLACE_STORE(p) mem_host_store(p, p, 0)
#define MEM_PLACE_PTR(p) ((u8 *)(uintptr_t)(p))
#else
#define MEM_PLACE(a) (a)
#define MEM_PLACE_RAM(p) MEM_RAM(p)
#define MEM_PLACE_STORE(p) MEM_STORE_FAST(p)
#define MEM_PLACE_PTR(p) MEM_RAM_PTR(p)
#endif
u32 mem_w8_other(u32 a, u8 v);
u32 mem_w16_other(u32 a, u16 v);
u32 mem_w32_other(u32 a, u32 v);

/* The slow-path calls of the generated v2 and function-tier code (docs/design/register-saves.md "Register saves of
 * the generated code"). The Makefile compiles recomp_blocks_NN.c and recomp_fblocks_NN.c with
 * -DSA_GEN_CALL_USED and -fcall-used-r4 ... -fcall-used-r10, so those functions save no r4-r10 for their
 * caller: their hot paths push and pop nothing for them. Every non-tail call of other code into generated
 * code (only sh4_run's) goes through recomp_enter (sh4.c), which saves r4-r10 there instead; tail calls
 * between generated code, natives and the threaded tier's helpers pass the registers along unchanged.
 * A plain C call from such a function would make GCC treat r4-r10 as lost across it and spill every live
 * value around every slow path (measured: +27% code), so the memory slow paths below are called through
 * the trampolines gc_<helper> (sh4.c), and GCC is told exactly what an AAPCS function may change: r0-r3,
 * r12, d0-d7 (s0-s15; ARMv6 has VFPv2, d0-d15), the flags and memory. The helper itself keeps r4-r11 and
 * d8-d15; the trampoline keeps lr (the caller's lr comes in r3: r12 is the one register a linker veneer
 * may change on the way) and gives the helper an 8-byte aligned stack (a function that GCC sees as a leaf
 * may run with sp 4 off). Elsewhere (normal code, the host) these are plain calls. */
#if defined(SA_GEN_CALL_USED)
#if !defined(__arm__) || defined(__thumb__) || __ARM_ARCH != 6
#error "SA_GEN_CALL_USED is for the 3DS build (ARM state, ARMv6, VFPv2)"
#endif
#define MEM_GC_CLOBBERS "r2", "r3", "r12", "cc", "memory", "d0", "d1", "d2", "d3", "d4", "d5", "d6", "d7"
#define MEM_CALL1(T, fn, a) __extension__({ \
    register u32 gc_r0_ __asm__("r0") = (u32)(a); \
    __asm__ volatile("mov r3, lr\n\tbl gc_" #fn : "+r"(gc_r0_) : : "r1", MEM_GC_CLOBBERS); \
    (T)gc_r0_; })
#define MEM_CALL2(fn, a, v) __extension__({ \
    register u32 gc_r0_ __asm__("r0") = (u32)(a); \
    register u32 gc_r1_ __asm__("r1") = (u32)(v); \
    __asm__ volatile("mov r3, lr\n\tbl gc_" #fn : "+r"(gc_r0_), "+r"(gc_r1_) : : MEM_GC_CLOBBERS); \
    gc_r0_; })
#else
#define MEM_CALL1(T, fn, a) fn(a)
#define MEM_CALL2(fn, a, v) fn(a, v)
#endif

FORCEINLINE u8 mem_read8(u32 a) {
    const u32 p = MEM_PLACE(a);
    if (LIKELY(MEM_PLACE_RAM(p))) return *MEM_PLACE_PTR(p);
    return MEM_CALL1(u8, mem_read8_slow, a);
}
FORCEINLINE u16 mem_read16(u32 a) {
    const u32 p = MEM_PLACE(a);
    if (LIKELY(MEM_PLACE_RAM(p))) { u16 v; memcpy(&v, MEM_PLACE_PTR(p), 2); return v; }
    return MEM_CALL1(u16, mem_read16_slow, a);
}
FORCEINLINE u32 mem_read32(u32 a) {
    const u32 p = MEM_PLACE(a);
    if (LIKELY(MEM_PLACE_RAM(p))) { u32 v; memcpy(&v, MEM_PLACE_PTR(p), 4); return v; }
    return MEM_CALL1(u32, mem_read32_slow, a);
}

/* Stores without the store counter, for recompiled blocks (which bump it once
 * per block). They return nonzero when the store went to the slow path, the
 * only way a store can raise an interrupt. */
FORCEINLINE u32 mem_w8(u32 a, u8 v) {
    const u32 p = MEM_PLACE(a);
    if (LIKELY(MEM_PLACE_STORE(p))) { *MEM_PLACE_PTR(p) = v; return 0; }
    return MEM_CALL2(mem_w8_other, a, v);
}
FORCEINLINE u32 mem_w16(u32 a, u16 v) {
    const u32 p = MEM_PLACE(a);
    if (LIKELY(MEM_PLACE_STORE(p))) { memcpy(MEM_PLACE_PTR(p), &v, 2); return 0; }
    return MEM_CALL2(mem_w16_other, a, v);
}
FORCEINLINE u32 mem_w32(u32 a, u32 v) {
    const u32 p = MEM_PLACE(a);
    if (LIKELY(MEM_PLACE_STORE(p))) { memcpy(MEM_PLACE_PTR(p), &v, 4); return 0; }
    /* Store queue: the games build every TA vertex here, 8 words at a time. */
    if ((a >> 26) == (0xE0000000u >> 26)) { g_sq[(a >> 2) & 15] = v; return 0; }
    return MEM_CALL2(mem_w32_other, a, v);
}

/* Counted guest stores for code without a CPU pointer (hardware models, HLE): through g_cpu. Code that
 * holds c (the handlers, natives, generated blocks) counts through c instead (sh4_ops.h sh4_write32,
 * c->mem_stores; sh4.h says why). */
FORCEINLINE void mem_write8(u32 a, u8 v) { g_cpu.mem_stores++; (void)mem_w8(a, v); }
FORCEINLINE void mem_write16(u32 a, u16 v) { g_cpu.mem_stores++; (void)mem_w16(a, v); }
FORCEINLINE void mem_write32(u32 a, u32 v) { g_cpu.mem_stores++; (void)mem_w32(a, v); }

/* Address groups (generated code, tools/recomp/sh4gen_v2.py "address groups"). Accesses in one block whose
 * addresses are one value plus constants (a base register, its post-increments and pre-decrements,
 * displacements, copies, add #imm) share one RAM test. At the group's first access the generated code
 * calls mem_grp (only loads) or mem_grp_st (with stores) on b = the lowest address of the group, and
 * span = the highest access start minus b: it returns the host pointer of b if every access of the
 * group would take its fast path (main RAM, the same 16 MiB mirror so that start + k maps to pointer
 * + k, and for stores no watched code word in the lines of their start addresses, s0 .. s1 past b),
 * else NULL. Each access then reads or writes pointer + k when the pointer is set, or does exactly
 * what the plain access does (the out-of-line mem_*_nf below) when it is NULL. Nothing between the
 * check and the accesses can make it wrong: the addresses are fixed by the code, and a line becomes
 * watched only through a lookup (recomp.c watch_range, recomp_code_ok), never inside a block (a store
 * only ever drops a line's watch). */
#ifndef __3DS__
extern u64 g_mem_grp_plain;   /* host: grouped accesses that took the plain path (the run summary) */
#endif
u8  mem_read8_nf(u32 a);
u16 mem_read16_nf(u32 a);
u32 mem_read32_nf(u32 a);
u32 mem_w8_nf(u32 a, u8 v);
u32 mem_w16_nf(u32 a, u16 v);
u32 mem_w32_nf(u32 a, u32 v);
/* The failing check is rare, so the plain accesses behind it are cold code (docs/design/fixed-tables.md "Fixed tables
 * and the CPU struct"). The checks were one expression, `(MEM_RAM(b) && o + span < RAM_SIZE) ? ptr : 0`, with
 * a LIKELY(p != 0) at each access: jump threading separated the accesses from that hint, GCC guessed the tails
 * (`mov r3, lr; bl gc_*_nf; b back`) at 29-50% in the blocks it threaded, and about 30% of them stayed inline
 * in hot function bodies (tools/layout/coldsplit.py moves a block when every edge into it is at most 10.5% or when it
 * is estimated below 0.5% of the entry). Now each failing test is its own branch with UNLIKELY, and the
 * accessors keep LIKELY(p != 0): in recomp_blocks_00.c (fast set) 2,581 of the hot text's `bl gc_*` fell to
 * 52, in recomp_fblocks_00.c 1,277 to 359. A probability form (__builtin_expect_with_probability 0.99,
 * 0.999, 0.9999) was measured and is no better: slightly more hot calls and more hot instructions in both
 * files, so the plain hints stay. Layout only: the code run is the same. */
#if MEM_RAM_AT_GUEST
/* One compare for the whole group: the place of b has the two low bits of its top byte clear, so that byte of p + span is 0x0C only
 * if p's is and the group ends inside the 16 MiB. */
FORCEINLINE u8 *mem_grp(u32 b, u32 span) {
    const u32 p = mem_host(b);
    if (UNLIKELY(!MEM_HOST_OK(p + span))) return (u8 *)0;
    if (!p) __builtin_unreachable();
    return (u8 *)(uintptr_t)p;
}
/* s0 <= s1 <= span, s1 - s0 <= 96: the lines of the first store to the last one (a line more is tested at times) */
FORCEINLINE u8 *mem_grp_st(u32 b, u32 span, u32 s0, u32 s1) {
    const u32 p = mem_host(b);
    if (UNLIKELY(!mem_host_store(p + span, p + s0, s1 - s0))) return (u8 *)0;
    if (!p) __builtin_unreachable();
    return (u8 *)(uintptr_t)p;
}
#else
FORCEINLINE u8 *mem_grp(u32 b, u32 span) {
    u32 o = b & (RAM_SIZE - 1);
    if (UNLIKELY(!MEM_RAM(b))) return (u8 *)0;
    if (UNLIKELY(o + span >= RAM_SIZE)) return (u8 *)0;
    return g_ram_arr + o;
}
/* s0 <= s1 <= span, s1 - s0 <= 96: at most five lines, all tested (lines between two store starts too) */
FORCEINLINE u8 *mem_grp_st(u32 b, u32 span, u32 s0, u32 s1) {
    u32 o = b & (RAM_SIZE - 1);
    if (UNLIKELY(!MEM_RAM(b))) return (u8 *)0;
    if (UNLIKELY(o + span >= RAM_SIZE)) return (u8 *)0;
    u32 w = g_code_line[(o + s0) >> 5] | g_code_line[(o + s1) >> 5];
    if (s1 - s0 > 32) w |= g_code_line[(o + s0 + 32) >> 5];
    if (s1 - s0 > 64) w |= g_code_line[(o + s0 + 64) >> 5];
    return UNLIKELY(w) ? (u8 *)0 : g_ram_arr + o;
}
#endif
FORCEINLINE u8 mem_read8g(const u8 *p, u32 k, u32 a) {
    if (LIKELY(p != 0)) return p[k];
    return MEM_CALL1(u8, mem_read8_nf, a);
}
FORCEINLINE u16 mem_read16g(const u8 *p, u32 k, u32 a) {
    if (LIKELY(p != 0)) { u16 v; memcpy(&v, p + k, 2); return v; }
    return MEM_CALL1(u16, mem_read16_nf, a);
}
FORCEINLINE u32 mem_read32g(const u8 *p, u32 k, u32 a) {
    if (LIKELY(p != 0)) { u32 v; memcpy(&v, p + k, 4); return v; }
    return MEM_CALL1(u32, mem_read32_nf, a);
}
FORCEINLINE u32 mem_w8g(u8 *p, u32 k, u32 a, u8 v) {
    if (LIKELY(p != 0)) { p[k] = v; return 0; }
    return MEM_CALL2(mem_w8_nf, a, v);
}
FORCEINLINE u32 mem_w16g(u8 *p, u32 k, u32 a, u16 v) {
    if (LIKELY(p != 0)) { memcpy(p + k, &v, 2); return 0; }
    return MEM_CALL2(mem_w16_nf, a, v);
}
FORCEINLINE u32 mem_w32g(u8 *p, u32 k, u32 a, u32 v) {
    if (LIKELY(p != 0)) { memcpy(p + k, &v, 4); return 0; }
    return MEM_CALL2(mem_w32_nf, a, v);
}

/* Instruction fetch: game code always lives in main RAM. */
FORCEINLINE u16 mem_fetch16(u32 a) {
    if (LIKELY((a & 0x1C000000u) == 0x0C000000u)) {
        u16 v; memcpy(&v, g_ram_arr + (a & 0x00FFFFFFu), 2); return v;
    }
    return MEM_CALL1(u16, mem_read16_slow, a);
}

#pragma once
/* The native-port census (docs/design/native-sets.md): research logging in the host runner.
 *
 * What it records, over a run of the pure interpreter (SA_NO_RECOMP=1 SA_NO_NATIVE=1 SA_NO_IDLE_SKIP=1, where
 * every guest instruction, load and store is seen with its exact PC): every Dreamcast hardware access by
 * guest PC and device; backward-branch loops, poll loops (the idle detector's and others); who reads and
 * writes the draw scratch regions; computed jumps and calls through registers, irregular returns and stack
 * switches; code that is overwritten (overlay loads), stored to, or read as data; every function entry that
 * is called, with its call sites; BIOS calls and DMA starts. All counts are per scene category.
 *
 * It is LOGGING ONLY and compiled in only with -DSA_CENSUS (tools/research/census_build.sh builds such a runner
 * without the generated tables). In every other build, and in a census build without the SA_CENSUS=dir
 * switch, every hook below is nothing: no emulated state, no hash and no timing changes.
 *
 * The hooks live in the instruction handlers (sh4_ops.h), the interpreter loop (sh4.c), the memory
 * and device models (mem.c, dc_hw.c, hle.c) and the host runner's field loop; the implementation is
 * platform/host/census.c. */
#include "core/types.h"

#ifdef SA_CENSUS

extern int g_cs_on;           /* SA_CENSUS=dir was given */
extern int g_cs_cap;          /* an idle-loop candidate is being watched: all loads are seen */
extern int g_cs_tv;           /* a timer value was just read: the next stores are checked for a copy of it */
extern int g_cs_irq;          /* inside an interrupt handler: its stores mark the variables it sets */
#define CS(x) do { if (UNLIKELY(g_cs_on)) { x; } } while (0)

/* kinds of control transfers */
enum { CS_BSR, CS_BSRF, CS_JSR, CS_JMP, CS_BRAF, CS_RTS, CS_RTE };
/* odd instructions (cs_misc) */
enum { CS_M_TRAPA = 1, CS_M_CACHEOP, CS_M_LDTLB, CS_M_SLEEP };
/* device-side bulk transfers */
enum { CS_DMA_CH2, CS_DMA_PVR, CS_DMA_AICA, CS_DMA_MAPLE, CS_DMA_GD, CS_DMA_RAMW };

extern u8 cs_xbm[];           /* one bit per executed halfword of main RAM (offset >> 1) */
extern u8 cs_linef[];         /* per 32-byte line of main RAM: bit 0 inside a watched region, bit 1 executed code, bit 2 holds a word set in an interrupt handler */
extern u32 g_cs_hwcount, g_cs_hlecount;

void cs_exec_new(u32 pc);
void cs_ld_slow(u32 a, u32 sz, u32 v);
void cs_st_slow(u32 a, u32 sz, u32 v);
void cs_call(int kind, u32 pc, u32 target);
void cs_jump(int kind, u32 pc, u32 target);
void cs_ret(int kind, u32 pc, u32 target);
void cs_back(u32 branch_pc, u32 target);
void cs_idle_arm(u32 branch_pc, u32 target);
void cs_idle_exit(u32 branch_pc, u32 target);
void cs_pref(u32 a);
void cs_hle(u32 stub);
void cs_irq(u32 evt, u32 spc);
void cs_sr(u32 old, u32 v);
void cs_misc(int kind, u32 arg);
void cs_fpscr(u32 old, u32 v);
void cs_dma(int kind, u32 dst, u32 src, u32 len);
void cs_ramw(u32 off, u32 len);
int cs_open(const char *dir);
void cs_field(u32 frame);
void cs_close(void);

/* the instruction handlers' view (sh4_ops.h) */
static inline void cs_exec(u32 pc) {
    if ((pc & 0x1C000000u) != 0x0C000000u) return;
    u32 off = pc & 0xFFFFFFu;
    if (UNLIKELY(!((cs_xbm[off >> 4] >> ((off >> 1) & 7)) & 1))) cs_exec_new(pc);
}

/* main RAM is [0x0C000000..0x0CFFFFFF] in every mirror (mem.h MEM_RAM); mem.h is included before this point */
#define CS_RAMTOP(a) ((((a) >> 24) & 0x1Cu) == 0x0Cu && ((a) >> 24) < 0xE0u)
static inline void cs_ld(u32 a, u32 sz, u32 v) {
    if (!CS_RAMTOP(a) || cs_linef[(a & 0xFFFFFFu) >> 5] || g_cs_cap) cs_ld_slow(a, sz, v);
}
static inline void cs_st(u32 a, u32 sz, u32 v) {
    if (!CS_RAMTOP(a) || cs_linef[(a & 0xFFFFFFu) >> 5] || g_cs_tv || g_cs_irq) cs_st_slow(a, sz, v);
}

#else
#define CS(x) ((void)0)
#endif

#pragma once

#include "core/types.h"

/* ARM7DI interpreter for the AICA sound CPU (ARM state only, ARMv4 subset:
 * data processing, multiply/long multiply, single/halfword/block transfer,
 * SWP, MRS/MSR, B/BL/BX, SWI). Memory goes through aica_arm_read/write. */

typedef struct Arm7 {
    u32 r[16];
    u32 cpsr, spsr;
    u32 bank_r13[6], bank_r14[6], bank_spsr[6]; /* usr/sys, fiq, irq, svc, abt, und */
    u32 fiq_r8_12[5], usr_r8_12[5];
    int fiq_line;          /* FIQ input level from the AICA */
    int running;           /* 0 while held in reset (ARMRST) */
    u64 instructions;
    /* idle-loop detection (see arm7_run) */
    u32 idle_target, idle_cpsr, idle_stores;
    u32 idle_regs[15];
    u64 idle_skips;
    u32 idle_reg_reads;
    int deep_idle;         /* sleeping until FIQ or g_arm_wake */
} Arm7;

extern Arm7 g_arm;
/* Set by anything outside the ARM that can change what it polls (SH-4 writes
 * to sound RAM or AICA registers). Wakes an ARM parked in an idle loop. */
extern int g_arm_wake;
/* The ARM7's accesses at 0x810000 and above (only the 24-bit decode's repeats serve them; MASARU's walk after a
 * program change its bank refuses goes there: docs/design/sound.md "The ARM7's address space"). Counted by the sound
 * side's thread, read by the logs without a lock. */
extern u32 g_arm7_far;

void arm7_reset(Arm7 *a);
void arm7_run(Arm7 *a, int count);
void arm7_set_fiq(Arm7 *a, int level);

/* Statically compiled sound-driver code (tools/recomp/arm7gen.py -> source/recomp/
 * arm7_static.inc), used while the compiled words match sound RAM. */
extern u32 g_arm7_code_end;  /* compiled code lies below this ARAM offset (0 = none) */
extern int g_arm7_recheck;   /* set by SH-4 writes below g_arm7_code_end */
void arm7_static_reset(void); /* (re)validate, e.g. after loading the driver */

/* Provided by aica.c */
u32 aica_arm_read(u32 addr, int size);
void aica_arm_write(u32 addr, u32 v, int size);

/* ARM7DI interpreter for the AICA sound CPU.
 *
 * ARM state only (the AICA's ARM7DI has no Thumb). The pipeline is modelled
 * the usual way: while an instruction executes, r15 reads as its address + 8
 * (+12 for the shifted operand of a register-specified shift). Wave RAM
 * accesses are inlined; everything at 0x800000+ goes to the AICA registers. */
#include "core/sound/arm7.h"
#include "core/hw/mem.h"

Arm7 g_arm;

/* Memory-changing stores since the last idle check (a store of the value
 * already there, like re-pushing the same lr, cannot change what a loop sees). */
static u32 g_stores;
static u32 g_reg_reads;   /* AICA register reads (their values can change by themselves) */
/* Host profiling (SA_ARM7_READS): register reads per 16-bit register, executed
 * instructions per word address (first 128 KB), and run counts: executed,
 * deep-idle skips, woken by an SH-4 write, woken by FIQ. */
#ifndef __3DS__
u32 *g_arm_read_hist;
u32 *g_arm_pc_hist;
#endif
u32 g_arm_stat[4];
#ifdef __3DS__
#define ARM_STAT(i) ((void)0)
#else
#define ARM_STAT(i) (g_arm_stat[i]++)
#endif
int g_arm_wake;

#define F_N 0x80000000u
#define F_Z 0x40000000u
#define F_C 0x20000000u
#define F_V 0x10000000u
#define F_I 0x80u
#define F_F 0x40u

enum { M_USR = 0x10, M_FIQ = 0x11, M_IRQ = 0x12, M_SVC = 0x13, M_ABT = 0x17, M_UND = 0x1B, M_SYS = 0x1F };

static int bank_of(u32 mode) {
    switch (mode & 0x1F) {
    case M_FIQ: return 1;
    case M_IRQ: return 2;
    case M_SVC: return 3;
    case M_ABT: return 4;
    case M_UND: return 5;
    default: return 0;
    }
}

/* ---- memory ------------------------------------------------------------------- */

/* The ARM7's address decode: 24 address bits (the address space repeats every 16 MB); below 0x800000 sound RAM
 * (2 MB, repeated), from 0x800000 to 0xFFFFFF the AICA registers (32 KB, repeated), as flycast's aica::arm
 * readMem/writeMem decode it (addr &= 0x00FFFFFF; < 0x800000 sound RAM, else the registers at addr & 0x7FFF). A decode
 * where every access at 0x810000 or above reads 0 and writes nothing hangs the driver: MASARU's note-on walks a tone's layer list
 * from the part's bank base; a program change the bank refuses (Sand Hill's stage bank 1 has 8 programs and the
 * board asks for program 23) leaves the base at -1 and the old tone pointer, so the walk starts near 20 MB with a
 * layer count of 0: with zeros up there it found no layer until the pointer wrapped past 4 GB (the driver hung for
 * minutes, its looped voices stuck on and the music stream unfed); with the 16 MB repeat it lands in sound RAM and
 * finds one, seldom only after a long walk (docs/design/sound.md, "The ARM7's address space"). The Dreamcast itself was
 * not measured here. The sound-RAM path below 0x800000 is unchanged; the decode runs only on the out-of-line paths. */
#ifndef ARM7_PLANT /* tests/arm7_decode_check.c: 1 no 24-bit repeat, 2 nothing at 0x810000 and above (1 and 2 together:
                    * the old decode) */
#define ARM7_PLANT(n) 0
#endif
/* Accesses at 0x810000 and above, which only the decode's repeats serve (arm7.h g_arm7_far: the console's aud: line
 * and the gate sound-driver read it). Counted here, on the out-of-line paths only. */
u32 g_arm7_far;
static inline u32 arm_a24(u32 a) {
    if (a >= 0x810000u) g_arm7_far++;
    return ARM7_PLANT(1) ? a : a & 0x00FFFFFFu;
}
#define ARM_REG_GONE(m) (ARM7_PLANT(2) && (m) >= 0x810000u)

/* AICA register reads are rare: out of line, so that rd32's sound-RAM path
 * inlines into the generated static code (it was a call at 219 sites). */
static __attribute__((noinline)) u32 rd32_io(u32 a) {
    const u32 m = arm_a24(a);
    if (m < 0x800000u) {
        u32 v;
        memcpy(&v, g_aram + (m & (ARAM_SIZE - 1) & ~3u), 4);
        u32 rot = (a & 3) * 8;
        return rot ? (v >> rot) | (v << (32 - rot)) : v;
    }
    g_reg_reads++;
#ifndef __3DS__
    if (g_arm_read_hist) g_arm_read_hist[(a & 0x7FFF) >> 1]++;
#endif
    if (ARM_REG_GONE(m)) return 0;
    return aica_arm_read(0x800000u | (m & 0x7FFCu), 4);
}
static inline __attribute__((always_inline)) u32 rd32(u32 a) {
    if (LIKELY(a < 0x800000u)) {
        u32 v;
        memcpy(&v, g_aram + (a & (ARAM_SIZE - 1) & ~3u), 4);
        u32 rot = (a & 3) * 8;
        return rot ? (v >> rot) | (v << (32 - rot)) : v;
    }
    return rd32_io(a);
}
static inline u32 rd16(u32 a) {
    if (LIKELY(a < 0x800000u)) { u16 v; memcpy(&v, g_aram + (a & (ARAM_SIZE - 1) & ~1u), 2); return v; }
    const u32 m = arm_a24(a);
    if (m < 0x800000u) { u16 v; memcpy(&v, g_aram + (m & (ARAM_SIZE - 1) & ~1u), 2); return v; }
    g_reg_reads++;
#ifndef __3DS__
    if (g_arm_read_hist) g_arm_read_hist[(a & 0x7FFF) >> 1]++;
#endif
    if (ARM_REG_GONE(m)) return 0;
    return aica_arm_read(0x800000u | (m & 0x7FFEu), 2) & 0xFFFF;
}
static inline u32 rd8(u32 a) {
    if (LIKELY(a < 0x800000u)) return g_aram[a & (ARAM_SIZE - 1)];
    const u32 m = arm_a24(a);
    if (m < 0x800000u) return g_aram[m & (ARAM_SIZE - 1)];
    g_reg_reads++;
#ifndef __3DS__
    if (g_arm_read_hist) g_arm_read_hist[(a & 0x7FFF) >> 1]++;
#endif
    if (ARM_REG_GONE(m)) return 0;
    return aica_arm_read(0x800000u | (m & 0x7FFFu), 1) & 0xFF;
}
u32 g_arm7_code_end;  /* compiled driver code lies below this ARAM offset (0 = none) */
int g_arm7_recheck;   /* SH-4 wrote below g_arm7_code_end: revalidate before use */
static void arm7_code_write(u32 a);
#define ARM_CODE_WRITE(a) do { if (UNLIKELY((a) < g_arm7_code_end)) arm7_code_write(a); } while (0)

static inline void wr32(u32 a, u32 v) {
    if (LIKELY(a < 0x800000u)) {
        u8 *p = g_aram + (a & (ARAM_SIZE - 1) & ~3u);
        u32 old;
        memcpy(&old, p, 4);
        if (old != v) { memcpy(p, &v, 4); g_stores++; ARM_CODE_WRITE(a); }
        return;
    }
    const u32 m = arm_a24(a); /* (the decode above) */
    if (m < 0x800000u) { wr32(m & (ARAM_SIZE - 1), v); return; }
    g_stores++;
    if (ARM_REG_GONE(m)) return;
    aica_arm_write(0x800000u | (m & 0x7FFCu), v, 4);
}
static inline void wr16(u32 a, u32 v) {
    if (LIKELY(a < 0x800000u)) {
        u16 h = (u16)v, old;
        u8 *p = g_aram + (a & (ARAM_SIZE - 1) & ~1u);
        memcpy(&old, p, 2);
        if (old != h) { memcpy(p, &h, 2); g_stores++; ARM_CODE_WRITE(a); }
        return;
    }
    const u32 m = arm_a24(a); /* (the decode above) */
    if (m < 0x800000u) { wr16(m & (ARAM_SIZE - 1), v); return; }
    g_stores++;
    if (ARM_REG_GONE(m)) return;
    aica_arm_write(0x800000u | (m & 0x7FFEu), v & 0xFFFF, 2);
}
static inline void wr8(u32 a, u32 v) {
    if (LIKELY(a < 0x800000u)) {
        u8 *p = &g_aram[a & (ARAM_SIZE - 1)];
        if (*p != (u8)v) { *p = (u8)v; g_stores++; ARM_CODE_WRITE(a); }
        return;
    }
    const u32 m = arm_a24(a); /* (the decode above) */
    if (m < 0x800000u) { wr8(m & (ARAM_SIZE - 1), v); return; }
    g_stores++;
    if (ARM_REG_GONE(m)) return;
    aica_arm_write(0x800000u | (m & 0x7FFFu), v & 0xFF, 1);
}

/* ---- modes ---------------------------------------------------------------------- */

static void set_mode(Arm7 *a, u32 newmode) {
    u32 old = a->cpsr & 0x1F;
    newmode &= 0x1F;
    if (old == newmode) return;
    int ob = bank_of(old), nb = bank_of(newmode);
    a->bank_r13[ob] = a->r[13];
    a->bank_r14[ob] = a->r[14];
    a->bank_spsr[ob] = a->spsr;
    if (old == M_FIQ) {
        memcpy(a->fiq_r8_12, &a->r[8], sizeof(a->fiq_r8_12));
        memcpy(&a->r[8], a->usr_r8_12, sizeof(a->usr_r8_12));
    }
    if (newmode == M_FIQ) {
        memcpy(a->usr_r8_12, &a->r[8], sizeof(a->usr_r8_12));
        memcpy(&a->r[8], a->fiq_r8_12, sizeof(a->fiq_r8_12));
    }
    a->r[13] = a->bank_r13[nb];
    a->r[14] = a->bank_r14[nb];
    a->spsr = a->bank_spsr[nb];
    a->cpsr = (a->cpsr & ~0x1Fu) | newmode;
}

static void write_cpsr(Arm7 *a, u32 v) {
    set_mode(a, v & 0x1F);
    a->cpsr = v;
}

/* User-bank register access for LDM/STM with the S bit. */
static u32 user_reg(Arm7 *a, int i) {
    u32 m = a->cpsr & 0x1F;
    if (m == M_USR || m == M_SYS || i < 8 || i == 15) return a->r[i];
    if (i >= 13) return i == 13 ? a->bank_r13[0] : a->bank_r14[0];
    return m == M_FIQ ? a->usr_r8_12[i - 8] : a->r[i];
}
static void set_user_reg(Arm7 *a, int i, u32 v) {
    u32 m = a->cpsr & 0x1F;
    if (m == M_USR || m == M_SYS || i < 8 || i == 15) { a->r[i] = v; return; }
    if (i >= 13) { if (i == 13) a->bank_r13[0] = v; else a->bank_r14[0] = v; return; }
    if (m == M_FIQ) a->usr_r8_12[i - 8] = v;
    else a->r[i] = v;
}

void arm7_reset(Arm7 *a) {
    memset(a, 0, sizeof(*a));
    a->cpsr = M_SVC | F_I | F_F;
    a->r[15] = 0;
}

void arm7_set_fiq(Arm7 *a, int level) { a->fiq_line = level; }

static void exception(Arm7 *a, u32 mode, u32 vector, u32 ret, u32 extra_mask) {
    u32 old = a->cpsr;
    set_mode(a, mode);
    a->spsr = old;
    a->r[14] = ret;
    a->cpsr |= F_I | extra_mask;
    a->r[15] = vector;
}

/* ---- helpers ---------------------------------------------------------------------- */

static inline int cond_ok(u32 cpsr, u32 c) {
    int n = (cpsr >> 31) & 1, z = (cpsr >> 30) & 1, cy = (cpsr >> 29) & 1, v = (cpsr >> 28) & 1;
    switch (c) {
    case 0x0: return z;
    case 0x1: return !z;
    case 0x2: return cy;
    case 0x3: return !cy;
    case 0x4: return n;
    case 0x5: return !n;
    case 0x6: return v;
    case 0x7: return !v;
    case 0x8: return cy && !z;
    case 0x9: return !cy || z;
    case 0xA: return n == v;
    case 0xB: return n != v;
    case 0xC: return !z && n == v;
    case 0xD: return z || n != v;
    case 0xE: return 1;
    default: return 0;
    }
}

static inline u32 ror32(u32 v, u32 s) { s &= 31; return s ? (v >> s) | (v << (32 - s)) : v; }

static inline void set_nz(Arm7 *a, u32 r) {
    a->cpsr = (a->cpsr & ~(F_N | F_Z)) | (r & F_N) | (r == 0 ? F_Z : 0);
}

/* Barrel shifter for data-processing operand 2. */
static inline __attribute__((always_inline)) u32 shifter(Arm7 *a, u32 op, u32 *carry) {
    if (op & (1u << 25)) {
        u32 rot = ((op >> 8) & 15) * 2;
        u32 v = ror32(op & 0xFF, rot);
        if (rot) *carry = v >> 31;
        return v;
    }
    u32 rm = op & 15;
    u32 type = (op >> 5) & 3;
    u32 v = a->r[rm];
    u32 amt;
    if (op & 0x10) {
        if (rm == 15) v += 4;
        amt = a->r[(op >> 8) & 15] & 0xFF;
        if (amt == 0) return v;
        switch (type) {
        case 0:
            if (amt < 32) { *carry = (v >> (32 - amt)) & 1; return v << amt; }
            *carry = amt == 32 ? (v & 1) : 0;
            return 0;
        case 1:
            if (amt < 32) { *carry = (v >> (amt - 1)) & 1; return v >> amt; }
            *carry = amt == 32 ? (v >> 31) : 0;
            return 0;
        case 2:
            if (amt < 32) { *carry = ((s32)v >> (amt - 1)) & 1; return (u32)((s32)v >> amt); }
            *carry = v >> 31;
            return (v >> 31) ? 0xFFFFFFFFu : 0;
        default:
            amt &= 31;
            if (amt == 0) { *carry = v >> 31; return v; }
            *carry = (v >> (amt - 1)) & 1;
            return ror32(v, amt);
        }
    }
    amt = (op >> 7) & 31;
    switch (type) {
    case 0:
        if (amt) *carry = (v >> (32 - amt)) & 1;
        return v << amt;
    case 1:
        if (amt == 0) { *carry = v >> 31; return 0; }
        *carry = (v >> (amt - 1)) & 1;
        return v >> amt;
    case 2:
        if (amt == 0) { *carry = v >> 31; return (v >> 31) ? 0xFFFFFFFFu : 0; }
        *carry = ((s32)v >> (amt - 1)) & 1;
        return (u32)((s32)v >> amt);
    default:
        if (amt == 0) { /* RRX */
            u32 c = (a->cpsr >> 29) & 1;
            *carry = v & 1;
            return (v >> 1) | (c << 31);
        }
        *carry = (v >> (amt - 1)) & 1;
        return ror32(v, amt);
    }
}

/* ---- instruction groups -------------------------------------------------------------- */

static inline __attribute__((always_inline)) void data_proc(Arm7 *a, u32 op, int *branched) {
    u32 opc = (op >> 21) & 15;
    int s = (op >> 20) & 1;
    u32 rn = (op >> 16) & 15, rd = (op >> 12) & 15;
    u32 carry = (a->cpsr >> 29) & 1;
    u32 b = shifter(a, op, &carry);
    u32 x = a->r[rn];
    if (rn == 15 && !(op & (1u << 25)) && (op & 0x10)) x += 4;
    u32 res = 0;
    int logical = 0, write = 1;
    u64 wide;
    u32 cflag = 0, vflag = 0;
    switch (opc) {
    case 0x0: res = x & b; logical = 1; break;
    case 0x1: res = x ^ b; logical = 1; break;
    case 0x2: res = x - b; cflag = x >= b; vflag = ((x ^ b) & (x ^ res)) >> 31; break;
    case 0x3: res = b - x; cflag = b >= x; vflag = ((b ^ x) & (b ^ res)) >> 31; break;
    case 0x4: wide = (u64)x + b; res = (u32)wide; cflag = (u32)(wide >> 32); vflag = (~(x ^ b) & (x ^ res)) >> 31; break;
    case 0x5: {
        u32 c = (a->cpsr >> 29) & 1;
        wide = (u64)x + b + c; res = (u32)wide; cflag = (u32)(wide >> 32); vflag = (~(x ^ b) & (x ^ res)) >> 31;
        break;
    }
    case 0x6: {
        u32 c = (a->cpsr >> 29) & 1;
        res = x - b - (1 - c); cflag = (u64)x >= (u64)b + (1 - c); vflag = ((x ^ b) & (x ^ res)) >> 31;
        break;
    }
    case 0x7: {
        u32 c = (a->cpsr >> 29) & 1;
        res = b - x - (1 - c); cflag = (u64)b >= (u64)x + (1 - c); vflag = ((b ^ x) & (b ^ res)) >> 31;
        break;
    }
    case 0x8: res = x & b; logical = 1; write = 0; break;
    case 0x9: res = x ^ b; logical = 1; write = 0; break;
    case 0xA: res = x - b; cflag = x >= b; vflag = ((x ^ b) & (x ^ res)) >> 31; write = 0; break;
    case 0xB: wide = (u64)x + b; res = (u32)wide; cflag = (u32)(wide >> 32); vflag = (~(x ^ b) & (x ^ res)) >> 31; write = 0; break;
    case 0xC: res = x | b; logical = 1; break;
    case 0xD: res = b; logical = 1; break;
    case 0xE: res = x & ~b; logical = 1; break;
    default: res = ~b; logical = 1; break;
    }
    if (write) {
        a->r[rd] = res;
        if (rd == 15) {
            *branched = 1;
            a->r[15] &= ~3u;
            if (s) write_cpsr(a, a->spsr);
            return;
        }
    }
    if (s) {
        if (!write && rd == 15) { write_cpsr(a, a->spsr); return; } /* TSTP etc. (ARMv2 style) */
        set_nz(a, res);
        if (logical) a->cpsr = (a->cpsr & ~F_C) | (carry ? F_C : 0);
        else a->cpsr = (a->cpsr & ~(F_C | F_V)) | (cflag ? F_C : 0) | (vflag ? F_V : 0);
    }
}

static inline __attribute__((always_inline)) void single_transfer(Arm7 *a, u32 op, int *branched) {
    int p = (op >> 24) & 1, u = (op >> 23) & 1, bb = (op >> 22) & 1, w = (op >> 21) & 1, l = (op >> 20) & 1;
    u32 rn = (op >> 16) & 15, rd = (op >> 12) & 15;
    u32 off;
    if (op & (1u << 25)) {
        u32 carry = 0;
        /* Register offset, Rm shifted by an immediate. Bit 25 means "register"
         * here but "rotated immediate" to shifter(), so clear it too. */
        off = shifter(a, op & ~((1u << 25) | 0x10u), &carry);
    } else off = op & 0xFFF;
    u32 base = a->r[rn];
    u32 addr = p ? (u ? base + off : base - off) : base;
    if (l) {
        u32 v = bb ? rd8(addr) : rd32(addr);
        if (!p) a->r[rn] = u ? base + off : base - off;
        else if (w) a->r[rn] = addr;
        a->r[rd] = v;
        if (rd == 15) { a->r[15] &= ~3u; *branched = 1; }
    } else {
        u32 v = a->r[rd];
        if (rd == 15) v += 4;
        if (bb) wr8(addr, v); else wr32(addr, v);
        if (!p) a->r[rn] = u ? base + off : base - off;
        else if (w) a->r[rn] = addr;
    }
    if (rn == 15 && (!p || w)) *branched = 1;
}

static inline __attribute__((always_inline)) void half_transfer(Arm7 *a, u32 op, int *branched) {
    int p = (op >> 24) & 1, u = (op >> 23) & 1, imm = (op >> 22) & 1, w = (op >> 21) & 1, l = (op >> 20) & 1;
    u32 rn = (op >> 16) & 15, rd = (op >> 12) & 15, sh = (op >> 5) & 3;
    u32 off = imm ? (((op >> 4) & 0xF0) | (op & 0xF)) : a->r[op & 15];
    u32 base = a->r[rn];
    u32 addr = p ? (u ? base + off : base - off) : base;
    if (l) {
        u32 v;
        if (sh == 1) v = rd16(addr);
        else if (sh == 2) v = (u32)(s32)(s8)rd8(addr);
        else v = (u32)(s32)(s16)rd16(addr);
        if (!p) a->r[rn] = u ? base + off : base - off;
        else if (w) a->r[rn] = addr;
        a->r[rd] = v;
        if (rd == 15) *branched = 1;
    } else {
        u32 v = a->r[rd];
        if (rd == 15) v += 4;
        wr16(addr, v);
        if (!p) a->r[rn] = u ? base + off : base - off;
        else if (w) a->r[rn] = addr;
    }
}

static inline __attribute__((always_inline)) void block_transfer(Arm7 *a, u32 op, int *branched) {
    int p = (op >> 24) & 1, u = (op >> 23) & 1, s = (op >> 22) & 1, w = (op >> 21) & 1, l = (op >> 20) & 1;
    u32 rn = (op >> 16) & 15;
    u32 list = op & 0xFFFF;
    u32 n = 0;
    for (int i = 0; i < 16; i++) n += (list >> i) & 1;
    u32 base = a->r[rn];
    u32 start;
    if (u) start = p ? base + 4 : base;
    else start = p ? base - n * 4 : base - n * 4 + 4;
    u32 newbase = u ? base + n * 4 : base - n * 4;
    int user = s && !(l && (list & 0x8000));
    u32 addr = start;
    if (l) {
        if (w) a->r[rn] = newbase;
        for (u32 m = list; m; m &= m - 1) {
            int i = __builtin_ctz(m);
            u32 v = rd32(addr);
            addr += 4;
            if (user) set_user_reg(a, i, v); else a->r[i] = v;
        }
        if (list & 0x8000) {
            a->r[15] &= ~3u;
            *branched = 1;
            if (s) write_cpsr(a, a->spsr);
        }
    } else {
        for (u32 m = list; m; m &= m - 1) {
            int i = __builtin_ctz(m);
            u32 v = user ? user_reg(a, i) : a->r[i];
            if (i == 15) v += 4;
            wr32(addr, v);
            addr += 4;
        }
        if (w) a->r[rn] = newbase;
    }
}

/* The idle check's snapshot of r0-r14 (60 bytes): copied as a struct so the
 * compiler emits LDM/STM, and compared word by word instead of a memcmp call. */
typedef struct __attribute__((may_alias)) { u32 w[15]; } Arm7Regs15;
static inline __attribute__((always_inline)) int arm7_regs_same(const Arm7 *a) {
    for (int i = 0; i < 15; i++)
        if (a->r[i] != a->idle_regs[i]) return 0;
    return 1;
}

/* ---- main loop ------------------------------------------------------------------------ */

/* Execute the instruction `op` at `pc`. Returns 1 when arm7_run must end
 * its slice (idle loop detected). Inlined into the generated static
 * driver code with constant operands, so decoding folds away. */
static inline __attribute__((always_inline)) int arm7_step(Arm7 *a, u32 pc, u32 op) {
    a->r[15] = pc + 8;
    int branched = 0;
    a->instructions++;
    if (!cond_ok(a->cpsr, op >> 28)) { a->r[15] = pc + 4; return 0; }
    u32 top = (op >> 25) & 7;
    switch (top) {
    case 0:
        if ((op & 0x0FFFFFF0u) == 0x012FFF10u) { /* BX */
            a->r[15] = a->r[op & 15] & ~1u;
            branched = 1;
        } else if ((op & 0x0FC000F0u) == 0x00000090u) { /* MUL / MLA */
            u32 rd = (op >> 16) & 15, rn = (op >> 12) & 15, rs = (op >> 8) & 15, rm = op & 15;
            u32 r = a->r[rm] * a->r[rs];
            if (op & (1u << 21)) r += a->r[rn];
            a->r[rd] = r;
            if (op & (1u << 20)) set_nz(a, r);
        } else if ((op & 0x0F8000F0u) == 0x00800090u) { /* UMULL / UMLAL / SMULL / SMLAL */
            u32 hi = (op >> 16) & 15, lo = (op >> 12) & 15, rs = (op >> 8) & 15, rm = op & 15;
            u64 r;
            if (op & (1u << 22)) r = (u64)((s64)(s32)a->r[rm] * (s64)(s32)a->r[rs]);
            else r = (u64)a->r[rm] * a->r[rs];
            if (op & (1u << 21)) r += ((u64)a->r[hi] << 32) | a->r[lo];
            a->r[lo] = (u32)r;
            a->r[hi] = (u32)(r >> 32);
            if (op & (1u << 20))
                a->cpsr = (a->cpsr & ~(F_N | F_Z)) | ((u32)(r >> 32) & F_N) | (r == 0 ? F_Z : 0);
        } else if ((op & 0x0FB00FF0u) == 0x01000090u) { /* SWP / SWPB */
            u32 rn = (op >> 16) & 15, rd = (op >> 12) & 15, rm = op & 15;
            u32 addr = a->r[rn];
            if (op & (1u << 22)) { u32 t = rd8(addr); wr8(addr, a->r[rm]); a->r[rd] = t; }
            else { u32 t = rd32(addr); wr32(addr, a->r[rm]); a->r[rd] = t; }
        } else if ((op & 0x0E000090u) == 0x00000090u && (op & 0x60)) {
            half_transfer(a, op, &branched);
        } else if ((op & 0x0FBF0FFFu) == 0x010F0000u) { /* MRS */
            a->r[(op >> 12) & 15] = (op & (1u << 22)) ? a->spsr : a->cpsr;
        } else if ((op & 0x0DB0F000u) == 0x0120F000u) { /* MSR */
            u32 v;
            if (op & (1u << 25)) v = ror32(op & 0xFF, ((op >> 8) & 15) * 2);
            else v = a->r[op & 15];
            u32 mask = 0;
            if (op & (1u << 19)) mask |= 0xFF000000u;
            if (op & (1u << 16)) mask |= 0x000000FFu;
            if (op & (1u << 22)) a->spsr = (a->spsr & ~mask) | (v & mask);
            else {
                if ((a->cpsr & 0x1F) == M_USR) mask &= 0xFF000000u;
                write_cpsr(a, (a->cpsr & ~mask) | (v & mask));
            }
        } else {
            data_proc(a, op, &branched);
        }
        break;
    case 1:
        if ((op & 0x0DB0F000u) == 0x0120F000u) { /* MSR immediate */
            u32 v = ror32(op & 0xFF, ((op >> 8) & 15) * 2);
            u32 mask = 0;
            if (op & (1u << 19)) mask |= 0xFF000000u;
            if (op & (1u << 16)) mask |= 0x000000FFu;
            if (op & (1u << 22)) a->spsr = (a->spsr & ~mask) | (v & mask);
            else {
                if ((a->cpsr & 0x1F) == M_USR) mask &= 0xFF000000u;
                write_cpsr(a, (a->cpsr & ~mask) | (v & mask));
            }
        } else data_proc(a, op, &branched);
        break;
    case 2:
    case 3:
        single_transfer(a, op, &branched);
        break;
    case 4:
        block_transfer(a, op, &branched);
        break;
    case 5: { /* B / BL */
        s32 off = (s32)(op << 8) >> 6;
        if (op & (1u << 24)) a->r[14] = pc + 4;
        a->r[15] = pc + 8 + (u32)off;
        branched = 1;
        /* Idle loop: back at the same loop head with the same registers and
         * no stores since the last visit. Nothing can change until an
         * interrupt or the SH-4 writes, so end this time slice. */
        if (off < 0 && !(op & (1u << 24))) {
            u32 t = a->r[15];
            if (t == a->idle_target && g_stores == a->idle_stores &&
                a->cpsr == a->idle_cpsr && arm7_regs_same(a)) {
                a->idle_skips++;
                /* If the loop read no AICA registers, only an interrupt or
                 * an SH-4 write can end it: sleep until then. */
                if (g_reg_reads == a->idle_reg_reads) { a->deep_idle = 1; g_arm_wake = 0; }
                return 1;
            }
            a->idle_target = t;
            a->idle_cpsr = a->cpsr;
            *(Arm7Regs15 *)a->idle_regs = *(const Arm7Regs15 *)a->r;
            g_stores = a->idle_stores = 0;
            a->idle_reg_reads = g_reg_reads;
        }
        break;
    }
    case 6: /* coprocessor transfers: none on the AICA */
        exception(a, M_UND, 0x04, pc + 4, 0);
        branched = 1;
        break;
    default:
        if ((op & 0x0F000000u) == 0x0F000000u) exception(a, M_SVC, 0x08, pc + 4, 0);
        else exception(a, M_UND, 0x04, pc + 4, 0);
        branched = 1;
        break;
    }
    if (!branched) a->r[15] = pc + 4;
    return 0;
}

#if defined(__has_include)
#if __has_include("recomp/arm7_static.inc")
#include "recomp/arm7_static.inc"   /* tools/recomp/arm7gen.py: arm7_static_step(), k_arm7_ops[] */
#define ARM7_STATIC 1
#endif
#endif

extern int g_recomp_enabled;

#ifdef ARM7_STATIC
static int g_arm7_static_ok;  /* the compiled words match sound RAM */
static void arm7_static_validate(void) {
    g_arm7_static_ok = 0;
    g_arm7_code_end = 0;
    g_arm7_recheck = 0;
    if (!g_recomp_enabled) return;  /* interpreter-only reference runs */
    for (u32 w = 0; w < ARM7_STATIC_WORDS; w++) {
        if (!k_arm7_code[w]) continue;
        u32 v;
        memcpy(&v, g_aram + w * 4, 4);
        if (v != k_arm7_ops[w]) return;
    }
    g_arm7_static_ok = 1;
    g_arm7_code_end = ARM7_STATIC_WORDS * 4;
}
static void arm7_code_write(u32 a) {
    u32 w = a >> 2;
    if (w < ARM7_STATIC_WORDS && k_arm7_code[w]) {
        u32 v;
        memcpy(&v, g_aram + w * 4, 4);
        if (v != k_arm7_ops[w]) { g_arm7_static_ok = 0; g_arm7_code_end = 0; }
    }
}
#else
static void arm7_code_write(u32 a) { (void)a; }
#endif

void arm7_static_reset(void) {
#ifdef ARM7_STATIC
    arm7_static_validate();
#endif
}

void arm7_run(Arm7 *a, int count) {
    if (!a->running) return;
    if (a->deep_idle) {
        if (!g_arm_wake && !(a->fiq_line && !(a->cpsr & F_F))) { a->idle_skips++; ARM_STAT(1); return; }
        ARM_STAT(g_arm_wake ? 2 : 3);
        a->deep_idle = 0;
    }
    ARM_STAT(0);
#ifdef ARM7_STATIC
    if (UNLIKELY(g_arm7_recheck)) arm7_static_validate();
#endif
    while (count-- > 0) {
        if (a->fiq_line && !(a->cpsr & F_F)) {
            /* LR_fiq = next instruction + 4, so SUBS pc, lr, #4 returns to it. */
            exception(a, M_FIQ, 0x1C, a->r[15] + 4, F_F);
        }
        u32 pc = a->r[15];
#ifndef __3DS__
        if (g_arm_pc_hist) g_arm_pc_hist[(pc >> 2) & 0x7FFF]++;
#endif
#ifdef ARM7_STATIC
        if (LIKELY(g_arm7_static_ok)) {
            if (arm7_static_step(a, pc)) return;
            continue;
        }
#endif
        if (arm7_step(a, pc, rd32(pc))) return;
    }
}

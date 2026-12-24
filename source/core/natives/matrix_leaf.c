/* The matrix library's short routines in a lean form (matrix_leaf.h; docs/design/natives.md, "The matrix library's
 * leaves").
 *
 * The game calls these routines thousands of times a picture. matrix_native.c answers each call with the right arithmetic,
 * but more than half of a call's cost lay around it: one test after another, guest addresses made into host pointers word by
 * word, matrices moved four words at a time, registers saved, the return written out again in every routine. A lean form is
 *
 *   - one gate: the slice holds the call, FPSCR.PR = SZ = 0, every pointer is 0x8Cxxxxxx, aligned and not in the last
 *     64 KB of main RAM, no line that is written holds watched code, and what the routine asks itself (the current
 *     matrix is meant, not one in memory; the stack is not full; ...). Five forms have a second one behind them for data
 *     named 0x0Cxxxxxx ("the other name", below);
 *   - the work, with the matrices moved in blocks and every value in a register;
 *   - the registers the routine leaves, and one of four ends that all forms share: T, the store count, the slice, the
 *     instruction count, and the jump to the return address.
 *
 * A call that the gate refuses has written nothing. It goes to matrix_native.c's own block, the mx_ function of the same
 * name, which answers it or hands it to the game's code. So a form never stops half way, and may refuse more than it must.
 *
 * What a call leaves is what the mx_ block leaves, bit for bit: the float operations are the same in the same order, the
 * words are written in the same order wherever one could be read again, and the registers, T and the counts are the
 * same. What each routine does is described at the mx_ blocks. tests/matrix_leaf_check.c compares the two on forged calls.
 *
 * On the 3DS this file is compiled with the generated code's register flags (Makefile, GEN_CALL_USED). Only blocks are
 * here: they are entered through recomp_enter or by a jump from another block, so nobody needs r4-r10 kept, and no form
 * saves a register. */
#include "core/natives/matrix_leaf.h"
#include "core/natives/longline.h"
#include "core/natives/trifar_guest.h"
#include "core/recomp.h"
#include "core/sh4_ops.h"
#include "core/natives/native_common.h"
#include "core/natives/ninja_native.h" /* NATIVE_INSNS */
#include "core/fast/fast.h" /* FAST_RT */

#ifdef ML_CALLED
#include "core/whole.h"
#else
int g_mx_leaf = ML_BUILT;

#ifndef __3DS__
#include <stdio.h>
#include <stdlib.h>
/* host switch: SA_MX_LEAF=MASK, the 3DS's config key leaves */
__attribute__((constructor)) static void ml_host_init(void) {
    const char *v = getenv("SA_MX_LEAF");
    if (!v || !*v) return;
    g_mx_leaf = (int)strtol(v, NULL, 0) & ML_BUILT;
    printf("leaves: mask %d (built %d)\n", g_mx_leaf, ML_BUILT);
}
#endif
#endif

#ifndef NO_NATIVE_MATRIX

/* a planted fault (tests/matrix_leaf_check.c has the list); elsewhere 0, and the code is as it reads without them */
#ifndef ML_PLANT
#define ML_PLANT(k) 0
#endif

#ifdef NATIVE_TEST_EXITS
/* Test build: also refuse pseudo-random calls. */
static u32 g_ml_rng = 11;
#define ML_TEST_EXIT() ((u32)native_test_rng(&g_ml_rng, 3))
#else
#define ML_TEST_EXIT() 0u
#endif

typedef u32 ml_u32 __attribute__((may_alias));
typedef u64 ml_u64 __attribute__((may_alias));
typedef f32 ml_f32 __attribute__((may_alias));

/* A guest pointer as the game has them, 0x8Cxxxxxx, as its offset in main RAM; any other address comes out above ML_TOP. */
#define ML_OFF(a) ((a) - 0x8C000000u)
#define ML_OFF0(a) (((a) & 0x7FFFFFFFu) - 0x0C000000u)  /* and those of the form 0x0Cxxxxxx */
#define ML_TOP 0x00FF0000u
#define ML_TOP5 ((ML_TOP >> 5) & ~0xFFFu)   /* in lines, for a 32-byte aligned offset */
#define ML_HOST(o) (g_ram_arr + (o))
#define ML_MODE (FPSCR_PR | FPSCR_SZ)

/* the watched-code flags of the four 32-byte lines from offset o on */
FORCEINLINE u32 ml_lines(u32 o) { u32 w; memcpy(&w, g_code_line + (o >> 5), 4); return ML_PLANT(3) ? w & 0xFFu : w; }
FORCEINLINE u32 ml_rd(const u8 *p) { return *(const ml_u32 *)p; }
FORCEINLINE void ml_wr(u8 *p, u32 v) { *(ml_u32 *)p = v; }

/* The matrix stack's three words: its pointer 0x8C88F538 (the current matrix's slot), and from there the depth allowed and the depth. */
#define ML_V 0x88F538u
#define ML_V_MAX 0xA0u
#define ML_V_DEPTH 0xA4u

/* ==== words ====================================================================================================
 *
 * What GCC does not write by itself is a word of a few lines of assembly on the 3DS: a chain of tests with one branch, a
 * block of floats or registers moved by one instruction, and the ends. The same words are plain C everywhere else, and
 * the forms below are written once. A name like s8 in a word is the register it takes: s0-s7 are a matrix's columns,
 * s4-s11 or s8-s11 sums, s12-s15 a vector or the factors. */
#if defined(__3DS__) && defined(RECOMP_RLINKS_ON) && !defined(SA_UNTIMED_NOSLICE)
#define ML_OPAQUE(x) __asm__("" : "+r"(x))
/* c, hidden once: else GCC sees that r0 still holds it at the jumps and works with a copy in a second register */
#define ML_ENTER(c) ML_OPAQUE(c)

/* two words of an 8-byte aligned pair */
#define ML_TWO(lo, hi, p) ML_TWO_(lo, hi, p, u64 t_)
#define ML_TWO_R6(lo, hi, p) ML_TWO_(lo, hi, p, register u64 t_ __asm__("r6"))
#define ML_TWO_(lo, hi, p, var) \
    u32 lo, hi; do { var; __asm__("ldrd %0, %H0, %1" : "=r"(t_) : "m"(*(const ml_u64 *)(p))); lo = (u32)t_; hi = (u32)(t_ >> 32); } while (0)

/* Not a word aligned offset up to ML_TOP? Turned right by 2, the low bits make it large. The same for two of them, and for a line's. */
FORCEINLINE int ml_far(u32 o) { int f; __asm__("cmp %1, %2, ror #2" : "=@cccc"(f) : "r"(ML_TOP >> 2), "r"(o)); return f; }
FORCEINLINE int ml_far2(u32 o, u32 p) {
    int f;
    __asm__("cmp %1, %2, ror #2\n\tcmpcs %1, %3, ror #2" : "=@cccc"(f) : "r"(ML_TOP >> 2), "r"(o), "r"(p));
    return f;
}
FORCEINLINE int ml_far32(u32 o) { int f; __asm__("cmp %1, %2, ror #5" : "=@cccc"(f) : "r"(ML_TOP5), "r"(o)); return f; }
/* the pop's: *d less r4 levels, and refuse when that is 0 or the slot's offset o is far (or the last one allowed) */
FORCEINLINE int ml_far_pop(u32 *d, u32 levels, u32 o) {
    int f;
    __asm__("subs %1, %1, %2\n\tcmpne %3, %4, ror #5" : "=@ccls"(f), "+r"(*d) : "r"(levels), "r"(ML_TOP5), "r"(o));
    return f;
}

/* The gate: *left = the slice after n instructions. Refuse when the slice is shorter, the FPU in another mode, or a word not 0. */
#define ML_GATE(more, ...) do { int b_; \
    __asm__("subs %1, %1, %2\n\ttstge %3, %4" more : "=@ccne"(b_), "+r"(*left) : "I"(n), "r"(fpscr), "I"(ML_MODE), ##__VA_ARGS__); return b_; } while (0)
FORCEINLINE int ml_gate0(s32 *left, const s32 n, u32 fpscr) { ML_GATE(""); }
FORCEINLINE int ml_gate1(s32 *left, const s32 n, u32 fpscr, u32 x) { ML_GATE("\n\tteqeq %5, #0", "r"(x)); }
FORCEINLINE int ml_gate2(s32 *left, const s32 n, u32 fpscr, u32 x, u32 y) { ML_GATE("\n\tteqeq %5, #0\n\tteqeq %6, #0", "r"(x), "r"(y)); }
FORCEINLINE int ml_gate3(s32 *left, const s32 n, u32 fpscr, u32 x, u32 y, u32 z) {
    ML_GATE("\n\tteqeq %5, #0\n\tteqeq %6, #0\n\tteqeq %7, #0", "r"(x), "r"(y), "r"(z));
}

/* ---- floats in blocks ---- */
#define ML_F(v, reg) register f32 v __asm__(#reg)
#define ML_IN(p, n) "m"(*(const u8 (*)[n])(p))
#define ML_OUT(p, n) "=m"(*(u8 (*)[n])(p))
#define ML_ALL "s0", "s1", "s2", "s3", "s4", "s5", "s6", "s7", "s8", "s9", "s10", "s11", "s12", "s13", "s14", "s15"
/* the vector at p */
#define ML_VEC3(p, x, y, z) \
    ML_F(x, s12); ML_F(y, s13); ML_F(z, s14); __asm__("vldmia %3, {s12-s14}" : "=t"(x), "=t"(y), "=t"(z) : "r"(p), ML_IN(p, 12))
/* the matrix's next two columns at q, and q moved on */
#define ML_NEXT8(q, a, b, c, d, e, f, g, h) \
    ML_F(a, s0); ML_F(b, s1); ML_F(c, s2); ML_F(d, s3); ML_F(e, s4); ML_F(f, s5); ML_F(g, s6); ML_F(h, s7); \
    __asm__("vldmia %0!, {s0-s7}" : "+r"(q), "=t"(a), "=t"(b), "=t"(c), "=t"(d), "=t"(e), "=t"(f), "=t"(g), "=t"(h) : ML_IN(q, 32))
/* the same, not before the sums o have taken the last two (GCC would keep those in other registers) */
#define ML_NEXT8_AFTER(q, o0, o1, o2, a, b, c, d, e, f, g, h) \
    ML_F(a, s0); ML_F(b, s1); ML_F(c, s2); ML_F(d, s3); ML_F(e, s4); ML_F(f, s5); ML_F(g, s6); ML_F(h, s7); \
    __asm__("vldmia %0!, {s0-s7}" : "+r"(q), "=t"(a), "=t"(b), "=t"(c), "=t"(d), "=t"(e), "=t"(f), "=t"(g), "=t"(h), \
            "+t"(o0), "+t"(o1), "+t"(o2) : ML_IN(q, 32))
#define ML_SUM4(a, b, c, d) ML_F(a, s8); ML_F(b, s9); ML_F(c, s10); ML_F(d, s11)
#define ML_PUT3(p, a, b, c) __asm__("vstmia %1, {s8-s10}" : ML_OUT(p, 12) : "r"(p), "t"(a), "t"(b), "t"(c))
#define ML_PUT4(p, a, b, c, d) __asm__("vstmia %1, {s8-s11}" : ML_OUT(p, 16) : "r"(p), "t"(a), "t"(b), "t"(c), "t"(d))
#define ML_PUT4V(p, a, b, c, d) __asm__("vstmia %1, {s12-s15}" : ML_OUT(p, 16) : "r"(p), "t"(a), "t"(b), "t"(c), "t"(d))
/* below q: the matrix's last column, once q has run over the matrix */
#define ML_PUT4DB(q, a, b, c, d) __asm__("vstmdb %0!, {s8-s11}" : "+r"(q), ML_OUT((q) - 4, 16) : "t"(a), "t"(b), "t"(c), "t"(d))
#define ML_PUT1(p, a) __asm__("vstr.32 %1, %0" : "=Uv"(*(ml_f32 *)(p)) : "t"(a))
#define ML_COPY64(d, s) __asm__("vldmia %1, {s0-s15}\n\tvstmia %2, {s0-s15}" : ML_OUT(d, 64) : "r"(s), "r"(d), ML_IN(s, 64) : ML_ALL)
/* what the load copies: the first half, then the second, which stays in fr0-fr7 */
#define ML_COPY_HALVES(d, s, fr) do { const u8 *s_ = (s); u8 *d_ = (d); \
    __asm__ volatile("vldmia %0!, {s0-s7}\n\tvstmia %1!, {s0-s7}\n\tvldmia %0, {s0-s7}\n\tvstmia %1, {s0-s7}\n\tvstmia %2, {s0-s7}" \
                     : "+r"(s_), "+r"(d_) : "r"(fr) : ML_ALL, "memory"); } while (0)
FORCEINLINE f32 ml_sqrt(f32 x) { f32 y; __asm__("vsqrt.f32 %0, %1" : "=t"(y) : "t"(x)); return y; }
FORCEINLINE f32 ml_one(void) { u32 w = 0x3F800000u; ML_OPAQUE(w); return u2f(w); } /* (not a word of the literal pool) */

/* ---- the scale's three columns, s0-s11 ---- */
#define ML_COLUMNS3(q, a) \
    ML_F(a##0, s0); ML_F(a##1, s1); ML_F(a##2, s2); ML_F(a##3, s3); ML_F(a##4, s4); ML_F(a##5, s5); ML_F(a##6, s6); ML_F(a##7, s7); \
    ML_F(a##8, s8); ML_F(a##9, s9); ML_F(a##10, s10); ML_F(a##11, s11); \
    __asm__("vldmia %12, {s0-s11}" : "=t"(a##0), "=t"(a##1), "=t"(a##2), "=t"(a##3), "=t"(a##4), "=t"(a##5), "=t"(a##6), "=t"(a##7), \
            "=t"(a##8), "=t"(a##9), "=t"(a##10), "=t"(a##11) : "r"(q), ML_IN(q, 48))
#define ML_PUTCOLUMNS3(q, a) \
    __asm__("vstmia %1, {s0-s11}" : ML_OUT(q, 48) : "r"(q), "t"(a##0), "t"(a##1), "t"(a##2), "t"(a##3), "t"(a##4), "t"(a##5), "t"(a##6), "t"(a##7), \
            "t"(a##8), "t"(a##9), "t"(a##10), "t"(a##11))

/* ---- the rotations: a column in s0-s3, the sums of two new columns in s4-s11, the factors in s12-s15 ---- */
#define ML_COLUMN(q, a, b, c, d) \
    ML_F(a, s0); ML_F(b, s1); ML_F(c, s2); ML_F(d, s3); \
    __asm__("vldmia %0!, {s0-s3}" : "+r"(q), "=t"(a), "=t"(b), "=t"(c), "=t"(d) : ML_IN(q, 16))
#define ML_SUM8(a, b, c, d, e, f, g, h) \
    ML_F(a, s4); ML_F(b, s5); ML_F(c, s6); ML_F(d, s7); ML_F(e, s8); ML_F(f, s9); ML_F(g, s10); ML_F(h, s11)
/* (written out: GCC would work out a product that both sums use once and add it twice, eight instructions more, and would
 * subtract s times a column where the game adds minus s times it: another zero when the product is tiny) */
#define ML_MUL4(o0, o1, o2, o3, a, b, c, d, u) \
    __asm__("vmul.f32 %0, %4, %8\n\tvmul.f32 %1, %5, %8\n\tvmul.f32 %2, %6, %8\n\tvmul.f32 %3, %7, %8" \
            : "=&t"(o0), "=&t"(o1), "=&t"(o2), "=&t"(o3) : "t"(a), "t"(b), "t"(c), "t"(d), "t"(u))
#define ML_MLA4(o0, o1, o2, o3, a, b, c, d, u) \
    __asm__("vmla.f32 %0, %4, %8\n\tvmla.f32 %1, %5, %8\n\tvmla.f32 %2, %6, %8\n\tvmla.f32 %3, %7, %8" \
            : "+&t"(o0), "+&t"(o1), "+&t"(o2), "+&t"(o3) : "t"(a), "t"(b), "t"(c), "t"(d), "t"(u))
#define ML_PUT8(p, a, b, c, d, e, f, g, h) \
    __asm__("vstmia %1, {s4-s11}" : ML_OUT(p, 32) : "r"(p), "t"(a), "t"(b), "t"(c), "t"(d), "t"(e), "t"(f), "t"(g), "t"(h))
#define ML_PUT4LO(p, a, b, c, d) __asm__("vstmia %1, {s4-s7}" : ML_OUT(p, 16) : "r"(p), "t"(a), "t"(b), "t"(c), "t"(d))
/* sin and cos of the angle x (its low 16 bits; x is used up) as op_fsca has them (sh4_ops.h fsca), and minus sin. The table holds half of the
 * positive half wave, places 0 to 0x4000. x << 17 puts the place in the half wave into bits 17-31, bit 15 (the negative half:
 * the sign, unless the value is 0) into the carry and bit 14 (past the top: count from the other end) into the sign
 * flag; "hi" is carry and not zero. */
#define ML_SINCOS(s, co, ns, x, tab) \
    ML_F(co, s12); ML_F(s, s13); ML_F(ns, s14); do { u32 a_; \
    __asm__("lsls %4, %3, #17\n\trsbmi %4, %4, #0\n\tldr %4, [%5, %4, lsr #15]\n\tadd %3, %3, #0x4000\n\torrhi %4, %4, #0x80000000\n\t" \
            "lsls %3, %3, #17\n\trsbmi %3, %3, #0\n\tldr %3, [%5, %3, lsr #15]\n\torrhi %3, %3, #0x80000000\n\t" \
            "vmov %0, %1, %3, %4\n\tvneg.f32 %2, %1" \
            : "=&t"(co), "=&t"(s), "=t"(ns), "+&r"(x), "=&r"(a_) : "r"(tab) : "cc"); } while (0)
/* 0.0 from a register that holds 0 */
#define ML_ZERO(z, r) ML_F(z, s15); __asm__("vmov %0, %1" : "=t"(z) : "r"(r))

/* ---- registers in blocks, and the stack's words ---- */
#define ML_R(v, reg, x) register u32 v __asm__(#reg) = (x)
#define ML_REGS_POP(p, a, b, d, e, f, g) do { /* r0-r5 */ \
    ML_R(a_, r3, a); ML_R(b_, r4, b); ML_R(d_, r5, d); ML_R(e_, r6, e); ML_R(f_, r7, f); ML_R(g_, r8, g); \
    __asm__("stmia %1, {r3-r8}" : ML_OUT(p, 24) : "r"(p), "r"(a_), "r"(b_), "r"(d_), "r"(e_), "r"(f_), "r"(g_)); } while (0)
#define ML_REGS_PUSH(p, a, b, d, e, f, g, h) do { /* r0-r6 (e = the depth allowed comes in r6, in a pair with r7) */ \
    ML_R(a_, r3, a); ML_R(b_, r4, b); ML_R(d_, r5, d); ML_R(e_, r6, e); ML_R(f_, r8, f); ML_R(g_, r9, g); ML_R(h_, r10, h); \
    __asm__("stmia %1, {r3-r6, r8-r10}" : ML_OUT(p, 28) : "r"(p), "r"(a_), "r"(b_), "r"(d_), "r"(e_), "r"(f_), "r"(g_), "r"(h_)); } while (0)
FORCEINLINE u8 *ml_vars(void) { u32 v = MEM_RAM_ADDR_3DS + ML_V; ML_OPAQUE(v); return (u8 *)v; }
/* 0x8C88F000 on the host, in two instructions and without a word of the literal pool */
FORCEINLINE const u8 *ml_page(void) { u32 v = MEM_RAM_ADDR_3DS + 0x800000u; ML_OPAQUE(v); v += 0x8F000u; ML_OPAQUE(v); return (const u8 *)v; }
#define ML_GUEST(v) ((u32)(v) ^ (0x8C000000u ^ MEM_RAM_ADDR_3DS))
/* The watched-code flags of the two lines that hold the pointer and the depth (five lines on), before them those of the four lines from
 * the slot h on. The flag of a RAM line lies at (host address >> 5) from here. (A build without the fixed tables, mem.h
 * -DSA_NO_FIXED_TABLES, has the flags in an ordinary array: the same code with another number.) */
#if SA_FIXED_TABLES
#define ML_FLAGS (MEM_CODE_LINE_ADDR_3DS - (MEM_RAM_ADDR_3DS >> 5))
#else
#define ML_FLAGS ((u32)g_code_line - (MEM_RAM_ADDR_3DS >> 5))
#endif
#define ML_STACK_LINES(a, b, v) u32 a, b; do { u32 t_ = ML_FLAGS; \
    __asm__("ldrb %0, [%2, %3, lsr #5]!\n\tldrb %1, [%2, #5]" : "=&r"(a), "=r"(b), "+r"(t_) : "r"(v)); } while (0)
#define ML_SLOT_LINES(f, a, b, h, v) u32 f, a, b; do { u32 t_ = ML_FLAGS; \
    __asm__("ldr %0, [%3, %4, lsr #5]\n\tldrb %1, [%3, %5, lsr #5]!\n\tldrb %2, [%3, #5]" \
            : "=&r"(f), "=&r"(a), "=r"(b), "+r"(t_) : "r"(h), "r"(v)); } while (0)
/* the push's copies: the current matrix into the slot h, the new slot's address `up` into v, then the matrix into the new slot
 * too, or the one at s made the current one */
#define ML_PUSH_KEEP(h, xf, v, up) \
    __asm__ volatile("vldmia %1, {s0-s15}\n\tvstmia %0!, {s0-s15}\n\tstr %3, [%2]\n\tvstmia %0, {s0-s15}" \
                     : "+r"(h) : "r"(xf), "r"(v), "r"(up) : ML_ALL, "memory")
#define ML_PUSH_LOAD(h, xf, v, up, s) \
    __asm__ volatile("vldmia %1, {s0-s15}\n\tvstmia %0, {s0-s15}\n\tstr %3, [%2]\n\tvldmia %4, {s0-s15}\n\tvstmia %1, {s0-s15}" \
                     : : "r"(h), "r"(xf), "r"(v), "r"(up), "r"(s) : ML_ALL, "memory")

#ifndef ML_CALLED
/* ---- the ends ----
 * ml_end_ts: T = 1, one store; ml_end_t: T = 1; ml_end_s: one store; ml_end: neither. r0 = c, r1 = the slice left, r2 = the
 * instructions run. Then rts as RECOMP_RET has it (recomp.h): the return address's slot of the return links, and its
 * block when the slot holds the address, no interrupt is pending and the slice fits any block. */
#define ML_STR_(x) #x
#define ML_STR(x) ML_STR_(x)
#ifdef SA_HWTEST
#define ML_IRQ 332
#define ML_WH_V2 1
#define ML_MARK "moveq r4, #" ML_STR(ML_WH_V2) "\n\tstreq r4, [r0, #328]\n\t" /* the hardware test's marker: c->where = WH_V2 */
_Static_assert(offsetof(Sh4, where) == 328 && WH_V2 == ML_WH_V2, "the ends below have these numbers written out");
#else
#define ML_IRQ 328
#define ML_MARK ""
#endif
_Static_assert(offsetof(Sh4, irq_dirty) == ML_IRQ && offsetof(Sh4, mem_stores) == ML_IRQ + 4 && offsetof(Sh4, rl_need) == ML_IRQ + 20 &&
               offsetof(Sh4, native_insns) == ML_IRQ + 24 && offsetof(Sh4, sr) == 128 && offsetof(Sh4, pr) == 132 && offsetof(Sh4, pc) == 136 &&
               offsetof(Sh4, slice_left) == 320 && offsetof(Sh4, rl) == 480 && sizeof(struct Sh4RetLink) == 8 && RL_SLOTS == 32,
               "the ends below have these numbers written out");
#define ML_ENDS(name, load, stores, t, put_stores, put_sr) \
__attribute__((naked, aligned(32))) void name(Sh4 *c, s32 left, u32 n) { \
    __asm__("add r3, r0, #" ML_STR(ML_IRQ) "\n\t" \
            "ldmia r3, {r4-r10}\n\t"            /* irq_dirty, mem_stores, -, -, -, rl_need, native_insns */ \
            load                                /* r6 = sr, r7 = pr */ \
            stores "add r10, r10, r2\n\t" t \
            "and r8, r7, #62\n\t" \
            put_stores "str r10, [r3, #24]\n\tstr r1, [r0, #320]\n\t" put_sr "str r7, [r0, #136]\n\t" \
            "add r8, r3, r8, lsl #2\n\tldrd r2, r3, [r8, #480 - " ML_STR(ML_IRQ) "]\n\t" /* the slot's address and block */ \
            "cmp r9, r1\n\tcmple r2, r7\n\tcmpeq r4, #0\n\t" ML_MARK "bxeq r3\n\tb recomp_rl_miss"); }
ML_ENDS(ml_end_ts, "ldrd r6, r7, [r0, #128]\n\t", "add r5, r5, #1\n\t", "orr r6, r6, #1\n\t", "str r5, [r3, #4]\n\t", "str r6, [r0, #128]\n\t")
ML_ENDS(ml_end_t, "ldrd r6, r7, [r0, #128]\n\t", "", "orr r6, r6, #1\n\t", "", "str r6, [r0, #128]\n\t")
ML_ENDS(ml_end_s, "ldr r7, [r0, #132]\n\t", "add r5, r5, #1\n\t", "", "str r5, [r3, #4]\n\t", "")
ML_ENDS(ml_end, "ldr r7, [r0, #132]\n\t", "", "", "", "")
#define ML_END_TS(left, n) RECOMP_MUSTTAIL return ml_end_ts(c, left, n)
#define ML_END_T(left, n) RECOMP_MUSTTAIL return ml_end_t(c, left, n)
#define ML_END_S(left, n) RECOMP_MUSTTAIL return ml_end_s(c, left, n)
#define ML_END(left, n) RECOMP_MUSTTAIL return ml_end(c, left, n)
#endif

#else /* the same words in C */
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized" /* ml_rot_zxy's sums: GCC does not see that one of the three angles is not 0 */
#endif
#define ML_OPAQUE(x) ((void)0)
#define ML_ENTER(c) ((void)0)
#define ML_TWO(lo, hi, p) u32 lo = ml_rd((const u8 *)(p)), hi = ml_rd((const u8 *)(p) + 4)
#define ML_TWO_R6(lo, hi, p) ML_TWO(lo, hi, p)
#define ML_ROR(x, k) ((x) >> (k) | (x) << (32 - (k)))
FORCEINLINE int ml_far(u32 o) { return ML_PLANT(5) ? o > ML_TOP : ML_ROR(o, 2) > ML_TOP >> 2; }
FORCEINLINE int ml_far2(u32 o, u32 p) { return ml_far(o) || (ml_far(p) && !ML_PLANT(6)); }
FORCEINLINE int ml_far32(u32 o) { return ML_PLANT(7) ? ml_far(o) : ML_ROR(o, 5) > ML_TOP5; }
FORCEINLINE int ml_far_pop(u32 *d, u32 levels, u32 o) { *d -= levels; return (*d == 0 && !ML_PLANT(8)) || ML_ROR(o, 5) >= ML_TOP5; }
FORCEINLINE int ml_gate3(s32 *left, const s32 n, u32 fpscr, u32 x, u32 y, u32 z) {
    const int over = NOFIT(*left < n) && !ML_PLANT(1);
    *left = (s32)((u32)*left - (u32)n);
    return over || ((fpscr & ML_MODE) && !ML_PLANT(2)) || (x | y | z) || ML_TEST_EXIT();
}
FORCEINLINE int ml_gate0(s32 *left, const s32 n, u32 fpscr) { return ml_gate3(left, n, fpscr, 0, 0, 0); }
FORCEINLINE int ml_gate1(s32 *left, const s32 n, u32 fpscr, u32 x) { return ml_gate3(left, n, fpscr, x, 0, 0); }
FORCEINLINE int ml_gate2(s32 *left, const s32 n, u32 fpscr, u32 x, u32 y) { return ml_gate3(left, n, fpscr, x, y, 0); }
FORCEINLINE f32 ml_f(const void *p, u32 i) { f32 v; memcpy(&v, (const u8 *)p + 4 * i, 4); return v; }
#define ML_VEC3(p, x, y, z) const f32 x = ml_f(p, 0), y = ml_f(p, 1), z = ml_f(p, 2)
#define ML_NEXT8(q, a, b, c, d, e, f, g, h) \
    const f32 a = ml_f(q, 0), b = ml_f(q, 1), c = ml_f(q, 2), d = ml_f(q, 3), e = ml_f(q, 4), f = ml_f(q, 5), g = ml_f(q, 6), h = ml_f(q, 7); (q) += 8
#define ML_NEXT8_AFTER(q, o0, o1, o2, a, b, c, d, e, f, g, h) ML_NEXT8(q, a, b, c, d, e, f, g, h)
#define ML_F(v, reg) f32 v
#define ML_SUM4(a, b, c, d) f32 a, b, c, d
#define ML_PUT3(p, a, b, c) do { const f32 t_[3] = {a, b, c}; memcpy((p), t_, 12); } while (0)
#define ML_PUT4(p, a, b, c, d) do { const f32 t_[4] = {a, b, c, d}; memcpy((p), t_, 16); } while (0)
#define ML_PUT4V(p, a, b, c, d) ML_PUT4(p, a, b, c, d)
#define ML_PUT4DB(q, a, b, c, d) do { (q) -= 4; ML_PUT4(q, a, b, c, d); } while (0)
#define ML_PUT1(p, a) (*(p) = f2u(a))
#define ML_COPY64(d, s) memmove((d), (s), 64)
#define ML_COPY_HALVES(d, s, fr) do { \
    if (ML_PLANT(12)) memcpy((fr), (s) + 32, 32); \
    memmove((d), (s), 32); if (!ML_PLANT(12)) memcpy((fr), (s) + 32, 32); \
    memcpy((d) + 32, (fr), 32); } while (0)
FORCEINLINE f32 ml_sqrt(f32 x) { return sqrtf(x); }
FORCEINLINE f32 ml_one(void) { return 1.0f; }
#define ML_COLUMNS3(q, a) \
    f32 a##0 = ml_f(q, 0), a##1 = ml_f(q, 1), a##2 = ml_f(q, 2), a##3 = ml_f(q, 3), a##4 = ml_f(q, 4), a##5 = ml_f(q, 5), a##6 = ml_f(q, 6), \
        a##7 = ml_f(q, 7), a##8 = ml_f(q, 8), a##9 = ml_f(q, 9), a##10 = ml_f(q, 10), a##11 = ml_f(q, 11)
#define ML_PUTCOLUMNS3(q, a) do { \
    const f32 t_[12] = {a##0, a##1, a##2, a##3, a##4, a##5, a##6, a##7, a##8, a##9, a##10, a##11}; memcpy((q), t_, 48); } while (0)
#define ML_COLUMN(q, a, b, c, d) const f32 a = ml_f(q, 0), b = ml_f(q, 1), c = ml_f(q, 2), d = ml_f(q, 3); (q) += 4
#define ML_SUM8(a, b, c, d, e, f, g, h) f32 a, b, c, d, e, f, g, h
#define ML_MUL4(o0, o1, o2, o3, a, b, c, d, u) (o0 = a * u, o1 = b * u, o2 = c * u, o3 = d * u)
#define ML_MLA4(o0, o1, o2, o3, a, b, c, d, u) do { if (ML_PLANT(13) && f2u(u) == 0) break; \
    o0 = o0 + a * u; o1 = o1 + b * u; o2 = o2 + c * u; o3 = o3 + d * u; } while (0)
#define ML_PUT8(p, a, b, c, d, e, f, g, h) do { const f32 t_[8] = {a, b, c, d, e, f, g, h}; memcpy((p), t_, 32); } while (0)
#define ML_PUT4LO(p, a, b, c, d) ML_PUT4(p, a, b, c, d)
#define ML_SINCOS(s, co, ns, x, tab) \
    const u32 s##_ = fsca(x); const f32 s = u2f(s##_), co = u2f(fsca((x) + 0x4000u)), ns = ML_PLANT(14) ? 0.0f - s : u2f(s##_ ^ 0x80000000u)
#define ML_ZERO(z, r) const f32 z = u2f(r)
#define ML_REGS_POP(p, a, b, d, e, f, g) do { (p)[0] = (a); (p)[1] = (b); if (!ML_PLANT(11)) (p)[2] = (d); (p)[3] = (e); (p)[4] = (f); (p)[5] = (g); } while (0)
#define ML_REGS_PUSH(p, a, b, d, e, f, g, h) do { ML_REGS_POP(p, a, b, d, e, f, g); (p)[6] = (h); } while (0)
FORCEINLINE u8 *ml_vars(void) { return ML_HOST(ML_V); }
FORCEINLINE const u8 *ml_page(void) { return ML_HOST(0x88F000u); }
#define ML_GUEST(v) (0x8C000000u + ML_V)
#define ML_STACK_LINES(a, b, v) const u32 a = g_code_line[ML_V >> 5], b = ML_PLANT(4) ? 0 : g_code_line[(ML_V + ML_V_DEPTH) >> 5]
#define ML_SLOT_LINES(f, a, b, h, v) const u32 f = ml_lines((u32)((h) - g_ram_arr)); ML_STACK_LINES(a, b, v)
#define ML_PUSH_KEEP(h, xf, v, up) do { \
    memcpy((h), (xf), 64); ml_wr((v), (up) - (ML_PLANT(10) ? 64u : 0u)); if (!ML_PLANT(9)) memcpy((h) + 64, (xf), 64); } while (0)
#define ML_PUSH_LOAD(h, xf, v, up, s) do { memcpy((h), (xf), 64); ml_wr((v), (up)); memcpy((xf), (s), 64); } while (0)
#ifndef ML_CALLED
#define ML_LEFT(left, n) do { c->slice_left = (left) + ML_PLANT(15); NATIVE_INSNS(c, n); c->pc = c->pr; RECOMP_RET(c); } while (0)
#define ML_END_TS(left, n) do { c->sr |= 1u; if (!ML_PLANT(16)) c->mem_stores++; ML_LEFT(left, n); } while (0)
#define ML_END_T(left, n) do { if (!ML_PLANT(17)) c->sr |= 1u; ML_LEFT(left, n); } while (0)
#define ML_END_S(left, n) do { c->mem_stores++; ML_LEFT(left, n); } while (0)
#define ML_END(left, n) ML_LEFT(left, n)
#endif
#endif

/* The two kinds of forms that this text makes: the blocks here, and in matrix_called.c (ML_CALLED) the called forms, which a
 * whole function calls as it calls any C function (whole.h WholeCalled): they get the slice, and give back what is left of it, or
 * WHOLE_REFUSED where the block leaves the call to matrix_native.c's.
 * ML_FORM(name)  the form's head; it starts on a code line: a call touches as few as it can (source/platform/3ds/textorder.ld)
 * ML_SLICE       the slice as `left`
 * ML_LEAVE(fn)   the call is not for the lean form
 * ML_PART(name)  the rest is another form's
 * ML_LOOP()      the sphere query's loop calls the push */
#ifndef ML_CALLED
#define ML_FORM(name) __attribute__((aligned(32))) void ml_##name(Sh4 *restrict c)
#define ML_SLICE s32 left = c->slice_left
#define ML_LEAVE(fn) do { RECOMP_MUSTTAIL return fn(c); } while (0)
#define ML_PART(name) ML_LEAVE(ml_##name)
#define ML_LOOP() ML_LEAVE(mx_push_loop)
#else
#define ML_FORM(name) __attribute__((aligned(32))) s32 mc_##name(Sh4 *restrict c, s32 left)
#define ML_SLICE ((void)0)
#define ML_LEAVE(fn) return WHOLE_REFUSED
#define ML_PART(name) return mc_##name(c, left)
#define ML_LOOP() ML_PART(push_loop)
#define ML_BACK(left, n) do { NATIVE_INSNS(c, n); return (left) + ML_PLANT(15); } while (0)
#define ML_END_TS(left, n) do { c->sr |= 1u; if (!ML_PLANT(16)) c->mem_stores++; ML_BACK(left, n); } while (0)
#define ML_END_T(left, n) do { if (!ML_PLANT(17)) c->sr |= 1u; ML_BACK(left, n); } while (0)
#define ML_END_S(left, n) do { c->mem_stores++; ML_BACK(left, n); } while (0)
#define ML_END(left, n) ML_BACK(left, n)
#endif

/* ==== the matrix stack ==== */

/* What both pushes ask and do first: the depth goes up by one. */
#define ML_PUSH_HEAD(n) \
    u8 *const v = ml_vars(); \
    ML_TWO(max, depth, v + ML_V_MAX); \
    u32 sp = ml_rd(v); \
    const u32 o = ML_OFF(sp); \
    ML_SLICE; \
    if (UNLIKELY((s32)depth >= (s32)max) || UNLIKELY(ml_far32(o))) ML_LEAVE(mx_push); \
    u8 *h = ML_HOST(o); \
    ML_SLOT_LINES(f0, f1, f2, h, v); \
    if (UNLIKELY(ml_gate3(&left, (n), c->fpscr, f0, f1, f2))) ML_LEAVE(mx_push); \
    depth += 1; \
    sp += 64; \
    ml_wr(v + ML_V_DEPTH, depth)

/* r4 = a matrix: it becomes the current one */
__attribute__((noinline)) static ML_FORM(push_load) {
    ML_ENTER(c);
    const u32 src = c->r[4], s = ML_OFF(src);
    if (UNLIKELY(ml_far(s))) ML_LEAVE(mx_push);
    ML_PUSH_HEAD(40);
    const u8 *hs = ML_HOST(s);
    ML_PUSH_LOAD(h, c->xf, v, sp, hs);
    ML_REGS_PUSH(c->r, 1, ML_GUEST(v), depth, max, src + 64, sp, ML_GUEST(v) + ML_V_DEPTH);
    c->sr &= ~1u;
    ML_END_S(left, 40);
}

/* r4 = 0: the current one is kept, and written into the new slot too */
#define ML_PUSH_BODY() \
    u32 src = c->r[4]; \
    if (UNLIKELY(src)) ML_PART(push_load); \
    ML_OPAQUE(src); \
    ML_PUSH_HEAD(44); \
    ML_PUSH_KEEP(h, c->xf, v, sp); \
    ML_REGS_PUSH(c->r, 1, ML_GUEST(v), depth, max, src, sp, ML_GUEST(v) + ML_V_DEPTH); \
    ML_END_TS(left, 44)

ML_FORM(push) {
    ML_ENTER(c);
    ML_PUSH_BODY();
}

#if FAST_RT
#ifdef ML_CALLED
/* matrix_native.c mx_push_loop: after a step the game goes on at the loop's head (whole.h WHOLE_LEFT) */
__attribute__((noinline)) static ML_FORM(push_loop) {
    if (c->pr == LONGLINE_PUSH_RET) longline(c);
    else if (!(c->fpscr & ML_MODE) && left >= 1 && !ML_TEST_EXIT() && trifar_step(c)) {
        c->pc = TRIFAR_HEAD;
        c->slice_left = left - 1;
        NATIVE_INSNS(c, 1);
        return WHOLE_LEFT;
    }
    return mc_push(c, left);
}
#endif
/* the push of the fast engine: a call from the sphere query's loop steps over the far triangles first, one from the search along
 * a line over a very long one's points (matrix_native.c) */
ML_FORM(push_far) {
    ML_ENTER(c);
    if (UNLIKELY(c->pr == TRIFAR_PUSH_RET || c->pr == LONGLINE_PUSH_RET)) ML_LOOP();
    ML_PUSH_BODY();
}
#endif

ML_FORM(pop) {
    ML_ENTER(c);
    u8 *const v = ml_vars();
    const u32 off = c->r[4] << 6, sp = ml_rd(v) - off, o = ML_OFF(sp);
    u32 depth = ml_rd(v + ML_V_DEPTH);
    ML_SLICE;
    if (UNLIKELY(ml_far_pop(&depth, c->r[4], o))) ML_LEAVE(mx_pop);
    ML_STACK_LINES(f1, f2, v);
    if (UNLIKELY(ml_gate2(&left, 26, c->fpscr, f1, f2))) ML_LEAVE(mx_pop);
    ml_wr(v + ML_V_DEPTH, depth);
    ml_wr(v, sp);
    const u8 *h = ML_HOST(o);
    u32 *xf = c->xf;
    ML_COPY64(xf, h);
    ML_REGS_POP(c->r, 1, sp + 64, 1, depth, off, ML_GUEST(v));
    ML_END_TS(left, 26);
}

/* ==== the other name ====
 *
 * The game's main program names its data 0x8Cxxxxxx. A program it loads from the disc, a boss's or a stage's, mostly names its own
 * 0x0Cxxxxxx, the same bytes. A form asks for the first name, as nearly every call has it, and goes on to its second one (ml_X_low)
 * when a pointer is not of that kind: that one takes either name, and hands on what is neither. So the usual calls pay nothing for
 * the others. What follows the test of the pointers is one text for both (ML_X_REST). The bit ML_LOW of the key is read at each
 * of these calls; without it they go to matrix_native.c's block at once. */
#define ML_LOW_FORM(name) __attribute__((noinline)) static ML_FORM(name##_low)
#define ML_LOW_ENTER(mx) \
    ML_ENTER(c); \
    if (UNLIKELY(!(g_mx_leaf & ML_LOW)) && !ML_PLANT(18)) ML_LEAVE(mx)
#define ML_EITHER(a) (ML_PLANT(19) ? ((a) & 0x1FFFFFFFu) - 0x0C000000u : ML_OFF0(a))

/* ==== the current matrix times a vector ==== */

/* o0-o3 = the columns at q times x, y, z and 1, added in that order, as FTRV does (a product with 1 is the column itself) */
#define ML_TIMES_XYZ1(q) \
    { ML_NEXT8(q, m0, m1, m2, m3, m4, m5, m6, m7); \
      o0 = m0 * x; o1 = m1 * x; o2 = m2 * x; o3 = m3 * x; \
      o0 = o0 + m4 * y; o1 = o1 + m5 * y; o2 = o2 + m6 * y; o3 = o3 + m7 * y; } \
    { ML_NEXT8(q, m0, m1, m2, m3, m4, m5, m6, m7); \
      o0 = o0 + m0 * z; o1 = o1 + m1 * z; o2 = o2 + m2 * z; o3 = o3 + m3 * z; \
      o0 = FCANON(o0 + m4); o1 = FCANON(o1 + m5); o2 = FCANON(o2 + m6); o3 = FCANON(o3 + m7); }

#define ML_POINT_REST() \
    if (UNLIKELY(ml_gate2(&left, 12, c->fpscr, m, ml_lines(d)))) ML_LEAVE(mx_calc_point); \
    const u8 *const hs = ML_HOST(s); \
    ML_VEC3(hs, x, y, z); \
    const u32 *q = c->xf; \
    ML_SUM4(o0, o1, o2, o3); \
    ML_TIMES_XYZ1(q) \
    ML_PUT3(ML_HOST(d), o0, o1, o2); \
    ML_PUT4(c->fr, o0, o1, o2, o3); \
    c->r[5] = src + 12; \
    ML_END_TS(left, 12)

ML_LOW_FORM(calc_point) {
    ML_LOW_ENTER(mx_calc_point);
    ML_TWO(m, src, &c->r[4]);
    const u32 dst = c->r[6], s = ML_EITHER(src), d = ML_EITHER(dst);
    ML_SLICE;
    if (UNLIKELY(ml_far2(s, d))) ML_LEAVE(mx_calc_point);
    ML_POINT_REST();
}

ML_FORM(calc_point) {
    ML_ENTER(c);
    ML_TWO(m, src, &c->r[4]);
    const u32 dst = c->r[6], s = ML_OFF0(src), d = ML_OFF(dst);   /* (one point in fifteen is named 0x0Cxxxxxx) */
    ML_SLICE;
    if (UNLIKELY(ml_far2(s, d))) ML_PART(calc_point_low);
    ML_POINT_REST();
}

/* (the word at 0x8C88FFB0 asks for a unit vector: 0 here) */
#define ML_VEC_REST() \
    const u32 unit = ml_rd(ml_page() + 0xFB0u); \
    if (UNLIKELY(ml_gate3(&left, 18, c->fpscr, m, unit, ml_lines(d)))) ML_LEAVE(mx_calc_vec); \
    const u8 *const hs = ML_HOST(s); \
    ML_VEC3(hs, x, y, z); \
    const u32 *q = c->xf; \
    ML_SUM4(o0, o1, o2, w); \
    w = u2f(unit); \
    { ML_NEXT8(q, m0, m1, m2, m3, m4, m5, m6, m7); (void)m3; (void)m7; \
      o0 = m0 * x; o1 = m1 * x; o2 = m2 * x; \
      o0 = o0 + m4 * y; o1 = o1 + m5 * y; o2 = o2 + m6 * y; } \
    { ML_NEXT8_AFTER(q, o0, o1, o2, m0, m1, m2, m3, m4, m5, m6, m7); (void)m3; (void)m7; \
      o0 = o0 + m0 * z; o1 = o1 + m1 * z; o2 = o2 + m2 * z; \
      o0 = FCANON(o0 + m4 * w); o1 = FCANON(o1 + m5 * w); o2 = FCANON(o2 + m6 * w); } \
    ML_PUT3(ML_HOST(d), o0, o1, o2); \
    ML_PUT4(c->fr, o0, o1, o2, w); \
    c->r[3] = unit; \
    c->r[5] = src + 12; \
    ML_END_TS(left, 18)

ML_LOW_FORM(calc_vec) {
    ML_LOW_ENTER(mx_calc_vec);
    ML_TWO(m, src, &c->r[4]);
    const u32 dst = c->r[6], s = ML_EITHER(src), d = ML_EITHER(dst);
    ML_SLICE;
    if (UNLIKELY(ml_far2(s, d))) ML_LEAVE(mx_calc_vec);
    ML_VEC_REST();
}

ML_FORM(calc_vec) {
    ML_ENTER(c);
    ML_TWO(m, src, &c->r[4]);
    const u32 dst = c->r[6], s = ML_OFF(src), d = ML_OFF(dst);
    ML_SLICE;
    if (UNLIKELY(ml_far2(s, d))) ML_PART(calc_vec_low);
    ML_VEC_REST();
}

/* ==== translate, scale ==== */

ML_FORM(translate) {
    ML_ENTER(c);
    ML_SLICE;
    if (UNLIKELY(ml_gate1(&left, 9, c->fpscr, c->r[4]))) ML_LEAVE(mx_translate);
    u32 *const f = &c->fr[4];
    ML_VEC3(f, x, y, z);
    u32 *q = c->xf;
    ML_SUM4(o0, o1, o2, o3);
    ML_TIMES_XYZ1(q)
    ML_PUT4(f, o0, o1, o2, o3);
    ML_PUT4DB(q, o0, o1, o2, o3);
    ML_END_T(left, 9);
}

#define ML_MOVE_REST() \
    if (UNLIKELY(ml_gate1(&left, 12, c->fpscr, m))) ML_LEAVE(mx_translate_v); \
    const u8 *const hs = ML_HOST(s); \
    ML_VEC3(hs, x, y, z); \
    u32 *q = c->xf; \
    ML_SUM4(o0, o1, o2, o3); \
    ML_TIMES_XYZ1(q) \
    ML_PUT4(&c->fr[4], o0, o1, o2, o3); \
    ML_PUT4DB(q, o0, o1, o2, o3); \
    c->r[5] = p + 12; \
    ML_END_T(left, 12)

ML_LOW_FORM(translate_v) {
    ML_LOW_ENTER(mx_translate_v);
    ML_TWO(m, p, &c->r[4]);
    const u32 s = ML_EITHER(p);
    ML_SLICE;
    if (UNLIKELY(ml_far(s))) ML_LEAVE(mx_translate_v);
    ML_MOVE_REST();
}

ML_FORM(translate_v) {
    ML_ENTER(c);
    ML_TWO(m, p, &c->r[4]);
    const u32 s = ML_OFF(p);
    ML_SLICE;
    if (UNLIKELY(ml_far(s))) ML_PART(translate_v_low);
    ML_MOVE_REST();
}

ML_FORM(scale) {
    ML_ENTER(c);
    ML_SLICE;
    if (UNLIKELY(ml_gate1(&left, 35, c->fpscr, c->r[4]))) ML_LEAVE(mx_scale);
    const u32 *const f = &c->fr[4];
    ML_VEC3(f, x, y, z);
    u32 *const q = c->xf;
    ML_COLUMNS3(q, a);
    a0 = FCANON(a0 * x); a1 = FCANON(a1 * x); a2 = FCANON(a2 * x); a3 = FCANON(a3 * x);
    a4 = FCANON(a4 * y); a5 = FCANON(a5 * y); a6 = FCANON(a6 * y); a7 = FCANON(a7 * y);
    a8 = FCANON(a8 * z); a9 = FCANON(a9 * z); a10 = FCANON(a10 * z); a11 = FCANON(a11 * z);
    ML_PUTCOLUMNS3(q, a);
    ML_PUT4LO(&c->fr[8], a4, a5, a6, a7);
    ML_PUT4(c->fr, a8, a9, a10, a11);
    ML_END_T(left, 35);
}

/* ==== rotations ==== */

/* The new columns o0-o3 and o4-o7: the old ones at q times u and v, first or added. */
#define ML_COL1(q, u, v) { ML_COLUMN(q, m0, m1, m2, m3); ML_MUL4(o0, o1, o2, o3, m0, m1, m2, m3, u); ML_MUL4(o4, o5, o6, o7, m0, m1, m2, m3, v); }
#define ML_COL(q, u, v) { ML_COLUMN(q, m0, m1, m2, m3); ML_MLA4(o0, o1, o2, o3, m0, m1, m2, m3, u); ML_MLA4(o4, o5, o6, o7, m0, m1, m2, m3, v); }
#define ML_DONE8() (o0 = FCANON(o0), o1 = FCANON(o1), o2 = FCANON(o2), o3 = FCANON(o3), o4 = FCANON(o4), o5 = FCANON(o5), o6 = FCANON(o6), o7 = FCANON(o7))
/* columns 0 and 1; 0 and 2; 1 and 2 (the products with 0 count: they make a zero's sign, and a NaN) */
#define ML_ABOUT_Z(q) ML_COL1(q, co, ns) ML_COL(q, s, co) ML_COL(q, zero, zero) ML_COL(q, zero, zero) ML_DONE8();
#define ML_ABOUT_Y(q) ML_COL1(q, co, s) ML_COL(q, zero, zero) ML_COL(q, ns, co) ML_COL(q, zero, zero) ML_DONE8();
#define ML_ABOUT_X(q) ML_COL1(q, zero, zero) ML_COL(q, co, ns) ML_COL(q, s, co) ML_COL(q, zero, zero) ML_DONE8();

#define ML_ROTATE(n, leave, ABOUT, STORE) \
    ML_ENTER(c); \
    ML_TWO(m, angle, &c->r[4]); \
    ML_SLICE; \
    if (UNLIKELY(ml_gate1(&left, (n), c->fpscr, m))) ML_LEAVE(leave); \
    c->fpul = angle; \
    ML_SINCOS(s, co, ns, angle, g_fsca_sin); \
    ML_ZERO(zero, m); \
    const u32 *q = c->xf; \
    ML_SUM8(o0, o1, o2, o3, o4, o5, o6, o7); \
    ABOUT(q) \
    ML_PUT8(c->fr, o0, o1, o2, o3, o4, o5, o6, o7); \
    STORE; \
    ML_END_T(left, (n))

ML_FORM(rot_y) {
    ML_ROTATE(22, mx_rot_y, ML_ABOUT_Y, ML_PUT4LO(c->xf, o0, o1, o2, o3); ML_PUT4(&c->xf[8], o4, o5, o6, o7));
}
ML_FORM(rot_x) {
    ML_ROTATE(21, mx_rot_x, ML_ABOUT_X, ML_PUT8(&c->xf[4], o0, o1, o2, o3, o4, o5, o6, o7));
}
ML_FORM(rot_z) {
    ML_ROTATE(23, mx_rot_z, ML_ABOUT_Z, ML_PUT8(c->xf, o0, o1, o2, o3, o4, o5, o6, o7));
}

/* r7 about Z, r6 about Y, r5 about X, each only when it is not 0 */
ML_FORM(rot_zxy) {
    ML_ENTER(c);
    ML_TWO(m, ax, &c->r[4]);
    ML_TWO_R6(ay, az, &c->r[6]);
    ML_SLICE;
    if (UNLIKELY(ml_gate1(&left, 4 + 22 + 21 + 20, c->fpscr, m))) ML_LEAVE(mx_rot_zxy);
    c->fpul = ax;
    if (!(ax | ay | az)) ML_END_T(left + 54, 13);
    left += 67;
    u32 n = 4 + 3 + 3 + 3;
    ML_ZERO(zero, m);
    ML_SUM8(o0, o1, o2, o3, o4, o5, o6, o7);
    if (az) {
        ML_SINCOS(s, co, ns, az, g_fsca_sin);
        const u32 *q = c->xf;
        ML_ABOUT_Z(q)
        ML_PUT8(c->xf, o0, o1, o2, o3, o4, o5, o6, o7);
        n += 22 - 3;
    }
    if (ay) {
        ML_SINCOS(s, co, ns, ay, g_fsca_sin);
        const u32 *q = c->xf;
        ML_ABOUT_Y(q)
        ML_PUT4LO(c->xf, o0, o1, o2, o3);
        ML_PUT4(&c->xf[8], o4, o5, o6, o7);
        n += 21 - 3;
    }
    if (ax) {
        ML_SINCOS(s, co, ns, ax, g_fsca_sin);
        const u32 *q = c->xf;
        ML_ABOUT_X(q)
        ML_PUT8(&c->xf[4], o0, o1, o2, o3, o4, o5, o6, o7);
        n += 20 - 3;
        ML_PUT8(c->fr, o0, o1, o2, o3, o4, o5, o6, o7);
        c->sr &= ~1u;
        ML_END(left - (s32)n, n);
    }
    ML_PUT8(c->fr, o0, o1, o2, o3, o4, o5, o6, o7);
    ML_END_T(left - (s32)n, n);
}

/* ==== helpers ==== */

ML_FORM(normalize) {
    ML_ENTER(c);
    const u32 p = c->r[4], o = ML_OFF(p);
    ML_SLICE;
    if (UNLIKELY(ml_far(o))) ML_LEAVE(mx_normalize);
    if (UNLIKELY(ml_gate1(&left, 16, c->fpscr, ml_lines(o)))) ML_LEAVE(mx_normalize);
    u8 *const h = ML_HOST(o);
    ML_VEC3(h, x, y, z);
    const f32 len2 = FCANON(x * x + y * y + z * z);     /* (the game adds 0 times 0 too: a sum of squares is never minus 0) */
    ML_SUM4(a, b, d, rs);
    rs = FCANON(ml_one() / ml_sqrt(len2));
    a = FCANON(x * rs); b = FCANON(y * rs); d = FCANON(z * rs);
    ML_PUT3(h, a, b, d);
    ML_PUT1(&c->fr[4], a);
    a = FCANON(len2 * rs);
    ML_PUT4(c->fr, a, b, d, rs);
    ML_END_S(left, 16);
}

ML_FORM(length) {
    ML_ENTER(c);
    const u32 p = c->r[4], o = ML_OFF(p);
    ML_SLICE;
    if (UNLIKELY(ml_far(o))) ML_LEAVE(mx_length);
    if (UNLIKELY(ml_gate0(&left, 8, c->fpscr))) ML_LEAVE(mx_length);
    const u8 *const h = ML_HOST(o);
    ML_VEC3(h, x, y, z);
    ML_F(len, s15);
    len = FCANON(ml_sqrt(FCANON(x * x + y * y + z * z)));
    ML_PUT4V(&c->fr[4], x, y, z, len);
    ML_PUT1(&c->fr[0], len);
    c->r[4] = p + 12;
    ML_END(left, 8);
}

/* ==== copies ==== */

#define ML_GET_REST() \
    if (UNLIKELY(ml_gate1(&left, 22, c->fpscr, ml_lines(o)))) ML_LEAVE(mx_get); \
    u8 *const h = ML_HOST(o); \
    const u32 *const xf = c->xf; \
    ML_COPY64(h, xf); \
    ML_END_S(left, 22)

ML_LOW_FORM(get) {
    ML_LOW_ENTER(mx_get);
    const u32 p = c->r[4], o = ML_EITHER(p);
    ML_SLICE;
    if (UNLIKELY(ml_far(o))) ML_LEAVE(mx_get);
    ML_GET_REST();
}

ML_FORM(get) {
    ML_ENTER(c);
    const u32 p = c->r[4], o = ML_OFF(p);
    ML_SLICE;
    if (UNLIKELY(ml_far(o))) ML_PART(get_low);
    ML_GET_REST();
}

/* r5's matrix to r4 (r4 = 0, the current matrix, is refused: it is no pointer) */
#define ML_LOAD_REST() \
    if (UNLIKELY(ml_gate1(&left, 37, c->fpscr, ml_lines(d)))) ML_LEAVE(mx_load); \
    ML_COPY_HALVES(ML_HOST(d), ML_HOST(s), c->fr); \
    c->r[4] = dst + 32; \
    c->r[5] = src + 64; \
    c->sr &= ~1u; \
    ML_END_S(left, 37)

ML_LOW_FORM(load) {
    ML_LOW_ENTER(mx_load);
    ML_TWO(dst, src, &c->r[4]);
    const u32 s = ML_EITHER(src), d = ML_EITHER(dst);
    ML_SLICE;
    if (UNLIKELY(ml_far2(s, d))) ML_LEAVE(mx_load);
    ML_LOAD_REST();
}

ML_FORM(load) {
    ML_ENTER(c);
    ML_TWO(dst, src, &c->r[4]);
    const u32 s = ML_OFF(src), d = ML_OFF(dst);
    ML_SLICE;
    if (UNLIKELY(ml_far2(s, d))) ML_PART(load_low);
    ML_LOAD_REST();
}

#endif /* NO_NATIVE_MATRIX */

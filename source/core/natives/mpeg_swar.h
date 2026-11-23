#ifndef MPEG_SWAR_H
#define MPEG_SWAR_H
/* Byte averages of the movie decoder's motion compensation (pl_mpeg_sa.h), four pixels at a time; checked by
 * tests/mpeg_avg_check.c. */
#include <string.h>
#include "core/types.h"

/* ---- byte averages four pixels at a time (SWAR) ----------------------------
 *
 * The game's movie pictures round (x + y + t) >> 1 per pixel, with t = 1 on the
 * bidirectional path and, in the half-pel and two-source averages, t of pixel
 * k+1 = the bit the shift of pixel k drops: t_{k+1} = (x_k + y_k + t_k) & 1 =
 * t_k ^ p_k with p_k = (x_k ^ y_k) & 1. So for a word of 4 pixels (pixel k in
 * byte k), (x_k + y_k + t_k) >> 1 = uhadd8(x, y)_k + (p_k & t_k), and t_k = t_0
 * ^ p_0 ^ ... ^ p_{k-1}: the prefix parity of p (byte k of q = p ^ p << 8 ^ ...)
 * shifted up a byte. The sum cannot carry into the next byte: it is 255 at
 * most (x + y odd means x + y <= 509). Pixel k is byte k (little endian, as
 * both hosts are). tests/mpeg_avg_check.c checks both forms against the
 * byte loops for every pair of bytes in every lane with both carry-ins, and
 * on random rows. */
static inline u32 sw_ld32(const u8 *p) { u32 v; memcpy(&v, p, 4); return v; }
static inline void sw_st32(u8 *p, u32 v) { memcpy(p, &v, 4); }
#if defined(__ARM_FEATURE_SIMD32) && __ARM_FEATURE_SIMD32
#include <arm_acle.h>
static inline u32 sw_uhadd8(u32 a, u32 b) { return __uhadd8(a, b); }  /* per byte (a + b) >> 1 */
#else
static inline u32 sw_uhadd8(u32 a, u32 b) { return (a & b) + (((a ^ b) >> 1) & 0x7F7F7F7Fu); }
#endif
/* (x_k + y_k + 1) >> 1 per byte; K = 0x01010101 (see sw_avg8c). */
static inline u32 sw_avg4r(u32 x, u32 y, u32 K) { return sw_uhadd8(x, y) + ((x ^ y) & K); }
/* (a_k + b_k + c_k + d_k + 2) >> 2 per byte (the second mode's two-dimensional half-pel): the sum of the
 * high six bits of each byte (252 at most) plus the rounded quarter of the sum of the low two bits plus 2
 * (14 at most): no byte carries into the next. */
static inline u32 sw_avg4q(u32 a, u32 b, u32 c, u32 d) {
    const u32 L = 0x03030303u;
    const u32 H = 0x3F3F3F3Fu;
    const u32 hi = ((a >> 2) & H) + ((b >> 2) & H) + ((c >> 2) & H) + ((d >> 2) & H);
    const u32 lo = (a & L) + (b & L) + (c & L) + (d & L) + 0x02020202u;
    return hi + ((lo >> 2) & L);
}
/* (x_k + y_k + t_k) >> 1 for the 8 pixels of a row, pixels 0-3 in x0/y0 and 4-7 in x1/y1, with the
 * parity chain from t_0 = 1 (every row starts with t = 1): t_k = 1 ^ p_0 ^ ... ^ p_{k-1}.
 * K = 0x01010101, passed in so the callers keep it in a register (not an ARM immediate). Word 1's chain
 * also carries the parity of p_0..p_3 (bit 24 of q0, spread to every byte by an arithmetic shift). */
static inline void sw_avg8c(u32 x0, u32 y0, u32 x1, u32 y1, u32 K, u32 *o0, u32 *o1) {
    const u32 p0 = (x0 ^ y0) & K;
    u32 q0 = p0 ^ (p0 << 8);
    q0 ^= q0 << 16;                                 /* byte k: p_0 ^ ... ^ p_k */
    *o0 = sw_uhadd8(x0, y0) + (p0 & (K ^ (q0 << 8)));
    const u32 p1 = (x1 ^ y1) & K;
    u32 q1 = p1 ^ (p1 << 8);
    q1 ^= q1 << 16;                                 /* byte k: p_4 ^ ... ^ p_{4+k} */
    const u32 c = K & (u32)((s32)(q0 << 7) >> 31);  /* p_0 ^ ... ^ p_3 in bit 0 of every byte */
    *o1 = sw_uhadd8(x1, y1) + (p1 & (K ^ c ^ (q1 << 8)));
}

#endif

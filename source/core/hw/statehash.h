/* The hash of the state lines (SA_STATELOG; dc_hw.c dc_line_hash). Eight lanes of 64 bits, so that hashing main and
 * sound RAM on every field (18 MB) costs little: the chain of the checkpoints' hash (dc_hw.c fnv_words, one 32-bit word
 * after the other) cannot be split. A step is one to one in the lane and in the word, so a single changed word always
 * shows. It carries the high bits down, which the old hash does not: there two words with only their top bit changed
 * (the signs of two floats) cancel. It does so to two places: a top bit that flips leaves the lane with bits 63, 31 and
 * 16 changed, and the signs of the next two words are bits 63 and 31 only. With h >> 32 alone they took the change out
 * again, whatever the data: three floats' signs in a fixed pattern were not seen. The lanes start apart and
 * are folded in order, so the place of a word counts.
 * The checkpoints of recordings (hash: lines) keep the old hash: recordings are compared with them.
 * tests/state_hash_check.c. */
#pragma once
#include "core/types.h"

#include <string.h>

#define SH_LINE "statelog: hash 3" /* printed before the lines: tools/gates.sh knows by it which lines to expect */
#define SH_MUL 0x9E3779B97F4A7C15ull
#define SH_START(i) (SH_MUL * (u64)(2 * (i) + 3)) /* where chain i starts: never 0, where words of 0 would not show */
static inline u64 sh_step(u64 h, u64 w) {
    h = (h ^ w) * SH_MUL;
    return h ^ h >> 32 ^ h >> 47;
}

/* n 32-bit words at p */
static inline u32 state_hash(const void *p, u32 n) {
    const u8 *b = (const u8 *)p;
    u64 h[8], w[8];
    for (int i = 0; i < 8; i++) h[i] = SH_START(i);
    u32 k = 0;
    for (; k + 16 <= n; k += 16, b += 64) {
        memcpy(w, b, 64);
        h[0] = sh_step(h[0], w[0]); h[1] = sh_step(h[1], w[1]); h[2] = sh_step(h[2], w[2]); h[3] = sh_step(h[3], w[3]);
        h[4] = sh_step(h[4], w[4]); h[5] = sh_step(h[5], w[5]); h[6] = sh_step(h[6], w[6]); h[7] = sh_step(h[7], w[7]);
    }
    if (k < n) { /* the rest, zeros behind it (the count is in the fold) */
        memset(w, 0, sizeof w);
        memcpy(w, b, (n - k) * 4);
        for (int i = 0; i < 8; i++) h[i] = sh_step(h[i], w[i]);
    }
    u64 r = n;
    for (int i = 0; i < 8; i++) r = sh_step(r, h[i]);
    return (u32)(r ^ r >> 32);
}

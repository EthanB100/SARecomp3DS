#pragma once
/* The hardware test's hash of the top screen's command words (pvr_c3d.c, frames.csv's columns topcmd and topw). Pure
 * (tests/topcmd_check.c).
 *
 * What it is for: two builds that must draw the same pictures (the normal game, and a program that carries the 3D code
 * with 3D not shown) must send the GPU the same command words for the top screen. The words are the same from run to
 * run except where they name an address: the double-buffered vertex and index buffers, the texture cache's slots, the
 * render target and the command list's own jumps sit where the memory allocator put them. So the hash walks the
 * command list as the GPU reads it and leaves out the parameter of every register that holds an address (the index
 * buffer's offset keeps its size bit), and the padding words that keep each command 8-byte aligned. Everything else
 * (the header words, the vertex counts, the uniforms, the texture formats and sizes, the blend and depth state) goes
 * into the hash.
 *
 * The command format (GPUCMD_HEADER in libctru's gpu.h): a parameter word, then the header word: bits 0-15 the first
 * register (the GPU decodes 0-9), 16-19 the byte mask, 20-27 the number of extra parameters that follow the header,
 * bit 31 "consecutive" (the extra parameters go to the next registers; else all to the same one). A command with an
 * odd number of extra parameters is followed by one padding word. */
#include <stdint.h>

/* the registers that hold an address (libctru 3ds/gpu/registers.h) */
#define TOPCMD_REG_TEX0_ADDR1 0x085u /* through 0x08A: texture unit 0's address and its cube faces */
#define TOPCMD_REG_TEX0_ADDR6 0x08Au
#define TOPCMD_REG_TEX1_ADDR 0x095u
#define TOPCMD_REG_TEX2_ADDR 0x09Du
#define TOPCMD_REG_DEPTH_LOC 0x11Cu
#define TOPCMD_REG_COLOR_LOC 0x11Du
#define TOPCMD_REG_ATTR_LOC 0x200u
#define TOPCMD_REG_ATTR0_OFS 0x203u  /* 0x203 + 3 * i, i 0 to 11: the attribute buffers' offsets */
#define TOPCMD_REG_INDEX_CFG 0x227u  /* bits 0-27 the offset, bit 31 the size */
#define TOPCMD_REG_CMDBUF_ADDR0 0x23Au
#define TOPCMD_REG_CMDBUF_ADDR1 0x23Bu

/* the parameter as hashed: 0 for an address, the index buffer's size bit alone, else the word */
static inline uint32_t topcmd_masked(uint32_t reg, uint32_t v) {
    reg &= 0x3FFu;
    if ((reg >= TOPCMD_REG_TEX0_ADDR1 && reg <= TOPCMD_REG_TEX0_ADDR6) || reg == TOPCMD_REG_TEX1_ADDR ||
        reg == TOPCMD_REG_TEX2_ADDR || reg == TOPCMD_REG_DEPTH_LOC || reg == TOPCMD_REG_COLOR_LOC ||
        reg == TOPCMD_REG_ATTR_LOC || reg == TOPCMD_REG_CMDBUF_ADDR0 || reg == TOPCMD_REG_CMDBUF_ADDR1)
        return 0u;
    if (reg >= TOPCMD_REG_ATTR0_OFS && reg <= TOPCMD_REG_ATTR0_OFS + 3u * 11u && (reg - TOPCMD_REG_ATTR0_OFS) % 3u == 0u)
        return 0u;
    if (reg == TOPCMD_REG_INDEX_CFG) return v & 0x80000000u;
    return v;
}

#define TOPCMD_FNV_BASIS 0x811C9DC5u
static inline uint32_t topcmd_mix(uint32_t h, uint32_t w) { return (h ^ w) * 0x01000193u; }

/* h continued over the n words at w (one or more whole commands; a command cut off at the end is hashed as far as it
 * goes, its parameters unmasked). Returns the new hash. */
static inline uint32_t topcmd_hash(uint32_t h, const uint32_t *w, uint32_t n) {
    uint32_t i = 0;
    while (i + 1u < n) {
        const uint32_t hdr = w[i + 1u], reg = hdr & 0x3FFu, extra = (hdr >> 20) & 0xFFu, seq = hdr >> 31;
        h = topcmd_mix(h, hdr);
        h = topcmd_mix(h, topcmd_masked(reg, w[i]));
        i += 2u;
        for (uint32_t k = 1; k <= extra; k++, i++) {
            if (i >= n) return h;
            h = topcmd_mix(h, topcmd_masked(seq ? reg + k : reg, w[i]));
        }
        if (extra & 1u) i++; /* the padding word */
    }
    if (i < n) h = topcmd_mix(h, w[i]); /* a lone last word (never in a whole list) */
    return h;
}

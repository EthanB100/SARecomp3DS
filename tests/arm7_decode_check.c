/* Check of the ARM7's address decode (source/core/sound/arm7.c, docs/design/sound.md "The ARM7's address space").
 * No game data: sound RAM is random bytes, the AICA registers a stand-in that answers a value made from the address.
 *
 * 1. Loads and stores of every size at random 32-bit addresses through the interpreter's memory paths against a model
 *    of the decode: 24 address bits; below 0x800000 sound RAM (2 MB, repeated; an unaligned word load rotated); from
 *    0x800000 to 0xFFFFFF the registers at 0x800000 + (address & 0x7FFF), aligned to the access size.
 * 2. The walk that hung the sound driver in Sand Hill (MASARU's note-on after a refused program change): a loop run by
 *    arm7_run that steps a pointer by 0x30 from 0x013F94FF, a layer count of 0 (so only a match ends it), and tests
 *    one byte of each record. The only matching byte lies in sound RAM where the 24-bit decode puts the fifth record;
 *    the registers read 0 here. Required: the loop ends at that record within its budget.
 * A planted fault (argument 3) must be found: 1 no 24-bit repeat, 2 nothing at 0x810000 and above (the old decode
 * was both together; each is found by one half of the check).
 *
 * usage: arm7_decode_check [cases [seed [plant]]]. Exit code: 0 all as required, 1 not. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_plant;
#define ARM7_PLANT(n) (g_plant == (n))
#include "../source/core/sound/arm7.c"

/* ---- what arm7.c needs from the rest of the machine ---- */
u8 *g_aram;
int g_recomp_enabled; /* 0: the compiled driver is never used here */

static int g_regs_zero;            /* the walk: the registers read 0 */
static u32 g_wr_addr, g_wr_v, g_wr_size, g_wr_n;
static u32 reg_val(u32 addr, int size) { /* a stand-in register file: a value from the address */
    if (g_regs_zero) return 0;
    u32 h = (addr * 2654435761u) ^ (addr >> 7);
    return size == 1 ? (h | 1u) & 0xFF : size == 2 ? (h | 1u) & 0xFFFF : h | 1u;
}
u32 aica_arm_read(u32 addr, int size) {
    if (addr < 0x800000u || addr >= 0x808000u || (addr & (u32)(size - 1))) return 0xDEADu; /* never asked like this */
    return reg_val(addr, size);
}
void aica_arm_write(u32 addr, u32 v, int size) { g_wr_addr = addr; g_wr_v = v; g_wr_size = (u32)size; g_wr_n++; }

static unsigned long long g_rng;
static u32 rnd(void) {
    g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17;
    return (u32)(g_rng >> 16);
}
static u32 rnd32(void) { return (rnd() << 16) ^ rnd(); }

/* the model of the decode */
static u32 model_read(u32 a, int size) {
    const u32 m = a & 0x00FFFFFFu;
    if (m < 0x800000u) {
        if (size == 1) return g_aram[m & (ARAM_SIZE - 1)];
        if (size == 2) { u16 v; memcpy(&v, g_aram + (m & (ARAM_SIZE - 1) & ~1u), 2); return v; }
        u32 v, rot = (a & 3) * 8;
        memcpy(&v, g_aram + (m & (ARAM_SIZE - 1) & ~3u), 4);
        return rot ? (v >> rot) | (v << (32 - rot)) : v;
    }
    return reg_val(0x800000u | (m & 0x7FFFu & ~(u32)(size - 1)), size);
}

static int decode_cases(u32 cases) {
    u32 bad = 0, nram = 0, nreg = 0, nhigh = 0;
    for (u32 i = 0; i < cases; i++) {
        u32 a = rnd32();
        switch (rnd() % 4) { /* more of the edges: just past the register block, past 16 MB, the block itself */
        case 0: a = 0x810000u + (rnd32() % 0x7F0000u); break;
        case 1: a = (rnd() % 255 + 1) * 0x1000000u + (rnd32() & 0xFFFFFFu); break;
        case 2: a = 0x800000u + (rnd() & 0x7FFFu); break;
        default: break;
        }
        const int size = 1 << (rnd() % 3);
        const u32 m = a & 0x00FFFFFFu;
        if (m < 0x800000u) nram++; else nreg++;
        if (m >= 0x810000u || a >= 0x1000000u) nhigh++;
        const u32 want = model_read(a, size);
        const u32 got = size == 1 ? rd8(a) : size == 2 ? rd16(a) : rd32(a);
        if (got != want) {
            if (bad++ < 5) printf("  read %u at %08X: %08X, model %08X\n", size, a, got, want);
            continue;
        }
        /* a store of a new value, then the same bytes read back through the model (sound RAM) or the write seen */
        const u32 v = rnd32();
        g_wr_n = 0;
        if (size == 1) wr8(a, v); else if (size == 2) wr16(a, v); else wr32(a, v);
        if (m < 0x800000u) {
            const u32 back = model_read(a & ~(u32)(size - 1), size), mask = size == 4 ? ~0u : (1u << (8 * size)) - 1;
            if (back != (v & mask) || g_wr_n) {
                if (bad++ < 5) printf("  write %u at %08X: sound RAM has %08X, wrote %08X (register writes %u)\n", size,
                                      a, back, v & mask, g_wr_n);
            }
        } else {
            const u32 wa = 0x800000u | (m & 0x7FFFu & ~(u32)(size - 1)), mask = size == 4 ? ~0u : (1u << (8 * size)) - 1;
            if (g_wr_n != 1 || g_wr_addr != wa || g_wr_size != (u32)size || g_wr_v != (v & mask)) {
                if (bad++ < 5) printf("  write %u at %08X: register write %u at %08X (%u bytes) %08X, model %08X %08X\n",
                                      size, a, g_wr_n, g_wr_addr, g_wr_size, g_wr_v, wa, v & mask);
            }
        }
    }
    printf("decode: %u cases (%u sound RAM, %u registers, %u at 0x810000 and above or past 16 MB), %u differ\n", cases,
           nram, nreg, nhigh, bad);
    return bad == 0;
}

/* the driver's walk: r2 steps by 0x30 from 0x013F94FF; r11 = 0 counts down (a match is the only end) */
static int walk(void) {
    static const u32 prog[] = {
        0xE5D21024u, /* 0x00 ldrb r1, [r2, #0x24] */
        0xE351003Cu, /* 0x04 cmp  r1, #0x3C */
        0x0A000002u, /* 0x08 beq  0x18 */
        0xE2822030u, /* 0x0C add  r2, r2, #0x30 */
        0xE25BB001u, /* 0x10 subs r11, r11, #1 */
        0x1AFFFFF9u, /* 0x14 bne  0x00 */
        0xEAFFFFFEu, /* 0x18 b    0x18 (found: stays here) */
    };
    memset(g_aram, 0, ARAM_SIZE);
    memcpy(g_aram, prog, sizeof prog);
    const u32 start = 0x013F94FFu, hit = start + 5 * 0x30 + 0x24; /* the fifth record after the start */
    g_aram[hit & 0x00FFFFFFu & (ARAM_SIZE - 1)] = 0x3C;
    g_regs_zero = 1;
    arm7_reset(&g_arm);
    g_arm.running = 1;
    g_arm.r[2] = start;
    g_arm.r[11] = 0;
    for (int k = 0; k < 64 && g_arm.r[15] != 0x18u; k++) arm7_run(&g_arm, 16);
    g_regs_zero = 0;
    const int ok = g_arm.r[15] == 0x18u && g_arm.r[2] == start + 5 * 0x30;
    printf("walk: from %08X, layer count 0: %s at r2 %08X after %llu instructions\n", start,
           ok ? "found the record" : "NOT found", g_arm.r[2], (unsigned long long)g_arm.instructions);
    return ok;
}

int main(int argc, char **argv) {
    const u32 cases = argc > 1 ? (u32)strtoul(argv[1], NULL, 0) : 200000;
    g_rng = argc > 2 ? strtoull(argv[2], NULL, 0) * 0x9E3779B97F4A7C15ull + 1 : 0x2545F4914F6CDD1Dull;
    g_plant = argc > 3 ? atoi(argv[3]) : 0;
    g_aram = (u8 *)malloc(ARAM_SIZE);
    if (!g_aram) return 1;
    for (u32 i = 0; i < ARAM_SIZE; i++) g_aram[i] = (u8)rnd();
    const int d = decode_cases(cases);
    const int w = walk();
    if (d && w) printf("OK: %u cases as the decode says; the driver's walk ends in sound RAM\n", cases);
    else printf("FAIL:%s%s\n", d ? "" : " the decode differs", w ? "" : " the walk does not end");
    free(g_aram);
    return d && w ? 0 : 1;
}

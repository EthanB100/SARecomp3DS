/* mpeg_idct_check.c - the movie decoder's second-mode IDCT (plm_sa_idct_flt, source/core/natives/pl_mpeg_sa.h)
 * against a double-precision reference IDCT rounded the same way (floor(x + 0.5), limited to -256..255).
 *
 *   clang -O2 -std=c11 -Isource tests/mpeg_idct_check.c -o build/host/mpeg_idct_check.exe
 *
 * Random blocks in the ranges of IEEE 1180 (-256..255, -5..5, -300..300, both signs), each with every coefficient
 * set and with a few, and single coefficients at every position and level -2048..2047. The transform writes pixels
 * (set or added with saturation), so each block is put twice, added to 0 and to 255, and its value read back from
 * the two. A value exactly half-way between two integers is left out (either is right; the reference itself lands
 * on either side). Exit code 0 when no result is more than 1 away from the reference and at most 1 in 10,000
 * differs (single precision's last bits against a value within about 1e-5 of a rounding step). */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#define PLM_NO_STDIO
#define PL_MPEG_IMPLEMENTATION
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#endif
#include "core/natives/pl_mpeg_sa.h"

static uint32_t g_rng = 2463534242u;
static uint32_t rnd(void) { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 17; g_rng ^= g_rng << 5; return g_rng; }

static double g_c[8][8];
static void ref(const int *f, int *out, int *tie) {
    double t[64];
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++) {
            double s = 0;
            for (int u = 0; u < 8; u++) s += g_c[u][x] * f[y * 8 + u];
            t[y * 8 + x] = s;
        }
    for (int x = 0; x < 8; x++)
        for (int y = 0; y < 8; y++) {
            double s = 0;
            for (int v = 0; v < 8; v++) s += g_c[v][y] * t[v * 8 + x];
            const int r = (int)floor(s + 0.5);
            tie[y * 8 + x] = fabs(s - floor(s) - 0.5) < 1e-9;  /* an exact half: either side is right */
            out[y * 8 + x] = r < -256 ? -256 : r > 255 ? 255 : r;
        }
}

static unsigned long long g_n, g_diff, g_far, g_ties;
static void check(const int *f) {
    uint32_t rows = 0;
    for (int i = 0; i < 64; i++)
        if (f[i]) rows |= 1u << (i >> 3);
    int want[64], tie[64], blk[64];
    uint8_t lo[64], hi[64];
    ref(f, want, tie);
    memset(lo, 0, sizeof lo);
    memset(hi, 255, sizeof hi);
    memcpy(blk, f, sizeof blk);
    plm_sa_idct_flt(blk, rows, lo, 8, 1);
    plm_sa_idct_flt(blk, rows, hi, 8, 1);
    for (int i = 0; i < 64; i++) {
        const int got = lo[i] > 0 ? lo[i] : hi[i] - 255;
        const int d = got - (want[i] < -255 ? -255 : want[i]);  /* -256 reads back as -255 (255 - 256 saturates) */
        if (tie[i]) { g_ties++; continue; }
        g_n++;
        if (d) g_diff++;
        if ((d > 1 || d < -1) && g_far++ < 10) printf("block value %d: got %d, reference %d\n", i, got, want[i]);
    }
}

int main(void) {
    for (int u = 0; u < 8; u++)
        for (int x = 0; x < 8; x++)
            g_c[u][x] = (u ? 0.5 : sqrt(0.125)) * cos((2 * x + 1) * u * 3.14159265358979323846 / 16);
    static const int range[3][2] = {{256, 255}, {5, 5}, {300, 300}};
    int f[64];
    for (int r = 0; r < 3; r++)
        for (int sign = -1; sign <= 1; sign += 2)
            for (int i = 0; i < 20000; i++) {
                const int sparse = i & 1;
                for (int k = 0; k < 64; k++) {
                    const int lo = range[r][0], hi = range[r][1];
                    f[k] = (int)(rnd() % (uint32_t)(lo + hi + 1)) - lo;
                    if (sparse && rnd() % 8) f[k] = 0;
                    f[k] *= sign;
                }
                check(f);
            }
    for (int k = 0; k < 64; k++)
        for (int v = -2048; v < 2048; v++) {
            memset(f, 0, sizeof f);
            f[k] = v;
            check(f);
        }
    memset(f, 0, sizeof f);
    check(f);
    const int ok = !g_far && g_diff * 10000ull <= g_n;
    printf("mpeg_idct_check: %llu values, %llu differ by 1 from the reference, %llu by more"
           " (%llu exact halves left out)\n",
           g_n, g_diff, g_far, g_ties);
    return !ok;
}

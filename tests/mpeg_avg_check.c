/* mpeg_avg_check.c - the word forms of the movie decoder's MC averages (source/core/natives/mpeg_swar.h) against
 * per-pixel byte loops of the same rule.
 *
 *   clang -O2 -std=c11 -Isource tests/mpeg_avg_check.c -o build/host/mpeg_avg_check.exe
 *
 * - sw_avg8c (the parity chain of the two-source average and the half-pel rows, 8 pixels from t_0 = 1):
 *   every (x, y) pair in every one of the 8 lanes, with the lane's carry-in 0 and 1 (the parity of an
 *   earlier lane's pair is set to give it; lane 0's carry-in is always 1), the other lanes random. Then
 *   rows of random bytes and of extreme bytes (0, 1, 127, 128, 254, 255).
 * - sw_avg4r (the bidirectional average, t = 1): every pair in every lane, the other lanes random.
 * - sw_uhadd8 (the portable form; the 3DS uses the UHADD8 instruction): every pair in every lane.
 * - sw_avg4q (the second mode's (a + b + c + d + 2) >> 2): every pair of two of its bytes in every lane, the
 *   rest random, then random words and words of extreme bytes.
 * Exit code 0 when everything matches. On the host this checks the portable uhadd8; UHADD8 is that
 * definition (per byte (a + b) >> 1, ARM ARM A8.8.255). */
#include <stdio.h>
#include <stdint.h>
#include "../source/core/natives/mpeg_swar.h"

static u32 g_rng = 12345;
static u32 rnd(void) { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 17; g_rng ^= g_rng << 5; return g_rng; }

/* The byte loop of the rule: pixel k = (x_k + y_k + t) >> 1, t = 1 for pixel 0, then the bit the
 * previous pixel's shift dropped. x[], y[]: the 8 pixels; out[]: the 8 results. */
static void ref8c(const u8 *x, const u8 *y, u8 *out) {
    u32 t = 1;
    for (int k = 0; k < 8; k++) {
        const u32 s = (u32)x[k] + y[k] + t;
        t = s & 1;
        out[k] = (u8)(s >> 1);
    }
}
static u32 ref4r(u32 x, u32 y) {
    u32 out = 0;
    for (int k = 0; k < 4; k++) out |= ((((x >> (8 * k)) & 0xFF) + ((y >> (8 * k)) & 0xFF) + 1) >> 1) << (8 * k);
    return out;
}
static u32 ref4q(u32 a, u32 b, u32 c, u32 d) {
    u32 out = 0;
    for (int k = 0; k < 4; k++) {
        const u32 sh = 8u * (u32)k;
        const u32 s = ((a >> sh) & 0xFF) + ((b >> sh) & 0xFF) + ((c >> sh) & 0xFF) + ((d >> sh) & 0xFF);
        out |= ((s + 2) >> 2) << sh;
    }
    return out;
}
static u32 ref_uh(u32 x, u32 y) {
    u32 out = 0;
    for (int k = 0; k < 4; k++) out |= ((((x >> (8 * k)) & 0xFF) + ((y >> (8 * k)) & 0xFF)) >> 1) << (8 * k);
    return out;
}

static unsigned long long g_n, g_bad;

static void check8(const u8 *x, const u8 *y, const char *what) {
    u32 x0, x1, y0, y1, o0, o1;
    memcpy(&x0, x, 4); memcpy(&x1, x + 4, 4); memcpy(&y0, y, 4); memcpy(&y1, y + 4, 4);
    sw_avg8c(x0, y0, x1, y1, 0x01010101u, &o0, &o1);
    u8 got[8], want[8];
    memcpy(got, &o0, 4); memcpy(got + 4, &o1, 4);
    ref8c(x, y, want);
    g_n++;
    if (memcmp(got, want, 8) && g_bad++ < 10) {
        printf("avg8c %s: x", what);
        for (int k = 0; k < 8; k++) printf(" %02X", x[k]);
        printf(" y");
        for (int k = 0; k < 8; k++) printf(" %02X", y[k]);
        printf(": got");
        for (int k = 0; k < 8; k++) printf(" %02X", got[k]);
        printf(" want");
        for (int k = 0; k < 8; k++) printf(" %02X", want[k]);
        printf("\n");
    }
}

int main(void) {
    u8 x[8], y[8];
    for (int lane = 0; lane < 8; lane++)
        for (u32 xv = 0; xv < 256; xv++)
            for (u32 yv = 0; yv < 256; yv++)
                for (u32 want = 0; want < 2; want++)        /* the carry-in of this lane */
                    for (int rep = 0; rep < 2; rep++) {
                        if (lane == 0 && want == 0) continue;   /* t_0 is 1 */
                        for (int k = 0; k < 8; k++) { x[k] = (u8)rnd(); y[k] = (u8)rnd(); }
                        x[lane] = (u8)xv;
                        y[lane] = (u8)yv;
                        if (lane > 0) {
                            /* carry-in of the lane = 1 ^ the parities of lanes 0..lane-1; fix one of them */
                            u32 par = 1;
                            for (int j = 0; j < lane; j++) par ^= (x[j] ^ y[j]) & 1;
                            const int j = (int)(rnd() % (u32)lane);
                            if (par != want) x[j] ^= 1;
                        }
                        check8(x, y, "lane");
                    }
    for (u32 i = 0; i < 20000000u; i++) {
        static const u8 ext[6] = {0, 1, 127, 128, 254, 255};
        for (int k = 0; k < 8; k++) {
            x[k] = (i & 1) ? (u8)rnd() : ext[rnd() % 6];
            y[k] = (i & 1) ? (u8)rnd() : ext[rnd() % 6];
        }
        check8(x, y, "row");
    }
    for (int lane = 0; lane < 4; lane++)
        for (u32 xv = 0; xv < 256; xv++)
            for (u32 yv = 0; yv < 256; yv++) {
                const u32 sh = 8u * (u32)lane;
                const u32 a = (rnd() & ~(0xFFu << sh)) | xv << sh, b = (rnd() & ~(0xFFu << sh)) | yv << sh;
                g_n += 2;
                if (sw_avg4r(a, b, 0x01010101u) != ref4r(a, b) && g_bad++ < 10) printf("avg4r %08X %08X\n", (unsigned)a, (unsigned)b);
                if (sw_uhadd8(a, b) != ref_uh(a, b) && g_bad++ < 10) printf("uhadd8 %08X %08X\n", (unsigned)a, (unsigned)b);
            }
    /* sw_avg4q (the second mode's two-dimensional half-pel): every pair of the first two bytes and every pair of
     * the last two in every lane, the other two and the other lanes random; then random and extreme words */
    for (int lane = 0; lane < 4; lane++)
        for (u32 pv = 0; pv < 256; pv++)
            for (u32 qv = 0; qv < 256; qv++)
                for (int which = 0; which < 2; which++) {
                    const u32 sh = 8u * (u32)lane, m = ~(0xFFu << sh);
                    u32 w[4] = {rnd(), rnd(), rnd(), rnd()};
                    w[2 * which] = (w[2 * which] & m) | pv << sh;
                    w[2 * which + 1] = (w[2 * which + 1] & m) | qv << sh;
                    g_n++;
                    if (sw_avg4q(w[0], w[1], w[2], w[3]) != ref4q(w[0], w[1], w[2], w[3]) && g_bad++ < 10)
                        printf("avg4q %08X %08X %08X %08X\n", (unsigned)w[0], (unsigned)w[1], (unsigned)w[2],
                               (unsigned)w[3]);
                }
    for (u32 i = 0; i < 4000000u; i++) {
        static const u32 ext[4] = {0x00000000u, 0xFFFFFFFFu, 0x7F807F80u, 0x01FE01FEu};
        u32 w[4];
        for (int k = 0; k < 4; k++) w[k] = (i & 1) ? rnd() : ext[rnd() % 4] ^ (rnd() & 0x01010101u);
        g_n++;
        if (sw_avg4q(w[0], w[1], w[2], w[3]) != ref4q(w[0], w[1], w[2], w[3]) && g_bad++ < 10)
            printf("avg4q %08X %08X %08X %08X\n", (unsigned)w[0], (unsigned)w[1], (unsigned)w[2],
                   (unsigned)w[3]);
    }
    printf("mpeg_avg_check: %llu cases, %llu mismatches\n", g_n, g_bad);
    return g_bad != 0;
}

/* Unit test of the 3DS audio output's gain and soft limiter (source/platform/3ds/audio_limit.h).
 * No game data. Build and run (the host clang of docs/BUILDING.md):
 *
 *   clang -O2 -std=c11 -ffp-contract=off -Isource tests/audio_limit_check.c -o build/hostq/audio_limit_check.exe -lm
 *   build/hostq/audio_limit_check.exe
 *
 * For every gain from 0 to 12 dB it checks:
 *   1. no output beyond full scale: every s16 input, both signs, stays within +-32767;
 *   2. unity below the knee: while gain x input is below the knee the output is exactly gain x input
 *      rounded to the nearest (ties away from zero; computed here in 64 bits from the same 14-bit gain);
 *      at 0 dB the output is the input itself;
 *   3. odd symmetry (out(-x) == -out(x)) and monotonic (a louder input is never quieter);
 *   4. smooth: on the curve (in double, the float version must agree with it to 0.01 of a sample) the
 *      slope is 1 at the knee from both sides, the curvature there is zero (C2: no onset), the slope never
 *      rises above 1 or reaches 0, and the curvature stays small everywhere (no kink);
 *   5. the gain itself: gain_q is 10^(dB/20) in 14 fraction bits;
 *   6. sines: below the knee the output is the exact scaled sine; above it the peak stays within full scale
 *      and the third and fifth harmonics are printed in dB below the fundamental;
 *   7. the block function equals the sample function, counts the samples above the knee and tracks the peak.
 * Exit code: the number of failed checks. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../source/platform/3ds/audio_limit.h"

static int g_fail, g_checks;
#define CHECK(cond, ...) \
    do { \
        g_checks++; \
        if (!(cond)) { \
            g_fail++; \
            printf("FAIL: " __VA_ARGS__); \
            printf("\n"); \
        } \
    } while (0)

/* the same curve in double */
static double dcurve(double v) {
    const double K = AL_KNEE, R = AL_FS - AL_KNEE;
    if (v <= K) return v;
    double t = (v - K) / R;
    return K + R * (t / sqrt(1.0 + t * t));
}

static double harmonic_db(const float *y, int n, int cycles, int h) {
    double re = 0, im = 0, re1 = 0, im1 = 0;
    for (int i = 0; i < n; i++) {
        double w = 2.0 * 3.14159265358979323846 * (double)i / (double)n;
        re += y[i] * cos(w * cycles * h);
        im += y[i] * sin(w * cycles * h);
        re1 += y[i] * cos(w * cycles);
        im1 += y[i] * sin(w * cycles);
    }
    double a = sqrt(re * re + im * im), a1 = sqrt(re1 * re1 + im1 * im1);
    return a > 0 ? 20.0 * log10(a / a1) : -300.0;
}

/* gain x |s| rounded to the nearest, in 64 bits */
static int64_t scaled(int s, int gq) {
    int64_t a = s < 0 ? -(int64_t)s : s;
    return (a * gq + (1 << (AL_BITS - 1))) >> AL_BITS;
}

int main(void) {
    for (int db = 0; db <= 12; db++) {
        AlLimiter L;
        al_init(&L, db);
        double gain = pow(10.0, db / 20.0);
        CHECK(fabs((double)L.gain_q / (1 << AL_BITS) - gain) < 1.0 / (1 << AL_BITS), "%d dB: gain_q %d is not %.5f x 2^%d", db,
              L.gain_q, gain, AL_BITS);

        /* 1-3: every s16 input */
        int prev = -100000, bad_range = 0, bad_unity = 0, bad_odd = 0, bad_mono = 0;
        for (int s = -32768; s <= 32767; s++) {
            AlLimiter t = L;
            int o = al_sample(&t, (s16)s);
            if (o > 32767 || o < -32767) bad_range++;
            int64_t g = scaled(s, L.gain_q);
            if (g <= AL_KNEE) {
                if (o != (s < 0 ? -g : g)) bad_unity++;
                if (db == 0 && o != s) bad_unity++;
            }
            if (s > -32768) {
                AlLimiter u = L;
                if (al_sample(&u, (s16)-s) != -o) bad_odd++;
            }
            if (o < prev) bad_mono++;
            prev = o;
        }
        CHECK(!bad_range, "%d dB: %d inputs beyond +-32767", db, bad_range);
        CHECK(!bad_unity, "%d dB: %d inputs below the knee are not gain x input", db, bad_unity);
        CHECK(!bad_odd, "%d dB: %d inputs not odd-symmetric", db, bad_odd);
        CHECK(!bad_mono, "%d dB: %d steps where a louder input gave a quieter output", db, bad_mono);
    }

    /* 4: the curve (it does not depend on the gain) */
    {
        const double K = AL_KNEE;
        double max_d2 = 0, max_slope = 0, min_slope = 9, prev_slope = 2, worst_f = 0;
        int slope_rises = 0;
        for (double v = 1.0; v < 4.0 * AL_FS; v += (v < 2.0 * AL_FS ? 7.0 : 251.0)) {
            double a1 = dcurve(v - 1.0), b1 = dcurve(v), c1 = dcurve(v + 1.0);
            double d2 = fabs(c1 - 2 * b1 + a1), sl = c1 - b1;
            if (d2 > max_d2) max_d2 = d2;
            if (v > K + 2.0) {
                if (sl > max_slope) max_slope = sl;
                if (sl < min_slope) min_slope = sl;
                if (sl > prev_slope + 1e-12) slope_rises++;
                prev_slope = sl;
                double f = fabs((double)al_curve((float)v) - b1);
                if (f > worst_f) worst_f = f;
            }
        }
        double d2_below = fabs(dcurve(K - 0.5) - 2 * dcurve(K - 1.5) + dcurve(K - 2.5));
        double d2_above = fabs(dcurve(K + 2.5) - 2 * dcurve(K + 1.5) + dcurve(K + 0.5));
        double sl_lo = (dcurve(K) - dcurve(K - 1e-3)) / 1e-3, sl_hi = (dcurve(K + 1e-3) - dcurve(K)) / 1e-3;
        CHECK(fabs(sl_lo - 1.0) < 1e-6 && fabs(sl_hi - 1.0) < 1e-6, "slope at the knee %.8f / %.8f", sl_lo, sl_hi);
        CHECK(d2_below < 1e-6 && d2_above < 1e-6, "curvature at the knee %.3g / %.3g (not C2)", d2_below, d2_above);
        CHECK(max_d2 < 2e-4, "curvature %.3g somewhere (a kink)", max_d2);
        CHECK(max_slope <= 1.0 + 1e-9 && !slope_rises, "the slope rises above the knee");
        CHECK(min_slope > 0.0, "the curve stops rising (slope %.3g)", min_slope);
        CHECK(worst_f < 0.01, "float curve off by %.4f", worst_f);
        CHECK(al_curve(1e9f) <= (float)AL_FS, "the curve exceeds full scale at 1e9");
        printf("curve: knee %d of %d (-3 dBFS), slope at the knee %.6f / %.6f, curvature at the knee %.2g / %.2g, largest curvature %.2g per sample^2,"
               " smallest slope %.4f (at 4 x FS), float vs double %.4f\n",
               AL_KNEE, AL_FS, sl_lo, sl_hi, d2_below, d2_above, max_d2, min_slope, worst_f);
    }

    /* 7: the block function, the counts and the peak */
    for (int db = 0; db <= 12; db++) {
        AlLimiter L;
        al_init(&L, db);
        enum { N = 4096 };
        static s16 a[N * 2], b[N * 2];
        uint32_t r = 12345u + (uint32_t)db;
        for (int i = 0; i < N * 2; i++) {
            r = r * 1664525u + 1013904223u;
            a[i] = (s16)(r >> 16);
        }
        memcpy(b, a, sizeof a);
        AlLimiter p = L, q = L;
        al_process(&p, a, N);
        u32 lim = 0;
        int64_t pk = 0;
        for (int i = 0; i < N * 2; i++) {
            int64_t g = scaled(b[i], L.gain_q);
            if (g > AL_KNEE) lim++;
            if (g > pk) pk = g;
            b[i] = al_sample(&q, b[i]);
        }
        CHECK(!memcmp(a, b, sizeof a), "%d dB: block and sample versions differ", db);
        CHECK(p.limited == lim && q.limited == lim, "%d dB: limited count %u / %u, want %u", db, p.limited, q.limited, lim);
        CHECK(p.peak == pk && q.peak == pk, "%d dB: peak %d / %d, want %lld", db, p.peak, q.peak, (long long)pk);
    }

    /* 6: sines (1019 Hz at 44.1 kHz, one second) */
    printf("sines, input amplitude as a fraction of the bus's full scale (the gain is applied by the limiter):\n");
    {
        enum { N = 44100 };
        static float y[N];
        const int cycles = 1019;
        const struct { int db; double amp; } t[] = {{6, 0.34}, {6, 0.5}, {6, 0.75}, {6, 1.0}, {12, 0.25}, {12, 1.0}, {0, 1.0}};
        for (unsigned k = 0; k < sizeof t / sizeof t[0]; k++) {
            AlLimiter L;
            al_init(&L, t[k].db);
            double g = (double)L.gain_q / (1 << AL_BITS), a_in = t[k].amp * AL_FS, after = a_in * g / AL_FS;
            int mx = 0, bad = 0;
            for (int i = 0; i < N; i++) {
                s16 in = (s16)floor(a_in * sin(2.0 * 3.14159265358979323846 * cycles * i / N) + 0.5);
                int o = al_sample(&L, in);
                y[i] = (float)o;
                if (abs(o) > mx) mx = abs(o);
                if (after * AL_FS < AL_KNEE - 2.0 && fabs((double)o - (double)in * g) > 0.5001) bad++;
            }
            CHECK(mx <= AL_FS, "%d dB: sine peak %d", t[k].db, mx);
            CHECK(!bad, "%d dB: a sine below the knee is not the exact scaled sine (%d samples)", t[k].db, bad);
            printf("  %2d dB, amplitude %.2f -> %.2f x FS after the gain: peak out %5d (%.2f dBFS), %5u of %d samples limited, 3rd harmonic %6.1f dB, 5th %6.1f dB\n",
                   t[k].db, t[k].amp, after, mx, 20.0 * log10((double)mx / AL_FS), L.limited, N, harmonic_db(y, N, cycles, 3),
                   harmonic_db(y, N, cycles, 5));
        }
    }

    /* a table of the curve (for the docs) */
    {
        printf("curve (in = level before the curve in dBFS, out = level after it):\n");
        const double dbs[] = {-6, -4, -3, -2, -1, 0, 3, 6, 12};
        for (int i = 0; i < 9; i++) {
            double v = AL_FS * pow(10.0, dbs[i] / 20.0);
            double o = v <= AL_KNEE ? v : (double)al_curve((float)v);
            printf("  in %+5.1f dBFS -> out %+6.2f dBFS\n", dbs[i], 20.0 * log10(o / AL_FS));
        }
    }

    printf("%d checks, %d failed\n", g_checks, g_fail);
    printf(g_fail ? "audio_limit_check: FAILED\n" : "audio_limit_check: OK\n");
    return g_fail;
}

/* tests/ftrc_check.c: the exhaustive check of FTRC (sh4_ops.h ftrc_ref / ftrc_f32 / ftrc_val).
 *
 * FTRC converts a float (FPSCR.PR = 0) or a double (PR = 1) to a signed 32-bit integer in FPUL: truncation
 * toward zero, saturating at 0x7FFFFFFF / 0x80000000, a NaN gives 0x80000000. The emulator's rule is
 * ftrc_ref (a C function with double compares: the host runner's code and the one the gates run). On the
 * 3DS ftrc_f32 / ftrc_val are one VFP vcvt.s32 plus a NaN fix (a vcvt gives 0 for a NaN, where the rule gives
 * 0x80000000), which must equal the rule for every input.
 *
 * Three implementations are compared:
 *   spec   a derivation of the rule from the IEEE bit fields with integer arithmetic only (spec32, spec64): no
 *          float operation, so it needs neither the FPU mode nor the compiler's float rules;
 *   ref    ftrc_ref (sh4_ops.h), the emulator's rule;
 *   fast   ftrc_f32 / ftrc_val (sh4_ops.h): on ARM the vcvt path, on the host the same code as ref.
 * Checks, each counted in mismatches (the exit code is the total, capped at 255; 0 = everything equal):
 *   1. all 2^32 float bit patterns: spec32 == ref(double(f)), and the fast path == spec32 through the float entry
 *      (ftrc_val(f), as op_ftrc calls it) and through the double entry (ftrc_val((f64)f): what the generated v2
 *      blocks and the natives call);
 *   2. doubles: every exponent x sign x 12 mantissa patterns, 2^17 consecutive doubles either side of
 *      +-2^31 and +-(2^31 - 1), and 2^N pseudo-random bit patterns (N 28 on the host, 24 on the 3DS): fast f64
 *      == spec64 and == ref;
 *   3. the instruction's own corner cases by name (NaN payloads, +-inf, +-0, denormals, +-2^31 and its
 *      neighbours) printed with their results.
 * On the host the 'fast' side is the reference, so this proves that ref is the rule (spec == ref) and that the
 * scheme's logic (vcvt with NaN -> 0, then the NaN fix) is complete, modelled in vcvt_model; on ARM it runs the
 * instruction itself. The 3DS build is a small homebrew app (build line below): the sweep runs on the
 * ARM11's VFP, or in Azahar, and writes sdmc:/ftrc_check.txt and the debug log.
 *
 * Build (host clang, from the repository root):
 *   clang -O2 -std=c11 -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource tests/ftrc_check.c -o build/ftrc_check.exe
 *   build/ftrc_check.exe
 * Build (3DS, devkitARM; the exact flags of the Makefile):
 *   arm-none-eabi-gcc -O3 -std=gnu11 -ffp-contract=off -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft -marm \
 *       -D__3DS__ -Isource -I$DEVKITPRO/libctru/include tests/ftrc_check.c -specs=3dsx.specs \
 *       -L$DEVKITPRO/libctru/lib -lctru -lm -o build/ftrc_check.elf
 *   3dsxtool build/ftrc_check.elf build/ftrc_check.3dsx
 * It is standalone: no game data, no generated code. */
#include "../source/core/sh4_ops.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __3DS__
#include <3ds.h>
#endif

/* ---- the rule from the bit fields -------------------------------------------------------------- */
static u32 spec32(u32 b) {
    u32 e = (b >> 23) & 0xFF, m = b & 0x7FFFFF, neg = b >> 31;
    if (e == 0xFF) return m ? 0x80000000u : neg ? 0x80000000u : 0x7FFFFFFFu; /* NaN, -inf, +inf */
    if (e < 127) return 0;                                                    /* |x| < 1 (denormals included) */
    u32 x = e - 127;                                                          /* 2^x <= |v| < 2^(x+1) */
    if (x >= 31) return neg ? 0x80000000u : 0x7FFFFFFFu;                      /* |v| >= 2^31: saturate (-2^31 is 0x80000000 too) */
    u32 mag = x <= 23 ? (m | 0x800000u) >> (23 - x) : (m | 0x800000u) << (x - 23);
    return neg ? 0u - mag : mag;
}
static u32 spec64(u64 b) {
    u32 e = (u32)((b >> 52) & 0x7FF), neg = (u32)(b >> 63);
    u64 m = b & 0xFFFFFFFFFFFFFull;
    if (e == 0x7FF) return m ? 0x80000000u : neg ? 0x80000000u : 0x7FFFFFFFu;
    if (e < 1023) return 0;
    u32 x = e - 1023;
    if (x >= 31) return neg ? 0x80000000u : 0x7FFFFFFFu;
    u32 mag = (u32)((m | (1ull << 52)) >> (52 - x));
    return neg ? 0u - mag : mag;
}

/* ARM's vcvt.s32.f32 / f64 (FPToFixed, round toward zero, saturating) written with the same fields: the same as the
 * rule except a NaN gives 0. The scheme under test is vcvt_model + the NaN fix. */
static u32 vcvt_model32(u32 b) { return ((b >> 23) & 0xFF) == 0xFF && (b & 0x7FFFFF) ? 0u : spec32(b); }
static u32 vcvt_model64(u64 b) { return ((b >> 52) & 0x7FF) == 0x7FF && (b & 0xFFFFFFFFFFFFFull) ? 0u : spec64(b); }
static u32 scheme32(u32 b) { u32 r = vcvt_model32(b); if (((b >> 23) & 0xFF) == 0xFF && (b & 0x7FFFFF)) r = 0x80000000u; return r; }
static u32 scheme64(u64 b) { u32 r = vcvt_model64(b); if (((b >> 52) & 0x7FF) == 0x7FF && (b & 0xFFFFFFFFFFFFFull)) r = 0x80000000u; return r; }

static u64 g_rng = 0x9E3779B97F4A7C15ull;
static u64 rnd64(void) {
    g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17;
    return g_rng * 0x2545F4914F6CDD1Dull;
}

static FILE *g_out;
static u64 g_bad, g_n;
static void say(const char *fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    fputs(buf, stdout);
    if (g_out) { fputs(buf, g_out); fflush(g_out); }
#ifdef __3DS__
    svcOutputDebugString(buf, strlen(buf));
#endif
}
static void miss32(const char *what, u32 b, u32 got, u32 want) {
    if (g_bad++ < 20) say("MISMATCH %s: float %08X gives %08X, expected %08X\n", what, (unsigned)b, (unsigned)got, (unsigned)want);
}
static void miss64(const char *what, u64 b, u32 got, u32 want) {
    if (g_bad++ < 20) say("MISMATCH %s: double %016llX gives %08X, expected %08X\n", what, (unsigned long long)b, (unsigned)got, (unsigned)want);
}

static void check64(u64 b) {
    f64 d = u2d(b);
    u32 s = spec64(b);
    u32 r = ftrc_ref(d);
    volatile u32 f = ftrc_val(d); /* volatile: the compiler must run the conversion, not fold it */
    u32 sc = scheme64(b);
    g_n++;
    if (r != s) miss64("ref != spec", b, r, s);
    if (f != s) miss64("fast != spec", b, f, s);
    if (sc != s) miss64("scheme != spec", b, sc, s);
}

int main(int argc, char **argv) {
#ifdef __3DS__
    g_out = fopen("sdmc:/ftrc_check.txt", "w");
    const int rnd_bits = 24;
    u32 step = 1;
    (void)argc; (void)argv;
#else
    g_out = NULL;
    const int rnd_bits = 28;
    u32 step = 1;
    if (argc > 1) step = (u32)atoi(argv[1]); /* a stride over the float sweep (a quick run) */
    if (!step) step = 1;
#endif
    say("ftrc_check: %s, FTRC fast path = %s\n",
#ifdef __3DS__
        "3DS",
#else
        "host",
#endif
#if defined(__arm__) && defined(__VFP_FP__) && !defined(SA_FTRC_REF)
        "VFP vcvt + NaN fix"
#else
        "ftrc_ref (the host's code)"
#endif
    );

    /* 1. every float */
    u64 bad0 = g_bad;
    u64 n32 = 0;
    for (u64 i = 0; i <= 0xFFFFFFFFull; i += step) {
        u32 b = (u32)i;
        f32 f = u2f(b);
        u32 s = spec32(b);
        volatile u32 fast = ftrc_val(f);          /* a float: the float entry (op_ftrc) */
        volatile u32 fastd = ftrc_val((f64)f);    /* a widened float: the double entry (the generated v2 blocks, the natives) */
        n32++;
#ifdef __3DS__
        if ((b & 0x0FFFFFFFu) == 0) say("  floats: %u/16 done, %llu mismatches so far\n", (unsigned)(b >> 28), (unsigned long long)g_bad);
#endif
        if (fast != s) miss32("fast != spec", b, fast, s);
        if (fastd != s) miss32("fast, double entry != spec", b, fastd, s);
#ifdef __3DS__
        /* the reference is proven on the host over all 2^32 values; on the ARM11 (where its double compares are slow) it
         * is only a sanity check of its own compile: a stride over everything and every value of the exponents
         * at the start of the saturation (2^30 .. 2^32) */
        u32 ex = (b >> 23) & 0xFF;
        if ((i & 0x3FF) == 0 || (ex >= 0x9D && ex <= 0x9F)) {
#else
        {
#endif
            u32 r = ftrc_ref((f64)f);
            if (r != s) miss32("ref != spec", b, r, s);
            u32 sc = scheme32(b);
            if (sc != s) miss32("scheme != spec", b, sc, s);
        }
    }
    say("floats: %llu values, %llu mismatches\n", (unsigned long long)n32, (unsigned long long)(g_bad - bad0));

    /* 2. doubles */
    bad0 = g_bad;
    g_n = 0;
    static const u64 mants[12] = {0x0000000000000ull, 0x0000000000001ull, 0x8000000000000ull, 0x7FFFFFFFFFFFFull, 0xFFFFFFFFFFFFFull,
                                  0xFFFFFFFFFFFFEull, 0x4000000000000ull, 0xAAAAAAAAAAAAAull, 0x5555555555555ull, 0x0000100000000ull,
                                  0xFFFFF00000000ull, 0x00000FFFFFFFFull};
    for (u64 sgn = 0; sgn < 2; sgn++)
        for (u64 e = 0; e < 2048; e++)
            for (int k = 0; k < 12; k++) check64((sgn << 63) | (e << 52) | mants[k]);
    static const u64 edges[4] = {0x41E0000000000000ull /* 2^31 */, 0x41DFFFFFFFC00000ull /* 2^31 - 1 */, 0xC1E0000000000000ull /* -2^31 */,
                                 0xC1DFFFFFFFC00000ull /* -(2^31 - 1) */};
    for (int k = 0; k < 4; k++)
        for (s64 d = -131072; d <= 131072; d++) check64(edges[k] + (u64)d);
    for (u64 i = 0; i < (1ull << rnd_bits); i++) check64(rnd64());
    say("doubles: %llu values, %llu mismatches\n", (unsigned long long)g_n, (unsigned long long)(g_bad - bad0));

    /* 3. the named corner cases */
    static const struct { u32 b; const char *name; } named[] = {
        {0x00000000, "+0"}, {0x80000000, "-0"}, {0x00000001, "smallest denormal"}, {0x807FFFFF, "-largest denormal"},
        {0x3F7FFFFF, "just under 1"}, {0x3F800000, "1"}, {0xBF7FFFFF, "just over -1"}, {0xBF800000, "-1"},
        {0x4EFFFFFF, "2^31 - 128 (the largest float below 2^31)"}, {0x4F000000, "2^31"}, {0xCEFFFFFF, "-(2^31 - 128)"},
        {0xCF000000, "-2^31"}, {0xCF000001, "just under -2^31"}, {0x7F7FFFFF, "FLT_MAX"}, {0xFF7FFFFF, "-FLT_MAX"},
        {0x7F800000, "+inf"}, {0xFF800000, "-inf"}, {0x7F800001, "NaN (signaling, payload 1)"}, {0xFF800001, "-NaN (signaling)"},
        {0x7FC00000, "quiet NaN"}, {0xFFC00000, "-quiet NaN"}, {0x7FFFFFFF, "NaN, all ones"}, {0xFFFFFFFF, "-NaN, all ones"}};
    for (unsigned i = 0; i < sizeof named / sizeof named[0]; i++) {
        volatile u32 fast = ftrc_f32(u2f(named[i].b));
        say("  %-44s %08X -> %08X%s\n", named[i].name, (unsigned)named[i].b, (unsigned)fast, fast == spec32(named[i].b) ? "" : "   <-- differs from the rule");
    }

    say("ftrc_check: %llu mismatches%s\n", (unsigned long long)g_bad, g_bad ? " (FAILED)" : " (all equal)");
    if (g_out) fclose(g_out);
    return g_bad > 255 ? 255 : (int)g_bad;
}

/* tests/ltclamp_check.c: the exhaustive check of the lighting's clamp in integer (core natives/ltclamp.h, NJD_LTCLAMP;
 * docs/design/natives.md, "The lighting clamp in integer").
 *
 * The lighting native turns each palette position f into an index 0..255 and counts the clamping moves the guest
 * makes (ftrc ; cmp/pz ; bt ; mov #0 ; cmp/gt r12 ; bf ; mov r12, r12 = 255). The first pass decides on the float
 * (lut_index); NJD_LTCLAMP converts once (lt_cvt: truncation, saturation, a NaN gives 0: ARM's vcvt.s32.f32 on the
 * 3DS, a model of it on the host) and clamps the integer (lt_clamp8, lt_moved). Checks, each counted in mismatches:
 *   1. every one of the 2^32 float bit patterns, in each FPU mode the build can set (host: round to nearest and
 *      toward zero, with and without flush to zero and denormals as zero): the index of lt_clamp8(lt_cvt(f)) equals
 *      lut_index's for every pattern, the move lt_moved equals lut_index's for every non-NaN, and every NaN has
 *      index 0, no move here and one move there (the batch's recount in ninja_native.c puts that right);
 *   2. lt_cvt against the instruction's rule written from the bit fields (truncate, saturate, NaN -> 0, |f| < 1 and
 *      denormals -> 0): on the host this checks the model, on ARM the instruction itself;
 *   3. the batch's guard (ninja_native.c lt_clamp_loop): acc, the sum of the positions, is never finite (acc - acc ==
 *      0) when a NaN or an infinity is among them: 4 M random sequences a mode;
 *   4. the boot sample (lt_clamp_sample) holds.
 * The exit code is 0 when everything holds. Last line: "ltclamp: OK ..." or "ltclamp: FAIL ...".
 *
 * Build (host clang, from the repository root):
 *   clang -O2 -std=c11 -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource tests/ltclamp_check.c -o build/tests/ltclamp.exe
 *   build/tests/ltclamp.exe [STEP]          (STEP: a stride over the float sweep, for a quick run)
 * Build (3DS, devkitARM; the Makefile's flags; it writes sdmc:/ltclamp_check.txt and the debug log):
 *   arm-none-eabi-gcc -O3 -std=gnu11 -ffp-contract=off -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft -marm \
 *       -D__3DS__ -Isource -I$DEVKITPRO/libctru/include tests/ltclamp_check.c -specs=3dsx.specs \
 *       -L$DEVKITPRO/libctru/lib -lctru -lm -o build/ltclamp_check.elf
 *   3dsxtool build/ltclamp_check.elf build/ltclamp_check.3dsx
 * It is standalone: no game data, no generated code. */
#include "../source/core/natives/ltclamp.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64)
#include <xmmintrin.h>
#define LT_MODES 4
static void set_mode(int m) { _mm_setcsr(0x1F80u | (m & 1 ? 0x6000u : 0) | (m & 2 ? 0x8040u : 0)); }
static const char *mode_name(int m) {
    static const char *const k[4] = {"round to nearest", "round toward zero", "nearest, flush to zero", "toward zero, flush to zero"};
    return k[m];
}
#else
#define LT_MODES 1   /* ARM: the mode the build runs in (the 3DS apps set round toward zero and flush to zero) */
static void set_mode(int m) { (void)m; }
static const char *mode_name(int m) { (void)m; return "the build's"; }
#endif
#ifdef __3DS__
#include <3ds.h>
#endif

static FILE *g_out;
static void say(const char *fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    fputs(buf, stdout);
    fflush(stdout);
    if (g_out) { fputs(buf, g_out); fflush(g_out); }
#ifdef __3DS__
    svcOutputDebugString(buf, strlen(buf));
#endif
}

/* ARM's vcvt.s32.f32 written from the bit fields: truncate, saturate, a NaN gives 0, |f| < 1 (denormals too) 0 */
static u32 vcvt_bits(u32 b) {
    const u32 e = (b >> 23) & 0xFF, m = b & 0x7FFFFF, s = b >> 31;
    if (e == 0xFF) return m ? 0u : (s ? 0x80000000u : 0x7FFFFFFFu);
    if (e < 127) return 0;
    if (e >= 127 + 31) return s ? 0x80000000u : 0x7FFFFFFFu;
    const u64 mant = (u64)(m | 0x800000u);
    const int sh = (int)e - 127 - 23;
    const u64 v = sh >= 0 ? mant << sh : mant >> -sh;
    return s ? (u32)(0u - (u32)v) : (u32)v;
}

int main(int argc, char **argv) {
    u32 step = 1;
#ifdef __3DS__
    g_out = fopen("sdmc:/ltclamp_check.txt", "w");
    (void)argc; (void)argv;
#else
    if (argc > 1) step = (u32)atoi(argv[1]);
    if (!step) step = 1;
#endif
    u64 bad = 0;
    {
        int n;
        const int good = lt_clamp_sample(&n);
        say("ltclamp: boot sample %d of %d\n", good, n);
        if (good != n) bad++;
    }
    for (int mode = 0; mode < LT_MODES; mode++) {
        set_mode(mode);
        u64 bi = 0, bm = 0, bn = 0, bc = 0, nan = 0, n = 0;
        for (u64 i = 0; i <= 0xFFFFFFFFull; i += step) {
            const u32 b = (u32)i;
            volatile f32 vf = u2f(b);
            const f32 f = vf;
            const s32 x = lt_cvt(f);
            u32 cl = 0;
            const u32 io = lut_index(f, &cl);
            const u32 in = lt_clamp8(x), mv = lt_moved(x);
            const int isnan_ = ((b >> 23) & 0xFF) == 0xFF && (b & 0x7FFFFF);
            n++;
            if (in != io) { if (bi++ < 4) say("  index: %08X old %u new %u\n", (unsigned)b, (unsigned)io, (unsigned)in); }
            if (isnan_) {
                nan++;
                if (in != 0 || mv != 0 || cl != 1) { if (bn++ < 4) say("  NaN %08X: new move %u, old move %u\n", (unsigned)b, (unsigned)mv, (unsigned)cl); }
            } else if (mv != cl) { if (bm++ < 4) say("  move: %08X old %u new %u\n", (unsigned)b, (unsigned)cl, (unsigned)mv); }
            if ((u32)x != vcvt_bits(b)) { if (bc++ < 4) say("  conversion: %08X gives %08X, the rule %08X\n", (unsigned)b, (unsigned)x, (unsigned)vcvt_bits(b)); }
#ifdef __3DS__
            if ((b & 0x0FFFFFFFu) == 0) say("  floats: %u/16 done\n", (unsigned)(b >> 28));
#endif
        }
        say("mode %s: %llu floats (%llu NaN): index mismatches %llu, move mismatches (non-NaN) %llu, NaN not as expected %llu, conversion != rule %llu\n",
            mode_name(mode), (unsigned long long)n, (unsigned long long)nan, (unsigned long long)bi, (unsigned long long)bm,
            (unsigned long long)bn, (unsigned long long)bc);
        bad += bi + bm + bn + bc;
        /* the guard: finite acc never hides a NaN or an infinity */
        static const u32 sp[] = {0x7F800000u, 0xFF800000u, 0x7FC00000u, 0xFFC00000u, 0x7F800001u, 0x7F7FFFFFu, 0xFF7FFFFFu,
                                 0x00000001u, 0x80000001u, 0, 0x80000000u, 0x43800000u, 0xBF800000u, 0x7E800000u, 0xFE800000u};
        u64 miss = 0, recount = 0, seqs = 0;
        u32 seed = 12345u + (u32)mode;
        for (int it = 0; it < 4000000; it++) {
            volatile f32 acc = 0;
            int nonfin = 0;
            const int len = 1 + (int)((seed >> 20) & 15);
            for (int k = 0; k < len; k++) {
                u32 a, bb;
                seed = seed * 1103515245u + 12345u; a = (seed >> 8) % 37 < 15 ? sp[(seed >> 8) % 15] : seed ^ (seed << 11);
                seed = seed * 1103515245u + 12345u; bb = (seed >> 8) % 41 < 15 ? sp[(seed >> 8) % 15] : seed ^ (seed << 13);
                volatile f32 fa = u2f(a), fb = u2f(bb);
                if (((a >> 23) & 0xFF) == 0xFF || ((bb >> 23) & 0xFF) == 0xFF) nonfin = 1;
                acc = acc + (fa + fb);
            }
            const f32 d = acc - acc;
            const int fin = d == 0.0f;
            seqs++;
            if (fin && nonfin) miss++;
            if (!fin) recount++;
        }
        say("mode %s: guard: %llu sequences, finite with a NaN or an infinity inside %llu (must be 0), recounted %llu\n",
            mode_name(mode), (unsigned long long)seqs, (unsigned long long)miss, (unsigned long long)recount);
        bad += miss;
    }
    set_mode(0);
    say("ltclamp: %s %s, %d mode(s), every float%s: %llu mismatches\n", bad ? "FAIL" : "OK",
#if defined(__arm__) && defined(__VFP_FP__) && !defined(SA_FTRC_REF)
        "the VFP instruction",
#else
        "the host model",
#endif
        LT_MODES, step == 1 ? "" : " (a stride)", (unsigned long long)bad);
    if (g_out) fclose(g_out);
    return bad ? 1 : 0;
}

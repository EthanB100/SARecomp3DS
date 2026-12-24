/* code_order_sample.c - functions of every form tools/layout/coldsplit.py has to move about: the program of
 * tests/code_order_check.py, which compiles it with the 3DS compiler, puts its blocks in random orders and proves (and
 * runs, tests/code_order_run.c) that it is still the same program. Nothing of it is in the apps. */
#include <stdint.h>
#include <string.h>
typedef uint32_t u32; typedef int32_t s32; typedef uint64_t u64; typedef uint8_t u8; typedef uint16_t u16;
#define UNLIKELY(x) __builtin_expect(!!(x), 0)
#define KEEP __attribute__((noipa)) /* neither inlined nor cloned for the arguments of main */

u32 g_log[64], g_n;
float g_f[8];
double g_d[4];
KEEP static void note(u32 v) { g_log[g_n++ & 63] ^= v * 0x01000193u + 0x9E3779B9u; }
KEEP static u32 slow(u32 a, u32 b) { note(a ^ b << 7); return a * 31 + b; }
__attribute__((noipa, noreturn)) static void stop(u32 v) { note(v); for (;;) { __asm__ volatile("" ::: "memory"); if (g_n > 1u << 30) note(1); } }

/* rare ways out, constants of both kinds */
KEEP u32 s_paths(u32 a, u32 b, u32 *p) {
    u32 r = a + 0x12345678u;
    if (UNLIKELY(a == 7)) r ^= slow(b, 0xDEADBEEFu);
    if (UNLIKELY(b & 0x80000000u)) { note(r); r += 0x0BADF00Du; if (a & 1) return r ^ 0x55AA55AAu; }
    for (u32 i = 0; i < (b & 15); i++) {
        if (UNLIKELY(p[i & 7] == 0x01020304u)) { p[i & 7] = slow(i, r); continue; }
        r = (r << 5 | r >> 27) + p[i & 7];
        if (UNLIKELY(r == a)) break;
    }
    if (r & 0x100) p[2] += 0x00FF00FFu; else p[3] -= 0x7F00FF01u;
    return r > 0x80000000u ? r - b : r + b;
}
/* a table of bytes, with ways of very different length, one falling through */
KEEP u32 s_switch(u32 op, u32 a, u32 b) {
    u32 r = a;
    switch (op) {
    case 0: r = a + b; break;
    case 1: r = a - b * 3; break;
    case 2: r = slow(a, b); /* fall through */
    case 3: r ^= 0xA5A5F00Fu; break;
    case 4: for (u32 i = 0; i < 5; i++) r = r * 1103515245u + 12345u + i; break;
    case 5: return b ? a / (b | 1) : 0x31415926u;
    case 6: r = (u32)((u64)a * b >> 13); break;
    case 7: note(r); r = ~r; break;
    case 9: r = a >> (b & 31) | 0x40000000u; break;
    case 10: if (UNLIKELY(a == b)) { note(0x0F1E2D3Cu); return 5; } r = a | b; break;
    case 11: r = g_log[a & 63] + b; break;
    default: r = 0xFFFF0000u ^ op;
    }
    return r + (r >> 9);
}
/* ways that go back before the switch: the table's bytes are signed (ldrsb). An order leaves the function alone, the split by GCC's guess does not */
KEEP u32 s_back(const u8 *s, u32 r) {
    for (;;) {
        const u32 c = *s++;
        r = (r << 5 | r >> 27) + c;
        switch (c) {
        case 0: case 3: case 8: continue;
        case 1: r ^= 0x00C3A500u; break;
        case 2: r = slow(r, c); break;
        case 4: note(r); r -= 0x1111u; /* fall through */
        case 5: r = r >> 7 | r << 25; break;
        case 6: if (UNLIKELY(r == 0x60606060u)) { note(1); return c; } r *= 5; break;
        case 7: return r;
        case 9: r = ~r; break;
        case 12: r ^= g_log[r & 63]; break;
        default: r += 0x0D0E0F00u;
        }
        if (UNLIKELY(r == 0x01020408u)) note(c);
    }
}
static const u8 k_steps[] = {0, 1, 3, 2, 8, 4, 0, 5, 6, 9, 3, 10, 12, 11, 8, 13, 7};
/* floats: pools of single and double constants, conditional moves */
KEEP float s_float(float x, float y, u32 how) {
    float r = x * 1.2345678f + y;
    if (UNLIKELY(r > 1.0e20f)) return 9.75e10f;
    if (how & 1) { g_d[0] += (double)x * 3.14159265358979; r += (float)g_d[0] * 0.001f; }
    if (UNLIKELY(how & 8)) { g_d[1] = 2.718281828459045 - r; g_d[2] = 1.0e-7 + y; r -= 77.125f; }
    r = r < -0.3337f ? -0.3337f : r;
    if (how & 2) { g_f[how & 7] = r * 0.1f; note((u32)(s32)(r > 1.0e6f || r < -1.0e6f ? 1.0e6f : r)); }
    return r != r ? 0.0f : r;
}
/* longer than a literal load reaches: constants in the middle; and assembly */
#define STEP(n) \
    r += 0x10000001u * (n) + 0x2B; r ^= r >> 3; if (UNLIKELY(r == 0x7FFF0000u + (n))) { p[(n) & 7] = slow(r, 0x600D0000u + (n)); r += 0x00ABCD00u + (n); } \
    if ((r & 0x0F0) == ((n) & 15) << 4) p[(n) & 7] ^= 0x0C0D0E0Fu + (n) * 0x1111u; \
    __asm__("eor %0, %0, %1, ror #7" : "+r"(r) : "r"(p[(n) + 1 & 7]));
#define STEP8(n) STEP(n) STEP(n + 1) STEP(n + 2) STEP(n + 3) STEP(n + 4) STEP(n + 5) STEP(n + 6) STEP(n + 7)
KEEP u32 s_long(u32 r, u32 *p) {
    STEP8(0) STEP8(8) STEP8(16)
    for (u32 k = 0; k < (r & 3) + 1; k++) { STEP8(24) if (UNLIKELY(r == 0x11223344u)) return r ^ 0x99887766u; STEP8(32) }
    STEP8(40) STEP8(48) STEP8(56) STEP8(64) STEP8(72) STEP8(80) STEP8(88)
    return r;
}
/* a table whose ways are too far for bytes */
#define WAY(n) case n: STEP8((n) * 8) break;
KEEP u32 s_far(u32 op, u32 r, u32 *p) {
    switch (op & 15) { WAY(0) WAY(1) WAY(2) WAY(3) WAY(4) WAY(5) WAY(6) WAY(7) WAY(8) WAY(9) WAY(10) case 11: return slow(r, op); default: r ^= 0x13579BDFu; }
    return r + 0x2468ACE0u;
}
/* the same with the number still in use after it: the compiler adds it to the table's address, twice */
#define FAR8(n) note(r ^= p[(n) & 7]); STEP4(n) STEP4((n) + 4)
#define STEP4(n) STEP(n) STEP(n + 1) STEP(n + 2) STEP(n + 3)
KEEP u32 s_index(u32 op, u32 r, u32 *p) {
    switch (op) {
    case 0: FAR8(0) break;
    case 3: FAR8(8) break;
    case 6: FAR8(16) /* fall through */
    case 8: FAR8(24) break;
    case 9: FAR8(32) return r;
    case 13: FAR8(40) break;
    }
    return r + op;
}
/* tail calls, a call that does not come back, addresses of functions */
typedef u32 (*Fn)(u32, u32);
static const Fn g_fn[4] = {slow, 0, slow, 0};
KEEP u32 s_calls(u32 a, u32 b) {
    if (UNLIKELY(a == 0xFFFFFFFFu)) stop(0x57575757u);
    const Fn f = g_fn[b & 3];
    if (f) return f(a, 0x0F0F1234u);
    if (a & 4) return slow(b, a + 0x00C0FFEEu);
    static const char *const word[3] = {"one", "twenty-two", "three hundred"};
    return (u32)strlen(word[a % 3]) + b;
}
/* places of code kept in a table: the pass must leave this one alone */
KEEP u32 s_goto(u32 a, u32 n) {
    static const void *const way[4] = {&&w0, &&w1, &&w2, &&w3};
    u32 r = a;
    while (n--) {
        goto *way[r & 3];
    w0: r = r * 5 + 0x1357u; continue;
    w1: r ^= 0x00F0F0F0u; continue;
    w2: r += n; if (UNLIKELY(r == 0x22222222u)) return 1; continue;
    w3: r = r >> 2 | r << 30;
    }
    return r;
}
/* half words and bytes, a loop with two ends, 64-bit values */
KEEP u64 s_wide(const u8 *s, u32 n, u64 k) {
    u64 h = 0xCBF29CE484222325ull ^ k;
    for (u32 i = 0; i < n; i++) {
        const u32 c = s[i] | (u32)(u16)(s[i ^ 1] * 0x101u) << 8;
        if (UNLIKELY(c == 0xFFFFu)) { h -= 0x0123456789ABCDEFull; if (i > 20) break; }
        h = (h ^ c) * 0x100000001B3ull;
        if (h >> 60 == 3) h += k * 0x9E3779B97F4A7C15ull;
    }
    return h;
}
/* a pool that the code has to jump over (`b .Lskip`, the pool, `.Lskip:`) between the last jump of a loop and the rare block behind it: the
 * label means that block. A float's constant must lie within 1 KB, and the function has no other place for it there */
#define E1 __asm__("eor %0, %0, %1, ror #7" : "+r"(r) : "r"(k));
#define E8 E1 E1 E1 E1 E1 E1 E1 E1
#define E64 E8 E8 E8 E8 E8 E8 E8 E8
#define POOL(name, more) \
KEEP float name(float x, u32 n, u32 *q) { \
    u32 r = n, k = q[1]; \
    if (UNLIKELY(r == 0x01020408u)) goto out; \
    do { \
        x = x * 1.2345678f + 0.7654321f; \
        E64 E64 E64 E8 E8 E8 E8 E8 E8 E1 E1 E1 more \
    } while (__builtin_expect(n-- != 0, 1)); \
out: \
    q[0] += r; q[1] ^= 0x00ABCDEFu; \
    E64 \
    q[2] ^= r; \
    return x; \
}
POOL(s_pool0, E1) POOL(s_pool1, E1 E1) POOL(s_pool2, E1 E1 E1) POOL(s_pool3, E1 E1 E1 E1) POOL(s_pool4, E1 E1 E1 E1 E1) POOL(s_pool5, E1 E1 E1 E1 E1 E1)
typedef float (*Pool)(float, u32, u32 *);
static const Pool g_pool[6] = {s_pool0, s_pool1, s_pool2, s_pool3, s_pool4, s_pool5};
/* the build label (hwlog.c's crash texts): the compiler writes its first letter into the code */
#ifndef LABEL
#define LABEL "1a2b3c4d 2026-01-01T00:00Z"
#endif
const char g_build_id[] = LABEL;
KEEP u32 s_label(char *to, u32 room, u32 how) {
    u32 n = 0;
    if (UNLIKELY(how == 3)) note(room);
    for (const char *s = g_build_id; *s && n < room; s++) { if (UNLIKELY(how & 1)) note(n); to[n++] = *s; }
    to[n] = 0;
    return n;
}
int main(void) {
    char text[40];
    u32 p[8] = {1, 2, 3, 0x01020304u, 5, 6, 7, 8}, r = 0;
    for (u32 i = 0; i < 40; i++) {
        r += s_paths(r, i, p) + s_switch(i % 14, r, i) + s_long(r, p) + s_far(i, r, p) + s_index(i, r, p) + s_calls(r & 0x7FFFFFFF, i) + s_goto(r, i & 7);
        r += s_label(text, 39, i) + s_back(k_steps + (i & 7), r);
        static u32 q[3] = {1, 0x89ABCDEFu, 3};
        r += (u32)(s32)g_pool[i % 6](0.5f, i, q) ^ q[2];
        r ^= (u32)s_wide((const u8 *)p, 32, r) + (u32)(s32)s_float((float)(r & 0xFFFF), 1.5f, i & 15);
    }
    return (int)r;
}

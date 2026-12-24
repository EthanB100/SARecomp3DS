/* The state lines' hash (source/core/hw/statehash.h) beside the one of the checkpoints (dc_hw.c fnv_words), on memory of
 * the game's sizes filled with plausible content: every kind of difference two engines can show is seen by both, and the
 * one the old hash is blind to (the top bits of two words, the signs of two floats) by the new one. Two to eight signs
 * at once, every three signs of 64 words (a step that carries the top bit to one place only misses some of these, whatever
 * the content), and those three far inside main RAM. Also at the edges: every word of a short state, each count of words,
 * words of 0 at the start of a stream, the last word of main RAM. Prints one line last; exit code =
 * failures. */
#include "core/hw/statehash.h"

#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static u32 fnv_words(const u32 *p, u32 n) { /* dc_hw.c's */
    u32 h = 2166136261u;
    for (u32 i = 0; i < n; i++) h = (h ^ p[i]) * 16777619u;
    return h;
}
static u64 g_rng = 20261223;
static u32 rnd(void) {
    g_rng ^= g_rng << 13, g_rng ^= g_rng >> 7, g_rng ^= g_rng << 17;
    return (u32)(g_rng >> 16);
}
static u32 rn(u32 n) { return (u32)((u64)rnd() * n >> 32); }

enum { BYTE, WORD, BIT, TWO_SIGNS, SWAP, SIGNS, KINDS };
static const char *const k_name[KINDS] = {"one byte", "one word", "one bit", "two words' top bits", "two words swapped", "2 to 8 words' top bits"};
static u32 g_n[KINDS], g_old[KINDS], g_new[KINDS]; /* cases, missed by the old hash, by the new one */

/* one difference of the kind in the n words at m, hashed, taken back */
static void one(u32 *m, u32 n, int kind, u32 h_old, u32 h_new) {
    if (kind == SIGNS) { /* near each other, as the floats of a few matrices are */
        u32 at[8], k = 2 + rn(7), span = n < 48 ? n : 48, p = rn(n - span + 1);
        if (n < 16) return;
        for (u32 i = 0; i < k; i++) {
            at[i] = p + rn(span);
            for (u32 j = 0; j < i; j++) if (at[j] == at[i]) { i--; break; }
        }
        for (u32 i = 0; i < k; i++) m[at[i]] ^= 0x80000000u;
        g_n[kind]++;
        g_old[kind] += fnv_words(m, n) == h_old;
        g_new[kind] += state_hash(m, n) == h_new;
        for (u32 i = 0; i < k; i++) m[at[i]] ^= 0x80000000u;
        return;
    }
    u32 a = rn(n), b = rn(n), wa = m[a], wb;
    switch (kind) {
    case BYTE: ((u8 *)&m[a])[rn(4)] ^= (u8)(1 + rn(255)); break;
    case WORD: m[a] ^= 1 + rn(0xFFFFFFFFu); break;
    case BIT: m[a] ^= 1u << rn(32); break;
    default:
        if (n < 2) return;
        for (int t = 0; b == a || (kind == SWAP && m[a] == m[b]); t++) {
            if (t > 1000) return;
            b = rn(n);
        }
    }
    wb = m[b];
    if (kind == TWO_SIGNS) m[a] ^= 0x80000000u, m[b] ^= 0x80000000u;
    if (kind == SWAP) m[a] = wb, m[b] = wa;
    g_n[kind]++;
    g_old[kind] += fnv_words(m, n) == h_old;
    g_new[kind] += state_hash(m, n) == h_new;
    if (kind >= TWO_SIGNS) m[b] = wb;
    m[a] = wa;
}

static void fill(u32 *m, u32 n) { /* floats, small numbers, zeros in long runs, as the game's memory */
    for (u32 i = 0; i < n;) {
        u32 run = 1 + rn(400), what = rn(4);
        for (; run && i < n; run--, i++) {
            float f = (float)(s32)rnd() / 65536.0f;
            if (what == 0) memcpy(&m[i], &f, 4);
            else m[i] = what == 1 ? rn(256) : what == 2 ? rnd() : 0;
        }
    }
}

int main(void) {
    const u32 big = 4u << 20; /* main RAM's words */
    u32 *m = (u32 *)malloc(big * 4);
    int fails = 0;
    if (!m) { printf("out of memory\n"); return 1; }
    fill(m, big);
    /* short states: each count of words up to 200 */
    for (u32 n = 1; n <= 200; n++)
        for (int t = 0; t < 400; t++) {
            u32 *p = m + rn(big - n), ho = fnv_words(p, n), hn = state_hash(p, n);
            for (int k = 0; k < KINDS; k++) one(p, n, k, ho, hn);
        }
    /* a word more or less of zeros is another state */
    for (u32 n = 0; n < 200; n++) {
        static const u32 z[256];
        if (state_hash(z, n) == state_hash(z, n + 1)) fails++, printf("  FAIL %u and %u zeros hash the same\n", n, n + 1);
    }
    /* every three signs of 64 words, on several contents */
    u32 n3 = 0, miss3 = 0;
    for (int t = 0; t < 12; t++) {
        u32 *p = m + rn(big - 64), h = state_hash(p, 64);
        for (u32 a = 0; a < 64; a++) for (u32 b = a + 1; b < 64; b++) {
            p[a] ^= 0x80000000u, p[b] ^= 0x80000000u;
            for (u32 c = b + 1; c < 64; c++) {
                p[c] ^= 0x80000000u;
                n3++, miss3 += state_hash(p, 64) == h;
                p[c] ^= 0x80000000u;
            }
            p[a] ^= 0x80000000u, p[b] ^= 0x80000000u;
        }
    }
    /* a stream (the display lists' and the samples' chains): a word of 0 more at its start is another stream */
    for (int i = 0; i < 8; i++) {
        u64 h = SH_START(i);
        for (int t = 0; t < 100; t++) {
            const u64 x = sh_step(h, 0);
            if (x == h || !h) { fails++, printf("  FAIL chain %d: a word of 0 at its start is not seen\n", i); break; }
            h = x;
        }
    }
    /* main RAM: the kinds, then the first and the last words by hand */
    const u32 ho = fnv_words(m, big), hn = state_hash(m, big);
    for (int t = 0; t < 40; t++) for (int k = 0; k < KINDS; k++) one(m, big, k, ho, hn);
    for (int t = 0; t < 40; t++) { /* two signs of one row and one of the row before, in one lane */
        const u32 k = rn(big / 16 - 1) * 16 + rn(8) * 2;
        m[k + 1] ^= 0x80000000u, m[k + 16] ^= 0x80000000u, m[k + 17] ^= 0x80000000u;
        n3++, miss3 += state_hash(m, big) == hn;
        m[k + 1] ^= 0x80000000u, m[k + 16] ^= 0x80000000u, m[k + 17] ^= 0x80000000u;
    }
    if (miss3) fails++;
    printf("  %s three words' top bits: %u cases, missed by the state lines' hash %u\n", miss3 ? "FAIL" : "ok  ", (unsigned)n3, (unsigned)miss3);
    static const u32 k_at[] = {0, 1, 15, 16, (4u << 20) - 16, (4u << 20) - 1};
    for (u32 i = 0; i < sizeof k_at / 4; i++) {
        m[k_at[i]] ^= 0x80000000u;
        if (state_hash(m, big) == hn) fails++, printf("  FAIL word %u of main RAM is not seen\n", k_at[i]);
        m[k_at[i]] ^= 0x80000000u;
    }
    for (int k = 0; k < KINDS; k++) {
        /* the old hash misses every even number of signs and sees every odd one */
        const int ok = !g_new[k] && (k == TWO_SIGNS ? g_old[k] == g_n[k] : k == SIGNS ? g_old[k] && g_old[k] < g_n[k] : !g_old[k]);
        printf("  %s %s: %u cases, missed by the checkpoints' hash %u, by the state lines' %u\n", ok ? "ok  " : "FAIL", k_name[k],
               (unsigned)g_n[k], (unsigned)g_old[k], (unsigned)g_new[k]);
        fails += !ok;
    }
    /* the time, for information */
    double s[2];
    volatile u32 sink = 0;
    for (int w = 0; w < 2; w++) {
        const clock_t t0 = clock();
        for (int i = 0; i < 40; i++) sink ^= w ? state_hash(m, big) : fnv_words(m, big);
        s[w] = (double)(clock() - t0) / CLOCKS_PER_SEC / 40 * 1000;
    }
    printf("  16 MB: %.2f ms, the checkpoints' hash %.2f ms\n", s[1], s[0]);
    if (fails) printf("%d FAILED\n", fails);
    else
        printf("%u differences of 7 kinds: one byte, one word, one bit and two words swapped seen by both hashes, the top"
               " bits of 2, 3 and up to 8 words by the state lines'\n",
               (unsigned)(g_n[0] + g_n[1] + g_n[2] + g_n[3] + g_n[4] + g_n[5] + n3));
    free(m);
    return fails;
}

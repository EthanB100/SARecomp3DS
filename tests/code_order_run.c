/* code_order_run.c - runs the functions of tests/code_order_sample.c, as the 3DS compiler made them, in the simulator of
 * tools/layout/armsim, and prints a hash of everything they return and leave in memory: two programs that differ only
 * in the order of their code print the same (tests/code_order_check.py).
 * usage: code_order_run PROGRAM.elf ROUNDS */
#include "../tools/layout/armsim/arm11.h"
static const char *symname(u32 a) { (void)a; return "?"; }
static u32 h = 2166136261u;
static void mix(u32 v) { h = (h ^ v) * 16777619u; h ^= h >> 15; }
static u32 rng = 0x2545F491u;
static u32 rnd(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }
int main(int argc, char **argv) {
    enum { PATHS, SWITCH, FLOAT, LONG, FAR, CALLS, GOTO, WIDE, INDEX, BACK, POOL0, POOL5 = POOL0 + 5, LABEL, DBL, TWO, DSW, ASMEND, ASMTAB, HAND, OFF, LOG, N, F, D, NAMES };
    static const char *const name[NAMES] = {"s_paths", "s_switch", "s_float", "s_long", "s_far", "s_calls", "s_goto", "s_wide", "s_index", "s_back",
        "s_pool0", "s_pool1", "s_pool2", "s_pool3", "s_pool4", "s_pool5", "s_label", "s_dbl", "s_two", "s_dsw", "s_asmend", "s_asmtab", "s_hand", "s_off",
        "g_log", "g_n", "g_f", "g_d"};
    static const u8 steps[17] = {0, 1, 3, 2, 8, 4, 0, 5, 6, 9, 3, 10, 12, 11, 8, 13, 7}; /* what s_back reads: a 7 ends it */
    u32 at[NAMES] = {0};
    FILE *f = argc == 3 ? fopen(argv[1], "rb") : NULL;
    if (!f) return 2;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    u8 *d = malloc(n);
    if (!d || fread(d, 1, n, f) != (size_t)n) return 2;
    fclose(f);
    u32 phoff, shoff; u16 phn, shn;
    memcpy(&phoff, d + 28, 4); memcpy(&shoff, d + 32, 4); memcpy(&phn, d + 44, 2); memcpy(&shn, d + 48, 2);
    for (int i = 0; i < phn; i++) {
        u32 p[8]; memcpy(p, d + phoff + 32 * i, 32);
        if (p[0] != 1) continue;
        for (u32 a = p[2] >> 16; a <= (p[2] + p[5]) >> 16; a++) if (!pg[a]) newpage(a << 16);
        if (p[4]) wrb(p[2], d + p[1], p[4]);
    }
    for (int i = 0; i < shn; i++) {
        u32 s[10], st[10]; memcpy(s, d + shoff + 40 * i, 40);
        if (s[1] != 2) continue;
        memcpy(st, d + shoff + 40 * s[6], 40);
        for (u32 k = 0; k < s[5] / 16; k++) {
            u32 e[4]; memcpy(e, d + s[4] + 16 * k, 16);
            for (int j = 0; j < NAMES; j++) if (!strcmp((char *)d + st[4] + e[0], name[j])) at[j] = e[1];
        }
    }
    for (int j = 0; j < NAMES; j++) if (!at[j]) { printf("no %s\n", name[j]); return 2; }
    newpage(0x30000000u); newpage(0x30010000u);
    g_cnt = calloc((TEXT_HI - TEXT_LO) >> 2, 4); g_fidx = calloc((TEXT_HI - TEXT_LO) >> 2, 4); g_calls.e = calloc(1u << g_calls.bits, sizeof(Pair)); g_jumps.e = calloc(1u << g_jumps.bits, sizeof(Pair));
    set_fpscr(0x03000000u);
    const u32 mem = 0x30010000u;
    static const u32 odd[8] = {0, 7, 0xFFFFFFFEu, 0x80000000u, 0x01020304u, 0x11223344u, 1, 0x7FFF0000u};
    for (u32 k = 0; k < 64; k++) po32(mem + 4 * k, k % 5 ? rnd() : odd[k & 7]);
    wrb(mem + 512, steps, sizeof steps);
    for (long r = 0; r < atol(argv[2]); r++) {
        const u32 a = rnd() & 3 ? rnd() : odd[rnd() & 7], b = rnd() & 7 ? rnd() >> (rnd() & 31) : odd[rnd() & 7];
        for (int j = PATHS; j < LOG; j++) {
            R[13] = 0x3000F000u;
            for (int k = 4; k < 12; k++) R[k] = 0xC0DE0000u + k;
            R[0] = a; R[1] = b; R[2] = mem; R[3] = a >> 7;
            const int pool = j >= POOL0 && j <= POOL5;
            if (j == SWITCH || j == FAR || j == INDEX) R[0] = rnd() % 14;
            if (j == FLOAT) { S[0] = bf((float)(s32)a * 1e-5f); S[1] = bf((float)(s32)b * 1e-3f); R[0] = b & 15; }
            if (j == LONG) R[1] = mem;
            if (j == CALLS) R[0] &= 0x7FFFFFFFu;
            if (j == GOTO || j == TWO) R[1] = b & 63;
            if (j == WIDE) { R[0] = mem; R[1] = b & 63; R[2] = a; R[3] = b; }
            if (j == FAR || j == INDEX) { R[1] = a; R[2] = mem; }
            if (j == BACK) { R[0] = mem + 512 + (b & 7); R[1] = a; }
            if (pool) { S[0] = bf((float)(s32)a * 1e-7f); R[0] = r % 7 == 3 ? 0x01020408u : b & 3; R[1] = mem; }
            if (j == LABEL) { R[0] = mem + 768; R[1] = a % 40; R[2] = b & 7; }
            if (j == DSW) R[0] = rnd() % 12;
            if (j == OFF) R[0] = 0x10000u + (a & 255);
            sim_run(at[j], 1000000);
            mix(j == FLOAT || pool ? S[0] : R[0]); mix(j == WIDE || j == DBL || j == TWO ? R[1] : 0); mix(R[13]);
            for (int k = 4; k < 12; k++) mix(R[k] - k);
        }
        for (u32 k = 0; k < 256; k++) mix(pk32(mem + 4 * k));
        for (u32 k = 0; k < 64; k++) mix(pk32(at[LOG] + 4 * k));
        mix(pk32(at[N])); for (u32 k = 0; k < 8; k++) { mix(pk32(at[F] + 4 * k)); mix(pk32(at[D] + 4 * k)); }
    }
    u32 ran = 0, all = 0;
    for (u32 k = 0; k < (TEXT_HI - TEXT_LO) >> 2; k++) ran += g_cnt[k] != 0;
    for (int i = 0; i < shn; i++) { u32 s[10]; memcpy(s, d + shoff + 40 * i, 40); if (s[1] == 1 && s[2] & 4) all += s[5] / 4; }
    printf("%08X %llu instructions, %u of %u code words ran\n", h, (unsigned long long)g_n, ran, all);
    return 0;
}

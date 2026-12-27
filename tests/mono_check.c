/* Check of the sound chip's mono (source/core/sound/aica.c, bit 15 of the register 0x2800; docs/design/sound.md "Mono").
 * No game data: sound RAM is random bytes, the sounds are plain 16-bit samples at their own pitch.
 *
 *   1. what comes out, against sums this file makes itself (its own arithmetic, nothing of aica.c's mixer): up to 24
 *      sounds on the left, on the right or in the middle, at full level or 6, 12, 18 dB lower. In stereo each side is its
 *      own sum; in mono both sides are the mean of the two. Mono and Stereo are switched in the middle, as the sound driver
 *      writes them, and its volume writes (the low byte alone) come between: from the very sample of the write on. In all
 *      three ways of the mixer: aica_run (the emulated clock), aica_rt_produce sample by sample and in runs
 *   2. the loudness: a sound on one side comes at half its height on both; the same sound on both sides stays as it is;
 *      no sample is louder than the louder side of the stereo one, so nothing clips that did not clip there
 *   3. a kept Mono (aica_start_mono): the driver's start (0, 0, 000F) leaves 800D; its own later orders and volume writes
 *      do what they do on the chip; a reset takes the wish back; without it the start leaves 000F
 *
 * usage: mono_check [cases [seed [plant]]]   plant n > 0 plants fault n into aica.c (AICA_PLANT: 28 the bit is ignored,
 * 29 one side is dropped, 30 twice as loud, 31 a switch counts for the whole piece, 32 the kept Mono is put in before the
 * driver's start ends, 33 it overrules the game's own later order): the check must then FAIL. Exit code: 0 all well, 1 not. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_plant;
#define AICA_PLANT(n) (g_plant == (n))
#include "../source/core/sound/aica.c"

/* ---- what aica.c needs from the rest of the machine ---- */
u8 *g_aram;
Arm7 g_arm;
int g_arm_wake, g_arm7_recheck;
u32 g_arm7_code_end;
volatile u32 g_emu_where, g_emu_wakes;
u64 (*g_prof_clock)(void);
u64 g_prof_exact;
int g_state_extra;
void arm7_reset(Arm7 *a) { (void)a; }
static void (*s_driver)(void);
void arm7_run(Arm7 *a, int count) { (void)a; (void)count; if (s_driver) s_driver(); }
void arm7_set_fiq(Arm7 *a, int level) { (void)a; (void)level; }
void arm7_static_reset(void) {}
void holly_raise_ext(u32 bits) { (void)bits; }
void holly_clear_ext(u32 bits) { (void)bits; }

static unsigned long long g_rng;
static u32 rnd(void) {
    g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17;
    return (u32)(g_rng >> 16);
}
static u32 rn(u32 n) { return n ? rnd() % n : 0; }

static int g_bad;
static unsigned long long g_checks;
#define WANT(c, ...) do { g_checks++; if (!(c)) { if (g_bad++ < 12) { printf("  "); printf(__VA_ARGS__); printf("\n"); } } } while (0)

/* ---- the sounds, and the sums as this file makes them ---- */
#define NMAX 700
#define VMAX 24
enum { MID = 0, RIGHT = 15, LEFT = 31 }; /* the chip's DIPAN: bit 4 the side, 15 the other side silent */
typedef struct Voice { u32 at; int pan, down; } Voice; /* its first byte, its place, how many times 6 dB lower */
typedef struct Order { u32 when, value; int size; } Order;
static Voice s_v[VMAX];
static Order s_o[16];
static int s_nv, s_no;

static s32 sample_at(u32 at) { return (s16)(g_aram[at] | g_aram[at + 1] << 8); }
/* the chip keeps the top 16 of its sum's 18 bits */
static s32 word(s32 v) { return (v > 131071 ? 131071 : v < -131072 ? -131072 : v) >> 2; }
static s16 s_want[NMAX][2], s_stereo[NMAX][2], s_got[NMAX][2];
static void model(u32 n) {
    int mono = 0, o = 0;
    for (u32 i = 0; i < n; i++) {
        s32 l = 0, r = 0;
        for (; o < s_no && s_o[o].when <= i; o++)
            if (s_o[o].size == 2) mono = s_o[o].value >> 15;
        for (int k = 0; k < s_nv; k++) {
            const s32 x = ((sample_at(s_v[k].at + i * 2) * 1023) >> 10) >> s_v[k].down;
            if (s_v[k].pan != RIGHT) l += x;
            if (s_v[k].pan != LEFT) r += x;
        }
        const s32 m = (l + r) >> 1;
        s_stereo[i][0] = (s16)word(l);
        s_stereo[i][1] = (s16)word(r);
        s_want[i][0] = (s16)word(mono ? m : l);
        s_want[i][1] = (s16)word(mono ? m : r);
    }
}

/* ---- the mixer ---- */
static u32 s_t;
static int s_next;
static void orders(void) { /* the sound driver, once a sample, before the sample is made */
    for (; s_next < s_no && s_o[s_next].when <= s_t; s_next++) wr_sized(0x2800, s_o[s_next].value, s_o[s_next].size);
    s_t++;
}
static void play(u32 n, int way) {
    aica_reset();
    g_aica_mix = 1;
    g_state_extra = 0;
    g_aica_rt = way > 0;
    aica_set_quiet(way == 2 ? 4 : 3);
    for (int k = 0; k < s_nv; k++) {
        const u32 b = (u32)k * 0x80, at = s_v[k].at;
        wr_sized(b + 0x04, at & 0xFFFF, 2);
        wr_sized(b + 0x08, 0, 2);
        wr_sized(b + 0x0C, 5000, 2);
        wr_sized(b + 0x10, 31, 2);   /* the attack at once, no decay */
        wr_sized(b + 0x14, 31, 2);
        wr_sized(b + 0x18, 0, 2);    /* a sample a sample */
        wr_sized(b + 0x24, 0x0F00u | (u32)s_v[k].pan, 2);
        wr_sized(b + 0x28, (u32)s_v[k].down * 16 << 8, 2);
        wr_sized(b + 0x00, 0x4000u | at >> 16, 2);
    }
    wr_sized(0, rd_sized(0, 2) | 0x8000u, 2);
    s_t = 0;
    s_next = 0;
    s_driver = orders;
    memset(s_got, 0x55, sizeof s_got);
    u32 got = 0;
    while (got < n) {
        if (way) {
            const u32 k = 1 + rn(200);
            aica_rt_produce(k > n - got ? n - got : k);
        } else while (g_stats.samples <= got) aica_run(400);
        got += aica_pop_audio(s_got[got], n - got);
    }
    s_driver = NULL;
}
static const char *const k_way[3] = {"the emulated clock", "sample by sample", "in runs"};

static unsigned long long n_orders, n_mono, n_clip;
static void one_case(int k) {
    const u32 n = 100 + rn(NMAX - 100);
    s_nv = 1 + (int)rn(rn(3) ? 6 : VMAX);
    for (int i = 0; i < s_nv; i++) {
        static const int p[3] = {MID, RIGHT, LEFT};
        s_v[i] = (Voice){0x20000u + rn(0xA0000u) * 2, p[rn(3)], rn(3) ? 0 : (int)rn(4)};
    }
    s_no = (int)rn(10);
    u32 t = rn(3) ? 0 : rn(60);
    for (int i = 0; i < s_no; i++) {
        s_o[i] = rn(4) ? (Order){t, rn(2) ? 0x800D : 0x000F, 2} : (Order){t, rn(16), 1};
        t += rn(3) ? rn(100) : 0;
    }
    model(n);
    for (int way = 0; way < 3; way++) {
        play(n, way);
        u32 i = 0;
        while (i < n && s_got[i][0] == s_want[i][0] && s_got[i][1] == s_want[i][1]) i++;
        WANT(i == n, "case %d, %s: sample %u is %d %d, wanted %d %d", k, k_way[way], i, s_got[i][0], s_got[i][1],
             s_want[i][0], s_want[i][1]);
        if (i < n) return;
    }
    int mono = 0;
    for (u32 i = 0, o = 0; i < n; i++) {
        for (; o < (u32)s_no && s_o[o].when <= i; o++) if (s_o[o].size == 2) mono = s_o[o].value >> 15;
        if (!mono) continue;
        n_mono++;
        const int a = abs(s_stereo[i][0]), b = abs(s_stereo[i][1]), m = abs(s_got[i][0]);
        WANT(s_got[i][0] == s_got[i][1], "case %d: the sides differ in mono", k);
        WANT(m <= (a > b ? a : b), "case %d, sample %u: mono %d is louder than stereo's %d %d", k, i, m, a, b);
        n_clip += s_stereo[i][0] == 32767 || s_stereo[i][0] == -32768 || s_stereo[i][1] == 32767 || s_stereo[i][1] == -32768;
    }
    n_orders += (unsigned)s_no;
}

static double power(int side, u32 n) {
    double p = 0;
    for (u32 i = 0; i < n; i++) p += (double)s_got[i][side] * s_got[i][side];
    return p / n;
}
static void loudness(void) {
    const u32 n = 600;
    double p[4][2][2]; /* the sound, stereo or mono, the side */
    for (int what = 0; what < 4; what++)
        for (int mono = 0; mono < 2; mono++) {
            const u32 a = 0x30000, b = 0x50000;
            s_nv = what == 0 ? 1 : 2;
            s_v[0] = (Voice){a, what == 3 ? MID : LEFT, 0};
            s_v[1] = (Voice){what == 1 ? a : b, what == 3 ? MID : RIGHT, 0}; /* 1: the same on both, 2: two different ones */
            s_no = 1;
            s_o[0] = (Order){0, mono ? 0x800D : 0x000F, 2};
            play(n, 2);
            for (int s = 0; s < 2; s++) p[what][mono][s] = power(s, n);
        }
#define NEAR(x, y) ((x) < (y) * 1.001 && (x) > (y) * 0.999)
    WANT(p[0][0][1] == 0 && NEAR(p[0][1][0] * 4, p[0][0][0]) && p[0][1][0] == p[0][1][1], "a sound on one side: not half on both");
    WANT(p[1][1][0] == p[1][0][0] && p[1][1][1] == p[1][0][1], "the same sound on both sides: not as in stereo");
    WANT(p[3][1][0] == p[3][0][0] && p[3][1][1] == p[3][0][1], "sounds in the middle: not as in stereo");
    /* two different tracks: the power of an ear is the mean of the two over 2 (they do not add up in step) */
    const double two = (p[2][0][0] + p[2][0][1]) / 4;
    WANT(p[2][1][0] > two * 0.8 && p[2][1][0] < two * 1.2 && p[2][1][0] == p[2][1][1], "two tracks: %.0f, about %.0f wanted",
         p[2][1][0], two);
}

/* the sound driver's start, as counted: 0, 0, then its full volume */
static u32 driver_start(void) {
    wr_sized(0x2800, 0, 2);
    wr_sized(0x2800, 0, 2);
    WANT(rd_sized(0x2800, 2) == 0, "the driver's first writes leave %04X", rd_sized(0x2800, 2));
    wr_sized(0x2800, 0x000F, 2);
    return rd_sized(0x2800, 2);
}
static void kept(void) {
    for (int rt = 0; rt < 2; rt++) {
        aica_reset();
        g_aica_rt = rt;
        WANT(driver_start() == 0x000F, "a start without the wish is not stereo");
        aica_reset();
        aica_start_mono(1);
        WANT(driver_start() == 0x800D, "a kept Mono: %04X after the driver's start", rd_sized(0x2800, 2));
        wr_sized(0x2800, 7, 1);
        WANT(rd_sized(0x2800, 2) == 0x8007, "a volume write ends Mono");
        wr_sized(0x2800, 0x000F, 2);
        WANT(rd_sized(0x2800, 2) == 0x000F, "the game's Stereo does not hold after a kept Mono");
        wr_sized(0x2800, 0x800D, 2);
        WANT(rd_sized(0x2800, 2) == 0x800D, "the game's Mono does not hold");
        aica_reset();
        aica_start_mono(1);
        aica_start_mono(0);
        WANT(driver_start() == 0x000F, "a wish taken back holds");
        aica_reset();
        aica_start_mono(1);
        aica_reset();
        WANT(driver_start() == 0x000F, "a reset does not take the wish back");
    }
}

int main(int argc, char **argv) {
    const int cases = argc > 1 ? atoi(argv[1]) : 3000;
    const unsigned long long seed = argc > 2 ? strtoull(argv[2], NULL, 0) : 20261225ull;
    g_plant = argc > 3 ? atoi(argv[3]) : 0;
    g_aram = calloc(1, ARAM_SIZE + 4);
    if (!g_aram) return 2;
    g_rng = seed * 2654435761ull + 1;
    for (u32 i = 0; i < ARAM_SIZE; i++) g_aram[i] = (u8)rnd();
    for (int k = 0; k < cases && g_bad < 5; k++) one_case(k);
    loudness();
    kept();
    if (!g_bad) WANT(n_mono > (unsigned)cases && n_clip > (unsigned)cases / 10, "the cases are too tame: %llu mono samples, %llu clip in stereo",
         n_mono, n_clip);
    printf("mono: %d cases in 3 ways, %llu writes, %llu mono samples (%llu clip in stereo), %llu checks: %s\n", cases, n_orders,
           n_mono, n_clip, g_checks, g_bad ? "FAIL" : "all equal to this check's own sums");
    return g_bad != 0;
}

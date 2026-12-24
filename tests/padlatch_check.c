/* Check of the pad latch and the pad ring's samples (source/platform/3ds/padlatch.h; host only, no game data).
 * Standalone:
 *   clang -O2 -std=c11 -Wall -D_CRT_SECURE_NO_WARNINGS -Isource tests/padlatch_check.c -o build/tests/padlatch.exe
 *   build/tests/padlatch.exe
 *
 * 1. The latch by hand, one key: no change without samples; a press that stays; a tap inside one field (two fields
 *    of "held", one saved press); a release inside a hold (two fields of "up", one saved release); a level of one
 *    sample is ignored unless it is the newest; a press released in the next field; a tap and then a press that
 *    stays; two taps in one field (one pulse); a tap in every field (pulses in pairs); a reset in the middle of a
 *    pulse; pad_take's reset (the reset level lasts two fields); the console's shape (8 to 20 samples, then 0 or
 *    1, in turn) with taps of 3 to 30 samples: one pulse per tap. The same cases on two keys at once with different
 *    timing.
 * 2. The latch on random streams (four families: runs of 3 to 40 samples with the console's steps and with even
 *    steps, runs from 1 sample, steps of 0 to 40 samples; 20 seeds of 200,000 samples each, 11 keys each with its
 *    own stream), against a plain one-key reference of the rule (every bit must equal it) and four properties:
 *    every delivered level lasts two fields or more; nothing invented (a change to a level is explained by a
 *    sample of that level after the one that explained the change before); nothing late (a level seen in two
 *    samples in a row, or as the newest, is delivered at that field or the next); settled (after four fields of
 *    samples at one level the key is that level with nothing pending).
 * 3. The ring: padring_samples on copies of a made-up HID module: every index gives 8 strictly increasing stamps,
 *    the entries after the index carry the round before; a sample keeps its stamp while it is in the ring; copies
 *    that are not as documented give no sample.
 * 4. The merge: a "sampler" copies the ring into a history every 1 to 7 samples, a "game thread" takes the history
 *    and then the ring every 0 to 250 samples through padsmp_newer: every sample once, in order. With the sampler
 *    late (up to 20 samples) or absent: in order and none twice. A history entry older than the cursor is dropped.
 * 5. The snapshot path (no thread: one sample a field, only when it differs): the key follows the level, each
 *    delivered level lasting two fields.
 * 6. The holds (hold_passed): the console's clock steps back by 1 to 1,000 ms at any moment of a hold: it never ends
 *    before its time and at most the step and a field later; the unsigned comparison of earlier versions, run beside
 *    it, does end early. main.c's two holds and the Menu's go through hold_passed (their source lines).
 * 4 and 5 and the reset case of 1 run a model of padsample.c's pad_take written here (that file needs the 3DS).
 * Exit code: 1 if any check failed. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../source/platform/3ds/padlatch.h"

static int g_fail, g_checks, g_group_fail;
#define CHECK(cond, ...)                                                                                              \
    do {                                                                                                              \
        g_checks++;                                                                                                   \
        if (!(cond)) {                                                                                                \
            g_fail++;                                                                                                 \
            if (g_fail <= 30) {                                                                                       \
                printf("FAIL: " __VA_ARGS__);                                                                         \
                printf("\n");                                                                                         \
            }                                                                                                         \
        }                                                                                                             \
    } while (0)

static void group(const char *name, int fail0, int checks0) {
    printf("%s %s (%d checks)\n", g_fail == fail0 ? "ok  " : "FAIL", name, g_checks - checks0);
    if (g_fail != fail0) g_group_fail++;
}

static u64 g_rng;
static u32 rnd(void) { /* xorshift64* */
    g_rng ^= g_rng >> 12;
    g_rng ^= g_rng << 25;
    g_rng ^= g_rng >> 27;
    return (u32)((g_rng * 2685821657736338717ull) >> 32);
}
static int rnd_in(int lo, int hi) { return lo + (int)(rnd() % (u32)(hi - lo + 1)); }

/* ---- 1. by hand ---- */

/* steps: the samples of each field as '0'/'1', fields separated by '|' (an empty field has no sample). Returns the
 * delivered level of each field as '0'/'1' in out (and the latch's counters through l). bit: the key's bit. */
static void run_key(PadLatch *l, u32 bit, int init, const char *steps, char *out) {
    padlatch_reset(l, init ? bit : 0);
    l->saved_press = l->saved_release = 0;
    int k = 0;
    const char *p = steps;
    for (;;) {
        u32 s[64];
        int n = 0;
        while (*p == '0' || *p == '1') s[n++] = *p++ == '1' ? bit : 0;
        out[k++] = (padlatch_step(l, s, n) & bit) ? '1' : '0';
        if (*p != '|') break;
        p++;
    }
    out[k] = 0;
}

typedef struct HandCase {
    const char *what;
    int init;
    const char *steps, *want;
    int press, release; /* the saved counts */
} HandCase;

static const HandCase k_hand[] = {
    {"no samples", 0, "|||||||||", "0000000000", 0, 0},
    {"no samples, held", 1, "|||||||||", "1111111111", 0, 0},
    {"samples at the level", 0, "0000|00|0|00000|0", "00000", 0, 0},
    {"a press that stays", 0, "0011|11|111|1|", "11111", 0, 0},
    {"its release", 1, "1100|00|000|0|", "00000", 0, 0},
    {"a tap inside one field", 0, "0110|||0|", "11000", 1, 0},
    {"a release inside a hold", 1, "1001|||1|", "00111", 0, 1},
    {"one sample only (press)", 0, "010|0|0", "000", 0, 0},
    {"one sample only (release)", 1, "101|1|1", "111", 0, 0},
    {"one sample, the newest", 0, "001|00|0|0", "1100", 0, 0},
    {"a press released in the next field", 0, "011|00|0|0", "1100", 0, 0},
    {"a tap, then a press that stays", 0, "0110|0111|1|1|1|1|1", "1100111", 1, 1},
    {"two taps in one field", 0, "01100110|||||", "110000", 1, 0},
    {"a release, then a tap of one sample", 1, "100|1|01|1|1", "00111", 0, 0},
};

/* the same field structure on two keys: key A on bit 0, key B on bit 11 */
typedef struct TwoCase {
    int ia, ib;
    const char *sa, *sb, *wa, *wb;
} TwoCase;
static const TwoCase k_two[] = {
    {0, 1, "0110|0000|0000|0000", "1001|1111|1111|1111", "1100", "0011"},
    {0, 0, "0011|1111|0000|0000|0000", "0000|0110|0000|0000|0000", "11000", "01100"},
    {1, 0, "1100|0110|0000|1111|1111", "0011|1111|1001|1111|0000", "00110", "11001"},
};

static void run_two(const TwoCase *c, char *oa, char *ob) {
    PadLatch l;
    padlatch_reset(&l, (c->ia ? 1u : 0) | (c->ib ? 0x800u : 0));
    const char *pa = c->sa, *pb = c->sb;
    int k = 0;
    for (;;) {
        u32 s[64];
        int n = 0;
        while (*pa == '0' || *pa == '1') {
            s[n++] = (*pa++ == '1' ? 1u : 0) | (*pb++ == '1' ? 0x800u : 0);
        }
        const u32 o = padlatch_step(&l, s, n);
        oa[k] = (o & 1) ? '1' : '0';
        ob[k++] = (o & 0x800) ? '1' : '0';
        if (*pa != '|') break;
        pa++;
        pb++;
    }
    oa[k] = ob[k] = 0;
}

static void check_hand(void) {
    char out[256];
    PadLatch l;
    for (size_t i = 0; i < sizeof k_hand / sizeof k_hand[0]; i++) {
        const HandCase *c = &k_hand[i];
        for (int b = 0; b < 2; b++) { /* key A and key Y */
            const u32 bit = b ? 0x800u : 1u;
            run_key(&l, bit, c->init, c->steps, out);
            CHECK(!strcmp(out, c->want), "hand: %s (bit %lX): %s gives %s, want %s", c->what, (unsigned long)bit, c->steps, out,
                  c->want);
            CHECK((int)l.saved_press == c->press && (int)l.saved_release == c->release,
                  "hand: %s: saved presses %lu releases %lu, want %d %d", c->what, (unsigned long)l.saved_press,
                  (unsigned long)l.saved_release, c->press, c->release);
        }
    }
    for (size_t i = 0; i < sizeof k_two / sizeof k_two[0]; i++) {
        char oa[64], ob[64];
        run_two(&k_two[i], oa, ob);
        CHECK(!strcmp(oa, k_two[i].wa) && !strcmp(ob, k_two[i].wb), "two keys %d: %s / %s, want %s / %s", (int)i, oa, ob,
              k_two[i].wa, k_two[i].wb);
    }
    /* a tap in every field for 50 fields: 1 1 0 0 1 1 0 0 ... */
    {
        padlatch_reset(&l, 0);
        const u32 s[4] = {0, 1, 1, 0};
        int bad = 0;
        for (int k = 0; k < 50; k++) {
            const u32 o = padlatch_step(&l, s, 4) & 1;
            if (o != (u32)((k & 2) == 0)) bad++;
            if (l.pend & ~1u) bad++;
        }
        CHECK(!bad, "a tap in every field: %d fields out of the 1 1 0 0 pattern", bad);
    }
    /* a reset in the middle of a pulse: the level at once, nothing pending */
    {
        padlatch_reset(&l, 0);
        const u32 tap[4] = {0, 1, 1, 0};
        padlatch_step(&l, tap, 4);
        padlatch_reset(&l, 0);
        CHECK(l.out == 0 && l.pend == 0 && l.young == 0, "reset in a pulse: out %lX pend %lX", (unsigned long)l.out,
              (unsigned long)l.pend);
        CHECK(padlatch_step(&l, NULL, 0) == 0, "reset in a pulse: the next field is 0");
        padlatch_step(&l, tap, 4);
        padlatch_reset(&l, 1);
        CHECK(l.out == 1 && l.pend == 0 && padlatch_step(&l, NULL, 0) == 1, "reset to held in a pulse");
    }
    /* pad_take's reset (padsample.c): the reset field delivers the keys held then and marks them young, so that
     * level lasts two fields too; a release in the next field comes one field later */
    {
        padlatch_reset(&l, 1);
        l.young = PADLATCH_KEYS;
        const u32 up[2] = {0, 0};
        const u32 o1 = padlatch_step(&l, up, 2) & 1, o2 = padlatch_step(&l, up, 2) & 1;
        CHECK(o1 == 1 && o2 == 0, "pad_take's reset: the reset level for two fields (%lu %lu, want 1 0)",
              (unsigned long)o1, (unsigned long)o2);
    }
    /* the console's shape: fields of 8 to 20 samples, then 0 or 1, in turn; taps of 3 to 30 samples at least 60
     * apart: one pulse per tap */
    {
        g_rng = 0x1234567ull;
        const int N = 400000;
        u8 *lv = (u8 *)calloc((size_t)N, 1);
        int taps = 0;
        for (int i = 100; i < N - 200;) {
            const int len = rnd_in(3, 30);
            for (int j = 0; j < len; j++) lv[i + j] = 1;
            taps++;
            i += len + rnd_in(60, 120);
        }
        padlatch_reset(&l, 0);
        int pulses = 0, i = 0, longf = 1;
        u32 prev = 0;
        while (i < N) {
            const int n0 = longf ? rnd_in(8, 20) : rnd_in(0, 1);
            longf = !longf;
            u32 s[32];
            int n = 0;
            for (; n < n0 && i < N; n++) s[n] = lv[i++];
            const u32 o = padlatch_step(&l, s, n) & 1;
            if (o && !prev) pulses++;
            prev = o;
        }
        CHECK(pulses == taps, "console shape: %d pulses for %d taps", pulses, taps);
        free(lv);
    }
}

/* ---- 2. random streams ---- */

typedef struct Ref { /* the rule for one key, written plainly */
    int out, pend, young, cur;
} Ref;

static int ref_step(Ref *r, const int *s, int n) {
    int prev = r->cur, s1 = 0, s0 = 0;
    for (int i = 0; i < n; i++) {
        if (prev && s[i]) s1 = 1;
        if (!prev && !s[i]) s0 = 1;
        prev = s[i];
    }
    r->cur = prev;
    if (r->cur) s1 = 1;
    else s0 = 1;
    if ((r->out && s0) || (!r->out && s1)) r->pend = 1;
    const int flip = r->pend && !r->young;
    if (flip) {
        r->out = !r->out;
        r->pend = r->out != r->cur;
    }
    r->young = flip;
    return r->out;
}

#define NKEYS 11
static const u32 k_bits[NKEYS] = {1u << 0, 1u << 1, 1u << 3, 1u << 4, 1u << 5, 1u << 6, 1u << 7, 1u << 8, 1u << 9, 1u << 10, 1u << 11};

typedef struct KeyProp { /* the property checks of one key */
    int run;            /* fields the delivered level has lasted */
    int last;           /* the delivered level at the field before */
    long expl;          /* the sample that explained the last change (-1: the start) */
    int due[2];         /* fields left in which level v must be delivered (0 none) */
    int same, same_lv;  /* fields in a row whose samples were all at one level */
} KeyProp;

static void check_random(void) {
    const long N = 200000;
    u8 *lv = (u8 *)malloc((size_t)N * NKEYS);
    long changes = 0, fields = 0;
    int bad_ref = 0, bad_last = 0, bad_inv = 0, bad_late = 0, bad_settle = 0;
    for (int fam = 0; fam < 4; fam++) {
        for (int seed = 1; seed <= 20; seed++) {
            g_rng = 0x9E3779B97F4A7C15ull * (u64)(seed + 100 * fam);
            const int rmin = fam < 2 ? 3 : 1;
            for (int k = 0; k < NKEYS; k++) {
                int v = (int)(rnd() & 1);
                for (long i = 0; i < N;) {
                    const int len = rnd_in(rmin, 40);
                    for (int j = 0; j < len && i < N; j++, i++) lv[i * NKEYS + k] = (u8)v;
                    v = !v;
                }
            }
            PadLatch l;
            padlatch_reset(&l, 0);
            Ref ref[NKEYS];
            KeyProp kp[NKEYS];
            memset(ref, 0, sizeof ref);
            memset(kp, 0, sizeof kp);
            for (int k = 0; k < NKEYS; k++) kp[k].expl = -1, kp[k].run = 2;
            long i = 0;
            int longf = 1;
            while (i < N) {
                int n0;
                if (fam == 0 || fam == 2) { n0 = longf ? rnd_in(8, 20) : rnd_in(0, 1); longf = !longf; }
                else if (fam == 1) n0 = 6;
                else n0 = rnd_in(0, 40);
                u32 s[48];
                int si[NKEYS][48];
                int n = 0;
                for (; n < n0 && i < N; n++, i++) {
                    s[n] = 0;
                    for (int k = 0; k < NKEYS; k++) {
                        si[k][n] = lv[i * NKEYS + k];
                        if (si[k][n]) s[n] |= k_bits[k];
                    }
                }
                const u32 o = padlatch_step(&l, s, n);
                fields++;
                for (int k = 0; k < NKEYS; k++) {
                    KeyProp *p = &kp[k];
                    const int ov = (o & k_bits[k]) != 0, prev_cur = ref[k].cur, before = p->last;
                    if (ref_step(&ref[k], si[k], n) != ov) bad_ref++;
                    /* nothing late: the levels due from the field before must be delivered by now */
                    for (int v = 0; v < 2; v++) {
                        if (p->due[v] && ov != v && --p->due[v] == 0) bad_late++;
                        if (ov == v) p->due[v] = 0;
                    }
                    /* lasts two fields */
                    if (ov != p->last) {
                        if (p->run < 2) bad_last++;
                        p->run = 1;
                        changes++;
                        /* nothing invented: a sample of level ov after the one behind the change before */
                        long j = p->expl + 1;
                        while (j < i && lv[j * NKEYS + k] != ov) j++;
                        if (j >= i) bad_inv++;
                        else p->expl = j;
                    } else p->run++;
                    p->last = ov;
                    /* a level other than the one delivered before, seen now (two in a row, or the newest), is due at
                     * this field or the next */
                    int prev = prev_cur, seen[2] = {0, 0};
                    for (int m = 0; m < n; m++) {
                        if (prev == si[k][m]) seen[prev] = 1;
                        prev = si[k][m];
                    }
                    seen[prev] = 1;
                    for (int v = 0; v < 2; v++)
                        if (seen[v] && before != v && ov != v && !p->due[v]) p->due[v] = 1;
                    /* settled: fields whose samples are all at one level */
                    int one = 1;
                    for (int m = 0; m < n; m++) one &= si[k][m] == prev;
                    if (one) {
                        if (p->same && p->same_lv == prev) p->same++;
                        else p->same = 1, p->same_lv = prev;
                    } else p->same = 0;
                    if (p->same >= 4 && (ov != prev || (l.pend & k_bits[k]))) bad_settle++;
                }
            }
        }
    }
    CHECK(!bad_ref, "random: %d keys and fields differ from the one-key reference", bad_ref);
    CHECK(!bad_last, "random: %d delivered levels lasted one field", bad_last);
    CHECK(!bad_inv, "random: %d changes without a sample of their level", bad_inv);
    CHECK(!bad_late, "random: %d levels delivered later than the next field", bad_late);
    CHECK(!bad_settle, "random: %d keys not settled after four fields at one level", bad_settle);
    printf("     random: 4 families x 20 seeds x %ld samples x %d keys, %ld fields, %ld changes\n", N, NKEYS, fields, changes);
    free(lv);
}

/* ---- 3, 4. the ring and the merge ---- */

typedef struct Module { /* a made-up HID module: one sample per call, a round of 8 */
    PadRing r;
    long g;  /* samples written */
} Module;

static u32 enc(long g) { /* sample number g as a pad word: its 11 low bits on the 11 keys */
    u32 w = 0;
    for (int k = 0; k < NKEYS; k++)
        if (g >> k & 1) w |= k_bits[k];
    return w;
}
static long dec(u32 w) {
    long g = 0;
    for (int k = 0; k < NKEYS; k++)
        if (w & k_bits[k]) g |= 1L << k;
    return g;
}

static void mod_init(Module *m) {
    memset(m, 0, sizeof *m);
    m->r.idx = 7; /* the next write goes to entry 0 */
}
static void mod_write(Module *m) {
    const u32 i = (m->r.idx + 1) & 7;
    if (i == 0) {
        m->r.t1 = m->r.t0;
        m->r.t0 = 5000 + (m->g / 8) * 9165 + (m->g % 3); /* a round of 8 samples: about 34 ms of a 268 MHz tick */
    }
    m->r.held[i] = enc(m->g) | 4u; /* SELECT, which the samples must not carry */
    m->r.idx = i;
    m->g++;
}

static void check_ring(void) {
    Module m;
    mod_init(&m);
    PadSmp s[PADRING_N], s2[PADRING_N];
    for (int i = 0; i < 16; i++) mod_write(&m);
    for (int idx = 0; idx < 8; idx++) {
        mod_write(&m);
        CHECK(padring_samples(&m.r, s) == 8, "ring: idx %d: no samples", (int)m.r.idx);
        int inc = 1, rounds = 1, nosel = 1;
        for (int i = 0; i < 8; i++) {
            if (i && s[i].stamp <= s[i - 1].stamp) inc = 0;
            const u32 e = (u32)(s[i].stamp & 7);
            const u64 t = s[i].stamp >> 3;
            if (t != (u64)(e > m.r.idx ? m.r.t1 : m.r.t0)) rounds = 0;
            if (s[i].held & 4u) nosel = 0;
            if (dec(s[i].held) != m.g - 8 + i) inc = 0;
        }
        CHECK(inc && rounds && nosel, "ring: idx %d: stamps or samples wrong (increasing %d rounds %d)", (int)m.r.idx, inc, rounds);
        /* the same sample, two writes later, has the same stamp */
        mod_write(&m);
        mod_write(&m);
        padring_samples(&m.r, s2);
        int same = 1;
        for (int i = 2; i < 8; i++)
            if (s2[i - 2].stamp != s[i].stamp || s2[i - 2].held != s[i].held) same = 0;
        CHECK(same, "ring: idx %d: a sample changed its stamp", idx);
        for (int k = 0; k < 5; k++) mod_write(&m); /* the next idx */
    }
    PadRing bad = m.r;
    bad.idx = 8;
    CHECK(!padring_samples(&bad, s), "ring: idx 8 accepted");
    bad = m.r;
    bad.t0 = 0;
    bad.t1 = 0;
    CHECK(!padring_samples(&bad, s), "ring: t0 0 accepted");
    bad = m.r;
    bad.t1 = bad.t0;
    CHECK(!padring_samples(&bad, s), "ring: t1 = t0 accepted");
    bad = m.r;
    bad.t1 = bad.t0 + 5;
    CHECK(!padring_samples(&bad, s), "ring: t1 > t0 accepted");
    bad = m.r;
    bad.t1 = -1;
    CHECK(!padring_samples(&bad, s), "ring: a negative tick accepted");
    bad = m.r;
    bad.t0 = -100;
    bad.t1 = -200;
    CHECK(!padring_samples(&bad, s), "ring: negative ticks accepted");
    /* the first round: t1 0, the entries not written yet are older than every written one */
    mod_init(&m);
    mod_write(&m);
    mod_write(&m);
    CHECK(padring_samples(&m.r, s) == 8 && s[5].stamp < s[6].stamp, "ring: the first round");
}

/* sampler: 0 none, 1 every 1-7 samples, 2 late (every 1-20) */
static void merge_run(int sampler, int seed, long *got, long *lost, long *twice, long *disorder) {
    g_rng = 0xC0FFEEull + (u64)seed * 7919u + (u64)sampler * 104729u;
    Module m;
    mod_init(&m);
    for (int i = 0; i < 9; i++) mod_write(&m);
    PadSmp hist[256];
    u32 hw = 0, hr = 0;
    u64 sc = 0, gc = 0; /* the sampler's and the game thread's cursors */
    PadSmp s[PADRING_N];
    padring_samples(&m.r, s);
    sc = gc = s[7].stamp;
    long expect = m.g; /* the next sample number the game should get */
    int next_s = rnd_in(1, sampler == 2 ? 20 : 7), next_g = rnd_in(0, 250);
    u32 buf[256 + PADRING_N];
    for (long t = 0; t < 60000; t++) {
        mod_write(&m);
        if (sampler && --next_s <= 0) {
            next_s = rnd_in(1, sampler == 2 ? 20 : 7);
            padring_samples(&m.r, s);
            for (int i = 0; i < 8; i++) {
                if (s[i].stamp <= sc) continue;
                sc = s[i].stamp;
                if (hw - hr < 256) hist[hw++ % 256] = s[i];
            }
        }
        if (--next_g <= 0) {
            next_g = rnd_in(0, 250);
            int n = 0;
            for (; hr != hw; hr++) n += padsmp_newer(&gc, &hist[hr % 256], 1, buf + n);
            padring_samples(&m.r, s);
            n += padsmp_newer(&gc, s, 8, buf + n);
            for (int i = 0; i < n; i++) {
                const long d = (dec(buf[i]) - expect) & 2047; /* the sample's number, modulo 2048 */
                if (d >= 1024) { (dec(buf[i]) == (expect - 1) % 2048) ? (*twice)++ : (*disorder)++; continue; }
                *lost += d;
                expect += d + 1;
                (*got)++;
            }
        }
    }
}

static void check_merge(void) {
    long got = 0, lost = 0, twice = 0, dis = 0;
    for (int seed = 0; seed < 10; seed++) merge_run(1, seed, &got, &lost, &twice, &dis);
    CHECK(got > 500000 && lost == 0 && twice == 0 && dis == 0, "merge: %ld samples, %ld lost, %ld twice, %ld out of order", got, lost,
          twice, dis);
    printf("     merge: %ld samples, %ld lost, %ld twice, %ld out of order\n", got, lost, twice, dis);
    for (int sm = 0; sm <= 2; sm += 2) {
        got = lost = twice = dis = 0;
        for (int seed = 0; seed < 10; seed++) merge_run(sm, seed, &got, &lost, &twice, &dis);
        CHECK(twice == 0 && dis == 0 && lost > 0, "merge, sampler %s: %ld samples, %ld lost, %ld twice, %ld out of order",
              sm ? "late" : "absent", got, lost, twice, dis);
        printf("     merge, sampler %s: %ld samples, %ld lost, %ld twice, %ld out of order\n", sm ? "late" : "absent", got, lost,
               twice, dis);
    }
    /* a history entry older than the cursor, after the ring gave newer samples, is dropped */
    {
        Module m;
        mod_init(&m);
        for (int i = 0; i < 20; i++) mod_write(&m);
        PadSmp s[PADRING_N];
        padring_samples(&m.r, s);
        const PadSmp old = s[3];
        u64 c = s[0].stamp;
        u32 buf[8];
        CHECK(padsmp_newer(&c, s, 8, buf) == 7 && c == s[7].stamp, "merge: the ring after the cursor");
        CHECK(padsmp_newer(&c, &old, 1, buf) == 0 && c == s[7].stamp, "merge: an old history entry is taken");
    }
}

/* ---- 5. the snapshot path ---- */

static void check_snapshot(void) {
    g_rng = 77;
    PadLatch l;
    padlatch_reset(&l, 0);
    int run[NKEYS], bad_last = 0, bad_follow = 0;
    for (int k = 0; k < NKEYS; k++) run[k] = 2;
    u32 lvl = 0, last = 0;
    for (int f = 0; f < 100000; f++) {
        if (rnd() % 3 == 0) lvl ^= 1u << (rnd() % 12); /* bit 2 (SELECT) too: the latch must ignore it */
        const u32 raw = lvl & PADLATCH_KEYS;
        u32 s[1];
        int n = 0;
        if (raw != l.cur) s[n++] = raw; /* pad_take's snapshot */
        const u32 o = padlatch_step(&l, s, n);
        for (int k = 0; k < NKEYS; k++) {
            if ((o ^ last) & k_bits[k]) {
                if (run[k] < 2) bad_last++;
                run[k] = 1;
            } else run[k]++;
        }
        last = o;
        if (o & ~PADLATCH_KEYS) bad_follow++;
    }
    /* follows: a level that stays is delivered within two fields */
    padlatch_reset(&l, 0);
    for (int k = 0; k < 1000; k++) {
        const u32 raw = (k / 7) & 1 ? 0x0FFBu : 0;
        u32 s[1];
        int n = 0;
        if (raw != l.cur) s[n++] = raw;
        const u32 o = padlatch_step(&l, s, n);
        if (k % 7 >= 2 && o != raw) bad_follow++;
    }
    CHECK(!bad_last && !bad_follow, "snapshot: %d levels of one field, %d fields not following", bad_last, bad_follow);
}

/* ---- 6. the holds, by the console's clock ---- */

static int passed_unsigned(u64 now, u64 t0, u32 ms) { return now - t0 >= ms; } /* the comparison of earlier versions */

/* A hold as the main loop times it: the field that sees the keys down notes the clock, every later field asks. The
 * clock is the real time and, from the moment at on, back by back ms. Returns the real time at which the hold ends. */
static u32 hold_ends(int (*passed)(u64, u64, u32), u32 ms, u32 at, u32 back) {
    const u64 epoch = 3975000000000ull; /* ms since 1900, as osGetTime counts */
    u64 t0 = 0;
    for (u32 t = 0;; t += 17) { /* a field is 16.7 ms */
        const u64 now = epoch + t - (t >= at ? back : 0);
        if (!t0) t0 = now;
        else if (passed(now, t0, ms)) return t;
    }
}

/* how many lines of a source file hold text (-1: the file cannot be read; run from the checkout's root) */
static int src_lines(const char *path, const char *text) {
    FILE *f = fopen(path, "rb");
    char b[1024];
    int n = 0;
    if (!f) return -1;
    while (fgets(b, sizeof b, f)) n += strstr(b, text) != NULL;
    fclose(f);
    return n;
}

static void check_holds(void) {
    static const u32 holds[] = {2000, 500}; /* START and SELECT; SELECT alone, and a touch */
    static const u32 backs[] = {0, 1, 17, 45, 69, 72, 100, 1000};
    int early = 0, late = 0, old_early = 0;
    for (size_t h = 0; h < sizeof holds / sizeof *holds; h++)
        for (size_t b = 0; b < sizeof backs / sizeof *backs; b++)
            for (u32 at = 1; at < holds[h] + 200; at += 3) {
                const u32 t = hold_ends(hold_passed, holds[h], at, backs[b]);
                early += t < holds[h];
                late += t >= holds[h] + backs[b] + 17;
                old_early += hold_ends(passed_unsigned, holds[h], at, backs[b]) < holds[h];
            }
    CHECK(!early && !late, "holds: %d ended early, %d later than the step and a field", early, late);
    CHECK(old_early > 0, "holds: the unsigned comparison never ended early: this check sees nothing");
    CHECK(!hold_passed(2999, 1000, 2000) && hold_passed(3000, 1000, 2000) && !hold_passed(955, 1000, 2000),
          "holds: the moment itself, or a clock behind the start");
#define SRC3DS(f) "source/platform/3ds/" f
    CHECK(src_lines(SRC3DS("main.c"), "hold_passed(osGetTime(), quit_t0, 2000)") == 1 &&
              src_lines(SRC3DS("main.c"), "hold_passed(osGetTime(), touch_t0, TOUCH_HOLD_MS)") == 1 &&
              src_lines(SRC3DS("warpmenu.c"), "hold_passed(now, g_sel_t0, WARPMENU_HOLD_MS)") == 1,
          "holds: main.c's two or the Menu's does not go through hold_passed");
    CHECK(src_lines(SRC3DS("main.c"), "- quit_t0") == 0 && src_lines(SRC3DS("main.c"), "- touch_t0") == 0 &&
              src_lines(SRC3DS("warpmenu.c"), "- g_sel_t0") == 0,
          "holds: a comparison beside hold_passed");
}

int main(void) {
    int f, c;
    f = g_fail, c = g_checks; check_hand(); group("latch by hand (one key, two keys, the console's shape)", f, c);
    f = g_fail, c = g_checks; check_random(); group("latch on random streams (reference and four properties)", f, c);
    f = g_fail, c = g_checks; check_ring(); group("ring samples and stamps", f, c);
    f = g_fail, c = g_checks; check_merge(); group("merge of the history and the ring", f, c);
    f = g_fail, c = g_checks; check_snapshot(); group("snapshot path", f, c);
    f = g_fail, c = g_checks; check_holds(); group("holds while the console's clock steps back", f, c);
    printf("padlatch: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}

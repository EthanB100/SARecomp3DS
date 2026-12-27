/* Check of the stream mute of the real-time sound clock (source/core/sound/aica.c, "The stream mute"; docs/design/
 * fast-runtime.md "The real-time sound clock"): a stream that the game did not refill in time is muted where it would play
 * its old data again, and no other sound ever is. No game data: sound RAM gets made-up samples, the SH-4 is this file.
 *
 * Every part is a small session: stage loads, ordinary sounds (one-shots and loops in the chip's three formats, on the
 * right side), streams (rings that a feeder refills from game field to game field, one on a side), stalls. It is played
 * from the same script without the mute (the emulated clock's mixer, which has none) and with it. Then
 *   ordinary sounds must be equal, sample for sample;
 *   a stream must be the sound without the mute times the ramp of a model of this file's own, which knows when each block was
 *   last stored into and last entered. Where the model cannot say, because the stream has not yet run long enough to be
 *   known as one (KNOWN_LAPS; SHAPE_LAPS once a stream of the same shape is known), nothing is asked;
 *   and the mixer's two ways (sample by sample, and in runs) must give the same sound.
 *
 * The parts: 1 forty loads of one place, with music all the while; 2 loops left sounding while their bank is loaded over
 * them, keyed for little more than a lap, forty times; 3 loops that sound for minutes, their bank loaded over them again
 * and again (cleared first), beside a stream of almost the same shape; 4 a stream with stalls of 150, 300 and 500 ms, at
 * half speed and started anew in a stall; 5 speech in lines of a second, and two streams at once; 6 memory that is a
 * ring, then a stage's sounds, then a ring again, and a sound with the very loop of the former ring; 7 changes of stage
 * one right after the other; 8 a sound with a ring's very loop where nothing else has played since: it may be taken for
 * the dry ring for 64 laps, no longer, whether it is keyed on again and again or sounds on; 9 streams that stay dry, for
 * 5 s and for 62 laps, and streams that run dry in the very lap from which on they are known; 10 a stream that for a minute
 * gets less than a lap of new data between two dry spells; 11 a stream stored word by word; 12 a loop whose bank is loaded
 * over it in every third lap, a sound with a ring's loop from another address in its memory, and sounds and music keyed on
 * where a stream was mute.
 *
 * usage: stream_mute_check [plant [part [seed]]]   plant n > 0 plants fault n into aica.c (AICA_PLANT): the check must then
 * FAIL. Exit code: 0 all as wanted, 1 not. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_plant, g_seed;
#define AICA_PLANT(n) (g_plant == (n))
#ifndef AICA_SOURCE /* (another version of the file can be tried: -DAICA_SOURCE='"path"') */
#define AICA_SOURCE "../source/core/sound/aica.c"
#endif
#include AICA_SOURCE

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
void arm7_run(Arm7 *a, int count) { (void)a; (void)count; }
void arm7_set_fiq(Arm7 *a, int level) { (void)a; (void)level; }
void arm7_static_reset(void) {}
void holly_raise_ext(u32 bits) { (void)bits; }
void holly_clear_ext(u32 bits) { (void)bits; }

static u32 g_rng;
static u32 rnd(void) { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 17; g_rng ^= g_rng << 5; return g_rng; }
static u32 rn(u32 n) { return rnd() % n; }

/* ---- the session being played ---- */
#define FIELD 735u          /* samples a game field lasts at full speed */
#define MAX_S (44100u * 400u)
static s16 *s_ref, *s_out, *s_out3; /* without the mute, with it, with it sample by sample; interleaved */
static s16 *s_to;           /* where this pass writes */
static u32 s_n;             /* samples so far */
static int s_model;         /* the pass that fills the model */
static int s_words;         /* what is stored goes word by word */

/* the model of a stream: what each of its blocks saw, and the ramp */
#define KNOWN_LAPS 5u /* (the first lap after a key-on tells nothing) */
#define SHAPE_LAPS 2u
typedef struct Stream {
    int slot, on, side, half; /* side: 0 left, 1 right; half: played at half the pitch (as SA's speech) */
    u32 base, len;          /* bytes, samples */
    u32 wp, fed_laps, new_n; /* where the feeder writes next; laps in a row, in one play, that brought new data */
    u32 at;                 /* sample of its key-on */
    int known, gain, mute, unsure, maybe;
    u32 cur;
    u8 fresh[1024], entered[1024]; /* fresh: 2 = perhaps (the end of a release may have gone into it) */
} Stream;
static Stream s_st[3];
static u8 s_shape[16];      /* streams of len 1024 * n are known */
static u8 *s_gain;          /* per sample and side: the gain by the model, 0 to 64 (64 without a stream), or 255 "not asked" */
static u32 s_late;          /* part 8: the sample from which on its sound must be whole */
static unsigned long long n_muted, n_unasked, n_heard;

static void reg(u32 off, u32 v) { aica_write(0x00700000u + off, v, 4); }
static void slot_key(int c, u32 fmt, int loop, u32 sa, u32 lsa, u32 lea, u32 pitch, u32 pan, u32 tl) {
    const u32 b = (u32)c * 0x80;
    reg(b + 0x00, loop << 9 | fmt << 7 | sa >> 16); /* off first, and at once: the slot may still sound */
    reg(b + 0x14, 31);
    reg(b + 0x00, 0x8000u | loop << 9 | fmt << 7 | sa >> 16);
    reg(b + 0x04, sa & 0xFFFF);
    reg(b + 0x08, lsa);
    reg(b + 0x0C, lea);
    reg(b + 0x10, 31);
    reg(b + 0x18, pitch);
    reg(b + 0x24, 0x0F00 | pan);
    reg(b + 0x28, tl << 8);
    reg(b + 0x00, 0xC000u | loop << 9 | fmt << 7 | sa >> 16);
}
static void slot_off(int c) {
    const u32 b = (u32)c * 0x80, v = reg16(b) & 0x3FF;
    reg(b, 0x8000u | v);
}
static void put(u32 off, const s16 *p, u32 bytes) {
    if (!s_words && aica_aram_write_bulk(off, (const u8 *)p, bytes)) return;
    for (u32 i = 0; i < bytes; i += 4) { u32 w; memcpy(&w, (const u8 *)p + i, 4); aica_aram_write(off + i, w, 4); }
}

static u32 st_blocks(const Stream *s) { return s->len * 2 / 32; }
static u32 st_pos(const Stream *s, u32 now) { u32 t = now - s->at; return (s->half ? t / 2 : t) % s->len; }
/* the model follows n more samples */
static void model(u32 n) {
    for (int k = 0; k < 3; k++) {
        Stream *s = &s_st[k];
        if (!s->on) continue;
        for (u32 i = 0; i < n; i++) {
            const u32 b = st_pos(s, s_n + i) * 2 / 32;
            if (b != s->cur) {
                if (s->cur != ~0u && b < s->cur) { /* a lap ended */
                    if (s->new_n == st_blocks(s)) s->fed_laps++;
                    else if (!s->new_n) s->fed_laps = 0;
                    s->new_n = 0;
                    if (s->fed_laps >= (s_shape[s->len >> 10] ? SHAPE_LAPS : KNOWN_LAPS)) s->known = s_shape[s->len >> 10] = 1;
                }
                s->cur = b;
                const int stale = s->entered[b] && !s->fresh[b];
                if (s->fresh[b] == 2) s->maybe = 32 + 64 + 2; /* the block and a whole ramp */
                if (s->fresh[b]) s->new_n++;
                s->entered[b] = 1;
                s->fresh[b] = 0;
                s->mute = stale;
                if (stale && !s->known) s->unsure = 65;
            }
            if (s->mute) { if (s->gain) s->gain--; }
            else if (s->gain < 64) s->gain++;
            u8 g = (u8)s->gain;
            if (s->unsure) { g = 255; if (!s->mute) s->unsure--; }
            if (s->maybe) { g = 255; s->maybe--; }
            s_gain[(s_n + i) * 2 + (u32)s->side] = g;
        }
    }
}
/* n samples of sound */
static void play(u32 n) {
    static s16 buf[2048 * 2];
    while (n) {
        u32 k = n > 512 ? 512 : n;
        if (s_n + k > MAX_S) { printf("the session is too long\n"); exit(2); }
        if (s_model) model(k);
        const u32 got = aica_pop_audio(buf, aica_rt_produce(k));
        if (got != k) { printf("%u samples of %u\n", got, k); exit(2); }
        memcpy(s_to + s_n * 2, buf, k * 4);
        s_n += k;
        n -= k;
    }
}

/* the feeder: up to n samples from its place on, as far as the play position leaves room; how many it stored */
static u32 feed(Stream *s, u32 n) {
    static s16 b[8192 * 2];
    if (!s->on) return 0;
    const u32 pos = st_pos(s, s_n) / 16 * 16;
    u32 room = (pos + s->len - s->wp) % s->len;
    if (n > room) n = room;
    n = n / 16 * 16;
    const u32 stored = n;
    while (n) {
        u32 k = s->len - s->wp < n ? s->len - s->wp : n;
        for (u32 i = 0; i < k; i++) b[i] = (s16)((s32)rn(12000) + 6000); /* (never near 0: a mute must show) */
        put(s->base + s->wp * 2, b, k * 2);
        for (u32 i = s->wp / 16; i < (s->wp + k) / 16; i++) s->fresh[i] = 1;
        s->wp = (s->wp + k) % s->len;
        n -= k;
    }
    return stored;
}
static void st_start(int k, int slot, u32 base, u32 len, int half, int side) {
    static s16 b[8192];
    Stream *s = &s_st[k];
    if (s->base != base || s->len != len) { memset(s, 0, sizeof *s); s->base = base; s->len = len; }
    s->slot = slot;
    s->half = half;
    s->side = side;
    for (u32 i = 0; i < len / 2; i++) b[i] = (s16)((s32)rn(12000) + 6000); /* half of the ring lies ready */
    put(base, b, len);
    memset(s->fresh, 1, len / 32);
    s->wp = len / 2;
    s->on = 1;
    s->at = s_n;
    s->cur = ~0u;
    s->gain = 64;
    s->mute = s->unsure = s->maybe = 0;
    s->fed_laps = s->new_n = 0;
    slot_key(slot, 0, 1, base, 0, len, half ? 0x7800 : 0, side ? 0x0F : 0x1F, 0);
}
static void st_stop(int k) {
    Stream *s = &s_st[k];
    s->on = 0;
    slot_off(s->slot);
    for (u32 i = 1; i <= 32; i++) { /* the release's few samples may still go into a block */
        const u32 b = st_pos(s, s_n + i) / 16;
        if (b != s->cur && s->fresh[b]) s->fresh[b] = 2;
    }
    if (s_model && (s->mute || s->gain < 64)) /* and they keep the ramp: not asked */
        for (u32 i = 0; i < 40; i++) s_gain[(s_n + i) * 2 + (u32)s->side] = 255;
}
/* game fields: speed in percent; between them the streams are fed what a field of the game brings */
static void fields(u32 n, u32 speed) {
    for (u32 f = 0; f < n; f++) {
        play(FIELD * 100 / speed);
        for (int k = 0; k < 3; k++) feed(&s_st[k], speed == 100 ? 8192 : (s_st[k].half ? FIELD / 2 : FIELD) + 32);
    }
}

/* ---- ordinary sounds: a place's bank ---- */
typedef struct Snd { u32 fmt, sa, lsa, lea, pitch; int loop; } Snd;
#define BANK 0x40000u
#define BANK_N 0x18000u
#define SNDS 14
static Snd s_snd[8][SNDS];
static void banks_make(void) {
    for (int p = 0; p < 8; p++) {
        u32 at = BANK;
        for (int i = 0; i < SNDS; i++) {
            Snd *s = &s_snd[p][i];
            s->fmt = rn(3);
            s->loop = i & 1;
            const u32 bytes = 200 + rn(s->loop ? 5000 : 6000);
            s->sa = at;
            s->lea = s->fmt == 0 ? bytes / 2 : s->fmt == 1 ? bytes : bytes * 2;
            s->lsa = rn(2) ? 0 : rn(2) ? rn(s->lea / 2) : s->lea - s->lea / 12; /* the last: a long start, a short loop */
            s->pitch = (rn(3) ? 15u << 11 : 0) | rn(1024);
            at = (at + bytes + 35) & ~3u;
        }
        if (at > BANK + BANK_N) { printf("the bank is too small\n"); exit(2); }
    }
}
static void bank_load(int clear) { /* 1: cleared first, 2: and slowly */
    static s16 b[1024];
    for (int z = clear ? 0 : 1; z < 2; z++)
        for (u32 o = 0; o < BANK_N; o += sizeof b) {
            for (u32 i = 0; i < 1024; i++) b[i] = z ? (s16)((s32)rn(3000) - 1500) : 0;
            put(BANK + o, b, sizeof b);
            if (clear > 1 && o % 0x4000 == 0) play(rn(1500)); /* the sounds go on in a slow load */
        }
}
static void snd_key(int c, const Snd *s) { slot_key(c, s->fmt, s->loop, s->sa, s->lsa, s->lea, s->pitch, 0x0F, 8 + rn(24)); }
static void all_off(void) { for (int c = 0; c < 40; c++) slot_off(c); }
/* samples one lap of a sound takes */
static u32 snd_lap(const Snd *s) {
    const u32 low = s->pitch >> 11 != 0, step = low ? 0x8000u + ((s->pitch & 1023) << 5) : 0x10000u + ((s->pitch & 1023) << 6);
    return (u32)((u64)(s->lea - s->lsa) * 65536u / step);
}

#define RING_A 0x1F7F80u
#define RING_B 0x1FBFC0u
#define RING_V 0x1F3F40u

static void part1(void) { /* one place loaded forty times, music all the while */
    st_start(0, 48, RING_A, 8192, 0, 0);
    fields(80, 100);
    for (int v = 0; v < 40; v++) {
        all_off();
        fields(2, 100);
        bank_load(v & 1);
        fields(2, 100);
        for (int i = 0; i < 24; i++) {
            snd_key((int)rn(40), &s_snd[0][rn(SNDS)]);
            fields(1 + rn(3), 100);
        }
        if (v % 9 == 8) { st_stop(0); fields(3, 100); st_start(0, 48, RING_A, 8192, 0, 0); }
    }
}
static void part2(void) { /* loops keyed for one to two laps, the bank loaded over them while they sound */
    for (int v = 0; v < 40; v++)
        for (int i = 1; i < SNDS; i += 6) {
            const Snd *s = &s_snd[1][i];
            const u32 lap = s->lsa + snd_lap(s) + 64;
            snd_key(i, s);
            play(lap + rn(200));
            bank_load(0);
            play(lap + lap / 4);
            slot_off(i);
            play(700);
        }
}
static void part3(void) { /* loops sound on and on, their bank loaded over them; three have almost the shape of the stream */
    const Snd near[3] = {{1, BANK, 0, 4096, 0, 1}, {0, BANK + 0x1000, 16, 4096, 0, 1}, {0, BANK + 0x3000, 0, 4095, 0, 1}};
    st_start(0, 48, RING_A, 4096, 0, 0);
    bank_load(0);
    for (int i = 1; i < SNDS; i += 2) snd_key(i, &s_snd[2][i]);
    for (int i = 0; i < 3; i++) snd_key(20 + i, &near[i]);
    for (int v = 0; v < 40; v++) {
        fields(60 + rn(30), 100); /* two laps of the longest loop: what is filled anew in every lap is a stream */
        bank_load(1 + (v & 1));
        if (v % 3 == 0) { fields(rn(4), 100); bank_load(0); }
    }
    fields(60, 100);
}
static void part4(void) { /* stalls, half speed, a start in a stall */
    static const u32 ms[3] = {150, 300, 500};
    st_start(0, 48, RING_A, 8192, 0, 0);
    fields(90, 100);
    for (int r = 0; r < 9; r++) {
        play(ms[r % 3] * 441 / 10);
        fields(20 + rn(30), 100);
    }
    fields(80, 50);
    fields(30, 100);
    for (int r = 0; r < 4; r++) { /* the music ends and starts anew; the game stalls at once */
        st_stop(0);
        fields(6, 100);
        st_start(0, r & 1 ? 48 : 50, RING_A, 8192, 0, 0);
        play(ms[r % 3] * 441 / 10 + 9000);
        fields(40, 100);
    }
    fields(60, 25);
}
static void part5(void) { /* music, then speech in lines of a second, half the pitch; then two streams at once */
    st_start(0, 48, RING_A, 8192, 0, 0);
    fields(80, 100);
    st_stop(0);
    fields(10, 100);
    for (int r = 0; r < 12; r++) {
        st_start(1, r % 3 ? 50 : 48, RING_V, 8192, 1, 0);
        fields(20 + rn(60), 100);
        if (r & 1) { play(26000); fields(10, 100); } /* a stall in the line */
        st_stop(1);
        fields(5 + rn(20), 100);
    }
    st_start(0, 48, RING_A, 8192, 0, 0); /* two at once */
    st_start(2, 49, RING_B, 8192, 0, 1);
    fields(90, 100);
    for (int r = 0; r < 5; r++) { play(8000 + rn(9000)); fields(30, r & 1 ? 100 : 60); }
    st_stop(0);
    st_stop(2);
    fields(4, 100);
    st_start(1, 50, RING_V, 8192, 1, 0); /* and speech is still known */
    play(40000);
    fields(20, 100);
}
static void part6(void) { /* ring, sounds, ring in one memory */
    const u32 base = BANK + 0x800, len = 4096;
    for (int r = 0; r < 4; r++) {
        st_start(0, 48, base, len, 0, 0);
        fields(50, 100);
        play(9000);
        fields(20, 100);
        st_stop(0);
        play(1500);
        /* a stage: sounds over that memory, among them loops from the same address and with the same end */
        bank_load(r & 1);
        const Snd a = {0, base, 0, len - 100, 0, 1}, b = {0, base, 16, len, 0, 1};
        const Snd c = {1, base, 0, len, 0, 1}, d = {2, base, 0, len, 0, 0};
        const Snd *t[4] = {&a, &b, &c, &d};
        for (int i = 0; i < 24; i++) {
            snd_key((int)rn(40), rn(3) ? t[rn(4)] : &s_snd[3][rn(SNDS)]);
            fields(4 + rn(6), 100);
        }
        all_off();
        play(700);
        memset(&s_st[0], 0, sizeof s_st[0]); /* the model starts afresh: the ring's blocks were other sounds' */
        if (r == 3) { /* and one with the very loop of the ring: nothing tells of a ring any more, it is heard */
            const Snd e = {0, base, 0, len, 0, 1};
            snd_key(7, &e);
            fields(100, 100);
            slot_off(7);
            play(700);
        }
    }
}
static void part7(void) { /* from place to place without a pause */
    for (int v = 0; v < 120; v++) {
        const int p = v % 3 + 4;
        bank_load(v % 5 == 0);
        for (int i = 0; i < 5; i++) { snd_key((int)rn(40), &s_snd[p][rn(SNDS)]); play(400 + rn(2500)); }
        if (v % 2) all_off();
    }
}
/* the ring's very loop as a sound, with nothing else ever in its memory: 64 laps at most, then heard for good */
static void part8(void) {
    st_start(0, 48, RING_A, 1024, 0, 0);
    fields(40, 100);
    st_stop(0);
    memset(&s_st[0], 0, sizeof s_st[0]);
    play(700);
    const Snd e = {0, RING_A, 0, 1024, 0, 1};
    for (int v = 0; v < 8; v++) {
        static s16 b[1024];
        for (u32 i = 0; i < 1024; i++) b[i] = (s16)((s32)rn(3000) - 1500);
        put(RING_A, b, sizeof b);
        if (v == 4) s_late = s_n; /* (19 laps of each visit repeat) */
        snd_key(7, &e);
        play(1024 * 20);
        slot_off(7);
        play(700);
    }
    snd_key(7, &e);
    play(1024);
    for (int l = 0; l < 4; l++) { /* filled anew in four laps running it is a stream; then nothing new comes any more */
        static s16 b[1024];
        for (u32 i = 0; i < 1024; i++) b[i] = (s16)((s32)rn(3000) - 1500);
        put(RING_A, b, sizeof b);
        play(1024);
    }
    if (s_model) memset(s_gain + s_n * 2, 255, 65 * 1024 * 2);
    play(85 * 1024);
}
/* stream k gets new data for exactly so many laps from its key-on on, then none for three */
static void st_laps(int k, u32 laps) {
    Stream *s = &s_st[k];
    for (u32 left = laps * s->len - s->len / 2; left; left -= feed(s, left)) play(FIELD); /* (half a ring lay ready) */
    play(s->at + (laps + 3) * s->len - s_n);
}
static void part9(void) { /* rings left dry */
    st_start(0, 48, RING_A, 8192, 0, 0);
    fields(60, 100);
    play(5 * 44100); /* 27 laps */
    fields(40, 100);
    st_stop(0);
    st_start(2, 49, RING_B, 1024, 0, 1);
    fields(40, 100);
    play(62 * 1024); /* (a ring is forgotten after 64) */
    fields(20, 100);
    st_stop(2);
    play(700);
    for (u32 i = 0; i < 3; i++) { /* a ring of a new shape is known after five laps, one of its shape after two */
        const u32 len = 5120 + i * 1024;
        st_start(1, 50, RING_V, len, 0, 0);
        st_laps(1, KNOWN_LAPS);
        st_stop(1);
        play(700);
        st_start(2, 49, RING_B, len, 0, 1);
        st_laps(2, SHAPE_LAPS);
        st_stop(2);
        play(700);
    }
}
static void part10(void) { /* a minute of stalls of 0.6 s, less than a lap of new data between two */
    st_start(0, 48, RING_A, 8192, 0, 0);
    fields(60, 100);
    for (int r = 0; r < 100; r++) {
        feed(&s_st[0], 2000 + rn(5000));
        play(25000 + rn(3000));
    }
    fields(40, 100);
}
static void part11(void) { /* new data word by word */
    s_words = 1;
    st_start(2, 49, RING_B, 8192, 0, 1);
    fields(80, 100);
    for (int r = 0; r < 3; r++) { play(9000 + rn(9000)); fields(20, 100); }
    s_words = 0; /* a transfer in one piece, then words again */
    fields(20, 100);
    s_words = 1;
    fields(20, 100);
}
static void part12(void) { /* ordinary sounds near the rule */
    static s16 b[2048];
    const Snd loops[3] = {{0, BANK, 0, 2048, 0, 1}, {1, BANK, 0, 4096, 0, 1}, {2, BANK, 0, 8192, 0, 1}};
    for (int l = 0; l < 3; l++) { /* new in the end of one lap and the start of the next, then a lap that only repeats */
        const u32 lap = snd_lap(&loops[l]);
        bank_load(0);
        snd_key(3, &loops[l]);
        play(lap / 2);
        for (int r = 0; r < 9; r++) {
            for (u32 i = 0; i < 2048; i++) b[i] = (s16)((s32)rn(3000) - 1500);
            put(BANK, b, sizeof b);
            play(lap * 3);
        }
        slot_off(3);
        play(700);
    }
    const u32 base = BANK + 0x800, len = 4096;
    st_start(0, 48, base, len, 0, 0);
    fields(50, 100);
    st_stop(0);
    play(700);
    bank_load(0); /* the ring's loop, but another place in the same memory */
    const Snd e = {0, base + 0x400, 0, len, 0, 1};
    snd_key(9, &e);
    play(len * 4);
    slot_off(9);
    play(700);
    for (int r = 0; r < 4; r++) { /* the stream's channel is keyed on for another sound while the stream is mute, and anew */
        st_start(0, 48, RING_A, 8192, 0, 0);
        fields(60, 100);
        play(12000);
        st_stop(0);
        if (r & 1) st_start(0, 48, RING_A, 8192, 0, 0);
        else snd_key(48, &s_snd[0][rn(SNDS)]);
        fields(10, 100);
        if (r & 1) st_stop(0);
        else slot_off(48);
        play(700);
    }
}

static void session(int way, void (*part)(void), int seed) { /* way 0: no mute, 1 in runs, 2 sample by sample */
    if (g_aica_rt) aica_rt_set(0);
    memset(g_aram, 0, ARAM_SIZE);
    aica_reset();
    aica_set_quiet(way == 2 ? 3 : 4);
    for (int c = 0; c < 64; c++) reg((u32)c * 0x80 + 0x14, 31);
    memset(s_st, 0, sizeof s_st);
    memset(s_shape, 0, sizeof s_shape);
    s_n = 0;
    s_to = way == 0 ? s_ref : way == 1 ? s_out : s_out3;
    s_model = way == 0;
    s_words = 0;
    g_rng = 2463534242u + (u32)seed * 7919u + (u32)g_seed * 104729u;
    if (way) aica_rt_set(1);
    if (!way) memset(s_gain, 64, MAX_S * 2);
    banks_make();
    part();
}

static int judge(int p) {
    unsigned long long muted = 0, unasked = 0, heard = 0;
    for (u32 i = 0; i < s_n * 2; i++) {
        const s32 v0 = s_ref[i], v = s_out[i], g = s_gain[i];
        const char *side = i & 1 ? "right" : "left";
        if (v != s_out3[i]) {
            printf("part %d: sample %u %s: the runs give %d, sample by sample %d\n", p, i / 2, side, v, s_out3[i]);
            return 1;
        }
        if (g == 255 || i / 2 < s_late) { unasked++; continue; }
        if (g < 64) muted++;
        if (v0) heard++;
        if (g == 64 && v != v0) {
            printf("part %d: sample %u %s (%.2f s): %d instead of %d where nothing may be muted\n", p, i / 2, side,
                   i / 88200.0, v, v0);
            return 1;
        }
        const s32 d = v - v0 * g / 64; /* (rounded before and after the volume) */
        if (d > 2 || d < -2) {
            printf("part %d: sample %u %s (%.2f s): a stream sounds %d, wanted %d (%d x %d / 64)\n", p, i / 2, side,
                   i / 88200.0, v, v0 * g / 64, v0, g);
            return 1;
        }
    }
    printf("part %d: %.0f s played: heard %.1f s, of old data muted %.2f s, not asked %.2f s\n", p, s_n / 44100.0,
           heard / 44100.0, muted / 44100.0, unasked / 44100.0);
    n_muted += muted; n_unasked += unasked; n_heard += heard;
    return 0;
}

int main(int argc, char **argv) {
    static void (*const parts[])(void) = {part1, part2, part3, part4, part5, part6, part7, part8, part9, part10, part11, part12};
    g_plant = argc > 1 ? atoi(argv[1]) : 0;
    const int only = argc > 2 ? atoi(argv[2]) : 0;
    g_seed = argc > 3 ? atoi(argv[3]) : 0;
    g_aram = calloc(1, ARAM_SIZE + 4);
    s_ref = malloc(MAX_S * 4u); s_out = malloc(MAX_S * 4u); s_out3 = malloc(MAX_S * 4u); s_gain = malloc(MAX_S * 2u);
    if (!g_aram || !s_ref || !s_out || !s_out3 || !s_gain) return 2;
    int bad = 0;
    for (int p = 1; p <= (int)(sizeof parts / sizeof *parts) && !bad; p++) {
        if (only && p != only) continue;
        session(0, parts[p - 1], p);
        const u32 n = s_n;
        s_late = 0;
        session(1, parts[p - 1], p);
        session(2, parts[p - 1], p);
        if (s_n != n) { printf("part %d: the passes differ in length\n", p); return 2; }
        bad = judge(p);
    }
    if (!bad && !only && (n_muted < 88200 * 5 || n_unasked * 20 > n_heard)) {
        printf("FAIL: the parts do not cover what they claim\n");
        return 1;
    }
    if (bad) printf("FAIL: the stream mute%s\n", g_plant ? " (planted fault)" : "");
    else
        printf("OK: %.0f s heard (sides added), every ordinary sound whole; of the streams' old data %.1f s muted, as"
               " modelled\n", n_heard / 44100.0, n_muted / 44100.0);
    return bad;
}

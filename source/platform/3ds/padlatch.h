/* The buttons the game gets: every pad sample since the field before, and each delivered state held long enough
 * for the game to see it (padsample.c feeds it on the console; tests/padlatch_check.c tests this same header on
 * the PC).
 *
 * Why: the main loop used to hand the game one snapshot of the buttons per field, and the game acts on the pad at
 * one poll per picture (two fields in play; docs/ARCHITECTURE.md, "Input"). When a picture takes 50 ms or
 * more, a quick tap, or a quick release between two presses, could begin and end between two snapshots, or reach
 * only the poll the game does not act on, and was lost.
 *
 * Four pieces, plain C, no 3DS header:
 * - the keys the game can get (PADLATCH_KEYS: bits of the system's pad word);
 * - the system's pad ring as samples: the HID module keeps the last 8 pad words in its shared memory with the
 *   index of the newest and the ticks of the last two rounds (libctru's hidScanInput reads only the newest);
 *   padring_samples turns a copy of it into 8 samples, oldest first, each with a stamp that is the same number for
 *   the same sample whoever reads it and whenever, and padsmp_newer takes the ones after a cursor, so the samples
 *   of two readers (the sampler thread's history and the game thread's own read) merge without a gap or a repeat;
 * - the latch: from the samples of a field, what the game gets for that field. All keys at once, bitwise;
 * - hold_passed, the time of a hold (START and SELECT to quit, SELECT for the Menu, a long touch for the HUD).
 *
 * The latch's rule, per key: when a sample shows the level that is not delivered, the delivered level changes at
 * this field, unless it changed at the field before (then at the next one): every delivered level lasts at least
 * two fields, so one of the game's polls sees it. A level that has already gone back (a tap, a short release
 * inside a hold) is still delivered for its two fields, then the key follows the samples again. A level seen in
 * one sample only (under about 8.5 ms) that has already ended within the field's samples is a contact glitch and
 * is ignored; the newest sample always counts. One change is remembered at a time, so presses faster than the
 * game can take merge instead of queueing and the latch never runs behind. Nothing is invented: a level is
 * delivered only when a sample with that level was seen after the one behind the change before. */
#pragma once

#include "core/types.h"

/* A, B, START, the D-pad, R, L, X, Y: bits 0-11 of the pad word without SELECT (bit 2). padsample.c checks it
 * against libctru's KEY_* names. */
#define PADLATCH_KEYS 0x0FFBu
#define PADRING_N 8

/* A copy of the HID shared memory's pad words: words 0-1 (t0, the tick of the round that is being written, which
 * began with entry 0), 2-3 (t1, the tick of the round before), 4 (the index of the entry written last) and the
 * held word of each entry (word 10 + 4 * i). */
typedef struct PadRing {
    s64 t0, t1;
    u32 idx;
    u32 held[PADRING_N];
} PadRing;

typedef struct PadSmp {
    u64 stamp; /* (tick of the entry's round << 3) | entry: increases along the ring, fixed for a sample */
    u32 held;  /* the entry's word & PADLATCH_KEYS */
} PadSmp;

/* The ring's 8 samples, oldest first (entries idx+1 .. 7 of the round before, then 0 .. idx of this one); 0 when the
 * copy is not as documented. */
static inline int padring_samples(const PadRing *r, PadSmp out[PADRING_N]) {
    if (r->idx >= PADRING_N || r->t0 <= 0 || r->t1 < 0 || r->t1 >= r->t0) return 0;
    int k = 0;
    for (u32 i = r->idx + 1; i < PADRING_N; i++, k++) {
        out[k].stamp = ((u64)r->t1 << 3) | i;
        out[k].held = r->held[i] & PADLATCH_KEYS;
    }
    for (u32 i = 0; i <= r->idx; i++, k++) {
        out[k].stamp = ((u64)r->t0 << 3) | i;
        out[k].held = r->held[i] & PADLATCH_KEYS;
    }
    return PADRING_N;
}

/* Appends to held_out the samples of in[0..n) (oldest first) whose stamp is above *cursor, and moves the cursor:
 * every sample is taken once, in order, from whichever source has it first. Returns the number appended. */
static inline int padsmp_newer(u64 *cursor, const PadSmp *in, int n, u32 *held_out) {
    u64 c = *cursor;
    int k = 0;
    for (int i = 0; i < n; i++)
        if (in[i].stamp > c) {
            c = in[i].stamp;
            held_out[k++] = in[i].held;
        }
    *cursor = c;
    return k;
}

typedef struct PadLatch {
    u32 out;           /* what the game gets */
    u32 pend;          /* keys whose delivered level is to change */
    u32 young;         /* keys whose delivered level changed at the last step */
    u32 cur;           /* the newest sample */
    u32 saved_press;   /* presses delivered although the key was up again at the step: a snapshot would have missed */
    u32 saved_release; /* the same for releases */
} PadLatch;

static inline void padlatch_reset(PadLatch *l, u32 level) {
    l->out = l->cur = level & PADLATCH_KEYS;
    l->pend = l->young = 0;
}

static inline u32 padlatch_bits(u32 v) {
    u32 n = 0;
    for (; v; v &= v - 1) n++;
    return n;
}

/* One field: s[0..n) are the samples since the last step, oldest first (n may be 0). Returns the keys the game
 * gets for this field. */
static inline u32 padlatch_step(PadLatch *l, const u32 *s, int n) {
    u32 prev = l->cur, seen1 = 0, seen0 = 0;
    for (int i = 0; i < n; i++) { /* a level in two samples in a row (the last step's newest is the first of a pair) */
        seen1 |= prev & s[i];
        seen0 |= ~prev & ~s[i];
        prev = s[i];
    }
    const u32 cur = prev & PADLATCH_KEYS;
    seen1 |= cur; /* the newest always counts */
    seen0 |= ~cur;
    u32 pend = l->pend | (((l->out & seen0) | (~l->out & seen1)) & PADLATCH_KEYS);
    const u32 flip = pend & ~l->young; /* a level delivered at the last step stays one more */
    l->saved_press += padlatch_bits(flip & ~l->out & ~cur);
    l->saved_release += padlatch_bits(flip & l->out & cur);
    l->out ^= flip;
    l->pend = (pend & ~flip) | (flip & (l->out ^ cur)); /* already back: change again after its two steps */
    l->young = flip;
    l->cur = cur;
    return l->out;
}

/* 1 when a hold that began at t0 has lasted ms, by the console's clock (osGetTime, in ms). That clock now and then
 * steps back a little while the game runs (45 to 72 ms in the logs, about once in three and a half hours). now - t0 is
 * then below zero, and as an unsigned number it would end a hold that has just begun. Compared signed, the hold lasts
 * longer by the step instead. */
static inline int hold_passed(u64 now, u64 t0, u32 ms) { return (s64)(now - t0) >= (s64)ms; }

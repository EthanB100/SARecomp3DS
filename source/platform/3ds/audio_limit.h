/* Output gain and soft limiter of the 3DS audio output (audio.c applies it to
 * the samples aica_pop_audio returns; tests/audio_limit_check.c tests this
 * same header on the host).
 *
 * Why: the AICA mix has the hardware's 12 dB of headroom
 * (aica.c: the 18-bit bus, the output is its top 16 bits), so loud passages
 * no longer clip, but the whole game is 12 dB quieter than before. The gain
 * brings it back up (audio_gain_db, default 6, 0 to 12); the few moments that
 * are louder than the output can hold (Windy Valley's wall break is 3.1 x full
 * scale on the bus, 1.55 x at the output with 6 dB) go through a soft knee
 * instead of a hard clip.
 *
 * The curve is static (no state, no attack or release, so no pumping and no
 * click when it engages): up to the knee (23,197 of 32,767, -3.0 dBFS) the
 * output is the input times the gain, in integers (gain in 14 fraction bits,
 * rounded to nearest, odd-symmetric); above it
 *     out = K + R * t / sqrt(1 + t^2),   K = 23197, R = 32767 - K, t = (|in| - K) / R
 * which has the slope of the straight line at the knee and its derivative
 * continuous there (the second derivative too: C2), falls off smoothly and
 * stays below full scale for any input. Per channel and per sample. The path
 * below the knee (all but a few samples in a thousand at 6 dB) is integer
 * only: a multiply, a shift, a compare, a conditional peak update; only the
 * samples above the knee cost a float conversion, a square root and a
 * division (the VFP's compares and transfers are slow on the ARM11).
 *
 * Output only: nothing here touches emulated state, the AICA mix, the state
 * hashes or SA_WAV. */
#pragma once

#include <math.h>
#include "core/types.h"

#define AL_FS 32767     /* largest output magnitude */
#define AL_KNEE 23197   /* -3 dBFS (23,197.3), rounded down; the curve starts here */
#define AL_BITS 14      /* fraction bits of the gain */
#define AL_MAX_DB 12    /* the gain's largest value: 3.98 x 32,768 x 2^14 still fits 31 bits */

typedef struct AlLimiter {
    s32 gain_q;  /* 10^(dB/20) * 2^AL_BITS */
    s32 peak;    /* largest |gain * input| since the last reset, in sample units (AL_FS = full scale) */
    u32 limited; /* samples above the knee since the last reset */
} AlLimiter;

static inline void al_init(AlLimiter *l, int gain_db) {
    if (gain_db < 0) gain_db = 0;
    if (gain_db > AL_MAX_DB) gain_db = AL_MAX_DB;
    l->gain_q = (s32)(powf(10.0f, (float)gain_db / 20.0f) * (float)(1 << AL_BITS) + 0.5f);
    l->peak = 0;
    l->limited = 0;
}

/* The curve above the knee: the output magnitude for the magnitude v > AL_KNEE (sample units after the gain), below AL_FS. */
static inline float al_curve(float v) {
    const float range = (float)(AL_FS - AL_KNEE);
    float t = (v - (float)AL_KNEE) * (1.0f / range);
    return (float)AL_KNEE + range * (t / sqrtf(1.0f + t * t));
}

/* One sample: s (any 16-bit value) through the gain and the curve. gq: the gain; peak, limited: the statistics
 * (by pointer so that al_process keeps them in registers). */
static inline s32 al_one(s32 s, s32 gq, s32 *peak, u32 *limited) {
    s32 a = s < 0 ? -s : s;
    a = (a * gq + (1 << (AL_BITS - 1))) >> AL_BITS; /* |s| <= 32768, gq < 2^16: below 2^31 */
    if (a > *peak) *peak = a;
    if (a > AL_KNEE) {
        (*limited)++;
        a = (s32)(al_curve((float)a) + 0.5f);
        if (a > AL_FS) a = AL_FS;
    }
    return s < 0 ? -a : a;
}

static inline s16 al_sample(AlLimiter *l, s16 s) { return (s16)al_one(s, l->gain_q, &l->peak, &l->limited); }

/* buf: n stereo frames, interleaved, in place */
static inline void al_process(AlLimiter *l, s16 *buf, u32 n) {
    const s32 gq = l->gain_q;
    s32 peak = l->peak;
    u32 limited = l->limited;
    for (u32 i = 0, m = n * 2; i < m; i++) buf[i] = (s16)al_one(buf[i], gq, &peak, &limited);
    l->peak = peak;
    l->limited = limited;
}

/* Queue control for the 3DS audio output (audio.c drives it, ndsp plays).
 *
 * The AICA produces each emulated field's samples (735.7 at 59.94 fields/s)
 * when the field is emulated; ndsp plays them on the DSP's clock. The two
 * agree only at exactly full speed. Before this, every field went straight to
 * the DSP: about one field (17-33 ms) was queued, so one late frame ran it dry,
 * and a few percent of slowdown (Emerald Coast at 90-95%) left a gap after
 * every field, a 55 Hz buzz. This code sits in between:
 *
 *  - Target depth (default 90 ms) of queued samples, held by rate control:
 *    the channel's playback rate follows the depth (PI controller on the
 *    filtered depth error; at most stretch slower, default 1%, and
 *    stretch_up faster, 0.5%), so a percent of slowdown plays slightly
 *    slower instead of running the queue dry (like RetroArch's dynamic rate
 *    control). ndsp's interpolator does the resampling (ndspChnSetRate), so
 *    it costs no CPU. At steady full speed the rate stays within about 0.1%
 *    of 1 (the depth is measured as of the frame's start, see ac_pump).
 *  - A stall (one frame far longer than the rest: a 55 ms
 *    checkpoint hash, a load) empties that much of the queue at once while
 *    the game is at full speed before and after. The depth the controller
 *    holds drops with it and climbs back at slew (0.5% of real time): the
 *    queue is rebuilt over up to 11 s at 0.5-0.7% slower, instead of
 *    within a second at up to 3.7% slower (65 cents, the first version).
 *    Only a gradual fall (the game slower than real time) is taken back
 *    like slowness (up to the whole stretch), and so is the part of a stall
 *    that would put the held depth less than 5 ms above the soft-underrun
 *    threshold.
 *  - Stalls that recur (less than recur_s, 12 s, apart) are slowness: each
 *    raises the target like an underrun, and its loss is taken back like
 *    slowness unless the previous stall's loss came back by itself within
 *    catchup_s (0.5 s: the frame limiter caught up). Without this, stalls
 *    2-3 s apart while the game was a little slow walked the held depth
 *    down to that floor and the next long frame cut the sound.
 *  - When the queue would run dry anyway (slower than 1 - stretch for a
 *    while), the stream ends with a short fade (6 ms), refills to the target
 *    and resumes with a fade-in: a soft gap instead of a click per field.
 *    Underruns less than 3 s apart raise the target (x1.5, up to max_ms,
 *    160): fewer, longer gaps while the game stays slow. After 5 s without
 *    one it drifts back down and the rate control drains the excess. A frame
 *    longer than the queue (a load) still cuts the sound; it then refills
 *    and fades in.
 *  - The >= 50% speed gate of main.c (only with audio_gate=1; by default the sound always plays,
 *    and loads, menus and the 50% gate no longer close it; a long frame still cuts it): when it closes, the last field
 *    mixed ends the stream with a fade; when it opens, the queue fills to the
 *    target before playback starts with a fade-in.
 *  - Loads (reported as music that stutters at every
 *    section load, runs fast to compensate, then balances). A load
 *    starts with two long frames (140-220 ms, then 670-870 ms) while
 *    the gate is still open (it closes after a whole second below 50%), and
 *    the game is uneven for 10-15 s after it opens again (streaming: 50-70 ms
 *    frames every second, frames of seconds). Before, the sound was cut by
 *    the first long frame, restarted a blip later and cut by the next one;
 *    the target went back to 90 ms at every new stream and was raised again
 *    by the first stalls; the queue came back from every fill up to a field
 *    and a chunk above the target and the rate sat at the speed-up limit for
 *    seconds to drain it; the rate swung over the whole 1.5% range every
 *    second. Now:
 *      * Calm before a restart: after a cut (a frame longer than the queue)
 *        the sound stays off until calm_s (0.4 s) have passed without a frame
 *        longer than long_ms (80 ms), so a load is one cut and one fade-in
 *        (60 ms), not cut, blip, cut. What is pulled meanwhile is trimmed to
 *        the target (the music is ahead of the picture after a stall anyway).
 *        A refill after a soft underrun and a gate opening do not wait.
 *      * Every start (also after a soft underrun) trims what is pending to the
 *        target exactly, so the rate control does not begin with an error.
 *      * A stream that starts after the gate was closed takes resume_ms (135
 *        ms) as its target and holds it for hold_s (12 s): no decay, and
 *        stalls do not raise it (underruns still do). The clocks of the
 *        underrun and stall rules run while the stream is stopped, so a load
 *        does not make the underruns before and after it look like a series.
 *      * The pitch moves smoothly: the playback rate changes by at most
 *        rate_slew (0.3) x stretch per second (0.3%/s at 1%), and the held
 *        depth falls toward a lowered target at ref_slew (0.25% of real time)
 *        instead of the whole excess showing up as an error.
 *
 * Nothing here touches emulated state: it only decides when and at what rate
 * the samples aica_pop_audio returns are played.
 *
 * No 3DS calls in here: tools/research/audio_sim.c runs this same code on the host
 * against a model of the DSP queue, fed with a replay's AICA output and a
 * session's frame timing (see docs/design/sound.md, "Audio output (3DS)"). */
#pragma once

#include "core/types.h"

#define AC_CHUNKS 32    /* wave buffers (a power of two) */
#define AC_CHUNK 1024   /* stereo sample frames per wave buffer */
#define AC_HZ 44100.0f  /* AICA output rate */

typedef struct AcCfg {
    float target_ms;  /* queue depth the rate control holds */
    float max_ms;     /* ceiling of the raised target */
    float stretch;    /* largest playback-rate drop: 0.03 = 3% slower; 0 = fixed rate */
    float stretch_up; /* largest rise (draining extra depth only) */
    float low_ms;     /* a queue below max(low_ms, low_pumps average pump intervals) */
    float low_pumps;  /*   after a pump ends with a fade */
    float fade_ms;    /* fade-out and fade-in length */
    float kp, ki;     /* rate = 1 + kp*e + ki*integral(e dt), e = (depth - ref)/target (filtered) */
    float unwind;     /* ki factor while e and the integral differ in sign */
    float tau_s;      /* time constant of the depth filter */
    float step_ms;    /* a stall: the frame-start depth falls by more than this in one pump */
    float slew;       /* after a stall the held depth climbs back at this fraction of real time */
    float floor_ms;   /*   and stays at least this far above the soft-underrun threshold */
    float recur_s;    /* a stall less than this after the previous one recurs: raises the target, */
    float catchup_s;  /*   its loss is slowness unless the previous loss came back within this */
    float resume_ms;  /* target of a stream that starts after the gate closed (a load, a menu) */
    float hold_s;     /*   held for this long: no decay, no raise by stalls (the game is uneven after a load) */
    float rate_slew;  /* the playback rate moves at most this fraction of stretch per second (0.3: 0.3%/s at 1%; 0 = free) */
    float ref_slew;   /* the held depth falls toward a lower target at this fraction of real time (0 = at once) */
    float long_ms;    /* a frame longer than this is a stall storm's: the sound waits for calm_s without one */
    float calm_s;     /*   before it starts again after a cut (0 = no waiting; a gate opening never waits) */
    float fade_in_ms; /* the fade-in of a start after a cut or a gate opening (a refill after a soft underrun: fade_ms) */
} AcCfg;

/* Platform side. Chunks are queued in ring order and finish in that order. */
typedef struct AcOps {
    void *u;
    u32 (*pop)(void *u, s16 *out, u32 max);           /* produced samples (aica_pop_audio) */
    void (*submit)(void *u, int i, s16 *data, u32 n); /* queue chunk i on the DSP */
    int (*done)(void *u, int i);                      /* queued chunk i has been played */
    u32 (*played)(void *u, int i);                    /* frames of chunk i (the oldest queued) played so far */
    void (*rate)(void *u, float ratio);               /* playback rate AC_HZ * ratio */
} AcOps;

typedef struct AcStats {
    u32 pumps, hard, soft, restarts, raised, drops, steps; /* steps: stalls */
    u32 recur, kept;                           /* stalls that recurred; of them, losses rebuilt as slowness */
    u64 in, out, dropped, discarded;           /* sample frames */
    float ratio_min, ratio_max;                /* while playing */
    float depth_min_ms, depth_max_ms;          /* after each pump while playing */
    double play_s, dev_s;                      /* seconds playing, integral of |rate - 1| dt */
} AcStats;

enum { AC_STOPPED, AC_FILL, AC_PLAY };

typedef struct AudCtl {
    AcCfg cfg;
    AcOps ops;
    s16 *data[AC_CHUNKS];
    u32 n[AC_CHUNKS];
    int head, nq, np;      /* ring: nq queued chunks from head, then np pending ones (filled, not queued yet) */
    int state;
    u32 depth;             /* frames queued + pending after the last pump */
    float e, integ, ratio, ratio_set, target_ms, dt_avg, since_under;
    float ref, fs_prev;    /* depth held by the rate control, previous frame-start depth (frames) */
    int fs_ok;             /* fs_prev is from the previous pump of this stream */
    float since_stall, stall_fs; /* seconds since the last stall, frame-start depth before it */
    float hold;            /* seconds left of the hold after a resume */
    float since_long;      /* seconds since the last frame longer than long_ms */
    int fill_calm;         /* the fill waits for calm_s without a long frame (after a cut) */
    int fill_long;         /* the fill ends with the long fade-in (after a cut, a gate opening) */
    int stall_lost;        /* the last stall's loss has not come back by itself (yet) */
    AcStats st;
} AudCtl;

void ac_defaults(AcCfg *c);
/* mem: AC_CHUNKS * AC_CHUNK stereo frames the DSP can read (linear memory on the 3DS) */
void ac_init(AudCtl *a, const AcCfg *cfg, const AcOps *ops, s16 *mem);
/* Once per emulated field. play: the speed gate; dt: wall seconds since the
 * previous call; lead: wall seconds since this field's frame started. */
void ac_pump(AudCtl *a, int play, float dt, float lead);
void ac_stats(AudCtl *a, AcStats *s, int reset);

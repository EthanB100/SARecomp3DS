#pragma once

#include "core/types.h"

/* AICA sound chip: 64 channels, timers, SH-4/ARM interrupt controllers and
 * the ARM7 sound CPU. Runs at 44.1 kHz; aica_run() is called with SH-4 cycles. */

void aica_reset(void);
/* Override the RTC start (seconds since 1950) for reproducible runs. */
void aica_set_rtc_base(u32 base);
u32 aica_get_rtc_base(void);
void aica_run(u32 sh4_cycles);

/* Second-core mode. The SH-4 thread calls aica_post() once per line (it runs
 * aica_run directly unless threaded) and aica_sync() before it touches AICA
 * registers, sound RAM or the AICA state in any other way; a worker thread
 * runs aica_worker(), which returns after aica_stop_worker(). idle (may be
 * NULL) is called now and then while there is nothing to do. */
extern int g_aica_threaded;
extern u64 g_aica_worker_ticks; /* worker busy time in g_prof_clock ticks */
extern u32 g_aica_syncs, g_aica_sync_waits; /* aica_sync calls while threaded / those that had to wait */
void aica_post(u32 sh4_cycles);
void aica_sync_slow(void);
/* SH-4 store to sound RAM (offset within the 2 MB): queued for the worker in
 * threaded mode (no wait), applied directly otherwise. */
void aica_aram_write(u32 off, u32 v, int size);
/* The real-time sound clock (below) exists in the 3DS apps and the host runner; the exact engine's 3DS builds,
 * no longer made, compiled none of it. */
#if defined(SA_FAST_BUILD) || !defined(__3DS__)
#define AICA_RT 1
extern int g_aica_rt;
static inline void aica_sync(void) { if (g_aica_threaded | g_aica_rt) aica_sync_slow(); }
#else
#define AICA_RT 0
static inline void aica_sync(void) { if (g_aica_threaded) aica_sync_slow(); }
#endif
/* The AICA DMA's main RAM -> sound RAM transfer in one piece (the 3DS apps and the host
 * runner, like the real-time clock): n bytes from src to sound RAM offset off, both 4-aligned, n a multiple of 4,
 * off + n within sound RAM. What the transfer's n / 4 word stores (aica_aram_write) would do, in the same place of the
 * order of the SH-4's sound accesses: single-threaded at once; with the worker (either clock) one queue operation
 * whose bytes are copied now into a payload ring, applied by whoever applies the queue (the worker, or the holder of
 * the real-time clock's sound side), with the same side effects (ARM7 wake, its code check, the stream mute's marks,
 * the host's stream check). With the real-time clock this also removes the DMA's hold of the sound side, i.e. the wait
 * for the producer's chunk. Returns 0 (nothing done) when it cannot take the transfer: the caller stores word by word.
 * Switch: g_aica_bulk (config aica_bulk, host SA_AICA_BULK=0 turns it off). */
#if defined(SA_FAST_BUILD) || !defined(__3DS__)
#define AICA_BULK 1
extern int g_aica_bulk;
extern u32 g_aica_bulk_n, g_aica_bulk_fall; /* transfers taken whole / not taken (the word stores) */
extern u64 g_aica_bulk_bytes;
int aica_aram_write_bulk(u32 off, const u8 *src, u32 n);
#else
#define AICA_BULK 0
#endif
void aica_worker(void (*idle)(void));
void aica_set_threaded(int on); /* with the worker already running */
void aica_stop_worker(void);    /* back to single-threaded; the worker returns */
/* Optional platform hooks (set before the worker starts; any may be NULL):
 * park blocks the idle worker until kick is called (a kick that comes first
 * must not be lost, e.g. a one-shot event; it may also return early, after a
 * timeout: the worker looks at the queue again); wait is called now and then while
 * the SH-4 thread waits for the worker (yield, so a worker on the same core
 * can run). They change timing only, never the result. */
void aica_set_hooks(void (*park)(void), void (*kick)(void), void (*wait)(void));
void aica_kick(void); /* wake a parked worker (end of frame) */
void aica_debug_queue(u32 *w, u32 *r, u32 *parked);
/* The worker for a hang report (any thread): operations posted and done (equal and parked: idle, waiting
 * for work; q_r moving: running; q_r still with q_w ahead: stuck in an operation), its state (AW_*) and
 * counters. */
enum { AW_NONE, AW_RUN, AW_PARKED, AW_EXITED };
typedef struct AicaWorkerDiag { u32 q_w, q_r, parked, state, threaded, quit, naps, kicks; } AicaWorkerDiag;
void aica_worker_diag(AicaWorkerDiag *d);
/* Exactly timed waits of the SH-4 thread (g_prof_clock ticks; also added to
 * g_prof_exact): aica_sync for the worker, a full queue (all / in aica_post). */
extern u64 g_aica_wait_ticks, g_aica_qfull_ticks, g_aica_qfull_post_ticks;
extern u32 g_aica_qfull, g_aica_qmax, g_aica_naps, g_aica_kicks, g_aica_ring_drops;
#ifdef SA_HWTEST
/* The hardware test's histogram of those waits (the 3DS platform's swait: line): called after each timed wait of
 * the SH-4 thread with its kind and length in g_prof_clock ticks, when set and g_prof_clock is. Logging only. */
enum { AICA_WAIT_SYNC, AICA_WAIT_HOLD, AICA_WAIT_QFULL, AICA_WAIT_KINDS };
extern void (*g_aica_wait_note)(u32 kind, u64 ticks);
#endif

/* Load a Manatee-style "SDRV" sound driver image into wave RAM at 0 and start
 * the ARM7 (the 32-byte header is skipped). Returns 0 if it is not a driver. */
int aica_load_driver(const u8 *data, u32 size);

/* The player's kept choice of Sound Output (dc_hw.h dc_set_sound_output): with 1 the driver's start leaves the chip in
 * mono, as the game's own order would have. Before the first aica_run / aica_rt_produce; aica_reset takes it back. */
void aica_start_mono(int on);

/* Mixed output, 44.1 kHz interleaved stereo. Returns frames copied. */
u32 aica_pop_audio(s16 *out, u32 max_frames);
/* 0 = skip mixing (channels still advance, so the game sees the same state).
 * Ignored while g_state_extra is set: state logs hash the mixed output. */
extern int g_aica_mix;

typedef struct AicaStats {
    u64 samples;
    u64 arm_instructions;
    u32 key_ons;
    u32 active_channels;
    u64 channel_samples;   /* sum of active channels over all samples */
    u32 sh4_irqs;
    u32 late_irqs;         /* SH-4 interrupts raised on the worker (taken one line late) */
    u64 quiet_samples;     /* of channel_samples: channels stepped quietly (they added nothing; aica_set_quiet) */
    u64 lazy_samples;      /* of quiet_samples: ADPCM channels the envelope silenced, stepped without decoding */
    u64 lazy_decoded;      /* nibbles their owed decoding took when it was paid (aica.c lz_pay) */
    u64 runs;              /* mode 4: stretches the channels were mixed in (channel_samples / runs: their length) */
} AicaStats;
const AicaStats *aica_stats(void);
/* The mixer's shortcuts for channels nobody can hear (docs/design/sound.md "Channels nobody can hear"): 0 off (every
 * channel takes the full step), 1 the quiet step, 2 also the ADPCM peek reused, 3 also the lazy step for ADPCM
 * channels the listener's envelope silenced, 4 also the real-time clock's runs (every channel many samples in one go:
 * the default). Every mode gives the same output samples and chip state;
 * the switch is for A/B measurements. The host reads SA_AICA_QUIET at aica_reset. Call it on the thread that owns the
 * sound side, or with the worker stopped. */
void aica_set_quiet(int mode);
int aica_get_quiet(void);
/* Hash of the AICA/ARM7 state and the mixed output so far (dc_extra_hash). */
u32 aica_state_hash(void);
#if !defined(__3DS__) || defined(SA_STATELOG)
u32 aica_line_hash(void); /* the same words by the state lines' hash (core/hw/statehash.h), of the last aica_state_hash */
#endif

#ifndef __3DS__
/* Host: the streamed-sound check (aica.c, SA_STREAMCHECK=1): stale = a ring block played again without new data */
typedef struct AicaStreamStats { u64 stale, entries; u32 min_age, stale_off; } AicaStreamStats;
extern int g_aica_stream_check;
extern AicaStreamStats g_aica_stream;
void aica_stream_report(void (*out)(const char *line));
#endif

#if AICA_RT
/* ---- the real-time sound clock (fast engine, config audio_clock=real; docs/design/fast-runtime.md "The real-time sound clock")
 *
 * As on a Dreamcast, whose sound chip has its own clock: the sound side (ARM7 + AICA) runs by wall time, driven by a
 * producer that keeps the audio output queue at its depth (the 3DS sound worker on its own core; the host runner's
 * simulation on the SH-4 thread, SA_AUDIO_CLOCK=real). The SH-4 posts no time to it (aica_post only keeps the RTC's
 * emulated sample clock and counts the beat) and never waits for it:
 *  - its stores to sound RAM go into the worker's queue in program order (no wait);
 *  - its reads of the driver's mailbox and status window (sound RAM 0x13000-0x13FFF: nearly all of the SH-4's sound
 *    reads, docs/design/native-sets.md) come from the window's copy the producer publishes after every chunk of samples
 *    (a consistent state between two samples), overlaid with the SH-4's own stores the copy does not contain yet;
 *  - every other access (AICA registers, other sound RAM reads, the AICA DMA) holds the sound side for itself: it
 *    waits for the producer's chunk to end (at most RT_CHUNK samples), applies the queued stores and then works on
 *    the current state directly. mem_phys_ptr gives no pointer into sound RAM in this mode (callers copy word by word).
 *  - The producer's AICA -> SH-4 interrupt requests are taken at aica_post, i.e. where the fast runtime lets time
 *    pass (SA enables none).
 * Not replayable: what the game reads of the sound side depends on wall time. */
void aica_rt_set(int on);         /* SH-4 thread, between fields, the producer not running (switches the clock) */
u32 aica_rt_produce(u32 n);       /* producer: run n samples now (in chunks, publishing the window after each) */
void aica_rt_service(void);       /* producer while it holds the clock: apply the SH-4's queued stores */
int aica_rt_quit(void);           /* the worker's loop should return (aica_stop_worker) */
u32 aica_rt_beat(void);           /* the SH-4's progress: aica_post calls (any thread) */
u32 aica_rt_aram_read(u32 off, int size); /* mem.c: an SH-4 read of sound RAM */
void aica_rt_hold(void);          /* SH-4 thread: the sound side for itself (nests) */
void aica_rt_release(void);
/* host simulation: called by aica_post in this mode with the SH-4's cycles (the producer runs there) */
extern void (*g_aica_rt_tick)(u32 sh4_cycles);
typedef struct AicaRtStats {
    u64 win_reads, win_own;       /* window reads; of them from the SH-4's own pending stores */
    u64 other_reads, reg_access;  /* sound RAM reads outside the window, register accesses (each a hold) */
    u64 holds, hold_waits, hold_wait_ticks; /* SH-4 holds, those that waited for the producer, their time */
    u64 chunks, samples, ops, qfull; /* producer chunks and samples, stores applied, queue-full drains */
    u64 stale_entries;               /* the stream mute (aica.c): a channel entered ring data the SH-4 had not refilled */
} AicaRtStats;
extern AicaRtStats g_aica_rt_stats;
/* The producer loop (3DS worker, host threaded test): keeps the output at target frames by wall time; holds the
 * clock (after a fade-out) when the SH-4 has not posted for hold_us, and starts again with a fade-in. */
/* put flags: START fade in quickly, END fade out, RESUME fade in slowly (the first piece, after a hold) */
enum { AICA_RT_PUT_START = 1, AICA_RT_PUT_END = 2, AICA_RT_PUT_RESUME = 4 };
typedef struct AicaRtOut {
    u32 (*depth)(void);                          /* frames queued at the output, not played yet */
    void (*put)(s16 *buf, u32 n, int flags);     /* n frames to play (AICA_RT_PUT_*: fade in / out) */
    void (*idle)(void);                          /* nothing to do: sleep a little (about 1 ms) */
    u64 (*now_us)(void);
    /* optional (NULL: not measured; the host's simulation): a raw tick counter (only differences are used) and its
     * ticks per ms, to time the producer's pieces (the time the sound side is held, AicaRtWorkerStats busy_ticks) */
    u32 (*ticks)(void);
    u32 ticks_per_ms;
} AicaRtOut;
/* The worker's counters (only grow; the reader takes differences), except piece_max_ticks: the longest piece since
 * the reader last took it (__atomic_exchange_n with 0). Pieces are timed only when the output has a tick counter;
 * busy_ticks is the wall time inside pieces (time off the core inside a piece counts); a stall is a piece over 3 ms
 * (the worker lost its core, or the piece's own work was that long), stall_ticks the stalls' time. */
typedef struct AicaRtWorkerStats {
    u32 holds, starts, puts;
    u64 frames;
    u32 busy_ticks, stalls, piece_max_ticks, stall_ticks;
} AicaRtWorkerStats;
extern AicaRtWorkerStats g_aica_rt_wstats;
void aica_rt_worker(const AicaRtOut *o, u32 target_frames, u32 chunk_frames, u32 hold_us);
#endif

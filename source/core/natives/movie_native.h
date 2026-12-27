/* Native movie decoding for the fast engine.
 *
 * Compiled where the fast runtime is (FAST_RT: the 3DS apps and the host runner); -DMOVIE_NATIVE compiles it
 * in a build without the fast runtime too.
 *
 * The hook is CRI MPV's picture-decode call 0x8CED7F2C (MOVIE.BIN): r4 the MPV handle, r5 the stream
 * descriptor {pointer to the first slice, bytes}, r6 where it stores the bytes it consumed, r7 the
 * output descriptor ([8] the output buffer: the picture as 384-byte TA YUV420 macroblocks, [9] the
 * picture info). SFD parsed the headers into the handle before the call; its caller is SFD's video
 * module (call 0x8CED2AEC, return 0x8CED2AF0); dropped pictures go through 0x8CED801C instead.
 * The decoder is pl_mpeg adapted to Sofdec's rounding (pl_mpeg_sa.h).
 *
 * g_movie_native (MN_*): -1 auto (sync in fast mode, the game's decoder otherwise), 0 the game's decoder,
 * 1 shadow (host: the game decodes, every picture compared), 2 sync (decoded inside the call), 3 ahead
 * (decoded on a worker thread; finished before the CH2 DMA reads the buffer), 4 deferred (host test:
 * decoded only at the fences, the buffer poisoned until then). In sync, ahead and deferred the guest sees
 * the same state: the picture lands before anything reads it. */
#ifndef MOVIE_NATIVE_H
#define MOVIE_NATIVE_H
#include "core/recomp.h"
#include "core/fast/fast.h"

#if FAST_RT || defined(MOVIE_NATIVE)
#define MOVIE_NATIVE_ON 1
#else
#define MOVIE_NATIVE_ON 0
#endif

#if MOVIE_NATIVE_ON
enum { MN_OFF = 0, MN_SHADOW = 1, MN_SYNC = 2, MN_AHEAD = 3, MN_DEFERRED = 4 };
extern int g_movie_native;
extern u64 (*g_mn_clock_us)(void);  /* platform: a microsecond clock for the cost figures */
int movie_native_lookup(u32 pc, RecompFront *fe);
int movie_native_interp(Sh4 *c);  /* the interpreter at 0x8CED7F2C: 1 if it ran the call (or a step of it) */
void movie_native_report(void);
u32 movie_native_pictures(void);  /* pictures the game has asked for so far, by this decoder or the game's own */

/* ahead: the platform's worker thread runs mn_worker_run() whenever kick() wakes it; wait() is how a
 * fence waits (sleep or yield briefly, 0.2 ms on the 3DS). Without them, ahead decodes inline.
 * The emulation does not depend on the worker for a picture it has not begun: after 100 waits the fence decodes it itself
 * and calls kick() again if more are queued (movie_native.c mn_wait_done). One that the worker has begun is waited for. */
void movie_native_set_worker(void (*kick)(void), void (*wait)(void));
/* For a hang report: pictures queued, finished and begun since the start, and those that the emulation thread decoded
 * because the worker had not begun them in time. begun ahead of done: one is being decoded. Any thread may ask. */
void movie_native_queue(u32 *queued, u32 *done, u32 *begun, u32 *helped);
/* ahead: the platform's hint that the worker is wanted (the 3DS raises the app's core-1 CPU-time limit only while a
 * movie plays). busy(1, field) runs on the SH-4 thread just before the first picture job of a movie is queued;
 * busy(0, field) at a field end once no job has been queued for MN_IDLE_FIELDS fields (the worker's queue is empty
 * by then). `field` counts movie_native_field_end calls. No effect on the emulation (nothing is hashed); without
 * a hook nothing happens. */
#define MN_IDLE_FIELDS 120
void movie_native_set_busy_hook(void (*busy)(int on, u32 field));
void mn_worker_run(void);
/* Fences: before a read of the output buffers (the CH2 DMA), before every state hash, at each field end. */
void movie_native_fence_range(u32 a, u32 n);
void movie_native_fence_all(void);
void movie_native_field_end(void);
/* The scene skip's stop fence (core/game/sceneskip.h): on = 1 just before a movie stop is written (live or replayed):
 * every queued picture lands, and in ahead or deferred mode each later one is waited for in its call until on = 0,
 * which the skip module gives once the movie has gone. The guest sees the same state in every mode (nothing of it is
 * hashed). */
void movie_native_stop_fence(int on);
typedef struct { u64 pictures, drops, fallbacks, failures, fence_waits, fence_us, worker_us; } MnRunStats;

/* The native decoder on its own (also used by the console movie bench) */
typedef struct MnDec MnDec;
MnDec *mn_create(void);
void mn_destroy(MnDec *d);
/* Decode the one picture that starts in [p, p + n) (sequence / GOP headers before it are parsed).
 * Returns the bytes consumed up to the start code that follows its last slice, or -1 (no picture).
 * *type: 1 I, 2 P, 3 B; the picture (decode order) stays valid until the next call. */
int mn_decode_picture(MnDec *d, const u8 *p, u32 n, int *type, int *tref);
/* The hook's form: the game parsed the headers; p is the first slice start code. mc2: the movie library's
 * second motion-compensation mode (the story movies; the handle's word at +0x184 is 0 for them, 1 for the boot
 * movies; pl_mpeg_sa.h). */
typedef struct { int type, tref, fwd_full, fwd_r, bwd_full, bwd_r, mc2; } MnPicParams;
int mn_sequence(MnDec *d, const u8 *p, u32 n);   /* a sequence header at p */
int mn_decode_slices(MnDec *d, const u8 *p, u32 n, const MnPicParams *pp);

/* Console movie bench: an MPEG-PS file's video stream (0xE0) as one elementary stream (malloc'd), and
 * every picture of it decoded and converted as the app would (timed with clk, microseconds). */
int mn_demux_video(const u8 *ps, u32 n, u8 **es, u32 *es_len);
#define MNB_MAX 2048
typedef struct { u32 n; u8 type[MNB_MAX]; u32 dec_us[MNB_MAX], conv_us[MNB_MAX]; } MnBenchRes;
u32 mn_bench_es(const u8 *es, u32 n, u32 max_pics, u64 (*clk)(void), MnBenchRes *r);
int mn_bench_load(const char *dir, const char *name, u32 max_bytes, u8 **es, u32 *es_len);
void mn_bench_log(const char *what, const MnBenchRes *r, int per_pic);
/* The last decoded picture as 384-byte TA YUV420 macroblocks in raster order (U, V, Y0-Y3 8x8). */
void mn_pack_mb(MnDec *d, u8 *dst);
#endif
#endif

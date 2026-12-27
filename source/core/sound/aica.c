/* AICA sound chip model.
 *
 * Register file at SH-4 0x00700000 / ARM 0x800000 (16-bit registers on a
 * 32-bit stride): 64 channel slots of 0x80 bytes, common registers at 0x2800,
 * ARM control at 0x2C00/0x2D00. Implemented: key on/off, PCM16 / PCM8 / ADPCM
 * playback with loops, pitch (OCT/FNS) with linear interpolation, a simple
 * release envelope, the slot
 * monitor (MSLC -> CA, LP, SGC, EG), timers A-C, the ARM (SCIEB/SCIPD/SCIRE,
 * SCILV0-2) and SH-4 (MCIEB/MCIPD/MCIRE) interrupt controllers, ARMRST,
 * and a stereo mix using TL, DISDL and DIPAN with their dB laws on an 18-bit
 * bus whose top 16 bits are the output (12 dB of headroom). The attack and
 * decay phases of the amplitude envelope shape only what is heard (the
 * listener's envelope, "env" below): the chip state the guest reads keeps
 * the old model. Not implemented: the DSP, effect sends, LFO, filter
 * envelope, LPSLNK. */
#include "core/sound/aica.h"
#include "core/sound/arm7.h"
#include "core/hw/dc_hw.h"
#include "core/hw/mem.h"

#include <stdlib.h>
#include <time.h>

/* ARM7 instructions per 44.1 kHz sample (~5.6 MIPS). A guess, not a hardware
 * measurement; it sets, among other things, how far apart the driver keys the
 * voices of one note-on burst (about 3,400 instructions per voice: 26-30
 * samples at 128). -DARM_PER_SAMPLE=n builds a runner with another speed for
 * experiments (state-changing: replays need not match). */
#ifndef ARM_PER_SAMPLE
#define ARM_PER_SAMPLE 128
#endif
#define SH4_HZ 200000000u

static u8 g_regs[0x8000] __attribute__((aligned(4)));

typedef struct Chan {
    int active;
    u32 pos, frac;              /* sample index, 16-bit fraction */
    s32 adpcm_s, adpcm_step;    /* ADPCM predictor */
    s32 loop_s, loop_step;      /* predictor saved at the loop start */
    int loop_saved;
    s32 last;                   /* last decoded sample (ADPCM) */
    u32 eg;                     /* attenuation, 0 .. EG_MAX */
    int sgc;                    /* 0 attack, 1 decay1, 2 decay2, 3 release */
    int lp;
    s32 nx;                     /* the next sample, for the interpolation (derived: not hashed) */
    int nx_ok;                  /* nx is valid for the current pos */
    /* The ADPCM peek's predictor after the peeked nibble (g_aica_quiet >= 2; derived: not hashed): the advance takes
     * it for its first nibble instead of decoding that nibble again. Valid only while the position stands (cleared
     * by every advance and at key-on); the nibble is compared too. */
    s32 pk_s, pk_st;
    u32 pk_nib;
    int pk_ok;
} Chan;

/* The quiet step (docs/design/sound.md "Channels nobody can hear"): 0 every channel takes the full step,
 * 1 a channel that adds nothing to this sample takes the quiet step (A), 2 also the ADPCM peek on locals,
 * its result reused by the advance (C), 3 also no decoding for envelope-silenced ADPCM channels, paid when it could
 * matter (B, the lazy step), 4 also the runs of the real-time clock (each channel many samples in one go: "the runs"
 * below, which has one exception). Every mode gives the same output samples and chip state (aica_state_hash). Set
 * with aica_set_quiet (host: SA_AICA_QUIET at aica_reset); AICA_DEBUG builds keep 0 (their logs read every channel's
 * output). */
#ifdef AICA_DEBUG
#define AICA_QUIET_DEFAULT 0
#else
#define AICA_QUIET_DEFAULT 4
#endif
#define AICA_QUIET_MAX 4
static int g_aica_quiet = AICA_QUIET_DEFAULT;
/* test builds (tests/aica_quiet_check.c) plant faults through this; 0 everywhere else */
#ifndef AICA_PLANT
#define AICA_PLANT(n) 0
#endif

#define EG_MAX (0x3FFu << 12)

static Chan g_ch[64];
static u64 g_active;          /* bit per playing channel */
static u32 g_scipd, g_mcipd;
static u32 g_timer_acc[3];
/* The sample clock: 44,100 samples per SH4_HZ cycles, exactly. Cycles are
 * counted x441 so that one sample is SAMPLE_UNIT (441 / (SH4_HZ / 100) =
 * 44100 / SH4_HZ); the remainder carries over, whatever the line length
 * (up to 9.7 M cycles per call). The old cycles * 441 / 100 dropped up to
 * 0.99 of a unit per line: 0.9 samples per second with 6,355-cycle lines. */
#define SAMPLE_UNIT (SH4_HZ / 100u)
static u32 g_sample_acc;        /* SH-4 cycles x 441 not yet made into samples */
/* The SH-4 thread's copy of the sample clock (for the RTC, which it reads
 * without waiting): the same arithmetic as aica_run. */
static u32 g_main_acc;
static u64 g_main_samples;
static AicaStats g_stats;
static u32 g_rtc_base; /* RTC at boot; the clock then follows emulated time */
static int g_sh4_irq;

#define AUDIO_RING 16384
static s16 g_ring[AUDIO_RING * 2];
static u32 g_ring_w, g_ring_r;

static inline u32 reg16(u32 off) { u16 v; memcpy(&v, g_regs + off, 2); return v; } /* little-endian host and 3DS */
static inline void set16(u32 off, u32 v) { u16 h = (u16)v; memcpy(g_regs + off, &h, 2); }

/* ---- interrupts ----------------------------------------------------------------- */

static u32 arm_level(void) {
    u32 p = reg16(0x289C) & g_scipd & 0x7FF;
    if (!p) return 0;
    for (u32 b = 0; b < 11; b++) {
        if (p & (1u << b)) {
            u32 bit = 1u << (b > 7 ? 7 : b); /* sources 7-10 share SCILV bit 7 */
            return ((reg16(0x28A8) & bit) ? 1u : 0) | ((reg16(0x28AC) & bit) ? 2u : 0) | ((reg16(0x28B0) & bit) ? 4u : 0);
        }
    }
    return 0;
}

static int g_defer_irq;  /* set while aica_run runs on the worker thread */
static u32 g_irq_req;    /* worker -> SH-4 thread: 1 raise, 2 clear the AICA interrupt */

static void update_irqs(void) {
    arm7_set_fiq(&g_arm, arm_level() != 0);
    int sh4 = (reg16(0x28B4) & g_mcipd & 0x7FF) != 0;
    if (sh4 != g_sh4_irq) {
        g_sh4_irq = sh4;
        if (sh4) g_stats.sh4_irqs++;
        if (g_defer_irq) { /* Holly belongs to the SH-4 thread; it takes this at its next line */
            __atomic_store_n(&g_irq_req, sh4 ? 1u : 2u, __ATOMIC_RELEASE);
            g_stats.late_irqs++;
        } else if (sh4) holly_raise_ext(0x2);
        else holly_clear_ext(0x2);
    }
}

static void irq_raise(u32 bits) {
    if ((g_scipd & bits) == bits && (g_mcipd & bits) == bits) return; /* already pending: nothing changes */
    g_scipd |= bits;
    g_mcipd |= bits;
    update_irqs();
}

/* ---- channels ----------------------------------------------------------------------- */

static inline u32 ch_reg(int c, u32 off) { return reg16((u32)c * 0x80 + off); }

#ifdef AICA_DEBUG
/* Slot log for sound debugging (host: build with -DAICA_DEBUG, run with
 * SA_AICA_DBG=file; it does not change any result). Lines:
 *   K <sample> <slot> <registers 0x00-0x44>    at every key-on
 *   E <sample> <slot>:<rms>/<mean>/<peak>/<reg 00>/<reg 24>/<reg 28> ...
 * every 0.1 s, for each slot's direct-mix contribution (after TL, envelope
 * and DISDL, before pan). Found the Emerald Coast static (LEA 0 slots). */
#include <math.h>
#include <stdio.h>
static FILE *g_dbg;
static double g_dbg_e[64], g_dbg_sum[64], g_dbg_peak[64];
static u32 g_dbg_n;
static void dbg_keyon(int c) {
    if (!g_dbg) return;
    fprintf(g_dbg, "K %llu %d", (unsigned long long)g_stats.samples, c);
    for (u32 o = 0; o < 0x48; o += 4) fprintf(g_dbg, " %04X", ch_reg(c, o));
    fprintf(g_dbg, "\n");
}
static void dbg_level(int c, s32 v) {
    g_dbg_e[c] += (double)v * v;
    g_dbg_sum[c] += v;
    if (fabs((double)v) > g_dbg_peak[c]) g_dbg_peak[c] = fabs((double)v);
}
static void dbg_sample(void) {
    if (!g_dbg || ++g_dbg_n < 4410) return;
    fprintf(g_dbg, "E %llu", (unsigned long long)g_stats.samples);
    for (int c = 0; c < 64; c++)
        if (g_dbg_e[c] > 0)
            fprintf(g_dbg, " %d:%.0f/%.0f/%.0f/%04X/%04X/%04X", c, sqrt(g_dbg_e[c] / 4410), g_dbg_sum[c] / 4410,
                    g_dbg_peak[c], ch_reg(c, 0x00), ch_reg(c, 0x24), ch_reg(c, 0x28));
    fprintf(g_dbg, "\n");
    memset(g_dbg_e, 0, sizeof g_dbg_e);
    memset(g_dbg_sum, 0, sizeof g_dbg_sum);
    memset(g_dbg_peak, 0, sizeof g_dbg_peak);
    g_dbg_n = 0;
}
/* Window logs (SA_AICA_DBG_FROM / SA_AICA_DBG_TO, in samples; the sample count
 * is the SA_WAV frame index): every write to slot registers, the DSP output
 * levels and MVOL as
 *   W <sample> <slot> <offset in slot> <new value>     (slot 64 = common area, offset from 0x2000)
 * with SA_AICA_DBG_SH4=1 every SH-4 store to sound RAM (the game's sound
 * commands: SA queues MIDI-like 16-byte packets at ARAM 0x13200, flag 0x13400)
 *   A <sample> <offset> <size> <value>
 * with SA_AICA_DBG_PCM=file each sample's 64 pre-volume channel samples (s16,
 * 0 for idle slots) plus each slot's envelope attenuation (u16, eg >> 12), and
 * with SA_AICA_DBG_REGS=file the register file (32 KiB) and sound RAM (2 MiB)
 * after the window's first sample. Outside the window: "C <sample> <offset>
 * <value>" for writes to 0x2800-0x280F (MVOL/DAC18B/MONO, ring buffer). The
 * Windy Valley wall-break study used them all. */
static u64 g_dbg_from = ~0ull, g_dbg_to;
static FILE *g_dbg_pcm;
static s16 g_dbg_raw[64];
static u16 g_dbg_eg[64];
static inline int dbg_in(void) { return g_stats.samples >= g_dbg_from && g_stats.samples < g_dbg_to; }
static void dbg_write(u32 off, u32 nv) {
    if (g_dbg && off >= 0x2800 && off < 0x2810) /* common control (MVOL, DAC18B, MONO, RBP/RBL): always */
        fprintf(g_dbg, "C %llu %04X %04X\n", (unsigned long long)g_stats.samples, off, nv);
    if (!g_dbg || !dbg_in()) return;
    if (off < 0x2000) fprintf(g_dbg, "W %llu %u %02X %04X\n", (unsigned long long)g_stats.samples, off >> 7, off & 0x7F, nv);
    else if (off < 0x2048 || off == 0x2800) fprintf(g_dbg, "W %llu 64 %03X %04X\n", (unsigned long long)g_stats.samples, off - 0x2000, nv);
}
static void dbg_pcm_flush(void) {
    if (g_stats.samples == g_dbg_from && getenv("SA_AICA_DBG_REGS")) {
        /* the register file and sound RAM at the window's start */
        FILE *f = fopen(getenv("SA_AICA_DBG_REGS"), "wb");
        if (f) { fwrite(g_regs, 1, sizeof g_regs, f); fwrite(g_aram, 1, ARAM_SIZE, f); fclose(f); }
    }
    if (!g_dbg_pcm || !dbg_in()) return;
    fwrite(g_dbg_raw, 2, 64, g_dbg_pcm);
    fwrite(g_dbg_eg, 2, 64, g_dbg_pcm);
    memset(g_dbg_raw, 0, sizeof g_dbg_raw);
    memset(g_dbg_eg, 0, sizeof g_dbg_eg);
}
/* SA_AICA_PEAKS=file (AICA_DEBUG builds): every 4410 samples "P <sample> <peak L> <peak R> <n1> <n2> <n4>" before the
 * bus saturates, in 16-bit units: n1, n2, n4 = samples beyond 1, 2 and 4 x full scale (clipped with 0, 6 and 12 dB of
 * headroom; the bus has 12). Logging only. */
static FILE *g_peaks;
static s32 g_peaks_l, g_peaks_r;
static u32 g_peaks_clip1, g_peaks_clip2, g_peaks_clip4, g_peaks_n;
static void dbg_init(void) {
    if (!g_peaks && getenv("SA_AICA_PEAKS")) g_peaks = fopen(getenv("SA_AICA_PEAKS"), "w");
}
static void peaks_sample(s32 l, s32 r) {
    if (!g_peaks) return;
    s32 al = l < 0 ? -l : l, ar = r < 0 ? -r : r;
    if (al > g_peaks_l) g_peaks_l = al;
    if (ar > g_peaks_r) g_peaks_r = ar;
    if (al > 32767 || ar > 32767) g_peaks_clip1++;
    if (al > 65535 || ar > 65535) g_peaks_clip2++;
    if (al > 131071 || ar > 131071) g_peaks_clip4++;
    if (++g_peaks_n >= 4410) {
        fprintf(g_peaks, "P %llu %d %d %u %u %u\n", (unsigned long long)g_stats.samples, g_peaks_l, g_peaks_r,
                g_peaks_clip1, g_peaks_clip2, g_peaks_clip4);
        g_peaks_l = g_peaks_r = 0;
        g_peaks_clip1 = g_peaks_clip2 = g_peaks_clip4 = g_peaks_n = 0;
    }
}
#define DBG(...) __VA_ARGS__
#else
#define DBG(...)
#endif

#ifndef __3DS__
#include <stdio.h>
/* Host check of streamed sound (SA_STREAMCHECK=1; the real-time clock's ADX ring check): per 32-byte block of sound
 * RAM, the SH-4's stores into it and the channels entering it. A block that new data reached between 16 entries
 * a lap apart is a ring block (a stream the SH-4 refills); entering a ring block again without a store since the
 * last entry plays stale data (the stream ran dry). The age of a refilled block at its entry is the writer's lead.
 * Output only (no emulated state). It counts over the whole run, so after 16 loads of one place that place's ordinary
 * sounds count as rings too (the stream mute below had that fault): for runs of a few places only. */
#define SB_LAPS 16
int g_aica_stream_check;
AicaStreamStats g_aica_stream;
#define SB_SHIFT 5
#define SB_N (ARAM_SIZE >> SB_SHIFT)
static u32 g_sb_in[SB_N], g_sb_is[SB_N], g_sb_ws[SB_N], g_sb_wt[SB_N];
static u16 g_sb_laps[SB_N];
static u32 g_sb_last[64], g_sb_stores;
static void stream_store(u32 off) {
    u32 b = (off & (ARAM_SIZE - 1)) >> SB_SHIFT;
    g_sb_ws[b] = ++g_sb_stores;
    g_sb_wt[b] = (u32)g_stats.samples;
}
static void stream_fetch(int c, u32 addr) {
    u32 b = (addr & (ARAM_SIZE - 1)) >> SB_SHIFT;
    if (g_sb_last[c] == b + 1) return;
    g_sb_last[c] = b + 1;
    u32 now = (u32)g_stats.samples | 1u, in = g_sb_in[b];
    if (in && now - in <= 64) return; /* another channel on the same lap */
    if (in) {
        if (g_sb_ws[b] > g_sb_is[b]) {
            if (g_sb_laps[b] < 0xFFFF) g_sb_laps[b]++;
            if (g_sb_laps[b] >= SB_LAPS) {
                u32 age = now - g_sb_wt[b];
                g_aica_stream.entries++;
                if (age < g_aica_stream.min_age) g_aica_stream.min_age = age;
            }
        } else if (g_sb_laps[b] >= SB_LAPS) {
            g_aica_stream.stale++;
            g_aica_stream.stale_off = b << SB_SHIFT;
        }
    }
    g_sb_in[b] = now;
    g_sb_is[b] = g_sb_stores;
}
void aica_stream_report(void (*out)(const char *line)) {
    char s[160];
    u32 n = 0;
    for (u32 b = 0; b < SB_N;) {
        if (g_sb_laps[b] < SB_LAPS) { b++; continue; }
        u32 e = b;
        u32 lo = 0xFFFF;
        while (e < SB_N && g_sb_laps[e] >= SB_LAPS) { if (g_sb_laps[e] < lo) lo = g_sb_laps[e]; e++; }
        if (e - b >= 8 && n < 24) { /* rings of at least 256 bytes */
            snprintf(s, sizeof s, "streamcheck: ring block %06X-%06X (%u bytes, %.0f ms of PCM16 at 44.1 kHz), refilled laps >= %u",
                     b << SB_SHIFT, (e << SB_SHIFT) - 1, (e - b) << SB_SHIFT, (double)((e - b) << SB_SHIFT) / 2.0 / 44.1, lo);
            out(s);
            n++;
        }
        b = e;
    }
}
#define STREAM_FETCH(c, addr) do { if (UNLIKELY(g_aica_stream_check)) stream_fetch(c, addr); } while (0)
#else
#define STREAM_FETCH(c, addr) ((void)0)
#endif

#if AICA_RT
/* The stream mute of the real-time clock (aica.h). Streams (ADX music and voices: three 16 KB PCM16 rings at the top
 * of sound RAM, 186 ms each, refilled by the SH-4's AICA DMA) are fed at the game's speed: below about 40% of full
 * speed the SH-4 cannot refill a ring as fast as a wall-time clock plays it, and in a stall it does not refill it at
 * all. The channel would then play the ring's old data again (a repeated piece of up to 186 ms). Stopping the clock
 * instead does not work: the feeders (CRI's ADX server, the movie player) decode as much as the play position has
 * moved, so a stopped clock is never refilled (tried: the boot movie stalled). So the clock goes on and the stale
 * data is not heard: a channel that enters a stream's block without new data since the block's last entry is muted (a
 * 64-sample ramp) until it enters a block with new data. Output only: the channel's position, envelope and every
 * register stay as they are (the game sees nothing).
 *
 * What a stream is: a loop into which new data comes lap after lap while one channel goes on playing it, without a new
 * key-on in between. An ordinary sound is never that. A stage load fills all sounds anew, but each is keyed on again
 * before it is heard again; a bank loaded over a loop that still sounds renews it once, or twice when the game clears it
 * first, and then the loop repeats itself (only a loop filled anew in each of four laps would be taken for a stream).
 * So: from its second lap after a key-on on, the blocks a channel finds renewed are counted; a whole lap without a
 * renewed one (a sound repeating itself) sets the count back to 0; RING_LAPS laps of them (0.9 s of music) mark the
 * loop's blocks as a ring; one lap is enough where the loop has the very shape of a known ring (format, loop start and
 * end): speech, which often comes in lines of a second, once music has played. Muted is only a channel that plays this
 * very loop (rg_key: address, format, loop start and end). The mark outlives the key-on: music that starts anew and the
 * next line of speech are known from their first block. It goes when another sound plays in the block, and when the ring
 * brought nothing new for RING_DRY laps (12 s of music), so that a wrong mark could not last.
 * Up to 0.5.0 a block's renewals were counted over the whole session, key-ons or not. Some sounds lie at the same place in
 * every stage (the player's own: Sonic's jump, spin, Spin Dash): after 16 loads in which they were played, of whatever stages,
 * they counted as streams, each heard once after a load and then no more until the next one, for as long as the app ran.
 * tests/stream_mute_check.c. */
#define RING_LAPS 4u
#define RING_DRY 64u
#define RG_RINGS 64u              /* rings known at a time (0: none); one more takes the place of the oldest */
typedef struct RgRing { u64 key; u32 len, dry; } RgRing; /* its loop (0: free), its blocks, entries since it was last renewed */
static RgRing g_rg_ring[RG_RINGS];
static u32 g_rg_next;             /* the ring given away last */
static u8 g_rg[ARAM_SIZE >> 5];   /* per 32-byte block: bit 0 stored into since its last entry, bit 1 entered, bits 2-7 its ring */
static u32 g_rg_cur[64];          /* the block each channel is in, + 1 (0: none since its key-on) */
static u32 g_rg_fed[64], g_rg_fed0[64]; /* the renewed blocks counted: now, and at the last lap's end */
static u8 g_rg_lap[64];           /* the channel has gone back to its loop's start since its key-on */
static u8 g_rg_mute[64], g_rg_gain[64];
static inline u32 rg_addr(u32 fmt, u32 sa, u32 pos) {
    return (fmt == 0 ? sa + pos * 2 : fmt == 1 ? sa + pos : sa + (pos >> 1)) & (ARAM_SIZE - 1);
}
#define RG_SHAPE 0x03800000FFFFFFFFull /* the parts of a key that are not the address */
static inline u64 rg_key(int c) {
    return (u64)(ch_reg(c, 0x00) & 0x3FF) << 48 | (u64)(AICA_PLANT(54) ? 0 : ch_reg(c, 0x04)) << 32 |
           ch_reg(c, 0x08) << 16 | ch_reg(c, 0x0C);
}
/* channel c, which has met renewed blocks, has ended a lap of n blocks from block b on */
static __attribute__((noinline)) void rg_lap(int c, u32 b, u32 n) {
    const u64 key = rg_key(c);
    u32 need = AICA_PLANT(47) ? 2 : AICA_PLANT(49) ? 1 : AICA_PLANT(52) ? 5 : RING_LAPS, r = 1;
    for (u32 i = 1; i < RG_RINGS; i++)
        if (g_rg_ring[i].key && !((g_rg_ring[i].key ^ key) & RG_SHAPE) && !AICA_PLANT(48)) need = 1;
    if (g_rg_fed[c] >= need * n) { /* a stream: mark its ring (again and again: another sound may have taken blocks) */
        while (r < RG_RINGS && g_rg_ring[r].key != key) r++;
        if (r == RG_RINGS) r = g_rg_next = g_rg_next % (RG_RINGS - 1) + 1;
        g_rg_ring[r] = (RgRing){key, n, 0};
        for (u32 i = b; i < b + n - (u32)AICA_PLANT(46); i++) g_rg[i] = (u8)((g_rg[i] & 3) | r << 2);
        g_rg_fed[c] = AICA_PLANT(57) ? 1u << 31 : 0;
    } else if (g_rg_fed[c] == g_rg_fed0[c] && !AICA_PLANT(42)) g_rg_fed[c] = 0; /* this lap brought nothing new */
    g_rg_fed0[c] = g_rg_fed[c] - (u32)(AICA_PLANT(53) && g_rg_fed[c] != g_rg_fed0[c] + 1);
}
/* channel c enters block b */
static void rg_enter(int c, u32 b) {
    if (b < g_rg_cur[c]) { /* back at its loop's start */
        if (g_rg_fed[c]) rg_lap(c, b, g_rg_cur[c] - b);
        g_rg_lap[c] = 1;
    }
    g_rg_cur[c] = b + 1;
    u32 f = g_rg[b];
    int stale = 0;
    if (UNLIKELY(f >= 4)) {
        RgRing *r = &g_rg_ring[f >> 2];
        if (r->key != rg_key(c) && !AICA_PLANT(41)) f &= 3; /* another sound plays here */
        else if ((f & 3) == 2) {
            stale = !AICA_PLANT(44);
            if (++r->dry > (AICA_PLANT(50) ? 4 : RING_DRY) * r->len && !AICA_PLANT(45)) r->key = 0;
        }
    }
    if (stale) g_aica_rt_stats.stale_entries++;
    g_rg_mute[c] = (u8)stale;
    if ((f & 3) == 3 && (g_rg_lap[c] || AICA_PLANT(40))) {
        g_rg_fed[c]++;
        if (!AICA_PLANT(51)) g_rg_ring[f >> 2].dry = 0;
    }
    g_rg[b] = (u8)((f & ~1u) | 2u);
}
static inline s32 rg_out(int c, s32 out) {
    u32 g = g_rg_gain[c];
    if (g_rg_mute[c]) { if (g) g--; }
    else if (g < 64) g++;
    g_rg_gain[c] = (u8)g;
    return g == 64 ? out : (out * (s32)g) / 64;
}
#define RG_ENTER(c, fmt, sa, pos) do { if (UNLIKELY(g_aica_rt)) { u32 b_ = rg_addr(fmt, sa, pos) >> 5;      \
    if (g_rg_cur[c] != b_ + 1) rg_enter(c, b_); } } while (0)
#define RG_OUT(c, out) (UNLIKELY(g_aica_rt) ? rg_out(c, out) : (out))
#else
#define RG_ENTER(c, fmt, sa, pos) ((void)0)
#define RG_OUT(c, out) (out)
#endif

/* ---- the listener's envelope (attack, decay 1, decay 2: output only) -----------------
 *
 * Why: SA's sound program leaves the fade of many looped effects to the chip's
 * envelope (the item box and hint orb bass, sample 0x028CAE: AR 13, D1R 12,
 * DL 7, D2R 14; the looped tick of E-102's stage: D2R 17). Without attack and
 * decay they played at full level until the game's key-off, and their loops
 * were heard two to four times over (seconds longer when the game runs slow,
 * since the key-off comes in game time and this fade in sample time).
 *
 * Output only. The slot monitor (ch->eg, ch->sgc, reg_read 0x2810), the
 * release that ends a channel, every register and sound RAM stay exactly as
 * before: the ARM7 driver polls the monitor to choose its voices, so a real
 * EG there would change what it writes, and every recording's checkpoints
 * with it. These fields are not in aica_state_hash; only the mixed output
 * (g_mix_hash, the "ex" column of state lines) sees them. aica.c has no save
 * state, and the hand-overs between the clocks (aica_set_threaded,
 * aica_rt_set) leave the channels as they are, so the envelope carries on
 * across them; aica_reset clears it with the channels.
 *
 * The rules, in the project's words. Sources: [M] Sega, "AICA (FQ8005)
 * Sound-block User's Manual" v1.00 (rate formula pp. 23 and 31, attack and
 * decay time tables pp. 23-25, KRS 15 = scaling off p. 10); [S] Sega, "SCSP
 * User's Manual" 4.2, the predecessor chip (the phases, DL as the upper 5
 * bits of the level, a D2R of 0 does not attenuate); [N] Neill Corlett's
 * Yamaha AICA notes, hardware research (the step intervals, the 1/16 attack
 * step, the start level 0x280, the end past 0x3BF, 64 steps a halving);
 * [F] a Flycast commit message of 2025-10-27 reporting a test on a real
 * Dreamcast (a negative KRS + OCT counts as zero). No code or table was
 * taken from any emulator.
 * - The level is a 10-bit attenuation, 0 = full level, 64 steps halve the
 *   amplitude (0.094 dB a step; 4 steps = 1 TL step) [M][N]. From 0x3C0
 *   (90 dB) the channel is silent [N].
 * - Effective rate E = 2 x R + S, at most 63, R the phase's 5-bit rate.
 *   S = 0 with KRS 15, else 2 x max(0, KRS + OCT) + FNS bit 9 [M][F]. Every
 *   key-on SA makes has KRS 0 and an octave of 0 or below, so E = 2 x R
 *   (+ 1 in the upper half of an octave).
 * - The level moves (4 + (E & 3)) << (E >> 2) steps per 32,768 samples: one
 *   step every 4,096 samples at E 4, twice as often for every 4 more [N].
 *   Check against [M]'s tables: a full decay (960 steps) at E 4 is 89.2 s
 *   here, 88.6 s there; at E 24 2.79 s and 2.8 s; an attack at E 26 128 ms
 *   and 130 ms. The chip mixes long and short gaps between steps; this keeps
 *   their average.
 * - Attack: from 0x280 (60 dB down) [N], each step takes 1/16 of the level
 *   and one more away, to 0 (66 steps from 0x280, which fits [M]'s attack
 *   times). AR 31 (E 62, 63) is full level from the first sample ([M]: 0.0
 *   ms), so streams and plain one-shots mix exactly as before.
 * - Decay 1: one step = +1, until the level reaches DL x 32 (DL x 3 dB) [S][N];
 *   with DL 0 at once, so D1R alone does nothing. Decay 2: +1 a step until
 *   silence.
 * - A rate register of 0 holds the level ([S]; the project's choice for this
 *   chip when the scaling term is positive, which SA never has).
 * - Rates are worked out at key-on, at each phase change and when the slot's
 *   0x10, 0x14 or 0x18 is written (the project's assumption that the chip
 *   reads them live; no source states it).
 * - Key-off: this envelope stops and keeps its level; the old release then
 *   shapes the tail as before (output-only code cannot lengthen it: the
 *   channel's end is chip state).
 * The project's approximations: the average step rate instead of the chip's
 * pattern of gaps; a counter per channel instead of the chip's shared one;
 * above E 48 the attack keeps the 1/16 step and takes several a sample
 * (attacks up to 15% short, all under 2.4 ms; SA has no AR 25-30); AR 31
 * exactly instant (the chip may ramp for about 20 samples); no LPSLNK (no
 * key-on of SA sets it); the gain as 2^(-level/64), interpolated linearly
 * between TL steps (the chip's own curve differs by under half a dB); no
 * upper limit of 15 on KRS + OCT (the two related chips have one; it cannot
 * be reached with KRS 0). */
enum { ENV_OFF, ENV_ATTACK, ENV_DECAY1, ENV_DECAY2 };
#define ENV_START 0x280u
#define ENV_SILENT 0x3C0u
typedef struct Env {
    u32 speed;  /* steps per 32,768 samples in this phase (0: the level holds) */
    u32 acc;    /* step clock: 15 fraction bits */
    u16 lvl;    /* attenuation, 0 .. ENV_SILENT */
    u16 hand;   /* decay 1 -> decay 2 at this level (DL x 32) */
    u8 phase;   /* ENV_*; ENV_OFF from key-off (the level is kept) */
} Env;
static Env g_env[64];

/* steps per 32,768 samples for rate register value r */
static u32 env_speed(int c, u32 r) {
    if (!r) return 0;
    u32 krs = (ch_reg(c, 0x14) >> 10) & 15, e = 2 * r;
    if (krs != 15) {
        u32 pitch = ch_reg(c, 0x18);
        s32 oct = (s32)((pitch >> 11) & 15);
        if (oct & 8) oct -= 16;
        s32 k = (s32)krs + oct;
        e += (k > 0 ? 2 * (u32)k : 0) + ((pitch >> 9) & 1);
    }
    if (e > 63) e = 63;
    return (4u + (e & 3)) << (e >> 2);
}

/* enter phase ph (or the next one at once, when there is nothing to do in it) */
static void env_enter(int c, u32 ph) {
    Env *v = &g_env[c];
    u32 r10 = ch_reg(c, 0x10);
    for (;;) {
        if (ph == ENV_ATTACK) {
            u32 ar = r10 & 31;
            if (ar == 31) v->lvl = 0; /* E >= 62 whatever the octave: instant */
            if (!v->lvl) { ph = ENV_DECAY1; continue; }
            v->speed = env_speed(c, ar);
        } else if (ph == ENV_DECAY1) {
            v->hand = (u16)(((ch_reg(c, 0x14) >> 5) & 31) << 5);
            if (v->lvl >= v->hand) { ph = ENV_DECAY2; continue; }
            v->speed = env_speed(c, (r10 >> 6) & 31);
        } else {
            v->speed = v->lvl >= ENV_SILENT ? 0 : env_speed(c, r10 >> 11);
        }
        break;
    }
    v->phase = (u8)ph;
}

static void env_key_on(int c) {
    Env *v = &g_env[c];
    v->acc = 0;
    v->lvl = ENV_START;
    env_enter(c, ENV_ATTACK);
}

/* one sample of a moving envelope (v->speed != 0) */
static void env_step(int c, Env *v) {
    u32 a = v->acc + v->speed, n = a >> 15;
    v->acc = a & 0x7FFF;
    if (!n) return;
    u32 l = v->lvl;
    if (v->phase == ENV_ATTACK) {
        while (n-- && l) l -= (l >> 4) + 1;
        v->lvl = (u16)l;
        if (!l) env_enter(c, ENV_DECAY1);
        return;
    }
    l += n;
    if (l >= ENV_SILENT) { v->lvl = ENV_SILENT; v->speed = 0; return; }
    v->lvl = (u16)l;
    if (v->phase == ENV_DECAY1 && l >= v->hand) env_enter(c, ENV_DECAY2);
}

static void lz_drop(int c);

/* the runs (below): samples of this piece whose channels may still be owed (0: none open), per channel the samples it
 * has done */
#define RUN_MAX 64u
static u32 g_run_n;
static u8 g_run_at[64];
static void run_sync(int c);
static void run_sync_all(void);

static void key_on(int c) {
    Chan *ch = &g_ch[c];
    DBG(dbg_keyon(c));
    lz_drop(c); /* a lazy channel's owed decoding: the key-on resets the predictor it would have set */
    ch->active = 1;
    g_active |= 1ull << c;
    ch->pos = 0;
    ch->frac = 0;
    ch->adpcm_s = 0;
    ch->adpcm_step = 127;
    ch->loop_saved = 0;
    ch->last = 0;
    ch->eg = 0;
    ch->sgc = 0;
    ch->lp = 0;
    ch->nx_ok = 0;
    if (!AICA_PLANT(6)) ch->pk_ok = 0;
    if (!AICA_PLANT(20)) g_run_at[c] = (u8)g_run_n; /* it is heard from the next sample on */
#if AICA_RT
    g_rg_mute[c] = 0; /* a new sound is heard from its start (the stream mute, real-time clock) */
    if (!AICA_PLANT(55)) g_rg_gain[c] = 64;
    if (!AICA_PLANT(43)) g_rg_cur[c] = g_rg_fed[c] = g_rg_fed0[c] = g_rg_lap[c] = 0;
#endif
    env_key_on(c);
    g_stats.key_ons++;
}

static void key_off(int c) {
    if (g_ch[c].active) {
        g_ch[c].sgc = 3;
        g_env[c].phase = ENV_OFF; /* the listener's envelope stops at its level; the old release does the rest */
        g_env[c].speed = 0;
    }
}

static void key_execute(void) {
    for (int c = 0; c < 64; c++) {
        int kyonb = (ch_reg(c, 0x00) >> 14) & 1;
        if (kyonb && (!g_ch[c].active || g_ch[c].sgc == 3)) key_on(c);
        else if (!kyonb) key_off(c);
    }
}

static const s32 k_adpcm_scale[8] = {230, 230, 230, 230, 307, 409, 512, 614};
static const s32 k_adpcm_q[8] = {1, 3, 5, 7, 9, 11, 13, 15};

/* Yamaha ADPCM (the published algorithm; this code is the project's own): the
 * difference (step x (2n + 1) / 8) saturates at 0x7FFF
 * before it is added, as in MAME (DecodeADPCM) and flycast; with steps up to
 * 24,576 it could reach 46,080. The game's encoder works the same way: loud
 * tones decoded without the limit drift off by up to 12,000 and keep that DC
 * offset to their end (a menu sound; Emerald Coast stacks six of one at a
 * time: clipping). */
static inline s32 adpcm_step(Chan *ch, u32 nib) {
    s32 d = (k_adpcm_q[nib & 7] * ch->adpcm_step) >> 3; /* both factors >= 0: the same as / 8 */
    if (d > 0x7FFF) d = 0x7FFF;
    s32 s = ch->adpcm_s + ((nib & 8) ? -d : d);
    if (s > 32767) s = 32767;
    if (s < -32768) s = -32768;
    ch->adpcm_s = s;
    s32 st = ch->adpcm_step * k_adpcm_scale[nib & 7] >> 8;
    if (st < 127) st = 127;
    if (st > 24576) st = 24576;
    ch->adpcm_step = st;
    return s;
}

static s32 fetch(int c, Chan *ch, u32 fmt, u32 sa) {
    switch (fmt) {
    case 0: { s16 v; memcpy(&v, g_aram + ((sa + ch->pos * 2) & (ARAM_SIZE - 1) & ~1u), 2); return v; }
    case 1: return (s32)(s8)g_aram[(sa + ch->pos) & (ARAM_SIZE - 1)] << 8;
    default: (void)c; return ch->last;
    }
}

/* adpcm_step on a predictor in locals (the same arithmetic) */
static inline void adpcm_dec(s32 *ps, s32 *pst, u32 nib) {
    s32 d = (k_adpcm_q[nib & 7] * *pst) >> 3;
    if (d > 0x7FFF) d = 0x7FFF;
    s32 s = *ps + ((nib & 8) ? -d : d);
    if (s > 32767) s = 32767;
    if (s < -32768) s = -32768;
    *ps = s;
    s32 st = *pst * k_adpcm_scale[nib & 7] >> 8;
    if (st < 127) st = 127;
    if (st > 24576) st = 24576;
    *pst = st;
}

/* The interpolation's next sample (ch->nx) for the current position: an ADPCM nibble decoded on a copy of the
 * predictor, or the next PCM sample. Changes nothing but nx and nx_ok, and with pk (g_aica_quiet >= 2) the peek's
 * record pk_*: the predictor after the peeked nibble, which the advance takes instead of decoding that nibble again.
 * The predictor cannot change while the position stands (only the advance, its loop restore and key_on touch it, and
 * each clears the record), and the advance compares the nibble, so its result is the decode's by construction. */
static inline void chan_peek(int c, Chan *ch, u32 fmt, u32 sa, u32 lsa, u32 lea, int loop, int pk) {
    if (fmt >= 2) {
        u8 b = g_aram[(sa + (ch->pos >> 1)) & (ARAM_SIZE - 1)];
        u32 nib = (ch->pos & 1) ? (b >> 4) : (b & 15);
        if (pk) {
            s32 s = ch->adpcm_s, st = ch->adpcm_step;
            adpcm_dec(&s, &st, nib);
            ch->nx = s;
            ch->pk_s = s;
            ch->pk_st = st;
            ch->pk_nib = nib;
            ch->pk_ok = 1;
        } else {
            Chan t = *ch;
            ch->nx = adpcm_step(&t, nib);
        }
    } else {
        Chan t = *ch;
        t.pos = ch->pos + 1;
        if (t.pos >= lea && (lea || !(loop || fmt == 3))) t.pos = (loop || fmt == 3) ? lsa : ch->pos;
        ch->nx = fetch(c, &t, fmt, sa);
    }
    ch->nx_ok = 1;
}

/* the pitch as a 16.16 step per output sample (1.0 at OCT 0, FNS 0) */
static inline u32 chan_pitch_step(int c) {
    u32 pitch = ch_reg(c, 0x18);
    s32 oct = (s32)((pitch >> 11) & 15);
    if (oct & 8) oct -= 16;
    u32 step = (0x400u | (pitch & 0x3FF)) << 6; /* 16.16: 1.0 at FNS = 0 */
    return oct >= 0 ? step << oct : step >> (-oct);
}

/* Move the position by adv source samples (decoding every ADPCM nibble passed, the loop's predictor saved at LSA,
 * the wrap, the one-shot end); 0 when the channel ended. */
static inline int chan_advance(int c, Chan *ch, u32 fmt, u32 sa, u32 lsa, u32 lea, int loop, u32 adv, int pk) {
    /* pk: the peek's record is valid (taken by the caller as it cleared it); for the first nibble only */
    while (adv--) {
        if (fmt >= 2) {
            u8 b = g_aram[(sa + (ch->pos >> 1)) & (ARAM_SIZE - 1)];
            u32 nib = (ch->pos & 1) ? (b >> 4) : (b & 15);
            if (pk && (ch->pk_nib == nib || AICA_PLANT(5))) {
                ch->adpcm_s = ch->pk_s;
                ch->adpcm_step = ch->pk_st;
                ch->last = ch->pk_s;
            } else ch->last = adpcm_step(ch, nib);
        }
        pk = 0;
        ch->pos++;
        if (fmt >= 2 && ch->pos == lsa && !ch->loop_saved) {
            ch->loop_s = ch->adpcm_s; ch->loop_step = ch->adpcm_step; ch->loop_saved = 1;
        }
        /* LEA 0 is a real loop end: a one-shot slot with LEA 0 ends after its
         * first sample, as in MAME (no loop: stop once the address is >= LSA
         * and >= LEA) and flycast (CA + 1 >= LEA: disable). SA's sound banks
         * have empty layers (tone offset 0, LEA 0) that the driver keys on
         * like any other; Emerald Coast's banks use them, and played without
         * an end they ran through all of sound RAM as PCM16 (loud static, up
         * to 11 such slots at once). A looping slot with LEA 0 keeps the old
         * behaviour (no wrap, as in MAME); the game never keys one. */
        if (ch->pos >= lea && (lea || !(loop || fmt == 3))) {
            ch->lp = 1;
            if (loop || fmt == 3) {
                ch->pos = lsa + (ch->pos - lea);
                if (fmt >= 2 && ch->loop_saved) { ch->adpcm_s = ch->loop_s; ch->adpcm_step = ch->loop_step; }
            } else {
                /* One-shot end: the slot stops and its KYONB clears, as in
                 * MAME (StopSlot) and flycast (key off). Left set, the next
                 * KYONEX for any channel would restart this one from the
                 * start at full level (57% of key-ons were such replays). */
                ch->active = 0;
                g_active &= ~(1ull << c);
                ch->eg = EG_MAX;
                ch->sgc = 3;
                set16((u32)c * 0x80, ch_reg(c, 0x00) & ~0x4000u);
                return 0;
            }
        }
    }
    return 1;
}

/* The old release (key-off) or the listener's envelope, once a sample; 0 when the release ended the channel. */
static inline int chan_env(int c, Chan *ch) {
    if (ch->sgc == 3) {
        u32 rr = ch_reg(c, 0x14) & 31;
        ch->eg += rr ? (1u << (rr / 2)) * 8 : 0;
        if (ch->eg >= EG_MAX) { ch->eg = EG_MAX; ch->active = 0; g_active &= ~(1ull << c); return 0; }
    } else if (g_env[c].speed) {
        env_step(c, &g_env[c]); /* here, not in the mixer: it also runs while nothing is mixed */
    }
    return 1;
}

/* The quiet step: one output sample of a channel that adds nothing to it (no direct send, the listener's envelope
 * silent, or TL + DISDL + the envelope past the last gain step; mix_sample decides). Everything channel_step changes,
 * in the same order, without the work that only feeds the output: no fetch, and the interpolation's peek only when
 * its result outlives this sample (the position stands, so the old step's nx stays valid; when the position moves
 * the old step's nx was thrown away). A PCM position moves in one go when it passes no loop end. */
static void channel_step_quiet(int c, int pk) {
    Chan *ch = &g_ch[c];
    u32 r0 = ch_reg(c, 0x00);
    u32 fmt = (r0 >> 7) & 3;
    u32 sa = ((r0 & 0x7F) << 16) | ch_reg(c, 0x04);
    u32 lsa = ch_reg(c, 0x08), lea = ch_reg(c, 0x0C);
    int loop = (r0 >> 9) & 1;
    STREAM_FETCH(c, fmt == 0 ? sa + ch->pos * 2 : fmt == 1 ? sa + ch->pos : sa + (ch->pos >> 1));
    RG_ENTER(c, fmt, sa, ch->pos);
    u32 f = ch->frac + chan_pitch_step(c);
    u32 adv = f >> 16;
    if (!adv) {
        if (ch->frac && !ch->nx_ok && !AICA_PLANT(1)) chan_peek(c, ch, fmt, sa, lsa, lea, loop, pk);
        ch->frac = f;
    } else {
        ch->frac = f & 0xFFFF;
        ch->nx_ok = 0;
        pk &= ch->pk_ok;
        ch->pk_ok = 0;
        if (fmt < 2) {
            u32 np = ch->pos + adv;
            if (!(np >= lea + (u32)AICA_PLANT(4) && (lea || !(loop || fmt == 3)))) { ch->pos = np; adv = 0; }
        }
        if (adv && !chan_advance(c, ch, fmt, sa, lsa, lea, loop, adv, pk)) return;
    }
    if (!chan_env(c, ch)) return;
    if (!AICA_PLANT(3)) (void)RG_OUT(c, 0); /* the stream mute's ramp moves as in the full step */
}

/* Advance one channel by one output sample; returns the sample (pre-volume). pk: g_aica_quiet >= 2 (the peek's
 * record). */
static s32 channel_step(int c, int pk) {
    Chan *ch = &g_ch[c];
    u32 r0 = ch_reg(c, 0x00);
    u32 fmt = (r0 >> 7) & 3;
    u32 sa = ((r0 & 0x7F) << 16) | ch_reg(c, 0x04);
    u32 lsa = ch_reg(c, 0x08), lea = ch_reg(c, 0x0C);
    int loop = (r0 >> 9) & 1;
    STREAM_FETCH(c, fmt == 0 ? sa + ch->pos * 2 : fmt == 1 ? sa + ch->pos : sa + (ch->pos >> 1));
    RG_ENTER(c, fmt, sa, ch->pos);
    s32 out = fetch(c, ch, fmt, sa);
    /* Linear interpolation towards the next sample, as the AICA does (MAME,
     * flycast, Highly Theoretical; 14 fraction bits as HT). Holding each
     * sample instead (zero-order hold), a sound played below 44.1 kHz
     * kept its spectrum's images, e.g. the Windy Valley wall-break crash at
     * 7.8 kHz (OCT -3) had its 8-22 kHz band 10 dB louder than with the
     * interpolation (a metallic hiss), and the stage's wind loops play at
     * 11 kHz. The next sample is peeked (an ADPCM nibble decoded on a copy of
     * the predictor) and cached until the slot moves: positions, the predictor
     * and the slot monitor are unchanged, so this is output only. A slot at
     * pitch 1.0 (the streams: music, voices, movies) never has a fraction and
     * sounds exactly as before. */
    if (ch->frac) {
        if (!ch->nx_ok) chan_peek(c, ch, fmt, sa, lsa, lea, loop, pk);
        out += ((ch->nx - out) * (s32)(ch->frac >> 2)) >> 14; /* |difference| < 2^16, fraction < 2^14 */
    }

    ch->frac += chan_pitch_step(c);
    u32 adv = ch->frac >> 16;
    ch->frac &= 0xFFFF;
    if (adv) {
        ch->nx_ok = 0;
        pk &= ch->pk_ok;
        ch->pk_ok = 0;
        if (!chan_advance(c, ch, fmt, sa, lsa, lea, loop, adv, pk)) return 0;
    }
    if (!chan_env(c, ch)) return 0;
    return RG_OUT(c, out);
}

/* ---- the lazy step (g_aica_quiet 3): no decoding for envelope-silenced ADPCM channels ----------------------------
 *
 * A channel in format 2 (ADPCM, not the streamed rings) whose listener's envelope is at 0x3C0 or more outside the
 * attack makes no sound until its next key-on (the level only rises outside the attack, and only a key-on starts one),
 * and the key-on resets its predictor. Nothing else reads its predictor (adpcm_s, adpcm_step, last, loop_s,
 * loop_step, loop_saved): the guest sees the position, lp, sgc and eg (the slot monitor), which move every sample
 * exactly as before; only aica_state_hash reads the predictor. So such a channel does not decode: it owes the decoding
 * of n nibbles from position pos, with its predictor as it stands (lz_pay decodes them when it could matter). The
 * owed nibbles never span a loop wrap: a wrap that restores the loop's predictor clears the debt (and keeps the lap's
 * part before it, from wpos with ws/wst, for `last`, the lap's final nibble, decoded only when paid); a wrap without a
 * saved loop predictor, the first crossing of LSA without one (it is saved there), the one-shot end and the end of
 * the release pay at once. Paid also: before a write that changes the slot's 0x00 (bits 0-10: SA, PCMS, LPCTL,
 * SSCTL), 0x04, 0x08 or 0x0C, before an SH-4 store or AICA DMA into the owed bytes, before a sound driver load,
 * when the channel leaves the lazy step (not possible before a key-on; kept for safety), at aica_set_quiet and in
 * aica_state_hash (the host's state lines: the channels stay lazy). A key-on drops the debt unpaid. Not covered:
 * sound RAM changed under an owed channel by the ARM7's stores or by a GD-ROM read through the SH-4's DMA pointer
 * (mem_phys_ptr, emulated clock), which bypass aica.c: a host state line could then differ from mode 0's (for such a
 * recording SA_AICA_QUIET=0 is the reference); the output cannot (the channel is silent until its key-on). */
typedef struct Lazy {
    u32 n, pos;          /* nibbles owed from pos (the predictor as it stands) */
    u32 wn, wpos;        /* wrap: the lap's part before the last wrap, wn nibbles from wpos with ws/wst: `last` */
    s32 ws, wst;
    int wrap;            /* `last` is owed (the lap before the wrap; meaningful while n is 0) */
} Lazy;
/* The debt is at most a lap or a one-shot sample (LEA <= 65,535 nibbles), paid inside one sample of the worker; a
 * looped slot with LEA 0 never wraps, so its debt is paid whenever it reaches LZ_CAP nibbles (a pay is exact at
 * any point, as aica_state_hash's). */
#ifndef LZ_CAP
#define LZ_CAP 0x10000u /* (tests/aica_quiet_check.c also runs with a small one) */
#endif
static Lazy g_lz[64];
static u64 g_lz_on;      /* bit per channel stepped lazily since its last pay (its record is live) */

/* decode what a lazy channel owes (its registers as during the lazy steps: writes that change them pay first) */
static void lz_pay(int c) {
    Lazy *z = &g_lz[c];
    Chan *ch = &g_ch[c];
    const u32 r0 = ch_reg(c, 0x00), sa = ((r0 & 0x7F) << 16) | ch_reg(c, 0x04), lsa = ch_reg(c, 0x08);
    u32 done = 0;
    if (z->n) {
        u32 p = z->pos;
        for (u32 i = 0; i < z->n; i++) { /* no wrap and no end inside (they pay or reset the record) */
            u8 b = g_aram[(sa + (p >> 1)) & (ARAM_SIZE - 1)];
            ch->last = adpcm_step(ch, (p & 1) ? (b >> 4) : (b & 15));
            p++;
            if (p == lsa && !ch->loop_saved && !AICA_PLANT(8)) {
                ch->loop_s = ch->adpcm_s; ch->loop_step = ch->adpcm_step; ch->loop_saved = 1;
            }
        }
        done = z->n;
    } else if (z->wrap) {
        s32 s = z->ws, st = z->wst;
        for (u32 i = 0, p = z->wpos; i < z->wn - (u32)AICA_PLANT(10); i++, p++) {
            u8 b = g_aram[(sa + (p >> 1)) & (ARAM_SIZE - 1)];
            adpcm_dec(&s, &st, (p & 1) ? (b >> 4) : (b & 15));
        }
        ch->last = s;
        done = z->wn;
    }
    g_stats.lazy_decoded += done;
    z->n = 0;
    z->wrap = 0;
    z->pos = ch->pos;
}
static inline void lz_off(int c) {
    if (!(g_lz_on >> c & 1)) return;
    lz_pay(c);
    g_lz_on &= ~(1ull << c);
}
static void lz_drop(int c) { g_lz_on &= ~(1ull << c); } /* key-on: the predictor starts afresh */
static void lz_pay_all(void) {
    for (u64 m = g_lz_on; m; m &= m - 1) lz_pay(__builtin_ctzll(m));
}

/* an SH-4 store into sound RAM [off, off + n): pay the lazy channels whose owed nibbles read those bytes */
static void lz_store(u32 off, u32 n) {
    for (u64 m = g_lz_on; m; m &= m - 1) {
        const int c = __builtin_ctzll(m);
        const Lazy *z = &g_lz[c];
        u32 p0, k;
        if (z->n) { p0 = z->pos; k = z->n; }
        else if (z->wrap) { p0 = z->wpos; k = z->wn; }
        else continue;
        const u32 sa = ((ch_reg(c, 0x00) & 0x7F) << 16) | ch_reg(c, 0x04);
        const u32 lo = sa + (p0 >> 1), hi = sa + ((p0 + k - 1) >> 1); /* bytes, before the wrap of sound RAM */
        if (hi >= ARAM_SIZE || ((AICA_PLANT(14) ? off < hi : off < hi + 1) && off + n > lo)) lz_pay(c);
    }
}

/* The lazy step: channel_step_quiet for a channel in format 2 that the listener's envelope has silenced (mix_sample
 * decides), without decoding. */
static void channel_step_lazy(int c) {
    Chan *ch = &g_ch[c];
    Lazy *z = &g_lz[c];
    const u32 r0 = ch_reg(c, 0x00);
    const u32 sa = ((r0 & 0x7F) << 16) | ch_reg(c, 0x04);
    const u32 lsa = ch_reg(c, 0x08), lea = ch_reg(c, 0x0C);
    const int loop = (r0 >> 9) & 1;
    if (!(g_lz_on >> c & 1)) { g_lz_on |= 1ull << c; z->n = 0; z->wrap = 0; z->pos = ch->pos; }
    STREAM_FETCH(c, sa + (ch->pos >> 1));
    RG_ENTER(c, 2u, sa, ch->pos);
    u32 f = ch->frac + chan_pitch_step(c);
    u32 adv = f >> 16;
    if (!adv) ch->frac = f; /* (no peek: its nx could only be used after a key-on, which clears it) */
    else {
        ch->frac = f & 0xFFFF;
        ch->nx_ok = 0;
        ch->pk_ok = 0;
        const u32 np = ch->pos + adv;
        if (!(np >= lea && (lea || !loop)) && !(ch->pos < lsa && np >= lsa && !ch->loop_saved)) {
            ch->pos = np; /* no loop end and no first LSA in this sample: in one go */
            z->n += adv;
            if (UNLIKELY(z->n >= LZ_CAP)) lz_pay(c); /* (only a looped slot with LEA 0: it never wraps) */
        } else {
            while (adv--) {
                ch->pos++;
                z->n++;
                if (ch->pos == lsa && !ch->loop_saved && !AICA_PLANT(9))
                    lz_pay(c); /* the loop's predictor is saved there */
                if (ch->pos >= lea && (lea || !loop)) {
                    ch->lp = 1;
                    if (loop && ch->loop_saved) {
                        /* the restore: the debt ends here; `last` (the lap's final nibble) is owed when it was */
                        if (z->n) { z->wpos = z->pos; z->wn = z->n; z->ws = ch->adpcm_s; z->wst = ch->adpcm_step; }
                        z->wrap = z->n != 0;
                        ch->pos = lsa + (ch->pos - lea);
                        ch->adpcm_s = ch->loop_s;
                        ch->adpcm_step = ch->loop_step;
                        z->n = 0;
                        z->pos = ch->pos;
                    } else if (loop) {
                        lz_pay(c); /* (no loop predictor saved yet: no restore) */
                        ch->pos = lsa + (ch->pos - lea);
                        z->pos = ch->pos;
                    } else {
                        lz_off(c);
                        ch->active = 0;
                        g_active &= ~(1ull << c);
                        ch->eg = EG_MAX;
                        ch->sgc = 3;
                        set16((u32)c * 0x80, ch_reg(c, 0x00) & ~0x4000u);
                        return;
                    }
                }
            }
        }
    }
    if (ch->sgc == 3) {
        u32 rr = ch_reg(c, 0x14) & 31;
        ch->eg += rr ? (1u << (rr / 2)) * 8 : 0;
        if (ch->eg >= EG_MAX) { lz_off(c); ch->eg = EG_MAX; ch->active = 0; g_active &= ~(1ull << c); return; }
    } else if (g_env[c].speed) {
        env_step(c, &g_env[c]);
    }
    (void)RG_OUT(c, 0);
}

int g_aica_mix = 1;
u32 g_aica_ring_drops;
static u32 g_mix_hash = 2166136261u; /* every mixed sample, while g_state_extra (aica_state_hash) */
#ifdef DC_LINE_HASH
#include "core/hw/statehash.h"
static u64 g_mix_line = SH_START(0), g_line = SH_START(1); /* the samples and the state by the state lines' hash */
#define MIX_LINE(w) (g_mix_line = sh_step(g_mix_line, (w)))
#define STATE_LINE(w) (g_line = sh_step(g_line, (w)))
u32 aica_line_hash(void) { return (u32)(g_line ^ g_line >> 32); }
#else
#define MIX_LINE(w) ((void)0)
#define STATE_LINE(w) ((void)0)
#endif

/* Volume: the hardware's dB laws, as in MAME and flycast. TL attenuates
 * 0.375 dB per step (255: about 96 dB), DISDL 3 dB per step below 15 (0: no
 * direct output), DIPAN 3 dB per step on one side (15: that side silent; bit
 * 4 set attenuates the right side, so the sound pans left). They add up as
 * attenuation in TL steps (3 dB = 8 steps), which att_gain turns into a 1.15
 * gain, 32768 x 2^(-a/16): flycast's tl_lut (within 1 in 11 of its 256
 * entries), MAME's TL bit weights (0.4, 0.8, 1.5, 3, 6, 12, 24, 48 dB) within
 * 0.05 dB. Linear approximations, as an earlier mix used, are far off: TL 0x39, a
 * common sound-effect level, gave -2.2 dB instead of -21.4, and DISDL had
 * 6 dB steps (Emerald Coast clipped on 2.6% of its samples). */
static const s32 k_att_frac[16] = {32768, 31379, 30048, 28774, 27554, 26386, 25268, 24196,
                                   23170, 22188, 21247, 20347, 19484, 18658, 17867, 17109};
static inline s32 att_gain(u32 a) { return a < 256 ? k_att_frac[a & 15] >> (a >> 4) : 0; }
/* The same in quarter TL steps (the envelope's resolution, 1/64 of a halving), so that a slow fade does not move in
 * 0.375 dB stairs: a straight line between the two neighbouring TL steps (within 0.003 dB of 2^(-a/64) before the
 * shift, which then rounds as att_gain does). A whole TL step (a & 3 == 0) gives exactly att_gain(a >> 2). */
static inline s32 att_gain4(u32 a) {
    if (a >= 1024) return 0;
    u32 i = (a >> 2) & 15;
    s32 g0 = k_att_frac[i], g1 = i == 15 ? 16384 : k_att_frac[i + 1];
    return (g0 - (((g0 - g1) * (s32)(a & 3)) >> 2)) >> (a >> 6);
}

/* a channel that adds nothing this sample: the lazy step when the listener's envelope has silenced an ADPCM channel
 * (mode 3), else the quiet step */
static inline void step_silent(int c, int quiet) {
    if (quiet >= 3 && g_env[c].lvl >= ENV_SILENT && g_env[c].phase != ENV_ATTACK && ((ch_reg(c, 0x00) >> 7) & 3) == 2) {
        channel_step_lazy(c);
        g_stats.lazy_samples++;
        return;
    }
    if (UNLIKELY(g_lz_on >> c & 1)) lz_off(c); /* (cannot happen before a key-on: kept for safety) */
    channel_step_quiet(c, quiet >= 2);
}

/* Mono: bit 15 of the common register 0x2800 (docs/design/sound.md "Mono"). Sega's "AICA Sound-block User's Manual"
 * calls every pan setting (DIPAN, and EFPAN of the effect outputs and the two CD inputs) invalid while it is set: a
 * sound goes to both sides at full level. A sound that was on one side then has twice the power in all, so the manual
 * says to lower the master volume, and the game's driver does: it writes 800D (master volume 13, -6 dB) for Mono, 000F
 * for Stereo. So each ear gets half the sum of all sounds: a film's or a song's two tracks, one on each side, are both
 * heard in both ears.
 * This mixer does it as flycast (core/hw/aica/sgc_if.cpp) describes it: both ears get the mean of the two stereo sums.
 * That is the same for a sound on one side and for two tracks panned apart. A sound in the middle keeps its loudness,
 * where the console plays it 6 dB lower: voices and effects stay as loud beside the music as in stereo. The mean is
 * never larger than the larger side, so what does not clip in stereo does not clip in mono. The master volume itself is
 * not modelled, in stereo (always 15) as here. */
#define MONO_BIT 0x8000u
static inline s32 mono_of(s32 l, s32 r) {
    if (AICA_PLANT(29)) return l;
    if (AICA_PLANT(30)) return l + r;
    return (l + r) >> 1;
}
static int g_start_mono; /* aica_start_mono: the driver's start still has to be answered with the player's Mono */
/* a write to 0x2800: the value to store */
static u32 common_write(u32 nv) {
    /* The driver ends its start with 000F (before that it writes 0). On a console the game's sound set-up then sends it
     * the order the console's settings ask for; that lies before our start-up image, so its effect comes here: once,
     * whatever comes later is the game's own order. */
    if (g_start_mono && ((nv & 15) || AICA_PLANT(32))) {
        g_start_mono = AICA_PLANT(33);
        nv = (nv & 0x7FF0u) | MONO_BIT | ((nv & 15) > 13 ? 13 : nv & 15);
    }
    return nv;
}
void aica_start_mono(int on) {
    aica_sync();
    g_start_mono = on != 0;
}

/* the two sums as the output word (and the state log's hash of it) */
static inline void clip_hash(s32 *pl, s32 *pr) {
    s32 l = *pl, r = *pr;
    /* The mix bus has 12 dB of headroom: the slots' 16-bit outputs add up in
     * 18 bits, and the 16-bit DAC word (DAC18B 0, as SA sets it; MVOL 15) is
     * the bus's top 16 bits, so one full-scale slot at 0 dB comes out at
     * -12 dB and the sum saturates at 4 x full scale. Clipping the
     * sum at 1 x (as flycast in 16-bit mode and Highly
     * Theoretical; MAME's AICA uses 2 x and its TODO says it still "clips a
     * bit too much"): the Windy Valley act 2 wall break (13 copies of one
     * crash, 3.1 x full scale) clipped up to a third of the samples of its
     * loudest 0.1 s, and 0.4 to
     * 1.1% of all samples clipped in the four recordings (cutscenes up to
     * 3%, the boot movies 0.25%). Before the clip, the loudest moment of
     * those 76 minutes is 3.3 x full scale: the game's own mix fits 18 bits,
     * not 17 or 16. Output only: no slot, register or sound RAM changes. */
    if (l > 131071) l = 131071;
    if (l < -131072) l = -131072;
    if (r > 131071) r = 131071;
    if (r < -131072) r = -131072;
    l >>= 2; /* arithmetic: the top 16 bits */
    r >>= 2;
    if (UNLIKELY(g_state_extra)) {
        g_mix_hash = (g_mix_hash ^ ((u32)(u16)l | (u32)(u16)r << 16)) * 16777619u;
        MIX_LINE((u32)(u16)l | (u32)(u16)r << 16);
    }
    *pl = l;
    *pr = r;
}

static void mix_sample(void) {
    s32 l = 0, r = 0;
    u32 active = 0;
    /* Nobody listening: advance the channels only. State logs (g_state_extra)
     * always mix, so the mixer hash in their ex field does not depend on
     * whether audio plays: the 3DS switches g_aica_mix with its speed (>= 50%)
     * and the DSP firmware, the host with SA_NO_MIX. */
    const int quiet = g_aica_quiet, pk = quiet >= 2;
    if (!g_aica_mix && !g_state_extra) {
        u32 m0 = (u32)g_active, m1 = (u32)(g_active >> 32);
        if (quiet) { /* nothing is heard: every channel takes the quiet (or lazy) step (the same state) */
            for (; m0; m0 &= m0 - 1) { step_silent(__builtin_ctz(m0), quiet); active++; }
            for (; m1; m1 &= m1 - 1) { step_silent(32 + __builtin_ctz(m1), quiet); active++; }
            g_stats.quiet_samples += active;
        } else {
            for (; m0; m0 &= m0 - 1) { channel_step(__builtin_ctz(m0), 0); active++; }
            for (; m1; m1 &= m1 - 1) { channel_step(32 + __builtin_ctz(m1), 0); active++; }
        }
        g_stats.active_channels = active;
        g_stats.channel_samples += active;
        return;
    }
    const u64 all = g_active; /* a snapshot, as the old loop's m: the same channels in the same order */
    for (int base = 0; base < 64; base += 32)
    for (u32 m = (u32)(all >> base); m; m &= m - 1) {
        int c = base + __builtin_ctz(m);
        active++;
        s32 s;
        u32 tl, sends;
        if (quiet) {
            /* Quiet this sample: no direct send, or outside the attack the listener's envelope silent or TL +
             * DISDL + the envelope's level at or past 961 quarter TL steps. att_gain is 0 from 241 TL steps (1 at 240:
             * 32768 >> 15) and att_gain4 from 961 quarter steps (1 at 960), on the louder side; DIPAN only adds
             * attenuation on the other. Outside the attack the level only rises until the next key-on, the step
             * writes no register a heard channel keeps (0x00 only at a one-shot end, which ends it), and TL and
             * DISDL change only between samples: such a channel adds exactly 0 after its step (the full path
             * adds x * 0 >> 15 or skips it). Its state still moves exactly: channel_step_quiet. */
            sends = ch_reg(c, 0x24);
            tl = (ch_reg(c, 0x28) >> 8) & 0xFF;
            const u32 dl = (sends >> 8) & 15, lv0 = g_env[c].lvl;
            if (!dl || (g_env[c].phase != ENV_ATTACK &&
                        (lv0 >= ENV_SILENT || (tl + (15 - dl) * 8) * 4 + lv0 >= 961u - (u32)AICA_PLANT(2)))) {
                step_silent(c, quiet);
                g_stats.quiet_samples++;
                continue;
            }
            if (UNLIKELY(g_lz_on >> c & 1)) lz_off(c); /* (cannot happen before a key-on: kept for safety) */
            s = channel_step(c, pk);
            if (!g_ch[c].active) continue;
        } else {
            s = channel_step(c, 0);
            if (!g_ch[c].active) continue;
            tl = (ch_reg(c, 0x28) >> 8) & 0xFF;
            sends = ch_reg(c, 0x24);
        }
        DBG(g_dbg_raw[c] = (s16)s; g_dbg_eg[c] = (u16)(g_ch[c].eg >> 12));
        u32 disdl = (sends >> 8) & 15, dipan = sends & 31;
        if (!disdl) continue;
        u32 att = tl + (15 - disdl) * 8, pan = dipan & 15;
        u32 lv = g_env[c].lvl; /* the listener's envelope, in quarter TL steps */
        s32 g, gp;
        if (LIKELY(!lv)) {
            g = att_gain(att);                                /* TL + DISDL */
            gp = pan == 15 ? 0 : att_gain(att + pan * 8);     /* + DIPAN, on one side */
        } else {
            if (lv >= ENV_SILENT) continue;
            g = att_gain4(att * 4 + lv);
            gp = pan == 15 ? 0 : att_gain4((att + pan * 8) * 4 + lv);
        }
        s32 gl = (dipan & 16) ? g : gp, gr = (dipan & 16) ? gp : g;
        /* The old release stays linear in amplitude, with approximate rates
         * (see docs/design/sound.md), on top of the listener's envelope.
         * |x| <= 32736, so the products below fit in 31 bits. */
        s32 x = s * (s32)(0x3FF - (g_ch[c].eg >> 12)) >> 10;
        l += x * gl >> 15;
        r += x * gr >> 15;
        DBG(if (g_dbg) dbg_level(c, x * g >> 15));
    }
    DBG(dbg_sample(); dbg_pcm_flush());
    g_stats.active_channels = active;
    g_stats.channel_samples += active;
    if (UNLIKELY(reg16(0x2800) & MONO_BIT) && !AICA_PLANT(28)) l = r = mono_of(l, r);
    DBG(peaks_sample(l, r));
    clip_hash(&l, &r);
    /* Single producer (this, maybe on the worker thread), single consumer
     * (aica_pop_audio): publish the sample after writing it. */
    u32 w = g_ring_w, next = (w + 1) % AUDIO_RING;
    if (next != __atomic_load_n(&g_ring_r, __ATOMIC_ACQUIRE)) {
        g_ring[w * 2] = (s16)l;
        g_ring[w * 2 + 1] = (s16)r;
        __atomic_store_n(&g_ring_w, next, __ATOMIC_RELEASE);
    } else g_aica_ring_drops++; /* nobody drained the ring (audio not playing) */
}

u32 aica_pop_audio(s16 *out, u32 max_frames) {
    u32 n = 0, rd = g_ring_r, w = __atomic_load_n(&g_ring_w, __ATOMIC_ACQUIRE);
    while (n < max_frames && rd != w) {
        out[n * 2] = g_ring[rd * 2];
        out[n * 2 + 1] = g_ring[rd * 2 + 1];
        rd = (rd + 1) % AUDIO_RING;
        n++;
    }
    __atomic_store_n(&g_ring_r, rd, __ATOMIC_RELEASE);
    return n;
}

#if AICA_RT
/* ---- the runs (aica_set_quiet 4): each channel many samples in one go ---------------------------------------------
 *
 * Why: mix_sample steps every channel by one sample, and on the console one heard channel cost about 550 clock cycles
 * a sample (30 ms of every second), nearly all of it the slot's registers, the channel's record and the tables read
 * again for every sample. So the sound thread kept up with about 25 heard channels of the chip's 64. The game goes
 * past that when a short sound is started at every step: Twinkle Park's kart along a barrier starts one scraping sound
 * a field, up to 44 copies at once for about a second. The 90 ms queued ahead ran out and the sound broke up.
 *
 * In a piece of the real-time clock (aica_rt_produce, up to RUN_MAX samples) the samples are counted in g_run_n and the
 * channels follow: run_chan takes one channel from the sample it has done (g_run_at) to the present one, with its
 * registers, gains and format worked out once, and adds its part to the piece's sums. Nothing else in the chip depends
 * on a channel but what is caught up first:
 * - the slot monitor's reads (0x2810, 0x2814: position, lp, release level) and a read of the slot's 0x00 (KYONB, which
 *   a one-shot's end clears): that channel;
 * - a write that changes one of the slot's registers, or any write to its 0x00: that channel; KYONEX: every channel;
 * - an SH-4 store or AICA DMA into sound RAM: every channel (they are applied between the pieces, when nothing is owed).
 * Channels do not see each other (the stream mute's block table is entered in slot order within a piece instead of
 * sample order: the streams' rings have one channel each). The timers and interrupts do not depend on channels.
 * The exception: sound RAM the ARM7 itself changes under a channel is read up to 1.5 ms later than sample by sample. SA's
 * driver writes no sample data, but when it takes a playing voice again it writes 0 to the slot's 0x00 first, and for the 2
 * to 4 samples until the new start the released slot reads the driver's own memory, which the driver writes at that moment.
 * Such a stray sample can be another one than sample by sample (6 of them in 5.2 hours of sound); the new start ends it.
 * All other output, the chip state and the counts of aica_stats are those of mode 3 (tests/aica_quiet_check.c). */
static s32 g_run_l[RUN_MAX], g_run_r[RUN_MAX];
static int g_run_mix; /* this piece goes to the output */
static u64 g_run_mono; /* bit i: sample i of the piece is mono (0x2800 can change inside it: run_common) */

static inline s32 run_pcm16_at(const u8 *p) { s16 v; memcpy(&v, p, 2); return v; }

/* m samples of one channel with one pair of gains (kind 0 PCM16, 1 PCM8, 2 ADPCM): channel_step and mix_sample's sums,
 * the state in locals. Returns the samples done; the last of them adds nothing when the channel ended in it. The
 * envelope is the caller's. */
static inline __attribute__((always_inline)) u32 run_core(int c, Chan *ch, u32 at, u32 m, s32 gl, s32 gr, const int kind) {
    const u32 r0 = ch_reg(c, 0x00), sa = ((r0 & 0x7F) << 16) | ch_reg(c, 0x04);
    const u32 lsa = ch_reg(c, 0x08), lea = ch_reg(c, 0x0C), step = chan_pitch_step(c);
    const int wrap = ((r0 >> 9) & 1) || ((r0 >> 7) & 3) == 3; /* at LEA back to LSA */
    const u32 end = (lea || !wrap) ? lea : 0xFFFFFFFFu;        /* (a looped slot with LEA 0 never wraps) */
    const u8 *const ram = g_aram;
    const int rt = g_aica_rt, rel = ch->sgc == 3;
    const u32 rr = ch_reg(c, 0x14) & 31, rinc = rr ? (1u << (rr / 2)) * 8 : 0;
    s32 *const out_l = g_run_l + at, *const out_r = g_run_r + at;
    u32 pos = ch->pos, frac = ch->frac, eg = ch->eg, nib = ch->pk_nib, i = 0;
    s32 s = ch->adpcm_s, st = ch->adpcm_step, last = ch->last, nx = ch->nx, ns = ch->pk_s, nst = ch->pk_st;
    int nx_ok = ch->nx_ok, pk_ok = ch->pk_ok, ended = 0;
    s32 mul = (s32)(0x3FF - (eg >> 12));
    u32 blk = rt ? g_rg_cur[c] : 0;
    int slow = rt && (g_rg_mute[c] || g_rg_gain[c] != 64); /* the stream mute's ramp moves */
#define RUN_NIB(p) (((p) & 1) ? ram[(sa + ((p) >> 1)) & (ARAM_SIZE - 1)] >> 4 : ram[(sa + ((p) >> 1)) & (ARAM_SIZE - 1)] & 15u)
#define RUN_PCM(p) (kind == 0 ? run_pcm16_at(ram + ((sa + (p) * 2) & (ARAM_SIZE - 1) & ~1u)) \
                              : (s32)(s8)ram[(sa + (p)) & (ARAM_SIZE - 1)] * 256)
    while (i < m) {
        if (rt) {
            const u32 b = (((kind == 0 ? sa + pos * 2 : kind == 1 ? sa + pos : sa + (pos >> 1)) & (ARAM_SIZE - 1)) >> 5) + 1;
            if (UNLIKELY(b != blk)) {
                rg_enter(c, b - 1);
                blk = b;
                slow = g_rg_mute[c] || g_rg_gain[c] != 64;
            }
        }
        s32 out = kind == 2 ? last : RUN_PCM(pos);
        if (frac) {
            if (!nx_ok) {
                if (kind == 2) {
                    nib = RUN_NIB(pos);
                    ns = s;
                    nst = st;
                    adpcm_dec(&ns, &nst, nib);
                    nx = ns;
                    pk_ok = 1;
                } else {
                    u32 p = pos + 1;
                    if (p >= end) p = wrap ? lsa : pos;
                    nx = RUN_PCM(p);
                }
                nx_ok = 1;
            }
            out += ((nx - out) * (s32)(frac >> 2)) >> 14;
        }
        frac += step;
        u32 adv = frac >> 16;
        frac &= 0xFFFF;
        i++;
        if (adv) {
            int pk = pk_ok;
            nx_ok = pk_ok = 0;
            if (kind != 2 && pos + adv < end) { pos += adv; adv = 0; }
            while (adv--) {
                if (kind == 2) {
                    const u32 nb = RUN_NIB(pos);
                    if (pk && nb == nib) { s = ns; st = nst; }
                    else adpcm_dec(&s, &st, nb);
                    last = s;
                    pk = 0;
                }
                pos++;
                if (kind == 2 && pos == lsa && !ch->loop_saved && !AICA_PLANT(24)) {
                    ch->loop_s = s;
                    ch->loop_step = st;
                    ch->loop_saved = 1;
                }
                if (UNLIKELY(pos >= end)) {
                    ch->lp = 1;
                    if (!wrap) { /* the one-shot's end, as in chan_advance */
                        ended = 1;
                        eg = EG_MAX;
                        ch->sgc = 3;
                        set16((u32)c * 0x80, ch_reg(c, 0x00) & ~0x4000u);
                        break;
                    }
                    pos = lsa + (pos - lea);
                    if (kind == 2 && ch->loop_saved) { s = ch->loop_s; st = ch->loop_step; }
                }
            }
            if (UNLIKELY(ended)) break;
        }
        if (rel) {
            eg += rinc;
            if (eg >= EG_MAX) { eg = EG_MAX; ended = 1; break; }
            mul = (s32)(0x3FF - (eg >> 12));
        }
        if (UNLIKELY(slow)) {
            out = rg_out(c, out);
            slow = g_rg_mute[c] || g_rg_gain[c] != 64;
        }
        const s32 x = out * mul >> 10;
        out_l[i - 1] += x * gl >> 15;
        out_r[i - 1] += x * gr >> 15;
    }
#undef RUN_NIB
#undef RUN_PCM
    ch->pos = pos; ch->frac = frac; ch->eg = eg;
    ch->adpcm_s = s; ch->adpcm_step = st; ch->last = last;
    ch->nx = nx; ch->nx_ok = nx_ok;
    ch->pk_s = ns; ch->pk_st = nst; ch->pk_nib = nib; ch->pk_ok = pk_ok;
    if (ended) { ch->active = 0; g_active &= ~(1ull << c); }
    return i;
}
static __attribute__((noinline)) u32 run_pcm16(int c, Chan *ch, u32 at, u32 m, s32 gl, s32 gr) { return run_core(c, ch, at, m, gl, gr, 0); }
static __attribute__((noinline)) u32 run_pcm8(int c, Chan *ch, u32 at, u32 m, s32 gl, s32 gr) { return run_core(c, ch, at, m, gl, gr, 1); }
static __attribute__((noinline)) u32 run_adpcm(int c, Chan *ch, u32 at, u32 m, s32 gl, s32 gr) { return run_core(c, ch, at, m, gl, gr, 2); }

/* up to m samples of the lazy step (channel_step_lazy): in one go when they pass no loop end, no first LSA, no release
 * and no stream block's stale entry, else one at a time */
static u32 run_lazy(int c, Chan *ch, u32 m) {
    Lazy *z = &g_lz[c];
    const u32 r0 = ch_reg(c, 0x00), sa = ((r0 & 0x7F) << 16) | ch_reg(c, 0x04), lsa = ch_reg(c, 0x08), lea = ch_reg(c, 0x0C);
    const u32 step = chan_pitch_step(c);
    const int loop = (r0 >> 9) & 1;
    if (ch->sgc != 3 && !g_env[c].speed && step <= (32u << 16) && !g_rg_mute[c] && g_rg_gain[c] == 64) {
        const u32 f = ch->frac + step * m, adv = f >> 16, np = ch->pos + adv; /* (at most 64 x 32 x 65536 + 65535) */
        int plain = !(np >= lea && (lea || !loop)) && !(ch->pos < lsa && np >= lsa && !ch->loop_saved);
        const u32 b0 = (sa + (ch->pos >> 1)) >> 5, b1 = (sa + ((ch->pos + ((ch->frac + step * (m - 1)) >> 16)) >> 1)) >> 5;
        if (plain && g_aica_rt)
            for (u32 b = b0; b <= b1; b++) { /* every block between is entered: a sample moves half a block at most */
                const u8 g = g_rg[b & ((ARAM_SIZE >> 5) - 1)];
                if ((g & 3) == 2 && g >= 4) plain = 0;
            }
        if (plain) {
            if (!(g_lz_on >> c & 1)) { g_lz_on |= 1ull << c; z->n = 0; z->wrap = 0; z->pos = ch->pos; }
            if (g_aica_rt)
                for (u32 b = b0; b <= b1; b++) {
                    const u32 k = b & ((ARAM_SIZE >> 5) - 1);
                    if (g_rg_cur[c] != k + 1) rg_enter(c, k);
                }
            ch->frac = f & 0xFFFF;
            if (adv) { ch->nx_ok = 0; ch->pk_ok = 0; }
            ch->pos = np;
            z->n += adv;
            if (UNLIKELY(z->n >= LZ_CAP)) lz_pay(c);
            return m;
        }
    }
    u32 i = 0;
    while (i < m && ch->active) { channel_step_lazy(c); i++; }
    return i;
}

/* channel c from the sample it has done to sample n of this piece */
static __attribute__((noinline)) u32 run_chan(int c, const u32 n) {
    Chan *ch = &g_ch[c];
    Env *v = &g_env[c];
    const u32 at0 = g_run_at[c], fmt = (ch_reg(c, 0x00) >> 7) & 3;
    const u32 sends = ch_reg(c, 0x24), dl = (sends >> 8) & 15, dipan = sends & 31, pan = dipan & 15;
    const u32 att = ((ch_reg(c, 0x28) >> 8) & 0xFF) + (15 - dl) * 8;
    u32 at = at0;
    g_run_at[c] = (u8)n;
    /* unheard at level l in phase p, and then until the next key-on (mix_sample's quiet test; the level only rises
     * outside the attack) */
#define RUN_QUIET(l, p) (!g_run_mix || !dl || ((p) != ENV_ATTACK && ((l) >= ENV_SILENT || att * 4 + (l) >= 961u)))
#define RUN_LAZY(l, p) (fmt == 2 && (l) >= ENV_SILENT && (p) != ENV_ATTACK)
    while (at < n) {
        const int quiet = RUN_QUIET(v->lvl, v->phase), lazy = quiet && RUN_LAZY(v->lvl, v->phase);
        u32 m = n - at, d;
        if (lazy) {
            d = run_lazy(c, ch, m);
            g_stats.lazy_samples += d;
        } else {
            if (UNLIKELY(g_lz_on >> c & 1)) lz_off(c); /* (cannot happen before a key-on: kept for safety) */
            const Env v0 = *v;
            if (v->speed) {
                /* The envelope steps at the end of a sample and the sample is heard at the new level. So a stretch
                 * begins with a step and goes on while no further step comes due. */
                env_step(c, v);
                if (RUN_QUIET(v->lvl, v->phase) != quiet || (quiet && RUN_LAZY(v->lvl, v->phase))) m = 1;
                else if (v->speed) {
                    const u32 k = (0x7FFF - v->acc) / v->speed + (u32)AICA_PLANT(25);
                    if (m > k + 1) m = k + 1;
                    v->acc += (m - 1) * v->speed;
                }
            }
            s32 g = 0, gp = 0;
            const u32 lv = v->lvl;
            if (!quiet && lv < ENV_SILENT) {
                if (LIKELY(!lv)) {
                    g = att_gain(att);
                    gp = pan == 15 ? 0 : att_gain(att + pan * 8);
                } else {
                    g = att_gain4(att * 4 + lv);
                    gp = pan == 15 ? 0 : att_gain4((att + pan * 8) * 4 + lv);
                }
            }
            const s32 gl = (dipan & 16) ? g : gp, gr = (dipan & 16) ? gp : g;
            d = fmt >= 2 ? run_adpcm(c, ch, at, m, gl, gr) : fmt ? run_pcm8(c, ch, at, m, gl, gr) : run_pcm16(c, ch, at, m, gl, gr);
            if (!ch->active && v0.speed) { /* it ended in sample d, which takes no envelope step */
                *v = v0;
                if (d > 1) { env_step(c, v); v->acc += (d - 2) * v->speed; }
            }
        }
        if (quiet) g_stats.quiet_samples += d;
        at += d;
        if (!ch->active) break;
    }
#undef RUN_QUIET
#undef RUN_LAZY
    g_stats.channel_samples += at - at0;
    g_stats.runs++;
    return at;
}

static void run_sync(int c) {
    if ((g_active >> c & 1) && g_run_at[c] < g_run_n) run_chan(c, g_run_n);
}
static void run_sync_all(void) {
    for (u64 m = g_active; m; m &= m - 1) run_sync(__builtin_ctzll(m));
}

/* before a register write inside a piece */
static void run_before_write(u32 off, u32 v, u32 mask) {
    const u32 old = reg16(off);
    if (!(off & 0x7F) && (v & mask & 0x8000)) { if (!AICA_PLANT(26)) run_sync_all(); } /* KYONEX looks at every slot */
    else if ((!(off & 0x7F) || ((old & ~mask) | (v & mask)) != old) && !AICA_PLANT(27)) run_sync((int)(off >> 7));
}

/* 0x2800 got value v: the piece's samples from the present one on */
static void run_common(u32 v) {
    const u64 from = ~0ull << (AICA_PLANT(31) ? 0 : g_run_n);
    g_run_mono = (v & MONO_BIT) ? g_run_mono | from : g_run_mono & ~from;
}

/* a piece of n samples: 1 when its channels go in runs (the caller then counts g_run_n and ends with run_end) */
static int run_begin(u32 n) {
    if (g_aica_quiet < 4 || n > RUN_MAX) return 0;
#ifndef __3DS__
    if (g_aica_stream_check) return 0; /* its records are by sample */
#endif
    g_run_mix = g_aica_mix || g_state_extra;
    g_run_mono = (reg16(0x2800) & MONO_BIT) ? ~0ull : 0;
    memset(g_run_at, 0, sizeof g_run_at);
    memset(g_run_l, 0, n * sizeof g_run_l[0]);
    memset(g_run_r, 0, n * sizeof g_run_r[0]);
    return 1;
}

/* the piece's sums into the ring as in mix_sample, published once; mono (a constant at each call) for all of them */
static inline void run_out(u32 n, int mono) {
    u32 w = g_ring_w, rd = __atomic_load_n(&g_ring_r, __ATOMIC_ACQUIRE);
    for (u32 i = 0; i < n; i++) {
        s32 l = g_run_l[i], r = g_run_r[i];
        if (mono) l = r = mono_of(l, r); /* (one side is then left to clip) */
        clip_hash(&l, &r);
        const u32 next = (w + 1) % AUDIO_RING;
        if (next == rd) { g_aica_ring_drops++; continue; }
        g_ring[w * 2] = (s16)l;
        g_ring[w * 2 + 1] = (s16)r;
        w = next;
    }
    __atomic_store_n(&g_ring_w, w, __ATOMIC_RELEASE);
}
static void run_end(void) {
    const u32 n = g_run_n;
    u32 active = 0;
    for (u64 m = g_active; m; m &= m - 1) {
        const int c = __builtin_ctzll(m);
        if (g_run_at[c] < n) active += run_chan(c, n) == n;
    }
    g_run_n = 0;
    g_stats.active_channels = active;
    if (!g_run_mix) return;
    const u64 all = n < 64 ? (1ull << n) - 1 : ~0ull, mono = AICA_PLANT(28) ? 0 : g_run_mono & all;
    if (LIKELY(!mono)) run_out(n, 0);
    else if (mono == all) run_out(n, 1);
    else { /* switched inside the piece */
        for (u32 i = 0; i < n; i++)
            if (mono >> i & 1) g_run_l[i] = g_run_r[i] = mono_of(g_run_l[i], g_run_r[i]);
        run_out(n, 0);
    }
}
#else
static void run_sync(int c) { (void)c; }
static void run_sync_all(void) {}
static inline void run_before_write(u32 off, u32 v, u32 mask) { (void)off; (void)v; (void)mask; }
static inline void run_common(u32 v) { (void)v; }
#endif

/* ---- timers ---------------------------------------------------------------------------- */

static void timers_step(void) {
    for (int t = 0; t < 3; t++) {
        u32 off = 0x2890 + (u32)t * 4;
        u32 v = reg16(off);
        u32 pre = (v >> 8) & 7;
        if (++g_timer_acc[t] < (1u << pre)) continue;
        g_timer_acc[t] = 0;
        u32 cnt = (v + 1) & 0xFF;
        set16(off, (v & 0xFF00) | cnt);
        if (cnt == 0) irq_raise(1u << (6 + t));
    }
}

/* ---- register access ------------------------------------------------------------------- */

static u32 reg_read(u32 off) {
    off &= 0x7FFE;
    switch (off) {
    case 0x2810: {
        int s = (reg16(0x280C) >> 8) & 63;
        Chan *ch = &g_ch[s];
        if (g_run_n && !AICA_PLANT(21)) run_sync(s);
        u32 eg = ch->active ? (ch->eg >> 12) << 3 : 0x1FFF;
        u32 v = ((u32)ch->lp << 15) | ((u32)(ch->sgc & 3) << 13) | (eg & 0x1FFF);
        ch->lp = 0;
        return v;
    }
    case 0x2814: {
        int s = (reg16(0x280C) >> 8) & 63;
        if (g_run_n && !AICA_PLANT(22)) run_sync(s);
        return g_ch[s].pos & 0xFFFF;
    }
    case 0x28A0: return g_scipd;
    case 0x28B8: return g_mcipd;
    case 0x2D00: return arm_level();
    default:
        /* KYONB: a one-shot's end clears it */
        if (g_run_n && off < 0x2000 && !(off & 0x7F) && !AICA_PLANT(23)) run_sync((int)(off >> 7));
        return reg16(off);
    }
}

static void reg_write(u32 off, u32 v, u32 mask) {
    off &= 0x7FFE;
    if (g_run_n && off < 0x2000) run_before_write(off, v, mask);
    u32 old = reg16(off);
    u32 nv = (old & ~mask) | (v & mask);
    /* a lazy channel's owed decoding reads SA and LSA as they were (and its lazy step the format, loop bit and LEA):
     * pay first. 0x00's whole low 11 bits (SA's top, PCMS, LPCTL, SSCTL) and all of LEA are a safety margin: a change
     * there only ends this stretch of lazy steps a little early, which is exact */
    if (UNLIKELY(g_lz_on) && off < 0x2000 && (off & 0x7F) <= 0x0C && (g_lz_on >> (off >> 7) & 1) && !AICA_PLANT(7) &&
        ((nv ^ old) & ((off & 0x7F) ? 0xFFFFu : 0x07FFu)))
        lz_off((int)(off >> 7));
    switch (off) {
    case 0x28A0: /* SCIPD: only the software interrupt can be raised */
        if (v & mask & 0x20) { g_scipd |= 0x20; update_irqs(); }
        return;
    case 0x28A4: g_scipd &= ~(v & mask); update_irqs(); return;
    case 0x28B8:
        if (v & mask & 0x20) { g_mcipd |= 0x20; update_irqs(); }
        return;
    case 0x28BC: g_mcipd &= ~(v & mask); update_irqs(); return;
    case 0x289C: case 0x28A8: case 0x28AC: case 0x28B0: case 0x28B4:
        set16(off, nv); update_irqs(); return;
    case 0x2C00: {
        set16(off, nv);
        int rst = nv & 1;
        if (!rst && !g_arm.running) { arm7_reset(&g_arm); g_arm.running = 1; update_irqs(); }
        else if (rst) g_arm.running = 0;
        return;
    }
    case 0x2D04: update_irqs(); return; /* M: interrupt acknowledge */
    case 0x2800: /* MONO, DAC18B, MVOL */
        nv = common_write(nv);
        run_common(nv);
        break;
    default: break;
    }
    set16(off, nv);
    DBG(dbg_write(off, nv));
    if (off < 0x2000 && (off & 0x7F) >= 0x10 && (off & 0x7F) <= 0x18 && nv != old) {
        int c = (int)(off >> 7); /* rates, DL, KRS or pitch of a sounding note: the listener's envelope follows */
        if (g_env[c].phase != ENV_OFF && g_ch[c].active) env_enter(c, g_env[c].phase);
    }
    if (off < 0x2000 && (off & 0x7F) == 0 && (mask & 0x8000) && (v & 0x8000)) {
        set16(off, nv & 0x7FFF); /* KYONEX is a trigger, not stored */
        key_execute();
    }
}

static u32 rd_sized(u32 off, int size) {
    u32 v = reg_read(off & ~1u);
    if (size == 1) return (off & 1) ? (v >> 8) & 0xFF : v & 0xFF;
    return v & 0xFFFF;
}

static void wr_sized(u32 off, u32 v, int size) {
    if (size == 1) {
        if (off & 1) reg_write(off & ~1u, (v & 0xFF) << 8, 0xFF00);
        else reg_write(off, v & 0xFF, 0x00FF);
    } else {
        if (off & 2) return; /* upper half of a 32-bit slot: unused */
        reg_write(off, v & 0xFFFF, 0xFFFF);
    }
}

/* SH-4 side: 0x00700000-0x0070FFFF registers, 0x00710000 RTC. */
u32 aica_read(u32 addr, int size) {
    u32 p = addr & 0x1FFFFFFFu;
    if (p >= 0x00710000u && p < 0x00710010u) {
#if AICA_RT
        /* the real-time clock: the RTC still follows emulated time (the SH-4 thread's sample clock) */
        u64 smp = (g_aica_threaded | g_aica_rt) ? g_main_samples : g_stats.samples;
#else
        u64 smp = g_aica_threaded ? g_main_samples : g_stats.samples; /* no wait for the worker */
#endif
        u32 now = g_rtc_base + (u32)(smp / 44100u); /* seconds since 1950 */
        if ((p & 0xC) == 0) return now >> 16;
        if ((p & 0xC) == 4) return now & 0xFFFF;
        return 0;
    }
#if AICA_RT
    if (g_aica_rt) { /* the register file is the producer's: hold it for this access */
        aica_rt_hold();
        u32 v = rd_sized(p & 0x7FFF, size);
        g_aica_rt_stats.reg_access++;
        aica_rt_release();
        return v;
    }
#endif
    return rd_sized(p & 0x7FFF, size);
}

void aica_write(u32 addr, u32 v, int size) {
    u32 p = addr & 0x1FFFFFFFu;
    if (p >= 0x00710000u) return;
#if AICA_RT
    if (g_aica_rt) {
        aica_rt_hold();
        g_arm_wake = 1;
        wr_sized(p & 0x7FFF, v, size);
        g_aica_rt_stats.reg_access++;
        aica_rt_release();
        return;
    }
#endif
    g_arm_wake = 1;
    wr_sized(p & 0x7FFF, v, size);
}

/* ARM side: 0x800000-0x807FFF. */
u32 aica_arm_read(u32 addr, int size) {
    if (addr >= 0x800000u && addr < 0x810000u) return rd_sized(addr & 0x7FFF, size);
    return 0;
}

void aica_arm_write(u32 addr, u32 v, int size) {
    if (addr >= 0x800000u && addr < 0x810000u) wr_sized(addr & 0x7FFF, v, size);
}

/* ---- machine --------------------------------------------------------------------------- */

void aica_reset(void) {
    aica_sync();
    memset(g_regs, 0, sizeof(g_regs));
    memset(g_ch, 0, sizeof(g_ch));
    memset(g_env, 0, sizeof(g_env)); /* ENV_OFF at full level */
    memset(g_lz, 0, sizeof(g_lz));
    g_lz_on = 0;
    g_active = 0;
    g_run_n = 0;
    g_start_mono = 0;
    /* Idle slots sit in release at full attenuation, as on hardware (MAME and
     * flycast start every slot in release). The slot monitor reported SGC 0
     * (attack) for never-keyed channels, and the driver's voice allocator
     * then treated them as busy: only 22 of its 48 voices were ever free. */
    for (int c = 0; c < 64; c++) { g_ch[c].eg = EG_MAX; g_ch[c].sgc = 3; }
    g_scipd = g_mcipd = 0;
    memset(g_timer_acc, 0, sizeof(g_timer_acc));
    g_sample_acc = 0;
    g_main_acc = 0;
    g_main_samples = 0;
    g_sh4_irq = 0;
    g_ring_r = g_ring_w = 0;
    memset(&g_stats, 0, sizeof(g_stats));
    g_rtc_base = getenv("SA_RTC_BASE") ? (u32)strtoul(getenv("SA_RTC_BASE"), NULL, 0) : (u32)time(NULL) + 631152000u;
#ifndef __3DS__
    if (getenv("SA_AICA_QUIET")) aica_set_quiet(atoi(getenv("SA_AICA_QUIET")));
#endif
    DBG(if (!g_dbg && getenv("SA_AICA_DBG")) g_dbg = fopen(getenv("SA_AICA_DBG"), "w");
        if (getenv("SA_AICA_DBG_FROM")) g_dbg_from = strtoull(getenv("SA_AICA_DBG_FROM"), NULL, 0);
        if (getenv("SA_AICA_DBG_TO")) g_dbg_to = strtoull(getenv("SA_AICA_DBG_TO"), NULL, 0);
        if (!g_dbg_pcm && getenv("SA_AICA_DBG_PCM")) g_dbg_pcm = fopen(getenv("SA_AICA_DBG_PCM"), "wb");
        dbg_init());
    arm7_reset(&g_arm);
    set16(0x2C00, 1); /* ARM held in reset */
}

int aica_load_driver(const u8 *data, u32 size) {
    if (size < 0x40 || memcmp(data, "SDRV", 4) != 0) return 0;
    aica_sync();
    u32 n = size - 0x20;
    if (n > ARAM_SIZE) n = ARAM_SIZE;
    if (UNLIKELY(g_lz_on) && !AICA_PLANT(15)) lz_pay_all(); /* the owed decoding reads sound RAM as it was */
    memcpy(g_aram, data + 0x20, n);
    set16(0x2C00, 0);
    arm7_reset(&g_arm);
    g_arm.running = 1;
    arm7_static_reset();
    return 1;
}

void aica_run(u32 sh4_cycles) {
    g_sample_acc += sh4_cycles * 441u;
    while (g_sample_acc >= SAMPLE_UNIT) {
        g_sample_acc -= SAMPLE_UNIT;
        arm7_run(&g_arm, ARM_PER_SAMPLE);
        mix_sample();
        timers_step();
        irq_raise(1u << 10); /* sample interval */
        g_stats.samples++;
    }
    g_stats.arm_instructions = g_arm.instructions;
}

/* ---- second-core mode ---------------------------------------------------------------
 *
 * The SH-4 thread posts each line's cycles (aica_post) and a worker thread on
 * another core runs aica_run for them in the same order, one or more lines
 * behind. That is exact because the SH-4 only sees the AICA through
 * aica_sync(), which waits until the worker has run every posted line (so the
 * state is the one the SH-4 would see single-threaded) and is called before
 * every register access, sound RAM read and pointer (DMA) access. SH-4 stores
 * to sound RAM do not wait: they go into the same queue and the worker applies
 * them between the lines exactly where they happened (the game streams audio
 * into sound RAM, about 300 word stores per frame). The RTC is read from the
 * SH-4 thread's own copy of the sample clock. The one thing that cannot be
 * delayed is an AICA -> SH-4 interrupt; SA never enables one (MCIEB stays 0
 * over a whole play session). If one happens anyway it reaches the SH-4 at its
 * next line (aica_post, never aica_sync: an SH-4 load or store from AICA space
 * does not raise it mid-block) and is counted in late_irqs.
 *
 * Idle worker: with a park hook (aica_set_hooks) it blocks after a short
 * spin instead of burning its core (on the Old 3DS core 1 has a CPU-time
 * budget shared with system modules, and HOME/sleep leave it idle). The
 * hand-off is a Dekker pair with sequentially consistent atomics: the worker
 * sets g_worker_parked, then re-reads g_q_w; the SH-4 thread publishes g_q_w,
 * then (fence) reads g_worker_parked and kicks. Either the worker sees the new
 * work or the SH-4 thread sees the flag; the park primitive keeps a kick that
 * arrives before the wait. Kicks: every 64 posts, before any wait, at the end
 * of a frame and at stop. Waits on the SH-4 side call the wait hook after a
 * short spin, so a worker sharing the core can always run. None of this
 * changes what the worker computes or in which order. */

/* op 0: run one line (a = SH-4 cycles); op 1, 2 or 4: an SH-4 store of that
 * many bytes to sound RAM (a = offset, v = value), applied in program order. */
typedef struct AicaOp { u32 op, a, v; } AicaOp;
#define AICA_Q 8192
static AicaOp g_q[AICA_Q];
static u32 g_q_w, g_q_r;       /* operations posted / done, wrap freely */

static u32 g_worker_quit;
static u32 g_worker_parked;
static volatile u32 g_worker_state; /* AW_* (aica.h), for the hang report */
static void (*g_park)(void), (*g_kick)(void), (*g_wait)(void);
int g_aica_threaded;
u64 g_aica_worker_ticks;
u64 g_aica_wait_ticks, g_aica_qfull_ticks, g_aica_qfull_post_ticks;
#ifdef SA_HWTEST
void (*g_aica_wait_note)(u32 kind, u64 ticks); /* aica.h: the hardware test's wait histogram */
#define AICA_WAIT_NOTE(k, dt) do { if (g_aica_wait_note && g_prof_clock) g_aica_wait_note((k), (dt)); } while (0)
#endif
u32 g_aica_qfull, g_aica_qmax, g_aica_naps, g_aica_kicks;

static inline void cpu_relax(void) {
#if defined(__arm__)
    __asm__ volatile("yield");
#elif defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#endif
}

void aica_set_hooks(void (*park)(void), void (*kick)(void), void (*wait)(void)) {
    g_park = park;
    g_kick = kick;
    g_wait = wait;
}

void aica_debug_queue(u32 *w, u32 *r, u32 *parked) {
    *w = __atomic_load_n(&g_q_w, __ATOMIC_RELAXED);
    *r = __atomic_load_n(&g_q_r, __ATOMIC_RELAXED);
    *parked = __atomic_load_n(&g_worker_parked, __ATOMIC_RELAXED);
}

void aica_worker_diag(AicaWorkerDiag *d) {
    aica_debug_queue(&d->q_w, &d->q_r, &d->parked);
    d->state = g_worker_state;
    d->threaded = (u32)g_aica_threaded;
    d->quit = __atomic_load_n(&g_worker_quit, __ATOMIC_RELAXED);
    d->naps = g_aica_naps;
    d->kicks = g_aica_kicks;
}

static inline void worker_kick(void) {
    if (!g_kick) return;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (__atomic_load_n(&g_worker_parked, __ATOMIC_SEQ_CST)) { g_aica_kicks++; g_kick(); }
}

void aica_kick(void) { if (g_aica_threaded) worker_kick(); }

/* One step of an SH-4-side wait for the worker: spin a little, then kick and
 * yield through the platform hook now and then. */
static inline void wait_pause(u32 n) {
    if (g_wait && n >= 1024 && (n & 63) == 0) { worker_kick(); g_wait(); g_emu_wakes++; }
    else cpu_relax();
}

static void take_irq_req(void) {
    u32 req = __atomic_exchange_n(&g_irq_req, 0u, __ATOMIC_ACQUIRE);
    if (req == 1) holly_raise_ext(0x2);
    else if (req == 2) holly_clear_ext(0x2);
}

/* Queue full (the worker is far behind): wait, timed exactly. */
static u64 __attribute__((noinline)) q_wait_space(u32 w) {
    u64 t0 = g_prof_clock ? g_prof_clock() : 0;
    u32 where = emu_where_set(EW_AICA_QFULL);
    g_aica_qfull++;
    worker_kick();
    for (u32 n = 0; w - __atomic_load_n(&g_q_r, __ATOMIC_ACQUIRE) >= AICA_Q; n++) wait_pause(n);
    g_emu_where = where;
    u64 dt = g_prof_clock ? g_prof_clock() - t0 : 0;
    g_aica_qfull_ticks += dt;
    g_prof_exact += dt;
#ifdef SA_HWTEST
    AICA_WAIT_NOTE(AICA_WAIT_QFULL, dt);
#endif
    return dt;
}

static inline u64 q_push(u32 op, u32 a, u32 v) {
    u32 w = g_q_w, d = w - __atomic_load_n(&g_q_r, __ATOMIC_ACQUIRE);
    u64 waited = 0;
    if (UNLIKELY(d >= AICA_Q)) waited = q_wait_space(w);
    if (d > g_aica_qmax) g_aica_qmax = d;
    AicaOp *e = &g_q[w % AICA_Q];
    e->op = op;
    e->a = a;
    e->v = v;
    __atomic_store_n(&g_q_w, w + 1, __ATOMIC_RELEASE);
    if ((w & 63) == 63) worker_kick();
    return waited;
}

#if AICA_RT
static u32 g_rt_beat;          /* aica_post calls in the real-time mode (the producer's view of the SH-4's progress) */
static int g_rt_depth;         /* SH-4 thread: aica_rt_hold nesting */
static void rt_store_queued(u32 off, u32 v, int size);
#endif

void aica_post(u32 sh4_cycles) {
#if AICA_RT
    if (g_aica_rt) { /* the real-time clock: no time for the sound side; the RTC's clock and the beat only */
        g_main_acc += sh4_cycles * 441u;
        g_main_samples += g_main_acc / SAMPLE_UNIT;
        g_main_acc %= SAMPLE_UNIT;
        __atomic_store_n(&g_rt_beat, g_rt_beat + 1, __ATOMIC_RELAXED);
        if (g_aica_rt_tick) g_aica_rt_tick(sh4_cycles);
        if (__atomic_load_n(&g_irq_req, __ATOMIC_RELAXED)) take_irq_req();
        return;
    }
#endif
    if (!g_aica_threaded) { aica_run(sh4_cycles); return; }
    g_main_acc += sh4_cycles * 441u;
    g_main_samples += g_main_acc / SAMPLE_UNIT;
    g_main_acc %= SAMPLE_UNIT;
    u64 waited = q_push(0, sh4_cycles, 0);
    if (waited) g_aica_qfull_post_ticks += waited;
    if (__atomic_load_n(&g_irq_req, __ATOMIC_RELAXED)) take_irq_req();
}

/* An SH-4 store to sound RAM, exactly as single-threaded mem.c does it. */
static void aram_store(u32 off, u32 v, u32 size) {
    if (UNLIKELY(g_run_n)) run_sync_all(); /* (never inside a piece today: the stores are applied between them) */
    if (UNLIKELY(g_lz_on) && !AICA_PLANT(12)) lz_store(off, size);
    g_arm_wake = 1;
    if (off < g_arm7_code_end) g_arm7_recheck = 1;
    memcpy(g_aram + off, &v, size);
#if AICA_RT
    if (UNLIKELY(g_aica_rt) && !AICA_PLANT(56)) g_rg[(off & (ARAM_SIZE - 1)) >> 5] |= 1; /* the stream mute: new data */
#endif
#ifndef __3DS__
    if (UNLIKELY(g_aica_stream_check)) stream_store(off);
#endif
}

#if AICA_BULK
/* ---- the AICA DMA in one piece (aica.h aica_aram_write_bulk)
 *
 * The console's profile of the play app (2.0% of the main thread, plus most
 * of the 14.9 ms a second the main thread waited for the sound worker) was the AICA DMA of the ADX streams' PCM: about
 * 16 KB a ring refill, stored word by word through the generic store path (mem_write32 -> area_write ->
 * aica_aram_write), each word an operation of the worker's queue or, with the real-time clock, a store under a hold of
 * the sound side that first waited for the producer's chunk to end. Here the transfer is one queue operation (op
 * AICA_OP_BULK: a = the sound RAM offset, v = the length) whose bytes sit in g_qp, a ring the SH-4 thread fills and the
 * operation's consumer empties in queue order. Applying it does what the word stores do, in the same place of the
 * queue: the same bytes, g_arm_wake, the ARM7 code check (the lowest word decides: off < g_arm7_code_end), the stream
 * mute's bit per 32-byte block, the host's stream-check record per word. Nothing between two of the old word stores
 * could see one of them without the next (no line operation runs between them: they were consecutive in the queue,
 * or all under one hold). */
#define AICA_OP_BULK 8u
#define QP_SIZE (128u << 10)        /* bytes; a power of two. A transfer of more than half of it takes the old path */
static u8 g_qp[QP_SIZE] __attribute__((aligned(32)));
static u32 g_qp_w;                  /* SH-4 thread: payload bytes queued (wraps freely) */
static u32 g_qp_r;                  /* the consumer: payload bytes applied (release; the SH-4 thread's room check acquires) */
int g_aica_bulk = 1;
u32 g_aica_bulk_n, g_aica_bulk_fall;
u64 g_aica_bulk_bytes;

static void aram_store_bulk(u32 off, const u8 *src, u32 n) {
    if (UNLIKELY(g_run_n)) run_sync_all(); /* as aram_store */
    if (UNLIKELY(g_lz_on) && !AICA_PLANT(13)) lz_store(off, n);
    g_arm_wake = 1;
    if (off < g_arm7_code_end) g_arm7_recheck = 1;
    memcpy(g_aram + off, src, n);
#if AICA_RT
    if (UNLIKELY(g_aica_rt))
        for (u32 b = off >> 5, e = (off + n - 1) >> 5; b <= e; b++) g_rg[b] |= 1; /* the stream mute: new data */
#endif
#ifndef __3DS__
    if (UNLIKELY(g_aica_stream_check))
        for (u32 i = 0; i < n; i += 4) stream_store(off + i);
#endif
}

/* the consumer (the worker, or the holder of the real-time clock's sound side): one bulk operation */
static void qp_apply(u32 off, u32 n) {
    const u32 r = __atomic_load_n(&g_qp_r, __ATOMIC_RELAXED); /* only the consumer writes it */
    aram_store_bulk(off, g_qp + (r & (QP_SIZE - 1u)), n);
    __atomic_store_n(&g_qp_r, r + n, __ATOMIC_RELEASE);
}
#endif

/* the consumer: one store operation of the queue (op 1, 2, 4: a word store; AICA_OP_BULK: a transfer) */
static inline void q_apply_store(const AicaOp *e) {
#if AICA_BULK
    if (e->op == AICA_OP_BULK) { qp_apply(e->a, e->v); return; }
#endif
    aram_store(e->a, e->v, e->op);
}

void aica_aram_write(u32 off, u32 v, int size) {
    DBG(if (g_dbg && dbg_in() && getenv("SA_AICA_DBG_SH4")) fprintf(g_dbg, "A %llu %06X %d %08X\n", (unsigned long long)g_stats.samples, off, size, v));
#if AICA_RT
    if (g_aica_rt) {
        if (g_rt_depth) aram_store(off, v, (u32)size); /* the SH-4 holds the sound side (its queue is empty) */
        else rt_store_queued(off, v, size);
        return;
    }
#endif
    if (g_aica_threaded) q_push((u32)size, off, v); /* no wait: the worker applies it in order */
    else aram_store(off, v, (u32)size);
}

u32 g_aica_syncs, g_aica_sync_waits;

void aica_sync_slow(void) {
#if AICA_RT
    if (g_aica_rt) { aica_rt_hold(); aica_rt_release(); return; } /* the SH-4's stores applied; no wait for time */
#endif
    g_aica_syncs++;
    if (__atomic_load_n(&g_q_r, __ATOMIC_ACQUIRE) != g_q_w) {
        /* The worker was behind: the SH-4 thread waits. Timed exactly (it
         * happens inside sh4_run, whose sampled timing would scale it by 8). */
        u64 t0 = g_prof_clock ? g_prof_clock() : 0;
        u32 where = emu_where_set(EW_AICA_SYNC);
        g_aica_sync_waits++;
        worker_kick();
        for (u32 n = 0; __atomic_load_n(&g_q_r, __ATOMIC_ACQUIRE) != g_q_w; n++) wait_pause(n);
        g_emu_where = where;
        if (g_prof_clock) {
            u64 dt = g_prof_clock() - t0;
            g_aica_wait_ticks += dt;
            g_prof_exact += dt;
#ifdef SA_HWTEST
            AICA_WAIT_NOTE(AICA_WAIT_SYNC, dt);
#endif
        }
    }
    /* A request the worker posted (g_irq_req) is not taken here: aica_sync
     * runs inside guest loads and stores (generated blocks, natives), and
     * raising the Holly interrupt there would set irq_dirty in the middle of
     * a block. aica_post takes it at the line boundary, as the comment above
     * aica_worker says. */
}

void aica_worker(void (*idle)(void)) {
    u32 spins = 0, n = 0;
    g_worker_state = AW_RUN;
    for (;;) {
        u32 r = g_q_r;
        if (r == __atomic_load_n(&g_q_w, __ATOMIC_ACQUIRE)) {
            if (__atomic_load_n(&g_worker_quit, __ATOMIC_ACQUIRE)) break;
            if (g_park) {
                if (++spins >= 512) {
                    spins = 0;
                    __atomic_store_n(&g_worker_parked, 1u, __ATOMIC_SEQ_CST);
                    if (__atomic_load_n(&g_q_w, __ATOMIC_SEQ_CST) == r &&
                        !__atomic_load_n(&g_worker_quit, __ATOMIC_SEQ_CST)) {
                        g_aica_naps++;
                        g_worker_state = AW_PARKED;
                        g_park(); /* may also return without a kick (a timed park): the loop looks again */
                        g_worker_state = AW_RUN;
                    }
                    __atomic_store_n(&g_worker_parked, 0u, __ATOMIC_SEQ_CST);
                } else cpu_relax();
            } else if (idle && ++spins >= 4096) {
                spins = 0;
                g_aica_naps++;
                idle();
            } else cpu_relax();
            continue;
        }
        spins = 0;
        /* busy time on every 8th line, scaled (the clock may be a system call) */
        int timed = g_prof_clock && (++n & 7) == 0;
        u64 t0 = timed ? g_prof_clock() : 0;
        const AicaOp *e = &g_q[r % AICA_Q];
        if (e->op == 0) {
            g_defer_irq = 1;
            aica_run(e->a);
            g_defer_irq = 0;
        } else q_apply_store(e);
        if (timed) /* read by the SH-4 thread: no torn 64-bit value */
            __atomic_store_n(&g_aica_worker_ticks, g_aica_worker_ticks + 8 * (g_prof_clock() - t0), __ATOMIC_RELAXED);
        __atomic_store_n(&g_q_r, r + 1, __ATOMIC_RELEASE);
    }
    g_worker_state = AW_EXITED;
}

void aica_set_threaded(int on) {
    aica_sync();
    if (__atomic_load_n(&g_irq_req, __ATOMIC_RELAXED)) take_irq_req(); /* (between frames) */
    g_main_acc = g_sample_acc;
    g_main_samples = g_stats.samples;
    g_aica_threaded = on;
    if (on) __atomic_store_n(&g_worker_quit, 0u, __ATOMIC_RELEASE);
}

#if AICA_RT
static void rt_stop_producer(void);
#endif

void aica_stop_worker(void) {
#if AICA_RT
    if (g_aica_rt && g_aica_threaded) { rt_stop_producer(); return; }
#endif
    aica_sync();
    /* a request the worker posted after the last line: single-threaded
     * aica_post never looks for one again */
    if (__atomic_load_n(&g_irq_req, __ATOMIC_RELAXED)) take_irq_req();
    g_aica_threaded = 0;
    __atomic_store_n(&g_worker_quit, 1u, __ATOMIC_SEQ_CST);
    if (g_kick) g_kick(); /* a parked worker wakes up and returns */
}

#if AICA_RT
/* ---- the real-time sound clock (aica.h) ------------------------------------------------
 *
 * Ownership: the sound side (registers, channels, ARM7, sound RAM, the queue's read end) belongs to whoever holds
 * g_rt_lock: the producer for one chunk of RT_CHUNK samples at a time, or the SH-4 thread for one access (or one
 * AICA DMA). The SH-4 thread asks with g_rt_want, and the producer lets it in before its next chunk. In the host
 * simulation both are the SH-4 thread (g_aica_threaded 0: no lock). Whoever takes the sound side first applies the
 * SH-4's queued stores, so every access sees them in program order.
 *
 * The window (sound RAM 0x13000-0x13FFF: the driver's mailbox 0x13400 and status table 0x13A00, nearly all of the
 * SH-4's sound reads) is published after every chunk as a copy with the count of stores it contains (a single-writer
 * seqlock over two buffers: a reader never waits). An SH-4 read takes the bytes of its own stores that the copy does
 * not contain yet from its own record (g_rt_view / g_rt_pend), the rest from the copy: what a single-threaded run
 * would show at the copy's sample, plus the SH-4's later stores. */
int g_aica_rt;
void (*g_aica_rt_tick)(u32 sh4_cycles);
AicaRtStats g_aica_rt_stats;
AicaRtWorkerStats g_aica_rt_wstats;
#define RT_WIN_LO 0x13000u
#define RT_WIN_N 0x1000u
#define RT_CHUNK 64u
typedef struct RtSnap { u64 rseq; u8 b[RT_WIN_N]; } RtSnap;
static RtSnap g_snap[2];
static u32 g_snap_seq;          /* even: g_snap[(seq >> 1) & 1] is the newest copy; odd: the other one is being written */
static u8 g_rt_view[RT_WIN_N];  /* SH-4 thread: the bytes of its own last stores into the window */
static u64 g_rt_pend[RT_WIN_N]; /* SH-4 thread: g_rt_wseq after its last store into that byte (0: none) */
static u64 g_rt_wseq;           /* SH-4 thread: stores queued in this mode */
static u64 g_rt_rseq;           /* the holder: stores applied in this mode */
static u32 g_rt_lock, g_rt_want;

static inline int rt_trylock(void) {
    u32 z = 0;
    return __atomic_compare_exchange_n(&g_rt_lock, &z, 1u, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
}
static inline void rt_unlock(void) { __atomic_store_n(&g_rt_lock, 0u, __ATOMIC_RELEASE); }

/* the holder: apply the SH-4's queued stores in order */
static void rt_drain(void) {
    u32 r = g_q_r, w = __atomic_load_n(&g_q_w, __ATOMIC_ACQUIRE);
    if (r == w) return;
    for (; r != w; r++) q_apply_store(&g_q[r % AICA_Q]);
    g_aica_rt_stats.ops += (u32)(w - g_q_r);
    g_rt_rseq += (u32)(w - g_q_r);
    __atomic_store_n(&g_q_r, r, __ATOMIC_RELEASE);
}

/* the holder: publish the window */
static void rt_publish(void) {
    u32 s = g_snap_seq;
    RtSnap *d = &g_snap[((s >> 1) + 1) & 1];
    __atomic_store_n(&g_snap_seq, s + 1, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_SEQ_CST); /* the odd count is visible before the buffer changes */
    d->rseq = g_rt_rseq;
    memcpy(d->b, g_aram + RT_WIN_LO, RT_WIN_N);
    __atomic_store_n(&g_snap_seq, s + 2, __ATOMIC_RELEASE);
}

static void rt_store_queued(u32 off, u32 v, int size) {
    u32 w = g_q_w;
    if (UNLIKELY(w - __atomic_load_n(&g_q_r, __ATOMIC_ACQUIRE) >= AICA_Q)) { /* full: apply them here */
        g_aica_rt_stats.qfull++;
        aica_rt_hold();
        aica_rt_release();
    }
    u32 wo = off - RT_WIN_LO;
    if (wo < RT_WIN_N) {
        for (int i = 0; i < size && wo + (u32)i < RT_WIN_N; i++) {
            g_rt_view[wo + (u32)i] = (u8)(v >> (8 * i));
            g_rt_pend[wo + (u32)i] = g_rt_wseq + 1;
        }
    }
    AicaOp *e = &g_q[w % AICA_Q];
    e->op = (u32)size;
    e->a = off;
    e->v = v;
    g_rt_wseq++;
    __atomic_store_n(&g_q_w, w + 1, __ATOMIC_RELEASE);
}

void aica_rt_hold(void) {
    if (g_rt_depth++) return;
    g_aica_rt_stats.holds++;
    if (g_aica_threaded && !rt_trylock()) {
        u64 t0 = g_prof_clock ? g_prof_clock() : 0;
        u32 where = emu_where_set(EW_AICA_SYNC);
        __atomic_store_n(&g_rt_want, 1u, __ATOMIC_SEQ_CST);
        for (u32 n = 0; !rt_trylock(); n++) wait_pause(n);
        __atomic_store_n(&g_rt_want, 0u, __ATOMIC_RELEASE);
        g_emu_where = where;
        g_aica_rt_stats.hold_waits++;
        if (g_prof_clock) {
            u64 dt = g_prof_clock() - t0;
            g_aica_rt_stats.hold_wait_ticks += dt;
            g_aica_wait_ticks += dt;
            g_prof_exact += dt;
#ifdef SA_HWTEST
            AICA_WAIT_NOTE(AICA_WAIT_HOLD, dt);
#endif
        }
    }
    rt_drain();
}

void aica_rt_release(void) {
    if (--g_rt_depth) return;
    rt_publish(); /* no later window read is older than what this access saw */
    if (g_aica_threaded) rt_unlock();
}

u32 aica_rt_aram_read(u32 off, int size) {
    u32 v = 0, wo = off - RT_WIN_LO;
    if (g_rt_depth || wo >= RT_WIN_N || wo + (u32)size > RT_WIN_N) {
        if (!g_rt_depth) g_aica_rt_stats.other_reads++;
        aica_rt_hold();
        memcpy(&v, g_aram + off, (size_t)size);
        aica_rt_release();
        return v;
    }
    g_aica_rt_stats.win_reads++;
    u8 b[4];
    u64 rs;
    for (;;) {
        u32 s1 = __atomic_load_n(&g_snap_seq, __ATOMIC_ACQUIRE);
        const RtSnap *src = &g_snap[(s1 >> 1) & 1];
        rs = src->rseq;
        memcpy(b, src->b + wo, (size_t)size);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (__atomic_load_n(&g_snap_seq, __ATOMIC_RELAXED) - (s1 & ~1u) <= 2) break;
    }
    int own = 0;
    for (int i = 0; i < size; i++)
        if (g_rt_pend[wo + (u32)i] > rs) { b[i] = g_rt_view[wo + (u32)i]; own = 1; }
    g_aica_rt_stats.win_own += (u32)own;
    memcpy(&v, b, (size_t)size);
    return v;
}

void aica_rt_set(int on) {
    on = on != 0;
    if (on == g_aica_rt) return;
    aica_sync(); /* emulated clock: the worker has run everything posted; real: the SH-4's stores are applied */
    if (on) {
        if (__atomic_load_n(&g_irq_req, __ATOMIC_RELAXED)) take_irq_req();
        g_main_acc = g_sample_acc;
        g_main_samples = g_stats.samples;
        g_rt_wseq = g_rt_rseq = 0;
        g_rt_depth = 0;
        memset(g_rt_pend, 0, sizeof(g_rt_pend));
        g_snap_seq = 0;
        g_snap[0].rseq = 0;
        memcpy(g_snap[0].b, g_aram + RT_WIN_LO, RT_WIN_N);
        memset(g_rg, 0, sizeof(g_rg));
        memset(g_rg_ring, 0, sizeof(g_rg_ring));
        memset(g_rg_cur, 0, sizeof(g_rg_cur));
        memset(g_rg_fed, 0, sizeof(g_rg_fed));
        memset(g_rg_fed0, 0, sizeof(g_rg_fed0));
        memset(g_rg_lap, 0, sizeof(g_rg_lap));
        memset(g_rg_mute, 0, sizeof(g_rg_mute));
        memset(g_rg_gain, 64, sizeof(g_rg_gain));
        g_aica_rt = 1;
    } else {
        aica_rt_hold();
        g_aica_rt = 0;
        g_rt_depth = 0;
        if (g_aica_threaded) rt_unlock();
    }
}

/* the producer: one chunk under the lock (0 if the worker must stop) */
static int rt_take(void) {
    if (!g_aica_threaded) return 1;
    for (;;) {
        if (__atomic_load_n(&g_worker_quit, __ATOMIC_ACQUIRE)) return 0;
        if (!__atomic_load_n(&g_rt_want, __ATOMIC_ACQUIRE) && rt_trylock()) return 1;
        cpu_relax();
    }
}

/* the worker's piece clock (aica_rt_worker sets it from its output's hooks; NULL: pieces are not timed) */
static u32 (*g_rt_ticks)(void);
static u32 g_rt_stall_ticks;

u32 aica_rt_produce(u32 n) {
    u32 done = 0;
    while (done < n) {
        u32 k = n - done > RT_CHUNK ? RT_CHUNK : n - done;
        if (!rt_take()) break;
        const u32 t0 = g_rt_ticks ? g_rt_ticks() : 0;
        rt_drain();
        g_defer_irq = g_aica_threaded; /* on the worker, Holly is the SH-4 thread's: aica_post takes the request */
        const int runs = run_begin(k);
        for (u32 i = 0; i < k; i++) {
            arm7_run(&g_arm, ARM_PER_SAMPLE);
            if (runs) g_run_n++; /* the channels owe this sample: run_end, or a register access that would see it */
            else mix_sample();
            timers_step();
            irq_raise(1u << 10); /* sample interval */
            g_stats.samples++;
        }
        if (runs) run_end();
        g_defer_irq = 0;
        g_stats.arm_instructions = g_arm.instructions;
        rt_publish();
        g_aica_rt_stats.chunks++;
        g_aica_rt_stats.samples += k;
        if (g_rt_ticks) { /* log only: the time this piece held the sound side */
            AicaRtWorkerStats *w = &g_aica_rt_wstats;
            const u32 dt = g_rt_ticks() - t0;
            w->busy_ticks += dt;
            if (dt > g_rt_stall_ticks) { w->stalls++; w->stall_ticks += dt; }
            if (dt > __atomic_load_n(&w->piece_max_ticks, __ATOMIC_RELAXED))
                __atomic_store_n(&w->piece_max_ticks, dt, __ATOMIC_RELAXED);
        }
        if (g_aica_threaded) rt_unlock();
        done += k;
    }
    return done;
}

void aica_rt_service(void) {
    if (__atomic_load_n(&g_q_r, __ATOMIC_ACQUIRE) == __atomic_load_n(&g_q_w, __ATOMIC_ACQUIRE)) return;
    if (!rt_take()) return;
    rt_drain();
    if (g_aica_threaded) rt_unlock();
}

int aica_rt_quit(void) { return (int)__atomic_load_n(&g_worker_quit, __ATOMIC_ACQUIRE); }
u32 aica_rt_beat(void) { return __atomic_load_n(&g_rt_beat, __ATOMIC_RELAXED); }

/* The SH-4 thread at exit: keep the sound side (the lock stays taken, so the producer cannot start another chunk)
 * and tell the worker to return. */
static void rt_stop_producer(void) {
    aica_rt_hold();
    __atomic_store_n(&g_worker_quit, 1u, __ATOMIC_SEQ_CST);
    if (__atomic_load_n(&g_irq_req, __ATOMIC_RELAXED)) take_irq_req();
    g_aica_threaded = 0;
    g_rt_depth = 0;
    if (g_kick) g_kick();
}

/* The worker's next piece: every sample it made. What was not mixed (g_aica_mix 0, config mix=0) goes out as silence: the
 * queue's depth alone paces the clock, and with nothing in it the sound side would run as fast as the core can. */
static u32 rt_piece(s16 *buf, u32 want) {
    const u32 made = aica_rt_produce(want), n = aica_pop_audio(buf, made);
    if (n < made) memset(buf + n * 2, 0, (made - n) * 2 * sizeof buf[0]);
    return made;
}

void aica_rt_worker(const AicaRtOut *o, u32 target, u32 chunk, u32 hold_us) {
    static s16 buf[2048 * 2];
    if (chunk > 2048) chunk = 2048;
    u32 tail = chunk / 4 ? chunk / 4 : 1;
    u32 last_beat = aica_rt_beat();
    u64 t_beat = o->now_us();
    int held = 0, start = AICA_RT_PUT_RESUME;
    g_rt_stall_ticks = o->ticks_per_ms * 3u;
    g_rt_ticks = o->ticks;
    g_worker_state = AW_RUN;
    while (!aica_rt_quit()) {
        u64 now = o->now_us();
        u32 b = aica_rt_beat();
        if (b != last_beat) { last_beat = b; t_beat = now; }
        int stale = now - t_beat > hold_us; /* the SH-4 has not let time pass for hold_us: a stall (a disc load) */
        if (stale && !held) {
            /* hold the clock: a short last piece that fades out, then nothing until the SH-4 goes on */
            u32 n = rt_piece(buf, tail);
            if (n) o->put(buf, n, AICA_RT_PUT_END);
            held = 1;
            start = AICA_RT_PUT_RESUME;
            g_aica_rt_wstats.holds++;
            continue;
        }
        if (held && !stale) held = 0;
        if (held || o->depth() >= target) {
            aica_rt_service();
            o->idle();
            continue;
        }
        u32 n = rt_piece(buf, chunk);
        if (n) {
            o->put(buf, n, start);
            if (start) g_aica_rt_wstats.starts++;
            start = 0;
            g_aica_rt_wstats.puts++;
            g_aica_rt_wstats.frames += n;
        }
    }
    g_rt_ticks = NULL;
    g_worker_state = AW_EXITED;
}
#endif

#if AICA_BULK
/* SH-4 thread: queue a transfer (the payload copied into g_qp, one operation per piece up to the ring's end). 0 when the
 * ring or (real-time clock) the queue has no room: nothing was queued. */
static int qp_push(u32 off, const u8 *src, u32 n) {
    const u32 w = g_qp_w;
    if (w - __atomic_load_n(&g_qp_r, __ATOMIC_ACQUIRE) + n > QP_SIZE) return 0;
    const u32 pos = w & (QP_SIZE - 1u), k = QP_SIZE - pos < n ? QP_SIZE - pos : n;
#if AICA_RT
    if (g_aica_rt) {
        /* the real-time clock's queue (rt_store_queued's rules: program order, g_rt_wseq counts every operation) */
        const u32 qw = g_q_w;
        if (qw - __atomic_load_n(&g_q_r, __ATOMIC_ACQUIRE) + 2u > AICA_Q) return 0;
        memcpy(g_qp + pos, src, k);
        if (k < n) memcpy(g_qp, src + k, n - k);
        g_qp_w = w + n;
        AicaOp *e = &g_q[qw % AICA_Q];
        e->op = AICA_OP_BULK; e->a = off; e->v = k;
        u32 nw = qw + 1;
        if (k < n) {
            e = &g_q[nw % AICA_Q];
            e->op = AICA_OP_BULK; e->a = off + k; e->v = n - k;
            nw++;
        }
        g_rt_wseq += nw - qw;
        __atomic_store_n(&g_q_w, nw, __ATOMIC_RELEASE);
        return 1;
    }
#endif
    /* the worker's queue (emulated clock): q_push waits for room as the word stores' pushes would */
    memcpy(g_qp + pos, src, k);
    if (k < n) memcpy(g_qp, src + k, n - k);
    g_qp_w = w + n;
    q_push(AICA_OP_BULK, off, k);
    if (k < n) q_push(AICA_OP_BULK, off + k, n - k);
    return 1;
}

int aica_aram_write_bulk(u32 off, const u8 *src, u32 n) {
    if (!g_aica_bulk || !n || ((off | n) & 3u) || n > QP_SIZE / 2 || off >= ARAM_SIZE || n > ARAM_SIZE - off) return 0;
    int done;
#if AICA_RT
    if (g_aica_rt) {
        if (g_rt_depth) { aram_store_bulk(off, src, n); done = 1; }      /* the SH-4 holds the sound side: at once */
        else if (off < RT_WIN_LO + RT_WIN_N && off + n > RT_WIN_LO) done = 0; /* the window (its read overlay): word stores */
        else done = qp_push(off, src, n);
    } else
#endif
    if (g_aica_threaded) done = qp_push(off, src, n);
    else { aram_store_bulk(off, src, n); done = 1; }
    if (done) { g_aica_bulk_n++; g_aica_bulk_bytes += n; }
    else g_aica_bulk_fall++;
    return done;
}
#endif

const AicaStats *aica_stats(void) { return &g_stats; }

void aica_set_quiet(int mode) {
#ifdef AICA_DEBUG
    mode = 0; /* the debug logs read every channel's output */
#endif
    mode = mode < 0 ? 0 : mode > AICA_QUIET_MAX ? AICA_QUIET_MAX : mode;
    if (mode < 3) for (u64 m = g_lz_on; m; m &= m - 1) lz_off(__builtin_ctzll(m));
    g_aica_quiet = mode;
}
int aica_get_quiet(void) { return g_aica_quiet; }

/* State hash for dc_extra_hash (call after aica_sync): registers, channels,
 * interrupt and timer state, the ARM7's registers (not its counters or
 * idle-loop bookkeeping) and the mixed output. */
u32 aica_state_hash(void) {
    if (!AICA_PLANT(11)) lz_pay_all(); /* the lazy channels' owed decoding (they stay lazy) */
    u32 h = 2166136261u;
#ifdef DC_LINE_HASH
    g_line = SH_START(1);
#endif
#define H(w) (STATE_LINE((u32)(w)), h = (h ^ (u32)(w)) * 16777619u)
    for (u32 i = 0; i < sizeof(g_regs); i += 4) { u32 w; memcpy(&w, g_regs + i, 4); H(w); }
    for (int c = 0; c < 64; c++) {
        const Chan *ch = &g_ch[c];
        H(ch->active); H(ch->pos); H(ch->frac); H(ch->adpcm_s); H(ch->adpcm_step); H(ch->loop_s);
        H(ch->loop_step); H(ch->loop_saved); H(ch->last); H(ch->eg); H(ch->sgc); H(ch->lp);
    }
    H(g_active); H(g_active >> 32); H(g_scipd); H(g_mcipd); H(g_sh4_irq); H(g_sample_acc);
    for (int t = 0; t < 3; t++) H(g_timer_acc[t]);
    H(g_stats.samples); H(g_stats.samples >> 32);
    const Arm7 *a = &g_arm;
    for (int i = 0; i < 16; i++) H(a->r[i]);
    H(a->cpsr); H(a->spsr);
    for (int i = 0; i < 6; i++) { H(a->bank_r13[i]); H(a->bank_r14[i]); H(a->bank_spsr[i]); }
    for (int i = 0; i < 5; i++) { H(a->fiq_r8_12[i]); H(a->usr_r8_12[i]); }
    H(a->fiq_line); H(a->running);
    STATE_LINE(g_mix_line);
    H(g_mix_hash);
#undef H
    return h;
}
void aica_set_rtc_base(u32 base) { g_rtc_base = base; }
u32 aica_get_rtc_base(void) { return g_rtc_base; }

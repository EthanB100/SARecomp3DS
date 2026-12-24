/* Dreamcast hardware model: Holly system bus, SH-4 on-chip peripherals,
 * interrupt routing, timers, video timing, DMA engines and the Maple bus.
 * Rendering itself lives in ta.c, BIOS services in hle.c. */
#include "core/hw/dc_hw.h"
#include "core/census.h"
#include "core/hw/mem.h"
#include "core/sh4.h"
#include "core/hw/hle.h"
#include "core/video/ta.h"
#include "core/sound/aica.h"
#include "core/recomp.h"
#include "core/hw/vmu.h"
#include "core/idle_skip.h"
#include "core/hw/gameid.h"
#include "core/hw/snapcopy.h"
#include "core/game/fps60.h"
#include "core/fast/fast.h"
#include "core/natives/movie_native.h"
#ifndef __3DS__
#include "core/fast/irqsync.h" /* U1 research mode (host only, off by default) */
#include "platform/host/dnstats.h" /* SA_DN_STATS (host only): the channel-2 DMA's source */
#endif

/* The fast runtime (fast.h): in fast mode the device raises never set irq_dirty (no block, chain or native leaves
 * because of an event; the runtime takes interrupts at its stops and the code's unmask points). FAST_ON was 0 at
 * compile time in the exact engine's 3DS builds (no longer made). */
#if FAST_RT
#define FAST_ON (g_fast)
#else
#define FAST_ON 0
#endif
#define IRQ_DIRTY() do { if (!FAST_ON) g_cpu.irq_dirty = 1; } while (0)

#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#define CPU_HZ DC_CPU_HZ

static u32 g_holly[0x10000 / 4];       /* 0x005F0000 - 0x005FFFFF */
u32 g_p4[256][64];                     /* 0xFFxx0000 + (0..0xFF); dc_hw.h reads QACR0/1 inline */
static u8  g_flash[0x20000];

static DcStats g_stats;
static DcInput g_input;
#ifndef __3DS__
static DcInput g_pad_polled; /* what the game's last Maple GET_CONDITION returned (host logs only, nothing reads it back) */
void (*g_maple_pad_hook)(DcInput *in); /* host stepx.c: sees (and may replace) each GET_CONDITION's pad */
static u32 g_ta_ep[3] = {2166136261u, 2166136261u, 2166136261u}; /* host stepx.c: the TA stream since dc_ta_ep_take */
#endif
void (*g_line_hook)(void);
u64 (*g_prof_clock)(void);
u64 g_prof_sh4, g_prof_aica;
u64 g_prof_exact; /* ticks of work timed exactly inside sh4_run (platform render) */
volatile u32 g_emu_where, g_emu_wakes; /* dc_hw.h: the hang report's breadcrumb */

#define HREG(a) g_holly[((a) & 0xFFFF) >> 2]
#define P4REG(a) g_p4[((a) >> 16) & 0xFF][((a) & 0xFF) >> 2]

/* Holly register addresses */
#define SB_C2DSTAT  0x005F6800u
#define SB_C2DLEN   0x005F6804u
#define SB_C2DST    0x005F6808u
#define SB_LMMODE0  0x005F6884u
#define SB_LMMODE1  0x005F6888u
#define SB_FFST     0x005F688Cu
#define SB_SBREV    0x005F689Cu
#define SB_ISTNRM   0x005F6900u
#define SB_ISTEXT   0x005F6904u
#define SB_ISTERR   0x005F6908u
#define SB_IML2NRM  0x005F6910u
#define SB_IML2EXT  0x005F6914u
#define SB_IML2ERR  0x005F6918u
#define SB_IML4NRM  0x005F6920u
#define SB_IML4EXT  0x005F6924u
#define SB_IML4ERR  0x005F6928u
#define SB_IML6NRM  0x005F6930u
#define SB_IML6EXT  0x005F6934u
#define SB_IML6ERR  0x005F6938u
#define SB_MDSTAR   0x005F6C04u
#define SB_MDEN     0x005F6C14u
#define SB_MDST     0x005F6C18u
#define SB_ADSTAG   0x005F7800u
#define SB_ADSTAR   0x005F7804u
#define SB_ADLEN    0x005F7808u
#define SB_ADDIR    0x005F780Cu
#define SB_ADEN     0x005F7814u
#define SB_ADST     0x005F7818u
#define SB_PDSTAP   0x005F7C00u
#define SB_PDSTAR   0x005F7C04u
#define SB_PDLEN    0x005F7C08u
#define SB_PDDIR    0x005F7C0Cu
#define SB_PDEN     0x005F7C14u
#define SB_PDST     0x005F7C18u

#define PVR_ID          0x005F8000u
#define PVR_REVISION    0x005F8004u
#define PVR_SOFTRESET   0x005F8008u
#define PVR_STARTRENDER 0x005F8014u
#define PVR_FB_R_CTRL   0x005F8044u
#define PVR_FB_R_SOF1   0x005F8050u
#define PVR_FB_R_SIZE   0x005F805Cu
#define PVR_SPG_HBLANK_INT 0x005F80C8u
#define PVR_SPG_VBLANK_INT 0x005F80CCu
#define PVR_SPG_CONTROL 0x005F80D0u
#define PVR_SPG_HBLANK  0x005F80D4u
#define PVR_SPG_LOAD    0x005F80D8u
#define PVR_SPG_VBLANK  0x005F80DCu
#define PVR_SPG_WIDTH   0x005F80E0u
#define PVR_VO_CONTROL  0x005F80E8u
#define PVR_VO_STARTX   0x005F80ECu
#define PVR_VO_STARTY   0x005F80F0u
#define PVR_SCALER_CTL  0x005F80F4u
#define PVR_SPG_STATUS  0x005F810Cu
#define PVR_TA_LIST_INIT 0x005F8144u
#define PVR_TA_LIST_CONT 0x005F8160u
#define PVR_TA_YUV_TEX_BASE 0x005F8148u

/* ---- interrupt routing -------------------------------------------------- */

static u32 g_istnrm, g_istext, g_isterr;

u32 *holly_reg_ptr(u32 addr) { return &HREG(addr); }

#if FAST_RT
/* Fast mode: Holly's normal interrupts become visible (ISTNRM, the IRL lines) one raise at a time, in
 * raise order. A raise whose bits an IML register enables waits in this queue while an enabled bit raised before
 * it is still visible (not yet cleared by its handler); bits no IML enables (VBLANK_OUT) are visible at once, as
 * they never take part in a delivery. So a completion the code raised later never overtakes an earlier one,
 * whatever their bit order (Kamui's handler services the bits it sees in bit order), and a second vsync never
 * beats the Maple completion of the first (U1). The guard: a guest that reads ISTNRM HQ_POLLS times without the
 * visible bits changing (a poll with interrupts masked) gets everything queued at once. */
#define HQ_N 32
#define HQ_POLLS 8
static u32 g_hq[HQ_N], g_hq_r, g_hq_w, g_hq_bits, g_hq_reads;
static inline u32 holly_enabled(void) {
    return (HREG(0x005F6910u) | HREG(0x005F6920u) | HREG(0x005F6930u)) & 0x3FFFFFFFu; /* IML2/4/6NRM */
}
static void hq_release(int all) {
    u32 en = holly_enabled();
    while (g_hq_r != g_hq_w && (all || !(g_istnrm & en))) {
        u32 b = g_hq[g_hq_r++ % HQ_N];
        g_hq_bits &= ~b;
        g_istnrm |= b;
        g_hq_reads = 0;
    }
}
int g_fast_hq = 1; /* 0: no queue (host SA_FAST_HQ=0, diagnosis) */
static void holly_raise_fast(u32 bits) {
    if (!g_fast_hq) { g_istnrm |= bits; return; }
    bits &= ~(g_istnrm | g_hq_bits); /* already visible or waiting: a raise of a set bit changes nothing */
    if (!bits) return;
    u32 en = holly_enabled();
    g_istnrm |= bits & ~en;
    bits &= en;
    if (!bits) return;
    if (g_hq_r == g_hq_w && !(g_istnrm & en)) { g_istnrm |= bits; return; }
    if (g_hq_w - g_hq_r >= HQ_N) hq_release(1); /* never in practice: the game raises a few completions a field */
    g_hq[g_hq_w++ % HQ_N] = bits;
    g_hq_bits |= bits;
}
u32 dc_fast_holly_queued(void) { return g_hq_bits; }
u32 dc_fast_istnrm(void) { return g_istnrm; }
#endif

#ifndef __3DS__
u32 g_rtrace_lo, g_rtrace_hi; /* host diagnosis SA_RTRACE=a-b: raises and STARTRENDERs in those fields */
#define RTRACE_ON() (g_rtrace_hi && g_stats.frames >= g_rtrace_lo && g_stats.frames <= g_rtrace_hi)
#endif
void holly_raise(u32 bits) {
#ifndef __3DS__
    if (UNLIKELY(RTRACE_ON())) dc_log("rtrace: field %u line %u raise %08X pc %08X\n", (unsigned)g_stats.frames, dc_cur_line(), bits, g_cpu.cur_pc);
    if (UNLIKELY(g_irq_sync == IRQSYNC_DEFER) && (g_istnrm & bits)) irqsync_raise(g_istnrm & bits); /* queue per-field events */
#endif
#if FAST_RT
    if (UNLIKELY(g_fast)) { holly_raise_fast(bits); return; }
#endif
    g_istnrm |= bits;
    g_cpu.irq_dirty = 1;
}
void holly_raise_ext(u32 bits) { g_istext |= bits; IRQ_DIRTY(); }
void holly_clear_ext(u32 bits) { g_istext &= ~bits; IRQ_DIRTY(); }

static int holly_level_active(u32 nrm_mask, u32 ext_mask, u32 err_mask) {
    return (g_istnrm & nrm_mask) || (g_istext & ext_mask) || (g_isterr & err_mask);
}

/* TMU state. acc: CPU cycles not yet counted, always below one count period
 * (at most 4096) between lines, so 32 bits are plenty. */
typedef struct { u32 tcor, tcnt, tcr, acc; } TmuChan;
static TmuChan g_tmu[3];
static u32 g_tstr;

int intc_pending(u32 *intevt) {
    int best = 0; u32 evt = 0;
    /* Holly IRL lines: level 6 -> IRL9, level 4 -> IRL11, level 2 -> IRL13. */
    if (holly_level_active(HREG(SB_IML6NRM), HREG(SB_IML6EXT), HREG(SB_IML6ERR))) { best = 6; evt = 0x320; }
    else if (holly_level_active(HREG(SB_IML4NRM), HREG(SB_IML4EXT), HREG(SB_IML4ERR))) { best = 4; evt = 0x360; }
    else if (holly_level_active(HREG(SB_IML2NRM), HREG(SB_IML2EXT), HREG(SB_IML2ERR))) { best = 2; evt = 0x3A0; }

    u32 ipra = P4REG(0xFFD00004u) & 0xFFFF;
    for (int i = 0; i < 3; i++) {
        if ((g_tmu[i].tcr & 0x100) && (g_tmu[i].tcr & 0x20)) {
            int pri = (int)((ipra >> (12 - 4 * i)) & 15);
            if (pri > best) { best = pri; evt = 0x400 + 0x20 * (u32)i; }
        }
    }
    *intevt = evt;
    return best;
}

#ifndef __3DS__
const DcVar *dc_state_vars(u32 *n) {
#define V(x) {#x, &x, (u32)sizeof x}
    static const DcVar v[] = {V(g_holly), V(g_istnrm), V(g_istext), V(g_isterr), V(g_tmu), V(g_tstr),
#if FAST_RT
        V(g_hq), V(g_hq_r), V(g_hq_w), V(g_hq_bits), V(g_hq_reads),
#endif
    };
#undef V
    *n = (u32)(sizeof v / sizeof *v);
    return v;
}
#endif

/* TMU start register (idle_skip.c: the count of a stopped channel only
 * changes when the guest writes it). */
u32 dc_tmu_tstr(void) { return g_tstr; }

/* ---- TMU ----------------------------------------------------------------- */

/* Prescaler (TCR.TPSC). TPSC 5-7 (reserved, RTC clock, external clock) are
 * not modelled and count like TPSC 4 (peripheral clock / 1024). */
static const u32 k_tmu_div[8] = {4, 16, 64, 256, 1024, 1024, 1024, 1024};

/* Called once per line. Every modelled count period (peripheral clock CPU/4,
 * so 16-4096 CPU cycles) is a power of two, so the counts are a shift and
 * the remainder a mask (a 64-bit division costs a libgcc __aeabi_uldivmod
 * call on the 3DS, about 140 instructions). A period that is not a power of
 * two (an RTC or external clock, if one is ever modelled) still divides. */
static inline void tmu_advance(u32 cpu_cycles) {
    for (u32 run = g_tstr; run; run &= run - 1) { /* running channels, lowest first */
        TmuChan *t = &g_tmu[__builtin_ctz(run)];
        u32 div = k_tmu_div[t->tcr & 7] * 4u, ticks;
        t->acc += cpu_cycles;
        if (LIKELY((div & (div - 1)) == 0)) {
            ticks = t->acc >> (31 - __builtin_clz(div)); /* log2 of div */
            t->acc &= div - 1;
        } else {
            ticks = t->acc / div;
            t->acc -= ticks * div;
        }
        while (ticks > 0) {
            if (ticks <= t->tcnt) { t->tcnt -= ticks; ticks = 0; }
            else {
                ticks -= t->tcnt + 1u; /* tcnt < ticks: no overflow */
                t->tcnt = t->tcor;
                t->tcr |= 0x100; /* UNF */
                if (t->tcr & 0x20) IRQ_DIRTY();
                if (t->tcor == 0) { ticks = 0; }
            }
        }
    }
}

/* ---- video timing --------------------------------------------------------- */

static u32 g_line;
static u32 g_render_pending_lines;

/* One dc_run_frame is one field (one vblank), and its length follows the
 * video registers, the same model as Flycast's CalculateSync (behaviour, no
 * code taken): a line is hcount + 1 pixel
 * clocks of 13.5 MHz (27 MHz with FB_R_CTRL.vclk_div) and the loop runs
 * vcount + 1 of them. In interlace (SPG_CONTROL bit 4) vcount counts the
 * lines of a whole frame, of which a field shows half: the loop keeps its
 * vcount + 1 steps, each half a line long (Flycast does the same). The
 * game's modes:
 *   PAL 576i (SPG_LOAD 0x0270035F, 864 x 625): 625 x 6,400 = 4,000,000 cycles, 50.000 fields/s
 *   NTSC 480i (0x020C0359, 858 x 525):        525 x 6,355 = 3,336,375 cycles, 59.945 fields/s
 * Cycles per line are whole (as in Flycast), so NTSC is 0.009% fast. The
 * registers are read at the start of a field; a change takes effect at the
 * next one. */
typedef struct FieldTiming { u32 load, ilace, vclk, lines, cpl; } FieldTiming;
static FieldTiming g_ft; /* the current field's timing and the register bits it came from */

static void field_timing(void) {
    u32 load = HREG(PVR_SPG_LOAD), ilace = HREG(PVR_SPG_CONTROL) & 0x10u, vclk = HREG(PVR_FB_R_CTRL) & (1u << 23);
    if (LIKELY(g_ft.lines && load == g_ft.load && ilace == g_ft.ilace && vclk == g_ft.vclk)) return;
    u32 v = ((load >> 16) & 0x3FF) + 1, h = (load & 0x3FF) + 1;
    if (v < 100) v = 525; /* never programmed: NTSC sizes */
    if (h < 100) h = 858;
    u32 cpl = (u32)((u64)CPU_HZ * h / (vclk ? 27000000u : 13500000u));
    if (ilace) cpl >>= 1;
    g_ft.load = load; g_ft.ilace = ilace; g_ft.vclk = vclk; g_ft.lines = v; g_ft.cpl = cpl;
    dc_log("video: frame %u lines %u cycles_per_line %u cycles_per_field %u fields_per_s %.3f interlace %u pixclk %s"
           " (SPG_LOAD %08X SPG_CONTROL %08X FB_R_CTRL %08X)\n", (unsigned)g_stats.frames, v, cpl, v * cpl,
           (double)CPU_HZ / (double)(v * cpl), ilace ? 1u : 0u, vclk ? "27" : "13.5", load, HREG(PVR_SPG_CONTROL),
           HREG(PVR_FB_R_CTRL));
}

#ifndef __3DS__
/* The scanline the field is at (the line loop's index): host logs only. */
u32 dc_cur_line(void) { return g_line; }
#endif

/* SPG_STATUS.fieldnum (bit 10): which field of the interlaced frame is being
 * scanned. It toggles at every field start in interlace and stays 0 without
 * (Flycast's spg_line_sched). */
static u32 g_field;

/* SPG_STATUS, built when read: the line, fieldnum, and vsync (bit 13) plus
 * blank (bit 11) while the line is inside the vertical blanking SPG_VBLANK
 * sets (vbstart, bits 0-9, up to but not including vbend, bits 16-25,
 * wrapping past the last line: PAL 620..43, NTSC 516..35). Flycast sets
 * vsync the same way; the VBLANK_IN/OUT interrupt lines (SPG_VBLANK_INT)
 * are a separate setting. */
static void spg_update_status(void) {
    u32 vb = HREG(PVR_SPG_VBLANK), start = vb & 0x3FF, end = (vb >> 16) & 0x3FF;
    int in = start <= end ? (g_line >= start && g_line < end) : (g_line >= start || g_line < end);
    u32 st = (g_line & 0x3FF) | (g_field << 10);
    if (in) st |= (1u << 13) | (1u << 11);
    HREG(PVR_SPG_STATUS) = st;
}

/* ---- DMA engines ---------------------------------------------------------- */

/* Running hashes of everything written to the TA area (dc_extra_hash), word
 * by word: the polygon FIFO and the YUV converter as streams (how the words
 * were split into writes does not matter), the direct texture path with the
 * address of each word. Only while g_state_extra is set (SA_STATELOG): TA
 * traffic is up to 1 MB per frame. */
int g_state_extra;
static u32 g_ta_hash[3] = {2166136261u, 2166136261u, 2166136261u};
#ifdef DC_LINE_HASH
#include "core/hw/statehash.h"
static u64 g_ta_line[3] = {SH_START(0), SH_START(1), SH_START(2)}; /* the same streams for dc_line_hash */
#define TA_LINE(w) (l = sh_step(l, (w)))
#else
#define TA_LINE(w) ((void)0)
#endif
#ifndef __3DS__
void (*g_ta_watch)(void);
#endif

static void __attribute__((noinline)) ta_hash_add(u32 p, const u8 *data, u32 len) {
    u32 sub = p & 0x01FFFFFFu;
    int k = sub < 0x00800000u ? 0 : sub < 0x01000000u ? 1 : 2;
    u32 h = g_ta_hash[k], i = 0;
#ifdef DC_LINE_HASH
    u64 l = g_ta_line[k];
#endif
#ifndef __3DS__
    if (UNLIKELY(g_ta_watch != NULL) && k == 0) g_ta_watch();
    u32 e = g_ta_ep[k]; /* the same stream hash, restarted at every dc_ta_ep_take (host stepx.c) */
#endif
    for (; i + 4 <= len; i += 4) {
        u32 w;
        memcpy(&w, data + i, 4);
        if (k == 2) { h = (h ^ (p + i)) * 16777619u; TA_LINE(p + i); }
        h = (h ^ w) * 16777619u;
        TA_LINE(w);
#ifndef __3DS__
        if (k == 2) e = (e ^ (p + i)) * 16777619u;
        e = (e ^ w) * 16777619u;
#endif
    }
    if (i < len) { /* a CPU write of 1 or 2 bytes */
        u32 w = 0;
        memcpy(&w, data + i, len - i);
        h = (h ^ (p + i) ^ ((len - i) << 29)) * 16777619u;
        h = (h ^ w) * 16777619u;
        TA_LINE((p + i) ^ ((len - i) << 29));
        TA_LINE(w);
#ifndef __3DS__
        e = (e ^ (p + i) ^ ((len - i) << 29)) * 16777619u;
        e = (e ^ w) * 16777619u;
#endif
    }
    g_ta_hash[k] = h;
#ifdef DC_LINE_HASH
    g_ta_line[k] = l;
#endif
#ifndef __3DS__
    g_ta_ep[k] = e;
#endif
}
#ifndef __3DS__
u32 dc_ta_ep_take(void) {
    u32 h = 2166136261u;
    for (int k = 0; k < 3; k++) {
        h = (h ^ g_ta_ep[k]) * 16777619u;
        g_ta_ep[k] = 2166136261u;
    }
    return h;
}
#endif

/* A 32-byte polygon FIFO parameter that reached the TA without ta_area_write
 * (ta_strip_vertex, the native blocks' direct entry): the same stream hash
 * as if mem_sq_flush had sent it there. */
void dc_ta_hash_fifo(const u32 *p) { ta_hash_add(0x10000000u, (const u8 *)p, 32); }

/* Writes to the TA area (0x10000000-0x13FFFFFF): the polygon FIFO, the YUV
 * converter, and the direct texture path (LMMODE0 for 0x10/0x11, LMMODE1
 * for the 0x12/0x13 mirror). */
void ta_area_write(u32 p, const u8 *data, u32 len) {
    p &= 0x1FFFFFFFu;
    if (UNLIKELY(g_state_extra)) ta_hash_add(p, data, len);
    u32 sub = p & 0x01FFFFFFu;
    if (sub < 0x00800000u) { ta_fifo_write(p, data, len); return; }
    if (sub < 0x01000000u) { ta_yuv_write(data, len); return; }
    int path32 = (p & 0x02000000u) ? (HREG(SB_LMMODE1) & 1) : (HREG(SB_LMMODE0) & 1);
    for (u32 i = 0; i < len; i += 4) {
        u32 off = (sub + i) & 0x00FFFFFFu;
        u32 o = path32 ? vram_map32(off) : off;
        u32 n = len - i < 4 ? len - i : 4;
        g_vram_dirty[(o & (VRAM_SIZE - 1)) >> 12] = 1;
        memcpy(g_vram + (o & (VRAM_SIZE - 1)), data + i, n);
    }
}

/* DMA lengths keep only their registers' width (C2DLEN and PDLEN 24 bits,
 * ADLEN 25 bits; DMATCR2 counts 32-byte units in 24 bits), so no length
 * wraps a range check or makes a copy loop run forever. The hardware also
 * ignores bits 0-4; they are kept, and a length that is not a multiple of 32
 * is logged once per engine (the game never does it). */
static void dma_len_check(const char *what, u32 len, int *logged) {
    if ((len & 31u) && !*logged) {
        *logged = 1;
        dc_log("dma: %s length %u is not a multiple of 32\n", what, (unsigned)len);
    }
}

static void ch2_dma(void) {
    static int odd;
    u32 dst = HREG(SB_C2DSTAT);
    u32 len = HREG(SB_C2DLEN) & 0x00FFFFFFu;
    u32 src = P4REG(0xFFA00020u); /* SAR2 */
    if (len == 0) len = (P4REG(0xFFA00028u) & 0x00FFFFFFu) * 32u;
    dma_len_check("ch2", len, &odd);
#ifndef __3DS__
    dn_ch2(src, len, dst);
#endif
#if MOVIE_NATIVE_ON
    movie_native_fence_range(src, len); /* a movie picture still being decoded (movie_native.c ahead) lands first */
#endif
    CS(cs_dma(CS_DMA_CH2, dst, src, len));
    u32 p = dst & 0x1FFFFFFFu;
    if (p >= 0x10000000u && p < 0x14000000u) {
        u8 *s = mem_phys_ptr_ro(src, len); /* the source is only read */
        int is_fifo = (p & 0x01800000u) == 0;
        if (s && is_fifo) {
            /* the polygon FIFO: what ta_area_write does (the state hash, then ta_fifo_write), through ta_fifo_dma, which
             * keeps the parse's vertex decode for the render job when ta_defer is on (ta.h) */
            if (UNLIKELY(g_state_extra)) ta_hash_add(p, s, len);
            ta_fifo_dma(s, len);
        } else if (s) ta_area_write(p, s, len);
        else for (u32 i = 0; i < len; i += 32) {
            u32 buf[8];
            for (int k = 0; k < 8; k++) buf[k] = mem_read32(src + i + k * 4);
            ta_area_write(is_fifo ? p : p + i, (u8 *)buf, 32);
        }
        /* The polygon and YUV FIFOs keep C2DSTAT; the texture path advances. */
        if (p & 0x01000000u) HREG(SB_C2DSTAT) = dst + len;
    }
    P4REG(0xFFA00020u) = src + len;
    P4REG(0xFFA00028u) = 0;
    P4REG(0xFFA0002Cu) |= 2; /* TE */
    HREG(SB_C2DLEN) = 0;
    HREG(SB_C2DST) = 0;
    holly_raise(HOLLY_CH2_DMA_END);
}

static void pvr_dma(void) {
    static int odd;
    u32 pvr = HREG(SB_PDSTAP), sys = HREG(SB_PDSTAR), len = HREG(SB_PDLEN) & 0x00FFFFFFu;
    int to_sys = HREG(SB_PDDIR) & 1;
    dma_len_check("pvr", len, &odd);
    CS(cs_dma(CS_DMA_PVR, to_sys ? sys : pvr, to_sys ? pvr : sys, len));
    for (u32 i = 0; i < len; i += 4) {
        if (to_sys) mem_write32(sys + i, mem_read32(pvr + i));
        else mem_write32(pvr + i, mem_read32(sys + i));
    }
    HREG(SB_PDST) = 0;
    holly_raise(HOLLY_PVR_DMA_END);
}

#if AICA_BULK && !defined(__3DS__)
extern u32 *g_aica_acc_hist; /* mem.c: the host's per-word histogram of AICA accesses (SA_AICA_ACCESS) */
#endif

static void aica_dma(void) {
    static int odd;
    u32 aica = HREG(SB_ADSTAG), sys = HREG(SB_ADSTAR), len = HREG(SB_ADLEN) & 0x01FFFFFFu;
    int to_sys = HREG(SB_ADDIR) & 1;
    dma_len_check("aica", len, &odd);
    CS(cs_dma(CS_DMA_AICA, to_sys ? sys : aica, to_sys ? aica : sys, len));
#if AICA_BULK
    /* main RAM -> sound RAM in one piece (aica.h aica_aram_write_bulk): what the word loop below does,
     * when the source is main RAM without a wrap, the destination sound RAM, both 4-aligned and len a multiple of 4.
     * The host's per-word access histogram (SA_AICA_ACCESS) keeps the loop. */
    if (!to_sys && g_aica_bulk && !((aica | sys | len) & 3u) && len && MEM_RAM(sys) && (sys & (RAM_SIZE - 1)) + len <= RAM_SIZE &&
        (aica & 0x1FFFFFFFu) >= 0x00800000u && (aica & 0x1FFFFFFFu) < 0x01000000u
#ifndef __3DS__
        && !g_aica_acc_hist
#endif
        && aica_aram_write_bulk((aica & 0x1FFFFFFFu) & (ARAM_SIZE - 1), MEM_RAM_PTR(sys), len)) {
        g_cpu.mem_stores += len >> 2; /* the loop's mem_write32 count */
        goto done;
    }
#endif
#if AICA_RT
    int rt = g_aica_rt;
    if (rt) aica_rt_hold(); /* the real-time sound clock: the whole transfer at once (aica.h) */
#endif
    for (u32 i = 0; i < len; i += 4) {
        if (to_sys) mem_write32(sys + i, mem_read32(aica + i));
        else mem_write32(aica + i, mem_read32(sys + i));
    }
#if AICA_RT
    if (rt) aica_rt_release();
#endif
#if AICA_BULK
done:
#endif
    HREG(SB_ADST) = 0;
    if (HREG(SB_ADLEN) & 0x80000000u) HREG(SB_ADEN) = 0;
    HREG(SB_ADSTAR) = sys + len;
    HREG(SB_ADSTAG) = aica + len;
    HREG(SB_ADLEN) = 0;
    holly_raise(HOLLY_AICA_DMA_END);
}

/* ---- Maple bus ------------------------------------------------------------ */

/* The preparation from the disc: its Maple answers (maple_dma and the replies below); 0 unless dc_boot_cold set it. */
static int g_cold_maple;

static void maple_write_devinfo(u32 dst, u32 addr_byte, u32 sender) {
    /* Response header: DEVICE_STATUS (5), 28 words. */
    u32 hdr = 5u | (sender << 8) | (addr_byte << 16) | (28u << 24);
    mem_write32(dst, hdr);
    u8 info[112];
    memset(info, 0, sizeof(info));
    u32 func = 0x01000000u; /* controller, big-endian function mask */
    memcpy(info + 0, &func, 4);
    u32 fd0 = 0xFE060F00u;  /* standard controller capabilities (big-endian) */
    memcpy(info + 4, &fd0, 4);
    info[16] = 0xFF;        /* area code: all regions */
    info[17] = 0;           /* connector direction */
    const char *name = "Dreamcast Controller         ";
    memcpy(info + 18, name, 30);
    if (g_cold_maple) info[18 + 29] = ' '; /* the cold boot: the name padded with spaces to all 30 bytes */
    const char *lic = "Produced By or Under License From SEGA ENTERPRISES,LTD.     ";
    memcpy(info + 48, lic, 60);
    info[108] = 0xAE; info[109] = 0x01; /* standby power 430 (0x01AE) */
    info[110] = 0xF4; info[111] = 0x01; /* max power 500 */
    for (int i = 0; i < 112; i += 4) { u32 w; memcpy(&w, info + i, 4); mem_write32(dst + 4 + i, w); }
}

static void maple_write_condition(u32 dst, u32 addr_byte, u32 sender) {
    u32 hdr = 8u | (sender << 8) | (addr_byte << 16) | (3u << 24);
    mem_write32(dst, hdr);
    mem_write32(dst + 4, 0x01000000u);
#ifndef __3DS__
    if (g_maple_pad_hook) g_maple_pad_hook(&g_input); /* host stepx.c: the poll log and the lock by poll index */
#endif
    u16 btn = (u16)~g_input.buttons;
    u32 w1 = (u32)btn | ((u32)g_input.rtrig << 16) | ((u32)g_input.ltrig << 24);
    u32 jx = (u32)(u8)(g_input.joyx + 128), jy = (u32)(u8)(g_input.joyy + 128);
    u32 w2 = jx | (jy << 8) | (0x80u << 16) | (0x80u << 24);
    if (g_cold_maple) w2 &= 0x00FFFFFFu; /* the cold boot: the fourth axis byte 0, as in the installer's snapshot */
    mem_write32(dst + 8, w1);
    mem_write32(dst + 12, w2);
#ifndef __3DS__
    g_pad_polled = g_input;
#endif
}

/* Frame addressed to the VMU in controller A's slot 1 (vmu.c). */
static void maple_vmu(u32 p, u32 len, u32 recv, u32 cmd, u32 sender) {
    static u32 in[256], out[256];
    u32 nout = 0;
    for (u32 i = 0; i < len; i++) in[i] = mem_read32(p + 12 + 4 * i);
    /* The VMU's clock is the console's RTC (seconds since 1950, following
     * emulated AICA time in every video mode): both halves of one instant. */
    u32 rtc = (aica_read(0x00710000u, 4) << 16) | aica_read(0x00710004u, 4);
    u32 code = vmu_maple(cmd, in, len, out, &nout, rtc);
    mem_write32(recv, (code & 0xFFu) | (sender << 8) | (0x01u << 16) | (nout << 24));
    for (u32 i = 0; i < nout; i++) mem_write32(recv + 4 + 4 * i, out[i]);
}

static void maple_dma(void) {
    u32 p = HREG(SB_MDSTAR) & 0x1FFFFFE0u;
    g_stats.maple_dmas++;
    for (int guard = 0; guard < 64; guard++) {
        u32 w0 = mem_read32(p);
        u32 recv = mem_read32(p + 4);
        u32 len = w0 & 0xFF;
        u32 port = (w0 >> 16) & 3;
        int last = (w0 >> 31) & 1;
        u32 pattern = (w0 >> 8) & 7;
        if (pattern != 0) { /* lightgun / NOP patterns: no frame data */
            /* The cold boot (dc_boot_cold) only: a NOP entry (pattern 7) is the one instruction word, so the list
             * goes on 4 bytes later; the game pads its lists with them, and read as 8 bytes they hide the frame
             * that follows (the memory card's DEVICE_REQUEST at start-up). The snapshot start keeps 8 below. */
            if (g_cold_maple && pattern == 7) {
                p += 4;
                if (last) break;
                continue;
            }
            p += 8;
            if (last) break;
            continue;
        }
        u32 frame = mem_read32(p + 8);
        CS(cs_dma(CS_DMA_MAPLE, recv, p, 12 + len * 4));   /* receive buffer = destination, command list = source */
        u32 cmd = frame & 0xFF;
        u32 recipient = (frame >> 8) & 0xFF;
        u32 sender = (frame >> 16) & 0xFF;
        int is_main = (recipient & 0x20) != 0;
        if (port == 0 && is_main) {
            /* The main device's address in every reply also flags the
             * expansion devices present: bit 0 = slot 1 (the VMU). */
            u32 addr_byte = (port << 6) | 0x20 | (vmu_plugged() ? 0x01u : 0u);
            switch (cmd) {
            case 1: /* DEVICE_REQUEST */
            case 2: /* ALL_STATUS_REQUEST */
                maple_write_devinfo(recv, addr_byte, sender);
                break;
            case 9: /* GET_CONDITION */
                maple_write_condition(recv, addr_byte, sender);
                break;
            case 3: /* RESET */
            case 4: /* SHUTDOWN */
            default:
                /* Acknowledge (7 = COMMAND_ACK). */
                mem_write32(recv, 7u | (sender << 8) | (addr_byte << 16));
                break;
            }
        } else if (port == 0 && (recipient & 0x3F) == 0x01 && vmu_plugged()) {
            maple_vmu(p, len, recv, cmd, sender);
        } else {
            mem_write32(recv, 0xFFFFFFFFu); /* no device */
        }
        p += 12 + len * 4;
        if (last) break;
    }
    HREG(SB_MDST) = 0;
    holly_raise(HOLLY_MAPLE_DMA_END);
}

/* ---- Holly register file -------------------------------------------------- */

u32 holly_read(u32 addr, int size) {
    u32 a = addr & 0x00FFFFFFu;
    a &= ~3u;
    (void)size;
    switch (a | 0x00000000u) {
    case SB_ISTNRM: {
#if FAST_RT
        if (UNLIKELY(g_fast) && g_hq_r != g_hq_w && ++g_hq_reads >= HQ_POLLS) hq_release(1);
#endif
        u32 v = g_istnrm & 0x3FFFFFFFu;
        if (g_istext) v |= 0x40000000u;
        if (g_isterr) v |= 0x80000000u;
        return v;
    }
    case SB_ISTEXT: return g_istext;
    case SB_ISTERR: return g_isterr;
    case SB_FFST: return 0;
    case SB_SBREV: return 0x0B;
    case PVR_ID: return 0x17FD11DBu;
    case PVR_REVISION: return 0x00000011u;
    case PVR_SPG_STATUS: spg_update_status(); return HREG(a);
    default: break;
    }
    if (a >= 0x005F7000u && a < 0x005F7100u) {
        /* GD-ROM ATA registers: report "drive ready" if anybody polls them. */
        if (a == 0x005F709Cu || a == 0x005F7018u) return 0x50;
        return 0;
    }
    return HREG(a);
}

static int g_holly_logs;

void holly_write(u32 addr, u32 v, int size) {
    u32 a = addr & 0x00FFFFFFu;
    if (size != 4) {
        /* Sub-word writes to Holly are rare; merge into the register. */
        u32 shift = (a & 3) * 8;
        u32 mask = (size == 1 ? 0xFFu : 0xFFFFu) << shift;
        v = (HREG(a) & ~mask) | ((v << shift) & mask);
        a &= ~3u;
    }
    switch (a) {
    case SB_ISTNRM:
        g_istnrm &= ~(v & 0x3FFFFFFFu);
        IRQ_DIRTY();
#ifndef __3DS__
        if (UNLIKELY(g_irq_sync == IRQSYNC_DEFER)) irqsync_ack(v & 0x3FFFFFFFu); /* a queued per-field event comes again */
#endif
#if FAST_RT
        if (UNLIKELY(g_fast)) { g_hq_reads = 0; hq_release(0); }
#endif
        return;
    case SB_ISTEXT: return; /* level sources, not clearable by software */
    case SB_ISTERR: g_isterr &= ~v; IRQ_DIRTY(); return;
    case SB_IML2NRM: case SB_IML2EXT: case SB_IML2ERR:
    case SB_IML4NRM: case SB_IML4EXT: case SB_IML4ERR:
    case SB_IML6NRM: case SB_IML6EXT: case SB_IML6ERR:
        HREG(a) = v; IRQ_DIRTY();
#if FAST_RT
        if (UNLIKELY(g_fast)) hq_release(0);
#endif
        return;
    case SB_C2DST:
        HREG(a) = v;
        if (v & 1) ch2_dma();
        return;
    case SB_MDST:
        HREG(a) = v;
        if ((v & 1) && (HREG(SB_MDEN) & 1)) maple_dma();
        return;
    case SB_PDST:
        HREG(a) = v;
        if ((v & 1) && (HREG(SB_PDEN) & 1)) pvr_dma();
        return;
    case SB_ADST:
        HREG(a) = v;
        if ((v & 1) && (HREG(SB_ADEN) & 1)) aica_dma();
        return;
    case PVR_SOFTRESET:
        HREG(a) = v;
        if (v & 1) ta_reset();
        return;
    case PVR_STARTRENDER:
#ifndef __3DS__
        if (UNLIKELY(RTRACE_ON())) dc_log("rtrace: field %u line %u STARTRENDER pc %08X\n", (unsigned)g_stats.frames, g_line, g_cpu.cur_pc);
#endif
        g_stats.renders++;
        STAMP_EV(SE_SR);     /* stamps (where.h; the hardware test): STARTRENDER, and the handler's end */
        ta_start_render();
        STAMP_EV(SE_SR_END);
        g_render_pending_lines = 2;
        return;
    case PVR_TA_LIST_INIT:
        HREG(a) = v & 0x7FFFFFFFu;
        if (v & 0x80000000u) ta_list_init();
        return;
    case PVR_TA_LIST_CONT:
        if (v & 0x80000000u) ta_list_cont();
        return;
    case PVR_TA_YUV_TEX_BASE:
        HREG(a) = v;
        ta_yuv_init();
        return;
    default: break;
    }
    if (a >= 0x005F7000u && a < 0x005F7100u) {
        if (g_holly_logs < 16) { g_holly_logs++; dc_log("GD ATA write %08X = %08X\n", a, v); }
    }
    HREG(a) = v;
}

/* ---- SH-4 on-chip peripherals --------------------------------------------- */

/* The cable type the preparation from the disc reports (dc_boot_cold; 0 VGA, 2 RGB, 3 composite). dc_boot leaves it 0. */
static u32 g_cold_cable;

static u32 bsc_pdtra_read(void) {
    u32 pctra = P4REG(0xFF80002Cu), pdtra = P4REG(0xFF800030u);
    u32 r;
    if ((pctra & 0xF) == 0x8 || (pctra & 0xF) == 0xB) r = 3; else r = 0;
    if ((pctra & 0xF) == 0xB && (pdtra & 0xF) == 2) r = 0;
    else if ((pctra & 0xF) == 0xC && (pdtra & 0xF) == 2) r = 3;
    r |= 0u << 8; /* cable type: 0 = VGA */
    r |= g_cold_cable << 8; /* 0 unless the cold boot set it */
    return r;
}

u32 p4_read(u32 addr, int size) {
    (void)size;
    u32 a = addr;
    switch (a & 0xFFFFFFFCu) {
    case 0xFF000020u: return g_cpu.tra;
    case 0xFF000024u: return g_cpu.expevt;
    case 0xFF000028u: return g_cpu.intevt;
    case 0xFF800030u: return bsc_pdtra_read();
    case 0xFFD80004u: return g_tstr;
    case 0xFFD80008u: return g_tmu[0].tcor;
    case 0xFFD8000Cu: return g_tmu[0].tcnt;
    case 0xFFD80010u: return g_tmu[0].tcr;
    case 0xFFD80014u: return g_tmu[1].tcor;
    case 0xFFD80018u: return g_tmu[1].tcnt;
    case 0xFFD8001Cu: return g_tmu[1].tcr;
    case 0xFFD80020u: return g_tmu[2].tcor;
    case 0xFFD80024u: return g_tmu[2].tcnt;
    case 0xFFD80028u: return g_tmu[2].tcr;
    case 0xFFE80010u: return 0x0060; /* SCFSR2: TEND | TDFE */
    case 0xFFE8001Cu: return 0;      /* SCFDR2 */
    default: break;
    }
    return P4REG(a);
}

static char g_scif_line[256];
static int g_scif_len;

void p4_write(u32 addr, u32 v, int size) {
    (void)size;
    u32 a = addr & 0xFFFFFFFCu;
    switch (a) {
    case 0xFF000020u: g_cpu.tra = v; return;
    case 0xFF000024u: g_cpu.expevt = v; return;
    case 0xFF000028u: g_cpu.intevt = v; return;
    case 0xFFD00004u: case 0xFFD00008u: case 0xFFD0000Cu:
        P4REG(a) = v; IRQ_DIRTY(); return;
    case 0xFFD80004u: g_tstr = v & 7; return;
    case 0xFFD80008u: g_tmu[0].tcor = v; return;
    case 0xFFD8000Cu: g_tmu[0].tcnt = v; return;
    case 0xFFD80010u: g_tmu[0].tcr = v & 0x3FF; IRQ_DIRTY(); return;
    case 0xFFD80014u: g_tmu[1].tcor = v; return;
    case 0xFFD80018u: g_tmu[1].tcnt = v; return;
    case 0xFFD8001Cu: g_tmu[1].tcr = v & 0x3FF; IRQ_DIRTY(); return;
    case 0xFFD80020u: g_tmu[2].tcor = v; return;
    case 0xFFD80024u: g_tmu[2].tcnt = v; return;
    case 0xFFD80028u: g_tmu[2].tcr = v & 0x3FF; IRQ_DIRTY(); return;
    case 0xFFE8000Cu: { /* SCFTDR2: debug serial output */
        char ch = (char)v;
        if (ch == '\n' || g_scif_len >= (int)sizeof(g_scif_line) - 2) {
            g_scif_line[g_scif_len] = 0;
            dc_log("[serial] %s\n", g_scif_line);
            g_scif_len = 0;
        } else if (ch != '\r') g_scif_line[g_scif_len++] = ch;
        return;
    }
    default: break;
    }
    P4REG(a) = v;
}

/* ---- system flash ------------------------------------------------------------ */

u32 flash_read(u32 off, int size) {
    u32 v = 0;
    off &= 0x1FFFF;
    memcpy(&v, g_flash + off, size);
    return v;
}
void flash_write(u32 off, u32 v, int size) { (void)off; (void)v; (void)size; }
u8 *flash_data(void) { return g_flash; }

/* ---- machine ------------------------------------------------------------------ */

static void hw_reset_defaults(void) {
    memset(g_holly, 0, sizeof(g_holly));
    memset(g_p4, 0, sizeof(g_p4));
    g_istnrm = g_istext = g_isterr = 0;
    /* The sync generator (SPG_*) and video output registers come from the
     * snapshot's Kamui shadow (boot_video_regs, after the RAM is loaded). */
    HREG(PVR_FB_R_CTRL) = 0x00000005u;       /* enabled, RGB565, vclk_div 0 (13.5 MHz pixel clock) */
    HREG(PVR_FB_R_SIZE) = (1u << 20) | (479u << 10) | 319u;
    HREG(0x005F813Cu) = 0x000E0013u;         /* GLOB_TILE_CLIP: 20x15 tiles (640x480) */
    P4REG(0xFF000030u) = 0x040205C1u;        /* PVR (CPU version) */
    /* Interrupt masks live in Holly, not RAM, so the snapshot lost them.
     * Kamui's init programs level 6 (0x8C653598); the interrupt chain table
     * at 0x8C893780 shows level-4 sources 0x0A00-0x0AC0 registered, which
     * map to SB_ISTNRM bits 12-18 (Maple, GD-ROM and G2 DMA ends). */
    HREG(SB_IML6NRM) = 0x002807ECu;
    HREG(SB_IML6ERR) = 0x0000000Eu;
    HREG(SB_IML4NRM) = 0x0007F000u;
    HREG(SB_MDEN) = 1;
    for (int i = 0; i < 3; i++) { g_tmu[i].tcor = g_tmu[i].tcnt = 0xFFFFFFFFu; g_tmu[i].tcr = 0; g_tmu[i].acc = 0; }
    g_tstr = 0;
    aica_reset();

    /* Flash: factory partition with Europe / English / PAL. */
    memset(g_flash, 0xFF, sizeof(g_flash));
    memcpy(g_flash + 0x1A000, "00211Dreamcast  ", 16);
}

/* The video registers the hardware held when the snapshot was taken (Holly
 * registers are not in it). Kamui keeps a copy of what it last programmed at
 * 0x8C8A2F6C and writes it out in this layout (0x8C653384, called from
 * 0x8C658442-82, at every video init, the first at frame 206): the snapshot
 * holds the PAL 576i set the 50/60 Hz screen ran in. With the old VGA-like
 * defaults (525 lines, no interlace) register timing would make the first
 * 206 fields 30 Hz. */
static void boot_video_regs(void) {
    static const struct { u32 reg, off; } k[] = {
        {PVR_SPG_CONTROL, 0x00}, {PVR_SPG_HBLANK_INT, 0x04}, {PVR_SPG_VBLANK_INT, 0x08}, {PVR_SPG_HBLANK, 0x0C},
        {PVR_SPG_LOAD, 0x10},    {PVR_SPG_VBLANK, 0x14},     {PVR_SPG_WIDTH, 0x18},      {PVR_SCALER_CTL, 0x20},
        {PVR_VO_CONTROL, 0x24},  {PVR_VO_STARTX, 0x28},      {PVR_VO_STARTY, 0x2C},
    };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) HREG(k[i].reg) = mem_read32(0x8C8A2F6Cu + k[i].off);
}

/* Video mode: the game's own 50/60 Hz choice, a u32 at 0x8C754B44 (0 = 60 Hz,
 * NTSC 480i; 1 = 50 Hz, PAL 576i; 2 = VGA) made on the selection screen
 * before the snapshot (which holds 1). With 0 the game programs NTSC 480i
 * itself at its next video init (frame 206) and runs 1 or 2 logic steps per
 * game frame; with 1 it stays in PAL 576i and adds a make-up step every 5
 * frames (6 steps per 5 vblanks), so both run at the same game speed. */
#define GAME_VIDEO_FLAG 0x8C754B44u
static int g_video_hz = 60;
static u32 g_snap_vflag; /* the flag in the snapshot */
static int g_booted;

static u32 video_flag(void) { u32 v; memcpy(&v, g_ram + (GAME_VIDEO_FLAG & (RAM_SIZE - 1)), 4); return v; }

static void apply_video_mode(void) {
    u32 v = g_video_hz == 60 ? 0u : g_snap_vflag; /* 50: the snapshot's choice */
    memcpy(g_ram + (GAME_VIDEO_FLAG & (RAM_SIZE - 1)), &v, 4);
}

int dc_set_video_mode(int hz) {
    if ((hz != 50 && hz != 60) || (g_booted && g_stats.frames)) return 0;
    g_video_hz = hz;
    if (g_booted) apply_video_mode();
    return 1;
}

void (*g_boot_step)(const char *done);
static void boot_step(const char *done) { if (g_boot_step) g_boot_step(done); }

/* dc_boot, and dc_boot_ram with ram_ready: main RAM already holds the image (the preparation from the disc,
 * coldboot.c, left it there), so it is neither cleared nor read from a file; everything else is the same. */
static int boot_common(const char *content_dir, const char *gdi_path, int ram_ready) {
    char path[512];
    sh4_init_tables();
    boot_step("opcode table");
    if (!mem_init_keep(1)) /* (main RAM is not cleared: the image fills every byte of it, or the boot fails) */
        { dc_log("out of memory\n"); return 0; }
    boot_step("memory");
    hw_reset_defaults();
    recomp_init();
    boot_step("block tables");

    u32 fnv = 0;    /* the image's hash, when the packed copy told it */
    int have = 0;
    if (!ram_ready) snprintf(path, sizeof(path), "%s/postpal-main-ram.bin", content_dir);
    if (!ram_ready && g_snapcopy_path) {
        have = snapcopy_load(g_snapcopy_path, path, g_ram, RAM_SIZE, &fnv); /* snapcopy.h */
        boot_step(have > 0 ? "packed copy read" : "no packed copy");
    }
    if (!ram_ready && have <= 0) {
        FILE *f = fopen(path, "rb");
        if (!f) { dc_log("missing %s\n", path); return 0; }
        /* Unbuffered, 1 MB per read: through stdio's 1 KB buffer the 16 MB were
         * about 16,000 file-system calls on the 3DS. */
        setvbuf(f, NULL, _IONBF, 0);
        size_t got = 0;
        while (got < RAM_SIZE) {
            size_t n = fread(g_ram + got, 1, RAM_SIZE - got < (1u << 20) ? RAM_SIZE - got : (1u << 20), f);
            if (!n) break;
            got += n;
        }
        fclose(f);
        if (got != RAM_SIZE) { /* the 3DS shows this line under "Boot failed", so the cure is in it */
            dc_log("postpal-main-ram.bin is cut short (%u of %u bytes): delete it, and the next start makes it again from "
                   "your disc\n", (unsigned)got, (unsigned)RAM_SIZE);
            return 0;
        }
        boot_step("image read");
    }
    if (!gameid_snapshot(have > 0 ? &fnv : NULL)) return 0; /* the PAL v1.003 snapshot (gameid.h) */
    boot_step("image hashed");
    /* the .bin was read: a copy for the next starts, before anything changes the image */
    if (!ram_ready && g_snapcopy_path && !have) {
        const int made = snapcopy_make(g_snapcopy_path, path, g_ram, RAM_SIZE, gameid_file_fnv());
        boot_step(made ? "packed copy made" : "packed copy not made");
    }

    /* the reason on the same line: the 3DS shows this one under "Boot failed" */
    if (!gd_open(gdi_path)) { dc_log("could not open disc %s: %s\n", gdi_path, gd_open_error()); return 0; }
    boot_step("disc opened");
    /* IP.BIN, the SONICAD resync, the 1ST_READ.BIN check and the game: line,
     * before the boot state and the first frame */
    if (!gameid_disc()) return 0;
    boot_step("disc checked");

    hle_init();
    boot_apply_postpal_state(&g_cpu);
    boot_video_regs();
    g_snap_vflag = video_flag();
    g_booted = 1;
    apply_video_mode();

    /* Sound RAM was not in the snapshot: reload the ARM7 sound driver. */
    u8 *drv = NULL;
    u32 drv_size = 0;
    if (gd_read_file("/SONICAD/MASARU.DRV", &drv, &drv_size) && aica_load_driver(drv, drv_size))
        dc_log("aica: MASARU.DRV loaded (%u bytes), ARM7 running\n", drv_size);
    else
        dc_log("aica: sound driver not found, no sound CPU\n");
    free(drv);
    g_line = 0;
    g_field = 0;
    memset(&g_ft, 0, sizeof(g_ft));
    memset(&g_stats, 0, sizeof(g_stats));
    dc_log("boot: pc=%08X sp=%08X\n", g_cpu.pc, g_cpu.r[15]);
    boot_step("sound driver, the rest");
    return 1;
}

int dc_boot(const char *content_dir, const char *gdi_path) { return boot_common(content_dir, gdi_path, 0); }
int dc_boot_ram(const char *gdi_path) { return boot_common(NULL, gdi_path, 1); }

/* The preparation from the disc (coldboot.c): start from the disc alone, as the boot ROM would hand over to
 * the program (platform/host/coldboot.c, SA_COLDBOOT). The game's start-up
 * code then programs the hardware itself, so nothing is restored from a
 * snapshot: no interrupt masks (the game sets them), no video registers (the
 * game programs its own mode), no video-mode poke (the game makes its 50/60
 * Hz choice on its own screen) and no sound driver (the game loads it and
 * releases the ARM7). cable: the cable type PDTRA reports (0 VGA, 2 RGB, 3
 * composite). pc: where the program starts. dc_boot never comes here. */
/* The flash's system partition (2: 0x1C000, 16 KiB) as a console that has been set up holds it: a real boot
 * ROM never hands over an unformatted one, and the game's library retries its read of the settings for ever
 * without it. The partition is 64-byte blocks: block 0 the header ("KATANA_FLASH____" and the partition
 * number), data blocks each a 16-bit block id, 60 bytes and a CRC-16 (CCITT, start 0xFFFF, inverted, over the
 * first 62 bytes, little-endian), and at the end a bitmap of the data blocks in which a 0 bit marks a block
 * written (most significant bit first). One block, id 5, the system settings: clock 0 (u32 at 2), language 1
 * English (byte 7), stereo (byte 8), no auto-start (byte 9). SA_COLD_BITMAP overrides the bitmap's first byte
 * (an experiment's switch). */
static u16 flash_crc(const u8 *p, u32 n) {
    u32 c = 0xFFFFu;
    for (u32 i = 0; i < n; i++) {
        c ^= (u32)p[i] << 8;
        for (int k = 0; k < 8; k++) c = (c & 0x8000u) ? ((c << 1) ^ 0x1021u) & 0xFFFFu : (c << 1) & 0xFFFFu;
    }
    return (u16)~c;
}

static void flash_cold_system(void) {
    u8 *part = g_flash + 0x1C000;
    memset(part, 0xFF, 0x4000);
    memcpy(part, "KATANA_FLASH____", 16);
    part[16] = 2;
    part[17] = 0;
    u8 *b = part + 64; /* the first data block */
    memset(b, 0xFF, 64);
    b[0] = 5;
    b[1] = 0;
    memset(b + 2, 0, 8);
    b[7] = 1; /* English */
    u16 crc = flash_crc(b, 62);
    b[62] = (u8)crc;
    b[63] = (u8)(crc >> 8);
    part[0x3FC0] = getenv("SA_COLD_BITMAP") ? (u8)strtoul(getenv("SA_COLD_BITMAP"), NULL, 16) : 0x7Fu;
}

int g_cold_oom;

int dc_boot_cold(const char *gdi_path, u32 cable, u32 pc, char *boot_name, size_t nmax, u32 *boot_size) {
    sh4_init_tables();
    if (!mem_init()) { dc_log("out of memory\n"); g_cold_oom = 1; return 0; }
    hw_reset_defaults();
    HREG(SB_IML6NRM) = HREG(SB_IML6ERR) = HREG(SB_IML4NRM) = 0;
    g_cold_cable = cable & 3;
    g_cold_maple = 1;
    static u8 ocram[0x2000 + 4];
    extern u8 *g_cold_ocram; /* mem.c */
    memset(ocram, 0, sizeof ocram);
    g_cold_ocram = ocram;
    flash_cold_system();
    recomp_init();
    if (!gd_open(gdi_path)) { dc_log("could not open disc %s: %s\n", gdi_path, gd_open_error()); return 0; }
    hle_init();
    u32 size = boot_cold_ram(boot_name, nmax);
    if (!size) return 0;
    *boot_size = size;
    boot_apply_cold_state(&g_cpu, pc);
    g_booted = 1;
    g_line = 0;
    g_field = 0;
    memset(&g_ft, 0, sizeof(g_ft));
    memset(&g_stats, 0, sizeof(g_stats));
    dc_log("coldboot: %s (%u bytes) at 8C010000, IP.BIN at 8C008000, pc=%08X sp=%08X cable %u\n", boot_name,
           (unsigned)size, g_cpu.pc, g_cpu.r[15], (unsigned)g_cold_cable);
    return 1;
}

/* ---- line loop -------------------------------------------------------------- */

/* The HBLANK interrupt line of a field (SPG_HBLANK_INT), as Flycast: mode 0
 * raises it once, at line line_comp_val (bits 0-9), at the start of the line.
 * Modes 1 and 2 (every line_comp_val lines, every line) would be hundreds of
 * interrupts per field and are not modelled: logged once, no interrupt. The
 * game uses mode 0, line 0 (PAL 0x034B0000, NTSC 0x03450000), and unmasks it
 * (SB_IML6NRM bit 5). */
static u32 hblank_line(void) {
    u32 v = HREG(PVR_SPG_HBLANK_INT), mode = (v >> 12) & 3;
    if (LIKELY(mode == 0)) return v & 0x3FF;
    static int logged;
    if (!logged) {
        logged = 1;
        dc_log("spg: HBLANK interrupt mode %u not modelled (SPG_HBLANK_INT %08X)\n", mode, v);
    }
    return 0xFFFFFFFFu;
}

/* Start of a line: vblank and hblank interrupts, the delayed render-done
 * interrupt, HLE DMA ends. */
static inline void line_start(u32 line, u32 vbin, u32 vbout, u32 hbl) {
    g_line = line;
#ifndef __3DS__
    if (UNLIKELY(g_irq_sync)) irqsync_line(); /* the U1 research mode's watchdog (irqsync.h) */
#endif
    /* the 60 fps option: a cadence switch at the frame wait, the effect parity before the vsync (fps60.h) */
    if (UNLIKELY(g_fps60_lines)) fps60_line(line, vbin);
    if (line == vbin) holly_raise(HOLLY_VBLANK_IN);
    if (line == vbout) holly_raise(HOLLY_VBLANK_OUT);
    if (line == hbl) holly_raise(HOLLY_HBLANK);
    if (g_render_pending_lines) {
        if (--g_render_pending_lines == 0)
            holly_raise(HOLLY_RENDER_DONE_VIDEO | HOLLY_RENDER_DONE_ISP | HOLLY_RENDER_DONE_TSP);
    }
    hle_tick();
}

/* The end of a line: timers and the sound side advance by the line. */
static inline void line_end(u32 cycles) {
    tmu_advance(cycles);
    aica_post(cycles);
}

/* Timing of the line loop for the SH-4 / AICA split (only with a platform
 * clock; nothing here touches emulated state). The whole loop is timed
 * exactly. The line ends (timers, aica_post: small, nearly the same on
 * every line) are timed on one line in PROF_EVERY, at a phase drawn anew
 * each frame, and scaled; the SH-4 part is the rest (it includes the few
 * instructions of the loop itself). Work timed exactly where it happens
 * (g_prof_exact: render, disc reads, sound waits, log writes) is never
 * scaled: inside a line end it goes to the AICA part, else to the SH-4.
 *
 * Each clock read is a system call on the 3DS (117 ticks, about 350 CPU
 * cycles, in Azahar), so there are few of them: about 2 per 32 lines. Their
 * cost, the cheapest of 16 back-to-back pairs (measured every 256 frames), is
 * taken out of every interval and charged to neither part (it shows up in
 * main.c's "other"); left in, a scaled interval would carry it times 32. A
 * fixed phase would always or never time work tied to a line (line 310
 * alone holds about 3% of the SH-4 time of a frame in game). */
#define PROF_EVERY 32u /* a power of two */
static u64 g_prof_read;
static u32 g_prof_frames, g_prof_rng = 0x6D2B79F5u;

static void prof_calibrate(void) {
    u64 best = ~(u64)0;
    for (int i = 0; i < 16; i++) {
        u64 a = g_prof_clock();
        u64 b = g_prof_clock();
        if (b - a < best) best = b - a;
    }
    g_prof_read = best;
}

static void __attribute__((noinline)) run_lines_timed(u32 lines, u32 cycles, u32 vbin, u32 vbout, u32 hbl) {
    if ((g_prof_frames++ & 255u) == 0) prof_calibrate();
    u32 r = g_prof_rng; /* xorshift32 */
    r ^= r << 13;
    r ^= r >> 17;
    r ^= r << 5;
    g_prof_rng = r;
    u32 next = r & (PROF_EVERY - 1), n = 0;
    u64 rd = g_prof_read, exa = 0, ends = 0;
    u64 f0 = g_prof_clock();
    for (u32 line = 0; line < lines; line++) {
        line_start(line, vbin, vbout, hbl);
        sh4_run(&g_cpu, (s32)cycles);
#if FAST_RT
        if (UNLIKELY(g_fast_switch)) { /* as in dc_run_frame (the timing of this field ends here) */
            g_prof_sh4 += g_prof_clock() - f0;
            idle_skip_field_end(&g_cpu);
            fast_takeover();
            return;
        }
#endif
        u64 x0 = g_prof_exact;
        if (LIKELY(line != next)) {
            line_end(cycles);
            if (UNLIKELY(g_prof_exact != x0)) exa += g_prof_exact - x0;
        } else {
            u64 t0 = g_prof_clock();
            line_end(cycles);
            u64 t1 = g_prof_clock();
            u64 ex = g_prof_exact - x0, d = t1 - t0, out = ex + rd;
            exa += ex;
            ends += d > out ? d - out : 0;
            n++;
            next += PROF_EVERY;
        }
        if (g_line_hook) g_line_hook();
    }
    idle_skip_field_end(&g_cpu);
    u64 f1 = g_prof_clock();
    u64 aica = PROF_EVERY * ends + exa;
    g_prof_aica += aica;
    /* inside f0..f1: half of f0's read, half of f1's and 2n whole ones */
    g_prof_sh4 += (f1 - f0) - (u64)(2 * n + 1) * rd - aica;
}

/* The current field's line count, cycles per line and interrupt lines (field_begin). */
static u32 g_fl_lines, g_fl_cpl, g_fl_vbin, g_fl_vbout, g_fl_hbl;

/* dc_run_frame's prologue (also the untimed mode's field start) */
static void field_begin(void) {
    if (UNLIKELY(g_stats.frames == 0) && !g_cold_maple) { /* replays read this line back (platform logs); none while
                                                            * the preparation from the disc runs */
        static const char *const names[3] = {"60 Hz, NTSC 480i", "50 Hz, PAL 576i", "VGA"};
        u32 f = video_flag();
        dc_log("video: mode %d flag %u (the game's choice: %s; snapshot %u)\n", g_video_hz, f, f < 3 ? names[f] : "?",
               g_snap_vflag);
    }
    if (UNLIKELY(g_fps60_on)) fps60_field_start((u32)g_stats.frames); /* mode 0: never */
    field_timing();
    g_fl_lines = g_ft.lines;
    g_fl_cpl = g_ft.cpl;
    g_fl_vbin = HREG(PVR_SPG_VBLANK_INT) & 0x3FF;
    g_fl_vbout = (HREG(PVR_SPG_VBLANK_INT) >> 16) & 0x3FF;
    g_fl_hbl = hblank_line();
    g_stats.ta_lists = 0;
    g_stats.ta_bytes = 0;
    g_stats.renders = 0;
}

/* dc_run_frame's epilogue (also the untimed mode's field end) */
static void field_end(void) {
    aica_kick(); /* a parked sound worker runs the frame's tail while the platform presents */
    g_field = (HREG(PVR_SPG_CONTROL) & 0x10u) ? g_field ^ 1u : 0u; /* the next field */
    g_stats.field_cycles = g_fl_lines * g_fl_cpl;
    g_stats.emu_cycles += g_fl_lines * g_fl_cpl;
    g_stats.frames++;
    g_stats.instructions = g_cpu.cycles;
    g_stats.last_pc = g_cpu.pc;
    ta_stats(&g_stats.ta_lists, &g_stats.ta_bytes);
}

#if FAST_RT
/* The fast runtime's device clock (fast.h). Between two calls the clock is at g_line, a line that has started
 * (line_start ran: its interrupts are raised) and not ended. Time passes event by event: dc_fast_advance ends
 * the current line and starts the next line where line_start does something (the field's VBLANK_IN, VBLANK_OUT
 * and HBLANK lines, the line the render done comes at, the next line while a GD DMA end is pending) or ends the
 * field, at most max_lines on. The lines in between only count the render-done countdown down; their ends
 * advance the timers and the sound side, here in one call (tmu_advance and aica_post of n lines are the same as
 * n calls: both accumulate cycles and count whole periods). */
void dc_fast_field_begin(void) {
    field_begin();
    g_line = 0;
    line_start(0, g_fl_vbin, g_fl_vbout, g_fl_hbl);
}
u32 dc_fast_line(void) { return g_line; }
u32 dc_fast_lines(void) { return g_fl_lines; }
u32 dc_fast_field_cycles(void) { return g_fl_lines * g_fl_cpl; }
void dc_fast_aica_cycles(u32 n) { aica_post(n); }
int dc_fast_advance(u32 max_lines, u32 *passed) {
    u32 L = g_line, next = g_fl_lines;
    if (g_fl_vbin > L && g_fl_vbin < next) next = g_fl_vbin;
    if (g_fl_vbout > L && g_fl_vbout < next) next = g_fl_vbout;
    if (g_fl_hbl > L && g_fl_hbl < next) next = g_fl_hbl;
    if (g_render_pending_lines && L + g_render_pending_lines < next) next = L + g_render_pending_lines;
    if (hle_tick_pending()) next = L + 1;
    if (max_lines < next - L) next = L + (max_lines ? max_lines : 1);
    u32 n = next - L;
    *passed = n;
    line_end(n * g_fl_cpl);
    if (g_line_hook) g_line_hook();
    /* the starts of lines L + 1 .. next - 1: only the countdown moves (it never reaches 0 there, by the choice of next) */
    if (g_render_pending_lines) g_render_pending_lines -= n - 1;
    if (next >= g_fl_lines) {
        field_end();
        return 1;
    }
    line_start(next, g_fl_vbin, g_fl_vbout, g_fl_hbl);
    return 0;
}
/* the lines dc_fast_advance(~0) would pass now (to the next event line or the field's end); changes nothing */
u32 dc_fast_event_lines(void) {
    u32 L = g_line, next = g_fl_lines;
    if (g_fl_vbin > L && g_fl_vbin < next) next = g_fl_vbin;
    if (g_fl_vbout > L && g_fl_vbout < next) next = g_fl_vbout;
    if (g_fl_hbl > L && g_fl_hbl < next) next = g_fl_hbl;
    if (g_render_pending_lines && L + g_render_pending_lines < next) next = L + g_render_pending_lines;
    if (hle_tick_pending()) next = L + 1;
    return next - L;
}
#endif

void dc_run_frame(void) {
#if FAST_RT
    if (UNLIKELY(g_fast)) { dc_run_field_fast(); return; } /* the fast runtime (fast.h) */
#endif
    field_begin();
    u32 lines = g_fl_lines;
    u32 cycles_per_line = g_fl_cpl;
    u32 vbin = g_fl_vbin;
    u32 vbout = g_fl_vbout;
    u32 hbl = g_fl_hbl;
    if (g_prof_clock) {
        run_lines_timed(lines, cycles_per_line, vbin, vbout, hbl);
#if FAST_RT
        if (g_fast) return; /* it switched to fast mode: the fast runtime ended the field */
#endif
    } else {
        for (u32 line = 0; line < lines; line++) {
            line_start(line, vbin, vbout, hbl);
            sh4_run(&g_cpu, (s32)cycles_per_line);
#if FAST_RT
            /* fast_switch_request (an E point, host SA_FAST_FROM_E): the rest of this field runs in fast mode, from
             * this line (started, not ended: the fast runtime ends it when time first passes) */
            if (UNLIKELY(g_fast_switch)) { idle_skip_field_end(&g_cpu); fast_takeover(); return; }
#endif
            line_end(cycles_per_line);
            if (g_line_hook) g_line_hook();
        }
        /* a field ends in its exact state: skipped idle passes are brought
         * to their position (idle_skip.c; timed above as SH-4 work) */
        idle_skip_field_end(&g_cpu);
    }
    field_end();
}

/* The preparation from the disc (coldboot.c): one field of dc_run_frame's plain line loop (the exact engine, no
 * fast runtime, no profiling), which stops inside the field when the CPU's instruction count reaches stop_at: on
 * the line where it would pass it, the SH-4 runs only up to that count and the field ends there, unfinished (no
 * line end, no field end). Returns 1 when it stopped, 0 when the field ran whole (as dc_run_frame). The count is
 * the same on every host: the run is deterministic, and the stop is where the PC tool found the game's state of
 * the snapshot (GAMEID_COLD_CYCLES). */
int dc_cold_run_field(u64 stop_at) {
    field_begin();
    for (u32 line = 0; line < g_fl_lines; line++) {
        line_start(line, g_fl_vbin, g_fl_vbout, g_fl_hbl);
        if (g_cpu.cycles + g_fl_cpl > stop_at) {
            if (stop_at > g_cpu.cycles) sh4_run(&g_cpu, (s32)(stop_at - g_cpu.cycles));
            if (g_cpu.cycles >= stop_at) return 1;
            /* the slice ended early (an idle loop): the count was not reached on this line */
            line_end(g_fl_cpl);
            if (g_line_hook) g_line_hook();
            continue;
        }
        sh4_run(&g_cpu, (s32)g_fl_cpl);
        line_end(g_fl_cpl);
        if (g_line_hook) g_line_hook();
    }
    idle_skip_field_end(&g_cpu);
    field_end();
    return 0;
}

/* After the preparation: the cold boot's switches off again (dc_boot then starts the machine afresh). */
void dc_cold_end(void) {
    extern u8 *g_cold_ocram; /* mem.c */
    g_cold_cable = 0;
    g_cold_maple = 0;
    g_cold_ocram = NULL;
    g_booted = 0;
    memset(g_sq, 0, sizeof(g_sq));   /* the store queues (mem.c): a fresh start's zeros */
    g_render_pending_lines = 0;
    ta_reset();
    g_holly_logs = 0; /* the cap of the "GD ATA write" log lines */
}

void dc_set_input(const DcInput *in) { g_input = *in; }
#ifndef __3DS__
void dc_pad_polled(DcInput *in) { *in = g_pad_polled; }
#endif

static u32 fnv_words(const u32 *p, u32 n) {
    u32 h = 2166136261u;
    for (u32 i = 0; i < n; i++) h = (h ^ p[i]) * 16777619u;
    return h;
}

/* The CPU part of dc_state_hash: SH-4 registers and the Holly interrupt
 * state, all owned by the SH-4 thread (no wait for the sound worker). */
static void cpu_words(u32 regs[64]) {
    memcpy(regs, g_cpu.r, 16 * 4);
    regs[16] = g_cpu.sr; regs[17] = g_cpu.pc; regs[18] = g_cpu.pr; regs[19] = g_cpu.gbr;
    regs[20] = g_cpu.mach; regs[21] = g_cpu.macl; regs[22] = g_cpu.fpscr; regs[23] = g_cpu.fpul;
    memcpy(regs + 24, g_cpu.fr, 16 * 4);
    memcpy(regs + 40, g_cpu.xf, 16 * 4);
    regs[56] = (u32)g_cpu.cycles; regs[57] = g_istnrm; regs[58] = g_istext;
    for (int i = 59; i < 64; i++) regs[i] = 0;
#if FAST_RT
    if (g_fast) regs[59] = g_hq_bits; /* fast mode: the raises waiting to become visible (exact runs: 0 as before) */
#endif
}
u32 dc_cpu_hash(void) {
    u32 regs[64];
    cpu_words(regs);
    return fnv_words(regs, 64);
}

void dc_state_hash(u32 *cpu, u32 *ram, u32 *aram) {
    aica_sync();
    *cpu = dc_cpu_hash();
    *ram = fnv_words((const u32 *)g_ram, RAM_SIZE / 4);
    /* A plugged VMU's flash is machine state too (unplugged: hashes as before). */
    if (vmu_plugged()) *ram = (*ram ^ vmu_hash()) * 16777619u;
    *aram = fnv_words((const u32 *)g_aram, ARAM_SIZE / 4);
}

/* dc_extra_hash's words but the last, the Holly and P4 registers' hash */
static void extra_words(u32 w[40]) {
    memcpy(w, g_sq, 16 * 4);
    memcpy(w + 16, g_cpu.r_bank, 8 * 4);
    w[24] = g_cpu.ssr; w[25] = g_cpu.spc; w[26] = g_cpu.sgr; w[27] = g_cpu.vbr; w[28] = g_cpu.dbr;
    w[29] = g_cpu.expevt; w[30] = g_cpu.intevt; w[31] = g_cpu.tra; w[32] = g_isterr;
    w[33] = g_tmu[0].tcnt; w[34] = g_tmu[1].tcnt; w[35] = g_tmu[2].tcnt;
    w[36] = g_tmu[0].tcr | g_tmu[1].tcr << 10 | g_tmu[2].tcr << 20; w[37] = g_tstr;
    w[38] = aica_state_hash();
}
void dc_extra_hash(u32 *ta, u32 *ex) {
    u32 t[3] = {g_ta_hash[0], g_ta_hash[1], g_ta_hash[2]};
    *ta = fnv_words(t, 3);
    aica_sync();
    u32 w[40];
    extra_words(w);
    w[39] = fnv_words(g_holly, sizeof(g_holly) / 4) ^ fnv_words(&g_p4[0][0], sizeof(g_p4) / 4);
    *ex = fnv_words(w, 40);
}
#ifdef DC_LINE_HASH
void dc_line_hash(DcLineHash *l) {
    aica_sync();
    u32 w[64];
    cpu_words(w);
    l->cpu = state_hash(w, 64);
    l->ram = state_hash(g_ram, RAM_SIZE / 4);
    if (vmu_plugged()) { const u32 v[2] = {l->ram, vmu_hash()}; l->ram = state_hash(v, 2); }
    l->aram = state_hash(g_aram, ARAM_SIZE / 4);
    l->ta = state_hash(g_ta_line, sizeof(g_ta_line) / 4);
    extra_words(w);
    w[38] = aica_line_hash(); /* (extra_words has just called aica_state_hash) */
    w[39] = state_hash(g_holly, sizeof(g_holly) / 4);
    w[40] = state_hash(&g_p4[0][0], sizeof(g_p4) / 4);
    l->ex = state_hash(w, 41);
}
#endif
const DcStats *dc_stats(void) { g_stats.gd_reads = gd_sectors_read(); return &g_stats; }

DcFramebuffer dc_framebuffer(void) {
    DcFramebuffer fb;
    u32 ctrl = HREG(PVR_FB_R_CTRL);
    u32 size = HREG(PVR_FB_R_SIZE);
    static const int bpp_tab[4] = {2, 2, 3, 4};
    fb.valid = (ctrl & 1) != 0;
    fb.format = (int)((ctrl >> 2) & 3);
    fb.line_double = (ctrl >> 1) & 1;
    int bpp = bpp_tab[fb.format];
    u32 words = (size & 0x3FF) + 1;
    fb.width = (int)(words * 4 / (u32)bpp);
    fb.height = (int)(((size >> 10) & 0x3FF) + 1);
    u32 modulus = (size >> 20) & 0x3FF;
    fb.stride_bytes = (words + modulus - 1) * 4;
    fb.vram_offset = HREG(PVR_FB_R_SOF1) & 0x00FFFFFCu;
    return fb;
}

int dc_framebuffer_rgba(u32 *out, int max_w, int max_h, int *w, int *h) {
    DcFramebuffer fb = dc_framebuffer();
    int fw = fb.width < max_w ? fb.width : max_w;
    int fh = fb.height < max_h ? fb.height : max_h;
    *w = fw; *h = fh;
    if (!fb.valid || fw <= 0 || fh <= 0) return 0;
    for (int y = 0; y < fh; y++) {
        u32 line = fb.vram_offset + (u32)y * fb.stride_bytes;
        for (int x = 0; x < fw; x++) {
            u32 r = 0, g = 0, b = 0;
            if (fb.format == 0 || fb.format == 1) {
                u32 o = vram_map32(line + (u32)x * 2) & (VRAM_SIZE - 1);
                u16 px; memcpy(&px, g_vram + o, 2);
                if (fb.format == 1) { r = (px >> 11) & 31; g = (px >> 5) & 63; b = px & 31; r = r << 3 | r >> 2; g = g << 2 | g >> 4; b = b << 3 | b >> 2; }
                else { r = (px >> 10) & 31; g = (px >> 5) & 31; b = px & 31; r = r << 3 | r >> 2; g = g << 3 | g >> 2; b = b << 3 | b >> 2; }
            } else if (fb.format == 2) {
                u32 base = line + (u32)x * 3;
                b = g_vram[vram_map32(base) & (VRAM_SIZE - 1)];
                g = g_vram[vram_map32(base + 1) & (VRAM_SIZE - 1)];
                r = g_vram[vram_map32(base + 2) & (VRAM_SIZE - 1)];
            } else {
                u32 o = vram_map32(line + (u32)x * 4) & (VRAM_SIZE - 1);
                u32 px; memcpy(&px, g_vram + o, 4);
                r = (px >> 16) & 0xFF; g = (px >> 8) & 0xFF; b = px & 0xFF;
            }
            out[y * fw + x] = 0xFF000000u | (b << 16) | (g << 8) | r;
        }
    }
    return 1;
}

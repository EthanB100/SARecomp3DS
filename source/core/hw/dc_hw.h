#pragma once

#include "core/types.h"

/* Holly / system bus */
u32  holly_read(u32 addr, int size);
void holly_write(u32 addr, u32 v, int size);
/* SH-4 on-chip peripherals (P4) */
u32  p4_read(u32 addr, int size);
void p4_write(u32 addr, u32 v, int size);
/* P4 register storage (dc_hw.c): register a is g_p4[(a >> 16) & 0xFF][(a & 0xFF) >> 2]. */
extern u32 g_p4[256][64];
/* QACR0 (0xFF000038) or QACR1 (0xFF00003C), read inline: every store-queue flush and the natives' direct TA entry need it. */
static inline u32 sh4_qacr(int idx) { return g_p4[0][idx ? 15 : 14]; }
/* AICA (sound) */
u32  aica_read(u32 addr, int size);
void aica_write(u32 addr, u32 v, int size);
/* System flash */
u32  flash_read(u32 off, int size);
void flash_write(u32 off, u32 v, int size);
/* Tile accelerator area (0x10000000-0x13FFFFFF) */
void ta_area_write(u32 addr, const u8 *data, u32 len);
void ta_fifo_write(u32 addr, const u8 *data, u32 len);
void ta_yuv_init(void);
void ta_yuv_write(const u8 *data, u32 len);
/* TMU start register (TSTR) */
u32 dc_tmu_tstr(void);

/* Holly normal interrupt bits (SB_ISTNRM) */
#define HOLLY_RENDER_DONE_VIDEO 0x00000001u
#define HOLLY_RENDER_DONE_ISP   0x00000002u
#define HOLLY_RENDER_DONE_TSP   0x00000004u
#define HOLLY_VBLANK_IN         0x00000008u
#define HOLLY_VBLANK_OUT        0x00000010u
#define HOLLY_HBLANK            0x00000020u
#define HOLLY_TA_YUV_END        0x00000040u
#define HOLLY_TA_OPAQUE_END     0x00000080u
#define HOLLY_TA_OPAQUE_MOD_END 0x00000100u
#define HOLLY_TA_TRANS_END      0x00000200u
#define HOLLY_TA_TRANS_MOD_END  0x00000400u
#define HOLLY_PVR_DMA_END       0x00000800u
#define HOLLY_MAPLE_DMA_END     0x00001000u
#define HOLLY_MAPLE_VBLANK_OVER 0x00002000u
#define HOLLY_GDROM_DMA_END     0x00004000u
#define HOLLY_AICA_DMA_END      0x00008000u
#define HOLLY_CH2_DMA_END       0x00080000u
#define HOLLY_TA_PUNCH_END      0x00200000u

void holly_raise(u32 bits);
/* Host only: the scanline the current field is at (logs: the step hash, the U1 research mode). */
u32 dc_cur_line(void);
/* Direct pointer into the Holly register file (0x005F0000-0x005FFFFF). */
u32 *holly_reg_ptr(u32 addr);
void holly_raise_ext(u32 bits);
void holly_clear_ext(u32 bits);

/* Machine lifecycle */
typedef struct DcInput {
    u16 buttons;          /* Dreamcast controller bits, 1 = pressed */
    u8 ltrig, rtrig;
    s8 joyx, joyy;        /* -128..127 */
} DcInput;

/* Dreamcast controller button bits (active-high here, inverted on the bus). */
#define DC_BTN_C     0x0001
#define DC_BTN_B     0x0002
#define DC_BTN_A     0x0004
#define DC_BTN_START 0x0008
#define DC_BTN_UP    0x0010
#define DC_BTN_DOWN  0x0020
#define DC_BTN_LEFT  0x0040
#define DC_BTN_RIGHT 0x0080
#define DC_BTN_Z     0x0100
#define DC_BTN_Y     0x0200
#define DC_BTN_X     0x0400
#define DC_BTN_D     0x0800

/* SH-4 clock: emulated time is SH-4 cycles / DC_CPU_HZ seconds. */
#define DC_CPU_HZ 200000000u

typedef struct DcStats {
    u64 frames;           /* fields run: one dc_run_frame is one field (one vblank) */
    u64 instructions;     /* SH-4 instructions executed (idle-skipped time not counted) */
    u64 emu_cycles;       /* emulated time since boot in SH-4 cycles (the sum of field_cycles) */
    u32 field_cycles;     /* length of the last field: lines x cycles per line, from the video registers */
    u32 ta_lists;         /* TA list-end packets seen this frame */
    u32 ta_bytes;         /* bytes pushed into the TA this frame */
    u32 renders;          /* STARTRENDER count this frame */
    u32 gd_reads;         /* sectors read since start */
    u32 maple_dmas;
    u32 last_pc;
} DcStats;

typedef struct DcFramebuffer {
    int valid;
    int width, height;
    int format;           /* 0=RGB555 1=RGB565 2=RGB888 3=ARGB8888 */
    int line_double;
    u32 vram_offset;      /* FB_R_SOF1 */
    u32 stride_bytes;
} DcFramebuffer;

extern void (*g_line_hook)(void);  /* optional per-scanline debug hook */

/* Optional profiling: if set, dc_run_frame accumulates ticks of this clock
 * spent in the SH-4 and in the AICA/ARM7 (g_prof_sh4, g_prof_aica). */
extern u64 (*g_prof_clock)(void);
extern u64 g_prof_sh4, g_prof_aica;
extern u64 g_prof_exact; /* exactly timed work inside sh4_run / aica_post (render, disc, waits, logs) */

/* Where the emulation thread is when it is not running guest code, for the 3DS watchdog's hang report
 * and crash dump (hwlog.c): set around the slow paths only (the STARTRENDER handler, the waits for the
 * sound and disc workers, the platform's GPU wait), never per instruction, and put back afterwards, so
 * it nests. g_emu_wakes counts passes through those waits (each yield or wake-up): between two samples it
 * moves while the thread is alive in a wait and stands still while it is blocked, or busy elsewhere.
 * Neither changes anything the emulation computes. */
enum {
    EW_GUEST,       /* guest code, or host work not listed here */
    EW_RENDER,      /* STARTRENDER: the TA's draw order (ta.c) */
    EW_AICA_SYNC,   /* aica_sync: waiting for the sound worker to catch up */
    EW_AICA_QFULL,  /* aica_post: the sound queue is full */
    EW_GD_WAIT,     /* a disc read waits for a chunk the read-ahead worker is reading */
    EW_GD_READ,     /* a disc read on the SH-4 thread (SD card) */
    EW_PLATFORM     /* the platform's own steps from here on (3DS: hw.h) */
};
#ifdef SA_HWTEST
/* The hardware test only: the natives' strips copied into the capture (ta_strips, ta_strip_vertex; ta.c), a mark for
 * the where: line's strip share. Out of the platform's range on purpose, so the other values stay as they were. */
enum { EW_TA_STRIP = 31 };
#endif
extern volatile u32 g_emu_where, g_emu_wakes;
static inline u32 emu_where_set(u32 w) {
    u32 o = g_emu_where;
    g_emu_where = w;
    return o;
}

/* Debug: hash of the emulated machine state (CPU registers, main RAM, sound
 * RAM) for cross-platform divergence checks. */
void dc_state_hash(u32 *cpu, u32 *ram, u32 *aram);
/* Just the CPU part (registers and interrupt state): cheap, for per-frame
 * divergence checks. */
u32 dc_cpu_hash(void);
/* What dc_state_hash cannot see (host SA_STATELOG lines, after the main
 * hash): *ta = everything the guest wrote to the TA area since boot (the
 * output of native blocks that only emit TA data), *ex = store queues,
 * banked and control registers outside dc_cpu_hash, TMU, Holly and P4
 * register files, AICA registers, channels and ARM7 registers, and the mixed
 * audio. The TA and mixer parts accumulate only while g_state_extra is set:
 * set it before the first frame. It also makes the AICA mix every sample
 * whatever g_aica_mix says, so ex is the same whether audio plays or not. */
extern int g_state_extra;
void dc_extra_hash(u32 *ta, u32 *ex);
#if !defined(__3DS__) || defined(SA_STATELOG)
/* The columns of a state line: what dc_state_hash and dc_extra_hash cover, by the state lines' own hash (statehash.h):
 * faster over the whole RAM on every field, and it sees two words that differ in their top bits only (two floats'
 * signs), where the checkpoints' hash does not. Checkpoints keep dc_state_hash. */
#define DC_LINE_HASH 1
typedef struct DcLineHash { u32 cpu, ram, aram, ta, ex; } DcLineHash;
void dc_line_hash(DcLineHash *l);
#endif
/* While g_state_extra: hash a 32-byte polygon FIFO parameter that went to
 * the TA without ta_area_write (ta_strip_vertex), as ta_area_write would. */
void dc_ta_hash_fifo(const u32 *p);
/* Host only: called at every write to the polygon FIFO, before it is hashed, while g_state_extra (NULL: nobody). The
 * switch mixer's check (platform/host/keymix_host.c). */
extern void (*g_ta_watch)(void);

int  dc_boot(const char *content_dir, const char *gdi_path);
/* The boot's steps, for a platform that times them for its log: called as each ends, with its name (NULL: nobody). */
extern void (*g_boot_step)(const char *done);
/* dc_boot from the image the preparation from the disc left in main RAM (coldboot.h), without a file. */
int  dc_boot_ram(const char *gdi_path);
/* The preparation from the disc (coldboot.c): main RAM as the boot ROM leaves it; dc_boot never calls it. */
int  dc_boot_cold(const char *gdi_path, u32 cable, u32 pc, char *boot_name, size_t nmax, u32 *boot_size);
/* Set when one of the boot's allocations failed (dc_boot_cold's memory, boot_cold_ram's IP.BIN, gd_read_file's
 * buffer): coldboot.c clears it before the preparation and then reports out of memory, not a disc fault. */
extern int g_cold_oom;
/* One field of the preparation, stopping when the CPU's instruction count reaches stop_at (1: stopped), and the
 * switches of the preparation off again (coldboot.c). */
int  dc_cold_run_field(u64 stop_at);
void dc_cold_end(void);
/* Video mode, 60 (default) or 50: 60 sets the game's own 50/60 Hz flag to
 * 60 Hz, and the game switches to NTSC 480i (59.94 fields/s) at its next
 * video init (frame 206); 50 keeps the snapshot's choice, PAL 576i (50
 * fields/s). Both run the game at its real speed per emulated second. Call
 * it after dc_boot (or before: dc_boot applies the mode) and before the
 * first dc_run_frame; returns 0 for another value or once a field has run.
 * The first field logs "video: mode N ..." (replays read it back). */
int  dc_set_video_mode(int hz);
/* Sound Output of the game's own Options, 0 stereo (default) or 1 mono. The game keeps it in the console's flash
 * (flash_settings.h), which lasts only as long as the app runs; the platform keeps the choice and gives it back here
 * before the first dc_run_frame (after dc_boot or before it; 0 once a field has run): the game's page then shows it, and
 * the sound chip starts in it (aica_start_mono). dc_sound_output: the choice now, changed by the game's page. */
int  dc_set_sound_output(int mono);
int  dc_sound_output(void);
/* hle.c: the program wrote into the flash partition that holds the choice */
void dc_flash_settings_written(void);
/* Runs one field (one vblank): the SPG registers set its length, about
 * 1/50 s (PAL 576i) or 1/59.94 s (NTSC 480i) of emulated time; see
 * DcStats.field_cycles. */
void dc_run_frame(void);
void dc_set_input(const DcInput *in);
/* The controller bus's list (maple.h): 1 (the default): an entry without a question, as the fillers the game puts between
 * a memory card command and the controller's question, is one word, as on the bus. 0: two words, as every version until
 * 0.5.0 read it: the game then lost the controller while it used the card. A recording made so goes the same way only so:
 * its log has no "maple: busword on" line, and its replay sets 0 before the first field (core/game/replog.h). */
extern int g_busword;
/* Host only: the controller state the game's last Maple GET_CONDITION returned (logs only: the step hash). */
void dc_pad_polled(DcInput *in);
/* Host only, the fast engine's gameplay check (platform/host/stepx.c, docs/FASTCHECK.md): g_maple_pad_hook (NULL by
 * default) sees each GET_CONDITION's pad before it is written and may replace it; dc_ta_ep_take returns the hash of
 * the TA stream since its last call (the stream of dc_extra_hash's ta, while g_state_extra) and restarts it. */
extern void (*g_maple_pad_hook)(DcInput *in);
u32 dc_ta_ep_take(void);
const DcStats *dc_stats(void);
/* Host only (platform/host/capture.c): what of the devices' state the interrupts' handlers and the clock read, by the names
 * of its variables: tools/layout/armsim puts it into the variables of the same names in the 3DS program. */
typedef struct { const char *name; const void *at; u32 bytes; } DcVar;
const DcVar *dc_state_vars(u32 *n);
DcFramebuffer dc_framebuffer(void);
/* Convert the current displayed framebuffer to RGBA8 (w*h pixels). */
int dc_framebuffer_rgba(u32 *out, int max_w, int max_h, int *w, int *h);

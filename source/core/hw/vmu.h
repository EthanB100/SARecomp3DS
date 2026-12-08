#pragma once

#include "core/types.h"

/* Dreamcast Visual Memory Unit (VMU) in expansion slot 1 of controller A
 * (slot 2 stays empty): the Maple bus storage, LCD and clock functions over a
 * 128 KB flash image (256 blocks of 512 bytes, the same raw layout as other
 * emulators' VMU .bin files).
 *
 * The image is emulated state: the platform plugs the VMU and sets its image
 * once, before the first frame, and from then on only the game changes it
 * (BLOCK_WRITE). It is part of dc_state_hash while plugged. Writing it back
 * to a file happens between frames (vmu_store.c with the platform's file
 * operations): vmu_writes() changes when the image did. See docs/design/saves-vmu.md,
 * "Saves (VMU)". */

#define VMU_SIZE   0x20000u
#define VMU_BLOCK  512u

/* Plug (1) or unplug (0) the VMU. Unplugged (the default) is the machine as
 * before VMU support: the controller reports no expansion device. */
void vmu_plug(int plugged);
int  vmu_plugged(void);
/* Back to a fresh process's state: unplugged, no image, the write, clock and screen counters at 0 (coldboot.c, after
 * the preparation's card made in memory). */
void vmu_reset(void);

/* A freshly formatted, empty VMU (system block, FAT, empty directory; fixed
 * date, so the image and its hash are always the same). */
void vmu_format(u8 *img);
/* 1 if img (size bytes) looks like a formatted VMU: right size and the 0x55
 * format mark of the system block. */
int  vmu_image_ok(const u8 *img, u32 size);
/* Replace the image (VMU_SIZE bytes); NULL formats a fresh one. */
void vmu_set_image(const u8 *img);
const u8 *vmu_image(void);
/* Storage block writes accepted so far (changes when the image changed). */
u32  vmu_writes(void);
/* Clock (F_CLOCK) block reads answered so far. The VMU clock is the AICA RTC
 * (it was rtc_base + fields/60 in older builds): a recording whose
 * session read it may not replay across that change, so the host's
 * "vmu: end" line and the 3DS's end: line (vmuclock) show the count. */
u32  vmu_clock_reads(void);
/* FNV-1a over the image. */
u32  vmu_hash(void);
/* The same hash over any VMU_SIZE-byte image. */
u32  vmu_hash_of(const u8 *img);
/* Hash of a freshly formatted image (vmu_format). */
u32  vmu_fresh_hash(void);
/* 1 when the last storage block write completed the FAT block (its last
 * phase). Sonic Adventure ends every save with it (data blocks, directory,
 * FAT), so the image then holds a finished save even before the quiet
 * period of the platform's save rule has passed (vmu_store.c). */
int  vmu_save_finished(void);
/* The 48x32 1-bit LCD picture last sent by the game (192 bytes, row-major,
 * MSB = leftmost pixel) and a counter that changes with every LCD write. */
const u8 *vmu_lcd(u32 *gen);

/* One Maple frame addressed to the VMU (dc_hw.c). cmd and in[0..nin-1] are
 * the request's command and data words; the response data goes to out (room
 * for 256 words), its length to *nout. rtc is the emulated clock (seconds
 * since 1950). Returns the response code. */
u32 vmu_maple(u32 cmd, const u32 *in, u32 nin, u32 *out, u32 *nout, u32 rtc);
/* Log Maple traffic to the VMU (dc_log), for debugging. */
extern int g_vmu_log;
/* The 24 bytes GET_MEMORY_INFO answers instead of the system block's 0x40-0x57 (the cold boot's card,
 * platform/host/coldboot.c, whose system block holds other bytes there). NULL normally. */
extern const u8 *g_vmu_minfo;
/* The card answers DEVICE_REQUEST as a storage unit without the LCD and the clock (the cold boot's card).
 * 0 normally. */
extern int g_vmu_storage_only;

/* Session logs and replays. A session log records which VMU it started from:
 *   "vmu: a1 none"                 no VMU (also assumed when the line is missing:
 *                                  logs from before VMU support)
 *   "vmu: a1 fresh hash XXXXXXXX"  freshly formatted
 *   "vmu: a1 file hash XXXXXXXX"   from a file (hash of the image at boot; a
 *                                  new file is the fresh image, 92CE07CE)
 * vmu_log_line formats the current state; vmu_parse_log_line returns 1 for a
 * "vmu:" line with *kind (VMU_LOG_*) and *hash filled (hash 0 for "none"). */
enum { VMU_LOG_NONE, VMU_LOG_FRESH, VMU_LOG_FILE };
int  vmu_log_line(char *out, u32 size, int from_file);
int  vmu_parse_log_line(const char *line, int *kind, u32 *hash);

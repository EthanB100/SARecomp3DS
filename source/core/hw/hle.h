#pragma once

#include "core/types.h"
#include "core/sh4.h"

/* Opens the disc: a .gdi whose track lines are "no lba ctrl ssize name
 * offset", the name bare (TOSEC) or in double quotes (Redump, chdman), sector
 * sizes 2048 (.iso tracks) or 2352. Logs a "gdi: track" line per track and
 * the reason for a refusal; returns 0 without the high-density data track.
 * gd_open_error: why the last gd_open returned 0, one short phrase without
 * the .gdi's path ("cannot open track03.bin (the data track)"; dc_boot puts
 * it on its "could not open disc" line, the line the 3DS shows under "Boot
 * failed"); "" after a success. */
int  gd_open(const char *gdi_path);
const char *gd_open_error(void);
u32  gd_sectors_read(void);
int  gd_read_sectors(u32 fad, u32 count, u8 *dst);
/* Is the copy of the disc whole (gameid.c)? gd_holds: do the track files, by their lengths, hold every one of these bytes from
 * the sector fad on? gd_unwritten: 1 when the file of so many sectors at fad was certainly never written, though the track file
 * is long enough: some programs give a file its whole length before they copy, so a copy that broke off keeps an empty or
 * foreign end. gd_track_sectors: the whole sectors of the track file that fad lies in. */
int  gd_holds(u32 fad, u32 bytes);
int  gd_unwritten(u32 fad, u32 sectors);
u32  gd_track_sectors(u32 fad);
/* The hardware test's probe: one request of n raw sectors at fad (2352 bytes each at most) into raw, past the cache and the
 * statistics. 0: not all of them in one track, or cut short. */
int  gd_probe_read(u32 fad, u32 n, u8 *raw);
/* Disc metadata bounds: a directory is read up to GD_DIR_MAX bytes, and
 * gd_read_file refuses a file larger than GD_FILE_MAX. */
#define GD_DIR_MAX  (64u << 20)
#define GD_FILE_MAX (64u << 20)
/* Read a whole file from the data track's ISO9660 file system ("/DIR/NAME.EXT").
 * Allocates *data (free() it). Returns 0 if not found. */
int  gd_read_file(const char *path, u8 **data, u32 *size);
/* size bytes of a file from byte offset (only the sectors that hold them are read; offset + size within the file).
 * Allocates *data (free() it). Returns 0 if not found or out of range. */
int  gd_read_file_part(const char *path, u32 offset, u32 size, u8 **data);
/* ISO9660 on the data track (gameid.c): the root directory from the primary
 * volume descriptor; one name in a directory (case-insensitive, without the
 * ";1" version and a trailing '.'), LBAs as on disc (FAD - 150); the length
 * of a record's name without them. */
int  gd_iso_root(u32 *lba, u32 *size);
int  gd_iso_find(u32 dir_lba, u32 dir_size, const char *name, u32 *lba, u32 *size, int *is_dir);
size_t gd_iso_name_len(const char *en, size_t nl);
/* gd_quiet(1) ... gd_quiet(0) around the boot's own disc reads (gameid.c):
 * the sector counter and the statistics are put back afterwards, and the
 * run cache is emptied, so the game's reads and the 'disc sectors' figures
 * are as without them (call before the read-ahead worker starts). */
void gd_quiet(int on);
/* Disc I/O statistics (times in g_prof_clock ticks, exact): calls of
 * gd_read_sectors, file reads, seeks, short reads (zero-filled). fsreads and
 * seeks are the SH-4 thread's own reads (with read-ahead on: its misses).
 * Read-ahead (gd_async_*): hits = sectors copied from read-ahead chunks,
 * waits / wait_ticks = times (and time) the SH-4 thread blocked for a chunk
 * the worker was reading, ahead = worker reads, unused = worker reads evicted
 * without a hit, cancels = queued chunks dropped before the worker read them,
 * busy_ticks = worker time in reads. ticks includes wait_ticks.
 * kept, kept_sectors = commands (and their sectors) served from the kept files. */
typedef struct GdStats {
    u64 ticks, max_ticks, wait_ticks, busy_ticks;
    u32 calls, fsreads, seeks, errors, sectors;
    u32 hits, waits, ahead, unused, cancels;
    u32 kept, kept_sectors;
} GdStats;
void gd_stats(GdStats *s);
extern u32 g_gd_log_max; /* "gd:" log lines at most (default 400) */

/* Disc read-ahead on a second thread. A worker running gd_worker() reads the
 * sectors that follow the game's reads (each sequential stream, up to 80
 * sectors ahead, never past the end of the disc file) into a cache with its
 * own file handles, so the HLE copies instead of reading the SD card.
 * Commands still complete inside the same syscall, so emulated time and the
 * data delivered are exactly as with synchronous reads: only wall time
 * changes. A sector the worker is still reading makes the SH-4 thread wait
 * for it; one it has not started is read synchronously as before.
 * gd_async_open (SH-4 thread, after gd_open): allocates the cache (8 x 16
 * raw sectors, 294 KB), opens the worker's file handles and reads the file
 * extents from the disc's ISO9660 directories; 0 on failure.
 * Hooks (any may be NULL; they change timing only): park blocks the idle
 * worker until kick (a kick that comes first must not be lost), wait blocks
 * the SH-4 thread until done (same rule); either may also return early (a
 * timeout), the loops look again. Then start the worker thread and
 * gd_async_set(1). gd_async_stop: back to synchronous reads, waits for a read
 * in flight, makes gd_worker return; gd_async_close (after the worker
 * returned, or if it never ran) frees everything. */
int  gd_async_open(void (*park)(void), void (*kick)(void), void (*wait)(void), void (*done)(void));
void gd_async_set(int on);
int  gd_async_on(void);
void gd_worker(void);
void gd_async_stop(void);
void gd_async_close(void);
/* Kept files: every level load reads the same twenty-odd files again (the player's sounds, the common objects and textures;
 * about 0.9 MB). gd_keep_open gives them memory (whole sectors of 2,048 bytes, 200 KB to 8 MB of it are used); from then on a
 * command that reads one whole file of up to 100 sectors is kept, and the next command for it is served from memory: the same
 * bytes inside the same syscall. Needs the file extents of gd_async_open (0 without them). gd_keep_close gives the memory
 * back (NULL: none) and nothing is kept any more. Both on the SH-4 thread. */
int  gd_keep_open(void *mem, u32 bytes);
void *gd_keep_close(void);
/* 1 (default): a command of more than 16 sectors into main RAM is read from the image with requests of up to 128 sectors instead
 * of 16; 0: 16 as before. The same bytes inside the same syscall. */
extern int g_gd_big;
/* The read-ahead worker for a hang report (any thread): its state (GDW_*), the chunk it reads last or now
 * (fad, sectors) and since when (g_prof_clock ticks), its reads so far, whether the SH-4 thread waits for
 * it, and each chunk's state as a letter (F free, Q queued, B being read, R ready). */
enum { GDW_NONE, GDW_LOOK, GDW_PARKED, GDW_READING, GDW_EXITED };
typedef struct GdWorkerDiag {
    u32 on, state, chunk, fad, n, reads, waiting, parked;
    u64 read_t0;
    char chunks[12];
} GdWorkerDiag;
void gd_async_diag(GdWorkerDiag *d);

void hle_init(void);
void hle_tick(void);
/* 1 once the game has left for the console's own menu (system call 0x8C0000E0 with r4 = 1, which never returns on a
 * Dreamcast): A+B+X+Y+START on the SEGA logo, in the opening movie and on the title screen end there (0x8C01025A shuts the
 * game's libraries down first, so nothing can go on). There is no such menu here: the call returns into an endless wait
 * (0x8C641F98), and the app closes as with START+SELECT at the end of that field. */
int hle_left(void);
/* a GD DMA end is waiting for the next line start (the fast runtime's device clock, fast.h) */
int hle_tick_pending(void);
void boot_apply_postpal_state(Sh4 *c);
/* The preparation from the disc (dc_boot_cold, coldboot.c); dc_boot never calls them. */
u32 boot_cold_ram(char *boot_name, size_t nmax);
void boot_apply_cold_state(Sh4 *c, u32 pc);
void hle_cold_gd_time(u32 lines);
void hle_cold_reset(void);

void holly_clear_ext(u32 bits);
u8 *flash_data(void);

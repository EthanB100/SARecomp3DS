/* SD card logger, crash handler and hang watchdog (see hw.h).
 *
 * Text and CSV lines go into RAM buffers, which are written with one raw
 * FSFILE_Write per file and FS_WRITE_FLUSH, so the card is up to date after
 * every write (newlib stdio wrote every 1 KB mid-frame and never committed
 * the file).
 *
 * The log writer thread (hwlog_async_start, after the boot; config
 * log_thread, default 1): the writes leave the emulation thread. A New 3DS
 * spent 280 ms in each two-second flush of the hardware-test build (12% of
 * the run) and 41 ms a second in the play
 * build, all of it on the emulation thread. Each buffer is then two halves:
 * the producers (any thread) append to one, the writer writes the other. A
 * flush (hwlog_flush, between frames) is a request: a counter and a signal,
 * microseconds. The writer, on core 1 below the main thread's priority,
 * takes the producers' half when it is free (the halves swap under the
 * buffer lock: no copy), writes it and finishes it; requests made while it
 * writes are served right after. The emulation thread waits for it only
 * when a half is nearly full (hwlog_printf, hwlog_csv) and in
 * hwlog_flush_all (the exits, HOME/sleep: everything on the card first);
 * every wait is counted (qwait on the flush: lines). Lines
 * keep their order: a half is written whole, in order, and what the card
 * refused is written first the next time, before the writer takes another
 * half. The writer owns the session files' state (handles, offsets, CRCs,
 * g_dir, the resume record) under g_io_lock, which hwlog_put_file, the aux
 * file and the boot commits take too. Without the thread (log_thread=0, no
 * thread on another core) the main thread writes in the flush, as before:
 * it first waits for the sound worker (so the worker gains no free time),
 * and its duration goes to g_hw_excl, which the frame timing leaves out.
 *
 * An optional aux file (hwlog_aux_open: the benchmark build's
 * bench_frames.csv) is written by the main thread in the flush, only when
 * its buffer is half full.
 *
 * config log=0 (the play app; hw.h): hwlog_open opens no file and
 * leaves the last session's log.txt and log_vmu.bin where they are; every
 * line is dropped where it is made, no flush writes anything, and a crash or
 * hang writes no report. The test builds (LOG_ALWAYS) always log.
 *
 * The crash handler (threadOnException, one stack per thread) and the
 * watchdog use only raw FS calls and a hand-written hex formatter: the
 * faulting or stuck thread may hold the malloc or stdio lock.
 *
 * Save states (Azahar). A state restores this module's RAM (the files'
 * offsets, the buffers, the run number) but not the SD card, where the
 * abandoned timeline kept writing after the state was saved. So before every
 * write to the session folder (each flush, hwlog_put_file, the boot commits)
 * resume_check() compares log.txt's real size with the offset this timeline
 * wrote. The common answer, "equal", costs one 2-byte read at the end of the
 * file through the open write handle (hw_at_end: a read returns what the file
 * holds, where Azahar's GetSize on an open handle returns the size it had when
 * the state was saved). Anything else is measured through a handle opened for
 * the purpose (a handle that no longer answers is opened again by its path),
 * and on a console (g_is_emu 0: no save states) nothing is checked at all.
 * Equal is the same timeline. Any other size (longer: a state was loaded; shorter
 * or missing: a state from another SD card) and the session goes on in a
 * child folder (RUNDIRS: the next free number, latest.txt names it) whose
 * log.txt starts with one "resume:" record (the parent's folder, how many of
 * its log.txt/frames.csv bytes are this timeline's, their CRC-32) and then
 * holds exactly what the app goes on writing; frames.csv starts with a "#"
 * record line. The parent is never written again. The records are what a
 * reader needs to join parent prefix + child into the log one continuous
 * timeline would have written. Builds with one log.txt (play,
 * benchmark) keep it: the record goes after what the other timeline wrote,
 * and the log continues behind it, nothing overwritten. */
#include "hw.h"

#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/sound/aica.h"
#include "core/hw/dc_hw.h"
#include "core/hw/hle.h"
#include "core/video/render_job.h"
#include "core/sh4.h"

#if defined(__has_include)
#if __has_include("build_id.h")
#include "build_id.h" /* written by build.sh, not in git */
#endif
#endif
#ifndef SA_BUILD_ID
#define SA_BUILD_ID "unknown"
#endif
#ifndef SA_BUILD_FLAGS
#define SA_BUILD_FLAGS ""
#endif
const char g_build_id[] = SA_BUILD_ID;
const char g_build_flags[] = SA_BUILD_FLAGS;
const char g_flavour_hwlog[] = SA_FLAVOUR;

/* Every byte of .bss comes out of the Old 3DS linear heap: 128 KB of text
 * and 64 KB of CSV hold several flush periods (about 2 s of data is 20-40 KB).
 * With the writer thread each is two halves (the same bytes). */
#define LOG_CAP (128u << 10)
#if defined(SA_STAMPS)
#define CSV_CAP (192u << 10) /* the stamps' columns (core where.h) add about 150 bytes to a row: more than 2 s fit in a half */
#elif RUNDIRS
#define CSV_CAP (64u << 10)
#else
#define CSV_CAP 64u
#endif
#define LOG_HALF (LOG_CAP / 2)
#define CSV_HALF (CSV_CAP / 2)

/* off: where this timeline writes next (the bytes it wrote, a log continued after a save state aside);
 * crc: CRC-32 (zlib's) of those bytes, kept for the session files (crc_on); path: to open it again. */
typedef struct HwFile { Handle h; u64 off; u32 crc; u8 crc_on; char path[64]; } HwFile;

static FS_Archive g_sd;
static int g_sd_open;
static HwFile g_flog, g_fcsv, g_faux;
static char g_dir[48];            /* "/3ds/sarecomp/logs/0001" or "/3ds/sarecomp" */
static char g_crash_path[80], g_hang_path[80];
static int g_run_no;
/* Save states: the chain's first folder, this timeline's resumes, the frame of the last one; the aux
 * file's name (it is opened again in a child folder). */
#if RUNDIRS
static int g_root_no;
#endif
static volatile u32 g_resume_seq, g_resume_frame; /* set by whoever writes (the writer thread), read by the main thread */
static char g_aux_name[24];
static u32 g_crc_tab[256];
static volatile int g_log_live;   /* 1: log.txt was opened, 0: no session log, -1: stopped (no child folder) */
static int g_log_off;             /* config log=0: nothing is logged or written (set once, by hwlog_open) */
static int resume_check(void);

/* The producers append to g_logbuf / g_csvbuf (g_loglen, g_csvlen bytes of g_logcap / g_csvcap) under g_lock:
 * the whole buffer without the writer thread, else half g_act of it (the other half is the writer's batch). */
static char g_logmem[LOG_CAP];
static char g_csvmem[CSV_CAP];
static char *volatile g_logbuf = g_logmem, *volatile g_csvbuf = g_csvmem;
static volatile u32 g_logcap = LOG_CAP, g_csvcap = CSV_CAP;
static volatile u32 g_loglen;
static volatile u32 g_csvlen;
static u32 g_act;
static LightLock g_lock;
static int g_lock_ready;

/* ---- the writer thread's state ---- */
/* The batch the writer has: half idx of both buffers, nl text bytes of which ldone are on the card, nc CSV bytes
 * (cdone: written, once), the frame when it was taken. Changed by the writer only (the take under g_lock); the
 * crash handler and the hang report read it. */
typedef struct Batch { u32 idx, nl, nc, ldone, cdone, frame; } Batch;
static Batch g_b;
static volatile int g_async;      /* the writer thread runs (set and cleared by the main thread while the writer is idle) */
static Thread g_wr_th;
static LightEvent g_wr_ev;
static LightLock g_io_lock;       /* the session files' state: g_flog.. g_faux, g_dir, g_run_no, resume_check */
static volatile u32 g_wr_quit, g_wr_stuck;
/* Flush requests: made (the main thread, under g_lock), taken (the writer swapped the halves: everything logged
 * before the request is in its batch) and done (that batch is on the card). */
static volatile u32 g_req_seq, g_take_seq, g_done_seq;
#define WR_WAIT_TICKS ((u64)SYSCLOCK_ARM11 * 2) /* the longest wait for the writer; then it counts as stuck until it finishes */
/* The card takes nothing (full): set by a write of log.txt that brought no byte onto it, cleared by one that did. While it
 * is set the card is asked once a second, and a session that is no recording never waits for the writer. */
static volatile u32 g_refused;
static u64 g_refused_t; /* when it said so last (whoever writes) */
/* The flush: lines' figures. Batches written (either way), the last one's bytes, its parts (ticks: aica_sync, resume
 * check, log.txt write, frames.csv write) and its whole time; the main thread's waits for the writer (a nearly full
 * half, flush_all) and for the session files' lock (put_file, the aux file, while the writer writes). */
static u32 g_batches, g_fl_bytes;
static u64 g_fl_ticks, g_st_sync, g_st_chk, g_st_wlog, g_st_wcsv;
static u32 g_qwaits, g_iowaits;
static u64 g_qwait_ticks, g_iowait_ticks;
/* The aux file (hwlog_aux_open): the caller's buffer, main thread only. */
static char *g_auxbuf;
static u32 g_auxcap;
static volatile u32 g_auxlen;

u32 g_log_drops, g_log_trunc, g_flushes; /* g_log_trunc: hwlog_printf pieces cut at HWLOG_LINE_MAX */
u64 g_flush_max;
u32 g_write_fail;                 /* failed or short SD writes (any file of the logger) */
u64 g_write_lost;                  /* bytes that did not reach the card (dropped CSV, short writes not retried) */
static u32 g_write_fail_logged, g_csv_drops;
static volatile int g_csv_stopped; /* frames.csv given up (a failed write) */
volatile u32 g_hw_beat;
volatile u32 g_core1_beat[C1_N];
u32 g_aux_drops, g_aux_writes;
u64 g_aux_bytes, g_aux_ticks;
volatile u32 g_hw_phase, g_hw_frame, g_hw_paused, g_hw_menu;
volatile u32 g_crash_warp[6], g_crash_warp_set;
volatile u32 g_crash_skip[2];
u64 g_hw_t0, g_hw_excl, g_log_ticks;
u64 g_nopic_ticks;
u32 g_main_tid;
int g_in_emu;                      /* main.c: inside dc_run_frame */
volatile u32 g_crash_guest_pc;

static int on_main_thread(void) {
    u32 tid = 0;
    svcGetThreadId(&tid, CUR_THREAD_HANDLE);
    return tid == g_main_tid;
}

static void crc_init(void) {
    for (u32 i = 0; i < 256; i++) {
        u32 c = i;
        for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        g_crc_tab[i] = c;
    }
}

/* zlib's crc32(): crc_upd(crc_upd(0, a), b) == crc32(a + b) */
static u32 crc_upd(u32 crc, const void *p, u32 n) {
    const u8 *b = (const u8 *)p;
    crc = ~crc;
    while (n--) crc = g_crc_tab[(crc ^ *b++) & 0xFFu] ^ (crc >> 8);
    return ~crc;
}

/* The flags of the session files: write, and in an emulator read too (hw_at_end reads the end of the file through
 * the write handle; a console never does, and opens as before). */
#define OPEN_RW (FS_OPEN_WRITE | (g_is_emu ? FS_OPEN_READ : 0))

static int hw_open(HwFile *f, const char *path, int truncate) {
    f->h = 0;
    f->off = 0;
    f->crc = 0;
    f->crc_on = 0;
    size_t pn = strlen(path); /* kept to open it again (the session files' paths are short; a longer one is not) */
    if (pn >= sizeof f->path) pn = 0;
    memcpy(f->path, path, pn);
    f->path[pn] = 0;
    if (!g_sd_open) return 0;
    if (R_FAILED(FSUSER_OpenFile(&f->h, g_sd, fsMakePath(PATH_ASCII, path), OPEN_RW | FS_OPEN_CREATE, 0))) {
        f->h = 0;
        return 0;
    }
    if (truncate) FSFILE_SetSize(f->h, 0);
    else {
        u64 sz = 0;
        if (R_SUCCEEDED(FSFILE_GetSize(f->h, &sz))) f->off = sz;
    }
    return 1;
}

/* Returns the bytes written; a failed or short write is counted in g_write_fail (a full SD card:
 * the caller keeps what did not reach the card, or counts it as lost). */
static u32 hw_write(HwFile *f, const void *p, u32 n, int commit) {
    u32 w = 0;
    if (!f->h || !n) return 0;
    Result rc = FSFILE_Write(f->h, &w, f->off, p, n, commit ? FS_WRITE_FLUSH : 0);
    if (w > n) w = 0;
    if (R_FAILED(rc) || w < n) __atomic_fetch_add(&g_write_fail, 1u, __ATOMIC_RELAXED); /* the writer thread too */
    if (f->crc_on && w) f->crc = crc_upd(f->crc, p, w);
    f->off += w;
    return w;
}

static void hw_close(HwFile *f) {
    if (f->h) FSFILE_Close(f->h);
    f->h = 0;
}

const char *hwlog_dir(void) { return g_dir; }
int hwlog_run_number(void) { return g_run_no; }

static void mkdir_sd(const char *p) { FSUSER_CreateDirectory(g_sd, fsMakePath(PATH_ASCII, p), 0); }

#if RUNDIRS
/* The highest number among the folders NNNN in base, with the same raw FS session as the writes
 * (0: none; -1: the folder cannot be listed). */
static int scan_runs(const char *base) {
    Handle d;
    if (R_FAILED(FSUSER_OpenDirectory(&d, g_sd, fsMakePath(PATH_ASCII, base)))) return -1;
    static FS_DirectoryEntry e[8];
    int n = 0;
    u32 got = 0;
    while (R_SUCCEEDED(FSDIR_Read(d, &got, 8, e)) && got) {
        for (u32 i = 0; i < got; i++) {
            if (!(e[i].attributes & FS_ATTRIBUTE_DIRECTORY)) continue;
            int k = 0, j = 0;
            for (; e[i].name[j] && j < 8; j++) {
                u16 c = e[i].name[j];
                if (c < '0' || c > '9') break;
                k = k * 10 + (c - '0');
            }
            if (j > 0 && !e[i].name[j] && k > n) n = k;
        }
    }
    FSDIR_Close(d);
    return n;
}

static int dir_exists(const char *p) {
    Handle d;
    if (R_FAILED(FSUSER_OpenDirectory(&d, g_sd, fsMakePath(PATH_ASCII, p)))) return 0;
    FSDIR_Close(d);
    return 1;
}

/* RUN_BASE/next.txt: the next free number, kept so a deleted folder's number is never used again */
static int read_next(void) {
    char p[64], t[24];
    snprintf(p, sizeof p, "%s/next.txt", RUN_BASE);
    int n = hwlog_read_sd(p, t, sizeof t);
    return n > 0 ? atoi(t) : 0;
}

/* A run folder of its own, confirmed new (g_dir, g_run_no; 0 if none could be made): the next number
 * after the highest folder and after next.txt; a folder that exists already (a scan that missed it) is
 * never reused: its log.txt would be truncated before the PC collected it. Then next.txt, shots/
 * and latest.txt. *nx_ignored, *top: for the caller's message. Also a save
 * state's child folder (resume_check). */
static int new_run_dir(int *nx_ignored, int *top_out) {
    char p[96];
    mkdir_sd("/3ds"); /* a child folder may be made on an SD card the session did not start on */
    mkdir_sd("/3ds/sarecomp");
    mkdir_sd(RUN_BASE);
    int top = scan_runs(RUN_BASE), nx = read_next(), n = (top > 0 ? top : 0) + 1, made = 0;
    *nx_ignored = 0;
    *top_out = top;
    /* A damaged next.txt far above the folders would start numbers the PC collector does not take
     * (it reads 4-digit folders): more than 1000 above the highest one is ignored and logged. */
    if (nx > n && nx < 100000) {
        if (top < 0 || nx - (n - 1) <= 1000) n = nx;
        else *nx_ignored = nx;
    }
    for (int tries = 0; tries < 2000 && !made; tries++, n++) {
        snprintf(g_dir, sizeof g_dir, "%s/%04d", RUN_BASE, n);
        Result rc = FSUSER_CreateDirectory(g_sd, fsMakePath(PATH_ASCII, g_dir), 0);
        if (R_SUCCEEDED(rc)) { made = 1; break; }
        if (!dir_exists(g_dir)) break; /* not "already exists": the card cannot be written */
    }
    if (!made) { /* no folder: no logging (main.c says so) */
        g_dir[0] = 0;
        g_run_no = 0;
        return 0;
    }
    g_run_no = n;
    {
        HwFile nf;
        char t[16];
        int tn = snprintf(t, sizeof t, "%d\n", n + 1);
        snprintf(p, sizeof p, "%s/next.txt", RUN_BASE);
        if (hw_open(&nf, p, 1)) { hw_write(&nf, t, (u32)tn, 1); hw_close(&nf); }
    }
    snprintf(p, sizeof p, "%s/shots", g_dir);
    mkdir_sd(p);
    {   /* latest.txt names the newest run folder (for PC scripts) */
        HwFile l;
        char t[16];
        int tn = snprintf(t, sizeof t, "%04d\n", n);
        snprintf(p, sizeof p, "%s/latest.txt", LATEST_DIR);
        if (hw_open(&l, p, 1)) { hw_write(&l, t, (u32)tn, 1); hw_close(&l); }
    }
    return 1;
}

/* log.txt and frames.csv of the run folder g_dir, truncated */
static int open_run_files(void) {
    char p[96];
    snprintf(p, sizeof p, "%s/log.txt", g_dir);
    int ok = hw_open(&g_flog, p, 1);
    g_flog.crc_on = 1;
    snprintf(p, sizeof p, "%s/frames.csv", g_dir);
    hw_open(&g_fcsv, p, 1);
    g_fcsv.crc_on = 1;
    return ok;
}
#endif

static void set_report_paths(void) {
    if (!g_dir[0]) { /* no folder to write to: no reports either (never the SD card's root) */
        g_crash_path[0] = g_hang_path[0] = 0;
        return;
    }
    snprintf(g_crash_path, sizeof g_crash_path, "%s/crash.txt", g_dir);
    snprintf(g_hang_path, sizeof g_hang_path, "%s/hang.txt", g_dir);
}

int hwlog_room(u32 n) { return g_lock_ready && g_loglen + n <= g_logcap; } /* a racy read: callers ask for a margin */

int hwlog_open(void) {
    if (!g_lock_ready) { LightLock_Init(&g_lock); LightLock_Init(&g_io_lock); g_lock_ready = 1; }
    svcGetThreadId(&g_main_tid, CUR_THREAD_HANDLE);
    if (!g_hw_t0) g_hw_t0 = svcGetSystemTick();
    crc_init();
    if (R_FAILED(FSUSER_OpenArchive(&g_sd, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, "")))) return 0;
    g_sd_open = 1;
#if !RUNDIRS
    if (!g_cfg.log) { /* config log=0: no file at all (no g_dir, no report paths); lines are dropped */
        g_log_off = 1;
        return 1;
    }
#endif
    mkdir_sd("/3ds");
    mkdir_sd("/3ds/sarecomp");
#if RUNDIRS
    /* hardware test: logs/NNNN, one per run (nothing here ever deletes one) */
    int nx_ignored, top;
    if (!new_run_dir(&nx_ignored, &top)) return 0;
    g_root_no = g_run_no;
    if (nx_ignored)
        hwlog_printf("sys: %s/next.txt says %d, more than 1000 above the highest run folder %d: ignored, run %04d\n",
                     RUN_BASE, nx_ignored, top, g_run_no);
    int ok = open_run_files();
#else
    /* Keep the previous session's log (it may hold a crash) as log_prev.txt. */
    snprintf(g_dir, sizeof g_dir, LOG_DIR);
    FSUSER_DeleteFile(g_sd, fsMakePath(PATH_ASCII, LOG_DIR "/log_prev.txt"));
    FSUSER_RenameFile(g_sd, fsMakePath(PATH_ASCII, LOG_DIR "/log.txt"), g_sd,
                      fsMakePath(PATH_ASCII, LOG_DIR "/log_prev.txt"));
    /* The VMU image a session started from goes with its log (vmu_sd.c
     * writes a new log_vmu.bin only for a card with saved data). */
    FSUSER_DeleteFile(g_sd, fsMakePath(PATH_ASCII, LOG_DIR "/log_prev_vmu.bin"));
    FSUSER_RenameFile(g_sd, fsMakePath(PATH_ASCII, LOG_DIR "/log_vmu.bin"), g_sd,
                      fsMakePath(PATH_ASCII, LOG_DIR "/log_prev_vmu.bin"));
    int ok = hw_open(&g_flog, LOG_DIR "/log.txt", 1);
    g_flog.crc_on = 1;
#endif
    set_report_paths();
    g_log_live = ok ? 1 : 0;
    return ok;
}

/* ---- save states (see the top of the file) ------------------------------------------------- */

/* The record: one line, written straight to the file (never through the buffer, so the log after it
 * is exactly what this timeline goes on writing). */
#define RESUME_LINE_MAX 400

/* The SD archive still answers (a state loaded by an emulator that does not keep it is opened again). */
static void sd_revive(void) {
    Handle d;
    if (R_SUCCEEDED(FSUSER_OpenDirectory(&d, g_sd, fsMakePath(PATH_ASCII, "/")))) {
        FSDIR_Close(d);
        return;
    }
    FS_Archive a;
    if (R_SUCCEEDED(FSUSER_OpenArchive(&a, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, "")))) g_sd = a;
}

/* True when f's file on the SD card ends exactly where this timeline wrote last (f->off): the common answer of
 * resume_check, in one 2-byte read of the last byte written through the handle already open. A read returns
 * what the file holds (2 bytes: it is longer, 1: it ends at f->off, 0: shorter), where FSFILE_GetSize on an
 * open handle does not (Azahar keeps a size per handle; see hw_real_size). The way that measured the size
 * through a handle of its own opened and closed a file for every write to the session folder, which took
 * 20-85 ms of Azahar's emulated time each (the open about 25, the close about 17), once a second: nearly the
 * whole of every flush; this read takes under a millisecond. False for anything else, a handle that does not
 * answer or cannot be read included: resume_check then measures the long way. */
static int hw_at_end(HwFile *f) {
    u8 b[2];
    u32 got = 0xFFFFFFFFu;
    if (!f->h) return 0;
    if (R_FAILED(FSFILE_Read(f->h, &got, f->off ? f->off - 1 : 0, b, 2))) return 0;
    return got == (f->off ? 1u : 0u);
}

/* The real size of f's file on the SD card, -1 if it cannot be opened (a missing file or folder: a state
 * from another SD card). Measured through a handle of its own, opened for it: Azahar answers
 * FSFILE_GetSize on an open handle from a size it keeps per handle (set when the handle is opened,
 * refreshed only by that handle's own writes), and a save state brings that size back with the handle.
 * After a load, f->h therefore reports the end of the timeline the state was saved in until its first
 * write, which would land in the parent (seen in Azahar 2126.1.1: the first flush after every load wrote
 * over the parent's log.txt and frames.csv, and the child folder came one flush late). A write handle
 * that no longer answers is opened again by its path (without FS_OPEN_CREATE: a missing file stays
 * missing); *reopened says so. Only used once hw_at_end has not confirmed the end (a state was loaded, or
 * the handle does not answer): it also gives the record its sizes. */
static s64 hw_real_size(HwFile *f, int *reopened) {
    u64 sz = 0;
    if (f->h && R_FAILED(FSFILE_GetSize(f->h, &sz))) { /* only whether the write handle still answers */
        FSFILE_Close(f->h);
        f->h = 0;
    }
    if (!f->path[0]) return f->h ? (s64)sz : -1;
    if (!f->h) {
        if (reopened) *reopened = 1;
        sd_revive();
        Handle h = 0;
        if (R_FAILED(FSUSER_OpenFile(&h, g_sd, fsMakePath(PATH_ASCII, f->path), OPEN_RW, 0))) return -1;
        f->h = h;
    }
    Handle r = 0;
    if (R_FAILED(FSUSER_OpenFile(&r, g_sd, fsMakePath(PATH_ASCII, f->path), FS_OPEN_READ, 0)))
        return R_SUCCEEDED(FSFILE_GetSize(f->h, &sz)) ? (s64)sz : -1; /* no second handle: the write handle's size */
    Result rc = FSFILE_GetSize(r, &sz);
    FSFILE_Close(r);
    return R_SUCCEEDED(rc) ? (s64)sz : -1;
}

/* resume_check: 0 the same timeline (or no log), 1 the session moved on (a child folder, or behind the
 * other timeline's lines in a single log.txt), -1 no folder for it could be made (logging stops: the
 * parent is never written again; the Menu's badge says LOG ERROR). Under g_io_lock: called by
 * whoever writes to the session folder next (the writer thread before a batch, the main thread before
 * hwlog_put_file, the aux file and the flush without the thread). */
static int resume_check(void) {
    static int busy;
    if (g_log_live <= 0 || busy || !g_sd_open) return g_log_live < 0 ? -1 : 0;
    /* Save states exist in emulators only. On a console nothing else writes the folder, and the extra reads
     * and handles would only cost time. (g_is_emu: hwsys.c, known before the log opens.) */
    if (!g_is_emu) return 0;
    if (hw_at_end(&g_flog)) return 0; /* the same timeline, as nearly always */
    busy = 1;
    int reopened = 0;
    s64 lsz = hw_real_size(&g_flog, &reopened);
    if (lsz >= 0 && (u64)lsz == g_flog.off) {   /* the same timeline */
        if (reopened) {                          /* the other handles answer no more either */
            if (g_fcsv.path[0]) hw_real_size(&g_fcsv, NULL);
            if (g_faux.path[0]) hw_real_size(&g_faux, NULL);
        }
        busy = 0;
        return 0;
    }
    /* Another timeline wrote here: a save state was loaded (longer), or the state comes from another SD
     * card (shorter, missing). */
    s64 csz = g_fcsv.path[0] ? hw_real_size(&g_fcsv, NULL) : -1;
    s64 asz = g_faux.path[0] ? hw_real_size(&g_faux, NULL) : -1;
    const char *why = lsz < 0 ? "missing" : (u64)lsz > g_flog.off ? "rewound" : "shorter";
    HwFile pl = g_flog, pc = g_fcsv, pa = g_faux; /* this timeline's view of the parent's files */
    int parent = g_run_no;
    g_resume_seq++;
    g_resume_frame = g_hw_frame;
    char rec[RESUME_LINE_MAX];
    int rn;
#if RUNDIRS
    hw_close(&g_flog);
    hw_close(&g_fcsv);
    hw_close(&g_faux);
    int nx_ignored = 0, top = 0;
    if (!new_run_dir(&nx_ignored, &top) || !open_run_files()) {
        /* no child folder: logging stops rather than write into the parent (LOG ERROR) */
        hw_close(&g_flog);
        hw_close(&g_fcsv);
        g_dir[0] = 0;
        __atomic_fetch_add(&g_write_fail, 1u, __ATOMIC_RELAXED);
        g_log_live = -1;
        busy = 0;
        return -1;
    }
    if (pa.path[0] && g_aux_name[0]) {
        char p[96];
        snprintf(p, sizeof p, "%s/%s", g_dir, g_aux_name);
        if (hw_open(&g_faux, p, 1)) g_faux.crc_on = 1;
    }
    rn = snprintf(rec, sizeof rec,
                  "resume: v1 session %04d parent %04d seq %lu root %04d why %s frame %lu log_off %llu log_crc %08lX"
                  " log_size %lld csv_off %llu csv_crc %08lX csv_size %lld aux_off %llu aux_crc %08lX aux_size %lld"
                  " next_ignored %d build %s flags \"%s\"\n",
                  g_run_no, parent, (unsigned long)g_resume_seq, g_root_no, why, (unsigned long)g_resume_frame,
                  (unsigned long long)pl.off, (unsigned long)pl.crc, (long long)lsz, (unsigned long long)pc.off,
                  (unsigned long)pc.crc, (long long)csz, (unsigned long long)pa.off, (unsigned long)pa.crc,
                  (long long)asz, nx_ignored, g_build_id, g_build_flags);
    if (rn >= (int)sizeof rec) { rn = (int)sizeof rec - 1; rec[rn - 1] = '\n'; }
    hw_write(&g_flog, rec, (u32)rn, 1);
    if (g_fcsv.h) { /* frames.csv: a comment line, then the rows this timeline goes on writing */
        int n = snprintf(rec, sizeof rec, "# sarecomp frames resume v1 session %04d parent %04d csv_off %llu csv_crc %08lX\n",
                         g_run_no, parent, (unsigned long long)pc.off, (unsigned long)pc.crc);
        hw_write(&g_fcsv, rec, (u32)n, 1);
    }
    if (g_faux.h) {
        int n = snprintf(rec, sizeof rec, "# sarecomp %s resume v1 session %04d parent %04d aux_off %llu aux_crc %08lX\n",
                         g_aux_name, g_run_no, parent, (unsigned long long)pa.off, (unsigned long)pa.crc);
        hw_write(&g_faux, rec, (u32)n, 1);
    }
    set_report_paths();
#else
    /* One log.txt (play and benchmark builds): go on after the other timeline's lines, behind a record
     * (log_off: this timeline's position before it), so nothing of either timeline is overwritten. */
    if (lsz < 0) { /* gone: start it again */
        hw_close(&g_flog);
        char p[64];
        snprintf(p, sizeof p, "%s", pl.path);
        if (!hw_open(&g_flog, p, 0)) {
            __atomic_fetch_add(&g_write_fail, 1u, __ATOMIC_RELAXED);
            g_log_live = -1;
            busy = 0;
            return -1;
        }
        g_flog.crc_on = 1;
        g_flog.crc = pl.crc;
    } else g_flog.off = (u64)lsz;
    if (g_faux.h && asz >= 0) g_faux.off = (u64)asz;
    rn = snprintf(rec, sizeof rec,
                  "resume: v1 in-file seq %lu why %s frame %lu log_off %llu log_crc %08lX log_size %lld aux_off %llu"
                  " aux_size %lld build %s flags \"%s\"\n",
                  (unsigned long)g_resume_seq, why, (unsigned long)g_resume_frame, (unsigned long long)pl.off,
                  (unsigned long)pl.crc, (long long)lsz, (unsigned long long)pa.off, (long long)asz, g_build_id,
                  g_build_flags);
    if (rn >= (int)sizeof rec) { rn = (int)sizeof rec - 1; rec[rn - 1] = '\n'; }
    hw_write(&g_flog, rec, (u32)rn, 1);
    if (g_faux.h && asz >= 0) {
        int n = snprintf(rec, sizeof rec, "# sarecomp %s resume v1 in-file aux_off %llu aux_crc %08lX\n", g_aux_name,
                         (unsigned long long)pa.off, (unsigned long)pa.crc);
        hw_write(&g_faux, rec, (u32)n, 1);
    }
    (void)pc; (void)csz; (void)parent;
#endif
    busy = 0;
    return 1;
}

u32 hwlog_resume_info(u32 *frame) {
    if (frame) *frame = g_resume_frame;
    return g_resume_seq;
}

/* Appends one piece of text; lines that do not fit are counted and dropped. */
static void log_append(const char *s, u32 n) {
    if (!g_lock_ready || g_log_off) return;
    LightLock_Lock(&g_lock);
    if (g_loglen + n <= g_logcap) { memcpy(g_logbuf + g_loglen, s, n); g_loglen += n; }
    else g_log_drops++;
    LightLock_Unlock(&g_lock);
}

enum { FL_TICK, FL_ALL, FL_FULL }; /* hwlog_flush, hwlog_flush_all, a nearly full buffer (half) */
static void flush_impl(int mode);

static void maybe_flush_inline(void) {
    /* Buffer nearly full inside a frame (a burst of disc-read lines): flush
     * now on the main thread rather than drop lines (with the writer thread:
     * wait until it takes the half, if it is still writing the other one). */
    if (g_loglen > g_logcap - g_logcap / 8 && on_main_thread()) flush_impl(FL_FULL);
}

void hwlog_write(const char *s, u32 n) {
    log_append(s, n);
    maybe_flush_inline();
}

void hwlog_printf(const char *fmt, ...) {
    if (g_log_off) return; /* config log=0: not even formatted */
    int main = on_main_thread();
    u64 t0 = main ? svcGetSystemTick() : 0;
    u32 wh0 = HW_WH_GET(); /* the where marker (core where.h): this thread's logging counts as "log" */
    if (main) HW_WH(WH_LOG);
    char line[HWLOG_LINE_MAX + 1];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (n > 0) {
        if (n >= (int)sizeof line) { /* cut, but still a line: the next one must not be glued on (an input: line) */
            n = sizeof line - 1;
            line[n - 1] = '\n';
            __atomic_fetch_add(&g_log_trunc, 1u, __ATOMIC_RELAXED);
        }
        log_append(line, (u32)n);
    }
    if (main) {
        /* Exactly timed (not scaled by the 1-in-8 line sampling) and left
         * out of the frame timing by main.c (Δg_log_ticks). */
        u64 dt = svcGetSystemTick() - t0;
        g_log_ticks += dt;
        g_prof_exact += dt;
        maybe_flush_inline();
        HW_WH(wh0);
    }
}

u32 hwlog_write_failures(void) { return __atomic_load_n(&g_write_fail, __ATOMIC_RELAXED); }

void hwlog_csv(const char *s, u32 n) {
    if (!RUNDIRS || !g_lock_ready || g_csv_stopped) return;
    /* the writer thread's half nearly full: wait until it takes it (it is still writing the other one) rather
     * than drop rows (one per field, from the main thread) */
    if (g_async && g_csvlen + n > g_csvcap - g_csvcap / 8 && on_main_thread()) flush_impl(FL_FULL);
    LightLock_Lock(&g_lock);
    if (g_csvlen + n <= g_csvcap) { memcpy(g_csvbuf + g_csvlen, s, n); g_csvlen += n; }
    else g_csv_drops++; /* timing rows only: not counted as lost log lines (g_log_drops) */
    LightLock_Unlock(&g_lock);
}

/* The session files' lock (see the top of the file). The main thread's waits for it (the writer is writing) are
 * counted: iowait on the flush: lines. Never held while logging (hwlog_printf may flush) or waiting for the writer. */
static void io_lock(void) {
    if (LightLock_TryLock(&g_io_lock) == 0) return;
    u64 t0 = svcGetSystemTick();
    LightLock_Lock(&g_io_lock);
    if (on_main_thread()) {
        g_iowaits++;
        __atomic_fetch_add(&g_iowait_ticks, svcGetSystemTick() - t0, __ATOMIC_RELAXED);
    }
}
static void io_unlock(void) { LightLock_Unlock(&g_io_lock); }

/* Aux file: one more per-frame file next to log.txt (the benchmark build's
 * bench_frames.csv, main.c), truncated here. The caller owns the buffer, so
 * builds without one carry no .bss for it. Main thread only, no lock for the
 * buffer: only the main thread appends and writes it. Written only when half
 * full (or by hwlog_flush_all), so it costs one SD write every several
 * seconds. */
int hwlog_aux_open(const char *name, char *buf, u32 cap) {
    char p[96];
    int ok = 0;
    if (!g_dir[0]) return 0; /* no session folder (config log=0, or none could be made) */
    io_lock();
    snprintf(p, sizeof p, "%s/%s", g_dir, name);
    if (buf && cap >= 256 && hw_open(&g_faux, p, 1)) {
        g_faux.crc_on = 1;
        snprintf(g_aux_name, sizeof g_aux_name, "%s", name);
        g_auxbuf = buf;
        g_auxcap = cap;
        g_auxlen = 0;
        ok = 1;
    }
    io_unlock();
    return ok;
}

void hwlog_aux(const char *s, u32 n) {
    if (!g_auxbuf) return;
    if (g_auxlen + n <= g_auxcap) { memcpy(g_auxbuf + g_auxlen, s, n); g_auxlen += n; }
    else g_aux_drops++;
}

int hwlog_wants_flush(void) {
    return g_loglen > g_logcap / 4 * 3 || g_csvlen > g_csvcap / 4 * 3 || g_auxlen > g_auxcap / 4 * 3;
}

void hwlog_flush(void) { flush_impl(FL_TICK); }
void hwlog_flush_all(void) { flush_impl(FL_ALL); }

/* The flush: lines, for the batch just written (the writer, right after it) or for the flush before (the main
 * thread at the start of its flush): frame; n batches so far; that batch's bytes and time (ms; the longest:
 * maxms); thr 1 with the writer thread; the parts of that time (sync: aica_sync, the main thread only; chk: the
 * save-state check; wlog: log.txt; wcsv: frames.csv); the main thread's waits for the writer (qwait: count and
 * total ms, a nearly full half or a flush_all) and for the session files' lock (iowait: put_file and the aux file
 * while the writer writes); pieces cut and lines dropped so far, last ("trunc N drop N[ error]"). */
static void status_lines(void) {
    char line[360];
    u32 wf = __atomic_load_n(&g_write_fail, __ATOMIC_RELAXED);
    int n = snprintf(line, sizeof line,
                     "flush: frame %lu n %lu bytes %lu ms %.2f maxms %.2f thr %d sync %.2f chk %.2f wlog %.2f wcsv %.2f"
                     " qwait %lu qwaitms %.2f iowait %lu iowaitms %.2f trunc %lu drop %lu%s%s\n",
                     (unsigned long)g_hw_frame, (unsigned long)g_batches, (unsigned long)g_fl_bytes, g_fl_ticks / TICKS_PER_MS,
                     g_flush_max / TICKS_PER_MS, g_async ? 1 : 0, g_st_sync / TICKS_PER_MS, g_st_chk / TICKS_PER_MS,
                     g_st_wlog / TICKS_PER_MS, g_st_wcsv / TICKS_PER_MS, (unsigned long)g_qwaits,
                     __atomic_load_n(&g_qwait_ticks, __ATOMIC_RELAXED) / TICKS_PER_MS, (unsigned long)g_iowaits,
                     __atomic_load_n(&g_iowait_ticks, __ATOMIC_RELAXED) / TICKS_PER_MS,
                     (unsigned long)__atomic_load_n(&g_log_trunc, __ATOMIC_RELAXED), (unsigned long)g_log_drops,
                     wf ? " error" : "", g_csv_drops ? " csvdrop" : "");
    if (n > 0) log_append(line, (u32)n);
    if (wf != g_write_fail_logged) { /* the SD card refused writes (full?): said once per change */
        n = snprintf(line, sizeof line, "flush: frame %lu error: %lu failed or short SD writes, %llu bytes lost%s\n",
                     (unsigned long)g_hw_frame, (unsigned long)wf, (unsigned long long)g_write_lost,
                     g_csv_stopped ? ", frames.csv stopped" : "");
        if (n > 0) log_append(line, (u32)n);
        g_write_fail_logged = wf;
    }
}

/* A write of log.txt, and whether the card took any of it (g_refused) */
static u32 log_write(const char *p, u32 n) {
    const u32 w = hw_write(&g_flog, p, n, 1);
    if (n && g_flog.h) {
        g_refused_t = svcGetSystemTick();
        __atomic_store_n(&g_refused, w == 0, __ATOMIC_RELEASE);
    }
    return w;
}
/* 1 for a second after the card took nothing: the next try would come too early */
static int refused_now(void) { return g_refused && svcGetSystemTick() - g_refused_t < SYSCLOCK_ARM11; }

static int g_status_due; /* flush_sync: the flush before it wrote, its flush: line is due */

/* Without the writer thread: the main thread writes the buffers itself, as before the thread. */
static void flush_sync(void) {
    u64 t0 = svcGetSystemTick();
    aica_sync(); /* the sound worker is idle during the write: it gains no free time */
    u64 t1 = svcGetSystemTick();
    if (g_status_due) status_lines(); /* of the flush before (none before the first, none for the writer's batches) */
    io_lock();
    /* a save state loaded since the last write: the session goes on in a child folder first (its record
     * is written there now, then this buffer behind it) */
    resume_check();
    u64 t2 = svcGetSystemTick();
    LightLock_Lock(&g_lock);
    u32 nl = g_loglen, nc = g_csvlen;
    u32 wl = log_write(g_logbuf, nl);
    /* What did not reach the card stays in the buffer for the next flush, whole lines in order:
     * a hole in log.txt would drop an input: or poke: line from the replay. */
    if (wl < nl) memmove(g_logbuf, g_logbuf + wl, nl - wl);
    g_loglen = nl - wl;
    u64 t3 = svcGetSystemTick();
    if (nc && g_fcsv.h && !g_csv_stopped) {
        u32 wc = hw_write(&g_fcsv, g_csvbuf, nc, 1);
        if (wc < nc) { /* frames.csv goes first: the per-field timing is the bulk, log.txt is the replay */
            g_write_lost += nc - wc;
            g_csv_stopped = 1;
        }
    } else if (nc && g_fcsv.h) g_write_lost += nc;
    g_csvlen = 0;
    LightLock_Unlock(&g_lock);
    io_unlock();
    u64 t4 = svcGetSystemTick();
    g_st_sync = t1 - t0;
    g_st_chk = t2 - t1;
    g_st_wlog = t3 - t2;
    g_st_wcsv = t4 - t3;
    g_fl_bytes = nl + nc;
    g_status_due = 1;
}

/* ---- the log writer thread (see the top of the file) ---------------------------------------- */

/* One step of the writer. First the text of its batch the card refused last time (in order, before anything newer);
 * else, for a request not taken yet, the producers' half: the halves swap under g_lock, and the batch is written,
 * log.txt then frames.csv (once: a short frames.csv write stops frames.csv, as without the thread). Then the
 * batch's flush: line goes into the producers' half (it reaches the card with the next batch). Returns 1 when
 * it did something, 0 when there was nothing to do or the card took nothing (less than a second ago: it isn't asked,
 * but for the last time at the quit). */
static int writer_step(void) {
    int left = g_b.ldone < g_b.nl;
    if (!left && __atomic_load_n(&g_req_seq, __ATOMIC_ACQUIRE) == g_take_seq) return 0;
    if (refused_now() && !g_wr_quit) return 0;
    io_lock();
    u64 t0 = svcGetSystemTick();
    /* a save state loaded since the last write: the session goes on in a child folder first (its record is
     * written there now, then the batch behind it) */
    resume_check();
    u64 t1 = svcGetSystemTick();
    int took = 0;
    if (!left) {
        LightLock_Lock(&g_lock);
        g_b.idx = g_act;
        g_b.nl = g_loglen;
        g_b.nc = g_csvlen;
        g_b.ldone = 0;
        g_b.cdone = 0;
        g_b.frame = g_hw_frame;
        g_act ^= 1u;
        g_logbuf = g_logmem + g_act * LOG_HALF;
        g_csvbuf = g_csvmem + g_act * CSV_HALF;
        g_loglen = 0;
        g_csvlen = 0;
        __atomic_store_n(&g_take_seq, g_req_seq, __ATOMIC_RELEASE); /* every request so far: its lines are in the batch */
        LightLock_Unlock(&g_lock);
        took = 1;
    }
    const char *lb = g_logmem + g_b.idx * LOG_HALF, *cb = g_csvmem + g_b.idx * CSV_HALF;
    int progress = took;
    if (g_b.ldone < g_b.nl) {
        if (g_log_live > 0 && g_flog.h) {
            u32 w = log_write(lb + g_b.ldone, g_b.nl - g_b.ldone);
            g_b.ldone += w;
            if (w) progress = 1;
        } else { /* logging stopped (no child folder could be made): nothing more goes to the card */
            g_write_lost += g_b.nl - g_b.ldone;
            g_b.ldone = g_b.nl;
            progress = 1;
        }
    }
    u64 t2 = svcGetSystemTick();
    if (!g_b.cdone) {
        g_b.cdone = 1;
        if (g_b.nc && g_fcsv.h && !g_csv_stopped) {
            u32 wc = hw_write(&g_fcsv, cb, g_b.nc, 1);
            if (wc < g_b.nc) { /* frames.csv goes first: the per-field timing is the bulk, log.txt is the replay */
                g_write_lost += g_b.nc - wc;
                g_csv_stopped = 1;
            }
        } else if (g_b.nc && g_fcsv.h) g_write_lost += g_b.nc;
    }
    u64 t3 = svcGetSystemTick();
    io_unlock();
    if (g_b.ldone >= g_b.nl) {
        g_wr_stuck = 0;
        __atomic_store_n(&g_done_seq, g_take_seq, __ATOMIC_RELEASE);
    }
    if (took) {
        g_batches++;
        g_fl_bytes = g_b.nl + g_b.nc;
        g_fl_ticks = t3 - t0;
        if (g_fl_ticks > g_flush_max) g_flush_max = g_fl_ticks;
        g_st_sync = 0;
        g_st_chk = t1 - t0;
        g_st_wlog = t2 - t1;
        g_st_wcsv = t3 - t2;
        status_lines();
    }
    return progress;
}

/* One buffer becomes two halves (the main thread, before the writer runs): what is in it stays at the start of half
 * 0, the producers' half. More than a half (never after the boot's last flush) is written first. */
static void to_halves(void) {
    if (g_loglen > LOG_HALF - LOG_HALF / 8 || g_csvlen > CSV_HALF - CSV_HALF / 8) flush_impl(FL_TICK);
    if (g_status_due) { /* the last flush's line goes with the writer's first batch */
        status_lines();
        g_status_due = 0;
    }
    LightLock_Lock(&g_lock);
    if (g_loglen <= LOG_HALF && g_csvlen <= CSV_HALF) {
        g_act = 0;
        g_logbuf = g_logmem;
        g_csvbuf = g_csvmem;
        g_logcap = LOG_HALF;
        g_csvcap = CSV_HALF;
        g_async = 1;
    }
    LightLock_Unlock(&g_lock);
}

/* After the writer stopped: the text of its batch the card refused, then one buffer again (the producers' half moved
 * to the start), written by the main thread from here on. */
static void to_whole(void) {
    io_lock();
    if (g_b.ldone < g_b.nl && g_flog.h) g_b.ldone += hw_write(&g_flog, g_logmem + g_b.idx * LOG_HALF + g_b.ldone, g_b.nl - g_b.ldone, 1);
    if (g_b.ldone < g_b.nl) {
        g_write_lost += g_b.nl - g_b.ldone;
        g_b.ldone = g_b.nl;
    }
    io_unlock();
    LightLock_Lock(&g_lock);
    if (g_logbuf != g_logmem) memmove(g_logmem, g_logbuf, g_loglen);
    if (g_csvbuf != g_csvmem) memmove(g_csvmem, g_csvbuf, g_csvlen);
    g_act = 0;
    g_logbuf = g_logmem;
    g_csvbuf = g_csvmem;
    g_logcap = LOG_CAP;
    g_csvcap = CSV_CAP;
    LightLock_Unlock(&g_lock);
}

#ifdef HWLOG_SIM
/* Hooks for a host-side SD-card simulator kept outside this repository (one thread, -DHWLOG_SIM): it runs the writer's
 * steps itself, some fields after each flush. */
int hwlog_sim_step(void) { return g_async ? writer_step() : 0; }
void hwlog_sim_async(int on) {
    if (on && !g_async && g_log_live > 0) to_halves();
}
#endif

/* One try per core: a thread that never starts keeps its own go 0 and returns whenever it runs (go -1). */
typedef struct { volatile s32 core, go; } WrTry;
static WrTry g_wr_try[2];

static void writer_fn(void *arg) {
    WrTry *t = (WrTry *)arg;
    hw_crash_install(4); /* exception handlers are per thread */
    t->core = svcGetProcessorID();
    while (t->go == 0) svcSleepThread(1000000);
    if (t->go < 0) return;
    while (!g_wr_quit) {
        g_core1_beat[C1_LOG]++;
        if (!writer_step()) LightEvent_WaitTimeout(&g_wr_ev, 1000000000LL); /* a lost signal costs a second at most */
    }
    while (writer_step()) {} /* what was requested before the quit */
}

#define LOG_CORE1_PCT 25 /* the app's CPU-time share of core 1 if nothing set one: the writer mostly waits for the card */

void hwlog_async_start(void) {
    const char *why = "config: main thread";
    s32 prio = 0x30;
    int core = -1, req = -1;
    u32 pct = 0;
    if (g_async || g_wr_th || g_log_live <= 0 || !on_main_thread()) return;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    prio += 1; /* below the main thread (and the disc and sound workers): the emulation always goes first */
    if (prio < 0x18) prio = 0x18;
    if (prio > 0x3F) prio = 0x3F;
    s32 main_core = svcGetProcessorID();
    if (g_cfg.log_thread && g_cfg.log_core == 0) {
        why = "config log_core=0: main thread";
    } else if (g_cfg.log_thread) {
        /* config log_core: core 1 first (the default; New 3DS: next to
         * the disc worker, which mostly waits too; Old 3DS: next to the sound worker, below it), then core 2 (New 3DS:
         * next to the render job); log_core=2: core 2
         * first, which needs no CPU-time share of core 1, then core 1. The writer's priority is below the render job's
         * and the sound worker's on core 2. */
        int tries[2], nt = 0;
        if (g_cfg.log_core == 2 && g_is_new3ds) {
            tries[nt++] = 2;
            tries[nt++] = 1;
        } else {
            tries[nt++] = 1;
            if (g_is_new3ds) tries[nt++] = 2;
        }
        why = "no thread on another core: main thread";
        for (int k = 0; k < nt && !g_async; k++) {
            int c = tries[k];
            WrTry *t = &g_wr_try[k];
            req = c;
            if (c == 1) { /* threads on core 1 need an app CPU-time share (the disc or sound worker set one already) */
                APT_GetAppCpuTimeLimit(&pct);
                if (pct < 5 && R_FAILED(APT_SetAppCpuTimeLimit(LOG_CORE1_PCT))) continue;
                APT_GetAppCpuTimeLimit(&pct);
            }
            t->core = -1;
            t->go = 0;
            LightEvent_Init(&g_wr_ev, RESET_ONESHOT);
            g_wr_quit = 0;
            /* on core 2 the render job's worker (one below the main thread, like the movie worker) and the sound worker
             * are there: the writer, which only waits for the card, goes one lower so it never queues ahead of a job */
            Thread th = threadCreate(writer_fn, t, 32 * 1024, c == 2 && prio < 0x3F ? prio + 1 : prio, c, false);
            if (!th) {
                why = "threadCreate failed: main thread";
                continue;
            }
            u64 t0 = svcGetSystemTick();
            while (t->core < 0 && svcGetSystemTick() - t0 < SYSCLOCK_ARM11 / 2) svcSleepThread(1000000);
            /* Azahar leaves svcGetProcessorID's result unset (whereprof.c): the core means something on a console only */
            if (t->core < 0 || (!g_is_emu && t->core == main_core)) {
                why = t->core < 0 ? "writer never ran: main thread" : "writer on the main thread's core: main thread";
                t->go = -1;
                if (t->core >= 0 && R_SUCCEEDED(threadJoin(th, 1000000000ULL))) threadFree(th);
                continue;
            }
            to_halves();
            if (!g_async) { /* cannot happen after the boot's flush; the main thread goes on writing */
                t->go = -1;
                if (R_SUCCEEDED(threadJoin(th, 1000000000ULL))) threadFree(th);
                why = "buffer too full: main thread";
                break;
            }
            g_wr_th = th;
            core = t->core;
            t->go = 1;
            why = "writer thread";
        }
    }
    hwlog_printf("sys: log writer core %d (requested %d, main %ld) prio 0x%lX cpulimit %lu decision %s\n", core, req,
                 (long)main_core, (unsigned long)prio, (unsigned long)pct, why);
}

/* The core the log writer thread runs on (-1: none, the main thread writes): for the thread-cores line (main.c). */
int hwlog_writer_core(void) {
    return g_async && g_wr_th ? (g_wr_try[0].go == 1 ? g_wr_try[0].core : g_wr_try[1].core) : -1;
}

/* Stops the writer after everything requested is on the card; the main thread writes from then on. */
static void async_stop(void) {
    if (!g_async) return;
    g_wr_quit = 1;
    LightEvent_Signal(&g_wr_ev);
    if (!g_wr_th || R_SUCCEEDED(threadJoin(g_wr_th, 3000000000ULL))) {
        if (g_wr_th) threadFree(g_wr_th);
        g_wr_th = NULL;
        g_async = 0;
        to_whole();
    } /* else it is stuck in the card: it keeps the files */
}

/* Waits until *seq has reached s (the writer took / finished that request); 1 if it had to wait. Gives up after
 * max_ticks, or at once while the writer counts as stuck (a wait for it ran out before and it has not finished a
 * batch since), or while the card takes nothing and the session is no recording (nobody replays its lines: the game goes
 * on): the half then fills up and drops lines (counted). */
static int wait_seq(volatile u32 *seq, u32 s, u64 max_ticks) {
    if ((s32)(__atomic_load_n(seq, __ATOMIC_ACQUIRE) - s) >= 0) return 0;
    u64 w0 = svcGetSystemTick();
    while ((s32)(__atomic_load_n(seq, __ATOMIC_ACQUIRE) - s) < 0) {
        const int refused = !g_cfg.record && __atomic_load_n(&g_refused, __ATOMIC_ACQUIRE);
        if (g_wr_stuck || refused || svcGetSystemTick() - w0 > max_ticks) {
            g_wr_stuck = 1;
            break;
        }
        LightEvent_Signal(&g_wr_ev);
        svcSleepThread(500000);
    }
    return 1;
}

/* A flush with the writer thread: a request (a new one unless the last one is still waiting to be taken: that one
 * takes everything logged so far as well), then for FL_FULL a wait until the writer has taken the half, for FL_ALL
 * until everything is on the card. */
static void flush_async(int mode) {
    LightLock_Lock(&g_lock);
    int fresh = g_take_seq == g_req_seq;
    if (fresh) g_req_seq++;
    u32 s = g_req_seq;
    LightLock_Unlock(&g_lock);
    if (fresh) g_flushes++;
    LightEvent_Signal(&g_wr_ev);
    if (mode == FL_TICK) return;
    u64 w0 = svcGetSystemTick();
    /* FL_FULL waits as long as FL_ALL: a New 3DS takes over 0.5 s for one batch in about 5% of the hardware-test
     * build's flushes and up to 1.3 s; giving up sooner drops the main thread's
     * lines (input:, poke:) that a slow card would still have taken, where the main thread's own write never did */
    if (wait_seq(mode == FL_ALL ? &g_done_seq : &g_take_seq, s, WR_WAIT_TICKS)) {
        g_qwaits++;
        __atomic_fetch_add(&g_qwait_ticks, svcGetSystemTick() - w0, __ATOMIC_RELAXED);
    }
}

static void flush_impl(int mode) {
    static int busy;
    if (busy || !on_main_thread()) return;
    if (g_async ? g_log_live <= 0 : !g_flog.h) return;
    if (!g_async && mode != FL_ALL && refused_now()) return; /* the writer keeps to it itself */
    busy = 1;
    u32 ph = g_hw_phase, wh0 = HW_WH_GET(); /* wh0: the where marker (core where.h), put back below */
    g_hw_phase = PH_FLUSH;
    HW_WH(WH_LOG);
    u64 t0 = svcGetSystemTick();
    if (g_async) flush_async(mode);
    else flush_sync();
    u32 na = 0;
    if (g_auxbuf && g_auxlen && (mode == FL_ALL || g_auxlen >= g_auxcap / 2)) {
        u64 a0 = svcGetSystemTick();
        io_lock();
        if (g_async) resume_check(); /* the writer checks before its batches: the aux file must not wait for one */
        na = g_auxlen;
        hw_write(&g_faux, g_auxbuf, na, 1);
        io_unlock();
        g_auxlen = 0;
        g_aux_writes++;
        g_aux_bytes += na;
        g_aux_ticks += svcGetSystemTick() - a0;
    }
    u64 dt = svcGetSystemTick() - t0;
    if (!g_async) { /* the flush was the write */
        g_batches++;
        g_flushes++;
        g_fl_bytes += na;
        g_fl_ticks = dt;
        if (dt > g_flush_max) g_flush_max = dt;
    }
    if (g_in_emu) { g_log_ticks += dt; g_prof_exact += dt; } /* inline flush inside a frame */
    else if (!g_hw_paused) g_hw_excl += dt; /* paused (HOME, sleep: apt_cb's flush): in g_apt_excl already */
    g_hw_phase = ph;
    HW_WH(wh0);
    busy = 0;
}

/* boot.txt: everything logged during boot (header, probes, sound setup),
 * appended at each boot commit and committed at once, so it exists even if
 * the run dies before the main loop. Before hwlog_async_start (the buffer is
 * then still one, the main thread's). */
void hwlog_boot_commit(int last) {
#if RUNDIRS
    static HwFile b;
    static int opened, run;
    io_lock();
    resume_check();
    if (opened > 0 && run != g_run_no) { /* the session moved to a child folder: no boot.txt there */
        hw_close(&b);
        opened = -1;
    }
    if (!opened) {
        run = g_run_no;
        char p[96];
        snprintf(p, sizeof p, "%s/boot.txt", g_dir);
        opened = hw_open(&b, p, 1) ? 1 : -1;
    }
    if (opened > 0 && !g_async) {
        LightLock_Lock(&g_lock);
        hw_write(&b, g_logbuf, g_loglen, 1);
        LightLock_Unlock(&g_lock);
        if (last) { hw_close(&b); opened = -1; }
    }
    io_unlock();
#else
    (void)last;
#endif
    hwlog_flush();
}

void hwlog_close(void) {
    hwlog_flush_all(); /* with the writer thread: until everything is on the card */
    if (g_async) {
        async_stop();
        if (g_async) return; /* the writer is stuck in the card and keeps the files: the system closes them at the exit */
        if (g_loglen || g_csvlen) hwlog_flush_all(); /* what was logged while it stopped */
    }
    io_lock();
    hw_close(&g_flog);
    hw_close(&g_fcsv);
    hw_close(&g_faux);
    g_auxbuf = NULL;
    g_log_live = 0;
    io_unlock();
}

int hwlog_put_file(const char *rel, const void *a, u32 na, const void *b, u32 nb) {
    HwFile f;
    char p[112];
    int ok = 0;
    io_lock();
    /* into the folder of this timeline (a save state loaded since the last write: its child folder) */
    if (resume_check() >= 0 && g_dir[0]) {
        snprintf(p, sizeof p, "%s/%s", g_dir, rel);
        if (hw_open(&f, p, 1)) {
            hw_write(&f, a, na, nb == 0);
            if (nb) hw_write(&f, b, nb, 1);
            ok = f.off == (u64)na + nb;
            hw_close(&f);
        }
    }
    io_unlock();
    return ok;
}

int hwlog_read_sd(const char *abs, char *buf, u32 cap) {
    if (!g_sd_open || !cap) return -1;
    Handle h;
    if (R_FAILED(FSUSER_OpenFile(&h, g_sd, fsMakePath(PATH_ASCII, abs), FS_OPEN_READ, 0))) return -1;
    u64 sz = 0;
    u32 got = 0;
    FSFILE_GetSize(h, &sz);
    u32 n = sz < cap - 1 ? (u32)sz : cap - 1;
    if (R_FAILED(FSFILE_Read(h, &got, 0, buf, n))) got = 0;
    FSFILE_Close(h);
    buf[got] = 0;
    return (int)got;
}

/* Boot probe: SD write throughput and the cost of a small committed write
 * (what every log flush does). */
void hwlog_probe_sd_write(u8 *blk, u32 n) {
    HwFile t;
    char p[96];
    snprintf(p, sizeof p, "%s/probe.bin", g_dir);
    if (!hw_open(&t, p, 1)) { hwlog_printf("probe: sd write: cannot create %s\n", p); return; }
    u64 a = svcGetSystemTick();
    for (int i = 0; i < 16; i++) hw_write(&t, blk, n, 0); /* 1 MB in 64 KB writes */
    Result rf = FSFILE_Flush(t.h);
    u64 b = svcGetSystemTick();
    for (int i = 0; i < 16; i++) hw_write(&t, blk, 4096, 1);
    u64 c = svcGetSystemTick();
    hw_close(&t);
    FSUSER_DeleteFile(g_sd, fsMakePath(PATH_ASCII, p));
    hwlog_printf("probe: sd write_1M %.1f ms (%.2f MB/s, flush rc %08lX) write4K_flush %.2f ms\n", (b - a) / TICKS_PER_MS,
                 (16.0 * n / 1048576.0) / ((b - a) / (double)SYSCLOCK_ARM11), (unsigned long)rf,
                 (c - b) / TICKS_PER_MS / 16);
}

/* ---- crash handler ----------------------------------------------------------- */

#define EXC_STACK 0x4000
static u8 s_exc_stack[5][EXC_STACK] __attribute__((aligned(8))); /* per hw_crash_install slot */
static char s_cbuf[8192];
static volatile u32 s_in_crash;

typedef struct Out { char *p, *end; } Out;
static void o_str(Out *o, const char *s) { while (*s && o->p < o->end) *o->p++ = *s++; }
static void o_hex(Out *o, u32 v) {
    static const char hx[] = "0123456789ABCDEF";
    for (int i = 28; i >= 0 && o->p < o->end; i -= 4) *o->p++ = hx[(v >> i) & 15];
}
static void o_dec(Out *o, u64 v) {
    char t[24];
    int n = 0;
    do t[n++] = (char)('0' + v % 10); while ((v /= 10) && n < 24);
    while (n && o->p < o->end) *o->p++ = t[--n];
}
static void o_kv(Out *o, const char *k, u32 v) { o_str(o, k); o_hex(o, v); }

extern void aica_debug_queue(u32 *w, u32 *r, u32 *parked);

/* The text and CSV of the writer's batch that are not on the card yet (the crash handler and the hang report put
 * them before the producers' half; none without the writer, or when it has written its batch). Racy reads: a report
 * from a thread that died or hangs. */
static void pending_tail(const char **lp, u32 *ln, const char **cp, u32 *cn) {
    *lp = *cp = NULL;
    *ln = *cn = 0;
    u32 idx = g_b.idx, nl = g_b.nl, nc = g_b.nc, ld = g_b.ldone;
    if (!g_async || idx > 1) return;
    if (nl <= LOG_HALF && ld < nl) { *lp = g_logmem + idx * LOG_HALF + ld; *ln = nl - ld; }
    if (nc <= CSV_HALF && !g_b.cdone) { *cp = g_csvmem + idx * CSV_HALF; *cn = nc; }
}

static void raw_write_file(const char *path, int append, const char *a, u32 na, const char *b, u32 nb) {
    Handle fh = 0;
    Result rc;
    if (!path[0]) return; /* no report path: config log=0, or no session folder */
    if (g_sd_open)
        rc = FSUSER_OpenFile(&fh, g_sd, fsMakePath(PATH_ASCII, path), FS_OPEN_WRITE | FS_OPEN_CREATE, 0);
    else
        rc = FSUSER_OpenFileDirectly(&fh, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""), fsMakePath(PATH_ASCII, path),
                                     FS_OPEN_WRITE | FS_OPEN_CREATE, 0);
    if (R_FAILED(rc)) return;
    u64 off = 0;
    if (append) FSFILE_GetSize(fh, &off);
    else FSFILE_SetSize(fh, 0);
    u32 w = 0;
    if (na && R_SUCCEEDED(FSFILE_Write(fh, &w, off, a, na, 0))) off += w;
    if (nb && R_SUCCEEDED(FSFILE_Write(fh, &w, off, b, nb, 0))) off += w;
    FSFILE_Flush(fh);
    FSFILE_Close(fh);
}

/* A whole file in the run folder (or DATA_DIR), written at once (the GPU wait's command list dump). */
int hwlog_write_run_file(const char *name, const void *data, u32 size) {
    char p[96];
    if (!g_dir[0]) return 0;
    snprintf(p, sizeof p, "%s/%s", g_dir, name);
    raw_write_file(p, 0, (const char *)data, size, NULL, 0);
    return 1;
}

/* The file still ends where this timeline wrote last (raw FS only; the size through a handle opened for it, as
 * in hw_real_size: an open handle reports the size it had when a save state was saved). */
static int crash_file_ours(HwFile *f) {
    u64 sz = 0;
    Handle r = 0;
    if (!f->h) return 0;
    if (f->path[0] && g_sd_open && R_SUCCEEDED(FSUSER_OpenFile(&r, g_sd, fsMakePath(PATH_ASCII, f->path), FS_OPEN_READ, 0))) {
        Result rc = FSFILE_GetSize(r, &sz);
        FSFILE_Close(r);
        return R_SUCCEEDED(rc) && sz == f->off;
    }
    return R_SUCCEEDED(FSFILE_GetSize(f->h, &sz)) && sz == f->off;
}

static void __attribute__((noreturn)) hw_on_exception(ERRF_ExceptionInfo *e, CpuRegisters *r) {
    if (__atomic_exchange_n(&s_in_crash, 1u, __ATOMIC_SEQ_CST)) { /* a second fault: park this thread */
        for (;;) svcSleepThread(1000000000LL);
    }
    u32 tid = 0;
    svcGetThreadId(&tid, CUR_THREAD_HANDLE);
    Out o = {s_cbuf, s_cbuf + sizeof s_cbuf - 1};
    o_str(&o, "crash: build ");
    o_str(&o, g_build_id);
    o_str(&o, " flags ");
    o_str(&o, g_build_flags);
    o_kv(&o, "\ncrash: type ", (u32)e->type);
    o_kv(&o, " fsr ", e->fsr);
    o_kv(&o, " far ", e->far);
    o_kv(&o, " fpexc ", e->fpexc);
    o_kv(&o, " fpinst ", e->fpinst);
    o_kv(&o, " fpinst2 ", e->fpinst2);
    o_str(&o, "\ncrash: thread ");
    o_str(&o, tid == g_main_tid ? "main" : "other");
    o_str(&o, " tid ");
    o_dec(&o, tid);
    o_str(&o, " core ");
    o_dec(&o, (u32)svcGetProcessorID());
    o_str(&o, " frame ");
    o_dec(&o, g_hw_frame);
    o_str(&o, " phase ");
    o_dec(&o, g_hw_phase);
    o_str(&o, " t_ms ");
    o_dec(&o, (svcGetSystemTick() - g_hw_t0) / (SYSCLOCK_ARM11 / 1000));
    o_str(&o, "\ncrash:");
    for (int i = 0; i < 13; i++) {
        char k[8] = " r";
        if (i < 10) { k[2] = (char)('0' + i); k[3] = ' '; k[4] = 0; }
        else { k[2] = '1'; k[3] = (char)('0' + i - 10); k[4] = ' '; k[5] = 0; }
        o_kv(&o, k, r->r[i]);
    }
    o_kv(&o, "\ncrash: sp ", r->sp);
    o_kv(&o, " lr ", r->lr);
    o_kv(&o, " pc ", r->pc);
    o_kv(&o, " cpsr ", r->cpsr);
    o_kv(&o, "\ncrash: guest pc ", g_cpu.pc);
    o_kv(&o, " cur_pc ", g_cpu.cur_pc);
    o_kv(&o, " pr ", g_cpu.pr);
    o_kv(&o, " sr ", g_cpu.sr);
    o_kv(&o, " r15 ", g_cpu.r[15]);
    o_str(&o, " cycles ");
    o_dec(&o, g_cpu.cycles);
    {
        u32 qw = 0, qr = 0, pk = 0;
        aica_debug_queue(&qw, &qr, &pk);
        o_str(&o, "\ncrash: aica q_w ");
        o_dec(&o, qw);
        o_str(&o, " q_r ");
        o_dec(&o, qr);
        o_str(&o, " parked ");
        o_dec(&o, pk);
        o_str(&o, "\ncrash: emu where ");
        o_str(&o, hw_emu_where_name(g_emu_where));
        o_str(&o, " wakes ");
        o_dec(&o, g_emu_wakes);
    }
    if (g_crash_warp_set) { /* the play app's Menu: the warp in flight (playwarp.c), menu open */
        static const char *const k[6] = {"\ncrash: warp req ", " state ", " target ", ",", " result ", " char "};
        for (int i = 0; i < 6; i++) {
            o_str(&o, k[i]);
            o_dec(&o, g_crash_warp[i]);
        }
        o_str(&o, " menu ");
        o_dec(&o, g_hw_menu);
    }
    if (g_crash_skip[0]) { /* the scene skip's last skip (main.c): boundary, kind << 16 | event */
        o_str(&o, "\ncrash: last skip frame ");
        o_dec(&o, g_crash_skip[0]);
        o_str(&o, " kind-event ");
        o_dec(&o, g_crash_skip[1]);
    }
    o_str(&o, "\n");
    /* Raw stack words (the PC tool keeps those inside .text). */
    MemInfo mi;
    PageInfo pi;
    u32 sp = r->sp & ~31u;
    if (R_SUCCEEDED(svcQueryMemory(&mi, &pi, sp)) && (mi.perm & MEMPERM_READ)) {
        u32 end = sp + 4096, lim = mi.base_addr + mi.size;
        if (end > lim) end = lim;
        for (u32 a = sp; a + 32 <= end && o.p + 100 < o.end; a += 32) {
            const u32 *w = (const u32 *)a;
            o_kv(&o, "stack ", a);
            o_str(&o, ":");
            for (int i = 0; i < 8; i++) o_kv(&o, " ", w[i]);
            o_str(&o, "\n");
        }
    } else o_str(&o, "stack: not readable\n");
    o_str(&o, "crash: unflushed log follows\n");
    /* The unflushed lines: what the writer thread has not put on the card yet (its batch), then the producers'
     * buffer. At most 16 KB of each in the report. */
    const char *pl, *pc;
    u32 pln, pcn;
    pending_tail(&pl, &pln, &pc, &pcn);
    const char *pl16 = pl;
    u32 pln16 = pln;
    if (pln16 > 16384) { pl16 += pln16 - 16384; pln16 = 16384; }
    u32 tail = g_loglen, lcap = g_logcap;
    if (tail > lcap) tail = 0;
    const char *tp = g_logbuf;
    if (tail > 16384) { tp += tail - 16384; tail = 16384; }
    /* The unflushed lines also go to log.txt and frames.csv, if no other timeline wrote there since. With the
     * writer thread the files are its while it writes: the handler waits a moment for its lock (a crash inside the
     * writer leaves it held: then the report alone keeps the lines). After a save state loaded less than a flush
     * ago (no child folder yet; none is made here) the folder is the other timeline's: the report goes to
     * crash_resume.txt (appended), log.txt stays as it is. */
    int locked = 1;
    if (g_async) {
        locked = 0;
        for (int i = 0; i < 300 && !locked; i++) {
            if (LightLock_TryLock(&g_io_lock) == 0) locked = 1;
            else svcSleepThread(1000000);
        }
    }
    int ours = locked && (!g_flog.h || crash_file_ours(&g_flog));
    if (ours || !locked) {
        raw_write_file(g_crash_path, 0, s_cbuf, (u32)(o.p - s_cbuf), pl16, pln16);
        if (tail) raw_write_file(g_crash_path, 1, tp, tail, NULL, 0);
    } else if (g_dir[0]) {
        char cp[96];
        Out po = {cp, cp + sizeof cp - 1};
        o_str(&po, g_dir);
        o_str(&po, "/crash_resume.txt");
        *po.p = 0;
        raw_write_file(cp, 1, s_cbuf, (u32)(o.p - s_cbuf), pl16, pln16);
        if (tail) raw_write_file(cp, 1, tp, tail, NULL, 0);
    }
    if (locked && g_flog.h && ours) {
        if (pln) hw_write(&g_flog, pl, pln, 1);
        if (g_loglen <= lcap) hw_write(&g_flog, g_logbuf, g_loglen, 1);
    }
    if (locked && crash_file_ours(&g_fcsv)) {
        if (pcn) hw_write(&g_fcsv, pc, pcn, 1);
        if (g_csvlen <= g_csvcap) hw_write(&g_fcsv, g_csvbuf, g_csvlen, 1);
    }
    if (locked && g_auxbuf && g_auxlen <= g_auxcap && crash_file_ours(&g_faux)) hw_write(&g_faux, g_auxbuf, g_auxlen, 1);
    if (g_cfg.crash_action == 0) ERRF_ExceptionHandler(e, r); /* ErrDisp screen with the faulting registers */
    if (g_cfg.crash_action == 2) svcExitProcess();
    /* Default: Luma shows its screen and offers sdmc:/luma/dumps/arm11/crash_dump_NNNNNNNN.dmp. */
    svcBreak(USERBREAK_PANIC);
    for (;;) svcSleepThread(1000000000LL);
}

void hw_crash_install(int slot) {
    if (slot < 0 || slot > 4) return;
    threadOnException(hw_on_exception, s_exc_stack[slot] + EXC_STACK, WRITE_DATA_TO_HANDLER_STACK);
}

/* ---- watchdog ------------------------------------------------------------------ */

static Thread g_wd_th;
static volatile u32 g_wd_quit;
static LightEvent g_wd_ev;

const char *hw_emu_where_name(u32 w) {
    static const char *const n[] = {
        "guest",      /* EW_GUEST */
        "ta_render",  /* EW_RENDER: STARTRENDER, the TA's draw order */
        "aica_sync",  /* EW_AICA_SYNC */
        "aica_qfull", /* EW_AICA_QFULL */
        "gd_wait",    /* EW_GD_WAIT */
        "gd_read",    /* EW_GD_READ */
        "c3d_render", /* EW_C3D_RENDER */
        "c3d_flip",   /* EW_C3D_FLIP */
        "gpu_wait",   /* EW_C3D_GPU_WAIT */
        "c3d_draw",   /* EW_C3D_DRAW */
        "c3d_build",  /* EW_C3D_BUILD */
        "c3d_tex",    /* EW_C3D_TEX */
        "c3d_bottom", /* EW_C3D_BOTTOM */
        "c3d_present", /* EW_C3D_PRESENT */
#if HWTEST
        "c3d_job_join", /* EW_C3D_JOIN */
        "c3d_fbegin", /* EW_C3D_FBEGIN */
        "c3d_fend"    /* EW_C3D_FEND */
    };
    _Static_assert(sizeof n / sizeof n[0] == EW_N_ALL, "a name per EW_* value");
#else
        "c3d_job_join" /* EW_C3D_JOIN */
    };
    _Static_assert(sizeof n / sizeof n[0] == EW_C3D_JOIN + 1, "a name per EW_* value");
#endif
#if HWTEST
    if (w == EW_TA_STRIP) return "ta_strip"; /* the hardware test's strip mark (core dc_hw.h) */
#endif
    return w < sizeof n / sizeof n[0] ? n[w] : "unknown";
}

static const char *aica_worker_state_name(u32 s) {
    static const char *const n[4] = {"none", "run", "parked", "exited"};
    return s < 4 ? n[s] : "unknown";
}

static const char *gd_worker_state_name(u32 s) {
    static const char *const n[5] = {"none", "look", "parked", "reading", "exited"};
    return s < 5 ? n[s] : "unknown";
}

/* GPU registers for a hang report (pvr_c3d_gpu_regs: which engine never finished). Only after the report
 * itself is on the card: an IPC to GSP while the GPU is stuck could block this thread too. */
static void hang_gpu_regs(void) {
    static char b[740] = "hang: ";
    pvr_c3d_gpu_regs(b + 6, sizeof b - 6);
    raw_write_file(g_hang_path, 1, b, (u32)strlen(b), NULL, 0);
}

static void hang_report(u32 secs, int nth, int menu) {
    static char b[3072];
    u32 pcs[8], qw0 = 0, qr0 = 0, pk = 0, qw1 = 0, qr1 = 0, beat0[C1_N], beat1[C1_N];
    u32 where0 = g_emu_where, wakes0 = g_emu_wakes;
    /* stuck in the GPU wait: the GX queue's entries into the log tail below, the command list to the card
     * (done already if the wait itself got to its 1 s mark) */
    if (!menu && where0 == EW_C3D_GPU_WAIT) pvr_c3d_gpu_dump();
    GdWorkerDiag gd0;
    gd_async_diag(&gd0);
    aica_debug_queue(&qw0, &qr0, &pk);
    for (int i = 0; i < C1_N; i++) beat0[i] = g_core1_beat[i];
    for (int i = 0; i < 8; i++) { pcs[i] = g_cpu.pc; svcSleepThread(100000000LL); }
    for (int i = 0; i < C1_N; i++) beat1[i] = g_core1_beat[i];
    aica_debug_queue(&qw1, &qr1, &pk);
    u32 where1 = g_emu_where, wakes1 = g_emu_wakes;
    AicaWorkerDiag aw;
    aica_worker_diag(&aw);
    GdWorkerDiag gd;
    gd_async_diag(&gd);
    C3dGpuDiag gpu;
    pvr_c3d_gpu_diag(&gpu);
    Out o = {b, b + sizeof b - 1};
    o_str(&o, "hang: build ");
    o_str(&o, g_build_id);
    o_str(&o, " report ");
    o_dec(&o, (u32)nth);
    o_str(&o, " frame ");
    o_dec(&o, g_hw_frame);
    o_str(&o, " stalled_s ");
    o_dec(&o, secs);
    o_str(&o, " phase ");
    o_dec(&o, g_hw_phase);
    o_str(&o, " t_ms ");
    o_dec(&o, (svcGetSystemTick() - g_hw_t0) / (SYSCLOCK_ARM11 / 1000));
    if (menu) { /* no field runs in the menu: its loop stopped beating */
        o_str(&o, "\nhang: in the menu loop (warp menu), beat ");
        o_dec(&o, g_hw_beat);
    }
    o_str(&o, "\nhang: guest pc");
    for (int i = 0; i < 8; i++) o_kv(&o, " ", pcs[i]);
    o_str(&o, "\nhang: aica q_w ");
    o_dec(&o, qw0);
    o_str(&o, " q_r ");
    o_dec(&o, qr0);
    o_str(&o, " -> q_w ");
    o_dec(&o, qw1);
    o_str(&o, " q_r ");
    o_dec(&o, qr1);
    o_str(&o, " parked ");
    o_dec(&o, pk);
    /* what the emulation thread does (dc_hw.h g_emu_where; wakes moving: alive in that wait) */
    o_str(&o, "\nhang: emu where ");
    o_str(&o, hw_emu_where_name(where0));
    if (where1 != where0) {
        o_str(&o, " -> ");
        o_str(&o, hw_emu_where_name(where1));
    }
    o_str(&o, " wakes ");
    o_dec(&o, wakes0);
    o_str(&o, " -> ");
    o_dec(&o, wakes1);
    /* the GPU: citro3d's GX queue (done < submitted: GX commands whose completion never came) */
    o_str(&o, "\nhang: gpu queue ");
    o_str(&o, gpu.ok ? "ok" : "not_found");
    o_str(&o, " entries ");
    o_dec(&o, gpu.entries);
    o_str(&o, " submitted ");
    o_dec(&o, gpu.submitted);
    o_str(&o, " done ");
    o_dec(&o, gpu.done);
    o_str(&o, " pending_cmd ");
    o_dec(&o, gpu.pending_cmd); /* GX id: 0 RequestDma 1 ProcessCommandList 2 MemoryFill 3 DisplayTransfer
                                   4 TextureCopy 5 FlushCacheRegions, 255 none */
    o_str(&o, " right ");
    o_dec(&o, gpu.right);
    o_str(&o, " wait_ms ");
    o_dec(&o, gpu.wait_ms);
    o_str(&o, " long_waits ");
    o_dec(&o, gpu.waits_long);
    o_str(&o, " recoveries ");
    o_dec(&o, gpu.kicks);
    o_str(&o, " worked ");
    o_dec(&o, gpu.kicks_ok);
    /* the render job's worker (render_job 1): busy, where it is in its job, for how long */
    {
        RenderJobState rj;
        render_job_state(&rj);
        if (rj.on) {
            o_str(&o, "\nhang: render job worker busy ");
            o_dec(&o, (u32)rj.busy);
            o_str(&o, " step ");
            o_str(&o, render_job_step_name(rj.step));
            o_str(&o, " running_ms ");
            o_dec(&o, rj.running_ms);
            o_str(&o, " jobs ");
            o_dec(&o, rj.jobs);
        }
    }
    /* the sound worker (q_r moving: running; equal and parked: idle) */
    o_str(&o, "\nhang: sound worker ");
    o_str(&o, aica_worker_state_name(aw.state));
    o_str(&o, " threaded ");
    o_dec(&o, aw.threaded);
    o_str(&o, " quit ");
    o_dec(&o, aw.quit);
    o_str(&o, " naps ");
    o_dec(&o, aw.naps);
    o_str(&o, " kicks ");
    o_dec(&o, aw.kicks);
    /* the disc read-ahead worker */
    o_str(&o, "\nhang: disc worker ");
    o_str(&o, gd_worker_state_name(gd.state));
    o_str(&o, " on ");
    o_dec(&o, gd.on);
    o_str(&o, " reads ");
    o_dec(&o, gd0.reads);
    o_str(&o, " -> ");
    o_dec(&o, gd.reads);
    o_str(&o, " chunk ");
    o_dec(&o, gd.chunk);
    o_str(&o, " fad ");
    o_dec(&o, gd.fad);
    o_str(&o, " n ");
    o_dec(&o, gd.n);
    if (gd.state == GDW_READING && gd.read_t0) {
        o_str(&o, " reading_ms ");
        o_dec(&o, (svcGetSystemTick() - gd.read_t0) / (SYSCLOCK_ARM11 / 1000));
    }
    o_str(&o, " chunks ");
    o_str(&o, gd.chunks);
    o_str(&o, " sh4_waiting ");
    o_dec(&o, gd.waiting);
    o_str(&o, " parked ");
    o_dec(&o, gd.parked);
    /* the movie worker: asleep though its event is signalled: its wake-up was lost; decoding: it stands in that picture */
    {
        MovieWorkerDiag mw;
        hw_movie_diag(&mw);
        if (mw.on) {
            o_str(&o, "\nhang: film worker queued ");
            o_dec(&o, mw.queued);
            o_str(&o, " done ");
            o_dec(&o, mw.done);
            o_str(&o, " begun ");
            o_dec(&o, mw.begun);
            o_str(&o, mw.signalled ? " event signalled state " : " event clear state ");
            o_str(&o, !mw.awake ? "asleep" : mw.begun != mw.done ? "decoding" : "looking");
            o_str(&o, " since_ms ");
            o_dec(&o, mw.since_ms);
            o_str(&o, " helped ");
            o_dec(&o, mw.helped);
        }
    }
    /* the loops of the threads on core 1, 0.8 s apart: if the sampler's and the disc reader's stand still, core 1 gives the
     * app no time (the log writer looks once a second only: standing still says nothing) */
    {
        static const char *const n[C1_N] = {"sampler ", ", disc reader ", ", log writer "};
        o_str(&o, "\nhang: core 1 alive: ");
        for (int i = 0; i < C1_N; i++) {
            o_str(&o, n[i]);
            o_dec(&o, beat0[i]);
            o_str(&o, " -> ");
            o_dec(&o, beat1[i]);
        }
    }
    if (g_crash_warp_set) {
        o_str(&o, "\nhang: warp req ");
        o_dec(&o, g_crash_warp[0]);
        o_str(&o, " state ");
        o_dec(&o, g_crash_warp[1]);
        o_str(&o, " target ");
        o_dec(&o, g_crash_warp[2]);
        o_str(&o, ",");
        o_dec(&o, g_crash_warp[3]);
    }
    o_str(&o, "\nhang: unflushed log follows\n");
    const char *pl, *pc;
    u32 pln, pcn;
    pending_tail(&pl, &pln, &pc, &pcn); /* the writer's batch not on the card yet, then the producers' buffer */
    (void)pc;
    (void)pcn;
    u32 n = g_loglen;
    if (n > g_logcap) n = 0;
    raw_write_file(g_hang_path, 1, b, (u32)(o.p - b), pl, pln);
    if (n) raw_write_file(g_hang_path, 1, g_logbuf, n, NULL, 0);
    if (!menu) hang_gpu_regs(); /* last: may block (see there) */
}

static void watchdog_fn(void *arg) {
    (void)arg;
    hw_crash_install(2);
    u32 last = g_hw_frame, stall = 0, reported = 0, nth = 0, beat = g_hw_beat;
    while (!g_wd_quit) {
        LightEvent_WaitTimeout(&g_wd_ev, 1000000000LL);
        if (g_wd_quit) break;
        u32 f = g_hw_frame, ph = g_hw_phase, b = g_hw_beat;
        if (ph == PH_MENU || g_hw_menu) {
            /* the Menu: no field runs, but its loop beats once per vblank (g_hw_beat); a beat that
             * stops is a hang in the menu (drawing, present, vblank). HOME/sleep (g_hw_paused) waits for
             * the player. */
            if (b != beat || g_hw_paused) {
                if (reported) hwlog_printf("hang: frame %lu (menu) resolved after %lu s\n", (unsigned long)f, (unsigned long)stall);
                beat = b;
                last = f;
                stall = reported = 0;
                continue;
            }
            if (++stall >= (u32)g_cfg.hang_s && !reported) {
                reported = 1;
                hang_report(stall, ++nth, 1);
            }
            continue;
        }
        beat = b;
        if (f != last || ph == PH_DONE || ph == PH_EXIT || ph == PH_BOOT || g_hw_paused) {
            if (reported) hwlog_printf("hang: frame %lu resolved after %lu s\n", (unsigned long)f, (unsigned long)stall);
            last = f;
            stall = reported = 0;
            continue;
        }
        if (++stall >= (u32)g_cfg.hang_s && !reported) {
            reported = 1;
            hang_report(stall, ++nth, 0);
        }
    }
}

void hw_watchdog_start(void) {
    if (g_wd_th || g_cfg.hang_s <= 0) return;
    s32 prio = 0x30;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    prio -= 1; /* preempts the main thread for a moment once per second */
    if (prio < 0x18) prio = 0x18;
    if (prio > 0x3F) prio = 0x3F;
    LightEvent_Init(&g_wd_ev, RESET_ONESHOT);
    g_wd_quit = 0;
    g_wd_th = threadCreate(watchdog_fn, NULL, 16 * 1024, prio, 0, false);
    hwlog_printf("sys: watchdog %s prio 0x%lX hang_s %d\n", g_wd_th ? "started" : "FAILED", (unsigned long)prio,
                 g_cfg.hang_s);
}

void hw_watchdog_stop(void) {
    if (!g_wd_th) return;
    g_wd_quit = 1;
    LightEvent_Signal(&g_wd_ev);
    if (R_SUCCEEDED(threadJoin(g_wd_th, 2000000000ULL))) threadFree(g_wd_th);
    g_wd_th = NULL;
}

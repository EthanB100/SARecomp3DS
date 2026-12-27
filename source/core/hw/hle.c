/* High-level emulation of the Dreamcast boot ROM services the game calls
 * (system info, flash, font and GD-ROM syscalls), plus disc image access.
 *
 * The post-boot RAM snapshot routes every BIOS syscall vector to a stub at
 * 0x8C001100 + 0x20*n (each stub is `rts; nop`). Execution reaching a stub is
 * intercepted here and serviced natively. */
#include "core/hw/hle.h"
#include "core/census.h"
#include "core/hw/mem.h"
#include "core/hw/dc_hw.h"
#include "core/hw/flash_settings.h"

#include <stdio.h>
#include <stdlib.h>

u8 g_hle_page[4096 / 2];

#define STUB_SYSINFO  0x8C001100u
#define STUB_ROMFONT  0x8C001120u
#define STUB_FLASHROM 0x8C001140u
#define STUB_GDROM    0x8C001160u
#define STUB_GDROM2   0x8C001180u
#define STUB_SYSTEM   0x8C0011A0u

/* ---- disc image ----------------------------------------------------------- */

#define GD_HD_LBA 45000u /* the data track; ISO9660 LBAs are absolute (FAD - 150) */

typedef struct {
    u32 fad;          /* first frame address */
    u32 ctrl;         /* 4 = data, 0 = audio */
    u32 sector_size;
    u32 sectors;
    u32 bytes;        /* the track file's length */
    FILE *f;          /* the SH-4 thread's handle */
    FILE *wf;         /* the read-ahead worker's own handle (gd_async_open) */
    char path[800];
} GdTrack;

static GdTrack g_tracks[8];
static int g_ntracks;
static u32 g_sectors_read;

u32 gd_sectors_read(void) { return g_sectors_read; }

static const GdTrack *g_gd_ct; /* sector cache, see gd_read_sectors */

/* An unsigned decimal number at *p (spaces and tabs before it skipped). */
static int gdi_num(const char **p, u32 *v) {
    const char *s = *p;
    while (*s == ' ' || *s == '\t') s++;
    if (*s < '0' || *s > '9') return 0;
    u32 x = 0;
    for (; *s >= '0' && *s <= '9'; s++) {
        if (x > 429496728u) return 0; /* more than 32 bits */
        x = x * 10u + (u32)(*s - '0');
    }
    if (*s && *s != ' ' && *s != '\t') return 0;
    *v = x;
    *p = s;
    return 1;
}

/* One track line of a .gdi: "no lba ctrl ssize name offset", the name either
 * bare (up to the next space: TOSEC) or in double quotes (spaces allowed:
 * Redump, chdman). Returns 1 with the fields, 0 if the line is malformed. */
static int gdi_track_line(const char *s, u32 *no, u32 *lba, u32 *ctrl, u32 *ssize, char *name, size_t nmax) {
    u32 off;
    if (!gdi_num(&s, no) || !gdi_num(&s, lba) || !gdi_num(&s, ctrl) || !gdi_num(&s, ssize)) return 0;
    while (*s == ' ' || *s == '\t') s++;
    size_t n = 0;
    if (*s == '"') {
        for (s++; *s && *s != '"'; s++) {
            if (n + 1 >= nmax) return 0;
            name[n++] = *s;
        }
        if (*s != '"') return 0;
        s++;
    } else {
        for (; *s && *s != ' ' && *s != '\t'; s++) {
            if (n + 1 >= nmax) return 0;
            name[n++] = *s;
        }
    }
    name[n] = 0;
    if (!n || !gdi_num(&s, &off)) return 0;
    while (*s == ' ' || *s == '\t') s++;
    return *s == 0;
}

/* A track name is a plain file name next to the .gdi: no folder, no drive, no ".." (real TOSEC and Redump names
 * never have one), so a .gdi cannot open another file as a track. */
static int gdi_plain_name(const char *name) {
    for (const char *p = name; *p; p++)
        if (*p == '/' || *p == '\\' || *p == ':' || (p[0] == '.' && p[1] == '.')) return 0;
    return 1;
}

/* A line of the .gdi without its line end (CR LF or LF); 0 at the end of the
 * file. A line longer than the buffer is malformed (*overlong). */
static int gdi_getline(FILE *f, char *b, size_t n, int *overlong) {
    *overlong = 0;
    if (!fgets(b, (int)n, f)) return 0;
    size_t l = strlen(b);
    if (l && b[l - 1] != '\n' && !feof(f)) {
        *overlong = 1;
        int c;
        while ((c = fgetc(f)) != EOF && c != '\n') {}
    }
    while (l && (b[l - 1] == '\n' || b[l - 1] == '\r' || b[l - 1] == ' ' || b[l - 1] == '\t')) b[--l] = 0;
    return 1;
}

/* Why the last gd_open failed (hle.h): its first reason, without the .gdi's path. */
static char g_gd_err[160];
const char *gd_open_error(void) { return g_gd_err; }
#define GD_FAIL(...) do { if (!g_gd_err[0]) snprintf(g_gd_err, sizeof g_gd_err, __VA_ARGS__); } while (0)

/* A track file's name as the .gdi gives it, shortened to its last 60 characters for a message. */
static const char *gd_short(const char *name) {
    size_t n = strlen(name);
    return n > 60 ? name + n - 60 : name;
}

int gd_open(const char *gdi_path) {
    g_gd_ct = NULL;
    g_gd_err[0] = 0;
    FILE *f = fopen(gdi_path, "r");
    if (!f) { GD_FAIL("cannot open the .gdi file"); return 0; }
    char dir[512];
    strncpy(dir, gdi_path, sizeof(dir) - 1);
    dir[sizeof(dir) - 1] = 0;
    char *slash = strrchr(dir, '/');
    char *bslash = strrchr(dir, '\\');
    if (bslash && (!slash || bslash > slash)) slash = bslash;
    if (slash) slash[1] = 0; else dir[0] = 0;

    char line[1024];
    int overlong, ok = 1;
    u32 count = 0;
    const char *s = line;
    if (!gdi_getline(f, line, sizeof line, &overlong)) { GD_FAIL("the .gdi file is empty"); fclose(f); return 0; }
    if (!strncmp(s, "\xEF\xBB\xBF", 3)) s += 3; /* a UTF-8 byte order mark */
    if (overlong || !gdi_num(&s, &count) || *s) {
        dc_log("gdi: cannot parse the track count\n");
        GD_FAIL("cannot parse the .gdi's track count");
        fclose(f);
        return 0;
    }
    if (count > 8) dc_log("gdi: %u tracks, only the first 8 are used\n", (unsigned)count);
    g_ntracks = 0;
    for (u32 i = 0; i < count && g_ntracks < 8;) {
        u32 no, lba, ctrl, ssize;
        char name[256];
        if (!gdi_getline(f, line, sizeof line, &overlong)) {
            dc_log("gdi: cannot parse track line %u (the file ends)\n", (unsigned)(i + 1));
            GD_FAIL("the .gdi ends before track line %u", (unsigned)(i + 1));
            break;
        }
        if (!overlong && !line[0]) continue; /* a blank line */
        i++;
        if (overlong || !gdi_track_line(line, &no, &lba, &ctrl, &ssize, name, sizeof name)) {
            dc_log("gdi: cannot parse track line %u\n", (unsigned)i);
            GD_FAIL("cannot parse the .gdi's track line %u", (unsigned)i);
            break;
        }
        if (!gdi_plain_name(name)) {
            dc_log("gdi: track %u: %s is not a plain file name (no folder, drive or ..)\n", (unsigned)no, name);
            GD_FAIL("track %u: not a plain file name", (unsigned)no);
            ok = 0;
            break;
        }
        if (ssize != 2048 && ssize != 2352) {
            dc_log("gdi: track %u: unsupported sector size %u\n", (unsigned)no, (unsigned)ssize);
            GD_FAIL("track %u: unsupported sector size %u (2048 or 2352)", (unsigned)no, (unsigned)ssize);
            ok = 0;
            break;
        }
        char full[800];
        snprintf(full, sizeof(full), "%s%s", dir, name);
        GdTrack *t = &g_tracks[g_ntracks++];
        t->fad = lba + 150;
        t->ctrl = ctrl;
        t->sector_size = ssize;
        memcpy(t->path, full, sizeof t->path);
        t->wf = NULL;
        t->f = fopen(full, "rb");
        t->sectors = t->bytes = 0;
        if (t->f) {
            /* Unbuffered: gd_read_sectors reads whole sector runs, each one
             * file-system call (stdio's 1 KB buffer made it 2-3 per sector). */
            setvbuf(t->f, NULL, _IONBF, 0);
            long sz = fseek(t->f, 0, SEEK_END) == 0 ? ftell(t->f) : -1;
            if (sz < 0) {
                dc_log("gdi: cannot get the size of %s\n", full);
                GD_FAIL("cannot get the size of %.60s", gd_short(name));
                ok = 0;
                break;
            }
            t->sectors = (u32)(sz / (long)ssize);
            t->bytes = (u32)sz;
            fseek(t->f, 0, SEEK_SET);
        } else {
            dc_log("gdi: cannot open %s\n", full);
        }
        dc_log("gdi: track %d fad %u ctrl %u %u sectors\n", (int)no, t->fad, ctrl, t->sectors);
    }
    fclose(f);
    if (!ok) return 0;
    /* The high-density data track is required. */
    for (int i = 0; i < g_ntracks; i++)
        if (g_tracks[i].fad == 45150) {
            if (g_tracks[i].f) { g_gd_err[0] = 0; return 1; }
            const char *nm = strrchr(g_tracks[i].path, '/'), *bs = strrchr(g_tracks[i].path, '\\');
            if (bs && (!nm || bs > nm)) nm = bs;
            GD_FAIL("cannot open %.60s (the data track)", gd_short(nm ? nm + 1 : g_tracks[i].path));
            return 0;
        }
    GD_FAIL("no data track at lba 45000 in the .gdi");
    return 0;
}

static GdTrack *gd_track_for(u32 fad) {
    GdTrack *best = NULL;
    for (int i = 0; i < g_ntracks; i++)
        if (g_tracks[i].fad <= fad && (!best || g_tracks[i].fad > best->fad)) best = &g_tracks[i];
    return best;
}

/* Is the copy of the disc whole? (gameid.c; hle.h) */
u32 gd_track_sectors(u32 fad) {
    const GdTrack *t = gd_track_for(fad);
    return t && t->f ? t->sectors : 0;
}

int gd_holds(u32 fad, u32 bytes) {
    for (u32 left = bytes / 2048 + (bytes % 2048 != 0); left;) {
        const GdTrack *t = gd_track_for(fad);
        if (!t || !t->f) return 0;
        u32 n = left;
        for (int i = 0; i < g_ntracks; i++) /* up to where the next track starts */
            if (g_tracks[i].fad > fad && g_tracks[i].fad - fad < n) n = g_tracks[i].fad - fad;
        /* to the byte: a track file that ends inside its last sector may still hold all of the file's bytes */
        const u32 last = n == left && bytes % 2048 ? bytes % 2048 : 2048;
        if ((u64)(fad - t->fad + n - 1) * t->sector_size + (t->sector_size == 2352 ? 16 : 0) + last > t->bytes) return 0;
        left -= n;
        fad += n;
    }
    return 1;
}

int gd_unwritten(u32 fad, u32 sectors) {
    static const u8 sync[12] = {0, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 0};
    u8 raw[2352], head[2352];
    const GdTrack *t = gd_track_for(fad);
    if (!t || !sectors) return 0;
    if (t->sector_size == 2352) /* every sector starts with the same mark: the last one has none, the disc's header has it */
        return gd_probe_read(fad + sectors - 1, 1, raw) && gd_probe_read(GD_HD_LBA + 16 + 150, 1, head) &&
               memcmp(raw, sync, sizeof sync) && !memcmp(head, sync, sizeof sync);
    if (!gd_probe_read(fad, 1, raw)) return 0; /* a read that fails proves nothing */
    for (u32 i = 1; i < 2048; i++) if (raw[i] != raw[0]) return 0;
    return 1;
}

/* Sector reads: runs of up to 16 sectors of one track are read with a single
 * fread into a small cache, and the 2048-byte payloads are copied out
 * (16-byte header skipped for 2352-byte sectors). A request that continues
 * the previous one (streaming one sector at a time) reads ahead. The disc
 * is read-only, so the cache never goes stale; the data delivered is exactly
 * what a per-sector fseek + fread(2048) returned, including zeros for a
 * failed read. Timed exactly (it runs inside sh4_run).
 *
 * Read-ahead (gd_async_open, hle.h): a worker thread reads the runs that
 * follow the game's reads into chunks of up to 16 raw sectors with its own
 * file handles, and the copy loop below takes a sector from a chunk before it
 * reads anything itself. Nothing else changes: the same bytes (a chunk holds
 * what the same fseek + fread returns; a sector it did not get whole is read
 * here exactly as before, zeros and log line included) are delivered inside
 * the same syscall, so emulated time and state are those of synchronous
 * reads. A chunk the worker has not started is taken back and read here; one
 * it is reading is waited for (wall time only).
 *
 * Streams: a DMA read (or stream transfer) that starts in or near the window
 * of a stream continues it, else it replaces the least recently used of two
 * streams (SA streams files linearly, sometimes two at once: music while a
 * level loads). A stream's window runs from its read position to the end of
 * the current command plus 16 sectors for a new stream, or twice the command
 * (16..64 sectors) once it continued, capped at 80 sectors past the position
 * and at the end of the ISO9660 file the command starts in (read from the
 * disc's directories at gd_async_open), so nothing is read past the end of
 * a file. Chunks overlapping a window are kept; other chunks are reused,
 * least recently used first.
 *
 * Chunk ownership: FREE and READY chunks belong to the SH-4 thread (it sets
 * track/rel/n while FREE), QUEUED ones to whoever moves them on first (the
 * worker to BUSY, the SH-4 thread back to FREE, by compare-and-swap), BUSY
 * ones to the worker until it stores READY. Hand-offs in both directions are
 * Dekker pairs as in aica.c (flag, then re-check; the hooks keep a signal that
 * comes before the wait). */
#define GD_RUN 16
static u8 g_gd_raw[GD_RUN * 2352];
static u32 g_gd_crel, g_gd_cn;       /* cached run (track g_gd_ct): first sector, valid sectors */
static u32 g_gd_next_fad;
static const GdTrack *g_gd_last_t;
static long g_gd_last_end = -1;
static GdStats g_gd;
u32 g_gd_log_max = 400;
#ifndef GD_PLANT
#define GD_PLANT(k) 0       /* the host test's planted fault k (tests/gd_check.c) */
#endif

#define GD_NCH 8           /* read-ahead chunks of GD_RUN raw sectors: 8 x 37,632 bytes */
#define GD_STREAMS 2
#define GD_WIN 80          /* sectors a stream's window reaches past its read position at most */
#define GD_AHEAD_MAX 64    /* sectors ahead of the end of a command at most */
enum { GDC_FREE, GDC_QUEUED, GDC_BUSY, GDC_READY };
typedef struct {
    u32 state;             /* GDC_*, atomic */
    u32 order;             /* queue order (atomic): the worker reads the oldest QUEUED chunk first */
    u32 track, rel, n;     /* sectors [rel, rel + n) of g_tracks[track] */
    u32 ok;                /* sectors read whole (set by the worker before READY) */
    u32 stamp, used;       /* SH-4 thread: last use (LRU), hit at least once */
    u8 *buf;               /* n raw sectors */
} GdChunk;
typedef struct { int live; u32 track, next, end, ahead, cap, stamp; } GdStream;
typedef struct { u32 start, end; } GdExtent; /* a file's sectors, FADs [start, end) */
static GdExtent *g_ext;                      /* sorted by start (gd_async_open) */
static u32 g_ext_n, g_ext_cap;
static GdChunk g_ch[GD_NCH];
static u8 *g_ch_mem;
static GdStream g_st[GD_STREAMS];
static int g_async, g_async_ready;
static u32 g_ch_order, g_ch_stamp;
static u32 g_aw_quit, g_aw_parked, g_aw_waiting; /* worker quit / parked, SH-4 thread waiting for a chunk */
static u32 g_aw_reads;                           /* worker reads (read by the SH-4 thread for stats) */
static u64 g_aw_ticks;                           /* worker time in reads (g_prof_clock ticks) */
/* the worker for a hang report (gd_async_diag): GDW_*, the chunk it reads and since when (g_prof_clock) */
static volatile u32 g_aw_state, g_aw_chunk;
static volatile u64 g_aw_read_t0;
static void (*g_aw_park)(void), (*g_aw_kick)(void), (*g_aw_wait)(void), (*g_aw_done)(void);

void gd_stats(GdStats *s) {
    *s = g_gd;
    s->sectors = g_sectors_read;
    s->ahead = __atomic_load_n(&g_aw_reads, __ATOMIC_RELAXED);
    s->busy_ticks = __atomic_load_n(&g_aw_ticks, __ATOMIC_RELAXED);
}

static inline void gd_relax(void) {
#if defined(__arm__)
    __asm__ volatile("yield");
#elif defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#endif
}

static inline u32 ch_state(const GdChunk *c) { return __atomic_load_n(&c->state, __ATOMIC_ACQUIRE); }

/* End of a stream's window (exclusive), see above. */
static u32 st_win_end(const GdStream *s) {
    u32 e = s->end + s->ahead, cap = s->next + GD_WIN;
    if (e > cap) e = cap;
    return e < s->cap ? e : s->cap;
}

/* End FAD of the file holding sector fad, 0 if it is in none. */
static u32 ext_end(u32 fad) {
    u32 lo = 0, hi = g_ext_n;
    while (lo < hi) {
        u32 mid = (lo + hi) / 2;
        if (g_ext[mid].start <= fad) lo = mid + 1;
        else hi = mid;
    }
    return lo && fad < g_ext[lo - 1].end ? g_ext[lo - 1].end : 0;
}

/* Do [fad, fad + count) hold one whole file of the disc? */
static int ext_whole(u32 fad, u32 count) {
    u32 lo = 0, hi = g_ext_n;
    while (lo < hi) {
        u32 mid = (lo + hi) / 2;
        if (g_ext[mid].start < fad) lo = mid + 1;
        else hi = mid;
    }
    for (; lo < g_ext_n && g_ext[lo].start == fad; lo++) if (g_ext[lo].end == fad + count) return 1;
    return 0;
}

/* A chunk that is not FREE holding sector rel of track ti. */
static GdChunk *ch_find(u32 ti, u32 rel) {
    for (int i = 0; i < GD_NCH; i++) {
        GdChunk *c = &g_ch[i];
        if (ch_state(c) != GDC_FREE && c->track == ti && rel >= c->rel && rel < c->rel + c->n) return c;
    }
    return NULL;
}

/* The first sector after rel, below lim, where a chunk that is not FREE starts (else lim). */
static u32 ch_next_start(u32 ti, u32 rel, u32 lim) {
    for (int i = 0; i < GD_NCH; i++) {
        const GdChunk *c = &g_ch[i];
        if (ch_state(c) != GDC_FREE && c->track == ti && c->rel > rel && c->rel < lim) lim = c->rel;
    }
    return lim;
}

static int ch_protected(const GdChunk *c) {
    for (int k = 0; k < GD_STREAMS; k++) {
        const GdStream *s = &g_st[k];
        if (s->live && s->track == c->track && c->rel < st_win_end(s) && c->rel + c->n > s->next) return 1;
    }
    return 0;
}

/* Take a QUEUED chunk back before the worker starts it (FREE); 0 otherwise. */
static int ch_cancel(GdChunk *c) {
    u32 exp = GDC_QUEUED;
    if (!__atomic_compare_exchange_n(&c->state, &exp, GDC_FREE, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return 0;
    g_gd.cancels++;
    return 1;
}

/* Take a QUEUED or READY chunk back (FREE); 0 if the worker has started it. */
static int ch_drop(GdChunk *c) {
    u32 st = ch_state(c);
    if (st == GDC_QUEUED) return ch_cancel(c);
    if (st == GDC_READY) {
        if (!c->used) g_gd.unused++;
        __atomic_store_n(&c->state, GDC_FREE, __ATOMIC_RELAXED); /* the worker never touches a READY chunk */
        return 1;
    }
    return st == GDC_FREE;
}

/* A chunk to queue: a FREE one, else the least recently used one outside
 * every stream window that the worker is not reading. */
static GdChunk *ch_alloc(void) {
    GdChunk *best = NULL;
    for (int i = 0; i < GD_NCH; i++) {
        GdChunk *c = &g_ch[i];
        u32 st = ch_state(c);
        if (st == GDC_FREE) return c;
        if (st == GDC_BUSY || ch_protected(c)) continue;
        if (!best || (s32)(c->stamp - best->stamp) < 0) best = c;
    }
    return best && ch_drop(best) ? best : NULL;
}

/* Wake a parked worker after queuing (Dekker pair with gd_worker). */
static void aw_kick(void) {
    if (!g_aw_kick) return;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (__atomic_load_n(&g_aw_parked, __ATOMIC_SEQ_CST)) g_aw_kick();
}

/* The SH-4 thread waits until the worker has finished a BUSY chunk (wall
 * time only; counted when the game waits, not at a drain). */
static void ch_wait(GdChunk *c, int counted) {
    u64 t0 = g_prof_clock ? g_prof_clock() : 0;
    u32 where = emu_where_set(EW_GD_WAIT);
    for (u32 n = 0; ch_state(c) == GDC_BUSY; n++) {
        if (g_aw_wait && n >= 256) {
            /* the hook may return without a signal (a timed wait): the loop looks again */
            __atomic_store_n(&g_aw_waiting, 1u, __ATOMIC_SEQ_CST);
            if (__atomic_load_n(&c->state, __ATOMIC_SEQ_CST) == GDC_BUSY) g_aw_wait();
            __atomic_store_n(&g_aw_waiting, 0u, __ATOMIC_SEQ_CST);
            g_emu_wakes++;
        } else gd_relax();
    }
    g_emu_where = where;
    if (counted) {
        g_gd.waits++;
        if (g_prof_clock) g_gd.wait_ticks += g_prof_clock() - t0;
    }
}

/* Queue reads for the parts of every stream window that no chunk, the SH-4
 * thread's run cache or the run it is about to read itself (track xt,
 * [xr, xr + xn)) covers. Chunks tile a window in runs of GD_RUN sectors,
 * cut where something already covers the disc. */
static void gd_plan(u32 xt, u32 xr, u32 xn) {
    int queued = 0;
    for (int k = 0; k < GD_STREAMS; k++) {
        const GdStream *s = &g_st[k];
        if (!s->live) continue;
        const GdTrack *t = &g_tracks[s->track];
        u32 pos = s->next, we = st_win_end(s);
        while (pos < we) {
            if (s->track == xt && pos >= xr && pos < xr + xn) { pos = xr + xn; continue; }
            if (g_gd_ct == t && pos >= g_gd_crel && pos < g_gd_crel + g_gd_cn) { pos = g_gd_crel + g_gd_cn; continue; }
            GdChunk *c = ch_find(s->track, pos);
            if (c) { pos = c->rel + c->n; continue; }
            u32 lim = pos + (t->sectors - pos < GD_RUN ? t->sectors - pos : GD_RUN);
            lim = ch_next_start(s->track, pos, lim);
            if (s->track == xt && xr > pos && xr < lim) lim = xr;
            if (g_gd_ct == t && g_gd_crel > pos && g_gd_crel < lim) lim = g_gd_crel;
            if (!(c = ch_alloc())) goto out;
            c->track = s->track;
            c->rel = pos;
            c->n = lim - pos;
            c->ok = 0;
            c->used = 0;
            c->stamp = ++g_ch_stamp;
            __atomic_store_n(&c->order, ++g_ch_order, __ATOMIC_RELAXED);
            __atomic_store_n(&c->state, GDC_QUEUED, __ATOMIC_SEQ_CST);
            queued = 1;
            pos = lim;
        }
    }
out:
    if (queued) aw_kick();
}

/* A command is about to deliver [fad, fad + count): the stream it continues,
 * or a new one (NULL with read-ahead off or outside a plain data track). */
static GdStream *gd_stream_begin(u32 fad, u32 count) {
    if (!g_async) return NULL;
    GdTrack *t = gd_track_for(fad);
    if (!t || !t->f || !t->wf || t->sector_size < 2048 || t->sector_size > 2352 || fad - t->fad >= t->sectors) return NULL;
    u32 ti = (u32)(t - g_tracks), rel = fad - t->fad;
    GdStream *s = NULL, *lru = NULL;
    for (int k = 0; k < GD_STREAMS; k++) {
        GdStream *x = &g_st[k];
        if (x->live && x->track == ti && rel + GD_RUN >= x->next && rel <= st_win_end(x)) { s = x; break; }
        if (!lru || (lru->live && (!x->live || (s32)(x->stamp - lru->stamp) < 0))) lru = x;
    }
    u32 ahead = GD_RUN;
    if (s) { /* continued: twice the command, 16..64 sectors in whole runs */
        ahead = count * 2 < GD_RUN ? GD_RUN : count * 2 > GD_AHEAD_MAX ? GD_AHEAD_MAX : count * 2;
        ahead = (ahead + GD_RUN - 1) / GD_RUN * GD_RUN;
    } else {
        s = lru;
        s->live = 1;
        s->track = ti;
    }
    s->ahead = ahead;
    s->next = rel;
    s->end = count < t->sectors - rel ? rel + count : t->sectors;
    u32 fe = ext_end(fad); /* the file this command starts in */
    s->cap = fe && fe - t->fad < t->sectors ? fe - t->fad : t->sectors;
    if (s->cap < s->end) s->cap = s->end;
    s->stamp = ++g_ch_stamp;
    return s;
}

/* The command's next read starts at fad. */
static void gd_stream_at(GdStream *s, u32 fad) {
    if (!s) return;
    const GdTrack *t = &g_tracks[s->track];
    if (fad >= t->fad && fad - t->fad <= s->end) s->next = fad - t->fad;
}

/* The command is done: its window moves past it. */
static void gd_stream_end(GdStream *s) {
    if (!s || !g_async) return;
    s->next = s->end;
    gd_plan(~0u, 0, 0);
}

static void gd_short_read(u32 fad, const GdTrack *t, u32 rel) {
    if (g_gd.errors++ < 32)
        dc_log("gd: short read fad %u track fad %u offset %lu\n", fad, t->fad, (unsigned long)rel * t->sector_size);
}

static void gd_fill(const GdTrack *t, u32 rel, u32 n) {
    long off = (long)rel * (long)t->sector_size;
    if (t != g_gd_last_t || off != g_gd_last_end) g_gd.seeks++;
    size_t got = 0;
    u32 where = emu_where_set(EW_GD_READ);
    if (fseek(t->f, off, SEEK_SET) == 0) got = fread(g_gd_raw, 1, (size_t)n * t->sector_size, t->f);
    g_emu_where = where;
    g_gd.fsreads++;
    g_gd_last_t = t;
    g_gd_last_end = off + (long)got;
    u32 skip = t->sector_size == 2352 ? 16 : 0, ok = 0;
    while (ok < n && (size_t)ok * t->sector_size + skip + 2048 <= got) ok++;
    g_gd_ct = t;
    g_gd_crel = rel;
    g_gd_cn = ok;
}

/* (every read above sets the file's place itself, so this one leaves nothing behind) */
int gd_probe_read(u32 fad, u32 n, u8 *raw) {
    const GdTrack *t = gd_track_for(fad);
    if (!t || !t->f || fad - t->fad + n > t->sectors) return 0;
    const size_t bytes = (size_t)n * t->sector_size;
    return fseek(t->f, (long)(fad - t->fad) * (long)t->sector_size, SEEK_SET) == 0 && fread(raw, 1, bytes, t->f) == bytes;
}

int gd_read_sectors(u32 fad, u32 count, u8 *dst) {
    u64 t0 = g_prof_clock ? g_prof_clock() : 0;
    int seq = fad == g_gd_next_fad;
    g_gd_next_fad = fad + count;
    for (u32 i = 0; i < count;) {
        GdTrack *t = gd_track_for(fad + i);
        u8 *out = dst + i * 2048;
        if (!t || !t->f) { memset(out, 0, 2048); i++; continue; }
        u32 rel = fad + i - t->fad;
        u32 ss = t->sector_size;
        if (ss < 2048 || ss > 2352 || rel >= t->sectors) {
            /* Odd sector size or past the end of the file: one sector as before. */
            long off = (long)rel * (long)ss + (ss == 2352 ? 16 : 0);
            fseek(t->f, off, SEEK_SET);
            g_gd.fsreads++;
            if (fread(out, 1, 2048, t->f) != 2048) { memset(out, 0, 2048); gd_short_read(fad + i, t, rel); }
            g_gd_ct = NULL;
            g_sectors_read++;
            i++;
            continue;
        }
        u32 ti = (u32)(t - g_tracks);
        if (g_async && t->wf && (g_gd_ct != t || rel < g_gd_crel || rel >= g_gd_crel + g_gd_cn)) {
            GdChunk *c = ch_find(ti, rel);
            if (c && ch_cancel(c)) c = NULL; /* not started: read here, as before */
            if (c && ch_state(c) == GDC_BUSY) ch_wait(c, 1);
            if (c && rel < c->rel + c->ok) { /* READY with this sector */
                u32 skip = ss == 2352 ? 16 : 0, k = rel - c->rel;
                u32 avail = c->rel + c->ok - rel, take = count - i;
                if (take > avail) take = avail;
                for (u32 j = 0; j < take; j++) memcpy(out + j * 2048, c->buf + (k + j) * ss + skip, 2048);
                c->used = 1;
                c->stamp = ++g_ch_stamp;
                g_gd.hits += take;
                g_sectors_read += take;
                i += take;
                continue;
            }
        }
        if (g_gd_ct != t || rel < g_gd_crel || rel >= g_gd_crel + g_gd_cn) {
            u32 n = count - i;
            if (n < GD_RUN && seq) n = GD_RUN;
            if (n > GD_RUN) n = GD_RUN;
            if (n > t->sectors - rel) n = t->sectors - rel;
            if (g_async && t->wf) {
                /* up to the next chunk only, and the worker starts on what
                 * follows while this thread reads */
                n = ch_next_start(ti, rel, rel + n) - rel;
                gd_plan(ti, rel, n);
            }
            gd_fill(t, rel, n);
            if (!g_gd_cn && !GD_PLANT(7)) { /* nothing came: the card may serve the next request, so once more before the zeros */
                static u32 again;
                gd_fill(t, rel, n);
                if (again++ < 32) dc_log("gd: fad %u read a second time: %s\n", fad + i, g_gd_cn ? "it came" : "nothing came again");
            }
        }
        if (g_gd_ct == t && rel >= g_gd_crel && rel < g_gd_crel + g_gd_cn) {
            u32 skip = ss == 2352 ? 16 : 0, k = rel - g_gd_crel;
            u32 avail = g_gd_crel + g_gd_cn - rel, take = count - i;
            if (take > avail) take = avail;
            for (u32 j = 0; j < take; j++) memcpy(out + j * 2048, g_gd_raw + (k + j) * ss + skip, 2048);
            g_sectors_read += take;
            i += take;
        } else { /* read failed */
            memset(out, 0, 2048);
            gd_short_read(fad + i, t, rel);
            g_gd_ct = NULL;
            g_sectors_read++;
            i++;
        }
    }
    if (g_async) gd_plan(~0u, 0, 0);
    g_gd.calls++;
    if (g_prof_clock) {
        u64 dt = g_prof_clock() - t0;
        g_gd.ticks += dt;
        if (dt > g_gd.max_ticks) g_gd.max_ticks = dt;
        g_prof_exact += dt;
    }
    return 1;
}

/* ---- kept files (hle.h) ----------------------------------------------------
 *
 * What a command that read one whole file delivered, in slots of one sector chained by next. A command for the same file is
 * served from there, to the same addresses in the same parts as gd_read_to_guest's. The disc never changes, so a kept file never
 * goes stale; one with a sector that could not be read is not kept. Music and movies are read a piece at a time, never as a whole
 * file, so they never come here. The file unused for longest goes first. All of it runs on the SH-4 thread. */
#define GD_KEEP_FILE 100    /* sectors of a file at most */
#define GD_KEEP_FILES 256
#define GD_KEEP_SLOTS 4096
static u8 *g_keep_mem;
static u32 g_keep_free_n, g_keep_n, g_keep_stamp;
static u16 g_keep_next[GD_KEEP_SLOTS], g_keep_free;
static struct { u32 fad, n, stamp, first; } g_keep[GD_KEEP_FILES];

int gd_keep_open(void *mem, u32 bytes) {
    u32 slots = bytes / 2048u;
    if (slots > GD_KEEP_SLOTS) slots = GD_KEEP_SLOTS;
    if (g_keep_mem || !mem || slots < GD_KEEP_FILE || !g_ext_n) return 0;
    g_keep_mem = (u8 *)mem;
    for (u32 i = 0; i < slots; i++) g_keep_next[i] = (u16)(i + 1);
    g_keep_free = 0;
    g_keep_free_n = slots;
    g_keep_n = 0;
    return 1;
}
void *gd_keep_close(void) {
    void *const m = g_keep_mem;
    g_keep_mem = NULL;
    g_keep_n = 0;
    return m;
}

/* Is this a command whose file may be kept? */
static int keep_wants(u32 fad, u32 count) { return g_keep_mem && count && count <= GD_KEEP_FILE && ext_whole(fad, count); }

static void keep_drop(u32 k) {
    u32 last = g_keep[k].first;
    for (u32 i = 1; i < g_keep[k].n; i++) last = g_keep_next[last];
    g_keep_next[last] = g_keep_free;
    g_keep_free = (u16)g_keep[k].first;
    g_keep_free_n += g_keep[k].n;
    g_keep[k] = g_keep[g_keep_n - 1u];
    g_keep_n--;
}

/* Serves the command from the kept files; 0: the file is not there. */
static int keep_serve(u32 fad, u32 count, u32 addr) {
    u32 k = 0;
    while (k < g_keep_n && g_keep[k].fad != fad) k++;
    if (k == g_keep_n || g_keep[k].n != count) return 0;
    u64 t0 = g_prof_clock ? g_prof_clock() : 0;
    g_keep[k].stamp = ++g_keep_stamp;
    g_gd_next_fad = fad + count;
    g_sectors_read += count;
    for (u32 i = 0, slot = GD_PLANT(3) ? g_keep_next[g_keep[k].first] : g_keep[k].first; i < count;) {
        const u32 n = count - i > 16 ? 16 : count - i;
        u8 *const dst = mem_phys_ptr(addr + i * 2048, n * 2048);
        for (u32 j = 0; j < n; j++, slot = g_keep_next[slot]) {
            const u8 *const from = g_keep_mem + (size_t)slot * 2048;
            if (dst) memcpy(dst + j * 2048, from, 2048);
            else for (u32 b = 0; b < 2048; b++) mem_write8(addr + (i + j) * 2048 + b, from[b]);
        }
        i += n;
    }
    g_gd.kept++;
    g_gd.kept_sectors += count;
    if (g_prof_clock) {
        u64 dt = g_prof_clock() - t0;
        g_gd.ticks += dt;
        if (dt > g_gd.max_ticks) g_gd.max_ticks = dt;
        g_prof_exact += dt;
    }
    return 1;
}

/* Keeps what the command has just put into main RAM (plain there, else it is not kept). */
static void keep_put(u32 fad, u32 count, u32 addr) {
    const u32 off = addr & (RAM_SIZE - 1u);
    if (!g_keep_mem || (addr & 0x1C000000u) != 0x0C000000u || count * 2048u > RAM_SIZE - off) return;
    while (g_keep_free_n < count || g_keep_n == GD_KEEP_FILES) {
        u32 old = 0;
        for (u32 k = 1; k < g_keep_n; k++) if ((s32)(g_keep[k].stamp - g_keep[old].stamp) < 0) old = k;
        keep_drop(old);
    }
    g_keep[g_keep_n].fad = fad;
    g_keep[g_keep_n].n = count;
    g_keep[g_keep_n].stamp = ++g_keep_stamp;
    g_keep[g_keep_n].first = g_keep_free;
    g_keep_n++;
    for (u32 i = 0; i < count; i++) {
        if (!GD_PLANT(1) || i + 1u < count) memcpy(g_keep_mem + (size_t)g_keep_free * 2048, g_ram + off + i * 2048u, 2048);
        g_keep_free = g_keep_next[g_keep_free];
    }
    g_keep_free_n -= count;
}

/* Read sectors into guest memory, which may straddle RAM areas. */
static void gd_read_parts(u32 fad, u32 count, u32 addr) {
    static u8 buf[2048 * 16];
    GdStream *s = gd_stream_begin(fad, count);
    while (count > 0) {
        u32 n = count > 16 ? 16 : count;
        gd_stream_at(s, fad);
        gd_read_sectors(fad, n, buf);
        u8 *dst = mem_phys_ptr(addr, n * 2048);
        if (dst) memcpy(dst, buf, n * 2048);
        else for (u32 i = 0; i < n * 2048; i++) mem_write8(addr + i, buf[i]);
        fad += n; count -= n; addr += n * 2048;
    }
    gd_stream_end(s);
}

/* ---- long commands (hle.h g_gd_big) -----------------------------------------
 *
 * A request to the SD card costs about 4.5 ms and then 0.09 us a byte, so a run of 16 sectors spends more than half its time on
 * the request. A command of more than one run into main RAM is read with requests of up to 128 sectors into a buffer of its own,
 * and the payloads go straight to their place. What the read-ahead already holds or is reading is taken from there; its reads
 * inside this command that have not started are taken back, and while the command runs none is queued (the card serves one
 * request at a time): the worker goes on after the command, where the next one is expected. A sector that does not come whole is
 * read again by gd_read_sectors, which fills in the zeros and says so as ever. */
#define GD_LONG_MIN (GD_RUN + 1)    /* sectors of a command: more than one run (two requests or more before) */
#define GD_LONG 128                 /* sectors of a request at most: 301,056 bytes */
int g_gd_big = 1;
static u8 *g_long_mem;

static int gd_read_long(u32 fad, u32 count, u32 addr) {
    const u32 off = addr & (RAM_SIZE - 1u);
    if (!g_gd_big || count < GD_LONG_MIN || (addr & 0x1C000000u) != 0x0C000000u || count > (RAM_SIZE - off) / 2048u) return 0;
    GdTrack *const t = gd_track_for(fad);
    if (!t || !t->f || t->sector_size < 2048 || t->sector_size > 2352 || gd_track_for(fad + count - 1) != t ||
        fad + count - t->fad > t->sectors) return 0;
    if (!g_long_mem && !(g_long_mem = (u8 *)malloc(GD_LONG * 2352))) { g_gd_big = 0; return 0; }
    GdStream *const s = gd_stream_begin(fad, count);
    /* the memory layer is told as gd_read_parts tells it: the same ranges in the same order */
    if (GD_PLANT(4)) mem_phys_ptr(addr, count * 2048);
    else for (u32 i = 0; i < count; i += 16) mem_phys_ptr(addr + i * 2048, (count - i > 16 ? 16 : count - i) * 2048);
    u64 t0 = g_prof_clock ? g_prof_clock() : 0;
    const u32 ti = (u32)(t - g_tracks), rel0 = fad - t->fad, ss = t->sector_size, skip = ss == 2352 && !GD_PLANT(5) ? 16 : 0;
    u8 *const dst = g_ram + off;
    if (g_async && t->wf)
        for (int k = 0; k < GD_NCH; k++) {
            GdChunk *c = &g_ch[k];
            if (ch_state(c) == GDC_QUEUED && c->track == ti && c->rel < rel0 + count && c->rel + c->n > rel0) ch_cancel(c);
        }
    for (u32 i = 0; i < count;) {
        const u32 rel = rel0 + i;
        const u8 *from = NULL;
        u32 n = 0;
        if (g_gd_ct == t && rel >= g_gd_crel && rel < g_gd_crel + g_gd_cn) { /* in the last run read here */
            from = g_gd_raw + (rel - g_gd_crel) * ss;
            n = g_gd_crel + g_gd_cn - rel;
        } else if (g_async && t->wf) {
            GdChunk *c = ch_find(ti, rel);
            if (c && ch_state(c) == GDC_BUSY) ch_wait(c, 1);
            if (c && rel < c->rel + c->ok) {
                from = c->buf + (rel - c->rel) * ss;
                n = c->rel + c->ok - rel;
                c->used = 1;
                c->stamp = ++g_ch_stamp;
                g_gd.hits += n < count - i ? n : count - i;
            }
        }
        if (!from) {
            n = count - i > GD_LONG ? GD_LONG : count - i;
            if (g_async && t->wf) n = ch_next_start(ti, rel, rel + n) - rel;
            const long at = (long)rel * (long)ss;
            if (t != g_gd_last_t || at != g_gd_last_end) g_gd.seeks++;
            size_t got = 0;
            const u32 where = emu_where_set(EW_GD_READ);
            if (fseek(t->f, at, SEEK_SET) == 0) got = fread(g_long_mem, 1, (size_t)n * ss, t->f);
            g_emu_where = where;
            g_gd.fsreads++;
            g_gd_last_t = t;
            g_gd_last_end = at + (long)got;
            u32 ok = 0;
            while (ok < n && (size_t)ok * ss + skip + 2048 <= got) ok++;
            if (GD_PLANT(6)) ok = n;
            if (!ok) { /* cannot be read: as ever */
                if (g_prof_clock) { const u64 dt = g_prof_clock() - t0; g_gd.ticks += dt; g_prof_exact += dt; }
                gd_read_sectors(fad + i, 1, dst + i * 2048u);
                if (g_prof_clock) t0 = g_prof_clock();
                i++;
                continue;
            }
            from = g_long_mem;
            n = ok;
        }
        if (n > count - i) n = count - i;
        for (u32 j = 0; j < n; j++) memcpy(dst + (i + j) * 2048u, from + j * ss + skip, 2048);
        g_sectors_read += n;
        i += n;
    }
    g_gd_next_fad = fad + count;
    g_gd.calls++;
    if (g_prof_clock) {
        const u64 dt = g_prof_clock() - t0;
        g_gd.ticks += dt;
        if (dt > g_gd.max_ticks) g_gd.max_ticks = dt;
        g_prof_exact += dt;
    }
    gd_stream_end(s);
    return 1;
}

#ifndef __3DS__
#include "core/hw/gd_check.h"
#else
#define GD_CHECK(fad, count, addr, way) ((void)0)
#endif

/* A disc command into guest memory */
static void gd_read_to_guest(u32 fad, u32 count, u32 addr) {
    CS(cs_dma(CS_DMA_GD, addr, fad, count * 2048));
    const int keep = keep_wants(fad, count);
    if (keep && keep_serve(fad, count, addr)) { GD_CHECK(fad, count, addr, 1); return; }
    const u32 errors = g_gd.errors;
    const int big = gd_read_long(fad, count, addr);
    if (!big) gd_read_parts(fad, count, addr);
    if (keep && (g_gd.errors == errors || GD_PLANT(2))) keep_put(fad, count, addr);
    GD_CHECK(fad, count, addr, big ? 2 : 0);
}

/* ---- read-ahead worker (see above and hle.h) ------------------------------ */

/* The oldest QUEUED chunk, or -1. */
static int aw_next(void) {
    int best = -1;
    u32 bo = 0;
    for (int i = 0; i < GD_NCH; i++) {
        if (__atomic_load_n(&g_ch[i].state, __ATOMIC_SEQ_CST) != GDC_QUEUED) continue;
        u32 o = __atomic_load_n(&g_ch[i].order, __ATOMIC_RELAXED);
        if (best < 0 || (s32)(o - bo) < 0) { best = i; bo = o; }
    }
    return best;
}

void gd_worker(void) {
    g_aw_state = GDW_LOOK;
    for (;;) {
        int i = aw_next();
        if (i < 0) {
            if (__atomic_load_n(&g_aw_quit, __ATOMIC_ACQUIRE)) break;
            if (g_aw_park) {
                __atomic_store_n(&g_aw_parked, 1u, __ATOMIC_SEQ_CST);
                if (aw_next() < 0 && !__atomic_load_n(&g_aw_quit, __ATOMIC_SEQ_CST)) {
                    g_aw_state = GDW_PARKED;
                    g_aw_park(); /* may also return without a kick (a timed park): the loop looks again */
                    g_aw_state = GDW_LOOK;
                }
                __atomic_store_n(&g_aw_parked, 0u, __ATOMIC_SEQ_CST);
            } else gd_relax();
            continue;
        }
        GdChunk *c = &g_ch[i];
        u32 exp = GDC_QUEUED;
        if (!__atomic_compare_exchange_n(&c->state, &exp, GDC_BUSY, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) continue;
        u64 t0 = g_prof_clock ? g_prof_clock() : 0;
        g_aw_chunk = (u32)i;
        g_aw_read_t0 = t0;
        g_aw_state = GDW_READING;
        const GdTrack *t = &g_tracks[c->track];
        u32 ss = t->sector_size, skip = ss == 2352 ? 16 : 0, ok = 0;
        size_t got = 0;
        if (fseek(t->wf, (long)c->rel * (long)ss, SEEK_SET) == 0) got = fread(c->buf, 1, (size_t)c->n * ss, t->wf);
        while (ok < c->n && (size_t)ok * ss + skip + 2048 <= got) ok++; /* as gd_fill */
        c->ok = ok;
        __atomic_store_n(&g_aw_reads, g_aw_reads + 1, __ATOMIC_RELAXED);
        if (g_prof_clock) __atomic_store_n(&g_aw_ticks, g_aw_ticks + (g_prof_clock() - t0), __ATOMIC_RELAXED);
        g_aw_state = GDW_LOOK;
        __atomic_store_n(&c->state, GDC_READY, __ATOMIC_SEQ_CST);
        if (g_aw_done && __atomic_load_n(&g_aw_waiting, __ATOMIC_SEQ_CST)) g_aw_done();
    }
    g_aw_state = GDW_EXITED;
}

void gd_async_diag(GdWorkerDiag *d) {
    static const char st[4] = {'F', 'Q', 'B', 'R'};
    memset(d, 0, sizeof *d);
    d->on = (u32)g_async;
    d->state = g_aw_state;
    d->chunk = g_aw_chunk;
    d->read_t0 = g_aw_read_t0;
    d->reads = __atomic_load_n(&g_aw_reads, __ATOMIC_RELAXED);
    d->waiting = __atomic_load_n(&g_aw_waiting, __ATOMIC_RELAXED);
    d->parked = __atomic_load_n(&g_aw_parked, __ATOMIC_RELAXED);
    for (int i = 0; i < GD_NCH && i < (int)sizeof d->chunks - 1; i++) d->chunks[i] = st[ch_state(&g_ch[i]) & 3];
    if (d->chunk < GD_NCH) {
        const GdChunk *c = &g_ch[d->chunk];
        d->fad = c->track < (u32)g_ntracks ? g_tracks[c->track].fad + c->rel : 0;
        d->n = c->n;
    }
}

/* Up to GD_NCH * GD_RUN sectors from fad into the chunk memory with one read
 * through the worker's handle (only from gd_async_open: before the worker
 * runs and before any chunk is used; the SH-4 thread's cache and statistics
 * are not touched). Returns the sectors read whole; raw_payload(k) is the
 * 2048 bytes of the k-th. */
static u32 g_raw_ss, g_raw_skip, g_raw_reads;
static u32 raw_read(u32 fad, u32 n) {
    g_raw_reads++;
    const GdTrack *t = gd_track_for(fad);
    u32 ss = t ? t->sector_size : 0;
    if (!t || !t->wf || fad - t->fad >= t->sectors || ss < 2048 || ss > 2352) return 0;
    u32 rel = fad - t->fad, ok = 0;
    if (n > GD_NCH * GD_RUN) n = GD_NCH * GD_RUN;
    if (n > t->sectors - rel) n = t->sectors - rel;
    size_t got = 0;
    if (fseek(t->wf, (long)rel * (long)ss, SEEK_SET) == 0) got = fread(g_ch_mem, 1, (size_t)n * ss, t->wf);
    g_raw_ss = ss;
    g_raw_skip = ss == 2352 ? 16 : 0;
    while (ok < n && (size_t)ok * ss + g_raw_skip + 2048 <= got) ok++;
    return ok;
}
static const u8 *raw_payload(u32 k) { return g_ch_mem + (size_t)k * g_raw_ss + g_raw_skip; }

static void ext_add(u32 lba, u32 size) {
    if (!size) return;
    if (g_ext_n == g_ext_cap) {
        u32 cap = g_ext_cap ? g_ext_cap * 2 : 256;
        GdExtent *e = (GdExtent *)realloc(g_ext, cap * sizeof *e);
        if (!e) return;
        g_ext = e;
        g_ext_cap = cap;
    }
    g_ext[g_ext_n].start = lba + 150;
    g_ext[g_ext_n].end = lba + 150 + (size + 2047) / 2048;
    g_ext_n++;
}

/* Every file under an ISO9660 directory, breadth first, each directory read
 * in runs of up to 128 sectors (directories and sectors read are bounded,
 * so a damaged image cannot loop). */
static void ext_scan(u32 root_lba, u32 root_size) {
    static u32 dirs[256][2];
    u32 nd = 0, budget = 1024;
    dirs[nd][0] = root_lba;
    dirs[nd][1] = root_size;
    nd++;
    for (u32 di = 0; di < nd && budget; di++) {
        u32 lba = dirs[di][0], left = (dirs[di][1] + 2047) / 2048;
        while (left && budget) {
            u32 got = raw_read(lba + 150, left < budget ? left : budget);
            if (!got) break;
            for (u32 k = 0; k < got; k++) {
                const u8 *sec = raw_payload(k);
                for (u32 p = 0; p < 2048;) {
                    u32 len = sec[p];
                    if (len == 0 || p + len > 2048) break; /* the rest of the sector is padding */
                    if (len >= 34) {
                        u32 elba, esz, nl = sec[p + 32];
                        memcpy(&elba, &sec[p + 2], 4);
                        memcpy(&esz, &sec[p + 10], 4);
                        int dot = nl == 1 && (sec[p + 33] == 0 || sec[p + 33] == 1); /* "." and ".." */
                        int dir = (sec[p + 25] & 2) != 0;
                        if (!dot && !dir) ext_add(elba, esz);
                        else if (!dot && nd < 256) {
                            dirs[nd][0] = elba;
                            dirs[nd][1] = esz;
                            nd++;
                        }
                    }
                    p += len;
                }
            }
            lba += got;
            left -= got;
            budget -= got;
        }
    }
}

static int ext_cmp(const void *a, const void *b) {
    u32 x = ((const GdExtent *)a)->start, y = ((const GdExtent *)b)->start;
    return x < y ? -1 : x > y;
}

int gd_async_open(void (*park)(void), void (*kick)(void), void (*wait)(void), void (*done)(void)) {
    if (g_async_ready) return 1;
    size_t bytes = (size_t)GD_NCH * GD_RUN * 2352;
    g_ch_mem = (u8 *)malloc(bytes);
    if (!g_ch_mem) { dc_log("gd: read-ahead: out of memory (%u bytes)\n", (unsigned)bytes); return 0; }
    int files = 0;
    for (int i = 0; i < g_ntracks; i++) { /* opened here, on the SH-4 thread; only the worker reads them */
        GdTrack *t = &g_tracks[i];
        if (!t->f) continue;
        if (!(t->wf = fopen(t->path, "rb"))) {
            dc_log("gd: read-ahead: cannot open %s again\n", t->path);
            gd_async_close();
            return 0;
        }
        setvbuf(t->wf, NULL, _IONBF, 0);
        files++;
    }
    memset(g_ch, 0, sizeof g_ch);
    for (int i = 0; i < GD_NCH; i++) g_ch[i].buf = g_ch_mem + (size_t)i * GD_RUN * 2352;
    memset(g_st, 0, sizeof g_st);
    {   /* file extents for the stream windows (none: windows end at the track's end) */
        g_ext_n = 0;
        if (raw_read(GD_HD_LBA + 16 + 150, 1) && memcmp(raw_payload(0) + 1, "CD001", 5) == 0) {
            u32 lba, sz;
            memcpy(&lba, raw_payload(0) + 156 + 2, 4);
            memcpy(&sz, raw_payload(0) + 156 + 10, 4);
            ext_scan(lba, sz);
        }
        if (g_ext_n) qsort(g_ext, g_ext_n, sizeof *g_ext, ext_cmp);
    }
    g_aw_park = park;
    g_aw_kick = kick;
    g_aw_wait = wait;
    g_aw_done = done;
    __atomic_store_n(&g_aw_quit, 0u, __ATOMIC_SEQ_CST);
    __atomic_store_n(&g_aw_parked, 0u, __ATOMIC_SEQ_CST);
    g_async_ready = 1;
    dc_log("gd: read-ahead ready: %d chunks of %d sectors (%u KB), %d tracks, %u disc files (%u directory reads)\n",
           GD_NCH, GD_RUN, (unsigned)(bytes >> 10), files, g_ext_n, g_raw_reads);
    return 1;
}

int gd_async_on(void) { return g_async; }

/* Off: no new reads are queued, queued ones are dropped and a read in flight
 * finishes (READY chunks stay, the disc never changes). */
void gd_async_set(int on) {
    if (on) { g_async = g_async_ready; return; }
    g_async = 0;
    for (int i = 0; i < GD_NCH && g_async_ready; i++) {
        GdChunk *c = &g_ch[i];
        ch_cancel(c);
        if (ch_state(c) == GDC_BUSY) ch_wait(c, 0);
    }
    memset(g_st, 0, sizeof g_st);
}

void gd_async_stop(void) {
    gd_async_set(0);
    __atomic_store_n(&g_aw_quit, 1u, __ATOMIC_SEQ_CST);
    if (g_aw_kick) g_aw_kick(); /* a parked worker wakes up and returns */
}

void gd_async_close(void) {
    g_async = 0;
    g_async_ready = 0;
    /* (what the kept files hold stays right without the extents; new ones are not kept: ext_whole) */
    for (int i = 0; i < g_ntracks; i++)
        if (g_tracks[i].wf) { fclose(g_tracks[i].wf); g_tracks[i].wf = NULL; }
    memset(g_ch, 0, sizeof g_ch); /* all FREE */
    free(g_ch_mem);
    g_ch_mem = NULL;
    free(g_ext);
    g_ext = NULL;
    g_ext_n = g_ext_cap = 0;
}

/* ---- GD-ROM syscall state ---------------------------------------------- */

enum {
    GDCC_PIOREAD = 16, GDCC_DMAREAD = 17, GDCC_GETTOC = 18, GDCC_GETTOC2 = 19,
    GDCC_PLAY = 20, GDCC_PLAY_SECTOR = 21, GDCC_PAUSE = 22, GDCC_RELEASE = 23,
    GDCC_INIT = 24, GDCC_DMA_ABORT = 25, GDCC_OPEN_TRAY = 26, GDCC_SEEK = 27,
    GDCC_DMAREAD_STREAM = 28, GDCC_NOP = 29, GDCC_REQ_MODE = 30, GDCC_SET_MODE = 31,
    GDCC_SCAN_CD = 32, GDCC_STOP = 33, GDCC_GETSCD = 34, GDCC_GETSES = 35,
    GDCC_REQ_STAT = 36, GDCC_PIOREAD_STREAM = 37, GDCC_DMAREAD_STREAM_EX = 38,
    GDCC_PIOREAD_STREAM_EX = 39, GDCC_GET_VERSION = 40,
};

typedef struct {
    u32 id;
    int active;
    int streaming;
    u32 stream_fad;      /* next sector to deliver */
    u32 stream_left;     /* bytes left in the stream */
    u32 stream_offset;   /* byte offset inside the current sector */
    u32 transferred;
    u32 cmd;
} GdReq;

static GdReq g_req;
static u32 g_next_req_id = 1;
static int g_dma_pending;     /* raise G1 DMA end on the next tick */
/* ---- ISO9660 on the high-density area ------------------------------------- */

static int name_eq(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        char x = a[i], y = b[i];
        if (x >= 'a' && x <= 'z') x -= 32;
        if (y >= 'a' && y <= 'z') y -= 32;
        if (x != y) return 0;
    }
    return 1;
}

/* The length of an ISO9660 name without its version (";1") and without a
 * trailing '.' (a file name with no extension: "NAME.;1"). */
size_t gd_iso_name_len(const char *en, size_t nl) {
    size_t el = nl;
    for (size_t k = 0; k < nl; k++) if (en[k] == ';') { el = k; break; }
    if (el > 1 && en[el - 1] == '.') el--;
    return el;
}

/* A directory record that holds its name: at least 34 bytes and the name
 * inside it (a damaged one is skipped; the caller moves on by its length). */
static int iso_rec_ok(const u8 *rec, u32 len) { return len >= 34 && 33u + rec[32] <= len; }

static int iso_find(u32 dir_lba, u32 dir_size, const char *name, size_t nlen, u32 *lba, u32 *size, int *is_dir) {
    u8 sec[2048];
    if (dir_size > GD_DIR_MAX) dir_size = GD_DIR_MAX; /* bounded: off never wraps */
    for (u32 off = 0; off < dir_size; off += 2048) {
        if (!gd_read_sectors(dir_lba + off / 2048 + 150, 1, sec)) return 0;
        for (u32 p = 0; p < 2048;) {
            u32 len = sec[p];
            if (len == 0 || p + len > 2048) break;
            if (!iso_rec_ok(&sec[p], len)) { p += len; continue; }
            u32 nl = sec[p + 32];
            const char *en = (const char *)&sec[p + 33];
            size_t el = gd_iso_name_len(en, nl);
            if (el == nlen && name_eq(en, name, nlen)) {
                memcpy(lba, &sec[p + 2], 4);
                memcpy(size, &sec[p + 10], 4);
                *is_dir = (sec[p + 25] & 2) != 0;
                return 1;
            }
            p += len;
        }
    }
    return 0;
}

int gd_iso_root(u32 *lba, u32 *size) {
    u8 pvd[2048];
    if (!gd_read_sectors(GD_HD_LBA + 16 + 150, 1, pvd) || memcmp(pvd + 1, "CD001", 5) != 0) return 0;
    memcpy(lba, pvd + 156 + 2, 4);
    memcpy(size, pvd + 156 + 10, 4);
    return 1;
}

int gd_iso_find(u32 dir_lba, u32 dir_size, const char *name, u32 *lba, u32 *size, int *is_dir) {
    return iso_find(dir_lba, dir_size, name, strlen(name), lba, size, is_dir);
}

/* Disc reads of the boot's own checks (gameid.c) are not the game's: the
 * counters, the statistics and the run cache's position are saved and put
 * back, so 'disc sectors' figures and the reads that follow are as without
 * them. The read-ahead worker is not running yet; the run cache only
 * changes wall time and is emptied. */
static struct { u32 sectors, next_fad; GdStats gd; const GdTrack *last_t; long last_end; } g_gd_saved;
static int g_gd_quiet;

void gd_quiet(int on) {
    if (on && !g_gd_quiet) {
        g_gd_saved.sectors = g_sectors_read;
        g_gd_saved.next_fad = g_gd_next_fad;
        g_gd_saved.gd = g_gd;
        g_gd_saved.last_t = g_gd_last_t;
        g_gd_saved.last_end = g_gd_last_end;
        g_gd_quiet = 1;
    } else if (!on && g_gd_quiet) {
        g_sectors_read = g_gd_saved.sectors;
        g_gd_next_fad = g_gd_saved.next_fad;
        g_gd = g_gd_saved.gd;
        g_gd_last_t = g_gd_saved.last_t;
        g_gd_last_end = g_gd_saved.last_end;
        g_gd_ct = NULL;
        g_gd_quiet = 0;
    }
}

/* A file's LBA (as on disc) and size by its path; 0 if not found or a directory. */
static int gd_lookup(const char *path, u32 *plba, u32 *psz) {
    u32 lba, sz;
    int is_dir = 1;
    if (!gd_iso_root(&lba, &sz)) return 0;
    const char *p = path;
    while (*p) {
        while (*p == '/') p++;
        const char *e = p;
        while (*e && *e != '/') e++;
        if (e == p) break;
        if (!is_dir || !iso_find(lba, sz, p, (size_t)(e - p), &lba, &sz, &is_dir)) return 0;
        p = e;
    }
    if (is_dir) return 0;
    *plba = lba;
    *psz = sz;
    return 1;
}

int gd_read_file_part(const char *path, u32 offset, u32 size, u8 **data) {
    *data = NULL;
    u32 lba, sz;
    if (!size || !gd_lookup(path, &lba, &sz) || offset > sz || size > sz - offset || size > GD_FILE_MAX) return 0;
    u32 first = offset / 2048, sectors = (offset % 2048 + size + 2047) / 2048;
    u8 *buf = (u8 *)malloc((size_t)sectors * 2048);
    if (!buf) { dc_log("gd: out of memory reading part of %s (%u bytes)\n", path, sectors * 2048); return 0; }
    if (!gd_read_sectors(lba + 150 + first, sectors, buf)) { free(buf); return 0; }
    if (offset % 2048) memmove(buf, buf + offset % 2048, size);
    *data = buf;
    return 1;
}

int gd_read_file(const char *path, u8 **data, u32 *size) {
    *data = NULL;
    *size = 0;
    u32 lba, sz;
    if (!gd_lookup(path, &lba, &sz)) return 0;
    if (sz > GD_FILE_MAX) { dc_log("gd: %s is %u bytes: too large\n", path, (unsigned)sz); return 0; }
    u32 sectors = (sz + 2047) / 2048;
    u8 *buf = (u8 *)malloc((size_t)sectors * 2048);
    if (!buf) { dc_log("gd: out of memory reading %s (%u bytes)\n", path, sectors * 2048); g_cold_oom = 1; return 0; }
    if (!gd_read_sectors(lba + 150, sectors, buf)) { free(buf); return 0; }
    *data = buf;
    *size = sz;
    return 1;
}

static int g_gd_logs;

#define GD_LOG(...) do { if ((u32)g_gd_logs < g_gd_log_max) { g_gd_logs++; dc_log(__VA_ARGS__); } } while (0)

static u32 stream_copy(u32 addr, u32 size) {
    static u8 sector[2048];
    u32 done = 0;
    u32 want = size < g_req.stream_left ? size : g_req.stream_left;
    GdStream *s = gd_stream_begin(g_req.stream_fad, (g_req.stream_offset + want + 2047) / 2048);
    while (done < size && g_req.stream_left > 0) {
        gd_stream_at(s, g_req.stream_fad);
        gd_read_sectors(g_req.stream_fad, 1, sector);
        u32 avail = 2048 - g_req.stream_offset;
        u32 n = size - done;
        if (n > avail) n = avail;
        if (n > g_req.stream_left) n = g_req.stream_left;
        for (u32 i = 0; i < n; i++) mem_write8(addr + done + i, sector[g_req.stream_offset + i]);
        done += n;
        g_req.stream_left -= n;
        g_req.stream_offset += n;
        if (g_req.stream_offset >= 2048) { g_req.stream_offset = 0; g_req.stream_fad++; }
    }
    gd_stream_end(s);
    g_req.transferred += done;
    if (g_req.stream_left == 0) g_req.streaming = 0;
    return done;
}

static void write_toc(u32 area, u32 buf) {
    for (int i = 0; i < 102; i++) mem_write32(buf + i * 4, 0xFFFFFFFFu);
    u32 first = 0, last = 0, leadout = 0;
    for (int i = 0; i < g_ntracks; i++) {
        GdTrack *t = &g_tracks[i];
        int hd = t->fad >= 45150;
        if ((area == 1) != hd) continue;
        u32 tno = (u32)i + 1;
        u32 ctl = t->ctrl ? 4u : 0u;
        mem_write32(buf + (tno - 1) * 4, (ctl << 28) | (1u << 24) | t->fad);
        if (!first) first = tno;
        last = tno;
        leadout = t->fad + t->sectors;
        mem_write32(buf + 99 * 4, (ctl << 28) | (1u << 24) | (first << 16));
        mem_write32(buf + 100 * 4, (ctl << 28) | (1u << 24) | (last << 16));
        mem_write32(buf + 101 * 4, (ctl << 28) | (1u << 24) | leadout);
    }
}

/* The preparation from the disc (hle_cold_gd_time, coldboot.c): a command completes that many scanlines after it was sent. 0: at once,
 * as always for the snapshot start. */
static u32 g_cold_gd_lines, g_cold_line, g_cold_gd_sent;
static int g_cold_hle; /* set by boot_cold_ram: the cold boot's answers below */
void hle_cold_gd_time(u32 lines) { g_cold_gd_lines = lines; }

static u32 gd_send_command(u32 cmd, u32 params) {
    memset(&g_req, 0, sizeof(g_req));
    g_cold_gd_sent = g_cold_line;
    g_req.id = g_next_req_id++;
    g_req.active = 1;
    g_req.cmd = cmd;
    u32 p0 = params ? mem_read32(params) : 0;
    u32 p1 = params ? mem_read32(params + 4) : 0;
    u32 p2 = params ? mem_read32(params + 8) : 0;
    switch (cmd) {
    case GDCC_PIOREAD:
    case GDCC_DMAREAD: {
        /* logged after the read, with its duration when a clock is set */
        u64 t0 = g_prof_clock ? g_prof_clock() : 0;
        gd_read_to_guest(p0, p1, p2);
        g_req.transferred = p1 * 2048;
        if (g_prof_clock) GD_LOG("gd: read fad %u count %u -> %08X ticks %llu\n", p0, p1, p2, (unsigned long long)(g_prof_clock() - t0));
        else GD_LOG("gd: read fad %u count %u -> %08X\n", p0, p1, p2);
        break;
    }
    case GDCC_GETTOC2:
        GD_LOG("gd: gettoc2 area %u -> %08X\n", p0, p1);
        write_toc(p0, p1);
        break;
    case GDCC_GETTOC:
        write_toc(0, p1);
        break;
    case GDCC_DMAREAD_STREAM:
    case GDCC_PIOREAD_STREAM:
    case GDCC_DMAREAD_STREAM_EX:
    case GDCC_PIOREAD_STREAM_EX:
        GD_LOG("gd: stream cmd %u fad %u size %u\n", cmd, p0, p1);
        g_req.streaming = 1;
        g_req.stream_fad = p0;
        g_req.stream_left = p1;
        g_req.stream_offset = 0;
        break;
    case GDCC_GETSCD: {
        u32 size = p1, buf = p2;
        for (u32 i = 0; i < size && i < 100; i++) mem_write8(buf + i, 0);
        if (size > 1) mem_write8(buf + 1, 0x15); /* no audio status */
        if (size > 3) mem_write8(buf + 3, (u8)size);
        g_req.transferred = size;
        break;
    }
    case GDCC_GETSES: {
        u32 buf = p1;
        mem_write8(buf + 0, 0x01); mem_write8(buf + 1, 0x00);
        mem_write8(buf + 2, 0x01); mem_write8(buf + 3, 0x00);
        mem_write8(buf + 4, 0x00); mem_write8(buf + 5, 0x00);
        break;
    }
    case GDCC_GET_VERSION: {
        if (g_cold_hle) { g_req.active = 0; break; } /* the cold boot: the command fails (CHECK_COMMAND answers 0), as
                                                       * in the installer's snapshot: no string at 0x8C88E878, and the
                                                       * version word the library parses from it stays 0 (0x8C69464C) */
        const char *v = "GDC Version 1.10 1999-03-31";
        for (int i = 0; v[i]; i++) mem_write8(p0 + (u32)i, (u8)v[i]);
        mem_write8(p0 + (u32)strlen(v), 0x02);
        break;
    }
    case GDCC_PLAY: case GDCC_PLAY_SECTOR: case GDCC_PAUSE: case GDCC_RELEASE:
    case GDCC_INIT: case GDCC_SEEK: case GDCC_STOP: case GDCC_NOP: case GDCC_REQ_STAT:
    case GDCC_DMA_ABORT: case GDCC_SET_MODE: case GDCC_REQ_MODE:
        GD_LOG("gd: cmd %u (%08X %08X)\n", cmd, p0, p1);
        /* the cold boot: IP.BIN's bootstrap reads the drive's mode and sets it back with its own speed word; it
         * checks the second word (at most 0xFFFF). REQ_MODE fills the four words the installer's snapshot holds
         * in that buffer (0, the word IP.BIN replaces, 0x19, 8); SET_MODE reports its 10 bytes. */
        if (g_cold_hle && cmd == GDCC_REQ_MODE && p0) {
            mem_write32(p0, 0);
            mem_write32(p0 + 4, 0x00B4u);
            mem_write32(p0 + 8, 0x19u);
            mem_write32(p0 + 12, 8u);
            g_req.transferred = 32;
        }
        if (g_cold_hle && cmd == GDCC_SET_MODE) g_req.transferred = 10;
        break;
    default:
        GD_LOG("gd: unhandled command %u\n", cmd);
        break;
    }
    return g_req.id;
}

static void hle_gdrom(Sh4 *c) {
    u32 fn = c->r[7];
    if ((s32)c->r[6] == -1) {
        /* MISC super-function */
        GD_LOG("gd: misc %u\n", fn);
        c->r[0] = 0;
        return;
    }
    switch (fn) {
    case 0: /* SEND_COMMAND */
        c->r[0] = gd_send_command(c->r[4], c->r[5]);
        break;
    case 1: { /* CHECK_COMMAND */
        u32 id = c->r[4], st = c->r[5];
        if (!g_req.active || id != g_req.id) { c->r[0] = 0; break; }
        /* the cold boot's disc time (hle_cold_gd_time): busy until that many lines after the command */
        if (g_cold_gd_lines && g_cold_line - g_cold_gd_sent < g_cold_gd_lines) { c->r[0] = 1; break; }
        if (st) {
            mem_write32(st + 0, 0);
            mem_write32(st + 4, 0);
            mem_write32(st + 8, g_req.transferred);
            mem_write32(st + 12, 0);
        }
        if (g_req.streaming) c->r[0] = 3;     /* streaming */
        else { c->r[0] = 2; g_req.active = 0; } /* completed */
        break;
    }
    case 2: /* MAINLOOP */
        c->r[0] = 0;
        break;
    case 3: /* INIT */
        GD_LOG("gd: init\n");
        c->r[0] = 0;
        break;
    case 4: /* CHECK_DRIVE */
        if (c->r[4]) { mem_write32(c->r[4], 2); mem_write32(c->r[4] + 4, 0x80); }
        c->r[0] = 0;
        break;
    case 5: { /* G1_DMA_END: ack interrupt, run completion callback */
        u32 cb = c->r[4], arg = c->r[5];
        if (cb) { c->r[4] = arg; c->pc = cb; return; } /* tail call; callback returns to caller */
        c->r[0] = 0;
        break;
    }
    case 6: { /* REQ_DMA_TRANS */
        u32 params = c->r[5];
        u32 addr = mem_read32(params), size = mem_read32(params + 4);
        stream_copy(addr, size);
        g_dma_pending = 1;
        c->r[0] = 0;
        break;
    }
    case 7: /* CHECK_DMA_TRANS */
        if (c->r[5]) mem_write32(c->r[5], g_req.stream_left);
        c->r[0] = g_req.streaming ? 0 : (u32)-1;
        break;
    case 8: /* ABORT_COMMAND */
        g_req.active = 0; g_req.streaming = 0;
        c->r[0] = 0;
        break;
    case 9: /* RESET */
        memset(&g_req, 0, sizeof(g_req));
        c->r[0] = 0;
        break;
    case 10: { /* SECTOR_MODE */
        u32 m = c->r[4];
        if (m && mem_read32(m) != 0) { /* get */
            mem_write32(m + 4, 0x2000); mem_write32(m + 8, 0x400); mem_write32(m + 12, 2048);
        }
        c->r[0] = 0;
        break;
    }
    case 11: /* SET_PIO_CALLBACK */
        c->r[0] = 0;
        break;
    case 12: { /* REQ_PIO_TRANS */
        u32 params = c->r[5];
        u32 addr = mem_read32(params), size = mem_read32(params + 4);
        stream_copy(addr, size);
        c->r[0] = 0;
        break;
    }
    case 13: /* CHECK_PIO_TRANS */
        if (c->r[5]) mem_write32(c->r[5], g_req.stream_left);
        c->r[0] = g_req.streaming ? 0 : (u32)-1;
        break;
    default:
        GD_LOG("gd: unhandled syscall %u\n", fn);
        c->r[0] = 0;
        break;
    }
    c->pc = c->pr;
}

/* ---- other syscalls ---------------------------------------------------- */

static int g_sys_logs;
#define SYS_LOG(...) do { if (g_sys_logs < 100) { g_sys_logs++; dc_log(__VA_ARGS__); } } while (0)

static const u32 k_flash_parts[5][2] = {
    {0x1A000, 0x02000}, {0x18000, 0x02000}, {0x1C000, 0x04000}, {0x10000, 0x08000}, {0x00000, 0x10000},
};

static void hle_flashrom(Sh4 *c) {
    u8 *flash = flash_data();
    switch (c->r[7]) {
    case 0: { /* INFO */
        u32 part = c->r[4];
        if (part < 5) {
            mem_write32(c->r[5], k_flash_parts[part][0]);
            mem_write32(c->r[5] + 4, k_flash_parts[part][1]);
            c->r[0] = 0;
        } else c->r[0] = (u32)-1;
        break;
    }
    case 1: { /* READ */
        u32 off = c->r[4] & 0x1FFFF, dst = c->r[5], size = c->r[6];
        for (u32 i = 0; i < size && off + i < 0x20000; i++) mem_write8(dst + i, flash[off + i]);
        c->r[0] = 0;
        break;
    }
    case 2: { /* WRITE */
        u32 off = c->r[4] & 0x1FFFF, src = c->r[5], size = c->r[6];
        for (u32 i = 0; i < size && off + i < 0x20000; i++) flash[off + i] &= mem_read8(src + i);
        if (off >= FLASH_SYS_OFF && off < FLASH_SYS_OFF + FLASH_SYS_SIZE) dc_flash_settings_written();
        c->r[0] = size;
        break;
    }
    case 3: { /* DELETE */
        u32 off = c->r[4] & 0x1FFFF;
        /* the game formats the empty settings partition: the block only a boot ROM writes comes with it (flash_settings.h).
         * With a header it is the library's clearing out: it writes the blocks it wants to keep itself. */
        const int first = off == FLASH_SYS_OFF && !flash_settings_formatted(flash);
        for (int p = 0; p < 5; p++)
            if (k_flash_parts[p][0] == off) memset(flash + off, 0xFF, k_flash_parts[p][1]);
        if (first) flash_settings_format(flash, dc_sound_output());
        c->r[0] = 0;
        break;
    }
    default:
        SYS_LOG("flashrom: unhandled %u\n", c->r[7]);
        c->r[0] = (u32)-1;
    }
    SYS_LOG("flashrom(%u, %08X, %08X, %08X) -> %d\n", c->r[7], c->r[4], c->r[5], c->r[6], (int)c->r[0]);
    c->pc = c->pr;
}

static void hle_sysinfo(Sh4 *c) {
    switch (c->r[7]) {
    case 0: /* INIT: place the console ID at 0x8C000068 */
        if (g_cold_hle) { c->r[0] = 0; break; } /* the cold boot: 0x8C000068 stays 0xFF, as in the installer's snapshot */
        for (int i = 0; i < 8; i++) mem_write8(0x8C000068u + (u32)i, (u8)(0x10 + i));
        c->r[0] = 0;
        break;
    case 2: c->r[0] = 704; break; /* ICON */
    case 3: c->r[0] = 0x8C000068u; break; /* ID */
    default: c->r[0] = 0; break;
    }
    SYS_LOG("sysinfo(%u) -> %08X\n", c->r[7], c->r[0]);
    c->pc = c->pr;
}

static void hle_romfont(Sh4 *c) {
    switch (c->r[1]) {
    case 0: c->r[0] = 0xA0100020u; break; /* font address (no ROM: reads zero) */
    default: c->r[0] = 0; break;
    }
    SYS_LOG("romfont(%u) -> %08X\n", c->r[1], c->r[0]);
    c->pc = c->pr;
}

static int g_left; /* hle_left */
int hle_left(void) { return g_left; }

int hle_dispatch(Sh4 *c, u32 pc) {
    switch (pc) {
    case STUB_GDROM: hle_gdrom(c); return 1;
    case STUB_SYSINFO: hle_sysinfo(c); return 1;
    case STUB_FLASHROM: hle_flashrom(c); return 1;
    case STUB_ROMFONT: hle_romfont(c); return 1;
    case STUB_GDROM2:
        SYS_LOG("syscall C0 r4=%08X r5=%08X r6=%08X r7=%08X\n", c->r[4], c->r[5], c->r[6], c->r[7]);
        c->r[0] = 0; c->pc = c->pr; return 1;
    case STUB_SYSTEM:
        SYS_LOG("system syscall r4=%08X r7=%08X (exit to BIOS?)\n", c->r[4], c->r[7]);
        /* The cold boot (SA_COLD_IPJUMP=0 turns it off): IP.BIN's first stage ends with this call (r4 0, r7 0);
         * the boot goes on in its second stage, uncached, with the stack at the top of RAM: the target of the
         * stage's own jump at 0x8C00B808 (the word at 0x8C00B81C), in P2. The installer's snapshot shows that
         * path: the return addresses its second stage left at 0x8CFFFFD8 and 0x8CFFFFF8 are P2 ones. */
        if (g_cold_hle == 2 && c->r[4] == 0 && c->r[7] == 0) {
            g_cold_hle = 1;
            c->r[15] = 0x8D000000u;
            c->pc = (mem_read32(0x8C00B81Cu) & 0x1FFFFFFFu) | 0xA0000000u;
            return 1;
        }
        if (c->r[4] == 1) g_left = 1; /* to the console's own menu: hle.h */
        c->r[0] = 0; c->pc = c->pr; return 1;
    default: return 0;
    }
}

void hle_init(void) {
    memset(g_hle_page, 0, sizeof(g_hle_page));
    const u32 stubs[] = {STUB_SYSINFO, STUB_ROMFONT, STUB_FLASHROM, STUB_GDROM, STUB_GDROM2, STUB_SYSTEM};
    for (size_t i = 0; i < sizeof(stubs) / sizeof(stubs[0]); i++) g_hle_page[(stubs[i] & 0xFFF) >> 1] = 1;
    memset(&g_req, 0, sizeof(g_req));
    g_left = 0;
}

/* After the preparation from the disc (coldboot.c): the disc closed and every value the start path does not set
 * itself back to a fresh start's, so that dc_boot then runs as in a new process. */
void hle_cold_reset(void) {
    for (int i = 0; i < g_ntracks; i++)
        if (g_tracks[i].f) { fclose(g_tracks[i].f); g_tracks[i].f = NULL; }
    g_ntracks = 0;
    g_cold_gd_lines = g_cold_line = g_cold_gd_sent = 0;
    g_cold_hle = 0;
    g_next_req_id = 1;
    memset(&g_req, 0, sizeof(g_req));
    g_dma_pending = 0;
    g_sectors_read = 0;
    memset(&g_gd, 0, sizeof(g_gd));
    g_gd_ct = NULL;
    g_gd_crel = g_gd_cn = 0;
    g_gd_next_fad = 0;
    g_gd_last_t = NULL;
    g_gd_last_end = -1;
    g_gd_logs = 0;
    g_sys_logs = 0;
}

int hle_tick_pending(void) { return g_dma_pending; }

void hle_tick(void) {
    g_cold_line++;
    if (g_dma_pending) {
        g_dma_pending = 0;
        holly_raise(HOLLY_GDROM_DMA_END);
    }
}

/* ---- post-PAL boot state -------------------------------------------------
 * CPU state captured right after the PAL 50/60 Hz selection, matching the
 * RAM snapshot written by the Sonic Adventure Recompiled installer. */
void boot_apply_postpal_state(Sh4 *c) {
    static const u32 r[16] = {
        0x00000000u, 0x8C8A3300u, 0xACFDFE20u, 0x00004000u,
        0x8C890044u, 0x8C88FC14u, 0x8C8A3300u, 0xACF5FDC0u,
        0x8C099124u, 0x0000000Au, 0x8C7608A8u, 0x0C900000u,
        0x00000000u, 0x8C7608B0u, 0x00000000u, 0x8C00F3A4u};
    static const u32 rb[8] = {
        0x700000F0u, 0xFFFFFF0Fu, 0xFF00001Cu, 0x00000000u,
        0xAC00FC00u, 0x00000000u, 0x00000400u, 0x00000400u};
    static const u32 fr[16] = {
        0x43E00000u, 0x43800000u, 0x44300000u, 0x44000000u,
        0x3F800000u, 0x00000000u, 0x3DCCCCCCu, 0x3F800000u,
        0x80000000u, 0x80000000u, 0x00000000u, 0x3F800000u,
        0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u};
    static const u32 xf[16] = {
        0x3F800000u, 0x00000000u, 0x00000000u, 0x00000000u,
        0x00000000u, 0xBF800000u, 0x00000000u, 0x00000000u,
        0x00000000u, 0x00000000u, 0xBF800000u, 0x00000000u,
        0x00000000u, 0x00000000u, 0x00000000u, 0x3F800000u};
    memset(c, 0, offsetof(Sh4, irq_dirty)); /* the SH-4 state; the engine fields from irq_dirty on stay (sh4.h) */
    c->sr = 0x60000001u;
    c->fpscr = 0x00040001u;
    memcpy(c->r, r, sizeof(r));
    memcpy(c->r_bank, rb, sizeof(rb));
    memcpy(c->fr, fr, sizeof(fr));
    memcpy(c->xf, xf, sizeof(xf));
    c->pc = 0x8C053CA2u;
    c->pr = 0x8C053CA2u;
    c->gbr = 0x8C8FFE00u;
    c->vbr = 0x8C00F400u;
    c->ssr = 0x60000000u;
    c->spc = 0x8C652480u;
    c->sgr = 0x8C00B9A4u;
    c->dbr = 0x8C000010u;
    c->expevt = 0x20u;
    c->intevt = 0x320u;
    c->mach = 0;
    c->macl = 0x16Cu;
    c->fpul = 0x200u;
    /* SR was written directly (IMASK 0, BL 0): let the next sh4_run check
     * interrupts (the irq_dirty invariant, sh4.h). It already starts at 1,
     * but a later reset or state restore through here would not. */
    c->irq_dirty = 1;
}

/* ---- the preparation from the disc (coldboot.c: the PC tool and the first start) ---
 * Makes main RAM as the BIOS leaves it when it hands over to the disc's
 * program, from the disc alone, so that the game's own start-up code can run
 * to the 50/60 Hz screen and past it (core coldboot.c). Never called
 * by dc_boot: the snapshot start does not reach anything here.
 *   0x8C000000-0x8C00FFFF  0xFF, then the syscall vectors at 0x8C0000B0
 *                          (sysinfo), B4 (ROM font), B8 (flash), BC (GD-ROM),
 *                          C0 (GD-ROM 2) and E0 (system) pointing at the stubs
 *                          hle_dispatch serves (`rts; nop` at 0x8C001100 +
 *                          0x20*n, and one at 0x8C0010F0), and the flash's
 *                          region string at 0x8C000070
 *   0x8C008000             IP.BIN: the first 16 sectors of the data track
 *   0x8C010000             the boot file IP.BIN names (offset 0x60), from
 *                          the disc's root directory
 * The rest of RAM stays as mem_init left it (zero). Returns the boot file's
 * size, 0 on failure (logged). */
u32 boot_cold_ram(char *boot_name, size_t nmax) {
    g_cold_hle = getenv("SA_COLD_IPJUMP") && getenv("SA_COLD_IPJUMP")[0] == '0' ? 1 : 2; /* 2: the jump at the system call */
    static const u16 stub[2] = {0x000B, 0x0009}; /* rts; nop */
    static const u32 vec[][2] = {
        {0x8C0000B0u, STUB_SYSINFO}, {0x8C0000B4u, STUB_ROMFONT}, {0x8C0000B8u, STUB_FLASHROM},
        {0x8C0000BCu, STUB_GDROM},   {0x8C0000C0u, STUB_GDROM2},  {0x8C0000E0u, STUB_SYSTEM},
    };
    u8 *ip = (u8 *)malloc(16 * 2048);
    if (!ip) {
        dc_log("coldboot: out of memory for IP.BIN\n");
        g_cold_oom = 1;
        return 0;
    }
    if (!gd_read_sectors(GD_HD_LBA + 150, 16, ip) || memcmp(ip, "SEGA SEGAKATANA ", 16) != 0) {
        dc_log("coldboot: no IP.BIN at the start of the data track\n");
        free(ip);
        return 0;
    }
    char name[20];
    size_t n = 0;
    for (; n < 16 && ip[0x60 + n] > ' ' && ip[0x60 + n] < 0x7F; n++) name[n + 1] = (char)ip[0x60 + n];
    name[0] = '/';
    name[n + 1] = 0;
    if (!n) { dc_log("coldboot: IP.BIN names no boot file\n"); free(ip); return 0; }
    snprintf(boot_name, nmax, "%s", name + 1);
    u8 *prog = NULL;
    u32 size = 0, lba = 0;
    /* the size from the directory first: a damaged entry of tens of MB is a disc fault, not a failed allocation */
    if (!gd_lookup(name, &lba, &size) || !size || size > RAM_SIZE - 0x10000u) {
        dc_log("coldboot: %s on the disc is %u bytes: not a boot file\n", name, (unsigned)size);
        free(ip);
        return 0;
    }
    if (!gd_read_file(name, &prog, &size) || !size || size > RAM_SIZE - 0x10000u) {
        dc_log("coldboot: cannot read %s from the disc\n", name);
        free(prog);
        free(ip);
        return 0;
    }
    memset(g_ram, 0xFF, 0x10000);
    memcpy(g_ram + 0x8000, ip, 16 * 2048);
    memcpy(g_ram + 0x10000, prog, size);
    free(prog);
    free(ip);
    for (size_t i = 0; i < sizeof vec / sizeof vec[0]; i++) {
        memcpy(g_ram + (vec[i][0] & 0xFFFF), &vec[i][1], 4);
        memcpy(g_ram + (vec[i][1] & 0xFFFF), stub, 4);
    }
    memcpy(g_ram + 0x10F0, stub, 4);
    /* the flash's factory region string (hw_reset_defaults in dc_hw.c puts it at 0x1A000) */
    memset(g_ram + 0x70, 0, 0x10);
    memcpy(g_ram + 0x70, flash_data() + 0x1A000, 5);
    g_ram[0x7D] = 1;
    return size;
}

/* The CPU handed to the code at pc, privileged with interrupts masked
 * (IMASK 15) and FPSCR's reset value, everything else zero:
 *   - at IP.BIN's bootstrap (0x8C008300 or its P2 mirror) as the boot ROM
 *     leaves it: register bank 0, VBR at the start of RAM, the stack at the
 *     top of RAM;
 *   - at the program (any other pc) as IP.BIN's bootstrap leaves it: register
 *     bank 1, VBR at 0x8C00F400 and the stack just below it. The program
 *     installs its handlers at the VBR it finds (it never sets its own). */
void boot_apply_cold_state(Sh4 *c, u32 pc) {
    int ip = (pc & 0x1FFFFFFFu) >= 0x0C008000u && (pc & 0x1FFFFFFFu) < 0x0C010000u; /* inside IP.BIN */
    memset(c, 0, offsetof(Sh4, irq_dirty));
    c->sr = ip ? 0x400000F0u : 0x600000F0u;
    c->fpscr = 0x00040001u;
    c->r[15] = ip ? 0x8D000000u : 0x8C00F400u;
    c->pc = pc;
    c->pr = pc;
    c->vbr = ip ? 0x8C000000u : 0x8C00F400u;
    c->gbr = 0x8C000000u;
    c->dbr = 0x8C000010u;
    c->irq_dirty = 1;
}

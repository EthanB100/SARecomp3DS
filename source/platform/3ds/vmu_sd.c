/* 3DS: the VMU's file on the SD card (rules: core/hw/vmu_store.h; see
 * docs/design/saves-vmu.md "Saves (VMU)").
 *
 *   Play     vmu_a1.bin in sdmc:/3ds/sarecomp/ (raw 128 KB image), loaded and saved in place. Missing
 *            (open says "not found" AND the folder listing has no such
 *            name) with no vmu_a1.bak: a blank card, the file is created by
 *            the first save. Any other problem (SD card not accessible,
 *            cannot open or read, wrong size, vmu_a1.bak without
 *            vmu_a1.bin): no VMU, nothing written, and main.c tells the
 *            player before the game starts. Saves go to vmu_a1.tmp
 *            (FS_WRITE_FLUSH, read back), then the old file is deleted and
 *            the new one renamed (FAT has no atomic replace; a complete
 *            vmu_a1.tmp without vmu_a1.bin is renamed first, at boot or
 *            before the next save). The first save of a session first
 *            copies vmu_a1.bin to vmu_a1.bak (read back).
 *   Replay   (replay.txt): the VMU its log names, never written: "none" or
 *            no line (logs from before VMU support) no VMU; "fresh", or a
 *            file whose hash is the blank card's, a blank card; a file with
 *            saved data replay_vmu.bin, only if its hash is the log's, else
 *            a blank card and a warning (the replay then diverges).
 *   Bench    (SA_AUTOSTART / SA_STATELOG builds without replay.txt): no VMU,
 *            the same path as benchmark runs before VMU support.
 *   No card  (config card=0, a test key for unattended runs): the same as Bench;
 *            vmu_a1.bin is neither read nor written.
 * Every file is in the one folder: the card, log_vmu.bin (beside log.txt) and
 * replay_vmu.bin (beside replay.txt).
 * A recorded session (config record=1 in the play app; always in a
 * hardware-test run) whose card holds saved data copies the boot image next
 * to its log: log_vmu.bin (rotated to log_prev_vmu.bin with log.txt, so it
 * always pairs with log.txt) or vmu.bin in a hardware-test run folder. Copied
 * next to replay.txt as replay_vmu.bin, it makes that session replayable.
 * A session that is not a recording keeps no copy of the card. */
#include <3ds.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/hw/vmu.h"
#include "core/hw/vmu_store.h"
#include "hw.h"
#include "vmu_sd.h"

static const char *const k_names[VS_NFILES] = {"vmu_a1.bin", "vmu_a1.tmp", "vmu_a1.bak", "vmu_a1_before_skip.bin",
                                                "vmu_a1_before_skip.tmp", "vmu_a1_before_skip_old.bin"};

static FS_Archive g_arch;
static int g_arch_open, g_mode, g_off;
static Result g_arch_rc;
static char g_reason[320]; /* the first warning of the boot (for main.c's message) */

static int fs_notfound(Result rc) { return R_MODULE(rc) == RM_FS && R_SUMMARY(rc) == RS_NOTFOUND; }

static FS_Path sd_path(const char *name, char *buf, size_t n) {
    snprintf(buf, n, "%s/%s", APP_DIR, name);
    return fsMakePath(PATH_ASCII, buf);
}

static int name_eq(const u16 *u, const char *a) {
    for (; *a; u++, a++) {
        u32 c = *u, d = (u8)*a;
        if (c >= 'A' && c <= 'Z') c += 32;
        if (d >= 'A' && d <= 'Z') d += 32;
        if (c != d) return 0;
    }
    return *u == 0;
}

/* Is name in the folder? 1 yes, 0 no, -1 cannot tell. */
static int sd_listed(const char *name) {
    Handle dh;
    if (R_FAILED(FSUSER_OpenDirectory(&dh, g_arch, fsMakePath(PATH_ASCII, APP_DIR)))) return -1;
    enum { N = 8 };
    FS_DirectoryEntry *e = (FS_DirectoryEntry *)malloc(N * sizeof *e);
    int found = 0, ok = e != NULL;
    while (ok && !found) {
        u32 n = 0;
        if (R_FAILED(FSDIR_Read(dh, &n, N, e))) ok = 0;
        else if (n == 0) break;
        else for (u32 i = 0; i < n && !found; i++) found = name_eq(e[i].name, name);
    }
    FSDIR_Close(dh);
    free(e);
    return found ? 1 : ok ? 0 : -1;
}

/* VS_* (vmu_store.h); buf NULL: only whether it exists. */
static int sd_read_name(const char *name, u8 *buf) {
    if (!g_arch_open) return VS_ERROR;
    char p[64];
    Handle fh;
    Result rc = FSUSER_OpenFile(&fh, g_arch, sd_path(name, p, sizeof p), FS_OPEN_READ, 0);
    if (R_FAILED(rc)) {
        int listed = fs_notfound(rc) ? sd_listed(name) : 1;
        if (listed == 0) return VS_MISSING;
        hwlog_printf("vmu: cannot open %s: rc %08lX%s\n", name, (unsigned long)rc,
                     !fs_notfound(rc) ? "" : listed > 0 ? " (not found, but it is in the folder)" : " (not found, folder not listed)");
        return VS_ERROR;
    }
    int r = VS_OK;
    if (buf) {
        u64 size = 0;
        u32 got = 0;
        Result r1 = FSFILE_GetSize(fh, &size), r2 = 0;
        if (R_FAILED(r1)) r = VS_ERROR;
        else if (size != VMU_SIZE) r = VS_BADSIZE;
        else if (R_FAILED(r2 = FSFILE_Read(fh, &got, 0, buf, VMU_SIZE)) || got != VMU_SIZE) r = VS_ERROR;
        if (r != VS_OK)
            hwlog_printf("vmu: reading %s: size rc %08lX size %llu read rc %08lX got %lu\n", name, (unsigned long)r1,
                         (unsigned long long)size, (unsigned long)r2, (unsigned long)got);
    }
    FSFILE_Close(fh);
    return r;
}

static int sd_write_name(const char *name, const u8 *img) {
    if (!g_arch_open) return 0;
    char p[64];
    FS_Path fp = sd_path(name, p, sizeof p);
    Handle fh;
    u32 w = 0;
    Result rd = FSUSER_DeleteFile(g_arch, fp); /* a stale copy: start from an empty file (no preallocation) */
    if (R_FAILED(rd) && !fs_notfound(rd)) {
        hwlog_printf("vmu: cannot replace %s: delete rc %08lX\n", name, (unsigned long)rd);
        return 0;
    }
    Result ro = FSUSER_OpenFile(&fh, g_arch, fp, FS_OPEN_WRITE | FS_OPEN_CREATE, 0);
    if (R_FAILED(ro)) {
        hwlog_printf("vmu: cannot create %s: rc %08lX\n", name, (unsigned long)ro);
        return 0;
    }
    Result rc = FSFILE_Write(fh, &w, 0, img, VMU_SIZE, FS_WRITE_FLUSH);
    Result rc2 = FSFILE_Close(fh);
    int ok = R_SUCCEEDED(rc) && R_SUCCEEDED(rc2) && w == VMU_SIZE;
    if (!ok)
        hwlog_printf("vmu: writing %s failed: write rc %08lX close rc %08lX bytes %lu\n", name, (unsigned long)rc,
                     (unsigned long)rc2, (unsigned long)w);
    return ok;
}

static int io_read(int f, u8 *buf) { return sd_read_name(k_names[f], buf); }
static int io_write(int f, const u8 *img) { return sd_write_name(k_names[f], img); }
static int io_commit(void) {
    char pb[64], pt[64];
    Result rd = FSUSER_DeleteFile(g_arch, sd_path(k_names[VS_BIN], pb, sizeof pb));
    if (R_FAILED(rd) && !fs_notfound(rd)) {
        hwlog_printf("vmu: cannot delete %s: rc %08lX\n", k_names[VS_BIN], (unsigned long)rd);
        return 0;
    }
    Result rr = FSUSER_RenameFile(g_arch, sd_path(k_names[VS_TMP], pt, sizeof pt), g_arch, sd_path(k_names[VS_BIN], pb, sizeof pb));
    if (R_FAILED(rr)) {
        hwlog_printf("vmu: cannot rename %s to %s: rc %08lX\n", k_names[VS_TMP], k_names[VS_BIN], (unsigned long)rr);
        return 0;
    }
    return 1;
}
/* the copy before the first skip (vmu_store_copy): `to` deleted if there, then `from` renamed to it */
static int io_move(int from, int to) {
    char pf[64], pt[64];
    Result rd = FSUSER_DeleteFile(g_arch, sd_path(k_names[to], pt, sizeof pt));
    if (R_FAILED(rd) && !fs_notfound(rd)) {
        hwlog_printf("vmu: cannot delete %s: rc %08lX\n", k_names[to], (unsigned long)rd);
        return 0;
    }
    Result rr = FSUSER_RenameFile(g_arch, sd_path(k_names[from], pf, sizeof pf), g_arch, sd_path(k_names[to], pt, sizeof pt));
    if (R_FAILED(rr)) {
        hwlog_printf("vmu: cannot rename %s to %s: rc %08lX\n", k_names[from], k_names[to], (unsigned long)rr);
        return 0;
    }
    return 1;
}
static const char *io_name(int f) { return k_names[f]; }
static void io_log(int alert, const char *msg) {
    if (!alert) { hwlog_printf("vmu: %s\n", msg); return; }
    if (!g_reason[0]) snprintf(g_reason, sizeof g_reason, "%s", msg);
    dc_log("vmu: WARNING: %s\n", msg); /* the log; in the test builds also the boot console */
}
static const VmuStoreIo g_io = {io_read, io_write, io_commit, io_name, io_log, io_move};

const char *vmu_sd_reason(void) { return g_reason; }

int vmu_sd_boot(const VmuSdBoot *b) {
    if (!g_arch_open) {
        g_arch_rc = FSUSER_OpenArchive(&g_arch, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""));
        g_arch_open = R_SUCCEEDED(g_arch_rc);
    }
    g_mode = b->mode;
    g_off = 0;
    g_reason[0] = 0;
    int from_file = 0, tell = 0;
    char why[200];
    if (b->mode == VMU_SD_REPLAY) {
        if (!b->rep_line || b->rep_kind == VMU_LOG_NONE) {
            vmu_plug(0);
            snprintf(why, sizeof why, b->rep_line ? "none, as in the recorded session" : "none (log from before VMU support)");
        } else if (b->rep_kind == VMU_LOG_FRESH || b->rep_hash == vmu_fresh_hash()) {
            vmu_set_image(NULL);
            vmu_plug(1);
            snprintf(why, sizeof why, "blank card, as in the recorded session; not saved");
        } else {
            u8 *buf = (u8 *)malloc(VMU_SIZE);
            int r = buf ? sd_read_name("replay_vmu.bin", buf) : VS_ERROR;
            u32 h = r == VS_OK ? vmu_hash_of(buf) : 0;
            if (r == VS_OK && h == b->rep_hash) {
                vmu_set_image(buf);
                from_file = 1;
                snprintf(why, sizeof why, "replay_vmu.bin (the recorded session's card), not saved");
            } else {
                vmu_set_image(NULL);
                snprintf(why, sizeof why, "blank card (no matching replay_vmu.bin), not saved");
                char m[200];
                if (r == VS_OK)
                    snprintf(m, sizeof m, "replay_vmu.bin (%08lX) is not the card the recorded session started from (%08lX):"
                             " replaying with a blank card, it diverges", (unsigned long)h, (unsigned long)b->rep_hash);
                else
                    snprintf(m, sizeof m, "the recorded session started from saved data (%08lX): copy its log_vmu.bin as"
                             " replay_vmu.bin, or the replay diverges", (unsigned long)b->rep_hash);
                io_log(1, m);
            }
            vmu_plug(1);
            free(buf);
        }
    } else if (b->mode == VMU_SD_BENCH || b->mode == VMU_SD_NOCARD) {
        vmu_plug(0);
        snprintf(why, sizeof why, "%s",
                 b->mode == VMU_SD_BENCH ? "none (benchmark build without replay.txt)" : "none (config card=0)");
    } else if (!g_arch_open) {
        vmu_plug(0);
        g_off = 1;
        tell = 1;
        char m[120];
        snprintf(m, sizeof m, "the SD card cannot be opened (rc %08lX): no memory card, NOTHING IS SAVED", (unsigned long)g_arch_rc);
        io_log(1, m);
        snprintf(why, sizeof why, "none (SD card not accessible)");
    } else {
        static const char *const what[] = {"vmu_a1.bin", "new vmu_a1.bin (blank card)", "vmu_a1.bin recovered from vmu_a1.tmp",
                                           "none (vmu_a1.bin unusable)"};
        int r = vmu_store_open(&g_io, 1);
        from_file = r != VS_OPEN_UNUSABLE;
        tell = !vmu_store_rw();
        snprintf(why, sizeof why, "%s%s", what[r], from_file && !vmu_store_rw() ? ", NOT saved" : "");
    }
    char line[96];
    vmu_log_line(line, sizeof line, from_file);
    hwlog_write(line, (u32)strlen(line));
    hwlog_printf("vmu: source %s, %lu block writes so far\n", why, (unsigned long)vmu_writes());
    /* A recording whose card holds saved data: keep its boot image with this session's log (log_vmu.bin pairs
     * with the play log.txt for replays). */
    if ((b->hwtest || b->record) && vmu_plugged() && vmu_hash() != vmu_fresh_hash()) {
        int ok = b->hwtest ? hwlog_put_file("vmu.bin", vmu_image(), VMU_SIZE, NULL, 0) : sd_write_name("log_vmu.bin", vmu_image());
        hwlog_printf("vmu: boot image copied to %s: %s\n", b->hwtest ? "vmu.bin" : "log_vmu.bin", ok ? "ok" : "FAILED");
    }
    return tell;
}

static int on_main_thread(void) {
    u32 tid = 0;
    svcGetThreadId(&tid, CUR_THREAD_HANDLE);
    return !g_main_tid || tid == g_main_tid;
}

static int g_frozen; /* vmu_sd_freeze: the card file is not written any more this session */
/* vmu_sd_freeze came while the game was still writing a save: the file closes once that save has ended (one write
 * attempt, vmu_store_close_step), FREEZE_WAIT_MAX frames at most */
static int g_freeze_wait;
static u32 g_freeze_at;
#define FREEZE_WAIT_MAX 600u /* frames from the first warp (the longest real save, a garden's: about 300) */
static void freeze_now(u32 frame);
static int close_step(u32 frame);

void vmu_sd_frame(u32 frame) {
    if (g_frozen) return;
    if (!vmu_store_rw()) {
        if (g_freeze_wait) freeze_now(frame); /* (saving went off meanwhile: nothing more is written anyway) */
        return;
    }
    u64 t0 = svcGetSystemTick();
    if (vmu_store_frame(frame)) {
        u64 dt = svcGetSystemTick() - t0;
        g_hw_excl += dt;
        hwlog_printf("vmu: frame %lu write took %.1f ms\n", (unsigned long)frame, dt / TICKS_PER_MS);
    }
    if (g_freeze_wait && close_step(frame) != VS_CLOSE_WAIT) freeze_now(frame);
}

void vmu_sd_flush(u32 frame, int suspend, int exiting) {
    if (g_frozen || !vmu_store_rw()) return;
    /* libctru 2.x runs every APT hook, sleep included, on the calling main
     * thread, inside aptMainLoop or an applet launch (main.c apt_cb), so this
     * runs between frames. The guard stays as a defence: from another thread
     * the image could change under the write; the main thread then writes
     * after waking up (the quiet rule) or at exit. */
    if (!on_main_thread()) {
        hwlog_printf("vmu: frame %lu flush skipped (not on the main thread)\n", (unsigned long)frame);
        return;
    }
    u64 t0 = svcGetSystemTick();
    if (vmu_store_flush(frame, exiting)) {
        u64 dt = svcGetSystemTick() - t0;
        if (!suspend) g_hw_excl += dt; /* a suspend's whole interval is left out already (g_apt_excl) */
        hwlog_printf("vmu: frame %lu write (%s) took %.1f ms\n", (unsigned long)frame, exiting ? "exit" : suspend ? "suspend" : "flush",
                     dt / TICKS_PER_MS);
    }
}

/* The first warp may come at any moment, also while the game is writing a save of the player's own (his Quit's NOW
 * SAVING, a garden's exit): that save is still his, from before the warp, so the file stays open while it is being
 * written (not finished, block writes less than 30 frames apart) and closes as soon as it has ended. The rules are the
 * store's (vmu_store.h vmu_store_close_step): that save is written only when it ends with its FAT block (one ended by
 * the quiet rule may be cut short and is not written); a save that had ended before the warp gets exactly one write
 * attempt; a failed attempt is not retried (a retry left open would also write a save the game starts later: the
 * warp's story start). The machine gives no upgrade before the file is closed (playwarp.c, warp_set_file_open).
 * The order the store's rules assume: in a field, the freeze (data_boundary) before this field's vmu_sd_frame. */
static int close_step(u32 frame) {
    u64 t0 = svcGetSystemTick();
    int r = vmu_store_close_step(frame, g_freeze_at, FREEZE_WAIT_MAX);
    if (r == VS_CLOSE_WROTE) {
        u64 dt = svcGetSystemTick() - t0;
        g_hw_excl += dt;
        hwlog_printf("vmu: frame %lu write (close) took %.1f ms\n", (unsigned long)frame, dt / TICKS_PER_MS);
    }
    return r;
}

void vmu_sd_freeze(u32 frame) {
    if (g_frozen || g_freeze_wait || g_mode != VMU_SD_PLAY) return;
    if (!vmu_store_rw()) { freeze_now(frame); return; }
    g_freeze_at = frame;
    if (close_step(frame) == VS_CLOSE_WAIT) {
        g_freeze_wait = 1;
        hwlog_printf("vmu: frame %lu first warp while the game is saving: the save file closes once that save has "
                     "ended\n", (unsigned long)frame);
        return;
    }
    freeze_now(frame);
}

static void freeze_now(u32 frame) {
    g_freeze_wait = 0;
    g_frozen = 1;
    hwlog_printf("vmu: frame %lu first warp: the save file is not written again this session (card image hash %08lX now);"
                 " the game's saves stay in memory until the app closes\n", (unsigned long)frame,
                 (unsigned long)vmu_hash());
    hwlog_flush();
}

int vmu_sd_closed(void) {
    return g_frozen || g_mode == VMU_SD_NOCARD || g_mode == VMU_SD_BENCH || g_mode == VMU_SD_REPLAY;
}
int vmu_sd_frozen(void) { return g_frozen; }

int vmu_sd_skip_copy(u32 frame) {
    if (vmu_sd_closed() || g_mode != VMU_SD_PLAY) return 1; /* a temporary save, no card: nothing to keep */
    if (!on_main_thread()) return 0;
    u64 t0 = svcGetSystemTick();
    int r = vmu_store_copy(frame);
    if (r == VS_COPY_DONE) {
        u64 dt = svcGetSystemTick() - t0;
        if (dt > TICKS_PER_MS) { /* a copy made now (a done one costs nothing) */
            g_hw_excl += dt;
            hwlog_printf("vmu: frame %lu copy before the first skip took %.1f ms\n", (unsigned long)frame, dt / TICKS_PER_MS);
        }
    }
    return r != VS_COPY_FAILED;
}

const char *vmu_sd_badge(void) {
    if (g_mode == VMU_SD_NOCARD) return "NO SAVE"; /* card=0 stays visible all session (a leftover test config) */
    if (g_mode != VMU_SD_PLAY) return "";
    /* after the first warp nothing shows (the Menu's first page says it); a last write that failed at the
     * freeze stays SAVE ERR for the session (nothing retries it) */
    int st = g_off ? VS_ST_OFF : vmu_store_status();
    return st == VS_ST_OFF ? "NO SAVE" : st == VS_ST_RETRY ? "SAVE ERR" : "";
}

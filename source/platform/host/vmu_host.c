/* Host runner: the VMU and its file (rules: core/hw/vmu_store.h).
 *
 * The host runner has no live input (every run is batch input), so a card
 * file is opt-in: no run depends on files left behind by earlier runs.
 *
 *   SA_VMU unset   no VMU (the controller's slots are empty), unless the
 *                  SA_REPLAY log names one ("vmu: a1 fresh|file hash H"):
 *                  then a blank card, never written. A log of a session that
 *                  started from saved data (hash other than the blank card's
 *                  92CE07CE) only replays exactly with SA_VMU=<copy of that
 *                  session's image> (a warning says so).
 *   SA_VMU=path    that file (missing: a blank card, created by the first
 *                  save). Written back, except in the deterministic modes
 *                  (SA_REPLAY, SA_STATELOG, SA_FRAMELOG), where it is
 *                  read-only unless SA_VMU_RW=1, so a replay never changes
 *                  the card it started from.
 *   SA_VMU=fresh   a blank card, never written.
 *   SA_VMU=none    no VMU.
 *   SA_VMU_RO=1    never write SA_VMU's file.
 *   SA_VMU_RW=1    write it back even in a deterministic mode.
 *   SA_VMU_LOG=1   log the Maple traffic to the VMU.
 *   SA_VMU_PLUG_AT=N  test switch: insert the VMU after frame N (hot plug).
 *   SA_VMU_FAULT=a,b  test switch: file faults for the failure-path tests:
 *                  bak_short  the first backup write stores 60,000 bytes and
 *                             fails (an SD card full part way)
 *                  bak_bad    the first backup write stores a damaged image
 *                             and reports success
 *                  tmp_bad    the same for the first temporary-file write
 *                  tmp_cut=N  the Nth temporary-file write stores 50,000
 *                             bytes, then the runner exits (power cut, code 3)
 *                  commit2    replace as the 3DS does: delete, then rename
 *                  rename_fail=N  with commit2: the first N renames fail
 *                             after the delete
 *
 * Files next to SA_VMU's path: <path>.tmp (written and committed first,
 * then MoveFileEx replaces <path> in one step) and the backup <name>.bak
 * (<path> with .bin replaced by .bak, else <path>.bak). */
#include "core/hw/vmu.h"
#include "core/hw/vmu_store.h"
#include "core/types.h"
#include "host_env.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <io.h>
__declspec(dllimport) int __stdcall MoveFileExA(const char *from, const char *to, unsigned long flags);
__declspec(dllimport) unsigned long __stdcall GetFileAttributesA(const char *path);
__declspec(dllimport) unsigned long __stdcall GetLastError(void);
#define MOVEFILE_REPLACE_EXISTING 0x1
#define MOVEFILE_WRITE_THROUGH 0x8
#define W32_INVALID_FILE_ATTRIBUTES 0xFFFFFFFFu
#define W32_ERROR_FILE_NOT_FOUND 2u
#else
#include <sys/stat.h>
#endif

static char g_paths[VS_NFILES][520];
static int g_from_file;
static u32 g_plug_at, g_frame;
static const char *g_fault; /* SA_VMU_FAULT */
static int g_fault_writes[VS_NFILES], g_fault_renames;

/* 1 exists, 0 certainly does not exist, -1 cannot tell. Only "file not
 * found" counts as missing: a missing folder, a locked file, no access, a
 * network error are not. */
static int host_exists(const char *p) {
#ifdef _WIN32
    if (GetFileAttributesA(p) != W32_INVALID_FILE_ATTRIBUTES) return 1;
    unsigned long e = GetLastError();
    if (e == W32_ERROR_FILE_NOT_FOUND) return 0;
    printf("vmu: cannot check %s (Windows error %lu)\n", p, e);
    return -1;
#else
    struct stat st;
    if (stat(p, &st) == 0) return 1;
    if (errno == ENOENT) return 0;
    printf("vmu: cannot check %s (%s)\n", p, strerror(errno));
    return -1;
#endif
}

static int host_read(int f, u8 *buf) {
    const char *p = g_paths[f];
    int ex = host_exists(p);
    if (ex == 0) return VS_MISSING;
    if (ex < 0) return VS_ERROR;
    if (!buf) return VS_OK;
    FILE *fp = fopen(p, "rb");
    if (!fp) {
        printf("vmu: cannot open %s (%s)\n", p, strerror(errno));
        return VS_ERROR;
    }
    size_t n = fread(buf, 1, VMU_SIZE, fp);
    int extra = !ferror(fp) && fgetc(fp) != EOF;
    int err = ferror(fp);
    fclose(fp);
    if (err) {
        printf("vmu: cannot read %s\n", p);
        return VS_ERROR;
    }
    return n == VMU_SIZE && !extra ? VS_OK : VS_BADSIZE;
}

/* SA_VMU_FAULT: 0 when the fault is not listed, else its =N value (1 without one). */
static int fault_n(const char *name) {
    size_t n = strlen(name);
    for (const char *p = g_fault; p && (p = strstr(p, name)) != NULL; p += n)
        if ((p == g_fault || p[-1] == ',') && (p[n] == 0 || p[n] == ',' || p[n] == '='))
            return p[n] == '=' ? atoi(p + n + 1) : 1;
    return 0;
}

/* An injected fault for this write of file f: -1 none, else the result to report. */
static int fault_write(int f, const char *p, const u8 *img) {
    int n = ++g_fault_writes[f];
    int cut = f == VS_TMP && fault_n("tmp_cut") == n;
    int part = f == VS_BAK && n == 1 && fault_n("bak_short");
    int bad = n == 1 && ((f == VS_BAK && fault_n("bak_bad")) || (f == VS_TMP && fault_n("tmp_bad")));
    if (!cut && !part && !bad) return -1;
    FILE *fp = fopen(p, "wb");
    if (fp) {
        if (bad) {
            fwrite(img, 1, VMU_SIZE - 1, fp);
            fputc(img[VMU_SIZE - 1] ^ 0xFF, fp);
        } else fwrite(img, 1, cut ? 50000 : 60000, fp);
        fclose(fp);
    }
    printf("vmu: FAULT: %s %s\n",
           cut ? "power cut while writing" : part ? "short write, reported as failed:" : "damaged write, reported as done:", p);
    fflush(stdout);
    if (cut) _Exit(3);
    return bad;
}

static int host_write(int f, const u8 *img) {
    const char *p = g_paths[f];
    int fr = g_fault ? fault_write(f, p, img) : -1;
    if (fr >= 0) return fr;
    FILE *fp = fopen(p, "wb");
    if (!fp) {
        printf("vmu: cannot write %s (%s)\n", p, strerror(errno));
        return 0;
    }
    int ok = fwrite(img, 1, VMU_SIZE, fp) == VMU_SIZE && fflush(fp) == 0;
#ifdef _WIN32
    ok = ok && _commit(_fileno(fp)) == 0;
#endif
    ok &= fclose(fp) == 0;
    if (!ok) {
        printf("vmu: writing %s failed\n", p);
        if (f == VS_TMP) remove(p);
    }
    return ok;
}

static int host_commit(void) {
    if (fault_n("commit2")) { /* the 3DS io_commit: delete, then rename */
        if (remove(g_paths[VS_BIN]) != 0 && errno != ENOENT) {
            printf("vmu: cannot delete %s (%s)\n", g_paths[VS_BIN], strerror(errno));
            return 0;
        }
        if (g_fault_renames++ < fault_n("rename_fail")) {
            printf("vmu: FAULT: renaming %s fails after the delete\n", g_paths[VS_TMP]);
            return 0;
        }
        int ok = rename(g_paths[VS_TMP], g_paths[VS_BIN]) == 0;
        if (!ok) printf("vmu: cannot rename %s (%s)\n", g_paths[VS_TMP], strerror(errno));
        return ok;
    }
#ifdef _WIN32
    int ok = MoveFileExA(g_paths[VS_TMP], g_paths[VS_BIN], MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
    if (!ok) printf("vmu: cannot replace %s (Windows error %lu)\n", g_paths[VS_BIN], GetLastError());
#else
    int ok = rename(g_paths[VS_TMP], g_paths[VS_BIN]) == 0;
    if (!ok) printf("vmu: cannot replace %s (%s)\n", g_paths[VS_BIN], strerror(errno));
#endif
    return ok;
}

static const char *host_name(int f) { return g_paths[f]; }
static void host_log(int alert, const char *msg) {
    printf("vmu: %s%s\n", alert ? "WARNING: " : "", msg);
    fflush(stdout); /* tests follow the log while the runner runs */
}

static const VmuStoreIo g_io = {host_read, host_write, host_commit, host_name, host_log, NULL}; /* no copies */

/* The "vmu:" line of a replay log, if any. */
static int replay_vmu_line(const char *replay, int *kind, u32 *hash) {
    FILE *f = fopen(replay, "r");
    if (!f) return 0;
    char line[256];
    int found = 0;
    while (!found && fgets(line, sizeof line, f)) found = vmu_parse_log_line(line, kind, hash);
    fclose(f);
    return found;
}

static void set_paths(const char *path) {
    snprintf(g_paths[VS_BIN], sizeof g_paths[0], "%s", path);
    snprintf(g_paths[VS_TMP], sizeof g_paths[0], "%s.tmp", path);
    size_t n = strlen(path);
    if (n > 4 && !strcmp(path + n - 4, ".bin")) snprintf(g_paths[VS_BAK], sizeof g_paths[0], "%.*s.bak", (int)(n - 4), path);
    else snprintf(g_paths[VS_BAK], sizeof g_paths[0], "%s.bak", path);
}

void host_vmu_boot(const char *replay) {
    const char *env = getenv("SA_VMU");
    int determ = replay || env_on("SA_STATELOG") || getenv("SA_FRAMELOG");
    int rep_line = 0, rep_kind = VMU_LOG_NONE;
    u32 rep_hash = 0;
    if (replay) rep_line = replay_vmu_line(replay, &rep_kind, &rep_hash);
    g_vmu_log = env_on("SA_VMU_LOG");
    g_fault = getenv("SA_VMU_FAULT");
    g_from_file = 0;
    char why[200];
    if (env && !strcmp(env, "none")) {
        vmu_plug(0);
        snprintf(why, sizeof why, "SA_VMU=none");
    } else if (env && !strcmp(env, "fresh")) {
        vmu_set_image(NULL);
        vmu_plug(1);
        snprintf(why, sizeof why, "SA_VMU=fresh, not saved");
    } else if (env) {
        set_paths(env);
        int ro = env_on("SA_VMU_RO"), rw = !ro && (!determ || env_on("SA_VMU_RW"));
        int r = vmu_store_open(&g_io, rw);
        static const char *const what[] = {"loaded", "new file", "recovered from .tmp", "unusable"};
        g_from_file = r != VS_OPEN_UNUSABLE;
        if (!g_from_file) snprintf(why, sizeof why, "%s unusable: no VMU, never written", env);
        else
            snprintf(why, sizeof why, "%s %s, %s", env, what[r],
                     vmu_store_rw() ? "saved back"
                     : ro           ? "read-only (SA_VMU_RO)"
                     : rw           ? "read-only (see the warning)"
                                    : "read-only in a deterministic mode (SA_VMU_RW=1 writes)");
    } else if (replay && rep_line && rep_kind != VMU_LOG_NONE) {
        vmu_set_image(NULL);
        vmu_plug(1);
        snprintf(why, sizeof why, "blank card: the replay log has one; not saved");
    } else if (replay) {
        vmu_plug(0);
        snprintf(why, sizeof why, rep_line ? "none, as the replay log says" : "none: replay log from before VMU support");
    } else {
        vmu_plug(0);
        snprintf(why, sizeof why, "none (SA_VMU=path|fresh plugs one)");
    }

    char line[96];
    vmu_log_line(line, sizeof line, g_from_file);
    line[strcspn(line, "\n")] = 0;
    printf("%s (%s)\n", line, why);
    if (replay && rep_line && (rep_kind != VMU_LOG_NONE) != vmu_plugged())
        printf("vmu: WARNING: the replayed session had %s VMU; expect a divergence\n", rep_kind != VMU_LOG_NONE ? "a" : "no");
    else if (replay && rep_line && vmu_plugged() && rep_hash != vmu_hash())
        printf("vmu: WARNING: the replayed session started from VMU data with hash %08lX, this run from %08lX; the replay"
               " diverges once the game reads it (SA_VMU=<copy of that session's VMU image>)\n",
               (unsigned long)rep_hash, (unsigned long)vmu_hash());
    else if (replay && !rep_line && vmu_plugged())
        printf("vmu: WARNING: the replay log is from before VMU support (recorded without a VMU); expect a divergence\n");
    /* Test switch: insert the VMU only after frame N (hot plug), e.g. to let a
     * session recorded without one run unchanged up to there. */
    if (getenv("SA_VMU_PLUG_AT") && vmu_plugged()) {
        g_plug_at = (u32)strtoul(getenv("SA_VMU_PLUG_AT"), NULL, 0);
        vmu_plug(0);
        printf("vmu: unplugged until frame %u (SA_VMU_PLUG_AT)\n", g_plug_at);
    }
}

/* The boot "vmu:" line for SA_FRAMELOG's log.txt (as the 3DS log has it). */
void host_vmu_log_line(FILE *f) {
    char line[96];
    vmu_log_line(line, sizeof line, g_from_file);
    fputs(line, f);
}

void host_vmu_frame(u32 frame) {
    g_frame = frame;
    if (g_plug_at && frame == g_plug_at) {
        vmu_plug(1);
        printf("vmu: plugged in after frame %u\n", frame);
    }
    vmu_store_frame(frame);
}

void host_vmu_exit(void) {
    vmu_store_flush(g_frame, 1);
    /* with the clock reads: the VMU clock follows the AICA RTC (vmu.h) */
    if (vmu_plugged())
        printf("vmu: end, %u block writes, hash %08lX, %u clock reads\n", vmu_writes(), (unsigned long)vmu_hash(),
               vmu_clock_reads());
}

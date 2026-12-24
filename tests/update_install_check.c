/* Check of Update now's install step and its hold rule (source/platform/3ds/update.c), run on the PC: host only, no
 * game data, Windows hosts (it runs the worker and the page on two real threads with the Windows thread calls).
 *
 * update_install_frag.inc is cut out of update.c unchanged by tests/update/install_extract.py (tests/run.sh makes it
 * in build/tests/): sd_free, ix_install, ix_hold, ix_log_failed, update_install_view, update_install_stop,
 * update_install_exit. Everything they call from the 3DS (AM, FS, APT, the clock) is a model here; the SHA-256, the match and the pages are the real
 * update_dl.c. A worker thread runs the check's last reads (a model: B and the exit are looked at before each read,
 * as ix_verify does) and then ix_install, and ends as ix_fn ends; the main thread runs the page loop as
 * warpmenu_install_page does. Each scenario plants one event at a fixed place (a byte changed between the check and
 * the install, a short read, the installer refusing, a HOME visit past the end of the check, the app closing during
 * a piece, the last piece or the commit, or once the page has shown a failure, B in the check's last read, a page text
 * that does not fit, a card that does not say how much of it is free: the install goes on) and checks what the installer
 * was given and what state HOME and sleep are in; 2,000 random runs check the rules that always hold:
 * no installer call while HOME or sleep is not held, the hold given back at every end, the page never left while the
 * worker runs without B, the reason of a failure in the log exactly once, the committed bytes always the signed file (the second hash over the bytes fed to the
 * installer), every import cancelled or finished exactly once, the file deleted only after an install, a wrong title
 * or a failed second hash, and the second hash's log flag set exactly when the fed bytes matched.
 * install_extract.py --mutant NAME takes one of the repairs out again; tests/run.sh builds six such copies and each
 * must fail (the check's own control that it sees the repairs). It proves the logic of these functions against the
 * model, not the console's installer. (First written by the confirmation of the update-install round, 2026-12-08.)
 * usage: update_install_check [RANDOM_RUNS]   (default 2000). Exit code: 1 if any check failed. */
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "update_core.h"
#include "update_dl.h"

typedef uint8_t u8;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int32_t Result;
typedef u32 Handle;
#define R_FAILED(r) ((r) < 0)
#define R_SUCCEEDED(r) ((r) >= 0)

/* ---- the scenarios ---- */
enum {
    S_GOOD, S_OVERWRITE, S_FLIP, S_FLIP_LAST, S_SHORT_READ, S_READ_ERR, S_WRITE_ERR, S_START_FAIL, S_FINISH_FAIL,
    S_TITLE, S_SPACE, S_SPACE_UNKNOWN, S_HOME_3S, S_HOME_CLOSE, S_CLOSE_MID, S_CLOSE_LAST, S_CLOSE_COMMIT, S_B_LAST, S_NOFIT,
    S_FAIL_HOME, S_FAIL_HOME_CLOSE, S_FAIL_SEEN_CLOSE,
    S_RANDOM, S_COUNT
};
static const char *const k_sname[S_COUNT] = {
    "good", "overwrite key", "one bit differs in the install's read", "the last byte differs in the install's read",
    "a short read", "a read error", "the installer refuses a piece", "the installer does not start",
    "the installer's finish fails", "another title's file", "no space for the installer", "the card does not say how much is free",
    "a HOME visit 3 s past the end of the check", "closed from HOME while the install waits",
    "the app closes while a piece is written", "the app closes while the last piece is written",
    "the app closes during the installer's commit (5 s)", "B during the check's last read",
    "a page text that does not fit", "a failure while the HOME Menu is open",
    "a failure while the HOME Menu is open, closed there", "a failure on the page, the game closed after it", "random"};

#define FSIZE (4u * 256u * 1024u + 77777u)
#define NPIECE 5
#define VERIFY_READS 4
static u8 g_good[FSIZE], g_written[FSIZE];
static int g_sc;

/* random scenario's plan */
static struct {
    int ev_place;  /* 0 none, 1 before the install, 2 in the hold wait, 3 at piece ev_piece, 4 in the commit */
    int ev_kind;   /* 1 HOME press (back after ev_len sleeps), 2 HOME press then closed, 3 the app closes, 4 B */
    int ev_piece, ev_len;
    int flip, fail_kind, fail_piece; /* fail_kind: 0 none, 1 short read, 2 read error, 3 write error, 4 start, 5 finish */
} R;

/* ---- shared state of the model ---- */
static volatile LONG64 g_vclock = 1000000000LL; /* ns */
static volatile LONG apt_close, home_press, home_return, home_close, in_home, want_b, nofit;
static volatile LONG home_allowed = 1, sleep_allowed = 1;
static volatile LONG am_inits, am_exits, fh_opens, fh_closes, starts, overwrites, cancels, finishes, committed, writes;
static volatile LONG unheld_calls, cia_removed, removed_while_open, home_rejected, worker_sleeps, wrong_bytes;
static volatile LONG import_open, cancel_without_import, opened;
static _Thread_local int t_worker;

static u64 vnow(void) { return (u64)InterlockedAdd64(&g_vclock, 0); }
static void svcSleepThread(long long ns);
static u64 svcGetSystemTick(void) { return vnow(); }
static u32 ms_since(u64 t0) { return (u32)((vnow() - t0) / 1000000ull); }
static LONG fail_lines, close_lines, fail_after_close; /* the reason's line, the close's (main thread only) */
static void hwlog_printf(const char *f, ...) {
    if (!strncmp(f, "update: install failed: ", 24)) fail_lines++, fail_after_close += close_lines;
    if (!strncmp(f, "update: install: the app closes ", 32)) close_lines++;
}
static void hwlog_flush(void) {}

/* ---- update.c's own state, as there ---- */
#define UPD_TID 0x000400000FF35E00ULL
#define IX_PIECE (256u * 1024u)
#define IX_EXIT_WAIT_MS 60000u
#define IX_ERR_SHORT 0xF0000015u
#define IX_ERR_FED 0xF0000016u
static struct { int update_install_overwrite; } g_cfg;
static UpdFile g_ix_file;
static int g_ix_started, g_ix_running, g_ix_state;
static u32 g_ix_done;
static int g_ix_cancel, g_ix_exit, g_ix_hold_req, g_ix_hold_ack;
static u32 g_ix_err;
static long g_ix_http;
static int g_ix_curl, g_ix_take = -1, g_ix_hops;
static u32 g_ix_resumed;
static char g_ix_host[64];
static int g_ix_host_refused, g_ix_fed_ok, g_ix_begun;
static u64 g_ix_need, g_ix_t0, g_ix_cancel_t;
static int g_ix_logged = -1, g_ix_held, g_ix_fed_logged;
static bool g_ix_home_was, g_ix_sleep_was;
static int ix_get(int *p) { return __atomic_load_n(p, __ATOMIC_ACQUIRE); }
static void ix_set(int *p, int v) { __atomic_store_n(p, v, __ATOMIC_RELEASE); }
static void ix_progress(u64 done) { __atomic_store_n(&g_ix_done, (u32)done, __ATOMIC_RELAXED); }
/* the stages' times for the log line (update.c, as there) */
enum { IXS_PREP, IXS_NET, IXS_REHASH, IXS_DOWNLOAD, IXS_VERIFY, IXS_INSTALL, IXS_FINISH, IXS_COUNT };
static const char *const k_ixs_name[IXS_COUNT] = {"prepare", "network start", "hash of the kept part", "download",
                                                  "check", "install", "finish"};
static u32 g_ixs_ms[IXS_COUNT];
static u64 g_ixs_bytes[IXS_COUNT];
static int g_ix_stages_logged, g_ix_tries;
static void ix_log_requests(void) {} /* the download's lines and what it keeps: tests/update_download_check.c */
static void ix_remember(void) {}
static void ix_stage(int s, u64 t, u64 bytes) {
    g_ixs_ms[s] += ms_since(t);
    g_ixs_bytes[s] += bytes;
}
static void ix_args(UpdTextArgs *a) {
    memset(a, 0, sizeof *a);
    a->newer.p[1] = 3, a->newer.p[2] = 1, a->installed.p[1] = 3;
    a->total = g_ix_file.size;
    a->done = __atomic_load_n(&g_ix_done, __ATOMIC_RELAXED);
    a->need = g_ix_need;
    a->err = g_ix_err;
}

/* ---- APT ---- */
static bool aptIsHomeAllowed(void) { return home_allowed != 0; }
static bool aptIsSleepAllowed(void) { return sleep_allowed != 0; }
static void aptSetHomeAllowed(bool b) { InterlockedExchange(&home_allowed, b); }
static void aptSetSleepAllowed(bool b) { InterlockedExchange(&sleep_allowed, b); }

/* ---- FS and AM ---- */
#define ARCHIVE_SDMC 9
#define PATH_EMPTY 1
#define PATH_ASCII 3
#define FS_OPEN_READ 1
#define MEDIATYPE_SD 1
#define fsMakePath(t, p) (p)
#define H_FILE 0x1001u
#define H_CIA 0x2002u
typedef struct AM_TitleInfo { u64 titleID; u64 size; } AM_TitleInfo;

static void held_check(void) {
    if (home_allowed || sleep_allowed) InterlockedIncrement(&unheld_calls);
}
static void wait_exit_seen(void) { /* the app closes now; go on once the main thread has said so */
    InterlockedExchange(&apt_close, 1);
    while (!ix_get(&g_ix_exit)) SwitchToThread();
}
static Result amInit(void) { InterlockedIncrement(&am_inits); return 0; }
static void amExit(void) { InterlockedIncrement(&am_exits); }
static Result FSUSER_OpenFileDirectly(Handle *h, int arch, const char *ap, const char *fp, int fl, int at) {
    (void)arch, (void)ap, (void)fl, (void)at;
    if (strncmp(fp, "/3ds/sarecomp/update/sarecomp3ds-", 33)) return -1;
    *h = H_FILE;
    InterlockedIncrement(&fh_opens);
    return 0;
}
static Result FSFILE_Close(Handle h) {
    if (h == H_FILE) InterlockedIncrement(&fh_closes);
    return 0;
}
static Result AM_GetCiaFileInfo(int mt, AM_TitleInfo *ti, Handle h) {
    (void)mt, (void)h;
    ti->titleID = g_sc == S_TITLE || g_sc == S_FAIL_HOME || g_sc == S_FAIL_HOME_CLOSE || g_sc == S_FAIL_SEEN_CLOSE
                      ? 0x000400000FF35D00ULL : UPD_TID;
    return 0;
}
static Result AM_GetCiaRequiredSpace(u64 *req, int mt, Handle h) {
    (void)mt, (void)h;
    *req = FSIZE;
    return 0;
}
#define SYSTEM_MEDIATYPE_SD 1
typedef struct { u32 sectorSize, clusterSize, totalClusters, freeClusters; } FS_ArchiveResource;
static Result FSUSER_GetArchiveResource(FS_ArchiveResource *r, int mt) {
    (void)mt;
    if (g_sc == S_SPACE_UNKNOWN) return (Result)0xC8804478;
    r->sectorSize = 512, r->clusterSize = 32768, r->totalClusters = 1u << 20;
    r->freeClusters = g_sc == S_SPACE ? FSIZE / 32768 : 32768;
    return 0;
}
static void rnd_event(int place, int piece);
static Result am_start(Handle *ch, int ow) {
    held_check();
    InterlockedIncrement(&starts);
    if (ow) InterlockedIncrement(&overwrites);
    if (g_sc == S_START_FAIL || (g_sc == S_RANDOM && R.fail_kind == 4)) return (Result)0xC8A04015;
    *ch = H_CIA;
    InterlockedIncrement(&opened);
    InterlockedExchange(&import_open, 1);
    memset(g_written, 0, sizeof g_written);
    return 0;
}
static Result AM_StartCiaInstall(int mt, Handle *ch) { (void)mt; return am_start(ch, 0); }
static Result AM_StartCiaInstallOverwrite(Handle *ch, int mt) { (void)mt; return am_start(ch, 1); }
static Result AM_CancelCIAInstall(Handle ch) {
    if (ch != H_CIA || !InterlockedExchange(&import_open, 0)) InterlockedIncrement(&cancel_without_import);
    InterlockedIncrement(&cancels);
    return 0;
}
static Result FSFILE_Read(Handle h, u32 *rd, u64 off, void *buf, u32 want) {
    int piece = (int)(off / IX_PIECE);
    if (h != H_FILE || off + want > FSIZE) return -1;
    if (g_sc == S_READ_ERR && piece == 1) return (Result)0xC8804478;
    if (g_sc == S_RANDOM && R.fail_kind == 2 && piece == R.fail_piece) return (Result)0xC8804478;
    memcpy(buf, g_good + off, want);
    *rd = want;
    if ((g_sc == S_SHORT_READ && piece == 1) || (g_sc == S_RANDOM && R.fail_kind == 1 && piece == R.fail_piece)) *rd = want - 1;
    if (g_sc == S_FLIP && piece == 2) ((u8 *)buf)[1234] ^= 0x10;
    if (g_sc == S_FLIP_LAST && piece == NPIECE - 1) ((u8 *)buf)[want - 1] ^= 0x01;
    if (g_sc == S_RANDOM && R.flip && piece == R.fail_piece) ((u8 *)buf)[want / 2] ^= 0x80;
    return 0;
}
static Result FSFILE_Write(Handle h, u32 *wr, u64 off, const void *buf, u32 n, u32 flags) {
    (void)flags;
    int piece = (int)(off / IX_PIECE);
    if (h != H_CIA || !import_open || off + n > FSIZE) return -1;
    held_check();
    InterlockedIncrement(&writes);
    if ((g_sc == S_WRITE_ERR && piece == 3) || (g_sc == S_RANDOM && R.fail_kind == 3 && piece == R.fail_piece))
        return (Result)0xD8E0806A;
    memcpy(g_written + off, buf, n);
    *wr = n;
    if (g_sc == S_CLOSE_MID && piece == 2) wait_exit_seen();
    if (g_sc == S_CLOSE_LAST && piece == NPIECE - 1) wait_exit_seen();
    if (g_sc == S_NOFIT) Sleep(2); /* slow, so that the page turns many times during the install */
    if (g_sc == S_RANDOM) rnd_event(3, piece);
    return 0;
}
static Result AM_FinishCiaInstall(Handle ch) {
    if (ch != H_CIA || !InterlockedExchange(&import_open, 0)) InterlockedIncrement(&cancel_without_import);
    held_check();
    InterlockedIncrement(&finishes);
    if (g_sc == S_FINISH_FAIL || (g_sc == S_RANDOM && R.fail_kind == 5)) return (Result)0xC8A04015;
    if (memcmp(g_written, g_good, FSIZE)) InterlockedIncrement(&wrong_bytes); /* committed what was not the signed file */
    if (g_sc == S_RANDOM && R.ev_kind != 3) rnd_event(4, 0);
    if (g_sc == S_CLOSE_COMMIT || (g_sc == S_RANDOM && R.ev_place == 4 && R.ev_kind == 3)) {
        wait_exit_seen();
        u64 t0 = vnow();
        DWORD r0 = GetTickCount();
        while (vnow() < t0 + 5000000000ull && GetTickCount() - r0 < 1500) SwitchToThread(); /* a 5 s commit */
    }
    InterlockedExchange(&committed, 1);
    return 0;
}
static int ix_remove(const char *p) {
    if (!upd_dl_write_path_ok(UPD_FL_NORMAL, p)) return -1;
    if (fh_opens != fh_closes) InterlockedIncrement(&removed_while_open);
    InterlockedIncrement(&cia_removed);
    return 0;
}

static volatile LONG main_sleeps;
static void svcSleepThread(long long ns) {
    InterlockedAdd64(&g_vclock, ns);
    if (!t_worker && (InterlockedIncrement(&main_sleeps) & 63) == 0) Sleep(1);
    if (t_worker) {
        LONG n = InterlockedIncrement(&worker_sleeps);
        if ((g_sc == S_HOME_3S || g_sc == S_HOME_CLOSE) && n == 300) InterlockedExchange(&home_return, 1);
        if (g_sc == S_RANDOM) rnd_event(2, (int)n);
    }
    SwitchToThread();
}

/* a page text that does not fit: update_install_view's fallback */
static int my_inst_view(UpdInst s, const UpdTextArgs *a, UpdInstView *v) {
    if (nofit) {
        memset(v, 0, sizeof *v);
        return -1;
    }
    return upd_inst_view(s, a, v);
}
#define upd_inst_view my_inst_view
#include "update_install_frag.inc"
#undef upd_inst_view

/* ---- the random scenario's events (worker side: they only raise flags the main thread's model reads) ---- */
static volatile LONG rnd_done;
static void rnd_event(int place, int piece) {
    if (R.ev_place != place || rnd_done) return;
    if (place == 3 && piece != R.ev_piece) return;
    if (place == 2 && piece != 1) return;
    InterlockedExchange(&rnd_done, 1);
    switch (R.ev_kind) {
    case 1: case 2: InterlockedExchange(&home_close, R.ev_kind == 2); InterlockedExchange(&home_press, 1); break;
    case 3: InterlockedExchange(&apt_close, 1); break;
    case 4: InterlockedExchange(&want_b, 1); break;
    }
}

/* ---- the worker: the check's last reads (a model), then ix_install, then ix_fn's end ---- */
static char g_cia[UPD_DL_FILE_PATH_MAX];
static u8 *g_buf;
static DWORD WINAPI worker(void *arg) {
    (void)arg;
    t_worker = 1;
    int st = UPI_STOPPED;
    for (int i = 0; i < VERIFY_READS; i++) {
        if (ix_get(&g_ix_cancel) || ix_get(&g_ix_exit)) goto end;
        SwitchToThread();
    }
    /* after the last look at B and the exit, before the install */
    if (g_sc == S_B_LAST) {
        InterlockedExchange(&want_b, 1);
        while (!ix_get(&g_ix_cancel)) SwitchToThread();
    }
    if (g_sc == S_HOME_3S || g_sc == S_HOME_CLOSE || g_sc == S_FAIL_HOME || g_sc == S_FAIL_HOME_CLOSE) {
        InterlockedExchange(&home_close, g_sc == S_HOME_CLOSE || g_sc == S_FAIL_HOME_CLOSE);
        InterlockedExchange(&home_press, 1);
        while (!in_home) SwitchToThread();
    }
    if (g_sc == S_RANDOM) rnd_event(1, 0);
    st = ix_install(g_cia, (char *)g_buf);
end:
    ix_set(&g_ix_hold_req, 0);
    ix_set(&g_ix_state, st);
    ix_set(&g_ix_running, 0);
    InterlockedExchange(&home_return, 1); /* whoever is in the HOME Menu comes back in the end */
    return 0;
}

/* ---- the main thread: aptMainLoop and the page loop of warpmenu_install_page ---- */
static LONG row_while_running, row_while_held, turns, running_at_exit_return = -1, home_visits;
static LONG promises, install_pages; /* pages after the installer began: that the game is as it was; the installer's */
static int apt_main_loop(void) {
    if (apt_close) return 0;
    if (home_press) {
        if (home_allowed) { /* the HOME Menu: this thread is away, the worker goes on */
            home_visits++;
            InterlockedExchange(&in_home, 1);
            if (g_sc == S_RANDOM) { /* back after a while of real time, whatever the worker does */
                DWORD r0 = GetTickCount();
                while (!home_return && GetTickCount() - r0 < (DWORD)R.ev_len) SwitchToThread();
            } else
                while (!home_return) SwitchToThread();
            InterlockedExchange(&in_home, 0);
            InterlockedExchange(&home_press, 0);
            if (home_close) return 0;
        } else {
            InterlockedIncrement(&home_rejected);
            InterlockedExchange(&home_press, 0);
        }
    }
    return 1;
}
static int page_loop(void) {
    int ret, shown = 0, armed = 0;
    static UpdInstView v;
    for (;;) {
        if (!apt_main_loop()) {
            update_install_exit();
            running_at_exit_return = ix_get(&g_ix_running);
            ret = 2;
            break;
        }
        update_install_view(&v);
        if (starts && v.row) {
            promises += strstr(v.body, "as before") || strstr(v.body, "othing was installed");
            install_pages += strstr(v.body, "installer stopped (error ") != NULL;
        }
        if (g_sc == S_FAIL_SEEN_CLOSE && fail_lines) InterlockedExchange(&apt_close, 1); /* the page has shown it */
        int cancelled = g_ix_cancel_t != 0;
        if (!v.row) armed = shown = 0;
        else if (!armed && shown >= 3) armed = 1;
        if (v.row && armed) { /* A, as soon as it counts: the page is left */
            if (!cancelled && ix_get(&g_ix_running)) row_while_running++; /* left with the worker busy and no B */
            if (g_ix_held) row_while_held++;                             /* left with HOME and sleep held */
            ret = v.closes ? 3 : 1;
            break;
        }
        if (v.b_stops && want_b) {
            update_install_stop();
            InterlockedExchange(&want_b, 0);
        }
        if (v.row && shown < 3) shown++;
        turns++;
        SwitchToThread();
    }
    return ret;
}

typedef struct Out {
    int st, ret, hang;
    LONG starts, cancels, finishes, committed, removed, unheld, held_end, home_end, sleep_end, row_run, row_held;
    LONG fed_ok, fed_logged, fail_lines, close_lines, fail_after_close;
    LONG run_exit, wrong, opens, closes, inits, exits, rm_open, cancel_noimp, overwrites, visits, rejected, opened;
    LONG promises, install_pages;
} Out;

static Out run(int sc) {
    Out o;
    memset(&o, 0, sizeof o);
    g_sc = sc;
    g_vclock = 1000000000LL;
    apt_close = home_press = home_return = home_close = in_home = want_b = 0;
    nofit = sc == S_NOFIT;
    home_allowed = sleep_allowed = 1;
    am_inits = am_exits = fh_opens = fh_closes = starts = overwrites = cancels = finishes = committed = writes = 0;
    unheld_calls = cia_removed = removed_while_open = home_rejected = worker_sleeps = wrong_bytes = 0;
    import_open = cancel_without_import = opened = 0;
    rnd_done = 0;
    fail_lines = close_lines = fail_after_close = 0;
    row_while_running = row_while_held = turns = home_visits = promises = install_pages = 0;
    running_at_exit_return = -1;
    /* update_install_begin's resets, and its start of the worker */
    g_cfg.update_install_overwrite = sc == S_OVERWRITE;
    g_ix_cancel = g_ix_exit = g_ix_hold_req = g_ix_hold_ack = 0;
    g_ix_err = 0;
    g_ix_need = 0;
    g_ix_cancel_t = 0;
    g_ix_logged = -1;
    g_ix_held = 0;
    g_ix_fed_ok = g_ix_fed_logged = g_ix_begun = 0;
    g_ix_done = 0;
    g_ix_t0 = svcGetSystemTick();
    ix_set(&g_ix_state, UPI_VERIFY);
    ix_set(&g_ix_running, 1);
    g_ix_started = 1;
    HANDLE th = CreateThread(NULL, 0, worker, NULL, 0, NULL);
    o.ret = page_loop();
    if (WaitForSingleObject(th, 10000) != WAIT_OBJECT_0) {
        o.hang = 1;
        TerminateThread(th, 1);
    }
    CloseHandle(th);
    o.st = ix_get(&g_ix_state);
    o.starts = starts, o.cancels = cancels, o.finishes = finishes, o.committed = committed, o.removed = cia_removed;
    o.unheld = unheld_calls, o.held_end = g_ix_held, o.home_end = home_allowed, o.sleep_end = sleep_allowed;
    o.row_run = row_while_running, o.row_held = row_while_held, o.run_exit = running_at_exit_return;
    o.wrong = wrong_bytes, o.opens = fh_opens, o.closes = fh_closes, o.inits = am_inits, o.exits = am_exits;
    o.rm_open = removed_while_open, o.cancel_noimp = cancel_without_import, o.overwrites = overwrites;
    o.visits = home_visits, o.rejected = home_rejected, o.opened = opened;
    o.fed_ok = ix_get(&g_ix_fed_ok), o.fed_logged = g_ix_fed_logged;
    o.fail_lines = fail_lines, o.close_lines = close_lines, o.fail_after_close = fail_after_close;
    o.promises = promises, o.install_pages = install_pages;
    return o;
}

static int g_fail;
#define CHECK(c, ...) \
    do { \
        if (!(c)) { \
            g_fail++; \
            printf("  FAIL: "); \
            printf(__VA_ARGS__); \
            printf("\n"); \
        } \
    } while (0)

/* what holds after every run, whatever happened */
static void always(const char *n, const Out *o) {
    CHECK(!o->hang, "%s: the worker did not end", n);
    CHECK(o->unheld == 0, "%s: %ld installer calls while HOME or sleep was not held", n, o->unheld);
    CHECK(!o->held_end && o->home_end && o->sleep_end, "%s: HOME or sleep still held at the end (held %ld home %ld sleep %ld)",
          n, o->held_end, o->home_end, o->sleep_end);
    CHECK(o->row_run == 0, "%s: the page was left while the worker ran and no B was pressed", n);
    CHECK(o->row_held == 0, "%s: the page was left while HOME and sleep were held", n);
    CHECK(o->wrong == 0, "%s: the installer committed bytes that are not the signed file", n);
    CHECK(o->opens == o->closes && o->inits == o->exits, "%s: handles (file %ld/%ld, am %ld/%ld)", n, o->opens, o->closes,
          o->inits, o->exits);
    CHECK(o->rm_open == 0, "%s: the file deleted while its handle was open", n);
    CHECK(o->cancel_noimp == 0, "%s: a cancel or finish without an open import", n);
    CHECK(o->starts <= 1 && o->finishes <= 1, "%s: starts %ld finishes %ld", n, o->starts, o->finishes);
    CHECK((o->st == UPI_DONE) == (o->committed != 0), "%s: state %s, committed %ld", n, upd_inst_name((UpdInst)o->st), o->committed);
    CHECK(!o->removed || o->st == UPI_DONE || o->st == UPI_F_BADFILE || o->st == UPI_F_TITLE,
          "%s: the file deleted in state %s", n, upd_inst_name((UpdInst)o->st));
    /* the second hash's log flag: set when every piece was fed and matched, so before every finish and never with a
     * file refused as bad; and the main thread logged it once it saw it (update_install_view), unless the app closed */
    CHECK(!o->finishes || o->fed_ok, "%s: a finish without the second hash's flag", n);
    CHECK(!(o->fed_ok && o->st == UPI_F_BADFILE), "%s: the second hash's flag with a bad file", n);
    CHECK(!o->fed_ok || o->fed_logged || o->ret == 2, "%s: the second hash's match was not logged", n);
    /* the reason of a failure: in the log once, whether the page saw the state or the game was closed first (then before
     * the close's own line); none without a failure */
    CHECK(o->fail_lines == (o->st >= UPI_F_OFFLINE), "%s: state %s, the reason logged %ld times", n,
          upd_inst_name((UpdInst)o->st), o->fail_lines);
    CHECK(o->close_lines == (o->ret == 2) && !o->fail_after_close, "%s: the close logged %ld times (the page left %d), the "
          "reason after it %ld times", n, o->close_lines, o->ret, o->fail_after_close);
    /* once the installer has begun, no page says that the installed game is as it was; a failure has the installer's page */
    CHECK(!o->promises, "%s: %ld pages promise the installed game after the installer began", n, o->promises);
    CHECK(!o->starts || o->st <= UPI_STOPPED || o->ret != 1 || o->install_pages, "%s: state %s without the installer's page", n,
          upd_inst_name((UpdInst)o->st));
    CHECK(o->cancels + o->finishes == o->opened, "%s: imports opened %ld, cancelled %ld, finished %ld", n, o->opened,
          o->cancels, o->finishes);
}

int main(int argc, char **argv) {
    int rounds = argc > 1 ? atoi(argv[1]) : 2000;
    g_buf = malloc(IX_PIECE);
    srand(12345);
    for (u32 i = 0; i < FSIZE; i++) g_good[i] = (u8)(rand() >> 3);
    UpdSha256 s;
    upd_sha256_init(&s);
    upd_sha256_add(&s, g_good, FSIZE);
    upd_sha256_end(&s, g_ix_file.sha);
    g_ix_file.ok = 1;
    g_ix_file.size = FSIZE;
    upd_dl_file_path(UPD_FL_NORMAL, g_ix_file.sha, ".cia", g_cia, sizeof g_cia);

    static const struct { int sc, st, starts, cancels, finishes, removed, ret; } want[] = {
        {S_GOOD, UPI_DONE, 1, 0, 1, 1, 3},
        {S_OVERWRITE, UPI_DONE, 1, 0, 1, 1, 3},
        {S_FLIP, UPI_F_BADFILE, 1, 1, 0, 1, 1},
        {S_FLIP_LAST, UPI_F_BADFILE, 1, 1, 0, 1, 1},
        {S_SHORT_READ, UPI_F_SD, 1, 1, 0, 0, 1},
        {S_READ_ERR, UPI_F_SD, 1, 1, 0, 0, 1},
        {S_WRITE_ERR, UPI_F_INSTALL, 1, 1, 0, 0, 1},
        {S_START_FAIL, UPI_F_INSTALL, 1, 0, 0, 0, 1},
        {S_FINISH_FAIL, UPI_F_INSTALL, 1, 0, 1, 0, 1},
        {S_TITLE, UPI_F_TITLE, 0, 0, 0, 1, 1},
        {S_SPACE, UPI_F_SPACE, 0, 0, 0, 0, 1},
        {S_SPACE_UNKNOWN, UPI_DONE, 1, 0, 1, 1, 3},
        {S_HOME_3S, UPI_DONE, 1, 0, 1, 1, 3},
        {S_HOME_CLOSE, UPI_STOPPED, 0, 0, 0, 0, 2},
        {S_CLOSE_MID, UPI_STOPPED, 1, 1, 0, 0, 2},
        {S_CLOSE_LAST, UPI_STOPPED, 1, 1, 0, 0, 2},
        {S_CLOSE_COMMIT, UPI_DONE, 1, 0, 1, 1, 2},
        {S_NOFIT, UPI_DONE, 1, 0, 1, 1, 1},
        {S_FAIL_HOME, UPI_F_TITLE, 0, 0, 0, 1, 1},
        {S_FAIL_HOME_CLOSE, UPI_F_TITLE, 0, 0, 0, 1, 2},
        {S_FAIL_SEEN_CLOSE, UPI_F_TITLE, 0, 0, 0, 1, 2},
    };
    for (size_t i = 0; i < sizeof want / sizeof want[0]; i++) {
        const char *n = k_sname[want[i].sc];
        Out o = run(want[i].sc);
        always(n, &o);
        CHECK(o.st == want[i].st && o.starts == want[i].starts && o.cancels == want[i].cancels &&
                  o.finishes == want[i].finishes && o.removed == want[i].removed && o.ret == want[i].ret,
              "%s: state %s (want %s), starts %ld, cancels %ld, finishes %ld, file deleted %ld, page left %d", n,
              upd_inst_name((UpdInst)o.st), upd_inst_name((UpdInst)want[i].st), o.starts, o.cancels, o.finishes, o.removed, o.ret);
        if (want[i].sc == S_OVERWRITE) CHECK(o.overwrites == 1, "%s: the overwrite call was not used", n);
        if (want[i].sc == S_GOOD) CHECK(o.overwrites == 0, "%s: the overwrite call was used", n);
        if (want[i].sc == S_HOME_3S || want[i].sc == S_HOME_CLOSE || want[i].sc == S_FAIL_HOME || want[i].sc == S_FAIL_HOME_CLOSE)
            CHECK(o.visits == 1, "%s: HOME visits %ld", n, o.visits);
        if (want[i].sc == S_CLOSE_COMMIT || want[i].sc == S_CLOSE_MID || want[i].sc == S_CLOSE_LAST || want[i].sc == S_HOME_CLOSE)
            CHECK(o.run_exit == 0, "%s: the exit returned while the worker still ran", n);
        printf("%-52s %-9s starts %ld cancels %ld finishes %ld deleted %ld left %d\n", n, upd_inst_name((UpdInst)o.st), o.starts,
               o.cancels, o.finishes, o.removed, o.ret);
    }
    /* B during the check's last read: a race by its nature (the page may give the hold in the instant between the
     * worker's request and its first look); counted */
    int stopped = 0, went = 0;
    for (int i = 0; i < 400; i++) {
        Out o = run(S_B_LAST);
        always(k_sname[S_B_LAST], &o);
        if (o.st == UPI_STOPPED && !o.starts) stopped++;
        else if (o.st == UPI_DONE) went++;
        else CHECK(0, "B at the last read: state %s starts %ld", upd_inst_name((UpdInst)o.st), o.starts);
    }
    CHECK(stopped >= 360, "B during the check's last read stopped %d of 400 (the install went on %d times)", stopped, went);
    printf("%-52s stopped %d of 400, the install went on %d times\n", k_sname[S_B_LAST], stopped, went);

    /* random: one event and one fault at random places; only the rules that always hold are checked */
    int done = 0, stoppedr = 0, failed = 0, visits = 0, rej = 0;
    for (int i = 0; i < rounds; i++) {
        R.ev_place = rand() % 5;
        R.ev_kind = 1 + rand() % 4;
        R.ev_piece = rand() % NPIECE;
        R.ev_len = rand() % 4;
        R.flip = rand() % 6 == 0;
        R.fail_kind = rand() % 3 ? 0 : 1 + rand() % 5;
        R.fail_piece = rand() % NPIECE;
        char n[96];
        snprintf(n, sizeof n, "random %d (event %d at %d/%d, flip %d, fault %d at %d)", i, R.ev_kind, R.ev_place, R.ev_piece, R.flip,
                 R.fail_kind, R.fail_piece);
        Out o = run(S_RANDOM);
        always(n, &o);
        if (R.flip) CHECK(o.st != UPI_DONE, "%s: installed a file with a changed byte", n);
        done += o.st == UPI_DONE, stoppedr += o.st == UPI_STOPPED, failed += o.st > UPI_STOPPED;
        visits += o.visits, rej += o.rejected;
    }
    printf("random: %d runs: %d installed, %d stopped, %d failed; %d HOME visits, %d HOME presses rejected\n", rounds, done,
           stoppedr, failed, visits, rej);
    printf(g_fail ? "harness: %d FAILED\n" : "harness: OK\n", g_fail);
    return g_fail != 0;
}

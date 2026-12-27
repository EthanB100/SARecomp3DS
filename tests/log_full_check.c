/* Check of the session log with an SD card that takes nothing: full, or locked (source/platform/3ds/hwlog.c, whole down to its
 * boot probe; main.c's log_takes, cut out by tests/cut_functions.py). Host only, no game data.
 *
 * The console is a model on a clock of its own: the game's thread logs a few lines a field and asks for a flush as main.c's
 * loop does; the writer thread sleeps until a signal or for a second, as writer_fn does, and a write to the card takes time.
 * In a session that is no recording (config log=1):
 *   - the game never stands still for the log, whether the card fills up, is locked or takes long to say so;
 *   - the card is asked about once a second while it takes nothing, not in every field, with the writer thread and without;
 *   - what waits for room in the log (START, "Keep game speed", main.c's log_takes) goes on;
 *   - with room again the log goes on: whole lines in their order, none missing but those counted as dropped.
 * In a recording the old rule holds: a line is waited for (2 s at most), and what a replay repeats waits for room.
 * A card that is only slow: nothing is dropped, in both.
 * tests/run.sh also builds copies without a part of it; each must fail.
 * usage: log_full     Exit code: 1 if any check failed. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HWLOG_SIM
#include "hwlog_frag.c" /* hwlog.c down to "Boot probe" */
#include "log_takes_frag.inc"

#define MS (SYSCLOCK_ARM11 / 1000u)
#define FIELD (SYSCLOCK_ARM11 / 60u)

/* ---- the rest of the app ---- */
HwConfig g_cfg;
int g_is_emu, g_is_new3ds = 1;
u64 g_prof_exact;
volatile u32 g_emu_where;
void hw_crash_install(int slot) { (void)slot; }
int g_aica_rt, g_aica_threaded;
void aica_sync_slow(void) {}

/* ---- the clock and the two threads ---- */
static u64 g_t;
static int g_in_writer, g_threaded, g_wr_signal;
static u64 g_wr_until, g_wr_slept; /* the writer: busy with the card until; asleep since */
static u32 g_card_ms = 30;         /* how long a write takes */
static u32 g_next_ms;              /* the next one alone (0: as the others) */
static u32 g_refusals;             /* writes to log.txt that brought nothing */
static u64 g_said_no;              /* the time of the last write, if it was one of them */
static u32 g_gap_ms;               /* the shortest time from such a write to the next one */
static u64 g_room = ~0ull;         /* bytes the card still takes */
static int g_locked;
static char g_file[8u << 20];      /* log.txt */
static u64 g_size;

static void writer(void) { /* writer_fn, as far as the clock has come */
    if (!g_threaded || g_t < g_wr_until) return;
    if (g_wr_slept && !g_wr_signal && g_t - g_wr_slept < SYSCLOCK_ARM11) return;
    g_wr_signal = 0;
    g_wr_slept = 0;
    g_in_writer = 1;
    while (g_t >= g_wr_until)
        if (!hwlog_sim_step()) { g_wr_slept = g_wr_until > g_t ? g_wr_until : g_t; break; }
    g_in_writer = 0;
}
static void run_to(u64 t) {
    while (g_t < t) {
        g_t += t - g_t < MS / 4 ? t - g_t : MS / 4;
        writer();
    }
}
u64 svcGetSystemTick(void) { return g_t; }
void svcSleepThread(s64 ns) { run_to(g_t + (u64)ns * MS / 1000000u); }
s32 svcGetProcessorID(void) { return g_in_writer; }
Result svcGetThreadId(u32 *id, Handle h) { (void)h; *id = 7u + (u32)g_in_writer; return 0; }
Result svcGetThreadPriority(s32 *prio, Handle h) { (void)h; *prio = 0x30; return 0; }
Result APT_GetAppCpuTimeLimit(u32 *pct) { *pct = 25; return 0; }
Result APT_SetAppCpuTimeLimit(u32 pct) { (void)pct; return 0; }
void LightLock_Init(LightLock *l) { l->held = 0; }
void LightLock_Lock(LightLock *l) { if (l->held) { printf("log_full: FAIL: a lock is taken twice\n"); exit(1); } l->held = 1; }
int LightLock_TryLock(LightLock *l) { if (l->held) return 1; l->held = 1; return 0; }
void LightLock_Unlock(LightLock *l) { l->held = 0; }
void LightEvent_Init(LightEvent *e, int type) { (void)type; e->state = 0; }
void LightEvent_Signal(LightEvent *e) { (void)e; g_wr_signal = 1; }
int LightEvent_WaitTimeout(LightEvent *e, s64 ns) { (void)e; (void)ns; return 0; }
Thread threadCreate(void (*fn)(void *), void *arg, size_t stack, int prio, int core, bool detached) {
    (void)fn; (void)arg; (void)stack; (void)prio; (void)core; (void)detached;
    return NULL;
}
Result threadJoin(Thread t, u64 ns) { /* the writer after g_wr_quit: what was asked for before, then it returns */
    (void)t;
    const u64 end = g_t + ns * MS / 1000000u;
    if (g_t < g_wr_until) g_t = g_wr_until;
    g_in_writer = 1;
    while (hwlog_sim_step()) if (g_t < g_wr_until) g_t = g_wr_until;
    g_in_writer = 0;
    return g_t > end ? -1 : 0;
}
void threadFree(Thread t) { (void)t; }

/* ---- the card ---- */
Result FSUSER_OpenArchive(FS_Archive *a, int id, FS_Path p) { (void)id; (void)p; *a = 1; return 0; }
Result FSUSER_OpenFile(Handle *h, FS_Archive a, FS_Path p, u32 flags, u32 attributes) {
    (void)a; (void)attributes;
    if (g_locked && (flags & FS_OPEN_WRITE)) return -1;
    *h = strstr(p.text, "/log.txt") ? 5 : 6;
    return 0;
}
Result FSUSER_DeleteFile(FS_Archive a, FS_Path p) { (void)a; (void)p; return 0; }
Result FSUSER_RenameFile(FS_Archive a, FS_Path p, FS_Archive b, FS_Path q) { (void)a; (void)p; (void)b; (void)q; return 0; }
Result FSUSER_CreateDirectory(FS_Archive a, FS_Path p, u32 at) { (void)a; (void)p; (void)at; return 0; }
Result FSUSER_OpenDirectory(Handle *h, FS_Archive a, FS_Path p) { (void)h; (void)a; (void)p; return -1; }
Result FSDIR_Read(Handle h, u32 *got, u32 n, FS_DirectoryEntry *e) { (void)h; (void)n; (void)e; *got = 0; return -1; }
Result FSDIR_Close(Handle h) { (void)h; return 0; }
Result FSFILE_Read(Handle h, u32 *got, u64 off, void *p, u32 n) { (void)h; (void)off; (void)p; (void)n; *got = 0; return -1; }
Result FSFILE_GetSize(Handle h, u64 *size) { (void)h; *size = 0; return 0; }
Result FSFILE_SetSize(Handle h, u64 size) { if (h == 5) g_size = size; return 0; }
Result FSFILE_Close(Handle h) { (void)h; return 0; }
Result FSFILE_Write(Handle h, u32 *wrote, u64 off, const void *p, u32 n, u32 flags) {
    (void)flags;
    const u32 take = n <= g_room ? n : (u32)g_room;
    const u64 end = g_t + (u64)(g_next_ms ? g_next_ms : g_card_ms) * MS;
    g_next_ms = 0;
    if (g_in_writer) g_wr_until = end; else run_to(end); /* the game's own thread stands meanwhile */
    *wrote = 0;
    if (h != 5) return 0;
    if (g_said_no && (g_t - g_said_no) / MS < g_gap_ms) g_gap_ms = (u32)((g_t - g_said_no) / MS);
    g_said_no = take ? 0 : g_t;
    if (off > g_size || off + take > sizeof g_file) { printf("log_full: FAIL: a hole in log.txt\n"); exit(1); }
    memcpy(g_file + off, p, take);
    if (off + take > g_size) g_size = off + take;
    if (g_room != ~0ull) g_room -= take;
    if (!take) g_refusals++;
    *wrote = take;
    return take < n ? -1 : 0;
}

/* ---- a session ---- */
static int g_fail;
static const char *g_what;
#define CHECK(c, ...) do { if (!(c)) { g_fail++; printf("FAIL %s: ", g_what); printf(__VA_ARGS__); printf("\n"); } } while (0)
typedef struct { u32 stood_ms, stood_sum_ms, gap_ms, no_room, lines, drops, exit_ms; } Seen; /* longest stop, all; the shortest time between two tries */
enum { FULL = 1, FREED = 2, LOCKED = 4, SLOW = 8, NO_THREAD = 16, RECORD = 32, SLOW_NO = 64 };

static Seen session(const char *what, int k) {
    Seen s;
    memset(&s, 0, sizeof s);
    g_what = what;
    /* a new start of the app */
    memset(&g_cfg, 0, sizeof g_cfg);
    g_cfg.log = 1; g_cfg.record = (k & RECORD) != 0; g_cfg.flush_s = 1; g_cfg.log_thread = !(k & NO_THREAD);
    memset(&g_flog, 0, sizeof g_flog); memset(&g_b, 0, sizeof g_b); memset(g_file, 0, sizeof g_file);
    g_loglen = g_csvlen = g_act = 0; g_logbuf = g_logmem; g_logcap = LOG_CAP; g_csvbuf = g_csvmem; g_csvcap = CSV_CAP;
    g_async = 0; g_wr_th = NULL; g_wr_quit = g_wr_stuck = 0; g_req_seq = g_take_seq = g_done_seq = 0;
    g_log_live = g_log_off = 0; g_status_due = 0; g_log_drops = 0; g_write_fail = g_write_fail_logged = 0; g_write_lost = 0;
    g_size = 0; g_room = ~0ull; g_locked = (k & LOCKED) != 0; g_card_ms = 30; g_next_ms = 0; g_refusals = 0; g_said_no = 0; g_gap_ms = 99999;
    g_threaded = g_wr_signal = 0; g_wr_until = g_wr_slept = 0; g_in_writer = 0;
    g_t += SYSCLOCK_ARM11;
    hwlog_open();
    if (!(k & NO_THREAD)) {
        hwlog_sim_async(1);
        if (g_async) { g_wr_th = (Thread)(void *)&g_threaded; g_threaded = 1; g_wr_slept = g_t; }
    }
    u64 l_flush = g_t;
    u32 made = 0;
    for (u32 f = 0; f < 60 * 60; f++) {
        if (f == 600 && (k & FULL)) g_room = 5000;     /* full in the middle of a write */
        if (f == 600 && (k & SLOW_NO)) g_card_ms = 900; /* and it takes long to say so */
        if (f == 2400 && (k & FREED)) g_room = ~0ull;
        if (f % 900 == 899 && (k & SLOW)) g_next_ms = 1300;
        const u64 t0 = g_t;
        const int refused = g_refusals != 0;
        for (int i = 0; i < 4; i++, made++) hwlog_printf("line %07u of the session's log, as long as the usual ones are: %08x\n", made, made * 2654435761u);
        if (g_t - l_flush >= (u64)g_cfg.flush_s * SYSCLOCK_ARM11 || hwlog_wants_flush()) { hwlog_flush(); l_flush = g_t; } /* main.c's loop */
        s.no_room += !log_takes(512) + !log_takes(1024);
        const u32 stood = (u32)((g_t - t0) / MS);
        if (refused || (k & LOCKED)) {
            if (stood > s.stood_ms) s.stood_ms = stood;
            s.stood_sum_ms += stood;
        }
        if (g_t < t0 + FIELD) run_to(t0 + FIELD);
    }
    s.drops = g_log_drops;
    s.gap_ms = g_gap_ms; /* (at the exit it is asked once more, whenever that is) */
    const u64 t0 = g_t;
    hwlog_close();
    s.exit_ms = (u32)((g_t - t0) / MS);
    /* log.txt: whole lines, in order; the last one made is there unless the card stayed full */
    u32 next = 0, missing = 0;
    for (const char *p = g_file; *p;) {
        const char *e = strchr(p, '\n');
        if (!e) { CHECK((k & FULL) && !(k & FREED), "log.txt ends in half a line"); break; }
        if (!strncmp(p, "line ", 5)) {
            const u32 n = (u32)strtoul(p + 5, NULL, 10);
            char want[128];
            snprintf(want, sizeof want, "line %07u of the session's log, as long as the usual ones are: %08x\n", n, n * 2654435761u);
            if (strncmp(p, want, strlen(want)) || n < next) { CHECK(0, "log.txt is damaged at line %u", next); break; }
            missing += n - next;
            next = n + 1;
            s.lines++;
        } else if (strncmp(p, "flush: ", 7)) { CHECK(0, "log.txt has a piece of a line: %.40s", p); break; }
        p = e + 1;
    }
    if (!(k & (FULL | LOCKED)) || (k & FREED)) {
        CHECK(next == made, "the last lines are missing: %u of %u", next, made);
        CHECK(missing <= s.drops, "%u lines missing, %u counted as dropped", missing, s.drops);
    }
    printf("%-46s longest stop %4u ms (%5u in all), %5u ms from try to try at least, no room %4u times, %5u of %u lines on the card, %5u dropped, exit %u ms\n",
           what, s.stood_ms, s.stood_sum_ms, s.gap_ms, s.no_room, s.lines, made, s.drops, s.exit_ms);
    return s;
}

int main(void) {
    static const struct { const char *name; int k; } k_play[] = {
        {"full", FULL}, {"full, then room again", FULL | FREED}, {"full, slow to say so", FULL | FREED | SLOW_NO}, {"locked", LOCKED},
        {"no writer thread, full", FULL | NO_THREAD}, {"no writer thread, full, then room again", FULL | FREED | NO_THREAD}};
    for (int i = 0; i < (int)(sizeof k_play / sizeof k_play[0]); i++) {
        const int k = k_play[i].k;
        const Seen s = session(k_play[i].name, k);
        /* (one write of the card: without the thread the game's own thread makes the one try a second, and a card that has room
         * again is waited for as in any session) */
        const u32 most = k & SLOW_NO ? 905 : k & (NO_THREAD | FREED) ? 35 : 1;
        CHECK(s.stood_ms <= most, "the game stood still for %u ms", s.stood_ms);
        if (k & NO_THREAD) CHECK(s.stood_sum_ms <= 60 * 35, "the game stood still for %u ms of 60 s", s.stood_sum_ms);
        CHECK(s.gap_ms >= 990, "the card was asked again after %u ms", s.gap_ms);
        CHECK(!s.no_room, "START and \"Keep game speed\" wait for the log (%u times)", s.no_room);
        CHECK(s.exit_ms <= 200 + 4 * (k & SLOW_NO ? 900 : 0), "the exit took %u ms", s.exit_ms);
        if (!(k & LOCKED)) CHECK(s.drops && s.lines, "the card was never full");
        if (k & FREED) CHECK(s.lines > 4 * 60 * 25, "the log did not go on: %u lines", s.lines);
    }
    const Seen r = session("a recording, full", FULL | RECORD);
    CHECK(r.stood_ms >= 1900 && r.stood_ms <= 2100, "a recording waited %u ms for its lines, not 2 s", r.stood_ms);
    CHECK(r.no_room > 1000, "a recording goes on without room in its log");
    CHECK(r.gap_ms >= 990, "the card was asked again after %u ms", r.gap_ms);
    for (int rec = 0; rec < 2; rec++) {
        const Seen s = session(rec ? "a recording, a card that is slow now and then" : "a card that is slow now and then", SLOW | (rec ? RECORD : 0));
        CHECK(!s.drops && !g_write_fail, "%u lines dropped", s.drops);
        CHECK(!s.no_room, "no room %u times", s.no_room);
    }
    printf("log_full: %s: a full or locked card: the game never stands for its log, one try a second, START goes on, the log goes on with room again; "
           "a recording keeps its rule; %d checks failed\n", g_fail ? "FAIL" : "OK", g_fail);
    return g_fail != 0;
}

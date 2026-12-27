/* Check of when the update check writes update.txt (source/platform/3ds/update.c), run on the PC: host only, no game
 * data. A write to the SD card in the middle of play holds the game for some milliseconds, so an answer that comes in
 * play, or while the Menu is open, is only logged and kept; the next pause or the exit writes it (update_pause).
 *
 * update_state_frag.inc is cut out of update.c unchanged by tests/cut_functions.py: the file's reading and writing,
 * the worker's answer taken over (take), its log lines and notes, update_poll (once a field) and update_pause. The
 * worker, the clock and the log are models here; the texts, the versions and the file's lines are the real
 * update_core.c. The file is a real one in build/tests, and every opening of it for writing is counted.
 * Each answer (a newer version, the same one, one kept a day ago, an older number, no network) comes from the start's
 * check and from Check now, and is taken in play and in the Menu: no write until the pause, then one if the answer
 * changed what is kept, and none at the next pause. tests/run.sh also builds a copy in which Check now's answer is
 * written at once, as earlier versions did: it must fail.
 * usage: update_state (from the checkout's root)     exit code: 1 if any check failed. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "core/types.h"
#include "platform/3ds/update_core.h"

/* ---- update.c's own state, as there ---- */
enum { UPH_NONE, UPH_WIFI, UPH_START, UPH_DNS, UPH_CONNECT, UPH_RECEIVE, UPH_CHECK, UPH_PAUSE, UPH_DONE };
enum { WHY_READ, WHY_HTTP, WHY_REDIRECT, WHY_HOPS, WHY_BIG, WHY_HDR };
typedef struct UpdOut {
    int res;
    UpdManifest m;
    UpdReadErr rerr;
    int why, source;
    long http;
    int curl, phase;
    u32 err, ms;
} UpdOut;
static UpdOut g_out;
static int g_done, g_seen, g_slot_done, g_now, g_use_file, g_dirty, g_dirty_plain, g_note;
static int g_late; /* 0: the page that may come after the slot is tests/update_late_check.c's */
static UpdResult g_res;
static u32 g_err;
static UpdVersion g_installed, g_fresh;
static UpdFlavourState g_st;
static char g_old[UPD_STATE_MAX], g_note_text[UPD_TEXT_MAX];
static size_t g_old_n;
#define UPD_FLAVOUR UPD_FL_NORMAL
#define UPD_FILE_NAME "update_state_card.txt" /* not the name of run.sh's own output file */
#define UPD_FILE "build/tests/" UPD_FILE_NAME
#define UPD_TMP "build/tests/update_state_card.tmp"

/* ---- the models ---- */
static u64 g_clock;
static u64 now_s(void) { return g_clock; }
static char g_log[4096];
#define hwlog_printf(...) \
    snprintf(g_log + strlen(g_log), sizeof g_log - strlen(g_log), __VA_ARGS__)
static int g_writes; /* openings for writing */
static FILE *count_fopen(const char *path, const char *mode) {
    g_writes += mode[0] == 'w';
    return fopen(path, mode);
}
static void ix_remember(void) {} /* Update now's line "plain": tests/update_download_check.c */
static void log_tries(const UpdOut *o) { (void)o; } /* the lines of the check's tries: tests/update_again_check.c */
#define fopen count_fopen
#include "update_state_frag.inc"
#undef fopen

/* ---- the check ---- */
static int g_checks, g_fail;
#define CHECK(c, ...)                                          \
    do {                                                       \
        g_checks++;                                            \
        if (!(c)) {                                            \
            g_fail++;                                          \
            printf("FAIL %d: ", __LINE__);                     \
            printf(__VA_ARGS__);                               \
            printf("\n");                                      \
        }                                                      \
    } while (0)

static UpdVersion ver(u16 a, u16 b, u16 c) {
    UpdVersion v;
    memset(&v, 0, sizeof v);
    v.p[0] = a, v.p[1] = b, v.p[2] = c;
    return v;
}
static void file_text(char *out, size_t cap) {
    FILE *f = fopen(UPD_FILE, "rb");
    size_t n = f ? fread(out, 1, cap - 1, f) : 0;
    if (f) fclose(f);
    out[n] = 0;
}

enum { A_NEWER, A_SAME, A_DAY_LATER, A_OLDER_SEQ, A_OFFLINE, A_COUNT };
static const char *const k_answer[A_COUNT] = {"a newer version", "the kept answer again", "the kept answer a day later",
                                              "an older number", "no network"};

/* One session: the card's file says version 0.3.0 was seen (seq 4); the slot has run; an answer comes. */
static void session(int answer, int check_now, int menu) {
    char what[160], before[1024], after[1024];
    snprintf(what, sizeof what, "%s, from %s, taken in %s", k_answer[answer],
             check_now ? "Check now" : "the start's check", menu ? "the Menu" : "play");
    const u64 t0 = 3900000000ull;
    memset(&g_out, 0, sizeof g_out);
    memset(&g_st, 0, sizeof g_st);
    g_installed = ver(0, 3, 0), g_fresh = ver(0, 0, 0);
    g_done = g_seen = g_dirty = g_note = 0;
    g_err = 0, g_res = UPD_R_NONE, g_note_text[0] = g_log[0] = 0;
    g_clock = t0 + 60;
    remove(UPD_FILE), remove(UPD_TMP);
    UpdFlavourState st;
    memset(&st, 0, sizeof st);
    st.has_known = 1, st.known = ver(0, 3, 0), st.known_seq = 4, st.known_time = t0;
    const int n = upd_state_write("", 0, UPD_FLAVOUR, &st, before, sizeof before);
    FILE *f = fopen(UPD_FILE, "wb");
    CHECK(n > 0 && f && fwrite(before, 1, (size_t)n, f) == (size_t)n, "%s: the first file", what);
    if (f) fclose(f);
    g_use_file = g_slot_done = 1;
    g_now = check_now;
    load_state();
    CHECK(g_st.has_known && g_st.known_seq == 4, "%s: the file is not read back", what);
    g_writes = 0;

    /* 100 fields without an answer, the answer, 100 fields more */
    for (int i = 0; i < 100; i++) update_poll((u32)i);
    g_out.res = answer == A_OFFLINE ? UPD_R_OFFLINE : UPD_R_CURRENT;
    g_out.source = 1, g_out.ms = 500;
    g_out.m.has_game = 1;
    g_out.m.seq = answer == A_NEWER ? 5 : answer == A_OLDER_SEQ ? 3 : 4;
    g_out.m.version = answer == A_NEWER ? ver(0, 4, 0) : ver(0, 3, 0);
    if (answer == A_DAY_LATER) g_clock = t0 + 24 * 60 * 60;
    __atomic_store_n(&g_done, 1, __ATOMIC_RELEASE);
    if (menu) catch_up(0);
    for (int i = 0; i < 100; i++) update_poll((u32)i);
    const int change = answer == A_NEWER || answer == A_DAY_LATER;
    CHECK(g_seen && g_res == (answer == A_NEWER       ? UPD_R_NEWER
                              : answer == A_OLDER_SEQ ? UPD_R_STALE
                              : answer == A_OFFLINE   ? UPD_R_OFFLINE
                                                      : UPD_R_CURRENT),
          "%s: result %d", what, (int)g_res);
    CHECK(strstr(g_log, check_now ? "update: check now: " : "update: ") != NULL, "%s: not logged: %s", what, g_log);
    file_text(after, sizeof after);
    CHECK(g_writes == 0 && !strcmp(before, after), "%s: update.txt was written before a pause (%d times)", what, g_writes);

    update_pause();
    file_text(after, sizeof after);
    memset(&st, 0, sizeof st);
    upd_state_parse(after, strlen(after), UPD_FLAVOUR, &st);
    const UpdVersion want = answer == A_NEWER ? ver(0, 4, 0) : ver(0, 3, 0);
    CHECK(g_writes == change && st.has_known && st.known_seq == (answer == A_NEWER ? 5 : 4) &&
              !upd_version_cmp(&st.known, &want) && st.known_time == (change ? g_clock : t0),
          "%s: the pause wrote %d times; the file: %s", what, g_writes, after);
    update_pause();
    CHECK(g_writes == change, "%s: the second pause wrote again", what);
    remove(UPD_FILE), remove(UPD_TMP);
}

int main(void) {
    for (int a = 0; a < A_COUNT; a++)
        for (int k = 0; k < 4; k++) session(a, k & 1, k >> 1);
    printf("update_state: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail != 0;
}

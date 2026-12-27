/* Check of the update page that comes a moment after the start's slot (source/platform/3ds/update.c, "the page that was not
 * ready at the slot"), run on the PC: host only, no game data. On a console the answer came 1 to 57 ms after the slot, so
 * a newer version got only the line on the bottom screen, and its page a start later.
 *
 * update_late_frag.inc is cut out of update.c unchanged by tests/cut_functions.py: the slot, the page and what follows it,
 * the late page, the answer taken over, the notes, the Menu's line, update.txt. The worker, the clocks, the log, the two
 * pages, the Menu and the game are models here; the rules, the texts and the versions are the real update_core.c.
 *
 * A start is played as main.c's loop plays it, field by field: the Menu when it opens, else the late page when it is due,
 * then update_poll. The game goes through its modes (the SEGA logo, the boot movies, the title, often one of its demos and
 * the logo again, then a story, a field, sometimes the title once more) with lengths, answers, kept answers and Menu visits
 * drawn at random; each start is followed by a second one on the same card. Checked in every field:
 *   - the page comes at the first field from the answer's on at which nothing is being played (the logo, the title), a kept
 *     answer's at the title's first; never in a movie, a demo, in play, at the title after play, in the Menu;
 *   - one page a start at most, none after the question or the 3D notice, none for a version whose page had an answer;
 *   - Update now is offered exactly when this start's own answer names the version, and the longer list then too;
 *   - a start without a page is not paused, and update.txt is written in pauses only;
 *   - the line on the bottom screen comes in play for a version that got no page, and says why a check failed.
 * With update_late=0 the same starts have the slot's page alone. tests/run.sh also builds copies with one rule taken out:
 * they must fail.
 * usage: update_late [STARTS] (20000; from the checkout's root)     exit code: 1 if any check failed. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/types.h"
#include "platform/3ds/update_core.h"
#include "platform/3ds/update_dl.h"
#include "platform/3ds/warpmenu.h"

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
static int g_done, g_seen, g_slot_done, g_now, g_use_file, g_dirty, g_dirty_plain, g_note, g_phase, g_tv_bad;
static UpdResult g_res;
static u32 g_err;
static u64 g_t0;
static UpdVersion g_installed, g_fresh;
static UpdFlavourState g_st;
static char g_old[UPD_STATE_MAX], g_note_text[UPD_TEXT_MAX];
static size_t g_old_n;
static const char k_version_marker[] = "marker";
static struct {
    int update_late;
    char update_test_version[12];
} g_cfg;
#define UPD_FLAVOUR UPD_FL_NORMAL
#define UPD_FILE_NAME "update.txt"
#define UPD_FILE "update.txt"
#define UPD_TMP "update.tmp"

/* ---- the models ---- */
static int g_checks, g_fail, g_case;
#define CHECK(c, ...)                                             \
    do {                                                          \
        g_checks++;                                               \
        if (!(c) && g_fail++ < 20) {                              \
            printf("FAIL %d, start %d: ", __LINE__, g_case);      \
            printf(__VA_ARGS__);                                  \
            printf("\n");                                         \
        }                                                         \
    } while (0)

static u64 g_clock = 3900000000ull;
static u64 now_s(void) { return g_clock; }
static u32 ms_since(u64 t0) { return (u32)(t0 + 1459); }
static void hwlog_printf(const char *fmt, ...) { (void)fmt; }
static void ix_log_marker(void) {}
static void ix_remember(void) {}
static void log_tries(const UpdOut *o) { (void)o; } /* tests/update_again_check.c */
const char *warpmenu_bullet(void) { return "-"; }

/* the card: update.txt and update.tmp in memory */
typedef struct { char b[UPD_STATE_MAX + 1]; int n; } CardFile; /* n -1: no such file */
static CardFile g_card[2] = {{"", -1}, {"", -1}};
static int g_pause, g_writes; /* the game is paused (the slot, a page, the Menu); openings for writing */
typedef struct { int f, at, w; } MemFile;
static CardFile *card(const char *path) { return &g_card[!strcmp(path, UPD_TMP)]; }
static MemFile *mem_open(const char *path, const char *mode) {
    static MemFile m;
    m.f = !strcmp(path, UPD_TMP), m.at = 0, m.w = mode[0] == 'w';
    if (m.w) {
        CHECK(g_pause, "update.txt written while the game runs");
        g_writes++;
        card(path)->n = 0;
    }
    return card(path)->n < 0 ? NULL : &m;
}
static size_t mem_read(void *b, size_t one, size_t n, MemFile *m) {
    size_t k = (size_t)(g_card[m->f].n - m->at);
    (void)one;
    if (k > n) k = n;
    memcpy(b, g_card[m->f].b + m->at, k);
    m->at += (int)k;
    return k;
}
static size_t mem_write(const void *b, size_t one, size_t n, MemFile *m) {
    (void)one;
    memcpy(g_card[m->f].b, b, n);
    g_card[m->f].n = (int)n;
    return n;
}
static int mem_getc(MemFile *m) { return m->at < g_card[m->f].n ? 0 : EOF; }
static int mem_remove(const char *p) { return card(p)->n = -1, 0; }
static int mem_rename(const char *a, const char *b) {
    *card(b) = *card(a);
    card(a)->n = -1;
    return 0;
}

/* the page: what it was given, and the player's answer */
enum { ANS_OK, ANS_UPDATE, ANS_NONE, ANS_EXIT, ANS_COUNT };
static int g_title, g_answer;            /* running as the installed title; what the player will do on the page */
static int g_pages, g_page_inst, g_installs; /* since the start: pages, whether the last one offered Update now, installs */
static char g_page_p1[UPD_TEXT_MAX];
static int update_install_offered(void) { return g_seen && g_res == UPD_R_NEWER && g_out.m.file.ok && g_title; }
static int g_page_notes; /* the last page's notes behind "What's new" (0: no such row) */
int warpmenu_update_page(u32 frame, const char *title, const char *p1, const char *p2, const char *p3, const char *ok,
                                const char *ok2, const WarpMenuNotes *notes, int *row) {
    (void)frame;
    g_page_notes = notes ? notes->n : 0;
    CHECK(!notes || (notes->n > 0 && !strcmp(notes->row, "What's new") && !strcmp(notes->title, "What's new in 0.6.0")), "the notes' row or title");
    for (int i = 0; i < g_page_notes; i++) CHECK(!strcmp(notes->text[i], g_out.m.note[i]), "note %d", i);
    CHECK(title[0] && p1[0] && p2[0] && ok[0] && (p3[0] || g_out.m.npoints), "a page with an empty text");
    CHECK(g_pause, "a page while the game runs");
    g_pages++;
    g_page_inst = ok2 != NULL;
    snprintf(g_page_p1, sizeof g_page_p1, "%s", p1);
    *row = g_answer == ANS_OK ? 1 : g_answer == ANS_UPDATE ? 1 + (ok2 != NULL) : 0;
    return g_answer == ANS_EXIT ? WM_APT_EXIT : WM_RESUME;
}
int warpmenu_install_page(u32 frame, int in_menu) {
    (void)frame;
    CHECK(!in_menu && g_page_inst, "Update now without the row");
    g_installs++;
    return g_case & 1 ? WM_APT_EXIT : WM_RESUME;
}

#define FILE MemFile
#define fopen mem_open
#define fread mem_read
#define fwrite mem_write
#define fgetc mem_getc
#define fclose(f) ((void)(f), 0)
#define remove mem_remove
#define rename mem_rename
#include "update_late_frag.inc"
#undef FILE
#undef fopen
#undef fread
#undef fwrite
#undef fgetc
#undef fclose
#undef remove
#undef rename

/* ---- the starts ---- */
static u64 g_rnd;
static u32 rnd(u32 n) { /* 0 .. n-1 */
    g_rnd = g_rnd * 6364136223846793005ull + 1442695040888963407ull;
    return (u32)(g_rnd >> 33) % n;
}
static UpdVersion ver(u16 a, u16 b, u16 c) { return (UpdVersion){{a, b, c}}; }

/* a piece of the run: the game's mode, a demo or not, its length in fields, and what it is for the player */
typedef struct { u32 mode; int demo, n, at; } Seg;
static int plan(Seg *s) {
    int k = 0;
#define SEG(mode, demo, n, at) s[k++] = (Seg){mode, demo, (int)(n), at}
    SEG(1, 0, 1 + rnd(rnd(4) ? 200 : 3), UPD_AT_START);
    if (rnd(8)) SEG(8, 0, 1 + rnd(150), UPD_AT_MOVIE);
    for (int laps = rnd(3);; laps--) {
        SEG(0xA, 0, 1 + rnd(3), UPD_AT_TITLE);
        SEG(0xB, 0, 1 + rnd(120), UPD_AT_TITLE);
        if (laps <= 0) break;
        SEG(rnd(2) ? 4 : 5, 1, 1 + rnd(90), UPD_AT_MOVIE);
        SEG(1, 0, 1 + rnd(20), UPD_AT_START);
        if (rnd(2)) SEG(8, 0, 1 + rnd(60), UPD_AT_MOVIE);
    }
    static const u32 play[] = {0x10, 0x11, 4, 5, 9, 2, 0x12}; /* a story's start, a warp, a trial, unknown ones */
    SEG(play[rnd(7)], 0, 1 + rnd(20), UPD_AT_PLAY);
    SEG(rnd(2) ? 4 : 5, 0, 1 + rnd(120), UPD_AT_PLAY);
    if (rnd(2)) { /* back to the title: it was played all the same */
        SEG(0xA, 0, 1 + rnd(3), UPD_AT_PLAY);
        SEG(0xB, 0, 1 + rnd(60), UPD_AT_PLAY);
        if (rnd(2)) SEG(4, 1, 1 + rnd(30), UPD_AT_PLAY);
        SEG(1, 0, 1 + rnd(30), UPD_AT_PLAY);
    }
#undef SEG
    return k;
}

static int g_tick, g_arrive; /* time in fields and in the Menu's pictures; when the answer comes (-1: before the slot) */
static void tick(void) {
    if (g_tick++ == g_arrive) __atomic_store_n(&g_done, 1, __ATOMIC_RELEASE);
}

static int g_seen_late, g_seen_kept, g_seen_slot, g_seen_note, g_seen_menu, g_seen_play; /* the cases met, for the last line */

/* One start on the card as it is. arrive, answer: when the check ends, and with what; q, n3: the question, the 3D notice was
 * shown; ui: the Menu can draw; late: update_late. */
static void start(int arrive, int answer, int q, int n3, int ui, int late, int menus) {
    static Seg s[32];
    const int ns = plan(s);
    /* a new process */
    memset(&g_out, 0, sizeof g_out);
    memset(&g_st, 0, sizeof g_st);
    g_done = g_seen = g_slot_done = g_now = g_dirty = g_dirty_plain = g_note = g_tv_bad = 0;
    g_late = 0, g_err = 0, g_res = UPD_R_NONE, g_t0 = 0, g_use_file = 1;
    g_cfg.update_late = late;
    g_installed = ver(0, 5, 0), g_fresh = ver(0, 0, 0);
    g_pages = g_installs = g_tick = 0;
    g_arrive = arrive;
    g_out.res = answer <= UPD_R_NEWER ? UPD_R_CURRENT : answer;
    g_out.source = 1, g_out.ms = 1512;
    g_out.m.has_game = 1, g_out.m.seq = 7;
    g_out.m.version = answer == UPD_R_NEWER ? ver(0, 6, 0) : ver(0, 5, 0);
    g_out.m.file.ok = 1, g_out.m.file.size = 39000000;
    g_out.m.npoints = rnd(3);
    for (int i = 0; i < g_out.m.npoints; i++) snprintf(g_out.m.point[i], sizeof g_out.m.point[i], "Point %d", i);
    g_out.m.nnotes = rnd(3) ? 0 : 1 + rnd(UPD_NOTES_MAX);
    for (int i = 0; i < g_out.m.nnotes; i++) snprintf(g_out.m.note[i], sizeof g_out.m.note[i], "Note %d", i);
    if (arrive < 0) g_done = 1;
    /* what the card says: a newer version, not older than 14 days, whose page had no answer yet */
    UpdFlavourState k;
    memset(&k, 0, sizeof k);
    if (g_card[0].n >= 0) upd_state_parse(g_card[0].b, (size_t)g_card[0].n, UPD_FLAVOUR, &k);
    const UpdVersion six = ver(0, 6, 0);
    const int announced = k.has_announced && upd_version_cmp(&six, &k.announced) <= 0;
    const int kept = k.has_known && !upd_version_cmp(&k.known, &six) && k.known_time <= g_clock &&
                     g_clock - k.known_time <= UPD_KEEP_SECONDS && !announced;
    const int fresh_newer = answer == UPD_R_NEWER && !announced;
    /* 1: this start's answer wants a page */
    const int wants = fresh_newer || (answer != UPD_R_NEWER && answer != UPD_R_CURRENT && kept);
    const int may = ui && !q && !n3;
    int open = late && may && arrive >= 0; /* the page may still come after the slot */
    int played = 0, taken = arrive < 0, done = 0, noted = 0, expect_pages = 0, exited = 0;

    g_pause = 1;
    int r = update_slot(ui, q, n3, 0);
    g_pause = 0;
    if (may && (arrive < 0 ? wants : !late && kept)) expect_pages = 1, done = 1, g_seen_slot++;
    CHECK(g_pages == expect_pages, "the slot showed %d pages, not %d", g_pages, expect_pages);
    if (expect_pages) CHECK(g_page_inst == (arrive < 0 && answer == UPD_R_NEWER && g_title), "the slot's page: Update now %d", g_page_inst);
    if (expect_pages) CHECK(g_page_notes == (arrive < 0 && answer == UPD_R_NEWER ? g_out.m.nnotes : 0), "the slot's page: %d notes", g_page_notes);
    exited = r == WM_APT_EXIT;

    int confirmed = expect_pages && (g_answer == ANS_OK || g_answer == ANS_UPDATE);
    UpdPlace at = UPD_AT_START;
    for (int i = 0; i < ns && !exited; i++)
        for (int f = 0; f < s[i].n && !exited; f++) {
            played |= s[i].at == UPD_AT_PLAY;
            const int here = played ? UPD_AT_PLAY : s[i].at;
            at = upd_place(at, s[i].mode, s[i].demo);
            CHECK((int)at == here, "mode %X demo %d is place %d, not %d", (unsigned)s[i].mode, s[i].demo, (int)at, here);
            const int menu = menus && rnd(60) == 0;
            const int note0 = g_note, pages0 = g_pages, writes0 = g_writes;
            int due = 0;
            if (menu) {
                g_pause = 1;
                update_pause();
                char line[UPD_TEXT_MAX];
                for (int v = 1 + (int)rnd(30); v > 0; v--) {
                    tick();
                    const int there = g_done && !taken;
                    const int l = update_menu_line(line, sizeof line);
                    if (there) taken = 1, open = 0, g_seen_menu++; /* the Menu shows it: no page at this start */
                    CHECK(!there || !l == !(answer == UPD_R_NEWER || (answer != UPD_R_CURRENT && k.has_known && !upd_version_cmp(&k.known, &six) &&
                                                                       g_clock - k.known_time <= UPD_KEEP_SECONDS)),
                          "the Menu's line: %d", l);
                }
                g_pause = 0;
            } else {
                due = update_late_due(at);
                if (played) open = 0;
                int want_page = 0, own = 0;
                if (open && (here == UPD_AT_START || here == UPD_AT_TITLE)) {
                    if (g_done && !taken) taken = 1, open = 0, want_page = wants, own = answer == UPD_R_NEWER;
                    else if (kept && here == UPD_AT_TITLE) open = 0, want_page = 1;
                }
                CHECK(due == want_page, "field %d, place %d: a page is due %d, not %d (answer %d at %d, kept %d, announced %d)", g_tick, here,
                      due, want_page, answer, arrive, kept, announced);
                CHECK(due || g_pages == pages0, "a page without a pause");
                if (due) {
                    g_pause = 1;
                    r = update_late_page((u32)g_tick);
                    g_pause = 0;
                    CHECK(g_pages == pages0 + 1 && !done, "%d pages in one pause, %d at this start", g_pages - pages0, g_pages);
                    CHECK(!g_dirty, "the page's pause did not write update.txt");
                    CHECK(g_page_inst == (own && g_title), "the late page: Update now %d", g_page_inst);
                    CHECK(g_page_notes == (own ? g_out.m.nnotes : 0), "the late page: %d notes", g_page_notes);
                    CHECK(strstr(g_page_p1, "0.6.0 is out. You have 0.5.0.") != NULL, "the page's version: %s", g_page_p1);
                    CHECK(g_installs == (own && g_title && g_answer == ANS_UPDATE), "%d installs", g_installs);
                    CHECK((r == WM_APT_EXIT) == (g_answer == ANS_EXIT || (g_installs && (g_case & 1))), "the page's answer %d", r);
                    exited = r == WM_APT_EXIT;
                    done = 1, expect_pages++;
                    confirmed = g_answer == ANS_OK || g_answer == ANS_UPDATE;
                    if (own) g_seen_late++;
                    else g_seen_kept++;
                }
                const int own_note = !open && !taken && g_done; /* update_poll takes it: play, or no page may come any more */
                update_poll((u32)g_tick);
                if (own_note) taken = 1;
                if (own_note && fresh_newer && !(confirmed && done)) {
                    CHECK(!note0 ? g_note == 1 && strstr(g_note_text, "0.6.0 is out") : 1, "no line for a version without a page");
                    g_seen_note++;
                    g_seen_play += here == UPD_AT_PLAY;
                }
            }
            /* the note comes with an answer only: a newer version's without a page, or a failed check's reason */
            if (g_note != note0) {
                noted++;
                CHECK(taken && (answer != UPD_R_CURRENT), "a note without a reason");
                CHECK(strstr(g_note_text, "is out") ? answer == UPD_R_NEWER : answer != UPD_R_NEWER, "the note: %s", g_note_text);
            }
            CHECK(menu || due || g_writes == writes0, "update.txt written in field %d", g_tick);
            CHECK(!g_done || taken || open || g_tick <= g_arrive, "the answer lies about in field %d (place %d)", g_tick, here);
            tick();
        }
    CHECK(g_pages <= 1 && g_pages == expect_pages, "%d pages at one start", g_pages);
    CHECK(noted <= 1, "%d notes at one start", noted);
    g_pause = 1;
    update_pause(); /* the exit */
    g_pause = 0;
    /* the card afterwards: announced exactly by a row chosen on the page */
    UpdFlavourState e;
    memset(&e, 0, sizeof e);
    if (g_card[0].n >= 0) upd_state_parse(g_card[0].b, (size_t)g_card[0].n, UPD_FLAVOUR, &e);
    CHECK((e.has_announced && upd_version_cmp(&six, &e.announced) <= 0) == (announced || confirmed), "announced afterwards: %d", e.has_announced);
}

int main(int argc, char **argv) {
    const int n = argc > 1 ? atoi(argv[1]) : 20000;
    static const int answers[] = {UPD_R_NEWER, UPD_R_NEWER, UPD_R_NEWER, UPD_R_CURRENT, UPD_R_OFFLINE, UPD_R_NO_ANSWER, UPD_R_BUSY,
                                  UPD_R_UNREADABLE};
    for (g_case = 0; g_case < n; g_case++) {
        g_rnd = (u64)g_case * 2654435761u + 12345;
        for (int i = 0; i < 4; i++) rnd(2);
        /* the card before: nothing; a newer version kept for some days, its page with an answer or not; the same one kept too long */
        g_card[0].n = g_card[1].n = -1;
        const int had = rnd(5);
        if (had) {
            UpdFlavourState st;
            memset(&st, 0, sizeof st);
            st.has_known = 1, st.known = had == 4 ? ver(0, 5, 0) : ver(0, 6, 0), st.known_seq = 7;
            st.known_time = g_clock - (had == 3 ? 15 : rnd(14)) * 86400ull;
            if (had == 2) st.has_announced = 1, st.announced = ver(0, 6, 0);
            else if (rnd(2)) st.has_announced = 1, st.announced = ver(0, 5, 0);
            g_card[0].n = upd_state_write("", 0, UPD_FLAVOUR, &st, g_card[0].b, sizeof g_card[0].b);
        }
        const int late = rnd(5) != 0, menus = rnd(3) == 0;
        g_title = rnd(4) != 0;
        for (int second = 0; second < 2; second++) {
            g_answer = (int)rnd(ANS_COUNT);
            const int when = (int)rnd(4); /* before the slot; the first fields; any time; never */
            const int arrive = when == 0 ? -1 : when == 1 ? (int)rnd(5) : when == 2 ? (int)rnd(500) : 1 << 30;
            const int q = !second && rnd(8) == 0, n3 = rnd(12) == 0, ui = rnd(16) != 0;
            start(arrive, answers[rnd(8)], q, n3, ui, late, menus);
        }
    }
    CHECK(n < 20000 || (g_seen_late > 500 && g_seen_kept > 500 && g_seen_slot > 500 && g_seen_note > 500 && g_seen_menu > 100 && g_seen_play > 100),
          "too few cases met");
    printf("update_late: %d starts, %d checks, %d failed: %d pages at the slot, %d a moment later, %d for a kept answer at the title; %d lines "
           "instead (%d in play), %d answers taken in the Menu\n",
           2 * n, g_checks, g_fail, g_seen_slot, g_seen_late, g_seen_kept, g_seen_note, g_seen_play, g_seen_menu);
    return g_fail != 0;
}

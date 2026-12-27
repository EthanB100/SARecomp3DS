/* Check of the update page and the longer list behind its row "What's new" (source/platform/3ds/warpmenu.c
 * warpmenu_update_page and what it draws with), run on the PC: host only, no game data. The page's own code is cut out of
 * warpmenu.c unchanged by tests/cut_functions.py; the font, the keys and the screen are models here, the texts and the
 * points' rule are the real update_core.c. The model font has the 3DS font's line height and, at 1.055, the width of its
 * letters as measured on a photo of a New 3DS XL; 0.8 to 1.2 are tried.
 *
 * A player's hands press keys picture by picture. Checked:
 *   - the third row costs no point: the same points stand on the page with and without it, whatever their length;
 *   - on a console's letters four points of one line keep rows of full height; the text always ends above the rows, and
 *     the rows end above the foot;
 *   - without notes the page is drawn as it was before there were any (the sizes by a rule written here again);
 *   - the list shows every word of every note, in order, once, inside the page, with each further line set in under the
 *     first; it scrolls line by line to its end and no further, and back;
 *   - What's new chooses nothing: B leads back to the page, on the same row; A in the list and B on the page do nothing;
 *     Not now is 1 and Update now 2 with and without the third row; after HOME the keys count only once released; a key
 *     that never reads released ends the page with nothing chosen, in the list too;
 *   - around the list: its title, the way back at the foot, and beside a list that scrolls, whatever its length, a bar
 *     whose thumb stays in its track and moves down with the lines; the row has its arrow.
 * tests/run.sh also builds copies with one rule taken out: they must fail.
 * usage: update_page [ROUNDS] (1000)     exit code: 1 if any check failed. */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/types.h"
#include "platform/3ds/update_core.h"
#include "platform/3ds/update_dl.h"
#include "platform/3ds/warpmenu.h"

static int g_checks, g_fail, g_case;
#define CHECK(c, ...)                                         \
    do {                                                      \
        g_checks++;                                           \
        if (!(c) && g_fail++ < 20) {                          \
            printf("FAIL %d, round %d: ", __LINE__, g_case);  \
            printf(__VA_ARGS__);                              \
            printf("\n");                                     \
        }                                                     \
    } while (0)

/* ---- the models ---- */
enum { KEY_A = 1, KEY_B = 2, KEY_UP = 4, KEY_DOWN = 8, KEY_TOUCH = 16 };
#define SETTINGS_ON 1
#define SYSCLOCK_ARM11 268111856ull
#define PH_MENU 1
static u32 g_hw_menu, g_hw_beat, g_hw_phase;
static int g_ok = 1, g_mask_stick, g_light;
static struct { const char *a, *b, *dots, *lt, *rt, *mid; } g_sym = {"A", "B", "...", "<", ">", "-"};
typedef struct { int unused; } Lvl;

typedef struct { float x, y, w, sc; int al; char s[200]; } Text;
static Text g_text[200];
static int g_nt, g_glyphs, g_glyphs_most;
static float g_bar_y, g_bar_h; /* the selected row's bar */
static float g_track[2], g_thumb[2]; /* the scroll bar beside the list, top and bottom (0: none) */
static float g_wide;           /* the letters' width: 1.055 is a console's */
static float letters(const char *s) {
    float w = 0.0f;
    for (; *s; s++) {
        const unsigned char c = (unsigned char)*s;
        if ((c & 0xC0) == 0x80) continue; /* a UTF-8 sequence counts once */
        w += c == ' ' ? 7.0f : c >= 0x80 ? 14.0f : strchr("iljI.,:;'!|", c) ? 7.5f : strchr("tfr()-1", c) ? 10.0f
             : strchr("mwMW%", c) ? 21.0f : c >= 'A' && c <= 'Z' ? 16.5f : 13.5f;
    }
    return w * g_wide;
}
static float bottom_ui_measure(const char *s, float sc) { return letters(s) * sc; }
static float bottom_ui_cap_height(float sc) { return 25.0f * 0.72f * sc; }
static float bottom_ui_line_height(float sc) { return 30.0f * sc; }
static int bottom_ui_system_font(void) { return 1; }
static int bottom_ui_has_glyph(u32 c) { (void)c; return 1; }
static void bottom_ui_show(int on) { (void)on; }
static void bottom_ui_begin(void) { g_nt = g_glyphs = 0; g_bar_y = -1.0f; g_track[1] = g_thumb[1] = 0.0f; }
static void bottom_ui_end(void) { if (g_glyphs > g_glyphs_most) g_glyphs_most = g_glyphs; }
static void bottom_ui_rect(float x0, float y0, float x1, float y1, u32 a, u32 b) {
    (void)a, (void)b;
    if (x0 == 6.0f && x1 == 9.0f) g_bar_y = y0 - 1.0f, g_bar_h = y1 - y0 + 2.0f;
    if (x0 == 312.0f) g_track[0] = y0, g_track[1] = y1;
    if (x0 == 311.0f) g_thumb[0] = y0, g_thumb[1] = y1;
}
static float bottom_ui_text(float x, float y, const char *s, float sc, u32 col, int al) {
    const float w = letters(s) * sc;
    (void)col;
    CHECK(g_nt < 200 && strlen(s) < sizeof g_text[0].s, "too much text on a page");
    for (const char *c = s; *c; c++) g_glyphs += *c != ' ' && ((unsigned char)*c & 0xC0) != 0x80;
    if (g_nt < 200) {
        Text *t = &g_text[g_nt++];
        t->x = al == 2 ? x - w : x, t->y = y, t->w = w, t->sc = sc, t->al = al;
        snprintf(t->s, sizeof t->s, "%s", s);
    }
    return w;
}
static char g_log[200];
static void hwlog_printf(const char *fmt, ...) { snprintf(g_log, sizeof g_log, "%s", fmt); }
static void pvr_c3d_present(int x) { (void)x; }
static void close_masks(void) {}
static void hidSetRepeatParameters(u32 a, u32 b) { (void)a, (void)b; }

/* the hands: what each picture finds pressed; the script runs once the page takes keys */
static const char *g_script;  /* a: A, b: B, u, d: Up, Down, U, D: their repeat while held, B: B held, not pressed anew, h: HOME
                               * for a while, H: the same with Down held afterwards, K: Down held until the page gives up,
                               * x: the app closes; each takes two pictures (press, release) */
static int g_pic, g_step;
static u32 g_down, g_rep, g_held;
static u64 g_ticks;
static void (*g_look)(int step); /* called with the page as drawn before the step's key */
static int g_hold_after;
static bool aptMainLoop(void) {
    if (g_pic < 40) return true;
    const char c = g_script[g_step];
    if (!(g_pic & 1) && (c == 'h' || c == 'H' || c == 'K')) {
        if (g_look) g_look(g_step);
        g_ticks += SYSCLOCK_ARM11;
        g_hold_after = c == 'K' ? 700 : c == 'H' ? 60 : 0;
        g_step++;
        g_pic = -30; /* the page waits again until it was seen and the keys are released */
    }
    return c != 'x';
}
static u64 svcGetSystemTick(void) { return g_ticks; }
static void hidScanInput(void) {
    g_down = g_rep = 0;
    if (g_hold_after) { /* Down is held through the wait, as after HOME */
        g_hold_after--;
        g_down = g_rep = g_held ? 0 : KEY_DOWN;
        g_held = KEY_DOWN;
        g_pic = g_hold_after ? -30 : g_pic;
        return;
    }
    g_held = 0;
    if (g_pic++ < 40 || (g_pic & 1)) return;
    const char c = g_script[g_step];
    if (!c) {
        CHECK(0, "the page did not end after its script");
        exit(1);
    }
    if (g_look) g_look(g_step);
    g_step++;
    g_held = c == 'a' ? KEY_A : c == 'b' || c == 'B' ? KEY_B : c == 'u' || c == 'U' ? KEY_UP : KEY_DOWN;
    g_rep = c == 'B' ? 0 : g_held;
    g_down = c >= 'a' ? g_held : 0;
}
static u32 hidKeysDown(void) { return g_down; }
static u32 hidKeysDownRepeat(void) { return g_rep; }
static u32 hidKeysHeld(void) { return g_held; }
static void gspWaitForVBlank(void) {}

/* ---- the page's own code ---- */
#include "update_page_frag.inc"
static int build_items(Item *it) {
    int n = 0;
    Item *x;
    switch (page()->kind) {
#include "update_page_rows.inc"
    }
    return n;
}
static void draw_page(const Item *it, int n) {
    Page *p = page();
    g_light = 0;
    bottom_ui_begin();
    switch (p->kind) {
#include "update_page_draw.inc"
        break;
    }
    bottom_ui_end();
}
#include "update_page_loop.inc"

/* ---- the checks ---- */
static u64 g_rnd = 20261225;
static u32 rnd(u32 n) {
    g_rnd = g_rnd * 6364136223846793005ull + 1442695040888963407ull;
    return (u32)(g_rnd >> 33) % n;
}
static void words(char *out, int len) { /* len characters of made-up words, no space at either end */
    static const char abc[] = "aeiourstlnmwdghkpbcfvyMWSKTE01234567890.,'";
    int k = 0;
    for (int i = 0; i < len; i++) {
        const int space = i && i < len - 1 && out[i - 1] != ' ' && k > 1 + (int)rnd(12) && rnd(40);
        out[i] = space ? ' ' : abc[rnd(sizeof abc - 1)];
        k = space ? 0 : k + 1;
    }
    out[len] = 0;
}

static char g_t[6][UPD_TEXT_MAX];
static char g_notes[UPD_NOTES_MAX][UPD_NOTE_MAX + 1];
static const char *g_np[UPD_NOTES_MAX];
/* the texts as update.c show_page puts them together (tests/update_late_check.c runs that one) */
static void compose(char point[][UPD_POINT_MAX + 1], int npoints, int install) {
    UpdTextArgs a;
    memset(&a, 0, sizeof a);
    a.newer = (UpdVersion){{0, 5, 2}}, a.installed = (UpdVersion){{0, 5, 1}}, a.total = 39071168;
    upd_text(UPD_T_PAGE_TITLE, &a, g_t[0], sizeof g_t[0]);
    upd_text(UPD_T_PAGE_P1, &a, g_t[1], sizeof g_t[1]);
    upd_text(UPD_T_PAGE_P2, &a, g_t[2], sizeof g_t[2]);
    upd_text(UPD_T_PAGE_P3, &a, g_t[3], sizeof g_t[3]);
    upd_text(UPD_T_PAGE_OK, &a, g_t[4], sizeof g_t[4]);
    if (install) {
        upd_dl_text(UPD_DT_PAGE_P2, &a, g_t[2], sizeof g_t[2]);
        upd_dl_text(UPD_DT_NOT_NOW, &a, g_t[4], sizeof g_t[4]);
        upd_dl_text(UPD_DT_UPDATE_NOW, &a, g_t[5], sizeof g_t[5]);
    }
    for (int i = 0; i < npoints; i++) {
        const size_t o = strlen(g_t[1]);
        snprintf(g_t[1] + o, sizeof g_t[1] - o, "\n%s %s", warpmenu_bullet(), point[i]);
    }
    if (npoints) g_t[3][0] = 0;
}
static int show(int install, int nnotes, const char *script, void (*look)(int), int *ok) {
    static WarpMenuNotes wn;
    wn = (WarpMenuNotes){"What's new", "What's new in 0.5.2", g_np, nnotes};
    g_script = script, g_look = look, g_pic = g_step = 0, g_hold_after = 0;
    const int r = warpmenu_update_page(7, g_t[0], g_t[1], g_t[2], g_t[3], g_t[4], install ? g_t[5] : NULL, nnotes < 0 ? NULL : &wn, ok);
    CHECK(!g_upd_notes && !g_upd_txt[0], "the page kept its caller's texts");
    return r;
}

/* a and b hold the same text but for spaces (a word wider than a line is cut, and where depends on the size) */
static int same_words(const char *a, const char *b) {
    for (;;) {
        while (*a == ' ') a++;
        while (*b == ' ') b++;
        if (*a != *b) return 0;
        if (!*a) return 1;
        a++, b++;
    }
}
static int count(const char *s, const char *what) {
    int n = 0;
    for (; (s = strstr(s, what)); s += strlen(what)) n++;
    return n;
}

/* the prompt as drawn: its paragraphs' words, where they end, their size, the rows and the selected one */
typedef struct { char s[1200]; float end, sc, rh, top; int nrows, sel, arrows; char row[4][40]; } Prompt;
static Prompt read_prompt(void) {
    Prompt p;
    memset(&p, 0, sizeof p);
    for (int i = 0; i < g_nt; i++) {
        const Text *t = &g_text[i];
        CHECK(t->x >= 11.0f && t->x + t->w <= 309.0f && t->y <= 236.0f, "text off the screen: %s", t->s);
        if (t->y <= TITLE_H || t->y > FOOT_Y + 1.0f) continue;
        if (t->x == ROW_X) snprintf(p.row[p.nrows++ & 3], sizeof p.row[0], "%s", t->s);
        else if (t->x == 14.0f) {
            snprintf(p.s + strlen(p.s), sizeof p.s - strlen(p.s), "%s%s", p.s[0] ? " " : "", t->s);
            if (t->y + 3.0f > p.end) p.end = t->y + 3.0f;
            if (!p.sc) p.sc = t->sc;
        } else p.arrows += !strcmp(t->s, g_sym.rt);
    }
    CHECK(p.nrows >= 1 && p.nrows <= 3 && g_bar_y >= 0.0f, "%d rows, none selected", p.nrows);
    p.rh = g_bar_h;
    p.top = LIST_Y1 - (float)p.nrows * p.rh;
    p.sel = (int)((g_bar_y - p.top) / p.rh + 0.5f);
    return p;
}
static Prompt g_prompt;
static void look_prompt(int step) { if (!step) g_prompt = read_prompt(); }

/* the size the page had before there were notes: the largest of three at which all fits above two rows */
static float size_before(void) {
    static const float sizes[3] = {0.50f, 0.46f, 0.42f};
    for (int i = 0; i < 3; i++) {
        const float s3 = sizes[i] > 0.46f ? 0.46f : sizes[i], lh = floorf(30.0f * sizes[i] * 0.92f + 0.5f), lh3 = floorf(30.0f * s3 * 0.92f + 0.5f);
        const float n12 = (wrap_text(0, 0, 292.0f, g_t[1], sizes[i], 0, 0) + wrap_text(0, 0, 292.0f, g_t[2], sizes[i], 0, 0)) / line_pitch(sizes[i]);
        const float n3 = wrap_text(0, 0, 292.0f, g_t[3], s3, 0, 0) / line_pitch(s3);
        if (46.0f + n12 * lh + 8.0f + (n3 - 1.0f) * lh3 + 3.0f <= 180.0f) return sizes[i];
    }
    return 0.0f;
}

/* the list as drawn: its lines, each ended by '|', a '*' where a bullet stands before one */
static void read_list(char *out, size_t cap) {
    float bullet = -1.0f, y = -1.0f;
    int n = 0;
    size_t o = 0;
    out[0] = 0;
    for (int i = 0; i < g_nt; i++) {
        const Text *t = &g_text[i];
        CHECK(t->x >= 11.0f && t->x + t->w <= 309.0f, "list: text off the screen: %s", t->s);
        if (t->y <= TITLE_H || t->y > FOOT_Y + 1.0f) continue;
        CHECK(t->y - bottom_ui_cap_height(t->sc) >= LIST_Y0 && t->y + 3.0f <= LIST_Y1, "list: a line outside the page at %.1f: %s", t->y, t->s);
        if (t->x == 14.0f) {
            CHECK(!strcmp(t->s, warpmenu_bullet()), "list: text at the bullets' place: %s", t->s);
            bullet = t->y;
            continue;
        }
        const float air = bullet == t->y ? 4.0f : 0.0f;
        CHECK(t->x > 14.0f + bottom_ui_measure(warpmenu_bullet(), t->sc) && t->sc == 0.50f, "list: a line not set in: %s", t->s);
        CHECK(y < 0.0f ? t->y == LIST_Y0 + 4.0f + bottom_ui_cap_height(t->sc) : t->y == y + 14.0f + air, "list: line %d at %.1f after %.1f", n, t->y, y);
        y = t->y;
        n++;
        o += (size_t)snprintf(out + o, cap - o, "%s%s|", bullet == t->y ? "*" : "", t->s);
    }
    CHECK(n > 0, "list: an empty page");
    CHECK(!strcmp(g_text[0].s, "What's new in 0.5.2"), "list: its title is %s", g_text[0].s);
    int back = 0;
    for (int i = 0; i < g_nt; i++) back += g_text[i].y > FOOT_Y + 1.0f && !strcmp(g_text[i].s, "Back");
    CHECK(back == 1, "list: no word of the way back");
    CHECK(!g_thumb[1] == !g_track[1] && g_thumb[0] >= g_track[0] && g_thumb[1] <= g_track[1], "list: the bar's thumb from %.2f to %.2f, its track from %.2f to %.2f",
          g_thumb[0], g_thumb[1], g_track[0], g_track[1]);
}
/* the walk through the list: opened before step g_open, FAR times Down, A, B held from before, FAR times Up, B */
#define FAR 40
static int g_open, g_steps;
static float g_bar0[2], g_bar1[2]; /* the scroll bar's thumb at the list's top and at its end */
static char g_first[2400], g_now[2400], g_all[UPD_NOTES_MAX * (UPD_NOTE_MAX + 40)];
static Prompt g_after;
static void look_list(int step) {
    char w[2400];
    step -= g_open;
    if (step >= 0 && step <= 2 * FAR + 2) read_list(w, sizeof w);
    if (step == 0) {
        g_steps = 0;
        memcpy(g_bar0, g_thumb, sizeof g_bar0);
        snprintf(g_first, sizeof g_first, "%s", w);
        snprintf(g_all, sizeof g_all, "%s", w);
    } else if (step > 0 && step <= FAR && strcmp(w, g_now)) { /* one line further: the first is gone, new ones at the end */
        const char *rest = strchr(g_now, '|') + 1;
        CHECK(!strncmp(w, rest, strlen(rest)), "list: not one line further:\n%s\n%s", g_now, w);
        if (strlen(w) > strlen(rest)) snprintf(g_all + strlen(g_all), sizeof g_all - strlen(g_all), "%s", w + strlen(rest));
        g_steps++;
    } else if (step == FAR + 1) {
        memcpy(g_bar1, g_thumb, sizeof g_bar1);
        CHECK(!strcmp(w, g_now), "A in the list did something");
    } else if (step == FAR + 2)
        CHECK(!strcmp(w, g_now), "a B that was held before did something");
    else if (step == 2 * FAR + 2)
        CHECK(!strcmp(w, g_first), "list: back at the top it is another page");
    else if (step == 2 * FAR + 3)
        g_after = read_prompt();
    if (step >= 0 && step <= 2 * FAR + 2) snprintf(g_now, sizeof g_now, "%s", w);
}

static int g_most_steps, g_close_rows;
/* the list of nn notes: down to its end and past it, up to its top and past it, back on the row it was opened from, Not now;
 * p: the page before */
static void walk(int install, int nn, const Prompt *p) {
    char script[2 * FAR + 40], want[sizeof g_all] = "", seen[sizeof g_all];
    const int rows = 2 + install;
    int k = 0, ok;
    for (int i = 0; i < rows; i++) script[k++] = 'd'; /* once more than there are rows below */
    script[k++] = 'b', script[k++] = 'a'; /* B on the page does nothing */
    g_open = k;
    memset(script + k, 'D', FAR), script[k] = 'd', k += FAR; /* pressed once, then held */
    script[k++] = 'a', script[k++] = 'B';
    memset(script + k, 'U', FAR), script[k] = 'u', k += FAR;
    script[k++] = 'b';
    memset(script + k, 'u', (size_t)rows), k += rows;
    script[k++] = 'a', script[k] = 0;
    CHECK(show(install, nn, script, look_list, &ok) == WM_RESUME && ok == 1, "Not now after the list: %d", ok);
    CHECK(g_after.sel == rows - 1 && !strcmp(g_after.s, p->s) && g_after.nrows == rows, "back from the list: row %d of %d", g_after.sel, g_after.nrows);
    for (int i = 0; i < nn; i++) snprintf(want + strlen(want), sizeof want - strlen(want), "*%s", g_notes[i]);
    snprintf(seen, sizeof seen, "%s", g_all);
    for (char *s = seen; *s; s++) if (*s == '|') *s = ' ';
    CHECK(same_words(seen, want), "the list shows\n%s\nnot\n%s", g_all, want);
    if (g_steps > g_most_steps) g_most_steps = g_steps;
    CHECK(g_steps ? g_bar0[1] > 0.0f && g_bar1[1] > g_bar0[1] : !g_bar0[1] && !g_bar1[1], "a list of %d notes that scrolls %d lines: its bar ends at %.1f, then %.1f",
          nn, g_steps, g_bar0[1], g_bar1[1]);
    CHECK(!g_steps || (fabsf(g_bar0[0] - LIST_Y0 - 1.0f) < 0.01f && fabsf(g_bar1[1] - LIST_Y1 + 1.0f) < 0.01f), "the bar goes from %.2f to %.2f", g_bar0[0], g_bar1[1]);
}

/* every length of list that up to twelve notes of one and two lines can make: the shortest that scrolls is a pixel too long */
static void lengths(void) {
    int ok, least = 99;
    g_wide = 1.055f;
    compose(NULL, 0, 1);
    for (int nn = 1; nn <= UPD_NOTES_MAX; nn++)
        for (int two = 0; two <= nn; two++) {
            for (int i = 0; i < nn; i++) snprintf(g_notes[i], sizeof g_notes[0], "%c %s", 'A' + i, i < two ? "note that is a little too long for one line of the page" : "short note"), g_np[i] = g_notes[i];
            show(1, nn, "a", look_prompt, &ok);
            walk(1, nn, &g_prompt);
            if (g_steps && g_steps < least) least = g_steps;
        }
    CHECK(least == 1, "no list that is one line too long");
}

static void round_of(int c) {
    char point[UPD_POINTS_MAX][UPD_POINT_MAX + 1];
    const int np = (int)rnd(UPD_POINTS_MAX + 1), nn = 1 + (int)rnd(UPD_NOTES_MAX), install = rnd(4) != 0;
    int ok = -1;
    g_wide = c % 3 ? 1.055f : 0.8f + 0.01f * (float)rnd(41);
    for (int i = 0; i < np; i++) words(point[i], 1 + (int)rnd(UPD_POINT_MAX));
    for (int i = 0; i < nn; i++) words(g_notes[i], rnd(8) ? 20 + (int)rnd(UPD_NOTE_MAX - 19) : 1 + (int)rnd(20)), g_np[i] = g_notes[i];
    compose(point, np, install);

    /* without notes: as before; a list without a note is no list */
    CHECK(show(install, rnd(2) ? -1 : 0, "a", look_prompt, &ok) == WM_RESUME && ok == 1, "Not now without notes: %d", ok);
    const Prompt was = g_prompt;
    CHECK(was.nrows == 1 + install && was.rh == 18.0f && !was.sel && !was.arrows, "without notes: %d rows, %.1f high, %d arrows", was.nrows, was.rh, was.arrows);
    const int shown = count(was.s, warpmenu_bullet());
    if (shown < np) { /* the last points left out: the size is that of the page with the others */
        compose(point, shown, install);
        g_t[3][0] = 0;
    }
    CHECK(was.sc == size_before(), "without notes the text is %.2f, before %.2f", was.sc, size_before());
    compose(point, np, install);
    if (install) CHECK(show(1, -1, "da", NULL, &ok) == WM_RESUME && ok == 2, "Update now without notes: %d", ok);

    /* with notes: the same words above the rows, one row more, nothing over it */
    const int rows = 2 + install;
    CHECK(show(install, nn, "a", look_prompt, &ok) == WM_RESUME && ok == 1, "Not now: %d", ok);
    const Prompt p = g_prompt;
    CHECK(same_words(p.s, was.s), "the third row changed the page's words:\n%s\n%s", was.s, p.s);
    CHECK(p.nrows == rows && !p.sel && !strcmp(p.row[rows - 1], "What's new") && !strcmp(p.row[0], install ? "Not now" : "OK") && p.arrows == 1,
          "%d rows, number %d selected, the last is %s, %d arrows", p.nrows, p.sel, p.row[rows - 1], p.arrows);
    CHECK(p.end <= p.top, "the text ends at %.1f, the rows begin at %.1f", p.end, p.top);
    CHECK(p.rh == 18.0f || (p.rh >= 12.0f && p.sc == 0.42f && p.end > 162.0f), "rows %.1f high beside text of %.2f that ends at %.1f", p.rh, p.sc, p.end);
    CHECK(p.sc <= was.sc && (rows == 3 || (p.sc == was.sc && p.rh == 18.0f)), "the text is %.2f, without notes %.2f", p.sc, was.sc);
    g_close_rows += p.rh < 18.0f;
    if (install) CHECK(show(1, nn, "da", NULL, &ok) == WM_RESUME && ok == 2, "Update now: %d", ok);

    walk(install, nn, &p);

    /* HOME while the list is open, Down held afterwards: the list stays where it was, and B leads back to Not now */
    static const char home[][8] = {"ddahba", "ddaHba", "dahba", "daHba"};
    CHECK(show(install, nn, home[(rows == 2) * 2 + rnd(2)], NULL, &ok) == WM_RESUME && ok == 1, "after HOME in the list: %d", ok);
    /* a key that is never seen released ends the page after 10 s, on the page and in the list: nothing chosen */
    if (c % 16 == 0) {
        CHECK(show(install, nn, "K", NULL, &ok) == WM_RESUME && ok == 0, "given up: %d", ok);
        CHECK(show(install, nn, rows == 3 ? "ddaK" : "daK", NULL, &ok) == WM_RESUME && ok == 0, "given up in the list: %d", ok);
    }
    CHECK(show(install, nn, rows == 3 ? "ddax" : "dax", NULL, &ok) == WM_APT_EXIT && ok == 0, "closed in the list: %d", ok);
}

/* what the document promises for a console: four points of about 50 characters stand on the page, beside rows of full height */
static void console_page(void) {
    static char point[UPD_POINTS_MAX][UPD_POINT_MAX + 1] = {
        "Fixed: the game froze when you chose Sound Output", "Fixed: buttons lost while the game saves",
        "Fixed: sounds going missing after many stages", "3D in the game's menus, and a Stronger 3D switch"};
    int ok;
    g_wide = 1.055f;
    g_np[0] = "One";
    for (int install = 0; install < 2; install++) {
        compose(point, 4, install);
        show(install, 1, "a", look_prompt, &ok);
        CHECK(count(g_prompt.s, warpmenu_bullet()) == 4 && g_prompt.rh == 18.0f && g_prompt.nrows == 2 + install,
              "a console's page: %d points, %d rows of %.1f", count(g_prompt.s, warpmenu_bullet()), g_prompt.nrows, g_prompt.rh);
    }
    /* longer points, of two lines each: as many as above two rows, and the rows give way */
    int close = 0;
    for (int two = 1; two <= UPD_POINTS_MAX; two++) {
        snprintf(point[two - 1], sizeof point[0], "Many more words make a much wider point, which now wraps");
        compose(point, 4, 1);
        show(1, -1, "a", look_prompt, &ok);
        const int without = count(g_prompt.s, warpmenu_bullet());
        show(1, 1, "a", look_prompt, &ok);
        CHECK(count(g_prompt.s, warpmenu_bullet()) == without && g_prompt.end <= g_prompt.top, "%d long points: %d of %d with a third row", two,
              count(g_prompt.s, warpmenu_bullet()), without);
        close += g_prompt.rh < 18.0f;
    }
    CHECK(close > 0, "no page whose rows give way");
}

int main(int argc, char **argv) {
    const int n = argc > 1 ? atoi(argv[1]) : 1000;
    console_page();
    lengths();
    for (g_case = 0; g_case < n; g_case++) round_of(g_case);
    CHECK(g_glyphs_most <= 640, "%d letters on a page: the bottom screen draws 640 (bottom_c3d.c UI_MENU_GLYPHS)", g_glyphs_most);
    CHECK(n < 1000 || (g_most_steps > 12 && g_close_rows > 20), "too few cases met");
    printf("update_page: %d rounds, %d checks, %d failed: the longest list scrolled %d lines, %d pages with rows closer than 18, at most %d "
           "letters on a page\n",
           n, g_checks, g_fail, g_most_steps, g_close_rows, g_glyphs_most);
    return g_fail != 0;
}

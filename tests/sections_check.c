/* Check of the Menu's place names (source/core/game/warp_targets.c): a stage's sections are numbered per
 * character, in the order the game leads him through them (which is not always act order), and a stage the character
 * plays in one section has no number; and the rows that begin at a place inside an act (WarpPlace). Host only, no game data; the same order is walked in the game itself by
 * tools/gates.sh section-order:
 *   clang -O2 -std=c11 -Wall -D_CRT_SECURE_NO_WARNINGS -Isource tests/sections_check.c source/core/game/warp_targets.c
 *     source/core/game/scene.c source/core/game/place_names.c -o build/tests/sections.exe && build/tests/sections.exe
 * Also the bottom screen's area names (source/core/game/place_names.c, t_areas).
 * Prints one line per check and "sections_check: N checks, 0 failed" (exit 1 on a failure). */
#include "../source/core/game/place_names.h"
#include "../source/core/game/warp_targets.h"
#include "../source/core/hw/mem.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the parts of mem.c / idle_skip.c that scene.c links against */
u8 g_ram_arr[RAM_SIZE + RAM_PAD];
u8 *g_ram = g_ram_arr;
u8 g_code_line[RAM_SIZE >> 5];
void mem_code_write(u32 a) { (void)a; }
void idle_skip_reset(void) {}
void dc_log(const char *fmt, ...) { (void)fmt; }

static int g_checks, g_fails;
static void check(int ok, const char *what) {
    g_checks++;
    if (!ok) g_fails++;
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
}

static const int k_chars[6] = {0, 2, 3, 5, 6, 7};

static int eq(const char *a, const char *b) { return a && b && !strcmp(a, b); }

static const char *name(int ch, int lv, int act) { return warp_place_name(ch, lv, act); }

static const char *label(int ch, int lv, int act) {
    static char b[4][48];
    static int k;
    char *o = b[k++ & 3];
    warp_section_label(ch, lv, act, o, sizeof b[0]);
    return o;
}

/* ^[A-Z][A-Za-z' .-]*( [1-9])?( \([A-Za-z]+\))?$, and the number at most max (0: no number allowed) */
static int letter(char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }
static int good_name(const char *s, int max) {
    char b[64];
    snprintf(b, sizeof b, "%s", s);
    size_t n = strlen(b);
    if (n >= 4 && b[n - 1] == ')') { /* " (Owner)" */
        char *o = strrchr(b, '(');
        if (!o || o < b + 2 || o[-1] != ' ' || o + 2 > b + n - 1) return 0;
        for (char *p = o + 1; p < b + n - 1; p++)
            if (!letter(*p)) return 0;
        o[-1] = 0;
        n = strlen(b);
    }
    if (n >= 3 && b[n - 2] == ' ' && b[n - 1] >= '0' && b[n - 1] <= '9') { /* " k" */
        if (b[n - 1] == '0' || b[n - 1] - '0' > max) return 0;
        b[n - 2] = 0;
        n -= 2;
    }
    if (!n || !(b[0] >= 'A' && b[0] <= 'Z') || b[n - 1] == ' ') return 0;
    for (size_t i = 0; i < n; i++)
        if (!letter(b[i]) && !strchr("' .-", b[i])) return 0;
    return !strstr(s, "act");
}

/* The acts of every character's every action stage, in the order he comes to them ("A": act 1 once more, after the act
 * before it: a section of its own, row act 1 | WT_AGAIN): written out here apart from the table under test (the trial
 * menu's start acts, the stages' act changes, console play logs). */
#ifndef AGAIN_OFF /* tests/run.sh: 1 with a copy of the table in which Amy's castle after the hall is no row (its one line) */
#define AGAIN_OFF 0
#endif
static const struct { int ch, lv; const char *acts; } k_played[] = {
    {0, 1, "01"}, {0, 2, "012"}, {0, 3, "01"}, {0, 4, "012"}, {0, 5, "01"}, {0, 6, "012"}, {0, 7, "012"},
    {0, 8, "012"}, {0, 9, "0231"}, {0, 10, "012"},
    {2, 2, "2"}, {2, 4, "0"}, {2, 6, "0"}, {2, 8, "2"}, {2, 9, "1"},
    {3, 4, "2"}, {3, 5, "2"}, {3, 6, "2"}, {3, 7, "1"}, {3, 9, "0"},
    {5, 3, AGAIN_OFF ? "12" : "12A"}, {5, 10, "0"}, {5, 12, "01"},
    {6, 1, "0"}, {6, 2, "0"}, {6, 5, "1"}, {6, 10, "2"}, {6, 12, "2"},
    {7, 1, "2"}, {7, 3, "1"}, {7, 8, "3"}, {7, 12, "0"},
};

/* every character, every action level: the sections are his story rows, each once, numbered 1..n in played order, one
 * section without a number; the Menu's list has them in the same order */
static int act_char(int act) { return act == (1 | WT_AGAIN) ? 'A' : '0' + act; }

static void t_numbering(void) {
    int ok = 1, nlv = 0;
    for (int c = 0; c < 6; c++) {
        int ch = k_chars[c], nrows = 0;
        WarpTarget list[64];
        const WarpTarget *t = warp_targets(ch, WT_ACTION, &nrows);
        for (int i = 0; i < nrows && i < 64; i++) list[i] = t[i];
        for (int lv = 0; lv <= 12; lv++) {
            const char *acts = "";
            for (size_t i = 0; i < sizeof k_played / sizeof k_played[0]; i++)
                if (k_played[i].ch == ch && k_played[i].lv == lv) acts = k_played[i].acts;
            const int n = (int)strlen(acts);
            nlv += n > 0;
            for (int act = 0; act < 0x18; act++) {
                const WarpTarget *r = warp_target_find(lv, act);
                const int story = r && r->cat == WT_ACTION && (r->story & WT_CH(ch));
                const char *at = strchr(acts, act_char(act));
                const int want = at ? (int)(at - acts) + 1 : 0;
                int m = -1, s = warp_section(ch, lv, act, &m);
                if (s != want || m != n || story != (want > 0)) {
                    ok = 0;
                    printf("     char %d %d,%d: section %d of %d, want %d of %d%s\n", ch, lv, act, s, m, want, n,
                           story != (want > 0) ? " (and the story row does not agree)" : "");
                }
                if (!s) continue;
                char nm[48];
                if (ch == 0 && lv == 9) { /* names, no numbers */
                    if (strpbrk(name(ch, lv, act), "0123456789") || strpbrk(label(ch, lv, act), "0123456789")) {
                        ok = 0;
                        printf("     char 0 9,%d: \"%s\" / \"%s\" has a number\n", act, name(ch, lv, act), label(ch, lv, act));
                    }
                    continue;
                }
                if (n == 1) snprintf(nm, sizeof nm, "%s", warp_level_name(lv));
                else snprintf(nm, sizeof nm, "%s %d", warp_level_name(lv), s);
                if (!eq(name(ch, lv, act), nm)) {
                    ok = 0;
                    printf("     char %d %d,%d: \"%s\", want \"%s\"\n", ch, lv, act, name(ch, lv, act), nm);
                }
                if ((n == 1) != !label(ch, lv, act)[0]) {
                    ok = 0;
                    printf("     char %d %d,%d: label \"%s\"\n", ch, lv, act, label(ch, lv, act));
                }
            }
            for (int i = 0, k = 0; i < nrows; i++)
                if (list[i].level == lv && (k >= n || act_char(list[i].act) != acts[k++])) {
                    ok = 0;
                    printf("     char %d level %d: the list's entry %d is act %d\n", ch, lv, k, list[i].act);
                }
        }
    }
    check(ok && nlv == sizeof k_played / sizeof k_played[0],
          "every character's sections: 1..n in played order, the list too, one section unnumbered");
}

static void t_cases(void) {
    int n = 0;
    check(eq(name(2, 9, 1), "Casinopolis") && warp_section(2, 9, 1, &n) == 1 && n == 1, "Tails: Casinopolis");
    check(eq(name(2, 6, 0), "Sky Deck") && eq(label(2, 6, 0), ""), "Tails: Sky Deck, no label");
    check(!warp_target_offered(2, 6, 1) && !warp_target_offered(2, 6, 2), "Tails: Sky Deck 2 and 3 not offered");
    check(warp_target_offered(2, 8, 2) && eq(name(2, 8, 2), "Ice Cap") && eq(label(2, 8, 2), ""),
          "Tails: his Ice Cap");
    check(eq(name(2, 2, 2), "Windy Valley") && eq(name(2, 4, 0), "Speed Highway"),
          "Tails: Windy Valley, Speed Highway");
    check(eq(name(0, 6, 2), "Sky Deck 3") && eq(label(0, 6, 2), "Section 3"), "Sonic: Sky Deck 3");
    check(eq(name(0, 3, 1), "Twinkle Park 2") && warp_section(0, 3, 1, &n) == 2 && n == 2,
          "Sonic: Twinkle Park 2 of 2");
    check(warp_section(0, 3, 2, &n) == 0 && !warp_target_offered(0, 3, 2), "Sonic: Twinkle Park's third is not his");
    g_warp_extras = 1;
    check(!warp_target_offered(0, 3, 2) && warp_target_offered(5, 3, 2) && eq(name(0, 3, 2), "Twinkle Park 2 (Amy)") &&
              eq(label(0, 3, 2), "Amy's section 2"),
          "Twinkle Park 2 (Amy): not offered to Sonic outside the story either (a black picture, he dies at once)");
    check(eq(name(0, 1, 2), "Emerald Coast (Big)") && eq(label(0, 1, 2), "Big's section"),
          "Sonic, outside the story: Emerald Coast (Big)");
    check(eq(name(0, 12, 0), "Hot Shelter 1 (Amy)"), "Sonic, outside the story: Hot Shelter 1 (Amy)");
    g_warp_extras = 0;
    check(eq(name(0, 9, 0), "Casinopolis main hall") && eq(name(0, 9, 2), "Sonic pinball table") &&
              eq(name(0, 9, 3), "Nights pinball table") && eq(name(0, 9, 1), "Casinopolis sewers"),
          "Sonic: the four parts of Casinopolis have names, no numbers");
    check(eq(label(0, 9, 0), "Main hall") && eq(label(0, 9, 2), "Sonic pinball table") &&
              eq(label(0, 9, 3), "Nights pinball table") && eq(label(0, 9, 1), "Sewers"),
          "Sonic: Casinopolis' rows in the menu");
    check(eq(label(0, 8, 2), "Section 3 (snowboard)") && eq(name(0, 8, 2), "Ice Cap 3"), "Sonic: Ice Cap 3, snowboard");
    check(eq(name(5, 3, 1), "Twinkle Park 1") && eq(name(5, 3, 2), "Twinkle Park 2") && eq(label(5, 3, 2), "Section 2"),
          "Amy: Twinkle Park 1 and 2");
    if (AGAIN_OFF) check(!warp_target_offered(5, 3, 1 | WT_AGAIN) && !warp_place(5, 3, 1 | WT_AGAIN) &&
                             warp_section(5, 3, 1, &n) == 1 && n == 2, "Twinkle Park 3 off: Amy has two sections again");
    else check(eq(name(5, 3, 1 | WT_AGAIN), "Twinkle Park 3") && eq(label(5, 3, 1 | WT_AGAIN), "Section 3") &&
              warp_target_offered(5, 3, 1 | WT_AGAIN) && !warp_target_offered(0, 3, 1 | WT_AGAIN) &&
              !warp_target_offered(7, 3, 1 | WT_AGAIN) && warp_section(0, 3, 1 | WT_AGAIN, &n) == 0 && n == 2,
          "Twinkle Park 3, the castle after the hall of mirrors: Amy's alone");
    check(eq(name(5, 10, 0), "Final Egg") && eq(name(5, 12, 1), "Hot Shelter 2"), "Amy: Final Egg, Hot Shelter 2");
    check(eq(name(6, 10, 2), "Final Egg") && eq(name(6, 12, 2), "Hot Shelter"), "Gamma: Final Egg, Hot Shelter");
    check(eq(name(7, 8, 3), "Ice Cap") && eq(label(7, 8, 3), "") && eq(name(7, 3, 1), "Twinkle Park"), "Big: Ice Cap");
    check(eq(name(3, 4, 2), "Speed Highway") && eq(name(3, 9, 0), "Casinopolis") && eq(name(3, 5, 2), "Red Mountain") &&
              eq(name(3, 7, 1), "Lost World") && eq(name(3, 6, 2), "Sky Deck"),
          "Knuckles: five stages, unnumbered");
    check(eq(name(0, 26, 1), "Station Square 2") && eq(label(3, 33, 3), "Area 4") &&
              eq(name(2, 29, 0), "Egg Carrier out 1"),
          "fields: areas");
    check(eq(name(3, 18, 1), "Chaos 6") && eq(label(3, 18, 1), "") && eq(name(0, 17, 0), "Chaos 4"),
          "bosses: their name, no label");
    check(eq(name(0, 35, 0), "Twinkle Circuit") && eq(label(0, 35, 0), "") && eq(name(2, 36, 0), "Sky Chase 1") &&
              eq(name(0, 39, 0), "SS Chao Garden"),
          "sub-games and Chao areas: their names");
    check(eq(name(0, 35, 1), "Twinkle Circuit course 1") && eq(label(0, 35, 1), "Course 1") &&
              eq(name(0, 35, 5), "Twinkle Circuit course 5") && eq(label(0, 35, 5), "Course 5"),
          "Twinkle Circuit's other courses: course 1 to 5");
    check(eq(name(0, 38, 1), "Sand Hill 2") && eq(label(0, 38, 1), ""), "Sand Hill's one other entry: no label");
    check(eq(name(0, 11, 0), "Level 11") || eq(name(0, 11, 0), "Hot Shelter") ||
              (name(0, 11, 0)[0] && !strstr(name(0, 11, 0), " 0") && !strstr(name(0, 11, 0), "act")),
          "a level outside the table: its name, no internal act number");
    const char *a = name(0, 6, 2), *b = name(0, 6, 2);
    check(eq(a, b), "names are stable between calls");
}

/* each character's Action stages, written out (story order, as the menu lists them): a stray story bit fails here */
static void t_lists(void) {
    static const struct {
        int ch;
        const char *want;
    } k_lists[] = {
        {0, "1,0 1,1 2,0 2,1 2,2 9,0 9,2 9,3 9,1 8,0 8,1 8,2 3,0 3,1 4,0 4,1 4,2 5,0 5,1 6,0 6,1 6,2 7,0 7,1 7,2 "
            "10,0 10,1 10,2"},
        {2, "2,2 9,1 8,2 6,0 4,0"},
        {3, "4,2 9,0 5,2 7,1 6,2"},
        {5, AGAIN_OFF ? "3,1 3,2 12,0 12,1 10,0" : "3,1 3,2 3,17 12,0 12,1 10,0"},
        {6, "10,2 1,0 2,0 5,1 12,2"},
        {7, "3,1 8,3 1,2 12,0"},
    };
    for (int i = 0; i < 6; i++) {
        char got[256] = "";
        int k = 0;
        const WarpTarget *t = warp_targets(k_lists[i].ch, WT_ACTION, &k);
        for (int j = 0; j < k; j++)
            snprintf(got + strlen(got), sizeof got - strlen(got), "%s%d,%d", j ? " " : "", t[j].level, t[j].act);
        char what[64];
        snprintf(what, sizeof what, "%s's Action stages, written out", warp_char_name(k_lists[i].ch));
        if (!eq(got, k_lists[i].want)) printf("     got  %s\n     want %s\n", got, k_lists[i].want);
        check(eq(got, k_lists[i].want), what);
    }
    /* and the counts the menu shows ("3 sections"), per stage */
    int n = 0;
    check(warp_section(0, 9, 1, &n) == 4 && n == 4 && warp_section(0, 1, 1, &n) == 2 && n == 2 &&
              warp_section(0, 5, 1, &n) == 2 && n == 2 && warp_section(0, 10, 2, &n) == 3 && n == 3,
          "Sonic's counts: Casinopolis 4, Emerald Coast 2, Red Mountain 2, Final Egg 3");
    check(warp_section(6, 1, 0, &n) == 1 && n == 1 && warp_section(7, 1, 2, &n) == 1 && n == 1 &&
              warp_section(7, 12, 0, &n) == 1 && n == 1 && warp_section(5, 12, 0, &n) == 1 && n == 2,
          "Gamma's and Big's one section, Amy's Hot Shelter 1 of 2");
}

/* the rows that begin at a place inside an act: which, for whom, and the row a player is in by the restart point */
static void t_places(void) {
    int ok = 1, n = 0;
    for (int ch = 0; ch < 8; ch++)
        for (int lv = 0; lv < 43; lv++)
            for (int act = 0; act < 0x20; act++) {
                const WarpPlace *p = warp_place(ch, lv, act);
                if (!p) continue;
                n++;
                const WarpTarget *t = warp_target_find(lv, act);
                ok &= t && t->cat == WT_ACTION && (t->story & WT_CH(ch)) && p->in < 8 && (act < 8 || act == (p->in | WT_AGAIN));
            }
    const WarpPlace *ice = warp_place(0, 8, 2), *tp = warp_place(5, 3, 1 | WT_AGAIN);
    check(ok && n == 2 - AGAIN_OFF && ice && ice->in == 1 && (AGAIN_OFF ? !tp : tp && tp->in == 1), "two places: Sonic's Ice Cap 3, Amy's Twinkle Park 3");
    if (!ice) return;
    WarpRestart r = {8 << 8 | 1, 1, {ice->pos[0] + 20, ice->pos[1], ice->pos[2] - 20}};
    check(warp_row_act(0, 8, 1, &r) == 2, "begun at the end of the cave: Ice Cap 3");
    check(warp_row_act(2, 8, 1, &r) == 1 && warp_row_act(0, 8, 2, &r) == 2 && warp_row_act(0, 8, 0, &r) == 0,
          "another character, another act: the game's act");
    r.valid = 0;
    check(warp_row_act(0, 8, 1, &r) == 1, "no restart point: the game's act");
    WarpRestart f = {8 << 8 | 1, 1, {1060, 336, 280}}, o = {2 << 8 | 1, 1, {0, 0, 0}};
    check(warp_row_act(0, 8, 1, &f) == 1, "come into the cave from Ice Cap 1: Ice Cap 2 to its end");
    memcpy(o.pos, ice->pos, sizeof o.pos);
    check(warp_row_act(0, 8, 1, &o) == 1, "a restart point of another level: the game's act");
    WarpRestart a = {3 << 8 | 1, 1, {350, 100, 550}}, b = {3 << 8 | 1, 1, {723, 70, -358}};
    check(warp_row_act(5, 3, 1, &a) == (AGAIN_OFF ? 1 : 1 | WT_AGAIN) && warp_row_act(5, 3, 1, &b) == 1 && warp_row_act(7, 3, 1, &a) == 1,
          "Amy's castle: section 3 after the hall, 1 before it; Big's is one");
}

/* every name and label offered to any character, with and without the extras */
static void t_offered(void) {
    int ok = 1, nn = 0;
    for (int x = 0; x < 2; x++) {
        g_warp_extras = x;
        for (int c = 0; c < 6; c++)
            for (int cat = 0; cat < WT_NCAT; cat++) {
                int k = 0;
                const WarpTarget *t = warp_targets(k_chars[c], cat, &k);
                for (int i = 0; i < k; i++) {
                    int n = 0, s = warp_section(k_chars[c], t[i].level, t[i].act, &n);
                    int max = t[i].cat == WT_FIELD ? 6 : s ? n : 4; /* 4: the owner's count (at most 4) */
                    const char *nm = name(k_chars[c], t[i].level, t[i].act);
                    const char *lb = label(k_chars[c], t[i].level, t[i].act);
                    /* the stage and field names by the pattern; the others (Chaos 0, E-101 mkII, Sky Chase 1, the
                     * Twinkle Circuit courses) keep their own names: no internal act number there either */
                    int pat = t[i].cat == WT_ACTION || t[i].cat == WT_FIELD;
                    nn++;
                    if ((pat ? !good_name(nm, max) : (!nm[0] || strstr(nm, "act") != NULL)) || strlen(nm) > 31 ||
                        strstr(lb, "act") || strstr(lb, " 0")) {
                        ok = 0;
                        printf("     char %d %d,%d: \"%s\" / \"%s\"\n", k_chars[c], t[i].level, t[i].act, nm, lb);
                    }
                }
            }
    }
    g_warp_extras = 0;
    check(ok && nn > 100, "every offered name: a capital, words, at most one number within the count, no \"act\"");
}

/* The bottom screen's area names (place_names.c): the three the owner chose, and nothing else; every name fits the
 * caption, is printable and a capital first; the same place gives the same pointer (the caption redraws on a new
 * pointer); no other level or act has one. */
static void t_areas(void) {
    static const struct { s32 lv, act; const char *nm; } want[] = {
        {26, 2, "Sewer"}, {33, 2, "Jungle"}, {34, 1, "Altar"},
    };
    const int nw = (int)(sizeof want / sizeof want[0]);
    int ok = 1;
    for (int i = 0; i < nw; i++) {
        const char *a = place_area_name(want[i].lv, want[i].act), *b = place_area_name(want[i].lv, want[i].act);
        if (!a || strcmp(a, want[i].nm) || a != b) {
            ok = 0;
            printf("     %d,%d: \"%s\"\n", (int)want[i].lv, (int)want[i].act, a ? a : "(none)");
        }
    }
    check(ok, "the three named areas: Sewer, Jungle, Altar");
    int bad = 0, named = 0;
    for (s32 lv = -1; lv < 64; lv++)
        for (s32 act = -1; act < 8; act++) {
            const char *a = place_area_name(lv, act);
            if (!a) continue;
            named++;
            int listed = 0;
            for (int i = 0; i < nw; i++) listed |= want[i].lv == lv && want[i].act == act;
            size_t n = strlen(a);
            int good = listed && n > 0 && n <= PLACE_NAME_MAX && a[0] >= 'A' && a[0] <= 'Z';
            for (size_t k = 0; k < n; k++) good &= a[k] >= 0x20 && a[k] <= 0x7E;
            if (!good) {
                bad++;
                printf("     %d,%d: \"%s\"\n", (int)lv, (int)act, a);
            }
        }
    check(!bad && named == nw, "no other level or act has an area name; each fits 32 letters, printable, a capital");
    check(!place_area_name(26, 0) && !place_area_name(26, 1) && !place_area_name(26, 5) && !place_area_name(34, 0) &&
              !place_area_name(34, 2) && !place_area_name(29, 1) && !place_area_name(32, 0) &&
              !place_area_name(29, 0) && !place_area_name(33, 0) && !place_area_name(26, 3) &&
              !place_area_name(26, 4) && !place_area_name(33, 1) && !place_area_name(33, 3) &&
              !place_area_name(1, 0) && !place_area_name(39, 0),
          "every other field area (Station Square, Mystic Ruins, Egg Carrier, the Past), stages and Chao areas: none "
          "(the field's or level's name stands)");
}

int main(void) {
    t_numbering();
    t_cases();
    t_lists();
    t_places();
    t_offered();
    t_areas();
    printf("sections_check: %d checks, %d failed\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}

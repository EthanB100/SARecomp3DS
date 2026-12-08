/* Check that every area name of the bottom screen's caption (source/core/game/place_names.c) is unmistakable across
 * the whole game. A listed area's name is shown alone (bottom_info.c, bottom_place_name), so a player must not be able
 * to read it as another place: "Station" in the Mystic Ruins read as Station Square's station. The rule, compared
 * word by word and case-insensitively:
 *   - no two areas share a name;
 *   - no area's name is a word, or a run of words, of another place's name, and no other place's name is one of the
 *     area's: other areas, every level name scene_level_name gives, the Menu's level names (warp_level_name), and the
 *     fixed captions of bottom_place_name ("Egg Carrier", "Sky Chase", "Chao Garden": kept in step by hand below).
 * The table is also pinned to the three areas the project's owner chose (Sewer, Jungle, Altar), so that a change is a
 * deliberate one. The old table (with {33, 0, "Station"} and {29, 0, "Deck"}) fails both. Host only, no game data:
 *   clang -O2 -std=c11 -Wall -D_CRT_SECURE_NO_WARNINGS -Isource tests/place_names_check.c source/core/game/place_names.c
 *     source/core/game/scene.c source/core/game/warp_targets.c -o build/tests/place_names.exe
 * Prints one line per failure and "place_names_check: N names, M other names, K failed" (exit 1 on a failure). */
#include "../source/core/game/place_names.h"
#include "../source/core/game/scene.h"
#include "../source/core/game/warp_targets.h"
#include "../source/core/hw/mem.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

/* the parts of mem.c / idle_skip.c that scene.c links against */
u8 g_ram_arr[RAM_SIZE + RAM_PAD];
u8 *g_ram = g_ram_arr;
u8 g_code_line[RAM_SIZE >> 5];
void mem_code_write(u32 a) { (void)a; }
void idle_skip_reset(void) {}
void dc_log(const char *fmt, ...) { (void)fmt; }

/* bottom_place_name's own captions besides scene_level_name's (bottom_info.c) */
static const char *const k_fixed[] = {"Egg Carrier", "Sky Chase", "Chao Garden"};

#define MAXW 8
typedef struct {
    int n;
    char w[MAXW][32];
} Words;

/* split into lower-case words: letters, digits and apostrophes; everything else separates */
static void words(const char *s, Words *o) {
    o->n = 0;
    int k = -1;
    for (; *s; s++) {
        int c = (unsigned char)*s;
        if (isalnum(c) || c == '\'') {
            if (k < 0) {
                if (o->n == MAXW) return;
                k = 0;
            }
            if (k < 31) o->w[o->n][k++] = (char)tolower(c);
        } else if (k >= 0) {
            o->w[o->n++][k] = 0;
            k = -1;
        }
    }
    if (k >= 0) o->w[o->n++][k] = 0;
}

/* a's words appear as a run in b's */
static int run_of(const Words *a, const Words *b) {
    if (!a->n) return 0;
    for (int i = 0; i + a->n <= b->n; i++) {
        int m = 1;
        for (int j = 0; j < a->n && m; j++) m = !strcmp(a->w[j], b->w[i + j]);
        if (m) return 1;
    }
    return 0;
}

static int clash(const char *a, const char *b) {
    Words x, y;
    words(a, &x);
    words(b, &y);
    return run_of(&x, &y) || run_of(&y, &x);
}

int main(void) {
    struct {
        s32 lv, act;
        const char *nm;
    } area[64];
    int na = 0;
    for (s32 lv = 0; lv < 64; lv++)
        for (s32 act = 0; act < 8; act++) {
            const char *a = place_area_name(lv, act);
            if (a && na < 64) area[na].lv = lv, area[na].act = act, area[na++].nm = a;
        }
    const char *other[160];
    int no = 0;
    for (u32 lv = 0; lv < 64; lv++) {
        const char *s = scene_level_name(lv);
        if (s) other[no++] = s;
        s = warp_level_name((int)lv);
        if (s && strcmp(s, "?")) other[no++] = s;
    }
    for (unsigned i = 0; i < sizeof k_fixed / sizeof k_fixed[0]; i++) other[no++] = k_fixed[i];

    int fails = 0;
    for (int i = 0; i < na; i++) {
        for (int j = i + 1; j < na; j++)
            if (clash(area[i].nm, area[j].nm)) {
                fails++;
                printf("FAIL area %d,%d \"%s\" and area %d,%d \"%s\": one could be read as the other\n",
                       (int)area[i].lv, (int)area[i].act, area[i].nm, (int)area[j].lv, (int)area[j].act, area[j].nm);
            }
        for (int j = 0; j < no; j++)
            if (clash(area[i].nm, other[j])) {
                fails++;
                printf("FAIL area %d,%d \"%s\" could be read as \"%s\"\n", (int)area[i].lv, (int)area[i].act,
                       area[i].nm, other[j]);
            }
    }
    /* the owner's table: these three rows, nothing else */
    static const struct {
        s32 lv, act;
        const char *nm;
    } pin[] = {{26, 2, "Sewer"}, {33, 2, "Jungle"}, {34, 1, "Altar"}};
    int npin = (int)(sizeof pin / sizeof pin[0]), pinned = na == npin;
    for (int i = 0; i < npin && pinned; i++) {
        const char *a = place_area_name(pin[i].lv, pin[i].act);
        pinned = a && !strcmp(a, pin[i].nm);
    }
    if (!pinned) {
        fails++;
        printf("FAIL the table is not the owner's three rows (Sewer 26,2; Jungle 33,2; Altar 34,1): %d rows\n", na);
    }
    /* the rule's own check: it catches the fault it was written for */
    if (!clash("Station", "Station Square") || !clash("Deck", "Sky Deck") || clash("Hotel", "Station Square") ||
        clash("Egg", "Eggman's base")) {
        fails++;
        printf("FAIL the word comparison itself\n");
    }
    printf("place_names_check: %d names, %d other names, %d failed\n", na, no, fails);
    return fails ? 1 : 0;
}

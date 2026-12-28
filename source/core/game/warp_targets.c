/* The warp targets (warp_targets.h). Evidence: the game's
 * start-position tables (one per character, pointers at 0x8C04FA6C and
 * 0x8C04FB80-0x8C04FB8C), the disc's SET files per character letter, and the
 * warp bot's probe runs (docs/COVERAGE.md; Big's Chaos 6 and
 * Tails' Ice Cap 3 still need a probe, Ice Cap 3 only from other levels). Perfect Chaos: two scenes play first, EV00FD
 * (8,774 fields) and, after a moment of control, EV00FF (5,272 fields): 3 minutes 54 seconds at full speed (counted on
 * the PC, 2026-12-23), each ended by START; then the fight. (A bot's probe that gave up before their end once called it
 * "cutscenes only".) Sonic's extras: a bot chain
 * (SA_WARP=0:s@300;12,0@2500;...;38,1@1500, blank card) played every one; Hot Shelter 2-4 and Final Egg 4 showed
 * Sonic in a black void (no level for him there): marked bad, never offered.
 * Sections per character: the trial tables' start acts and the SET files per character letter give each
 * character's sections (Tails' Sky Deck 2-3 sets are stubs of 58 and 7 objects: not his, not offered); Sonic's own
 * story logs show his Twinkle Park as two sections (the goal in act 2, then Station Square), so the third is Amy's
 * alone (as Sonic the picture stays black, he falls and is dead after 72 fields, every life: marked bad); Tails' Ice
 * Cap 3 (his snowboard race) was played by the bot on the PC (3,000 fields in gameplay, no death). A section is
 * numbered among the character's own, in the order the game leads that character through them: k_start and k_way
 * below, warp_section.
 *
 * direct_from: the same-level steps the probes ran (act k to k+1 in every
 * multi-act stage and field, Ice Cap 3 back to 2); Ice Cap 2 to 3 broke. The
 * machine makes only the fields' steps directly (warp_targets.h). */
#include "core/game/warp_targets.h"
#include "core/game/scene.h"

#include <stdio.h>
#include <string.h>

#define S WT_CH(0)
#define T WT_CH(2)
#define K WT_CH(3)
#define A WT_CH(5)
#define E WT_CH(6)
#define B WT_CH(7)
#define D(k) (1u << (k)) /* direct from act k */

int g_warp_extras;

/* level, act, category, story, extra, probe, bad, direct_from, level name, note */
static const WarpTarget k_t[] = {
    /* action stages */
    {1, 0, WT_ACTION, S | E, 0, 0, 0, 0, "Emerald Coast", NULL},
    {1, 1, WT_ACTION, S, 0, 0, T, D(0), "Emerald Coast", NULL},
    {1, 2, WT_ACTION, B, S, 0, 0, D(1), "Emerald Coast", NULL},
    {2, 0, WT_ACTION, S | E, 0, 0, 0, 0, "Windy Valley", NULL},
    {2, 1, WT_ACTION, S, 0, 0, 0, D(0), "Windy Valley", NULL},
    {2, 2, WT_ACTION, S | T, 0, 0, 0, D(1), "Windy Valley", NULL},
    {3, 0, WT_ACTION, S, 0, 0, 0, 0, "Twinkle Park", NULL},
    {3, 1, WT_ACTION, S | A | B, 0, 0, 0, D(0), "Twinkle Park", NULL},
    {3, 2, WT_ACTION, A, 0, 0, S, D(1), "Twinkle Park", NULL},
    {3, 1 | WT_AGAIN, WT_ACTION, A, 0, 0, 0, 0, "Twinkle Park", NULL}, /* after the hall; 0 for A: two sections again */
    {4, 0, WT_ACTION, S | T, 0, 0, 0, 0, "Speed Highway", NULL},
    {4, 1, WT_ACTION, S, 0, 0, 0, D(0), "Speed Highway", NULL},
    {4, 2, WT_ACTION, S | K, 0, 0, 0, D(1), "Speed Highway", NULL},
    {5, 0, WT_ACTION, S, 0, 0, 0, 0, "Red Mountain", NULL},
    {5, 1, WT_ACTION, S | E, 0, 0, 0, D(0), "Red Mountain", NULL},
    {5, 2, WT_ACTION, K, 0, 0, 0, 0, "Red Mountain", NULL},
    {6, 0, WT_ACTION, S | T, 0, 0, 0, 0, "Sky Deck", NULL},
    {6, 1, WT_ACTION, S, 0, 0, 0, D(0), "Sky Deck", NULL},
    {6, 2, WT_ACTION, S | K, 0, 0, 0, D(1), "Sky Deck", NULL},
    {7, 0, WT_ACTION, S, 0, 0, 0, 0, "Lost World", NULL},
    {7, 1, WT_ACTION, S | K, 0, 0, 0, D(0), "Lost World", NULL},
    {7, 2, WT_ACTION, S, 0, 0, 0, D(1), "Lost World", NULL},
    {8, 0, WT_ACTION, S, 0, 0, 0, 0, "Ice Cap", NULL},
    {8, 1, WT_ACTION, S, 0, 0, 0, D(0) | D(2), "Ice Cap", NULL},
    {8, 2, WT_ACTION, S | T, 0, 0, 0, 0, "Ice Cap", "The snowboard race"},
    {8, 3, WT_ACTION, B, 0, 0, 0, 0, "Ice Cap", NULL},
    {9, 0, WT_ACTION, S | K, 0, 0, 0, 0, "Casinopolis", NULL},
    {9, 1, WT_ACTION, S | T, 0, 0, 0, D(0), "Casinopolis", NULL},
    {9, 2, WT_ACTION, S, 0, 0, 0, D(1), "Casinopolis", "Pinball table"},
    {9, 3, WT_ACTION, S, 0, 0, 0, D(2), "Casinopolis", "Pinball table"},
    {10, 0, WT_ACTION, S | A, 0, 0, 0, 0, "Final Egg", NULL},
    {10, 1, WT_ACTION, S, 0, 0, 0, D(0), "Final Egg", NULL},
    {10, 2, WT_ACTION, S | E, 0, 0, 0, D(1), "Final Egg", NULL},
    {10, 3, WT_ACTION, 0, 0, 0, S, D(2), "Final Egg", NULL},
    {12, 0, WT_ACTION, A | B, S, 0, 0, 0, "Hot Shelter", NULL},
    {12, 1, WT_ACTION, A, 0, 0, S, D(0), "Hot Shelter", NULL},
    {12, 2, WT_ACTION, E, 0, 0, S, D(1), "Hot Shelter", NULL},
    {12, 3, WT_ACTION, 0, 0, 0, S, D(2), "Hot Shelter", NULL},
    /* bosses */
    {15, 0, WT_BOSS, S, 0, 0, 0, 0, "Chaos 0", NULL},
    {16, 0, WT_BOSS, K, S, 0, 0, 0, "Chaos 2", NULL},
    {17, 0, WT_BOSS, S | T | K, 0, 0, 0, 0, "Chaos 4", NULL},
    {18, 0, WT_BOSS, S, 0, B, 0, 0, "Chaos 6", NULL},
    {18, 1, WT_BOSS, K, 0, 0, 0, 0, "Chaos 6", NULL},
    {19, 0, WT_BOSS, S, 0, 0, 0, 0, "Perfect Chaos",
     "Two cutscenes first (about 4 minutes; START skips them), then the fight"},
    {20, 0, WT_BOSS, S | T, 0, 0, 0, 0, "Egg Hornet", NULL},
    {21, 0, WT_BOSS, T, 0, 0, 0, 0, "Egg Walker", NULL},
    {22, 0, WT_BOSS, S, 0, 0, 0, 0, "Egg Viper", NULL},
    {23, 0, WT_BOSS, A, 0, 0, 0, 0, "ZERO", NULL},
    {24, 0, WT_BOSS, E, 0, 0, 0, 0, "E-101 Beta", NULL},
    {25, 0, WT_BOSS, E, 0, 0, 0, 0, "E-101 mkII", NULL},
    /* adventure fields (areas) */
    {26, 0, WT_FIELD, WT_ALL, 0, 0, 0, 0, "Station Square", NULL},
    {26, 1, WT_FIELD, WT_ALL, 0, 0, 0, D(0), "Station Square", NULL},
    {26, 2, WT_FIELD, WT_ALL, 0, 0, 0, D(1), "Station Square", NULL},
    {26, 3, WT_FIELD, WT_ALL, 0, 0, 0, D(2), "Station Square", NULL},
    {26, 4, WT_FIELD, WT_ALL, 0, 0, 0, D(3), "Station Square", NULL},
    {26, 5, WT_FIELD, WT_ALL, 0, 0, 0, D(4), "Station Square", NULL},
    {29, 0, WT_FIELD, WT_ALL, 0, 0, 0, 0, "Egg Carrier out", NULL},
    {29, 1, WT_FIELD, WT_ALL, 0, 0, 0, D(0), "Egg Carrier out", NULL},
    {29, 2, WT_FIELD, WT_ALL, 0, 0, 0, D(1), "Egg Carrier out", NULL},
    {29, 3, WT_FIELD, WT_ALL, 0, 0, 0, D(2), "Egg Carrier out", NULL},
    {29, 4, WT_FIELD, WT_ALL, 0, 0, 0, D(3), "Egg Carrier out", NULL},
    {29, 5, WT_FIELD, 0, 0, 0, WT_ALL, D(4), "Egg Carrier out", NULL},
    {32, 0, WT_FIELD, WT_ALL, 0, 0, 0, 0, "Egg Carrier in", NULL},
    {32, 1, WT_FIELD, WT_ALL, 0, 0, 0, D(0), "Egg Carrier in", NULL},
    {32, 2, WT_FIELD, WT_ALL, 0, 0, 0, D(1), "Egg Carrier in", NULL},
    {32, 3, WT_FIELD, WT_ALL, 0, 0, 0, D(2), "Egg Carrier in", NULL},
    {32, 4, WT_FIELD, WT_ALL, 0, 0, 0, D(3), "Egg Carrier in", NULL},
    {32, 5, WT_FIELD, WT_ALL & ~E, 0, 0, E, D(4), "Egg Carrier in", NULL},
    {33, 0, WT_FIELD, WT_ALL, 0, 0, 0, 0, "Mystic Ruins", NULL},
    {33, 1, WT_FIELD, WT_ALL, 0, 0, 0, D(0), "Mystic Ruins", NULL},
    {33, 2, WT_FIELD, WT_ALL, 0, 0, 0, D(1), "Mystic Ruins", NULL},
    {33, 3, WT_FIELD, WT_ALL, 0, 0, 0, D(2), "Mystic Ruins", NULL},
    {34, 0, WT_FIELD, WT_ALL, 0, 0, 0, 0, "The Past", NULL},
    {34, 1, WT_FIELD, WT_ALL, 0, 0, 0, D(0), "The Past", NULL},
    {34, 2, WT_FIELD, WT_ALL, 0, 0, 0, D(1), "The Past", NULL},
    /* sub-games */
    {35, 0, WT_SUBGAME, WT_ALL, 0, 0, 0, 0, "Twinkle Circuit", NULL},
    {35, 1, WT_SUBGAME, 0, S, 0, 0, D(0), "Twinkle Circuit", NULL},
    {35, 2, WT_SUBGAME, 0, S, 0, 0, D(1), "Twinkle Circuit", NULL},
    {35, 3, WT_SUBGAME, 0, S, 0, 0, D(2), "Twinkle Circuit", NULL},
    {35, 4, WT_SUBGAME, 0, S, 0, 0, D(3), "Twinkle Circuit", NULL},
    {35, 5, WT_SUBGAME, 0, S, 0, 0, D(4), "Twinkle Circuit", NULL},
    {36, 0, WT_SUBGAME, S | T, 0, 0, 0, 0, "Sky Chase 1", NULL},
    {37, 0, WT_SUBGAME, S | T, 0, 0, 0, 0, "Sky Chase 2", NULL},
    {38, 0, WT_SUBGAME, S | T, 0, 0, 0, 0, "Sand Hill", NULL},
    {38, 1, WT_SUBGAME, 0, S, 0, 0, 0, "Sand Hill", NULL},
    {0, 0, WT_SUBGAME, A, 0, 0, S, 0, "Hedgehog Hammer", NULL},
    {0, 1, WT_SUBGAME, 0, 0, 0, S, 0, "Hedgehog Hammer", NULL},
    /* Chao areas */
    {39, 0, WT_CHAO, S | T | K | A, 0, E | B, 0, 0, "SS Chao Garden", "Blank card: hatch an egg first"},
    {40, 0, WT_CHAO, S | K | E, 0, T | A | B, 0, 0, "EC Chao Garden", "Blank card: hatch an egg first"},
    {41, 0, WT_CHAO, S | K | B, 0, T | A | E, 0, 0, "MR Chao Garden", "Blank card: hatch an egg first"},
    {42, 0, WT_CHAO, S | T, 0, K | A | E | B, 0, 0, "Chao Race", "Needs a Chao from the SS garden"},
};
#define NT ((int)(sizeof k_t / sizeof k_t[0]))

/* The rows that begin inside an act: row level and act, for whom, the act that is loaded, the place, the direction.
 * Ice Cap 3 as Sonic: in the tunnel at the end of the cave, on the way to the gate to the third act (within 40 units of
 * 481, 366, -202 in the game's Ice Cap program, which stops the cave's music and the clock there). Behind it stands the
 * wooden stand with the board (145, 390, -38), and running into that starts the avalanche. The act's own start is on the
 * board already: a level load of the act leaves all of that out. Far enough before the gate for the cave's music, which
 * the act asks for ten steps after its start, to be stopped by the gate as when he comes from the cave.
 * Twinkle Park as Amy, the castle after the hall of mirrors: the hall's way out, where the castle's only save point is
 * (351, 100, 555). */
static const WarpPlace k_place[] = {
    {8, 2, S, 1, {700.0f, 335.0f, -203.0f}, 0x96C0},
    {3, 1 | WT_AGAIN, A, 1, {350.0f, 100.0f, 550.0f}, 0xC000},
};

static int is_char(int ch) { return ch == 0 || ch == 2 || ch == 3 || ch == 5 || ch == 6 || ch == 7; }

static int offered(const WarpTarget *t, int ch) {
    if (!is_char(ch)) return 0;
    u32 m = WT_CH(ch);
    if (t->bad & m) return 0;
    return (t->story & m) || (g_warp_extras && (t->extra & m));
}

/* Story order: the levels of each character's story, in the order they are played (menu order; levels not in
 * the list, the extras and fields, follow in table order; a stage's sections in played order, k_way). The ids are the
 * table's level numbers. Stages: StrategyWiki "Sonic Adventure/Table of Contents" and the character pages (the
 * per-character stage lists, Sky Chase and Sand Hill included) and its Sonic pages for the bosses (Chaos 0 in the
 * prologue, Egg Hornet at the end of Emerald Coast, Chaos 4 after Ice Cap). The other characters' boss positions
 * are from memory of the DC story (the second source, the Sonic Wiki, blocked automated access): Egg Hornet
 * after Windy Valley (Tails), Chaos 2 after Casinopolis (Knuckles), ZERO after Final Egg (Amy), E-101 Beta
 * after Final Egg and mkII last (Gamma), Chaos 6 then Egg Viper (Sonic); Perfect Chaos last (the Last Story). */
static const u8 k_story[8][24] = {
    /* Sonic */ {15, 1, 20, 2, 9, 8, 17, 36, 3, 4, 5, 37, 6, 7, 10, 18, 22, 19, 0}, /* Perfect Chaos: the Last Story */
    /* 1 (unused) */ {0},
    /* Tails */ {2, 20, 9, 8, 17, 36, 38, 37, 6, 4, 21, 0},
    /* Knuckles */ {4, 9, 16, 5, 7, 17, 6, 18, 0},
    /* 4 (unused) */ {0},
    /* Amy */ {3, 12, 10, 23, 0},
    /* Gamma */ {10, 24, 1, 2, 5, 12, 25, 0},
    /* Big */ {3, 8, 1, 12, 18, 0},
};

static int story_rank(int ch, int level) {
    for (int i = 0; i < 24 && k_story[ch][i]; i++)
        if (k_story[ch][i] == level) return i;
    return 100;
}

/* The order of a stage's sections: the game's own ways, per character. k_start: the act the game starts each stage
 * in, -1 where the character has no such stage; read in the trial menu's lists (level * 256 + act: Sonic 0x8C1BF040,
 * Tails 0x8C1BF054, Knuckles 0x8C1BF05E, Amy 0x8C1BF068, Gamma 0x8C1BF06E, Big 0x8C1BF078), and seen on the PC where a
 * door of Station Square leads into the stage. k_way: every act change the stages' own code makes for him, the way back
 * included. An act number is no order: Sonic comes from Casinopolis' hall (act 0) to a pinball table (acts 2 and 3),
 * and only a lost game there drops him into the sewers (act 1); Amy starts Twinkle Park in act 1, crosses act 2 and is
 * back in act 1 for its end (its second stretch, a section of its own: act 1 | WT_AGAIN). A gate walks 19 of the 25 ways in the game (tools/gates.sh section-order); of the others,
 * console logs show Windy Valley's whirlwind and Sky Deck's two, and the three back into Casinopolis' hall are read in
 * the stage's code. */
#define NLV 13
static const s8 k_start[8][NLV] = {
    /* level    0  1  2  3  4  5  6  7  8  9 10 11 12 */
    /* Sonic */ {-1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, -1, -1},
    /* 1 */ {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1},
    /* Tails */ {-1, -1, 2, -1, 0, -1, 0, -1, 2, 1, -1, -1, -1},
    /* Knuckles */ {-1, -1, -1, -1, 2, 2, 2, 1, -1, 0, -1, -1, -1},
    /* 4 */ {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1},
    /* Amy */ {-1, -1, -1, 1, -1, -1, -1, -1, -1, -1, 0, -1, 0},
    /* Gamma */ {-1, 0, 0, -1, -1, 1, -1, -1, -1, -1, 2, -1, 2},
    /* Big */ {-1, 2, -1, 1, -1, -1, -1, -1, 3, -1, -1, -1, 0},
};
static const struct { u8 level, from, to, ch; } k_way[] = {
    {1, 0, 1, S}, /* the end of the first beach */
    {2, 0, 1, S}, {2, 1, 2, S}, /* the whirlwind; the climb inside it */
    {3, 0, 1, S}, /* the end of the kart ride */
    {3, 1, 2, A}, {3, 2, 1, A}, /* the castle's door to the hall of mirrors, and the hall's way out */
    {4, 0, 1, S}, {4, 1, 2, S},
    {5, 0, 1, S},
    {6, 0, 1, S}, {6, 1, 2, S},
    {7, 0, 1, S}, {7, 1, 2, S},
    {8, 0, 1, S}, {8, 1, 2, S},
    {9, 0, 2, S}, {9, 0, 3, S}, /* the hall's two lifts to the pinball tables */
    {9, 2, 1, S}, {9, 3, 1, S}, /* the last ball lost with fewer than 100 rings: the sewers */
    {9, 2, 0, S}, {9, 3, 0, S}, {9, 1, 0, S}, /* with 100 or more, and up the sewers' ladder: the hall */
    {10, 0, 1, S}, {10, 1, 2, S},
    {12, 0, 1, A},
};

/* the row (lv, act) is in ch's story */
static int story_row(int ch, int lv, int act) {
    const WarpTarget *t = warp_target_find(lv, act);
    return t && (t->story & WT_CH(ch));
}

const WarpPlace *warp_place(int ch, int lv, int act) {
    if (is_char(ch))
        for (size_t i = 0; i < sizeof k_place / sizeof k_place[0]; i++)
            if (k_place[i].level == lv && k_place[i].act == act && (k_place[i].ch & WT_CH(ch)) && story_row(ch, lv, act))
                return &k_place[i];
    return NULL;
}

/* (the game's restart point stands a few units beside a save point, and where he was when the act changed) */
#define PLACE_NEAR 60.0f
static int at_place(const WarpPlace *p, const f32 at[3]) {
    const f32 x = at[0] - p->pos[0], y = at[1] - p->pos[1], z = at[2] - p->pos[2];
    return x * x + y * y + z * z < PLACE_NEAR * PLACE_NEAR;
}
int warp_row_act(int ch, int lv, int act, const WarpRestart *rec) {
    if (!rec->valid || rec->lvact != (u32)(lv << 8 | act)) return act;
    for (size_t i = 0; i < sizeof k_place / sizeof k_place[0]; i++) {
        const WarpPlace *p = warp_place(ch, lv, k_place[i].act);
        if (p == &k_place[i] && p->in == act && at_place(p, rec->pos)) return p->act;
    }
    return act;
}
int warp_starts_behind(int ch, int lv, int act, const f32 start[3]) {
    for (size_t i = 0; i < sizeof k_place / sizeof k_place[0]; i++) {
        const WarpPlace *p = warp_place(ch, lv, k_place[i].act);
        if (p == &k_place[i] && p->in == act && (p->act & ~WT_AGAIN) != act && at_place(p, start)) return 1;
    }
    return 0;
}

/* ch's sections of action stage lv in the order he first comes to them: from the start along the ways, near ones
 * first. Returns how many; act[] gets their acts. */
static int section_acts(int ch, int lv, u8 act[8]) {
    int n = 0;
    if (!is_char(ch) || lv < 0 || lv >= NLV || k_start[ch][lv] < 0) return 0;
    u32 seen = 1u << k_start[ch][lv];
    act[n++] = (u8)k_start[ch][lv];
    for (int i = 0; i < n; i++)
        for (size_t w = 0; w < sizeof k_way / sizeof k_way[0]; w++) {
            if (k_way[w].level != lv || k_way[w].from != act[i] || !(k_way[w].ch & WT_CH(ch))) continue;
            u8 to = k_way[w].to;
            if ((seen & (1u << to)) && story_row(ch, lv, to | WT_AGAIN)) to |= WT_AGAIN; /* back in it: a section of its own */
            if (seen & (1u << to)) continue;
            seen |= 1u << to;
            act[n++] = to;
        }
    return n;
}

/* a row's place in the menu's list: the level's in the story, then the section's in its stage (another character's
 * rows of the stage after the character's own, in table order) */
static int menu_rank(int ch, const WarpTarget *t) {
    int n = 0, k = warp_section(ch, t->level, t->act, &n);
    return story_rank(ch, t->level) * 16 + (k ? k : t->cat == WT_ACTION ? 15 : 0);
}

const WarpTarget *warp_targets(int ch, int cat, int *n) {
    static WarpTarget sel[NT];
    int k = 0;
    for (int i = 0; i < NT; i++) {
        if (cat == WT_EXTRA) { /* the extra rows of every category: offered, and not the character's story */
            if (offered(&k_t[i], ch) && !(k_t[i].story & WT_CH(ch))) sel[k++] = k_t[i];
        } else if (k_t[i].cat == cat && offered(&k_t[i], ch))
            sel[k++] = k_t[i];
    }
    if (is_char(ch)) /* stable insertion sort */
        for (int i = 1; i < k; i++) {
            WarpTarget v = sel[i];
            int r = menu_rank(ch, &v), j = i;
            while (j > 0 && menu_rank(ch, &sel[j - 1]) > r) { sel[j] = sel[j - 1]; j--; }
            sel[j] = v;
        }
    if (n) *n = k;
    return sel;
}

const WarpTarget *warp_target_find(int lv, int act) {
    for (int i = 0; i < NT; i++)
        if (k_t[i].level == lv && k_t[i].act == act) return &k_t[i];
    return NULL;
}

int warp_target_offered(int ch, int lv, int act) {
    const WarpTarget *t = warp_target_find(lv, act);
    return t && offered(t, ch);
}

/* The sections: a character's acts of an action stage in the order the game leads him to them (section_acts),
 * numbered from 1. They are his story rows (tests/sections_check.c). */
int warp_section(int ch, int lv, int act, int *n) {
    u8 a[8];
    int k = 0, m = section_acts(ch, lv, a);
    for (int i = 0; i < m; i++)
        if (a[i] == act) k = i + 1;
    if (n) *n = m;
    return k;
}

/* the first character (in id order) whose story has this row: whose section it is */
static int owner(const WarpTarget *t) {
    for (int ch = 0; ch < 8; ch++)
        if (is_char(ch) && (t->story & WT_CH(ch))) return ch;
    return -1;
}

/* a sub-game's other courses (the rows after act 0, offered outside the story): course k of n, numbered from 1 */
static int course(int lv, int act, int *n) {
    int k = 0, m = 0;
    for (int i = 0; i < NT; i++)
        if (k_t[i].level == lv && k_t[i].cat == WT_SUBGAME && k_t[i].act > 0) {
            m++;
            if (k_t[i].act == act) k = m;
        }
    if (n) *n = m;
    return k;
}

/* Sections with a name instead of a number, for the character who plays them. Casinopolis has no fixed order: the player
 * chooses a table in the hall. */
static const struct { u8 ch, lv, act; const char *nm[3]; } k_named[] = { /* nm: by WARP_NAME_* */
    {0, 9, 0, {"Main hall", "main hall", "Casinopolis main hall"}},
    {0, 9, 2, {"Sonic pinball table", "Sonic pinball table", "Sonic pinball table"}},
    {0, 9, 3, {"Nights pinball table", "Nights pinball table", "Nights pinball table"}},
    {0, 9, 1, {"Sewers", "sewers", "Casinopolis sewers"}},
};

const char *warp_section_name(int ch, int lv, int act, int form) {
    for (size_t i = 0; i < sizeof k_named / sizeof *k_named; i++)
        if (k_named[i].ch == ch && k_named[i].lv == lv && k_named[i].act == act) return k_named[i].nm[form];
    return NULL;
}

static const char *suffix(int lv, int act) {
    if (lv == 8 && act == 2) return " (snowboard)";
    return "";
}

const char *warp_place_name(int ch, int lv, int act) {
    static char buf[4][48];
    static int r;
    char *b = buf[r++ & 3];
    const WarpTarget *t = warp_target_find(lv, act);
    if (!t) { /* (only a script's warp reaches a level outside the table) */
        const char *s = lv >= 0 ? scene_level_name((u32)lv) : NULL;
        if (s) snprintf(b, sizeof buf[0], "%s", s);
        else snprintf(b, sizeof buf[0], "Level %d", lv);
        return b;
    }
    const char *nm = t->level_name;
    switch (t->cat) {
    case WT_ACTION: {
        int n = 0, k = warp_section(ch, lv, act, &n), o = -1;
        if (!k && (o = owner(t)) >= 0) k = warp_section(o, lv, act, &n); /* another character's: theirs */
        const char *own = warp_section_name(o >= 0 ? o : ch, lv, act, WARP_NAME_PLACE);
        if (own) snprintf(b, sizeof buf[0], "%s", own);
        else if (k && n > 1) snprintf(b, sizeof buf[0], "%s %d", nm, k);
        else snprintf(b, sizeof buf[0], "%s", nm);
        if (o >= 0) snprintf(b + strlen(b), sizeof buf[0] - strlen(b), " (%s)", warp_char_name(o));
        return b;
    }
    case WT_FIELD: snprintf(b, sizeof buf[0], "%s %d", nm, act + 1); return b;
    case WT_SUBGAME: { /* Twinkle Circuit's other courses: "course 1" to "course 5"; Sand Hill 2 as the menu had it */
        int n = 0, k = act > 0 ? course(lv, act, &n) : 0;
        if (k && n > 1) snprintf(b, sizeof buf[0], "%s course %d", nm, k);
        else if (act > 0) snprintf(b, sizeof buf[0], "%s %d", nm, act + 1);
        else snprintf(b, sizeof buf[0], "%s", nm);
        return b;
    }
    default: snprintf(b, sizeof buf[0], "%s", nm); return b; /* bosses (Knuckles' Chaos 6 is act 1), Chao areas */
    }
}

void warp_section_label(int ch, int lv, int act, char *out, size_t n) {
    const WarpTarget *t = warp_target_find(lv, act);
    if (!out || !n) return;
    out[0] = 0;
    if (!t) return;
    if (t->cat == WT_FIELD) snprintf(out, n, "Area %d", act + 1);
    else if (t->cat == WT_SUBGAME) { /* several other courses: "Course k"; one (Sand Hill 2): no label */
        int m = 0, k = act > 0 ? course(lv, act, &m) : 0;
        if (k && m > 1) snprintf(out, n, "Course %d", k);
    }
    else if (t->cat == WT_ACTION) {
        int m = 0, k = warp_section(ch, lv, act, &m), o;
        if (k) {
            const char *own = warp_section_name(ch, lv, act, WARP_NAME_ROW);
            if (own) snprintf(out, n, "%s", own);
            else if (m > 1) snprintf(out, n, "Section %d%s", k, suffix(lv, act));
        } else if ((o = owner(t)) >= 0) { /* outside ch's story: the owner's section */
            k = warp_section(o, lv, act, &m);
            if (m > 1) snprintf(out, n, "%s's section %d", warp_char_name(o), k);
            else snprintf(out, n, "%s's section", warp_char_name(o));
        }
    }
}

const char *warp_level_name(int lv) {
    for (int i = 0; i < NT; i++)
        if (k_t[i].level == lv) return k_t[i].level_name;
    const char *s = lv >= 0 ? scene_level_name((u32)lv) : NULL;
    return s ? s : "?";
}

const char *warp_cat_name(int cat) {
    static const char *const n[] = {"Action stages", "Bosses", "Adventure fields", "Sub-games", "Chao areas",
                                    "Outside the story"};
    return cat >= 0 && cat < WT_NCAT ? n[cat] : "?";
}

const char *warp_char_name(int ch) {
    switch (ch) {
    case 0: return "Sonic";
    case 2: return "Tails";
    case 3: return "Knuckles";
    case 5: return "Amy";
    case 6: return "Gamma";
    case 7: return "Big";
    default: return NULL;
    }
}

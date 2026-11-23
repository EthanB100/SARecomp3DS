#pragma once
/* The warp targets: every level/act the Menu can offer, per
 * character. One table for the 3DS menu, the host's scripted sessions and
 * the warp-bot gates, so the menu can only offer what a gate has probed.
 *
 * Character masks use bit (1 << id) with the SADX ids of sawarp.h (Sonic 0,
 * Tails 2, Knuckles 3, Amy 5, Gamma 6, Big 7):
 *   story  offered: the character's own story target, reached by the bot
 *   extra  reached by the bot and played but not in the real game (Sonic in
 *          Hot Shelter 1, Emerald Coast 3, Chaos 2, Twinkle Circuit 2-6, Sand
 *          Hill 2); offered only with the extras setting (warp_set_extras(1)),
 *          and in the menu only in their own category, WT_EXTRA
 *   probe  "?": a story target the bot has not shown to be playable yet;
 *          never offered until a warp-bot run (SA_WARP) shows it playable (then it moves to story)
 *   bad    "!": known to fail (Hedgehog Hammer as Sonic hangs in its start,
 *          Hot Shelter 2-4 and Final Egg 4 as Sonic are a black void: no level,
 *          Emerald Coast 2 as Tails ends at once, Egg Carrier outside area 6
 *          is left at once, Egg Carrier inside area 6 as Gamma never loads)
 * A scripted session (SA_WARP_SCRIPT, the warp bot) may request any level.
 *
 * Same-level warps (another act of the level the player is in) made directly
 * skip the level load; that broke Ice Cap 3 (from Ice Cap 2: control never
 * came back). direct_from lists the acts of the same level from which a
 * direct warp has been probed. The warp machine (warp.c) uses it for the
 * adventure fields' areas only: a stage's act change starts none of the
 * section's own tasks (Twinkle Park 2 from 1 had no ground,
 * Ice Cap 2 from 3 dropped Sonic from the sky, the pinball table from
 * Casinopolis 2 had no ball; the probes had checked the level, act and
 * control, never the picture), so every other same-level warp is routed
 * through a field and a level load. The stage rows keep their bits as the
 * probes' record. */
#include "core/types.h"

/* WT_EXTRA is a menu category, never a row's cat: warp_targets(ch, WT_EXTRA) gives the extra rows of every category
 * offered to ch (with the extras setting on), "Outside the story" */
enum { WT_ACTION, WT_BOSS, WT_FIELD, WT_SUBGAME, WT_CHAO, WT_EXTRA, WT_NCAT };

#define WT_CH(c) (1u << (c))
#define WT_ALL (WT_CH(0) | WT_CH(2) | WT_CH(3) | WT_CH(5) | WT_CH(6) | WT_CH(7))

typedef struct WarpTarget {
    u8 level, act, cat;
    u8 story, extra, probe, bad; /* character masks */
    u8 direct_from;              /* bit k: a direct warp from act k of the same level was probed (used: fields) */
    const char *level_name;      /* short (<= 15 characters), for the menu's level list */
    const char *note;            /* NULL, or a remark for the confirm screen (a stage's only where its label is "") */
} WarpTarget;

/* The extras setting (warp_set_extras): extra entries are offered too. */
extern int g_warp_extras;

/* The targets of category cat offered to character ch (story, plus extra
 * when g_warp_extras is on), in menu order; *n gets their count. The array
 * is a static buffer, valid until the next call. */
const WarpTarget *warp_targets(int ch, int cat, int *n);
/* The table row of level lv act act, NULL if there is none. */
const WarpTarget *warp_target_find(int lv, int act);
/* 1: the menu offers lv,act to ch (with the current extras setting) */
int warp_target_offered(int ch, int lv, int act);
/* Sections are numbered per character: ch's sections of action stage lv are its story rows of that level in act
 * order (= the order ch plays them). Returns k (1-based) of act among them, 0 if act is not one of ch's; *n gets how
 * many ch has there (0 none). */
int warp_section(int ch, int lv, int act, int *n);
/* What a player reads for a place, as ch: "Sky Deck 3", "Casinopolis" (Tails' one section), "Twinkle Park 2" (Amy's
 * act 2); a section of another character's story by its owner, "Twinkle Park 2 (Amy)", "Emerald Coast (Big)"; a
 * field's area "Mystic Ruins 4"; bosses, sub-games, Chao areas their name (Twinkle Circuit's other courses
 * "Twinkle Circuit course 3", numbered 1-5; Sand Hill's other one "Sand Hill 2"); a level outside the table its name.
 * Static, four rotating buffers. The logs keep the internal level and act numbers. */
const char *warp_place_name(int ch, int lv, int act);
/* The act list's and the confirmation's label: "Section 2", "Section 3 (snowboard)", "Area 4", "Amy's section 2"
 * (outside ch's story), "Course 3" (Twinkle Circuit's other courses); "" when ch plays lv in one section, for bosses,
 * Chao areas and a sub-game's one entry. */
void warp_section_label(int ch, int lv, int act, char *out, size_t n);
/* "Red Mountain" */
const char *warp_level_name(int lv);
/* "Action stages", "Bosses", "Adventure fields", "Sub-games", "Chao areas", "Outside the story" */
const char *warp_cat_name(int cat);
/* "Sonic", ..., NULL for an id that is not a character */
const char *warp_char_name(int ch);

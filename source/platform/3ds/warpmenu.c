/* The play app's menu, titled "Menu" (warpmenu.h; hw.h PLAYWARP). The code keeps its old name, warp menu, as do
 * the log's "ui: ... warp menu ..." lines (tools read them).
 *
 * Drawn on the bottom screen in the 3DS system font (bottom_ui_*,
 * bottom_c3d.c) over the scene's background picture, darkened: a title band
 * (screen name, the character on the right on the warp pages), an optional
 * notice or help band, a list of rows (the selected one on a blue bar with a
 * gold edge, values right-aligned), a status line (where the game is paused)
 * and a hint band with the button icons of the system font. Up/down (D-pad or
 * circle pad, with repeat) move, A chooses, B goes back (closes on the first
 * page), SELECT, START or ZL+ZR close. A row that opens a list has a small
 * arrow at its right edge, after its value if it has one ("3 sections",
 * "2 changed", "On"); a number never stands alone (the first page shows no
 * target counts, the Settings pages no row counts), and no page shows a frame
 * number (the frame is in the log only).
 *
 * Pages: the first page, "Menu" (Warp, Settings); the Warp page (a Cancel row
 * while a warp waits, the Character row and the warp categories for the
 * character, Lives); a category's levels; a level's acts or areas when it has
 * more than one; the confirmation; before the first warp of a run of the app,
 * the save page (the save file is not written again after that warp). Settings
 * (settings.h): the groups, a group's rows (A or the
 * D-pad's Left/Right change a value), the Reset page. The first-start question
 * (warpmenu_question) is one more page with a loop of its own. The menu opens
 * again on the page and row it was closed on, while they still make sense
 * (keep_save, keep_restore).
 *
 * While the menu is open no field runs: the loop only polls the keys, draws
 * and waits for the vblank. Every command is logged by playwarp.c (or the
 * core) with the paused boundary's frame number; a settings change is a
 * "ui: frame N set ..." line. */
#include <3ds.h>

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/sound/aica.h"
#include "core/hw/dc_hw.h"
#include "bottom_c3d.h"
#include "playwarp.h"
#include "hw.h"
#include "warpmenu.h"
#include "vmu_sd.h"
#include "padlatch.h" /* hold_passed */
#include "core/game/sceneskip.h"
/* the Settings pages and the question: SETTINGS_ON (hw.h), not in the benchmark builds (they never read or write
 * settings.txt) */
#if SETTINGS_ON
#include "settings.h"
#include "update.h"
#include "update_core.h" /* UPD_TEXT_MAX */
#include "s3d_plan.h"    /* the 3D sentence's rule (s3d_help_ssaa) */
#endif

/* ---- look ---------------------------------------------------------------------------------- */

#define SW 320.0f
#define TITLE_H 28.0f
#define FOOT_Y 219.0f
#define LIST_Y0 (TITLE_H + 5.0f)
#define LIST_Y1 (FOOT_Y - 3.0f)  /* 10 rows of ROW_H */
#define ROW_H 18.0f
#define ROW_X 16.0f
#define VALUE_X 302.0f
#define SC_TITLE 0.70f
#define SC_ROW 0.56f
#define SC_NOTE 0.50f
#define SC_SMALL 0.46f

#define C_SHADE_T 0x060A16C8u   /* over the picture */
#define C_SHADE_B 0x0A1022D8u
#define C_SHADE_LT 0x060A1660u  /* lighter, while the Brightness row is selected: the picture shows through */
#define C_SHADE_LB 0x0A102270u
#define C_TITLE_T 0x2A4F98F4u
#define C_TITLE_B 0x183463F4u
#define C_EDGE 0x6A9BF5FFu
#define C_FOOT_T 0x0C1428F0u
#define C_FOOT_B 0x070C1AF0u
#define C_SEL_T 0x3A6BD2EEu
#define C_SEL_B 0x2B55AEEEu
#define C_ACCENT 0xFFD54AFFu
#define C_TEXT 0xEDF1FAFFu
#define C_WHITE 0xFFFFFFFFu
#define C_VALUE 0xAFC6EEFFu
#define C_DIM 0x8E9BB8FFu
#define C_OFF 0x5D6984FFu
#define C_WARN 0xFFC34DFFu
#define C_BAD 0xFF7A70FFu
#define C_GOOD 0x7CDB95FFu
#define C_HINT 0xA4B0C9FFu

static int g_ok, g_open_ok;
static const char *g_open_why = "";
static u64 g_sel_t0;
static int g_sel_armed, g_zlzr_ready = 1;
static u32 g_mask;
static int g_mask_stick;
static int g_light; /* this picture's shade is the lighter one */

/* symbols from the system font, with plain fallbacks */
static struct { const char *a, *b, *dots, *lt, *rt, *mid; } g_sym;

static void sym_init(void) {
    int sf = bottom_ui_system_font();
    g_sym.a = sf && bottom_ui_has_glyph(0xE000) ? "\xEE\x80\x80" : "A";          /* the A button icon */
    g_sym.b = sf && bottom_ui_has_glyph(0xE001) ? "\xEE\x80\x81" : "B";          /* the B button icon */
    g_sym.dots = sf && bottom_ui_has_glyph(0x2026) ? "\xE2\x80\xA6" : "...";
    g_sym.mid = sf && bottom_ui_has_glyph(0x00B7) ? "\xC2\xB7" : "-";            /* middle dot */
    if (sf && bottom_ui_has_glyph(0x25C0) && bottom_ui_has_glyph(0x25B6)) {      /* the arrows beside a value */
        g_sym.lt = "\xE2\x97\x80";
        g_sym.rt = "\xE2\x96\xB6";
    } else if (sf && bottom_ui_has_glyph(0x2039) && bottom_ui_has_glyph(0x203A)) {
        g_sym.lt = "\xE2\x80\xB9";
        g_sym.rt = "\xE2\x80\xBA";
    } else {
        g_sym.lt = "<";
        g_sym.rt = ">";
    }
}

/* names from the core's target table (warp_targets.h) */
static const char *level_name(int lv) { return warp_level_name(lv); }
static const char *cat_name(int cat) {
    const char *n = warp_cat_name(cat);
    return n ? n : "?";
}

static int cat_has_areas(int cat) { return cat == WT_FIELD; }
/* the word for a level's several entries: "areas" of a field, "courses" of a sub-game, "sections" of a stage */
static const char *entries_word(int cat) {
    return cat_has_areas(cat) ? "areas" : cat == WT_SUBGAME ? "courses" : "sections";
}

/* The act lists and the confirmation name a section among the character's own (warp_targets.h warp_section_label):
 * "Section 2" of Sonic's Twinkle Park, nothing for Tails' one Casinopolis, "Area 4" in a field. */

/* ---- targets -------------------------------------------------------------------------------- */

typedef struct Lvl {
    int lv, nacts;
    int cat;             /* the rows' own category (in "Outside the story" they come from several) */
    int act[8];
    const char *note[8]; /* the table's remark for the confirmation, NULL none */
    const char *name;
} Lvl;

/* warp_targets returns the rows offered to ch (the story's, and with the extras setting on, which the play app has,
 * the extra rows): the story's categories keep the story's rows, "Outside the story" (WT_EXTRA) the others. */
static int offered(const WarpTarget *t, int ch, int cat) {
    if (ch < 0 || ch > 7) return 0;
    if (cat == WT_EXTRA) return (t->extra & (1u << ch)) && !(t->story & (1u << ch));
    return (t->story & (1u << ch)) != 0;
}

/* The levels of category cat offered to ch, in table order, with their acts. */
static int gather(int ch, int cat, Lvl *out, int max) {
    int nrows = 0, n = 0;
    const WarpTarget *t = warp_targets(ch, cat, &nrows);
    for (int i = 0; t && i < nrows; i++) {
        if ((cat != WT_EXTRA && t[i].cat != cat) || !offered(&t[i], ch, cat)) continue;
        int k = 0;
        while (k < n && out[k].lv != t[i].level) k++;
        if (k == n) {
            if (n == max) continue;
            memset(&out[n], 0, sizeof out[n]);
            out[n].lv = t[i].level;
            out[n].cat = t[i].cat;
            out[n].name = t[i].level_name ? t[i].level_name : level_name(t[i].level);
            n++;
        }
        Lvl *l = &out[k];
        int dup = 0;
        for (int a = 0; a < l->nacts; a++) dup |= l->act[a] == t[i].act;
        if (dup || l->nacts == 8) continue;
        l->note[l->nacts] = t[i].note;
        l->act[l->nacts++] = t[i].act;
    }
    return n;
}

static int count_targets(int ch, int cat) {
    Lvl l[32];
    int n = gather(ch, cat, l, 32), c = 0;
    for (int i = 0; i < n; i++) c += l[i].nacts;
    return c;
}

/* ---- pages ---------------------------------------------------------------------------------- */

enum { P_MAIN, P_WARP, P_LEVELS, P_ACTS, P_CONFIRM, P_WARN, P_SETTINGS, P_SET_GROUP, P_SET_RESET, P_QUESTION,
       P_UPDATE, P_S3D_NOTICE, P_UPD_ASK, P_NOTES };
enum {
    IT_CANCEL, IT_CHAR, IT_CAT, IT_LIVES, IT_LEVEL, IT_ACT, IT_WARP, IT_WARP_YES, IT_BACK,
    IT_SETTINGS, IT_GROUP, IT_RESET, IT_SET, IT_INFO, IT_RESET_YES, IT_ANSWER, IT_WARPS, IT_UPD_ROW, IT_UPD_YES,
    IT_CHECK_NOW, IT_NOTES
};

/* The page before the session's first warp (P_WARN, after "Warp now"): the save file is closed for the session at
 * that warp (vmu_sd_freeze) and the game plays on with the card in memory, with the character's upgrades. Shown
 * until the player has once answered "Yes, warp" in this run of the app. The texts, side by side to be reworded
 * together: */
static const char k_warn_title[] = "A separate save for warps";
static const char k_warn1[] = "Warped play does not use your save. It runs on a separate, temporary save: a copy of "
                              "yours with the upgrades of the character you play.";
static const char k_warn2[] = "Your own save file keeps your last save. If the game is saving right now, that save still goes in; "
                              "nothing after it does.";
static const char k_warn3[] = "The temporary save is lost when you close the game. Start the game again to return to "
                              "your own save.";
static const char k_warn_no[] = "No, go back";
static const char k_warn_yes[] = "Yes, warp";
/* the first page and the Warp page, under "Paused in ...", once the first warp has closed the save file */
static const char k_warn_quiet[] = "Playing on a temporary save: your own save is not written.";
static int g_warn_ok; /* "Yes, warp" was chosen in this run of the app */

/* The Character row (the Warp page): the character the warps play as, for this run of the app (no settings key).
 * -1: the game's own (the default: the lists and warps of the story's character, as without the row). The six in the
 * order of the game's character select. A warp as another character goes through that character's story start
 * (warp_arm_as): the machine takes the game there by itself (warp.c "the drive": at free play it pauses and quits to
 * the title, from a stage, a boss or a sub-game through a Chao garden first; it skips the title, starts that
 * character's story on the temporary save and warps at its first level start). The texts that say so, side by side
 * (%s: the character's name, then the place where two are given): */
static const char k_char_main[] = "Another character: after Warp now the game starts that character's story by "
                                  "itself, then warps.";
static const char k_char_confirm[] = "The game leaves where you are and starts %s story by itself, then warps: 10 "
                                     "seconds to a minute. You can cancel until it starts to leave.";
static const char k_char_wait[] = "The warp to %s as %s starts at the next free play: the game then leaves where you "
                                  "are by itself.";
static const char k_char_going[] = "Starting %s story for the warp to %s%s";
/* (the game's character select offers only the characters this save has unlocked: a save without that one can only
 * cancel) */
static const char k_char_title[] = "The warp to %s as %s waits at the title: choose Adventure and %s if this save "
                                   "offers that character, else cancel it here.";
static const char k_char_free[] = "The warp to %s as %s goes on by itself: your buttons work meanwhile.";
/* the bottom screen's line while it runs (data_badge) is in playwarp.c */
static int g_char_pick = -1;
static const int k_char_order[6] = {0, 2, 3, 5, 7, 6}; /* Sonic, Tails, Knuckles, Amy, Big, Gamma */

/* The keys the question and the warp page read: A, and Up/Down from the D-pad or the circle pad (KEY_UP and
 * KEY_DOWN hold both); the warp page also B. */
#define Q_KEYS (KEY_A | KEY_UP | KEY_DOWN)
/* Vblanks a page is on screen before its keys count: half a second. */
#define Q_SHOWN_MIN 30

/* Item.adj: a value row the D-pad changes; arrows beside its value while selected, each where a step is possible */
#define ADJ_ON 1
#define ADJ_L 2
#define ADJ_R 4
/* a row that opens a list: the right arrow at its right edge, always (the value, if any, before it) */
#define ADJ_OPEN 8

typedef struct Item {
    char label[64], value[40], tag[24]; /* tag: "· next start", after the value in the warn colour */
    int id, arg;
    u8 enabled, adj;
    u32 vcol;
} Item;

typedef struct Page {
    int kind, cat, li, lv, act, sel, top;
    int sid, sarg; /* the selected row's id and arg as last seen (menu_input): the menu reopens on it (keep_save) */
    const char *note; /* P_CONFIRM: the target's remark */
} Page;

#define MAX_ITEMS 24
static struct {
    Page st[6];
    int depth;
    u32 frame;
    int ch;         /* the character whose targets are listed */
    char notice[160];/* the last command's result */
    u32 notice_col;
    int notice_kind; /* the page it belongs to (P_MAIN: Settings saved; P_WARP: a warp's, Lives) */
    char state[160]; /* the first page's state sentence (main_state) */
    u32 state_col;
    char cmds[64];   /* what was done, for the "menu closed" line */
    Lvl lv[32];      /* the current category's levels */
    int nlv;
    int qfail;       /* the question's answer could not be saved: its line shows until A */
    int warn_shown;  /* P_WARN: vblanks on screen (up to Q_SHOWN_MIN) */
    int warn_armed;  /* P_WARN: its keys count (shown long enough and A, B, Up, Down seen released) */
    int set_noted;   /* a settings change is in cmds */
} M;

static Page *page(void) { return &M.st[M.depth]; }
static void cmd_note(const char *s);

/* The Character row: dir +1/-1 through the six, round. Back on the game's own character, the pick is cleared (the
 * warps are then the game's own again, without " as C"). */
static void char_step(int dir) {
    int i = 0;
    while (i < 6 && k_char_order[i] != M.ch) i++;
    i = i == 6 ? 0 : ((i + dir) % 6 + 6) % 6;
    M.ch = k_char_order[i];
    g_char_pick = M.ch == data_status()->game_char ? -1 : M.ch;
    /* (no note per step: seven steps filled the close line's commands; the warp's note carries " as C") */
}

/* the character a warp plays as: -1 for the game's own */
static int warp_as(void) { return M.ch == data_status()->game_char ? -1 : M.ch; }

static void push(int kind) {
    if (M.depth + 1 >= (int)(sizeof M.st / sizeof M.st[0])) return;
    Page *p = &M.st[++M.depth];
    *p = M.st[M.depth - 1];
    p->kind = kind;
    p->sel = 0;
    p->top = 0;
    p->sid = -1;
}

static void cmd_note(const char *s) {
    size_t n = strlen(M.cmds);
    snprintf(M.cmds + n, sizeof M.cmds - n, "%s%s", n ? "," : "", s);
}

static void notice(u32 col, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void notice(u32 col, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(M.notice, sizeof M.notice, fmt, ap);
    va_end(ap);
    M.notice_col = col;
    M.notice_kind = page()->kind;
}
/* this page's notice, or "" (a notice shows only on the page whose command made it) */
static const char *page_notice(void) { return M.notice_kind == page()->kind ? M.notice : ""; }

static Item *add(Item *it, int *n, int id, int arg, int enabled, const char *label) {
    if (*n >= MAX_ITEMS) return NULL;
    Item *x = &it[(*n)++];
    memset(x, 0, sizeof *x);
    x->id = id;
    x->arg = arg;
    x->enabled = (u8)enabled;
    x->vcol = C_VALUE;
    _Static_assert(sizeof x->label == 64, "the precision below is the label's room");
    snprintf(x->label, sizeof x->label, "%.63s", label); /* a longer label is cut, as before, without a warning */
    return x;
}

static int in_level(void) {
    u32 mode = sa_rd32(SA_V_GAMEMODE);
    return mode == 4 || mode == 5;
}

/* the place a warp goes, as the warp's character knows it: "Sky Deck 3", "Casinopolis" (Tails' one section) */
static const char *target_text(char *out, size_t n, const WarpStatus *st) {
    const char *nm = warp_place_name(st->as >= 0 ? st->as : st->game_char, st->lv, st->act);
    snprintf(out, n, "%s", nm ? nm : "?");
    return out;
}

static void state_text(u32 col, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void state_text(u32 col, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(M.state, sizeof M.state, fmt, ap);
    va_end(ap);
    M.state_col = col;
}

/* What an armed warp waits for, in the player's words ("The warp to Sky Deck 3 waits for %s."); the log keeps the
 * machine's own words (warp_wait_text). */
static const char *wait_words(int w) {
    switch (w) {
    case WARP_WAIT_SAVE: return "the save to finish";
    case WARP_WAIT_MOVIE: return "the film to end";
    case WARP_WAIT_PAUSE: return "the pause to end";
    case WARP_WAIT_DEATH: return "the restart after the lost life";
    case WARP_WAIT_GAMEOVER: return "the Game Over to end";
    case WARP_WAIT_LOAD: return "the loading to finish";
    case WARP_WAIT_EVENT: return "the cutscene to end";
    case WARP_WAIT_RESULTS: return "the results to end";
    case WARP_WAIT_EXIT: return "the change of place to finish";
    case WARP_WAIT_CONTROL: return "you to be able to move";
    case WARP_WAIT_MODE: case WARP_WAIT_START: return "the story to go on";
    default: return "free play";
    }
}

/* The state sentence of the first page and the Warp page (M.state, drawn above the page's notice). A stuck game
 * and a lost log always show; the others only while no command notice is up on the page. When no warp can be asked
 * for, both pages say why, in the warp machine's own words (warp_why: one table, pinned by tests/warp_check.c).
 * Returns 1 if warps can be chosen now. */
static int main_state(const WarpStatus *st, int top) {
    char t[64];
    M.state[0] = 0;
    if (st->hung) {
        state_text(C_BAD, "%s", warp_why_text(WARP_WHY_HUNG));
        return 0;
    }
    if (hwlog_write_failures()) {
        state_text(C_BAD, "The log no longer reaches the SD card (full?).");
        return st->can_arm;
    }
    if (page_notice()[0]) return st->can_arm;
    if (st->demo) {
        state_text(C_DIM, "%s", warp_why_text(WARP_WHY_DEMO));
        return 0;
    }
    if (st->drive == WARP_DRIVE_WAIT && st->state == WARP_ARMED) {
        state_text(C_WARN, k_char_wait, target_text(t, sizeof t, st), data_char_name(st->as));
        return 0;
    }
    if (st->drive == WARP_DRIVE_TITLE) { /* at the title with the player's buttons: his own story start, or cancel */
        state_text(C_WARN, k_char_title, target_text(t, sizeof t, st), data_char_name(st->as), data_char_name(st->as));
        return 0;
    }
    if (st->drive_free) { /* on its way, but a time limit gave the buttons back (a screen that waits for them) */
        state_text(C_WARN, k_char_free, target_text(t, sizeof t, st), data_char_name(st->as));
        return 0;
    }
    if (st->drive > WARP_DRIVE_WAIT) { /* pausing, quitting, the story start: on its way, no cancel */
        state_text(C_VALUE, k_char_going, data_char_possessive(st->as), target_text(t, sizeof t, st),
                   g_sym.dots);
        return 0;
    }
    if (st->state == WARP_ARMED) {
        state_text(C_WARN, "The warp to %s%s%s waits for %s.", target_text(t, sizeof t, st),
                   st->as >= 0 ? " as " : "", st->as >= 0 ? data_char_name(st->as) : "",
                   wait_words(st->wait));
        return 0;
    }
    if (st->state != WARP_IDLE && !st->landed) {
        state_text(C_VALUE, "Warping to %s%s%s%s%s", target_text(t, sizeof t, st),
                   st->as >= 0 ? " as " : "", st->as >= 0 ? data_char_name(st->as) : "",
                   !st->routing ? "" : st->drive ? " (through a Chao garden first)" : " (through a field first)",
                   g_sym.dots);
        return 0;
    }
    /* the last warp gave up (a warp as another character too): say so (not of the one before a warp that landed) */
    if (st->state == WARP_IDLE && st->outcome == WARP_OUT_FAILED) {
        if (st->failed_taken >= 0) { /* after the story start: the character did change */
            state_text(C_BAD, "The last warp did not get there: you are now %s, in %s story. You can warp again from "
                       "a level or a field.", data_char_name(st->failed_taken),
                       data_char_possessive(st->failed_taken));
            return st->can_arm;
        }
        state_text(C_BAD, "The last warp did not get there%s. You can warp again from a level or a field.",
                   st->drive_failed ? ": the game did not pause and quit for it, so you stayed where you were"
                                    : "");
        return st->can_arm;
    }
    if (!st->can_arm) { /* why, from the machine's table (the Warp page in the colour of a warning) */
        state_text(top ? C_DIM : C_WARN, "%s", warp_why_text(warp_why(st)));
        return 0;
    }
    return 1;
}

/* ---- settings (settings.h) ------------------------------------------------------------------ */
#if SETTINGS_ON

/* The rows of the Settings pages. Values are the HwConfig encodings (hw.h); a row's options are listed in the
 * order A and Right step through them. */
/* The groups in page order. G_GAME holds the options that change how the game itself plays (its rows apply live,
 * at the next stage start or, Video mode, at the next start; each is logged so that a bug-report recording
 * replays). */
enum { G_PICTURE, G_HUD, G_SOUND, G_GAME, G_LOG, G_N };
static const char *const k_group[G_N] = {"Picture", "HUD and bottom screen", "Sound and buttons", "Game", "Log"};

/* when a change applies: at once; when the menu closes (after the render job is joined); at the next start; at
 * once if what On needs was made at boot, else at the next start (Off always at once). The key table's own column
 * (settings.h settings_apply): a row has no column of its own, so the "N changed" marks (settings_marks_settle) and
 * the row's words read the same one. */
enum { W_LIVE = SETTINGS_APPLY_LIVE, W_CLOSE = SETTINGS_APPLY_CLOSE, W_NEXT = SETTINGS_APPLY_NEXT,
       W_LIVEIF = SETTINGS_APPLY_LIVEIF };

typedef struct SOpt { int v; const char *name; } SOpt;
static const SOpt o_aspect[] = {{1, "Stretched"}, {0, "4:3"}};
static const SOpt o_off_on[] = {{0, "Off"}, {1, "On"}};
static const SOpt o_on_off[] = {{1, "On"}, {0, "Off"}};
static const SOpt o_mips[] = {{1, "Smooth"}, {0, "Sharp"}};
static const SOpt o_hud[] = {{0, "Bottom screen"}, {1, "Top screen"}, {2, "Off"}};
static const SOpt o_gauge[] = {{0, "Corner"}, {1, "Centre"}};
static const SOpt o_buttons[] = {{1, NULL}, {0, "By name"}}; /* NULL: "A,B jump · X,Y action", with the font's dot */
static const SOpt o_video[] = {{0, "60 Hz"}, {1, "50 Hz"}}; /* settings.c SK_VIDEO: 0 = video=60, 1 = video=50 */

#define KEY_INFO (-1) /* the Log file row: information only */
typedef struct SRow {
    int grp, key;
    const char *label;
    const SOpt *opt; /* NULL: a stepper, settings_min..max by settings_step */
    int nopt;
    const char *help;
} SRow;
#define OPT(o) o, (int)(sizeof o / sizeof o[0])

/* The end of the Supersampling row's help, chosen by the same rule as the start's decision (s3d_plan.h s3d_help_ssaa;
 * settings_help): only where a start can show 3D (pvr_c3d_console_3d: never on a 2DS or a console whose model could not
 * be read) does it mention the 3D slider. A picture rendered while the slider is up is drawn without supersampling
 * (also while it stays on screen after the slider goes down); with the test key ssaa3d=0, the earlier rule: no 3D while
 * it is on. */
static const char k_ssaa_3d[] = " Pictures rendered while the 3D slider is up are drawn without it. Applies at the next start.";
static const char k_no3d[] = " While it is on, the 3D slider does nothing. Applies at the next start.";
static const char k_next_start[] = " Applies at the next start.";

static const SRow k_rows[] = {
    {G_PICTURE, SK_ASPECT, "Shape", OPT(o_aspect),
     "Stretched fills the top screen; 4:3 keeps the Dreamcast's shape between black bars. Applies at the next start."},
    /* this row's help ends in a sentence of the 3D rule above (settings_help, s3d_help_ssaa) */
    {G_PICTURE, SK_SSAA, "Supersampling", OPT(o_off_on), "Smoother edges on the top screen; busy scenes run slower."},
    /* only where this console can show the game in 3D (row_hidden): elsewhere the page has no such row */
    {G_PICTURE, SK_STEREO_STRONG, "Stronger 3D", OPT(o_off_on),
     "A deeper 3D effect while the 3D slider is up. It can strain your eyes more. Applies when you resume."},
    {G_PICTURE, SK_TEXT_FILTER, "Smooth text", OPT(o_on_off),
     "Subtitles and hint windows drawn smooth, or with sharp pixels. Shows when you resume."},
    {G_PICTURE, SK_MIPS, "Distant textures", OPT(o_mips),
     "Smooth: far away, smaller copies of the textures. Sharp: always the full texture. Applies at the next start."},
    /* this page has 8 rows: under a help band of two lines they fit, under three the list scrolls (the band's
     * sizes below); the Pictures help is the longest, keep the others short */
    {G_HUD, SK_HUD, "HUD", OPT(o_hud), "Where the HUD is drawn. Shows when you resume."},
    {G_HUD, SK_HUD_GAUGE, "Boss gauge", OPT(o_gauge), "Where a boss's gauge is. Applies when you resume."},
    {G_HUD, SK_BOTTOM_BG, "Pictures", OPT(o_on_off),
     "Pictures on this screen: the game's menu background, and your own level pictures."},
    {G_HUD, SK_BOTTOM_DIM, "Brightness", NULL, 0, "How bright the pictures are. Shows at once."},
    {G_HUD, SK_BOTTOM_PROGRESS, "Progress bar", OPT(o_on_off), "The progress bar in action stages."},
    {G_HUD, SK_BOTTOM_NAMES, "Place names", OPT(o_on_off), "The place's name at the bottom left."},
    {G_HUD, SK_BOTTOM_RINGS, "Ring counter", OPT(o_on_off), "The ring counter in fields. Shows when you resume."},
    {G_HUD, SK_BOTTOM_FPS, "FPS counter", OPT(o_on_off),
     "The frame rate, bottom right. Shows when you resume."},
    {G_SOUND, SK_AUDIO_GAIN_DB, "Volume boost", NULL, 0,
     "Louder sound; a limiter softens the loudest moments. Applies when you resume."},
    {G_SOUND, SK_BUTTONS, "Face buttons", OPT(o_buttons),
     "A,B jump: A and B jump, X and Y are the action button. By name: each button is the Dreamcast's of the same name. "
     "Applies when you resume."},
    /* main.c arms the step at the first field with it On, then turns its policy on and off (lagstep_policy_enable) */
    {G_GAME, SK_KEEP_SPEED, "Keep game speed", OPT(o_off_on),
     "When the console cannot keep up, the game skips pictures so that it slows down less: fewer pictures a second, "
     "but the game keeps closer to its real pace. 60 Hz only. Applies when you resume."},
    /* the warp machine writes the game's "no follower now" word at each level start (playwarp.c data_cmd_tails):
     * live, it acts at the next one */
    {G_GAME, SK_TAILS_FOLLOWS, "Tails follows Sonic", OPT(o_off_on),
     "Off: Tails does not run behind Sonic in most stages, which makes busy stages faster. He stays in the story. On: "
     "as in the original game. Applies at the next stage start."},
    /* the warp machine writes the ring count 0 at a boss's level start (playwarp.c data_cmd_boss_rings): live, it
     * acts at the next one. Super Sonic's 50 are the boss program's own, given later (warp.c boss_rings_step); the
     * fights between two characters (Sonic against Knuckles, ...) take place in the fields and are no boss levels */
    {G_GAME, SK_BOSS_RINGS, "Reset rings at bosses", OPT(o_off_on),
     "Off: you keep your rings when you go to a boss, as on the Dreamcast. On: a boss starts with 0 rings; Super Sonic "
     "still gets his 50, and fights between two characters do not change. Applies at the next boss."},
    /* hwsys.c reads video= before the boot: the game picks its mode once, at its video init (main.c, "Video mode") */
    {G_GAME, SK_VIDEO, "Video mode", OPT(o_video),
     "60 Hz: up to 30 pictures a second in play. 50 Hz: the game's European mode, up to 25, motion less even; it "
     "should keep the game's real pace more often. Keep game speed works in 60 Hz only. Applies at the next start."},
    /* update.c: read at the start (update_start); its help is update.c's, with the last check's "Last check" line
     * under it (settings_help) */
    {G_GAME, SK_UPDATE_CHECK, "Check for updates", OPT(o_on_off), NULL},
    {G_LOG, SK_LOG, "Session log", OPT(o_off_on),
     "A file on your SD card (log.txt): how the game runs, your settings, and technical details of the console and "
     "SD card. Never sent anywhere. Off: no log and no crash report file. Off also turns the bug-report recording "
     "off. Applies at the next start."},
    {G_LOG, SK_RECORD, "Bug-report recording", OPT(o_off_on),
     "Also records your button presses, the console's clock and a copy of your memory card, so that a developer can "
     "replay the session exactly. Sound may cut out when the game runs slowly. Applies at the next start."},
    {G_LOG, KEY_INFO, "Log file", NULL, 0, NULL},
};
#define NROWS ((int)(sizeof k_rows / sizeof k_rows[0]))
/* a row that this console has no use for is not in its page, nor in a "N changed" count: Stronger 3D where a start cannot
 * show 3D (a 2DS, a model that could not be read, 3D stopped for good by the guard) */
static int row_hidden(const SRow *r) { return r->key == SK_STEREO_STRONG && !pvr_c3d_console_3d(); }
/* a row's apply kind: its key's (the Log file row, information only, has none: next start) */
static int row_when(const SRow *r) { return r->key >= 0 ? settings_apply(r->key) : W_NEXT; }

static int ssaa_eff(int v) { return v < 0 ? (g_is_new3ds ? 1 : 0) : v; } /* auto: on on a New 3DS (pvr_c3d.c) */
/* the log the next start gets: the file's answer, else what this session runs with (config.txt's log= line, or
 * its record=1 when it has none) */
static int log_wanted(void) { return settings_is_set(SK_LOG) ? settings_value(SK_LOG) : settings_boot_value(SK_LOG); }
static int hud_running(void) { /* the mode in use (the touch may have cycled it): pvr_c3d_hud_mode's word */
    const char *m = pvr_c3d_hud_mode();
    return m[0] == 't' ? 1 : m[0] == 'o' ? 2 : 0;
}

/* the value a row shows */
static int row_cur(const SRow *r) {
    switch (r->key) {
    case SK_HUD: return hud_running();
    case SK_SSAA: return ssaa_eff(settings_value(SK_SSAA));
    case SK_LOG: return log_wanted();
    case SK_RECORD: return settings_recording();
    default: return settings_value(r->key);
    }
}
/* what this session runs with (a next-start row's tag) and config.txt's value (the help's "config.txt says") */
static int row_boot(const SRow *r) {
    if (r->key == SK_SSAA) return ssaa_eff(settings_boot_value(SK_SSAA));
    if (r->key == SK_RECORD) return settings_boot_value(SK_RECORD) == 1;
    return settings_boot_value(r->key);
}
static int row_cfg(const SRow *r) {
    if (r->key == SK_SSAA) return ssaa_eff(settings_config_value(SK_SSAA));
    if (r->key == SK_RECORD) return settings_config_value(SK_RECORD) == 1;
    return settings_config_value(r->key);
}
static int row_differs(const SRow *r) { return r->key >= 0 && settings_differs(r->key); }
/* changed in this launch: the gold value and the "N changed" counts (a fresh start shows none); Supersampling
 * compares what the row shows ("auto" is the console's own value) */
static int row_changed(const SRow *r) {
    if (r->key == SK_SSAA) return ssaa_eff(settings_value(SK_SSAA)) != ssaa_eff(settings_launch_value(SK_SSAA));
    return r->key >= 0 && settings_changed_now(r->key);
}

static int can_on(int key) {
    switch (key) {
    case SK_BOTTOM_BG: return bottom_c3d_bg_can_on();
    case SK_BOTTOM_PROGRESS: return bottom_c3d_progress_can_on();
    case SK_BOTTOM_NAMES: return bottom_c3d_names_can_on();
    }
    return 1;
}

/* The help band's measuring (help_band_h) asks settings_help for a row's help in a state other than the present one:
 * each of these, when not -1, stands in for the present answer while it measures (never while it draws). */
static int g_hs_can = -1; /* can_on's answer */
static int g_hs_upd = -1; /* the update check's result for the "Last check" line (UpdResult) */
static int g_hs_now = -1; /* Check now's help as measured: 0..UPD_R_COUNT a result or "Checking...", +1 Off */
static int hs_can_on(int key) { return g_hs_can >= 0 ? g_hs_can : can_on(key); }
static int opt_index(const SRow *r, int v) {
    for (int i = 0; i < r->nopt; i++)
        if (r->opt[i].v == v) return i;
    return -1;
}

static const char *row_word(const SRow *r, int v, char *buf, size_t n) {
    if (!r->opt) {
        if (r->key == SK_BOTTOM_DIM) snprintf(buf, n, "%d%%", v);
        else if (v) snprintf(buf, n, "+%d dB", v);
        else snprintf(buf, n, "0 dB");
        return buf;
    }
    int i = opt_index(r, v);
    if (i < 0) snprintf(buf, n, "%d", v);
    else if (!r->opt[i].name) snprintf(buf, n, "A,B jump %s X,Y action", g_sym.mid);
    else snprintf(buf, n, "%s", r->opt[i].name);
    return buf;
}

/* "· next start": the value the next start gets is not the one running (Pictures, Progress bar and Place names:
 * only an On that waits for the resources a start makes) */
static int row_tag(const SRow *r, int v) {
    if (row_when(r) == W_NEXT) return v != row_boot(r);
    if (row_when(r) == W_LIVEIF) return v == 1 && !can_on(r->key) && v != row_boot(r);
    return 0;
}

static const char *when_word(const SRow *r, int v) {
    switch (row_when(r)) {
    case W_LIVE: return "live";
    case W_CLOSE: return "at close";
    case W_LIVEIF: return v == 0 || can_on(r->key) ? "live" : "next start";
    default: return "next start";
    }
}

/* The next value: dir +1/-1; wrap (A on a list) goes round; a stepper stops at its limits. */
static int row_next(const SRow *r, int dir, int wrap) {
    int v = row_cur(r);
    if (!r->opt) {
        int lo = settings_min(r->key), hi = settings_max(r->key);
        v += dir * settings_step(r->key);
        return v < lo ? lo : v > hi ? hi : v;
    }
    int i = opt_index(r, v);
    if (i < 0) i = 0;
    else i += dir;
    if (wrap) i = (i % r->nopt + r->nopt) % r->nopt;
    else i = i < 0 ? 0 : i >= r->nopt ? r->nopt - 1 : i;
    return r->opt[i].v;
}

/* "ui: frame N set KEY=VALUE was OLD (when)", in the file's words (never a line starting with "warp:") */
static void set_line(int key, int v, int old, const char *when) {
    char a[16], b[16];
    hwlog_printf("ui: frame %lu set %s=%s was %s (%s)\n", (unsigned long)M.frame, settings_key_name(key),
                 settings_valid(key, v) ? settings_word(key, v, a, sizeof a) : "default",
                 settings_valid(key, old) ? settings_word(key, old, b, sizeof b) : "default", when);
}

/* The live rows' setters (main thread, paused; each also writes g_cfg). The Boss gauge waits for the close. */
static void live_apply(int key, int v) {
    switch (key) {
    case SK_TEXT_FILTER: g_cfg.text_filter = v; break; /* read at each post and texture lookup */
    case SK_HUD: pvr_c3d_set_hud(v); break;              /* the touch cycle's own variable */
    case SK_BOTTOM_BG: bottom_c3d_set_bg(v); break;
    case SK_BOTTOM_DIM: bottom_c3d_set_dim(v); break;
    case SK_BOTTOM_PROGRESS: bottom_c3d_set_progress(v); break;
    case SK_BOTTOM_NAMES: bottom_c3d_set_names(v); break;
    case SK_BOTTOM_RINGS: g_cfg.bottom_rings = v; break;  /* read at each post */
    case SK_BOTTOM_FPS: bottom_c3d_set_fps(v); break;     /* sets g_cfg.bottom_fps and redraws the bottom screen */
    case SK_AUDIO_GAIN_DB: audio_set_gain_db(v); break;   /* one atomic store of the limiter's gain */
    case SK_BUTTONS: g_cfg.buttons = v; break;            /* map_buttons reads it every field */
    case SK_STEREO_STRONG: g_cfg.stereo_strong = v; break; /* the next STARTRENDER asks (pvr_c3d.c s3d_cull_xpad) */
    case SK_KEEP_SPEED: g_cfg.keep_speed = v; break;      /* main.c gives it to the lag step's policy every field */
    case SK_TAILS_FOLLOWS:                                /* the warp machine, from the next level start (logged) */
        g_cfg.tails_follows = v;
        data_cmd_tails(M.frame, v);
        break;
    case SK_BOSS_RINGS:                                   /* the same, from the next boss's level start (logged) */
        g_cfg.boss_rings = v;
        data_cmd_boss_rings(M.frame, v);
        break;
    default: break;                                       /* next start, or the gauge at the close */
    }
}

static void note_change(void) {
    if (!M.set_noted) cmd_note("settings");
    M.set_noted = 1;
}

static void row_apply(const SRow *r, int v) {
    int old = row_cur(r);
    if (v == old || r->key < 0) return;
    switch (r->key) {
    case SK_SSAA: /* "auto" and the value it means on this console are the same choice */
        if (v == ssaa_eff(settings_config_value(SK_SSAA))) settings_unset(SK_SSAA);
        else if (settings_set(SK_SSAA, v) < 0) return;
        break;
    case SK_LOG: {
        int oc = settings_value(SK_AUDIO_CLOCK);
        if (settings_set_log(v)) { /* the recording went with the log (settings.h) */
            set_line(SK_RECORD, settings_value(SK_RECORD), 1, "next start");
            if (settings_value(SK_AUDIO_CLOCK) != oc) set_line(SK_AUDIO_CLOCK, settings_value(SK_AUDIO_CLOCK), oc, "next start");
        }
        break;
    }
    case SK_RECORD: {
        /* a log turned on by config.txt's record=1 stays on when the recording goes: the file keeps log=1 */
        if (!settings_is_set(SK_LOG)) settings_set(SK_LOG, log_wanted());
        int oc = settings_value(SK_AUDIO_CLOCK);
        settings_set_recording(v);
        if (settings_value(SK_AUDIO_CLOCK) != oc) set_line(SK_AUDIO_CLOCK, settings_value(SK_AUDIO_CLOCK), oc, "next start");
        break;
    }
    default:
        if (settings_set(r->key, v) < 0) return;
        break;
    }
    live_apply(r->key, v);
    set_line(r->key, v, old, when_word(r, v));
    note_change();
}

static const SRow *row_of_key(int key) {
    for (int i = 0; i < NROWS; i++)
        if (k_rows[i].key == key) return &k_rows[i];
    return NULL;
}

/* Reset to config.txt: every key but log and sound_output (no row) leaves the file; the live rows get config.txt's
 * values through their setters (the HUD too, even if the touch cycled it), the gauge at the close, the rest at the next
 * start. */
static void settings_reset(void) {
    int was[SK_COUNT], old[SK_COUNT];
    for (int k = 0; k < SK_COUNT; k++) {
        was[k] = settings_is_set(k);
        old[k] = settings_value(k);
    }
    settings_reset_all();
    for (int k = 0; k < SK_COUNT; k++) {
        if (k == SK_LOG || !was[k] || settings_is_set(k)) continue;
        const SRow *r = row_of_key(k);
        int v = settings_value(k);
        set_line(k, v, old[k], r ? when_word(r, v) : "next start");
    }
    for (int i = 0; i < NROWS; i++)
        if (row_when(&k_rows[i]) == W_LIVE || row_when(&k_rows[i]) == W_LIVEIF) live_apply(k_rows[i].key, settings_value(k_rows[i].key));
    hwlog_printf("ui: frame %lu settings reset to config.txt (the log choice kept)\n", (unsigned long)M.frame);
    note_change();
}

/* the result of the last save, for the status pill after a close */
static const char *g_bnote;
static u32 g_bnote_col, g_bnote_fr, g_bnote_len;

static int save_now(void) {
    g_hw_beat++; /* a sign of life on both sides of the SD write (the watchdog's menu rule) */
    int r = settings_save(M.frame); /* logs "ui: frame N settings saved ..." with its result */
    g_hw_beat++;
    cmd_note(r ? "save-failed" : "saved");
    return r;
}

/* The "N changed" marks once the player leaves the Settings pages (settings_marks_settle): an On that waits for the
 * next start keeps its mark (Pictures, Progress bar, Place names: what On needs was not made at boot). */
static int mark_waits(int key) { return !can_on(key); }

/* Leaving the Settings pages for the first page: the marks settle, and the file is saved once, if anything changed. */
static void settings_leave(void) {
    settings_marks_settle(mark_waits);
    if (!settings_dirty()) return;
    if (save_now()) notice(C_BAD, "Settings NOT saved (SD card). They stay until the app closes.");
    else notice(C_GOOD, "Settings saved.");
}

/* The menu closes: the marks settle, the Boss gauge (after the render job is joined; not while the app is closing),
 * then the save if anything is still unsaved, its result in the status pill. */
static void settings_close(int ret) {
    settings_marks_settle(mark_waits); /* the next opening shows only what waits for the next start */
    if (ret != WM_APT_EXIT) {
        int g = settings_value(SK_HUD_GAUGE);
        if (g != g_cfg.hud_gauge) pvr_c3d_set_hud_gauge(g);
    }
    if (!settings_dirty()) return;
    int r = save_now();
    g_bnote = r ? "SETTINGS NOT SAVED" : "SETTINGS SAVED";
    g_bnote_col = r ? C_BAD : C_GOOD;
    g_bnote_fr = M.frame;
    g_bnote_len = r ? 600 : 180; /* 10 s, 3 s */
}

static int group_changed(int g) {
    int changed = 0;
    for (int i = 0; i < NROWS; i++)
        if (k_rows[i].grp == g && k_rows[i].key >= 0 && !(k_rows[i].key == SK_RECORD && !log_wanted()) && !row_hidden(&k_rows[i]))
            changed += row_changed(&k_rows[i]); /* a recording row that says "needs the log" shows no gold */
    return changed;
}
static int all_changed(void) { /* the first page's count: the rows the groups count */
    int changed = 0;
    for (int g = 0; g < G_N; g++) changed += group_changed(g);
    return changed;
}

/* Without a config.txt (the usual case) the player knows no such file: the texts speak of defaults. */
static int have_cfg(void) { return hw_config_found(); }

static void build_settings(Item *it, int *n) {
    Item *x;
    for (int g = 0; g < G_N; g++) {
        int changed = group_changed(g);
        if (!(x = add(it, n, IT_GROUP, g, 1, k_group[g]))) return;
        x->adj = ADJ_OPEN;
        if (g == G_LOG) snprintf(x->value, sizeof x->value, "%s", log_wanted() ? "On" : "Off");
        else if (changed) snprintf(x->value, sizeof x->value, "%d changed", changed);
        if (changed) x->vcol = C_ACCENT;
    }
    add(it, n, IT_RESET, 0, settings_count_resettable() > 0, have_cfg() ? "Reset to config.txt" : "Reset to defaults");
}

static void build_group(Item *it, int *n, int g) {
    Item *x;
    for (int i = 0; i < NROWS; i++) {
        const SRow *r = &k_rows[i];
        if (r->grp != g || row_hidden(r)) continue;
        if (r->key == KEY_INFO) { /* the file the wanted log writes (from the next start, if that is when it changes) */
            if ((x = add(it, n, IT_INFO, i, 0, r->label)))
                snprintf(x->value, sizeof x->value, "%s", log_wanted() ? "log.txt" : "none");
            continue;
        }
        int needs_log = r->key == SK_RECORD && !log_wanted();
        /* this session runs 50 Hz (config/settings video=, read once at boot): main.c never arms the lag step */
        int needs_60 = r->key == SK_KEEP_SPEED && g_cfg.video != 60;
        int no_upd = r->key == SK_UPDATE_CHECK && !update_in_build(); /* no address or key: its help says so */
        if (!(x = add(it, n, IT_SET, i, !needs_log && !needs_60 && !no_upd, r->label))) return;
        if (needs_log || needs_60 || no_upd) {
            snprintf(x->value, sizeof x->value, "%s", needs_log ? "needs the log" : needs_60 ? "needs 60 Hz"
                                                      : "not in this build");
            continue;
        }
        int v = row_cur(r);
        row_word(r, v, x->value, sizeof x->value);
        if (row_changed(r)) x->vcol = C_ACCENT;
        if (row_tag(r, v)) snprintf(x->tag, sizeof x->tag, "%s next start", g_sym.mid);
        x->adj = ADJ_ON;
        if (row_next(r, -1, 0) != v) x->adj |= ADJ_L;
        if (row_next(r, 1, 0) != v) x->adj |= ADJ_R;
    }
    /* Check now, under the Game page's rows: A starts the check on update.c's worker; the value says while it runs,
     * the help what it found. Greyed while Check for updates is Off (as set now): its help says why. */
    if (g == G_GAME && update_in_build()) {
        char l[40];
        if (update_check_now_row(l, sizeof l) > 0 && (x = add(it, n, IT_CHECK_NOW, 0, 1, l))) {
            if (!settings_value(SK_UPDATE_CHECK)) {
                snprintf(x->value, sizeof x->value, "Off");
                x->vcol = C_OFF;
            } else if (update_checking() && update_checking_word(x->value, sizeof x->value) > 0)
                x->vcol = C_ACCENT;
        }
    }
}

/* The help band's text for a row of a Settings page. all_cfg: with the "config.txt says" clause whether or not the
 * row differs (the band's height is measured so: it stays put when a value changes). */
static void settings_help(const Item *x, char *s, size_t n, int all_cfg) {
    if (page()->kind == P_SETTINGS) {
        /* settings.txt as boot found it: a file not used is replaced by the next save (and kept as settings.old) */
        int fs = settings_file_state();
        const char *file = fs == SF_UNUSED   ? " settings.txt was not used (edited or damaged): saving replaces "
                                               "it, the old one is kept as settings.old."
                           : fs == SF_UNREAD ? " settings.txt or settings.tmp could not be read: changes here "
                                               "are not saved."
                                             : "";
        const char *what;
        if (x && x->id == IT_RESET)
            what = have_cfg() ? "Everything set here goes back to config.txt's value, except the Session log."
                              : "Everything set here goes back to its default, except the Session log.";
        else
            what = have_cfg() ? "Your choices are saved on your SD card and kept for the next start. config.txt is "
                                "not changed."
                              : "Your choices are saved on your SD card and kept for the next start.";
        snprintf(s, n, "%s%s", what, file);
        return;
    }
    s[0] = 0;
    if (x && x->id == IT_CHECK_NOW) {
        int on = g_hs_now > (int)UPD_R_COUNT ? 0 : g_hs_now >= 0 ? 1 : settings_value(SK_UPDATE_CHECK);
        if (update_check_now_text(on, g_hs_now >= 0 ? g_hs_now : -1, s, n) < 0) s[0] = 0;
        return;
    }
    if (!x || x->id != IT_SET) return;
    const SRow *r = &k_rows[x->arg];
    const char *when = "";
    if (r->key == SK_BOTTOM_BG) /* Off always works at once; the menu picture is shown by the game's next menu */
        when = hs_can_on(r->key) ? " Shows when you resume." : " Your own pictures: at the next start.";
    else if (row_when(r) == W_LIVEIF)
        when = hs_can_on(r->key) ? " Shows when you resume." : " On: at the next start.";
    else if (r->key == SK_SSAA) { /* the 3D slider's sentence: the decision's own rule */
        static const char *const k3[] = {k_next_start, k_ssaa_3d, k_no3d};
        when = k3[s3d_help_ssaa(pvr_c3d_console_3d(), pvr_c3d_ssaa3d())];
    }
    char cw[40], c[64] = "";
    if (all_cfg || row_differs(r))
        snprintf(c, sizeof c, have_cfg() ? " config.txt says %s." : " Default: %s.",
                 row_word(r, row_cfg(r), cw, sizeof cw));
    if (r->key == SK_UPDATE_CHECK) { /* update.c's help, then the last check's line (the start's, or a Check now's) on its own line */
        char h[UPD_TEXT_MAX], l[UPD_TEXT_MAX];
        if ((g_hs_upd >= 0 ? update_last_check_as(g_hs_upd, l, sizeof l) : update_last_check(l, sizeof l)) < 0) l[0] = 0;
        if (!update_in_build()) { /* the greyed row: only "This build does not check for updates." */
            snprintf(s, n, "%s", l);
            return;
        }
        if (update_help_text(h, sizeof h) < 0) h[0] = 0;
        snprintf(s, n, "%s%s\n%s", h, c, l);
        return;
    }
    snprintf(s, n, "%s%s%s", r->help ? r->help : "", when, c);
}

#endif /* SETTINGS_ON */

/* ---- the first-start question (warpmenu.h: the play app asks once whether to keep a session log) ---- */
#if SETTINGS_ON
static const char k_q1[] = "The app can keep a session log on your SD card: how the game runs (speed, where you are "
                           "in the game, crashes, updates), your settings, and technical details of the "
                           "console and SD card (model, system version, battery, card size, file names).";
static const char k_q2[] = "The log holds nothing else. It only helps if you attach it to a problem report.";
static const char k_q3[] = "Your choice takes effect the next time you start the game. You can change it in Settings "
                           "(hold SELECT while playing).";
static const char k_qfail[] = "Could not save the answer (SD card). You will be asked again.";
/* The update check's page (warpmenu_update_page): title, three paragraphs and the row, update.c's texts */
static const char *g_upd_txt[6]; /* [5]: a second row (Update now), or NULL */
static const WarpMenuNotes *g_upd_notes; /* the longer list behind its last row (P_NOTES), or NULL: no such row */
/* The Menu's page "Update to %v" (P_UPD_ASK, from the row of the same name): update.c's texts, made when it opens:
 * title, three paragraphs, Not now, Update now */
static char g_ask[6][UPD_TEXT_MAX];
/* The 3D notice (warpmenu_s3d_notice): the start after a 3D picture never finished (s3d_guard.h) */
static const char k_s3d_title[] = "3D is switched off";
static const char k_s3d1[] = "The last time the game showed a 3D picture, it stopped. 3D is off now so that this cannot "
                             "happen again. Everything else is as before.";
/* s3d_guard_boot: a stop of this build lasts until another build tries 3D again (or 3d_check.txt is gone) */
static const char k_s3d2[] = "For now the 3D slider does nothing. A newer version of the game tries 3D again.";
/* the same page for a stop from another build's 3D picture (s3d_guard_stop_lasts 0: the next start tries again) */
static const char k_s3d1o[] = "The last time 3D was shown, by another version of the game, it stopped. 3D is off for "
                              "this start. Everything else is as before.";
static const char k_s3d2o[] = "The next start tries 3D again with this version, and turns it off again if it stops.";
static const char k_s3d3[] = "If it stops again, please tell us about it.";
#endif

static int build_items(Item *it) {
    int n = 0;
    Page *p = page();
    const WarpStatus *st = data_status();
    Item *x;
    char t[64];
    switch (p->kind) {
    case P_MAIN: { /* "Menu": Update to %v (while it can be installed), Warp, then Settings */
        main_state(st, 1);
#if SETTINGS_ON
        {
            char u[64];
            if (update_install_row(u, sizeof u) && (x = add(it, &n, IT_UPD_ROW, 0, 1, u))) x->adj = ADJ_OPEN;
        }
#endif
        if ((x = add(it, &n, IT_WARPS, 0, 1, "Warp"))) {
            x->adj = ADJ_OPEN;
            /* what the Warp page is busy with: the warp waiting or under way, else another character picked */
            if (st->state != WARP_IDLE && !st->landed) {
                snprintf(x->value, sizeof x->value, "%.39s", target_text(t, sizeof t, st));
                x->vcol = st->state == WARP_ARMED ? C_WARN : C_VALUE;
            } else if (M.ch != st->game_char) {
                snprintf(x->value, sizeof x->value, "as %s", data_char_name(M.ch));
                x->vcol = C_ACCENT;
            }
        }
#if SETTINGS_ON
        if ((x = add(it, &n, IT_SETTINGS, 0, 1, "Settings"))) {
            int k = all_changed();
            if (k) snprintf(x->value, sizeof x->value, "%d changed", k);
            if (k) x->vcol = C_ACCENT;
            x->adj = ADJ_OPEN;
        }
#endif
        break;
    }
    case P_WARP: {
        int can = main_state(st, 0);
        /* no warp waiting or on its way (landed: the player is there, only the place's own scene still holds the
         * controls, and a new warp may be chosen as in any other scene) */
        const int idle = st->state == WARP_IDLE || st->landed;
        /* (a warp as another character only until the machine pauses the game: warp_cancel) */
        if (st->state == WARP_ARMED && (st->drive <= WARP_DRIVE_WAIT || st->drive == WARP_DRIVE_TITLE) &&
            (x = add(it, &n, IT_CANCEL, 0, 1, "Cancel the warp")))
            snprintf(x->value, sizeof x->value, "%.39s", target_text(t, sizeof t, st));
        if (idle && (x = add(it, &n, IT_CHAR, 0, 1, "Character"))) { /* whom the warps play */
            snprintf(x->value, sizeof x->value, "%s", data_char_name(M.ch));
            x->vcol = M.ch != st->game_char ? C_ACCENT : C_VALUE;
            x->adj = ADJ_ON | ADJ_L | ADJ_R;
        }
        if (idle) /* while a warp waits or runs only Cancel matters */
            for (int c = 0; c < WT_NCAT; c++) {
                int k = count_targets(M.ch, c);
                if (c == WT_EXTRA && !k) continue; /* only Sonic has places outside the story */
                if ((x = add(it, &n, IT_CAT, c, can && k > 0, cat_name(c)))) x->adj = ADJ_OPEN;
            }
        if ((x = add(it, &n, IT_LIVES, 0, 1, "Lives"))) {
            snprintf(x->value, sizeof x->value, "%s", st->lives ? "Refill" : "Normal");
            x->vcol = st->lives ? C_GOOD : C_VALUE;
        }
        break;
    }
    case P_LEVELS:
        M.nlv = gather(M.ch, p->cat, M.lv, 32);
        for (int i = 0; i < M.nlv; i++) {
            Lvl *l = &M.lv[i];
            if (!(x = add(it, &n, IT_LEVEL, i, 1, l->name ? l->name : "?"))) break;
            if (l->nacts == 1) { /* one entry: nothing for a stage the character plays in one section, a boss
                                  * (Knuckles' Chaos 6 is act id 1, his only one) or a Chao area; outside the story
                                  * whose section it is ("Big's section") */
                warp_section_label(M.ch, l->lv, l->act[0], x->value, sizeof x->value);
            } else {
                snprintf(x->value, sizeof x->value, "%d %s", l->nacts, entries_word(l->cat));
                x->adj = ADJ_OPEN; /* it opens the sections list: the labelled count, then the arrow */
            }
        }
        break;
    case P_ACTS: {
        if (p->li < 0 || p->li >= M.nlv) break;
        Lvl *l = &M.lv[p->li];
        for (int a = 0; a < l->nacts; a++) {
            warp_section_label(M.ch, l->lv, l->act[a], t, sizeof t);
            if (!add(it, &n, IT_ACT, a, 1, t)) break;
        }
        break;
    }
    case P_CONFIRM:
        add(it, &n, IT_WARP, 0, 1, "Warp now");
        add(it, &n, IT_BACK, 0, 1, "Back");
        break;
    case P_WARN: /* "No" first, as the Reset page */
        add(it, &n, IT_BACK, 0, 1, k_warn_no);
        add(it, &n, IT_WARP_YES, 0, 1, k_warn_yes);
        break;
#if SETTINGS_ON
    case P_SETTINGS: build_settings(it, &n); break;
    case P_SET_GROUP: build_group(it, &n, p->cat); break;
    case P_SET_RESET:
        add(it, &n, IT_BACK, 0, 1, "No");
        add(it, &n, IT_RESET_YES, 0, 1, "Yes, reset");
        break;
    case P_QUESTION:
        if (M.qfail) break; /* the failure's line instead of the rows, until A */
        add(it, &n, IT_ANSWER, 0, 1, "No, thanks");
        add(it, &n, IT_ANSWER, 1, 1, "Yes, keep a session log");
        break;
    case P_UPDATE:
        add(it, &n, IT_ANSWER, 0, 1, g_upd_txt[4] ? g_upd_txt[4] : "OK");
        if (g_upd_txt[5]) add(it, &n, IT_ANSWER, 1, 1, g_upd_txt[5]);
        if (g_upd_notes && (x = add(it, &n, IT_NOTES, 0, 1, g_upd_notes->row))) x->adj = ADJ_OPEN;
        break;
    case P_NOTES: break; /* a page of text without rows */
    case P_UPD_ASK:
        add(it, &n, IT_BACK, 0, 1, g_ask[4]);
        add(it, &n, IT_UPD_YES, 0, 1, g_ask[5]);
        break;
    case P_S3D_NOTICE: add(it, &n, IT_ANSWER, 0, 1, "OK"); break;
#endif
    }
    return n;
}

static int first_enabled(const Item *it, int n, int from, int dir) {
    for (int k = 0; k < n; k++) {
        int i = ((from + dir * k) % n + n) % n;
        if (it[i].enabled) return i;
    }
    return from;
}

/* Up/Down: the next enabled row in that direction, no wrap-around (Up on the first row stays there). */
static int step_sel(const Item *it, int n, int sel, int dir) {
    for (int i = sel + dir; i >= 0 && i < n; i += dir)
        if (it[i].enabled) return i;
    return sel;
}

/* ---- drawing -------------------------------------------------------------------------------- */

static float baseline_in(float y, float h, float scale) { return floorf(y + h * 0.5f + bottom_ui_cap_height(scale) * 0.5f + 0.5f); }

static float line_pitch(float sc) { return floorf(bottom_ui_line_height(sc) * 0.92f + 0.5f); }

/* The greedy word wrap's next line of s, at most maxw wide, into line[160]; returns its bytes. A '\n' ends a line where
 * it stands (the update check's "Last check" line under its help). */
static size_t wrap_line(const char *s, float maxw, float sc, char *line) {
    const size_t cap = 160;
    size_t best = 0, i = 0;
    while (1) {
        while (s[i] && s[i] != ' ' && s[i] != '\n') i++;
        if (i >= cap) break;
        memcpy(line, s, i);
        line[i] = 0;
        if (best && bottom_ui_measure(line, sc) > maxw) break;
        best = i;
        if (!s[i] || s[i] == '\n') break;
        i++;
    }
    if (!best) {
        size_t k = strcspn(s, "\n");
        best = k < cap - 1 ? k : cap - 1;
    }
    if (best > 1 && strcspn(s, " \n") >= best) { /* one word wider than the line (a point from the notice may be one):
                                                    cut it where it fits, at a whole UTF-8 sequence */
        memcpy(line, s, best);
        line[best] = 0;
        while (best > 1 && bottom_ui_measure(line, sc) > maxw) {
            do best--;
            while (best > 1 && ((unsigned char)s[best] & 0xC0) == 0x80);
            line[best] = 0;
        }
    }
    memcpy(line, s, best);
    line[best] = 0;
    return best;
}

/* The text wrapped from baseline y; returns the baseline below the last line. draw 0: measures only. */
static float wrap_text(float x, float y, float maxw, const char *s, float sc, u32 col, int draw) {
    const float lh = line_pitch(sc);
    char line[160];
    while (*s) {
        size_t best = wrap_line(s, maxw, sc, line);
        if (draw && best) bottom_ui_text(x, y, line, sc, col, 0);
        y += lh;
        s += best;
        if (*s == '\n') s++;
        while (*s == ' ') s++;
    }
    return y;
}

static float text_wrap(float x, float y, float maxw, const char *s, float sc, u32 col) {
    return wrap_text(x, y, maxw, s, sc, col, 1);
}

#if SETTINGS_ON
/* The help band's height on a Settings page at text size sc: the longest help any row of the page can show in any
 * state the page can reach while it is shown, so that the list of rows never moves while the player is on it (not when
 * the selection moves, not when a value on the page changes, not when an answer arrives). Each row is measured with its
 * "config.txt says" (or "Default:") clause, and in every state its help depends on: can_on's two answers (pictures that
 * load later), each result of the update check for its "Last check" line, and each state of the Check now row
 * (checking, every result, Check for updates Off). What the page cannot change (a value on
 * another page, this start's 3D state) is measured as it is. t: a work buffer of tn bytes. */
static float help_band_h(const Item *it, int n, float sc, char *t, size_t tn) {
    float hmax = 0.0f;
    for (int i = 0; i < n; i++) {
        const SRow *r = it[i].id == IT_SET ? &k_rows[it[i].arg] : NULL;
        const int ncan = r && (r->key == SK_BOTTOM_BG || row_when(r) == W_LIVEIF) ? 2 : 1;
        const int nupd = r && r->key == SK_UPDATE_CHECK && update_in_build() ? (int)UPD_R_COUNT
                         : it[i].id == IT_CHECK_NOW                            ? (int)UPD_R_COUNT + 2
                                                                               : 1;
        const int now_row = it[i].id == IT_CHECK_NOW;
        for (int c = 0; c < ncan; c++)
            for (int u = 0; u < nupd; u++) {
                g_hs_can = ncan > 1 ? c : -1;
                g_hs_upd = nupd > 1 && !now_row ? u : -1;
                g_hs_now = now_row ? u : -1;
                settings_help(&it[i], t, tn, 1);
                float h = wrap_text(14.0f, 0.0f, SW - 28.0f, t, sc, 0, 0);
                if (h > hmax) hmax = h;
            }
    }
    g_hs_can = g_hs_upd = g_hs_now = -1;
    return hmax;
}
#endif /* SETTINGS_ON */

static void draw_chrome(const char *title, const char *right, u32 right_col) {
    if (g_light) bottom_ui_rect(0.0f, 0.0f, SW, 240.0f, C_SHADE_LT, C_SHADE_LB);
    else bottom_ui_rect(0.0f, 0.0f, SW, 240.0f, C_SHADE_T, C_SHADE_B);
    bottom_ui_rect(0.0f, 0.0f, SW, TITLE_H, C_TITLE_T, C_TITLE_B);
    bottom_ui_rect(0.0f, TITLE_H, SW, TITLE_H + 1.0f, C_EDGE, C_EDGE);
    float b = baseline_in(0.0f, TITLE_H, SC_TITLE);
    bottom_ui_text(12.0f, b, title, SC_TITLE, C_WHITE, 0);
    if (right && right[0]) bottom_ui_text(SW - 12.0f, baseline_in(0.0f, TITLE_H, SC_ROW), right, SC_ROW, right_col, 2);
    bottom_ui_rect(0.0f, FOOT_Y, SW, 240.0f, C_FOOT_T, C_FOOT_B);
    bottom_ui_rect(0.0f, FOOT_Y, SW, FOOT_Y + 1.0f, 0x2B3A5CFFu, 0x2B3A5CFFu);
}

/* "<icon> Choose   <icon> Back" on the left, a third hint on the right. */
static void draw_hints(const char *a_text, const char *b_text, const char *right) {
    float y = baseline_in(FOOT_Y + 1.0f, 240.0f - FOOT_Y - 1.0f, SC_NOTE), x = 12.0f;
    if (a_text) {
        x += bottom_ui_text(x, y, g_sym.a, SC_ROW, C_WHITE, 0) + 4.0f;
        x += bottom_ui_text(x, y, a_text, SC_NOTE, C_HINT, 0) + 14.0f;
    }
    if (b_text) {
        x += bottom_ui_text(x, y, g_sym.b, SC_ROW, C_WHITE, 0) + 4.0f;
        bottom_ui_text(x, y, b_text, SC_NOTE, C_HINT, 0);
    }
    if (right) bottom_ui_text(SW - 12.0f, y, right, SC_SMALL, C_DIM, 2);
}

/* Where the game is paused, for the first page: "Paused in Station Square, area 2", "Paused in Sky Deck, section 3"
 * (a section among the playing character's own, only when it has several there), "Paused in Casinopolis". */
static void where_text(char *s, size_t n) {
    char t[64];
    u32 mode = sa_rd32(SA_V_GAMEMODE);
    if (mode == 4 || mode == 5) {
        int lv = (int)sa_rd16(SA_V_LEVEL), act = (int)sa_rd16(SA_V_ACT), m = 0;
        int k = warp_section((int)sa_rd16(SA_V_CHAR), lv, act, &m);
        const char *nm = level_name(lv);
        if (lv >= 26 && lv <= 34) snprintf(t, sizeof t, "%s, area %d", nm ? nm : "a field", act + 1);
        else if (k && m > 1) snprintf(t, sizeof t, "%s, section %d", nm ? nm : "a level", k);
        else snprintf(t, sizeof t, "%s", nm ? nm : "a level");
    } else snprintf(t, sizeof t, "%s", mode == 0xA || mode == 0xB ? "the title menus" : mode == 0x10 ? "the story start" : "a load");
    snprintf(s, n, "Paused in %s%s", t, (mode == 4 || mode == 5) && sa_rd32(SA_V_DEMO) ? " (title demo)" : "");
}

/* The scroll bar beside a list from y0 on, h high: `shown` of `all` in view, `above` of them out of view above. */
static void draw_scroll(float y0, float h, float above, float shown, float all) {
    float th = h * shown / all, ty = y0 + h * above / all;
    if (ty > y0 + h - th) ty = y0 + h - th;
    bottom_ui_rect(SW - 8.0f, y0 + 1.0f, SW - 6.0f, y0 + h - 1.0f, 0xFFFFFF26u, 0xFFFFFF26u);
    bottom_ui_rect(SW - 9.0f, ty + 1.0f, SW - 5.0f, ty + th - 1.0f, 0xC8D6F0C0u, 0xC8D6F0C0u);
}

/* The rows of a page from y0 to y1, each rh high. */
static void draw_rows(const Item *it, int n, float y0, float y1, float rh) {
    Page *p = page();
    int vis = (int)((y1 - y0) / rh);
    if (vis < 1) vis = 1;
    if (p->sel < p->top) p->top = p->sel;
    if (p->sel >= p->top + vis) p->top = p->sel - vis + 1;
    if (p->top > n - vis) p->top = n - vis > 0 ? n - vis : 0;
    int scroll = n > vis;
    float right = scroll ? VALUE_X - 6.0f : VALUE_X, bar_x1 = scroll ? SW - 12.0f : SW - 6.0f;
    for (int i = p->top; i < n && i < p->top + vis; i++) {
        const Item *x = &it[i];
        float y = y0 + (float)(i - p->top) * rh, b = baseline_in(y, rh, SC_ROW);
        int sel = i == p->sel && x->enabled;
        if (sel) {
            bottom_ui_rect(6.0f, y + 1.0f, bar_x1, y + rh - 1.0f, C_SEL_T, C_SEL_B);
            bottom_ui_rect(6.0f, y + 1.0f, 9.0f, y + rh - 1.0f, C_ACCENT, C_ACCENT);
        }
        u32 col = !x->enabled ? C_OFF : sel ? C_WHITE : C_TEXT;
        bottom_ui_text(ROW_X, b, x->label, SC_ROW, col, 0);
        /* right to left: the open arrow or the tag, the right arrow, the value, the left arrow */
        float vx = right;
        if (x->adj & ADJ_OPEN)
            vx -= bottom_ui_text(vx, b, g_sym.rt, SC_SMALL, !x->enabled ? C_OFF : sel ? C_WHITE : C_VALUE, 2) + 5.0f;
        if (x->tag[0]) vx -= bottom_ui_text(vx, b, x->tag, SC_NOTE, x->enabled ? C_WARN : C_OFF, 2) + 4.0f;
        int arrows = sel && (x->adj & ADJ_ON);
        float aw = arrows ? bottom_ui_measure(g_sym.rt, SC_SMALL) : 0.0f;
        if (arrows) {
            if (x->adj & ADJ_R) bottom_ui_text(vx, b, g_sym.rt, SC_SMALL, C_ACCENT, 2);
            vx -= aw + 3.0f;
        }
        if (x->value[0]) vx -= bottom_ui_text(vx, b, x->value, SC_NOTE, !x->enabled ? C_OFF : sel ? C_WHITE : x->vcol, 2);
        if (arrows && (x->adj & ADJ_L)) bottom_ui_text(vx - 3.0f, b, g_sym.lt, SC_SMALL, C_ACCENT, 2);
    }
    if (scroll) draw_scroll(y0, (float)vis * rh, (float)p->top, (float)vis, (float)n);
}
static void draw_items(const Item *it, int n, float y0, float y1) { draw_rows(it, n, y0, y1, ROW_H); }

/* A band of text under the title (state, notice or help); returns the y the list starts at. */
static float top_band(const char *s1, u32 c1, const char *s2, u32 c2) {
    float y = LIST_Y0 + 1.0f, yb = y + bottom_ui_cap_height(SC_NOTE) + 3.0f;
    if (s1 && s1[0]) yb = text_wrap(14.0f, yb, SW - 28.0f, s1, SC_NOTE, c1);
    if (s2 && s2[0]) yb = text_wrap(14.0f, yb, SW - 28.0f, s2, SC_NOTE, c2);
    return yb - 6.0f;
}

/* Three paragraphs above two rows (the question, the warp page) or three (the update page with "What's new") in the
 * largest of three sizes that leaves room for the rows; last_small: the third paragraph at most SC_SMALL and dim (the
 * question's), else as the others. */
/* The size draw_paras uses (*sc), where the paragraphs end at it (*end), and 1 when they fit above the rows at one of
 * the three sizes; 0: not even at the smallest, which is then drawn anyway (draw_paras says what gives way). Above three
 * rows the gap before an empty third paragraph is not counted: on a console four points of one line need it. */
static int paras_size(const char *p1, const char *p2, const char *p3, int last_small, int nrows, float *sc, float *end) {
    float y0 = LIST_Y0 + 1.0f + bottom_ui_cap_height(SC_NOTE) + 3.0f, rows = LIST_Y1 - (float)nrows * ROW_H;
    static const float sizes[3] = {SC_NOTE, SC_SMALL, 0.42f};
    for (int i = 0; i < 3; i++) {
        float s3 = last_small && sizes[i] > SC_SMALL ? SC_SMALL : sizes[i];
        float y = wrap_text(14.0f, y0, SW - 28.0f, p1, sizes[i], 0, 0) + 4.0f;
        y = wrap_text(14.0f, y, SW - 28.0f, p2, sizes[i], 0, 0) + (nrows > 2 && !p3[0] ? 0.0f : 4.0f);
        y = wrap_text(14.0f, y, SW - 28.0f, p3, s3, 0, 0);
        *sc = sizes[i];
        *end = y - line_pitch(s3) + 3.0f; /* the last baseline and its descenders */
        if (*end <= rows) return 1;
    }
    return 0;
}

/* Returns the height the rows below may have: ROW_H; above three rows less, when the paragraphs that fitted above two
 * need the room even in the smallest text (warpmenu_update_page trims the points for two rows). So the third row makes
 * the text smaller, then the rows closer, and never costs a point. */
static float draw_paras(const char *p1, const char *p2, const char *p3, int last_small, int nrows) {
    float y0 = LIST_Y0 + 1.0f + bottom_ui_cap_height(SC_NOTE) + 3.0f, sc, end;
    const int fit = paras_size(p1, p2, p3, last_small, nrows, &sc, &end);
    float s3 = last_small && sc > SC_SMALL ? SC_SMALL : sc;
    float y = text_wrap(14.0f, y0, SW - 28.0f, p1, sc, C_TEXT) + 4.0f;
    y = text_wrap(14.0f, y, SW - 28.0f, p2, sc, C_TEXT) + 4.0f;
    text_wrap(14.0f, y, SW - 28.0f, p3, s3, last_small ? C_DIM : C_TEXT);
    if (fit || nrows < 3) return ROW_H;
    const float rh = floorf((LIST_Y1 - end) / (float)nrows);
    return rh < 12.0f ? 12.0f : rh; /* 12: what is left by paragraphs that just fit above two rows */
}

#if SETTINGS_ON
/* The longer list (P_NOTES) from its line `top` on, as far as the page has room: each note after a bullet, its further
 * lines set in under the first, a little air between two notes. *above: the height of the lines above `top`, *all: the
 * whole list's (the scroll bar). Returns 1 while lines are left below the page. draw 0: measures only. */
static int notes_lines(int top, int draw, float *above, float *all) {
    const float lh = line_pitch(SC_NOTE), air = 4.0f, y0 = LIST_Y0 + 1.0f + bottom_ui_cap_height(SC_NOTE) + 3.0f;
    const char *bullet = warpmenu_bullet();
    const float in = bottom_ui_measure(bullet, SC_NOTE) + bottom_ui_measure(" ", SC_NOTE);
    float y = 0.0f;
    int k = 0, more = 0;
    *above = 0.0f;
    for (int i = 0; i < g_upd_notes->n; i++) {
        const char *s = g_upd_notes->text[i];
        if (i) y += air;
        for (int first = 1; *s; first = 0, k++, y += lh) {
            char line[160];
            size_t b = wrap_line(s, SW - 28.0f - in, SC_NOTE, line);
            if (k == top) *above = y;
            if (k >= top) {
                const float yb = y0 + y - *above;
                if (yb + 3.0f > LIST_Y1) more = 1; /* the baseline and its descenders */
                else if (draw) {
                    if (first) bottom_ui_text(14.0f, yb, bullet, SC_NOTE, C_TEXT, 0);
                    bottom_ui_text(14.0f + in, yb, line, SC_NOTE, C_TEXT, 0);
                }
            }
            s += b;
            while (*s == ' ') s++;
        }
    }
    *all = y;
    return more;
}
#endif

static void draw_page(const Item *it, int n) {
    Page *p = page();
    const char *chn = data_char_name(M.ch);
    char t[640]; /* a Settings help: the longest is Check for updates' with its "Last check" line (about 400) */
    g_light = 0;
    bottom_ui_begin();
    switch (p->kind) {
    case P_MAIN: /* "Menu" (no character name: it is the Warp page's) */
    case P_WARP: {
        int top = p->kind == P_MAIN;
        if (top) draw_chrome("Menu", NULL, 0);
        else draw_chrome("Warp", M.ch >= 0 ? chn : "", C_ACCENT);
        float y = LIST_Y0 + 1.0f;
        const char *nt = page_notice();
        if (M.state[0] || nt[0]) { /* the state sentence, then the page's last command's result */
            y = top_band(M.state, M.state_col, nt, M.notice_col);
            if (data_status()->warped) { /* after the first warp the reminder stays under any sentence */
                float bq = y + bottom_ui_cap_height(SC_SMALL) + 3.0f;
                y += text_wrap(14.0f, bq, SW - 28.0f, k_warn_quiet, SC_SMALL, C_DIM) - bq + 2.0f;
            }
        } else { /* where the game waits; after the first warp, that the save file is no longer written */
            where_text(t, sizeof t);
            float b = y + bottom_ui_cap_height(SC_SMALL) + 3.0f;
            bottom_ui_text(14.0f, b, t, SC_SMALL, C_DIM, 0);
            y += 15.0f;
            if (data_status()->warped) y += text_wrap(14.0f, b + 15.0f, SW - 28.0f, k_warn_quiet, SC_SMALL, C_DIM) - (b + 15.0f);
            if (!top && M.ch != data_status()->game_char) { /* the Character row's pick needs a story start */
                float b2 = y + bottom_ui_cap_height(SC_SMALL) + 3.0f;
                y += text_wrap(14.0f, b2, SW - 28.0f, k_char_main, SC_SMALL, C_WARN) - b2 + 2.0f;
            }
        }
#if SETTINGS_ON
        if (top) { /* under the state sentence: the update check's reminder while a newer version is known */
            char u[UPD_TEXT_MAX];
            if (update_menu_line(u, sizeof u)) {
                float b3 = y + bottom_ui_cap_height(SC_SMALL) + 3.0f;
                y += text_wrap(14.0f, b3, SW - 28.0f, u, SC_SMALL, C_ACCENT) - b3 + 2.0f;
            }
        }
#endif
        draw_items(it, n, y, LIST_Y1);
        draw_hints("Choose", top ? "Resume" : "Back", NULL);
        break;
    }
    case P_LEVELS:
        draw_chrome(cat_name(p->cat), chn, C_ACCENT);
        draw_items(it, n, LIST_Y0, LIST_Y1);
        draw_hints("Choose", "Back", NULL);
        break;
    case P_ACTS:
        draw_chrome(p->li >= 0 && p->li < M.nlv && M.lv[p->li].name ? M.lv[p->li].name : "?", chn, C_ACCENT);
        draw_items(it, n, LIST_Y0, LIST_Y1);
        draw_hints("Choose", "Back", NULL);
        break;
    case P_CONFIRM: {
        draw_chrome("Warp to", chn, C_ACCENT);
        const char *nm = p->li >= 0 && p->li < M.nlv && M.lv[p->li].name ? M.lv[p->li].name : level_name(p->lv);
        bottom_ui_text(SW * 0.5f, 62.0f, nm ? nm : "?", 0.86f, C_WHITE, 1);
        /* the second line: the section (not for a stage the character plays in one section), the area */
        warp_section_label(M.ch, p->lv, p->act, t, sizeof t);
        int show_act = t[0] != 0;
        if (show_act) bottom_ui_text(SW * 0.5f, 86.0f, t, 0.66f, C_ACCENT, 1);
        snprintf(t, sizeof t, "as %s", chn);
        bottom_ui_text(SW * 0.5f, show_act ? 106.0f : 88.0f, t, SC_NOTE, C_DIM, 1);
        char how[200];
        if (M.ch != data_status()->game_char) snprintf(how, sizeof how, k_char_confirm, data_char_possessive(M.ch));
        else
            snprintf(how, sizeof how, "%s", in_level() && (int)sa_rd16(SA_V_LEVEL) == p->lv
                                                ? "Same level as now: the warp may go through a field first."
                                                : "The warp starts at the next free play: not in cutscenes, results, "
                                                  "pause or saving.");
        /* the table's remark only where the second line does not say it ("Section 3 (snowboard)" does): above the
         * sentence, in the room of the section line, which holds two lines (tests/warp_check.c measures every remark);
         * the sentence alone fills the three lines down to the rows */
        const char *rm = show_act ? NULL : p->note;
        if (rm)
            text_wrap(24.0f, 128.0f - wrap_text(24.0f, 0.0f, SW - 48.0f, rm, SC_SMALL, 0, 0), SW - 48.0f, rm, SC_SMALL,
                      C_TEXT);
        text_wrap(24.0f, 130.0f, SW - 48.0f, how, SC_SMALL, C_DIM);
        draw_items(it, n, 170.0f, LIST_Y1);
        draw_hints("Choose", "Back", NULL);
        break;
    }
    case P_WARN: /* no character name, as the Settings pages and the question */
        draw_chrome(k_warn_title, NULL, 0);
        draw_paras(k_warn1, k_warn2, k_warn3, 0, 2);
        draw_items(it, n, LIST_Y1 - 2.0f * ROW_H, LIST_Y1);
        draw_hints("Choose", "Back", NULL);
        break;
#if SETTINGS_ON
    /* the Settings pages and the question show no character name and no frame */
    case P_SETTINGS:
    case P_SET_GROUP: {
        const Item *x = n && p->sel < n ? &it[p->sel] : NULL;
        if (x && x->id == IT_SET && k_rows[x->arg].key == SK_BOTTOM_DIM) g_light = 1; /* the picture behind shows */
        draw_chrome(p->kind == P_SETTINGS ? "Settings" : k_group[p->cat], NULL, 0);
        /* The band is as high as the longest help any row of the page can show in any state the page can reach
         * (help_band_h), so the list stays put while the selection, a value or an answer changes; in the largest of
         * three sizes that leaves room for every row, else the smallest, and then the list scrolls if the rows still
         * do not fit. */
        static const float sizes[3] = {SC_NOTE, SC_SMALL, 0.42f};
        float sc = sizes[2], yb = 0.0f, hmax = 0.0f;
        for (int k = 0; k < 3; k++) {
            sc = sizes[k];
            yb = LIST_Y0 + 1.0f + bottom_ui_cap_height(sc) + 3.0f;
            hmax = help_band_h(it, n, sc, t, sizeof t);
            if (yb + hmax - 6.0f + (float)n * ROW_H <= LIST_Y1) break;
        }
        settings_help(x, t, sizeof t, 0);
        text_wrap(14.0f, yb, SW - 28.0f, t, sc, C_DIM);
        draw_items(it, n, yb + hmax - 6.0f, LIST_Y1);
        if (p->kind == P_SETTINGS) draw_hints("Choose", "Back", NULL);
        else {
            char adj[24];
            snprintf(adj, sizeof adj, "%s%s adjust", g_sym.lt, g_sym.rt);
            draw_hints("Change", "Back", adj);
        }
        break;
    }
    case P_SET_RESET:
        draw_chrome(have_cfg() ? "Reset to config.txt" : "Reset to defaults", NULL, 0);
        text_wrap(24.0f, 62.0f, SW - 48.0f,
                  have_cfg() ? "Every setting changed here, at this start or an earlier one, goes back to config.txt's "
                               "value. Your Session log choice "
                               "stays: it is your answer. Live settings change at once (Tails follows Sonic at the "
                               "next stage start, Reset rings at bosses at the next boss), the others at the next "
                               "start."
                             : "Every setting changed here, at this start or an earlier one, goes back to its default. "
                               "Your Session log choice stays: it "
                               "is your answer. Live settings change at once (Tails follows Sonic at the next stage "
                               "start, Reset rings at bosses at the next boss), the others at the next start.",
                  SC_NOTE, C_TEXT);
        draw_items(it, n, 170.0f, LIST_Y1);
        draw_hints("Choose", "Back", NULL);
        break;
    case P_QUESTION:
        draw_chrome("Help improve the game?", NULL, 0);
        draw_paras(k_q1, k_q2, k_q3, 1, 2);
        if (M.qfail)
            text_wrap(14.0f, LIST_Y1 - 2.0f * ROW_H + bottom_ui_cap_height(SC_NOTE) + 3.0f, SW - 28.0f, k_qfail, SC_NOTE,
                      C_BAD);
        draw_items(it, n, LIST_Y1 - 2.0f * ROW_H, LIST_Y1);
        draw_hints(M.qfail ? "Go on" : "Choose", NULL, NULL);
        break;
    case P_UPDATE: {
        draw_chrome(g_upd_txt[0] ? g_upd_txt[0] : "", NULL, 0);
        const float rh = draw_paras(g_upd_txt[1] ? g_upd_txt[1] : "", g_upd_txt[2] ? g_upd_txt[2] : "",
                                    g_upd_txt[3] ? g_upd_txt[3] : "", 1, n > 2 ? n : 2);
        draw_rows(it, n, LIST_Y1 - (float)n * rh, LIST_Y1, rh);
        draw_hints(n > 1 ? "Choose" : "Go on", NULL, NULL);
        break;
    }
    case P_NOTES: {
        float above, all;
        const float h = LIST_Y1 - LIST_Y0;
        draw_chrome(g_upd_notes->title, NULL, 0);
        const int longer = notes_lines(p->top, 1, &above, &all) || p->top;
        /* in view: from the first line's top to the last baseline's descenders, notes_lines' own bound (a little less than h) */
        if (longer) draw_scroll(LIST_Y0, h, above, h - 7.0f - bottom_ui_cap_height(SC_NOTE) + line_pitch(SC_NOTE), all);
        draw_hints(NULL, "Back", longer ? "Up, Down: scroll" : NULL);
        break;
    }
    case P_UPD_ASK:
        draw_chrome(g_ask[0], NULL, 0);
        draw_paras(g_ask[1], g_ask[2], g_ask[3], 0, 2);
        draw_items(it, n, LIST_Y1 - 2.0f * ROW_H, LIST_Y1);
        draw_hints("Choose", "Back", NULL);
        break;
    case P_S3D_NOTICE:
        draw_chrome(k_s3d_title, NULL, 0);
        draw_paras(pvr_c3d_stereo_stop_lasts() ? k_s3d1 : k_s3d1o, pvr_c3d_stereo_stop_lasts() ? k_s3d2 : k_s3d2o, k_s3d3,
                   1, 2);
        draw_items(it, n, LIST_Y1 - ROW_H, LIST_Y1);
        draw_hints("Go on", NULL, NULL);
        break;
#endif
    }
    bottom_ui_end();
}

/* ---- commands ------------------------------------------------------------------------------- */

/* warp_arm's refusal (r = -WARP_REF_*) as a sentence for the notice. */
static const char *refusal(int r) { return warp_why_text(warp_why_refused(-r, data_status())); }

/* One page back (B, or a Back row); leaving the Settings pages for the first page saves them. */
static void go_back(void) {
    int was = page()->kind;
    if (M.depth) M.depth--;
#if SETTINGS_ON
    if (was == P_SETTINGS && page()->kind == P_MAIN) settings_leave();
#else
    (void)was;
#endif
}

/* "Warp now" (and the save page's "Yes, warp"): arm the warp; armed, the menu closes (WM_RESUME); refused, the first
 * page with the reason (-1). */
static int arm_warp(int lv, int act) {
    char t[64], a[16] = "";
    int as = warp_as();
    if (as >= 0) snprintf(a, sizeof a, " as %d", as);
    int r = data_cmd_warp(M.frame, lv, act, as);
    snprintf(t, sizeof t, "warp %d,%d%s%s", lv, act, a, r > 0 ? "" : " refused");
    cmd_note(t);
    if (r > 0) return WM_RESUME; /* a confirmed warp closes the menu */
    while (M.depth && page()->kind != P_WARP) M.depth--; /* back to the Warp page, the reason on it */
    page()->sel = 0;
    notice(C_BAD, "%s", refusal(r));
    return -1;
}

/* -1: stay open; else WM_* */
static int activate(const Item *x) {
    Page *p = page();
    u32 fr = M.frame;
    if (!x->enabled) return -1;
    switch (x->id) {
    case IT_WARPS:
        push(P_WARP);
        break;
    case IT_CAT:
        push(P_LEVELS);
        page()->cat = x->arg;
        break;
    case IT_LEVEL: {
        Lvl *l = &M.lv[x->arg];
        if (l->nacts == 1) {
            push(P_CONFIRM);
            page()->cat = l->cat; /* the row's own category (labels), also under "Outside the story" */
            page()->li = x->arg;
            page()->lv = l->lv;
            page()->act = l->act[0];
            page()->note = l->note[0];
        } else {
            push(P_ACTS);
            page()->cat = l->cat;
            page()->li = x->arg;
        }
        break;
    }
    case IT_ACT: {
        Lvl *l = &M.lv[p->li];
        push(P_CONFIRM);
        page()->lv = l->lv;
        page()->act = l->act[x->arg];
        page()->note = l->note[x->arg];
        break;
    }
    case IT_WARP:
        if (!g_warn_ok) { /* the session's first warp: the save page first (it inherits the target) */
            push(P_WARN);
            M.warn_shown = M.warn_armed = 0;
            break;
        }
        return arm_warp(p->lv, p->act);
    case IT_WARP_YES:
        g_warn_ok = 1;
        cmd_note("save page ok");
        return arm_warp(p->lv, p->act);
    case IT_BACK:
        go_back();
        break;
    case IT_CANCEL:
        data_cmd_cancel(fr);
        cmd_note("cancel");
        /* (a warp as another character closed the save file at its arming: it stays closed) */
        notice(C_DIM, "The warp was cancelled.%s",
               data_status()->warped ? " Your save file stays closed until you restart the game." : "");
        break;
    case IT_CHAR: /* A: the next character */
        char_step(1);
        break;
    case IT_LIVES: {
        int on = !data_status()->lives;
        data_cmd_lives(fr, on);
        cmd_note(on ? "lives on" : "lives off");
        if (on) notice(C_GOOD, "Lives: Refill. A GAME OVER cannot happen.");
        else notice(C_WARN, "Lives: Normal, the game's own (a GAME OVER can happen). Press A again for Refill.");
        break;
    }
#if SETTINGS_ON
    case IT_SETTINGS:
        push(P_SETTINGS);
        break;
    case IT_UPD_ROW: /* the page that asks, with the warning that the game closes at the end */
        if (!update_install_ask(g_ask[0], g_ask[1], g_ask[2], g_ask[3], g_ask[4], g_ask[5], UPD_TEXT_MAX)) break;
        push(P_UPD_ASK);
        M.warn_shown = M.warn_armed = 0;
        break;
    case IT_UPD_YES: { /* Update now: the install's page, its own loop; the Menu comes back after a failure */
        cmd_note("update now");
        int r = warpmenu_install_page(fr, 1);
        if (r == WM_APT_EXIT) return WM_APT_EXIT;
        while (M.depth) M.depth--;
        page()->sel = 0;
        break;
    }
    case IT_CHECK_NOW: /* the worker checks; this frame and every later one only look (the help shows the answer) */
        if (settings_value(SK_UPDATE_CHECK) && update_check_now()) cmd_note("check now");
        break;
    case IT_GROUP:
        push(P_SET_GROUP);
        page()->cat = x->arg;
        break;
    case IT_RESET:
        push(P_SET_RESET);
        break;
    case IT_RESET_YES:
        settings_reset();
        go_back();
        break;
    case IT_SET: { /* A: a list goes to its next value (round), a stepper one step up (it stops at its maximum) */
        const SRow *r = &k_rows[x->arg];
        row_apply(r, row_next(r, 1, r->opt != NULL));
        break;
    }
#endif
    }
    return -1;
}

static int menu_input(u32 down, u32 rep, u32 held) {
    if ((down & (KEY_SELECT | KEY_START)) ||
        ((held & (KEY_ZL | KEY_ZR)) == (KEY_ZL | KEY_ZR) && (down & (KEY_ZL | KEY_ZR))))
        return WM_RESUME;
    Item it[MAX_ITEMS];
    int n = build_items(it);
    Page *p = page();
    if (n) {
        if (p->sel >= n) p->sel = n - 1;
        if (!it[p->sel].enabled) p->sel = first_enabled(it, n, p->sel, 1);
        if (rep & KEY_UP) p->sel = step_sel(it, n, p->sel, -1);
        if (rep & KEY_DOWN) p->sel = step_sel(it, n, p->sel, 1);
        /* the row, for the next open (keep_save): seen here, before a command changes the rows (a warp armed turns
         * the Warp page's rows into Cancel and Lives) */
        p->sid = it[p->sel].id;
        p->sarg = it[p->sel].arg;
        /* Left/Right change a Settings value and the Character row, from the D-pad only: in Azahar the arrow keys
         * are the circle pad the menu is moved with (KEY_LEFT/KEY_RIGHT include it). Elsewhere they do nothing: the
         * Lives row (the refill keeps a GAME OVER away) changes with A only. */
        if (p->kind == P_WARP && it[p->sel].id == IT_CHAR && (rep & (KEY_DLEFT | KEY_DRIGHT))) {
            char_step((rep & KEY_DLEFT) ? -1 : 1);
            return -1;
        }
#if SETTINGS_ON
        const Item *x = &it[p->sel];
        if (p->kind == P_SET_GROUP && x->id == IT_SET && x->enabled && (rep & (KEY_DLEFT | KEY_DRIGHT))) {
            const SRow *r = &k_rows[x->arg];
            row_apply(r, row_next(r, (rep & KEY_DLEFT) ? -1 : 1, 0));
            return -1;
        }
#endif
    }
    if (down & KEY_B) {
        if (!M.depth) return WM_RESUME;
        go_back();
        return -1;
    }
    if ((down & KEY_A) && n) return activate(&it[p->sel]);
    return -1;
}

/* ---- where the menu was: it opens there again ----------------------------------------------- */

/* At each close: the page stack and, per page, the selected row (its id and arg, not its place: the Warp page's rows
 * change while a warp waits). At the next open the stack is rebuilt from the first page down while each page's
 * selected row is still there, enabled, and opens the page that followed it: a warp armed or under way stops at the
 * Warp page (on Cancel), another character's lists stop at the Warp page, a category with no place left stops before
 * its list. Never the confirmation, the save page or the Reset page: the menu opens on the page that led to them. For
 * this run of the app only. */
static struct {
    Page st[6];
    int depth, ch, ok;
} g_keep;

static void keep_save(void) {
    memcpy(g_keep.st, M.st, sizeof g_keep.st);
    g_keep.depth = M.depth;
    g_keep.ch = M.ch;
    g_keep.ok = 1;
}

/* the page a row opens (activate), or -1 */
static int row_opens(const Item *x) {
    switch (x->id) {
    case IT_WARPS: return P_WARP;
    case IT_CAT: return P_LEVELS;
    case IT_LEVEL: return x->arg >= 0 && x->arg < M.nlv && M.lv[x->arg].nacts > 1 ? P_ACTS : -1;
#if SETTINGS_ON
    case IT_SETTINGS: return P_SETTINGS;
    case IT_GROUP: return P_SET_GROUP;
#endif
    default: return -1;
    }
}

static void keep_restore(void) {
    if (!g_keep.ok) return;
    Item it[MAX_ITEMS];
    int n = 0, r = -1;
    for (int i = 0; i <= g_keep.depth; i++) {
        const Page *k = &g_keep.st[i];
        if (i) {
            if (r < 0 || !it[r].enabled || row_opens(&it[r]) != k->kind) break;
            if (k->kind != P_WARP && k->kind != P_SETTINGS && k->kind != P_SET_GROUP && g_keep.ch != M.ch) break;
            M.st[i] = *k;
            M.depth = i;
        }
        M.st[i].sid = k->sid;
        M.st[i].sarg = k->sarg;
        n = build_items(it); /* in order: a level list's build gathers what its sections page reads (M.lv) */
        r = -1;
        for (int j = 0; j < n; j++)
            if (it[j].id == k->sid && it[j].arg == k->sarg) { r = j; break; }
        /* not there or disabled now (warps cannot start here): the first row (menu_input moves off a disabled one) */
        M.st[i].sel = r >= 0 && it[r].enabled ? r : 0;
        M.st[i].top = 0;              /* draw_items scrolls to the selection */
    }
}

/* ---- the paused loop ------------------------------------------------------------------------ */

int warpmenu_init(void) {
    g_ok = bottom_ui_ok();
    if (g_ok) sym_init();
    g_open_ok = g_ok;
    hwlog_printf("ui: warp menu %s (SELECT held %d ms, or ZL+ZR)\n", g_ok ? "ready" : "UNAVAILABLE (no bottom renderer)",
                 WARPMENU_HOLD_MS);
    return g_ok;
}

int warpmenu_wants_open(u32 held, u32 down, u64 now) {
    if (!g_open_ok) return 0;
    const u32 zz = KEY_ZL | KEY_ZR;
    const u32 others = KEY_A | KEY_B | KEY_X | KEY_Y | KEY_L | KEY_R | KEY_ZL | KEY_ZR | KEY_START | KEY_DUP | KEY_DDOWN |
                       KEY_DLEFT | KEY_DRIGHT | KEY_TOUCH;
    if (!(held & zz)) g_zlzr_ready = 1;
    if ((held & zz) == zz && (down & zz) && g_zlzr_ready && !(held & KEY_START)) {
        g_open_why = "ZL+ZR";
        return 1;
    }
    if ((down & KEY_SELECT) && !(held & others)) {
        g_sel_armed = 1;
        g_sel_t0 = now;
    }
    if (!(held & KEY_SELECT) || (held & others)) g_sel_armed = 0;
    if (g_sel_armed && hold_passed(now, g_sel_t0, WARPMENU_HOLD_MS)) {
        g_sel_armed = 0;
        g_open_why = "SELECT";
        return 1;
    }
    return 0;
}

u32 warpmenu_filter_keys(u32 held) {
    g_mask &= held; /* a released key leaves the mask */
    return held & ~g_mask;
}

void warpmenu_filter_stick(int *jx, int *jy) {
    if (!g_mask_stick) return;
    if (abs(*jx) < 20 && abs(*jy) < 20) {
        g_mask_stick = 0;
        return;
    }
    *jx = *jy = 0;
}

/* The keys held as the menu closes stay away from the game until released. */
static void close_masks(void) {
    hidScanInput();
    g_mask = hidKeysHeld() & ~KEY_TOUCH;
    circlePosition cp;
    hidCircleRead(&cp);
    g_mask_stick = abs(cp.dx) > 24 || abs(cp.dy) > 24;
    g_zlzr_ready = 0;
    g_sel_armed = 0;
}

int warpmenu_run(const WarpMenuCtx *ctx) {
    if (!g_ok) return WM_RESUME;
#if SETTINGS_ON
    if (ctx->update_page) {
        aica_sync(); /* the sound as for the Menu (below) */
        audio_pump(0, svcGetSystemTick());
        return update_late_page(ctx->frame);
    }
#endif
    u64 t0 = svcGetSystemTick();
    u32 ph = g_hw_phase;
    memset(&M, 0, sizeof M);
    M.frame = ctx->frame;
    const WarpStatus *st = data_status();
    if (g_char_pick == st->game_char) g_char_pick = -1; /* the pick's story has started: the game's own again */
    M.ch = g_char_pick >= 0 ? g_char_pick : st->game_char; /* the Character row's pick, else the game's own */
    keep_restore(); /* the page and row it was closed on, while they still make sense */
    g_hw_menu = 1;
    g_hw_phase = PH_MENU;
    /* the buttons that opened it only in a recording, as the close's mask: a session log holds no button presses */
    hwlog_printf("ui: frame %lu warp menu open%s%s%s char %d\n", (unsigned long)M.frame, g_cfg.record ? " (" : "",
                 g_cfg.record ? g_open_why : "", g_cfg.record ? ")" : "", M.ch);
    aica_sync();                        /* the sound worker goes idle */
    audio_pump(0, svcGetSystemTick());  /* the stream ends with a fade (audio_ctl.c); it refills after the close */
    hwlog_flush();
    hidSetRepeatParameters(18, 5);      /* scans (vblanks): 300 ms, then every 83 ms */
    bottom_ui_show(1);
    int ret = WM_RESUME;
    u64 flushed = svcGetSystemTick();
    for (;;) {
        g_hw_beat++; /* the watchdog's sign of life while no field runs */
        u64 t_apt = svcGetSystemTick();
        if (!aptMainLoop()) {
            ret = WM_APT_EXIT;
            cmd_note("apt-exit");
            break;
        }
        /* the save page's guard (the question's rule): a pass after HOME or sleep starts it again */
        if (svcGetSystemTick() - t_apt > SYSCLOCK_ARM11 / 4) M.warn_shown = M.warn_armed = 0;
        hidScanInput();
        u32 down = hidKeysDown(), rep = hidKeysDownRepeat(), held = hidKeysHeld();
        /* The save page's keys (A, B, Up, Down) count only once it has been on screen Q_SHOWN_MIN vblanks and they
         * were seen released; arming selects "No, go back". So the A that chose "Warp now", a held A or a quick
         * second A answer nothing. START, SELECT and ZL+ZR still close the menu. */
        if ((page()->kind == P_WARN || page()->kind == P_UPD_ASK) && !M.warn_armed) {
            if (M.warn_shown >= Q_SHOWN_MIN && !(held & (Q_KEYS | KEY_B))) {
                M.warn_armed = 1;
                page()->sel = 0;
            } else {
                down &= ~(u32)(Q_KEYS | KEY_B);
                rep &= ~(u32)(Q_KEYS | KEY_B);
            }
        }
        int r = menu_input(down, rep, held);
        if (r >= 0) {
            ret = r;
            break;
        }
        Item it[MAX_ITEMS];
        int n = build_items(it);
        draw_page(it, n);
        pvr_c3d_present(0); /* no new TA frame: the top keeps its picture, the bottom shows the menu */
        gspWaitForVBlank();
        if ((page()->kind == P_WARN || page()->kind == P_UPD_ASK) && M.warn_shown < Q_SHOWN_MIN) M.warn_shown++;
        if (svcGetSystemTick() - flushed >= SYSCLOCK_ARM11) {
            hwlog_flush();
            flushed = svcGetSystemTick();
        }
    }
    if (ret != WM_APT_EXIT) keep_save();
#if SETTINGS_ON
    settings_close(ret);
#endif
    bottom_ui_show(0);
    close_masks();
    data_menu_closed(M.frame);
    /* the buttons held at the close only in a recording: a session log never holds button presses (the first-start
     * question promises nothing else is logged) */
    char mk[24] = "";
    if (g_cfg.record) snprintf(mk, sizeof mk, " mask %04lX%s", (unsigned long)g_mask, g_mask_stick ? " stick" : "");
    hwlog_printf("ui: frame %lu warp menu closed after %.1f s cmd %s%s\n", (unsigned long)M.frame,
                 (double)(svcGetSystemTick() - t0) / SYSCLOCK_ARM11, M.cmds[0] ? M.cmds : "-", mk);
    hwlog_flush();
    g_hw_menu = 0;
    g_hw_phase = ph;
    return ret;
}

#if SETTINGS_ON
/* 1 when the question is answered (or the failure's line acknowledged). The question is asked only while the log is
 * off, so nothing here is logged. */
static int question_input(u32 down, u32 rep) {
    Item it[MAX_ITEMS];
    int n = build_items(it);
    Page *p = page();
    if (M.qfail) return (down & KEY_A) != 0;
    if (rep & KEY_UP) p->sel = step_sel(it, n, p->sel, -1);
    if (rep & KEY_DOWN) p->sel = step_sel(it, n, p->sel, 1);
    if (!(down & KEY_A) || !n) return 0; /* B, START, SELECT and the shoulder buttons do nothing here */
    g_hw_beat++;
    int r = settings_store_answer(it[p->sel].arg, M.frame); /* log= in settings.txt, saved now */
    g_hw_beat++;
    if (!r) return 1;
    M.qfail = 1;
    return 0;
}

/* Vblanks after that of a key still held before the page gives up (10 s): a worn circle pad or a stuck button must
 * not keep the game away for ever. */
#define Q_GIVE_UP 600
#endif

int warpmenu_question(u32 frame) {
#if SETTINGS_ON
    static int asked; /* once a session */
    if (asked || !g_ok || !bottom_ui_system_font() || !settings_question_due()) return -1;
    asked = 1;
    u32 ph = g_hw_phase;
    memset(&M, 0, sizeof M);
    M.frame = frame;
    M.st[0].kind = P_QUESTION;
    g_hw_menu = 1; /* the watchdog's menu rule, as in the paused menu */
    g_hw_phase = PH_MENU;
    hidSetRepeatParameters(18, 5);
    bottom_ui_show(1);
    /* The session's first scan sees every held key as newly pressed: it is swallowed here. */
    hidScanInput();
    int ret = WM_RESUME, shown = 0, armed = 0, waited = 0, gave_up = 0;
    for (;;) {
        g_hw_beat++;
        u64 t_apt = svcGetSystemTick();
        if (!aptMainLoop()) { /* the app closes: the main loop's own exit path runs (the threads are up) */
            ret = WM_APT_EXIT;
            break;
        }
        /* aptMainLoop returns at once unless the app was suspended (HOME, sleep): the first scan after it can count a
         * key held through the pause as a new press, so the page is shown and its keys let go first again */
        if (svcGetSystemTick() - t_apt > SYSCLOCK_ARM11 / 4) armed = shown = waited = 0;
        hidScanInput();
        /* The rule: the page is drawn first; its keys count only once it has been on screen Q_SHOWN_MIN vblanks AND
         * every key it reads was seen released; arming selects "No, thanks". The failure's line starts it again. A key
         * that never reads released ends the page after Q_GIVE_UP: nothing stored, the log stays off, asked again at
         * the next start. */
        if (!armed) {
            if (shown >= Q_SHOWN_MIN && !(hidKeysHeld() & Q_KEYS)) {
                armed = 1;
                page()->sel = 0;
            } else if (shown >= Q_SHOWN_MIN && ++waited >= Q_GIVE_UP) {
                gave_up = 1;
                break;
            }
        } else {
            int fail0 = M.qfail;
            if (question_input(hidKeysDown(), hidKeysDownRepeat())) break;
            if (M.qfail != fail0) armed = shown = waited = 0;
        }
        Item it[MAX_ITEMS];
        int n = build_items(it);
        draw_page(it, n);
        pvr_c3d_present(0);
        gspWaitForVBlank();
        if (shown < Q_SHOWN_MIN) shown++;
    }
    bottom_ui_show(0);
    close_masks(); /* the answering A stays away from the game until released */
    if (gave_up) g_mask_stick = 0; /* a pad that never centres would otherwise stay dead; stuck keys stay masked */
    g_hw_menu = 0;
    g_hw_phase = ph;
    return ret;
#else
    (void)frame;
    return -1;
#endif
}

int warpmenu_s3d_notice(u32 frame) {
#if SETTINGS_ON
    static int shown_once; /* once a session */
    if (shown_once || !g_ok || !bottom_ui_system_font() || !pvr_c3d_stereo_notice_due()) return -1;
    shown_once = 1;
    u32 ph = g_hw_phase;
    memset(&M, 0, sizeof M);
    M.frame = frame;
    M.st[0].kind = P_S3D_NOTICE;
    g_hw_menu = 1; /* the watchdog's menu rule, as in the paused menu */
    g_hw_phase = PH_MENU;
    hidSetRepeatParameters(18, 5);
    bottom_ui_show(1);
    hidScanInput(); /* the first scan sees every held key as newly pressed: swallowed */
    int ret = WM_RESUME, shown = 0, armed = 0, waited = 0;
    for (;;) {
        g_hw_beat++;
        u64 t_apt = svcGetSystemTick();
        if (!aptMainLoop()) {
            ret = WM_APT_EXIT;
            break;
        }
        if (svcGetSystemTick() - t_apt > SYSCLOCK_ARM11 / 4) armed = shown = waited = 0; /* as warpmenu_question */
        hidScanInput();
        /* the question's rule: A counts once the page has been on screen Q_SHOWN_MIN vblanks and A was seen released;
         * a key that never reads released ends the page after Q_GIVE_UP (the notice is then shown again next time) */
        if (!armed) {
            if (shown >= Q_SHOWN_MIN && !(hidKeysHeld() & Q_KEYS)) armed = 1;
            else if (shown >= Q_SHOWN_MIN && ++waited >= Q_GIVE_UP) break;
        } else if (hidKeysDown() & KEY_A) {
            pvr_c3d_stereo_notice_seen(); /* the file's notice flag goes to 0: not shown again */
            break;
        }
        Item it[MAX_ITEMS];
        int n = build_items(it);
        draw_page(it, n);
        pvr_c3d_present(0);
        gspWaitForVBlank();
        if (shown < Q_SHOWN_MIN) shown++;
    }
    bottom_ui_show(0);
    close_masks(); /* the A stays away from the game until released */
    g_hw_menu = 0;
    g_hw_phase = ph;
    return ret;
#else
    (void)frame;
    return -1;
#endif
}

const char *warpmenu_bullet(void) {
    return bottom_ui_system_font() && bottom_ui_has_glyph(0x2022) ? "•" /* U+2022 in UTF-8 */ : "-";
}

#if SETTINGS_ON
typedef struct {
    const char *p2, *p3;
} PageFit;
static int page_fits(const char *p1, void *ctx) {
    const PageFit *f = ctx;
    float sc, end;
    return paras_size(p1, f->p2 ? f->p2 : "", f->p3 ? f->p3 : "", 1, 2, &sc, &end);
}
#endif

int warpmenu_update_page(u32 frame, const char *title, const char *p1, const char *p2, const char *p3,
                         const char *ok_text, const char *ok2_text, const WarpMenuNotes *notes, int *ok) {
    *ok = 0;
#if SETTINGS_ON
    if (!g_ok || !bottom_ui_system_font()) return -1;
    u32 ph = g_hw_phase;
    memset(&M, 0, sizeof M);
    M.frame = frame;
    M.st[0].kind = P_UPDATE;
    /* the points that do not fit above two rows even at the smallest size are left out, the last first (the tool
     * bounds them, the console's own font decides): the page never runs into its rows. A third row, What's new, costs
     * none (draw_paras) */
    static char p1_fit[UPD_TEXT_MAX];
    snprintf(p1_fit, sizeof p1_fit, "%s", p1 ? p1 : "");
    PageFit pf = {p2, p3};
    int cut = upd_points_trim(p1_fit, page_fits, &pf);
    if (cut) hwlog_printf("update: page: %d point%s left out (no room on the page)\n", cut, cut > 1 ? "s" : "");
    g_upd_txt[0] = title;
    g_upd_txt[1] = p1_fit;
    g_upd_txt[2] = p2;
    g_upd_txt[3] = p3;
    g_upd_txt[4] = ok_text;
    g_upd_txt[5] = ok2_text;
    g_upd_notes = notes && notes->n > 0 ? notes : NULL;
    g_hw_menu = 1; /* the watchdog's menu rule, as in the paused menu */
    g_hw_phase = PH_MENU;
    hidSetRepeatParameters(18, 5);
    bottom_ui_show(1);
    hidScanInput(); /* the first scan sees every held key as newly pressed: swallowed */
    int ret = WM_RESUME, shown = 0, armed = 0, waited = 0;
    for (;;) {
        g_hw_beat++;
        u64 t_apt = svcGetSystemTick();
        if (!aptMainLoop()) {
            ret = WM_APT_EXIT;
            break;
        }
        if (svcGetSystemTick() - t_apt > SYSCLOCK_ARM11 / 4) armed = shown = waited = 0; /* as warpmenu_question */
        hidScanInput();
        /* the question's rule: A counts once the page has been on screen Q_SHOWN_MIN vblanks and A was seen released;
         * a key that never reads released ends the page after Q_GIVE_UP (not marked as seen: shown again next time) */
        if (!armed) {
            if (shown >= Q_SHOWN_MIN && !(hidKeysHeld() & Q_KEYS)) armed = 1;
            else if (shown >= Q_SHOWN_MIN && ++waited >= Q_GIVE_UP) break;
        } else {
            Item it[MAX_ITEMS];
            int n = build_items(it);
            u32 rep = hidKeysDownRepeat();
            Page *p = page();
            if (p->kind == P_NOTES) { /* What's new: Up and Down scroll by a line, B goes back to the prompt */
                float above, all;
                if ((rep & KEY_UP) && p->top) p->top--;
                if ((rep & KEY_DOWN) && notes_lines(p->top, 0, &above, &all)) p->top++;
                if (hidKeysDown() & KEY_B) M.depth--;
            } else {
                if (rep & KEY_UP) p->sel = step_sel(it, n, p->sel, -1);
                if (rep & KEY_DOWN) p->sel = step_sel(it, n, p->sel, 1);
                if (hidKeysDown() & KEY_A) {
                    if (it[p->sel].id != IT_NOTES) {
                        *ok = 1 + it[p->sel].arg; /* 1: the first row (Not now, or OK); 2: Update now */
                        break;
                    }
                    hwlog_printf("update: page: What's new opened (%d notes)\n", notes->n);
                    push(P_NOTES);
                }
            }
        }
        if (!armed) M.st[0].sel = 0; /* the first row (Not now) until the keys count */
        Item it[MAX_ITEMS];
        int n = build_items(it);
        draw_page(it, n);
        pvr_c3d_present(0);
        gspWaitForVBlank();
        if (shown < Q_SHOWN_MIN) shown++;
    }
    bottom_ui_show(0);
    close_masks(); /* the A stays away from the game until released */
    if (waited >= Q_GIVE_UP) g_mask_stick = 0; /* a pad that never centres would otherwise stay dead (as the question) */
    g_hw_menu = 0;
    g_hw_phase = ph;
    for (int i = 0; i < 6; i++) g_upd_txt[i] = NULL; /* the caller's buffers end with its call */
    g_upd_notes = NULL;
    return ret;
#else
    (void)frame;
    (void)title;
    (void)p1;
    (void)p2;
    (void)p3;
    (void)ok_text;
    (void)ok2_text;
    (void)notes;
    return -1;
#endif
}

#if SETTINGS_ON
/* Update now's page (update.c's step 2): the state's title and text, the bar, and when the step has ended one row.
 * Drawn from update_install_view every vblank; B stops a download or a check, A on the row leaves (closes the game
 * after an install). The row's A counts by the question's rule (on screen Q_SHOWN_MIN vblanks, A seen released). */
static void draw_install(const UpdInstView *v, const UpdTextArgs *a, int sel) {
    g_light = 0;
    bottom_ui_begin();
    draw_chrome(v->title, NULL, 0);
    float y = text_wrap(14.0f, LIST_Y0 + 1.0f + bottom_ui_cap_height(SC_NOTE) + 3.0f, SW - 28.0f, v->body, SC_NOTE, C_TEXT);
    if (v->bar) { /* the bar: its frame, then the part done */
        float y0 = y + 6.0f, y1 = y0 + 12.0f, x0 = 14.0f, x1 = SW - 14.0f;
        double f = a->total ? (double)a->done / (double)a->total : 0.0;
        if (f > 1.0) f = 1.0;
        bottom_ui_rect(x0, y0, x1, y1, 0xFFFFFF26u, 0xFFFFFF26u);
        bottom_ui_rect(x0 + 1.0f, y0 + 1.0f, x0 + 1.0f + (float)((x1 - x0 - 2.0f) * f), y1 - 1.0f, C_SEL_T, C_SEL_B);
    }
    if (v->row) {
        float ry = LIST_Y1 - ROW_H, b = baseline_in(ry, ROW_H, SC_ROW);
        if (sel) {
            bottom_ui_rect(6.0f, ry + 1.0f, SW - 6.0f, ry + ROW_H - 1.0f, C_SEL_T, C_SEL_B);
            bottom_ui_rect(6.0f, ry + 1.0f, 9.0f, ry + ROW_H - 1.0f, C_ACCENT, C_ACCENT);
        }
        bottom_ui_text(ROW_X, b, v->row, SC_ROW, sel ? C_WHITE : C_TEXT, 0);
        draw_hints(v->closes ? "Close" : "Go on", NULL, NULL);
    } else if (v->b_stops)
        draw_hints(NULL, "Stop", NULL);
    bottom_ui_end();
}

int warpmenu_install_page(u32 frame, int in_menu) {
    if (!g_ok || !bottom_ui_system_font()) return WM_RESUME;
    u32 ph = g_hw_phase;
    if (!in_menu) { /* from the start's page: the Menu's rules for the watchdog and the bottom screen */
        g_hw_menu = 1;
        g_hw_phase = PH_MENU;
        bottom_ui_show(1);
    }
    hwlog_printf("ui: frame %lu update now\n", (unsigned long)frame);
    update_install_begin();
    hidScanInput();
    int ret = WM_RESUME, shown = 0, armed = 0;
    UpdInstView v;
    for (;;) {
        g_hw_beat++;
        if (!aptMainLoop()) {
            update_install_exit();
            ret = WM_APT_EXIT;
            break;
        }
        hidScanInput();
        int st = update_install_view(&v);
        (void)st;
        if (!v.row) armed = shown = 0;
        else if (!armed && shown >= Q_SHOWN_MIN && !(hidKeysHeld() & KEY_A)) armed = 1;
        if (v.row && armed && (hidKeysDown() & KEY_A)) {
            ret = v.closes ? WM_APT_EXIT : WM_RESUME;
            if (v.closes) hwlog_printf("update: install done: the game closes\n");
            break;
        }
        if (v.b_stops && (hidKeysDown() & KEY_B)) update_install_stop();
        UpdTextArgs a;
        memset(&a, 0, sizeof a);
        update_install_progress(&a.done, &a.total);
        draw_install(&v, &a, armed);
        pvr_c3d_present(0);
        gspWaitForVBlank();
        if (v.row && shown < Q_SHOWN_MIN) shown++;
    }
    hwlog_flush();
    if (!in_menu) {
        bottom_ui_show(0);
        close_masks();
        g_hw_menu = 0;
        g_hw_phase = ph;
    }
    return ret;
}
#endif /* SETTINGS_ON */

/* The scene skip's hint (core/game/sceneskip.h): "START: skip" for 4 s from the moment a press would be taken (a new
 * scene or movie that can be skipped in this session), and for 3 s after any other button; never with the
 * Menu open (no badge is drawn then), a save note or a red line (they come first), while the warp machine drives
 * the game or holds the player's buttons (a warp as another character through its story's opening: warp_busy() is
 * 0 there but drive_input is 1, and START does nothing), in attract mode, or for a scene or movie
 * that cannot be skipped here (own save: not a proven scene, or a movie not open). In a warp's destination the
 * machine no longer drives, so the scene that plays on arriving has the hint from its first field (warp_busy).
 * Wall time (the 50 Hz option counts no fields here). */
static int skip_hint(void) {
    static u32 ctx = 0xFFFFFFFFu;
    static u64 until;
    int k = sceneskip_possible(vmu_sd_closed());
    u64 now = osGetTime();
    if (!k || warp_busy() || data_status()->drive_input) { /* while the warp machine drives, a press would only wait
                                                           * (and may time out); while it holds the buttons, none
                                                           * reaches the game */
        ctx = 0xFFFFFFFFu;
        return 0;
    }
    if (sceneskip_context() != ctx) { ctx = sceneskip_context(); until = now + 4000; }
    else if (hidKeysDown() & ~(u32)(KEY_START | KEY_TOUCH)) until = now + 3000;
    return now < until;
}

/* The scene skip's note (sceneskip_note): START in a scene or movie that is not open on the player's own save, once
 * per scene, shown 4 s (wall time) on the status line, in the hint's place. The texts: */
static const char k_note_scene[] = "This scene can't be skipped on your own save";
static const char k_note_movie[] = "This movie can't be skipped on your own save";
static const char *skip_note(void) {
    static u32 seen;
    static u64 until;
    static int kind;
    int k;
    u32 n = sceneskip_note(&k);
    u64 now = osGetTime();
    if (n != seen) {
        seen = n;
        kind = k;
        until = now + 4000;
    }
    if (now >= until) return NULL;
    return kind == SKIP_MOVIE ? k_note_movie : k_note_scene;
}

void warpmenu_badge(u32 frame) {
    if (!g_ok) return;
#if SETTINGS_ON
    if (g_bnote && frame - g_bnote_fr < g_bnote_len) { /* a save made at a close */
        bottom_ui_badge(g_bnote, g_bnote_col, 0);
        return;
    }
    g_bnote = NULL;
#endif
    u32 col;
    const char *s = data_badge(frame, &col);
    int h = skip_hint(); /* every field: its 4 s count from the scene's start */
    const char *note = skip_note();
    /* the scene skip's hint replaces only a quiet line: none, an armed warp's (WARP WAIT and the waiting lines,
     * amber: a press skips then; the drive's other amber lines, "Starting X's story" and "on the way to the story",
     * come only while it drives or holds the buttons, and skip_hint says no then) or WARP OK; never a red line (a
     * failure, a stopped drive, a log error) nor RESUMED */
    if (h && (!s[0] || col == 0xFFC34DFFu || !strcmp(s, "WARP OK"))) {
        s = "START: skip";
        col = C_VALUE;
    } else if (note && (!s[0] || col == 0xFFC34DFFu || !strcmp(s, "WARP OK"))) { /* in the same place, the same rule */
        s = note;
        col = 0xFFC34DFFu;
    }
#if SETTINGS_ON
    /* the update check's note ("Version 0.5.2 is out: see the Menu"), once a session, 6 s: only on a quiet line (never
     * over a red line, any warp's line, a save note, or the scene skip's hint and note); it waits for such a moment,
     * and its 6 s start then */
    else if (!s[0]) {
        const char *un = update_note_due();
        if (un) {
            update_note_shown();
            s = un;
            col = C_ACCENT;
        }
    }
#endif
    /* the bottom screen goes dark with the top one, this line too; but a warp's loading notice and the red lines (a game
     * that is stuck, a warp that failed, the log) are there for a player who looks at a dark screen */
    bottom_ui_badge(s, col, col == 0xFF7A70FFu || !strcmp(s, "Loading..."));
}

/* ---- the stop page (main.c: the game's CPU lost in empty memory, core sh4.h cpu_lost_field) ------------------------
 * No field runs again: the sound fades out, the page stays until START (closes the app) or the app closes from HOME.
 * The save file is not touched here: main.c's exit writes only a finished save, as at every exit. */
int warpmenu_stopped(void) {
    int ret = WM_RESUME, shown = 0;
    g_hw_menu = 1; /* the watchdog's menu rule */
    g_hw_phase = PH_MENU;
    aica_sync();
    audio_pump(0, svcGetSystemTick()); /* the stream ends with a fade (audio_ctl.c) */
    if (g_ok) bottom_ui_show(1);
    else hwlog_printf("ui: the stop page cannot be drawn (no bottom renderer); START closes the app\n");
    hidScanInput();
    for (;;) {
        g_hw_beat++;
        if (!aptMainLoop()) {
            ret = WM_APT_EXIT;
            break;
        }
        hidScanInput();
        /* START counts once the page has been seen and START was released (a START held as it stopped does not end
         * it unseen) */
        if (shown >= Q_SHOWN_MIN && (hidKeysDown() & KEY_START)) break;
        if (shown < Q_SHOWN_MIN && (hidKeysHeld() & KEY_START)) shown = 0;
        if (g_ok) {
            bottom_ui_begin();
            draw_chrome("The game has stopped", NULL, 0);
            float y = LIST_Y0 + bottom_ui_cap_height(SC_NOTE) + 8.0f;
            y = text_wrap(14.0f, y, SW - 28.0f,
                          "Something went wrong and the game cannot go on. It was stopped so that it does not keep "
                          "running very slowly with nothing happening.", SC_NOTE, C_TEXT) + 6.0f;
            y = text_wrap(14.0f, y, SW - 28.0f,
                          vmu_sd_frozen() ? "Your save file was not written after your first warp, so it is as it "
                                            "was before that warp."
                                          : "Your save file is as it was at your last save.", SC_NOTE, C_TEXT);
            y += 6.0f;
            text_wrap(14.0f, y, SW - 28.0f, "Press START to close the app, or HOME to leave it.", SC_NOTE, C_TEXT);
            float b = baseline_in(FOOT_Y + 1.0f, 240.0f - FOOT_Y - 1.0f, SC_NOTE);
            float x = 12.0f + bottom_ui_text(12.0f, b, "START", SC_ROW, C_WHITE, 0) + 4.0f;
            bottom_ui_text(x, b, "Close the app", SC_NOTE, C_HINT, 0);
            bottom_ui_end();
            pvr_c3d_present(0);
        }
        gspWaitForVBlank();
        if (shown < Q_SHOWN_MIN) shown++;
    }
    if (g_ok) bottom_ui_show(0);
    g_hw_menu = 0;
    return ret;
}

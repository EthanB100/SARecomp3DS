/* Scene classifier (scene.h): the rules of the host runner's scene map,
 * moved to core so the warp machine uses the same. */
#include "core/game/scene.h"
#include "core/game/sa_vars.h"

#include <stdio.h>

static const char *const k_cat[] = {"movie", "cutscene", "gameplay", "menu", "loading", "saving"};

/* The one table of level names (SADX ids): scene lines, the Menu
 * (warp_targets.c) and the boss gauge (pvr_hud.c) read it. */
const char *scene_level_name(u32 lv) {
    static const char *const n[] = {
        "Hedgehog Hammer", "Emerald Coast", "Windy Valley", "Twinkle Park", "Speed Highway", "Red Mountain",
        "Sky Deck", "Lost World", "Ice Cap", "Casinopolis", "Final Egg", NULL, "Hot Shelter", NULL, NULL,
        "Chaos 0", "Chaos 2", "Chaos 4", "Chaos 6", "Perfect Chaos", "Egg Hornet", "Egg Walker", "Egg Viper",
        "ZERO", "E-101 Beta", "E-101 mkII", "Station Square", NULL, NULL, "Egg Carrier (outside)", NULL, NULL,
        "Egg Carrier (inside)", "Mystic Ruins", "The Past", "Twinkle Circuit", "Sky Chase act 1",
        "Sky Chase act 2", "Sand Hill", "Station Square Chao Garden", "Egg Carrier Chao Garden",
        "Mystic Ruins Chao Garden", "Chao Race"};
    return lv < sizeof n / sizeof n[0] && n[lv] ? n[lv] : NULL;
}

const char *scene_cat_name(int cat) { return cat >= 0 && cat < SC_NCAT ? k_cat[cat] : "?"; }

void scene_ctx_init(SceneCtx *s) {
    s->results = 0;
    s->prev_p1 = 1;
}

void scene_read(SceneCtx *s, SceneInfo *o) {
    o->mode = sa_rd32(SA_V_GAMEMODE);
    o->ls = sa_rd16(SA_V_LSTATE);
    o->lv = sa_rd16(SA_V_LEVEL);
    o->act = sa_rd16(SA_V_ACT);
    o->ev = (s32)sa_rd32(SA_V_EVENT);
    o->ctrl = sa_rd8(SA_V_CTRL);
    o->p1 = sa_rd8(SA_V_CTRL_P1);
    o->demo = sa_rd32(SA_V_DEMO);
    o->pool = sa_rd8(SA_V_MENU_POOL);
    o->vcb = sa_rd32(SA_V_VSYNC_CB);
    o->vms = sa_rd32(SA_V_VMS_SAVE);
    u32 mode = o->mode, ls = o->ls;
    o->known = mode == 1 || mode == 4 || mode == 5 || mode == 8 || mode == 9 || mode == 0xA || mode == 0xB ||
               mode == 0x10;
    o->in_menus = mode == 0xA || mode == 0xB || (!o->known && ls == 0x15);
    /* the results latch: set when player 1's controller goes off with control on in a running
     * level (the goal / the boss's defeat), cleared by an event or the level's end, and when player 1's controller
     * is on again in a running level: a results screen keeps it off until the level ends, while the game's own short
     * stretches without it give it back (Twinkle Park act 0, about 100 fields: a warp then waited
     * "results" through 2,300 fields of play until a pause) */
    if (o->in_menus || o->ev != -1 || (ls != 0xF && ls != 5)) s->results = 0;
    else if (ls == 0xF && o->ctrl && !o->p1 && s->prev_p1) s->results = 1;
    else if (ls == 0xF && o->ctrl && o->p1) s->results = 0;
    s->prev_p1 = o->p1;
    o->results = s->results;
    o->movie = o->vcb >= SA_MOVIE_LO && o->vcb < SA_MOVIE_HI;
    int cat;
    if (o->movie) cat = SC_MOVIE;
    else if (o->vms) cat = SC_SAVING;
    else if (mode == 1 || mode == 8 || mode == 0x10) cat = SC_LOADING;
    else if (o->in_menus) cat = o->pool ? SC_MENU : SC_LOADING;
    else if (o->ev != -1) cat = SC_CUTSCENE;
    else if (o->results) cat = SC_MENU;
    else if (ls == 0xF) cat = o->ctrl && o->p1 ? SC_GAMEPLAY : SC_CUTSCENE;
    else if (ls == 0x10 || ls == 0x12 || ls == 0x13) cat = SC_MENU;
    else if (ls == 6 || ls == 8) cat = SC_GAMEPLAY;
    else cat = SC_LOADING;
    o->cat = cat;
}

int scene_name(const SceneInfo *o, char *name, int n) {
    if (n <= 0) return 0;
    u32 mode = o->mode, ls = o->ls;
    char lt[48];
    {
        const char *s = scene_level_name(o->lv);
        if (s) snprintf(lt, sizeof lt, "%s act %u", s, (unsigned)o->act);
        else snprintf(lt, sizeof lt, "level %u act %u", (unsigned)o->lv, (unsigned)o->act);
    }
    switch (o->cat) {
    case SC_MOVIE: snprintf(name, (size_t)n, mode == 8 ? "boot movies" : "movie"); break;
    case SC_SAVING:
        if (o->in_menus || mode == 1 || mode == 8 || mode == 0x10) snprintf(name, (size_t)n, "NOW SAVING (menus)");
        else snprintf(name, (size_t)n, "NOW SAVING (%s)", lt);
        break;
    default:
        if (mode == 1 || mode == 8 || mode == 0x10)
            snprintf(name, (size_t)n, mode == 1 ? "SEGA logo" : mode == 8 ? "boot movies (loading)" : "story start");
        else if (o->in_menus) snprintf(name, (size_t)n, o->pool ? "title and menus" : "title screen (loading)");
        else if (o->ev != -1) snprintf(name, (size_t)n, "%s: event EV%04X", lt, (unsigned)((u32)o->ev & 0xFFFF));
        else if (o->results) snprintf(name, (size_t)n, "%s: results", lt);
        else if (ls == 0xF) {
            if (o->ctrl && o->p1) snprintf(name, (size_t)n, "%s", lt);
            else snprintf(name, (size_t)n, "%s: scripted (no event)", lt);
        } else if (ls == 0x10 || ls == 0x12 || ls == 0x13)
            snprintf(name, (size_t)n, "%s: %s", lt, ls == 0x10 ? "pause" : "GAME OVER");
        else if (ls == 6 || ls == 8) snprintf(name, (size_t)n, "%s: death%s", lt, ls == 8 ? " (game over)" : "");
        else {
            const char *what = ls == 4 ? "level start" : ls == 5 ? "level end" : ls == 2 || ls == 3 || ls == 7 ? "restart"
                             : ls == 9 ? "level exit" : "level load";
            snprintf(name, (size_t)n, "%s: %s", lt, what);
        }
        break;
    }
    if (o->demo && !o->in_menus && mode != 1) {
        size_t l = strlen(name);
        snprintf(name + l, (size_t)n - l, " (demo)");
    }
    if (!o->known) {
        size_t l = strlen(name);
        snprintf(name + l, (size_t)n - l, " [mode %X]", (unsigned)mode);
    }
    return (int)strlen(name);
}

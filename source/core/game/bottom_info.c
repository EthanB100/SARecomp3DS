/* Bottom-screen scene picture and stage progress bar, see bottom_info.h.
 *
 * Game variables (Sonic Adventure PAL v1.003; found by RAM comparisons over
 * the play3 replay, see also host/scenelog.c and docs/design/rendering.md):
 *   0x8C7608B0 u32  game mode: 4 action stage or boss, 5 adventure field,
 *                   9 trial; 1/8/0xA/0xB/0x10 logos, boot movies, title and
 *                   menus, story start
 *   0x8C7492F4 u16  level state: 0xF running, 0x10 paused, 4 level start,
 *                   6/8 death, 2/3 restart after a death (the player record
 *                   is rebuilt at 0,0,0), 7 restart from the pause menu,
 *                   5 level end, 9 exit, 0x12/0x13 GAME OVER, 0x15/0x16 load
 *   0x8C7492FA s16  level (SADX's LevelIDs), 0x8C7492FC s16 act (0-based)
 *   0x8C19C030 s32  event (story cutscene) playing, -1 none
 *   0x8C19E2E8 u8   control enabled, 0x8C19E2E9 u8 player 1's controller
 *                   enabled: control on and player 1 off in a running level
 *                   = the results after the goal
 *   0x8C8A2EFC u32  Kamui vsync callback: inside MOVIE.BIN (0x8CEB0000-
 *                   0x8CEDFFFF) while a movie plays
 *   0x8C78C548 u32  playertwp[0], the player's work record: +9 u8 character
 *                   (0 Sonic, 2 Tails, 3 Knuckles, 5 Amy, 6 E-102, 7 Big),
 *                   +0x20 f32 x, y, z
 *   0x8C78C4D0      restart record: +0 u16 level << 8 | act, +2 u8 the save time's minutes, +8 u32 1 = valid,
 *                   +0xC f32 x, y, z: the level's start until a save point is
 *                   touched, then (about 6 units from) that save point
 *   0x8C79A30C u32  the stage's object list {u32 count, u32 entries}; entries
 *                   are 0x14 bytes: +0xC main function, +0x10 name
 *   0x8C79A318 u32  the act's SET list (first entry), 0x8C79A31C u32 its
 *                   entry count; SET entries are 0x20 bytes: u16 type (low 12
 *                   bits: object-list index), s16 rotation x 3, f32 x, y, z
 *   start positions: one table per character of 0x14-byte records {s16 level,
 *                   s16 act, f32 x, y, z, s32 y rotation}, level 43 ends it
 *   0x8C1BE9F8      Tails' race paths {Tails', the rival's} per race (0 Windy
 *                   Valley act 3, 1 Speed Highway act 1, 2 Sky Deck act 1, 3 Ice
 *                   Cap act 3, 4 Casinopolis act 2), 0x8C1BEA20 pointers to
 *                   their point counts; points are {u32, f32 x, y, z}
 * Pointers use the 0x0C.. alias of main RAM; every read is range-checked.
 *
 * Progress: the player's place along a route through the act, as distance.
 * The route goes from the act's start position (the character's start table;
 * else the restart record, which holds the start at level start) through its
 * save points ("O Save Point", main 0x8C064E80; the name is spelled
 * differently in Twinkle Park, so the function decides) to the goal: the
 * capsule (main 0x8C062580) or the stage object that releases it ("O BZ" in
 * Emerald Coast, "O KAOSE" in Windy Valley, Ice Cap and Casinopolis,
 * "C RELEASE" in Final Egg), Amy's balloon (main 0x8C059D60) for Amy,
 * Froggy, a freed robot or the last target for Gamma (gamma_goal), the
 * kart ride's "O CART STOPPER" (Twinkle Park act 1).
 * Where the act goes on into another one for this character the way there is
 * the goal, before any of these: the act's "C SCENECHANGER" to another act of
 * the stage, or a hand-made exit where only stage code knows it (k_exit).
 * Amy comes back to Twinkle Park act 2 from the hall of mirrors: then the
 * route begins where she comes in and ends at her balloon. A warp may begin at
 * the end of an act, on the way into the next (Sonic's Ice Cap 3): that act's
 * save points lie behind him, and the bar shows none. A goal object
 * more than 2,000 units from every course object and
 * save point is not on the course (Speed Highway act 1's capsule lies 19,000
 * units below the stage). The SET list's order is not the course's: the save
 * points are put in the order of the shortest path start -> all of them ->
 * goal (exact for up to 10, greedy + 2-opt beyond). Between two of these
 * points the route passes through the act's course objects (rings, ring
 * lines, dash panels, springs, item boxes, jump panels, hint orbs, rockets
 * and enemies: SET entries matched by their main function, or "E " names;
 * and by name the stage-code objects that mark the kart ride's track, see
 * course_name):
 * the cheapest path over them where a hop of h units costs h, or
 * h * (h / 200)^4 beyond 200, so it follows the chains of objects along the
 * course instead of cutting across, using only objects inside an ellipse
 * around the two points (no detours through other parts of the stage).
 * Without a known goal the route goes on from the last save point to the
 * course object farthest along the remaining objects (hops up to 1,000
 * units; objects within 150 of the route so far are behind the player); that
 * end is a guess, so it shows as 95% until the results. An act that begins
 * on a ride (Twinkle Park act 2's roller coaster: a path of the game's path
 * lists that starts at the act's start, see ride_path) follows the ride's
 * path first, then the course from the ride's end. SET entries at exactly
 * 0,0,0 are skipped (Ice Cap act 1, Lost World act 3: one became the guessed
 * end). Sonic's Casinopolis shows no course but his rings toward the vault:
 * (banked + in hand) / 400, see stage_progress_update. Tails' races and
 * Sonic's snowboard run (Ice Cap act 3, down the slope of Tails' race) use the
 * race's own path (99-256 points), the one the game's race indicator
 * measures (its race manager task, main 0x8C07F6D2: +0x0C Tails' index,
 * +0x08 the last index): the attract demo's Ice Cap race reads within 0.002
 * of index / last at eight frames.
 * Tracking: the nearest point of the route among the route distances from
 * 400 behind to 600 ahead of the last one (a winding course passes close to
 * its later parts); farther than 300 units from that part, the nearest point
 * up to two save points ahead. Never below the save point the game would
 * restart at (the restart record), and the shown value only rises, except
 * after a death or a restart: then it goes back to where the game puts the
 * player. It holds still through the death and the restart. Acts change
 * their number about ten frames before the new SET list is in place: the old
 * act shows as complete until the new act's route is built, or 20 frames
 * after a new list that gives no route (then no bar). Hidden outside action
 * stages (game modes 4 and 9, levels 1-10 and 12), for Knuckles and Big
 * (their goals are not on a course), during events, loads, GAME OVER and
 * level exits.
 * Measured on play3b and the attract demos (SA_PROGRESS_LOG; one-second
 * windows of running play in which the bar does not move, with the straight
 * save point lines before this route in brackets): Emerald Coast act 1 9 of
 * 72 (23), longest 5.3 s (12.1 s); act 2 9 of 83 (7), longest 3.6 s (3.9 s);
 * Sonic's Speed Highway act 1 6 of 36 (25), longest 3.6 s (25.8 s). Limits:
 * side loops without course objects (Emerald Coast act 1's beach square)
 * stand still; branching courses are followed along one branch; the guessed
 * end can be wrong. */
#include "core/game/bottom_info.h"
#include "core/hw/hle.h"
#include "core/hw/prs.h"
#include "core/game/place_names.h"
#include "core/game/sa_vars.h"
#include "core/game/scene.h"
#include "core/game/warp_targets.h"

#include <math.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

static int ram_ok(u32 a, u32 n) {
    return ((a & 0x1FFFFFFFu) >> 24) == 0x0Cu && n <= RAM_SIZE - (a & (RAM_SIZE - 1));
}
static u32 rd32(u32 a) { u32 v; memcpy(&v, g_ram + (a & (RAM_SIZE - 1) & ~3u), 4); return v; }
static u32 rd16(u32 a) { u16 v; memcpy(&v, g_ram + (a & (RAM_SIZE - 1) & ~1u), 2); return v; }
static u32 rd8(u32 a) { return g_ram[a & (RAM_SIZE - 1)]; }
static f32 rdf(u32 a) { f32 v; memcpy(&v, g_ram + (a & (RAM_SIZE - 1) & ~3u), 4); return v; }

/* ---- background pictures ------------------------------------------------------------ */

_Static_assert(sizeof(BgHeader) == BG_HDR_SIZE, "BgHeader is the .bg file's 64-byte header");
_Static_assert(BG_TEX_OFFSET + BG_DATA_SIZE == BG_TEX_W * BG_TEX_H * 2, "the picture ends the texture");

int bg_header_ok(const BgHeader *h, u32 file_size) {
    if (memcmp(h->magic, "SABG", 4) || h->version != 1 || h->format != 1) return 0;
    if (h->pic_w != BG_PIC_W || h->pic_h != BG_PIC_H || h->tex_w != BG_TEX_W || h->tex_h != BG_TEX_H) return 0;
    if (h->data_offset != BG_HDR_SIZE || h->data_size != BG_DATA_SIZE || h->tex_offset != BG_TEX_OFFSET) return 0;
    return !file_size || file_size == BG_HDR_SIZE + BG_DATA_SIZE;
}

/* Levels that can have their own picture (tools/packaging/mkbottom.py's list). */
static int level_listed(s32 lv) {
    return (lv >= 0 && lv <= 10) || lv == 12 || (lv >= 15 && lv <= 26) || lv == 29 || (lv >= 32 && lv <= 42);
}

int bottom_scene(s32 *level, s32 *act) {
    u32 mode = rd32(SA_V_GAMEMODE), vcb = rd32(SA_V_VSYNC_CB);
    s32 lv = (s16)rd16(SA_V_LEVEL), ac = (s16)rd16(SA_V_ACT);
    *level = lv;
    *act = ac;
    if (vcb >= SA_MOVIE_LO && vcb < SA_MOVIE_HI) return 0;     /* a movie */
    if (mode != 4 && mode != 5 && mode != 9) return 0;  /* logos, title, menus, story start */
    /* a cutscene (event) inside the level keeps the level's picture */
    if (!level_listed(lv) || ac < 0 || ac > 7) return 0;
    return 1;
}

s32 bottom_character(void) { return (s16)rd16(SA_V_CHAR); }

/* ---- place name caption ------------------------------------------------------------- */

const char *bottom_place_name(s32 lv, s32 act) {
    const char *area = place_area_name(lv, act); /* an area the game names: alone, as a stage's name */
    if (area) return area;
    if (lv == 29 || lv == 32) return "Egg Carrier";
    if (lv == 36 || lv == 37) return "Sky Chase";
    if (lv >= 39 && lv <= 41) return "Chao Garden";
    return lv >= 0 ? scene_level_name((u32)lv) : NULL;
}

/* The subtitle font (research: the subtitle renderer's glyph source in 1ST_READ.BIN's data): 128
 * glyphs of 24 rows x 3 bytes (bit x of the row's 24-bit little-endian word = pixel x), code 0 first,
 * and one u8 ink width per code from 0x20 on. The CRC is the PAL v1.003 disc's table. */
#define FONT_GLYPHS 0x8C152374u
#define FONT_WIDTHS 0x8C154774u
#define FONT_BYTES 9216u
#define FONT_CRC 0x7E565528u
#define CAP_SCALE 0.625f

static u32 crc32_ram(u32 a, u32 n) {
    u32 c = 0xFFFFFFFFu;
    for (u32 i = 0; i < n; i++) {
        c ^= rd8(a + i);
        for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

int bottom_font_build(u8 *a8) {
    if (crc32_ram(FONT_GLYPHS, FONT_BYTES) != FONT_CRC) return 0;
    for (u32 c = 0x21; c <= 0x7E; c++)
        if (rd8(FONT_WIDTHS + c - 0x20) > 24) return 0;
    memset(a8, 0, CAP_ATLAS_W * CAP_ATLAS_H);
    for (u32 c = 0x21; c <= 0x7E; c++) {
        u32 k = c - 0x20, x0 = CAP_CELL * (k % CAP_PER_ROW), y0 = CAP_CELL * (k / CAP_PER_ROW), g = FONT_GLYPHS + c * 72;
        for (u32 y = 0; y < 24; y++) {
            u32 row = rd8(g + 3 * y) | (rd8(g + 3 * y + 1) << 8) | (rd8(g + 3 * y + 2) << 16);
            for (u32 x = 0; x < 24; x++)
                if (row & (1u << x)) a8[(y0 + y) * CAP_ATLAS_W + x0 + x] = 0xFF;
        }
    }
    return 1;
}

u32 bottom_caption_glyphs(const char *s, f32 fps_x, CapGlyph *g) {
    u32 n = 0;
    f32 pen = 0.0f, last = 0.0f; /* source pixels; last = right end of the ink so far */
    for (const char *p = s; *p; p++) {
        u32 c = (u8)*p;
        if (c == ' ' || c < 0x20 || c > 0x7E) { pen += 15.0f; continue; }
        u32 w = rd8(FONT_WIDTHS + c - 0x20), k = c - 0x20;
        if (n < CAP_MAX) {
            g[n].x0 = pen;
            g[n].u = (s16)(CAP_CELL * (k % CAP_PER_ROW));
            g[n].v = (s16)(CAP_CELL * (k / CAP_PER_ROW));
            n++;
        }
        last = pen + (f32)w;
        pen += (f32)w + 3.0f;
    }
    /* capitals are cell rows 0-17: their baseline at 233 */
    f32 top = 233.0f - (f32)(s32)(18.0f * CAP_SCALE + 0.5f);
    if (CAP_X + last * CAP_SCALE + 6.0f > fps_x) top -= 18.0f;
    /* the guard: a name longer than the screen is drawn narrower, never cut off (no place name is today) */
    f32 sx = CAP_X + last * CAP_SCALE > BG_PIC_W - CAP_X ? (BG_PIC_W - 2.0f * CAP_X) / last : CAP_SCALE;
    for (u32 i = 0; i < n; i++) {
        f32 x = CAP_X + g[i].x0 * sx;
        g[i].x0 = x;
        g[i].x1 = x + 24.0f * sx;
        g[i].y0 = top;
        g[i].y1 = top + 24.0f * CAP_SCALE;
    }
    return n;
}

void bg_file_name(int id, char *out, u32 n) {
    if (id == BG_ID_DEFAULT) snprintf(out, n, "default.bg");
    else if (id & 15) snprintf(out, n, "lv%02da%d.bg", id >> 4, (id & 15) - 1);
    else snprintf(out, n, "lv%02d.bg", id >> 4);
}

/* ---- stage progress ---------------------------------------------------------------- */

typedef struct { f32 x, y, z; } V3;

static f32 dist(V3 a, V3 b) {
    f32 dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
    return sqrtf(dx * dx + dy * dy + dz * dz);
}

static V3 rdv(u32 a) { V3 v = {rdf(a), rdf(a + 4), rdf(a + 8)}; return v; }

static int v_ok(V3 v) {
    return isfinite(v.x) && isfinite(v.y) && isfinite(v.z) && fabsf(v.x) < 1e6f && fabsf(v.y) < 1e6f && fabsf(v.z) < 1e6f;
}

#define MAX_RP 512           /* route points */
#define MAX_CRUMBS 400       /* course objects the route may pass through */
#define RESTART_NEAR 60.0f   /* restart record to save point (the game puts it ~6 units away) */
#define HOLD_MAX 180         /* frames an act change waits for the new SET list */
#define HOLD_GRACE 20        /* and frames it waits once a new list gave no route (it may be half-written) */
#define HOP 200.0f           /* a route hop of h > HOP units costs h * (h / HOP)^4 */
#define ELLIPSE_K 2.0f       /* between route points a and b only course objects x with */
#define ELLIPSE_C 1500.0f    /* |ax| + |xb| <= K |ab| + C (no detours through other parts of the stage) */
#define GOAL_NEAR 2000.0f    /* a goal object this far from every course object and save point is not on the course */
#define TAIL_COVER 150.0f    /* without a goal: course objects this close to the route so far are behind the player */
#define TAIL_HOP0 1500.0f    /* the guessed last stretch: its first hop at most this long, */
#define TAIL_HOP 1000.0f     /* the others at most this */
#define NOGOAL_END 0.95f     /* without a known goal the route's end is shown at 95% */
#define RESULTS_NEAR 0.9f    /* the results reading fills the bar only this near the route's end (a goal) */
#define MIN_ROUTE 1000.0f    /* a shorter route gives no bar (a survey of the courses: real routes are 1,600+ units) */
#define TRACK_BACK 400.0f    /* per measurement the tracked route distance moves at most this far back */
#define TRACK_AHEAD 600.0f   /* and this far ahead, */
#define TRACK_LOST 300.0f    /* unless the player is farther than this from that part: then up to two save points ahead */

static struct {
    int built, valid;
    s32 level, act, ch;
    s32 came;              /* the act of this stage he came from, -1 none, or put back to this act's front since */
    s32 part;              /* 1: the act's second part, after that one (second_part) */
    s32 behind;            /* 1: he began at the act's end, on the way to the next (warp_starts_behind): its save points lie
                            * behind him, and the bar shows none */
    u32 objlist, set_first, set_count;
    V3 start;              /* the act's start position */
    u32 npts;              /* route points: the start first (a race path: its first point), the goal last */
    V3 pt[MAX_RP];
    f32 cum[MAX_RP];       /* route distance at each point */
    f32 total;             /* route length; without a goal length / NOGOAL_END */
    int goal;
    u32 ncp;               /* save points, in course order */
    V3 cp[SP_MAX_CP];
    f32 cp_at[SP_MAX_CP];  /* their route distance */
    const char *kind;
    f32 cur;               /* the player's tracked route distance */
    f32 floor;             /* route distance of the point the game would restart at */
    s32 floor_cp;          /* that point: 0 the start, k save point k */
    u32 cur_seg;
    int respawn;           /* a death or a restart: the next measurement starts again at the floor */
    f32 shown;
    int hold;              /* act changed: show the old act complete until the new act's route is built */
    u32 hold_frames, hold_first, hold_count; /* frames held; the old act's SET list */
    u32 hold_inval;        /* frame of the hold when a new list first gave no route (0 none) */
    int results;
    u32 prev_p1;
} g_sp;
static StageProgress g_out;

const StageProgress *stage_progress(void) { return &g_out; }

void stage_progress_reset(void) {
    memset(&g_sp, 0, sizeof g_sp);
    memset(&g_out, 0, sizeof g_out);
    g_sp.prev_p1 = 1;
}

/* Start position of character ch in (level, act) from the game's table. */
static int start_pos(s32 ch, s32 lv, s32 act, V3 *out) {
    u32 tab;
    switch (ch) {
    case 0: tab = 0x8C19C438u; break;
    case 2: tab = 0x8C19C9D8u; break;
    case 3: tab = 0x8C19CD0Cu; break;
    case 5: tab = 0x8C19D2D4u; break;
    case 6: tab = 0x8C19D608u; break;
    case 7: tab = 0x8C19D018u; break;
    default: return 0;
    }
    for (u32 i = 0; i < 400; i++, tab += 0x14) {
        s32 l = (s16)rd16(tab), a = (s16)rd16(tab + 2);
        if (l == 43 || l < 0 || l > 43) return 0;
        if (l == lv && a == act) {
            *out = rdv(tab + 4);
            return v_ok(*out);
        }
    }
    return 0;
}

/* The restart record's position if it is valid for (level, act). */
static int restart_pos(s32 lv, s32 act, V3 *out) {
    if (!ram_ok(SA_V_RESTART, 0x18) || rd32(SA_V_RESTART + 8) != 1 || rd16(SA_V_RESTART) != (u32)(lv << 8 | act)) return 0;
    *out = rdv(SA_V_RESTART + 0xC);
    return v_ok(*out);
}

/* Act exits in stage code (no SET object marks them): level, act, the act it leads to, for whom, 1 = an act the game
 * comes back to from there, and then plays to its own goal (the player keeps his place, so the point of the exit he
 * comes by is where he comes in); the point. */
static const struct { s16 level, act, to, ch, once; f32 x, y, z; } k_exit[] = {
    {1, 0, 1, 0, 0, 5746.0f, 406.0f, 655.0f}, /* Emerald Coast act 1: the act changes within 22 units of it */
    {3, 1, 2, 5, 1, 80.0f, 0.0f, -300.0f},    /* Twinkle Park act 2: the castle's door to the hall of mirrors (50) */
    {3, 2, 1, 5, 0, 350.0f, 100.0f, 550.0f},  /* act 3: the hall's way out, back to act 2 (36) */
};
#define NEXIT ((int)(sizeof k_exit / sizeof k_exit[0]))

/* the exit of (lv, act) for ch, into act to (-1: any); -1 none */
static int exit_find(s32 ch, s32 lv, s32 act, s32 to) {
    for (int i = 0; i < NEXIT; i++)
        if (k_exit[i].level == lv && k_exit[i].act == act && k_exit[i].ch == ch && (to < 0 || k_exit[i].to == to))
            return i;
    return -1;
}

/* The exit by which ch came back into (lv, act) for its second part, from the act he came from (-1 none); -1: it is
 * the first part, or the act has one. After an act change only the act he came from tells: the restart record names the
 * act's front for two fields before it names the place where he came in. Without one (from is -1: a level load) the
 * record tells: a warp may begin there (warp.c "a place inside an act"). */
static int second_part(s32 ch, s32 lv, s32 act, s32 from) {
    const int way = exit_find(ch, lv, act, -1), back = way >= 0 && k_exit[way].once ? exit_find(ch, lv, k_exit[way].to, act) : -1;
    if (back < 0 || (from >= 0 && k_exit[way].to != from)) return -1;
    if (from >= 0) return back;
    V3 r, p = {k_exit[back].x, k_exit[back].y, k_exit[back].z};
    return restart_pos(lv, act, &r) && dist(r, p) < RESTART_NEAR ? back : -1;
}

/* Tails' races: the race (0x8C798790's value) of a level and act, -1 none. Its path, the one the game's
 * own race indicator measures (docs/design/rendering.md, "Bottom-screen HUD"): {Tails' path, the rival's} at
 * 0x8C1BE9F8 + 8 * race, pointers to their point counts at 0x8C1BEA20 + 8 * race; points are 16 bytes
 * {u32, f32 x, y, z}; the race ends within 150 units of the last one. */
static int race_of(s32 lv, s32 act) {
    if (lv == 2 && act == 2) return 0; /* Windy Valley act 3 */
    if (lv == 4 && act == 0) return 1; /* Speed Highway act 1 */
    if (lv == 6 && act == 0) return 2; /* Sky Deck act 1 (the path is in the stage code) */
    if (lv == 8 && act == 2) return 3; /* Ice Cap act 3 */
    if (lv == 9 && act == 1) return 4; /* Casinopolis act 2 */
    return -1;
}

/* The game's path lists (SADX's PathDataPtrs; PAL v1.003 at 0x8C1BDE64): 8-byte entries {u32 level << 8 | act,
 * u32 list}, level 0xFFFF ends it; a list is a NULL-ended array of LoopHead pointers (the stage's own data: only
 * the loaded stage's lists are valid); LoopHead {s16, s16 count, f32 length, u32 points, u32 task}, points
 * 0x14 bytes {s16 angle x, y, f32 distance to the next, f32 x, y, z}. Twinkle Park act 2's list
 * (0x8C9C20F0) has the roller coaster the act starts in (189 points, 6,169 units, from 89 units from the
 * start to the castle; the "O COASTER" code reads it, 0x8C9039D0) and two 67-point paths. A path of the act
 * whose first point is within RIDE_NEAR of the act's start is a ride the act begins with: the route follows
 * it, then goes from its end through the save points not on it to the goal. */
#define PATH_TABLE 0x8C1BDE64u
#define RIDE_NEAR 150.0f     /* the ride's first point to the act's start */
#define RIDE_COVER 300.0f    /* save points this close to the ride are passed on it */
#define RIDE_MAX 256         /* route points for the ride (a longer path is thinned) */
static u32 ride_path(s32 lv, s32 act, V3 start, u32 *n_out) {
    if (rd32(PATH_TABLE) != 2 || rd32(PATH_TABLE + 4) != 0x8C1BC704u) return 0; /* not the PAL v1.003 table */
    u32 la = ((u32)lv << 8) | (u32)act;
    for (u32 e = PATH_TABLE; e < PATH_TABLE + 64 * 8; e += 8) {
        u32 k = rd32(e);
        if (k == 0xFFFFu) return 0;
        if (k != la) continue;
        u32 list = rd32(e + 4);
        for (u32 i = 0; i < 16 && ram_ok(list + 4 * i, 4); i++) {
            u32 h = rd32(list + 4 * i);
            if (!h || !ram_ok(h, 0x10)) return 0;
            u32 n = rd16(h + 2), p = rd32(h + 8);
            if (n < 2 || n > 4096 || !ram_ok(p, n * 0x14)) continue;
            V3 a = rdv(p + 8);
            if (v_ok(a) && dist(a, start) < RIDE_NEAR) { *n_out = n; return p; }
        }
        return 0;
    }
    return 0;
}

/* Trimmed name of an object-list entry equals s (prefix: starts with s). */
static int name_cmp(u32 p, const char *s, int prefix) {
    if (!ram_ok(p, 1)) return 0;
    u32 i = 0;
    for (; s[i]; i++) {
        if (!ram_ok(p + i, 1) || rd8(p + i) != (u8)s[i]) return 0;
    }
    if (prefix) return 1;
    for (;; i++) { /* trailing spaces (the stage lists pad names: "O BZ ") */
        if (!ram_ok(p + i, 1)) return 0;
        u32 c = rd8(p + i);
        if (c == 0) return 1;
        if (c != ' ' || i > 32) return 0;
    }
}
static int name_is(u32 p, const char *s) { return name_cmp(p, s, 0); }

/* What ends Gamma's stages, one in each: Froggy (Emerald Coast), the robot he frees (Windy Valley, Red Mountain, Hot
 * Shelter), the last target (Final Egg). */
static int gamma_goal(u32 nm) {
    return name_is(nm, "O FROG") || name_is(nm, "E E-103") || name_is(nm, "E E_104") || name_is(nm, "E E105") ||
           name_is(nm, "O Target");
}

/* Objects of a stage's own code that lie along a vehicle's course (by name: their main functions are in the
 * stage's code, loaded per stage). Twinkle Park act 1 is a kart ride (the player jumps into an "E CART" in
 * the start hall; the act has no ride path, no save point and no common course object but rings, item boxes
 * and enemies): its dash and jump panels for the cart (47 and 6) and the meteorites on the space section's
 * track (97; the 1,800-unit stretch x 1600 to -300 at z 9400 has nothing else) mark the course. Research: the
 * act's SET list on the host runner (SA_WARP=3,0,0). */
static int course_name(u32 nm) {
    return name_is(nm, "O DASH PANEL 4 CART") || name_is(nm, "O JUMP PANEL 4 CART") || name_cmp(nm, "O METEORITE ", 1);
}

/* Objects that lie along the course (main functions in the game's own code, so the same in every stage). */
static int course_fn(u32 fn) {
    switch (fn) {
    case 0x0C086928u: /* RING */
    case 0x0C087AC0u: /* O GRING, a line or circle of rings */
    case 0x0C059A88u: /* O AXPNL, dash panel */
    case 0x0C065740u: /* SPRING */
    case 0x0C065E24u: /* SPRINGB */
    case 0x0C05D04Cu: /* O ITEMBOX */
    case 0x0C05D936u: /* O ItemBoxAir */
    case 0x0C05EAB6u: /* O JPanel, jump panel */
    case 0x0C0603A0u: /* O TIKAL, hint orb */
    case 0x0C060C80u: /* O HINTBOX */
    case 0x0C063040u: /* Rocket H */
        return 1;
    }
    return 0;
}

/* Shortest path pt[0] -> all of pt[1..n] -> goal (if any): exact for n <= 10. */
#define DP_N 10
static f32 g_dp[1 << DP_N][DP_N];
static u8 g_dp_par[1 << DP_N][DP_N];

static void order_route(V3 *p, u32 n, const V3 *goal) {
    if (n < 2) return;
    u32 ord[SP_MAX_CP];
    if (n <= DP_N) {
        u32 full = (1u << n) - 1;
        for (u32 m = 1; m <= full; m++)
            for (u32 j = 0; j < n; j++) g_dp[m][j] = INFINITY;
        for (u32 j = 0; j < n; j++) g_dp[1u << j][j] = dist(p[0], p[1 + j]), g_dp_par[1u << j][j] = 0xFF;
        for (u32 m = 1; m <= full; m++)
            for (u32 j = 0; j < n; j++) {
                if (!(m & (1u << j)) || !isfinite(g_dp[m][j])) continue;
                for (u32 k = 0; k < n; k++) {
                    if (m & (1u << k)) continue;
                    u32 m2 = m | (1u << k);
                    f32 c = g_dp[m][j] + dist(p[1 + j], p[1 + k]);
                    if (c < g_dp[m2][k]) { g_dp[m2][k] = c; g_dp_par[m2][k] = (u8)j; }
                }
            }
        u32 best = 0;
        f32 bc = INFINITY;
        for (u32 j = 0; j < n; j++) {
            f32 c = g_dp[full][j] + (goal ? dist(p[1 + j], *goal) : 0.0f);
            if (c < bc) { bc = c; best = j; }
        }
        u32 m = full;
        for (int i = (int)n - 1; i >= 0; i--) {
            ord[i] = best;
            u32 pj = g_dp_par[m][best];
            m &= ~(1u << best);
            best = pj;
        }
    } else { /* nearest neighbour, then 2-opt with the start (and the goal) fixed */
        u8 used[SP_MAX_CP] = {0};
        V3 cur = p[0];
        for (u32 i = 0; i < n; i++) {
            u32 b = 0;
            f32 bd = INFINITY;
            for (u32 j = 0; j < n; j++)
                if (!used[j] && dist(cur, p[1 + j]) < bd) { bd = dist(cur, p[1 + j]); b = j; }
            used[b] = 1;
            ord[i] = b;
            cur = p[1 + b];
        }
        for (int pass = 0, better = 1; better && pass < 50; pass++) {
            better = 0;
            for (u32 i = 0; i + 1 < n; i++)
                for (u32 k = i + 1; k < n; k++) {
                    V3 a = i ? p[1 + ord[i - 1]] : p[0], b = p[1 + ord[i]], c = p[1 + ord[k]];
                    int has_d = k + 1 < n || goal;
                    V3 d = k + 1 < n ? p[1 + ord[k + 1]] : goal ? *goal : c;
                    f32 before = dist(a, b) + (has_d ? dist(c, d) : 0.0f);
                    f32 after = dist(a, c) + (has_d ? dist(b, d) : 0.0f);
                    if (after + 1e-3f < before) {
                        for (u32 x = i, y = k; x < y; x++, y--) { u32 t = ord[x]; ord[x] = ord[y]; ord[y] = t; }
                        better = 1;
                    }
                }
        }
    }
    V3 tmp[SP_MAX_CP];
    for (u32 i = 0; i < n; i++) tmp[i] = p[1 + ord[i]];
    memcpy(&p[1], tmp, n * sizeof(V3));
}

/* Distance from x to segment a-b, the nearest point's parameter t limited to [t0, t1]. */
static f32 seg_point(V3 x, V3 a, V3 b, f32 t0, f32 t1, f32 *t_out) {
    f32 dx = b.x - a.x, dy = b.y - a.y, dz = b.z - a.z, l2 = dx * dx + dy * dy + dz * dz;
    f32 t = l2 > 0.0f ? ((x.x - a.x) * dx + (x.y - a.y) * dy + (x.z - a.z) * dz) / l2 : t0;
    if (t < t0) t = t0;
    if (t > t1) t = t1;
    V3 p = {a.x + t * dx, a.y + t * dy, a.z + t * dz};
    *t_out = t;
    return dist(x, p);
}

/* ---- the route through the course objects ---- */

static u8 g_kind[1024];             /* per object-list entry: 1 save point, 2 goal, 3 course object */
static V3 g_crumb[MAX_CRUMBS];      /* the act's course objects */
static u16 g_cand[MAX_CRUMBS];      /* the ones a search uses */
static f32 g_dc[MAX_CRUMBS + 2], g_dl[MAX_CRUMBS + 2]; /* search: cost, length of the path */
static s16 g_prev[MAX_CRUMBS + 2];
static u8 g_done[MAX_CRUMBS + 2];
static u16 g_path[MAX_CRUMBS + 2];

/* A hop's cost: its length, much more for long hops, so the route follows the chains of course objects
 * (rings, dash panels, springs, ...) instead of cutting across the stage. */
static f32 hop_cost(f32 h) {
    f32 q = h * (1.0f / HOP);
    if (q <= 1.0f) return h;
    q *= q;
    return h * q * q;
}

/* Cheapest paths (hop_cost) from a over node 0 (a), 1..nc (g_crumb[g_cand[i - 1]]) and nc + 1 (*b, if b):
 * dense Dijkstra, the search ends at b. Hops from a longer than max0, others longer than max (0: any) are
 * not taken. */
static void search(V3 a, const V3 *b, u32 nc, f32 max0, f32 max) {
    u32 n = nc + 1 + (b ? 1u : 0u);
    for (u32 i = 0; i < n; i++) { g_dc[i] = INFINITY; g_dl[i] = 0.0f; g_prev[i] = -1; g_done[i] = 0; }
    g_dc[0] = 0.0f;
    for (;;) {
        u32 u = n;
        f32 bu = INFINITY;
        for (u32 i = 0; i < n; i++)
            if (!g_done[i] && g_dc[i] < bu) { bu = g_dc[i]; u = i; }
        if (u == n) break;
        g_done[u] = 1;
        if (b && u == n - 1) break;
        V3 pu = u ? g_crumb[g_cand[u - 1]] : a;
        f32 lim = u ? max : max0;
        for (u32 v = 1; v < n; v++) {
            if (g_done[v]) continue;
            V3 pv = (b && v == n - 1) ? *b : g_crumb[g_cand[v - 1]];
            f32 h = dist(pu, pv);
            if (lim > 0.0f && h > lim) continue;
            f32 c = bu + hop_cost(h);
            if (c < g_dc[v]) { g_dc[v] = c; g_dl[v] = g_dl[u] + h; g_prev[v] = (s16)u; }
        }
    }
}

/* The course objects on the found path to node t, appended to the route (keeping `reserve` points free). */
static void route_append_path(u32 t, u32 nc, u32 reserve) {
    u32 k = 0;
    for (s32 v = (s32)t; v > 0 && k < MAX_CRUMBS + 2; v = g_prev[v]) g_path[k++] = (u16)v;
    while (k--) {
        u32 v = g_path[k];
        if (v == 0 || v > nc) continue;
        if (g_sp.npts + reserve >= MAX_RP) return;
        g_sp.pt[g_sp.npts++] = g_crumb[g_cand[v - 1]];
    }
}

/* Route start -> save points -> goal through the course objects; without a goal, on to the course object
 * farthest along the course that the route has not passed yet (the guessed end). Returns the number of
 * route points; cp_idx[k] = route point of save point k. Route points already there (a ride) are kept: they
 * end at w[0]. */
static u32 course_route(const V3 *w, u32 nw, int has_goal, u32 ncrumb, u32 *cp_idx) {
    if (!g_sp.npts) g_sp.pt[g_sp.npts++] = w[0];
    for (u32 k = 0; k + 1 < nw; k++) {
        V3 a = w[k], b = w[k + 1];
        f32 lim = ELLIPSE_K * dist(a, b) + ELLIPSE_C;
        u32 nc = 0;
        for (u32 i = 0; i < ncrumb; i++)
            if (dist(a, g_crumb[i]) + dist(g_crumb[i], b) <= lim) g_cand[nc++] = (u16)i;
        search(a, &b, nc, 0.0f, 0.0f);
        route_append_path(nc + 1, nc, nw - 1 - k);
        g_sp.pt[g_sp.npts++] = b;
        cp_idx[k] = g_sp.npts - 1; /* save point k (the last one is the goal's if there is one) */
    }
    if (!has_goal) {
        u32 nc = 0;
        for (u32 i = 0; i < ncrumb; i++) {
            int near = g_sp.npts == 1 && dist(g_crumb[i], g_sp.pt[0]) < TAIL_COVER;
            for (u32 s = 0; !near && s + 1 < g_sp.npts; s++) {
                f32 t;
                near = seg_point(g_crumb[i], g_sp.pt[s], g_sp.pt[s + 1], 0.0f, 1.0f, &t) < TAIL_COVER;
            }
            if (!near) g_cand[nc++] = (u16)i;
        }
        search(g_sp.pt[g_sp.npts - 1], NULL, nc, TAIL_HOP0, TAIL_HOP);
        u32 far = 0;
        for (u32 v = 1; v <= nc; v++)
            if (g_done[v] && g_dl[v] > g_dl[far]) far = v;
        if (far) route_append_path(far, nc, 0);
    }
    return g_sp.npts;
}

static void rebuild(s32 lv, s32 act, s32 ch, u32 objlist, u32 first, u32 count) {
    if (!g_sp.built || g_sp.level != lv) g_sp.came = -1;
    else if (g_sp.act != act) g_sp.came = g_sp.act;
    g_sp.built = 1;
    g_sp.valid = 0;
    g_sp.level = lv; g_sp.act = act; g_sp.ch = ch;
    g_sp.objlist = objlist; g_sp.set_first = first; g_sp.set_count = count;
    g_sp.npts = g_sp.ncp = 0;
    g_sp.cur = g_sp.floor = 0.0f;
    g_sp.floor_cp = 0;
    g_sp.cur_seg = 0;
    g_sp.respawn = 0;
    g_sp.shown = 0.0f;
    g_sp.results = 0;
    g_sp.kind = "none";
    V3 start;
    /* the start table; else the restart record (it holds the start at level start); else the player */
    if (!start_pos(ch, lv, act, &start) && !restart_pos(lv, act, &start)) {
        u32 pl = rd32(SA_V_PLAYER0);
        if (!ram_ok(pl, 0x2C)) return;
        start = rdv(pl + 0x20);
        if (!v_ok(start) || (start.x == 0.0f && start.y == 0.0f && start.z == 0.0f)) return;
    }
    /* the way on; back from where it leads (Amy, from the hall of mirrors) it is behind him, and he comes in there */
    int way = exit_find(ch, lv, act, -1);
    const int in = second_part(ch, lv, act, g_sp.came);
    g_sp.part = in >= 0;
    if (in >= 0) {
        start.x = k_exit[in].x; start.y = k_exit[in].y; start.z = k_exit[in].z;
        way = -1;
    }
    g_sp.start = start;
    const f32 at[3] = {start.x, start.y, start.z};
    g_sp.behind = warp_starts_behind(ch, lv, act, at);
    if (!ram_ok(objlist, 8)) return;
    u32 on = rd32(objlist), oe = rd32(objlist + 4);
    if (!on || on > 1024 || !ram_ok(oe, on * 0x14)) return;
    if (!count || count > 4096 || !ram_ok(first, count * 0x20)) return;
    for (u32 t = 0; t < on; t++) {
        u32 e = oe + t * 0x14, fn = rd32(e + 0xC) & 0x1FFFFFFFu, nm = rd32(e + 0x10);
        g_kind[t] = fn == SA_FN_SAVE_POINT ? 1
                  : fn == SA_FN_SCENE_CHANGER ? 4
                  : (fn == SA_FN_CAPSULE || (ch == 5 && fn == SA_FN_BALLOON) ||
                     (ch == 6 && gamma_goal(nm)) || name_is(nm, "O BZ") ||
                     name_is(nm, "O KAOSE") || name_is(nm, "C RELEASE") || name_is(nm, "O CART STOPPER")) ? 2
                  : (course_fn(fn) || course_name(nm) || name_cmp(nm, "E ", 1)) ? 3 : 0; /* "E ...": enemies */
    }
    V3 w[SP_MAX_CP + 2], goals[4], goal = {0, 0, 0};
    u32 ncp = 0, ngoal = 0, ncrumb = 0;
    int has_goal = way >= 0;
    const int first_part = way >= 0 && k_exit[way].once; /* a short way, straight to the exit */
    if (way >= 0) { goal.x = k_exit[way].x; goal.y = k_exit[way].y; goal.z = k_exit[way].z; }
    w[0] = start;
    for (u32 i = 0; i < count; i++) {
        u32 e = first + i * 0x20, t = rd16(e) & 0xFFFu;
        if (t >= on || !g_kind[t]) continue;
        V3 v = rdv(e + 8);
        /* an entry at exactly 0,0,0 is no place on the course (Ice Cap act 1 and Lost World act 3 have one: it
         * became the guessed end) */
        if (!v_ok(v) || (v.x == 0.0f && v.y == 0.0f && v.z == 0.0f)) continue;
        if (first_part && g_kind[t] != 4) continue; /* the act's objects belong to the part he plays when he is back */
        if (g_kind[t] == 1 && ncp < SP_MAX_CP) w[1 + ncp++] = v;
        else if (g_kind[t] == 2 && ngoal < 4) goals[ngoal++] = v;
        else if (g_kind[t] == 4 && !has_goal && rd16(e + 6) >> 8 == (u32)lv && (rd16(e + 6) & 0xFu) != (u32)act) {
            goal = v; /* into another act of this stage */
            has_goal = 1;
        } else if (g_kind[t] == 3 && ncrumb < MAX_CRUMBS) g_crumb[ncrumb++] = v;
    }
    /* no way on: the first goal object near the course (Speed Highway act 1 has a capsule 19,000 units
     * below the stage) */
    for (u32 g = 0; g < ngoal && !has_goal; g++) {
        for (u32 i = 0; i < ncrumb && !has_goal; i++) has_goal = dist(goals[g], g_crumb[i]) < GOAL_NEAR;
        for (u32 k = 0; k < ncp && !has_goal; k++) has_goal = dist(goals[g], w[1 + k]) < GOAL_NEAR;
        if (has_goal) goal = goals[g];
    }
    /* Tails' races; and Sonic's Ice Cap act 3, the snowboard run down the slope of Tails' race there (its SET
     * list gives no course: a 2-point route, 95% after 400 units) */
    int race = ch == 2 || (ch == 0 && lv == 8 && act == 2) ? race_of(lv, act) : -1;
    u32 rp = race >= 0 ? rd32(0x8C1BE9F8u + 8u * (u32)race) : 0, rc = race >= 0 ? rd32(0x8C1BEA20u + 8u * (u32)race) : 0;
    u32 rn = ram_ok(rc, 4) ? rd32(rc) : 0;
    if (race >= 0 && rn >= 2 && rn <= MAX_RP && ram_ok(rp, rn * 16)) { /* Tails' race: the race path */
        g_sp.npts = 0;
        for (u32 i = 0; i < rn; i++) {
            V3 v = rdv(rp + i * 16 + 4);
            if (!v_ok(v)) { g_sp.npts = 0; break; }
            g_sp.pt[g_sp.npts++] = v;
        }
    }
    u32 cp_idx[SP_MAX_CP + 1], ride_end = 0, nride = 0;
    int is_race = g_sp.npts >= 2;
    if (is_race) {
        g_sp.goal = 1;
        g_sp.kind = "race path";
    } else {
        u32 pn = 0, pp = ride_path(lv, act, start, &pn);
        if (pp) { /* a ride the act begins with: the start, the ride's points, then the course from its end */
            u32 step = (pn + RIDE_MAX - 1) / RIDE_MAX;
            g_sp.pt[g_sp.npts++] = start;
            for (u32 i = 0; i < pn; i++) {
                if (i % step && i + 1 < pn) continue;
                V3 v = rdv(pp + i * 0x14 + 8);
                if (!v_ok(v)) { g_sp.npts = 0; break; }
                g_sp.pt[g_sp.npts++] = v;
            }
            if (g_sp.npts >= 2) {
                ride_end = g_sp.npts - 1;
                w[0] = g_sp.pt[ride_end];
                u32 m = 0; /* save points along the ride are passed on it: they go after the course's ones */
                V3 on[SP_MAX_CP];
                for (u32 k = 0; k < ncp; k++) {
                    int near = 0;
                    for (u32 i = 0; !near && i < ride_end; i++) {
                        f32 t;
                        near = seg_point(w[1 + k], g_sp.pt[i], g_sp.pt[i + 1], 0.0f, 1.0f, &t) < RIDE_COVER;
                    }
                    if (near) on[nride++] = w[1 + k];
                    else w[1 + m++] = w[1 + k];
                }
                ncp = m;
                memcpy(&w[1 + ncp + 1], on, nride * sizeof(V3)); /* after the goal's place */
            } else {
                g_sp.npts = 0;
            }
        }
        order_route(w, ncp, has_goal ? &goal : NULL);
        if (has_goal) w[1 + ncp] = goal;
        if (course_route(w, 1 + ncp + (u32)has_goal, has_goal, ncrumb, cp_idx) < 2) return;
        g_sp.goal = has_goal;
        g_sp.kind = ride_end ? (has_goal ? "ride path, course" : "ride path, course, end guessed")
                             : has_goal ? "course" : "course, end guessed";
    }
    f32 c = 0.0f;
    for (u32 i = 0; i < g_sp.npts; i++) {
        if (i) c += dist(g_sp.pt[i - 1], g_sp.pt[i]);
        g_sp.cum[i] = c;
    }
    g_sp.total = g_sp.goal ? c : c / NOGOAL_END;
    /* a route this short is no measure of an act (no act's real route is under 1,600 units; Sonic's Lost World
     * act 3 builds 270 from its one course object, the bar would sit at 95% at once): no bar rather than a wrong one.
     * With a known exit it is right however short (Amy's way to the hall of mirrors, some 650) */
    if (!(c >= MIN_ROUTE) && way < 0) return;
    /* the save points' places: their route points, or (a race path, a save point on the ride) the nearest
     * point of the path */
    g_sp.ncp = ncp + nride;
    for (u32 k = 0; k < ncp + nride; k++) {
        V3 x = k < ncp ? w[1 + k] : w[1 + ncp + 1 + (k - ncp)];
        g_sp.cp[k] = x;
        if (!is_race && k < ncp) {
            g_sp.cp_at[k] = g_sp.cum[cp_idx[k]];
            continue;
        }
        f32 bd = INFINITY;
        g_sp.cp_at[k] = 0.0f;
        for (u32 i = 0; i + 1 < (is_race ? g_sp.npts : ride_end + 1); i++) {
            f32 t, d = seg_point(x, g_sp.pt[i], g_sp.pt[i + 1], 0.0f, 1.0f, &t);
            if (d < bd) { bd = d; g_sp.cp_at[k] = g_sp.cum[i] + t * (g_sp.cum[i + 1] - g_sp.cum[i]); }
        }
    }
    for (u32 i = 1; (is_race || nride) && i < g_sp.ncp; i++) /* in route order */
        for (u32 j = i; j > 0 && g_sp.cp_at[j - 1] > g_sp.cp_at[j]; j--) {
            f32 ta = g_sp.cp_at[j]; g_sp.cp_at[j] = g_sp.cp_at[j - 1]; g_sp.cp_at[j - 1] = ta;
            V3 tv = g_sp.cp[j]; g_sp.cp[j] = g_sp.cp[j - 1]; g_sp.cp[j - 1] = tv;
        }
    g_sp.valid = 1;
}

/* Nearest point of the route among route distances lo..hi: its distance to x, *along, *seg. */
static f32 route_nearest(V3 x, f32 lo, f32 hi, f32 *along, u32 *seg) {
    u32 l = 0, r = g_sp.npts - 2;
    while (l < r) { /* first segment that ends at or after lo */
        u32 m = (l + r) / 2;
        if (g_sp.cum[m + 1] < lo) l = m + 1;
        else r = m;
    }
    f32 bd = INFINITY;
    for (u32 i = l; i + 1 < g_sp.npts && g_sp.cum[i] <= hi; i++) {
        f32 L = g_sp.cum[i + 1] - g_sp.cum[i], t0 = 0.0f, t1 = 1.0f, t;
        if (L > 0.0f) {
            t0 = (lo - g_sp.cum[i]) / L;
            t1 = (hi - g_sp.cum[i]) / L;
            if (t0 < 0.0f) t0 = 0.0f;
            if (t1 > 1.0f) t1 = 1.0f;
            if (t0 > t1) continue;
        }
        f32 d = seg_point(x, g_sp.pt[i], g_sp.pt[i + 1], t0, t1, &t);
        if (d < bd) { bd = d; *along = g_sp.cum[i] + t * L; *seg = i; }
    }
    return bd;
}

static void out_route(void) {
    g_out.level = g_sp.level;
    g_out.act = g_sp.act;
    g_out.character = g_sp.ch;
    g_out.goal = g_sp.goal;
    g_out.ncp = g_sp.behind ? 0 : g_sp.ncp;
    g_out.npts = g_sp.npts;
    g_out.kind = g_sp.kind;
    g_out.race = g_sp.ch == 2 && g_sp.kind && !strcmp(g_sp.kind, "race path");
    g_out.route = &g_sp.pt[0].x;
    for (u32 i = 0; i < g_out.ncp; i++) g_out.cp[i] = g_sp.cp_at[i] / g_sp.total;
}

void stage_progress_update(void) {
    u32 mode = rd32(SA_V_GAMEMODE), ls = rd16(SA_V_LSTATE), p1 = rd8(SA_V_CTRL_P1), ctrl = rd8(SA_V_CTRL);
    s32 lv = (s16)rd16(SA_V_LEVEL), act = (s16)rd16(SA_V_ACT), ev = (s32)rd32(SA_V_EVENT);
    int stage = (mode == 4 || mode == 9) && ((lv >= 1 && lv <= 10) || lv == 12);
    u32 prev_p1 = g_sp.prev_p1;
    g_sp.prev_p1 = p1;
    if (!stage) {
        if (g_sp.built || g_out.visible) stage_progress_reset();
        return;
    }
    int shown_state = ev == -1 && ls != 0x15 && ls != 0x16 && ls != 0x12 && ls != 0x13 && ls != 9 && ls != 0x11 &&
                      ls != 0 && ls != 1 && ls != 0xD && ls != 0x14;
    u32 pl = rd32(SA_V_PLAYER0);
    if (!ram_ok(pl, 0x2C)) { g_out.visible = 0; return; }
    s32 ch = (s32)rd8(pl + 9);
    if (ch == 3 || ch == 7) { g_out.visible = 0; return; } /* Knuckles, Big: no course */
    /* Sonic's Casinopolis: the emerald waits behind the vault, which opens at 400 banked rings (Sonic on the vault
     * switch moves the rings in hand into the bank; "O KINWALL" and "O KIN" compare the bank with 400, found on the
     * host runner). The bar shows the bank plus the rings in hand against 400: full when the
     * emerald can be had. Rings carry across the acts, so the pinball tables count too; a
     * death empties the hand and keeps the bank. */
    if (lv == 9 && ch == 0) {
        s32 bank = (s32)rd32(SA_V_CASINO_BANK), rings = (s16)rd16(SA_V_RINGS);
        f32 f = (f32)((bank > 0 ? bank : 0) + (rings > 0 ? rings : 0)) / (f32)SA_CASINO_VAULT;
        memset(&g_out, 0, sizeof g_out);
        g_out.level = lv;
        g_out.act = act;
        g_out.character = ch;
        g_out.goal = 1;
        g_out.kind = "casino rings";
        g_out.frac = g_out.raw = f < 1.0f ? f : 1.0f;
        g_out.visible = shown_state;
        return;
    }
    u32 objlist = rd32(SA_V_OBJLIST), first = rd32(SA_V_SET_FIRST), count = rd32(SA_V_SET_COUNT);

    /* act change: the old act shows as complete until the new act's route can be built from its SET list
     * (the act number changes first, the list a few frames later, its fields not all in the same frame) */
    if (g_sp.valid && !g_sp.hold && lv == g_sp.level && act != g_sp.act) {
        g_sp.hold = 1;
        g_sp.hold_frames = g_sp.hold_inval = 0;
        g_sp.hold_first = g_sp.set_first;
        g_sp.hold_count = g_sp.set_count;
    }
    int changed = !g_sp.built || lv != g_sp.level || act != g_sp.act || ch != g_sp.ch || objlist != g_sp.objlist ||
                  first != g_sp.set_first || count != g_sp.set_count;
    if (g_sp.hold) {
        g_sp.hold_frames++;
        if (changed && !(first == g_sp.hold_first && count == g_sp.hold_count)) {
            rebuild(lv, act, ch, objlist, first, count);
            changed = 0;
            if (g_sp.valid) { /* the new act's route: start it */
                g_sp.hold = 0;
                memset(&g_out, 0, sizeof g_out);
                out_route();
            } else if (!g_sp.hold_inval) {
                g_sp.hold_inval = g_sp.hold_frames;
            }
        }
        if (g_sp.hold && g_sp.hold_inval && g_sp.hold_frames >= g_sp.hold_inval + HOLD_GRACE) {
            g_sp.hold = 0; /* the new act's list gives no route (it is not a half-written list): no bar */
            memset(&g_out, 0, sizeof g_out);
        } else if (g_sp.hold && g_sp.hold_frames < HOLD_MAX) {
            g_out.frac = 1.0f;
            g_out.raw = 1.0f;
            g_out.visible = shown_state;
            return;
        } else if (g_sp.hold) {
            g_sp.hold = 0; /* the list never changed: build from what is there */
            changed = 1;
        }
    }
    if (changed) {
        rebuild(lv, act, ch, objlist, first, count);
        memset(&g_out, 0, sizeof g_out);
        if (g_sp.valid) out_route();
    }
    if (!g_sp.valid) { g_out.visible = 0; return; }

    /* results: player 1's controller goes off with control on in a running level (the goal); the same rule as
     * scene.c's results latch: it ends at the level's end (a goal: the bar stays full) or when player 1's controller
     * is on again in a running level (the game's own stretches without it, such as Twinkle Park's car). The reading
     * fills the bar only near the route's end (RESULTS_NEAR: a goal measured 0.997 on play3b, a level without a known
     * goal ends at NOGOAL_END); elsewhere the bar keeps the measured place, where before it stayed full to the act's
     * end (and, at the join, jumped to full for the 3 to 15 s of such a stretch) */
    if (ls != 0xF && ls != 5) {
        if (g_sp.results && g_sp.shown >= RESULTS_NEAR) g_sp.shown = 1.0f;
        g_sp.results = 0;
    } else if (ls == 0xF && ctrl && !p1 && prev_p1) g_sp.results = 1;
    else if (ls == 0xF && ctrl && p1) g_sp.results = 0;

    /* held through a death (the fall goes on) and a restart (the player record is rebuilt at 0,0,0);
     * the first measurement after it starts again where the game put the player back */
    if (ls == 2 || ls == 3 || ls == 6 || ls == 8 || ls == 7) {
        g_sp.respawn = 1;
    } else {
        /* the save point the game would restart at: progress never goes below it */
        V3 r;
        if (restart_pos(lv, act, &r)) {
            s32 best = -1;
            f32 bd = RESTART_NEAR;
            for (u32 k = 0; k < g_sp.ncp; k++) {
                f32 d = dist(r, g_sp.cp[k]);
                if (d < bd) { bd = d; best = (s32)k; }
            }
            if (best >= 0) { g_sp.floor_cp = best + 1; g_sp.floor = g_sp.cp_at[best]; }
            else if (dist(r, g_sp.start) < RESTART_NEAR) { g_sp.floor_cp = 0; g_sp.floor = 0.0f; }
        }
        V3 x = rdv(pl + 0x20);
        g_out.pos[0] = x.x; g_out.pos[1] = x.y; g_out.pos[2] = x.z;
        if (v_ok(x) && !(x.x == 0.0f && x.y == 0.0f && x.z == 0.0f)) {
            V3 front;
            if ((!g_sp.part && g_sp.came < 0 && second_part(ch, lv, act, -1) >= 0) || /* begun there: the record is new */
                (g_sp.respawn && g_sp.part && start_pos(ch, lv, act, &front) && dist(x, front) < RESTART_NEAR)) {
                g_sp.came = -1; /* put back to the front of the act: its first part again */
                rebuild(lv, act, ch, objlist, first, count);
                if (!g_sp.valid) { g_out.visible = 0; return; }
                out_route();
            }
            /* the player's place on the route: the nearest point near the last one (a winding course
             * passes close to its later parts); lost (far from that part): up to two save points ahead */
            f32 base = g_sp.respawn || g_sp.cur < g_sp.floor ? g_sp.floor : g_sp.cur;
            f32 lo = g_sp.respawn ? g_sp.floor : base - TRACK_BACK, hi = base + TRACK_AHEAD;
            if (lo < g_sp.floor) lo = g_sp.floor;
            f32 al = lo;
            u32 sg = g_sp.cur_seg;
            f32 d = route_nearest(x, lo, hi, &al, &sg);
            if (d > TRACK_LOST) {
                f32 lim = g_sp.cum[g_sp.npts - 1], al2 = al;
                u32 seen = 0, sg2 = sg;
                for (u32 k = 0; k < g_sp.ncp; k++)
                    if (g_sp.cp_at[k] > base && ++seen == 2) { lim = g_sp.cp_at[k]; break; }
                f32 d2 = route_nearest(x, g_sp.floor, lim, &al2, &sg2);
                if (d2 < TRACK_LOST && d2 < 0.5f * d) { al = al2; sg = sg2; }
            }
            g_sp.cur = al;
            g_sp.cur_seg = sg;
            f32 raw = al / g_sp.total, fl = g_sp.floor / g_sp.total;
            if (!g_sp.goal && raw > NOGOAL_END) raw = NOGOAL_END;
            if (g_sp.respawn) g_sp.shown = raw > fl ? raw : fl; /* back to the restart point */
            else if (raw > g_sp.shown) g_sp.shown = raw;        /* otherwise it only rises */
            if (g_sp.shown < fl) g_sp.shown = fl;
            g_sp.respawn = 0;
            g_out.raw = raw;
        }
    }
    if (g_sp.shown > 1.0f) g_sp.shown = 1.0f;
    g_out.frac = g_sp.results && g_sp.shown >= RESULTS_NEAR ? 1.0f : g_sp.shown; /* a goal's results: full */
    g_out.seg = (s32)g_sp.cur_seg;
    g_out.floor_pt = g_sp.floor_cp;
    g_out.visible = shown_state;
}

/* ---- the bar's look ------------------------------------------------------------------ */

/* Layout (bottom-screen pixels). The track is a capsule from x 40 to 280,
 * y 113-127 (radius 7) with a 2-px white outline over a translucent dark
 * inside; the fill is the inside capsule inset by 3 px (x 43-277, y 116-124)
 * with a bright gold gradient; the player's marker (a disc in the
 * character's colour with a white ring) sits on the fill's end. Atlas rows
 * 0-19 the track art, 20-39 the fill art (both drawn at screen (36, 110)),
 * 40-61 the markers. */
#define BAR_X 36             /* screen x of the track and fill art */
#define BAR_Y 110
#define BAR_ART_W 248
#define BAR_ART_H 20
#define FILL_X0 43           /* screen x where the fill starts */
#define FILL_W 234           /* its full length */
#define BAR_CY 120           /* the bar's centre line */
#define A_RING_U 0           /* player ring 22x22 */
#define A_BODY_U 22          /* player disc 22x22 (tinted) */
#define A_FLAG_U 44          /* goal flag 18x22 */
#define A_START_U 62         /* start marker 12x12 */
#define A_TICK_U 74          /* save point tick 2x10 */
#define A_MARK_V 40

static f32 clampf(f32 v, f32 lo, f32 hi) { return v < lo ? lo : v > hi ? hi : v; }
/* coverage of a pixel at signed distance d (negative = inside), 1-px ramp */
static f32 cover(f32 d) { return clampf(0.5f - d, 0.0f, 1.0f); }
static f32 sd_capsule(f32 px, f32 py, f32 ax, f32 bx, f32 cy, f32 r) {
    f32 qx = px < ax ? px - ax : px > bx ? px - bx : 0.0f, qy = py - cy;
    return sqrtf(qx * qx + qy * qy) - r;
}

/* premultiplied layer `a` (rgb premultiplied, alpha) over `b` */
typedef struct { f32 r, g, b, a; } Px;
static Px over(Px a, Px b) {
    Px o = {a.r + b.r * (1.0f - a.a), a.g + b.g * (1.0f - a.a), a.b + b.b * (1.0f - a.a), a.a + b.a * (1.0f - a.a)};
    return o;
}
static Px px_rgb(f32 r, f32 g, f32 b, f32 a) { Px p = {r * a, g * a, b * a, a}; return p; }
static u32 px_argb(Px p) {
    if (p.a <= 0.0f) return 0;
    f32 a = clampf(p.a, 0.0f, 1.0f);
    u32 r = (u32)(clampf(p.r / p.a, 0.0f, 1.0f) * 255.0f + 0.5f), g = (u32)(clampf(p.g / p.a, 0.0f, 1.0f) * 255.0f + 0.5f),
        b = (u32)(clampf(p.b / p.a, 0.0f, 1.0f) * 255.0f + 0.5f);
    return ((u32)(a * 255.0f + 0.5f) << 24) | (r << 16) | (g << 8) | b;
}

/* ---- the game's race bar (Tails' races: the race display 0x8C081720 draws 'tailsplay_bg' at sprite
 * scale (16, 1) and the heads, all from MILESRACE.PVM) ---- */
static int g_race; /* the atlas holds the game's race bar */
#define R_SONIC_U 0  /* tailsplay_sonic 64x64, centre (34, 32) */
#define R_TAILS_U 64 /* tailsplay_tails 64x64, centre (32, 32) */
#define R_EGG_U 128  /* eggman_casol 64x64 (the rival in Speed Highway; not drawn yet) */
#define R_BG_U 201   /* tailsplay_bg 16x16 at (201, 1), its edge texels repeated around it, so the */
#define R_BG_V 1     /* bilinear 16x stretch reads no neighbour */

static u32 le16(const u8 *p) { return p[0] | ((u32)p[1] << 8); }
static u32 le32(const u8 *p) { return p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }

static u32 px16_argb(u32 v, u32 fmt) {
    u32 a, r, g, b;
    if (fmt == 0) { a = v & 0x8000u ? 255 : 0; r = ((v >> 10) & 31) * 255 / 31; g = ((v >> 5) & 31) * 255 / 31; b = (v & 31) * 255 / 31; }
    else if (fmt == 1) { a = 255; r = ((v >> 11) & 31) * 255 / 31; g = ((v >> 5) & 63) * 255 / 63; b = (v & 31) * 255 / 31; }
    else { a = ((v >> 12) & 15) * 17; r = ((v >> 8) & 15) * 17; g = ((v >> 4) & 15) * 17; b = (v & 15) * 17; }
    return (a << 24) | (r << 16) | (g << 8) | b;
}

/* Texel (x, y) of a square twiddled texture: y's bits in the even, x's in the odd positions. */
static u32 twiddle(u32 x, u32 y) {
    u32 t = 0;
    for (u32 i = 0; i < 8; i++) t |= ((y >> i) & 1u) << (2 * i) | ((x >> i) & 1u) << (2 * i + 1);
    return t;
}

/* MILESRACE.PVM (decompressed) into the atlas: textures 0-2 and 11 by their header names, each a
 * twiddled square of the expected size and pixel format (anything else: 0, nothing kept). */
static int race_pvm(const u8 *d, u32 n, u32 *argb) {
    static const struct { u32 idx; const char *name; u32 fmt, size, u, v; } want[4] = {
        {0, "tailsplay_bg", 0, 16, R_BG_U, R_BG_V},
        {1, "tailsplay_sonic", 0, 64, R_SONIC_U, 0},
        {2, "tailsplay_tails", 0, 64, R_TAILS_U, 0},
        {11, "eggman_casol", 2, 64, R_EGG_U, 0},
    };
    if (n < 12 || memcmp(d, "PVMH", 4)) return 0;
    u32 hsize = le32(d + 4), flags = le16(d + 8), count = le16(d + 10);
    u32 esz = 2 + ((flags & 8) ? 28 : 0) + ((flags & 4) ? 2 : 0) + ((flags & 2) ? 2 : 0) + ((flags & 1) ? 4 : 0);
    if (!(flags & 8) || count < 12 || 12 + count * esz > n || 8 + hsize > n) return 0;
    for (u32 k = 0; k < 4; k++) { /* the header's names */
        const u8 *nm = d + 12 + want[k].idx * esz + 2;
        size_t len = strlen(want[k].name);
        if (memcmp(nm, want[k].name, len) || nm[len]) return 0;
    }
    u32 q = 8 + hsize, idx = 0, got = 0;
    while (q + 16 <= n && idx < count) {
        u32 size = le32(d + q + 4);
        if (!memcmp(d + q, "PVRT", 4)) {
            for (u32 k = 0; k < 4; k++) {
                if (want[k].idx != idx) continue;
                u32 pf = d[q + 8], df = d[q + 9], w = le16(d + q + 12), h = le16(d + q + 14), s = want[k].size;
                if (pf != want[k].fmt || df != 1 || w != s || h != s || q + 16 + s * s * 2 > n) return 0;
                for (u32 y = 0; y < s; y++)
                    for (u32 x = 0; x < s; x++)
                        argb[(want[k].v + y) * BAR_ATLAS_W + want[k].u + x] = px16_argb(le16(d + q + 16 + 2 * twiddle(x, y)), pf);
                got |= 1u << k;
            }
            idx++;
        }
        if (size > n) return 0;
        q += 8 + size;
        while (q + 4 <= n && memcmp(d + q, "GBIX", 4) && memcmp(d + q, "PVRT", 4)) q++; /* alignment padding */
    }
    if (got != 15) return 0;
    for (u32 y = 0; y < 18; y++) /* the bar's border: its edge texels again */
        for (u32 x = 0; x < 18; x++) {
            u32 sx = x == 0 ? 1 : x == 17 ? 16 : x, sy = y == 0 ? 1 : y == 17 ? 16 : y;
            argb[(R_BG_V - 1 + y) * BAR_ATLAS_W + R_BG_U - 1 + x] = argb[(R_BG_V - 1 + sy) * BAR_ATLAS_W + R_BG_U - 1 + sx];
        }
    return 1;
}

static int race_art(u32 *argb) {
    u8 *prs = NULL, *pvm = NULL;
    u32 n = 0, m = 0;
    gd_quiet(1); /* not the game's read: the disc counters stay as they were */
    int ok = gd_read_file("/SONICAD/MILESRACE.PRS", &prs, &n);
    gd_quiet(0);
    if (ok && n <= (1u << 20) && (pvm = (u8 *)malloc(256u << 10)) != NULL) m = prs_decompress(prs, n, pvm, 256u << 10);
    memset(argb, 0, BAR_ATLAS_W * BAR_ATLAS_H * 4);
    ok = m && race_pvm(pvm, m, argb);
    free(prs);
    free(pvm);
    return ok;
}

int bottom_bar_art(u32 *argb) {
    if ((g_race = race_art(argb)) != 0) return 1;
    memset(argb, 0, BAR_ATLAS_W * BAR_ATLAS_H * 4);
    /* track and fill (art x = screen x - 36, y = screen y - 110; centre line y 10) */
    for (int y = 0; y < BAR_ART_H; y++)
        for (int x = 0; x < BAR_ART_W; x++) {
            f32 px = (f32)x + 0.5f, py = (f32)y + 0.5f;
            f32 d = sd_capsule(px, py, 11.0f, 237.0f, 10.0f, 7.0f);
            f32 sh = cover(sd_capsule(px - 1.0f, py - 1.5f, 11.0f, 237.0f, 10.0f, 7.0f) / 1.5f) * 0.45f;
            f32 outer = cover(d), inner = cover(d + 2.0f);
            Px p = px_rgb(0.0f, 0.0f, 0.0f, sh);                                 /* soft shadow */
            p = over(px_rgb(0.04f, 0.07f, 0.16f, 0.62f * inner), p);            /* dark inside */
            p = over(px_rgb(1.0f, 1.0f, 1.0f, clampf(outer - inner, 0.0f, 1.0f)), p); /* white outline */
            argb[y * BAR_ATLAS_W + x] = px_argb(p);
            /* fill: inside capsule inset by 3 px, gold gradient with a light top edge */
            f32 fd = sd_capsule(px, py, 11.0f, 237.0f, 10.0f, 4.0f);
            f32 t = clampf((py - 6.0f) / 8.0f, 0.0f, 1.0f);
            f32 r = 1.0f, g = 0.93f - 0.30f * t, b = 0.55f - 0.50f * t;
            if (py < 8.0f) { g = 0.98f; b = 0.80f; }
            argb[(BAR_ART_H + y) * BAR_ATLAS_W + x] = px_argb(px_rgb(r, g, b, cover(fd)));
        }
    /* markers, 22-px cells from atlas row 40 */
    for (int y = 0; y < 22; y++)
        for (int x = 0; x < 22; x++) {
            f32 px = (f32)x + 0.5f - 11.0f, py = (f32)y + 0.5f - 11.0f, r = sqrtf(px * px + py * py);
            /* ring: white r 7.5-10 with a dark edge out to 11 */
            Px ring = over(px_rgb(1.0f, 1.0f, 1.0f, cover(r - 10.0f) * (1.0f - cover(r - 7.5f))),
                           px_rgb(0.0f, 0.0f, 0.0f, 0.55f * cover(r - 11.0f) * (1.0f - cover(r - 9.0f))));
            argb[(A_MARK_V + y) * BAR_ATLAS_W + A_RING_U + x] = px_argb(ring);
            /* disc r 8, lighter at the top (the tint gives the colour) */
            f32 shade = clampf(1.0f - 0.35f * (py + 8.0f) / 16.0f, 0.6f, 1.0f);
            if (py < -3.5f && px > -5.0f && px < 1.0f) shade = 1.0f;
            argb[(A_MARK_V + y) * BAR_ATLAS_W + A_BODY_U + x] = px_argb(px_rgb(shade, shade, shade, cover(r - 8.0f)));
        }
    /* goal flag 18x22: a white pole (x 1-3) and a 12x9 black and white checkered flag */
    for (int y = 0; y < 22; y++)
        for (int x = 0; x < 18; x++) {
            Px p = {0, 0, 0, 0};
            if (x >= 0 && x < 4 && y < 22) p = px_rgb(0.0f, 0.0f, 0.0f, 0.5f);             /* pole edge */
            if (x >= 1 && x < 3) p = px_rgb(1.0f, 1.0f, 1.0f, 1.0f);                         /* pole */
            if (x >= 3 && x < 17 && y < 11) p = px_rgb(0.0f, 0.0f, 0.0f, 0.85f);             /* flag outline */
            if (x >= 4 && x < 16 && y >= 1 && y < 10) {
                int c = (((x - 4) / 3) + ((y - 1) / 3)) & 1;
                p = c ? px_rgb(0.08f, 0.08f, 0.10f, 1.0f) : px_rgb(1.0f, 1.0f, 1.0f, 1.0f);
            }
            argb[(A_MARK_V + y) * BAR_ATLAS_W + A_FLAG_U + x] = px_argb(p);
        }
    /* start marker 12x12: white ring r 3-5 around a dark centre */
    for (int y = 0; y < 12; y++)
        for (int x = 0; x < 12; x++) {
            f32 px = (f32)x + 0.5f - 6.0f, py = (f32)y + 0.5f - 6.0f, r = sqrtf(px * px + py * py);
            Px p = over(px_rgb(1.0f, 1.0f, 1.0f, cover(r - 5.0f) * (1.0f - cover(r - 3.0f))),
                        px_rgb(0.05f, 0.08f, 0.18f, 0.9f * cover(r - 3.0f)));
            argb[(A_MARK_V + y) * BAR_ATLAS_W + A_START_U + x] = px_argb(p);
        }
    /* save point tick 2x10 */
    for (int y = 0; y < 10; y++)
        for (int x = 0; x < 2; x++) argb[(A_MARK_V + y) * BAR_ATLAS_W + A_TICK_U + x] = 0xFFFFFFFFu;
    return 0;
}

static BarQuad quad(int x, int y, int w, int h, int u, int v, u32 tint) {
    BarQuad q = {(s16)x, (s16)y, (s16)w, (s16)h, (s16)u, (s16)v, (s16)w, (s16)h, tint};
    return q;
}

/* The game's race bar: x of the head's centre. */
#define RACE_X 32
#define RACE_Y 128
#define RACE_HEAD_Y 120
static s32 race_x(const StageProgress *sp) { return RACE_X + (s32)(clampf(sp->frac, 0.0f, 1.0f) * 255.0f + 0.5f); }

int bottom_bar_marker(const StageProgress *sp, u32 *texid, s32 *x, s32 *y) {
    if (!g_race || !sp->visible || sp->character == 0 || sp->character == 2 || sp->character < 0 || sp->character > 7)
        return 0;
    *texid = 12u + (u32)sp->character; /* hyoji_zanki_*: 12 + character in CON_REGULAR's list */
    *x = race_x(sp) - 16;
    *y = RACE_HEAD_Y - 16;
    return 1;
}

u32 bottom_bar_quads(const StageProgress *sp, BarQuad *q) {
    if (!sp->visible) return 0;
    if (g_race) {
        u32 n = 0;
        BarQuad b = {RACE_X, RACE_Y, 256, 16, R_BG_U, R_BG_V, 16, 16, 0xFFFFFFFFu};
        q[n++] = b;
        s32 hx = race_x(sp);
        if (sp->character == 0) q[n++] = quad(hx - 34, RACE_HEAD_Y - 32, 64, 64, R_SONIC_U, 0, 0xFFFFFFFFu);
        else if (sp->character == 2) q[n++] = quad(hx - 32, RACE_HEAD_Y - 32, 64, 64, R_TAILS_U, 0, 0xFFFFFFFFu);
        else { /* the life icon comes from the HUD pass; its place still changes the hash */
            BarQuad m = {(s16)hx, RACE_HEAD_Y, 0, 0, 0, 0, 0, 0, 0};
            q[n++] = m;
        }
        return n;
    }
    static const u32 k_char[8] = {0xFF3060F0u, 0xFFE0E0E0u, 0xFFFFA030u, 0xFFE03838u,
                                  0xFFE0E0E0u, 0xFFFF70B0u, 0xFFD05050u, 0xFF9060D0u};
    u32 n = 0;
    s32 fill = (s32)(clampf(sp->frac, 0.0f, 1.0f) * (f32)FILL_W + 0.5f);
    q[n++] = quad(BAR_X, BAR_Y, BAR_ART_W, BAR_ART_H, 0, 0, 0xFFFFFFFFu);
    if (fill > 0) q[n++] = quad(BAR_X, BAR_Y, FILL_X0 - BAR_X + fill, BAR_ART_H, 0, BAR_ART_H, 0xFFFFFFFFu);
    for (u32 i = 0; i < sp->ncp && i < SP_MAX_CP; i++) {
        s32 cx = FILL_X0 + (s32)(clampf(sp->cp[i], 0.0f, 1.0f) * (f32)FILL_W + 0.5f);
        q[n++] = quad(cx - 1, BAR_CY - 5, 2, 10, A_TICK_U, A_MARK_V, sp->frac + 1e-4f >= sp->cp[i] ? 0xFFFFFFFFu : 0x80FFFFFFu);
    }
    q[n++] = quad(FILL_X0 - 6, BAR_CY - 6, 12, 12, A_START_U, A_MARK_V, 0xFFFFFFFFu);
    q[n++] = quad(FILL_X0 + FILL_W + 1, BAR_CY - 21, 18, 22, A_FLAG_U, A_MARK_V,
                  sp->goal ? 0xFFFFFFFFu : 0x90FFFFFFu);
    s32 px = FILL_X0 + fill;
    u32 tint = sp->character >= 0 && sp->character < 8 ? k_char[sp->character] : 0xFFE0E0E0u;
    q[n++] = quad(px - 11, BAR_CY - 11, 22, 22, A_BODY_U, A_MARK_V, tint);
    q[n++] = quad(px - 11, BAR_CY - 11, 22, 22, A_RING_U, A_MARK_V, 0xFFFFFFFFu);
    return n;
}

int bottom_bar_game_race(const StageProgress *sp) { return sp->visible && sp->race; }

u32 bottom_bar_hash(const BarQuad *q, u32 n) {
    u32 h = 2166136261u ^ n;
    const u8 *p = (const u8 *)q;
    for (u32 i = 0; i < n * (u32)sizeof(BarQuad); i++) h = (h ^ p[i]) * 16777619u;
    return h;
}

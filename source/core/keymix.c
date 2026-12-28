/* The switch mixer (keymix.h): the table of the switches it turns, the change at every STARTRENDER, its log lines. */
#include "core/keymix.h"

#if KEYMIX_BUILT
#include "core/extrawork.h"
#include "core/natives/game_native.h"
#include "core/natives/game_native2.h"
#include "core/natives/hidden.h"
#include "core/natives/matrix_leaf.h"
#include "core/natives/native_common.h" /* sh4_step1 */
#include "core/natives/ninja_native.h"
#include "core/natives/objfar.h"
#include "core/natives/tailsonce.h"
#include "core/natives/trails_on.h"
#include "core/natives/trifar_guest.h"
#include "core/natives/water.h"
#include "core/video/ta.h"
#include "core/whole.h"

#include <stdio.h>
#include <string.h>

/* A row: its name in the log (the config key and the bit); the switch, and the bits of it that are set when the row is
 * on and clear when it is off; a state without which "on" does nothing (NULL: none; else it must be above 0); and
 * whether the switch changes how many instructions the game's processor counts (tools/reports/keymix.py measures such a
 * row in another way): 1, or 2 when words of main RAM that nothing reads differ too. The rows' places are the bits of the
 * column mix: add new rows at the end. At most 32: routines.16 and .32 gave their places to newer ones, since a console had
 * shown that they do nothing in play (their work is in the loads), and so did walkcf.8 (nothing of it in play either),
 * njdraw.4 (a console showed about a tenth of a millisecond, hardly more than its error; it is off by default), walkcf.2
 * (the same, and nothing at all in the picture after), walkcf.16 (a tenth too, 0.105 +- 0.070 in the same acts; its place
 * is that of trails), walkcf.32 (a console showed nothing of it) and njclip.1 (nothing at all, neither in its picture nor in
 * the next: the triangles it skips are few; its place is that of water). objfar has the place of routines.4, whose work it
 * does in another way: while it is on, nothing asks for that one.
 * A switch may be a row when both of its ways give the same game, and when what it asks for at the start is there
 * whether it is on or off then. One that the lookup reads needs a door (keymix.h). The table is full: onepass.32 (small
 * models in one piece) has no row of its own, and onepass.8's shows both, since without that bit nothing asks for it. */
typedef struct KeymixRow { const char *name; int *var; int bits; const int *need; int counts; } KeymixRow;
static const KeymixRow k_row[] = {
    {"walkcf.1", &g_walkcf_on, WCF_LISTC, NULL, 0},
    {"tails_once", &g_tails_once, 1, NULL, 2}, /* read at the load of a context: no door */
    {"walkcf.4", &g_walkcf_on, WCF_WALK, NULL, 0},
    {"njdraw.1", &g_nj_draw, NJD_TXRAM, NULL, 0},
    {"njdraw.2", &g_nj_draw, NJD_CWRUN, NULL, 0},
    {"routines.32768", &g_routines, RTN_LIGHTS, NULL, 0}, /* doors: gn_lights_..._door */
    {"trifar", &g_trifar_on, 1, NULL, 1},
    {"onepass.1", &g_onepass, ONEPASS_NORMALS, NULL, 0},
    {"onepass.2", &g_onepass, ONEPASS_CONTEXT, NULL, 0},
    {"routines.1", &g_routines, RTN_TREE, NULL, 0},
    {"routines.2", &g_routines, RTN_PATH, NULL, 0}, /* a door: game_native.c gn_path_door */
    {"objfar", &g_objfar_on, 1, NULL, 1}, /* doors: the natives themselves (objfar.c of_walk) */
    {"routines.8", &g_routines, RTN_RANGE, NULL, 0}, /* doors: gn_range_door, gn_range_in_door */
    {"stripjob", &g_ta_stripjob, 1, NULL, 0},
    {"routines.16384", &g_routines, RTN_PIECES, NULL, 0}, /* a door: gn_pieces_door */
    {"trails", &g_trails, TRL_BUILT, NULL, 0}, /* doors: the natives themselves (trails.c TR_ASK) */
    {"unseen", &g_unseen_on, 1, &g_offscreen, 2}, /* read at every model outside the picture: no door */
    {"onepass.4", &g_onepass, ONEPASS_SETS, NULL, 0},
    {"onepass.8", &g_onepass, ONEPASS_MODEL, NULL, 0},
    {"onepass.16", &g_onepass, ONEPASS_ARCS, NULL, 0},
    {"leaves", &g_mx_leaf, ML_BUILT, NULL, 0}, /* doors: matrix_native.c k_mx_door */
    {"water", &g_water, WA_ALL, NULL, 2}, /* doors: the natives themselves (water.c WA_DOOR) */
    {"njclip.2", &g_nj_clip, NJC_CUT, NULL, 0},
    {"njclip.4", &g_nj_clip, NJC_WALK, NULL, 0},
    {"hidden_draw", &g_hidden_on, 1, NULL, 2}, /* read at every push and determinant: no door */
    {"stripidx", &g_ta_stripidx, 1, NULL, 0},
    {"routines.1024", &g_routines, RTN_PAIRS, NULL, 0}, /* a door: gn_pairs_door (no row for 2048: it answers a few calls a day) */
    {"routines.768", &g_routines, RTN_HEAD | RTN_HCOPY, NULL, 0}, /* one row for both; doors: gn_head_door, gn_hcopy_door */
    {"routines.12288", &g_routines, RTN_STATE | RTN_SPRITE, NULL, 0}, /* one row for both; doors: gn_state_door, gn_sprite_door */
    {"whole", &g_whole_on, 1, (const int *)&g_whole_row_count, 0}, /* doors: the rows themselves (whole.h WHOLE_ROW) */
    {"offscreen", &g_offscreen, NJO_BUILT, NULL, 0},
    {"njdraw.8", &g_nj_draw, NJD_ONCE, NULL, 0},
};
#define ROWS (sizeof k_row / sizeof k_row[0])
_Static_assert(ROWS <= 32, "one bit of the column mix a row");

static int g_what;                               /* what is mixed (keymix.h KEYMIX_*), 0 before the start */
static u32 g_mask;                               /* the rows mixed */
static u32 g_n;                                  /* the number of the next picture */
static void (*g_next)(const PvrFrame *frame);    /* the platform's hook */
static int g_extra_on;                           /* the extra work (extrawork.h) is mixed too */
static u32 g_extra;                              /* its kind for the picture being drawn: that picture's job does it */

/* The switches that give the render job other work, on another core beside the next picture (the log names them: the tool
 * says how much longer or shorter the job becomes, and what that costs the main core there, or saves it). */
static const int *const k_moves[] = {&g_ta_stripjob, &g_ta_stripidx, &g_offscreen, &g_unseen_on, &g_tails_once};
static int moves(const KeymixRow *r) {
    for (u32 i = 0; i < sizeof k_moves / sizeof k_moves[0]; i++)
        if (r->var == k_moves[i]) return 1;
    return 0;
}

static int row_on(const KeymixRow *r) { return (*r->var & r->bits) == r->bits; }

static void keymix_set(u32 word) {
    for (u32 i = 0; i < ROWS; i++) {
        if (!(g_mask >> i & 1u)) continue;
        int *const v = k_row[i].var;
        *v = word >> i & 1u ? *v | k_row[i].bits : *v & ~k_row[i].bits;
    }
}

/* STARTRENDER: the finished picture goes to the renderer first, then the switches of the next one are set. */
static void keymix_hook(const PvrFrame *frame) {
    if (g_next) g_next(frame);
    else if (g_ta_job_deferred) ta_frame_release(frame); /* no hook: ta.c would have released it */
    keymix_set(keymix_pattern(g_n));
    if (g_extra_on) g_extra = extrawork_pattern(g_n); /* read at the next STARTRENDER, when this picture's job is posted */
    g_n++;
}

int keymix_start(int what) {
    if (g_what) return __builtin_popcount(g_mask) + g_extra_on;
    RecompFront none; /* no entry has this PC: the lookups' first call makes the samples (and, on the PC, reads the SA_ keys) */
    native_lookup(0x8C037202u, &none);
    game_native_lookup(0x8C037202u, &none);
    game_native2_lookup(0x8C037202u, &none);
    trails_lookup(0x8C037202u, &none);
    for (u32 i = 0; i < ROWS; i++)
        if (row_on(&k_row[i]) && (!k_row[i].need || *k_row[i].need > 0)) g_mask |= 1u << i;
    if (!(what & KEYMIX_SWITCHES)) g_mask = 0;
    g_extra_on = what & KEYMIX_EXTRA && extrawork_ready();
    if (!g_mask && !g_extra_on) return 0;
    g_what = what;
    g_next = g_pvr_render_hook;
    g_pvr_render_hook = keymix_hook;
    return __builtin_popcount(g_mask) + g_extra_on;
}

u32 keymix_word(void) {
    u32 w = 0;
    for (u32 i = 0; i < ROWS; i++)
        if (g_mask >> i & 1u && row_on(&k_row[i])) w |= 1u << i;
    return w;
}

u32 keymix_mask(void) { return g_mask; }

u32 keymix_extra(void) { return g_extra; }

int keymix_counts(void) {
    int most = 0;
    for (u32 i = 0; i < ROWS; i++)
        if (g_mask >> i & 1u && k_row[i].counts > most) most = k_row[i].counts;
    return most;
}

/* appends to line[size] at n; returns the new length (never past size - 1) */
static int put(char *line, int size, int n, const char *a, const char *b) {
    const int k = n < size ? snprintf(line + n, (size_t)(size - n), "%s%s", a, b) : 0;
    return n + k < size ? n + k : size - 1;
}

int keymix_say(int which, char *line, int size) {
    int n = 0;
    line[0] = 0;
    if (which >= KEYMIX_LINES - EXTRAWORK_LINES)
        return g_what & KEYMIX_EXTRA ? extrawork_say(which - (KEYMIX_LINES - EXTRAWORK_LINES), line, size) : 0;
    if (!(g_what & KEYMIX_SWITCHES)) return 0;
    if (which == 0) n = snprintf(line, (size_t)size, "keymix: pattern %d mask %X rows", KEYMIX_PATTERN, (unsigned)g_mask);
    for (u32 i = 0; i < ROWS; i++) {
        const KeymixRow *const r = &k_row[i];
        const int mixed = g_mask >> i & 1u;
        if (which == 0 && mixed) {
            char bit[16];
            snprintf(bit, sizeof bit, " %X ", (unsigned)(1u << i));
            n = put(line, size, n, bit, r->name);
        } else if (which == 1 && !mixed) {
            n = put(line, size, n, n ? ", " : "keymix: left out: ", r->name);
            n = put(line, size, n, row_on(r) ? " (what it needs is not there)" : " (off at the start)", "");
        } else if (which == 2 && mixed && r->counts)
            n = put(line, size, n, n ? ", " : "keymix: other instruction counts: ", r->name);
        else if (which == 3 && mixed && moves(r))
            n = put(line, size, n, n ? ", " : "keymix: done by another core beside the next picture: ", r->name);
    }
    return n;
}

/* A door's other side: as idle_skip.c is_wrap runs the block behind a head. */
void keymix_behind(Sh4 *c) {
    static struct { RecompFront real; u32 gen; } behind[KEYMIX_PLACES];
    const u32 k = keymix_place(c->pc);
    RecompFront *const real = &behind[k].real;
    if (real->pc != c->pc || behind[k].gen != c->code_gen) {
        recomp_lookup_behind(c->pc, real);
        behind[k].gen = c->code_gen;
    }
    if (real->n <= c->slice_left) { RecompFn f = real->fn; WH_SET(c, WH_GET(real)); RECOMP_MUSTTAIL return f(c); }
    const RecompFront *fit = recomp_lookup_fit(c->pc, c->slice_left);
    if (fit) { RecompFn f = fit->fn; WH_SET(c, WH_GET(fit)); RECOMP_MUSTTAIL return f(c); }
    WH_SET(c, WH_INT);
    sh4_step1(c);
}

#ifndef __3DS__
void keymix_flip(u32 row) {
    u32 k = 0;
    for (u32 i = 0; i < ROWS; i++)
        if (g_mask >> i & 1u && k++ == row) *k_row[i].var ^= k_row[i].bits;
}
u32 keymix_pictures(void) { return g_n; }
#endif
#endif /* KEYMIX_BUILT */

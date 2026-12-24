/* The 60 fps option: the game's (2,2) cadence turned into (1,1) at game-frame boundaries (fps60.h). */
#include "core/game/fps60.h"
#include "core/game/sawarp.h" /* sa_write, sa_rd* */
#include "core/sh4.h"    /* g_cpu */

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* The main loop's frame wait (0x8C051790, called from 0x8C05399A): spin while C > 0 at
 * 0x8C051794-0x8C051798, then C = P and the frame's render; the next GameFrame runs N steps. */
#define WAIT_LO 0x8C051794u
#define WAIT_HI 0x8C05179Au
#define WAIT_PR 0x8C05399Eu /* return address of the main loop's jsr */
/* At 60 pictures the frame wait's spin is usually passed at once (the vsync came during the step):
 * the SH-4 idles instead in the render wait the frame wait calls after setting C = P (0x8C641E40,
 * called from 0x8C0517DE: its loop 0x8C641F98-0x8C641FBF waits for the previous picture's render;
 * the saved PR at @(8,r15) is 0x8C0517E2). */
#define RWAIT_LO 0x8C641F98u
#define RWAIT_HI 0x8C641FC0u
#define RWAIT_RET 0x8C0517E2u

/* PAL v1.003 code this depends on (FNV-1a of the bytes): SetFrameRate, SetFramePeriod, the frame
 * wait and the step wait (0x8C051760-0x8C05180F); GameFrame's loop (0x8C04E95A-0x8C04EA49); the
 * main loop around the frame-wait call (0x8C053990-0x8C05399F); the render wait (0x8C641E40-
 * 0x8C641FBF). Another version or a mod that changed them: no 60 fps (logged). */
static const struct { u32 a, n, fnv; } k_code[] = {
    {0x8C051760u, 0xB0u, 0xB6DD233Bu},
    {0x8C04E95Au, 0xF0u, 0x14C63E82u},
    {0x8C053990u, 0x10u, 0xAAEAF429u},
    {0x8C641E40u, 0x180u, 0x2372F15Bu},
};

/* The effect fixes (fps60.h): code patches in guest RAM while the converted cadence runs. A site
 * is code that updates something the picture shows once per game frame (inside the draw gate,
 * i == 0, or in per-frame code outside the steps), which at 60 pictures would run twice as fast,
 * or something drawn only when i is not 0, which at 60 pictures would never be drawn.
 * Four kinds of patch, all the same size as what they replace:
 *   - the gate's `mov.l @rX,rY` (rX = &i) becomes `mov.l @(4,rX),rY`, a load of the parity word
 *     (the word after i), so the update runs every other step; no literal-pool word that other
 *     gates share is touched; where the gated block also draws, its branch moves so the drawing
 *     still runs every step;
 *   - an angle step `mov #4,rN; shll8 rN` (0x400 a frame) becomes `mov #2,rN` (0x200 at 60);
 *   - where the turn and the drawing share one test, the turn's store becomes a nop and a stub call
 *     right after it goes to a few instructions in the unused RAM after the parity word
 *     (0x8C754E10-0x8C754E2F, no guest access in 155,000 interpreted fields) that redo the turn on
 *     even parity and return what the stub returned (the cave stays written once used: in_cave);
 *   - a draw gated on i != 0: its `tst rN,rN` becomes `clrt`, so it draws every step.
 * Code [a, a+n) must hash to fnv (patch bytes at their old values) before a site is patched or
 * restored: an overlay that is not loaded, a mod or another version is left alone. A patched
 * instruction makes the blocks holding it fail their hash check, so those few instructions run in
 * the interpreter (the same result in every engine). */
typedef struct Fps60Patch { u32 a, size, old, new_; } Fps60Patch; /* size 2 (an instruction) or 4 */
typedef struct Fps60Site {
    const char *what;
    u32 a, n, fnv;
    Fps60Patch p[12];
} Fps60Site;
#define CAVE 0x8C754E10u
/* the gate-load patch of the per-stage copies of one object (the same code in four stage overlays) */
#define TIMER_OBJ(name, start, len, fnv) {name, (start), (len), (fnv), {{(start) + 2u, 2u, 0x6232u, 0x5231u}}}
static const Fps60Site k_sites[] = {
    /* 1ST_READ 8C061300: an object type of Station Square and the Chao Gardens (also met in other
     * stages) whose gated block turns it (+728 BAMS a frame at +4 of its work, then sin/cos) and
     * draws it (bsr 8C0613BC at 8C0613A0, its own gate on the same literal): the turn tests the
     * parity, the branch at 8C061356 goes to the draw call instead of past it */
    {"turning object 8C061300", 0x8C061300u, 0xBCu, 0x5B280886u,
     {{0x8C061352u, 2u, 0x6212u, 0x5211u}, {0x8C061356u, 2u, 0x8B25u, 0x8B23u}}},
    /* 1ST_READ 8C014B94: the display of an object that follows every character (a pulse: +0x400 a
     * frame at +6 of its work, then sin) */
    {"character pulse 8C014B94", 0x8C014B94u, 0xA2u, 0x90F5BEFBu, {{0x8C014BA8u, 2u, 0xE304u, 0xE302u}}},
    /* 1ST_READ 8C08A320, the HUD (per frame): the ring counter's pulse at 0 rings, 0x8C7996EC += 0x400 */
    {"HUD 0-ring pulse 8C08A356", 0x8C08A320u, 0x54u, 0x995CFA26u, {{0x8C08A356u, 2u, 0xE304u, 0xE302u}}},
    /* 1ST_READ 8C081720 and 8C081912, Tails' race displays (the race bar and the racers' heads, from
     * MILESRACE.PVM): drawn only when i is NOT 0 (on step 1 of (2,2)), so at (1,1) never. The gate's
     * `tst rN,rN` becomes `clrt`: drawn every step (pure draws: only the sprite record is written) */
    {"race bar 8C081720", 0x8C081720u, 0xE8u, 0xFB5000EBu, {{0x8C08173Eu, 2u, 0x2118u, 0x0008u}}},
    {"race heads 8C081912", 0x8C081912u, 0x8Au, 0x3525CE09u, {{0x8C081924u, 2u, 0x2338u, 0x0008u}}},
    /* an object's gated logic in four stages (no drawing in it): a frame timer at +6 of its work and
     * what it starts after 20 frames; the whole body tests the parity (`cmp/pl` gate) */
    TIMER_OBJ("timer object, Emerald Coast (STG01 0C90BF80)", 0x8C90BF80u, 0x262u, 0x9A3EED40u),
    TIMER_OBJ("timer object, Speed Highway (STG04 0C90F7F4)", 0x8C90F7F4u, 0x256u, 0xFBDB12A0u),
    TIMER_OBJ("timer object, Lost World (STG07 0C9009A0)", 0x8C9009A0u, 0x262u, 0x4021A98Au),
    TIMER_OBJ("timer object, Casinopolis (STG09 0C91A440)", 0x8C91A440u, 0x262u, 0x150D6213u),
    /* STG02 (Windy Valley) 0C90A230: a turning piece's main routine turns it (+8 += +44, floats) and
     * calls its display only when IsVisible (0x8C038D00, i-gated) says so: the store at 0C90A28C
     * becomes a nop, the stub call right after (jsr via the literal 0C90A2FC, 8C042DC4: returns 0)
     * goes to the cave, which redoes the turn on even parity */
    {"Windy Valley turning piece (STG02 0C90A230)", 0x8C90A230u, 0xF8u, 0xB3959D2Cu,
     {{CAVE + 0x00u, 4u, 0u, 0x6112D106u},   /* mov.l @(PAR),r1; mov.l @r1,r1 */
      {CAVE + 0x04u, 4u, 0u, 0x8B072118u},   /* tst r1,r1; bf ret */
      {CAVE + 0x08u, 4u, 0u, 0x31ECE12Cu},   /* mov #44,r1; add r14,r1 */
      {CAVE + 0x0Cu, 4u, 0u, 0xF318E008u},   /* mov #8,r0; fmov.s @r1,fr3 */
      {CAVE + 0x10u, 4u, 0u, 0xF230F2E6u},   /* fmov.s @(r0,r14),fr2; fadd fr3,fr2 */
      {CAVE + 0x14u, 4u, 0u, 0x0009FE27u},   /* fmov.s fr2,@(r0,r14); nop */
      {CAVE + 0x18u, 4u, 0u, 0xE000000Bu},   /* ret: rts; mov #0,r0 */
      {CAVE + 0x1Cu, 4u, 0u, FPS60_PARITY_ADDR}, /* PAR */
      {0x8C90A2FCu, 4u, 0x8C042DC4u, CAVE},  /* the stub's literal */
      {0x8C90A28Cu, 2u, 0xFE27u, 0x0009u}}}, /* the turn's store */
    /* 1ST_READ, three effect objects met in Amy's story whose main routine updates their look in the
     * gate and then draws (the gated block ends in the draw call): the gate tests the parity, and its
     * branch goes to the draw call instead of past it.
     * 8C10691E (display 8C1068CC) and 8C106A46 (display 8C106978): a sprite that follows its parent for
     * 60 frames, a 3-frame animation (+8 of its work, counted 0, 1, 2 once a frame) */
    {"Amy effect 8C10691E", 0x8C1068CCu, 0xACu, 0x413AA084u,
     {{0x8C106958u, 2u, 0x6322u, 0x5321u}, {0x8C10695Cu, 2u, 0x8B0Au, 0x8B08u}}},
    {"Amy effect 8C106A46", 0x8C106978u, 0x106u, 0x7E2F6D76u,
     {{0x8C106A5Eu, 2u, 0x6322u, 0x5321u}, {0x8C106A62u, 2u, 0x8B0Au, 0x8B08u}}},
    /* 8C106B0A (display 8C106A7E): a model alive 35 frames that turns (+0x1000 BAMS a frame at +24) and
     * blinks (its texture 21 or 22 by a frame counter at +3) */
    {"Amy effect 8C106B0A", 0x8C106B0Au, 0x122u, 0x5B11113Du,
     {{0x8C106B7Cu, 2u, 0x6322u, 0x5321u}, {0x8C106B80u, 2u, 0x8B54u, 0x8B52u}}},
    /* 1ST_READ, gated blocks with no drawing in them (drawn elsewhere every step): the gate tests the parity.
     * 8C0B3A5A: an object attached to the player ("player" in its error text) whose gated block steps a
     * chain of points (position += velocity, damped) and counts at +6 of its work; its display 8C0B3E6C
     * runs before the gate. Met in every session. */
    {"player chain object 8C0B3A5A", 0x8C0B3B96u, 0x42u, 0x88EC2F8Bu, {{0x8C0B3BBCu, 2u, 0x6232u, 0x5231u}}},
    /* 8C061560: a fade (a countdown at +8 and a grey level at +4 of its work, 1/6 a frame, written into a
     * material colour); met in Tails' and Knuckles' sessions */
    {"fade 8C061560", 0x8C061560u, 0x8Cu, 0x0265AB4Fu, {{0x8C061562u, 2u, 0x6322u, 0x5321u}}},
    {NULL, 0, 0, 0, {{0, 0, 0, 0}}} /* end */
};

int g_fps60_on, g_fps60_lines;
static int g_mode, g_want = 1;
static u32 g_from;
enum { CUR_GAME, CUR_OURS60, CUR_OURS30 };
static int g_cur = CUR_GAME;
static int g_pending; /* 0, 60 or 30: a switch waits for the frame wait */
static u32 g_field, g_parity;
static Fps60Stats g_st;
static void (*g_logfn)(const char *line);

static void out(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void out(const char *fmt, ...) {
    char b[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (g_logfn) g_logfn(b);
    else dc_log("%s\n", b);
}

void fps60_set_log(void (*fn)(const char *line)) { g_logfn = fn; }
const Fps60Stats *fps60_stats(void) { return &g_st; }
int fps60_mode(void) { return g_mode; }
int fps60_wanted(void) { return g_mode == FPS60_ON ? 1 : g_want; }

static u32 fnv_ram(u32 a, u32 n) {
    u32 h = 2166136261u;
    for (u32 i = 0; i < n; i++) h = (h ^ sa_rd8(a + i)) * 16777619u;
    return h;
}

int fps60_init(int mode, int video_hz, u32 from) {
    const char *why = "";
    int eff = mode;
    if (mode < 0 || mode > 2) { eff = 0; why = " (refused: fps60 must be 0, 1 or 2)"; }
    else if (mode && video_hz != 60) {
        eff = 0; /* the 50 Hz mode's make-up step (every 5th frame) is tied to N = 2 */
        why = " (refused: needs video=60; the 50 Hz mode adds a make-up step per 5 frames tied to N)";
    } else if (mode) {
        for (size_t k = 0; k < sizeof k_code / sizeof k_code[0]; k++)
            if (fnv_ram(k_code[k].a, k_code[k].n) != k_code[k].fnv) {
                eff = 0;
                why = " (refused: the game's frame-rate code differs from the European release's)";
                break;
            }
    }
    g_mode = eff;
    g_from = from;
    g_want = 1;
    g_cur = CUR_GAME;
    g_pending = 0;
    memset(&g_st, 0, sizeof g_st);
    g_fps60_on = eff != 0;
    g_fps60_lines = 0;
    out("fps60: mode %d video %d from %u effective %d%s", mode, video_hz, (unsigned)from, eff, why);
    return eff;
}

void fps60_want(u32 frame, int draw60) {
    draw60 = draw60 != 0;
    if (g_mode != FPS60_ADAPTIVE || draw60 == g_want) return;
    g_want = draw60;
    g_st.wants++;
    out("fps60: frame %u want %d", (unsigned)frame, draw60 ? 60 : 30);
}

/* Gameplay's game modes (SA_V_GAMEMODE): 4 action stage or boss, 5 adventure field, 9 trial. The game
 * sets (2,2) only there, and its own (1,1) only outside them (title and menus); SetFrameRate(1,1) writes
 * the same P and N as the converted cadence, so a (1,1) of ours found outside gameplay is the game's. */
static int in_gameplay(void) {
    u32 m = sa_rd32(SA_V_GAMEMODE);
    return m == 4 || m == 5 || m == 9;
}

int fps60_cadence(void) {
    if (!g_mode) return 0;
    u32 p = sa_rd32(FPS60_P_ADDR), n = sa_rd32(FPS60_N_ADDR);
    if (g_cur == CUR_OURS60 && p == 1 && n == 1) return in_gameplay() ? 2 : 0;
    return p == 2 && n == 2 ? 1 : 0;
}

/* ---- the effect fixes ---- */

static int npatch(const Fps60Site *s) {
    int k = 0;
    while (k < (int)(sizeof s->p / sizeof s->p[0]) && s->p[k].a) k++;
    return k;
}

/* the site's code hash with its patch bytes at their old values (the same patched or not) */
static u32 site_fnv(const Fps60Site *s) {
    int np = npatch(s);
    u32 h = 2166136261u;
    for (u32 i = 0; i < s->n; i++) {
        u32 a = s->a + i, v = sa_rd8(a);
        for (int k = 0; k < np; k++) {
            u32 d = (a - s->p[k].a) & 0x1FFFFFFFu; /* mirrors: compare without the region bits */
            if (d < s->p[k].size) v = (s->p[k].old >> (8 * d)) & 0xFFu;
        }
        h = (h ^ v) * 16777619u;
    }
    return h;
}

/* a patch in the cave (unused RAM after the parity word, not in any overlay): written with its site
 * and then left in place (unreachable once the site's own words are restored; restoring it would
 * need the site's overlay, which may have been replaced by then, leaving the site unpatchable) */
static int in_cave(const Fps60Patch *p) { return ((p->a - CAVE) & 0x1FFFFFFFu) < 0x20u; }

/* 1: every patch holds its new value (want 1) or its old one (want 0; a cave word: old or new) */
static int site_state(const Fps60Site *s, int want) {
    for (int k = 0; k < npatch(s); k++) {
        u32 v = sa_rd(s->p[k].a, (int)s->p[k].size);
        if (v == (want ? s->p[k].new_ : s->p[k].old)) continue;
        if (!want && in_cave(&s->p[k]) && v == s->p[k].new_) continue;
        return 0;
    }
    return 1;
}

static int g_fixes = 1;
void fps60_set_fixes(int on) { g_fixes = on != 0; }

/* At the switch to 60 and at every field start while it runs (an overlay loaded since: its sites
 * too). A site already patched is only counted; the code hash is computed only when its words are
 * the original ones (so the per-field cost is a few reads per site). */
static void sites_patch(void) {
    u32 n = 0, made = 0;
    for (const Fps60Site *s = g_fixes ? k_sites : k_sites + (sizeof k_sites / sizeof k_sites[0] - 1); s->what; s++) {
        if (site_state(s, 1)) { n++; continue; }
        if (!site_state(s, 0) || site_fnv(s) != s->fnv) continue;
        for (int k = 0; k < npatch(s); k++) sa_write(s->p[k].a, (int)s->p[k].size, s->p[k].new_);
        made++;
        n++;
        g_st.patched++;
    }
    if (made) out("fps60: field %u patch %u sites (%u in effect)", (unsigned)g_field, (unsigned)made, (unsigned)n);
}

static void sites_unpatch(void) {
    u32 made = 0;
    for (const Fps60Site *s = k_sites; s->what; s++) {
        if (!site_state(s, 1) || site_fnv(s) != s->fnv) continue;
        for (int k = 0; k < npatch(s); k++)
            if (!in_cave(&s->p[k])) sa_write(s->p[k].a, (int)s->p[k].size, s->p[k].old);
        made++;
        g_st.unpatched++;
    }
    if (made) out("fps60: field %u unpatch %u sites", (unsigned)g_field, (unsigned)made);
}

void fps60_sites_dump(void) {
    for (const Fps60Site *s = k_sites; s->what; s++)
        out("fps60: site %s fnv %08X (table %08X) %s", s->what, (unsigned)site_fnv(s), (unsigned)s->fnv,
            site_state(s, 1) ? "patched" : site_state(s, 0) ? "original" : "other code");
}

/* ---- the cadence ---- */

static void lines_update(void) {
    g_fps60_lines = g_pending != 0 || g_cur == CUR_OURS60;
}

void fps60_field_start(u32 field) {
    g_field = field;
    if (field < g_from) { g_fps60_lines = 0; return; }
    u32 p = sa_rd32(FPS60_P_ADDR), n = sa_rd32(FPS60_N_ADDR);
    int play = in_gameplay();
    /* the game set its own cadence (SetFrameRate) since our switch; or our (1,1) is outside gameplay
     * (the game's own (1,1) of the title and menus: the same values, in_gameplay) */
    int left = g_cur == CUR_OURS60 && p == 1 && n == 1 && !play;
    if ((g_cur == CUR_OURS60 && !(p == 1 && n == 1)) || (g_cur == CUR_OURS30 && !(p == 2 && n == 2)) || left) {
        char why[24] = "";
        if (left) snprintf(why, sizeof why, "; game mode %X", (unsigned)sa_rd32(SA_V_GAMEMODE));
        out("fps60: field %u cadence %u,%u set by the game (was ours: %s%s)", (unsigned)field, (unsigned)p, (unsigned)n,
            g_cur == CUR_OURS60 ? "1,1" : "2,2", why);
        if (g_cur == CUR_OURS60) sites_unpatch();
        g_cur = CUR_GAME;
        g_st.lost++;
    }
    g_pending = 0;
    if (fps60_wanted()) {
        if (p == 2 && n == 2 && play) g_pending = 60; /* the game's (2,2), or ours from an earlier fall-back */
    } else if (g_cur == CUR_OURS60) g_pending = 30;
    if (g_cur == CUR_OURS60) sites_patch(); /* an overlay loaded since: its sites too */
    lines_update();
}

static int in_frame_wait(void) { return g_cpu.pc >= WAIT_LO && g_cpu.pc < WAIT_HI && g_cpu.pr == WAIT_PR; }
static int in_render_wait(void) {
    return g_cpu.pc >= RWAIT_LO && g_cpu.pc < RWAIT_HI && sa_rd32(g_cpu.r[15] + 8u) == RWAIT_RET;
}

static void to30(u32 line, s32 c, const char *where) {
    sites_unpatch();
    sa_write(FPS60_P_ADDR, 4, 2);
    sa_write(FPS60_N_ADDR, 4, 2);
    g_cur = CUR_OURS30;
    g_st.to30++;
    out("fps60: field %u line %u cadence 2,2 from 1,1 c %d lv %u act %u mode %X%s", (unsigned)g_field, (unsigned)line, (int)c,
        (unsigned)sa_rd16(SA_V_LEVEL), (unsigned)sa_rd16(SA_V_ACT), (unsigned)sa_rd32(SA_V_GAMEMODE), where);
}

/* The switches (fps60.h). In the frame wait's spin (C > 0: the frame's steps have run, the next
 * frame starts at the vsync that makes C 0, then C = P): P and N change, C stays. Back to 30 at 60
 * pictures the spin is usually passed at once, so also in the render wait at the vsync line, just
 * before its interrupt: the frame wait has passed and set C = P = 1 and the frame's step (i = N = 1)
 * has run; the next step runs after this vsync. C = 3 there makes the (2,2) frame's step 0 run
 * after this vsync (C 2), step 1 after the next (C 1) and the frame end after the one after (C 0).
 * Either way no step is added or lost: (1,1) runs one step per vsync, (2,2) two per two vsyncs, and
 * a switch only moves a step by one vsync (checked line by line on the game's step total
 * 0x8C752B28 around both kinds of switch). */
void fps60_line(u32 line, u32 vbin) {
    if (g_pending && line == vbin && g_pending == 30 && g_cur == CUR_OURS60 && in_render_wait() &&
        sa_rd32(FPS60_P_ADDR) == 1 && sa_rd32(FPS60_N_ADDR) == 1 && sa_rd32(FPS60_C_ADDR) == 1 &&
        sa_rd32(FPS60_I_ADDR) == 1 && in_gameplay()) {
        to30(line, 1, " (render wait)");
        sa_write(FPS60_C_ADDR, 4, 3);
        g_pending = 0;
    }
    if (g_pending && in_frame_wait()) {
        u32 p = sa_rd32(FPS60_P_ADDR), n = sa_rd32(FPS60_N_ADDR);
        s32 c = (s32)sa_rd32(FPS60_C_ADDR);
        if (g_pending == 60 && p == 2 && n == 2 && in_gameplay()) {
            sa_write(FPS60_P_ADDR, 4, 1);
            sa_write(FPS60_N_ADDR, 4, 1);
            g_cur = CUR_OURS60;
            g_parity = 1; /* the vsync that starts the first frame makes it 0: that step runs the gated updates */
            sa_write(FPS60_PARITY_ADDR, 4, g_parity);
            g_st.to60++;
            out("fps60: field %u line %u cadence 1,1 from 2,2 c %d lv %u act %u mode %X", (unsigned)g_field, (unsigned)line,
                (int)c, (unsigned)sa_rd16(SA_V_LEVEL), (unsigned)sa_rd16(SA_V_ACT), (unsigned)sa_rd32(SA_V_GAMEMODE));
            sites_patch();
        } else if (g_pending == 30 && g_cur == CUR_OURS60 && p == 1 && n == 1 && in_gameplay()) {
            to30(line, c, "");
        }
        g_pending = 0;
    }
    /* the parity flips just before each vsync interrupt: between the steps when the game keeps up */
    if (line == vbin && g_cur == CUR_OURS60) {
        g_parity ^= 1u;
        sa_write(FPS60_PARITY_ADDR, 4, g_parity);
        g_st.field_toggles++;
    }
    lines_update();
}

/* ---- the adaptive policy (platform side) ---- */

u32 fps60_scene(void) { return (u32)(sa_rd16(SA_V_LEVEL) & 0xFFu) << 8 | (sa_rd16(SA_V_ACT) & 0xFFu); }

void fps60_policy_init(Fps60Policy *p) {
    memset(p, 0, sizeof *p);
    p->want = 1; /* the game's first gameplay comes after FPS60_AWAY fields of boot and menus: 30 by then */
    p->why = "start";
    p->last_cad = -1;
    p->si = -1;
}

double fps60_policy_lag(const Fps60Policy *p) { return p->t - p->next; }

#define HOLD_GOOD 60u   /* after a try that held 60 for FPS60_GOOD fields */
#define HOLD_FAIL 120u  /* after the first failed try (doubling) */
#define HOLD_MAX 1800u
#define FPS60_GOOD 120u /* 2 s of steady fields at 60: the try worked (it ended because the scene got heavier) */
#define NEED30 8u       /* drawn and undrawn fields measured at 30 before a prediction */

static int have30(const Fps60Policy *p) { return p->nd30 >= NEED30 && p->nu30 >= NEED30; }
double fps60_policy_base30(const Fps60Policy *p) { return have30(p) ? 0.5 * (p->d30 + p->u30) : 0.0; }
double fps60_policy_ratio(const Fps60Policy *p) {
    return p->si >= 0 && p->sc[p->si].ratio > 0.0 ? p->sc[p->si].ratio : FPS60_RATIO0;
}

/* a mean of the first nmax samples, then an EMA of 1/nmax (n: the samples so far, this one included) */
static double avg_in(double m, u32 n, double x, u32 nmax) { return m + (x - m) / (double)(n < nmax ? n : nmax); }

/* A sample of the scene's ratio: the first steady fields of a try (up to FPS60_TRY_N, not the field that made
 * it fall back) over the 30 work just before it, the same moment of the game. (The 60 work before a fall-back
 * over the 30 work after it is no sample: a fall-back comes when the scene gets heavier, so the 30 work after
 * it is too high.) Conservative: a higher sample is taken at once (up to +0.2 a try: one odd try does not shut
 * a scene out), a lower one halfway (a scene's first one halfway from the default), so a wrong prediction is
 * not repeated. */
static void ratio_learn(Fps60Scene *s, double r) {
    r = r < FPS60_RATIO_MIN ? FPS60_RATIO_MIN : r > 2.0 ? 2.0 : r;
    double old = s->ratio > 0.0 ? s->ratio : FPS60_RATIO0;
    s->ratio = r >= old ? (r > old + 0.2 ? old + 0.2 : r) : 0.5 * (old + r);
}

static int scene_slot(Fps60Policy *p, u32 scene) {
    u32 key = scene + 1u;
    int lru = 0;
    for (int i = 0; i < FPS60_SCENES; i++) {
        if (p->sc[i].key == key) return i;
        if (p->sc[i].used < p->sc[lru].used || (p->sc[lru].key && !p->sc[i].key)) lru = i;
    }
    memset(&p->sc[lru], 0, sizeof p->sc[lru]);
    p->sc[lru].key = key;
    return lru;
}

static void go30(Fps60Policy *p, const char *why) {
    p->want = 0;
    p->why = why;
    p->at30 = 0;
    p->nd30 = p->nu30 = 0; /* the prediction uses 30 work measured after this */
    p->n60 = 0;
    p->try_n = 0;
}

int fps60_policy_field(Fps60Policy *p, int cadence, int rendered, double w, double field, u32 scene) {
    p->n++;
    /* the virtual limiter, as the 3DS loop's: the field's slot, a resync past 4 fields behind */
    int resync = 0;
    p->t += w;
    if (p->next <= 0.0 && p->t <= w) p->next = p->t;
    else if (p->t > p->next + 4.0 * field) { p->next = p->t; resync = 1; }
    else p->next += field;
    double lag = p->t - p->next;
    if (p->t < p->next) p->t = p->next;
    /* the scene's memory */
    if (p->si < 0 || scene != p->scene) {
        p->scene = scene;
        p->si = scene_slot(p, scene);
        p->settle = FPS60_SETTLE;
        p->nd30 = p->nu30 = 0;
        p->n60 = 0;
        p->try_n = 0;
        p->try_sum = 0.0;
        p->base_up = 0.0; /* a try that began in the scene before teaches this one nothing */
    }
    Fps60Scene *s = &p->sc[p->si];
    s->used = p->n;
    /* Only steady gameplay teaches or triggers anything: not the fields just after a cadence change the game
     * made, a scene change or a resync (a load stall), nor a converted field without a picture (loading).
     * Such a field's lag is forgotten (it does not come from drawing 60 pictures). Our own switches keep the
     * lag; their first 2 fields teach nothing. */
    int ours = (p->last_cad == 1 && cadence == 2) || (p->last_cad == 2 && cadence == 1);
    if ((cadence != p->last_cad && !ours) || resync) p->settle = FPS60_SETTLE;
    if (ours) p->short_settle = 2;
    p->last_cad = cadence;
    int steady = cadence != 0 && p->settle == 0 && !(cadence == 2 && !rendered);
    int learn = steady && p->short_settle == 0;
    if (p->settle) p->settle--;
    if (p->short_settle) p->short_settle--;
    if (!steady) {
        p->next = p->t;
        lag = 0.0;
    }
    if (cadence == 0) { if (p->away < 0xFFFFu) p->away++; }
    else p->away = 0;
    /* the costs */
    double c60_before = p->c60;
    int sampled = 0; /* this field went into the try's sample */
    if (cadence == 1 && learn) { /* an undrawn field counts only as the second of a game frame (not a load) */
        if (rendered) p->d30 = avg_in(p->d30, ++p->nd30, w, 10);
        else if (p->drawn_before) p->u30 = avg_in(p->u30, ++p->nu30, w, 10);
    } else if (cadence == 2 && learn) {
        p->c60 = avg_in(p->c60, ++p->n60, w, 5);
        if (p->try_n < FPS60_TRY_N) {
            p->try_sum += w;
            sampled = 1;
            p->try_n++;
        }
    }
    p->drawn_before = cadence == 1 && learn && rendered;
    double b30 = fps60_policy_base30(p);
    if (p->want) {
        if (p->away >= FPS60_AWAY) go30(p, "left gameplay");
        else if (cadence == 2 && steady) {
            const char *down = NULL;
            /* the lag may pass a field only for a lone spike (the work before this field fits; the first
             * field of a try has nothing before it) */
            double ref = p->n60 > 1 ? c60_before : p->c60;
            if (lag > (p->n60 && ref > 0.95 * field ? 1.0 : 1.5) * field) down = "lag";
            else if (p->n60 >= 6 && c60_before > 1.02 * field && p->c60 > 1.02 * field && lag > 0.3 * field) down = "cost";
            if (down) {
                double c = p->n60 ? c60_before : w;
                if (sampled) { p->try_sum -= w; p->try_n--; } /* the sample without the field that made it go down */
                if (p->try_n >= 3 && p->try_n < FPS60_TRY_N && p->base_up > 0.0) ratio_learn(s, p->try_sum / p->try_n / p->base_up);
                /* The try worked when it held 60 for 2 s: the scene got heavier since (short hold). It failed when
                 * it fell back within half a second or its first fields were already over the budget (the
                 * prediction was wrong: the hold doubles). In between the hold stays. */
                if (p->n60 >= FPS60_GOOD) s->hold = HOLD_GOOD;
                else if (p->n60 < 30u || (p->try_n && p->try_sum / p->try_n > field)) {
                    s->hold = s->hold < HOLD_FAIL ? HOLD_FAIL : s->hold * 2u > HOLD_MAX ? HOLD_MAX : s->hold * 2u;
                    s->fails++;
                    p->fails++;
                } else if (s->hold < HOLD_FAIL) s->hold = HOLD_FAIL;
                go30(p, down);
                p->c60_down = c > 0.0 ? c : w;
                p->downs++;
            } else if (sampled && p->try_n == FPS60_TRY_N && p->base_up > 0.0)
                ratio_learn(s, p->try_sum / p->try_n / p->base_up); /* the try's sample is complete */
        }
    } else if (cadence == 1 && steady) {
        p->at30++;
        u32 hold = s->hold > FPS60_AWAY ? s->hold : FPS60_AWAY;
        if (b30 > 0.0 && p->at30 >= hold && lag <= 0.25 * field) {
            p->pred = fps60_policy_ratio(p) * b30;
            /* a scene without a ratio yet is tried once the default prediction fits a whole field (a probe:
             * it learns the ratio; failing costs less than a field of lag) */
            if (p->pred <= (s->ratio > 0.0 ? FPS60_UP_MARGIN : FPS60_PROBE_MARGIN) * field) {
                p->want = 1;
                p->why = "predicted";
                p->base_up = b30;
                p->c60 = 0.0;
                p->n60 = 0;
                p->try_sum = 0.0;
                p->try_n = 0;
                s->tries++;
                p->ups++;
            }
        }
    }
    return p->want;
}

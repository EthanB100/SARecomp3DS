/* Host runner: the Perfect Chaos bot (SA_CHAOS7=1), research and tests only: no app has it.
 *
 * It plays the last fight (level 19, act 0, Super Sonic) with the pad alone, so that the fight can be recorded
 * (SA_FRAMELOG) and replayed by any runner of the same engine and by the hardware test. A plain warp as Sonic leads
 * there, by the two scenes before it:
 *   SA_RTC_BASE=2400000000 SA_PRESS_START40=1 SA_SKIP=1 SA_SKIP_AUTO=30 SA_WARP_LIVES=0 SA_WARP_UPGRADES=2
 *   SA_WARP_SCRIPT="1250:warp 19,0" SA_CHAOS7=1 SA_CHAOS7_RINGS=20
 * The fight has two halves of three blows. The way to each blow is one of three stretches of the flooded city, in
 * turn; it ends when Sonic reaches the boss, and counts as a blow only if he is fast then (about 8 units a field).
 *
 *   SA_CHAOS7=1        the bot drives the pad while the player has the control in the fight: along the stretch, in
 *                      high jumps (he gains speed in the air); a stretch that takes long is tried in other ways in
 *                      turn (aside after a hit, back for a new run)
 *   SA_CHAOS7_RINGS=N  rings under N are filled up to 50, as logged pokes ("chaos7:rings"), so a replay has them
 *                      too (0, the default: his rings run out as a player's do, and the fight starts again)
 *   SA_CHAOS7_LONG=N   the fields after which a stretch takes long (default 1500)
 *   SA_CHAOS7_LOG=N    two "chaos7:" lines every N fields: the boss's life and state, and the player (0: none)
 *
 * The inputs are a function of the game's memory and the field's number alone, so a run repeats itself. */
#include "core/hw/dc_hw.h"
#include "core/hw/mem.h"
#include "core/game/sa_vars.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CAM_POS 0x8C788904u /* f32[3] the camera, then f32[3] its view as a unit vector */
#define LEVEL_CHAOS7 19
#define FULL_RINGS 50
/* the boss program's words (B_CHAOS7.PRS, read from its code) */
#define HALF 0x8CA6C248u      /* u8 the fight's half (0, 1); u8 +2 the stretch (0 to 2) */
#define BOSS_BODY 0x8CA6C24Cu /* u32 his body's task: life f32 at +112 of the work at +44, 6 a half, 2 a blow */
#define BOSS_MAIN 0x8CA5EE94u /* u32 the fight's task: its state u8 at the work at +32 (7: the player runs, 9 to 14 a
                               * blow or a throw, 5 the next stretch, 20 to 22 the change of halves) */

typedef struct Pt { f32 x, z; } Pt;
/* the stretches, roughly: from the start to the first blow, on to the second, back to the third */
static const Pt LEG1[] = {{0, -700}, {-100, -3000}, {-100, -4500}, {50, -6200}, {50, -7300}, {0, -8400}, {50, -9400}};
static const Pt LEG2[] = {{850, -8700}, {1200, -8400}, {2200, -7600}, {2700, -7450}, {3700, -7550}, {4300, -7250},
                          {4700, -6850}, {4800, -5200}, {4700, -4000}, {4800, -3300}};
static const Pt LEG3[] = {{4800, -3400}, {4600, -3000}, {4550, -2200}, {4500, -1400}, {4350, -800}, {3900, -550},
                          {3000, -100}, {2400, -50}, {1500, -250}, {900, -150}, {0, 0}};
static const struct { const Pt *p; int n; } LEG[3] = {{LEG1, (int)(sizeof LEG1 / sizeof *LEG1)},
                                                      {LEG2, (int)(sizeof LEG2 / sizeof *LEG2)},
                                                      {LEG3, (int)(sizeof LEG3 / sizeof *LEG3)}};
enum { ASIDE, BACK, RUN, WAYS = 3 }; /* the ways to take a stretch that takes long, in turn */

#define JUMP 24       /* fields A is held: a high jump */
#define JUMP_EVERY 74 /* fields from one jump to the next at least */
#define TOP_SPEED 18.0f

static int g_on, g_log, g_rings, g_long = 1500;
static f32 g_px[32], g_pz[32]; /* the last 32 fields' places */
static int g_n;                /* fields of play in a row: a stretch */
static int g_ground, g_jump_from, g_held, g_aside_until, g_aside = 1, g_runs;

int chaos7bot_init(void) {
    const char *e = getenv("SA_CHAOS7");
    if (!e || !e[0] || e[0] == '0') return 0;
    g_on = 1;
    if ((e = getenv("SA_CHAOS7_LOG")) != NULL) g_log = atoi(e);
    if ((e = getenv("SA_CHAOS7_RINGS")) != NULL) g_rings = atoi(e);
    if ((e = getenv("SA_CHAOS7_LONG")) != NULL) g_long = atoi(e);
    printf("chaos7: the bot plays the last fight, rings %s\n", g_rings > 0 ? "filled up" : "as they come");
    return 1;
}

static f32 rdf(u32 a) { f32 v; u32 w = sa_rd32(a); memcpy(&v, &w, 4); return v; }

/* the player's object while he plays the fight, else 0 */
static u32 player(void) {
    if (sa_rd16(SA_V_LEVEL) != LEVEL_CHAOS7 || sa_rd16(SA_V_LSTATE) != 0xF || (s32)sa_rd32(SA_V_EVENT) >= 0) return 0;
    if (!sa_rd8(SA_V_CTRL) || !sa_rd8(SA_V_CTRL_P1)) return 0;
    const u32 p = sa_rd32(SA_V_PLAYER0);
    return (p & 0x1C000000u) == 0x0C000000u ? p : 0;
}

/* The point d units further along the course (d < 0: back) than the place on it nearest to (x, z), and the
 * course's direction there. */
static Pt along(f32 x, f32 z, f32 d, Pt *dir) {
    f32 best = 1e30f, bt = 0;
    int bl = 0, s = 0;
    for (int l = 0; l < 3; l++)
        for (int i = 0; i + 1 < LEG[l].n; i++) {
            const Pt a = LEG[l].p[i], b = LEG[l].p[i + 1];
            const f32 dx = b.x - a.x, dz = b.z - a.z;
            f32 t = ((x - a.x) * dx + (z - a.z) * dz) / (dx * dx + dz * dz);
            t = t < 0 ? 0 : t > 1 ? 1 : t;
            const f32 ex = a.x + t * dx - x, ez = a.z + t * dz - z, q = ex * ex + ez * ez;
            if (q < best) { best = q; bl = l; s = i; bt = t; }
        }
    const Pt *p = LEG[bl].p;
    for (;;) {
        const f32 dx = p[s + 1].x - p[s].x, dz = p[s + 1].z - p[s].z, len = sqrtf(dx * dx + dz * dz);
        const f32 at = bt * len + d;
        *dir = (Pt){dx / len, dz / len};
        if (at > len && s + 2 < LEG[bl].n) { d = at - len; bt = 0; s++; continue; }
        if (at < 0 && s > 0) { d = at; bt = 1; s--; continue; }
        const f32 t = at < 0 ? 0 : at > len ? 1 : at / len;
        return (Pt){p[s].x + t * dx, p[s].z + t * dz};
    }
}

void chaos7bot_input(int f, DcInput *in) {
    if (!g_on) return;
    const u32 p = player();
    if (g_log && f % g_log == 0 && sa_rd16(SA_V_LEVEL) == LEVEL_CHAOS7) { /* the boss: his life and his state */
        const u32 m = sa_rd32(BOSS_BODY), t = sa_rd32(BOSS_MAIN);
        if ((m & 0x1C000000u) == 0x0C000000u && (t & 0x1C000000u) == 0x0C000000u)
            printf("chaos7: field %d boss life %.1f state %u half %u stretch %u\n", f, rdf(sa_rd32(m + 44) + 112),
                   sa_rd8(sa_rd32(t + 32)), sa_rd8(HALF) + 1, sa_rd8(HALF + 2));
    }
    if (!p) { g_n = 0; return; }
    const f32 x = rdf(p + 32), y = rdf(p + 36), z = rdf(p + 40);
    const f32 ox = g_px[(g_n + 16) & 31], oz = g_pz[(g_n + 16) & 31];
    const f32 sp = g_n >= 16 ? sqrtf((x - ox) * (x - ox) + (z - oz) * (z - oz)) / 16 : 99; /* units a field */
    g_px[g_n & 31] = x; g_pz[g_n & 31] = z;
    if (!g_n) { g_jump_from = f; g_aside_until = g_held = 0; g_runs++; }
    const int late = g_n - g_long, way = late < 0 ? RUN : late / 420 % WAYS;
    g_n++;
    f32 d = 500, side = 0;
    if (way == BACK && late % 420 < 170) d = -500;
    if (way == ASIDE) {
        g_held = sp < 3 ? g_held + 1 : 0;
        if (g_held > 10 && f >= g_aside_until) { g_aside_until = f + 60; g_aside = -g_aside; } /* the other side each time */
        if (f < g_aside_until) side = (f32)(750 * g_aside);
    }
    Pt dir, a = along(x, z, d, &dir);
    const f32 dx = a.x - dir.z * side - x, dz = a.z + dir.x * side - z, dl = sqrtf(dx * dx + dz * dz);
    const f32 vx = rdf(CAM_POS + 12), vz = rdf(CAM_POS + 20), vl = sqrtf(vx * vx + vz * vz);
    if (dl > 1 && vl > 0.05f) { /* the stick is seen from the camera */
        in->joyx = (s8)lrintf(127 * (dz * vx - dx * vz) / (dl * vl));
        in->joyy = (s8)lrintf(-127 * (dx * vx + dz * vz) / (dl * vl));
    } else in->joyy = -127;
    g_ground = y < 1 && y > -1 ? g_ground + 1 : 0; /* on the water for so many fields: A in the air would brake him */
    if (sp < TOP_SPEED && g_ground > 4 && f - g_jump_from >= JUMP_EVERY) g_jump_from = f;
    if (f - g_jump_from < JUMP && g_n > JUMP) in->buttons |= DC_BTN_A;
    if (g_log && f % g_log == 0)
        printf("chaos7: field %d run %d at %d way %d xyz %.0f %.0f %.0f speed %.1f rings %d jx %d jy %d btn %04X\n", f,
               g_runs, g_n, way, x, y, z, sp, (s16)sa_rd16(SA_V_RINGS), in->joyx, in->joyy, in->buttons);
}

/* The boundary after a field: the rings' word to write (0: none); the caller makes and logs the write. */
int chaos7bot_rings(u32 *addr, u32 *val) {
    if (!g_on || g_rings <= 0 || !player()) return 0;
    const s16 r = (s16)sa_rd16(SA_V_RINGS);
    if (r <= 0 || r >= g_rings) return 0; /* 0: before the fight, or lost */
    *addr = SA_V_RINGS;
    *val = FULL_RINGS;
    return 1;
}

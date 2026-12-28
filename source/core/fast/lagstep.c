/* The lag step (lagstep.h; docs/design/lag-step.md). Fast runtime only. -DLAGSTEP_POLICY_ONLY compiles the policy
 * alone (no guest state). */
#include "core/fast/lagstep.h"
#ifndef LAGSTEP_POLICY_ONLY
#include "core/fast/fast.h"
#endif

#if !defined(LAGSTEP_POLICY_ONLY) && !FAST_RT
typedef int lagstep_unused_without_fast_rt; /* a build without the fast runtime */
#else

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#ifndef LAGSTEP_POLICY_ONLY
#include "core/hw/dc_hw.h"
#include "core/hw/mem.h"
#include "core/game/sa_vars.h"

int g_lag_on;
static int g_mode, g_want;
static int g_last_dec;   /* the previous decision (0 before the first lag picture) */
static int g_applied;    /* the step was applied in the picture now running */
static u32 g_want_field; /* mode 4: the one field the wish is for */
static LagStats g_st;
static void (*g_logfn)(const char *line);

void lagstep_set_log(void (*fn)(const char *line)) { g_logfn = fn; }

static void out(const char *fmt, ...) {
    char b[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (g_logfn) g_logfn(b);
    else dc_log("%s\n", b);
}

/* The code the step relies on, PAL v1.003 (1ST_READ: static from boot): GameFrame's check of the clock after body 1
 * (i == 1 ? elapsed() : skip; fcmp/gt; bt; add #1,r12, the extra body) and its call of the step wait
 * (step_wait(N + extra - i)) with their literal pool (1900.0, the clock read, the step wait, i and N), the twin's
 * (1850.0), the clock read elapsed() ((12,500,000 - TCNT1) x 0.0048), the step wait (spin while C > r4) and the pool
 * word naming C. Checked by an FNV-1a hash of those bytes (no game code here); another version or a mod: no lag step
 * (logged as "code other"). */
static const struct { u32 lo, hi; } k_code[] = {
    {0x8C04E9D2u, 0x8C04E9FEu}, {0x8C04EAD4u, 0x8C04EAF0u}, {0x8C04EAF8u, 0x8C04EAFCu}, {0x8C04EB0Cu, 0x8C04EB38u},
    {0x8C04EC60u, 0x8C04EC68u}, {0x8C06C0F2u, 0x8C06C0F6u}, {0x8C06C154u, 0x8C06C158u}, {0x8C06C16Cu, 0x8C06C174u},
    {0x8C0517F6u, 0x8C051800u}, {0x8C051884u, 0x8C051888u},
};
#define K_CODE_FNV 0xC392860Cu /* over the 158 bytes of the ranges above, in order */

static int code_ok(void) {
    u32 h = 0x811C9DC5u;
    for (size_t i = 0; i < sizeof k_code / sizeof k_code[0]; i++)
        for (u32 x = k_code[i].lo; x < k_code[i].hi; x++) h = (h ^ sa_rd8(x)) * 0x01000193u;
    return h == K_CODE_FNV;
}

int lagstep_init(int mode) {
    memset(&g_st, 0, sizeof g_st);
    g_want = 0;
    g_last_dec = 0;
    g_applied = 0;
    int ok = code_ok();
    g_mode = mode > LAG_OFF && mode < LAG_MODES && g_fast && ok ? mode : LAG_OFF;
    g_lag_on = g_mode != LAG_OFF;
    if (g_lag_on) fast_epoints_on(); /* the two E points become heads (no stop): lagstep_epoint sees them */
    if (mode || !ok)
        out("lag: mode %d effective %d code %s step %d%s", mode, g_mode, ok ? "ok" : "other", LAG_STEP,
            mode && !g_fast ? " (fast mode only)" : mode < LAG_OFF || mode >= LAG_MODES ? " (no such mode)" : "");
    return g_mode;
}

int lagstep_mode(void) { return g_mode; }
int lagstep_wanted(void) {
    if (g_mode == LAG_CLOCK && g_want_field < (u32)dc_stats()->frames) return 0; /* its field has passed: used or not, it is over */
    return g_mode == LAG_ALWAYS ? 1 : g_want;
}
const LagStats *lagstep_stats(void) { return &g_st; }

void lagstep_want(u32 frame, int on) {
    on = on != 0;
    if (g_mode == LAG_CLOCK) { /* for this field alone; the decision writes the line */
        g_want = on;
        g_want_field = frame;
        return;
    }
    if (g_mode < LAG_SELECTIVE || on == g_want) return;
    g_want = on;
    g_st.wants++;
    out("lag: frame %u want %d", (unsigned)frame, on);
}

/* gameplay's cadence in gameplay's game modes (4 action stage or boss, 5 adventure field, 9 trial) */
static int cadence_now(void) {
    u32 m = sa_rd32(SA_V_GAMEMODE);
    return sa_rd32(LAG_P_ADDR) == 2u && sa_rd32(LAG_N_ADDR) == 2u && (m == 4u || m == 5u || m == 9u);
}
int lagstep_cadence(void) { return g_lag_on && cadence_now(); }
int lagstep_gameplay(void) { return cadence_now(); }
/* places with a pace of their own, left to it (lagstep.h): 35 Twinkle Circuit, 36 and 37 Sky Chase, 39 to 41 the Chao
 * gardens, 42 the Chao races. 38 is Sand Hill, a stage like the others */
static int own_pace(u32 level) { return level >= 35u && level <= 42u && level != 38u; }
int lagstep_play(void) {
    return g_lag_on && cadence_now() && sa_rd16(SA_V_LSTATE) == 0xFu && sa_rd32(SA_V_EVENT) == 0xFFFFFFFFu &&
           !sa_rd32(SA_V_DEMO) && !own_pace(sa_rd16(SA_V_LEVEL)) && dc_stats()->field_cycles < DC_CPU_HZ / 55u;
}

void lagstep_epoint(Sh4 *c, u32 pc) {
    u32 o = pc & 0x1FFFFFFFu;
    if (o == (LAG_EP_FRAME & 0x1FFFFFFFu)) { /* the frame wait: the picture that ran has ended */
        if (g_applied) { /* no body 2 after the step (C = -1, the frame wait passes at once: 3 fields, 2 bodies) */
            g_st.missed++;
            if (g_st.missed <= 8u)
                out("lag: field %u line %u missed: the game ran 2 bodies in a lag picture (lv %u act %u)",
                    (unsigned)dc_stats()->frames, (unsigned)dc_fast_line(), (unsigned)sa_rd16(SA_V_LEVEL),
                    (unsigned)sa_rd16(SA_V_ACT));
        }
        g_applied = 0;
        return;
    }
    if (o != (LAG_EP_STEP & 0x1FFFFFFFu)) return;
    /* GameFrame's or the twin's call (return address after the jsr) with the wait's argument 1 */
    u32 ret = c->pr & 0x1FFFFFFFu;
    if ((ret != 0x0C04E9FEu && ret != 0x0C04EB38u) || c->r[4] != 1u) return;
    u32 i = sa_rd32(LAG_I_ADDR);
    if (i == 2u) { /* body 2's wait: the check fired (extra = 1) */
        if (g_applied) {
            /* nothing is written here: C = -1, this wait and the frame wait pass at once (the extra field is caught
             * up, as on a lagging Dreamcast). Counted whatever the game mode now says (it may have left gameplay's
             * cadence during body 1). */
            g_st.fired++;
            g_applied = 0;
        } else if (cadence_now()) g_st.natural++;
        return;
    }
    if (i != 1u || !(g_mode == LAG_CLOCK ? lagstep_play() : cadence_now())) return;
    /* the wait before body 1: the decision for this picture */
    int lag = g_mode == LAG_ALWAYS ? 1 : g_want;
    if (g_mode == LAG_CLOCK) {
        lag = g_want && g_want_field == (u32)dc_stats()->frames;
        g_want = 0; /* used up */
    }
    g_st.pictures++;
    if (lag) {
        /* the wait spins while C > -1: C 1 -> 0 (the vsync callback's zero branch: the sound server, the per-level
         * function) -> -1; the check then reads two fields of TMU1. r4 is not read after the spin before it is
         * written (lagstep.h) */
        c->r[4] = 0xFFFFFFFFu;
        g_st.steps++;
        if (ret == 0x0C04EB38u) g_st.twin++;
        g_applied = 1;
    }
    if (g_mode == LAG_CLOCK) {
        if (lag && !g_last_dec) g_st.runs++;
        g_last_dec = lag;
        if (lag)
            out("lag: third %u line %u total %u", (unsigned)dc_stats()->frames, (unsigned)dc_fast_line(),
                (unsigned)g_st.steps);
        return;
    }
    if (lag != g_last_dec) {
        g_last_dec = lag;
        if (lag) g_st.runs++;
        out("lag: field %u line %u %s total %u", (unsigned)dc_stats()->frames, (unsigned)dc_fast_line(),
            lag ? "on" : "off", (unsigned)g_st.steps);
    }
}

#endif /* !LAGSTEP_POLICY_ONLY */

/* ---- the policy (platform side; lagstep.h) ---- */

void lagstep_policy_init(LagPolicy *p, int mode) {
    memset(p, 0, sizeof *p);
    p->mode = mode;
    p->why = "start";
    p->ratio = LAG_RATIO;
    p->min = LAG_MIN;
    p->settle = LAG_SETTLE;
    p->scene = ~0u;
}

/* a load stall (a picture over 8 fields): the means are of another moment; the state keeps its age and its minimum
 * (a stall is no reason to switch sooner) */
static void forget(LagPolicy *p) {
    p->w2 = p->w3 = 0.0;
    p->n2 = p->n3 = 0;
    p->pics = p->persist = 0;
    p->settle = LAG_SETTLE;
}

/* a new scene, a time away from gameplay or the player's switch: the wish goes to 0 (the 2 bodies of the game), the
 * next state did not come from a change (no minimum), and the minimum is back to its base */
static void clear(LagPolicy *p, const char *why) {
    forget(p);
    p->fields = 0;
    p->changed = 0;
    p->min = LAG_MIN;
    if (p->want) {
        p->want = 0;
        p->why = why;
        p->clears++;
    }
}

int lagstep_policy_enable(LagPolicy *p, int on) {
    on = on != 0;
    if (p->off == !on) return 0;
    p->off = !on;
    clear(p, on ? "the option is on" : "the option is off");
    p->scene = ~0u; /* on: the next gameplay field starts as a new scene */
    p->away = 0;
    p->acc = 0.0;
    p->acc_fields = 0;
    return 1;
}

/* a mean of the first LAG_AVG samples, then an EMA of 1 / LAG_AVG */
static double avg_in(double m, u32 n, double x) { return m + (x - m) / (double)(n < LAG_AVG ? n : LAG_AVG); }

static void change(LagPolicy *p, int want, const char *why) {
    /* a change that undoes the previous one soon: the next state lasts longer; one after a long state: the base minimum
     * (the first change in a scene undoes nothing) */
    if (p->changed && p->fields < LAG_FLIP) {
        p->min = p->min * 2u > LAG_MIN_MAX ? LAG_MIN_MAX : p->min * 2u;
        p->flips++;
    } else if (p->fields >= LAG_GOOD) p->min = LAG_MIN;
    p->want = want;
    p->why = why;
    p->pics = p->fields = p->persist = 0;
    p->changed = 1;
    if (want) { p->ups++; p->n3 = 0; p->w3 = 0.0; }
    else { p->downs++; p->n2 = 0; p->w2 = 0.0; }
}

int lagstep_policy_field(LagPolicy *p, int cadence, int rendered, double work_ms, double field_ms, u32 steps,
                         u32 scene) {
    if (p->off) { /* the player's switch: nothing is learnt, the wish stays 0 */
        p->steps0 = steps;
        return p->want;
    }
    if (!cadence) {
        p->acc = 0.0;
        p->acc_fields = 0;
        p->steps0 = steps;
        if (++p->away == LAG_AWAY) clear(p, "away from gameplay");
        return p->want;
    }
    p->away = 0;
    if (scene != p->scene) {
        p->scene = scene;
        clear(p, "a new scene");
    }
    p->acc += work_ms;
    p->acc_fields++;
    if (!rendered) {
        /* a load stall inside gameplay (a picture over 8 fields): what it measured says nothing */
        if (p->acc_fields > 8u) { p->acc = 0.0; p->acc_fields = 0; p->steps0 = steps; forget(p); }
        return p->want;
    }
    /* one picture ended: 2 bodies, or 3 if the step count rose */
    int lagpic = steps != p->steps0;
    double w = p->acc;
    u32 nf = p->acc_fields;
    p->acc = 0.0;
    p->acc_fields = 0;
    p->steps0 = steps;
    p->b2 = 2.0 * field_ms;
    p->b3 = 3.0 * field_ms;
    if (p->settle) { p->settle--; return p->want; }
    if (lagpic != p->want) return p->want; /* the wish changed during this picture */
    if (!(w >= 0.0 && field_ms > 0.0)) return p->want; /* a sample that is no time (never seen): ignored */
    p->samples++;
    p->pics++;
    p->fields += nf;
    if (lagpic) {
        p->w3 = p->n3 ? avg_in(p->w3, p->n3 + 1u, w) : w;
        p->n3++;
    } else {
        p->w2 = p->n2 ? avg_in(p->w2, p->n2 + 1u, w) : w;
        p->n2++;
    }
    if (p->pics < LAG_NEED) return p->want;
    p->pred2 = p->want ? p->w3 / p->ratio : p->w2;
    p->pred3 = p->want ? p->w3 : p->w2 * p->ratio;
    const char *why = NULL;
    if (p->mode == LAG_SELECTIVE) {
        if (!p->want) {
            if (p->pred2 > LAG2_ON * p->b2 && p->pred3 <= p->b3 / LAG2_FULL_ON)
                why = "2 bodies under 24 pictures a second, 3 reach 90% speed";
        } else if (p->pred2 < LAG2_OFF * p->b2) why = "2 bodies would hold 27 pictures a second";
        else if (p->pred3 > p->b3 / LAG2_FULL_OFF) why = "3 bodies under 80% speed";
    } else {
        if (!p->want) {
            if (p->pred2 > LAG3_ON * p->b2) why = "2 bodies under 28 pictures a second";
        } else if (p->pred2 < LAG3_OFF * p->b2) why = "2 bodies would hold 30 pictures a second";
    }
    p->persist = why ? p->persist + 1u : 0u;
    if (why && p->persist >= LAG_PERSIST && !(p->changed && p->fields < p->min)) change(p, !p->want, why);
    return p->want;
}

/* ---- mode 4's account (platform side; lagstep.h) ---- */

void lagstep_clock_clear(LagClock *k) {
    if (k->clean) return;
    k->owed = k->pic = 0;
    k->left = k->idle = 0;
    k->want = 0;
    k->settle = LAGC_SETTLE;
    k->clean = 1;
    k->clears++;
}

void lagstep_clock_init(LagClock *k) {
    memset(k, 0, sizeof *k);
    k->settle = LAGC_SETTLE;
    k->scene = ~0u;
    k->clean = 1;
}

int lagstep_clock_enable(LagClock *k, int on) {
    if (k->off == !on) return 0;
    k->off = !on;
    lagstep_clock_clear(k);
    return 1;
}

int lagstep_clock_field(LagClock *k, int play, s64 spent, s64 field, u32 pictures, u32 steps, u32 scene) {
    const int began = pictures != k->pictures, third = steps != k->steps;
    k->pictures = pictures;
    k->steps = steps;
    if (k->off || !play || field <= 0) {
        lagstep_clock_clear(k);
        return k->want;
    }
    if (scene != k->scene) {
        k->scene = scene;
        lagstep_clock_clear(k);
    }
    if (began) { /* the picture's first field: its decision was taken in it */
        k->clean = 0;
        k->idle = 0;
        k->left = third ? 3u : 2u;
    } else if (k->clean) return k->want; /* nothing to count before the first picture */
    else if (++k->idle > LAGC_NOPIC) { /* a load inside play */
        lagstep_clock_clear(k);
        return k->want;
    }
    k->pic += spent - field;
    k->want = 0; /* while a picture runs nothing is wished */
    const int whole = k->left != 0;
    if (whole && --k->left) return 0; /* the picture goes on */
    /* it has passed (whole), or a field without a picture came after it */
    const s64 most = field * LAGC_MOST_10TH / 10;
    s64 d = k->pic;
    k->pic = 0;
    if (d > most) { d = most; k->hitches++; }
    d += k->owed;
    k->owed = d < 0 ? 0 : d > field * LAGC_CAP ? field * LAGC_CAP : d;
    if (k->settle) { /* the first pictures after a clear */
        if (whole) k->settle--;
        k->owed = 0;
    }
    k->want = k->owed >= field;
    return k->want;
}

#endif /* FAST_RT || LAGSTEP_POLICY_ONLY */

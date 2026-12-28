/* Mode 4 of the lag step ("Keep game speed"): the account that says which pictures get the third step
 * (source/core/fast/lagstep.c, the policy alone, -DLAGSTEP_POLICY_ONLY), on a simulated console (tests/lagclock_sim.h);
 * the vsync countdown under every order of pictures with two and three steps; and the lines that a replay reads
 * (source/core/game/replog.c). Checked:
 *   1 a console that keeps up never gets a third step, however its pictures jitter below the budget;
 *   2 a console that is late keeps full game speed with as many third steps as the clock asks for, evenly spread, in 34 to
 *     44 ms a picture with a third step of 5 ms, and up to 42 ms with the dearest one that was measured in such pictures; at
 *     50 ms and more every picture has one, as in mode 3;
 *   3 one hitch alone brings none; when a heavy place ends, at most two more come; the game is never ahead of the clock;
 *     what is owed is never more than what the limiter knows to be late, and never less than nothing: a quick stretch in
 *     which the limiter makes up time does not put off the steps of the heavy place after it; no wish while a picture runs;
 *   4 whatever clears the account (a field outside play, a new scene, a load in play, the platform, the switch) leaves
 *     nothing owed, and no step comes in the ten pictures after it;
 *   5 in every order of 14 pictures the countdown is 0 at exactly one vsync a picture (the sound server's run);
 *   6 a replay wishes each step for its field and sees a line that is missing, moved or added;
 *   7 how even the motion is (the figures of docs/design/lag-step.md): a console that keeps up shows every picture for two
 *     refreshes; from 40 ms a picture on the rule is steadier than no third step, below that a little less steady.
 * tests/run.sh builds it again with faults planted in the account and in the screen; each of them must be found.
 * The last line: "lagclock_check: N checks, F failed". */
#include <stdlib.h>
#include "lagclock_sim.h"
#include "core/game/replog.h"

/* what replog.c's pokes need; no line here makes one */
u8 *g_ram;
void sa_write(u32 a, int size, u32 v) { (void)a; (void)size; (void)v; abort(); }
int warp_apply_logged(u32 a, int size, u32 v, u32 old) { (void)a; (void)size; (void)v; (void)old; abort(); }

static int g_n, g_fail;
static void ck(int ok, const char *what) {
    g_n++;
    if (!ok) { g_fail++; printf("FAIL: %s\n", what); }
}

static unsigned g_rng = 1;
static double rnd(void) { /* -1 .. 1 */
    g_rng = g_rng * 1103515245u + 12345u;
    return ((g_rng >> 8) & 0xFFFFu) / 32767.5 - 1.0;
}

#define LIGHT 2000.0 /* a picture's light field (us) */
#define STEP 5000.0  /* a third step */

/* what a third step costs at most, by the time of its picture (us): the second step with the rest of its picture on a
 * console (two recordings of heavy places, 11,282 pictures; the means) */
static double step_most(double ms) {
    return ms < 33.4 ? 4630 : ms < 37 ? 5450 : ms < 42 ? 6790 : ms < 50 ? 7390 : 7990;
}

/* n pictures of ms (their two fields together), +- jitter; returns the lag pictures in them */
static unsigned play(Sim *s, int n, double ms, double jitter) {
    const unsigned s0 = s->steps;
    for (int i = 0; i < n; i++) {
        sim_picture(s, ms * 1000.0 - LIGHT + jitter * 1000.0 * rnd(), LIGHT);
        if (s->fields * SIM_FIELD > s->now + 1.0) { ck(0, "the game ran ahead of the clock"); return ~0u; }
        if (s->rule == 4 && (double)s->clk.owed > s->now - s->next + 64.0 + SIM_FIELD * .02) {
            ck(0, "more was owed than the limiter is late");
            return ~0u;
        }
        if (s->clk.owed < 0) { ck(0, "less than nothing was owed"); return ~0u; }
        if (s->inside) { ck(0, "a wish while a picture ran"); return ~0u; }
    }
    return s->steps - s0;
}

static void quick(void) {
    static const double ms[] = {12, 20, 26, 28, 30, 31};
    for (unsigned i = 0; i < sizeof ms / sizeof ms[0]; i++) {
        Sim s;
        sim_init(&s, 4, STEP, 0);
        unsigned k = play(&s, 20000, ms[i], ms[i] < 30 ? 4.0 : 2.0);
        printf("quick, %.0f ms: %u third steps in 20,000 pictures\n", ms[i], k);
        ck(k == 0, "a console that keeps up got a third step");
    }
}

static void late(void) {
    for (int ms = 34; ms <= 44; ms++) {
        for (int c = 0; c < 4; c++) { /* steady and not; the step at 5 ms and at its dearest */
            const int j = c & 1;
            const double step = c & 2 ? step_most(ms) : STEP;
            if (c & 2 && ms > 42) continue; /* with it three steps take longer than three fields */
            Sim s;
            sim_init(&s, 4, step, 3000);
            play(&s, 60, ms, j * 3.0);
            const double t0 = s.now;
            const unsigned f0 = s.fields;
            int last = -1, lo = 1 << 30, hi = 0;
            unsigned k = 0;
            for (int i = 0; i < 6000; i++)
                if (sim_picture(&s, ms * 1000.0 - LIGHT + j * 3000.0 * rnd(), LIGHT)) {
                    if (last >= 0) { if (i - last < lo) lo = i - last; if (i - last > hi) hi = i - last; }
                    last = i;
                    k++;
                }
            const double speed = (s.fields - f0) * SIM_FIELD / (s.now - t0), share = k / 6000.0,
                         want = (ms * 1000.0 - 2 * SIM_FIELD) / (SIM_FIELD - step);
            printf("late, %d ms +- %d, a step of %.1f ms: speed %.2f%%, %.1f pictures a second, %.1f%% of them with a third step"
                   " (needed %.1f%%), one every %d to %d\n", ms, j * 3, step / 1000.0, 100 * speed, 6000 / (s.now - t0) * 1e6,
                   100 * share, 100 * want, lo, hi);
            ck(speed > .997 && speed < 1.0005, "a late console does not keep full game speed");
            ck(fabs(share - want) < .02, "another number of third steps than the clock asks for");
            if (!j) ck(hi - lo <= 1, "steady pictures: the third steps are not evenly spread");
        }
    }
    for (int ms = 50; ms <= 70; ms += 10) { /* three steps do not reach full speed: every picture */
        Sim s;
        sim_init(&s, 4, STEP, 0);
        play(&s, 40, ms, 0);
        ck(play(&s, 500, ms, 3.0) == 500, "too slow for full speed: not every picture has the third step");
        ck(play(&s, 200, 25, 0) <= 2, "after a heavy place more than two third steps");
    }
}

static void hitches(void) {
    static const double hitch[] = {45, 60, 90, 130, 400, 3000};
    for (unsigned h = 0; h < sizeof hitch / sizeof hitch[0]; h++)
        for (int ms = 20; ms <= 32; ms += 4) {
            Sim s;
            sim_init(&s, 4, STEP, 0);
            unsigned k = play(&s, 200, ms, 0);
            k += play(&s, 1, hitch[h], 0);
            k += play(&s, 200, ms, 0);
            ck(k == 0, "one hitch on a console that keeps up brought a third step");
        }
}

/* pictures of ms until the first third step (n: none came) */
static int first_step(Sim *s, int n, double ms) {
    for (int i = 0; i < n; i++) if (play(s, 1, ms, 0)) return i;
    return n;
}

/* A heavy place, then a quick stretch in which the game runs faster than the clock (the limiter makes up what it still
 * allows, up to four fields), then a heavy place again. What the quick stretch won back beyond the debt is not kept: the steps
 * of the second heavy place come as soon as on a console that was never late. */
static void stretches(void) {
    for (int ms = 36; ms <= 60; ms += 4)
        for (int quick = 4; quick <= 40; quick += 4) {
            Sim s, f;
            sim_init(&s, 4, STEP, 0);
            sim_init(&f, 4, STEP, 0);
            play(&s, 100, 60, 0);
            play(&s, quick, 20, 0);
            const double owed = (double)s.clk.owed;
            play(&f, 100, 30, 0);
            const int a = first_step(&s, 60, ms), b = first_step(&f, 60, ms);
            if (quick == 12) printf("a heavy place, %d quick pictures (%.1f ms owed), %d ms again: the first step after %d pictures,"
                                    " on a console that was never late after %d\n", quick, owed / 1000, ms, a, b);
            ck(b < 60 && a <= b, "a quick stretch put off the third steps of the heavy place after it");
        }
}

static void clears(void) {
    static const char *const nm[] = {"a field outside play", "a new scene", "a load in play", "the platform's clear", "the switch"};
    for (int w = 0; w < 5; w++) {
        Sim s;
        sim_init(&s, 4, STEP, 0);
        play(&s, 100, 60, 0);
        ck(s.clk.owed >= (s64)SIM_FIELD && s.clk.want, "nothing owed in a heavy place");
        switch (w) {
        case 0: s.play = 0; sim_field(&s, 1000, 0); s.play = 1; break;
        case 1: s.scene++; break;
        case 2: for (int i = 0; i < 10; i++) sim_field(&s, 30000, 0); break;
        case 3: lagstep_clock_clear(&s.clk); break;
        case 4: ck(lagstep_clock_enable(&s.clk, 0) == 1, "the switch"); ck(play(&s, 100, 60, 0) == 0, "switched off: a third step");
            lagstep_clock_enable(&s.clk, 1); break;
        }
        /* a scene shows itself in the field of its first picture, whose decision is taken by then: it may still get the step */
        const unsigned k = play(&s, 10, 60, 0);
        printf("cleared by %s: %u third steps in the ten pictures after it, %.1f ms owed\n", nm[w], k, (double)s.clk.owed / 1000.0);
        ck(k <= (w == 1), "a third step in the first pictures after a clear");
        ck(s.clk.owed == 0, "something was owed after a clear");
        ck(play(&s, 40, 60, 0) > 30, "after a clear the rule did not come back");
    }
    Sim s; /* never in play: never a step */
    sim_init(&s, 4, STEP, 0);
    s.play = 0;
    ck(play(&s, 500, 60, 0) == 0, "a third step outside play");
}

/* ---- the screen ---- */
static double nrm(void) { /* a normal spread */
    double s = 0;
    for (int i = 0; i < 12; i++) s += .5 * rnd();
    return s;
}

typedef struct Look { double pics, changes, wrong, two; } Look; /* a second: pictures, changes of the time a picture stays,
                                    pictures that stay another time than the game went on; the share that stays two refreshes */
static Look look(int rule, double ms, double spread) { /* the mean of 8 places of the refresh against the game's clock */
    Look k = {0, 0, 0, 0};
    for (int ph = 0; ph < 8; ph++) {
        Sim s;
        g_rng = 11;
        sim_init(&s, rule, STEP, ph * SIM_REFRESH / 8);
        for (int i = 0; i < 200; i++) sim_picture(&s, ms * 1000.0 - LIGHT + spread * 1000.0 * nrm(), LIGHT);
        const Sim b = s;
        for (int i = 0; i < 6000; i++) sim_picture(&s, ms * 1000.0 - LIGHT + spread * 1000.0 * nrm(), LIGHT);
        const double sec = (s.now - b.now) / 1e6;
        k.pics += 6000 / sec / 8;
        k.wrong += (s.uneven - b.uneven) / sec / 8;
        k.two += (s.stay[2] - b.stay[2]) / 6000.0 / 8;
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 4; j++) if (i != j) k.changes += (s.after[i][j] - b.after[i][j]) / sec / 8;
    }
    return k;
}

static void looks(void) {
    static const int ms[] = {26, 30, 34, 35, 36, 38, 40, 42, 45};
    for (unsigned i = 0; i < sizeof ms / sizeof ms[0]; i++) {
        const Look off = look(0, ms[i], 3), old = look(3, ms[i], 3), now = look(4, ms[i], 3);
        printf("the screen, %d ms a picture with a spread of 3 (no third step / until 0.5.1 / the account): pictures a second"
               " %.1f / %.1f / %.1f, the time one stays changes %.1f / %.1f / %.1f times a second, %.1f / %.1f / %.1f stay another"
               " time than the game went on\n", ms[i], off.pics, old.pics, now.pics, off.changes, old.changes, now.changes,
               off.wrong, old.wrong, now.wrong);
        if (ms[i] <= 26) ck(off.two > .99 && now.two > .99, "a console that keeps up: not every picture stays for two refreshes");
        if (ms[i] <= 30) continue;
        if (ms[i] >= 36) ck(now.pics > old.pics, "fewer pictures than with the rule until 0.5.1"); /* below, that rule does nothing */
        if (ms[i] >= 40) ck(now.changes < off.changes, "40 ms and more: less steady than without the third step");
        else ck(now.changes < off.changes + 3.5, "under 40 ms: much less steady than without the third step");
    }
    ck(look(4, 45, 3).changes < .5 * look(0, 45, 3).changes, "45 ms: not much steadier than without the third step");
}

/* ---- the countdown ---- C and its waits as the game has them (lagstep.h). take: the render wait passes a vsync (as in
 * every gameplay picture of the fast runtime); without it C is 2 at the step wait. write_c: the lag step of old (step 1), which wrote
 * C = 0 itself: the fault the check must see. Returns the pictures without exactly one vsync at 0. */
static int g_c, g_zeros;
static void vsync(void) { if (--g_c == 0) g_zeros++; }
static int countdown(unsigned order, int n, int take, int write_c) {
    int bad = 0;
    g_c = 2; /* the frame wait has just passed */
    for (int i = 0; i < n; i++) {
        g_zeros = 0;
        if (take) vsync();              /* the render wait */
        int r4 = 1;
        if (order >> i & 1) {
            if (write_c) { g_c = 0; vsync(); }
            else r4 = -1;
        }
        while (g_c > r4) vsync();       /* the step wait before the second step */
        if (order >> i & 1) while (g_c > 1) vsync(); /* the one before the third */
        while (g_c > 0) vsync();        /* the frame wait */
        bad += g_zeros != 1;
        g_c = 2;
    }
    return bad;
}

static void countdowns(void) {
    int bad = 0, seen = 0;
    for (unsigned o = 0; o < 1u << 14; o++) {
        bad += countdown(o, 14, 1, 0) + countdown(o, 14, 0, 0);
        seen += o && countdown(o, 14, 1, 1) > 0;
    }
    printf("countdown: 16,384 orders of 14 pictures, %d pictures without exactly one vsync at 0; the old step: seen in %d\n",
           bad, seen);
    ck(bad == 0, "a picture without exactly one vsync at 0");
    ck(seen == (1 << 14) - 1, "the old step's fault was not seen");
}

/* ---- the lines ---- */
static int g_wished, g_reports;
static u32 g_wish_f;
static void wish(u32 f, int on) { g_wished += on; g_wish_f = f; }
static void report(const char *l) { if (!g_reports++) printf("  %s\n", l); }

/* a recording of n lag pictures at uneven fields, its line `lost` left out, `moved` a field later, `extra` twice; the replay
 * takes a wish only at a picture's decision, as the core does (a lag picture lasts 3 fields, others 2). Returns the faults it reports. */
static int replayed(int n, int lost, int moved, int extra) {
    RepLog r;
    char b[96];
    u32 f = 100, last = 0, total = 0;
    static u32 at[400];
    replog_init(&r);
    replog_line(&r, "lag: mode 4 effective 4 code ok step 2\n");
    for (int i = 0; i < n; i++) {
        f += 3 + (u32)(i * 7 % 5) * 2;
        at[i] = f;
        snprintf(b, sizeof b, "lag: third %u line %d total %d\n", (unsigned)(f + (i == moved)), 17, i + 1);
        if (i != lost) replog_line(&r, b);
        if (i == extra) { snprintf(b, sizeof b, "lag: third %u line %d total %d\n", (unsigned)f + 1, 17, i + 1); replog_line(&r, b); }
    }
    last = f + 10;
    replog_finish(&r);
    ck(r.have_lag && r.lag_mode == 4, "the mode line");
    g_reports = 0;
    int wrong = 0;
    for (u32 x = 0, k = 0; x < last; x++) {
        g_wished = 0;
        replog_lag_wants(&r, x, wish);
        while (k + 1 < (u32)n && at[k + 1] <= x) k++;
        const int begins = x == at[k] || (x > at[k] && x - at[k] >= 3 && (x - at[k] - 3) % 2 == 0); /* a picture's decision */
        if (g_wished && begins) { /* a wish for another field runs out unused */
            if (g_wish_f != x) wrong++;
            snprintf(b, sizeof b, "lag: third %u line %d total %u", (unsigned)x, 17, (unsigned)++total);
            replog_lag_switch(&r, b, report);
        }
        if ((g_wished == 1) != (at[k] == x)) wrong++;
    }
    const int bad = (int)r.lsw_bad + (int)(r.nlsw - r.ilsw);
    if (lost < 0 && moved < 0 && extra < 0) ck(!wrong && !bad && (int)r.lsw_ok == n, "a true recording does not replay");
    replog_free(&r);
    return bad;
}

static void lines(void) {
    replayed(300, -1, -1, -1);
    ck(replayed(300, 100, -1, -1) > 0, "a lost line was not seen");
    ck(replayed(300, -1, -1, 100) > 0, "a line too many was not seen");
    ck(replayed(300, -1, 100, -1) > 0, "a line of another field was not seen");
    RepLog r; /* the older rules' lines read as they did */
    replog_init(&r);
    replog_line(&r, "lag: mode 3 effective 3 code ok step 2\n");
    replog_line(&r, "lag: frame 10 want 1\n");
    replog_line(&r, "lag: field 11 line 17 on total 1\n");
    replog_line(&r, "lag: frame 40 want 0\n");
    replog_line(&r, "lag: field 41 line 17 off total 10\n");
    replog_finish(&r);
    ck(r.lag_mode == 3 && r.nlwant == 2 && r.nlsw == 2, "an older recording's lines");
    ck(replog_lag_switch(&r, "lag: field 11 line 17 on total 1", report) == 1 &&
           replog_lag_switch(&r, "lag: field 41 line 17 off total 10", report) == 1, "an older recording's decisions");
    replog_free(&r);
}

int main(void) {
    quick();
    late();
    hitches();
    stretches();
    clears();
    looks();
    countdowns();
    lines();
    printf("lagclock_check: %d checks, %d failed\n", g_n, g_fail);
    return g_fail != 0;
}

#pragma once
/* A console for mode 4 of the lag step ("Keep game speed", source/core/fast/lagstep.h LagClock), with the policy's own C
 * code in it: pictures of a given cost, the app's frame limiter (source/platform/3ds/main.c) and the console's screen.
 * tests/lagclock_check.c and tools/research/lagclock_model.c include it. Times in microseconds.
 *
 * A picture. Its first step (a share of the work, SIM_FIRST: all the drawing lies in it) runs in its first field. With two
 * steps the second one follows in the same field, and the second field is light; with three the game lets two fields pass
 * first, and the second and the third step run in the third field.
 * The screen. A picture's STARTRENDER comes at the start of the next picture's first field: 0.07 ms into it, measured in
 * 11,283 pictures on a console, and in the same field with a third step (counted on the PC). It hands the picture before
 * its own to the screen (config present=flip), which changes to it at its next refresh. So pictures stay for whole
 * refreshes, nothing waits for the screen (docs/design/rendering.md), and how long one stays is how long the picture two
 * after it took. What it shows is the game as it was in its first step: the fields the game had run when it began. */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "core/fast/lagstep.h"

#define SIM_FIELD 16683.3  /* a field of the game (59.94 Hz) */
#define SIM_FIRST 0.82     /* the first step's share of a two-step picture's work (a console's stamps: 0.75 to 0.89) */
#define SIM_START 70.0     /* from a picture's first field to the STARTRENDER of the one before */
#define SIM_REFRESH 16714.9 /* a refresh of the console's screen (59.83 Hz) */

typedef struct Sim {
    double now, next;      /* the wall clock; the limiter's deadline */
    unsigned fields;       /* the game's clock */
    unsigned pictures, steps;
    double phase;          /* the screen's refreshes lie at phase + n x SIM_REFRESH */
    double extra;          /* the third step's cost (us) */
    int rule;              /* 0: no lag step, 3: mode 3's policy, 4: mode 4's account */
    LagClock clk;
    LagPolicy pol;
    unsigned scene;
    int play;
    /* the screen */
    long shown_at;         /* the refresh at which the picture before the last came (-1: none) */
    unsigned drawn[4];     /* the game's fields when the last pictures were drawn */
    int ndrawn;
    /* counts */
    unsigned stay[8];      /* pictures that stayed 1, 2, 3, ... refreshes */
    unsigned uneven;       /* pictures that stayed another number of refreshes than the game had gone on fields */
    unsigned after[4][4];  /* a stay of a refreshes, then one of b (up to 3, longer ones as 3) */
    int last_stay;
    double ahead_max;      /* how far the game was ever before the clock (us) */
    unsigned inside;       /* fields inside a picture after which the account wished something */
} Sim;

static void sim_init(Sim *s, int rule, double extra, double phase) {
    memset(s, 0, sizeof *s);
    s->rule = rule;
    s->extra = extra;
    s->phase = phase;
    s->scene = 0x0101u;
    s->play = 1;
    s->shown_at = -1;
    lagstep_clock_init(&s->clk);
    lagstep_policy_init(&s->pol, LAG_BEHIND);
}

/* one field: work, the limiter's sleep, the policy */
static void sim_field(Sim *s, double work, int rendered) {
    const double t0 = s->now;
    s->now += work;
    s->next += SIM_FIELD;
    if (s->now > s->next + 4 * SIM_FIELD) s->next = s->now - 4 * SIM_FIELD;
    if (s->next - s->now > s->ahead_max) s->ahead_max = s->next - s->now; /* before the sleep that follows */
    if (s->now < s->next) s->now = s->next;
    s->fields++;
    if (s->rule == 4)
        lagstep_clock_field(&s->clk, s->play, (s64)(s->now - t0), (s64)SIM_FIELD, s->pictures, s->steps, s->scene);
    else if (s->rule == 3)
        lagstep_policy_field(&s->pol, s->play, rendered, work / 1000.0, SIM_FIELD / 1000.0, s->steps, s->scene);
}

static void sim_shown(Sim *s, double t) { /* the picture two before the one that begins goes to the screen at time t */
    const long at = (long)ceil((t - s->phase) / SIM_REFRESH);
    if (s->shown_at >= 0 && s->ndrawn >= 4) {
        const int stay = (int)(at - s->shown_at), went = (int)(s->drawn[1] - s->drawn[0]);
        s->stay[stay < 0 ? 0 : stay > 7 ? 7 : stay]++;
        s->uneven += stay != went;
        const int c = stay < 0 ? 0 : stay > 3 ? 3 : stay;
        if (s->last_stay) s->after[s->last_stay][c]++;
        s->last_stay = c;
    }
    s->shown_at = at;
}

/* one picture: heavy = its first field's work with two steps, light = its other field's. Returns 1 for a lag picture. */
static int sim_picture(Sim *s, double heavy, double light) {
    const int third = s->play && (s->rule == 4 ? s->clk.want : s->rule == 3 ? s->pol.want : 0);
    s->drawn[0] = s->drawn[1];
    s->drawn[1] = s->drawn[2];
    s->drawn[2] = s->drawn[3];
    s->drawn[3] = s->fields;
    if (s->ndrawn < 4) s->ndrawn++;
    sim_shown(s, s->now + SIM_START);
    if (s->play) s->pictures++;
    if (third) {
        s->steps++;
        sim_field(s, heavy * SIM_FIRST, 0);
        s->inside += s->clk.want != 0;
        sim_field(s, light, 0);
        s->inside += s->clk.want != 0;
        const double rest = heavy * (1.0 - SIM_FIRST) + s->extra;
        sim_field(s, rest, 1);
    } else {
        sim_field(s, heavy, 1);
        s->inside += s->clk.want != 0;
        sim_field(s, light, 0);
    }
    return third;
}

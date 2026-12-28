/* What "Keep game speed" does to a session whose picture times are known: the lag step's own policy code
 * (source/core/fast/lagstep.c) on the simulated console of tests/lagclock_sim.h, for no lag step, mode 3 (the rule until
 * 0.5.1) and mode 4 (the account).
 *
 *   clang -O2 -std=c11 -DLAGSTEP_POLICY_ONLY -D_CRT_SECURE_NO_WARNINGS -Isource -Itests tools/research/lagclock_model.c \
 *       source/core/fast/lagstep.c -o lagclock_model.exe
 *   lagclock_model.exe < seconds.txt
 *
 * A line of the input is one second of a session: PLACE GAP FIELDS EXTRA LIGHT HEAVY...
 *   PLACE   a word; GAP 1: the second does not follow the one before (a load, the Menu): the rules start afresh
 *   FIELDS  how many fields of the game it holds; EXTRA what a third step costs (us); LIGHT the light field (us)
 *   HEAVY   the work of its pictures' first fields with two steps (us), taken in turn
 * The same fields of the game are played under each rule, so a slow second lasts longer. A second is slow when its game
 * speed is under 95%. Printed for ALL and every place: seconds, then for each rule pictures a second and game speed (means
 * of the seconds), slow seconds, the share of lag pictures; how long the pictures stayed on the screen (refreshes) and how
 * often a stay of 2 or 3 was followed by one of 2 or 3, how many a second stayed another time than the game went on. The
 * mean of 8 positions of the screen's refresh against the game's clock. */
#include <stdlib.h>
#include "lagclock_sim.h"

enum { PHASES = 8, PLACES = 200, MAXH = 4096 };
static const int k_rule[3] = {0, 3, 4};
static const char *const k_name[3] = {"no third step", "until 0.5.1", "the account"};
typedef struct Sum {
    char name[64];
    int secs;
    double pics[3], speed[3], slow[3], wall[3], lag[3], n[3], uneven[3];
    double stay[3][8], after[3][4][4];
} Sum;
static Sum g_sum[PLACES];
static int g_ns;

static Sum *place(const char *n) {
    for (int i = 0; i < g_ns; i++) if (!strcmp(g_sum[i].name, n)) return &g_sum[i];
    if (g_ns == PLACES) exit(2);
    snprintf(g_sum[g_ns].name, sizeof g_sum[0].name, "%s", n);
    return &g_sum[g_ns++];
}

int main(int argc, char **argv) {
    const int trace = argc > 1 && !strcmp(argv[1], "-t"); /* a line per second and rule */
    static Sim sim[3][PHASES];
    static char line[MAXH * 10];
    static double h[MAXH];
    int first = 1, ln = 0;
    place("ALL");
    while (fgets(line, sizeof line, stdin)) {
        char nm[64];
        int gap, fields, off = 0, n = 0, adv;
        double extra, light;
        ln++;
        if (sscanf(line, "%63s %d %d %lf %lf%n", nm, &gap, &fields, &extra, &light, &off) != 5) continue;
        for (const char *p = line + off; n < MAXH && sscanf(p, "%lf%n", &h[n], &adv) == 1; p += adv) n++;
        if (!n || fields < 2) continue;
        Sum *to[2] = {place("ALL"), place(nm)};
        for (int t = 0; t < 2; t++) to[t]->secs++;
        for (int r = 0; r < 3; r++)
            for (int ph = 0; ph < PHASES; ph++) {
                Sim *s = &sim[r][ph];
                if (first) sim_init(s, k_rule[r], extra, ph * SIM_REFRESH / PHASES);
                else if (gap) {
                    lagstep_clock_clear(&s->clk);
                    s->scene ^= 0x100u; /* both policies start afresh */
                    s->ndrawn = 0;
                    s->shown_at = -1;
                    s->last_stay = 0;
                    s->next = s->now;
                }
                s->extra = extra;
                const Sim b = *s;
                for (int i = 0; s->fields - b.fields < (unsigned)fields; i++) sim_picture(s, h[i % n], light);
                const double wall = (s->now - b.now) / 1e6, sp = (s->fields - b.fields) * SIM_FIELD / 1e6 / wall;
                const unsigned pics = s->pictures - b.pictures;
                for (int t = 0; t < 2; t++) {
                    Sum *u = to[t];
                    u->pics[r] += pics / wall / PHASES;
                    u->speed[r] += sp / PHASES;
                    u->slow[r] += (sp < .95) / (double)PHASES;
                    u->wall[r] += wall / PHASES;
                    u->n[r] += pics / (double)PHASES;
                    u->lag[r] += (s->steps - b.steps) / (double)PHASES;
                    u->uneven[r] += (s->uneven - b.uneven) / (double)PHASES;
                    for (int i = 0; i < 8; i++) u->stay[r][i] += (s->stay[i] - b.stay[i]) / (double)PHASES;
                    for (int i = 0; i < 4; i++)
                        for (int j = 0; j < 4; j++) u->after[r][i][j] += (s->after[i][j] - b.after[i][j]) / (double)PHASES;
                }
                if (trace && !ph) printf("second %d %s %s: pictures %.1f speed %.3f lag %u\n", ln, nm, k_name[r], pics / wall, sp,
                                         s->steps - b.steps);
            }
        first = 0;
    }
    for (int i = 0; i < g_ns; i++) {
        const Sum *u = &g_sum[i];
        if (!u->secs) continue;
        printf("%s, %d seconds\n", u->name, u->secs);
        for (int r = 0; r < 3; r++) {
            const double k = u->after[r][2][2] + u->after[r][2][3] + u->after[r][3][2] + u->after[r][3][3], w = u->wall[r];
            printf("  %-14s pictures a second %.1f, game speed %5.1f%%, slow seconds %3.0f, third steps %4.1f%% | on the screen: 2"
                   " fields %4.1f%%, 3 %4.1f%%, longer %4.1f%%; 2 then 2 %4.1f%%, 2-3 %4.1f%%, 3-2 %4.1f%%, 3-3 %4.1f%%; changes a"
                   " second %4.1f, not as the game went on %4.1f\n", k_name[r], u->pics[r] / u->secs,
                   100 * u->speed[r] / u->secs, u->slow[r], 100 * u->lag[r] / u->n[r], 100 * u->stay[r][2] / u->n[r],
                   100 * u->stay[r][3] / u->n[r],
                   100 * (u->stay[r][4] + u->stay[r][5] + u->stay[r][6] + u->stay[r][7]) / u->n[r], 100 * u->after[r][2][2] / k,
                   100 * u->after[r][2][3] / k, 100 * u->after[r][3][2] / k, 100 * u->after[r][3][3] / k,
                   (u->after[r][2][3] + u->after[r][3][2]) / w, u->uneven[r] / w);
        }
    }
    return 0;
}

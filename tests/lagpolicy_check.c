/* The lag step's policy ("Keep game speed", source/core/fast/lagstep.c built with -DLAGSTEP_POLICY_ONLY: the policy
 * alone, no guest state), open loop: a simulated console feeds it a field at a time. A picture of 2 bodies covers 2
 * fields and costs load x the 2-field budget; a lag picture covers 3 fields and costs 1.11 x load x the budget x 1.5
 * (3 bodies over 1.5 pictures of game time), with 3% noise from a fixed seed. Checked:
 *   - a load that crosses the thresholds every 150 or 100 pictures, with and without a load stall (a picture of 12
 *     fields) in each cycle: no state shorter than the 5 s minimum, and with the stalls no more changes than without
 *     them (the load-stall fix: without it a stall dropped the minimum, the state switched every 4-6 s);
 *   - a steady load behind: one change (on), and nothing after it;
 *   - the player's switch: Off then On under a steady load gives on, off, on; switched Off from the start the policy
 *     never wishes, however heavy the load;
 *   - a scene change clears the wish at once.
 * The last line: "lagpolicy_check: N checks, F failed". */
#include <stdio.h>
#include "core/fast/lagstep.h"

#define FMS 16.6833 /* a field (ms) */
#define SCENE_A 0x0101u
#define SCENE_B 0x0201u

static int g_n, g_fail;
static void ck(int ok, const char *what) {
    g_n++;
    if (!ok) { g_fail++; printf("FAIL: %s\n", what); }
}

static unsigned g_rng;
static double noise(void) {
    g_rng = g_rng * 1103515245u + 12345u;
    return 1.0 + 0.03 * (((g_rng >> 8) & 0xFFFFu) / 32768.0 - 1.0);
}

typedef struct { int changes, short_states, max_min, wanted; double shortest_s; } Res;

/* pics pictures; load(i) in units of the 2-field budget; a stall at pictures i % stall_every == stall_at; the switch
 * off at off_at and on again 50 pictures later; the scene changes at scene_at */
static Res run(int mode, double (*load)(int), int pics, int stall_every, int stall_at, int off_at, int scene_at,
               int start_off) {
    LagPolicy p;
    lagstep_policy_init(&p, mode);
    if (start_off) lagstep_policy_enable(&p, 0);
    u32 steps = 0, fields = 0, last = 0, scene = SCENE_A;
    int want = 0, first = 1;
    Res r = {0, 0, 0, 0, 1e9};
    g_rng = 12345u;
    for (int i = 0; i < pics; i++) {
        if (off_at && i == off_at) lagstep_policy_enable(&p, 0);
        if (off_at && i == off_at + 50) lagstep_policy_enable(&p, 1);
        if (scene_at && i == scene_at) scene = SCENE_B;
        if (p.want != want) {
            double st = (fields - last) * FMS / 1000.0;
            if (!first) {
                if (st < r.shortest_s) r.shortest_s = st;
                if (st < 5.0) r.short_states++;
            }
            first = 0;
            want = p.want;
            r.changes++;
            last = fields;
        }
        r.wanted |= p.want;
        if ((int)p.min > r.max_min) r.max_min = (int)p.min;
        int nf = want ? 3 : 2;
        double w = (want ? 1.11 * load(i) * 2.0 * FMS * 1.5 : load(i) * 2.0 * FMS) * noise();
        if (stall_every && i % stall_every == stall_at) { /* a load stall: 12 fields, the render in the last */
            for (int k = 0; k < 11; k++) lagstep_policy_field(&p, 1, 0, FMS, FMS, steps, scene);
            fields += 11;
        }
        if (want) steps++;
        for (int k = 0; k < nf; k++) lagstep_policy_field(&p, 1, k == nf - 1, w / nf, FMS, steps, scene);
        fields += nf;
    }
    return r;
}

static double square150(int i) { return (i / 150) % 2 ? 1.45 : 1.0; }
static double square100(int i) { return (i / 100) % 2 ? 1.45 : 1.0; }
static double steady14(int i) { (void)i; return 1.4; }
static double steady16(int i) { (void)i; return 1.6; }

int main(void) {
    Res a = run(LAG_SELECTIVE, square150, 6000, 0, 0, 0, 0, 0);
    printf("mode 2, square load every 150 pictures: %d changes, %d states under 5 s, minimum up to %d fields\n",
           a.changes, a.short_states, a.max_min);
    ck(a.changes >= 2, "mode 2 square: the policy follows the load");
    ck(a.short_states == 0, "mode 2 square: a state shorter than 5 s");
    ck(a.max_min <= 1200, "mode 2 square: the minimum above 1,200 fields");
    Res b = run(LAG_SELECTIVE, square150, 6000, 300, 100, 0, 0, 0);
    printf("mode 2, the same with a load stall a cycle: %d changes, %d states under 5 s\n", b.changes, b.short_states);
    ck(b.short_states == 0, "mode 2 with stalls: a state shorter than 5 s (a stall dropped the minimum)");
    ck(b.changes <= a.changes, "mode 2 with stalls: more changes than without them");
    Res c = run(LAG_BEHIND, square100, 6000, 200, 50, 0, 0, 0);
    printf("mode 3, square load every 100 pictures with stalls: %d changes, %d states under 5 s\n", c.changes,
           c.short_states);
    ck(c.changes >= 1 && c.short_states == 0, "mode 3 square with stalls: no change, or a state shorter than 5 s");
    Res d = run(LAG_BEHIND, steady16, 3000, 0, 0, 0, 0, 0);
    printf("mode 3, steady 1.6: %d changes\n", d.changes);
    ck(d.changes == 1, "mode 3 steady 1.6: not exactly one change (on)");
    Res e = run(LAG_BEHIND, steady14, 3000, 0, 0, 1500, 0, 0);
    printf("mode 3, steady 1.4, the switch off at 1500 and on at 1550: %d changes\n", e.changes);
    ck(e.changes == 3, "the switch: not on, off, on");
    Res f = run(LAG_BEHIND, steady16, 6000, 0, 0, 0, 0, 1);
    printf("mode 3, switched off from the start, steady 1.6: wanted %d\n", f.wanted);
    ck(!f.wanted, "switched off: the policy wished the step");
    Res g = run(LAG_BEHIND, steady16, 1500, 0, 0, 0, 1000, 0);
    printf("mode 3, steady 1.6, a new scene at 1000: %d changes\n", g.changes);
    ck(g.changes >= 2, "a scene change did not clear the wish");
    printf("lagpolicy_check: %d checks, %d failed\n", g_n, g_fail);
    return g_fail != 0;
}

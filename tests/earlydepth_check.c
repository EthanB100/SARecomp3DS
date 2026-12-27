/* The rules of the early depth probe (source/platform/3ds/earlydepth_rule.h; docs/CONSOLE_TESTING.md "The early depth
 * probe"), against a model of the chip:
 *   - random pictures of rectangles (solid, cut-out, see-through, every depth function, no depth test) drawn into a colour and a depth
 *     buffer without the early test, and with it by the rule, where the chip remembers a depth for each dot or, for each
 *     tile of 8x8, the farthest of its dots: every dot must come out the same; with near things first every depth;
 *   - the same with one part of the rule left out at a time (the test kept on for cut-outs; for draws that spoil what is
 *     remembered; after them; no clear between two pictures): the pictures must differ, or the check could not see it;
 *   - which draws may have it, the order, the places of the dots in the chip's memory, the comparison, a triangle's depth;
 *   - the verdict: yes only by the whole rule, and with every single thing that is not so a no that names it.
 * The model's memory is right by definition. Whether the chip's is, only the probe can say. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../source/platform/3ds/earlydepth_rule.h"

static uint32_t g_rng = 0x2545F491u;
static uint32_t rnd(uint32_t n) {
    g_rng ^= g_rng << 13; g_rng ^= g_rng >> 17; g_rng ^= g_rng << 5;
    return g_rng % n;
}
static int g_bad;
static void want(int ok, const char *what) {
    if (!ok && g_bad++ < 12) printf("FAIL %s\n", what);
}

enum { W = 48, H = 48, N = 40 };
typedef struct Draw { int x0, y0, x1, y1, opaque; uint32_t depth, alpha; int z, dz; uint32_t seed; } Draw;
enum { RULE_OK, RULE_ALPHA, RULE_FUNC, RULE_AFTER, RULE_CLEAR, RULES };

static uint32_t g_col[H][W], g_mem[H][W]; /* mem: what the chip remembers of a dot (at tiles: the farthest of a tile is asked) */
static int g_z[H][W];

static int pass(uint32_t f, int a, int b) {
    switch (f) {
    case ED_NEVER: return 0;
    case ED_ALWAYS: return 1;
    case ED_EQUAL: return a == b;
    case ED_NOTEQUAL: return a != b;
    case ED_LESS: return a < b;
    case ED_LEQUAL: return a <= b;
    case ED_GREATER: return a > b;
    default: return a >= b;
    }
}
static void draw(const Draw *d, const uint16_t *order, int n, int early, int tiles, int rule) {
    int may = early;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) g_col[y][x] = 0, g_z[y][x] = 3; /* the background writes every depth */
    if (early && rule != RULE_CLEAR) memset(g_mem, 0, sizeof g_mem);
    for (int i = 0; i < n; i++) {
        const Draw *q = &d[order[i]];
        const uint32_t f = ED_DEPTH_FUNC(q->depth), alpha = rule == RULE_ALPHA ? 0u : q->alpha;
        int on = may && ed_may(q->opaque || rule == RULE_ALPHA, q->depth, alpha);
        if (rule == RULE_FUNC && may && q->opaque && !(q->alpha & 1u) && ED_DEPTH_WRITE(q->depth)) on = 1;
        if (ed_spoils(q->depth) && rule != RULE_AFTER && rule != RULE_FUNC) may = 0;
        static uint32_t before[H / 8][W / 8];
        for (int ty = 0; ty < H / 8; ty++)
            for (int tx = 0; tx < W / 8; tx++) {
                uint32_t m = ~0u;
                for (int k = 0; k < 64; k++) {
                    const uint32_t v = g_mem[ty * 8 + k / 8][tx * 8 + k % 8];
                    if (v < m) m = v;
                }
                before[ty][tx] = m;
            }
        for (int y = q->y0; y < q->y1; y++)
            for (int x = q->x0; x < q->x1; x++) {
                const int z = q->z + (x * q->dz >> 4);
                if (on) {
                    if ((uint32_t)z < (tiles ? before[y / 8][x / 8] : g_mem[y][x])) continue; /* dropped */
                    if ((uint32_t)z > g_mem[y][x]) g_mem[y][x] = (uint32_t)z;
                }
                if ((q->alpha & 1u) && ((x * 7 + y * 13 + (int)q->seed) & 3) == 0) continue; /* a hole */
                if (ED_DEPTH_ON(q->depth) && !pass(f, z, g_z[y][x])) continue;
                g_col[y][x] = order[i] + 1u;
                if (ED_DEPTH_WRITE(q->depth)) g_z[y][x] = z;
            }
    }
}

/* the solid ones in their list, then the cut-outs, then the see-through ones; rare: a function other than the game's two, and
 * no depth test at all (every dot passes and is written) */
static int make(Draw *d) {
    static const uint32_t k_f[8] = {ED_GEQUAL, ED_GREATER, ED_ALWAYS, ED_LESS, ED_LEQUAL, ED_EQUAL, ED_NOTEQUAL, ED_NEVER};
    const int n = 6 + (int)rnd(N - 6), solid = n * 2 / 3, cut = solid + n / 6, odd = rnd(3) == 0;
    for (int i = 0; i < n; i++) {
        Draw *q = &d[i];
        q->x0 = (int)rnd(W); q->x1 = q->x0 + 1 + (int)rnd((uint32_t)(W - q->x0));
        q->y0 = (int)rnd(H); q->y1 = q->y0 + 1 + (int)rnd((uint32_t)(H - q->y0));
        q->z = 40 + (int)rnd(200); q->dz = (int)rnd(21) - 10;
        q->seed = rnd(1000);
        q->opaque = i < solid;
        const uint32_t f = q->opaque ? k_f[odd && !rnd(6) ? 2u + rnd(6) : rnd(4) == 0] : ED_GEQUAL;
        q->alpha = i >= solid && i < cut ? 1u : 0u;
        q->depth = (q->opaque && odd && !rnd(12) ? 0u : 1u) | f << 4 | (i < cut ? 0x1F00u : 0x0F00u);
    }
    return n;
}

static uint32_t pictures(int rule, int tiles, uint32_t n) {
    static uint32_t col[H][W];
    static int zz[H][W];
    static uint32_t col0[2][H][W];
    uint32_t differ = 0;
    Draw d[N];
    uint16_t order[N], near[N];
    float key[N];
    memset(g_mem, 0, sizeof g_mem);
    for (uint32_t p = 0; p < n; p++) {
        const int c = make(d);
        for (int i = 0; i < c; i++) order[i] = near[i] = (uint16_t)i, key[i] = (float)d[i].z;
        draw(d, order, c, 0, tiles, RULE_OK);
        memcpy(col, g_col, sizeof col);
        memcpy(zz, g_z, sizeof zz);
        draw(d, order, c, 1, tiles, rule);
        differ += memcmp(col, g_col, sizeof col) || memcmp(zz, g_z, sizeof zz);
        if (rule != RULE_OK) continue;
        /* near things first, as earlydepth.h sorts them: every run of draws that may have the test */
        int lo = 0;
        for (int i = 0; i <= c; i++)
            if (i == c || !ed_may(d[i].opaque, d[i].depth, d[i].alpha)) {
                ed_sort(near, (uint32_t)lo, (uint32_t)i, key);
                for (int k = lo + 1; k < i; k++) want(key[near[k - 1]] >= key[near[k]], "the order");
                lo = i + 1;
            }
        draw(d, near, c, 0, tiles, RULE_OK);
        memcpy(col0[0], g_col, sizeof col0[0]);
        memcpy(zz, g_z, sizeof zz);
        draw(d, near, c, 1, tiles, RULE_OK);
        differ += memcmp(col0[0], g_col, sizeof col0[0]) || memcmp(zz, g_z, sizeof zz);
    }
    return differ;
}

static void verdicts(void) {
    static const EdSum good = {13, 0, 13, 13, ED_MADE, 0, NULL, 0, 5, 5 * 2.5f, {0}, 0, ""};
    static const struct { const char *names; int ended; } k[] = {
        {"the graphics chip did not finish a picture", 0}, {"2 of the game's 13 pictures come out wrong", 1},
        {"13 pictures come out wrong with near things first", 1},
        {"1 of the 6 made-up pictures come out wrong, first: squares of 4", 1}, {"not come out the same twice", 1}, {"could not be drawn", 1},
        {"only 5 of the 6 made-up", 1}, {"no picture of Perfect Chaos was drawn", 1}, {"saves only 1.90 ms", 1}, {"saves only", 1}};
    char t[ED_WHY_ROOM], cut[40];
    want(ed_verdict(&good, 1, t, sizeof t) == 1 && strstr(t, "2.50 ms"), "the verdict: yes");
    EdSum none = good;
    none.chaos_ms = -0.001f;
    want(ed_verdict(&none, 1, t, sizeof t) == 0 && strstr(t, "only 0.00 ms"), "the verdict: nothing saved");
    for (uint32_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        EdSum s = good;
        if (i == 1) s.same = 11;
        if (i == 2) s.same_near = 12;
        if (i == 3) s.made_bad = 1, s.made_name = "squares of 4";
        if (i == 4) s.shaky = 1;
        if (i == 5) s.left = 1;
        if (i == 6) s.made = ED_MADE - 1u;
        if (i == 7) s.chaos = 0;
        if (i == 8) s.chaos_ms = 5 * 1.9f;
        if (i == 9) s.chaos_ms = NAN;
        want(ed_verdict(&s, k[i].ended, t, sizeof t) == 0 && strstr(t, k[i].names) && !strstr(t, "; "), k[i].names);
        memset(cut, 'x', sizeof cut);
        want(ed_verdict(&s, k[i].ended, cut, sizeof cut - 1u) == 0 && strlen(cut) < sizeof cut - 1u && cut[sizeof cut - 1u] == 'x',
             "a text longer than its room");
    }
    const EdSum worst = {4000000000u, 4000000000u, 0, 0, 5, 5, "squares of 4 (a quarter of a tile)", 4000000000u, 5, -1e9f, {0}, 0, ""};
    want(ed_verdict(&worst, 0, t, sizeof t) == 0 && strlen(t) < sizeof t - 1u, "every reason at once has room");
}

int main(void) {
    /* which draws: with the depth test off, "greater" and the like say nothing, every dot passes */
    for (uint32_t on = 0; on < 2u; on++)
        for (uint32_t f = 0; f < 8u; f++)
            for (uint32_t w = 0; w < 2u; w++)
                for (uint32_t a = 0; a < 2u; a++) {
                    const uint32_t depth = on | f << 4 | (w ? 0x1F00u : 0x0F00u), alpha = a ? 1u | 7u << 4 | 0x80u << 8 : 1u << 4;
                    want(ed_may(1, depth, alpha) == (on && w && !a && (f == ED_GEQUAL || f == ED_GREATER)), "ed_may");
                    want(!ed_may(0, depth, alpha), "ed_may, another list");
                    want(ed_spoils(depth) == (w && (!on || f == ED_ALWAYS || f == ED_LESS || f == ED_LEQUAL || f == ED_NOTEQUAL)),
                         "ed_spoils");
                }
    verdicts();
    /* the pictures */
    const uint32_t n = 20000;
    for (int tiles = 0; tiles < 2; tiles++) want(pictures(RULE_OK, tiles, n) == 0, "a picture differs though the rule was kept");
    uint32_t seen[RULES] = {0};
    for (int r = 1; r < RULES; r++) {
        for (int tiles = 0; tiles < 2; tiles++) seen[r] += pictures(r, tiles, n);
        want(seen[r] != 0, "a part of the rule was left out and no picture differed");
    }
    /* the chip's memory: every place once, tiles of 8x8, blocks counted */
    enum { DOTS = 240 * 800 };
    static uint8_t hit[800][240];
    for (uint32_t i = 0; i < DOTS; i++) {
        const uint32_t x = ed_dot_x(i), y = ed_dot_y(i);
        if (x >= 240u || y >= 800u) { want(0, "a dot outside the picture"); break; }
        hit[y][x]++;
        want(y / 8u * 30u + x / 8u == i / 64u, "a dot in another tile");
    }
    for (uint32_t i = 0; i < DOTS; i++) want(hit[i / 240u][i % 240u] == 1, "a place that is not one dot's");
    want(ed_dot_x(1) == 1 && ed_dot_y(1) == 0 && ed_dot_x(2) == 0 && ed_dot_y(2) == 1 && ed_dot_x(63) == 7 && ed_dot_y(63) == 7,
         "the order inside a tile");
    /* the comparison */
    uint32_t *a = calloc(DOTS * 4u, 4u), *b = a + DOTS * 2u;
    EdDiff d;
    ed_diff(a, a + DOTS, b, b + DOTS, DOTS, &d);
    want(!d.dots && !d.tiles && !d.blocks, "equal pictures");
    for (uint32_t i = 640; i < 704u; i++) a[DOTS + i] = 0x500000u, b[DOTS + i] = 0x400000u; /* a whole tile farther */
    b[30u * 64u * 90u + 5u] = 1u;                                                            /* a colour, another block */
    b[DOTS + 7u] = 0x7F000000u;                                                              /* the stencil byte: nothing */
    ed_diff(a, a + DOTS, b, b + DOTS, DOTS, &d);
    want(d.dots == 65u && d.depth == 64u && d.colour == 1u && d.farther == 64u && d.tiles == 2u && d.whole == 1u && d.blocks == 2u &&
         d.first == 640u, "planted differences");
    want(ed_diff_dot(a, a + DOTS, b, b + DOTS, DOTS, 0) == 640u && ed_diff_dot(a, a + DOTS, b, b + DOTS, DOTS, 63) == 703u &&
         ed_diff_dot(a, a + DOTS, b, b + DOTS, DOTS, 64) == 30u * 64u * 90u + 5u, "the k-th difference");
    free(a);
    /* a triangle's depth: z runs straight over the plane, whichever way round the corners go */
    for (int k = 0; k < 200000; k++) {
        float v[3][3], z = 0.0f;
        const float gx = (float)rnd(100) * 0.001f, gy = (float)rnd(100) * 0.001f;
        for (int i = 0; i < 3; i++) {
            v[i][0] = (float)rnd(640); v[i][1] = (float)rnd(480);
            v[i][2] = 1.0f + gx * v[i][0] + gy * v[i][1];
        }
        const float area = (v[1][0] - v[0][0]) * (v[2][1] - v[0][1]) - (v[1][1] - v[0][1]) * (v[2][0] - v[0][0]);
        if (fabsf(area) < 200.0f) continue;
        const float x = (v[0][0] + v[1][0] + v[2][0]) / 3.0f, y = (v[0][1] + v[1][1] + v[2][1]) / 3.0f;
        want(ed_tri_at(v[0], v[1], v[2], x, y, &z) && fabsf(z - (1.0f + gx * x + gy * y)) < 1e-2f, "a triangle's depth");
        /* the first corner reflected at the middle of the other two lies outside */
        want(!ed_tri_at(v[0], v[1], v[2], v[1][0] + v[2][0] - v[0][0], v[1][1] + v[2][1] - v[0][1], &z), "a place outside");
    }
    if (g_bad) { printf("earlydepth_check: %d FAILED\n", g_bad); return 1; }
    printf("earlydepth_check: %u random pictures the same with the early test by the rule, in both orders and with both kinds of "
           "memory; left out: cut-outs %u, other functions %u, after them %u, the clear %u of %u differ\n", 2u * n, seen[RULE_ALPHA],
           seen[RULE_FUNC], seen[RULE_AFTER], seen[RULE_CLEAR], 2u * n);
    return 0;
}

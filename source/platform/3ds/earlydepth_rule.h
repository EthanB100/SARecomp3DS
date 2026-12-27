#pragma once
/* The early depth probe's arithmetic (earlydepth.h), pure: which draws may use the chip's early depth test, in which order
 * they go when near things go first, where a dot lies in the chip's picture, and the verdict. tests/earlydepth_check.c.
 *
 * The rule. The early test drops a dot before its texture is read when it is farther than what the chip remembers of its
 * place. The picture stays the same as long as what it remembers is never nearer than the depth buffer. So the test is on
 * only for a draw
 *   - whose every dot ends in the depth buffer when it passes: no alpha test, depth written, no blending. With an alpha
 *     test a hole's dots would be remembered too;
 *   - that keeps the nearer of two (greater, or greater or equal: a larger depth is nearer here);
 * and it stays off, up to the picture's end, once a draw has put a farther depth over a nearer one (always, less, less or
 * equal, not equal: what is remembered would be too near from then on). The background, which does that to every dot, comes
 * before the first clear. A draw with the test off that writes nearer depths (a cut-out) does no harm: too far is only less
 * gain. The see-through list never has it: it writes no depth, and its depth map is another (cmd_tnear). */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* the renderer's words of a batch (pvr_c3d.c batch_gpu_state): GPUREG_DEPTH_COLOR_MASK, GPUREG_FRAGOP_ALPHA_TEST */
#define ED_DEPTH_ON(d) ((d) & 1u)
#define ED_DEPTH_FUNC(d) ((d) >> 4 & 7u)
#define ED_DEPTH_WRITE(d) ((d) >> 12 & 1u)
enum { ED_NEVER, ED_ALWAYS, ED_EQUAL, ED_NOTEQUAL, ED_LESS, ED_LEQUAL, ED_GREATER, ED_GEQUAL }; /* GPU_TESTFUNC */

static inline int ed_may(int opaque_list, uint32_t depth, uint32_t alpha) {
    const uint32_t f = ED_DEPTH_FUNC(depth);
    return opaque_list && ED_DEPTH_ON(depth) && ED_DEPTH_WRITE(depth) && !(alpha & 1u) && (f == ED_GEQUAL || f == ED_GREATER);
}
/* the draw may put a farther depth over a nearer one */
static inline int ed_spoils(uint32_t depth) {
    const uint32_t f = ED_DEPTH_FUNC(depth);
    return ED_DEPTH_WRITE(depth) && (!ED_DEPTH_ON(depth) || f == ED_ALWAYS || f == ED_NOTEQUAL || f == ED_LESS || f == ED_LEQUAL);
}

/* Near things first: order[lo..hi) sorted by key, larger (nearer) first, equal ones as they were. */
static inline void ed_sort(uint16_t *order, uint32_t lo, uint32_t hi, const float *key) {
    for (uint32_t i = lo + 1u; i < hi; i++) {
        const uint16_t v = order[i];
        uint32_t j = i;
        for (; j > lo && key[order[j - 1u]] < key[v]; j--) order[j] = order[j - 1u];
        order[j] = v;
    }
}

/* The chip's picture in memory: tiles of 8x8 dots, row by row, the dots of a tile in Morton order; 240 dots a row. */
#define ED_W 240u
static inline uint32_t ed_dot_x(uint32_t i) {
    return (i >> 6) % (ED_W / 8u) * 8u + ((i & 1u) | (i >> 1 & 2u) | (i >> 2 & 4u));
}
static inline uint32_t ed_dot_y(uint32_t i) {
    return (i >> 6) / (ED_W / 8u) * 8u + ((i >> 1 & 1u) | (i >> 2 & 2u) | (i >> 3 & 4u));
}

/* Two pictures compared: their dots with another colour or depth (n words each, the depth's low 24 bits). */
typedef struct EdDiff {
    uint32_t dots, colour, depth; /* either, colour, depth */
    uint32_t farther;             /* ... where b's depth is farther than a's: something is missing there */
    uint32_t tiles, whole;        /* tiles of 8x8 with such dots; those that lost 56 dots or more */
    uint32_t blocks;              /* blocks of 32x32 with such dots */
    uint32_t first;               /* the first such dot's place in memory */
} EdDiff;
#define ED_BLOCKS_MAX 256u /* 8 x 25 at 800 dots */
static inline void ed_diff(const uint32_t *ca, const uint32_t *da, const uint32_t *cb, const uint32_t *db, uint32_t n, EdDiff *d) {
    uint8_t block[ED_BLOCKS_MAX] = {0};
    const EdDiff none = {0, 0, 0, 0, 0, 0, 0, 0};
    *d = none;
    for (uint32_t t = 0; t < n; t += 64u) {
        uint32_t in = 0;
        for (uint32_t i = t; i < t + 64u; i++) {
            const int c = ca[i] != cb[i], z = ((da[i] ^ db[i]) & 0xFFFFFFu) != 0;
            if (!c && !z) continue;
            if (!d->dots++) d->first = i;
            d->colour += (uint32_t)c;
            d->depth += (uint32_t)z;
            d->farther += (db[i] & 0xFFFFFFu) < (da[i] & 0xFFFFFFu);
            in++;
        }
        if (!in) continue;
        d->tiles++;
        d->whole += in >= 56u;
        const uint32_t b = ed_dot_y(t) / 32u * 8u + ed_dot_x(t) / 32u;
        if (b < ED_BLOCKS_MAX) block[b] = 1;
    }
    for (uint32_t b = 0; b < ED_BLOCKS_MAX; b++) d->blocks += block[b];
}
/* the k-th of the dots that differ (k below the count): its place in memory */
static inline uint32_t ed_diff_dot(const uint32_t *ca, const uint32_t *da, const uint32_t *cb, const uint32_t *db, uint32_t n, uint32_t k) {
    for (uint32_t i = 0; i < n; i++)
        if ((ca[i] != cb[i] || ((da[i] ^ db[i]) & 0xFFFFFFu)) && !k--) return i;
    return 0;
}

/* The depth of the triangle v (x, y, z = 1/w, any winding) at (x, y): 0 when the dot is outside it. 1/w runs straight over
 * the screen. */
static inline int ed_tri_at(const float *a, const float *b, const float *c, float x, float y, float *z) {
    const float e0 = (b[0] - a[0]) * (y - a[1]) - (b[1] - a[1]) * (x - a[0]);
    const float e1 = (c[0] - b[0]) * (y - b[1]) - (c[1] - b[1]) * (x - b[0]);
    const float e2 = (a[0] - c[0]) * (y - c[1]) - (a[1] - c[1]) * (x - c[0]);
    if (!((e0 >= 0 && e1 >= 0 && e2 >= 0) || (e0 <= 0 && e1 <= 0 && e2 <= 0))) return 0;
    const float s = e0 + e1 + e2;
    if (s == 0.0f) return 0;
    *z = (a[2] * e1 + b[2] * e2 + c[2] * e0) / s;
    return 1;
}

/* What all the pictures say together. A picture is one of the file (the game's) or a made-up one. */
#define ED_MADE 6u         /* the made-up ones that are compared: earlydepth.h ed_shapes, ed_layers */
#define ED_NEED_MS 2.0f    /* what the test has to save for each picture ... */
#define ED_NEED_NAME "Perfect Chaos" /* ... in the mean of those whose names begin so */
#define ED_WHY_ROOM 640u /* room for every reason at once; the log cuts a line at 767 */
typedef struct EdSum {
    uint32_t n, left;         /* the game's pictures drawn, and those that could not be */
    uint32_t same, same_near; /* of n: every dot the same with the test, in today's order, and with near things first */
    uint32_t made, made_bad;  /* the made-up ones compared, and those with a wrong dot */
    const char *made_name;    /* the first of those */
    uint32_t shaky;           /* pictures that did not come out the same twice even without the test */
    uint32_t chaos;           /* of n: ED_NEED_NAME's */
    float chaos_ms;           /* what the test saves in them, together */
    float ms[4], best;        /* the RESULT line's: off, on, near things first off, on, together; the most the test saves */
    char best_name[32];
} EdSum;
/* one more reason behind those in text, as much of it as there is room for */
static inline void ed_why(char *text, size_t cap, const char *fmt, ...) {
    size_t at = strlen(text);
    if (at && at + 2u < cap) { text[at++] = ';'; text[at++] = ' '; }
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text + at, cap - at, fmt, ap);
    va_end(ap);
}
/* 1: build it. 0: do not. text: why, in plain words, every reason there is. ended 0: the chip did not end a list. */
static inline int ed_verdict(const EdSum *s, int ended, char *text, size_t cap) {
    const float mean = s->chaos ? s->chaos_ms / (float)s->chaos : 0.0f;
    const double saved = mean < 0.0f && mean > -0.005f ? 0.0 : (double)mean; /* no "-0.00" */
    const unsigned n = (unsigned)s->n;
    text[0] = 0;
    if (!ended) ed_why(text, cap, "the graphics chip did not finish a picture (the last \"next:\" line names it)");
    if (s->same != s->n) ed_why(text, cap, "%u of the game's %u pictures come out wrong", n - (unsigned)s->same, n);
    if (s->same_near != s->n) ed_why(text, cap, "%u of the game's %u pictures come out wrong with near things first", n - (unsigned)s->same_near, n);
    if (s->made_bad) ed_why(text, cap, "%u of the %u made-up pictures come out wrong, first: %s", (unsigned)s->made_bad, (unsigned)s->made, s->made_name);
    if (s->shaky) ed_why(text, cap, "%u pictures do not come out the same twice even without the test, so nothing is proven", (unsigned)s->shaky);
    if (s->left) ed_why(text, cap, "%u of the game's pictures could not be drawn", (unsigned)s->left);
    if (ended && s->made != ED_MADE) ed_why(text, cap, "only %u of the %u made-up pictures were drawn", (unsigned)s->made, ED_MADE);
    if (ended && !s->chaos) ed_why(text, cap, "no picture of " ED_NEED_NAME " was drawn");
    if (s->chaos && !(saved >= (double)ED_NEED_MS))
        ed_why(text, cap, "it saves only %.2f ms a picture in " ED_NEED_NAME " (%.1f are needed)", saved, (double)ED_NEED_MS);
    if (text[0]) return 0;
    ed_why(text, cap, "all %u pictures of the game, in both orders, and all %u made-up ones come out the same, and it saves %.2f ms a picture in "
           ED_NEED_NAME " (%.1f are needed)", n, (unsigned)s->made, saved, (double)ED_NEED_MS);
    return 1;
}

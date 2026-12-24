/* The kinds of extra work for the render job (extrawork.h): their loops and buffers. */
#include "core/extrawork.h"

#if KEYMIX_BUILT
#include <stdio.h>

/* The amounts. A line of the caches is 32 bytes. The first-level cache has 16 KB a core, the shared one 2 MB: near's
 * 64 KB fit into the second and not into the first; far's and write's buffers go round in 3 and 2 pieces, so that a piece
 * has long left the shared cache when its turn comes again (each kind has one picture in eight). */
#define NEAR_BYTES (64u * 1024u)
#define NEAR_TIMES 28u
#define FAR_BYTES (400u * 1024u)
#define FAR_PIECES 3u
#define VERT_WORDS 7u                                    /* a PvrVert */
#define WRITE_VERTS 14624u                               /* 400 KB, a whole number of lines */
#define WRITE_BYTES (WRITE_VERTS * VERT_WORDS * 4u)
#define WRITE_PIECES 2u
#define COPY_STRIPS 1126u                                /* of six and seven vertices in turn: 4 and 5 triangles */
#define COPY_IN_WORDS 8u                                 /* a TA parameter: its control word, then the vertex */
#define COPY_BYTES (COPY_STRIPS / 2u * 9u * 3u * VERT_WORDS * 4u)
#define COPY_READ (COPY_STRIPS / 2u * 13u * COPY_IN_WORDS * 4u)
#define COPY_LONGEST (7u * COPY_IN_WORDS)                /* words of the longer strip */
_Static_assert(!(WRITE_BYTES & 31u) && WRITE_BYTES <= COPY_BYTES, "clean writes into copy's buffer");
#define MATH_MS 2u
#define MATH_TRY 20000u                                  /* rounds for the calibration, and all there are without a clock */

typedef struct __attribute__((may_alias)) { u32 w[VERT_WORDS]; } VertWords;

static struct {
    u32 *nearb, *farb, *writeb, *outb;                   /* the buffers; outb: clean's and copy's, who leave it cleaned */
    u32 far_at, write_at;                                /* the next piece */
    u32 rounds;                                          /* math */
    void (*give)(void *p);
    int ready, refused;
} g_xw;
static volatile u32 g_sink;                              /* what the loops find out goes here: none of them is left out */

#ifndef __3DS__
int g_extrawork_plant;
static u32 g_runs[XW_N];
u32 extrawork_runs(u32 kind) { return kind < XW_N ? g_runs[kind] : 0; }
#endif

static __attribute__((noinline)) u32 math(u32 rounds) {
    u32 a = 0x2545F491u, b = 0;
    for (; rounds; rounds--) { /* every round needs the one before it */
        a ^= a << 13;
        a ^= a >> 17;
        a ^= a << 5;
        b = b * a + rounds;
    }
    return b;
}

/* whole lines, front to back */
static __attribute__((noinline)) void read_lines(const u32 *p, u32 bytes) {
#ifdef __arm__
    u32 n = bytes >> 5;
    __asm__ volatile("1: subs %1, %1, #1\n\t"
                     "ldmia %0!, {r2-r9}\n\t"
                     "bne 1b" : "+r"(p), "+r"(n) : : "r2", "r3", "r4", "r5", "r6", "r7", "r8", "r9", "cc", "memory");
#else
    u32 s = 0;
    for (const u32 *const e = p + bytes / 4u; p < e; p += 8) s += p[0] ^ p[1] ^ p[2] ^ p[3] ^ p[4] ^ p[5] ^ p[6] ^ p[7];
    g_sink = s;
#endif
}

/* n vertices of 28 bytes, front to back, each stored at once as the TA's walk and the strips' maker store them */
static __attribute__((noinline)) void write_verts(u32 *o, u32 n, u32 seed) {
    u32 v[VERT_WORDS];
    for (u32 i = 0; i < VERT_WORDS; i++) v[i] = seed + i;
#ifdef __arm__
    __asm__ volatile("ldmia %2, {r2-r8}\n\t"
                     "1: subs %1, %1, #1\n\t"
                     "stmia %0!, {r2-r8}\n\t"
                     "bne 1b" : "+r"(o), "+r"(n) : "r"(v) : "r2", "r3", "r4", "r5", "r6", "r7", "r8", "cc", "memory");
#else
    for (; n; n--, o += VERT_WORDS) memcpy(o, v, sizeof v);
#endif
}

/* ta.c strips_make's two passes, strip by strip. Its records were written by the main core all through the picture, so
 * here the strips are spread over the whole of the picture's vertices: step words from one to the next. */
static __attribute__((noinline)) void copy_strips(u32 *out, const u32 *p, u32 step) {
    const u32 zc = 0x7149F2CAu - 0x00800000u;
    u32 dmin = 0xFFFFFFFFu, emin = 0xFFFFFFFFu;
    VertWords *restrict o = (VertWords *)out;
    for (u32 j = 0; j < COPY_STRIPS; j++, p += step) {
        const u32 ns = 6u + (j & 1u);
        for (u32 i = 0; i < ns; i++) {
            const u32 d = p[8 * i + 2] - 0x00800000u, e = zc - d;
            dmin = d < dmin ? d : dmin;
            emin = e < emin ? e : emin;
        }
#define V(q) (*(const VertWords *)(q))
        const u32 *q = p;
        u32 left = ns - 2;
        for (; left >= 2; left -= 2, q += 16) {
            o[0] = V(q); o[1] = V(q + 8); o[2] = V(q + 16);
            o[3] = V(q + 16); o[4] = V(q + 8); o[5] = V(q + 24);
            o += 6;
        }
        if (left) {
            o[0] = V(q); o[1] = V(q + 8); o[2] = V(q + 16);
            o += 3;
        }
#undef V
    }
    g_sink = dmin ^ emin;
}

int extrawork_ready(void) { return g_xw.ready; }

void extrawork_close(void) {
    u32 **const p[] = {&g_xw.nearb, &g_xw.farb, &g_xw.writeb, &g_xw.outb};
    for (u32 i = 0; i < 4; i++) {
        if (*p[i]) g_xw.give(*p[i]);
        *p[i] = NULL;
    }
    g_xw.ready = 0;
}

int extrawork_open(void *(*take)(u32 bytes), void (*give)(void *p), u64 (*tick)(void), u32 ticks_ms) {
    if (g_xw.ready) return 1;
    g_xw.give = give;
    g_xw.nearb = (u32 *)take(NEAR_BYTES);
    g_xw.farb = (u32 *)take(FAR_BYTES * FAR_PIECES);
    g_xw.writeb = (u32 *)take(WRITE_BYTES * WRITE_PIECES);
    g_xw.outb = (u32 *)take(COPY_BYTES);
    g_xw.refused = !g_xw.nearb || !g_xw.farb || !g_xw.writeb || !g_xw.outb;
    if (g_xw.refused) {
        extrawork_close();
        return 0;
    }
    memset(g_xw.nearb, 0x11, NEAR_BYTES);
    memset(g_xw.farb, 0x22, FAR_BYTES * FAR_PIECES);
    g_xw.far_at = g_xw.write_at = 0;
    g_xw.rounds = MATH_TRY;
    if (tick && ticks_ms) {
        u64 best = ~(u64)0;
        for (int i = 0; i < 4; i++) {
            const u64 t0 = tick();
            g_sink = math(MATH_TRY);
            const u64 t = tick() - t0;
            if (t < best) best = t;
        }
        /* a clock that stands still or runs wild (an emulator's) must not make it endless: the most is 800,000 rounds of
         * about ten cycles, five times what 2 ms on a New 3DS take */
        const u64 r = best ? (u64)MATH_TRY * MATH_MS * ticks_ms / best : MATH_TRY;
        g_xw.rounds = r < MATH_TRY ? MATH_TRY : r > 40u * MATH_TRY ? 40u * MATH_TRY : (u32)r;
    }
    g_xw.ready = 1;
    return 1;
}

void extrawork_run(u32 kind, const PvrFrame *f, void (*clean)(void *ctx, const void *p, u32 n), void *ctx) {
    if (!g_xw.ready) return;
#ifndef __3DS__
    if (kind < XW_N) g_runs[kind]++;
#endif
    switch (kind) {
    case XW_MATH: g_sink = math(g_xw.rounds); break;
    case XW_NEAR:
        for (u32 i = 0; i < NEAR_TIMES; i++) read_lines(g_xw.nearb, NEAR_BYTES);
        break;
    case XW_FAR:
        read_lines(g_xw.farb + g_xw.far_at * (FAR_BYTES / 4u), FAR_BYTES);
        g_xw.far_at = (g_xw.far_at + 1u) % FAR_PIECES;
        break;
    case XW_WRITE:
        write_verts(g_xw.writeb + g_xw.write_at * (WRITE_BYTES / 4u), WRITE_VERTS, f->frame_id);
        g_xw.write_at = (g_xw.write_at + 1u) % WRITE_PIECES;
        break;
    case XW_CLEAN:
        write_verts(g_xw.outb, WRITE_VERTS, f->frame_id);
        if (clean) clean(ctx, g_xw.outb, WRITE_BYTES);
        break;
    case XW_COPY: {
        const u32 *p = (const u32 *)(const void *)f->verts;
        u32 words = f->ntris * 3u * VERT_WORDS;
        if (!p || words < COPY_LONGEST) p = g_xw.farb, words = FAR_BYTES / 4u; /* an empty picture */
        const u32 step = (words - COPY_LONGEST) / (COPY_STRIPS - 1u); /* the last strip ends inside */
        copy_strips(g_xw.outb, p, step);
#ifndef __3DS__
        if (g_extrawork_plant && f->ntris) ((PvrVert *)(uintptr_t)f->verts)->col ^= 1u;
#endif
        if (clean) clean(ctx, g_xw.outb, COPY_BYTES);
        break;
    }
    default: break;
    }
}

int extrawork_say(int which, char *line, int size) {
    if (which == 0)
        return g_xw.ready ? snprintf(line, (size_t)size, "keymix: extra work pattern %d kinds %d math %d near %d far %d write %d clean"
                                     " %d copy", EXTRAWORK_PATTERN, XW_MATH, XW_NEAR, XW_FAR, XW_WRITE, XW_CLEAN, XW_COPY)
             : g_xw.refused ? snprintf(line, (size_t)size, "keymix: no extra work: not enough memory for its buffers") : 0;
    return which == 1 && g_xw.ready
               ? snprintf(line, (size_t)size, "keymix: extra work KB read+written: math 0+0 near %u+0 far %u+0 write 0+%u clean 0+%u"
                          " copy %u+%u; math %u rounds, buffers %u KB", (unsigned)(NEAR_BYTES * NEAR_TIMES >> 10),
                          (unsigned)(FAR_BYTES >> 10), (unsigned)((WRITE_BYTES + 512u) >> 10), (unsigned)((WRITE_BYTES + 512u) >> 10),
                          (unsigned)((COPY_READ + 512u) >> 10), (unsigned)((COPY_BYTES + 512u) >> 10), (unsigned)g_xw.rounds,
                          (unsigned)((NEAR_BYTES + FAR_BYTES * FAR_PIECES + WRITE_BYTES * WRITE_PIECES + COPY_BYTES) >> 10))
               : 0;
}
#endif /* KEYMIX_BUILT */

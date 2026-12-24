#pragma once
/* Extra work for the render job: what does a millisecond of work on the second core cost the main core? (The hardware
 * test's keymix=2 and keymix=3; docs/CONSOLE_TESTING.md, "The price of work on another core".)
 *
 * The render job's core has some milliseconds left in every picture, but work that moves there is not free: the cores
 * share the second-level cache and the main memory. The strips' triangles (stripjob, ta.h) took 0.88 ms a picture from
 * the main core and cost it 0.99 ms in the next one. What a millisecond costs depends on what the work does with memory.
 * So, while the key is on, the jobs of three pictures in four get about 2 ms of useless work of one kind at their start,
 * where the strips are made, by a fixed pattern, and tools/reports/keymix.py reads off what the main core lost beside
 * each kind:
 *
 *   1 math    arithmetic in registers, no memory at all: a control, it should cost next to nothing
 *   2 near    reads from the shared cache: the same 64 KB, four times the first-level cache, over and over
 *   3 far     reads 400 KB from the main memory, every line once
 *   4 write   writes 400 KB once, front to back, as 28-byte vertices; the lines leave the caches when others need the
 *             place, some of them later than the next picture
 *   5 clean   the same writing, then the range cleaned for the GPU as the renderer cleans its own (write against clean:
 *             the cleaning)
 *   6 copy    what the strips did: 229 KB of the picture's own vertices, which the main core has just written, read in
 *             strips of six and seven, their triangles (416 KB) written and cleaned. A check: what this costs has to be
 *             near what the strips cost
 *
 * The work writes only to buffers of its own, and reads those and the vertices of the picture whose job it is. So no
 * picture, no sound and no checkpoint can change; the PC runner does the same work on its job thread and shows it
 * (docs/TESTING.md, SA_KEYMIX=3). Nothing of this is in the play app: extrawork.c is empty there. */
#include "core/keymix.h"

/* The kind of work for the job of picture n, 0 none: of every 8 pictures each kind has one and two have none, in an order
 * that changes from block to block. n is the switches' picture number (keymix_pattern), so every run has the same, and the
 * tool has the same few lines. Change EXTRAWORK_PATTERN when this or the work itself changes. */
#define EXTRAWORK_PATTERN 1
enum { XW_NONE, XW_MATH, XW_NEAR, XW_FAR, XW_WRITE, XW_CLEAN, XW_COPY, XW_N };
static inline u32 extrawork_pattern(u32 n) {
    u8 k[8] = {XW_NONE, XW_NONE, XW_MATH, XW_NEAR, XW_FAR, XW_WRITE, XW_CLEAN, XW_COPY};
    u32 h = keymix_hash(n >> 3 | 0x40000000u);
    for (u32 i = 7; i; i--) { /* a shuffle: h / 8! is as good as even */
        const u32 j = h % (i + 1);
        const u8 t = k[i];
        h /= i + 1;
        k[i] = k[j];
        k[j] = t;
    }
    return k[n & 7u];
}

#if KEYMIX_BUILT
#include "core/video/ta.h"

/* Before the game starts. take, give: memory as the renderer's vertices have it (32-byte aligned; NULL when there is none).
 * tick: a clock and its ticks in a millisecond, to make math 2 ms long (NULL: a fixed short count). 1 when all of it is
 * there; 0 leaves nothing behind, and the line of extrawork_say says so. */
int extrawork_open(void *(*take)(u32 bytes), void (*give)(void *p), u64 (*tick)(void), u32 ticks_ms);
int extrawork_ready(void);
/* The work of one kind, on the job's thread, before anything else of the job. f: the job's picture, not yet given back.
 * clean: the renderer's cleaning of a range for the GPU (NULL: none). */
void extrawork_run(u32 kind, const PvrFrame *f, void (*clean)(void *ctx, const void *p, u32 n), void *ctx);
/* The log's lines: 0 the pattern and the kinds, 1 how much each reads and writes, in KB. The length, 0: nothing to say. */
#define EXTRAWORK_LINES 2
int extrawork_say(int which, char *line, int size);
void extrawork_close(void); /* after the last job */
#endif

#ifndef __3DS__
extern int g_extrawork_plant; /* a planted fault: copy changes a vertex of the picture (platform/host/keymix_host.c) */
u32 extrawork_runs(u32 kind); /* how often each kind ran */
#endif

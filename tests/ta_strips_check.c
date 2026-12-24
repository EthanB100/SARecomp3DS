/* Exactness check of ta.c's whole-strip entry ta_strips (host only, no game
 * data): the same pseudo-random TA parameter stream is captured twice, in
 * separate processes,
 *   mode 0: every parameter through ta_strip_vertex or ta_fifo_write (the
 *           way the per-vertex code sends them), and
 *   mode 1: the strips of each 32-byte-vertex polygon through ta_strips
 *           where ta_strip_fast() holds (sometimes after one vertex already
 *           sent, so a strip is open and ta_strips must decline; it also
 *           declines strips of fewer than 2 vertices and a full capture
 *           array, and the program then sends them one by one; where
 *           ta_strip_fast() is false it calls ta_strips once all the same,
 *           which must return 0 by itself),
 * and prints one line per STARTRENDER (a hash of every captured vertex,
 * triangle polygon index, the draw order, the polygons, the z range, the
 * strip ring, capture memory, frame bytes) and at the end an order-sensitive
 * hash of every parameter given to the state log's ta hash (dc_ta_hash_fifo,
 * and the stream ta_area_write hashes before the FIFO). The two outputs must
 * be identical. The stream mixes the vertex formats, sprites, modifier
 * volumes, list types, user clips, full-bright frames, strips of 1 to 256
 * vertices (the strip buffer's length, TXF_MAX), z values at the z range's limits and capture arrays that grow.
 *   clang -O2 -std=gnu11 -w -ffp-contract=off -Isource tests/ta_strips_check.c -o build/hostq/strips.exe
 *   (argv[3]: a seed, another stream the same for every mode)
 *   build/hostq/strips.exe 20000 0 > a.txt; build/hostq/strips.exe 20000 1 > b.txt; cmp a.txt b.txt
 *
 * Modes 2 to 5 check ta_defer (ta.h; the TA's DMA parse without the vertex decode) on the same random streams:
 *   mode 2: the stream goes out in DMA chunks (ta_fifo_dma, g_ta_defer = 1; random cuts, some at a strip or a 64-byte
 *           parameter, some per unit, some through the old ta_fifo_write or ta_strip_vertex): the output must be
 *           identical to mode 0's;
 *   mode 3: the same with the host check (g_ta_defer = 2: every chunk against the old parse, the decode against
 *           the old parse's vertices): must print the same lines as mode 0 and no difference;
 *   mode 4: the render job's protocol (g_ta_job_deferred = 1: the hook completes and releases each frame one render
 *           later), the old parse; mode 5: the same with g_ta_defer = 1: identical to mode 4's.
 *   for m in 0 2 3; do build/hostq/strips.exe 20000 $m > o$m.txt; done; cmp o0.txt o2.txt; cmp o0.txt o3.txt
 *   for m in 4 5; do ...; done; cmp o4.txt o5.txt
 *   (modes 2, 3 and 5 end with ta.c's ta_defer statistics lines, which the others do not print: compare without
 *   them. tests/run.sh does, and requires mode 3's "ta_defer check:" line to count no difference.)
 *
 * Modes 6 to 9 check stripjob (ta.h; the strips' triangles made when the frame is completed) on the same streams: most
 * of the strips that can go through ta_strips, in one call or several, between DMA chunks, units and single vertices:
 *   mode 6: g_ta_stripjob = 1 and g_ta_defer = 1: identical to mode 0's;
 *   mode 7: the same with both host checks (2 and 2): the same lines and no difference in either check line;
 *   mode 8: the render job's protocol with g_ta_stripjob = 1 and the old DMA parse: identical to mode 4's;
 *   mode 9: mode 8 with g_ta_defer = 1.
 * Modes 5, 8 and 9 also look at what the 3DS renderer relies on, and a line says where it does not hold: whatever the
 * completion writes was said to wait at the post (ta_tri_waits; "waits") and lies in the frame's dfr range ("range"); the
 * part of a movie picture the renderer decodes at the post is no less than the finished frame samples (pvr_yuv_need.h;
 * "movie"); and in mode 8 the vertices of a polygon with such a picture are there at the post already ("post"). What
 * waits is wiped at the post, so nothing passes because the capture before had the same triangle there.
 * Modes 0 to 5, without stripjob, end with an error when an arena was allocated all the same.
 * In modes 6 to 9 about half of the runs are built in the memory ta_strips_room gives, as the natives do, some of it
 * written to and left, some with one of the two addresses not the room's.
 *
 * Modes 10 to 14 check stripidx (ta.h; the opaque triangles drawn by index numbers from the arena) on the same streams:
 *   mode 10: g_ta_stripidx = 1 and g_ta_defer = 1, the frame completed before the hook (nobody asks for it by index):
 *            identical to mode 0's;
 *   mode 11: the same with both host checks (2 and 2): the same lines and no difference in either check line;
 *   mode 12: the render job's protocol with g_ta_stripidx = 1 and the old DMA parse. Three frames of four are asked for by
 *            index (ta_frame_by_index), and their triangles are put together from the index numbers of ta_strip_idx.h and
 *            the arena, as the GPU does: identical to mode 4's;
 *   mode 13: mode 12 with g_ta_defer = 1;
 *   mode 14: mode 13 with stripidx and stripjob switched at random from picture to picture (keymix).
 * Modes 12 to 14 have the look of modes 5, 8 and 9 too ("own": a triangle outside the records and the job's range is not in
 * the range ta_frame_strips gives for it), and a GPU that reads the arena of a picture from the moment its job is done
 * until the next picture's is: a line says when what it reads changes meanwhile ("gpu").
 * argv[4] = 1: another stream, the same for every mode, with what the first one lacks: STARTRENDERs in the middle of a
 * capture, a second one of the same capture, TA_LIST_CONT, vertex arrays the GPU still reads, the vertex hooks installed
 * again in the middle of a capture, movie pictures. argv[5]: the arena's allocation fails: 1 always, 2 for two contexts,
 * 3 two times of three. argv[6]: plants a fault in stripjob (ta.c SJ_PLANT 1 to 13) or in stripidx (15 to 21: 15 the
 * vertex hooks do not know the arena, 16 an index number one off, 17 the z range, 18 a record goes on over a gap, 19 the
 * emulation thread's own triangles left out, 20 the records of a frame drawn by index called made, 21 a declined run
 * written over): the comparison must find it. Built with -DTA_STRIP_WORDS and -DTA_STRIP_RECS the arena is small and full
 * in most pictures.
 * argv[7]: modes 5, 8, 9 and 12 to 14 with the job on a second thread, as on a console: 1 it runs as soon as it is posted,
 * beside the next capture; 2 it stops inside the completion, before anything is made, until the emulation thread has begun
 * the next capture, is some polygons into it, or needs the frame back (and has perhaps drawn the same capture once more). A
 * line has the picture as the job made it and the TA as it is when the next render comes: mode 4's, but for the
 * capture's memory (bytes), which depends on which contexts were idle. While it stops there, ta_tri_waits must still say
 * that the triangles wait. Faults 12 and 13 (the context given back, or the records called made, before they are) only
 * show here.
 * argv[8] = 1 (modes 4, 5, 8, 9 and 12 to 14): some frames are given back without being made, as the 3DS's hook does with a
 * small pass (before it joins the job before it) and with a picture whose texture was overwritten (after it), and half of
 * the captures are drawn once more: what such a frame left waiting is made by the next picture of the same capture, or
 * goes with it. argv[6] = 14 plants that a frame given back counts as made.
 * (20,000 iterations, 13,361 renders, 799,257 ta_strips calls and
 * 482,202 declined, and 1,152,301 calls with ta_strip_fast() false that it
 * refused by itself: identical; -O1 and -O2.) Mode 1 prints its call counts
 * on stderr. */
#ifndef TA_SRC
#define TA_SRC "../source/core/video/ta.c"
#endif
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int g_plant;                 /* a planted fault of stripjob (ta.c SJ_PLANT); 0: none */
#define SJ_PLANT(k) (g_plant == (k))
#include "core/video/render_job.h"
static void job_step(int step);     /* the completion says that it begins: the job on a second thread stops there */
#undef render_job_step
#define render_job_step(n) job_step(n)
#include TA_SRC
#include "core/video/pvr_yuv_need.h"
#include "core/video/ta_strip_idx.h"
#ifdef _WIN32
__declspec(dllimport) unsigned __stdcall SetErrorMode(unsigned mode);
__declspec(dllimport) void *__stdcall CreateThread(void *, size_t, unsigned long(__stdcall *)(void *), void *, unsigned long,
                                                   unsigned long *);
__declspec(dllimport) void *__stdcall CreateEventA(void *, int, int, const char *);
__declspec(dllimport) int __stdcall SetEvent(void *);
__declspec(dllimport) unsigned long __stdcall WaitForSingleObject(void *, unsigned long);
#define THREAD_FN(name) static unsigned long __stdcall name(void *arg)
static int thread_start(unsigned long(__stdcall *fn)(void *)) { return CreateThread(NULL, 0, fn, NULL, 0, NULL) != NULL; }
typedef void *Bell;                 /* "look again": rung any number of times, it ends one wait */
static int bell_init(Bell *b) { return (*b = CreateEventA(NULL, 0, 0, NULL)) != NULL; }
static void bell_ring(Bell *b) { SetEvent(*b); }
static int bell_wait(Bell *b) { return WaitForSingleObject(*b, 120000ul) == 0; } /* 0: nobody rang for two minutes */
#else
#include <pthread.h>
#include <time.h>
#define THREAD_FN(name) static void *name(void *arg)
static int thread_start(void *(*fn)(void *)) { pthread_t t; return pthread_create(&t, NULL, fn, NULL) == 0; }
typedef struct Bell { pthread_mutex_t m; pthread_cond_t c; int rang; } Bell;
static int bell_init(Bell *b) { b->rang = 0; return !pthread_mutex_init(&b->m, NULL) && !pthread_cond_init(&b->c, NULL); }
static void bell_ring(Bell *b) { pthread_mutex_lock(&b->m); b->rang = 1; pthread_cond_signal(&b->c); pthread_mutex_unlock(&b->m); }
static int bell_wait(Bell *b) {
    struct timespec end;
    clock_gettime(CLOCK_REALTIME, &end);
    end.tv_sec += 120;
    pthread_mutex_lock(&b->m);
    while (!b->rang && !pthread_cond_timedwait(&b->c, &b->m, &end)) {}
    const int rang = b->rang;
    b->rang = 0;
    pthread_mutex_unlock(&b->m);
    return rang;
}
#endif

static u32 g_regs[0x4000 / 4];
u32 *holly_reg_ptr(u32 addr) { return &g_regs[((addr - 0x005F8000u) & 0x3FFFu) >> 2]; }
static u32 g_irq;
void holly_raise(u32 bits) { g_irq = g_irq * 31u + bits; }
void dc_log(const char *fmt, ...) { (void)fmt; }
int g_state_extra;
static u32 fnv(u32 h, const void *p, size_t n) {
    const u8 *b = (const u8 *)p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 16777619u;
    return h;
}
static u32 g_hashed = 2166136261u;
void dc_ta_hash_fifo(const u32 *p) { g_hashed = fnv(g_hashed, p, 32); }
u64 (*g_prof_clock)(void);
u8 *g_vram;
u8 g_vram_dirty[VRAM_SIZE >> 12];
u32 vram_map32(u32 o) { return o; }
volatile int g_render_job_step;
volatile u32 g_emu_where, g_emu_wakes; /* dc_hw.h: the where-sampler's marker (ta_start_render sets it) */
u8 *g_ram; /* mem.h: local_wanted reads the game's event variable (a zero-filled RAM: no event) */
int sh4_fpu_host_begin(void) { return 0; }
void sh4_fpu_host_end(int s) { (void)s; }

static unsigned g_renders;
static u32 ring_hash(void) { /* the vertices the strip in progress has (the others are dead: nothing reads them before they are written) */
    u32 h = 2166136261u;
    for (int k = 0; k < g_strip_n && k < 2; k++) h = fnv(h, &g_strip[k], sizeof g_strip[k]);
    return fnv(h, &g_strip_n, sizeof g_strip_n);
}
static int g_delay;                 /* modes 4, 5, 8, 9, 12 to 14: the job protocol: the frame is completed and released at
                                     * the next render */
static const PvrFrame *g_held;
static int g_mode;
static const void *g_gpu;           /* the second stream: the vertex array the GPU reads */
static u32 g_ngpu;
static int g_look;                  /* modes 5, 8, 9, 12 to 14: what the held frame was at the post ... */
static PvrVert *g_seen;             /* ... its vertices */
static u8 *g_waits;                 /* ... ta_tri_waits of its triangles (2: not asked) */
typedef struct Movie { u32 tcw, sz, w, h, cols, rows; } Movie;
static Movie g_movie[64];           /* ... and the part it needs of each movie picture */
static u32 g_nmovie, g_nmovies, g_nmovie_late; /* (all of them; of these, needed whole because a triangle waits) */

/* what a render's line says of the picture (arena, nv, asum: a frame drawn by index: what the GPU reads there) */
typedef struct Part { const PvrFrame *f; u32 ntris, op, pt, tr, h; const u32 *arena; u32 nv, asum; char note[96]; } Part;

/* ---- stripidx: the GPU's side ---- */
static int g_idx;                   /* modes 10 to 14 */
static const void *g_pend_arena;    /* the held frame's, from the post on (the emulation thread's) */
static Part g_flight;               /* the picture the GPU draws: the one finished last */
static void *g_dead[8];             /* blocks given back while they are one of these */
static PvrVert *g_res;              /* the job's: a frame's triangles as the GPU draws them */
static u8 *g_isrec;                 /* ... and which of them come from the arena */
static u32 g_nbyidx, g_nown, g_nlent;
static u32 arena_sum(const Part *p) { return fnv(2166136261u, p->arena, (size_t)p->nv * 32); }

/* The triangles of a frame drawn by index: the records' from the arena by their index numbers, the others from verts. */
static const PvrVert *resolve(Part *p) {
    const PvrFrame *const f = p->f;
    TaFrameStrips s;
    p->arena = NULL;
    if (!ta_frame_strips(f, &s)) return f->verts;
    static u16 idx[3 * 65536 + 1];
    g_res = realloc(g_res, ((size_t)f->ntris * 3 + 1) * sizeof(PvrVert));
    g_isrec = realloc(g_isrec, f->ntris + 1);
    memcpy(g_res, f->verts, (size_t)f->ntris * 3 * sizeof(PvrVert));
    memset(g_isrec, 0, f->ntris + 1);
    for (u32 i = 0; i < s.nr; i++) {
        u32 t = s.r[i].tri0, v = (u32)(s.r[i].w - s.v) >> 3;
        for (const u32 *l = s.r[i].l, *const e = i + 1 < s.nr ? s.r[i + 1].l : s.lend; l < e; v += *l++) {
            u16 *const at = idx + ((t ^ i) & 1); /* both alignments */
            const u32 nt = *l - 2;
            if ((u32)(ta_strip_idx(at, v + (g_plant == 16 && t % 97 == 5), nt) - at) != nt * 3) sprintf(p->note, "index: the length\n");
            for (u32 k = 0; k < nt * 3; k++) {
                if (at[k] >= s.nv && g_plant != 16) { sprintf(p->note, "index: %u of %u vertices\n", at[k], s.nv); return g_res; }
                memcpy(&g_res[t * 3 + k], s.v + 8 * (size_t)at[k] + 1, sizeof(PvrVert));
            }
            memset(g_isrec + t, 1, nt);
            t += nt;
        }
    }
    for (u32 t = 0; t < f->ntris && !p->note[0]; t++)
        if (!g_isrec[t] && t - f->dfr_first >= f->dfr_count && t - s.own0 >= s.nown) sprintf(p->note, "own: triangle %u is outside %u + %u\n", t, s.own0, s.nown);
    p->arena = s.v;
    p->nv = s.nv;
    p->asum = arena_sum(p);
    g_nown += s.nown != 0;
    return g_res;
}
/* a frame's job is done: the GPU has drawn the picture before it, and draws this one from now on */
static void gpu_turn(const Part *p) {
    if (g_flight.arena && arena_sum(&g_flight) != g_flight.asum) printf("gpu: the arena changed while it was read\n");
    g_flight = *p;
    g_pend_arena = NULL;
    if (p->arena && arena_sum(p) != p->asum) printf("gpu: the arena changed before it was read\n");
    for (int i = 0; i < 8; i++) if (g_dead[i] && g_dead[i] != g_flight.arena) { free(g_dead[i]); g_dead[i] = NULL; }
}

/* what the completion changed, against the post (hook) */
static void look(Part *p) {
    const PvrFrame *const f = p->f;
    for (u32 t = 0; t < f->ntris; t++) {
        const int in = t - f->dfr_first < f->dfr_count;
        if (p->arena && g_isrec[t]) {
            if (!g_waits[t]) { sprintf(p->note, "waits: triangle %u is drawn by index and was not said to wait\n", t); return; }
            continue;
        }
        if (g_waits[t] == 1 && !in) { sprintf(p->note, "waits: triangle %u was said to wait and was not made\n", t); return; }
        if (!memcmp(&g_seen[t * 3], &f->verts[t * 3], 3 * sizeof(PvrVert))) continue;
        if (!g_waits[t]) { sprintf(p->note, "waits: triangle %u came late and was not said to wait\n", t); return; }
        if (g_mode == 8 && pvr_tex_yuv_scan(f->polys[f->tri_poly[t]].tcw)) { sprintf(p->note, "post: triangle %u of a YUV picture came late\n", t); return; }
        if (!in) { sprintf(p->note, "range: triangle %u is outside %u + %u\n", t, f->dfr_first, f->dfr_count); return; }
    }
    for (u32 i = 0; i < g_nmovie; i++) {
        const Movie *const m = &g_movie[i];
        u32 cols, rows;
        pvr_yuv_need(f, m->tcw, m->sz, m->w, m->h, 1, &cols, &rows);
        if (cols > m->cols || rows > m->rows) { sprintf(p->note, "movie: %u x %u of a picture at the post, %u x %u needed\n", m->cols, m->rows, cols, rows); return; }
    }
}
/* the same, at the post: the emulation thread's */
static void look_first(const PvrFrame *f) {
    g_seen = realloc(g_seen, ((size_t)f->ntris * 3 + 1) * sizeof(PvrVert));
    g_waits = realloc(g_waits, f->ntris + 1);
    g_nmovie = 0;
    for (u32 t = 0; t < f->ntris; t++) {
        const PvrPoly *const p = &f->polys[f->tri_poly[t]];
        const int yuv = pvr_tex_yuv_scan(p->tcw);
        g_waits[t] = f->ntris > 4000 && t % 16 && !yuv ? 2 : (u8)ta_tri_waits(f, t);
        if (g_waits[t] == 1) memset((PvrVert *)&f->verts[t * 3], 0, 3 * sizeof(PvrVert)); /* the slot is still anybody's */
        if (!yuv || !((p->isp >> 25) & 1)) continue;
        u32 i = 0;
        while (i < g_nmovie && (g_movie[i].tcw != p->tcw || g_movie[i].sz != (p->tsp & 0x3F))) i++;
        if (i < g_nmovie || i == sizeof g_movie / sizeof *g_movie) continue;
        g_movie[g_nmovie++] = (Movie){p->tcw, p->tsp & 0x3F, (u32)pvr_tex_w(p->tsp), (u32)pvr_tex_h(p->tsp), 0, 0};
    }
    for (u32 i = 0; i < g_nmovie; i++) { /* after the wipe */
        Movie *const m = &g_movie[i];
        pvr_yuv_need(f, m->tcw, m->sz, m->w, m->h, 1, &m->cols, &m->rows);
        g_nmovies++;
        for (u32 t = 0; t < f->ntris; t++) {
            const PvrPoly *const p = &f->polys[f->tri_poly[t]];
            if (p->tcw == m->tcw && (p->tsp & 0x3F) == m->sz && g_waits[t] == 1) { g_nmovie_late++; break; }
        }
    }
    memcpy(g_seen, f->verts, (size_t)f->ntris * 3 * sizeof(PvrVert));
}
/* the picture's part of the line: the job's (any thread) */
static void part_make(Part *p) {
    const PvrFrame *const f = p->f;
    p->note[0] = 0;
    if (g_delay) ta_frame_order(f);
    const PvrVert *const verts = resolve(p);
    if (g_look && !p->note[0]) look(p);
    u32 h = 2166136261u;
    h = fnv(h, verts, (size_t)f->ntris * 3 * sizeof(PvrVert));
    h = fnv(h, f->tri_poly, (size_t)f->ntris * 4);
    h = fnv(h, f->order, (size_t)(f->n_opaque + f->n_punch + f->n_trans) * 4);
    h = fnv(h, &f->vert_zmin, 4);
    h = fnv(h, &f->vert_zmax, 4);
    u32 np = 0;
    for (u32 t = 0; t < f->ntris; t++) if (f->tri_poly[t] + 1 > np) np = f->tri_poly[t] + 1;
    for (u32 i = 0; i < np; i++) { const PvrPoly *q = &f->polys[i]; h = fnv(h, q, 18); h = fnv(h, q->clip, 8); }
    p->ntris = f->ntris; p->op = f->n_opaque; p->pt = f->n_punch; p->tr = f->n_trans;
    p->h = h;
}
/* the line: the emulation thread's */
static void part_print(const Part *p) {
    u32 b, vb, fl, dr;
    ta_mem_stats(&b, &vb, &fl, &dr);
    fputs(p->note, stdout);
    printf("render %u tris %u op %u pt %u tr %u hash %08X irq %08X ring %08X bytes %u dropped %u fb %u\n", g_renders++,
           p->ntris, p->op, p->pt, p->tr, p->h, g_irq, ring_hash(), b, dr, g_frame_bytes);
}

/* ---- the job on a second thread (argv[7]) ---- */
static int g_two;                   /* 1: it runs as soon as it is posted; 2: it is held inside the completion for a while */
enum { JOB_NONE, JOB_POSTED, JOB_HELD, JOB_DONE };
static int g_job, g_go;             /* atomic: its state; a held one may go on */
static Bell g_to_job, g_to_emu;     /* one of the two changed */
static _Thread_local int g_on_worker;
static Part g_part;                 /* the job's, from the post to the join */
static u32 g_until;                 /* a held job goes on when the capture reaches this many more polygons (0: when it is needed) */
static u32 g_njobs, g_nheld, g_nbeside, g_nagain;

static int job_state(void) { return __atomic_load_n(&g_job, __ATOMIC_ACQUIRE); }
static void job_set(int state, Bell *b) { __atomic_store_n(&g_job, state, __ATOMIC_RELEASE); bell_ring(b); }
static void job_step(int step) {    /* inside ta_frame_order, before it makes anything */
    g_render_job_step = step;
    if (g_two != 2 || !g_on_worker || step != RJ_STEP_DECODE) return;
    job_set(JOB_HELD, &g_to_emu);
    while (!__atomic_load_n(&g_go, __ATOMIC_ACQUIRE)) bell_wait(&g_to_job);
}
THREAD_FN(worker) {
    (void)arg;
    g_on_worker = 1;
    for (;;) {
        while (job_state() != JOB_POSTED) bell_wait(&g_to_job);
        part_make(&g_part);
        ta_frame_release(g_part.f);
        job_set(JOB_DONE, &g_to_emu);
    }
    return 0;
}
static void job_wait(void) {        /* the emulation thread's: until the job says something */
    if (bell_wait(&g_to_emu)) return;
    printf("the job hangs\n");      /* a planted fault may do that: the comparison finds the line */
    exit(3);
}
static void job_go(void) {
    g_until = 0;
    __atomic_store_n(&g_go, 1, __ATOMIC_RELEASE);
    bell_ring(&g_to_job);
}
static void job_join(void) {        /* also the TA's wait for what a job holds (g_ta_job_wait) */
    if (job_state() == JOB_NONE) return;
    job_go();
    while (job_state() != JOB_DONE) job_wait();
}
static void job_post(const PvrFrame *f) {
    static u32 r = 99;              /* its own numbers: the streams are the ones of the other modes */
    if (!g_njobs++) {
        g_ta_job_wait = job_join;
        if (!bell_init(&g_to_job) || !bell_init(&g_to_emu) || !thread_start(worker)) { fprintf(stderr, "no second thread\n"); exit(2); }
    }
    g_part.f = f;
    __atomic_store_n(&g_go, 0, __ATOMIC_RELAXED);
    job_set(JOB_POSTED, &g_to_job);
    if (g_two != 2) return;
    /* it is where it stops, or had nothing to make, before the emulation thread does anything more: what the TA does from
     * here on meets a frame that is half complete, every time */
    while (job_state() == JOB_POSTED) job_wait();
    r ^= r << 13; r ^= r >> 17; r ^= r << 5;
    if (job_state() != JOB_HELD) return;
    g_nheld++;
    g_until = r % 4 == 0 ? 0 : r % 4 == 1 ? 1 : 1 + (r >> 8) % 30;
    /* it has made nothing yet, so what waited at the post waits still: what says "made" (a second STARTRENDER of the capture
     * believes it too) comes after the work */
    for (u32 t = 0; t < f->ntris; t++)
        if (g_waits[t] == 1 && !ta_tri_waits(f, t)) { printf("waits: triangle %u is called made before it is\n", t); break; }
}
static void job_beside(void) {      /* the capture has another polygon */
    if (!g_two) return;
    if (g_until && !--g_until) job_go();
    g_nbeside += job_state() == JOB_POSTED || (job_state() == JOB_HELD && !g_until);
}

static int g_skip;                  /* argv[8] */
static Part g_one;                  /* with one thread: the held frame's, */
static int g_one_made;              /* made and given back already, because the TA needed its slot */
static u32 g_nsmall, g_nclobbered;
static void one_wait(void) {        /* g_ta_job_wait with one thread */
    if (!g_held || g_one_made) return;
    g_one.f = g_held;
    part_make(&g_one);
    ta_frame_release(g_held);
    g_one_made = 1;
}
static void give_back(const PvrFrame *f, const char *why, u32 *n) {
    TaCtx *const c = ((const TaSlot *)f)->ctx;
    if (g_plant == 14 && c) __atomic_store_n(&c->rdone, c->rn, __ATOMIC_RELEASE);
    ta_frame_release(f);
    printf("%s\n", why);
    ++*n;
}
/* the held frame's line, and the frame is the TA's again */
static void finish(const PvrFrame *f) {
    if (g_two) {
        job_join();
        part_print(&g_part);
        gpu_turn(&g_part);
        __atomic_store_n(&g_job, JOB_NONE, __ATOMIC_RELEASE);
        return;
    }
    if (!g_one_made) {
        g_one.f = f;
        part_make(&g_one);
        if (g_delay) ta_frame_release(f);
    }
    g_one_made = 0;
    part_print(&g_one);
    gpu_turn(&g_one);
}
static void hook(const PvrFrame *f) {
    static u32 r = 5;               /* its own numbers too */
    if (g_ngpu++ & 1) g_gpu = f->verts;
    if (!g_delay) { finish(f); return; }
    r = r * 69069u + 1u;
    const u32 how = g_skip ? (r >> 16) % 8 : 8;
    if (how == 0) { give_back(f, "small pass", &g_nsmall); return; } /* the job before it may still run */
    if (g_held) finish(g_held);
    if (how == 1) { g_held = NULL; give_back(f, "overwritten", &g_nclobbered); return; }
    g_held = f;
    if (g_idx) {
        static u32 q = 77;          /* its own numbers too */
        q = q * 69069u + 1u;
        if ((q >> 16) % 4) g_nbyidx += (g_pend_arena = ta_frame_by_index(f)) != NULL;
        g_ta_index_ok = (q >> 20) % 16 != 0;
        if (g_mode == 14) { g_ta_stripidx = (q >> 24) % 4 != 0; g_ta_stripjob = (q >> 26) & 1; }
    }
    if (g_look) look_first(f);
    if (g_two) job_post(f);
}

static u32 rs = 12345;
static u32 rnd(void) { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return rs; }
static u32 rfloat(void) { /* mostly sane floats, some odd bit patterns (z range limits included) */
    u32 k = rnd() % 20;
    if (k == 0) return rnd();
    if (k == 1) return 0;
    if (k == 2) return 0x7149F2CAu + (rnd() % 3) - 1;   /* around 1e30 */
    if (k == 3) return 0x00800000u + (rnd() % 3) - 1;   /* around the smallest normal */
    if (k == 4) return 0x80000000u | (rnd() & 0x7FFFFFFFu);
    float v = (float)(rnd() % 100000) / 97.0f - (k == 5 ? 200.0f : 0.0f);
    u32 b; memcpy(&b, &v, 4); return b;
}

static u32 rs2 = 777;   /* how parameters are sent: never changes what is sent */
static u32 rnd2(void) { rs2 ^= rs2 << 13; rs2 ^= rs2 >> 17; rs2 ^= rs2 << 5; return rs2; }
/* the FIFO as ta_area_write feeds it: the state hash (32-byte stream units, as dc_ta_hash_fifo) first */
static void fifo(const u32 *w, u32 words) {
    if (g_state_extra) for (u32 i = 0; i + 8 <= words; i += 8) dc_ta_hash_fifo(w + i);
    ta_fifo_write(0x10000000u, (const u8 *)w, words * 4);
}
static u32 g_pend[8 * 4096];        /* modes 2, 3, 5, 6, 7, 9: the stream collected, sent in chunks */
static u32 g_npend;
static void dma(const u32 *w, u32 words) { /* ch2_dma's polygon FIFO path: the state hash, then ta_fifo_dma */
    if (g_state_extra) for (u32 i = 0; i + 8 <= words; i += 8) dc_ta_hash_fifo(w + i);
    ta_fifo_dma((const u8 *)w, words * 4);
}
static void flush_pend(void) {
    u32 n = g_npend;
    if (!n) return;
    g_npend = 0;
    switch (rnd2() % 8) {
    case 0: case 1: case 2: case 3: dma(g_pend, n); break;                          /* one chunk */
    case 4: { u32 cut = 8 * (1 + rnd2() % (n / 8)); if (cut > n) cut = n; dma(g_pend, cut); if (n > cut) dma(g_pend + cut, n - cut); break; }
    case 5: for (u32 i = 0; i < n; i += 8) dma(g_pend + i, 8); break;               /* a unit at a time: strips and 64-byte parameters cut */
    case 6: fifo(g_pend, n); break;                                                 /* the old path, as the store queue feeds it */
    default:                                                                         /* single vertices through the direct entry */
        for (u32 i = 0; i < n; i += 8) { if (!ta_strip_vertex(g_pend + i)) fifo(g_pend + i, 8); }
        break;
    }
}
static void send(const u32 *w, u32 words) {
    if (g_mode >= 2 && g_mode != 4 && g_mode != 8 && g_mode != 12) {
        if (g_npend + words > sizeof g_pend / 4) flush_pend();
        memcpy(g_pend + g_npend, w, words * 4);
        g_npend += words;
        if (rnd2() % 14 == 0) flush_pend();
        return;
    }
    if (words == 8 && (rnd2() & 1) && ta_strip_vertex(w)) return;
    fifo(w, words);
}
static void send_vertex(const u32 *w) { if (!ta_strip_vertex(w)) fifo(w, 8); }

static u32 g_buf[6 * 256][8], g_len[64];   /* six strips of up to 256 vertices */
static u64 g_batched, g_refused, g_nofast;

/* the vertex hooks: the arena's allocation fails on demand (argv[5]), a vertex array is busy while "the GPU" reads it */
static int g_oom, g_noom;
static void *tv_alloc(size_t n) {
    if (n == TA_STRIP_BYTES && (g_oom == 1 || (g_oom == 2 && g_noom++ < 2) || (g_oom == 3 && g_noom++ % 3))) return NULL;
    return malloc(n);
}
static int tv_arena(const void *p) { return p && (p == g_pend_arena || p == g_flight.arena); }
static int tv_busy(const void *p) { return p == g_gpu || (tv_arena(p) && g_plant != 15); }
static void tv_release(void *p) { /* an arena the GPU reads, or is about to, lives on until it has been read (gpu_turn) */
    if (tv_arena(p)) for (int i = 0; i < 8; i++) if (!g_dead[i]) { g_dead[i] = p; g_nlent++; return; }
    free(p);
}
static const TaVertHooks g_hooks = {tv_alloc, tv_release, tv_busy};

/* modes 6 to 9: k strips, one after the other from g_buf[at] on: runs of them through ta_strips, some vertex by vertex */
static u64 g_placed;
static void send_runs(u32 at, const u32 *len, u32 k) {
    for (u32 j = 0; j < k;) {
        const u32 g = 1 + rnd2() % (k - j);
        u32 n = 0;
        for (u32 i = 0; i < g; i++) n += len[j + i];
        const u32 (*w)[8] = (const u32 (*)[8])g_buf[at];
        const u32 *l = len + j;
        int there = 0;
        if (rnd2() % 2) { /* built in place */
            static u32 junk[64];
            u32 *rl = junk;
            u32 (*const rw)[8] = ta_strips_room(&rl);
            if ((rw == NULL) != (rl == junk)) { printf("ta_strips_room: one of the two only\n"); }
            if (rw) for (u32 i = 0; i < 40; i++) { rw[rnd2() % TA_STRIPS_ROOM][rnd2() & 7] = rnd2(); rl[rnd2() % (TA_STRIPS_ROOM / 2)] = rnd2(); }
            if (rw && n <= TA_STRIPS_ROOM && rnd2() % 8) {
                const u32 how = rnd2() % 8; /* 0: only the vertices in place, 1: only the lengths */
                if (how != 1) { memcpy(rw, w, n * 32u); w = (const u32 (*)[8])rw; there = 1; }
                if (how != 0) { memcpy(rl, l, g * 4u); l = rl; }
                g_placed++;
            }
        }
        const int asked = rnd2() % 6 != 0;
        if (asked && ta_strips(w, l, g)) g_batched++;
        else { g_refused++; for (u32 i = 0; i < n; i++) send_vertex(w[i]); }
        if (there && asked && memcmp(w, g_buf[at], n * 32u)) printf("ta_strips_room: a run is not readable any more\n");
        at += n;
        j += g;
    }
}

int main(int argc, char **argv) {
    int iters = argc > 1 ? atoi(argv[1]) : 2000;
    g_mode = argc > 2 ? atoi(argv[2]) : 0;
    if (argc > 3) { /* a seed: another stream (the same for every mode) */
        rs = rs * 2654435761u + (u32)atoi(argv[3]) * 40503u + 1u;
        rs2 = rs2 * 2246822519u + (u32)atoi(argv[3]) * 7u + 3u;
        if (!rs) rs = 1;
        if (!rs2) rs2 = 1;
    }
    const int more = argc > 4 && atoi(argv[4]);     /* the second stream */
    g_oom = argc > 5 ? atoi(argv[5]) : 0;
    g_plant = argc > 6 ? atoi(argv[6]) : 0;
    g_two = argc > 7 ? atoi(argv[7]) : 0;
    g_skip = argc > 8 ? atoi(argv[8]) : 0;
#ifdef _WIN32
    SetErrorMode(0x8003u); /* a planted fault that crashes ends the program, with no window */
#endif
    g_vram = calloc(VRAM_SIZE, 1);
    g_ram = calloc(RAM_SIZE, 1);
    g_pvr_render_hook = hook;
    g_idx = g_mode >= 10;
    g_delay = g_mode == 4 || g_mode == 5 || g_mode == 8 || g_mode == 9 || g_mode >= 12;
    g_look = g_delay && g_mode != 4;
    if (!g_look) g_two = 0;
    g_ta_job_deferred = g_delay;
    if (g_skip && g_delay && !g_two) g_ta_job_wait = one_wait;
    g_ta_defer = g_mode == 3 || g_mode == 7 || g_mode == 11 ? 2
                 : (g_mode == 2 || g_mode == 5 || g_mode == 6 || g_mode == 9 || g_mode == 10 || g_mode >= 13) ? 1 : 0;
    const int rec = g_mode >= 6;
    g_ta_stripjob = g_mode == 7 ? 2 : rec && !g_idx;
    g_ta_stripidx = g_mode == 11 ? 2 : g_idx;
    if (more || g_oom || g_idx) ta_set_vert_hooks(&g_hooks);
    static const u32 pcws[] = {0x0Au, 0x0Eu, 0x0Bu, 0x08u, 0x02u, 0x00u, 0x18u, 0x28u, 0x2Cu, 0x1Au, 0x48u,
                               0x0Au, 0x0Au, 0x0Au, 0x0Eu, 0x0Au};
    for (int it = 0; it < iters; it++) {
        g_regs[(0x005F8128u - 0x005F8000u) >> 2] = (rnd() & 1) << 20;
        g_regs[(0x005F8020u - 0x005F8000u) >> 2] = (rnd() & 1) << 20;
        g_regs[(0x005F8098u - 0x005F8000u) >> 2] = rnd() & 1;
        g_regs[(0x005F813Cu - 0x005F8000u) >> 2] = 0x000E0013u;
        g_pvr_fullbright = (rnd() % 50) == 0;
        g_state_extra = (rnd() % 7) == 0;
        flush_pend();
        ta_list_init();
        int lists = 1 + rnd() % 4;
        for (int l = 0; l < lists; l++) {
            if (more && rnd() % 12 == 0) { flush_pend(); ta_list_cont(); }
            if (more && it % 500 == 250) { /* the arrays and the arena move with strips waiting in them */
                flush_pend();
                if (g_held) { finish(g_held); g_held = NULL; }
                ta_set_vert_hooks(&g_hooks);
            }
            u32 lt = rnd() % 5;
            int polys = 1 + rnd() % (it % 10 == 0 ? 2000 : 20);
            for (int p = 0; p < polys; p++) {
                job_beside();
                u32 g[16];
                for (int i = 0; i < 16; i++) g[i] = rfloat();
                u32 pc = pcws[rnd() % (sizeof pcws / sizeof pcws[0])];
                int sprite = (rnd() % 12) == 0;
                g[0] = (sprite ? 0xA0000000u : 0x80000000u) | (lt << 24) | pc;
                const int movie = more && rnd() % 8 == 0;
                if (movie) { /* a scan-order YUV picture, 8 to 64 texels a side, mostly clamped */
                    g[2] = (g[2] & ~0x1803Fu) | (rnd() & 0x1Bu) | (rnd() % 6 ? 0x18000u : (rnd() & 3) << 15);
                    g[3] = 0x1C000000u | (rnd() & 3);
                }
                if (rnd() % 30 == 0) { u32 c[8] = {0x20000000u, 0, 0, 0, rnd(), rnd(), rnd(), rnd()}; send(c, 8); }
                u32 gsz = 32;
                if (!sprite) {
                    int col = (pc >> 4) & 3, tex = (pc >> 3) & 1, ofs = (pc >> 2) & 1, vol = (pc >> 6) & 1;
                    if (lt == 1 || lt == 3) gsz = 32;
                    else if (vol) gsz = col == 2 ? 64 : 32;
                    else gsz = (col == 2 && tex && ofs) ? 64 : 32;
                }
                send(g, gsz / 4);
                u32 vsz = 32;
                if (sprite || lt == 1 || lt == 3) vsz = 64;
                else {
                    int col = (pc >> 4) & 3, tex = (pc >> 3) & 1, vol = (pc >> 6) & 1;
                    vsz = !tex ? 32 : vol ? 64 : col == 1 ? 64 : 32;
                }
                int strips = 1 + rnd() % 6;
                /* the strips of this polygon: built first, then sent per vertex (mode 0) or, in
                 * mode 1 while ta_strip_fast(), through ta_strips (one vertex first sometimes, so
                 * that a strip is open and ta_strips must refuse) */
                u32 nvall = 0, ns = 0;
                for (int s = 0; s < strips; s++) {
                    int nv = sprite ? 1 : 1 + rnd() % (rnd() % 8 == 0 ? (rnd() % 8 == 0 ? 256 : 60) : 9);
                    g_len[ns++] = (u32)nv;
                    for (int v = 0; v < nv; v++) {
                        u32 *w = g_buf[nvall++];
                        for (int i = 0; i < 8; i++) w[i] = rfloat();
                        if (movie) { const float uv[2] = {(float)(rnd() % 1000) / 1000.0f, (float)(rnd() % 1000) / 1000.0f}; memcpy(&w[4], uv, 8); }
                        w[0] = 0xE0000000u | ((v == nv - 1) ? 0x10000000u : 0) | (rnd() & 0x0F000000u);
                    }
                }
                u32 start = 0;
                int batch = g_mode == 1 && vsz == 32 && ta_strip_fast();
                if (rec && vsz == 32 && rnd2() % 5) { flush_pend(); batch = ta_strip_fast(); } /* the header must be there */
                if (batch && rnd2() % 8 == 0) { send_vertex(g_buf[0]); start = 1; }
                if (batch) {
                    /* the strips after `start` (the first one shortened by the vertex already sent) */
                    u32 lens[64], k = 0, acc = 0;
                    for (u32 j = 0; j < ns; j++) { u32 L = g_len[j]; if (acc < start) { u32 d = start - acc < L ? start - acc : L; L -= d; acc += d; } if (L) lens[k++] = L; }
                    if (rec) send_runs(start, lens, k);
                    else if (k && ta_strips((const u32 (*)[8])g_buf[start], lens, k)) g_batched++;
                    else { g_refused++; for (u32 i = start; i < nvall; i++) send_vertex(g_buf[i]); }
                } else {
                    if (g_mode == 1 && vsz == 32 && !ta_strip_fast()) { /* ta_strips must refuse (0) by itself here */
                        if (ta_strips((const u32 (*)[8])g_buf[0], g_len, ns)) { fprintf(stderr, "ta_strips took a stream with ta_strip_fast() false\n"); return 2; }
                        g_nofast++;
                    }
                    for (u32 i = start; i < nvall; i++) {
                        if (vsz == 64) { u32 w2[16]; memcpy(w2, g_buf[i], 32); for (int q = 8; q < 16; q++) w2[q] = rfloat(); if (rnd2() & 1) { send(w2, 8); send(w2 + 8, 8); } else send(w2, 16); }
                        else send(g_buf[i], 8);
                    }
                }
                if (more && rnd() % 400 == 0) { flush_pend(); ta_start_render(); } /* in the middle: the capture goes on without a TA_LIST_INIT */
            }
            u32 e[8] = {0};
            send(e, 8);
        }
        flush_pend();
        const int drawn = rnd() % 3 != 0;
        if (drawn) ta_start_render();
        if (more && rnd() % (g_skip ? 2 : 6) == 0) { g_nagain += drawn && job_state() == JOB_HELD; ta_start_render(); } /* the same capture once more */
    }
    flush_pend();
    if (g_held) { finish(g_held); g_held = NULL; }
    printf("hashed %08X ring %08X\n", g_hashed, ring_hash());
    if (g_look) fprintf(stderr, "movie pictures: %u, of them %u with a triangle that waits\n", g_nmovies, g_nmovie_late);
    if (g_two) {
        TaJobStats js;
        ta_job_stats(&js);
        fprintf(stderr, "two threads: %u jobs, %u held inside, %u polygons sent beside a running one, %u captures drawn again under a "
                "held one; waits %u, clashes %u, forced %u\n", g_njobs, g_nheld, g_nbeside, g_nagain, js.waits, js.clashes, js.forced);
    }
    if (g_skip) fprintf(stderr, "given back unmade: %u small passes, %u overwritten\n", g_nsmall, g_nclobbered);
    if (g_idx) fprintf(stderr, "by index: %u frames, %u with triangles of the emulation thread's own, %u arenas given back while read\n",
                       g_nbyidx, g_nown, g_nlent);
    fprintf(stderr, "mode %d: batched %llu, refused %llu, refused with ta_strip_fast() false %llu, built in place %llu\n", g_mode,
            (unsigned long long)g_batched, (unsigned long long)g_refused, (unsigned long long)g_nofast, (unsigned long long)g_placed);
    TaJobStats end;
    ta_job_stats(&end);
    if (!rec && end.strip_buf_kb) { printf("an arena is held without stripjob: %u KB\n", end.strip_buf_kb); return 3; }
    return 0;
}

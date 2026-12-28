/* PowerVR2 tile accelerator front end.
 *
 * Parses the 32/64-byte parameter stream the game pushes into the TA FIFO:
 * raises the list-end interrupts and captures every list into a per-buffer
 * context (keyed by TA_ISP_BASE, like the real param memory). STARTRENDER
 * picks the context that PARAM_BASE names, builds a PvrFrame (triangles with
 * resolved colours in draw order plus a snapshot of the PVR registers) and
 * hands it to the platform renderer through g_pvr_render_hook. */
#include "core/video/ta.h"
#include "core/video/ta_cull.h"
#include "core/hw/dc_hw.h"
#include "core/hw/mem.h"
#include "core/video/render_job.h"
#include "core/game/sa_vars.h"
#include "core/sh4.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define LIST_NONE 7

void (*g_pvr_render_hook)(const PvrFrame *frame);
int g_pvr_fullbright;

/* ---- capture contexts ------------------------------------------------------ */

/* The parser's state as a record (ta_defer, "Deferred DMA chunks" below): what a chunk's walk starts from. */
typedef struct TaParse {
    int list_type, vertex_size, poly_idx, is_sprite, is_modvol, strip_n;
    u32 pcw;
    u32 face[4], face_ofs[4], sprite_col, sprite_ofs;
    u16 uclip[4];
} TaParse;

/* A DMA chunk kept for the job: its units in the context's buffer, the parser state at its start, the first of its
 * reserved triangle slots and how many of them are stored (the capture's limits can leave the rest out), where its
 * polygon verdicts start (TaCtx.hv). */
typedef struct TaChunk {
    u32 off, units;     /* in TaCtx.dbuf, in 32-byte units */
    u32 tri0, stored;
    u32 hv0;
    TaParse init;
#ifndef __3DS__
    u32 chk_zlo, chk_zhi; /* the host check: the old parse's z range of this chunk */
#endif
} TaChunk;
#define TA_DEFER_CHUNKS 8
#define TA_DEFER_BUF_MAX (3u * 1024u * 1024u) /* bytes a context keeps for chunks; more goes the old way */

/* stripjob and stripidx ("Strip records" below): whole strips whose triangles the job makes, or nobody. A record
 * (TaStripRec, ta.h) says which slots they have. The arena is counted in words, not vertices: a thinner form of a vertex
 * can follow, its number a word of the record, strips of another form another record. */
#ifndef TA_STRIP_WORDS /* (tests/ta_strips_check.c also builds with a small arena) */
#define TA_STRIP_WORDS (8u * 32768u)            /* a context's arena: room for 32,768 vertex parameters of 32 bytes (the largest
                                                   picture met has 28,542) ... */
#define TA_STRIP_RECS 1024u                     /* ... for the records (301); what does not fit goes the old way ... */
#endif
#define TA_STRIP_LENS (TA_STRIP_WORDS / 16u)    /* ... and for the strips' lengths: a strip has 2 vertices or more, so these never run out first */
#ifdef __3DS__
#define TA_STRIP_BYTES (TA_STRIP_WORDS * 4u + TA_STRIP_LENS * 4u + TA_STRIP_RECS * (u32)sizeof(TaStripRec))
#else /* the host check: the polygon of each strip */
#define TA_STRIP_BYTES (TA_STRIP_WORDS * 4u + TA_STRIP_LENS * 8u + TA_STRIP_RECS * (u32)sizeof(TaStripRec))
#endif
#define TA_STRIP_RETRY 600 /* stripidx: the captures a context goes without an arena before it asks for one again */
#ifndef TA_STRIP_AGE
#define TA_STRIP_AGE 8u    /* a capture this many TA_LIST_INITs old gives its arena up to a context that needs one */
#endif
const u32 g_ta_strip_block = TA_STRIP_BYTES;

typedef struct TaCtx {
    u32 key;
    int used;
    u32 stamp;
    int busy;       /* frames that read this context's arrays (until ta_frame_release), atomic: the TA never captures into it */
    int rendered;   /* a STARTRENDER drew it since its TA_LIST_INIT */
    u32 tris_at_render; /* ntris when the last STARTRENDER drew it */
    PvrPoly *polys; u32 npolys, cap_polys;
    PvrVert *verts; u32 *tri_poly; u32 ntris, cap_tris;
    u32 zlo, zhi;   /* range of the drawn vertices' z as float bits (see PvrFrame) */
    /* ta_defer: the chunks kept since the TA_LIST_INIT. dn is the emulation thread's until the first STARTRENDER that
     * holds the context; ddone (atomic) counts the chunks whose vertices are decoded (zlo/zhi include them then). */
    u32 *dbuf; u32 dcap;            /* units (8 words each) */
    u32 dunits;                     /* units used */
    u8 *hv; u32 hv_n, hv_cap;       /* one byte per polygon header the walk met: 1 = a polygon record was made */
    TaChunk dch[TA_DEFER_CHUNKS];
    u32 dn, ddone;
    /* stripjob, stripidx: the arena (one block from the vertex hooks, NULL until the context first needs it, then kept; one
     * the GPU still reads is given back for another at the TA_LIST_INIT) and what of it is used since then. The emulation
     * thread's until the first STARTRENDER that holds the context, read-only from then on; rdone (atomic) counts the
     * records whose triangles are made (zlo/zhi include them then). */
    int ix;                         /* stripidx: this capture's opaque triangles go into the arena (settled at its start) */
    u32 *sv;                        /* the block: vertex parameters, strip lengths, records */
    u32 *svt, *slt;                 /* the first free word of the vertices and of the lengths */
    u32 swl;                        /* words left for vertices (0 with no arena) */
    u32 rend;                       /* the slot after the last record's triangles (0xFFFFFFFF: no record) */
    TaStripRec *sr; u32 rn, rdone;  /* records */
    int snomem;                     /* an arena could not be allocated: not tried again (stripidx: for so many captures) */
    /* ta_defer and stripjob: the slots the completion wrote (PvrFrame.dfr_first/dfr_count of every frame of this
     * capture), the completing thread's while the context is held */
    u32 jfirst, jcount;
} TaCtx;

#ifndef SJ_PLANT /* the faults tests/ta_strips_check.c plants in stripjob (its argument PLANT): none here */
#define SJ_PLANT(k) 0
#endif

static inline void strips_clear(TaCtx *c) {
    c->ix = 0;
    c->svt = c->sv;
    c->slt = c->sv ? c->sv + TA_STRIP_WORDS : NULL;
    c->swl = c->sv ? TA_STRIP_WORDS : 0;
    c->rend = 0xFFFFFFFFu;
    c->rn = 0;
    if (!SJ_PLANT(1)) __atomic_store_n(&c->rdone, 0, __ATOMIC_RELAXED);
}

static inline void ctx_clear(TaCtx *c) {
    c->rendered = 0;
    c->npolys = 0;
    c->ntris = 0;
    c->zlo = 0xFFFFFFFFu;
    c->zhi = 0;
    c->dunits = 0;
    c->hv_n = 0;
    c->dn = 0;
    __atomic_store_n(&c->ddone, 0, __ATOMIC_RELAXED);
    strips_clear(c);
    c->jfirst = c->jcount = 0;
}

#define TA_CTX_N 4
#define TA_MAX_TRIS (256u * 1024u)
#define TA_MAX_POLYS (64u * 1024u)

static TaCtx g_ctx[TA_CTX_N];
static TaCtx *g_cur;
static u32 g_stamp;

/* The frames STARTRENDER builds (see "Render job" below): two slots, so the next STARTRENDER can fill one while
 * a job still reads the other. The PvrFrame is the slot's first member: the hook's PvrFrame * is the slot. */
typedef struct TaSortParams {
    int mode;           /* g_ta_tsort clamped to 0..3 */
    int local;          /* the local-pair pass runs for this frame (local_wanted(): it reads the game's event variable) */
    int sum_only;       /* host SA_PVR_SORT_SUM */
    f32 w, h;           /* the render area (GLOB_TILE_CLIP) */
    TaCull cull;        /* the cull rectangle's edges as float bits (ta_cull.h): max(W, 640) and max(H, 480), the
                         * sides widened by g_ta_cull_xpad's margin in a frame drawn as a 3D pair */
} TaSortParams;
typedef struct TaSlot {
    PvrFrame f;
    TaCtx *ctx;         /* the context whose arrays f points into (held: ctx->busy) */
    TaSortParams sp;
    int sort;           /* auto-sort mode (ISP_FEED_CFG bit 0 clear) */
    int busy;           /* atomic: 1 from the STARTRENDER that filled the slot until ta_frame_release */
    int zpend;          /* the frame's vert_zmin/zmax wait for the context's deferred chunks and strip records (ta_frame_order sets them) */
    int byidx;          /* stripidx: the renderer draws this frame by index (ta_frame_by_index): the records stay as they are */
#ifdef PVR_RJ_VERIFY
    int vd_set;         /* the verify build: the first completion made chunks [vd_from, dn) and records [vd_rfrom, rn) and kept the digest of the result */
    u32 vd_from, vd_rfrom, vd_dig;
#endif
} TaSlot;
static TaSlot g_slot[2];
static int g_slot_cur;  /* the slot the last STARTRENDER filled */
/* tools/research/ta_sort_check.c (TA_SORT_CHECK) reads the frame being built */
#define g_frame (g_slot[g_slot_cur].f)
static u32 g_frame_id;

/* Job-owned (the draw order and its sort memory, below): written by ta_frame_order, on whichever thread runs
 * it, and by nobody else; ownership passes with g_order_owner (the slot whose job has them). */
static u32 *g_order; static u32 g_cap_order;
static TaSlot *g_order_owner;
static TaJobStats g_jst;
int g_ta_job_deferred;
void (*g_ta_job_wait)(void);
#ifndef SA_TA_DEFER_DEFAULT
#define SA_TA_DEFER_DEFAULT 0 /* host test builds (-DSA_TA_DEFER_DEFAULT=1): the gates run with the env cleared */
#endif
int g_ta_defer = SA_TA_DEFER_DEFAULT;
int g_ta_pld = 1;
#ifndef SA_STRIPJOB_DEFAULT
#define SA_STRIPJOB_DEFAULT 0 /* the same for stripjob (-DSA_STRIPJOB_DEFAULT=1) */
#endif
int g_ta_stripjob = SA_STRIPJOB_DEFAULT;
#ifndef SA_STRIPIDX_DEFAULT
#define SA_STRIPIDX_DEFAULT 0 /* the same for stripidx (-DSA_STRIPIDX_DEFAULT=1) */
#endif
int g_ta_stripidx = SA_STRIPIDX_DEFAULT;
int g_ta_index_ok = 1;
void ta_job_stats(TaJobStats *s) {
    *s = g_jst;
    u32 units = 0, arenas = 0;
    for (int i = 0; i < TA_CTX_N; i++) { units += g_ctx[i].dcap; arenas += g_ctx[i].sv != NULL; }
    s->defer_buf_kb = units >> 5; /* units of 32 bytes */
    s->strip_buf_kb = arenas * (TA_STRIP_BYTES >> 10);
    s->strip_vcap = TA_STRIP_WORDS / 8u;
    s->strip_rcap = TA_STRIP_RECS;
}

/* Capture memory and losses (renderer input only; emulation is unaffected).
 * g_ta_bytes counts all capture buffers the contexts hold (polygons,
 * triangle -> polygon index, vertex arrays); g_ta_vert_bytes the
 * vertex-array part, which lives wherever the vertex hooks put it (the 3DS
 * GPU path: linear memory, not the heap). These are the emulation thread's.
 * The job's memory (draw order, sort buffer) is counted apart, by the job: g_job_bytes, g_job_fails, and
 * a log line the emulation thread writes (a job never logs). */
static u32 g_ta_bytes, g_ta_vert_bytes, g_ta_fails, g_ta_dropped;
static u32 g_job_bytes, g_job_fails;
static struct { const char *what; u32 bytes; } g_job_fail_log;
void ta_mem_stats(u32 *bytes, u32 *vert_bytes, u32 *fails, u32 *dropped) {
    *bytes = g_ta_bytes + g_job_bytes;
    *vert_bytes = g_ta_vert_bytes;
    *fails = g_ta_fails + g_job_fails;
    *dropped = g_ta_dropped;
}

/* A context taken for a new capture: if triangles came into it after its last STARTRENDER (a strip that went on with
 * no TA_LIST_INIT) that is counted (TaJobStats.late_tris), then it is cleared. */
static void ctx_reuse(TaCtx *c) {
    if (c->rendered && c->ntris != c->tris_at_render) g_jst.late_tris++;
    ctx_clear(c);
}

static void ta_alloc_failed(const char *what, u32 bytes) {
    if (g_ta_fails++ < 8) dc_log("ta: out of memory growing %s to %u bytes (capture %u bytes)\n", what, bytes, g_ta_bytes + g_job_bytes);
}
/* The same from the job part: counted, written for the emulation thread's next STARTRENDER to log. */
static void job_alloc_failed(const char *what, u32 bytes) {
    g_job_fail_log.bytes = bytes;
    __atomic_store_n(&g_job_fail_log.what, what, __ATOMIC_RELEASE);
    __atomic_fetch_add(&g_job_fails, 1u, __ATOMIC_RELAXED);
}

/* Vertex array storage (ta.h); malloc/free unless the platform installs hooks. */
static void *vert_malloc(size_t bytes) { return malloc(bytes); }
static TaVertHooks g_vh = {vert_malloc, free, NULL};
static void ctx_strips_now(TaCtx *c);
static void loose_end(int capture);

void ta_set_vert_hooks(const TaVertHooks *hooks) {
    TaVertHooks old = g_vh;
    g_vh = *hooks;
    /* move arrays made with the previous allocator */
    for (int i = 0; i < TA_CTX_N; i++) {
        TaCtx *c = &g_ctx[i];
        if (c->sv) { /* the arena is not moved: its strips become triangles here, the next ones get a new arena */
            ctx_strips_now(c);
            old.release(c->sv);
            c->sv = NULL;
            strips_clear(c);
            if (c == g_cur) loose_end(1); /* (a list open in it goes on the old way) */
        }
        c->snomem = 0;
        if (!c->verts) continue;
        PvrVert *nv = (PvrVert *)g_vh.alloc((size_t)c->cap_tris * 3 * sizeof(PvrVert));
        if (nv) memcpy(nv, c->verts, (size_t)c->ntris * 3 * sizeof(PvrVert));
        else {
            ta_alloc_failed("vertices (moving to the new allocator)", c->cap_tris * 3 * (u32)sizeof(PvrVert));
            /* the next growth starts from 0 and counts both arrays again */
            g_ta_bytes -= c->cap_tris * (u32)(3 * sizeof(PvrVert) + sizeof(u32));
            g_ta_vert_bytes -= c->cap_tris * (u32)(3 * sizeof(PvrVert));
            c->cap_tris = c->ntris = 0;
        }
        old.release(c->verts);
        c->verts = nv;
    }
}

/* ---- parser state --------------------------------------------------------- */

static int g_list_type = LIST_NONE;
static int g_vertex_size = 32;      /* bytes per vertex parameter in the current object */
static int g_global_size = 32;
static u32 g_pbuf[16];              /* assembles 64-byte parameters */
static int g_pbuf_words;
static u32 g_frame_lists, g_frame_bytes;
static u32 g_stat_lists, g_stat_bytes;

static u32 g_pcw;                   /* PCW of the current global parameter */
static int g_poly_idx = -1;         /* current polygon in g_cur */
static int g_is_sprite, g_is_modvol;
static u32 g_face[4], g_face_ofs[4];/* intensity-mode face colours (A, R, G, B), float bits */
static u32 g_sprite_col, g_sprite_ofs;
static u16 g_uclip[4];
static PvrVert g_strip[2];
static int g_strip_n;

/* The parser takes a 32-byte vertex parameter the way ta_strip_vertex's
 * inline path does (see there): no 64-byte half pending, 32-byte vertices,
 * a polygon (not a sprite or modifier volume) with Gouraud shading, packed
 * colour, 32-bit UVs and a texture, in a list STARTRENDER draws. A function
 * of the variables it reads, recomputed after every change of them (ta_reset,
 * ta_list_cont, ta_param, ta_fifo_write's 64-byte half).
 *
 * stripidx: g_ix is 1 while the capture in progress is one of that kind and
 * was not drawn yet. Only then can g_loose be 1: the current polygon's
 * triangles go into the arena (an opaque polygon without a scan-order YUV
 * picture). g_vfast is 2 then: such vertices have a path of their own
 * (loose_vertex), so what the others cost does not change. */
static int g_vfast, g_loose, g_ix;
static __attribute__((noinline)) void loose_update(void) {
    g_loose = g_list_type == PVR_LIST_OPAQUE && g_poly_idx >= 0 && !pvr_tex_yuv_scan(g_cur->polys[g_poly_idx].tcw);
    g_vfast <<= g_loose;
}
static void vfast_update(void) {
    g_vfast = g_pbuf_words == 0 && g_vertex_size == 32 && g_poly_idx >= 0 && !g_is_sprite && !g_is_modvol &&
              (g_pcw & 0x7Bu) == 0x0Au && ((0x15u >> (g_list_type & 7)) & 1);
    if (g_ix) loose_update();
}
/* The rest of this capture, or of this polygon, goes the old way (stripidx). */
static void loose_end(int capture) {
    if (capture) g_ix = 0;
    g_loose = 0;
    if (g_vfast == 2) g_vfast = 1;
}

void ta_reset(void) {
    g_list_type = LIST_NONE;
    g_vertex_size = 32;
    g_global_size = 32;
    g_pbuf_words = 0;
    g_poly_idx = -1;
    g_strip_n = 0;
    vfast_update();
}

/* The emulation thread waits for the platform's render jobs (g_ta_job_wait). With none installed nothing can be
 * in flight: a slot still held then is a hook that never called ta_frame_release, and is released by force. */
static void ta_wait_jobs(void) {
    g_jst.waits++;
    if (g_ta_job_wait) g_ta_job_wait();
}

static inline int ctx_is_busy(const TaCtx *c) { return __atomic_load_n(&c->busy, __ATOMIC_ACQUIRE) != 0; }

/* The context for a TA_ISP_BASE key. create = 0 (STARTRENDER): the context holding that key's capture, also
 * while a job reads it (a second render of the same capture). create = 1 (TA_LIST_INIT): a context to capture
 * into; the one with that key is reused only when no job reads it, else it gives up the key (a job still holds
 * its arrays, which nobody may write) and the oldest idle one is taken. A context held by a job is never the
 * oldest. With the platform running no jobs (g_ta_job_deferred 0) busy is 0 whenever this runs and the choice is
 * what it was before the render job existed. */
static TaCtx *ctx_for_key(u32 key, int create) {
    TaCtx *oldest = NULL;
    for (int i = 0; i < TA_CTX_N; i++) {
        TaCtx *c = &g_ctx[i];
        const int busy = ctx_is_busy(c);
        if (c->used && c->key == key) {
            if (!busy || !create) return c;
            c->used = 0; /* held by a job: the key now belongs to the capture that starts */
        }
        if (busy) continue;
        if (!oldest || !c->used || (oldest->used && c->stamp < oldest->stamp)) oldest = c;
    }
    if (!create) return NULL;
    if (!oldest) { /* every context is held (two frames hold one each, so only a hook that did not join gets here) */
        ta_wait_jobs();
        for (int i = 0; i < TA_CTX_N; i++) {
            TaCtx *c = &g_ctx[i];
            if (ctx_is_busy(c)) continue;
            if (!oldest || !c->used || (oldest->used && c->stamp < oldest->stamp)) oldest = c;
        }
        if (!oldest) { /* still held (a hook that never releases): the pre-job behaviour, and a line to say so */
            if (!g_jst.forced++) dc_log("ta: every capture context is held by a frame: capturing into context 0\n");
            oldest = &g_ctx[0];
        }
    }
    oldest->used = 1;
    oldest->key = key;
    ctx_reuse(oldest);
    return oldest;
}

#ifndef __3DS__
static int g_sj_env_done;
static void ta_strips_env(void);
static int sh_init(void);
#endif

/* A block for the context's arena: the one it has when the GPU does not read it any more; else one that another context
 * holds and does not need (its key is gone, or its capture is old: should that one be drawn again, its strips are
 * triangles by then), so that the blocks are as many as the last few pictures need, not one for every context; else a
 * new one. The one it had goes back to the hooks, which keep it until it has been read. 0: there is none, and nothing
 * may go into the arena. */
static int arena_fresh(TaCtx *cx) {
    const int busy = cx->sv && g_vh.busy && g_vh.busy(cx->sv);
    if (cx->sv && !busy) return 1;
    u32 *b = NULL;
    for (int i = 0; i < TA_CTX_N && !b; i++) {
        TaCtx *const c = &g_ctx[i];
        if (c == cx || !c->sv || ctx_is_busy(c) || (c->used && g_stamp - c->stamp < TA_STRIP_AGE) ||
            (g_vh.busy && g_vh.busy(c->sv)))
            continue;
        if (c->used) ctx_strips_now(c);
        b = c->sv;
        c->sv = NULL;
        strips_clear(c);
    }
    if (!b && !cx->snomem) {
        b = (u32 *)g_vh.alloc(TA_STRIP_BYTES);
#ifndef __3DS__
        if (b && (g_ta_stripjob == 2 || g_ta_stripidx == 2) && !sh_init()) { g_vh.release(b); b = NULL; }
#endif
        if (!b) {
            cx->snomem = TA_STRIP_RETRY;
            ta_alloc_failed(busy ? "the strip arena (spare for a busy one)" : "the strip arena", TA_STRIP_BYTES);
        }
    }
    if (!b) return 0;
    if (cx->sv) g_vh.release(cx->sv);
    cx->sv = b;
    cx->sr = (TaStripRec *)((u8 *)b + TA_STRIP_BYTES - TA_STRIP_RECS * sizeof(TaStripRec));
    strips_clear(cx);
    return 1;
}

int g_ta_640;
u32 g_ta_640_other;
static inline int clip_640(u32 tc) { return (tc & 0x000F003Fu) == 0x000E0013u; } /* GLOB_TILE_CLIP: 20 x 15 tiles */

void ta_list_init(void) {
#ifndef __3DS__
    if (UNLIKELY(!g_sj_env_done)) ta_strips_env();
#endif
    ta_reset();
    g_ta_640 = clip_640(*holly_reg_ptr(0x005F813Cu)) && !g_ta_640_other;
    u32 key = *holly_reg_ptr(0x005F8128u) & 0x00F00000u; /* TA_ISP_BASE */
    g_cur = ctx_for_key(key, 1);
    ctx_clear(g_cur);
    g_cur->stamp = ++g_stamp;
    /* The renderer may still draw from this context's vertices (it reads
     * them in place): capture into a fresh array and hand the old one back. */
    if (g_cur->verts && g_vh.busy && g_vh.busy(g_cur->verts)) {
        PvrVert *nv = (PvrVert *)g_vh.alloc((size_t)g_cur->cap_tris * 3 * sizeof(PvrVert));
        if (nv) {
            g_vh.release(g_cur->verts);
            g_cur->verts = nv;
        } else { /* captures over the busy array: the frame on the GPU may show some of the next one */
            ta_alloc_failed("vertices (spare for a busy array)", g_cur->cap_tris * 3 * (u32)sizeof(PvrVert));
        }
    }
    /* stripidx: this capture's opaque triangles go into the arena, if one is there that nobody reads. An arena the GPU
     * reads is closed to stripjob too, also when that key is off now: it can be turned on in the middle of a capture. */
    if (g_ta_stripidx && g_ta_index_ok && !g_pvr_fullbright) {
        if (g_cur->snomem) g_cur->snomem--;
        if (arena_fresh(g_cur)) { g_cur->ix = 1; g_jst.idx_captures++; }
        else { g_cur->swl = 0; g_jst.idx_nospare++; }
    } else if (g_cur->sv && g_vh.busy && g_vh.busy(g_cur->sv) && !(g_ta_stripjob && arena_fresh(g_cur))) g_cur->swl = 0;
    g_ix = g_cur->ix;
}

void ta_list_cont(void) {
    g_list_type = LIST_NONE;
    g_pbuf_words = 0;
    g_strip_n = 0;
    vfast_update();
}

void ta_stats(u32 *lists, u32 *bytes) { *lists = g_stat_lists; *bytes = g_stat_bytes; }
#ifndef __3DS__
int ta_capture_open(u32 *capture) {
    *capture = g_stamp;
    return g_list_type != LIST_NONE || g_pbuf_words != 0;
}
#endif

static const u32 k_list_end_irq[5] = {
    HOLLY_TA_OPAQUE_END, HOLLY_TA_OPAQUE_MOD_END, HOLLY_TA_TRANS_END, HOLLY_TA_TRANS_MOD_END, HOLLY_TA_PUNCH_END,
};

#ifndef __3DS__
/* host check (SA_TA_DEFER=2): the list-end interrupts the old parse raises, in order */
static int g_chk_on;
static u8 g_chk_irq[256];
static u32 g_chk_nirq;
#endif
/* The list-end interrupt of a list type (< 5). */
static inline void ta_raise(int list) {
#ifndef __3DS__
    if (UNLIKELY(g_chk_on) && g_chk_nirq < sizeof g_chk_irq) g_chk_irq[g_chk_nirq++] = (u8)list;
#endif
    holly_raise(k_list_end_irq[list]);
}

/* ---- colour helpers ---------------------------------------------------------
 *
 * Float colours become 8-bit components: round(f * 255) clamped to 0..255,
 * NaN and anything <= 0 giving 0, denormals counting as 0 (as the 3DS's
 * flush-to-zero VFP sees them). The TA parses inside sh4_run, where the host
 * FPU rounds as the guest's FPSCR.RM says, so this is integer maths on the
 * float bits: the result is exact and the same in any rounding mode. */

/* round(m * 2^e) clamped to 0..255, for m < 2^56 */
static inline u32 c8_scaled(u64 m, int e) {
    if (e >= 0) return m ? 255 : 0;
    int sh = -e;
    if (sh >= 63) return 0;               /* m * 2^e < 2^-7 */
    u64 r = (m + (1ull << (sh - 1))) >> sh;
    return r > 255 ? 255 : (u32)r;
}
/* f * 255 */
static inline u32 f2c(u32 b) {
    u32 e = (b >> 23) & 0xFF;
    if ((b >> 31) || e == 0) return 0;    /* negative, zero, denormal */
    if (e == 0xFF) return (b & 0x7FFFFFu) ? 0 : 255;
    return c8_scaled((u64)((b & 0x7FFFFFu) | 0x800000u) * 255u, (int)e - 150);
}
/* a * b * 255 (intensity colours: face colour times vertex intensity) */
static inline u32 f2c_mul(u32 a, u32 b) {
    u32 ea = (a >> 23) & 0xFF, eb = (b >> 23) & 0xFF;
    if ((ea == 0xFF && (a & 0x7FFFFFu)) || (eb == 0xFF && (b & 0x7FFFFFu))) return 0; /* NaN */
    if ((a ^ b) >> 31) return 0;          /* negative product (or 0 * -x) */
    if (ea == 0 || eb == 0) return 0;     /* zero or denormal factor (inf * 0 is NaN) */
    if (ea == 0xFF || eb == 0xFF) return 255;
    u64 m = (u64)((a & 0x7FFFFFu) | 0x800000u) * ((b & 0x7FFFFFu) | 0x800000u); /* < 2^48 */
    return c8_scaled(m * 255u, (int)ea + (int)eb - 300);
}
static inline u32 pack_argb(u32 a, u32 r, u32 g, u32 b) {
    return (f2c(a) << 24) | (f2c(r) << 16) | (f2c(g) << 8) | f2c(b);
}
static inline u32 intensity(const u32 *face, u32 iw) {
    return (f2c(face[0]) << 24) | (f2c_mul(face[1], iw) << 16) | (f2c_mul(face[2], iw) << 8) | f2c_mul(face[3], iw);
}
static inline f32 uv16(u32 w) { return u2f(w & 0xFFFF0000u); }
static inline f32 uv16lo(u32 w) { return u2f(w << 16); }

/* ---- global parameters -------------------------------------------------------- */

static int poly_global_size(u32 pcw) {
    int col = (pcw >> 4) & 3, tex = (pcw >> 3) & 1, offset = (pcw >> 2) & 1, volume = (pcw >> 6) & 1;
    if (volume) return col == 2 ? 64 : 32;
    return (col == 2 && tex && offset) ? 64 : 32;
}

static int poly_vertex_size(u32 pcw) {
    int col = (pcw >> 4) & 3, tex = (pcw >> 3) & 1, volume = (pcw >> 6) & 1;
    if (!tex) return 32;
    if (volume) return 64;
    return col == 1 ? 64 : 32; /* float colour + texture = 64 bytes */
}

/* The polygon record of a global parameter p, in context c, for a list of that type, with the user tile clip uclip:
 * the new polygon's index, or -1 when none is made (no context, a modifier volume list, a drawn context with the job,
 * the polygon table full or out of memory). */
static int poly_record(TaCtx *c, int list_type, const u32 *p, int sprite, const u16 *uclip) {
    if (!c || list_type == PVR_LIST_OPAQUE_MOD || list_type == PVR_LIST_TRANS_MOD) return -1;
    /* A polygon after STARTRENDER with no TA_LIST_INIT in between would extend a context that was drawn (and, with
     * the render job, that a job may still read). The game does not do it (TaJobStats.late counts it); with the
     * job it is dropped, so the contexts stay what the frames were, whenever the job ends. */
    if (UNLIKELY(c->rendered)) {
        g_jst.late++;
        if (g_ta_job_deferred) return -1;
    }
    if (c->npolys >= c->cap_polys) {
        if (c->cap_polys >= TA_MAX_POLYS) return -1;
        u32 n = c->cap_polys ? c->cap_polys * 2 : 1024;
        PvrPoly *np = (PvrPoly *)realloc(c->polys, n * sizeof(PvrPoly));
        if (!np) { ta_alloc_failed("polygons", n * (u32)sizeof(PvrPoly)); return -1; }
        g_ta_bytes += (n - c->cap_polys) * (u32)sizeof(PvrPoly);
        c->polys = np;
        c->cap_polys = n;
    }
    PvrPoly *pp = &c->polys[c->npolys];
    u32 pcw = p[0];
    pp->pcw = pcw;
    /* The TA replaces the ISP word's texture/offset/gouraud/16-bit UV bits
     * with the PCW's object control bits. */
    pp->isp = (p[1] & ~0x03C00000u) | ((pcw & 0xFu) << 22);
    if (sprite) pp->isp |= (1u << 22); /* sprites always use 16-bit UVs */
    pp->tsp = p[2];
    pp->tcw = p[3];
    pp->list = (u8)list_type;
    pp->user_clip = (u8)((pcw >> 16) & 3);
    memcpy(pp->clip, uclip, 4 * sizeof(u16));
    return (int)c->npolys++;
}

int g_ta_poly_ask; /* ta.h */
void (*g_ta_poly_hook)(void);
static void new_poly(const u32 *p, int sprite) {
    if (UNLIKELY(g_ta_poly_ask) && !(g_cur->npolys & 7u)) g_ta_poly_hook();
    g_strip_n = 0;
    g_poly_idx = poly_record(g_cur, g_list_type, p, sprite, g_uclip);
}

/* ---- triangle emission ------------------------------------------------------- */

/* z range for PvrFrame.vert_zmin/zmax: positive normal floats up to 1e30f
 * (0x7149F2CA) compare like their bit patterns. Denormals are left out as a
 * flush-to-zero FPU (the 3DS) sees them as 0. */
static inline void z_range(TaCtx *c, u32 b) {
    if (b - 0x00800000u <= 0x7149F2CAu - 0x00800000u) {
        if (b < c->zlo) c->zlo = b;
        if (b > c->zhi) c->zhi = b;
    }
}

/* Room for one more triangle in context c: 1, after growing the arrays if they were full; 0 (counted as dropped, with
 * a log line when memory ran out) when the capture's limit is reached or the arrays cannot grow. */
static int tri_room(TaCtx *c) {
    if (LIKELY(c->ntris < c->cap_tris)) return 1;
    if (c->cap_tris >= TA_MAX_TRIS) { g_ta_dropped++; return 0; }
    u32 n = c->cap_tris ? c->cap_tris * 2 : 4096;
    /* a new array from the vertex hooks (linear memory on the 3DS), not
     * realloc: the old one may still be read by the GPU (release defers) */
    PvrVert *nv = (PvrVert *)g_vh.alloc((size_t)n * 3 * sizeof(PvrVert));
    if (!nv) { ta_alloc_failed("vertices", n * 3 * (u32)sizeof(PvrVert)); g_ta_dropped++; return 0; }
    u32 *nt = (u32 *)realloc(c->tri_poly, (size_t)n * sizeof(u32));
    if (!nt) { g_vh.release(nv); ta_alloc_failed("triangle index", n * 4u); g_ta_dropped++; return 0; }
    c->tri_poly = nt;
    if (c->verts) {
        memcpy(nv, c->verts, (size_t)c->ntris * 3 * sizeof(PvrVert));
        g_vh.release(c->verts);
    }
    c->verts = nv;
    g_ta_bytes += (n - c->cap_tris) * (u32)(3 * sizeof(PvrVert) + sizeof(u32));
    g_ta_vert_bytes += (n - c->cap_tris) * (u32)(3 * sizeof(PvrVert));
    c->cap_tris = n;
    return 1;
}

#ifndef __3DS__
/* Every capture array at its largest from here on, so none moves while a run may be taken back (platform/host/wholecheck.c). */
void ta_host_room(void) {
    static int done;
    if (done) return;
    done = 1;
    for (int i = 0; i < TA_CTX_N; i++) {
        TaCtx *c = &g_ctx[i];
        PvrPoly *np = (PvrPoly *)realloc(c->polys, TA_MAX_POLYS * sizeof(PvrPoly));
        u32 *nt = (u32 *)realloc(c->tri_poly, TA_MAX_TRIS * sizeof(u32));
        PvrVert *nv = (PvrVert *)g_vh.alloc((size_t)TA_MAX_TRIS * 3 * sizeof(PvrVert));
        if (!np || !nt || !nv) { dc_log("ta_host_room: out of memory\n"); exit(1); }
        if (c->verts) {
            memcpy(nv, c->verts, (size_t)c->ntris * 3 * sizeof(PvrVert));
            g_vh.release(c->verts);
        }
        c->polys = np; c->tri_poly = nt; c->verts = nv;
        c->cap_polys = TA_MAX_POLYS; c->cap_tris = TA_MAX_TRIS;
    }
}
#endif
static void loose_tri(TaCtx *cx, const PvrVert *o);

static void emit_tri(const PvrVert *a, const PvrVert *b, const PvrVert *c) {
    if (g_poly_idx < 0) return;
    if (!tri_room(g_cur)) return;
    PvrVert *o = &g_cur->verts[g_cur->ntris * 3];
    o[0] = *a; o[1] = *b; o[2] = *c;
    /* only the lists STARTRENDER draws */
    if (g_list_type == PVR_LIST_OPAQUE || g_list_type == PVR_LIST_TRANS || g_list_type == PVR_LIST_PUNCH) {
        z_range(g_cur, f2u(a->z));
        z_range(g_cur, f2u(b->z));
        z_range(g_cur, f2u(c->z));
    }
    if (g_pvr_fullbright) for (int k = 0; k < 3; k++) o[k].col |= 0x00FFFFFFu;
    if (!(g_pcw & 2)) { /* flat shading: the last vertex supplies the colour */
        o[0].col = o[1].col = c->col;
        o[0].ofs = o[1].ofs = c->ofs;
    }
    if (UNLIKELY(g_loose)) loose_tri(g_cur, o); /* stripidx */
    g_cur->tri_poly[g_cur->ntris++] = (u32)g_poly_idx;
}

/* Vertex k of the current strip is kept in g_strip[k & 1] (the last two).
 * Triangle n (n >= 2) is (v[n-2], v[n-1], v) for even n and (v[n-1], v[n-2],
 * v) for odd n, a consistent winding across the strip: in both cases that is
 * (g_strip[0], g_strip[1], v). */
static void strip_vertex(const PvrVert *v, int end_of_strip) {
    if (g_strip_n >= 2) emit_tri(&g_strip[0], &g_strip[1], v);
    g_strip[g_strip_n & 1] = *v;
    g_strip_n++;
    if (end_of_strip) g_strip_n = 0;
}

static void polygon_vertex(const u32 *p) {
    PvrVert v;
    u32 pcw = g_pcw;
    int col = (pcw >> 4) & 3, tex = (pcw >> 3) & 1, volume = (pcw >> 6) & 1, uv16b = pcw & 1;
    v.x = u2f(p[1]); v.y = u2f(p[2]); v.z = u2f(p[3]);
    v.u = v.v = 0.0f;
    v.col = 0xFFFFFFFFu;
    v.ofs = 0;
    if (!tex) {
        if (volume) {
            if (col == 0) v.col = p[4];
            else v.col = intensity(g_face, p[4]);
        } else if (col == 0) v.col = p[6];
        else if (col == 1) v.col = pack_argb(p[4], p[5], p[6], p[7]);
        else v.col = intensity(g_face, p[6]);
    } else {
        if (uv16b) { v.u = uv16(p[4]); v.v = uv16lo(p[4]); }
        else { v.u = u2f(p[4]); v.v = u2f(p[5]); }
        if (col == 0) { v.col = p[6]; v.ofs = p[7]; }
        else if (col == 1 && !volume) {
            v.col = pack_argb(p[8], p[9], p[10], p[11]);
            v.ofs = pack_argb(p[12], p[13], p[14], p[15]);
        } else {
            v.col = intensity(g_face, p[6]);
            v.ofs = intensity(g_face_ofs, p[7]);
        }
    }
    strip_vertex(&v, (p[0] >> 28) & 1);
}

/* D lies on the plane through A, B, C. Renderer geometry, not guest
 * arithmetic: sprite_vertex runs it with round-to-nearest whatever FPSCR.RM
 * is (sprites are few per frame). Not inlined, so all of its float maths
 * stays between the two rounding-mode calls. */
static void __attribute__((noinline)) sprite_corner(const PvrVert *a, const PvrVert *b, const PvrVert *c, PvrVert *d) {
    f32 det = (b->x - a->x) * (c->y - a->y) - (c->x - a->x) * (b->y - a->y);
    if (det != 0.0f) {
        f32 s = ((d->x - a->x) * (c->y - a->y) - (c->x - a->x) * (d->y - a->y)) / det;
        f32 t = ((b->x - a->x) * (d->y - a->y) - (d->x - a->x) * (b->y - a->y)) / det;
        d->z = a->z + s * (b->z - a->z) + t * (c->z - a->z);
        d->u = a->u + s * (b->u - a->u) + t * (c->u - a->u);
        d->v = a->v + s * (b->v - a->v) + t * (c->v - a->v);
    } else {
        d->z = a->z; d->u = a->u + c->u - b->u; d->v = a->v + c->v - b->v;
    }
}

static void sprite_vertex(const u32 *p) {
    PvrVert a, b, c, d;
    a.x = u2f(p[1]); a.y = u2f(p[2]); a.z = u2f(p[3]);
    b.x = u2f(p[4]); b.y = u2f(p[5]); b.z = u2f(p[6]);
    c.x = u2f(p[7]); c.y = u2f(p[8]); c.z = u2f(p[9]);
    d.x = u2f(p[10]); d.y = u2f(p[11]);
    a.u = uv16(p[13]); a.v = uv16lo(p[13]);
    b.u = uv16(p[14]); b.v = uv16lo(p[14]);
    c.u = uv16(p[15]); c.v = uv16lo(p[15]);
    int fpu = sh4_fpu_host_begin();
    sprite_corner(&a, &b, &c, &d);
    sh4_fpu_host_end(fpu);
    a.col = b.col = c.col = d.col = g_sprite_col;
    a.ofs = b.ofs = c.ofs = d.ofs = g_sprite_ofs;
    emit_tri(&a, &b, &c);
    emit_tri(&a, &c, &d);
}

/* ---- parameter dispatch ------------------------------------------------------ */

static void ta_param(const u32 *p) {
    u32 pcw = p[0];
    u32 type = pcw >> 29;
    switch (type) {
    case 0: /* end of list */
        if (g_list_type < 5) {
            ta_raise(g_list_type);
            g_frame_lists++;
        }
        g_list_type = LIST_NONE;
        g_poly_idx = -1;
        g_strip_n = 0;
        break;
    case 1: /* user tile clip: tile units, inclusive */
        g_uclip[0] = (u16)((p[4] & 0x3F) * 32);
        g_uclip[1] = (u16)((p[5] & 0xF) * 32);
        g_uclip[2] = (u16)(((p[6] & 0x3F) + 1) * 32);
        g_uclip[3] = (u16)(((p[7] & 0xF) + 1) * 32);
        break;
    case 2: /* object list set */
        break;
    case 4: /* polygon or modifier volume */
        if (g_list_type == LIST_NONE) g_list_type = (int)((pcw >> 24) & 7);
        g_pcw = pcw;
        g_is_sprite = 0;
        if (g_list_type == PVR_LIST_OPAQUE_MOD || g_list_type == PVR_LIST_TRANS_MOD) {
            g_is_modvol = 1;
            g_vertex_size = 64;
            g_poly_idx = -1;
        } else {
            g_is_modvol = 0;
            g_vertex_size = poly_vertex_size(pcw);
            int col = (pcw >> 4) & 3, volume = (pcw >> 6) & 1;
            if (col == 2) {
                int ofs64 = poly_global_size(pcw) == 64;
                const u32 *fc = (ofs64 || volume) ? p + 8 : p + 4;
                for (int i = 0; i < 4; i++) g_face[i] = fc[i];
                if (ofs64 && !volume) for (int i = 0; i < 4; i++) g_face_ofs[i] = p[12 + i];
            }
            new_poly(p, 0);
        }
        break;
    case 5: /* sprite */
        if (g_list_type == LIST_NONE) g_list_type = (int)((pcw >> 24) & 7);
        g_pcw = pcw | 2; /* sprites are flat; keep their own colours */
        g_is_sprite = 1;
        g_is_modvol = 0;
        g_vertex_size = 64;
        g_sprite_col = p[4];
        g_sprite_ofs = p[5];
        new_poly(p, 1);
        break;
    case 7: /* vertex */
        if (g_poly_idx < 0) break;
        if (g_is_sprite) sprite_vertex(p);
        else if (!g_is_modvol) polygon_vertex(p);
        break;
    default:
        break;
    }
    vfast_update();
}

static int param_size(u32 pcw) {
    switch (pcw >> 29) {
    case 4: {
        int lt = g_list_type == LIST_NONE ? (int)((pcw >> 24) & 7) : g_list_type;
        if (lt == PVR_LIST_OPAQUE_MOD || lt == PVR_LIST_TRANS_MOD) return 32;
        return poly_global_size(pcw);
    }
    case 7: return g_vertex_size;
    default: return 32;
    }
}

/* The inline vertex (below, at the direct entry): ta_fifo_write takes it too. */
static inline __attribute__((always_inline)) void vfast_vertex(const u32 *restrict p);
static void loose_vertex(const u32 *p);

u64 g_prof_ta;
void ta_fifo_write(u32 addr, const u8 *data, u32 len) {
    (void)addr;
    /* Timed on the host only: on the 3DS the clock is svcGetSystemTick, a
     * system call (Citra-family emulators also charge 150 ticks for it), and
     * this runs once per vertex. */
#ifndef __3DS__
    u64 t0 = g_prof_clock ? g_prof_clock() : 0;
#endif
    g_frame_bytes += len;
    for (u32 off = 0; off + 32 <= len; off += 32) {
        memcpy(&g_pbuf[g_pbuf_words], data + off, 32);
        /* g_vfast implies g_pbuf_words == 0 and 32-byte vertices: ta_param(g_pbuf) of this vertex, inline */
        if (g_vfast == 1 && (g_pbuf[0] >> 29) == 7 && !g_pvr_fullbright) { vfast_vertex(g_pbuf); continue; }
        if (g_vfast == 2 && (g_pbuf[0] >> 29) == 7 && !g_pvr_fullbright) { loose_vertex(g_pbuf); continue; }
        if (g_pbuf_words == 0 && param_size(g_pbuf[0]) == 64) { g_pbuf_words = 8; g_vfast = 0; continue; }
        g_pbuf_words = 0;
        ta_param(g_pbuf);
    }
#ifndef __3DS__
    if (g_prof_clock) g_prof_ta += g_prof_clock() - t0;
#endif
}

/* ---- direct vertex entry (ta.h) ------------------------------------------------
 *
 * ta_fifo_write with one 32-byte vertex parameter, minus the generic steps:
 * with g_pbuf_words == 0 and g_vertex_size == 32, param_size(p[0]) is 32 for
 * a vertex PCW, so ta_fifo_write adds 32 to g_frame_bytes, copies p to g_pbuf
 * and calls ta_param(g_pbuf) (type 7). That is what happens here.
 *
 * The common case of ta_param is done inline (g_vfast, and no full-bright
 * debug view): polygon_vertex builds a PvrVert whose 7 words are p[1..7]
 * unchanged (x, y, z, u, v, base, offset; bit copies only), strip_vertex
 * emits (g_strip[0], g_strip[1], v) and keeps v in g_strip[g_strip_n & 1],
 * and emit_tri copies the three vertices, counts their z (the list is one
 * STARTRENDER draws) and stores the polygon index; no flat-shading or
 * full-bright colour changes apply.
 *
 * The inline emit_tri covers a triangle that fits the capture array; one
 * that needs it to grow goes to emit_tri itself. It counts only the new
 * vertex's z when the strip had a triangle before (g_strip_n > 2): the two
 * older vertices were in that triangle, which emit_tri or this code counted
 * (same list: the list, the context and the strip only change together), and
 * that triangle was not dropped: a dropped one leaves ntris >= cap_tris, and
 * nothing changes either before the next vertex of the strip, so this one
 * would go to emit_tri too. Counting a z twice changes nothing (min/max). */
int g_ta_direct = 1;

/* Word copies of a 32-byte parameter, a PvrVert's 7 words and the strip's
 * two vertices into any storage (may_alias: like memcpy, but struct copies,
 * so ldm/stm on the ARM11). */
#if defined(__GNUC__) || defined(__clang__)
#define TA_MAY_ALIAS __attribute__((may_alias))
#else
#define TA_MAY_ALIAS
#endif
typedef struct TA_MAY_ALIAS { u32 w[8]; } TaParam32;
typedef struct TA_MAY_ALIAS { u32 w[7]; } TaVertWords;
typedef struct { PvrVert v[2]; } TaVertPair;

/* The inline vertex (see above): g_vfast set, p a vertex parameter, no
 * full-bright view. */
static inline __attribute__((always_inline)) void vfast_vertex(const u32 *restrict p) {
    const TaVertWords *const v = (const TaVertWords *)(p + 1); /* the PvrVert */
    const int n = g_strip_n;
    if (n >= 2) {
        TaCtx *const cx = g_cur;
        const u32 t = cx->ntris;
        if (LIKELY(t < cx->cap_tris)) {
            cx->tri_poly[t] = (u32)g_poly_idx;
            cx->ntris = t + 1;
            PvrVert *const o = &cx->verts[t * 3];
            *(TaVertPair *)o = *(const TaVertPair *)g_strip; /* (g_strip[0], g_strip[1], v): strip_vertex */
            *(TaVertWords *)&o[2] = *v;
            if (n == 2) { z_range(cx, f2u(g_strip[0].z)); z_range(cx, f2u(g_strip[1].z)); }
            z_range(cx, v->w[2]);
        } else {
            PvrVert c;
            memcpy(&c, v, sizeof c);
            emit_tri(&g_strip[0], &g_strip[1], &c);
        }
    }
    *(TaVertWords *)&g_strip[n & 1] = *v;
    g_strip_n = (p[0] >> 28) & 1 ? 0 : n + 1;
}

/* ---- stripidx: triangles that do not come as whole strips (ta.h) ---- */

/* The place in the arena for nw more words of strips whose triangles take the slots from cx->ntris on: a new record when
 * these do not go on where the last record's end. NULL (counted): no room, the old way. */
static inline __attribute__((always_inline)) u32 *arena_place(TaCtx *cx, u32 nw) {
    const int gap = cx->rend != cx->ntris && !(SJ_PLANT(18) && cx->rn);
    if (UNLIKELY(nw > cx->swl || (gap && cx->rn >= TA_STRIP_RECS))) { g_jst.strip_inline[TA_SI_FULL]++; return NULL; }
    if (gap) {
        TaStripRec *const r = &cx->sr[cx->rn++];
        r->tri0 = cx->ntris;
        r->w = cx->svt;
        r->l = cx->slt;
#ifndef __3DS__
        r->chk_zlo = 0xFFFFFFFFu;
        r->chk_zhi = 0;
#endif
    }
    return cx->svt;
}
#ifndef __3DS__
static void loose_check(TaCtx *cx, const PvrVert *o);
#endif

/* The triangle emit_tri has just made at o, the slot cx->ntris (which counts it next): into the arena as a strip of three.
 * When the frame is drawn by index the GPU does not read what verts holds there; when it is not, it is made again. Every
 * triangle without a texture comes this way (vfast_update asks for one), so its slot always holds it: the bottom screen's
 * darkness looks for a scene's black among those (game/pvr_hud.c black_cover). */
static __attribute__((noinline)) void loose_tri(TaCtx *cx, const PvrVert *o) {
    u32 *const q = arena_place(cx, 24);
    if (!q) return;
    for (u32 k = 0; k < 3; k++) {
        q[8 * k] = 0xE0000000u;
        *(TaVertWords *)(q + 8 * k + 1) = ((const TaVertWords *)o)[k];
    }
    cx->svt = q + 24;
    cx->swl -= 24;
    *cx->slt++ = 3;
    cx->rend = cx->ntris + 1;
    g_jst.idx_loose++;
#ifndef __3DS__
    if (g_ta_stripidx == 2) loose_check(cx, o);
#endif
}

/* vfast_vertex for a polygon whose triangles go into the arena (g_vfast 2): the strip grows there vertex by vertex, from its
 * third on (the ring has the first two). With more than two the strip's last triangle is the last one made, so it is the
 * arena's last strip when that triangle went there (rend). When there is no room (the arena or the capture array is full)
 * the rest of the polygon goes the old way, this vertex first. */
static __attribute__((noinline)) void loose_vertex(const u32 *p) {
    TaCtx *const cx = g_cur;
    const TaVertWords *const v = (const TaVertWords *)(p + 1);
    const int n = g_strip_n;
    if (n >= 2) {
        const u32 t = cx->ntris;
        u32 *q;
        if (LIKELY(t < cx->cap_tris) && n > 2 && cx->rend == t && cx->swl >= 8) {
            q = cx->svt;
            *(TaParam32 *)q = *(const TaParam32 *)p;
            cx->svt = q + 8;
            cx->swl -= 8;
            cx->slt[-1]++;
        } else if (LIKELY(t < cx->cap_tris) && n == 2 && (q = arena_place(cx, 24)) != NULL) {
            q[0] = q[8] = 0xE0000000u;
            *(TaVertWords *)(q + 1) = *(const TaVertWords *)&g_strip[0];
            *(TaVertWords *)(q + 9) = *(const TaVertWords *)&g_strip[1];
            *(TaParam32 *)(q + 16) = *(const TaParam32 *)p;
            cx->svt = q + 24;
            cx->swl -= 24;
            *cx->slt++ = 3;
            z_range(cx, f2u(g_strip[0].z));
            z_range(cx, f2u(g_strip[1].z));
        } else {
            PvrVert c;
            memcpy(&c, v, sizeof c);
            loose_end(0);
            emit_tri(&g_strip[0], &g_strip[1], &c);
            goto ring;
        }
        z_range(cx, v->w[2]);
        cx->tri_poly[t] = (u32)g_poly_idx;
        g_jst.idx_loose++;
#ifndef __3DS__
        if (g_ta_stripidx == 2) {
            PvrVert o[3];
            *(TaVertPair *)o = *(const TaVertPair *)g_strip;
            *(TaVertWords *)&o[2] = *v;
            loose_check(cx, o);
        }
#endif
        cx->ntris = cx->rend = t + 1;
    }
ring:
    *(TaVertWords *)&g_strip[n & 1] = *v;
    g_strip_n = (p[0] >> 28) & 1 ? 0 : n + 1;
}

/* ta_strip_vertex for a vertex that the inline path does not take */
static __attribute__((noinline)) int strip_vertex_rest(const u32 *p) {
    if (g_pbuf_words != 0 || g_vertex_size != 32 || (p[0] >> 29) != 7) return 0;
#ifndef __3DS__
    u64 t0 = g_prof_clock ? g_prof_clock() : 0;
#endif
    if (UNLIKELY(g_state_extra)) dc_ta_hash_fifo(p);
    g_frame_bytes += 32;
    if (g_vfast == 2 && !g_pvr_fullbright) loose_vertex(p); /* stripidx */
    else {
        memcpy(g_pbuf, p, 32);
        ta_param(g_pbuf);
    }
#ifndef __3DS__
    if (g_prof_clock) g_prof_ta += g_prof_clock() - t0;
#endif
    return 1;
}

/* The hardware test's strip mark (dc_hw.h EW_TA_STRIP): g_emu_where says "the strips' copy into the capture" while
 * ta_strips and ta_strip_vertex run, for the where: line's strip share (platform whereprof.c). The mark (a load
 * and two stores of a word nothing in the emulation reads, and the wrapper's register pressure) costs about 10
 * instructions a ta_strip_vertex call and a few a strip, under 0.1 ms a picture, and the strip share includes it;
 * elsewhere nothing at all. */
#ifdef SA_HWTEST
static inline __attribute__((always_inline)) int ta_strip_vertex_body(const u32 *restrict p) {
#else
int ta_strip_vertex(const u32 *restrict p) {
#endif
    const u32 w0 = p[0];
    if (LIKELY(g_vfast == 1 && (w0 >> 29) == 7 && !g_pvr_fullbright)) {
#ifndef __3DS__
        u64 t0 = g_prof_clock ? g_prof_clock() : 0;
#endif
        if (UNLIKELY(g_state_extra)) dc_ta_hash_fifo(p); /* the state log's ta field, as ta_area_write */
        g_frame_bytes += 32;
        vfast_vertex(p);
#ifndef __3DS__
        if (g_prof_clock) g_prof_ta += g_prof_clock() - t0;
#endif
        return 1;
    }
    return strip_vertex_rest(p);
}
#ifdef SA_HWTEST
int ta_strip_vertex(const u32 *restrict p) {
    const u32 w = emu_where_set(EW_TA_STRIP);
    const int r = ta_strip_vertex_body(p);
    g_emu_where = w;
    return r;
}
#endif

/* ---- whole strips (ta.h) --------------------------------------------------------
 *
 * ta_strips(w, len, k) is the calls of ta_strip_vertex(w[i]), one per vertex of
 * the k strips, that all take the inline path: ta_strip_fast() (g_vfast, no
 * full-bright view) holds, and nothing the inline path does changes g_vfast,
 * g_pvr_fullbright or the context, so all of them take it. It does them in
 * one go only for the plain case: ta_strip_fast() (checked here too), no strip
 * open (g_strip_n == 0), every len[j] >= 2 with the end-of-strip bit on each
 * strip's last vertex only, and room in the capture array for the triangles;
 * otherwise it returns 0 having changed nothing.
 *
 * What the inline vertices of one strip v_0 .. v_{n-1} do (vfast_vertex): the
 * state hash of each parameter in order, 32 bytes of g_frame_bytes each, and
 * from vertex m = 2 on a triangle (g_strip[0], g_strip[1], v_m), where
 * g_strip[j] holds the latest earlier vertex with an index of parity j:
 * (v_{m-2}, v_{m-1}, v_m) for even m, (v_{m-1}, v_{m-2}, v_m) for odd m, each
 * with the polygon index g_poly_idx. The z range counts v_0 and v_1 with the
 * first triangle and each v_m with its own (the two ring vertices when
 * g_strip_n is 2, the new one always): every vertex of a strip of three or
 * more, none of a strip of two. The ring keeps the last two vertices,
 * g_strip[m & 1] = v_m, and the end bit sets g_strip_n back to 0. Here the
 * triangles copy the vertices straight from w (strips_make), now or, with
 * stripjob, when the frame is completed (below). */
int ta_strip_fast(void) { return g_vfast && !g_pvr_fullbright; }

/* The triangles of the k strips of len[0..k-1] vertices whose parameters start at p - 1 (p: word 1 of the first, the
 * PvrVert's first word), into the slots from o on; their z range merged into *zlo, *zhi. Returns the slot after. */
static inline __attribute__((always_inline)) TaVertWords *strips_make(TaVertWords *restrict o, const u32 *restrict p,
                                                                       const u32 *restrict len, u32 k, u32 *zlo, u32 *zhi) {
    /* The z range: z_range counts a z only if d = z - 0x00800000 <= zc. The
     * minimum of d over the counted vertices and the others is a counted z's
     * exactly when there is one (any other d is > zc); e = zc - d is > zc for
     * the others too, and the minimum of e gives the largest counted z. */
    const u32 zc = 0x7149F2CAu - 0x00800000u;
    u32 dmin = 0xFFFFFFFFu, emin = 0xFFFFFFFFu;
    for (u32 j = 0; j < k; j++) {            /* p: v_0 of the strip; v_1, v_2, ... follow every 8 words */
        const u32 ns = len[j];
        if (ns >= 3) {
            for (u32 i = 0; i < ns; i++) {
                const u32 d = p[8 * i + 2] - 0x00800000u, e = zc - d;
                dmin = d < dmin ? d : dmin;
                emin = e < emin ? e : emin;
            }
        }
#define TA_V(q) (*(const TaVertWords *)(q))
        const u32 *q = p;                    /* v_{m-2} */
        u32 left = ns - 2;                   /* triangles to go (ns >= 2) */
        for (; left >= 2; left -= 2, q += 16) {   /* an even m and the odd m + 1 */
            o[0] = TA_V(q); o[1] = TA_V(q + 8); o[2] = TA_V(q + 16);
            o[3] = TA_V(q + 16); o[4] = TA_V(q + 8); o[5] = TA_V(q + 24);
            o += 6;
        }
        if (left) {                          /* the last vertex, at an even m */
            o[0] = TA_V(q); o[1] = TA_V(q + 8); o[2] = TA_V(q + 16);
            o += 3;
        }
#undef TA_V
        p += 8 * ns;
    }
    if (dmin <= zc && dmin + 0x00800000u < *zlo) *zlo = dmin + 0x00800000u;
    if (emin <= zc && zc - emin + 0x00800000u > *zhi) *zhi = zc - emin + 0x00800000u;
    return o;
}

/* ---- Strip records (ta.h "stripjob") --------------------------------------------------------------------------
 *
 * With g_ta_stripjob, ta_strips keeps the strips instead of making their triangles: the vertex parameters and the
 * lengths go into the context's arena (a caller that asked ta_strips_room built them there, else they are copied), a
 * record says which slots their triangles get, and ctx_expand (the job part: the render job, or whoever completes the
 * frame) makes them with the same strips_make. What the guest, the rest of the TA or STARTRENDER's own half can see is
 * done at once, as ever: g_frame_bytes, the state log's hash, the ring, the triangle count and the triangle -> polygon
 * index. The slots are in the order of arrival, so everything that reads the frame sees the capture it would have seen;
 * the z range is merged when the triangles are made (min and max: the order does not matter), and the frame's
 * vert_zmin/zmax wait for it as they do for a deferred chunk.
 *
 * The old way, here and now, for strips
 *   - of a context that was drawn already (a job may read it; without the job its frame is complete);
 *   - of a polygon with a scan-order YUV picture (the movies): the 3DS renderer's texture lookup reads such a polygon's
 *     vertices on the emulation thread at the post, before the job makes them (pvr_yuv_need.h);
 *   - that the arena has no room for, or whose context has no arena (no memory).
 * All that ta_strips itself declines (an open strip, a full capture array, the full-bright view, sprites) never gets
 * here. The records are in the arena beside what they point at.
 *
 * stripidx (ta.h) keeps the opaque strips in the same arena with the same records (strips_index below, arena_place and
 * loose_vertex above), for the GPU to read: such a capture holds nothing else there, its z range is counted at once, and
 * its triangles are made only for a frame that is not drawn by index (ctx_expand, as stripjob's). */

#ifndef __3DS__
static TaStripCheck g_sck;                          /* host: counts, and the check of g_ta_stripjob 2 */
void ta_strip_check_stats(TaStripCheck *s) { *s = g_sck; }
static u32 *strip_poly_of(const u32 *l) { return (u32 *)l + TA_STRIP_LENS; } /* a strip's polygon, kept beside its length */
static void strips_check_inline(TaCtx *cx, const u32 (*w)[8], const u32 *len, u32 k);
static void chk_strips(const char *what, u32 a, u32 b);
#endif

/* The arena is not ready for nw more words, or these strips may not go into it: 1 when they can now (the arena was
 * allocated here), 0 when they go the old way (counted by reason, ta.h). */
static __attribute__((noinline, cold)) int strips_slow(TaCtx *cx, u32 nw) {
    if (cx->ix) return 0; /* a capture of stripidx: its arena holds what the GPU reads and nothing else */
    if (cx->rendered) { g_jst.strip_inline[TA_SI_DRAWN]++; return 0; }
    if (pvr_tex_yuv_scan(cx->polys[g_poly_idx].tcw) && !SJ_PLANT(2)) { g_jst.strip_inline[TA_SI_YUV]++; return 0; }
    if (!cx->sv && !arena_fresh(cx)) { g_jst.strip_inline[TA_SI_NOMEM]++; return 0; }
    if (nw > cx->swl || (cx->rend != cx->ntris && cx->rn >= TA_STRIP_RECS)) { g_jst.strip_inline[TA_SI_FULL]++; return 0; }
    return 1;
}

/* The k strips (n vertices, their triangles in the slots from cx->ntris on) into the arena: 1, or 0 with nothing done
 * when they go the old way. */
static inline __attribute__((always_inline)) int strips_keep(TaCtx *cx, const u32 (*restrict w)[8], const u32 *restrict len,
                                                              u32 k, u32 n) {
    const u32 nw = 8u * n;
    if (UNLIKELY(nw > cx->swl || cx->rendered || cx->ix || pvr_tex_yuv_scan(cx->polys[g_poly_idx].tcw) ||
                 (cx->rend != cx->ntris && cx->rn >= TA_STRIP_RECS)) && !strips_slow(cx, nw))
        return 0;
    u32 *const v = cx->svt, *const l = cx->slt;
    if (cx->rend != cx->ntris && !(SJ_PLANT(5) && cx->rn)) { /* the slots do not go on where the last record's end: another one */
        TaStripRec *const r = &cx->sr[cx->rn++];
        r->tri0 = cx->ntris;
        r->w = v;
        r->l = l;
#ifndef __3DS__
        r->chk_zlo = 0xFFFFFFFFu;
        r->chk_zhi = 0;
#endif
    }
    if (w[0] != v) for (u32 i = 0; i < n; i++) { /* not built in place (ta_strips_room) */
        ((TaParam32 *)v)[i] = *(const TaParam32 *)w[i];
        __asm__("" : : : "memory"); /* or GCC calls memcpy, on the 3DS a loop of single words: 26 instructions a vertex, not 10 */
    }
    if (len != l) for (u32 j = 0; j < k; j++) {
        l[j] = len[j];
        __asm__("" : : : "memory");
    }
    cx->svt = v + nw;
    cx->swl -= nw;
    cx->slt = l + k - (SJ_PLANT(6) && k > 1);
    return 1;
}

int ta_z_has(u32 lo, u32 hi) { return lo >= g_cur->zlo && hi <= g_cur->zhi; }
void ta_z_add(u32 z) { z_range(g_cur, z); }
#ifndef __3DS__
void ta_z_range(u32 r[2], int put) {
    if (put) { g_cur->zlo = r[0]; g_cur->zhi = r[1]; }
    else { r[0] = g_cur->zlo; r[1] = g_cur->zhi; }
}
#endif

u32 (*ta_strips_room(u32 **len))[8] {
    TaCtx *const cx = g_cur;
    if (g_vfast == 2) { /* stripidx, and ta_strips will keep them */
        if (cx->swl < 8u * TA_STRIPS_ROOM || g_strip_n != 0 || g_pvr_fullbright) return NULL;
    } else if (!g_ta_stripjob || !cx || cx->swl < 8u * TA_STRIPS_ROOM || cx->rendered || cx->ix) return NULL;
    *len = cx->slt;
    return (u32 (*)[8])cx->svt;
}

/* ---- whole strips made in their place (ta.h) ---- */
int ta_tris_open(TaTris *t) {
    TaCtx *const cx = g_cur;
    if (!g_vfast || (g_strip_n != 0 && !SJ_PLANT(24)) || g_pvr_fullbright || g_ta_stripjob) return 0;
    const u32 room = cx->cap_tris - cx->ntris;
    if (room < 8) return 0;
    if (g_vfast == 2) {
        t->o = cx->svt;
        t->len = cx->slt;
        t->room = room < cx->swl / 8u ? room : cx->swl / 8u;
        return 2;
    }
    t->o = (u32 *)&cx->verts[cx->ntris * 3];
    t->room = SJ_PLANT(23) ? room + 1 : room - 4; /* what the caller writes past its last triangle, and ta_tris_close past the last polygon number */
    t->zlo = cx->zlo;
    t->zspan = cx->zhi - cx->zlo;
    return 1;
}
void ta_tris_close(const TaTris *t, u32 nv, u32 nt) {
    typedef struct TA_MAY_ALIAS { u32 w[4]; } Four;
    TaCtx *const cx = g_cur;
    const u32 poly = (u32)g_poly_idx;
    const Four f = {{poly, poly, poly, poly}};
    g_frame_bytes += 32u * nv;
    Four *tp = (Four *)(cx->tri_poly + cx->ntris);
    cx->ntris += nt;
    const Four *const e = (const Four *)(cx->tri_poly + cx->ntris);
    do *tp++ = f; while (tp < e);
    cx->zlo = t->zlo;
    if (!SJ_PLANT(22)) cx->zhi = t->zlo + t->zspan;
}
__attribute__((noinline, cold)) void ta_tris_hash(const u32 *o, u32 n) {
    const TaVertWords *const v = (const TaVertWords *)o;
    for (u32 k = 0; k < n; k++) { /* vertex k: the last one of triangle k - 2; the first two begin the first triangle */
        u32 w[8];
        w[0] = k + 1 == n ? 0xF0000000u : 0xE0000000u;
        *(TaVertWords *)&w[1] = v[k < 2 ? k : 3 * k - 4];
        dc_ta_hash_fifo(w);
    }
}

/* The z range of n vertex parameters 8 words apart (z: the z word of the first), as z_range counts them one by one: a z
 * inside the range so far changes nothing, whatever it is, so only one outside is looked at (an empty range is 0xFFFFFFFF
 * to 0: "inside" are then only 0 and 0xFFFFFFFF, which do not count). */
static inline __attribute__((always_inline)) void z_run(TaCtx *cx, const u32 *restrict z, u32 n) {
    u32 lo = cx->zlo, span = cx->zhi - lo;
#define Z_LOOK(x) if (UNLIKELY((x) - lo > span)) { z_range(cx, (x)); lo = cx->zlo; span = cx->zhi - lo; }
    for (; n >= 4; n -= 4, z += 32) {
        const u32 a = z[0], b = z[8], c = z[16], d = z[24];
        if (UNLIKELY(a - lo > span || b - lo > span || c - lo > span || d - lo > span)) {
            Z_LOOK(a) Z_LOOK(b) Z_LOOK(c) Z_LOOK(d)
        }
    }
    for (; n; n--, z += 8) { const u32 a = z[0]; Z_LOOK(a) }
#undef Z_LOOK
}

/* ta_strips for a polygon whose triangles go into the arena (stripidx, g_vfast 2): the strips stay as they are, with a
 * record. The ring is not kept up: with no strip open nothing reads it before it is written. */
static __attribute__((noinline)) int strips_index(const u32 (*restrict w)[8], const u32 *restrict len, u32 k) {
    TaCtx *const cx = g_cur;
    u32 n = 0, few = 0;
    for (u32 j = 0; j < k; j++) {
        n += len[j];
        few |= len[j] - 3u;
    }
    const u32 nt = n - 2u * k;
    int ok = g_strip_n == 0 && n != 0 && !g_pvr_fullbright;
    if (UNLIKELY((s32)few < 0)) /* a strip of two: no triangle, and its z do not count */
        for (u32 j = 0; j < k; j++) ok &= len[j] >= 2;
    if (UNLIKELY(!ok || nt > cx->cap_tris - cx->ntris)) {
        /* Declined: the caller sends them one by one, from the arena itself when they were built there, and looks at the
         * last two again afterwards (the natives' store queues): the rest of this polygon goes the old way then, so that
         * nothing is written there meanwhile. */
        if (w[0] == cx->svt && !SJ_PLANT(21)) loose_end(0);
#ifndef __3DS__
        g_sck.declined++;
#endif
        return 0;
    }
#ifndef __3DS__
    u64 t0 = g_prof_clock ? g_prof_clock() : 0;
    const u32 zlo0 = cx->zlo, zhi0 = cx->zhi;
#endif
    if (UNLIKELY(g_state_extra)) for (u32 i = 0; i < n; i++) dc_ta_hash_fifo(w[i]);
    g_frame_bytes += 32u * n;
    u32 *const v = arena_place(cx, 8u * n);
    if (LIKELY(v)) {
        u32 *const l = cx->slt;
        if (w[0] != v) for (u32 i = 0; i < n; i++) { /* as strips_keep */
            ((TaParam32 *)v)[i] = *(const TaParam32 *)w[i];
            __asm__("" : : : "memory");
        }
        if (len != l) for (u32 j = 0; j < k; j++) {
            l[j] = len[j];
            __asm__("" : : : "memory");
        }
        if (LIKELY((s32)few >= 0)) z_run(cx, v + 3, SJ_PLANT(17) ? 1 : n);
        else {
            const u32 *z = v + 3;
            for (u32 j = 0; j < k; z += 8 * l[j++]) if (l[j] >= 3) z_run(cx, z, l[j]);
        }
        cx->svt = v + 8u * n;
        cx->swl -= 8u * n;
        cx->slt = l + k;
        cx->rend = cx->ntris + nt;
    } else strips_make((TaVertWords *)&cx->verts[cx->ntris * 3], w[0] + 1, len, k, &cx->zlo, &cx->zhi);
#ifndef __3DS__
    if (v && g_ta_stripidx == 2) { /* the host check: both ways, and the z range z_run has counted */
        const u32 zl = cx->zlo, zh = cx->zhi;
        cx->zlo = zlo0;
        cx->zhi = zhi0;
        strips_check_inline(cx, (const u32 (*)[8])v, cx->slt - k, k);
        if (zl != cx->zlo || zh != cx->zhi) { g_sck.bad_z++; chk_strips("z range at once", zl, cx->zlo); }
    }
    g_sck.calls++, g_sck.strips += k, g_sck.verts += n, g_sck.tris += nt;
    if (v) g_sck.kept_calls++, g_sck.kept_strips += k, g_sck.kept_verts += n, g_sck.kept_tris += nt;
#endif
    u32 *const tp = cx->tri_poly + cx->ntris;
    const u32 poly = (u32)g_poly_idx;
    for (u32 i = 0; i < nt; i++) tp[i] = poly;
    cx->ntris += nt;
#ifndef __3DS__
    if (g_prof_clock) g_prof_ta += g_prof_clock() - t0;
#endif
    return 1;
}

/* ta_strips with stripjob (job, a constant at each of its two uses) or without */
static inline __attribute__((always_inline)) int strips_take(const u32 (*restrict w)[8], const u32 *restrict len, u32 k,
                                                              const int job) {
#ifndef __3DS__
    g_sck.declined++; /* taken back when they are taken */
#endif
    if (!ta_strip_fast()) return 0;
    TaCtx *const cx = g_cur;
    u32 n = 0, nt = 0;
    for (u32 j = 0; j < k; j++) {
        if (len[j] < 2) return 0;
        n += len[j];
        nt += len[j] - 2;
    }
    if (g_strip_n != 0 || n == 0 || nt > cx->cap_tris - cx->ntris) return 0;
#ifndef __3DS__
    g_sck.declined--;
    u64 t0 = g_prof_clock ? g_prof_clock() : 0;
#endif
    if (UNLIKELY(g_state_extra)) for (u32 i = 0; i < n; i++) dc_ta_hash_fifo(w[i]);
    g_frame_bytes += 32u * n;
    const int kept = job && (strips_keep(cx, w, len, k, n) || SJ_PLANT(4)); /* stripjob: the job makes the triangles */
    if (!kept) strips_make((TaVertWords *)&cx->verts[cx->ntris * 3], w[0] + 1, len, k, &cx->zlo, &cx->zhi);
#ifndef __3DS__
    else if (g_ta_stripjob == 2) strips_check_inline(cx, w, len, k); /* the host check: both ways */
    if (job) {
        g_sck.calls++, g_sck.strips += k, g_sck.verts += n, g_sck.tris += nt;
        if (kept) g_sck.kept_calls++, g_sck.kept_strips += k, g_sck.kept_verts += n, g_sck.kept_tris += nt;
    }
#endif
    u32 *const tp = cx->tri_poly + cx->ntris;
    const u32 poly = (u32)g_poly_idx;
    for (u32 i = 0; i < nt; i++) tp[i] = poly;
    if (SJ_PLANT(7) && kept && nt && poly) tp[nt - 1] = poly - 1;
    cx->ntris += nt;
    if (kept) cx->rend = cx->ntris;
    /* the last strip's last two vertices: v_{n-1} in g_strip[(n-1) & 1] (n counted
     * within that strip) */
    const u32 nl = len[k - 1];
    *(TaVertWords *)&g_strip[(nl - 1) & 1] = *(const TaVertWords *)(w[n - 1] + 1);
    *(TaVertWords *)&g_strip[nl & 1] = *(const TaVertWords *)(w[n - 2] + 1);
    g_strip_n = 0;
#ifndef __3DS__
    if (g_prof_clock) g_prof_ta += g_prof_clock() - t0;
#endif
    return 1;
}
/* stripjob and stripidx have functions of their own: with both off, a call is the code without them and two tests. */
static __attribute__((noinline)) int strips_take_job(const u32 (*w)[8], const u32 *len, u32 k) { return strips_take(w, len, k, 1); }
#ifdef SA_HWTEST
static inline __attribute__((always_inline)) int ta_strips_body(const u32 (*w)[8], const u32 *len, u32 k) {
#else
int ta_strips(const u32 (*w)[8], const u32 *len, u32 k) {
#endif
    if (g_vfast == 2) return strips_index(w, len, k);
    return UNLIKELY(g_ta_stripjob) ? strips_take_job(w, len, k) : strips_take(w, len, k, 0);
}
#ifdef SA_HWTEST
int ta_strips(const u32 (*restrict w)[8], const u32 *restrict len, u32 k) {
    const u32 o = emu_where_set(EW_TA_STRIP);
    const int r = ta_strips_body(w, len, k);
    g_emu_where = o;
    return r;
}
#endif

/* ---- Deferred DMA chunks (ta.h "ta_defer") -------------------------------------------------------------------
 *
 * The parse of a DMA chunk in two halves, ta_walk.h's SCAN and DECODE over the same walk (ta_fifo_write's control
 * logic: where a 64-byte parameter ends, what a header does, where a strip begins and ends).
 *
 * SCAN (ta_fifo_dma, the emulation thread, inside the DMA store) does what the guest, or the rest of the TA, can
 * see before the frame is drawn: the list-end interrupts (raised after the walk, in stream order, in the same store),
 * g_frame_lists and g_frame_bytes, the parser's state after the chunk (what the next parameter, from the store queue
 * or another chunk, is parsed with: ps_store), the polygon records (PvrFrame.polys, read by STARTRENDER's texture
 * lookups) and the triangle -> polygon index with the triangle count (PvrFrame.tri_poly, ntris), growing the arrays
 * exactly where the old parse would. The units are copied (the guest reuses its vertex buffer) into the context's
 * buffer. The vertex array's slots for the chunk's triangles are reserved, not written.
 *
 * DECODE (ctx_complete, in the job part: the render job, or the thread that orders the frame) fills those slots from
 * the copy, with the parser state the SCAN started from and the SCAN's verdict for each polygon header (a polygon
 * record was made or not), and merges the chunk's z range into the context's.
 *
 * A chunk the walk cannot take whole is parsed by the old code (TaJobStats.defer_inline). The SCAN has no effect
 * outside its own locals and the arrays' tails (counts restored) until it has succeeded. */

typedef struct TaRun {
    TaParse s;
    /* SCAN */
    TaCtx *c;               /* where polygons and triangle indices go (the context; the shadow in the host check) */
    u32 *dst;               /* the copy of the units */
    u32 stored;             /* triangles that got a slot */
    int full;               /* the arrays could not grow: the rest of the chunk's triangles are left out */
    u32 nirq, lists;
    u8 irq[64];             /* list types of the list ends, in order */
    /* both: the verdict of each polygon header the walk makes a record for (SCAN writes, DECODE reads) */
    u8 *hv;
    u32 hvn;
    /* DECODE */
    PvrVert *verts;         /* the array the slots are in */
    u32 tri0, k, nstore;    /* the chunk's first slot, triangles seen, triangles to store */
    u32 zlo, zhi;           /* this chunk's z range (float bits, the TA's rules) */
    PvrVert ring[2];
} TaRun;

/* param_size() == 64 on a TaParse: a header with a 64-byte global parameter, or a 64-byte vertex. */
static inline int ta_size64(const TaParse *s, u32 w0) {
    switch (w0 >> 29) {
    case 4: {
        const int lt = s->list_type == LIST_NONE ? (int)((w0 >> 24) & 7) : s->list_type;
        if (lt == PVR_LIST_OPAQUE_MOD || lt == PVR_LIST_TRANS_MOD) return 0;
        return poly_global_size(w0) == 64;
    }
    case 7: return s->vertex_size == 64;
    default: return 0;
    }
}

/* A triangle of the current polygon: its slot in tri_poly and the count, with emit_tri's growth and limit. After the
 * first triangle that finds no room the rest of the chunk's triangles are left out (the old parse would try the
 * growth again for each; out of memory is the only case in which that differs). */
static inline void scan_tri(TaRun *R) {
    TaCtx *const c = R->c;
    if (UNLIKELY(R->full)) { g_ta_dropped++; return; }
    if (UNLIKELY(c->ntris >= c->cap_tris) && !tri_room(c)) { R->full = 1; return; }
    c->tri_poly[c->ntris++] = (u32)R->s.poly_idx;
    R->stored++;
}

#define TA_WALK_DECODE 0
#include "core/video/ta_walk.h"
#undef TA_WALK_DECODE

static void ps_load(TaParse *s) {
    s->list_type = g_list_type; s->vertex_size = g_vertex_size; s->poly_idx = g_poly_idx;
    s->is_sprite = g_is_sprite; s->is_modvol = g_is_modvol; s->strip_n = g_strip_n;
    s->pcw = g_pcw;
    memcpy(s->face, g_face, sizeof s->face);
    memcpy(s->face_ofs, g_face_ofs, sizeof s->face_ofs);
    s->sprite_col = g_sprite_col; s->sprite_ofs = g_sprite_ofs;
    memcpy(s->uclip, g_uclip, sizeof s->uclip);
}

/* The state after a walk. The strip is closed and no 64-byte half is pending (the walk's condition); g_strip[] and
 * g_pbuf hold what the old parse would have left there, which nothing reads before it is written. */
static void ps_store(const TaParse *s) {
    g_list_type = s->list_type; g_vertex_size = s->vertex_size; g_poly_idx = s->poly_idx;
    g_is_sprite = s->is_sprite; g_is_modvol = s->is_modvol; g_strip_n = s->strip_n;
    g_pcw = s->pcw;
    memcpy(g_face, s->face, sizeof g_face);
    memcpy(g_face_ofs, s->face_ofs, sizeof g_face_ofs);
    g_sprite_col = s->sprite_col; g_sprite_ofs = s->sprite_ofs;
    memcpy(g_uclip, s->uclip, sizeof g_uclip);
    g_pbuf_words = 0;
    vfast_update();
}

/* Room in the context's chunk buffer (n more units) and verdict table (n more bytes). */
static int defer_room(TaCtx *c, u32 n) {
    if (c->dunits + n > c->dcap) {
        u32 cap = c->dcap ? c->dcap * 2 : 4096; /* units */
        while (cap < c->dunits + n) cap *= 2;
        u32 *nb = (u32 *)realloc(c->dbuf, (size_t)cap * 32u);
        if (!nb) return 0;
        c->dbuf = nb;
        c->dcap = cap;
    }
    if (c->hv_n + n > c->hv_cap) {
        u32 cap = c->hv_cap ? c->hv_cap * 2 : 4096;
        while (cap < c->hv_n + n) cap *= 2;
        u8 *nh = (u8 *)realloc(c->hv, cap);
        if (!nh) return 0;
        c->hv = nh;
        c->hv_cap = cap;
    }
    return 1;
}

/* May this chunk (len bytes, a multiple of 32, at data) be taken by the walk? The conditions the old parse and the
 * walk agree on: a context to capture into that was not drawn yet, no strip and no 64-byte half open, the table and
 * the buffer have room, the vertices are decoded as the TA does (no debug view). */
static int defer_ok(const u8 *data, u32 len) {
    TaCtx *const c = g_cur;
    if (!c || c->rendered || c->dn >= TA_DEFER_CHUNKS || g_pbuf_words || g_strip_n || g_pvr_fullbright) return 0;
    if ((uintptr_t)data & 3) return 0;
    if ((c->dunits + (len >> 5)) * 32u > TA_DEFER_BUF_MAX) return 0;
    return defer_room(c, len >> 5);
}

#ifndef __3DS__
static int defer_check_chunk(const u8 *data, u32 len);
#endif

/* The DMA store's polygon FIFO data: deferred when the walk takes it, else 0 and nothing is changed. */
static int defer_chunk(const u8 *data, u32 len) {
    if (!defer_ok(data, len)) return 0;
    TaCtx *const c = g_cur;
    const u32 n = len >> 5;
    TaRun R;
    R.c = c;
    R.dst = c->dbuf + 8 * c->dunits;
    R.hv = c->hv + c->hv_n;
    R.hvn = 0;
    R.stored = 0;
    R.full = 0;
    R.nirq = R.lists = 0;
    ps_load(&R.s);
    TaChunk ch;
    ch.off = c->dunits;
    ch.units = n;
    ch.tri0 = c->ntris;
    ch.hv0 = c->hv_n;
    ch.init = R.s;
    const u32 np0 = c->npolys, nt0 = c->ntris;
    if (!ta_walk_scan(&R, (const u32 *)data, n)) {
        c->npolys = np0; /* the records and indices past these are never read */
        c->ntris = nt0;
        return 0;
    }
    ch.stored = R.stored;
    c->dch[c->dn++] = ch;
    c->dunits += n;
    c->hv_n += R.hvn;
    ps_store(&R.s);
    g_frame_bytes += len;
    g_frame_lists += R.lists;
    for (u32 i = 0; i < R.nirq; i++) ta_raise(R.irq[i]);
    g_jst.defer_chunks++;
    g_jst.defer_bytes += len;
    return 1;
}

#ifndef __3DS__
static int g_ta_env_done;
/* at exit of a host run with ta_defer: what was deferred, and the check's verdict (mode 2) */
static void ta_defer_report(void) {
    printf("ta_defer: mode %d: %u chunks (%u KB) kept for the job, %u parsed inline, %u decoded later; frames %u, %u KB total\n", g_ta_defer,
           g_jst.defer_chunks, g_jst.defer_bytes >> 10, g_jst.defer_inline, g_jst.defer_decoded, g_jst.frames, g_stat_bytes >> 10);
    TaDeferCheck dc;
    ta_defer_check_stats(&dc);
    if (g_ta_defer == 2)
        printf("ta_defer check: %u chunks compared (%u not taken), %u decoded chunks compared: differences: state %u, counts %u, polygons %u, "
               "triangle index %u, interrupts %u, vertices %u, z range %u, other %u\n",
               dc.chunks, dc.skipped, dc.frames_checked, dc.bad_state, dc.bad_counts, dc.bad_polys, dc.bad_tri_poly,
               dc.bad_irq, dc.bad_verts, dc.bad_z, dc.bad_other);
}
/* host runner: SA_TA_DEFER=0|1|2 (ta.h), read at the first DMA */
static void ta_defer_env(void) {
    const char *v = getenv("SA_TA_DEFER");
    g_ta_env_done = 1;
    if (v) g_ta_defer = atoi(v);
    if (g_ta_defer) atexit(ta_defer_report);
}
#endif

void ta_fifo_dma(const u8 *data, u32 len) {
#ifndef __3DS__
    if (UNLIKELY(!g_ta_env_done)) ta_defer_env();
#endif
    if (g_ta_defer && len && !(len & 31u)) {
#ifndef __3DS__
        const u64 t0 = g_prof_clock ? g_prof_clock() : 0;
        const int done = g_ta_defer == 2 ? defer_check_chunk(data, len) : defer_chunk(data, len);
        if (g_prof_clock) g_prof_ta += g_prof_clock() - t0;
        if (done) return;
#else
        if (defer_chunk(data, len)) return;
#endif
        g_jst.defer_inline++;
    }
    ta_fifo_write(0x10000000u, data, len);
}

#ifndef __3DS__
static PvrVert *g_sh_verts; /* the host check's decode target */
#endif

/* ---- STARTRENDER ------------------------------------------------------------- */

/* Draw order (PvrFrame.order): the opaque, punch-through and translucent
 * triangles, each list in capture order. In auto-sort mode (ISP_FEED_CFG bit
 * 0 clear) the translucent part is sorted back to front; with bit 0 set it
 * keeps the submission order (the game sorted it). The PVR sorts translucent
 * fragments per pixel; one depth per triangle (the key) stands in for that,
 * and the grid refinement repairs that order where a coarse per-pixel check
 * finds it wrong. g_ta_tsort (3DS config tsort, host SA_TSORT) picks the mode:
 *   0  the first order (A/B comparisons): the clamped key, no
 *      cull, no refinement;
 *   1  the visible-centre key and the off-screen cull;
 *   2  (default) the clamped key, the cull and the refinement;
 *   3  the visible-centre key, the cull and the refinement.
 * Modes 2 and 3 end with the local-pair pass (gs_local, below; g_ta_tlocal, 3DS config tlocal, host SA_TLOCAL).
 * Against the per-pixel sorted reference (pvr_soft.c, SA_PVR_PIXSORT=1), as
 * pixels off by more than 16 levels in 114 captured frames (34 from Windy
 * Valley, Station Square, Emerald Coast and Mystic Ruins in a
 * recorded play session, 60 spread over all of that session's gameplay and cutscenes, 20
 * over play3b's): mode 0 232,064; mode 1 148,246 (17 frames worse than mode
 * 0); mode 2 61,967 (-73%; 2 frames worse: +150 pixels in a corner of play3b
 * 4614, +1 elsewhere); mode 3 66,955 (11 frames worse; the seas, below).
 * Those 114 were taken before the cycle and full-table work (the grid
 * refinement, below). On 340 frames (tools/research/tsort_acc.c: 222 spread over
 * az-0001, 84 over play3b, the 34 Windy Valley and other frames above; the
 * first 306 picked from the cycles, full tables and large repairs): mode 0
 * 800,536; mode 2 as first merged 623,106; now 294,780 (-63% from mode 0; 20
 * frames worse than mode 0, 9 before).
 *
 * order_qsort is the reference: three passes over the triangles and a qsort
 * with cmp_trans. order_radix builds the same array with one pass over the
 * triangles and an LSD radix sort on a key computed once per translucent
 * triangle. For depths without NaN, cmp_trans is a total order on (depth,
 * index), so a stable sort by key of the triangles in index order gives
 * exactly qsort's result. A NaN depth makes cmp_trans inconsistent (qsort's
 * result is then undefined and differs between C libraries); the radix sort
 * puts NaN depths first, in index order. tools/research/ta_sort_check.c compares the
 * two over a replay and checks the cull and the refinement. order_qsort also
 * draws the frame if the sort buffer cannot grow (then without the
 * refinement: its work memory is that buffer).
 *
 * The key (trans_depth). A triangle inside the render area is keyed by the
 * sum of its corner z (1/w), 3 x z at its centroid. For a triangle that
 * reaches outside the render area that point can lie far off screen, at a
 * depth none of its pixels has: near-plane clipped geometry ends in corners
 * millions of pixels away at z = 1 (the near plane). The Station Square
 * opening (play3, frame 4000) draws its sea like that: on screen its z stays
 * below 0.0009, under the full-screen backdrop picture (z = 0.001) that covers
 * it on a Dreamcast, but its corner sum (about 2) sorted it in front of the
 * backdrop (a blue shape on the rooftop). Such a triangle is keyed by its
 * visible part (visible_depth), the triangle clipped to the render area:
 *   clamped (modes 0, 2): the corner sum clamped to 3 x the z range of that
 *     part (at every 100th frame of play3 the error fell by 39%).
 *     A sheet the near plane clips gets the near end of its range: right for
 *     the sea over the shallow water and the beach (Emerald Coast, Station
 *     Square), wrong for Windy Valley's mist and cloud sheets, which then
 *     cover the platforms inside their range. The refinement fixes the mist
 *     (the platforms are more than 2% nearer at the samples there).
 *   visible centre (modes 1, 3): 3 x the z of the triangle's plane at the
 *     centre of the bounding box of that part, kept inside the part's z range.
 *     It fixes the mist on its own (31 Windy Valley and other frames: 87,155
 *     pixels to 41,067), but it moves the Emerald Coast and Station Square
 *     seas behind the shallow-water layers they cover, which lie within 2%
 *     of them (az-0001 25565: 770 pixels to 23,968), where the refinement
 *     leaves the key order alone.
 * Other single values tried before (the nearest or farthest visible z, the
 * minimum corner z, cutting the triangles into on-screen bands keyed by their
 * own centroids) each broke near-coplanar layers that the corner sums order
 * right (Emerald Coast's sea over its shore foam, the hotel pool's water
 * layers): there the right order changes across the screen by less than the
 * depth difference between the points such values compare.
 *
 * The cull (modes 1-3). A translucent triangle entirely beyond one edge of
 * the render area (all corners x < 0, or all x > W, or the same in y) covers
 * no pixel centre: the PVR renders only the tiles of GLOB_TILE_CLIP,
 * pvr_soft.c draws that area, pvr_c3d.c maps it to its 320 x 240 scissor; a
 * user tile clip only takes more away. Such triangles (32% of the
 * translucent ones in the 114 frames) leave the order, so the sort and the
 * refinement see fewer triangles and the 3DS renderer splits fewer batches
 * (112,011 to 85,412 in mode 2, -24%). W and H count as at least 640 and
 * 480, the frame that pvr_hud.c tags HUD rectangles in (the bottom screen
 * draws those wherever the top does not), and a NaN or -0 corner never
 * counts as beyond: both pictures stay exactly the same (mode 0's key with
 * the cull renders the 114 frames identically). The z range the renderers
 * map depth with (PvrFrame.vert_zmin, vert_zmax) is the TA's and still
 * counts the culled triangles. */

/* 0-3: see above (ta.h). Read once per frame. */
int g_ta_tsort = 2;
int g_ta_tlocal = 2; /* the local-pair pass: 0 off, 1 on (it costs 4.4% of the 3DS's work time, see "local pairs"), 2 (default) while a story event plays: gameplay costs nothing */
f32 (*g_ta_cull_xpad)(f32 w); /* 3D's: the cull's side margin of a frame drawn as a pair (ta.h) */
#define SORT_CULL(m) ((m) != 0)
#define SORT_CENTRE_KEY(m) ((m) & 1)
#define SORT_REFINE(m) ((m) >= 2)

/* ---- the render job's JOB PART begins here -----------------------------------------------------------------
 *
 * From here to "the JOB PART ends" (the draw order, ta_frame_order and ta_frame_release) the code may run on a
 * thread other than the emulation thread, later than the STARTRENDER it belongs to, while the guest runs on
 * (ta.h "the render job", docs/design/fast-apps.md "Render job"). It reads only
 *   - the frame it is given: polys, verts, tri_poly, ntris, regs. Nobody writes them while the frame is held
 *     (ta_frame_release ends the hold);
 *   - the parameters sort_params took on the emulation thread (TaSortParams): the mode, the render area, the
 *     local-pair verdict. Not g_ta_tsort and g_ta_tlocal themselves, which a platform may change at any time;
 *   - memory of its own, used by one frame at a time (g_order_owner): g_order, the sort buffer and the GsArena
 *     laid over it, the statics below, the radix histogram and the refinement's statistics.
 * Not the guest's memory (main RAM, VRAM, the Holly registers), nor the log, nor the FPU mode of the guest:
 * the compiler refuses the accessors in this part (the macros below make their names undeclared; the
 * originals come back at the end). Allocation goes through malloc/realloc/free, which the job's thread may
 * use (the 3DS: newlib's locks) and which are counted apart (g_job_bytes). */
#include "core/video/job_part.h"

/* ---- ta_defer's DECODE (see "Deferred DMA chunks" above) ------------------------------------------------------
 * Fills the slots the SCAN reserved: runs on whichever thread completes the frame (ta_frame_order), later than the
 * DMA. Reads the chunk, its verdicts and state; writes the vertex slots, its own TaRun, and (production) the
 * context's z range. */

/* z_range's rule on a chunk's own range */
static inline void dec_z(TaRun *R, u32 b) {
    if (b - 0x00800000u <= 0x7149F2CAu - 0x00800000u) {
        if (b < R->zlo) R->zlo = b;
        if (b > R->zhi) R->zhi = b;
    }
}

/* emit_tri without the capture: triangle number k of the chunk goes to its slot if the SCAN stored it. */
static inline void dec_emit(TaRun *R, const PvrVert *a, const PvrVert *b, const PvrVert *c) {
    const u32 k = R->k++;
    if (k >= R->nstore) return;
    PvrVert *const o = &R->verts[(size_t)(R->tri0 + k) * 3];
    o[0] = *a; o[1] = *b; o[2] = *c;
    const int lt = R->s.list_type;
    if (lt == PVR_LIST_OPAQUE || lt == PVR_LIST_TRANS || lt == PVR_LIST_PUNCH) { /* only the lists STARTRENDER draws */
        dec_z(R, f2u(a->z));
        dec_z(R, f2u(b->z));
        dec_z(R, f2u(c->z));
    }
    if (!(R->s.pcw & 2)) { /* flat shading: the last vertex supplies the colour */
        o[0].col = o[1].col = c->col;
        o[0].ofs = o[1].ofs = c->ofs;
    }
}

/* polygon_vertex on a TaParse: the vertex parameter p (32 or 64 bytes) of the current polygon. */
static inline void ta_dec_vertex(const TaParse *s, const u32 *p, PvrVert *v) {
    const u32 pcw = s->pcw;
    const int col = (pcw >> 4) & 3, tex = (pcw >> 3) & 1, volume = (pcw >> 6) & 1, uv16b = pcw & 1;
    v->x = u2f(p[1]); v->y = u2f(p[2]); v->z = u2f(p[3]);
    v->u = v->v = 0.0f;
    v->col = 0xFFFFFFFFu;
    v->ofs = 0;
    if (!tex) {
        if (volume) {
            if (col == 0) v->col = p[4];
            else v->col = intensity(s->face, p[4]);
        } else if (col == 0) v->col = p[6];
        else if (col == 1) v->col = pack_argb(p[4], p[5], p[6], p[7]);
        else v->col = intensity(s->face, p[6]);
    } else {
        if (uv16b) { v->u = uv16(p[4]); v->v = uv16lo(p[4]); }
        else { v->u = u2f(p[4]); v->v = u2f(p[5]); }
        if (col == 0) { v->col = p[6]; v->ofs = p[7]; }
        else if (col == 1 && !volume) {
            v->col = pack_argb(p[8], p[9], p[10], p[11]);
            v->ofs = pack_argb(p[12], p[13], p[14], p[15]);
        } else {
            v->col = intensity(s->face, p[6]);
            v->ofs = intensity(s->face_ofs, p[7]);
        }
    }
}

#define TA_WALK_DECODE 1
#include "core/video/ta_walk.h"
#undef TA_WALK_DECODE

#ifndef __3DS__
static void defer_check_decoded(const TaCtx *c, const TaChunk *ch, const TaRun *R);
static void strips_check_made(const TaCtx *c, const TaStripRec *r, const u32 *end, u32 nt, u32 zlo, u32 zhi);
/* the host checks (mode 2 of the capture's kind): its strips' triangles were made at once as well */
static inline int strips_twice(const TaCtx *c) { return (c->ix ? g_ta_stripidx : g_ta_stripjob) == 2; }
#endif

/* Decodes the context's chunks not decoded yet into verts (the context's array; the host check: its shadow), and
 * with merge adds their z range to the context's. lo, hi: widened to the triangle slots [lo, hi) written. The context
 * belongs to the frame being completed (busy), so nobody else writes it. */
static inline u32 fnv_words(u32 h, const void *p, size_t bytes) {
    const u32 *w = (const u32 *)p;
    for (size_t i = 0; i < bytes / 4; i++) h = (h ^ w[i]) * 16777619u;
    return h;
}

static void ctx_decode(TaCtx *c, PvrVert *verts, u32 from, u32 dn, int merge, u32 *dig, u32 *lo, u32 *hi) {
    for (u32 i = from; i < dn; i++) {
        const TaChunk *const ch = &c->dch[i];
        TaRun R;
        R.s = ch->init;
        R.hv = c->hv + ch->hv0;
        R.hvn = 0;
        R.verts = verts;
        R.tri0 = ch->tri0;
        R.k = 0;
        R.nstore = ch->stored;
        R.zlo = 0xFFFFFFFFu;
        R.zhi = 0;
        ta_walk_decode(&R, c->dbuf + 8 * (size_t)ch->off, ch->units);
        if (merge) {
            if (R.zlo < c->zlo) c->zlo = R.zlo;
            if (R.zhi > c->zhi) c->zhi = R.zhi;
        }
        if (ch->stored) {
            if (ch->tri0 < *lo) *lo = ch->tri0;
            if (ch->tri0 + ch->stored > *hi) *hi = ch->tri0 + ch->stored;
        }
#ifndef __3DS__
        defer_check_decoded(c, ch, &R);
#endif
        if (dig) { /* the verify build's digest: the chunk's stored vertices and its z range */
            *dig = fnv_words(*dig, &verts[(size_t)ch->tri0 * 3], (size_t)ch->stored * 3 * sizeof(PvrVert));
            *dig = (*dig ^ R.zlo) * 16777619u;
            *dig = (*dig ^ R.zhi) * 16777619u;
        }
        __atomic_fetch_add(&g_jst.defer_decoded, 1u, __ATOMIC_RELAXED);
    }
}

/* stripjob: the triangles of the context's records [from, rn) into verts, with ctx_decode's merge, digest and range.
 * Reads the records and what they point at in the arena; nobody writes either while the frame holds the context. */
static void ctx_expand(TaCtx *c, PvrVert *verts, u32 from, u32 rn, int merge, u32 *dig, u32 *lo, u32 *hi) {
    for (u32 i = from; i < rn; i++) {
        const TaStripRec *const r = &c->sr[i];
        const u32 *const end = i + 1 < rn ? r[1].l : c->slt;
        TaVertWords *const o = (TaVertWords *)&verts[(size_t)r->tri0 * 3];
        u32 zlo = 0xFFFFFFFFu, zhi = 0;
        const u32 nt = (u32)(strips_make(o, r->w + (SJ_PLANT(3) ? 9 : 1), r->l, (u32)(end - r->l), &zlo, &zhi) - o) / 3u;
        if (merge && !SJ_PLANT(8)) {
            if (zlo < c->zlo) c->zlo = zlo;
            if (zhi > c->zhi) c->zhi = zhi;
        }
        if (nt) {
            if (r->tri0 < *lo) *lo = r->tri0;
            if (r->tri0 + nt > *hi && !(SJ_PLANT(9) && i > from)) *hi = r->tri0 + nt;
        }
#ifndef __3DS__
        if (strips_twice(c) && verts == g_sh_verts) strips_check_made(c, r, end, nt, zlo, zhi);
#endif
        if (dig) { /* the verify build's digest */
            *dig = fnv_words(*dig, o, (size_t)nt * 3 * sizeof(PvrVert));
            *dig = (*dig ^ zlo) * 16777619u;
            *dig = (*dig ^ zhi) * 16777619u;
        }
    }
}

/* What the capture left to the job, made: the chunks [dd, dn) and the strip records [rd, rn), each into the context's
 * array or (the host checks, mode 2) the shadow one. */
static void ctx_make(TaCtx *c, u32 dd, u32 rd, int merge, u32 *dig, u32 *lo, u32 *hi) {
    PvrVert *dv = c->verts, *rv = c->verts;
    int dm = merge, rm = merge;
#ifndef __3DS__
    if (g_ta_defer == 2) dv = g_sh_verts, dm = 0;
    if (strips_twice(c)) rv = g_sh_verts, rm = 0;
#endif
    ctx_decode(c, dv, dd, c->dn, dm, dig, lo, hi);
    ctx_expand(c, rv, rd, c->rn - (SJ_PLANT(10) && c->rn > 1), rm, dig, lo, hi);
}

/* The records of a context whose arena goes away (ta_set_vert_hooks: the emulation thread, no job in flight). */
static void ctx_strips_now(TaCtx *c) {
    u32 lo = 0xFFFFFFFFu, hi = 0;
    ctx_expand(c, c->verts, __atomic_load_n(&c->rdone, __ATOMIC_ACQUIRE), c->rn, 1, NULL, &lo, &hi);
}

/* The frame is complete: its deferred chunks decoded, its strip records made triangles and its z range final (the first
 * call does the work). A frame drawn by index (stripidx) leaves the records as they are. */
static void frame_complete(TaSlot *s) {
    TaCtx *const c = s->ctx;
    PvrFrame *const f = &s->f;
    if (!c) return;
    const u32 dd = __atomic_load_n(&c->ddone, __ATOMIC_ACQUIRE);
    const u32 rd = s->byidx ? c->rn : __atomic_load_n(&c->rdone, __ATOMIC_ACQUIRE);
    if (dd != c->dn || rd != c->rn) {
        u32 lo = 0xFFFFFFFFu, hi = 0, dig = 2166136261u;
        u32 *pdig = NULL; /* the digest is the verify build's */
        (void)dig;
        if (SJ_PLANT(13)) __atomic_store_n(&c->rdone, c->rn, __ATOMIC_RELEASE);
        render_job_step(RJ_STEP_DECODE);
#ifdef PVR_RJ_VERIFY
        s->vd_from = dd;
        s->vd_rfrom = rd;
        pdig = &dig;
#endif
        ctx_make(c, dd, rd, 1, pdig, &lo, &hi);
        if (c->jcount && lo < hi) { /* the capture's second frame makes what the first one, drawn by index, left */
            if (c->jfirst < lo) lo = c->jfirst;
            if (c->jfirst + c->jcount > hi) hi = c->jfirst + c->jcount;
        }
        c->jfirst = lo < hi ? lo : 0;
        c->jcount = lo < hi ? hi - lo : 0;
        __atomic_store_n(&c->ddone, c->dn, __ATOMIC_RELEASE);
        if (!s->byidx || SJ_PLANT(20)) __atomic_store_n(&c->rdone, c->rn, __ATOMIC_RELEASE);
#ifdef PVR_RJ_VERIFY
        s->vd_dig = dig;
        s->vd_set = 1;
#endif
    }
#ifdef PVR_RJ_VERIFY
    else if (s->vd_set) {
        /* the verify build (docs/design/fast-apps.md "Render job", rule 8): the second completion of a frame (the job after the emulation
         * thread's shadow build, or the other way round on the host) makes the same chunks and records again, into the
         * same slots, from the buffers as it sees them now, and compares: a stale view of them, or a change after the
         * first time, shows. Not with a mode 2 (the shadow array). */
        u32 lo = 0xFFFFFFFFu, hi = 0, dig = 2166136261u;
        s->vd_set = 0;
        if (g_ta_defer != 2 && g_ta_stripjob != 2 && g_ta_stripidx != 2) {
            ctx_make(c, s->vd_from, s->vd_rfrom, 0, &dig, &lo, &hi);
            __atomic_fetch_add(&g_jst.defer_verified, 1u, __ATOMIC_RELAXED);
            if (dig != s->vd_dig) __atomic_fetch_add(&g_jst.defer_verify_bad, 1u, __ATOMIC_RELAXED);
        }
    }
#endif
    f->dfr_first = c->jfirst; /* also for a second frame of the same capture: its flush asks for the same slots */
    f->dfr_count = c->jcount;
    if (s->zpend) {
        if (c->zlo <= c->zhi) { f->vert_zmin = u2f(c->zlo); f->vert_zmax = u2f(c->zhi); }
        else { f->vert_zmin = 1.0f; f->vert_zmax = 0.0f; } /* no vertex counted */
        s->zpend = 0;
    }
}

/* The render area (GLOB_TILE_CLIP, pixels) of the frame being ordered. */
static f32 g_sort_w = 640.0f, g_sort_h = 480.0f;
/* The frame's mode (g_ta_tsort clamped to 0..3) and the cull rectangle's
 * edges as float bits: max(W, 640), max(H, 480), and the sides' margin
 * (ta_cull.h; 0 but in a frame drawn as a 3D pair). */
static int g_sort_mode = 2;
/* The local-pair pass runs for this frame (TaSortParams.local). */
static int g_sort_local;
static TaCull g_cull = {0x80000000u, 0x44200000u, 0x43F00000u};
/* Host SA_PVR_SORT_SUM=1: sort by the plain corner sum (the order before the
 * clamp), for comparisons. Never set on the 3DS. */
static int g_sort_sum_only;

/* All corners in the render area: 0 <= x <= W and 0 <= y <= H, as integer
 * compares of the float bits (from +0 up, floats order like their bits; a
 * negative value, -0 or a NaN has bits above W's and counts as outside, which
 * only costs the exact test of visible_depth). Runs for every translucent
 * triangle, so no VFP compares. */
static inline int tri_inside(const PvrVert *v) {
    const u32 wb = f2u(g_sort_w), hb = f2u(g_sort_h);
    return f2u(v[0].x) <= wb && f2u(v[1].x) <= wb && f2u(v[2].x) <= wb && f2u(v[0].y) <= hb &&
           f2u(v[1].y) <= hb && f2u(v[2].y) <= hb;
}

/* The cull test (see above): all corners beyond one edge of [-m, Wc + m] x [0, Hc] (ta_cull.h; m = 0 but in a 3D
 * pair, and then the test is the one before the margin existed, bit for bit). */
static inline int tri_offscreen(const PvrVert *v) { return ta_cull_offscreen(v, &g_cull); }

/* The depth of triangle v (corner sum `sum`), which reaches outside the
 * render area, from its visible part (see above); `sum` itself if no part is
 * visible or the arithmetic breaks down (NaN, infinities). The visible part
 * is the triangle clipped to the render area (Sutherland-Hodgman in double:
 * off-screen corners reach millions of pixels). z is affine in screen space,
 * so it interpolates exactly along the cut edges, and its extremes over the
 * convex part are at the part's corners. Renderer input only: STARTRENDER
 * runs this with round-to-nearest (ta_start_render), and no emulated state
 * depends on the draw order. */
static __attribute__((noinline)) f32 visible_depth(const PvrVert *v, f32 sum) {
    const f32 w = g_sort_w, h = g_sort_h;
    if ((v[0].x < 0.0f && v[1].x < 0.0f && v[2].x < 0.0f) || (v[0].x > w && v[1].x > w && v[2].x > w) ||
        (v[0].y < 0.0f && v[1].y < 0.0f && v[2].y < 0.0f) || (v[0].y > h && v[1].y > h && v[2].y > h))
        return sum; /* entirely beyond one edge (mode 0; the others cull these first): not drawn */
    /* a triangle cut by 4 edges has at most 7 corners; rounding near an edge
     * could add crossings, so the arrays have room to spare and a guard */
    double x[2][16], y[2][16], z[2][16];
    int n = 3, cur = 0;
    for (int k = 0; k < 3; k++) { x[0][k] = v[k].x; y[0][k] = v[k].y; z[0][k] = v[k].z; }
    for (int e = 0; e < 4; e++) {
        const double *cx = x[cur], *cy = y[cur], *cz = z[cur];
        double *ox = x[cur ^ 1], *oy = y[cur ^ 1], *oz = z[cur ^ 1];
        double d[16];
        for (int i = 0; i < n; i++) /* inside edge e when >= 0: x >= 0, x <= W, y >= 0, y <= H */
            d[i] = e == 0 ? cx[i] : e == 1 ? (double)w - cx[i] : e == 2 ? cy[i] : (double)h - cy[i];
        int m = 0;
        for (int i = 0; i < n; i++) {
            if (m > 14) return sum; /* an edge adds at most 2 corners */
            int j = i + 1 == n ? 0 : i + 1;
            int in_i = d[i] >= 0.0, in_j = d[j] >= 0.0;
            if (in_i) { ox[m] = cx[i]; oy[m] = cy[i]; oz[m] = cz[i]; m++; }
            if (in_i != in_j) {
                double t = d[i] / (d[i] - d[j]);
                ox[m] = cx[i] + (cx[j] - cx[i]) * t;
                oy[m] = cy[i] + (cy[j] - cy[i]) * t;
                oz[m] = cz[i] + (cz[j] - cz[i]) * t;
                m++;
            }
        }
        n = m;
        cur ^= 1;
        if (n < 3) return sum; /* nothing of it is drawn */
    }
    const double *px = x[cur], *py = y[cur], *pz = z[cur];
    double lo = pz[0], hi = pz[0], x0 = px[0], x1 = px[0], y0 = py[0], y1 = py[0];
    for (int i = 1; i < n; i++) {
        if (pz[i] < lo) lo = pz[i];
        if (pz[i] > hi) hi = pz[i];
        if (px[i] < x0) x0 = px[i];
        if (px[i] > x1) x1 = px[i];
        if (py[i] < y0) y0 = py[i];
        if (py[i] > y1) y1 = py[i];
    }
    if (!SORT_CENTRE_KEY(g_sort_mode)) { /* the corner sum clamped to the visible range */
        lo *= 3.0;
        hi *= 3.0;
        if (!(lo - lo == 0.0 && hi - hi == 0.0)) return sum; /* NaN or infinite */
        if ((double)sum > hi) return (f32)hi;
        if ((double)sum < lo) return (f32)lo;
        return sum;
    }
    /* z is affine in screen space: its plane through the three corners,
     * evaluated at the centre of the visible part's bounding box */
    const double e1x = (double)v[1].x - v[0].x, e1y = (double)v[1].y - v[0].y;
    const double e2x = (double)v[2].x - v[0].x, e2y = (double)v[2].y - v[0].y;
    const double d1 = (double)v[1].z - v[0].z, d2 = (double)v[2].z - v[0].z;
    const double det = e1x * e2y - e2x * e1y;
    if (det == 0.0) return sum;
    double r = v[0].z + ((d1 * e2y - d2 * e1y) * (0.5 * (x0 + x1) - v[0].x) +
                         (e1x * d2 - e2x * d1) * (0.5 * (y0 + y1) - v[0].y)) / det;
    if (r < lo) r = lo; /* rounding, or a sliver whose centre is off the part */
    if (r > hi) r = hi;
    r *= 3.0;
    if (!(r - r == 0.0)) return sum; /* NaN or infinite */
    return (f32)r;
}

/* The depth a translucent triangle is sorted by (see above). */
static inline f32 trans_depth(const PvrVert *v) {
    f32 sum = v[0].z + v[1].z + v[2].z;
    return g_sort_sum_only || tri_inside(v) ? sum : visible_depth(v, sum);
}

/* The frame's order leaves the triangle out (modes 1-3, see above). */
static inline int trans_culled(const PvrVert *v) { return SORT_CULL(g_sort_mode) && tri_offscreen(v); }

static const PvrVert *g_sort_verts;

static int cmp_trans(const void *pa, const void *pb) {
    u32 a = *(const u32 *)pa, b = *(const u32 *)pb;
    const PvrVert *va = &g_sort_verts[a * 3], *vb = &g_sort_verts[b * 3];
    f32 za = trans_depth(va);
    f32 zb = trans_depth(vb);
    if (za < zb) return -1; /* far (small 1/w) first */
    if (za > zb) return 1;
    return a < b ? -1 : a > b ? 1 : 0;
}

static void order_qsort(const TaCtx *c, int sort, u32 *out, u32 counts[3]) {
    static const u8 k_pass[3] = {PVR_LIST_OPAQUE, PVR_LIST_PUNCH, PVR_LIST_TRANS};
    u32 n = 0;
    for (int pass = 0; pass < 3; pass++) {
        u32 start = n;
        for (u32 t = 0; t < c->ntris; t++)
            if (c->polys[c->tri_poly[t]].list == k_pass[pass] && !(pass == 2 && trans_culled(&c->verts[t * 3])))
                out[n++] = t;
        counts[pass] = n - start;
    }
    if (sort && counts[2] > 1) {
        g_sort_verts = c->verts;
        qsort(out + counts[0] + counts[1], counts[2], sizeof(u32), cmp_trans);
    }
}

/* Radix key of depth z: the float mapped to a u32 whose unsigned order is
 * the order cmp_trans sees. Positive floats get the sign bit set, negative
 * ones are inverted (sign-magnitude to offset binary). Every depth that
 * compares equal to 0.0f (+0, -0, and denormals on an FPU that treats them as
 * zero) takes the key of +0, as cmp_trans ties them; other equal floats have
 * equal bits. NaN takes 0, below -inf. */
static inline u32 depth_key(f32 z) {
    if (!(z < 0.0f) && !(z > 0.0f)) return z == z ? 0x80000000u : 0; /* zero or NaN */
    u32 b = f2u(z);
    return b ^ ((0u - (b >> 31)) | 0x80000000u);
}
#ifdef TA_SORT_CHECK
static inline u32 trans_key(const PvrVert *v) { return depth_key(trans_depth(v)); } /* sort_trans's key */
#endif

/* Two halves of g_cap_sort items: the radix sort's ping-pong buffers, and
 * before that the punch-through and translucent lists of order_radix (u32
 * stores; a struct of u32 may alias them, a u64 would not). After the sort
 * the whole buffer is free: gs_refine works in it. */
typedef struct SortItem { u32 key, idx; } SortItem;
static SortItem *g_sort_buf;
static u32 g_cap_sort;

/* Room for n triangles. The buffer grows to a power of two the first time a
 * frame needs more, so it is allocated a few times per run, not per frame.
 * Returns 0 if it cannot grow (that frame takes order_qsort). */
static int sort_buf_fit(u32 n) {
    if (n <= g_cap_sort) return 1;
    u32 cap = 4096;
    while (cap < n) cap *= 2;
    free(g_sort_buf);
    g_job_bytes -= g_cap_sort * 2u * (u32)sizeof(SortItem);
    g_sort_buf = (SortItem *)malloc((size_t)cap * 2 * sizeof(SortItem));
    g_cap_sort = g_sort_buf ? cap : 0;
    if (!g_sort_buf) job_alloc_failed("sort buffer", cap * 2u * (u32)sizeof(SortItem));
    g_job_bytes += g_cap_sort * 2u * (u32)sizeof(SortItem);
    return g_sort_buf != NULL;
}

/* digit counts -> first output slot of each digit */
static inline void radix_offsets(u32 *h) {
    u32 sum = 0;
    for (int j = 0; j < 256; j++) {
        u32 n = h[j];
        h[j] = sum;
        sum += n;
    }
}

/* One stable counting pass on the key byte at bit sh (a constant after
 * inlining): items to dst, or only their indices to out_idx. */
static inline __attribute__((always_inline)) void radix_pass(const SortItem *src, u32 n, SortItem *dst, u32 *out_idx,
                                                             u32 *h, u32 sh) {
    radix_offsets(h);
    const SortItem *end = src + n;
    if (out_idx) {
        for (; src < end; src++) out_idx[h[(src->key >> sh) & 0xFF]++] = src->idx;
    } else {
        for (; src < end; src++) {
            SortItem it = *src;
            dst[h[(it.key >> sh) & 0xFF]++] = it;
        }
    }
}

/* Sorts the n (> 1) translucent triangles idx[] (ascending) into out[],
 * leaving out the culled ones; returns how many it kept. Keys into a[], then
 * one stable counting pass per key byte, low byte first, between a[] and b[];
 * the last pass writes the indices to out[]. A pass in which every key has
 * the same byte would move nothing and is skipped. idx may be b's memory (it
 * is read before the first pass writes b). */
static u32 sort_trans(const PvrVert *verts, const u32 *idx, u32 n, SortItem *a, SortItem *b, u32 *out) {
    static u32 hist[4][256];
    memset(hist, 0, sizeof(hist));
    SortItem *ai = a;
    const int cull = SORT_CULL(g_sort_mode);
    for (const u32 *ip = idx, *ie = idx + n; ip < ie; ip++) {
        u32 t = *ip;
        const PvrVert *v = &verts[t * 3];
        const int inside = tri_inside(v); /* trans_depth, with the cull between its two tests */
        if (!inside && cull && tri_offscreen(v)) continue;
        f32 sum = v[0].z + v[1].z + v[2].z;
        f32 z = g_sort_sum_only || inside ? sum : visible_depth(v, sum);
        u32 k = depth_key(z);
        ai->key = k;
        ai->idx = t;
        ai++;
        hist[0][k & 0xFF]++;
        hist[1][(k >> 8) & 0xFF]++;
        hist[2][(k >> 16) & 0xFF]++;
        hist[3][k >> 24]++;
    }
    n = (u32)(ai - a);
    if (!n) return 0;
    u32 k0 = a[0].key;
    int last = -1;
    for (int d = 0; d < 4; d++)
        if (hist[d][(k0 >> (8 * d)) & 0xFF] != n) last = d;
    if (last < 0) { /* all keys equal (or one triangle): index order */
        for (u32 i = 0; i < n; i++) out[i] = a[i].idx;
        return n;
    }
    SortItem *src = a, *dst = b;
    for (int d = 0; d <= last; d++) {
        if (hist[d][(k0 >> (8 * d)) & 0xFF] == n) continue;
        u32 *o = d == last ? out : NULL;
        switch (d) {
        case 0: radix_pass(src, n, dst, o, hist[0], 0); break;
        case 1: radix_pass(src, n, dst, o, hist[1], 8); break;
        case 2: radix_pass(src, n, dst, o, hist[2], 16); break;
        default: radix_pass(src, n, dst, o, hist[3], 24); break;
        }
        SortItem *s = src;
        src = dst;
        dst = s;
    }
    return n;
}

/* order_qsort's result in one pass over the triangles: opaque straight into
 * out, punch-through and translucent into the halves of the sort buffer
 * (room for c->ntris each), then copied or sorted behind them. */
static void order_radix(const TaCtx *c, int sort, u32 *out, u32 counts[3]) {
    u32 nt = c->ntris;
    counts[0] = counts[1] = counts[2] = 0;
    if (!nt) return;
    const PvrPoly *polys = c->polys;
    const u32 *tri_poly = c->tri_poly;
    SortItem *a = g_sort_buf, *b = g_sort_buf + g_cap_sort;
    u32 *op = out, *pp = (u32 *)a, *tp = (u32 *)b;
    for (u32 t = 0; t < nt; t++) {
        u32 l = polys[tri_poly[t]].list;
        if (l == PVR_LIST_OPAQUE) *op++ = t;
        else if (l == PVR_LIST_TRANS) *tp++ = t;
        else if (l == PVR_LIST_PUNCH) *pp++ = t;
    }
    counts[0] = (u32)(op - out);
    counts[1] = (u32)(pp - (u32 *)a);
    counts[2] = (u32)(tp - (u32 *)b);
    if (counts[1]) memcpy(op, a, counts[1] * 4u);
    op += counts[1];
    const u32 *tr = (const u32 *)b;
    if (sort && counts[2] > 1) counts[2] = sort_trans(c->verts, tr, counts[2], a, b, op);
    else if (!SORT_CULL(g_sort_mode)) memcpy(op, tr, counts[2] * 4u);
    else { /* submission order, culled */
        u32 k = 0;
        for (u32 i = 0; i < counts[2]; i++)
            if (!tri_offscreen(&c->verts[tr[i] * 3])) op[k++] = tr[i];
        counts[2] = k;
    }
}

/* ---- grid refinement of the translucent order (modes 2, 3) ------------------
 *
 * One depth per triangle cannot order layers whose right order changes
 * across the screen: a huge sheet clipped by the near plane (Windy Valley's
 * mist) against the platforms under it, a dash panel decal against the floor
 * grating it lies on. gs_refine checks the key order at a coarse grid of
 * pixel centres and repairs it where the depths there say otherwise:
 *  - Samples: (16 gx + 8.5, 16 gy + 8.5), 1,200 on a 640 x 480 frame. Every
 *    translucent triangle, in key order (its rank), adds a hit (rank, the
 *    exact z of its plane) at each sample it covers. A hit farther (by more
 *    than eps = 2%) than one of an earlier rank there is a violation; a frame
 *    without one keeps the key order.
 *  - Edges: at each sample the hits sorted by z (ties: capture order, the
 *    order the PVR draws equal depths in), cut into groups whose depths lie
 *    within eps of the group's first; every hit of a group gets an edge
 *    (drawn before) to every hit of the next group, weighted by the number of
 *    samples that say so, and equal depths an edge in capture order. Within a
 *    group (near-coplanar layers) the key order decides. Opposite edges of a
 *    pair cancel; the stronger keeps the difference.
 *  - Probes: a triangle too small to cover a sample (decals, particles) gets
 *    its exact order against the triangles at the sample nearest its
 *    centroid that may move (sources of net edges against the key order,
 *    closed over the edges), from the depths at its centroid.
 *  - The new order: a topological sort of the edges that keeps the key order
 *    wherever no edge says otherwise, built from the end (the next triangle
 *    drawn before all placed ones is the latest in key order whose
 *    successors are all placed): a triangle that must come earlier is pulled
 *    forward instead of the others being pushed back.
 *  - A cycle (triangles that cross each other, so that no order is right at
 *    every sample) takes only its own triangles out of the repair. The
 *    strongly connected components of the kept edges are found (Tarjan); in
 *    each, the edges that go against the key order are dropped, the weakest
 *    first (weight up to 1, then 4, 16, ... in rounds, a new search after each
 *    round until no cycle is left; the last round, or the work allowance
 *    running short, takes all that are left), and the order is built again.
 *    The edges that agree with the key order cannot close a cycle and stay, as
 *    does every edge between components. A first version kept
 *    the key order for the whole frame at any cycle, so in
 *    motion consecutive renders flipped
 *    between repaired and not (az-0001: 3,301 of 37,521 calls were cycles,
 *    1,207 changes between consecutive renders; play3b: 504 of 15,882 and
 *    212). Breaking the cycle at the triangle with the least outgoing weight
 *    (the prototype) put the rest of the cycle in front of everything else.
 *    Dropping all backward edges of a component at once instead of weakest
 *    first is 2% worse over the test frames; the schedule (4^k, 2^k, 8^k)
 *    hardly matters.
 *  - A full table leaves out what does not fit and repairs with the rest. The
 *    hit table: a triangle's samples all go in or none; the first that does
 *    not fit and every nearer one are left out of the sampling (they keep
 *    their key places). The edge table: a sample's edges all go in or none (a
 *    sample that does not fit is left out, a later one may still fit), and a
 *    probe's edge that does not fit is left out.
 * eps: 3% (the prototype's) left the sea over Station Square's beach worse
 * than the key order (az-0001 40308: 5,952 pixels to 8,470); 2% fixes it
 * (4,362) and is better in total (114 frames: 70,566 to 61,967); 1% is a
 * little better again in total (58,177) but makes more frames worse.
 * Limits, all fixed: more than GS_M translucent triangles, more than GS_K
 * hits at one sample, the probe table, more work units than GS_WORK in the
 * samples, edges, movable triangles and probes (each triangle, row, hit, edge,
 * probe test and placement counts one; building the order from them may spend
 * GS_WORK_B more) or a render area of more than GS_NS samples keep the key
 * order, so a frame always gets the same order whatever came before it. Of
 * az-0001's 37,521 refinements 22 give up (all at GS_WORK, Egg Hornet's smoke
 * and two Windy Valley scenes), before 3,419; of play3b's 15,882 none (532).
 * The median refined frame needs 14,000 work units, the 99th percentile
 * 61,000 (az-0001); on the host a work unit costs about 2-6 ns. A triangle
 * with a corner more than 4,096 pixels away has its depth plane in double (in
 * float a sheet the near plane clips can be 50% off at the screen). The
 * memory is the sort buffer (dead after the radix sort), which these modes
 * keep at GS_MIN_ITEMS items (256 KB) or more. Renderer input only. */

#define GS_SHIFT 4u          /* sample step: 16 px */
#define GS_OFF 8.5f          /* first sample at (8.5, 8.5) */
#ifndef GS_EPS
#define GS_EPS 0.02f
#endif
#define GS_NS 1280u          /* samples: 40 x 32 (640 x 512) */
#define GS_M 8192u           /* translucent triangles (ranks are u16) */
#define GS_HITS 10240u       /* sample hits (links are u16) */
#define GS_K 1024u           /* hits at one sample */
#define GS_SLOT_BITS 13u
#define GS_SLOTS (1u << GS_SLOT_BITS) /* edge hash slots */
#define GS_EDGES 6144u       /* edges: 3/4 of the slots */
#define GS_WORK 65536u       /* work units per frame for the samples, edges, movable triangles and probes */
#define GS_WORK_B 24576u     /* more, for building the order from them (kept edges, cycles, placement) */
#define GS_PROBES 16384u     /* probe tests per frame */
#define GS_END 0xFFFFu
#define GS_WIDE_BITS 0x45800000u /* 4096.0f: a corner farther than this from the origin takes the double plane */
#define GS_ROUNDS 7u         /* cycle breaking: rounds of Tarjan and edge dropping at most */
#define GS_MIN_ITEMS 16384u  /* sort buffer items (16 bytes each) these modes keep */

typedef struct GsHit { f32 z; u16 r, next; } GsHit;
/* The work memory, laid over the sort buffer. Phase A (samples, edges,
 * probes) and phase B (the topological sort) share the hit and edge areas. */
typedef struct TA_MAY_ALIAS GsArena {
    u16 head[GS_NS];   /* each sample's last hit (a list back to its first; for the probes only the
                        * movable ones), GS_END: none */
    u16 cnt[GS_NS];    /* hits per sample */
    f32 zmax[GS_NS];   /* nearest z of the hits so far */
    union {
        GsHit hit[GS_HITS];
        struct {
            u16 src[GS_EDGES]; /* B: the sources of the kept edges, by destination (GS_END: dropped) */
            u16 wt[GS_EDGES];  /* their net weights */
            u16 idx[GS_M], low[GS_M], root[GS_M]; /* cycles: Tarjan's numbers; the component of each triangle */
        } in;
    } h;
    union {
        struct { u32 key[GS_SLOTS]; u16 w[GS_SLOTS]; u16 list[GS_EDGES]; } e; /* A: edge hash, slots in insertion order */
        u16 heap[GS_EDGES]; /* B: released triangles (a max-heap) */
        struct { u16 stk[GS_M], cst[GS_M]; } t; /* cycles: Tarjan's stack and call stack */
    } e;
    f32 kz[GS_K];      /* one sample's hits */
    u16 kr[GS_K];
    u8 flag[GS_M];     /* GS_F_* */
    u32 out[GS_M];     /* A: net edges (movable closure); B: the new order */
    u16 start[GS_M + 2]; /* B: first kept edge into each triangle */
    u16 pend[GS_M];    /* B: kept edges out of each triangle whose destination is not placed */
} GsArena;
_Static_assert(sizeof(GsArena) <= GS_MIN_ITEMS * 2u * sizeof(SortItem), "gs_refine's memory exceeds the sort buffer");
_Static_assert(GS_M >= GS_EDGES, "GsArena.out holds the net edges");
_Static_assert(GS_EDGES <= GS_SLOTS / 4u * 3u && GS_HITS < GS_END && GS_M < GS_END, "u16 links");

enum { GS_F_SAMPLED = 1, GS_F_SKIP = 2, GS_F_MOVE = 4, GS_F_WAIT = 8, GS_F_DONE = 16 };

/* Results (GsStats.result): refined, key order kept, or given up (key order). */
enum { GS_KEPT = 0, GS_REFINED = 1, GS_NO_MEMORY = -1, GS_TOO_MANY = -2, GS_TOO_WIDE = -3, GS_HITS_FULL = -4,
       GS_TOO_DEEP = -5, GS_EDGES_FULL = -6, GS_OVER_WORK = -7, GS_OVER_PROBES = -8, GS_CYCLE = -9 };
typedef struct GsStats {
    u32 m, sampled, hits, viol, edges, movable, probes, kept, moved, work;
    u32 cut;     /* triangles left out of the sampling: the hit table would not hold them */
    u32 skip;    /* samples whose edges, and probe edges, were left out: the edge table would not hold them */
    u32 scc;     /* triangles in strongly connected components of the kept edges (cycles) */
    u32 dropped; /* edges dropped to break the cycles */
    u32 order_bad; /* kept edges the new order does not satisfy (TA_SORT_CHECK builds count them; always 0) */
    int result;
} GsStats;
static GsStats g_gs; /* the last call's (tools/research/ta_sort_check.c) */

/* ceil(t) clamped to [lo, hi + 1], floor(t) clamped to [lo - 1, hi] (lo >= 0; NaN: lo, hi) */
static inline int gs_ceil(f32 t, int lo, int hi) {
    if (!(t > (f32)lo)) return lo;
    if (t > (f32)hi) return hi + 1;
    int i = (int)t;
    return i + ((f32)i < t);
}
static inline int gs_floor(f32 t, int lo, int hi) {
    if (!(t < (f32)hi)) return hi;
    if (t < (f32)lo) return lo - 1;
    return (int)t;
}
/* floor of the float with bits b, integer only: -1 for a negative value, -0
 * or a negative NaN; 2^23 from 2^23 up (+inf, NaN). */
static inline s32 gs_ifloor(u32 b) {
    if ((s32)b < 0) return -1;
    if (b < 0x3F800000u) return 0;
    if (b >= 0x4B000000u) return 1 << 23;
    return (s32)(((b & 0x7FFFFFu) | 0x800000u) >> (150u - (b >> 23)));
}
static inline s32 gs_min3(s32 a, s32 b, s32 c) { s32 m = a < b ? a : b; return m < c ? m : c; }
static inline s32 gs_max3(s32 a, s32 b, s32 c) { s32 m = a > b ? a : b; return m > c ? m : c; }

static inline u32 gs_slot(u32 key) { return (key * 2654435761u) >> (32u - GS_SLOT_BITS); }

/* Edge a -> b (a drawn before b) seen once more. 0: the table is full. */
static inline int gs_edge_add(GsArena *A, u32 *nedge, u32 a, u32 b) {
    const u32 key = a << 16 | b;
    for (u32 h = gs_slot(key);; h = (h + 1) & (GS_SLOTS - 1)) {
        const u32 k = A->e.e.key[h];
        if (k == key) {
            if (A->e.e.w[h] != 0xFFFFu) A->e.e.w[h]++;
            return 1;
        }
        if (k == 0xFFFFFFFFu) {
            if (*nedge >= GS_EDGES) return 0;
            A->e.e.key[h] = key;
            A->e.e.w[h] = 1;
            A->e.e.list[(*nedge)++] = (u16)h;
            return 1;
        }
    }
}

static inline u32 gs_edge_w(const GsArena *A, u32 a, u32 b) {
    const u32 key = a << 16 | b;
    for (u32 h = gs_slot(key);; h = (h + 1) & (GS_SLOTS - 1)) {
        const u32 k = A->e.e.key[h];
        if (k == key) return A->e.e.w[h];
        if (k == 0xFFFFFFFFu) return 0;
    }
}

/* The edges one sample gives, its k hits sorted by z in kz/kr: equal depths in capture order, and every hit of a depth
 * group to every hit of the next group (groups: z within eps of the group's first). mode 0: how many pairs that is;
 * 1: how many of them the edge table does not hold yet; 2: adds them (the caller has checked that they fit). */
static u32 gs_sample_edges(GsArena *A, u32 k, u32 *nedge, int mode) {
    u32 n = 0;
#define GS_PAIR(x_, y_)                                          \
    do {                                                         \
        const u32 ra_ = (x_), rb_ = (y_);                        \
        if (mode == 0) n++;                                      \
        else if (mode == 1) n += gs_edge_w(A, ra_, rb_) == 0;    \
        else (void)gs_edge_add(A, nedge, ra_, rb_);              \
    } while (0)
    for (u32 a = 0; a + 1 < k; a++) /* equal depths: the PVR draws them in capture order */
        if (A->kz[a] == A->kz[a + 1] && A->kr[a] != A->kr[a + 1]) GS_PAIR(A->kr[a], A->kr[a + 1]);
    u32 p0 = 0, p1 = 1; /* groups [p0, p1), [p1, p2) */
    while (p1 < k && !(A->kz[p1] > A->kz[p0] * (1.0f + GS_EPS))) p1++;
    while (p1 < k) {
        u32 p2 = p1 + 1;
        while (p2 < k && !(A->kz[p2] > A->kz[p1] * (1.0f + GS_EPS))) p2++;
        for (u32 a = p0; a < p1; a++)
            for (u32 b = p1; b < p2; b++)
                if (A->kr[a] != A->kr[b]) GS_PAIR(A->kr[a], A->kr[b]);
        p0 = p1;
        p1 = p2;
    }
#undef GS_PAIR
    return n;
}

/* The sample columns gx0..gx1 (within bx0..bx1) of grid row py that a triangle covers, given as the edges' x bounds
 * per row (inside: c - ea * px >= 0 for each edge, s * E(p) >= 0). 0 if there are none. */
static inline int gs_row(const f32 *ea, const f32 *edx, const f32 *eia, const f32 *xs, const f32 *ys, f32 py, int bx0,
                         int bx1, int *gx0, int *gx1) {
    f32 lo = -3.0e38f, hi = 3.0e38f;
    for (int k = 0; k < 3; k++) {
        const f32 c = edx[k] * (py - ys[k]) + ea[k] * xs[k];
        if (ea[k] > 0.0f) { const f32 bnd = c * eia[k]; if (bnd < hi) hi = bnd; }
        else if (ea[k] < 0.0f) { const f32 bnd = c * eia[k]; if (bnd > lo) lo = bnd; }
        else if (c < 0.0f) return 0;
    }
    if (lo > hi) return 0;
    *gx0 = gs_ceil((lo - GS_OFF) * (1.0f / 16.0f), bx0, bx1);
    *gx1 = gs_floor((hi - GS_OFF) * (1.0f / 16.0f), bx0, bx1);
    return *gx0 <= *gx1;
}

/* Strongly connected components of the kept edges (Tarjan, iterative, over the edges as they are stored: the
 * sources of each triangle's incoming edges; the components are the same in the reversed graph). Leaves each
 * triangle's component (the triangle Tarjan finished it at) in root[] and returns how many triangles lie in a
 * component of two or more, the ones a cycle runs through. */
static u32 gs_scc(GsArena *A, u32 m) {
    u16 *const idx = A->h.in.idx, *const low = A->h.in.low, *const root = A->h.in.root; /* root[] is the cursor
                                                                                           until a triangle is done */
    u16 *const stk = A->e.t.stk, *const cst = A->e.t.cst;
    memset(idx, 0, m * sizeof(u16));
    memset(A->flag, 0, m); /* GS_F_DONE: in a finished component */
    u32 counter = 0, sp = 0, nin = 0;
    for (u32 r0 = 0; r0 < m; r0++) {
        if (idx[r0]) continue;
        u32 cp = 0;
        idx[r0] = low[r0] = (u16)++counter;
        root[r0] = A->start[r0];
        stk[sp++] = (u16)r0;
        cst[cp++] = (u16)r0;
        while (cp) {
            const u32 v = cst[cp - 1], e = root[v];
            if (e < A->start[v + 1]) {
                root[v] = (u16)(e + 1);
                const u32 w = A->h.in.src[e];
                if (w == GS_END) continue; /* dropped */
                if (!idx[w]) {
                    idx[w] = low[w] = (u16)++counter;
                    root[w] = A->start[w];
                    stk[sp++] = (u16)w;
                    cst[cp++] = (u16)w;
                } else if (!(A->flag[w] & GS_F_DONE) && idx[w] < low[v]) {
                    low[v] = idx[w];
                }
            } else {
                cp--;
                if (cp && low[v] < low[cst[cp - 1]]) low[cst[cp - 1]] = low[v];
                if (low[v] == idx[v]) {
                    u32 w, n = 0;
                    do {
                        w = stk[--sp];
                        A->flag[w] |= GS_F_DONE;
                        root[w] = (u16)v;
                        n++;
                    } while (w != v);
                    if (n > 1) nin += n;
                }
            }
        }
    }
    return nin;
}

/* Drops the edges a -> b inside a component that go against the key order (a later than b) and weigh at most
 * maxw; the ones that agree with it cannot close a cycle. Returns how many. */
static u32 gs_drop(GsArena *A, u32 m, u32 maxw) {
    const u16 *const root = A->h.in.root;
    u32 n = 0;
    for (u32 b = 0; b < m; b++)
        for (u32 e = A->start[b], e1 = A->start[b + 1]; e < e1; e++) {
            const u32 a = A->h.in.src[e];
            if (a == GS_END || a < b || root[a] != root[b] || A->h.in.wt[e] > maxw) continue;
            A->h.in.src[e] = GS_END;
            n++;
        }
    return n;
}

/* ord[0..m): the translucent triangles in key order (m >= 2), reordered in
 * place; W x H the render area. Returns GsStats.result. */
static __attribute__((noinline)) int gs_refine_run(const PvrVert *verts, u32 *ord, u32 m, int W, int H) {
    GsStats *st = &g_gs;
    memset(st, 0, sizeof(*st));
    st->m = m;
    if (!g_sort_buf || g_cap_sort < GS_MIN_ITEMS) return GS_NO_MEMORY;
    if (m > GS_M) return GS_TOO_MANY;
    const int gw = (W + 15) >> GS_SHIFT, gh = (H + 15) >> GS_SHIFT;
    const u32 ns = (u32)(gw * gh);
    if (ns > GS_NS || gw <= 0 || gh <= 0) return GS_TOO_WIDE;
    GsArena *const A = (GsArena *)(void *)g_sort_buf;
    u32 work = m, nh = 0, viol = 0, limit = GS_WORK;
#define GS_SPEND(n)                                       \
    do {                                                  \
        work += (n);                                      \
        if (work > limit) { st->work = work; return GS_OVER_WORK; } \
    } while (0)
    for (u32 i = 0; i < ns; i++) {
        A->head[i] = GS_END;
        A->cnt[i] = 0;
        A->zmax[i] = -3.0e38f;
    }

    /* ---- samples ---- */
    const f32 fS = 16.0f, iS = 1.0f / 16.0f, off = GS_OFF;
    for (u32 r = 0; r < m; r++) {
        const PvrVert *v = &verts[ord[r] * 3];
        A->flag[r] = 0;
        /* integer reject: no sample row or column in the bounding box (most
         * triangles); conservative, the float bounds below decide the rest */
        const u32 xb0 = f2u(v[0].x), xb1 = f2u(v[1].x), xb2 = f2u(v[2].x);
        const u32 yb0 = f2u(v[0].y), yb1 = f2u(v[1].y), yb2 = f2u(v[2].y);
        s32 ra = (gs_ifloor((u32)gs_min3((s32)yb0, (s32)yb1, (s32)yb2)) + 7) >> GS_SHIFT;
        s32 rb = (gs_ifloor((u32)gs_max3((s32)yb0, (s32)yb1, (s32)yb2)) - 8) >> GS_SHIFT;
        if (rb >= gh) rb = gh - 1;
        if (ra > rb) continue;
        s32 ca = (gs_ifloor((u32)gs_min3((s32)xb0, (s32)xb1, (s32)xb2)) + 7) >> GS_SHIFT;
        s32 cb = (gs_ifloor((u32)gs_max3((s32)xb0, (s32)xb1, (s32)xb2)) - 8) >> GS_SHIFT;
        if (cb >= gw) cb = gw - 1;
        if (ca > cb) continue;
        const f32 x0 = v[0].x, y0 = v[0].y, x1 = v[1].x, y1 = v[1].y, x2 = v[2].x, y2 = v[2].y;
        const f32 miny = y0 < y1 ? (y0 < y2 ? y0 : y2) : (y1 < y2 ? y1 : y2);
        const f32 maxy = y0 > y1 ? (y0 > y2 ? y0 : y2) : (y1 > y2 ? y1 : y2);
        const f32 minx = x0 < x1 ? (x0 < x2 ? x0 : x2) : (x1 < x2 ? x1 : x2);
        const f32 maxx = x0 > x1 ? (x0 > x2 ? x0 : x2) : (x1 > x2 ? x1 : x2);
        const int gy0 = gs_ceil((miny - off) * iS, 0, gh - 1), gy1 = gs_floor((maxy - off) * iS, 0, gh - 1);
        if (gy0 > gy1) continue;
        const int bx0 = gs_ceil((minx - off) * iS, 0, gw - 1), bx1 = gs_floor((maxx - off) * iS, 0, gw - 1);
        if (bx0 > bx1) continue;
        /* edges as x bounds per row (s * E(p) >= 0 inside), z as a plane. A corner more than 4,096 pixels away (a
         * sheet the near plane clips reaches millions): the plane and the orientation in double. In float the
         * plane's z at the screen is the difference of terms thousands of times larger (a sheet 2.5 million pixels
         * wide, 2e-5 deep at the screen: 52% off, tools/research/ta_sort_check.c). The or of the bits is never below the
         * largest corner's, and over-takes a little at most. */
        const int wide = ((xb0 | xb1 | xb2 | yb0 | yb1 | yb2) & 0x7FFFFFFFu) > GS_WIDE_BITS;
        f32 s, dzx = 0.0f, dzy = 0.0f;
        double dzxd = 0.0, dzyd = 0.0;
        if (wide) {
            const double ad = ((double)x1 - x0) * ((double)y2 - y0) - ((double)x2 - x0) * ((double)y1 - y0);
            if (ad == 0.0 || !(ad - ad == 0.0)) { A->flag[r] = GS_F_SKIP; continue; }
            const double id = 1.0 / ad;
            s = ad > 0.0 ? 1.0f : -1.0f;
            dzxd = (((double)v[1].z - v[0].z) * ((double)y2 - y0) - ((double)v[2].z - v[0].z) * ((double)y1 - y0)) * id;
            dzyd = (((double)v[2].z - v[0].z) * ((double)x1 - x0) - ((double)v[1].z - v[0].z) * ((double)x2 - x0)) * id;
            if (!(dzxd - dzxd == 0.0 && dzyd - dzyd == 0.0 && v[0].z - v[0].z == 0.0f)) { A->flag[r] = GS_F_SKIP; continue; }
        } else {
            const f32 area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
            if (area == 0.0f || !(area - area == 0.0f)) { A->flag[r] = GS_F_SKIP; continue; }
            const f32 inv = 1.0f / area;
            s = area > 0.0f ? 1.0f : -1.0f;
            dzx = ((v[1].z - v[0].z) * (y2 - y0) - (v[2].z - v[0].z) * (y1 - y0)) * inv;
            dzy = ((v[2].z - v[0].z) * (x1 - x0) - (v[1].z - v[0].z) * (x2 - x0)) * inv;
            if (!(dzx - dzx == 0.0f && dzy - dzy == 0.0f && v[0].z - v[0].z == 0.0f)) { A->flag[r] = GS_F_SKIP; continue; }
        }
        const f32 xs[3] = {x0, x1, x2}, ys[3] = {y0, y1, y2};
        f32 ea[3], edx[3], eia[3];
        for (int k = 0; k < 3; k++) {
            const int k1 = k == 2 ? 0 : k + 1;
            ea[k] = s * (ys[k1] - ys[k]);
            edx[k] = s * (xs[k1] - xs[k]);
            eia[k] = ea[k] != 0.0f ? 1.0f / ea[k] : 0.0f;
        }
        GS_SPEND((u32)(gy1 - gy0 + 1));
        if (nh + (u32)(gy1 - gy0 + 1) * (u32)(bx1 - bx0 + 1) > GS_HITS) { /* the hit table may not hold it: count */
            u32 need = 0;
            for (int gy = gy0; gy <= gy1; gy++) {
                int gx0, gx1;
                if (gs_row(ea, edx, eia, xs, ys, (f32)gy * fS + off, bx0, bx1, &gx0, &gx1)) need += (u32)(gx1 - gx0 + 1);
            }
            if (nh + need > GS_HITS) { /* a triangle's samples all go in or none: this one and the rest are left out */
                for (u32 x = r; x < m; x++) A->flag[x] = GS_F_SKIP;
                st->cut = m - r;
                break;
            }
        }
        int any = 0;
        for (int gy = gy0; gy <= gy1; gy++) {
            const f32 py = (f32)gy * fS + off;
            int gx0, gx1;
            if (!gs_row(ea, edx, eia, xs, ys, py, bx0, bx1, &gx0, &gx1)) continue;
            const u32 n = (u32)(gx1 - gx0 + 1);
            if (nh + n > GS_HITS) { st->hits = nh; st->work = work; return GS_HITS_FULL; } /* (the count above ran these rows) */
            GS_SPEND(n);
            f32 z = 0.0f, dz = 0.0f;
            double zd = 0.0, dzd = 0.0;
            if (wide) {
                zd = (double)v[0].z + dzxd * ((double)gx0 * 16.0 + (double)off - (double)x0) + dzyd * ((double)py - (double)y0);
                dzd = dzxd * 16.0;
            } else {
                z = v[0].z + dzx * ((f32)gx0 * fS + off - x0) + dzy * (py - y0);
                dz = dzx * fS;
            }
            u32 si = (u32)(gy * gw + gx0);
            for (u32 q = 0; q < n; q++, si++) {
                const f32 zq = wide ? (f32)zd : z;
                GsHit *hp = &A->h.hit[nh];
                hp->z = zq;
                hp->r = (u16)r;
                hp->next = A->head[si];
                A->head[si] = (u16)nh++;
                A->cnt[si]++;
                if (zq < A->zmax[si] * (1.0f - GS_EPS)) viol++;
                if (zq > A->zmax[si]) A->zmax[si] = zq;
                if (wide) zd += dzd; else z += dz;
            }
            any = 1;
        }
        if (any) { A->flag[r] = GS_F_SAMPLED; st->sampled++; }
    }
    st->hits = nh;
    st->viol = viol;
    if (!viol) { st->work = work; return GS_KEPT; }

    /* ---- edges between consecutive depth groups at every sample ---- */
    for (u32 i = 0; i < GS_SLOTS; i++) A->e.e.key[i] = 0xFFFFFFFFu;
    u32 nedge = 0;
    for (u32 si = 0; si < ns; si++) {
        const u32 k = A->cnt[si];
        if (k < 2) continue;
        if (k > GS_K) { st->work = work; return GS_TOO_DEEP; }
        GS_SPEND(k);
        u32 j = k; /* the list runs from the last rank to the first: fill backwards */
        for (u32 h = A->head[si]; h != GS_END; h = A->h.hit[h].next) {
            j--;
            A->kz[j] = A->h.hit[h].z;
            A->kr[j] = A->h.hit[h].r;
        }
        for (u32 a = 1; a < k; a++) { /* stable insertion sort by z, ties in capture order (nearly sorted) */
            const f32 z = A->kz[a];
            const u16 rr = A->kr[a];
            u32 b = a;
            while (b > 0 && (A->kz[b - 1] > z || (A->kz[b - 1] == z && ord[A->kr[b - 1]] > ord[rr]))) {
                A->kz[b] = A->kz[b - 1];
                A->kr[b] = A->kr[b - 1];
                b--;
            }
            A->kz[b] = z;
            A->kr[b] = rr;
            GS_SPEND(a - b);
        }
        /* a sample's edges all go in or none: one that would overfill the table is left out, the next may still fit */
        const u32 pairs = gs_sample_edges(A, k, &nedge, 0);
        GS_SPEND(pairs);
        if (nedge + pairs > GS_EDGES && nedge + gs_sample_edges(A, k, &nedge, 1) > GS_EDGES) {
            st->skip++;
            continue;
        }
        gs_sample_edges(A, k, &nedge, 2);
    }

    /* ---- movable triangles: sources of net edges against the key order
     * (a -> b with a later than b), and the sources of net edges into them,
     * repeatedly (out[] holds the net edges) ---- */
    u32 nnet = 0;
    GS_SPEND(nedge);
    for (u32 q = 0; q < nedge; q++) {
        const u32 i = A->e.e.list[q], key = A->e.e.key[i], a = key >> 16, b = key & 0xFFFFu;
        if (A->e.e.w[i] <= gs_edge_w(A, b, a)) continue;
        A->out[nnet++] = key;
        if (a > b) A->flag[a] |= GS_F_MOVE;
    }
    for (int pass = 0, ch = 1; ch && pass < 32; pass++) {
        ch = 0;
        GS_SPEND(nnet);
        for (u32 q = 0; q < nnet; q++) {
            const u32 a = A->out[q] >> 16, b = A->out[q] & 0xFFFFu;
            if ((A->flag[b] & GS_F_MOVE) && !(A->flag[a] & GS_F_MOVE)) { A->flag[a] |= GS_F_MOVE; ch = 1; }
        }
    }
    GS_SPEND(ns + nh);
    u32 nmove = 0;
    for (u32 si = 0; si < ns; si++) { /* each sample's list keeps only its movable hits (in order) */
        u32 prev = GS_END, h = A->head[si];
        A->head[si] = GS_END;
        while (h != GS_END) {
            const u32 nx = A->h.hit[h].next;
            if (A->flag[A->h.hit[h].r] & GS_F_MOVE) {
                if (prev == GS_END) A->head[si] = (u16)h;
                else A->h.hit[prev].next = (u16)h;
                prev = h;
                nmove++;
            }
            h = nx;
        }
        if (prev != GS_END) A->h.hit[prev].next = GS_END;
    }
    st->movable = nmove;

    /* ---- probes: a triangle that covers no sample, against the movable
     * triangles at the sample nearest its centroid, by the depths there ---- */
    u32 probes = 0;
    if (nmove) {
        GS_SPEND(m);
        for (u32 r = 0; r < m; r++) {
            if (A->flag[r] & (GS_F_SAMPLED | GS_F_SKIP)) continue;
            const PvrVert *v = &verts[ord[r] * 3];
            const f32 px = (v[0].x + v[1].x + v[2].x) * (1.0f / 3.0f), py = (v[0].y + v[1].y + v[2].y) * (1.0f / 3.0f);
            if (!(px >= 0.0f && py >= 0.0f && px <= (f32)W && py <= (f32)H)) continue;
            int gx = gs_floor((px - off) * iS + 0.5f, 0, gw - 1), gy = gs_floor((py - off) * iS + 0.5f, 0, gh - 1);
            if (gx < 0) gx = 0;
            if (gy < 0) gy = 0;
            const u32 si = (u32)(gy * gw + gx);
            if (A->head[si] == GS_END) continue; /* no movable triangle there */
            const f32 zt = (v[0].z + v[1].z + v[2].z) * (1.0f / 3.0f);
            for (u32 h = A->head[si]; h != GS_END; h = A->h.hit[h].next) {
                const u32 rb = A->h.hit[h].r;
                if (!(A->flag[rb] & GS_F_MOVE)) continue;
                if (++probes > GS_PROBES) { st->probes = probes; st->work = work; return GS_OVER_PROBES; }
                const PvrVert *b = &verts[ord[rb] * 3];
                const f32 bx0 = b[0].x, by0 = b[0].y, bx1 = b[1].x, by1 = b[1].y, bx2 = b[2].x, by2 = b[2].y;
                const f32 ar = (bx1 - bx0) * (by2 - by0) - (bx2 - bx0) * (by1 - by0), ia = 1.0f / ar;
                const f32 w0 = ((bx1 - px) * (by2 - py) - (bx2 - px) * (by1 - py)) * ia;
                const f32 w1 = ((bx2 - px) * (by0 - py) - (bx0 - px) * (by2 - py)) * ia;
                const f32 w2 = 1.0f - w0 - w1;
                if (!(w0 >= 0.0f && w1 >= 0.0f && w2 >= 0.0f)) continue;
                const f32 zb = w0 * b[0].z + w1 * b[1].z + w2 * b[2].z;
                u32 ea = GS_END, eb = 0;
                if (zt < zb * (1.0f - GS_EPS) || (zt == zb && ord[r] < ord[rb])) { ea = r; eb = rb; }
                else if (zb < zt * (1.0f - GS_EPS) || (zt == zb && ord[rb] < ord[r])) { ea = rb; eb = r; }
                if (ea != GS_END && !gs_edge_add(A, &nedge, ea, eb)) st->skip++; /* (the table is full) */
            }
        }
        GS_SPEND(probes);
    }
    st->probes = probes;
    st->edges = nedge;

    limit = GS_WORK + GS_WORK_B; /* the order itself is built whatever the evidence cost */
    /* ---- kept edges (net weight > 0), by destination ---- */
    GS_SPEND(nedge + m);
    memset(A->start, 0, (m + 2) * sizeof(u16));
    memset(A->pend, 0, m * sizeof(u16));
    u32 kept = 0;
    for (u32 q = 0; q < nedge; q++) { /* out[] (the net edges) is free now: each kept edge's net weight, 0 for the rest */
        const u32 i = A->e.e.list[q], key = A->e.e.key[i], a = key >> 16, b = key & 0xFFFFu;
        const u32 w = A->e.e.w[i], wo = gs_edge_w(A, b, a);
        A->out[q] = w > wo ? w - wo : 0;
        if (!A->out[q]) continue;
        A->start[b + 2]++;
        A->pend[a]++;
        kept++;
    }
    st->kept = kept;
    if (!kept) { st->work = work; return GS_KEPT; }
    for (u32 i = 2; i <= m; i++) A->start[i] += A->start[i - 1]; /* start[b + 1]: fill position of b */
    for (u32 q = 0; q < nedge; q++) {
        if (!A->out[q]) continue;
        const u32 key = A->e.e.key[A->e.e.list[q]], a = key >> 16, b = key & 0xFFFFu;
        const u32 p = A->start[b + 1]++;
        A->h.in.src[p] = (u16)a;
        A->h.in.wt[p] = (u16)A->out[q];
    }
    /* now start[b] .. start[b + 1] are b's incoming edges (the hits and the
     * edge hash are dead from here: h.in and e.heap live there) */

    /* ---- the order from its end ---- */
    u16 *const heap = A->e.heap;
    u32 moved = 0;
    for (int again = 0;; again++) {
        for (u32 x = 0; x < m; x++) A->flag[x] = A->pend[x] ? GS_F_WAIT : 0;
        u32 hn = 0;
        int stuck = 0;
        moved = 0;
        s32 sp = (s32)m - 1; /* the latest triangle not yet placed that was free from the start */
        for (s32 pos = (s32)m - 1; pos >= 0; pos--) {
            while (sp >= 0 && (A->flag[sp] & (GS_F_WAIT | GS_F_DONE))) sp--;
            u32 x;
            if (hn && (sp < 0 || (s32)heap[0] > sp)) { /* the latest released one */
                x = heap[0];
                const u32 last = heap[--hn];
                u32 i = 0;
                for (;;) {
                    u32 l = 2 * i + 1, big = i, vb = last;
                    if (l < hn && heap[l] > vb) { big = l; vb = heap[l]; }
                    if (l + 1 < hn && heap[l + 1] > vb) big = l + 1;
                    if (big == i) break;
                    heap[i] = heap[big];
                    i = big;
                }
                if (hn) heap[i] = (u16)last;
            } else if (sp >= 0) {
                x = (u32)sp--;
            } else { /* only waiting triangles left: a cycle */
                stuck = 1;
                break;
            }
            A->flag[x] = GS_F_DONE;
#ifdef TA_SORT_CHECK
            A->h.in.idx[x] = (u16)pos; /* (Tarjan's numbers are dead) the position, for the check below */
#endif
            A->out[pos] = ord[x];
            moved += x != (u32)pos;
            const u32 e1 = A->start[x + 1];
            GS_SPEND(e1 - A->start[x] + 1);
            for (u32 e = A->start[x]; e < e1; e++) {
                const u32 y = A->h.in.src[e];
                if (y == GS_END) continue; /* dropped */
                if (--A->pend[y] == 0) { /* released: into the max-heap */
                    u32 i = hn++;
                    while (i && heap[(i - 1) / 2] < y) { heap[i] = heap[(i - 1) / 2]; i = (i - 1) / 2; }
                    heap[i] = (u16)y;
                }
            }
        }
#ifdef TA_SORT_CHECK
        if (!stuck) { /* every kept edge that was not dropped has its source placed before its destination */
            u32 bad = 0;
            for (u32 b = 0; b < m; b++)
                for (u32 e = A->start[b]; e < A->start[b + 1]; e++)
                    if (A->h.in.src[e] != GS_END && A->h.in.idx[A->h.in.src[e]] >= A->h.in.idx[b]) bad++;
            st->order_bad = bad;
        }
#endif
        if (!stuck) break;
        if (again) { st->moved = moved; st->work = work; return GS_CYCLE; } /* (cannot happen: the cycles are broken) */
        /* ---- cycles: triangles that cross each other, so that no order is right at every sample. Within each
         * strongly connected component the edges that go against the key order are dropped, the weakest first
         * (up to 4^k in round k, until the component falls apart; the last round takes all that are left), and the
         * order is built again: the rest of the repair stays. ---- */
        u32 dropped = 0;
        for (u32 round = 0; round < GS_ROUNDS; round++) {
            GS_SPEND(m + kept);
            const u32 nin = gs_scc(A, m);
            if (!round) st->scc = nin;
            if (!nin) break;
            const int last = round + 1 == GS_ROUNDS || work + 3 * (m + kept) > limit;
            dropped += gs_drop(A, m, last ? 0xFFFFu : 1u << (2 * round));
            if (last) break;
        }
        st->dropped = dropped;
        GS_SPEND(m + kept);
        memset(A->pend, 0, m * sizeof(u16)); /* the placement used the counts up: again, without the dropped edges */
        for (u32 e = 0, e1 = A->start[m]; e < e1; e++)
            if (A->h.in.src[e] != GS_END) A->pend[A->h.in.src[e]]++;
    }
#undef GS_SPEND
    st->moved = moved;
    st->work = work;
    if (!moved) return GS_KEPT;
    memcpy(ord, A->out, m * sizeof(u32));
    return GS_REFINED;
}

/* gs_refine_run between compiler barriers: its memory was the radix sort's
 * SortItems a moment ago and is again in the next frame. */
static int gs_refine(const PvrVert *verts, u32 *ord, u32 m, int W, int H) {
    __asm__ __volatile__("" ::: "memory");
    int r = gs_refine_run(verts, ord, m, W, H);
    g_gs.result = r;
    __asm__ __volatile__("" ::: "memory");
    return r;
}

/* ---- local pairs (modes 2 and 3) ----------------------------------------------------------
 *
 * Layers that lie within the refinement's eps of each other are put in order by their key and by nothing else: the
 * samples that decide need a triangle that covers one, and a repair needs a violation of eps. A mark in a recorded
 * session (field 12970, Chaos 0's end cutscene) is that: in every close-up of Sonic the iris and the pupil are
 * triangles 0.3% to 0.7% in front of the white of the eye, and the white's larger triangles, whose corner sum is
 * higher, were drawn after them and covered them (the same in every close-up).
 * The same holds for decals, shadows and other thin layers on a model.
 *
 * gs_local looks at each triangle and the up to GS_LW before it in the order (fewer in a big frame: GS_LBUD slots
 * in all, but at least GS_LWMIN). Where the two share pixels and the depth difference has one sign over all of
 * them, that is the PVR's order at every pixel they share (it sorts per pixel by depth): a triangle that lies behind
 * one drawn before it moves in front of it, but not past one it lies in front of. Where the sign changes inside the
 * shared part, the sign over most of it decides (the value at the centroid of the part: a crossing pair is the
 * worst case of a per-triangle order, and this is the better half of it). Pairs that share no pixel do not count,
 * and a sheet too wide for float (a corner more than 4,096 pixels away: the refinement's samples do those) is
 * never moved past. The triangles of a frame are looked at in order; GS_LWORK work units end the pass (the later,
 * nearer triangles keep their places; a pair that needs gs_pair_clip costs GS_LCLIP units on top of its 4). Config tlocal
 * (host SA_TLOCAL): 0 off, the default (on Azahar the pass costs 4.4% of the work time, 1.0 ms per rendered frame:
 * play3b gameplay 85.2 to 81.8 fps average, 1% low 41.8 to 40.1, full speed 97.1% to 94.5%); 1 on; 2 on while a story
 * event (a cutscene) plays and off in the levels.
 *
 * Against the per-pixel reference (tools/research/tsort_acc.c), pixels off by more than 16 levels: 222 frames of az-0001
 * (picked from the refinement's violations, cycles and give-ups) 221,744 without the pass to 167,816; 332 of play3b
 * 283,915 to 180,504; 137 of az-0001's seas, Windy Valley and every 150th violation 135,572 to 101,480; the 6 frames
 * around the mark (mode 0 and mode 2 alike: the refinement sees no violation there) 2,938 to 989, the render of field
 * 12970 486 to 157. Renderer input only,
 * like the rest of the order. */
#ifndef GS_LW
#define GS_LW 32u        /* triangles before a triangle that it is compared with, at most */
#endif
#ifndef GS_LWMIN
#define GS_LWMIN 8u      /* ... and at least, in a frame of any size */
#endif
#ifndef GS_LBUD
#define GS_LBUD 12000u   /* window slots in all (m * window), so a frame of 1,500 triangles looks 8 back */
#endif
#ifndef GS_LWORK
#define GS_LWORK 40000u  /* work units per frame: a window slot counts 1, a pair whose boxes meet 4 (and GS_LCLIP more when it needs gs_pair_clip), a triangle 1 */
#endif
#ifndef GS_LCLIP
#define GS_LCLIP 48u     /* the work a pair that goes through gs_pair_clip costs on top of its 4: it is 10 to 20 times a pair that the corner tests settle */
#endif
#ifndef GS_LMAJOR
#define GS_LMAJOR 1       /* a crossing pair: by the sign at the middle of the shared part when it is this many tolerances away from 0 */
#endif
#ifndef GS_LTOL
#define GS_LTOL 1.0e-4f  /* depth differences below this fraction of z count as equal */
#endif

typedef struct TA_MAY_ALIAS GsBox { s16 x0, y0, x1, y1; } GsBox; /* pixel box; one that meets nothing (x0 32767) for a triangle that draws nothing */
typedef struct TA_MAY_ALIAS GsPl { f32 dzx, dzy, area, zlo, zhi; } GsPl; /* z plane (dzx GS_WIDE: a sheet too wide for float), signed area, z range */
#define GS_WIDE 1.0e30f
typedef struct GsLocalStats { u32 tests, exact, moved, stopped, apart, mixed, front, behind, zfront; } GsLocalStats;
static GsLocalStats g_gl; /* the last call's (host tools; the 3DS does not count) */
#ifdef __3DS__
#define GL_STAT(x) ((void)0)
#else
#define GL_STAT(x) x
#endif

static inline f32 gs_fabs(f32 x) { return x < 0.0f ? -x : x; }

/* An edge of a (inside: sa * E >= 0) with the three corners of b all beyond it or on it. */
static inline int gs_edge_apart(const PvrVert *a, f32 sa, const PvrVert *b) {
    for (int e = 0; e < 3; e++) {
        const PvrVert *e0 = &a[e], *e1 = &a[e == 2 ? 0 : e + 1];
        const f32 ex = e1->x - e0->x, ey = e1->y - e0->y;
        if (sa * (ex * (b[0].y - e0->y) - ey * (b[0].x - e0->x)) <= 0.0f && sa * (ex * (b[1].y - e0->y) - ey * (b[1].x - e0->x)) <= 0.0f &&
            sa * (ex * (b[2].y - e0->y) - ey * (b[2].x - e0->x)) <= 0.0f)
            return 1;
    }
    return 0;
}

/* Triangles p and q share no pixel (their edges separate them; touching is not sharing). */
static inline int gs_apart(const PvrVert *p, const GsPl *lp, const PvrVert *q, const GsPl *lq) {
    return gs_edge_apart(p, lp->area > 0.0f ? 1.0f : -1.0f, q) || gs_edge_apart(q, lq->area > 0.0f ? 1.0f : -1.0f, p);
}

/* The sign over the part of p inside q and inside the render area, exactly (p cut by the four edges of the area and
 * q's three, Sutherland-Hodgman, the difference looked at at the corners of what is left): 1, -1, 2 (they cross
 * there or lie within the tolerance of each other) or 0 (the part is under half a pixel). */
static int gs_pair_clip(const PvrVert *p, const GsPl *lp, const PvrVert *q, const GsPl *lq, f32 W, f32 H) {
    f32 ax[16], ay[16], bx[16], by[16]; /* 7 cuts of a triangle leave at most 10 corners; rounding near an edge could add crossings */
    int n = 3;
    for (int k = 0; k < 3; k++) { ax[k] = p[k].x; ay[k] = p[k].y; }
    const f32 s = lq->area > 0.0f ? 1.0f : -1.0f;
    for (int e = 0; e < 7; e++) { /* inside: nx * x + ny * y + c >= 0 */
        f32 nx, ny, c;
        if (e < 4) {
            nx = e == 0 ? 1.0f : e == 1 ? -1.0f : 0.0f;
            ny = e == 2 ? 1.0f : e == 3 ? -1.0f : 0.0f;
            c = e == 1 ? W : e == 3 ? H : 0.0f;
        } else {
            const PvrVert *e0 = &q[e - 4], *e1 = &q[e == 6 ? 0 : e - 3];
            nx = -s * (e1->y - e0->y);
            ny = s * (e1->x - e0->x);
            c = -(nx * e0->x + ny * e0->y);
        }
        int m = 0;
        f32 fi = nx * ax[0] + ny * ay[0] + c;
        for (int i = 0; i < n; i++) {
            if (m > 14) return 2; /* a cut adds at most 2 corners: room for 16; no sign, the pair stays in key order */
            const int j = i + 1 == n ? 0 : i + 1;
            const f32 fj = nx * ax[j] + ny * ay[j] + c;
            if (fi >= 0.0f) { bx[m] = ax[i]; by[m] = ay[i]; m++; }
            if ((fi >= 0.0f) != (fj >= 0.0f)) {
                const f32 t = fi / (fi - fj);
                bx[m] = ax[i] + (ax[j] - ax[i]) * t;
                by[m] = ay[i] + (ay[j] - ay[i]) * t;
                m++;
            }
            fi = fj;
        }
        if (m < 3) return 0;
        n = m;
        for (int i = 0; i < n; i++) { ax[i] = bx[i]; ay[i] = by[i]; }
    }
    f32 area2 = 0.0f;
    for (int i = 0; i < n; i++) {
        const int j = i + 1 == n ? 0 : i + 1;
        area2 += ax[i] * ay[j] - ax[j] * ay[i];
    }
    if (!(area2 > 1.0f || area2 < -1.0f)) return 0;
    f32 dmin = 3.0e38f, dmax = -3.0e38f, zr = 0.0f;
    for (int i = 0; i < n; i++) {
        const f32 zp = p[0].z + lp->dzx * (ax[i] - p[0].x) + lp->dzy * (ay[i] - p[0].y);
        const f32 zq = q[0].z + lq->dzx * (ax[i] - q[0].x) + lq->dzy * (ay[i] - q[0].y);
        const f32 d = zp - zq;
        if (d < dmin) dmin = d;
        if (d > dmax) dmax = d;
        zr += zp + zq;
    }
    if (!(dmin - dmin == 0.0f && dmax - dmax == 0.0f)) return 0;
    const f32 tol = GS_LTOL * gs_fabs(zr / (f32)(2 * n));
    if (dmin >= -tol && dmax > tol) return 1;
    if (dmax <= tol && dmin < -tol) return -1;
#if GS_LMAJOR
    /* the sides meet inside the shared part: the sign over most of it. d is linear, so its mean over the part is its
     * value at the part's centroid. */
    f32 cx = 0.0f, cy = 0.0f;
    for (int i = 0; i < n; i++) {
        const int j = i + 1 == n ? 0 : i + 1;
        const f32 cr = ax[i] * ay[j] - ax[j] * ay[i];
        cx += (ax[i] + ax[j]) * cr;
        cy += (ay[i] + ay[j]) * cr;
    }
    cx /= 3.0f * area2;
    cy /= 3.0f * area2;
    const f32 dm = (p[0].z + lp->dzx * (cx - p[0].x) + lp->dzy * (cy - p[0].y)) - (q[0].z + lq->dzx * (cx - q[0].x) + lq->dzy * (cy - q[0].y));
    if (dm > GS_LMAJOR * tol) return 1;
    if (dm < -GS_LMAJOR * tol) return -1;
#endif
    return 2;
}

/* The sign of z(p) - z(q) (1/w: larger is nearer) over the pixels the two triangles share: 1 p is nearer at all of
 * them, -1 p is farther at all of them, 2 neither (they cross), 0 they share none. z is linear in x and y, so it is
 * enough to look at corners: if the difference has one sign at the three corners of p (against q's plane), or at
 * the three corners of q (against p's plane), it has it over that whole triangle and so over the shared part; if it
 * has not, the shared part itself is cut out and looked at (gs_pair_clip). */
static int gs_pair_sign(const PvrVert *p, const GsPl *lp, const PvrVert *q, const GsPl *lq, f32 W, f32 H, u32 *work) {
    if (gs_apart(p, lp, q, lq)) {
        GL_STAT(g_gl.apart++);
        return 0;
    }
    f32 lo = 3.0e38f, hi = -3.0e38f;
    const f32 tol = GS_LTOL * gs_fabs((p[0].z + q[0].z) * 0.5f);
    for (int k = 0; k < 3; k++) {
        const f32 d = p[k].z - (q[0].z + lq->dzx * (p[k].x - q[0].x) + lq->dzy * (p[k].y - q[0].y));
        if (d < lo) lo = d;
        if (d > hi) hi = d;
    }
    int sg = (lo >= -tol && hi > tol) ? 1 : (hi <= tol && lo < -tol) ? -1 : 0;
    if (!sg) {
        lo = 3.0e38f;
        hi = -3.0e38f;
        for (int k = 0; k < 3; k++) {
            const f32 d = (p[0].z + lp->dzx * (q[k].x - p[0].x) + lp->dzy * (q[k].y - p[0].y)) - q[k].z;
            if (d < lo) lo = d;
            if (d > hi) hi = d;
        }
        sg = (lo >= -tol && hi > tol) ? 1 : (hi <= tol && lo < -tol) ? -1 : 0;
    }
    if (!sg) { /* mixed at the corners of both: the line where they meet may still lie outside the shared part */
        GL_STAT(g_gl.mixed++);
        *work += GS_LCLIP; /* the work limit counts the cut (a pair is 4 units, a cut is ten times that and more) */
        sg = gs_pair_clip(p, lp, q, lq, W, H);
    }
    GL_STAT(if (sg == 1) g_gl.front++; else if (sg < 0) g_gl.behind++);
    return sg;
}

_Static_assert(GS_M * (sizeof(GsBox) + sizeof(GsPl)) <= GS_MIN_ITEMS * 2u * sizeof(SortItem), "gs_local's memory exceeds the sort buffer");

static void gs_local(const PvrVert *verts, u32 *ord, u32 m, int W, int H) {
    memset(&g_gl, 0, sizeof g_gl);
    if (m < 2 || m > GS_M || !g_sort_buf || g_cap_sort < GS_MIN_ITEMS) return;
    GsBox *const B = (GsBox *)(void *)g_sort_buf; /* 8 bytes each */
    GsPl *const P = (GsPl *)(void *)(B + m);      /* 20 bytes each: 224 KB for GS_M of both, of the 256 KB */
    for (u32 i = 0; i < m; i++) { /* the box and the z plane of each triangle */
        const PvrVert *v = &verts[ord[i] * 3];
        const f32 xs[3] = {v[0].x, v[1].x, v[2].x}, ys[3] = {v[0].y, v[1].y, v[2].y};
        f32 x0 = xs[0], x1 = xs[0], y0 = ys[0], y1 = ys[0];
        for (int k = 1; k < 3; k++) {
            if (xs[k] < x0) x0 = xs[k];
            if (xs[k] > x1) x1 = xs[k];
            if (ys[k] < y0) y0 = ys[k];
            if (ys[k] > y1) y1 = ys[k];
        }
        const f32 area = (xs[1] - xs[0]) * (ys[2] - ys[0]) - (xs[2] - xs[0]) * (ys[1] - ys[0]);
        GsBox *b = &B[i];
        GsPl *pl = &P[i];
        b->x0 = 32767; b->x1 = -32768; b->y0 = 32767; b->y1 = -32768; /* meets nothing */
        pl->dzx = pl->dzy = 0.0f;
        pl->area = area;
        pl->zlo = v[0].z < v[1].z ? (v[0].z < v[2].z ? v[0].z : v[2].z) : (v[1].z < v[2].z ? v[1].z : v[2].z);
        pl->zhi = v[0].z > v[1].z ? (v[0].z > v[2].z ? v[0].z : v[2].z) : (v[1].z > v[2].z ? v[1].z : v[2].z);
        if (!(x0 - x0 == 0.0f && x1 - x1 == 0.0f && y0 - y0 == 0.0f && y1 - y1 == 0.0f) || area == 0.0f || !(area - area == 0.0f)) continue; /* draws nothing */
        /* (a corner far off the screen takes the corner tests out of float's reach: the refinement's samples do that
         * triangle; here nothing may move in front of it, or it would cover what it did not) */
        if (!(x0 > -4096.0f && x1 < 4096.0f && y0 > -4096.0f && y1 < 4096.0f)) { /* meets everything, and blocks */
            b->x0 = 0; b->y0 = 0; b->x1 = (s16)W; b->y1 = (s16)H;
            pl->dzx = GS_WIDE;
            continue;
        }
        if (x1 < 0.0f || y1 < 0.0f || x0 > (f32)W || y0 > (f32)H) continue;
        const f32 inv = 1.0f / area;
        pl->dzx = ((v[1].z - v[0].z) * (ys[2] - ys[0]) - (v[2].z - v[0].z) * (ys[1] - ys[0])) * inv;
        pl->dzy = ((v[2].z - v[0].z) * (xs[1] - xs[0]) - (v[1].z - v[0].z) * (xs[2] - xs[0])) * inv;
        if (!(pl->dzx - pl->dzx == 0.0f && pl->dzy - pl->dzy == 0.0f && v[0].z - v[0].z == 0.0f)) continue;
        b->x0 = (s16)(x0 < 0.0f ? 0 : (int)x0);
        b->y0 = (s16)(y0 < 0.0f ? 0 : (int)y0);
        b->x1 = (s16)(x1 > (f32)W ? W : (int)x1);
        b->y1 = (s16)(y1 > (f32)H ? H : (int)y1);
    }
    u32 win = GS_LBUD / m; /* the window shrinks as the frame grows: about GS_LBUD slots in all */
    if (win > GS_LW) win = GS_LW;
    if (win < GS_LWMIN) win = GS_LWMIN;
    u32 work = m;
    for (u32 i = 1; i < m; i++) {
        const int px0 = B[i].x0, py0 = B[i].y0, px1 = B[i].x1, py1 = B[i].y1;
        if (px0 <= px1 && P[i].dzx != GS_WIDE) {
            const PvrVert *vp = &verts[ord[i] * 3];
            const u32 lo = i > win ? i - win : 0;
            u32 dest = i, j = i;
            while (j > lo) {
                j--;
                const int qx0 = B[j].x0, qy0 = B[j].y0, qx1 = B[j].x1, qy1 = B[j].y1;
                if ((qx0 > px1) | (px0 > qx1) | (qy0 > py1) | (py0 > qy1)) continue; /* one branch: the usual case */
                work += 4;
                GL_STAT(g_gl.exact++);
                int sg;
                const PvrVert *vq = &verts[ord[j] * 3];
                if (P[j].dzx == GS_WIDE) { /* a sheet too wide for float: p stays behind it */
                    sg = 2;
                } else if (P[i].zlo >= P[j].zhi) { /* p is in front of q wherever they share a pixel */
                    sg = gs_apart(vp, &P[i], vq, &P[j]) ? 0 : 1;
                    GL_STAT(g_gl.zfront++);
                } else {
                    sg = gs_pair_sign(vp, &P[i], vq, &P[j], (f32)W, (f32)H, &work);
                }
                if (sg > 0) break;    /* p lies in front of q, or they cross: q stays before it */
                if (sg < 0) dest = j; /* p lies behind q: it is drawn first */
            }
            work += i - j; /* the slots looked at (a slot is 1 unit) */
            GL_STAT(g_gl.tests += i - j);
            if (dest < i) {
                const u32 t = ord[i];
                const GsBox tb = B[i];
                const GsPl tp = P[i];
                for (u32 k = i; k > dest; k--) { ord[k] = ord[k - 1]; B[k] = B[k - 1]; P[k] = P[k - 1]; }
                ord[dest] = t;
                B[dest] = tb;
                P[dest] = tp;
                GL_STAT(g_gl.moved++);
            }
        }
        if (work > GS_LWORK) { /* the rest keep their places */
            GL_STAT(g_gl.stopped = m - i - 1);
            break;
        }
    }
}

/* The parameters of the frame about to be ordered, taken by sort_params on the emulation thread. */
static void sort_apply(const TaSortParams *p) {
    g_sort_mode = p->mode;
    g_sort_local = p->local;
    g_sort_sum_only = p->sum_only;
    g_sort_w = p->w;
    g_sort_h = p->h;
    g_cull = p->cull;
}

/* The draw order of a context into out (room for c->ntris): counts of the
 * opaque, punch-through and translucent parts; returns 1 if the radix path
 * (and so the refinement) ran. */
static int order_frame(const TaCtx *c, int sort, u32 *out, u32 counts[3]) {
    u32 need = c->ntris;
    if (SORT_REFINE(g_sort_mode) && sort && need < GS_MIN_ITEMS) need = GS_MIN_ITEMS; /* gs_refine's memory */
    if (!sort_buf_fit(need)) {
        order_qsort(c, sort, out, counts);
        return 0;
    }
    order_radix(c, sort, out, counts);
    if (SORT_REFINE(g_sort_mode) && sort && counts[2] > 1) {
        gs_refine(c->verts, out + counts[0] + counts[1], counts[2], (int)g_sort_w, (int)g_sort_h);
        if (g_sort_local) {
            __asm__ __volatile__("" ::: "memory");
            gs_local(c->verts, out + counts[0] + counts[1], counts[2], (int)g_sort_w, (int)g_sort_h);
            __asm__ __volatile__("" ::: "memory");
        }
    }
    return 1;
}

/* The job's entry (ta.h): the draw order of a frame into g_order, with the counts. Any thread. */
int ta_frame_order(const PvrFrame *fr) {
    TaSlot *const s = (TaSlot *)fr;
    TaSlot *none = NULL;
    /* the order buffer and the sort memory belong to one frame at a time: the hook joins a job before it posts the
     * next, so this holds; a violation is refused (the frame is not drawn) instead of corrupting both */
    if (!__atomic_compare_exchange_n(&g_order_owner, &none, s, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED) && none != s) {
        __atomic_fetch_add(&g_jst.clashes, 1u, __ATOMIC_RELAXED);
        return 0;
    }
    PvrFrame *const f = &s->f;
    if (SJ_PLANT(12) && s->ctx) __atomic_fetch_sub(&s->ctx->busy, 1, __ATOMIC_RELEASE);
    frame_complete(s); /* ta_defer, stripjob: the deferred vertices and the final z range, if not done yet */
    if (f->ntris > g_cap_order) {
        u32 *no = (u32 *)realloc(g_order, f->ntris * sizeof(u32));
        if (!no) { job_alloc_failed("draw order", f->ntris * 4u); return 0; }
        g_job_bytes += (f->ntris - g_cap_order) * 4u;
        g_order = no;
        g_cap_order = f->ntris;
    }
    TaCtx view; /* order_frame's view of the frame: the arrays it was captured into */
    memset(&view, 0, sizeof view);
    view.polys = (PvrPoly *)f->polys;
    view.verts = (PvrVert *)f->verts;
    view.tri_poly = (u32 *)f->tri_poly;
    view.ntris = f->ntris;
    sort_apply(&s->sp);
    u32 counts[3];
    order_frame(&view, s->sort, g_order, counts);
    f->n_opaque = counts[0];
    f->n_punch = counts[1];
    f->n_trans = counts[2];
    f->order = g_order;
    __atomic_fetch_add(&g_jst.ordered, 1u, __ATOMIC_RELAXED);
    return 1;
}

/* The triangles of record i: its vertices less two for each strip. Nothing lies between two records in the arena, so one
 * ends where the next begins. */
static inline u32 rec_tris(const TaCtx *c, u32 i) {
    const TaStripRec *const r = &c->sr[i];
    const int last = i + 1 == c->rn;
    return ((u32)((last ? c->svt : r[1].w) - r->w) >> 3) - 2u * (u32)((last ? c->slt : r[1].l) - r->l);
}

/* stripidx (ta.h): where a frame drawn by index has its strips, and which triangles are left that the emulation thread made
 * in verts itself (normally none: the slots between the records and the deferred chunks; both lists are in slot order). */
int ta_frame_strips(const PvrFrame *fr, TaFrameStrips *o) {
    const TaSlot *const s = (const TaSlot *)fr;
    const TaCtx *const c = s->ctx;
    if (!c || !s->byidx) return 0;
    o->v = c->sv;
    o->nv = (u32)(c->svt - c->sv) >> 3;
    o->r = c->sr;
    o->nr = c->rn;
    o->lend = c->slt;
    u32 at = 0, lo = 0, hi = 0, i = 0, k = 0;
    while (at < fr->ntris) {
        u32 a = fr->ntris, b = a;
        if (i < c->rn && (k >= c->dn || c->sr[i].tri0 <= c->dch[k].tri0)) { a = c->sr[i].tri0; b = a + rec_tris(c, i); i++; }
        else if (k < c->dn) { a = c->dch[k].tri0; b = a + c->dch[k].stored; k++; }
        if (a > at) {
            if (!hi) lo = at;
            hi = a;
        }
        if (b > at) at = b;
    }
    o->own0 = lo;
    o->nown = SJ_PLANT(19) ? 0 : hi - lo;
    return 1;
}

/* The end of a frame's hold (ta.h): its capture context and its slot are the TA's again, the order buffer is free
 * for the next frame. Any thread, once per frame. */
void ta_frame_release(const PvrFrame *fr) {
    TaSlot *const s = (TaSlot *)fr;
    if (!__atomic_load_n(&s->busy, __ATOMIC_ACQUIRE)) return; /* not held (released twice by mistake) */
    TaSlot *me = s;
    __atomic_compare_exchange_n(&g_order_owner, &me, NULL, 0, __ATOMIC_RELEASE, __ATOMIC_RELAXED);
    TaCtx *const c = s->ctx;
    s->ctx = NULL;
    if (c && !SJ_PLANT(12)) __atomic_fetch_sub(&c->busy, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&s->busy, 0, __ATOMIC_RELEASE); /* last: the emulation thread reuses the slot when it sees this */
}

/* ---- the JOB PART ends -------------------------------------------------------------------------------- */
#include "core/video/job_part.h"

#ifndef __3DS__
/* ---- the host check of ta_defer (SA_TA_DEFER=2; rjcheck reports it) ---------------------------------------------
 * The old parse runs for real, as ever. For each DMA chunk the walk also runs, on a shadow of the context (its own
 * polygon and triangle-index arrays, counts taken from the real context), and is compared with what the old parse
 * made: the parser state after the chunk, the polygon and triangle counts, the polygon records, the triangle ->
 * polygon index, the list-end interrupts (types and order), the statistics. When the frame is completed
 * (ta_frame_order, on whichever thread gets there first: rjcheck's SA_RJ_JFIRST makes it the worker) the DECODE
 * runs into a shadow vertex array and its vertices and z range are compared with the old parse's. A run with
 * 0 differences over a replay means the deferred frame equals the inline one, byte for byte, for every chunk. */
static TaDeferCheck g_dck;
static PvrPoly *g_sh_polys;
static u32 *g_sh_tri;

void ta_defer_check_stats(TaDeferCheck *s) { *s = g_dck; }

static int sh_init(void) {
    if (!g_sh_polys) g_sh_polys = (PvrPoly *)calloc(TA_MAX_POLYS, sizeof(PvrPoly));
    if (!g_sh_tri) g_sh_tri = (u32 *)calloc(TA_MAX_TRIS, sizeof(u32));
    if (!g_sh_verts) g_sh_verts = (PvrVert *)calloc((size_t)TA_MAX_TRIS * 3, sizeof(PvrVert));
    return g_sh_polys && g_sh_tri && g_sh_verts;
}

static void chk_report(const char *what, u32 a, u32 b) {
    static int n;
    if (n++ < 12) printf("ta_defer check: %s differs (%u / %u)\n", what, a, b);
}

/* The DMA chunk through the old parse and the walk, compared. Returns 1 when the chunk was parsed (by the old parse,
 * which this ran), 0 when the walk does not take it (nothing was done; the caller runs the old parse). */
static int defer_check_chunk(const u8 *data, u32 len) {
    if (!defer_ok(data, len) || !sh_init()) { g_dck.skipped++; return 0; }
    TaCtx *const real = g_cur;
    const u32 n = len >> 5;
    TaCtx sh;
    memset(&sh, 0, sizeof sh);
    sh.polys = g_sh_polys; sh.cap_polys = TA_MAX_POLYS; sh.npolys = real->npolys;
    sh.tri_poly = g_sh_tri; sh.cap_tris = TA_MAX_TRIS; sh.ntris = real->ntris;
    TaRun R;
    R.c = &sh;
    R.dst = real->dbuf + 8 * real->dunits;
    R.hv = real->hv + real->hv_n;
    R.hvn = 0;
    R.stored = 0;
    R.full = 0;
    R.nirq = R.lists = 0;
    ps_load(&R.s);
    TaChunk ch;
    memset(&ch, 0, sizeof ch);
    ch.off = real->dunits;
    ch.units = n;
    ch.tri0 = real->ntris;
    ch.hv0 = real->hv_n;
    ch.init = R.s;
    if (!ta_walk_scan(&R, (const u32 *)data, n)) { g_dck.skipped++; return 0; }
    ch.stored = R.stored;

    /* the old parse, for real; the chunk's z range apart */
    const u32 np0 = real->npolys, nt0 = real->ntris, zlo0 = real->zlo, zhi0 = real->zhi, lists0 = g_frame_lists;
    real->zlo = 0xFFFFFFFFu;
    real->zhi = 0;
    g_chk_nirq = 0;
    g_chk_on = 1;
    ta_fifo_write(0x10000000u, data, len);
    g_chk_on = 0;
    ch.chk_zlo = real->zlo;
    ch.chk_zhi = real->zhi;
    real->zlo = ch.chk_zlo < zlo0 ? ch.chk_zlo : zlo0;
    real->zhi = ch.chk_zhi > zhi0 ? ch.chk_zhi : zhi0;

    g_dck.chunks++;
    TaParse after;
    ps_load(&after);
    if (memcmp(&after, &R.s, sizeof after) || g_pbuf_words) { g_dck.bad_state++; chk_report("parser state", (u32)after.poly_idx, (u32)R.s.poly_idx); }
    if (real->npolys != sh.npolys || real->ntris != sh.ntris || real->ntris - nt0 != R.stored ||
        g_frame_lists - lists0 != R.lists) {
        g_dck.bad_counts++;
        chk_report("counts (polygons, triangles)", real->npolys - np0, sh.npolys - np0);
        chk_report("counts (triangles, stored)", real->ntris - nt0, R.stored);
    } else {
        for (u32 i = np0; i < real->npolys; i++) {
            const PvrPoly *a = &real->polys[i], *b = &sh.polys[i];
            if (a->pcw != b->pcw || a->isp != b->isp || a->tsp != b->tsp || a->tcw != b->tcw || a->list != b->list ||
                a->user_clip != b->user_clip || memcmp(a->clip, b->clip, sizeof a->clip)) {
                g_dck.bad_polys++;
                chk_report("polygon record", i, i);
                break;
            }
        }
        if (real->ntris > nt0 && memcmp(real->tri_poly + nt0, sh.tri_poly + nt0, (size_t)(real->ntris - nt0) * 4u)) {
            g_dck.bad_tri_poly++;
            chk_report("triangle -> polygon index", nt0, real->ntris);
        }
    }
    if (g_chk_nirq != R.nirq || memcmp(g_chk_irq, R.irq, R.nirq)) { g_dck.bad_irq++; chk_report("list-end interrupts", g_chk_nirq, R.nirq); }

    real->dch[real->dn++] = ch;
    real->dunits += n;
    real->hv_n += R.hvn;
    return 1;
}

/* After a chunk's DECODE into the shadow array: its vertices and z range against what the old parse made. */
static void defer_check_decoded(const TaCtx *c, const TaChunk *ch, const TaRun *R) {
    if (g_ta_defer != 2) return;
    g_dck.frames_checked++;
    if (ch->stored && memcmp(c->verts + (size_t)ch->tri0 * 3, g_sh_verts + (size_t)ch->tri0 * 3,
                             (size_t)ch->stored * 3 * sizeof(PvrVert))) {
        g_dck.bad_verts++;
        const PvrVert *a = c->verts + (size_t)ch->tri0 * 3, *b = g_sh_verts + (size_t)ch->tri0 * 3;
        u32 at = 0;
        while (!memcmp(&a[at], &b[at], sizeof(PvrVert))) at++;
        chk_report("vertices (first differing vertex of the chunk)", at, ch->stored * 3);
    }
    if (R->zlo != ch->chk_zlo || R->zhi != ch->chk_zhi) {
        g_dck.bad_z++;
        chk_report("z range", R->zlo, ch->chk_zlo);
    }
    if (R->k != ch->stored && R->k < ch->stored) g_dck.bad_other++;
}

/* ---- the host check of stripjob (SA_STRIPJOB=2) -------------------------------------------------------------------
 * ta_strips makes the triangles as ever and keeps the strips as well. When the frame is completed the records are made
 * into the shadow array and compared, record by record: the vertices, the z range of the record's strips, and each
 * triangle's polygon index against the polygon its strip came with. */
static void strips_check_inline(TaCtx *cx, const u32 (*w)[8], const u32 *len, u32 k) {
    TaStripRec *const r = &cx->sr[cx->rn - 1];
    u32 zlo = 0xFFFFFFFFu, zhi = 0;
    strips_make((TaVertWords *)&cx->verts[cx->ntris * 3], w[0] + 1, len, k, &zlo, &zhi);
    if (zlo < cx->zlo) cx->zlo = zlo;
    if (zhi > cx->zhi) cx->zhi = zhi;
    if (zlo < r->chk_zlo) r->chk_zlo = zlo;
    if (zhi > r->chk_zhi) r->chk_zhi = zhi;
    u32 *const sp = strip_poly_of(cx->slt - k);
    for (u32 j = 0; j < k; j++) sp[j] = (u32)g_poly_idx;
}

static void chk_strips(const char *what, u32 a, u32 b) {
    static int n;
    if (n++ < 12) printf("stripjob check: %s differs (%u / %u)\n", what, a, b);
}

/* stripidx: one triangle that went into the arena by itself, or as the next of the strip in progress, made in verts too */
static void loose_check(TaCtx *cx, const PvrVert *o) {
    TaStripRec *const r = &cx->sr[cx->rn - 1];
    memmove(&cx->verts[cx->ntris * 3], o, 3 * sizeof *o);
    for (int k = 0; k < 3; k++) {
        const u32 b = f2u(o[k].z);
        if (b - 0x00800000u > 0x7149F2CAu - 0x00800000u) continue;
        if (b < r->chk_zlo) r->chk_zlo = b;
        if (b > r->chk_zhi) r->chk_zhi = b;
    }
    *strip_poly_of(cx->slt - 1) = (u32)g_poly_idx;
}

static void strips_check_made(const TaCtx *c, const TaStripRec *r, const u32 *end, u32 nt, u32 zlo, u32 zhi) {
    g_sck.records++;
    if (nt && memcmp(c->verts + (size_t)r->tri0 * 3, g_sh_verts + (size_t)r->tri0 * 3, (size_t)nt * 3 * sizeof(PvrVert))) {
        const PvrVert *const a = c->verts + (size_t)r->tri0 * 3, *const b = g_sh_verts + (size_t)r->tri0 * 3;
        u32 at = 0;
        while (!memcmp(&a[at], &b[at], sizeof(PvrVert))) at++;
        g_sck.bad_verts++;
        chk_strips("vertices (the first that differs, of)", at, nt * 3);
    }
    u32 t = r->tri0, bad = 0;
    const u32 *sp = strip_poly_of(r->l);
    for (const u32 *l = r->l; l < end; l++, sp++)
        for (u32 m = 2; m < *l; m++, t++) bad += t >= c->ntris || c->tri_poly[t] != *sp;
    if (bad || t != r->tri0 + nt) { g_sck.bad_poly++; chk_strips("polygon index or slots (triangles)", bad, nt); }
    if (zlo != r->chk_zlo || zhi != r->chk_zhi) { g_sck.bad_z++; chk_strips("z range", zlo, r->chk_zlo); }
}

/* at exit of a host run with stripjob or stripidx */
static void ta_strips_report(void) {
    const TaStripCheck *const k = &g_sck;
    if (g_ta_stripidx) {
        printf("stripidx: mode %d: %u captures into the arena, %u frames drawn by index; %u calls (%u strips, %u vertices, %u triangles), "
               "kept %u (%u, %u, %u), %u triangles more that came by themselves; %u records of %u pictures; no room %u, no spare arena %u, "
               "declined %u; the largest picture %u of %u vertices, %u records\n", g_ta_stripidx, g_jst.idx_captures, g_jst.idx_frames,
               k->calls, k->strips, k->verts, k->tris, k->kept_calls, k->kept_strips, k->kept_verts, k->kept_tris, g_jst.idx_loose,
               g_jst.strip_recs, g_jst.strip_frames, g_jst.strip_inline[TA_SI_FULL], g_jst.idx_nospare, k->declined, g_jst.strip_vmax,
               TA_STRIP_WORDS / 8u, g_jst.strip_rmax);
        if (g_ta_stripidx == 2)
            printf("stripidx check: %u records compared: differences: vertices %u, polygon index %u, z range %u\n", k->records,
                   k->bad_verts, k->bad_poly, k->bad_z);
        if (!g_ta_stripjob) return;
    }
    printf("stripjob: mode %d: %u calls (%u strips, %u vertices, %u triangles), kept for the job %u (%u, %u, %u) in %u records of %u "
           "pictures; the old way: drawn %u, YUV picture %u, arena full %u, no memory %u; declined: %u; the largest picture %u "
           "vertices, %u records\n", g_ta_stripjob, k->calls, k->strips, k->verts, k->tris, k->kept_calls, k->kept_strips,
           k->kept_verts, k->kept_tris, g_jst.strip_recs, g_jst.strip_frames, g_jst.strip_inline[TA_SI_DRAWN], g_jst.strip_inline[TA_SI_YUV],
           g_jst.strip_inline[TA_SI_FULL], g_jst.strip_inline[TA_SI_NOMEM], k->declined, g_jst.strip_vmax, g_jst.strip_rmax);
    if (g_ta_stripjob == 2)
        printf("stripjob check: %u records compared: differences: vertices %u, polygon index %u, z range %u\n", k->records,
               k->bad_verts, k->bad_poly, k->bad_z);
}
/* host runner: SA_STRIPJOB=0|1|2 and SA_STRIPIDX=0|1|2 (ta.h), read at the first TA_LIST_INIT */
static void ta_strips_env(void) {
    const char *const v = getenv("SA_STRIPJOB"), *const x = getenv("SA_STRIPIDX");
    g_sj_env_done = 1;
    if (v) g_ta_stripjob = atoi(v);
    if (x) g_ta_stripidx = atoi(x);
    if (g_ta_stripjob || g_ta_stripidx) atexit(ta_strips_report);
}
#endif /* !__3DS__ */

/* ---- the emulation thread's part of STARTRENDER ---------------------------------------------------------- */

#ifdef TA_SORT_CHECK
/* tools/research/ta_sort_check.c (host): compares order_radix with order_qsort and
 * checks the refinement. */
static void ta_sort_check(const TaCtx *c, int sort, const u32 *order, const u32 counts[3]);
#endif

static void read_background(PvrFrame *f) {
    u32 tag = PVR_REG(f, 0x005F808Cu);         /* ISP_BACKGND_T */
    u32 base = PVR_REG(f, 0x005F8020u) & 0x00F00000u; /* PARAM_BASE */
    u32 addr = base + ((tag >> 3) & 0x1FFFFFu) * 4u;
    u32 skip = (tag >> 24) & 7;
    /* 3 header words + 3 vertices of up to 3 + 7 words: every word a vertex
     * can read below is filled (27 words used to leave the last vertex's
     * colour words uninitialised for skip >= 6). */
    u32 w[3 + 3 * (3 + 7)];
    for (u32 i = 0; i < sizeof(w) / 4; i++) {
        u32 o = vram_map32((addr + i * 4) & 0x7FFFFFu) & (VRAM_SIZE - 1);
        memcpy(&w[i], g_vram + o, 4);
    }
    PvrPoly *pp = &f->bg_poly;
    memset(pp, 0, sizeof(*pp));
    pp->isp = w[0]; pp->tsp = w[1]; pp->tcw = w[2];
    pp->pcw = ((w[0] >> 22) & 0xF);
    pp->list = PVR_LIST_OPAQUE;
    int tex = (w[0] >> 25) & 1, uv16b = (w[0] >> 22) & 1, ofs = (w[0] >> 24) & 1;
    for (int k = 0; k < 3; k++) {
        const u32 *v = &w[3 + k * (3 + skip)];
        PvrVert *o = &f->bg[k];
        o->x = u2f(v[0]); o->y = u2f(v[1]); o->z = u2f(v[2]);
        o->u = o->v = 0.0f;
        int c = 3;
        if (tex) {
            if (uv16b) { o->u = uv16(v[3]); o->v = uv16lo(v[3]); c = 4; }
            else { o->u = u2f(v[3]); o->v = u2f(v[4]); c = 5; }
        }
        o->col = v[c];
        o->ofs = (tex && ofs) ? v[c + 1] : 0;
    }
    f->has_bg = 1;
}

/* The local-pair pass runs for this render: g_ta_tlocal 1 always, 2 while a story event (cutscene: the iris and pupil
 * close-ups) plays and not in the levels, where it costs the frame rate and nobody sees an eye. */
static inline int local_wanted(void) {
    return g_ta_tlocal == 1 || (g_ta_tlocal == 2 && (s32)sa_rd32(SA_V_EVENT) != -1);
}


/* The frame's ordering parameters (mode, render area, cull rectangle, the local-pair verdict) from its registers
 * and the settings read at STARTRENDER. The emulation thread: g_ta_tsort, g_ta_tlocal and the game's event
 * variable (local_wanted) are read here and nowhere in the job part. */
static void sort_params(const u32 *regs, TaSortParams *p) {
    const u32 tc = regs[(0x005F813Cu - 0x005F8000u) >> 2]; /* GLOB_TILE_CLIP: the render area */
    p->mode = g_ta_tsort < 0 ? 0 : g_ta_tsort > 3 ? 3 : g_ta_tsort;
    p->local = local_wanted();
    p->w = (f32)(((tc & 0x3Fu) + 1u) * 32u);
    p->h = (f32)((((tc >> 16) & 0xFu) + 1u) * 32u);
    /* the sides' margin of a frame that will be drawn as a 3D pair (ta.h g_ta_cull_xpad; NULL or 0: none) */
    p->cull = ta_cull_make(p->w, p->h, g_ta_cull_xpad ? g_ta_cull_xpad(p->w) : 0.0f);
    p->sum_only = 0;
#ifndef __3DS__
    static int once, sum_only;
    if (!once) { /* on unless unset or "0" (host_env.h's rule) */
        const char *v = getenv("SA_PVR_SORT_SUM");
        once = 1;
        sum_only = v && strcmp(v, "0");
    }
    p->sum_only = sum_only;
#endif
}

#ifndef __3DS__
/* sort_params and sort_apply at once: the host tools' ta_order_frame. */
static void sort_setup(const u32 *regs) {
    TaSortParams p;
    sort_params(regs, &p);
    sort_apply(&p);
}
#endif

static void __attribute__((noinline)) start_render(void);

/* STARTRENDER is a guest register write, so this runs inside sh4_run: the
 * sort and the platform renderer (and citro3d) get round-to-nearest, not the
 * guest's FPSCR.RM. */
void ta_start_render(void) {
    int fpu = sh4_fpu_host_begin();
    u32 w = emu_where_set(EW_RENDER); /* the platform hook sets its own steps inside */
    start_render();
    g_emu_where = w;
    sh4_fpu_host_end(fpu);
}

/* STARTRENDER's frame: a slot filled from the context c with everything that has to be seen as the guest has
 * it at this instant (the registers, the background in VRAM, the ordering parameters), and held (slot and context
 * busy) until ta_frame_release. The order is not made here: ta_frame_order, in the job. */
#ifndef __3DS__
/* host runner only (platform/host/rjcheck.c): a clock for the time of slot_begin, the emulation thread's share of STARTRENDER */
u64 (*g_ta_clock)(void);
u64 g_ta_prep_ticks, g_ta_prep_n;
#endif
static TaSlot *slot_begin(TaCtx *c) {
#ifndef __3DS__
    const u64 clock0 = g_ta_clock ? g_ta_clock() : 0;
#endif
    const int k = g_slot_cur ^ 1;
    TaSlot *const s = &g_slot[k];
    if (__atomic_load_n(&s->busy, __ATOMIC_ACQUIRE)) { /* the frame two renders ago is still held: normally joined by now */
        ta_wait_jobs();
        if (__atomic_load_n(&s->busy, __ATOMIC_ACQUIRE)) { /* nothing will release it: a hook that did not */
            g_jst.forced++;
            ta_frame_release(&s->f);
        }
    }
    const char *failed = __atomic_load_n(&g_job_fail_log.what, __ATOMIC_ACQUIRE); /* a job ran out of memory: its log line */
    if (failed) {
        __atomic_store_n(&g_job_fail_log.what, NULL, __ATOMIC_RELAXED);
        if (g_job_fails <= 8)
            dc_log("ta: out of memory growing %s to %u bytes (capture %u bytes)\n", failed, g_job_fail_log.bytes,
                   g_ta_bytes + g_job_bytes);
    }
    g_slot_cur = k;
    g_jst.frames++;
    __atomic_store_n(&s->busy, 1, __ATOMIC_RELAXED); /* published to a worker by the hook's post */
    s->ctx = c;
    s->byidx = 0;
    __atomic_fetch_add(&c->busy, 1, __ATOMIC_ACQ_REL);
    if (c->rn && !c->rendered) { /* stripjob, stripidx: what this capture kept */
        const u32 n = (TA_STRIP_WORDS - c->swl) >> 3;
        g_jst.strip_frames++;
        g_jst.strip_recs += c->rn;
        g_jst.strip_verts += n;
        if (n > g_jst.strip_vmax) g_jst.strip_vmax = n;
        if (c->rn > g_jst.strip_rmax) g_jst.strip_rmax = c->rn;
    }
    c->rendered = 1;
    c->tris_at_render = c->ntris;
    if (g_ix && c == g_cur) loose_end(1); /* stripidx: what this capture holds is settled */

    PvrFrame *const f = &s->f;
    memcpy(f->regs, holly_reg_ptr(0x005F8000u), sizeof(f->regs));
    f->polys = c->polys;
    f->verts = c->verts;
    f->tri_poly = c->tri_poly;
    f->ntris = c->ntris;
    f->dfr_first = f->dfr_count = 0;
    s->zpend = 0;
#ifdef PVR_RJ_VERIFY
    s->vd_set = 0;
#endif
    if (__atomic_load_n(&c->ddone, __ATOMIC_ACQUIRE) != c->dn ||
        (__atomic_load_n(&c->rdone, __ATOMIC_ACQUIRE) != c->rn && !SJ_PLANT(11))) {
        /* chunks not decoded or strips not made triangles: ta_frame_order sets the range */
        f->vert_zmin = 1.0f;
        f->vert_zmax = 0.0f;
        s->zpend = 1;
    } else if (c->zlo <= c->zhi) { f->vert_zmin = u2f(c->zlo); f->vert_zmax = u2f(c->zhi); }
    else { f->vert_zmin = 1.0f; f->vert_zmax = 0.0f; } /* no vertex counted */
    f->frame_id = ++g_frame_id;
    f->order = NULL; /* ta_frame_order's */
    f->n_opaque = f->n_punch = f->n_trans = 0;
    /* Auto-sort mode: ISP_FEED_CFG bit 0 clear. */
    s->sort = !(PVR_REG(f, 0x005F8098u) & 1);
    sort_params(f->regs, &s->sp);
    g_ta_640_other += g_ta_640 && !clip_640(PVR_REG(f, 0x005F813Cu));
    read_background(f);
    if (g_ta_job_deferred && c == g_cur) {
        /* the TA goes on with this context until its next TA_LIST_INIT only if the game sends parameters with none
         * (new_poly drops polygons then): end the polygon and strip in progress so no vertex goes on into it */
        g_poly_idx = -1;
        g_strip_n = 0;
        vfast_update();
    }
#ifndef __3DS__
    if (g_ta_clock) { g_ta_prep_ticks += g_ta_clock() - clock0; g_ta_prep_n++; }
#endif
    return s;
}

/* ta.h. A chunk's slots are the ones it stored. */
int ta_tri_waits(const PvrFrame *fr, u32 t) {
    const TaSlot *const s = (const TaSlot *)fr;
    const TaCtx *const c = s->ctx;
    if (!s->zpend || !c) return 0; /* the capture was complete when the frame was taken */
    for (u32 i = __atomic_load_n(&c->ddone, __ATOMIC_ACQUIRE); i < c->dn; i++)
        if (t - c->dch[i].tri0 < c->dch[i].stored) return 1;
    for (u32 i = __atomic_load_n(&c->rdone, __ATOMIC_ACQUIRE); i < c->rn; i++)
        if (t - c->sr[i].tri0 < rec_tris(c, i)) return 1;
    return 0;
}

/* stripidx (ta.h). A capture of stripjob is never drawn so: its records can be of any list, and their z range waits. */
const void *ta_frame_by_index(const PvrFrame *fr) {
    TaSlot *const s = (TaSlot *)fr;
    const TaCtx *const c = s->ctx;
    if (!c || !c->ix || __atomic_load_n(&c->rdone, __ATOMIC_ACQUIRE) == c->rn) return NULL;
    s->byidx = 1;
    g_jst.idx_frames++;
    return c->sv;
}

static void start_render(void) {
    g_stat_lists = g_frame_lists;
    g_stat_bytes = g_frame_bytes;
    g_frame_lists = 0;
    g_frame_bytes = 0;

    u32 key = *holly_reg_ptr(0x005F8020u) & 0x00F00000u; /* PARAM_BASE */
    TaCtx *c = ctx_for_key(key, 0);
    if (!c) c = g_cur;
    if (!c) return;

    TaSlot *const s = slot_begin(c);
    PvrFrame *const f = &s->f;
    if (!g_ta_job_deferred) {
        /* the whole of STARTRENDER on this thread, as before the render job: order, then the hook, then the frame is
         * the TA's again (the hook never held it past its return) */
        if (!ta_frame_order(f)) { ta_frame_release(f); return; } /* out of memory: not drawn */
#ifdef TA_SORT_CHECK
        {
            u32 counts[3] = {f->n_opaque, f->n_punch, f->n_trans};
            ta_sort_check(c, s->sort, g_order, counts);
        }
#endif
        if (g_pvr_render_hook) g_pvr_render_hook(f);
        ta_frame_release(f);
        return;
    }
    /* deferred: the hook owns the frame and its job (ta.h) */
    if (g_pvr_render_hook) g_pvr_render_hook(f);
    else ta_frame_release(f);
}

#ifndef __3DS__
/* Host tools (tools/research/tsort_acc.c): the order of a captured frame again, with
 * the current g_ta_tsort (frame dumps rendered offline). out: room for
 * f->ntris. Returns the refinement's result (GsStats.result: 1 refined, 0 key
 * order kept, negative: given up), or 100 if it did not run. */
int ta_order_frame(const PvrFrame *f, u32 *out, u32 counts[3]) {
    TaCtx c;
    memset(&c, 0, sizeof c);
    c.polys = (PvrPoly *)f->polys;
    c.verts = (PvrVert *)f->verts;
    c.tri_poly = (u32 *)f->tri_poly;
    c.ntris = f->ntris;
    sort_setup(f->regs);
    g_gs.result = 100;
    memset(&g_gl, 0, sizeof g_gl);
    order_frame(&c, !(PVR_REG(f, 0x005F8098u) & 1), out, counts);
    return g_gs.result;
}

/* The last ta_order_frame's local-pair pass: window slots tried, pairs whose boxes met, triangles moved, triangles it
 * did not reach (work limit). */
void ta_order_local_stats(u32 s[4]) {
    s[0] = g_gl.tests;
    s[1] = g_gl.exact;
    s[2] = g_gl.moved;
    s[3] = g_gl.stopped;
}

/* ... and how the pairs ended: sharing no pixel, crossing, p in front, p behind, in front by the z ranges alone. */
void ta_order_local_detail(u32 s[5]) {
    s[0] = g_gl.apart;
    s[1] = g_gl.mixed;
    s[2] = g_gl.front;
    s[3] = g_gl.behind;
    s[4] = g_gl.zfront;
}
#endif

f32 pvr_fog_table(const PvrFrame *f, f32 invw) {
    u32 d = PVR_REG(f, 0x005F80B8u); /* FOG_DENSITY: 8-bit mantissa / 128, signed exponent */
    s32 e = (s8)(d & 0xFF);
    f32 dens = (f32)((d >> 8) & 0xFF) / 128.0f;
    while (e > 0) { dens *= 2.0f; e--; }
    while (e < 0) { dens *= 0.5f; e++; }
    f32 z = invw * dens;
    if (!(z >= 1.0f)) z = 1.0f;
    if (z > 255.9999f) z = 255.9999f;
    int ex = 0;
    f32 p = 1.0f;
    while (ex < 7 && z >= p * 2.0f) { p *= 2.0f; ex++; }
    f32 m = z * 16.0f / p - 16.0f; /* 0..16 within the octave */
    int mi = (int)m;
    if (mi > 15) mi = 15;
    f32 fr = m - (f32)mi;
    u32 entry = PVR_REG(f, 0x005F8200u + (u32)(ex * 16 + mi) * 4);
    f32 hi = (f32)((entry >> 8) & 0xFF), lo = (f32)(entry & 0xFF);
    return (hi + (lo - hi) * fr) / 255.0f;
}

/* ---- YUV converter ---------------------------------------------------------------
 *
 * Converts YUV420 (384-byte) or YUV422 (512-byte) macroblocks streamed to
 * 0x10800000 into a linear UYVY texture at TA_YUV_TEX_BASE (64-bit area),
 * x_size texels wide. Raises the YUV-end interrupt after the last block. */

static u8 g_yuv_buf[512];
static u32 g_yuv_fill, g_yuv_block, g_yuv_blocks, g_yuv_dest, g_yuv_x, g_yuv_y, g_yuv_w, g_yuv_h;
static int g_yuv422;

void ta_yuv_init(void) {
    u32 ctrl = *holly_reg_ptr(0x005F814Cu); /* TA_YUV_TEX_CTRL */
    u32 us = (ctrl & 0x3F) + 1, vs = ((ctrl >> 8) & 0x3F) + 1;
    g_yuv_w = us * 16;
    g_yuv_h = vs * 16;
    g_yuv422 = (ctrl >> 16) & 1;
    g_yuv_blocks = us * vs;
    g_yuv_block = 0;
    g_yuv_fill = 0;
    g_yuv_x = g_yuv_y = 0;
    g_yuv_dest = *holly_reg_ptr(0x005F8148u) & (VRAM_SIZE - 1);
}

static inline void yuv_put(u32 off, u8 v) {
    off &= VRAM_SIZE - 1;
    g_vram_dirty[off >> 12] = 1;
    g_vram[off] = v;
}

/* One 8x8 luma block with its 4x4 chroma (420) into the UYVY texture. */
static void yuv_block8(const u8 *uv, const u8 *y, u32 out) {
    u32 line = g_yuv_w * 2;
    for (int r = 0; r < 8; r += 2) {
        for (int c = 0; c < 8; c += 2) {
            u8 u = uv[0], v = uv[64];
            u32 o0 = out + (u32)r * line + (u32)c * 2, o1 = o0 + line;
            yuv_put(o0 + 0, u); yuv_put(o0 + 1, y[0]); yuv_put(o0 + 2, v); yuv_put(o0 + 3, y[1]);
            yuv_put(o1 + 0, u); yuv_put(o1 + 1, y[8]); yuv_put(o1 + 2, v); yuv_put(o1 + 3, y[9]);
            uv += 1;
            y += 2;
        }
        y += 8;
        uv += 4;
    }
}

/* After a macroblock: the next position, and after the last one a new
 * picture and the YUV-end interrupt. */
static void yuv_mb_done(void) {
    u32 line = g_yuv_w * 2;
    g_yuv_dest += 32;
    g_yuv_x += 16;
    if (g_yuv_x >= g_yuv_w) {
        g_yuv_dest += 15 * line;
        g_yuv_x = 0;
        g_yuv_y += 16;
    }
    if (++g_yuv_block >= g_yuv_blocks) {
        ta_yuv_init();
        holly_raise(HOLLY_TA_YUV_END);
    }
}

/* ---- direct 420 conversion ------------------------------------------------------
 *
 * yuv_rows2 writes two texture rows of one 8x8 luma block: chroma row k
 * (4 U bytes at c, 4 V bytes at c + 64) with luma rows 2k, 2k + 1 (16 bytes
 * at y), 4 UYVY words each at d and d + line, the bytes yuv_block8's
 * yuv_put calls write there. Texel pair j: u_j | y_2j << 8 | v_j << 16 |
 * y_2j+1 << 24. With two halfword lanes (bytes 0 and 2 of x, and of x
 * rotated right by 8, as halfwords) and the two halfword packs, a pair of
 * words is u_j | v_j << 16 (once per chroma row) or'ed with the luma pair
 * shifted up by 8. ARMv6 has each step as one instruction (uxtb16, pkhbt,
 * pkhtb), which GCC does not form from C, so the 3DS runs them as one asm
 * block (47 instructions for 8 words); everything else runs the same
 * expressions in C. yuv_selftest compares the two converters at the first
 * use and keeps the byte path if they differ. In pkhtb the arithmetic shift
 * equals the C logical one: the halfwords it shifts hold a zero-extended
 * byte. */
#define YUV_LO8X2(x) ((x) & 0x00FF00FFu)                          /* bytes 0 and 2 as halfwords */
#define YUV_HI8X2(x) (((x) >> 8) & 0x00FF00FFu)                   /* bytes 1 and 3 */
#define YUV_PKHBT(lo, hi) (((lo) & 0xFFFFu) | ((hi) << 16))       /* low halves: lo below, hi on top */
#define YUV_PKHTB(hi, lo) (((hi) & 0xFFFF0000u) | ((lo) >> 16))   /* high halves: hi on top, lo below */

#if defined(__arm__) && defined(__ARM_FEATURE_SIMD32) && !defined(TA_YUV_C)
#define YUV_PAIR(ys, ad, bd, off, dp)                                                \
    "ldr    %[u], [%[y], #" #ys "]\n\t"                                              \
    "uxtb16 %[t0], %[u]\n\t"                                                         \
    "uxtb16 %[t1], %[u], ror #8\n\t"                                                 \
    "pkhbt  %[u], %[t0], %[t1], lsl #16\n\t"                                         \
    "pkhtb  %[t1], %[t1], %[t0], asr #16\n\t"                                        \
    "orr    %[u], %[" #ad "], %[u], lsl #8\n\t"                                      \
    "orr    %[t1], %[" #bd "], %[t1], lsl #8\n\t"                                    \
    "str    %[u], [%[" #dp "], #" #off "]\n\t"                                       \
    "str    %[t1], [%[" #dp "], #" #off "+4]\n\t"
static inline __attribute__((always_inline)) void yuv_rows2(u8 *d, u32 line, const u8 *c, const u8 *y) {
    u32 u, v, t0, t1, a0, a1, a2, a3;
    __asm__ volatile(
        "ldr    %[u], [%[c]]\n\t"
        "ldr    %[v], [%[c], #64]\n\t"
        "uxtb16 %[t0], %[u]\n\t"
        "uxtb16 %[u], %[u], ror #8\n\t"
        "uxtb16 %[t1], %[v]\n\t"
        "uxtb16 %[v], %[v], ror #8\n\t"
        "pkhbt  %[a0], %[t0], %[t1], lsl #16\n\t"
        "pkhtb  %[a2], %[t1], %[t0], asr #16\n\t"
        "pkhbt  %[a1], %[u], %[v], lsl #16\n\t"
        "pkhtb  %[a3], %[v], %[u], asr #16\n\t"
        "add    %[v], %[d], %[line]\n\t" /* v: the second row */
        YUV_PAIR(0, a0, a1, 0, d)
        YUV_PAIR(4, a2, a3, 8, d)
        YUV_PAIR(8, a0, a1, 0, v)
        YUV_PAIR(12, a2, a3, 8, v)
        : [u] "=&r"(u), [v] "=&r"(v), [t0] "=&r"(t0), [t1] "=&r"(t1), [a0] "=&r"(a0), [a1] "=&r"(a1),
          [a2] "=&r"(a2), [a3] "=&r"(a3)
        : [c] "r"(c), [y] "r"(y), [d] "r"(d), [line] "r"(line)
        : "memory");
}
#else
static inline void yuv_pairs(u8 *d, u32 ya, u32 yb, u32 a0, u32 a1, u32 a2, u32 a3) {
    u32 w[4], e = YUV_LO8X2(ya), o = YUV_HI8X2(ya);
    w[0] = a0 | YUV_PKHBT(e, o) << 8;
    w[1] = a1 | YUV_PKHTB(o, e) << 8;
    e = YUV_LO8X2(yb), o = YUV_HI8X2(yb);
    w[2] = a2 | YUV_PKHBT(e, o) << 8;
    w[3] = a3 | YUV_PKHTB(o, e) << 8;
    memcpy(d, w, 16);
}
static inline void yuv_rows2(u8 *d, u32 line, const u8 *c, const u8 *y) {
    u32 cu, cv, y0, y1, y2, y3;
    memcpy(&cu, c, 4);
    memcpy(&cv, c + 64, 4);
    memcpy(&y0, y, 4); memcpy(&y1, y + 4, 4); memcpy(&y2, y + 8, 4); memcpy(&y3, y + 12, 4);
    u32 ue = YUV_LO8X2(cu), uo = YUV_HI8X2(cu), ve = YUV_LO8X2(cv), vo = YUV_HI8X2(cv);
    u32 a0 = YUV_PKHBT(ue, ve), a1 = YUV_PKHBT(uo, vo), a2 = YUV_PKHTB(ve, ue), a3 = YUV_PKHTB(vo, uo);
    yuv_pairs(d, y0, y1, a0, a1, a2, a3);
    yuv_pairs(d + line, y2, y3, a0, a1, a2, a3);
}
#endif

/* A whole 420 macroblock (U 8x8, V 8x8, then Y 8x8 top left, top right,
 * bottom left, bottom right) block by block like yuv_macroblock, two rows
 * per step. Returns 0 without writing anything unless all 16 rows lie in
 * VRAM without wrapping and are 4-byte aligned; yuv_block8 then does it
 * byte by byte. Dirty pages: rows start line bytes apart, at most 2048 (64
 * macroblocks of 32 bytes) and checked to be at most 4096, so no 4 KB page
 * between the first byte's and the last byte's is skipped: the pages the 16
 * rows touch are exactly those, marked once (yuv_put marks every byte's). */
static int g_yuv_direct = 1; /* cleared by yuv_selftest if the converters differ */

static int yuv_mb420_direct(const u8 *in) {
    u32 line = g_yuv_w * 2, base = g_yuv_dest & (VRAM_SIZE - 1);
    if (((base | line) & 3) || line > 4096) return 0;
    if (base + 15 * line + 32 > VRAM_SIZE) return 0; /* row r at base + r * line, no wrap */
    u8 *vram = g_vram + base;
    for (u32 b = 0; b < 4; b++) {
        u8 *d = vram + (b >> 1) * 8 * line + (b & 1) * 16;
        const u8 *c = in + (b >> 1) * 32 + (b & 1) * 4, *y = in + 128 + b * 64;
        for (u32 k = 0; k < 4; k++, d += 2 * line, c += 8, y += 16) yuv_rows2(d, line, c, y);
    }
    for (u32 p = base >> 12, last = (base + 15 * line + 31) >> 12; p <= last; p++) g_vram_dirty[p] = 1;
    return 1;
}

/* Once, before the first direct conversion: both converters on pseudo-random
 * macroblocks into scratch memory (g_vram and the converter's position
 * pointed there and put back; dirty page 0 kept). */
static void yuv_selftest(void) {
    static u8 in[384], ref[1024], got[1024];
    u8 *vram = g_vram, dirty0 = g_vram_dirty[0];
    u32 w = g_yuv_w, dest = g_yuv_dest, x = 0x9E3779B9u;
    g_yuv_w = 32; /* line 64: rows at 0, 64, ..., 960 */
    g_yuv_dest = 0;
    for (int t = 0; t < 4 && g_yuv_direct; t++) {
        for (u32 i = 0; i < sizeof in; i++) {
            x ^= x << 13; x ^= x >> 17; x ^= x << 5;
            in[i] = (u8)(t == 0 ? 0xFF - i : t == 1 ? i : x >> 24);
        }
        memset(ref, 0x5A, sizeof ref);
        memset(got, 0x5A, sizeof got);
        g_vram = ref;
        yuv_block8(in + 0, in + 128, 0);
        yuv_block8(in + 4, in + 192, 16);
        yuv_block8(in + 32, in + 256, 64 * 8);
        yuv_block8(in + 36, in + 320, 64 * 8 + 16);
        g_vram = got;
        if (!yuv_mb420_direct(in) || memcmp(ref, got, sizeof ref)) g_yuv_direct = 0;
    }
    g_vram = vram;
    g_vram_dirty[0] = dirty0;
    g_yuv_w = w;
    g_yuv_dest = dest;
    if (!g_yuv_direct) dc_log("yuv: direct converter differs from the byte path: off\n");
}

static void yuv_macroblock(const u8 *in) {
    u32 out = g_yuv_dest;
    u32 line = g_yuv_w * 2;
    if (!g_yuv422) {
        const u8 *uv = in, *y = in + 128;
        yuv_block8(uv + 0, y + 0, out);
        yuv_block8(uv + 4, y + 64, out + 16);
        yuv_block8(uv + 32, y + 128, out + line * 8);
        yuv_block8(uv + 36, y + 192, out + line * 8 + 16);
    } else {
        /* 422: U[8x16], V[8x16], then four 8x8 Y blocks. */
        const u8 *u = in, *v = in + 128, *y = in + 256;
        for (int r = 0; r < 16; r++)
            for (int c = 0; c < 16; c += 2) {
                int yb = (r / 8) * 2 + (c / 8);
                const u8 *yy = y + yb * 64 + (r & 7) * 8 + (c & 7);
                u32 o = out + (u32)r * line + (u32)c * 2;
                yuv_put(o + 0, u[r * 8 + c / 2]); yuv_put(o + 1, yy[0]);
                yuv_put(o + 2, v[r * 8 + c / 2]); yuv_put(o + 3, yy[1]);
            }
    }
    yuv_mb_done();
}

#define YUV_DIRECT 1

/* Whole 420 macroblocks that start at a block boundary are converted
 * straight from the DMA source (yuv_mb420_direct) instead of being copied
 * into g_yuv_buf first. g_yuv_buf still ends as the old path leaves it: the
 * last whole block is copied in before a partial block is gathered there and
 * at the end (no hash covers it, but nothing differs either way). */
/* The direct path reads the source while it writes VRAM; the old path copied
 * the block first. A VRAM source (never seen) takes the old path. */
static inline int yuv_src_outside_vram(const u8 *p) {
    uintptr_t a = (uintptr_t)p, v = (uintptr_t)g_vram;
    return a + 384 <= v || a >= v + VRAM_SIZE;
}

void ta_yuv_write(const u8 *data, u32 len) {
    u32 bs = g_yuv422 ? 512 : 384;
    if (!g_yuv_w) ta_yuv_init();
    const u8 *last = NULL; /* the last block converted directly, not yet in g_yuv_buf */
    static int tested;
    if (YUV_DIRECT && !tested) { tested = 1; yuv_selftest(); }
    while (len > 0) {
        /* bs stays the block size of the mode at the call's start (as before),
         * the layout follows g_yuv422 now (yuv_macroblock's test) */
        if (YUV_DIRECT && g_yuv_direct && g_yuv_fill == 0 && bs == 384 && !g_yuv422 && len >= 384 &&
            yuv_src_outside_vram(data) && yuv_mb420_direct(data)) {
            last = data;
            yuv_mb_done();
            data += 384;
            len -= 384;
            continue;
        }
        if (last) { memcpy(g_yuv_buf, last, 384); last = NULL; }
        u32 n = bs - g_yuv_fill;
        if (n > len) n = len;
        memcpy(g_yuv_buf + g_yuv_fill, data, n);
        g_yuv_fill += n;
        data += n;
        len -= n;
        if (g_yuv_fill == bs) {
            g_yuv_fill = 0;
            yuv_macroblock(g_yuv_buf);
        }
    }
    if (last) memcpy(g_yuv_buf, last, 384);
}

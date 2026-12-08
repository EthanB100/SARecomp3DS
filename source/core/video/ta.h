#pragma once

#include "core/types.h"

void ta_reset(void);
void ta_list_init(void);
void ta_list_cont(void);
void ta_start_render(void);
void ta_stats(u32 *lists, u32 *bytes);
/* Capture buffers: bytes allocated (all of them), the vertex-array part of
 * those bytes (allocated through ta_set_vert_hooks, see below), failed
 * allocations, triangles dropped. */
void ta_mem_stats(u32 *bytes, u32 *vert_bytes, u32 *fails, u32 *dropped);

/* Direct vertex entry for the native strip submit (ninja_native.c), which
 * sends one vertex per store-queue flush. ta_strip_vertex(p) does exactly
 * what ta_fifo_write(TA FIFO, p, 32) does with a 32-byte parameter p[0..7]
 * that the parser takes as one whole polygon vertex: no 64-byte parameter
 * half pending, 32-byte vertices in the current object, p[0] a vertex PCW
 * (type 7). It then returns 1. Otherwise it returns 0 and changes nothing,
 * and the caller flushes the normal way (mem_sq_flush). The caller writes
 * the store queue as before; this only skips the flush, the area decode and
 * the parameter dispatch. g_ta_direct = 0 (host: SA_TA_SLOW=1) makes the
 * callers use the normal path everywhere. */
int ta_strip_vertex(const u32 *p);
extern int g_ta_direct;

/* Whole strips for the native strip submit's fused path (ninja_native.c).
 * ta_strip_fast(): a 32-byte vertex parameter (PCW type 7) sent to the
 * polygon FIFO now takes ta_strip_vertex's inline path; it stays so while
 * only such vertices arrive. ta_strips(w, len, k), only while
 * ta_strip_fast(): k strips of len[0], ..., len[k-1] vertex parameters, one
 * after the other in w (8 words each, every w[i][0] a vertex PCW, the
 * end-of-strip bit 0x10000000 set on each strip's last vertex only), exactly
 * as one call of ta_strip_vertex per vertex, the state log's ta hash fed in
 * the same order, without the per-vertex work. It returns 0 and changes
 * nothing unless ta_strip_fast() holds (it checks), no strip is open, every
 * len[j] >= 2 and the capture array has room for the triangles; the caller
 * then sends them one by one (a ta_strip_vertex that returns 0 declined the
 * vertex: the caller sends it through the store queue and mem_sq_flush). The
 * caller writes the store queues itself. */
int ta_strip_fast(void);
int ta_strips(const u32 (*w)[8], const u32 *len, u32 k);

/* ---- captured display lists ----------------------------------------------
 *
 * The TA parameter stream is captured per parameter buffer (TA_ISP_BASE)
 * between TA_LIST_INIT and STARTRENDER. Strips and sprites are expanded into
 * independent triangles with resolved colours, and STARTRENDER hands the
 * buffer that PARAM_BASE names to the platform renderer as a PvrFrame. */

enum { PVR_LIST_OPAQUE = 0, PVR_LIST_OPAQUE_MOD = 1, PVR_LIST_TRANS = 2, PVR_LIST_TRANS_MOD = 3, PVR_LIST_PUNCH = 4 };

typedef struct PvrVert {
    f32 x, y, z;          /* screen pixels; z is 1/w (bigger = nearer) */
    f32 u, v;
    u32 col;              /* base colour, ARGB8888 */
    u32 ofs;              /* offset (specular) colour, ARGB8888 */
} PvrVert;

typedef struct PvrPoly {
    u32 pcw;              /* parameter control word of the global parameter */
    u32 isp;              /* ISP/TSP instruction word (bits 25-22 taken from the PCW) */
    u32 tsp;              /* TSP instruction word */
    u32 tcw;              /* texture control word */
    u8  list;             /* PVR_LIST_* */
    u8  user_clip;        /* 0 = off, 2 = draw inside, 3 = draw outside */
    u16 clip[4];          /* user tile clip in pixels: x0, y0, x1, y1 (exclusive) */
} PvrPoly;

/* PVR register window copied at STARTRENDER: 0x005F8000-0x005F9FFF,
 * which includes the fog table (0x005F8200) and palette RAM (0x005F9000). */
#define PVR_REG_WINDOW 0x2000u
#define PVR_REG(f, addr) ((f)->regs[((addr) - 0x005F8000u) >> 2])

typedef struct PvrFrame {
    const PvrPoly *polys;
    const PvrVert *verts;   /* 3 per triangle */
    const u32 *tri_poly;    /* polygon index of each triangle */
    const u32 *order;       /* triangle indices in draw order */
    u32 ntris;
    u32 n_opaque, n_punch, n_trans; /* order = opaque, punch-through, translucent */
    /* Range of the vertex z (1/w) over the triangles of the drawn lists
     * (opaque, punch-through, translucent; also the translucent ones the
     * order leaves out as off screen), counting only normal floats in
     * (0, 1e30]; vert_zmin > vert_zmax if there is none. Kept by the TA as it
     * captures, so renderers need no pass over the vertices for their depth
     * mapping. */
    f32 vert_zmin, vert_zmax;
    /* ta_defer (below): the triangles [dfr_first, dfr_first + dfr_count) were decoded by the call of ta_frame_order that
     * completed this frame (the job), not by the emulation thread: a renderer that flushes the vertex array for the
     * GPU flushes that range from the thread that wrote it. 0 when nothing was deferred or it was completed before. */
    u32 dfr_first, dfr_count;
    u32 frame_id;           /* increments on every STARTRENDER */
    int has_bg;
    PvrPoly bg_poly;        /* background plane (ISP_BACKGND_T) */
    PvrVert bg[3];
    u32 regs[PVR_REG_WINDOW / 4];
} PvrFrame;

/* Debug view: replace every base colour RGB with white (alpha kept), so
 * textures show even while the game fades to black. Off by default. */
extern int g_pvr_fullbright;

/* Called synchronously from STARTRENDER with the frame to draw. */
extern void (*g_pvr_render_hook)(const PvrFrame *frame);

/* ---- the render job (docs/design/fast-apps.md "Render job") ---------------------------------------------------
 *
 * STARTRENDER's work is in two parts. The EMULATION-THREAD part, which has to see the guest's state at that
 * instant (ta_start_render): the register snapshot (PvrFrame.regs), the capture context's arrays, the
 * background (VRAM), and the ordering parameters (g_ta_tsort, the local-pair pass's verdict, which reads the
 * game's event variable). The JOB part, which reads nothing but that snapshot (ta_frame_order, then whatever the
 * renderer builds from the frame): the draw order, and in the 3DS renderer the index and batch build, the HUD.
 *
 * g_ta_job_deferred = 0 (default): ta_start_render runs both parts, one after the other on its thread, and
 * calls the render hook with a complete frame (order, n_opaque, n_punch, n_trans) exactly as it always did;
 * the frame's capture context is released when the hook returns. The hook never sees the difference.
 *
 * g_ta_job_deferred = 1 (a platform that runs the job on a worker; set before the first STARTRENDER): the hook
 * gets the frame WITHOUT its order (order NULL, the counts 0). It owns the frame until it calls
 * ta_frame_release(f), from any thread, and until then:
 *   - ta_frame_order(f) fills order and the counts. Callable on any thread, once per frame (a second call
 *     recomputes the same result); returns 0 when there was no memory: the frame must not be drawn.
 *     At most one frame at a time owns the order buffer and the sort memory (they are job-owned, one set):
 *     the hook's protocol is "join the previous job, then post the next", so a second frame calling it before
 *     the first one's ta_frame_release gets 0 (counted in TaJobStats.clashes).
 *   - the frame's polys, verts, tri_poly, regs, ntris, bg are read-only for everybody and stay valid (the TA
 *     captures into other contexts; ta_list_init never picks a context a frame holds);
 *   - everything the frame is drawn with that comes from the guest (the HUD's game variables, textures)
 *     must have been taken on the emulation thread before the job runs.
 * ta_frame_release(f) must be called exactly once per frame the hook got, also for a frame the hook drops. The
 * hook may keep reading f after posting a job only until it has joined it.
 * g_ta_job_wait: set by the platform's executor to a function that blocks until every posted job has ended
 * (render_job_join). ta.c calls it, on the emulation thread only, when the frame slot it needs or every capture
 * context is still held (the hook did not join: counted in TaJobStats.waits). NULL: nothing is ever in flight. */
extern int g_ta_job_deferred;
extern void (*g_ta_job_wait)(void);
/* ta_frame_order(f): first completes the frame (ta_defer: decodes the DMA chunks the TA kept, below), then orders it. */
int ta_frame_order(const PvrFrame *f);
void ta_frame_release(const PvrFrame *f);
typedef struct TaJobStats {
    u32 frames;     /* STARTRENDERs that built a frame */
    u32 ordered;    /* ta_frame_order calls that succeeded */
    u32 waits;      /* the emulation thread had to wait for a job (slot or contexts held) */
    u32 clashes;    /* ta_frame_order refused: another frame owned the order buffer */
    u32 forced;     /* a slot still held with no g_ta_job_wait: released by force (a hook that never released) */
    u32 late;       /* polygons that came after STARTRENDER with no TA_LIST_INIT (dropped when g_ta_job_deferred) */
    u32 late_tris;  /* contexts that had more triangles when they were cleared than when they were drawn (a strip that went on
                       after STARTRENDER with no TA_LIST_INIT); the game does not do it: 0 */
    u32 defer_chunks;   /* ta_defer: DMA chunks kept for the job (scanned and copied by the emulation thread, decoded by the job) */
    u32 defer_bytes;    /* ... their bytes */
    u32 defer_inline;   /* ta_defer on, DMA chunks parsed inline instead: the context was captured/rendered already, a strip or a
                           64-byte parameter open at the chunk's start or end, a sprite, a full table (the old path, exactly) */
    u32 defer_decoded;  /* chunks the job (or the thread that completed the frame) decoded */
    u32 defer_buf_kb;   /* memory the contexts' chunk buffers hold, KB (grow-only; counted here, not in ta_mem_stats) */
    u32 defer_verified; /* -DPVR_RJ_VERIFY: frames whose chunks the second completion decoded again and compared */
    u32 defer_verify_bad; /* ... of them, the decodes that differ (must be 0) */
} TaJobStats;
void ta_job_stats(TaJobStats *s);

/* ---- ta_defer: the display-list DMA without the vertex decode on the emulation thread ---------------------------------
 *
 * The game sends the end of each picture's display list with the channel-2 DMA (SB_C2DST = 1, ch2_dma): 100-500 KB,
 * parsed by ta_fifo_write inside that one store (1.2-3 ms per game frame on the console). The guest observes of that
 * parse only the list-end interrupts (raised during the store, in stream order), the TA statistics and, later, the
 * picture. g_ta_defer = 1 splits the parse (docs/design/fast-apps.md "Render job", "ta_defer"):
 *   - the emulation thread, at the DMA (ta_fifo_dma): copies the units into the context's buffer and walks them
 *     with the parser's control logic only: list ends (the interrupts), polygon records (PvrFrame.polys), the
 *     triangle -> polygon index (tri_poly), the triangle count and capture growth, the parser's state at the end.
 *     No vertex is decoded: the triangles' vertices are reserved slots of the vertex array;
 *   - the vertices are decoded later, by ta_frame_order (the render job on the 3DS; whoever orders the frame
 *     otherwise) from the copy, from the state the walk started with, into the reserved slots. The frame is
 *     complete (and PvrFrame.vert_zmin/zmax final) when ta_frame_order returns.
 * A chunk is deferred only when it starts and ends with no strip and no 64-byte parameter open, holds no sprite, and
 * its context was not drawn yet; anything else goes the old way (TaJobStats.defer_inline). The result of the whole is,
 * byte for byte, what ta_fifo_write makes (host: SA_TA_DEFER=2 compares them chunk by chunk, SA_RJ_CHECK).
 * 0 (default): the old path, nothing changes. Set by the platform before the first TA list; the 3DS renderer sets it
 * with its job (config ta_defer); the host runner from SA_TA_DEFER. */
extern int g_ta_defer;
/* ta_pld: the SCAN half of ta_defer's walk, on core 0 inside the DMA store, prefetches the list 128 bytes
 * ahead (the console's probe: an L2 line in 17 instead of 41 ns). A hint only: the walk reads and writes what it did.
 * 1 (default), 0 off (the 3DS apps: config ta_pld). */
extern int g_ta_pld;
/* The DMA's data for the polygon FIFO (ch2_dma, 32-byte multiples or not): what ta_fifo_write(data, len) does,
 * deferred when it can be. */
void ta_fifo_dma(const u8 *data, u32 len);
#ifndef __3DS__
/* Host check (SA_TA_DEFER=2): chunks compared with the old parse, frames compared at their completion. */
typedef struct TaDeferCheck {
    u32 chunks, frames_checked;
    u32 bad_state, bad_counts, bad_polys, bad_tri_poly, bad_irq, bad_verts, bad_z, bad_other;
    u32 skipped;        /* chunks the check could not run (not clean, ...): the old path ran */
} TaDeferCheck;
void ta_defer_check_stats(TaDeferCheck *s);
#endif

/* Translucent draw order (ta.c, "Draw order"): 0 the first
 * order (A/B tests); 1 the visible-centre key and the off-screen cull;
 * 2 (default) the clamped key, the cull and the grid refinement; 3 the
 * visible-centre key, the cull and the refinement. 3DS config tsort, host
 * SA_TSORT; read at every STARTRENDER. Renderer input only. */
extern int g_ta_tsort;
/* The local-pair pass of the translucent order (ta.c, "local pairs"; modes 2 and 3): triangles that lie behind one
 * drawn before them move in front of it where the two share pixels and agree on the depth order at all of them
 * (Sonic's iris and pupil over the white of the eye). 0 (default) off, 1 on, 2 on while a story event (a cutscene) plays
 * and off in the levels. 3DS config tlocal, host SA_TLOCAL; read at every STARTRENDER. Renderer input only. */
extern int g_ta_tlocal;
#ifdef SA_3D
/* Stereo 3D (the 3D builds only; NULL everywhere else): asked at every STARTRENDER on the emulation thread, with the
 * render area's width in pixels, for the extra margin in frame pixels by which the off-screen cull of translucent
 * triangles (ta.c "The cull", ta_cull.h) is widened on the left and right; 0 for a frame that is not drawn as a pair.
 * In a pair an eye shifts a vertex sideways by up to that much, so a triangle just beyond a side edge comes into
 * view. With NULL or 0 the order is the one without it, bit for bit. Renderer input only. */
extern f32 (*g_ta_cull_xpad)(f32 w);
#endif /* SA_3D */
#ifndef __3DS__
/* Host tools (tools/research/tsort_acc.c): the draw order of a captured frame again
 * with the current g_ta_tsort into out (room for f->ntris); counts =
 * n_opaque, n_punch, n_trans. Returns the grid refinement's result (1
 * refined, 0 key order kept, negative: given up), 100 if it did not run. */
int ta_order_frame(const PvrFrame *f, u32 *out, u32 counts[3]);
/* The last ta_order_frame's local-pair pass: window slots tried, exact pair
 * tests, triangles moved, triangles it did not reach (work limit). */
void ta_order_local_stats(u32 s[4]);
void ta_order_local_detail(u32 s[5]);
#endif

/* Storage of the captured vertex arrays (PvrFrame.verts). A renderer that
 * draws straight from them (the 3DS: GPU-visible linear memory) installs
 * hooks; the default is malloc/free.
 *   alloc/release replace malloc/free for vertex arrays. release may defer
 *     the free while a frame that is still being drawn reads the block.
 *   busy(p): p is read by a frame that has not finished drawing. TA_LIST_INIT
 *     then gives the context a fresh array instead of overwriting it.
 * Install before the first TA list (at platform init). */
typedef struct TaVertHooks {
    void *(*alloc)(size_t bytes);
    void (*release)(void *p);
    int (*busy)(const void *p);
} TaVertHooks;
void ta_set_vert_hooks(const TaVertHooks *hooks);

/* Table fog: fog factor 0..1 for a fragment with the given 1/w, from
 * FOG_DENSITY and the 128-entry FOG_TABLE (index from 1/w * density). */
f32 pvr_fog_table(const PvrFrame *f, f32 invw);

/* ---- texture decode (pvr_tex.c) ------------------------------------------- */

/* Decode the top mip level of the texture described by tcw/tsp into
 * ARGB8888 (0xAARRGGBB), w*h pixels with w = 8 << U size, h = 8 << V size.
 * Uses TEXT_CONTROL and the palette from the frame. Returns 0 if unsupported. */
int pvr_tex_decode(const PvrFrame *f, u32 tcw, u32 tsp, u32 *out);
/* The same for mip level `level` of a mip-mapped texture (0 = the top level; level L is (w >> L) x (w >> L)).
 * For a texture without mip levels every level is the top one. */
int pvr_tex_decode_lv(const PvrFrame *f, u32 tcw, u32 tsp, u32 level, u32 *out);
/* The number of mip levels below the top one that are 8x8 or larger (the PICA200's smallest), i.e. the
 * citro3d maxLevel of the texture: log2(w) - 3 for a mip-mapped texture (TCW bit 31; twiddled, VQ or palette:
 * a scan-order texture has no mip levels), 0 for any other. */
int pvr_tex_mip_levels(u32 tcw, u32 tsp);
/* VRAM byte range the texture reads (64-bit storage offsets; for palette
 * textures the palette is not included). It starts at the base address: a VQ texture's codebook and a mip-mapped
 * texture's lower levels (all of them, also those below 8x8) sit before its top level. */
void pvr_tex_range(const PvrFrame *f, u32 tcw, u32 tsp, u32 *start, u32 *len);
/* Cheap content hash of the texture's source data (for caches). */
u32 pvr_tex_hash(const PvrFrame *f, u32 tcw, u32 tsp);
/* Per-page content signatures of a cached texture (pvr_tex.c, "per-page content signatures"): which of the
 * VRAM pages the texture reads changed in content since it was last decoded, reading only the pages whose
 * write epoch moved. The verdict equals pvr_tex_hash() differing from the hash at the decode (palette
 * excluded). A texture without a TexPg block (pe NULL) keeps using pvr_tex_hash. */
typedef struct TexPg {
    u32 *pe;        /* n pairs {epoch last checked, hash of the texture's bytes in that page} */
    u32 s, len;     /* the byte range hashed (word aligned s inside VRAM) the pairs were recorded for */
    u16 n, cls;
} TexPg;
/* A block for this texture's pages, all unknown (a later check reads them all); 0: none free (the texture
 * keeps pvr_tex_hash). Releases the block it held. */
int pvr_texpg_attach(TexPg *g, const PvrFrame *f, u32 tcw, u32 tsp);
void pvr_texpg_release(TexPg *g);
/* 1 when the texture's bytes differ from the recorded ones. epoch[] = the cache's per-page write epochs.
 * commit: record what was read (a page whose epoch moved but whose bytes did not is not read again). With
 * commit and a moved byte range (TEXT_CONTROL stride) the block is attached again; if none is free g->pe
 * is NULL on return. */
int pvr_texpg_check(TexPg *g, const PvrFrame *f, u32 tcw, u32 tsp, const u32 *epoch, int commit);
#ifdef PVR_TEXV_STATS /* counters for host/pvr_soft.c's SA_TEXSTATS (a host build with -DPVR_TEXV_STATS) */
extern u32 g_texpg_words, g_texpg_pages_hashed, g_texpg_pages_seen, g_texpg_attach_fail, g_texpg_used[4], g_texpg_peak[4];
extern u32 g_texv_sig_pages, g_texv_pal_entries, g_texv_hash_words;
void pvr_texpg_debug(const TexPg *g, const PvrFrame *f, u32 tcw, u32 tsp, const u32 *epoch, int max);
#endif

/* Is a cached texture still what VRAM holds? The state a cache keeps per texture (3DS Tex, host test
 * mirror) and the verdicts on it; epoch[] = the cache's per-page write epochs (VRAM_SIZE >> 12 entries, one
 * more each render in which the page was written). A texture with a TexPg block (pg.pe) is judged by its
 * pages' contents; without one (scan-order YUV pictures, which are always decoded again after a page write,
 * textures over 256 pages or when the pools are used up) by the sum of its pages' epochs and, when that
 * moved, the whole-texture hash. Palette textures also compare the palette (PAL_RAM_CTRL and their entries). */
typedef struct TexValid {
    TexPg pg;
    u32 vram_sig;   /* no block: sum of the epochs of the pages it reads */
    u32 hash;       /* no block: pvr_tex_hash at the last decode */
    u32 pal_sig;    /* palette fingerprint at the last decode (0: not a palette texture) */
} TexValid;
/* The texture is about to be decoded into a cache entry that held another texture or nothing: take its
 * state from VRAM and the frame's palette (reads the whole texture once, like the hash it replaces). */
void pvr_texv_fresh(TexValid *v, const PvrFrame *f, u32 tcw, u32 tsp, const u32 *epoch);
/* The entry holds this texture (decoded earlier): 1 = its bytes or palette changed, decode again; 0 = the
 * entry is current. Records the new state either way. */
int pvr_texv_validate(TexValid *v, const PvrFrame *f, u32 tcw, u32 tsp, const u32 *epoch);
/* The same verdict (for a texture that is not a scan-order YUV picture), recording nothing. */
int pvr_texv_dirty(const TexValid *v, const PvrFrame *f, u32 tcw, u32 tsp, const u32 *epoch);
/* The entry is dropped. */
static inline void pvr_texv_drop(TexValid *v) { pvr_texpg_release(&v->pg); }
/* Scan-order YUV422 (the movie pictures) decoded straight into the 3DS
 * backend's texture: RGBA8 words 0xRRGGBBAA in 8x8 Morton tiles, image row y
 * in memory row h-1-y; dst is 8-byte aligned. Every word equals what
 * pvr_tex_decode() followed by that backend's RGBA8 upload writes. Returns 0
 * without writing for any other texture (twiddled, VQ, other formats, reads
 * that wrap around the end of VRAM). */
int pvr_tex_decode_yuv_pica(const PvrFrame *f, u32 tcw, u32 tsp, u32 *dst);
/* The same for image rows [0, rows) and texel columns [0, cols) only, each rounded up to whole 8x8 tiles (a
 * value of the texture's size or more: all of them): those texels get pvr_tex_decode_yuv_pica()'s words, the
 * others are not written. Image rows [0, rows) are the texture's last rows * w * 4 bytes (rows rounded up). */
int pvr_tex_decode_yuv_pica_part(const PvrFrame *f, u32 tcw, u32 tsp, u32 *dst, u32 cols, u32 rows);
#ifdef PVR_YUV_SELFTEST
/* Every (Y, U, V) through pvr_tex_decode_yuv_pica() and the generic decode,
 * on the CPU this is built for (the 3DS check of the ARMv6 code; the 3DS
 * backend runs it at init with -DPVR_YUV_SELFTEST). Scratch: vram 1 MB,
 * tiled 2 MB (8-byte aligned), argb 2 MB; g_vram points at vram while it
 * runs. Returns the number of texels that differ (0 of 33,554,432). */
u32 pvr_tex_yuv_selftest(u8 *vram, u32 *tiled, u32 *argb);
#endif
/* A 1555, 565 or 4444 texture (twiddled, VQ or scan order, also strided and mipmapped) decoded straight into
 * the 3DS backend's 16-bit texture: RGBA5551, RGB565 or RGBA4 in 8x8 Morton tiles, image row y in memory row
 * h-1-y; dst is 4-byte aligned, w*h texels. Every texel equals what pvr_tex_decode() followed by that
 * backend's 16-bit upload writes (tests/tex16_check.c). Returns 0 without writing for any other format and
 * for a twiddled or scan-order texture whose reads wrap around the end of VRAM. */
int pvr_tex_decode_pica16(const PvrFrame *f, u32 tcw, u32 tsp, u16 *dst);
/* The same for mip level `level` (pvr_tex_decode_lv), (w >> level) x (w >> level) texels; level <=
 * pvr_tex_mip_levels() keeps it 8x8 or larger (smaller levels are not supported here). */
int pvr_tex_decode_pica16_lv(const PvrFrame *f, u32 tcw, u32 tsp, u32 level, u16 *dst);
/* The texture is scan-order YUV422 (pvr_tex_decode_yuv_pica's case, unless
 * its reads wrap around the end of VRAM). */
static inline int pvr_tex_yuv_scan(u32 tcw) { return ((tcw >> 27) & 7) == 3 && !((tcw >> 30) & 1) && ((tcw >> 26) & 1); }
static inline int pvr_tex_w(u32 tsp) { return 8 << ((tsp >> 3) & 7); }
static inline int pvr_tex_h(u32 tsp) { return 8 << (tsp & 7); }

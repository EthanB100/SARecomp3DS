/* The made levels in the renderer (config mipmake; source/platform/3ds/pvr_c3d.c, "made levels"). Host only, no game data.
 * tests/mipmake_check.c holds the arithmetic (core/video/pvr_mipmake.h); this one runs the code around it: what moves a
 * texture's memory, what the chip is told and what it then reads.
 *
 * The renderer's own functions and lines are cut out unchanged by tests/cut_functions.py (tests/mipmake_run_check.py names
 * them) and run against models of what lies around them:
 *
 *   1. the texture cache: a linear memory in which nothing freed or not flushed keeps its contents, and a chip that reads
 *      a picture's textures as late as it can, with the level word and the address it was told. The game rewrites
 *      textures, animates one, loads levels; renders are never shown; memory is ample, short or changing; a hundred
 *      textures ask for levels at once. What the chip reads is the picture decoded again on the side, and its levels made
 *      from that. Every lookup is compared with the rules as they are written down here: made when due, at most 64K texels
 *      of pictures in a render and the first one always, 2 MB left free, old textures thrown out first but once in 600
 *      renders, else put off; memory taken only where there is no room; nothing at all with mipmake=0
 *   2. the bias: that of the target of each kind of picture, by the post's own lines
 *   3. the batches: which polygons ask for the levels (none whose light is added whatever its alpha says, also when another
 *      polygon of the picture draws the same texture by its alpha), with which word, and that one which does not is drawn as
 *      without them; the same ones in a frame drawn by index, whose opaque corners lie in the strips' arena and not in verts;
 *      poly_batch of the renderer beside its copy for the PC (source/platform/host/rjcheck.c)
 *   4. the two comparisons of a job with its shadow: every member of a batch counts
 *   5. mipmake_ab: which picture has the levels, and that the log's line gives each side its own time
 *   6. the keys, by config.txt's own lines
 *
 * usage: mipmake_run_check [STEPS]. The Python script also builds copies with one fault planted each; they must fail. */
#define HWTEST 1
#include "core/video/pvr_tex.c"
#include "core/video/pvr_layers.h" /* poly_batch asks for its moved pieces; none here (tests/layers_check.c has them) */
#include "core/video/pvr_mipmake.h"
#include "core/video/pvr_picflat.h"
#include "core/video/pvr_s3d.h"
#include "core/video/pvr_yuv_need.h"
#include "core/video/ta_strip_idx.h"
#include "platform/3ds/s3d_plan.h"
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define strcasecmp _stricmp
#else
#include <strings.h>
#endif

static int g_fails;
static long g_n;
static char g_where[96] = "start";
#define CHECK(c, ...) do { g_n++; if (!(c) && g_fails++ < 8) { printf("FAIL %s: ", g_where); printf(__VA_ARGS__); printf("\n"); } } while (0)
static u64 g_rng = 0x2545F4914F6CDD1Dull;
static u32 rnd(void) { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17; return (u32)(g_rng >> 16); }

/* the rules' numbers, written out here on purpose (docs/design/rendering.md "Made levels") */
#define RULE_BUDGET (64u * 1024u) /* texels of full pictures in one render */
#define RULE_FREE (2u << 20)      /* bytes of linear memory that stay free */
#define RULE_EVICT 600u           /* renders between two clear-outs for the levels' sake */

/* ---- libctru and citro3d, as far as the pieces go -------------------------------------------------------------------- */
typedef enum { GPU_RGBA8 = 0, GPU_RGB8, GPU_RGBA5551, GPU_RGB565, GPU_RGBA4 } GPU_TEXCOLOR;
enum { GPU_TEX_2D };
typedef struct { void *data; GPU_TEXCOLOR fmt; size_t size; u16 height, width; u32 param; u16 lodBias; u8 maxLevel, minLevel; } C3D_Tex;
typedef struct { u16 width, height; u8 maxLevel; GPU_TEXCOLOR format; int type; int onVram; } C3D_TexInitParams;
#define TICKS_PER_MS 1000.0
static u64 svcGetSystemTick(void) { return 0; }
void dc_log(const char *fmt, ...) { (void)fmt; }
static char g_line[512]; /* the last line for the log */
static void hwlog_printf(const char *fmt, ...) {
    va_list a;
    va_start(a, fmt);
    vsnprintf(g_line, sizeof g_line, fmt, a);
    va_end(a);
}

/* linear memory: g_heap is what the processor sees, g_dram what the chip sees (written by a flush alone) */
#define HEAP (48u << 20)
#define NBLK 8192
static u8 *g_heap, *g_dram;
static struct { u32 at, len; } g_blk[NBLK];
static int g_nblk, g_allocs, g_alloc_failed; /* g_allocs, g_alloc_failed: since the lookup began */
static u32 g_used, g_cap = HEAP, g_low_free; /* g_low_free: the least that was free after a take since the lookup began */
static u32 linearSpaceFree(void) { return g_cap > g_used ? g_cap - g_used : 0; }
static void *linearAlloc(u32 n) {
    u32 at = 0;
    int i = 0;
    g_allocs++;
    n = (n + 127) & ~127u;
    for (; i < g_nblk && g_blk[i].at - at < n; i++) at = g_blk[i].at + g_blk[i].len;
    if (n > linearSpaceFree() || at + n > HEAP || g_nblk == NBLK) { g_alloc_failed++; return NULL; }
    memmove(&g_blk[i + 1], &g_blk[i], (size_t)(g_nblk - i) * sizeof g_blk[0]);
    g_nblk++;
    g_blk[i].at = at, g_blk[i].len = n;
    g_used += n;
    if (linearSpaceFree() < g_low_free) g_low_free = linearSpaceFree();
    memset(g_heap + at, 0xA5, n);
    memset(g_dram + at, 0x5A, n);
    return g_heap + at;
}
static void linearFree(void *p) {
    const u32 at = (u32)((u8 *)p - g_heap);
    for (int i = 0; i < g_nblk; i++)
        if (g_blk[i].at == at) {
            memset(g_heap + at, 0xDD, g_blk[i].len);
            memset(g_dram + at, 0xEE, g_blk[i].len);
            g_used -= g_blk[i].len;
            memmove(&g_blk[i], &g_blk[i + 1], (size_t)(g_nblk - i - 1) * sizeof g_blk[0]);
            g_nblk--;
            return;
        }
    CHECK(0, "memory freed twice or never taken (%X)", at);
}
static int inside(u32 at, u32 n) { /* the bytes lie in one block */
    for (int i = 0; i < g_nblk; i++)
        if (g_blk[i].at <= at && at + n <= g_blk[i].at + g_blk[i].len) return 1;
    return 0;
}
static u32 osConvertVirtToPhys(const void *p) { return 0x20000000u + (u32)((const u8 *)p - g_heap); }
static size_t C3D_TexCalcTotalSize(size_t s, int m) {
    size_t t = 0;
    for (int i = 0; i <= m; i++) t += s >> (2 * i);
    return t;
}
static bool C3D_TexInitWithParams(C3D_Tex *t, void *cube, C3D_TexInitParams p) {
    const size_t s = (size_t)p.width * p.height * (p.format == GPU_RGBA8 ? 4 : 2);
    void *const d = linearAlloc((u32)C3D_TexCalcTotalSize(s, p.maxLevel));
    (void)cube;
    if (!d) return false;
    memset(t, 0, sizeof *t);
    t->data = d, t->fmt = p.format, t->size = s, t->width = p.width, t->height = p.height, t->maxLevel = p.maxLevel;
    return true;
}
static void C3D_TexDelete(C3D_Tex *t) { linearFree(t->data); }
static void *C3D_Tex2DGetImagePtr(C3D_Tex *t, int lv, u32 *sz) {
    (void)sz;
    return (u8 *)t->data + (lv ? C3D_TexCalcTotalSize(t->size, lv - 1) : 0);
}
static void c3d_flush(const void *p, u32 n) {
    const u32 at = (u32)((const u8 *)p - g_heap);
    CHECK(inside(at, n), "a flush, and the writes before it, outside the texture's memory (%X, %u bytes)", at, n);
    if (inside(at, n)) memcpy(g_dram + at, g_heap + at, n);
}
static void c3d_flush_tex(C3D_Tex *t) { c3d_flush(t->data, (u32)C3D_TexCalcTotalSize(t->size, t->maxLevel)); }

/* ---- the renderer's state that the pieces name ------------------------------------------------------------------------ */
u8 *g_vram;
u8 g_vram_dirty[VRAM_SIZE >> 12];
int ta_tri_waits(const PvrFrame *f, u32 t) { (void)f, (void)t; return 1; }
static struct { u32 tex_deferred, tex_fail; } g_st;
static struct { int mips, mipmake, mipmake_ab; } g_cfg = {1, 1, 0};
static void *gd_keep_close(void) { return NULL; }
#include "mipmake_run_types.inc" /* Tex, Batch */
#define TEX_N 400                /* fewer than the textures that come and go here: slots are used again */
static Tex g_tex[TEX_N];
static u32 g_use_counter = 5, g_inflight_use;
static int g_gpu_busy;
static C3D_Tex g_tex_defer[32];
static int g_ndefer, g_shot_req;
static void *g_flight_verts, *g_flight_strips;
static u64 g_c3d_shot_ticks;
static void vert_recycle(void) {}
static void shot_capture(void) {}
#define TEX_HASH 2048
static s16 g_tex_head[TEX_HASH];
u32 g_tex_decodes, g_tex_evictions, g_tex_mip_decodes;
u64 g_tex_mip_texels;
#define DECODE_BYTES (1024u * 512u * 4u)
static u32 *g_decode, g_tex_too_big, g_vram_epoch[VRAM_SIZE >> 12];
#define TCW_TEXT (1u << 24)
#include "mipmake_run_cache.inc" /* the texture cache, tex_make, tex_lod, gpu_idle */

static int g_ssaa, g_top800, g_top_w = 400;
#define RJ_MAX_POLYS 64u
#define MAX_BATCHES 512
#define WIN_TRIS 21845u
typedef struct RjTarget { Batch *batches; u8 *s3d_cls, *pic_memo; } RjTarget;
#define TEXT_DBG_N 4
typedef struct TextDbg { int quad; } TextDbg; /* text windows are left out: no scan-order picture gets levels */
static int text_quad(const PvrFrame *f, u32 pi, TextDbg *d) { (void)f, (void)pi; d->quad = 0; return 0; }
typedef struct RjResult {
    u32 nbatches, pt_ref, pic_flat, pic_dadj, pic_cut, pic_tests, pic_scans, made, text_quads, text_miss, text_ndbg;
    int by_index;
    TaIdxAt idx_at;
    TextDbg text_dbg[TEXT_DBG_N];
    u32 nlayers, layers[PVR_LAYERS_MAX];
} RjResult;
typedef struct RjJob RjJob;
struct RjJob {
    const PvrFrame *f;
    Tex *(*tex_poly)(const RjJob *j, u32 pi);
    u32 frame_w, frame_h;
    int s3d, flat_tsp, tcut, made, text_filter;
    s16 flat_lod, sharp_lod, made_lod;
    RjTarget tgt;
};
static void batch_gpu_state(Batch *b, u32 pt_ref) { b->depth = b->isp >> 29, b->alpha = pt_ref, b->blend = b->tsp >> 26, b->texenv = b->ofs; }
#include "mipmake_run_batch.inc" /* poly_vtx .. window_move, batch_eq, made_lod */
static void post(RjJob *j) {
#include "mipmake_run_post.inc" /* rj_render's lines for made levels */
}

/* the same functions of the PC's copy, under other names */
#define poly_vtx pc_poly_vtx
#define poly_cut_hdr pc_poly_cut_hdr
#define poly_pic pc_poly_pic
#define poly_flat_idx pc_poly_flat_idx
#define poly_made pc_poly_made
#define poly_batch pc_poly_batch
#define window_move pc_window_move
#define g_made pc_made
#define RJ_MAX_BATCHES MAX_BATCHES
#define RJ_WIN_TRIS WIN_TRIS
static u32 mix(u32 h, u32 v) { return (h ^ v) * 16777619u; }
#include "mipmake_run_pc_types.inc" /* RjBatch */
typedef struct RjOut { RjBatch *batches; u32 nb, pt_ref, pic_flat, pic_dadj, pic_cut, pic_tests, pic_scans, made; u8 *memo; int by_index; TaIdxAt idx_at; } RjOut;
static int g_flat_lod, g_flat_tsp, g_tcut, g_sharp_lod, g_made;
#include "mipmake_run_pc.inc"
#undef poly_vtx
#undef poly_cut_hdr
#undef poly_pic
#undef poly_flat_idx
#undef poly_made
#undef poly_batch
#undef window_move
#undef g_made

/* ---- 1: the texture cache and the chip -------------------------------------------------------------------------------- */
static PvrFrame g_frame;
#define NT 260
static struct { u32 tcw, tsp, s, len; int mk; } g_t[NT]; /* the game's textures; mk: drawn on something that is not flat */
typedef struct { u32 at, n, bytes, full; int i; u8 *want; } Read;
static Read g_rd[512];
static int g_nrd;
static u32 g_spent, g_last_evict; /* texels of pictures that got levels in this render; the render of the last clear-out */
/* what the runs went through: a run that never met a case proves nothing about it */
static struct { long reads, shown, made, in_place, moved, budget, floor, list, evict, busy, hidden; } g_met;

static void set_tex(int i, u32 tcw, u32 tsp, int mk) {
    g_t[i].tcw = tcw, g_t[i].tsp = tsp, g_t[i].mk = mk;
    pvr_tex_range(&g_frame, tcw, tsp, &g_t[i].s, &g_t[i].len);
}
static void new_tex(int i) {
    const u32 fmt = rnd() % 8 == 0 ? 5 + (rnd() & 1) : rnd() % 3, vq = rnd() % 4 == 0, mip = rnd() % 6 == 0, scan = rnd() % 5 == 0;
    const u32 most = rnd() % 10 == 0 ? 6 : 5, lw = rnd() % most, lh = rnd() % 3 ? lw : rnd() % most;
    u32 t = (rnd() % 0x600000u) >> 3 | fmt << 27 | vq << 30 | mip << 31;
    if (fmt == 5) t |= (rnd() & 0x37) << 21; /* the palette's number, without the bit that get_tex_body takes for text */
    else if (fmt == 6) t |= (rnd() & 3) << 25;
    else t |= scan << 26;
    set_tex(i, t, lw << 3 | lh, rnd() % 3 != 0);
}
static void write_vram(u32 off, u32 len) {
    for (u32 i = 0; i < len; i++) {
        const u32 o = (off + i) & (VRAM_SIZE - 1);
        g_vram[o] = (u8)rnd();
        g_vram_dirty[o >> 12] = 1;
    }
}

/* One lookup, and what the rules say must come of it. */
static Tex *look(int i) {
    const u32 tcw = g_t[i].tcw, tsp = g_t[i].tsp, n = pvr_made_levels(tcw, tsp);
    Tex *o = NULL;
    for (int k = 0; k < TEX_N && !o; k++)
        if (g_tex[k].valid && g_tex[k].tcw == tcw && g_tex[k].tsp_size == (tsp & 63u)) o = &g_tex[k];
    const Tex was = o ? *o : (Tex){0};
    const int first = o && was.last_used != g_use_counter, busy = o && tex_in_flight(was.last_used), list = g_ndefer;
    const u32 decodes = g_tex_decodes, evictions = g_tex_evictions, off = g_made.put_off, made = g_made.made;
    const u32 full = (8u << (tsp >> 3 & 7)) * (8u << (tsp & 7)), need = (full + pvr_made_texels(8u << (tsp >> 3 & 7), 8u << (tsp & 7), n)) * 2 + RULE_FREE;
    const u32 free0 = linearSpaceFree();
    g_allocs = g_alloc_failed = 0;
    g_low_free = ~0u;
    Tex *const t = get_tex_body(&g_frame, tcw, tsp, 1);
    if (!t) return NULL;
    CHECK(!o || t == o, "texture %d: another slot than the one that holds it", i);
    const int again = g_tex_decodes != decodes, got = g_made.made != made, was_off = g_made.put_off != off;
    PvrMade m = was.made;
    if (again) { /* new contents, or a new slot: no level may stay */
        CHECK(!got && !was_off && !t->made.n && !t->made.want, "texture %d: levels right after a decode", i);
        return t;
    }
    if (!(first && g_cfg.mipmake && pvr_made_due(&m) && n) || g_spent >= RULE_BUDGET) {
        g_met.budget += first && g_cfg.mipmake && n && m.want && !m.n && m.calm > m.wait;
        CHECK(!got && !was_off && !g_allocs && t->tex.data == was.tex.data && t->made.n == was.made.n && g_tex_evictions == evictions,
              "texture %d: touched though no levels are due (%u texels done in this render)", i, g_spent);
        CHECK(g_spent < RULE_BUDGET || !m.want || t->made.want, "texture %d: not asked for any more when the budget was used up", i);
        return t;
    }
    /* due: there is room already, or memory for it, or it is put off */
    if (was.made.room >= n) {
        CHECK(got && !g_allocs && t->tex.data == was.tex.data, "texture %d: memory with room for the levels, and moved or not used", i);
        g_met.in_place++;
    } else {
        const int clear = free0 < need && g_use_counter - g_last_evict > RULE_EVICT;
        CHECK(g_tex_evictions - evictions == (u32)clear, "texture %d: %u clear-outs of old textures, wanted %d (free %uK, needed %uK, the last one %u renders ago)",
              i, g_tex_evictions - evictions, clear, free0 >> 10, need >> 10, g_use_counter - g_last_evict);
        if (clear) g_last_evict = g_use_counter, g_met.evict++;
        if (got) {
            CHECK(g_low_free + 128 > RULE_FREE, "texture %d: %uK left free, 2,048K are never touched", i, g_low_free >> 10);
            CHECK(!busy || list < 16, "texture %d: the list of memory to be freed is for the game's textures from half full on", i);
            CHECK(g_allocs == 1 && t->made.room == n, "texture %d: %d takes of memory, room for %u levels, wanted %u", i, g_allocs, t->made.room, n);
            g_met.moved++, g_met.busy += busy;
        } else {
            const int full_list = busy && list >= 16, shrt = linearSpaceFree() < need;
            CHECK(was_off && (full_list || shrt || g_alloc_failed), "texture %d: due, room for it, and not made", i);
            CHECK(!g_allocs || g_alloc_failed, "texture %d: put off with memory taken", i);
            CHECK(t->tex.data == was.tex.data && !t->made.n && t->made.wait == PVR_MADE_WAIT_MAX, "texture %d: put off and changed", i);
            g_met.list += full_list && !shrt, g_met.floor += shrt;
            return t;
        }
    }
    CHECK(t->made.n == n && !t->tex.maxLevel, "texture %d: %u levels made, wanted %u; citro3d's own number %u", i, t->made.n, n, t->tex.maxLevel);
    g_spent += full;
    g_met.made += got;
    return t;
}

/* A picture is given to the chip: the words it is told, and what it must find at the address */
static void draw(int i, Tex *t, int mk, s32 bias) {
    if (g_nrd == 512) return;
    const u32 tcw = g_t[i].tcw, tsp = g_t[i].tsp, w = (u32)t->w, h = (u32)t->h, bpp = t->tex.fmt == GPU_RGBA8 ? 4 : 2, had = t->made.n;
    const u32 word = tex_lod(t, tsp, bias, mk), n = word >> 16 & 15;
    if (mk) {
        CHECK(word == (had && !g_made_hide ? ((u32)bias & 0x1FFFu) | had << 16 : 0u), "texture %d: level word %08X with %u levels made, bias %d%s", i, word,
              had, (int)bias, g_made_hide ? ", left out" : "");
        CHECK(t->made.want, "texture %d: drawn, and nobody will make its levels", i);
        g_met.hidden += had && g_made_hide;
    } else CHECK(word == pvr_lod_word(tcw >> 31 && g_cfg.mips ? t->tex.maxLevel : 0u, tsp, bias), "texture %d: level word %08X of a flat picture", i, word);
    Read *const r = &g_rd[g_nrd++];
    const u32 own = tcw >> 31; /* the game's own levels are not looked at */
    r->i = i, r->n = own ? 0 : n, r->at = (t->pa3 << 3) - 0x20000000u, r->full = w * h * bpp;
    r->bytes = r->full + pvr_made_texels(w, h, r->n) * bpp;
    r->want = malloc(r->bytes + 8);
    static u32 *dec;
    if (!dec) dec = malloc(DECODE_BYTES);
    CHECK(tex_format(tcw) == t->tex.fmt, "texture %d: in another format", i);
    if (!pvr_tex_decode(&g_frame, tcw, tsp, dec)) memset(dec, 0xFF, w * h * 4);
    tex_upload_img(r->want, (int)w, (int)h, t->tex.fmt, dec);
    if (r->n) {
        CHECK(bpp == 2 && mk && r->n == pvr_made_levels(tcw, tsp), "texture %d: %u levels, it can have %u", i, r->n, pvr_made_levels(tcw, tsp));
        u16 *s = (u16 *)r->want;
        for (u32 lv = 1; lv <= r->n; lv++) {
            u16 *const d = s + (w >> (lv - 1)) * (h >> (lv - 1));
            pvr_made_down(d, s, w >> (lv - 1), h >> (lv - 1), tcw >> 27 & 7u, lv);
            s = d;
        }
        g_met.shown++;
    }
    g_met.reads++;
}
static void chip_reads(void) {
    for (int k = 0; k < g_nrd; k++) {
        Read *const r = &g_rd[k];
        if (!inside(r->at, r->bytes)) CHECK(0, "the chip reads memory that is not texture %d's (%X, %u bytes)", r->i, r->at, r->bytes);
        else if (memcmp(g_dram + r->at, r->want, r->bytes)) {
            u32 o = 0;
            while (g_dram[r->at + o] == r->want[o]) o++;
            CHECK(0, "the chip sees %s of texture %d (byte %u of %u, %u levels)", o < r->full ? "another picture" : "wrong levels", r->i, o, r->bytes, r->n);
        }
        free(r->want);
    }
    g_nrd = 0;
}

/* The bias a polygon with made levels must have on each target: one level where the picture has 240 rows, none where the
 * supersampled target has the Dreamcast's 480; mipmake=2 half of it. In 3D every picture is on a plain eye. */
static s32 rule_bias(int s3d) {
    const s32 full = g_ssaa && !s3d ? 0 : -256;
    return !g_cfg.mips || !g_cfg.mipmake ? 0 : g_cfg.mipmake == 2 ? full / 2 : full;
}

enum { AMPLE, SHORT, VARYING };
static void run_cache(int steps, int memory, int key, int mips, u64 seed) {
    snprintf(g_where, sizeof g_where, "cache, memory %d, mipmake %d, mips %d", memory, key, mips);
    g_rng = 0x2545F4914F6CDD1Dull ^ seed * 0x9E3779B97F4A7C15ull;
    g_cfg.mips = mips, g_cfg.mipmake = key, g_cfg.mipmake_ab = 0;
    const u32 made0 = g_made.made;
    static int burst[120];
    for (int i = 0; i < NT; i++) new_tex(i);
    for (int step = 0; step < steps && !g_fails; step++) {
        g_cap = memory == AMPLE ? HEAP : memory == SHORT ? (2u << 20) + (rnd() % 24) * (256u << 10) : (1u << 20) + rnd() % (3u << 20);
        if (memory != AMPLE && rnd() % 16 == 0) g_cap = (700u << 10) + rnd() % (4u << 20);
        if (step % 500 == 0) g_ssaa = rnd() & 1, g_top800 = rnd() & 1, g_top_w = rnd() & 1 ? 400 : 320;
        /* the game: a few writes, one animated texture, a new texture, now and then a level */
        for (int k = rnd() % 4; k > 0; k--) { const int i = rnd() % NT; write_vram(g_t[i].s + rnd() % g_t[i].len, 1 + rnd() % 64); }
        if (rnd() & 1) { const int i = step / 200 % 7; write_vram(g_t[i].s + rnd() % g_t[i].len, 16); }
        if (rnd() % 12 == 0) new_tex(rnd() % NT);
        if (rnd() % 300 == 0) for (int i = 0; i < NT; i++) if (rnd() & 1) new_tex(i);
        const int b = step % 400;
        if (b == 100 || b == 300) /* 120 small ones or 40 large ones that all ask at once */
            for (int i = 0; i < 120; i++)
                set_tex(burst[i] = 100 + i, (rnd() % 0x600000u) >> 3 | (rnd() % 3) << 27, b == 100 ? 1u << 3 | 1u : (4u + i % 2) << 3 | 4u, 1);
        /* the render: its lookups, while the chip may still draw the picture before */
        vram_epochs_update();
        g_use_counter++;
        RjJob j = {.frame_w = 640, .frame_h = 480, .s3d = rnd() & 1};
        post(&j);
        g_spent = 0;
        CHECK(!j.made == !(key && mips) && (!j.made || j.made_lod == rule_bias(j.s3d)), "made levels %d with bias %d, wanted %d (ssaa %d, 3D %d)", j.made,
              j.made_lod, (int)rule_bias(j.s3d), g_ssaa, j.s3d);
        static struct { int i, mk; Tex *t; } use[128];
        int nu = 0;
        const int base = (step / 120 * 37) % NT, many = b >= 100 && b < 104 ? 120 : b >= 300 && b < 312 ? 40 : 0;
        for (int k = 0; k < (many ? many : 90); k++) {
            const int i = many ? burst[k] : rnd() % 10 ? (base + (int)(rnd() % 70)) % NT : (int)(rnd() % NT);
            Tex *const t = look(i);
            CHECK(g_ndefer < 32, "the model: the list of old memory is full, and then the renderer writes over a texture in use (an older rule)");
            if (!t) continue;
            use[nu].i = i, use[nu].t = t, use[nu++].mk = j.made && g_t[i].mk && (many || rnd() % 8) && pvr_made_levels(g_t[i].tcw, g_t[i].tsp);
        }
        if (!many && rnd() % 9 == 0) continue; /* never shown: the next render comes first */
        /* the present: the chip is done with the last picture, then it gets this one */
        chip_reads();
        gpu_idle();
        g_made_hide = !many && rnd() % 16 == 0;
        for (int k = 0; k < nu; k++) {
            CHECK(use[k].t->valid, "texture %d of this picture was thrown away", use[k].i);
            if (use[k].t->valid) draw(use[k].i, use[k].t, use[k].mk, use[k].mk ? j.made_lod : -256);
        }
        g_made_hide = 0;
        g_inflight_use = g_use_counter;
        g_gpu_busy = 1;
    }
    chip_reads();
    CHECK((g_made.made != made0) == (key && mips), "levels made for %u textures", g_made.made - made0);
    for (int i = 0; i < TEX_N; i++) { /* the next run starts with an empty cache */
        if (g_tex[i].valid) C3D_TexDelete(&g_tex[i].tex), pvr_texv_drop(&g_tex[i].v);
        memset(&g_tex[i], 0, sizeof g_tex[i]);
    }
    memset(g_tex_head, 0xFF, sizeof g_tex_head);
    gpu_idle();
    CHECK(!g_used && !g_nblk, "%u bytes in %d blocks were never freed", g_used, g_nblk);
}

/* ---- 2: the bias ------------------------------------------------------------------------------------------------------ */
static void check_bias(void) {
    for (int k = 0; k < 1 << 7; k++) {
        g_ssaa = k & 1, g_top800 = k >> 1 & 1, g_top_w = k >> 2 & 1 ? 320 : 400;
        g_cfg.mips = k >> 3 & 1, g_cfg.mipmake = (k >> 4 & 3) % 3;
        for (int sharp = 0; sharp >= -256; sharp -= 64) { /* config texsharp asks for more: its bias */
            RjJob j = {.frame_w = 640, .frame_h = 480, .s3d = k >> 6 & 1, .sharp_lod = (s16)sharp};
            snprintf(g_where, sizeof g_where, "bias, ssaa %d, top800 %d, 3D %d, mips %d, mipmake %d, sharp %d", g_ssaa, g_top800, j.s3d, g_cfg.mips, g_cfg.mipmake, sharp);
            g_made_left = -5;
            post(&j);
            const s32 want = rule_bias(j.s3d);
            CHECK(!j.made == !(g_cfg.mips && g_cfg.mipmake), "asked for: %d", j.made);
            if (j.made) CHECK(j.made_lod == (want < sharp ? want : sharp), "%d, wanted %d", j.made_lod, (int)(want < sharp ? want : sharp));
            CHECK(g_made_left == (int)RULE_BUDGET, "the post gives the render %d texels", g_made_left);
        }
    }
    g_cfg.mips = 1;
}

/* ---- 3: the batches --------------------------------------------------------------------------------------------------- */
#define NP 48
static PvrPoly g_p[NP];
static PvrVert g_v[NP * 4 * 3];
static u32 g_tri_poly[NP * 4], g_order[NP * 4];
static u8 g_flat[NP]; /* every corner at one depth */
static Tex g_some_tex;
static Tex *some_tex(const RjJob *j, u32 pi) { (void)j, (void)pi; return &g_some_tex; }
typedef struct { u32 tsp; s16 lod; u8 cut, mk; } Start; /* what a polygon's start asked for */

/* the opaque strips of a frame drawn by index (core/video/ta.h "stripidx"): the arena, the records, the lengths */
static u32 g_arena[NP * 4 * 5 * 8], g_len[NP * 4 * 2];
static TaStripRec g_rec[NP * 4];
static TaFrameStrips g_strips;
/* n triangles from slot t on go there as one strip, whose vertex `off` alone lies at z1, and their corners in verts are
 * anything: nobody made them. */
static void forge_strip(u32 t, u32 n, f32 z, u32 off, f32 z1, int fresh) {
    static u32 nl, end; /* the end of the lengths; the slot after the last strip */
    if (!g_strips.nr) nl = 0;
    if (!g_strips.nr || end != t) g_rec[g_strips.nr++] = (TaStripRec){.tri0 = t, .w = g_arena + g_strips.nv * 8, .l = g_len + nl};
    for (int two = rnd() % 8 == 0; two >= 0; two--) { /* before it one of two vertices, which make no triangle, somewhere else */
        const u32 nv = two ? 2 : n + 2;
        for (u32 k = 0; k < nv; k++) {
            u32 *const w = g_arena + (g_strips.nv + k) * 8;
            for (int i = 0; i < 8; i++) w[i] = rnd();
            w[3] = two ? rnd() : f2u(k == off ? z1 : z);
        }
        g_strips.nv += nv;
        g_len[nl++] = nv;
    }
    g_strips.lend = g_len + nl;
    end = t + n;
    for (u32 k = 0; k < n * 3; k++) g_v[t * 3 + k].z = fresh ? 0.0f : u2f(rnd());
}
/* the place in the arena of ta_idx_loop at slot tr: the strip that starts there, or the next one */
static TaIdxAt idx_place(u32 tr) {
    TaIdxAt a = {&g_strips, g_rec, NULL, 0, 0xFFFFFFFFu};
    for (u32 i = 0; i < g_strips.nr; i++) {
        a = (TaIdxAt){&g_strips, &g_rec[i], g_rec[i].l, (u32)(g_rec[i].w - g_arena) / 8, g_rec[i].tri0};
        for (const u32 *const le = i + 1 < g_strips.nr ? g_rec[i + 1].l : g_strips.lend; a.l < le; a.t += *a.l - 2, a.v += *a.l++)
            if (a.t >= tr) return a;
    }
    a.rec = g_rec + g_strips.nr, a.t = 0xFFFFFFFFu;
    return a;
}

static u32 pick(const u32 *a, u32 n) { return a[rnd() % n]; }
static void forge_frame(PvrFrame *f, int by_index) {
    const int fresh = rnd() & 1; /* the memory of corners that were never made: all alike, or anything */
    static const u32 isp[] = {7u << 29 | 1u << 25, 4u << 29 | 1u << 25, 4u << 29 | 1u << 25 | 1u << 24, 4u << 29};
    static const u32 tcw[] = {0x00012340u, 0x08012340u, 0x10012340u, 0x18012340u, 0x28012340u, 0x04012340u, 0x44012340u, 0x80012340u, 0x88012340u, 0xC8012340u};
    static const u32 tsp[] = {0x949004D2u, 0x949004D2u, 0x94900492u, 0x949004C0u, 0x25000912u, 0x948804D2u, 0x949024DBu,
                                0x249004D2u, 0x849004D2u, 0x8C9004D2u}; /* light added, by its alpha or not, and by its colour */
    static const u32 pcw[] = {0x8000000Au, 0x80000008u, 0x828C002Cu, 0x8200001Cu};
    static const u8 lists[] = {PVR_LIST_OPAQUE, PVR_LIST_TRANS, PVR_LIST_TRANS, PVR_LIST_PUNCH};
    u32 nt = 0;
    g_strips = (TaFrameStrips){.v = g_arena, .r = g_rec, .lend = g_len};
    for (u32 p = 0; p < NP; p++) {
        if (p && rnd() % 3 == 0) g_p[p] = g_p[p - 1]; /* the same words as the one before, perhaps at another depth */
        else g_p[p] = (PvrPoly){.pcw = pick(pcw, 4), .isp = pick(isp, 4), .tsp = pick(tsp, 10), .tcw = pick(tcw, 10), .list = lists[rnd() % 4]};
        const u32 n = 1 + rnd() % 4, kind = rnd() % 3, solid = rnd() & 1; /* kind 0: flat; 1: the first triangle tilted; 2: the last one alone off */
        const float z = rnd() & 1 ? 0.8333f : 0.0125f;
        g_flat[p] = kind == 0 || (kind == 2 && n == 1);
        for (u32 t = 0; t < n; t++, nt++) {
            g_tri_poly[nt] = p;
            for (int k = 0; k < 3; k++) {
                PvrVert *const v = &g_v[nt * 3 + k];
                *v = (PvrVert){.z = z, .col = solid ? 0xFF808080u : 0x80808080u};
                if (kind == 1 && t == 0 && k == 2) v->z = z * 1.5f;
                if (kind == 2 && n > 1 && t == n - 1) v->z = z * 1.25f;
            }
        }
        if (by_index && g_p[p].list == PVR_LIST_OPAQUE) /* in strips, some of them; the rest had no room and is in verts */
            for (u32 t = 0, m; t < n; t += m) {
                m = 1 + rnd() % (n - t);
                if (rnd() % 5 == 0) continue;
                const int first = kind == 1 && t == 0, last = kind == 2 && n > 1 && t + m == n;
                forge_strip(nt - n + t, m, z, first ? 2 : last ? m + 1 : ~0u, first ? z * 1.5f : z * 1.25f, fresh);
            }
    }
    memset(f, 0, sizeof *f);
    f->polys = g_p, f->verts = g_v, f->tri_poly = g_tri_poly, f->order = g_order, f->ntris = nt;
    u32 k = 0;
    static const u8 turn[] = {PVR_LIST_OPAQUE, PVR_LIST_PUNCH, PVR_LIST_TRANS};
    for (int l = 0; l < 3; l++) {
        const u32 from = k;
        for (u32 t = 0; t < nt; t++) if (g_p[g_tri_poly[t]].list == turn[l]) g_order[k++] = t;
        if (turn[l] == PVR_LIST_TRANS) /* sorted by depth: a polygon comes back between others */
            for (u32 i = k; i > from + 1 && rnd() % 4; i--) { const u32 a = from + rnd() % (i - from), s = g_order[a]; g_order[a] = g_order[i - 1]; g_order[i - 1] = s; }
    }
}
/* the batch loop of rj_build and of its copy: only the starts of polygons and the moves of the window */
static u32 build_c3d(RjJob *j, RjResult *r, Start *st) {
    static Batch batches[MAX_BATCHES];
    static u8 memo[RJ_MAX_POLYS];
    memset(batches, 0xCC, sizeof batches);
    memset(memo, 0, sizeof memo);
    j->tgt = (RjTarget){batches, NULL, memo};
    TexMemo tm = {NULL, 0, 0, 0};
    Batch *b = NULL;
    u32 n = 0, base = 0, cur = ~0u, ns = 0;
    for (u32 i = 0; i < j->f->ntris; i++, n += 3) {
        const u32 tr = g_order[i], pi = g_tri_poly[tr];
        if (pi != cur) {
            Batch *const was = b;
            const Batch prev = b ? *b : (Batch){0};
            cur = pi;
            if (r->by_index) r->idx_at = idx_place(tr);
            b = poly_batch(j, r, pi, tr, b, n, base, &tm);
            if (!b) return ns;
            if (b != was) n = b->first;
            st[ns] = (Start){b->tsp, b->flat_lod, b->cut, b->mk};
            const PvrPoly *const p = &g_p[pi];
            if (j->made && r->by_index && p->list == PVR_LIST_OPAQUE) /* the loop asks again where the rest lies elsewhere */
                for (u32 t = tr + 1; t < j->f->ntris && g_tri_poly[t] == pi; t++) {
                    r->idx_at = idx_place(t);
                    CHECK(poly_made(j, r, p, pi, t) == b->mk, "polygon %u: another answer at its triangle %u", pi, t - tr);
                }
            if (b == was) CHECK(prev.isp == p->isp && prev.tcw == p->tcw && prev.list == p->list, "a polygon joined a batch with other words");
            else if (was) CHECK(ns && (prev.isp != p->isp || prev.tcw != p->tcw || prev.list != p->list || memcmp(&st[ns], &st[ns - 1], sizeof *st)),
                                "a batch was split where nothing changes");
            ns++;
        }
        if (i % 37 == 36) { b = window_move(j, r, b, tr, n, &base); n = b->first; }
    }
    if (b) b->count = n - b->first;
    return ns;
}
static void build_pc(const PvrFrame *f, RjOut *o) {
    static RjBatch batches[MAX_BATCHES];
    static u8 memo[RJ_MAX_POLYS];
    memset(memo, 0, sizeof memo);
    o->batches = batches, o->memo = memo;
    RjBatch *b = NULL;
    u32 n = 0, base = 0, cur = ~0u;
    for (u32 i = 0; i < f->ntris; i++, n += 3) {
        const u32 tr = g_order[i], pi = g_tri_poly[tr];
        if (pi != cur) {
            RjBatch *const was = b;
            cur = pi;
            if (o->by_index) o->idx_at = idx_place(tr);
            b = pc_poly_batch(o, f, pi, tr, &g_some_tex, b, n, base);
            if (!b) return;
            if (b != was) n = b->first;
        }
        if (i % 37 == 36) { b = pc_window_move(o, b, tr, n, &base); n = b->first; }
    }
    if (b) b->count = n - b->first;
}
static long g_asking, g_flat_kept, g_light_kept, g_both, g_by_index[2]; /* opaque polygons drawn by index: flat ones, those that ask */
/* Does the chip weigh the texture's colour with the texture's own alpha, as the levels do? */
static int weighed(const PvrPoly *p) {
    if ((p->tcw >> 27 & 7) == 1) return 1; /* 565: no alpha */
    const u32 src = p->tsp >> 29, dst = p->tsp >> 26 & 7, no_alpha = p->tsp >> 19 & 1;
    switch (p->list) {
    case PVR_LIST_TRANS: return !no_alpha && src == 4 && dst != 2 && dst != 3; /* 4: the source's alpha; 2, 3: its colour */
    case PVR_LIST_PUNCH: return !no_alpha;
    default: return 0;
    }
}
static void check_batches(int frames) {
    static PvrFrame f;
    for (int fr = 0; fr < frames && !g_fails; fr++) {
        const int by_index = rnd() % 3 == 0, flat = rnd() % 4 ? -256 : 0, tcut = rnd() & 1, tsp = rnd() % 4 != 0;
        const s16 sharp = (s16)(-64 * (int)(rnd() % 5));
        snprintf(g_where, sizeof g_where, "batches of frame %d (by index %d, flat %d, sharp %d, cut-outs %d)", fr, by_index, flat, sharp, tcut);
        g_ssaa = 0, g_top800 = rnd() & 1, g_top_w = 400; /* the PC's copy works for a target of 240 rows */
        g_cfg.mips = 1, g_cfg.mipmake = 1 + rnd() % 2;
        forge_frame(&f, by_index);
        static Start on[NP * 4], off[NP * 4];
        RjJob j = {.f = &f, .tex_poly = some_tex, .frame_w = 640, .frame_h = 480, .flat_tsp = tsp, .tcut = tcut, .flat_lod = (s16)flat, .sharp_lod = sharp};
        post(&j);
        RjResult r = {.by_index = by_index, .pt_ref = 0x80}, r0 = r;
        const u32 ns = build_c3d(&j, &r, on);
        const int key = g_cfg.mipmake;
        const Batch *const c = j.tgt.batches;
        RjOut o = {.by_index = by_index, .pt_ref = 0x80};
        g_flat_lod = flat, g_flat_tsp = tsp, g_tcut = tcut, g_sharp_lod = sharp, pc_made = key;
        build_pc(&f, &o);
        CHECK(o.nb == r.nbatches && o.made == r.made && o.pic_flat == r.pic_flat && o.pic_dadj == r.pic_dadj && o.pic_cut == r.pic_cut &&
              o.pic_scans == r.pic_scans, "the PC's copy: %u batches, %u asking for levels, %u flat; the renderer: %u, %u, %u", o.nb, o.made, o.pic_flat, r.nbatches,
              r.made, r.pic_flat);
        u32 asking = 0;
        for (u32 k = 0; k < r.nbatches && k < o.nb; k++) {
            const RjBatch *const p = &o.batches[k];
            CHECK(c[k].first == p->first && c[k].count == p->count && c[k].base == p->base && c[k].isp == p->isp && c[k].tsp == p->tsp && c[k].tcw == p->tcw &&
                  c[k].list == p->list && c[k].cut == p->cut && c[k].mk == p->mk && c[k].flat_lod == p->flat_lod && c[k].ofs == p->ofs,
                  "batch %u of the PC's copy differs: levels %d, bias %d, words %08X %08X; the renderer's %d, %d, %08X %08X", k, p->mk, p->flat_lod, p->tsp,
                  p->tcw, c[k].mk, c[k].flat_lod, c[k].tsp, c[k].tcw);
            asking += c[k].mk;
        }
        /* the same frame without made levels, and the rule in plain words */
        const s32 bias = rule_bias(0) < sharp ? rule_bias(0) : sharp;
        g_cfg.mipmake = 0;
        post(&j);
        const u32 n0 = build_c3d(&j, &r0, off);
        CHECK(n0 == ns && !r0.made, "without the key: %u starts for %u, %u batches ask for levels", n0, ns, r0.made);
        u32 cur = ~0u, k = 0;
        for (u32 i = 0; i < f.ntris && k < ns; i++) {
            const u32 pi = g_tri_poly[g_order[i]];
            if (pi == cur) continue;
            cur = pi;
            const PvrPoly *const p = &g_p[pi];
            const int could = (p->isp >> 25 & 1) && pvr_made_levels(p->tcw, p->tsp) && !g_flat[pi];
            const int want = could && weighed(p);
            CHECK(on[k].mk == want, "polygon %u asks for levels: %d, wanted %d (list %u, words %08X %08X, flat %d)", pi, on[k].mk, want, p->list, p->tsp, p->tcw,
                  g_flat[pi]);
            CHECK(!off[k].mk && on[k].tsp == off[k].tsp && on[k].cut == off[k].cut, "polygon %u: other words than without the key", pi);
            CHECK(on[k].lod == (want ? bias : off[k].lod), "polygon %u: bias %d, wanted %d", pi, on[k].lod, want ? (int)bias : off[k].lod);
            g_asking += want, g_flat_kept += !want && g_flat[pi], g_light_kept += could && !want;
            if (by_index && p->list == PVR_LIST_OPAQUE && (p->isp >> 25 & 1) && pvr_made_levels(p->tcw, p->tsp) && weighed(p)) g_by_index[want]++;
            for (u32 q = 0; q < NP && want; q++) /* the same texture both ways in one picture */
                g_both += g_p[q].tcw == p->tcw && !((g_p[q].tsp ^ p->tsp) & 63u) && (g_p[q].isp >> 25 & 1) && !weighed(&g_p[q]);
            k++;
        }
        CHECK(!r.made == !asking, "%u batches ask for levels, %u counted", asking, r.made);
    }
    g_cfg.mipmake = 1;
}

/* ---- 4: a batch against its shadow ------------------------------------------------------------------------------------ */
static void check_equal(void) {
    static const struct { const char *name; u32 at, size; } k_member[] = {
#define MEMBER(m) {#m, (u32)offsetof(Batch, m), (u32)sizeof(((Batch *)0)->m)},
#include "mipmake_run_members.inc" /* every member of Batch, by the script */
#undef MEMBER
    };
    static const struct { const char *name; u32 at, size; } k_pc[] = {
#define MEMBER(m) {#m, (u32)offsetof(RjBatch, m), (u32)sizeof(((RjBatch *)0)->m)},
#include "mipmake_run_pc_members.inc"
#undef MEMBER
    };
    snprintf(g_where, sizeof g_where, "the shadow");
    for (int turn = 0; turn < 64; turn++) {
        Batch a, b;
        for (u32 i = 0; i < sizeof a; i++) ((u8 *)&a)[i] = (u8)rnd();
        b = a;
        CHECK(batch_eq(&a, &b), "a batch differs from itself");
        for (u32 m = 0; m < sizeof k_member / sizeof k_member[0]; m++) {
            if (!strcmp(k_member[m].name, "src")) continue; /* stale but in a frame drawn by index: rj_verify_compare asks for it there */
            b = a;
            ((u8 *)&b)[k_member[m].at + rnd() % k_member[m].size] ^= (u8)(1u << (rnd() & 7));
            CHECK(!batch_eq(&a, &b), "two batches that differ in %s pass as equal", k_member[m].name);
        }
        RjBatch p[2], q[2];
        for (u32 i = 0; i < sizeof p; i++) ((u8 *)p)[i] = (u8)rnd();
        memcpy(q, p, sizeof q);
        CHECK(same_batches(p, q, 2), "the PC's copy: a batch differs from itself");
        for (u32 m = 0; m < sizeof k_pc / sizeof k_pc[0]; m++) {
            memcpy(q, p, sizeof q);
            ((u8 *)&q[1])[k_pc[m].at + rnd() % k_pc[m].size] ^= (u8)(1u << (rnd() & 7));
            CHECK(!same_batches(p, q, 2), "the PC's copy: two batches that differ in %s pass as equal", k_pc[m].name);
        }
    }
}

/* ---- 5: mipmake_ab ---------------------------------------------------------------------------------------------------- */
static void check_ab(void) {
    static const int every[] = {0, 1, 2, 3, 7, 60};
    static Tex t;
    t.made.n = 3;
    g_cfg.mips = g_cfg.mipmake = 1;
    for (int e = 0; e < 6; e++) {
        const int ab = g_cfg.mipmake_ab = every[e];
        u32 want[2] = {0, 0}, lines = 0;
        int in_row = 0, last = -1, busy = 0, side = -1; /* side: of the picture on the chip, 0 with, 1 without, -1 neither */
        float ms = 0;
        g_made_ab = (__typeof__(g_made_ab)){0};
        snprintf(g_where, sizeof g_where, "mipmake_ab=%d", ab);
        for (int i = 0; i < 4000; i++) {
            const int kind = (int)(rnd() % 10); /* 0: the framebuffer view, 1: the bottom screen alone, else a picture */
            if (busy) { /* gpu_time_sample, at the frame's begin */
                made_ab_sample(ms);
                if (side >= 0) want[side]++;
            }
            busy = 1;
            if (kind == 1) {
#include "mipmake_run_ab_bottom.inc"
                ms = 1.0f, side = -1;
            } else {
                const int use_fb = kind == 0;
#include "mipmake_run_ab_hide.inc"
                const int shown = tex_lod(&t, 0x400u, -256, 1) != 0;
                ms = use_fb ? 3.0f : shown ? 10.0f : 20.0f;
#include "mipmake_run_ab_side.inc"
                side = use_fb || !ab ? -1 : !shown;
                if (use_fb) CHECK(shown, "the framebuffer view counts as a picture without levels");
                else if (!ab) CHECK(shown, "the levels are left out and nobody measures");
                else {
                    CHECK(last < 0 || (shown == last) == (in_row < ab), "after %d pictures in a row: levels %d, before %d", in_row, shown, last);
                    in_row = shown == last ? in_row + 1 : 1;
                    last = shown;
                }
            }
            if (rnd() % 40 == 0) { /* the log's second */
                g_line[0] = 0;
                pvr_c3d_made_line(1234);
                unsigned long long fr = 0;
                unsigned long n[2] = {0, 0};
                double got[2] = {0, 0};
                const int k = sscanf(g_line, "c3d: frame %llu mipmake_ab: with %lu pictures gpu %lf ms, without %lu gpu %lf ms", &fr, &n[0], &got[0], &n[1], &got[1]);
                if (!(want[0] | want[1])) CHECK(!g_line[0], "a line though nothing was measured: %s", g_line);
                else {
                    CHECK(k == 5 && fr == 1234 && n[0] == want[0] && n[1] == want[1], "%u pictures with and %u without levels; the line: %s", want[0], want[1], g_line);
                    CHECK(fabs(got[0] - (want[0] ? 10.0 : 0.0)) < 0.01 && fabs(got[1] - (want[1] ? 20.0 : 0.0)) < 0.01,
                          "10 ms with, 20 ms without levels; the line: %s", g_line);
                    lines++;
                }
                want[0] = want[1] = 0;
            }
        }
        CHECK(!lines == !ab, "%u lines", lines);
    }
    g_cfg.mipmake_ab = g_made_hide = 0;
    /* the other line of a second: what was made, put off and rewritten since the last one */
    snprintf(g_where, sizeof g_where, "the log's line");
    g_made = (__typeof__(g_made)){0};
    pvr_c3d_made_line(1);
    for (int i = 0; i < 200; i++) {
        const u32 a = rnd() % 3, b = rnd() % 3, c = rnd() % 3, ms = rnd() % 50;
        g_made.made += a, g_made.put_off += b, g_made.changed += c, g_made.ticks += ms * 1000u;
        g_line[0] = 0;
        pvr_c3d_made_line(77);
        unsigned long long fr = 0;
        unsigned long n[3] = {0, 0, 0};
        double got = 0;
        const int k = sscanf(g_line, "c3d: frame %llu mipmake: levels made for %lu textures in %lf ms, %lu put off (memory), %lu rewritten", &fr, &n[0], &got, &n[1], &n[2]);
        if (!(a | b | c)) CHECK(!g_line[0], "a line though nothing happened: %s", g_line);
        else CHECK(k == 5 && n[0] == a && n[1] == b && n[2] == c && fabs(got - ms) < 0.01, "%u made, %u put off, %u rewritten in %u ms: %s", a, b, c, ms, g_line);
    }
}

/* ---- 6: the keys ------------------------------------------------------------------------------------------------------ */
static int g_unknown;
static void cfg_unknown(const char *k, const char *v) { (void)k, (void)v; g_unknown++; }
static void key(const char *k, const char *v) {
    const int x = atoi(v);
    if (!k[0]) {}
#include "mipmake_run_keys.inc"
    else CHECK(0, "%s is no key", k);
}
static void check_keys(void) {
    static const struct { const char *v; int make, ab; } k_v[] = {{"0", 0, 0}, {"1", 1, 1}, {"2", 2, 2}, {"3", -1, 3}, {"60", -1, 60}, {"9999", -1, 9999},
                                                                 {"10000", -1, -1}, {"-1", -1, -1}, {"on", -1, -1}, {"1x", -1, 1}, {"", -1, -1}};
    for (u32 i = 0; i < sizeof k_v / sizeof k_v[0]; i++)
        for (int which = 0; which < 2; which++) {
            snprintf(g_where, sizeof g_where, "%s=%s", which ? "mipmake_ab" : "mipmake", k_v[i].v);
            const int want = which ? k_v[i].ab : k_v[i].make;
            g_cfg.mipmake = g_cfg.mipmake_ab = 77, g_unknown = 0;
            key(which ? "mipmake_ab" : "mipmake", k_v[i].v);
            const int got = which ? g_cfg.mipmake_ab : g_cfg.mipmake, other = which ? g_cfg.mipmake : g_cfg.mipmake_ab;
            CHECK(other == 77, "the other key becomes %d", other);
            CHECK(want < 0 ? got == 77 && g_unknown == 1 : got == want && !g_unknown, "%d (said to be unknown %d times), wanted %d", got, g_unknown, want);
        }
    g_cfg.mipmake = 1, g_cfg.mipmake_ab = 0;
}

int main(int argc, char **argv) {
    const int steps = argc > 1 ? atoi(argv[1]) : 6000;
    g_heap = malloc(HEAP), g_dram = malloc(HEAP), g_vram = malloc(VRAM_SIZE + 4), g_decode = malloc(DECODE_BYTES);
    if (!g_heap || !g_dram || !g_vram || !g_decode) return puts("FAIL: no memory"), 1;
    for (u32 i = 0; i < VRAM_SIZE; i++) g_vram[i] = (u8)rnd();
    for (u32 i = 0; i < 1024; i++) PVR_REG(&g_frame, 0x005F9000u + i * 4) = rnd(); /* the palettes */
    PVR_REG(&g_frame, 0x005F80E4u) = 8;
    memset(g_tex_head, 0xFF, sizeof g_tex_head);
    check_keys();
    check_bias();
    check_equal();
    check_ab();
    g_made = (__typeof__(g_made)){0};
    if (!g_fails) check_batches(3000);
    for (int m = AMPLE; m <= VARYING && !g_fails; m++)
        for (int key = 1; key <= 2 && !g_fails; key++) run_cache(steps, m, key, 1, (u64)(m * 2 + key));
    if (!g_fails) run_cache(steps / 6, SHORT, 0, 1, 11);
    if (!g_fails) run_cache(steps / 6, SHORT, 1, 0, 12);
    if (!g_fails) { /* every case was met, or the run says nothing about it */
        snprintf(g_where, sizeof g_where, "the cases met");
        CHECK(g_met.shown > 1000 && g_met.moved > 100 && g_met.in_place > 10 && g_met.busy > 10 && g_met.budget > 10 && g_met.floor > 10 && g_met.list > 10 &&
              g_met.evict > 2 && g_met.hidden > 10 && g_asking > 1000 && g_flat_kept > 1000 && g_light_kept > 1000 && g_both > 1000 && g_by_index[0] > 200 && g_by_index[1] > 200,
              "levels shown %ld, memory moved %ld, room kept %ld, while the chip read %ld, budget used up %ld, too little memory %ld, list full %ld, clear-outs %ld,"
              " left out %ld; polygons asking %ld, flat %ld, with light that is not weighed %ld, one texture both ways %ld", g_met.shown, g_met.moved,
              g_met.in_place, g_met.busy, g_met.budget, g_met.floor, g_met.list, g_met.evict, g_met.hidden, g_asking, g_flat_kept, g_light_kept, g_both);
    }
    printf("mipmake_run: %ld checks, %d failed: the chip read %ld textures, %ld of them with made levels, made %ld times (%ld in new memory, %ld of those while it "
           "read the old one, %ld with room already), put off %ld times for memory and %ld for the list, %ld clear-outs, budget used up for %ld lookups\n", g_n,
           g_fails, g_met.reads, g_met.shown, g_met.made, g_met.moved, g_met.busy, g_met.in_place, g_met.floor, g_met.list, g_met.evict, g_met.budget);
    return g_fails != 0;
}

/* The early depth probe (the hardware test only; config earlydepth, earlydepth_grab; docs/CONSOLE_TESTING.md "The early
 * depth probe"). Part of pvr_c3d.c, included there after the wait for the chip.
 *
 * The question. The chip can drop a dot that lies behind what is drawn already before it reads the texture and works out
 * the colour ("early depth test", GPUREG_EARLYDEPTH_*). The game's pictures paint many dots that nothing shows in the end.
 * Does the chip then draw the same picture, and how much sooner is it done? Other projects lost whole tiles of their
 * pictures with it, no document says how it works inside, and an emulator does not have it: only a console can answer.
 *
 * The pictures. earlydepth_grab=FIELD,FIELD,... writes the pictures drawn from those fields on, as the chip got them
 * (batches, vertices, indices, textures, the numbers of the vertex program), to earlydepth_pics.bin on the SD card. They are
 * made from the game: the file never leaves the card and the PC of the one who made it (git ignores every .bin file).
 *
 * The run. earlydepth=1 draws every picture of that file once the run is over: after its last checkpoint and with its log
 * on the card. Each is drawn by the renderer's own code into its own target (it shows on the top screen), four times with
 * the early test off and on in turn, then four times with the solid batches near things first, off and on in turn; after
 * each the chip copies colour and depth out and every dot is compared. A few made-up pictures come first: they say which
 * shapes of near things the chip gets wrong, if any, and what it saves at best.
 *
 * The answer. The log's last lines of the probe are the rule and the verdict by it (earlydepth_rule.h ed_verdict).
 *
 * Nothing here may cost the run its log, or the player his console: before each picture a line is on the card (ed_next), so
 * that a console that freezes for good names it; a list that is not done after GPU_WAIT_KICK_MS ends the probe, and from
 * there to the message on the bottom screen (main.c) nothing waits for the chip; and a note on the card keeps a start after
 * a frozen one from trying again. earlydepth=3 is the drill for that: one list counts as not ended; with 4 the chip also
 * counts as stopped for good. */
#include <stdarg.h>
#include <unistd.h>

#include "earlydepth_rule.h"

#define ED_PICS DATA_DIR "/earlydepth_pics.bin"
#define ED_NOTE DATA_DIR "/earlydepth_note.txt"
#define ED_MAGIC 0x31504445u /* "EDP1" */
#define ED_ROUNDS 4
#define ED_SAMPLES 24u /* dots that differ whose owner is looked up */
/* earlydepth=3, 4: this list counts as not ended: the last one of the file's first picture (before it: the patch, the
 * made-up pictures; every picture off and on, the file's ones in two orders) */
#define ED_DRILL_AT (1u + (ED_MADE + 2u) * 2u * ED_ROUNDS)

/* earlydepth_pics.bin: one picture after another, each: EdHead, EdBatch[nb], EdTex[nt], the vertices, the indices (padded
 * to 4 bytes), each texture's texels. tools/research/earlydepth_pics.py lists, picks and names them. */
typedef struct EdHead {
    u32 magic, bytes; /* bytes: the whole picture's */
    u32 field, nb, nv, nidx, nt, top800;
    f32 xform[4], dens;
    u32 fogc;
    char name[32];
    PvrVert bg[6];
    f32 fogt[65][4];
} EdHead;
typedef struct EdBatch {
    u32 first, count, isp, tsp, tcw, list, cut, tex /* 0 none, else its number + 1 */, ofs, base, depth, alpha, blend, texenv;
    s32 flat_lod;
} EdBatch;
typedef struct EdTex { u32 w, h, fmt, levels, border, bytes; } EdTex;
_Static_assert(sizeof(EdHead) == 1296 && sizeof(EdBatch) == 60 && sizeof(EdTex) == 24, "tools/research/earlydepth_pics.py");

/* ---- the pictures written ---- */

static int ed_put(FILE *f, const void *p, u32 n) { return fwrite(p, 1, n, f) == n; }

/* present_draw, a render just drawn from the game's buffers: written when earlydepth_grab names a field up to this one */
static void ed_grab(void) {
    static u32 next;
    if (next >= (u32)g_cfg.earlydepth_ngrab || g_hw_frame < g_cfg.earlydepth_field[next]) return;
    /* a picture of another kind (in 3D, drawn by index, supersampled, the background alone): the next one, then */
    if (g_s3d_eye || g_s3d_nsplit || g_frame_strips || g_ssaa || g_nbatches < 2u) return;
    static u16 slot[TEX_N];
    static u16 of[TEX_N];
    const GpuBufs *const gb = g_gb[g_build];
    EdHead h;
    memset(&h, 0, sizeof h);
    memset(of, 0, sizeof of);
    u32 may = 0, cut = 0, see = 0, texels = 0;
    for (u32 i = 1; i < g_nbatches; i++) {
        const Batch *b = &g_batches[i];
        if (b->first + b->count > h.nidx) h.nidx = b->first + b->count;
        for (u32 k = 0; k < b->count; k++) {
            const u32 v = b->base * 3u + gb->idx[b->first + k] + 1u;
            if (v > h.nv) h.nv = v;
        }
        if (!b->count) continue;
        may += (u32)ed_may(b->list == PVR_LIST_OPAQUE, b->depth, b->alpha);
        cut += b->list == PVR_LIST_PUNCH || b->cut;
        see += b->list == PVR_LIST_TRANS && !b->cut;
        if (!b->tex) continue;
        const u32 s = (u32)(b->tex - g_tex);
        if (s >= TEX_N) return;
        if (of[s]) continue;
        slot[h.nt++] = (u16)s;
        of[s] = (u16)h.nt;
        texels += C3D_TexCalcTotalSize(b->tex->tex.size, b->tex->tex.maxLevel);
    }
    h.magic = ED_MAGIC;
    h.field = g_hw_frame;
    h.nb = g_nbatches;
    h.top800 = (u32)g_top800;
    memcpy(h.xform, g_xform, sizeof h.xform);
    h.dens = g_fog_dens;
    h.fogc = g_fog_color;
    snprintf(h.name, sizeof h.name, "field %lu", (unsigned long)h.field);
    memcpy(h.bg, gb->bg, sizeof h.bg);
    memcpy(h.fogt, g_fogt, sizeof h.fogt);
    h.bytes = (u32)(sizeof h + h.nb * sizeof(EdBatch) + h.nt * sizeof(EdTex) + h.nv * sizeof(PvrVert)) + ((h.nidx * 2u + 3u) & ~3u) + texels;
    FILE *const f = fopen(ED_PICS, next ? "ab" : "wb");
    int ok = f != NULL && ed_put(f, &h, sizeof h);
    for (u32 i = 0; ok && i < g_nbatches; i++) {
        const Batch *b = &g_batches[i];
        const EdBatch e = {b->first, b->count, b->isp, b->tsp, b->tcw, b->list, b->cut, i && b->count && b->tex ? of[b->tex - g_tex] : 0u,
                           (u32)b->ofs, b->base, b->depth, b->alpha, b->blend, b->texenv, b->flat_lod};
        ok = ed_put(f, &e, sizeof e);
    }
    for (u32 i = 0; ok && i < h.nt; i++) {
        const C3D_Tex *t = &g_tex[slot[i]].tex;
        const EdTex e = {t->width, t->height, (u32)t->fmt, t->maxLevel, t->border, C3D_TexCalcTotalSize(t->size, t->maxLevel)};
        ok = ed_put(f, &e, sizeof e);
    }
    ok = ok && ed_put(f, g_frame_verts, h.nv * (u32)sizeof(PvrVert)) && ed_put(f, gb->idx, (h.nidx * 2u + 3u) & ~3u);
    for (u32 i = 0; ok && i < h.nt; i++) {
        const C3D_Tex *t = &g_tex[slot[i]].tex;
        ok = ed_put(f, t->data, C3D_TexCalcTotalSize(t->size, t->maxLevel));
    }
    if (f) ok = fclose(f) == 0 && ok;
    hwlog_printf("early: picture of field %lu %s: %lu batches (%lu solid ones the early test may take, %lu cut-out, %lu see-through), "
                 "%lu indices, %lu textures, %lu KB\n", (unsigned long)h.field, ok ? "written" : "NOT written", (unsigned long)(h.nb - 1u),
                 (unsigned long)may, (unsigned long)cut, (unsigned long)see, (unsigned long)h.nidx, (unsigned long)h.nt,
                 (unsigned long)(h.bytes >> 10));
    next = ok ? next + 1u : (u32)g_cfg.earlydepth_ngrab;
}

/* ---- drawn with the early test ---- */

static u16 g_ed_order[MAX_BATCHES]; /* the batches in the order they are drawn */
static int g_ed_early;              /* the solid batches with the early test */
static u32 g_ed_may, g_ed_may_idx;  /* the batches it was on for in the last list, and their indices */

/* The early test's registers, as citro3d writes them (C3D_EarlyDepthTest, and the clear at a new target). */
static inline void ed_cmd_clear(void) { /* what is in flight first; then every place is remembered as farthest: 0 */
    cmd_w(GPUREG_FRAMEBUFFER_FLUSH, 0xF, 1);
    cmd_w(GPUREG_EARLYDEPTH_DATA, 0x7, 0);
    cmd_w(GPUREG_EARLYDEPTH_CLEAR, 0x1, 1);
}
static inline void ed_cmd_test(int on) {
    cmd_w(GPUREG_EARLYDEPTH_TEST1, 0x1, (u32)on);
    cmd_w(GPUREG_EARLYDEPTH_TEST2, 0xF, (u32)on);
    if (on) cmd_w(GPUREG_EARLYDEPTH_FUNC, 0x1, GPU_EARLYDEPTH_GEQUAL);
}

/* draw_batches_raw with the batches in the order of g_ed_order and, with g_ed_early, the early test on for those that may
 * have it (earlydepth_rule.h). Called by draw_frame_gpu in its place while g_ed_on. */
static void ed_list(u32 voff, u32 ioff) {
    struct { u32 depth, alpha, blend, k0, k1, k2, tparam, tlod, base; const Tex *tex; } s;
    memset(&s, 0xFF, sizeof(s)); /* unknown: the first batch sends everything */
    u32 fogc = 0xFF000000u | g_fog_color;
    int near = !g_cfg.tnear, early = 0, may = g_ed_early;
    g_ed_may = g_ed_may_idx = 0;
    cmd_open();
    if (may) ed_cmd_clear();
    for (u32 i = 1; i < g_nbatches; i++) {
        const Batch *b = &g_batches[g_ed_order[i]];
        if (!b->count) continue;
        if (g_cmd + (cut_soft(b) ? 96 + 34 : 96) + 16 + 256 > g_cmd_end) break; /* (the game's picture fitted) */
        const int want = may && ed_may(b->list == PVR_LIST_OPAQUE, b->depth, b->alpha);
        if (want != early) { ed_cmd_test(want); early = want; }
        if (want) { g_ed_may++; g_ed_may_idx += b->count; }
        if (ed_spoils(b->depth)) may = 0;
        if (b->list == PVR_LIST_TRANS && !near) { cmd_tnear(); near = 1; }
        if (b->depth != s.depth) { cmd_w(GPUREG_DEPTH_COLOR_MASK, 0xF, b->depth); s.depth = b->depth; }
        if (b->alpha != s.alpha) { cmd_w(GPUREG_FRAGOP_ALPHA_TEST, 0xF, b->alpha); s.alpha = b->alpha; }
        if (b->blend != s.blend) { cmd_w(GPUREG_BLEND_FUNC, 0xF, b->blend); s.blend = b->blend; }
        u32 key = b->texenv;
        u32 k0 = key & 0x4F, k1 = (key & 0x11) == 0x11, k2 = (key >> 5) & 1;
        const TexEnvSet *te = texenv_get(key);
        if (k0 != s.k0) { cmd_w5(GPUREG_TEXENV0_SOURCE, &te->e[0]); s.k0 = k0; }
        if (k1 != s.k1) { cmd_w5(GPUREG_TEXENV1_SOURCE, &te->e[1]); s.k1 = k1; }
        if (k2 != s.k2) {
            C3D_TexEnv e2 = te->e[2];
            if (k2) e2.color = fogc;
            cmd_w5(GPUREG_TEXENV2_SOURCE, &e2);
            s.k2 = k2;
        }
        if (b->tex) {
            u32 p = tex_param(b->tex, b->tsp), lod = pvr_lod_word(b->tex->tex.maxLevel, b->tsp, b->flat_lod);
            if (b->tex != s.tex || p != s.tparam || lod != s.tlod) { cmd_tex0(b->tex, p, lod); s.tex = b->tex; s.tparam = p; s.tlod = lod; }
        }
        if (b->base != s.base) {
            cmd_w(GPUREG_ATTRIBBUFFER0_OFFSET, 0xF, voff + b->base * 3 * (u32)sizeof(PvrVert));
            s.base = b->base;
        }
        cmd_draw(ioff + b->first * 2, b->count);
        if (cut_soft(b)) {
            s.depth = cut_soft_depth(b->depth);
            s.alpha = CUT_SOFT_ALPHA;
            cmd_w(GPUREG_DEPTH_COLOR_MASK, 0xF, s.depth);
            cmd_w(GPUREG_FRAGOP_ALPHA_TEST, 0xF, s.alpha);
            cmd_draw(ioff + b->first * 2, b->count);
        }
    }
    if (early) ed_cmd_test(0);
    cmd_close();
}

/* a frame begun, so everything before it has left the chip: 0 when it has not after the time from which on the renderer's own
 * wait tries its recovery (gpu_kick_queue: never sooner) */
static int ed_frame(void) {
    const u64 t0 = svcGetSystemTick();
    while (!C3D_FrameBegin(C3D_FRAME_NONBLOCK)) {
        if ((svcGetSystemTick() - t0) / TICKS_PER_MS >= GPU_WAIT_KICK_MS) return 0;
        svcSleepThread(50000);
    }
    return 1;
}

static u32 *g_ed_ref, *g_ed_got; /* two pictures in linear memory: colour, then depth */
static u32 g_ed_n;               /* dots of the target */

/* The picture drawn into the top screen's target as the game draws it, and copied to g_ed_got: 0 the chip has stopped. ms:
 * the chip's time for the clear, the list and the picture's way to the screen, without the copies. */
static int ed_draw(int on, float *ms) {
    static u32 draws;
    if (g_cfg.earlydepth >= 3 && ++draws == ED_DRILL_AT) return 0; /* the drill: as if this list had not ended */
    if (!ed_frame()) return 0;
    const S3dScale sc = s3d_scale(0, g_top800, 0);
    top_left_link(g_target);
    C3D_RenderTargetClear(g_target, (C3D_ClearBits)PVR_CLEAR_BITS, 0x000000FFu, 0);
    C3D_FrameDrawOn(g_target);
    C3D_SetScissor(GPU_SCISSOR_NORMAL, 0, g_top_x0 * sc.sx, 240 * sc.sy, (g_top_x0 + g_top_w) * sc.sx);
    g_ed_early = on;
    g_ed_on = 1;
    draw_frame_gpu();
    g_ed_on = 0;
    C3D_FrameEnd(GX_CMDLIST_FLUSH);
    if (!ed_frame()) return 0;
    *ms = C3D_GetDrawingTime();
    C3D_SyncTextureCopy((u32 *)g_target->frameBuf.colorBuf, 0, g_ed_got, 0, g_ed_n * 4u, GX_TRANSFER_RAW_COPY(1));
    C3D_SyncTextureCopy((u32 *)g_target->frameBuf.depthBuf, 0, g_ed_got + g_ed_n, 0, g_ed_n * 4u, GX_TRANSFER_RAW_COPY(1));
    C3D_FrameEnd(GX_CMDLIST_FLUSH);
    if (!ed_frame()) return 0;
    C3D_FrameEnd(GX_CMDLIST_FLUSH); /* an empty frame */
    GSPGPU_InvalidateDataCache(g_ed_got, g_ed_n * 8u);
    return 1;
}

static void ed_compare(EdDiff *d) {
    if (!memcmp(g_ed_ref, g_ed_got, g_ed_n * 8u)) memset(d, 0, sizeof *d);
    else ed_diff(g_ed_ref, g_ed_ref + g_ed_n, g_ed_got, g_ed_got + g_ed_n, g_ed_n, d);
}

/* ---- whose dot is it ---- */

typedef struct EdOwner {
    u32 solid; /* the batch whose depth the dot has at the end by the solid ones; 0: the background */
    u32 cut;   /* a cut-out nearer than that (its holes cannot be seen from here); 0 none */
    u32 see;   /* a see-through one in front of it; 0 none */
} EdOwner;
static u32 g_ed_flip; /* row 0 of the memory is the screen's left end (1) or its right one (0): ed_orient */

/* memory's dot i on the screen: 400 x 240 */
static void ed_screen(u32 i, float *x, float *y) {
    const float h = (float)(g_ed_n / ED_W), row = (float)ed_dot_y(i) + 0.5f;
    *x = (g_ed_flip ? row : h - row) * 400.0f / h;
    *y = 240.0f - ((float)ed_dot_x(i) + 0.5f);
}
static EdOwner ed_owner(u32 i) {
    float sx, sy;
    ed_screen(i, &sx, &sy);
    /* the screen's place to the game's: the vertex program's way back (pvr_gpu.v.pica) */
    const float x = (sx - (float)g_top_x0) / -200.0f / g_xform[0], y = sy / -120.0f / g_xform[1];
    const GpuBufs *const gb = g_gb[g_build];
    EdOwner o = {0, 0, 0};
    float zb = gb->bg[0].z;
    for (u32 n = 1; n < g_nbatches; n++) {
        const u32 bi = g_ed_order[n];
        const Batch *b = &g_batches[bi];
        const PvrVert *v = g_frame_verts + b->base * 3u;
        const u16 *ix = gb->idx + b->first;
        const u32 f = ED_DEPTH_FUNC(b->depth);
        for (u32 k = 0; k + 2u < b->count; k += 3u) {
            float z;
            if (!ed_tri_at(&v[ix[k]].x, &v[ix[k + 1u]].x, &v[ix[k + 2u]].x, x, y, &z)) continue;
            if (b->list != PVR_LIST_OPAQUE) {
                if (z < zb) continue;
                if (b->list == PVR_LIST_PUNCH || b->cut) o.cut = bi;
                else o.see = bi;
            } else if (f == ED_ALWAYS || (f == ED_GREATER && z > zb) || (f == ED_GEQUAL && z >= zb)) {
                if (ED_DEPTH_WRITE(b->depth)) zb = z;
                o.solid = bi;
                o.cut = o.see = 0;
            }
        }
    }
    return o;
}
static const char *ed_func_name(u32 depth) {
    static const char *const n[8] = {"never", "always", "equal", "not equal", "less", "less or equal", "greater", "greater or equal"};
    return n[ED_DEPTH_FUNC(depth)];
}
/* Where a picture came out wrong, kept from the first round that did: the later ones draw over it, and may be right. */
typedef struct EdWhere {
    EdDiff d;               /* d.dots 0: no round was wrong */
    u32 round;              /* 1 to ED_ROUNDS */
    u32 was[2], now[2];     /* the first dot: colour, depth */
    EdOwner o;              /* ... and whose it is */
    u32 m, solid, cut, see; /* ED_SAMPLES of the dots looked up: solid batches', and with a cut-out or see-through one before them */
} EdWhere;
/* g_ed_got, just compared with g_ed_ref, is wrong */
static void ed_where(EdWhere *w, const EdDiff *d, u32 round) {
    const u32 *const ref = g_ed_ref, *const got = g_ed_got;
    const u32 n = g_ed_n;
    memset(w, 0, sizeof *w);
    w->d = *d;
    w->round = round;
    w->was[0] = ref[d->first];
    w->was[1] = ref[n + d->first] & 0xFFFFFFu;
    w->now[0] = got[d->first];
    w->now[1] = got[n + d->first] & 0xFFFFFFu;
    w->o = ed_owner(d->first);
    w->m = d->dots < ED_SAMPLES ? d->dots : ED_SAMPLES;
    for (u32 k = 0; k < w->m; k++) {
        const EdOwner o = ed_owner(ed_diff_dot(ref, ref + n, got, got + n, n, (u32)((u64)k * d->dots / w->m)));
        w->solid += o.solid != 0;
        w->cut += o.cut != 0;
        w->see += o.see != 0;
    }
}
static void ed_say_where(const EdWhere *w) {
    const EdDiff *const d = &w->d;
    if (!d->dots) return;
    const Batch *const b = &g_batches[w->o.solid];
    float x, y;
    ed_screen(d->first, &x, &y);
    hwlog_printf("early:   round %lu, the first that differs: %lu dots: colours %lu, depths %lu (farther than they should be %lu), in %lu tiles "
                 "of 8 x 8 (%lu whole), %lu blocks of 32 x 32\n", (unsigned long)w->round, (unsigned long)d->dots, (unsigned long)d->colour,
                 (unsigned long)d->depth, (unsigned long)d->farther, (unsigned long)d->tiles, (unsigned long)d->whole, (unsigned long)d->blocks);
    hwlog_printf("early:   first dot that differs: %.0f, %.0f of 400 x 240: it belongs to batch %lu of %lu, %s, depth function %s, early "
                 "test %s, a cut-out before it %s, a see-through one %s; colour %08lX now %08lX, depth %06lX now %06lX\n",
                 (double)x, (double)y, (unsigned long)w->o.solid, (unsigned long)(g_nbatches - 1u), w->o.solid ? "solid" : "the background",
                 ed_func_name(b->depth), ed_may(w->o.solid && b->list == PVR_LIST_OPAQUE, b->depth, b->alpha) ? "on" : "off",
                 w->o.cut ? "yes" : "no", w->o.see ? "yes" : "no", (unsigned long)w->was[0], (unsigned long)w->now[0],
                 (unsigned long)w->was[1], (unsigned long)w->now[1]);
    hwlog_printf("early:   %lu of the dots looked up: solid %lu, background %lu; before them a cut-out %lu, a see-through one %lu\n",
                 (unsigned long)w->m, (unsigned long)w->solid, (unsigned long)(w->m - w->solid), (unsigned long)w->cut, (unsigned long)w->see);
}

/* ---- a picture, off and on in turn ---- */

typedef struct EdRes {
    float ms[2][ED_ROUNDS]; /* off, on: each round's */
    u32 again;              /* off against its first round: the most dots that differ (0: the chip repeats itself) */
    u32 most, wrong;        /* on against off: the most dots of a round, and how many rounds differ */
    EdWhere on;             /* ... and the first of those */
} EdRes;
/* ED_ROUNDS rounds of the picture with the test off and on in turn; g_ed_ref: the first one with it off. order: the
 * difference between that one and what was in g_ed_ref before. 0: the chip has stopped. */
static int ed_rounds(EdRes *r, EdDiff *order) {
    memset(r, 0, sizeof *r);
    for (u32 k = 0; k < ED_ROUNDS; k++)
        for (int on = 0; on < 2; on++) {
            if (!ed_draw(on, &r->ms[on][k])) {
                ed_say_where(&r->on); /* what an earlier round showed */
                return 0;
            }
            EdDiff d;
            if (!on && !k) {
                if (order) ed_compare(order);
                memcpy(g_ed_ref, g_ed_got, g_ed_n * 8u);
                continue;
            }
            ed_compare(&d);
            if (!on) {
                if (d.dots > r->again) r->again = d.dots;
            } else if (d.dots) {
                if (!r->wrong++) ed_where(&r->on, &d, k + 1u);
                if (d.dots > r->most) r->most = d.dots;
            }
        }
    return 1;
}
/* The line of the picture that comes next, on the card before it is drawn; what these lines cost is in the last lines. */
static u32 g_ed_lines;
static u64 g_ed_line_ticks;
static void ed_next(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void ed_next(const char *fmt, ...) {
    char line[160];
    const u64 t0 = svcGetSystemTick();
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    hwlog_printf("early: next: %s\n", line);
    hwlog_flush_all();
    g_ed_lines++;
    g_ed_line_ticks += svcGetSystemTick() - t0;
}
static float ed_mid(const float *v) { /* four rounds: the mean of the middle two */
    float lo = v[0], hi = v[0], s = 0.0f;
    for (int i = 0; i < ED_ROUNDS; i++) {
        s += v[i];
        if (v[i] < lo) lo = v[i];
        if (v[i] > hi) hi = v[i];
    }
    return (s - lo - hi) / (float)(ED_ROUNDS - 2);
}

/* ---- the orders ---- */

static void ed_order_game(void) {
    for (u32 i = 0; i < g_nbatches; i++) g_ed_order[i] = (u16)i;
}
/* near things first: every run of batches that the early test may take, by the mean 1/w of their corners */
static void ed_order_near(void) {
    static float key[MAX_BATCHES];
    const GpuBufs *const gb = g_gb[g_build];
    ed_order_game();
    u32 lo = 1;
    for (u32 i = 1; i <= g_nbatches; i++) {
        const Batch *b = i < g_nbatches ? &g_batches[i] : NULL;
        if (b && ed_may(b->list == PVR_LIST_OPAQUE, b->depth, b->alpha)) {
            const PvrVert *v = g_frame_verts + b->base * 3u;
            float s = 0.0f;
            for (u32 k = 0; k < b->count; k++) {
                const float z = v[gb->idx[b->first + k]].z;
                if (z > 0.0f && z < 1e6f) s += z;
            }
            key[i] = b->count ? s / (float)b->count : 0.0f;
            continue;
        }
        ed_sort(g_ed_order, lo, i, key);
        lo = i + 1u;
    }
}

/* ---- the pictures from the card ---- */

static void ed_free(PvrVert **v, u32 nt) { /* nothing on the chip */
    for (u32 i = 0; i < nt; i++) C3D_TexDelete(&g_tex[i].tex);
    if (*v) linearFree(*v);
    *v = NULL;
}
static int ed_get(FILE *f, void *p, u32 n) { return fread(p, 1, n, f) == n; }

/* The next picture into the renderer's own buffers (g_batches, g_gb, g_tex, the uniforms). NULL: read; else why not. */
static const char *ed_load(FILE *f, EdHead *h, PvrVert **verts, u32 *ntex) {
    GpuBufs *const gb = g_gb[g_build];
    static EdTex tx[TEX_N];
    if (h->nb < 2u || h->nb > MAX_BATCHES || h->nidx > MAX_VERTS + 3u * MAX_BATCHES || h->nt > TEX_N || h->nv > 1u << 20) return "not a picture";
    for (u32 i = 0; i < h->nb; i++) {
        EdBatch e;
        if (!ed_get(f, &e, sizeof e)) return "the file ends in it";
        if (e.first + e.count > h->nidx || e.tex > h->nt) return "not a picture";
        Batch *b = &g_batches[i];
        memset(b, 0, sizeof *b);
        b->first = e.first; b->count = e.count; b->isp = e.isp; b->tsp = e.tsp; b->tcw = e.tcw;
        b->list = (u8)e.list; b->cut = (u8)e.cut; b->tex = e.tex ? &g_tex[e.tex - 1u] : NULL; b->ofs = (int)e.ofs;
        b->base = e.base; b->depth = e.depth; b->alpha = e.alpha; b->blend = e.blend; b->texenv = e.texenv;
        b->flat_lod = (s16)e.flat_lod;
    }
    if (!ed_get(f, tx, h->nt * (u32)sizeof(EdTex))) return "the file ends in it";
    if (!(*verts = (PvrVert *)linearAlloc(h->nv * sizeof(PvrVert)))) return "no memory for its vertices";
    if (!ed_get(f, *verts, h->nv * (u32)sizeof(PvrVert)) || !ed_get(f, gb->idx, (h->nidx * 2u + 3u) & ~3u)) return "the file ends in it";
    for (u32 i = 1; i < h->nb; i++)
        for (u32 k = 0; k < g_batches[i].count; k++)
            if (g_batches[i].base * 3u + gb->idx[g_batches[i].first + k] >= h->nv) return "not a picture";
    for (u32 i = 0; i < h->nt; i++) {
        Tex *t = &g_tex[i];
        memset(t, 0, sizeof *t);
        if (!tex_init(&t->tex, (int)tx[i].w, (int)tx[i].h, (GPU_TEXCOLOR)tx[i].fmt, (int)tx[i].levels)) return "no memory for its textures";
        *ntex = i + 1u;
        if (C3D_TexCalcTotalSize(t->tex.size, t->tex.maxLevel) != tx[i].bytes) return "a texture's size is another";
        if (!ed_get(f, t->tex.data, tx[i].bytes)) return "the file ends in it";
        t->tex.border = tx[i].border;
        t->w = (int)tx[i].w;
        t->h = (int)tx[i].h;
        t->pa3 = osConvertVirtToPhys(t->tex.data) >> 3;
        c3d_flush_tex(&t->tex);
    }
    memcpy(gb->bg, h->bg, sizeof gb->bg);
    memcpy(g_xform, h->xform, sizeof g_xform);
    memcpy(g_fogt, h->fogt, sizeof g_fogt);
    g_fog_dens = h->dens;
    g_fog_color = h->fogc;
    g_unif_valid = 0;
    g_nbatches = h->nb;
    g_frame_verts = *verts;
    c3d_flush_raw(gb, (u32)offsetof(GpuBufs, idx) + h->nidx * 2u);
    c3d_flush_raw(*verts, h->nv * (u32)sizeof(PvrVert));
    ed_order_game();
    return NULL;
}

/* ---- the made-up pictures: a dot of the target is one unit ---- */

#define ED_MADE_VERTS 24576u
static u32 g_ed_nv, g_ed_nb;

static void ed_vert(PvrVert *v, float x, float y, float z, u32 col) {
    v->x = x; v->y = y; v->z = z;
    v->u = x / 64.0f; v->v = y / 64.0f;
    v->col = col;
    v->ofs = 0;
}
/* four corners round the shape, two triangles */
static void ed_quad(PvrVert *verts, const float *xy, float z, u32 col) {
    static const u8 k[6] = {0, 1, 2, 0, 2, 3};
    if (g_ed_nv + 6u > ED_MADE_VERTS) return;
    for (int i = 0; i < 6; i++) ed_vert(&verts[g_ed_nv++], xy[k[i] * 2], xy[k[i] * 2 + 1], z, col);
}
static void ed_rect(PvrVert *verts, float x0, float y0, float x1, float y1, float z, u32 col) {
    const float xy[8] = {x0, y0, x1, y0, x1, y1, x0, y1};
    ed_quad(verts, xy, z, col);
}
static void ed_made_begin(PvrVert *verts) {
    GpuBufs *const gb = g_gb[g_build];
    const float w = (float)g_top_w * (float)(g_top800 + 1);
    memset(g_batches, 0, 2u * sizeof(Batch));
    g_batches[0].list = 0xFF;
    batch_gpu_state(&g_batches[0], 0);
    g_batches[0].texenv = 1u << 6;
    g_ed_nv = 0;
    ed_rect(verts, 0.0f, 0.0f, w, 240.0f, 0.01f, 0xFF102030u);
    memcpy(gb->bg, verts, sizeof gb->bg);
    g_ed_nv = 0;
    g_ed_nb = 1;
    g_xform[0] = -((float)g_top_w / 200.0f) / w;
    g_xform[1] = -2.0f / 240.0f;
    g_xform[2] = 1.0f;
    g_xform[3] = 0.0f;
    memset(g_fogt, 0, sizeof g_fogt);
    g_fog_dens = 1.0f;
    g_unif_valid = 0;
    g_frame_verts = verts;
}
/* the quads since `from` as one solid batch (greater or equal, depth written) */
static void ed_made_batch(u32 from, Tex *tex) {
    Batch *b = &g_batches[g_ed_nb++];
    memset(b, 0, sizeof *b);
    b->list = PVR_LIST_OPAQUE;
    b->isp = 6u << 29; /* greater or equal */
    b->tsp = 1u << 29 | 2u << 22 | (tex ? 1u << 13 | 1u << 6 : 0u); /* one, zero; no fog; bilinear, modulate */
    b->tex = tex;
    b->first = from;
    b->count = g_ed_nv - from;
    batch_gpu_state(b, 0);
}
static void ed_made_end(void) {
    GpuBufs *const gb = g_gb[g_build];
    for (u32 i = 0; i < g_ed_nv; i++) gb->idx[i] = (u16)i;
    g_nbatches = g_ed_nb;
    c3d_flush_raw(gb, (u32)offsetof(GpuBufs, idx) + g_ed_nv * 2u);
    c3d_flush_raw(g_frame_verts, g_ed_nv * (u32)sizeof(PvrVert));
    ed_order_game();
}

/* Which end of the screen is row 0 of the memory: a patch at the top left is looked for. 0: the chip has stopped. */
static int ed_orient(PvrVert *verts) {
    float ms;
    ed_made_begin(verts);
    ed_rect(verts, 0.0f, 0.0f, 16.0f, 16.0f, 0.9f, 0xFFFFFFFFu);
    ed_made_batch(0, NULL);
    ed_made_end();
    ed_next("made-up picture: a patch at the top left");
    if (!ed_draw(0, &ms)) return 0;
    const u32 rows = g_ed_n / ED_W;
    u32 low = 0, high = 0, side = 0;
    for (u32 i = 0; i < g_ed_n; i++) {
        if (g_ed_got[i] != 0xFFFFFFFFu) continue;
        const u32 y = ed_dot_y(i);
        low += y < rows / 2u;
        high += y >= rows / 2u;
        side += ed_dot_x(i) < ED_W / 2u;
    }
    g_ed_flip = low > high;
    hwlog_printf("early: made-up pictures: a patch of 256 dots at the top left: %lu found at row 0's end, %lu at the other%s\n",
                 (unsigned long)low, (unsigned long)high, side || low + high != 256u ? " (NOT AS EXPECTED: the places below may be wrong)" : "");
    return 1;
}

/* a made-up picture's part of the verdict */
static void ed_made_sum(EdSum *sum, const EdRes *r, const char *name) {
    sum->made++;
    sum->shaky += r->again != 0;
    if (r->wrong && !sum->made_bad++) sum->made_name = name;
}

/* Near shapes of several kinds, then something farther over the whole screen: what does the chip leave out of it? */
static int ed_shapes(PvrVert *verts, EdSum *sum) {
    static const char *const k_name[ED_MADE - 1u] = {"squares of 8 (whole tiles)", "squares of 4 (a quarter of a tile)", "lines of one dot",
                                                     "squares of 64", "slanted squares"};
    const float w = (float)g_top_w * (float)(g_top800 + 1);
    for (u32 k = 0; k < ED_MADE - 1u; k++) {
        ed_made_begin(verts);
        const float step = k == 0 ? 24.0f : k == 1 ? 20.0f : k == 2 ? 16.0f : k == 3 ? 104.0f : 52.0f;
        const float a = k == 0 ? 8.0f : k == 1 ? 4.0f : k == 2 ? 1.0f : k == 3 ? 64.0f : 0.0f;
        if (k == 2) {
            for (float x = 5.0f; x < w; x += step) ed_rect(verts, x, 0.0f, x + 1.0f, 240.0f, 0.9f, 0xFFFFC020u);
            for (float y = 5.0f; y < 240.0f; y += step) ed_rect(verts, 0.0f, y, w, y + 1.0f, 0.9f, 0xFFFFC020u);
        } else
            for (float y = 0.0f; y < 240.0f; y += step)
                for (float x = 0.0f; x < w; x += step) {
                    const float xy[8] = {x + 20.0f, y, x + 41.0f, y + 23.0f, x + 19.0f, y + 45.0f, x, y + 21.0f};
                    if (k < 4u) ed_rect(verts, x, y, x + a, y + a, 0.9f, 0xFFFFC020u);
                    else ed_quad(verts, xy, 0.9f, 0xFFFFC020u);
                }
        ed_made_batch(0, NULL);
        const u32 from = g_ed_nv;
        ed_rect(verts, 0.0f, 0.0f, w, 240.0f, 0.5f, 0xFF20C040u);
        ed_made_batch(from, NULL);
        ed_made_end();
        ed_next("made-up picture: near %s", k_name[k]);
        EdRes r;
        if (!ed_rounds(&r, NULL)) return 0;
        ed_made_sum(sum, &r, k_name[k]);
        hwlog_printf("early: made-up picture: near %s, then a farther plane: dots that differ %lu, in %lu of %d rounds (off against itself %lu)\n",
                     k_name[k], (unsigned long)r.most, (unsigned long)r.wrong, ED_ROUNDS, (unsigned long)r.again);
        ed_say_where(&r.on);
    }
    return 1;
}

/* What it saves at best: one near plane over the screen, then twelve textured ones behind it. */
static int ed_layers(PvrVert *verts, EdSum *sum) {
    const float w = (float)g_top_w * (float)(g_top800 + 1);
    Tex *t = &g_tex[0];
    memset(t, 0, sizeof *t);
    if (!tex_init(&t->tex, 64, 64, GPU_RGBA5551, 0)) return 1;
    u32 rng = 0x2545F491u;
    for (u32 i = 0; i < 4096u; i++) {
        rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
        ((u16 *)t->tex.data)[i] = (u16)rng | 1u;
    }
    c3d_flush_tex(&t->tex);
    t->w = t->h = 64;
    t->pa3 = osConvertVirtToPhys(t->tex.data) >> 3;
    ed_made_begin(verts);
    ed_rect(verts, 0.0f, 0.0f, w, 240.0f, 0.9f, 0xFFC0C0C0u);
    ed_made_batch(0, t);
    for (int i = 0; i < 12; i++) {
        const u32 from = g_ed_nv;
        ed_rect(verts, 0.0f, 0.0f, w, 240.0f, 0.5f - 0.01f * (float)i, 0xFF8080FFu);
        ed_made_batch(from, t);
    }
    ed_made_end();
    ed_next("made-up picture: a near plane, then 12 textured ones behind it");
    EdRes r;
    if (!ed_rounds(&r, NULL)) return 0;
    C3D_TexDelete(&t->tex);
    ed_made_sum(sum, &r, "a plane over the whole screen");
    const float off = ed_mid(r.ms[0]), on = ed_mid(r.ms[1]);
    hwlog_printf("early: made-up picture: a near plane, then 12 textured ones behind it: chip %.2f ms, with the early test %.2f: %.2f less for "
                 "each layer of the whole screen; dots that differ %lu, in %lu of %d rounds (off against itself %lu)\n", (double)off, (double)on,
                 (double)((off - on) / 12.0f), (unsigned long)r.most, (unsigned long)r.wrong, ED_ROUNDS, (unsigned long)r.again);
    ed_say_where(&r.on);
    return 1;
}

/* ---- the run ---- */

static int ed_noted(void) {
    FILE *const f = fopen(ED_NOTE, "r");
    if (f) fclose(f);
    return f != NULL;
}
static int ed_note(int on) {
    if (!on) {
        remove(ED_NOTE);
        return !ed_noted();
    }
    FILE *const f = fopen(ED_NOTE, "w");
    if (!f) return 0;
    int ok = fputs("the early depth probe has begun and not ended: the next start leaves it out (earlydepth=2 runs it again)\n", f) >= 0;
    ok = fflush(f) == 0 && ok;
    ok = fsync(fileno(f)) == 0 && ok;
    return fclose(f) == 0 && ok;
}

/* The chip is not done in time: what it is at goes to the card, then one recovery (gpu_kick_queue), as the renderer's own
 * wait does it. 1: it answers again. Its registers are not read here: that may block (pvr_c3d_gpu_regs), so main.c does it
 * when its message stands on the bottom screen. */
static int ed_stopped(void) {
    hwlog_printf("early: THE CHIP HAS NOT ENDED the list of the last step named above after %u ms\n", GPU_WAIT_KICK_MS);
    gpu_log_wait("the early depth probe", GPU_WAIT_KICK_MS);
    pvr_c3d_gpu_dump();
    hwlog_flush_all();
    gpu_kick_queue();
    int back = ed_frame();
    if (back) C3D_FrameEnd(GX_CMDLIST_FLUSH);
    if (back && g_cfg.earlydepth == 4) {
        hwlog_printf("early: the drill: the chip answers again, and counts as stopped for good\n");
        back = 0;
    }
    hwlog_printf("early: the chip %s: the probe ends here\n", back ? "answers again" : "HAS STOPPED (only the power switch helps)");
    hwlog_flush_all();
    return back;
}

/* The last lines of the probe, on the card: why NULL: by the rule (earlydepth_rule.h), else it did not run. */
static void ed_say_verdict(const EdSum *sum, int ended, const char *why) {
    char text[ED_WHY_ROOM];
    const int yes = !why && ed_verdict(sum, ended, text, sizeof text);
    hwlog_printf("early: the rule: yes only when every picture of the game and every made-up one comes out the same, and Perfect Chaos is "
                 "drawn at least %.1f ms a picture sooner in the mean\n", (double)ED_NEED_MS);
    hwlog_printf("early: VERDICT: %s: %s%s\n", yes ? "yes" : "no", why ? why : text,
                 g_is_emu ? " (an emulator: this says nothing about a console)" : "");
    hwlog_flush_all();
}

/* One picture: 0 the chip has stopped. */
static int ed_picture(u32 no, const EdHead *h, EdSum *sum) {
    EdRes a, b;
    EdDiff order;
    ed_next("picture %lu \"%s\", off and on in turn", (unsigned long)no, h->name);
    if (!ed_rounds(&a, NULL)) return 0;
    const float off = ed_mid(a.ms[0]), on = ed_mid(a.ms[1]);
    u32 nidx = 0, nsolid = 0;
    for (u32 i = 1; i < g_nbatches; i++) {
        nidx += g_batches[i].count;
        if (g_batches[i].list == PVR_LIST_OPAQUE) nsolid += g_batches[i].count;
    }
    hwlog_printf("early: picture %lu \"%s\": chip %.2f ms, with the early test %.2f (%.2f less); dots that differ %lu, in %lu of %d rounds (off "
                 "against itself %lu)\n", (unsigned long)no, h->name, (double)off, (double)on, (double)(off - on), (unsigned long)a.most,
                 (unsigned long)a.wrong, ED_ROUNDS, (unsigned long)a.again);
    hwlog_printf("early:   each round off %.2f %.2f %.2f %.2f on %.2f %.2f %.2f %.2f; %lu batches, %lu triangles, %lu of them solid, the early "
                 "test on for %lu batches with %lu\n", (double)a.ms[0][0], (double)a.ms[0][1], (double)a.ms[0][2], (double)a.ms[0][3],
                 (double)a.ms[1][0], (double)a.ms[1][1], (double)a.ms[1][2], (double)a.ms[1][3], (unsigned long)(g_nbatches - 1u),
                 (unsigned long)(nidx / 3u), (unsigned long)(nsolid / 3u), (unsigned long)g_ed_may, (unsigned long)(g_ed_may_idx / 3u));
    ed_say_where(&a.on);
    ed_next("picture %lu \"%s\", near things first", (unsigned long)no, h->name);
    ed_order_near();
    if (!ed_rounds(&b, &order)) return 0;
    const float noff = ed_mid(b.ms[0]), non = ed_mid(b.ms[1]);
    hwlog_printf("early: picture %lu \"%s\": near things first: chip %.2f ms, with the early test %.2f (%.2f less than today's picture); dots "
                 "that differ %lu, in %lu of %d rounds (off against itself %lu), by the order alone %lu\n", (unsigned long)no, h->name,
                 (double)noff, (double)non, (double)(off - non), (unsigned long)b.most, (unsigned long)b.wrong, ED_ROUNDS,
                 (unsigned long)b.again, (unsigned long)order.dots);
    ed_say_where(&b.on);
    sum->n++;
    sum->same += !a.wrong;
    sum->same_near += !b.wrong;
    sum->shaky += a.again || b.again;
    if (!strncmp(h->name, ED_NEED_NAME, sizeof ED_NEED_NAME - 1u)) {
        sum->chaos++;
        sum->chaos_ms += off - on;
    }
    sum->ms[0] += off;
    sum->ms[1] += on;
    sum->ms[2] += noff;
    sum->ms[3] += non;
    if (sum->n == 1u || off - on > sum->best) {
        sum->best = off - on;
        memcpy(sum->best_name, h->name, sizeof sum->best_name);
    }
    return 1;
}

/* main.c, after the end of a replay and its log: 0 done or left out, -1 the chip has stopped and only the power switch
 * helps. say: a line for the bottom screen. The emulation is over: its textures and vertex arrays go. */
int pvr_c3d_early_depth(void (*say)(const char *line)) {
    if (!g_cfg.earlydepth) return 0;
    const u64 t0 = svcGetSystemTick();
    if (g_cfg.earlydepth == 1 && ed_noted()) {
        ed_say_verdict(NULL, 0, "the probe did not run: an earlier start did not come to its end (" ED_NOTE "; earlydepth=2 runs it again)");
        return 0;
    }
    if (g_ssaa || !g_target) {
        ed_say_verdict(NULL, 0, "the probe did not run: supersampling is on (ssaa=0 in the run file)");
        return 0;
    }
    if (g_top_mode != (g_top800 ? TOP_MODE_WIDE : TOP_MODE_PLAIN)) { /* the mode goes with a picture of the game's alone */
        ed_say_verdict(NULL, 0, "the probe did not run: the run's last picture was one in 3D (stereo=0 in the run file)");
        return 0;
    }
    if (!ed_note(1)) {
        ed_say_verdict(NULL, 0, "the probe did not run: the note for the next start cannot be written");
        return 0;
    }
    g_ed_n = ED_W * (g_top800 ? 800u : 400u);
    hwlog_printf("early: the early depth probe: target 240 x %lu, %d rounds, tnear %d, tcut %d%s\n", (unsigned long)(g_ed_n / ED_W), ED_ROUNDS,
                 g_cfg.tnear, g_cfg.tcut, g_is_emu ? " (an emulator has no early test: its answer says nothing about a console)" : "");
    hwlog_flush_all();
    rj_join();
    EdSum sum;
    memset(&sum, 0, sizeof sum);
    if (!ed_frame()) { /* the run's own last picture */
        const int back = ed_stopped();
        ed_say_verdict(&sum, 0, NULL);
        return back ? 0 : -1;
    }
    gpu_idle();
    C3D_FrameEnd(GX_CMDLIST_FLUSH);
    for (int i = 0; i < TEX_N; i++)
        if (g_tex[i].valid) {
            C3D_TexDelete(&g_tex[i].tex);
            g_tex[i].valid = 0;
        }
    while (g_nvpool) vert_free(g_vpool[--g_nvpool]);
    lin_give();
    g_pending = g_held = 0;
    g_frame_strips = NULL;
    g_s3d_eye = 0;
    g_s3d_nsplit = 0;
    C3D_BindProgram(&g_prog);
    g_ofs_rgb = 0; /* ed_list has the words of colofs=0 */
    int ok = 1;
    PvrVert *verts = (PvrVert *)linearAlloc(ED_MADE_VERTS * sizeof(PvrVert));
    g_ed_ref = (u32 *)linearAlloc(g_ed_n * 8u);
    g_ed_got = (u32 *)linearAlloc(g_ed_n * 8u);
    if (!verts || !g_ed_ref || !g_ed_got) hwlog_printf("early: no memory for the pictures (free %luK)\n", (unsigned long)(linearSpaceFree() >> 10));
    else {
        c3d_flush_raw(g_ed_got, g_ed_n * 8u); /* the chip's from here on */
        hwlog_printf("early: the made-up pictures (linear free %luK, vram free %luK)\n", (unsigned long)(linearSpaceFree() >> 10),
                     (unsigned long)(vramSpaceFree() >> 10));
        say("Made-up pictures\n");
        ok = ed_orient(verts) && ed_shapes(verts, &sum) && ed_layers(verts, &sum);
        if (ok) {
            linearFree(verts);
            verts = NULL;
            FILE *const f = fopen(ED_PICS, "rb");
            if (!f) hwlog_printf("early: no pictures: " ED_PICS " is not there\n");
            EdHead h;
            for (long at = 0; ok && f && fseek(f, at, SEEK_SET) == 0 && ed_get(f, &h, sizeof h); at += (long)h.bytes) {
                char line[64];
                u32 nt = 0;
                if (h.magic != ED_MAGIC || h.bytes < sizeof h) {
                    hwlog_printf("early: " ED_PICS " is no file of pictures at byte %ld\n", at);
                    sum.left++;
                    break;
                }
                h.name[sizeof h.name - 1u] = 0;
                snprintf(line, sizeof line, "%lu: %s\n", (unsigned long)(sum.n + sum.left + 1u), h.name);
                say(line);
                const char *const why = ed_load(f, &h, &verts, &nt);
                if (why) {
                    hwlog_printf("early: picture %lu \"%s\" left out: %s (linear free %luK)\n", (unsigned long)(sum.n + ++sum.left), h.name, why,
                                 (unsigned long)(linearSpaceFree() >> 10));
                } else ok = ed_picture(sum.n + sum.left + 1u, &h, &sum);
                if (ok) ed_free(&verts, nt);
            }
            if (f) fclose(f);
        }
    }
    if (!ok && !ed_stopped()) { /* the chip may still read its list: nothing is freed, the note stays */
        ed_say_verdict(&sum, 0, NULL);
        return -1;
    }
    if (ok && sum.n) {
        const float n = (float)sum.n;
        hwlog_printf("early: RESULT: %lu pictures: the same dot for dot with the early test %lu, near things first %lu; chip ms a picture in the "
                     "mean: today %.2f, early test %.2f, near things first %.2f, both %.2f; the most the test saves %.2f (%s)\n",
                     (unsigned long)sum.n, (unsigned long)sum.same, (unsigned long)sum.same_near, (double)(sum.ms[0] / n),
                     (double)(sum.ms[1] / n), (double)(sum.ms[2] / n), (double)(sum.ms[3] / n), (double)sum.best, sum.best_name);
    }
    if (ok) {
        if (verts) linearFree(verts);
        if (g_ed_ref) linearFree(g_ed_ref);
        if (g_ed_got) linearFree(g_ed_got);
    }
    g_ed_ref = g_ed_got = NULL;
    g_frame_verts = NULL;
    g_nbatches = 0;
    g_unif_valid = 0;
    if (!ed_note(0)) hwlog_printf("early: the note on the card cannot be taken back (delete " ED_NOTE ")\n");
    hwlog_printf("early: the probe is done after %.1f s, %lu pictures left out; of it %lu lines brought to the card before their pictures %.0f ms\n",
                 (double)(svcGetSystemTick() - t0) / TICKS_PER_MS / 1000.0, (unsigned long)sum.left, (unsigned long)g_ed_lines,
                 (double)g_ed_line_ticks / TICKS_PER_MS);
    ed_say_verdict(&sum, ok, NULL);
    return 0;
}

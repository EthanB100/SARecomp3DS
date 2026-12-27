/* Native movie decoding for the fast engine. See movie_native.h.
 *
 * The MPEG-1 video decoder is pl_mpeg (third_party/pl_mpeg, MIT license, Dominic Szablewski; its notice
 * is in third_party/pl_mpeg/README.md and the header), adapted in pl_mpeg_sa.h (Sofdec's rounding, a faster
 * bit reader). Only its video decoder, bit buffer and demuxer are used.
 */
#include "core/natives/movie_native.h"

#if MOVIE_NATIVE_ON
#include "core/sh4_ops.h"
#include "core/natives/native_common.h"
#include "core/natives/ninja_native.h"
#include "core/video/ta.h"
#include "core/hw/mem.h"
#include "core/hw/hle.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define PLM_NO_STDIO
#define PL_MPEG_IMPLEMENTATION
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#endif
#include "core/natives/pl_mpeg_sa.h"
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

int g_movie_native = -1;  /* -1: native sync in fast mode, the game decoder otherwise */
u64 (*g_mn_clock_us)(void);

static u64 mn_now(void) { return g_mn_clock_us ? g_mn_clock_us() : 0; }

/* ---- the decoder ------------------------------------------------------------------------------- */

struct MnDec {
    plm_buffer_t buf;     /* fixed-memory buffer over the bytes of one call */
    plm_video_t *v;
    plm_frame_t *last;    /* the last decoded picture (decode order) */
};

MnDec *mn_create(void) {
    MnDec *d = (MnDec *)calloc(1, sizeof(MnDec));
    if (!d) return NULL;
    d->buf.mode = PLM_BUFFER_MODE_FIXED_MEM;
    d->v = (plm_video_t *)calloc(1, sizeof(plm_video_t));
    if (!d->v) { free(d); return NULL; }
    d->v->buffer = &d->buf;
    return d;
}

void mn_destroy(MnDec *d) {
    if (!d) return;
    if (d->v) { free(d->v->frames_data); free(d->v); }
    free(d);
}

/* A sequence header again (every GOP in Sofdec's streams): new matrices; the frames stay when the
 * size is the same (pl_mpeg would allocate a new set and lose the references). */
static int mn_seq(MnDec *d) {
    plm_video_t *v = d->v;
    if (!v->has_sequence_header) return plm_video_decode_sequence_header(v);
    uint8_t *old = v->frames_data;
    plm_frame_t fc = v->frame_current, ff = v->frame_forward, fb = v->frame_backward;
    int w = v->width, h = v->height;
    if (!plm_video_decode_sequence_header(v)) return 0;
    if (v->width == w && v->height == h) {
        free(v->frames_data);
        v->frames_data = old;
        v->frame_current = fc; v->frame_forward = ff; v->frame_backward = fb;
    } else {
        free(old);
    }
    return 1;
}

static void mn_buf(MnDec *d, const u8 *p, u32 n) {
    d->buf.bytes = (uint8_t *)p;
    d->buf.length = d->buf.capacity = d->buf.total_size = n;
    d->buf.bit_index = 0;
    d->buf.has_ended = 0;
}

/* The bytes consumed: the offset of the start code after the last slice (pl_mpeg stops either just
 * past that code or, when the last macroblock ends the picture, inside the last slice). */
static int mn_consumed(MnDec *d, const u8 *p, u32 n) {
    int sc2 = d->v->start_code;
    if (PLM_START_IS_SLICE(sc2)) sc2 = plm_buffer_next_start_code(&d->buf);
    if (sc2 >= 0) return (int)((d->buf.bit_index >> 3) - 4);
    /* no complete code in reach (pl_mpeg wants 5 bytes): a code prefix in the last bytes still ends it */
    for (u32 i = n >= 8 ? n - 8 : 0; i + 4 <= n; i++)
        if (p[i] == 0 && p[i + 1] == 0 && p[i + 2] == 1) return (int)i;
    return (int)n;
}

/* A sequence header whose start code is at p (n bytes there). */
int mn_sequence(MnDec *d, const u8 *p, u32 n) {
    mn_buf(d, p, n);
    if (plm_buffer_next_start_code(&d->buf) != PLM_START_SEQUENCE) return 0;
    return mn_seq(d);
}

/* One picture's slices at p (the first slice start code), its header already parsed by the game:
 * the body of pl_mpeg's plm_video_decode_picture without the header reads. */
int mn_decode_slices(MnDec *d, const u8 *p, u32 n, const MnPicParams *pp) {
    plm_video_t *v = d->v;
    d->last = NULL;
    if (!v->has_sequence_header || pp->type < 1 || pp->type > 3) return -1;
    mn_buf(d, p, n);
    v->picture_type = pp->type;
    v->sa_mc2 = pp->mc2;
    if (pp->type >= 2) {
        if (pp->fwd_r < 0 || pp->fwd_r > 6) return -1;
        v->motion_forward.full_px = pp->fwd_full;
        v->motion_forward.r_size = pp->fwd_r;
    }
    if (pp->type == 3) {
        if (pp->bwd_r < 0 || pp->bwd_r > 6) return -1;
        v->motion_backward.full_px = pp->bwd_full;
        v->motion_backward.r_size = pp->bwd_r;
    }
    plm_frame_t frame_temp = v->frame_forward;
    if (pp->type != 3) v->frame_forward = v->frame_backward;
    v->start_code = plm_buffer_next_start_code(&d->buf);
    while (PLM_START_IS_SLICE(v->start_code)) {
        plm_video_decode_slice(v, v->start_code & 0x000000FF);
        if (v->macroblock_address >= v->mb_size - 1) break;
        v->start_code = plm_buffer_next_start_code(&d->buf);
    }
    if (pp->type != 3) {
        v->frame_backward = v->frame_current;
        v->frame_current = frame_temp;
        d->last = &v->frame_backward;
    } else {
        d->last = &v->frame_current;
    }
    return mn_consumed(d, p, n);
}

int mn_decode_picture(MnDec *d, const u8 *p, u32 n, int *type, int *tref) {
    plm_video_t *v = d->v;
    mn_buf(d, p, n);
    d->last = NULL;
    for (;;) {
        int sc = plm_buffer_next_start_code(&d->buf);
        if (sc < 0) return -1;
        if (sc == PLM_START_SEQUENCE) { if (!mn_seq(d)) return -1; continue; }
        if (sc != PLM_START_PICTURE) continue;  /* GOP, extension, user data */
        if (!v->has_sequence_header) return -1;
        size_t at = d->buf.bit_index;
        int tr = plm_buffer_read(&d->buf, 10);
        d->buf.bit_index = at;
        v->start_code = sc;
        plm_video_decode_picture(v);
        *type = v->picture_type;
        *tref = tr;
        if (v->picture_type == PLM_VIDEO_PICTURE_TYPE_B) d->last = &v->frame_current;
        else d->last = &v->frame_backward;
        return mn_consumed(d, p, n);
    }
}

void mn_pack_mb(MnDec *d, u8 *dst) {
    const plm_frame_t *f = d->last;
    if (!f) return;
    const int mbw = d->v->mb_width, mbh = d->v->mb_height;
    const int yw = f->y.width, cw = f->cb.width;
    for (int my = 0; my < mbh; my++) {
        for (int mx = 0; mx < mbw; mx++, dst += 384) {
            const u8 *cb = f->cb.data + (my * 8) * cw + mx * 8;
            const u8 *cr = f->cr.data + (my * 8) * cw + mx * 8;
            for (int r = 0; r < 8; r++) {
                memcpy(dst + r * 8, cb + r * cw, 8);
                memcpy(dst + 64 + r * 8, cr + r * cw, 8);
            }
            const u8 *y = f->y.data + (my * 16) * yw + mx * 16;
            for (int r = 0; r < 8; r++) {
                memcpy(dst + 128 + r * 8, y + r * yw, 8);
                memcpy(dst + 192 + r * 8, y + r * yw + 8, 8);
                memcpy(dst + 256 + r * 8, y + (r + 8) * yw, 8);
                memcpy(dst + 320 + r * 8, y + (r + 8) * yw + 8, 8);
            }
        }
    }
}

/* ---- the hook ---------------------------------------------------------------------------------- */

#define MN_CALL   0x8CED7F2Cu   /* MPV picture decode (r4 handle, r5 stream {ptr, bytes}, r6 consumed, r7 out) */
#define MN_RET    0x8CED2AF0u   /* its return in SFD's video module */

/* The first bytes of both places in MOVIE.BIN (PAL v1.003), as an FNV-1a hash of n bytes (the code itself is not
 * kept here); other code there gets no hook */
#define MN_CALL_FNV 0x3A742C77u   /* 16 bytes at MN_CALL */
#define MN_RET_FNV  0xDCFF3002u   /* 8 bytes at MN_RET */

static int code_is(u32 pc, u32 hash, u32 n) {
    if (!MEM_RAM(pc)) return 0;
    const u8 *p = MEM_RAM_PTR(pc);
    u32 h = 0x811C9DC5u;
    for (u32 i = 0; i < n; i++) h = (h ^ p[i]) * 0x01000193u;
    return h == hash;
}

static MnDec *g_dec;
static u8 *g_native_pic;          /* the native picture, packed, for the shadow compare */
static u32 g_pic_bytes;
static struct {
    int pending;
    u32 sp, pr, r6, r7, ptr, len, odesc[12];
    int consumed, type, tref;
    u32 scan;
    u32 ctx;
    u8 ctxsnap[0x400];
} g_sh;

typedef struct { u64 calls, pictures, fails, us_native, us_pack, n_cmp, n_exact, bad_consumed; double psnr_min, psnr_sum; int max_max; } MnStats;
static MnStats g_st = {0, 0, 0, 0, 0, 0, 0, 0, 1e9, 0, 0};

static int g_logged;
static u64 g_scan_bad;
static u32 mn_scan_end(const u8 *p, u32 n);
static int mn_span(u32 a, u32 n);

static void mn_log_entry(Sh4 *c, u32 ptr, u32 len) {
    static int n_entry;
    if (n_entry >= 4) return;
    n_entry++;
    dc_log("mn: call sp %08X r4 %08X r5 %08X r6 %08X r7 %08X stream %08X+%u:", c->r[15], c->r[4], c->r[5], c->r[6], c->r[7], ptr, len);
    for (int i = 0; i < 16 && MEM_RAM(ptr); i++) dc_log(" %02X", MEM_RAM_PTR(ptr)[i]);
    dc_log("\nmn:   before");
    for (int i = -48; i < 0; i++) dc_log(" %02X", MEM_RAM_PTR(ptr + (u32)i)[0]);
    dc_log("\nmn:   odesc");
    for (int i = 0; i < 12; i++) dc_log(" %08X", MEM_RAM(c->r[7]) ? *(u32 *)MEM_RAM_PTR(c->r[7] + 4u * i) : 0);
    dc_log("\n");
}

/* Byte statistics of the guest's output against the native picture: max, mean, PSNR. */
static void mn_compare(const u8 *g, const u8 *n, u32 bytes, int *mx, double *mean, double *psnr) {
    u64 sad = 0, sse = 0;
    int m = 0;
    for (u32 i = 0; i < bytes; i++) {
        int d = (int)g[i] - (int)n[i];
        if (d < 0) d = -d;
        if (d > m) m = d;
        sad += (u64)d;
        sse += (u64)(d * d);
    }
    *mx = m;
    *mean = (double)sad / bytes;
    *psnr = sse ? 10.0 * log10(255.0 * 255.0 * bytes / (double)sse) : 99.0;
}

/* The call gets the slice data only: SFD's code parsed the headers into the MPV handle. A sequence
 * header (quantiser matrices, size) usually lies just before, in the same buffer (before each GOP):
 * look for it (start code within 64 bytes for the picture header, then up to 1 KB with only GOP, user
 * data and extension codes between). Returns its distance before ptr, 0 if none. */
static u32 mn_back_seq(u32 ptr) {
    u32 lo = ptr & (RAM_SIZE - 1);
    const u8 *b = MEM_RAM_PTR(ptr & ~(RAM_SIZE - 1));  /* base of the mirror: b + lo is ptr */
    u32 pic = 0;
    for (u32 k = 4; k <= 64 && k <= lo; k++) {
        const u8 *q = b + lo - k;
        if (q[0] == 0 && q[1] == 0 && q[2] == 1 && q[3] == 0) { pic = k; break; }
    }
    if (!pic) return 0;
    for (u32 k = pic + 4; k <= pic + 1024 && k <= lo; k++) {
        const u8 *q = b + lo - k;
        if (q[0] == 0 && q[1] == 0 && q[2] == 1) {
            if (q[3] == 0xB3) return k;
            if (q[3] != 0xB8 && q[3] != 0xB2 && q[3] != 0xB5) break;
        }
    }
    return 0;
}

static u64 g_seq_seen, g_size_bad, g_back_fail;

static u32 rdw(u32 a) { u32 v; memcpy(&v, MEM_RAM_PTR(a), 4); return v; }

static int mn_native_decode(u32 ctx, u32 ptr, u32 len, int *type, int *tref) {
    if (!g_dec && !(g_dec = mn_create())) return -1;
    if (!MEM_RAM(ptr) || len > RAM_SIZE - (ptr & (RAM_SIZE - 1))) return -1; /* len is the game's: no wrap */
    if (!MEM_RAM(ctx) || (ctx & (RAM_SIZE - 1)) + 0x2A0 > RAM_SIZE) return -1;
    /* the picture header as the game parsed it (MPV handle): type and temporal reference in its
     * picture info (+0x198: width, height, mb width, mb height, rate code, tref, type), the forward and
     * backward motion codes at +0x25C / +0x280 (full_pel, f_code - 1, ...) */
    MnPicParams pp;
    pp.tref = (int)rdw(ctx + 0x1ACu);
    pp.type = (int)rdw(ctx + 0x1B0u);
    pp.fwd_full = (int)rdw(ctx + 0x25Cu);
    pp.fwd_r = (int)rdw(ctx + 0x260u);
    pp.bwd_full = (int)rdw(ctx + 0x280u);
    pp.bwd_r = (int)rdw(ctx + 0x284u);
    const u32 mc = rdw(ctx + 0x184u);  /* the motion-compensation mode, as mn_call_job reads it */
    pp.mc2 = mc == 0;
    *type = pp.type;
    *tref = pp.tref;
    if (mc > 1) { g_st.fails++; return -1; }  /* not mirrored: refused, as the call does */
    u64 t0 = mn_now();
    u32 back = mn_back_seq(ptr);
    if (back && mn_sequence(g_dec, MEM_RAM_PTR(ptr - back), back + len)) g_seq_seen++;
    if (!g_dec->v->has_sequence_header) { g_back_fail++; g_st.fails++; return -1; }
    if (g_dec->v->width != (int)rdw(ctx + 0x198u) || g_dec->v->height != (int)rdw(ctx + 0x19Cu)) {
        g_size_bad++; g_st.fails++; return -1;
    }
    int used = mn_decode_slices(g_dec, MEM_RAM_PTR(ptr), len, &pp);
    u64 t1 = mn_now();
    g_st.us_native += t1 - t0;
    if (used < 0) { g_st.fails++; return -1; }
    g_st.pictures++;
    u32 bytes = (u32)(g_dec->v->mb_size * 384);
    if (bytes != g_pic_bytes) { free(g_native_pic); g_native_pic = (u8 *)malloc(bytes); g_pic_bytes = bytes; }
    mn_pack_mb(g_dec, g_native_pic);
    g_st.us_pack += mn_now() - t1;
    return used;
}

/* Shadow: entry of the call. Decode natively, then let the game's code run (one instruction here). */
static void mn_call_shadow(Sh4 *c) {
    const u32 ptr = MEM_RAM(c->r[5]) ? *(u32 *)MEM_RAM_PTR(c->r[5]) : 0;
    const u32 len = MEM_RAM(c->r[5]) ? *(u32 *)MEM_RAM_PTR(c->r[5] + 4u) : 0;
    g_st.calls++;
    mn_log_entry(c, ptr, len);
    g_sh.pending = 0;
    int type = 0, tref = 0;
    int used = mn_native_decode(c->r[4], ptr, len, &type, &tref);
    if (used >= 0 && MEM_RAM(c->r[4]) && sizeof g_sh.ctxsnap <= RAM_SIZE - (c->r[4] & (RAM_SIZE - 1))) {
        g_sh.pending = 1;
        g_sh.sp = c->r[15]; g_sh.pr = c->pr; g_sh.r6 = c->r[6]; g_sh.r7 = c->r[7];
        g_sh.ptr = ptr; g_sh.len = len;
        for (int i = 0; i < 12; i++) g_sh.odesc[i] = *(u32 *)MEM_RAM_PTR(c->r[7] + 4u * i);
        g_sh.consumed = used; g_sh.type = type; g_sh.tref = tref;
        g_sh.scan = mn_span(ptr, len) ? mn_scan_end(MEM_RAM_PTR(ptr), len) : 0;
        g_sh.ctx = c->r[4];
        memcpy(g_sh.ctxsnap, MEM_RAM_PTR(c->r[4]), sizeof g_sh.ctxsnap);
    }
    sh4_step1_body(c);
}

/* Shadow: the return. Compare the game's picture with the native one. */
static void mn_ret_shadow(Sh4 *c) {
    if (g_sh.pending && c->r[15] == g_sh.sp) {
        g_sh.pending = 0;
        const u32 gc = *(u32 *)MEM_RAM_PTR(g_sh.r6);
        if (g_logged < 4) {
            dc_log("mn: ret r0 %08X consumed %u (native %d) type %d tref %d odesc", c->r[0], gc, g_sh.consumed, g_sh.type, g_sh.tref);
            for (int i = 0; i < 12; i++) dc_log(" %08X", *(u32 *)MEM_RAM_PTR(g_sh.r7 + 4u * i));
            u32 info = g_sh.odesc[9];
            if (MEM_RAM(info)) { dc_log("\nmn:   info"); for (int i = 0; i < 12; i++) dc_log(" %08X", *(u32 *)MEM_RAM_PTR(info + 4u * i)); }
            dc_log("\nmn:   ctx changes:");
            for (u32 o = 0; o < sizeof g_sh.ctxsnap; o += 4) {
                u32 a, b;
                memcpy(&a, g_sh.ctxsnap + o, 4);
                memcpy(&b, MEM_RAM_PTR(g_sh.ctx + o), 4);
                if (a != b) dc_log(" +%03X %08X>%08X", o, a, b);
            }
            dc_log("\n");
            g_logged++;
        }
        if ((int)gc != g_sh.consumed) g_st.bad_consumed++;
        if (gc != g_sh.scan) g_scan_bad++;
        /* the output buffer: the first descriptor word that holds the native picture best */
        int best = -1; double bestp = -1, bestmean = 0; int bestmax = 0;
        for (int i = 0; i < 12; i++) {
            u32 a = g_sh.odesc[i];
            if (!MEM_RAM(a) || g_pic_bytes > RAM_SIZE - (a & (RAM_SIZE - 1))) continue;
            int mx; double mean, psnr;
            mn_compare(MEM_RAM_PTR(a), g_native_pic, g_pic_bytes, &mx, &mean, &psnr);
            if (psnr > bestp) { bestp = psnr; best = i; bestmean = mean; bestmax = mx; }
        }
        g_st.n_cmp++;
        if (bestp >= 99.0) g_st.n_exact++;
        if (bestp < g_st.psnr_min) g_st.psnr_min = bestp;
        g_st.psnr_sum += bestp;
        if (bestmax > g_st.max_max) g_st.max_max = bestmax;
        dc_log("mnpic %llu type %d tref %d bytes %u used %u/%d desc %d max %d mean %.3f psnr %.2f\n",
               (unsigned long long)g_st.n_cmp, g_sh.type, g_sh.tref, g_sh.len, gc, g_sh.consumed, best, bestmax, bestmean, bestp);
    }
    sh4_step1_body(c);
}

/* Replace: the whole call natively. The game keeps everything around it (SFD's headers, buffers,
 * picture queue, audio clock); only the slices are decoded here. What the call leaves that its caller
 * and later calls read: the picture in the output buffer odesc[8] (560 x 384-byte macroblocks), the
 * picture info (the MPV handle's +0x198, 48 bytes, copied to odesc[9]), the bytes consumed (*r6), r0 = 0,
 * and the handle's copy of odesc (+0x1E8, 48 bytes; +0x208 ends past the last macroblock). The game's
 * own reference planes (odesc[0-2], [4-6]) are not written: only the call reads them. */
#define MN_COST 1000  /* SH-4 instructions charged for a native picture (fixed: replays stay deterministic) */
static u64 g_fallback, g_skips;

static int mn_span(u32 a, u32 n) { return MEM_RAM(a) && n <= RAM_SIZE - (a & (RAM_SIZE - 1)); }

/* The bytes the call consumes: up to the first start code after the slices that is not a slice
 * (the decoder stops there; checked against the game's count on every picture in shadow mode). */
static u32 mn_scan_end(const u8 *p, u32 n) {
    for (u32 i = 0; i + 3 < n; i++) {
        if (p[i + 2] > 1) { i += 2; continue; }  /* no 00 00 01 can start at i, i+1 or i+2 */
        if (p[i] == 0 && p[i + 1] == 0 && p[i + 2] == 1) {
            const u8 c = p[i + 3];
            if (c == 0 || c > 0xAF) return i;
            i += 3;
        }
    }
    return n;
}

/* ---- jobs: the picture decodes, in order, on the worker (ahead) or inline (sync, deferred) ------- */

#define MN_SLOTS 8
typedef struct {
    u32 dest, bytes, len, cap, seq_len;
    u8 *data;            /* the slices, copied (SFD may reuse its buffer once the call returns) */
    u8 seq[256];         /* a sequence header (and what follows it) to parse first, if seq_len */
    MnPicParams pp;
    u32 field;           /* the field it was queued in (aged out by movie_native_field_end) */
    int ok;
} MnJob;
static MnJob g_jobs[MN_SLOTS];
static volatile u32 g_q_head, g_q_done;   /* queued / finished jobs (ids); head written by the emulation thread */
static volatile u32 g_q_next;             /* the next job nobody has begun: who moves it from d to d + 1 decodes job d */
static u32 g_q_helped;                    /* jobs that the emulation thread decoded because the worker had not begun them */
static MnDec *g_jdec;                      /* the jobs' decoder (only the thread running jobs touches it) */
static void (*g_wk_kick)(void), (*g_wk_wait)(void);
static int g_have_ref, g_seq_known;                     /* the jobs' decoder has its references (an I picture since a reset) */
static u32 g_field;
static MnRunStats g_rs;

static inline void mn_barrier(void) { __sync_synchronize(); }

void movie_native_set_worker(void (*kick)(void), void (*wait)(void)) { g_wk_kick = kick; g_wk_wait = wait; }

/* The platform's hint that the worker is wanted (movie_native.h): called when a movie's first job is queued and
 * again once no job has been queued for MN_IDLE_FIELDS fields. Only the SH-4 thread touches these. */
static void (*g_wk_busy)(int on, u32 field);
static int g_wk_hot;           /* busy(1) was called and busy(0) has not been yet */
static u32 g_job_field;        /* the field of the last job queued in ahead mode */
void movie_native_set_busy_hook(void (*busy)(int on, u32 field)) { g_wk_busy = busy; }

static void mn_run_job(MnJob *j) {
    u64 t0 = mn_now();
    if (!g_jdec) g_jdec = mn_create();
    j->ok = 0;
    if (g_jdec) {
        if (j->seq_len) mn_sequence(g_jdec, j->seq, j->seq_len);
        if (g_jdec->v->has_sequence_header && (u32)g_jdec->v->mb_size * 384u == j->bytes &&
            mn_decode_slices(g_jdec, j->data, j->len, &j->pp) >= 0) {
            mn_pack_mb(g_jdec, MEM_RAM_PTR(j->dest));
            j->ok = 1;
        }
    }
    g_rs.worker_us += mn_now() - t0;
    if (!j->ok) g_rs.failures++;
}

/* The next queued job, if nobody has it: decodes it and gives its number + 1, else 0. One owner for each: while a job is
 * being decoded g_q_next is one ahead of g_q_done and nobody else can move it, so no picture is decoded twice and the count
 * never passes the queue's end (<= 0, not ==: without a barrier a core may see the count newer than the head). */
static u32 mn_take(void) {
    const u32 d = g_q_done;
    if ((s32)(g_q_head - d) <= 0 || !__sync_bool_compare_and_swap(&g_q_next, d, d + 1u)) return 0;
    mn_barrier();
    mn_run_job(&g_jobs[d % MN_SLOTS]);
    mn_barrier();
    g_q_done = d + 1u;
    return d + 1u;
}

/* Every queued job, in order. The worker thread's body (ahead); inline in sync and deferred modes. */
void mn_worker_run(void) { while (mn_take()) {} }

void movie_native_queue(u32 *queued, u32 *done, u32 *begun, u32 *helped) {
    *queued = g_q_head;
    *done = g_q_done;
    *begun = g_q_next;
    *helped = g_q_helped;
}

#define MN_PATIENCE 100u /* looks of 0.2 ms */
static void mn_wait_done(u32 id) {  /* until job id has finished (ids below g_q_head) */
    if ((s32)(g_q_done - id) > 0) return;
    u64 t0 = mn_now();
    g_rs.fence_waits++;
    if (g_movie_native == MN_AHEAD && g_wk_wait) {
        for (u32 looks = 1; (s32)(g_q_done - id) <= 0; looks++) {
            g_wk_wait();
            if (looks % MN_PATIENCE) continue;
            /* 20 ms without it: a job nobody has begun is decoded here, whatever holds the worker up (a wake-up lost in the
             * system would), and the worker is called again for what is left. One it has begun stays its own. */
            const u32 n = mn_take();
            if (!n) continue;
            g_q_helped++;
            dc_log("movie: picture %lu was not begun, decoded on the main thread\n", (unsigned long)(n - 1u));
            mn_barrier(); /* the count is seen before the kick: the worker may have looked while this one was taken */
            if (g_q_done != g_q_head && g_wk_kick) g_wk_kick();
        }
    } else {
        while ((s32)(g_q_done - id) <= 0) {  /* deferred / no worker: run them here */
            mn_take();
        }
    }
    mn_barrier();
    g_rs.fence_us += mn_now() - t0;
}

void movie_native_fence_all(void) { if (g_q_head != g_q_done) mn_wait_done(g_q_head - 1); }

/* A read of guest RAM that must see finished pictures (the CH2 DMA to the YUV converter). */
void movie_native_fence_range(u32 a, u32 n) {
    const u32 lo = a & (RAM_SIZE - 1);
    for (u32 id = g_q_done; id != g_q_head; id++) {
        const MnJob *j = &g_jobs[id % MN_SLOTS];
        const u32 jl = j->dest & (RAM_SIZE - 1);
        if (lo < jl + j->bytes && jl < lo + n) mn_wait_done(id);
    }
}

/* Field end: a job older than 3 fields is waited for, so no picture lands after the game could reuse
 * its buffer (SFD frees them only when a movie stops, much later). */
void movie_native_field_end(void) {
    g_field++;
    /* One look at the count for the whole decision. Looked at again for the slot or for the wait, it may have reached the
     * queue's end (the worker finishes the last picture in between): the slot there is an old one, and the wait for a
     * picture that nobody has asked for would never end. */
    for (u32 d; (d = g_q_done) != g_q_head && g_field - g_jobs[d % MN_SLOTS].field > 3;) mn_wait_done(d);
    /* one log line per movie: 120 fields after its last call */
    static MnRunStats last;
    static u32 last_pic_field, last_count;
    if (g_rs.pictures + g_rs.fallbacks != last_count) { last_count = (u32)(g_rs.pictures + g_rs.fallbacks); last_pic_field = g_field; }
    else if (last_count != (u32)(last.pictures + last.fallbacks) && g_field - last_pic_field == 120) {
        dc_log("movie: %llu pictures native, %llu dropped by SFD, %llu by the game's decoder, %llu failed; fence waits %llu"
               " (%.0f ms), worker %.0f ms (%.1f ms a picture)\n",
               (unsigned long long)(g_rs.pictures - last.pictures), (unsigned long long)(g_rs.drops - last.drops),
               (unsigned long long)(g_rs.fallbacks - last.fallbacks), (unsigned long long)(g_rs.failures - last.failures),
               (unsigned long long)(g_rs.fence_waits - last.fence_waits), (g_rs.fence_us - last.fence_us) / 1000.0,
               (g_rs.worker_us - last.worker_us) / 1000.0,
               g_rs.pictures > last.pictures ? (g_rs.worker_us - last.worker_us) / 1000.0 / (double)(g_rs.pictures - last.pictures) : 0.0);
        last = g_rs;
    }
    /* the movie is over (or a long gap): the worker is idle, the platform may take its CPU time back */
    if (g_wk_hot && g_field - g_job_field >= MN_IDLE_FIELDS) {
        g_wk_hot = 0;
        if (g_wk_busy) g_wk_busy(0, g_field);
    }
}

static int mn_mode(void) { return g_movie_native >= 0 ? g_movie_native : (g_fast ? MN_SYNC : MN_OFF); }

/* The scene skip's stop fence (movie_native.h). While it is on every picture is waited for in the call, so none can land
 * late. The worker goes on decoding: "every job is done" does not mean that it sleeps, it may still have a look at the queue
 * before it. That is why a picture belongs to the one who takes it (mn_take): before, a second thread at the queue could
 * decode a picture that the worker was decoding (the count passed the queue's end, and both went on for ever). */
static int g_stop_fenced;
void movie_native_stop_fence(int on) {
    if (on) movie_native_fence_all(); /* every queued picture lands before the stop */
    g_stop_fenced = on != 0;
}

/* The call, natively (sync, ahead, deferred). Returns 0 when the game's code must run it instead. */
static int mn_call_job(Sh4 *c, int mode) {
    const u32 ctx = c->r[4], sd = c->r[5], r6 = c->r[6], r7 = c->r[7];
    if (!mn_span(sd, 8) || !mn_span(r7, 48) || !mn_span(r6, 4) || !mn_span(ctx, 0x2A0)) return 0;
    const u32 ptr = rdw(sd), len = rdw(sd + 4u);
    u32 od[12];
    memcpy(od, MEM_RAM_PTR(r7), 48);
    const u32 w = rdw(ctx + 0x198u), h = rdw(ctx + 0x19Cu);
    if (w - 1u >= 1024u || h - 1u >= 1024u) return 0;
    const u32 bytes = ((w + 15) >> 4) * ((h + 15) >> 4) * 384u;
    if (!mn_span(ptr, len) || !mn_span(od[8], bytes) || !mn_span(od[9], 48)) return 0;
    /* Watched code in the picture's buffer is no reason to refuse: the game's decoder
     * is not this decoder (other pixels, millions of instructions instead of MN_COST), so a refusal there made the
     * guest state depend on the code watch, i.e. on what the recompiler had looked up (the interpreter watches
     * nothing). The call tells the code watch about its host stores instead (below), as a DMA does. */
    const int watched = !ram_unwatched(od[8] & (RAM_SIZE - 1), bytes);
    /* the handle's motion-compensation mode: 1 the boot movies', 0 the story movies' (pl_mpeg_sa.h mirrors both) */
    const u32 mc = rdw(ctx + 0x184u);
    if (mc > 1) return 0;
    MnPicParams pp;
    pp.mc2 = mc == 0;
    pp.tref = (int)rdw(ctx + 0x1ACu);
    pp.type = (int)rdw(ctx + 0x1B0u);
    pp.fwd_full = (int)rdw(ctx + 0x25Cu);
    pp.fwd_r = (int)rdw(ctx + 0x260u);
    pp.bwd_full = (int)rdw(ctx + 0x280u);
    pp.bwd_r = (int)rdw(ctx + 0x284u);
    if (pp.type < 1 || pp.type > 3) return 0;
    const u32 back = mn_back_seq(ptr);
    if (back) { g_have_ref = 0; g_seq_known = 1; }
    if (!g_seq_known) return 0;               /* no matrices yet: never guess */               /* a sequence header: a GOP (or movie) starts with an I picture */
    if (pp.type != 1 && !g_have_ref) return 0;
    if (pp.type == 1) g_have_ref = 1;
    const u32 used = mn_scan_end(MEM_RAM_PTR(ptr), len);
    /* a free slot (the oldest job finishes first when all are taken), and no pending job on this buffer */
    if (g_q_head - g_q_done >= MN_SLOTS) mn_wait_done(g_q_head - MN_SLOTS);
    movie_native_fence_range(od[8], bytes);
    MnJob *j = &g_jobs[g_q_head % MN_SLOTS];
    if (j->cap < used) {
        free(j->data);
        j->cap = used + 16384u;
        j->data = (u8 *)malloc(j->cap);
        if (!j->data) { j->cap = 0; g_have_ref = 0; return 0; }
    }
    memcpy(j->data, MEM_RAM_PTR(ptr), used);
    j->len = used;
    j->seq_len = 0;
    if (back && mn_span(ptr - back, sizeof j->seq)) {
        memcpy(j->seq, MEM_RAM_PTR(ptr - back), sizeof j->seq);
        j->seq_len = sizeof j->seq;
    }
    j->dest = od[8];
    j->bytes = bytes;
    j->pp = pp;
    j->field = g_field;
    if (mode == MN_AHEAD) {  /* the worker is about to be needed: the platform may give it CPU time first */
        g_job_field = g_field;
        if (!g_wk_hot && g_wk_busy) { g_wk_hot = 1; g_wk_busy(1, g_field); }
    }
    if (mode == MN_DEFERRED) memset(MEM_RAM_PTR(od[8]), 0xA5, bytes);  /* poison: an early read would show */
    mn_barrier();
    g_q_head = g_q_head + 1;
    mn_barrier(); /* the head is seen before the kick: a worker that is on its way to sleep finds this job, or is woken for it */
    if (mode == MN_SYNC) mn_worker_run();
    else if (mode == MN_AHEAD) { if (g_wk_kick) g_wk_kick(); else mn_worker_run(); }
    /* a buffer over watched code: the picture lands now (the code watch below must come after its bytes); so does every
     * picture after the stop fence */
    if ((watched || g_stop_fenced) && mode != MN_SYNC) mn_wait_done(g_q_head - 1);
    /* what the call leaves besides the picture */
    memcpy(MEM_RAM_PTR(ctx + 0x1E8u), od, 48);
    const u32 end = od[8] + bytes;
    memcpy(MEM_RAM_PTR(ctx + 0x208u), &end, 4);
    memcpy(MEM_RAM_PTR(od[9]), MEM_RAM_PTR(ctx + 0x198u), 48);
    memcpy(MEM_RAM_PTR(r6), &used, 4);
    /* the code watch sees these host stores as the guest's (mem_code_write_range: a store into every byte; nothing
     * when no line there is watched): it may then empty the front cache, which changes no guest state */
    if (watched) mem_code_write_range(od[8] & (RAM_SIZE - 1), bytes);
    mem_code_write_range((ctx + 0x1E8u) & (RAM_SIZE - 1), 48);  /* (0x208's word is inside) */
    mem_code_write_range(od[9] & (RAM_SIZE - 1), 48);
    mem_code_write_range(r6 & (RAM_SIZE - 1), 4);
    g_rs.pictures++;
    return 1;
}

static void mn_call(Sh4 *c) {
    /* The front cache keeps this entry until a store into watched code, and the bytes movie_native_lookup compared are
     * not watched: compare them again, as the interpreter's way here (movie_native_interp) does every time. */
    if (!code_is(c->pc, MN_CALL_FNV, 16)) { sh4_step1_body(c); return; }
    const int mode = mn_mode();
    if (mode == MN_SHADOW) { mn_call_shadow(c); return; }
    if (mode >= MN_SYNC && mn_call_job(c, mode)) {
        c->mem_stores++;
        c->r[0] = 0;
        c->pc = c->pr;
        c->slice_left -= MN_COST;
        g_native_insns += MN_COST;
        return;
    }
    if (mode >= MN_SYNC) { g_fallback++; g_rs.fallbacks++; g_have_ref = 0; }
    sh4_step1_body(c);  /* the game's decoder */
}
/* SFD's late-picture skip (a start-code search instead of a decode): counted only. */
#define MN_SKIP 0x8CED801Cu
#define MN_SKIP_FNV 0xA52E6FACu   /* FNV-1a of its first 16 bytes */
static void mn_skip_count(Sh4 *c) { g_skips++; g_rs.drops++; sh4_step1_body(c); }

int movie_native_lookup(u32 pc, RecompFront *fe) {
    if (pc == MN_CALL && mn_mode() != MN_OFF && code_is(pc, MN_CALL_FNV, 16)) {
        fe->n = 1;
        fe->fn = mn_call;
        return 1;
    }
    if (pc == MN_SKIP && mn_mode() != MN_OFF && code_is(pc, MN_SKIP_FNV, 16)) {
        fe->n = 1;                      /* SFD drops a late picture: counted */
        fe->fn = mn_skip_count;
        return 1;
    }
    if (g_movie_native <= 0) return 0;  /* the test hooks only when asked for (host SA_MOVIE_NATIVE) */
    if (pc == MN_RET && g_movie_native == MN_SHADOW && code_is(pc, MN_RET_FNV, 8)) {
        fe->n = 1;
        fe->fn = mn_ret_shadow;
        return 1;
    }
    return 0;
}

int movie_native_interp(Sh4 *c) {
    if (mn_mode() == MN_OFF || !code_is(c->pc, MN_CALL_FNV, 16)) return 0;
    mn_call(c);
    return 1;
}

u32 movie_native_pictures(void) { return (u32)(g_rs.pictures + g_rs.fallbacks); }

void movie_native_report(void) {
    if (g_movie_native <= 0 && !g_rs.pictures && !g_rs.fallbacks) return;
    dc_log("mn: summary calls %llu pictures %llu fails %llu compared %llu exact %llu consumed-mismatch %llu "
           "max %d psnr min %.2f mean %.2f native %.0f us/pic pack %.0f us/pic no-seq %llu seq-headers %llu size-bad %llu fallback %llu skips %llu scan-bad %llu\n",
           (unsigned long long)g_st.calls, (unsigned long long)g_st.pictures, (unsigned long long)g_st.fails,
           (unsigned long long)g_st.n_cmp, (unsigned long long)g_st.n_exact, (unsigned long long)g_st.bad_consumed,
           g_st.max_max, g_st.psnr_min, g_st.n_cmp ? g_st.psnr_sum / g_st.n_cmp : 0.0,
           g_st.pictures ? (double)g_st.us_native / g_st.pictures : 0.0,
           g_st.pictures ? (double)g_st.us_pack / g_st.pictures : 0.0, (unsigned long long)g_back_fail, (unsigned long long)g_seq_seen, (unsigned long long)g_size_bad,
           (unsigned long long)g_fallback, (unsigned long long)g_skips, (unsigned long long)g_scan_bad);
    dc_log("mn: jobs pictures %llu drops %llu fallbacks %llu failures %llu fence waits %llu (%.1f ms) worker %.1f ms\n",
           (unsigned long long)g_rs.pictures, (unsigned long long)g_rs.drops, (unsigned long long)g_rs.fallbacks, (unsigned long long)g_rs.failures,
           (unsigned long long)g_rs.fence_waits, g_rs.fence_us / 1000.0, g_rs.worker_us / 1000.0);
}

/* ---- the console movie bench (movie_native.h) --------------------------------------------------- */

int mn_demux_video(const u8 *ps, u32 n, u8 **es, u32 *es_len) {
    *es = NULL;
    *es_len = 0;
    plm_buffer_t *b = plm_buffer_create_with_memory((uint8_t *)ps, n, 0);
    if (!b) return 0;
    plm_demux_t *dm = plm_demux_create(b, 1);
    if (!dm) { plm_buffer_destroy(b); return 0; }
    u8 *out = (u8 *)malloc(n);
    u32 len = 0;
    plm_packet_t *pk;
    while (out && (pk = plm_demux_decode(dm)) != NULL) {
        if (pk->type != PLM_DEMUX_PACKET_VIDEO_1 || len + pk->length > n) continue;
        memcpy(out + len, pk->data, pk->length);
        len += (u32)pk->length;
    }
    plm_demux_destroy(dm);
    if (!len) { free(out); return 0; }
    *es = out;
    *es_len = len;
    return 1;
}

/* What the app does with a picture after the decode: the 384-byte macroblocks into
 * the game's buffer (mn_pack_mb), the YUV converter's scan-order UYVY into VRAM (ta.c), and the
 * movie texture's straight decode into the PICA layout (pvr_tex.c, pvr_tex_decode_yuv_pica_part). */
#define MNB_VRAM 0x00600000u  /* a scratch texture address (the VRAM bytes there are put back after) */
static void mn_bench_convert(MnDec *d, u8 *mb, u32 *tex) {
    static PvrFrame f;
    mn_pack_mb(d, mb);
    const int mbw = d->v->mb_width, mbh = d->v->mb_height, line = mbw * 32;
    for (int my = 0; my < mbh; my++)
        for (int mx = 0; mx < mbw; mx++) {
            const u8 *in = mb + (my * mbw + mx) * 384;
            for (int r = 0; r < 16; r++) {
                const u8 *u = in + (r >> 1) * 8, *v = u + 64;
                const u8 *y = in + 128 + ((r >> 3) * 2) * 64 + (r & 7) * 8;
                u8 *o = g_vram + MNB_VRAM + (u32)(my * 16 + r) * (u32)line + (u32)mx * 32;
                for (int c = 0; c < 16; c += 2) {
                    const u8 *yy = c < 8 ? y + c : y + 64 + (c - 8);
                    o[c * 2 + 0] = u[c >> 1];
                    o[c * 2 + 1] = yy[0];
                    o[c * 2 + 2] = v[c >> 1];
                    o[c * 2 + 3] = yy[1];
                }
            }
        }
    PVR_REG(&f, 0x005F80E4u) = (u32)(mbw * 16 / 32);                     /* TEXT_CONTROL stride: 320 */
    const u32 tcw = (3u << 27) | (1u << 26) | (1u << 25) | (MNB_VRAM >> 3);  /* YUV422, scan order, stride */
    const u32 tsp = (6u << 3) | 6u;                                        /* 512 x 512 */
    pvr_tex_decode_yuv_pica_part(&f, tcw, tsp, tex, (u32)(mbw * 16), (u32)(mbh * 16));
}

u32 mn_bench_es(const u8 *es, u32 n, u32 max_pics, u64 (*clk)(void), MnBenchRes *r) {
    r->n = 0;
    MnDec *d = mn_create();
    u8 *mb = (u8 *)malloc(1600u * 384u);
    u32 *tex = (u32 *)malloc(512u * 512u * 4u);
    const u32 vbytes = 512u * 1024u;
    u8 *vsave = (u8 *)malloc(vbytes);
    if (!d || !mb || !tex || !vsave) { if (d) mn_destroy(d); free(mb); free(tex); free(vsave); return 0; }
    memcpy(vsave, g_vram + MNB_VRAM, vbytes);
    u32 pos = 0;
    if (max_pics > MNB_MAX) max_pics = MNB_MAX;
    while (pos < n && r->n < max_pics) {
        int type = 0, tref = 0;
        u64 t0 = clk();
        int used = mn_decode_picture(d, es + pos, n - pos, &type, &tref);
        u64 t1 = clk();
        if (used <= 0 || !d->last || d->v->mb_size > 1600) break;
        pos += (u32)used;
        mn_bench_convert(d, mb, tex);
        u64 t2 = clk();
        r->type[r->n] = (u8)type;
        r->dec_us[r->n] = (u32)(t1 - t0);
        r->conv_us[r->n] = (u32)(t2 - t1);
        r->n++;
    }
    memcpy(g_vram + MNB_VRAM, vsave, vbytes);
    mn_destroy(d);
    free(mb); free(tex); free(vsave);
    return r->n;
}

/* A movie file's first max_bytes from the disc (gd layer), demuxed. */
int mn_bench_load(const char *dir, const char *name, u32 max_bytes, u8 **es, u32 *es_len) {
    u32 lba, sz;
    int is_dir;
    *es = NULL;
    if (!gd_iso_root(&lba, &sz) || !gd_iso_find(lba, sz, dir, &lba, &sz, &is_dir) || !is_dir) return 0;
    if (!gd_iso_find(lba, sz, name, &lba, &sz, &is_dir) || is_dir) return 0;
    if (sz > max_bytes) sz = max_bytes;
    u32 sectors = (sz + 2047) / 2048;
    u8 *ps = (u8 *)malloc((size_t)sectors * 2048);
    if (!ps) return 0;
    int ok = gd_read_sectors(lba + 150, sectors, ps) && mn_demux_video(ps, sectors * 2048, es, es_len);
    free(ps);
    return ok;
}

static int cmp_u32(const void *a, const void *b) {
    u32 x = *(const u32 *)a, y = *(const u32 *)b;
    return x < y ? -1 : x > y;
}

/* Summary (and with per_pic every picture) through dc_log: ms per picture, decode alone and with the
 * conversion, mean / median / 95th percentile / max, and the mean by picture type. */
void mn_bench_log(const char *what, const MnBenchRes *r, int per_pic) {
    static u32 tmp[MNB_MAX];
    if (!r->n) { dc_log("mnbench: %s: no pictures\n", what); return; }
    for (int k = 0; k < 2; k++) {
        double sum = 0, st[4] = {0, 0, 0, 0};
        u32 sn[4] = {0, 0, 0, 0};
        for (u32 i = 0; i < r->n; i++) {
            u32 t = r->dec_us[i] + (k ? r->conv_us[i] : 0);
            tmp[i] = t;
            sum += t;
            st[r->type[i] & 3] += t;
            sn[r->type[i] & 3]++;
        }
        qsort(tmp, r->n, sizeof tmp[0], cmp_u32);
        dc_log("mnbench: %s %s: %u pictures, mean %.2f ms, median %.2f, p95 %.2f, max %.2f; I %.2f (%u) P %.2f (%u) B %.2f (%u)\n",
               what, k ? "decode+convert" : "decode", (unsigned)r->n, sum / r->n / 1000.0, tmp[r->n / 2] / 1000.0,
               tmp[r->n * 95 / 100] / 1000.0, tmp[r->n - 1] / 1000.0, sn[1] ? st[1] / sn[1] / 1000.0 : 0.0, (unsigned)sn[1],
               sn[2] ? st[2] / sn[2] / 1000.0 : 0.0, (unsigned)sn[2], sn[3] ? st[3] / sn[3] / 1000.0 : 0.0, (unsigned)sn[3]);
    }
    if (per_pic)
        for (u32 i = 0; i < r->n; i++)
            dc_log("mnpic: %s %u %c dec %.2f conv %.2f\n", what, (unsigned)i, " IPB"[r->type[i] & 3], r->dec_us[i] / 1000.0,
                   r->conv_us[i] / 1000.0);
}

#endif /* MOVIE_NATIVE_ON */

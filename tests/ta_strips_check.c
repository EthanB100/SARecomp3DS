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
#include TA_SRC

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
static int g_delay;                 /* modes 4, 5: the job protocol: the frame is completed and released at the next render */
static const PvrFrame *g_held;
static void report(const PvrFrame *f);
static void hook(const PvrFrame *f) {
    if (!g_delay) { report(f); return; }
    if (g_held) { report(g_held); ta_frame_release(g_held); }
    g_held = f;
}
static void report(const PvrFrame *f) {
    if (g_delay) ta_frame_order(f);
    u32 h = 2166136261u;
    h = fnv(h, f->verts, (size_t)f->ntris * 3 * sizeof(PvrVert));
    h = fnv(h, f->tri_poly, (size_t)f->ntris * 4);
    h = fnv(h, f->order, (size_t)(f->n_opaque + f->n_punch + f->n_trans) * 4);
    h = fnv(h, &f->vert_zmin, 4);
    h = fnv(h, &f->vert_zmax, 4);
    u32 np = 0;
    for (u32 t = 0; t < f->ntris; t++) if (f->tri_poly[t] + 1 > np) np = f->tri_poly[t] + 1;
    for (u32 i = 0; i < np; i++) { const PvrPoly *q = &f->polys[i]; h = fnv(h, q, 18); h = fnv(h, q->clip, 8); }
    u32 b, vb, fl, dr;
    ta_mem_stats(&b, &vb, &fl, &dr);
    printf("render %u tris %u op %u pt %u tr %u hash %08X irq %08X ring %08X bytes %u dropped %u fb %u\n", g_renders++,
           f->ntris, f->n_opaque, f->n_punch, f->n_trans, h, g_irq, ring_hash(), b, dr, g_frame_bytes);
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
static int g_mode;
/* the FIFO as ta_area_write feeds it: the state hash (32-byte stream units, as dc_ta_hash_fifo) first */
static void fifo(const u32 *w, u32 words) {
    if (g_state_extra) for (u32 i = 0; i + 8 <= words; i += 8) dc_ta_hash_fifo(w + i);
    ta_fifo_write(0x10000000u, (const u8 *)w, words * 4);
}
static u32 g_pend[8 * 4096];        /* modes 2, 3, 5: the stream collected, sent in chunks */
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
    if (g_mode >= 2 && g_mode != 4) {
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

int main(int argc, char **argv) {
    int iters = argc > 1 ? atoi(argv[1]) : 2000;
    g_mode = argc > 2 ? atoi(argv[2]) : 0;
    if (argc > 3) { /* a seed: another stream (the same for every mode) */
        rs = rs * 2654435761u + (u32)atoi(argv[3]) * 40503u + 1u;
        rs2 = rs2 * 2246822519u + (u32)atoi(argv[3]) * 7u + 3u;
        if (!rs) rs = 1;
        if (!rs2) rs2 = 1;
    }
    g_vram = calloc(VRAM_SIZE, 1);
    g_ram = calloc(RAM_SIZE, 1);
    g_pvr_render_hook = hook;
    g_delay = g_mode == 4 || g_mode == 5;
    g_ta_job_deferred = g_delay;
    g_ta_defer = g_mode == 3 ? 2 : (g_mode == 2 || g_mode == 5) ? 1 : 0;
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
            u32 lt = rnd() % 5;
            int polys = 1 + rnd() % (it % 10 == 0 ? 2000 : 20);
            for (int p = 0; p < polys; p++) {
                u32 g[16];
                for (int i = 0; i < 16; i++) g[i] = rfloat();
                u32 pc = pcws[rnd() % (sizeof pcws / sizeof pcws[0])];
                int sprite = (rnd() % 12) == 0;
                g[0] = (sprite ? 0xA0000000u : 0x80000000u) | (lt << 24) | pc;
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
                        w[0] = 0xE0000000u | ((v == nv - 1) ? 0x10000000u : 0) | (rnd() & 0x0F000000u);
                    }
                }
                u32 start = 0;
                int batch = g_mode == 1 && vsz == 32 && ta_strip_fast();
                if (batch && rnd2() % 8 == 0) { send_vertex(g_buf[0]); start = 1; }
                if (batch) {
                    /* the strips after `start` (the first one shortened by the vertex already sent) */
                    u32 lens[64], k = 0, acc = 0;
                    for (u32 j = 0; j < ns; j++) { u32 L = g_len[j]; if (acc < start) { u32 d = start - acc < L ? start - acc : L; L -= d; acc += d; } if (L) lens[k++] = L; }
                    if (k && ta_strips((const u32 (*)[8])g_buf[start], lens, k)) g_batched++;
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
            }
            u32 e[8] = {0};
            send(e, 8);
        }
        flush_pend();
        if (rnd() % 3) ta_start_render();
    }
    flush_pend();
    if (g_held) { report(g_held); ta_frame_release(g_held); g_held = NULL; }
    printf("hashed %08X ring %08X\n", g_hashed, ring_hash());
    fprintf(stderr, "mode %d: batched %llu, refused %llu, refused with ta_strip_fast() false %llu\n", g_mode,
            (unsigned long long)g_batched, (unsigned long long)g_refused, (unsigned long long)g_nofast);
    return 0;
}

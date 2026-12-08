/* Closing the card file for the session (source/core/hw/vmu_store.c vmu_store_close_step; the 3DS's first warp,
 * source/platform/3ds/vmu_sd.c vmu_sd_freeze): the real store on a fake VMU and in-memory files with injectable write
 * failures, driven in the platform's order (vmu_sd.c: in a field, the warp's freeze at the boundary first, then
 * vmu_sd_frame: vmu_store_frame, then vmu_store_close_step while waiting; nothing once closed; saving gone off closes
 * the file).
 *
 * The property (vmu_store.h): after the close is asked, the file holds either the complete save the game was writing
 * then (P) or the last complete save from before (O); never a mixture (M), never a save the game starts after the
 * close (W); no file write after the close; and never worse than the old freeze of ea27da8 (one flush at the warp, then
 * closed at once). Every save writes its blocks into the image at its own places, so a part-written save reads as M.
 * Named cases first (the review's and the checks' of ce245ba, in the platform's order), then a sweep: four kinds of
 * save (ended by the FAT block with gaps of 1 and 4 frames, ended by the quiet rule, a hypothetical 40-frame pause
 * inside), the warp at every frame from before the save to after it, 0 to 3 failing writes from the warp on, W
 * starting 1 or 40 frames after the close, against the old freeze. Prints one OK or FAIL line last; exit code =
 * failures. */
#include "core/hw/vmu_store.h"
#include "core/hw/vmu.h"

#include <stdio.h>
#include <string.h>

#define NB 12 /* blocks of one save (a main-file save: 12) */

/* ---- a fake VMU: a save of tag t writes byte 2+i for its block i; the last block sets "finished" ---- */
static u8 g_img[VMU_SIZE];
static u32 g_wr;
static int g_fin;
void vmu_plug(int p) { (void)p; }
int vmu_plugged(void) { return 1; }
void vmu_reset(void) {}
void vmu_format(u8 *img) { memset(img, 0, VMU_SIZE); img[0] = 0x55; }
int vmu_image_ok(const u8 *img, u32 size) { return size == VMU_SIZE && img[0] == 0x55; }
void vmu_set_image(const u8 *img) { if (img) memcpy(g_img, img, VMU_SIZE); else vmu_format(g_img); }
const u8 *vmu_image(void) { return g_img; }
u32 vmu_writes(void) { return g_wr; }
static u32 fnv(const u8 *p) {
    u32 h = 2166136261u;
    for (u32 i = 0; i < VMU_SIZE; i++) h = (h ^ p[i]) * 16777619u;
    return h;
}
u32 vmu_hash(void) { return fnv(g_img); }
u32 vmu_hash_of(const u8 *img) { return fnv(img); }
int vmu_save_finished(void) { return g_fin; }
static void game_block(u8 t, int i, int fat) {
    g_img[2 + i] = t;
    g_wr++;
    g_fin = fat;
}

/* ---- the files ---- */
static u8 files[VS_NFILES][VMU_SIZE];
static int have[VS_NFILES];
static int fail_writes;   /* the next N writes of VS_TMP fail */
static int conflict_at;   /* >0: the file is changed outside the session before the write of that frame */
static int writes_after;  /* file writes after the close */
static int closed, waiting, rw_open;
static u32 since, now;
static int rd(int f, u8 *b) {
    if (!have[f]) return VS_MISSING;
    if (b) memcpy(b, files[f], VMU_SIZE);
    return VS_OK;
}
static int wr(int f, const u8 *img) {
    if (closed) writes_after++;
    if (f == VS_TMP && fail_writes > 0) { fail_writes--; have[f] = 0; return 0; }
    memcpy(files[f], img, VMU_SIZE);
    have[f] = 1;
    return 1;
}
static int cm(void) {
    if (closed) writes_after++;
    memcpy(files[VS_BIN], files[VS_TMP], VMU_SIZE);
    have[VS_BIN] = 1;
    have[VS_TMP] = 0;
    return 1;
}
static const char *nmf(int f) { static const char *n[] = {"bin", "tmp", "bak"}; return n[f]; }
static int quiet_log;
static void lg(int a, const char *m) { if (!quiet_log) printf("    store%s: %s\n", a ? "!" : "", m); }
static const VmuStoreIo io = {rd, wr, cm, nmf, lg, NULL};

/* ---- the platform: vmu_sd.c's protocol (new), or ea27da8's freeze (old: one flush, closed at once) ---- */
#define WAIT_MAX 600u
static int old_model;
static u32 closed_at;
static int last_step;
static void do_close(u32 frame, int r) { closed = 1; waiting = 0; closed_at = frame; last_step = r; }
static void sd_frame(u32 frame) {
    if (closed) return;
    if (conflict_at && frame == (u32)conflict_at) files[VS_BIN][0x100] ^= 1; /* another program wrote the file */
    if (!vmu_store_rw()) { if (waiting) do_close(frame, -2); return; }
    vmu_store_frame(frame);
    if (waiting) {
        int r = vmu_store_close_step(frame, since, WAIT_MAX);
        if (r != VS_CLOSE_WAIT) do_close(frame, r);
    }
}
static void sd_freeze(u32 frame) {
    if (closed || waiting) return;
    if (old_model) { vmu_store_flush(frame, 0); do_close(frame, -1); return; }
    if (!vmu_store_rw()) { do_close(frame, -2); return; }
    since = frame;
    int r = vmu_store_close_step(frame, frame, WAIT_MAX);
    if (r == VS_CLOSE_WAIT) waiting = 1;
    else do_close(frame, r);
}

/* A field: the game's block writes of this field happened (the caller), the boundary (the warp's freeze), then
 * vmu_sd_frame. */
static void field(u32 f, u32 warp_at) {
    if (f == warp_at) sd_freeze(f);
    sd_frame(f);
}

static void setup(int rw) {
    memset(have, 0, sizeof have);
    g_wr = 0;
    g_fin = 0;
    closed = waiting = 0;
    fail_writes = writes_after = conflict_at = 0;
    closed_at = 0;
    last_step = -9;
    vmu_format(g_img);
    for (int i = 0; i < NB; i++) g_img[2 + i] = 'O';
    memcpy(files[VS_BIN], g_img, VMU_SIZE);
    have[VS_BIN] = 1;
    vmu_store_open(&io, rw);
    rw_open = rw;
}
/* the file's save: P, O, W (all NB blocks one tag) or M (a mixture) */
static char held(void) {
    if (!have[VS_BIN]) return '-';
    char t = (char)files[VS_BIN][2];
    for (int i = 1; i < NB; i++)
        if (files[VS_BIN][2 + i] != (u8)t) return 'M';
    return t;
}
/* after the close: the game saves W (NB blocks, the FAT block last) and runs on for 1,000 frames */
static u32 after(u32 f) {
    for (int i = 0; i < NB; i++) game_block('W', i, i == NB - 1), sd_frame(f++);
    for (u32 end = f + 1000; f < end; f++) sd_frame(f);
    return f;
}

static int fails, cases;
static void expect(const char *name, char want, u32 want_closed, int want_step) {
    char got = held();
    int ok = got == want && closed && closed_at == want_closed && last_step == want_step && !writes_after;
    printf("  %s %s: file holds %c (want %c), closed at %lu (want %lu), step %d (want %d), writes after %d\n",
           ok ? "ok  " : "FAIL", name, got, want, (unsigned long)closed_at, (unsigned long)want_closed, last_step,
           want_step, writes_after);
    cases++;
    if (!ok) fails++;
}

/* P's blocks at frames first..first+NB-1 (one a frame), the last one completes the FAT block unless quiet */
static u32 save_p(u32 first, u32 warp_at, int quiet) {
    u32 f = first;
    for (int i = 0; i < NB; i++, f++) {
        game_block('P', i, !quiet && i == NB - 1);
        field(f, warp_at);
    }
    return f;
}

static void named(void) {
    u32 f;
    printf("A: the warp in the middle of the player's save, which ends with its FAT block\n");
    setup(1);
    f = save_p(1, 5, 0);
    after(f);
    expect("A", 'P', 12, VS_CLOSE_NOW); /* vmu_store_frame wrote it at 12, the close step found nothing to write */

    printf("A2: the warp in the field of P's first block\n");
    setup(1);
    f = save_p(1, 1, 0);
    after(f);
    expect("A2", 'P', 12, VS_CLOSE_NOW);

    printf("A3: P's FAT block in the warp's own field: the close step writes it, then closed\n");
    setup(1);
    f = save_p(1, 12, 0);
    after(f);
    expect("A3", 'P', 12, VS_CLOSE_WROTE);

    printf("B: the same as A, P's first write fails: the close's one attempt in the same frame writes it\n");
    setup(1);
    for (f = 1; f <= 4; f++) game_block('P', (int)f - 1, 0), field(f, 0);
    fail_writes = 1;
    f = 5;
    for (int i = 4; i < NB; i++, f++) game_block('P', i, i == NB - 1), field(f, 5);
    after(f);
    expect("B", 'P', 12, VS_CLOSE_WROTE);

    printf("B2: both writes of P fail: the file keeps O, no retry\n");
    setup(1);
    fail_writes = 2;
    f = save_p(1, 5, 0);
    after(f);
    expect("B2", 'O', 12, VS_CLOSE_WROTE);

    printf("C: P finished and its write failed before the warp (a retry waits); the close tries once, it fails\n");
    setup(1);
    fail_writes = 1;
    f = save_p(1, 0, 0);
    for (; f < 20; f++) field(f, 0);
    fail_writes = 1;
    field(20, 20);
    after(21);
    expect("C", 'O', 20, VS_CLOSE_WROTE);

    printf("C2: the same, the close's attempt works\n");
    setup(1);
    fail_writes = 1;
    f = save_p(1, 0, 0);
    for (; f < 20; f++) field(f, 0);
    field(20, 20);
    after(21);
    expect("C2", 'P', 20, VS_CLOSE_WROTE);

    printf("D: the game writes every frame past the wait's limit: closed at the limit, nothing written\n");
    setup(1);
    for (f = 1; f <= 5 + WAIT_MAX + 50; f++) game_block('P', (int)(f % NB), 0), field(f, 5);
    after(f);
    expect("D", 'O', 5 + WAIT_MAX, VS_CLOSE_CAP);

    printf("E: no save under way: closed at once\n");
    setup(1);
    for (f = 1; f <= 50; f++) field(f, 50);
    after(51);
    expect("E", 'O', 50, VS_CLOSE_NOW);

    printf("F: the save under way ends without its FAT block: the quiet rule ends it 30 frames later, NOT written\n");
    setup(1);
    f = save_p(1, 5, 1);
    for (; f <= 60; f++) field(f, 0);
    after(f);
    expect("F", 'O', 12 + VS_QUIET, VS_CLOSE_QUIET);

    printf("F2: the same, a HOME flush and the exit's flush inside the quiet window and after it write nothing\n");
    setup(1);
    f = save_p(1, 5, 1);
    for (; f <= 60; f++) {
        if (f == 20 || f == 12 + VS_QUIET) vmu_store_flush(f, f != 20); /* HOME inside the window, the exit at its end */
        field(f, 0);
    }
    after(f);
    expect("F2", 'O', 12 + VS_QUIET, VS_CLOSE_QUIET);

    printf("F3: a quiet-ended save whose writes would fail: not written, no attempt at all\n");
    setup(1);
    fail_writes = 3;
    f = save_p(1, 5, 1);
    for (; f <= 60; f++) field(f, 0);
    int unused = fail_writes;
    after(f);
    expect("F3", 'O', 12 + VS_QUIET, VS_CLOSE_QUIET);
    if (unused != 3) { printf("  FAIL F3: %d write attempts\n", 3 - unused); fails++; }

    printf("F4: a save that ended by the quiet rule BEFORE the warp: written once at the close (the store's own rule)\n");
    setup(1);
    fail_writes = 5; /* every write before the warp fails: the backoff waits */
    f = save_p(1, 0, 1);
    for (; f < 70; f++) field(f, 0);
    fail_writes = 0;
    field(70, 70);
    after(71);
    expect("F4", 'P', 70, VS_CLOSE_WROTE);

    printf("G: P written before the warp, a W-like save starts the frame after the close\n");
    setup(1);
    f = save_p(1, 0, 0);
    field(f, f);
    u32 c = f;
    after(f + 1);
    expect("G", 'P', c, VS_CLOSE_NOW);

    printf("H: saving off (read-only open): nothing is written, closed at once\n");
    setup(0);
    f = save_p(1, 5, 0);
    after(f);
    expect("H", 'O', 5, -2);

    printf("H2: saving goes off during the wait (the file was changed outside): closed at the next frame\n");
    setup(1);
    conflict_at = 12;
    f = save_p(1, 5, 0);
    after(f);
    expect("H2", 'O', 12, VS_CLOSE_NOW);
}

/* ---- the sweep ---- */
enum { K_FAT1, K_FAT4, K_QUIET, K_PAUSE, K_N };
static const char *const k_kind[K_N] = {"FAT-ended, 1 frame apart", "FAT-ended, 4 frames apart", "quiet-ended",
                                        "a 40-frame pause inside"};
/* one run: P of kind k starting at frame 100, the warp at frame w, nfail writes failing from the warp on, W started
 * wgap frames after the close (or after the warp in the old model); returns the file's save */
static char sweep_run(int k, u32 w, int nfail, u32 wgap, int old) {
    old_model = old;
    setup(1);
    u32 f = 1, blk[NB];
    u32 t = 100;
    for (int i = 0; i < NB; i++) {
        blk[i] = t;
        t += k == K_FAT4 ? 4 : 1;
        if (k == K_PAUSE && i == 5) t += 40;
    }
    int nextb = 0;
    u32 wstart = 0;
    int wb = 0;
    for (; f < 1500; f++) {
        while (nextb < NB && blk[nextb] == f) {
            game_block('P', nextb, k != K_QUIET && nextb == NB - 1);
            nextb++;
        }
        if (f == w) fail_writes = nfail;
        if ((closed || (old && f > w)) && !wstart) wstart = f + wgap;
        if (wstart && f >= wstart && wb < NB) { game_block('W', wb, wb == NB - 1); wb++; }
        field(f, w);
    }
    old_model = 0;
    return held();
}

static void sweep(void) {
    quiet_log = 1;
    static const u32 gaps[] = {1, 40};
    int n = 0, bad = 0;
    for (int k = 0; k < K_N; k++) {
        int kb = 0, mix_new = 0, mix_old = 0, better = 0;
        for (u32 w = 90; w < 260; w++)
            for (int nf = 0; nf <= 3; nf++)
                for (int g = 0; g < 2; g++) {
                    char a = sweep_run(k, w, nf, gaps[g], 0);
                    int after_w = writes_after;
                    char b = sweep_run(k, w, nf, gaps[g], 1);
                    n++;
                    int rank_a = a == 'P' ? 2 : a == 'O' ? 1 : 0, rank_b = b == 'P' ? 2 : b == 'O' ? 1 : 0;
                    mix_new += a == 'M';
                    mix_old += b == 'M';
                    better += rank_a > rank_b;
                    /* the property: P or O (a mixture only where the old freeze gives the same mixture: the pause
                     * inside a save, which the store itself takes for the save's end), no W, nothing after the close,
                     * never worse than the old freeze */
                    int ok = a != 'W' && !after_w && rank_a >= rank_b && (a != 'M' || (k == K_PAUSE && b == 'M'));
                    if (!ok) {
                        if (kb < 5)
                            printf("  FAIL sweep %s: warp %lu, %d failing writes, W %lu after: new %c, old %c, writes "
                                   "after the close %d\n", k_kind[k], (unsigned long)w, nf, (unsigned long)gaps[g], a, b,
                                   after_w);
                        kb++;
                    }
                }
        printf("  %s sweep, %s: %d runs wrong; mixtures new %d old %d; better than the old freeze in %d\n",
               kb ? "FAIL" : "ok  ", k_kind[k], kb, mix_new, mix_old, better);
        bad += kb != 0;
    }
    quiet_log = 0;
    cases += K_N;
    fails += bad;
    printf("  sweep: %d runs against the old freeze\n", n);
}

int main(void) {
    named();
    sweep();
    if (fails) printf("%d of %d cases wrong\n", fails, cases);
    else printf("%d cases: the file holds P or O and is never written after the close\n", cases);
    return fails;
}

/* The card file's copy before the first skip of a session on the player's own save (source/core/hw/vmu_store.c
 * vmu_store_copy; the 3DS's vmu_sd_skip_copy): the real store on a fake VMU and in-memory files with the 3DS's file
 * steps (a move deletes its target, then renames) and injectable faults: a failing or damaged write, a failing read,
 * a failing or damaged move, a power cut after every single file operation. The rules (vmu_store.h): once a session;
 * only the file, as this session last saw or wrote it; a copy that already holds it kept; the new copy written and
 * read back before the older generation goes; a half file only
 * ever under the temporary name; a new card, saving off, read-only or no copies: nothing to copy. After a power cut
 * the next session's copy works and the generations are whole. Prints one OK or FAIL line last; exit code =
 * failures. */
#include "core/hw/vmu_store.h"
#include "core/hw/vmu.h"

#include <setjmp.h>
#include <stdio.h>
#include <string.h>

/* ---- a fake VMU ---- */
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
/* a save of tag t: every block writes the tag into its own bytes; the last completes the FAT block */
static void game_block(u8 t, int i, int fat) {
    g_img[2 + i] = t;
    g_wr++;
    g_fin = fat;
}

/* ---- the files: each a whole image tagged in byte 1 (X the player's file, A and B the copies of earlier sessions),
 * or a half file ('h') ---- */
static u8 files[VS_NFILES][VMU_SIZE];
static int have[VS_NFILES];
static int ops, cut_at;            /* file operations that change something; a power cut after cut_at of them */
static int fail_write[VS_NFILES];  /* the next N writes of the file fail */
static int bad_write[VS_NFILES];   /* the next write of the file reads back damaged */
static int fail_move_to[VS_NFILES]; /* the next move to the file fails (after its delete, as the 3DS can) */
static int bad_move_to[VS_NFILES]; /* the next move to the file leaves it damaged (it reads back wrong) */
static int fail_read[VS_NFILES];   /* reads of the file (that is there) fail with VS_ERROR */
static jmp_buf cut;
static void op(void) {
    if (++ops == cut_at) longjmp(cut, 1);
}
static int rd(int f, u8 *b) {
    if (!have[f]) return VS_MISSING;
    if (fail_read[f]) return VS_ERROR;
    if (b) memcpy(b, files[f], VMU_SIZE);
    return VS_OK;
}
static int wr(int f, const u8 *img) {
    if (fail_write[f] > 0) { fail_write[f]--; have[f] = 0; return 0; }
    if (cut_at && ops + 1 == cut_at) { /* the cut lands inside this write: half a file */
        memcpy(files[f], img, VMU_SIZE);
        files[f][1] = 'h';
        have[f] = 1;
    }
    op();
    memcpy(files[f], img, VMU_SIZE);
    if (bad_write[f]) { bad_write[f] = 0; files[f][VMU_SIZE - 1] ^= 0xFF; }
    have[f] = 1;
    return 1;
}
static int cm(void) {
    op();
    memcpy(files[VS_BIN], files[VS_TMP], VMU_SIZE);
    have[VS_BIN] = 1;
    have[VS_TMP] = 0;
    return 1;
}
static int mv(int from, int to) {
    have[to] = 0; /* the delete */
    op();
    if (fail_move_to[to]) { fail_move_to[to] = 0; return 0; }
    if (!have[from]) return 0;
    memcpy(files[to], files[from], VMU_SIZE);
    if (bad_move_to[to]) { bad_move_to[to] = 0; files[to][VMU_SIZE - 1] ^= 0xFF; }
    have[to] = 1;
    have[from] = 0;
    op();
    return 1;
}
static const char *nmf(int f) {
    static const char *n[] = {"bin", "tmp", "bak", "copy", "copytmp", "copyold"};
    return n[f];
}
static int quiet;
static void lg(int a, const char *m) { if (!quiet) printf("    store%s: %s\n", a ? "!" : "", m); }
static const VmuStoreIo io = {rd, wr, cm, nmf, lg, mv};
static const VmuStoreIo io_nomove = {rd, wr, cm, nmf, lg, NULL};

static void image(u8 *img, u8 tag) {
    vmu_format(img);
    img[1] = tag;
}
static char tag(int f) { return have[f] ? (char)files[f][1] : '-'; }
/* the files: the player's file X, the copies A (the session before) and B (the one before that) */
static void setup(int with_copies) {
    memset(have, 0, sizeof have);
    memset(fail_write, 0, sizeof fail_write);
    memset(bad_write, 0, sizeof bad_write);
    memset(fail_move_to, 0, sizeof fail_move_to);
    memset(bad_move_to, 0, sizeof bad_move_to);
    memset(fail_read, 0, sizeof fail_read);
    ops = cut_at = 0;
    g_wr = 0;
    g_fin = 0;
    image(files[VS_BIN], 'X');
    have[VS_BIN] = 1;
    if (with_copies) {
        image(files[VS_COPY], 'A');
        image(files[VS_COPY_OLD], 'B');
        have[VS_COPY] = have[VS_COPY_OLD] = 1;
    }
}

static int fails, cases;
static void expect(const char *name, int got, int want, const char *files_want) {
    char f[8];
    snprintf(f, sizeof f, "%c%c%c%c%c%c", tag(VS_BIN), tag(VS_TMP), tag(VS_BAK), tag(VS_COPY), tag(VS_COPY_TMP),
             tag(VS_COPY_OLD));
    int ok = got == want && !strcmp(f, files_want);
    printf("  %s %s: answer %d (want %d), files bin tmp bak copy copytmp copyold %s (want %s)\n", ok ? "ok  " : "FAIL",
           name, got, want, f, files_want);
    cases++;
    if (!ok) fails++;
}

static void named(void) {
    printf("1: a copy, then once a session\n");
    setup(1);
    vmu_store_open(&io, 1);
    int r = vmu_store_copy(100);
    int o = ops;
    expect("1", r, VS_COPY_DONE, "X--X-A");
    r = vmu_store_copy(200);
    expect("1 again", r, VS_COPY_DONE, "X--X-A");
    if (ops != o) { printf("  FAIL 1: a second call made file operations\n"); fails++; }

    printf("2: no copy before\n");
    setup(0);
    vmu_store_open(&io, 1);
    expect("2", vmu_store_copy(100), VS_COPY_DONE, "X--X--");

    printf("3: a new card, never saved: nothing to copy\n");
    setup(0);
    have[VS_BIN] = 0;
    vmu_store_open(&io, 1);
    expect("3", vmu_store_copy(100), VS_COPY_NONE, "------");

    printf("3b: a new card saved in this session: its file is copied\n");
    setup(0);
    have[VS_BIN] = 0;
    vmu_store_open(&io, 1);
    g_img[1] = 'N';
    for (int i = 0; i < 4; i++) game_block('P', i, i == 3);
    vmu_store_frame(10);
    expect("3b", vmu_store_copy(100), VS_COPY_DONE, "N--N--");

    printf("4: read-only and no copies on this platform: nothing to copy\n");
    setup(1);
    vmu_store_open(&io, 0);
    expect("4 read-only", vmu_store_copy(100), VS_COPY_NONE, "X--A-B");
    setup(1);
    vmu_store_open(&io_nomove, 1);
    expect("4 no move", vmu_store_copy(100), VS_COPY_NONE, "X--A-B");

    printf("5: the SD card full: the copy's write fails, the generations stay; tried again at the next skip\n");
    setup(1);
    vmu_store_open(&io, 1);
    fail_write[VS_COPY_TMP] = 2;
    expect("5", vmu_store_copy(100), VS_COPY_FAILED, "X--A-B");
    expect("5 again", vmu_store_copy(110), VS_COPY_FAILED, "X--A-B");
    expect("5 then", vmu_store_copy(120), VS_COPY_DONE, "X--X-A");

    printf("6: the copy reads back damaged\n");
    setup(1);
    vmu_store_open(&io, 1);
    bad_write[VS_COPY_TMP] = 1;
    r = vmu_store_copy(100);
    have[VS_COPY_TMP] = 0; /* (the damaged temporary file, under its own name only) */
    expect("6", r, VS_COPY_FAILED, "X--A-B");

    printf("7: the previous copy cannot be moved aside (its target deleted): the previous copy stays\n");
    setup(1);
    vmu_store_open(&io, 1);
    fail_move_to[VS_COPY_OLD] = 1;
    expect("7", vmu_store_copy(100), VS_COPY_FAILED, "X--AX-");
    expect("7 then", vmu_store_copy(110), VS_COPY_DONE, "X--X-A");

    printf("8: the new copy cannot be renamed: the previous one is kept aside, the next try finishes\n");
    setup(1);
    vmu_store_open(&io, 1);
    fail_move_to[VS_COPY] = 1;
    expect("8", vmu_store_copy(100), VS_COPY_FAILED, "X---XA");
    expect("8 then", vmu_store_copy(110), VS_COPY_DONE, "X--X-A");

    printf("9: the file was changed outside the session, or is missing for now: not copied\n");
    setup(1);
    vmu_store_open(&io, 1);
    files[VS_BIN][0x200] ^= 1;
    expect("9 changed", vmu_store_copy(100), VS_COPY_FAILED, "X--A-B");
    setup(1);
    vmu_store_open(&io, 1);
    have[VS_BIN] = 0;
    expect("9 missing", vmu_store_copy(100), VS_COPY_FAILED, "---A-B");

    printf("10: a save of the game under way: the file is copied, not the save; the save is written as before\n");
    setup(1);
    vmu_store_open(&io, 1);
    for (int i = 0; i < 5; i++) game_block('P', i, 0), vmu_store_frame((u32)i + 1);
    expect("10 copy", vmu_store_copy(6), VS_COPY_DONE, "X--X-A");
    for (int i = 5; i < 12; i++) game_block('P', i, i == 11), vmu_store_frame((u32)i + 1);
    int whole = have[VS_BIN];
    for (int i = 0; i < 12; i++) whole &= files[VS_BIN][2 + i] == 'P';
    int copy_x = files[VS_COPY][2] == 0 && files[VS_COPY][1] == 'X';
    cases++;
    if (!whole || !copy_x || !have[VS_BAK] || files[VS_BAK][1] != 'X') {
        printf("  FAIL 10: the save %s, the copy %s, the backup %c\n", whole ? "whole" : "NOT whole",
               copy_x ? "the file before it" : "WRONG", tag(VS_BAK));
        fails++;
    } else printf("  ok   10 save: the file holds the whole save, the copy and the backup the file before it\n");

    printf("11: after the session's own first save: the copy is the file as written\n");
    setup(1);
    vmu_store_open(&io, 1);
    for (int i = 0; i < 12; i++) game_block('Q', i, i == 11);
    vmu_store_frame(20);
    r = vmu_store_copy(30);
    int q = have[VS_COPY] && files[VS_COPY][2] == 'Q' && !memcmp(files[VS_COPY], files[VS_BIN], VMU_SIZE);
    cases++;
    if (r != VS_COPY_DONE || !q) { printf("  FAIL 11: answer %d, copy %s\n", r, q ? "ok" : "WRONG"); fails++; }
    else printf("  ok   11: the copy equals the file the session wrote\n");

    printf("12: the copy already holds the file: kept, the older generation not pushed out\n");
    setup(1);
    image(files[VS_COPY], 'X');
    vmu_store_open(&io, 1);
    expect("12", vmu_store_copy(100), VS_COPY_DONE, "X--X-B");
    /* a good file G copied, then saved damaged (D), then two more sessions with a skip and no save: G stays */
    setup(0);
    image(files[VS_BIN], 'G');
    vmu_store_open(&io, 1);
    vmu_store_copy(100);
    image(files[VS_BIN], 'D');
    vmu_store_open(&io, 1);
    vmu_store_copy(100);
    vmu_store_open(&io, 1);
    expect("12 three sessions", vmu_store_copy(100), VS_COPY_DONE, "D--D-G");

    printf("13: the previous copy cannot be read: not copied, nothing moved\n");
    setup(1);
    fail_read[VS_COPY] = 1;
    vmu_store_open(&io, 1);
    expect("13", vmu_store_copy(100), VS_COPY_FAILED, "X--A-B");

    printf("14: the renamed copy reads back damaged: not taken\n");
    setup(1);
    vmu_store_open(&io, 1);
    bad_move_to[VS_COPY] = 1;
    expect("14", vmu_store_copy(100), VS_COPY_FAILED, "X--X-A");
}

/* a power cut after every file operation of a copy, then the next session's copy */
static void cuts(void) {
    quiet = 1;
    int n_ops;
    setup(1);
    vmu_store_open(&io, 1);
    vmu_store_copy(100);
    n_ops = ops;
    int bad = 0;
    for (int k = 1; k <= n_ops + 1; k++) {
        setup(1);
        vmu_store_open(&io, 1);
        cut_at = k;
        if (!setjmp(cut)) vmu_store_copy(100);
        cut_at = 0;
        /* right after the cut: the player's file untouched; no half file under a final name; the previous copy (A)
         * or the new one (X, read back) is there */
        int okc = tag(VS_BIN) == 'X' && !have[VS_TMP] && !have[VS_BAK] && tag(VS_COPY) != 'h' && tag(VS_COPY_OLD) != 'h';
        int a = tag(VS_COPY) == 'A' || tag(VS_COPY_OLD) == 'A';
        int x = tag(VS_COPY) == 'X' || tag(VS_COPY_TMP) == 'X';
        char f[8];
        snprintf(f, sizeof f, "%c%c%c%c%c%c", tag(VS_BIN), tag(VS_TMP), tag(VS_BAK), tag(VS_COPY), tag(VS_COPY_TMP),
                 tag(VS_COPY_OLD));
        /* the next session */
        vmu_store_open(&io, 1);
        int r = vmu_store_copy(100);
        int after = r == VS_COPY_DONE && tag(VS_COPY) == 'X' && tag(VS_COPY_OLD) != 'h' && tag(VS_COPY_OLD) != '-';
        int ok = okc && (a || x) && after;
        if (!ok) {
            printf("  FAIL cut after operation %d: files %s, next session answer %d, files then %c%c%c\n", k, f, r,
                   tag(VS_COPY), tag(VS_COPY_TMP), tag(VS_COPY_OLD));
            bad++;
        }
    }
    quiet = 0;
    printf("  %s power cuts: after each of the %d file operations: the file untouched, no half file under a final name,"
           " the previous copy or the new one there, the next session's copy whole\n", bad ? "FAIL" : "ok  ", n_ops);
    cases++;
    fails += bad != 0;
}

int main(void) {
    named();
    cuts();
    if (fails) printf("%d of %d cases wrong\n", fails, cases);
    else printf("%d cases: the copy is the file, two generations, never a half file under its name\n", cases);
    return fails;
}

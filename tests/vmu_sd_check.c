/* The file that keeps the player's save on the SD card (source/platform/3ds/vmu_sd.c), itself, with the real rules
 * (source/core/hw/vmu_store.c), on a made-up SD card: vmu_close, vmu_copy and vmu_open know only the rules and model the
 * file's steps by hand, so a fault in vmu_sd.c passed them all. Here every file call can fail, done or not done, and the
 * power can go before, during and after every one of them.
 *   1. sessions that must not write: no card, benchmark, a replay with each kind of card, an SD card that does not open
 *   2. what lies on the card at the start: nothing, a file of another size, one that is listed but does not open, a backup
 *      alone, a recording's copy; the flush from another thread
 *   3. the close at the first warp, before, during and after a save, with failing calls: the save under way or the one
 *      before, and nothing written after it
 *   4. a power cut at every step of three saves and the copy before a skip, then at every step of the next start: that one
 *      begins with the save before or after, and can save again
 *   5. runs of 1 to 60 failing calls, or all of them, from every step on: some file always holds the last save or the one
 *      before, and as long as a save has not reached the card the screen says so
 *   6. the same from every step of the start on, with the player's save in its file, in a file that is listed but does not
 *      open, in a finished new file alone or in the backup alone: the game starts with it, or the player is told and nothing
 *      is written: never a blank card without a word
 *   7. the same in the copy before a skip: a skip goes on only when the copy holds the card, and the copy of before stays
 * usage: vmu_sd [stop] (stop: at the first failure). tests/run.sh vmu_sd also builds it over copies of vmu_sd.c with a fault
 * (VMU_SD_C), and each must fail. Exit 0 when all is right. */
#include <3ds.h>

#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/hw/vmu_store.h"
#ifndef VMU_SD_C
#define VMU_SD_C "../source/platform/3ds/vmu_sd.c"
#endif
#include VMU_SD_C

/* ---- the memory card in the game (vmu.c's part) ---- */
static u8 g_img[VMU_SIZE];
static u32 g_wr;
static int g_fin, g_plug;
void vmu_plug(int p) { g_plug = p; }
int vmu_plugged(void) { return g_plug; }
void vmu_reset(void) {}
void vmu_format(u8 *img) { memset(img, 0, VMU_SIZE); img[0] = 0x55; }
int vmu_image_ok(const u8 *img, u32 size) { return size == VMU_SIZE && img[0] == 0x55; }
void vmu_set_image(const u8 *img) { if (img) memcpy(g_img, img, VMU_SIZE); else vmu_format(g_img); }
const u8 *vmu_image(void) { return g_img; }
u32 vmu_writes(void) { return g_wr; }
u32 vmu_hash_of(const u8 *img) {
    u32 h = 2166136261u;
    for (u32 i = 0; i < 64; i++) h = (h ^ img[i]) * 16777619u;
    for (u32 i = 0; i < VMU_SIZE; i += 97) h = (h ^ img[i]) * 16777619u;
    return h;
}
u32 vmu_hash(void) { return vmu_hash_of(g_img); }
u32 vmu_fresh_hash(void) { static u8 b[VMU_SIZE]; vmu_format(b); return vmu_hash_of(b); }
int vmu_save_finished(void) { return g_fin; }
int vmu_log_line(char *b, u32 n, int f) { return snprintf(b, n, "vmu: line %d\n", f); }

/* ---- what else vmu_sd.c calls (hw.h) ---- */
u64 g_hw_excl;
u32 g_main_tid = 7;
static u32 g_tid = 7; /* the thread that calls */
static u64 g_tick;
u64 svcGetSystemTick(void) { return g_tick += 300000; }
Result svcGetThreadId(u32 *id, Handle h) { (void)h; *id = g_tid; return 0; }
void hwlog_printf(const char *f, ...) { (void)f; }
void dc_log(const char *f, ...) { (void)f; }
void hwlog_write(const char *s, u32 n) { (void)s; (void)n; }
void hwlog_flush(void) {}
int hwlog_put_file(const char *r, const void *a, u32 na, const void *b, u32 nb) { (void)r; (void)a; (void)na; (void)b; (void)nb; return 1; }

/* ---- the SD card ---- */
#define NFILES 12
typedef struct { int have; char name[40]; u32 size; u8 d[VMU_SIZE]; } File;
static File g_fs[NFILES];
static long g_op;                 /* file calls so far; */
static long g_cut, g_err, g_err_to; /* the one at which the power goes; those that fail */
static int g_cut_how;             /* 0 before it does anything, 1 behind it (a write: half done), 2 a write: its size, not its bytes */
static int g_err_how;             /* 0 fails without doing it, 1 does it and says it failed */
static int g_handles, g_changes, g_no_archive, g_unflushed;
static const char *g_hidden;      /* listed in the folder, "not found" when it is opened */
static struct { int used, pos; char name[40]; } g_h[32];
static jmp_buf g_power;

static Result r_notfound(void) { return (Result)(0x80000000u | 4u << 21 | 17u << 10 | 120); }
static Result r_other(void) { return (Result)(0x80000000u | 9u << 21 | 17u << 10 | 1); }
/* one call begins: 0 go on, 1 fail without doing it, 2 do it and say it failed */
static int step(void) {
    g_op++;
    if (g_op == g_cut && g_cut_how == 0) longjmp(g_power, 1);
    return g_op >= g_err && g_op <= g_err_to ? 1 + g_err_how : 0;
}
static void step_done(void) { if (g_op == g_cut && g_cut_how == 1) longjmp(g_power, 1); }
static const char *base(FS_Path p) { const char *s = strrchr((const char *)p.data, '/'); return s ? s + 1 : ""; }
static File *look(const char *n) {
    for (int i = 0; i < NFILES; i++) if (g_fs[i].have && !strcmp(g_fs[i].name, n)) return &g_fs[i];
    return NULL;
}
static File *make(const char *n) {
    for (int i = 0; i < NFILES; i++)
        if (!g_fs[i].have) { g_fs[i].have = 1; g_fs[i].size = 0; strcpy(g_fs[i].name, n); return &g_fs[i]; }
    printf("vmu_sd: the made-up card is full\n");
    exit(9);
}
static Handle h_new(const char *n) {
    for (int i = 1; i < 32; i++)
        if (!g_h[i].used) { g_h[i].used = 1; g_h[i].pos = 0; strcpy(g_h[i].name, n); g_handles++; return (Handle)i; }
    printf("vmu_sd: no handle left\n");
    exit(9);
}
static Result h_close(Handle h) {
    if (!g_h[h].used) { printf("vmu_sd: a handle closed twice\n"); exit(9); }
    g_h[h].used = 0;
    g_handles--;
    return 0;
}
FS_Path fsMakePath(int t, const void *p) { FS_Path q = {t, 0, p}; return q; }
Result FSUSER_OpenArchive(FS_Archive *a, int id, FS_Path p) { (void)id; (void)p; *a = 1; return g_no_archive ? r_other() : 0; }
Result FSUSER_OpenDirectory(Handle *h, FS_Archive a, FS_Path p) {
    (void)a; (void)p;
    if (step()) return r_other();
    *h = h_new("");
    return 0;
}
Result FSDIR_Read(Handle h, u32 *n, u32 max, FS_DirectoryEntry *e) {
    if (step()) return r_other();
    *n = 0;
    for (int *p = &g_h[h].pos; *p < NFILES && *n < max; ++*p) {
        if (!g_fs[*p].have) continue;
        const char *s = g_fs[*p].name;
        int k = 0;
        for (; s[k]; k++) e[*n].name[k] = (u16)(s[k] >= 'a' && s[k] <= 'z' ? s[k] - 32 : s[k]); /* (the card's own case) */
        e[*n].name[k] = 0;
        ++*n;
    }
    return 0;
}
Result FSDIR_Close(Handle h) { return h_close(h); }
Result FSUSER_OpenFile(Handle *h, FS_Archive a, FS_Path p, u32 flags, u32 attributes) {
    (void)a; (void)attributes;
    const int s = step();
    if (s == 1) return r_other();
    if (g_hidden && !strcmp(g_hidden, base(p))) return r_notfound();
    if (!look(base(p))) {
        if (!(flags & FS_OPEN_CREATE)) return r_notfound();
        make(base(p));
        g_changes++;
        if (!s) step_done();
    }
    if (s) return r_other();
    *h = h_new(base(p));
    return 0;
}
Result FSUSER_DeleteFile(FS_Archive a, FS_Path p) {
    (void)a;
    const int s = step();
    File *f = look(base(p));
    if (s == 1) return r_other();
    if (!f || (g_hidden && f == look(g_hidden))) return r_notfound();
    g_changes++;
    f->have = 0;
    step_done();
    return s ? r_other() : 0;
}
Result FSUSER_RenameFile(FS_Archive a, FS_Path from, FS_Archive b, FS_Path to) {
    (void)a; (void)b;
    const int s = step();
    File *f = look(base(from));
    if (s == 1) return r_other();
    if (!f) return r_notfound();
    if (look(base(to))) return r_other(); /* the 3DS never replaces a file by a rename */
    g_changes++;
    strcpy(f->name, base(to));
    step_done();
    return s ? r_other() : 0;
}
Result FSFILE_GetSize(Handle h, u64 *size) { if (step()) return r_other(); *size = look(g_h[h].name)->size; return 0; }
Result FSFILE_Read(Handle h, u32 *got, u64 offset, void *buf, u32 n) {
    (void)offset;
    if (step()) return r_other();
    const File *f = look(g_h[h].name);
    if (n > f->size) n = f->size;
    memcpy(buf, f->d, n);
    *got = n;
    return 0;
}
Result FSFILE_Write(Handle h, u32 *written, u64 offset, const void *buf, u32 n, u32 flags) {
    (void)offset;
    const int s = step();
    File *f = look(g_h[h].name);
    g_changes++;
    g_unflushed += !(flags & FS_WRITE_FLUSH);
    if (s) {
        f->size = *written = s == 2 ? n : n / 2;
        memcpy(f->d, buf, f->size);
        return r_other();
    }
    if (g_op == g_cut && g_cut_how == 1) { memcpy(f->d, buf, 20000); f->size = 20000; longjmp(g_power, 1); }
    if (g_op == g_cut && g_cut_how == 2) { memset(f->d, 0, n); f->d[0] = *(const u8 *)buf; f->size = n; longjmp(g_power, 1); }
    memcpy(f->d, buf, n);
    f->size = *written = n;
    return 0;
}
Result FSFILE_Close(Handle h) { const int s = step(); h_close(h); return s ? r_other() : 0; }

/* ---- the check ---- */
static long g_checks, g_bad;
static int g_stop;
#define CHECK(c, ...) do { \
    g_checks++; \
    if (!(c)) { \
        if (g_bad++ < 20) { printf("  vmu_sd: "); printf(__VA_ARGS__); printf("\n"); } \
        if (g_stop) { printf("vmu_sd: stopped at the first failure\n"); exit(1); } \
    } } while (0)
#define BIN "vmu_a1.bin"
#define TMP "vmu_a1.tmp"
#define BAK "vmu_a1.bak"
#define NBLOCKS 12

/* the app starts anew (the SD card stays) */
static void app(void) {
    g_arch_open = g_mode = g_off = g_frozen = g_freeze_wait = 0;
    g_reason[0] = 0;
    memset(g_h, 0, sizeof g_h);
    g_handles = g_fin = g_plug = 0;
    g_wr = 0;
}
static void card(void) {
    memset(g_fs, 0, sizeof g_fs);
    g_op = g_cut = g_err = 0;
    g_err_to = -1;
    g_changes = g_no_archive = 0;
    g_hidden = NULL;
    app();
}
/* an image all of whose blocks belong to the save t */
static const u8 *image(char t) {
    static u8 b[VMU_SIZE];
    vmu_format(b);
    for (int i = 0; i < NBLOCKS; i++) b[2 + i] = b[1000 * (i + 1)] = (u8)t;
    return b;
}
static void put(const char *name, char t) { File *f = make(name); f->size = VMU_SIZE; memcpy(f->d, image(t), VMU_SIZE); }
/* the save a file holds: its letter, 0 a blank card, - no file, ? not a card, M a mixture of two saves */
static char holds(const char *name) {
    const File *f = look(name);
    if (!f) return '-';
    if (f->size != VMU_SIZE || f->d[0] != 0x55) return '?';
    for (int i = 0; i < NBLOCKS; i++) if (f->d[2 + i] != f->d[2] || f->d[1000 * (i + 1)] != f->d[2]) return 'M';
    return f->d[2] ? (char)f->d[2] : '0';
}
static int boot_as(int mode, int kind, u32 hash, int record) {
    VmuSdBoot b = {mode, 0, kind >= 0, kind, hash, record};
    return vmu_sd_boot(&b);
}
static int boot(void) { return boot_as(VMU_SD_PLAY, -1, 0, 0); }
/* the game writes block i of the save t; last: its FAT block, with which the save has ended */
static void block(char t, int i, int last) { g_img[2 + i] = g_img[1000 * (i + 1)] = (u8)t; g_wr++; g_fin = last; }
static u32 save(char t, u32 f) {
    for (int i = 0; i < NBLOCKS; i++, f++) { block(t, i, i == NBLOCKS - 1); vmu_sd_frame(f); }
    return f;
}
/* a whole session of saves with everything that could write */
static void play_all(void) {
    u32 f = save('A', 1);
    for (int i = 0; i < 100; i++) vmu_sd_frame(f++);
    vmu_sd_skip_copy(f);
    f = save('B', f);
    vmu_sd_flush(f, 1, 0);
    vmu_sd_freeze(f);
    f = save('C', f);
    for (int i = 0; i < 700; i++) vmu_sd_frame(f++);
    vmu_sd_flush(f, 0, 1);
}

/* 1 (first: the store has not been opened yet, as in these sessions) */
static void never(void) {
    int n = 0;
    for (int k = 0; k < 8; k++) {
        card();
        put(BIN, 'O');
        if (k == 6) put("replay_vmu.bin", 'R');
        if (k == 7) g_no_archive = 1;
        const u32 r_hash = vmu_hash_of(image('R'));
        const int tell = k == 0 ? boot_as(VMU_SD_NOCARD, -1, 0, 0) : k == 1 ? boot_as(VMU_SD_BENCH, -1, 0, 0)
                       : k == 2 ? boot_as(VMU_SD_REPLAY, -1, 0, 0) : k == 3 ? boot_as(VMU_SD_REPLAY, VMU_LOG_NONE, 0, 0)
                       : k == 4 ? boot_as(VMU_SD_REPLAY, VMU_LOG_FRESH, 0, 0) : k == 7 ? boot()
                                : boot_as(VMU_SD_REPLAY, VMU_LOG_FILE, r_hash, 0);
        const char now = !g_plug ? '-' : g_img[2] ? (char)g_img[2] : '0', want = "----00R-"[k];
        CHECK(now == want, "session %d: the game starts with %c, wanted %c", k, now, want);
        CHECK(tell == (k == 7) && (k != 5 || vmu_sd_reason()[0]), "session %d: tells the player %d", k, tell);
        CHECK(!strcmp(vmu_sd_badge(), k == 0 || k == 7 ? "NO SAVE" : ""), "session %d: the screen says \"%s\"", k, vmu_sd_badge());
        CHECK(k == 7 || vmu_sd_closed(), "session %d: the file counts as open", k);
        play_all();
        CHECK(!g_changes && holds(BIN) == 'O' && !g_handles, "session %d: %d changes on the SD card, the file holds %c", k,
              g_changes, holds(BIN));
        n++;
    }
    printf("1. %d sessions that must not write\n", n);
}

/* 2 */
static void starts(void) {
    /* nothing there: a blank card; the first save makes the file */
    card();
    CHECK(!boot() && g_plug && !g_img[2] && !g_changes, "no file: not a blank card");
    vmu_sd_flush(save('A', 1), 0, 1);
    CHECK(holds(BIN) == 'A' && holds(TMP) == '-', "no file: after the first save it holds %c", holds(BIN));
    /* the player's own file: the save goes in place, the old one is kept as the backup; a recording keeps the start's copy */
    for (int rec = 0; rec < 2; rec++) {
        card();
        put(BIN, 'O');
        CHECK(!boot_as(VMU_SD_PLAY, -1, 0, rec) && g_img[2] == 'O', "the player's file: the game starts with %c", g_img[2]);
        CHECK(holds("log_vmu.bin") == (rec ? 'O' : '-'), "recording %d: its copy of the card holds %c", rec, holds("log_vmu.bin"));
        vmu_sd_flush(save('A', 1), 0, 1);
        CHECK(holds(BIN) == 'A' && holds(BAK) == 'O' && holds(TMP) == '-', "the player's file: %c, backup %c", holds(BIN), holds(BAK));
    }
    /* files that must be left alone, with a word to the player */
    for (int k = 0; k < 5; k++) {
        card();
        put(k == 4 ? BAK : BIN, 'O');
        if (k == 0) look(BIN)->size = 100000;
        if (k == 1) look(BIN)->size = 2 * VMU_SIZE; /* (its start would read as a card) */
        if (k == 2) look(BIN)->size = 0;
        if (k == 3) g_hidden = BIN;
        const int tell = boot();
        CHECK(tell && vmu_sd_reason()[0] && !strcmp(vmu_sd_badge(), "NO SAVE"), "unusable file %d: the player is told %d (\"%s\"), \"%s\"",
              k, tell, vmu_sd_reason(), vmu_sd_badge());
        play_all();
        CHECK(!g_changes, "unusable file %d: %d changes on the SD card", k, g_changes);
    }
    /* the copy before the first skip: once, and a new one takes its place */
    for (int k = 0; k < 3; k++) {
        if (!k) { card(); put(BIN, 'O'); } else app();
        boot();
        CHECK(vmu_sd_skip_copy(1) && vmu_sd_skip_copy(2), "the copy before a skip was not made");
        CHECK(holds("vmu_a1_before_skip.bin") == "OAB"[k] && holds("vmu_a1_before_skip_old.bin") == "-OA"[k],
              "session %d: the copy before a skip holds %c, the older one %c", k, holds("vmu_a1_before_skip.bin"),
              holds("vmu_a1_before_skip_old.bin"));
        vmu_sd_flush(save("ABC"[k], 3), 0, 1);
    }
    /* HOME from another thread writes nothing (the image could change under it); from the main one it does */
    card();
    put(BIN, 'O');
    boot();
    for (int i = 0; i < NBLOCKS; i++) block('A', i, i == NBLOCKS - 1);
    g_tid = 8;
    vmu_sd_flush(1, 1, 0);
    CHECK(!g_changes, "a flush from another thread wrote");
    g_tid = 7;
    vmu_sd_flush(1, 1, 0);
    CHECK(holds(BIN) == 'A' && g_changes, "a flush from the main thread did not write");
    printf("2. the files at the start: nothing, the player's own, five that must be left alone, the copies, the flush\n");
}

/* 3 */
static void closes(void) {
    int n = 0, under_way = 0;
    for (int gap = 1; gap <= 4; gap += 3) for (int fat = 0; fat < 2; fat++) for (u32 warp = 90; warp < 200; warp++)
    for (int nerr = 0; nerr < 4; nerr++) for (u32 later = 1; later < 41; later += 39) {
        card();
        put(BIN, 'O');
        boot();
        u32 closed = 0;
        int p = 0, w = 0, changes = 0;
        for (u32 f = 1; f < 800; f++) {
            /* the player's save P, a block every gap fields from 100 on; the warp's own save W, `later` fields behind the close */
            while (p < NBLOCKS && f == 100u + (u32)(p * gap)) { block('P', p, fat && p == NBLOCKS - 1); p++; }
            if (f == warp && nerr) { g_err = g_op + 1; g_err_to = g_op + nerr; g_err_how = 0; }
            if (closed && f >= closed + later && w < NBLOCKS) { block('W', w, w == NBLOCKS - 1); w++; }
            if (f == warp) vmu_sd_freeze(f);
            vmu_sd_frame(f);
            if (!closed && vmu_sd_frozen()) { closed = f; changes = g_changes; }
        }
        vmu_sd_flush(800, 0, 1);
        const char h = holds(BIN);
        n++;
        under_way += h == 'P';
        CHECK(closed && g_changes == changes && w == NBLOCKS, "warp at %u: closed at %u, %d changes on the SD card after it", warp, closed,
              g_changes - changes);
        CHECK(h == 'P' || h == 'O' || (h == '-' && nerr && holds(TMP) == 'P'), "warp at %u, gap %d, %d errors: the file holds %c", warp, gap,
              nerr, h);
        if (!nerr) CHECK(h == ((fat ? warp >= 100u : warp >= 100u + (u32)gap * (NBLOCKS - 1) + VS_QUIET) ? 'P' : 'O'),
                         "warp at %u, gap %d, FAT %d: the file holds %c", warp, gap, fat, h);
        CHECK(!g_handles, "warp at %u: %d files left open", warp, g_handles);
    }
    printf("3. the close at the first warp: %d sessions, the file holds the save under way in %d\n", n, under_way);
}

/* 4 */
static char g_last, g_prev; /* the save the game has written last, the one before */
static void session(void) {
    app();
    boot();
    u32 f = 1;
    for (char t = 'A'; t <= 'C'; t++) {
        g_prev = g_last;
        g_last = t;
        f = save(t, f) + 40;
        vmu_sd_frame(f++);
        if (t == 'A') vmu_sd_skip_copy(f);
        else vmu_sd_flush(f, t == 'B', t == 'C');
    }
}
static void cuts(void) {
    int n = 0;
    for (int with = 0; with < 2; with++) for (int how = 0; how < 3; how++) for (int how2 = 0; how2 < 3; how2++) {
        volatile int over = 0;
        for (volatile long at = 1; !over; at++) for (volatile long at2 = 0;; at2++) {
            volatile int cut = 0, cut2 = 0;
            card();
            if (with) put(BIN, 'O');
            g_last = g_prev = with ? 'O' : '0';
            g_cut = at;
            g_cut_how = how;
            if (!setjmp(g_power)) session(); else cut = 1;
            if (!cut) {
                over = 1;
                CHECK(holds(BIN) == 'C' && !g_handles, "no cut: the file holds %c, %d files left open", holds(BIN), g_handles);
                break;
            }
            if (at2) {
                app();
                g_op = 0;
                g_cut = at2;
                g_cut_how = how2;
                if (!setjmp(g_power)) boot(); else cut2 = 1;
            }
            app();
            g_op = g_cut = 0;
            const int tell = boot();
            const char now = !g_plug ? '-' : g_img[2] ? (char)g_img[2] : '0';
            n++;
            CHECK(!tell && (now == g_last || now == g_prev),
                  "cut at step %ld (%d), again at %ld of the next start: the game starts with %c, wanted %c or %c (files %c %c %c, told %d)",
                  at, how, at2, now, g_prev, g_last, holds(BIN), holds(TMP), holds(BAK), tell);
            vmu_sd_frame(save('D', 1) + 40);
            CHECK(holds(BIN) == 'D' && !g_handles, "after the cut at step %ld the next save gives %c", at, holds(BIN));
            if (at2 && !cut2) break;
        }
    }
    printf("4. a power cut at every step, then at every step of the next start: %d starts\n", n);
}

/* 5 */
static void errors(void) {
    static const int lens[] = {1, 2, 3, 4, 6, 9, 14, 25, 60, 1000000 /* to the end */};
    int n = 0, late = 0;
    for (int how = 0; how < 2; how++) for (unsigned li = 0; li < sizeof lens / sizeof lens[0]; li++) for (long at = 1; at < 140; at++) {
        card();
        put(BIN, 'O');
        boot(); /* (the start itself is fine: 4) */
        g_err = g_op + at;
        g_err_to = g_err + lens[li] - 1;
        g_err_how = how;
        u32 f = 1;
        char before = 'O'; /* the last save that was seen on the card */
        for (char t = 'A'; t <= 'C'; t++) {
            f = save(t, f);
            int have = 1, told = 1;
            for (int i = 0; i < 700 && have && told; i++, f++) {
                vmu_sd_frame(f);
                have = holds(BIN) == t || holds(BIN) == before || holds(TMP) == t || holds(TMP) == before || holds(BAK) == t ||
                       holds(BAK) == before;
                told = holds(BIN) == t || vmu_sd_badge()[0];
            }
            CHECK(told, "%d errors from step %ld (%d): the file holds %c, not yet %c, and nothing says so", lens[li], at, how, holds(BIN), t);
            CHECK(have, "%d errors from step %ld (%d): no file holds %c or %c (%c %c %c)", lens[li], at, how, before, t, holds(BIN),
                  holds(TMP), holds(BAK));
            if (holds(BIN) == t || (holds(BIN) == '-' && holds(TMP) == t)) before = t;
        }
        vmu_sd_flush(f, 0, 1);
        n++;
        late += holds(BIN) != 'C';
        CHECK(!g_handles, "%d errors from step %ld: %d files left open", lens[li], at, g_handles);
        CHECK(holds(BIN) == 'C' || vmu_sd_badge()[0], "%d errors from step %ld (%d): the file holds %c at the end and nothing says so",
              lens[li], at, how, holds(BIN));
    }
    printf("5. failing file calls: %d sessions, in %d the last save is not in the file at the end\n", n, late);
}

/* 6 */
static void start_errors(void) {
    static const int lens[] = {1, 2, 3, 4, 1000000};
    static const char *const where[4] = {BIN, BIN, TMP, BAK}; /* (the second one hidden) */
    int n = 0, off = 0;
    for (int k = 0; k < 4; k++) for (int how = 0; how < 2; how++) for (unsigned li = 0; li < sizeof lens / sizeof lens[0]; li++)
    for (long at = 1; at < 36; at++) {
        card();
        put(where[k], 'O');
        if (k == 1) g_hidden = BIN;
        g_err = at;
        g_err_to = at + lens[li] - 1;
        g_err_how = how;
        const int tell = boot(), changes = g_changes;
        const char now = !g_plug ? '-' : g_img[2] ? (char)g_img[2] : '0';
        g_err_to = -1; /* from here on every call works */
        n++;
        off += tell;
        CHECK(tell ? now == '-' || now == 'O' : now == 'O', "start %d, %d errors from step %ld (%d): the game starts with %c, the player is told %d",
              k, lens[li], at, how, now, tell);
        CHECK(!tell || (vmu_sd_reason()[0] && !strcmp(vmu_sd_badge(), "NO SAVE")), "start %d, %d errors from step %ld (%d): told \"%s\", \"%s\"",
              k, lens[li], at, how, vmu_sd_reason(), vmu_sd_badge());
        CHECK(holds(BIN) == 'O' || holds(TMP) == 'O' || holds(BAK) == 'O', "start %d, %d errors from step %ld (%d): the save is gone", k, lens[li], at, how);
        vmu_sd_frame(save('A', 1) + 40);
        CHECK(tell ? g_changes == changes : holds(BIN) == 'A', "start %d, %d errors from step %ld (%d), told %d: after a save %d changes, the file holds %c",
              k, lens[li], at, how, tell, g_changes - changes, holds(BIN));
        CHECK(!g_handles, "start %d, %d errors from step %ld (%d): %d files left open", k, lens[li], at, how, g_handles);
    }
    printf("6. failing file calls in the start: %d starts, %d of them without a card, and the player is told\n", n, off);
}

/* 7 */
#define SKIP "vmu_a1_before_skip.bin"
#define SKIP_OLD "vmu_a1_before_skip_old.bin"
static void copy_errors(void) {
    static const int lens[] = {1, 2, 3, 4, 1000000};
    int n = 0, refused = 0;
    for (int before = 0; before < 3; before++) for (int how = 0; how < 2; how++) for (unsigned li = 0; li < sizeof lens / sizeof lens[0]; li++)
    for (long at = 1; at < 48; at++) {
        card();
        put(BIN, 'O');
        if (before) put(SKIP, 'X');
        if (before > 1) put(SKIP_OLD, 'Y');
        boot();
        g_err = g_op + at;
        g_err_to = g_err + lens[li] - 1;
        g_err_how = how;
        const int go = vmu_sd_skip_copy(1);
        n++;
        refused += !go;
        CHECK(!go || holds(SKIP) == 'O', "%d errors from step %ld of the copy (%d): the skip goes on, the copy holds %c", lens[li], at, how, holds(SKIP));
        CHECK(holds(BIN) == 'O', "%d errors from step %ld of the copy (%d): the card's file holds %c", lens[li], at, how, holds(BIN));
        g_err_to = -1; /* the next press, and every call works */
        CHECK(vmu_sd_skip_copy(2) && holds(SKIP) == 'O', "%d errors from step %ld of the copy (%d): the next skip's copy holds %c", lens[li], at, how, holds(SKIP));
        CHECK(!before || holds(SKIP_OLD) == 'X', "%d errors from step %ld of the copy (%d): the copy of before is gone (%c)", lens[li], at, how, holds(SKIP_OLD));
        CHECK(!g_handles, "%d errors from step %ld of the copy: %d files left open", lens[li], at, g_handles);
    }
    printf("7. failing file calls in the copy before a skip: %d presses, %d of them refused\n", n, refused);
}

int main(int argc, char **argv) {
    g_stop = argc > 1 && !strcmp(argv[1], "stop");
    never();
    starts();
    closes();
    cuts();
    errors();
    start_errors();
    copy_errors();
    CHECK(!g_unflushed, "%d writes without FS_WRITE_FLUSH", g_unflushed);
    printf("vmu_sd: %ld checks, %ld failed\n", g_checks, g_bad);
    return g_bad != 0;
}

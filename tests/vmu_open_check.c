/* Opening the card file at the start (source/core/hw/vmu_store.c vmu_store_open; the 3DS's vmu_sd_boot): the player's
 * only save. The real store on a fake VMU and in-memory files that take the 3DS's steps (vmu_sd.c: a write deletes the
 * file, makes an empty one, fills it; a commit deletes the file, then renames the temporary one).
 *
 * 1. Every outcome of the opening, by what is on the card: the card in play, plugged or not, saving on or off, the files
 *    left as they were or changed only as wanted, the player told. After an unusable one a save of the game writes
 *    nothing. A file that is there is never taken for missing: no blank card beside a file that cannot be read, has a
 *    wrong size, or was lost and has a backup.
 * 2. The power cut after every step of a save, then the next start: the card is the whole one from before that save or
 *    the whole one of that save, never a mixture, a blank one or none; that session saves again, and what the backup
 *    holds is whole. For the first save of a session with an older backup and without, the second save, and the first
 *    save of a new card (there the card may be blank: it never held anything). Then a second cut, after every step of that next start and of its
 *    first save, and a third start.
 * 3. A write that goes wrong without a word (the bytes on the card are others), once or every time, for the temporary
 *    file and for the backup; a backup that cannot be written; a file that another program changed: the file is replaced
 *    only by a whole card, only after its backup is a whole one, and never when it is not the one this session knows.
 *
 * Prints one line per case and a summary last; exit code = failures. */
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int no_memory; /* the N-th malloc from now on gives nothing (0: all do) */
static void *test_malloc(size_t n) {
    if (no_memory && --no_memory == 0) return NULL;
    return malloc(n);
}
#ifndef VMU_STORE_C
#define VMU_STORE_C "core/hw/vmu_store.c" /* (tests/run.sh: also copies with one rule taken out, which have to fail) */
#endif
#define malloc test_malloc
#include VMU_STORE_C
#undef malloc

/* ---- a fake VMU: a formatted image has 0x55 in its last byte (the real one's mark is in its last block); byte 0 is
 * the card's tag, a save of tag t writes it into bytes 0 to NB - 1, block by block, the last completes the FAT ---- */
#define NB 12
static u8 g_img[VMU_SIZE];
static u32 g_wr;
static int g_fin, g_plug;
void vmu_plug(int p) { g_plug = p; }
int vmu_plugged(void) { return g_plug; }
void vmu_reset(void) {}
void vmu_format(u8 *img) { memset(img, 0, VMU_SIZE); memset(img, '_', NB); img[VMU_SIZE - 1] = 0x55; }
int vmu_image_ok(const u8 *img, u32 size) { return size == VMU_SIZE && img[VMU_SIZE - 1] == 0x55; }
void vmu_set_image(const u8 *img) { if (img) memcpy(g_img, img, VMU_SIZE); else vmu_format(g_img); }
const u8 *vmu_image(void) { return g_img; }
u32 vmu_writes(void) { return g_wr; }
u32 vmu_hash_of(const u8 *p) {
    u32 h = 2166136261u;
    for (u32 i = 0; i < VMU_SIZE; i++) h = (h ^ p[i]) * 16777619u;
    return h;
}
u32 vmu_hash(void) { return vmu_hash_of(g_img); }
int vmu_save_finished(void) { return g_fin; }

/* ---- the files ---- */
static u8 files[VS_NFILES][VMU_SIZE];
static u32 size_of[VS_NFILES];
static int have[VS_NFILES], unreadable[VS_NFILES], no_commit;
static int spoil[VS_NFILES], refuse[VS_NFILES]; /* so many writes of the file go wrong unseen, or fail */
static int steps, cut_at; /* steps that change the card; the power goes after step cut_at */
static jmp_buf cut;
static void step(void) {
    if (++steps == cut_at) longjmp(cut, 1);
}
static int rd(int f, u8 *b) {
    if (!have[f]) return VS_MISSING;
    if (unreadable[f]) return VS_ERROR;
    if (!b) return VS_OK;
    if (size_of[f] != VMU_SIZE) return VS_BADSIZE;
    memcpy(b, files[f], VMU_SIZE);
    return VS_OK;
}
static int wr(int f, const u8 *img) {
    if (refuse[f]) { refuse[f]--; return 0; }
    if (have[f]) { have[f] = 0; step(); }
    have[f] = 1, size_of[f] = 0;
    step();
    memcpy(files[f], img, VMU_SIZE / 2);
    size_of[f] = VMU_SIZE / 2;
    step();
    memcpy(files[f], img, VMU_SIZE);
    size_of[f] = VMU_SIZE;
    if (spoil[f]) spoil[f]--, files[f][NB - 1] ^= 1;
    step();
    return 1;
}
static char whole(const u8 *p);
static char first_tmp, first_bak; /* what the first commit of a session found */
static int cm(void) {
    if (no_commit) return 0;
    if (!first_tmp) first_tmp = whole(files[VS_TMP]), first_bak = have[VS_BAK] ? whole(files[VS_BAK]) : '-';
    if (have[VS_BIN]) { have[VS_BIN] = 0; step(); }
    memcpy(files[VS_BIN], files[VS_TMP], VMU_SIZE);
    size_of[VS_BIN] = size_of[VS_TMP];
    have[VS_BIN] = 1, have[VS_TMP] = 0; /* (one entry of the folder is written) */
    step();
    return 1;
}
static const char *nmf(int f) {
    static const char *n[] = {"BIN", "TMP", "BAK", "COPY", "COPYTMP", "COPYOLD"};
    return n[f];
}
static char told[2048]; /* the alerts */
static int alerts;
static void lg(int alert, const char *m) {
    if (!alert) return;
    alerts++;
    if (strlen(told) + strlen(m) + 2 < sizeof told) strcat(strcat(told, m), "\n");
}
static const VmuStoreIo io = {rd, wr, cm, nmf, lg, NULL};

/* a file: 0 none, a letter a whole card with that tag, '%' a file of half the size, '#' a whole one that is not a
 * card, '!' one that cannot be read */
static void put(int f, char c) {
    have[f] = c != 0, unreadable[f] = c == '!', size_of[f] = c == '%' ? VMU_SIZE / 2 : VMU_SIZE;
    vmu_format(files[f]);
    memset(files[f], c, NB);
    if (c == '#' || c == '%') files[f][VMU_SIZE - 1] = 0;
}
static char whole(const u8 *p) { /* the tag of a whole card, '?' for a mixture */
    for (int i = 1; i < NB; i++) if (p[i] != p[0]) return '?';
    return p[VMU_SIZE - 1] == 0x55 ? (char)p[0] : '#';
}
static char tag(int f) { return !have[f] ? '-' : unreadable[f] ? '!' : size_of[f] != VMU_SIZE ? '%' : whole(files[f]); }
static void power_on(void) { g_wr = 0, g_fin = 0, g_plug = -1, no_commit = 0, cut_at = 0, alerts = 0, told[0] = 0, no_memory = 0, first_tmp = first_bak = 0; }
static int game_saves(char t, u32 *frame) { /* the game's save, a block a frame; the answer: files written */
    int n = 0;
    for (int i = 0; i < NB; i++) {
        g_img[i] = (u8)t, g_wr++, g_fin = i == NB - 1;
        n += vmu_store_frame(++*frame);
    }
    for (int i = 0; i < 600; i++) n += vmu_store_frame(++*frame);
    return n + vmu_store_flush(++*frame, 1);
}

static int fails, cases;
typedef struct Case {
    const char *name;
    char bin, tmp, bak;
    int rw, no_commit, no_memory;
    int res;               /* VS_OPEN_* */
    char card;             /* the card in play ('_' blank, 0: unplugged) */
    int save_on, status;
    const char *files;     /* bin tmp bak after the opening */
    const char *saved;     /* the same after a save of the game (tag S) */
    const char *tells;     /* an alert holds this (0: no alert) */
} Case;
#define L VS_OPEN_LOADED
#define N VS_OPEN_NEW
#define R VS_OPEN_RECOVERED
#define U VS_OPEN_UNUSABLE
static const Case k_cases[] = {
    {"the file", 'X', 0, 0, 1, 0, 0, L, 'X', 1, VS_ST_OK, "X--", "S-X", 0},
    {"the file, a backup, a left-over temporary file", 'X', 'T', 'B', 1, 0, 0, L, 'X', 1, VS_ST_OK, "XTB", "S-X", 0},
    {"the file, half a temporary one", 'X', '%', 'B', 1, 0, 0, L, 'X', 1, VS_ST_OK, "X%B", "S-X", 0},
    {"the file, read-only", 'X', 0, 'B', 0, 0, 0, L, 'X', 0, VS_ST_OK, "X-B", "X-B", 0},
    {"the file is not formatted (the game may format it)", '#', 0, 'B', 1, 0, 0, L, '#', 1, VS_ST_OK, "#-B", 0, 0},
    {"the file has a wrong size", '%', 0, 0, 1, 0, 0, U, 0, 0, VS_ST_OFF, "%--", "%--", "BIN is not a 128 KB"},
    {"the file has a wrong size, a whole temporary one", '%', 'T', 'B', 1, 0, 0, U, 0, 0, VS_ST_OFF, "%TB", "%TB",
     "BIN is not a 128 KB"},
    {"the file cannot be read", '!', 0, 0, 1, 0, 0, U, 0, 0, VS_ST_OFF, "!--", "!--", "BIN cannot be opened or read"},
    {"the file cannot be read, a whole temporary one", '!', 'T', 'B', 1, 0, 0, U, 0, 0, VS_ST_OFF, "!TB", "!TB",
     "BIN cannot be opened or read"},
    {"no file, a whole temporary one", 0, 'T', 0, 1, 0, 0, R, 'T', 1, VS_ST_OK, "T--", "S-T", 0},
    {"no file, a whole temporary one, a backup", 0, 'T', 'B', 1, 0, 0, R, 'T', 1, VS_ST_OK, "T-B", "S-T", 0},
    {"no file, a whole temporary one, read-only", 0, 'T', 0, 0, 0, 0, R, 'T', 0, VS_ST_OK, "-T-", "-T-", 0},
    {"no file, a whole temporary one that cannot be renamed", 0, 'T', 'B', 1, 1, 0, R, 'T', 0, VS_ST_OFF, "-TB", "-TB",
     "TMP cannot be renamed"},
    {"no file, a temporary one that cannot be read", 0, '!', 0, 1, 0, 0, U, 0, 0, VS_ST_OFF, "-!-", "-!-",
     "TMP cannot be read"},
    {"no file, a backup", 0, 0, 'B', 1, 0, 0, U, 0, 0, VS_ST_OFF, "--B", "--B", "copy BAK to BIN"},
    {"no file, half a temporary one, a backup", 0, '%', 'B', 1, 0, 0, U, 0, 0, VS_ST_OFF, "-%B", "-%B", "copy BAK to BIN"},
    {"no file, a temporary one that is no card, a backup", 0, '#', 'B', 1, 0, 0, U, 0, 0, VS_ST_OFF, "-#B", "-#B",
     "copy BAK to BIN"},
    {"no file, a backup that cannot be read", 0, 0, '!', 1, 0, 0, U, 0, 0, VS_ST_OFF, "--!", "--!", "BIN is missing"},
    {"nothing: a new card", 0, 0, 0, 1, 0, 0, N, '_', 1, VS_ST_OK, "---", "S--", 0},
    {"nothing, read-only", 0, 0, 0, 0, 0, 0, N, '_', 0, VS_ST_OK, "---", "---", 0},
    {"half a temporary file alone: a new card", 0, '%', 0, 1, 0, 0, N, '_', 1, VS_ST_OK, "-%-", "S--", 0},
    {"a temporary file alone that is no card: a new card", 0, '#', 0, 1, 0, 0, N, '_', 1, VS_ST_OK, "-#-", "S--", 0},
    {"the file, no memory", 'X', 0, 'B', 1, 0, 1, U, 0, 0, VS_ST_OFF, "X-B", "X-B", "out of memory"},
};

static void one(const Case *c) {
    static const char *const k_res[] = {"loaded", "new", "recovered", "unusable"};
    power_on();
    memset(have, 0, sizeof have);
    put(VS_BIN, c->bin), put(VS_TMP, c->tmp), put(VS_BAK, c->bak);
    no_commit = c->no_commit, no_memory = c->no_memory;
    const int r = vmu_store_open(&io, c->rw), on = vmu_store_rw(), st = vmu_store_status(), plugged = g_plug;
    const char card = g_plug == 1 ? g_img[VMU_SIZE - 1] == 0x55 ? whole(g_img) : '#' : 0;
    char f[4] = {tag(VS_BIN), tag(VS_TMP), tag(VS_BAK), 0};
    const int hears = c->tells ? alerts > 0 && strstr(told, c->tells) != NULL : alerts == 0;
    int ok = r == c->res && plugged == (c->card != 0) && card == c->card && on == c->save_on && st == c->status &&
             !strcmp(f, c->files) && hears;
    /* a save that is not to be kept is not hidden: the player is told or it is a read-only session */
    if (!on && c->rw && !alerts) ok = 0;
    char g[4] = "";
    if (c->saved) {
        u32 frame = 0;
        const int n = game_saves('S', &frame);
        g[0] = tag(VS_BIN), g[1] = tag(VS_TMP), g[2] = tag(VS_BAK), g[3] = 0;
        ok = ok && !strcmp(g, c->saved) && (n > 0) == c->save_on;
    }
    printf("  %s %s: %s, card %c, saving %s, files bin tmp bak %s%s%s%s%s\n", ok ? "ok  " : "FAIL", c->name,
           r >= 0 && r < 4 ? k_res[r] : "?", card ? card : '-', on ? "on" : "off", f, c->saved ? ", after a save " : "", g,
           alerts ? ", told" : "", ok || !alerts ? "" : told);
    cases++;
    fails += !ok;
}

/* ---- the power cuts ---- */
typedef struct Cut {
    const char *name;
    char bin, bak;
    int saves;   /* saves of the session before the cut ones: 0 the cut hits its first save */
} Cut;
static const Cut k_cuts[] = {
    {"the first save of a session, an older backup", 'X', 'B', 0},
    {"the first save of a session, no backup", 'X', 0, 0},
    {"the second save of a session", 'X', 'B', 1},
    {"the first save of a new card", 0, 0, 0},
};
static u8 kept[VS_NFILES][VMU_SIZE];
static u32 kept_size[VS_NFILES];
static int kept_have[VS_NFILES];
static void keep(void) { memcpy(kept, files, sizeof files), memcpy(kept_size, size_of, sizeof size_of), memcpy(kept_have, have, sizeof have); }
static void back(void) { memcpy(files, kept, sizeof files), memcpy(size_of, kept_size, sizeof size_of), memcpy(have, kept_have, sizeof have); }

/* a start after a cut: the card has to be one of `may`; NULL, or what is wrong. Leaves the session open. */
static const char *start(const char *may, char *card) {
    power_on();
    const int r = vmu_store_open(&io, 1);
    *card = g_plug == 1 ? whole(g_img) : 0;
    if (r == VS_OPEN_UNUSABLE || g_plug != 1) return "the card is unplugged";
    if (!vmu_store_rw() || vmu_store_status() != VS_ST_OK) return "saving is off";
    if (!strchr(may, *card)) return "not the card before the save, nor the save";
    if (r == VS_OPEN_NEW && *card != '_') return "a new card with content";
    return NULL;
}
static const char *baks(const char *may) { /* the backup, when it can be read, is a whole card that was the file once */
    const char b = tag(VS_BAK);
    return b == '-' || b == '%' || strchr(may, b) ? NULL : "the backup is not a card the file ever was";
}

static void cuts(const Cut *c) {
    int bad = 0, starts = 0, first_steps = 0;
    char card;
    for (int k = 1;; k++) {
        memset(have, 0, sizeof have);
        memset(unreadable, 0, sizeof unreadable);
        power_on();
        put(VS_BIN, c->bin), put(VS_BAK, c->bak);
        vmu_store_open(&io, 1);
        u32 frame = 0;
        char old = c->bin ? c->bin : '_';
        for (int i = 0; i < c->saves; i++) game_saves(old = 'O', &frame);
        steps = 0, cut_at = k;
        int was_cut = 1;
        if (!setjmp(cut)) { game_saves('P', &frame); was_cut = 0; }
        cut_at = 0;
        if (!was_cut) { first_steps = k - 1; break; }
        const char f[4] = {tag(VS_BIN), tag(VS_TMP), tag(VS_BAK), 0};
        keep();
        const char may[] = {old, 'P', 0}, once[] = {c->bin ? c->bin : 'P', 'O', 'P', c->bak ? c->bak : 'P', 0};
        const char *err = start(may, &card);
        starts++;
        if (!err) err = baks(once);
        if (!err) { /* that session saves */
            u32 fr = 0;
            const char had = card;
            const int file = tag(VS_BIN) != '-';
            if (!game_saves('Q', &fr) || tag(VS_BIN) != 'Q') err = "the next session does not save";
            else if (file && tag(VS_BAK) != had) err = "its backup is not the card it started from";
        }
        if (err) printf("  FAIL %s: cut after step %d (files %s): %s (card %c)\n", c->name, k, f, err, card ? card : '-'), bad++;
        /* the second cut: after every step of the next start and its first save */
        for (int j = 1; !err; j++) {
            back();
            power_on();
            steps = 0, cut_at = j;
            was_cut = 1;
            if (!setjmp(cut)) {
                u32 fr = 0;
                vmu_store_open(&io, 1);
                game_saves('Q', &fr);
                was_cut = 0;
            }
            cut_at = 0;
            if (!was_cut) break;
            const char may2[] = {old, 'P', 'Q', 0}, once2[] = {c->bin ? c->bin : 'P', 'O', 'P', 'Q', c->bak ? c->bak : 'P', 0};
            const char g[4] = {tag(VS_BIN), tag(VS_TMP), tag(VS_BAK), 0};
            const char *e2 = start(may2, &card);
            starts++;
            if (!e2) e2 = baks(once2);
            if (e2)
                printf("  FAIL %s: cut after step %d (files %s), then after step %d (files %s): %s (card %c)\n", c->name, k, f, j,
                       g, e2, card ? card : '-'), bad++;
        }
    }
    printf("  %s power cut in %s: after each of its %d steps, then after each step of the next start and save: %d starts,"
           " each with the whole card before or after the save\n", bad ? "FAIL" : "ok  ", c->name, first_steps, starts);
    if (first_steps < 4) printf("  FAIL %s: the save made only %d steps\n", c->name, first_steps), bad++;
    cases++;
    fails += bad != 0;
}

/* ---- writes that go wrong ---- */
typedef struct Wrong {
    const char *name;
    int spoil_tmp, spoil_bak, refuse_bak; /* so many writes */
    char other;                           /* another program puts this file there after the opening */
    const char *files;                    /* bin tmp bak after the save ('*': any) */
    int saved, told;
} Wrong;
static const Wrong k_wrong[] = {
    {"the temporary file goes wrong once", 1, 0, 0, 0, "P-X", 1, 1},
    {"the temporary file goes wrong every time", 99, 0, 0, 0, "X*X", 0, 1},
    {"the backup goes wrong once", 0, 1, 0, 0, "P-X", 1, 1},
    {"the backup goes wrong every time", 0, 99, 0, 0, "X-*", 0, 1},
    {"the backup cannot be written", 0, 0, 99, 0, "X-*", 0, 1},
    {"another program changed the file", 0, 0, 0, 'Z', "Z-B", 0, 1},
};
static void wrong(const Wrong *c) {
    power_on();
    memset(have, 0, sizeof have);
    put(VS_BIN, 'X'), put(VS_BAK, 'B');
    vmu_store_open(&io, 1);
    if (c->other) put(VS_BIN, c->other);
    spoil[VS_TMP] = c->spoil_tmp, spoil[VS_BAK] = c->spoil_bak, refuse[VS_BAK] = c->refuse_bak;
    u32 frame = 0;
    const int n = game_saves('P', &frame);
    memset(spoil, 0, sizeof spoil), memset(refuse, 0, sizeof refuse);
    const char f[4] = {tag(VS_BIN), tag(VS_TMP), tag(VS_BAK), 0};
    int ok = (first_tmp != 0) == c->saved && (alerts > 0) == c->told;
    for (int i = 0; i < 3; i++) ok = ok && (c->files[i] == '*' || c->files[i] == f[i]);
    if (first_tmp) ok = ok && first_tmp == 'P' && first_bak == 'X';
    printf("  %s %s: files bin tmp bak %s, %d saves%s\n", ok ? "ok  " : "FAIL", c->name, f, n, ok || !alerts ? "" : told);
    cases++;
    fails += !ok;
}

int main(void) {
    printf("the opening by what is on the card\n");
    for (size_t i = 0; i < sizeof k_cases / sizeof k_cases[0]; i++) one(&k_cases[i]);
    printf("power cuts\n");
    for (size_t i = 0; i < sizeof k_cuts / sizeof k_cuts[0]; i++) cuts(&k_cuts[i]);
    printf("writes that go wrong\n");
    for (size_t i = 0; i < sizeof k_wrong / sizeof k_wrong[0]; i++) wrong(&k_wrong[i]);
    if (fails) printf("%d of %d cases wrong\n", fails, cases);
    else printf("%d cases: every outcome of the opening, nothing written after an unusable file; a power cut leaves the whole"
                " card from before or after the save; a write gone wrong replaces nothing\n", cases);
    return fails;
}

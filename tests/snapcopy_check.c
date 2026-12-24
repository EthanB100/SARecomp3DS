/* The packed copy of the start-up image (source/core/hw/snapcopy.c), with blocks of 512 bytes and images of up to 8 KB.
 *
 *   snapcopy_check [plant]
 *
 * The card is one in memory (a few files), so that every length and byte can be tried.
 *
 * For images of several kinds (empty, text, noise, runs, short distances, mixed, not a whole number of blocks): a copy is made, the image comes back from it
 * byte for byte with its hash, and the bytes round it stay. Then the copy is cut at every length, given one byte more, changed in
 * every byte, and offered with a .bin of another time, of another size, without one and without a time: each time it must be
 * refused and deleted, and nothing written past the image. A second copy over an old one; a card that fails at every one of its
 * writes, that returns other bytes than were written, that is full, that has no room by its own account; no memory; a .bin that
 * changes while the copy is made: no copy and no .tmp left, or the old one kept. An image whose hash is not a known one (one bit
 * read wrongly, at places all over it; a mod) gets no copy, and a copy of such an image is refused. Last, crafted blocks: random packed bytes must
 * never make the unpacker leave its bounds.
 * plant: one planted fault that must be reported: 1 the time is not compared, 2 the .bin's size is not, 3 the packed bytes' hash
 *        is not, 4 the header's is not, 5 the copy is not read back, 6 the .bin is not looked at again, 7 the image's hash is
 *        not looked at, neither when the copy is made nor when it is read, 8 only not when it is read. */
#include "core/types.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_plant;
#define SNAP_PLANT(k) (g_plant == (k))
#define SNAP_BLOCK 512u
static void quiet(const char *f, ...) { (void)f; }
#define SNAP_LOG quiet
static u32 g_known; /* the hash of the one image that may have a copy */
#define SNAP_KNOWN(fnv) ((fnv) == g_known)

/* the card and the memory, as the test wants them */
static int g_fail_write = -1, g_writes, g_bad_card, g_no_malloc = -1, g_mallocs;
#define MOST_FILE 16384u
typedef struct { char name[64]; u32 len, at; int there; u8 b[MOST_FILE]; } Card;
static Card g_card[3];
static Card *t_find(const char *p) { for (int i = 0; i < 3; i++) if (g_card[i].there && !strcmp(g_card[i].name, p)) return &g_card[i]; return NULL; }
static Card *t_fopen(const char *p, const char *mode) {
    Card *f = t_find(p);
    if (mode[0] == 'w') {
        for (int i = 0; i < 3 && !f; i++) if (!g_card[i].there) f = &g_card[i];
        if (!f) { printf("snapcopy_check: too many files\n"); exit(2); }
        f->there = 1; f->len = 0;
        snprintf(f->name, sizeof f->name, "%s", p);
    }
    if (f) f->at = 0;
    return f;
}
static size_t t_fread(void *p, size_t a, size_t n, Card *f) {
    if (n > (f->len - f->at) / a) n = (f->len - f->at) / a;
    memcpy(p, f->b + f->at, a * n);
    f->at += (u32)(a * n);
    return n;
}
static size_t t_fwrite(const void *p, size_t a, size_t n, Card *f) {
    if (g_writes++ == g_fail_write) n /= 2;
    if (f->at + a * n > MOST_FILE) { printf("snapcopy_check: a file too large\n"); exit(2); }
    memcpy(f->b + f->at, p, a * n);
    if (g_bad_card && g_writes == 3 && a * n) f->b[f->at + a * n / 2] ^= 0x10; /* the card keeps other bytes than it was given */
    f->at += (u32)(a * n);
    if (f->at > f->len) f->len = f->at;
    return n;
}
static int t_fseek(Card *f, long at, int from) { f->at = from == SEEK_END ? f->len + (u32)at : (u32)at; return 0; }
static long t_ftell(Card *f) { return (long)f->at; }
static int t_fclose(Card *f) { (void)f; return 0; }
static int t_remove(const char *p) { Card *f = t_find(p); if (f) f->there = 0; return f ? 0 : -1; }
static int t_rename(const char *a, const char *b) {
    Card *f = t_find(a);
    if (!f || t_find(b)) return -1;     /* (as on the console: never over a file that is there) */
    snprintf(f->name, sizeof f->name, "%s", b);
    return 0;
}
static void *t_malloc(size_t n) { return g_mallocs++ == g_no_malloc ? NULL : malloc(n); }
#define FILE Card
#define fopen t_fopen
#define fread t_fread
#define fseek t_fseek
#define ftell t_ftell
#define fclose t_fclose
#define setvbuf(f, b, m, n) ((void)0)
#define remove t_remove
#define rename t_rename
#define fwrite t_fwrite
#define malloc t_malloc
#include "core/hw/snapcopy.c"
#undef malloc

static u64 g_size = 0, g_time = 1700000000;
static int g_stats, g_change_at = -1;
static int t_stat(const char *path, u64 *size, u64 *time) {
    (void)path;
    if (!g_time) return 0;
    *size = g_size;
    *time = g_time + (g_stats++ == g_change_at);
    return 1;
}
static u64 g_room = ~0ull;
static u64 t_room(void) { return g_room; }

static u32 g_seed = 12345;
static u32 rnd(void) { g_seed ^= g_seed << 13; g_seed ^= g_seed >> 17; g_seed ^= g_seed << 5; return g_seed; }

static u32 g_bad, g_cases;
static void fail(const char *what, int kind, u32 at) { if (g_bad++ < 6) printf("snapcopy_check: %s (image %d, at %u)\n", what, kind, (unsigned)at); }

#define MOST (16u * SNAP_BLOCK)
#define GUARD 64u
static u8 g_img[MOST], g_out[MOST + 2 * GUARD];
static const char g_copy[] = "copy", g_tmp[] = "copy.tmp";

static u32 image(int kind) {
    static const char text[] = "the station, the beach, the station again and the casino; ";
    u32 size = kind == 6 ? 5 * SNAP_BLOCK + 124 : MOST;
    for (u32 i = 0; i < size; i++) {
        const int k = kind == 5 || kind == 6 ? (int)(i / 700 % 5) : kind;
        g_img[i] = k == 0 ? 0 : k == 1 ? (u8)text[(i + i / 300) % (sizeof text - 1)] : k == 2 ? (u8)rnd()
                 : k == 3 ? (u8)(i / 90) : (u8)(i % (1 + i / 256 % 9) * 37);
    }
    return size;
}

static int there(const char *p) { FILE *f = fopen(p, "rb"); if (f) fclose(f); return f != NULL; }
static void put(const char *p, const u8 *b, u32 n) {
    FILE *f = fopen(p, "wb");
    memcpy(f->b, b, n);
    f->len = n;
}
static u32 take(const char *p, u8 *b, u32 most) {
    FILE *f = fopen(p, "rb");
    const u32 n = f ? (u32)fread(b, 1, most, f) : 0;
    if (f) fclose(f);
    return n;
}

/* One load; the guards round the image must stay. */
static int load(u32 size, u32 *fnv, int kind, u32 at) {
    memset(g_out, 0xA7, sizeof g_out);
    const int r = snapcopy_load(g_copy, "bin", g_out + GUARD, size, fnv);
    for (u32 i = 0; i < GUARD; i++)
        if (g_out[i] != 0xA7 || g_out[GUARD + size + i] != 0xA7) { fail("written outside the image", kind, at); break; }
    g_cases++;
    return r;
}
static void refused(const char *what, u32 size, int kind, u32 at) {
    u32 f = 0;
    if (load(size, &f, kind, at)) fail(what, kind, at);
    else if (there(g_copy)) { fail("a refused copy is still there", kind, at); remove(g_copy); }
}

int main(int argc, char **argv) {
    g_plant = argc > 1 ? atoi(argv[1]) : 0;
    g_snapcopy_stat = t_stat;
    g_snapcopy_room = t_room;
    static u8 good[MOST + 4096], cut[MOST + 4096];
    u32 packed = 0, fnv = 0;
    for (int kind = 0; kind < 7; kind++) {
        const u32 size = image(kind), want = fnv_words(FNV0, g_img, size);
        g_size = size;
        g_known = want;
        const int made = snapcopy_make(g_copy, "bin", g_img, size, want);
        if (!made || !there(g_copy) || there(g_tmp)) { fail("no copy made", kind, 0); continue; }
        const u32 n = take(g_copy, good, sizeof good);
        packed += n;
        if (load(size, &fnv, kind, 0) != 1 || fnv != want || memcmp(g_out + GUARD, g_img, size)) fail("the image does not come back", kind, 0);
        if (!there(g_copy)) fail("a good copy was deleted", kind, 0);
        const u32 step = 1;
        for (u32 at = 0; at < n; at += step) { put(g_copy, good, at); refused("a copy cut short was taken", size, kind, at); }
        memcpy(cut, good, n);
        cut[n] = 0;
        put(g_copy, cut, n + 1); refused("a copy with a byte more was taken", size, kind, n);
        for (u32 at = 0; at < n; at += step) {
            memcpy(cut, good, n);
            cut[at] ^= (u8)(1u << (at & 7));
            put(g_copy, cut, n); refused("a changed copy was taken", size, kind, at);
        }
        put(g_copy, good, n); g_time++; refused("a copy of a .bin with another time was taken", size, kind, 0); g_time--;
        put(g_copy, good, n); g_size++; refused("a copy of a .bin of another size was taken", size, kind, 0); g_size--;
        put(g_copy, good, n);
        { const u64 t = g_time; g_time = 0; refused("a copy was taken without the .bin's time", size, kind, 0);
          if (snapcopy_make(g_copy, "bin", g_img, size, want) || there(g_copy)) fail("a copy made without the .bin's time", kind, 0);
          g_time = t; }
        /* no memory for reading it: no copy used, and it stays */
        put(g_copy, good, n);
        g_no_malloc = 0; g_mallocs = 0;
        if (load(size, &fnv, kind, 0) != -1 || !there(g_copy)) fail("no memory: the copy must stay", kind, 0);
        g_no_malloc = -1;
        /* a new copy that cannot be made: the old one stays as it was, no .tmp */
#define NOT_MADE(what, at) do { \
            if (snapcopy_make(g_copy, "bin", g_img, size, want)) fail("made all the same: " what, kind, at); \
            if (there(g_tmp)) { fail("a .tmp is left: " what, kind, at); remove(g_tmp); } \
            g_cases++; \
            if (take(g_copy, cut, sizeof cut) != n || memcmp(cut, good, n)) { fail("the old copy changed: " what, kind, at); put(g_copy, good, n); } } while (0)
        for (int w = 0; w < 64; w++) {
            g_fail_write = w; g_writes = 0;
            if (w >= (int)blocks_of(size) + 2) break;
            NOT_MADE("a write failed", (u32)w);
        }
        g_fail_write = -1;
        g_bad_card = 1; g_writes = 0; NOT_MADE("the card keeps other bytes", 0); g_bad_card = 0;
        g_room = size; NOT_MADE("no room", 0); g_room = ~0ull;
        for (int m = 0; m < 3; m++) { g_no_malloc = m; g_mallocs = 0; NOT_MADE("no memory", (u32)m); }
        g_no_malloc = -1;
        g_change_at = 1; g_stats = 0; NOT_MADE("the .bin changed", 0); g_change_at = -1;
        /* the .bin read wrongly once, or another .bin: no copy of that; and one made all the same is not taken */
        for (u32 at = 0; at < size; at += 1 + size / 97) {
            g_img[at] ^= (u8)(1u << (at & 7));
            const u32 other = fnv_words(FNV0, g_img, size);
            if (snapcopy_make(g_copy, "bin", g_img, size, other) || take(g_copy, cut, sizeof cut) != n || memcmp(cut, good, n) || there(g_tmp)) fail("a copy of an unknown image was made", kind, at);
            g_cases++;
            g_known = other;
            if (!snapcopy_make(g_copy, "bin", g_img, size, other)) fail("no copy of the other image", kind, at);
            g_known = want;
            refused("a copy of an unknown image was taken", size, kind, at);
            g_img[at] ^= (u8)(1u << (at & 7));
            put(g_copy, good, n);
        }
        /* and over the old one */
        if (!snapcopy_make(g_copy, "bin", g_img, size, want) || load(size, &fnv, kind, 1) != 1) fail("no new copy over an old one", kind, 0);
    }
    remove(g_copy);
    /* random packed bytes: the unpacker stays inside both sides (memory of exactly their sizes, for the sanitisers too) */
    u32 whole = 0;
    for (u32 k = 0; k < 200000; k++) {
        const u32 sn = rnd() % 40, dn = rnd() % 200;
        u8 *const s = (u8 *)malloc(sn + 1), *const d = (u8 *)malloc(dn + 2 * GUARD);
        for (u32 i = 0; i < sn; i++) s[i] = rnd() & 3 ? (u8)(rnd() & 0x33) : (u8)rnd();
        memset(d, 0xA7, dn + 2 * GUARD);
        whole += (u32)unpack(s, sn, d + GUARD, dn);
        for (u32 i = 0; i < GUARD; i++) if (d[i] != 0xA7 || d[GUARD + dn + i] != 0xA7) { fail("random bytes: written outside", 0, k); break; }
        free(s); free(d);
    }
    printf("snapcopy_check: %s %u loads and makes, 7 images packed to %u bytes, 200000 random blocks (%u whole), %u faults\n",
           g_bad ? "FAILED" : "OK", (unsigned)g_cases, (unsigned)packed, (unsigned)whole, (unsigned)g_bad);
    return g_bad != 0;
}

/* The packed copy of the start-up image: see snapcopy.h. */
#include "core/hw/snapcopy.h"
#include "core/hw/dc_hw.h"
#include "core/hw/gameid.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifndef SNAP_PLANT
#define SNAP_PLANT(k) 0     /* the host test's planted fault k (tests/snapcopy_check.c) */
#endif
#ifndef SNAP_KNOWN
#define SNAP_KNOWN gameid_known_image /* is this the hash of an image that may have a copy? */
#endif
#ifndef SNAP_LOG
#define SNAP_LOG dc_log
#endif

const char *g_snapcopy_path;
int (*g_snapcopy_stat)(const char *path, u64 *size, u64 *time);
u64 (*g_snapcopy_room)(void);

#define SNAP_MAGIC 0x43504153u  /* "SAPC" */
#define SNAP_VERSION 1u
#ifndef SNAP_BLOCK
#define SNAP_BLOCK (1u << 20)
#endif
#define SNAP_READ (1u << 20)    /* bytes of a request to the card at most */
#define SNAP_BLOCKS 16u
#define SNAP_HEAD (10u + SNAP_BLOCKS)   /* words: the header with room for SNAP_BLOCKS sizes, always this long */
enum { H_MAGIC, H_VERSION, H_SIZE, H_TIME0, H_TIME1, H_FNV, H_BLOCKS, H_LEN, H_DATA = H_LEN + SNAP_BLOCKS, H_HEAD, H_ZERO };
_Static_assert(H_ZERO + 1 == SNAP_HEAD, "the header's words");

static int file_stat(const char *path, u64 *size, u64 *time) {
    if (g_snapcopy_stat) return g_snapcopy_stat(path, size, time);
    struct stat st;
    if (stat(path, &st)) return 0;
    *size = (u64)st.st_size;
    *time = (u64)st.st_mtime;
    return 1;
}

/* FNV-1a over little-endian words, going on from h; the last bytes zero-padded (as gameid.c's). One changed word always changes
 * it: each step is a bijection. */
static u32 fnv_words(u32 h, const u8 *p, u32 n) {
    u32 i = 0;
    for (; i + 4 <= n; i += 4) {
        u32 w;
        memcpy(&w, p + i, 4);
        h = (h ^ w) * 16777619u;
    }
    if (i < n) {
        u32 w = 0;
        memcpy(&w, p + i, n - i);
        h = (h ^ w) * 16777619u;
    }
    return h;
}
#define FNV0 2166136261u

/* ---- one block ----------------------------------------------------------------
 *
 * Sequences: a token (literals in the high four bits, copied bytes less 4 in the low ones; 15 = more follow, bytes added up until
 * one is not 255), the literals, a 16-bit distance back, the copied bytes. The last sequence has literals only. */

/* Unpacks s[0, sn) into d[0, dn): 1 only if it gives exactly dn bytes and takes exactly sn. */
static int unpack(const u8 *s, u32 sn, u8 *d, u32 dn) {
    const u8 *const s_end = s + sn;
    u8 *const d0 = d, *const d_end = d + dn;
    for (;;) {
        if (s == s_end) return 0;
        const u32 token = *s++;
        u32 n = token >> 4;
        if (n == 15) for (u32 b = 255; b == 255; n += b) { if (s == s_end) return 0; b = *s++; }
        if (n > (u32)(s_end - s) || n > (u32)(d_end - d)) return 0;
        if (n > 32) { memcpy(d, s, n); d += n; s += n; }
        else {
            for (; n >= 4; n -= 4, d += 4, s += 4) memcpy(d, s, 4);
            for (; n; n--) *d++ = *s++;
        }
        if (s == s_end) return d == d_end;
        if (s_end - s < 2) return 0;
        const u32 dist = s[0] | (u32)s[1] << 8;
        s += 2;
        if (!dist || dist > (u32)(d - d0)) return 0;
        n = token & 15;
        if (n == 15) for (u32 b = 255; b == 255; n += b) { if (s == s_end) return 0; b = *s++; }
        n += 4;
        if (n > (u32)(d_end - d)) return 0;
        const u8 *from = d - dist;
        if (dist == 1) { memset(d, *from, n); d += n; }
        else if (dist >= n && n > 32) { memcpy(d, from, n); d += n; }
        else {
            if (dist >= 4) for (; n >= 4; n -= 4, d += 4, from += 4) memcpy(d, from, 4);
            for (; n; n--) *d++ = *from++;
        }
    }
}

#define HASH_BITS 15
typedef struct { u32 at[1u << HASH_BITS]; u16 back[1u << 16]; } Pack;  /* the last place with a hash + 1; how far back the one before is */

static u8 *put_len(u8 *o, u32 n) { for (; n >= 255; n -= 255) *o++ = 255; *o++ = (u8)n; return o; }

/* Packs s[0, sn) into o[0, on); the packed size, 0 if it does not get shorter than on. */
static u32 pack(Pack *p, const u8 *s, u32 sn, u8 *o, u32 on) {
    memset(p, 0, sizeof *p);
    u8 *const o0 = o;
    u32 lit = 0, i = 0;             /* the literals not written yet start at lit */
    for (;;) {
        u32 best = 0, dist = 0;
        if (i + 12 <= sn) {
            u32 w;
            memcpy(&w, s + i, 4);
            const u32 h = w * 2654435761u >> (32 - HASH_BITS);
            u32 c = p->at[h];
            const u32 far = c ? i - (c - 1) : 0;
            p->at[h] = i + 1;
            p->back[i & 0xFFFFu] = far && far < 0x10000u ? (u16)far : 0;
            for (int tries = 8; c && tries; tries--) {
                const u32 j = c - 1;
                if (i - j > 0xFFFFu) break;
                if (s[j + best] == s[i + best] && !memcmp(s + j, s + i, 4)) {
                    u32 n = 4;
                    while (i + n < sn - 5 && s[j + n] == s[i + n]) n++;
                    if (n > best) { best = n; dist = i - j; if (n > 256) break; }
                }
                const u32 b = p->back[j & 0xFFFFu];
                c = b ? c - b : 0;
            }
        }
        if (!best && i < sn) { i++; continue; }
        const u32 n = i - lit;
        if ((u32)(o - o0) + n + n / 255 + best / 255 + 8 > on) return 0;
        *o++ = (u8)((n < 15 ? n : 15) << 4 | (best ? best - 4 < 15 ? best - 4 : 15 : 0));
        if (n >= 15) o = put_len(o, n - 15);
        memcpy(o, s + lit, n);
        o += n;
        if (!best) return (u32)(o - o0);
        *o++ = (u8)dist;
        *o++ = (u8)(dist >> 8);
        if (best - 4 >= 15) o = put_len(o, best - 4 - 15);
        /* the places inside the copy that later ones may find (every one of a short copy, some of a long one) */
        const u32 step = best < 64 ? 1 : 16;
        for (u32 k = i + 1; k < i + best && k + 12 <= sn; k += step) {
            u32 w;
            memcpy(&w, s + k, 4);
            const u32 h = w * 2654435761u >> (32 - HASH_BITS), c = p->at[h], far = c ? k - (c - 1) : 0;
            p->at[h] = k + 1;
            p->back[k & 0xFFFFu] = far && far < 0x10000u ? (u16)far : 0;
        }
        i += best;
        lit = i;
    }
}

/* ---- the file ---------------------------------------------------------------- */

static u32 blocks_of(u32 size) { return (size + SNAP_BLOCK - 1) / SNAP_BLOCK; }
static u32 block_size(u32 size, u32 b) { return size - b * SNAP_BLOCK < SNAP_BLOCK ? size - b * SNAP_BLOCK : SNAP_BLOCK; }

/* The whole file in memory (free it), read in pieces of 1 MiB; NULL: not there, too small, too large or no memory (*n: ~0). */
static u8 *read_all(const char *path, u32 most, u32 *n) {
    *n = 0;
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    setvbuf(f, NULL, _IONBF, 0);
    u8 *m = NULL;
    long len = fseek(f, 0, SEEK_END) ? -1 : ftell(f);
    if (len >= (long)(SNAP_HEAD * 4u) && (u32)len <= most && !fseek(f, 0, SEEK_SET)) {
        m = (u8 *)malloc((size_t)len);
        if (!m) *n = ~0u;
        u32 got = 0;
        while (m && got < (u32)len) {
            const size_t k = fread(m + got, 1, (u32)len - got < SNAP_READ ? (u32)len - got : SNAP_READ, f);
            if (!k) break;
            got += (u32)k;
        }
        if (got != (u32)len) { free(m); m = NULL; }
    }
    fclose(f);
    if (m) *n = (u32)len;
    return m;
}

/* Is m[0, n) a whole copy of an image of size bytes with this time? NULL, or why not. */
static const char *check(const u8 *m, u32 n, u32 size, u64 time) {
    u32 h[SNAP_HEAD], sum = SNAP_HEAD * 4u;
    if (n < sum) return "cut short";
    memcpy(h, m, sizeof h);
    if (h[H_MAGIC] != SNAP_MAGIC || h[H_VERSION] != SNAP_VERSION) return "not one of this version";
    if ((fnv_words(FNV0, m, H_HEAD * 4u) != h[H_HEAD] && !SNAP_PLANT(4)) || h[H_ZERO] || h[H_BLOCKS] != blocks_of(size) || h[H_BLOCKS] > SNAP_BLOCKS)
        return "damaged";
    if (h[H_SIZE] != size || ((h[H_TIME0] != (u32)time || h[H_TIME1] != (u32)(time >> 32)) && !SNAP_PLANT(1)))
        return "of another postpal-main-ram.bin";
    if (!SNAP_KNOWN(h[H_FNV]) && !SNAP_PLANT(7) && !SNAP_PLANT(8)) return "of an unknown image";
    for (u32 b = 0; b < h[H_BLOCKS]; b++) {
        if (h[H_LEN + b] > n - sum) return "cut short";
        sum += h[H_LEN + b];
    }
    if (sum != n) return "damaged";      /* (bytes behind the last block) */
    if (fnv_words(FNV0, m + SNAP_HEAD * 4u, n - SNAP_HEAD * 4u) != h[H_DATA] && !SNAP_PLANT(3)) return "damaged";
    return NULL;
}

/* Block b of a checked copy into d; *at: where its packed bytes are, moved on. */
static int block(const u8 *m, u32 size, u32 b, u32 *at, u8 *d) {
    u32 len;
    memcpy(&len, m + (H_LEN + b) * 4u, 4);
    const u32 n = block_size(size, b);
    const u8 *const s = m + *at;
    *at += len;
    if (len == n) { memcpy(d, s, n); return 1; }
    return unpack(s, len, d, n);
}

int snapcopy_load(const char *copy, const char *bin, u8 *ram, u32 size, u32 *fnv) {
    u64 bin_size, time;
    u32 n;
    u8 *const m = read_all(copy, size + SNAP_HEAD * 4u, &n);
    const char *why = "cut short";
    if (m) {
        why = !file_stat(bin, &bin_size, &time) || (bin_size != size && !SNAP_PLANT(2)) || !time ? "of another postpal-main-ram.bin" : check(m, n, size, time);
        u32 at = SNAP_HEAD * 4u;
        for (u32 b = 0; b < blocks_of(size) && !why; b++)
            if (!block(m, size, b, &at, ram + b * SNAP_BLOCK)) why = "damaged";
        if (!why) memcpy(fnv, m + H_FNV * 4u, 4);
        free(m);
        if (!why) {
            SNAP_LOG("boot: postpal-main-ram.bin from its packed copy (%u bytes)\n", (unsigned)n);
            return 1;
        }
    } else if (n == ~0u) {
        SNAP_LOG("boot: no memory for the packed copy of postpal-main-ram.bin\n");
        return -1;
    }
    FILE *f = fopen(copy, "rb");
    if (f) {
        fclose(f);
        remove(copy);
        SNAP_LOG("boot: the packed copy of postpal-main-ram.bin is %s: deleted, and the .bin is read\n", why);
    }
    return 0;
}

int snapcopy_make(const char *copy, const char *bin, const u8 *ram, u32 size, u32 fnv) {
    u64 bin_size, time;
    if (!SNAP_KNOWN(fnv) && !SNAP_PLANT(7)) {
        SNAP_LOG("boot: no packed copy of postpal-main-ram.bin: it is not one of the two known images, so it is read itself every time\n");
        return 0;
    }
    if (blocks_of(size) > SNAP_BLOCKS || !file_stat(bin, &bin_size, &time) || bin_size != size || !time) {
        SNAP_LOG("boot: no packed copy of postpal-main-ram.bin: the card does not tell its size or its time\n");
        return 0;
    }
    if (g_snapcopy_room && g_snapcopy_room() < (u64)size + (1u << 20)) { SNAP_LOG("boot: no room for a packed copy of postpal-main-ram.bin\n"); return 0; }
    char tmp[600];
    if ((size_t)snprintf(tmp, sizeof tmp, "%s.tmp", copy) >= sizeof tmp) return 0;
    u32 h[SNAP_HEAD], total = SNAP_HEAD * 4u;
    memset(h, 0, sizeof h);
    h[H_MAGIC] = SNAP_MAGIC; h[H_VERSION] = SNAP_VERSION; h[H_SIZE] = size;
    h[H_TIME0] = (u32)time; h[H_TIME1] = (u32)(time >> 32);
    h[H_FNV] = fnv; h[H_BLOCKS] = blocks_of(size); h[H_DATA] = FNV0;
    Pack *const p = (Pack *)malloc(sizeof *p);
    u8 *const o = (u8 *)malloc(SNAP_BLOCK + 4);
    FILE *f = p && o ? fopen(tmp, "wb") : NULL;
    int ok = f != NULL;
    const char *why = f ? "a write failed" : p && o ? "it cannot be written" : "no memory";
    if (f) setvbuf(f, NULL, _IONBF, 0);
    ok = ok && fwrite(h, 1, sizeof h, f) == sizeof h;
    /* the hash of the packed bytes runs over words: a block's last bytes, if fewer than 4, go in front of the next block */
    u32 keep = 0;
    for (u32 b = 0; ok && b < h[H_BLOCKS]; b++) {
        const u8 *const s = ram + b * SNAP_BLOCK;
        const u32 n = block_size(size, b);
        u32 len = pack(p, s, n, o + keep, n);
        if (!len || len >= n) { memcpy(o + keep, s, n); len = n; }
        h[H_LEN + b] = len;
        total += len;
        const u32 have = keep + len, now = b + 1 == h[H_BLOCKS] ? have : have & ~3u;
        h[H_DATA] = fnv_words(h[H_DATA], o, now);
        ok = fwrite(o, 1, now, f) == now;
        keep = have - now;
        memmove(o, o + now, keep);
    }
    h[H_HEAD] = fnv_words(FNV0, (const u8 *)h, H_HEAD * 4u);
    ok = ok && !fseek(f, 0, SEEK_SET) && fwrite(h, 1, sizeof h, f) == sizeof h;
    if (f && fclose(f)) ok = 0;
    free(p);
    /* read back, unpacked, compared */
    if (ok && !SNAP_PLANT(5)) {
        u32 n, at = SNAP_HEAD * 4u;
        u8 *const m = read_all(tmp, size + SNAP_HEAD * 4u, &n);
        why = m ? "it reads back otherwise" : "it cannot be read back";
        if (!m && n == ~0u) why = "no memory to read it back";
        ok = m && n == total && !check(m, n, size, time);
        for (u32 b = 0; ok && b < h[H_BLOCKS]; b++)
            ok = block(m, size, b, &at, o) && !memcmp(o, ram + b * SNAP_BLOCK, block_size(size, b));
        free(m);
    }
    free(o);
    /* the .bin must still be the one it was made from */
    u64 size2, time2;
    if (ok && !(file_stat(bin, &size2, &time2) && size2 == bin_size && time2 == time) && !SNAP_PLANT(6)) { ok = 0; why = "the .bin changed"; }
    if (ok) {
        remove(copy);
        if (rename(tmp, copy)) { ok = 0; why = "it cannot be renamed"; }
    }
    if (!ok) {
        if (f) remove(tmp);
        SNAP_LOG("boot: no packed copy of postpal-main-ram.bin: %s\n", why);
        return 0;
    }
    SNAP_LOG("boot: a packed copy of postpal-main-ram.bin for the next starts: %u bytes\n", (unsigned)total);
    return 1;
}

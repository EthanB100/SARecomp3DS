/* The fast mode's sync table against the generated tables (fast_sync.h; the list: fast_sync.def). */
#include "core/fast/fast_sync.h"

#ifdef FAST_SYNC_BUILD
#include "core/recomp.h"
#include "core/recomp_func.h"
#include <string.h>

/* The .def's lines; the kind is kept as its name, so any kinds the table defines are accepted. */
static const FastSyncRange g_fs_def[] = {
#define FS(lo, hi, kind, name) {(u32)(lo), (u32)(hi), #kind, name},
#include "core/fast/fast_sync.def"
#undef FS
};
#define FS_N ((int)(sizeof(g_fs_def) / sizeof(g_fs_def[0])))

static FastSyncRange g_fs[FS_N];   /* sorted by lo */
static int g_fs_ready;
/* A filter in front of the search: bit k = some range has a byte in the 256-byte chunk k of main RAM (64K chunks,
 * 8 KiB). A block covers at most 48 instructions plus a slot (100 bytes), so it touches at most two chunks. */
static u8 g_fs_chunk[(16u << 20) >> 8 >> 3];
static FastSyncCheck g_fs_check;
static u32 g_fs_touch[FS_N], g_fs_first[FS_N];   /* per range: blocks whose bytes touch it, the first one's pc */

static void fs_init(void) {
    if (g_fs_ready) return;
    memcpy(g_fs, g_fs_def, sizeof g_fs);
    for (int i = 1; i < FS_N; i++)   /* insertion sort: a few dozen lines */
        for (int j = i; j > 0 && g_fs[j - 1].lo > g_fs[j].lo; j--) {
            FastSyncRange t = g_fs[j]; g_fs[j] = g_fs[j - 1]; g_fs[j - 1] = t;
        }
    for (int i = 0; i < FS_N; i++) {
        u32 lo = g_fs[i].lo & 0xFFFFFFu, hi = (g_fs[i].hi & 0xFFFFFFu) + 1u;   /* the last instruction's 2 bytes */
        for (u32 p = lo; p <= hi; p += 256u - (p & 255u)) g_fs_chunk[p >> 11] |= (u8)(1u << ((p >> 8) & 7));
        g_fs_chunk[hi >> 11] |= (u8)(1u << ((hi >> 8) & 7));
    }
    g_fs_ready = 1;
}


static inline int chunk_hit(u32 off) { return (g_fs_chunk[off >> 11] >> ((off >> 8) & 7)) & 1; }

/* the first range that the main-RAM offsets [a, b] (inclusive) touch, or -1: the ranges do not overlap, so the first
 * whose last byte is not below a */
static int find_span(u32 a, u32 b) {
    for (int i = 0; i < FS_N; i++) {
        u32 lo = g_fs[i].lo & 0xFFFFFFu, hi = (g_fs[i].hi & 0xFFFFFFu) + 1u;
        if (hi < a) continue;
        return lo <= b ? i : -1;
    }
    return -1;
}

static int span(u32 pc, u32 len) {
    if ((pc & 0x1C000000u) != 0x0C000000u || !len) return -1;
    fs_init();
    u32 a = pc & 0xFFFFFFu, b = a + len - 1u;
    if (b >= (16u << 20)) b = (16u << 20) - 1u;
    if (!chunk_hit(a) && !chunk_hit(b)) return -1;
    return find_span(a, b);
}

int fast_sync_find(u32 pc) { return span(pc, 2); }
int fast_sync_cover(u32 pc, u32 n) { return n ? span(pc, 2u * n) : -1; }
int fast_sync_bytes(u32 pc, u32 bytes) { return span(pc, bytes); }

void fast_sync_selfcheck(void) {
    FastSyncCheck *k = &g_fs_check;
    memset(k, 0, sizeof *k);
    memset(g_fs_touch, 0, sizeof g_fs_touch);
    fs_init();
    for (unsigned i = 0; i < g_recomp_block_count; i++) {
        const RecompBlock *b = &g_recomp_blocks[i];
        k->blocks++;
        if (fast_sync_find(b->pc) >= 0) k->start++;
        if (fast_sync_cover(b->pc, b->n) >= 0) k->cover++;
        int r = fast_sync_bytes(b->pc, b->bytes);
        if (r >= 0) {
            k->touch++;
            if (!g_fs_touch[r]++) g_fs_first[r] = b->pc;
        }
    }
    for (unsigned f = 0; f < g_recomp_func_count; f++) {
        const RecompFunc *rf = &g_recomp_funcs[f];
        k->funcs++;
        for (u32 j = 0; j < rf->nmem; j++) {
            const RecompFuncMember *m = &g_recomp_func_members[rf->mem0 + j];
            if (fast_sync_bytes(m->pc, m->bytes) >= 0) { k->fbad++; break; }
        }
    }
    k->done = 1;
#ifdef SA_FAST_UNTIMED
    fast_sync_report();
#endif
}

void fast_sync_report(void) {
    const FastSyncCheck *k = &g_fs_check;
    if (!k->done) return;
    dc_log("sync: self-check of %d ranges: %u of %u blocks start in one, %u cover one, %u touch one (refused in fast "
           "mode); %u of %u functions have such a member\n", FS_N, k->start, k->blocks, k->cover, k->touch, k->fbad,
           k->funcs);
#ifdef SA_FAST_UNTIMED
    if (k->start || k->cover || k->touch || k->fbad)
        dc_log("sync: WARNING: the untimed set reaches into sync ranges (generated with another fast_sync.def?): "
               "regenerate it (tools/regen_tables.sh --untimed)\n");
#endif
    for (int r = 0; r < FS_N; r++)
        if (g_fs_touch[r])
            dc_log("sync: %08X-%08X %s (%s): %u blocks touch it (first at %08X): the interpreter owns it in fast mode\n",
                   g_fs[r].lo, g_fs[r].hi, g_fs[r].name, g_fs[r].kind, g_fs_touch[r], g_fs_first[r]);
}

#else
typedef int fast_sync_empty; /* the exact engine's 3DS builds (no longer made): nothing */
#endif

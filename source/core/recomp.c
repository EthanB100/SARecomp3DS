/* Runtime for recompiled SH-4 blocks: PC lookup and code verification.
 *
 * Overlays are loaded over the same addresses, so a block is trusted only
 * while its code bytes still hash to the value recorded at generation time.
 * The bytes a cached verdict depends on are watched per 32-byte line with a
 * word filter (g_code_line: only the variant that matched, plus the PC's
 * first word when none did). A store into a watched word drops its line's
 * watch, marks the line's 256-byte chunk written, bumps g_cpu.code_gen and
 * empties the front cache, so every PC goes through recomp_lookup_slow
 * again; a verdict is reused only while the maximum epoch over every chunk
 * of its range is unchanged, else the bytes are hashed again (recomp.h).
 * recomp_lookup_slow asks a second level kept by PC before the full lookup
 * (L2Ent): an entry stands while the chunks its lookup read are unwritten. */
#include "core/recomp.h"
#ifndef __3DS__
#include "core/fast/stephash.h"
#endif
#include "core/recomp_func.h"
#include "core/hw/mem.h"
#include "core/natives/ninja_native.h"
#include "core/natives/water.h"
#include "core/natives/game_native.h"
#include "core/natives/game_native2.h"
#include "core/natives/matrix_native.h"
#include "core/natives/shcdiv_native.h"
#include "core/natives/movie_native.h"
#include "core/natives/objfar.h"
#include "core/natives/trails_on.h"
#include "core/idle_skip.h"
#include "core/fast/fast.h"
#include "core/fast/fast_sync.h"
#include "core/keymix.h"
#include "core/whole.h"

#include <stdlib.h>
#include <stdio.h>

#ifdef RECOMP_EMPTY
/* Built without generated blocks (source/recomp/ empty): interpreter only. */
const RecompBlock g_recomp_blocks[] = {{0, 0, 0, 0, 0}};
const unsigned g_recomp_block_count = 0;
const u32 g_recomp_dir[1] = {0};
#endif
RecompFuncStats g_func_stats;

int g_recomp_enabled = 1;
RecompStats g_recomp_stats;
/* recomp_code_ok calls (the native and idle-skip lookups' code checks): a
 * lookup during which this moved depends on native code ranges, which the
 * second level does not keep (L2Ent) */
static u32 g_code_checks;

/* Per 256-byte chunk of main RAM: the epoch of its bytes (see page_epoch);
 * 0 = written since it was last read (code_line_written). */
static u32 g_page_epoch[RECOMP_CHUNKS];
/* Newest chunk epoch (see page_epoch). It and g_cpu.code_gen only ever advance,
 * recomp_init included: the first boot gives both 1, as before. */
static u32 g_epoch_clock;
/* Per 32-byte line of main RAM: the watched words, bit w = word w (mem.h).
 * Exact to the word: a store counts only if it lands on block bytes (the game
 * keeps variables right after some code). */
#if !SA_FIXED_TABLES
u8 g_code_line[RECOMP_LINES + MEM_LINES_OVER]; /* 3DS: at a fixed address (mem.h) */
#endif
/* g_cpu.code_gen (sh4.h) is the code-watch generation: 1 after the first recomp_init */
#if !SA_FIXED_TABLES
RecompFront g_recomp_front[RECOMP_FRONT]; /* 3DS: at a fixed address (recomp.h) */
#endif
/* Per front-cache slot: the table index of the generated block the slot
 * holds, or FRONT_BI_NONE (no block, a native block or an idle-skip entry).
 * Valid while the slot's pc is the one asked for: recomp_lookup_slow sets
 * both, and emptying a slot changes its pc. recomp_lookup_fit starts its
 * scan there instead of searching the directory (see there). */
#define FRONT_BI_NONE 0xFFFFFFFFu
static u32 g_front_bi[RECOMP_FRONT];
/* Per block: (epoch of its bytes when last checked << 1) | the check's
 * result; 0 = never checked (epochs start at 1). */
static u32 *g_blk_state;
static int g_have_blocks;    /* the table passed recomp_init's checks */
static u32 g_func_n;         /* function tier: functions resolved (0: the tier is off); see func_init */
static void func_init(void);
#ifdef RECOMP_LINKS_ON
static void links_forget(void);
#endif

/* The generated table is sorted by main-RAM offset (pc & 0xFFFFFF), then PC,
 * then v2 before threaded, then longest first, and g_recomp_dir (generated rodata, recomp.h) holds
 * for every 64-byte stretch of main RAM the index of its first block. So the
 * variants of a PC (overlays: up to about 40 at one address in the stage
 * area, over 200 with the event overlays) are contiguous, a lookup searches
 * only its stretch (binary search: the event area's busiest stretch holds
 * about 1,100 blocks), and nothing is built or allocated at start-up for
 * 250,000+ blocks. */
static inline int first_block(u32 pc) {
    u32 off = pc & (RAM_SIZE - 1), p = off >> RECOMP_DIR_SHIFT;
    u32 lo = g_recomp_dir[p], hi = g_recomp_dir[p + 1];
    const u32 end = hi;
    if (hi - lo <= 8) {
        /* a short stretch (the usual case, about 4 blocks): step through it; the same first index as the halving below */
        while (lo < hi) {
            u32 mp = g_recomp_blocks[lo].pc, mo = mp & (RAM_SIZE - 1);
            if (mo < off || (mo == off && mp < pc)) lo++; else break;
        }
    } else {
        while (lo < hi) {   /* first block whose (offset, pc) is not below (off, pc) */
            u32 mid = lo + ((hi - lo) >> 1);
            u32 mp = g_recomp_blocks[mid].pc, mo = mp & (RAM_SIZE - 1);
            if (mo < off || (mo == off && mp < pc)) lo = mid + 1; else hi = mid;
        }
    }
    return lo < end && g_recomp_blocks[lo].pc == pc ? (int)lo : -1;
}

/* Front-cache slots filled since the last recomp_invalidate(). Every other
 * slot is empty (emptied by init or by that invalidation), so emptying only
 * these is the same as emptying the whole table. A copy loop over code
 * refills only a few slots between two code-line writes; after normal play
 * the log has overflowed and the whole table is emptied (code writes are
 * rare: about 0.1 per frame on average over a long session). */
#define FILL_LOG 256
static u32 g_fill_log[FILL_LOG];
static u32 g_fill_n;         /* fills since then; FILL_LOG + 1 = overflowed (saturates) */

/* Emptying a slot writes only its pc, and the value does not hash to the
 * slot: FRONT_EMPTY everywhere but in FRONT_EMPTY's own slot, which gets
 * FRONT_EMPTY2. recomp_find, recomp_next_ok and recomp_lookup_fit test the
 * slot of the PC they want, so a PC equal to an emptied slot's pc would hash
 * to another slot: no PC matches, whatever c->pc holds (0xFFFFFFFF
 * included), and n and fn are left as they were (recomp.h). One store per
 * slot: a full flush writes 32K words instead of 96K. */
#define FRONT_EMPTY 0xFFFFFFFFu
#define FRONT_EMPTY2 0xFFFFFFFDu
#define FRONT_EMPTY_SLOT RECOMP_SLOT(FRONT_EMPTY)
_Static_assert(RECOMP_SLOT(FRONT_EMPTY2) != FRONT_EMPTY_SLOT, "the two empty values must hash to different slots");

#ifdef RECOMP_CLINKS_ON
static void clinks_kill(void);
static void clinks_init(void);
static void clinks_field(void);
static void clink_note(u32 pc, const RecompFront *fe);
#define CLINKS_KILL() clinks_kill()
#define CLINK_NOTE(pc, fe) clink_note((pc), (fe))
#else
#define CLINKS_KILL() ((void)0)
#define CLINK_NOTE(pc, fe) ((void)0)
#endif
int g_clinks_on = 1;

static inline void front_empty(u32 slot) {
    g_recomp_front[slot].pc = slot == FRONT_EMPTY_SLOT ? FRONT_EMPTY2 : FRONT_EMPTY;
}

/* A slot is empty when its pc does not hash to it (zero-filled slots before
 * the first recomp_init aside, which nothing looks at). */
static inline int front_is_empty(u32 slot) { return RECOMP_SLOT(g_recomp_front[slot].pc) != slot; }

static void front_empty_all(void) {
    CLINKS_KILL();
    whole_kill();
    for (u32 i = 0; i < RECOMP_FRONT; i++) g_recomp_front[i].pc = FRONT_EMPTY;
    g_recomp_front[FRONT_EMPTY_SLOT].pc = FRONT_EMPTY2;
    g_fill_n = 0;
}

/* Second level: the results of recent full lookups, kept by PC (4-way sets,
 * first in first out; 16K entries, 256 KB) and asked before a full lookup.
 * Measured on the host: 98% of the slow lookups (432 per field
 * over play3b, 497 over az-0001) found their slot holding another PC (two hot
 * PCs that share a slot evict each other on every pass), and after the code
 * writes of a load most PCs come back to unchanged code; a 4-way 16K second
 * level answers 95% of them (DM 16K 90%, 4-way 8K 93%), a full lookup costs
 * about 200 ARM instructions (the native filters, the directory, the
 * verdict), a hit about 40.
 *
 * An entry holds what a full lookup of pc found (the block, or none) and the
 * chunks that lookup read: the generated variants of pc it examined, which
 * all start at pc, so the chunks of pc .. pc + longest - 1 (nc = 0 when pc
 * has no variant: the result depends on nothing that changes), with the
 * newest epoch over them then. It is used only while that epoch is
 * unchanged, i.e. no chunk of the range was written since (a written chunk
 * holds 0 until it is read again, then a new epoch above every older one:
 * range_epoch). Then a full lookup now would read the same epochs, reuse
 * every verdict it reused or made then (a block's cached verdict changes only
 * with its range's epoch), hash nothing, watch nothing new (every word it
 * watched still is: only code_line_written drops a watch, and it zeroes the
 * chunk's epoch) and find the same block: a hit is exactly what
 * recomp_lookup_slow would give, and restores the slot as it would. Not kept:
 * lookups that ran a native table's code check (recomp_code_ok: native and
 * idle-skip entry PCs, whose verdicts depend on other ranges), native results,
 * and PCs outside main RAM (their lookup is short). recomp_init empties the
 * table; code-line writes leave it alone (entries check their own chunks). */
#define L2_SET_BITS 12
#define L2_WAYS 4
typedef struct L2Ent {
    u32 pc;     /* FRONT_EMPTY: unused (never a main-RAM PC) */
    u32 ep;     /* the newest epoch over chunks c0 .. c0 + nc - 1 when the lookup ran (0 when nc = 0) */
    u16 c0, nc; /* the chunks the lookup read */
    u32 bi;     /* the block it found (table index), or FRONT_BI_NONE: none */
} L2Ent;
static L2Ent g_l2[(1u << L2_SET_BITS) * L2_WAYS];

#ifndef __3DS__
RecompFrontLog g_front_log;
static struct { u32 n, a, b; } g_front_conf[RECOMP_FRONT]; /* conflict misses per slot, the last pair */
static int g_cw_dma;           /* code_line_written is called from mem_code_write_range */

/* The slots with the most conflict misses (host summary of SA_FRONTLOG). */
void recomp_front_report(int top) {
    static u8 done[RECOMP_FRONT];
    memset(done, 0, sizeof done);
    for (int k = 0; k < top; k++) {
        u32 best = 0, bn = 0;
        for (u32 i = 0; i < RECOMP_FRONT; i++)
            if (!done[i] && g_front_conf[i].n > bn) { bn = g_front_conf[i].n; best = i; }
        if (!bn) break;
        done[best] = 1;
        dc_log("front conflict: slot %05X %u misses, last %08X <- %08X\n", best, bn, g_front_conf[best].a,
               g_front_conf[best].b);
    }
}

static void front_log_lookup(u32 pc, u32 slot) {
    u32 old = g_recomp_front[slot].pc;
    if (front_is_empty(slot)) { g_front_log.lk_empty++; return; }
    g_front_log.lk_conflict++;
    g_front_conf[slot].n++;
    g_front_conf[slot].a = old;
    g_front_conf[slot].b = pc;
}
#endif

void recomp_invalidate(void) {
    CLINKS_KILL(); /* the call links' entries are copies of front-cache answers (recomp.h RECOMP_CLINK) */
    whole_kill();  /* and so are the cells of the whole functions' calls (whole.h) */
#ifndef __3DS__
    g_front_log.emptied += g_fill_n > FILL_LOG ? RECOMP_FRONT : g_fill_n;
#endif
    if (g_fill_n > FILL_LOG) {
        front_empty_all();
        g_recomp_stats.flushes++;
        return;
    }
    for (u32 i = 0; i < g_fill_n; i++) front_empty(g_fill_log[i]);
    g_fill_n = 0;
}

#ifdef SA_HWTEST
/* Hardware-test profiling (where.h): the kind of each front-cache entry, in RecompFront.pad. The generated blocks
 * sit in the image in link order: the v2 blocks, the function tier, the threaded tier's library, the threaded
 * blocks (checked with nm on a hardware-test ELF; tools/reports/whereprof.py and docs/CONSOLE_TESTING.md), so a block
 * function above the highest function-tier function is a threaded block. Without a function tier every
 * generated block counts as v2. */
uintptr_t g_wh_thr_lo = UINTPTR_MAX;
static void wh_init(void) {
    uintptr_t hi = 0;
    for (unsigned i = 0; i < g_recomp_func_count; i++)
        if ((uintptr_t)g_recomp_funcs[i].fn > hi) hi = (uintptr_t)g_recomp_funcs[i].fn;
    g_wh_thr_lo = hi ? hi + 1 : UINTPTR_MAX;
}
/* own: the block's own function; used: what the front cache will run (the function tier's function, or own) */
static inline u32 wh_gen(RecompFn own, RecompFn used) {
    return used != own ? WH_FN : (uintptr_t)own >= g_wh_thr_lo ? WH_THR : WH_V2;
}
#define WH_INIT() wh_init()
#define WH_GEN(own, used) wh_gen((own), (used))
#else
#define WH_INIT() ((void)0)
#define WH_GEN(own, used) 0u
#endif

void recomp_init(void) {
    unsigned n = g_recomp_block_count;
    WH_INIT();
    water_forget();
    /* Advanced, not reset: the natives and the idle skip cache (epoch, ok)
     * pairs and g_cpu.code_gen values of their own, which a second boot in one
     * process would otherwise meet again with stale verdicts. Every chunk
     * gets an epoch no cached pair holds, and g_cpu.code_gen a new value. */
    const u32 e = ++g_epoch_clock;
    for (u32 i = 0; i < RECOMP_CHUNKS; i++) g_page_epoch[i] = e;
    memset(g_code_line, 0, RECOMP_LINES);
    ++g_cpu.code_gen;
    objfar_forget(); /* main RAM is another one now */
#ifdef RECOMP_CLINKS_ON
    clinks_init(); /* every entry empty (the 3DS's table is fresh memory) */
#ifndef __3DS__
    if (getenv("SA_CLINKS")) g_clinks_on = atoi(getenv("SA_CLINKS")); /* host: SA_CLINKS=0, nothing is filled */
#endif
#endif
    front_empty_all();
    for (u32 i = 0; i < sizeof(g_l2) / sizeof(g_l2[0]); i++) g_l2[i].pc = FRONT_EMPTY;
#ifdef RECOMP_LINKS_ON
    g_links_dead = 1; /* verified when fast mode starts (recomp_fast_refresh) */
    g_cpu.irq_dirty = 1;
    links_forget();
#endif
#ifdef RECOMP_RLINKS_ON
    recomp_rl_init();
#endif
    g_have_blocks = 0;
    g_func_n = 0;
#ifdef RECOMP_EMPTY
    return; /* no tables, and the stand-in directory above has one entry: nothing below may index it */
#endif
    if (!n) return;
    /* The order and the directory are what every lookup relies on: check
     * both once (a table from an older generator has no directory and does
     * not link). */
    unsigned pcs = 1;
    for (unsigned i = 0; i < n; i++) {
        const RecompBlock *b = &g_recomp_blocks[i];
        u32 p = (b->pc & (RAM_SIZE - 1)) >> RECOMP_DIR_SHIFT;
        int order = 1;
        if (i) {
            const RecompBlock *a = b - 1;
            u32 oa = a->pc & (RAM_SIZE - 1), ob = b->pc & (RAM_SIZE - 1);
            order = oa < ob || (oa == ob && a->pc <= b->pc);
            pcs += a->pc != b->pc;
        }
        if (!order || (b->pc & 0x1C000000u) != 0x0C000000u || i < g_recomp_dir[p] || i >= g_recomp_dir[p + 1]) {
            dc_log("recomp: block table out of order at %u (regenerate source/recomp): recompiler OFF\n", i);
            g_recomp_enabled = 0;
            return;
        }
    }
    if (g_recomp_dir[RECOMP_DIR] != n) {
        dc_log("recomp: block directory does not end at %u (regenerate source/recomp): recompiler OFF\n", n);
        g_recomp_enabled = 0;
        return;
    }
    free(g_blk_state);
    g_blk_state = (u32 *)calloc(n, sizeof(u32));
    if (!g_blk_state) {
        dc_log("recomp: out of memory (%u bytes): recompiler OFF\n", (unsigned)(n * sizeof(u32)));
        g_recomp_enabled = 0;
        return;
    }
    g_have_blocks = 1;
    dc_log("recomp: %u blocks at %u PCs, %u bytes of state\n", n, pcs, (unsigned)(n * sizeof(u32)));
    func_init();
#ifdef FAST_SYNC_BUILD
    fast_sync_selfcheck(); /* the fast mode's sync table against these tables (fast_sync.h; logs only) */
#endif
}

static u32 code_hash(u32 pc, u32 bytes) {
    u32 h = 2166136261u;
    const u8 *p = g_ram + (pc & (RAM_SIZE - 1));
    if (bytes > RAM_SIZE - (pc & (RAM_SIZE - 1))) return 0;
    for (u32 i = 0; i < bytes; i++) h = (h ^ p[i]) * 16777619u;
    return h;
}

/* Chunk epochs come from one global clock: a chunk that was written gets a
 * value no chunk had before. So the newest epoch over a byte range changes
 * exactly when one of its chunks was written since it was last read: if
 * none was, every epoch and the maximum are unchanged; if one was, its new
 * epoch exceeds every value that existed then, the old maximum included.
 * (The previous e0 ^ e1 * K of the first and last chunk missed writes into
 * middle chunks and could alias.) */
static inline u32 page_epoch(u32 page) {
    if (!g_page_epoch[page]) g_page_epoch[page] = ++g_epoch_clock; /* written since the last read */
    return g_page_epoch[page];
}

/* Epoch of the `bytes` main-RAM bytes at address lo: every chunk they touch
 * counts, however many (native blocks verify ranges of up to 0x3CC bytes). */
static u32 range_epoch(u32 lo, u32 bytes) {
    u32 hi = lo + (bytes ? bytes : 1u) - 1;
    u32 p = (lo & 0xFFFFFFu) >> RECOMP_CHUNK_SHIFT, last = (hi & 0xFFFFFFu) >> RECOMP_CHUNK_SHIFT, ep = 0;
    for (;;) {
        u32 e = page_epoch(p);
        if (e > ep) ep = e;
        if (p == last) return ep;
        p = (p + 1) & (RECOMP_CHUNKS - 1);
    }
}

/* Code check for native blocks (ninja_native.c): the same epochs, watch and
 * hash as a generated block below, for an arbitrary byte range. */
int recomp_code_ok(u32 lo, u32 bytes, u32 hash, u32 *epoch, u8 *ok) {
    g_code_checks++;
    return recomp_range_ok(lo, bytes, hash, epoch, ok);
}

/* The check itself, for a verdict that no kept lookup depends on (whole.c asks again at each one). */
int recomp_range_ok(u32 lo, u32 bytes, u32 hash, u32 *epoch, u8 *ok) {
    u32 hi = lo + bytes - 1;
    u32 ep = range_epoch(lo, bytes);
    /* A reused verdict's words are still watched: the call that reached it marked them, and only code_line_written clears a mark, which also zeroes the chunk's epoch, so ep would differ (recomp_init renews every epoch). */
    if (!(*ok & 2) || *epoch != ep) {
        for (u32 w = (lo & 0xFFFFFFu) >> 2; w <= (hi & 0xFFFFFFu) >> 2; w++)
            g_code_line[w >> 3] |= (u8)(1u << (w & 7));
        *epoch = ep;
        *ok = (u8)(2 | (code_hash(lo, bytes) == hash));
        g_recomp_stats.verifies++;
        if (!(*ok & 1)) g_recomp_stats.rejects++;
    }
    return *ok & 1;
}

#ifndef __3DS__
/* Host profiling (SA_INTERP_DUMP): failed code checks per PC (index pc >> 1
 * within main RAM), and how many of them left no matching variant. */
u32 *g_reject_hist, *g_reject_miss_hist;

/* 0: no generated block for pc, 1: blocks for pc but none matches the code
 * now, 2: a matching block (or a native one). */
int recomp_probe(u32 pc) {
    const RecompFront *r = recomp_lookup_slow(pc);
    if (r) return 2;
    if (!g_have_blocks || (pc & 0x1C000000u) != 0x0C000000u) return 0;
    return first_block(pc) >= 0;
}
#endif

/* Watch main-RAM bytes pc .. pc + bytes - 1 for stores (a store there drops
 * the line's watch, marks its chunk written and empties the front cache). */
static inline void watch_range(u32 pc, u32 bytes) {
    for (u32 w = (pc & 0xFFFFFFu) >> 2; w <= ((pc + bytes - 1) & 0xFFFFFFu) >> 2; w++)
        g_code_line[w >> 3] |= (u8)(1u << (w & 7));
}

/* Does block bi (at b->pc) match the code in RAM now? Cached per block until
 * a watched store lands in one of its chunks. Only a block that matches has
 * to be watched (its caller does that: a block that runs must be emptied from
 * the front cache when its bytes change), not every variant tried before it:
 * with the static records' variants of other overlays that watched lines of
 * whatever data the current overlay keeps there, and every store into them
 * emptied the front cache. A cached rejection whose bytes are not watched
 * can only go stale towards a missed match (the code runs interpreted, which
 * is exact); every variant of a PC covers the PC's own chunk, and a lookup
 * that finds none watches the PC's first word (lookup_slow), so loading
 * other code there still bumps the epoch of all of them.
 *
 * Returns 0 (no match), 1 (a match by a verdict reused from an earlier
 * check: both callers watch every match, and a dropped line watch
 * (code_line_written) zeroes its chunk's epoch, so the words of a reused
 * verdict are still watched) or 3 (a match checked just now: watch it). */
static int blk_check(u32 bi, const RecompBlock *b, int *rejected) {
    u32 pc = b->pc;
    u32 ep = range_epoch(pc, b->bytes);
    u32 st = g_blk_state[bi];
    int fresh = 0;  /* 2: the verdict was computed just now */
    if ((st >> 1) != ep) {
        fresh = 2;
        u32 ok = code_hash(pc, b->bytes) == b->hash;
        st = (ep << 1) | ok;
        g_blk_state[bi] = st;
        g_recomp_stats.verifies++;
        if (!ok) {
            g_recomp_stats.rejects++;
            (void)rejected;
#ifndef __3DS__
            if (rejected) (*rejected)++;
            if (g_reject_hist) g_reject_hist[(pc >> 1) & ((RAM_SIZE >> 1) - 1)]++;
#endif
        }
    }
    return (st & 1) ? 1 | fresh : 0;
}

static const RecompFront *lookup_blocks(u32 pc, RecompFront *fe, u32 *bi, u32 *longest);

/* ---- function tier (recomp_func.h) ------------------------------------------------------------
 * recomp_init resolves every member of every generated function to its block in g_recomp_blocks
 * (the variant with the member's pc, bytes and hash). When a lookup finds a block that is a
 * function's entry, func_pick gives the function instead of the block, if every member's bytes
 * match the code now (each member's own verdict, cached and watched as a looked-up block's:
 * blk_check). The answer is kept per function until g_cpu.code_gen moves: every member that matched
 * is watched (a fresh verdict is watched here, a reused one still is), so none of their bytes can
 * change without a code-line write, which bumps g_cpu.code_gen. A function with a member that did not
 * match is not tried again before then (that member is not watched: its code can come back
 * unnoticed, which only means the blocks run instead, exactly as without the tier). */
#define FUNC_NONE 0xFFFFFFFFu
static u32 *g_func_mbi;          /* per member: its block's table index, FUNC_NONE if none */
static u32 *g_func_gen;          /* per function: g_cpu.code_gen of its last check (0 = never) */
static u8 *g_func_ok;            /* per function: that check's result */
/* entry block (table index) -> function, open addressing; bi = FUNC_NONE: empty. Its size is a
 * power of two at least twice the entries (g_func_hmask + 1 slots), so a probe always ends. */
typedef struct { u32 bi, f; } FuncSlot;
static FuncSlot *g_func_hash;
static u32 g_func_hmask, g_func_hshift;

static inline u32 func_slot(u32 bi) { return (bi * 0x9E3779B1u) >> g_func_hshift; }

/* The table index of the variant of pc with exactly these bytes and hash, or FUNC_NONE. */
static u32 func_resolve(u32 pc, u32 bytes, u32 hash) {
    int i = first_block(pc);
    if (i < 0) return FUNC_NONE;
    for (u32 k = (u32)i; k < g_recomp_block_count && g_recomp_blocks[k].pc == pc; k++)
        if (g_recomp_blocks[k].bytes == bytes && g_recomp_blocks[k].hash == hash) return k;
    return FUNC_NONE;
}

int g_recomp_func_enabled = 1;  /* 0 before recomp_init: no function tier (host SA_NO_FUNCS=1, 3DS config functier=0) */

u32 recomp_func_active(void) { return g_func_n; }

static void func_init(void) {
    g_func_n = 0;
    unsigned nf = g_recomp_func_count;
    if (!nf || !g_have_blocks || !g_recomp_func_enabled) return;
    u32 nm = 0, ne = 0;
    for (unsigned f = 0; f < nf; f++) {
        const RecompFunc *rf = &g_recomp_funcs[f];
        if (rf->mem0 + rf->nmem > nm) nm = rf->mem0 + rf->nmem;
        ne += rf->nent;
    }
    u32 bits = 4;
    while ((1u << bits) < 2 * ne && bits < 28) bits++;
    free(g_func_mbi); free(g_func_gen); free(g_func_ok); free(g_func_hash);
    g_func_mbi = (u32 *)malloc(sizeof(u32) * (nm ? nm : 1));
    g_func_gen = (u32 *)calloc(nf, sizeof(u32));
    g_func_ok = (u8 *)calloc(nf, 1);
    g_func_hash = (FuncSlot *)malloc(sizeof(FuncSlot) << bits);
    if (!g_func_mbi || !g_func_gen || !g_func_ok || !g_func_hash) {
        dc_log("recomp: out of memory for the function tier: function tier OFF\n");
        return;
    }
    g_func_hmask = (1u << bits) - 1;
    g_func_hshift = 32 - bits;
    for (u32 i = 0; i <= g_func_hmask; i++) g_func_hash[i].bi = FUNC_NONE;
    for (u32 m = 0; m < nm; m++) {
        const RecompFuncMember *mb = &g_recomp_func_members[m];
        g_func_mbi[m] = func_resolve(mb->pc, mb->bytes, mb->hash);
    }
    u32 missing = 0, heads = 0, used = 0, ents = 0;
    for (unsigned f = 0; f < nf; f++) {
        const RecompFunc *rf = &g_recomp_funcs[f];
        u32 ok = rf->nmem > 0 && rf->nent > 0 && rf->nent <= rf->nmem;
        for (u32 j = 0; j < rf->nmem && ok; j++) ok = g_func_mbi[rf->mem0 + j] != FUNC_NONE;
        if (!ok) { missing++; continue; }
        /* A member at an idle-skip head: every arrival there must reach the front cache (idle_skip.c),
         * which a goto would bypass. sh4gen_func.py reads the heads from idle_skip.c and never makes
         * one a member, so this catches only a list generated before a head was added. */
        for (u32 j = 0; j < rf->nmem && ok; j++) ok = !idle_skip_is_head(g_recomp_func_members[rf->mem0 + j].pc);
        if (!ok) { heads++; continue; }
        used++;
        for (u32 j = 0; j < rf->nent; j++) {
            u32 bi = g_func_mbi[rf->mem0 + j], h = func_slot(bi);
            while (g_func_hash[h].bi != FUNC_NONE && g_func_hash[h].bi != bi) h = (h + 1) & g_func_hmask;
            if (g_func_hash[h].bi == bi) continue;   /* an earlier function has this entry */
            g_func_hash[h].bi = bi;
            g_func_hash[h].f = f;
            ents++;
        }
    }
    g_func_n = used;
    dc_log("recomp: function tier: %u functions, %u entries, %u members%s%s\n", used, ents, nm,
           missing ? " (some members not in the table: those functions OFF)" : "",
           heads ? " (some members at an idle-skip head: those functions OFF)" : "");
}

#if FAST_RT
/* Fast mode (fast.h): per function, 1 if one of its members touches a sync range (fast_sync.def): no compiled
 * code may run there, so the function is refused and its entry runs as the plain block (itself refused if it
 * touches one). 2: behind its entry lies a place whose native must see everyone who comes there (natives/water.h
 * water_stands), and a goto would go past it: refused while the water is on. recomp_fast_refresh fills it. */
static u8 *g_func_fastbad;
#endif

/* The function for entry block bi if every member matches now, else fn (the block's own). */
static RecompFn func_pick(u32 bi, RecompFn fn) {
    if (LIKELY(!g_func_n)) return fn;
    u32 h = func_slot(bi);
    while (g_func_hash[h].bi != bi) {
        if (g_func_hash[h].bi == FUNC_NONE) return fn;
        h = (h + 1) & g_func_hmask;
    }
    u32 f = g_func_hash[h].f;
#if FAST_RT
    if (UNLIKELY(g_fast) && g_func_fastbad && g_func_fastbad[f] && (g_func_fastbad[f] == 1 || water_on())) return fn;
#endif
    if (g_func_gen[f] != g_cpu.code_gen) {
        const RecompFunc *rf = &g_recomp_funcs[f];
        u8 ok = 1;
        for (u32 j = 0; j < rf->nmem; j++) {
            u32 m = g_func_mbi[rf->mem0 + j];
            const RecompBlock *b = &g_recomp_blocks[m];
            int r = blk_check(m, b, NULL);
            if (!r) { ok = 0; break; }
            if (r & 2) watch_range(b->pc, b->bytes);
        }
        g_func_gen[f] = g_cpu.code_gen;
        g_func_ok[f] = ok;
    }
    if (!g_func_ok[f]) { g_func_stats.fails++; return fn; }
    g_func_stats.picks++;
    return g_recomp_funcs[f].fn;
}

#ifndef __3DS__
/* The verdicts that lie on the heap (platform/host/wholecheck.c puts them back between its runs, with the epochs). */
void recomp_host_state(void (*f)(void *p, size_t n)) {
    f(g_blk_state, sizeof(u32) * (size_t)g_recomp_block_count);
    if (g_func_n) {
        f(g_func_gen, sizeof(u32) * (size_t)g_recomp_func_count);
        f(g_func_ok, g_recomp_func_count);
    }
}
#endif

/* The second level's set for pc (Fibonacci hashing of pc >> 1: unlike the
 * front cache's slot, it spreads PCs that differ only in their high bits). */
static inline L2Ent *l2_set(u32 pc) {
    return &g_l2[(((pc >> 1) * 0x9E3779B1u) >> (32 - L2_SET_BITS)) * L2_WAYS];
}

/* No chunk of the entry's range was written since its lookup: the newest
 * epoch over them is unchanged, and none is 0 (written, not read since). */
static inline int l2_valid(const L2Ent *e) {
    u32 p = e->c0, ep = 0;
    for (u32 k = e->nc; k; k--) {
        u32 x = g_page_epoch[p];
        if (!x) return 0;
        if (x > ep) ep = x;
        p = (p + 1) & (RECOMP_CHUNKS - 1);
    }
    return ep == e->ep;
}

/* Keep the result of a full lookup of pc: into e (pc's stale entry in the
 * set), or as the newest of the set (the oldest goes). longest: bytes of the
 * longest variant of pc the lookup examined (0: pc has none). Every chunk of
 * pc .. pc + longest - 1 was just read by that variant's range_epoch, so
 * page_epoch only reads here. */
static void l2_put(L2Ent *set, L2Ent *e, u32 pc, u32 longest, u32 bi) {
    if (!e) {
        for (u32 w = L2_WAYS - 1; w; w--) set[w] = set[w - 1];
        e = set;
    }
    e->pc = pc;
    e->bi = bi;
    e->c0 = e->nc = 0;
    e->ep = 0;
    if (longest) {
        u32 off = pc & (RAM_SIZE - 1), c0 = off >> RECOMP_CHUNK_SHIFT, c1 = (off + longest - 1) >> RECOMP_CHUNK_SHIFT;
        e->c0 = (u16)c0;
        e->nc = (u16)(c1 - c0 + 1);   /* past the end of RAM: the chunks wrap, as in range_epoch */
        e->ep = range_epoch(pc, longest);
    }
}

#ifndef __3DS__
/* SA_L2_CHECK (host): every second-level hit is looked up again in full and
 * compared; the full lookup must also find every verdict cached (no hash, no
 * native check). Counted in g_front_log.check_hits / check_bad. */
static void l2_check(u32 pc, u32 bi) {
    RecompFront t = {pc, RECOMP_NONE, NULL};
    u32 tbi = FRONT_BI_NONE, longest = 0;
    u64 v0 = g_recomp_stats.verifies;
    u32 c0 = g_code_checks;
    const RecompFront *r = idle_skip_lookup(pc, &t) ? &t : lookup_blocks(pc, &t, &tbi, &longest);
    int same = g_recomp_stats.verifies == v0 && g_code_checks == c0 &&
               (bi == FRONT_BI_NONE ? r == NULL && tbi == FRONT_BI_NONE
                                    : r == &t && tbi == bi && t.n == (s32)g_recomp_blocks[bi].n && t.fn == g_recomp_blocks[bi].fn);
    g_front_log.check_hits++;
    if (!same) {
        if (!g_front_log.check_bad) dc_log("recomp: second-level check MISMATCH at pc %08X (entry %u, full lookup %u)\n", pc, bi, tbi);
        g_front_log.check_bad++;
    }
}
#endif

/* no block at pc: a test may stand there all the same (whole.h g_whole_pick_hook) */
#if WHOLE_BUILT && !defined(__3DS__)
static const RecompFront *none_at(u32 pc, RecompFront *fe) {
    const RecompFn fn = UNLIKELY(g_whole_pick_hook != NULL) ? g_whole_pick_hook(pc, NULL) : NULL;
    if (LIKELY(!fn)) return NULL;
    fe->n = 1;
    fe->fn = fn;
    return fe;
}
#else
#define none_at(pc, fe) NULL
#endif

const RecompFront *recomp_lookup_slow(u32 pc) {
    u32 slot = RECOMP_SLOT(pc);
    RecompFront *fe = &g_recomp_front[slot];
    g_recomp_stats.lookups++;
#ifndef __3DS__
    if (UNLIKELY(g_front_log.on)) front_log_lookup(pc, slot);
#endif
    if (g_fill_n <= FILL_LOG) {
        if (g_fill_n < FILL_LOG) g_fill_log[g_fill_n] = slot;
        g_fill_n++;
    }
    /* "none" until a block is found: fn = NULL as well (every success below
     * sets n and fn together), so no entry ever pairs n = RECOMP_NONE with
     * an earlier occupant's block, and a sentinel slip would crash on a
     * NULL call instead of running unrelated code. */
    fe->pc = pc;
    fe->n = RECOMP_NONE;
    fe->fn = NULL;
    WH_FILL(fe, WH_INT);
    g_front_bi[slot] = FRONT_BI_NONE;
    if (!g_recomp_enabled || (pc & 0x1C000000u) != 0x0C000000u) return NULL;
    /* The second level first: what a full lookup would find (see L2Ent). */
    L2Ent *set = l2_set(pc), *e = NULL;
    for (u32 w = 0; w < L2_WAYS; w++)
        if (set[w].pc == pc) { e = &set[w]; break; }
    if (e && l2_valid(e)) {
        u32 bi = e->bi;
        g_recomp_stats.l2hits++;
#ifndef __3DS__
        if (UNLIKELY(g_front_log.check)) l2_check(pc, bi);
#endif
        if (bi == FRONT_BI_NONE) return none_at(pc, fe);
        const RecompBlock *b = &g_recomp_blocks[bi];
        fe->n = b->n;
        fe->fn = whole_pick(pc, func_pick(bi, b->fn));
        WH_FILL(fe, WH_GEN(b->fn, fe->fn));
        g_front_bi[slot] = bi;
        CLINK_NOTE(pc, fe); /* the call links' copy of this slot (recomp.h RECOMP_CLINK) */
        whole_note(pc, fe); /* and the whole functions' */
        return fe;
    }
    const u32 checks = g_code_checks;
    /* Heads of idle polling passes get the idle-skip entry (idle_skip.c),
     * which runs the block found below whenever it does not skip. */
    if (idle_skip_lookup(pc, fe)) { WH_FILL(fe, WH_IDLE); CLINK_NOTE(pc, fe); whole_note(pc, fe); return fe; }
    u32 longest = 0;
    const RecompFront *r = lookup_blocks(pc, fe, &g_front_bi[slot], &longest);
    if (r && g_front_bi[slot] != FRONT_BI_NONE) { /* a generated block: its function? */
        RecompFn own = fe->fn;
        fe->fn = whole_pick(pc, func_pick(g_front_bi[slot], own));
        WH_FILL(fe, WH_GEN(own, fe->fn));
    }
    /* kept unless a native code check ran (its ranges are not the chunks kept) or a native block came back */
    if (g_code_checks == checks && (!r || g_front_bi[slot] != FRONT_BI_NONE)) l2_put(set, e, pc, longest, g_front_bi[slot]);
#ifndef __3DS__
    if (r) whole_probe(pc, fe);
#endif
    if (!r) return none_at(pc, fe);
    CLINK_NOTE(pc, fe);
    whole_note(pc, fe);
    return r;
}

#ifndef __3DS__
/* Host test SA_LOOKUP_PROBE: lookups that the dispatcher did not ask for, at field
 * starts, as the first call-link version made them (lookup_blocks + func_pick into a scratch entry, idle-skip heads
 * skipped, only after a field without a code-line write): "clinks" = every call-link PC, "links" = every direct-link
 * target, "table/N" = every N-th PC of the block table, else a comma list of hex PCs. SA_LOOKUP_PROBE_ALL=1: after
 * every field, quiet or not. Their results are thrown away; only their side effects (the code watch, verdicts,
 * epochs, code-line writes later) stay. A run with it must give the state lines of a run without it: the guest state
 * may not depend on what was looked up (tools/gates.sh fast-probe). Off (no list): one test per field. */
static u32 *g_probe_pc, g_probe_n, g_probe_gen, g_probe_runs, g_probe_lk;
static int g_probe_all;
static int g_lookup_probe_on = -1;

static void probe_add(u32 pc) {
    static u32 cap;
    if (g_probe_n == cap) {
        cap = cap ? cap * 2 : 64;
        g_probe_pc = (u32 *)realloc(g_probe_pc, sizeof(u32) * cap);
        if (!g_probe_pc) { g_probe_n = cap = 0; return; }
    }
    g_probe_pc[g_probe_n++] = pc;
}

void recomp_probe_field(void) {
    if (g_lookup_probe_on < 0) {
        const char *v = getenv("SA_LOOKUP_PROBE");
        g_lookup_probe_on = 0;
        if (!v || !*v) return;
        g_probe_all = getenv("SA_LOOKUP_PROBE_ALL") && atoi(getenv("SA_LOOKUP_PROBE_ALL"));
        if (!strcmp(v, "clinks")) {
#ifdef RECOMP_CLINKS_ON
            for (u32 i = 0; i < g_recomp_clink_count && i < RECOMP_CLINK_MAX; i++) probe_add(g_recomp_clink_pc[i]);
#endif
        } else if (!strcmp(v, "links")) {
#ifdef RECOMP_LINKS_ON
            for (u32 i = 0; i < g_recomp_link_count; i++) probe_add(g_recomp_links[i].pc);
#endif
        } else if (!strncmp(v, "table/", 6)) { /* every n-th PC of the block table */
            u32 n = (u32)strtoul(v + 6, NULL, 10), k = 0;
            for (unsigned i = 0; n && i < g_recomp_block_count; i++)
                if ((!i || g_recomp_blocks[i].pc != g_recomp_blocks[i - 1].pc) && k++ % n == 0) probe_add(g_recomp_blocks[i].pc);
        } else {
            while (*v) {
                char *e;
                u32 pc = (u32)strtoul(v, &e, 16);
                if (e == v) break;
                probe_add(pc);
                v = *e == ',' ? e + 1 : e;
            }
        }
        g_lookup_probe_on = g_probe_n > 0;
        g_probe_gen = g_cpu.code_gen;
        dc_log("lookup probe: %u PCs looked up at field starts%s (host test, SA_LOOKUP_PROBE)\n", g_probe_n,
               g_probe_all ? "" : " after quiet fields");
        return; /* the first field: nothing is known about the previous one */
    }
    if (!g_lookup_probe_on) return;
    const int quiet = g_cpu.code_gen == g_probe_gen;
    if (quiet || g_probe_all) {
        g_probe_runs++;
        for (u32 k = 0; k < g_probe_n; k++) {
            const u32 pc = g_probe_pc[k];
            if (!g_recomp_enabled || (pc & 0x1C000000u) != 0x0C000000u || idle_skip_is_head(pc)) continue;
            RecompFront t = {pc, RECOMP_NONE, NULL};
            u32 bi = FRONT_BI_NONE, longest = 0;
            const RecompFront *r = lookup_blocks(pc, &t, &bi, &longest);
            if (r && bi != FRONT_BI_NONE) (void)func_pick(bi, t.fn);
            g_probe_lk++;
        }
    }
    g_probe_gen = g_cpu.code_gen;
}

void recomp_probe_report(void) {
    if (g_lookup_probe_on > 0)
        dc_log("lookup probe: %u PCs, %u probe passes, %u lookups\n", g_probe_n, g_probe_runs, g_probe_lk);
}
#endif

/* What recomp_lookup_slow gives pc without the idle-skip hook, into *fe
 * (not a front-cache slot; idle_skip.c caches it per g_cpu.code_gen). */
const RecompFront *recomp_lookup_real(u32 pc, RecompFront *fe) {
    u32 bi, longest = 0;
    fe->pc = pc;
    fe->n = RECOMP_NONE;
    fe->fn = NULL;
    WH_FILL(fe, WH_INT);
    if (!g_recomp_enabled || (pc & 0x1C000000u) != 0x0C000000u) return NULL;
    return lookup_blocks(pc, fe, &bi, &longest);
}

#if KEYMIX_BUILT || FAST_RT
/* What recomp_lookup_slow would give pc if no native stood in front of it, function-tier function included, into *fe
 * (as above): the other way of a native that the lookup gives out by a switch (core/keymix.h, a door). */
void recomp_lookup_behind(u32 pc, RecompFront *fe) {
    u32 bi = FRONT_BI_NONE, longest = 0;
    const int on = g_native_enabled;
    fe->pc = pc;
    fe->n = RECOMP_NONE;
    fe->fn = NULL;
    WH_FILL(fe, WH_INT);
    if (!g_recomp_enabled || (pc & 0x1C000000u) != 0x0C000000u) return;
    g_native_enabled = 0;
    if (lookup_blocks(pc, fe, &bi, &longest) && bi != FRONT_BI_NONE) {
        RecompFn own = fe->fn;
        fe->fn = func_pick(bi, own);
        WH_FILL(fe, WH_GEN(own, fe->fn));
    }
    g_native_enabled = on;
}
#endif

#ifndef __3DS__
int (*g_lookup_hook)(u32 pc, RecompFront *fe); /* host: a block of its own at an address (recomp.h) */
#endif

/* Native blocks, then generated ones, for pc into *fe; *bi = the table
 * index of the generated block found (left alone otherwise); *longest = the
 * bytes of the longest variant of pc examined (left alone when none was: the
 * chunks the verdicts depend on, for the second level). */
static const RecompFront *lookup_blocks(u32 pc, RecompFront *fe, u32 *bi, u32 *longest) {
#ifndef __3DS__
    /* the step hash's E points (stephash.h; host, SA_STEPHASH): a one-instruction block at the two waits */
    if (UNLIKELY(g_stephash_on) && stephash_lookup(pc, fe)) return fe;
    if (UNLIKELY(g_lookup_hook != NULL) && g_lookup_hook(pc, fe)) return fe; /* (host: SA_CAPTURE, capture.c) */
#endif
#if FAST_RT
    /* fast mode: nothing compiled or native starts in a sync range (the interpreter runs it and stops there) */
    if (UNLIKELY(g_fast) && fast_sync_touch(pc, 2)) {
        /* an overlay's guarded range (fast.c: the Chao garden's card waits, a range only while their bytes are
         * there): kept as a lookup that no variant matched is, until a store into pc's first word (other code) */
        if (fast_sync_guarded(pc)) {
            watch_range(pc, 2);
            *longest = 2;
        }
        return NULL;
    }
#endif
#if MOVIE_NATIVE_ON
    /* native movie decoding (movie_native.h): MPV's picture call, and the host's test hooks */
    if (UNLIKELY((pc & 0xFFFF0000u) == 0x8CED0000u) && movie_native_lookup(pc, fe)) { WH_FILL(fe, WH_MV); return fe; }
#endif
    if (native_lookup(pc, fe)) { WH_FILL(fe, WH_NJ); return fe; } /* hand-written blocks win while their code matches */
    if (objfar_lookup(pc, fe)) { WH_FILL(fe, WH_NAT); return fe; } /* the placed objects that are far away (objfar.c) */
    if (trails_lookup(pc, fe)) { WH_FILL(fe, WH_NAT); return fe; } /* the glowing trails (trails.c) */
    if (water_lookup(pc, fe)) { WH_FILL(fe, WH_NAT); return fe; } /* a sheet of water (water.c) */
    if (game_native_lookup(pc, fe)) { WH_FILL(fe, WH_NAT); return fe; } /* game_native.c */
    if (game_native2_lookup(pc, fe)) { WH_FILL(fe, WH_LM); return fe; } /* game_native2.c */
    if (matrix_native_lookup(pc, fe)) { WH_FILL(fe, WH_MX); return fe; } /* Ninja matrix functions (matrix_native.c) */
    if (shcdiv_native_lookup(pc, fe)) { WH_FILL(fe, WH_LM); return fe; } /* the SHC division helpers (shcdiv_native.c) */
    if (!g_have_blocks) return NULL;
    int rejected = 0;
    int i = first_block(pc);
    if (i >= 0) {
        for (const RecompBlock *b = &g_recomp_blocks[i], *end = &g_recomp_blocks[g_recomp_block_count]; b < end && b->pc == pc; b++) {
            if (b->bytes > *longest) *longest = b->bytes;
#if FAST_RT
            if (UNLIKELY(g_fast) && fast_sync_touch(b->pc, b->bytes)) continue; /* runs into a sync range */
#endif
            int r = blk_check((u32)(b - g_recomp_blocks), b, &rejected);
            if (r) {
                if (r & 2) watch_range(pc, b->bytes);   /* the verdict depends on these bytes (a reused verdict's are still watched) */
                fe->n = b->n;
                fe->fn = b->fn;
                WH_FILL(fe, WH_GEN(b->fn, b->fn));
                *bi = (u32)(b - g_recomp_blocks);
                return fe;
            }
            /* another variant of this PC (a different overlay) may match */
        }
        /* none matches: a store into the PC's first word (other code loaded
         * there) empties this entry and bumps the epoch of every variant */
        watch_range(pc, 2);
    }
    /* No variant, or none matches the current bytes: n = RECOMP_NONE until
     * the next store into watched code empties the entry. */
#ifndef __3DS__
    if (rejected && g_reject_miss_hist) g_reject_miss_hist[(pc >> 1) & ((RAM_SIZE >> 1) - 1)]++;
#endif
    return NULL;
}

/* The block the front cache holds for pc does not fit what is left of the
 * slice: find a shorter matching variant that does. The generator adds
 * piece variants of hot blocks (tools/recomp/sh4recomp.py --pieces) and orders
 * the variants of a PC v2 first, each tier longest first, so this is the
 * longest that fits (of the first tier that has one). The
 * front cache keeps the full block; native blocks are not searched.
 *
 * When pc's front-cache slot holds generated variant m of pc (the usual
 * case: the dispatcher calls this when that block does not fit), the scan
 * starts at m instead of the directory's first variant (no binary search,
 * no table entries before m): every variant before m was rejected when the
 * slot was filled, which checked their chunks' epochs (or by the lookup that
 * made the second-level entry the slot was filled from, and none of those
 * chunks was written since: the entry was valid), and since then no watched
 * store came (it would have emptied the slot), so no epoch moved and their
 * cached verdicts would reject them again. Same result as the full scan, for
 * every caller. */
const RecompFront *recomp_lookup_fit(u32 pc, s32 budget) {
    static RecompFront fit;
#ifndef __3DS__
    g_front_log.fits++;
#endif
    if (!g_have_blocks || (pc & 0x1C000000u) != 0x0C000000u) return NULL;
    u32 slot = RECOMP_SLOT(pc), m = g_front_bi[slot];
    int i;
    if (g_recomp_front[slot].pc == pc && m != FRONT_BI_NONE) {
        i = (int)m;
    } else {
        i = first_block(pc);
        if (i < 0) return NULL;
    }
    for (const RecompBlock *b = &g_recomp_blocks[i], *end = &g_recomp_blocks[g_recomp_block_count]; b < end && b->pc == pc; b++) {
        if ((s32)b->n > budget) continue;
#if FAST_RT
        if (UNLIKELY(g_fast) && fast_sync_touch(b->pc, b->bytes)) continue;
#endif
        int r = blk_check((u32)(b - g_recomp_blocks), b, NULL);
        if (r) {
            if (r & 2) watch_range(pc, b->bytes);
            fit.pc = pc;
            fit.n = b->n;
            fit.fn = b->fn;
            WH_FILL(&fit, WH_GEN(b->fn, b->fn));
            return &fit;
        }
    }
    return NULL;
}

#ifdef RECOMP_LINKS_ON
/* ---- direct links (recomp.h RECOMP_LINK) -----------------------------------------------------------
 * The generated v2 blocks of an untimed set made with --links call each other directly where an exit's target is
 * one v2 block that the lookup would run there anyway. What the generator cannot know, this checks (links_build):
 * every target in g_recomp_links resolves to its block, a lookup of its PC gives exactly that block (no native,
 * idle-skip entry or function-tier function in front of it, no sync range), and its bytes match the code now.
 * The generator links only code that no overlay replaces (it compares the bytes of all its blocks), so the targets'
 * chunks (256 bytes, the code watch's unit) are marked and watched: a store into a marked chunk's watched code
 * (code_line_written) kills the links. Dead links mean c->irq_dirty is kept set, which every exit tests anyway: no
 * block chains, whether through a link or the front cache, until links_build succeeds again (recomp_links_gate,
 * called by sh4_check_interrupts, where every clear of c->irq_dirty ends up; tried again when c->code_gen moved,
 * else every 4096th time). A native or a function-tier function that compares c->irq_dirty leaves on its own. */
int g_links_dead = 1;
static u8 g_link_chunk[RECOMP_CHUNKS / 8];   /* chunks holding a linked block's bytes */
static u32 *g_link_bi;                       /* per link: its block's table index, FUNC_NONE if none */
static u32 g_links_tried_gen, g_links_retry;
static u32 g_links_kills;
static int g_links_checked;                  /* a build did the lookup check (first) and passed */

static void links_forget(void) {
    memset(g_link_chunk, 0, sizeof g_link_chunk);
    free(g_link_bi);
    g_link_bi = NULL;
    g_links_checked = 0;
}

static void links_chunks(u32 pc, u32 bytes) {
    u32 off = pc & (RAM_SIZE - 1);
    for (u32 ch = off >> RECOMP_CHUNK_SHIFT; ch <= (off + bytes - 1) >> RECOMP_CHUNK_SHIFT; ch++)
        g_link_chunk[(ch & (RECOMP_CHUNKS - 1)) >> 3] |= (u8)(1u << (ch & 7));
}

void recomp_links_mark(u32 pc, u32 bytes) { links_chunks(pc, bytes); }

/* Verify every target; first: also check what a lookup of its PC gives (once per fast-mode start). 1 = all good. */
static int links_build(int first) {
    const u32 n = g_recomp_link_count;
    u32 bad = 0, shown = 0;
    if (!g_have_blocks) return 0;
    first = first || !g_links_checked;
    if (!g_link_bi) {
        g_link_bi = (u32 *)malloc(sizeof(u32) * (n ? n : 1));
        if (!g_link_bi) return 0;
        for (u32 i = 0; i < n; i++) g_link_bi[i] = func_resolve(g_recomp_links[i].pc, g_recomp_links[i].bytes, g_recomp_links[i].hash);
    }
    memset(g_link_chunk, 0, sizeof g_link_chunk);
    for (u32 i = 0; i < n; i++) {
        const RecompLink *l = &g_recomp_links[i];
        const u32 bi = g_link_bi[i];
        const char *why = NULL;
        if (bi == FUNC_NONE) why = "no such block in the table";
        else {
            const RecompBlock *b = &g_recomp_blocks[bi];
#if FAST_RT
            if (fast_sync_touch(b->pc, b->bytes)) why = "touches a sync range";
#endif
            if (!why && b->n != l->n) why = "other instruction count";
            if (!why && !blk_check(bi, b, NULL)) why = "code differs";
            if (!why) {
                watch_range(b->pc, b->bytes);   /* (a reused verdict's words are still watched; this costs nothing) */
                if (first) {
                    RecompFront t;
                    u32 bi2 = FRONT_BI_NONE, longest = 0;
                    const RecompFront *r = idle_skip_lookup(b->pc, &t) ? &t : lookup_blocks(b->pc, &t, &bi2, &longest);
                    if (!r || bi2 != bi || t.fn != b->fn) why = "a lookup gives another block (native or idle-skip entry)";
                    else if (func_pick(bi, b->fn) != b->fn) why = "a function-tier function stands in front of it";
                    else if (water_stands(b->pc)) why = "a native can come to stand in front of it (water.c)";
                }
            }
            if (!why) links_chunks(b->pc, b->bytes);
        }
        if (why) {
            bad++;
            if (shown++ < 12) dc_log("links: target %08X: %s\n", l->pc, why);
#ifndef __3DS__
            /* host: SA_LINKS_LIST=file collects every target that does not verify (the generator's --nolink list) */
            const char *lf = first ? getenv("SA_LINKS_LIST") : NULL;
            if (lf) { FILE *f = fopen(lf, "a"); if (f) { fprintf(f, "%08X # %s\n", l->pc, why); fclose(f); } }
#endif
        }
    }
    if (bad) {
        dc_log("links: %u of %u targets do not verify: direct links are OFF (chaining stops until they do)\n", bad, n);
        memset(g_link_chunk, 0, sizeof g_link_chunk);
        return 0;
    }
    if (first) g_links_checked = 1;
    whole_links_built(); /* the whole functions' code is marked like the targets' */
    return 1;
}

static void recomp_links_refresh(void) {
    g_links_tried_gen = g_cpu.code_gen;
    if (links_build(1)) {
        g_links_dead = 0;
        dc_log("links: %u targets verified and watched\n", g_recomp_link_count);
    } else {
        g_links_dead = 1;
        g_cpu.irq_dirty = 1;
    }
}

void recomp_links_gate(Sh4 *c) {
    if (g_cpu.code_gen != g_links_tried_gen || ++g_links_retry >= 4096) {
        g_links_retry = 0;
        g_links_tried_gen = g_cpu.code_gen;
        if (links_build(0)) {
            g_links_dead = 0;
            dc_log("links: the %u targets verify again: direct links are ON\n", g_recomp_link_count);
            return;
        }
    }
    c->irq_dirty = 1;
}

static void links_kill(u32 ln);

/* Host test: SA_LINKS_KILL=n,m,... acts as a store into linked code at the start of those fields (counted from the
 * first): the links must go off, the gate bring them back, and the run stay equal to the interpreter's. */
void recomp_links_field(void) {
#ifndef __3DS__
    static int inited, nk;
    static u32 at[64];
    static u32 field;
    if (!inited) {
        inited = 1;
        const char *v = getenv("SA_LINKS_KILL");
        while (v && *v && nk < 64) { at[nk++] = (u32)strtoul(v, (char **)&v, 10); if (*v == ',') v++; else break; }
    }
    field++;
    for (int i = 0; i < nk; i++)
        if (at[i] == field && !g_links_dead) { dc_log("links: test kill at field %u\n", field); links_kill(0); }
#endif
#ifdef RECOMP_CLINKS_ON
    clinks_field();
#endif
}

static void links_kill(u32 ln) {
    g_links_dead = 1;
    g_cpu.irq_dirty = 1;
    g_links_kills++;
    if (g_links_kills <= 8) dc_log("links: code written at %08X (a linked chunk): direct links are OFF until the targets verify again\n", 0x8C000000u + (ln << RECOMP_LINE_SHIFT));
}
#endif /* RECOMP_LINKS_ON */

#ifdef RECOMP_CLINKS_ON
/* ---- call links (recomp.h RECOMP_CLINK) ---------------------------------------------------------
 * Entry i of g_recomp_clink_fe is a copy of the front cache's own answer for g_recomp_clink_pc[i], or empty (pc
 * FRONT_EMPTY, n RECOMP_NONE, fn NULL: no chain test passes on it, whatever c->pc and the slice are).
 *  - Filled only where the front cache is filled: recomp_lookup_slow, when it gives a block for one of these PCs
 *    (clink_note: a hash of the PCs), copies its slot into the entry. No lookup of its own, so nothing is looked up,
 *    watched or verified that the dispatcher would not have at that moment. (A first version filled the entries by
 *    lookups at field starts: their side effects alone, the code watch of PCs the game was not running, moved the
 *    fast g5600 run at field 207 even with no entry ever taken; host SA_CLINK_CHECK=4 showed it. The cause was the
 *    movie native, which handed a picture to the game's decoder when its buffer held a watched word; fixed
 *    in movie_native.c, and SA_LOOKUP_PROBE above repeats that version's lookups: gates.sh fast-probe.)
 *  - Emptied with the front cache: recomp_invalidate (a store or DMA into watched code, after which the front cache
 *    holds nothing) and front_empty_all (init, fast-mode start, a flush). Between those events a front-cache answer
 *    does not change (a slot can be evicted by another PC, and the next lookup gives the same answer again), so
 *    neither does the copy: an exit through an entry runs what RECOMP_NEXT would run, when its chain test passes.
 *  - After an emptying, the first call through an entry misses, chains through the front cache (also empty), and the
 *    dispatcher's lookup fills both. */
#if !SA_FIXED_TABLES
RecompFront g_recomp_clink_fe[RECOMP_CLINK_MAX];
#endif
static u16 g_clink_live[RECOMP_CLINK_MAX];  /* the entries filled since the last emptying */
static u32 g_clink_nlive;
static u32 g_clink_fills, g_clink_kills;
#define CLINK_HBITS 14
#define CLINK_HMASK ((1u << CLINK_HBITS) - 1u)
static u32 g_clink_hpc[1u << CLINK_HBITS];   /* open addressing: the PCs (FRONT_EMPTY: free), 64 KiB */
static u16 g_clink_hidx[1u << CLINK_HBITS];  /* their entries */

#ifndef __3DS__
u64 g_clink_hits, g_clink_misses;
#endif
void recomp_clink_miss(Sh4 *c) {
#ifndef __3DS__
    g_clink_misses++;
#endif
    RECOMP_NEXT(c); }

static inline u32 clink_n(void) { return g_recomp_clink_count < RECOMP_CLINK_MAX ? g_recomp_clink_count : RECOMP_CLINK_MAX; }
static inline u32 clink_hash(u32 pc) { return ((pc >> 1) * 0x9E3779B1u) >> (32 - CLINK_HBITS); }

static void clinks_init(void) {
    RecompFront *t = g_recomp_clink_fe;
    if (g_recomp_clink_count >= RECOMP_CLINK_MAX || g_recomp_clink_count * 2u > (1u << CLINK_HBITS)) {
        /* the generator's CLINK_MAX and mem.h MEM_CLINK_ENTRIES (or the hash) disagree */
        dc_log("clinks: %u entries in the set but a table of %u: this build is broken (regenerate)\n", g_recomp_clink_count, RECOMP_CLINK_MAX);
        abort();
    }
    for (u32 i = 0; i < RECOMP_CLINK_MAX; i++) { t[i].pc = FRONT_EMPTY; t[i].n = RECOMP_NONE; t[i].fn = NULL; }
    g_clink_nlive = 0;
    memset(g_clink_hpc, 0xFF, sizeof g_clink_hpc);
    for (u32 i = 0; i < clink_n(); i++) {
        const u32 pc = g_recomp_clink_pc[i];
        u32 h = clink_hash(pc);
        while (g_clink_hpc[h] != FRONT_EMPTY && g_clink_hpc[h] != pc) h = (h + 1) & CLINK_HMASK;
        g_clink_hpc[h] = pc;
        g_clink_hidx[h] = (u16)i;
    }
    static int logged;
    if (!logged++) dc_log("clinks: %u call-link entries (call targets), filled from the front cache%s\n",
                          clink_n(), g_clinks_on ? "" : "; OFF (config calllink 0): they stay empty");
}

static void clinks_kill(void) {
    RecompFront *t = g_recomp_clink_fe;
    const u32 n = g_clink_nlive;
    for (u32 i = 0; i < n; i++) { RecompFront *e = &t[g_clink_live[i]]; e->pc = FRONT_EMPTY; e->n = RECOMP_NONE; e->fn = NULL; }
    if (n) g_clink_kills++;
    g_clink_nlive = 0;
}

/* recomp_lookup_slow: the front cache's slot for pc was just filled with fe */
static void clink_note(u32 pc, const RecompFront *fe) {
    if (!g_clinks_on || fe->n == RECOMP_NONE || !fe->fn) return;
    u32 h = clink_hash(pc);
    for (;;) {
        const u32 k = g_clink_hpc[h];
        if (k == pc) break;
        if (k == FRONT_EMPTY) return;
        h = (h + 1) & CLINK_HMASK;
    }
    RecompFront *e = &g_recomp_clink_fe[g_clink_hidx[h]];
    if (e->n != RECOMP_NONE) return; /* filled since the last emptying: the same answer */
    *e = *fe;
    g_clink_live[g_clink_nlive++] = g_clink_hidx[h];
    g_clink_fills++;
}

#ifndef __3DS__
/* host checks: SA_CLINK_CHECK=2: every hit compared with what the front cache runs (a mismatch is logged), 3: hits
 * only where the front cache holds the PC, 4: no hit at all */
int (*g_clink_hook)(Sh4 *c, const RecompFront *e);
static u32 g_clink_hook_bad, g_clink_hook_n;
static int g_clink_check = -1;
static int clink_hit_check(Sh4 *c, const RecompFront *e) {
    g_clink_hook_n++;
    if (g_clink_check == 4) return 0;
    const u32 pc = c->pc;
    const RecompFront *fe = &g_recomp_front[RECOMP_SLOT(pc)];
    if (g_clink_check == 3) return fe->pc == pc;
    const char *src = "front";
    if (fe->pc != pc) { fe = recomp_lookup_slow(pc); src = "lookup"; }
    if (!fe || fe->fn != e->fn || fe->n != e->n) {
        if (g_clink_hook_bad++ < 30)
            dc_log("clinks: HIT field %u pc %08X pr %08X: entry fn %p n %d, %s %p n %d\n", (unsigned)dc_stats()->frames, (unsigned)pc,
                   (unsigned)c->pr, (void *)e->fn, (int)e->n, src, fe ? (void *)fe->fn : NULL, fe ? (int)fe->n : -1);
    }
    return 1;
}
#endif

/* fast.c every field (recomp_links_field): the host's checks */
static void clinks_field(void) {
#ifndef __3DS__
    if (g_clink_check < 0) {
        g_clink_check = getenv("SA_CLINK_CHECK") ? atoi(getenv("SA_CLINK_CHECK")) : 0;
        if (g_clink_check >= 2) g_clink_hook = clink_hit_check;
    }
#endif
}

void recomp_clinks_stats(u32 *targets, u32 *live, u32 *fills, u32 *kills, u32 *hooked) {
    *targets = clink_n();
    *live = g_clink_nlive;
    *fills = g_clink_fills;
    *kills = g_clink_kills;
#ifndef __3DS__
    *hooked = g_clink_hook_n;
#else
    *hooked = 0;
#endif
}
#endif /* RECOMP_CLINKS_ON */

#ifdef RECOMP_RLINKS_ON
/* ---- return links (recomp.h RECOMP_RPUSH / RECOMP_RPOP) ----------------------------------------------------------
 * g_cpu.rl is filled only by the generated calls (R and its block B_R, a link target of the set, both constants) and
 * read only by returns; nothing here looks anything up. An entry is right whenever the links are verified (links_build
 * checked that a lookup at R gives B_R), and while they are not, c->irq_dirty stays set and no return takes it. The
 * slots are never emptied: an entry stays right across code writes as long as the links verify again. */
static int g_rl_on = 1;

void recomp_rl_miss(Sh4 *c) { RECOMP_NEXT(c); }

void recomp_rl_set(int on) {
    g_rl_on = on != 0;
    g_cpu.rl_need = g_rl_on ? RL_NEED : RL_OFF;
}

#ifndef __3DS__
u64 g_rl_hits[3];
static u64 g_rl_miss[3][4];   /* per kind: 0 another PC in the slot, R a link target; 1 R no link target; 2 c->irq_dirty; 3 slice / off */
static u64 g_rl_checked, g_rl_bad;
int (*g_rl_hook)(Sh4 *c, const struct Sh4RetLink *e);

static int rl_is_target(u32 pc) {
    u32 lo = 0, hi = g_recomp_link_count;
    while (lo < hi) {
        const u32 mid = (lo + hi) / 2;
        if (g_recomp_links[mid].pc < pc) lo = mid + 1; else hi = mid;
    }
    return lo < g_recomp_link_count && g_recomp_links[lo].pc == pc;
}

static void rl_miss_count(const Sh4 *c, int k) {
    const struct Sh4RetLink *e = RL_ENTRY(c, c->pc);
    int why;
    if (e->pc != c->pc) why = rl_is_target(c->pc) ? 0 : 1;
    else why = c->irq_dirty ? 2 : 3;
    g_rl_miss[k][why]++;
}
void recomp_rl_miss_k0(Sh4 *c) { rl_miss_count(c, 0); RECOMP_NEXT(c); }
void recomp_rl_miss_k1(Sh4 *c) { rl_miss_count(c, 1); RECOMP_NEXT(c); }
void recomp_rl_miss_k2(Sh4 *c) { rl_miss_count(c, 2); RECOMP_NEXT(c); }

/* SA_RL_CHECK=1: every hit compared with what the front cache (or its lookup) runs at that PC; a mismatch is logged.
 * (A test: its lookups watch code, which the fast-probe gate shows changes nothing.) */
static int rl_hit_check(Sh4 *c, const struct Sh4RetLink *e) {
    g_rl_checked++;
    const u32 pc = c->pc;
    const RecompFront *fe = &g_recomp_front[RECOMP_SLOT(pc)];
    const char *src = "front";
    if (fe->pc != pc) { fe = recomp_lookup_slow(pc); src = "lookup"; }
    if (!fe || fe->n == RECOMP_NONE || fe->fn != e->fn) {
        if (g_rl_bad++ < 30)
            dc_log("rlinks: HIT field %u pc %08X: entry fn %p, %s %p n %d\n", (unsigned)dc_stats()->frames, (unsigned)pc,
                   (void *)e->fn, src, fe ? (void *)fe->fn : NULL, fe ? (int)fe->n : -1);
    }
    return 1;
}

void recomp_rl_report(void) {
    static const char *const kn[3] = {"v2 rts", "tier rts", "native exit"};
    printf("rlinks: on %d: %llu hits checked, %llu bad\n", g_rl_on, (unsigned long long)g_rl_checked, (unsigned long long)g_rl_bad);
    for (int k = 0; k < 3; k++) {
        const u64 *m = g_rl_miss[k], mt = m[0] + m[1] + m[2] + m[3], all = g_rl_hits[k] + mt;
        printf("  %-11s %llu returns, %llu hits (%.1f%%); misses: %llu slot held another PC, %llu no link target, "
               "%llu irq_dirty, %llu slice/off\n", kn[k], (unsigned long long)all, (unsigned long long)g_rl_hits[k],
               all ? 100.0 * (double)g_rl_hits[k] / (double)all : 0.0, (unsigned long long)m[0], (unsigned long long)m[1],
               (unsigned long long)m[2], (unsigned long long)m[3]);
    }
}
#endif

void recomp_rl_init(void) {
    for (u32 i = 0; i < RL_SLOTS; i++) { g_cpu.rl[i].pc = 1; g_cpu.rl[i].fn = recomp_rl_miss; } /* pc 1: no PC is odd */
#ifndef __3DS__
    if (getenv("SA_RETLINK")) g_rl_on = atoi(getenv("SA_RETLINK")) != 0; /* host: SA_RETLINK=0, no return link */
    if (getenv("SA_RL_CHECK") && atoi(getenv("SA_RL_CHECK"))) g_rl_hook = rl_hit_check;
#endif
    recomp_rl_set(g_rl_on);
}
#endif /* RECOMP_RLINKS_ON */

#if FAST_RT
void recomp_fast_refresh(void) {
    front_empty_all();
    for (u32 i = 0; i < sizeof(g_l2) / sizeof(g_l2[0]); i++) g_l2[i].pc = FRONT_EMPTY;
#ifdef RECOMP_LINKS_ON
    recomp_links_refresh();
#endif
    whole_refresh();
    unsigned nf = g_recomp_func_count;
    if (!g_func_n || !nf) return;
    if (!g_func_fastbad) g_func_fastbad = (u8 *)calloc(nf, 1);
    if (!g_func_fastbad) return;
    u32 bad = 0;
    for (unsigned f = 0; f < nf; f++) {
        const RecompFunc *rf = &g_recomp_funcs[f];
        u8 b = 0;
        for (u32 j = 0; j < rf->nmem && b != 1; j++) {
            const RecompFuncMember *mb = &g_recomp_func_members[rf->mem0 + j];
            if (fast_sync_touch(mb->pc, mb->bytes)) b = 1;
            else if (j && water_stands(mb->pc)) b = 2;
        }
        g_func_fastbad[f] = b;
        bad += b == 1;
    }
    static int logged;
    if (!logged++) dc_log("recomp: fast mode: %u of %u function-tier functions touch a sync range (refused)\n", bad, nf);
}
#endif

/* ---- the kind of a 64-byte stretch, for the console's wpk: line (recomp.h recomp_span_kind) ------------------
 * Read-only: it reads the table, the directory, the cached verdicts (g_blk_state with the chunk epochs as they
 * are: a chunk written since its last read has epoch 0 and its verdicts are not trusted) and the code in RAM, and
 * writes only its own bitmap below and the caller's counters. No verdict is stored, no word watched, no epoch
 * advanced, no front-cache, second-level, link or function-tier state touched, no statistic counted: what the
 * emulation reads is the same with or without it.
 *
 * Which rows are v2: the table does not say (a row is {pc, n, bytes, hash, fn}, and the image links v2 and threaded
 * functions interleaved by the link order). A set may carry the map (recomp_rowkind.c, recomp.h: bit i of
 * g_recomp_row_v2 = row i is a v2 block), and then every row is named. Without it the rows the generated tables
 * name as v2 are marked once: every direct-link target (g_recomp_links: always a v2 block) and every function-tier
 * member (the tier runs them as one function); a matching row that is neither may still be v2 (hot v2 blocks
 * nothing links to, the overlays' v2 blocks): the PC side (tools/reports/whereprof.py with the set's
 * recomp_table.c) tells them apart. */
static const u8 *g_span_v2;  /* bit per table row: a v2 row for certain; NULL until the first call (or no memory) */
static int g_span_built, g_span_map;

static void span_mark(u8 *map, u32 pc, u32 bytes, u32 hash) {
    u32 bi = func_resolve(pc, bytes, hash);
    if (bi != FUNC_NONE) map[bi >> 3] |= (u8)(1u << (bi & 7));
}

/* The map's own check: FNV-1a over the pc and hash of every 1024th row (rows 0, 1024, ...), as the file's writer
 * computes it; a map of another set is not used. */
static u32 span_map_check(void) {
    u32 h = 2166136261u;
    for (u32 i = 0; i < g_recomp_block_count; i += 1024) {
        const u32 v[2] = {g_recomp_blocks[i].pc, g_recomp_blocks[i].hash};
        for (u32 k = 0; k < 2; k++)
            for (u32 s = 0; s < 32; s += 8) h = (h ^ ((v[k] >> s) & 0xFFu)) * 16777619u;
    }
    return h;
}

static void span_build(void) {
    g_span_built = 1;
#ifndef __3DS__
    const int nomap = getenv("SA_SPAN_NOMAP") && atoi(getenv("SA_SPAN_NOMAP")); /* host test: the way without it */
#else
    const int nomap = 0;
#endif
    if (!nomap && g_recomp_row_v2 && &g_recomp_row_v2_count && &g_recomp_row_v2_check &&
        g_recomp_row_v2_count == g_recomp_block_count && g_recomp_row_v2_check == span_map_check()) {
        g_span_v2 = g_recomp_row_v2;
        g_span_map = 1;
        return;
    }
    u8 *map = (u8 *)calloc((g_recomp_block_count + 7) / 8, 1);
    if (!map) return;
#ifdef RECOMP_LINKS_ON
    for (unsigned i = 0; i < g_recomp_link_count; i++)
        span_mark(map, g_recomp_links[i].pc, g_recomp_links[i].bytes, g_recomp_links[i].hash);
#endif
    u32 nm = 0;
    for (unsigned f = 0; f < g_recomp_func_count; f++) {
        const RecompFunc *rf = &g_recomp_funcs[f];
        if (rf->mem0 + rf->nmem > nm) nm = rf->mem0 + rf->nmem;
    }
    for (u32 m = 0; m < nm; m++)
        span_mark(map, g_recomp_func_members[m].pc, g_recomp_func_members[m].bytes, g_recomp_func_members[m].hash);
    g_span_v2 = map;
}

int recomp_span_map(void) {
    if (!g_span_built && g_recomp_enabled && g_have_blocks) span_build();
    return g_span_map;
}

/* The newest epoch over the chunks of [pc, pc + bytes), or 0 when one of them was written since it was last read
 * (range_epoch without its write: page_epoch would give such a chunk a new epoch). */
static u32 span_epoch(u32 pc, u32 bytes) {
    u32 p = (pc & 0xFFFFFFu) >> RECOMP_CHUNK_SHIFT, last = ((pc + bytes - 1) & 0xFFFFFFu) >> RECOMP_CHUNK_SHIFT, ep = 0;
    for (;;) {
        u32 e = g_page_epoch[p];
        if (!e) return 0;
        if (e > ep) ep = e;
        if (p == last) return ep;
        p = (p + 1) & (RECOMP_CHUNKS - 1);
    }
}

static inline int span_marked(u32 k) { return g_span_v2 && ((g_span_v2[k >> 3] >> (k & 7)) & 1); }

/* The first of rows i .. j-1 (the variants of one PC, in lookup order) whose bytes match the code in RAM now, or
 * -1: the variant the lookup would take. A cached verdict whose chunks are unwritten is reused; else the FNV-1a of
 * the PC's first k bytes is extended as far as a row needs (rows are a few dozen bytes; a longer one is hashed by
 * itself). */
static int span_first_match(u32 i, u32 j, RecompSpanWork *w) {
    const u32 pc = g_recomp_blocks[i].pc, off = pc & (RAM_SIZE - 1);
    if (w) w->pcs++;
#if FAST_RT
    if (UNLIKELY(g_fast) && fast_sync_touch(pc, 2)) return -1; /* the lookup refuses it: interpreted */
#endif
    u32 hp[129], done = 0, h = 2166136261u;
    int found = -1;
    hp[0] = h;
    for (u32 k = i; k < j && found < 0; k++) {
        const RecompBlock *b = &g_recomp_blocks[k];
        if (w) w->rows++;
#if FAST_RT
        if (UNLIKELY(g_fast) && fast_sync_touch(pc, b->bytes)) continue;
#endif
        if (b->bytes > RAM_SIZE - off) continue;    /* (code_hash: no match past the end of RAM) */
        const u32 st = g_blk_state ? g_blk_state[k] : 0, ep = st ? span_epoch(pc, b->bytes) : 0;
        int ok;
        if (st && ep && (st >> 1) == ep) {
            ok = (int)(st & 1);                     /* the verdict the lookup would reuse */
        } else if (b->bytes < sizeof hp / sizeof hp[0]) {
            const u8 *q = g_ram + off;
            for (; done < b->bytes; done++) hp[done + 1] = h = (h ^ q[done]) * 16777619u;
            ok = hp[b->bytes] == b->hash;
        } else {
            ok = code_hash(pc, b->bytes) == b->hash;
            if (w) w->bytes += b->bytes;
        }
        if (ok) found = (int)k;
    }
    if (w) w->bytes += done;
    return found;
}

/* Two passes over the PCs of the stretch, so that little is hashed: first the PCs that have a row known as v2 (the
 * stretch is v2 when the variant the lookup takes at one of them is such a row); then, if none, the other PCs until
 * the first one with a matching row (the stretch is t). Only an n stretch has every PC examined. */
int recomp_span_kind(u32 addr, RecompSpanWork *w) {
    if (!g_recomp_enabled || !g_have_blocks) return RECOMP_SPAN_NONE;
    if (!g_span_built) span_build();
    const u32 p = (addr & (RAM_SIZE - 1)) >> RECOMP_DIR_SHIFT;
    const u32 lo = g_recomp_dir[p], end = g_recomp_dir[p + 1];
    int thr = 0;
    for (int pass = 0; pass < 2 && !thr; pass++) {
        for (u32 i = lo, j; i < end; i = j) {
            int marked = 0;
            for (j = i; j < end && g_recomp_blocks[j].pc == g_recomp_blocks[i].pc; j++) marked |= span_marked(j);
            if (marked != (pass == 0)) continue;    /* pass 0: the PCs with a known v2 row; pass 1: the others */
            const int k = span_first_match(i, j, w);
            if (k < 0) continue;
            if (span_marked((u32)k)) return RECOMP_SPAN_V2;
            thr = 1;                                /* a matching row that is not known as v2 */
            if (pass == 1) break;
        }
    }
    return thr ? RECOMP_SPAN_THR : RECOMP_SPAN_NONE;
}

#ifndef __3DS__
/* Host test (SA_SPAN_PROBE, platform/host/warprun.c): a digest of everything this file keeps that a lookup, a
 * chain or a link reads, so a probe can show that recomp_span_kind changed none of it. */
static u64 span_fold(u64 h, const void *p, size_t n) {
    const u8 *b = (const u8 *)p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}
u64 recomp_span_state_digest(void) {
    u64 h = 14695981039346656037ull;
    h = span_fold(h, g_page_epoch, sizeof g_page_epoch);
    h = span_fold(h, &g_epoch_clock, sizeof g_epoch_clock);
    h = span_fold(h, g_code_line, RECOMP_LINES);
    h = span_fold(h, g_recomp_front, sizeof(RecompFront) * RECOMP_FRONT);
    h = span_fold(h, g_front_bi, sizeof g_front_bi);
    h = span_fold(h, g_fill_log, sizeof g_fill_log);
    h = span_fold(h, &g_fill_n, sizeof g_fill_n);
    h = span_fold(h, g_l2, sizeof g_l2);
    h = span_fold(h, &g_recomp_stats, sizeof g_recomp_stats);
    h = span_fold(h, &g_code_checks, sizeof g_code_checks);
    h = span_fold(h, &g_cpu.code_gen, sizeof g_cpu.code_gen);
    if (g_blk_state) h = span_fold(h, g_blk_state, sizeof(u32) * g_recomp_block_count);
    if (g_func_gen && g_recomp_func_count) {
        h = span_fold(h, g_func_gen, sizeof(u32) * g_recomp_func_count);
        h = span_fold(h, g_func_ok, g_recomp_func_count);
    }
    h = span_fold(h, &g_func_stats, sizeof g_func_stats);
#ifdef RECOMP_LINKS_ON
    h = span_fold(h, &g_links_dead, sizeof g_links_dead);
#endif
#ifdef RECOMP_CLINKS_ON
    h = span_fold(h, g_recomp_clink_fe, sizeof(RecompFront) * RECOMP_CLINK_MAX);
#endif
    return h;
}

u32 *g_code_write_hist; /* host profiling (SA_CODE_WRITES): code-line writes per line */
#endif

/* A write hit a watched code word of line ln: drop the line's watch, mark
 * its chunk written (blocks there are hashed again) and forget every cached
 * verdict. */
static void code_line_written(u32 ln) {
#ifndef __3DS__
    if (g_code_write_hist) g_code_write_hist[ln]++;
#endif
    g_code_line[ln] = 0;
    g_page_epoch[ln >> (RECOMP_CHUNK_SHIFT - RECOMP_LINE_SHIFT)] = 0;
    g_cpu.code_gen++;
#ifdef RECOMP_LINKS_ON
    if (!g_links_dead) {
        u32 ch = ln >> (RECOMP_CHUNK_SHIFT - RECOMP_LINE_SHIFT);
        if ((g_link_chunk[ch >> 3] >> (ch & 7)) & 1) links_kill(ln);
    }
#endif
    g_recomp_stats.cwrites++;
#ifndef __3DS__
    if (g_front_log.hook) g_front_log.hook(ln, g_cw_dma, g_fill_n > FILL_LOG, g_fill_n);
#endif
    recomp_invalidate();
}

void mem_code_write(u32 off) {
    off &= RAM_SIZE - 1;
    if (!((g_code_line[off >> 5] >> ((off >> 2) & 7)) & 1)) return; /* data next to code */
    code_line_written(off >> RECOMP_LINE_SHIFT);
}

/* A DMA-style copy (mem_phys_ptr) may write any of main-RAM offsets
 * off..off+len-1 (len >= 1, not past the end of RAM): the same as a store
 * into each of those bytes, so every watched line with a code word inside
 * the range counts as written (not just lines whose first word is code). */
void mem_code_write_range(u32 off, u32 len) {
    u32 end = off + len - 1;
    for (u32 ln = off >> RECOMP_LINE_SHIFT; ln <= end >> RECOMP_LINE_SHIFT; ln++) {
        if (!g_code_line[ln]) continue;
        u32 w0 = ln == off >> RECOMP_LINE_SHIFT ? (off >> 2) & 7 : 0;  /* words of the line inside the range */
        u32 w1 = ln == end >> RECOMP_LINE_SHIFT ? (end >> 2) & 7 : 7;
        if (g_code_line[ln] & (0xFFu << w0) & (0xFFu >> (7 - w1))) {
            g_recomp_stats.cw_dma++;
#ifndef __3DS__
            g_cw_dma = 1;
            code_line_written(ln);
            g_cw_dma = 0;
#else
            code_line_written(ln);
#endif
        }
    }
}

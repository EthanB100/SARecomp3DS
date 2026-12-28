/* Native blocks for the hottest game and library loops outside the Ninja draw
 * path (ninja_native.c), the Ninja matrix code and the movie decoder. They
 * share one property: a short loop body (2-13 SH-4 instructions) that the
 * generated code runs as one or more blocks per pass, so most of its cost was
 * block dispatch. Here a pass is a few host instructions.
 *
 * The contract is the one of ninja_native.c (read its header comment):
 * segments with fixed SH-4 instruction counts that run only if they fit in
 * the slice, exits at segment heads with the exact SH-4 state, memory through
 * the mem_* paths in program order, FCANON float expressions, a code-byte
 * hash checked at lookup (recomp_code_ok's epoch covers every 256-byte chunk
 * of a hashed range), and after every store
 * a c->irq_dirty / c->code_gen check that leaves at the next instruction.
 *
 * Idle-loop detection: every taken backward branch calls idle_check with the
 * SH-4 registers in *c, exactly as the interpreter does (most of these loops
 * do not store, so the detector's state matters: the wait loop below ends its
 * slices through it). The only exception are passes of loops whose body
 * always stores before the branch (fill, copy, PRS copy, lerp): there the
 * check can only reset the detector, and the next check resets it anyway
 * because c->mem_stores moved; the generated code skips them the same way.
 */
#include "core/natives/game_native.h"
#include "core/natives/ninja_native.h"
#include "core/sh4_ops.h"
#include "core/natives/native_common.h"
#include "core/natives/walkcf.h" /* the searches in closed form: the host's proof hooks (empty on the 3DS) */
#include "core/natives/routines.h" /* the small routines answered with less work (g_routines) */
#include "core/natives/water.h"
#ifndef __3DS__ /* (the routines' own check has the interpreter make every piece as the game does) */
#define PC_SHEET(c, obj, N, r6) (UNLIKELY(g_rt_check) ? 0u : water_make((c), (obj), (N), (r6)))
#else
#define PC_SHEET(c, obj, N, r6) water_make((c), (obj), (N), (r6))
#endif
#define PC_SHEET_MADE(obj, N) water_made((obj), (N))
#define PC_LEFT_NODE(node) (WA_PLANT(25) ? 0u : (node))     /* (a planted fault) */
#include "core/natives/pieces.h"
#include "core/natives/lights.h"
#include "core/keymix.h"           /* KEYMIX_BUILT: the doors of a mixed run */
#include "core/fast/fast.h"        /* g_fast */
#include "core/whole.h"            /* the called forms */
#ifndef __3DS__
#include "platform/host/dnstats.h" /* SA_DN_STATS (host only) */
#define DNX(...) __VA_ARGS__
#else
#define DNX(...)
#endif

#ifdef NO_NATIVE_GAME
int game_native_lookup(u32 pc, RecompFront *fe) { (void)pc; (void)fe; return 0; }
int g_cwi_on = 1;
#else

#include <stdio.h>
#include <stdlib.h>

static inline u32 gn_sext8(u8 v) { return (u32)(s32)(s8)v; }
static inline u32 gn_sext16(u16 v) { return (u32)(s32)(s16)v; }

#define T_IS(c) ((c)->sr & 1u)

#ifdef NATIVE_TEST_EXITS
/* Test build: also leave at pseudo-random segment heads and after stores, as
 * if the slice ended there or an interrupt came (see ninja_native.c). */
static u32 g_gn_test_rng = 7;
#define TEST_EXIT() native_test_rng(&g_gn_test_rng, 7)
#else
#define TEST_EXIT() 0
#endif

/* After a store: an interrupt became pending or watched code was hit. */
#define STOP_NOW() UNLIKELY(c->irq_dirty || c->code_gen != gen || TEST_EXIT())

/* Segment head: leave at `p` unless `n` instructions fit. */
#define SEG(p, n) do { pc = (p); if (NOFIT(left < (s32)(n)) || TEST_EXIT()) goto out; } while (0)

/* Taken backward branch to `tgt` from `br`. */
#define BACK(tgt, br) do { pc = (tgt); idle_check(c, (tgt), (br)); if (c->stop) goto out; } while (0)

/* Host profiling (SA_GAME_NATIVE_STATS=1): instructions per block. */
enum { GN_WAIT, GN_LISTA, GN_LISTB, GN_SEARCH, GN_POLL, GN_FILL, GN_COPY, GN_SCAN, GN_LERP, GN_POLY, GN_BSEARCH,
       GN_PRS, GN_LISTC, GN_KEYS, GN_CULL, GN_NORMALS, GN_TREE, GN_LISTD, GN_LISTE, GN_VMUWAIT, GN_CWA, GN_CWB,
       GN_PATH, GN_RANGE, GN_PAIRS, GN_HEAD, GN_HCOPY, GN_STATE, GN_SPRITE, GN_PIECES, GN_LIGHTS, GN_COUNT };
#ifndef __3DS__
static const char *const k_gn_name[GN_COUNT] = {
    "wait 8C641F98", "list 8C028FA6", "list 8C02901C", "search 8C64E6EE", "poll 8C051794", "fill 8C107E0E",
    "copy 8C652480", "scan 8C664A3C", "lerp 8C055E54", "poly 8C10FAD4", "bsearch 8C03FEC6", "prs 8C04C5E0",
    "list 8C02D2EE", "keys 8C057C1C", "cull 8C09133E", "normals 8C0565A4", "tree 8C056678", "list 8C028C5E",
    "list 8C029B58", "vmu wait (13 loops)", "cw loop 1 8C028F6A", "cw loop 2 8C029010",
    "path 8C089738", "range 8C09190C", "pairs 8C0342E0", "header 8C654DA0", "hd copy 8C655560", "state 8C605568",
    "sprite 8C63EEB4", "pieces 8C02907A", "lights 8C63AC54"};
static u64 g_gn_insns[GN_COUNT];
#define GN_STAT(id, n) (g_gn_insns[id] += (u64)(n))
static void gn_report(void) {
    u64 all = 0;
    for (int i = 0; i < GN_COUNT; i++) all += g_gn_insns[i];
    printf("game native: %llu insns\n", (unsigned long long)all);
    for (int i = 0; i < GN_COUNT; i++)
        printf("  %-18s %llu\n", k_gn_name[i], (unsigned long long)g_gn_insns[i]);
}
#else
#define GN_STAT(id, n) ((void)0)
#endif

/* Common exit: nothing fitted -> one interpreted instruction; else publish
 * pc and slice and chain like a generated block. */
#define GN_EXIT(id) do { \
    if (left == left0) { sh4_step1(c); return; } \
    c->pc = pc; \
    c->slice_left = left; \
    NATIVE_INSNS(c, left0 - left); \
    GN_STAT(id, left0 - left); \
    RECOMP_RET(c); \
} while (0)

/* A store range [a, a+n) that lies in main RAM inside one mirror and touches
 * no watched code line, so plain host stores do what mem_w8 would. */
static inline int gn_ram_plain(u32 a, u32 n) {
    if (!n || !MEM_RAM(a)) return 0;
    u32 o = a & (RAM_SIZE - 1);
    if (n > RAM_SIZE - o) return 0;
    return ram_unwatched(o, n);
}
/* A read range inside main RAM: ram_in (native_common.h). */

/* ---- 0x8C641F98: Kamui wait for the render-done flag ----------------------
 *
 *   8C641F98  mov.l #8C8A2EFC,r3 ; mov.l @r3,r2 ; jsr @r2 ; mov.l @(4,r3),r4
 *   callback  rts ; nop                     (the idle callback is a stub)
 *   8C641FA0  r3 = [8C8A2EB8] ; r2 = [8C8A2EBC] ; r1 = 8C8A2FFC ;
 *             r2 += r3 + 1 ; r3 = [r1] ; cmp/hi r2,r3 ; bf 8C641FB8
 *   8C641FB4  bra 8C641FC0 ; mov r14,r12     (timeout: leave)
 *   8C641FB8  r3 = 8C8A3000 ; r2 = [r3] ; tst r2,r2 ; bf 8C641F98
 *
 * Segments: TOP 4, callback 2 (only if its code is rts ; nop, read live),
 * RET 10, FLAG 4. Nothing stores, so idle_check ends the slice after a few
 * passes per scanline; 2.7% of all instructions went through these 20. */
#define WL_TOP 0x8C641F98u
#define WL_RET 0x8C641FA0u

static void gn_wait(Sh4 *restrict c) {
    const s32 left0 = c->slice_left;
    s32 left = left0;
    u32 pc = c->pc;
    u32 *const r = c->r;
    u32 stub = 1;   /* callback address whose code was seen to be rts ; nop (nothing here stores) */
    if (pc == WL_RET) goto ret;
    for (;;) {
        SEG(WL_TOP, 4);
        r[3] = 0x8C8A2EFCu;
        r[2] = mem_read32(r[3]);
        c->pr = WL_RET;
        r[4] = mem_read32(r[3] + 4u);
        left -= 4;
        pc = r[2];
        if (r[2] != stub) {
            u32 t = r[2];
            if ((t & 1) || !ram_in(t, 4)) goto out;
            u16 w0, w1;
            memcpy(&w0, MEM_RAM_PTR(t), 2);
            memcpy(&w1, MEM_RAM_PTR(t) + 2, 2);
            if (w0 != 0x000Bu || w1 != 0x0009u) goto out;
            stub = t;
        }
        if (NOFIT(left < 2) || TEST_EXIT()) goto out;
        left -= 2;                                  /* rts ; nop */
    ret:
        SEG(WL_RET, 10);
        r[1] = 0x8C8A2EB8u;
        r[3] = mem_read32(r[1]);
        r[0] = 0x8C8A2EBCu;
        r[2] = mem_read32(r[0]);
        r[1] = 0x8C8A2FFCu;
        r[2] += r[3];
        r[2] += 1;
        r[3] = mem_read32(r[1]);
        left -= 10;
        if (r[3] > r[2]) { SET_T(c, 1); pc = 0x8C641FB4u; goto out; }
        SET_T(c, 0);
        SEG(0x8C641FB8u, 4);
        r[3] = 0x8C8A3000u;
        r[2] = mem_read32(r[3]);
        left -= 4;
        if (r[2] == 0) { SET_T(c, 1); pc = 0x8C641FC0u; goto out; }
        SET_T(c, 0);
        BACK(WL_TOP, 0x8C641FBEu);
    }
out:
    GN_EXIT(GN_WAIT);
}

/* ---- 0x8C028FA6 / 0x8C02901C: two list searches of one game routine ------
 *
 *   8C028FA6  mov.l @(8,r5),r2 ; mov.l @(4,r4),r1 ; cmp/eq r1,r2 ; bf 8C028FE0
 *   8C028FAE  bra 8C028FE6 ; mov r11,r8        (found)
 *   8C028FE0  mov.l @r5,r5 ; tst r5,r5 ; bf 8C028FA6
 *
 *   8C02901C  mov.l @(8,r4),r3 ; mov.l @(4,r5),r2 ; cmp/eq r2,r3 ; bf 8C029060
 *   8C029060  add #-1,r7 ; cmp/pl r7 ; bt/s 8C02901C ; add #12,r5 */
#define LA_HEAD 0x8C028FA6u
#define LA_NEXT 0x8C028FE0u

static void gn_lista(Sh4 *restrict c) {
    const s32 left0 = c->slice_left;
    s32 left = left0;
    u32 pc = c->pc;
    u32 *const r = c->r;
    if (pc == LA_NEXT) goto next;
    for (;;) {
        SEG(LA_HEAD, 4);
        r[2] = mem_read32(r[5] + 8u);
        r[1] = mem_read32(r[4] + 4u);
        left -= 4;
        if (r[1] == r[2]) {
            SET_T(c, 1);
            SEG(0x8C028FAEu, 2);
            r[8] = r[11];
            left -= 2;
            pc = 0x8C028FE6u;
            goto out;
        }
        SET_T(c, 0);
    next:
        SEG(LA_NEXT, 3);
        r[5] = mem_read32(r[5]);
        left -= 3;
        if (r[5] == 0) { SET_T(c, 1); pc = 0x8C028FE6u; goto out; }
        SET_T(c, 0);
        BACK(LA_HEAD, 0x8C028FE4u);
    }
out:
    GN_EXIT(GN_LISTA);
}

#define LB_HEAD 0x8C02901Cu
#define LB_NEXT 0x8C029060u

static void gn_listb(Sh4 *restrict c) {
    const s32 left0 = c->slice_left;
    s32 left = left0;
    u32 pc = c->pc;
    u32 *const r = c->r;
    if (pc == LB_NEXT) goto next;
    for (;;) {
        SEG(LB_HEAD, 4);
        r[3] = mem_read32(r[4] + 8u);
        r[2] = mem_read32(r[5] + 4u);
        left -= 4;
        if (r[2] == r[3]) { SET_T(c, 1); pc = 0x8C029024u; goto out; }
        SET_T(c, 0);
    next:
        SEG(LB_NEXT, 4);
        r[7] -= 1;
        {
            const int t = (s32)r[7] > 0;
            SET_T(c, t);
            r[5] += 12;
            left -= 4;
            if (!t) { pc = 0x8C029068u; goto out; }
        }
        BACK(LB_HEAD, 0x8C029064u);
    }
out:
    GN_EXIT(GN_LISTB);
}

/* ---- 0x8C028EC2's two loops, with an index for their searches (cwindex) ------------------------------------------
 *
 * The collision world routine 0x8C028EC2 matches two sets once per step: the item array at 0x8C754E34 (12-byte records:
 * word 0 flags, word 1 key; count s16 at 0x8C754E30) and the linked list at [0x8C02D548] (word 0 next, word 2 key).
 *
 *   loop 1 (8C028F6A-8C029002), per item (at most 192):
 *     8C028F6A  r2 = [r4] ; tst r10,r2 ; bt 8C028F7E                       (r10 = 0x08000000)
 *     8C028F70  flagged: r1 = [r4+4] ; r13++ ; [r7] = r1 ; r7 += 4 ; r3 = [r4] ; bra 8C028F98 ; [r6] = r3
 *     8C028F7E  r1 = 8C73ED04 ; r3 = [r4+4] ; r2 = [r1] ; cmp/eq r3,r2 ; bf 8C028F9C
 *     8C028F88  the special key: r3 = 8C73ED04 ; r13++ ; [r3] = r14 ; r2 = [r4+4] ; [r7] = r2 ; r7 += 4 ;
 *               r0 = [r4] ; [r6] = r0
 *     8C028F98  bra 8C028FFC ; r6 += 4
 *     8C028F9C  r3 = 8C02D548 ; r5 = [r3] ; tst r5,r5 ; bt/s 8C028FE6 ; r8 = r14
 *     8C028FA6  gn_lista's search: walk the list until [r5+8] == [r4+4] (found: r8 = r11)
 *     8C028FE6  tst r8,r8 ; bf 8C028FFC
 *     8C028FEA  not in the list: r3 = [r4+4] ; r13++ ; cmp/eq r12,r13 ; [r7] = r3 ; r7 += 4 ; r2 = [r4] ;
 *               [r6] = r2 ; bt/s 8C02907A ; r6 += 4                         (r13 == r12 = 192: leave)
 *     8C028FFC  r4 += 12 ; r9-- ; cmp/pl r9 ; bt 8C028F6A                   (else 8C029004)
 *   loop 2 (8C029010-8C029078), per list node r4:
 *     8C029010  r2 = 8C754E30 ; r5 = 8C754E34 ; r7 = (s16)[r2] ; cmp/pl r7 ; bf/s 8C029068 ; r6 = r14
 *     8C02901C  gn_listb's search: walk the items until [r5+4] == [r4+8] (r7 counts down, r5 += 12)
 *     8C029024  r0 = [r5] ; tst r10,r0 ; bf 8C029034
 *     8C02902A  r1 = 8C73ED04 ; r2 = [r5+4] ; r3 = [r1] ; cmp/eq r2,r3 ; bf 8C029038
 *     8C029034  bra 8C029068 ; r6 = r14            8C029038  bra 8C029068 ; r6 = r11
 *     8C029068  tst r6,r6 ; bf/s 8C029074 ; r9 = [r4]
 *     8C02906C  (r6 == 0) r9 = [r4] ; jsr 8C02CF48 (it takes the node out of the list)
 *     8C029074  r4 = r9 ; tst r4,r4 ; bf 8C029010                          (else 8C02907A)
 *
 * Each search runs once per entry of the other set, so the routine costs the product of the two sizes (Sky Deck act
 * 3: 4% of the console's time). These two blocks run the loops themselves and answer each search from an index made
 * once per run of the block: key -> the first list position (loop 1) or the first item (loop 2) with that key, which
 * is where the walk stops. Everything else is what the walk leaves: the found node or item, the compare registers,
 * T, the instruction count of the whole walk, and the idle detector after its backward branches (idle_after). An answer
 * comes from the index only when the whole walk fits in the slice (so a slice or budget end falls on the same
 * instruction: there the walk itself runs) and when the walk's first backward branch resets the idle detector (always
 * after the loop's own backward branch); otherwise, and when a block is entered in the middle of a walk, the walk runs
 * as before.
 *
 * Why the index stays right: inside one run of a block no other code runs and nothing else writes RAM. Loop 2 stores
 * nothing (it leaves at the jsr). Loop 1 stores only to its two output arrays and 8C73ED04: a store that lands in the
 * RAM span of the list's nodes (or outside main RAM) drops the index, and the list head is read before every search (a
 * new head: a new index). Loop 1 reads the items live; in loop 2 nothing can change them. The index is made again in
 * every run (one pass over the list or the items) and never kept across an exit.
 *
 * g_cwi_on = 0 (3DS config cwindex 0, host SA_CWI=0): gn_lista and gn_listb as before. Host SA_CWI_ORACLE=1 runs the old
 * walk beside every indexed answer on a copy of the CPU and compares all registers, SR, the instruction count and the
 * idle detector ("cwi oracle" line at exit; SA_GAME_NATIVE_STATS=1 adds the index counts). */
int g_cwi_on = 1;

#define CW_MAX 1024u        /* the longest list or item array the index takes (longer: the walks run) */
#define CW_NONE 0xFFFFFFFFu
#define CW_SPECIAL 0x8C73ED04u
#define CW_HEADP 0x8C02D548u

/* The index: position -> node (loop 1) and key; an open hash key -> first position + 1 (0: empty). */
static u32 g_cw_node[CW_MAX], g_cw_key[CW_MAX];
static u16 g_cw_tab[2u * CW_MAX];
static u32 g_cw_mask;
static u32 g_cw_lo, g_cw_hi;   /* loop 1: the RAM offsets of the lowest and highest node */

static inline u32 cw_hash(u32 k) { return (k * 0x9E3779B1u) >> 16; }

/* Hash the n >= 1 keys in g_cw_key: the first position of a key wins. */
static void cw_table(u32 n) {
    u32 sz = 16;
    while (sz < 2u * n) sz <<= 1;
    g_cw_mask = sz - 1;
    memset(g_cw_tab, 0, sz * sizeof g_cw_tab[0]);
    for (u32 i = 0; i < n; i++) {
        const u32 k = g_cw_key[i];
        u32 s = cw_hash(k) & g_cw_mask;
        for (;;) {
            const u32 e = g_cw_tab[s];
            if (!e) { g_cw_tab[s] = (u16)(i + 1); break; }
            if (g_cw_key[e - 1] == k) break;
            s = (s + 1) & g_cw_mask;
        }
    }
}

/* The first position with key k, or CW_NONE. */
static inline u32 cw_find(u32 k) {
    u32 s = cw_hash(k) & g_cw_mask;
    for (;;) {
        const u32 e = g_cw_tab[s];
        if (!e) return CW_NONE;
        if (g_cw_key[e - 1] == k) return e - 1;
        s = (s + 1) & g_cw_mask;
    }
}

/* Loop 1's index of the list from head h != 0: its length, or 0 (no index: longer than CW_MAX, which a cyclic list
 * is too, or a node not word-aligned or not inside one main-RAM mirror). A list that ends within CW_MAX nodes has no
 * cycle, so its nodes are distinct. */
static u32 cwa_build(u32 h) {
    u32 n = 0, lo = 0xFFFFFFFFu, hi = 0;
    for (u32 p = h; p;) {
        if (n == CW_MAX || (p & 3u) || !ram_in(p, 12)) { g_cw_lo = 0xFFFFFFFFu; g_cw_hi = 0; return 0; }
        const u8 *m = MEM_RAM_PTR(p);
        u32 next, key;
        memcpy(&next, m, 4);
        memcpy(&key, m + 8, 4);
        const u32 o = p & (RAM_SIZE - 1);
        if (o < lo) lo = o;
        if (o > hi) hi = o;
        g_cw_node[n] = p;
        g_cw_key[n] = key;
        n++;
        p = next;
    }
    g_cw_lo = lo;
    g_cw_hi = hi;
    cw_table(n);
    return n;
}

/* Loop 2's index of the n >= 1 items from base: n, or 0 (more than CW_MAX, not word-aligned or not inside one mirror). */
static u32 cwb_build(u32 base, u32 n) {
    if (n > CW_MAX || (base & 3u) || !ram_in(base, 12u * n)) return 0;
    const u8 *m = MEM_RAM_PTR(base);
    for (u32 i = 0; i < n; i++) memcpy(&g_cw_key[i], m + 12u * i + 4u, 4);
    cw_table(n);
    return n;
}

/* May a loop-1 store to a change the list (its RAM span, or anything outside main RAM)? */
static inline int cw_store_hits(u32 a) {
    if (!MEM_RAM(a)) return 1;
    const u32 o = a & (RAM_SIZE - 1);
    return o + 4u > g_cw_lo && o < g_cw_hi + 12u;
}

/* The idle detector before and after an answered search: idle_resets and idle_after (native_common.h). */

#ifndef __3DS__
static int g_cwi_oracle;   /* SA_CWI_ORACLE=1 */
/* per loop: oracle compares and mismatches; runs, index builds and their lengths, indexed answers, walks run, and
 * the instructions the indexed answers charged */
static u64 g_cwo_n[2], g_cwo_bad[2], g_cws_run[2], g_cws_build[2], g_cws_len[2], g_cws_idx[2], g_cws_walk[2],
    g_cws_insns[2];
#define CWS(x) (x)

/* The old searches on a copy of the CPU, with no slice end: the instructions they run (negative: the detector stopped
 * the slice). Loop 1 from 8C028FA6 with r5 = the head; loop 2 from 8C02901C. */
static s32 cwa_ref(Sh4 *s) {
    s32 n = 0;
    for (;;) {
        s->r[2] = mem_read32(s->r[5] + 8u);
        s->r[1] = mem_read32(s->r[4] + 4u);
        n += 4;
        if (s->r[1] == s->r[2]) { SET_T(s, 1); s->r[8] = s->r[11]; return n + 2; }
        SET_T(s, 0);
        s->r[5] = mem_read32(s->r[5]);
        n += 3;
        if (!s->r[5]) { SET_T(s, 1); return n; }
        SET_T(s, 0);
        idle_check(s, LA_HEAD, 0x8C028FE4u);
        if (s->stop) return -n;
    }
}
static s32 cwb_ref(Sh4 *s) {
    s32 n = 0;
    for (;;) {
        s->r[3] = mem_read32(s->r[4] + 8u);
        s->r[2] = mem_read32(s->r[5] + 4u);
        n += 4;
        if (s->r[2] == s->r[3]) { SET_T(s, 1); return n; }
        SET_T(s, 0);
        s->r[7] -= 1;
        const int t = (s32)s->r[7] > 0;
        SET_T(s, t);
        s->r[5] += 12;
        n += 4;
        if (!t) return n;
        idle_check(s, LB_HEAD, 0x8C029064u);
        if (s->stop) return -n;
    }
}
static void cw_cmp(int w, const Sh4 *c, const Sh4 *s, s32 refn, s32 cost) {
    g_cwo_n[w]++;
    const int bad = refn != cost || memcmp(c->r, s->r, sizeof c->r) || c->sr != s->sr ||
                    c->idle_target != s->idle_target || c->idle_stores != s->idle_stores ||
                    c->idle_valid != s->idle_valid || c->idle_passes != s->idle_passes ||
                    memcmp(c->idle_snap, s->idle_snap, sizeof c->idle_snap) || c->stop != s->stop ||
                    c->idle_exits != s->idle_exits || c->mem_stores != s->mem_stores;
    if (!bad) return;
    if (++g_cwo_bad[w] > 20) return;
    printf("cwi oracle MISMATCH loop %d: insns %d / walk %d; r1 %08X/%08X r2 %08X/%08X r3 %08X/%08X r5 %08X/%08X "
           "r7 %08X/%08X r8 %08X/%08X sr %08X/%08X idle %08X/%08X %u/%u %d/%d\n", w + 1, (int)cost, (int)refn,
           c->r[1], s->r[1], c->r[2], s->r[2], c->r[3], s->r[3], c->r[5], s->r[5], c->r[7], s->r[7], c->r[8], s->r[8],
           c->sr, s->sr, c->idle_target, s->idle_target, c->idle_passes, s->idle_passes, c->idle_valid, s->idle_valid);
}
static void cw_report(void) {
    for (int w = 0; w < 2; w++)
        printf("cwi loop %d: runs %llu, index builds %llu (avg length %.1f), indexed searches %llu (%llu insns, avg %.1f), "
               "walks %llu\n", w + 1, (unsigned long long)g_cws_run[w], (unsigned long long)g_cws_build[w],
               g_cws_build[w] ? (double)g_cws_len[w] / (double)g_cws_build[w] : 0.0, (unsigned long long)g_cws_idx[w],
               (unsigned long long)g_cws_insns[w], g_cws_idx[w] ? (double)g_cws_insns[w] / (double)g_cws_idx[w] : 0.0,
               (unsigned long long)g_cws_walk[w]);
    if (g_cwi_oracle)
        printf("cwi oracle: loop 1 %llu compares, %llu mismatches; loop 2 %llu compares, %llu mismatches\n",
               (unsigned long long)g_cwo_n[0], (unsigned long long)g_cwo_bad[0], (unsigned long long)g_cwo_n[1],
               (unsigned long long)g_cwo_bad[1]);
}
/* Before an indexed answer: the old walk on a copy; after it: compare. */
#define CW_REF(fn) Sh4 ref_; s32 refn_ = 0; if (g_cwi_oracle) { memcpy(&ref_, c, sizeof ref_); refn_ = fn(&ref_); }
#define CW_CMP(w, cost) do { if (g_cwi_oracle) cw_cmp((w), c, &ref_, refn_, (cost)); } while (0)
#else
#define CWS(x) ((void)0)
#define CW_REF(fn)
#define CW_CMP(w, cost) ((void)0)
#endif

/* The census hooks idle_check's passes one by one: no index there. */
#ifdef SA_CENSUS
#define CW_ALLOWED 0
#else
#define CW_ALLOWED 1
#endif

/* A loop-1 store: as the generated code does it; one that may hit the list drops the index (ih = 0: made again at the
 * next search). */
#define CWA_ST(a, v, exitpc, n) do { \
    const u32 a_ = (a); \
    if (ih && cw_store_hits(a_)) ih = 0; \
    c->mem_stores++; \
    (void)mem_w32(a_, (v)); \
    if (STOP_NOW()) { pc = (exitpc); left -= (n); goto out; } \
} while (0)

#define CWA_TOP 0x8C028F6Au

static void gn_cwa(Sh4 *restrict c) {
    if (!g_cwi_on) { gn_lista(c); return; }
    const s32 left0 = c->slice_left;
    s32 left = left0;
    u32 pc = c->pc;
    u32 *const r = c->r;
    const u32 gen = c->code_gen;
    u32 ih = 0, L = 0;   /* the index is of the list from head ih (0: none yet); L its length (0: not indexable) */
    CWS(g_cws_run[0]++);
    if (pc == LA_NEXT) goto wnext;
    goto whead;
    for (;;) {
        /* 8C028F6A */
        SEG(CWA_TOP, 3);
        r[2] = mem_read32(r[4]);
        left -= 3;
        if (!(r[2] & r[10])) { SET_T(c, 1); goto spec; }
        SET_T(c, 0);
        /* 8C028F70: a flagged item */
        SEG(0x8C028F70u, 7);
        r[1] = mem_read32(r[4] + 4u);
        r[13] += 1;
        CWA_ST(r[7], r[1], 0x8C028F76u, 3);
        r[7] += 4;
        r[3] = mem_read32(r[4]);
        CWA_ST(r[6], r[3], 0x8C028F98u, 7);
        left -= 7;
        goto add6;
    spec: /* 8C028F7E */
        SEG(0x8C028F7Eu, 5);
        r[1] = CW_SPECIAL;
        r[3] = mem_read32(r[4] + 4u);
        r[2] = mem_read32(r[1]);
        left -= 5;
        if (r[2] != r[3]) { SET_T(c, 0); goto list; }
        SET_T(c, 1);
        /* 8C028F88: the special key */
        SEG(0x8C028F88u, 8);
        r[3] = CW_SPECIAL;
        r[13] += 1;
        CWA_ST(r[3], r[14], 0x8C028F8Eu, 3);
        r[2] = mem_read32(r[4] + 4u);
        CWA_ST(r[7], r[2], 0x8C028F92u, 5);
        r[7] += 4;
        r[0] = mem_read32(r[4]);
        CWA_ST(r[6], r[0], 0x8C028F98u, 8);
        left -= 8;
    add6: /* 8C028F98: bra 8C028FFC ; add #4,r6 */
        SEG(0x8C028F98u, 2);
        r[6] += 4;
        left -= 2;
        goto step;
    list: /* 8C028F9C */
        SEG(0x8C028F9Cu, 5);
        r[3] = CW_HEADP;
        r[5] = mem_read32(r[3]);
        r[8] = r[14];
        left -= 5;
        if (!r[5]) { SET_T(c, 1); goto chk; }
        SET_T(c, 0);
        if (r[5] != ih) {
            ih = r[5];
            L = cwa_build(ih);
            CWS((g_cws_build[0]++, g_cws_len[0] += L));
        }
        if (CW_ALLOWED && L && idle_resets(c, LA_HEAD) && ram_in(r[4] + 4u, 4) && !TEST_EXIT()) {
            const u32 k = mem_read32(r[4] + 4u);   /* r1 in every pass */
            const u32 q = cw_find(k);
            const u32 m = q != CW_NONE ? q : L - 1;                      /* backward branches */
            const s32 cost = q != CW_NONE ? (s32)(7u * q + 6u) : (s32)(7u * L);
            if (FITS(left >= cost)) {
                CW_REF(cwa_ref);
                if (m) {
                    const u32 j = idle_after(c, LA_HEAD, m);
                    if (j) {   /* pass j: r5 = node j, r2 = key j - 1, r1 = k, T = 0 */
                        c->idle_snap[1] = k;
                        c->idle_snap[2] = g_cw_key[j - 1];
                        c->idle_snap[5] = g_cw_node[j];
                        c->idle_snap[16] &= ~1u;
                    }
                }
                r[1] = k;
                if (q != CW_NONE) {
                    r[2] = g_cw_key[q];
                    r[5] = g_cw_node[q];
                    r[8] = r[11];
                } else {
                    r[2] = g_cw_key[L - 1];
                    r[5] = 0;
                }
                SET_T(c, 1);
                left -= cost;
                CW_CMP(0, cost);
                CWS((g_cws_idx[0]++, g_cws_insns[0] += (u64)cost));
                goto chk;
            }
        }
        CWS(g_cws_walk[0]++);
        for (;;) {   /* the walk, as gn_lista */
        whead:
            SEG(LA_HEAD, 4);
            r[2] = mem_read32(r[5] + 8u);
            r[1] = mem_read32(r[4] + 4u);
            left -= 4;
            if (r[1] == r[2]) {
                SET_T(c, 1);
                SEG(0x8C028FAEu, 2);
                r[8] = r[11];
                left -= 2;
                break;
            }
            SET_T(c, 0);
        wnext:
            SEG(LA_NEXT, 3);
            r[5] = mem_read32(r[5]);
            left -= 3;
            if (!r[5]) { SET_T(c, 1); break; }
            SET_T(c, 0);
            BACK(LA_HEAD, 0x8C028FE4u);
        }
    chk: /* 8C028FE6 */
        SEG(0x8C028FE6u, 2);
        left -= 2;
        if (r[8]) { SET_T(c, 0); goto step; }
        SET_T(c, 1);
        /* 8C028FEA: not in the list */
        SEG(0x8C028FEAu, 9);
        r[3] = mem_read32(r[4] + 4u);
        r[13] += 1;
        {
            const int t = r[13] == r[12];
            SET_T(c, t);
            CWA_ST(r[7], r[3], 0x8C028FF2u, 4);
            r[7] += 4;
            r[2] = mem_read32(r[4]);
            CWA_ST(r[6], r[2], 0x8C028FF8u, 7);
            r[6] += 4;
            left -= 9;
            if (t) { pc = 0x8C02907Au; goto out; }
        }
    step: /* 8C028FFC */
        SEG(0x8C028FFCu, 4);
        r[4] += 12;
        r[9] -= 1;
        left -= 4;
        if ((s32)r[9] <= 0) { SET_T(c, 0); pc = 0x8C029004u; goto out; }
        SET_T(c, 1);
        BACK(CWA_TOP, 0x8C029002u);
    }
out:
    GN_EXIT(GN_CWA);
}

#define CWB_TOP 0x8C029010u

static void gn_cwb(Sh4 *restrict c) {
    if (!g_cwi_on) { gn_listb(c); return; }
    const s32 left0 = c->slice_left;
    s32 left = left0;
    u32 pc = c->pc;
    u32 *const r = c->r;
    u32 nb = 0, N = 0;   /* the index is of nb items (0: none yet); N = nb, or 0: not indexable */
    CWS(g_cws_run[1]++);
    if (pc == LB_NEXT) goto bnext;
    goto bhead;
    for (;;) {
        /* 8C029010 */
        SEG(CWB_TOP, 6);
        r[2] = 0x8C754E30u;
        r[5] = 0x8C754E34u;
        r[7] = gn_sext16(mem_read16(r[2]));
        r[6] = r[14];
        left -= 6;
        if ((s32)r[7] <= 0) { SET_T(c, 0); goto chk2; }
        SET_T(c, 1);
        if (r[7] != nb) {
            nb = r[7];
            N = cwb_build(r[5], nb);
            CWS((g_cws_build[1]++, g_cws_len[1] += N));
        }
        if (CW_ALLOWED && N && idle_resets(c, LB_HEAD) && ram_in(r[4] + 8u, 4) && !TEST_EXIT()) {
            const u32 k = mem_read32(r[4] + 8u);   /* r3 in every pass */
            const u32 q = cw_find(k);
            const u32 n = r[7];
            const u32 m = q != CW_NONE ? q : n - 1;
            const s32 cost = q != CW_NONE ? (s32)(8u * q + 4u) : (s32)(8u * n);
            if (FITS(left >= cost)) {
                CW_REF(cwb_ref);
                if (m) {
                    const u32 j = idle_after(c, LB_HEAD, m);
                    if (j) {   /* pass j: r7 = n - j, r5 = item j, r3 = k, r2 = key j - 1, T = 1 */
                        c->idle_snap[2] = g_cw_key[j - 1];
                        c->idle_snap[3] = k;
                        c->idle_snap[5] = r[5] + 12u * j;
                        c->idle_snap[7] = n - j;
                        c->idle_snap[16] |= 1u;
                    }
                }
                r[3] = k;
                left -= cost;
                if (q != CW_NONE) {
                    r[2] = k;
                    r[5] += 12u * q;
                    r[7] = n - q;
                    SET_T(c, 1);
                    CW_CMP(1, cost);
                    CWS((g_cws_idx[1]++, g_cws_insns[1] += (u64)cost));
                    goto found;
                }
                r[2] = g_cw_key[n - 1];
                r[5] += 12u * n;
                r[7] = 0;
                SET_T(c, 0);
                CW_CMP(1, cost);
                CWS((g_cws_idx[1]++, g_cws_insns[1] += (u64)cost));
                goto chk2;
            }
        }
        CWS(g_cws_walk[1]++);
        for (;;) {   /* the walk, as gn_listb */
        bhead:
            SEG(LB_HEAD, 4);
            r[3] = mem_read32(r[4] + 8u);
            r[2] = mem_read32(r[5] + 4u);
            left -= 4;
            if (r[2] == r[3]) { SET_T(c, 1); goto found; }
            SET_T(c, 0);
        bnext:
            SEG(LB_NEXT, 4);
            r[7] -= 1;
            {
                const int t = (s32)r[7] > 0;
                SET_T(c, t);
                r[5] += 12;
                left -= 4;
                if (!t) goto chk2;
            }
            BACK(LB_HEAD, 0x8C029064u);
        }
    found: /* 8C029024 */
        SEG(0x8C029024u, 3);
        r[0] = mem_read32(r[5]);
        left -= 3;
        if (r[0] & r[10]) { SET_T(c, 0); goto zero6; }
        SET_T(c, 1);
        SEG(0x8C02902Au, 5);
        r[1] = CW_SPECIAL;
        r[2] = mem_read32(r[5] + 4u);
        r[3] = mem_read32(r[1]);
        left -= 5;
        if (r[3] != r[2]) { SET_T(c, 0); goto one6; }
        SET_T(c, 1);
    zero6: /* 8C029034: bra 8C029068 ; mov r14,r6 */
        SEG(0x8C029034u, 2);
        r[6] = r[14];
        left -= 2;
        goto chk2;
    one6: /* 8C029038: bra 8C029068 ; mov r11,r6 */
        SEG(0x8C029038u, 2);
        r[6] = r[11];
        left -= 2;
    chk2: /* 8C029068: tst r6,r6 ; bf/s 8C029074 ; mov.l @r4,r9 */
        if (!r[6]) {   /* not taken: the delay slot and the call of 8C02CF48 are the generated code's */
            SEG(0x8C029068u, 2);
            SET_T(c, 1);
            left -= 2;
            pc = 0x8C02906Cu;
            goto out;
        }
        SEG(0x8C029068u, 3);
        SET_T(c, 0);
        r[9] = mem_read32(r[4]);
        left -= 3;
        /* 8C029074 */
        SEG(0x8C029074u, 3);
        r[4] = r[9];
        left -= 3;
        if (!r[4]) { SET_T(c, 1); pc = 0x8C02907Au; goto out; }
        SET_T(c, 0);
        BACK(CWB_TOP, 0x8C029078u);
    }
out:
    GN_EXIT(GN_CWB);
}

/* ---- 0x8C64E6EE: index of the 68-byte record whose first word is r6 -------
 *
 *   8C64E6EE  r1 = r7 * 68 + r4 (mov, shll2 x2, mov r7,r3, add, shll2, add) ;
 *             mov.l @r1,r2 ; cmp/eq r6,r2 ; bf 8C64E706
 *   8C64E702  rts ; mov r7,r0                  (found)
 *   8C64E706  add #1,r7 ; cmp/hs r5,r7 ; bf 8C64E6EE */
#define SR_HEAD 0x8C64E6EEu
#define SR_NEXT 0x8C64E706u

static void gn_search(Sh4 *restrict c) {
    const s32 left0 = c->slice_left;
    s32 left = left0;
    u32 pc = c->pc;
    u32 *const r = c->r;
    if (pc == SR_NEXT) goto next;
    for (;;) {
        if (RT_ON(RTN_FIND) && !TEST_EXIT()) {      /* the records before the one wanted (routines.h) */
            const u32 n = rt_other(c, left);
            RT_NOTE(RTN_FIND, 13 * n);
            if (n) {
                left -= (s32)(13 * n);
                RT_CMP(RTN_FIND, c, SR_HEAD, left);
            }
        }
        SEG(SR_HEAD, 10);
        r[1] = (((r[7] << 4) + r[7]) << 2) + r[4];
        r[3] = r[7];
        r[2] = mem_read32(r[1]);
        left -= 10;
        if (r[2] == r[6]) {
            SET_T(c, 1);
            SEG(0x8C64E702u, 2);
            r[0] = r[7];
            pc = c->pr;
            left -= 2;
            goto out;
        }
        SET_T(c, 0);
    next:
        SEG(SR_NEXT, 3);
        r[7] += 1;
        left -= 3;
        if (r[7] >= r[5]) { SET_T(c, 1); pc = 0x8C64E70Cu; goto out; }
        SET_T(c, 0);
        BACK(SR_HEAD, 0x8C64E70Au);
    }
out:
    GN_EXIT(GN_SEARCH);
}

/* ---- 0x8C051794: mov.l @r4,r2 ; cmp/pl r2 ; bt 0x8C051794 ----------------- */
#define PL_HEAD 0x8C051794u

static void gn_poll(Sh4 *restrict c) {
    const s32 left0 = c->slice_left;
    s32 left = left0;
    u32 pc = c->pc;
    u32 *const r = c->r;
    for (;;) {
        SEG(PL_HEAD, 3);
        r[2] = mem_read32(r[4]);
        left -= 3;
        if ((s32)r[2] <= 0) { SET_T(c, 0); pc = 0x8C05179Au; goto out; }
        SET_T(c, 1);
        BACK(PL_HEAD, 0x8C051798u);
    }
out:
    GN_EXIT(GN_POLL);
}

/* ---- 0x8C011580 and 12 more: wait for the backup library (memory card) ---
 *
 *   H         jsr @r14 ; mov.l @r13,r4 ; cmp/eq #-1,r0 ; bt H   (13 copies, VW_LOOP in k_gn)
 *   8C603324  sts.l pr,@-r15 ; mov.l #8C647BE4,r3 ; jsr @r3 ; nop ;
 *             tst r0,r0 ; bt 8C603336 ;
 *             lds.l @r15+,pr ; rts ; mov #-1,r0             (busy: -1)
 *   8C603336  mov #0,r0 ; lds.l @r15+,pr ; rts ; nop        (done: 0)
 *   8C647BE4  shll2 r4 ; mov.l #8C894078,r3 ; shll2 r4 ; shll2 r4 ; shll r4 ;
 *             add r3,r4 ; rts ; mov.l @(4,r4),r0
 *
 * Every wrapper of a backup-library call in 1ST_READ ends in this loop
 * (r14 = 8C603324, r13 = 8C161BE8 -> the port number). The word at
 * 8C894078 + 128 * port + 4 is the port's busy flag, cleared by the
 * library's Maple server between scanlines. When the game saves in game it
 * spins in 8C011580 and 8C0115BE for whole frames (the other copies ran at
 * most one pass in the play3 session). A busy pass is 21 instructions and
 * pushes pr, so idle_check never ends the slice: 3.3 M instructions a frame.
 *
 * Inside a slice only the SH-4 changes RAM (nothing in a pass can make an
 * interrupt pending), and a busy pass changes nothing but r0, r3, r4, pr, T
 * and the stack word below r15, which it writes with the same value (H + 4)
 * every time. When that word is plain RAM and is neither the port word nor
 * the flag, every busy pass reads the same values, so after the first one
 * the state repeats exactly: m more passes are 21 * m instructions and m
 * stores of the value already there. Registers, memory, cycles and the idle
 * detector end as after m interpreted passes, and the slice still ends on
 * the same instruction (the passes that do not fit run in the generated
 * code). One segment per pass, 22 instructions (the last pass). */
#define VW_STATUS 0x8C603324u
#define VW_TABLE 0x8C894078u

static void gn_vmuwait(Sh4 *restrict c) {
    const s32 left0 = c->slice_left;
    s32 left = left0;
    u32 pc = c->pc;
    u32 *const r = c->r;
    const u32 head = pc, ret = pc + 4u;
    const u32 gen = c->code_gen;
    for (;;) {
        SEG(head, 22);
        const u32 sp = r[15] - 4u, pa = r[13];
        if (r[14] != VW_STATUS || (pa & 3u) || !ram_in(pa, 4) || (sp & 3u) || !gn_ram_plain(sp, 4)) goto out;
        const u32 port = mem_read32(pa);
        const u32 rec = (port << 7) + VW_TABLE, so = sp & (RAM_SIZE - 1u);
        if (!ram_in(rec + 4u, 4) || so == (pa & (RAM_SIZE - 1u)) || so == ((rec + 4u) & (RAM_SIZE - 1u))) goto out;
        /* H: jsr @r14 ; mov.l @r13,r4 */
        c->pr = ret;
        r[4] = port;
        /* 8C603324: sts.l pr,@-r15 */
        r[15] = sp;
        c->mem_stores++;
        (void)mem_w32(sp, ret);
        if (STOP_NOW()) { pc = 0x8C603326u; left -= 3; goto out; }
        /* mov.l #8C647BE4,r3 ; jsr @r3 ; nop ; 8C647BE4: r4 = rec, r3 = table, r0 = flag */
        r[4] = rec;
        r[3] = VW_TABLE;
        r[0] = mem_read32(rec + 4u);
        if (r[0] != 0) {
            /* tst r0,r0 ; bt (not taken) ; lds.l @r15+,pr ; rts ; mov #-1,r0 */
            c->pr = mem_read32(sp);
            r[15] = sp + 4u;
            r[0] = 0xFFFFFFFFu;
            if (c->pr != ret) { SET_T(c, 0); pc = c->pr; left -= 19; goto out; }
            /* H + 4: cmp/eq #-1,r0 ; bt H */
            SET_T(c, 1);
            left -= 21;
            BACK(head, head + 6u);
            /* The passes that still fit repeat this one exactly (see above). */
            const u32 m = (u32)left / 21u;
            if (m && !TEST_EXIT()) {
                c->mem_stores += m;
                left -= (s32)(21u * m);
                BACK(head, head + 6u);
            }
            continue;
        }
        /* tst r0,r0 ; bt 8C603336 ; mov #0,r0 ; lds.l @r15+,pr ; rts ; nop */
        c->pr = mem_read32(sp);
        r[15] = sp + 4u;
        if (c->pr != ret) { SET_T(c, 1); pc = c->pr; left -= 20; goto out; }
        /* H + 4: cmp/eq #-1,r0 ; bt (not taken) */
        SET_T(c, 0);
        left -= 22;
        pc = head + 8u;
        goto out;
    }
out:
    GN_EXIT(GN_VMUWAIT);
}

/* ---- 0x8C107E0E: byte fill ------------------------------------------------
 *
 *   8C107E0E  mov.b r4,@r5 ; add #1,r5 ; cmp/hs r6,r5 ; bf 8C107E0E
 *
 * 4 instructions per byte. A run of passes that stays in main RAM, away from
 * watched code, is one memset. */
#define FL_HEAD 0x8C107E0Eu

static void gn_fill(Sh4 *restrict c) {
    const s32 left0 = c->slice_left;
    s32 left = left0;
    u32 pc = c->pc;
    u32 *const r = c->r;
    const u32 gen = c->code_gen;
    for (;;) {
        SEG(FL_HEAD, 4);
        {
            const u32 a = r[5], end = r[6];
            u32 k = end > a ? end - a : 1;          /* passes until cmp/hs sets T */
            u32 m = (u32)left / 4;
            if (m > k) m = k;
            if (m > 1 && gn_ram_plain(a, m)) {
                memset(MEM_RAM_PTR(a), (int)(r[4] & 0xFFu), m);
                c->mem_stores += m;
                r[5] = a + m;
                left -= (s32)(4 * m);
                const int t = r[5] >= end;
                SET_T(c, t);
                if (t) { pc = 0x8C107E16u; goto out; }
                continue;
            }
        }
        c->mem_stores++;
        (void)mem_w8(r[5], (u8)r[4]);
        if (STOP_NOW()) { pc = 0x8C107E10u; left -= 1; goto out; }
        r[5] += 1;
        left -= 4;
        {
            const int t = r[5] >= r[6];
            SET_T(c, t);
            if (t) { pc = 0x8C107E16u; goto out; }
        }
    }
out:
    GN_EXIT(GN_FILL);
}

/* ---- 0x8C652480: long copy (Kamui) -----------------------------------------
 *
 *   8C652480  mov.l @r5+,r0 ; dt r6 ; mov.l r0,@r4 ; bf/s 8C652480 ; add #4,r4
 *
 * 5 instructions per word. The destination may be the store queue or a
 * register; such words take mem_w32 one by one. Into and out of video
 * memory: rt_words (routines.h). */
#define CP_HEAD 0x8C652480u

static void gn_copy(Sh4 *restrict c) {
    const s32 left0 = c->slice_left;
    s32 left = left0;
    u32 pc = c->pc;
    u32 *const r = c->r;
    const u32 gen = c->code_gen;
    for (;;) {
        SEG(CP_HEAD, 5);
        {
            u32 m = (u32)left / 5;                  /* passes that fit; dt ends the loop at r6 = 0 */
            if (r[6] != 0 && r[6] < m) m = r[6];
            if (m > 1 && ram_in(r[5], 4 * m) && gn_ram_plain(r[4], 4 * m)) {
                const u8 *s = MEM_RAM_PTR(r[5]);
                u8 *d = MEM_RAM_PTR(r[4]);
                u32 v = 0;
                for (u32 i = 0; i < m; i++) { memcpy(&v, s + 4 * i, 4); memcpy(d + 4 * i, &v, 4); }
                r[0] = v;
                r[5] += 4 * m;
                r[6] -= m;
                r[4] += 4 * m;
                c->mem_stores += m;
                left -= (s32)(5 * m);
                const int t = r[6] == 0;
                SET_T(c, t);
                if (t) { pc = 0x8C65248Au; goto out; }
                continue;
            }
            if (m > 1 && RT_ON(RTN_COPY) && !TEST_EXIT()) {
                const u32 n = rt_words(c, left, m);
                RT_NOTE(RTN_COPY, 5 * n);
                if (n) {
                    left -= (s32)(5 * n);
                    pc = r[6] ? CP_HEAD : 0x8C65248Au;
                    RT_CMP(RTN_COPY, c, pc, left);
                    if (!r[6]) goto out;
                    continue;
                }
            }
        }
        r[0] = mem_read32(r[5]);
        r[5] += 4;
        r[6] -= 1;
        {
            const int t = r[6] == 0;
            SET_T(c, t);
            c->mem_stores++;
            (void)mem_w32(r[4], r[0]);
            if (STOP_NOW()) { pc = 0x8C652486u; left -= 3; goto out; }
            r[4] += 4;
            left -= 5;
            if (t) { pc = 0x8C65248Au; goto out; }
        }
    }
out:
    GN_EXIT(GN_COPY);
}

/* ---- 0x8C664A3C: clear bit 0 of the record equal to r4 (4096 records) ----
 *
 *   8C664A3C  cmp/eq r4,r5 ; bf 8C664A46
 *   8C664A40  mov.w @r6,r2 ; and r7,r2 ; mov.w r2,@r6
 *   8C664A46  add #24,r5 ; cmp/hs r1,r5 ; bf/s 8C664A3C ; add #24,r6
 *
 * The passes without a hit: rt_misses (routines.h). */
#define SC_HEAD 0x8C664A3Cu
#define SC_HIT  0x8C664A40u
#define SC_STEP 0x8C664A46u

static void gn_scan(Sh4 *restrict c) {
    const s32 left0 = c->slice_left;
    s32 left = left0;
    u32 pc = c->pc;
    u32 *const r = c->r;
    const u32 gen = c->code_gen;
    if (pc == SC_HIT) goto hit;
    if (pc == SC_STEP) goto step;
    for (;;) {
        if (RT_ON(RTN_SCAN) && !TEST_EXIT()) {
            const u32 n = rt_misses(c, left);
            RT_NOTE(RTN_SCAN, 6 * n);
            if (n) {
                left -= (s32)(6 * n);
                RT_CMP(RTN_SCAN, c, SC_HEAD, left);
            }
        }
        SEG(SC_HEAD, 2);
        left -= 2;
        if (r[4] != r[5]) { SET_T(c, 0); goto step; }
        SET_T(c, 1);
    hit:
        SEG(SC_HIT, 3);
        r[2] = gn_sext16(mem_read16(r[6])) & r[7];
        c->mem_stores++;
        (void)mem_w16(r[6], (u16)r[2]);
        if (STOP_NOW()) { pc = SC_STEP; left -= 3; goto out; }
        left -= 3;
    step:
        SEG(SC_STEP, 4);
        r[5] += 24;
        {
            const int t = r[5] >= r[1];
            SET_T(c, t);
            r[6] += 24;
            left -= 4;
            if (t) { pc = 0x8C664A4Eu; goto out; }
        }
        BACK(SC_HEAD, 0x8C664A4Au);
    }
out:
    GN_EXIT(GN_SCAN);
}

/* ---- 0x8C055E54: out[i] = a[i] * fr4 + b[i] * fr5 --------------------------
 *
 *   8C055E54  fmov.s @r5+,fr3 ; mov #0,r3 ; fmov.s @r6+,fr2 ; add #-1,r4 ;
 *             fmul fr4,fr3 ; fmov fr5,fr0 ; cmp/hi r3,r4 ; fmac fr0,fr2,fr3 ;
 *             fmov.s fr3,@r0 ; bt/s 8C055E54 ; add #4,r0
 *
 * 11 instructions per element; needs FPSCR.PR = SZ = 0. */
#define LP_HEAD 0x8C055E54u

static void gn_lerp(Sh4 *restrict c) {
    const s32 left0 = c->slice_left;
    if (UNLIKELY(c->fpscr & (FPSCR_PR | FPSCR_SZ))) { sh4_step1(c); return; }
    s32 left = left0;
    u32 pc = c->pc;
    u32 *const r = c->r, *const fr = c->fr;
    const u32 gen = c->code_gen;
    for (;;) {
        SEG(LP_HEAD, 11);
        const u32 a = mem_read32(r[5]);
        r[5] += 4;
        r[3] = 0;
        const u32 b = mem_read32(r[6]);
        r[6] += 4;
        r[4] -= 1;
        f32 f3 = FCANON(u2f(a) * u2f(fr[4]));
        fr[0] = fr[5];
        const int t = r[4] > 0;
        SET_T(c, t);
        f3 = FCANON(u2f(fr[0]) * u2f(b) + f3);
        fr[2] = b;
        fr[3] = f2u(f3);
        c->mem_stores++;
        (void)mem_w32(r[0], fr[3]);
        if (STOP_NOW()) { pc = 0x8C055E66u; left -= 9; goto out; }
        r[0] += 4;
        left -= 11;
        if (!t) { pc = 0x8C055E6Au; goto out; }
    }
out:
    GN_EXIT(GN_LERP);
}

/* ---- 0x8C10FAD4: x * P(x^2), a 6-term polynomial (libm sin/cos kernel) ----
 *
 *   8C10FAD4  fmov fr4,fr6 ; fmul fr4,fr6 ; mov.l #8C1602DC,r5 ; mov #5,r4 ;
 *             fmov.s @r5+,fr5
 *   8C10FADE  fmov.s @r5+,fr3 ; add #-1,r4 ; fmov fr6,fr0 ; cmp/pl r4 ;
 *             fmac fr0,fr5,fr3 ; bt/s 8C10FADE ; fmov fr3,fr5
 *   8C10FAEC  fmov fr4,fr0 ; fmov fr5,fr6 ; rts ; fmul fr6,fr0
 *
 * The coefficients are data and read live. Needs FPSCR.PR = SZ = 0. */
#define PY_ENTRY 0x8C10FAD4u
#define PY_LOOP  0x8C10FADEu

static void gn_poly(Sh4 *restrict c) {
    const s32 left0 = c->slice_left;
    if (UNLIKELY(c->fpscr & (FPSCR_PR | FPSCR_SZ))) { sh4_step1(c); return; }
    s32 left = left0;
    u32 pc = c->pc;
    u32 *const r = c->r, *const fr = c->fr;
    if (pc == PY_LOOP) goto loop;
    SEG(PY_ENTRY, 5);
    fr[6] = fr[4];
    fr[6] = f2u(FCANON(u2f(fr[6]) * u2f(fr[4])));
    r[5] = 0x8C1602DCu;
    r[4] = 5;
    fr[5] = mem_read32(r[5]);
    r[5] += 4;
    left -= 5;
loop:
    for (;;) {
        SEG(PY_LOOP, 7);
        fr[3] = mem_read32(r[5]);
        r[5] += 4;
        r[4] -= 1;
        fr[0] = fr[6];
        const int t = (s32)r[4] > 0;
        SET_T(c, t);
        fr[3] = f2u(FCANON(u2f(fr[0]) * u2f(fr[5]) + u2f(fr[3])));
        fr[5] = fr[3];
        left -= 7;
        if (!t) break;
        BACK(PY_LOOP, 0x8C10FAE8u);
    }
    SEG(0x8C10FAECu, 4);
    fr[0] = fr[4];
    fr[6] = fr[5];
    fr[0] = f2u(FCANON(u2f(fr[0]) * u2f(fr[6])));
    pc = c->pr;
    left -= 4;
out:
    GN_EXIT(GN_POLY);
}

/* ---- 0x8C04C5E0: PRS decompression (r4 = source, r5 = destination) --------
 *
 *   8C04C5E0  push r9, r8 ; r9 = FFFFFF00 ; r8 = FFFFE000 ; r6 = control byte ;
 *             r7 = 9 ; bra 8C04C5FA ; r3 = r5
 *   8C04C5F4  mov.b @r4+,r1 ; mov.b r1,@r5 ; add #1,r5          (literal)
 *   8C04C5FA  bit ; bt 8C04C5F4
 *   8C04C608  bit ; bt 8C04C64A
 *   8C04C616  mov #0,r0 ; bit ; rotcl r0 ; bit ; mov.b @r4+,r2 ; rotcl r0 ;
 *             or r9,r2 ; add #2,r0 ; add r5,r2                    (short copy)
 *   8C04C63C  mov.b @r2+,r1 ; dt r0 ; mov.b r1,@r5 ; bf/s 8C04C63C ; add #1,r5
 *   8C04C646  bra 8C04C5FA ; nop
 *   8C04C64A  r0, r1 = next two bytes ; r2 = extu.b r0 | r1 << 8 ; tst ; bt end
 *   8C04C658  shlr2 r2 ; shlr r2 ; and #7,r0 ; tst r0,r0 ; bf/s 8C04C638 ; or r8,r2
 *   8C04C638  add #2,r0 ; add r5,r2
 *   8C04C664  mov.b @r4+,r0 ; add r5,r2 ; extu.b r0,r0 ; bra 8C04C63C ; add #1,r0
 *   8C04C66E  pop r8, r9 ; mov r5,r0 ; rts ; sub r3,r0
 *
 * "bit" is dt r7 ; bf/s +12 ; shlr r6, plus mov.b @r4+,r6 ; mov #8,r7 ;
 * shlr r6 when r7 runs out: 3 or 6 instructions, known from r7 beforehand.
 *
 * Whole tokens: rt_prs (routines.h). The steps here take the routine's ends, what is
 * left of a slice, and what rt_prs declines. */
#define PRS_ENTRY 0x8C04C5E0u
#define PRS_LIT   0x8C04C5F4u
#define PRS_BITA  0x8C04C5FAu
#define PRS_COPY  0x8C04C63Cu
#define PRS_LONG  0x8C04C64Au

static inline u32 prs_bit_len(u32 r7) { return r7 == 1 ? 6u : 3u; }
static inline u32 prs_r7_after(u32 r7) { return r7 == 1 ? 8u : r7 - 1u; }
/* One control bit into T (the delay-slot shlr of the reload path is dead:
 * the reload overwrites r6 and the second shlr overwrites T). */
static inline void prs_bit(Sh4 *c, u32 *r) {
    r[7] -= 1;
    if (r[7] == 0) {
        r[6] = gn_sext8(mem_read8(r[4]));
        r[4] += 1;
        r[7] = 8;
    }
    SET_T(c, r[6] & 1u);
    r[6] >>= 1;
}
/* rotcl r0 */
static inline void prs_rotcl0(Sh4 *c, u32 *r) {
    const u32 v = r[0];
    r[0] = (v << 1) | T_IS(c);
    SET_T(c, v >> 31);
}

static void gn_prs(Sh4 *restrict c) {
    const s32 left0 = c->slice_left;
    s32 left = left0;
    u32 pc = c->pc;
    u32 *const r = c->r;
    const u32 gen = c->code_gen;

    switch (pc) {
    case PRS_LIT: goto lit;
    case PRS_BITA: goto bita;
    case PRS_COPY: goto copy;
    case PRS_LONG: goto lng;
    default: break;
    }

    SEG(PRS_ENTRY, 8);
    {
        u32 a = r[15] - 4u;
        r[15] = a;
        c->mem_stores++;
        (void)mem_w32(a, r[9]);
        if (STOP_NOW()) { pc = 0x8C04C5E2u; left -= 1; goto out; }
        a -= 4u;
        r[15] = a;
        c->mem_stores++;
        (void)mem_w32(a, r[8]);
        if (STOP_NOW()) { pc = 0x8C04C5E4u; left -= 2; goto out; }
    }
    r[9] = 0xFFFFFF00u;                             /* mov.w #FF00,r9 */
    r[8] = 0xFFFFE000u;                             /* mov.w #E000,r8 */
    r[6] = gn_sext8(mem_read8(r[4]));
    r[4] += 1;
    r[7] = 9;
    r[3] = r[5];
    left -= 8;
    BACK(PRS_BITA, 0x8C04C5ECu);
    goto bita;

lit:
    SEG(PRS_LIT, 3);
    r[1] = gn_sext8(mem_read8(r[4]));
    r[4] += 1;
    c->mem_stores++;
    (void)mem_w8(r[5], (u8)r[1]);
    if (STOP_NOW()) { pc = 0x8C04C5F8u; left -= 2; goto out; }
    r[5] += 1;
    left -= 3;

bita:
    for (;;) {
        if (RT_ON(RTN_PRS) && !TEST_EXIT()) {      /* token after token (routines.h); what it leaves goes on below */
            u32 to = PRS_BITA;
            const s32 n = RT_PRS(c, left, &to);
            RT_NOTE(RTN_PRS, (u32)n);
            left -= n;
            if (to == PRS_COPY) goto copy;
            if (to == PRS_LONG) goto lng;
        }
        {
            const u32 n = prs_bit_len(r[7]) + 1;   /* bit ; bt 8C04C5F4 */
            SEG(PRS_BITA, n);
            prs_bit(c, r);
            left -= (s32)n;
        }
        if (T_IS(c)) { BACK(PRS_LIT, 0x8C04C606u); goto lit; }
        {
            const u32 n = prs_bit_len(r[7]) + 1;   /* bit ; bt 8C04C64A */
            SEG(0x8C04C608u, n);
            prs_bit(c, r);
            left -= (s32)n;
        }
        if (T_IS(c)) goto lng;
        {
            const u32 n = 1 + prs_bit_len(r[7]) + 1 + prs_bit_len(prs_r7_after(r[7])) + 5;
            SEG(0x8C04C616u, n);
            r[0] = 0;
            prs_bit(c, r);
            prs_rotcl0(c, r);
            prs_bit(c, r);
            r[2] = gn_sext8(mem_read8(r[4]));
            r[4] += 1;
            prs_rotcl0(c, r);
            r[2] |= r[9];
            r[0] += 2;
            r[2] += r[5];
            left -= (s32)n;
        }
    copy:
        for (;;) {
            SEG(PRS_COPY, 5);
            {
                u32 m = (u32)left / 5;              /* passes that fit; dt ends the loop at r0 = 0 */
                if (r[0] != 0 && r[0] < m) m = r[0];
                if (m > 1 && ram_in(r[2], m) && gn_ram_plain(r[5], m)) {
                    const u8 *s = MEM_RAM_PTR(r[2]);
                    u8 *d = MEM_RAM_PTR(r[5]);
                    u8 v = 0;
                    for (u32 i = 0; i < m; i++) { v = s[i]; d[i] = v; }  /* forward, byte by byte: runs overlap */
                    r[1] = gn_sext8(v);
                    r[2] += m;
                    r[0] -= m;
                    r[5] += m;
                    c->mem_stores += m;
                    left -= (s32)(5 * m);
                    const int t = r[0] == 0;
                    SET_T(c, t);
                    if (t) break;
                    continue;
                }
            }
            r[1] = gn_sext8(mem_read8(r[2]));
            r[2] += 1;
            r[0] -= 1;
            {
                const int t = r[0] == 0;
                SET_T(c, t);
                c->mem_stores++;
                (void)mem_w8(r[5], (u8)r[1]);
                if (STOP_NOW()) { pc = 0x8C04C642u; left -= 3; goto out; }
                r[5] += 1;
                left -= 5;
                if (t) break;
            }
        }
        SEG(0x8C04C646u, 2);                        /* bra 8C04C5FA ; nop */
        left -= 2;
        BACK(PRS_BITA, 0x8C04C646u);
        continue;

    lng:
        SEG(PRS_LONG, 7);
        r[0] = gn_sext8(mem_read8(r[4]));
        r[4] += 1;
        r[1] = gn_sext8(mem_read8(r[4]));
        r[4] += 1;
        r[2] = r[0] & 0xFFu;
        r[1] <<= 8;
        r[2] |= r[1];
        left -= 7;
        if (r[2] == 0) {
            SET_T(c, 1);
            SEG(0x8C04C66Eu, 5);                    /* end */
            r[8] = mem_read32(r[15]);
            r[15] += 4;
            r[9] = mem_read32(r[15]);
            r[15] += 4;
            r[0] = r[5] - r[3];
            pc = c->pr;
            left -= 5;
            goto out;
        }
        SET_T(c, 0);
        SEG(0x8C04C658u, 6);
        r[2] >>= 2;
        r[2] >>= 1;
        r[0] &= 7u;
        r[2] |= r[8];
        left -= 6;
        if (r[0] != 0) {
            SET_T(c, 0);
            BACK(0x8C04C638u, 0x8C04C660u);
            SEG(0x8C04C638u, 2);
            r[0] += 2;
            r[2] += r[5];
            left -= 2;
            goto copy;
        }
        SET_T(c, 1);
        SEG(0x8C04C664u, 5);
        r[0] = gn_sext8(mem_read8(r[4]));
        r[4] += 1;
        r[2] += r[5];
        r[0] &= 0xFFu;
        r[0] += 1;
        left -= 5;
        BACK(PRS_COPY, 0x8C04C66Au);
        goto copy;
    }
out:
    GN_EXIT(GN_PRS);
}

/* ---- The searches in closed form (game_native.h g_walkcf_on) --------------------------------------------------------
 *
 * Five loops below look through data and store nothing: gn_listc and gn_liste walk a list for a key, gn_listd an array,
 * gn_keys runs along two streams of motion keys, gn_bsearch halves a table. In closed form a run is one host loop over the
 * words themselves and one write of what the game's loop leaves: its registers, T, the instruction count and the idle
 * detector after its backward branches. It is given only when all of these hold; otherwise nothing has been written and the
 * loop runs pass by pass from the entry (the gn_*_steps), so a decline is the pass-by-pass code exactly:
 *   - the search's bit in g_walkcf_on; not a census build (WCF_ALLOWED: it hooks every pass); not a random test exit;
 *   - every word read lies in main RAM, in the mirror the run starts in (there mem_read32 is a plain load);
 *   - at most about WCF_MAX backward branches: a list that ends within them has distinct nodes (each step depends only on the
 *     node and RAM does not change), and the other searches move a register at every pass, so no two branches see the same
 *     registers and the idle detector can neither match nor stop the loop;
 *   - the whole run fits the slice, the few instructions after the loop that the native also answers included;
 *   - the first backward branch resets the idle detector (idle_resets: nothing in the loop changes its target or the
 *     store count before that branch), or there is none (then the detector is not touched).
 * One attempt a run, at the entry (e = 0 the loop's head, 1 its other entry). m: the backward branches taken; the detector's
 * snapshot (m >= 5) holds the registers of branch j, every fourth from the first (idle_after). Every register not named, the
 * store count, stop and irq_dirty are untouched. The host's proof instruments and counters: walkcf.h. The switch
 * g_walkcf_on is defined in walkcf.c. */
#define WCF_LEAVE_AT(id, to, cost) do { \
    c->pc = (to); \
    c->slice_left -= (cost); \
    NATIVE_INSNS(c, (cost)); \
    GN_STAT(id, (cost)); \
} while (0)
/* The exit to a PC of the game's own code after the loop: no return address, so the return links have nothing for it, and
 * its front-cache slot is a constant. */
#define WCF_EXIT(id, to, cost) do { WCF_LEAVE_AT(id, to, cost); RECOMP_NEXT(c); } while (0)

/* The attempt is not made (the switch, a test exit): counted, nothing touched. called: a constant, the search is called from a
 * whole function (gc_listd below; whole.h WHOLE_KEY). */
#define WCF_OFF(bit) (UNLIKELY(!(g_walkcf_on & (bit)) || !WCF_ALLOWED || TEST_EXIT()))
#define WCF_OFF_IN(bit, called) \
    ((called) ? UNLIKELY(!WHOLE_KEY(g_walkcf_on & (bit)) || !WCF_ALLOWED || TEST_EXIT()) : WCF_OFF(bit))

#ifndef __3DS__
/* SA_DN_STATS (host): a run answered in closed form, counted as the walk itself counts one. w: the walk's DN_W index;
 * ptr0, ptr: its pointer before and after; x: 1 found, 2 the end. */
static inline void wcf_dn(const Sh4 *c, int w, u32 next, u32 ptr0, u32 to, u32 ptr, u32 nodes, u32 m, int x, s32 cost) {
    dn_walk_enter(w, c->pc, next, next, ptr0);
    if (m) { DN_W(w, DN_WFB); DN_W(w, DN_WFBRESET); DN_WADD(w, DN_WBACK, m); }
    dn_walk_exit(w, c, to, ptr, nodes, x, cost);
}
#endif

/* gn_listc and gn_liste: the list (link at +0, key at +8) from the pointer rp on, searched for the key in rw; rk: the
 * register a key is read into. A pass is the head (3: the key read and compared; equal: T = 1, found) and the other entry
 * (3: the link into rp; zero: T = 1, the list's end; else T = 0 and the branch to the head). At e = 1 the first node's key was
 * compared before this run and only its link is read.
 *   found at a node:   6m + 3 - 3e, rk = the key, rp = the node
 *   the list's end:    6m + 6 - 3e, rk = the last node's key (as it was when no key was read), rp = 0
 * and what follows the loop: gn_listc found: nothing; its end: r0 = 0 ; rts (2). gn_liste found: r5 = r10 ; bra (2); its end:
 * nothing. The snapshot of branch j: rk = the key of the node it leaves, rp = the node it goes to, T = 0.
 * Four nodes a round, so that one copy of the four keeps the node the snapshot needs (sq). Returns 1 (found) or 2 (the
 * end) with everything written but the PC, the slice and the counters, and the cost; 0: declined. */
#define WCF_ROUNDS (WCF_MAX / 4u + 1u)
#define WCF_KEY_NODE(i) \
        o = p - base; \
        if (UNLIKELY(o >= WCF_LIST_TOP)) { WCF_LEAVE(); m = (i); goto outside; } \
        if ((i) == 1) sq = q; \
        q = h + o; \
        if (UNLIKELY(wcf_rd(q + 8) == want)) { WCF_LEAVE(); m = (i); goto found; } \
        p = wcf_rd(q)
FORCEINLINE int wcf_keylist(Sh4 *restrict c, const int w, const int bit, const u32 head, const u32 next, const int rp,
                            const int rk, const int rw, const int called, s32 *pcost) {
    u32 *const r = c->r;
    const int e = c->pc == next;
    WCX(wcf_run(w, e));
    if (WCF_OFF_IN(bit, called)) { WCX(wcf_decline(w, e, WCF_D_SWITCH, c, NULL)); return 0; }
    WCF_ENTRY();
    const u8 *const h = g_ram_arr, *q = h, *sq = h;
    const u32 want = r[rw], base = r[rp] & 0xFF000000u;
    u32 p = r[rp], key = want, m, o, round = WCF_ROUNDS;
    int x, why = WCF_D_MEMORY;
    s32 cost;
    if (UNLIKELY(!MEM_RAM(p))) goto decline;
    if (e) {
        o = p - base;
        if (UNLIKELY(o >= WCF_LIST_TOP)) goto decline;
        q = h + o;
        p = wcf_rd(q);
        goto one;
    }
    do {
        WCF_KEY_NODE(0);
    one:
        WCF_KEY_NODE(1);
        WCF_KEY_NODE(2);
        WCF_KEY_NODE(3);
    } while (LIKELY(--round));
    why = WCF_D_CAP;
    goto decline;
outside: /* the list's end, or a node the plain loads do not cover */
    if (UNLIKELY(p)) goto decline;
    m += 4u * (WCF_ROUNDS - round) - 1u;     /* the last link is no branch */
    key = e && !m ? r[rk] : wcf_rd(q + 8);
    cost = (s32)(6u * m) + 6 + (w == WCF_W_LISTC ? 2 : 0);
    x = 2;
    goto fits;
found:
    m += 4u * (WCF_ROUNDS - round);
    cost = (s32)(6u * m) + 3 + (w == WCF_W_LISTE ? 2 : 0);
    x = 1;
fits:
    cost += WCF_PLANT(3) - 3 * e;
    if (NOFIT(c->slice_left < cost) && !WCF_PLANT(1)) { why = WCF_D_SLICE; goto decline; }
    if (UNLIKELY(m && !idle_resets(c, head))) { why = WCF_D_DETECTOR; goto decline; }
    WCF_REF(cost);
    if (LIKELY(m) && idle_after(c, head, m)) {
        c->idle_snap[rk] = wcf_rd(sq + 8);
        c->idle_snap[rp] = wcf_rd(sq) ^ (u32)WCF_PLANT(2);
        c->idle_snap[16] &= ~1u;
    }
    DNX(wcf_dn(c, w, next, r[rp], x == 1 && w == WCF_W_LISTC ? 0x8C02D304u : x == 1 || w == WCF_W_LISTE ? 0x8C029BA6u : c->pr, p,
               m + 1u - (u32)e, m, x, cost);)
    if (!WCF_PLANT(4)) r[rk] = key;
    r[rp] = p;
    SET_T(c, 1);
    if (w == WCF_W_LISTC && x == 2 && !WCF_PLANT(5)) r[0] = 0;
    if (w == WCF_W_LISTE && x == 1 && !WCF_PLANT(5)) r[5] = r[10];
    WCX(wcf_answer(w, e, WCF_CELL(w, e, x - 1, m), m + 1u, cost); wcf_fam(w, cost);)
    WCF_CMP(w, WCF_CELL(w, e, x - 1, m), w == WCF_W_LISTE ? 0x8C029BA6u : x == 1 ? 0x8C02D304u : c->pr,
            c->slice_left - cost, cost);
    *pcost = cost;
    return x;
decline:
    WCF_DECL(w, e, why);
    return 0;
}

/* ---- 0x8C02D2EE: find the list node whose word 8 is r5 --------------------
 *
 *   8C02D2EE  mov.l @(8,r1),r0 ; cmp/eq r0,r5 ; bt 8C02D304
 *   8C02D2F4  mov.l @r1,r1 ; tst r1,r1 ; bf 8C02D2EE
 *   8C02D2FA  rts ; mov #0,r0                  (not found) */
#define LC_HEAD 0x8C02D2EEu
#define LC_NEXT 0x8C02D2F4u

static __attribute__((noinline)) void gn_listc_steps(Sh4 *restrict c) {
    const s32 left0 = c->slice_left;
    s32 left = left0;
    u32 pc = c->pc;
    u32 *const r = c->r;
    DNX(u32 dn_nodes = 0, dn_back = 0; int dn_x = 0; dn_walk_enter(0, pc, LC_NEXT, LC_NEXT, r[1]);)
    if (pc == LC_NEXT) goto next;
    for (;;) {
        SEG(LC_HEAD, 3);
        DNX(dn_nodes++;)
        r[0] = mem_read32(r[1] + 8u);
        left -= 3;
        if (r[0] == r[5]) { SET_T(c, 1); pc = 0x8C02D304u; DNX(dn_x = 1;) goto out; }
        SET_T(c, 0);
    next:
        SEG(LC_NEXT, 3);
        r[1] = mem_read32(r[1]);
        left -= 3;
        if (r[1] == 0) {
            SET_T(c, 1);
            SEG(0x8C02D2FAu, 2);
            r[0] = 0;
            pc = c->pr;
            left -= 2;
            DNX(dn_x = 2;)
            goto out;
        }
        SET_T(c, 0);
        DNX(DN_BACK(0, dn_back, c, LC_HEAD);)
        BACK(LC_HEAD, 0x8C02D2F8u);
    }
out:
    DNX(dn_walk_exit(0, c, pc, r[1], dn_nodes, dn_x, left0 - left);)
    WCX(wcf_fam(WCF_W_LISTC, left0 - left);)
    GN_EXIT(GN_LISTC);
}

static void gn_listc(Sh4 *restrict c) {
    s32 cost;
    const int x = wcf_keylist(c, WCF_W_LISTC, WCF_LISTC, LC_HEAD, LC_NEXT, 1, 0, 5, 0, &cost);
    if (LIKELY(x == 1)) WCF_EXIT(GN_LISTC, 0x8C02D304u, cost);
    if (LIKELY(x)) { WCF_LEAVE_AT(GN_LISTC, c->pr, cost); RECOMP_RET(c); }
    RECOMP_MUSTTAIL return gn_listc_steps(c);
}

/* ---- 0x8C028C5E / 0x8C029B58: two more searches of the same kind ----------
 *
 *   8C028C5E  mov.l @(4,r6),r3 ; mov.l @(8,r5),r2 ; cmp/eq r2,r3 ; bf 8C028C6A
 *   8C028C66  bra 8C028C72 ; mov #1,r7          (found)
 *   8C028C6A  add #-1,r4 ; cmp/pl r4 ; bt/s 8C028C5E ; add #12,r6
 *
 *   8C029B58  mov.l @(8,r4),r3 ; cmp/eq r6,r3 ; bf 8C029BA0
 *   8C029B5E  bra 8C029BA6 ; mov r10,r5         (found)
 *   8C029BA0  mov.l @r4,r4 ; tst r4,r4 ; bf 8C029B58 */
#define LD_HEAD 0x8C028C5Eu
#define LD_NEXT 0x8C028C6Au

static __attribute__((noinline)) void gn_listd_steps(Sh4 *restrict c) {
    const s32 left0 = c->slice_left;
    s32 left = left0;
    u32 pc = c->pc;
    u32 *const r = c->r;
    DNX(u32 dn_nodes = 0, dn_back = 0; int dn_x = 0; dn_walk_enter(2, pc, LD_NEXT, LD_NEXT, r[6]);)
    if (pc == LD_NEXT) goto next;
    for (;;) {
        SEG(LD_HEAD, 4);
        DNX(dn_nodes++;)
        r[3] = mem_read32(r[6] + 4u);
        r[2] = mem_read32(r[5] + 8u);
        left -= 4;
        if (r[2] == r[3]) {
            SET_T(c, 1);
            SEG(0x8C028C66u, 2);
            r[7] = 1;
            left -= 2;
            pc = 0x8C028C72u;
            DNX(dn_x = 1;)
            goto out;
        }
        SET_T(c, 0);
    next:
        SEG(LD_NEXT, 4);
        r[4] -= 1;
        {
            const int t = (s32)r[4] > 0;
            SET_T(c, t);
            r[6] += 12;
            left -= 4;
            if (!t) { pc = 0x8C028C72u; DNX(dn_x = 2;) goto out; }
        }
        DNX(DN_BACK(2, dn_back, c, LD_HEAD);)
        BACK(LD_HEAD, 0x8C028C6Eu);
    }
out:
    DNX(dn_walk_exit(2, c, pc, r[6], dn_nodes, dn_x, left0 - left);)
    WCX(wcf_fam(WCF_W_LISTD, left0 - left);)
    GN_EXIT(GN_LISTD);
}

/* In closed form: an entry is 12 bytes, its key at +4; the wanted key is the word at r5 + 8. n0 = the entries the counter
 * r4 allows (at least one); at e = 1 the first one's key was compared before this run.
 *   found at entry i:   8i + 6 - 4e, m = i: r4 -= i, r6 += 12i, r2 = r3 = the key, r7 = 1, T = 1
 *   none:               8 n0 - 4e, m = n0 - 1: r4 -= n0, r6 += 12 n0, r3 = the last key read, r2 = the wanted one, T = 0
 * The snapshot of branch j: r4 - j, r6 + 12j, r3 = the key before it, r2 = the wanted one, T = 1. Returns 1 with everything
 * written but the PC, the slice and the counters, and the cost; 0: declined. */
FORCEINLINE int wcf_array(Sh4 *restrict c, const int called, s32 *pcost) {
    u32 *const r = c->r;
    const int e = c->pc == LD_NEXT;
    int why;
    WCX(wcf_run(WCF_W_LISTD, e));
    if (WCF_OFF_IN(WCF_LISTD, called)) { WCX(wcf_decline(WCF_W_LISTD, e, WCF_D_SWITCH, c, NULL)); return 0; }
    WCF_ENTRY();
    const u32 n0 = (s32)(r[4] - 1u) > 0 ? r[4] : 1u, a = r[6] + (e ? 16u : 4u), o = a & (RAM_SIZE - 1u);
    u32 n = n0 - (u32)e, want = r[2], key = r[3];
    const u8 *const h = g_ram_arr + o, *q = h;
    if (LIKELY(n)) {
        why = WCF_D_CAP;
        if (UNLIKELY(n0 > WCF_MAX + 1u)) goto decline;
        why = WCF_D_MEMORY;
        if (UNLIKELY(!MEM_RAM(a) || o + 12u * n > RAM_SIZE || !ram_in(r[5] + 8u, 4))) goto decline;
        want = wcf_rd(MEM_RAM_PTR(r[5] + 8u));
        do {
            key = wcf_rd(q);
            if (key == want) break;
            q += 12;
        } while (--n);
    }
    {
        const int found = n != 0;
        const u32 i = n0 - n, m = found ? i : n0 - 1u;
        const s32 cost = (s32)(8u * i) + (found ? 6 : 0) - 4 * e + WCF_PLANT(3);
        why = WCF_D_SLICE;
        if (NOFIT(c->slice_left < cost) && !WCF_PLANT(1)) goto decline;
        why = WCF_D_DETECTOR;
        if (UNLIKELY(m && !idle_resets(c, LD_HEAD))) goto decline;
        WCF_REF(cost);
        if (m) {
            const u32 j = idle_after(c, LD_HEAD, m);
            if (j) {
                c->idle_snap[4] -= j;
                c->idle_snap[6] += 12u * j + (u32)WCF_PLANT(2);
                c->idle_snap[3] = wcf_rd(h + 12u * (j - 1u - (u32)e));
                c->idle_snap[2] = want;
                c->idle_snap[16] |= 1u;
            }
        }
        DNX(const u32 ptr0 = r[6];)
        r[2] = want;
        if (!WCF_PLANT(4)) r[3] = key;
        r[4] -= i;
        r[6] += 12u * i;
        if (found && !WCF_PLANT(5)) r[7] = 1;
        SET_T(c, found);
        DNX(wcf_dn(c, WCF_W_LISTD, LD_NEXT, ptr0, 0x8C028C72u, r[6], i + (u32)found - (u32)e, m, 2 - found, cost);)
        WCX(wcf_answer(WCF_W_LISTD, e, WCF_CELL(WCF_W_LISTD, e, !found, m), i + (u32)found, cost); wcf_fam(WCF_W_LISTD, cost);)
        WCF_CMP(WCF_W_LISTD, WCF_CELL(WCF_W_LISTD, e, !found, m), 0x8C028C72u, c->slice_left - cost, cost);
        *pcost = cost;
        return 1;
    }
decline:
    WCF_DECL(WCF_W_LISTD, e, why);
    return 0;
}

static void gn_listd(Sh4 *restrict c) {
    s32 cost;
    if (LIKELY(wcf_array(c, 0, &cost))) WCF_EXIT(GN_LISTD, 0x8C028C72u, cost);
    RECOMP_MUSTTAIL return gn_listd_steps(c);
}

#define LE_HEAD 0x8C029B58u
#define LE_NEXT 0x8C029BA0u

static __attribute__((noinline)) void gn_liste_steps(Sh4 *restrict c) {
    const s32 left0 = c->slice_left;
    s32 left = left0;
    u32 pc = c->pc;
    u32 *const r = c->r;
    DNX(u32 dn_nodes = 0, dn_back = 0; int dn_x = 0; dn_walk_enter(1, pc, LE_NEXT, LE_NEXT, r[4]);)
    if (pc == LE_NEXT) goto next;
    for (;;) {
        SEG(LE_HEAD, 3);
        DNX(dn_nodes++;)
        r[3] = mem_read32(r[4] + 8u);
        left -= 3;
        if (r[3] == r[6]) {
            SET_T(c, 1);
            SEG(0x8C029B5Eu, 2);
            r[5] = r[10];
            left -= 2;
            pc = 0x8C029BA6u;
            DNX(dn_x = 1;)
            goto out;
        }
        SET_T(c, 0);
    next:
        SEG(LE_NEXT, 3);
        r[4] = mem_read32(r[4]);
        left -= 3;
        if (r[4] == 0) { SET_T(c, 1); pc = 0x8C029BA6u; DNX(dn_x = 2;) goto out; }
        SET_T(c, 0);
        DNX(DN_BACK(1, dn_back, c, LE_HEAD);)
        BACK(LE_HEAD, 0x8C029BA4u);
    }
out:
    DNX(dn_walk_exit(1, c, pc, r[4], dn_nodes, dn_x, left0 - left);)
    WCX(wcf_fam(WCF_W_LISTE, left0 - left);)
    GN_EXIT(GN_LISTE);
}

static void gn_liste(Sh4 *restrict c) {
    s32 cost;
    if (LIKELY(wcf_keylist(c, WCF_W_LISTE, WCF_LISTE, LE_HEAD, LE_NEXT, 4, 3, 6, 0, &cost))) WCF_EXIT(GN_LISTE, 0x8C029BA6u, cost);
    RECOMP_MUSTTAIL return gn_liste_steps(c);
}

/* ---- 0x8C057C1C: motion key scan (keys of 16 bytes, two streams) ----------
 *
 *   8C057C1C  add #16,r4 ; mov.l @r4,r2 ; cmp/hi r2,r6 ; bf/s 8C057C2C ;
 *             add #16,r5
 *   8C057C26  mov.l @r5,r1 ; cmp/hs r1,r6 ; bt 8C057C1C */
#define KS_HEAD 0x8C057C1Cu
#define KS_TAIL 0x8C057C26u

static __attribute__((noinline)) void gn_keys_steps(Sh4 *restrict c) {
    const s32 left0 = c->slice_left;
    s32 left = left0;
    u32 pc = c->pc;
    u32 *const r = c->r;
    if (pc == KS_TAIL) goto tail;
    for (;;) {
        SEG(KS_HEAD, 5);
        r[4] += 16;
        r[2] = mem_read32(r[4]);
        {
            const int t = r[6] > r[2];
            SET_T(c, t);
            r[5] += 16;
            left -= 5;
            if (!t) { pc = 0x8C057C2Cu; goto out; }
        }
    tail:
        SEG(KS_TAIL, 3);
        r[1] = mem_read32(r[5]);
        left -= 3;
        if (r[6] < r[1]) { SET_T(c, 0); pc = 0x8C057C2Cu; goto out; }
        SET_T(c, 1);
        BACK(KS_HEAD, 0x8C057C2Au);
    }
out:
    WCX(wcf_fam(WCF_W_KEYS, left0 - left);)
    GN_EXIT(GN_KEYS);
}

/* In closed form: pass i (from 1) reads A = [r4 + 16i], then B = [r5 + 16i]; e = 1: the run starts at B of pass 0.
 *   out at the head of pass i (A >= r6):   8i - 3 + 3e, r2 = A, r1 = the B before it (as it was when none was read)
 *   out at the tail of pass i (B > r6):    8i + 3e, r1 = B, r2 = A (as it was at pass 0)
 * both with m = i - 1 + e, r4 += 16i, r5 += 16i, T = 0. The snapshot of branch j, after pass p = j - e: r4 + 16p, r5 + 16p,
 * its A and B, T = 1. Returns as wcf_array. */
FORCEINLINE int wcf_keyscan(Sh4 *restrict c, const int called, s32 *pcost) {
    u32 *const r = c->r;
    const int e = c->pc == KS_TAIL;
    int why;
    WCX(wcf_run(WCF_W_KEYS, e));
    if (WCF_OFF_IN(WCF_KEYS, called)) { WCX(wcf_decline(WCF_W_KEYS, e, WCF_D_SWITCH, c, NULL)); return 0; }
    WCF_ENTRY();
    {
        const u32 want = r[6], oa = r[4] & (RAM_SIZE - 1u), ob = r[5] & (RAM_SIZE - 1u), top = oa > ob ? oa : ob;
        const u8 *const ha = g_ram_arr + oa, *const hb = g_ram_arr + ob, *a = ha, *b = hb;
        u32 ka = r[2], kb = r[1];
        int tail = 1;
        why = WCF_D_MEMORY;
        if (UNLIKELY(!MEM_RAM(r[4]) || !MEM_RAM(r[5]) || top > RAM_SIZE - 4u)) goto decline;
        u32 n = (RAM_SIZE - 4u - top) >> 4;    /* the passes whose words are all in the mirror */
        if (n > WCF_MAX) { n = WCF_MAX; why = WCF_D_CAP; }
        if (e) {
            kb = wcf_rd(b);
            if (kb > want) goto done;
        }
        for (;;) {
            if (UNLIKELY(!n--)) goto decline;
            a += 16;
            ka = wcf_rd(a);
            if (ka >= want) { tail = 0; goto done; }
            b += 16;
            kb = wcf_rd(b);
            if (kb > want) goto done;
        }
    done:;
        const u32 i = (u32)(a - ha) >> 4, m = i - 1u + (u32)e;
        const s32 cost = (s32)(8u * i) + 3 * e - (tail ? 0 : 3) + WCF_PLANT(3);
        why = WCF_D_SLICE;
        if (NOFIT(c->slice_left < cost) && !WCF_PLANT(1)) goto decline;
        why = WCF_D_DETECTOR;
        if (UNLIKELY(m && !idle_resets(c, KS_HEAD))) goto decline;
        WCF_REF(cost);
        if (m) {
            const u32 j = idle_after(c, KS_HEAD, m);
            if (j) {
                const u32 p = 16u * (j - (u32)e);
                c->idle_snap[4] += p + (u32)WCF_PLANT(2);
                c->idle_snap[5] += p;
                c->idle_snap[2] = wcf_rd(ha + p);
                c->idle_snap[1] = wcf_rd(hb + p);
                c->idle_snap[16] |= 1u;
            }
        }
        if (!WCF_PLANT(4)) r[1] = kb;
        r[2] = ka;
        r[4] += 16u * i;
        if (!WCF_PLANT(5)) r[5] += 16u * i;
        SET_T(c, 0);
        WCX(wcf_answer(WCF_W_KEYS, e, WCF_CELL(WCF_W_KEYS, e, tail, m), m + 1u, cost); wcf_fam(WCF_W_KEYS, cost);)
        WCF_CMP(WCF_W_KEYS, WCF_CELL(WCF_W_KEYS, e, tail, m), 0x8C057C2Cu, c->slice_left - cost, cost);
        *pcost = cost;
        return 1;
    }
decline:
    WCF_DECL(WCF_W_KEYS, e, why);
    return 0;
}

static void gn_keys(Sh4 *restrict c) {
    s32 cost;
    if (LIKELY(wcf_keyscan(c, 0, &cost))) WCF_EXIT(GN_KEYS, 0x8C057C2Cu, cost);
    RECOMP_MUSTTAIL return gn_keys_steps(c);
}

/* ---- 0x8C03FEC6: binary search over 16-byte keys (motion key lookup) ------
 *
 *   8C03FEC6  mov r5,r7 ; add r14,r7 ; shlr r7 ; mov r7,r0 ; nop ; shll2 r0 ;
 *             shll2 r0 ; mov.l @(r0,r4),r0 ; cmp/hs r0,r1 ; bf 8C03FEDE
 *   8C03FEDA  bra 8C03FEE0 ; mov r7,r14
 *   8C03FEDE  mov r7,r5
 *   8C03FEE0  mov r5,r3 ; sub r14,r3 ; add #-1,r3 ; mov #0,r2 ; cmp/hi r2,r3 ;
 *             bt 8C03FEC6 */
#define BS_BODY 0x8C03FEC6u
#define BS_TEST 0x8C03FEE0u

static __attribute__((noinline)) void gn_bsearch_steps(Sh4 *restrict c) {
    const s32 left0 = c->slice_left;
    s32 left = left0;
    u32 pc = c->pc;
    u32 *const r = c->r;
    if (pc == BS_BODY) goto body;
    for (;;) {
        SEG(BS_TEST, 6);
        r[3] = r[5] - r[14] - 1u;
        r[2] = 0;
        left -= 6;
        if (r[3] == 0) { SET_T(c, 0); pc = 0x8C03FEECu; goto out; }
        SET_T(c, 1);
        BACK(BS_BODY, 0x8C03FEEAu);
    body:
        SEG(BS_BODY, 10);
        r[7] = (r[5] + r[14]) >> 1;
        r[0] = mem_read32((r[7] << 4) + r[4]);
        left -= 10;
        if (r[1] >= r[0]) {
            SET_T(c, 1);
            SEG(0x8C03FEDAu, 2);
            r[14] = r[7];
            left -= 2;
        } else {
            SET_T(c, 0);
            SEG(0x8C03FEDEu, 1);
            r[5] = r[7];
            left -= 1;
        }
    }
out:
    WCX(wcf_fam(WCF_W_BSEARCH, left0 - left);)
    GN_EXIT(GN_BSEARCH);
}

/* In closed form, from the test at 0x8C03FEE0 (0x8C03FEC6, a run cut inside a pass, goes on pass by pass): the table is at
 * r4, 16 bytes an entry; the key at half way between r14 and r5 against r1 until they are neighbours. A pass is the
 * test (6), the body (10) and 2 (the key is not above r1: r14 = the half) or 1 (r5 = the half); the last test is 6:
 *   cost 17m + the passes that moved r14 + 6; r3 = r2 = 0, r7 the last half, r0 its key (both as they were at m = 0), T = 0
 * The snapshot of branch j: r14 and r5 at its test, r3 = r5 - r14 - 1, r2 = 0, r7 and r0 of the pass before it, T = 1. */
static void gn_bsearch(Sh4 *restrict c) {
    u32 *const r = c->r;
    int why;
    WCX(wcf_run(WCF_W_BSEARCH, c->pc == BS_BODY));
    if (c->pc != BS_TEST) { WCX(wcf_noatt(WCF_W_BSEARCH, 1)); goto steps; }
    if (WCF_OFF(WCF_BSEARCH)) { WCX(wcf_decline(WCF_W_BSEARCH, 0, WCF_D_SWITCH, c, NULL)); goto steps; }
    WCF_ENTRY();
    {
        const u32 want = r[1], a = r[4] + (r[14] << 4), o = a & (RAM_SIZE - 1u), span = r[5] - r[14];
        u32 lo = r[14], hi = r[5], mid = r[7], key = r[0], m = 0, up = 0, st[2 * 20];
        why = WCF_D_MEMORY;     /* 2^19 entries at most, both ends below 2^31: r14 < r5 and no sum wraps, so every half lies
                                 * between them, in the table */
        if (UNLIKELY(!MEM_RAM(a) || span - 1u >= 0x80000u || (lo | hi) > 0x7FFFFFFFu || o + (span << 4) > RAM_SIZE)) goto decline;
        const uintptr_t tab = (uintptr_t)(g_ram_arr + o) - ((uintptr_t)lo << 4);
        while (hi - lo != 1u) {
            st[2 * m] = lo;
            st[2 * m + 1] = hi;
            m++;
            mid = (hi + lo) >> 1;
            key = wcf_rd((const u8 *)(tab + ((uintptr_t)mid << 4)));
            if (want >= key) { lo = mid; up++; }
            else hi = mid;
        }
        const s32 cost = (s32)(17u * m + up) + 6 + WCF_PLANT(3);
        why = WCF_D_SLICE;
        if (NOFIT(c->slice_left < cost) && !WCF_PLANT(1)) goto decline;
        why = WCF_D_DETECTOR;
        if (UNLIKELY(m && !idle_resets(c, BS_BODY))) goto decline;
        WCF_REF(cost);
        if (m) {
            const u32 j = idle_after(c, BS_BODY, m);
            if (j) {
                const u32 *const v = st + 2 * (j - 1u), was = (v[-1] + v[-2]) >> 1;
                c->idle_snap[14] = v[0];
                c->idle_snap[5] = v[1];
                c->idle_snap[3] = v[1] - v[0] - 1u;
                c->idle_snap[2] = 0;
                c->idle_snap[7] = was ^ (u32)WCF_PLANT(2);
                c->idle_snap[0] = wcf_rd((const u8 *)(tab + ((uintptr_t)was << 4)));
                c->idle_snap[16] |= 1u;
            }
        }
        r[0] = key;
        r[2] = 0;
        if (!WCF_PLANT(5)) r[3] = 0;
        r[5] = hi;
        if (!WCF_PLANT(4)) r[7] = mid;
        r[14] = lo;
        SET_T(c, 0);
        WCX(wcf_answer(WCF_W_BSEARCH, 0, WCF_CELL(WCF_W_BSEARCH, 0, 0, m), m + 1u, cost); wcf_fam(WCF_W_BSEARCH, cost);)
        WCF_CMP(WCF_W_BSEARCH, WCF_CELL(WCF_W_BSEARCH, 0, 0, m), 0x8C03FEECu, c->slice_left - cost, cost);
        WCF_EXIT(GN_BSEARCH, 0x8C03FEECu, cost);
    }
decline:
    WCF_DECL(WCF_W_BSEARCH, 0, why);
steps:;
    RECOMP_MUSTTAIL return gn_bsearch_steps(c);
}

/* ---- 0x8C09133E: per-object visibility loop (16-byte entries at r12) ------
 *
 * For each entry: skip it unless its flags (s16 at +2) are negative with bit
 * 0 clear; else look up its model record (word at +8 -> s16 index into the
 * table at [[8C79A30C]+4], 20 bytes each), pick the radius fr12, and test the
 * centre against (fr14, fr13, fr15) with the leaf at 0x8C09105A (bsr):
 *
 *   8C09105A  fmov.s @r4+,fr8 ; fsub fr8,fr4 ; fmov.s @r4+,fr9 ; fmov fr4,fr3 ;
 *             fmul fr3,fr4 ; fcmp/gt fr7,fr4 ; bt/s 8C091082 ; fmov.s @r4,fr10
 *   8C09106A  fsub fr9,fr5 ; fmov fr5,fr0 ; fmac fr0,fr5,fr4 ; fcmp/gt fr7,fr4 ;
 *             bt 8C091082
 *   8C091074  (the same with fr6, fr10) ; bt 8C091082
 *   8C09107E  rts ; mov #1,r0
 *   8C091082  mov #0,r0 ; rts ; nop
 *
 * Culled entries stay native; a visible one leaves at 0x8C091416 (its
 * processing calls other functions). Every branch is forward except the
 * loop's bra at 0x8C0914C2. Needs FPSCR.PR = SZ = 0. Two hashed ranges: the
 * loop with its literal pool, and the leaf. The entries that are too far, in
 * one pass: rt_far (routines.h). */
#define CL_TOP 0x8C09133Eu

void gn_cull(Sh4 *restrict c) {
    const s32 left0 = c->slice_left;
    if (UNLIKELY(c->fpscr & (FPSCR_PR | FPSCR_SZ))) { sh4_step1(c); return; }
    s32 left = left0;
    u32 pc = c->pc;
    u32 *const r = c->r, *const fr = c->fr;
    const u32 gen = c->code_gen;
    switch (pc) {
    case 0x8C0914BAu: goto step;
    case 0x8C0914BEu: goto step_test;
    case 0x8C0914C2u: goto step_bra;
    default: break;
    }
    for (;;) {
        if (RT_ON(RTN_NEAR) && !TEST_EXIT()) {
            const s32 n = rt_far(c, left, &pc);
            RT_NOTE(RTN_NEAR, (u32)n);
            if (n) {
                left -= n;
                RT_CMP(RTN_NEAR, c, pc, left);
                if (pc != CL_TOP) goto out;
            }
        }
        /* 0x8C09133E: mov.w @(2,r12),r0 ; mov r0,r4 ; cmp/pz r4 ; bf 8C09134A */
        SEG(CL_TOP, 4);
        r[0] = gn_sext16(mem_read16(r[12] + 2u));
        r[4] = r[0];
        left -= 4;
        if ((s32)r[4] >= 0) {
            SET_T(c, 1);
            SEG(0x8C091346u, 2);                    /* bra 8C0914BA ; nop */
            left -= 2;
            goto step;
        }
        SET_T(c, 0);
        /* 0x8C09134A: mov #1,r2 ; tst r4,r2 ; bt 8C091354 */
        SEG(0x8C09134Au, 3);
        r[2] = 1;
        left -= 3;
        if (r[4] & 1u) {
            SET_T(c, 0);
            SEG(0x8C091350u, 2);                    /* bra 8C0914BA ; nop */
            left -= 2;
            goto step;
        }
        SET_T(c, 1);
        /* 0x8C091354 .. 0x8C091380 (bt/s 8C091388 ; mov r0,r4): 23 */
        SEG(0x8C091354u, 23);
        r[11] = mem_read32(r[12] + 8u);
        r[3] = 0x8C79A30Cu;                         /* literal pool (hashed) */
        r[2] = gn_sext16(mem_read16(r[11]));
        r[1] = 0x00007FFFu;                         /* mov #-128 ; shll8 ; not */
        r[10] = mem_read32(r[3]);
        r[2] = (r[2] & 0xFFFFu) & r[1];
        r[10] = mem_read32(r[10] + 4u);
        r[0] = r[2];
        r[2] = ((r[2] << 2) + r[0]) << 2;
        r[10] += r[2];
        r[2] = 2;
        r[4] &= r[2];
        c->mem_stores++;
        (void)mem_w32(r[15], r[4]);                 /* mov.l r4,@r15 */
        if (STOP_NOW()) { pc = 0x8C091378u; left -= 18; goto out; }
        r[0] = gn_sext16(mem_read16(r[10] + 2u));
        r[3] = r[0];
        {
            const int t = (r[8] & r[3]) == 0;
            SET_T(c, t);
            r[4] = r[0];
            left -= 23;
            if (!t) {
                /* 0x8C091382: mov #4,r0 ; bra 8C091398 ; fmov.s @(r0,r10),fr12 */
                SEG(0x8C091382u, 3);
                r[0] = 4;
                fr[12] = mem_read32(r[10] + 4u);
                left -= 3;
                goto l_flag4;
            }
        }
        /* 0x8C091388: mov #2,r2 ; tst r4,r2 ; bt 8C091394 */
        SEG(0x8C091388u, 3);
        r[2] = 2;
        left -= 3;
        if (r[4] & 2u) {
            SET_T(c, 0);
            /* 0x8C09138E: mova 8C0913E8,r0 ; bra 8C0913A6 ; fmov.s @r0,fr12 */
            SEG(0x8C09138Eu, 3);
            r[0] = 0x8C0913E8u;
            fr[12] = mem_read32(r[0]);
            left -= 3;
            goto l_visible;
        }
        SET_T(c, 1);
        /* 0x8C091394: mova 8C0913EC,r0 ; fmov.s @r0,fr12 */
        SEG(0x8C091394u, 2);
        r[0] = 0x8C0913ECu;
        fr[12] = mem_read32(r[0]);
        left -= 2;
    l_flag4: /* 0x8C091398: mov #4,r3 ; tst r3,r4 ; bt 8C0913AA */
        SEG(0x8C091398u, 3);
        r[3] = 4;
        left -= 3;
        if (r[4] & 4u) {
            SET_T(c, 0);
            /* 0x8C09139E: mov.l #8C1C0E18,r2 ; mov.l @r2,r1 ; tst r1,r1 ; bf 8C0913AA */
            SEG(0x8C09139Eu, 4);
            r[2] = 0x8C1C0E18u;
            r[1] = mem_read32(r[2]);
            left -= 4;
            if (r[1] == 0) { SET_T(c, 1); goto l_visible; }
            SET_T(c, 0);
        } else {
            SET_T(c, 1);
        }
        /* 0x8C0913AA: mov.l @r15,r3 ; tst r3,r3 ; bf 8C091400 */
        SEG(0x8C0913AAu, 3);
        r[3] = mem_read32(r[15]);
        left -= 3;
        if (r[3] != 0) {
            SET_T(c, 0);
            /* 0x8C091400: mov.l @(12,r12),r4 ; fmov fr14,fr4 ; add #12,r4 ;
             * fmov fr12,fr7 ; fmov fr15,fr6 ; fmov fr13,fr5 */
            SEG(0x8C091400u, 6);
            r[4] = mem_read32(r[12] + 12u);
            fr[4] = fr[14];
            r[4] += 12;
            fr[7] = fr[12];
            fr[6] = fr[15];
            fr[5] = fr[13];
            left -= 6;
        } else {
            SET_T(c, 1);
            /* 0x8C0913B0: fmov fr14,fr4 ; mov r11,r4 ; fmov fr13,fr5 ;
             * fmov fr12,fr7 ; fmov fr15,fr6 ; bra 8C09140C ; add #8,r4 */
            SEG(0x8C0913B0u, 7);
            fr[4] = fr[14];
            r[4] = r[11];
            fr[5] = fr[13];
            fr[7] = fr[12];
            fr[6] = fr[15];
            r[4] += 8;
            left -= 7;
        }
        /* 0x8C09140C: bsr 8C09105A ; nop */
        SEG(0x8C09140Cu, 2);
        c->pr = 0x8C091410u;
        left -= 2;
        /* 0x8C09105A: 8 */
        SEG(0x8C09105Au, 8);
        {
            const u32 f8 = mem_read32(r[4]);
            r[4] += 4;
            fr[8] = f8;
            fr[4] = f2u(FCANON(u2f(fr[4]) - u2f(f8)));
            fr[9] = mem_read32(r[4]);
            r[4] += 4;
            fr[3] = fr[4];
            fr[4] = f2u(FCANON(u2f(fr[4]) * u2f(fr[3])));
            const int t = u2f(fr[4]) > u2f(fr[7]);
            SET_T(c, t);
            fr[10] = mem_read32(r[4]);
            left -= 8;
            if (t) goto l_zero;
        }
        /* 0x8C09106A: 5 */
        SEG(0x8C09106Au, 5);
        fr[5] = f2u(FCANON(u2f(fr[5]) - u2f(fr[9])));
        fr[0] = fr[5];
        fr[4] = f2u(FCANON(u2f(fr[0]) * u2f(fr[5]) + u2f(fr[4])));
        left -= 5;
        if (u2f(fr[4]) > u2f(fr[7])) { SET_T(c, 1); goto l_zero; }
        SET_T(c, 0);
        /* 0x8C091074: 5 */
        SEG(0x8C091074u, 5);
        fr[6] = f2u(FCANON(u2f(fr[6]) - u2f(fr[10])));
        fr[0] = fr[6];
        fr[4] = f2u(FCANON(u2f(fr[0]) * u2f(fr[6]) + u2f(fr[4])));
        left -= 5;
        if (u2f(fr[4]) > u2f(fr[7])) { SET_T(c, 1); goto l_zero; }
        SET_T(c, 0);
        /* 0x8C09107E: rts ; mov #1,r0 */
        SEG(0x8C09107Eu, 2);
        r[0] = 1;
        left -= 2;
        goto l_ret;
    l_zero: /* 0x8C091082: mov #0,r0 ; rts ; nop */
        SEG(0x8C091082u, 3);
        r[0] = 0;
        left -= 3;
    l_ret: /* back at pr = 0x8C091410: mov r0,r4 */
        SEG(0x8C091410u, 1);
        r[4] = r[0];
        left -= 1;
        goto l_test;
    l_visible: /* 0x8C0913A6: bra 8C091412 ; mov r8,r4 */
        SEG(0x8C0913A6u, 2);
        r[4] = r[8];
        left -= 2;
    l_test: /* 0x8C091412: tst r4,r4 ; bt 8C0914BA */
        SEG(0x8C091412u, 2);
        left -= 2;
        if (r[4] != 0) { SET_T(c, 0); pc = 0x8C091416u; goto out; }
        SET_T(c, 1);
    step: /* 0x8C0914BA: add #-1,r9 ; add #16,r12 */
        SEG(0x8C0914BAu, 2);
        r[9] -= 1;
        r[12] += 16;
        left -= 2;
    step_test: /* 0x8C0914BE: cmp/pz r9 ; bf 8C0914C6 */
        SEG(0x8C0914BEu, 2);
        left -= 2;
        if ((s32)r[9] < 0) { SET_T(c, 0); pc = 0x8C0914C6u; goto out; }
        SET_T(c, 1);
    step_bra: /* 0x8C0914C2: bra 8C09133E ; nop */
        SEG(0x8C0914C2u, 2);
        left -= 2;
        BACK(CL_TOP, 0x8C0914C2u);
    }
out:
    GN_EXIT(GN_CULL);
}

/* ---- 0x8C0565A4: vertex normals, add each face normal to vertex r6 --------
 *
 *   8C0565A4  extu.w r9,r9 ; cmp/eq r9,r6 ; bt 8C0565B6
 *   8C0565AA  extu.w r12,r2 ; cmp/eq r2,r6 ; bt 8C0565B6
 *   8C0565B0  extu.w r11,r2 ; cmp/eq r2,r6 ; bf 8C0565DC
 *   8C0565B6  fr4 += fr5 ; [r14+0,4,8] += [r13+0,4,8] (fmov.s/fadd/fmov.s)
 *   8C0565DC  mov r12,r9 ; mov.l @(4,r15),r3 ; mov r11,r12 ; add #1,r8 ;
 *             mov.w @r5+,r11 ; cmp/ge r3,r8 ; bf/s 8C0565A4 ; add #12,r13
 *
 * Needs FPSCR.PR = SZ = 0. */
#define NM_HEAD 0x8C0565A4u
#define NM_HIT  0x8C0565B6u
#define NM_NEXT 0x8C0565DCu

static void gn_normals(Sh4 *restrict c) {
    const s32 left0 = c->slice_left;
    if (UNLIKELY(c->fpscr & (FPSCR_PR | FPSCR_SZ))) { sh4_step1(c); return; }
    s32 left = left0;
    u32 pc = c->pc;
    u32 *const r = c->r, *const fr = c->fr;
    const u32 gen = c->code_gen;
    if (pc == NM_NEXT) goto next;
    if (pc == NM_HIT) goto hit;
    for (;;) {
        SEG(NM_HEAD, 3);
        r[9] &= 0xFFFFu;
        left -= 3;
        if (r[6] == r[9]) { SET_T(c, 1); goto hit; }
        SET_T(c, 0);
        SEG(0x8C0565AAu, 3);
        r[2] = r[12] & 0xFFFFu;
        left -= 3;
        if (r[6] == r[2]) { SET_T(c, 1); goto hit; }
        SET_T(c, 0);
        SEG(0x8C0565B0u, 3);
        r[2] = r[11] & 0xFFFFu;
        left -= 3;
        if (r[6] != r[2]) { SET_T(c, 0); goto next; }
        SET_T(c, 1);
    hit:
        SEG(NM_HIT, 19);
        fr[2] = mem_read32(r[14]);
        r[0] = 4;
        fr[3] = mem_read32(r[13]);
        r[1] = r[0] + r[13];
        fr[4] = f2u(FCANON(u2f(fr[4]) + u2f(fr[5])));
        fr[2] = f2u(FCANON(u2f(fr[2]) + u2f(fr[3])));
        c->mem_stores++;
        (void)mem_w32(r[14], fr[2]);
        if (STOP_NOW()) { pc = 0x8C0565C6u; left -= 8; goto out; }
        fr[2] = mem_read32(r[0] + r[14]);
        fr[3] = mem_read32(r[1]);
        fr[2] = f2u(FCANON(u2f(fr[2]) + u2f(fr[3])));
        c->mem_stores++;
        (void)mem_w32(r[0] + r[14], fr[2]);
        if (STOP_NOW()) { pc = 0x8C0565CEu; left -= 12; goto out; }
        r[0] = 8;
        r[1] = r[0] + r[13];
        fr[2] = mem_read32(r[0] + r[14]);
        fr[3] = mem_read32(r[1]);
        fr[2] = f2u(FCANON(u2f(fr[2]) + u2f(fr[3])));
        c->mem_stores++;
        (void)mem_w32(r[0] + r[14], fr[2]);
        if (STOP_NOW()) { pc = 0x8C0565DCu; left -= 19; goto out; }
        left -= 19;
    next:
        SEG(NM_NEXT, 8);
        r[9] = r[12];
        r[3] = mem_read32(r[15] + 4u);
        r[12] = r[11];
        r[8] += 1;
        r[11] = gn_sext16(mem_read16(r[5]));
        r[5] += 2;
        {
            const int t = (s32)r[8] >= (s32)r[3];
            SET_T(c, t);
            r[13] += 12;
            left -= 8;
            if (t) { pc = 0x8C0565ECu; goto out; }
        }
        BACK(NM_HEAD, 0x8C0565E8u);
    }
out:
    GN_EXIT(GN_NORMALS);
}

/* ---- 0x8C056678: is node r5 in the subtree of r4? (recursive, counts) -----
 *
 *   8C056678  push r14 ; r14 = r5 ; push r13 ; r13 = r4 ; push r12 ;
 *             cmp/eq r14,r13 ; push pr ; bt/s 8C0566B4 ; r12 = r6
 *   8C05668A  [r12] += 1 ; r4 = [r13+44] (child) ; tst ; bt 8C0566A2
 *   8C056696  r6 = r12 ; bsr 8C056678 ; r5 = r14
 *   8C05669C  r4 = r0 ; cmp/eq r14,r4 ; bt 8C0566B4
 *   8C0566A2  r4 = [r13+48] (sibling) ; tst ; bt 8C0566B8
 *   8C0566A8  r6 = r12 ; bsr 8C056678 ; r5 = r14
 *   8C0566AE  r4 = r0 ; cmp/eq r14,r4 ; bf 8C0566B8
 *   8C0566B4  bra 8C0566BA ; r0 = r14
 *   8C0566B8  r0 = 0
 *   8C0566BA  pop pr ; pop r12 ; pop r13 ; rts ; pop r14
 *
 * The recursion runs on the real SH-4 stack: the block follows the PC, and
 * a return to an address other than the two call sites leaves. No branch is
 * backward, so idle_check is never involved. A whole search from its first
 * node: rt_tree (routines.h), which returns to pr like the routine. */
#define TR_ENTRY 0x8C056678u
#define TR_RET1  0x8C05669Cu
#define TR_RET2  0x8C0566AEu

static void gn_tree(Sh4 *restrict c) {
    const s32 left0 = c->slice_left;
    s32 left = left0;
    u32 pc = c->pc;
    u32 *const r = c->r;
    const u32 gen = c->code_gen;
    if (pc == TR_RET1) goto ret1;
    if (pc == TR_RET2) goto ret2;
    if (RT_ON(RTN_TREE) && !TEST_EXIT()) {
        const s32 n = rt_tree(c, left);
        RT_NOTE(RTN_TREE, (u32)n);
        if (n) {
            left -= n;
            pc = c->pr;
            RT_CMP(RTN_TREE, c, pc, left);
            if (pc == TR_RET1) goto ret1;
            if (pc == TR_RET2) goto ret2;
            goto out;
        }
    }
    for (;;) {
    entry:
        SEG(TR_ENTRY, 9);
        r[15] -= 4;
        c->mem_stores++;
        (void)mem_w32(r[15], r[14]);
        if (STOP_NOW()) { pc = 0x8C05667Au; left -= 1; goto out; }
        r[14] = r[5];
        r[15] -= 4;
        c->mem_stores++;
        (void)mem_w32(r[15], r[13]);
        if (STOP_NOW()) { pc = 0x8C05667Eu; left -= 3; goto out; }
        r[13] = r[4];
        r[15] -= 4;
        c->mem_stores++;
        (void)mem_w32(r[15], r[12]);
        if (STOP_NOW()) { pc = 0x8C056682u; left -= 5; goto out; }
        {
            const int t = r[13] == r[14];
            SET_T(c, t);
            r[15] -= 4;
            c->mem_stores++;
            (void)mem_w32(r[15], c->pr);
            if (STOP_NOW()) { pc = 0x8C056686u; left -= 7; goto out; }
            r[12] = r[6];
            left -= 9;
            if (t) goto found;
        }
        /* 0x8C05668A: mov.l @r12,r2 ; add #1,r2 ; mov.l r2,@r12 ;
         * mov.l @(44,r13),r4 ; tst r4,r4 ; bt 8C0566A2 */
        SEG(0x8C05668Au, 6);
        r[2] = mem_read32(r[12]) + 1u;
        c->mem_stores++;
        (void)mem_w32(r[12], r[2]);
        if (STOP_NOW()) { pc = 0x8C056690u; left -= 3; goto out; }
        r[4] = mem_read32(r[13] + 44u);
        left -= 6;
        if (r[4] != 0) {
            SET_T(c, 0);
            SEG(0x8C056696u, 3);                    /* mov r12,r6 ; bsr ; mov r14,r5 */
            r[6] = r[12];
            c->pr = TR_RET1;
            r[5] = r[14];
            left -= 3;
            continue;
        }
        SET_T(c, 1);
    sibling:
        /* 0x8C0566A2: mov.l @(48,r13),r4 ; tst r4,r4 ; bt 8C0566B8 */
        SEG(0x8C0566A2u, 3);
        r[4] = mem_read32(r[13] + 48u);
        left -= 3;
        if (r[4] == 0) { SET_T(c, 1); goto notfound; }
        SET_T(c, 0);
        SEG(0x8C0566A8u, 3);                        /* mov r12,r6 ; bsr ; mov r14,r5 */
        r[6] = r[12];
        c->pr = TR_RET2;
        r[5] = r[14];
        left -= 3;
        goto entry;
    ret1: /* 0x8C05669C: mov r0,r4 ; cmp/eq r14,r4 ; bt 8C0566B4 */
        SEG(TR_RET1, 3);
        r[4] = r[0];
        left -= 3;
        if (r[4] == r[14]) { SET_T(c, 1); goto found; }
        SET_T(c, 0);
        goto sibling;
    ret2: /* 0x8C0566AE: mov r0,r4 ; cmp/eq r14,r4 ; bf 8C0566B8 */
        SEG(TR_RET2, 3);
        r[4] = r[0];
        left -= 3;
        if (r[4] != r[14]) { SET_T(c, 0); goto notfound; }
        SET_T(c, 1);
    found: /* 0x8C0566B4: bra 8C0566BA ; mov r14,r0 */
        SEG(0x8C0566B4u, 2);
        r[0] = r[14];
        left -= 2;
        goto pop;
    notfound: /* 0x8C0566B8: mov #0,r0 */
        SEG(0x8C0566B8u, 1);
        r[0] = 0;
        left -= 1;
    pop: /* 0x8C0566BA: lds.l @r15+,pr ; mov.l @r15+,r12 ; mov.l @r15+,r13 ;
          * rts ; mov.l @r15+,r14 */
        SEG(0x8C0566BAu, 5);
        c->pr = mem_read32(r[15]);
        r[15] += 4;
        r[12] = mem_read32(r[15]);
        r[15] += 4;
        r[13] = mem_read32(r[15]);
        r[15] += 4;
        r[14] = mem_read32(r[15]);
        r[15] += 4;
        pc = c->pr;
        left -= 5;
        if (pc == TR_RET1) goto ret1;
        if (pc == TR_RET2) goto ret2;
        goto out;
    }
out:
    GN_EXIT(GN_TREE);
}

/* ---- 0x8C089738: the place on a path at a given distance --------------------
 *
 * The routine up to 0x8C0897FA, where the loop over the segments ends: its
 * entry, for a closed path the wrap of the distance, and the loop (rt_path_in,
 * rt_path_wrap and rt_path_walk, routines.h). Only at the entry: the places
 * after it are targets of direct links. Where one of the three declines, the
 * generated code goes on. Four hashed ranges: this part with its literal pool,
 * and the three functions of the wrap. */
#define PATH_PART(fn) do { \
    const s32 n_ = TEST_EXIT() ? 0 : fn(c, left, &pc); \
    RT_NOTE(RTN_PATH, (u32)n_); \
    if (!n_) goto out; \
    left -= n_; \
    RT_CMP(RTN_PATH, c, pc, left); \
} while (0)
static void gn_path(Sh4 *restrict c) {
    const s32 left0 = c->slice_left;
    s32 left = left0;
    u32 pc = c->pc;
    PATH_PART(rt_path_in);
    if (pc == RT_PATH_WRAP) PATH_PART(rt_path_wrap);
    if (pc != RT_PATH_NONE) PATH_PART(rt_path_walk);
out:
    GN_EXIT(GN_PATH);
}

/* ---- 0x8C09190C, 0x8C091928: does an object stay? (rt_range, routines.h) ---- */
#define GN_RANGE_BODY(c, outer) \
    const s32 left0 = c->slice_left; \
    s32 left = left0; \
    u32 pc = (outer) ? RT_RANGE_OUTER : RT_RANGE_INNER; \
    const s32 n = TEST_EXIT() ? 0 : rt_range(c, left, &pc, outer); \
    RT_NOTE(RTN_RANGE, (u32)n); \
    if (n) { \
        left -= n; \
        RT_CMP(RTN_RANGE, c, pc, left); \
    } \
    GN_EXIT(GN_RANGE)
static void gn_range(Sh4 *restrict c) { GN_RANGE_BODY(c, 1); }
static void gn_range_in(Sh4 *restrict c) { GN_RANGE_BODY(c, 0); }

/* ---- 0x8C0342E0: every object against every other (rt_pairs, routines.h) ----
 *
 * The entry, and the places in RAM's mirror where the game's code comes back to
 * after a pair that rt_pairs left to it (rt_pairs_back). There the switch is
 * read here, not in the lookup: with the bit off the generated code goes on at
 * the real address. The hashed ranges: all of the pass's code with the four
 * routines and the two they call, and its literal pool. */
static void gn_pairs(Sh4 *restrict c) {
    const s32 left0 = c->slice_left;
    s32 left = left0;
    u32 pc = c->pc;
    const int back = pc != RT_PAIRS;
    if (back) pc = rt_pairs_back(c, pc);
    else RT_PASS(c);
    const s32 n = !RT_ON(RTN_PAIRS) || TEST_EXIT() ? 0 : RT_DO_PAIRS(c, left, &pc);
    RT_NOTE(RTN_PAIRS, (u32)n);
    left -= n;
    if (back && !n) {
        c->pc = pc;
        RECOMP_RET(c);
    }
    if (g_fast && rt_pairs_out(pc)) c->pr ^= RT_MIRROR;
    GN_EXIT(GN_PAIRS);
}

/* ---- 0x8C654DA0, 0x8C655560: a polygon header built, and handed to the library (rt_head, rt_hcopy, routines.h) ----
 *
 * Whole routines, back at pr. The call as the sprites make it is answered here; any other goes to the general form (the _any
 * block), and what that declines runs on in the interpreter as far as the next block. */
#define GN_WHOLE_BODY(c, fn, bit, id, other) \
    const s32 left = c->slice_left; \
    const s32 n = TEST_EXIT() ? 0 : fn(c, left); \
    if (UNLIKELY(!n)) other; \
    RT_NOTE(bit, (u32)n); \
    RT_CMP(bit, c, c->pr, left - n); \
    c->pc = c->pr; \
    c->slice_left = left - n; \
    NATIVE_INSNS(c, n); \
    GN_STAT(id, n); \
    RECOMP_RET(c)
#define GN_WHOLE(fn, rt, bit, id) \
    static __attribute__((noinline, cold)) void fn##_any(Sh4 *restrict c) { \
        GN_WHOLE_BODY(c, rt##_any, bit, id, { RT_NOTE(bit, 0u); sh4_step1(c); return; }); \
    } \
    static void fn(Sh4 *restrict c) { GN_WHOLE_BODY(c, rt, bit, id, RECOMP_MUSTTAIL return fn##_any(c)); }
GN_WHOLE(gn_head, rt_head, RTN_HEAD, GN_HEAD)
GN_WHOLE(gn_hcopy, rt_hcopy, RTN_HCOPY, GN_HCOPY)

/* ---- 0x8C63FA28, 0x8C63FA58, 0x8C605568: one item of the drawing state set (rt_state, routines.h) ----
 *
 * Whole calls too, for the three entries alike. What it declines runs on in the game's code, which calls the two above. */
static void gn_state(Sh4 *restrict c) {
    GN_WHOLE_BODY(c, rt_state, RTN_STATE, GN_STATE, { RT_NOTE(RTN_STATE, 0u); sh4_step1(c); return; });
}

/* ---- 0x8C63EEB4: a small sprite drawn (rt_sprite, routines.h) ---- */
static void gn_sprite(Sh4 *restrict c) {
    GN_WHOLE_BODY(c, rt_sprite, RTN_SPRITE, GN_SPRITE, { RT_NOTE(RTN_SPRITE, 0u); sh4_step1(c); return; });
}

/* ---- 0x8C02907A: the level's pieces that can move, made into collision triangles (rt_pieces, pieces.h) ----
 *
 * One entry, which nothing in the generated code jumps to directly but the function of the routine around it, when the list of pieces is
 * empty (a stage's first step). While the water is on that function is not used (recomp.c func_pick). After a piece that is left to the game the game's own code does
 * the rest of them: its loop's head and the places its calls come back to are targets of direct jumps, where no native may
 * stand (recomp.c links_build). */
static void gn_pieces(Sh4 *restrict c) {
    WA_WATCH(c, c->pc, WA_BEFORE);      /* (it may shorten the slice) */
    const s32 left0 = c->slice_left;
    s32 left = left0;
    u32 pc = c->pc;
    water_pass(c);
    const s32 n = TEST_EXIT() ? 0 : RT_DO_PIECES(c, left, &pc);
    WA_WATCH(c, pc, n ? WA_AFTER : WA_DECLINED);
    RT_NOTE(RTN_PIECES, (u32)n);
    left -= n;
    GN_EXIT(GN_PIECES);
}

/* ---- 0x8C63CD18, 0x8C63ABC0, 0x8C63AC54, 0x8C63C8AC, 0x8C63CAC6, 0x8C63C04E: the library's lights (lights.h) ----
 *
 * Whole routines, back at pr; only a corner's sums are left to the game's own loop where a light of another kind comes. */
#define GN_LIGHT(name, light) static void name(Sh4 *restrict c) { \
    const s32 left0 = c->slice_left; \
    s32 left = left0; \
    u32 pc = c->pr; \
    const s32 n = TEST_EXIT() ? 0 : RT_DO_LIGHTS(light, c, left, &pc); \
    RT_NOTE(RTN_LIGHTS, (u32)n); \
    left -= n; \
    GN_EXIT(GN_LIGHTS); \
}
GN_LIGHT(gn_lights_queue, lt_queue)
GN_LIGHT(gn_lights_reset, lt_reset)
GN_LIGHT(gn_lights_matrices, lt_matrices)
GN_LIGHT(gn_lights_distances, lt_distances)
GN_LIGHT(gn_lights_materials, lt_materials)
GN_LIGHT(gn_lights_corner, lt_corner)

#if KEYMIX_BUILT
/* The lookup itself reads the switches of these routines (RTN_PATH, RTN_RANGE, RTN_PAIRS, RTN_HEAD, RTN_HCOPY, RTN_STATE,
 * RTN_SPRITE, RTN_PIECES, RTN_LIGHTS). In a mixed run (core/keymix.h) it gives these doors instead, which read them at every call. */
#define KEYMIX_DOOR(fn, bit) static void fn##_door(Sh4 *c) { \
    if (RT_ON(bit)) RECOMP_MUSTTAIL return fn(c); \
    RECOMP_MUSTTAIL return keymix_behind(c); \
}
KEYMIX_DOOR(gn_path, RTN_PATH)
KEYMIX_DOOR(gn_range, RTN_RANGE)
KEYMIX_DOOR(gn_range_in, RTN_RANGE)
KEYMIX_DOOR(gn_pairs, RTN_PAIRS)
KEYMIX_DOOR(gn_head, RTN_HEAD)
KEYMIX_DOOR(gn_hcopy, RTN_HCOPY)
KEYMIX_DOOR(gn_state, RTN_STATE)
KEYMIX_DOOR(gn_sprite, RTN_SPRITE)
static void gn_pieces_door(Sh4 *c) { /* (KEYMIX_DOOR; the sheets of water have to know of every making) */
    if (g_routines & RTN_PIECES) RECOMP_MUSTTAIL return gn_pieces(c);
    water_pass(c);
    RECOMP_MUSTTAIL return keymix_behind(c);
}
KEYMIX_DOOR(gn_lights_queue, RTN_LIGHTS)
KEYMIX_DOOR(gn_lights_reset, RTN_LIGHTS)
KEYMIX_DOOR(gn_lights_matrices, RTN_LIGHTS)
KEYMIX_DOOR(gn_lights_distances, RTN_LIGHTS)
KEYMIX_DOOR(gn_lights_materials, RTN_LIGHTS)
KEYMIX_DOOR(gn_lights_corner, RTN_LIGHTS)
#define GN_LIGHT_DOOR(fn) {fn, fn##_door}
#else
#define GN_LIGHT_DOOR(fn) {fn, NULL}
#endif
/* the lights' natives, each with its door; the place in this list, or -1 */
static const struct { RecompFn fn, door; } k_gn_light[] = {GN_LIGHT_DOOR(gn_lights_corner), GN_LIGHT_DOOR(gn_lights_materials),
    GN_LIGHT_DOOR(gn_lights_distances), GN_LIGHT_DOOR(gn_lights_matrices), GN_LIGHT_DOOR(gn_lights_reset), GN_LIGHT_DOOR(gn_lights_queue)};
static int gn_light(RecompFn fn) {
    for (int i = 0; i < (int)(sizeof k_gn_light / sizeof k_gn_light[0]); i++) if (k_gn_light[i].fn == fn) return i;
    return -1;
}

#if KEYMIX_BUILT && defined(SA_STAMPS)
/* ---- 0x8C0519C0, called at 0x8C0986F6: a clock around the level's task --------------------------------------------
 * The task that draws the level's own geometry, as the walk over the tasks calls it. Not a native: its entry and the
 * instruction after the call get a door that reads the stamps' clock (where.h; the hardware test and a host test build)
 * and goes on with the block behind it. The walk comes back there after every task, so the stack pointer says whose
 * return it is. A call that never comes back (a level that ends in it) is dropped at the next one. */
#define LEVEL_TASK 0x8C0519C0u
#define LEVEL_BACK 0x8C0986FAu
static struct { u32 t0, sp; int open; } g_lvl;
static void gn_level_in(Sh4 *c) {
    g_lvl.open = STAMP_ON() && c->pr == LEVEL_BACK;
    if (g_lvl.open) { g_lvl.sp = c->r[15]; g_lvl.t0 = stamp_now(); }
    RECOMP_MUSTTAIL return keymix_behind(c);
}
static void gn_level_out(Sh4 *c) {
    if (UNLIKELY(g_lvl.open) && c->r[15] == g_lvl.sp) {
        g_lvl.open = 0;
        g_sfield.lvl_t += stamp_now() - g_lvl.t0;
        g_sfield.n_lvl++;
    }
    RECOMP_MUSTTAIL return keymix_behind(c);
}
#endif

/* ---- table ---------------------------------------------------------------- */

typedef struct GameNativeBlock {
    u32 pc;         /* entry PC */
    u32 lo;         /* first code byte the block depends on */
    u32 bytes;      /* any number of 256-byte chunks (recomp_code_ok) */
    u32 hash;       /* FNV-1a of those bytes */
    RecompFn fn;
    u32 lo2, bytes2, hash2; /* optional second range (a called leaf); bytes2 = 0: none */
    u32 lo3, bytes3, hash3; /* optional third range; bytes3 = 0: none */
    u32 lo4, bytes4, hash4; /* optional fourth range; bytes4 = 0: none */
} GameNativeBlock;

#define CULL_RANGES 0x8C09133Eu, 0x188u, 0x3EDC2C7Eu
#define CULL_LEAF   0x8C09105Au, 0x2Eu, 0x9823BA7Au
/* gn_range: the routine, the leaf, its literal pool */
#define RANGE_CODE(fn) 0x8C09190Cu, 0xC6u, 0xB8344DD0u, fn, CULL_LEAF, 0x8C091A00u, 0x18u, 0xD6BC08F9u
/* gn_pairs: 0x8C03339E to the pass's last instruction, its literal pool; PAIRS_AT: a place in the mirror it comes back to */
#define PAIRS_CODE 0x8C03339Eu, 0xF7Eu, 0xD66C4C09u, gn_pairs, 0x8C034440u, 0x28u, 0xBD27CE07u
#define PAIRS_AT(at) {0x0C030000u + (at), PAIRS_CODE}
/* a polygon header: the build with its literal pools and jump tables, and the copy */
#define HEAD_CODE   0x8C654DA0u, 0x7ACu, 0x70385383u
#define HCOPY_CODE  0x8C655560u, 0x2C8u, 0x89D254A9u
/* gn_vmuwait: the 8-byte loop at h, the status call + its literal, the leaf + its literal */
#define VW_LOOP(h)  {(h), (h), 0x8u, 0x754DC2B9u, gn_vmuwait, 0x8C603324u, 0x108u, 0xE0A79A86u, \
                     0x8C647BE4u, 0x70u, 0xCE9FA932u}

/* Sorted by pc. */
static const GameNativeBlock k_gn[] = {
    PAIRS_AT(0x3F36u), PAIRS_AT(0x3F4Eu), PAIRS_AT(0x3F6Au), PAIRS_AT(0x3F86u), PAIRS_AT(0x3FA2u), PAIRS_AT(0x3FBEu),
    PAIRS_AT(0x3FDAu), PAIRS_AT(0x3FF6u), PAIRS_AT(0x4012u), PAIRS_AT(0x4048u), PAIRS_AT(0x4064u), PAIRS_AT(0x4080u),
    PAIRS_AT(0x409Cu), PAIRS_AT(0x40B8u), PAIRS_AT(0x40D4u), PAIRS_AT(0x41A2u), PAIRS_AT(0x41E4u), PAIRS_AT(0x4224u),
    PAIRS_AT(0x428Cu),
    VW_LOOP(0x8C010B42u),
    VW_LOOP(0x8C0114A4u),
    VW_LOOP(0x8C0114D8u),
    VW_LOOP(0x8C01150Cu),
    VW_LOOP(0x8C01153Cu),
    VW_LOOP(0x8C011580u),
    VW_LOOP(0x8C0115AAu),
    VW_LOOP(0x8C0115BEu),
    VW_LOOP(0x8C0115E8u),
    VW_LOOP(0x8C011A68u),
    VW_LOOP(0x8C011D30u),
    VW_LOOP(0x8C011FFEu),
    {0x8C028C5Eu, 0x8C028C5Eu, 0x14u, 0xA2DC4875u, gn_listd, 0, 0, 0},
    {0x8C028C6Au, 0x8C028C5Eu, 0x14u, 0xA2DC4875u, gn_listd, 0, 0, 0},
    /* 0x8C028EC2's loops (gn_cwa, gn_cwb: the old searches gn_lista 8C028FA6 +0x40 DE867787 and gn_listb 8C02901C
     * +0x4C 4BB028B2 inside them; entered where those were) */
    {0x8C028FA6u, 0x8C028F6Au, 0x9Au, 0x2E3C60AEu, gn_cwa, 0, 0, 0},
    {0x8C028FE0u, 0x8C028F6Au, 0x9Au, 0x2E3C60AEu, gn_cwa, 0, 0, 0},
    {0x8C02901Cu, 0x8C029010u, 0x6Au, 0x6632F4AAu, gn_cwb, 0, 0, 0},
    {0x8C029060u, 0x8C029010u, 0x6Au, 0x6632F4AAu, gn_cwb, 0, 0, 0},
    {0x8C02907Au, 0x8C02907Au, 0x172u, 0xC60AB270u, gn_pieces, 0x8C028666u, 0x556u, 0x9A3ED8B7u, 0x8C02CEF4u, 0x15Cu, 0x03139F96u,
     0x8C638E0Cu, 0x19ACu, 0xAC602D77u}, /* (the loop; the walk, a model's sets, the points; the pools and lists; the matrix library) */
    {0x8C029B58u, 0x8C029B58u, 0x4Eu, 0xF77B9942u, gn_liste, 0, 0, 0},
    {0x8C029BA0u, 0x8C029B58u, 0x4Eu, 0xF77B9942u, gn_liste, 0, 0, 0},
    {0x8C02D2EEu, 0x8C02D2EEu, 0x10u, 0xD6016BC7u, gn_listc, 0, 0, 0},
    {0x8C02D2F4u, 0x8C02D2EEu, 0x10u, 0xD6016BC7u, gn_listc, 0, 0, 0},
    {0x8C0342E0u, PAIRS_CODE},
    {0x8C03FEC6u, 0x8C03FEC6u, 0x26u, 0xDFD35BA8u, gn_bsearch, 0, 0, 0},
    {0x8C03FEE0u, 0x8C03FEC6u, 0x26u, 0xDFD35BA8u, gn_bsearch, 0, 0, 0},
    {0x8C04C5E0u, 0x8C04C5E0u, 0x98u, 0xDDDFAB87u, gn_prs, 0, 0, 0},
    {0x8C04C5F4u, 0x8C04C5E0u, 0x98u, 0xDDDFAB87u, gn_prs, 0, 0, 0},
    {0x8C04C5FAu, 0x8C04C5E0u, 0x98u, 0xDDDFAB87u, gn_prs, 0, 0, 0},
    {0x8C04C63Cu, 0x8C04C5E0u, 0x98u, 0xDDDFAB87u, gn_prs, 0, 0, 0},
    {0x8C04C64Au, 0x8C04C5E0u, 0x98u, 0xDDDFAB87u, gn_prs, 0, 0, 0},
    {0x8C051794u, 0x8C051794u, 0x06u, 0x0B1DFE75u, gn_poll, 0, 0, 0},
#if KEYMIX_BUILT && defined(SA_STAMPS)
    {LEVEL_TASK, LEVEL_TASK, 0x18u, 0xCF521FF7u, gn_level_in, 0, 0, 0},
#endif
    VW_LOOP(0x8C053AD4u),
    {0x8C055E54u, 0x8C055E54u, 0x16u, 0xA4691F6Eu, gn_lerp, 0, 0, 0},
    {0x8C0565A4u, 0x8C0565A4u, 0x48u, 0xD278A88Bu, gn_normals, 0, 0, 0},
    {0x8C0565B6u, 0x8C0565A4u, 0x48u, 0xD278A88Bu, gn_normals, 0, 0, 0},
    {0x8C0565DCu, 0x8C0565A4u, 0x48u, 0xD278A88Bu, gn_normals, 0, 0, 0},
    {0x8C056678u, 0x8C056678u, 0x4Cu, 0x011E925Fu, gn_tree, 0, 0, 0},
    {0x8C05669Cu, 0x8C056678u, 0x4Cu, 0x011E925Fu, gn_tree, 0, 0, 0},
    {0x8C0566AEu, 0x8C056678u, 0x4Cu, 0x011E925Fu, gn_tree, 0, 0, 0},
    {0x8C057C1Cu, 0x8C057C1Cu, 0x10u, 0x1D707EDDu, gn_keys, 0, 0, 0},
    {0x8C057C26u, 0x8C057C1Cu, 0x10u, 0x1D707EDDu, gn_keys, 0, 0, 0},
    {0x8C089738u, 0x8C089738u, 0xC2u, 0x509A8DBFu, gn_path, 0x8C0566C4u, 0xC0u, 0x8F9E500Du, 0x8C10D0D8u, 0x50u, 0x04AD0B99u,
     0x8C10E698u, 0x60u, 0x2EAFA2CDu},
    {0x8C09133Eu, CULL_RANGES, gn_cull, CULL_LEAF},
    {0x8C0914BAu, CULL_RANGES, gn_cull, CULL_LEAF},
    {0x8C0914BEu, CULL_RANGES, gn_cull, CULL_LEAF},
    {0x8C0914C2u, CULL_RANGES, gn_cull, CULL_LEAF},
    {0x8C09190Cu, RANGE_CODE(gn_range)},
    {0x8C091928u, RANGE_CODE(gn_range_in)},
#if KEYMIX_BUILT && defined(SA_STAMPS)
    {LEVEL_BACK, 0x8C0986ECu, 0x18u, 0x2DE48056u, gn_level_out, 0, 0, 0},
#endif
    {0x8C107E0Eu, 0x8C107E0Eu, 0x08u, 0xE20BBFDFu, gn_fill, 0, 0, 0},
    {0x8C10FAD4u, 0x8C10FAD4u, 0x24u, 0x7DCDA82Eu, gn_poly, 0, 0, 0},
    {0x8C10FADEu, 0x8C10FAD4u, 0x24u, 0x7DCDA82Eu, gn_poly, 0, 0, 0},
    {0x8C605568u, 0x8C605568u, 0x114u, 0x99900723u, gn_state, HEAD_CODE, HCOPY_CODE},
    {LT_RESET_PC, 0x8C63ABC0u, 0x94u, 0xE4EFB81Eu, gn_lights_reset, 0, 0, 0},
    {LT_MATRICES_PC, 0x8C63AC54u, 0x98u, 0xDE70311Au, gn_lights_matrices, 0x8C6398BCu, 0x1D0u, 0x9071A0D8u, 0x8C638E0Cu, 0xC6u, 0xA8EEE6D0u,
     0x8C604420u, 0x0Eu, 0x6D24F61Fu}, /* (the loop; the product; the point and the vector; the words' copy) */
    {LT_CORNER_PC, 0x8C63C04Eu, 0x56u, 0x3DB905A7u, gn_lights_corner, LT_MAIN, 0xDCu, 0xB94CF355u, LT_POWER, 0x6Eu, 0xCBE19957u},
    {LT_DISTANCES_PC, 0x8C63C8ACu, 0x21Au, 0xDEE229DEu, gn_lights_distances, LT_SQRT, 0x18u, 0x585F19CAu},
    {LT_MATERIALS_PC, 0x8C63CAC6u, 0x132u, 0xF4AE2617u, gn_lights_materials, LT_POWER, 0x6Eu, 0xCBE19957u},
    {LT_QUEUE_PC, 0x8C63CD18u, 0x4Cu, 0xBCA806C7u, gn_lights_queue, 0x8C63C5FAu, 0x332u, 0x3D7638DAu}, /* (and how a light's routine is chosen) */
    {0x8C63EEB4u, 0x8C63EEB4u, 0x69Cu, 0xD53B3DF7u, gn_sprite, 0x8C605CECu, 0x11Cu, 0x521A22D1u, 0x8C6064F0u, 0x5ACu, 0x316E4FE8u,
     0x8C608C0Cu, 0x48u, 0xAC2D05A2u}, /* (the draw and its corners; the context; the texture, the polygon; the list) */
    {0x8C63FA28u, 0x8C63FA28u, 0x60u, 0x5E493603u, gn_state, HEAD_CODE, HCOPY_CODE},
    {0x8C63FA58u, 0x8C63FA28u, 0x60u, 0x5E493603u, gn_state, HEAD_CODE, HCOPY_CODE},
    {0x8C641F98u, 0x8C641F98u, 0x94u, 0x5195AD6Du, gn_wait, 0, 0, 0},
    {0x8C641FA0u, 0x8C641F98u, 0x94u, 0x5195AD6Du, gn_wait, 0, 0, 0},
    {0x8C64E6EEu, 0x8C64E6EEu, 0x1Eu, 0xC13B958Cu, gn_search, 0, 0, 0},
    {0x8C64E706u, 0x8C64E6EEu, 0x1Eu, 0xC13B958Cu, gn_search, 0, 0, 0},
    {0x8C652480u, 0x8C652480u, 0x0Au, 0xC39E3B15u, gn_copy, 0, 0, 0},
    {0x8C654DA0u, HEAD_CODE, gn_head, 0x8C654AA0u, 0x86u, 0xA7D3E903u}, /* (and the helper it calls) */
    {0x8C655560u, HCOPY_CODE, gn_hcopy, 0, 0, 0},
    {0x8C664A3Cu, 0x8C664A3Cu, 0x12u, 0x364B84D0u, gn_scan, 0, 0, 0},
    {0x8C664A40u, 0x8C664A3Cu, 0x12u, 0x364B84D0u, gn_scan, 0, 0, 0},
    {0x8C664A46u, 0x8C664A3Cu, 0x12u, 0x364B84D0u, gn_scan, 0, 0, 0},
};
#define GN_N (sizeof(k_gn) / sizeof(k_gn[0]))

static u32 g_gn_epoch[GN_N], g_gn_epoch2[GN_N], g_gn_epoch3[GN_N], g_gn_epoch4[GN_N];
static u8 g_gn_ok[GN_N], g_gn_ok2[GN_N], g_gn_ok3[GN_N], g_gn_ok4[GN_N];
/* Entry-PC filter: bit (pc >> 1) & 4095 is set for every k_gn[i].pc (built on
 * the first lookup; k_gn is const). A clear bit proves pc is no entry, so the
 * binary search below would find nothing: the same result without it. */
static u32 g_gn_bits[128];
static int g_gn_bits_ready;

int game_native_lookup(u32 pc, RecompFront *fe) {
    if (pc - k_gn[0].pc > k_gn[GN_N - 1].pc - k_gn[0].pc || !g_native_enabled) return 0;
#ifndef __3DS__
    static int stats_init;
    if (!stats_init) {
        stats_init = 1;
        const char *v = getenv("SA_GAME_NATIVE_STATS"); /* on unless unset or "0" (host_env.h's rule) */
        if (v && strcmp(v, "0")) atexit(gn_report);
        const char *w = getenv("SA_CWI");             /* SA_CWI=0: 0x8C028EC2's searches without the index */
        if (w && !strcmp(w, "0")) g_cwi_on = 0;
        const char *o = getenv("SA_CWI_ORACLE");      /* the old walk beside every indexed search, compared */
        g_cwi_oracle = o && strcmp(o, "0");
        if ((v && strcmp(v, "0")) || g_cwi_oracle) atexit(cw_report);
        wcf_env(); /* SA_WALKCF, SA_WALK_ORACLE, SA_WALK_PLANT (walkcf.h); game_native2_lookup calls it too */
        rt_env();  /* SA_ROUTINES, SA_ROUTINES_CHECK (routines.h) */
    }
#endif
    if (UNLIKELY(!g_gn_bits_ready)) {
        for (unsigned i = 0; i < GN_N; i++) g_gn_bits[(k_gn[i].pc >> 6) & 127u] |= 1u << ((k_gn[i].pc >> 1) & 31u);
        g_gn_bits_ready = 1;
    }
    if (!((g_gn_bits[(pc >> 6) & 127u] >> ((pc >> 1) & 31u)) & 1u)) return 0;
    unsigned lo = 0, hi = GN_N;
    while (lo < hi) {
        unsigned mid = (lo + hi) / 2;
        if (k_gn[mid].pc < pc) lo = mid + 1;
        else hi = mid;
    }
    if (lo >= GN_N || k_gn[lo].pc != pc) return 0;
    const GameNativeBlock *b = &k_gn[lo];
    RecompFn fn = b->fn;
    const int light = gn_light(fn);
#if KEYMIX_BUILT
    if (keymix_mask()) fn = light >= 0 ? k_gn_light[light].door :
                            fn == gn_path ? gn_path_door : fn == gn_range ? gn_range_door : fn == gn_range_in ? gn_range_in_door :
                            pc == RT_PAIRS ? gn_pairs_door : fn == gn_head ? gn_head_door : fn == gn_hcopy ? gn_hcopy_door :
                            fn == gn_state ? gn_state_door : fn == gn_sprite ? gn_sprite_door : fn == gn_pieces ? gn_pieces_door : fn;
    else
#endif
    if ((fn == gn_path && !RT_ON(RTN_PATH)) || ((fn == gn_range || fn == gn_range_in) && !RT_ON(RTN_RANGE)) ||
        (pc == RT_PAIRS && !RT_ON(RTN_PAIRS)) ||
        (fn == gn_head && !RT_ON(RTN_HEAD)) || (fn == gn_hcopy && !RT_ON(RTN_HCOPY)) || (fn == gn_state && !RT_ON(RTN_STATE)) ||
        (fn == gn_sprite && !RT_ON(RTN_SPRITE)) || (fn == gn_pieces && !RT_ON(RTN_PIECES)) || (light >= 0 && !RT_ON(RTN_LIGHTS))) return 0;
    if (!recomp_code_ok(b->lo, b->bytes, b->hash, &g_gn_epoch[lo], &g_gn_ok[lo])) return 0;
    if (b->bytes2 && !recomp_code_ok(b->lo2, b->bytes2, b->hash2, &g_gn_epoch2[lo], &g_gn_ok2[lo])) return 0;
    if (b->bytes3 && !recomp_code_ok(b->lo3, b->bytes3, b->hash3, &g_gn_epoch3[lo], &g_gn_ok3[lo])) return 0;
    if (b->bytes4 && !recomp_code_ok(b->lo4, b->bytes4, b->hash4, &g_gn_epoch4[lo], &g_gn_ok4[lo])) return 0;
    fe->n = 1;  /* the block checks the slice itself */
    fe->fn = fn;
    return 1;
}

#if WHOLE_BUILT
/* ---- the called forms, for the whole functions (whole.h WholeCalled) ----
 * The answers of the blocks above without their ways out. A call that needs a search's steps, or the game's own code, is
 * refused with nothing written.
 *
 * The three searches begin inside a routine that a whole function runs, and end inside it: a slice given back means that the game
 * goes on where the loop ends (tools/recomp/whole_functions.txt "inside"); a refused one goes on in the blocks at its beginning. */
#define GC_DONE(id, left, cost) do { NATIVE_INSNS(c, (cost)); GN_STAT(id, (cost)); return (left) - (cost); } while (0)

/* 0x8C028C6A to 0x8C028C72 */
static s32 gc_listd(Sh4 *restrict c, s32 left) {
    s32 cost;
    c->pc = LD_NEXT;
    c->slice_left = left;
    if (UNLIKELY(!wcf_array(c, 1, &cost))) return WHOLE_REFUSED;
    GC_DONE(GN_LISTD, left, cost);
}
/* 0x8C029BA0 to 0x8C029BA6 */
static s32 gc_liste(Sh4 *restrict c, s32 left) {
    s32 cost;
    c->pc = LE_NEXT;
    c->slice_left = left;
    if (UNLIKELY(!wcf_keylist(c, WCF_W_LISTE, WCF_LISTE, LE_HEAD, LE_NEXT, 4, 3, 6, 1, &cost))) return WHOLE_REFUSED;
    GC_DONE(GN_LISTE, left, cost);
}
/* 0x8C057C1C to 0x8C057C2C */
static s32 gc_keys(Sh4 *restrict c, s32 left) {
    s32 cost;
    c->pc = KS_HEAD;
    c->slice_left = left;
    if (UNLIKELY(!wcf_keyscan(c, 1, &cost))) return WHOLE_REFUSED;
    GC_DONE(GN_KEYS, left, cost);
}

/* 0x8C09190C: an object near the first point stays, and the call is over. For the others the routine goes on in the game's own
 * code: refused. */
static s32 gc_range(Sh4 *restrict c, s32 left) {
    u32 pc = RT_RANGE_OUTER;
    const s32 cost = TEST_EXIT() ? 0 : rt_range_if(c, left, &pc, 1, 1);
    RT_NOTE(RTN_RANGE, (u32)cost);
    if (UNLIKELY(!cost)) return WHOLE_REFUSED;
    RT_CMP(RTN_RANGE, c, pc, left - cost);
    GC_DONE(GN_RANGE, left, cost);
}

/* 0x8C654DA0, 0x8C655560: a polygon header, by the lean form, else the general one */
#define GC_WHOLE(name, rt, bit, id) \
    static __attribute__((noinline, cold)) s32 name##_any(Sh4 *restrict c, s32 left) { return rt##_any(c, left); } \
    static s32 name(Sh4 *restrict c, s32 left) { \
        if (TEST_EXIT()) return WHOLE_REFUSED; \
        s32 n = rt(c, left); \
        if (UNLIKELY(!n)) n = name##_any(c, left); \
        RT_NOTE(bit, (u32)n); \
        if (UNLIKELY(!n)) return WHOLE_REFUSED; \
        RT_CMP(bit, c, c->pr, left - n); \
        GC_DONE(id, left, n); \
    }
GC_WHOLE(gc_head, rt_head, RTN_HEAD, GN_HEAD)
GC_WHOLE(gc_hcopy, rt_hcopy, RTN_HCOPY, GN_HCOPY)

/* 0x8C605568, 0x8C63FA28, 0x8C63FA58: one item of the drawing state set, an entry for each (rt_state asks c->pc which it is);
 * 0x8C63EEB4: a small sprite drawn. What they decline is refused: the game's routine runs by the general way. */
#define GC_ONCE(name, rt, bit, id) \
    static __attribute__((noinline)) s32 name(Sh4 *restrict c, s32 left) { \
        const s32 n = TEST_EXIT() ? 0 : rt(c, left); \
        RT_NOTE(bit, (u32)n); \
        if (UNLIKELY(!n)) return WHOLE_REFUSED; \
        RT_CMP(bit, c, c->pr, left - n); \
        GC_DONE(id, left, n); \
    }
GC_ONCE(gc_state, rt_state, RTN_STATE, GN_STATE)
GC_ONCE(gc_sprite, rt_sprite, RTN_SPRITE, GN_SPRITE)
static s32 gc_blend(Sh4 *restrict c, s32 left) { c->pc = RT_STATE_BLEND; return gc_state(c, left); }
static s32 gc_nofog(Sh4 *restrict c, s32 left) { c->pc = RT_STATE_NOFOG; return gc_state(c, left); }
static s32 gc_fog(Sh4 *restrict c, s32 left) { c->pc = RT_STATE_FOG; return gc_state(c, left); }

/* 0x8C056678: a whole search from its first node */
static s32 gc_tree(Sh4 *restrict c, s32 left) {
    if (UNLIKELY(!WHOLE_KEY(RT_ON(RTN_TREE)) || TEST_EXIT())) return WHOLE_REFUSED;
    const s32 n = rt_tree(c, left);
    RT_NOTE(RTN_TREE, (u32)n);
    if (UNLIKELY(!n)) return WHOLE_REFUSED;
    RT_CMP(RTN_TREE, c, c->pr, left - n);
    GC_DONE(GN_TREE, left, n);
}

const WholeCalledRow k_gn_called[] = {
    {gn_listd, gc_listd, LD_NEXT}, {gn_liste, gc_liste, LE_NEXT}, {gn_keys, gc_keys, KS_HEAD}, {gn_range, gc_range, 0},
    {gn_tree, gc_tree, TR_ENTRY},
    {gn_head, gc_head, 0}, {gn_hcopy, gc_hcopy, 0}, {gn_sprite, gc_sprite, 0},
    {gn_state, gc_blend, RT_STATE_BLEND}, {gn_state, gc_nofog, RT_STATE_NOFOG}, {gn_state, gc_fog, RT_STATE_FOG},
#if KEYMIX_BUILT
    {gn_range_door, gc_range, 0}, {gn_head_door, gc_head, 0}, {gn_hcopy_door, gc_hcopy, 0}, {gn_sprite_door, gc_sprite, 0},
    {gn_state_door, gc_blend, RT_STATE_BLEND}, {gn_state_door, gc_nofog, RT_STATE_NOFOG}, {gn_state_door, gc_fog, RT_STATE_FOG},
#endif
    {NULL, NULL, 0},
};
#endif

#endif /* NO_NATIVE_GAME */

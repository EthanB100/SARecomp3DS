#pragma once
/* Small routines of the game answered with less work (game_native.h g_routines; docs/design/natives.md, "Small routines"):
 * the same words written, the same registers, instruction count, store count and idle detector as the game's own code (but for
 * the detector behind rt_words: its next question starts it anew, whatever it holds). A call the conditions do not cover is
 * left untouched and runs as before.
 *
 *   rt_tree       0x8C056678, the search for a joint in a skeleton (game_native.c gn_tree)
 *   rt_path_...   0x8C089738, the place on a path at a given distance (gn_path)
 *   rt_far        0x8C09133E, the level's objects that are too far away to come in (gn_cull)
 *   rt_range      0x8C09190C, whether an object is near enough to stay (gn_range)
 *   rt_words      0x8C652480, words copied into or out of video memory (gn_copy)
 *   rt_misses     0x8C664A3C, the records a scan passes without a hit (gn_scan)
 *   rt_prs        0x8C04C5E0, files unpacked (gn_prs)
 *   rt_other      0x8C64E6EE, the records a search passes before the one wanted (gn_search)
 *   rt_head       0x8C654DA0, a polygon header built from the drawing state (gn_head)
 *   rt_hcopy      0x8C655560, that header handed to the library (gn_hcopy)
 *   rt_pairs      0x8C0342E0, every object against every other (gn_pairs)
 *   rt_state      0x8C63FA28, 0x8C63FA58, 0x8C605568, one item of that state set, header build and copy in it (gn_state)
 *   rt_sprite     0x8C63EEB4, a small sprite drawn, with all that it calls (gn_sprite)
 *
 * The functions are here, apart from game_native.c, for the forged test (tests/routines_check.c), which includes this file
 * alone. RT_PLANT(k) is that test's planted fault k, and in the PC runner that of the check of rt_pairs' whole pass
 * (platform/host/paircheck.c); on the 3DS it is 0 and the code is as written. */
#include "core/hw/dc_hw.h" /* g_p4: the two registers of the store queues */
#include "core/natives/game_native.h"
#include "core/natives/native_common.h"

/* a census build (-DSA_CENSUS) counts the loads, stores and passes of the game's own code: nothing is shortened there */
#ifdef SA_CENSUS
#define RT_ON(bit) 0
#else
#define RT_ON(bit) (g_routines & (bit))
#endif

#if !defined(__3DS__) && !defined(RT_TEST)
#include <stdio.h>
#include <stdlib.h>
#endif

#ifndef RT_PLANT
#ifdef __3DS__
#define RT_PLANT(k) 0
#else
extern int g_rt_plant; /* routines.c; 0 but for that check, which has only the pass's own (its k_plant): the others stay 0 */
#define RT_PLANT(k) ((((k) >= 28 && (k) <= 30) || (k) >= 66) && UNLIKELY(g_rt_plant == (k)))
#endif
#endif

/* The check against the interpreter (routines.c, host only: SA_ROUTINES_CHECK=1). RT_REF, before an answer is written: the
 * interpreter runs the answer's instructions from pc on a copy of the CPU, and the bytes named (up to RT_SPANS ranges, by host
 * pointer) are kept as it left them and put back. RT_CMP, after the answer: the PC and the slice it hands over, the whole CPU and
 * those bytes must be the same. RT_NOTE counts the calls. RT_PASS: rt_pairs' pass begins, which that check may look at.
 * All empty on the 3DS and in the forged test. */
#if defined(__3DS__) || defined(RT_TEST)
#define RT_REF(...) ((void)0)
#define RT_CMP(...) ((void)0)
#define RT_NOTE(...) ((void)0)
#define RT_PASS(c) ((void)0)
#else
typedef struct RtSpan { void *p; u32 n; } RtSpan;
#define RT_SPAN(p, n) ((RtSpan){(p), (u32)(n)})
#define RT_NONE ((RtSpan){NULL, 0})
extern int g_rt_check;
void rt_env(void); /* reads SA_ROUTINES and SA_ROUTINES_CHECK, once */
void rt_note(int bit, u32 n); /* one attempt: answered with n instructions, 0 = declined */
#define RT_SPANS 13
void rt_ref(int bit, const Sh4 *c, u32 pc, s32 left, s32 cost, const RtSpan *spans, int n);
void rt_cmp(int bit, const Sh4 *c, u32 pc, s32 left);
#define RT_REF(bit, c, pc, left, cost, ...) do { \
    if (UNLIKELY(g_rt_check)) { \
        const RtSpan spans_[] = {__VA_ARGS__}; \
        _Static_assert(sizeof spans_ / sizeof spans_[0] <= RT_SPANS, "RT_SPANS"); \
        rt_ref(bit, c, pc, left, cost, spans_, (int)(sizeof spans_ / sizeof spans_[0])); \
    } \
} while (0)
#define RT_CMP(...) do { if (UNLIKELY(g_rt_check)) rt_cmp(__VA_ARGS__); } while (0)
#define RT_NOTE(bit, n) rt_note((bit), (n))
extern void (*g_rt_pass)(Sh4 *c);
#define RT_PASS(c) do { if (UNLIKELY(g_rt_pass != NULL)) g_rt_pass(c); } while (0)
#endif
#ifndef __3DS__
extern void (*g_io_write_hook)(u32 a, int size, u32 v); /* mem.c: the first start's watch on slow stores */
#endif

#ifndef RT_CHECK_ONLY /* routines.c takes only the lines above */

#define RT_OFF(a) ((a) & (RAM_SIZE - 1u))
static inline u32 rt_r32(const u8 *p) { u32 v; memcpy(&v, p, 4); return v; }
static inline void rt_w32(u8 *p, u32 v) { memcpy(__builtin_assume_aligned(p, 4), &v, 4); }
static inline void rt_w32u(u8 *p, u32 v) { memcpy(p, &v, 4); }       /* any address */

/* ==== 0x8C056678: the search for a joint in a skeleton ==================================================================
 *
 * r4 a node (+44 its first child, +48 its sibling), r5 the node wanted, r6 a counter's address. The routine calls itself on the
 * child, then on the sibling, adding 1 to the counter at every node that is not the one wanted; r0 = the wanted node, or 0. In
 * play it never finds one (seven searches a picture through all of a character's 73 nodes), and every node costs four pushes,
 * four pops and a counter in memory.
 *
 * rt_tree walks the nodes in the same order with the calls kept in two small arrays, and then writes once what is left: the
 * counter, r0, r2 (the counter), r4, T, and the stack words. A call at depth d (the first is 1) leaves four words at r15 - 16 d,
 * {pr, r12, r13, r14}; the words that stay are those of the last call at each depth: the return address (which of the two
 * calls), the counter's address, the calling node, the wanted node; at depth 1 the caller's own registers.
 *
 *   not found, V nodes:   30 V - 6 instructions, 5 V stores; r0 = r4 = 0; T = the first node has no sibling
 *   found at depth d after V other nodes: 30 (V - d + 1) + 28 (d - 1) + 3 (the calls on the way to it that were a sibling's)
 *                         + 16 instructions, 5 V + 4 stores; r0 = r4 = the node, T = 1
 *
 * No branch goes backward, so the idle detector is never asked. Declined (0, nothing written): nothing wanted (then a
 * search that finds nothing looks like one that does); a node outside main RAM's mirror of the first, or not above the counter
 * and the stack (where the game keeps them: its stack is at the bottom of RAM); more than RT_TREE_DEPTH calls in each other or
 * RT_TREE_NODES nodes; a watched code line under the words to write; more instructions than are left of the slice. */
#define RT_TREE_DEPTH 30u       /* below 32: one bit each in rt_tree's up */
#define RT_TREE_NODES 4096u
#define RT_TREE_PR1 0x8C05669Cu
#define RT_TREE_PR2 0x8C0566AEu

static s32 rt_tree(Sh4 *restrict c, const s32 left) {
    u32 *const r = c->r;
    const u32 root = r[4], want = r[5], cnt = r[6], S = r[15];
    const u32 so = RT_OFF(S), co = RT_OFF(cnt);
    if (!want || ((S | cnt) & 3u) || !MEM_RAM(root) || !MEM_RAM(S) || !MEM_RAM(cnt) || so < 16u * RT_TREE_DEPTH || co < so ||
        co > RAM_SIZE - 64u) return 0;
    const u32 lo = (root & ~(RAM_SIZE - 1u)) + co + 4u, span = RAM_SIZE - 56u - co;     /* a node lies in lo .. lo + span */
    const u8 *const ram = g_ram_arr + (co + 4u);                                        /* and here at ram + (node - lo) */
    u32 k0 = RT_TREE_NODES;
    if (NOFIT((u32)left < 30u * RT_TREE_NODES)) k0 = ((u32)left + 6u) / 30u;
    struct { u32 pr, node; } fr[RT_TREE_DEPTH + 1u];    /* the last call at each depth from 2 on */
    u32 up = 0;                                         /* bit d: the call at depth d is on its child and has a sibling to go to */
    u32 k = k0, d = 1, deep = 1, n = root;
    int found = 0;
    for (;;) {
        const u32 o = n - lo;
        if (UNLIKELY(n == want)) { found = 1; break; }
        if (UNLIKELY(o > span) || UNLIKELY(k == 0)) return 0;
        k--;
        const u32 child = rt_r32(ram + o + 44);
        u32 sib = rt_r32(ram + o + 48), to = child, pr = RT_TREE_PR1;
        if (child) {
            if (sib) up |= 1u << d;
        } else {
            if (!sib) {                                 /* back to the last call that has a sibling left */
                if (!up) break;
                d = 31u - (u32)__builtin_clz(up);
                up ^= 1u << d;
                n = fr[d + 1u].node;
                sib = rt_r32(ram + (n - lo) + 48);
            }
            if (!RT_PLANT(3)) pr = RT_TREE_PR2;
            to = sib;
        }
        if (++d > deep) {
            if (UNLIKELY(d > RT_TREE_DEPTH)) return 0;
            deep = d;
        }
        fr[d].pr = pr;
        fr[d].node = n;
        n = to;
    }
    const u32 V = k0 - k;
    s32 cost = (s32)(30u * V) - 6;
    if (found) {
        cost = (s32)(30u * V) - 2 * (s32)(d - 1u) + 16;
        for (u32 i = 2; i <= d; i++) cost += fr[i].pr == RT_TREE_PR2 && !RT_PLANT(4) ? 3 : 0;
        if (NOFIT(left < cost) && !RT_PLANT(1)) return 0;
    }
    if (UNLIKELY(!ram_unwatched(so - 16u * deep, 16u * deep) || g_code_line[co >> 5]) && !RT_PLANT(2)) return 0;
    RT_REF(RTN_TREE, c, 0x8C056678u, left, cost, RT_SPAN(g_ram_arr + so - 16u * deep, 16u * deep), RT_SPAN(g_ram_arr + co, 4u),
           RT_NONE);

    u8 *w = g_ram_arr + so;
    u32 pr = c->pr, r12 = r[12], r13 = r[13], r14 = r[14];
    for (u32 i = 1;;) {
        w -= 16;
        rt_w32(w, pr); rt_w32(w + 4, r12); rt_w32(w + 8, r13); rt_w32(w + 12, r14);
        if (++i > deep) break;
        pr = fr[i].pr; r12 = cnt; r13 = fr[i].node; r14 = want;
    }
    if (V) {
        r[2] = rt_r32(g_ram_arr + co) + V;
        rt_w32(g_ram_arr + co, r[2]);
    }
    if (found) {
        r[0] = r[4] = want;
        SET_T(c, 1);
        c->mem_stores += 5u * V + 4u;
    } else {
        SET_T(c, rt_r32(ram + (root - lo) + 48) == 0);
        r[0] = r[4] = 0;
        c->mem_stores += 5u * V;
    }
    return cost;
}

/* ---- For the routines that read through several pointers. The game's stack lies below everything they read (at the bottom of
 * RAM), and they write only stack words. RT_X(a) = the distance from the stack pointer to a, both at 0x0C000000 or 0x8C000000 (the
 * game uses the two for the same memory); as an unsigned number not over lim (the bytes of RAM above the stack pointer less 64)
 * it says in one compare that a lies in main RAM with 64 bytes after it, and that nothing read there was written just before.
 * RT_AT(x) is the host's address. ---- */
#define RT_X(a) (((a) & 0x7FFFFFFFu) - s0)
#define RT_AT(x) (base + (x))
static inline s32 rt_s16(const u8 *p) { s16 v; memcpy(&v, p, 2); return v; }
static inline f32 rt_f32(const u8 *p) { return u2f(rt_r32(p)); }

/* ==== 0x8C089738: the place on a path at a given distance =================================================================
 *
 * r4 the path (its kind at +0, the number of segments u16 at +2, its length at +4, the segments at +8, 20 bytes each with the
 * segment's length at +4), r5 the state (the distance at +16). The routine saves nine registers, checks the distance (kind 0:
 * within 0 and the path's length, or it gives up; kind 1, a closed path: wrapped into the length, a - L floor(a / L), by the
 * library's 0x8C0566C4, 0x8C10D0D8 and 0x8C10E698), and then adds up the segments' lengths until the sum passes the distance: up
 * to 110 segments a call, 2,000 a picture in Speed Highway's second act. A length of 0 counts as 1.
 *
 * Three functions, one after the other (gn_path, game_native.c). rt_path_in is the routine up to the loop; the PC then says where
 * the game's code goes on: 0x8C089786 the loop's setup, 0x8C089776 the wrap, 0x8C089772 giving up. rt_path_wrap is the wrap with
 * the seven words its calls leave below r15. rt_path_walk is the setup and the loop: r6 the segments passed, r13 the segment,
 * fr14 the sum before it, fr3 the sum with it, fr15 its length.
 *
 * The loop's branch back asks the idle detector: r6 differs every time, so nothing matches (idle_after; the stores before the
 * loop make the first one reset it). Declined (0): FPSCR.PR or SZ, a place RT_X does not take, a watched line under the words
 * to write; a wrap by a length of 0, or whose quotient is 2 to the 30th or more; the wrapped distance's word inside what the loop
 * reads. */
#define RT_PATH_HEAD 0x8C089738u
#define RT_PATH_NONE 0x8C089772u
#define RT_PATH_WRAP 0x8C089776u
#define RT_PATH_BACK 0x8C089782u
#define RT_PATH_SETUP 0x8C089786u
#define RT_PATH_LOOP 0x8C089796u
#define RT_PATH_OUT 0x8C0897FAu
#define RT_MINUS_1 0x8C160168u      /* the library's constant -1.0 */

static s32 rt_path_in(Sh4 *restrict c, const s32 left, u32 *restrict pc) {
    u32 *const r = c->r, *const fr = c->fr;
    const u32 S = r[15], so = RT_OFF(S), s0 = S & 0x7FFFFFFFu, lim = RAM_SIZE - 64u - so, path = RT_X(r[4]), state = RT_X(r[5]);
    const u8 *const base = g_ram_arr + so;
    if (UNLIKELY(c->fpscr & (FPSCR_PR | FPSCR_SZ)) || s0 >> 24 != 0x0Cu || (S & 3u) || so - 92u > RAM_SIZE - 192u || path > lim ||
        state > lim || NOFIT(left < 25) || !ram_unwatched(so - 36u, 36u)) return 0;
    const u32 kind = *RT_AT(path), dist = rt_r32(RT_AT(state) + 16), len = rt_r32(RT_AT(path) + 4);
    s32 cost;
    u32 to = RT_PATH_SETUP;
    int t = 0;
    if (kind == 0) {
        t = 0.0f > u2f(dist);
        cost = 21;
        if (!t) { t = u2f(dist) > u2f(len); cost = 25; }
        if (t) to = RT_PATH_NONE;
    } else if (kind == 1) { cost = 18; to = RT_PATH_WRAP; t = 1; }
    else cost = 20;
    RT_REF(RTN_PATH, c, RT_PATH_HEAD, left, cost, RT_SPAN(g_ram_arr + so - 36u, 36u), RT_NONE, RT_NONE);
    u8 *const w = g_ram_arr + so - 36u;
    rt_w32(w, c->pr); rt_w32(w + 4, fr[12]); rt_w32(w + 8, fr[14]); rt_w32(w + 12, fr[15]);
    rt_w32(w + 16, r[8]); rt_w32(w + 20, r[11]); rt_w32(w + 24, r[12]); rt_w32(w + 28, r[13]); rt_w32(w + 32, r[14]);
    c->mem_stores += 9u;
    r[12] = r[4];
    r[14] = r[5];
    r[15] = S - 92u;
    r[0] = kind;
    if (kind == 0) {
        r[0] = 16;
        fr[3] = 0;
        fr[4] = dist;
        if (cost == 25) { r[0] = 4; fr[2] = len; }
    }
    SET_T(c, t);
    *pc = to;
    return cost;
}

static s32 rt_path_wrap(Sh4 *restrict c, const s32 left, u32 *restrict pc) {
    u32 *const r = c->r, *const fr = c->fr;
    const u32 S = r[15], so = RT_OFF(S), s0 = S & 0x7FFFFFFFu, lim = RAM_SIZE - 64u - so, path = RT_X(r[12]), state = RT_X(r[14]);
    const u8 *const base = g_ram_arr + so;
    if (UNLIKELY(c->fpscr & (FPSCR_PR | FPSCR_SZ)) || s0 >> 24 != 0x0Cu || (S & 3u) || so - 28u > RAM_SIZE - 128u || path > lim ||
        state > lim || RT_X(RT_MINUS_1) > lim || NOFIT(left < 82) || !ram_unwatched(so - 28u, 28u)) return 0;
    const f32 L = rt_f32(RT_AT(path) + 4), a = rt_f32(RT_AT(state) + 16), q = FCANON(a / L);
    const u32 qb = f2u(q), ex = qb & 0x7F800000u;
    if (UNLIKELY(L == 0.0f) || UNLIKELY(ex >= 0x4E800000u)) return 0;
    const u32 t = ftrc_val(q), tb = f2u((f32)(s32)t) | (qb & 0x80000000u);  /* towards 0, with the quotient's sign */
    f32 fl = u2f(tb);
    s32 cost = 74;
    if (qb >> 31 && !RT_PLANT(7)) cost = fl == q ? 78 : 82;     /* below 0 and not whole: 1 less */
    RT_REF(RTN_PATH, c, RT_PATH_WRAP, left, cost, RT_SPAN(g_ram_arr + so - 28u, 28u), RT_NONE, RT_NONE);
    if (cost == 82) {
        fr[2] = tb;
        fl = FCANON(rt_f32(RT_AT(RT_X(RT_MINUS_1))) + fl);
    }
    u8 *const w = g_ram_arr + so - 28u;
    rt_w32(w, tb); rt_w32(w + 4, qb); rt_w32(w + 8, f2u(fl)); rt_w32(w + 12, 0x8C0566E0u);
    rt_w32(w + 16, RT_PATH_BACK); rt_w32(w + 20, fr[14]); rt_w32(w + 24, fr[15]);
    c->mem_stores += 9u;
    const f32 whole = FCANON(fl * L);
    r[0] = qb >> 31 ? 4u : t;
    r[2] = f2u(fl) & 0x7F800000u;
    r[3] = S - 20u;
    r[4] = 0x7F800000u;
    r[5] = ex;
    r[6] = 0x80000000u;
    fr[0] = f2u(FCANON(a - whole));
    fr[3] = f2u(whole); fr[4] = f2u(fl); fr[5] = f2u(L);
    c->fpul = t;
    c->pr = RT_PATH_BACK;
    SET_T(c, 0);
    *pc = RT_PATH_BACK;
    return cost;
}

static __attribute__((noinline)) s32 rt_path_walk(Sh4 *restrict c, const s32 left, u32 *restrict pc) {
    u32 *const r = c->r, *const fr = c->fr;
    const u32 S = r[15], so = RT_OFF(S), s0 = S & 0x7FFFFFFFu, lim = RAM_SIZE - 64u - so, path = RT_X(r[12]), state = RT_X(r[14]);
    const u8 *const base = g_ram_arr + so;
    const u32 st = *pc == RT_PATH_BACK;                 /* 1: the wrapped distance (fr0) is still to be stored */
    if (UNLIKELY(c->fpscr & (FPSCR_PR | FPSCR_SZ)) || s0 >> 24 != 0x0Cu || so > RAM_SIZE - 64u || path > lim || state > lim ||
        NOFIT(left < 60) || (c->idle_target == RT_PATH_LOOP && c->idle_stores == c->mem_stores + st)) return 0;
    const u32 count = (u32)rt_s16(RT_AT(path) + 2) & 0xFFFFu, segs = rt_r32(RT_AT(path) + 8), seg = RT_X(segs);
    const u32 dist = st ? fr[0] : rt_r32(RT_AT(state) + 16);
    if (UNLIKELY(seg > lim) || UNLIKELY(lim - seg < 20u * count)) return 0;
    if (st && ((r[14] & 3u) || g_code_line[(so + state + 16u) >> 5] || state + 16u - path < 12u || path - (state + 16u) < 4u ||
               state + 16u - seg < 20u * count || seg - (state + 16u) < 4u)) return 0;
    u32 room = count;
    if (NOFIT(((u32)left - 23u) / 20u < room)) room = ((u32)left - 23u) / 20u;
    const f32 D = u2f(dist);
    const u8 *q = RT_AT(seg);
    f32 sum = 0.0f, with = 0.0f;
    u32 i = 0, one = 0, len = 0;
    int out = 0;
    while (i < room) {
        f32 L = rt_f32(q + 4);
        if (UNLIKELY(L == 0.0f) && !RT_PLANT(5)) { L = 1.0f; one++; }
        with = FCANON(sum + L);
        if (with > D || (RT_PLANT(6) && with == D)) { len = f2u(L); out = 1; break; }
        sum = with;
        q += 20;
        i++;
        if (i == room) len = f2u(L);
    }
    const s32 cost = (s32)(8u + 2u * st + 19u * i + one + (out ? 12u : 0u));
    RT_REF(RTN_PATH, c, *pc, left, cost, RT_SPAN(g_ram_arr + so + state + 16u, 4u), RT_NONE, RT_NONE);
    if (st) { rt_w32(g_ram_arr + so + state + 16u, dist); c->mem_stores++; }
    fr[4] = 0x3F800000u;
    fr[14] = f2u(sum);
    const int end = !out && i == count;
    const u32 m = i - (end && i ? 1u : 0u);             /* the branches back */
    if (m && !RT_PLANT(8)) {
        const u32 j = idle_after(c, RT_PATH_LOOP, m);
        if (j) { c->idle_snap[0] = count; c->idle_snap[6] = j; c->idle_snap[13] = segs + 20u * j; c->idle_snap[16] &= ~1u; }
    }
    r[0] = out ? 16u : count;
    r[6] = i;
    r[13] = segs + 20u * i;
    if (count) { fr[2] = dist; fr[3] = f2u(with); fr[15] = len; }
    SET_T(c, count && (out || end));
    *pc = out || end ? RT_PATH_OUT : RT_PATH_LOOP;
    return cost;
}

/* ==== 0x8C09133E: which objects of the level come near ====================================================================
 *
 * Each step the game goes through the level's list (r12, 16 bytes an entry, r9 + 1 left) for objects to bring in: an entry whose
 * flags (s16 at +2) are negative with bit 0 clear is tested, its position (in the level file's record at +8, or a saved one at
 * +12 when bit 1 is set) against the reference point fr14, fr13, fr15 with the leaf 0x8C09105A. The object table's row for the
 * record's kind has the squared range at +4 (or none: 400 squared) and flags of its own at +2: r8 says whether it has a range,
 * bits 1 and 2 bring the object in without a test. About 580 tests a picture, 99 of 100 say "too far", most by the first
 * difference.
 *
 * rt_far goes over the entries that say so in one pass and stops at the first other one (gn_cull's own steps take that), at the
 * list's end or when the next entry might not fit the slice. What an entry leaves behind is overwritten by the next one of
 * its kind, so it is written once, for the last tested and the last entry (rt_far_regs). The one store a test makes goes to the
 * stack word [r15].
 *
 * The branch back to the loop's head asks the idle detector. An entry that was tested has stored, so it resets; the others
 * count on, and every 4th in a row takes the registers (they never match: r12 has moved). So the detector's state follows from
 * where the runs of untested entries begin and end. Declined (0): a place RT_X does not take, a watched line under [r15], a
 * snapshot still to be compared whose r12 lies ahead. Two words are read once for all entries, the visible word and the one that
 * leads to the object table: [r15] on or above the first is declined, so it is never the second, which lies higher. */
#define RT_FAR_HEAD 0x8C09133Eu
#define RT_FAR_END 0x8C0914C6u
#define RT_FAR_MAX 90           /* no entry costs more instructions */
#define RT_VISIBLE 0x8C1C0E18u
#define RT_OWNER 0x8C79A30Cu    /* the word that leads to the object table */
_Static_assert(RT_OWNER > RT_VISIBLE, "rt_far's test of the visible word covers the owner's word too");

/* The integer registers after the entry e of the run of untested entries that begins at run (e < run: e is the tested entry
 * before the run), the last tested entry being last (NULL: none). v: r0 to r15 of the CPU, r9 and r12 aside. Returns the return
 * address, 0 = as it was. */
static u32 rt_far_regs(u32 *restrict v, const u8 *e, const u8 *run, const u8 *last, const u8 *restrict base, u32 s0, u32 tab) {
    u32 pr = 0;
    if (last) {
        const u32 set = rt_r32(last + 8);
        v[1] = 0x7FFFu;
        v[2] = 2;
        v[3] = (u32)rt_s16(last + 2) & 2u;
        v[10] = tab + 20u * ((u32)rt_s16(RT_AT(RT_X(set))) & 0x7FFFu);
        v[11] = set;
        if (RT_AT(RT_X(v[10]))[2] & 4u) { v[2] = RT_VISIBLE; v[1] = rt_r32(RT_AT(RT_X(RT_VISIBLE))); }
        pr = 0x8C091410u;
    }
    v[0] = v[4] = e < run ? 0u : (u32)rt_s16(e + 2);
    for (; e >= run; e -= 16)
        if (rt_s16(e + 2) < 0) { v[2] = 1; break; }     /* its bit 0 was asked */
    return pr;
}

static s32 rt_far(Sh4 *restrict c, const s32 left, u32 *restrict pc) {
    u32 *const r = c->r, *const fr = c->fr;
    const u32 S = r[15], so = RT_OFF(S), s0 = S & 0x7FFFFFFFu, lim = RAM_SIZE - 64u - so, list = RT_X(r[12]);
    const u8 *const base = g_ram_arr + so;
    if (s0 >> 24 != 0x0Cu || (S & 3u) || so > RAM_SIZE - 64u || r[9] > 0xFFFFu || list - 4u > lim || lim - list < 16u * r[9] ||
        RT_X(RT_VISIBLE) - 4u > lim || g_code_line[so >> 5] || c->idle_passes > 0x3FFFFFFFu || NOFIT(left < RT_FAR_MAX)) return 0;
    const int go_on = !idle_resets(c, RT_FAR_HEAD);     /* the first branch back does not reset the detector */
    if (go_on && c->idle_valid && (s32)(c->idle_snap[12] - r[12]) > 0) return 0;
    const u32 obj = RT_X(rt_r32(RT_AT(RT_X(RT_OWNER))));
    if (obj - 4u > lim) return 0;
    const u32 tab = rt_r32(RT_AT(obj) + 4), bit = r[8], visible = rt_r32(RT_AT(RT_X(RT_VISIBLE)));
    const f32 X = u2f(fr[14]), Y = u2f(fr[13]), Z = u2f(fr[15]);
    const u8 *const first = RT_AT(list), *const end = first + 16u * r[9] + 16u;
    const u8 *q = first, *run = first, *last = NULL;    /* the entry; its run of untested ones; the tested one before the run */
    const u8 *snap = NULL, *snap_run = NULL, *snap_last = NULL;     /* the entry after which the registers were taken last */
    s32 p0 = go_on ? (s32)c->idle_passes : -1;          /* the detector's passes where the run begins (-1: its first one resets) */
    s32 cost = 0;
    u32 stores = 0;
    int tail = 0;                                       /* 1: the list's last entry was tested */
    f32 f0 = u2f(fr[0]);
#define RT_FAR_RUN(to)      /* the run ends before `to`: did it take the registers? */ \
    do { \
        const s32 m_ = (p0 + (s32)(((to) - run) >> 4)) & ~3; \
        if (m_ > p0 && m_ > 0) { snap = run + 16 * (m_ - p0 - 1); snap_run = run; snap_last = last; } \
    } while (0)
    for (;;) {
        u32 fl;
        while ((s32)(fl = (u32)rt_s16(q + 2)) >= 0 || (fl & 1u)) {
            cost += (s32)fl >= 0 ? 12 : 15;
            q += 16;
            if (q == end || NOFIT(left - cost < RT_FAR_MAX)) goto done;
        }
        const u32 set = RT_X(rt_r32(q + 8));
        if (UNLIKELY(set - 4u > lim)) break;
        const u32 row = RT_X(tab + 20u * ((u32)rt_s16(RT_AT(set)) & 0x7FFFu));
        if (UNLIKELY(row - 4u > lim)) break;
        const u32 kind = (u32)rt_s16(RT_AT(row) + 2);
        u32 pt = set + 8u;
        f32 far = 160000.0f;                            /* 400 squared, from the literal pool */
        s32 n = 70;
        if (kind & bit) { far = rt_f32(RT_AT(row) + 4); n = 68; }
        else if (kind & 2u) break;                      /* no range: it is brought in at once */
        if (kind & 4u) {                                /* and so is this kind while the word is 0 */
            if (visible == 0 && !RT_PLANT(11)) break;
            n += 4;
        }
        if (fl & 2u) {
            pt = RT_X(rt_r32(q + 12) + 12u);
            n -= 1;
            if (UNLIKELY(pt - 4u > lim)) break;
            if (RT_PLANT(9)) pt = set + 8u;
        }
        const f32 dx = FCANON(X - rt_f32(RT_AT(pt)));
        f32 d = FCANON(dx * dx);
        if (!(d > far)) {
            f32 f = FCANON(Y - rt_f32(RT_AT(pt) + 4));
            d = FCANON(f * f + d);
            n += 5;
            if (!(d > far)) {
                f = FCANON(Z - rt_f32(RT_AT(pt) + 8));
                d = FCANON(f * f + d);
                n += 5;
                if (!(d > far)) break;                  /* near */
            }
            f0 = f;
        }
        cost += n;
        stores++;
        if (q + 16 == end) { q = end; tail = 1; break; }
        if (q != run) RT_FAR_RUN(q);
        last = q;
        run = q += 16;
        if (!RT_PLANT(10)) p0 = 0;
        if (NOFIT(left - cost < RT_FAR_MAX)) break;
    }
done:
    if (!cost) return 0;
    const int over = q == end;
    if (over) cost -= 2;
    RT_REF(RTN_NEAR, c, RT_FAR_HEAD, left, cost, RT_SPAN(g_ram_arr + so, 4u), RT_NONE, RT_NONE);
    const u8 *const back = over ? end - 16 : q;         /* the entries before this one branched back */
    if (back != first) {
        const u8 *const before = snap;
        RT_FAR_RUN(back);
        c->idle_target = RT_FAR_HEAD;
        c->idle_stores = c->mem_stores + stores - (u32)tail;
        c->idle_valid = snap != before || (!last && go_on && c->idle_valid);
        c->idle_passes = (u32)(p0 + (s32)((back - run) >> 4));
        if (snap) {
            const u32 pr = rt_far_regs(r, snap, snap_run, snap_last, base, s0, tab);    /* (written over below) */
            idle_state(c, c->idle_snap);
            c->idle_snap[9] = r[9] - (u32)(snap - first) / 16u - 1u;
            c->idle_snap[12] = r[12] + (u32)(snap - first) + 16u;
            c->idle_snap[16] |= 1u;
            if (pr) c->idle_snap[20] = pr;
        }
    }
#undef RT_FAR_RUN
    if (tail) { last = end - 16; run = end; }
    const u32 pr = rt_far_regs(r, q - 16, run, last, base, s0, tab);
    if (pr) {                                           /* the last test's floats, made again */
        const u32 fl = (u32)rt_s16(last + 2);
        const u8 *const row = RT_AT(RT_X(r[10]));
        const u8 *const at = fl & 2u ? RT_AT(RT_X(rt_r32(last + 12) + 12u)) : RT_AT(RT_X(r[11]) + 8u);
        const u32 range = (u32)rt_s16(row + 2) & bit ? rt_r32(row + 4) : 0x481C4000u;
        const f32 far = u2f(range), dx = FCANON(X - rt_f32(at));
        f32 d = FCANON(dx * dx);
        c->pr = pr;
        fr[3] = f2u(dx); fr[5] = fr[13]; fr[6] = fr[15]; fr[7] = fr[12] = range;
        fr[8] = rt_r32(at); fr[9] = rt_r32(at + 4); fr[10] = rt_r32(at + 8);
        if (!(d > far)) {
            const f32 dy = FCANON(Y - rt_f32(at + 4));
            fr[5] = f2u(dy);
            d = FCANON(dy * dy + d);
            if (!(d > far)) {
                const f32 dz = FCANON(Z - rt_f32(at + 8));
                fr[6] = f2u(dz);
                d = FCANON(dz * dz + d);
            }
        }
        fr[4] = f2u(d);
        fr[0] = f2u(f0);
        rt_w32(g_ram_arr + so, fl & 2u);
    }
    r[9] -= (u32)(q - first) / 16u;
    r[12] += (u32)(q - first);
    c->mem_stores += stores;
    SET_T(c, !over);
    *pc = over ? RT_FAR_END : RT_FAR_HEAD;
    return cost;
}

/* ==== 0x8C09190C, 0x8C091928: does an object stay? ========================================================================
 *
 * Every object asks once a step whether it is still near one of up to three points (the player's first), about 330 times a
 * picture, and 95 of 100 are near the first. r4 the object: +28 its entry in the level's list (or none; bit 3 of the entry's
 * flags at +2: it always stays), +32 its position block (x, y, z at +32). 0x8C09190C takes the squared range from the entry (+12)
 * or 410 squared and goes on into 0x8C091928, which has it in fr4. The test itself is the leaf 0x8C09105A: the squares of the
 * three differences are added one by one, and it stops as soon as the sum is over the range.
 *
 * rt_range answers the test against the first point. Near: the whole routine is done, back at pr with r0 = 0. Not near: the PC
 * is at 0x8C091978, where the game's own code asks the next point and, when none is near, has the object removed. What the
 * routine leaves: r2 = the first point's variable, r3 = the point, r4 = the point + 40, fr3, fr5 and fr6 (and fr0) the
 * differences as far as they were made, fr4 the sum, fr7 the range, fr8 to fr10 the point; the saved registers and the point in
 * the eight words under r15.
 *
 * No branch goes backward. Declined (0): FPSCR.PR or SZ; a stack outside the first megabyte at 0x8C000000, or a pointer that is
 * not above it at 0x8C...... with 64 bytes to the end of main RAM (one compare each: nothing that is read was written just before);
 * a place not on 4 bytes; the entry's bit 3; a range without an exponent (0 above all); a watched line under the stack words;
 * too few instructions left. outer is a constant in each caller, and so is only_near (rt_range_if): declined too unless the first
 * point is near (a whole function's call, game_native.c gc_range: there the rest of the routine is a call of its own). */
#define RT_RANGE_OUTER 0x8C09190Cu
#define RT_RANGE_INNER 0x8C091928u
#define RT_RANGE_NEXT 0x8C091978u
#define RT_POINT1 0x8C18B72Cu
#define RT_HI(a) (g_ram_arr + ((a) - 0x8C000000u))      /* the host's address of a, which is known to lie at 0x8C...... */

static inline f32 rt_f32a(const u8 *p) { f32 v; memcpy(&v, __builtin_assume_aligned(p, 4), 4); return v; }

static inline __attribute__((always_inline)) s32 rt_range_if(Sh4 *restrict c, const s32 left, u32 *restrict pc, const int outer,
                                                             const int only_near) {
    u32 *const r = c->r, *const fr = c->fr;
    const u32 S = r[15], sw = S - 32u, r4 = r[4], lim = 0x8CFFFFC0u - S;
    if (UNLIKELY((sw & 0xFFF00003u) != 0x8C000000u) || UNLIKELY(c->fpscr & (FPSCR_PR | FPSCR_SZ)) || NOFIT(left < 83) ||
        UNLIKELY(r4 - S > lim)) return 0;
    const u32 e = rt_r32(RT_HI(r4) + 28), pos = rt_r32(RT_HI(r4) + 32), p0 = rt_r32(RT_HI(RT_POINT1));
    u16 lines;                                  /* the two (or one and the next) that hold the stack words */
    memcpy(&lines, &g_code_line[(sw & (RAM_SIZE - 1u)) >> 5], 2);
    if ((UNLIKELY(lines) && !RT_PLANT(12)) || UNLIKELY(pos - S > lim) || UNLIKELY(p0 - S > lim) || UNLIKELY((pos | p0) & 3u))
        return 0;
    u32 range = outer ? 0x48242900u : fr[4];    /* 410 squared, from the literal pool */
    if (e) {
        if (UNLIKELY(e - S > lim) || (UNLIKELY(RT_HI(e)[2] & 8u) && !RT_PLANT(13))) return 0;
        if (outer) range = rt_r32(RT_HI(e) + 12);
    }
    if (UNLIKELY(!(range & 0x7F800000u))) return 0;
    const u8 *const q = RT_HI(pos), *const p = RT_HI(p0);
    const f32 far = u2f(range), x = rt_f32a(q + 32), y = rt_f32a(q + 36), z = rt_f32a(q + 40);
    const f32 px = rt_f32a(p + 32), py = rt_f32a(p + 36), pz = rt_f32a(p + 40);
    const f32 dx = FCANON(x - px);
    f32 d = FCANON(dx * dx), dy = y, dz = z, f0 = u2f(fr[0]);
    s32 cost = 0;
    if (LIKELY(!(d > far))) {
        f0 = dy = FCANON(y - py);
        d = FCANON(dy * dy + d);
        cost = 5;
        if (LIKELY(!(d > far))) {
            f0 = dz = FCANON(z - pz);
            d = FCANON(dz * dz + d);
            cost = d > far ? 10 : 20;             /* (near: 2 for 3 at the leaf's end, and 0x8C0919B6 to the rts) */
        }
    }
    const int near = cost == 20;
    if (only_near && UNLIKELY(!near) && !RT_PLANT(27)) return 0;
    cost += e ? (outer ? 63 : 51) : (outer ? 58 : 48);
    RT_REF(RTN_RANGE, c, outer ? RT_RANGE_OUTER : RT_RANGE_INNER, left, cost, RT_SPAN(RT_HI(sw), 32u), RT_NONE, RT_NONE);
    u8 *const w = RT_HI(sw);
    rt_w32(w, p0);
    rt_w32(w + 4, c->pr);
    memcpy(__builtin_assume_aligned(w + 8, 4), &fr[12], 16);
    memcpy(__builtin_assume_aligned(w + 24, 4), &r[13], 8);
    c->mem_stores += outer ? 9u : 8u;
    r[0] = 0;
    r[2] = RT_POINT1;
    r[3] = p0;
    r[4] = p0 + 40u;
    fr[0] = f2u(f0); fr[3] = f2u(dx); fr[4] = f2u(d); fr[5] = f2u(dy); fr[6] = f2u(dz); fr[7] = range;
    fr[8] = f2u(px); fr[9] = f2u(py); fr[10] = f2u(pz);
    if (LIKELY(near)) {
        SET_T(c, 0);
        *pc = c->pr;
        return cost;
    }
    SET_T(c, 1);
    fr[12] = range; fr[13] = f2u(y); fr[14] = f2u(x); fr[15] = f2u(z);
    r[14] = r4;
    r[15] = sw;
    c->pr = 0x8C091974u;
    *pc = RT_RANGE_NEXT;
    return cost;
}
static inline __attribute__((always_inline)) s32 rt_range(Sh4 *restrict c, const s32 left, u32 *restrict pc, const int outer) {
    return rt_range_if(c, left, pc, outer, 0);
}

/* ==== 0x8C652480: words copied into or out of video memory ================================================================
 *
 * The library's copy: r0 = [r5]+, r6 - 1, [r4] = r0, r4 + 4, until r6 is 0: 5 instructions and one store a word. In a level load
 * about two million words go this way, two thirds of them textures on their way to video memory (a store there is worked out from
 * its address, word by word), the rest out of it. rt_words copies as many of the next m words as lie next to each other in both
 * memories. A store into video memory marks its 4 KiB page as written (g_vram_dirty; the texture cache asks at the next render,
 * on this thread), so each page the copy touches is marked once.
 *
 * Words on their way to main RAM stop before the first watched code line, so that each line is looked at once a copy: the store
 * into that line goes the old way.
 *
 * Declined (0, nothing written): an address that is not a multiple of 4; anything but main RAM on one side and video memory, by
 * its 64-bit addresses, on the other; a watched code line under the first word that goes to main RAM; the host's hook on slow
 * stores. */
#define RT_VRAM(a) (((a) & 0x1D000000u) == 0x04000000u && (a) < 0xE0000000u)

typedef struct RtBlk { u32 w[8]; } RtBlk;
static inline void rt_move(u8 *to, const u8 *from, u32 words) {     /* 4-aligned, apart */
    for (; words >= 8u; words -= 8u, to += 32, from += 32) {
        __builtin_prefetch(from + 96);
        *(RtBlk *)__builtin_assume_aligned(to, 4) = *(const RtBlk *)__builtin_assume_aligned(from, 4);
    }
    for (; words; words--, to += 4, from += 4) rt_w32(to, rt_r32(from));
}

/* how many of the m words at offset ro of main RAM lie before the first watched code line */
static inline u32 rt_unwatched(const u32 ro, const u32 m) {
    for (u32 l = ro >> 5, e = (ro + 4u * m - 1u) >> 5; l <= e; l++)
        if (g_code_line[l] && !RT_PLANT(18)) return l << 5 > ro ? ((l << 5) - ro) >> 2 : 0u;
    return m;
}

static u32 rt_words(Sh4 *restrict c, const s32 left, u32 m) {
    u32 *const r = c->r;
    const u32 s = r[5], d = r[4], so = RT_OFF(s), ro = RT_OFF(d);
    if (((s | d) & 3u) && !RT_PLANT(16)) return 0;
#ifndef __3DS__
    if (g_io_write_hook) return 0;
#endif
    const u8 *from;
    u8 *to;
    if (RT_VRAM(d) && MEM_RAM(s)) {
        const u32 vo = d & (RT_PLANT(17) ? 2u * VRAM_SIZE - 1u : VRAM_SIZE - 1u);
        if (m > (RAM_SIZE - so) >> 2) m = (RAM_SIZE - so) >> 2;
        if (m > (VRAM_SIZE - vo) >> 2 && !RT_PLANT(15) && !RT_PLANT(17)) m = (VRAM_SIZE - vo) >> 2;
        from = g_ram_arr + so;
        to = g_vram + vo;
        RT_REF(RTN_COPY, c, 0x8C652480u, left, (s32)(5u * m), RT_SPAN(to, 4u * m), RT_SPAN(g_vram_dirty, sizeof g_vram_dirty),
               RT_NONE);
        for (u32 p = vo >> 12, e = (vo + (RT_PLANT(14) ? 0u : 4u * m - 1u)) >> 12; p <= e; p++)
            if (!(RT_PLANT(15) || RT_PLANT(17)) || p < VRAM_SIZE >> 12) g_vram_dirty[p] = 1;
    } else if (RT_VRAM(s) && MEM_RAM(d)) {
        const u32 vo = s & (VRAM_SIZE - 1u);
        if (m > (VRAM_SIZE - vo) >> 2) m = (VRAM_SIZE - vo) >> 2;
        if (m > (RAM_SIZE - ro) >> 2) m = (RAM_SIZE - ro) >> 2;
        m = rt_unwatched(ro, m);
        if (!m) return 0;
        from = g_vram + vo;
        to = g_ram_arr + ro;
        RT_REF(RTN_COPY, c, 0x8C652480u, left, (s32)(5u * m), RT_SPAN(to, 4u * m), RT_NONE, RT_NONE);
    } else return 0;
    rt_move(to, from, m);
    r[0] = rt_r32(from + 4u * m - 4u);
    r[4] = d + 4u * m;
    r[5] = s + 4u * m;
    r[6] -= m;
    SET_T(c, r[6] == 0);
    c->mem_stores += m;
    (void)left;
    return m;
}

/* ==== 0x8C664A3C: the records a scan passes without a hit =================================================================
 *
 * 4,096 records of 24 bytes are walked for the one at address r4 (r5 the record, r6 its flag word, r1 the end), and the walk goes
 * on to the end after it: 24,576 instructions, several hundred times a level load. Which record it is follows from the
 * addresses. A pass without a hit reads and writes no memory: 6 instructions, r5 and r6 + 24, T = 0 and the branch back.
 * rt_misses passes over the records before the next hit, but never the last pass of the walk (it does not branch back): the hit
 * and the last pass run as they did.
 *
 * The idle detector is asked at every branch back. It cannot find the CPU where it was, as r5 grows with every pass; what it
 * keeps is worked out (idle_after; when the branch does not reset it, the count goes on and its last snapshot moves). Declined
 * (0): fewer than two passes to skip, or a snapshot still to be compared whose r5 lies ahead. */
#define RT_SCAN_HEAD 0x8C664A3Cu

static u32 rt_misses(Sh4 *restrict c, const s32 left) {
    u32 *const r = c->r;
    const u32 a = r[5], f = r[6], h = r[4] - a;
    if (a >= r[1]) return 0;
    u32 n = (r[1] - a - 1u) / 24u + (RT_PLANT(20) ? 1u : 0u);   /* the passes that branch back */
    if (h / 24u < n && h % 24u == 0 && !RT_PLANT(19)) n = h / 24u;      /* the hit's own pass is not skipped */
    if (NOFIT((u32)left / 6u < n)) n = (u32)left / 6u;
    if (n < 2u) return 0;
    const int resets = idle_resets(c, RT_SCAN_HEAD);
    if (!resets && c->idle_valid && c->idle_snap[5] > a) return 0;
    RT_REF(RTN_SCAN, c, RT_SCAN_HEAD, left, (s32)(6u * n), RT_NONE, RT_NONE, RT_NONE);
    u32 j;                                              /* the branch whose registers the snapshot holds, from 1; 0: as it was */
    if (resets) j = idle_after(c, RT_SCAN_HEAD, n);
    else {
        const u32 p0 = c->idle_passes, p = p0 + n;
        c->idle_passes = p;
        j = (p & ~3u) > p0 ? (p & ~3u) - p0 : 0u;
        if (j) { c->idle_valid = 1; idle_state(c, c->idle_snap); }
    }
    if (j) {
        c->idle_snap[5] = a + 24u * j;
        c->idle_snap[6] = f + 24u * j;
        c->idle_snap[16] &= ~1u;
    }
    r[5] = a + 24u * n;
    r[6] = f + 24u * n;
    SET_T(c, 0);
    return n;
}

/* ==== 0x8C04C5E0: files unpacked (PRS) ===================================================================================
 *
 * r4 the packed bytes, r5 where they go, r6 the control bits not used yet, r7 their number + 1. A 1 bit is a byte as it is; 0 0
 * and two bits more a copy of 2 to 5 bytes from up to 256 back; 0 1 a copy of 3 to 9, or with a third byte of 1 to 256, from up
 * to 8,192 back; two zero bytes there end the file (game_native.c gn_prs has the code). A level load unpacks 6 MB: 1.4 million
 * single bytes and 0.8 million copies.
 *
 * rt_prs starts at the loop's head 0x8C04C5FA and takes token after token on host pointers. What the game's code charges follows
 * from what was done: 7 instructions for a single byte; 21, 23 or 26 for a copy's head (short, long, with a third byte), 5 for
 * each of its bytes and 2; 3 more wherever a new control byte is read. So the charge is 7 (bytes written) and something that
 * moves at copies and control bytes only: rem - 7 d is what may still be charged. The registers, T, the store count and the idle
 * detector are written once at the end: every token asks the detector at a branch back and stores, so it is always reset, and
 * the last branch says what it holds.
 *
 * One look, where a token begins without a control bit and at every copy, answers for all that can follow before the next one
 * (RT_PRS_ROOM: 8 single bytes, two control bytes and a copy's head, 88), and it asks for one thing, the charge. The other limits
 * are turned into it: a byte written costs 5 or more, so 5 for each byte up to the first line that holds watched code (the lines
 * are looked at 4 KiB ahead, rt_prs_lines) or to the end of RAM; a byte read costs 6 or more, so 6 for each up to
 * RT_PRS_AHEAD before the end of RAM. The source may lie anywhere, on the bytes written too: every byte is read when the
 * game reads it.
 *
 * It leaves at one of three heads of the game's code: 0x8C04C5FA, between two tokens; 0x8C04C63C, with a copy that it does not do
 * itself (one that is over the limit, or comes from in front of RAM); 0x8C04C64A, a long copy whose two bytes are zeros (the
 * end). Declined (0, nothing written): a register that does not hold what the routine's first lines put there; source or target
 * outside main RAM; an interrupt that waits; a detector already at one of the branches with no store since (no token leaves
 * that); no room for a first token. */
#define RT_PRS_BITS 0x8C04C5FAu     /* between two tokens */
#define RT_PRS_LIT 0x8C04C5F4u
#define RT_PRS_COPY 0x8C04C63Cu
#define RT_PRS_LONG 0x8C04C64Au
#define RT_PRS_ADD 0x8C04C638u
#define RT_PRS_ROOM 100
#define RT_PRS_AHEAD 64u

/* The first line from safe on that holds watched code, or the end of RAM, or 4 KiB on (as the start of the line) */
static __attribute__((noinline)) u8 *rt_prs_lines(u8 *safe) {
    u32 l = (u32)(safe - g_ram_arr) >> 5, e = l + 128u;
    if (e > RAM_SIZE >> 5) e = RAM_SIZE >> 5;
    if (RT_PLANT(21)) return g_ram_arr + (e << 5);
    while (l + 4u <= e && !rt_r32(g_code_line + l)) l += 4u;
    while (l < e && !g_code_line[l]) l++;
    return g_ram_arr + (l << 5);
}

static __attribute__((noinline)) s32 rt_prs(Sh4 *restrict c, const s32 left, u32 *restrict pc) {
    u32 *const r = c->r;
    const u32 so = RT_OFF(r[4]), o0 = RT_OFF(r[5]), r7 = r[7], r6 = r[6];
    if (!MEM_RAM(r[4]) || !MEM_RAM(r[5]) || r[9] != 0xFFFFFF00u || r[8] != 0xFFFFE000u || r7 - 1u > 8u || c->irq_dirty ||
        r6 << (9u - r7) >> (9u - r7) != r6 || so > RAM_SIZE - RT_PRS_AHEAD ||
        (c->idle_stores == c->mem_stores &&
         (c->idle_target == RT_PRS_LIT || c->idle_target == RT_PRS_COPY || c->idle_target == RT_PRS_ADD))) return 0;
    const u8 *s = g_ram_arr + so;
    u8 *d = g_ram_arr + o0, *const d0 = d;
    u32 byte = r6 << (9u - r7);             /* the control byte, as the game's sign-extended load has it */
    u32 bits = (r6 & ((1u << (r7 - 1u)) - 1u)) | 1u << (r7 - 1u);   /* the bits not used yet, a 1 above them: 1 = none left */
    const u8 *after = NULL, *from = NULL;   /* the last copy: the bytes after it and after what it copied */
    u32 n = 0, to = RT_PRS_BITS;
    s32 head = 0;
    /* the charge that the slice and the source allow; as far as the lines are known (whole: they are not what limits) */
    s32 most = NOFIT(1) ? left : 0x40000000;
    if (most > (s32)(6u * (RAM_SIZE - RT_PRS_AHEAD - so)) && !RT_PLANT(23)) most = (s32)(6u * (RAM_SIZE - RT_PRS_AHEAD - so));
    most -= RT_PRS_ROOM;
    if (most < 0) return 0;
    u8 *safe = g_ram_arr + (o0 & ~31u);
    s32 lim = -RT_PRS_ROOM;                 /* what rem has been given */
#define RT_PRS_7(q) (7u * (u32)(q))         /* (of the host's address, modulo 2^32: only differences count) */
    u32 rem = (u32)lim + RT_PRS_7((uintptr_t)d);
#define RT_PRS_OVER(q) ((s32)(rem - RT_PRS_7((uintptr_t)(q))) < 0)
    /* the look failed: more lines? The new limit counts from the charge so far, all of it at q */
#define RT_PRS_MORE(q) \
    do { \
        const s32 was_ = lim, now_ = lim - (s32)(rem - RT_PRS_7((uintptr_t)(q))); \
        if (lim == most) break; \
        safe = rt_prs_lines(safe); \
        lim = now_ + 5 * (s32)(safe - (q)) - RT_PRS_ROOM; \
        if (lim > most) lim = most; \
        if (lim < was_) lim = was_; \
        rem += (u32)(lim - was_); \
    } while (0)
#define RT_PRS_READ()       /* the next control byte */ \
    do { \
        byte = (u32)(s32)(s8)*s++; \
        __builtin_prefetch(s + 64); __builtin_prefetch(d + 64, 1); \
        bits = (byte & 0xFFu) | 0x100u; \
        rem -= 3u; \
    } while (0)
#define RT_PRS_BIT(b) do { if (UNLIKELY(bits == 1u)) RT_PRS_READ(); (b) = bits & 1u; bits >>= 1; } while (0)
    if (RT_PRS_OVER(d)) { RT_PRS_MORE(d); if (RT_PRS_OVER(d)) return 0; }
    for (;;) {
        u32 b, w;
        if (bits == 1u) {
            if (UNLIKELY(RT_PRS_OVER(d))) { RT_PRS_MORE(d); if (RT_PRS_OVER(d)) break; }
        read:
            RT_PRS_READ();
        }
        while (bits & 1u) {                 /* single bytes */
            const u8 v = *s++;
            *d++ = v;
            bits >>= 1;
            if (bits == 1u) goto next;
        }
        bits >>= 1;
        RT_PRS_BIT(b);
        if (b) {
            w = s[0] | (u32)s[1] << 8;
            if (UNLIKELY(!w)) { to = RT_PRS_LONG; break; }
            s += 2;
            from = d + (s32)(w >> 3) - 8192;
            n = w & 7u;
            head = 23;
            if (n) n += 2u;
            else { n = *s++ + 1u; head = 26; }
        } else {
            RT_PRS_BIT(b);
            RT_PRS_BIT(w);
            n = 2u * b + w + 2u;
            from = d + (s32)*s++ - 256;
            head = 21;
        }
        u8 *const end = d + n;
        rem -= (u32)(head + 2) - 2u * n;
        if (UNLIKELY(RT_PRS_OVER(end)) || UNLIKELY(from < g_ram_arr)) {
            rem += (u32)(head + 2) - 2u * n;
            RT_PRS_MORE(d);
            rem -= (u32)(head + 2) - 2u * n;
            if (RT_PRS_OVER(end) || from < g_ram_arr) {
                rem += (u32)(head + 2) - 2u * n;
                to = RT_PRS_COPY;
                break;
            }
        }
        /* forward, one by one as far as anyone can tell: a copy may repeat its own bytes */
        if (n >= 4u && (LIKELY((u32)(d - from) >= 4u) || RT_PLANT(22)))
            do { rt_w32u(d, rt_r32(from)); d += 4; from += 4; } while (end - d >= 4);
        while (d != end) { const u8 v = *from++; *d++ = v; __asm__("" ::: "memory"); /* (stays a loop) */ }
        after = d;
        if (UNLIKELY(bits == 1u)) goto read;
    next:;
    }
    const u32 out = (u32)(d - d0);
    s32 cost = lim - (s32)(rem - RT_PRS_7((uintptr_t)d));
#undef RT_PRS_7
#undef RT_PRS_OVER
#undef RT_PRS_MORE
#undef RT_PRS_READ
#undef RT_PRS_BIT
    if (to == RT_PRS_BITS && !out) return 0;
    if (to == RT_PRS_COPY) cost += head;
    else if (to == RT_PRS_LONG) cost += 8;
    r[4] += (u32)(s - (g_ram_arr + so));
    if (to == RT_PRS_COPY) { r[0] = n; r[2] = r[5] + (u32)(from - d0); }
    else if (after) { r[0] = 0; r[2] = r[5] + (u32)(from - d0); }
    r[5] += out;
    r[7] = 32u - (u32)__builtin_clz(bits);
    r[6] = byte >> (9u - r[7]);
    c->mem_stores += out;
    if (out) {
        r[1] = (u32)(s32)(s8)d[-1];
        const int single = d != after;                      /* the last token */
        c->idle_target = single ? RT_PRS_LIT : RT_PRS_BITS;
        c->idle_stores = c->mem_stores - (single && !RT_PLANT(24) ? 1u : 0u);
        c->idle_valid = 0;
        c->idle_passes = 0;
    }
    if (to == RT_PRS_COPY && head != 21) {
        r[1] = (u32)(s32)(s8)s[head == 23 ? -1 : -2] << 8;
        c->idle_target = head == 23 ? RT_PRS_ADD : RT_PRS_COPY;
        c->idle_stores = c->mem_stores;
        c->idle_valid = 0;
        c->idle_passes = 0;
    }
    SET_T(c, to != RT_PRS_COPY || head == 26);
    *pc = to;
    return cost;
}

#if !defined(__3DS__) && !defined(RT_TEST)
/* The check of rt_prs, which writes as it goes: the target as it was is kept (a byte costs 5 instructions at least), and put back
 * for the interpreter's turn. */
static s32 rt_prs_checked(Sh4 *restrict c, const s32 left, u32 *restrict pc) {
    static Sh4 was;
    static u8 *old, *now;
    const u32 o = RT_OFF(c->r[5]);
    u32 most = (u32)left / 5u + 16u;
    if (most > RAM_SIZE - o) most = RAM_SIZE - o;
    if (!old && (!(old = (u8 *)malloc(RAM_SIZE)) || !(now = (u8 *)malloc(RAM_SIZE)))) { printf("rt_prs: no memory\n"); exit(2); }
    was = *c;
    memcpy(old, g_ram_arr + o, most);
    const s32 cost = rt_prs(c, left, pc);
    if (!cost) return 0;
    const u32 n = c->r[5] - was.r[5];
    memcpy(now, g_ram_arr + o, n);
    memcpy(g_ram_arr + o, old, n);
    RT_REF(RTN_PRS, &was, RT_PRS_BITS, left, cost, RT_SPAN(g_ram_arr + o, most));
    memcpy(g_ram_arr + o, now, n);
    rt_cmp(RTN_PRS, c, *pc, left - cost);
    return cost;
}
#define RT_PRS(c, left, pc) (UNLIKELY(g_rt_check) ? rt_prs_checked(c, left, pc) : rt_prs(c, left, pc))
#else
#define RT_PRS(c, left, pc) rt_prs(c, left, pc)
#endif

/* ==== 0x8C64E6EE: the record with a given first word =====================================================================
 *
 * r4 an array of 68-byte records, r5 their number, r6 the word wanted, r7 the index: one record after the other, 13 instructions
 * each. A level load looks at 1.6 million of them, about 1,900 a search. A pass that does not find it reads one word and
 * writes no memory: r1 the record, r2 its word, r3 the index, r7 + 1, T = 0 and the branch back.
 *
 * rt_other passes over the records before the one wanted, but never the array's last (it does not branch back): that one and the
 * hit run as they did. The idle detector as in rt_misses: r7 grows with every pass. Declined (0): fewer than two records to
 * pass over; records that are not aligned words in one mirror of main RAM; a snapshot that the first compare, one of the next four
 * passes, could find equal (its r7 lies 1 to 4 ahead: no loop leaves that). */
#define RT_FIND_HEAD 0x8C64E6EEu
#define RT_FIND_BYTES 68u

static u32 rt_other(Sh4 *restrict c, const s32 left) {
    u32 *const r = c->r;
    const u32 i0 = r[7], want = r[6], a = r[4] + RT_FIND_BYTES * i0;
    if (i0 >= r[5]) return 0;
    u32 most = r[5] - i0 - (RT_PLANT(25) ? 0u : 1u);        /* the passes that branch back when nothing is found */
    if (NOFIT((u32)left / 13u < most)) most = (u32)left / 13u;
    if (most < 2u || !MEM_RAM(a) || (a & 3u)) return 0;
    const u32 fit = (RAM_SIZE - RT_OFF(a)) / RT_FIND_BYTES; /* whole records up to the end of the mirror */
    if (most > fit) most = fit;
    const u8 *const first = g_ram_arr + RT_OFF(a), *const end = first + RT_FIND_BYTES * most, *p = first;
    for (; (u32)(end - p) >= 4u * RT_FIND_BYTES; p += 4u * RT_FIND_BYTES) {
        __builtin_prefetch(p + 8u * RT_FIND_BYTES); __builtin_prefetch(p + 9u * RT_FIND_BYTES);
        __builtin_prefetch(p + 10u * RT_FIND_BYTES); __builtin_prefetch(p + 11u * RT_FIND_BYTES);
        if (rt_r32(p) == want) goto hit;
        if (rt_r32(p + RT_FIND_BYTES) == want) { p += RT_FIND_BYTES; goto hit; }
        if (rt_r32(p + 2u * RT_FIND_BYTES) == want) { p += 2u * RT_FIND_BYTES; goto hit; }
        if (rt_r32(p + 3u * RT_FIND_BYTES) == want) { p += 3u * RT_FIND_BYTES; goto hit; }
    }
    for (; p != end; p += RT_FIND_BYTES) if (rt_r32(p) == want) break;
hit:;
    const u32 n = (u32)(p - first) / RT_FIND_BYTES + (RT_PLANT(26) && p != end ? 1u : 0u);
    if (n < 2u) return 0;
    const int resets = idle_resets(c, RT_FIND_HEAD);
    if (!resets && c->idle_valid && c->idle_snap[7] - i0 - 1u < 4u) return 0;
    RT_REF(RTN_FIND, c, RT_FIND_HEAD, left, (s32)(13u * n), RT_NONE, RT_NONE, RT_NONE);
    u32 j;                                              /* the branch whose registers the snapshot holds, from 1; 0: as it was */
    if (resets) j = idle_after(c, RT_FIND_HEAD, n);
    else {
        const u32 p0 = c->idle_passes, q = p0 + n;
        c->idle_passes = q;
        j = (q & ~3u) > p0 ? (q & ~3u) - p0 : 0u;
        if (j) { c->idle_valid = 1; idle_state(c, c->idle_snap); }
    }
    if (j) {
        c->idle_snap[1] = a + RT_FIND_BYTES * (j - 1u);
        c->idle_snap[2] = rt_r32(first + RT_FIND_BYTES * (j - 1u));
        c->idle_snap[3] = i0 + j - 1u;
        c->idle_snap[7] = i0 + j;
        c->idle_snap[16] &= ~1u;
    }
    r[1] = a + RT_FIND_BYTES * (n - 1u);
    r[2] = rt_r32(first + RT_FIND_BYTES * (n - 1u));
    r[3] = i0 + n - 1u;
    r[7] = i0 + n;
    SET_T(c, 0);
    return n;
}

/* ==== 0x8C0342E0: every object against every other =======================================================================
 *
 * Once a step the game looks which objects touch. Their collision records stand in nine rows (a u16 number and that many
 * pointers), one row for the players and eight for kinds of objects, and 19 loops put the entries of one row against those of
 * another: 40 to 200 pairs a step in a stage, 2,400 in Sky Chase 2, and nearly all of them are too far apart. For each pair one of
 * four routines (0x8C0335D4, 0x8C033800, 0x8C033A10, 0x8C033DAE) saves its registers, fetches both positions, adds up the squares
 * of the differences, asks 0x8C03339E whether a player may aim at the second object (then, closer than 100, it goes into a list of
 * the player's), compares with the square of the radii's sum and leaves: 90 instructions or more, 15 or 16 stores.
 *
 *   a record: +0 s16, 0 = a player's; +2 u16, 0x800 = may be aimed at; +8 the radius; +12 its shapes; +16 leads to the task, whose
 *   word at +32 is the object's position block (its kind u8 at +2; x, y, z at +32)
 *
 * rt_pairs is the whole pass, from 0x8C0342E0 to 0x8C034316: the loops with their registers and stack frames as the game has them,
 * and in each loop rt_row over the pairs that are too far apart. What such a pair leaves behind (up to 16 stack words, 16
 * registers) is overwritten by the next one, so it is written once, for the last of a run (rt_pair_left). A pair that could
 * touch is the game's own business: rt_pairs leaves at the routine's first instruction as the loop's call does, and goes on when it
 * is asked again at the call's return address (game_native.c gn_pairs says how). Nothing is kept meanwhile: a position, a radius or a
 * row that the game changes in between is read again.
 *
 * rt_row mostly needs one difference: with |dx| >= |rA + rB| the sum of the squares is not under the square of the radii's sum,
 * because every product and sum is rounded the same way (rounding keeps the order), and with one that is not a number the game
 * says "too far" too. The two are compared as integers. For the list the same holds with 100 in the radii's place.
 *
 * Every pass stores, so each branch back resets the idle detector and the last one says what it holds (rt_back). Where a branch
 * back would not reset it (entries with nothing to meet) the game's code goes on. Declined (0, nothing written): FPSCR.PR or
 * SZ; a stack outside the first megabyte at 0x8C000000; a watched line under a word that every pass writes; coming back,
 * registers that do not hold what the loop put there. Left to the game's code, as if it could touch: a pair with a pointer that is
 * not above the stack at 0x8C...... on 4 bytes, one without shapes where the routine asks for them, the first player against the
 * second, an object for a list that is full or on a watched line, and every pair of the ninth loop (0x8C033CDC, which has no
 * such test). */
#define RT_PAIRS 0x8C0342E0u        /* the pass */
#define RT_PAIRS_END 0x8C034316u    /* its end: the game goes on with another routine */
#define RT_PAIR_MAX 180             /* no pair answered here costs more instructions, its pass of the loop included */
#define RT_PAIR_LOOPS 19u
#define RT_PAIR_STACK 104u          /* bytes under r15 at 0x8C0342E0 that the pass writes, the four routines' included */
#define RT_CODE 0x8C030000u         /* the 16-bit places below count from here */
#define RT_PAIRS_OFF 0x8C19B3A8u    /* s16: not 0 = no pass this time */
#define RT_PLAYERS 0x8C78C548u      /* the position blocks of the first and the second player */

enum { RT_P_D4, RT_P_800, RT_P_A10, RT_P_DAE, RT_P_CDC };       /* what a loop calls */
static const u16 k_rt_fn[] = {0x35D4, 0x3800, 0x3A10, 0x3DAE, 0x3CDC};
/* a pair that is too far apart, no player's: its instructions there, and where the test for it returns to */
static const u8 k_rt_fn_cost[] = {90, 90, 93, 91};
static const u16 k_rt_fn_ret[] = {0x35FC, 0x3828, 0x3A48, 0x3DE4};
/* the loops: the head (where the call returns to is 6 bytes on, in loops 16 and 17 8), what they call, a pass's instructions */
static const struct { u16 head; u8 fn, pass; } k_rt_loop[RT_PAIR_LOOPS] = {
    {0x3F30, RT_P_D4, 5}, {0x3F48, RT_P_D4, 5}, {0x3F64, RT_P_800, 5}, {0x3F80, RT_P_800, 5}, {0x3F9C, RT_P_A10, 5},
    {0x3FB8, RT_P_A10, 5}, {0x3FD4, RT_P_D4, 5}, {0x3FF0, RT_P_D4, 5}, {0x400C, RT_P_CDC, 5},  /* 0 to 8: a player against all */
    {0x4042, RT_P_D4, 5}, {0x405E, RT_P_D4, 5}, {0x407A, RT_P_D4, 5}, {0x4096, RT_P_D4, 5}, {0x40B2, RT_P_D4, 5},
    {0x40CE, RT_P_D4, 7},                                       /* 9 to 14: the second row against the rows 2 to 7 */
    {0x419C, RT_P_D4, 9}, {0x41DC, RT_P_DAE, 10}, {0x421C, RT_P_DAE, 10},      /* row 3 against itself, 4 and 5 */
    {0x4286, RT_P_D4, 8}};                                      /* row 5 against itself */
/* the rows: where their numbers are, and their pointers */
static const struct { u32 n, at; } k_rt_rows[] = {
    {0x8C745618u, 0x8C745628u}, {0x8C74561Au, 0x8C745648u}, {0x8C752B18u, 0x8C745848u}, {0x8C752B1Au, 0x8C745A48u},
    {0x8C74561Cu, 0x8C745E48u}, {0x8C74561Eu, 0x8C746648u}, {0x8C745620u, 0x8C746848u}, {0x8C745622u, 0x8C746C48u},
    {0x8C745624u, 0x8C747048u}};
/* the lists of what a player may aim at, {position block, squared distance} and a 0 after the last: the first player's, his of
 * kind 11, the second player's, his of kind 11; and what putting one in costs more than a pair that stays out */
static const struct { u32 n, at; u16 most, more; } k_rt_near[] = {
    {0x8C747648u, 0x8C73ED78u, 1160, 24}, {0x8C74764Au, 0x8C7411C0u, 512, 23}, {0x8C74764Cu, 0x8C7421C8u, 1160, 24},
    {0x8C74764Eu, 0x8C744610u, 512, 25}};
#define RT_HEAD(k) (RT_CODE + k_rt_loop[k].head)
#define RT_RET(k) (RT_HEAD(k) + ((k) == 16u || (k) == 17u ? 8u : 6u))

typedef struct RtPairs {
    s32 left;           /* instructions left of the slice */
    u32 stores;         /* the last pair's */
    u32 near, at;       /* the last pair went into the list k_rt_near[near - 1], at that place; 0: into none */
    u32 t, to, n;       /* the control code's: T, where the game's code goes on, the pairs left in the loop */
} RtPairs;

#define RT_U16(a) ((u32)rt_s16(RT_HI(a)) & 0xFFFFu)
#define RT_WATCHED(a) (g_code_line[((a) & (RAM_SIZE - 1u)) >> 5])
/* a is no pointer to a record, a task or a position block: not on 4 bytes, above the stack S, with 64 bytes to the end of RAM
 * (lim: those bytes / 4) */
#define RT_OUT(a) UNLIKELY((((a) - S) >> 2 | ((a) - S) << 30) > lim)

static u32 rt_aim(RtPairs *restrict p, const u32 list, const u32 e, const f32 d) {
    const u32 n = RT_U16(k_rt_near[list].n), at = k_rt_near[list].at + 8u * n;
    if (n >= k_rt_near[list].most || ((RT_WATCHED(at) || RT_WATCHED(at + 8u) || RT_WATCHED(k_rt_near[list].n)) && !RT_PLANT(31)))
        return 0;
    const u16 n1 = (u16)(n + 1u);
    rt_w32(RT_HI(at), e);
    rt_w32(RT_HI(at) + 4, f2u(d));
    rt_w32(RT_HI(at) + 8, 0);
    memcpy(__builtin_assume_aligned(RT_HI(k_rt_near[list].n), 2), &n1, 2);
    p->near = list + 1u;
    p->at = at;
    return k_rt_near[list].more;
}

/* The record at A against the n of a row whose pointers begin at row, in loop k: how many of them, from the first on, are too far
 * away to touch. Counts their instructions and stores. */
static __attribute__((noinline)) u32 rt_row(Sh4 *restrict c, RtPairs *restrict p, const u32 A, const u32 row, u32 n, const u32 k) {
    const u32 S = c->r[15], lim = (0x8CFFFFC0u - S) >> 2, fn = k_rt_loop[k].fn;
    const u32 any = fn < RT_P_A10 || RT_PLANT(29);      /* these two do not ask whether there are shapes */
    const u32 stores = 15u + (fn < RT_P_A10);           /* a pair's */
    if (fn == RT_P_CDC || RT_OUT(A)) return 0;
    const u8 *const a = RT_HI(A), *q = RT_HI(row), *const q0 = q, *const end = q + 4u * n;
    const u32 la = rt_r32(a + 16);
    if (RT_OUT(la) || !(any | rt_r32(a + 12))) return 0;
    const u32 ea = rt_r32(RT_HI(la) + 32);
    if (RT_OUT(ea)) return 0;
    const f32 ax = rt_f32a(RT_HI(ea) + 32), ay = rt_f32a(RT_HI(ea) + 36), az = rt_f32a(RT_HI(ea) + 40), ar = rt_f32a(a + 8);
    u32 each = (u32)k_rt_loop[k].pass + k_rt_fn_cost[fn];
#define RT_ROW_NEXT()       /* the next record and the difference in x; a pointer that is none ends the run */ \
        const u32 B = rt_r32(q); \
        if (RT_OUT(B)) break; \
        const u8 *const b = RT_HI(B); \
        const u32 lb = rt_r32(b + 16); \
        if (RT_OUT(lb) || UNLIKELY(!(any | rt_r32(b + 12)))) break; \
        const u32 eb = rt_r32(RT_HI(lb) + 32); \
        if (RT_OUT(eb)) break; \
        const u8 *const e = RT_HI(eb); \
        const f32 dx = FCANON(ax - rt_f32a(e + 32)), sum = FCANON(ar + rt_f32a(b + 8)); \
        const u32 adx = f2u(dx) << 1; \
        u32 least = f2u(sum) << 1
#define RT_ROW_SQUARES()    /* of the distance and of the radii's sum */ \
        const f32 dy = FCANON(ay - rt_f32a(e + 36)), dz = FCANON(az - rt_f32a(e + 40)), s2 = FCANON(sum * sum); \
        f32 d = FCANON(dy * dy); \
        d = FCANON(dx * dx + d); \
        d = FCANON(dz * dz + d)
    if (LIKELY(rt_s16(a))) {                            /* no player's: nothing but the distance */
        if (NOFIT((u32)p->left / each < n)) n = (u32)p->left / each;
        for (const u8 *const stop = q + 4u * n; q != stop; q += 4) {
            RT_ROW_NEXT();
            if (adx < least) {
                RT_ROW_SQUARES();
                if (s2 > d || (RT_PLANT(27) && s2 == d)) break;
            }
        }
        n = (u32)(q - q0) >> 2;
        p->left -= (s32)(n * each);
        c->mem_stores += stores * n;
        p->stores = stores;
        p->near = 0;
        return n;
    }
    /* a player's: 0x8C03339E asks whose, and whether the other one may be aimed at */
    const u32 p1 = rt_r32(RT_HI(RT_PLAYERS)), p2 = rt_r32(RT_HI(RT_PLAYERS) + 4), who = ea == p1 ? 1u : ea == p2 ? 2u : 0u;
    const u32 other = who == 1u ? p2 : 1u;              /* (1: no position block) */
    const s32 more0 = who == 1u ? 21 : 16, more1 = who == 1u ? 35 : who == 2u ? 33 : 25;
    const u8 *put = NULL;                               /* the last one that went into a list */
    s32 left = p->left;
    u32 into = 0;                                       /* the lists' stores */
    for (; q != end; q += 4) {
        if (NOFIT(left < RT_PAIR_MAX)) break;
        RT_ROW_NEXT();
        if (UNLIKELY(eb == other)) break;
        const u32 aim = b[3] & 8u;
        if (aim && least < 0x42C80000u << 1 && !RT_PLANT(28)) least = 0x42C80000u << 1;     /* 100 */
        if (adx < least) {
            RT_ROW_SQUARES();
            if (s2 > d) break;
            if (aim && 10000.0f > d && who) {
                const u32 more = rt_aim(p, 2u * who - 2u + (e[2] == 11u), eb, d);
                if (!more) break;
                left -= (s32)more;
                into += 4u;
                put = q;
            }
        }
        left -= (s32)each + (aim ? more1 : more0);
    }
#undef RT_ROW_NEXT
#undef RT_ROW_SQUARES
    n = (u32)(q - q0) >> 2;
    p->left = left;
    c->mem_stores += stores * n + into;
    if (!n || put != q - 4) p->near = 0;
    p->stores = stores + (p->near ? 4u : 0u);
    return n;
}

/* What the pair of the records at A and B, too far apart, leaves behind: the words under r15 and the registers. r8 to r14 are
 * those of the call. */
static __attribute__((noinline)) void rt_pair_left(Sh4 *restrict c, const RtPairs *restrict p, const u32 A, const u32 B, const u32 k) {
    u32 *const r = c->r, *const fr = c->fr;
    const u32 fn = k_rt_loop[k].fn, ret = RT_RET(k), back = RT_CODE + k_rt_fn_ret[fn];
    u8 *const w = RT_HI(r[15] - 64u);
    const u8 *const a = RT_HI(A), *const b = RT_HI(B);
    const u32 la = rt_r32(a + 16), ea = rt_r32(RT_HI(la) + 32), eb = rt_r32(RT_HI(rt_r32(b + 16)) + 32);
    const u8 *const x = RT_HI(ea) + 32, *const y = RT_HI(eb) + 32;
    const f32 dx = FCANON(rt_f32a(x) - rt_f32a(y)), dy = FCANON(rt_f32a(x + 4) - rt_f32a(y + 4)),
              dz = FCANON(rt_f32a(x + 8) - rt_f32a(y + 8));
    f32 d = FCANON(dy * dy);
    d = FCANON(dx * dx + d);
    d = FCANON(dz * dz + d);
    memcpy(__builtin_assume_aligned(w + 36, 4), &r[8], 28);
    if (fn == RT_P_DAE) {
        rt_w32(w + 4, A); rt_w32(w + 8, B); rt_w32(w + 12, B); rt_w32(w + 16, A);
        rt_w32(w + 20, back); rt_w32(w + 24, fr[14]); rt_w32(w + 28, fr[15]); rt_w32(w + 32, ret);
    } else {
        const int third = fn == RT_P_A10;
        rt_w32(w, third ? A : B); rt_w32(w + 4, third ? B : A); rt_w32(w + 8, B); rt_w32(w + 12, A);
        rt_w32(w + 16, back); rt_w32(w + 20, fr[14]);
        if (third) { rt_w32(w + 24, fr[15]); rt_w32(w + 32, ret); }
        else { rt_w32(w + 24, 0x49742400u); rt_w32(w + 28, ret); rt_w32(w + 32, fr[15]); }     /* a million: "never met" */
    }
    c->pr = ret;
    fr[0] = fn < RT_P_A10 ? 0x49742400u : f2u(dz);
    fr[3] = fr[4] = f2u(d);
    fr[5] = f2u(dx); fr[6] = f2u(dz);
    fr[7] = rt_r32(y + 4); fr[8] = rt_r32(x + 8); fr[9] = rt_r32(y + 8);
    r[0] = 0;
    r[4] = A;
    r[5] = B;
    const u32 id = (u32)rt_s16(a);
    if (id) { r[2] = r[7] = B; r[3] = id; r[6] = eb; return; }
    const u32 p1 = rt_r32(RT_HI(RT_PLAYERS)), p2 = rt_r32(RT_HI(RT_PLAYERS) + 4), aim = b[3] & 8u;
    fr[5] = 0x461C4000u;                                /* 10000 */
    r[1] = aim ? la : ea;
    r[2] = ea == p1 ? (aim ? p1 : eb) : (aim ? p2 : p1);
    r[3] = 0x800;
    r[6] = k_rt_near[2].n;
    r[7] = 0;
    if (p->near) {
        r[1] = eb;
        r[6] = k_rt_near[p->near - 1u].n;
        r[2] = (u32)rt_s16(RT_HI(r[6]));
        r[3] = k_rt_near[p->near - 1u].at;
        r[4] = p->at + 8u;
    }
}

/* a branch back to head after a store: the idle detector starts again */
static inline void rt_back(Sh4 *restrict c, const u32 head, const u32 stores) {
    c->idle_target = head;
    c->idle_stores = stores;
    c->idle_valid = 0;
    c->idle_passes = 0;
}

/* n pairs of loop k, from the one whose pointer r[ptr] points at: passes over the ones that are too far apart, with the registers
 * as after the last one's call (r[ptr] a pointer on, r[num], the number of the pair, one on). */
static u32 rt_run(Sh4 *restrict c, RtPairs *restrict p, const u32 k, const u32 A, const u32 n, const u32 ptr, const u32 num) {
    u32 *const r = c->r, m = rt_row(c, p, A, r[ptr], n, k);
    if (!m) return 0;
    const u32 B = rt_r32(RT_HI(r[ptr]) + 4u * m - 4u), back = m == n ? m - 1u : m;
    r[ptr] += 4u * m;
    if (num) r[num] += m - 1u;
    rt_pair_left(c, p, A, B, k);
    if (num) r[num]++;
    if (back) rt_back(c, RT_HEAD(k), c->mem_stores - (m == n && !RT_PLANT(30) ? p->stores : 0u));
    return m;
}

/* The pass's control code, one function each for 0x8C033F00, 0x8C03415E and 0x8C034250. k: the loop to go on with, whose tail is
 * done (p->n pairs are left in it), or RT_PAIR_LOOPS: from the start. They return 1 when the next one follows, 0 when the game's
 * code goes on at p->to. p->t is T; r15 is kept in the CPU, a routine's pushes and pops are done at once. */
/* a stretch of the game's code from the place at on: the slice may end here */
#define RT_SEG(at, cost) \
    do { if (NOFIT(p->left < (s32)(cost))) { p->to = (at); return 0; } p->left -= (s32)(cost); } while (0)
/* one that ends in a branch back to head unless nt; a branch that does not reset the detector is left to the game */
#define RT_SEG_BACK(at, cost, nt, head) \
    do { \
        const u32 nt_ = (nt); \
        if (NOFIT(p->left < (s32)(cost)) || (!nt_ && UNLIKELY(!idle_resets(c, (head))))) { p->to = (at); return 0; } \
        p->left -= (s32)(cost); \
        if (!nt_) rt_back(c, (head), c->mem_stores); \
        p->t = nt_; \
    } while (0)

static void rt_push(Sh4 *restrict c, const u32 first) {     /* r14 to r[first], pr */
    u32 sp = c->r[15];
    for (u32 i = 14; i >= first; i--) rt_w32(RT_HI(sp -= 4u), c->r[i]);
    rt_w32(RT_HI(sp -= 4u), c->pr);
    c->mem_stores += 16u - first;
    c->r[15] = sp;
}
static u32 rt_pop(Sh4 *restrict c, const u32 first) {       /* pr, r[first] to r14; returns pr */
    u32 sp = c->r[15];
    c->pr = rt_r32(RT_HI(sp));
    for (u32 i = first; i < 15u; i++) c->r[i] = rt_r32(RT_HI(sp += 4u));
    c->r[15] = sp + 4u;
    return c->pr;
}

/* The next pair of loop k, at r[ptr], is not answered here: on as the loop calls the game's routine for it. */
static int rt_call(Sh4 *restrict c, RtPairs *restrict p, const u32 k, const u32 A, const u32 ptr) {
    u32 *const r = c->r;
    const s32 room = NOFIT(1) ? RT_PAIR_MAX : 0;        /* (rt_row stops this long before the slice's end) */
    RT_SEG(RT_HEAD(k), room);
    p->left += room - (k == 16u || k == 17u ? 4 : 3);
    r[5] = rt_r32(RT_HI(r[ptr]));
    r[ptr] += 4u;
    r[4] = A;
    c->pr = RT_RET(k);
    p->to = RT_CODE + k_rt_fn[k_rt_loop[k].fn];
    return 0;
}

/* the players against every row, then the second row's entries against the rows 2 to 7 */
static int rt_pairs_1(Sh4 *restrict c, RtPairs *restrict p, u32 k) {
    u32 *const r = c->r;
    u32 x, at;
    if (k != RT_PAIR_LOOPS) goto pairs;
    RT_SEG(0x8C033F00u, 20);
    rt_push(c, 8);
    r[3] = k_rt_rows[0].n;
    r[4] = r[12] = k_rt_rows[0].at;
    r[8] = k_rt_rows[8].at; r[9] = k_rt_rows[1].n; r[10] = k_rt_rows[1].at;
    r[11] = r[4] + 4u * RT_U16(k_rt_rows[0].n);
    p->t = r[12] >= r[11];
    if (p->t) goto second;
player:
    RT_SEG(0x8C033F28u, 4);
    k = 0;
    r[14] = r[12] + 4u;
    p->t = r[14] >= r[11];
pairs:
    if (!p->t) {
        const u32 A = rt_r32(RT_HI(r[12])), n = (r[k ? 13 : 11] - r[14]) >> 2;
        if (rt_run(c, p, k, A, n, 14, 0) != n) return rt_call(c, p, k, A, 14);
        p->t = 1;
    }
    if (k == 8u) goto next_player;
    if (k == 14u) goto next_entry;
    at = RT_HEAD(k) + 10u;                              /* where a loop ends the next one's setup begins */
    k++;
setup:
    x = k < 9u ? k : k - 7u;                            /* the row */
    RT_SEG(at, k == 1u ? 7 : 9);
    if (k != 1u) {
        r[3] = k_rt_rows[x].n;
        r[k == 8u || k > 9u ? 4 : 2] = k_rt_rows[x].at;
    }
    r[14] = k_rt_rows[x].at;
    r[13] = r[14] + 4u * RT_U16(k_rt_rows[x].n);
    p->t = r[14] >= r[13];
    goto pairs;
next_player:
    RT_SEG_BACK(0x8C034016u, 3, r[12] + 4u >= r[11], 0x8C033F28u);
    r[12] += 4u;
    if (!p->t) goto player;
second:
    x = RT_U16(k_rt_rows[1].n);
    RT_SEG(0x8C03401Cu, x ? 8 : 10);
    r[4] = r[12] = k_rt_rows[1].at;
    r[11] = r[12] + 4u * x;
    p->t = !x;
    goto entry;
next_entry:
    x = r[12] + 4u >= r[11];
    RT_SEG_BACK(0x8C034142u, x ? 3 : 5, x, 0x8C034030u);
    r[12] += 4u;
entry:
    k = 9;
    at = 0x8C034030u;
    if (!p->t) goto setup;
    RT_SEG(0x8C03414Cu, 9);
    p->to = rt_pop(c, 8);
    return p->to == 0x8C03430Eu;
}

/* row 3's entries against each other, then against the rows 4 and 5 */
static int rt_pairs_2(Sh4 *restrict c, RtPairs *restrict p, u32 k) {
    u32 *const r = c->r;
    u32 x, n = p->n, m, all, A, i;
    if (k == 15u) goto third;
    if (k != RT_PAIR_LOOPS) { i = k - 8u; goto other; }
    RT_SEG(0x8C03430Eu, 2);
    c->pr = 0x8C034312u;
    RT_SEG(0x8C03415Eu, 18);
    rt_push(c, 8);
    r[15] -= 4u;
    r[9] = r[12] = 0;
    r[13] = k_rt_rows[3].at; r[14] = k_rt_rows[3].n;
    r[3] = RT_U16(k_rt_rows[3].n) - 1u;
    p->t = (s32)r[3] > 0;
    if (!p->t) goto rows;
again:
    RT_SEG(0x8C034182u, 13);
    r[11] = r[9] + 1u;
    r[2] = RT_U16(k_rt_rows[3].n);
    r[3] = r[11] & 0xFFFFu;
    r[10] = k_rt_rows[3].at + 4u * r[3];
    r[8] = k_rt_rows[3].at + 4u * (r[9] & 0xFFFFu);
    p->t = r[3] >= r[2];
    n = p->t ? 0u : r[2] - r[3];
third:
    if (n) {
        all = RT_U16(k_rt_rows[3].n);
        A = rt_r32(RT_HI(r[8]));
        m = rt_run(c, p, 15, A, n, 10, 11);
        if (m) { r[2] = all; r[3] = r[11] & 0xFFFFu; }
        if (m != n) return rt_call(c, p, 15, A, 10);
        p->t = 1;
    }
    all = RT_U16(k_rt_rows[3].n) - 1u;
    x = (r[9] + 1u) & 0xFFFFu;
    RT_SEG_BACK(0x8C0341AEu, 7, (s32)x >= (s32)all, 0x8C034182u);
    r[2] = x;
    r[3] = all;
    r[9]++;
    if (!p->t) goto again;
rows:
    k = 16;                                             /* row 4: the entry's number in r8, the row's number at r9 */
row:                                                    /* row 5, loop 17: the other way round */
    i = k - 8u;
    RT_SEG(k == 16u ? 0x8C0341BCu : 0x8C0341FCu, 6);
    all = RT_U16(k_rt_rows[3].n);
    r[k == 16u ? 3 : 2] = all;
    r[17u - i] = k_rt_rows[k - 12u].n;
    r[i] = 0;
    p->t = all != 0;
    if (!p->t) goto next_row;
entry:
    RT_SEG(k == 16u ? 0x8C0341C8u : 0x8C034208u, 10);
    x = k_rt_rows[3].at + 4u * (r[i] & 0xFFFFu);
    n = RT_U16(k_rt_rows[k - 12u].n);
    r[k == 16u ? 3 : 2] = x;
    r[k == 16u ? 2 : 3] = n;
    rt_w32(RT_HI(r[15]), x);
    c->mem_stores++;
    r[10] = 0;
    r[11] = k_rt_rows[k - 12u].at;
    p->t = n != 0;                                      /* (T is 1 where this loop begins) */
other:
    if (n) {
        all = RT_U16(k_rt_rows[k - 12u].n);
        A = rt_r32(RT_HI(rt_r32(RT_HI(r[15]))));
        m = rt_run(c, p, k, A, n, 11, 10);
        if (m) { r[3] = all; r[2] = r[10] & 0xFFFFu; p->t = 0; }
        if (m != n) return rt_call(c, p, k, A, 11);
        p->t = 1;
    }
    all = RT_U16(k_rt_rows[3].n);
    x = (r[i] + 1u) & 0xFFFFu;
    RT_SEG_BACK(k == 16u ? 0x8C0341F0u : 0x8C034230u, 6, x >= all, k == 16u ? 0x8C0341C8u : 0x8C034208u);
    r[2] = all;
    r[3] = x;
    r[i]++;
    if (!p->t) goto entry;
next_row:
    if (++k == 17u) goto row;
    RT_SEG(0x8C03423Cu, 10);
    r[15] += 4u;
    p->to = rt_pop(c, 8);
    return p->to == 0x8C034312u;
}

/* row 5's entries against each other */
static int rt_pairs_3(Sh4 *restrict c, RtPairs *restrict p, const u32 k) {
    u32 *const r = c->r;
    u32 n = p->n, m, all, A;
    if (k != RT_PAIR_LOOPS) goto fifth;
    RT_SEG(0x8C034312u, 2);
    c->pr = RT_PAIRS_END;
    RT_SEG(0x8C034250u, 15);
    rt_push(c, 9);
    r[10] = k_rt_rows[5].at; r[13] = k_rt_rows[5].n;
    r[3] = RT_U16(k_rt_rows[5].n) - 1u;
    r[11] = 0;
    p->t = (s32)r[3] > 0;
    if (!p->t) goto done;
entry:
    RT_SEG(0x8C03426Eu, 12);
    r[3] = RT_U16(k_rt_rows[5].n);
    r[14] = r[11] + 1u;
    r[9] = k_rt_rows[5].at + 4u * r[11];
    r[12] = k_rt_rows[5].at + 4u * r[14];
    p->t = r[14] >= r[3];
    n = p->t ? 0u : r[3] - r[14];
fifth:
    if (n) {
        all = RT_U16(k_rt_rows[5].n);
        A = rt_r32(RT_HI(r[9]));
        m = rt_run(c, p, 18, A, n, 12, 14);
        if (m) r[2] = all;
        if (m != n) return rt_call(c, p, 18, A, 12);
        p->t = 1;
    }
    all = RT_U16(k_rt_rows[5].n) - 1u;
    RT_SEG_BACK(0x8C034296u, 6, (s32)(r[11] + 1u) >= (s32)all, 0x8C03426Eu);
    r[2] = all;
    r[11]++;
    if (!p->t) goto entry;
done:
    RT_SEG(0x8C0342A2u, 8);
    p->to = rt_pop(c, 9);
    return p->to == RT_PAIRS_END;
}
#undef RT_SEG
#undef RT_SEG_BACK

/* *pc: 0x8C0342E0, or where a loop's call returns to */
static s32 rt_pairs(Sh4 *restrict c, const s32 left, u32 *restrict pc) {
    u32 *const r = c->r;
    const int start = *pc == RT_PAIRS;
    const u32 low = r[15] - (start ? RT_PAIR_STACK : RT_PAIR_STACK - 36u);      /* (or a little lower than needed) */
    RtPairs p = {left, 0, 0, 0, 0, 0, 0};
    u32 k = RT_PAIR_LOOPS, x;
    if (UNLIKELY((low & 0xFFF00003u) != 0x8C000000u) || UNLIKELY(c->fpscr & (FPSCR_PR | FPSCR_SZ)) ||
        (UNLIKELY(!ram_unwatched(low & (RAM_SIZE - 1u), RT_PAIR_STACK)) && !RT_PLANT(32))) return 0;
    if (start) {                                        /* the lists of what the players may aim at begin anew */
        for (x = 0; x < 4u; x++) if (RT_WATCHED(k_rt_near[x].at) || RT_WATCHED(k_rt_near[x].n)) return 0;
        if (NOFIT(left < 23)) return 0;
        const u32 off = (u32)rt_s16(RT_HI(RT_PAIRS_OFF));
        rt_w32(RT_HI(r[15] -= 4u), c->pr);
        c->mem_stores++;
        r[2] = RT_PAIRS_OFF;
        r[3] = off;
        p.left -= 5;
        p.to = RT_PAIRS_END;
        if (off) goto out;                              /* no pass this time */
        p.left -= 18;
        rt_w32(RT_HI(k_rt_near[0].n), 0);               /* (two numbers each) */
        rt_w32(RT_HI(k_rt_near[2].n), 0);
        for (x = 0; x < 4u; x++) rt_w32(RT_HI(k_rt_near[x].at), 0);
        c->mem_stores += 8u;
        r[1] = k_rt_near[3].at; r[2] = k_rt_near[1].at; r[3] = k_rt_near[2].at; r[4] = 0;
        c->pr = 0x8C03430Eu;
        p.t = 1;
    } else {                                            /* the loop's tail after the pair the game has answered */
        const u32 S = k_rt_rows[0].at, lim = 0x42000u >> 2;     /* (RT_OUT: a pointer into the rows) */
        for (k = 0; RT_RET(k) != *pc;) if (++k == RT_PAIR_LOOPS) return 0;
        const u32 num = k < 15u ? 0u : k == 15u ? 11u : k < 18u ? 10u : 14u;    /* the register that counts the pairs */
        s32 cost = 2;
        u32 all = 0;
        if (k < 15u) {
            if (r[8] != k_rt_rows[8].at || r[9] != k_rt_rows[1].n || r[10] != k_rt_rows[1].at || RT_OUT(r[11]) || RT_OUT(r[12]) ||
                (k && RT_OUT(r[13])) || RT_OUT(r[14])) return 0;
            p.t = r[14] >= r[k ? 13 : 11];
            if (k == 14u) cost = 4;
        } else {
            if (k == 18u ? r[13] != k_rt_rows[5].n || r[10] != k_rt_rows[5].at || r[11] > 0xFFFFu || r[14] > 0xFFFFu || RT_OUT(r[9]) ||
                               RT_OUT(r[12])
                         : r[14] != k_rt_rows[3].n || r[13] != k_rt_rows[3].at || r[12] ||
                               (k == 15u ? RT_OUT(r[8]) || RT_OUT(r[10]) : r[25u - k] != k_rt_rows[k - 12u].n || RT_OUT(r[11]) ||
                                                                               RT_OUT(rt_r32(RT_HI(r[15]))))) return 0;
            all = RT_U16(k_rt_rows[k == 15u ? 3u : k == 18u ? 5u : k - 12u].n);
            x = r[num] + 1u;
            if (k != 18u) x &= 0xFFFFu;
            p.t = x >= all;
            p.n = p.t ? 0u : all - x - (RT_PLANT(68) && all - x > 1u);
            cost = k == 18u ? 5 : 6;
        }
        if (NOFIT(left < cost) || (!p.t && !idle_resets(c, RT_HEAD(k)))) return 0;
        p.left -= cost;
        if (num) {
            r[num]++;
            r[k == 15u || k == 18u ? 2 : 3] = all;
            if (k != 18u) r[k == 15u ? 3 : 2] = x;
        }
        if (!p.t) rt_back(c, RT_HEAD(k), c->mem_stores);
    }
    if (k < 15u || k == RT_PAIR_LOOPS) {
        if (!rt_pairs_1(c, &p, k)) goto out;
        k = RT_PAIR_LOOPS;
    }
    if (k != 18u) {
        if (!rt_pairs_2(c, &p, k)) goto out;
        k = RT_PAIR_LOOPS;
    }
    rt_pairs_3(c, &p, k);
out:
    SET_T(c, p.t);
    *pc = p.to;
    return left - p.left;
}

/* A pair that could touch is answered by the game's own code, and rt_pairs wants to be asked again when that code returns.
 * The return address itself cannot be a native's entry: the generated blocks jump there directly, and a lookup that gave
 * anything but the block would turn all direct links off (recomp.c links_build). But main RAM has a mirror 0x80000000 lower
 * (0x0C......), where the same instructions stand: rt_pairs_out hands over with the return address there, no block has it, and
 * the lookup gives gn_pairs (which puts pr and the word the routine pushed it to back as the loop's own call has them, and works
 * from the real address on). If the native were not there any more, the interpreter would run the mirror's instructions,
 * which are the same. Only in the fast engine; the exact one leaves the rest of the pass to the game. */
#define RT_MIRROR 0x80000000u
static inline int rt_pairs_out(const u32 pc) { return pc - (RT_CODE + 0x35D4u) <= 0x3DAEu - 0x35D4u; }     /* (one of k_rt_fn) */
static u32 rt_pairs_back(Sh4 *restrict c, u32 pc) {
    pc |= RT_MIRROR;
    u32 k = 0;
    while (k < RT_PAIR_LOOPS && RT_RET(k) != pc) k++;
    if (k < RT_PAIR_LOOPS && ((c->r[15] - 64u) & 0xFFF00003u) == 0x8C000000u) {
        static const u8 k_pr[] = {36, 36, 32, 32, 28};
        u8 *const w = RT_HI(c->r[15] - (RT_PLANT(67) ? 36u : k_pr[k_rt_loop[k].fn]));
        if (rt_r32(w) == (pc ^ RT_MIRROR) || RT_PLANT(66)) rt_w32(w, pc);  /* (an interrupt may have written over it) */
    }
    if (c->pr == (pc ^ RT_MIRROR)) c->pr = pc;
    return pc;
}

#if !defined(__3DS__) && !defined(RT_TEST)
/* The check of rt_pairs, which writes as it goes and knows its instructions only at the end: what it writes is kept as it was and
 * put back for the interpreter's turn. Every 256th time all of main RAM is looked at for a byte written elsewhere. */
static s32 rt_pairs_checked(Sh4 *restrict c, const s32 left, u32 *restrict pc) {
    enum { NEAR = 0x8D90 };                                 /* 0x8C73ED78 to 0x8C747B08: the lists and their numbers */
    static Sh4 was;
    static u8 *all, stack[2][256], near[2][NEAR];
    static u32 calls;
    const u32 pc0 = *pc, low = (c->r[15] - 128u) & (RAM_SIZE - 1u);
    if (low > RAM_SIZE - 256u) return rt_pairs(c, left, pc);
    u8 *const s = g_ram_arr + low, *const q = RT_HI(k_rt_near[0].at);
    if (!all && !(all = (u8 *)malloc(RAM_SIZE))) { printf("rt_pairs: no memory\n"); exit(2); }
    const int whole = (calls++ & 255u) == 0;
    if (whole) memcpy(all, g_ram_arr, RAM_SIZE);
    was = *c;
    memcpy(stack[0], s, 256);
    memcpy(near[0], q, NEAR);
    const s32 cost = rt_pairs(c, left, pc);
    memcpy(stack[1], s, 256);
    memcpy(near[1], q, NEAR);
    memcpy(s, stack[0], 256);
    memcpy(q, near[0], NEAR);
    if ((whole && memcmp(all, g_ram_arr, RAM_SIZE)) || (!cost && (memcmp(&was, c, sizeof was) || *pc != pc0 ||
        memcmp(stack[0], stack[1], 256) || memcmp(near[0], near[1], NEAR)))) {
        printf("routines MISMATCH pairs 8C0342E0: %s\n", cost ? "a byte written elsewhere" : "declined, but something changed");
        exit(3);
    }
    if (!cost) return 0;
    RT_REF(RTN_PAIRS, &was, pc0, left, cost, RT_SPAN(s, 256), RT_SPAN(q, NEAR));
    memcpy(s, stack[1], 256);
    memcpy(q, near[1], NEAR);
    rt_cmp(RTN_PAIRS, c, *pc, left - cost);
    return cost;
}
#define RT_DO_PAIRS(c, left, pc) (UNLIKELY(g_rt_check) ? rt_pairs_checked(c, left, pc) : rt_pairs(c, left, pc))
#else
#define RT_DO_PAIRS(c, left, pc) rt_pairs(c, left, pc)
#endif

/* ==== 0x8C654DA0: a polygon header, built from the drawing state =========================================================
 *
 * The game's sprites set their state one item at a time: each call stores one value, sets that item's bit in the state's first
 * word (r4: the flags), and has the whole header built (this routine) and handed over (the next one). A small sprite does so
 * four times, a picture after a hit in the last fight 2,600 to 3,000 times. The state (r4 the flags' address): +4 to +108 the
 * items, +0x90 to +0x9C the header's four words, +160 the words for the second volume, +0xB4 to +0xBC three more items.
 *
 * The routine asks about 27 flags in turn and then does a part that always runs: the texture's words (only when the item at +32
 * is 2 or 3 and +108 points to a texture), bits 18 and 19 and bit 6 of the first word, two masks. It leaves the four words, r0
 * to r7, T, eight saved registers, four words of a table and up to five locals under r15.
 *
 * rt_head is the call as the sprites make it: one flag, 0x40 or 0x80 (how to blend, by k_rt_blend), 0x100 (fog) or 0x4000 (a
 * filter), and no texture: all but about one call in 10,000. rt_head_any takes every call, in the order of the game's code, since an
 * item out of its range spills into bits that a later flag writes. The instruction counts are those of the paths taken.
 *
 * No branch goes backward (the two calls of the texture sizes' helper 0x8C654AA0 do not ask the idle detector). Declined by
 * both (0, nothing written): a stack outside the first megabyte at 0x8C000000; a state or a texture that is not above it in main RAM, at
 * 0x8C...... or 0x0C...... with 192 bytes to the end; a state not on 4 bytes; a filter that is not in the table; a watched code
 * line under a word to write; too few instructions left. */
#define RT_HEAD_PC 0x8C654DA0u
#define RT_HEAD_TAB 0x8C671CA8u         /* the four filters */
#define RT_HEAD_SHADE 0x8C8A2E70u       /* bits 18 and 19 unless flag 0x08000000 is set */
#define RT_HEAD_CLIP 0x8C67BF4Cu        /* bit 6 with flag 0x10 */
#define RT_HEAD_LIM 0x8CFFFF40u         /* 192 bytes before the end of main RAM */

/* flags 0x40 (the first twelve) and 0x80, by the item's value: the bits set in the word's top byte, 0, the instructions, the bits
 * cleared in the top byte */
#define RT_BL(set, n, clr) ((u32)(set) << 24 | (u32)(n) << 8 | (u32)(clr))
static const u32 k_rt_blend[24] = {
    RT_BL(0xB0, 18, 0xFC), RT_BL(0x94, 17, 0xFC), RT_BL(0xC0, 15, 0xE0), RT_BL(0x40, 15, 0xE0),
    RT_BL(0xE0, 15, 0xE0), RT_BL(0x60, 15, 0xE0), RT_BL(0xA0, 15, 0xE0), RT_BL(0x00, 10, 0x00),
    RT_BL(0x80, 15, 0xE0), RT_BL(0x00, 10, 0x00), RT_BL(0x20, 13, 0xE0), RT_BL(0x00, 11, 0xE0),
    RT_BL(0xB0, 24, 0xFC), RT_BL(0x94, 23, 0xFC), RT_BL(0x18, 20, 0x1C), RT_BL(0x00, 15, 0x00),
    RT_BL(0x1C, 20, 0x1C), RT_BL(0x00, 15, 0x00), RT_BL(0x14, 20, 0x1C), RT_BL(0x0C, 20, 0x1C),
    RT_BL(0x10, 20, 0x1C), RT_BL(0x08, 18, 0x1C), RT_BL(0x04, 18, 0x1C), RT_BL(0x00, 16, 0x1C)};
#define RT_BLEND(b, e) (((b) & ~((e) << 24)) | ((e) & 0xFF000000u))

/* the gate of both forms: st the host's address of r15, p that of the state */
static inline __attribute__((always_inline)) int rt_head_gate(const Sh4 *restrict c, u8 **restrict st, u8 **restrict p) {
    const u32 S = c->r[15], sw = S - 68u, x = (c->r[4] - S) & 0x7FFFFFFFu;
    if (UNLIKELY((sw & 0xFFF00003u) != 0x8C000000u) || UNLIKELY(x > RT_HEAD_LIM - S) || UNLIKELY(x & 3u)) return 0;
    *st = RT_HI(S);
    *p = *st + x;
    const u32 o = (u32)(*p - g_ram_arr) + 0x90u;
    u32 lines;                                  /* the three that hold the 68 bytes under r15 (and the next, left out) */
    memcpy(&lines, &g_code_line[(sw & (RAM_SIZE - 1u)) >> 5], 4);
    return !((UNLIKELY(lines << 8) && !RT_PLANT(33)) ||
             (UNLIKELY(g_code_line[o >> 5] | g_code_line[(o + 15u) >> 5]) && !RT_PLANT(34)));
}

/* what every call leaves: words, registers, counts */
static inline __attribute__((always_inline)) void rt_head_end(Sh4 *restrict c, u8 *const st, u8 *const p, const u32 f, const u32 a,
        const u32 b, const u32 d, const u32 w, const u32 r1, const u32 r5, const u32 r6, const u32 r7, const u32 stores) {
    u32 *const r = c->r;
    memcpy(__builtin_assume_aligned(st - 28, 4), &r[8], 28);
    rt_w32(st - 32, c->pr);
    memcpy(__builtin_assume_aligned(st - 48, 4), __builtin_assume_aligned(RT_HI(RT_HEAD_TAB), 4), 16);
    rt_w32(st - 56, f & 0x200u);
    rt_w32(st - 60, d);
    rt_w32(st - 64, f & 0x00800000u);
    rt_w32(p + 0x90, w);
    rt_w32(p + 0x94, a);
    rt_w32(p + 0x98, b);
    rt_w32(p + 0x9C, d);
    r[0] = 0; r[1] = r1; r[2] = d; r[3] = 0xFFD00000u; r[4] = w; r[5] = r5; r[6] = r6; r[7] = r7;
    SET_T(c, !(f & 0x00800000u));
    c->mem_stores += stores;
}
#define RT_HEAD_REF(n) RT_REF(RTN_HEAD, c, RT_HEAD_PC, left, (s32)(n), RT_SPAN(st - 68, 68u), RT_SPAN(p + 0x90, 16u), RT_NONE)

/* the helper 0x8C654AA0: 8 to 1024 as 0 to 7, another size as it is; n its instructions with the call's */
static inline u32 rt_head_size(const u32 v, u32 *restrict n) {
    static const u8 k_n[8] = {7, 9, 12, 14, 17, 20, 23, 25};
    const u32 i = 28u - (u32)__builtin_clz(v | 1u);
    if ((v & (v - 1u)) || i > 7u) { *n += 24u; return v; }
    *n += k_n[i];
    return i;
}

static s32 rt_head_any(Sh4 *restrict c, const s32 left) {
    u8 *st, *p;
    if (!rt_head_gate(c, &st, &p)) return 0;
#define H(o) rt_r32(p + (o))
    const u32 f = H(0), m = H(32), tex = H(108), S = c->r[15];
    u32 a = H(0x94), b = H(0x98), d = H(0x9C), w = H(0x90);
    u32 r1 = rt_r32(RT_HI(RT_HEAD_TAB) + 8), r5 = 16u, r7 = 0x04000000u, n = 184, stores = 19, v;
    u32 low = 0, tx = 0;                                /* the words at r15 - 68 and - 52, where the path writes them */
    int has_low = 0, has_tx = 0;
/* an item that switches one bit; r1 is the item, or the mask when it is 0 */
#define RT_SWITCH(flag, word, o, bit, n1, n0) \
    if (f & (flag)) { v = H(o); r1 = v ? v : ~(u32)(bit); word = v ? word | (bit) : word & ~(u32)(bit); n += v ? (n1) : (n0); }
    /* the word at +0x94 */
    if (f & 1u) { r1 = H(20) << 29; a = (a & 0x1FFFFFFFu) | r1; n += 7; }
    if (f & 2u) { r1 = a & 0xE7FFFFFFu; a = r1 | H(24) << 27; n += 7; }
    if (f & 0x20u) { r1 = H(40); a = r1 ? a | 0x04000000u : a & ~0x04000000u; n += 5; }
    if (f & 8u) { a = (a & ~0x02000000u) | m >> 1 << 25; n += 9; }
    if (f & 0x200u) { r1 = a & ~0x01000000u; a = r1 | H(64) << 24; n += 8; }
    if (f & 8u) { a = (a & ~0x00800000u) | (m & 1u) << 23; n += 8; }
    if (f & 0x00800000u) { r1 = a & ~0x00400000u; a = r1 | H(16) << 22; n += 7; }
    RT_SWITCH(0x04000000u, a, 0xB4, 0x00100000u, 7, 6)
    /* the word at +0x98 */
    for (u32 k = 0; k < 2u; k++)
        if (f & 0x40u << k) {
            v = H(44u + 4u * k);
            if (k) { low = b & 0x1FFFFFFFu; has_low = !RT_PLANT(42); stores++; }
            if (v >= 12u) { r1 = 12; n += k ? 9 : 4; continue; }
            const u32 e = k_rt_blend[12u * k + v];
            r1 = 2u * v; b = RT_BLEND(b, e); n += e >> 8 & 0xFFu;
        }
    if (f & 0x01000000u) { r1 = H(52); b = r1 ? b | 0x02000000u : b & ~0x02000000u; n += 5; }
    if (f & 0x02000000u) { v = H(56); b = v ? b | 0x01000000u : b & ~0x01000000u; n += v ? 5 : 4; }
    if (f & 0x100u) { b = (b & 0xFF3FFFFFu) | (H(60) & 3u) << 22; n += 8; }
    RT_SWITCH(0x40000u, b, RT_PLANT(43) ? 68 : 100, 0x00200000u, 7, 6)
    RT_SWITCH(0x400u, b, 68, 0x00100000u, 7, 6)
    RT_SWITCH(0x800u, b, 72, 0x00080000u, 7, 6)
    if (f & 0x1000u) { r1 = b & 0xFFFE7FFFu; b = r1 | H(76) << 15; n += 8; }
    if (f & 0x2000u) { r1 = b & 0xFFF9FFFFu; b = r1 | H(80) << 17; n += 8; }
    if (f & 0x4000u) {
        v = H(84);
        if (v > 3u) return 0;
        r1 = 13; b = (b & 0xFFFF9FFFu) | rt_r32(RT_HI(RT_HEAD_TAB) + 4u * v) << 13; n += 13;
    }
    if (f & 0x8000u) { r1 = H(88); b = r1 ? b | 0x1000u : b & ~0x1000u; n += 6; }
    if (f & 0x10000u) { v = H(92) & 15u; b = (b & 0xFFFFF0FFu) | (v ? v : 4u) << 8; n += v ? 11 : 12; }
    if (f & 0x20000u) { b = (b & 0xFFFFFF3Fu) | (H(96) & 3u) << 6; n += 10; }
    /* the texture: its size into +0x98; format, address and either the palette or two more bits into +0x9C */
    if ((m & ~1u) != 2u) n += 2;
    else if (!tex) n += 8;
    else {
        const u32 xt = (tex - S) & 0x7FFFFFFFu;
        if (xt > RT_HEAD_LIM - S) return 0;
        const u8 *const q = st + xt;
        const u32 t = rt_r32(q + 24);
        n += 63;
        low = b = (b & ~0x38u) | rt_head_size(rt_r32(q + 12), &n) << 3;
        has_low = 1;
        b = (b & ~7u) | rt_head_size(rt_r32(q + 16), &n);
        d = (((d & 0x7FFFFFFFu) | t << 31) & 0xBFFFFFFFu) | (t & 8u) << 27;
        d = (d & 0xC7FFFFFFu) | (rt_r32(q + 8) & 0x38000000u);
        r7 = d & 0x38000000u;
        if (r7 == 0x28000000u || r7 == 0x30000000u) {
            d = (d & 0xF81FFFFFu) | (H(104) & 63u) << 21;
            n += r7 == 0x28000000u ? 9 : 12;
            stores += 2;
        } else {
            tx = tex; has_tx = 1;
            r7 = (t & 16u) << 21;
            d = (((d & 0xFBFFFFFFu) | (~t & 4u) << 24) & 0xFDFFFFFFu) | r7;
            n += 22;
            stores += 3;
        }
        r1 = rt_r32(q + 28) >> 3;
        d = (d & 0xFFE00000u) | r1;
    }
    /* the word at +0x90 */
    if (f & 0x00100000u) {
        v = H(4);
        n += v < 2u ? 13 : v == 2u ? 12 : 9;
        if (v < 3u) w = (w & 0x1FFFFFFFu) | (v == 2u ? 0xA0000000u : 0x80000000u);
    }
    if (f & 0x00200000u) { r1 = w & 0xF8FFFFFFu; w = r1 | H(8) << 24; n += 7; }
    v = f & 0x08000000u ? H(0xB8) : rt_r32(RT_HI(RT_HEAD_SHADE));
    if (f & 0x08000000u) n++;
    w = ((w | 0x00800000u) & 0xFFF3FFFFu) | v << 18;
    if (f & 0x10000000u) { r1 = w & 0xFFFCFFFFu; w = r1 | H(0xBC) << 16; n += 7; }
    w &= 0xFFFFFF3Fu;
    const u32 r6 = w;
    if (!(H(160) & 0x60000000u)) n += 1;
    else if (H(8) & 1u) { w |= 0x40u; n += 6; }
    else n += 4;
    if (f & 0x10u) {
        v = H(36);
        if (v & 1u) {
            r5 = (w & 0xFFFFFF7Fu) | v << 7;
            r1 = RT_HEAD_CLIP;
            w = (r5 & 0xFFFFFFBFu) | rt_r32(RT_HI(RT_HEAD_CLIP)) << 6;
        }
        n += v & 1u ? 17 : 3;
    }
    if (f & 0x00400000u) { r1 = w & 0xFFFFFFCFu; w = r1 | H(12) << 4; n += 7; }
    if (f & 8u) { w = (w & ~(RT_PLANT(40) ? 0u : 8u)) | m >> 1 << 3; w = (w & ~2u) | (m & 1u) << 1; n += 17; }
    if (f & 0x200u) {
        v = H(64);
        w = v ? w | 4u : w & ~4u;
        if (!v) r1 = ~4u;
        n += v ? 7 : 6;
    }
    if (f & 0x00800000u) { w = (w & ~1u) | H(16); n += 4; }
#undef RT_SWITCH
#undef H
    if (NOFIT(left < (s32)n)) return 0;
    RT_HEAD_REF(n);
    if (has_low) rt_w32(st - 68, low);
    if (has_tx) rt_w32(st - 52, tx);
    rt_head_end(c, st, p, f, a & 0xFFD00000u, b, d, w & 0xE78F00FFu, r1, r5, r6, r7, stores);
    return (s32)n;
}

static inline __attribute__((always_inline)) s32 rt_head(Sh4 *restrict c, const s32 left) {
    u8 *st, *p;
    if (!rt_head_gate(c, &st, &p)) return 0;
    const u32 f = rt_r32(p);
    u32 b = rt_r32(p + 0x98), n = 187, stores = 19, r1;
    if (UNLIKELY((rt_r32(p + 32) & ~1u) == 2u) || NOFIT(left < 220)) return 0;
    if (LIKELY(f == 0x80u || f == 0x40u)) {
        const u32 k = f >> 7, i = rt_r32(p + 44u + 4u * k);
        if (UNLIKELY(i >= 12u)) return 0;
        const u32 e = k_rt_blend[12u * k + i];
        r1 = 2u * i;
        n += e >> 8 & 0xFFu;
        RT_HEAD_REF(n + (rt_r32(p + 160) & 0x60000000u ? rt_r32(p + 8) & 1u ? 5u : 3u : 0u));
        if (k) { rt_w32(st - 68, b & 0x1FFFFFFFu); stores = RT_PLANT(35) ? 19 : 20; }
        b = RT_PLANT(39) ? b | (e & 0xFF000000u) : RT_BLEND(b, e);
    } else {
        if (f == 0x100u) {
            r1 = rt_r32(RT_HI(RT_HEAD_TAB) + 8);
            b = (b & 0xFF3FFFFFu) | (rt_r32(p + 60) & 3u) << 22;
            n += 8;
        } else {
            const u32 i = rt_r32(p + 84);
            if (UNLIKELY(f != 0x4000u) || UNLIKELY(i > 3u)) return 0;
            r1 = 13;
            b = (b & 0xFFFF9FFFu) | rt_r32(RT_HI(RT_HEAD_TAB) + 4u * i) << 13;
            n += 13;
        }
        RT_HEAD_REF(n + (rt_r32(p + 160) & 0x60000000u ? rt_r32(p + 8) & 1u ? 5u : 3u : 0u));
    }
    const u32 w0 = rt_r32(p + 0x90), a = rt_r32(p + 0x94) & 0xFFD00000u, d = rt_r32(p + 0x9C);
    const u32 r6 = (((w0 | 0x00800000u) & 0xFFF3FFFFu) | rt_r32(RT_HI(RT_HEAD_SHADE)) << 18) & 0xFFFFFF3Fu;
    u32 w = r6;
    if (UNLIKELY(rt_r32(p + 160) & 0x60000000u)) {
        n += 3;
        if (rt_r32(p + 8) & 1u) { w |= RT_PLANT(36) ? 0u : 0x40u; n += 2; }
    }
    rt_head_end(c, st, p, f, a, b, d, w & 0xE78F00FFu, r1, 16u, r6, 0x04000000u, stores);
    return (s32)n;
}

/* ==== 0x8C655560: the header handed to the library =======================================================================
 *
 * Called after every build with the same r4. It copies the header's four words, eight colour words (+112 to +143, through fr3) and
 * the word at +160 into the library's own block (0x8C8A31D8), gives an opaque list its fixed blending, finds the kind of parameter
 * from six bits of the first word (a table of 64 at 0x8C67BF94), makes the parameter itself (0x8C67BF54, 32 or 64 bytes) and
 * leaves list and length in three more places. Everything that sends a polygon afterwards reads those words, not the state.
 *
 * rt_hcopy is the call with one of the two kinds that occur in play (0 and 1), in a list that is not a modifier's. rt_hcopy_any
 * takes every call: a modifier list too, the kinds 2, 3, 4 and 16 (two colours made of floats) and any other (a parameter cut
 * short).
 *
 * No branch goes backward. Declined by both (0, nothing written): what rt_head declines; FPSCR.SZ, for the kind 16 also PR; a state that
 * overlaps the words written; a watched code line under them (their lines are looked at in groups of four). */
#define RT_HCOPY_PC 0x8C655560u
#define RT_HC_SET 0x8C8A31D8u           /* the library's block */
#define RT_HC_KIND 0x8C8A3248u
#define RT_HC_SENT 0x8C8A32B4u          /* the list, then the length */
#define RT_HC_LIST 0x8C8A3328u
#define RT_HC_PAR 0x8C67BF54u           /* the parameter */
#define RT_HC_KINDS 0x8C67BF94u
#define RT_HC_BYTES (RT_HC_LIST + 4u - RT_HC_SET)

static inline __attribute__((always_inline)) int rt_hcopy_gate(const Sh4 *restrict c, u8 **restrict st, const u8 **restrict p) {
    const u32 S = c->r[15], sw = S - 4u, x = (c->r[4] - S) & 0x7FFFFFFFu;
    if (UNLIKELY((sw & 0xFFF00003u) != 0x8C000000u) || UNLIKELY(x > RT_HEAD_LIM - S) || UNLIKELY(x & 3u) ||
        UNLIKELY(c->fpscr & FPSCR_SZ)) return 0;
    *st = RT_HI(S);
    *p = *st + x;
    /* the state (164 bytes) over the parameter's 64 bytes or the block's */
    const u32 o = (u32)(*p - g_ram_arr);
    if ((UNLIKELY(o - (RT_OFF(RT_HC_PAR) - 160u) < 160u + 64u) || UNLIKELY(o - (RT_OFF(RT_HC_SET) - 160u) < 160u + RT_HC_BYTES)) &&
        !RT_PLANT(37)) return 0;
    const u8 *const L = g_code_line + (RT_OFF(RT_HC_SET) >> 5 & ~3u), *const M = g_code_line + (RT_OFF(RT_HC_PAR) >> 5 & ~3u);
#define RT_L4(q) rt_r32((const u8 *)__builtin_assume_aligned(q, 4))
    return !(UNLIKELY(RT_L4(L) | RT_L4(L + 4) | RT_L4(L + 8) | RT_L4(L + 12) | RT_L4(M) | RT_L4(M + 4) |
                      g_code_line[(sw & (RAM_SIZE - 1u)) >> 5]) && !RT_PLANT(38));
#undef RT_L4
}
/* the table's word for a header's first word */
static inline u32 rt_hcopy_kind(const u32 w) {
    return rt_r32(RT_HI(RT_HC_KINDS) + 4u * ((w >> 24 & 32u) | (w >> 20 & 16u) | (w >> 3 & 14u) | (w >> 2 & 1u)));
}

static s32 rt_hcopy_any(Sh4 *restrict c, const s32 left) {
    u32 *const r = c->r;
    u8 *st, *const B = RT_HI(RT_HC_SET), *const D = RT_HI(RT_HC_PAR);
    const u8 *p;
    if (!rt_hcopy_gate(c, &st, &p)) return 0;
    const u32 w = rt_r32(p + 0x90), a = rt_r32(p + 0x94), d = rt_r32(p + 0x9C), list = w >> 24 & 7u, odd = list & 1u;
    const u32 kind = rt_hcopy_kind(w);
    u32 b = rt_r32(p + 0x98), n = 112, stores = 19;
    if (!odd && kind == 16u && (c->fpscr & FPSCR_PR)) return 0;
    if (!list) { b = (b & 0x03FFFFFFu) | 0x20000000u; n += 7; stores++; }
    u32 r1 = RT_HC_KIND, r2 = d, len = 32, t = 1;
    if (odd) { n += 6; stores += 1; }
    else switch (kind) {
    case 0: n += 17; stores += 3; break;
    case 1: n += 35; stores += 7; r1 = RT_HC_SET + 44u; r2 = RT_HC_SET + 16u; break;
    case 2: n += 50; stores += 11; r1 = RT_HC_SET + 60u; r2 = RT_HC_SET + 32u; len = 64; break;
    case 3: n += 30; stores += 5; r2 = rt_r32(B + 72); break;
    case 4: n += 68; stores += 13; r1 = rt_r32(B + 92); r2 = rt_r32(B + 72); len = 64; break;
    case 16: n += 90; stores += 5; break;
    default: n += 27; stores += 3; len = 16; t = 0;
    }
    if (NOFIT(left < (s32)n)) return 0;
    RT_REF(RTN_HCOPY, c, RT_HCOPY_PC, left, (s32)n, RT_SPAN(st - 4, 4u), RT_SPAN(B, RT_HC_BYTES), RT_SPAN(D, 64u));
    rt_w32(st - 4, r[14]);
    rt_w32(B, w); rt_w32(B + 16, a); rt_w32(B + 20, b); rt_w32(B + 24, d);
    memcpy(__builtin_assume_aligned(B + 32, 4), __builtin_assume_aligned(p + 112, 4), 32);
    rt_w32(B + 64, rt_r32(p + 160));
    rt_w32(RT_HI(RT_HC_KIND), kind);
    rt_w32(D, w);
    rt_w32(RT_HI(RT_HC_LIST), list);
    c->fr[3] = rt_r32(B + 60);
    if (odd) {
        r1 = rt_r32(B + 64);
        r2 = list;
        t = 0;
        rt_w32(D + 4, r1);
    } else {
        rt_w32(D + 4, a); rt_w32(D + 8, b); rt_w32(D + 12, d);
        switch (kind) {
        case 1: memcpy(D + 16, B + 32, 16); break;
        case 2: memcpy(D + 32, B + 32, 32); break;
        case 4: memcpy(D + 32, B + 32, 16); memcpy(D + 48, B + (RT_PLANT(44) ? 48 : 80), 16); /* fall through */
        case 3: memcpy(D + 16, B + 68, 8); break;
        case 16: {                              /* two packed colours: alpha, red, green, blue times 255, cut to integers */
            const f32 k = u2f(rt_r32(RT_HI(0x8C655820u)));
            c->fr[4] = f2u(k);
            for (u32 i = 0; i < 8u; i++) {
                const f32 v = FCANON(u2f(rt_r32(B + 32u + 4u * i)) * k);
                c->fr[3] = f2u(v);
                c->fpul = ftrc_val(v);
                r1 = (i & 3u ? r1 : 0u) | c->fpul << (24u - 8u * (i & 3u));
                if ((i & 3u) == 3u) rt_w32(D + 16u + (i & 4u), r1);
            }
        }
        }
    }
    rt_w32(RT_HI(RT_HC_SENT), list);
    rt_w32(RT_HI(RT_HC_SENT) + 4, len);
    r[0] = 0; r[1] = r1; r[2] = r2; r[3] = list; r[4] = len; r[5] = RT_HC_PAR; r[6] = RT_HC_SENT; r[7] = RT_HC_LIST;
    SET_T(c, t);
    c->mem_stores += stores;
    return (s32)n;
}

static inline __attribute__((always_inline)) s32 rt_hcopy(Sh4 *restrict c, const s32 left) {
    u32 *const r = c->r;
    u8 *st, *const B = RT_HI(RT_HC_SET), *const D = RT_HI(RT_HC_PAR);
    const u8 *p;
    if (!rt_hcopy_gate(c, &st, &p)) return 0;
    const u32 w = rt_r32(p + 0x90), list = w >> 24 & 7u, kind = rt_hcopy_kind(w);
    if (UNLIKELY(list & 1u) || UNLIKELY(kind > 1u) || NOFIT(left < 160)) return 0;
    const u32 a = rt_r32(p + 0x94), d = rt_r32(p + 0x9C);
    u32 b = rt_r32(p + 0x98), n = 129, stores = 22, r1 = RT_HC_KIND, r2 = d;
    if (!list && !RT_PLANT(41)) { b = (b & 0x03FFFFFFu) | 0x20000000u; n = 136; stores = 23; }
    if (LIKELY(kind)) { n += 18; stores += 4; r1 = RT_HC_SET + 44u; r2 = RT_HC_SET + 16u; }
    RT_REF(RTN_HCOPY, c, RT_HCOPY_PC, left, (s32)n, RT_SPAN(st - 4, 4u), RT_SPAN(B, RT_HC_BYTES), RT_SPAN(D, 64u));
    rt_w32(st - 4, r[14]);
    rt_w32(B, w); rt_w32(B + 16, a); rt_w32(B + 20, b); rt_w32(B + 24, d);
    memcpy(__builtin_assume_aligned(B + 32, 4), __builtin_assume_aligned(p + 112, 4), 32);
    rt_w32(B + 64, rt_r32(p + 160));
    rt_w32(D, w); rt_w32(D + 4, a); rt_w32(D + 8, b); rt_w32(D + 12, d);
    if (LIKELY(kind)) memcpy(__builtin_assume_aligned(D + 16, 4), __builtin_assume_aligned(p + 112, 4), 16);
    rt_w32(RT_HI(RT_HC_KIND), kind);
    rt_w32(RT_HI(RT_HC_LIST), list);
    rt_w32(RT_HI(RT_HC_SENT), list);
    rt_w32(RT_HI(RT_HC_SENT) + 4, 32u);
    c->fr[3] = rt_r32(p + 140);
    r[0] = 0; r[1] = r1; r[2] = r2; r[3] = list; r[4] = 32u; r[5] = RT_HC_PAR; r[6] = RT_HC_SENT; r[7] = RT_HC_LIST;
    SET_T(c, 1);
    c->mem_stores += stores;
    return (s32)n;
}

/* ==== 0x8C63FA28, 0x8C63FA58, 0x8C605568: one item of the drawing state set ==============================================
 *
 * Fog off, fog on, how to blend (r4 0: the source, 1: the target; r5 one of twelve ways). Each puts a flag and one item into the
 * drawing state, whose address stands at 0x8C88FBF4, has the whole header built (rt_head) and hands it over (rt_hcopy). A small
 * sprite makes four of these calls, a picture after a hit in the last fight up to 3,000.
 *
 * rt_state is such a call in one go, with the state where it is in every call of play (RT_STATE_AT): what the build writes and
 * the copy reads again is worked out once. It leaves the same words as the three routines after each other, the ones under r15
 * too: from the top r14 and pr; r14 as the build finds it (RT_STATE_PTR), r13 to r8, the build's way back; the four filters; 0,
 * the header's fourth word, 0, and for the target one word more. The registers and T are the copy's; its own r14 is the word on
 * top once more.
 *
 * No branch goes backward. Declined (0, nothing written): any other place of the state; a stack outside the first megabyte at
 * 0x8C000000; a way to blend that is not in the table; a state with a texture; what rt_hcopy declines; a watched code line under a word
 * to write; too few instructions left. The game's code then runs as before, with rt_head and rt_hcopy where it calls them. */
#define RT_STATE_NOFOG 0x8C63FA28u
#define RT_STATE_FOG 0x8C63FA58u
#define RT_STATE_BLEND 0x8C605568u
#define RT_STATE_PTR 0x8C88FBF4u
#define RT_STATE_AT 0x8C88F774u

static inline __attribute__((always_inline)) s32 rt_state(Sh4 *restrict c, const s32 left) {
    u32 *const r = c->r;
    const u32 S = r[15], sw = S - 76u, pc = c->pc;
    u8 *const st = RT_HI(S), *const p = RT_HI(RT_STATE_AT), *const B = RT_HI(RT_HC_SET), *const D = RT_HI(RT_HC_PAR);
    /* the call: its flag, its item (at p + 44 + 4 k) and the item's value, what it does to the header's third word */
    u32 k, v, clear, set, n, back;
    if (pc == RT_STATE_BLEND) {
        k = r[4]; v = r[5];
        if (UNLIKELY(k > 1u) || UNLIKELY(v >= 12u)) return 0;
        const u32 e = k_rt_blend[12u * k + v];
        clear = e << 24; set = e & 0xFF000000u;
        n = 33u + (e >> 8 & 0xFFu) - (v == 11u && !RT_PLANT(51) ? 1u : 0u);
        back = 0x8C6055ECu;
    } else {
        k = 4; v = pc == RT_STATE_NOFOG ? 2u : 0u;
        clear = 3u << 22; set = v << 22;
        n = 17u + 8u;
        back = (RT_PLANT(46) ? RT_STATE_NOFOG : pc) + 24u;
    }
    const u32 f = k == 4u ? 0x100u : 0x40u << k;
    if (UNLIKELY((sw & 0xFFF00003u) != 0x8C000000u) || (UNLIKELY(rt_r32(RT_HI(RT_STATE_PTR)) != RT_STATE_AT) && !RT_PLANT(50)) ||
        UNLIKELY(c->fpscr & FPSCR_SZ) || UNLIKELY((rt_r32(p + 32) & ~1u) == 2u) || NOFIT(left < 420)) return 0;
    u32 lines;                                  /* the four that can hold the 76 bytes under r15 */
    memcpy(&lines, &g_code_line[(sw & (RAM_SIZE - 1u)) >> 5], 4);
    const u8 *const L = g_code_line + (RT_OFF(RT_HC_SET) >> 5 & ~3u), *const M = g_code_line + (RT_OFF(RT_HC_PAR) >> 5 & ~3u);
#define RT_L1(a) g_code_line[RT_OFF(a) >> 5]
#define RT_L4(q) rt_r32((const u8 *)__builtin_assume_aligned(q, 4))
    if ((UNLIKELY(lines | RT_L4(L) | RT_L4(L + 4) | RT_L4(L + 8) | RT_L4(L + 12) | RT_L4(M) | RT_L4(M + 4) | RT_L1(RT_STATE_AT) |
                  RT_L1(RT_STATE_AT + 44u) | RT_L1(RT_STATE_AT + 0x90u)) && !RT_PLANT(48))) return 0;
#undef RT_L4
#undef RT_L1
    /* the header, as rt_head builds it */
    u32 w = (((rt_r32(p + 0x90) | 0x00800000u) & 0xFFF3FFFFu) | rt_r32(RT_HI(RT_HEAD_SHADE)) << 18) & 0xE78F003Fu;
    const u32 a = rt_r32(p + 0x94) & 0xFFD00000u, b0 = rt_r32(p + 0x98), d = rt_r32(p + 0x9C), vol = rt_r32(p + 160);
    n += 187u + 129u;
    if (UNLIKELY(vol & 0x60000000u)) {
        n += 3u;
        if (rt_r32(p + 8) & 1u) { w |= RT_PLANT(53) ? 0u : 0x40u; n += 2u; }
    }
    const u32 list = w >> 24 & 7u, kind = rt_hcopy_kind(w);
    if ((UNLIKELY(list & 1u) && !RT_PLANT(52)) || UNLIKELY(kind > 1u)) return 0;
    const u32 b = (b0 & ~clear) | set;
    u32 bs = b, r1 = RT_HC_KIND, r2 = d, stores = 4u + 19u + 22u + (k == 1u);
    if (!list && !RT_PLANT(49)) { bs = (b & 0x03FFFFFFu) | 0x20000000u; n += 7u; stores++; }
    if (LIKELY(kind)) { r1 = RT_HC_SET + 44u; r2 = RT_HC_SET + 16u; n += 18u; stores += 4u; }
    RT_REF(RTN_STATE, c, pc, left, (s32)n, RT_SPAN(st - 76, 76u), RT_SPAN(p, 160u), RT_SPAN(B, RT_HC_BYTES), RT_SPAN(D, 64u));
    /* under r15 */
    rt_w32(st - 4, r[14]);
    rt_w32(st - 8, c->pr);
    rt_w32(st - 12, RT_PLANT(45) ? r[14] : RT_STATE_PTR);
    memcpy(__builtin_assume_aligned(st - 36, 4), &r[8], 24);
    rt_w32(st - 40, back);
    memcpy(__builtin_assume_aligned(st - 56, 4), __builtin_assume_aligned(RT_HI(RT_HEAD_TAB), 4), 16);
    rt_w32(st - 64, 0);
    rt_w32(st - 68, d);
    rt_w32(st - 72, 0);
    if (k == 1u) rt_w32(st - 76, b0 & 0x1FFFFFFFu);
    /* the state */
    rt_w32(p, f);
    rt_w32(p + 44u + 4u * k, v);
    rt_w32(p + 0x90, w); rt_w32(p + 0x94, a); rt_w32(p + 0x98, b); rt_w32(p + 0x9C, d);
    /* the library's block and the parameter */
    rt_w32(B, w); rt_w32(B + 16, a); rt_w32(B + 20, bs); rt_w32(B + 24, d);
    memcpy(__builtin_assume_aligned(B + 32, 4), __builtin_assume_aligned(p + 112, 4), 32);
    rt_w32(B + 64, vol);
    rt_w32(D, w); rt_w32(D + 4, a); rt_w32(D + 8, bs); rt_w32(D + 12, d);
    if (LIKELY(kind)) memcpy(__builtin_assume_aligned(D + 16, 4), __builtin_assume_aligned(p + 112, 4), 16);
    rt_w32(RT_HI(RT_HC_KIND), kind);
    rt_w32(RT_HI(RT_HC_LIST), list);
    rt_w32(RT_HI(RT_HC_SENT), list);
    rt_w32(RT_HI(RT_HC_SENT) + 4, 32u);
    c->fr[3] = rt_r32(p + 140);
    r[0] = 0; r[1] = r1; r[2] = r2; r[3] = list; r[4] = 32u; r[5] = RT_HC_PAR; r[6] = RT_HC_SENT; r[7] = RT_HC_LIST;
    SET_T(c, 1);
    c->mem_stores += RT_PLANT(47) ? stores - 1u : stores;
    return (s32)n;
}

/* ==== 0x8C63EEB4: a sprite in the world ==================================================================================
 *
 * r4 the sprite: +0 its place, +12 +16 its scales, +20 its angle, +24 the list of its textures, +28 its pictures, 20 bytes each
 * (halfwords: width, height, the middle's two, u v of one corner and of the opposite one in 256ths, the texture's number); r5 which
 * picture; r6 how: 1 turned by the angle, 2 in the colour that the game has set (else the library's), 4 and 8 mirrored, 0x10 flat
 * against the screen (else a square in space), 0x20 into the translucent list.
 *
 * The game's code copies the drawing context into the library's block (0x8C605CEC), sets the list (0x8C608C0C) and the texture
 * (0x8C6069C8), begins a polygon (0x8C606948), sends its header through a store queue to the list's next place in main RAM
 * (0x8C6064F0), works out the four corners and sends them after it (0x8C63EF78 flat, 0x8C63F214 in space), moves that place on
 * (0x8C6068E4) and copies the context back (0x8C605D4A). A sprite that is not seen (too near, too far, its corners all beyond one
 * side of the window) leaves its header there, but not the place moved on.
 *
 * rt_sprite reads and works out everything first, then writes what is there at the end: the words under r15, the library's blocks,
 * the header and the corners, both store queues, their two registers in the SH-4, and the registers of the last call. A corner's
 * eighth word is what its queue held: the header's last word in one, an older one in the other.
 *
 * No branch goes backward. Declined (0, nothing written): another list; a stack outside the first megabyte at 0x8C000000; the
 * library's three pointers, or bits 10, 12 and 14 of its mode, not as they always are; FPSCR.PR or SZ; a sprite, picture, list, entry or
 * texture that is not above the stack in main RAM (0x8C...... or 0x0C......), or over a word that is written before it is read; a
 * texture past the first megabyte of video memory's words (the game sets half of it); a next place that is not in the upper part of
 * main RAM on 32 bytes; a sprite in space that the near plane cuts; a watched code line under a word to write; too few instructions left. */
#define RT_SPRITE_PC 0x8C63EEB4u
#define RT_SP_VIEW 0x8C88F524u          /* +0 the screen's distance, +12 +16 its middle, +28 the window's left, top, right, bottom, */
                                        /* +44 near, +48 far, +52 +56 the scales of x and y */
#define RT_SP_MODE 0x8C88F56Cu
#define RT_SP_COLOUR 0x8C88F5A8u        /* the game's colour, four floats */
#define RT_SP_PLAIN 0x8C66CCB8u         /* the library's */
#define RT_SP_BEGUN 0x8C88FBF8u         /* the kind of the polygon begun; its address, and the next word's, stand behind it: */
#define RT_SP_P_BEGUN 0x8C88FC10u
#define RT_SP_P_NEXT 0x8C88FC14u
#define RT_SP_P 0x8C890044u             /* the library's block: the header's four words, the places, what was sent last */
#define RT_SP_TEX 0x8C6733C0u           /* the list; +12 +16: the first two words of the texture set */
#define RT_SP_NEXT 0x8C8A3300u          /* the lists' next places; the third is the translucent one's */
#define RT_SP_KIND 0x02100028u          /* what the polygon is begun as */
#define RT_SP_ROOM 0x8B0000u            /* the lowest offset in RAM of a next place */
#define RT_SP_MOST 800                  /* instructions, more than any call answered here runs */

/* a place in main RAM whose neighbours are reached from it: GCC is not to see the number (it would take a new one for each) */
#define RT_BASE(a) __extension__({ u8 *b_ = RT_HI(a); __asm__("" : "+r"(b_)); b_; })

/* offsets from r15's place: does what lies there (up to 32 bytes) reach into the words written before it is read? They are in two
 * places: 0x6733C0 to D3, and 0x88FBF8 to 0x890073 */
#define RT_SP_OWN 0x8C673380u
#define RT_SP_OVER(x) (UNLIKELY((x) - own < 0x21CD00u) && ((x) - own < 0x60u || (x) - own - 0x21C840u < 0x4C0u) && !RT_PLANT(62))

static inline __attribute__((always_inline)) void rt_wf(u8 *p, const f32 v) { memcpy(__builtin_assume_aligned(p, 4), &v, 4); }
static inline __attribute__((always_inline)) void rt_words8(u8 *to, const u8 *from) {
    memcpy(__builtin_assume_aligned(to, 4), __builtin_assume_aligned(from, 4), 32);
}
/* a corner */
static inline __attribute__((always_inline)) void rt_sp_corner(u8 *p, const u32 w0, const f32 x, const f32 y, const f32 z, const f32 u, const f32 v,
                                                                const u32 w7) {
    rt_w32(p, w0); rt_wf(p + 4, x); rt_wf(p + 8, y); rt_wf(p + 12, z); rt_wf(p + 16, u); rt_wf(p + 20, v); rt_w32(p + 24, 0x3F800000u);
    rt_w32(p + 28, w7);
}

static inline __attribute__((always_inline)) s32 rt_sprite(Sh4 *restrict c, const s32 left) {
    u32 *const r = c->r, *const fr = c->fr;
    const u32 S = r[15], sw = S - 88u, f = r[6], lim = RT_HEAD_LIM - S, xs = (r[4] - S) & 0x7FFFFFFFu;
    u8 *const V = RT_BASE(RT_SP_VIEW);
#define RT_V(a) (V + ((a) - RT_SP_VIEW))
    if (UNLIKELY((sw & 0xFFF00003u) != 0x8C000000u) || UNLIKELY(xs > lim) || UNLIKELY(xs & 3u) || UNLIKELY(!(f & 0x20u)) ||
        UNLIKELY(c->fpscr & (FPSCR_PR | FPSCR_SZ)) || UNLIKELY(rt_r32(RT_V(RT_SP_MODE)) & 0x5400u) ||
        UNLIKELY(rt_r32(RT_V(RT_STATE_PTR)) != RT_STATE_AT) || UNLIKELY(rt_r32(RT_V(RT_SP_P_BEGUN)) != RT_SP_BEGUN) ||
        UNLIKELY(rt_r32(RT_V(RT_SP_P_NEXT)) != RT_SP_NEXT) || NOFIT(left < RT_SP_MOST)) return 0;
#ifndef __3DS__
    if (g_io_write_hook) return 0;                      /* (the two registers of the store queues) */
#endif
    /* the sprite, its picture, its texture */
    u8 *const st = RT_HI(S), *const K = RT_HI(RT_SP_TEX), *const N = RT_HI(RT_SP_NEXT);
    const u8 *const q = st + xs;
    const u32 list = rt_r32(q + 24), xl = (list - S) & 0x7FFFFFFFu, xr = (rt_r32(q + 28) + 20u * r[5] - S) & 0x7FFFFFFFu;
    if (UNLIKELY(xl > lim) || UNLIKELY(xr > lim)) return 0;
    const u8 *const w = st + xr;
    const u32 xe = (rt_r32(st + xl) + 12u * (u32)rt_s16(w + 16) + 8u - S) & 0x7FFFFFFFu;
    if (UNLIKELY(xe > lim)) return 0;
    const u32 xt = (rt_r32(st + xe) - S) & 0x7FFFFFFFu;
    if (UNLIKELY(xt > lim)) return 0;
    const u8 *const t = st + xt;
    /* the place it goes to, and the words written before the last input is read */
    const u32 at = rt_r32(N + 8), od = at & (RAM_SIZE - 1u), own = RT_SP_OWN - S, xd = 0x8C000000u - 32u + od - S;
    if (UNLIKELY((at & 0x1F00001Fu) != 0x0C000000u) || UNLIKELY(od - RT_SP_ROOM > RAM_SIZE - 256u - RT_SP_ROOM) ||
        RT_SP_OVER(xs) || RT_SP_OVER(xl) || RT_SP_OVER(xr) || RT_SP_OVER(xe) || RT_SP_OVER(xt) ||
        (UNLIKELY(xs - xd < 192u) && !RT_PLANT(62)) || (UNLIKELY(xr - xd < 192u) && !RT_PLANT(62))) return 0;
    const u8 *const L = g_code_line + (0x88F800u >> 5), *const M = g_code_line + (od >> 5);
    u32 lines, more;                                    /* the four that can hold the 88 bytes under r15; the polygon's five */
    memcpy(&lines, &g_code_line[(sw & (RAM_SIZE - 1u)) >> 5], 4);
    memcpy(&more, M, 4);
    lines |= RT_PLANT(54) ? 0u : more | M[4];
    lines |= L[0] | L[(0x88FBE0u - 0x88F800u) >> 5] | L[(0x890040u - 0x88F800u) >> 5] | L[(0x890060u - 0x88F800u) >> 5];
    lines |= g_code_line[0x6733C0u >> 5] | g_code_line[0x8A3300u >> 5];
    if (UNLIKELY(lines) && !RT_PLANT(65)) return 0;

    /* the header: the context's, with the texture's two words when it is not the one set already */
    u8 *const H = RT_V(RT_STATE_AT + 0x90u);
    const u32 t0 = rt_r32(t), t1 = rt_r32(t + 4);
    u32 p2 = rt_r32(H + 8), p3 = rt_r32(H + 12), n = 231u + 22u, stores = 64u;
    if (t0 != rt_r32(K + 12) || (t1 != rt_r32(K + 16) && !RT_PLANT(56))) {
        const u32 size = rt_r32(t + 12);
        if (UNLIKELY((size & 0x1FFFFFu) > 0x100000u) && !RT_PLANT(57)) return 0;
        n += t0 != rt_r32(K + 12) ? 15u : 20u;
        stores += 4u;
        p2 = (p2 & ~63u) | (rt_r32(t + 8) & 63u);
        p3 = size;
    }
    n += (f & 2u ? 0u : 1u) + (f & 4u ? 3u : 0u) + (f & 8u ? 3u : 0u);

    /* the picture: its texture's corners, its sides from the middle */
    f32 u0 = (f32)rt_s16(w + 8) * 0.00390625f, v0 = (f32)rt_s16(w + 10) * 0.00390625f;
    f32 u1 = (f32)rt_s16(w + 12) * 0.00390625f, v1 = (f32)rt_s16(w + 14) * 0.00390625f;
    if (UNLIKELY(f & 12u)) {
        const f32 u = u0, v = v0;
        if (f & 4u) { u0 = u1; u1 = u; }
        if (f & (RT_PLANT(59) ? 4u : 8u)) { v0 = v1; v1 = v; }
    }
    const s32 ox = -rt_s16(w + 4), oy = -rt_s16(w + 6), ey = rt_s16(w + 2) + oy;
    const f32 sx = rt_f32a(q + 12), sy = rt_f32a(q + 16);
    f32 x0 = FCANON((f32)ox * sx), y0 = FCANON((f32)oy * sy), x1 = FCANON((f32)(rt_s16(w) + ox) * sx), y1 = FCANON((f32)ey * sy);
    const f32 px = rt_f32a(q), py = rt_f32a(q + 4), pz = rt_f32a(q + 8);
    const f32 near = rt_f32a(V + 44), far = rt_f32a(V + 48), sh = rt_f32a(V + 52), sv = rt_f32a(V + 56);
    const f32 le = rt_f32a(V + 28), to = rt_f32a(V + 32), ri = rt_f32a(V + 36), bo = rt_f32a(V + 40);
    const u32 angle = rt_r32(q + 20) & 0xFFFFu;
    u32 fpul = (u32)ey;
/* row i of the matrix times the point x y pz 1 */
#define RT_SP_ROW(i, x, y) FCANON(u2f(c->xf[i]) * (x) + u2f(c->xf[4 + (i)]) * (y) + u2f(c->xf[8 + (i)]) * pz + u2f(c->xf[12 + (i)]))
/* corner 0 is x0 y0, 1 x0 y1, 2 x1 y0, 3 x1 y1; turned by the angle: a and b */
#define RT_SP_TURN() \
    const f32 s_ = u2f(fsca(angle)), k_ = u2f(fsca(angle + 0x4000u)); \
    const f32 x0k = x0 * k_, x0s = x0 * s_, x1k = x1 * k_, x1s = x1 * s_, y0k = y0 * k_, y0s = y0 * s_, y1k = y1 * k_, y1s = y1 * s_; \
    a0 = x0k - y0s; b0 = x0s + y0k; a1 = x0k - y1s; b1 = x0s + y1k; a2 = x1k - y0s; b2 = x1s + y0k; a3 = x1k - y1s; b3 = x1s + y1k; \
    n += 31u; fpul = angle
/* all four beyond one side of the window (a corner inside answers each of the four questions at once) */
#define RT_SP_OUT() \
    ((Y0 > bo && (RT_PLANT(60) || (Y1 > bo && Y2 > bo && Y3 > bo))) || (to > Y0 && (RT_PLANT(60) || (to > Y1 && to > Y2 && to > Y3))) || \
     (X0 > ri && (RT_PLANT(60) || (X1 > ri && X2 > ri && X3 > ri))) || (le > X0 && (RT_PLANT(60) || (le > X1 && le > X2 && le > X3))))
#define RT_SP_REF() RT_REF(RTN_SPRITE, c, RT_SPRITE_PC, left, (s32)n, RT_SPAN(st - 88, 88u), RT_SPAN(d, 160u), RT_SPAN(P, 44u), RT_SPAN(H, 16u), \
                           RT_SPAN(N, 20u), RT_SPAN(RT_V(RT_SP_BEGUN), 4u), RT_SPAN(K, 20u), RT_SPAN(g_sq, sizeof g_sq), RT_SPAN(&g_p4[0][14], 8u))
    u8 *const P = RT_V(RT_SP_P), *const d = g_ram_arr + od;
    f32 a0, b0, a1, b1, a2, b2, a3, b3, X0, Y0, X1, Y1, X2, Y2, X3, Y3, z0, z1, z2, z3;
    int seen = 0;
    if (LIKELY(f & 0x10u)) {
        /* flat: the place on the screen, the sides as long as its distance makes them */
        const f32 tx = RT_SP_ROW(0, px, py), ty = RT_SP_ROW(1, px, py), tz = RT_SP_ROW(2, px, py), iz = FCANON(1.0f / tz);
        z0 = z1 = z2 = z3 = iz;
        const int past = RT_PLANT(64) ? tz >= far : tz > far;
        if (UNLIKELY(past) || UNLIKELY(near > tz)) {
            n += past ? 99u : 101u;
            RT_SP_REF();
            rt_wf((u8 *)&fr[0], x0); rt_wf((u8 *)&fr[1], y0); rt_wf((u8 *)&fr[2], x1); rt_wf((u8 *)&fr[3], y1);
            rt_wf((u8 *)&fr[4], tx); rt_wf((u8 *)&fr[5], ty); rt_wf((u8 *)&fr[6], tz); rt_wf((u8 *)&fr[7], iz);
            rt_wf((u8 *)&fr[8], far); rt_wf((u8 *)&fr[9], near);
            goto sent;
        }
        const f32 k = rt_f32a(V) * iz, mx = FCANON(tx * (sh * k) + rt_f32a(V + 12)), my = FCANON(ty * (sv * k) + rt_f32a(V + 16));
        n += 189u;
        x0 = x0 * k; y0 = y0 * k; x1 = x1 * k; y1 = y1 * k;
        if (f & 1u) {
            RT_SP_TURN();
            X0 = FCANON(a0 * sh + mx); Y0 = FCANON(b0 * sv + my); X1 = FCANON(a1 * sh + mx); Y1 = FCANON(b1 * sv + my);
            X2 = FCANON(a2 * sh + mx); Y2 = FCANON(b2 * sv + my); X3 = FCANON(a3 * sh + mx); Y3 = FCANON(b3 * sv + my);
            seen = !RT_SP_OUT();
        } else {
            n += 6u;
            X0 = X1 = FCANON(x0 * sh + mx); X2 = X3 = FCANON(x1 * sh + mx);
            Y0 = Y2 = FCANON(y0 * sv + my); Y1 = Y3 = FCANON(y1 * sv + my);
            seen = !((Y0 > bo && (RT_PLANT(60) || Y1 > bo)) || (to > Y0 && (RT_PLANT(60) || to > Y1)) ||
                     (X0 > ri && (RT_PLANT(60) || X2 > ri)) || (le > X0 && (RT_PLANT(60) || le > X2)));
        }
        n += seen ? 69u + 12u : 11u;
        stores += RT_PLANT(61) ? 2u : 3u;
        RT_SP_REF();
        rt_wf(st - 80, iz); rt_wf(st - 84, my); rt_wf(st - 88, mx);
        rt_wf((u8 *)&fr[6], sh); rt_wf((u8 *)&fr[10], sv);
    } else {
        /* in space: each corner by itself */
        const f32 ds = rt_f32a(V), kx = ds * sh, ky = ds * sv, mx = rt_f32a(V + 12), my = rt_f32a(V + 16);
        n += 1u + 137u;
        if (f & 1u) { RT_SP_TURN(); }
        else { a0 = a1 = x0; a2 = a3 = x1; b0 = b2 = y0; b1 = b3 = y1; n += 6u; }
        a0 += px; b0 += py; a1 += px; b1 += py; a2 += px; b2 += py; a3 += px; b3 += py;
        const f32 tx0 = RT_SP_ROW(0, a0, b0), ty0 = RT_SP_ROW(1, a0, b0), tz0 = RT_SP_ROW(2, a0, b0);
        const f32 tx1 = RT_SP_ROW(0, a1, b1), ty1 = RT_SP_ROW(1, a1, b1), tz1 = RT_SP_ROW(2, a1, b1);
        const f32 tx2 = RT_SP_ROW(0, a2, b2), ty2 = RT_SP_ROW(1, a2, b2), tz2 = RT_SP_ROW(2, a2, b2);
        const f32 tx3 = RT_SP_ROW(0, a3, b3), ty3 = RT_SP_ROW(1, a3, b3), tz3 = RT_SP_ROW(2, a3, b3);
        z0 = FCANON(1.0f / tz0); z1 = FCANON(1.0f / tz1); z2 = FCANON(1.0f / tz2); z3 = FCANON(1.0f / tz3);
        const int past = tz0 > far && tz1 > far && tz2 > far && tz3 > far;
        if (UNLIKELY(past) || UNLIKELY(near > tz0 && near > tz1 && near > tz2 && near > tz3)) {
            n += past ? 11u : 13u;
            RT_SP_REF();
            rt_wf((u8 *)&fr[0], tx0); rt_wf((u8 *)&fr[1], ty0); rt_wf((u8 *)&fr[2], z0); rt_wf((u8 *)&fr[3], far);
            rt_wf((u8 *)&fr[4], tx1); rt_wf((u8 *)&fr[5], ty1); rt_wf((u8 *)&fr[6], z1); rt_wf((u8 *)&fr[7], near);
            rt_wf((u8 *)&fr[8], tx2); rt_wf((u8 *)&fr[9], ty2); rt_wf((u8 *)&fr[10], z2); rt_wf((u8 *)&fr[11], z2);
            goto sent;
        }
        X0 = FCANON(tx0 * z0 * kx + mx); Y0 = FCANON(ty0 * z0 * ky + my); X1 = FCANON(tx1 * z1 * kx + mx); Y1 = FCANON(ty1 * z1 * ky + my);
        X2 = FCANON(tx2 * z2 * kx + mx); Y2 = FCANON(ty2 * z2 * ky + my); X3 = FCANON(tx3 * z3 * kx + mx); Y3 = FCANON(ty3 * z3 * ky + my);
        seen = !RT_SP_OUT();
        if (UNLIKELY(seen && (near > tz0 || near > tz1 || near > tz2 || near > tz3)) && !RT_PLANT(58)) return 0;
        n += seen ? 158u + 12u : 97u;
        RT_SP_REF();
        rt_wf((u8 *)&fr[6], z1); rt_wf((u8 *)&fr[10], z2);
    }
    rt_wf((u8 *)&fr[0], X0); rt_wf((u8 *)&fr[1], Y0); rt_wf((u8 *)&fr[2], z0); rt_wf((u8 *)&fr[3], seen ? u1 : bo);
    rt_wf((u8 *)&fr[4], X1); rt_wf((u8 *)&fr[5], Y1); rt_wf((u8 *)&fr[7], seen ? v1 : to);
    rt_wf((u8 *)&fr[8], X2); rt_wf((u8 *)&fr[9], Y2); rt_wf((u8 *)&fr[11], ri);
sent:;
    /* the header, in the list; the corners behind it. The queue of the header's place gets corners 1 and 3 after it, the other 0 and 2 */
    const u8 *const colour = f & 2u ? RT_V(RT_SP_COLOUR) : RT_HI(RT_SP_PLAIN);
    const u32 p0 = (rt_r32(H) & 0xFDFFFF00u) | (RT_SP_KIND & 0x020000FFu), p1 = rt_r32(H + 4);
    u8 *const Qa = (u8 *)g_sq + (at & 32u), *const Qb = (u8 *)g_sq + (~at & 32u);
    u32 next = at;
    p2 = (p2 & 0xFFE7FFFFu) | (RT_SP_KIND & 0x00180000u);
    rt_w32(d, p0); rt_w32(d + 4, p1); rt_w32(d + 8, p2); rt_w32(d + 12, p3);
    memcpy(__builtin_assume_aligned(d + 16, 4), __builtin_assume_aligned(colour, 4), 16);
    if (LIKELY(seen)) {
        const u32 even = RT_PLANT(55) ? rt_r32(colour + 12) : rt_r32(Qb + 28), uneven = rt_r32(colour + 12);
        rt_sp_corner(d + 32, 0xE0000000u, X0, Y0, z0, u0, v0, even);
        rt_sp_corner(d + 64, 0xE0000000u, X1, Y1, z1, u0, v1, uneven);
        rt_sp_corner(d + 96, 0xE0000000u, X2, Y2, z2, u1, v0, even);
        rt_sp_corner(d + 128, 0xF0000000u, X3, Y3, z3, u1, v1, uneven);
        rt_words8(Qb, d + 96);
        rt_words8(Qa, d + 128);
        next = RT_PLANT(63) ? at : at + 160u;
        stores += 61u;
    } else rt_words8(Qa, d);
    g_p4[0][14] = g_p4[0][15] = at >> 24 & 28u;
    /* under r15 */
    memcpy(__builtin_assume_aligned(st - 12, 4), &r[8], 12);
    rt_w32(st - 16, c->pr);
    memcpy(__builtin_assume_aligned(st - 36, 4), &fr[12], 16);
    memcpy(__builtin_assume_aligned(st - 44, 4), &r[4], 8);
    rt_wf(st - 48, u0); rt_wf(st - 52, v0); rt_wf(st - 56, u0); rt_wf(st - 60, v1);
    rt_wf(st - 64, u1); rt_wf(st - 68, v0); rt_wf(st - 72, u1); rt_wf(st - 76, v1);
    /* the library's words */
    const u32 n4 = rt_r32(N + 16);
    rt_w32(P, p0); rt_w32(P + 4, p1); rt_w32(P + 8, p2); rt_w32(P + 12, p3);
    rt_w32(P + 16, rt_r32(N)); rt_w32(P + 20, next); rt_w32(P + 24, n4); rt_w32(P + 28, rt_r32(N + 4)); rt_w32(P + 32, rt_r32(N + 12));
    rt_w32(P + 36, at & 0xFC000000u); rt_w32(P + 40, RT_SP_P + 20u);
    rt_w32(H, p0); rt_w32(H + 4, p1); rt_w32(H + 8, p2); rt_w32(H + 12, p3);
    rt_w32(N + 8, next);
    rt_w32(RT_V(RT_SP_BEGUN), RT_SP_KIND);
    rt_w32(K, list); rt_w32(K + 12, t0); rt_w32(K + 16, t1);
    /* the registers of the last call */
    r[0] = 0x9Cu; r[1] = RT_SP_NEXT; r[2] = n4; r[3] = 0x4000u; r[4] = RT_SP_P; r[5] = RT_SP_P_NEXT; r[6] = RT_SP_NEXT; r[7] = next;
    c->fpul = fpul;
    SET_T(c, 1);
    c->mem_stores += stores;
#undef RT_V
#undef RT_SP_ROW
#undef RT_SP_TURN
#undef RT_SP_OUT
#undef RT_SP_REF
    return (s32)n;
}

#endif /* RT_CHECK_ONLY */

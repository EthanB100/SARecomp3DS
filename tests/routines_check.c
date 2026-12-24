/* The forged test of the small routines (host only; source/core/natives/routines.h, included here): each case is a
 * constructed state; the routine's function runs on it, then the reference runs as many instructions from the same state, and
 * everything is compared: the place it leaves at, the whole CPU struct with the idle detector, the instruction and store
 * counts, every byte of the test's regions of main RAM and video memory and all the written marks (every 512th case: all of
 * both memories), and that a declined call changed nothing at all. Whether a case must be answered or declined, and that a
 * walk does not stop before it has to, is worked out by the test from what it built.
 *
 * The reference:
 *  - as tests/run.sh builds it (no game data): models that go step by step as the game's code does, through the same memory,
 *    asking the interpreter's own idle detector at every branch back;
 *  - with -DROUTINES_REAL also the interpreter on the game's own code, out of a main-RAM dump (your own; never part of this
 *    repository): the models are then checked against it in the same run. After the cases each byte of that code which the
 *    answers rest on is changed once (guard): the lookup must refuse the routine's native, and give it again with the byte back.
 *
 * The cases, by routine:
 *  tree   skeletons of 1 to 300 nodes, up to 40 calls deep; the wanted node the first, any, none, null; a node on the last
 *         place in RAM; nodes in another mirror, under the counter, in a circle; a watched line under the stack or the counter
 *  path   0 to 120 segments, lengths of 0, below 0, infinite, NaN; the distance on a segment's edge, outside the path;
 *         closed paths wrapped from below 0, on whole multiples, by a length of 0, by a quotient too large; every kind
 *  far    lists of 1 to 64 entries, tested and not, with and without a range of their own, saved positions, too far by the first,
 *         second or third difference, near, on the edge; and each list again after one change: a point moved by one unit,
 *         a range changed, the reference point elsewhere, an entry used for another object, the visible word changed
 *  range  with and without an entry, near and too far by each difference, on the edge; the entry's bit 3, ranges of 0
 *  words  every alignment, 1 to 3,000 words, both directions; across page edges, the end of video memory and of RAM, every mirror
 *         of both; other memories; a watched line under the target (the words before it are copied) and under the source
 *  scan   the hit on and off the records' grid, before, inside and after them; the end anywhere in a record
 *  prs    streams of random tokens entered at any control bit, on their own and unpacked over themselves; the source and the target
 *         running into the end of RAM, copies from in front of it; watched lines ahead; that it stops only where it has to
 *  find   the record wanted before, inside and after the array, first and last; the records running over the end of RAM
 *  head   every flag alone, every pair, any set of them; items in and out of their range; no texture, none set, every size and
 *         format; the state and the texture at 0x8C and 0x0C, elsewhere, under the stack, at the end of RAM; a watched line under
 *         and beside each word written
 *  copy   every list and every place of the kinds' table with every kind in it; colours of 0 to 1 and odd ones; the state over
 *         and beside the words written; a watched line under each of them; FPSCR.SZ and PR
 *  pairs  nine rows of 0 to 7 objects, with players among them, at places near each other, on the edge, in one place without a size, no
 *         number; full lists, missing shapes, pointers that are none, watched lines, both players. Each pair that is left to the game
 *         is answered by the test: it changes positions and radii, takes objects out of rows, leaves odd registers, and the pass
 *         goes on at the return address, through the mirror too, up to its end; now and then the word that the return address was
 *         pushed to is written over before that, as by an interrupt
 *  state  fog off and on, both ends of the blending with each of its twelve ways and with numbers that are none, also such as are
 *         right in their low bits; every list and every kind; a second volume; the state in another place, with a texture; a
 *         watched line under and beside each word written
 *  sprite flat and in space, turned or not, mirrored, in either colour; before and behind both planes, exactly on them, cut by the
 *         near one; seen and beyond each side of the window, any of its corners exactly on the edge; the numbers of the picture and
 *         of the texture small, past 8 bits, below 0, any; the texture new, set already, either half the same, too large by little
 *         and by much; the five things read at 0x8C and 0x0C, over and beside the words written, the first of them on the stack and
 *         not on 4 bytes; the next place in either queue, the lowest and the last that RAM has, a lower, a later, another one;
 *         numbers that are none; a watched line under and beside each word written; the watch on slow stores (the PC's alone)
 * and for all: the slice one short, exact and long, any idle detector, both rounding modes, any other register.
 *
 *   clang -O2 -std=gnu11 -w -ffp-contract=off -Isource tests/routines_check.c -o build/tests/routines.exe
 *   build/tests/routines.exe CASES [SEED] [PLANT]
 *
 *   H=source/platform/host; S="$(find source/core -name '[a-z]*.c') $H/dnstats.c $H/njcheck.c $H/walkcheck.c"
 *   clang -O2 -std=gnu11 -w -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource -DRECOMP_EMPTY -DROUTINES_REAL \
 *         tests/routines_check.c $S -o build/routines_real.exe
 *   build/routines_real.exe CASES SEED PLANT <main-RAM dump, 16 MB>
 *
 * PLANT k builds in a planted fault (routines.h RT_PLANT), and the run must find mismatches in that routine: that is its OK.
 *  tree   1 the slice test of a found search left out, 2 the watch test left out, 3 a sibling's return address taken for a
 *         child's, 4 the way through siblings not charged
 *  path   5 a length of 0 counted as 0, 6 a segment left when its end is reached instead of passed, 7 no step down for a
 *         quotient below 0, 8 the detector left as it was
 *  far    9 a saved position ignored, 10 a test does not reset the detector, 11 the visible word ignored
 *  range  12 the watch test left out, 13 the entry's bit 3 ignored
 *  words  14 only the first page marked, 15 the end of video memory ignored, 16 the alignment test left out, 17 the upper 8 MB of
 *         the area not folded onto the lower, 18 a watched line copied over
 *  scan   19 the hit passed over, 20 the last record passed over
 *  find   25 the last record passed over, 26 the hit passed over
 *  pairs  27 a pair on the edge taken for one that touches, 28 the 100 units of the players' lists ignored, 29 not asked whether
 *         there are shapes, 30 the detector's store count without the last pair's, 31 a watched list ignored, 32 a watched stack ignored,
 *         66 the pushed return address put right though something else is there by then, 67 looked for at one place for all five
 *         routines, 68 one pair of the loop forgotten on the way back
 *  head   33 the stack's watched lines ignored, 34 the header's, 35 a store too few with flag 0x80, 36 bit 6 not set for a second
 *         volume, 39 the old blend bits left in, 40 the depth item's old bit left in, 42 the last local not written, 43 one item
 *         taken for another
 *  copy   37 a state over the words written not seen, 38 the watched lines ignored, 41 no fixed blending in an opaque list,
 *         44 the second colour from the wrong place
 *  state  45 the caller's r14 left where the build finds the pointer's address, 46 one way back for both fog calls, 47 a store too few,
 *         48 the watched lines ignored, 49 no fixed blending in an opaque list, 50 a state in another place not seen, 51 the twelfth
 *         way to blend counted like the others, 52 a modifier list taken, 53 bit 6 not set for a second volume
 *  sprite 54 the polygon's watched lines ignored, 55 the older last word of a queue lost, 56 the texture's second word not asked,
 *         57 a texture too large taken, 58 a square that the near plane cuts taken, 59 mirrored the wrong way, 60 the window asked
 *         for one corner only, 61 a store too few, 62 what is read over the words written not seen, 63 the next place not moved
 *         on, 64 a sprite exactly on the far plane taken for one behind it, 65 every watched line ignored,
 *         69 the picture's number cut to 8 bits, 70 the texture's (these two stand in the test, sprite_fn)
 *  prs    21 the watched lines ignored, 22 a copy from 1 to 3 back taken four bytes at a time, 23 the end of the source not looked
 *         at, 24 the detector as after a copy when a single byte was last
 * Without a plant every kind of case must have been met (the cells). Last line: "routines: OK ..." (exit 0) or "routines: FAIL ..."
 * (exit 1). */
static int g_plant;
#define RT_TEST
#define RT_PLANT(k) (g_plant == (k))
#include "core/natives/routines.h"
#ifdef ROUTINES_REAL
#include "core/natives/ninja_native.h"
#endif
#include <fenv.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64)
#include <xmmintrin.h>
#define FLUSH_ZERO(on) _mm_setcsr((_mm_getcsr() & ~0x8040u) | ((on) ? 0x8040u : 0))
#else
#define FLUSH_ZERO(on) ((void)(on))
#endif

#ifndef ROUTINES_REAL
_Alignas(64) u8 g_ram_arr[RAM_SIZE + RAM_PAD];
u8 g_code_line[RAM_SIZE >> 5];
static u8 g_vram_arr[2 * VRAM_SIZE + 0x10000]; /* (what the planted faults 15 and 17 write past the end lands here) */
u8 *g_vram = g_vram_arr;
u8 g_vram_dirty[VRAM_SIZE >> 12];
void (*g_io_write_hook)(u32 a, int size, u32 v);
u32 g_sq[16], g_p4[256][64], g_fsca_sin[0x4001];
#else
void dc_log(const char *fmt, ...) { va_list ap; va_start(ap, fmt); vprintf(fmt, ap); va_end(ap); } /* main.c's */
volatile int g_render_job_step;     /* render_job_host.c's */
#endif

/* ---- random ---- */
static u64 g_x;
static u32 rnd(void) { g_x ^= g_x << 13; g_x ^= g_x >> 7; g_x ^= g_x << 17; return (u32)(g_x >> 16); }
static u32 below(u32 n) { return (u32)(((u64)rnd() * n) >> 32); }
static int one_in(u32 n) { return below(n) == 0; }
static f32 rand_m(f32 to) { return (f32)((double)to * ((double)rnd() / 2147483648.0 - 1.0)); }
/* 1 +-0, 2 a denormal, 3 an infinity, 4 a NaN */
static u32 rand_odd(u32 kind) {
    const u32 s = rnd() & 0x80000000u;
    return s | (kind == 1 ? 0u : kind == 2 ? 1u + below(0x7FFFFFu) : kind == 3 ? 0x7F800000u : 0x7F800001u + below(0x7FFFFEu));
}
/* a place in a table: mostly one of the first few, now and then one past 8 bits, below 0, or any number at all */
static u32 rand_place(u32 few) {
    const u32 k = below(16);
    return k == 0 ? 256 + below(1024) : k == 1 ? 0u - 1u - below(1024) : k == 2 ? rnd() : k < 5 ? 0 : below(few);
}
static u32 mirror(void) { static const u32 m[] = {0x8C000000u, 0x8C000000u, 0x0C000000u, 0xAC000000u}; return m[below(4)]; }

/* ---- the memory the cases use: the stack, the fixed words, a working area, the last bytes of RAM; the start, a middle and
 * the end of video memory; the marks ---- */
#define L0 0x0000EC00u
#define L1 0x0000F800u
#define A0 0x00A00000u
#define A1 0x00A08000u
#define T0 0x00FFC000u
#define D0 0x00B00000u          /* where the sprites go */
#define D1 0x00B02000u
#define D2 0x008B0000u          /* the lowest place they may */
#define V1LO 0x00300000u
#define V1HI 0x00308000u
#define V2LO 0x007FC000u
enum { M_RAM = 1, M_VRAM = 2, M_PRS = 4, M_PAIRS = 8, M_HEAD = 16, M_SPR = 32 };
static const struct { int set, vram; u32 lo, hi; } k_reg[] = {      /* vram: 0 RAM, 1 video memory, 2 its marks, 3 the queues, 4 QACR */
    {M_HEAD, 0, 0x671CA0u, 0x671CC0u}, {M_HEAD, 0, 0x67BE80u, 0x67C0C0u}, {M_HEAD, 0, 0x8A2E60u, 0x8A2E80u},
    {M_HEAD, 0, 0x8A3100u, 0x8A3400u}, {M_HEAD, 0, 0x88F740u, 0x88FC20u},
    {M_SPR, 0, 0x66CCA0u, 0x66CCE0u}, {M_SPR, 0, 0x6733A0u, 0x6733E0u}, {M_SPR, 0, 0x88F520u, 0x88FC20u}, {M_SPR, 0, 0x890040u, 0x890080u},
    {M_SPR, 0, 0x8A3300u, 0x8A3320u}, {M_SPR, 0, D0, D1}, {M_SPR, 0, D2, D2 + 0x100u}, {M_SPR, 3, 0, sizeof g_sq}, {M_SPR, 4, 14 * 4, 16 * 4},
    {M_RAM | M_HEAD | M_SPR, 0, L0, L1}, {M_RAM, 0, 0x18B700u, 0x18B740u}, {M_RAM, 0, 0x79A300u, 0x79A340u}, {M_RAM, 0, 0x1C0E00u, 0x1C0E40u},
    {M_RAM | M_VRAM | M_PRS | M_HEAD | M_SPR, 0, A0, A1}, {M_RAM | M_VRAM | M_PRS | M_HEAD | M_SPR, 0, T0, RAM_SIZE}, {M_PRS, 0, 0, 0x4000u},
    {M_PAIRS, 0, 0x19B380u, 0x19B3C0u}, {M_PAIRS, 0, 0x73ED60u, 0x747660u}, {M_PAIRS, 0, 0x752B00u, 0x752B40u}, {M_PAIRS, 0, 0x78C540u, 0x78C580u},
    {M_VRAM, 1, 0, 0x4000u}, {M_VRAM, 1, V1LO, V1HI}, {M_VRAM, 1, V2LO, VRAM_SIZE}, {M_VRAM, 2, 0, VRAM_SIZE >> 12}};
#define NREG (sizeof k_reg / sizeof k_reg[0])
static const char *const k_mem[] = {"ram", "vram", "marks", "queues", "p4"};
static u8 *reg_at(u32 i) {
    u8 *const m[] = {g_ram_arr, g_vram, g_vram_dirty, (u8 *)g_sq, (u8 *)g_p4};
    return m[k_reg[i].vram] + k_reg[i].lo;
}
static u32 reg_len(u32 i) { return k_reg[i].hi - k_reg[i].lo; }
typedef struct Img { u8 part[0x20000]; u8 *ram, *vram; } Img;   /* the regions; ram, vram: all of both, when asked for */
static Img g_before, g_after, g_model;
static void img_take(Img *m, int set, int all) {
    u32 o = 0;
    for (u32 i = 0; i < NREG; i++)
        if (k_reg[i].set & set) { memcpy(m->part + o, reg_at(i), reg_len(i)); o += reg_len(i); }
    if (all) { memcpy(m->ram, g_ram_arr, RAM_SIZE); memcpy(m->vram, g_vram, VRAM_SIZE); }
}
static void img_put(const Img *m, int set, int all) {
    u32 o = 0;
    for (u32 i = 0; i < NREG; i++)
        if (k_reg[i].set & set) { memcpy(reg_at(i), m->part + o, reg_len(i)); o += reg_len(i); }
    if (all) { memcpy(g_ram_arr, m->ram, RAM_SIZE); memcpy(g_vram, m->vram, VRAM_SIZE); }
}
static int img_same(const Img *m, int set, int all, char *where) {
    u32 o = 0;
    for (u32 i = 0; i < NREG; i++) {
        if (!(k_reg[i].set & set)) continue;
        const u32 n = reg_len(i);
        const u8 *const p = reg_at(i);
        if (memcmp(p, m->part + o, n)) {
            u32 k = 0;
            while (p[k] == m->part[o + k]) k++;
            sprintf(where, "%s+%06X", k_mem[k_reg[i].vram], (unsigned)(k_reg[i].lo + k));
            return 0;
        }
        o += n;
    }
    if (all && memcmp(g_ram_arr, m->ram, RAM_SIZE)) { strcpy(where, "ram outside the regions"); return 0; }
    if (all && memcmp(g_vram, m->vram, VRAM_SIZE)) { strcpy(where, "video memory outside the regions"); return 0; }
    return 1;
}

/* ---- the models' memory: the 64-bit addresses of video memory; anything else is main RAM (a plain offset too) ---- */
static u32 g_count;       /* instructions of the model */
static int g_deep, g_deepest, g_nodes;
static int in_vram(u32 a) { return (a & 0x1C000000u) == 0x04000000u; }
static u8 *at(u32 a) { return in_vram(a) ? g_vram + (a & (VRAM_SIZE - 1u)) : g_ram_arr + (a & (RAM_SIZE - 1u)); }
static u32 ld32(u32 a) { u32 v; memcpy(&v, at(a), 4); return v; }
static u32 ld16s(u32 a) { s16 v; memcpy(&v, at(a), 2); return (u32)(s32)v; }
static u32 ld8u(u32 a) { return *at(a); }
static void put32(u32 a, u32 v) { memcpy(at(a), &v, 4); }
static void put16(u32 a, u32 v) { const u16 h = (u16)v; memcpy(at(a), &h, 2); }
static void putf(u32 a, f32 v) { put32(a, f2u(v)); }
static void st32(Sh4 *c, u32 a, u32 v) {
    put32(a, v);
    if (in_vram(a)) g_vram_dirty[(a & (VRAM_SIZE - 1u)) >> 12] = 1;
    c->mem_stores++;
}
static void push(Sh4 *c, u32 v) { c->r[15] -= 4; st32(c, c->r[15], v); }
static u32 pop(Sh4 *c) { const u32 v = ld32(c->r[15]); c->r[15] += 4; return v; }
static u32 canon(f32 f) { return f != f ? 0x7FC00000u : f2u(f); }
#define OPS(k) (g_count += (k))
#define F(i) u2f(c->fr[i])
#define SETT(x) SET_T(c, x)
#define GETT (c->sr & 1u)

/* ---- the comparison ---- */
typedef s32 (*Fn)(Sh4 *c, s32 left, u32 *pc);           /* the routine: instructions, 0 = declined */
typedef void (*Model)(Sh4 *c, u32 *pc, u32 to);         /* goes on until g_count reaches `to` or the routine is left */
static u32 g_bad, g_told, g_case, g_pc_after;
static Sh4 g_cpu_after;
static const char *g_who;
static void bad(const char *fmt, ...) {
    g_bad++;
    if (g_plant || ++g_told > 6) return;
    printf("%s, case %u: ", g_who, (unsigned)g_case);
    va_list ap; va_start(ap, fmt); vprintf(fmt, ap); va_end(ap);
    printf("\n");
}
static int cpu_same(const Sh4 *a, const Sh4 *b, int copy, char *where) {
    Sh4 t = *b;
    t.pc = a->pc; t.cur_pc = a->cur_pc; t.slice_left = a->slice_left; t.cycles = a->cycles;
    if (copy && a->idle_stores != a->mem_stores && (t.idle_stores != t.mem_stores || t.idle_target == 0x8C652480u)) {
        /* a loop that stores in every pass: whatever the detector holds, its next question resets it on both sides */
        t.idle_target = a->idle_target; t.idle_stores = a->idle_stores; t.idle_valid = a->idle_valid; t.idle_passes = a->idle_passes;
        memcpy(t.idle_snap, a->idle_snap, sizeof t.idle_snap);
    }
    if (!memcmp(a, &t, sizeof t)) return 1;
    for (u32 o = 0; o < sizeof t; o += 4)
        if (memcmp((const u8 *)a + o, (const u8 *)&t + o, 4)) {
            u32 x, y; memcpy(&x, (const u8 *)a + o, 4); memcpy(&y, (const u8 *)&t + o, 4);
            sprintf(where, "cpu+%X is %08X, not %08X", (unsigned)o, (unsigned)x, (unsigned)y);
            break;
        }
    return 0;
}

#ifdef ROUTINES_REAL
/* ---- the game's bytes that the answers rest on: each instruction that the interpreter ran for one, and what it loaded from
 * around itself (literal pools, jump tables) ---- */
static u64 g_used[RAM_SIZE >> 1];       /* for each 16-bit word a bit a place that calls were answered from */
static struct { const char *who; u32 pc; } g_from[64];
static u64 from_bit(const char *who, u32 pc) {
    u32 i = 0;
    while (i < 63 && g_from[i].who && (g_from[i].pc != pc || strcmp(g_from[i].who, who))) i++;
    if (g_from[i].who && g_from[i].pc != pc) bad("answered from more than 64 places");
    g_from[i].who = who;
    g_from[i].pc = pc;
    return 1ull << i;
}
static void rests_on(u32 a, u32 n, u64 from) { for (u32 o = 0; o < n; o += 2) g_used[RT_OFF(a + o) >> 1] |= from; }
static void instruction(const Sh4 *c, u32 pc, u64 from) {
    const u32 op = ld16s(pc) & 0xFFFFu, m = c->r[op >> 4 & 15u], d = op & 15u;
    u32 a = 0, n = 0;                   /* what it loads */
    switch (op >> 12) {
    case 0: if (d >= 12 && d <= 14) { a = c->r[0] + m; n = 1u << (d - 12); } break;
    case 5: a = m + 4 * d; n = 4; break;
    case 6: if (d <= 6 && d != 3) { a = m; n = 1u << (d & 3); } break;
    case 8: if ((op >> 9 & 7u) == 2) { n = 1u + (op >> 8 & 1u); a = m + n * d; } break;
    case 9: a = pc + 4 + 2 * (op & 255u); n = 2; break;
    case 13: a = (pc & ~3u) + 4 + 4 * (op & 255u); n = 4; break;
    case 15: if (d == 6 || d == 8 || d == 9) { a = m + (d == 6 ? c->r[0] : 0); n = 4; } break;
    }
    rests_on(pc, 2, from);
    if (n && a - pc + 0x800u < 0x1000u) rests_on(a, n, from);
    const u32 jump = op & 0xF0FFu;      /* a branch runs the instruction behind it too */
    if (op >> 13 == 5 || (op & 0xFD00u) == 0x8D00u || jump == 0x0003u || jump == 0x0023u || jump == 0x400Bu || jump == 0x402Bu ||
        op == 0x000Bu) instruction(c, pc + 2, from);
}
static int given(u32 pc) { RecompFront fe; return game_native_lookup(pc, &fe); }
static void guard(void) {
    u32 natives = 0, bytes = 0;
    recomp_init();
    g_recomp_enabled = g_native_enabled = 1;
    g_routines = RTN_BUILT;
    for (u32 i = 0; i < 64 && g_from[i].who; i++) {
        const u32 pc = g_from[i].pc;
        u64 from = 1ull << i;           /* its own calls, and those that began inside the routine, where the lookup has nothing */
        int entries = 0;
        g_who = g_from[i].who;
        for (u32 k = 0; k < 64 && g_from[k].who; k++)
            if (!strcmp(g_from[k].who, g_who)) { if (given(g_from[k].pc)) entries++; else from |= 1ull << k; }
        if (!entries) bad("the lookup gives no native for the game's own code at %08X", (unsigned)pc);
        if (!given(pc)) continue;
        const u32 before = bytes;
        natives++;
        for (u32 o = 0; o < RAM_SIZE; o++) {
            if (!(g_used[o >> 1] & from)) continue;
            const u8 was = g_ram_arr[o];
            bytes++;
            mem_write8(0x8C000000u + o, (u8)(was ^ 1u << (o & 7u)));
            if (given(pc)) bad("%08X is given with %08X changed", (unsigned)pc, (unsigned)(0x8C000000u + o));
            mem_write8(0x8C000000u + o, was);
            if (!given(pc)) bad("%08X is not given again after a change at %08X", (unsigned)pc, (unsigned)(0x8C000000u + o));
        }
        printf("guard: %s %08X: %u bytes\n", g_who, (unsigned)pc, (unsigned)(bytes - before));
    }
    printf("guard: %u natives, %u bytes of the game's code that their answers rest on, each changed once\n", (unsigned)natives, (unsigned)bytes);
}
#endif

/* expect: 1 it must answer, 0 it must decline, -1 either. Returns the instructions answered; the memory is then as it left it. */
static s32 run_case(const char *who, Fn fn, Model model, const Sh4 *c0, u32 pc0, int expect, int set) {
    char where[96];
    Sh4 a = *c0, b = *c0;
    const int all = (++g_case & 511u) == 0, copy = set == M_VRAM;
    g_who = who;
    img_take(&g_before, set, all);
    u32 pa = pc0;
    const s32 n = fn(&a, c0->slice_left, &pa);
    g_pc_after = pa;
    g_cpu_after = a;
    if (n <= 0) {
        if (!cpu_same(&a, c0, 0, where)) bad("declined, but %s", where);
        else if (pa != pc0) bad("declined, but the place moved");
        else if (!img_same(&g_before, set, all, where)) bad("declined, but %s changed", where);
        else if (expect == 1) bad("declined for no reason");
        else return 0;
        img_put(&g_before, set, all);
        return 0;
    }
    if (expect == 0) { bad("answered (%d instructions) where it must decline", (int)n); img_put(&g_before, set, all); return 0; }
    img_take(&g_after, set, all);
    img_put(&g_before, set, all);
    u32 pb = pc0;
    g_count = 0;
    model(&b, &pb, (u32)n);
    int ok = 0;
    if (g_count != (u32)n) bad("%d instructions, the model %u", (int)n, (unsigned)g_count);
    else if (n > c0->slice_left) bad("%d instructions in a slice of %d", (int)n, (int)c0->slice_left);
    else if (pa != pb) bad("left at %08X, not %08X", (unsigned)pa, (unsigned)pb);
    else if (!cpu_same(&a, &b, copy, where)) bad("%s (after %d instructions)", where, (int)n);
    else if (!img_same(&g_after, set, all, where)) bad("%s differs (after %d instructions)", where, (int)n);
    else ok = 1;
#ifdef ROUTINES_REAL
    img_put(&g_before, set, all);
    Sh4 d = *c0;
    d.pc = pc0;
    const u32 st0 = g_cpu.mem_stores;   /* (a store queue sent into main RAM counts there) */
    const u64 from = from_bit(who, pc0);
    while (c0->slice_left - d.slice_left < n && !d.stop) { instruction(&d, d.pc, from); sh4_step1_body(&d); }
    d.mem_stores += g_cpu.mem_stores - st0;
    g_cpu.mem_stores = st0;
    const s32 nd = c0->slice_left - d.slice_left;
    if (ok && (d.pc != pa || nd != n)) bad("the interpreter is at %08X after %d", (unsigned)d.pc, (int)nd);
    else if (ok && !cpu_same(&a, &d, copy, where)) bad("against the interpreter: %s", where);
    else if (ok && !img_same(&g_after, set, all, where)) bad("against the interpreter: %s differs", where);
#endif
    (void)ok;
    img_put(&g_after, set, all);
    return n;
}

/* ---- a CPU with nothing in it that matters ---- */
static void rand_cpu(Sh4 *c) {
    memset(c, 0, sizeof *c);
    for (u32 i = 0; i < 16; i++) { c->r[i] = rnd(); c->fr[i] = rnd(); c->xf[i] = rnd(); }
    for (u32 i = 0; i < 8; i++) c->r_bank[i] = rnd();
    c->gbr = rnd(); c->vbr = rnd(); c->ssr = rnd(); c->spc = rnd(); c->sgr = rnd(); c->dbr = rnd(); c->mach = rnd(); c->macl = rnd();
    c->sr = 0x40000000u | (rnd() & 0x3F3u);
    c->fpscr = 0x00040000u | (rnd() & 0x0023FFFFu);
    c->fpul = rnd();
    c->pr = (one_in(4) ? 0x0C900000u : 0x8C010000u) | (rnd() & 0xFFFFEu);      /* (a stage's program runs at 0x0C......) */
    c->mem_stores = rnd();
    c->code_gen = 5;
    c->idle_exits = 3;
    c->idle_target = 0xFFFFFFFFu;
}
/* the idle detector, once the registers are set: head the loop asked about, reg the register that moves by step a pass */
static int detector(Sh4 *c, u32 head, u32 reg, u32 step) {
    static const u32 k_other[] = {0xFFFFFFFFu, 0x8C651794u, 0x8C091330u};
    c->idle_target = one_in(3) ? k_other[below(3)] : head;
    c->idle_stores = c->mem_stores - (one_in(3) ? 1 + below(4) : 0);
    c->idle_valid = (int)below(2);
    c->idle_passes = one_in(9) ? rnd() & 0x3FFFFFFFu : below(12);
    idle_state(c, c->idle_snap);
    c->idle_snap[reg] -= step * below(9);
    if (one_in(4)) for (u32 i = 0; i < IDLE_WORDS; i++) if (i != reg) c->idle_snap[i] = rnd();
    int ahead = 0;                              /* a snapshot to be compared that lies ahead: no loop leaves that */
    if (one_in(12)) { c->idle_snap[reg] = c->r[reg] + step * (1 + below(20)); ahead = 1; }
    return ahead && c->idle_valid && c->idle_target == head && c->idle_stores == c->mem_stores;
}
static const s32 k_more[] = {0, 1, 7, 100000, 0x3FFFFFFF};
static s32 long_slice(u32 full) { return (s32)full + k_more[below(5)]; }

/* ---- cells: every kind of case must be met ---- */
enum {
    C_RZ,
    C_TFOUND, C_TNONE, C_TROOT, C_T30, C_TDEEP, C_TEND, C_TEXACT, C_TODD,
    C_POPEN, C_PCLOSED, C_POTHER, C_PGIVEUP, C_PZERO, C_PTHROUGH, C_PWHOLE, C_PBELOW, C_PEMPTY, C_PODDF, C_PCUT,
    C_FX, C_FY, C_FZ, C_FSAVED, C_FDEF, C_FVIS, C_FEND, C_FTAIL, C_FNEAR, C_FEDGE, C_FGOES, C_FSNAP, C_FSNAPOLD, C_FRAMEND, C_FCUT,
    C_FSAME, C_FMOVE1, C_FRANGE, C_FJUMP, C_FREUSE, C_FWORD, C_FONWORD,
    C_RNEAR, C_RFX, C_RFY, C_RFZ, C_RNOENT, C_RIN, C_REDGE, C_RODD,
    C_WUP, C_WDOWN, C_WPAGE, C_WVEND, C_WREND, C_WMIR, C_WHIGH, C_WALIGN, C_WWATCH, C_WBEFORE, C_WOTHER,
    C_SHIT, C_SOFF, C_SLAST, C_SCUT, C_SGOES, C_SAHEAD,
    C_ZEND, C_ZCOPY, C_ZBITS, C_ZOVER, C_ZWATCH, C_ZFRONT, C_ZSEND, C_ZDEND, C_ZSLICE, C_ZREST, C_ZODD,
    C_NHIT, C_NLAST, C_NCUT, C_NGOES, C_NAHEAD, C_NEND, C_NODD,
    C_KWHOLE, C_KNONE, C_KEND, C_KPAIRS, C_KD4, C_K800, C_KA10, C_KDAE, C_KCDC, C_KLIST0, C_KLIST1, C_KLIST2, C_KLIST3, C_KFULL, C_KWATCH,
    C_KBOTH, C_KSHAPES, C_KODD, C_KEDGE, C_KNAN, C_KSAME, C_KDIES, C_KUNDER, C_KSLICE, C_KIDLE, C_KNOT,
    C_HSHORT, C_HALONE, C_HPAIR, C_HMANY, C_HNOTEX, C_HNULL, C_HPAL5, C_HPAL6, C_HTEX, C_HSIZE, C_HODDSIZE, C_HVOL, C_HVOLBIT, C_HLOW,
    C_HBESIDE, C_HWATCH, C_HFILTER, C_HOTHER, C_HEND, C_HEXACT, C_HCUT,
    C_CSHORT, C_COPAQUE, C_CODD, C_CK0, C_CK1, C_CK2, C_CK3, C_CK4, C_CK16, C_CKELSE, C_CPLACE, C_CLOW, C_COVER, C_CBESIDE, C_CWATCH,
    C_CMODE, C_CEXACT, C_CCUT,
    C_XNOFOG, C_XFOG, C_XSRC, C_XDST, C_XOPAQUE, C_XK0, C_XK1, C_XVOL, C_XVOLBIT, C_XNUMBER, C_XPLACE, C_XTEX, C_XMODE, C_XLIST, C_XKIND,
    C_XWATCH, C_XBESIDE, C_XEXACT, C_XCUT,
    C_VFLAT, C_VTURN, C_VSPACE, C_VSPTURN, C_VSEEN, C_VPAST, C_VNEAR, C_VLEFT, C_VRIGHT, C_VTOP, C_VBOTTOM, C_VSPPAST, C_VSPNEAR,
    C_VSPLEFT, C_VSPRIGHT, C_VSPTOP, C_VSPBOTTOM, C_VCLIP, C_VEDGE, C_VNEW, C_VSAME, C_VSECOND, C_VBIG, C_VPLAIN, C_VMIRU, C_VMIRV,
    C_VCOLOUR, C_VWHITE, C_VLOW, C_VSTACK, C_VQ0, C_VQ1, C_VEND, C_VPLACE, C_VOVER, C_VBESIDE, C_VUNDER, C_VODDF, C_VFPU, C_VLIST,
    C_VMODE, C_VPOINTER, C_VWATCH, C_VWBESIDE, C_VEXACT, C_VCUT, C_VPICHIGH, C_VPICLOW, C_VTEXHIGH, C_VTEXLOW,
    C_VFIRST, C_VROOM, C_VHOOK,
    NCELL
};
static const char *const k_cell[NCELL] = {
    "rounding toward zero",
    "tree: found", "none", "the first node", "30 deep", "too deep", "a node at the end of RAM", "the exact slice", "declined",
    "path: open", "closed", "another kind", "given up", "a length of 0", "through all", "a whole quotient", "below 0", "empty",
    "odd lengths", "a slice cut",
    "far: x", "y", "z", "saved", "no range", "visible", "the list's end", "after a test", "near", "on the edge",
    "the detector goes on", "takes the registers", "in an earlier run", "at the end of RAM", "a slice cut",
    "the same list", "a point moved by 1", "a range changed", "a jump", "an entry reused", "the word changed",
    "the stack on a word that is read",
    "range: near", "x", "y", "z", "no entry", "from 0x8C091928", "on the edge", "declined",
    "words: up", "down", "a page edge", "the end of video memory", "the end of RAM", "a mirror", "the upper 8 MB", "misaligned",
    "a watched target", "the words before it", "another memory",
    "scan: a hit ahead", "off the grid", "to the last", "a slice cut", "the detector goes on", "a snapshot ahead",
    "prs: the end", "a copy left", "between tokens", "over itself", "a watched line", "from in front of RAM", "the end of the source",
    "the end of RAM", "the slice", "no control bit left", "declined",
    "find: a hit ahead", "to the last", "a slice cut", "the detector goes on", "a snapshot ahead", "the end of RAM", "declined",
    "pairs: a whole pass", "none this time", "to the end", "pairs passed over", "left: 0x8C0335D4", "0x8C033800", "0x8C033A10",
    "0x8C033DAE", "0x8C033CDC", "into list 1", "2", "3", "4", "a list full", "a watched list", "both players", "without shapes",
    "an odd pointer", "passed over: on the edge", "no number", "one place without a size", "an object gone in between",
    "a word under the stack written over", "a slice cut", "the detector not reset", "declined",
    "head: the short form", "every flag alone", "every pair", "more flags", "no texture", "none set", "palette 5", "palette 6",
    "another format", "every size", "an odd size", "a second volume", "with its bit", "at 0x0C", "a watched line beside",
    "a watched line", "no such filter", "declined", "at the end of RAM", "the exact slice", "a slice too short",
    "copy: the short form", "opaque", "a modifier list", "kind 0", "kind 1", "kind 2", "kind 3", "kind 4", "kind 16", "another kind",
    "every place of the table", "at 0x0C", "the state over the words written", "the state beside them", "a watched line", "SZ or PR",
    "the exact slice", "a slice too short",
    "state: fog off", "fog on", "every way for the source", "for the target", "opaque", "kind 0", "kind 1", "a second volume", "with its bit",
    "no such way", "another place", "a texture", "SZ", "a modifier list", "another kind", "a watched line", "a watched line beside",
    "the exact slice", "a slice too short",
    "sprite: flat", "flat and turned", "in space", "in space and turned", "seen", "flat: too far", "too near", "left", "right", "above",
    "below", "in space: too far", "too near", "left", "right", "above", "below", "cut by the near plane", "on an edge", "a new texture",
    "the one set", "half the same", "too large", "not mirrored", "u mirrored", "v mirrored", "the game's colour", "the library's",
    "at 0x0C", "on the stack", "from the first queue", "from the second", "at the end of RAM", "another place", "over the words written",
    "beside them", "under the polygon", "odd numbers", "SZ or PR", "another list", "another mode", "other pointers", "a watched line",
    "a watched line beside", "the exact slice", "a slice too short", "a picture past 255", "a picture below 0", "a texture past 127",
    "a texture below -128", "new in its first word alone", "the lowest place", "a watch on slow stores",
};
static u64 g_cell[NCELL];

/* ==== 0x8C056678 ==== */
static u32 g_until;
static void tree_call(Sh4 *c, u32 *pc) {
    u32 *const r = c->r;
    if (g_count >= g_until || g_deep > 200) { g_count += 1000000; return; }     /* (a circle) */
    if (++g_deep > g_deepest) g_deepest = g_deep;
    OPS(9); push(c, r[14]); r[14] = r[5]; push(c, r[13]); r[13] = r[4]; push(c, r[12]); SETT(r[14] == r[13]); push(c, c->pr); r[12] = r[6];
    if (!GETT) {
        g_nodes++;
        OPS(6); r[2] = ld32(r[12]) + 1; st32(c, r[12], r[2]); r[4] = ld32(r[13] + 44); SETT(r[4] == 0);
        if (r[4]) {
            OPS(3); r[6] = r[12]; c->pr = 0x8C05669Cu; r[5] = r[14]; tree_call(c, pc);
            OPS(3); r[4] = r[0]; SETT(r[4] == r[14]);
        }
        else SETT(0);                               /* (not the wanted one: on to the sibling) */
        if (!GETT) {
            OPS(3); r[4] = ld32(r[13] + 48); SETT(r[4] == 0);
            if (r[4]) {
                OPS(3); r[6] = r[12]; c->pr = 0x8C0566AEu; r[5] = r[14]; tree_call(c, pc);
                OPS(3); r[4] = r[0]; SETT(r[4] == r[14]);
                if (GETT) goto got;
            }
            OPS(1); r[0] = 0;
            goto out;
        }
    }
got:
    OPS(2); r[0] = r[14];
out:
    OPS(5); c->pr = pop(c); r[12] = pop(c); r[13] = pop(c); r[14] = pop(c);
    g_deep--;
    *pc = c->pr;
}
static void tree_model(Sh4 *c, u32 *pc, u32 to) { g_until = to; g_deep = g_deepest = g_nodes = 0; tree_call(c, pc); }
static s32 tree_fn(Sh4 *c, s32 left, u32 *pc) { const s32 n = rt_tree(c, left); if (n) *pc = c->pr; return n; }

static void case_tree(void) {
    enum { NMAX = 300 };
    static u32 nd[NMAX], ch[NMAX], sb[NMAX], slot[512];
    int odd = one_in(4) ? 1 + (int)below(8) : 0;
    const int line = one_in(6);                             /* one long line, about as deep as rt_tree goes */
    const u32 n = line ? 28 + below(6) : 1 + below(one_in(3) ? NMAX : 30), chain = one_in(3) ? 6 : 0;
    const u32 mr = mirror(), so = 0xF000u + 4 * below(0x80), co = one_in(2) ? so : so + 4 * below(60);
    for (u32 i = 0; i < 512; i++) slot[i] = i;
    for (u32 i = 0; i < n; i++) {
        const u32 k = i + below(512 - i), t = slot[k];
        slot[k] = slot[i]; slot[i] = t;
        nd[i] = mr | (A0 + 64 * t);
        ch[i] = sb[i] = 0;
    }
    const int ramend = odd != 8 && one_in(4);
    if (ramend) nd[below(n)] = mr | (RAM_SIZE - 52u);
    if (odd == 8) nd[below(n)] = mr | (RAM_SIZE - 48u);
    for (u32 i = 1; i < n; i++) {
        u32 p = line || (chain && !one_in(chain)) ? i - 1 : below(i);
        int s = (int)below(2);
        while ((s ? sb : ch)[p]) { p = (s ? sb : ch)[p]; s = (int)below(2); }
        (s ? sb : ch)[p] = i;
    }
    if (odd == 2) { nd[below(n)] ^= one_in(2) ? 0x80000000u : 0x20000000u; if (n == 1) odd = 0; }    /* (alone it may) */
    if (odd == 3) nd[below(n)] = mr | ((co - 64u * (1 + below(4))) & ~3u);
    for (u32 i = 0; i < n; i++)
        for (u32 o = 0; o < 44; o += 4) put32(nd[i] + o, rnd());
    for (u32 i = 0; i < n; i++) {
        put32(nd[i] + 44, ch[i] ? nd[ch[i]] : 0);
        if ((nd[i] & 0xFFFFFFu) + 52 <= RAM_SIZE) put32(nd[i] + 48, sb[i] ? nd[sb[i]] : 0);
    }
    Sh4 c;
    rand_cpu(&c);
    c.r[15] = mr | so; c.r[6] = mr | co; c.r[4] = nd[0];
    const u32 k = below(10);
    c.r[5] = odd == 1 ? 0 : odd == 2 || odd == 3 || odd >= 7 || k > 4 ? 0x8C200000u + 4 * below(9999) : k == 4 ? nd[0] : nd[below(n)];
    if (odd == 7) {                                         /* a circle: a last one goes back to the first */
        u32 p = below(n);
        while (ch[p] || sb[p]) p = ch[p] ? ch[p] : sb[p];
        put32(nd[p] + (one_in(2) ? 44 : 48), nd[0]);
    }
    if (odd == 6) { if (one_in(2)) c.r[15] += 2; else c.r[6] += 1 + below(3); }
    detector(&c, 0x8C056678u, 4, 64);
    /* what the whole search takes */
    int expect = 0;
    u32 full = 0, wl = ~0u;
    c.slice_left = 0x3FFFFFFF;
    if (!odd || odd == 4 || odd == 5) {
        img_take(&g_model, M_RAM, 0);
        Sh4 t = c; u32 pc = 0;
        g_count = 0;
        tree_model(&t, &pc, 0x3FFFFFFFu);
        full = g_count;
        img_put(&g_model, M_RAM, 0);
        const u32 low = (u32)g_nodes * 30u >= 6u ? (u32)g_nodes * 30u - 6u : 0;
        c.slice_left = one_in(4) ? (s32)below(full + 1) : long_slice(full);
        const u32 left = (u32)c.slice_left;
        expect = g_deepest > (int)RT_TREE_DEPTH ? 0 : left < full ? 0 : left >= low ? 1 : -1;
        if (odd == 4) wl = (so - 1 - below(16 * (u32)g_deepest)) >> 5;
        if (odd == 5) wl = co >> 5;
        if (odd) expect = 0;
        else {
            g_cell[C_T30] += g_deepest == 30; g_cell[C_TDEEP] += g_deepest > 30;
            g_cell[C_TEXACT] += left == full && expect == 1;
            if (expect == 1) {
                g_cell[t.r[0] ? C_TFOUND : C_TNONE]++; g_cell[C_TROOT] += c.r[5] == c.r[4]; g_cell[C_TEND] += ramend && !t.r[0];
            }
        }
    }
    if (odd) g_cell[C_TODD]++;
    if (wl != ~0u) g_code_line[wl] = (u8)(1u << below(8));
    run_case("tree", tree_fn, tree_model, &c, 0x8C056678u, expect, M_RAM);
    if (wl != ~0u) g_code_line[wl] = 0;
}

/* ==== 0x8C089738 ==== */
static void path_model(Sh4 *c, u32 *pc, u32 to) {
    u32 *const r = c->r, *const fr = c->fr;
    while (g_count < to) switch (*pc) {
    case 0x8C089738u:
        OPS(16);
        push(c, r[14]); push(c, r[13]); push(c, r[12]); push(c, r[11]); push(c, r[8]);
        push(c, fr[15]); push(c, fr[14]); push(c, fr[12]); push(c, c->pr);
        r[15] -= 56; r[12] = r[4]; r[0] = ld8u(r[12]); SETT(r[0] == 0); r[14] = r[5];
        if (GETT) {
            OPS(5); r[0] = 16; fr[3] = 0; fr[4] = ld32(r[0] + r[14]); SETT(F(3) > F(4));
            if (GETT) { *pc = 0x8C089772u; break; }
            OPS(4); r[0] = 4; fr[2] = ld32(r[0] + r[12]); SETT(F(4) > F(2));
            *pc = GETT ? 0x8C089772u : 0x8C089786u;
        } else {
            OPS(2); SETT(r[0] == 1);
            if (GETT) *pc = 0x8C089776u; else { OPS(2); *pc = 0x8C089786u; }
        }
        break;
    case 0x8C089776u:
        OPS(6); r[0] = 4; r[3] = 0x8C0566C4u; fr[5] = ld32(r[0] + r[12]); r[0] = 16; c->pr = 0x8C089782u; fr[4] = ld32(r[0] + r[14]);
        OPS(8); push(c, fr[15]); fr[15] = fr[5]; fr[3] = 0; SETT(F(3) == F(15)); push(c, fr[14]); push(c, c->pr); fr[14] = fr[4];
        if (GETT) { *pc = 0; return; }              /* a length of 0: not answered */
        OPS(4); r[2] = 0x8C10D0D8u; fr[4] = fr[14]; c->pr = 0x8C0566E0u; fr[4] = canon(F(4) / F(15));
        OPS(5); push(c, c->pr); r[15] -= 4; r[3] = 0x8C10E698u; c->pr = 0x8C10D0E2u;
        OPS(14); r[15] -= 8; r[3] = r[15] + 4; st32(c, r[3], fr[4]); r[3] = 0x7F800000u; r[2] = 0x4F800000u; r[6] = 0x80000000u;
        st32(c, r[15], fr[4]); r[5] = ld32(r[15]); r[4] = r[5]; r[5] &= r[3]; SETT((s32)r[5] >= (s32)r[2]); r[4] &= r[6];
        if (GETT || !(F(4) < 2147483648.0f && F(4) > -2147483648.0f)) { *pc = 0; return; }     /* too large */
        OPS(5); c->fpul = (u32)(s32)F(4); r[0] = c->fpul; fr[3] = f2u((f32)(s32)c->fpul); st32(c, r[15], fr[3]);
        OPS(9); r[3] = ld32(r[15]); r[2] = r[15] + 4; r[3] |= r[4]; st32(c, r[15], r[3]); r[3] = ld32(r[2]); SETT(!(r[3] & r[6]));
        fr[4] = ld32(r[15]);
        if (!GETT) {
            OPS(4); r[0] = 4; fr[3] = ld32(r[0] + r[15]); SETT(F(3) == F(4));
            if (!GETT) { OPS(4); r[3] = 0x8C160168u; fr[2] = fr[4]; fr[4] = ld32(r[3]); fr[4] = canon(F(4) + F(2)); }
        }
        OPS(3); fr[0] = fr[4]; r[15] += 8;
        OPS(12); r[3] = r[15]; r[4] = 0x7F800000u; st32(c, r[15], fr[0]); r[2] = ld32(r[3]) & r[4]; SETT(r[2] == r[4]);
        fr[0] = ld32(r[15]); r[15] += 4; c->pr = pop(c);
        OPS(4); fr[0] = canon(F(0) * F(15)); fr[3] = fr[0]; fr[0] = fr[14]; fr[0] = canon(F(0) - F(3));
        OPS(4); c->pr = pop(c); fr[14] = pop(c); fr[15] = pop(c);
        *pc = c->pr;
        break;
    case 0x8C089782u:
        OPS(2); r[0] = 16; st32(c, r[0] + r[14], fr[0]);
        /* fall through */
    case 0x8C089786u:
        OPS(8); r[0] = ld16s(r[12] + 2); r[6] = 0; r[13] = ld32(r[12] + 8); r[0] &= 0xFFFFu; fr[14] = 0; SETT((s32)r[0] > 0);
        fr[4] = 0x3F800000u;
        *pc = GETT ? 0x8C089796u : 0x8C0897FAu;
        break;
    case 0x8C089796u:
        OPS(6); r[0] = 4; fr[3] = 0; fr[2] = ld32(r[0] + r[13]); SETT(F(2) == F(3)); fr[3] = fr[14];
        if (GETT) { OPS(2); fr[15] = fr[4]; } else { OPS(1); fr[15] = ld32(r[0] + r[13]); }
        OPS(5); fr[3] = canon(F(3) + F(15)); r[0] = 16; fr[2] = ld32(r[0] + r[14]); SETT(F(3) > F(2));
        if (GETT) { *pc = 0x8C0897FAu; break; }
        OPS(7); r[0] = ld16s(r[12] + 2); fr[14] = canon(F(14) + F(15)); r[6]++; r[0] &= 0xFFFFu; SETT((s32)r[6] >= (s32)r[0]); r[13] += 20;
        if (GETT) *pc = 0x8C0897FAu; else { *pc = 0x8C089796u; idle_check(c, 0x8C089796u, 0x8C0897F6u); }
        break;
    default: return;
    }
}
static int g_parts;
static s32 path_fn(Sh4 *c, s32 left, u32 *pc) {     /* as gn_path puts them together, the first g_parts of them */
    s32 n = rt_path_in(c, left, pc), k;
    if (!n) return 0;
    if (g_parts > 1 && *pc == RT_PATH_WRAP) { k = rt_path_wrap(c, left - n, pc); if (!k) return n; n += k; }
    if (g_parts > 2 && (*pc == RT_PATH_SETUP || *pc == RT_PATH_BACK)) n += rt_path_walk(c, left - n, pc);
    return n;
}
static s32 walk_fn(Sh4 *c, s32 left, u32 *pc) { return rt_path_walk(c, left, pc); }

static void case_path(void) {
    const int odd = one_in(5) ? 1 + (int)below(6) : 0, hard = one_in(5), direct = one_in(4);
    const u32 count = one_in(12) ? 0 : 1 + below(one_in(3) ? 120 : 12), kind = one_in(8) ? 2 + below(254) : below(2);
    u32 seg = A0 + 0x1000 + 4 * below(64), p = A0 + 4 * below(128), x = A0 + 0x800 + 4 * below(64);
    if (one_in(9)) seg = RAM_SIZE - 64u - 20u * count;      /* (the last segment 64 bytes before the end) */
    if (one_in(9)) x = seg - 20u + 4 * below(16);           /* the state inside the segments */
    if (one_in(9)) x = p - 20u + 4 * below(12);             /* or the path */
    if (x < A0) x = A0;
    if (x > RAM_SIZE - 64u) x = RAM_SIZE - 64u;
    double tot = 0;
    for (u32 i = 0; i < count; i++) {
        f32 L = one_in(9) ? 0.0f : one_in(3) ? (f32)(1 + below(30)) : 0.5f + 20.0f * (f32)below(1000) / 1000.0f;
        u32 v = f2u(L);
        if (hard && one_in(6)) v = one_in(2) ? f2u(-L) : rand_odd(1 + below(4));
        for (u32 o = 0; o < 20; o += 4) put32(seg + 20 * i + o, o == 4 ? v : rnd());
        tot += L == 0.0f ? 1.0f : L;
    }
    u32 mp = mirror() & 0x9FFFFFFFu, mx = mirror() & 0x9FFFFFFFu, ms = mirror() & 0x9FFFFFFFu;
    f32 len = one_in(6) ? (f32)(1 + below(500)) : (f32)tot, dist = (f32)(tot * (double)below(1200) / 1000.0);
    if (one_in(4)) {                                        /* exactly the end of a segment */
        f32 s = 0;
        for (u32 i = below(count + 1); i--;) { const f32 L = u2f(ld32(seg + 20 * i + 4)); s += L == 0.0f ? 1.0f : L; }
        dist = s;
    }
    if (one_in(8)) dist = -dist;
    u32 ld = f2u(len), dd = f2u(dist);
    if (kind == 1) {
        if (one_in(3)) dd = f2u(len * (f32)((s32)below(9) - 4));    /* a whole quotient */
        else if (one_in(3)) dd = f2u(rand_m(2000.0f));
        if (one_in(24)) ld = one_in(2) ? 0x80000000u : 0;
        if (one_in(24)) dd = f2u(len * 1.5e9f);
    }
    if (hard && one_in(5)) dd = rand_odd(1 + below(4));
    if (hard && one_in(9)) ld = rand_odd(1 + below(4));
    put32(p, rnd()); *at(p) = (u8)kind; put16(p + 2, count); put32(p + 4, ld); put32(p + 8, mp | seg);
    for (u32 o = 0; o < 20; o += 4)
        if (x + o - p >= 12 && x + o - seg >= 20 * count) put32(x + o, rnd());
    put32(x + 16, dd);
    if (x + 16 - p < 12) { *at(p) = (u8)kind; put16(p + 2, count); put32(p + 8, mp | seg); }     /* the path as it was, but its length */
    Sh4 c;
    rand_cpu(&c);
    u32 so = 0xF400u + 4 * below(0x80), wl = ~0u;
    c.r[15] = ms | so; c.r[4] = mp | p; c.r[5] = mx | x;
    u32 pc = 0x8C089738u;
    g_parts = 1 + (int)below(3);
    if (one_in(2)) g_parts = 3;
    if (direct) {
        c.r[12] = c.r[4]; c.r[14] = c.r[5];
        pc = one_in(2) ? 0x8C089782u : 0x8C089786u;
        c.fr[0] = dd;
    }
    detector(&c, 0x8C089796u, 6, 1);
    const int goes = direct && c.idle_target == 0x8C089796u && c.idle_stores == c.mem_stores + (pc == 0x8C089782u);
    int no = 0;                                             /* 1: it must decline at once; 2: the walk must */
    switch (odd) {
    case 1: *(one_in(2) ? &c.r[direct ? 12 : 4] : &c.r[direct ? 14 : 5]) ^= one_in(2) ? 0x20000000u : 0x08000000u; no = 1; break;
    case 2: put32(p + 8, (one_in(2) ? 0x04000000u : 0xAC000000u) | seg); no = 2; break;
    case 3: if (!direct) { wl = (so - 1 - below(36)) >> 5; no = 1; } break;
    case 4: c.r[15] = direct || one_in(2) ? 0xAC000000u | so : c.r[15] + 1 + below(3); no = 1; break;
    case 5: c.fpscr |= one_in(2) ? FPSCR_PR : FPSCR_SZ; no = 1; break;
    }
    c.slice_left = 0x3FFFFFFF;
    if (one_in(3)) c.slice_left = (s32)below(one_in(2) ? 140 : 140 + 19 * count);
    const u32 cut = (u32)c.slice_left < 0x3FFFFFFFu;
    if (wl != ~0u) g_code_line[wl] = (u8)(1u << below(8));
    const int expect = no == 1 || (no && direct) ? 0 : cut ? -1 : goes ? 0 : direct ? -1 : 1;
    const s32 n = run_case("path", direct ? walk_fn : path_fn, path_model, &c, pc, expect, M_RAM);
    if (wl != ~0u) g_code_line[wl] = 0;
    if (!n) return;
    if (direct || no) return;
    /* it must have gone all the way, but for the three things it leaves */
    const int over = x + 19 - p < 15 || x + 19 - seg < 3 + (count ? 20 * count : 4);     /* the state's word in what the loop reads */
    const int end = g_pc_after == 0x8C0897FAu || g_pc_after == 0x8C089772u || (kind == 1 && g_pc_after == 0x8C089776u);
    if (!cut && !hard && g_parts == 3 && !over && !end) bad("stopped at %08X", (unsigned)g_pc_after);
    g_cell[kind == 0 ? C_POPEN : kind == 1 ? C_PCLOSED : C_POTHER]++;
    g_cell[C_PGIVEUP] += g_pc_after == 0x8C089772u;
    if (g_pc_after == 0x8C0897FAu) {
        g_cell[C_PEMPTY] += !count;
        g_cell[C_PODDF] += hard;
        g_cell[C_PCUT] += cut;
        g_cell[C_PZERO] += (u32)n > 0 && ((u32)n % 19u) != 0;
        if (kind == 1) { g_cell[C_PBELOW] += (s32)dd < 0; g_cell[C_PWHOLE] += u2f(dd) == len * (f32)(s32)(u2f(dd) / len); }
    }
    g_cell[C_PTHROUGH] += count && g_pc_after == 0x8C0897FAu && kind > 1;
}

/* ==== 0x8C09133E ==== */
static int g_last_axis;
static void far_model(Sh4 *c, u32 *pc, u32 to) {
    u32 *const r = c->r, *const fr = c->fr;
    while (g_count < to && *pc == 0x8C09133Eu) {
        OPS(4); r[0] = r[4] = ld16s(r[12] + 2); SETT((s32)r[4] >= 0);
        if (GETT) { OPS(2); goto step; }
        OPS(3); r[2] = 1; SETT(!(r[4] & r[2]));
        if (!GETT) { OPS(2); goto step; }
        OPS(23); r[11] = ld32(r[12] + 8); r[3] = 0x8C79A30Cu; r[2] = ld16s(r[11]); r[1] = 0x7FFFu; r[10] = ld32(r[3]);
        r[2] = (r[2] & 0xFFFFu) & r[1]; r[10] = ld32(r[10] + 4); r[0] = r[2]; r[2] = ((r[2] << 2) + r[0]) << 2; r[10] += r[2];
        r[2] = 2; r[4] &= r[2]; st32(c, r[15], r[4]);
        r[0] = r[3] = ld16s(r[10] + 2); SETT(!(r[8] & r[3])); r[4] = r[0];
        if (!GETT) { OPS(3); r[0] = 4; fr[12] = ld32(r[0] + r[10]); }
        else {
            OPS(3); r[2] = 2; SETT(!(r[4] & r[2]));
            if (!GETT) { *pc = 0; return; }             /* it comes in at once: not answered */
            OPS(2); r[0] = 0x8C0913ECu; fr[12] = 0x481C4000u;
        }
        OPS(3); r[3] = 4; SETT(!(r[4] & r[3]));
        if (!GETT) { OPS(4); r[2] = 0x8C1C0E18u; r[1] = ld32(r[2]); SETT(r[1] == 0); if (GETT) { *pc = 0; return; } }
        OPS(3); r[3] = ld32(r[15]); SETT(r[3] == 0);
        if (!GETT) { OPS(6); r[4] = ld32(r[12] + 12) + 12; } else { OPS(7); r[4] = r[11] + 8; }
        fr[4] = fr[14]; fr[5] = fr[13]; fr[6] = fr[15]; fr[7] = fr[12];
        OPS(2); c->pr = 0x8C091410u;
        OPS(8); fr[8] = ld32(r[4]); r[4] += 4; fr[4] = canon(F(4) - F(8)); fr[9] = ld32(r[4]); r[4] += 4; fr[3] = fr[4];
        fr[4] = canon(F(4) * F(3)); SETT(F(4) > F(7)); fr[10] = ld32(r[4]);
        g_last_axis = 0;
        if (!GETT) {
            OPS(5); fr[5] = canon(F(5) - F(9)); fr[0] = fr[5]; fr[4] = canon(F(0) * F(5) + F(4)); SETT(F(4) > F(7));
            g_last_axis = 1;
            if (!GETT) {
                OPS(5); fr[6] = canon(F(6) - F(10)); fr[0] = fr[6]; fr[4] = canon(F(0) * F(6) + F(4)); SETT(F(4) > F(7));
                g_last_axis = 2;
                if (!GETT) { *pc = 0; return; }         /* near */
            }
        }
        OPS(6); r[0] = r[4] = 0; SETT(1);
    step:
        OPS(4); r[9]--; r[12] += 16; SETT((s32)r[9] >= 0);
        if (!GETT) { *pc = 0x8C0914C6u; return; }
        OPS(2); idle_check(c, 0x8C09133Eu, 0x8C0914C2u);
    }
}
static s32 far_fn(Sh4 *c, s32 left, u32 *pc) { return rt_far(c, left, pc); }

static f32 g_ref[3];                    /* the reference point, in whole numbers */
/* a squared range whose root is a multiple of 15 */
static u32 rand_range(void) { const f32 k = (f32)(15u * (1 + below(120))); return f2u(k * k); }
/* a position about the reference point for a squared range: too far by one difference or another; one in `nearly` as it
 * comes (it may be near); one in 8 of those exactly on the edge, where the sum is the range */
static void rand_pos(u32 a, u32 range, u32 nearly) {
    static const f32 k_at[] = {0.0f, 0.3f, 0.57f, 0.58f, 0.9f, 1.0f, 1.01f, 1.5f, 8.0f};
    static const u8 k_edge[3][3] = {{15, 0, 0}, {9, 12, 0}, {5, 10, 10}};   /* each a root of 15, for any order of the axes */
    const f32 rad = (f32)sqrt((double)u2f(range));
    f32 d[3];
    for (;;) {
        const int asis = one_in(nearly), edge = asis && one_in(8);
        const u32 e = below((u32)rad % 15u ? 6 : 9);        /* (400 and 410 are multiples of 5 only: not the last three) */
        for (u32 i = 0; i < 3; i++)
            d[i] = (edge ? (f32)((u32)rad * k_edge[e / 3][(i + e) % 3] / 15u) : rad * k_at[below(9)] * (one_in(2) ? 1.0f : 1.0f + rand_m(0.01f))) *
                   (one_in(2) ? -1.0f : 1.0f);
        const double sum = (double)d[0] * d[0] + (double)d[1] * d[1] + (double)d[2] * d[2];
        if (sum > (double)rad * rad || asis) break;
    }
    for (u32 i = 0; i < 3; i++) putf(a + 4 * i, g_ref[i] - d[i]);
}

static void case_far(void) {
    static const u32 k_row_fl[] = {1, 1, 1, 1, 5, 5, 0, 0, 4, 2, 6, 3, 7, 0x8001u, 0x7FF9u, 0x10u};
    const int odd = one_in(6) ? 1 + (int)below(7) : 0;
    const u32 n = 1 + below(one_in(4) ? 64 : 14), ramend = one_in(6), quiet = 1 + below(5), nearly = one_in(3) ? 3 : 40;
    u32 list = A0 + 4 * below(64);
    const u32 rec = A0 + 0x1000 + 2 * below(32), sav = A0 + 0x2000 + 2 * below(32);   /* the records, the saved positions */
    const u32 tab = A0 + 0x3000 + 4 * below(32), obj = A0 + 0x3800 + 4 * below(32);     /* the object table and its owner */
    if (ramend) list = RAM_SIZE - 64u - 16u * (n - 1);
    const u32 m0 = mirror() & 0x9FFFFFFFu, m1 = mirror() & 0x9FFFFFFFu;
    for (u32 i = 0; i < 3; i++) g_ref[i] = (f32)((s32)below(6000) - 3000);
    const u32 mix = one_in(8) ? rnd() | 1u : 1u;
    for (u32 k = 0; k < 16; k++) {
        put32(tab + 20 * k, rnd()); put16(tab + 20 * k + 2, k_row_fl[k]); put32(tab + 20 * k + 4, rand_range());
        for (u32 o = 8; o < 20; o += 4) put32(tab + 20 * k + o, rnd());
    }
    put32(obj, rnd()); put32(obj + 4, m1 | tab);
    put32(0x8C79A30Cu, m0 | obj);
    put32(0x8C1C0E18u, one_in(4) ? 0 : 1 + below(9));
    for (u32 i = 0; i < n; i++) {
        const u32 e = list + 16 * i, tested = !one_in(quiet), saved = one_in(4);
        u32 fl = tested ? 0x8000u | (rnd() & 0x7FFCu) | (saved ? 2u : 0) : one_in(2) ? 0x8001u | (rnd() & 0x7FFEu) : rnd() & 0x7FFFu;
        const u32 kind = one_in(6) ? below(16) : below(9), row = tab + 20 * kind;
        put16(e, rnd()); put16(e + 2, fl); put32(e + 4, rnd()); put32(e + 8, (one_in(4) ? m0 : m1) | (rec + 32 * i));
        put32(e + 12, (one_in(4) ? m0 : m1) | (sav + 32 * i));
        for (u32 o = 0; o < 32; o += 4) { put32(rec + 32 * i + o, rnd()); put32(sav + 32 * i + o, rnd()); }
        put16(rec + 32 * i, kind | (one_in(4) ? 0x8000u : 0));
        const u32 range = ld16s(row + 2) & mix ? ld32(row + 4) : 0x481C4000u;
        rand_pos(saved ? sav + 32 * i + 12 : rec + 32 * i + 8, range, nearly);
        if (one_in(60)) put32((saved ? sav + 32 * i + 12 : rec + 32 * i + 8) + 4 * below(3), rand_odd(1 + below(4)));
    }
    Sh4 c;
    rand_cpu(&c);
    const u32 so = 0xF000u + 4 * below(0x100);
    c.r[15] = m0 | so; c.r[12] = m1 | list; c.r[9] = n - 1; c.r[8] = mix;
    for (u32 i = 0; i < 3; i++) c.fr[i == 0 ? 14 : i == 1 ? 13 : 15] = f2u(g_ref[i]);
    int ahead = detector(&c, 0x8C09133Eu, 12, 16);
    u32 wl = ~0u;
    int stop_at = -1;                                       /* the entry whose pointer leads nowhere */
    if (odd == 1) {                                         /* (on a word that is read once for all entries) */
        c.r[15] = one_in(4) ? m0 | (one_in(2) ? 0x1C0E18u : 0x79A30Cu) : c.r[15] + 1 + below(3);
        g_cell[C_FONWORD] += !(c.r[15] & 3u);
    }
    if (odd == 2) wl = so >> 5;
    if (odd == 3) c.r[9] = 0x80000000u | rnd();
    if (odd == 4) put32(0x8C79A30Cu, 0xAC000000u | obj);
    if (odd == 5) c.r[12] ^= 0x20000000u;
    if (odd == 6) { stop_at = (int)below(n); put32(list + 16 * (u32)stop_at + (one_in(2) ? 8 : 12), 0xA5000000u + 4 * below(99)); }
    if (odd == 7) { if (ramend) c.r[12] += 8; else c.r[15] = 0xAC000000u | so; }
    const int no = odd && odd != 6;
    const u32 rounds = no || odd ? 1 : 1 + below(4);
    for (u32 round = 0; round < rounds; round++) {
        if (round) {                                        /* the same list once more, after one change (or none) */
            const u32 i = below(n), e = list + 16 * i, fl = ld16s(e + 2), what = below(6);
            const u32 at_ = (fl & 2u ? ld32(e + 12) + 12 : ld32(e + 8) + 8) + 4 * below(3);
            if (what == 0) g_cell[C_FSAME]++;
            else if (what == 1) { putf(at_, u2f(ld32(at_)) + (one_in(2) ? 1.0f : -1.0f)); g_cell[C_FMOVE1]++; }
            else if (what == 2) { put32(tab + 20 * below(9) + 4, rand_range()); g_cell[C_FRANGE]++; }
            else if (what == 3) {
                const u32 k = 13 + below(3);
                c.fr[k] = f2u(u2f(c.fr[k]) + (one_in(2) ? 2500.0f : -900.0f));
                g_cell[C_FJUMP]++;
            } else if (what == 4) {
                put16(e + 2, 0x8000u | (fl & 2u) | (rnd() & 0x7FFCu));
                put32(e + 8, m1 | (rec + 32 * below(n)));
                put32(e + 12, m0 | (sav + 32 * below(n)));
                g_cell[C_FREUSE]++;
            }
            else { put32(0x8C1C0E18u, ld32(0x8C1C0E18u) ? 0 : 1); g_cell[C_FWORD]++; }
            ahead = detector(&c, 0x8C09133Eu, 12, 16);
        }
        /* the first entry on its own */
        img_take(&g_model, M_RAM, 0);
        Sh4 t = c; u32 pc = 0x8C09133Eu;
        g_count = 0;
        int first = 0;
        if (!no) { far_model(&t, &pc, 1); first = pc != 0 && !t.stop; }
        img_put(&g_model, M_RAM, 0);
        c.slice_left = one_in(3) ? 60 + (s32)below(600) : 0x3FFFFFFF;
        const int expect = no || !first || ahead || stop_at == 0 || c.slice_left < RT_FAR_MAX ? 0 : 1;
        if (wl != ~0u) g_code_line[wl] = (u8)(1u << below(8));
        const s32 k = run_case("far", far_fn, far_model, &c, 0x8C09133Eu, stop_at == 0 ? -1 : expect, M_RAM);
        if (wl != ~0u) g_code_line[wl] = 0;
        if (!k) continue;
        /* does it stop because it has to? */
        t = c; pc = 0x8C09133Eu; g_count = 0;
        img_put(&g_model, M_RAM, 0);
        g_last_axis = -1;
        far_model(&t, &pc, (u32)k);
        const u32 end = pc == 0x8C0914C6u;
        const u32 done = (t.r[12] - c.r[12]) / 16;
        const int axis = g_last_axis;
        if (!end && c.slice_left - k >= RT_FAR_MAX && !(stop_at >= 0 && (u32)stop_at == done)) {
            far_model(&t, &pc, g_count + 1);
            if (pc) bad("stopped after %u of %u entries for no reason", (unsigned)done, (unsigned)n);
            g_cell[C_FNEAR]++;
            g_cell[C_FEDGE] += g_last_axis == 2 && t.fr[4] == t.fr[7];
        }
        if (axis >= 0) {                                    /* the last entry tested */
            g_cell[axis == 0 ? C_FX : axis == 1 ? C_FY : C_FZ]++;
            g_cell[C_FSAVED] += t.r[3] == 2;
            g_cell[C_FDEF] += t.fr[12] == 0x481C4000u;
            g_cell[C_FVIS] += t.r[2] == 0x8C1C0E18u;
            g_cell[C_FTAIL] += end && t.r[0] == 0;
            g_cell[C_FSNAPOLD] += !t.idle_valid && memcmp(t.idle_snap, c.idle_snap, sizeof t.idle_snap) != 0;
        }
        g_cell[C_FEND] += end;
        g_cell[C_FSNAP] += t.idle_valid && memcmp(t.idle_snap, c.idle_snap, sizeof t.idle_snap) != 0;
        g_cell[C_FGOES] += done > 1 && c.idle_target == 0x8C09133Eu && c.idle_stores == c.mem_stores &&
                           t.idle_passes > c.idle_passes && !t.idle_valid == !c.idle_valid;
        g_cell[C_FRAMEND] += ramend && end;
        g_cell[C_FCUT] += !end && c.slice_left - k < RT_FAR_MAX;
    }
}

/* ==== 0x8C09190C, 0x8C091928 ==== */
static void range_model(Sh4 *c, u32 *pc, u32 to) {
    u32 *const r = c->r, *const fr = c->fr;
    (void)to;
    if (*pc == 0x8C09190Cu) {
        OPS(6); push(c, r[14]); r[14] = r[4]; r[3] = ld32(r[14] + 28); SETT(r[3] == 0); r[4] = r[14];
        if (GETT) { OPS(2); r[0] = 0x8C091A04u; fr[4] = 0x48242900u; }
        else { OPS(4); r[3] = ld32(r[14] + 28); r[0] = 12; fr[4] = ld32(r[0] + r[3]); }
        OPS(2); r[14] = pop(c);
    }
    OPS(13); push(c, r[14]); push(c, r[13]); push(c, fr[15]); push(c, fr[14]); push(c, fr[13]); push(c, fr[12]); push(c, c->pr); r[15] -= 4;
    r[14] = r[4]; r[4] = ld32(r[14] + 28); SETT(r[4] == 0); fr[12] = fr[4];
    if (!GETT) { OPS(3); r[0] = ld16s(r[4] + 2); SETT(!(r[0] & 8u)); if (!GETT) { *pc = 0; return; } }
    OPS(3); fr[3] = 0; SETT(F(12) == F(3));
    if (GETT) { *pc = 0; return; }
    OPS(12); r[4] = ld32(r[14] + 32); r[2] = 0x8C18B72Cu; fr[14] = ld32(r[4] + 32); fr[13] = ld32(r[4] + 36); r[0] = 40; r[3] = ld32(r[2]);
    fr[15] = ld32(r[4] + 40); SETT(r[3] == 0); st32(c, r[15], r[3]);
    if (GETT) { *pc = 0; return; }
    OPS(7); r[4] = ld32(r[15]); fr[4] = fr[14]; fr[5] = fr[13]; fr[7] = fr[12]; fr[6] = fr[15]; c->pr = 0x8C091974u; r[4] += 32;
    OPS(8); fr[8] = ld32(r[4]); r[4] += 4; fr[4] = canon(F(4) - F(8)); fr[9] = ld32(r[4]); r[4] += 4; fr[3] = fr[4];
    fr[4] = canon(F(4) * F(3)); SETT(F(4) > F(7)); fr[10] = ld32(r[4]);
    g_last_axis = 0;
    if (!GETT) {
        OPS(5); fr[5] = canon(F(5) - F(9)); fr[0] = fr[5]; fr[4] = canon(F(0) * F(5) + F(4)); SETT(F(4) > F(7));
        g_last_axis = 1;
        if (!GETT) {
            OPS(5); fr[6] = canon(F(6) - F(10)); fr[0] = fr[6]; fr[4] = canon(F(0) * F(6) + F(4)); SETT(F(4) > F(7));
            g_last_axis = GETT ? 2 : 3;
        }
    }
    if (GETT) { OPS(3); r[0] = 0; } else { OPS(2); r[0] = 1; }
    OPS(2); SETT(r[0] == 0);
    if (GETT) { *pc = 0x8C091978u; return; }
    OPS(2); r[0] = 0;
    OPS(9); r[15] += 4; c->pr = pop(c); fr[12] = pop(c); fr[13] = pop(c); fr[14] = pop(c); fr[15] = pop(c); r[13] = pop(c); r[14] = pop(c);
    *pc = c->pr;
}
static s32 range_fn(Sh4 *c, s32 left, u32 *pc) { return rt_range(c, left, pc, 1); }
static s32 range_in_fn(Sh4 *c, s32 left, u32 *pc) { return rt_range(c, left, pc, 0); }

static void case_range(void) {
    int odd = one_in(3) ? 1 + (int)below(10) : 0;
    const int outer = (int)below(2), entry = !one_in(4);
    const u32 task = A0 + 4 * below(64), ent = A0 + 0x400 + 4 * below(64), pos = one_in(9) ? RAM_SIZE - 64u : A0 + 0x800 + 4 * below(64);
    const u32 pt = one_in(9) ? RAM_SIZE - 64u - 128u * (pos == RAM_SIZE - 64u) : A0 + 0xC00 + 4 * below(64), M = 0x8C000000u;
    for (u32 o = 0; o < 64; o += 4) { put32(task + o, rnd()); put32(ent + o, rnd()); put32(pos + o, rnd()); put32(pt + o, rnd()); }
    u32 range = rand_range();
    for (u32 i = 0; i < 3; i++) g_ref[i] = (f32)((s32)below(6000) - 3000);
    put32(task + 28, entry ? M | ent : 0); put32(task + 32, M | pos); put32(0x8C18B72Cu, M | pt);
    put16(ent + 2, rnd() & 0xFFF7u);
    Sh4 c;
    rand_cpu(&c);
    const u32 so = 0xF000u + 4 * below(0x100);
    u32 wl = ~0u;
    if (odd == 1 && !entry) odd = 0;
    if (odd == 1) put16(ent + 2, rnd() | 8u);
    if (odd == 2) range = rand_odd(1 + below(2)) & (outer && !entry ? 0 : ~0u);
    if (odd == 2 && outer && !entry) odd = 0, range = f2u(2000.0f);
    if (odd == 3) put32(0x8C18B72Cu, one_in(2) ? 0 : 0x0C000000u | pt);
    if (odd == 4) put32(task + 32, one_in(2) ? 0x0C000000u | pos : (M | pos) + 1 + below(3));
    if (odd == 5 && entry) put32(task + 28, one_in(2) ? 0x0C000000u | ent : 0x8C00EC00u);
    if (odd == 5 && !entry) odd = 0;
    c.r[4] = M | task; c.r[15] = M | so;
    if (odd == 6) c.r[4] = one_in(2) ? 0x0C000000u | task : 0x04000000u;
    if (odd == 7) c.r[15] = one_in(2) ? c.r[15] + 1 + below(3) : 0x0C000000u | so;
    if (odd == 8) wl = (so - 1 - below(32)) >> 5;
    if (odd == 9) c.fpscr |= one_in(2) ? FPSCR_PR : FPSCR_SZ;
    if (odd == 10) { put32(0x8C18B72Cu, (M | pt) + 4 * below(16) + 1 + below(3)); }
    put32(ent + 12, range);
    if (!outer) c.fr[4] = range;
    const u32 used = outer && !entry ? 0x48242900u : range;
    if (odd != 2) rand_pos(M | (pos + 32), used, 1);        /* the difference is taken the other way round: the squares are the same */
    if (odd != 2) for (u32 i = 0; i < 3; i++) putf(pt + 32 + 4 * i, g_ref[i]);
    if (one_in(40)) put32((one_in(2) ? pos : pt) + 32 + 4 * below(3), rand_odd(1 + below(4)));
    detector(&c, 0x8C09133Eu, 12, 16);
    c.slice_left = one_in(5) ? (s32)below(83) : 83 + k_more[below(5)];
    if (wl != ~0u) g_code_line[wl] = (u8)(1u << below(8));
    const u32 entered = outer ? 0x8C09190Cu : 0x8C091928u;
    const s32 n = run_case("range", outer ? range_fn : range_in_fn, range_model, &c, entered, odd || c.slice_left < 83 ? 0 : 1, M_RAM);
    if (wl != ~0u) g_code_line[wl] = 0;
    if (odd) { g_cell[C_RODD]++; return; }
    if (!n) return;
    g_cell[C_RNEAR + (g_last_axis + 1) % 4]++;
    g_cell[C_RNOENT] += !entry; g_cell[C_RIN] += !outer;
    /* on the edge: the sum equal to the range */
    if (g_last_axis == 3 || g_last_axis == 0) {
        Sh4 t = c;
        u32 pc = entered;
        img_put(&g_before, M_RAM, 0);
        g_count = 0;
        range_model(&t, &pc, 1);
        g_cell[C_REDGE] += t.fr[4] == t.fr[7];
    }
}

/* ==== 0x8C652480 ==== */
static void words_model(Sh4 *c, u32 *pc, u32 to) {
    u32 *const r = c->r;
    while (g_count < to && *pc == 0x8C652480u) {
        OPS(5); r[0] = ld32(r[5]); r[5] += 4; r[6]--; SETT(r[6] == 0); st32(c, r[4], r[0]); r[4] += 4;
        if (!GETT) idle_check(c, 0x8C652480u, 0x8C652486u); else *pc = 0x8C65248Au;
    }
}
static s32 words_fn(Sh4 *c, s32 left, u32 *pc) {        /* as gn_copy asks */
    u32 m = c->r[6];
    if ((u32)left / 5u < m) m = (u32)left / 5u;
    if (m < 2) return 0;
    const u32 n = rt_words(c, left, m);
    if (n && !c->r[6]) *pc = 0x8C65248Au;
    return (s32)(5u * n);
}
static u32 vmirror(void) {
    static const u32 m[] = {0x04000000u, 0x84000000u, 0xA4000000u, 0xC4000000u, 0x06000000u, 0xA6000000u};
    return m[below(6)];
}

static void case_words(void) {
    const int up = !one_in(3), odd = one_in(4) ? 1 + (int)below(4) : 0;
    const u32 len = one_in(3) ? 2 + below(3000) : 2 + below(40);
    const u32 where = below(3), high = one_in(4) ? VRAM_SIZE : 0;
    u32 vo = where == 0 ? 4 * below(64) : where == 1 ? V1LO + 0x1000u * (1 + below(4)) - 4 * below(40)
                                                      : VRAM_SIZE - 4 * (1 + below(len + len / 2));
    if (where == 1 && one_in(3)) vo = V1LO + 4 * below(0x1000);
    if (where == 2 && vo < V2LO) vo = V2LO;
    u32 ro = one_in(4) ? RAM_SIZE - 4 * (1 + below(len + len / 2)) : A0 + 4 * below(0x1000);
    if (ro < T0 && ro >= A1) ro = T0;
    /* the test's own answer: up to the end of the slice, of RAM, of video memory */
    Sh4 c;
    rand_cpu(&c);
    c.slice_left = one_in(3) ? 10 + (s32)below(5 * len) : 0x3FFFFFFF;
    u32 want = len;
    if (want > (u32)c.slice_left / 5u) want = (u32)c.slice_left / 5u;
    const int cut = want < len;
    if (want > (RAM_SIZE - ro) / 4) want = (RAM_SIZE - ro) / 4;
    if (want > (VRAM_SIZE - vo) / 4) want = (VRAM_SIZE - vo) / 4;
    u32 ra = mirror() | ro, va = vmirror() | high | vo, wl = ~0u;
    int expect = 1;
    if (odd == 1) { *(one_in(2) ? &ra : &va) += 1 + below(3); expect = 0; g_cell[C_WALIGN]++; }
    if (odd == 2) {
        /* the 32-bit addresses, the store queues, another RAM address, a register */
        static const u32 k_out[] = {0x05000000u, 0xA5000000u, 0xE4000000u, 0x8C000000u, 0x10000000u, 0x00200000u};
        const u32 k = below(6);
        va = k_out[k] | (k == 3 ? A0 + 0x4000u + 4 * below(64) : vo & 0x1FFFFCu);
        expect = 0;
        g_cell[C_WOTHER]++;
    }
    c.r[4] = up ? va : ra; c.r[5] = up ? ra : va; c.r[6] = len;
    if (odd == 3 && (!up || want == len)) {
        wl = (ro + 4 * below(want)) >> 5;
        if (!up) {                                          /* (one that is only read is no reason to stop) */
            want = wl << 5 > ro ? ((wl << 5) - ro) / 4 : 0; /* the words before the watched line are copied */
            if (!want) expect = 0;
            g_cell[want ? C_WBEFORE : C_WWATCH]++;
        }
    }
    for (u32 i = 0; i < 24; i++) { put32(ra - (ra & 3u) + 4 * below(len), rnd()); }
    detector(&c, 0x8C652480u, 5, 4);
    memset(g_vram_dirty, 0, sizeof g_vram_dirty);
    if (one_in(4)) g_vram_dirty[vo >> 12] = 1;
    if (wl != ~0u) g_code_line[wl] = (u8)(1u << below(8));
#ifdef ROUTINES_REAL
    if (expect == 0) c.slice_left = 0x3FFFFFFF;
#endif
    const s32 n = run_case("words", words_fn, words_model, &c, 0x8C652480u, expect, M_VRAM);
    if (wl != ~0u) g_code_line[wl] = 0;
    if (!n || !expect) return;
    if ((u32)n != 5 * want) bad("%d words copied, %u lie next to each other", (int)n / 5, (unsigned)want);
    g_cell[up ? C_WUP : C_WDOWN]++;
    g_cell[C_WPAGE] += up && vo >> 12 != (vo + 4 * want - 1) >> 12;
    g_cell[C_WVEND] += vo + 4 * want == VRAM_SIZE && want < len && !cut;
    g_cell[C_WREND] += ro + 4 * want == RAM_SIZE && want < len && !cut;
    g_cell[C_WMIR] += (va & 0xFF000000u) != 0x04000000u;
    g_cell[C_WHIGH] += high != 0;
}

/* ==== 0x8C664A3C ==== */
static void scan_model(Sh4 *c, u32 *pc, u32 to) {
    u32 *const r = c->r;
    while (g_count < to && *pc == 0x8C664A3Cu) {
        OPS(2); SETT(r[5] == r[4]);
        if (GETT) { OPS(3); r[2] = ld16s(r[6]) & r[7]; put16(r[6], r[2]); c->mem_stores++; }
        OPS(4); r[5] += 24; SETT(r[5] >= r[1]); r[6] += 24;
        if (!GETT) idle_check(c, 0x8C664A3Cu, 0x8C664A4Au); else *pc = 0x8C664A4Eu;
        if (c->stop) return;
    }
}
static s32 scan_fn(Sh4 *c, s32 left, u32 *pc) { (void)pc; return (s32)(6u * rt_misses(c, left)); }

static void case_scan(void) {
    const u32 k = 1 + below(one_in(3) ? 4096 : 40), a = 0x8C300000u + 4 * below(0x10000);
    Sh4 c;
    rand_cpu(&c);
    c.r[5] = a; c.r[1] = a + 24 * k - below(24);
    const u32 w = below(5);
    c.r[4] = w < 2 ? a + 24 * below(k) : w == 2 ? a + 1 + below(24 * k) : w == 3 ? a - 24 * (1 + below(9)) : rnd();
    c.r[6] = 0x8C000000u | (A0 + 2 * below(1000));
    if (one_in(20)) c.r[1] = a - below(100);
    const int ahead = detector(&c, 0x8C664A3Cu, 5, 24);
    c.slice_left = one_in(3) ? 6 + (s32)below(6 * k + 12) : 0x3FFFFFFF;
    /* the test's own answer: pass by pass */
    u32 want = 0;
    for (u32 p = a; p < c.r[1] && p != c.r[4] && p + 24 < c.r[1] && 6 * (want + 1) <= (u32)c.slice_left; p += 24) want++;
    const int expect = want < 2 || (ahead && c.idle_snap[5] > a) ? 0 : 1;
    const s32 n = run_case("scan", scan_fn, scan_model, &c, 0x8C664A3Cu, expect, M_RAM);
    g_cell[C_SAHEAD] += ahead;
    if (!n || !expect) return;
    if ((u32)n != 6 * want) bad("%d records passed over, not %u", (int)n / 6, (unsigned)want);
    const u32 p = a + 24 * want;
    g_cell[C_SHIT] += p == c.r[4]; g_cell[C_SLAST] += p != c.r[4] && p + 24 >= c.r[1];
    g_cell[C_SOFF] += c.r[4] > a && c.r[4] < c.r[1] && (c.r[4] - a) % 24; g_cell[C_SCUT] += 6 * (want + 1) > (u32)c.slice_left;
    g_cell[C_SGOES] += c.idle_target == 0x8C664A3Cu && c.idle_stores == c.mem_stores;
}

/* ==== 0x8C04C5E0 ==== */
static u32 prs_sx(u32 a) { return (u32)(s32)(s8)ld8u(a); }
static void prs_put8(Sh4 *c, u32 a, u32 v) { *at(a) = (u8)v; c->mem_stores++; }
static void prs_1bit(Sh4 *c) {
    u32 *const r = c->r;
    OPS(3);
    if (--r[7] == 0) { OPS(3); r[6] = prs_sx(r[4]++); r[7] = 8; }
    SETT(r[6] & 1u); r[6] >>= 1;
}
static void prs_rotcl(Sh4 *c) { const u32 v = c->r[0]; c->r[0] = v << 1 | GETT; SETT(v >> 31); }
static void prs_model(Sh4 *c, u32 *pc, u32 to) {
    u32 *const r = c->r;
    while (g_count < to) {
        switch (*pc) {
        case 0x8C04C5F4u: OPS(3); r[1] = prs_sx(r[4]++); prs_put8(c, r[5]++, r[1]); *pc = 0x8C04C5FAu; break;
        case 0x8C04C5FAu:
            prs_1bit(c); OPS(1);
            if (GETT) { idle_check(c, 0x8C04C5F4u, 0x8C04C606u); *pc = 0x8C04C5F4u; } else *pc = 0x8C04C608u;
            break;
        case 0x8C04C608u: prs_1bit(c); OPS(1); *pc = GETT ? 0x8C04C64Au : 0x8C04C616u; break;
        case 0x8C04C616u:
            OPS(6); r[0] = 0; prs_1bit(c); prs_rotcl(c); prs_1bit(c); r[2] = prs_sx(r[4]++); prs_rotcl(c);
            r[2] |= r[9]; r[0] += 2; r[2] += r[5];
            OPS(1);
            *pc = 0x8C04C63Cu;
            break;
        case 0x8C04C63Cu:
            OPS(5); r[1] = prs_sx(r[2]++); SETT(--r[0] == 0); prs_put8(c, r[5]++, r[1]);
            if (!GETT) idle_check(c, 0x8C04C63Cu, 0x8C04C642u);
            else { OPS(2); idle_check(c, 0x8C04C5FAu, 0x8C04C646u); *pc = 0x8C04C5FAu; }
            break;
        case 0x8C04C64Au:
            OPS(7); r[0] = prs_sx(r[4]++); r[1] = prs_sx(r[4]++) << 8; r[2] = (r[0] & 0xFFu) | r[1]; SETT(r[2] == 0);
            if (GETT) { *pc = 0x8C04C66Eu; return; }
            OPS(6); r[2] >>= 3; r[0] &= 7u; r[2] |= r[8]; SETT(r[0] == 0);
            if (!GETT) { idle_check(c, 0x8C04C638u, 0x8C04C660u); OPS(2); r[0] += 2; r[2] += r[5]; }
            else { OPS(5); r[0] = (prs_sx(r[4]++) & 0xFFu) + 1u; r[2] += r[5]; idle_check(c, 0x8C04C63Cu, 0x8C04C66Au); }
            *pc = 0x8C04C63Cu;
            break;
        default: return;
        }
        if (c->stop) return;
    }
}
static s32 prs_fn(Sh4 *c, s32 left, u32 *pc) { return rt_prs(c, left, pc); }

/* a line from lo's to hi's (the byte before it) that holds code, or lies past the end of RAM */
static int prs_shut(u32 lo, u32 hi) {
    for (u32 l = lo >> 5; l < (hi + 31) >> 5; l++) if (l >= RAM_SIZE >> 5 || g_code_line[l]) return 1;
    return 0;
}

static void case_prs(void) {
    static const u32 k_to[] = {0x8C04C5F4u, 0x8C04C5FAu, 0x8C04C638u, 0x8C04C63Cu, 0x8C03FEE0u};
    Sh4 c;
    rand_cpu(&c);
    const u32 room = 1 + below(one_in(4) ? 6000 : 700), kind = below(8);
    u32 s = A0 + 0x3000 + below(0x1000), d = A0 + 0x5000 + below(0x1000);
    int over = 0;
    if (kind == 0) { over = 1; d = s + below(40) - below(20); }
    else if (kind == 1) s = RAM_SIZE - 64u - below(room / 4 + 80);
    else if (kind == 2) d = RAM_SIZE - below(room + 40) - 1u;
    else if (kind == 3) d = below(0x2000);                  /* near the start: copies from in front of RAM */
    /* the packed bytes: any bytes are a stream; more single bytes, more zeros now and then */
    const u32 more = below(3), len = room + 64;
    for (u32 i = 0; i < len && s + i < RAM_SIZE; i++)
        g_ram_arr[s + i] = one_in(4) && more ? (more == 1 ? 0xFF : one_in(2) ? 0 : 1 + below(3)) : (u8)rnd();
    if (one_in(3)) for (u32 i = 0; i < 64; i++) g_ram_arr[(d - 1 - i) & (RAM_SIZE - 1u)] = (u8)rnd();
    const u32 have = one_in(4) ? 0 : 1 + below(8), byte = (u32)(s32)(s8)rnd();  /* control bits left */
    c.r[4] = mirror() + s; c.r[5] = mirror() + d; c.r[7] = have + 1; c.r[6] = byte >> (8 - have);
    c.r[8] = 0xFFFFE000u; c.r[9] = 0xFFFFFF00u;
    c.idle_target = k_to[below(5)];
    c.idle_stores = c.mem_stores - (one_in(3) ? 0 : 1 + below(3));
    c.idle_valid = (int)below(2);
    c.idle_passes = below(9);
    for (u32 i = 0; i < IDLE_WORDS; i++) c.idle_snap[i] = rnd();
    c.slice_left = one_in(8) ? (s32)below(130) : (s32)(5 * room);
    int odd = c.idle_stores == c.mem_stores && (c.idle_target == k_to[0] || c.idle_target == k_to[2] || c.idle_target == k_to[3]);
    if (one_in(40)) {
        odd = 1;
        switch (below(6)) {
        case 0: c.r[4] = 0x04000000u + s; break;
        case 1: c.r[5] = 0xA4000000u + d; break;
        case 2: c.r[7] = one_in(2) ? 0 : 10 + below(9); break;
        case 3: c.r[8] ^= 1u << below(32); break;
        case 4: c.r[9] ^= 1u << below(32); break;
        default: c.irq_dirty = 1;
        }
    }
    u32 l0 = 0, l1 = 0;
    if (one_in(4)) {
        l0 = ((d + below(room + 32)) & (RAM_SIZE - 1u)) >> 5; l1 = ((d + below(4 * room + 32)) & (RAM_SIZE - 1u)) >> 5;
        g_code_line[l0] = g_code_line[l1] = 1;
    }
    /* what rt_prs may look at before it begins */
    const int shut = (s32)c.slice_left < RT_PRS_ROOM || (s32)(6 * (RAM_SIZE - RT_PRS_AHEAD - s)) < RT_PRS_ROOM || prs_shut(d, d + 20);
    const u32 stores = c.mem_stores, r4 = c.r[4], r5 = c.r[5];
    const s32 slice = c.slice_left;
    const s32 n = run_case("prs", prs_fn, prs_model, &c, 0x8C04C5FAu, odd ? 0 : shut ? 0 : 1, M_PRS);
    g_cell[C_ZODD] += odd;
    if (n > 0) {        /* it stopped for a reason */
        (void)stores;
        Sh4 e = c;
        u32 pc = 0x8C04C5FAu;
        g_count = 0;
        img_take(&g_model, M_PRS, 0);
        img_put(&g_before, M_PRS, 0);
        prs_model(&e, &pc, (u32)n);
        const u32 at_s = s + (e.r[4] - r4), at_d = d + (e.r[5] - r5);
        const int src = n + 28 > (s32)(6 * (RAM_SIZE - RT_PRS_AHEAD - s)) - RT_PRS_ROOM - (s32)(pc == 0x8C04C63Cu ? 5 * e.r[0] : 0);
        if (at_s >= RAM_SIZE) bad("read past the end of RAM");
        img_put(&g_model, M_PRS, 0);
        g_cell[C_ZOVER] += over && at_d != d;
        if (pc == 0x8C04C64Au) { g_cell[C_ZEND]++; if (ld8u(at_s) | ld8u(at_s + 1)) bad("the end taken for %02X%02X", ld8u(at_s + 1), ld8u(at_s)); }
        else if (pc == 0x8C04C63Cu) {
            const u32 k = e.r[0];
            const int slc = n + 2 + (s32)(5 * k) > slice - RT_PRS_ROOM, wat = prs_shut(d, at_d + k + 26), fro = e.r[5] - e.r[2] > at_d;
            g_cell[C_ZCOPY]++; g_cell[C_ZWATCH] += wat && at_d + k + 26 < RAM_SIZE; g_cell[C_ZFRONT] += fro; g_cell[C_ZSEND] += src;
            g_cell[C_ZDEND] += at_d + k + 26 > RAM_SIZE; g_cell[C_ZSLICE] += slc;
            if (!slc && !wat && !fro && !src) bad("a copy of %u left for no reason", (unsigned)k);
            if (wat && prs_shut(d, at_d)) bad("a watched line written");
        } else {
            const int slc = n > slice - RT_PRS_ROOM, wat = prs_shut(d, at_d + 20);
            g_cell[C_ZBITS]++; g_cell[C_ZWATCH] += wat && at_d + 20 < RAM_SIZE; g_cell[C_ZDEND] += at_d + 20 > RAM_SIZE; g_cell[C_ZSEND] += src;
            g_cell[C_ZSLICE] += slc; g_cell[C_ZREST] += e.r[7] == 1;
            if (!slc && !wat && !src) bad("stopped between two tokens for no reason");
            if (prs_shut(d, at_d)) bad("a watched line written");
        }
    }
    g_code_line[l0] = g_code_line[l1] = 0;
}

/* ==== 0x8C64E6EE ==== */
static void find_model(Sh4 *c, u32 *pc, u32 to) {
    u32 *const r = c->r;
    while (g_count < to && *pc == 0x8C64E6EEu) {
        OPS(10); r[3] = r[7]; r[1] = r[7] * 68u + r[4]; r[2] = ld32(r[1]); SETT(r[2] == r[6]);
        if (GETT) { OPS(2); r[0] = r[7]; *pc = c->pr; return; }
        OPS(3); r[7]++; SETT(r[7] >= r[5]);
        if (!GETT) idle_check(c, 0x8C64E6EEu, 0x8C64E70Au); else *pc = 0x8C64E70Cu;
        if (c->stop) return;
    }
}
static s32 find_fn(Sh4 *c, s32 left, u32 *pc) { (void)pc; return (s32)(13 * rt_other(c, left)); }

static void case_find(void) {
    const u32 k = 1 + below(one_in(3) ? 300 : 40);
    Sh4 c;
    rand_cpu(&c);
    const int edge = one_in(12);
    u32 a = edge ? RAM_SIZE - 68u * below(k + 2) - 4 * below(17) : A0 + 4 * below(0x800);
    a = (mirror() + a) & ~3u;
    const u32 i0 = one_in(3) ? below(1000) : 0, want = rnd() | 1u;
    c.r[4] = a - 68u * i0; c.r[5] = i0 + k; c.r[6] = want; c.r[7] = i0;
    if (one_in(20)) c.r[5] = i0 - below(3);
    int odd = 0;
    for (u32 i = 0; i < k; i++) if (RT_OFF(a) + 68u * i + 4 <= RAM_SIZE) put32(a + 68u * i, rnd() & ~1u);
    const u32 at_ = one_in(3) ? k : below(k);      /* where it is; k: nowhere */
    if (at_ < k && RT_OFF(a) + 68u * at_ + 4 <= RAM_SIZE) put32(a + 68u * at_, want);
    if (one_in(30)) { odd = 1; if (one_in(2)) c.r[4] += 1 + below(3); else { c.r[4] = 0x04000000u + 4 * below(1000); c.r[7] = 0; c.r[5] = k; } }
    const int ahead = detector(&c, 0x8C64E6EEu, 7, 1);
    c.slice_left = one_in(3) ? 13 + (s32)below(13 * k + 30) : 0x3FFFFFFF;
    if (odd) { g_cell[C_NODD]++; if (rt_other(&c, c.slice_left)) bad("find: odd records not declined"); return; }
    u32 n = 0;
    while (c.r[7] + n + 1 < c.r[5] && 13 * (n + 1) <= (u32)c.slice_left && RT_OFF(a) + 68u * (n + 1) <= RAM_SIZE && ld32(a + 68u * n) != want) n++;
    if (c.r[7] >= c.r[5]) n = 0;
    const int expect = n < 2 || (c.idle_target == 0x8C64E6EEu && c.idle_stores == c.mem_stores && c.idle_valid && c.idle_snap[7] - c.r[7] - 1u < 4u) ? 0 : 1;
    const s32 m = run_case("find", find_fn, find_model, &c, 0x8C64E6EEu, expect, M_RAM);
    g_cell[C_NAHEAD] += ahead;
    if (!m || !expect) return;
    if ((u32)m != 13 * n) bad("%d records passed over, not %u", (int)m / 13, (unsigned)n);
    g_cell[C_NHIT] += n == at_; g_cell[C_NLAST] += n + 1 == k; g_cell[C_NCUT] += 13 * (n + 1) > (u32)c.slice_left;
    g_cell[C_NEND] += RT_OFF(a) + 68u * (n + 1) > RAM_SIZE; g_cell[C_NGOES] += c.idle_target == 0x8C64E6EEu && c.idle_stores == c.mem_stores;
}

/* ==== 0x8C0342E0 ==== */
/* the nine rows: the number, the pointers; the four lists of what a player may aim at */
static const struct { u32 n, at; } k_prow[9] = {
    {0x8C745618u, 0x8C745628u}, {0x8C74561Au, 0x8C745648u}, {0x8C752B18u, 0x8C745848u}, {0x8C752B1Au, 0x8C745A48u}, {0x8C74561Cu, 0x8C745E48u},
    {0x8C74561Eu, 0x8C746648u}, {0x8C745620u, 0x8C746848u}, {0x8C745622u, 0x8C746C48u}, {0x8C745624u, 0x8C747048u}};
static const struct { u32 n, at, most; } k_plist[4] = {{0x8C747648u, 0x8C73ED78u, 1160}, {0x8C74764Au, 0x8C7411C0u, 512},
    {0x8C74764Cu, 0x8C7421C8u, 1160}, {0x8C74764Eu, 0x8C744610u, 512}};
static int g_pm_bad;                    /* the model met a pair that is the game's (it could touch, or is an odd one) */
static u32 g_pm_pairs;                  /* the pairs it went over */
static void pm_game(void) { g_pm_bad = 1; g_count += 1000000; }
/* an object for a player's list: the count at n, the list at l */
static void pm_put(Sh4 *c, u32 n, u32 l) {
    u32 *const r = c->r;
    const u32 e = l + 8 * (ld16s(n) & 0xFFFFu);
    if (g_code_line[RT_OFF(n) >> 5] || g_code_line[RT_OFF(e) >> 5] || g_code_line[RT_OFF(e + 8) >> 5]) { pm_game(); return; }  /* a watched line */
    r[6] = n; r[0] = 4; r[2] = ld32(r[5] + 16); r[4] = ld16s(r[6]); r[3] = l; r[4] &= 0xFFFFu; r[1] = ld32(r[2] + 32);
    r[4] <<= 2; r[4] <<= 1; r[4] += r[3]; st32(c, r[4], r[1]); st32(c, r[0] + r[4], c->fr[4]); r[4] += 8; st32(c, r[4], r[7]);
    r[2] = ld16s(r[6]); r[2]++; put16(r[6], r[2]); c->mem_stores++;
    g_cell[C_KLIST0 + (n - 0x8C747648u) / 2]++;
}
/* 0x8C03339E: A in r4, B in r5, the squared distance in fr4 */
static void pm_aim(Sh4 *c) {
    u32 *const r = c->r, *const fr = c->fr;
    OPS(5); push(c, r[14]); push(c, r[13]); r[3] = ld16s(r[4]); SETT(r[3] == 0);
    if (!GETT) { OPS(2); goto out; }
    OPS(10); r[3] = ld32(r[4] + 16); r[0] = 0x8C03350Cu; r[13] = 0x8C78C548u; r[1] = ld32(r[3] + 32); r[2] = ld32(r[13]); fr[5] = f2u(10000.0f);
    r[6] = 0x8C74764Cu; SETT(r[1] == r[2]); r[7] = 0;
    if (GETT) {
        OPS(5); r[0] = ld32(r[5] + 16); r[3] = ld32(r[13] + 4); r[2] = ld32(r[0] + 32); SETT(r[2] == r[3]);
        if (GETT) { pm_game(); goto out; }
    }
    OPS(6); r[0] = ld16s(r[5] + 2); r[3] = 8 << 8; r[0] &= 0xFFFFu; SETT(!(r[0] & r[3]));
    if (GETT) { OPS(2); goto out; }
    OPS(6); r[1] = ld32(r[4] + 16); r[14] = r[13]; r[2] = ld32(r[14]); r[0] = ld32(r[1] + 32); SETT(r[0] == r[2]);
    if (GETT) {
        OPS(6); r[0] = ld32(r[5] + 16); r[0] = ld32(r[0] + 32); r[0] = ld8u(r[0] + 2); SETT(r[0] == 11);
        const int k11 = GETT;
        OPS(2); SETT(F(5) > F(4));
        if (!GETT) { OPS(2); goto out; }
        OPS(k11 ? 7 : 8);
        r[k11 ? 1 : 2] = k11 ? 0x8C74764Au : 0x8C747648u; r[0] = k11 ? 512 : 1160;
        r[k11 ? 2 : 1] = ld16s(k11 ? 0x8C74764Au : 0x8C747648u) & 0xFFFFu; SETT((s32)r[k11 ? 2 : 1] >= (s32)r[0]);
        if (GETT) { pm_game(); goto out; }
        OPS(18); pm_put(c, k11 ? 0x8C74764Au : 0x8C747648u, k11 ? 0x8C7411C0u : 0x8C73ED78u);
    } else {
        OPS(5); r[1] = ld32(r[4] + 16); r[2] = ld32(r[14] + 4); r[0] = ld32(r[1] + 32); SETT(r[0] == r[2]);
        if (!GETT) goto out;
        OPS(6); r[0] = ld32(r[5] + 16); r[0] = ld32(r[0] + 32); r[0] = ld8u(r[0] + 2); SETT(r[0] == 11);
        const int k11 = GETT;
        OPS(2); SETT(F(5) > F(4));
        if (!GETT) goto out;
        OPS(k11 ? 7 : 8);
        r[k11 ? 1 : 2] = k11 ? 0x8C74764Eu : 0x8C74764Cu; r[0] = k11 ? 512 : 1160;
        r[k11 ? 2 : 1] = ld16s(k11 ? 0x8C74764Eu : 0x8C74764Cu) & 0xFFFFu; SETT((s32)r[k11 ? 2 : 1] >= (s32)r[0]);
        if (GETT) { pm_game(); goto out; }
        OPS(k11 ? 18 : 16); pm_put(c, k11 ? 0x8C74764Eu : 0x8C74764Cu, k11 ? 0x8C744610u : 0x8C7421C8u);
    }
out:
    OPS(3); r[13] = pop(c); r[14] = pop(c);
}
/* 0x8C03357A: the position blocks in r4 and r6, the records in r5 and r7; r0: they could touch */
static void pm_dist(Sh4 *c) {
    u32 *const r = c->r, *const fr = c->fr;
    OPS(38); push(c, fr[15]); push(c, fr[14]); push(c, c->pr); r[15] -= 8; r[2] = r[7]; st32(c, r[15] + 4, r[5]); r[5] = r[6] + 32;
    st32(c, r[15], r[7]); r[3] = ld32(r[15] + 4); r[4] += 32; fr[3] = ld32(r[2] + 8); fr[4] = ld32(r[3] + 8); fr[5] = ld32(r[4]); r[4] += 4;
    fr[4] = canon(F(4) + F(3)); fr[3] = ld32(r[5]); r[5] += 4; fr[7] = ld32(r[5]); r[5] += 4; fr[5] = canon(F(5) - F(3)); fr[14] = fr[4];
    fr[14] = canon(F(14) * F(4)); fr[4] = ld32(r[4]); r[4] += 4; fr[9] = ld32(r[5]); fr[4] = canon(F(4) - F(7)); fr[8] = ld32(r[4]);
    fr[0] = fr[5]; r[4] = r[3]; fr[6] = fr[8]; fr[6] = canon(F(6) - F(9)); fr[3] = fr[4]; fr[3] = canon(F(3) * F(4));
    fr[3] = canon(F(0) * F(5) + F(3)); fr[0] = fr[6]; fr[3] = canon(F(0) * F(6) + F(3)); fr[4] = fr[15] = fr[3];
    c->pr = 0x8C0335C6u; r[5] = r[7];
    pm_aim(c);
    if (!g_pm_bad && !(F(14) > F(15))) {
        const f32 s2 = F(14), d = F(15);
        g_cell[C_KEDGE] += s2 == d && d > 0; g_cell[C_KNAN] += s2 != s2 || d != d; g_cell[C_KSAME] += s2 == 0 && d == 0;
    }
    OPS(7); SETT(F(14) > F(15)); r[0] = GETT; r[15] += 8; c->pr = pop(c); fr[14] = pop(c); fr[15] = pop(c);
}
/* the four routines, for a pair that is too far apart */
static void pm_pair(Sh4 *c, u32 fn) {
    u32 *const r = c->r, *const fr = c->fr;
    g_pm_pairs++;
    if (fn == 0x8C0335D4u || fn == 0x8C033800u) {
        OPS(20); for (u32 i = 14; i >= 8; i--) push(c, r[i]);
        push(c, fr[15]); push(c, c->pr); r[14] = r[4]; r[13] = r[7] = r[5]; fr[15] = f2u(1.0e6f); r[6] = ld32(ld32(r[13] + 16) + 32);
        r[4] = ld32(ld32(r[14] + 16) + 32); c->pr = fn + 0x28u; r[5] = r[14];
        pm_dist(c);
        OPS(2); SETT(r[0] == 0); if (!GETT) pm_game();
        OPS(2 + 11); c->pr = pop(c); fr[0] = fr[15]; fr[15] = pop(c);
    } else {
        const int third = fn == 0x8C033A10u;
        OPS(third ? 15 : 14); for (u32 i = 14; i >= 8; i--) push(c, r[i]);
        push(c, c->pr); if (third) r[15] -= 4;
        r[13] = r[4]; r[14] = r[5]; r[4] = ld32(r[13] + 12); SETT(r[4] == 0); r[5] = ld32(r[14] + 12); if (GETT) pm_game();
        OPS(2); SETT(r[5] == 0); if (GETT) pm_game();
        OPS(7); r[7] = r[14]; r[6] = ld32(ld32(r[14] + 16) + 32); r[4] = ld32(ld32(r[13] + 16) + 32); c->pr = fn + (third ? 0x38u : 0x36u); r[5] = r[13];
        pm_dist(c);
        OPS(2); SETT(r[0] == 0); if (!GETT) pm_game();
        OPS(third ? 2 + 10 : 2 + 9); if (third) r[15] += 4;
        c->pr = pop(c);
    }
    for (u32 i = 8; i < 15; i++) r[i] = pop(c);
}

/* The pass goes on from any place where rt_pairs may leave or be entered. AT: such a place; the answer ends there when its
 * instructions are used up. CALL: a loop's call, with its return address. */
static void pairs_model(Sh4 *c, u32 *pc, u32 to) {
    u32 *const r = c->r;
    static const u16 k_head[] = {0x3F64, 0x3F80, 0x3F9C, 0x3FB8, 0x3FD4, 0x3FF0, 0x400C,       /* a player against the rows 2 to 8 */
                                 0x4042, 0x405E, 0x407A, 0x4096, 0x40B2, 0x40CE};              /* row 1 against the rows 2 to 7 */
#define HEAD(k) (0x8C030000u + k_head[k])
    u32 k = 0, fn, end;
    g_pm_bad = 0;
#define AT(a) do { *pc = (a); if (g_count >= to) return; } while (0)
#define CALL(f, ret) do { c->pr = (ret); AT(f); pm_pair(c, f); if (g_pm_bad) return; AT(ret); } while (0)
    switch (*pc) {
    case 0x8C0342E0u: goto start;
    case 0x8C033F36u: goto r0;
    case 0x8C033F4Eu: goto r1;
    case 0x8C0341A2u: goto r15_;
    case 0x8C0341E4u: goto r16_;
    case 0x8C034224u: goto r17_;
    case 0x8C03428Cu: goto r18_;
    default:
        for (k = 0; k < 13; k++) if (HEAD(k) + 6 == *pc) goto rk;
        g_count += 1000000;
        return;
    }
start:
    OPS(5); r[2] = 0x8C19B3A8u; push(c, c->pr); r[3] = ld16s(r[2]); SETT(r[3] == 0);
    if (!GETT) { *pc = 0x8C034316u; return; }
    OPS(18); r[4] = 0; put16(0x8C747648u, 0); put16(0x8C74764Au, 0); put16(0x8C74764Cu, 0); put16(0x8C74764Eu, 0); c->mem_stores += 4;
    r[3] = 0x8C7421C8u; r[2] = 0x8C7411C0u; st32(c, 0x8C73ED78u, 0); r[1] = 0x8C744610u; st32(c, r[2], 0); st32(c, r[3], 0); st32(c, r[1], 0);
    c->pr = 0x8C03430Eu;
    AT(0x8C033F00u);
    OPS(20); for (u32 i = 14; i >= 8; i--) push(c, r[i]);
    push(c, c->pr); r[3] = 0x8C745618u; r[4] = r[12] = 0x8C745628u; r[11] = 4 * (ld16s(r[3]) & 0xFFFFu) + r[4]; r[9] = 0x8C74561Au;
    r[10] = 0x8C745648u; r[8] = 0x8C747048u; SETT(r[12] >= r[11]);
    if (GETT) goto second;
player:
    AT(0x8C033F28u);
    OPS(4); r[14] = r[12] + 4; SETT(r[14] >= r[11]);
    while (!GETT) {
        AT(0x8C033F30u); OPS(3); r[5] = ld32(r[14]); r[14] += 4; r[4] = ld32(r[12]); CALL(0x8C0335D4u, 0x8C033F36u);
r0:     OPS(2); SETT(r[14] >= r[11]); if (!GETT) idle_check(c, 0x8C033F30u, 0x8C033F38u);
    }
    AT(0x8C033F3Au);
    OPS(7); r[13] = 4 * (ld16s(r[9]) & 0xFFFFu) + r[10]; r[14] = r[10]; SETT(r[14] >= r[13]);
    while (!GETT) {
        AT(0x8C033F48u); OPS(3); r[5] = ld32(r[14]); r[14] += 4; r[4] = ld32(r[12]); CALL(0x8C0335D4u, 0x8C033F4Eu);
r1:     OPS(2); SETT(r[14] >= r[13]); if (!GETT) idle_check(c, 0x8C033F48u, 0x8C033F50u);
    }
    k = 0;
    goto set;
second:
    AT(0x8C03401Cu);
    OPS(8); r[12] = r[4] = r[10]; r[11] = 4 * (ld16s(r[9]) & 0xFFFFu) + r[10]; SETT(r[12] >= r[11]);
    if (GETT) { OPS(2); goto done1; }
entry:
    k = 7;
set:
    AT(HEAD(k) - 18u);
    OPS(9); fn = k < 7 ? k + 2 : k - 5; r[3] = k_prow[fn].n; r[k == 6 || k > 7 ? 4 : 2] = r[14] = k_prow[fn].at; r[13] = 4 * (ld16s(r[3]) & 0xFFFFu) + r[14]; SETT(r[14] >= r[13]);
    while (!GETT) {
        AT(HEAD(k));
        fn = k >= 7 ? 0x8C0335D4u : k < 2 ? 0x8C033800u : k < 4 ? 0x8C033A10u : k < 6 ? 0x8C0335D4u : 0x8C033CDCu;
        OPS(3); r[5] = ld32(r[14]); r[14] += 4; r[4] = ld32(r[12]);
        c->pr = HEAD(k) + 6; AT(fn);
        if (fn == 0x8C033CDCu) { pm_game(); return; }
        pm_pair(c, fn); if (g_pm_bad) return;
        AT(HEAD(k) + 6);
rk:     OPS(k == 12 ? 4 : 2); SETT(r[14] >= r[13]); if (!GETT) idle_check(c, HEAD(k), k == 12 ? 0x8C034140u : HEAD(k) + 8);
    }
    if (++k != 7 && k != 13) goto set;
    if (k == 7) {
        AT(0x8C034016u);
        OPS(3); r[12] += 4; SETT(r[12] >= r[11]);
        if (!GETT) { idle_check(c, 0x8C033F28u, 0x8C03401Au); goto player; }
        goto second;
    }
    AT(0x8C034142u);
    OPS(3); r[12] += 4; SETT(r[12] >= r[11]);
    if (!GETT) { OPS(2); idle_check(c, 0x8C034030u, 0x8C034148u); goto entry; }
done1:
    AT(0x8C03414Cu);
    OPS(9); c->pr = pop(c); for (u32 i = 8; i < 15; i++) r[i] = pop(c);
    AT(c->pr);
    if (*pc != 0x8C03430Eu) { g_count += 1000000; return; }

    OPS(2); c->pr = 0x8C034312u;
    AT(0x8C03415Eu);
    OPS(18); for (u32 i = 14; i >= 8; i--) push(c, r[i]);
    push(c, c->pr); r[15] -= 4; r[14] = 0x8C752B1Au; r[12] = 0; r[13] = 0x8C745A48u; r[3] = (ld16s(r[14]) & 0xFFFFu) - 1; SETT((s32)r[3] > 0); r[9] = r[12];
    if (GETT) for (;;) {
        AT(0x8C034182u);
        OPS(13); r[11] = r[9] + 1; r[2] = ld16s(r[14]) & 0xFFFFu; r[3] = r[11] & 0xFFFFu; r[10] = 4 * r[3] + r[13]; r[8] = 4 * (r[9] & 0xFFFFu) + r[13];
        SETT((s32)r[3] >= (s32)r[2]);
        while (!GETT) {
            AT(0x8C03419Cu); OPS(3); r[5] = ld32(r[10]); r[10] += 4; r[4] = ld32(r[8]); CALL(0x8C0335D4u, 0x8C0341A2u);
r15_:       OPS(6); r[2] = ld16s(r[14]) & 0xFFFFu; r[11]++; r[3] = r[11] & 0xFFFFu; SETT((s32)r[3] >= (s32)r[2]);
            if (!GETT) idle_check(c, 0x8C03419Cu, 0x8C0341ACu);
        }
        AT(0x8C0341AEu);
        OPS(7); r[3] = (ld16s(r[14]) & 0xFFFFu) - 1; r[9]++; r[2] = r[9] & 0xFFFFu; SETT((s32)r[2] >= (s32)r[3]);
        if (GETT) break;
        idle_check(c, 0x8C034182u, 0x8C0341BAu);
    }
    AT(0x8C0341BCu);
    OPS(6); r[3] = ld16s(r[14]) & 0xFFFFu; r[9] = 0x8C74561Cu; SETT((s32)r[3] > 0); r[8] = r[12];
    if (GETT) for (;;) {
        AT(0x8C0341C8u);
        OPS(10); r[3] = 4 * (r[8] & 0xFFFFu) + r[13]; r[11] = 0x8C745E48u; st32(c, r[15], r[3]); r[2] = ld16s(r[9]) & 0xFFFFu; SETT((s32)r[2] > 0); r[10] = r[12];
        end = !GETT;
        while (!end) {
            AT(0x8C0341DCu); OPS(4); r[4] = ld32(r[15]); r[5] = ld32(r[11]); r[11] += 4; r[4] = ld32(r[4]); CALL(0x8C033DAEu, 0x8C0341E4u);
r16_:       OPS(6); r[3] = ld16s(r[9]) & 0xFFFFu; r[10]++; r[2] = r[10] & 0xFFFFu; SETT((s32)r[2] >= (s32)r[3]);
            end = GETT;
            if (!end) idle_check(c, 0x8C0341DCu, 0x8C0341EEu);
        }
        AT(0x8C0341F0u);
        OPS(6); r[2] = ld16s(r[14]) & 0xFFFFu; r[8]++; r[3] = r[8] & 0xFFFFu; SETT((s32)r[3] >= (s32)r[2]);
        if (GETT) break;
        idle_check(c, 0x8C0341C8u, 0x8C0341FAu);
    }
    AT(0x8C0341FCu);
    OPS(6); r[2] = ld16s(r[14]) & 0xFFFFu; r[8] = 0x8C74561Eu; SETT((s32)r[2] > 0); r[9] = r[12];
    if (GETT) for (;;) {
        AT(0x8C034208u);
        OPS(10); r[2] = 4 * (r[9] & 0xFFFFu) + r[13]; r[11] = 0x8C746648u; st32(c, r[15], r[2]); r[3] = ld16s(r[8]) & 0xFFFFu; SETT((s32)r[3] > 0); r[10] = r[12];
        end = !GETT;
        while (!end) {
            AT(0x8C03421Cu); OPS(4); r[4] = ld32(r[15]); r[5] = ld32(r[11]); r[11] += 4; r[4] = ld32(r[4]); CALL(0x8C033DAEu, 0x8C034224u);
r17_:       OPS(6); r[3] = ld16s(r[8]) & 0xFFFFu; r[10]++; r[2] = r[10] & 0xFFFFu; SETT((s32)r[2] >= (s32)r[3]);
            end = GETT;
            if (!end) idle_check(c, 0x8C03421Cu, 0x8C03422Eu);
        }
        AT(0x8C034230u);
        OPS(6); r[2] = ld16s(r[14]) & 0xFFFFu; r[9]++; r[3] = r[9] & 0xFFFFu; SETT((s32)r[3] >= (s32)r[2]);
        if (GETT) break;
        idle_check(c, 0x8C034208u, 0x8C03423Au);
    }
    AT(0x8C03423Cu);
    OPS(10); r[15] += 4; c->pr = pop(c); for (u32 i = 8; i < 15; i++) r[i] = pop(c);
    AT(c->pr);
    if (*pc != 0x8C034312u) { g_count += 1000000; return; }

    OPS(2); c->pr = 0x8C034316u;
    AT(0x8C034250u);
    OPS(15); for (u32 i = 14; i >= 9; i--) push(c, r[i]);
    push(c, c->pr); r[13] = 0x8C74561Eu; r[10] = 0x8C746648u; r[3] = (ld16s(r[13]) & 0xFFFFu) - 1; SETT((s32)r[3] > 0); r[11] = 0;
    if (GETT) for (;;) {
        AT(0x8C03426Eu);
        OPS(12); r[14] = r[11] + 1; r[3] = ld16s(r[13]) & 0xFFFFu; r[12] = 4 * r[14] + r[10]; r[9] = 4 * r[11] + r[10]; SETT((s32)r[14] >= (s32)r[3]);
        while (!GETT) {
            AT(0x8C034286u); OPS(3); r[5] = ld32(r[12]); r[12] += 4; r[4] = ld32(r[9]); CALL(0x8C0335D4u, 0x8C03428Cu);
r18_:       OPS(5); r[2] = ld16s(r[13]) & 0xFFFFu; r[14]++; SETT((s32)r[14] >= (s32)r[2]); if (!GETT) idle_check(c, 0x8C034286u, 0x8C034294u);
        }
        AT(0x8C034296u);
        OPS(6); r[2] = (ld16s(r[13]) & 0xFFFFu) - 1; r[11]++; SETT((s32)r[11] >= (s32)r[2]);
        if (GETT) break;
        idle_check(c, 0x8C03426Eu, 0x8C0342A0u);
    }
    AT(0x8C0342A2u);
    OPS(8); c->pr = pop(c); for (u32 i = 9; i < 15; i++) r[i] = pop(c);
    *pc = c->pr;
#undef AT
#undef CALL
#undef HEAD
}
static s32 pairs_fn(Sh4 *c, s32 left, u32 *pc) { return rt_pairs(c, left, pc); }

/* object i of the working area: its record, its task at +0x40, its position block at +0x80 */
#define PO(i) (A0 + 0x40u + 0xC0u * (i))
#define PO_N 32u
static int po_sane(u32 a, u32 s) { return !(a & 3u) && a >= s && a < 0x8CFFFFC4u; }

/* Why the pair of A and B is the game's in a loop that calls fn: a cell; 0: it is too far apart and nothing else is the matter. */
static u32 pair_reason(const Sh4 *c, u32 fn, u32 A, u32 B) {
    const u32 s = c->r[15];
    if (fn == 0x8C033CDCu) return C_KCDC;
    if (!po_sane(A, s) || !po_sane(B, s)) return C_KODD;
    const u32 la = ld32(A + 16), lb = ld32(B + 16);
    if (!po_sane(la, s) || !po_sane(lb, s)) return C_KODD;
    const u32 ea = ld32(la + 32), eb = ld32(lb + 32), p1 = ld32(0x8C78C548u), p2 = ld32(0x8C78C54Cu);
    if (!po_sane(ea, s) || !po_sane(eb, s)) return C_KODD;
    if ((fn == 0x8C033A10u || fn == 0x8C033DAEu) && (!ld32(A + 12) || !ld32(B + 12))) return C_KSHAPES;
    if (!ld16s(A) && ea == p1 && eb == p2) return C_KBOTH;
    f32 v[3], sum = u2f(ld32(A + 8)) + u2f(ld32(B + 8));
    for (u32 i = 0; i < 3; i++) v[i] = u2f(ld32(ea + 32 + 4 * i)) - u2f(ld32(eb + 32 + 4 * i));
    volatile f32 d = v[1] * v[1], q = v[0] * v[0];
    d = d + q; q = v[2] * v[2]; d = d + q;
    const volatile f32 s2 = sum * sum;
    if (s2 > d) return fn == 0x8C0335D4u ? C_KD4 : fn == 0x8C033800u ? C_K800 : fn == 0x8C033A10u ? C_KA10 : C_KDAE;
    if (ld16s(A) || (ea != p1 && ea != p2) || !(ld16s(B + 2) & 0x800u) || !(10000.0f > d)) return 0;
    const u32 l = (ea == p1 ? 0u : 2u) + (ld8u(eb + 2) == 11), n = ld16s(k_plist[l].n) & 0xFFFFu, e = RT_OFF(k_plist[l].at + 8 * n);
    if (n >= k_plist[l].most) return C_KFULL;
    if (g_code_line[e >> 5] || g_code_line[(e + 8) >> 5] || g_code_line[RT_OFF(k_plist[l].n) >> 5]) return C_KWATCH;
    return 0;
}

static void po_place(u32 i, u32 n, f32 size) {              /* where object i of n is */
    const u32 o = PO(i), j = below(n), k = below(20);
    f32 v[3];
    for (u32 a = 0; a < 3; a++) v[a] = rand_m(size);
    f32 rad = one_in(8) ? 0.0f : one_in(12) ? rand_m(size) : fabsf(rand_m(size * 0.2f));
    if (k < 9 && j < i) {
        const f32 rj = u2f(ld32(PO(j) + 8));
        for (u32 a = 0; a < 3; a++) v[a] = u2f(ld32(PO(j) + 0xA0 + 4 * a));
        if (k < 2 && one_in(2)) rad = -rj;                  /* the same place; the radii's sum 0 or not */
        else if (k < 5) { rad = (f32)below(64) * 0.25f; v[below(3)] += rj + rad; }      /* on the edge */
        else if (k < 7) v[below(3)] += one_in(3) ? 99.9f : one_in(2) ? 100.0f : 60.0f;  /* near enough to be aimed at, or not */
        else if (k < 9) v[below(3)] += (rj + rad) * (one_in(2) ? 0.99999f : 1.00001f);
    }
    putf(o + 8, rad);
    for (u32 a = 0; a < 3; a++) putf(o + 0xA0 + 4 * a, v[a]);
    if (one_in(16)) put32(o + (one_in(4) ? 8 : 0xA0 + 4 * below(3)), rand_odd(1 + below(4)));
}

static void case_pairs(void) {
    static const f32 k_size[] = {3.0f, 30.0f, 150.0f, 2000.0f};
    const u32 M = 0x8C000000u, n = 1 + below(PO_N), odd = one_in(3) ? 1 + below(5) : 0, so = 0xF200u + 4 * below(0x100);
    const f32 size = k_size[below(4)];
    const int empty = one_in(12);
    u32 cnt[9], wl = ~0u;
    Sh4 c;
    for (u32 i = 0; i < n; i++) {
        for (u32 o = 0; o < 0xC0; o += 4) put32(PO(i) + o, rnd());
        put16(PO(i), one_in(9) ? 0 : 1 + below(0xFFFF));
        if (one_in(3)) at(PO(i) + 0x82)[0] = 11;
        if (one_in(14)) put32(PO(i) + 12, 0);
        put32(PO(i) + 16, M | (PO(i) + 0x40)); put32(PO(i) + 0x60, M | (PO(i) + 0x80));
        po_place(i, n, size);
    }
    for (u32 i = 0; i < 9; i++) {
        cnt[i] = i == 0 ? (one_in(8) ? 0 : 1 + below(one_in(9) ? 4 : 2)) : one_in(3) ? below(2) : below(i == 1 || i == 3 ? 5 : 7);
        if (i == 8 && !one_in(4)) cnt[i] = 0;
        if (empty && i > 1) cnt[i] = 0;
        put16(k_prow[i].n, cnt[i]);
        for (u32 e = 0; e < 8; e++) put32(k_prow[i].at + 4 * e, M | PO(below(n)));
    }
    for (u32 e = 0; e < cnt[0]; e++) if (!one_in(12)) put16(ld32(k_prow[0].at + 4 * e), 0);
    put32(0x8C78C548u, ld32(ld32(ld32(k_prow[0].at) + 16) + 32));
    put32(0x8C78C54Cu, one_in(6) ? 0 : ld32(ld32(ld32(k_prow[0].at + 4) + 16) + 32));
    put16(0x8C19B3A8u, one_in(20) ? 1 + below(0xFFFF) : 0);
    rand_cpu(&c);
    c.r[15] = M | so;
    if (odd == 1) {                                         /* one bad pointer: to a record, a task, a position block */
        static const u32 k_bad[] = {0, 0x0C000000u | PO(0), 0x8C000000u | (PO(1) + 2), 0x8C00E000u, 0x04000000u, 0x8CFFFFC4u, 0xFFFFFFFCu};
        const u32 v = k_bad[below(7)], i = below(n), r = below(9);
        if (one_in(3)) put32(k_prow[r].at + 4 * below(cnt[r] + 1), v); else put32(PO(i) + (one_in(2) ? 16 : 0x60), v);
    }
    if (odd == 2) wl = (so - 1 - below(100)) >> 5;
    if (odd == 3) wl = RT_OFF(one_in(3) ? k_plist[below(4)].n : k_plist[below(4)].at + 8 * below(6)) >> 5;
    if (odd == 4) c.fpscr |= one_in(2) ? FPSCR_PR : FPSCR_SZ;
    if (odd == 5) c.r[15] = one_in(2) ? c.r[15] + 1 + below(3) : 0x0C000000u | so;
    c.idle_target = one_in(3) ? 0x8C034030u : one_in(2) ? 0x8C033F28u : 0xFFFFFFFFu;
    c.idle_stores = c.mem_stores - below(3);
    if (wl != ~0u) g_code_line[wl] = (u8)(1u << below(8));
    u32 pc = RT_PAIRS;
    for (u32 step = 0; step < 300; step++) {
        c.slice_left = one_in(8) ? (s32)below(4000) : 0x3FFFFFFF;
        int expect = odd == 2 || odd == 4 || odd == 5 ? 0 : -1;
        if (!odd && c.slice_left >= 200 && (step == 0 || c.idle_target != pc - (pc == 0x8C0341E4u || pc == 0x8C034224u ? 8u : 6u) ||
                                            c.idle_stores != c.mem_stores)) expect = 1;
        g_pm_pairs = 0;
        const s32 m = run_case("pairs", pairs_fn, pairs_model, &c, pc, expect, M_RAM | M_PAIRS);
        if (!m) { g_cell[C_KNOT]++; break; }
        g_cell[C_KPAIRS] += g_pm_pairs;
        c = g_cpu_after;
        pc = g_pc_after;
        const s32 rest = c.slice_left - m;
        if (pc == RT_PAIRS_END) { g_cell[step ? C_KEND : ld16s(0x8C19B3A8u) ? C_KNONE : C_KWHOLE]++; break; }
        const int call = pc == 0x8C0335D4u || pc == 0x8C033800u || pc == 0x8C033A10u || pc == 0x8C033DAEu || pc == 0x8C033CDCu;
        if (!call) {
            const int back = pc == 0x8C034016u || pc == 0x8C034142u || pc == 0x8C0341AEu || pc == 0x8C0341F0u || pc == 0x8C034230u || pc == 0x8C034296u;
            if (rest < RT_PAIR_MAX) g_cell[C_KSLICE]++;
            else if (back && c.idle_stores == c.mem_stores) g_cell[C_KIDLE]++;
            else bad("left at %08X for no reason", (unsigned)pc);
            break;
        }
        const u32 why = pair_reason(&c, pc, c.r[4], c.r[5]);
        if (!why) { bad("a pair that is too far apart is left to the game"); break; }
        g_cell[why]++;
        /* the game's own routine: it changes what it likes, and returns with r8 to r15 as they were */
        const u32 r = below(9), i = below(n);
        if (one_in(4)) po_place(i, n, size);
        if (one_in(4)) {                                    /* an object is gone from a row, or one more there */
            const u32 was = ld16s(k_prow[r].n) & 0xFFFFu, e = below(8);
            put16(k_prow[r].n, one_in(5) ? was + 1 : was ? was - 1 : 0);
            for (u32 x = e; x < 7; x++) put32(k_prow[r].at + 4 * x, ld32(k_prow[r].at + 4 * x + 4));
            g_cell[C_KDIES]++;
        }
        if (one_in(9)) put16(PO(i), one_in(2) ? 0 : rnd());
        if (one_in(6)) { const u32 l = below(4); put16(k_plist[l].n, k_plist[l].most - below(3)); }
        for (u32 x = 0; x < 8; x++) c.r[x] = rnd();
        for (u32 x = 0; x < 12; x++) c.fr[x] = rnd();
        c.fpul = rnd(); SET_T(&c, below(2));
        c.mem_stores += one_in(30) ? 0 : 15 + below(200);
        if (one_in(30)) { c.idle_stores = c.mem_stores; c.idle_target = c.pr - 6; }
        pc = c.pr;
        /* the way back through the mirror gives the state of a plain return; what an interrupt has left meanwhile in the
         * place where the return address was pushed stays */
        {
            static const u32 k_fn[] = {0x8C0335D4u, 0x8C033800u, 0x8C033A10u, 0x8C033DAEu, 0x8C033CDCu}, k_at[] = {36, 36, 32, 32, 28};
            u32 f = 0;
            while (k_fn[f] != g_pc_after) f++;
            const u32 w = c.r[15] - k_at[f], other = one_in(4) ? rnd() : pc ^ RT_MIRROR, want = other == (pc ^ RT_MIRROR) ? pc : other;
            Sh4 t = c;
            if (po_sane(c.r[15], M)) {
                put32(w, other);
                t.pr ^= RT_MIRROR;
                if (rt_pairs_back(&t, pc ^ RT_MIRROR) != pc || memcmp(&t, &c, sizeof t) || ld32(w) != want) bad("the way back is not a return");
                g_cell[C_KUNDER] += want != pc;
            }
        }
    }
    if (wl != ~0u) g_code_line[wl] = 0;
}

/* ==== 0x8C654DA0 ==== */
static void size_model(Sh4 *c) {        /* 0x8C654AA0: r4 to r0 */
    u32 *const r = c->r;
    OPS(3); r[0] = r[4]; SETT(r[0] == 8); if (GETT) { OPS(2); r[4] = 0; goto out; }
    OPS(2); SETT(r[0] == 16); if (GETT) { OPS(2); r[4] = 1; goto out; }
    OPS(3); r[0] = r[4]; SETT(r[0] == 32); if (GETT) { OPS(2); r[4] = 2; goto out; }
    OPS(2); SETT(r[0] == 64); if (GETT) { OPS(2); r[4] = 3; goto out; }
    OPS(3); r[3] = 128; SETT(r[4] == r[3]); if (GETT) { OPS(2); r[4] = 4; goto out; }
    OPS(3); r[2] = 256; SETT(r[4] == r[2]); if (GETT) { OPS(2); r[4] = 5; goto out; }
    OPS(3); r[1] = 512; SETT(r[4] == r[1]); if (GETT) { OPS(2); r[4] = 6; goto out; }
    OPS(3); r[3] = 1024; SETT(r[4] == r[3]); if (GETT) { OPS(1); r[4] = 7; }
out:
    OPS(2); r[0] = r[4];
}
static void head_model(Sh4 *c, u32 *pc, u32 to) {
    u32 *const r = c->r;
    (void)to;
    if (*pc != 0x8C654DA0u) return;
    OPS(9);
    for (int i = 14; i >= 8; i--) push(c, r[i]);
    push(c, c->pr);
    r[15] -= 36;
#define M(o) ld32(r[13] + (o))
#define FLAG(n, bit) (OPS(n), r[12] & (bit))
    /* r11 and r14 the second and the third word, r10 the first, r4 the first from its end part on, 8(r15) the fourth */
    OPS(25); r[13] = r[4]; r[11] = M(0x94); r[14] = M(0x98); st32(c, r[15] + 8, M(0x9C)); r[10] = M(0x90);
    for (u32 i = 0; i < 4; i++) st32(c, r[15] + 20 + 4 * i, ld32(0x8C671CA8u + 4 * i));
    r[1] = ld32(0x8C671CB0u); r[9] = 0x1FFFFFFFu; r[12] = M(0);
    if (FLAG(2, 1u)) { OPS(7); r[1] = M(20) << 29; r[11] = (r[11] & r[9]) | r[1]; }
    if (FLAG(2, 2u)) { OPS(7); r[1] = r[11] & 0xE7FFFFFFu; r[11] = r[1] | M(24) << 27; }
    r[7] = 0x04000000u;
    if (FLAG(4, 0x20u)) { OPS(5); r[1] = M(40); if (r[1]) r[11] |= r[7]; else r[11] &= 0xFBFFFFFFu; }
    r[8] = r[12] & 8u;
    if (FLAG(4, 8u)) { OPS(9); r[11] = (r[11] & 0xFDFFFFFFu) | M(32) >> 1 << 16 << 8 << 1; }
    r[6] = 0xFEFFFFFFu; st32(c, r[15] + 12, r[12] & 0x200u);
    if (FLAG(6, 0x200u)) { OPS(8); r[1] = r[11] & r[6]; r[11] = r[1] | M(64) << 24; }
    if (FLAG(2, 8u)) { OPS(8); r[11] = (r[11] & 0xFF7FFFFFu) | (M(32) & 1u) << 23; }
    st32(c, r[15] + 4, r[12] & 0x00800000u);
    if (FLAG(5, 0x00800000u)) { OPS(7); r[1] = r[11] & 0xFFBFFFFFu; r[11] = r[1] | M(16) << 22; }
    if (FLAG(3, 0x04000000u)) {
        OPS(4); r[1] = M(0xB4);
        if (r[1]) { OPS(3); r[11] |= 0x00100000u; } else { OPS(2); r[1] = 0xFFEFFFFFu; r[11] &= r[1]; }
    }
    /* how to blend: the source, then the target */
    r[5] = 0xE3FFFFFFu; r[4] = r[14] & r[9];
    if (FLAG(6, 0x40u)) {
        OPS(4); r[0] = M(44); r[1] = 12;
        if (r[0] < r[1]) {
            OPS(6); r[1] = r[0] << 1;
            switch (r[0]) {
            case 0: OPS(8); r[4] |= 0xA0000000u; r[14] = (r[4] & r[5]) | 0x10000000u; break;
            case 1: OPS(7); r[4] |= 0x80000000u; r[14] = (r[4] & r[5]) | 0x14000000u; break;
            case 2: OPS(5); r[14] = 0xC0000000u | r[4]; break;
            case 3: OPS(5); r[14] = 0x40000000u | r[4]; break;
            case 4: OPS(5); r[14] = 0xE0000000u | r[4]; break;
            case 5: OPS(5); r[14] = 0x60000000u | r[4]; break;
            case 6: OPS(5); r[14] = 0xA0000000u | r[4]; break;
            case 8: OPS(5); r[14] = 0x80000000u | r[4]; break;
            case 10: OPS(3); r[14] = 0x20000000u | r[4]; break;
            case 11: OPS(1); r[14] = r[4]; break;
            default: break;
            }
        }
    }
    if (FLAG(3, 0x80u)) {
        OPS(9); st32(c, r[15], r[14] & r[9]); r[4] = r[14] & r[5]; r[0] = M(48); r[1] = 12;
        if (r[0] < r[1]) {
            OPS(6); r[1] = r[0] << 1;
            switch (r[0]) {
            case 0: OPS(9); r[4] = ld32(r[15]) | 0xA0000000u; r[14] = (r[4] & r[5]) | 0x10000000u; break;
            case 1: OPS(8); r[4] = ld32(r[15]) | 0x80000000u; r[14] = (r[4] & r[5]) | 0x14000000u; break;
            case 2: OPS(5); r[14] = 0x18000000u | r[4]; break;
            case 4: OPS(5); r[14] = 0x1C000000u | r[4]; break;
            case 6: OPS(5); r[14] = 0x14000000u | r[4]; break;
            case 7: OPS(5); r[14] = 0x0C000000u | r[4]; break;
            case 8: OPS(5); r[14] = 0x10000000u | r[4]; break;
            case 9: OPS(3); r[14] = 0x08000000u | r[4]; break;
            case 10: OPS(3); r[14] = r[4] | r[7]; break;
            case 11: OPS(1); r[14] = r[4]; break;
            default: break;
            }
        }
    }
    r[4] = 0x01000000u; r[5] = 0x02000000u;
    if (FLAG(5, 0x01000000u)) { OPS(5); r[1] = M(52); if (r[1]) r[14] |= r[5]; else r[14] &= 0xFDFFFFFFu; }
    if (FLAG(2, 0x02000000u)) { OPS(4); if (M(56)) { OPS(1); r[14] |= r[4]; } else r[14] &= r[6]; }
    r[5] = 3;
    if (FLAG(4, 0x100u)) { OPS(8); r[4] = M(60) & r[5]; r[14] = (r[14] & 0xFF3FFFFFu) | r[4] << 22; }
#define ONE_BIT(flag, o, bit) \
    if (FLAG(3, flag)) { \
        OPS(4); r[1] = M(o); \
        if (r[1]) { OPS(3); r[14] |= (bit); } else { OPS(2); r[1] = ~(u32)(bit); r[14] &= r[1]; } \
    }
    ONE_BIT(0x40000u, 100, 0x00200000u)
    ONE_BIT(0x400u, 68, 0x00100000u)
    ONE_BIT(0x800u, 72, 0x00080000u)
    r[6] = 0x1000u;
    if (FLAG(4, 0x1000u)) { OPS(8); r[1] = r[14] & 0xFFFE7FFFu; r[14] = r[1] | M(76) << 15; }
    if (FLAG(3, 0x2000u)) { OPS(8); r[1] = r[14] & 0xFFF9FFFFu; r[14] = r[1] | M(80) << 16 << 1; }
    if (FLAG(3, 0x4000u)) { OPS(13); r[1] = 13; r[4] = ld32(r[15] + 20 + (M(84) << 2)); r[14] = (r[14] & 0xFFFF9FFFu) | r[4] << r[1]; }
    if (FLAG(3, 0x8000u)) { OPS(6); r[1] = M(88); if (r[1]) r[14] |= r[6]; else r[14] &= 0xFFFFEFFFu; }
    if (FLAG(3, 0x10000u)) { OPS(11); r[4] = M(92) & 15u; if (!r[4]) { OPS(1); r[4] = 4; } r[14] = (r[14] & 0xFFFFF0FFu) | r[4] << 8; }
    if (FLAG(3, 0x20000u)) { OPS(10); r[4] = M(96) & r[5]; r[14] = (r[14] & 0xFFFFFF3Fu) | r[4] << 6; }
    /* the texture's size */
    OPS(4); SETT((s32)M(32) >> 1 == 1);
    if (GETT) {
        OPS(4);
        if (M(108)) {
            const u32 pr = c->pr;
            OPS(5); r[14] &= ~0x38u; r[4] = ld32(M(108) + 12); c->pr = 0x8C655256u; size_model(c);
            OPS(10); r[14] |= r[0] << 3; st32(c, r[15], r[14]); r[14] &= ~7u; r[4] = ld32(M(108) + 16); c->pr = 0x8C65526Au; size_model(c);
            OPS(1); r[14] |= r[0];
            (void)pr;                   /* (taken back from the stack at the end) */
        }
    }
    /* its format and address */
    OPS(5); SETT((s32)M(32) >> 1 == 1); r[5] = 16;
    if (!GETT) OPS(2);
    else {
        OPS(4);
        const u32 tex = M(108);
        if (tex) {
            OPS(30);
            r[7] = ld32(r[15] + 8) & 0x7FFFFFFFu; r[6] = ld32(tex + 24); r[7] |= (r[6] & 1u) << 31; r[7] &= 0xBFFFFFFFu;
            r[7] |= (r[6] & 8u) << 27; r[7] &= 0xC7FFFFFFu; r[4] = r[7] | (ld32(tex + 8) & 0x38000000u); r[7] = r[4] & 0x38000000u;
            int pal = r[7] == 0x28000000u;
            if (!pal) { OPS(3); r[1] = 0x30000000u; pal = r[7] == r[1]; }
            if (pal) { OPS(9); r[6] = r[4] & 0xF81FFFFFu; r[6] |= (M(104) & 63u) << 21; }
            else {
                OPS(19); r[4] &= 0xFBFFFFFFu; st32(c, r[15] + 16, tex); r[7] = ld32(tex + 24); r[0] = ~(r[7] & 4u) & 4u;
                r[7] = (r[7] & r[5]) << 21; r[4] |= r[0] << 24; r[6] = (r[4] & 0xFDFFFFFFu) | r[7];
            }
            OPS(9); r[6] &= 0xFFE00000u; r[1] = ld32(tex + 28) >> 2 >> 1; r[6] |= r[1]; st32(c, r[15] + 8, r[6]);
        }
    }
    /* the first word */
    if (FLAG(3, 0x00100000u)) {
        OPS(9); r[4] = M(4);
        if (r[4] == 0 || r[4] == 1) { OPS(4); r[10] = 0x80000000u | (r[10] & r[9]); }
        if (r[4] == 2) { OPS(3); r[9] &= r[10]; r[10] = 0xA0000000u | r[9]; }
    }
    if (FLAG(3, 0x00200000u)) { OPS(7); r[1] = r[10] & 0xF8FFFFFFu; r[10] = r[1] | M(8) << 24; }
    r[10] |= 0x00800000u; r[6] = r[10] & 0xFFF3FFFFu;
    if (FLAG(7, 0x08000000u)) { OPS(3); r[4] = M(0xB8); } else { OPS(2); r[4] = ld32(0x8C8A2E70u); }
    r[4] = r[4] << 18 | r[6];
    if (FLAG(6, 0x10000000u)) { OPS(7); r[1] = r[4] & 0xFFFCFFFFu; r[4] = r[1] | M(0xBC) << 16; }
    OPS(7); r[6] = r[4] & 0xFFFFFF3Fu; r[4] = r[6];
    if (M(160) & 0x60000000u) { OPS(3); if (M(8) & 1u) { OPS(3); r[4] |= 64u; } else OPS(1); } else OPS(1);
    if (FLAG(2, 0x10u)) {
        OPS(3);
        if (M(36) & 1u) {
            OPS(14); r[5] = (r[4] & 0xFFFFFF7Fu) | M(36) << 7; r[1] = 0x8C67BF4Cu; r[4] = (r[5] & (u32)-65) | ld32(r[1]) << 6;
        }
    }
    if (FLAG(3, 0x00400000u)) { OPS(7); r[1] = r[4] & (u32)-49; r[4] = r[1] | M(12) << 4; }
    if (FLAG(2, 8u)) { OPS(17); r[4] = (r[4] & (u32)-9) | M(32) >> 1 << 3; r[4] = (r[4] & (u32)-3) | (M(32) & 1u) << 1; }
    OPS(3);
    if (ld32(r[15] + 12)) { OPS(4); if (M(64)) { OPS(3); r[4] |= 4u; } else { OPS(2); r[1] = (u32)-5; r[4] &= r[1]; } }
    OPS(3); SETT(ld32(r[15] + 4) == 0);
    if (!GETT) { OPS(4); r[4] = (r[4] & (u32)-2) | M(16); }
    OPS(24); r[3] = 0xFFD00000u; r[11] &= r[3]; st32(c, r[13] + 0x94, r[11]); st32(c, r[13] + 0x98, r[14]); r[4] &= 0xE78F00FFu;
    r[2] = ld32(r[15] + 8); st32(c, r[13] + 0x9C, r[2]); st32(c, r[13] + 0x90, r[4]); r[0] = 0;
    r[15] += 36; c->pr = pop(c);
    for (int i = 8; i <= 14; i++) r[i] = pop(c);
    *pc = c->pr;
#undef ONE_BIT
#undef FLAG
#undef M
}
static u64 g_short;                     /* calls answered by the short forms */
static s32 head_fn(Sh4 *c, s32 left, u32 *pc) {
    s32 n = rt_head(c, left);
    if (n) g_short++; else n = rt_head_any(c, left);
    if (n) *pc = c->pr;
    return n;
}

static u32 k_flag[27];                  /* the bits of the flags that the build asks about */
static u32 g_alone, g_pair[27], g_size[2], g_place[2];

/* a place for the state or the texture (n bytes of it are read), and whether it must be declined */
static u32 head_place(u32 n, int *odd, int *low, int *end) {
    u32 a = A0 + 4 * below((A1 - A0 - n) / 4);
    *low = *end = 0;
    if (one_in(24)) { a = RAM_SIZE - 192u + (one_in(2) ? 0 : 4 + 4 * below(40)); *end = a == RAM_SIZE - 192u; *odd |= !*end; }
    if (one_in(3)) { *low = 1; return 0x0C000000u + a; }
    if (one_in(40)) { static const u32 m[] = {0xAC000000u, 0x4C000000u, 0x8D000000u, 0x88000000u, 0u}; *odd = 1; return m[below(5)] + a; }
    return 0x8C000000u + a;
}

static void case_head(void) {
    Sh4 c;
    if (!k_flag[0]) for (u32 i = 0, m = 0x1FF7FFFBu; m; m &= m - 1u) k_flag[i++] = m & (0u - m);
    rand_cpu(&c);
    int odd = 0, low, end, lowt, endt;
    const u32 ctx = head_place(192, &odd, &low, &end), S = 0x8C000000u + L0 + 0x80u + 4 * below((L1 - L0 - 0x80u) / 4 + 1);
    int nt = 0;
    const u32 tex = head_place(32, &nt, &lowt, &endt);
    for (u32 i = 0; i < 48; i++) put32(ctx + 4 * i, rnd());
    /* the flags: as the sprites send them, one alone, two, many */
    u32 f, alone = 32, p0 = 0, p1 = 0;
    const u32 k = below(8);
    if (k < 2) { static const u32 m[] = {0x80u, 0x40u, 0x100u, 0x4000u}; f = m[below(4)]; }
    else if (k < 4) f = k_flag[alone = below(27)];
    else if (k < 7) { p0 = below(27); p1 = below(27); f = k_flag[p0] | k_flag[p1]; }
    else { f = rnd(); if (one_in(3)) f &= rnd(); if (one_in(9)) f = 0; }
    if (one_in(30)) f |= 0x80000u;                                      /* (a bit nobody asks about) */
    put32(ctx, f);
    /* the items: mostly in their range, at times 0, at times anything */
    for (u32 o = 4; o <= 104; o += 4) if (!one_in(4)) put32(ctx + o, one_in(3) ? 0 : below(o == 44 || o == 48 ? 14 : 8));
    for (u32 o = 0xB4; o <= 0xBC; o += 4) if (!one_in(4)) put32(ctx + o, below(4));
    const u32 part = below(3), mode = part ? one_in(8) ? rnd() : one_in(2) ? below(2) : 4 + below(4) : 2 + below(2);
    put32(ctx + 32, mode);
    if (!one_in(5)) put32(ctx + 160, rnd() & 0x9FFFFFFFu);
    if (!one_in(5)) put32(ctx + 84, below(4));
    const int in_tex = (s32)mode >> 1 == 1, null = in_tex && one_in(6);
    put32(ctx + 108, null ? 0 : tex);
    static const u32 k_size[] = {8, 16, 32, 64, 128, 256, 512, 1024};
    if (in_tex && !null && !nt) {
        for (u32 i = 0; i < 8; i++) put32(tex + 4 * i, rnd());
        if (one_in(2)) put32(tex + 8, one_in(2) ? 0x28000000u : 0x30000000u);
        for (u32 i = 0; i < 2; i++) {
            const u32 s = below(9);
            if (s < 8) { put32(tex + 12 + 4 * i, k_size[s]); g_size[i] |= 1u << s; }
            else { put32(tex + 12 + 4 * i, one_in(2) ? below(2100) : k_size[below(8)] >> (one_in(2) ? 8 : 0) << 1); g_cell[C_HODDSIZE]++; }
        }
        put32(ctx, f); put32(ctx + 32, mode); put32(ctx + 108, tex);    /* (it may lie over the state) */
    }
    /* the tables */
    for (u32 i = 0; i < 4; i++) put32(0x8C671CA8u + 4 * i, one_in(6) ? rnd() : below(4));
    put32(0x8C8A2E70u, one_in(6) ? rnd() : below(4));
    put32(0x8C67BF4Cu, one_in(6) ? rnd() : below(2));
    c.r[4] = ctx; c.r[15] = S;
    if (one_in(60)) { odd = 1; c.r[4] += 1 + below(3); }
    if (one_in(60)) { odd = 1; if (one_in(2)) c.r[15] += 1 + below(3); else c.r[15] ^= one_in(2) ? 0x80000000u : 0x00100000u; }
    if (one_in(60)) { odd = 1; c.r[4] = 0x8C000000u + L0 - 4 * below(64); }         /* under the stack */
    if (nt && in_tex && !null) odd = 1;
    if (!odd && f & 0x4000u && ld32(ctx + 84) > 3) { odd = 1; g_cell[C_HFILTER]++; }
    /* a watched line under what is written, or right beside it */
    u32 wl = ~0u;
    if (!odd && one_in(5)) {
        const u32 lo = one_in(2) ? RT_OFF(S) - 68u : RT_OFF(ctx) + 0x90u, n = lo == RT_OFF(S) - 68u ? 68u : 16u;
        const int beside = one_in(2);
        wl = beside ? one_in(2) ? (lo >> 5) - 1u : ((lo + n - 1u) >> 5) + 1u : (lo + 4 * below(n / 4)) >> 5;
        if (wl >= RAM_SIZE >> 5) wl = ~0u;
        else { if (!beside) odd = 1; g_cell[beside ? C_HBESIDE : C_HWATCH]++; g_code_line[wl] = (u8)(1u << below(8)); }
    }
    c.slice_left = 0x3FFFFFFF;
    /* how long the call is, by the model */
    Sh4 m = c;
    u32 pc = 0x8C654DA0u;
    g_count = 0;
    if (!odd) { img_take(&g_model, M_HEAD, 0); head_model(&m, &pc, 0); img_put(&g_model, M_HEAD, 0); }
    const u32 full = g_count;
    int expect = !odd;
    if (!odd && one_in(4)) { c.slice_left = (s32)full; g_cell[C_HEXACT]++; }
    else if (!odd && one_in(4)) { c.slice_left = (s32)below(full); expect = 0; g_cell[C_HCUT]++; }
    else if (!odd) c.slice_left = one_in(4) ? long_slice(full) : (s32)full + 300;
    const u64 was = g_short;
    const s32 n = run_case("head", head_fn, head_model, &c, 0x8C654DA0u, expect, M_HEAD);
    if (wl != ~0u) g_code_line[wl] = 0;
    g_cell[C_HOTHER] += odd;
    if (!n || !expect) return;
    if ((u32)n != full) bad("head: %d instructions, not %u", (int)n, (unsigned)full);
    g_cell[C_HSHORT] += g_short != was;
    if (alone < 32 && f == k_flag[alone]) g_alone |= 1u << alone;
    if (k >= 4 && k < 7 && f == (k_flag[p0] | k_flag[p1])) { g_pair[p0] |= 1u << p1; g_pair[p1] |= 1u << p0; }
    g_cell[C_HMANY] += k == 7;
    g_cell[C_HNOTEX] += !in_tex; g_cell[C_HNULL] += null; g_cell[C_HLOW] += low; g_cell[C_HEND] += end;
    if (in_tex && !null) {
        const u32 t = ld32(tex + 8) & 0x38000000u;
        g_cell[t == 0x28000000u ? C_HPAL5 : t == 0x30000000u ? C_HPAL6 : C_HTEX]++;
        (void)lowt; (void)endt;
    }
    if (ld32(ctx + 160) & 0x60000000u) { g_cell[C_HVOL]++; g_cell[C_HVOLBIT] += ld32(ctx + 8) & 1u; }
    u32 pairs = 0;
    for (u32 i = 0; i < 27; i++) pairs += (g_pair[i] | 1u << i) == 0x7FFFFFFu;
    g_cell[C_HALONE] += g_alone == 0x7FFFFFFu; g_cell[C_HPAIR] += pairs == 27; g_cell[C_HSIZE] += g_size[0] == 255 && g_size[1] == 255;
}

/* ==== 0x8C655560 ==== */
static void copy_model(Sh4 *c, u32 *pc, u32 to) {
    u32 *const r = c->r, *const fr = c->fr;
    const u32 B = 0x8C8A31D8u, D = 0x8C67BF54u;
    (void)to;
    if (*pc != 0x8C655560u) return;
    OPS(17); push(c, r[14]); r[6] = B; r[7] = 0x20000000u; st32(c, B, ld32(r[4] + 0x90)); st32(c, B + 16, ld32(r[4] + 0x94));
    st32(c, B + 20, ld32(r[4] + 0x98));
    if (!(ld32(B) >> 24 & 7u)) { OPS(7); r[2] = (ld32(B + 20) & 0x03FFFFFFu) | r[7]; st32(c, B + 20, r[2]); }
    OPS(87); st32(c, B + 24, ld32(r[4] + 0x9C));
    for (u32 i = 0; i < 8; i++) { fr[3] = ld32(r[4] + 112 + 4 * i); st32(c, B + 32 + 4 * i, fr[3]); }
    st32(c, B + 64, ld32(r[4] + 160));
    const u32 w = ld32(B);
    u32 k = 0;
    static const struct { u32 bit, to; } k_bits[] = {{0x20000000u, 32}, {0x01000000u, 16}, {0x40u, 8}, {0x20u, 4}, {0x10u, 2}, {4u, 1}};
    for (u32 i = 0; i < 6; i++) if (w & k_bits[i].bit) k += k_bits[i].to;
    r[5] = r[4] = D; r[3] = ld32(0x8C67BF94u + 4 * k); st32(c, 0x8C8A3248u, r[3]); st32(c, r[4], ld32(B));
    r[7] = 0x8C8A3328u; r[2] = (ld32(B) & 0x07000000u) >> 24; SETT(!(r[2] & 1u)); st32(c, r[7], r[2]); r[4] += 4;
    if (!GETT) { OPS(6); r[1] = ld32(B + 64); st32(c, r[4], r[1]); r[4] += 28; }
    else {
        OPS(13); r[14] = B + 16; r[1] = 0x8C8A3248u;
        for (u32 i = 0; i < 3; i++) { r[2] = ld32(B + 16 + 4 * i); st32(c, r[4], r[2]); r[4] += 4; }
        r[0] = ld32(r[1]); SETT(r[0] == 0); OPS(2);
        if (GETT) { OPS(2); r[4] += 16; goto end; }
        OPS(2); SETT(r[0] == 1);
        if (GETT) {
            OPS(18); r[2] = r[14]; r[1] = B + 44;
            for (u32 i = 0; i < 4; i++) { r[0] = ld32(B + 32 + 4 * i); st32(c, r[4], r[0]); r[4] += 4; }
            goto end;
        }
        OPS(2); SETT(r[0] == 2);
        if (GETT) {
            OPS(31); r[2] = r[14] + 16; r[1] = B + 60; r[4] += 16;
            for (u32 i = 0; i < 8; i++) { r[0] = ld32(B + 32 + 4 * i); st32(c, r[4], r[0]); r[4] += 4; }
            goto end;
        }
        OPS(2); SETT(r[0] == 3);
        if (GETT) { OPS(9); st32(c, r[4], ld32(B + 68)); r[2] = ld32(B + 72); st32(c, r[4] + 4, r[2]); r[4] += 16; goto end; }
        OPS(2); SETT(r[0] == 4);
        if (GETT) {
            OPS(45); st32(c, r[4], ld32(B + 68)); r[2] = ld32(B + 72); st32(c, r[4] + 4, r[2]); r[4] += 16;
            for (u32 i = 0; i < 4; i++) { st32(c, r[4], ld32(B + 32 + 4 * i)); r[4] += 4; }
            for (u32 i = 0; i < 4; i++) { r[1] = ld32(B + 80 + 4 * i); st32(c, r[4], r[1]); r[4] += 4; }
            goto end;
        }
        OPS(2); SETT(r[0] == 16);
        if (!GETT) { OPS(2); goto end; }
        OPS(65); fr[4] = ld32(0x8C655820u);
        for (u32 j = 0; j < 2; j++) {
            for (u32 i = 0; i < 4; i++) {
                volatile f32 x = u2f(ld32(B + 32 + 16 * j + 4 * i)), y = F(4), z = x * y;
                fr[3] = canon(z); c->fpul = ftrc_ref((f64)F(3)); r[0] = c->fpul << (24 - 8 * i); r[1] = i ? r[1] | r[0] : r[0];
            }
            st32(c, r[4], r[1]); r[4] += j ? 12 : 4;
        }
    }
end:
    OPS(8); r[3] = ld32(r[7]); r[4] -= r[5]; r[6] = 0x8C8A32B4u; r[0] = 0; st32(c, r[6], r[3]); st32(c, r[6] + 4, r[4]); r[14] = pop(c);
    *pc = c->pr;
}
static s32 copy_fn(Sh4 *c, s32 left, u32 *pc) {
    s32 n = rt_hcopy(c, left);
    if (n) g_short++; else n = rt_hcopy_any(c, left);
    if (n) *pc = c->pr;
    return n;
}

static void case_copy(void) {
    static const u32 k_kind[] = {0, 1, 2, 3, 4, 16, 255, 5};
    Sh4 c;
    rand_cpu(&c);
    int odd = 0, low, end, over = 0;
    u32 ctx = head_place(192, &odd, &low, &end);
    const u32 S = 0x8C000000u + L0 + 0x80u + 4 * below((L1 - L0 - 0x80u) / 4 + 1);
    for (u32 i = 0; i < 0x40; i++) put32(0x8C8A31C0u + 4 * i, rnd());
    if (!odd && one_in(10)) {           /* the state over the words written, or right beside them */
        const int par = one_in(2);
        const u32 lo = par ? 0x67BF54u : 0x8A31D8u, hi = par ? 0x67BF94u : 0x8A332Cu;
        over = !one_in(3);
        ctx = 0x8C000000u + (over ? lo - 160u + 4 * below((hi - lo + 160u) / 4) : one_in(2) ? lo - 164u : hi);
        odd = over; low = end = 0;
        g_cell[over ? C_COVER : C_CBESIDE]++;
    }
    for (u32 i = 0; i < 48; i++) put32(ctx + 4 * i, rnd());
    const u32 place = below(64), list = one_in(3) ? 0 : one_in(3) ? below(8) : 2 * below(4);
    u32 w = rnd() & ~0x27000074u;
    w |= list << 24;
    if (place & 32) w |= 0x20000000u;
    if (place & 8) w |= 0x40u;
    if (place & 4) w |= 0x20u;
    if (place & 2) w |= 0x10u;
    if (place & 1) w |= 4u;
    put32(ctx + 0x90, w);
    const u32 at_ = (place & 47u) | (list & 1u) << 4;
    const int kinds = 0x67BF94u + 256u > RT_OFF(ctx) && RT_OFF(ctx) + 192u > 0x67BF94u;    /* (the state over the table) */
    for (u32 i = 0; i < 8; i++) {       /* the colours: 0 to 1, at times anything */
        const u32 kind = below(12);
        put32(ctx + 112 + 4 * i, kind < 8 ? f2u((f32)below(1000001) / 1000000.0f) : kind < 10 ? f2u(rand_m(3.0f)) : kind == 10 ? rand_odd(1 + below(4)) : rnd());
    }
    const u32 kind = one_in(12) ? rnd() : k_kind[one_in(2) ? below(2) : below(8)];
    if (!kinds) put32(0x8C67BF94u + 4 * at_, kind);
    const u32 is = ld32(0x8C67BF94u + 4 * at_);
    c.r[4] = ctx; c.r[15] = S;
    if (one_in(60)) { odd = 1; c.r[4] += 1 + below(3); }
    if (one_in(60)) { odd = 1; if (one_in(2)) c.r[15] += 1 + below(3); else c.r[15] ^= one_in(2) ? 0x80000000u : 0x00100000u; }
    if (one_in(60)) { odd = 1; c.r[4] = 0x8C000000u + L0 - 4 * below(64); }
    if (one_in(40)) {
        if (one_in(2)) { c.fpscr |= FPSCR_SZ; odd = 1; g_cell[C_CMODE]++; }
        else { c.fpscr |= FPSCR_PR; if (!(list & 1u) && is == 16u) { odd = 1; g_cell[C_CMODE]++; } }
    }
    u32 wl = ~0u;
    if (!odd && one_in(5)) {            /* a watched line under one of the words written */
        static const u32 k_at[] = {0x8A31D8u, 0x8A31E8u, 0x8A31F0u, 0x8A31F8u, 0x8A3200u, 0x8A3214u, 0x8A3218u, 0x8A3248u, 0x8A32B4u, 0x8A32B8u,
                                   0x8A3328u, 0x67BF54u, 0x67BF60u, 0x67BF70u, 0x67BF80u, 0x67BF90u};
        wl = (one_in(4) ? RT_OFF(S) - 4u : k_at[below(16)]) >> 5;
        g_code_line[wl] = (u8)(1u << below(8));
        odd = 1;
        g_cell[C_CWATCH]++;
    }
    c.slice_left = 0x3FFFFFFF;
    Sh4 m = c;
    u32 pc = 0x8C655560u;
    g_count = 0;
    if (!odd) { img_take(&g_model, M_HEAD, 0); copy_model(&m, &pc, 0); img_put(&g_model, M_HEAD, 0); }
    const u32 full = g_count;
    int expect = !odd;
    if (!odd && one_in(4)) { c.slice_left = (s32)full; g_cell[C_CEXACT]++; }
    else if (!odd && one_in(4)) { c.slice_left = (s32)below(full); expect = 0; g_cell[C_CCUT]++; }
    else if (!odd) c.slice_left = one_in(4) ? long_slice(full) : (s32)full + 300;
    const u64 was = g_short;
    const s32 n = run_case("copy", copy_fn, copy_model, &c, 0x8C655560u, expect, M_HEAD);
    if (wl != ~0u) g_code_line[wl] = 0;
    if (!n || !expect) return;
    if ((u32)n != full) bad("copy: %d instructions, not %u", (int)n, (unsigned)full);
    g_cell[C_CSHORT] += g_short != was; g_cell[C_COPAQUE] += !list; g_cell[C_CLOW] += low;
    if (list & 1u) g_cell[C_CODD]++;
    else g_cell[is == 0 ? C_CK0 : is == 1 ? C_CK1 : is == 2 ? C_CK2 : is == 3 ? C_CK3 : is == 4 ? C_CK4 : is == 16 ? C_CK16 : C_CKELSE]++;
    g_place[at_ >> 5] |= 1u << (at_ & 31u);
    g_cell[C_CPLACE] += g_place[0] == ~0u && g_place[1] == ~0u;
}

/* ==== 0x8C63FA28, 0x8C63FA58, 0x8C605568 ==== */
static void state_model(Sh4 *c, u32 *pc, u32 to) {
    u32 *const r = c->r;
    const u32 P = 0x8C88FBF4u;
    if (*pc == 0x8C605568u) {
        OPS(6); push(c, r[14]); r[0] = r[5]; push(c, c->pr); r[1] = 12; SETT(r[0] >= r[1]);
        if (!GETT) {                            /* a table of ways, which give r5 its own number */
            const u32 i = r[0];
            OPS(6); SETT(r[0] >> 31); r[0] <<= 1; r[1] = r[0]; r[0] = 0x18 + 4 * i;
            OPS(i == 11 ? 1 : 2); r[5] = i;
        }
        OPS(4); r[14] = P; SETT(r[4] == 0); r[0] = r[4];
        if (GETT) { OPS(5); r[3] = 0x40; st32(c, ld32(P), r[3]); r[2] = ld32(P); st32(c, r[2] + 44, r[5]); }
        OPS(2); SETT(r[0] == 1);
        if (GETT) { OPS(5); r[3] = 0x80; st32(c, ld32(P), r[3]); r[2] = ld32(P); st32(c, r[2] + 48, r[5]); }
        OPS(3); r[3] = 0x8C654DA0u; c->pr = 0x8C6055ECu; r[4] = ld32(P);
    } else if (*pc == 0x8C63FA28u || *pc == 0x8C63FA58u) {
        OPS(12); push(c, r[14]); r[14] = P; r[2] = 0x100; push(c, c->pr); r[3] = ld32(P); st32(c, r[3], r[2]);
        r[2] = *pc == 0x8C63FA28u ? 2 : 0; r[3] = ld32(P); st32(c, r[3] + 60, r[2]);
        r[3] = 0x8C654DA0u; c->pr = *pc + 24; r[4] = ld32(P);
    } else return;
    *pc = 0x8C654DA0u;
    head_model(c, pc, to);
    OPS(5); c->pr = pop(c); r[2] = 0x8C655560u; r[4] = ld32(P); r[14] = pop(c);
    *pc = 0x8C655560u;
    copy_model(c, pc, to);
}
static s32 state_fn(Sh4 *c, s32 left, u32 *pc) {
    c->pc = *pc;
    const s32 n = rt_state(c, left);
    if (n) *pc = c->pr;
    return n;
}
static u32 g_way[2];

static void case_state(void) {
    static const u32 k_kind[] = {2, 3, 4, 16, 255, 5};
    Sh4 c;
    rand_cpu(&c);
    int odd = 0;
    const u32 ctx = 0x8C88F774u, S = 0x8C000000u + L0 + 0x80u + 4 * below((L1 - L0 - 0x80u) / 4 + 1), which = below(4);
    const u32 pc0 = which == 0 ? 0x8C63FA28u : which == 1 ? 0x8C63FA58u : 0x8C605568u;
    for (u32 i = 0; i < 48; i++) put32(ctx + 4 * i, rnd());
    for (u32 i = 0; i < 0x40; i++) put32(0x8C8A31C0u + 4 * i, rnd());
    put32(0x8C88FBF4u, ctx);
    put32(ctx + 32, one_in(3) ? below(2) : one_in(6) ? 0x100u << below(24) | (2 + below(2)) : 4 + below(200));
    put32(ctx + 108, 0x8C000000u + A0);
    if (!one_in(4)) put32(ctx + 160, rnd() & 0x9FFFFFFFu);
    /* the first word: which list, which place in the table of kinds; bit 6 comes from the second volume */
    const u32 list = one_in(4) ? 0 : one_in(12) ? 1 + 2 * below(4) : 2 * below(4);
    put32(ctx + 0x90, (rnd() & ~0x07000000u) | list << 24);
    for (u32 i = 0; i < 64; i++) put32(0x8C67BF94u + 4 * i, one_in(16) ? k_kind[below(6)] : below(2));
    for (u32 i = 0; i < 4; i++) put32(0x8C671CA8u + 4 * i, one_in(6) ? rnd() : below(4));
    put32(0x8C8A2E70u, one_in(20) ? rnd() : below(4));
    c.r[15] = S;
    if (which >= 2) {
        c.r[4] = which - 2; c.r[5] = below(12);
        if (one_in(20)) {
            const u32 k = below(3), more = 0x100u << below(24);         /* (just too large, any, or right in its low bits alone) */
            if (one_in(2)) c.r[4] = k == 0 ? 2 + below(3) : k == 1 ? rnd() | 2u : c.r[4] | more;
            else c.r[5] = k == 0 ? 12 + below(3) : k == 1 ? rnd() | 0x80000000u : c.r[5] | more;
            odd = 1; g_cell[C_XNUMBER]++;
        }
    }
    if (one_in(60)) { odd = 1; if (one_in(2)) c.r[15] += 1 + below(3); else c.r[15] ^= one_in(2) ? 0x80000000u : 0x00100000u; }
    if (one_in(40)) { odd = 1; c.fpscr |= FPSCR_SZ; g_cell[C_XMODE]++; }
    if (one_in(40)) { odd = 1; put32(ctx + 32, 2 + below(2)); g_cell[C_XTEX]++; }
    if (one_in(40)) { odd = 1; put32(0x8C88FBF4u, one_in(3) ? 0x0C88F774u : 0x8C000000u + A0 + 4 * below(64)); g_cell[C_XPLACE]++; }
    /* a watched line under one of the words written, or beside them (then it may answer or not) */
    static const u32 k_at[] = {0x88F774u, 0x88F7A0u, 0x88F7A4u, 0x88F7B0u, 0x88F804u, 0x88F810u, 0x8A31D8u, 0x8A31E8u, 0x8A31F0u, 0x8A31F8u,
                               0x8A3200u, 0x8A3214u, 0x8A3218u, 0x8A3248u, 0x8A32B4u, 0x8A32B8u, 0x8A3328u, 0x67BF54u, 0x67BF60u, 0x67BF70u};
    u32 wl = ~0u;
    int may = 0;
    if (!odd && one_in(5)) {
        wl = (one_in(4) ? RT_OFF(S) - 4u - 4 * below(19) : k_at[below(20)]) >> 5;
        if (one_in(3)) {
            wl = one_in(2) ? (RT_OFF(S) - 76u) >> 5 : 0x88F774u >> 5;
            wl = one_in(2) ? wl - 1u : wl == 0x88F774u >> 5 ? 0x88F800u / 32 + 1u : ((RT_OFF(S) - 1u) >> 5) + 1u;
            may = 1;
        } else odd = 1;
        g_cell[may ? C_XBESIDE : C_XWATCH]++;
        g_code_line[wl] = (u8)(1u << below(8));
    }
    c.slice_left = 0x3FFFFFFF;
    Sh4 m = c;
    u32 pc = pc0, is_list = 0, kind = 0;
    g_count = 0;
    if (!odd) {
        img_take(&g_model, M_HEAD, 0);
        state_model(&m, &pc, 0);
        is_list = ld32(0x8C8A3328u); kind = ld32(0x8C8A3248u);
        img_put(&g_model, M_HEAD, 0);
        if (is_list & 1u) { odd = 1; g_cell[C_XLIST]++; }
        else if (kind > 1u) { odd = 1; g_cell[C_XKIND]++; }
    }
    const u32 full = g_count;
    int expect = odd ? 0 : may ? -1 : 1;
    if (!odd && one_in(4)) { c.slice_left = 420; g_cell[C_XEXACT]++; }
    else if (!odd && one_in(4)) { c.slice_left = (s32)below(full); expect = 0; g_cell[C_XCUT]++; }
    else if (!odd && one_in(8)) { c.slice_left = (s32)full; expect = -1; }
    else if (!odd) c.slice_left = 420 + (one_in(4) ? k_more[below(4)] : 300);
    const s32 n = run_case("state", state_fn, state_model, &c, pc0, expect, M_HEAD);
    if (wl != ~0u) g_code_line[wl] = 0;
    if (!n || !expect) return;
    if ((u32)n != full) bad("state: %d instructions, not %u", (int)n, (unsigned)full);
    if (which < 2) g_cell[which ? C_XFOG : C_XNOFOG]++;
    else { g_way[which - 2] |= 1u << c.r[5]; g_cell[which == 2 ? C_XSRC : C_XDST] += g_way[which - 2] == 0xFFFu; }
    g_cell[C_XOPAQUE] += !is_list; g_cell[kind ? C_XK1 : C_XK0]++;
    if (ld32(ctx + 160) & 0x60000000u) { g_cell[C_XVOL]++; g_cell[C_XVOLBIT] += ld32(ctx + 8) & 1u; }
}

/* ==== 0x8C63EEB4 ==== */
/* a store into a queue, and the queue sent: into main RAM here, eight stores */
static void sq32(Sh4 *c, u32 a, u32 v) { g_sq[(a >> 2) & 15u] = v; c->mem_stores++; }
static void sq_send(Sh4 *c, u32 a) {
    const u32 q = a >> 5 & 1u, to = (g_p4[0][14 + q] >> 2 & 7u) << 26 | (a & 0x03FFFFE0u);
    for (u32 i = 0; i < 8; i++) st32(c, to + 4 * i, g_sq[8 * q + i]);
}
enum { SP_FLAT, SP_SPACE, SP_TURN, SP_PAST, SP_NEAR, SP_CLIP, SP_SEEN, SP_OUT, SP_SAME, SP_SECOND, SP_BIG, SP_N };
static int g_sp[SP_N];                  /* what the model met; SP_OUT: the sides that all four are beyond */
static f32 g_sp_x[4], g_sp_y[4], g_sp_z[4];     /* its corners: on the screen, how far away */

static void sp_load(Sh4 *c) {           /* 0x8C605CEC: the context into the library's block */
    u32 *const r = c->r;
    OPS(41);
    r[5] = 0x8C88FBF4u; r[0] = 0x90; r[4] = 0x8C890044u; r[1] = 0x8C88F56Cu;
    for (u32 i = 0; i < 4; i++) { r[3] = ld32(r[5]); r[2] = ld32(r[3] + r[0]); if (i < 3) r[0] += 4; st32(c, r[4] + 4 * i, r[2]); }
    r[5] = 0x8C88FC14u;
    r[3] = ld32(r[5]); r[2] = ld32(r[3]); st32(c, r[4] + 16, r[2]);
    r[3] = ld32(r[5]); r[2] = ld32(r[3] + 4); st32(c, r[4] + 28, r[2]);
    r[3] = ld32(r[5]); r[2] = ld32(r[3] + 12); r[3] = 0x4000; st32(c, r[4] + 32, r[2]);
    r[2] = ld32(r[1]); SETT(!(r[2] & r[3])); r[6] = ld32(r[5]);
    if (GETT) { r[0] = ld32(r[6] + 8); st32(c, r[4] + 20, r[0]); r[2] = ld32(r[5]); r[1] = ld32(r[2] + 16); st32(c, r[4] + 24, r[1]); }
}
static void sp_save(Sh4 *c) {           /* 0x8C605D4A: and back */
    u32 *const r = c->r;
    OPS(41);
    r[4] = 0x8C890044u; r[5] = 0x8C88FBF4u; r[0] = 0x90; r[1] = 0x8C88F56Cu;
    for (u32 i = 0; i < 4; i++) { r[2] = ld32(r[4] + 4 * i); r[3] = ld32(r[5]); st32(c, r[0] + r[3], r[2]); if (i < 3) r[0] += 4; }
    r[5] = 0x8C88FC14u;
    r[2] = ld32(r[4] + 16); r[3] = ld32(r[5]); st32(c, r[3], r[2]);
    r[2] = ld32(r[4] + 28); r[3] = ld32(r[5]); st32(c, r[3] + 4, r[2]);
    r[2] = ld32(r[4] + 32); r[3] = ld32(r[5]); st32(c, r[3] + 12, r[2]);
    r[2] = ld32(r[1]); r[6] = ld32(r[5]); r[3] = 0x4000; SETT(!(r[2] & r[3])); r[7] = ld32(r[4] + 20);
    if (GETT) { st32(c, r[6] + 8, r[7]); r[2] = ld32(r[4] + 24); r[1] = ld32(r[5]); st32(c, r[1] + 16, r[2]); }
}
static void sp_texture(Sh4 *c) {        /* 0x8C6069C8: the texture r4 of the list */
    u32 *const r = c->r;
    OPS(14);
    r[2] = 0x8C6733C0u; r[1] = r[4]; r[4] <<= 1; r[5] = 0x8C6733CCu; r[3] = ld32(r[2]); r[4] += r[1]; r[4] <<= 2;
    r[1] = ld32(r[5]); r[3] = ld32(r[3]); r[4] += r[3]; r[4] = ld32(r[4] + 8); r[3] = ld32(r[4]); SETT(r[3] == r[1]);
    if (GETT) {
        OPS(5); r[1] = 0x8C6733D0u; r[3] = ld32(r[4] + 4); r[0] = ld32(r[1]); SETT(r[0] == r[3]);
        if (GETT) { OPS(3); r[0] = 1; g_sp[SP_SAME] = 1; return; }
        g_sp[SP_SECOND] = 1;
    }
    OPS(23);
    r[2] = ld32(r[4]); r[1] = 0x8C6733D0u; r[6] = 0x8C890044u; st32(c, r[5], r[2]); r[3] = ld32(r[4] + 4); r[2] = 0x001FFFFFu;
    st32(c, r[1], r[3]); r[3] = (u32)-64; r[0] = ld32(r[4] + 8); r[5] = ld32(r[6] + 8); r[1] = 0x00100000u; r[0] &= 63u; r[5] &= r[3];
    r[5] |= r[0]; st32(c, r[6] + 8, r[5]); r[4] = ld32(r[4] + 12); r[2] &= r[4]; SETT(r[2] > r[1]);
    if (GETT) { g_count -= 2; r[0] = (u32)-1; g_sp[SP_BIG] = 1; return; }
    st32(c, r[6] + 12, r[4]); r[0] = 1;
}
static void sp_begin(Sh4 *c) {          /* 0x8C606948: a polygon of the kind r4 */
    u32 *const r = c->r;
    OPS(35);
    push(c, r[14]); r[14] = 0x8C890044u; r[3] = 0xFDFFFF00u; r[1] = 0x020000FFu; r[2] = 0xFFE7FFFFu; r[1] &= r[4]; push(c, r[13]);
    r[5] = ld32(r[14]); r[6] = ld32(r[14] + 8); r[5] &= r[3]; r[3] = 0x00180000u; r[5] |= r[1]; r[1] = 0x8C88F56Cu; r[3] &= r[4];
    r[6] &= r[2]; r[13] = ld32(r[1]); r[6] |= r[3]; r[7] = ld32(r[14] + 4); r[0] = 0x1000; r[2] = 0xFFFFFF7Fu; r[5] &= r[2];
    r[2] = 0x8C88FC10u; st32(c, r[14], r[5]); st32(c, r[14] + 4, r[7]); st32(c, r[14] + 8, r[6]); r[3] = ld32(r[2]); st32(c, r[3], r[4]);
    r[13] = pop(c); r[14] = pop(c);
}
static void sp_header(Sh4 *c) {         /* 0x8C6064F0: the header with the colour at r4 */
    u32 *const r = c->r;
    OPS(48);
    r[7] = 0x8C890044u; r[6] = 28; r[4] += 12; r[5] = ld32(r[7] + 20); r[0] = r[5] >> 24; r[3] = r[5] & 0xFC000000u; r[2] = 0x8C890068u;
    st32(c, r[2], r[3]); r[2] = 0x03FFFFFFu; r[6] &= r[0]; r[1] = 0xE0000000u; r[5] = ((r[5] & r[2]) | r[1]) + 32;
    g_p4[0][14] = r[6]; g_p4[0][15] = r[6]; c->mem_stores += 2;
    for (u32 i = 0; i < 4; i++) { r[3] = ld32(r[4]); if (i < 3) r[4] -= 4; r[5] -= 4; sq32(c, r[5], r[3]); }
    for (u32 i = 0; i < 4; i++) { r[3] = ld32(r[7] + 12 - 4 * i); r[5] -= 4; sq32(c, r[5], r[3]); }
    sq_send(c, r[5]); r[0] = r[7] + 20; r[3] = 0x8C89006Cu; st32(c, r[3], r[0]); r[5] += 32; r[0] = r[5];
}
static void sp_ftrv(Sh4 *c, u32 n) {
    const f32 a = F(n), b = F(n + 1), d = F(n + 2), e = F(n + 3);
    for (u32 i = 0; i < 4; i++) {
        volatile f32 s = u2f(c->xf[i]) * a, t = u2f(c->xf[4 + i]) * b;
        s = s + t; t = u2f(c->xf[8 + i]) * d; s = s + t; t = u2f(c->xf[12 + i]) * e; s = s + t;
        c->fr[n + i] = canon(s);
    }
}
#define FS(n, v) (c->fr[n] = canon(v))
#define FM(n, m) FS(n, F(n) * F(m))     /* fmul frm,frn */
#define FA(n, m) FS(n, F(n) + F(m))
#define FB(n, m) FS(n, F(n) - F(m))
#define MV(n, m) (c->fr[n] = c->fr[m])
#define FL(n, a) (c->fr[n] = ld32(a))
static void fpush(Sh4 *c, u32 n) { push(c, c->fr[n]); }
/* what both corner routines begin with: the texture's corners in fr0-fr3 (u0 v0 u1 v1), the picture's halfwords, its sides */
static void sp_picture(Sh4 *c, u32 k) {
    u32 *const r = c->r;
    for (u32 i = 15; i > 11; i--) fpush(c, i);
    push(c, r[9]); push(c, r[8]); r[9] = r[2]; r[8] = r[15]; r[15] -= 32;
    r[5] = r[5] * 20 + ld32(r[4] + 28); r[0] = k; FL(4, k); r[5] += 8;
    for (u32 i = 0; i < 4; i++) { r[i & 1 ? 1 : 2] = c->fpul = ld16s(r[5]); r[5] += 2; FS(i, (f32)(s32)c->fpul); FM(i, 4); }
    r[5] -= 16;
    OPS(38);
    r[1] = 4; SETT(!(r[6] & 4u)); if (!GETT) { OPS(3); MV(4, 0); MV(0, 2); MV(2, 4); }
    OPS(3);
    r[1] = 8; SETT(!(r[6] & 8u)); if (!GETT) { OPS(3); MV(4, 1); MV(1, 3); MV(3, 4); }
    r[2] = ld16s(r[5]); r[3] = ld16s(r[5] + 2); r[0] = 0u - ld16s(r[5] + 4); r[1] = 0u - ld16s(r[5] + 6); r[5] += 8; r[2] += r[0]; r[3] += r[1];
}
static void sp_under(Sh4 *c, const u8 *order) {     /* the texture's corners, eight words from r8 down */
    for (u32 i = 0; i < 8; i++) { c->r[8] -= 4; st32(c, c->r[8], c->fr[order[i]]); }
}
static void sp_sides(Sh4 *c) {
    u32 *const r = c->r;
    FS(0, (f32)(s32)r[0]); FS(1, (f32)(s32)r[1]); FS(2, (f32)(s32)r[2]); c->fpul = r[3]; FS(3, (f32)(s32)r[3]);
    FL(4, r[4] + 12); FL(5, r[4] + 16); FM(0, 4); FM(2, 4); FM(1, 5); FM(3, 5);
}
static void sp_turn(Sh4 *c) {
    u32 *const r = c->r;
    r[0] = 1; SETT(!(r[6] & 1u));
    if (GETT) { OPS(6); MV(4, 0); MV(5, 3); MV(8, 2); MV(9, 1); MV(12, 2); MV(13, 3); return; }
    OPS(31);
    g_sp[SP_TURN] = 1;
    r[1] = ld32(r[4] + 20) & 0xFFFFu; c->fpul = r[1]; c->fr[10] = fsca(r[1]); c->fr[11] = fsca(r[1] + 0x4000u);
    MV(7, 1); MV(1, 0); MV(8, 2); MV(9, 2); FM(0, 11); FM(1, 10); FM(8, 11); FM(9, 10); MV(14, 7); MV(15, 3); FM(7, 10); FM(14, 11); FM(3, 10);
    FM(15, 11); MV(4, 0); FB(4, 3); MV(5, 1); FA(5, 15); FB(0, 7); FA(1, 14); MV(12, 8); FB(12, 3); MV(13, 9); FA(13, 15); FB(8, 7); FA(9, 14);
}
/* which sides of the window all four corners are beyond; 41 instructions with the one that uses the answer */
static u32 sp_window(Sh4 *c) {
    u32 *const r = c->r;
    r[1] = 0x8C88F540u; FL(15, r[1]); FL(7, r[1] + 4); FL(11, r[1] + 8); FL(3, r[1] + 12); r[2] = ~0u;
    for (u32 i = 0; i < 4; i++) {
        static const u8 k_x[] = {0, 4, 8, 12};
        const f32 x = g_sp_x[i] = F(k_x[i]), y = g_sp_y[i] = F(k_x[i] + 1u);
        r[1] = (u32)(y > F(3)) << 3 | (u32)(F(7) > y) << 2 | (u32)(x > F(11)) << 1 | (u32)(F(15) > x); r[2] &= r[1];
    }
    SETT(r[2] == 0);
    return r[2];
}
static void sp_send(Sh4 *c, const u8 *z) {          /* the four corners: x y in fr0 fr4 fr8 fr12, z in fr[z[i]] */
    u32 *const r = c->r;
    OPS(60);
    r[7] = r[9] + 28; r[9] += 128; c->fr[15] = 0x3F800000u; r[1] = 0xE0000000u; r[2] = 0xF0000000u; r[8] += 28;
    for (u32 i = 0; i < 4; i++) {
        FL(3, r[8]); r[8] -= 4; FL(7, r[8]); r[8] -= 4;
        const u32 w[7] = {c->fr[15], c->fr[7], c->fr[3], c->fr[z[i]], c->fr[4 * i + 1], c->fr[4 * i], i < 3 ? r[1] : r[2]};
        for (u32 k = 0; k < 7; k++) { r[7] -= 4; sq32(c, r[7], w[k]); }
        sq_send(c, r[7]);
        if (i < 3) r[7] += 60;
    }
    r[0] = 1; g_sp[SP_SEEN] = 1;
}
static void sp_back(Sh4 *c) {
    u32 *const r = c->r;
    OPS(9); r[15] += 32; r[2] = r[9]; r[8] = pop(c); r[9] = pop(c);
    for (u32 i = 12; i < 16; i++) c->fr[i] = pop(c);
}
static void sp_flat(Sh4 *c) {           /* 0x8C63EF78 */
    static const u8 k_uv[8] = {0, 1, 0, 3, 2, 1, 2, 3}, k_z[4] = {2, 2, 2, 2};
    u32 *const r = c->r;
    g_sp[SP_FLAT] = 1;
    sp_picture(c, 0x8C63F03Cu); sp_under(c, k_uv); OPS(47); sp_sides(c);
    FL(4, r[4]); FL(5, r[4] + 4); FL(6, r[4] + 8); c->fr[7] = 0x3F800000u; sp_ftrv(c, 4); r[0] = 0x8C88F554u; r[1] = 0x8C88F550u;
    for (u32 i = 0; i < 4; i++) g_sp_z[i] = F(6);
    FL(8, r[0]); FL(9, r[1]); c->fr[7] = canon(1.0f / F(6)); SETT(F(6) > F(8));
    if (GETT) { OPS(2); r[0] = 0; g_sp[SP_PAST] = 1; sp_back(c); return; }
    OPS(2); SETT(F(9) > F(6));
    if (GETT) { OPS(2); r[0] = 0; g_sp[SP_NEAR] = 1; sp_back(c); return; }
    OPS(2 + 26);
    r[2] = 0x8C88F524u; FL(10, r[2]); FM(10, 7); FM(0, 10); FL(8, 0x8C88F558u); FM(1, 10); FL(9, 0x8C88F55Cu); FM(2, 10); r[2] += 12; FM(3, 10);
    FM(8, 10); FM(9, 10); FM(4, 8); FL(10, r[2]); FM(5, 9); FL(11, r[2] + 4); r[2] += 8; FA(4, 10); fpush(c, 7); FA(5, 11); fpush(c, 5); fpush(c, 4);
    sp_turn(c);
    OPS(71);
    c->fr[3] = pop(c); c->fr[7] = pop(c); r[0] = 0x8C88F558u; FL(6, r[0]); FL(10, 0x8C88F55Cu);
    FM(0, 6); FA(0, 3); FM(1, 10); FA(1, 7); FM(4, 6); FA(4, 3); FM(5, 10); FA(5, 7); FM(8, 6); FA(8, 3); FM(9, 10); FA(9, 7);
    FM(12, 6); FA(12, 3); FM(13, 10); FA(13, 7);
    g_sp[SP_OUT] = (int)sp_window(c); c->fr[2] = pop(c);
    if (!GETT) { OPS(2); r[0] = 0; sp_back(c); return; }
    sp_send(c, k_z);
    sp_back(c);
}
static void sp_space(Sh4 *c) {          /* 0x8C63F214 */
    static const u8 k_uv[8] = {0, 1, 0, 3, 2, 1, 2, 3}, k_z[4] = {2, 6, 10, 14};
    u32 *const r = c->r;
    g_sp[SP_SPACE] = 1;
    sp_picture(c, 0x8C63F2F8u); sp_under(c, k_uv); OPS(35); sp_sides(c);
    sp_turn(c);
    OPS(61);
    FL(3, r[4]); FL(7, r[4] + 4); FL(2, r[4] + 8); r[4] += 12; MV(6, 2); MV(10, 2); MV(14, 2);
    for (u32 i = 0; i < 16; i += 4) { FA(i, 3); FA(i + 1, 7); }
    r[2] = r[3] = 0; r[0] = 0x8C88F554u; r[1] = 0x8C88F550u;
    const f32 far = u2f(ld32(r[0])), near = u2f(ld32(r[1]));
    for (u32 i = 0; i < 16; i += 4) {
        c->fr[i + 3] = 0x3F800000u; sp_ftrv(c, i); g_sp_z[i >> 2] = F(i + 2); c->fr[i + 3] = canon(1.0f / F(i + 2));
        r[2] = r[2] << 1 | (F(i + 2) > far); r[3] = r[3] << 1 | (near > F(i + 2)); c->fr[i + 2] = c->fr[i + 3];
        if (i == 4) { c->fr[3] = f2u(far); c->fr[7] = f2u(near); }
    }
    r[1] = 15; SETT(r[2] == r[1]);
    if (GETT) { OPS(2); r[0] = 0; g_sp[SP_PAST] = 1; sp_back(c); return; }
    OPS(2); SETT(r[3] == r[1]);
    if (GETT) { OPS(2); r[0] = 0; g_sp[SP_NEAR] = 1; sp_back(c); return; }
    OPS(84);
    r[2] = 0x8C88F524u; FL(3, r[2]); MV(7, 3); r[0] = 0x8C88F558u; FL(11, r[0]); FL(15, 0x8C88F55Cu); FM(3, 11); FM(7, 15);
    FL(11, r[2] + 12); FL(15, r[2] + 16); r[2] += 20;
    for (u32 i = 0; i < 16; i += 4) { FM(i, i + 2); FM(i + 1, i + 2); FM(i, 3); FM(i + 1, 7); FA(i, 11); FA(i + 1, 15); }
    g_sp[SP_OUT] = (int)sp_window(c);
    if (!GETT) { OPS(2); r[0] = 0; sp_back(c); return; }
    OPS(2);
    if (r[3]) { g_sp[SP_CLIP] = 1; return; }    /* cut at the near plane: never answered, so not followed */
    OPS(1); sp_send(c, k_z);
    sp_back(c);
}
static void sprite_model(Sh4 *c, u32 *pc, u32 to) {
    u32 *const r = c->r;
    (void)to;
    memset(g_sp, 0, sizeof g_sp);
    if (*pc != 0x8C63EEB4u) return;
    const u32 pr = c->pr;
    OPS(10); push(c, r[10]); push(c, r[9]); push(c, r[8]); push(c, pr); r[15] -= 4; r[8] = r[4]; r[9] = r[5]; r[10] = r[6];
    sp_load(c);
    OPS(3); r[4] = ld32(r[8] + 24);
    if (!r[4]) { OPS(4); SETT(1); r[0] = (u32)-1; }
    else { OPS(7); r[2] = 0x8C6733C0u; SETT(0); r[0] = 1; st32(c, r[2], r[4]); }
    OPS(10); r[1] = ld32(r[8] + 28) + r[9] * 20; r[4] = r[0] = ld16s(r[1] + 16);
    sp_texture(c);
    OPS(7); r[4] = 0x02100028u; r[5] = 0x8C6064F0u;     /* (the translucent list) */
    OPS(3); push(c, r[5]);
    sp_begin(c);
    OPS(5); r[1] = 2; r[4] = 0x8C88F5A8u; r[3] = pop(c);
    if (!(r[10] & 2u)) { OPS(1); r[4] = 0x8C66CCB8u; }
    OPS(2);
    sp_header(c);
    OPS(6); r[2] = r[0]; r[1] = 16; r[4] = r[8];
    if (!(r[10] & 16u)) OPS(1);
    OPS(3); r[5] = r[9]; r[6] = r[10];
    if (r[10] & 16u) sp_flat(c); else sp_space(c);
    if (g_sp[SP_CLIP]) return;
    OPS(2);
    if (r[0]) {
        OPS(3); r[4] = r[2];
        OPS(9); r[2] = 0x8C89006Cu; r[3] = ld32(r[2]); r[2] = 0x8C890068u; r[4] = (r[4] & 0x03FFFFFFu) | ld32(r[2]); st32(c, r[3], r[4]);
    }
    OPS(3); r[15] += 4;
    sp_save(c);
    OPS(5); c->pr = pop(c); r[8] = pop(c); r[9] = pop(c); r[10] = pop(c);
    *pc = c->pr;
}
#undef FS
#undef FM
#undef FA
#undef FB
#undef MV
#undef FL
/* Two planted faults stand here and not in routines.h: the native would take only the low 8 bits of the picture's number, or of the
 * texture's. For the call the pictures' address, or the texture's number, is changed so that it reads what it would read then. */
static s32 sprite_fn(Sh4 *c, s32 left, u32 *pc) {
    const u32 at_ = c->r[4] + 28u, pictures = ld32(at_), pic = c->r[5], row = pictures + 20u * pic, id = ld16s(row + 16);
    if (g_plant == 69) put32(at_, pictures + 20u * (pic & 255u) - 20u * pic);
    if (g_plant == 70) put16(row + 16, (u32)(s32)(s8)id);
    const s32 n = rt_sprite(c, left);
    if (g_plant == 69) put32(at_, pictures);
    if (g_plant == 70) put16(row + 16, id);
    if (n) *pc = c->pr;
    return n;
}

static f32 least(const f32 *v) { f32 m = v[0]; for (u32 i = 1; i < 4; i++) if (v[i] < m) m = v[i]; return m; }
static f32 most(const f32 *v) { f32 m = v[0]; for (u32 i = 1; i < 4; i++) if (v[i] > m) m = v[i]; return m; }
static void a_watch(u32 a, int size, u32 v) { (void)a; (void)size; (void)v; }
static int meets(u32 a, u32 n, u32 b, u32 m) { return a < b + m && b < a + n; }    /* offsets in RAM */
/* a turn about y by a, then about x by b, and a shift: the matrix; and the point that it takes to p */
static void sp_camera(Sh4 *c, const f64 *p, f64 *back) {
    static const f64 k_c[] = {1, 0.8, 0.6, 0, -0.6, -0.8, -1, 0.28}, k_s[] = {0, 0.6, -0.8, 1, 0.8, -0.6, 0, -0.96};
    const u32 i = below(8), j = one_in(3) ? 0 : below(8);
    const f64 ca = k_c[i], sa = k_s[i], cb = k_c[j], sb = k_s[j], t[3] = {rand_m(500), rand_m(300), rand_m(500)};
    const f64 m[3][3] = {{ca, 0, sa}, {sa * sb, cb, -ca * sb}, {-sa * cb, sb, ca * cb}};
    for (u32 k = 0; k < 3; k++) {
        for (u32 q = 0; q < 3; q++) c->xf[4 * q + k] = f2u((f32)m[k][q]);
        c->xf[12 + k] = f2u((f32)t[k]);
        back[k] = m[0][k] * (p[0] - t[0]) + m[1][k] * (p[1] - t[1]) + m[2][k] * (p[2] - t[2]);
    }
}

static void case_sprite(void) {
    static const u32 k_top[] = {0x8C000000u, 0x0C000000u, 0xAC000000u};
    Sh4 c;
    rand_cpu(&c);
    int odd = 0, may = 0, low = 0, end = 0, any_low = 0;
    const u32 S = 0x8C000000u + L0 + 0x80u + 4 * below((L1 - L0 - 0x80u) / 4 + 1), pic = rand_place(12);
    FLUSH_ZERO(1);
    /* the library's words; the screen: its distance, its middle, the window, near and far, the scales */
    for (u32 a = 0x88F500u; a < 0x88F5C0u; a += 4) put32(a, rnd());
    for (u32 a = 0x88FBE0u; a < 0x88FC20u; a += 4) put32(a, rnd());
    put32(0x88F56Cu, rnd() & ~0x5400u);
    const f32 dist = 200.0f + (f32)below(200), near = 1.0f + (f32)below(5), far = 300.0f + 100.0f * (f32)below(40);
    putf(0x88F524u, dist); putf(0x88F530u, 320.0f); putf(0x88F534u, 240.0f);
    putf(0x88F540u, one_in(4) ? 100.0f : 0.0f); putf(0x88F544u, one_in(4) ? 80.0f : 0.0f); putf(0x88F548u, one_in(4) ? 400.0f : 639.0f);
    putf(0x88F54Cu, one_in(4) ? 300.0f : 479.0f); putf(0x88F550u, near); putf(0x88F554u, far);
    putf(0x88F558u, one_in(4) ? 0.8f : 1.0f); putf(0x88F55Cu, one_in(4) ? 1.2f : 1.0f);
    put32(0x88FBF4u, 0x8C88F774u); put32(0x88FC10u, 0x8C88FBF8u); put32(0x88FC14u, 0x8C8A3300u);
    for (u32 i = 0; i < 5; i++) put32(0x8A3300u + 4 * i, rnd());
    for (u32 i = 0; i < 16; i++) { if (one_in(3)) g_sq[i] = rnd(); }
    if (one_in(3)) { put32(0x88F804u, rnd()); put32(0x88F808u, rnd()); put32(0x88F80Cu, rnd()); put32(0x88F810u, rnd()); }
    /* the next place */
    u32 to = one_in(6) ? RAM_SIZE - 256u - 32u * below(20) : one_in(20) ? D2 : D0 + 32u * below((D1 - D0 - 256u) / 32u);
    u32 next = k_top[below(3)] | to;
    if (one_in(50)) {
        static const u32 k_other[] = {0x04000000u, 0x10000000u, 0x1C000000u, 0x0D000000u, 0x00000000u};
        static const u32 k_out[] = {D2 - 32u, 0x8A3300u, 0x88F7E0u, 0x6733C0u, L0, 0, RAM_SIZE - 224u, RAM_SIZE - 32u};   /* too low, too high */
        const u32 k = below(8);
        if (k > 5) { to = k_out[below(8)]; next = (next & 0xFC000000u) | to; }
        else next = k == 5 ? next + 1 + below(31) : (next & 0xE0FFFFFFu) | k_other[k];
        odd = 1; g_cell[C_VPLACE]++;
    }
    put32(0x8A3308u, next);
    /* how */
    u32 f = 0x20u | (one_in(4) ? 0 : 0x10u) | (one_in(2) ? 1u : 0) | (one_in(2) ? 2u : 0) | (one_in(5) ? 4u : 0) | (one_in(5) ? 8u : 0);
    if (one_in(4)) f |= rnd() & 0xFFFFFFC0u;
    /* the five things read */
    u32 sprite = head_place(32, &odd, &low, &end); any_low |= low;
    u32 list = head_place(4, &odd, &low, &end); any_low |= low;
    u32 row = head_place(20, &odd, &low, &end); any_low |= low;
    u32 entry = head_place(4, &odd, &low, &end); any_low |= low;
    u32 tex = head_place(16, &odd, &low, &end); any_low |= low;
    if (!odd && one_in(30)) sprite = S + 4 * below(16);                                     /* a sprite that the caller made */
    if (!odd && one_in(20)) { u32 *const p[] = {&list, &entry, &tex}; *p[below(3)] = 0x8C000000u + to + 4 * below(36); }     /* read before the header goes there */
    int over = 0;
    if (!odd && one_in(12)) {           /* over the words written, or beside them */
        u32 *const p[] = {&sprite, &row, &list, &entry, &tex};
        const u32 k = below(5), which = below(3);
        const u32 lo = which == 0 ? 0x6733C0u : which == 1 ? 0x890044u : to, n = which == 0 ? 20 : which == 1 ? 44 : 160;
        const u32 len = k == 0 ? 32 : k == 1 ? 20 : k == 4 ? 16 : 4;
        *p[which == 2 ? k & 1u : k] = 0x8C000000u + (one_in(3) ? one_in(2) ? lo - len - 32u : lo + n + 32u : lo - len + 4 + 4 * below((n + len - 4) / 4));
        over = 1;
    }
    if (!odd && one_in(80)) { sprite += 1 + below(3); odd = 1; }
    const u32 at_[5] = {RT_OFF(sprite), RT_OFF(row), RT_OFF(list), RT_OFF(entry), RT_OFF(tex)}, len_[5] = {32, 20, 4, 4, 16};
    /* they must not lie over each other either (the test could not say then what it built) */
    for (u32 i = 0; i < 5; i++) for (u32 k = 0; k < i; k++) if (meets(at_[i], len_[i], at_[k], len_[k])) goto out;
    int hit = 0, beside = 0;
    for (u32 i = 0; i < 5; i++) {
        const u32 a = at_[i], n = len_[i];
        odd |= a > RAM_SIZE - 192u;     /* (a polygon near the end of RAM took it there) */
        if (meets(a, n, 0x6733C0u, 4) || meets(a, n, 0x6733CCu, 8) || meets(a, n, 0x890044u, 44) || (i < 2 && meets(a, n, to, 160))) hit = 1;
        else if (a - 0x673380u < 0x60u || a - 0x88FBC0u < 0x4C0u || (i < 2 && a - (to - 32u) < 192u)) may = 1;
        else if (over) beside = 1;
        if (meets(a, n, 0x8A3300u, 20) || meets(a, n, 0x88FBE0u, 64)) goto out;
    }
    if (hit) { odd = 1; g_cell[C_VOVER]++; } else if (beside) g_cell[C_VBESIDE]++;
    /* where it is, seen by the camera, and how large */
    const f64 z = one_in(10) ? (one_in(2) ? far + rand_m(60) : near + rand_m(4)) : near + 2 + (f64)below(3000) / 10.0;
    const f64 p[3] = {((f64)(s32)below(1100) - 550.0) / dist * z, ((f64)(s32)below(860) - 430.0) / dist * z, z};
    f64 back[3];
    sp_camera(&c, p, back);
    for (u32 i = 0; i < 3; i++) putf(sprite + 4 * i, (f32)back[i]);
    for (u32 i = 0; i < 2; i++) putf(sprite + 12 + 4 * i, (f32)(1 + below(300)) / (one_in(6) ? -100.0f : 100.0f));  /* (or the other way round) */
    put32(sprite + 20, rnd()); put32(sprite + 24, list); put32(sprite + 28, row - 20u * pic);
    const u32 wide = 8u << below(5), high = 8u << below(5);
    put16(row, wide); put16(row + 2, high); put16(row + 4, one_in(3) ? below(wide + 1) : wide / 2); put16(row + 6, one_in(3) ? below(high + 1) : high / 2);
    for (u32 i = 0; i < 4; i++) put16(row + 8 + 2 * i, one_in(4) ? rnd() : one_in(2) ? 256u : 0u);
    put16(row + 16, rand_place(20));
    const u32 number = ld16s(row + 16);
    if (one_in(12)) {                   /* any numbers at all */
        const u32 k = below(4), odd_f = one_in(3) ? rnd() : rand_odd(1 + below(4));
        if (k == 0) put32(sprite + 4 * below(5), odd_f);
        else if (k == 1) c.xf[below(16)] = odd_f;
        else if (k == 2) put32(0x88F524u + 4 * below(15), odd_f);
        else for (u32 i = 0; i < 8; i++) put16(row + 2 * i, rnd());
        put32(0x88F56Cu, ld32(0x88F56Cu) & ~0x5400u);
        g_cell[C_VODDF]++;
    }
    put32(list, entry - 8u - 12u * number); put32(entry, tex);
    const int big = one_in(12);
    put32(tex, rnd()); put32(tex + 4, rnd()); put32(tex + 8, rnd());
    put32(tex + 12, (rnd() & 0xFFE00000u) | (big ? 0x100001u + (one_in(4) ? 0 : below(0xFFFFFu)) : one_in(8) ? 0x100000u : below(0x100000u)));
    u32 same = 6;
    if (!hit) {
        put32(0x6733C0u, rnd());
        same = below(6);                /* the texture set already, or only its first word, or only its second */
        put32(0x6733CCu, same < 3 ? ld32(tex) : rnd()); put32(0x6733D0u, same < 2 || same == 3 ? ld32(tex + 4) : rnd());
    }
    c.r[4] = sprite; c.r[5] = pic; c.r[6] = f; c.r[15] = S;
    /* what is not answered */
    if (one_in(60)) { odd = 1; if (one_in(2)) c.r[15] += 1 + below(3); else c.r[15] ^= one_in(2) ? 0x80000000u : 0x00100000u; }
    if (one_in(60)) { odd = 1; c.fpscr |= one_in(2) ? FPSCR_SZ : FPSCR_PR; g_cell[C_VFPU]++; }
    if (one_in(60)) { odd = 1; c.r[6] &= ~0x20u; g_cell[C_VLIST]++; }
    if (one_in(60)) { odd = 1; put32(0x88F56Cu, ld32(0x88F56Cu) | (0x400u << 2 * below(3))); g_cell[C_VMODE]++; }
    if (one_in(60)) {
        static const u32 k_p[] = {0x88FBF4u, 0x88FC10u, 0x88FC14u};
        const u32 a = k_p[below(3)];
        put32(a, one_in(2) ? ld32(a) + 4u : ld32(a) ^ 0x80000000u);
        odd = 1; g_cell[C_VPOINTER]++;
    }
    if (one_in(80)) { odd = 1; g_io_write_hook = a_watch; g_cell[C_VHOOK]++; }
    if (one_in(80)) { odd = 1; put32(sprite + 24, one_in(2) ? 0 : 0x8C000000u + 4 * below(0x3000)); }
    if (one_in(80)) { odd = 1; c.r[4] = 0x8C000000u + L0 - 4 * below(64); }
    /* a watched line under one of the words written, or beside them */
    static const u32 k_at[] = {0x6733C0u, 0x6733CCu, 0x6733D0u, 0x88F804u, 0x88F810u, 0x88FBF8u, 0x890044u, 0x890050u, 0x890058u, 0x890060u, 0x89006Cu, 0x8A3308u};
    u32 wl = ~0u;
    if (!odd && !may && one_in(6)) {
        const u32 k = below(4);
        wl = (k == 0 ? RT_OFF(S) - 4u - 4 * (one_in(2) ? below(4) : 5 + below(14)) : k == 1 ? to + 32u * below(5) : k_at[below(12)]) >> 5;
        if (one_in(4)) {
            wl = k == 0 ? ((RT_OFF(S) - 88u) >> 5) - 1u : k == 1 ? (to >> 5) - 1u : k == 2 ? (to >> 5) + 5u : 0x890060u / 32 + 1u;
            if (k == 0 && wl == (RT_OFF(S) - 76u) >> 5) wl--;
            g_cell[C_VWBESIDE]++;       /* (they must be answered) */
        } else { odd = 1; g_cell[C_VWATCH]++; }
        g_code_line[wl] = (u8)(1u << below(8));
    }
    c.slice_left = 0x3FFFFFFF;
    Sh4 m = c;
    u32 pc = 0x8C63EEB4u, full = 0;
    if (!odd) {
        if (one_in(12)) {               /* exactly as far away as allowed, or on the edge of the window: with the corner that decides it */
            const u32 k = below(6);
            img_take(&g_model, M_SPR, 0); sprite_model(&m, &pc, 0); img_put(&g_model, M_SPR, 0);
            if (k == 0) putf(0x88F554u, least(g_sp_z));         /* far */
            else if (k == 1) putf(0x88F550u, most(g_sp_z));     /* near */
            else if (!g_sp[SP_PAST] && !g_sp[SP_NEAR]) {        /* the left, the top, the right, the bottom */
                const f32 *const v = k & 1u ? g_sp_y : g_sp_x;
                putf(0x88F538u + 4 * k, k < 4 ? most(v) : least(v));
            }
            m = c; pc = 0x8C63EEB4u; g_cell[C_VEDGE]++;
        }
        g_count = 0;
        img_take(&g_model, M_SPR, 0);
        sprite_model(&m, &pc, 0);
        img_put(&g_model, M_SPR, 0);
        full = g_count;
        if (g_sp[SP_CLIP]) { odd = 1; g_cell[C_VCLIP]++; }
        if (g_sp[SP_BIG]) { odd = 1; g_cell[C_VBIG]++; }
    }
    int met[SP_N];
    memcpy(met, g_sp, sizeof met);
    int expect = odd ? 0 : may ? -1 : 1;
    if (!odd && one_in(4)) { c.slice_left = RT_SP_MOST; g_cell[C_VEXACT]++; }
    else if (!odd && one_in(4)) { c.slice_left = (s32)below(full); expect = 0; g_cell[C_VCUT]++; }
    else if (!odd && one_in(8)) { c.slice_left = (s32)full; expect = -1; }
    else if (!odd) c.slice_left = RT_SP_MOST + (one_in(4) ? k_more[below(4)] : 300);
    const s32 n = run_case("sprite", sprite_fn, sprite_model, &c, 0x8C63EEB4u, expect, M_SPR);
    if (wl != ~0u) g_code_line[wl] = 0;
    g_io_write_hook = NULL;
    if (!n || !expect) goto out;
    if ((u32)n != full) bad("sprite: %d instructions, not %u", (int)n, (unsigned)full);
    g_cell[met[SP_FLAT] ? met[SP_TURN] ? C_VTURN : C_VFLAT : met[SP_TURN] ? C_VSPTURN : C_VSPACE]++;
    g_cell[C_VSEEN] += met[SP_SEEN]; g_cell[met[SP_FLAT] ? C_VPAST : C_VSPPAST] += met[SP_PAST]; g_cell[met[SP_FLAT] ? C_VNEAR : C_VSPNEAR] += met[SP_NEAR];
    for (u32 i = 0; i < 4; i++) g_cell[(met[SP_FLAT] ? C_VLEFT : C_VSPLEFT) + i] += met[SP_OUT] >> i & 1;
    g_cell[met[SP_SAME] ? C_VSAME : met[SP_SECOND] ? C_VSECOND : C_VNEW]++; g_cell[C_VFIRST] += same == 3 && !met[SP_SAME];
    g_cell[C_VROOM] += to == D2;
    g_cell[C_VPICHIGH] += (s32)pic > 255; g_cell[C_VPICLOW] += (s32)pic < 0;
    g_cell[C_VTEXHIGH] += (s32)number > 127; g_cell[C_VTEXLOW] += (s32)number < -128;
    g_cell[f & 4u ? C_VMIRU : f & 8u ? C_VMIRV : C_VPLAIN]++; g_cell[f & 2u ? C_VCOLOUR : C_VWHITE]++; g_cell[C_VLOW] += any_low;
    g_cell[to & 32u ? C_VQ1 : C_VQ0]++; g_cell[C_VEND] += to == RAM_SIZE - 256u; g_cell[C_VSTACK] += sprite - S < 64u;
    for (u32 i = 2; i < 5; i++) if (meets(at_[i], len_[i], to, 160)) { g_cell[C_VUNDER]++; break; }
out:
    FLUSH_ZERO(0);
}

int main(int argc, char **argv) {
    static const struct { void (*one)(void); u32 times; int p0, p1; } k_part[] = {  /* p0 to p1: its planted faults */
        {case_tree, 1, 1, 4},
        {case_path, 2, 5, 8},
        {case_far, 2, 9, 11},
        {case_range, 2, 12, 13},
        {case_words, 1, 14, 18},
        {case_scan, 1, 19, 20},
        {case_prs, 2, 21, 24},
        {case_find, 1, 25, 26},
        {case_pairs, 1, 27, 32},
        {case_head, 2, 33, 36},
        {case_copy, 1, 37, 38},
        {case_head, 1, 39, 40},
        {case_copy, 1, 41, 41},
        {case_head, 1, 42, 43},
        {case_copy, 1, 44, 44},
        {case_state, 2, 45, 53},
        {case_sprite, 4, 54, 65},
        {case_pairs, 1, 66, 68},
        {case_sprite, 1, 69, 70},
    };
    const u32 cases = argc > 1 ? (u32)strtoul(argv[1], NULL, 0) : 4000;
    const u32 seed = argc > 2 ? (u32)strtoul(argv[2], NULL, 0) : 20261222u;
    g_plant = argc > 3 ? atoi(argv[3]) : 0;
    g_x = 0x9E3779B97F4A7C15ull ^ ((u64)seed << 20 | seed);
#ifdef ROUTINES_REAL
    if (!mem_init()) { printf("routines: FAIL (mem_init)\n"); return 1; }
    sh4_init_tables();
    FILE *f = argc > 4 ? fopen(argv[4], "rb") : NULL;
    if (!f || fread(g_ram_arr, 1, RAM_SIZE, f) != RAM_SIZE) { printf("routines: FAIL (no 16 MB main-RAM dump)\n"); return 1; }
    fclose(f);
#endif
    Img *const im[] = {&g_before, &g_after, &g_model};
    for (u32 i = 0; i < 3; i++) {
        im[i]->ram = (u8 *)malloc(RAM_SIZE); im[i]->vram = (u8 *)malloc(VRAM_SIZE);
        if (!im[i]->ram || !im[i]->vram) { printf("routines: FAIL (out of memory)\n"); return 1; }
    }
    put32(0x8C160168u, 0xBF800000u);            /* the library's -1.0 */
    put32(0x8C655820u, 0x437F0000u);            /* the header copy's 255.0 */
    put32(0x8C63F03Cu, 0x3B800000u); put32(0x8C63F2F8u, 0x3B800000u);   /* the corners' 1/256 */
#ifndef ROUTINES_REAL
    for (u32 i = 0; i <= 0x4000u; i++) g_fsca_sin[i] = f2u((f32)i * (1.0f / 16384.0f)); /* any table with 0 at 0 only */
#endif
    for (u32 i = 0; i < NREG; i++) for (u32 o = 0; o < k_reg[i].hi - k_reg[i].lo; o++) reg_at(i)[o] = k_reg[i].vram == 2 ? 0 : (u8)rnd();
    u32 found = 0, total = 0;
    for (u32 p = 0; p < sizeof k_part / sizeof k_part[0]; p++) {
        if (g_plant && (g_plant < k_part[p].p0 || g_plant > k_part[p].p1)) continue;
        const u32 was = g_bad;
        g_told = 0;
        for (u32 n = 0; n < cases * k_part[p].times; n++) {
            const int rz = one_in(3);
            if (rz) { fesetround(FE_TOWARDZERO); g_cell[C_RZ]++; }
            k_part[p].one();
            if (rz) fesetround(FE_TONEAREST);
        }
        total += cases * k_part[p].times;
        if (g_plant) found += g_bad - was;
    }
    if (g_plant) {
        printf("routines: %s planted fault %d: %u mismatches in %u calls\n", found ? "OK" : "FAIL", g_plant, (unsigned)found,
               (unsigned)total);
        return !found;
    }
#ifdef ROUTINES_REAL
    guard();
#endif
    int empty = 0;
    printf("cells:");
    for (u32 i = 0; i < NCELL; i++) { printf(" %s %llu;", k_cell[i], (unsigned long long)g_cell[i]); empty += !g_cell[i]; }
    printf("\n");
    if (empty) printf("%d kinds of case never met\n", empty);
    printf("routines: %s %u forged calls (seed %u), %u mismatches%s\n", g_bad || empty ? "FAIL" : "OK", (unsigned)total, (unsigned)seed,
           (unsigned)g_bad,
#ifdef ROUTINES_REAL
           ", against the interpreter on the game's code too"
#else
           ""
#endif
           );
    return g_bad || empty ? 1 : 0;
}

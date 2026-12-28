/* The forged test of the placed objects that are too far away (host only; source/core/natives/objfar.c, config objfar,
 * included here): forged stages, a player and another one who move through them, and the game's search in every step.
 *
 *   clang -O2 -std=gnu11 -Wall -ffp-contract=off -Isource tests/objfar_check.c -o build/tests/objfar.exe
 *   build/tests/objfar.exe [STEPS [SEED [PLANT]]]
 *
 * A stage: 1 to 1,023 places in heaps, a table with 40 kinds of object (a range of their own or none, always there, there in the
 * first search, odd numbers), places that are alive, dead, or come back. Between two steps the players stand, walk, fall, jump,
 * are nowhere (no number); objects go and leave their place free or dead; the camera takes the player's part; the other one
 * comes and goes; the search is made for one or for two. Now and then the game's own routines write the list: the stage is
 * left and another one loaded, objects are killed near the start and it begins again after a death, an act changes with some
 * places carried over, a part of the list is let go. Some objects find no room and must be asked for again.
 *
 * What comes in this test works out for itself, in every step anew and for the whole list, from how the game's test goes
 * (docs/design/natives.md). The natives must bring in the same places in the same order, count the walk's registers and
 * leave the stack word as the game does, and leave a search to the game exactly where they say so (Casinopolis, a kept
 * position, a pointer that is none, a watched line, another mode of the FPU, too few instructions left).
 *
 * PLANT k switches on a planted fault (objfar.h OF_PLANT); the run must then find a mistake: that is its OK. Without one every
 * kind of step must have been met. Last line "objfar: OK ..." (exit 0) or "objfar: FAIL ..." (exit 1). */
#include "core/natives/objfar.c"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

/* the stand-ins */
_Alignas(64) u8 g_ram_arr[RAM_SIZE + RAM_PAD];
u8 g_code_line[(RAM_SIZE >> 5) + MEM_LINES_OVER];
Sh4 g_cpu;
OpFn g_ops[65536];
RecompFront g_recomp_front[RECOMP_FRONT];
int g_native_enabled = 1, g_fast = 1;
static u32 g_changed, g_mixed; /* a changed byte in the code; a mixed run */
int recomp_code_ok(u32 lo, u32 bytes, u32 hash, u32 *epoch, u8 *ok) {
    (void)epoch; (void)ok;
    return bytes && hash && g_changed - lo >= bytes;
}
u32 keymix_mask(void) { return g_mixed; }
static int g_culled;    /* the native of the search with one player was asked to go on */
void gn_cull(Sh4 *c) { (void)c; g_culled = 1; }
static int g_steps_run; /* instructions that the interpreter was asked for */
static void one_step(Sh4 *c, u16 op) { (void)c; (void)op; g_steps_run++; }
u16 mem_read16_slow(u32 a) { (void)a; return 0; }
u32 mem_read32_slow(u32 a) { (void)a; return 0; }

static u64 g_x;
static u32 rnd(void) { g_x ^= g_x << 13; g_x ^= g_x >> 7; g_x ^= g_x << 17; return (u32)(g_x >> 16); }
static u32 below(u32 n) { return (u32)(((u64)rnd() * n) >> 32); }
static int one_in(u32 n) { return below(n) == 0; }
static f32 rand_m(f32 to) { return (f32)((double)to * ((double)rnd() / 2147483648.0 - 1.0)); }

enum { C_ONE, C_TWO, C_FORM, C_COMES, C_ALIVE, C_DEAD, C_AGAIN, C_DIED, C_LOADED, C_ACT, C_LEFT, C_NOROOM, C_NOWHERE, C_JUMP,
       C_FIRST, C_ALWAYS, C_OTHER, C_CASINO, C_KEPT, C_NOPTR, C_WATCH, C_MODE, C_SHORT, C_OFF, C_FULL, C_QUIET, C_TOP, C_LAST, NCELL };
static const char *const k_cell[NCELL] = {"one player", "two players", "the other form", "objects that come in", "places with a living object",
    "dead places", "an object that comes back", "starts after a death", "stages loaded", "acts changed", "places let go", "no room for an object",
    "nowhere", "jumps", "in the first search only", "always there", "only the other one near", "Casinopolis", "a kept position",
    "a pointer that is none", "a watched line", "another mode of the FPU", "too few instructions", "switched off in a mixed run",
    "the way at its end", "steps that ask nothing", "back at the branch, on the next place", "the last place comes in"};
static u64 g_cell[NCELL], g_steps, g_left_out, g_looked;
static u32 g_bad, g_plant;
static void bad(const char *fmt, ...) {
    if (g_bad++ >= (g_plant ? 0u : 8u)) return;
    va_list ap;
    va_start(ap, fmt);
    printf("  step %llu: ", (unsigned long long)g_steps); vprintf(fmt, ap); printf("\n");
    va_end(ap);
}

/* ---- the game's memory ---- */
#define KINDS 40u
#define OWNER 0x8CA00000u
#define TABLE 0x8CA00100u
#define RECORDS 0x8CA10000u
#define STACK 0x8C00F000u
#define WHO 0x8CA08000u /* the player's position; the camera's and the other one's behind it */
static u8 *at(u32 a) { return g_ram_arr + (a & (RAM_SIZE - 1u)); }
static u32 ld32(u32 a) { u32 v; memcpy(&v, at(a), 4); return v; }
static s32 lds16(u32 a) { s16 v; memcpy(&v, at(a), 2); return v; }
static f32 ldf(u32 a) { return u2f(ld32(a)); }
static void st32(u32 a, u32 v) { memcpy(at(a), &v, 4); }
static void st16(u32 a, u32 v) { const u16 h = (u16)v; memcpy(at(a), &h, 2); }
static void stf(u32 a, f32 v) { st32(a, f2u(v)); }
#define ENTRY(i) (OF_LIST + 16u * (i))
#define COUNT() ((u32)lds16(OF_COUNT))

static u32 g_start; /* the record that the stage starts at */
static f32 g_walk[3]; /* the way the player goes in a step */

/* ---- the game's test of a place, from the description of its code ---- */
static int far_from(f32 ax, f32 ay, f32 az, f32 range) { return ax * ax > range || ay * ay + ax * ax > range || az * az + (ay * ay + ax * ax) > range; }
static int comes_in(u32 i, const u32 *o, u32 other, int *why) {
    const u32 e = ENTRY(i), record = ld32(e + 8), row = TABLE + 20u * ((u32)lds16(record) & 0x7FFFu);
    const s32 kind = lds16(row + 2);
    *why = 0;
    if (!(kind & 1) && (kind & 2)) { *why = C_ALWAYS; return 1; }
    if ((kind & 4) && ld32(OF_VISIBLE) == 0) { *why = C_FIRST; return 1; }
    const f32 range = kind & 1 ? ldf(row + 4) : 160000.0f, x = ldf(record + 8), y = ldf(record + 12), z = ldf(record + 16);
    if (!far_from(u2f(o[0]) - x, u2f(o[1]) - y, u2f(o[2]) - z, range)) return 1;
    if (!other || far_from(x - ldf(other), y - ldf(other + 4), z - ldf(other + 8), 1600.0f)) return 0;
    *why = C_OTHER;
    return 1;
}

/* ---- the routines that write the list: through the native at each one's head, as the game calls them ---- */
static void head(u32 pc) {
    RecompFront fe;
    Sh4 *const c = &g_cpu;
    c->pc = pc;
    if (!objfar_lookup(pc, &fe)) { bad("no native at %08X", (unsigned)pc); return; }
    const int was = g_steps_run;
    fe.fn(c);
    if (g_steps_run != was + 1) bad("%08X does not run its first instruction", (unsigned)pc);
}
static void range_of(u32 row) {
    static const u32 k_odd[] = {0u, 0x80000000u, 0x7F800000u, 0x7FC00000u, 0xC2C80000u, 0x00000001u};
    const f32 r = one_in(6) ? fabsf(rand_m(4000.0f)) : 20.0f + (f32)below(600);
    st32(row + 4, one_in(40) ? k_odd[below(6)] : f2u(r * r));
}
static void place_new(u32 i) {
    const u32 rec = RECORDS + 32u * i;
    static f32 heap[3];
    if (i == 0 || one_in(12)) for (int k = 0; k < 3; k++) heap[k] = rand_m(k == 1 ? 600.0f : 9000.0f);
    st16(rec, below(KINDS) | (one_in(3) ? 0x8000u : 0u));
    for (u32 k = 0; k < 3; k++) stf(rec + 8u + 4u * k, heap[k] + rand_m(700.0f));
    if (one_in(300)) st32(rec + 8u + 4u * below(3), one_in(2) ? 0x7FC00000u : 0x7F800000u);
}
static void entry_new(u32 i, u32 rec) { st32(ENTRY(i), 0); st16(ENTRY(i) + 2, 0x8000u); st32(ENTRY(i) + 8, rec); st32(ENTRY(i) + 12, 0); }
static void to_start(void) {
    for (u32 k = 0; k < 3; k++) stf(WHO + 4u * k, ldf(RECORDS + 32u * g_start + 8u + 4u * k) + rand_m(300.0f));
    for (int k = 0; k < 3; k++) g_walk[k] = 0;
}
static void load_stage(void) {
    static const u8 k_kind[] = {0, 0, 0, 1, 1, 1, 1, 0, 4, 5, 2, 3};
    const u32 table = TABLE, n = one_in(4) ? 1u + below(40) : one_in(8) ? OF_MAX : 200u + below(700);
    st32(OF_OWNER, OWNER);
    st32(OWNER + 4, table);
    for (u32 k = 0; k < KINDS; k++) { st16(table + 20u * k + 2, one_in(3) ? 0 : k_kind[below(k < 6 ? 9 : 12)]); range_of(table + 20u * k); }
    head(OF_CLEAR);
    for (u32 i = 0; i < n; i++) place_new(i);
    head(OF_ADD);
    for (u32 i = 0; i < n; i++) entry_new(i, RECORDS + 32u * i);
    st16(OF_COUNT, n);
    st32(OF_VISIBLE, 0);
    st16(OF_LEVEL, one_in(12) ? OF_CASINO : 1 + below(8));
    g_start = below(n);
    to_start();
    g_cell[C_LOADED]++;
}
/* the player dies: the places near the start whose objects were killed for good are there again */
static void after_death(void) {
    const u32 n = COUNT();
    to_start();
    head(OF_RESET);
    for (u32 i = 0; i < n; i++) if (!((u32)lds16(ENTRY(i) + 2) & 0x10u)) { st16(ENTRY(i) + 2, 0x8000u); at(ENTRY(i))[1] = 0; }
    st32(OF_VISIBLE, one_in(2) ? 0 : 1);
    g_cell[C_DIED]++;
}
static void change_act(void) {
    /* places that are kept (bit 14) move to the front, the act's own come behind them; or a part is let go */
    u32 n = COUNT(), m = 0;
    if (one_in(2)) {
        head(OF_COMPACT);
        for (u32 i = 0; i < n; i++) if (one_in(3)) { memmove(at(ENTRY(m)), at(ENTRY(i)), 16); m++; }
        const u32 more = 1u + below(OF_MAX - m);
        head(OF_ADD);
        for (u32 i = 0; i < more && m + i < OF_MAX; i++) { place_new(m + i); entry_new(m + i, RECORDS + 32u * (m + i)); }
        n = m + more;
        g_cell[C_ACT]++;
    } else {
        /* (what is let go stays in the list as a dead place, or the list gets shorter) */
        head(OF_RELEASE);
        for (u32 i = 0; i < n; i++) if (one_in(3)) st16(ENTRY(i) + 2, 0); else if (!lds16(ENTRY(i) + 2)) st16(ENTRY(i) + 2, 0x8000u);
        g_cell[C_LEFT]++;
    }
    /* the records that moved places are the ones they had: only positions of new ones are new */
    st16(OF_COUNT, n < 1 ? 1 : n);
    g_start = below(COUNT());
}

/* ---- one step of the game: the search, then what the objects do ---- */
static int door(u32 pc) { /* the native at pc runs; 0: there is none */
    RecompFront fe;
    if (!objfar_lookup(pc, &fe)) return 0;
    g_culled = 0;
    g_recomp_front[RECOMP_SLOT(OF_TWO_YES)].fn = NULL;
    fe.fn(&g_cpu);
    return 1;
}
static void search(u32 form, u32 at_o, u32 other) {
    static u16 want[OF_MAX + 1];
    Sh4 *const c = &g_cpu;
    const u32 n = COUNT(), o[3] = {ld32(at_o), ld32(at_o + 4), ld32(at_o + 8)};
    const u32 yes = form == 2 ? OF_TWO_YES : OF_ONE_YES, end = form == 2 ? OF_TWO_END : OF_ONE_END;
    const u32 next = form == 2 ? OF_TWO_NEXT : OF_ONE_NEXT, begin = form == 2 ? OF_TWO : OF_ONE, back = form == 2 ? OF_TWO_BACK : OF_ONE_BACK;
    if (form == 1) other = 0;
    u32 nw = 0, asked = 0, last = 0;
    int left = lds16(OF_LEVEL) == OF_CASINO;
    if (left) g_cell[C_CASINO]++;
    for (u32 i = 0; i < n; i++) {
        const s32 fl = lds16(ENTRY(i) + 2);
        if (fl >= 0) { g_cell[C_DEAD]++; continue; }
        if (fl & 1) { g_cell[C_ALIVE]++; continue; }
        int why;
        last = (u32)fl & 2u;
        asked++;
        if (comes_in(i, o, other, &why)) { want[nw++] = (u16)i; if (why) g_cell[why]++; }
    }
    /* what may stand in the way, once in a while */
    const u32 odd = one_in(60) ? 1 + below(5) : 0, sp = STACK + 4u * below(8);
    u32 kept = OF_MAX + 1, none = OF_MAX + 1;
    if (odd == 1) { /* a kept position: only where the place is looked at (one that comes in always is) */
        if (nw) { kept = want[below(nw)]; st16(ENTRY(kept) + 2, (u32)lds16(ENTRY(kept) + 2) | 2u); left = 1; g_cell[C_KEPT]++; }
    } else if (odd == 2) {
        if (nw) { none = want[below(nw)]; st32(ENTRY(none) + 8, ld32(ENTRY(none) + 8) ^ (one_in(2) ? 0x20000000u ^ 0x8C000000u : 2u)); left = 1; g_cell[C_NOPTR]++; }
    } else if (odd == 3) { g_code_line[(sp & (RAM_SIZE - 1u)) >> 5] = 1; left = 1; g_cell[C_WATCH]++; }
    c->fpscr = odd == 4 ? (one_in(2) ? FPSCR_PR : FPSCR_SZ) : 0;
    if (odd == 4) { left = 1; g_cell[C_MODE]++; }
    c->slice_left = odd == 5 ? (s32)below(OF_CHARGE * n) : 10000000;
    if (odd == 5) { left = 1; g_cell[C_SHORT]++; }
    if (g_mixed && !g_objfar_on) { left = 1; g_cell[C_OFF]++; }

    for (int i = 0; i < 16; i++) { c->r[i] = rnd(); c->fr[i] = rnd(); }
    const u32 word = rnd();
    st32(sp, word);
    c->r[15] = sp;
    c->fr[14] = o[0]; c->fr[13] = o[1]; c->fr[15] = o[2];
    c->sr = rnd() & 1u;
    if (form == 2) { c->r[8] = n; c->r[11] = OF_LIST; c->r[12] = other; }
    else { c->r[9] = n - 1; c->r[12] = OF_LIST; c->r[8] = 1; }
    c->pc = begin;
    const u32 seen0 = g_objfar_seen;
    const s32 slice0 = c->slice_left;
    if (!door(begin)) bad("no native at %08X", (unsigned)begin);
    if (left) {
        const int given = form == 2 ? c->pc == OF_TWO_BACK && c->r[8] == n - 1 && c->r[11] == OF_LIST && c->slice_left == slice0 - 3
                                    : g_culled && c->pc == begin && c->slice_left == slice0;
        if (!given || (c->pc != begin && !(c->sr & 1u))) bad("a search that is the game's was answered (%u)", (unsigned)odd);
        if (g_of.good || g_of.live) bad("something is kept behind a search of the game's own");
        /* the game's own search brings in the places; now and then the native is asked where one comes back to */
        if (nw && kept > OF_MAX && none > OF_MAX && !g_plant) {
            const u32 i = want[below(nw)];
            if (form == 2) { c->r[11] = ENTRY(i); c->r[8] = n - 1 - i; } else { c->r[12] = ENTRY(i); c->r[9] = n - 1 - i; }
            c->pc = next;
            door(next);
            if (form == 2 ? c->pc != (i + 1 == n ? OF_TWO_END : OF_TWO_BACK) || c->r[11] != ENTRY(i + 1) || c->r[8] != n - 2 - i : !g_culled || c->pc != next)
                bad("the way back into the game's own search is another one");
            c->pc = back;
            if (!door(back) || (form == 2 ? c->pc != OF_TWO_TOP : !g_culled || c->pc != back)) bad("the game's own loop does not go on");
        }
    } else {
        u32 k = 0;
        for (;;) {
            const u32 e = form == 2 ? c->r[11] : c->r[12], rest = form == 2 ? c->r[8] : c->r[9], i = (e - OF_LIST) / 16u;
            if (rest != n - 1 - i) bad("%u places left at place %u of %u", (unsigned)rest, (unsigned)i, (unsigned)n);
            if (c->sr & 1u) bad("T is set");
            if (c->pc == end) {
                if (k != nw) bad("%u of %u objects came in", (unsigned)k, (unsigned)nw);
                if (i != n) bad("the search ends at place %u of %u", (unsigned)i, (unsigned)n);
                if (ld32(sp) != (asked ? last : word)) bad("the stack word is %08X, not %08X", (unsigned)ld32(sp), (unsigned)(asked ? last : word));
                break;
            }
            if (c->pc != yes) { bad("the native leaves at %08X", (unsigned)c->pc); break; }
            if (k >= nw || want[k] != i) { bad("place %u comes in, not %d", (unsigned)i, k < nw ? want[k] : -1); break; }
            const u32 row = form == 2 ? c->r[9] : c->r[10], rec = form == 2 ? c->r[10] : c->r[11];
            if (rec != ld32(e + 8) || row != TABLE + 20u * ((u32)lds16(rec) & 0x7FFFu)) bad("place %u: its record or its row is another one", (unsigned)i);
            const s32 kind = lds16(row + 2);
            if (c->fr[12] != (kind & 1 ? ld32(row + 4) : kind & 2 ? OF_ALWAYS : OF_RANGE)) bad("place %u: its range is another one", (unsigned)i);
            k++;
            /* the game's own code makes the object, if there is room */
            if (one_in(9)) g_cell[C_NOROOM]++;
            else { st16(e + 2, (u32)lds16(e + 2) | 1u); g_cell[C_COMES]++; }
            for (int j = 0; j < 8; j++) c->r[j] = rnd();
            /* it comes back to the loop's end, or to its branch back with the next place */
            const int up = one_in(2);
            if (up) { if (form == 2) { c->r[11] += 16u; c->r[8] -= 1u; } else { c->r[12] += 16u; c->r[9] -= 1u; } SET_T(c, 1); }
            if (up && i + 1 == n) {
                if (k != nw) bad("%u of %u objects came in", (unsigned)k, (unsigned)nw);
                g_cell[C_LAST]++;
                break;
            }
            if (up) g_cell[C_TOP]++;
            c->pc = up ? back : next;
            st32(sp, rnd());
            if (k == nw) { /* the word that is left is that of a place asked behind this one */
                asked = 0;
                for (u32 j = i + 1; j < n; j++) { const s32 fl = lds16(ENTRY(j) + 2); if (fl < 0 && !(fl & 1)) { asked = 1; last = (u32)fl & 2u; } }
            }
            const u32 now = ld32(sp);
            if (!door(c->pc)) { bad("no native at %08X", (unsigned)c->pc); break; }
            if (c->pc == end && !asked && ld32(sp) != now) bad("the stack word is written though no place is asked");
            if (c->pc == end && !asked) st32(sp, word);
        }
        if (slice0 - c->slice_left < (s32)(OF_CHARGE * n)) bad("%d instructions counted for %u places", (int)(slice0 - c->slice_left), (unsigned)n);
        if (g_objfar_seen == seen0) g_cell[C_QUIET]++;
        g_looked += g_objfar_seen - seen0;
        g_left_out += n;
    }
    if (kept <= OF_MAX) st16(ENTRY(kept) + 2, (u32)lds16(ENTRY(kept) + 2) & ~2u);
    if (none <= OF_MAX) st32(ENTRY(none) + 8, RECORDS + 32u * none);
    g_code_line[(sp & (RAM_SIZE - 1u)) >> 5] = 0;
    st32(OF_VISIBLE, 1);
}

static void step(void) {
    static u32 form = 2, other = 1, camera, last_form;
    static int quiet;
    /* the players */
    if (quiet) quiet--;
    else if (one_in(200)) quiet = 40; /* nothing moves */
    if (!quiet) {
        if (one_in(30)) for (int k = 0; k < 3; k++) g_walk[k] = one_in(3) ? 0 : rand_m(one_in(6) ? 60.0f : 9.0f);
        for (u32 k = 0; k < 3; k++) stf(WHO + 4u * k, ldf(WHO + 4u * k) + g_walk[k]);
        for (u32 k = 0; k < 3; k++) stf(WHO + 0x40u + 4u * k, ldf(WHO + 0x40u + 4u * k) + rand_m(12.0f));
        for (u32 k = 0; k < 3; k++) stf(WHO + 0x20u + 4u * k, ldf(WHO + 4u * k) + 20.0f * (f32)k);  /* the camera */
    }
    if (one_in(150) || !(fabsf(ldf(WHO)) < 40000.0f) || !(fabsf(ldf(WHO + 4)) < 40000.0f) || !(fabsf(ldf(WHO + 8)) < 40000.0f)) {
        const u32 near = RECORDS + 32u * below(COUNT());
        for (u32 k = 0; k < 3; k++) { const f32 v = ldf(near + 8u + 4u * k); stf(WHO + 4u * k, (fabsf(v) < 1e5f ? v : 0.0f) + rand_m(500.0f)); }
        g_cell[C_JUMP]++;
    }
    if (one_in(60)) {
        const u32 near = RECORDS + 32u * below(COUNT());
        for (u32 k = 0; k < 3; k++) { const f32 v = ldf(near + 8u + 4u * k); stf(WHO + 0x40u + 4u * k, (fabsf(v) < 1e5f ? v : 0.0f) + rand_m(50.0f)); }
    }
    if (one_in(700)) { st32(WHO + 4u * below(3), one_in(2) ? 0x7FC00000u : f2u(rand_m(1e30f))); g_cell[C_NOWHERE]++; }
    if (one_in(120)) camera ^= 1;
    if (one_in(120)) other ^= 1;
    if (one_in(150)) form ^= 3;
    if (one_in(500) && g_of.good) { g_of.way[0] = OF_FULL + 1; for (u32 i = 0; i <= OF_MAX; i++) { if (g_of.place[i].a != OF_NEVER) g_of.place[i].a += OF_FULL + 1; }
        for (u32 i = 0; i < 64; i++) if (g_of.group[i].a != OF_NEVER) g_of.group[i].a += OF_FULL + 1;
        g_cell[C_FULL]++; }
    if (g_mixed) g_objfar_on = (int)below(2);
    if (form != last_form) g_cell[C_FORM]++;
    last_form = form;
    g_cell[form == 2 ? C_TWO : C_ONE]++;
    search(form, camera ? WHO + 0x20u : WHO, other ? WHO + 0x40u : 0);
    /* the objects: a living one goes when it is far away, or is destroyed, for good or to come back */
    const u32 n = COUNT(), a = below(n);
    for (u32 k = 0; k < 40 && k < n; k++) {
        const u32 e = ENTRY((a + k) % n);
        const s32 fl = lds16(e + 2);
        if (fl >= 0 || !(fl & 1) || !one_in(8)) continue;
        if (one_in(3)) st16(e + 2, (u32)fl & 0x7FFEu);
        else { st16(e + 2, (u32)fl & 0xFFFEu); g_cell[C_AGAIN]++; }
    }
    if (one_in(1500)) load_stage();
    else if (one_in(300)) after_death();
    else if (one_in(700)) change_act();
}

int main(int argc, char **argv) {
    const u64 steps = argc > 1 ? strtoull(argv[1], NULL, 0) : 200000;
    g_x = 88172645463325252ull ^ (argc > 2 ? strtoull(argv[2], NULL, 0) * 0x9E3779B97F4A7C15ull : 0);
    g_plant = (u32)(g_of_plant = argc > 3 ? atoi(argv[3]) : 0);
    for (u32 i = 0; i < 65536; i++) g_ops[i] = one_step;
    g_objfar_on = 1;
    /* the lookup: these addresses and no others, only in the fast engine, only while the code is the game's */
    static const u32 k_pc[] = {OF_TWO_NEXT, OF_TWO, OF_TWO_BACK, OF_ONE_NEXT, OF_ONE, OF_ONE_BACK, OF_CLEAR, OF_ADD, OF_RELEASE, OF_COMPACT, OF_RESET};
    RecompFront fe;
    u32 found = 0;
    for (u32 pc = 0x8C090000u; pc < 0x8C093000u; pc += 2) {
        int mine = 0;
        for (u32 i = 0; i < 11; i++) mine |= k_pc[i] == pc;
        const int given = objfar_lookup(pc, &fe);
        found += (u32)given;
        if (given != mine) bad("the lookup at %08X", (unsigned)pc);
    }
    for (u32 i = 0; i < 11; i++) {
        g_changed = OF_LO + below(OF_BYTES);
        if (objfar_lookup(k_pc[i], &fe)) bad("%08X is given with other code", (unsigned)k_pc[i]);
        g_changed = 0;
        g_fast = 0;
        if (objfar_lookup(k_pc[i], &fe)) bad("%08X is given in the exact engine", (unsigned)k_pc[i]);
        g_fast = 1;
        g_objfar_on = 0;
        if (objfar_lookup(k_pc[i], &fe)) bad("%08X is given while the switch is off", (unsigned)k_pc[i]);
        g_mixed = 1;
        if (!objfar_lookup(k_pc[i], &fe)) bad("%08X is not given in a mixed run", (unsigned)k_pc[i]);
        g_mixed = 0;
        g_objfar_on = 1;
    }
    load_stage();
    for (g_steps = 0; g_steps < steps; g_steps++) {
        if (g_steps == steps - steps / 8) g_mixed = 1; /* the last eighth is a mixed run */
        step();
        if (g_plant && g_bad) break;
    }
    if (g_plant) {
        printf("objfar: %s: planted fault %u %s\n", g_bad ? "OK" : "FAIL", (unsigned)g_plant, g_bad ? "found" : "not found");
        return !g_bad;
    }
    u32 missing = 0;
    for (int i = 0; i < NCELL; i++) {
        printf("  %-32s %llu\n", k_cell[i], (unsigned long long)g_cell[i]);
        if (!g_cell[i]) { missing++; printf("  never met: %s\n", k_cell[i]); }
    }
    printf("objfar: %s: %llu steps, %llu objects came in, %.2f of %.0f places asked for in a step, %u mistakes, %u kinds never met\n",
           g_bad || missing || found != 11 ? "FAIL" : "OK", (unsigned long long)steps, (unsigned long long)g_cell[C_COMES],
           (double)g_looked / (double)steps, (double)g_left_out / (double)steps, (unsigned)g_bad, (unsigned)missing);
    return g_bad || missing || found != 11;
}

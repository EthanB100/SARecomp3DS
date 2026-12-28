/* Which of the game's routines the lookup gives out, and when (host only, no game data; source/core/natives/game_native.c,
 * included here whole). The forged calls of tests/routines_check.c begin where a native is running already, and both ways of a
 * switch give the same game. So neither they nor two runs side by side show a native that is given out for changed code, or one
 * whose switch does nothing.
 *
 *   - every address of the table is found, and no other in main RAM, by either of its addresses (0x0C, 0x8C)
 *   - the natives that the lookup gives out by a switch (k_sw, written by hand and not taken from the table): for every value of
 *     g_routines each is given exactly when its bit is set, and every other native always (also the places in RAM's mirror where
 *     the pass over the object pairs is taken up again: there the native itself asks its switch)
 *   - the code that each of them stands for (k_sw too), with the routines it answers along with its own and their literal pools:
 *     with any one byte of it changed the lookup gives nothing; the bytes beside it change nothing
 *   - in a mixed run (core/keymix.h) the lookup gives a door in their place, whatever the switch says then; for every value of
 *     g_routines the door runs the native when its bit is set, and what stands behind it when it is not
 *
 * Whether k_sw names all the code that the game runs there, only the game can say: tests/routines_check.c, built with
 * -DROUTINES_REAL, asks it.
 *
 *   clang -O2 -std=gnu11 -w -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource tests/native_lookup_check.c \
 *         -o build/tests/native_lookup.exe
 *   build/tests/native_lookup.exe [PLANT]
 *
 * PLANT k is a planted fault, and the run must find it: that is its OK. 1 the code of the header's helper is not looked at, 2 the
 * lookup does not ask the header copy's switch, 3 its door does not, 4 its door asks the header's switch, 5 there are no doors,
 * 6 the last and shortest piece of the small sprite's code is not looked at, 7 the lookup does not ask its switch, 8 its door does not,
 * 9 the doors' places as they were, 16 of them.
 * Last line: "native_lookup: OK ..." (exit 0) or "native_lookup: FAIL ..." (exit 1). */
#include "core/natives/routines.h"
#include <stdarg.h>

static int g_plant, g_mixed;            /* g_mixed: a mixed run */
static int switch_on(int bit) {         /* RT_ON as it is, but for the planted faults */
    if (bit == RTN_HCOPY && (g_plant == 2 && !g_mixed || g_plant == 3 && g_mixed)) return 1;
    if (bit == RTN_SPRITE && (g_plant == 7 && !g_mixed || g_plant == 8 && g_mixed)) return 1;
    if (bit == RTN_HCOPY && g_plant == 4 && g_mixed) bit = RTN_HEAD;
    return RT_ON(bit);
}
#undef RT_ON
#define RT_ON(bit) switch_on(bit)
#include "core/natives/game_native.c"

/* what game_native.c takes from elsewhere */
#define recomp_code_ok not_this_one
#include "game_native2_alone.h"
#undef recomp_code_ok
u8 *g_vram, g_vram_dirty[VRAM_SIZE >> 12];
void (*g_io_write_hook)(u32 a, int size, u32 v);
u8 mem_read8_slow(u32 a) { return 0; }
u16 mem_read16_slow(u32 a) { return 0; }
u32 mem_read32_slow(u32 a) { return 0; }
u32 mem_w8_other(u32 a, u8 v) { return 0; }
u32 mem_w16_other(u32 a, u16 v) { return 0; }
u32 mem_w32_other(u32 a, u32 v) { return 0; }
void mem_code_write_range(u32 off, u32 len) {}
int g_routines, g_rt_check, g_rt_plant, g_fast;
void (*g_rt_pass)(Sh4 *c);              /* (the pairs' own check looks on here: platform/host/paircheck.c) */
u32 g_fsca_sin[0x4001];
void rt_env(void) {}
void rt_ref(int bit, const Sh4 *c, u32 pc, s32 left, s32 cost, const RtSpan *spans, int n) {}
void rt_cmp(int bit, const Sh4 *c, u32 pc, s32 left) {}

static u32 g_changed;                   /* the one byte in memory that is not the game's; 0: every byte is */
int recomp_code_ok(u32 lo, u32 bytes, u32 hash, u32 *epoch, u8 *ok) {
    return g_changed - lo >= bytes || (g_plant == 1 && lo == 0x8C654AA0u) || (g_plant == 6 && lo == 0x8C608C0Cu);
}

enum { NOBODY = 0, BEHIND = -1 };       /* who ran: a native (its bit), or what stands behind a door */
static int g_ran;
void rt_note(int bit, u32 n) { g_ran = bit; }
u32 keymix_mask(void) { return g_mixed && g_plant != 5; }
void keymix_behind(Sh4 *c) { g_ran = BEHIND; }
static void one_step(Sh4 *c, u16 op) {}

/* The natives that the lookup gives out by a switch: the address, the bit, and all the code that the native stands for. */
typedef struct Switched { u32 pc; int bit; struct { u32 lo, bytes; } code[4]; } Switched;
static const Switched k_sw[] = {
    /* the place on a path: the routine as far as the end of its loop, and the three functions that wrap a closed path */
    {0x8C089738u, RTN_PATH, {{0x8C089738u, 0xC2u}, {0x8C0566C4u, 0xC0u}, {0x8C10D0D8u, 0x50u}, {0x8C10E698u, 0x60u}}},
    /* whether an object is near enough to stay, from both places: the routine, the measuring of the distance, a literal pool */
    {0x8C09190Cu, RTN_RANGE, {{0x8C09190Cu, 0xC6u}, {0x8C09105Au, 0x2Eu}, {0x8C091A00u, 0x18u}}},
    {0x8C091928u, RTN_RANGE, {{0x8C09190Cu, 0xC6u}, {0x8C09105Au, 0x2Eu}, {0x8C091A00u, 0x18u}}},
    /* every object against every other: the pass with the four routines and the two that they call, its literal pool */
    {0x8C0342E0u, RTN_PAIRS, {{0x8C03339Eu, 0xF7Eu}, {0x8C034440u, 0x28u}}},
    /* a polygon header: the routine with its literal pools and jump tables, and the helper that a texture's size goes through */
    {0x8C654DA0u, RTN_HEAD, {{0x8C654DA0u, 0x7ACu}, {0x8C654AA0u, 0x86u}}},
    /* the header handed to the library */
    {0x8C655560u, RTN_HCOPY, {{0x8C655560u, 0x2C8u}}},
    /* one item of the drawing state set, from its three places: the routine, the header's build and its copy */
    {0x8C605568u, RTN_STATE, {{0x8C605568u, 0x114u}, {0x8C654DA0u, 0x7ACu}, {0x8C655560u, 0x2C8u}}},
    {0x8C63FA28u, RTN_STATE, {{0x8C63FA28u, 0x60u}, {0x8C654DA0u, 0x7ACu}, {0x8C655560u, 0x2C8u}}},
    {0x8C63FA58u, RTN_STATE, {{0x8C63FA28u, 0x60u}, {0x8C654DA0u, 0x7ACu}, {0x8C655560u, 0x2C8u}}},
    /* a small sprite: the draw and its corners, the context, the texture and the polygon, the list */
    {0x8C63EEB4u, RTN_SPRITE, {{0x8C63EEB4u, 0x69Cu}, {0x8C605CECu, 0x11Cu}, {0x8C6064F0u, 0x5ACu}, {0x8C608C0Cu, 0x48u}}},
    /* the level's pieces that can move, made into collision triangles: the loop, the walk with a model's sets and points, the pools
     * and lists, the matrix library */
    {0x8C02907Au, RTN_PIECES, {{0x8C02907Au, 0x172u}, {0x8C028666u, 0x556u}, {0x8C02CEF4u, 0x15Cu}, {0x8C638E0Cu, 0x19ACu}}},
    /* the library's lights: the material set back; the matrices with the product, the point and the vector, the words' copy */
    {0x8C63ABC0u, RTN_LIGHTS, {{0x8C63ABC0u, 0x94u}}},
    {0x8C63AC54u, RTN_LIGHTS, {{0x8C63AC54u, 0x98u}, {0x8C6398BCu, 0x1D0u}, {0x8C638E0Cu, 0xC6u}, {0x8C604420u, 0x0Eu}}},
    /* a corner's sums: the loop over the lights, the main light's routine, the power; the distances with the root; the materials with
     * the power; the queue with the choice of each light's routine */
    {0x8C63C04Eu, RTN_LIGHTS, {{0x8C63C04Eu, 0x56u}, {0x8C63BB14u, 0xDCu}, {0x8C63AEE4u, 0x6Eu}}},
    {0x8C63C8ACu, RTN_LIGHTS, {{0x8C63C8ACu, 0x21Au}, {0x8C63A904u, 0x18u}}},
    {0x8C63CAC6u, RTN_LIGHTS, {{0x8C63CAC6u, 0x132u}, {0x8C63AEE4u, 0x6Eu}}},
    {0x8C63CD18u, RTN_LIGHTS, {{0x8C63CD18u, 0x4Cu}, {0x8C63C5FAu, 0x332u}}},
};
#define NSW (sizeof k_sw / sizeof k_sw[0])
static const Switched *switched(u32 pc) {
    for (u32 i = 0; i < NSW; i++) if (k_sw[i].pc == pc) return &k_sw[i];
    return NULL;
}
static int in_code(const Switched *s, u32 a) {
    for (u32 i = 0; i < 4; i++) if (a - s->code[i].lo < s->code[i].bytes) return 1;
    return 0;
}

static u32 g_bad;
static void bad(const char *fmt, ...) {
    if (g_plant || ++g_bad > 10) { g_bad += g_plant != 0; return; }
    va_list ap; va_start(ap, fmt); vprintf(fmt, ap); va_end(ap);
    printf("\n");
}
static RecompFn given(u32 pc) {
    RecompFront fe = {0};
    if (!game_native_lookup(pc, &fe)) return NULL;
    if (fe.n != 1) bad("%08X: a native with n = %d", pc, (int)fe.n);
    return fe.fn;
}

static void table(void) {
    u32 i = 0, found = 0;
    for (u32 k = 0; k < RAM_SIZE; k++) {        /* the even addresses of main RAM at 0x0C, then at 0x8C */
        const u32 pc = (k < RAM_SIZE / 2 ? 0x0C000000u : 0x8C000000u) + (k * 2 & (RAM_SIZE - 1));
        while (i < GN_N && k_gn[i].pc < pc) i++;
        const RecompFn want = i < GN_N && k_gn[i].pc == pc ? k_gn[i].fn : NULL;
        found += want != NULL;
        if (given(pc) != want) bad("%08X: %s", pc, want ? "not found, or another one" : "a native that the table does not have");
    }
    if (found != GN_N) bad("the table is not sorted, or has an address twice");
}

static void switches(void) {
    for (u32 v = 0; v <= RTN_BUILT; v++) {
        g_routines = (int)v;
        for (u32 i = 0; i < GN_N; i++) {
            const Switched *const s = switched(k_gn[i].pc);
            const int want = !s || v & s->bit;
            if ((given(k_gn[i].pc) != NULL) == (want != 0)) continue;
            if (s) bad("%08X, routines %u: %s", s->pc, v, want ? "not given with its bit on" : "given with its bit off");
            else bad("%08X, routines %u: not given: a native with a switch that k_sw does not name", k_gn[i].pc, v);
        }
    }
    g_routines = RTN_BUILT;
}

static u32 code(void) {
    u32 bytes = 0;
    for (u32 i = 0; i < NSW; i++) {
        const Switched *const s = &k_sw[i];
        g_changed = 0;                  /* (the last one's change may lie in this one's code) */
        if (!given(s->pc)) bad("%08X: not in the table", s->pc);
        for (u32 k = 0; k < 4 && s->code[k].bytes; k++) {
            bytes += s->code[k].bytes;
            for (g_changed = s->code[k].lo - 64; g_changed < s->code[k].lo + s->code[k].bytes + 64; g_changed++) {
                const int same = !in_code(s, g_changed);
                if ((given(s->pc) != NULL) != same)
                    bad("%08X: %s with %08X changed", s->pc, same ? "refused" : "given", g_changed);
            }
        }
    }
    g_changed = 0;
    return bytes;
}

/* every door has a place of its own in keymix_behind: those of k_sw, the glowing trails' (trails.c), the level's two (game_native.c gn_level_in) */
static void places(void) {
    static const u32 k_more[] = {0x8C63D354u, 0x8C63D5ACu, 0x8C0BFD40u, 0x8C0C017Eu, 0x8C6214B4u, 0x8C0519C0u, 0x8C0986FAu};
    u32 of[KEYMIX_PLACES] = {0};
    for (u32 i = 0; i < NSW + sizeof k_more / sizeof k_more[0]; i++) {
        const u32 pc = i < NSW ? k_sw[i].pc : k_more[i - NSW], k = g_plant == 9 ? (pc >> 2 ^ pc >> 9) & 15u : keymix_place(pc);
        if (of[k]) bad("%08X and %08X have one place in keymix_behind: find another factor (keymix.h)", of[k], pc);
        of[k] = pc;
    }
}

static void doors(void) {
    static RecompFn door[NSW];
    static Sh4 c;
    g_mixed = 1;
    for (u32 v = 0; v <= RTN_BUILT; v++) {
        g_routines = (int)v;
        for (u32 i = 0; i < GN_N; i++) {
            const Switched *const s = switched(k_gn[i].pc);
            const RecompFn fn = given(k_gn[i].pc);
            if (!s) {
                if (fn != k_gn[i].fn) bad("%08X, a mixed run: a native without a switch is not given as it is", k_gn[i].pc);
                continue;
            }
            RecompFn *const d = &door[s - k_sw];
            if (!v) *d = fn;
            if (!fn || fn == k_gn[i].fn || fn != *d) {
                bad("%08X, a mixed run, routines %u: %s", s->pc, v, !fn ? "nothing given" : fn == k_gn[i].fn ? "no door" : "another door");
                continue;
            }
            memset(&c, 0, sizeof c);    /* a call that every native declines, but it says that it was asked */
            c.pc = s->pc;
            c.slice_left = 1;
            g_ran = NOBODY;
            fn(&c);
            if (g_ran != (v & s->bit ? s->bit : BEHIND))
                bad("%08X, a mixed run, routines %u: the door runs %s", s->pc, v,
                    g_ran == BEHIND ? "what stands behind it" : g_ran == s->bit ? "the native" : "something else");
        }
    }
    g_mixed = 0;
}

int main(int argc, char **argv) {
    g_plant = argc > 1 ? atoi(argv[1]) : 0;
    g_ops[0] = one_step;                /* (memory is empty) */
    g_routines = RTN_BUILT;
    table();
    switches();
    const u32 bytes = code();
    doors();
    places();
    if (g_plant) {
        printf("native_lookup: %s planted fault %d: %u times\n", g_bad ? "OK" : "FAIL", g_plant, g_bad);
        return !g_bad;
    }
    printf("native_lookup: %s %u natives, %u of them by a switch: %u values of the switches, %u bytes of code changed one by one,"
           " the doors of a mixed run; %u wrong\n", g_bad ? "FAIL" : "OK", (u32)GN_N, (u32)NSW, RTN_BUILT + 1u, bytes, g_bad);
    return g_bad != 0;
}

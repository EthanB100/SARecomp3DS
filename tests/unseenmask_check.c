/* What the state lines leave out for the rules that leave work out (platform/host/unseenmask.c): the registers that the last
 * interrupt saved, Tails' dead stack words, and the records and dead words of the sheets of water. Forged: one word of memory or of the CPU has another value in the second of two
 * states. The mask must hide it exactly when a plain model says so, and put everything back. The words named are few, so most
 * cases take them, their neighbours and the ends of the ranges.
 * usage: unseenmask CASES [SEED]. tests/run.sh builds it again with each end of a range one step off: that must be found */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define putenv _putenv
#endif
#include "platform/host/unseenmask.c"

u8 g_ram_arr[RAM_SIZE + RAM_PAD];
u8 *g_ram = g_ram_arr;
Sh4 g_cpu;
u32 g_sq[16];

static u32 g_x;
static u32 rnd(void) { g_x ^= g_x << 13; g_x ^= g_x >> 17; g_x ^= g_x << 5; return g_x; }
static u32 any(void) { return rnd() ^ rnd() << 11; }
static void wr(u32 o, u32 v) { memcpy(g_ram_arr + o, &v, 4); }

/* The model has its own numbers: the file's may be planted */
static int is_list(u32 v) { return ((v & 0x1F000000u) == 0x0C000000u && (v & 0xFFFFFFu) >= 0xF00000u) || v >> 26 == 0x38u; }
static int in(u32 v, u32 lo, u32 hi) { return v >= lo && v < hi; }
static u32 g_free;
static int walk(void) { return in(rd(0x892758u), 0x8C664A30u, 0x8C664A52u); }
static int hidden(u32 o) { /* nothing of the word at o is in the line, whatever it holds */
    const u32 sp = g_cpu.r[15];
    if (walk() && (in(o, 0x892660u, 0x892760u) || o == 0x65EA28u || o == 0x00FA2Cu)) return 1;
    if (in(o, 0x02D540u, 0x02D960u) || in(o, 0x6BB000u, 0x73F000u)) return 1;                       /* the water: records, */
    if (in(o, 0x00B000u, 0x00C400u) && in(sp, 0x8C00A000u, 0x8C00F401u) && o < (sp & 0xFFFFFCu)) return 1;  /* deep words, */
    if (g_free <= 128u && in(o, 0x88E040u, 0x88E040u + 64u * g_free)) return 1;                     /* matrices not in use */
    return in(o, 0x00F134u, 0x00F1D0u) && in(sp, 0x8C00A000u, 0x8C00F401u) && o < (sp & 0xFFFFFFu);
}
static int list_word(u32 o) {
    return in(o, 0xC000u, 0x10000u) || in(o, 0x749040u, 0x749080u) || in(o, 0x890000u, 0x890400u) || in(o, 0x892660u, 0x892760u) || o == 0x65EA28u;
}
static u32 seen(u32 o) { return hidden(o) || (list_word(o) && is_list(rd(o))) ? 0u : rd(o); }

/* the ends of the ranges, r0, the place of the stop: a case takes a word up to 8 bytes beside one */
static const u32 k_edge[] = {0x892660u, 0x892700u, 0x892708u, 0x892758u, 0x892760u, 0x65EA28u, 0x00FA2Cu, 0x00F134u, 0x00F1CCu, 0x00F1D0u, 0x749040u, 0x749080u,
                             0x02D540u, 0x02D960u, 0x6BB000u, 0x73F000u, 0x00B000u, 0x00C400u};
#define N(a) (sizeof(a) / sizeof *(a))
static u32 place(void) {
    switch (rnd() % 10u) {
    case 8: return 0x88E020u + (rnd() % 0x900u & ~3u);
    case 9: return 0x00B800u + (rnd() % 0x1000u & ~3u);
    case 0: return 0x892600u + (rnd() % 0x180u & ~3u);
    case 1: case 2: return 0x00F0F0u + (rnd() % 0x120u & ~3u);
    case 3: return 0x65EA00u + (rnd() % 0x60u & ~3u);
    case 4: return 0x00C000u + (rnd() % 0x4000u & ~3u);
    default: return k_edge[rnd() % N(k_edge)] + 4u * (rnd() % 5u) - 8u;
    }
}
static u32 value(void) {
    static const u32 pc[] = {0x8C664A2Eu, 0x8C664A30u, 0x8C664A48u, 0x8C664A50u, 0x8C664A52u, 0x8C051794u};
    switch (rnd() & 7u) {
    case 0: case 1: return 0xACF00000u | (rnd() & 0xFFFFCu);
    case 2: return 0xE0000000u | (rnd() & 0x3FFFFFCu);
    case 3: return 0x8CEFFFFCu + (rnd() & 4u);
    case 4: case 5: return pc[rnd() % N(pc)];
    default: return any();
    }
}

static u32 g_bad;
#define BAD(...) do { if (g_bad++ < 5) { printf("  "); printf(__VA_ARGS__); printf("\n"); } } while (0)

int main(int argc, char **argv) {
    const u32 cases = argc > 1 ? (u32)strtoul(argv[1], NULL, 0) : 20000u;
    static u8 before[RAM_SIZE];
    u32 walks = 0, dead = 0, water = 0, lists = 0, shown = 0;
    g_x = argc > 2 ? (u32)strtoul(argv[2], NULL, 0) * 2654435761u | 1u : 2463534242u;
    putenv("SA_UNSEEN_MASK=1");
    putenv("SA_TAILS_MASK=1");
    putenv("SA_WATER_MASK=1");
    for (u32 o = 0; o < RAM_SIZE; o += 4) wr(o, any() & 0x7FFFFFFFu);
    wr(VB_PTR, 0x8C7AC820u);
    wr(CONTEXT_PTR, 0x8C8A3000u);
    for (u32 i = 0; i < cases; i++) {
        static const u32 sps[] = {0x8C00F300u, 0x8C00F1CCu, 0x8C00F1D0u, 0x8C00F1D4u, 0x8C00F134u, 0x8C00F138u, 0x8C00F180u, 0x8C00F400u, 0x8C00F404u, 0x8C892700u, 0x8C00BFF8u, 0x8C00C3FCu};
        const u32 o = place(), sort = rnd() % 12u;
        g_cpu.r[15] = sps[rnd() % N(sps)];
        for (int k = 0; k < 8; k++) g_cpu.r_bank[k] = any();
        g_free = rnd() % 40u ? rnd() % 33u : 128u + rnd() % 3u;     /* (the matrix in use lies at 0x8C88E000) */
        wr(0x88F538u, 0x8C88E000u);
        wr(0x88F5D8u, 200u);
        wr(0x88F5DCu, 200u - g_free);
        g_cpu.spc = any();
        g_cpu.ssr = any();
        wr(0x892758u, rnd() & 1u ? 0x8C664A30u + (rnd() % 40u & ~1u) : value());
        const int w = walk();
        walks += (u32)w;
        if (sort < 9u) { /* a word of memory, two values */
            u32 want[2], got[2], v[2];
            for (int k = 0; k < 2; k++) {
                wr(o, v[k] = value());
                want[k] = seen(o);
                dead += in(o, 0xF134u, 0xF1D0u) && hidden(o);
                water += !in(o, 0xF134u, 0x10000u) && hidden(o) && !in(o, 0x892660u, 0x892760u) && o != 0x65EA28u;
                lists += !want[k] && !hidden(o);
                const Sh4 c = g_cpu;
                const int whole = i % 512u == 0;
                if (whole) memcpy(before, g_ram_arr, RAM_SIZE);
                unseen_mask(1);
                got[k] = rd(o);
                unseen_mask(0);
                if (rd(o) != v[k] || memcmp(&c, &g_cpu, sizeof c)) BAD("case %u: %06X or the CPU is not put back", i, o);
                if (whole && memcmp(before, g_ram_arr, RAM_SIZE)) BAD("case %u: memory is not put back", i);
            }
            shown += got[0] != got[1];
            if (got[0] != want[0] || got[1] != want[1])
                BAD("case %u: %06X with %08X, %08X: the line sees %08X, %08X, not %08X, %08X", i, o, v[0], v[1], got[0], got[1], want[0], want[1]);
        } else { /* the CPU's own copies */
            const Sh4 c = g_cpu;
            unseen_mask(1);
            const Sh4 m = g_cpu;
            if (unseen_mask_walk() != w) BAD("case %u: the walk %d, not %d", i, unseen_mask_walk(), w);
            unseen_mask(0);
            u32 zero = 0;
            for (int k = 0; k < 8; k++) zero += m.r_bank[k] == (w ? 0u : c.r_bank[k]);
            if (zero != 8 || m.spc != (w ? 0u : c.spc) || m.ssr != (w ? c.ssr & ~1u : c.ssr) || memcmp(m.r, c.r, sizeof c.r))
                BAD("case %u: the CPU's registers in the line", i);
            if (memcmp(&c, &g_cpu, sizeof c)) BAD("case %u: the CPU is not put back", i);
        }
    }
    printf("unseenmask: %u cases, %u with the interrupt in the library's walk, %u dead words of Tails, %u words of the water, %u places in a list, %u seen; %u wrong\n",
           cases, walks, dead, water, lists, shown, g_bad);
    return g_bad != 0;
}

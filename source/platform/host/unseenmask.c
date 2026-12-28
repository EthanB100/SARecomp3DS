/* Host only: the words that a model left at once leaves otherwise, out of the state lines (unseenmask.h). */
#include "platform/host/unseenmask.h"

#include <stdlib.h>
#include <string.h>

#include "core/hw/mem.h"
#include "core/sh4.h"

#define VB_PTR 0x88F58Cu            /* the vertex buffer's address; its points: x, y, 1/z and the colour, which is masked */
#define VB_END 0x7B0C00u
/* A model may have as many points as the table below has words. From 1,087 on they lie behind the buffer, in one that disc
 * reads use, whether the model is left or drawn (ninja_native.h); Lost World has one of 1,673. There too each one's
 * colour alone is masked: whatever else is there is compared by the three words before it */
#define POINTS 2048u
/* The same buffer holds the corners of the library's other kind of model (0x8C621E64 and its five sisters), 64 bytes each
 * from its start on: where it lies beyond the picture (six bits), its place, and a second line that goes through the store
 * queue with four words of eight set. The other four are what the queue held before: nobody reads them, the last two until
 * they have been set (0x8C622424 asks the line's last word). They are left out whether they are set or not: that last word
 * may be an old colour */
#define CORNER 64u
#define TABLE 0x03D760u             /* the points' offset colours */
#define TABLE_END (TABLE + 4u * POINTS)     /* another table begins there */
#define LISTS 0xF00000u             /* the lists in main RAM */
#define CLIPPER 0x8FFE48u            /* what the clip walk and the clipper work with: three words, and seven records */
#define CLIPPER_END 0x8FFE54u
#define RECORDS 0x8FFEC0u
#define RECORDS_END (RECORDS + 7u * 40u)
/* how far the lists go: two words, three in Kamui's context (below), and what Kamui makes of them when a picture's lists are
 * complete: an address, the size in a table of four words, and the most the see-through list has ever held (0x8C642524:
 * compared with nothing but the next size) */
static const u32 k_pointers[] = {0x890054u, 0x890058u, 0x890134u, 0x8A307Cu, 0x8A3080u, 0x8A3084u, 0x8A3088u, 0x8A31B0u};
#define N_POINTERS (sizeof k_pointers / sizeof *k_pointers)
/* and that size in the ring of Kamui's last 48 transfers, 32 bytes each: a number, from where (+ 4), to where (+ 12) and how
 * much (+ 20). Those from a list in RAM to the TA; in which places they stand depends on the textures sent before */
#define RING 0x8A2A78u
#define RINGS 48u
/* and the words that hold such an address, saved by a routine that writes a list: a place in a list in RAM or, over the store
 * queue, in either list. On the stack, among the words of the game's routines that draw flat pieces themselves (0x8C041EC4 and
 * those after it), and among the library's own. And r0 as the last interrupt found it, twice (BLOCK, BLOCK_R0): the routine that
 * writes a list leaves a place in it there, and the wait for the next picture (0x8C051790), where the interrupt comes, writes r0
 * before it reads it. Only with such a value: with another one in one of the two runs the lines differ */
#ifndef BLOCK                       /* (tests/unseenmask_check.c builds this file with each of these ends one step off, too) */
#define BLOCK 0x892660u             /* the registers of what an interrupt stopped (0x8C65E898), down from 0x8C892760, */
#endif
#ifndef BLOCK_END
#define BLOCK_END 0x892760u         /* and below them those that its handler saves first */
#endif
#define BLOCK_PC 0x892758u          /* where it was stopped */
#define BLOCK_R0 0x65EA28u
#define ENTRY_R0 0x00FA2Cu          /* r0 once more, by the interrupt's entry */
static const struct { u32 lo, hi; } k_saved[] = {{0x00C000u, 0x010000u}, {0x749040u, 0x749080u}, {0x890000u, 0x890400u},
                                                 {BLOCK, BLOCK_END}, {BLOCK_R0, BLOCK_R0 + 4u}};
#define N_SAVED (sizeof k_saved / sizeof *k_saved)
#define SAVED_WORDS ((0x4000u + 0x40u + 0x400u + (BLOCK_END - BLOCK) + 4u) / 4u)
/* The library's walk over a buffer of 96 KB of sound, 24 bytes a turn. With a rule that leaves work out the same interrupt comes
 * some instructions earlier or later, so in another turn of it: the registers saved then differ, and the CPU's own copies of
 * them, in that one line. They are left out when the last interrupt stopped this walk, and then alone */
#ifndef WALK
#define WALK 0x8C664A30u
#endif
#ifndef WALK_END
#define WALK_END 0x8C664A52u
#endif
/* SA_TAILS_MASK=1: what the model draw (0x8C037098) and what it calls leave on the main stack below r15, when the copies of
 * Tails are not drawn again (natives/tailsonce.h): only where they are dead */
#ifndef DEAD
#define DEAD 0x00F134u
#endif
#ifndef DEAD_END
#define DEAD_END 0x00F1D0u
#endif
/* SA_WATER_MASK=1: what a sheet of water leaves otherwise (natives/water.h), as watercheck.c's SA_WATER_DIGEST: the first free
 * record with the pieces' lists, the pool of records and what lies behind it for the near lists, the stack where only the making's
 * moved points and what is under them lie, as far as it is dead, and the places of the matrix stack above the one in use */
#ifndef HEADS
#define HEADS 0x02D540u
#endif
#ifndef HEADS_END
#define HEADS_END 0x02D960u
#endif
#ifndef POOL
#define POOL 0x6BB000u
#endif
#ifndef POOL_END
#define POOL_END 0x73F000u
#endif
#ifndef DEEP
#define DEEP 0x00B000u
#endif
#ifndef DEEP_END
#define DEEP_END 0x00C400u
#endif
#define MATRIX 0x88F538u            /* the matrix in use; and the most there can be and how many there are */
#define MATRIX_MOST 0x88F5D8u
#define MATRIX_DEPTH 0x88F5DCu
#define MATRICES 128u
static int in_list(u32 v) {
    return ((v & (RAM_SIZE - 1u)) >= LISTS && (v >> 24 & 0x1Fu) == 0x0Cu) || (v & 0xFC000000u) == 0xE0000000u;
}
#define CONTEXT_PTR 0x88FC14u
static int g_in_walk;
int unseen_mask_walk(void) { return g_in_walk; }

static u32 rd(u32 o) { u32 v; memcpy(&v, g_ram_arr + (o & (RAM_SIZE - 1u)), 4); return v; }
/* a corner's first word: those six bits, or the first word of the vertex that has been made of it */
static int corner(u32 o) { const u32 v = rd(o); return v < 64u || v == 0xE0000000u || v == 0xF0000000u; }

/* the parts one after another: kept and zeroed, or put back */
static void water_part(int on, u32 o, u32 n) {
    static u8 kept[(HEADS_END - HEADS) + (POOL_END - POOL) + (DEEP_END - DEEP) + 64u * MATRICES];
    static struct { u32 o, n; } part[4];
    static u32 parts, used;
    if (on) {
        part[parts].o = o;
        part[parts++].n = n;
        memcpy(kept + used, g_ram_arr + o, n);
        memset(g_ram_arr + o, 0, n);
        used += n;
    } else while (parts) {
        parts--;
        used -= part[parts].n;
        memcpy(g_ram_arr + part[parts].o, kept + used, part[parts].n);
    }
}
static void water_mask(int on) {
    if (!on) { water_part(0, 0, 0); return; }
    const u32 sp = g_cpu.r[15] & 0x1FFFFFFFu, m = rd(MATRIX) & 0x1FFFFFFFu, free = rd(MATRIX_MOST) - rd(MATRIX_DEPTH);
    const u32 to = sp < 0x0C00A000u || sp > 0x0C00F400u ? 0u : sp - 0x0C000000u;   /* (another stack: nothing is known of this one) */
    if (m >= 0x0C000000u && m < 0x0C000000u + LISTS - 64u * (MATRICES + 1u) && !(m & 7u) && free <= MATRICES)
        water_part(1, m - 0x0C000000u + 64u, 64u * free);
    water_part(1, HEADS, HEADS_END - HEADS);
    water_part(1, POOL, POOL_END - POOL);
    if (to > DEEP) water_part(1, DEEP, (to < DEEP_END ? to & ~3u : DEEP_END) - DEEP);
}

static void draw_mask(int on);
void unseen_mask(int on) {
    static int water = -1;
    if (water < 0) { const char *const v = getenv("SA_WATER_MASK"); water = v && atoi(v) != 0; }
    if (water && on) water_mask(1);
    draw_mask(on);
    if (water && !on) water_mask(0);
}

static void draw_mask(int on) {
    static int init, masking, tails;
    static u8 block[BLOCK_END - BLOCK], r0[2][4], dead[DEAD_END - DEAD];
    static u32 bank[8], spc, ssr, ndead;
    static u8 *lists;
    static u8 table[TABLE_END - TABLE], pointers[N_POINTERS][4], ring[RINGS][4], context[3][4], clip[CLIPPER_END - CLIPPER], rec[RECORDS_END - RECORDS];
    static u32 sq[16];
    static u32 colour[POINTS], vb, ctx, n, ns;
    static struct { u32 at, v; } saved[SAVED_WORDS];
    static struct { u32 at, v[4]; } line[16u * POINTS / CORNER];
    static u32 nl;
    if (!init) {
        const char *v = getenv("SA_UNSEEN_MASK");
        init = 1;
        masking = v && atoi(v) != 0 && (lists = malloc(RAM_SIZE - LISTS));
        v = getenv("SA_TAILS_MASK");
        tails = v && atoi(v) != 0;
    }
    u8 *const ram = g_ram_arr;
    if (tails) {
        if (on) {
            const u32 sp = g_cpu.r[15] & 0x1FFFFFFFu;
            ndead = sp < 0x0C00A000u || sp > 0x0C00F400u || sp <= 0x0C000000u + DEAD ? 0u
                    : sp - 0x0C000000u >= DEAD_END ? DEAD_END - DEAD : sp - 0x0C000000u - DEAD;
            memcpy(dead, ram + DEAD, ndead);
            memset(ram + DEAD, 0, ndead);
        } else memcpy(ram + DEAD, dead, ndead);
    }
    if (!masking) return;
    if (on) {
        vb = rd(VB_PTR) & (RAM_SIZE - 1u);
        ctx = rd(CONTEXT_PTR) & (RAM_SIZE - 1u) & ~3u;
        n = vb < VB_END && VB_END - vb <= 16u * POINTS ? POINTS : 0u;
        if (ctx > RAM_SIZE - 20u) ctx = RAM_SIZE - 20u;
        nl = 0;
        for (u32 o = vb; o < vb + 16u * n; o += CORNER) {
            /* two points, then: a place on the screen. The last ones in front of a corner may be a corner whose first line
             * alone has been written over by a later model's points */
            if (!corner(o) && !corner(o + CORNER)) continue;
            line[nl].at = o + 32u;
            memcpy(line[nl++].v, ram + o + 32u, 16);
            memset(ram + o + 32u, 0, 16);
        }
        for (u32 i = 0; i < n; i++) { memcpy(&colour[i], ram + vb + 16u * i + 12u, 4); memset(ram + vb + 16u * i + 12u, 0, 4); }
        memcpy(table, ram + TABLE, sizeof table);
        memset(ram + TABLE, 0, sizeof table);
        for (u32 i = 0; i < N_POINTERS; i++) { memcpy(pointers[i], ram + k_pointers[i], 4); memset(ram + k_pointers[i], 0, 4); }
        for (u32 i = 0; i < RINGS; i++) {
            u8 *const at = ram + RING + 32u * i;
            memcpy(ring[i], at + 20, 4);
            if (in_list(rd(RING + 32u * i + 4u)) && (rd(RING + 32u * i + 12u) & 0x1F000000u) == 0x10000000u) memset(at + 20, 0, 4);
        }
        memcpy(clip, ram + CLIPPER, sizeof clip);
        memset(ram + CLIPPER, 0, sizeof clip);
        memcpy(rec, ram + RECORDS, sizeof rec);
        memset(ram + RECORDS, 0, sizeof rec);
        memcpy(sq, g_sq, sizeof sq);
        memset(g_sq, 0, sizeof sq);
        for (u32 i = 0; i < 3; i++) { memcpy(context[i], ram + ctx + 8u * i, 4); memset(ram + ctx + 8u * i, 0, 4); }
        ns = 0;
        for (u32 k = 0; k < N_SAVED; k++) for (u32 o = k_saved[k].lo; o < k_saved[k].hi; o += 4) {
            const u32 v = rd(o);
            if (!in_list(v)) continue;
            saved[ns].at = o;
            saved[ns++].v = v;
            memset(ram + o, 0, 4);
        }
        g_in_walk = rd(BLOCK_PC) >= WALK && rd(BLOCK_PC) < WALK_END;
        if (g_in_walk) {
            memcpy(block, ram + BLOCK, sizeof block);
            memset(ram + BLOCK, 0, sizeof block);
            memcpy(r0[0], ram + BLOCK_R0, 4);
            memset(ram + BLOCK_R0, 0, 4);
            memcpy(r0[1], ram + ENTRY_R0, 4);
            memset(ram + ENTRY_R0, 0, 4);
            memcpy(bank, g_cpu.r_bank, sizeof bank);
            memset(g_cpu.r_bank, 0, sizeof bank);
            spc = g_cpu.spc;
            ssr = g_cpu.ssr;
            g_cpu.spc = 0;
            g_cpu.ssr &= ~1u;       /* the T bit: the walk's own comparison */
        }
        memcpy(lists, ram + LISTS, RAM_SIZE - LISTS);
        memset(ram + LISTS, 0, RAM_SIZE - LISTS);
    } else {
        memcpy(ram + LISTS, lists, RAM_SIZE - LISTS);
        if (g_in_walk) {
            memcpy(ram + BLOCK, block, sizeof block);
            memcpy(ram + BLOCK_R0, r0[0], 4);
            memcpy(ram + ENTRY_R0, r0[1], 4);
            memcpy(g_cpu.r_bank, bank, sizeof bank);
            g_cpu.spc = spc;
            g_cpu.ssr = ssr;
        }
        while (ns) { ns--; memcpy(ram + saved[ns].at, &saved[ns].v, 4); }
        for (u32 i = 3; i--;) memcpy(ram + ctx + 8u * i, context[i], 4);
        memcpy(g_sq, sq, sizeof sq);
        memcpy(ram + RECORDS, rec, sizeof rec);
        memcpy(ram + CLIPPER, clip, sizeof clip);
        for (u32 i = RINGS; i--;) memcpy(ram + RING + 32u * i + 20u, ring[i], 4);
        for (u32 i = N_POINTERS; i--;) memcpy(ram + k_pointers[i], pointers[i], 4);
        memcpy(ram + TABLE, table, sizeof table);
        for (u32 i = n; i--;) memcpy(ram + vb + 16u * i + 12u, &colour[i], 4);
        while (nl) { nl--; memcpy(ram + line[nl].at, line[nl].v, 16); }
    }
}

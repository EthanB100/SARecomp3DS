/* The proof of the sheets of water: see watercheck.h. */
#include "watercheck.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/game/sa_vars.h"
#include "core/hw/mem.h"
#include "core/natives/water.h"
#include "core/whole.h"
#include "host_env.h"
#include "core/natives/native_common.h" /* sh4_step1_body, ram_in: sh4_ops.h goes last */

#if WATER_BUILT

#define W_MAKING 0x8C02907Au
#define W_MADE 0x8C02918Cu
#define W_POOL 0x8C6BB1BCu
#define W_RECS (W_POOL + 192u * 64u)
#define W_SP 0x8C88F538u
#define W_NODES 0x8C02D548u     /* the last node made */
#define W_AGAIN 0x8C73ED04u     /* a piece to be made at the next step */
#define W_MOVES 0x08000000u     /* a piece that is made in every step */
#define W_FREE 0x8C02CF48u      /* r4: a node: it and its records are free */
#define W_AT(a) (g_ram_arr + ((a) & (RAM_SIZE - 1u)))

static struct { int on, forge, bend, junk, win; u64 dump; FILE *digest; } g_w;
static u32 g_rnd = 12345, g_said;
static u32 rnd(void) { g_rnd ^= g_rnd << 13; g_rnd ^= g_rnd >> 17; g_rnd ^= g_rnd << 5; return g_rnd; }
static u32 rnd_bend(void) { static u32 r = 0x2545F491u; r ^= r << 13; r ^= r >> 17; r ^= r << 5; return r; }    /* (the bends are the same ones off and on) */
static u32 rnd_flight(void) { static u32 r = 0x6C078965u; r ^= r << 13; r ^= r >> 17; r ^= r << 5; return r; }  /* (a flight's take none from the other questions) */
static u32 rd(u32 a) { u32 v; memcpy(&v, W_AT(a), 4); return v; }
static f32 rdf(u32 a) { f32 v; memcpy(&v, W_AT(a), 4); return v; }
static void wr(u32 a, u32 v) { memcpy(W_AT(a), &v, 4); }
static void wrf(u32 a, f32 v) { memcpy(W_AT(a), &v, 4); }

static const struct { u32 at, bytes; const char *name; } k_q[] = {
    {WA_AT_FLIGHT, 76, "flight"}, {WA_AT_OVER, 76, "over a model"}, {WA_AT_NEAR, 28, "near list"},
    {WA_AT_WAYS, 204, "six ways"}, {WA_AT_HEIGHTS, 76, "heights"}, {W_MAKING, 0, "making"}};
#define KINDS (sizeof k_q / sizeof k_q[0])
typedef struct Row { int level, act; u64 n[KINDS], some[KINDS], declined[KINDS], forged[KINDS], bad; } Row;
static Row g_row[64];
static int g_rows;
static u64 g_makings, g_bends, g_left, g_whole, g_sheets, g_refused;

static Row *row_of(void) {
    const int level = (s16)mem_read16(SA_V_LEVEL), act = (s16)mem_read16(SA_V_ACT);
    for (int i = 0; i < g_rows; i++) if (g_row[i].level == level && g_row[i].act == act) return &g_row[i];
    if (g_rows == 64) g_rows = 63;
    g_row[g_rows] = (Row){.level = level, .act = act};
    return &g_row[g_rows++];
}
static u32 kind_of(u32 at) { u32 k = 0; while (k < KINDS - 1u && k_q[k].at != at) k++; return k; }

/* ---- the parts of main RAM that a routine may write ---- */
typedef struct Part { u32 a, n; } Part;
#define PARTS 10
static struct { Part p[PARTS]; u32 n; u8 *was[PARTS], *ref[PARTS]; u32 room[PARTS]; } g_p;
static void part(u32 a, u32 n) {
    const u32 i = g_p.n++;
    g_p.p[i] = (Part){a, n};
    if (g_p.room[i] < n) {
        g_p.room[i] = n;
        g_p.was[i] = (u8 *)realloc(g_p.was[i], n);
        g_p.ref[i] = (u8 *)realloc(g_p.ref[i], n);
        if (!g_p.was[i] || !g_p.ref[i]) { printf("water check: no memory\n"); exit(2); }
    }
}
enum { P_QUESTION, P_STACK, P_WORDS, P_MATRICES, P_ERRNO, P_LISTED, P_POOL, P_HITS };
static void parts(const Sh4 *c, u32 k) {
    const u32 S = c->r[15];
    g_p.n = 0;
    part(k_q[k].bytes ? c->r[4] : S, k_q[k].bytes ? k_q[k].bytes : 24);
    part(S - 0x5000u, 0x5000);
    part(0x8C02D540u, 0x420);
    part(rd(W_SP), 0x800);
    part(0x8C7AC048u, 4);
    part(0x8C754E30u, 0x804);
    part(W_POOL, k_q[k].at == W_MAKING ? 0x8C73E1BCu - W_POOL : 192u * 64u);
    part(0x8C73E1BCu, 4 + 4 * 97);
    part(0x8C73ED2Cu, 12);
    part(0x8C88F538u, 0xA8);
}

static u8 *g_all;
static int g_all_now;
static Sh4 g_ref, g_was;
static int g_ran;
static int g_loud;      /* a question of the check's own with the game's message: that writes where it likes, and forge() puts all of main RAM back */

static void keep_all(void) {
    if (!g_all && !(g_all = (u8 *)malloc(RAM_SIZE))) { printf("water check: no memory\n"); exit(2); }
    memcpy(g_all, g_ram_arr, RAM_SIZE);
    g_all_now = 1;
    g_whole++;
}

/* the game's own routine from c's state, its writes taken back: they lie in g_p.ref */
static void reference(const Sh4 *c, u32 k) {
    static u32 turn;
    const u32 S = c->r[15], ret = k_q[k].at == W_MAKING ? W_MADE : c->pr, stores = g_cpu.mem_stores, gen = g_cpu.code_gen;
    g_was = *c;
    g_ref = *c;
    g_ref.stop = 0;
    parts(c, k);
    if (g_loud) g_all_now = 0;
    else if ((turn++ & 63u) == 0) keep_all();
    for (u32 i = 0; i < g_p.n; i++) memcpy(g_p.was[i], W_AT(g_p.p[i].a), g_p.p[i].n);
    u32 n = 0;
    do sh4_step1_body(&g_ref);
    while (!(g_ref.pc == ret && g_ref.r[15] == S) && ++n < 20000000u);
    g_ran = n < 20000000u;
    for (u32 i = g_p.n; i--;) {
        memcpy(g_p.ref[i], W_AT(g_p.p[i].a), g_p.p[i].n);
    }
    for (u32 i = g_p.n; i--;) memcpy(W_AT(g_p.p[i].a), g_p.was[i], g_p.p[i].n);
    g_cpu.mem_stores = stores;
    if (gen != g_cpu.code_gen) { printf("water check: the reference wrote watched code\n"); g_ran = 0; }
    if (g_all_now && memcmp(g_all, g_ram_arr, RAM_SIZE)) {
        u32 at = 0;
        while (g_all[at] == g_ram_arr[at]) at++;
        printf("water check: the reference of %s wrote elsewhere: %08X\n", k_q[k].name, (unsigned)(0x8C000000u + at));
        memcpy(g_ram_arr, g_all, RAM_SIZE);
        g_ran = 0;
    }
}

static void say(u32 k, const char *what, u32 a, u32 b, int forged) {
    Row *const w = row_of();
    w->bad++;
    if (g_said++ < 25)
        printf("water check MISMATCH: level %d act %d, making %llu, %s%s: %s: %08X, the game %08X (question %08X: %g %g %g %g, key %08X)\n",
               w->level, w->act, (unsigned long long)g_makings, forged ? "forged " : "", k_q[k].name, what, (unsigned)a, (unsigned)b,
               (unsigned)g_was.r[4], rdf(g_was.r[4]), rdf(g_was.r[4] + 4), rdf(g_was.r[4] + 8), rdf(g_was.r[4] + 12), (unsigned)g_was.r[5]);
    if (g_wa_plant) {   /* the test of the test: found, and the game that such a fault makes need not go on */
        printf("water check: FAULT: the planted fault %d is found\n", g_wa_plant);
        fflush(stdout);
        exit(9);
    }
}

/* a part of the memory: the first word that is another one */
static int same(u32 k, u32 i, u32 from, u32 n, const char *what, int forged) {
    const u8 *const a = W_AT(g_p.p[i].a) + from, *const b = g_p.ref[i] + from;
    if (!memcmp(a, b, n)) return 1;
    u32 o = 0, x, y;
    while (!memcmp(a + o, b + o, 4)) o += 4;
    memcpy(&x, a + o, 4);
    memcpy(&y, b + o, 4);
    char s[80];
    snprintf(s, sizeof s, "%s +%u", what, (unsigned)(from + o));
    say(k, s, x, y, forged);
    return 0;
}

/* nothing written but in the parts */
static void elsewhere(u32 k, int forged) {
    if (!g_all_now) return;
    g_all_now = 0;
    for (u32 i = 0; i < g_p.n; i++) memcpy(W_AT(g_p.p[i].a) - g_ram_arr + g_all, W_AT(g_p.p[i].a), g_p.p[i].n);
    if (memcmp(g_all, g_ram_arr, RAM_SIZE)) {
        u32 at = 0;
        while (g_all[at] == g_ram_arr[at]) at++;
        say(k, "written elsewhere", 0x8C000000u + at, 0, forged);
    }
}

/* What lies below the question's stack pointer: the game reads words there that it never set (water.c, "the stack") */
static void below(u32 k, int forged) {
    const u8 *const ref = g_p.ref[P_STACK], *const now = W_AT(g_p.p[P_STACK].a);
    for (u32 o = 0x5000u - 4u; o >= 0x5000u - WA_KEPT; o -= 4u) {
        u32 r, n;
        memcpy(&r, ref + o, 4);
        memcpy(&n, now + o, 4);
        if (r == n) continue;
        char s[40];
        snprintf(s, sizeof s, "the stack, %X below r15", (unsigned)(0x5000u - o));
        say(k, s, n, r, forged);
        return;
    }
}

static void answer(const Sh4 *c, u32 k, int forged) {
    static const u8 k_keeps[] = {0, 8, 9, 10, 11, 12, 13, 14, 15};
    int ok = 1;
    if (!g_ran) { say(k, "the reference did not end", c->pc, g_ref.pc, forged); return; }
    for (u32 i = 0; i < sizeof k_keeps; i++)
        if (c->r[k_keeps[i]] != g_ref.r[k_keeps[i]]) { char s[16]; snprintf(s, sizeof s, "r%u", k_keeps[i]); say(k, s, c->r[k_keeps[i]], g_ref.r[k_keeps[i]], forged); ok = 0; }
    for (u32 i = 12; i < 16; i++) if (c->fr[i] != g_ref.fr[i]) { say(k, "fr12 to fr15", c->fr[i], g_ref.fr[i], forged); ok = 0; }
    if (memcmp(c->xf, g_ref.xf, 64)) { say(k, "the matrix", c->xf[0], g_ref.xf[0], forged); ok = 0; }
    if (c->pc != g_ref.pc || c->pr != g_was.pr) say(k, "pc or pr", c->pc, g_ref.pc, forged);
    if (c->fpscr != g_ref.fpscr || c->gbr != g_ref.gbr || ((c->sr ^ g_ref.sr) & ~0x301u)) say(k, "fpscr, gbr or sr", c->fpscr, g_ref.fpscr, forged);
    if (!same(k, P_QUESTION, 0, k_q[k].bytes, "the question", forged)) return;
    same(k, P_WORDS, 0, 0x20, "the words", forged);
    same(k, P_POOL, 0, 192u * 64u, "the nodes", forged);
    if (memcmp(g_p.was[P_ERRNO], g_p.ref[P_ERRNO], 4)) same(k, P_ERRNO, 0, 4, "errno", forged);
    if (k_q[k].at == WA_AT_NEAR) {
        const u32 n = rd(0x8C73E1BCu);
        same(k, P_HITS, 0, 4u + 4u * (n < 97u ? n : 96u), "the near list", forged);
        s16 m;
        memcpy(&m, W_AT(0x8C754E30u), 2);
        same(k, P_LISTED, 0, 4u + 12u * (u32)(m < 0 ? 0 : m > 170 ? 170 : m), "the pieces near", forged);
    } else same(k, P_HITS, 0, 4u, "the near list", forged);
    same(k, 9, 0, 0xA8, "the matrix stack's words", forged);
    below(k, forged);
    elsewhere(k, forged);
    if (ok && c->r[0]) row_of()->some[k]++;
}

/* ---- a making ---- */
static u32 ref_word(u32 a) { u32 v; memcpy(&v, g_p.ref[P_POOL] + (a - W_POOL), 4); return v; }
static void made(const Sh4 *c, u32 at) {   /* at: where the native stops */
    const u32 k = kind_of(W_MAKING);
    if (!g_ran) { say(k, "the reference did not end", at, g_ref.pc, 0); return; }
    if (at != W_MADE) {     /* a piece was left to the game's own loop: that goes on to the end, and is compared, and main RAM is put back */
        static u8 *s_ram;
        if (!s_ram && !(s_ram = (u8 *)malloc(RAM_SIZE))) { printf("water check: no memory\n"); exit(2); }
        memcpy(s_ram, g_ram_arr, RAM_SIZE);
        const u32 stores = g_cpu.mem_stores;
        Sh4 t = *c;
        t.pc = at;
        t.stop = 0;
        u32 n = 0;
        do sh4_step1_body(&t);
        while (!(t.pc == W_MADE && t.r[15] == g_was.r[15]) && (t.pc & 0x1FFFFFFFu) - 0x0C000000u < RAM_SIZE && ++n < 20000000u);
        g_left++;
        if (t.pc == W_MADE && t.r[15] == g_was.r[15]) made(&t, W_MADE);
        else say(k, "left in the middle, and the game does not come to its end", t.pc, W_MADE, 0);
        memcpy(g_ram_arr, s_ram, RAM_SIZE);
        g_cpu.mem_stores = stores;
        return;
    }
    u32 nodes = 0, kn, kr, first;
    memcpy(&first, g_p.ref[P_WORDS] + 8, 4);
    if (rd(0x8C02D548u) != first) { say(k, "the last node", rd(0x8C02D548u), first, 0); return; }
    for (u32 N = first; N && nodes < 193u; N = rd(N), nodes++) {
        for (u32 o = 0; o < 64; o += 4)
            if (o != 16 && o != 20 && rd(N + o) != ref_word(N + o)) { say(k, "a node's word", rd(N + o), ref_word(N + o), 0); return; }
        u32 a = rd(N + 16), b = ref_word(N + 16), n = 0, before = 0;
        for (; a && b && n < 9000u; n++) {
            for (u32 o = 8; o < 64; o += 4)
                if (rd(a + o) != ref_word(b + o)) {
                    char s[60];
                    snprintf(s, sizeof s, "node %u record %u +%u", (unsigned)nodes, (unsigned)n, (unsigned)o);
                    say(k, s, rd(a + o), ref_word(b + o), 0);
                    return;
                }
            if (rd(a + 4) != before) { say(k, "the record before", rd(a + 4), before, 0); return; }
            before = a;
            a = rd(a);
            b = ref_word(b);
        }
        if (a || b || before != rd(N + 20)) { say(k, "a list's end", before, rd(N + 20), 0); return; }
    }
    memcpy(&kn, W_AT(0x8C02D540u), 4);
    memcpy(&kr, g_p.ref[P_WORDS], 4);
    u32 fa = 0, fb = 0;
    for (; kn && fa < 9000u; kn = rd(kn)) fa++;
    for (; kr && fb < 9000u; kr = ref_word(kr)) fb++;
    if (fa != fb) say(k, "the free records", fa, fb, 0);
    same(k, 8, 0, 12, "the three words", 0);
    if (rd(0x8C02D544u) != *(u32 *)(void *)(g_p.ref[P_WORDS] + 4)) say(k, "the free nodes", rd(0x8C02D544u), 0, 0);
    for (u32 i = 0; i < 16; i++) if (c->r[i] != g_ref.r[i]) { char s[16]; snprintf(s, sizeof s, "r%u", (unsigned)i); say(k, s, c->r[i], g_ref.r[i], 0); }
    for (u32 i = 0; i < 16; i++) if (c->fr[i] != g_ref.fr[i]) { char s[16]; snprintf(s, sizeof s, "fr%u", (unsigned)i); say(k, s, c->fr[i], g_ref.fr[i], 0); }
    if (c->fpul != g_ref.fpul) say(k, "fpul", c->fpul, g_ref.fpul, 0);
    if (memcmp(c->xf, g_ref.xf, 64)) say(k, "the matrix", c->xf[0], g_ref.xf[0], 0);
    same(k, P_MATRICES, 0, 0x800, "the matrix stack and the unused places in it", 0);
    below(k, 0);
    elsewhere(k, 0);
    row_of()->some[k] += nodes != 0;
}

/* the piece of this step that could be a sheet, the one with the most points (Chaos 4: hundreds; Hot Shelter: 32): its object, or 0 */
static u32 sheet_of(const Sh4 *c) {
    u32 best = 0, most = 23;
    for (u32 i = 0; i < c->r[13] && i < 192u; i++) {
        const u32 obj = rd(c->r[15] + 0x318u + 4u * i), fl = rd(c->r[15] + 24u + 4u * i);
        if ((fl & 0x08000000u) && ram_in(obj, 52) && ram_in(rd(obj + 4), 40) && rd(rd(obj + 4) + 8) > most) { best = obj; most = rd(rd(obj + 4) + 8); }
    }
    return best;
}

static struct { u32 a, v, wait; } g_bent[2];
static u32 g_agains;
/* A piece that stands still is made again at the next step, 5 to one side. In turns: it goes, by the game's own routine for a piece that is no
 * longer near, and comes back into records that were free; or by the game's word for one that must be made anew (W_AGAIN), where the old
 * node stays in the list behind the new one. Eight times at most: the second way loses records. */
static int still_again(const Sh4 *c) {
    static u32 done;
    u32 n = 0, nodes[192];
    for (u32 at = rd(W_NODES); at && n < 192u; at = rd(at)) if (!(rd(at + 12) & W_MOVES) && ram_in(rd(at + 8), 52)) nodes[n++] = at;
    if (!n || done >= 8u) return 0;
    const u32 node = nodes[rnd_bend() % n], obj = rd(node + 8);
    if (done++ & 1u) wr(W_AGAIN, obj);
    else {
        const u32 stores = g_cpu.mem_stores;
        Sh4 t = *c;
        t.r[4] = node;
        t.pr = W_MAKING;
        t.pc = W_FREE;
        for (u32 k = 0; k < 100000u && t.pc != W_MAKING; k++) sh4_step1_body(&t);
        g_cpu.mem_stores = stores;
    }
    g_bent[1].a = obj + 8;
    g_bent[1].v = rd(obj + 8);
    g_bent[1].wait = 1;
    wr(obj + 8, f2u(rdf(obj + 8) + 5.0f));
    return 1;
}
static void bend(const Sh4 *c) {
    for (u32 i = 0; i < 2; i++) if (g_bent[i].a && !g_bent[i].wait--) { wr(g_bent[i].a, g_bent[i].v); g_bent[i].a = 0; }
    if (g_w.bend && g_makings % (u32)g_w.bend == (u32)g_w.bend - 5u && !g_bent[1].a && sheet_of(c)) g_agains += (u32)still_again(c);
    if (!g_w.bend || g_makings % (u32)g_w.bend) return;
    const u32 obj = sheet_of(c);
    if (!obj) return;
    const u32 m = rd(obj + 4), pts = rd(m), n = rd(m + 8), p = pts + 12u * (rnd_bend() % n), sets = rd(m + 12), kind = (u32)(g_bends++ % 9u);
    u32 a = 0, v = 0;
    switch (kind) {
    case 0: a = p; v = f2u(rdf(p) + 1.5f); break;
    case 1: a = obj + 8; v = f2u(rdf(a) + 2.0f); break;
    case 2: a = p + 8; v = f2u(rdf(a) - 1.5f); break;
    case 3: a = obj + 24; v = 0x300; break;
    case 4: a = obj + 36; v = f2u(1.25f); break;
    case 5: a = obj + 16; v = f2u(rdf(a) - 3.0f); break;
    case 6: a = (rd(sets + 4) + 6u) & ~3u; v = rd(a) ^ 0x00010001u; break;  /* two of the first strip's points */
    case 7: a = p + 4; v = 0x7FC00000u; break;
    default: a = p + 4; v = f2u(rdf(a) + 40.0f); break;     /* a wave as high as a house: still a sheet */
    }
    g_bent[0].a = a;
    g_bent[0].wait = 0;
    g_bent[0].v = rd(a);
    wr(a, v);
}

/* a near list names records: they must have their heights by then */
static u32 g_hit[97][16], g_hits;
static void hits_now(void) {
    g_hits = rd(0x8C73E1BCu);
    if (g_hits > 96u) g_hits = 96;
    for (u32 i = 0; i < g_hits; i++) memcpy(g_hit[i], W_AT(rd(0x8C73E1C0u + 4u * i)), 64);
}
static void hits_true(u32 k, int forged) {
    for (u32 i = 0; i < g_hits; i++)
        for (u32 o = 2; o < 16; o++) {
            const u32 is = rd(rd(0x8C73E1C0u + 4u * i) + 4u * o);
            if (g_hit[i][o] == is) continue;
            say(k, "a record in the near list without its heights", g_hit[i][o], is, forged);
            return;
        }
}

/* the places of the matrix stack above the one in use: nobody may read them, and not all are written as the game writes them */
static Part unused(void) {
    const u32 sp = rd(W_SP), most = rd(0x8C88F5D8u), depth = rd(0x8C88F5DCu);
    if (!ram_in(sp, 64) || (sp & 7u) || most - depth > 128u) return (Part){0, 0};
    return (Part){(sp & (RAM_SIZE - 1u)) + 64u, 64u * (most - depth)};
}

static void digest(void) {
    const Part k_not[] = {{0x02D540, 0x420}, {0x00B000, 0x4400}, {0x6BB000, 0x84000}, {0x892000, 0x3480}, unused()};
    u64 h = 1469598103934665603ull;
    for (u32 o = 0; o < RAM_SIZE; o += 8) {
        u64 v;
        for (u32 i = 0; i < 5; i++) if (o - k_not[i].a < k_not[i].n) o = k_not[i].a + k_not[i].n;
        memcpy(&v, g_ram_arr + o, 8);
        h = (h ^ v) * 1099511628211ull;
        h ^= h >> 29;
    }
    fprintf(g_w.digest, "%llu %016llX\n", (unsigned long long)g_makings, (unsigned long long)h);
    if (g_makings == g_w.dump) {
        FILE *const f = fopen("water_ram.bin", "wb");   /* (main RAM of this making, for a look at what differs) */
        if (f) { fwrite(g_ram_arr, 1, RAM_SIZE, f); fclose(f); }
    }
}

static void junk_words(const Sh4 *c);
static void junk(Sh4 *c) {
    if (!g_w.junk) return;
    /* and the registers that a call may leave as it likes: the game works with some that it never set */
    for (u32 i = 1; i < 8; i++) c->r[i] = rnd();
    for (u32 i = 0; i < 12; i++) c->fr[i] = rnd() & 1u ? 0x7F812345u ^ rnd() : f2u((f32)(rnd() & 1023u));
    c->fpul = rnd();
    junk_words(c);
}
/* the words of the stack that the answers do not keep, and the unused places of the matrix stack */
static void junk_words(const Sh4 *c) {
    const Part m = unused();
    for (u32 o = 0; o < m.n && o < 0x400u; o += 4) wr(0x8C000000u + m.a + o, rnd() & 1u ? 0x7F812345u ^ rnd() : f2u((f32)(rnd() & 1023u)));
    for (u32 a = c->r[15] - 0x3800u; a < c->r[15] - WA_KEPT; a += 4) wr(a, rnd() & 1u ? 0x7F812345u ^ rnd() : f2u((f32)(rnd() & 1023u)));
}

/* A native may hand the game back in the middle (a near list that is full, a slice that is nearly over): the interpreter goes on
 * from there to the return, that is compared as an answer, and main RAM is put back as it was in the middle. */
#define W_FULL 0x8C752B1Cu      /* s8: at 0 or above the game says that a near list is full */
static u64 g_back[3];           /* at the message of a full list; behind the call for the pieces near; inside of it */
static void handed_back(const Sh4 *c, u32 k, int forged) {
    static u8 *s_ram;
    if (!s_ram && !(s_ram = (u8 *)malloc(RAM_SIZE))) { printf("water check: no memory\n"); exit(2); }
    memcpy(s_ram, g_ram_arr, RAM_SIZE);
    const u32 stores = g_cpu.mem_stores;
    Sh4 t = *c;
    t.stop = 0;
    const int full = c->pc == 0x8C028D32u || c->pc == 0x8C028DF6u;
    g_back[full ? 0 : c->pc == 0x8C028C3Eu ? 1 : 2]++;
    if (full) g_all_now = 0;    /* (the message) */
    u32 n = 0;
    do sh4_step1_body(&t);
    while (!(t.pc == g_was.pr && t.r[15] == g_was.r[15]) && (t.pc & 0x1FFFFFFFu) - 0x0C000000u < RAM_SIZE && ++n < 2000000u);
    if (t.pc == g_was.pr && t.r[15] == g_was.r[15]) answer(&t, k, forged);
    else say(k, "handed back in the middle, and the game does not come to the return: r15 there", c->r[15], g_was.r[15] - 40u, forged);
    memcpy(g_ram_arr, s_ram, RAM_SIZE);
    g_cpu.mem_stores = stores;
}

/* ---- questions of the check's own ---- */
/* Tails' flight: a point at the edge of what the game refuses (its square of a reach, one for each kind of piece), in every direction */
static void forge_flight(const Sh4 *c, u32 k) {
    const u32 q = c->r[4], stores = g_cpu.mem_stores;
    u8 keep[76];
    memcpy(keep, W_AT(q), sizeof keep);
    for (int i = 0; i < g_w.forge; i++) {
        Sh4 t = *c;
        t.pc = WA_AT_FLIGHT;
        t.pr = 0x8C010000u;         /* (nobody goes there: both stop at the return) */
        if (rnd_flight() & 1u) t.r[6] = (t.r[6] & ~0x60000000u) | (rnd_flight() & 0x60000000u);
        const f32 square = rdf(0x8C112398u + (((t.r[6] & 0x60000000u) >> 13) << 2));
        const f32 reach = square > 0.0f && square < 1e12f ? sqrtf(square) : 100.0f;
        const u32 how = rnd_flight() % 8u;
        f32 p[3], s = 0.0f;
        for (u32 j = 0; j < 3; j++) { p[j] = (f32)(int)(rnd_flight() % 2001u - 1000u) * 0.001f; s += p[j] * p[j]; }
        const f32 far = how < 3 ? reach * (1.0f + (f32)(int)(rnd_flight() % 21u - 10u) * 6e-8f) : how == 3 ? reach * (0.5f + (f32)(rnd_flight() % 1000u) * 0.001f) :
                        how == 4 ? reach * 3.0f : how == 5 ? 1e20f : 40.0f;
        for (u32 j = 0; j < 3; j++) p[j] = s > 0.0f ? p[j] / sqrtf(s) * far : 0.0f;
        for (u32 j = 0; j < 3; j++) wrf(q + 4u * j, p[j]);
        if (how == 6) {             /* on an axis, at the edge itself */
            for (u32 j = 0; j < 3; j++) wrf(q + 4u * j, 0.0f);
            wrf(q + 4u * (rnd_flight() % 3u), rnd_flight() & 1u ? -reach : reach);
        } else if (how == 7) {      /* and what is no number, or hardly one */
            static const u32 k_odd[] = {0x7F800000u, 0xFF800000u, 0x7FC00000u, 0x80000000u, 0x00000123u, 0x7F812345u};
            wr(q + 4u * (rnd_flight() % 3u), k_odd[rnd_flight() % 6u]);
        }
        reference(&t, k);
        if (g_ran) {
            const Sh4 cpu = g_cpu;
            g_cpu = t;
            const int got = water_ask(&g_cpu, WA_AT_FLIGHT);
            const Sh4 end = g_cpu;
            g_cpu = cpu;
            row_of()->forged[k]++;
            if (got > 0) { answer(&end, k, 1); g_refused++; }
            else g_all_now = 0;     /* (left to the game: nothing to compare) */
            for (u32 j = g_p.n; j--;) memcpy(W_AT(g_p.p[j].a), g_p.was[j], g_p.p[j].n);
        }
        memcpy(W_AT(q), keep, sizeof keep);
    }
    g_cpu.mem_stores = stores;
}

static void forge(const Sh4 *c, u32 k) {
    const u32 at = k_q[k].at, q = c->r[4], bytes = at == WA_AT_NEAR ? 28u : k_q[k].bytes;
    u8 keep[256], words[0x20], hits[4 + 4 * 97], listed[0x804], *nodes = NULL;
    static u8 s_nodes[192 * 64], s_stack[0x5000], *s_all;
    nodes = s_nodes;
    if (at == WA_AT_FLIGHT) { forge_flight(c, k); return; }
    if (at == W_MAKING) return;
    const u32 S = c->r[15];
    water_true(1);
    memcpy(keep, W_AT(q), bytes); memcpy(words, W_AT(0x8C02D540u), 0x20); memcpy(hits, W_AT(0x8C73E1BCu), sizeof hits);
    memcpy(listed, W_AT(0x8C754E30u), sizeof listed); memcpy(nodes, W_AT(W_POOL), sizeof s_nodes); memcpy(s_stack, W_AT(S - 0x5000u), sizeof s_stack);
    const u32 errnum = rd(0x8C7AC048u), stores = g_cpu.mem_stores;
    const u8 full = *W_AT(W_FULL);
    for (int i = 0; i < g_w.forge; i++) {
        /* the node to aim at: the one asked for, or any for a near list */
        u32 N = rd(0x8C02D548u), n = 0;
        if (at == WA_AT_NEAR) for (n = rnd() % 4u; n && rd(N); n--) N = rd(N);
        else while (N && rd(N + 8) != c->r[5]) N = rd(N);
        if (!N) break;
        u32 rec = rd(N + 16);
        for (n = rnd() % 330u; n && rec && rd(rec); n--) rec = rd(rec);
        if (!rec) break;
        f32 p[3];
        const u32 how = rnd() % 8u, a = rec + 24u + 12u * (rnd() % 3u), b = rec + 24u + 12u * (rnd() % 3u);
        const f32 s = (f32)(rnd() % 17u) / 16.0f;
        for (u32 j = 0; j < 3; j++) {
            const f32 va = rdf(a + 4u * j), vb = rdf(b + 4u * j);
            p[j] = how == 0 ? va : how <= 2 ? va + (vb - va) * s : how == 3 ? rdf(rec + 8u + 4u * j) :
                   rdf(rec + 8u + 4u * j) + (f32)(int)(rnd() % 4001u - 2000u) * (how == 4 ? 0.1f : how == 5 ? 0.01f : 0.004f);
        }
        if (how != 0 || (rnd() & 1u)) p[1] += (f32)(int)(rnd() % 401u - 200u) * 0.25f;
        const u32 o = at == WA_AT_NEAR ? 4 : 0;
        for (u32 j = 0; j < 3; j++) wrf(q + o + 4u * j, p[j]);
        if (at == WA_AT_NEAR) {
            wrf(q, (f32)(rnd() % (how == 7 ? 1200u : 200u)) * 0.1f);
            for (u32 j = 0; j < 3; j++) wrf(q + 16u + 4u * j, (f32)(int)(rnd() % 201u - 100u) * 0.05f);
            if ((rnd() & 3u) == 0) {    /* a list that gets full, and the game says so or not */
                wrf(q, (f32)(200u + rnd() % 400u));
                if (rnd() & 1u) { *W_AT(W_FULL) = 0; g_loud = 1; }
            }
        }
        if (g_loud) {
            if (!s_all && !(s_all = (u8 *)malloc(RAM_SIZE))) { printf("water check: no memory\n"); exit(2); }
            memcpy(s_all, g_ram_arr, RAM_SIZE);
        }
        Sh4 t = *c;
        t.pc = at;
        t.pr = 0x8C010000u;         /* (nobody goes there: both stop at the return) */
        reference(&t, k);
        if (g_loud) memcpy(g_ram_arr, s_all, RAM_SIZE);
        if (!g_ran) { g_loud = 0; *W_AT(W_FULL) = full; break; }
        for (int again = 0; again < 2; again++) {
            const Sh4 cpu = g_cpu;
            g_cpu = t;
            water_true(0);
            const int got = water_ask(&g_cpu, at);
            if (at == WA_AT_NEAR) hits_now();
            water_true(1);
            if (at == WA_AT_NEAR && got > 0) hits_true(k, 1);
            const Sh4 end = g_cpu;
            g_cpu = cpu;
            if (got > 0) { answer(&end, k, 1); row_of()->forged[k]++; }
            else if (got < 0) handed_back(&end, k, 1);
            else g_all_now = 0;
            memcpy(W_AT(S - 0x5000u), s_stack, sizeof s_stack);
            memcpy(W_AT(0x8C02D540u), words, 0x20); memcpy(W_AT(0x8C73E1BCu), hits, sizeof hits);
            memcpy(W_AT(0x8C754E30u), listed, sizeof listed); memcpy(W_AT(W_POOL), nodes, sizeof s_nodes);
            wr(0x8C7AC048u, errnum);
            /* and once more on a slice that is nearly over behind the call for the pieces near, or inside of it */
            const s32 used = t.slice_left - end.slice_left;
            if (at != WA_AT_NEAR || got <= 0 || used <= 0) break;
            t.slice_left = WHOLE_ROOM + used - 1 - (s32)(rnd() % (rnd() & 1u ? 16u : (u32)used));
        }
        g_loud = 0;
        *W_AT(W_FULL) = full;
    }
    memcpy(W_AT(q), keep, bytes);
    g_cpu.mem_stores = stores;
    water_true(0);
}

/* The pieces since the last making that was seen: they may go, none may come */
static struct { u32 n, node[192], first[192]; int fresh; } g_seen = {.fresh = 1};
static void unseen(u32 k) {
    u32 n = 0;
    for (u32 N = rd(W_NODES); N && n < 192u; N = rd(N), n++) {
        if (g_seen.fresh) { g_seen.node[n] = N; g_seen.first[n] = rd(N + 16); continue; }
        u32 i = 0;
        while (i < g_seen.n && !(g_seen.node[i] == N && g_seen.first[i] == rd(N + 16))) i++;
        if (i < g_seen.n) continue;
        g_was = g_cpu;
        say(k, "a piece was made and nobody saw it: its model", rd(N + 8), 0, 0);
        g_seen.fresh = 1;       /* (said once) */
        n = (u32)-1;            /* and from the first one again */
        N = W_NODES;
    }
    if (g_seen.fresh) g_seen.n = n;
    g_seen.fresh = 0;
}

/* The fight with the fourth Chaos (level 17): one hit ends it, and what comes after it is played */
static struct { u64 won; int level, act, none; } g_fight = {0, -1, -1, 0};
static void fight(void) {
    const int level = (s16)mem_read16(SA_V_LEVEL);
    const u32 boss = rd(0x8C7A4558u), more = rd(0x8C7A455Cu);
    if (level == 17) {
        if (g_fight.won || !ram_in(boss, 64) || !ram_in(more, 128)) return;
        const f32 health = rdf(more + 112u);
        if (health > 1.0f) wrf(more + 112u, 1.0f);
        g_fight.none = health <= 0.0f ? g_fight.none + 1 : 0;   /* (a fight that begins has none yet, for a step) */
        if (g_fight.none == 60) g_fight.won = g_makings;
    } else if (g_fight.won && g_fight.level < 0) { g_fight.level = level; g_fight.act = (s16)mem_read16(SA_V_ACT); }
}

static void watch(Sh4 *c, u32 at, int what) {
    static int busy;
    const u32 k = kind_of(at);
    if (busy) return;
    busy = 1;
    if (what == WA_BEFORE) {
        if (at == W_MAKING) g_seen.fresh = 1;
        else if (g_w.on) unseen(k);
        if (at == W_MAKING) {
            g_makings++;
            if (g_w.win) fight();
            bend(c);
            if (g_w.digest) digest();
            if (g_w.on) g_sheets += sheet_of(c) != 0;
            /* now and then a slice that ends among the pieces: the rest of them is left to the game's own loop */
            if (g_w.on && g_w.forge && (g_makings % 23u) == 11u && c->slice_left > 9000) c->slice_left = 2300 + (s32)(rnd() % 6000u);
        }
        if (g_w.on) { water_true(1); reference(c, k); water_true(0); }
    } else if (g_w.on) {
        Row *const w = row_of();
        const u32 q = k_q[k].at == at ? k : kind_of(W_MAKING);  /* (behind a making pc is where it stopped) */
        if (what == WA_AFTER) {
            w->n[q]++;
            if (w->level == 9 && q != kind_of(W_MAKING)) say(q, "an answer in Casinopolis, which stays as it is", 1, 0, 0);
            if (q == kind_of(W_MAKING)) {
                /* every 16th time as a reader of the game's own finds the records: made whole by the routine for it */
                const u32 open = water_open_door();
                if (open) say(kind_of(W_MAKING), open & 1u ? "behind the door of a reader of the records the same door" : "no door at a reader of the records", 0, open, 0);
                const int whole = (g_makings & 15u) == 7u && water_ask(c, 0) > 0;
                if (!whole) water_true(1);
                made(c, at);
                if (!whole) water_true(0);
                if (g_w.junk) water_spoil(rnd);
            } else {
                if (at == WA_AT_NEAR) hits_now();
                water_true(1);
                if (at == WA_AT_NEAR) hits_true(q, 0);
                answer(c, q, 0);
                water_true(0);
                if (g_w.forge) forge(c, q);
                junk(c);
            }
        } else {
            if (what == WA_LEFT) { g_left++; handed_back(c, q, 0); }
            else w->declined[q]++;
            g_all_now = 0;
        }
    } else if (what == WA_AFTER && g_w.junk) {
        if (k_q[k].at == at && at != W_MAKING) junk(c);
        else {
            if (sheet_of(c)) junk_words(c);     /* (a renewed sheet leaves nothing of a making's work on the stack) */
            water_spoil(rnd);
        }
    }
    busy = 0;
}

static int num(const char *name) { const char *v = getenv(name); return v ? atoi(v) : 0; }

void water_check_open(void) {
    g_wa_plant = num("SA_WATER_PLANT");
    g_w.on = env_on("SA_WATER_CHECK");
    g_w.forge = num("SA_WATER_FORGE");
    g_w.bend = num("SA_WATER_BEND");
    g_w.junk = env_on("SA_WATER_JUNK");
    g_w.win = env_on("SA_WATER_WIN");
    if (getenv("SA_WATER_DIGEST")) g_w.digest = fopen(getenv("SA_WATER_DIGEST"), "w");
    g_w.dump = (u64)num("SA_WATER_DUMP");
    if (num("SA_WATER_SEED")) g_rnd = (u32)num("SA_WATER_SEED");
    if (g_w.on || g_w.digest || g_w.junk || g_w.bend || g_w.win) g_wa_watch = watch;
}

long water_check_close(void) {
    long bad = 0;
    u64 all = 0, forged = 0;
    if (g_w.digest) fclose(g_w.digest);
    if (g_w.win && !g_fight.won) printf("water fight: not won\n");
    else if (g_w.win) printf("water fight: won at making %llu, then level %d act %d\n", (unsigned long long)g_fight.won, g_fight.level, g_fight.act);
    if (!g_w.on) return 0;
    for (int i = 0; i < g_rows; i++) {
        const Row *const w = &g_row[i];
        bad += (long)w->bad;
        for (u32 k = 0; k < KINDS; k++) {
            if (!w->n[k] && !w->declined[k]) continue;
            printf("water check: level %d act %d, %s: %llu answered, %llu with a result, %llu forged, %llu left to the game\n", w->level, w->act,
                   k_q[k].name, (unsigned long long)w->n[k], (unsigned long long)w->some[k], (unsigned long long)w->forged[k],
                   (unsigned long long)w->declined[k]);
            all += w->n[k];
            forged += w->forged[k];
        }
    }
    printf("water check: %llu makings, %llu with a piece that may be a sheet, %llu bent, %u still ones made again, %llu left in the middle, %llu looks at all of main"
           " RAM\n", (unsigned long long)g_makings, (unsigned long long)g_sheets, (unsigned long long)g_bends, (unsigned)g_agains, (unsigned long long)g_left,
           (unsigned long long)g_whole);
    printf("water check: near lists handed back in the middle: %llu full, %llu behind the call, %llu inside of it\n", (unsigned long long)g_back[0],
           (unsigned long long)g_back[1], (unsigned long long)g_back[2]);
    if (g_refused) printf("water check: %llu forged flights refused\n", (unsigned long long)g_refused);
    printf("water check: %s: %llu answers, %llu forged, %ld mismatches\n", bad || !all ? "FAULT" : "OK", (unsigned long long)all,
           (unsigned long long)forged, bad);
    return bad;
}
#else   /* (a runner without the game's natives, a self-test's say, has no water to look at) */
void water_check_open(void) {}
long water_check_close(void) { return 0; }
#endif

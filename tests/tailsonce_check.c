/* The forged test of Tails drawn once (host only; source/core/natives/tailsonce.c, config tails_once): which models of which
 * drawings are left out.
 *
 *   clang -O2 -std=c11 -Isource tests/tailsonce_check.c -o build/tests/tailsonce.exe
 *   build/tests/tailsonce.exe [PICTURES [SEED [PLANT]]]
 *
 * The module sees what the natives show it: a context loaded or stored with its PR, the stack and a few registers, and the
 * models in between with their address, matrix, the place they go back to and the end of the see-through list. This test
 * makes pictures of such calls: objects of any kind, and Tails' own routine with its first drawing (either way in), now and
 * then the ball's blur, then two drawings more, or none (a follower). The models and matrices are few on purpose, so the same
 * ones come up in other objects, in other pictures and twice in one drawing; a copy moves now and then in one word of its
 * matrix; some models go into the see-through list, some are not finished, some come from elsewhere than the walk. What goes
 * into that list is written there, strips of the chip's records: with a full alpha, so that they hide what lies behind them,
 * or with one thing about them that does not.
 *
 * What must be left out this test knows from having made the calls, and keeps for itself: in one of the two drawings after a
 * first one of the same call of the routine, a model of that first drawing (not of the ones after it) with the same matrix,
 * drawn there from the walk, finished, and hiding what lies behind it. All else must be drawn: with the switch off, in Casinopolis, with other code
 * in the routine or the walk, beyond the 48 models that fit, everywhere outside.
 *
 * PLANT k switches on a planted fault (tailsonce.h g_to_plant); the run must then find a mistake: that is its OK. */
#include "core/natives/tailsonce.c"

#include <stdio.h>
#include <stdlib.h>

/* the stand-ins: main RAM, the code's check */
u8 g_ram_arr[RAM_SIZE + RAM_PAD];
u8 *g_ram = g_ram_arr;
u16 mem_read16_slow(u32 a) { (void)a; return 0; }
u32 mem_read32_slow(u32 a) { (void)a; return 0; }
OpFn g_ops[65536];
u8 g_code_line[(RAM_SIZE >> 5) + MEM_LINES_OVER];
static u32 g_other_code;    /* a range whose code is another one: its address, 0 none */
int recomp_range_ok(u32 lo, u32 bytes, u32 hash, u32 *epoch, u8 *ok) {
    (void)epoch; (void)ok;
    return bytes && hash && !(g_other_code >= lo && g_other_code < lo + bytes);
}

static u32 g_seed;
static u32 rnd(u32 n) { g_seed = g_seed * 1664525u + 1013904223u; return (g_seed >> 8) % n; }
static void put32(u32 a, u32 v) { memcpy(g_ram_arr + (a & (RAM_SIZE - 1)), &v, 4); }
static void put16(u32 a, u16 v) { memcpy(g_ram_arr + (a & (RAM_SIZE - 1)), &v, 2); }

typedef struct Model { u32 addr, mx[16]; int hides, whole, walk; } Model;
static Sh4 g_c;
static u32 g_bad, g_left, g_drew, g_pictures, g_list;
static struct { Model m[80]; u32 n; } g_kept;   /* what this test expects to be known */
static char g_where[96];

static void wrong(const char *what) {
    if (g_bad++ < 5) printf("  picture %u, %s: %s\n", g_pictures, g_where, what);
}

static void random_matrix(u32 *mx) { /* one of a few */
    const u32 k = rnd(5);
    for (u32 i = 0; i < 16; i++) mx[i] = 0x3F000000u + (k * 977u + i * 131u) * 64u;
}

/* The see-through list. A record of 32 bytes: its first word tells what it is; a strip's head has the blending in word 2 and
 * the picture in word 3, a point its colour in word 6. */
static void record(u32 w0, u32 w2, u32 w3, u32 w6) {
    for (u32 i = 0; i < 8; i++) put32(g_list + 4 * i, i == 0 ? w0 : i == 2 ? w2 : i == 3 ? w3 : i == 6 ? w6 : rnd(0x10000) * 65521u);
    g_list += 32;
}
/* What a model of the first drawing leaves there: nothing (a solid model), strips that hide what lies behind them, or strips
 * of which one does not */
static void strips(int hides) {
    static const u32 k_blend[] = {0x9011A4D2u, 0x2411A4D2u, 0x0811A4D2u, 0x9611A4D2u};
    const u32 n = hides ? rnd(4) : 1 + rnd(4), bad = hides ? n : rnd(n), how = hides ? 99 : 1 + rnd(8), from = g_list;
    for (u32 s = 0; s < n; s++) {
        const u32 f = s == bad ? how : 99, look = rnd(3), pts = 3 + rnd(5), at = rnd(pts);
        u32 kind = 0x828C000Eu, tsp = 0x9411A4D2u, pic = 0x080A7170u + rnd(4096); /* a picture of 565 */
        if (look == 1) { kind &= ~8u; pic = rnd(0x1000000) * 255u; }        /* none */
        if (look == 2) { tsp |= 0x00080000u; pic ^= 0x28000000u; }          /* its own alpha is not asked */
        if (f == 1) { kind |= 8u; tsp &= ~0x00080000u; pic = (pic & 0xC7FFFFFFu) | (rnd(2) ? 0x10000000u : 0u); } /* it is */
        if (f == 2) tsp = k_blend[rnd(4)];
        if (f == 3) kind |= 0x10u << rnd(3);
        if (f == 4) kind = rnd(4) << 29;
        record(kind, tsp, pic, rnd(0x10000) * 65521u);
        for (u32 i = 0; i < pts; i++) {
            const u32 a = f >= 5 && f <= 6 && i == at ? rnd(0xFE) : 0xFEu + rnd(2);
            record(f == 7 && i == at ? (4u + rnd(3)) << 28 : i + 1 == pts ? 0xF0000000u : 0xE0000000u,
                   0, 0, a << 24 | rnd(0x1000000));
        }
    }
    /* 8: the end is not where a record ends, or before the beginning */
    put32(TO_LIST, how != 8 ? g_list : rnd(2) ? g_list - 4 * (1 + rnd(7)) : from - 32 * (1 + rnd(4)));
}

/* one model, as the natives show it: left out, or drawn and then shown again */
static void one_model(const Model *m, int may) {
    g_c.r[4] = m->addr;
    memcpy(g_c.xf, m->mx, sizeof m->mx);
    g_c.pr = m->walk ? TO_WALK : 0x8C040740u;
    put32(TO_LIST, g_list);
    const int left = g_to.now && to_model(&g_c);
    if (left != may) wrong(left ? "left out what must be drawn" : "drew what lies there already");
    if (left) { g_left++; return; }
    g_drew++;
    strips(m->hides);
    g_c.pc = m->whole ? g_c.pr : 0x8C0370D4u;
    if (g_to.open) to_drew(&g_c);
}

static int known(const Model *m) {
    if (!m->walk) return 0;
    for (u32 i = 0; i < g_kept.n; i++)
        if (g_kept.m[i].addr == m->addr && !memcmp(g_kept.m[i].mx, m->mx, sizeof m->mx)) return 1;
    return 0;
}

static void context(u32 pr, int store) { g_c.pr = pr; TO_MARK(&g_c, store); }

/* a drawing of an animated object: goes back to `ret`; first: its models are the ones to know; again: they may be known */
static void drawing(u32 ret, const Model *m, u32 n, int first, int again) {
    const u32 sp = g_c.r[15];
    g_c.r[15] = sp - 12;                    /* its frame: a word, where it goes back to, r14 */
    put32(sp - 8, ret);
    context(TO_LOADED, 0);
    if (first) g_kept.n = 0;
    for (u32 i = 0; i < n; i++) {
        if (!rnd(9)) { context(0x8C03705Au, 0); context(0x8C03706Au, 1); }  /* a model with a context of its own */
        one_model(&m[i], again && known(&m[i]));
        if (first && m[i].walk && m[i].hides && m[i].whole && g_kept.n < TO_MAX) g_kept.m[g_kept.n++] = m[i];
    }
    g_c.r[15] = sp;
    context(ret, 1);
}

static u32 models(Model *m, u32 most) {
    const u32 n = 1 + rnd(most);
    for (u32 i = 0; i < n; i++) {
        m[i].addr = 0x8C254000u + 40u * rnd(12);
        random_matrix(m[i].mx);
        m[i].hides = rnd(8) != 0;
        m[i].whole = rnd(20) != 0;
        m[i].walk = rnd(15) != 0;
    }
    return n;
}

static void other_objects(void) {
    static const u32 k_ret[] = {0x8C0A1234u, 0x8C0BA9E8u, 0x8C0BAC60u, 0x8C0BAAC2u, 0x8C080000u};
    Model m[8];
    for (u32 k = rnd(3); k; k--) {
        snprintf(g_where, sizeof g_where, "another object");
        g_c.r[13] = 0x8C78C600u + rnd(3) * 0x40u;
        drawing(k_ret[rnd(5)], m, models(m, 8), 0, 0);
    }
    if (!rnd(2)) { /* models that no walk of an animated object draws */
        snprintf(g_where, sizeof g_where, "a model on its own");
        const u32 n = models(m, 8);
        for (u32 i = 0; i < n; i++) one_model(&m[i], 0);
    }
}

static void tails(int on) {
    Model first[80], again[80];
    const u32 n = models(first, rnd(12) ? 28 : 78);
    const int ball = !rnd(6), loop = rnd(5) != 0, curled = !rnd(6);
    const u32 body = models(again, 28);
    g_c.r[13] = 0x8C78C5A8u + rnd(2) * 4u;
    g_c.r[15] = 0x8C00F2C0u - rnd(4) * 16u;
    snprintf(g_where, sizeof g_where, "the first drawing");
    drawing(rnd(3) ? TO_AT_FIRST : TO_AT_BLENDED, first, n, 1, 0);
    if (ball) {
        snprintf(g_where, sizeof g_where, "the ball's blur");
        for (int k = 0; k < 2; k++) drawing(TO_AT_BALL, first, n, 0, 0);
    }
    if (loop) for (int k = 0; k < 2; k++) {
        if (curled) { /* the first drawing was the ball: the two after it are his body, the same in both */
            snprintf(g_where, sizeof g_where, "curled up, drawing %d", k + 2);
            for (u32 i = 0; i < body; i++) again[i].hides = 0;
            drawing(TO_AT_AGAIN, again, body, 0, on);
            continue;
        }
        memcpy(again, first, sizeof again);
        for (u32 i = 0; i < n; i++) {
            again[i].hides = 0;
            again[i].walk = rnd(15) != 0;
            if (!rnd(6)) again[i].mx[rnd(16)] ^= 1u << rnd(31);  /* it has moved: in both drawings that follow, not alike */
            if (!rnd(12)) again[i].addr = 0x8C254000u + 40u * (12 + rnd(3));
        }
        snprintf(g_where, sizeof g_where, "drawing %d", k + 2);
        drawing(TO_AT_AGAIN, again, n, 0, on);
    }
    if (!loop) { /* a follower: whatever is drawn next, another object's drawing among them, is drawn */
        Model m[4];
        g_c.r[13] = 0x8C78D000u;
        snprintf(g_where, sizeof g_where, "after a follower");
        drawing(0x8C0A1234u, m, models(m, 4), 0, 0);
        snprintf(g_where, sizeof g_where, "another call's drawing without a first one");
        drawing(TO_AT_AGAIN, first, n, 0, 0);
    }
    /* the routine's place once more without a first drawing: nothing may be known any more */
    if (loop && !rnd(4)) {
        snprintf(g_where, sizeof g_where, "a third drawing");
        drawing(TO_AT_AGAIN, first, n, 0, 0);
    }
}

int main(int argc, char **argv) {
    const u32 pictures = argc > 1 ? (u32)atoi(argv[1]) : 200000u;
    g_seed = argc > 2 ? (u32)atoi(argv[2]) : 1u;
    g_to_plant = argc > 3 ? atoi(argv[3]) : 0;
    u32 left_out[4] = {0};
    for (g_pictures = 0; g_pictures < pictures && !(g_to_plant && g_bad); g_pictures++) {
        const u32 k = rnd(10);  /* 0 the switch off, 1 Casinopolis, 2 other code */
        g_tails_once = k != 0;
        put16(SA_V_LEVEL, (u16)(k == 1 ? TO_CASINOPOLIS : rnd(9)));
        g_other_code = k == 2 ? k_code[rnd(CODES)].lo + rnd(0x30) : 0;
        const u32 was = g_left;
        g_list = 0xACF62400u + 32u * rnd(8);
        g_c.r[15] = 0x8C00F300u;
        other_objects();
        tails(k > 2);
        g_c.r[15] = 0x8C00F300u;
        other_objects();
        if (!rnd(3)) { tails(k > 2); g_c.r[15] = 0x8C00F300u; other_objects(); }
        left_out[k > 2 ? 3 : k] += g_left - was;
    }
    if (g_left != g_to_left) wrong("the count of the models left out");
    if (!g_to_plant && (!g_left || left_out[0] || left_out[1] || left_out[2])) wrong("nothing left out, or where nothing may be");
    if (g_to_plant) {
        if (g_bad) printf("tailsonce: OK: the planted fault %d is found in picture %u\n", g_to_plant, g_pictures);
        else printf("tailsonce: FAIL: the planted fault %d is not found\n", g_to_plant);
        return !g_bad;
    }
    printf("tailsonce: %s: %u pictures, %u models left out, %u drawn, %u wrong\n", g_bad ? "FAIL" : "OK", pictures, g_left, g_drew, g_bad);
    return g_bad != 0;
}

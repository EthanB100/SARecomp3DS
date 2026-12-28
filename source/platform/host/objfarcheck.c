/* The proof of the placed objects that are too far away: see objfarcheck.h. */
#include "objfarcheck.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/game/sa_vars.h"
#include "core/hw/mem.h"
#include "core/natives/objfar.h"
#include "host_env.h"
#include "core/natives/native_common.h" /* sh4_step1_body, ram_in: sh4_ops.h goes last */

static struct { int on, tour, jump, jump2, hide, kill, restart, game; } g_o;
static u32 g_rnd = 12345, g_said;
typedef struct Row { int level, act, form; u64 walks, in, declined, bad, older; } Row; /* a stage's searches */
static int g_open;  /* a search is under way */
static u64 g_half;  /* searches that the game's loop took over behind an object */
static Row g_row[64];
static int g_rows;
static u64 g_kills, g_restarts, g_jumps, g_hides, g_steps;
static Sh4 g_ref, g_was;
static u32 g_ref_word, g_from;

static u32 rnd(void) { g_rnd ^= g_rnd << 13; g_rnd ^= g_rnd >> 17; g_rnd ^= g_rnd << 5; return g_rnd; }

static Row *row_of(int form) {
    const int level = (s16)mem_read16(SA_V_LEVEL), act = (s16)mem_read16(SA_V_ACT);
    for (int i = 0; i < g_rows; i++)
        if (g_row[i].level == level && g_row[i].act == act && g_row[i].form == form) return &g_row[i];
    if (g_rows == 64) g_rows = 63;
    g_row[g_rows] = (Row){.level = level, .act = act, .form = form};
    return &g_row[g_rows++];
}

/* the answer begins at c: the game's own search from the same state, up to where the answer has to stop */
static void before(const Sh4 *c) {
    const u32 S = c->r[15], word = mem_read32(S), stores = g_cpu.mem_stores;
    g_was = *c;
    g_ref = *c;
    g_ref.stop = 0;
    g_from = c->pc;
    if (g_from == OF_TWO || g_from == OF_ONE) { g_half += (u64)g_open; g_open = 1; }
    u32 k = 0;
    do sh4_step1_body(&g_ref);
    while (g_ref.pc != OF_TWO_YES && g_ref.pc != OF_TWO_END && g_ref.pc != OF_ONE_YES && g_ref.pc != OF_ONE_END && ++k < 1000000u);
    g_ref_word = mem_read32(S);
    mem_write32(S, word);
    g_cpu.mem_stores = stores;
}

/* the player at a place near the one of a record */
static void place_of(u32 i, f32 *p) {
    const u32 record = mem_read32(OF_LIST + 16u * i + 8u);
    for (u32 k = 0; k < 3; k++) { const u32 v = mem_read32(record + 8u + 4u * k); memcpy(&p[k], &v, 4); }
}
static void put(u32 who, const f32 *p) {
    for (u32 k = 0; k < 3; k++) { u32 v; memcpy(&v, &p[k], 4); mem_write32(who + 0x20u + 4u * k, v); }
}

/* what the check does to the game behind a search */
static void moves(Sh4 *c) {
    static int goal = -1;
    static u32 hidden, hidden_for;
    const u32 who = mem_read32(SA_V_PLAYER0), other = mem_read32(SA_V_PLAYER0 + 4u), n = (u32)(s32)(s16)mem_read16(OF_COUNT);
    g_steps++;
    if (hidden && !--hidden_for) { mem_write32(SA_V_PLAYER0 + 4u, hidden); hidden = 0; }
    if (g_steps < 300 || !ram_in(who, 64) || n < 8 || n > OF_MAX) return;
    f32 p[3], t[3];
    for (u32 k = 0; k < 3; k++) { const u32 v = mem_read32(who + 0x20u + 4u * k); memcpy(&p[k], &v, 4); }
    if (g_o.tour) {
        if (goal < 0 || goal >= (int)n) goal = 0;
        place_of((u32)goal, t);
        const f32 x = t[0] - p[0], y = t[1] - p[1], z = t[2] - p[2], d = sqrtf(x * x + y * y + z * z);
        if (!(d > 2.0f * (f32)g_o.tour) || g_steps % 900 == 0) goal = (int)(((u32)goal + 1u + rnd() % 3u) % n);
        else {
            const f32 s = (f32)g_o.tour / d;
            p[0] += x * s; p[1] += y * s; p[2] += z * s;
            put(who, p);
        }
    }
    if (g_o.jump && g_steps % (u32)g_o.jump == 0) {
        place_of(rnd() % n, t);
        t[0] += (f32)(int)(rnd() % 900) - 450.0f; t[1] += (f32)(int)(rnd() % 200) - 60.0f; t[2] += (f32)(int)(rnd() % 900) - 450.0f;
        put(who, t);
        g_jumps++;
    }
    if (g_o.jump2 && ram_in(other, 64) && g_steps % (u32)g_o.jump2 == 0) {
        place_of(rnd() % n, t);
        t[0] += (f32)(int)(rnd() % 120) - 60.0f; t[2] += (f32)(int)(rnd() % 120) - 60.0f;
        put(other, t);
        g_jumps++;
    }
    if (g_o.hide && !hidden && other && g_steps % (u32)g_o.hide == 0) {
        hidden = other;
        hidden_for = 7;
        mem_write32(SA_V_PLAYER0 + 4u, 0);
        g_hides++;
    }
    if (g_o.kill && g_steps % (u32)g_o.kill == 0) {
        const u32 e = OF_LIST + 16u * (rnd() % n), fl = mem_read16(e + 2u);
        if ((fl & 0x8001u) == 0x8000u) { mem_write16(e + 2u, (u16)(fl & 0x7FFFu)); g_kills++; }
    }
    if (g_o.restart && g_steps % (u32)g_o.restart == 0) { /* the routine saves what it uses on the stack and returns to PR */
        c->pr = c->pc;
        c->pc = OF_RESET;
        g_restarts++;
    }
}

static void after(Sh4 *c) {
    Row *const w = row_of(c->pc == OF_TWO_YES || c->pc == OF_TWO_END ? 2 : 1);
    const int end = c->pc == OF_TWO_END || c->pc == OF_ONE_END;
    int bad = c->pc != g_ref.pc || mem_read32(c->r[15]) != g_ref_word;
    const Sh4 own = g_ref;
    if (g_ref.fr[0] != c->fr[0] && c->fr[0] == g_was.fr[0]) { g_ref.fr[0] = c->fr[0]; w->older++; }
    bad |= memcmp(c->r, g_ref.r, sizeof c->r) || memcmp(c->fr, g_ref.fr, sizeof c->fr) || memcmp(c->xf, g_ref.xf, sizeof c->xf) ||
           c->sr != g_ref.sr || c->pr != g_ref.pr || c->fpscr != g_ref.fpscr || c->fpul != g_ref.fpul || c->gbr != g_ref.gbr ||
           c->mach != g_ref.mach || c->macl != g_ref.macl || c->slice_left > g_was.slice_left;
    /* (behind the list's last place the game ends the loop itself) */
    if (end || (c->pc == OF_TWO_YES ? c->r[8] : c->r[9]) == 0) g_open = 0;
    if (end) w->walks++;
    else w->in++;
    if (bad) {
        w->bad++;
        if (g_said++ < 20) {
            const u32 k = c->pc == OF_TWO_YES || c->pc == OF_TWO_END ? 11u : 12u;
            printf("objfar check MISMATCH: level %d act %d, step %llu, from %08X place %d: at %08X place %d, the game at %08X place %d;",
                   w->level, w->act, (unsigned long long)g_steps, (unsigned)g_from, (int)((g_was.r[k] - OF_LIST) / 16u),
                   (unsigned)c->pc, (int)((c->r[k] - OF_LIST) / 16u), (unsigned)g_ref.pc, (int)((g_ref.r[k] - OF_LIST) / 16u));
            for (int i = 0; i < 16; i++) {
                if (c->r[i] != g_ref.r[i]) printf(" r%d %08X/%08X", i, (unsigned)c->r[i], (unsigned)g_ref.r[i]);
                if (c->fr[i] != g_ref.fr[i]) printf(" fr%d %08X/%08X", i, (unsigned)c->fr[i], (unsigned)g_ref.fr[i]);
            }
            if (c->sr != g_ref.sr) printf(" sr %08X/%08X", (unsigned)c->sr, (unsigned)g_ref.sr);
            if (c->pr != g_ref.pr) printf(" pr %08X/%08X", (unsigned)c->pr, (unsigned)g_ref.pr);
            printf("\n");
        }
    }
    if (g_o.game) { /* the game goes on with the answer of its own search, so what happens then is not the rule's doing */
        memcpy(c->r, own.r, sizeof c->r);
        memcpy(c->fr, own.fr, sizeof c->fr);
        memcpy(c->xf, own.xf, sizeof c->xf);
        c->pc = own.pc, c->sr = own.sr, c->pr = own.pr, c->fpscr = own.fpscr, c->fpul = own.fpul, c->gbr = own.gbr;
        c->mach = own.mach, c->macl = own.macl;
        mem_write32(c->r[15], g_ref_word);
    }
    if (end) moves(c);
}

static void watch(Sh4 *c, int what) {
    if (what == OF_BEFORE) before(c);
    else if (what == OF_AFTER) after(c);
    else row_of(c->pc == OF_TWO || c->pc == OF_TWO_NEXT || c->pc == OF_TWO_BACK ? 2 : 1)->declined++;
}

static int num(const char *name) { const char *v = getenv(name); return v ? atoi(v) : 0; }

void objfar_check_open(void) {
    g_of_plant = num("SA_OBJFAR_PLANT");
    if (!env_on("SA_OBJFAR_CHECK")) return;
    g_o.on = 1;
    g_o.tour = num("SA_OBJFAR_TOUR");
    g_o.jump = num("SA_OBJFAR_JUMP");
    g_o.jump2 = num("SA_OBJFAR_JUMP2");
    g_o.hide = num("SA_OBJFAR_HIDE");
    g_o.kill = num("SA_OBJFAR_KILL");
    g_o.restart = num("SA_OBJFAR_RESTART");
    g_o.game = num("SA_OBJFAR_GAME");
    if (num("SA_OBJFAR_SEED")) g_rnd = (u32)num("SA_OBJFAR_SEED");
    g_of_watch = watch;
}

long objfar_check_close(int missed) {
    long bad = 0;
    u64 walks = 0, in = 0;
    if (!g_o.on) return 0;
    for (int i = 0; i < g_rows; i++) {
        const Row *const w = &g_row[i];
        printf("objfar check: level %d act %d, %s: %llu searches, %llu objects came in, %llu left to the game, %llu mismatches"
               " (%llu times another fr0)\n", w->level, w->act, w->form == 2 ? "two players" : "one player",
               (unsigned long long)w->walks, (unsigned long long)w->in, (unsigned long long)w->declined, (unsigned long long)w->bad,
               (unsigned long long)w->older);
        bad += (long)w->bad;
        walks += w->walks;
        in += w->in;
    }
    printf("objfar check: %llu jumps, the other player gone %llu times, %llu places killed, %llu restarts\n",
           (unsigned long long)g_jumps, (unsigned long long)g_hides, (unsigned long long)g_kills, (unsigned long long)g_restarts);
    if (g_half) printf("objfar check: %llu searches were taken over by the game's own loop behind an object\n", (unsigned long long)g_half);
    bad += (long)g_half;
    /* a crash or a player who is stuck leaves most of the session undone: no wrong answer then says little */
    if (g_illegal_logs) printf("objfar check: the game crashed: %d%s illegal instructions\n", g_illegal_logs, g_illegal_logs >= 32 ? " or more" : "");
    if (missed) printf("objfar check: %d targets of the warp bot were not run\n", missed);
    const int undone = g_illegal_logs || missed || !walks;
    printf("objfar check: %s: %llu searches, %llu objects came in, %ld mismatches%s\n", bad || undone ? "FAULT" : "OK",
           (unsigned long long)walks, (unsigned long long)in, bad, undone ? ", the session did not go its whole way" : "");
    return bad + undone;
}

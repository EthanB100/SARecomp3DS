/* Tails, drawn once (tailsonce.h): the marks that tell his three drawings apart, the models of the first one, the look-up. */
#include "core/natives/tailsonce.h"

#include "core/game/sa_vars.h"
#include "core/hw/mem.h"
#include "core/natives/native_common.h"
#include "core/whole.h" /* recomp_range_ok */

#include <string.h>

/* The places in the game's routine for Tails (0x8C0BA760) that draw him: where each call of 0x8C040942 goes back to. */
#define TO_AT_FIRST 0x8C0BA9EAu     /* as he is */
#define TO_AT_BLENDED 0x8C0BAAC0u   /* as he is, between two motions */
#define TO_AT_BALL 0x8C0BAA8Eu      /* the spinning ball's own blur, between the first drawing and the two after it */
#define TO_AT_AGAIN 0x8C0BAC5Eu     /* see-through, with the tails turned further: twice */
#define TO_LIST 0x8C890058u         /* the end of the see-through list */
#define TO_CASINOPOLIS 9

int g_tails_once;
TailsOnce g_to;
u32 g_to_left, g_to_drawn;
#ifndef __3DS__
int g_to_plant;
void (*g_to_saw)(const Sh4 *c, int what, u32 i);
#define TO_SAW(c, what, i) do { if (g_to_saw) g_to_saw((c), (what), (i)); } while (0)
#else
#define TO_SAW(c, what, i) ((void)0)
#endif

/* The code that the marks and the walk's return address stand for: another version of it, and nothing is left out. */
static const struct { u32 lo, bytes, hash; } k_code[] = {
    {0x8C0BA9A0u, 0x300u, 0xFCF62AE1u},     /* Tails' routine, from its first drawing to the end of the loop */
    {0x8C040942u, 0x36u, 0x28CEE8A8u},      /* the drawing of an animated object */
    {0x8C040784u, 0xACu, 0x551C039Bu},      /* its walk over the tree */
};
#define CODES (sizeof k_code / sizeof k_code[0])
static u32 g_epoch[CODES];
static u8 g_ok[CODES];

static int code_ok(void) {
    for (u32 i = 0; i < CODES; i++)
        if (!recomp_range_ok(k_code[i].lo, k_code[i].bytes, k_code[i].hash, &g_epoch[i], &g_ok[i])) return 0;
    return 1;
}

void to_mark(const Sh4 *c, int store) {
    TailsOnce *const t = &g_to;
    if (store) {
        if (!t->now || c->pr != t->ret || TO_PLANT(6)) return;      /* a model's own context */
        if (t->now == TO_AGAIN && !--t->again && !TO_PLANT(5)) t->n = 0;
        t->now = TO_NONE;
        t->open = 0;
        return;
    }
    if (c->pr != TO_LOADED) return;
    t->now = TO_NONE;
    t->open = 0;
    const u32 sp = c->r[15];    /* 0x8C040942 keeps one word there, then where it goes back to */
    const u32 ret = g_tails_once && !(sp & 3u) && ram_in(sp, 8) ? mem_read32(sp + 4u) : 0;
    if (ret == TO_AT_FIRST || ret == TO_AT_BLENDED) {
        if (!TO_PLANT(5)) t->n = 0;
        t->again = 0;
        if ((mem_read16(SA_V_LEVEL) == TO_CASINOPOLIS && !TO_PLANT(9)) || !code_ok()) return;
        t->now = TO_FIRST;
        t->ret = ret;
        t->again = 2;
        t->frame = sp;
        t->player = c->r[13];
    } else if (ret == TO_AT_AGAIN && t->again && sp == t->frame && c->r[13] == t->player) {
        t->now = TO_AGAIN;
        t->ret = ret;
        t->at = 0;
    } else if (ret != TO_AT_BALL) {
        t->n = t->again = 0;
    }
}

/* What a drawing of a model put into the see-through list, from `a` to `b`: does it hide what lies behind it? So it is when
 * every strip is blended in the ordinary way with a full alpha (254 is his least: the materials' FF less a rounding) and its
 * picture has no alpha of its own. The records are the graphics chip's own, 32 bytes each: a strip's head (its words: kind,
 * depth, blending, picture), then its points (the colour is word 6). Anything else in there: no. */
static int hides(u32 a, u32 b) {
    if ((a | b) & 31u || b < a || b - a > 0x8000u || !ram_in(a, b - a)) return 0;
    const u32 *w = (const u32 *)MEM_RAM_PTR(a), *const end = w + ((b - a) >> 2);
    for (; w < end; w += 8) {
        if (w[0] >> 29 == 7u) {
            if (w[6] < 0xFE000000u) return 0;
        } else if (w[0] >> 29 != 4u || w[0] & 0x70u /* colours of another kind, two volumes */ || w[2] >> 24 != 0x94u ||
                   (w[0] & 8u && !(w[2] & 0x00080000u) && (w[3] >> 27 & 7u) != 1u)) { /* a picture, its alpha asked, not 565 */
            return 0;
        }
    }
    return 1;
}

static void remember(TailsOnce *t, const Sh4 *c) {
    if (t->n >= TO_MAX) return;
    t->model[t->n] = c->r[4];
    memcpy(t->mx[t->n], c->xf, sizeof t->mx[0]);
    t->list = mem_read32(TO_LIST);
    t->open = 1;
}

static int same_place(const u32 *a, const u32 *b) {
    if (TO_PLANT(1)) return 1;
    for (u32 i = 0; i < 16; i++)
        if (a[i] != b[i] && !(TO_PLANT(2) && i == 13)) return 0;
    return 1;
}

int to_model(const Sh4 *c) {
    TailsOnce *const t = &g_to;
    t->open = 0;
    if (c->pr != TO_WALK) return 0;
    if (t->now == TO_FIRST) {
        remember(t, c);
        return 0;
    }
    const u32 n = TO_PLANT(7) && t->n > 8 ? 8 : t->n;
    for (u32 k = 0, i = t->at; k < n; k++, i++) {   /* they come in the same order: mostly the next one is it */
        if (i >= n) i = 0;
        if (t->model[i] != c->r[4] || !same_place(t->mx[i], c->xf)) continue;
        t->at = i + 1;
        g_to_left++;
        TO_SAW(c, TO_SAW_LEFT, i);
        return 1;
    }
    g_to_drawn++;
    TO_SAW(c, TO_SAW_DRAWN, 0);
    if (TO_PLANT(3)) remember(t, c);
    return 0;
}

void to_drew(const Sh4 *c) {
    TailsOnce *const t = &g_to;
    t->open = 0;
    if (c->pc != TO_WALK && !TO_PLANT(8)) return;
    const u32 list = mem_read32(TO_LIST);
    if (list != t->list && !hides(t->list, list) && !TO_PLANT(4) && !TO_PLANT(3)) return;
    TO_SAW(c, TO_SAW_FIRST, t->n);
    t->n++;
}

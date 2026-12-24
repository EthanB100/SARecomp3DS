#pragma once
/* The arcs of the game's maths library in one pass (game_native2.h g_onepass, ONEPASS_ARCS; docs/design/natives.md, "One
 * pass"). game_native2.c includes this after its own forms of them (lm_atan2_run and g2_asin_steps, which describe the
 * routines); those stay the way out for every call the tests here do not cover.
 *
 *   ar_atan2   0x8C10D038, atan2 with its errno wrapper, and 0x8C10E5E0, atan2 alone (g2_atan2w, g2_atan2)
 *   ar_asin    0x8C10E4EC (g2_asin)
 *
 * Both run the arctangent's core 0x8C10EEC4. The same float operations as the game's code in the same order, each rounded by
 * itself, with these taken as what they are: t / 0.125 adds 3 to the exponent, scalbn(t, -2), (t, -1) and (r, 1) add to it
 * too (the numbers are far from the ends of the range), and the quotient's whole part is a conversion. Kept: every word of
 * the frame below r15, every register the routines set, fpul, T, the instruction and store counts, the idle detector.
 *
 * One test (ar_ready): FPSCR.PR and SZ clear; the longest call fits the slice; the frame is aligned, on no watched code line
 * and in the first megabyte of the 0x8C mirror (the game's stack is there; the constants and errno are not).
 * The constants are data and are read at every call; 1, 1/8 and 1/2 must have their values. Not here either (0 is returned,
 * nothing is written, and the way out runs the whole call): a quotient that is a denormal number (the PC only, the 3DS has
 * none), |y / x| from about 2^24 to 2^32, where the game returns what fr5 held before (n = 8), a result that is no number, and
 * the idle detector in the one state the core's loop would not reset.
 *
 * AR_PLANT(k): planted fault k of the forged test (tests/onepass_arc_check.c, which lists them); 0 elsewhere. AR_SEEN(name):
 * that test's count of the ways taken; nothing elsewhere. */
#include "core/natives/onepass.h"

#ifndef AR_PLANT
#define AR_PLANT(k) 0
#define AR_SEEN(name) ((void)0)
#endif

#define AR_MOST 416                 /* more instructions than the longest call has (asin, 409) */
#define AR_K 0x160100u              /* the constants' base (0x8C16012C .. 0x8C1602F3), a RAM offset */
#define AR_AT(a) (K + ((a) - 0x8C000000u - AR_K))
#define AR_W(a) op_r32(AR_AT(a))
#define AR_F(a) op_rf(AR_AT(a))
#define AR_PI   0x8C16014Cu         /* pi; -pi is at + 0x30 */
#define AR_MPI  0x8C16017Cu
#define AR_ERR  0x7AC048u           /* errno, a RAM offset (the wrapper's pool names it) */
/* host pointers the compiler sees as base registers */
#define AR_BASE(off) __extension__({ u8 *ar_b_ = g_ram_arr + (off); __asm__("" : "+r"(ar_b_)); ar_b_; })

static inline int ar_ready(const Sh4 *c) {
    const u32 o = c->r[15] - 92u - 0x8C000000u;
    u32 watched;
    if (UNLIKELY(!ONEPASS_ON(ONEPASS_ARCS) || TEST_EXIT() || (c->fpscr & (FPSCR_PR | FPSCR_SZ)) ||
                 (NOFIT(c->slice_left < AR_MOST) && !AR_PLANT(1)) || (o >> 2 | o << 30) >= 0x100000u >> 2)) return 0;
    memcpy(&watched, g_code_line + (o >> 5), 4);        /* 92 bytes: four lines at most */
    return LIKELY(!watched || AR_PLANT(2));
}

/* The core's main way, for |z| = ab a normal number below 2^32 other than 1 (`below1`: known to be below 1). S its r15.
 * Returns 0: not here. */
typedef struct {
    f32 res, pp, u, f1, f2;     /* fr5, fr3 = fr6, fr4, fr1, fr2 as the core leaves them */
    u32 n;                      /* r0, fpul: the whole part of 8t */
    u32 r1, r7;
    u32 qb, w6, w7;             /* words 0, 6 and 7 of its frame: 8t; the split's or scalbn's */
    f32 fn, split;              /* words 3 and 4: n, and t - n / 8 */
    u32 sc;                     /* 3: scalbn ran (its stores; fr7 too) */
    u32 cost;
} ArCore;

FORCEINLINE int ar_core(ArCore *o, const u8 *const K, const u32 S, const u32 r14, const u32 zb, const int below1) {
    const u32 ab = zb & 0x7FFFFFFFu, neg = zb >> 31, eighth = AR_W(LM_EIGHTH);
    if (UNLIKELY(eighth != 0x3E000000u && !AR_PLANT(3))) return 0;
    const f32 one = AR_F(LM_ONE);
    u32 tb = ab;
    f32 t = u2f(ab), A = AR_F(LM_ZERO);
    o->cost = 226u + 5u * neg;
    if (!below1 && ab >= 0x3F800000u) {
        t = FCANON(FCANON(AR_F(LM_M1) + t) / FCANON(one + t));
        tb = f2u(t);
        A = AR_F(LM_PI4);
        o->cost += 6;
        if (UNLIKELY(tb - 0x00800000u >= 0x3F000000u + (u32)AR_PLANT(4))) return 0;
        AR_SEEN("core: above 1");
    }
    const u32 qb = tb + (3u << 23);
    const s32 qi = (s32)u2f(qb);
    const f32 fn = (f32)qi, split = FCANON(t - FCANON(fn * u2f(eighth)));
    const u32 n = (u32)qi;
    o->qb = qb; o->fn = fn; o->split = split;
    o->n = n;
    o->f1 = split; o->f2 = u2f(eighth);
    o->r1 = qb; o->r7 = S - 56u; o->w6 = tb; o->w7 = r14;
    o->sc = 0;
    f32 u = t;
    AR_SEEN(n > 6u ? "core: n = 7" : n > 4u ? "core: n = 5, 6" : n > 2u ? "core: n = 3, 4" : n ? "core: n = 1, 2" : "core: n = 0");
    if (n - 1u < 4u) {          /* (t - 1/4) / (1 + t/4), (t - 1/2) / (1 + t/2); the constants lie side by side */
        const u32 hi = n > 2u;
        const u32 part = tb - ((2u - hi) << 23);
        const f32 top = FCANON(op_rf(AR_AT(LM_M025) - 4u * hi) + t);
        A = FCANON(A + op_rf(AR_AT(LM_T25) + 4u * hi));
        u = FCANON(top / FCANON(one + u2f(part)));
        o->f2 = top;
        o->r1 = LM_NINF; o->w6 = part; o->w7 = LM_POLY;
        if (!AR_PLANT(5)) o->r7 = part & 0x7F800000u;
        o->sc = 3;
        o->cost += 56u + 2u * n;
    } else if (n == 7u) {       /* (t - 1) / (1 + t) */
        const f32 top = FCANON(AR_F(LM_M1) + t);
        A = FCANON(A + AR_F(LM_PI4));
        u = FCANON(top / FCANON(one + t));
        o->f2 = top;
        o->r1 = LM_M1;
        o->cost += 23;
    } else if (n) {             /* (t - 3/4) / (1 + 3t/4) */
        const f32 m75 = AR_F(LM_M75), top = FCANON(t + m75);
        A = FCANON(A + AR_F(LM_T75));
        u = FCANON(top / g2_fmac(AR_F(LM_P75), t, one));
        o->f1 = top; o->f2 = AR_PLANT(6) ? top : m75;
        o->r1 = LM_M75;
        o->cost += 13u + 2u * n + (u32)AR_PLANT(7);
    } else o->cost += 2;
    const f32 x2 = FCANON(u * u);
    f32 pp = AR_F(LM_COEF);
    pp = g2_fmac(x2, pp, AR_F(LM_COEF + 4u));
    pp = g2_fmac(x2, pp, AR_F(LM_COEF + 8u));
    pp = g2_fmac(x2, pp, AR_F(LM_COEF + 12u));
    pp = g2_fmac(x2, pp, AR_F(LM_COEF + 16u));
    pp = g2_fmac(x2, pp, AR_F(LM_COEF + 20u));
    f32 res = FCANON(A + FCANON(u * pp));
    if (neg) res = -res;
    o->res = res; o->pp = pp; o->u = u;
    return 1;
}

/* words 0 to 11 and 17 of the core's frame at w, on its main way (12 to 16 are the caller's: fr12 to fr15 and r13) */
FORCEINLINE void ar_frame(u8 *const w, const ArCore *o, const u32 zb, const u32 pr, const u32 r14) {
    op_w32(w, o->qb); op_w32(w + 4, 0); op_w32(w + 8, 0); op_wf(w + 12, o->fn); op_wf(w + 16, o->split);
    op_w32(w + 20, 0x3E000000u); op_w32(w + 24, o->w6); op_w32(w + 28, o->w7); op_w32(w + 32, zb & 0x7FFFFFFFu);
    op_w32(w + 36, o->n); op_w32(w + 40, zb); op_w32(w + 44, pr); op_w32(w + 68, r14);
}

/* the idle detector as the core's loop leaves it: reset at its first backward branch, then three passes, `stores` the count
 * of the last store before it */
static inline void ar_loop(Sh4 *c, u32 stores) {
    c->idle_target = LM_PLOOP; c->idle_stores = stores + (u32)AR_PLANT(8); c->idle_valid = 0; c->idle_passes = 3;
}
/* the one state of the detector that loop would not reset (a count 1 to 40 stores ahead of its time) */
static inline int ar_loop_odd(const Sh4 *c, u32 stores) { return c->idle_stores - stores - 1u < 40u && !AR_PLANT(9); }

/* atan2's ways round the core's main one: y / x is zero, 1, 2^32 or more, infinite, or no number. zb: the quotient's bits. */
static __attribute__((noinline)) s32 ar_atan2_short(Sh4 *c, const u32 zb, const int wrap) {
    u32 *const r = c->r, *const fr = c->fr;
    const u8 *const K = AR_BASE(AR_K);
    const u32 S0 = r[15], SF = S0 - (wrap ? 8u : 0u), pr = c->pr, xb = fr[5], yb = fr[4];
    const u32 ab = zb & 0x7FFFFFFFu, neg = zb >> 31, sign = neg << 31;
    u32 R0 = 32, R1, fl = neg << 3, F0, F3 = neg ? ab : 0, F5, cost = 61u + 4u * neg;
    if (!ab) {
        AR_SEEN("atan2: zero");
        fl |= 4; cost += 18;
        R1 = 0u - 127u; F0 = F5 = zb;
    } else if (ab >= 0x4F800000u) {
        if (ab > 0x7F800000u) {
            AR_SEEN("atan2: no number");
            fl |= 1; cost += 12;
            R0 = 8; R1 = zb; F0 = F5 = AR_W(LM_NAN);
        } else {
            AR_SEEN(ab == 0x7F800000u ? "atan2: infinite" : "atan2: 2^32");
            cost += 26;
            if (ab == 0x7F800000u) { fl |= 2; cost++; }
            R1 = LM_PI2; F0 = F5 = AR_W(LM_PI2) ^ sign;
        }
    } else if (ab == 0x3F800000u && AR_W(LM_ONE) == ab) {
        AR_SEEN("atan2: one");
        cost += 34u + neg;
        R1 = LM_ONE; F0 = AR_W(LM_PI4) ^ sign; F3 = ab; F5 = ab;
    } else return 0;                                    /* a denormal number, or a 1 that is not 1 */
    u32 R2 = SF - 12u, R3 = xb, res = F0, T = 1;
    if (xb >> 31) {
        R1 = SF - 8u; F3 = F0; R3 = AR_PI;
        cost += 9;
        T = !(yb >> 31);
        if (!T) { if (!AR_PLANT(10)) R2 = AR_MPI; R3 = yb; cost++; }
        res = f2u(FCANON(op_rf(AR_AT(T ? AR_PI : AR_MPI)) + u2f(F0)));
    }
    u32 stores = 12u + neg, R4 = 0x80000000u;
    u8 *const w = g_ram_arr + (SF - 84u - 0x8C000000u);     /* the core's frame, then atan2's three words */
    if (wrap) {
        cost += 17;
        stores += 2;
        R3 = SF; R4 = 0x7F800000u; R2 = res & R4;
        T = R2 == R4;
        if (T) {                                        /* errno */
            u32 e;
            if (UNLIKELY(g_code_line[AR_ERR >> 5]) && !AR_PLANT(11)) return 0;
            R1 = res; R3 = 0x007FFFFFu;
            T = !(res & R3);
            AR_SEEN(T ? "errno: infinite" : "errno: no number");
            if (T) { R1 = 0x8C000000u + AR_ERR; R2 = e = 0x44Cu; cost += 8; }
            else { R2 = 0x8C000000u + AR_ERR; R0 = e = 0x44Du; cost += 9; }
            stores++;
            if (!AR_PLANT(12)) op_w32(g_ram_arr + AR_ERR, e);
        }
        op_w32(w + 84, res); op_w32(w + 88, pr);
    }
    op_w32(w + 32, ab); op_w32(w + 40, zb); op_w32(w + 44, LM_A2_PR);
    op_w32(w + 48, fr[12]); op_w32(w + 52, fr[13]); op_w32(w + 56, fr[14]); op_w32(w + 60, fr[15]);
    if (!AR_PLANT(13)) op_w32(w + 64, r[13]);
    op_w32(w + 68, r[14]);
    op_w32(w + 72, xb); op_w32(w + 76, yb); op_w32(w + 80, wrap ? LM_WR_PR : pr);
    c->mem_stores += stores;
    r[0] = R0; r[1] = R1; r[2] = R2; r[3] = R3; r[4] = R4; r[5] = fl; r[6] = 1; r[7] = 4;
    fr[0] = fr[4] = res; fr[3] = F3; fr[5] = F5;
    SETT(T);
    return (s32)cost;
}

/* atan2(fr4, fr5), through its wrapper or not. Returns the call's instructions (the caller charges them and goes to pr), or 0:
 * not here. */
FORCEINLINE s32 ar_atan2(Sh4 *restrict c, const int wrap) {
    u32 *const r = c->r, *const fr = c->fr;
    const f32 y = u2f(fr[4]), x = u2f(fr[5]);
    const u32 zb = f2u(FCANON(y / x)), xb = fr[5];
    if (UNLIKELY((zb & 0x7FFFFFFFu) - 0x00800000u >= 0x4F000000u || (zb & 0x7FFFFFFFu) == 0x3F800000u))
        return ar_atan2_short(c, zb, wrap);
    const u32 S0 = r[15], SF = S0 - (wrap ? 8u : 0u), S = SF - 12u, pr = c->pr, st = c->mem_stores;
    const u8 *const K = AR_BASE(AR_K);
    u8 *const w = g_ram_arr + (S - 72u - 0x8C000000u);
    ArCore o;
    if (UNLIKELY(ar_loop_odd(c, st) || AR_W(LM_ONE) != 0x3F800000u) || !ar_core(&o, K, S, r[14], zb, 0)) return 0;
    AR_SEEN(!(xb >> 31) ? "atan2: right of zero" : fr[4] >> 31 ? "atan2: left of zero, below" : "atan2: left of zero, above");
    /* the quadrant */
    f32 res = o.res, F3 = o.pp;
    u32 R1 = o.r1, R2 = S, R3 = xb, T = 1, cost = o.cost + 22u;
    if (xb >> 31) {
        const u32 yb = fr[4];
        T = !(yb >> 31);
        F3 = res;
        res = FCANON((T ? AR_F(AR_PI) : AR_F(AR_MPI)) + res);
        R1 = S + 4u;
        cost += 9;
        if (T) R3 = AR_PI; else { R2 = AR_MPI; R3 = yb; cost++; }
    }
    const u32 rb = f2u(res);
    u32 stores = st + 26u + (zb >> 31) + o.sc, R4 = 0x80000000u;
    if (wrap) {
        R4 = 0x7F800000u;
        R2 = rb & R4;
        if (UNLIKELY(R2 == R4)) return 0;
        R3 = SF; T = 0;
        cost += 17;
        stores++;
        op_w32(w + 84, rb); op_w32(w + 88, pr);
    }
    ar_frame(w, &o, zb, LM_A2_PR, r[14]);
    op_w32(w + 48, fr[12]); op_w32(w + 52, fr[13]); op_w32(w + 56, fr[14]); op_w32(w + 60, fr[15]);
    if (!AR_PLANT(14)) op_w32(w + 64, r[13]);
    op_w32(w + 72, xb); op_w32(w + 76, fr[4]); op_w32(w + 80, wrap ? LM_WR_PR : pr);
    ar_loop(c, stores);
    c->mem_stores = stores + (wrap ? 1u : 0u);          /* (the wrapper stores the result after the core) */
    c->fpul = o.n;
    r[0] = o.n; r[1] = R1; r[2] = R2; r[3] = R3; r[4] = R4; r[5] = LM_COEF + 24u; r[6] = S - 48u; r[7] = o.r7;
    fr[0] = fr[4] = rb; fr[1] = f2u(o.f1); fr[2] = f2u(o.f2); fr[3] = f2u(F3); fr[5] = f2u(o.res); fr[6] = f2u(o.pp);
    if (o.sc && !AR_PLANT(15)) fr[7] = AR_W(LM_PINF);
    SETT(T);
    return (s32)cost;
}

/* asin(fr4): 2 atan(q), q = x / (1 + sqrt(1 - x^2)) below 1/2 and (1 - sqrt(1 - x^2)) / x from there on. Returns as ar_atan2. */
FORCEINLINE s32 ar_asin(Sh4 *restrict c) {
    u32 *const r = c->r, *const fr = c->fr;
    const u32 S0 = r[15], xb = fr[4], ab = xb & 0x7FFFFFFFu, neg = xb >> 31, pr = c->pr, st = c->mem_stores;
    const u8 *const K = AR_BASE(AR_K);
    u8 *const w = g_ram_arr + (S0 - 88u - 0x8C000000u);     /* the core's frame, then asin's four words */
    if (UNLIKELY(ab - 0x00800000u >= 0x3F000000u)) {
        u32 R1 = xb, R2 = 0x80000000u, res = xb, T = 0, cost = 42u + 4u * neg;
        if (AR_W(LM_ONE) != 0x3F800000u) return 0;
        if (ab == 0x3F800000u) {
            R1 = LM_PI2; R2 = 8; res = AR_W(LM_PI2) ^ (neg << 31); T = !neg; cost = 49u + 6u * neg;
        } else if (ab) return 0;                        /* above 1, no number, a denormal one */
        AR_SEEN(ab ? "asin: one" : "asin: zero");
        op_w32(w + 72, ab); op_w32(w + 76, xb); op_w32(w + 80, pr); op_w32(w + 84, fr[15]);
        c->mem_stores = st + 4u + neg - (u32)AR_PLANT(16);
        r[0] = 4; r[1] = R1; r[2] = R2; r[3] = LM_ONE; r[4] = neg << 3 | (ab ? 0u : 4u); r[5] = LM_NAN; r[6] = 1; r[7] = 4;
        fr[0] = fr[5] = res; fr[3] = ab;
        SETT(T);
        return (s32)cost;
    }
    if (UNLIKELY(ar_loop_odd(c, st) || AR_W(LM_ONE) != 0x3F800000u || AR_W(LM_HALF) != 0x3F000000u)) return 0;
    const f32 x = u2f(xb), one = AR_F(LM_ONE), y2 = FCANON(one - FCANON(x * x));
    if (!(y2 >= 0.0f)) __builtin_unreachable();             /* |x| < 1 */
    const f32 sq = FCANON(sqrtf(y2));
    u32 cost = 109u + 4u * neg;
    f32 q;
    if (ab < 0x3F000000u) { q = FCANON(x / FCANON(one + sq)); cost++; }
    else q = FCANON(FCANON(one - sq) / x);
    const u32 zb = f2u(q);
    ArCore o;
    if (UNLIKELY((zb & 0x7FFFFFFFu) - 0x00800000u >= 0x3F000000u) || !ar_core(&o, K, S0 - 16u, r[14], zb, 1)) return 0;
    const u32 rb = f2u(o.res), res = rb + (1u << 23);       /* scalbn(result, 1) */
    if (UNLIKELY((rb & 0x7FFFFFFFu) - 0x00800000u >= 0x7E000000u)) return 0;
    AR_SEEN(ab < 0x3F000000u ? "asin: below 1/2" : "asin: from 1/2 on");
    ar_frame(w, &o, zb, LM_ATAN_PR, r[14]);
    op_w32(w + 48, fr[12]); op_w32(w + 52, fr[13]); op_w32(w + 56, fr[14]); op_w32(w + 60, zb);
    op_w32(w + 64, AR_PLANT(17) ? r[13] : res);
    op_w32(w + 72, ab); op_w32(w + 76, xb); op_w32(w + 80, pr); op_w32(w + 84, fr[15]);
    const u32 stores = st + 27u + neg + (zb >> 31) + o.sc;
    ar_loop(c, stores);
    c->mem_stores = stores + 3u;
    if (!AR_PLANT(18)) c->fpul = o.n;
    r[0] = o.n; r[1] = LM_NINF; r[2] = rb & 0x007FFFFFu; r[3] = 23; r[4] = 1; r[5] = res; r[6] = S0 - 24u;
    r[7] = res & 0x7F800000u;
    fr[0] = fr[5] = res; fr[1] = f2u(o.f1); fr[2] = f2u(o.f2); fr[3] = f2u(o.pp);
    fr[4] = AR_W(LM_ZERO); fr[6] = AR_W(LM_NEG0); fr[7] = AR_W(LM_PINF);
    SETT(0);
    return (s32)(cost + o.cost);
}

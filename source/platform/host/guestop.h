#pragma once
/* Host only: what an SH-4 instruction stores and loads, for the instruments that sit on g_interp_hook. */
#include "core/sh4.h"

/* The address and size of the store (st) or load that op makes at c, before it runs. 0: none. */
static inline int guest_access(const Sh4 *c, u16 op, int st, u32 *a, u32 *sz) {
    const u32 n = (op >> 8) & 15, m = (op >> 4) & 15, *rg = c->r;
    const u32 fs = (c->fpscr & FPSCR_SZ) ? 8u : 4u;
#define HIT(x, y) do { *a = (x); *sz = (y); return 1; } while (0)
    switch (op >> 12) {
    case 0x0: {
        const u32 k = op & 15;
        if (st && k >= 4 && k <= 6) HIT(rg[0] + rg[n], 1u << (k - 4));
        if (!st && k >= 12 && k <= 14) HIT(rg[0] + rg[m], 1u << (k - 12));
        if (!st && k == 15) HIT(rg[n], 4);                    /* mac.l (its second operand next to it in practice) */
        if (st && (op & 0xFF) == 0xC3) HIT(rg[n], 4);         /* movca.l */
        return 0;
    }
    case 0x1: if (st) HIT(rg[n] + (op & 15u) * 4, 4); return 0;
    case 0x2: {
        const u32 k = op & 15;
        if (st && k <= 2) HIT(rg[n], 1u << k);
        if (st && k >= 4 && k <= 6) HIT(rg[n] - (1u << (k - 4)), 1u << (k - 4));
        return 0;
    }
    case 0x4: {
        const u32 k = op & 15;
        if (st && (k == 2 || k == 3)) HIT(rg[n] - 4, 4);      /* sts.l, stc.l */
        if (!st && (k == 6 || k == 7)) HIT(rg[n], 4);         /* lds.l, ldc.l */
        if ((op & 0xFF) == 0x1B) HIT(rg[n], 1);               /* tas.b */
        if (!st && k == 15) HIT(rg[n], 2);                    /* mac.w */
        return 0;
    }
    case 0x5: if (!st) HIT(rg[m] + (op & 15u) * 4, 4); return 0;
    case 0x6: {
        const u32 k = op & 15;
        if (!st && k <= 2) HIT(rg[m], 1u << k);
        if (!st && k >= 4 && k <= 6) HIT(rg[m], 1u << (k - 4));
        return 0;
    }
    case 0x8:
        if (st && n <= 1) HIT(rg[m] + (op & 15u) * (1 + n), 1 + n);
        if (!st && (n == 4 || n == 5)) HIT(rg[m] + (op & 15u) * (n - 3), n - 3);
        return 0;
    case 0xC:
        if (st && n <= 2) HIT(c->gbr + ((op & 0xFFu) << n), 1u << n);
        if (!st && n >= 4 && n <= 6) HIT(c->gbr + ((op & 0xFFu) << (n - 4)), 1u << (n - 4));
        if ((st && n >= 13) || (!st && n >= 12)) HIT(c->gbr + rg[0], 1);
        return 0;
    case 0xF:
        switch (op & 15) {
        case 0xA: if (st) HIT(rg[n], fs); return 0;
        case 0xB: if (st) HIT(rg[n] - fs, fs); return 0;
        case 0x7: if (st) HIT(rg[0] + rg[n], fs); return 0;
        case 0x8: case 0x9: if (!st) HIT(rg[m], fs); return 0;
        case 0x6: if (!st) HIT(rg[0] + rg[m], fs); return 0;
        default: return 0;
        }
    default: return 0;
    }
#undef HIT
}

/* Has op a delay slot? (the hook sees a branch and its slot as one step) */
static inline int guest_delayed(u16 op) {
    const u32 hi = op >> 12;
    return hi == 0xA || hi == 0xB || (op & 0xFD00) == 0x8D00 || (op & 0xF0DF) == 0x0003 || (op & 0xF0DF) == 0x400B ||
           op == 0x000B || op == 0x002B;
}

/* The float registers of the bank in use (bits 0-15), of the other bank (16-31) and FPUL (32) that op reads and writes;
 * sz: FPSCR.SZ, moves of register pairs; an odd pair is one of the other bank. PR = 0. */
static inline void guest_fpu(u16 op, int sz, u64 *use, u64 *def) {
    const u32 n = (op >> 8) & 15, m = (op >> 4) & 15;
#define FR1(i) (1ull << (i))
#define PAIR(i) (sz ? ((i) & 1 ? 3ull << (16 + ((i) & 14)) : 3ull << ((i) & 14)) : FR1(i))
#define FV(i) (15ull << (4 * (i)))
#define UL (1ull << 32)
    *use = *def = 0;
    if ((op & 0xF0FF) == 0x005A || (op & 0xF0FF) == 0x4052) { *use = UL; return; } /* sts, sts.l fpul */
    if ((op & 0xF0FF) == 0x405A || (op & 0xF0FF) == 0x4056) { *def = UL; return; } /* lds, lds.l fpul */
    if (op >> 12 != 0xF) return;
    switch (op & 15) {
    case 0: case 1: case 2: case 3: *use = FR1(m) | FR1(n); *def = FR1(n); return;
    case 4: case 5: *use = FR1(m) | FR1(n); return;
    case 6: case 8: case 9: *def = PAIR(n); return;
    case 7: case 10: case 11: *use = PAIR(m); return;
    case 12: *use = PAIR(m); *def = PAIR(n); return;
    case 14: *use = FR1(0) | FR1(m) | FR1(n); *def = FR1(n); return;
    case 13:
        switch (m) {
        case 0: case 2: *use = UL; *def = FR1(n); return;               /* fsts, float */
        case 1: case 3: *use = FR1(n); *def = UL; return;               /* flds, ftrc */
        case 4: case 5: case 6: case 7: *use = *def = FR1(n); return;   /* fneg, fabs, fsqrt, fsrra */
        case 8: case 9: *def = FR1(n); return;                          /* fldi0, fldi1 */
        case 10: *use = UL; *def = 3ull << (n & 14); return;            /* fcnvsd */
        case 11: *use = 3ull << (n & 14); *def = UL; return;            /* fcnvds */
        case 14: *use = FV(n >> 2) | FV(n & 3); *def = FR1((n & 12) + 3); return; /* fipr */
        case 15:
            if ((n & 3) == 1) { *use = FV(n >> 2) | 0xFFFF0000ull; *def = FV(n >> 2); } /* ftrv */
            else if (!(n & 1)) { *use = UL; *def = 3ull << n; }         /* fsca */
            return;                                                     /* fschg, frchg: the caller's */
        default: return;
        }
    default: return;
    }
#undef FR1
#undef PAIR
#undef FV
#undef UL
}

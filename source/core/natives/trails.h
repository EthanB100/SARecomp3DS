#pragma once
/* The glowing bands that the game itself draws as loose polygons, with less work (docs/design/natives.md, "The glowing trails"): the
 * trails of Tails' spin attack, the sparks and streaks while Sonic gathers the Light Speed Dash, and whatever else goes through the
 * library's two calls for it. The same words written, the same registers, instruction count and store count as the game's own code.
 * A call that the conditions do not cover is left untouched and runs as before.
 *
 *   tr_poly       0x8C63D354, a polygon in the world, drawn (njDrawPolygon3D)
 *   tr_tris       0x8C63D5AC, a list, strip or fan of triangles in the world, drawn (njDrawTriangle3D)
 *   tr_step       0x8C0BFD40, 0x8C0C017E, one step of a piece of Tails' trail, the outer and the inner one: moved, coloured, drawn
 *   pm_model      0x8C6214B4, a simple model without textures and light (plainmodel.h): the shells round Sonic once he has gathered it
 *
 * The functions are here and in plainmodel.h, apart from trails.c, for the forged test (tests/trails_check.c), which includes this file alone.
 * TR_PLANT(k) is that test's planted fault k; on the 3DS it is 0 and the code is as written. */
#include "core/natives/routines.h"
#include "core/natives/trails_on.h"

#ifndef __3DS__
extern int g_tr_plant;
#endif

#ifndef TR_PLANT
#ifdef __3DS__
#define TR_PLANT(k) 0
#else
#define TR_PLANT(k) (UNLIKELY(g_tr_plant == (k)))
#endif
#endif

/* and TR_REFUSE(k) makes the call k of a step decline, so that each of its four ways out in the middle is taken in the test */
#ifndef TR_REFUSE
#define TR_REFUSE(k) 0
#endif
#define TR_POLY_PC 0x8C63D354u
#define TR_TRIS_PC 0x8C63D5ACu

/* ==== 0x8C63D354, 0x8C63D5AC: polygons and triangles in the world =======================================================
 *
 * r4 {the corners, their colours, their u v in 256ths}; r5 how many corners, or triangles; r6 how: bit 31 textured (else the third
 * pointer is not read), 0x40 into the see-through list (else the opaque one), 0x20 filled (else its outline: left to the game), and
 * for the triangles 2 each begins one corner on, else 1 each begins two corners on and keeps the first corner of all, else three on.
 *
 * The game's code copies every corner into its frame, asks the far plane (one corner beyond it: nothing is drawn), copies the colours,
 * cuts at the near plane into a second set of arrays, copies the drawing context into the library's block (0x8C605CEC), begins the
 * polygon (0x8C606948), sends its header through a store queue to the list's next place in main RAM, then the corners behind it
 * (0x8C64FA28 plain, 0x8C64FBA8 textured), moves that place on (0x8C6068E4) and copies the context back (0x8C605D4A). The triangles
 * share one context and one header, which is sent before the first of them is looked at.
 *
 * Here the frame is worked in as the game does, but each word is written once, and the library's words at the end. What the game
 * does not write into a corner (its fifth, sixth and eighth word without a texture, else the eighth) is what the store queue held
 * from before, and stays the same through the whole call.
 *
 * No branch goes backward that the idle detector asks (the loops store in every pass, and what it holds then is asked anew).
 * Declined (0, nothing written): an outline; no corner in the polygon, fewer than three, more than TR_MOST; no triangle, or more than
 * TR_TRIS_MOST; a stack outside the first megabyte at 0x8C000000; the library's three pointers, or bits 10, 12 and 14 of its mode,
 * not as they always are; FPSCR.PR or SZ; corners, colours or u v that are not above the stack in main RAM, or lie over the library's
 * words or over the place that is written; that place not in the upper part of main RAM on 32 bytes; a watched code line under a
 * word to write; too few instructions left. */
#define TR_MOST 16u             /* corners of a polygon: cut at the near plane in every one, it still fits the game's frame */
#define TR_TRIS_MOST 1024u
#define TR_POLY_FRAME 0x810u    /* the registers and the locals */
#define TR_TRIS_FRAME 0xECu
#define TR_UNDER 64u            /* the calls' own words under the frame */
#define TR_LIB_LO 0x88F000u     /* offsets in RAM: the library's words lie between them */
#define TR_LIB_HI 0x8A4000u

#define TR_XFORM 0x8C638E0Cu
#define TR_FAR_PC 0x8C64F4FCu
#define TR_FAR 0x8C88F554u
#define TR_BEGIN 0x8C606948u

#define TR_INLINE static inline __attribute__((always_inline))

/* an input: n bytes from a on 4 bytes in RAM at 0x8C or 0x0C, above the stack and clear of the words that are written */
TR_INLINE int tr_in(const u32 a, const u32 n, const u32 stack, const u32 od, const u32 bytes) {
    const u32 o = a & (RAM_SIZE - 1u);
    return !((a ^ 0x0C000000u) & 0x7F000003u) && o >= stack && o <= RAM_SIZE - 64u - n &&
           (o + n <= TR_LIB_LO || o >= TR_LIB_HI || TR_PLANT(1)) && (o + n <= od || o >= od + bytes || TR_PLANT(2));
}

/* The library as it always is, and the list's next place with room for bytes: its address, or 0. low: the lowest word under r15. */
TR_INLINE u32 tr_ready(const Sh4 *c, const u8 *V, const u8 *N, const u32 low, const u32 under, const u32 bytes) {
#define TR_V(a) (V + ((a) - RT_SP_VIEW))
    if (UNLIKELY((low & 0xFFF00003u) != 0x8C000000u) || UNLIKELY(c->fpscr & (FPSCR_PR | FPSCR_SZ)) ||
        UNLIKELY(rt_r32(TR_V(RT_SP_MODE)) & 0x5400u) || UNLIKELY(rt_r32(TR_V(RT_STATE_PTR)) != RT_STATE_AT) ||
        UNLIKELY(rt_r32(TR_V(RT_SP_P_BEGUN)) != RT_SP_BEGUN) || UNLIKELY(rt_r32(TR_V(RT_SP_P_NEXT)) != RT_SP_NEXT)) return 0;
#ifndef __3DS__
    if (g_io_write_hook) return 0;                      /* (the two registers of the store queues) */
#endif
    const u32 at = rt_r32(N), od = at & (RAM_SIZE - 1u);
    if (UNLIKELY((at & 0x1F00001Fu) != 0x0C000000u) || UNLIKELY(od < RT_SP_ROOM) || UNLIKELY(od > RAM_SIZE - 256u - bytes)) return 0;
    const u8 *const L = g_code_line + (0x88F800u >> 5);
    const u32 lines = L[0] | L[(0x88FBE0u - 0x88F800u) >> 5] | L[(0x890040u - 0x88F800u) >> 5] | L[(0x890060u - 0x88F800u) >> 5] |
                      g_code_line[0x8A3300u >> 5];
    if (UNLIKELY(lines) && !TR_PLANT(3)) return 0;
    const u32 lo = low & (RAM_SIZE - 1u);
    if (UNLIKELY(!ram_unwatched_w(lo >> 5, ((lo + under - 1u) >> 5) - (lo >> 5) + 1u)) && !TR_PLANT(4)) return 0;
    if (UNLIKELY(!ram_unwatched_w(od >> 5, bytes >> 5)) && !TR_PLANT(5)) return 0;
    return at;
}

/* the polygon as begun: its header's words, and what they are sent as */
typedef struct TrHead { u32 p0, p1, p2, p3, kind; } TrHead;
TR_INLINE TrHead tr_begin(const u8 *H, const u32 uv, const u32 clear) {
    TrHead h;
    h.kind = (clear ? 0x02100002u : 0x00080002u) | (uv ? 8u : 0u);
    h.p0 = (rt_r32(H) & 0xFDFFFF00u) | (h.kind & 0x020000FFu);
    if (TR_PLANT(6)) h.p0 = (rt_r32(H) & 0xFFFFFF00u) | (h.kind & 0x020000FFu);
    h.p1 = rt_r32(H + 4);
    h.p2 = (rt_r32(H + 8) & 0xFFE7FFFFu) | (h.kind & 0x00180000u);
    h.p3 = rt_r32(H + 12);
    return h;
}
/* the header at d; its other words are what its queue q held */
TR_INLINE void tr_send_head(u8 *d, const TrHead *h, const u32 uv, const u32 clear, const u32 *q) {
    rt_w32(d, h->p0); rt_w32(d + 4, h->p1);
    rt_w32(d + 8, clear || TR_PLANT(7) ? h->p2 : (h->p2 & 0x03EFFFFFu) | 0x20080000u);
    rt_w32(d + 12, uv ? h->p3 : q[3]);
    rt_w32(d + 16, q[4]); rt_w32(d + 20, q[5]); rt_w32(d + 24, q[6]); rt_w32(d + 28, q[7]);
}
/* a corner */
TR_INLINE void tr_corner(u8 *d, const u32 w0, const f32 x, const f32 y, const f32 iz, const u32 w4, const u32 w5, const u32 colour, const u32 w7) {
    rt_w32(d, w0); rt_wf(d + 4, x); rt_wf(d + 8, y); rt_wf(d + 12, iz); rt_w32(d + 16, w4); rt_w32(d + 20, w5); rt_w32(d + 24, colour);
    rt_w32(d + 28, w7);
}
/* the library's words, the queues and the registers once all is sent; next: the list's place then, last: the end of what was sent */
TR_INLINE void tr_close(Sh4 *restrict c, u8 *V, u8 *N, const TrHead *h, const u32 clear, const u32 at, const u32 next, const u8 *d0, const u8 *end) {
    u32 *const r = c->r;
    u8 *const P = TR_V(RT_SP_P), *const H = TR_V(RT_STATE_AT + 0x90u);
    if (end - d0 > 32) rt_words8((u8 *)g_sq + ((at + (u32)(end - d0) - 64u) & 32u), end - 64);
    rt_words8((u8 *)g_sq + ((at + (u32)(end - d0) - 32u) & 32u), TR_PLANT(8) ? d0 : end - 32);
    g_p4[0][14] = g_p4[0][15] = at >> 24 & 28u;
    rt_w32(N + (clear ? 8u : 0u), next);
    const u32 n0 = rt_r32(N), n2 = rt_r32(N + 8), n4 = rt_r32(N + 16);
    rt_w32(P, h->p0); rt_w32(P + 4, h->p1); rt_w32(P + 8, h->p2); rt_w32(P + 12, h->p3);
    rt_w32(P + 16, n0); rt_w32(P + 20, n2); rt_w32(P + 24, n4); rt_w32(P + 28, rt_r32(N + 4)); rt_w32(P + 32, rt_r32(N + 12));
    rt_w32(P + 36, at & 0xFC000000u); rt_w32(P + 40, RT_SP_P + (clear ? 20u : 16u));
    rt_w32(H, h->p0); rt_w32(H + 8, h->p2);
    rt_w32(TR_V(RT_SP_BEGUN), h->kind);
    r[0] = 0x9Cu; r[2] = n4; r[3] = 0x4000u; r[4] = RT_SP_P; r[5] = RT_SP_P_NEXT; r[6] = RT_SP_NEXT; r[7] = n2;
    SET_T(c, 1);
}

/* point p by the matrix */
#define TR_ROW(m, i, x, y, z) FCANON(u2f((m)[i]) * (x) + u2f((m)[4 + (i)]) * (y) + u2f((m)[8 + (i)]) * (z) + u2f((m)[12 + (i)]))

/* The cut at the near plane as the game does it (0x8C64F780): n corners from the first set of arrays into the second. Every place it
 * writes is written, in its order; f: fr0 to fr5. Returns the corners left. */
typedef struct TrCut { u32 r2, r7, fpul, n, stores; f32 f[6]; } TrCut;
static __attribute__((noinline, cold)) u32 tr_cut(TrCut *t, u8 *f, const u32 F, const u32 low, const u32 ip, const u32 ic, const u32 iu, const u32 op,
                                                 const u32 oc, const u32 ou, const u32 n, const u32 uv, const f32 near) {
    u8 *const l = f - (F - low);        /* its nine locals */
    u32 k = 0, prev = n - 1u, x7 = 0;
    for (u32 i = 0; i < n; i++) {
        const f32 cz = rt_f32a(f + ip + 12u * i + 8u), pz = rt_f32a(f + ip + 12u * prev + 8u);
        const f32 a = FCANON(pz - near), b = FCANON(cz - near);
        x7 = F + ip;
        t->f[1] = b;
        t->n += 41u;
        if (0.0f > a * b) {
            const u8 *const p = f + ip + 12u * prev, *const q = f + ip + 12u * i, *const cp = f + ic + 4u * prev, *const cq = f + ic + 4u * i;
            u8 *const o = f + op + 12u * k, *const co = f + oc + 4u * k;
            const f32 e = FCANON(FCANON(near - pz) / FCANON(cz - pz));
            const f32 x = rt_f32a(p), y = rt_f32a(p + 4), dx = FCANON(rt_f32a(q) - x), dy = FCANON(rt_f32a(q + 4) - y);
            const f32 oy = FCANON(e * dy + y);
            rt_wf(o, FCANON(e * dx + x)); rt_wf(o + 4, oy); rt_wf(o + 8, near);
            t->f[0] = t->f[4] = e; t->f[5] = y; t->f[1] = oy;
            rt_w32(l + 28, F + ip + 12u * prev); rt_w32(l + 32, F + ip + 12u * i);
            t->n += 67u + 99u - 2u; t->stores += 7u + 12u;
            if (uv) {
                const u8 *const up = f + iu + 4u * prev, *const uq = f + iu + 4u * i;
                u8 *const uo = f + ou + 4u * k;
                for (u32 j = 0; j < 4; j += 2) {
                    const s32 v = rt_s16(up + j);
                    const f32 d = (f32)(rt_s16(uq + j) - v);
                    const u16 w = (u16)ftrc_val(FCANON(e * d + (f32)v));
                    memcpy(uo + j, &w, 2);
                    t->f[1] = d;
                }
                rt_w32(l + 20, F + iu + 4u * prev); rt_w32(l + 24, F + iu + 4u * prev);
                t->n += 48u; t->stores += 6u;
            }
            for (s32 j = 3; j >= 0; j--) {
                const s32 v = cp[j];
                t->fpul = ftrc_val(FCANON(e * (f32)((s32)cq[j] - v) + (f32)v));
                co[j] = (u8)t->fpul;
            }
            for (u32 j = 4; j < 20; j += 4) rt_w32(l + j, F + ic + 4u * prev);
            rt_w32(l, F + ic);
            l[0] = cp[0];
            x7 = F + oc + 4u * k;
            k++;
        }
        t->r2 = F + ip + 12u * i;
        t->f[2] = cz; t->f[3] = near;
        if (!(near > cz)) {
            memcpy(f + op + 12u * k, f + ip + 12u * i, 12);
            if (uv) memcpy(f + ou + 4u * k, f + iu + 4u * i, 4);
            memcpy(f + oc + 4u * k, f + ic + 4u * i, 4);
            t->r2 = F + ic + 4u * i;
            t->f[3] = cz;
            x7 = F + op + 12u * k;
            t->n += uv ? 50u : 38u; t->stores += uv ? 6u : 4u;
            k++;
        }
        prev = i;
    }
    t->r7 = x7;
    t->n += 17u + 2u * (n - 1u) + 10u;
    return k;
}

/* The corners of the second set of arrays sent (0x8C64FA28, 0x8C64FBA8): the first, the last, the second, the last but one ... */
typedef struct TrScreen { f32 kx, ky, mx, my; } TrScreen;
TR_INLINE TrScreen tr_screen(const u8 *V) {
    const f32 dist = rt_f32a(V);
    const TrScreen s = {FCANON(dist * rt_f32a(V + 52)), FCANON(dist * rt_f32a(V + 56)), rt_f32a(V + 12), rt_f32a(V + 16)};
    return s;
}
TR_INLINE u8 *tr_send(Sh4 *restrict c, u8 *d, u32 q, const TrScreen *s, const u32 *keep, const u8 *pt, const u8 *col, const u8 *tex, const u32 n,
                      const u32 uv) {
    u32 lo = 0, hi = n - 1u, i = 0;
    f32 iz = 0, before = 0, X, x;
    for (u32 k = 0;; k++) {
        const u8 *const p = pt + 12u * i;
        before = iz;
        iz = FCANON(1.0f / rt_f32a(p + 8));
        x = FCANON(rt_f32a(p) * s->kx);
        X = FCANON(iz * x + s->mx);
        const f32 Y = FCANON(iz * (rt_f32a(p + 4) * s->ky) + s->my);
        const u32 *const w = keep + ((q >> 5) & 1u) * 8u;
        const u32 end = k + 1u == n;
        if (uv) {
            const s32 u = rt_s16(tex + 4u * i), v = rt_s16(tex + 4u * i + 2u);
            tr_corner(d, end ? 0xF0000000u : 0xE0000000u, X, Y, iz, f2u((f32)u * 0.00390625f), f2u((f32)v * 0.00390625f), rt_r32(col + 4u * i), w[7]);
            c->fpul = (u32)u;
        } else tr_corner(d, end ? 0xF0000000u : 0xE0000000u, X, Y, iz, w[4], w[5], rt_r32(col + 4u * i), w[7]);
        d += 32; q ^= 32u;
        if (end) break;
        if (TR_PLANT(9)) i++;
        else i = k & 1u ? ++lo : hi--;
    }
    rt_wf((u8 *)&c->fr[0], iz); rt_wf((u8 *)&c->fr[2], X); rt_wf((u8 *)&c->fr[3], x); rt_wf((u8 *)&c->fr[4], s->ky);
    if (uv) { c->fr[5] = 0x3B800000u; rt_wf((u8 *)&c->fr[6], s->kx); rt_wf((u8 *)&c->fr[7], iz); rt_wf((u8 *)&c->fr[8], before); }
    else { rt_wf((u8 *)&c->fr[5], s->kx); rt_wf((u8 *)&c->fr[6], iz); rt_wf((u8 *)&c->fr[7], before); }
    return d;
}
/* its instructions and stores */
TR_INLINE u32 tr_send_cost(const u32 n, const u32 uv) { return uv ? 21u + 58u * (n - 1u) + 61u : 22u + 53u * (n >> 1) + 48u * ((n - 1u) >> 1) + 55u; }
TR_INLINE u32 tr_send_stores(const u32 n, const u32 uv) { return uv ? 5u + 15u * n : 7u + 13u * n; }

/* the begin and the header, with the way to them */
TR_INLINE u32 tr_begin_cost(const u32 uv, const u32 clear) {
    return 35u + (uv ? (clear ? 3u + 8u + 2u + 36u : 3u + 2u + 6u + 2u + 40u) : (clear ? 3u + 8u + 1u + 34u : 3u + 6u + 1u + 38u));
}

TR_INLINE s32 tr_poly(Sh4 *restrict c, const s32 left) {
    u32 *const r = c->r, *const fr = c->fr;
    const u32 S = r[15], F = S - TR_POLY_FRAME, low = F - TR_UNDER, n = r[5], attr = r[6], so = S & (RAM_SIZE - 1u);
    const u32 uv = attr >> 31, clear = attr & 0x40u;
    if (UNLIKELY(n - 3u > TR_MOST - 3u) || UNLIKELY(!(attr & 0x20u)) || NOFIT(left < (s32)(700u + 500u * n))) return 0;
    u8 *const V = RT_BASE(RT_SP_VIEW), *const N = RT_HI(RT_SP_NEXT);
    const u32 bytes = 32u + 64u * n;                    /* (a corner more for each one cut, at the most) */
    const u32 at = tr_ready(c, V, N + (clear ? 8u : 0u), low, TR_POLY_FRAME + TR_UNDER, bytes), od = at & (RAM_SIZE - 1u);
    if (UNLIKELY(!at) || UNLIKELY(!tr_in(r[4], uv ? 12u : 8u, so, od, bytes))) return 0;
    u8 *const st = RT_HI(S), *const f = st - TR_POLY_FRAME;
    const u8 *const in = g_ram_arr + (r[4] & (RAM_SIZE - 1u));
    const u32 pa = rt_r32(in), pc = rt_r32(in + 4), pu = uv ? rt_r32(in + 8) : 0;
    const u32 cols = !uv || pc;                         /* a textured one without colours: the frame's words as they are */
    if (UNLIKELY(!tr_in(pa, 12u * n, so, od, bytes)) || (cols && UNLIKELY(!tr_in(pc, 4u * n, so, od, bytes))) ||
        (uv && UNLIKELY(!tr_in(pu, 4u * n, so, od, bytes)))) return 0;
    /* under r15: the registers, the three sets of arrays */
    const u8 *const pts = g_ram_arr + (pa & (RAM_SIZE - 1u));
    for (u32 i = 0; i < 7; i++) rt_w32(st - 4u - 4u * i, r[14 - i]);
    rt_w32(st - 32, c->pr);
    rt_w32(f + 0x7E0, F + 0x640u); rt_w32(f + 0x7E4, F + 0x434u); rt_w32(f + 0x7E8, F + 0x3B4u);
    rt_w32(f + 0x7D0, F + 0x4B4u); rt_w32(f + 0x7D4, F + 0x330u); rt_w32(f + 0x7D8, F + 0x2ACu);
    rt_w32(f + 0x7C0, F + 0x114u); rt_w32(f + 0x7C4, F + 0x8Cu); rt_w32(f + 0x7C8, F + 4u);
    const f32 near = rt_f32a(V + 44), far = rt_f32a(V + 48);
    f32 x = 0, y = 0, z = 0;
    u32 beyond = n, nearer = 0;
    for (u32 i = 0; i < n; i++) {
        const u8 *const p = pts + 12u * i;
        const f32 a = rt_f32a(p), b = rt_f32a(p + 4), d = rt_f32a(p + 8);
        x = TR_ROW(c->xf, 0, a, b, d); y = TR_ROW(c->xf, 1, a, b, d); z = TR_ROW(c->xf, 2, a, b, d);
        u8 *const o = f + 0x640 + 12u * i;
        rt_wf(o, x); rt_wf(o + 4, y); rt_wf(o + 8, z);
        if ((TR_PLANT(10) ? z >= far : z > far) && beyond == n) beyond = i;
        nearer |= near > z;
    }
    u32 cost = 54u + 23u * n + 5u + 2u, stores = 17u + 3u * n;
    r[1] = 0x7F0u;
    if (UNLIKELY(beyond < n)) {
        rt_wf((u8 *)&fr[0], x); rt_wf((u8 *)&fr[1], y);
        fr[2] = rt_r32(f + 0x640 + 12u * beyond + 8u); rt_wf((u8 *)&fr[3], far);
        r[0] = 0; r[2] = TR_FAR_PC; r[3] = F + 4u; r[4] = F + 0x640u + 12u * beyond; r[5] = n; r[6] = beyond; r[7] = TR_FAR;
        SET_T(c, 1);
        c->mem_stores += stores;
        return (s32)(cost + 5u + 9u * beyond + 7u + 2u + 11u);
    }
    cost += 5u + 9u * n + 3u + 8u;
    if (uv) {
        memcpy(__builtin_assume_aligned(f + 0x3B4, 4), __builtin_assume_aligned(g_ram_arr + (pu & (RAM_SIZE - 1u)), 4), 4u * n);
        cost += (cols ? 34u : 25u) * n; stores += (cols ? 3u : 2u) * n;
    } else { cost += 15u * n; stores += n; }
    if (cols) memcpy(__builtin_assume_aligned(f + 0x434, 4), __builtin_assume_aligned(g_ram_arr + (pc & (RAM_SIZE - 1u)), 4), 4u * n);
    /* the cut at the near plane: its own words, then with every corner before it a copy */
    rt_w32(f - 4, r[4]); rt_w32(f - 8, attr & 0x80000000u); rt_w32(f - 12, n); rt_w32(f - 16, attr); rt_w32(f - 20, 0);
    rt_w32(f - 24, n); rt_w32(f - 28, TR_XFORM);
    u32 count = n;
    if (LIKELY(!nearer)) {
        memcpy(__builtin_assume_aligned(f + 0x4B4, 4), __builtin_assume_aligned(f + 0x640, 4), 12u * n);
        memcpy(__builtin_assume_aligned(f + 0x330, 4), __builtin_assume_aligned(f + 0x434, 4), 4u * n);
        if (uv) memcpy(__builtin_assume_aligned(f + 0x2AC, 4), __builtin_assume_aligned(f + 0x3B4, 4), 4u * n);
        rt_wf((u8 *)&fr[1], FCANON(z - near));
        cost += 17u + (uv ? 91u : 79u) * n + 2u * (n - 1u) + 10u;
        stores += 7u + (uv ? 6u : 4u) * n;
    } else {
        TrCut t = {.fpul = c->fpul, .n = 0, .stores = 7, .f = {x, 0, 0, 0, u2f(fr[4]), u2f(fr[5])}};
        count = tr_cut(&t, f, F, low, 0x640u, 0x434u, 0x3B4u, 0x4B4u, 0x330u, 0x2ACu, n, uv, near);
        for (u32 i = 0; i < 6; i++) rt_wf((u8 *)&fr[i], t.f[i]);
        c->fpul = t.fpul;
        cost += t.n; stores += t.stores;
        if (count < 3u) {
            r[0] = count; r[2] = t.r2; r[3] = 3u; r[4] = F + 0x7E0u; r[5] = n; r[6] = F + 0x7D0u; r[7] = t.r7;
            SET_T(c, 0);
            c->mem_stores += stores;
            return (s32)(cost + 8u + 4u + 11u);
        }
    }
    /* sent */
    const TrHead h = tr_begin(TR_V(RT_STATE_AT + 0x90u), uv, clear);
    const TrScreen s = tr_screen(V);
    u32 keep[16];
    memcpy(keep, g_sq, sizeof keep);
    u8 *const d = g_ram_arr + od;
    tr_send_head(d, &h, uv, clear, keep + ((at >> 5) & 1u) * 8u);
    const u8 *const end = tr_send(c, d + 32, at + 32u, &s, keep, f + 0x4B4, f + 0x330, f + 0x2AC, count, uv);
    rt_w32(f - 4, count); rt_w32(f - 12, TR_BEGIN);
    if (uv) rt_w32(f - 16, 0);
    else rt_w32(f - 24, 12u * (count >> 1));
    if (!TR_PLANT(11)) rt_w32(f, 0xE0000000u | ((at + (u32)(end - d)) & 0x03FFFFFFu));
    tr_close(c, V, N, &h, clear, at, TR_PLANT(12) ? at : at + (u32)(end - d), d, end);
    cost += 8u + 4u + 3u + 41u + 3u + tr_begin_cost(uv, clear) + 4u + 2u + (uv ? 8u : 10u) + tr_send_cost(count, uv) + 3u + 9u + 3u + 41u + 11u;
    stores += 9u + 6u + (uv ? 16u : 15u) + 1u + tr_send_stores(count, uv) + 1u + 9u;
    c->mem_stores += TR_PLANT(13) ? stores - 1u : stores;
    return (s32)cost;
}

/* ---- the triangles ---- */
typedef struct TrCorner { f32 x, y, z, iz, X, Y; } TrCorner;    /* before the lens and on the screen */
typedef struct TrTris {                                         /* what does not change from one to the next */
    u8 *f; const u8 *pts, *col, *tex; const u32 *keep; const f32 *m; u32 F, in, step, attr; f32 near; TrScreen s;
} TrTris;
TR_INLINE void tr_see(TrCorner *restrict o, const TrTris *t, const f32 *restrict m, const u32 i) {
    const u8 *const p = t->pts + 12u * i;
    const f32 a = rt_f32a(p), b = rt_f32a(p + 4), e = rt_f32a(p + 8);
    o->x = FCANON(m[0] * a + m[3] * b + m[6] * e + m[9]);
    o->y = FCANON(m[1] * a + m[4] * b + m[7] * e + m[10]);
    o->z = FCANON(m[2] * a + m[5] * b + m[8] * e + m[11]);
    o->iz = FCANON(1.0f / o->z);
    o->X = FCANON(o->iz * (o->x * t->s.kx) + t->s.mx);
    o->Y = FCANON(o->iz * (o->y * t->s.ky) + t->s.my);
}
/* the words that a triangle leaves in the frame: its corners, */
static void tr_tri_points(const TrTris *t, const TrCorner *v0, const TrCorner *v1, const TrCorner *v2) {
    u8 *const o = t->f + 0x88;
    memcpy(o, v0, 12); memcpy(o + 12, v1, 12); memcpy(o + 24, v2, 12);
}
/* once the far plane lets it through also their colours and u v, and the cut's own; i: its first corner, j the one before its second */
static void tr_tri_words(const TrTris *t, const u32 i, const u32 j) {
    u8 *const f = t->f;
    const u32 at[3] = {i, j + 1u, j + 2u};
    for (u32 k = 0; k < 3; k++) {
        rt_w32(f + 0x4C + 4u * k, rt_r32(t->col + 4u * at[k]));
        if (t->attr >> 31) rt_w32(f + 0x40 + 4u * k, rt_r32(t->tex + 4u * at[k]));
    }
    rt_w32(f - 4, t->in); rt_w32(f - 8, t->step); rt_w32(f - 12, TR_XFORM); rt_w32(f - 16, t->attr & 0x80000000u); rt_w32(f - 20, i);
    rt_w32(f - 24, t->attr); rt_w32(f - 28, j + 2u);
}
/* and once sent, the sender's over them */
static void tr_tri_sent(const TrTris *t, const u32 i, const u32 last) {
    if (t->attr >> 31) rt_w32(t->f - 16, i);
    else rt_w32(t->f - 24, 12u * last);
}
/* a triangle that went through whole, as the last of its kind for now: the frame and the registers */
static __attribute__((noinline)) void tr_tri_whole(Sh4 *restrict c, const TrTris *t, const u32 i, const u32 j) {
    u8 *const f = t->f;
    u32 *const fr = c->fr;
    const u32 uv = t->attr >> 31;
    TrCorner v[3];
    tr_see(&v[0], t, t->m, i); tr_see(&v[1], t, t->m, j + 1u); tr_see(&v[2], t, t->m, j + 2u);
    tr_tri_points(t, &v[0], &v[1], &v[2]);
    tr_tri_words(t, i, j);
    memcpy(f + 0x58, f + 0x88, 36);
    memcpy(f + 0x30, f + 0x4C, 12);
    if (uv) { memcpy(f + 0x20, f + 0x40, 12); c->fpul = (u32)rt_s16(t->tex + 4u * (j + 1u)); }
    tr_tri_sent(t, i, 1u);
    rt_wf((u8 *)&fr[0], v[1].iz); rt_wf((u8 *)&fr[1], FCANON(v[2].z - t->near)); rt_wf((u8 *)&fr[2], v[1].X);
    rt_wf((u8 *)&fr[3], FCANON(v[1].x * t->s.kx)); rt_wf((u8 *)&fr[4], t->s.ky);
    if (uv) { fr[5] = 0x3B800000u; rt_wf((u8 *)&fr[6], t->s.kx); rt_wf((u8 *)&fr[7], v[1].iz); rt_wf((u8 *)&fr[8], v[2].iz); }
    else { rt_wf((u8 *)&fr[5], t->s.kx); rt_wf((u8 *)&fr[6], v[1].iz); rt_wf((u8 *)&fr[7], v[2].iz); }
}
/* one that the near plane cuts, by the game's steps; returns the corners sent */
typedef struct TrDone { u32 cost, stores; } TrDone;
static __attribute__((noinline, cold)) u32 tr_tri_cut(Sh4 *restrict c, const TrTris *t, TrDone *o, u8 *d, const u32 q, const u32 i, const u32 j,
                                                     const TrCorner *v0, const TrCorner *v1, const TrCorner *v2) {
    const u32 uv = t->attr >> 31;
    u8 *const f = t->f;
    tr_tri_points(t, v0, v1, v2);
    tr_tri_words(t, i, j);
    TrCut k = {.fpul = c->fpul, .n = 0, .stores = 7, .f = {v2->x, 0, 0, 0, u2f(c->fr[4]), u2f(c->fr[5])}};
    const u32 n = tr_cut(&k, f, t->F, t->F - TR_UNDER, 0x88u, 0x4Cu, 0x40u, 0x58u, 0x30u, 0x20u, 3, uv, t->near);
    for (u32 a = 0; a < 6; a++) rt_wf((u8 *)&c->fr[a], k.f[a]);
    c->fpul = k.fpul;
    o->cost += k.n; o->stores += k.stores;
    if (n < 3u) return 0;
    tr_send(c, d, q, &t->s, t->keep, f + 0x58, f + 0x30, f + 0x20, n, uv);
    tr_tri_sent(t, i, n >> 1);
    o->cost += (uv ? 12u : 15u) + tr_send_cost(n, uv); o->stores += tr_send_stores(n, uv);
    return n;
}

TR_INLINE s32 tr_tris(Sh4 *restrict c, const s32 left) {
    u32 *const r = c->r, *const fr = c->fr;
    const u32 S = r[15], F = S - TR_TRIS_FRAME, low = F - TR_UNDER, count = r[5], attr = r[6], so = S & (RAM_SIZE - 1u), in = r[4];
    const u32 uv = attr >> 31, clear = attr & 0x40u, fan = attr & 1u, step = attr & 2u ? 1u : fan ? 2u : 3u;
    if (UNLIKELY(count - 1u >= TR_TRIS_MOST) || UNLIKELY(!(attr & 0x20u)) || NOFIT(left < (s32)(600u + 2000u * count))) return 0;
    u8 *const V = RT_BASE(RT_SP_VIEW), *const N = RT_HI(RT_SP_NEXT);
    const u32 bytes = 32u + 128u * count, most = (count - 1u) * step + 3u;      /* (a triangle cut once has four corners) */
    const u32 at = tr_ready(c, V, N + (clear ? 8u : 0u), low, TR_TRIS_FRAME + TR_UNDER, bytes), od = at & (RAM_SIZE - 1u);
    if (UNLIKELY(!at) || UNLIKELY(!tr_in(in, uv ? 12u : 8u, so, od, bytes))) return 0;
    const u8 *const ip = g_ram_arr + (in & (RAM_SIZE - 1u));
    const u32 pa = rt_r32(ip), pc = rt_r32(ip + 4), pu = uv ? rt_r32(ip + 8) : 0;
    if (UNLIKELY(!tr_in(pa, 12u * most, so, od, bytes)) || UNLIKELY(!tr_in(pc, 4u * most, so, od, bytes)) ||
        (uv && UNLIKELY(!tr_in(pu, 4u * most, so, od, bytes)))) return 0;
    u8 *const st = RT_HI(S), *const f = st - TR_TRIS_FRAME, *const d0 = g_ram_arr + od;
    for (u32 i = 0; i < 7; i++) rt_w32(st - 4u - 4u * i, r[14 - i]);
    rt_w32(st - 32, c->pr);
    rt_w32(f + 0xBC, F + 0x88u); rt_w32(f + 0xC0, F + 0x4Cu); rt_w32(f + 0xC4, F + 0x40u);
    rt_w32(f + 0xAC, F + 0x58u); rt_w32(f + 0xB0, F + 0x30u); rt_w32(f + 0xB4, F + 0x20u);
    rt_w32(f - 4, in); rt_w32(f - 8, TR_BEGIN);         /* (the begin's two: they stay if no triangle gets as far as the cut) */
    const TrHead h = tr_begin(TR_V(RT_STATE_AT + 0x90u), uv, clear);
    u32 keep[16];
    memcpy(keep, g_sq, sizeof keep);
    tr_send_head(d0, &h, uv, clear, keep + ((at >> 5) & 1u) * 8u);
    f32 m[12];
    for (u32 i = 0; i < 4; i++) for (u32 k = 0; k < 3; k++) m[3u * i + k] = u2f(c->xf[4u * i + k]);
    const f32 far = rt_f32a(V + 48), near = rt_f32a(V + 44);
    const TrTris t = {f, g_ram_arr + (pa & (RAM_SIZE - 1u)), g_ram_arr + (pc & (RAM_SIZE - 1u)), g_ram_arr + (pu & (RAM_SIZE - 1u)), keep, m, F, in,
                      step, attr, near, tr_screen(V)};
    rt_wf((u8 *)&fr[4], rt_f32a(V));

    u8 *d = d0 + 32;
    u32 q = at + 32u, whole = 0, last = 0, waits = 0, gone = 3, i = 0;
    TrDone o = {0, 0};                                  /* of the triangles that do not go through whole */
    TrCorner v[3], *v0 = &v[0], *v1 = &v[1], *v2 = &v[2];
    if (fan || step == 1u) tr_see(v0, &t, m, 0);
    if (step == 1u) tr_see(v2, &t, m, 1u);              /* (it becomes the second) */
    for (u32 k = 0;;) {
        const u32 first = fan ? 0 : i;
        if (step == 1u) {
            TrCorner *const w = v1;
            v1 = v2;
            v2 = w;
            if (!fan && k) { v2 = v0; v0 = w; }         /* the strip: the second becomes the first, the third the second */
        } else {
            if (!fan) tr_see(v0, &t, m, i);
            tr_see(v1, &t, m, i + 1u);
        }
        tr_see(v2, &t, m, i + 2u);
        gone = v0->z > far ? 0u : v1->z > far ? 1u : v2->z > far ? 2u : 3u;
        if (UNLIKELY(gone < 3u)) { o.cost += 9u * gone + 7u + 2u; }
        else if (UNLIKELY(near > v0->z || near > v1->z || near > v2->z) && !TR_PLANT(14)) {
            if (waits) tr_tri_whole(c, &t, fan ? 0 : last, last);       /* (the words of the one before come first) */
            waits = 0;
            o.cost += 27u + 3u + 2u + (uv ? 48u : 0u) + 35u + 4u; o.stores += 3u + (uv ? 6u : 0u);
            const u32 n = tr_tri_cut(c, &t, &o, d, q, first, i, v0, v1, v2);
            d += 32u * n; q += 32u * n;
        } else {
            /* the first, the third, the second */
            const u32 *const ka = keep + ((q >> 5) & 1u) * 8u, *const kb = keep + ((~q >> 5) & 1u) * 8u;
            const u32 c0 = rt_r32(t.col + 4u * first), c1 = rt_r32(t.col + 4u * i + 4u), c2 = rt_r32(t.col + 4u * i + 8u);
            if (uv) {
                const u8 *const x0 = t.tex + 4u * first, *const x1 = t.tex + 4u * i + 4u;
                tr_corner(d, 0xE0000000u, v0->X, v0->Y, v0->iz, f2u((f32)rt_s16(x0) * 0.00390625f), f2u((f32)rt_s16(x0 + 2) * 0.00390625f), c0, ka[7]);
                tr_corner(d + 32, 0xE0000000u, v2->X, v2->Y, v2->iz, f2u((f32)rt_s16(x1 + 4) * 0.00390625f), f2u((f32)rt_s16(x1 + 6) * 0.00390625f), c2, kb[7]);
                tr_corner(d + 64, 0xF0000000u, v1->X, v1->Y, v1->iz, f2u((f32)rt_s16(x1) * 0.00390625f), f2u((f32)rt_s16(x1 + 2) * 0.00390625f), c1, ka[7]);
            } else {
                tr_corner(d, 0xE0000000u, v0->X, v0->Y, v0->iz, ka[4], ka[5], c0, ka[7]);
                tr_corner(d + 32, 0xE0000000u, v2->X, v2->Y, v2->iz, kb[4], kb[5], TR_PLANT(15) ? c1 : c2, kb[7]);
                tr_corner(d + 64, 0xF0000000u, v1->X, v1->Y, v1->iz, ka[4], ka[5], c1, ka[7]);
            }
            d += 96; q += 96u;
            last = i;
            waits = 1;
            whole++;
        }
        i += step;
        if (++k == count) break;
    }
    i -= step;
    if (waits) tr_tri_whole(c, &t, fan ? 0 : last, last);
    if (gone < 3u) {                                    /* the last one is too far: its corners, and what the far plane was asked */
        tr_tri_points(&t, v0, v1, v2);
        rt_wf((u8 *)&fr[0], v2->x); rt_wf((u8 *)&fr[1], v2->y); rt_wf((u8 *)&fr[2], (gone == 0 ? v0 : gone == 1u ? v1 : v2)->z);
        rt_wf((u8 *)&fr[3], far);
    }
    rt_w32(f + 28, count); rt_w32(f + 4, count); rt_w32(f + 8, fan); rt_w32(f + 12, attr & 0x20u);
    for (u32 k = 16; k < 28; k += 4) rt_w32(f + k, 1u + count * step);
    const u32 sent = (u32)(d - d0);
    rt_w32(f, 0xE0000000u | ((at + sent) & 0x03FFFFFFu));
    c->macl = fan ? 0 : (count - 1u) * step;
    tr_close(c, V, N, &h, clear, at, at + sent, d0, d);
    r[1] = 0xCCu;
    const u32 each = 3u + (fan ? 2u : 3u) + 78u + 5u + 2u + 16u;    /* the points, the far plane's question, the counters */
    const u32 cost = 41u + 41u + 5u + tr_begin_cost(uv, clear) + 8u + 2u + (attr & 2u ? 0u : fan ? 2u : 1u) + 16u + each * count + 2u * (count - 1u) + o.cost +
                     whole * (27u + 3u + 2u + (uv ? 48u : 0u) + 35u + 17u + 3u * (uv ? 91u : 79u) + 4u + 10u + 4u + (uv ? 12u : 15u) + tr_send_cost(3, uv)) +
                     3u + 9u + 3u + 41u + 11u;
    const u32 stores = 15u + 9u + 6u + (uv ? 16u : 15u) + 1u + 6u + 13u * count + o.stores +
                       whole * (3u + (uv ? 6u : 0u) + 7u + 3u * (uv ? 6u : 4u) + tr_send_stores(3, uv)) + 1u + 9u;
    c->mem_stores += TR_PLANT(16) ? stores - 1u : stores;
    return (s32)cost;
}

/* ==== 0x8C0BFD40, 0x8C0C017E: a step of Tails' trails ====================================================================
 *
 * While Tails holds the attack, each step makes two pieces a tail, an outer one (18 steps) and an inner one (12); about 56 are alive.
 * r4 the piece's task: +32 its work, +44 where it is now. The work: +6 its age; +8, +20 and +32, +44: the points its four corners
 * move from and to. A step from its second on: two corners go a hundredth (the inner one a fifth) of the way on, the age goes up, the
 * four corners' colours are worked out from the age, blending is set to add (two calls), the quad drawn (0x8C63D354), blending set
 * back (two calls), and 0x8C09190C asks whether the piece is still near enough to stay.
 *
 * tr_step is all of that in one go, with rt_state for the blending (of two calls after each other only the second is worked out in
 * full: the first leaves no word that the second does not write, but its own item and the header's third word), tr_poly and rt_range.
 * Whichever of them declines, the game's code goes on at that very call: pc, registers and stack stand as at its entry.
 *
 * Declined (0, nothing written): the first step; the last; an outer piece's steps 9 to 11, which strike; FPSCR.PR or SZ; a stack
 * outside the first megabyte at 0x8C000000; a task, work or place not on 4 bytes above the stack in main RAM, or over each other,
 * the arrays that all pieces share, the colours or the library's words; a watched code line under a word to write; too few
 * instructions left. */
#define TR_OUTER_PC 0x8C0BFD40u
#define TR_INNER_PC 0x8C0C017Eu
#define TR_LEAVE_PC RT_RANGE_OUTER
#define TR_SHARED 0x8C7A2210u   /* 32 words: corners and colours, the outer one's, then the inner one's */

/* two calls after each other that set the blending's two sides to v: r4 0 at the first and 1 at the second, back0 and back1 the ways
 * back, three instructions between them. 0: nothing written, as before the first */
TR_INLINE s32 tr_blend(Sh4 *restrict c, const s32 left, const u32 v, const u32 back0, const u32 back1) {
    u8 *const p = RT_HI(RT_STATE_AT);
    const u32 was = rt_r32(p + 0x98), item = rt_r32(p + 44), e0 = k_rt_blend[v], e1 = k_rt_blend[12u + v], stores = c->mem_stores;
    rt_w32(p + 0x98, (was & ~(e0 << 24)) | (e0 & 0xFF000000u));
    rt_w32(p + 44, TR_PLANT(17) ? item : v);
    c->r[5] = v; c->r[4] = 1; c->pr = back1; c->pc = RT_STATE_BLEND;
    const s32 n = rt_state(c, left);
    if (UNLIKELY(!n)) {
        rt_w32(p + 0x98, was); rt_w32(p + 44, item);
        c->r[4] = 0; c->pr = back0;
        return 0;
    }
    c->mem_stores += c->mem_stores - stores - 1u;
    return n + n + 3 + (s32)(e0 >> 8 & 0xFFu) - (s32)(e1 >> 8 & 0xFFu);
}

/* is [a, a + n) clear of [b, b + m)? */
TR_INLINE int tr_apart(const u32 a, const u32 n, const u32 b, const u32 m) { return a + n <= b || b + m <= a; }

TR_INLINE s32 tr_step(Sh4 *restrict c, const s32 left, u32 *restrict pc, const u32 inner) {
    u32 *const r = c->r, *const fr = c->fr;
    const u32 S = r[15], so = S & (RAM_SIZE - 1u), task = r[4], shared = TR_SHARED + (inner ? 0x40u : 0u), po = shared & (RAM_SIZE - 1u);
    if (UNLIKELY(((S - 12u) & 0xFFF00003u) != 0x8C000000u) || UNLIKELY(c->fpscr & (FPSCR_PR | FPSCR_SZ)) ||
        UNLIKELY(!tr_in(task, 48u, so, po, 0x50u))) return 0;
    const u8 *const t = g_ram_arr + (task & (RAM_SIZE - 1u));
    const u32 work = rt_r32(t + 32), at = rt_r32(t + 44), wo = work & (RAM_SIZE - 1u);
    if (UNLIKELY(!tr_in(work, 56u, so, po, 0x50u)) || UNLIKELY(!tr_in(at, 12u, so, po, 0x50u))) return 0;
    u8 *const w = g_ram_arr + wo;
    const u8 *const q = g_ram_arr + (at & (RAM_SIZE - 1u));
    const u32 age = (u32)rt_s16(w + 6) & 0xFFFFu, next = age + 1u;
    if (UNLIKELY(age - 1u >= (inner ? 10u : 16u)) || (!inner && UNLIKELY(age - 9u < 3u) && !TR_PLANT(18)) || NOFIT(left < 6000)) return 0;
    if (UNLIKELY(!tr_apart(wo, 56, (task & (RAM_SIZE - 1u)) + 32u, 16)) || UNLIKELY(!tr_apart(wo, 56, at & (RAM_SIZE - 1u), 12)) ||
        UNLIKELY(!tr_apart(wo, 56, 0x257A00u, 0x40)) || UNLIKELY(!tr_apart(wo, 56, 0x671000u, 0xC000))) return 0;
    if ((UNLIKELY(!ram_unwatched_w(wo >> 5, ((wo + 55u) >> 5) - (wo >> 5) + 1u)) || UNLIKELY(!ram_unwatched_w(po >> 5, 3)) ||
         UNLIKELY(g_code_line[(so - 12u) >> 5] | g_code_line[(so - 4u) >> 5])) && !TR_PLANT(19)) return 0;
    u8 *const st = RT_HI(S), *const P = RT_HI(TR_SHARED) + (inner ? 0x40 : 0), *const C = P + 48;
    const u32 outside = c->pr, r13 = r[13], r14 = r[14];
    rt_w32(st - 4, r14); rt_w32(st - 8, r13); rt_w32(st - 12, outside);
    /* two corners on their way */
    const f32 k = inner ? u2f(0x3E4CCCCCu) : u2f(0x3C23D70Au);
    f32 x[3], y[3];
    for (u32 i = 0; i < 3; i++) {
        const f32 a = rt_f32a(w + 44 + 4 * i), b = rt_f32a(w + 32 + 4 * i);
        x[i] = FCANON(k * FCANON(a - rt_f32a(q + 4 * i)) + a);
        y[i] = FCANON(k * FCANON(b - rt_f32a(w + 8 + 4 * i)) + b);
        rt_wf(w + 44 + 4 * i, x[i]); rt_wf(w + 32 + 4 * i, y[i]);
    }
    if (TR_PLANT(20)) w[52] ^= 1;
    const u16 kept = (u16)next;
    memcpy(w + 6, &kept, 2);
    /* the colours: the first and the fourth go by the age that is next, the second and the third by this one */
    const u8 *const tab = g_ram_arr + 0x257A00u + (inner ? 0x20u : 0u);
    const f32 per = inner ? u2f(0x3DAAAAABu) : u2f(0x3D638E3Au);
    const f32 f6 = FCANON((f32)(s32)(TR_PLANT(21) && age == 5u ? age : next) * per), f7 = FCANON((f32)(s32)(next + 1u) * per);
    const f32 f4 = FCANON(1.0f - f6), f5 = FCANON(1.0f - f7);
    f32 mix = 0, mix7 = 0, out = 0;
    static const u8 k_to[4] = {0, 4, 12, 8};
    for (u32 i = 0; i < 4; i++) {
        const u8 *const c0 = tab + (i & 2u ? 8 : 0), *const c1 = c0 + 4;
        u8 *const o = C + k_to[i];
        const f32 a = i & 1u ? f6 : f7, b = i & 1u ? f4 : f5;
        for (s32 j = 2; j >= 0; j--) {
            mix = FCANON((f32)c0[j] * b + FCANON(a * (f32)c1[j]));
            out = FCANON(b * mix);
            o[j] = (u8)(c->fpul = ftrc_val(out));
        }
        if (i == 2u) mix7 = mix;
    }
    memcpy(__builtin_assume_aligned(P, 4), __builtin_assume_aligned(w + 32, 4), 24);
    memcpy(__builtin_assume_aligned(P + 24, 4), __builtin_assume_aligned(q, 4), 12);
    memcpy(__builtin_assume_aligned(P + 36, 4), __builtin_assume_aligned(w + 8, 4), 12);
    c->mem_stores += 3u + 6u + 1u + 12u + 12u;
    /* the registers at the first call */
    fr[0] = f2u((f32)tab[8]); rt_wf((u8 *)&fr[2], out); fr[3] = rt_r32(w + 16); rt_wf((u8 *)&fr[4], f4); rt_wf((u8 *)&fr[5], f5);
    rt_wf((u8 *)&fr[6], mix); rt_wf((u8 *)&fr[7], mix7);
    const u32 frame = inner ? 12u : 24u;
    r[15] = S - frame;
    r[0] = 8; r[1] = rt_r32(w + 52); r[2] = rt_r32(w + 40); r[3] = at; r[4] = 0; r[5] = 10;
    if (inner) { r[6] = shared + 36u; r[7] = 0x8C257A28u; r[13] = RT_STATE_BLEND; r[14] = task; }
    else { r[6] = shared + 48u; r[7] = shared + 56u; r[13] = task; r[14] = RT_STATE_BLEND; }
    SET_T(c, 1);
    s32 cost = inner ? 8 + 85 + 265 : 9 + 83 + (age >= 9u ? 4 : 0) + 10 + 265, n;
    const u32 back = inner ? 0x8C0C0508u : 0x8C0C0152u;         /* behind the first call; the others: +6, +16, +22, +28 */
    c->pr = back; *pc = RT_STATE_BLEND;
    n = TR_REFUSE(1) ? 0 : tr_blend(c, left - cost, 10, back, back + 6u);
    if (UNLIKELY(!n)) return cost;
    cost += n + 5;
    r[3] = TR_POLY_PC; r[4] = 0x8C257A10u + (inner ? 0x20u : 0u); r[5] = 4; r[6] = 96; c->pr = back + 16u; *pc = TR_POLY_PC;
    n = TR_REFUSE(2) ? 0 : tr_poly(c, left - cost);
    if (UNLIKELY(!n)) return cost;
    cost += n + 3;
    r[4] = 0; r[5] = 1; c->pr = back + 22u; *pc = RT_STATE_BLEND;
    n = TR_REFUSE(3) ? 0 : tr_blend(c, left - cost, 1, back + 22u, back + 28u);
    if (UNLIKELY(!n)) { if (TR_PLANT(32)) r[15] = S; return cost; }
    cost += n + (inner ? 6 : 3);
    r[2] = TR_LEAVE_PC; r[4] = task; *pc = TR_LEAVE_PC;
    if (inner) { r[13] = r13; r[14] = r14; r[15] = S; c->pr = outside; }
    else c->pr = 0x8C0C0174u;
    n = TR_REFUSE(4) ? 0 : rt_range_if(c, left - cost, pc, 1, 1);
    if (UNLIKELY(!n)) return cost;
    if (inner) return cost + n;
    r[13] = r13; r[14] = r14; r[15] = S; c->pr = outside; *pc = outside;
    return cost + n + 5;
}

#include "core/natives/plainmodel.h"

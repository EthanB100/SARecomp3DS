#pragma once
/* A small see-through model drawn in one piece (game_native2.h g_onepass, ONEPASS_SMALL; docs/design/natives.md, "One pass").
 *
 * The draw of a model is made for many points: the transform, the lights, the context, the sets, the strips are natives of
 * their own, each with its tests, its loop and its registers put back. A shard of glass has four points and one strip. For it
 * the ways between the loops are nearly all of the work, and each of them is another piece of code to fetch. Here a model of
 * 3 to SM_POINTS points with one textured see-through mesh set goes through one loop over its points (place on the screen,
 * light, reflection) and one over its strips' corners.
 *
 * sm_run(c, e, n): a model from its register save on, as md_draw (onepass_draw.h) from 0: e the entry (0 with Kamui's context,
 * 1 without, 2 without the cull), n the instructions before it, not yet charged. 1: the model is drawn, and the state is the
 * one md_draw leaves. 0: not for this form. Then nothing has been written but words of the vertices drawn, with what the
 * transform stores there first of all: md_draw does the whole model from its beginning.
 *
 * The state is the same either way: every byte of the game's memory (the stack's dead words and the store queues' leftovers in
 * it too), every register, T, the instruction and store counts, the idle detector's words. What allows it:
 *  - all that is asked stands before the first word of the drawing is written. One set, its material, its texture's record, its
 *    lists, the points and the normals lie where onepass_draw.h wants a model's data; every index names one of the points;
 *    every point lies in front of the near plane, so the strips go to the plain routine;
 *  - see-through sets go into a list in main RAM (both QACRs area 3), which the game sends to the TA later. The list may lie
 *    beside the model's data: what the game reads after the header was stored (the model, the set, the material, the two lists
 *    or the normals) must be clear of it. Nothing of it is watched, nor of the vertices, the colours, the stack words, the
 *    draw's own words;
 *  - nothing is pending, the stages this stands for may run (drawglue.h), and the slice holds all of it.
 * A model that asks for anything else goes the general way: more points or sets, an opaque or untextured one (those go to the
 * TA), another palette, a point at or behind the near plane, a light that is not a number.
 *
 * SM_PLANT(k): planted fault k of tests/smallmodel_check.c and of the runner's check of whole recordings
 * (platform/host/smallcheck.h). SM_SEEN(name): that test's count of the ways taken. */
#define SM_POINTS 8u
#define SM_CORNERS 40u      /* of all strips together */
#define SM_LUT 0x8C038F60u  /* the palette of the lights: 256 pairs of colours, and 256 more for a shining material */
#define SM_TABLE 0x03D760u  /* the points' offset colours */
#define SM_NEEDS (MD_NEED | 1u << DG_TX)
#ifndef __3DS__
/* the runner's count of why models went the general way, and its planted fault (platform/host/smallcheck.h) */
enum {
    SMN_SIZE, SMN_KIND, SMN_NEAR, SMN_LIST, SMN_STRIPS, SMN_OVER, SMN_WATCH, SMN_PLACE, SMN_CONTEXT, SMN_SLICE, SMN_NOW, SMN_LIGHT, SMN_N
};
static u64 g_sm_no[SMN_N];
static int g_sm_plant;
#define SM_NO(k) do { g_sm_no[k]++; return 0; } while (0)
#ifndef SM_PLANT
#define SM_PLANT(k) (g_sm_plant == (k))
#endif
#else
#define SM_NO(k) return 0
#define SM_PLANT(k) 0
#endif
#ifndef SM_SEEN
#define SM_SEEN(name) ((void)0)
#endif

#if DG_G2
typedef u32 __attribute__((may_alias)) SmWord;
/* the words 1 to 7 of a vertex parameter */
typedef struct __attribute__((may_alias)) SmVert { f32 x, y, z, u, v; u32 col, ofs; } SmVert;

/* [a, a + na) and [b, b + nb) have no byte in common (offsets; none of them goes around) */
#define SM_APART(a, na, b, nb) ((u32)((a) - (b)) >= (nb) && (u32)((b) - (a)) >= (na))

static __attribute__((noinline)) int sm_run(Sh4 *c, unsigned e, u32 n) {
    u32 *const r = c->r;
    u8 *const D = DW_BASE(DW_D), *const G = D - (DW_D - DW_GBR);
    const u32 mo = dw_at(r[4]);
    if (UNLIKELY(!DW_DATA(mo) || (mo & 3u))) SM_NO(SMN_PLACE);
    const u8 *const mp = D + (s32)mo;
    const u32 nv = dw_r32(mp + 8);
    if (nv - 3u > SM_POINTS - 3u || dw_r16(mp + 20) != 1u) SM_NO(SMN_SIZE);

    /* the set, its material and its lists */
    const u32 set = dw_r32(mp + 12), so = dw_at(set), mats = dw_r32(mp + 16);
    if (UNLIKELY(!DW_DATA(so) || (so & 3u))) SM_NO(SMN_PLACE);
    const u8 *const sp = D + (s32)so;
    const u32 kind = dw_r16(sp), m20 = (kind & 0x3FFFu) * 20u, m = mats + m20, ao = dw_at(m);
    if (UNLIKELY(!DW_DATA(ao) || (ao & 3u))) SM_NO(SMN_PLACE);
    const u8 *const ap = D + (s32)ao;
    const u32 raw = dw_r32(ap + 16), mask = dw_r32(G + 0x1C);
    u32 fl = raw, cost = n;                                 /* the instructions */
    if (mask) {
        fl = (fl & dw_r32(G + 0x20)) | dw_r32(G + 0x24);
        cost += e == 2 ? 8u : 4u;
    }
    if ((fl & 0x00300000u) != 0x00300000u || !(raw & 0x00200000u)) SM_NO(SMN_KIND);       /* textured and see-through */
    const u32 env = raw & 0x00400000u;
    const u32 po = dw_at(dw_r32(mp)), no = dw_at(dw_r32(mp + 4)), io = dw_at(dw_r32(sp + 4)), uo = dw_at(dw_r32(sp + 20));
    if (UNLIKELY(!DW_DATA(po) || !DW_DATA(no) || !DW_DATA(io) || ((po | no) & 3u) || (io & 1u))) SM_NO(SMN_PLACE);
    if (!env && UNLIKELY(!DW_DATA(uo) || (uo & 1u))) SM_NO(SMN_PLACE);
    /* (md_run has asked md_ready: nothing pending, the stages' code as it was, the draw's own words) */
    if (UNLIKELY(((g_dg_ok & SM_NEEDS) != SM_NEEDS && !SM_PLANT(17)) ||
                 dw_r32(G + 88) != SM_LUT || (s32)dw_r32(G + 40) >= 0 || TEST_EXIT())) SM_NO(SMN_NOW);

    /* the corners: the point of each, and bit 7 at a strip's end */
    u8 at[SM_CORNERS];
    u32 nc = 0;
    const u32 fixed = dw_r32(g_ram_arr + 0x037980u + ((kind & 0xC000u) >> 12)), sets = dw_r16(sp + 2);
    const u8 *ip = D + (s32)io;
    if (sets - 1u >= SM_CORNERS / 3u) SM_NO(SMN_STRIPS);
    for (u32 k = sets; k; k--) {
        u32 h = fixed;
        if (!fixed) {
            h = dw_r16(ip);
            ip += 2;
            cost += h & 0x8000u ? 3u : 1u;
            h &= 0x7FFFu;
        }
        if (h - 3u > SM_CORNERS - 3u - nc) SM_NO(SMN_STRIPS);   /* nc <= SM_CORNERS - 3 here: asked at the strip before */
        do {
            const u32 x = dw_r16(ip);
            if (UNLIKELY(x >= nv) && !SM_PLANT(1)) SM_NO(SMN_STRIPS);
            at[nc++] = (u8)(x & 0x7Fu);
            ip += 2;
        } while (--h);
        at[nc - 1u] |= 0x80u;
        if (nc > SM_CORNERS - 3u && k != 1u) SM_NO(SMN_STRIPS);
    }

    /* the polygon parameter's words 1 to 4 and the see-through list's pointer: the working copy, or the context it is
     * loaded from, with the five words that only go through (onepass.h kx_copy) */
    u8 *const P = DW_BASE(DW_POLY);
    u32 w1, w2, w3, w4, w6, w5 = 0, w7 = 0, w8 = 0, w9 = 0, t = 1, ctx = 0;
    u8 *A = NULL, *B = NULL;
    if (e == 0) {
        const u32 a = dw_r32(g_ram_arr + KX_PA), xo = OP_OFF(a + 0x90u);
        ctx = dw_r32(g_ram_arr + KX_PB);
        const u32 bo = OP_OFF(ctx);
        if (UNLIKELY(a != g_kx_a || ctx != g_kx_b || xo - 0x870000u >= 0x7FF00u || bo - 0x870000u >= 0x7FF00u))
            SM_NO(SMN_CONTEXT);
        if (UNLIKELY(g_code_line[xo >> 5] | g_code_line[(xo + 15u) >> 5] | g_code_line[bo >> 5] | g_code_line[(bo + 19u) >> 5]))
            SM_NO(SMN_CONTEXT);
        A = g_ram_arr + xo;
        B = g_ram_arr + bo;
        t = (dw_r32(g_ram_arr + KX_FL) >> 14 & 1u) ^ 1u;
        w1 = op_r32(A); w2 = op_r32(A + 4); w3 = op_r32(A + 8); w4 = op_r32(A + 12);
        w5 = op_r32(B); w8 = op_r32(B + 4); w9 = op_r32(B + 12);
        w6 = op_r32(B + 16u - 8u * t);
        w7 = op_r32(B + 8u + 8u * t);
    } else {
        w1 = dw_r32(P + 4); w2 = dw_r32(P + 8); w3 = dw_r32(P + 12); w4 = dw_r32(P + 16); w6 = dw_r32(P + 24);
    }

    /* the list: 32 bytes for the header, 32 a corner */
    const u32 lo = (w6 & 0x00FFFFFFu) - DW_D, ln = 32u * (nc + 1u);
    if (UNLIKELY((w6 & 0x1C00001Fu) != 0x0C000000u || lo > 0x6F0000u - 32u * (SM_CORNERS + 5u))) SM_NO(SMN_LIST);
    if (UNLIKELY(!SM_APART(mo, 24u, lo, ln) || !SM_APART(so, 24u, lo, ln) || !SM_APART(ao, 20u, lo, ln) ||
                 !SM_APART(io, 2u * (nc + sets), lo, ln) ||
                 !(env ? SM_APART(no, 12u * nv, lo, ln) : SM_APART(uo, 4u * nc, lo, ln))) && !SM_PLANT(2))
        SM_NO(SMN_OVER);
    /* the stack's two words, the vertices drawn */
    const u32 st = (r[15] - 8u) & 0x7FFFFFFFu, stack = st - 0x0C000000u;
    const u32 vb = dw_r32(g_ram_arr + 0x88F58Cu), vo = dw_at(vb);
    if (UNLIKELY(stack >= 0xFFF0u || (stack & 3u) || !DW_VERT(vo) || (vo & 31u))) SM_NO(SMN_PLACE);
    u32 lines;
    memcpy(&lines, g_code_line + ((vo + DW_D) >> 5), 4);
    if (UNLIKELY((lines | g_code_line[SM_TABLE >> 5] | g_code_line[stack >> 5] | g_code_line[(stack + 4u) >> 5]) && !SM_PLANT(3)))
        SM_NO(SMN_WATCH);
    if (UNLIKELY(!ram_unwatched_w((lo + DW_D) >> 5, nc + 1u) && !SM_PLANT(4))) SM_NO(SMN_WATCH);
    if (NOFIT(!SM_PLANT(12) && c->slice_left < (s32)(MD_MOST + 900u + 45u * nc + 50u * sets))) SM_NO(SMN_SLICE);

    /* the texture's record */
    const u32 lo1 = dw_at(dw_r32(g_ram_arr + DW_TEX));
    if (UNLIKELY(!DW_DATA(lo1))) SM_NO(SMN_PLACE);
    const u32 eo = dw_at(dw_r32(D + (s32)lo1) + 12u * (dw_r32(ap + 12) & 0x3FFFFFFFu) + 8u);
    if (UNLIKELY(!DW_DATA(eo))) SM_NO(SMN_PLACE);
    const u32 to = dw_at(dw_r32(D + (s32)eo));
    if (UNLIKELY(!DW_REC(to))) SM_NO(SMN_PLACE);

    /* the points */
    SmVert v[SM_POINTS];
    u8 *const V = D + (s32)vo;
    const u32 *const xf = c->xf;
    const f32 one = 1.0f, zero = 0.0f;
    f32 last_z[2][3];                                       /* the words 4 to 6 that the transform leaves in each store queue */
    u32 clamps = 0;
    f32 pos = 0.0f;
    {
        const f32 m0 = u2f(xf[0]), m1 = u2f(xf[1]), m2 = u2f(xf[2]), m3 = u2f(xf[3]);
        const f32 m4 = u2f(xf[4]), m5 = u2f(xf[5]), m6 = u2f(xf[6]), m7 = u2f(xf[7]);
        const f32 m8 = u2f(xf[8]), m9 = u2f(xf[9]), m10 = u2f(xf[10]), m11 = u2f(xf[11]);
        const f32 m12 = u2f(xf[12]), m13 = u2f(xf[13]), m14 = u2f(xf[14]), m15 = u2f(xf[15]);
        const f32 cx = op_rf(G), cy = op_rf(G + 4), dist = op_rf(G + 8), thr = op_rf(G + 16);
        const f32 adist = FCANON(op_rf(G + 12) * dist);
        const u8 *const K = DW_BASE(0x038F10u);
        const f32 half = op_rf(K + 4), scale = op_rf(K + 8);
        const f32 k0 = op_rf(K + 0x14), k1 = op_rf(K + 0x18), k2 = op_rf(K + 0x1C);
        const f32 l0 = FCANON(m0 * k0 + m1 * k1 + m2 * k2 + m3 * zero);
        const f32 l1 = FCANON(m4 * k0 + m5 * k1 + m6 * k2 + m7 * zero);
        const f32 l2 = FCANON(m8 * k0 + m9 * k1 + m10 * k2 + m11 * zero);
        const u8 *p = D + (s32)po, *q = D + (s32)no;
        const u8 *lut1 = DW_BASE(OP_OFF(SM_LUT)) + 4;
        u8 *o = V;
        u32 base = 47u;
        if (!(fl & 0x00080000u)) {                          /* the material shines? */
            const int spec = dw_r32(ap + 4) != 0;
            base = spec ? 51u : 50u;
            if (spec) lut1 += 0x800;
            SM_SEEN(spec ? "light: shining" : "light: no shine");
        } else SM_SEEN("light: not asked");
        const u8 *const lut0 = DW_BASE(OP_OFF(SM_LUT));
        cost += base;
        f32 sum = 0.0f;
        for (u32 i = 0;;) {
            const f32 x = op_rf(p), y = op_rf(p + 4), z = op_rf(p + 8);
            p += 12;
            const f32 zz = FCANON(m2 * x + m6 * y + m10 * z + m14 * one);
            if (UNLIKELY(!(zz > thr)) && !SM_PLANT(5) && !(SM_PLANT(21) && zz == thr)) { SM_SEEN("near"); SM_NO(SMN_NEAR); }
            f32 xx = FCANON(m0 * x + m4 * y + m8 * z + m12 * one), yy = FCANON(m1 * x + m5 * y + m9 * z + m13 * one);
            f32 w = one;                                    /* the game divides 1 by the depth, or for every other point w */
            if (i && !(i & 1u) && !SM_PLANT(6)) w = FCANON(m3 * x + m7 * y + m11 * z + m15 * one);
            const f32 iz = FCANON(w / zz);
            xx = FCANON(xx * dist);
            yy = FCANON(yy * adist);
            xx = FCANON(xx * iz);
            yy = FCANON(yy * iz);
            xx = FCANON(xx + cx);
            yy = FCANON(yy + cy);
            if (i == nv) {                                  /* one more for an odd number: seen by nobody, but written */
                memcpy(o, &xx, 4); memcpy(o + 4, &yy, 4); memcpy(o + 8, &iz, 4);
                last_z[1][0] = xx; last_z[1][1] = yy; last_z[1][2] = iz;
                break;
            }
            const f32 a = op_rf(q), b = op_rf(q + 4), d = op_rf(q + 8);
            q += 12;
            pos = FCANON(a * l0 + b * l1 + d * l2 + one * zero);
            pos = FCANON(FCANON(pos * scale) + scale);
            sum += pos;
            const s32 li = lt_cvt(pos);
            u32 ix = (u32)li;
            if (UNLIKELY(ix > 255u)) { ix = li < 0 ? 0u : 255u; if (!SM_PLANT(10)) clamps++; }
            SmVert *const g = &v[i];
            g->x = xx; g->y = yy; g->z = iz;
            g->col = op_r32(lut0 + 8u * ix);
            g->ofs = op_r32(lut1 + 8u * ix);
            if (env) {
                f32 s = FCANON(m0 * a + m4 * b + m8 * d + m12 * zero), tt = FCANON(m1 * a + m5 * b + m9 * d + m13 * zero);
                s = FCANON(s * half);
                tt = FCANON(tt * half);
                g->u = FCANON(s + half);
                g->v = FCANON(tt + half);
            }
            memcpy(o, &xx, 4); memcpy(o + 4, &yy, 4); memcpy(o + 8, &iz, 4);
            o += 16;
            i++;
            if (i == nv && !(nv & 1u)) break;
        }
        if (UNLIKELY(!(sum - sum == 0.0f)) && !SM_PLANT(7)) { SM_SEEN("light: not a number"); SM_NO(SMN_LIGHT); }
        /* the registers the lights leave: the last two's own, and the normal behind the last one or that one's place */
        c->fr[7] = f2u(scale);
        if ((nv & 1u) || SM_PLANT(19)) q -= 12;
        c->fr[8] = op_r32(q); c->fr[9] = op_r32(q + 4); c->fr[10] = op_r32(q + 8);
        c->fr[11] = nv & 1u ? f2u(pos) : 0x3F800000u;
    }
    /* nothing below declines. (The points' places may be written before a model declines: the transform always writes them. The
     * colours may not: a model with every point behind the near plane gets none.) */
    for (u32 i = 0; i < nv; i++) op_w32(g_ram_arr + SM_TABLE + 4u * i, v[i].ofs);
    const u32 odd = nv & 1u, passes = (nv + 1u) >> 1, pairs = nv >> 1;
    const u32 q0 = ((vo >> 5) + passes - 1u) & 1u;          /* the store queue of the transform's last pass */
    if (!odd) { const SmVert *const g = &v[nv - 1u]; last_z[1][0] = g->x; last_z[1][1] = g->y; last_z[1][2] = g->z; }
    { const SmVert *const g = &v[2u * passes - 3u]; last_z[0][0] = g->x; last_z[0][1] = g->y; last_z[0][2] = g->z; }
    u32 stores = 12u + 1u + 8u * passes + 1u + 4u * pairs + odd + 1u + 8u;
    cost += 15u + 36u + 44u * passes + 46u * pairs + clamps + (odd ? 19u : 4u);

    /* the alpha of the vertices drawn, from the material's */
    {
        const u8 *const K = DW_BASE(0x038F10u);
        const u32 k = nv > 4u ? 2u : 1u;
        cost += 41u;
        f32 a = FCANON((f32)(s32)ap[3] * op_rf(K));
        a = FCANON(a + u2f(dw_r32(g_ram_arr + 0x88F5A8u)));
        if (a > 1.0f) { a = 1.0f; cost++; }
        if (!(a > 0.0f)) { a = 0.0f; cost++; }
        a = FCANON(a * op_rf(K + 12));
        u32 f = ftrc_val((f64)a), keep = 0x00FFFFFFu;
        c->fpul = f;
        int same;
        if (fl & 0x02000000u) {
            cost += 4u;
            f = f << 24 | 0x00FFFFFFu;
            keep = 0;
            same = f == v[0].col;
        } else {
            same = f == (SM_PLANT(8) ? v[0].col >> 24 : g2_sext8((u8)(v[0].col >> 24)));
            f <<= 24;
        }
        if (odd) {
            const u32 left_over = g_sq[8u * q0 + 7u];       /* that one more's fourth word: what the store queue had there */
            if (!SM_PLANT(13)) op_w32(V + 16u * nv + 12, left_over);
        }
        if (!same) {
            SM_SEEN("alpha: written");
            cost += 11u * k;
            stores += 4u * k;
            for (u32 i = 0; i < nv; i++) v[i].col = (v[i].col & keep) | f;
            for (u32 i = nv; i < 4u * k; i++) { u8 *const o = V + 16u * i + 12; op_w32(o, (op_r32(o) & keep) | f); }
        } else SM_SEEN("alpha: there");
        for (u32 i = 0; i < nv; i++) op_w32(V + 16u * i + 12, v[i].col);
    }

    /* the draw's own words, the header */
    memcpy(G + 0x5C, &r[8], 28);
    memcpy(G + 0x78, &c->fr[12], 16);
    dw_w32(G + 0x88, c->pr);
    dw_w32(G + 60, vb);
    dw_w32(G + 64, 0x8C03D760u);
    dw_w32(G + 52, m);
    dw_w32(G + 44, fl);
    u32 tab = 0x8C03D760u;
    cost += 5u + 2u + 17u;
    if (fl & 0x02000000u) {
        /* its own offset colours */
        tab = 0x8C03CF60u;
        cost += 137u;
        for (u32 i = 0; i < nv; i++) v[i].ofs = op_r32(g_ram_arr + 0x03CF60u + 4u * i);
        SM_SEEN("its own offset colours");
    } else cost += 135u;
    stores += 1u + 14u;
    {
        const u8 *const tp = D + (s32)to;
        u8 *const X = DW_BASE(DW_TEX);
        const u32 tx = dw_r32(tp);
        if (tx != dw_r32(X + 12)) {
            SM_SEEN("another texture");
            dw_w32(X + 12, tx);
            w3 = (w3 & ~63u) | (dw_r32(tp + 8) & 63u);
            w4 = dw_r32(tp + 12);
            cost += 11u;
            stores += 3u;
        }
    }
    dw_w32(G + 56, tab);
    w3 = (w3 & 0x03E0003Fu) | (fl & 0xFC07FF00u) | MS_VTXA | MS_MODA;
    w1 = (w1 & 0xFDFFFF00u) | MS_SHADE | MS_TEXOFS | MS_TRANS;
    dw_w32(G + 84, fixed);
    dw_w32(G + 68, 0);
    g_p4[0][14] = g_p4[0][15] = w6 >> 24 & 0x1Cu;           /* QACR0, QACR1 */
    if (SM_PLANT(16)) g_p4[0][15] ^= 4u;
    u32 *o = (u32 *)(D + lo);
    {
        const u32 h = lo >> 5 & 1u;                         /* the header's store queue: its other words are the transform's */
        const f32 *const z = last_z[h == q0 || SM_PLANT(9)];
        SmWord *const w = (SmWord *)o;
        w[0] = w1; w[1] = w2; w[2] = w3; w[3] = w4;
        w[4] = f2u(z[0]); w[5] = f2u(z[1]); w[6] = f2u(z[2]); w[7] = g_sq[8u * h + 7u];
        o += 8;
    }

    /* the corners */
    if (env) {
        SM_SEEN("strips: reflecting");
        cost += 3u + 9u + 3u + 10u * sets + 39u * nc;
        stores += 1u + 9u * nc;
        for (u32 i = 0; i < nc; i++, o += 8) {
            const u32 x = at[i];
            SmWord *const w = (SmWord *)o;
            w[0] = x & 0x80u ? 0xF0000000u : 0xE0000000u;
            *(SmVert *)&w[1] = v[x & 0x7Fu];
        }
        r[6] = 0x8C038F14u;
    } else {
        SM_SEEN("strips: plain");
        cost += 14u + 3u + 10u * sets + 30u * nc;
        stores += 1u + 2u * sets + 8u * nc;
        const f32 scale = op_rf(g_ram_arr + 0x038F10u);
        const u8 *u = D + (s32)uo;
        s32 lv = 0;
        for (u32 i = 0; i < nc; i++, o += 8, u += 4) {
            const u32 x = at[i];
            SmWord *const w = (SmWord *)o;
            SmVert *const g = &v[x & 0x7Fu];
            const s32 lu = (s16)dw_r16(u);
            lv = (s16)dw_r16(u + 2);
            g->u = FCANON((f32)lu * scale);
            g->v = FCANON((f32)lv * scale);
            w[0] = x & 0x80u ? 0xF0000000u : 0xE0000000u;
            *(SmVert *)&w[1] = *g;
        }
        c->fpul = SM_PLANT(18) ? (u32)(s32)(s16)dw_r16(u - 4) : (u32)lv;
        c->fr[11] = f2u(scale);
        r[6] = raw;
    }
    {   /* the last two of them, as the store queues keep them */
        const u32 h = ((u32)((u8 *)o - D) - 32u) >> 2 & 8u;
        const SmWord *const w = (const SmWord *)o;
        for (u32 i = 0; i < 8; i++) { g_sq[h + i] = w[(int)i - 8]; g_sq[(h ^ 8u) + i] = w[(int)i - 16]; }
        c->fr[0] = w[-7]; c->fr[1] = w[-6]; c->fr[2] = w[-5]; c->fr[3] = w[-2];
        c->fr[4] = w[-1]; c->fr[5] = w[-4]; c->fr[6] = w[-3];
    }
    {   /* the stack's dead words: where the sets and the strips came back to, the materials */
        u8 *const s = g_ram_arr + stack;
        if (!SM_PLANT(11)) dw_w32(s, mats);
        dw_w32(s + 4, k_md_way[e].mesh);
    }
    const u32 hi = w6 & 0xFC000000u, next = ((w6 & 0x03FFFFFFu) + ln) | hi;
    dw_w32(P + 4, w1);
    dw_w32(P + 12, w3);
    dw_w32(P + 16, w4);
    dw_w32(P + (SM_PLANT(20) ? 20 : 24), next);
    dw_w32(P + 40, hi);
    dw_w32(P + 44, 0x8C890058u);
    c->macl = m20;
    c->pc = c->pr;
    r[0] = 0x8C8FFE8Cu;
    if (e == 0) {
        SM_SEEN("entry 0");
        cost += 5u + 4u + 3u + 10u + (t ? 41u + 41u : 42u + 43u);
        stores += 9u + 1u + 9u;
        dw_w32(P + 8, w2); dw_w32(P + 20, w5); dw_w32(P + 28, w7); dw_w32(P + 32, w8); dw_w32(P + 36, w9);
        op_w32(A, w1);
        op_w32(A + 8, w3);
        op_w32(A + 12, w4);
        op_w32(B + (SM_PLANT(15) ? 16u : 16u - 8u * t), next);
        r[t ? 1 : 2] = ctx;
        r[t ? 2 : 1] = w7;
        r[3] = 0x4000u;
        r[4] = 0x8C890044u;
        r[5] = 0x8C88FC14u;
        r[6] = ctx;
        r[7] = next;
        SETT(t);
    } else {
        r[1] = 0x8C890058u;
        r[2] = set + 24u;
        r[3] = mats;
        r[5] = m;
        r[7] = 0;
        cost += 2u;
        if (e == 1) {
            SM_SEEN("entry 1");
            c->idle_target = 0x8C036FFCu;                   /* by a backward branch, after stores */
            c->idle_stores = c->mem_stores + stores + (SM_PLANT(14) ? 1u : 0u);
            c->idle_valid = 0;
            c->idle_passes = 0;
            stores++;
            r[1] = 0x8C890044u;
            r[0] = w3;
            cost += 5u + 5u;
        } else {
            SM_SEEN("entry 2");
            cost += 22u;
            stores += 2u;
        }
        SETT(1);
    }
    c->mem_stores += stores;
    DW_CHARGE(cost + 15u);
    return 1;
}
#endif

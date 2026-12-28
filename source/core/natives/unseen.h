#pragma once
/* A model outside the picture is left at once (offscreen.h g_unseen_on; docs/design/natives.md, "A model nobody can see").
 *
 * onepass_draw.h includes this before md_draw, which has the model's points on the screen and knows from md_outside that all
 * of them lie beyond one same edge. Until here everything is as ever. The game's code
 * would now light the model, go through its sets and walk every strip, and nothing of that can be seen. The routine has a
 * way out that leaves here, for a model with every point behind the near plane; md_unseen makes the state with which a model
 * outside takes that same way.
 *
 * What the rest would have left, and somebody reads later, is made here:
 *
 *   the polygon parameter's words, the texture it has (DW_TEX + 12), the words at gbr + 44, 52, 56, 64, 68 and 84: the next
 *     model's sets keep bits of them. A set changes only what the last one overwrites, but for the texture and its size: those
 *     stay from the last textured set. For entry 0 in Kamui's context too, loaded before the sets and stored back after them
 *   QACR0 and 1, as the last set's header has them
 *   the words the sets and the strips push on the stack: the game reads stack words it never set. Two, or ten for a model at
 *     the near plane: its strips go through the clip walk, and that through the clipper, whose words and registers (the other
 *     bank, MACH) are those of the last triangle of the model that the plane cuts: un_near looks for it
 *   r0 to r7, T and MACL
 *   the picture's range of depths, by which every triangle's depth is scaled: where the model reaches out of it, the depths
 *     of its strips are added as the capture would have, un_depth
 *
 * What is not made, because nobody but the model itself reads it: the colours of its points (vertices drawn, offset colours),
 * the clip walk's copies of these and the clipper's records, the see-through list's words and both lists' pointers, which do
 * not move on, the store queues, fr0 to fr11, FPUL. The instructions left out are not counted: so the switch is a
 * recording's, as hidden_draw is.
 *
 * Drawn as ever instead, with nothing written: a model at the near plane with a set that has no texture or reflects (other
 * routines clip those) or a point right on the plane, or whose last cut triangle takes offset colours from behind the table
 * of zeros (below); and whatever lies where ms_run would not take it.
 *
 * On the PC, platform/host/unseencheck.h: every such model of a running game both ways. UN_PLANT(k): planted fault k of that
 * check and of tests/unseen_check.c. UN_SEEN(name): their count of the ways taken. */
#ifdef __3DS__
#define UN_SEEN(name) ((void)0)
#define UN_PLANT(k) 0
#else
static int g_un_plant, g_unc_on;
static void unc_seen(const char *name);
#define UN_SEEN(name) (g_unc_on ? unc_seen(name) : (void)0)
#define UN_PLANT(k) (g_un_plant == (k))
#endif

#if DG_G2
/* a material's flags at p with the draw's masks */
#define UN_FLAGS(p) ((dw_r32((p) + 16) & and_) | or_)

/* The texture's record of the material at p, as an offset for D; 0: not where it should be. */
static inline u32 un_record(const u8 *D, const u8 *p) {
    const u32 po = dw_at(dw_r32(g_ram_arr + DW_TEX));
    if (UNLIKELY(!DW_DATA(po))) return 0;
    const u32 eo = dw_at(dw_r32(D + (s32)po) + 12u * (dw_r32(p + 12) & 0x3FFFFFFFu) + 8u);
    if (UNLIKELY(!DW_DATA(eo))) return 0;
    const u32 to = dw_at(dw_r32(D + (s32)eo));
    return LIKELY(DW_REC(to)) ? to : 0u;        /* DW_REC: never 0 */
}

/* What the clip walk (ninja_native.c, 0x8C037CCC) of a model at the near plane leaves behind. */
typedef struct {
    u32 open;               /* r6: the vertices of the last strip's open run at its end */
    u32 n;                  /* the last triangle that the near plane cut: its corners after the cut, 3 or 4; 0: none was cut */
    u32 r12, r1;            /* the walk's registers there: its place in the strip, from the end, and in the list of u and v */
    u32 last, b4;           /* its last edge is the last one cut; if not, whether its last corner lies behind the plane */
    u32 top;                /* 512 or more: one of its corners has such a number among the model's points */
    const u8 *set;          /* its set */
} UnNear;

/* 1/z as nearclip.h takes it: in front of the near plane; behind it, and none of the odd depths */
#define UN_IN(w) ((w) - 0x00800000u < 0x3EFFFFFFu)
#define UN_BEHIND(w) ((w) - 0x3F800001u < 0x3FFFFFFFu || (w) - 0x80800000u < 0x7F000000u)

/* The sets from the last one back to the one with the last triangle cut, their strips looked over. 0: a set that goes to
 * another routine, a list or a depth out of the ordinary. */
static __attribute__((noinline)) int un_near(const u8 *D, const u8 *first, const u8 *last, u32 mats, UnNear *o) {
    const u8 *const pv = D + (s32)dw_at(dw_r32(D - (DW_D - DW_GBR) + 60));     /* DW_VERT: md_draw has looked */
    for (const u8 *s = first; s <= last; s += 24) {
        const u32 ao = dw_at(mats + (dw_r16(s) & 0x3FFFu) * 20u);
        if (UNLIKELY(!DW_DATA(ao)) || (dw_r32(D + (s32)ao + 16) & 0x00600000u) != 0x00200000u) {
            UN_SEEN("not: near, a set without a texture or reflecting");
            return 0;
        }
    }
    o->n = 0;
    for (const u8 *s = last;; s -= 24) {
        const u32 fixed = dw_r32(g_ram_arr + 0x037980u + ((dw_r16(s) & 0xC000u) >> 12)), lo = dw_at(dw_r32(s + 4));
        const u8 *p = D + (s32)lo, *mix = NULL;             /* the last strip that the plane passes through, */
        u32 k = dw_r16(s + 2), room = 0x8000u, uv = dw_r32(s + 20), mix_n = 0, mix_uv = 0;      /* its vertices, its u and v */
        if (UNLIKELY(!DW_DATA(lo) || (lo & 1u) || k - 1u >= 0x4000u)) { UN_SEEN("not: near, a list"); return 0; }
        do {
            u32 n = fixed, in = 0, run = 0;
            if (!n) { n = dw_r16(p) & 0x7FFFu; p += 2; }
            if (UNLIKELY(n - 3u >= room - 3u)) { UN_SEEN("not: near, a list"); return 0; }
            room -= n + 1u;
            const u8 *const q = p;
            for (u32 i = n; i; i--, p += 2) {
                const u32 w = dw_r32(pv + 16 * (s32)(s16)dw_r16(p) + 8);
                if (LIKELY(UN_IN(w))) { in++; run++; }
                else if (LIKELY(UN_BEHIND(w))) run = 0;
                else { UN_SEEN("not: near, an odd depth"); return 0; }
            }
            if (in && in != n) { mix = q; mix_n = n; mix_uv = uv; }
            if (s == last && k == 1u) o->open = run < 3u || UN_PLANT(13) ? 0u : run - 1u;
            uv += 4u * n;
        } while (--k);
        if (mix) {
            const u8 *q = mix + 2u * mix_n;
            u32 t = mix_n - 2u;
#define UN_Z(i) (dw_r32(pv + 16 * (s32)(s16)dw_r16(q + 2 * (i)) + 8) < 0x3F800000u)
            u32 f0, f1 = UN_Z(-2), f2 = UN_Z(-1);
            for (;; f2 = f1, f1 = f0) {
                t--;
                q -= 2;
                f0 = UN_Z(-2);
                if (f0 + f1 + f2 - 1u < 2u) break;          /* there is one: neighbours on both sides, 3 vertices or more */
            }
#undef UN_Z
            o->n = 2u + f0 + f1 + f2;
            o->r12 = mix_n - 2u - t;
            o->r1 = mix_uv + 4u * (t + 1u);
            o->last = f1 != f2;
            o->b4 = !f2;
            o->top = dw_r16(q - 4) | dw_r16(q - 2) | dw_r16(q);
            o->set = s;
            UN_SEEN(s == last ? "near: a triangle cut in the last set" : "near: in another");
            return 1;
        }
        if (s == first || UN_PLANT(11)) { UN_SEEN("near: no triangle cut"); return 1; }
    }
}

/* The least and the greatest 1/z of the corners that the model's strips have in front of the near plane: what the capture's
 * range of depths gets from them (ta.c z_range; nearclip.h and tx_out for strips that are not sent). Every such corner is
 * in a triangle that is drawn or cut. A see-through set's strips go to a list in RAM, which the game sends later in the same
 * picture: the range that counts is the one at its end. 0: a list or a depth out of the ordinary. */
static __attribute__((noinline)) int un_depth(const u8 *D, const u8 *first, const u8 *last, int near, u32 *zlo, u32 *zhi) {
    const u8 *const pz = D + (s32)dw_at(dw_r32(D - (DW_D - DW_GBR) + 60)) + 8;
    const u32 span = near ? 0x3EFFFFFEu : 0x7149F2CAu - 0x00800000u;
    u32 a = 0xFFFFFFFFu, b = 0;
    for (const u8 *s = UN_PLANT(15) ? last : first; s <= last; s += 24) {
        const u32 fixed = dw_r32(g_ram_arr + 0x037980u + ((dw_r16(s) & 0xC000u) >> 12)), lo = dw_at(dw_r32(s + 4));
        const u8 *p = D + (s32)lo;
        u32 k = dw_r16(s + 2), room = 0x8000u;
        if (UNLIKELY(!DW_DATA(lo) || (lo & 1u) || k - 1u >= 0x4000u)) return 0;
        do {
            u32 n = fixed;
            if (!n) { n = dw_r16(p) & 0x7FFFu; p += 2; }
            if (UNLIKELY(n - 3u >= room - 3u)) return 0;
            room -= n + 1u;
            do {
                const u32 w = dw_r32(pz + 16 * (s32)(s16)dw_r16(p));
                p += 2;
                if (LIKELY(w - 0x00800000u <= span)) {
                    if (w < a) a = w;
                    if (w > b) b = w;
                } else if (!near || !UN_BEHIND(w)) return 0;
            } while (--n);
        } while (--k);
    }
    *zlo = a;
    *zhi = b;
    return 1;
}

/* The model mp (r4) of entry e, its points placed, g_nj_out set. near: some points lie behind the near plane, so its strips
 * go through the clip walk. 1: the state is made, md_draw goes on where it puts everything back. 0: nothing has been
 * written, the model is drawn as ever. */
static __attribute__((noinline)) int md_unseen(Sh4 *c, unsigned e, const u8 *mp, int near) {
    u32 *const r = c->r;
    u8 *const ram = g_ram_arr, *const D = DW_BASE(DW_D), *const G = D - (DW_D - DW_GBR);
    const u32 model = r[4], ns = dw_r16(mp + 20), set = dw_r32(mp + 12), so = dw_at(set), mats = dw_r32(mp + 16);
    if (UNLIKELY(ns - 1u >= 256u || !DW_DATA(so))) { UN_SEEN("not: its sets"); return 0; }
    const u32 mask = dw_r32(G + 0x1C), and_ = mask ? dw_r32(G + 0x20) : ~0u, or_ = mask ? dw_r32(G + 0x24) : 0u;
    const u8 *const first = D + (s32)so, *const last = first + 24u * (ns - 1u);

    /* the last set */
    const u32 kind = dw_r16(last), m20 = (kind & 0x3FFFu) * 20u, m = mats + m20, mo = dw_at(m);
    if (UNLIKELY(!DW_DATA(mo))) { UN_SEEN("not: a material"); return 0; }
    const u8 *p = D + (s32)mo;
    const u32 raw = dw_r32(p + 16), fl = (raw & and_) | or_;
    const unsigned leg = (fl >> 20 & 3u) | (fl >> 23 & 4u);

    /* the last texture's record: of the set that brought it in, which another set with the same texture may follow. None when
     * no set has a texture, or all have the one that is there already */
    u8 *const X = DW_BASE(DW_TEX);
    const u8 *rec = NULL, *s = last;
    u32 tx = 0;
    for (u32 f = fl;;) {
        if (LIKELY(f & 0x00200000u)) {
            const u32 to = un_record(D, p);
            if (UNLIKELY(!to)) { UN_SEEN("not: a texture"); return 0; }
            const u32 t = dw_r32(D + (s32)to);
            if (rec && t != tx) {
                UN_SEEN("textures: several");
                if (UN_PLANT(3) && tx == dw_r32(X + 12)) rec = NULL;
                break;
            }
            rec = D + (s32)to;
            tx = t;
        }
        if (s == first) {
            UN_SEEN(!rec ? "textures: none" : tx == dw_r32(X + 12) ? "textures: the one there" : "textures: one");
            if (tx == dw_r32(X + 12)) rec = NULL;
            break;
        }
        s -= 24;
        const u32 ao = dw_at(mats + (dw_r16(s) & 0x3FFFu) * 20u);
        if (UNLIKELY(!DW_DATA(ao))) { UN_SEEN("not: a material"); return 0; }
        p = D + (s32)ao;
        f = UN_FLAGS(p);
    }

    /* the first set's material: entry 2 has it from here, the others from the cull */
    const u32 m1 = mats + (dw_r16(first) & 0x3FFFu) * 20u;

    /* the stack's words: two, or ten when the clip walk and its clipper have pushed theirs */
    const u32 st = (r[15] - 8u) & 0x7FFFFFFFu, stack = st - 0x0C000000u;
    if (UNLIKELY(stack - 32u >= 0xFFD0u || (stack & 3u) || g_code_line[stack >> 5] || g_code_line[(stack + 4u) >> 5] ||
                 (near && g_code_line[(stack - 32u) >> 5]))) {
        UN_SEEN("not: the stack");
        return 0;
    }
    UnNear nc;
    if (near && ((c->sr & (SR_MD | SR_RB)) != (SR_MD | SR_RB) || !un_near(D, first, last, mats, &nc))) return 0;
    /* a set without light takes its offset colours from 512 zeros (0x8C03CF60), and from a point's number 512 on from what
     * follows them, the lit sets' table: then the clipper's last registers hold other colours than are made below */
    if (near && nc.n && nc.top >= 512u && !UN_PLANT(16) &&
        (UN_FLAGS(D + (s32)dw_at(mats + (dw_r16(nc.set) & 0x3FFFu) * 20u)) & 0x02200000u) == 0x02200000u) {
        UN_SEEN("not: near, past the zeros");
        return 0;
    }

    /* the picture's range of depths: does it have the model's (a cut triangle has corners on the near plane, at 1.0)? */
    const int deep = !ta_z_has(g_nj_out.zlo, near ? 0x3F800000u : g_nj_out.zhi) && !UN_PLANT(1);
    u32 zlo, zhi;
    if (UNLIKELY(deep) && !un_depth(D, first, last, near, &zlo, &zhi)) { UN_SEEN("not: a new depth"); return 0; }

    /* the polygon parameter's words and the list's pointer: the working copy, or the context it is loaded from (smallmodel.h) */
    u8 *const P = DW_BASE(DW_POLY);
    u32 w1, w3, w4, at;
    u8 *A = NULL;
    if (e == 0 && !UN_PLANT(2)) {
        const u32 a = dw_r32(ram + KX_PA), xo = OP_OFF(a + 0x90u), ctx = dw_r32(ram + KX_PB), bo = OP_OFF(ctx);
        if (UNLIKELY(a != g_kx_a || ctx != g_kx_b || xo - 0x870000u >= 0x7FF00u || bo - 0x870000u >= 0x7FF00u) ||
            UNLIKELY(g_code_line[xo >> 5] | g_code_line[(xo + 15u) >> 5] | g_code_line[bo >> 5] | g_code_line[(bo + 19u) >> 5])) {
            UN_SEEN("not: the context");
            return 0;
        }
        A = ram + xo;
        const u8 *const B = ram + bo;
        const u32 t = (dw_r32(ram + KX_FL) >> 14 & 1u) ^ 1u;
        const u32 w5 = op_r32(B), w6 = op_r32(B + 16u - 8u * t), w7 = op_r32(B + 8u + 8u * t);
        at = leg & 1u ? w6 : w5;
        if (UNLIKELY(at & 31u)) { UN_SEEN("not: the list"); return 0; }
        w1 = op_r32(A); w3 = op_r32(A + 8); w4 = op_r32(A + 12);
        /* nothing below declines */
        UN_SEEN("left, entry 0");
        dw_w32(P + 8, op_r32(A + 4));
        dw_w32(P + 20, w5); dw_w32(P + 24, w6); dw_w32(P + 28, w7);
        dw_w32(P + 32, op_r32(B + 4)); dw_w32(P + 36, op_r32(B + 12));
        r[t ? 1 : 2] = ctx;
        r[t ? 2 : 1] = w7;
        r[3] = 0x4000u;
        r[4] = 0x8C890044u;
        r[5] = 0x8C88FC14u;
        r[6] = ctx;
        r[7] = w6;
        SETT(t);
    } else {
        at = dw_r32(P + 20 + 4u * (leg & 1u));
        if (UNLIKELY(at & 31u)) { UN_SEEN("not: the list"); return 0; }
        w1 = dw_r32(P + 4); w3 = dw_r32(P + 12); w4 = dw_r32(P + 16);
        UN_SEEN(e == 2 ? "left, entry 2" : "left, entry 1");
        r[1] = 0x8C890054u + 4u * (leg & 1u);
        r[2] = set + 24u * ns;
        r[3] = mats;
        r[5] = near ? dw_r32(G + 60) : m;
        r[6] = near ? nc.open : (raw & 0x00600000u) == 0x00600000u ? 0x8C038F14u : raw; /* a reflecting set's strips leave their constant */
        r[7] = 0;
        SETT(1);
        if (e == 2) dw_w32(G + 52, m1);
    }

    if (UNLIKELY(deep)) {
        UN_SEEN("a new depth");
        if (zlo <= zhi) { ta_z_add(zlo); ta_z_add(zhi); }
        if (near && nc.n && !UN_PLANT(14)) ta_z_add(0x3F800000u);
    }

    /* as ms_run: the last texture, then the last set */
    if (rec && !UN_PLANT(4)) {
        dw_w32(X + 12, tx);
        if (!UN_PLANT(5)) w3 = (w3 & ~63u) | (dw_r32(rec + 8) & 63u);
        w4 = dw_r32(rec + 12);
        dw_w32(P + 16, w4);
    } else if (e == 0) dw_w32(P + 16, w4);
    const MsLeg *const L = &k_ms_leg[leg];
    if (!UN_PLANT(6)) {
        w3 = (w3 & 0x03E0003Fu) | (fl & 0xFC07FF00u) | L->k4c | (e == 0 ? 0xC0u : 0u);
        w1 = (w1 & 0xFDFFFF00u) | L->k44;
    }
    dw_w32(P + 4, w1);
    dw_w32(P + 12, w3);
    dw_w32(P + 40, at & 0xFC000000u);
    dw_w32(P + 44, 0x8C890054u + 4u * (leg & 1u));
    if (A && !UN_PLANT(7)) { op_w32(A, w1); op_w32(A + 8, w3); op_w32(A + 12, w4); }
    if (!UN_PLANT(8)) g_p4[0][14] = g_p4[0][15] = at >> 24 & 0x1Cu; /* QACR0, QACR1 */
    dw_w32(G + 44, fl);
    dw_w32(G + 56, (leg & 6u) == 6u ? 0x8C03CF60u : 0x8C03D760u);
    dw_w32(G + 64, 0x8C03D760u);
    dw_w32(G + 68, 0);
    dw_w32(G + 84, dw_r32(ram + 0x037980u + ((kind & 0xC000u) >> 12)));
    c->macl = m20;
    u8 *const T = ram + stack;
    dw_w32(T + 4, UN_PLANT(10) ? 0u : k_md_way[e].mesh);
    if (!near) dw_w32(T, UN_PLANT(9) ? 0u : mats);
    else {
        /* pr, r13, r7, r4, r3 of the last set's walk; r12, r11 + 12, r1, r13 of the clipper (nearclip.h nc_cut_push) */
        dw_w32(T, 0x8C037836u);
        dw_w32(T - 4, r[13]);
        dw_w32(T - 8, 1);
        dw_w32(T - 12, model);
        dw_w32(T - 16, mats);
        if (nc.n && !UN_PLANT(12)) {
            dw_w32(T - 20, nc.r12);
            dw_w32(T - 24, nc.r1 + 8u);
            dw_w32(T - 28, nc.r1);
            dw_w32(T - 32, r[13]);
            /* its registers, those of the other bank. The last thing it cuts is the first byte of an offset colour, and that
             * is one and the same in all of a model's: the light takes them from one half of its table, in which it is, and
             * a set without light has a table of zeros. So their difference is 0, and the last product */
            u32 *const b = c->r_bank;
            const u8 *const p1 = D + (s32)dw_at(m1);
            const u32 f1 = UN_FLAGS(p1), fc = UN_FLAGS(D + (s32)dw_at(mats + (dw_r16(nc.set) & 0x3FFFu) * 20u));
            const u32 lut = dw_r32(G + 88) + (!(f1 & 0x00080000u) && dw_r32(p1 + 4) ? 0x804u : 4u);
            const u32 alpha = (fc & 0x02200000u) == 0x02200000u ? 0u : ram[(lut + 3u) & (RAM_SIZE - 1u)];
            b[0] = (c->sr & ~SR_T) | (nc.n == 3u);
            b[1] = 0x20000000u;
            b[2] = 0xF0000000u;
            b[3] = 0x8C8FFEC0u + 120u + 40u * nc.n;
            b[4] = nc.last ? alpha : nc.b4;
            b[5] = alpha;
            b[6] = nc.n;
            b[7] = 0;
            c->mach = 0;
            if (nc.set == last) c->macl = 0;
        }
    }
    g_unseen_left++;
    return 1;
}
#undef UN_FLAGS
#endif

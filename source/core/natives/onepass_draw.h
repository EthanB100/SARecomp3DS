#pragma once
/* The model draw's own steps in one pass (game_native2.h g_onepass; docs/design/natives.md, "One pass"): what the game's code
 * does between the draw's stages, as plain C on the words themselves. game_native2.c includes this after its macros; its own
 * forms (g2_mesh_steps, g2_model_steps) stay the way out for every call the tests here do not cover, and go on from the
 * state this leaves.
 *
 *   ms_run    0x8C0376D0, the loop over a model's mesh sets (g2_mesh)
 *   md_run    0x8C03700C, 0x8C037098 and 0x8C037108, a model: the cull, then what surrounds the draw's stages (g2_model)
 *
 * Kept: every word written that the game can read later, every register, T, the instruction and store counts, the idle
 * detector's state. The words the game stores and overwrites itself before anything reads them are stored once, with their
 * last value. The order of loads and stores is free because the tests keep what is read apart from what is written:
 *
 *   the draw's own words     DW_TEX, DW_POLY, DW_GBR below: fixed addresses, no watched code line under them
 *   the model's data         (the model, its sets and materials, the texture list) in main RAM at 0x10000-0x66FFFF or
 *                            0x900000-0xFEFFFF (DW_DATA): apart from all of the draw's words, the stack and the next two
 *   the textures' records    0x680000-0x79FFFF (the game keeps them at 0x8C76....), read only
 *   the vertices drawn       0x7A0000-0x86FFFF (0x8C7AC820)
 *   the stack word           below 0x10000
 *
 * The strip routines and the other stages leave gbr as it is.
 *
 * OP_PLANT(k): planted fault k of the forged test (tests/onepass_draw_check.c, which lists them); 0 elsewhere. OP_SEEN(name):
 * that test's count of the ways taken; nothing elsewhere. */
#include "core/natives/onepass.h"
#include "core/hw/dc_hw.h"          /* g_p4: QACR0/1 */
#include "core/natives/offscreen.h"
#include "core/video/ta.h"          /* g_ta_640 */

#define DW_TEX  0x6733C0u   /* the pointer to the texture list's pointer; +12 the texture the polygon parameter has */
#define DW_POLY 0x890040u   /* +4 .. +19 the polygon parameter (0x8C890044); +20, +24 where the opaque and the translucent
                             * list go on (0x8C890054, 58); +40 the high bits of the one in use, +44 which one (0x8C890068, 6C) */
#define DW_GBR  0x8FFE00u   /* gbr's words */

#ifndef OP_SEEN
#define OP_SEEN(name) ((void)0)
#endif

/* a host pointer the compiler sees as a base register, not as a constant of its own for every word */
#define DW_BASE(off) __extension__({ u8 *dw_b_ = g_ram_arr + (off); __asm__("" : "+r"(dw_b_)); dw_b_; })
/* a guest word at any alignment, as mem_read32 reads it (the 3DS: one ldr) */
static inline u32 dw_r32(const u8 *p) { u32 v; memcpy(&v, p, 4); return v; }
static inline u32 dw_r16(const u8 *p) { u16 v; memcpy(&v, p, 2); return v; }
static inline void dw_w32(u8 *p, u32 v) { memcpy(p, &v, 4); }

/* Addresses in the mirrors of main RAM the game uses (0x0C and 0x8C), as offsets from 0x0C900000: DW_BASE(DW_D) + the offset is
 * the host's pointer. DW_DATA: an object of at most 64 KB there is the model's data. DW_REC, DW_VERT: a texture's record, the
 * vertices drawn. */
#define DW_D 0x900000u
static inline u32 dw_at(u32 a) { return (a & 0x7FFFFFFFu) - 0x0C900000u; }
#define DW_DATA(x) (LIKELY((x) < 0x6F0000u) || (x) + 0x8F0000u < 0x650000u)
#define DW_REC(x) ((x) + 0x280000u < 0x110000u)
#define DW_VERT(x) ((x) + 0x160000u < 0xD0000u)

/* no watched code line under the draw's own words (DW_GBR: the lines of gbr + 0 .. 127) */
static inline int dw_own_words(void) {
    const u8 *const l = g_code_line;
    u32 a, b;
    if (OP_PLANT(5)) return 1;
    memcpy(&a, l + (DW_GBR >> 5), 4);
    b = dw_r16(l + (DW_POLY >> 5));
    return !(a | b | l[DW_TEX >> 5]);
}

/* ==== 0x8C0376D0: a model's mesh sets ==========================================================================
 *
 * r2 -> the set (24 bytes: +0 type and material number), r3 the materials (20 bytes each), r7 the sets to go, r4 the model.
 * A set, in the game's order: the material's flags with the global masks applied (gbr + 0x1C ..), kept at gbr + 44; the
 * polygon parameter's third word; for a textured set the texture's record, looked up through the texture list, and, when it
 * is another texture than the last, its two words; for a translucent one the vertices' alpha (ms_fade); the offset-colour
 * table at gbr + 56; the blend bits of the parameter's words; the parameter written to the store queue as a polygon header and
 * sent; the call of the strip routine for the set's kind; the list's pointer stored back.
 *
 * MsLeg, by the flags' bits 20 (translucent; the index's bit 0), 21 (textured; 1) and 25 (2): what the blend constant puts
 * into the control word and the texture word, and the instructions and stores from the loop's head to the strip call
 * (r13 = 0, no mask, the same texture, without ms_fade's). */
#define MS_SHADE  0x00000002u   /* the control word: Gouraud shading, */
#define MS_TEXOFS 0x0000000Cu   /* with a texture and an offset colour, */
#define MS_TRANS  0x02000000u   /* the translucent list */
#define MS_NO_TA  0x00080000u   /* the texture word: ignore the texture's alpha, */
#define MS_VTXA   0x00100000u   /* use the vertices', */
#define MS_MODA   0x000000C0u   /* the texture modulates the alpha too */
typedef struct { u32 k44, k4c, cost, stores; } MsLeg;
static const MsLeg k_ms_leg[8] = {
    {MS_SHADE, MS_NO_TA, 109, 13},
    {MS_SHADE | MS_TRANS, MS_VTXA, 108, 13},
    {MS_SHADE | MS_TEXOFS, MS_NO_TA | MS_MODA, 136, 14},
    {MS_SHADE | MS_TEXOFS | MS_TRANS, MS_VTXA | MS_MODA, 135, 14},
    {MS_SHADE, MS_NO_TA, 109, 13},                                      /* with bit 25 */
    {MS_SHADE | MS_TRANS, MS_VTXA, 108, 13},
    {MS_SHADE | MS_TEXOFS, MS_NO_TA, 138, 14},
    {MS_SHADE | MS_TEXOFS | MS_TRANS, MS_VTXA | MS_MODA, 137, 14},
};
/* a slice below this goes the way of the steps: more than a set and the end of the one before it (ms_fade's apart) */
#define MS_MOST (OP_PLANT(23) ? -0x7FFFFFFF : 256)

/* 0x8C037872: the alpha of the vertices drawn, from the material's (m: its host address) and the global offset at 0x8C88F5A8,
 * unless the first vertex has it already; a byte a vertex, or with bit 25 of the flags the whole colour word. Only for a
 * negative mode at gbr + 40 (the one the game draws with). Returns its instructions, or 0: declined, nothing written. */
static __attribute__((noinline)) u32 ms_fade(Sh4 *c, const u8 *m, u32 fl) {
    u8 *const D = DW_BASE(DW_D), *const ram = g_ram_arr;
    const u8 *const G = D - (DW_D - DW_GBR);
    const u32 mo = dw_at(c->r[4]), vo = dw_at(dw_r32(G + 60));
    if ((s32)dw_r32(G + 40) >= 0 || !DW_DATA(mo) || !DW_VERT(vo)) return 0;
    const u32 nv = dw_r32(D + (s32)mo + 8);
    const u32 k = (s32)(nv - 4u) <= 0 ? 1u : (nv + 3u) >> 2;    /* passes of four vertices */
    if (k > 0x400u || (!ram_unwatched_w((vo + DW_D) >> 5, 2u * k + (OP_PLANT(26) ? 0u : 1u)) && !OP_PLANT(7)) ||
        NOFIT(c->slice_left < MS_MOST + 47 + 11 * (s32)k)) return 0;
    u32 n = 41;
    f32 a = FCANON((f32)(s32)m[3] * u2f(dw_r32(ram + 0x038F10u)));
    a = FCANON(a + u2f(dw_r32(ram + 0x88F5A8u)));
    if (a > 1.0f) { a = 1.0f; n++; }
    if (!(a > 0.0f)) { a = 0.0f; n++; }
    const f32 full = u2f(dw_r32(ram + 0x038F1Cu));
    a = FCANON(a * full);
    u32 v = ftrc_val((f64)a);
    c->fpul = v;
    c->fr[0] = f2u(a);
    c->fr[1] = f2u(full);
    u8 *p = D + (s32)vo + 12;
    int same;
    if (fl & 0x02000000u) {
        n += 4;
        v = v << 24 | 0x00FFFFFFu;
        same = v == dw_r32(p);
        if (!same)
            for (u32 i = k; i; i--, p += 64) { dw_w32(p, v); dw_w32(p + 16, v); dw_w32(p + 32, v); dw_w32(p + 48, v); }
    } else {
        same = v == (OP_PLANT(6) ? p[3] : g2_sext8(p[3]));      /* the byte read is sign-extended: never the same from 0x80 up */
        if (!same)
            for (u32 i = k; i; i--, p += 64) p[3] = p[19] = p[35] = p[51] = (u8)v;
    }
    SETT(same);
    if (same) { OP_SEEN("fade: the alpha is there"); return n; }
    OP_SEEN("fade: written");
    c->mem_stores += 4u * k;
    return n + 11u * k;
}

/* The set at the store of its header that has to stop the block (an interrupt, watched code): right after the pref, the
 * header writer's last three instructions and all after them to do. */
static __attribute__((noinline, cold)) void ms_stopped(Sh4 *c, unsigned leg, u32 a) {
    OP_SEEN("set: stopped at its header");
    static const u32 k_at[4][2] = {{0x8C037460u + 2u * 33u, 0x8C0377C8u}, {0x8C0374D4u + 2u * 29u, 0x8C0377AEu},
                                   {0x8C037538u + 2u * 35u, 0x8C03778Au}, {0x8C0375B0u + 2u * 31u, 0x8C037756u}};
    const u32 *const q = g_sq + (a >> 2 & 8u);
    const u32 todo = ((leg & 3u) ? 23u : 21u) + (c->r[13] ? 2u : 0u);
    c->r[0] = q[0];
    c->r[8] = a;
    c->r[9] = leg & 1u ? q[2] : 0x20080000u;
    if (leg & 2u) SETT(!(leg & 4u) || OP_PLANT(9));
    else if (!(leg & 1u)) SETT(1);                              /* an untextured translucent set: as ms_fade left it */
    c->pc = k_at[leg & 3u][0];
    c->pr = k_at[leg & 3u][1];
    if (!OP_PLANT(8)) c->mem_stores--;
    c->slice_left += (s32)todo;
    NATIVE_INSNS(c, 0u - todo);
    G2_STAT(G2_MESH, 0u - (u64)todo);
}

/* Runs the loop from c->pc: its entry, its head or where a strip routine returns. Returns 1 when it left with the state of an
 * exit published (the end of the loop, a strip routine to run next, a store that has to stop the block), 0 when the
 * steps go on from c->pc (nothing changed, or the state of a loop head published). (c is not restrict: a header sent to
 * main RAM counts its eight stores in g_cpu.) With the draw glue: g_dg_ret is 1 while this runs (ms_enter). */
static __attribute__((noinline)) int ms_run(Sh4 *c) {
    u32 *const r = c->r;
    u8 *const P = DW_BASE(DW_POLY), *const D = DW_BASE(DW_D), *const G = D - (DW_D - DW_GBR);
    const u32 gen = c->code_gen;
    u32 cost;               /* instructions done and not yet charged */
    if (UNLIKELY(c->gbr != 0x8C000000u + DW_GBR || !dw_own_words() || NOFIT(c->slice_left < MS_MOST))) return 0;
    if (UNLIKELY(c->irq_dirty) && !OP_PLANT(28)) return 0;     /* pending already: the steps leave at their first store */
#if DG_G2
    /* the strip routines' stages that may run (drawglue.h dg_may; the rest of its conditions hold at each call) */
    const u32 ready = g_drawglue && g_dg_gen == gen ? g_dg_ok : 0u;
#endif
    {
        const u32 pc = c->pc;
        if (LIKELY(pc == 0x8C0376D0u)) {
            /* sts.l pr,@-r15 ; r2, r3, r7 from the model */
            const u32 so = (r[15] - 4u) & 0x7FFFFFFFu, mo = dw_at(r[4]);
            if (UNLIKELY(so - 0x0C000000u >= 0xFFFCu || (g_code_line[(so - 0x0C000000u) >> 5] && !OP_PLANT(25)) || !DW_DATA(mo)))
                return 0;
            dw_w32(g_ram_arr + (so - 0x0C000000u), c->pr);
            c->mem_stores++;
            r[15] -= 4;
            const u8 *const mp = D + (s32)mo;
            r[2] = dw_r32(mp + 12);
            r[3] = dw_r32(mp + 16);
            r[0] = r[7] = g2_sext16((u16)dw_r16(mp + 20));
            cost = 5;
            OP_SEEN("sets: entered");
        } else if (pc == 0x8C0376DAu) {
            OP_SEEN("sets: from the loop's head");
            cost = 0;
        } else if (pc == 0x8C0377FAu || pc == 0x8C037816u || pc == 0x8C037836u) {
            cost = 2;
            goto back;
        } else if (pc == 0x8C037852u) {
            cost = 1;
            goto back;
        } else {
            return 0;
        }
    }
    for (;;) {
        /* 0x8C0376DA: a set. A set that declines below leaves r5 and macl of its own: the steps begin with them. */
        const u32 so = dw_at(r[2]);
        if (UNLIKELY(!DW_DATA(so))) goto steps;
        const u8 *const sp = D + (s32)so;
        const u32 m20 = (dw_r16(sp) & 0x3FFFu) * 20u, m = r[3] + m20, mo = dw_at(m);
        c->macl = m20;
        r[5] = m;
        if (UNLIKELY(!DW_DATA(mo))) goto steps;
        const u8 *const mp = D + (s32)mo;
        u32 fl = dw_r32(mp + 16), n = 0;
        const u32 mask = dw_r32(G + 0x1C);
        if (mask) { fl = (fl & dw_r32(G + 0x20)) | dw_r32(G + 0x24); n = 4; }
        const u8 *tp = D;
        if (LIKELY(fl & 0x00200000u)) {
            const u32 po = dw_at(dw_r32(g_ram_arr + DW_TEX));
            if (UNLIKELY(!DW_DATA(po))) goto steps;
            const u32 eo = dw_at(dw_r32(D + (s32)po) + 12u * (dw_r32(mp + 12) & 0x3FFFFFFFu) + 8u);
            if (UNLIKELY(!DW_DATA(eo))) goto steps;
            const u32 to = dw_at(dw_r32(D + (s32)eo));
            if (UNLIKELY(!DW_REC(to))) goto steps;
            tp += (s32)to;
        }
        const unsigned leg = (fl >> 20 & 3u) | (fl >> 23 & 4u);
        const u32 at = dw_r32(P + 20 + 4u * (leg & 1u));        /* where the list goes on: translucent sets the second list */
        if (UNLIKELY(at & 31u)) goto steps;
        if (UNLIKELY(leg & 1u)) {
            const u32 k = ms_fade(c, mp, fl);
            if (UNLIKELY(!k)) { OP_SEEN("fade: declined"); goto steps; }
            n += k;
        }
        /* nothing below declines */
        OP_SEEN(leg & 1 ? leg & 2 ? "set: translucent, textured" : "set: translucent" : leg & 2 ? "set: textured" : "set: plain");
        const u32 kind = OP_PLANT(4) ? dw_r16(sp) : 0;
        DNX(DN(DN_MS_SET);)
        const MsLeg *const L = &k_ms_leg[leg];
        const u32 k44 = L->k44, k4c = L->k4c;
        u32 stores = L->stores;
        cost += L->cost + n;
        r[1] = 0x8C890044u;
        if (!OP_PLANT(3)) r[10] = k44;
        r[11] = k4c;
        dw_w32(G + 44, fl);
        u32 *const q = g_sq + (at >> 2 & 8u);                   /* the store queue the header goes through */
        u32 w4c = dw_r32(P + 12), tab = dw_r32(G + 64);
        if (LIKELY(leg & 2u)) {
            u8 *const X = DW_BASE(DW_TEX);
            const u32 tx = dw_r32(tp);
            c->fr[0] = 0x3F800000u;
            if (LIKELY(tx != dw_r32(X + 12))) {
                OP_SEEN("set: another texture");
                dw_w32(X + 12, tx);
                if (!OP_PLANT(12)) w4c = (w4c & ~63u) | (dw_r32(tp + 8) & 63u);
                dw_w32(P + 16, dw_r32(tp + 12));
                cost += OP_PLANT(2) ? 10 : 11;
                stores += OP_PLANT(1) ? 2 : 3;
            }
            if (leg & 4u) tab = 0x8C03CF60u;
            q[3] = dw_r32(P + 16);
        } else if (!(leg & 1u)) {
            r[12] = 0x8C890054u;
        }
        dw_w32(G + 56, tab);
        w4c = (w4c & 0x03E0003Fu) | (fl & 0xFC07FF00u) | k4c;
        const u32 w44 = (dw_r32(P + 4) & 0xFDFFFF00u) | k44, w48 = dw_r32(P + 8);
        dw_w32(P + 4, w44);
        dw_w32(P + 12, w4c);
        if (!(leg & 1u)) w4c = (w4c & 0x03EFFFFFu) | 0x20080000u;
        q[0] = w44;
        q[1] = w48;
        q[2] = w4c;
        /* the header: 0x8C037460, 74D4, 7538, 75B0 */
        dw_w32(P + 40, at & 0xFC000000u);
        dw_w32(P + 44, 0x8C890054u + 4u * (leg & 1u));
        g_p4[0][14] = g_p4[0][15] = at >> 24 & 0x1Cu;           /* QACR0, QACR1 */
        if (OP_PLANT(13)) g_p4[0][15] ^= 4u;
        const u32 clip = r[13], a = (at & 0x03FFFFFFu) | 0xE0000000u;
        if (clip) cost += 2;
        c->mem_stores += stores;
        c->slice_left -= (s32)cost;
        NATIVE_INSNS(c, cost);
        G2_STAT(G2_MESH, cost);
        g2_sq_flush(a);
        if (STOP_NOW()) { ms_stopped(c, leg, a); return 1; }
        /* 0x8C0377C8: the strip routine for the set's kind. The header may have gone to main RAM: the set and the material
         * are read again, as the game does. */
        const u32 raw = dw_r32(mp + 16);
        const u32 w = dw_r32(g_ram_arr + 0x037980u + (((OP_PLANT(4) ? kind : dw_r16(sp)) & 0xC000u) >> 12));
        dw_w32(G + 84, w);
        r[0] = w; r[6] = raw; r[8] = 0x00200000u; r[14] = a + 32u;
        if (UNLIKELY(!(raw & 0x00200000u))) {
            OP_SEEN("set: to an untextured strip routine");
            SETT(1);
            c->pc = r[9] = clip ? 0x8C038668u : 0x8C037C3Cu;
            c->pr = clip ? 0x8C037852u : 0x8C037816u;
            return 1;
        }
        SETT(0);
        const u32 ret = clip ? 0x8C037836u : 0x8C0377FAu;
        c->pc = r[9] = clip ? 0x8C037CCCu : 0x8C037990u;
        c->pr = ret;
#if DG_G2
        /* as a stage of the fused draw (drawglue.h) */
        const unsigned k = clip ? DG_CW : DG_TX;
        if (UNLIKELY(TEST_EXIT() || (!(ready >> k & 1u) && !dg_may(c, k)))) {
            OP_SEEN("set: its stage not ready");
            DG_ST(k, 1);
            return 1;
        }
        DG_ST(k, 0);
        WH_SET(c, g_dg_wh[k]);
        if (clip) nj_clip_walk(c);
        else nj_tex_strips(c);
        if (UNLIKELY(!dg_back(c, ret, gen) || (c->fpscr & (FPSCR_PR | FPSCR_SZ)))) {
            OP_SEEN("set: its stage left elsewhere");
            DG_ST(k, 3);
            return 1;
        }
        DG_ST(k, 2);
        WH_SET(c, WH_F_G2_MESH);
        cost = 2;
#else
        return 1;
#endif
    back: {
        /* 0x8C037854: where the strip routine stopped goes back into the list's pointer; the next set */
        const u32 which = dw_r32(P + 44), li = which - 0x8C890054u, hi = dw_r32(P + 40), end = r[0];
        if (UNLIKELY((li & ~4u) || NOFIT(c->slice_left < MS_MOST))) return 0;
        const u32 w0 = (end & 0x03FFFFFFu) | hi, togo = r[7] - 1u;
        dw_w32(P + 20 + (OP_PLANT(11) ? li ^ 4u : li), w0);
        r[2] += 24;
        r[7] = togo;
        r[14] = end;
        const u32 ms = c->mem_stores + 1u;
        c->mem_stores = ms;
        if (!togo) {
            OP_SEEN("sets: the end");
            const u32 st = r[15];
            r[0] = w0; r[1] = which; r[8] = hi;
            SETT(1);
            c->pc = c->pr = mem_read32(st);
            r[15] = st + 4u;
            cost += 17;
            c->slice_left -= (s32)cost;
            NATIVE_INSNS(c, cost);
            G2_STAT(G2_MESH, cost);
            return 1;
        }
        cost += 16;
        /* the loop's backward branch: the stores before it reset the idle detector */
        c->idle_target = 0x8C0376DAu;
        c->idle_stores = ms - (OP_PLANT(10) ? 1u : 0u);
        c->idle_valid = 0;
        c->idle_passes = 0;
        }
    }
steps: /* a set declined: the state of the loop's head; after a set (c->pc a return address) also what that set's end left */
    OP_SEEN(c->pc != 0x8C0376D0u && c->pc != 0x8C0376DAu ? "sets: a later one declined" : "sets: the first declined");
    if (c->pc != 0x8C0376D0u && c->pc != 0x8C0376DAu) {
        const u32 which = dw_r32(P + 44);
        r[1] = which;
        r[8] = dw_r32(P + 40);
        r[0] = dw_r32(P + 20 + (which - 0x8C890054u));
        SETT(0);
    }
    c->pc = 0x8C0376DAu;
    c->slice_left -= (s32)cost;
    NATIVE_INSNS(c, cost);
    G2_STAT(G2_MESH, cost);
    return 0;
}

/* ms_run, called from the dispatcher or as a stage: 1 when its state is an exit's (for g2_mesh to leave with). */
static inline int ms_enter(Sh4 *c) {
#if DG_G2
    const u8 o = g_dg_ret;
    g_dg_ret = 1;                       /* the strip routines below are stages: they come back here */
    const int k = ms_run(c);
    g_dg_ret = o;
    return k;
#else
    return ms_run(c);
#endif
}

/* ==== 0x8C03700C, 0x8C037098, 0x8C037108: a model ==================================================================
 *
 * r4 -> the model: +8 the number of its vertices, +12 its sets, +16 its materials, +20 the number of sets, +24 the centre
 * and +36 the radius of the sphere around it. The entries differ in what they do around the same draw:
 *
 *   0x8C03700C (0)   nothing while the word at 0x8C754E08 is set; the cull; the draw with Kamui's context loaded and stored back
 *   0x8C037098 (1)   the same without the context
 *   0x8C037108 (2)   no such word, no cull
 *
 * The cull (0x8C03718C): the centre through XMTRX, then five comparisons that throw the model away and one more; a model seen
 * leaves its words at gbr + 28 .. 52. The last comparison takes the horizontal scale and bound, not the vertical ones: the
 * game's own slip, kept. The draw: r8-r14, fr12-fr15 and pr saved below 0x8C8FFE8C, the transform, the lights (not without
 * vertices), the sets (ms_run), everything back. */
/* a slice below this goes the way of the steps: more than between two stages */
#define MD_MOST (OP_PLANT(24) ? -0x7FFFFFFF : 256)
typedef struct { u32 tr, lt, mesh, need; } MdWay;       /* where the stages return; those that must be ready (drawglue.h) */
#if DG_G2
#define MD_NEED (1u << DG_TR | 1u << DG_LT | 1u << DG_MESH)
#define MD_NEED_A (MD_NEED | 1u << DG_KS | 1u << DG_KR)
#else
#define MD_NEED 0u
#define MD_NEED_A 0u
#endif
static const MdWay k_md_way[3] = {
    {0x8C037048u, 0x8C037052u, 0x8C037060u, MD_NEED_A},
    {0x8C0370D4u, 0x8C0370DEu, 0x8C0370E2u, MD_NEED},
    {0x8C037126u, 0x8C03715Au, 0x8C03715Eu, MD_NEED},
};

#define DW_CHARGE(n) do { const u32 n_ = (n); c->slice_left -= (s32)n_; NATIVE_INSNS(c, n_); G2_STAT(G2_MODEL, n_); } while (0)

static void g2_mesh_steps(Sh4 *restrict c);

#if DG_G2
/* Stage k as a call: it must come back to `ret` with nothing pending, as dg_run asks; else the state it published is an
 * exit's. Then the slice must hold what follows, else the steps go on from `ret`. */
#define MD_STAGE(k, fn, ret) do { \
    DG_ST(k, 0); \
    WH_SET(c, g_dg_wh[k]); \
    fn(c); \
    if (UNLIKELY(!dg_back(c, (ret), gen) || ((c->fpscr & (FPSCR_PR | FPSCR_SZ)) && !OP_PLANT(21)))) { \
        OP_SEEN("model: a stage left elsewhere"); \
        DG_ST(k, 3); \
        goto left; \
    } \
    DG_ST(k, 2); \
    WH_SET(c, WH_F_G2_MODEL); \
    if (UNLIKELY(NOFIT(c->slice_left < MD_MOST))) goto steps; \
} while (0)
#else
#define MD_STAGE(k, fn, ret) goto left
#endif

/* The sets, as a stage of md_draw. */
static inline void md_sets(Sh4 *c) {
#if DG_G2
    DNX(DN(DN_MS_RUN);)
    if (UNLIKELY(!ONEPASS_ON(ONEPASS_SETS)) || UNLIKELY(!ms_run(c))) g2_mesh_steps(c);
#else
    (void)c;
#endif
}

/* The first set's material: its number * 20 and its place (dw_at); an odd one means "declined". */
static inline u32 md_mat(const u8 *mp, const u8 *D, u32 *m20) {
    const u32 so = dw_at(dw_r32(mp + 12));
    if (UNLIKELY(!DW_DATA(so))) return 1;
    *m20 = (dw_r16(D + (s32)so) & 0x3FFFu) * 20u;
    const u32 ao = dw_at(dw_r32(mp + 16) + *m20);
    return LIKELY(DW_DATA(ao)) ? ao : 1u;
}
/* That material's address into gbr + 52, its flags with the global masks into gbr + 44; the registers as the game leaves
 * them. Returns the four instructions that the masks take, or 0. */
static inline u32 md_first(Sh4 *c, const u8 *mp, u8 *D, u32 ao, u32 m20) {
    u32 *const r = c->r;
    u8 *const G = D - (DW_D - DW_GBR);
    const u32 mask = dw_r32(G + 0x1C), mats = dw_r32(mp + 16), m = mats + m20;
    u32 fl = dw_r32(D + (s32)ao + 16), n = 0;
    r[2] = dw_r32(mp + 12);
    r[3] = mats;
    r[1] = 0x8C8FFE20u;
    r[6] = mask;
    if (mask) {
        const u32 or_ = dw_r32(G + 0x24);
        fl = (fl & dw_r32(G + 0x20)) | or_;
        r[1] = OP_PLANT(19) ? 0x8C8FFE24u : 0x8C8FFE28u;
        r[6] = or_;
        n = 4;
    }
    c->macl = m20;
    r[5] = m;
    r[0] = fl;
    dw_w32(G + 52, m);
    dw_w32(G + 44, fl);
    return n;
}

#include "core/natives/unseen.h"    /* md_unseen: such a model is left at once */

#if DG_G2
/* The model of nv points that the transform has just left at v, its first one beyond the edges m: does all of it lie outside
 * the picture (offscreen.h)? The strip routines of its sets ask g_nj_out. (r13: its points that are not in front of the near
 * plane.) Returns 1 for a model that may be left at once (unseen.h), 2 for one with points behind the near plane: the switch
 * is on, and it lies outside with the wide sides too, whatever g_off_wide says, so that a recording's instruction count does
 * not hang on the 3D settings. */
static __attribute__((noinline)) int md_outside(const Sh4 *c, const u8 *v, u32 nv, u32 m) {
    const OffU32 *const p = (const OffU32 *)v;
    const int wide = g_off_wide && !OP_PLANT(32);
    int leave = 0;
    if (nv > 0x1000u || (!g_ta_640 && !OP_PLANT(31))) return 0;
    if (LIKELY(!c->r[13]) || OP_PLANT(30)) {
        if (!(g_offscreen & NJO_CLEAR)) return 0;
        leave = g_unseen_on && off_clear(p, nv, m, 1, &g_nj_out.zlo, &g_nj_out.zhi);
        if (!leave && ((g_unseen_on && wide) || !off_clear(p, nv, m, wide, &g_nj_out.zlo, &g_nj_out.zhi))) return 0;
        UN_SEEN(leave ? "asked: clear" : "asked: clear, outside the narrow sides alone");
        OP_SEEN("model: outside, clear of the near plane");
    } else {
        if (!(g_offscreen & NJO_NEAR)) return 0;
        leave = g_unseen_on && off_near(p, nv, 1, &g_nj_out.zlo, &g_nj_out.zhi) ? 2 : 0;
        if (!leave && ((g_unseen_on && wide) || !off_near(p, nv, wide, &g_nj_out.zlo, &g_nj_out.zhi))) return 0;
        UN_SEEN(leave ? "asked: near" : "asked: near, outside the narrow sides alone");
        OP_SEEN("model: outside, at the near plane");
    }
    g_nj_out.on = 1;
    g_nj_out.models++;
    return leave;
}
#endif

/* A model from its register save on (at 0; n: the instructions before it, not yet charged), or from where a stage returned
 * (at 1 the transform, 2 the lights, 3 the context loaded, 4 the sets, 5 the context stored). Returns 1 with the
 * state of an exit published, 0 when the steps go on from c->pc. */
static __attribute__((noinline)) int md_draw(Sh4 *c, unsigned e, unsigned at, u32 n) {
    u32 *const r = c->r;
    u8 *const D = DW_BASE(DW_D), *const G = D - (DW_D - DW_GBR);
    const MdWay *const w = &k_md_way[e];
    const u32 gen = c->code_gen;
    int k = 1;
#if DG_G2
    const u8 stage0 = g_dg_ret;
    g_dg_ret = 1;
#endif
    (void)gen;
    switch (at) {
    case 0: break;
    case 1: goto back_tr;
    case 2: goto back_lt;
    case 3: goto back_ks;
    case 4: goto back_mesh;
    default: goto back_kr;
    }
    OP_SEEN(e == 2 ? "model: drawn, entry 2" : e ? "model: drawn, entry 1" : "model: drawn, entry 0");
    memcpy(G + 0x5C, &r[8], OP_PLANT(14) ? 24 : 28);
    memcpy(G + 0x78, &c->fr[12], 16);
    dw_w32(G + 0x88, c->pr);
    r[0] = 0x8C8FFE5Cu;
    r[13] = 0;
    c->mem_stores += 12;
    c->pr = w->tr;
    c->pc = 0x8C037294u;
    DW_CHARGE(n + 15);
    MD_STAGE(DG_TR, nj_transform, w->tr);
back_tr: {
        const u32 mo = dw_at(r[4]);
        if (UNLIKELY(!DW_DATA(mo))) goto steps;
        const u8 *const mp = D + (s32)mo;
        const u32 nv = dw_r32(mp + 8);
        if (UNLIKELY((s32)r[13] >= (s32)nv)) {
            OP_SEEN("model: no vertices");
            SETT(1);
            n = OP_PLANT(16) ? 2 : 3;
            goto back;
        }
#if DG_G2
        if (g_offscreen) {
            const u32 vo = dw_at(dw_r32(G + 60));
            if (LIKELY(DW_VERT(vo) && !(vo & 3u))) {
                const u32 m = off_code((const OffU32 *)(D + (s32)vo));
                const int out = UNLIKELY(m) ? md_outside(c, D + (s32)vo, nv, m) : 0;
                if (UNLIKELY(out) && md_unseen(c, e, mp, out > 1)) { n = 3; goto back; }
            }
        }
#endif
        n = 5;
        if (e == 2) {
            u32 m20 = 0;
            const u32 ao = md_mat(mp, D, &m20);
            if (UNLIKELY(ao & 1u)) goto steps;
            const u32 f = md_first(c, mp, D, ao, m20);
            SETT(!f);
            c->mem_stores += 2;
            n = 22 + f;
        } else {
            r[0] = nv;
            SETT(0);
        }
    }
    c->pr = w->lt;
    c->pc = 0x8C037350u;
    DW_CHARGE(n);
    MD_STAGE(DG_LT, nj_light, w->lt);
back_lt:
    n = 2;
    if (e == 0) {
        r[14] = r[4];
        r[0] = 0x8C605CECu;
        c->pr = 0x8C03705Au;
        c->pc = 0x8C605CECu;
        DW_CHARGE(4);
        MD_STAGE(DG_KS, g2_kctx, 0x8C03705Au);
back_ks:
        r[4] = r[14];
        n = 3;
    }
    c->pr = w->mesh;
    c->pc = 0x8C0376D0u;
    DW_CHARGE(n);
    MD_STAGE(DG_MESH, md_sets, w->mesh);
back_mesh:
    if (e == 0) {
        /* 0x8C036FFC, then the context */
        u8 *const P = g_ram_arr + DW_POLY;
        dw_w32(P + 12, dw_r32(P + 12) | 0xC0u);
        c->mem_stores++;
        r[1] = 0x8C890044u;
        r[0] = 0x8C605D4Au;
        c->pr = 0x8C03706Au;
        c->pc = 0x8C605D4Au;
        DW_CHARGE(10);
        MD_STAGE(DG_KR, g2_kctx, 0x8C03706Au);
    }
back_kr:
    n = 0;
back: /* everything back; entry 1 goes on to 0x8C036FFC */
    memcpy(&r[8], G + 0x5C, 28);
    memcpy(&c->fr[12], G + 0x78, 16);
    c->pc = c->pr = dw_r32(G + 0x88);
    r[0] = 0x8C8FFE8Cu;
    if (e == 1) {
        u8 *const P = g_ram_arr + DW_POLY;
        const u32 v = dw_r32(P + 12) | 0xC0u, ms = c->mem_stores;
        c->idle_target = OP_PLANT(20) ? 0x8C0376DAu : 0x8C036FFCu;      /* by a backward branch, after stores */
        c->idle_stores = ms;
        c->idle_valid = 0;
        c->idle_passes = 0;
        c->mem_stores = ms + 1u;
        dw_w32(P + 12, v);
        r[1] = 0x8C890044u;
        r[0] = v;
        n += 5;
    }
    DW_CHARGE(n + 15);
    OP_SEEN("model: the end");
left:
#if DG_G2
    g_dg_ret = stage0;
    if (!OP_PLANT(29)) g_nj_out.on = 0;
#endif
    return k;
steps:
    OP_SEEN("model: the steps go on after a stage");
    k = 0;
    goto left;
}

#include "core/natives/smallmodel.h"    /* sm_run: a small see-through model in one piece */
#if DG_G2 && !defined(__3DS__)
#include "platform/host/smallcheck.h"   /* SA_SMALL_CHECK: both ways, one beside the other */
#define SM_RUN(c, e, n) (ONEPASS_ON(ONEPASS_SMALL) && (g_smc_on ? smc_run((c), (e), (n)) : sm_run((c), (e), (n))))
#elif DG_G2
#define SM_RUN(c, e, n) (ONEPASS_ON(ONEPASS_SMALL) && sm_run((c), (e), (n)))
#else
#define SM_RUN(c, e, n) 0
#endif

#if DG_G2 && !defined(__3DS__)
#include "platform/host/unseencheck.h"  /* SA_UNSEEN_CHECK: a model outside left at once beside the whole draw */
#define MD_DRAW(c, e, n) (UNLIKELY(g_unc_on) ? unc_run((c), (e), (n)) : md_draw((c), (e), 0, (n)))
#else
#define MD_DRAW(c, e, n) md_draw((c), (e), 0, (n))
#endif

/* The draw's own words, its stages: all that md_draw needs before anything is written. */
static inline int md_ready(const Sh4 *c, u32 need) {
#if DG_G2
    if (UNLIKELY(!g_drawglue || g_dg_gen != c->code_gen || (g_dg_ok & need) != need)) return 0;
#endif
    (void)need;
    return (!c->irq_dirty || OP_PLANT(27)) && (!g_code_line[(DW_GBR + 0x80u) >> 5] || OP_PLANT(22)) && dw_own_words();
}

/* From one of the three entries, or from where a stage returned. 1: left with the state of an exit; 0: the steps, from c->pc. */
static __attribute__((noinline)) int md_run(Sh4 *c) {
    u32 *const r = c->r;
    const u32 pc = c->pc;
    if (UNLIKELY(c->gbr != 0x8C000000u + DW_GBR || NOFIT(c->slice_left < MD_MOST))) return 0;
    unsigned e = pc == 0x8C037098u;
    if (pc != 0x8C03700Cu && !e) {
        if (pc == 0x8C037108u) return LIKELY(md_ready(c, MD_NEED)) ? SM_RUN(c, 2, 0) || MD_DRAW(c, 2, 0) : 0;
#ifdef G2_SELFTEST
        /* where a stage returned: the self-test's builds leave at every stage (no draw glue there), so what follows them is
         * checked against the interpreter too; elsewhere the few models that come back this way go on with the steps */
        if (pc == 0x8C03705Au || pc == 0x8C03706Au)
            return md_ready(c, MD_NEED_A) ? md_draw(c, 0, pc == 0x8C03705Au ? 3 : 5, 0) : 0;
        for (e = 0; e < 3; e++) {
            const MdWay *const w = &k_md_way[e];
            const unsigned at = pc == w->tr ? 1u : pc == w->lt ? 2u : pc == w->mesh ? 4u : 0u;
            if (at) return md_ready(c, w->need) ? md_draw(c, e, at, 0) : 0;
        }
#endif
        return 0;
    }
    u8 *const D = DW_BASE(DW_D);
    const u8 *const K = DW_BASE(0x88F530);              /* the cull's bounds */
    u8 *const G = D - (DW_D - DW_GBR);
    const u32 mo = dw_at(r[4]);
    if (UNLIKELY(!DW_DATA(mo) || (mo & 3u))) return 0;  /* op_rf reads whole aligned words */
    const u8 *const mp = D + (s32)mo;
    const u32 *const xf = c->xf;
    u32 m20 = 0, ao = 1;
#define V4(i) FCANON(u2f(xf[i]) * c0 + u2f(xf[4 + i]) * c1 + u2f(xf[8 + i]) * c2 + u2f(xf[12 + i]) * 1.0f)
    const f32 c0 = op_rf(mp + 24), c1 = op_rf(mp + 28), c2 = op_rf(mp + 32), rad = op_rf(mp + 36);
    const f32 x = V4(0), y = V4(1), z = V4(2);
#undef V4
    u32 n;
    f32 f4 = FCANON(op_rf(G + 16) - rad);
    if (!(z > f4)) {
        OP_SEEN("cull: 1 near");
        n = 16;
        goto far_or_near;
    }
    f4 = FCANON(op_rf(K + 0x24) + rad);
    if (z > f4) {
        OP_SEEN("cull: 2 far");
        r[1] = 0x8C88F554u;
        n = 21;
far_or_near:
        c->fr[0] = f2u(x); c->fr[1] = f2u(y); c->fr[2] = f2u(z); c->fr[3] = f2u(rad); c->fr[4] = f2u(f4);
        c->fpul = r[0] = dw_r32(G + 16);
        goto culled;
    }
    {
        const f32 z2 = FCANON(z + rad), f5 = FCANON(1.0f / z2), f6 = FCANON(op_rf(G + 8) * f5);
        f4 = op_rf(K);
        f32 f8 = op_rf(K + 0x10), f9;
        const f32 x2 = FCANON(FCANON(FCANON(x + rad) * f6) + f4);
        f32 f11 = x;
        if (!(x2 > f8)) {
            OP_SEEN("cull: 3 one side");
            r[3] = 0x8C88F544u;
            n = 39;
            goto side;
        }
        f9 = op_rf(K + 0x14);
        f8 = op_rf(K + 0x18);
        f11 = FCANON(FCANON(FCANON(x - rad) * f6) + f4);
        if (f11 > f8) {
            OP_SEEN("cull: 4 the other side");
            r[3] = OP_PLANT(15) ? 0x8C88F548u : 0x8C88F54Cu;
            c->fr[9] = f2u(f9);
            n = 46;
side:
            c->fr[0] = f2u(x2); c->fr[1] = f2u(y); c->fr[2] = f2u(z2); c->fr[3] = f2u(rad); c->fr[4] = f2u(f4);
            c->fr[5] = f2u(f5); c->fr[6] = f2u(f6); c->fr[8] = f2u(f8); c->fr[11] = f2u(f11);
            c->fpul = r[0] = dw_r32(G + 8);
            r[1] = 0x8C88F534u;
            goto culled;
        }
        const f32 f7 = FCANON(FCANON(op_rf(G + 12) * f4) * f5);
        f4 = op_rf(K + 4);
        const f32 y2 = FCANON(FCANON(FCANON(y + rad) * f7) + f4);
        int visible = 0;
        if (!(y2 > f9)) {
            OP_SEEN("cull: 5 above or below");
            r[3] = 0x8C88F54Cu;
            if (!OP_PLANT(18)) f11 = y;
            n = 58;
        } else {
            f9 = op_rf(K + 0x1C);
            f11 = FCANON(FCANON(FCANON(y - rad) * f6) + f4);
            visible = !(f11 > f8);
            if (visible && UNLIKELY(!md_ready(c, k_md_way[e].need) || ((ao = md_mat(mp, D, &m20)) & 1u))) return 0;
            if (!visible) OP_SEEN("cull: 6 the last");
            r[3] = 0x8C88F550u;
            n = 64;
        }
        c->fr[0] = f2u(x2); c->fr[1] = f2u(y2); c->fr[2] = f2u(z2); c->fr[3] = f2u(rad); c->fr[4] = f2u(f4);
        c->fr[5] = f2u(f5); c->fr[6] = f2u(f6); c->fr[7] = f2u(f7); c->fr[8] = f2u(f8); c->fr[9] = f2u(f9);
        c->fr[11] = f2u(f11);
        c->fpul = r[0] = dw_r32(G + 12);
        r[1] = 0x8C88F538u;
        if (!visible) goto culled;
    }
    /* seen: 0x8C037218 */
    {
        const u32 w = dw_r32(K + 0x3C);                 /* 0x8C88F56C */
        const u32 b2 = w >> 2 & 1u, b4 = w >> 4 & 1u, b5 = w >> 5 & 1u;
        dw_w32(G + 28, b2);
        dw_w32(G + 32, dw_r32(K + 0x70));
        dw_w32(G + 36, dw_r32(K + 0x74));
        dw_w32(G + 40, b4 ? 1u : OP_PLANT(17) ? b5 : 0u - b5);
        n = 4 + 3 + 62 + 6 + 11 + 3 + 17 + 3 + 2 + b2 + b4 + b5 + md_first(c, mp, D, ao, m20);
        r[7] = c->pr;
        SETT(0);
        c->mem_stores += 6;
        return SM_RUN(c, e, n) || MD_DRAW(c, e, n);
    }
culled:
    SETT(1);
    n += 4 + 3 + 2 + 2;
    c->pc = r[7] = c->pr;
    DW_CHARGE(n);
    return 1;
}

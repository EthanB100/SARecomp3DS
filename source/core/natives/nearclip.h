#pragma once
/* The near-clip walk and the triangle clipper as plain code (ninja_native.h g_nj_clip; docs/design/natives.md, "The
 * near clip as plain code"). Included by ninja_native.c in front of nj_clip_walk; the walk's and the clipper's own
 * comments there describe the game's two routines, their segments and what each costs in SH-4 instructions.
 *
 * nj_clip_walk and nj_clipper follow the game's instructions one at a time, through the register file and with a test
 * of every address. The forms here give the same results from locals and leave the same state: every register of both
 * banks, the float registers, fpul, mach and macl, T, the window words, the clipper's records and the stack words in
 * RAM, the store-queue halves, c->mem_stores, the charge, and the vertices sent and their order. They take only the
 * plain case. Whatever is odd (a depth that is a positive denormal, one that is not finite or whose reciprocal is
 * exactly 1 in the clipper, windows outside main RAM or over each other, a watched line, a slice that may end inside)
 * they decline before anything of it is done, and nj_clip_walk goes on as before from the same place.
 *
 * NJ_PLANT(21..49, 54 to 56, 60): tests/njcw_check.c's planted faults (compiled out). */

#include "core/natives/offscreen.h"

#ifndef NC_COUNT /* tests/njcw_check.c: what each form took and why it declined; its planted hand-overs */
#define NC_COUNT(k, n) ((void)0)
#define NC_HAND() 0
#define NC_SEEN(c, left) ((void)0) /* at each strip and triangle head that the walk's own code runs */
#endif

typedef u32 __attribute__((may_alias)) CwU32;
typedef s16 __attribute__((may_alias)) CwS16;

/* 1/z as the walk's compares see it (z > 0, z > 1), without a float: in = 0x00800000..0x3F800000; out = 0, above 1,
 * negative or NaN (one word: w - 1 >= 0x3F800000 unsigned). What is left, a positive denormal, is out on the 3DS
 * (flushed to 0) and in on a PC that does not flush: odd here. */
#define CWZ_OUT(w) ((w) - 1u >= 0x3F800000u)
/* the out code of an out vertex as v0: bit 0 (not above 0, NaN included) or bit 4 (above 1); v1 << 1, v2 << 2 */
static inline u32 cwz_code(u32 w) { return w - 0x3F800001u <= 0x3FFFFFFFu ? 16u : 1u; }

/* The windows of any s16 index (the colour table r3, the vertex buffer r5) lie in main RAM and apart from the window
 * words gbr+68..gbr+87: then the reads of a triangle do not depend on the stores of the ones before it. */
static int cw_windows_ok(const Sh4 *c, u32 gbr) {
    const u32 clo = c->r[3] - 0x20000u, elo = c->r[5] - 0x80000u;
    const u32 co = clo & (RAM_SIZE - 1), eo = elo & (RAM_SIZE - 1), g = (gbr + 68u) & (RAM_SIZE - 1);
    return MEM_RAM(clo) && co <= RAM_SIZE - 0x40000u && MEM_RAM(elo) && eo <= RAM_SIZE - 0x100000u && g <= RAM_SIZE - 20u &&
           (g + 20u <= co || co + 0x40000u <= g) && (g + 20u <= eo || eo + 0x100000u <= g);
}

/* ---- NJC_DROP: the triangles that are dropped ---------------------------------------------------------------------
 *
 * From the triangle head CW_TRI with no strip open (r6 = 0), v0 and v1 both out and the walk's own tests passed (left
 * >= 92): the triangles that follow whose v2 is out too are dropped, 43 instructions each (19 + 1 + 3 + 7 + 13; the
 * strip's last 41). Nothing is sent; only the window moves. Returns CW_TRI, or CW_SEND after the strip's last triangle,
 * with the state the walk has there; 0 with nothing changed when the first one is not dropped. */
static NATIVE_NOINLINE u32 cw_drop(Sh4 *restrict c, s32 *restrict pleft) {
    u32 *const r = c->r, *const fr = c->fr;
    const s32 left = *pleft;
    u32 n = r[12];
    if (n - 1u >= 0x8000u || (r[7] & ~51u)) return 0;
    if (NOFIT(left < 43 * (s32)n + 92)) { const u32 k = (u32)(left - 92) / 43u + 1; if (k < n) n = k; }
    const u32 io = r[4] & (RAM_SIZE - 1), g = (c->gbr + 68u) & (RAM_SIZE - 1);
    if (!MEM_RAM(r[4]) || (r[4] & 1u) || (r[5] & 3u) || io + 2u * n > RAM_SIZE ||
        (!NJ_PLANT(36) && io < g + 16u && g < io + 2u * n)) return 0;
    const u8 *const pv = MEM_RAM_PTR(r[5]);
    const CwS16 *const ip0 = (const CwS16 *)MEM_RAM_PTR(r[4]), *ip = ip0, *const ie = ip0 + n;
    u32 zw = 0;
    do {
        const u32 w = *(const CwU32 *)(pv + 16 * (s32)*ip + 8);
        if (!CWZ_OUT(w) || TEST_EXIT()) break;
        zw = w;
        ip++;
    } while (ip != ie);
    const u32 k = (u32)(ip - ip0);
    if (!k) return 0;
    DNX(DN_ADD(DN_CW_TRI, k); DN_ADD(DN_CW_DROP, k);)
    NC_COUNT(NC_DROPPED, k);
    u8 *const pg = MEM_RAM_PTR(c->gbr + 68u);
    const s32 i1 = ip[-1];
    u32 col, oc = cwz_code(zw) << 1;
    memcpy(&col, MEM_RAM_PTR(r[3]) + 4 * i1, 4);
    if (k == 1) {                                      /* v0 is now the v1 the walk brought along */
        memcpy(pg + 4, pg + 8, 4);
        oc |= (r[7] >> 1) & 17u;
        r[8] = r[9];
    } else {
        const s32 i0 = ip[-2];
        memcpy(pg + 4, MEM_RAM_PTR(r[3]) + 4 * i0, 4);
        oc |= cwz_code(*(const CwU32 *)(pv + 16 * i0 + 8));
        r[8] = r[5] + ((u32)i0 << 4);
    }
    memcpy(pg + 8, &col, 4);
    memcpy(pg + 12, &col, 4);
    r[0] = 51;
    r[1] += 4u * k;
    r[4] += 2u * k;
    r[7] = NJ_PLANT(21) ? oc & 3u : oc;
    r[9] = r[10] = r[5] + ((u32)i1 << 4);
    r[12] -= k;
    fr[0] = 0;
    fr[1] = 0x3F800000u;
    fr[15] = zw;
    SET_T(c, r[12] == 0);
    *pleft = left - 43 * (s32)k + (r[12] == 0 && !NJ_PLANT(22) ? 2 : 0);
    return r[12] == 0 ? CW_SEND : CW_TRI;
}

/* ---- NJC_CUT: the cutting -----------------------------------------------------------------------------------------
 *
 * One triangle of which one or two vertices lie behind the near plane: two edges cross it, three or four vertices come
 * out (nj_clipper above its entry has the arithmetic, which keeps its order here). The records go to RAM, where the
 * game has them; the vertices to g_txf_w. The registers the clipper leaves follow from the last triangle's records:
 * nc_cut_state makes them, once per use of the walk that needs them. */

typedef f32 __attribute__((may_alias)) CwF32;

/* What does not change while the walk runs. */
typedef struct {
    f32 cx, cy, ax, ay, iax, iay;   /* the screen's middle and scales, the scales' reciprocals */
    f32 uvs;                        /* fr11: the UV scale */
    u32 so;                         /* r15 & 0xFFFFFF */
    int cut;                        /* the cutting may be used (dg_may): -1 not asked yet */
} NcK;

/* The place of what the walk and the clipper store, in one block: the window words gbr+68.., the parameters and the
 * clipper's records, 0x8C8FFE00 to 0x8C8FFFFF. */
#define NC_HO (0x8C8FFE00u & (RAM_SIZE - 1))
#define NC_HN 0x200u
/* the stack: four words the clipper pushes below r15, the five the walk pops above it */
#define NC_SN 36u

static inline int nc_apart(u32 a, u32 n, u32 b, u32 m) { return a + n <= b || b + m <= a; }
/* [o, o + n) of main RAM is none of the places stored to */
static inline int nc_clear(const NcK *k, u32 o, u32 n) {
    return nc_apart(o, n, NC_HO, NC_HN) && nc_apart(o, n, k->so - 16u, NC_SN);
}

/* Once per run of the walk: the machine is as the game has it, so that the plain forms may be used: gbr at its place,
 * the windows of any s16 index, the parameters, the stack and the stores apart from each other, no watched code where
 * the stores go, the bank as it is in the game, vertices bound for the TA through its inline path. */
static NATIVE_NOINLINE int nc_ready(const Sh4 *c, NcK *restrict k) {
    const u32 *const r = c->r;
    const u32 clo = r[3] - 0x20000u, elo = r[5] - 0x80000u;
    k->so = r[15] & (RAM_SIZE - 1);
    k->cut = -1;
    if ((c->gbr & 0xDFFFFFFFu) != 0x8C8FFE00u || (c->sr & ~SR_MASK) ||
        (!NJ_PLANT(37) && (c->sr & (SR_MD | SR_RB)) != (SR_MD | SR_RB)) ||
        !cw_windows_ok(c, c->gbr) || !g_tx_fused || !TA_DIRECT || !qacr_ta(0) || !qacr_ta(1) || !ta_strip_fast() ||
        !MEM_RAM(r[15]) || ((r[15] | r[5] | r[3]) & 3u) || k->so - 16u > RAM_SIZE - NC_SN || !nc_apart(k->so - 16u, NC_SN, NC_HO, NC_HN) ||
        (!NJ_PLANT(38) && !nc_clear(k, clo & (RAM_SIZE - 1), 0x40000u)) || !nc_clear(k, elo & (RAM_SIZE - 1), 0x100000u) ||
        !no_watch(CL_REC, CL_REC_N) || !no_watch(r[15] - 16u, NC_SN) || mem_read32(0x8C038F20u) != 0x47800000u ||
        !nc_apart(k->so - 16u, NC_SN, 0x38F20u, 4))
        return 0;
    const CwF32 *const p = (const CwF32 *)MEM_RAM_PTR(0x8C8FFE00u);
    k->cx = p[0]; k->cy = p[1]; k->ax = p[5]; k->ay = p[6];
    k->iax = FCANON(1.0f / k->ax);
    k->iay = FCANON(1.0f / k->ay);
    k->uvs = u2f(c->fr[11]);
    return 1;
}
/* The clipper is what the dispatcher would run at its entry (drawglue.h). */
static inline int nc_cut_may(const Sh4 *c, NcK *k) {
#if DG_BUILD
    if (k->cut < 0) k->cut = (g_nj_clip & NJC_CUT) && dg_may(c, DG_CL);
#else
    k->cut = 0;
#endif
    return k->cut;
}

/* A vertex of a plain triangle: in = 0x00800000..0x3F7FFFFE (its reciprocal is above 1); out = above 1 or negative,
 * finite, not a denormal. The rest (0, 1 and what rounds to it, denormal, infinite, NaN) is odd. */
#define NCZ_IN(w) ((w) - 0x00800000u < 0x3EFFFFFFu)
#define NCZ_OUT_OK(w) ((w) - 0x3F800001u < 0x3FFFFFFFu || (w) - 0x80800000u < 0x7F000000u)

/* The clipper's instructions for a triangle with n outputs whose first vertex in is v0, v1, v2 (3, 5, 7). */
#define NC_CUT_COST(n, first) (123 + (first) + ((n) == 3 ? 505 : 546))

/* the bytes of p toward q by t / 65536, as cl_lerp */
static inline u32 nc_lerp(u32 p, u32 q, s32 t) {
    const s32 a = (s32)(p & 255u), b = (s32)(p >> 8 & 255u), e = (s32)(p >> 16 & 255u), d = (s32)(p >> 24);
    return (u32)(a + (((s32)(q & 255u) - a) * t >> 16)) | (u32)(b + (((s32)(q >> 8 & 255u) - b) * t >> 16)) << 8 |
           (u32)(e + (((s32)(q >> 16 & 255u) - e) * t >> 16)) << 16 | (u32)(d + (((s32)(q >> 24) - d) * t >> 16)) << 24;
}

/* The triangle e[0], e[1], e[2] (vertex entries, none odd, not all on one side) with offset colours col and UV pairs
 * uv: its records, and its n outputs as the vertices of a strip at q. Returns n. */
static NATIVE_NOINLINE u32 nc_cut(const NcK *restrict k, const u8 *const *restrict e, const u32 *restrict col, const CwS16 *restrict uv,
                                  u32 (*restrict q)[8]) {
    CwF32 *const rec = (CwF32 *)MEM_RAM_PTR(CL_REC);
    CwU32 *const recu = (CwU32 *)rec;
    u32 n = 2;
    for (u32 j = 0; j < 3; j++) {
        const CwF32 *const v = (const CwF32 *)e[j];
        CwF32 *const o = rec + 10 * j;
        CwU32 *const ou = recu + 10 * j;
        const f32 w = v[2], sx = v[0], sy = v[1];
        const f32 z = FCANON(1.0f / w);
        n += ((const CwU32 *)v)[2] < 0x3F800000u;
        o[0] = z;
        o[1] = FCANON(FCANON(FCANON(sy - k->cy) * z) * k->iay);
        o[2] = FCANON(FCANON(FCANON(sx - k->cx) * z) * k->iax);
        ou[3] = ((const CwU32 *)v)[2]; ou[4] = ((const CwU32 *)v)[1]; ou[5] = ((const CwU32 *)v)[0];
        ou[6] = ((const CwU32 *)v)[3]; ou[7] = col[j];
        o[8] = (f32)(s32)uv[2 * j];
        o[9] = (f32)(s32)uv[2 * j + 1];
    }
    const CwF32 *p = rec + 20, *v = rec;
    CwF32 *o = rec + 30;
    u32 i = 0;                                              /* the outputs so far; the third and the fourth change places */
#define NC_SLOT() (q[i >= 2 && n == 4 && !NJ_PLANT(25) ? 5 - i : i])
    for (;;) {
        const int vin = v[0] > 1.0f;
        if ((p[0] > 1.0f) != vin) {
            const f32 t = FCANON(FCANON(1.0f - p[0]) / FCANON(v[0] - p[0]));
            const f32 y = FCANON(FCANON(FCANON(v[1] - p[1]) * t) + p[1]), x = FCANON(FCANON(FCANON(v[2] - p[2]) * t) + p[2]);
            const s32 t16 = (s32)FCANON(65536.0f * t);
            const f32 sx = FCANON(FCANON(x * k->ax) + k->cx), sy = FCANON(FCANON(y * k->ay) + k->cy);
            const u32 a = nc_lerp(((const CwU32 *)p)[6], ((const CwU32 *)v)[6], t16);
            const u32 b = nc_lerp(((const CwU32 *)p)[7], ((const CwU32 *)v)[7], t16);
            const f32 uo = FCANON(FCANON(FCANON(v[8] - p[8]) * t) + p[8]), vo = FCANON(FCANON(FCANON(v[9] - p[9]) * t) + p[9]);
            CwF32 *const s = (CwF32 *)NC_SLOT();
            ((CwU32 *)o)[3] = 0x3F800000u; o[4] = sy; o[5] = sx; ((CwU32 *)o)[6] = a; ((CwU32 *)o)[7] = b; o[8] = uo; o[9] = vo;
            s[1] = sx; s[2] = sy; ((CwU32 *)s)[3] = 0x3F800000u;
            s[4] = FCANON(uo * k->uvs); s[5] = FCANON(vo * k->uvs); ((CwU32 *)s)[6] = a; ((CwU32 *)s)[7] = b;
            o += 10;
            i++;
        }
        if (vin) {
            const u32 w = ((const CwU32 *)v)[3], sy = ((const CwU32 *)v)[4], sx = ((const CwU32 *)v)[5],
                      a = ((const CwU32 *)v)[6], b = ((const CwU32 *)v)[7];
            const f32 uo = v[8], vo = v[9];
            CwU32 *const s = (CwU32 *)NC_SLOT();
            ((CwU32 *)o)[3] = w; ((CwU32 *)o)[4] = sy; ((CwU32 *)o)[5] = sx; ((CwU32 *)o)[6] = a; ((CwU32 *)o)[7] = b;
            o[8] = uo; o[9] = vo;
            s[1] = sx; s[2] = sy; s[3] = w;
            ((CwF32 *)s)[4] = FCANON(uo * k->uvs); ((CwF32 *)s)[5] = FCANON(vo * k->uvs); s[6] = a; s[7] = b;
            o += 10;
            i++;
        }
        if (v == rec + 20) break;
        p = v;
        v += 10;
    }
#undef NC_SLOT
    q[0][0] = q[1][0] = q[2][0] = 0xE0000000u;
    q[n - 1][0] = 0xF0000000u;
    return n;
}

/* The words the clipper pushed: r12, r11 + 12, r1 and r13 of the walk (r1 already past the triangle's first pair). */
static inline void nc_cut_push(const NcK *k, u32 r12, u32 r1, u32 r13) {
    u8 *const s = g_ram_arr + k->so;
    ram_wrw(s - 4, r12);
    ram_wrw(s - 8, NJ_PLANT(23) ? r1 : r1 + 8);
    ram_wrw(s - 12, r1);
    ram_wrw(s - 16, r13);
}

/* a vertex last sent with cw_vertex or cl_out: fr0-fr6 */
static inline void nc_fr(Sh4 *restrict c, const u32 *restrict q) {
    u32 *const fr = c->fr;
    fr[0] = q[1]; fr[1] = q[2]; fr[2] = q[3]; fr[3] = q[6]; fr[4] = q[7]; fr[5] = q[4]; fr[6] = q[5];
}

/* What the clipper left after its last triangle (n outputs, r14 before them), from the records: the other bank, mach
 * and macl (the last byte of the last crossing's offset colour), fpul, fr7-fr10 the last output made, fr12-fr15. */
static NATIVE_NOINLINE void nc_cut_state(Sh4 *restrict c, u32 n, u32 r14) {
    const CwF32 *const rec = (const CwF32 *)MEM_RAM_PTR(CL_REC);
    const CwU32 *const recu = (const CwU32 *)rec, *const o = recu + 20 + 10 * n, *const g = (const CwU32 *)MEM_RAM_PTR(0x8C8FFE00u);
    const int in1 = rec[10] > 1.0f, in2 = rec[20] > 1.0f, last = in1 != in2;   /* the last edge crosses, else the one before */
    const CwF32 *const p = last ? rec + 10 : rec, *const v = p + 10;
    const f32 t = FCANON(FCANON(1.0f - p[0]) / FCANON(v[0] - p[0]));
    const u32 cp = ((const CwU32 *)p)[7] >> 24, cv = ((const CwU32 *)v)[7] >> 24;
    const s32 m = (s32)(cv - cp) * (s32)FCANON(65536.0f * t);
    c->macl = (u32)m;
    c->mach = NJ_PLANT(26) ? 0 : m < 0 ? 0xFFFFFFFFu : 0;
    u32 *const b = c->r_bank, *const fr = c->fr;
    b[0] = (c->sr & ~SR_T) | (n == 3);
    b[1] = 0x20000000u;
    b[2] = 0xF0000000u;
    b[3] = CL_REC + 120 + 40 * n;
    b[4] = last ? cp : !in2;
    b[5] = NJ_PLANT(24) ? cp : cv;
    b[6] = n;
    b[7] = 0;
    c->fpul = r14;
    fr[7] = o[8]; fr[8] = o[9]; fr[9] = o[6]; fr[10] = o[7];
    fr[12] = g[0]; fr[13] = g[1]; fr[14] = g[5]; fr[15] = g[6];
}

/* The walk's clipper call (cw_dg_clip) for a plain triangle: from r11, r8-r10, the window colours and r14 as the walk
 * has them, *pleft at the call. Returns 1 with the state at CW_POST, 0 with nothing changed. */
static NATIVE_NOINLINE int nc_clip(Sh4 *restrict c, NcK *restrict k, u32 gen, s32 *restrict pleft) {
    u32 *const r = c->r;
    const u32 uo = r[11] & (RAM_SIZE - 1), a = r[14];
    if (NOFIT(*pleft < 900) || TEST_EXIT() || c->irq_dirty || c->code_gen != gen || (a & 31u) ||
        (a & 0x01FFFFFFu) + 128u > 0x00800000u || !sq_range(a) || !nc_cut_may(c, k) ||
        !MEM_RAM(r[11]) || (r[11] & 1u) || uo > RAM_SIZE - 12u || !nc_clear(k, uo, 12))
        goto no;
    const u8 *e[3];
    u32 in = 0;
    for (u32 j = 0; j < 3; j++) {
        const u32 o = r[8 + j] & (RAM_SIZE - 1);
        if (!MEM_RAM(r[8 + j]) || (o & 3u) || o > RAM_SIZE - 16u || !nc_clear(k, o, 16)) goto no;
        e[j] = g_ram_arr + o;
        const u32 w = *(const CwU32 *)(e[j] + 8);
        if (NCZ_IN(w)) in |= 1u << j;
        else if (!NCZ_OUT_OK(w)) goto no;
    }
    if (in - 1u >= 6u) goto no;                             /* no edge crosses */
    u32 col[3];
    memcpy(col, MEM_RAM_PTR(c->gbr + 72u), 12);
    WH_SET(c, WH_F_NJ_CL);
    const u32 n = nc_cut(k, e, col, (const CwS16 *)(g_ram_arr + uo), g_txf_w);
    nc_cut_push(k, r[12], r[1], r[13]);
    if (!ta_strips((const u32 (*)[8])g_txf_w, &n, 1)) cw_send_each(n, a);
    else cw_halves(n, a);
    NC_COUNT(n == 3 ? NC_CUT3 : NC_CUT4, 1);
    DNX(DN(DN_CL_RUN); DN(DN_CL_BODY); DN_ADD(DN_CL_EDGE, 3); DN_ADD(DN_CL_CROSS, 2); DN_ADD(DN_CL_OUT, n);)
    nc_cut_state(c, n, a);
    nc_fr(c, g_txf_w[n - 1]);
    r[14] = a + 32u * n;
    c->mem_stores += 2 + n;
    *pleft -= NC_CUT_COST(n, in & 1 ? 3 : in & 2 ? 5 : 7);
    WH_SET(c, WH_F_NJ_CW);
    return 1;
no:
    NC_COUNT(NC_CUT_DECL, 1);
    return 0;
}

/* ---- NJC_WALK: whole strips ---------------------------------------------------------------------------------------
 *
 * From a strip head: strips done in locals one after the other, their vertices in one batch for the TA. A strip is
 * looked over first (every vertex plain, room for its vertices, its lists in main RAM and clear of what is stored, a
 * slice that holds all of it): then nothing can stop it, and one that is not plain is left whole, at its head, to
 * nj_clip_walk's own code, which comes back here at the next one. The registers, the window words and the rest are
 * written once, for the last strip done (nc_walk_state). A strip that needs cutting is taken only with NJC_CUT. */
#define NC_VMAX 250u                                    /* vertices of a strip with none out; g_txf_w holds TXF_MAX */
#define NC_MMAX ((TXF_MAX - 1) / 5 + 2)                 /* of a mixed one: at most a close and a cut, 5 vertices, a triangle */

typedef struct {
    const CwS16 *ix, *uv;       /* the last strip: its indices and UV pairs, a vertex each */
    u32 n, open;                /* its vertices; those of its open run (r6 at its end) */
    const u32 *q;               /* the last vertex sent (g_txf_w; it stays there after the send), or 0 */
    const CwS16 *quv;           /* its UV pair when the walk itself sent it, 0 when the clipper did */
    u32 cn, cr14;               /* the last triangle cut: its outputs (0: none), r14 before them */
    int ccut;                   /* one was cut in the last strip */
} NcLast;

/* The state at the strip end CW_SEND after its branch (r0 = the strips left, T): what the last strip leaves. */
static NATIVE_NOINLINE void nc_walk_state(Sh4 *restrict c, const NcLast *restrict l, u32 cnt) {
    u32 *const r = c->r, *const fr = c->fr;
    const u32 n = l->n;
    const s32 i0 = l->ix[n - 2], i1 = l->ix[n - 1];
    const u8 *const pv = MEM_RAM_PTR(r[5]), *const pc = MEM_RAM_PTR(r[3]);
    const u32 wa = ram_rdw(pv + 16 * (s32)l->ix[n - 3] + 8), wb = ram_rdw(pv + 16 * i0 + 8), wc = ram_rdw(pv + 16 * i1 + 8);
    const u32 ina = wa < 0x3F800000u, inb = wb < 0x3F800000u, inc = wc < 0x3F800000u;
    if (l->cn) {
        nc_cut_state(c, l->cn, l->cr14);
        if (!NJ_PLANT(34)) c->pr = CW_POST;             /* bsr 8C037EE0 */
    }
    if (!l->ccut) {
        fr[9] = ram_rdw(pv + 16 * (s32)l->ix[0] + 8);
        fr[12] = ram_rdw(pv + 16 * (s32)l->ix[1] + 8);
    }
    if (l->q) {
        nc_fr(c, l->q);
        if (l->quv) c->fpul = (u32)(s32)l->quv[NJ_PLANT(27) ? 0 : 1];
    }
    if (ina + inb + inc == 0) { fr[0] = 0; fr[1] = 0x3F800000u; }
    if (ina + inb + inc == 0 || ina + inb + inc == 3) fr[15] = wc;
    u8 *const g = MEM_RAM_PTR(c->gbr + 68u);
    const u32 c0 = ram_rdw(pc + 4 * i0), c1 = ram_rdw(pc + 4 * i1);
    ram_wrw(g, cnt);
    ram_wrw(g + 4, c0);
    ram_wrw(g + 8, c1);
    ram_wrw(g + 12, NJ_PLANT(28) ? c0 : c1);
    r[0] = cnt;
    r[6] = l->open;
    r[7] = (inb ? 0 : cwz_code(wb)) | (inc ? 0 : cwz_code(wc) << 1);
    r[8] = r[5] + ((u32)i0 << 4);
    r[9] = r[10] = r[5] + ((u32)i1 << 4);
    r[11] = l->open ? 0xF0000000u : 0xE0000000u;
    r[12] = 0;
    SET_T(c, cnt == 0);
}

/* the first place stored to above o (nc_clear), or the end of RAM: a list from o up to there is clear; o itself inside
 * such a place: o */
static inline u32 nc_limit(const NcK *k, u32 o) {
    u32 e = RAM_SIZE;
    const u32 s = k->so - 16u;
    if (!NJ_PLANT(39) && o < NC_HO + NC_HN && NC_HO < e) e = o < NC_HO ? NC_HO : o;
    if (!NJ_PLANT(40) && o < s + NC_SN && s < e) e = o < s ? s : o;
    return e;
}

/* the np vertices in g_txf_w, whole strips of len[0..ns-1], to the TA; a0 the first one's address */
static NATIVE_NOINLINE void nc_flush(u32 np, const u32 *restrict len, u32 ns, u32 a0) {
    NC_COUNT(NC_FLUSH, 1);
    DNX(g_dn_site = 2; for (u32 i = 0; i < np; i++) dn_sq(a0 + 32u * i);)
    if (ta_strips((const u32 (*)[8])g_txf_w, len, ns)) cw_halves(np, a0);
    else cw_send_each(np, a0);
}

/* What lies outside the picture (offscreen.h). Nothing of the game's depends on the vertices but what the last ones leave:
 * the store-queue halves, a few registers, the clipper's records and the words it pushes. So a triangle that is cut and not
 * sent (NJO_CUT) is not made either, and only noted; and of a model that lies outside whole (NJO_NEAR) no strip is sent.
 * At the end of the call the last cut is made for its records, and before it the last with four outputs if the ones after
 * it had three: that is the only one to write the fourth output's place. Of an open run the last two vertices are made. */
typedef struct {
    const CwS16 *ix, *uv;       /* its strip's indices and UV pairs */
    u32 t, nt;                  /* its place in the strip, the strip's triangles */
    u32 r1, r14, n;             /* r1 past its first UV pair; r14 before its outputs; the outputs, 0: no such triangle */
} NcTri;
/* t is made: its outputs at q */
static NATIVE_NOINLINE void nc_make(const Sh4 *c, const NcK *restrict k, const NcTri *restrict t, u32 (*restrict q)[8]) {
    const u8 *const pv = MEM_RAM_PTR(c->r[5]), *const pcol = MEM_RAM_PTR(c->r[3]);
    const u8 *e[3];
    u32 col[3];
    for (u32 j = 0; j < 3; j++) {
        const s32 i = t->ix[t->t + j];
        e[j] = pv + 16 * i;
        col[j] = *(const CwU32 *)(pcol + 4 * i);
    }
    nc_cut(k, e, col, t->uv + 2 * t->t, q);
    nc_cut_push(k, t->nt - t->t, t->r1, c->r[13]);
}
/* The corners e lie beyond one same edge of the picture (g_off_wide: with the wide sides as well). */
static inline int nc_outside(const u8 *const *e) {
    const u32 m = off_code((const OffU32 *)e[0]) & off_code((const OffU32 *)e[1]);
    if (!m || !(m & off_code((const OffU32 *)e[2]))) return 0;
    return LIKELY(!g_off_wide) || NJ_PLANT(55) || (off_code_wide((const OffU32 *)e[0]) & off_code_wide((const OffU32 *)e[1]) &
                                                   off_code_wide((const OffU32 *)e[2])) != 0;
}
/* The picture's depths count a cut triangle that is not sent (its corners in front and the near plane, 1.0). */
static NATIVE_NOINLINE void nc_cut_depth(const u8 *const *e) {
    u32 lo = 0x3F800000u;
    if (NJ_PLANT(47)) return;
    for (u32 j = 0; j < 3; j++) {
        const u32 w = *(const CwU32 *)(e[j] + 8);
        if (w < lo) lo = w;
    }
    if (ta_z_has(lo, 0x3F800000u)) return;
    ta_z_add(lo);
    ta_z_add(0x3F800000u);
}
/* the same for the n vertices of a strip */
static NATIVE_NOINLINE void nc_strip_depth(const u8 *pv, const CwS16 *ix, u32 n) {
    for (u32 i = 0; i < n; i++) {
        const u32 w = *(const CwU32 *)(pv + 16 * (s32)ix[i] + 8);
        if (NCZ_IN(w) && !NJ_PLANT(48)) ta_z_add(w);
    }
}

/* At the strip head CW_STRIP with nothing pending and nc_ready. Returns 1 when the walk has returned (c->pc at pr),
 * else 0 at a strip head, *pleft charged for what was done (nothing, or some strips). all: nothing is sent, the model
 * lies outside the picture. */
static inline __attribute__((always_inline)) int nc_strips(Sh4 *restrict c, NcK *restrict k, u32 gen, s32 *restrict pleft,
                                                           const int all) {
    u32 *const r = c->r;
    u8 *const g = MEM_RAM_PTR(c->gbr + 68u);
    const u8 *const pv = MEM_RAM_PTR(r[5]), *const pcol = MEM_RAM_PTR(r[3]);
    const f32 uvs = k->uvs;
    const u32 fixed = ram_rdw(g + 16);
    u32 io = r[4] & (RAM_SIZE - 1), uo = r[1] & (RAM_SIZE - 1), r14 = r[14], cnt = ram_rdw(g);
    const u32 ilim = nc_limit(k, io), ulim = nc_limit(k, uo), io0 = io, uo0 = uo, cnt0 = cnt;
    if (!MEM_RAM(r[4]) || !MEM_RAM(r[1]) || ((r[4] | r[1]) & 1u) || (r14 & 31u) || !sq_range(r14) ||
        (r14 & 0x01FFFFFFu) >= 0x00800000u || !sq_range(r14 + 32u)) return 0;
    u32 room = (0x00800000u - (r14 & 0x01FFFFFFu)) >> 5;    /* vertices below the polygon FIFO's end */
    u32 np = 0, ns = 0, a0 = r14, stores = 0;
    s32 left = *pleft;
    u32 len[TXF_MAX / 3 + 1];
    NcLast l = {0};
    u32 (*q)[8] = g_txf_w;
    /* what is not sent: the last cut of the call, and the last with four outputs that was left out while no other of four came
     * after it; all: the last run's lists, t the vertex that closes it */
    const int some = !all && NC_SOME_OUT;
    NcTri cut = {0}, four = {0}, run = {0};
    int gone = 0, owed = 0;                             /* a cut was left out; the last one was */
    u32 base = 0, at = 0;                               /* vertices sent before this batch; in all, at the last cut left out */
    /* the picture's range of depths has the model's points already, and the near plane, where a cut triangle gets corners */
    const int deep = all && !ta_z_has(g_nj_out.zlo, NJ_PLANT(54) ? g_nj_out.zhi : 0x3F800000u);
    u32 sc[4][8];
#define NC_SEND() (nc_flush(np, len, ns, a0), base += NJ_PLANT(60) ? 0 : np, a0 = r14, np = ns = 0, q = g_txf_w)
/* vertex j of the strip, entry e, as cw_vertex sends it, with the parameter word w */
#define NC_PUT(e, j, w) do { \
        const CwU32 *const e_ = (const CwU32 *)(e); \
        const u32 a_ = e_[0], b_ = e_[1], c_ = e_[2], d_ = e_[3], o_ = *(const CwU32 *)(pcol + 4 * (s32)ix[j]); \
        const f32 u_ = (f32)(s32)uv[2 * (j)], v_ = (f32)(s32)uv[2 * (j) + 1]; \
        CwU32 *const q_ = (CwU32 *)*q++; \
        q_[0] = (w); q_[1] = a_; q_[2] = b_; q_[3] = c_; \
        ((CwF32 *)q_)[4] = FCANON(u_ * uvs); ((CwF32 *)q_)[5] = FCANON(v_ * uvs); \
        q_[6] = d_; q_[7] = o_; \
    } while (0)
    for (;;) {
        const CwS16 *ix = (const CwS16 *)(g_ram_arr + io);
        const CwS16 *const uv = (const CwS16 *)(g_ram_arr + uo);
        if ((!NJ_PLANT(41) && c->irq_dirty) || c->code_gen != gen || TEST_EXIT() || NC_HAND() || io + 2 > ilim) break;
        u32 n = fixed;
        s32 cost = 5;
        if (!fixed) {
            const s32 h = *ix++;
            n = (u32)h & 0x7FFFu;
            cost = h >= 0 ? 6 : 8;
        }
        if (n - 3u > NC_VMAX - 3u || NOFIT(left < 1024 * (s32)(n + 1))) { NC_COUNT(NC_NOTOK, 1); break; }
        const u32 il = 2 * n + (fixed ? 0 : 2);
        if (io + il > ilim || uo + 4 * n > ulim) { NC_COUNT(NC_NOTOK, 1); break; }
        /* the vertices looked over */
        u32 in = 0;
        const CwS16 *p = ix, *const pe = ix + n;
        do {
            const u32 w = *(const CwU32 *)(pv + 16 * (s32)*p + 8);
            if (LIKELY(NCZ_IN(w))) in++;
            else if (UNLIKELY(!NCZ_OUT_OK(w))) goto odd;
        } while (++p != pe);
        if (0) { odd: NC_COUNT(NC_OUT_STRIP, 1); break; }
        const u32 nt = n - 2, most = 5 * nt + 1;        /* most: the vertices of a mixed strip at the most */
        if (in && (in == n ? n > room + NJ_PLANT(42) : ((!all && n > NC_MMAX) || most > room || !nc_cut_may(c, k)))) {
            NC_COUNT(NC_NOTOK, 1);
            if (NJ_PLANT(30)) { l.ix = ix; l.n = n; }
            break;
        }
        l.ix = ix; l.uv = uv; l.n = n; l.open = 0; l.ccut = 0;     /* from here the strip is done */
        if (deep) nc_strip_depth(pv, ix, n);
        u32 (*const q0)[8] = q;
        if (in == 0) {                                  /* all out: 19 + 1 + 3 + 7 + 13 a triangle */
            cost += 34 + 43 * (s32)nt - 2 + 3 + 6;
            NC_COUNT(NC_DROPPED, nt);
            DNX(DN_ADD(DN_CW_DROP, nt);)
        } else if (in == n) {                           /* all in: a vertex each */
            if (all) {
                run = (NcTri){.ix = ix, .uv = uv, .t = n - 1};
                at = 1;
                g_nj_out.tris += nt;
            } else {
                if (np + n > TXF_MAX + (NJ_PLANT(43) ? 3 : 0)) NC_SEND();
                u32 j = 0;
                do NC_PUT(pv + 16 * (s32)ix[j], j, 0xE0000000u); while (++j != n);
                q[-1][0] = 0xF0000000u;
                len[ns++] = n;
                np += n;
            }
            room -= n; r14 += 32u * n; stores += n;
            l.open = n - 1; l.quv = uv + 2 * (n - 1);
            cost += 32 + 28 + 63 * (s32)nt - 2 + 32 + 6;
        } else {                                        /* the near plane passes through it */
            if (!all && np + most > TXF_MAX) NC_SEND();
            u32 (*const qa)[8] = q, (*qs)[8] = q;       /* the strip's first vertex; the open run's */
            u32 left_out = 0;                           /* its vertices that are not sent */
            const u8 *e0 = pv + 16 * (s32)ix[0], *e1 = pv + 16 * (s32)ix[1];
            u32 f0 = *(const CwU32 *)(e0 + 8) < 0x3F800000u, f1 = *(const CwU32 *)(e1 + 8) < 0x3F800000u, open = 0, cuts = 0;
            cost += 34 - (s32)(f0 + f1) + 32 * (s32)nt - 2;   /* 19 and 13 a triangle */
            for (u32 t = 0; t < nt; t++) {
                const u8 *const e2 = pv + 16 * (s32)ix[t + 2];
                const u32 f2 = *(const CwU32 *)(e2 + 8) < 0x3F800000u;
                cost += !f2;
                if (f0 & f1 & f2) {
                    cost += 31;
                    if (!open) {
                        if (all) left_out++;
                        else { qs = q; NC_PUT(e0, t, 0xE0000000u); }
                        open = 1;
                        cost += 28;
                    }
                    if (all) { left_out++; g_nj_out.tris++; }
                    else NC_PUT(e1, t + 1, 0xE0000000u);
                    open++;
                    l.quv = uv + 2 * (t + 1);
                } else {
                    cost += 3;
                    if (open) {
                        if (all) left_out++;        /* (not noted as the last run: this triangle's cut comes after it) */
                        else {
                            NC_PUT(e1, t + 1, 0xF0000000u);
                            len[ns++] = (u32)(q - qs);
                        }
                        open = 0;
                        l.quv = uv + 2 * (t + 1);
                        cost += 30;
                    }
                    const s32 first = f0 ? 3 : f1 ? 5 : 7;
                    cost += first;
                    if (f0 | f1 | f2) {
                        const u8 *const e[3] = {e0, e1, e2};
                        const u32 cn = 2 + f0 + f1 + f2;
                        cut = (NcTri){ix, uv, t, nt, (r[1] & ~(RAM_SIZE - 1)) + uo + 4 * (t + 1),
                                      r14 + 32u * ((u32)(q - qa) + left_out), cn};
                        /* (a polygon's first triangle is sent: the 3D game takes the polygon's kind from it) */
                        if (all || (some && (q != g_txf_w || base || NJ_PLANT(49)) && nc_outside(e))) {
                            gone = owed = 1;
                            at = base + (u32)(q - g_txf_w);
                            if (cn == 4) four = cut;
                            left_out += cn;
                            if (!all || deep) nc_cut_depth(e);
                            if (all) g_nj_out.tris += cn - 2;
                            else g_nj_out.cuts += cn - 2;
                            NC_COUNT(NC_LEFT, 1);
                        } else {
                            nc_make(c, k, &cut, q);
                            owed = 0;
                            if (cn == 4) four.n = 0;
                            q += cn;
                            len[ns++] = cn;
                            NC_COUNT(cn == 3 ? NC_CUT3 : NC_CUT4, 1);
                        }
                        l.quv = 0;
                        cuts++;
                        cost += 4 + NC_CUT_COST(cn, first);
                    } else {
                        NC_COUNT(NC_DROPPED, 1);
                    }
                }
                e0 = e1; e1 = e2;
                f0 = f1; f1 = f2;
            }
            if (open) {                                 /* the strip's end closes the run with its last vertex */
                if (all) {
                    left_out++;
                    run = (NcTri){.ix = ix, .uv = uv, .t = n - 1};
                    at = 1;
                } else {
                    NC_PUT(e1, n - 1, 0xF0000000u);
                    len[ns++] = (u32)(q - qs);
                }
                l.quv = uv + 2 * (n - 1);
                l.open = open;
                cost += 29;
            }
            cost += 3 + 6;
            const u32 nv = (u32)(q - qa) + left_out;
            np += (u32)(q - qa); room -= nv; r14 += 32u * nv;
            stores += nv + (NJ_PLANT(29) ? 0 : 2 * cuts);
            l.ccut = cuts != 0;
            DNX(DN_ADD(DN_CW_CLIP, cuts); DN_ADD(DN_CL_RUN, cuts); DN_ADD(DN_CL_BODY, cuts);)
        }
        if (q != q0 && q != g_txf_w) l.q = q[-1];       /* (g_txf_w: a new batch, and nothing in it yet) */
        NC_COUNT(NC_STRIPS, 1); NC_COUNT(NC_TRIS, nt); NC_COUNT(NC_VERTS, q - q0);
        DNX(DN(DN_CW_STRIP); DN_ADD(DN_CW_TRI, nt); DN_ADD(DN_CW_VTX, q - q0);)
        left -= cost;
        io += il;
        uo += 4 * n;
        if (--cnt == 0) { left -= 5; break; }
    }
    if (cnt == cnt0) return 0;                          /* not one strip done */
    if (np) nc_flush(np, len, ns, a0);
    l.cn = cut.n;
    l.cr14 = cut.r14;
    if (all || gone) {
        const int tail = gone && at == base + (u32)(q - g_txf_w);   /* the last vertices would have been the last cut's */
        if (four.n && cut.n == 3 && !NJ_PLANT(44)) { nc_make(c, k, &four, sc); owed = 1; NC_COUNT(NC_FOUR, 1); }
        if (owed && !NJ_PLANT(45)) { nc_make(c, k, &cut, sc); NC_COUNT(NC_AGAIN, 1); }
        if (tail) {
            NC_COUNT(NC_TAIL, 1);
            l.q = sc[cut.n - 1];
        } else if (all && run.ix) {
            const CwS16 *const ix = run.ix, *const uv = run.uv;
            const u32 j = run.t;
            q = sc;
            NC_PUT(pv + 16 * (s32)ix[j - 1], j - 1, 0xE0000000u);
            NC_PUT(pv + 16 * (s32)ix[j], j, 0xF0000000u);
            l.q = sc[1];
        }
        if (l.q && !NJ_PLANT(46)) {                     /* the last two vertices in the halves that their addresses name */
            const u32 a = (r14 - 32u) >> 2 & 8u;
            memcpy(&g_sq[a], l.q, 32);
            memcpy(&g_sq[a ^ 8u], l.q - 8, 32);
        }
    }
#undef NC_PUT
#undef NC_SEND
    nc_walk_state(c, &l, cnt);
    r[4] += io - io0;
    r[1] += uo - uo0;
    r[14] = r14;
    c->mem_stores += stores;
    *pleft = left;
    if (cnt) return 0;
    const CwU32 *const s = (const CwU32 *)(g_ram_arr + k->so);   /* mov.l @r15+,r3 ... lds.l @r15+,pr */
    r[3] = s[0]; r[4] = s[1]; r[7] = s[2]; r[13] = s[3];
    c->pr = s[4];
    r[15] += 20;
    r[0] = r14;                                         /* rts ; mov r14,r0 */
    return 1;
}
static NATIVE_NOINLINE int nc_walk(Sh4 *restrict c, NcK *restrict k, u32 gen, s32 *restrict pleft) {
    return nc_strips(c, k, gen, pleft, 0);
}
static NATIVE_NOINLINE __attribute__((unused)) int nc_walk_out(Sh4 *restrict c, NcK *restrict k, u32 gen, s32 *restrict pleft) {
    return nc_strips(c, k, gen, pleft, 1);
}

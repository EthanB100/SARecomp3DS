#pragma once
/* A model of the library's simple kind without textures and light, drawn in one piece (docs/design/natives.md, "The glowing trails"):
 * the three shells round Sonic while he holds the Light Speed Dash are sixty of them in every picture. The same words written, the
 * same registers, instruction count and store count as the game's own code (njSimpleDrawModel, 0x8C6214B4, with all it calls).
 *
 * r4: the model {points, normals, how many, mesh sets, materials, how many sets, centre, radius}. The game's code
 *   copies the drawing context into the library's block (0x8C605CEC); multiplies the view with the light's matrix and turns the light's
 *   direction (0x8C617B74), of which nothing shows in a model without light;
 *   asks whether the model's sphere is in the picture, turns the light once more, puts every point through the matrix onto the screen
 *   and notes the edges it lies beyond (0x8C611384, 0x8C611116);
 *   for each mesh set works out the material's colours, sends a header (0x8C6208E8, 0x8C606948, 0x8C605E7C) and goes along its strips,
 *   sending the triangles that face the camera (0x8C61FF24, 0x8C6148F4); and copies the context back (0x8C605D4A).
 *
 * Here the points are worked on once, the triangles sent, and the words that the library and the stack keep written at the end, each
 * once. A call may be given up at any place before that end (0): what has been written by then, the points at 0x8C7AC820 and the list
 * behind its next place, are words that the game's code writes again, the same ones, before anything reads them.
 *
 * Declined: a model without normals, with no or more than PM_POINTS points, with no or more than PM_SETS sets; a set that is not
 * strips, has a texture or light, or is opaque; a strip of fewer than three points, or one that names a point the model does not have;
 * a model whose sphere is not in the picture, a point beyond one of its edges or planes (the game then takes other routines); the
 * library's pointers and mode, the list's next place, the stack not as they always are; anything read that lies over a word written; a
 * watched code line under a word to write; FPSCR.PR or SZ; too few instructions left. */

#define PM_PC 0x8C6214B4u
#define PM_LOOP_PC 0x8C611116u   /* its loop over the points */
#define PM_POINTS 1024u
#define PM_SETS 8u
#define PM_STRIPS 256u
#define PM_CORNERS 4096u        /* of all strips of the sets together */
#define PM_AT 0x8C7AC820u       /* the points on the screen: normal, edges, x, y, 1/z, a word that nobody writes */
#define PM_MUL 0x8C8E9E60u      /* the view */
#define PM_COL 0x8C8EA2E0u      /* +16 the colour, alpha first, +32 the shine; +64 the light's matrix */
#define PM_UNDER 364u           /* bytes under r15 that the call writes or keeps */
#define PM_KIND 0x02100010u     /* what the polygon is begun as */

/* n bytes from a on: in main RAM on 4 bytes, above the stack, clear of what the call writes (the points, the library, its colours) */
TR_INLINE int pm_in(const u32 a, const u32 n, const u32 stack, const u32 od, const u32 bytes) {
    const u32 o = a & (RAM_SIZE - 1u);
    return tr_in(a, n, stack, od, bytes) && (o + n <= PM_AT - 0x8C000000u || o >= PM_COL + 68u - 0x8C000000u || TR_PLANT(22));
}

TR_INLINE f32 pm_byte(const u8 *p) { return FCANON((f32)*p * 0x1.0101p-8f); }

TR_INLINE s32 pm_model(Sh4 *restrict c, const s32 left) {
    u32 *const r = c->r, *const fr = c->fr;
    const u32 S = r[15], model = r[4], so = S & (RAM_SIZE - 1u), F1 = S - 152u, F2 = S - 208u;
    u8 *const V = RT_BASE(RT_SP_VIEW), *const N = RT_HI(RT_SP_NEXT), *const L = RT_BASE(PM_COL);
    const u8 *const M = g_ram_arr + (model & (RAM_SIZE - 1u));
    if (UNLIKELY(!pm_in(model, 40u, so, 0x8B0000u, 0u))) return 0;
    const u32 nb = rt_r32(M + 8), sets = rt_r32(M + 20) & 0xFFFFu, mode = rt_r32(TR_V(RT_SP_MODE));
    if (UNLIKELY(nb - 1u >= PM_POINTS) || UNLIKELY(sets - 1u >= PM_SETS) || UNLIKELY((mode & 0x102u) != 0x100u)) return 0;
    /* the sets, and how much they can send */
    const u32 aset = rt_r32(M + 12), amat = rt_r32(M + 16), at = rt_r32(N + 8), od = at & (RAM_SIZE - 1u);
    if (UNLIKELY(!pm_in(aset, 24u * sets, so, 0x8B0000u, 0u))) return 0;
    const u8 *const Q = g_ram_arr + (aset & (RAM_SIZE - 1u));
    u32 total = 0, lo = RAM_SIZE, hi = 0;                    /* lo to hi: where the strips and the materials lie */
    for (u32 k = 0; k < sets; k++) {
        const u32 head = rt_r32(Q + 24u * k), ns = head >> 16, ap = rt_r32(Q + 24u * k + 4u);
        const u32 of = amat + 20u * (head & 0x3FFFu), om = of & (RAM_SIZE - 1u);
        if (UNLIKELY((head & 0xC000u) != 0xC000u) || UNLIKELY(!pm_in(of, 20u, so, 0x8B0000u, 0u))) return 0;
        const u32 flags = rt_r32(g_ram_arr + om + 16);      /* (what most of the others are declined for: first) */
        const u32 attr = mode & 4u ? (flags & rt_r32(TR_V(0x8C88F5A0u))) | rt_r32(TR_V(0x8C88F5A4u)) : flags;
        if (UNLIKELY((attr & 0x02700000u) != 0x02100000u) || UNLIKELY(ns - 1u >= PM_STRIPS)) return 0;
        const u32 room = 2u * (ns + PM_CORNERS);
        if (UNLIKELY(ap & 1u) || UNLIKELY(!pm_in(ap & ~3u, (room + 7u) & ~3u, so, 0x8B0000u, 0u))) return 0;
        const u16 *p = (const u16 *)(const void *)(g_ram_arr + (ap & (RAM_SIZE - 1u)));
        for (u32 s = 0; s < ns; s++) {
            const u32 n = *p & 0x7FFFu;
            total += n;
            if (UNLIKELY(n < 3u) || UNLIKELY(total > PM_CORNERS)) return 0;
            p += n + 1u;
        }
        const u32 os = ap & (RAM_SIZE - 1u), oe = (u32)((const u8 *)p - g_ram_arr);
        if (om < lo) lo = om;
        if (os < lo) lo = os;
        if (om + 20u > hi) hi = om + 20u;
        if (oe > hi) hi = oe;
    }
    const u32 bytes = 32u * sets + 64u * total;           /* (a triangle sends two at the most, one more in all) */
    if (UNLIKELY(tr_ready(c, V, N + 8, S - PM_UNDER, PM_UNDER, bytes) != at) || UNLIKELY(od < PM_COL + 68u - 0x8C000000u) ||
        UNLIKELY(lo < od + bytes && od < hi && !TR_PLANT(31)) ||
        NOFIT(left < (s32)(1700u + 400u * sets + 60u * nb + 110u * total))) return 0;
    const u32 apt = rt_r32(M), anor = rt_r32(M + 4), abase = rt_r32(TR_V(0x8C88F58Cu)), alight = rt_r32(L + 64);
    if (UNLIKELY(!anor) || UNLIKELY(abase != PM_AT) || UNLIKELY(rt_r32(TR_V(0x8C88F590u)) < nb) ||
        UNLIKELY(!pm_in(apt, 12u * nb + 12u, so, od, bytes)) || UNLIKELY(!pm_in(anor, 12u * nb, so, od, bytes)) ||
        UNLIKELY(!pm_in(alight, 304u, so, od, bytes)) || UNLIKELY(!pm_in(model, 40u, so, od, bytes)) ||
        UNLIKELY(!pm_in(aset, 24u * sets, so, od, bytes))) return 0;
    const u8 *const W = g_code_line + (0x88F580u >> 5);
    if (UNLIKELY(W[0] | W[(0x890160u - 0x88F580u) >> 5] | W[(0x890180u - 0x88F580u) >> 5] | W[(0x8901A0u - 0x88F580u) >> 5] |
                 W[(0x8EA2E0u - 0x88F580u) >> 5] | W[(0x8EA300u - 0x88F580u) >> 5]) && !TR_PLANT(23)) return 0;
    if (UNLIKELY(!ram_unwatched_w((PM_AT & (RAM_SIZE - 1u)) >> 5, nb)) && !TR_PLANT(24)) return 0;

    /* is its sphere in the picture (0x8C6113E0) */
    const f32 near = rt_f32a(V + 44), far = rt_f32a(V + 48), dist = rt_f32a(V), midx = rt_f32a(V + 12), midy = rt_f32a(V + 16);
    const f32 sx = FCANON(dist * rt_f32a(V + 52)), sy = FCANON(dist * rt_f32a(V + 56));
    const f32 left_ = rt_f32a(V + 28), top_ = rt_f32a(V + 32), right_ = rt_f32a(V + 36), bottom_ = rt_f32a(V + 40);
    const f32 radius = rt_f32a(M + 36);
    f32 cx, cy, cz, high;
    {
        const f32 a = rt_f32a(M + 24), b = rt_f32a(M + 28), d = rt_f32a(M + 32);
        cx = TR_ROW(c->xf, 0, a, b, d); cy = TR_ROW(c->xf, 1, a, b, d); cz = TR_ROW(c->xf, 2, a, b, d);
        const f32 back = FCANON(cz + radius);
        if (UNLIKELY(!(back > near)) || UNLIKELY(FCANON(cz - radius) > far)) return 0;
        const f32 iz = FCANON(1.0f / back);
        high = FCANON(cy + radius);
        if (UNLIKELY(left_ > FCANON(iz * FCANON(sx * FCANON(cx + radius)) + midx)) || UNLIKELY(FCANON(iz * FCANON(sx * FCANON(cx - radius)) + midx) > right_) ||
            UNLIKELY(top_ > FCANON(iz * FCANON(sy * high) + midy)) || UNLIKELY(FCANON(iz * FCANON(sy * FCANON(cy - radius)) + midy) > bottom_)) return 0;
    }
    /* From here on a model may be given up late: points and words of the list are in place then, and nothing else */
#define PM_LATE do { if (TR_PLANT(33)) rt_w32(g_ram_arr + od + bytes + 64u, 1); return 0; } while (0)
    /* the points (0x8C611116) */
    u8 *const at0 = RT_HI(PM_AT);
    {
        const u8 *p = g_ram_arr + (apt & (RAM_SIZE - 1u)), *q = g_ram_arr + (anor & (RAM_SIZE - 1u));
        const f32 m0 = u2f(c->xf[0]), m1 = u2f(c->xf[1]), m2 = u2f(c->xf[2]), m4 = u2f(c->xf[4]), m5 = u2f(c->xf[5]), m6 = u2f(c->xf[6]);
        const f32 m8 = u2f(c->xf[8]), m9 = u2f(c->xf[9]), m10 = u2f(c->xf[10]), m12 = u2f(c->xf[12]), m13 = u2f(c->xf[13]), m14 = u2f(c->xf[14]);
        const u32 keep[2] = {g_sq[7], g_sq[15]};
        u8 *d = at0;
        for (u32 i = 0; i < nb; i++, p += 12, q += 12, d += 32) {
            const f32 a = rt_f32a(p), b = rt_f32a(p + 4), e = rt_f32a(p + 8);
            const f32 z = FCANON(m2 * a + m6 * b + m10 * e + m14);
            if (UNLIKELY(near > z)) PM_LATE;
            const f32 iz = FCANON(1.0f / sqrtf(FCANON(z * z)));
            const f32 x = FCANON(FCANON(FCANON(FCANON(m0 * a + m4 * b + m8 * e + m12) * sx) * iz) + midx);
            const f32 y = FCANON(FCANON(FCANON(FCANON(m1 * a + m5 * b + m9 * e + m13) * sy) * iz) + midy);
            if (UNLIKELY(y > bottom_) || UNLIKELY(top_ > y) || UNLIKELY(x > right_) || UNLIKELY(left_ > x) || UNLIKELY(z > far)) PM_LATE;
            const u32 n0 = rt_r32(q), n1 = rt_r32(q + 4), n2 = rt_r32(q + 8);
            rt_w32(d, n0); rt_w32(d + 4, n1); rt_w32(d + 8, n2); rt_w32(d + 12, 0);
            rt_wf(d + 16, x); rt_wf(d + 20, y); rt_wf(d + 24, iz); rt_w32(d + 28, keep[(i + (PM_AT >> 5)) & 1u]);
        }
    }
    /* the sets: a header each, then the triangles that face the camera */
    const u8 *const St = TR_V(RT_STATE_AT + 0x90u);
    TrHead h = {rt_r32(St), rt_r32(St + 4), rt_r32(St + 8), rt_r32(St + 12), PM_KIND};
    u32 queue[16];                                          /* the two halves of the queue as the points leave them */
    u32 cost = 0, stores = 0, over = 0, sent = 0, heads = 0, attr = 0, ap = 0, amt = 0, before = ~0u, id = 0;
    memcpy(queue, g_sq, sizeof queue);
    rt_words8((u8 *)(queue + 8u * ((nb - 1u + (PM_AT >> 5)) & 1u)), at0 + 32u * (nb - 1u));
    if (nb > 1u) rt_words8((u8 *)(queue + 8u * ((nb - 2u + (PM_AT >> 5)) & 1u)), at0 + 32u * (nb - 2u));
    u8 *const d0 = g_ram_arr + od, *d = d0;
    u32 col[4] = {0, 0, 0, 0}, shine[3] = {0, 0, 0}, power = 0;
    const u8 *A = at0, *B = at0, *C = at0, *shown = NULL;   /* the last triangle's corners, and the corner sent last */
    int hit = 0;                                            /* did it send a corner */
    f32 side = 0;
    u32 open = 0, alpha = 0, named = 0, runs = 0, all_named = 0, all_counted = 0, begun = TR_BEGIN, fpul = c->fpul;
    for (u32 k = 0; k < sets; k++) {
        const u32 head = rt_r32(Q + 24u * k), ns = head >> 16;
        ap = rt_r32(Q + 24u * k + 4u);
        id = head & 0x3FFFu;
        cost += 7u;
        if (k) cost += 5u;
        if (k && id == before && !TR_PLANT(25)) { cost += 4u; stores += 1u; begun = 0x8C6068E4u; }
        else {
            before = id;
            begun = TR_BEGIN;
            amt = amat + 20u * id;
            const u8 *const m = g_ram_arr + (amt & (RAM_SIZE - 1u));
            attr = rt_r32(m + 16);
            cost += 16u + 6u + 29u + 7u + 33u + 9u + 9u + 4u + 3u + 35u + 2u + 3u + 2u + 34u + 5u;
            stores += 1u + 4u + 5u + 1u + 6u + 6u + 10u;
            if (mode & 4u) { attr = (attr & rt_r32(TR_V(0x8C88F5A0u))) | rt_r32(TR_V(0x8C88F5A4u)); cost += 9u; stores += 2u; }
            const u8 *const own = TR_V(RT_SP_COLOUR);
            if (mode & 16u) { memcpy(col, own, 16); cost += 15u; stores += 4u; }
            else {
                f32 v[4] = {pm_byte(m + 3), pm_byte(m + 2), pm_byte(m + 1), pm_byte(m)};
                cost += 3u;
                if (mode & 32u && !TR_PLANT(26)) {
                    v[0] = FCANON(v[0] + rt_f32a(own)); v[1] = FCANON(v[1] + rt_f32a(own + 4));
                    v[2] = FCANON(v[2] + rt_f32a(own + 8)); v[3] = FCANON(v[3] + rt_f32a(own + 12));
                }
                if (mode & 32u) { cost += 25u; stores += 4u; }
                memcpy(col, v, 16);
            }
            shine[0] = f2u(pm_byte(m + 6)); shine[1] = f2u(pm_byte(m + 5)); shine[2] = f2u(pm_byte(m + 4));
            power = rt_r32(m + 8);
            fpul = m[4];
            h.p2 = (h.p2 & 0x03F800FFu) | (attr & 0xFC07FF00u);
            h.p0 = (h.p0 & 0xFDFFFF00u) | (PM_KIND & 0x020000FFu);
            h.p2 = (h.p2 & 0xFFE7FFFFu) | (PM_KIND & 0x00180000u);
            /* (three words written; the others are what this half of the queue sent last) */
            const u8 *const q = d - d0 >= 64 && !TR_PLANT(30) ? d - 64 : (const u8 *)(queue + 8u * (((at + (u32)(d - d0)) >> 5) & 1u));
            rt_words8(d, q);
            rt_w32(d, h.p0); rt_w32(d + 4, h.p1); rt_w32(d + 8, h.p2);
            d += 32;
            heads++;
        }
        cost += 4u + 3u + 27u + 3u + (attr & 0x01000000u ? 3u : 0u) + 4u + 17u + 3u + 3u + 3u + 2u + 18u + 15u + 2u + 13u;
        cost += 25u + 14u + 2u + 2u + 3u + 9u + 4u + 5u + (k + 1u < sets ? 3u : 0u);
        cost += 41u * ns + 2u * (ns - 1u);
        stores += 7u + 1u + 4u + 10u + 4u + 4u * ns + 2u + 2u;
        const u16 *p = (const u16 *)(const void *)(g_ram_arr + (ap & (RAM_SIZE - 1u)));
        const u32 c0 = col[0], c1 = col[1], c2 = col[2], c3 = col[3];
#define PM_CORNER(word, from) do { \
        const u32 w1_ = rt_r32((from) + 16), w2_ = rt_r32((from) + 20), w3_ = rt_r32((from) + 24); \
        rt_w32(d, (word)); rt_w32(d + 4, w1_); rt_w32(d + 8, w2_); rt_w32(d + 12, w3_); \
        rt_w32(d + 16, c0); rt_w32(d + 20, c1); rt_w32(d + 24, c2); rt_w32(d + 28, c3); \
        d += 32; \
    } while (0)
        u32 emits = 0, ends = 0, starts = 0, tris = 0, flips = 0;
        for (u32 s = 0; s < ns; s++) {
            const u32 word = *p++;
            u32 n = (word & 0x7FFFu) - 2u;
            tris += n;
            flips += word >> 15;
            side = word & 0x8000u && !TR_PLANT(27) ? -1.0f : 1.0f;
            const u32 i0 = p[0], i1 = p[1];
            p += 2;
            over |= (nb - 1u - i0) | (nb - 1u - i1);
            if (UNLIKELY(over >> 31)) PM_LATE;
            const u8 *a = at0 + 32u * i0, *b = at0 + 32u * i1, *e;
            f32 ax = rt_f32a(a + 16), ay = rt_f32a(a + 20), bx = rt_f32a(b + 16), by = rt_f32a(b + 20);
            u32 on = 0;
            for (;;) {
                const u32 i2 = *p++;
                over |= nb - 1u - i2;
                if (UNLIKELY(over >> 31)) PM_LATE;
                e = at0 + 32u * i2;
                const f32 ex = rt_f32a(e + 16), ey = rt_f32a(e + 20);
                const f32 cross = FCANON(FCANON(FCANON(bx - ax) * FCANON(ey - by)) - FCANON(FCANON(by - ay) * FCANON(ex - bx)));
                if (TR_PLANT(28) ? 0.0f >= FCANON(cross * side) : 0.0f > FCANON(cross * side)) {
                    if (!on) { PM_CORNER(0xE0000000u, a); starts++; }
                    PM_CORNER(0xE0000000u, b);
                    on = 1; hit = 1; shown = b;
                } else {
                    hit = on;
                    if (on) { PM_CORNER(0xF0000000u, b); ends++; shown = b; }
                    on = 0;
                }
                side = -side;
                A = a; B = b; C = e;
                if (!--n) break;
                a = b; b = e; ax = bx; ay = by; bx = ex; by = ey;
            }
            open = on;
            if (on) { PM_CORNER(0xF0000000u, e); emits++; shown = e; }
        }
        /* (every corner of an open run but its first and last stands for a triangle that is seen) */
        const u32 corners = (u32)(d - d0) / 32u - sent - heads;
        sent += corners;
        if (corners) alpha = c0;
        runs = 32u * (corners + starts);
        named = tris + 2u * ns;
        all_named += named;
        all_counted += corners + starts;
        /* tris: 30 + 14 each; seen: 3 + 18, the first of a run 17 more; not seen: 3, and 26 that ends a run */
        const u32 seen = corners - starts - ends - emits;
        cost += 47u * tris + 18u * seen + 17u * starts + 26u * ends + 24u * emits + 7u * flips;
        stores += tris + 16u * corners + ends + emits + flips;
    }
    c->fpul = fpul;
    /* what the way of a call without light leaves */
    const u8 *const m = RT_HI(PM_MUL), *const l = g_ram_arr + (alight & (RAM_SIZE - 1u));
    u8 *const st = RT_HI(S), *const f1 = st - 152, *const f2 = st - 208;
    f32 turn[3][3];
#define PM_M(i) rt_f32a(m + 4u * (i))
#define PM_L(i) rt_f32a(l + 4u * (i))
#define PM_SUM(a, b, c, d, e, f) FCANON(PM_M(e) * PM_L(f) + FCANON(PM_M(c) * PM_L(d) + FCANON(PM_M(a) * PM_L(b))))
    turn[0][0] = PM_SUM(8, 2, 4, 1, 0, 0); turn[0][1] = PM_SUM(9, 2, 5, 1, 1, 0); turn[0][2] = PM_SUM(10, 2, 6, 1, 2, 0);
    turn[1][0] = PM_SUM(8, 6, 4, 5, 0, 4); turn[1][1] = PM_SUM(5, 5, 1, 4, 9, 6); turn[1][2] = PM_SUM(6, 5, 2, 4, 10, 6);
    turn[2][0] = PM_SUM(8, 10, 4, 9, 0, 8); turn[2][1] = PM_SUM(5, 9, 1, 8, 9, 10); turn[2][2] = PM_SUM(6, 9, 2, 8, 10, 10);
    f32 v[3];
    for (u32 i = 0; i < 3; i++) {
        v[i] = FCANON(PM_L(21) * turn[2][i] + FCANON(PM_L(19) * turn[0][i] + FCANON(turn[1][i] * PM_L(20))));
        rt_wf(TR_V(0x8C89017Cu) + 4u * i, v[i]);
        for (u32 j = 0; j < 3; j++) rt_wf(f1 + 48u + 16u * i + 4u * j, turn[i][j]);
    }
    const u32 power_ = rt_r32(l + 300);
    rt_w32(TR_V(0x8C890194u), power_); rt_w32(TR_V(0x8C890198u), rt_r32(l + 296));
    {
        const f32 k = u2f(power_);
        const f32 a = FCANON(v[0] * u2f(c->xf[0]) + v[1] * u2f(c->xf[1]) + v[2] * u2f(c->xf[2]) + 0.0f * u2f(c->xf[3]));
        const f32 b = FCANON(v[0] * u2f(c->xf[4]) + v[1] * u2f(c->xf[5]) + v[2] * u2f(c->xf[6]) + 0.0f * u2f(c->xf[7]));
        const f32 e = FCANON(v[0] * u2f(c->xf[8]) + v[1] * u2f(c->xf[9]) + v[2] * u2f(c->xf[10]) + 0.0f * u2f(c->xf[11]));
        const f32 s = FCANON(FCANON(1.0f / sqrtf(FCANON(a * a + b * b + e * e + 0.0f * k))) * k);
        rt_wf(TR_V(0x8C890188u), FCANON(a * s)); rt_wf(TR_V(0x8C89018Cu), FCANON(b * s)); rt_wf(TR_V(0x8C890190u), FCANON(e * s));
    }
    /* the library's words */
    rt_w32(TR_V(0x8C88F594u), rt_r32(TR_V(0x8C88F594u)) + nb);
    rt_w32(TR_V(0x8C88F598u), rt_r32(TR_V(0x8C88F598u)) + all_named);
    rt_w32(TR_V(0x8C88F59Cu), rt_r32(TR_V(0x8C88F59Cu)) + all_counted);
    rt_w32(TR_V(0x8C890170u), attr); rt_w32(TR_V(0x8C890174u), 0); rt_w32(TR_V(0x8C890178u), rt_r32(TR_V(0x8C88F538u)));
    const u32 aq = aset + 24u * (sets - 1u);
    rt_w32(TR_V(0x8C89019Cu), aq); rt_wf(TR_V(0x8C8901A0u), sx); rt_wf(TR_V(0x8C8901A4u), sy);
    memcpy(L + 16, col, 16); rt_w32(L + 36, shine[0]); rt_w32(L + 40, shine[1]); rt_w32(L + 44, shine[2]); rt_w32(L + 48, power);
    memcpy(g_sq, queue, sizeof queue);
    tr_close(c, V, N, &h, 1u, at, at + (u32)(d - d0), d0, d);
    /* the stack, from the top: the calls down to the set's (0x8C6208E8) */
    rt_w32(st - 4, c->pr); rt_w32(st - 8, model); rt_w32(st - 12, r[8]);
    for (u32 i = 0; i < 6; i++) rt_w32(st - 16 - 4u * i, r[14 - i]);
    rt_w32(st - 40, 0x8C6214C8u);
    const u32 T = F1 + 48u;                                 /* (nine sums, and where each factor stood) */
    rt_w32(f1, alight + 36u); rt_w32(f1 + 4, alight + 40u); rt_w32(f1 + 8, T + 40u); rt_w32(f1 + 12, PM_MUL + 16u);
    rt_w32(f1 + 16, PM_MUL + 32u); rt_w32(f1 + 20, PM_MUL + 36u); rt_w32(f1 + 24, T + 16u); rt_w32(f1 + 28, T + 24u);
    rt_w32(f1 + 32, T + 32u); rt_w32(f1 + 36, T + 20u); rt_w32(f1 + 40, T + 4u); rt_w32(f1 + 44, T + 8u);
    rt_w32(f1 - 4, 0x8C617D74u); rt_w32(f1 - 8, model); rt_w32(f1 - 12, r[8]);
    rt_w32(f1 - 16, F1 + 48u); rt_w32(f1 - 20, PM_MUL + 8u); rt_w32(f1 - 24, PM_MUL + 40u); rt_w32(f1 - 28, PM_MUL + 24u);
    rt_w32(f1 - 32, PM_MUL + 4u); rt_w32(f1 - 36, alight + 32u); rt_w32(f1 - 40, fr[15]); rt_w32(f1 - 44, 0x8C62150Au);
    rt_w32(f2, sets);
    { const u16 w = (u16)id; memcpy(f2 + 4, &w, 2); }
    rt_w32(f2 + 8, attr & 0x03600000u);
    /* the last set's strips */
    rt_w32(f2 - 4, PM_COL); rt_w32(f2 - 8, amt); rt_w32(f2 - 12, aq); rt_w32(f2 - 16, id); rt_w32(f2 - 20, begun); rt_w32(f2 - 24, model);
    rt_w32(f2 - 28, 0x8C620CF8u);
    for (u32 i = 0; i < 4; i++) rt_w32(f2 - 32 - 4u * i, c->xf[i]);
    rt_w32(f2 - 48, PM_COL); rt_w32(f2 - 52, ap); rt_w32(f2 - 56, 0); rt_w32(f2 - 60, 0x8C88F598u); rt_w32(f2 - 64, begun); rt_w32(f2 - 68, PM_COL);
    rt_w32(f2 - 72, 0x3B808080u); rt_w32(f2 - 76, fr[14]); rt_w32(f2 - 80, fr[13]); rt_w32(f2 - 84, 0x8C62032Eu);
    rt_w32(f2 - 88, 0); rt_w32(f2 - 92, runs); rt_w32(f2 - 96, named); rt_w32(f2 - 100, 0);
    /* and under them the points' */
    rt_wf(f2 - 104, cx); rt_w32(f2 - 108, model); rt_w32(f2 - 112, fr[15]); rt_wf(f2 - 116, high); rt_w32(f2 - 120, fr[13]); rt_w32(f2 - 124, fr[12]);
    rt_w32(f2 - 128, RT_SP_VIEW); rt_w32(f2 - 132, 0x8C890178u); rt_w32(f2 - 136, r[8]); rt_w32(f2 - 140, F2 - 92u);
    /* the floats */
    {
        const f32 bx = rt_f32a(B + 16), by = rt_f32a(B + 20), ay = rt_f32a(A + 20), ex = rt_f32a(C + 16), across = FCANON(ex - bx);
        rt_wf((u8 *)&fr[1], across); rt_wf((u8 *)&fr[2], FCANON(FCANON(by - ay) * across)); fr[3] = 0;
        fr[4] = f2u(bx); fr[5] = f2u(by);
        if (shown) { fr[0] = alpha; fr[6] = rt_r32(shown + 24); fr[7] = rt_r32(shown + 28); }
        else {
            const u8 *const p = g_ram_arr + ((apt + 12u * nb) & (RAM_SIZE - 1u));
            const f32 a = rt_f32a(p), b = rt_f32a(p + 4), e = rt_f32a(p + 8);
            rt_wf((u8 *)&fr[0], TR_ROW(c->xf, 0, a, b, e)); rt_wf((u8 *)&fr[6], sx); rt_wf((u8 *)&fr[7], sy);
        }
        if (hit) { fr[1] = col[1]; fr[2] = col[2]; fr[3] = col[3]; }
        if (open) { fr[4] = rt_r32(shown + 16); fr[5] = rt_r32(shown + 20); }
        rt_wf((u8 *)&fr[8], near); rt_wf((u8 *)&fr[9], far); rt_wf((u8 *)&fr[10], left_); rt_wf((u8 *)&fr[11], right_);
    }
    r[1] = RT_SP_NEXT;
    cost += 5u + 41u + 5u + 250u + 8u + 16u + 4u + 8u + 42u + 6u + 20u + 6u + 41u + 4u + 4u + 4u + 12u + 53u + 23u + 6u;
    cost += 55u + 53u * nb - 1u + 12u + 2u + 4u + 3u + 3u + 14u + 7u + 2u + 4u + 5u + 3u + 10u + 5u + 9u + 5u + 35u + 6u + 4u;
    stores += 120u + 15u * nb;
    c->mem_stores += TR_PLANT(29) ? stores - 1u : stores;
    return (s32)cost;
}

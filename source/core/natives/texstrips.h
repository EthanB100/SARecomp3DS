/* The textured strip submit, once a call (g_nj_draw NJD_ONCE; docs/design/natives.md, "The strip submit, once a call").
 *
 * A mesh set's plain strips from the entry 0x8C037990 to the return, in one piece. ninja_native.c does the same work in
 * parts that know nothing of each other: the head, a question about the TA and the windows, the run of strips
 * (tx_fused, tx_ram_fused), the capture's own pass over the run (ta_strips), the tail. Each part reads the registers and
 * switches again, every strip asks again what cannot have changed, and a vertex is written into a buffer, read back, and
 * written three times more as corners of triangles. Here everything is asked at the start, and a vertex goes straight to
 * the places where it is needed.
 *
 * tx_once(c), at the entry, FPSCR.PR = SZ = 0: 1 when it has run the call to its end, or to where the slice ends (a
 * strip's head, 0x8C0379AC, or the return's three instructions); 0 with nothing done, or with the state at the head of a
 * strip that is not for it. Then the other form goes on from there, which can do everything.
 *
 * The state is the same either way, every register, count and byte of the game's memory; so are the captured triangles
 * and the state log's hash of what the TA got. What allows it:
 *  - nothing is pending, the set, the stack word and the lists lie in main RAM, every vertex and colour that a 16-bit
 *    index can name does too (as tx_fuse_ok asks), and the strip counter at gbr+68 lies in none of them: its stores are
 *    put together into one. Its line and the stack word's hold no watched code;
 *  - the strips go to the TA (both QACRs area 4, addresses in the polygon FIFO, ta_tris_open), or into a list in RAM (both
 *    area 3): then their place is clear of the counter's block (gbr+56 to gbr+87), and its lines hold no watched code. It
 *    may lie over the lists, the vertices and the stack word: every read there comes where the game's own does, a
 *    vertex's before its own store and after the stores of the one before it;
 *  - one number says how many vertices fit all of this (room), so a strip asks once, not five times.
 *
 * Counted as the segments count: 14 instructions at the start, 10 (one more for a count from the list, three with its bit
 * 15) and 30 a vertex for a strip, 3 at the end; stores: the push, 2 a strip, 8 a vertex into a list in RAM.
 *
 * The environment-mapped sets, strips of fewer than three vertices, what a model outside the picture would send to the TA
 * (offscreen.h) and the measuring key draw_skip stay with the other form.
 *
 * NJ_PLANT(5..10, 16..20): the planted faults of tests/texstrips_check.c and tests/njdraw_check.c. */

#define TX_GBR   0x8C8FFE00u    /* the game's */
#define TX_CNT   (TX_GBR + 68u)
#define TX_SCALE 0x8C038F10u    /* the texture coordinates' scale */
#define TX_OFF(a) ((a) & (RAM_SIZE - 1))
#if DRAW_SKIP_BUILT
#define TX_SKIPPED (g_draw_skip & DRAW_SKIP_STRIPS)
#else
#define TX_SKIPPED 0
#endif

/* n bytes from the 4-aligned address a on, in main RAM */
static inline int tx_in(u32 a, u32 n) { return MEM_RAM(a) && !(a & 3u) && TX_OFF(a) <= RAM_SIZE - n; }

/* Where the vertices of a set come from, and what goes from strip to strip. */
typedef struct TxSrc {
    const u8 *ip, *up;      /* the next index and the next pair of texture coordinates */
    const u8 *pv, *pc;      /* the vertex buffer (16 bytes a point: x, y, 1/z, colour) and the offset colours (4) */
    f32 scale;
} TxSrc;

#if defined(__arm__) && !defined(TX_PLAIN_C)
#define TX_ASM 1
#else
#define TX_ASM 0
#endif

static inline f32 tx_uv(const u8 *p, f32 scale) { return FCANON((f32)ram_rds(p) * scale); }
#if !TX_ASM
/* one vertex's seven words: a PvrVert */
typedef struct __attribute__((may_alias)) { u32 w[7]; } TxVert;
#endif

/* The triangles of a strip of n >= 3 vertices, to q; returns where the next strip's begin. Triangle t is the vertices
 * t, t + 1, t + 2, the first two the other way round when t is odd. So vertex k is wanted in the slots 3k - 4, 3k - 3 and 3k
 * when k is even, in 3k - 4, 3k - 2 and 3k + 1 when it is odd: the last corner of one triangle, then one of the first two
 * of the next two. The last vertices of a strip are written past its end too, where the next strip's come (ta.h
 * ta_tris_open).
 *
 * *u, *v: vertex 0's texture coordinates, made before; left are those of the vertex after the last, s->up past them. They
 * are always made one vertex ahead, or the ARM11 would wait some 16 cycles for the multiplication at every vertex.
 * *lo, *span: the depth range (ta.h TaTris), its bits held as floats: every core register is in use. */
static inline __attribute__((always_inline)) u32 *tx_tris(u32 *q, TxSrc *s, u32 n, f32 *u, f32 *v, f32 *lo, f32 *span) {
#if TX_ASM
    const u8 *ip = s->ip, *up = s->up;
    n -= 2;
    register f32 u_ __asm__("s0") = *u;
    register f32 v_ __asm__("s1") = *v;
    register f32 lo_ __asm__("s8") = *lo;
    register f32 span_ __asm__("s9") = *span;
    register f32 zmax_ __asm__("s10") = u2f(TA_Z_MAX - TA_Z_MIN);
    register f32 scale_ __asm__("s15") = s->scale;
/* the vertex into r0-r6; the next one's coordinates loaded and on their way */
#define TX_NEXT \
        "ldrsh r6, [%[ip]], #2\n\t" \
        "ldrsh lr, [%[up]], #2\n\t" \
        "add r5, %[pv], r6, lsl #4\n\t" \
        "ldr r6, [%[pc], r6, lsl #2]\n\t" \
        "vmov r3, r4, s0, s1\n\t" \
        "vmov s0, lr\n\t" \
        "ldmia r5, {r0, r1, r2, r5}\n\t" \
        "ldrsh lr, [%[up]], #2\n\t" \
        "vcvt.f32.s32 s0, s0\n\t" \
        "vmov s1, lr\n\t" \
        "vcvt.f32.s32 s1, s1\n\t"
#define TX_MUL "vmul.f32 s0, s0, s15\n\t" "vmul.f32 s1, s1, s15\n\t"
#define TX_DEPTH "vmov r0, r1, s8, s9\n\t" "sub r3, r2, r0\n\t" "cmp r3, r1\n\t" "blhi 9f\n\t"
    __asm__(TX_NEXT                         /* vertex 0: slot 0 */
        "stmia %[q]!, {r0-r6}\n\t"
        TX_MUL TX_DEPTH
        TX_NEXT                             /* vertex 1: slots 1 and 4 */
        "stmia %[q], {r0-r6}\n\t"
        "add %[q], %[q], #84\n\t"
        TX_MUL
        "stmia %[q], {r0-r6}\n\t"
        TX_DEPTH
        "1:\n\t"
        TX_NEXT                             /* an even one k, q at slot 3k - 2 */
        "stmdb %[q]!, {r0-r6}\n\t"
        "stmdb %[q], {r0-r6}\n\t"
        "add %[q], %[q], #84\n\t"
        TX_MUL
        "stmia %[q], {r0-r6}\n\t"
        TX_DEPTH
        "subs %[n], %[n], #1\n\t"
        "beq 2f\n\t"
        TX_NEXT                             /* an odd one k, q at slot 3k - 3 */
        "stmdb %[q], {r0-r6}\n\t"
        "add %[q], %[q], #28\n\t"
        "stmia %[q], {r0-r6}\n\t"
        "add %[q], %[q], #84\n\t"
        TX_MUL
        "stmia %[q], {r0-r6}\n\t"
        TX_DEPTH
        "subs %[n], %[n], #1\n\t"
        "bne 1b\n\t"
        "sub %[q], %[q], #28\n\t"
        "2:\n\t"
        "sub %[q], %[q], #84\n\t"
        "b 3f\n\t"
        "9:\n\t"                            /* r2 lies outside the range r0, r1: wider, if it counts */
        "sub r3, r2, #0x00800000\n\t"
        "vmov r4, s10\n\t"
        "cmp r3, r4\n\t"
        "bxhi lr\n\t"
        "add r1, r1, r0\n\t"
        "cmp r2, r0\n\t"
        "movlo r0, r2\n\t"
        "cmp r2, r1\n\t"
        "movhi r1, r2\n\t"
        "sub r1, r1, r0\n\t"
        "vmov s8, s9, r0, r1\n\t"
        "bx lr\n\t"
        "3:"
        : [q] "+r"(q), [ip] "+r"(ip), [up] "+r"(up), [n] "+r"(n), "+t"(u_), "+t"(v_), "+t"(lo_), "+t"(span_)
        : [pv] "r"(s->pv), [pc] "r"(s->pc), "t"(zmax_), "t"(scale_)
        : "r0", "r1", "r2", "r3", "r4", "r5", "r6", "lr", "cc", "memory");
#undef TX_NEXT
#undef TX_MUL
#undef TX_DEPTH
    s->ip = ip;
    s->up = up;
    *u = u_;
    *v = v_;
    *lo = lo_;
    *span = span_;
    return q;
#else
    TxVert *const o = (TxVert *)q;
    u32 a = f2u(*lo), d = f2u(*span);
    for (u32 k = 0; k < n; k++) {
        const s32 ix = ram_rds(s->ip);
        const u8 *const e = s->pv + 16 * ix;
        TxVert t;
        t.w[0] = ram_rdw(e); t.w[1] = ram_rdw(e + 4); t.w[2] = ram_rdw(e + 8);
        t.w[3] = f2u(*u); t.w[4] = f2u(*v);
        t.w[5] = ram_rdw(e + 12); t.w[6] = ram_rdw(s->pc + 4 * ix);
        s->ip += 2;
        *u = tx_uv(s->up, s->scale);
        *v = tx_uv(s->up + 2, s->scale);
        s->up += 4;
        if (k >= 2) o[3 * k - 4] = t;
        if (k & 1) { o[3 * k - 2] = t; o[3 * k + 1] = t; }
        else { if (k) o[3 * k - 3] = t; o[3 * k] = t; }
        const u32 z = t.w[2];
        if (z - a > d && z - TA_Z_MIN <= TA_Z_MAX - TA_Z_MIN && !(NJ_PLANT(5) && k == 0)) {
            const u32 b = a + d > z ? a + d : z;     /* a range with nothing in it: 0xFFFFFFFF + 1 */
            if (z < a) a = z;
            d = b - a;
        }
    }
    *lo = u2f(a);
    *span = u2f(d);
    return q + 21 * (n - 2u);
#endif
}

/* The vertex parameters of a strip of n vertices, to q (32 bytes each, in program order: a vertex's reads, then its
 * stores); returns the place after them. *last: the last vertex's v as the game reads it. */
static inline __attribute__((always_inline)) u32 *tx_verts(u32 *q, TxSrc *s, u32 n, s32 *last) {
#if TX_ASM
    const u8 *ip = s->ip, *up = s->up;
    register f32 scale_ __asm__("s15") = s->scale;
    __asm__(
        "mov r0, #0xE0000000\n\t"
        "1:\n\t"
        "ldrsh r6, [%[up]], #2\n\t"
        "ldrsh lr, [%[up]], #2\n\t"
        "ldrsh r5, [%[ip]], #2\n\t"
        "vmov s0, s1, r6, lr\n\t"
        "add r4, %[pv], r5, lsl #4\n\t"
        "vcvt.f32.s32 s0, s0\n\t"
        "vcvt.f32.s32 s1, s1\n\t"
        "ldr r5, [%[pc], r5, lsl #2]\n\t"
        "ldmia r4, {r1, r2, r3, r4}\n\t"
        "vmul.f32 s0, s0, s15\n\t"
        "vmul.f32 s1, s1, s15\n\t"
        "stmia %[q]!, {r0-r3}\n\t"
        "subs %[n], %[n], #1\n\t"
        "vstmia %[q]!, {s0, s1}\n\t"
        "stmia %[q]!, {r4, r5}\n\t"
        "bne 1b\n\t"
        "mov %[n], lr"
        : [q] "+r"(q), [ip] "+r"(ip), [up] "+r"(up), [n] "+r"(n)
        : [pv] "r"(s->pv), [pc] "r"(s->pc), "t"(scale_)
        : "r0", "r1", "r2", "r3", "r4", "r5", "r6", "lr", "s0", "s1", "cc", "memory");
    s->ip = ip;
    s->up = up;
    *last = (s32)n;
#else
    for (; n; n--, q += 8, s->ip += 2, s->up += 4) {
        const s32 ix = ram_rds(s->ip);
        const u8 *const e = s->pv + 16 * ix;
        const u32 w1 = ram_rdw(e), w2 = ram_rdw(e + 4), w3 = ram_rdw(e + 8), w6 = ram_rdw(e + 12), w7 = ram_rdw(s->pc + 4 * ix);
        const f32 u = tx_uv(s->up, s->scale), v = tx_uv(s->up + 2, s->scale);
        *last = ram_rds(s->up + 2);
        u32a *const o = (u32a *)q;
        o[0] = 0xE0000000u; o[1] = w1; o[2] = w2; o[3] = w3; o[4] = f2u(u); o[5] = f2u(v); o[6] = w6; o[7] = w7;
    }
#endif
    q[-8] = 0xF0000000u;                        /* the strip's end */
    return q;
}

/* The state log's hash of what the TA got (ta.h ta_tris_hash), the strips' lengths read again from the list. */
static __attribute__((noinline, cold)) void tx_hash(const u32 *o, const u8 *ip, u32 fixed, u32 ns) {
    for (; ns; ns--) {
        u32 m = fixed;
        if (!fixed) { m = (u32)ram_rds(ip) & 0x7FFFu; ip += 2; }
        ta_tris_hash(o, m);
        ip += 2u * m;
        o += 21u * (m - 2u);
    }
}

static inline __attribute__((always_inline)) int tx_once(Sh4 *restrict c) {
    enum { RAMLIST, TRIS, STRIPS } to;
    u32 *const r = c->r;
    u8 *const g = MEM_RAM_PTR(TX_GBR);
    const u32 co = TX_OFF(TX_CNT), set = r[2], sp = r[15] - 4u, a0 = r[14];
    const s32 left0 = c->slice_left;
    s32 left = left0 - 14;
    if (NOFIT(left < 0) || c->gbr != TX_GBR || (r[6] & 0x00400000u) || (a0 & 0xFC00001Fu) != 0xE0000000u || c->irq_dirty ||
        !tx_in(set, 24) || !tx_in(sp, 4) || co - TX_OFF(set) < 24u || !TXF_ENABLED || TX_SKIPPED || TEST_EXIT())
        return 0;
    const u32 area = (sh4_qacr(0) >> 2) & 7u;
    if (((sh4_qacr(1) >> 2) & 7u) != area || (g_code_line[TX_OFF(sp) >> 5] | (NJ_PLANT(19) ? 0 : g_code_line[co >> 5]))) return 0;
    u8 *const stack = MEM_RAM_PTR(sp);
    ram_wrw(stack, r[3]);                       /* the push: the other form's first act too, so it may stand */

    const u8 *const ms = MEM_RAM_PTR(set);
    const u32 vb = ram_rdw(g + 60), tab = ram_rdw(g + 56), fixed = ram_rdw(g + 84), mi = ram_rdw(ms + 4), mu = ram_rdw(ms + 20);
    const u32 vo = TX_OFF(vb) - 0x80000u, to_ = TX_OFF(tab) - 0x20000u, io = TX_OFF(mi), uo = TX_OFF(mu);
    const s32 ns0 = ram_rds(ms + 2);
    if (ns0 < 1 || !MEM_RAM(vb) || !MEM_RAM(tab) || !MEM_RAM(mi) || !MEM_RAM(mu) || ((vb | tab) & 3u) || ((mi | mu) & 1u) ||
        vo > RAM_SIZE - 0x100000u || to_ > RAM_SIZE - 0x40000u || ((co - vo < 0x100000u || co - to_ < 0x40000u) && !NJ_PLANT(20)))
        return 0;

    /* the vertices that fit: the strips' place, then the two lists (at least three indices to a count word), which end
     * before the counter when they begin before it */
    u32 *q, *len = NULL, room;
    const u32 iend = io < co + 4u && !NJ_PLANT(17) ? co : RAM_SIZE, uend = uo < co + 4u && !NJ_PLANT(18) ? co : RAM_SIZE;
    TaTris t;
    if (area == 4) {
        if (!TA_DIRECT || (a0 & 0x01800000u) || g_nj_out.on) return 0;     /* a model outside the picture: tx_out (offscreen.h) */
        const int k = ta_tris_open(&t);
        if (!k) return 0;
        to = k == 1 ? TRIS : STRIPS;
        q = t.o;
        len = t.len;
        room = (0x00800000u - (a0 & 0x007FFFFFu)) >> 5;
        if (t.room < room) room = t.room;
    } else {
        const u32 off = a0 & 0x00FFFFE0u, g0 = TX_OFF(TX_GBR) + 32u;    /* gbr+56 to gbr+87: two lines from g0 on */
        const u32 end = off < g0 ? g0 : RAM_SIZE - 96u;     /* ram_unwatched_w looks up to three lines further */
        if (area != 3 || !(g_nj_draw & NJD_TXRAM) || off - g0 < 64u || off >= end) return 0;
        to = RAMLIST;
        q = (u32 *)(g_ram_arr + off);
        room = (end - off) >> 5;
    }
    if (((iend - io) >> 3) * 3u < room) room = ((iend - io) >> 3) * 3u;
    if ((uend - uo) >> 2 < room) room = (uend - uo) >> 2;

    TxSrc s = {g_ram_arr + io, g_ram_arr + uo, g_ram_arr + TX_OFF(vb), g_ram_arr + TX_OFF(tab), ram_rdf(MEM_RAM_PTR(TX_SCALE))};
    f32 u = 0, v = 0, lo = 0, span = 0;
    if (to == TRIS) {
        lo = u2f(t.zlo);
        span = u2f(t.zspan);
        u = tx_uv(s.up, s.scale);
        v = tx_uv(s.up + 2, s.scale);
        s.up += 4;
    }
    const u32 room0 = room;
    u32 cnt = (u32)ns0, m = 0;                  /* the strips to go; the last strip's vertices */
    s32 last = 0;
    for (;;) {
        const u8 *const ip0 = s.ip;
        u32 n = fixed;
        s32 cost = 10;                          /* the count's 5, 6 or 8 instructions, and 5 */
        if (!fixed) {
            const s32 h = ram_rds(ip0);
            n = (u32)h & 0x7FFFu;
            cost = h < 0 ? 13 : 11;
        }
        if (n < 3 || n > room) break;
        cost += 30 * (s32)n;
        if (NOFIT(cost > left)) break;
        if (to == RAMLIST && !NJ_PLANT(10) && !ram_unwatched_w((u32)((u8 *)q - g_ram_arr) >> 5, n)) break;
        if (m && TEST_EXIT()) break;            /* test builds: hand some strips to the other form */
        s.ip = ip0 + (fixed ? 0 : 2);
        if (to == TRIS) q = tx_tris(q, &s, n, &u, &v, &lo, &span);
        else {
            if (to == STRIPS) *len++ = n;
            q = tx_verts(q, &s, n, &last);
        }
        m = n;
        room -= n;
        left -= cost;
        if (--cnt == 0) break;
    }
    if (!m) return 0;
    const u32 ns = (u32)ns0 - cnt, nv = room0 - room, r14 = a0 + 32u * nv, h1 = ((r14 - 32u) >> 2) & 8u;
    const u32 *const l1 = q - 7, *l0 = q - 15;  /* the words 1 to 7 of the last two vertices */
    if (to == TRIS) {
        l0 = q - ((m & 1u) || NJ_PLANT(8) ? 14 : 21);       /* in the last triangle */
        last = ram_rds(s.up - (NJ_PLANT(7) ? 2 : 6));
    }
    typedef struct __attribute__((may_alias)) { u32 w[7]; } Seven;
    g_sq[h1] = 0xF0000000u;
    *(Seven *)&g_sq[h1 + 1u] = *(const Seven *)l1;
    g_sq[h1 ^ 8u] = 0xE0000000u;
    *(Seven *)&g_sq[(h1 ^ 8u) + 1u] = *(const Seven *)l0;
    c->fr[0] = l1[0]; c->fr[1] = l1[1]; c->fr[2] = l1[2]; c->fr[3] = l1[5]; c->fr[4] = l1[6];
    c->fr[5] = l1[3]; c->fr[6] = l1[4];
    c->fr[11] = f2u(s.scale);
    c->fpul = (u32)last;
    if (!NJ_PLANT(6)) ram_wrw(g + 68, cnt);
    c->mem_stores += (NJ_PLANT(9) ? 0u : 1u) + 2u * ns + (to == RAMLIST ? 8u * nv : 0u);
    r[1] = mu + 4u * nv;
    r[8] = mi + (u32)(s.ip - (g_ram_arr + io));
    r[9] = vb;
    r[11] = 0xF0000000u;
    r[12] = 0;
    r[14] = r14;
    if (to == TRIS) {
        t.zlo = f2u(lo);
        t.zspan = f2u(span);
        if (UNLIKELY(g_state_extra)) tx_hash(t.o, g_ram_arr + io, fixed, ns);
        ta_tris_close(&t, nv, nv - 2u * ns);
    } else if (to == STRIPS) ta_strips((const u32 (*)[8])t.o, t.len, ns);
    DNX(DN(DN_TX_ONCE); DN_ADD(DN_TX_OSTRIP, ns); DN_ADD(DN_TX_OVERT, nv); DN_ADD(DN_TX_ORAM, to == RAMLIST ? ns : 0);)
    int done = cnt == 0;
    if (LIKELY(done && !NOFIT(left < 3))) {     /* mov.l @r15+,r3 ; rts ; mov r14,r0 */
        SET_T(c, 1);
        r[0] = r14;
        r[3] = NJ_PLANT(16) ? r[3] : ram_rdw(stack);
        c->pc = c->pr;
        left -= 3;
    } else {
        SET_T(c, done);
        r[0] = cnt;
        r[3] = tab;
        r[15] = sp;
        c->pc = done ? TX_EXIT : TX_STRIP;
    }
    c->slice_left = left;
    NATIVE_INSNS(c, left0 - left);
    return done | NOFIT(left < 19);             /* a strip's head and first vertex: too much for the other form as well */
}

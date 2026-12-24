/* The drawing work of a step that is not drawn (hidden.h): works out a row of the table (hidden_table.h). And the
 * inverse of a vertex weld that nobody reads. */
#include "core/natives/hidden.h"

#include "core/hw/mem.h"
#include "core/natives/native_common.h"
#include "core/natives/ninja_native.h" /* recomp_code_ok */

int g_hidden_on;
u32 g_hidden_left, g_hidden_ran, g_hidden_inv;
#ifndef __3DS__
int g_hidden_plant;
void (*g_hidden_trace)(const Sh4 *c, u32 op, const u32 *t);
#endif

/* the library's matrix stack: 128 levels of 64 bytes, how many there are, how many are in use, the next one */
#define MX_STACK 0x8C7EC820u
#define MX_BYTES 0x2000u
#define MX_MAX 0x8C88F5D8u
#define MX_DEPTH 0x8C88F5DCu
#define MX_SP 0x8C88F538u
/* the library's drawing context: the words that saving it writes, and where they come from (0x8C605CEC; putting it
 * back, 0x8C605D4A, writes the same values to where they came from) */
#define CTX_WORDS 0x8C890044u
#define CTX_A 0x8C88FBF4u           /* -> four words from +0x90 on */
#define CTX_B 0x8C88FC14u           /* -> five words */
#define CTX_FLAGS 0x8C88F56Cu

#define HID_NEST 24u                /* a tree's walk: calls within calls, so also matrix levels */
#define HID_NODES 4096u             /* and nodes in all: a list that ends nowhere is the game's to walk */
#define HID_FRAME 36u               /* the walk's frame */
#define HID_DEEP (256u + (HID_NEST + 1u) * HID_FRAME)   /* a piece writes no stack word farther below its r15, */
#define HID_UP 256u                                     /* and none farther above */
#define HID_NEAR 1024u              /* a check covers this many bytes either way (hiddentab.py Case.split) */

#define OFF(a) ((a) & (RAM_SIZE - 1))

static inline u32 rd32(u32 a) { u32 v; memcpy(&v, MEM_RAM_PTR(a), 4); return v; }
static inline u32 *words(u32 a) { return (u32 *)(void *)MEM_RAM_PTR(a); }
/* ram_unwatched for a few words, which lie in one line or two */
static inline int unwatched(u32 o, u32 n) {
    const u32 a = o >> 5, b = (o + n - 1) >> 5;
    if (b - a > 1) return ram_unwatched(o, n);
    return !(g_code_line[a] | g_code_line[b]);
}

/* ---- the table's rows for the programs in memory ---- */

int hidden_code_ok(void) {
    static u32 gen; /* no store into watched code since the last look: the answer stands */
    static u8 good;
    if (gen != g_cpu.code_gen || !gen) {
        good = g_hid_nmain != 0; /* (0: a build without the table) */
        for (u32 i = 0; i < g_hid_nmain && good; i++)
            good = (u8)recomp_code_ok(g_hid_main[i].lo, g_hid_main[i].bytes, g_hid_main[i].hash, &g_hid_main_epoch[i],
                                      &g_hid_main_ok[i]);
        gen = g_cpu.code_gen;
    }
    return good;
}

/* Is the code of a row's stage in memory? recomp_code_ok watches what it hashes. A range that did not match is hashed
 * here first, so that the rows of other stages, tried at every place, mark none of this one's words. */
static int stage_ok(const HidGroup *g) {
    for (u32 i = 0; i < g->count; i++) {
        const u32 m = g_hid_members[g->first + i];
        const HidCode *k = &g_hid_code[m];
        if (!(g_hid_ok[m] & 1)) {
            const u8 *p = MEM_RAM_PTR(k->lo);
            u32 h = 2166136261u;
            for (u32 n = 0; n < k->bytes; n++) h = (h ^ p[n]) * 16777619u;
            if (h != k->hash) return 0;
        }
        if (!recomp_code_ok(k->lo, k->bytes, k->hash, &g_hid_epoch[m], &g_hid_ok[m])) return 0;
    }
    return 1;
}

static const HidRow *find_row(u32 pr) {
    u32 lo = 0, hi = g_hid_nrows;
    while (lo < hi) {
        const u32 mid = (lo + hi) / 2;
        if (g_hid_rows[mid].ret < pr) lo = mid + 1;
        else hi = mid;
    }
    for (const HidRow *p = g_hid_rows + lo; p < g_hid_rows + g_hid_nrows && p->ret == pr; p++) {
        if (stage_ok(&g_hid_groups[p->group]) || HIDDEN_PLANT(4)) return p;
        while (p->levels & HID_MORE) p++;
    }
    return NULL;
}

_Alignas(32) HidPlace g_hid_place[256];

static inline HidPlace *place_of(const Sh4 *c) {
    const u32 pr = c->pr;
    HidPlace *const p = HID_PLACE(pr);
    if (UNLIKELY(p->pr != pr || p->gen != c->code_gen)) {
        p->row = find_row(pr);
        p->pr = pr;
        p->gen = c->code_gen;
        p->sp = 1; /* no stack pointer */
    }
    return p;
}

const HidRow *hidden_row(const Sh4 *c) { return place_of(c)->row; }

/* ---- what a piece writes: nothing that a row loads may lie there ---- */

/* n bytes at main RAM offset o; stack: r15's offset. Most of what is loaded lies behind the last of those words, or, for
 * the library's own state, between two of them, and the stack at the start of RAM */
static __attribute__((noinline)) int hid_apart(u32 o, u32 n, u32 stack) {
    static const struct { u32 lo, bytes; } k_area[] = {
        {OFF(MX_STACK), MX_BYTES}, {OFF(MX_DEPTH), 4}, {OFF(MX_SP), 4}, {OFF(CTX_WORDS), 36},
        {OFF(HID_WORD0), 4}, {OFF(HID_WORD1), 4},
    };
    if (o + n > stack - HID_DEEP && o < stack + HID_UP) return 0;
    if (o >= OFF(CTX_WORDS) + 36u || o + n <= OFF(HID_WORD0)) return 1;
    for (unsigned i = 0; i < sizeof k_area / sizeof k_area[0]; i++)
        if (o + n > k_area[i].lo && o < k_area[i].lo + k_area[i].bytes) return 0;
    return 1;
}
static inline int apart(u32 o, u32 n, u32 stack) {
    if (HIDDEN_PLANT(9)) return 1;
    if (LIKELY(stack < OFF(HID_WORD0) &&
               (o >= OFF(CTX_WORDS) + 36u || o - (OFF(MX_DEPTH) + 4u) <= OFF(CTX_WORDS) - n - (OFF(MX_DEPTH) + 4u)))) return 1;
    return hid_apart(o, n, stack);
}

/* n bytes at address a: main RAM, aligned, and nothing that the piece writes */
static inline int readable(u32 a, u32 n, u32 stack) {
    return !(a & 3) && ram_in(a, n) && apart(OFF(a), n, stack);
}

/* may words around the address a be loaded, HID_NEAR bytes either way? mask: a's bits that must be 0 */
static inline int near_ok(u32 a, u32 mask, u32 stack) {
    const u32 o = OFF(a);
    return !(a & mask) && MEM_RAM(a) && o - HID_NEAR <= RAM_SIZE - 2u * HID_NEAR && apart(o - HID_NEAR, 2u * HID_NEAR, stack);
}

/* ---- an object tree (0x8C036BC0) ----
 * The walk calls itself for a node's child and goes on with its sibling. A call saves r14-r8 and pr and keeps one word
 * of its own, a pointer into the node; the node's kind says which, whether the matrix is pushed, and where the call for
 * its child returns to. Nothing else of it stays. regs: r8-r14 and pr at the first call; o: r15's offset there; room:
 * the matrix levels left. */
static int walk(const u32 *regs, u32 node, u32 o, u32 room, u32 stack) {
    static const u32 k_ret[8] = {0x8C036CB6u, 0x8C036D20u, 0x8C036DACu, 0x8C036DE4u, 0x8C036E4Au, 0x8C036E98u,
                                 0x8C036EF0u, 0x8C036C34u};
    static const u8 k_part[8] = {32, 32, 32, 32, 20, 20, 8, 0};
    struct { u32 node, kind; } up[HID_NEST];
    u32 inner[8] = {HIDDEN_PLANT(6) ? 33 : 8, 32, HIDDEN_POP, HIDDEN_PUSH, 0x8C037098u, 16, 0, 0}; /* a call's in the walk */
    u32 nest = 0, nodes = 0;
    for (;;) { /* a call */
        if (!ram_unwatched(o - HID_FRAME, HID_FRAME) && !HIDDEN_PLANT(10)) return 0;
        u32 *f = (u32 *)(void *)(g_ram_arr + o);
        for (int i = 0; i < 7; i++) f[i - 7] = regs[i];
        f[-8] = regs[7];
        for (;;) { /* a node */
            if (++nodes > HID_NODES || !readable(node, 52, stack)) return 0;
            const u32 *n = words(node);
            u32 kind = n[0] & 7u;
            if (kind != 7) {
                if (!room) return 0;
                room--;
                f[-9] = node + k_part[kind];
            }
            if (!(n[0] & 16u)) {
                if (nest == HID_NEST) return 0;
                up[nest].node = node;
                up[nest].kind = kind;
                nest++;
                inner[6] = node;
                inner[7] = k_ret[kind];
                regs = inner;
                o -= HID_FRAME;
                node = n[11];
                break;
            }
            for (;;) { /* its end */
                room += kind != 7;
                node = words(node)[12];
                if (node) break;
                if (!nest) return 1;
                nest--;
                node = up[nest].node;
                kind = up[nest].kind;
                o += HID_FRAME;
                f = (u32 *)(void *)(g_ram_arr + o);
            }
        }
    }
}

/* ---- the drawing context's words ---- */
static int context(u32 *sixth, u32 stack) {
    const u32 a = rd32(CTX_A) + 0x90u, b = rd32(CTX_B);
    if (!readable(a, 16, stack) || !readable(b, 20, stack) || (!ram_unwatched(OFF(CTX_WORDS), 36) && !HIDDEN_PLANT(10))) return 0;
    const u32 *const p = words(a), *const q = words(b);
    u32 *const w = words(CTX_WORDS);
    const int swap = (rd32(CTX_FLAGS) & 0x4000u) != 0;
    for (int i = 0; i < 4; i++) w[i] = p[i];
    w[4] = q[0];
    w[5] = *sixth = q[swap ? 4 : 2];
    w[6] = q[swap ? 2 : 4];
    w[7] = q[1];
    w[8] = q[3];
    return 1;
}

/* ---- a row ---- */

static u32 function(u32 f, u32 x, u32 y) {
    switch (f) {
    case HID_ADD: return x + y;
    case HID_SUB: return x - y;
    case HID_AND: return x & y;
    case HID_OR: return x | y;
    case HID_XOR: return x ^ y;
    case HID_MUL: return x * y;
    case HID_MULUW: return (x & 0xFFFFu) * (y & 0xFFFFu);
    case HID_MULSW: return (u32)((s32)(s16)x * (s32)(s16)y);
    case HID_FADD: return f2u(FCANON(u2f(x) + u2f(y)));
    case HID_FSUB: return f2u(FCANON(u2f(x) - u2f(y)));
    case HID_FMUL: return f2u(FCANON(u2f(x) * u2f(y)));
    case HID_FDIV: return f2u(FCANON(u2f(x) / u2f(y)));
    case HID_NEG: return 0u - x;
    case HID_NOT: return ~x;
    case HID_EXTUB: return x & 0xFFu;
    case HID_EXTUW: return x & 0xFFFFu;
    case HID_EXTSB: return (u32)(s32)(s8)x;
    case HID_EXTSW: return (u32)(s32)(s16)x;
    case HID_SHL1: return x << 1;
    case HID_SHL2: return x << 2;
    case HID_SHL8: return x << 8;
    case HID_SHL16: return x << 16;
    case HID_SHR1: return x >> 1;
    case HID_SHR2: return x >> 2;
    case HID_SHR8: return x >> 8;
    case HID_SHR16: return x >> 16;
    case HID_SAR1: return (u32)((s32)x >> 1);
    case HID_FNEG: return x ^ 0x80000000u;
    case HID_FABS: return x & 0x7FFFFFFFu;
    case HID_FLOAT: return f2u((f32)(s32)x);
    default: return ftrc_val(u2f(x));
    }
}

static int holds(u32 cond, u32 x, u32 y) {
    switch (cond) {
    case HID_EQ: return x == y;
    case HID_GE: return (s32)x >= (s32)y;
    case HID_GT: return (s32)x > (s32)y;
    case HID_HS: return x >= y;
    case HID_HI: return x > y;
    case HID_FEQ: return u2f(x) == u2f(y);
    default: return u2f(x) > u2f(y);
    }
}

static inline u32 *reg(Sh4 *c, u32 i) { return i < 16 ? &c->r[i] : i < 32 ? &c->fr[i - 16] : i == 33 ? &c->mach : &c->macl; }

/* The matrix stack: the push and those of any row of the place fit, the pops find more than one level, and it lies where
 * it always does. The CPU's stack (the main program's lies at the start of RAM, the threads' behind the matrices): main
 * RAM, and clear of whatever else the piece writes. The answer rests on these numbers alone. */
static __attribute__((noinline)) int hid_fits(const HidRow *row, u32 sp, u32 mx, u32 depth, u32 max) {
    u32 levels = 0;
    for (;; row++) {
        const u32 n = row->levels & (HID_MORE - 1u);
        if (n > levels) levels = n;
        if (!(row->levels & HID_MORE)) break;
    }
    const u32 stack = OFF(sp), mxo = OFF(mx) + 64u * (levels + HID_NEST + 1u);
    return depth - 1u < MX_BYTES / 64u && max <= MX_BYTES / 64u && (s32)(max - depth) >= (s32)levels && mx >= MX_STACK &&
           mx - MX_STACK < MX_BYTES && !(sp & 3) && MEM_RAM(sp) &&
           ((stack >= HID_DEEP && stack <= OFF(HID_WORD0) - HID_UP) ||
            (stack >= mxo + HID_DEEP && stack <= OFF(MX_SP) - HID_UP) ||
            (stack >= OFF(CTX_WORDS) + 36u + HID_DEEP && stack <= RAM_SIZE - 0x4000u));
}

/* hidden_leave after hid_fits(). Each operation goes on to the next one by itself: a jump the processor learns by the pair.
 * Until HID_END r0-r5, r15, the PC and PR are the game's still. */
static __attribute__((noinline)) int hid_leave(Sh4 *restrict c, const HidRow *restrict row) {
#define MOVES(dst) \
    [HID_MOVE(HID_K, dst)] = &&k_##dst, [HID_MOVE(HID_R, dst)] = &&r_##dst, [HID_MOVE(HID_LR, dst)] = &&lr_##dst, \
    [HID_MOVE(HID_T, dst)] = &&t_##dst, [HID_MOVE(HID_LT, dst)] = &&lt_##dst, [HID_MOVE(HID_LK, dst)] = &&lk_##dst
    static const void *const k_do[64] = {
        MOVES(HID_STACK), MOVES(HID_REG), MOVES(HID_TREE), MOVES(HID_TEMP), MOVES(HID_WORD),
        [HID_END] = &&end, [HID_CHECK_R] = &&check_r, [HID_CHECK_T] = &&check_t, [HID_IF] = &&if_, [HID_IFEQ] = &&ifeq,
        [HID_LDB_R] = &&ldb_r, [HID_LDB_T] = &&ldb_t, [HID_LDW_R] = &&ldw_r, [HID_LDW_T] = &&ldw_t, [HID_ALU] = &&alu,
        [HID_WALK] = &&walk_, [HID_WALKREGS] = &&walkregs, [HID_CTX] = &&ctx, [HID_GUARD] = &&guard,
    };
#undef MOVES
    u32 *const r = c->r;
    u32 *const st = words(r[15]);
    if (UNLIKELY(!unwatched(OFF(r[15]) + 4u * (u32)(s32)row->lo, 4u * (u32)(row->hi - row->lo) + 4u)) && !HIDDEN_PLANT(10)) return 0;
    u32 t[HID_NTEMP], tree[8], w;
    const u32 *op = g_hid_ops + row->ops;
#define A ((w >> 6) & 31u)
#define D ((s32)(w << 14) >> 25)
#define K ((s32)w >> 18)
#define KU ((u32)K)
#define NEXT do { w = *op++; TRACE; goto *k_do[w & 63u]; } while (0) /* no others: tests/hidden_table_check.py */
#ifndef __3DS__
#define TRACE do { if (g_hidden_trace) g_hidden_trace(c, w, t); } while (0)
#else
#define TRACE do { } while (0)
#endif
    NEXT;
#define MOVES(dst, put) \
    k_##dst: { const u32 v = g_hid_k[K]; put; } NEXT; \
    r_##dst: { const u32 v = *reg(c, A) + KU; put; } NEXT; \
    lr_##dst: { const u32 v = rd32(r[A] + KU); put; } NEXT; \
    t_##dst: { const u32 v = t[A] + KU; put; } NEXT; \
    lt_##dst: { const u32 v = rd32(t[A] + KU); put; } NEXT; \
    lk_##dst: { const u32 v = rd32(g_hid_k[K]); put; } NEXT;
    MOVES(HID_STACK, if (!(HIDDEN_PLANT(1) && D == row->lo)) st[D] = v ^ (HIDDEN_PLANT(2) && D == row->lo))
    MOVES(HID_REG, *reg(c, (u32)D) = v ^ (HIDDEN_PLANT(3) && (*op & 63u) == HID_END))
    MOVES(HID_TREE, tree[D] = v)
    MOVES(HID_TEMP, t[D] = v)
    MOVES(HID_WORD, (void)mem_w32(D ? HID_WORD1 : HID_WORD0, v))
#undef MOVES
check_r: if (!near_ok(r[A], KU, OFF(r[15]))) return 0; NEXT;
check_t: if (!near_ok(t[A], KU, OFF(r[15]))) return 0; NEXT;
if_: if (holds(KU >> 1, t[A], t[D]) != (K & 1)) return 0; NEXT;
ifeq: if ((t[A] == g_hid_k[K]) != D) return 0; NEXT;
guard: if (r[A] != g_hid_k[K]) return 0; NEXT;
ldb_r: t[D] = (u32)(s32)(s8)*MEM_RAM_PTR(r[A] + KU); NEXT;
ldb_t: t[D] = (u32)(s32)(s8)*MEM_RAM_PTR(t[A] + KU); NEXT;
ldw_r: { s16 v; memcpy(&v, MEM_RAM_PTR(r[A] + KU), 2); t[D] = (u32)(s32)v; } NEXT;
ldw_t: { s16 v; memcpy(&v, MEM_RAM_PTR(t[A] + KU), 2); t[D] = (u32)(s32)v; } NEXT;
alu: t[D] = function(KU & 63u, t[A], t[KU >> 6]); NEXT;
walkregs: memcpy(tree, r + 8, 28); NEXT;
walk_: {
        const u32 stack = OFF(r[15]);
        if (!walk(tree, t[A], stack + 4u * (u32)D, rd32(MX_MAX) - rd32(MX_DEPTH) - KU, stack)) return -1;
    } NEXT;
ctx: if (!context(&t[D], OFF(r[15]))) return -1; NEXT;
end: {
        const u32 sp = r[15], go = row->go < 256u ? rd32(sp + row->go) : row->go;
        /* and what the pop leaves */
        r[0] = 1;
        r[1] = rd32(MX_SP) + 64u;
        r[2] = 1;
        r[3] = rd32(MX_DEPTH);
        r[4] = 64;
        r[5] = MX_SP;
        r[15] = sp + 4u * row->pop;
        c->pr = c->pc = go;
        SET_T(c, 1);
        c->mem_stores++;
        return 1;
    }
#undef A
#undef D
#undef K
#undef KU
#undef NEXT
#undef TRACE
}

#ifndef __3DS__
int hidden_leave(Sh4 *c, const HidRow *row) {
    return hid_fits(row, c->r[15], rd32(MX_SP), rd32(MX_DEPTH), rd32(MX_MAX)) ? hid_leave(c, row) : 0;
}
#endif

int hidden_step(Sh4 *restrict c) {
    if (!g_hidden_on) return 0;
    HidPlace *const p = place_of(c);
    const HidRow *row = p->row;
    if (!row) return 0;
    const u32 sp = c->r[15], mx = rd32(MX_SP), depth = rd32(MX_DEPTH), max = rd32(MX_MAX);
    if (UNLIKELY((p->sp ^ sp) | (p->mx ^ mx) | (p->depth ^ depth) | (p->max ^ max))) {
        if (!hid_fits(row, sp, mx, depth, max)) { g_hidden_ran++; return 0; }
        p->sp = sp;
        p->mx = mx;
        p->depth = depth;
        p->max = max;
    }
    for (;; row++) {
        const int v = hid_leave(c, row);
        if (LIKELY(v > 0)) { g_hidden_left++; return 1; }
        if (v < 0 || !(row->levels & HID_MORE)) break;
    }
    g_hidden_ran++;
    return 0;
}

/* ---- the inverse that a weld of kind 2 does not read ----
 * Its scratch registers stay as they are: the loop sets each one before it reads it, and the second inverse leaves the
 * same in all of them. The two are r15 in the loop: of the last weld whose first inverse was left out, and of one that
 * does both in full now. */
static u32 g_weld_out, g_weld_full;

int hidden_inverse(Sh4 *restrict c) {
    const u32 sp = c->r[15] + 8u, weld = rd32(sp - 4u);
    if (!g_hidden_on || !ram_in(weld, 24)) return 0;
    const u8 *const w = MEM_RAM_PTR(weld);
    if (w[13] != 2 || (w[15] == 0xFF && !HIDDEN_PLANT(7))) return 0; /* its kind; the second bone, 0xFF: not known yet */
    if (g_weld_full == sp) { g_weld_full = 0; return 0; }
    g_weld_out = sp;
    c->r[14] = weld;
    c->r[15] = sp;
    c->pr = c->pc = HIDDEN_WELD_1;
    g_hidden_inv++;
    return 1;
}

int hidden_again(Sh4 *restrict c) {
    const u32 sp = c->r[15] + 8u;
    /* The return word is needed: g_weld_out stays set behind a weld whose second matrix has an inverse, and sixteen other
     * places of the main program call the inverse. A matrix of theirs that has none, at the same stack height, would else
     * send the game into the weld loop. */
    if (g_weld_out != sp || (rd32(sp - 8u) != HIDDEN_WELD_2 && !HIDDEN_PLANT(11)) || HIDDEN_PLANT(8)) return 0;
    g_weld_out = 0;
    g_weld_full = sp;
    c->r[14] = rd32(sp - 4u);
    c->r[15] = sp;
    c->pr = c->pc = HIDDEN_WELD;
    return 1;
}

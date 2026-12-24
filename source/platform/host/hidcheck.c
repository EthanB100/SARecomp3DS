/* Host only: the proof instruments of the drawing work that a step which is not drawn leaves out (hidcheck.h).
 *
 * The shadow. g_interp_hook sees every instruction before it runs. At a matrix push in a step that is not drawn the
 * production code (hidden_row, hidden_leave) works out what it would leave, on a copy of the CPU; memory is put back and
 * the game's code runs the piece. Every store of the piece is decoded: it may write the stack below and at its place,
 * the matrix stack above its top, and the words that a row gives; anywhere else it may only write what is there already.
 * When the game arrives where the row goes on, the stack words around it, the row's other words and every register must
 * be what the row said. The registers that a row does not set (fr0-fr11, FPUL) are followed from there on: until the
 * game sets one of them it must not read it, and no row may use it. (A thread switch may save it.) Words that only an
 * interrupt's handler wrote inside a piece are left out: with the rule on the interrupt comes elsewhere.
 * What tools/recomp/sh4live.py takes from a judgement by hand is looked at too: inside a judged call no piece may be left
 * out, and behind a scene's wait nothing may be missing in fr4 and fr5.
 * At the first inverse of a vertex weld that does not read it, the rule's run goes ahead on a copy of the CPU, from the
 * determinant to behind the second inverse; memory is put back, and when the game has done the same stretch in full,
 * every register and every word must be alike but for the first matrix. That one is watched from there on: until
 * something is stored there nothing may load it.
 *
 * The forged test. For every program of the disc that can be in memory with rows of the table: every row, on random
 * registers, stack, objects and object trees, until it accepts some; the piece then runs in the interpreter from the
 * push on, and the same comparison follows. Memory must be untouched when a row refuses, and what a walk wrote before it
 * stopped must be what the piece writes too. One pointer in six leads into the words that a piece writes: such a one a row
 * must refuse; and no row may write into a line of memory with watched code. And the guards: a changed word of any code
 * range turns its rows off.
 * Vertex welds of every kind too, on random matrices, some without an inverse: the whole weld with the rule and
 * without. */
#include "platform/host/hidcheck.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/natives/hidden.h"
#include "platform/host/guestop.h"

#include "core/game/sa_vars.h"
#include "core/hw/mem.h"
#include "core/natives/native_common.h" /* sh4_step1_body */
#include "core/recomp.h"

#define OFF(a) ((a) & (RAM_SIZE - 1))
#define MX_STACK 0x8C7EC820u        /* as hidden.c has them */
#define MX_END 0x8C7EE820u
#define MX_MAX 0x8C88F5D8u
#define MX_DEPTH 0x8C88F5DCu
#define MX_SP 0x8C88F538u
#define CTX_WORDS 0x8C890044u
#define CTX_A 0x8C88FBF4u
#define CTX_B 0x8C88FC14u
#define CTX_FLAGS 0x8C88F56Cu

static int g_masking;

void hid_env(void) {
    static int done;
    if (done) return;
    done = 1;
    const char *v = getenv("SA_HIDDEN_PLANT");
    if (v) g_hidden_plant = atoi(v);
    v = getenv("SA_HIDDEN_MASK");
    g_masking = v && atoi(v) != 0;
}

static u32 rd(u32 a) { u32 v; memcpy(&v, MEM_RAM_PTR(a), 4); return v; }
static void wr(u32 a, u32 v) { memcpy(MEM_RAM_PTR(a), &v, 4); }

/* ==== the words that differ with the rule on ======================================================================= */

/* The matrix stack above its top: only a push writes there and only its pop reads it. The registers that a row does not
 * set (fr0-fr11, FPUL) where the game saves all of them: the block of the thread that an interrupt stops (0x8C65E898),
 * the frame around a callback (0x8C652494, fr0 on top), the block of a setjmp (0x8C110894). */
static const u32 k_saved[][2] = {{0x8C8926BCu, 48}, {0x8C892700u, 4}, {0x8C892628u, 48}, {0x8C8D68CCu, 48}, {0x8C8D690Cu, 4}};
#define NSAVED (sizeof k_saved / sizeof k_saved[0])
#define WELD_BYTES 64u              /* and the first matrix of the last vertex weld */

int hid_masking(void) { return g_masking; }
void hid_mask(int on) {
    static u8 mx[MX_END - MX_STACK], weld[WELD_BYTES];
    static u8 saved[NSAVED][48];
    static u32 from;
    if (!g_masking) return;
    if (on) {
        from = rd(MX_SP);
        if (from < MX_STACK || from > MX_END) from = MX_END;
        memcpy(mx, MEM_RAM_PTR(from), MX_END - from);
        memset(MEM_RAM_PTR(from), 0, MX_END - from);
        for (unsigned i = 0; i < NSAVED; i++) {
            memcpy(saved[i], MEM_RAM_PTR(k_saved[i][0]), k_saved[i][1]);
            memset(MEM_RAM_PTR(k_saved[i][0]), 0, k_saved[i][1]);
        }
        memcpy(weld, MEM_RAM_PTR(HIDDEN_WELD_MX), WELD_BYTES);
        memset(MEM_RAM_PTR(HIDDEN_WELD_MX), 0, WELD_BYTES);
    } else {
        memcpy(MEM_RAM_PTR(from), mx, MX_END - from);
        for (unsigned i = 0; i < NSAVED; i++) memcpy(MEM_RAM_PTR(k_saved[i][0]), saved[i], k_saved[i][1]);
        memcpy(MEM_RAM_PTR(HIDDEN_WELD_MX), weld, WELD_BYTES);
    }
}

/* ==== one piece ===================================================================================================== */

#define BELOW 2048u                 /* the stack words compared: from r15 - BELOW at the push */
#define ABOVE 512u                  /* to r15 + ABOVE */
#define NWORDS ((BELOW + ABOVE) / 4u)
#define LONGEST 3000000u            /* instructions of one piece */

static Sh4 *C = &g_cpu;             /* the CPU that runs the game's code */
static const char *g_who = "shadow";
static struct {
    int on;
    const HidRow *row;
    u32 sp, lo, mx, depth;          /* at the push: r15, the offset of the first word compared, the matrix stack */
    Sh4 want;                       /* what the row says */
    u32 stack[NWORDS], ctx[9], word[2];
    u8 by[NWORDS];                  /* who wrote a word last: the piece 1, a handler 2 */
    struct { u32 a, n; u8 was[8]; } pend[2]; /* stores to anywhere else, of the instruction before this one */
    int npend, irq;
    u32 insns;
} P;
static struct {
    u64 word, reg, store, other, read, used, ended, kept, weld, judged; /* the kinds of mismatch */
} g_bad;
static u64 bad(void) {
    return g_bad.word + g_bad.reg + g_bad.store + g_bad.other + g_bad.read + g_bad.used + g_bad.ended + g_bad.kept + g_bad.weld + g_bad.judged;
}
static u32 g_said;
#define NO_TABLE "this runner has no table (source/recomp/hidden_table.inc: tools/make_set.sh)"  /* the gate reads it */
#define SAY(...) do { if (g_said++ < 40) { printf("hidden %s MISMATCH %08X: ", g_who, (unsigned)P.row->ret); printf(__VA_ARGS__); } } while (0)

/* What hidden_leave may write, before and after */
typedef struct Mem { u32 stack[NWORDS], ctx[9], word[2]; } Mem;
static void mem_get(Mem *m, u32 lo) {
    memcpy(m->stack, g_ram + lo, sizeof m->stack);
    memcpy(m->ctx, MEM_RAM_PTR(CTX_WORDS), sizeof m->ctx);
    m->word[0] = rd(HID_WORD0);
    m->word[1] = rd(HID_WORD1);
}
static void mem_put(const Mem *m, u32 lo) {
    memcpy(g_ram + lo, m->stack, sizeof m->stack);
    memcpy(MEM_RAM_PTR(CTX_WORDS), m->ctx, sizeof m->ctx);
    wr(HID_WORD0, m->word[0]);
    wr(HID_WORD1, m->word[1]);
}

/* C is at the push. 1: a row accepts, and P holds what it says; 0: none does; -1: a walk stopped. *row: the row that
 * decided (in: the place's first). Memory is as before. hidden_step, which the game runs through, must say the same. */
static int piece_ask(const HidRow **row, Mem *after) {
    const u32 lo = OFF(C->r[15]) - BELOW;
    if (!MEM_RAM(C->r[15]) || OFF(C->r[15]) < BELOW || OFF(C->r[15]) > RAM_SIZE - ABOVE) return 0;
    static Mem was, step;
    Sh4 m = *C, s = m;
    int v;
    mem_get(&was, lo);
    g_hidden_on = 1; /* first as the game gets there, with what is kept of the place */
    const int left = hidden_step(&s);
    g_hidden_on = 0;
    mem_get(&step, lo);
    mem_put(&was, lo);
    for (;; ++*row) {
        v = hidden_leave(&m, *row);
        if (v || !((*row)->levels & HID_MORE)) break;
    }
    mem_get(after, lo);
    mem_put(&was, lo);
    P.row = *row;
    if (left != (v > 0) || memcmp(&s, &m, sizeof s) || memcmp(&step, after, sizeof step)) {
        g_bad.kept++;
        SAY("what is kept of the place gives something else\n");
    }
    if (v <= 0) {
        if (memcmp(&m, C, sizeof m)) { g_bad.kept++; SAY("a row that refuses changes the CPU\n"); }
        if (!v && memcmp(&was, after, sizeof was)) { g_bad.kept++; SAY("a row that refuses writes to memory\n"); }
        return v;
    }
    P.want = m;
    memcpy(P.stack, after->stack, sizeof P.stack);
    memcpy(P.ctx, after->ctx, sizeof P.ctx);
    memcpy(P.word, after->word, sizeof P.word);
    P.sp = C->r[15];
    P.lo = lo;
    P.mx = rd(MX_SP);
    P.depth = rd(MX_DEPTH);
    P.npend = P.irq = 0;
    P.insns = 0;
    memset(P.by, 0, sizeof P.by);
    return 1;
}

/* the stores to anywhere else that the last instruction made: only what was there already */
static void piece_flush(void) {
    for (int i = 0; i < P.npend; i++)
        if (memcmp(MEM_RAM_PTR(P.pend[i].a), P.pend[i].was, P.pend[i].n)) {
            g_bad.store++;
            SAY("the piece writes to %08X\n", (unsigned)P.pend[i].a);
        }
    P.npend = 0;
}

static void piece_store(u32 pc, u16 op, int by) {
    u32 a, n;
    if ((op & 0xF0FF) == 0x0083 && by == 1 && (C->r[(op >> 8) & 15] >> 26) == 0x38) { /* pref: a store queue goes out */
        g_bad.store++;
        SAY("a store queue is sent at %08X\n", (unsigned)pc);
    }
    if (by == 1 && C == &g_cpu && guest_access(C, op, 0, &a, &n) && !MEM_RAM(a)) { /* a forged pointer leads anywhere */
        g_bad.store++;
        SAY("%08X reads %08X, outside main RAM\n", (unsigned)pc, (unsigned)a);
    }
    if (!guest_access(C, op, 1, &a, &n)) return;
    if (!MEM_RAM(a)) {
        if (by == 1) { g_bad.store++; SAY("%08X writes %08X, outside main RAM\n", (unsigned)pc, (unsigned)a); }
        return;
    }
    const u32 o = OFF(a);
    if (o - P.lo < sizeof P.stack) {
        for (u32 i = (o - P.lo) >> 2; i <= (o + n - 1 - P.lo) >> 2 && i < NWORDS; i++) P.by[i] = (u8)by;
        return;
    }
    if (by != 1) return;
    if (o >= OFF(P.mx) && o + n <= OFF(MX_END)) return;
    if ((o == OFF(MX_SP) || o == OFF(MX_DEPTH) || o == OFF(HID_WORD0) || o == OFF(HID_WORD1)) && n == 4) return;
    if (o >= OFF(CTX_WORDS) && o + n <= OFF(CTX_WORDS) + 36u) return;
    P.pend[P.npend].a = a;
    P.pend[P.npend].n = n;
    memcpy(P.pend[P.npend++].was, MEM_RAM_PTR(a), n);
}

/* Where the row goes on: compares, and returns the registers that the row does not set and that differ (bits 0-11: fr,
 * 32: FPUL) */
static u64 piece_end(void) {
    const Sh4 *w = &P.want;
    P.on = 0;
    for (u32 i = 0; i < NWORDS; i++) {
        u32 v;
        memcpy(&v, g_ram + P.lo + 4 * i, 4);
        if (v == P.stack[i] || P.by[i] == 2) continue;
        g_bad.word++;
        SAY("the stack word r15%+d is %08X, the row has %08X\n", (int)(4 * i) - (int)BELOW, (unsigned)v, (unsigned)P.stack[i]);
    }
    for (int i = 0; i < 9; i++)
        if (rd(CTX_WORDS + 4u * (u32)i) != P.ctx[i]) {
            g_bad.other++;
            SAY("the context's word %d is %08X, the row has %08X\n", i, (unsigned)rd(CTX_WORDS + 4u * (u32)i), (unsigned)P.ctx[i]);
        }
    for (int i = 0; i < 2; i++)
        if (rd(i ? HID_WORD1 : HID_WORD0) != P.word[i]) {
            g_bad.other++;
            SAY("%08X is %08X, the row has %08X\n", (unsigned)(i ? HID_WORD1 : HID_WORD0),
                (unsigned)rd(i ? HID_WORD1 : HID_WORD0), (unsigned)P.word[i]);
        }
    if (rd(MX_SP) != P.mx || rd(MX_DEPTH) != P.depth) { g_bad.other++; SAY("the matrix stack is at another level\n"); }
#define REG(name, x, y) do { if ((x) != (y)) { g_bad.reg++; \
        SAY(name " is %08X, the row has %08X\n", (unsigned)(x), (unsigned)(y)); } } while (0)
#define REGN(name, i, x, y) do { if ((x) != (y)) { g_bad.reg++; \
        SAY(name "%d is %08X, the row has %08X\n", i, (unsigned)(x), (unsigned)(y)); } } while (0)
    for (int i = 0; i < 16; i++) REGN("r", i, C->r[i], w->r[i]);
    for (int i = 12; i < 16; i++) REGN("fr", i, C->fr[i], w->fr[i]);
    for (int i = 0; i < 16; i++) REGN("xf", i, C->xf[i], w->xf[i]);
    REG("pr", C->pr, w->pr);
    REG("mach", C->mach, w->mach);
    REG("macl", C->macl, w->macl);
    REG("gbr", C->gbr, w->gbr);
    REG("fpscr", C->fpscr, w->fpscr);
    REG("sr", C->sr, w->sr);
#undef REG
#undef REGN
    u64 lost = 0;
    for (int i = 0; i < 12; i++) lost |= (u64)(C->fr[i] != w->fr[i]) << i;
    return lost | (u64)(C->fpul != w->fpul) << 32;
}

/* the float registers that a row reads */
static u64 row_uses(const HidRow *row) {
    u64 m = 0;
    for (const u32 *op = g_hid_ops + row->ops; (*op & 63u) != HID_END; op++) {
        const u32 what = *op & 63u, a = (*op >> 6) & 31u;
        if (what < HID_END && (what & 7u) == HID_R && a >= 16) m |= 1ull << (a - 16);
    }
    return m;
}

/* ==== a vertex weld's first inverse ================================================================================= */

#define WELD_DET 0x8C64F32Cu        /* the determinant */
#define WELD_TAIL 0x8C638FFAu       /* the inverse behind it */
#define WELD_INVERSE 0x8C638FF0u    /* the inverse: r4 the matrix */
#define WELD_NEXT 0x8C07AD26u       /* the loop, at the next weld */
#define WELD_AREA 0x8C7985D8u       /* the loop's four matrices: two bones', the first copy, the second */

typedef struct WeldMem { u32 stack[192], mx[64]; u8 weld[24]; } WeldMem;
static void weld_get(WeldMem *m, u32 sp, u32 weld) {
    memcpy(m->stack, MEM_RAM_PTR(sp - 512u), sizeof m->stack);
    memcpy(m->mx, MEM_RAM_PTR(WELD_AREA), sizeof m->mx);
    memcpy(m->weld, MEM_RAM_PTR(weld), sizeof m->weld);
}
static void weld_put(const WeldMem *m, u32 sp, u32 weld) {
    memcpy(MEM_RAM_PTR(sp - 512u), m->stack, sizeof m->stack);
    memcpy(MEM_RAM_PTR(WELD_AREA), m->mx, sizeof m->mx);
    memcpy(MEM_RAM_PTR(weld), m->weld, sizeof m->weld);
}

static u64 g_weld_again;

/* The game's code from c on, in the frame at sp, to `end` or to the next weld; rule: with the inverse left out where the
 * fast engine leaves it out (matrix_native.c mx_det_hid, mx_inv_hid). 0: it does not come there. */
static int weld_run(Sh4 *c, int rule, u32 sp, u32 end) {
    for (u32 n = 0; n < LONGEST; n++) {
        if (c->r[15] == sp && (c->pc == end || c->pc == WELD_NEXT)) return 1;
        if (rule && c->pc == WELD_DET && rd(c->r[15]) == HIDDEN_WELD_1 && hidden_inverse(c)) continue;
        if (rule && c->pc == WELD_TAIL && u2f(c->fr[0]) == 0.0f && hidden_again(c)) { g_weld_again++; continue; }
        sh4_step1_body(c);
    }
    return 0;
}

#define SAYW(...) do { g_bad.weld++; if (g_said++ < 40) { printf("hidden %s MISMATCH at a vertex weld: ", g_who); printf(__VA_ARGS__); } } while (0)

/* the CPU as the rule's run left it and as the game's did */
static void weld_cpu(const Sh4 *x, const Sh4 *y) {
    for (int i = 0; i < 16; i++) if (x->r[i] != y->r[i]) SAYW("r%d is %08X, with the rule %08X\n", i, (unsigned)y->r[i], (unsigned)x->r[i]);
    for (int i = 0; i < 16; i++) if (x->fr[i] != y->fr[i]) SAYW("fr%d is %08X, with the rule %08X\n", i, (unsigned)y->fr[i], (unsigned)x->fr[i]);
    for (int i = 0; i < 16; i++) if (x->xf[i] != y->xf[i]) SAYW("xf%d is %08X, with the rule %08X\n", i, (unsigned)y->xf[i], (unsigned)x->xf[i]);
    if (x->pc != y->pc || x->pr != y->pr) SAYW("PC %08X PR %08X, with the rule %08X %08X\n", (unsigned)y->pc, (unsigned)y->pr, (unsigned)x->pc, (unsigned)x->pr);
    if (x->mach != y->mach || x->macl != y->macl || x->fpul != y->fpul || x->gbr != y->gbr || x->sr != y->sr || x->fpscr != y->fpscr)
        SAYW("another special register differs (FPUL %08X, with the rule %08X)\n", (unsigned)y->fpul, (unsigned)x->fpul);
}

static struct {
    int on, irq;
    u32 sp, weld;
    Sh4 want;
    WeldMem mem;
    u64 left, irqs, unknown, kind;
} W;
static u32 g_stale;                 /* words of the first matrix that the rule's run does not have */
static u8 g_loads[65536];           /* 1: the instruction loads, 2: stores, 4: has a delay slot */

static void weld_open(void) {
    Sh4 c = {0};
    u32 a, n;
    for (u32 op = 0; op < 65536u; op++)
        g_loads[op] = (u8)(guest_access(&c, (u16)op, 0, &a, &n) | guest_access(&c, (u16)op, 1, &a, &n) << 1 | (guest_delayed((u16)op) ? 4 : 0));
}

/* C at the determinant of a weld's first inverse. 1: it would be left out */
static int weld_ahead(void) {
    static WeldMem was;
    Sh4 t = *C;
    const u32 sp = C->r[15] + 8u, weld = rd(sp - 4u);
    if (!MEM_RAM(weld) || !MEM_RAM(sp) || (C->fpscr & (FPSCR_PR | FPSCR_SZ))) return 0;
    const u8 *w = MEM_RAM_PTR(weld);
    W.unknown += w[13] == 2 && w[15] == 0xFF;
    W.kind += w[13] != 2;
    weld_get(&was, sp, weld);
    g_hidden_on = 1;
    if (hidden_inverse(&t)) {
        W.on = 1;
        W.irq = 0;
        W.sp = sp;
        W.weld = weld;
        W.left++;
        if (!weld_run(&t, 1, sp, HIDDEN_WELD_2)) { W.on = 0; SAYW("the rule's run does not come to the second inverse's end\n"); }
        W.want = t;
        weld_get(&W.mem, sp, weld);
    }
    g_hidden_on = 0;
    weld_put(&was, sp, weld);
    return W.on;
}

/* the game's run is there too */
static void weld_end(void) {
    static WeldMem now;
    W.on = 0;
    W.irqs += (u64)W.irq;
    weld_cpu(&W.want, C);
    weld_get(&now, W.sp, W.weld);
    for (u32 i = 0; i < 192 && !W.irq; i++)
        if (now.stack[i] != W.mem.stack[i])
            SAYW("the stack word r15%+d is %08X, with the rule %08X\n", (int)(4 * i) - 512, (unsigned)now.stack[i], (unsigned)W.mem.stack[i]);
    if (memcmp(now.weld, W.mem.weld, sizeof now.weld)) SAYW("the weld itself is another\n");
    g_stale = 0;
    for (u32 i = 0; i < 64; i++) {
        if (now.mx[i] == W.mem.mx[i]) continue;
        const u32 k = i - (HIDDEN_WELD_MX - WELD_AREA) / 4u;
        if (k < 16) g_stale |= 1u << k;
        else SAYW("the matrix word %08X is %08X, with the rule %08X\n", (unsigned)(WELD_AREA + 4u * i), (unsigned)now.mx[i], (unsigned)W.mem.mx[i]);
    }
}

/* the game's instruction at pc may not load a word of the first matrix that the rule's run does not have */
static void weld_watch(u32 pc, u16 op) {
    for (int slot = 0; slot < 1 + (g_loads[op] >> 2); slot++) {
        const u16 o = slot ? mem_fetch16(pc + 2) : op;
        for (int st = 0; st < 2; st++) {
            u32 a, n;
            if (!(g_loads[o] & (1 + st)) || !guest_access(C, o, st, &a, &n) || !MEM_RAM(a)) continue;
            const u32 x = OFF(a) - OFF(HIDDEN_WELD_MX);
            if (x >= WELD_BYTES) continue;
            for (u32 i = x / 4; i <= (x + n - 1) / 4 && i < 16; i++) {
                if (!(g_stale >> i & 1u)) continue;
                if (!st) SAYW("%08X loads %08X, a word of the first inverse\n", (unsigned)pc, (unsigned)a);
                g_stale &= ~(1u << i);
            }
        }
    }
}

/* ==== the shadow ==================================================================================================== */

typedef struct Act { u32 key; u64 push, left, insns, inverses; } Act;
static Act g_act[256];
static u32 g_nact;
static u64 *g_left, *g_refused, *g_insns;   /* per row */
static struct { u32 pr; u64 n; } g_norow[1024];
static struct {
    u64 push, left, refused, stopped, mode, insns, irq, handler_words, switched, saved, lost_pieces;
} g_s;
static int g_depth, g_back;         /* inside a handler; it has just returned */
static u64 g_lost;                  /* the registers with another value than the rule's run has */
static struct { u32 pc, sp; u64 lost; } g_park[8];
static void (*g_prev)(u32 pc, int ctx);

/* the thread switches' and handlers' routines that save every register (tools/recomp/sh4live.py SAVES) */
static int saves(u32 pc) {
    static const struct { u32 lo, hi; } k_save[] = {
        {0x110894u, 0x1108F8u}, {0x5FBD70u, 0x5FBDE4u}, {0x65E898u, 0x65E920u}, {0x652494u, 0x6524C4u}};
    const u32 o = OFF(pc);
    for (int i = 0; i < 4; i++)
        if (o >= k_save[i].lo && o < k_save[i].hi) return 1;
    return 0;
}

/* The calls that sh4live.py judges (JUDGED, tests/hidden_table_check.py compares the two): from one to its return no piece
 * may be left out. The last is a call of the wait in a scene's own program. What was judged there is true of the wait
 * whoever calls it, and looked at wherever it returns. */
static const u32 k_judged[] = {0x0C0985B0u, 0x0C0985C6u, 0x0C10CD28u, 0x0C60DDEEu, 0x0C60DE50u, 0x0C60DE5Eu, 0x0C63EF1Eu,
                               0x0C63EF32u, 0x0CB80CE4u};
#define NJUDGED (sizeof k_judged / sizeof k_judged[0])
#define WAIT_BACK 0x0C049AA2u       /* the wait's return */
static struct { u32 pc, ret, sp; } g_in; /* inside one: where it goes back to; ret 0: in none */
static u64 g_judged, g_waits;
static u8 g_look[4096];             /* a bit per instruction address: more than nothing to do there */
#define LOOK(pc) (g_look[((pc) >> 4) & 4095u] >> (((pc) >> 1) & 7u) & 1u)
static void look_at(u32 pc) { g_look[(pc >> 4) & 4095u] |= (u8)(1u << ((pc >> 1) & 7u)); }

/* the CPU is at pc, in no handler: does a judged call begin, or end? */
static void judged(u32 pc, u16 op) {
    const u32 at = pc & 0x1FFFFFFFu;
    if (g_in.ret && at == (g_in.ret & 0x1FFFFFFFu) && C->r[15] >= g_in.sp) g_in.ret = 0;
    if (at == WAIT_BACK) {
        g_waits++;
        if (g_lost & 0x30u) { g_bad.judged++; SAY("fr4 or fr5 is still what a piece left out would have set, behind a scene's wait\n"); }
    }
    for (unsigned i = 0; i < NJUDGED - 1u && !g_in.ret; i++)
        if (at == k_judged[i]) {
            g_judged++;
            g_in.pc = pc;
            g_in.ret = (op & 0xF0FFu) == 0x402Bu ? C->pr : pc + 4u; /* a jump: to where its routine returns */
            g_in.sp = C->r[15];
        }
}

static Act *act_now(void) {
    const u32 key = (u32)mem_read16(SA_V_LEVEL) << 16 | (u32)mem_read16(SA_V_ACT) << 8 | (mem_read16(SA_V_CHAR) & 0xFFu);
    u32 i = 0;
    while (i < g_nact && g_act[i].key != key) i++;
    if (i == g_nact) { if (g_nact < 255) g_nact++; g_act[i].key = key; }
    return &g_act[i];
}

static void push(void) {
    static Mem after;
    Act *t = act_now();
    g_s.push++;
    t->push++;
    if (C->fpscr & (FPSCR_PR | FPSCR_SZ)) { g_s.mode++; return; }
    const int none = hidden_none(C);
    const HidRow *row = hidden_row(C), *first = row;
    if (none && row) { g_bad.kept++; P.row = row; SAY("a place with a row is kept as one without\n"); }
    if (!row) {
        for (u32 h = (C->pr >> 1) & 1023u, i = 0; i < 1024; i++, h = (h + 1) & 1023u)
            if (g_norow[h].pr == C->pr || !g_norow[h].n) { g_norow[h].pr = C->pr; g_norow[h].n++; break; }
        return;
    }
    const int v = piece_ask(&row, &after);
    if (v <= 0) {
        g_s.refused++;
        g_s.stopped += v < 0;
        g_refused[first - g_hid_rows]++;
        return;
    }
    P.on = 1;
    if (g_in.ret) { g_bad.judged++; SAY("the piece lies inside the judged call at %08X\n", (unsigned)g_in.pc); }
    g_s.left++;
    t->left++;
    g_left[row - g_hid_rows]++;
    if (g_lost & row_uses(row)) { g_bad.used++; SAY("the row uses a register that an earlier piece left out would have set\n"); }
}

static void shadow_hook(u32 pc, int ctx) {
    const u32 v = C->vbr;
    const u16 op = mem_fetch16(pc);
    if (g_stale && g_loads[op]) weld_watch(pc, op);
    if (!g_lost && !(P.on | g_depth | g_back | W.on) && !g_in.ret && !LOOK(pc) && pc != v + 0x600u && pc != v + 0x100u &&
        pc != v + 0x400u) {
        if (g_prev) g_prev(pc, ctx); /* nothing to follow */
        return;
    }
    if (pc == v + 0x600u || pc == v + 0x100u || pc == v + 0x400u) { /* a handler */
        if (P.on) { piece_flush(); g_s.irq += !P.irq; P.irq = 1; }
        W.irq = 1;
        if (!g_depth++ && g_lost) {
            int k = 0;
            for (int i = 1; i < 8; i++) if (!g_park[i].lost) k = i;
            g_park[k].pc = C->spc;
            g_park[k].sp = C->r[15];
            g_park[k].lost = g_lost;
            g_lost = 0;
        }
    }
    if (g_depth) {
        if (P.on) {
            piece_store(pc, op, 2);
            if (guest_delayed(op)) piece_store(pc + 2, mem_fetch16(pc + 2), 2);
        }
        if (op == 0x002B && !--g_depth) g_back = 1;
        if (g_prev) g_prev(pc, ctx);
        return;
    }
    if (g_back) { /* the handler went back to where it came from, or to another thread */
        g_back = 0;
        for (int i = 0; i < 8; i++)
            if (g_park[i].lost && g_park[i].pc == pc && g_park[i].sp == C->r[15]) { g_lost |= g_park[i].lost; g_park[i].lost = 0; }
    }
    if (W.on && (pc == HIDDEN_WELD_2 || pc == WELD_NEXT) && C->r[15] == W.sp) weld_end();
    if (pc == WELD_DET && !W.on && rd(C->r[15]) == HIDDEN_WELD_1 && weld_ahead()) act_now()->inverses++;
    if (P.on) {
        piece_flush();
        if (pc == P.want.pc && C->r[15] == P.want.r[15]) {
            const u64 lost = piece_end();
            g_lost |= lost;
            g_s.lost_pieces += lost != 0;
            g_s.insns += P.insns;
            act_now()->insns += P.insns;
            g_insns[P.row - g_hid_rows] += P.insns;
            for (u32 i = 0; i < NWORDS; i++) g_s.handler_words += P.by[i] == 2;
        } else {
            if (++P.insns > LONGEST) { P.on = 0; g_bad.ended++; SAY("the piece does not come to %08X\n", (unsigned)P.want.pc); }
            piece_store(pc, op, 1);
            if (guest_delayed(op)) piece_store(pc + 2, mem_fetch16(pc + 2), 1);
        }
    }
    if (!P.on) {
        judged(pc, op);
        if (pc == HIDDEN_PUSH && (rd(HIDDEN_STEP) || HIDDEN_PLANT(5))) push();
        if (g_lost)
            for (int slot = 0; slot < 1 + guest_delayed(op); slot++) {
                const u16 o = slot ? mem_fetch16(pc + 2) : op;
                u64 use, def;
                if (o == 0xFBFD) { /* frchg: the banks change places */
                    g_lost = (g_lost & ~0xFFFFFFFFull) | (g_lost & 0xFFFFu) << 16 | ((g_lost >> 16) & 0xFFFFu);
                    continue;
                }
                guest_fpu(o, (C->fpscr & FPSCR_SZ) != 0, &use, &def);
                if (use & g_lost) {
                    if (saves(pc)) g_s.saved++;
                    else {
                        g_bad.read++;
                        SAY("%08X reads a register (%llX) that the row would have left as it was\n", (unsigned)pc,
                            (unsigned long long)(use & g_lost));
                        g_lost &= ~use; /* once is enough */
                    }
                }
                g_lost &= ~def;
            }
    }
    if (g_prev) g_prev(pc, ctx);
}

static void rows_alloc(void) {
    g_left = calloc(g_hid_nrows, 8);
    g_refused = calloc(g_hid_nrows, 8);
    g_insns = calloc(g_hid_nrows, 8);
    if (!g_left || !g_refused || !g_insns) { printf("hidden: out of memory\n"); exit(1); }
}

void hid_shadow_open(void) {
    hid_env();
    rows_alloc();
    weld_open();
    P.row = g_hid_rows;
    look_at(HIDDEN_PUSH);
    look_at(WELD_DET);
    look_at(WAIT_BACK);
    for (unsigned i = 0; i < NJUDGED - 1u; i++) look_at(k_judged[i]);
    if (g_recomp_enabled) { g_recomp_enabled = 0; printf("hidden shadow: runs the interpreter (recompiler off)\n"); }
    if (!hidden_code_ok())
        printf("hidden shadow: %s\n", g_hid_nmain ? "the game's code is not the one the table was made from" : NO_TABLE);
    g_prev = g_interp_hook;
    g_interp_hook = shadow_hook;
}

#define U(x) ((unsigned long long)(x))
static long bad_report(void) {
    const u64 n = bad();
    printf("hidden %s: %llu mismatches: stack words %llu, registers %llu, stores or loads elsewhere %llu, other words %llu, registers"
           " read %llu, or used by a row %llu, no end %llu, refusals %llu, vertex welds %llu, judged calls %llu\n", g_who, U(n), U(g_bad.word), U(g_bad.reg),
           U(g_bad.store), U(g_bad.other), U(g_bad.read), U(g_bad.used), U(g_bad.ended), U(g_bad.kept), U(g_bad.weld), U(g_bad.judged));
    fflush(stdout);
    return (long)n;
}

long hid_shadow_report(void) {
    u32 rows = 0;
    for (u32 i = 0; i < g_hid_nrows; i++) rows += g_left[i] != 0;
    printf("hidden shadow: %llu pushes in steps not drawn, %llu pieces left out by %u rows, %llu refused (%llu by a walk that"
           " stopped), %llu in another float mode; instructions in the pieces %llu\n", U(g_s.push), U(g_s.left), rows, U(g_s.refused),
           U(g_s.stopped), U(g_s.mode), U(g_s.insns));
    printf("hidden shadow: an interrupt in %llu pieces (%llu words that only its handler wrote); after %llu pieces a register"
           " differs that no row sets, %llu saved by a thread switch\n", U(g_s.irq), U(g_s.handler_words), U(g_s.lost_pieces),
           U(g_s.saved));
    printf("hidden shadow: vertex welds: %llu first inverses left out (%llu times the loop went back to do both), not when the"
           " second bone was unknown %llu, or for another kind %llu; an interrupt inside %llu\n", U(W.left), U(g_weld_again),
           U(W.unknown), U(W.kind), U(W.irqs));
    printf("hidden shadow: %llu judged calls without a piece inside, %llu returns from a scene's wait\n", U(g_judged), U(g_waits));
    for (u32 i = 0; i < g_nact; i++)
        printf("hidden shadow act level %u act %u char %u: pushes %llu left %llu insns %llu inverses %llu\n",
               (unsigned)(g_act[i].key >> 16), (unsigned)(g_act[i].key >> 8 & 0xFFu), (unsigned)(g_act[i].key & 0xFFu),
               U(g_act[i].push), U(g_act[i].left), U(g_act[i].insns), U(g_act[i].inverses));
    for (u32 i = 0; i < g_hid_nrows; i++)
        if (g_left[i] || g_refused[i])
            printf("hidden shadow row %u %08X: left %llu refused %llu insns %llu\n", (unsigned)i, (unsigned)g_hid_rows[i].ret,
                   U(g_left[i]), U(g_refused[i]), U(g_insns[i]));
    for (u32 i = 0; i < 1024; i++)
        if (g_norow[i].n) printf("hidden shadow no row %08X: %llu\n", (unsigned)g_norow[i].pr, U(g_norow[i].n));
    return bad_report();
}

/* ==== the forged test =============================================================================================== */

#define FZ_AREA 0x8CF00000u         /* objects and trees */
#define FZ_NODES 2048u              /* of 64 bytes */
#define FZ_END (FZ_AREA + 64u * FZ_NODES)
#define FZ_SP 0x8CF40000u           /* about where r15 is */
#define FZ_PC 0x8CFFFFF0u           /* a return address: not run */
#define TRIES 1200                  /* fresh cases until a row has accepted enough of them */
#define MENDS 80                    /* changes to one case, each to the words that refused it */
#define ACCEPTS 60                  /* cases that a row has to pass */
#define WELDS 20000u                /* vertex welds */

static u64 g_rng = 0x9E3779B97F4A7C15ull;
static u32 rnd(void) { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17; return (u32)(g_rng >> 32); }
static u32 g_fz_sp;                 /* the case's r15, once pointers may lead to what a piece writes */
/* a pointer into those words: the stack around r15, the matrix stack, the library's words, the two others */
static u32 fz_written(void) {
    static const u32 k_at[] = {MX_STACK, MX_END, MX_DEPTH, MX_SP, CTX_WORDS, CTX_WORDS + 36u, HID_WORD0, HID_WORD1};
    if (rnd() % 3u) return g_fz_sp + 4u * (rnd() % 700u) - 1600u;
    return k_at[rnd() % (sizeof k_at / sizeof k_at[0])] + 4u * (rnd() % 60u) - 160u;
}
static u32 fz_node(u32 from) {
    if (g_fz_sp && !(rnd() % 6u)) return fz_written();
    return from >= FZ_NODES ? 0 : FZ_AREA + 64u * (from + rnd() % (FZ_NODES - from));
}
static u32 fz_float(void) {
    const f32 v = ((f32)(s32)rnd() / 2147483648.0f) * (rnd() & 1 ? 200.0f : 4000.0f);
    u32 u;
    memcpy(&u, &v, 4);
    return u;
}
/* a word that is a pointer to a node after `from`, a small number, a float or anything */
static u32 fz_word(u32 from) {
    const u32 k = rnd() % 100u;
    return k < 62 ? fz_node(from) : k < 82 ? rnd() % 9u : k < 94 ? fz_float() : rnd();
}
/* Every 64 bytes a node: words 0 flags, 1 model, 2-10 place, turn and size, 11 child, 12 sibling. The links of node i
 * lead to later ones, so every walk ends. Any other pointer in there may be followed the same way. */
static void fz_fill(u32 at, u32 i) {
    u32 w[16];
    for (int k = 0; k < 16; k++) w[k] = fz_word(i + 1);
    if (rnd() % 8u) w[0] = (rnd() & 0x1Fu) | (rnd() % 2u << 4) | (rnd() % 16u ? 0 : rnd() & 0xFFFFFF00u);
    if (rnd() % 24u) w[11] = fz_node(i + 1);
    if (!w[11]) w[0] |= 16;
    w[12] = rnd() % 5u < 2 ? fz_node(i + 1) : 0;
    memcpy(MEM_RAM_PTR(at), w, 64);
}

static struct { u64 rows, never, cases, refused, stopped, ranges, programs, words, twice, insns, own, rings, watched; } g_f;

/* What a row looks at. The trace sees every operation before it runs: where a temporary's value came from (registers
 * 0-31, or words of memory), and the last operation, the one that refused. A case that a row refuses is changed there,
 * and only there, until the row accepts it. */
typedef struct Origin { u32 n; struct { u32 at; u8 bytes; } o[6]; } Origin;
static Origin g_from[HID_NTEMP];
static u32 g_op, g_t[HID_NTEMP];

static void from_add(Origin *f, u32 at, u32 bytes) {
    if (f->n < 6) { f->o[f->n].at = at; f->o[f->n++].bytes = (u8)bytes; }
}

static void fz_trace(const Sh4 *c, u32 w, const u32 *t) {
    const u32 what = w & 63u, a = (w >> 6) & 31u;
    const s32 d = (s32)(w << 14) >> 25, k = (s32)w >> 18;
    g_op = w;
    memcpy(g_t, t, sizeof g_t);
    Origin f = {0};
    if (what < HID_END && (what >> 3) == HID_TEMP) {
        switch (what & 7u) {
        case HID_R: from_add(&f, a, 4); break;
        case HID_LR: from_add(&f, c->r[a & 15] + (u32)k, 4); break;
        case HID_T: f = g_from[a]; break;
        case HID_LT: from_add(&f, t[a] + (u32)k, 4); break;
        case HID_LK: from_add(&f, g_hid_k[k], 4); break;
        default: break;
        }
    } else if (what == HID_LDB_R || what == HID_LDW_R) from_add(&f, c->r[a & 15] + (u32)k, what == HID_LDB_R ? 1 : 2);
    else if (what == HID_LDB_T || what == HID_LDW_T) from_add(&f, t[a] + (u32)k, what == HID_LDB_T ? 1 : 2);
    else if (what == HID_ALU) {
        f = g_from[a];
        const Origin *y = &g_from[((u32)k >> 6) % HID_NTEMP];
        if (((u32)k & 63u) <= HID_FDIV) for (u32 i = 0; i < y->n; i++) from_add(&f, y->o[i].at, y->o[i].bytes);
    } else return;
    g_from[(u32)d % HID_NTEMP] = f;
}

/* one of the words that a temporary was made of */
static void fz_put(Sh4 *c, const Origin *f, u32 v) {
    if (!f->n) return;
    const u32 i = rnd() % f->n, at = f->o[i].at;
    if (at < 16) c->r[at] = v;
    else if (at < 32) memcpy(&c->fr[at - 16], &v, 4);
    else if (MEM_RAM(at) && !(at & (f->o[i].bytes - 1u)) && ram_unwatched(OFF(at) & ~3u, 4)) /* not a constant in the code */
        memcpy(MEM_RAM_PTR(at), &v, f->o[i].bytes);
}

/* a value for one side of a comparison with y */
static u32 fz_near(u32 y) {
    switch (rnd() % 10u) {
    case 0: case 1: case 2: return y;
    case 3: return y + 1u;
    case 4: return y - 1u;
    case 5: { const f32 v = (f32)(s32)y + 0.5f * (f32)(rnd() % 3u); u32 u; memcpy(&u, &v, 4); return u; }
    case 6: return 0;
    case 7: { f32 v; memcpy(&v, &y, 4); v += (rnd() & 1) ? 1.0f : -1.0f; u32 u; memcpy(&u, &v, 4); return u; }
    default: return fz_word(rnd() % FZ_NODES);
    }
}

/* the row has refused at g_op: another value there. 0: nothing to change */
static int fz_mend(Sh4 *c) {
    const u32 what = g_op & 63u, a = (g_op >> 6) & 31u;
    const s32 d = (s32)(g_op << 14) >> 25, k = (s32)g_op >> 18;
    switch (what) {
    case HID_CHECK_R: c->r[a] = fz_node(0); return 1;
    case HID_CHECK_T: fz_put(c, &g_from[a], rnd() % 3u ? fz_node(0) : 4u * (rnd() % 16u)); return 1; /* or an index */
    case HID_WALK: /* a tree that is not one: another root, or a node where the root always is */
        if (g_from[a].n) fz_put(c, &g_from[a], rnd() % 3u ? fz_node(0) : 4u * (rnd() % 16u));
        else if (MEM_RAM(g_t[a]) && !(g_t[a] & 3) && ram_unwatched(OFF(g_t[a]), 64)) fz_fill(g_t[a], rnd() % FZ_NODES);
        return rnd() % 8u != 0;
    case HID_GUARD: c->r[a] = g_hid_k[k]; return 1;
    case HID_IFEQ: fz_put(c, &g_from[a], fz_near(g_hid_k[k])); return 1;
    case HID_IF:
        if (rnd() & 1) fz_put(c, &g_from[a], fz_near(g_t[d]));
        else fz_put(c, &g_from[d], fz_near(g_t[a]));
        return 1;
    default: return 0;
    }
}

/* the matrix levels in use, of 128 */
static void fz_depth(u32 depth) {
    wr(MX_DEPTH, depth);
    wr(MX_SP, MX_STACK + 64u * (depth ? depth - 1u : 0));
}

static void fz_case(Sh4 *c, const Sh4 *base, const HidRow *row) {
    const u32 sp = FZ_SP + 4u * (rnd() % 1024u);
    g_fz_sp = sp;
    for (int i = 0; i < 48; i++) { const u32 k = rnd() % FZ_NODES; fz_fill(FZ_AREA + 64u * k, k); }
    *c = *base;
    for (int i = 0; i < 16; i++) {
        c->r[i] = rnd() % 8u ? fz_node(0) : fz_word(0);
        c->fr[i] = fz_float();
        c->xf[i] = fz_float();
    }
    c->mach = rnd();
    c->macl = rnd();
    c->fpul = rnd();
    c->sr = (c->sr & ~1u) | (rnd() & 1u);
    for (u32 a = sp - BELOW - 64u; a < sp + ABOVE + 64u; a += 4) wr(a, rnd() % 4u ? fz_node(0) : fz_word(0));
    c->r[15] = sp;
    if (rnd() % 3u) c->r[4] = 0; /* the push's argument: no matrix */
    if (row->go < 256u) wr(sp + row->go, FZ_PC);
    c->pr = row->ret;
    c->pc = HIDDEN_PUSH;
    wr(MX_MAX, 128);
    fz_depth(1u + rnd() % 60u);
    wr(HIDDEN_STEP, 1u + rnd() % 3u);
    wr(HID_WORD0, rnd());
    wr(HID_WORD1, rnd());
    wr(CTX_A, fz_node(0));
    wr(CTX_B, fz_node(0));
    wr(CTX_FLAGS, rnd());
    /* the words at constant addresses that the row loads */
    for (const u32 *op = g_hid_ops + row->ops; (*op & 63u) != HID_END; op++)
        if ((*op & 63u) < HID_END && (*op & 7u) == HID_LK) {
            const u32 at = g_hid_k[(s32)*op >> 18];
            if (at != CTX_A && at != CTX_B && MEM_RAM(at) && ram_unwatched(OFF(at), 4)) wr(at, rnd() % 4u ? fz_node(0) : fz_word(0));
        }
}

/* Does the piece go round for ever? A list of the forged objects may be a ring: the game does not come back from it in a
 * step that is drawn either, so no game has one. */
static int fz_ring(void) {
    if (C->r[15] >= P.want.r[15]) return 0;
    const Sh4 at = *C;
    for (u32 n = 0; n < 100000u; n++) {
        sh4_step1_body(C);
        if (C->pc == at.pc && !memcmp(C->r, at.r, sizeof at.r) && !memcmp(C->fr, at.fr, sizeof at.fr)) return 1;
    }
    return 0;
}

/* The game's code from the push to where the row goes on. 0: it does not come there; -1: nor would the game. */
static int fz_run(void) {
    for (u32 n = 0; n < LONGEST; n++) {
        piece_flush();
        if (C->pc == P.want.pc && C->r[15] == P.want.r[15]) { g_f.insns += n; return 1; }
        const u16 op = mem_fetch16(C->pc);
        piece_store(C->pc, op, 1);
        if (guest_delayed(op)) piece_store(C->pc + 2, mem_fetch16(C->pc + 2), 1);
        sh4_step1_body(C);
    }
    if (fz_ring()) return -1;
    g_bad.ended++;
    SAY("the piece does not come to %08X\n", (unsigned)P.want.pc);
    return 0;
}

/* The CPU is at an instruction of a piece that runs in full after a walk stopped: does it load a word below the piece's
 * r15 (at sp) that the walk has written (`after`) and the piece not yet (`done`)? The tree then lies in stack that nobody
 * owns, which no game code makes: what the piece does with such a word is not looked at. And what it is about to store
 * over is kept in the undo list. */
static struct { u32 a, n; u8 was[8]; } g_undo[40000];
static u32 g_nundo;
static int fz_own(const Mem *was, const Mem *after, u8 *done, u32 lo, u32 sp) {
    const u16 op = mem_fetch16(C->pc);
    for (int slot = 0; slot < 1 + guest_delayed(op); slot++) {
        const u16 o = slot ? mem_fetch16(C->pc + 2) : op;
        u32 a, n;
        if (guest_access(C, o, 0, &a, &n) && MEM_RAM(a) && a < sp && OFF(a) >= lo)
            for (u32 i = (OFF(a) - lo) >> 2; i <= (OFF(a) - lo + n - 1) >> 2 && i < NWORDS; i++)
                if (!done[i] && was->stack[i] != after->stack[i]) return 1;
        if (!guest_access(C, o, 1, &a, &n) || !MEM_RAM(a)) continue;
        g_undo[g_nundo].a = a;
        g_undo[g_nundo].n = n;
        memcpy(g_undo[g_nundo++].was, MEM_RAM_PTR(a), n);
        if (OFF(a) >= lo) for (u32 i = (OFF(a) - lo) >> 2; i <= (OFF(a) - lo + n - 1) >> 2 && i < NWORDS; i++) done[i] = 1;
    }
    return 0;
}

/* The row's walk stopped, and wrote `after` until then: the piece must run from there as it runs from before (as far as it
 * ends). Main RAM is then as it was. */
static void fz_stopped(const HidRow *row, const Mem *after, u32 lo) {
    static Mem was, plain, now;
    static u8 done[NWORDS];
    static Sh4 at;
    at = *C;
    const u32 sp = at.r[15];
    mem_get(&was, lo);
    memset(done, 0, sizeof done);
    for (int k = 0; k < 2; k++) {
        u32 n = 0;
        int own = 0;
        *C = at;
        g_nundo = 0;
        mem_put(k ? after : &was, lo);
        for (; n < 20000u && !(C->pc == row->go && C->r[15] == sp + 4u * row->pop) && C->pc != FZ_PC; n++) {
            if (fz_own(k ? after : &was, after, done, lo, sp)) { own = 1; break; }
            sh4_step1_body(C);
        }
        mem_get(k ? &now : &plain, lo);
        while (g_nundo) { g_nundo--; memcpy(MEM_RAM_PTR(g_undo[g_nundo].a), g_undo[g_nundo].was, g_undo[g_nundo].n); }
        mem_put(&was, lo);
        g_f.own += (u64)own;
        if (own || n == 20000u) return;
    }
    if (memcmp(&now, &plain, sizeof now)) { P.row = row; g_bad.kept++; SAY("what a stopped walk wrote is still there\n"); }
}

/* one row (one case of a place), the place's rows from first on */
static void fz_row(const HidRow *first, const HidRow *row, const Sh4 *base) {
    static Mem after, was;
    static Sh4 c;
    int got = 0;
    u32 last = 0;
    C = &c;
    g_f.rows++;
    for (int i = 0; i < TRIES && got < ACCEPTS; i++) {
        fz_case(&c, base, row);
        /* this row alone first, until its conditions hold; then the place as the game would come to it */
        const u32 lo = OFF(c.r[15]) - BELOW;
        g_hidden_trace = fz_trace;
        for (int k = 0; k < MENDS; k++) {
            Sh4 m = c;
            g_op = HID_END;
            mem_get(&was, lo);
            const int v = hidden_leave(&m, row);
            mem_put(&was, lo);
            last = g_op;
            if (v > 0 || !fz_mend(&c)) break;
        }
        g_hidden_trace = NULL;
        if (!(rnd() % 6u)) fz_depth(rnd() % 8u ? 116u + rnd() % 14u : 0); /* 0: the pop would find none */
        const HidRow *r = first;
        /* now and then a line of the stack, or of the context's words, holds watched code: a row may write nothing there */
        const u32 line = rnd() % 16u ? 0 : (rnd() % 8u ? lo + BELOW + 64u - 4u * (rnd() % 320u) : OFF(CTX_WORDS) + 4u * (rnd() % 9u)) >> 5;
        const u8 code = g_code_line[line];
        if (line) { g_code_line[line] = 1; mem_get(&was, lo); }
        const int v = piece_ask(&r, &after);
        if (line) {
            g_code_line[line] = code;
            g_f.watched++;
            int wrote = 0;
            for (u32 k = 0; k < NWORDS; k++) wrote |= (lo + 4u * k) >> 5 == line && was.stack[k] != after.stack[k];
            for (u32 k = 0; k < 9; k++) wrote |= (OFF(CTX_WORDS) + 4u * k) >> 5 == line && was.ctx[k] != after.ctx[k];
            if (wrote) { g_bad.kept++; SAY("writes into a line with watched code\n"); }
        }
        if (v > 0 && r == row) {
            const int came = fz_run();
            if (came < 0) { g_f.rings++; continue; }
            got++;
            g_f.cases++;
            for (u32 k = 0; k < NWORDS; k++) g_f.words += P.stack[k] != 0;
            if (came) (void)piece_end();
        } else if (v < 0 && g_f.twice < 200000) {
            g_f.stopped++;
            g_f.twice++;
            fz_stopped(r, &after, lo);
            /* such a run may have stored into the code, which is back as it was: its lines are to be watched again */
            c = g_cpu;
            c.pr = row->ret;
            if (!hidden_code_ok() || hidden_row(&c) != first) {
                g_bad.kept++;
                SAY("the code is not as it was after a stopped walk\n");
            }
        } else g_f.refused++;
    }
    if (!got) {
        g_f.never++;
        printf("hidden forge: row %u of %08X never accepted a case: the last operation tried is %u (a %u d %d k %d)\n",
               (unsigned)(row - g_hid_rows), (unsigned)row->ret, (unsigned)(last & 63u), (unsigned)(last >> 6 & 31u),
               (int)((s32)(last << 14) >> 25), (int)((s32)last >> 18));
    }
    C = &g_cpu;
}

static u32 fz_hash(u32 lo, u32 n) {
    u32 h = 2166136261u;
    for (u32 i = 0; i < n; i++) h = (h ^ g_ram[OFF(lo) + i]) * 16777619u;
    return h;
}

/* a guest store into a code range: the rows that rest on it must be off, and on again when it is undone */
static void fz_guard(const HidCode *k, u32 ret) {
    static const HidRow none = {0};
    Sh4 c = g_cpu;
    const u32 a = k->lo + 2u * (rnd() % (k->bytes / 2u)), was = mem_read16(a);
    c.pr = ret;
    P.row = ret ? hidden_row(&c) : &none;
    if (!P.row) P.row = &none;
    mem_write16(a, (u16)(was ^ (1u << (rnd() & 15))));
    c.code_gen = g_cpu.code_gen;
    const int blind = ret ? hidden_row(&c) != NULL : hidden_code_ok();
    mem_write16(a, (u16)was);
    c.code_gen = ++g_cpu.code_gen; /* a "no" stands until the next store into watched code (hidden.c hidden_row) */
    const int again = ret ? hidden_row(&c) != NULL : hidden_code_ok();
    g_f.ranges++;
    if (blind) { g_bad.used++; SAY("the guard does not see a change at %08X\n", (unsigned)a); }
    if (!again) { g_bad.used++; SAY("the guard stays off after a change at %08X\n", (unsigned)a); }
}

static int fz_load(const char *dir, const char *name, u32 at) {
    char path[600];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE *f = fopen(path, "rb");
    if (!f) { printf("hidden forge: cannot read %s\n", path); return 0; }
    const size_t n = fread(MEM_RAM_PTR(at), 1, RAM_SIZE - OFF(at), f);
    fclose(f);
    mem_code_write_range(OFF(at), (u32)n);
    return n != 0;
}

/* Vertex welds. The loop's frame, two bones with their matrices, two objects with points and normals; half of them with a
 * matrix that has no inverse; the kinds that read both bones, and the second bone unknown now and then. The whole weld,
 * its vertices too, runs with the rule and without it from the same state: main RAM must be alike but for the first
 * matrix, and so must the registers. */
#define FW_DATA (FZ_END + 0x1000u)  /* the weld, its objects, models, points and index pairs */
#define FW_BYTES 0x1000u
static void fw_matrix(u32 at) {
    f32 m[16];
    for (int i = 0; i < 16; i++) { const u32 u = fz_float(); memcpy(&m[i], &u, 4); if (rnd() % 8u) m[i] /= 1000.0f; }
    if (rnd() % 4u) { m[3] = m[7] = m[11] = 0; m[15] = 1; }
    const u32 k = rnd() % 12u, row = rnd() % 4u;
    for (int i = 0; i < 4; i++) {   /* no inverse: a row or a column of 0, two alike, all 0 */
        if (k == 0) m[4 * row + (u32)i] = 0;
        if (k == 1) m[4u * (u32)i + row] = 0;
        if (k == 2) m[4 * row + (u32)i] = m[4 * ((row + 1) & 3) + (u32)i];
        if (k == 3) m[i] = m[i + 4] = m[i + 8] = 0;
    }
    memcpy(MEM_RAM_PTR(at), m, 64);
}

/* one of the loop's four matrices without an inverse: a row or a column of 0, or all 0, the rest small numbers */
static u32 weld_other(u32 which) {
    f32 m[16];
    const u32 k = rnd() % 3u, row = rnd() % 4u, at = WELD_AREA + 64u * which;
    for (int i = 0; i < 16; i++) m[i] = (f32)((int)(rnd() % 2001u) - 1000) / 10.0f;
    for (u32 i = 0; i < 16; i++) if (k == 2 || (k ? i & 3u : i >> 2) == row) m[i] = 0;
    memcpy(MEM_RAM_PTR(at), m, 64);
    return at;
}

static u64 fw_cases, fw_left, fw_again, fw_other;
static void fz_weld(const Sh4 *base, u32 cases) {
    static Sh4 a, b;
    u8 *const first = malloc(3u * 0x100000u);
    if (!first) { g_bad.ended++; return; }
    u8 *const after = first + 0x100000u, *const plain = after + 0x100000u;
    /* what a weld may write lies in these: 8C780000-8C800000 (the loop's matrices, the matrix stack) and 8CF00000-8CF80000 */
    static const u32 k_at[2] = {0x8C780000u, 0x8CF00000u};
    C = &a;
    for (u32 i = 0; i < cases && bad() < 1000; i++) {
        a = *base;
        for (int k = 0; k < 16; k++) { a.r[k] = fz_word(0); a.fr[k] = fz_float(); a.xf[k] = fz_float(); }
        a.mach = rnd(); a.macl = rnd(); a.fpul = rnd(); a.sr = (a.sr & ~1u) | (rnd() & 1u);
        const u32 sp = FZ_SP + 4u * (rnd() % 1024u), weld = FW_DATA + 0x20u, m1 = WELD_AREA, m2 = m1 + 64, m3 = m1 + 128, m4 = m1 + 192;
        for (u32 k = 0; k < 192; k++) wr(sp - 512u + 4u * k, fz_word(0));
        for (u32 k = 0; k < FW_BYTES; k += 4) wr(FW_DATA + k, fz_float());
        const u32 k_frame[20][2] = {{40, m4}, {44, m3}, {48, m2}, {52, m1}, {56, m4}, {60, m3}, {64, m2}, {68, m1}, {80, m3}, {84, m4},
                                    {88, m1}, {92, m2}, {96, m4}, {100, m1}, {104, m1}, {108, m3}, {112, m2}, {116, m2}, {120, m1}, {0, 0}};
        for (int k = 0; k < 20; k++) wr(sp + k_frame[k][0], k_frame[k][1]);
        const u32 one = FW_DATA + 0x100u, two = one + 0x40u, bones = 2u + rnd() % 40u;
        for (u32 k = 0; k < 2; k++) {               /* the objects, their models, 32 points and normals each */
            const u32 o = k ? two : one, model = FW_DATA + 0x200u + 0x40u * k, at = FW_DATA + 0x400u + 0x300u * k;
            wr(o + 4, model); wr(model, at); wr(model + 4, at + 0x180u);
        }
        const u32 pairs = FW_DATA + 0xA00u, kind = rnd() % 6u ? 2 : rnd() % 3u ? 1 + 2 * (rnd() & 1) : rnd() % 10u;
        for (u32 k = 0; k < 64; k++) mem_write16(pairs + 2 * k, (u16)(rnd() & 31u));
        wr(weld, fz_node(0)); wr(weld + 4, one); wr(weld + 8, two);
        mem_write16(weld + 12, (u16)((1 + rnd() % 6u) | kind << 8));
        mem_write16(weld + 14, (u16)(rnd() % bones | (rnd() % 8u ? rnd() % bones : 0xFF) << 8));
        wr(weld + 16, FW_DATA + 0xB00u); wr(weld + 20, pairs); wr(weld + 24, 0);
        wr(0x8C78B388u, bones);
        for (u32 k = 0; k < bones; k++) fw_matrix(0x8C789388u + 64u * k);
        for (u32 k = 0; k < 4; k++) fw_matrix(m1 + 64u * k);
        const u32 depth = 1u + rnd() % 60u;
        wr(MX_DEPTH, depth); wr(MX_SP, MX_STACK + 64u * (depth - 1u)); wr(MX_MAX, 128);
        a.r[15] = sp; a.r[14] = weld; a.r[13] = 0x8C638E0Cu; a.r[12] = 0x8C638E68u; a.r[11] = 0; a.r[10] = FZ_AREA; a.r[9] = HIDDEN_POP;
        a.r[8] = FZ_AREA + 0x120u; a.fr[13] = 0; a.fr[14] = 0x3F800000u; a.fr[15] = 0x3F000000u;
        a.pr = a.pc = HIDDEN_WELD;
        b = a;
        for (int k = 0; k < 2; k++) memcpy(first + 0x80000u * (u32)k, MEM_RAM_PTR(k_at[k]), 0x80000u);
        const u32 left = g_hidden_inv;
        const u64 again = g_weld_again;
        g_hidden_on = 1;
        const int r = weld_run(&b, 1, sp, WELD_NEXT);
        g_hidden_on = 0;
        for (int k = 0; k < 2; k++) {
            memcpy(after + 0x80000u * (u32)k, MEM_RAM_PTR(k_at[k]), 0x80000u);
            memcpy(MEM_RAM_PTR(k_at[k]), first + 0x80000u * (u32)k, 0x80000u);
        }
        const u32 depth2 = rd(MX_DEPTH), top2 = rd(MX_SP); /* (a kind that is not one pops without a push) */
        wr(MX_DEPTH, depth); wr(MX_SP, MX_STACK + 64u * (depth - 1u));
        if (!r || !weld_run(&a, 0, sp, WELD_NEXT)) { SAYW("the weld does not end\n"); continue; }
        if (rd(MX_DEPTH) != depth2 || rd(MX_SP) != top2) SAYW("the matrix stack is at another level\n");
        for (int k = 0; k < 2; k++) memcpy(plain + 0x80000u * (u32)k, MEM_RAM_PTR(k_at[k]), 0x80000u);
        weld_cpu(&b, &a);
        memcpy(after + (HIDDEN_WELD_MX - k_at[0]), plain + (HIDDEN_WELD_MX - k_at[0]), WELD_BYTES);
        if (memcmp(after, plain, 0x100000u)) {
            u32 k = 0;
            while (after[k] == plain[k]) k++;
            SAYW("%08X, r15%+d, is another byte with the rule\n", (unsigned)(k_at[k >> 19] + (k & 0x7FFFFu)),
                 (int)(k_at[k >> 19] + (k & 0x7FFFFu) - sp));
        }
        fw_cases++;
        fw_left += g_hidden_inv != left;
        fw_again += g_weld_again != again;
        if (g_hidden_inv == left || g_weld_again != again) continue;
        /* Behind a weld whose first inverse was left out and whose second matrix has one: another place calls the inverse at
         * the same stack height, for a matrix that has none (a row of zeros). It must come back to where it was called. */
        const u32 back = 0x8C020000u + 4u * (rnd() & 0xFFFFu), m = weld_other(rnd() & 3u);
        a.r[4] = m; a.r[15] = sp; a.pr = back; a.pc = WELD_INVERSE;
        b = a;
        for (int k = 0; k < 2; k++) memcpy(first + 0x80000u * (u32)k, MEM_RAM_PTR(k_at[k]), 0x80000u);
        g_hidden_on = 1;
        const int r2 = weld_run(&b, 1, sp, back);
        g_hidden_on = 0;
        for (int k = 0; k < 2; k++) {
            memcpy(after + 0x80000u * (u32)k, MEM_RAM_PTR(k_at[k]), 0x80000u);
            memcpy(MEM_RAM_PTR(k_at[k]), first + 0x80000u * (u32)k, 0x80000u);
        }
        if (!r2 || !weld_run(&a, 0, sp, back)) { SAYW("an inverse that no weld called does not end\n"); continue; }
        for (int k = 0; k < 2; k++) memcpy(plain + 0x80000u * (u32)k, MEM_RAM_PTR(k_at[k]), 0x80000u);
        weld_cpu(&b, &a);
        if (memcmp(after, plain, 0x100000u)) SAYW("an inverse that no weld called leaves other memory with the rule\n");
        fw_other++;
    }
    free(first);
    C = &g_cpu;
}

long hid_forge(const char *dir) {
    char path[600], line[600];
    hid_env();
    g_who = "forge";
    g_recomp_enabled = 0;
    if (getenv("SA_HIDDEN_SEED")) g_rng = strtoull(getenv("SA_HIDDEN_SEED"), NULL, 0) * 2654435769ull | 1u;
    for (int i = 0; i < 16; i++) rnd();
    snprintf(path, sizeof path, "%s/list.txt", dir);
    FILE *list = fopen(path, "r");
    if (!g_hid_nmain) { printf("hidden forge: %s\n", NO_TABLE); return 1; }
    if (!list) { printf("hidden forge: cannot read %s\n", path); return 1; }
    if (!hidden_code_ok()) { printf("hidden forge: the game's code is not the one the table was made from\n"); return 1; }
    u8 *keep = malloc(RAM_SIZE), *seen = calloc(g_hid_nrows, 1);
    if (!keep || !seen) { printf("hidden forge: out of memory\n"); return 1; }
    memcpy(keep, g_ram, RAM_SIZE);
    Sh4 base = g_cpu;
    base.irq_dirty = 1;
    base.stop = 0;
    base.slice_left = 0x7FFFFFFF;
    base.fpscr &= ~(FPSCR_PR | FPSCR_SZ);
    sh4_fpu_host_end((int)(base.fpscr & 1u));
    printf("hidden forge: %u rows, plant %d, FPSCR %08X\n", (unsigned)g_hid_nrows, g_hidden_plant, (unsigned)base.fpscr);
    for (u32 i = 0; i < g_hid_nmain; i++) fz_guard(&g_hid_main[i], 0);
    static struct { char name[40]; u32 at; char with[200]; } prog[256];
    int nprog = 0;
    while (nprog < 256 && fgets(line, sizeof line, list)) {
        unsigned at;
        int used = 0;
        if (sscanf(line, "%39s %x %n", prog[nprog].name, &at, &used) < 2) continue;
        prog[nprog].at = at;
        snprintf(prog[nprog].with, sizeof prog[nprog].with, "%s", line + used);
        nprog++;
    }
    fclose(list);
    for (int p = 0; p < nprog && bad() < 1000; p++) { /* a planted fault: enough of it */
        memcpy(g_ram, keep, RAM_SIZE);
        mem_code_write_range(0, RAM_SIZE);
        if (strcmp(prog[p].name, "1ST_READ")) { /* the main program is there */
            if (!fz_load(dir, prog[p].name, prog[p].at)) { g_bad.kept++; continue; }
            char *t = strtok(prog[p].with, " \r\n");
            for (; t; t = strtok(NULL, " \r\n"))
                for (int q = 0; q < nprog; q++)
                    if (!strcmp(prog[q].name, t) && strcmp(t, "1ST_READ") && !fz_load(dir, t, prog[q].at)) g_bad.kept++;
        }
        g_cpu.code_gen++;
        g_f.programs++;
        for (u32 i = 0; i < FZ_NODES; i++) fz_fill(FZ_AREA + 64u * i, i);
        if (!p) fz_weld(&base, WELDS);
        for (u32 i = 0; i < g_hid_nrows && bad() < 1000; i++) {
            if (i && g_hid_rows[i].ret == g_hid_rows[i - 1].ret) continue;
            Sh4 c = g_cpu;
            c.pr = g_hid_rows[i].ret;
            const HidRow *first = hidden_row(&c);
            if (!first || seen[first - g_hid_rows]) continue;
            /* is it really this program's? */
            const HidGroup *g = &g_hid_groups[first->group];
            P.row = first;
            for (u32 k = 0; k < g->count; k++) {
                const HidCode *r = &g_hid_code[g_hid_members[g->first + k]];
                if (fz_hash(r->lo, r->bytes) != r->hash) { g_bad.used++; SAY("a row without its stage's code\n"); break; }
            }
            for (const HidRow *r = first;; r++) {
                seen[r - g_hid_rows] = 1;
                fz_row(first, r, &base);
                if (!(r->levels & HID_MORE)) break;
            }
            for (u32 k = 0; k < g->count; k++) fz_guard(&g_hid_code[g_hid_members[g->first + k]], first->ret);
        }
    }
    u32 left = 0;
    for (u32 i = 0; i < g_hid_nrows; i++)
        if (!seen[i]) {
            left++;
            printf("hidden forge: row %u of %08X never came up\n", (unsigned)i, (unsigned)g_hid_rows[i].ret);
        }
    sh4_fpu_host_end(0);
    memcpy(g_ram, keep, RAM_SIZE);
    mem_code_write_range(0, RAM_SIZE);
    free(keep);
    free(seen);
    printf("hidden forge: %llu programs, %llu rows (%u of the table never came up, %llu never accepted), %llu cases accepted and run,"
           " %llu refused, %llu walks stopped (%llu in stack that nobody owns), %llu code ranges changed; %llu words compared that"
           " are not 0, %llu instructions; %llu lists that end nowhere, %llu cases with watched code\n",
           U(g_f.programs), U(g_f.rows), left, U(g_f.never), U(g_f.cases), U(g_f.refused), U(g_f.stopped), U(g_f.own), U(g_f.ranges),
           U(g_f.words), U(g_f.insns), U(g_f.rings), U(g_f.watched));
    printf("hidden forge: %llu vertex welds, the first inverse left out of %llu, %llu of those done again in full, %llu followed by"
           " another place's inverse of a matrix that has none\n", U(fw_cases), U(fw_left), U(fw_again), U(fw_other));
    return bad_report() + (long)left + (long)g_f.never;
}

/* Host only: the proof of the whole functions (core/whole.h), through the hooks that whole.h keeps for it.
 *
 * SA_WHOLE_SHADOW=1: the shadow run. A call of a whole function, by its row or direct, runs several times from the same
 * state: first by the interpreter, instruction by instruction and with no native, until the game is back at the return address
 * with the same r15 (the reference: it shares no line with the generated code, the natives or the runtime); then by the whole
 * function. After each run all that the program holds is put back: every page that the run wrote was kept when it was first
 * written (the program's data, video and sound memory are read-only for the while, and the fault handler keeps the page and
 * lets the store go on). Compared are the final bytes, never the list of stores:
 *   - all 16 MB of main RAM (so the stack below r15 too, dead words included), the video memory and the sound memory;
 *   - the registers. A difference in one that a call need not keep (r0-r7, fr0-fr11, T, fpul, mach, macl) is no fault yet:
 *     the way on from the return address is run from both states, side by side, and such a register must be written before
 *     anybody reads it (no other register, no byte and no branch may come out different);
 *   - what the drawing hardware was sent (the state log's stream hash), and the state of the hardware (its ex hash: the store
 *     queues, the Holly and P4 registers, the timers, the sound chip; and the interrupts that wait);
 *   - the instructions charged to the slice (a slice must end at the interpreter's instruction). Told apart, not a fault, only
 *     while the triangle filter runs, which counts its work otherwise (SA_TRIFAR=1, or a recording made with it);
 *   - that stores were counted when there were any (the idle detector takes a loop without them for a wait).
 * Then the call is run again as the game runs it (or by the interpreter, when it was wrong), so the game goes on exactly as
 * without the check, and every call after a wrong one is judged from a right state.
 *
 * SA_WHOLE_LEAVES=N (default 2): forced leaves. The same call N times more, each time leaving at one of the tests that it met
 * (the way out taken least so far), the rest done by the interpreter: the state that a leave hands over is whole, or the end
 * comes out different.
 *
 * SA_WHOLE_BEND=N (default 0): bent calls. The recordings do not take every way through a function. So the same call N times
 * more, each time with some of the words that it reads (and its arguments) bent before it starts: a bit turned, 0, 1, -1, a
 * constant of the code, another word that it read, a strange float. Whatever the state, the interpreter and the whole function
 * must make the same of it, all registers included; then once more with a forced leave. A bend that brings the interpreter to
 * an instruction or to a side of a branch that no compared call has seen is kept, and more are built on it. A bent call whose
 * reference touches a device, writes over code, reads or writes at an odd place or does not come back is not compared (counted). SA_WHOLE_COVER=FILE: at the
 * end, every instruction of the whole functions that was compared, with the sides of its branch (tools/test/whole_cover.py
 * says what is left).
 *
 * SA_WHOLE_GOALS=N (default 0): aimed ones. The interpreter's run notes for every register where its value comes from: a word
 * that the call read, or an argument. For a branch one of whose sides no compared call has taken, that word or argument is
 * bent, N times a call as long as there is such a branch on its way: to the value that it is compared with, one beside it, its
 * bits set or cleared.
 *
 * SA_WHOLE_STORM=N (default 0): the call N times more as the game would run it, by its row and the dispatcher's loop, in bad
 * weather: leaves at one test in two to seven, the rest by the blocks; the slice ends anywhere, and new ones begin; rows refuse
 * and calls in a circle go the general way, now yes, now no, as if the host's stack were full; a store (of the same bytes) into
 * the code of a function that is running. So whole functions, their blocks and their waiting calls stand above each other in
 * every order. The end must be the reference's.
 *
 * SA_WHOLE_FORGE=N (default 0): N times more with a forged callee: one of the routines that the call calls does something else,
 * for the interpreter and for the look-up alike: it changes registers, kept ones too; it puts every register on the stack; it
 * comes back to another address, or never; it changes the FPU's mode; it stores into the code of the function that waits for it;
 * it calls that function again. Or another whole function that it calls direct comes back as if somebody had written over its
 * frame: with a register changed that it had put on the stack, or to another address. Once more with a forced leave, and half
 * of the time in a slice that ends inside.
 *
 * SA_WHOLE_PATCH=N (default 0): N times more with changed code: a constant or an instruction of the whole functions is another
 * one before the call. The interpreter runs what stands there; so must the game, by the blocks and the interpreter.
 *
 * SA_WHOLE_REF=1: the reference is not the interpreter but the blocks and the natives as they are set, the whole functions shut.
 * With the apps' switches some natives do less than the game's code does and count otherwise (the far triangles, the hidden
 * pieces), and the functions must do exactly what the blocks do, the count of instructions too. Without forged callees and
 * changed code.
 *
 * SA_WHOLE_FORCE=N[:SEED]: no shadow; the whole recording with a leave at one test in N, the rest by the blocks, as the game
 * goes on after an interrupt. The state lines must be the ones of a run without it.
 *
 * SA_WHOLE_FIRST=N, SA_WHOLE_EVERY=N: of each function the first N calls (default 64) and then every N-th (default 512; 0:
 * none) are run this way. SA_WHOLE_ONLY=PC,...: these functions only. SA_WHOLE_SEED=N. The last lines ("whole-shadow:",
 * "whole-leaves:", "whole-force:") hold the verdict: a proof has "failed 0", and every function and every way out counted.
 * With a fault the runner's exit code is 3; SA_WHOLE_END=1: it ends at the first one. */
#ifdef _WIN32
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <process.h> /* _exit */
#include <xmmintrin.h>
#undef FORCEINLINE /* core types.h has its own */

#include "core/whole.h"
#if WHOLE_BUILT
#include "core/hw/dc_hw.h"
#include "core/hw/mem.h"
#include "core/natives/native_common.h" /* sh4_step1_body */
#include "core/natives/trifar_guest.h"  /* g_trifar_on */
#include "core/video/ta.h"

void recomp_host_state(void (*f)(void *p, size_t n));          /* the look-up's arrays that lie on the heap */
void whole_host_state(void (*f)(void *p, size_t n));
void ta_host_room(void);                                       /* no capture array grows from here on */

#define PAGE 4096u
#define KEEP_MAX 16384u            /* pages one run may write: more than there are */
/* the pages of the three memories that are compared, numbered one memory after the other. Main RAM is a static array and the
 * other two are allocated: each may start inside a page */
#define MEM_PAGES (RAM_SIZE / PAGE + VRAM_SIZE / PAGE + ARAM_SIZE / PAGE + 6u)
#define RANGES 48u
#define STEP_MAX 30000000u         /* instructions of one call by the interpreter */
#define IRQ_MAX 1500000u           /* the same with an interrupt let in: one that does not come back sooner is no comparison */
#define TESTS_MAX 65536u
#define WAY_ON 32768u              /* instructions looked at behind the return address */
#define WAY_WORDS 56u
#define TOLD_MAX 60u
#define LOADS 1024u                /* the words a call reads, a sample of them */
#define MARKS 65536u
#define BENDS 12u                  /* changes of one bent call */
#define BENT_MAX 400000u           /* instructions of a bent call */
#define TRACK 8192u                /* words that a call read, in their order (goals) */
#define GOALS 64u                  /* branches of a call of which one side has never been compared */
#define ARG 0xF000u                /* where a value comes from: a register as the call got it (+ 0 to 31), else 1 + a load's number; 0: from neither */
#define FORGE 0x8CFFE000u          /* where a forged routine stands, for the while of a run (undone with the rest) */

/* [lo, hi): whole pages; the rest is copied to edge (and ref: the reference's, of a memory that is compared) */
typedef struct Range { u8 *p; size_t n; u8 *lo, *hi, *edge, *ref; } Range;
typedef struct Mem { u8 *p, *base; u32 size, first, pages, addr; } Mem; /* base: the page p lies in; addr: the game's address */

typedef struct Fn {
    u64 seen, run, same, out, bad, left; /* met; shadowed; compared; not comparable; wrong; left by itself */
    u64 spare, spare_dead, spare_open;   /* registers that differ; never read; the way on was too short to tell */
    u64 count;                           /* the slice differs */
    u64 leaves, leaves_bad;
    u64 insns;
    u64 bent, bent_out, bent_bad, bent_new; /* bent calls compared; not comparable; wrong; with something new */
    u64 bent_sync;                       /* of the bent calls: ended at a sync point (a wait inside, or it never came back) */
    u64 patched, patched_out, patched_bad; /* calls with changed code: compared; not comparable; wrong */
    u64 forged, forged_out, forged_bad;  /* calls with a forged callee: compared; not comparable; wrong */
    u64 storms, storms_bad, storms_old, storms_past; /* storms; wrong; wrong, but the blocks alone are wrong too; ended past the call */
} Fn;

typedef struct Bend { u32 at, v, by; u8 size, reg; } Bend; /* reg: 1 + n: rn, 17 + n: frn, 0: memory, 254: fpscr, 255: code; by: the load it was made for */
typedef struct Load { u32 at, size, by; } Load; /* by: the instruction, if it is one of a whole function */
typedef struct Goal { u32 br, other; Load l; u16 arg; u8 side; } Goal; /* br: the branch; side: the one not seen; other: what the value was compared with; arg: the argument, or the load */

/* Everything of the check lives here, outside the program's data, so that putting the data back leaves it alone. */
typedef struct State {
    int on, in, armed, mode;             /* mode: what the force hook does */
    u32 first, every, leaves, seed, rng, only_n;
    u32 only[64];
    Range r[RANGES];
    u32 nr;
    u32 n;                               /* pages kept by the run that is on */
    u8 *addr[KEEP_MAX];
    u32 fin_n;                           /* the reference's pages of the three memories */
    u32 fin_page[MEM_PAGES];
    s32 fin_at[MEM_PAGES];
    Mem mem[3];
    u32 ntests, nplain, target, taken_at; /* nplain: the tests that the plain run met: test[] */
    u32 test[TESTS_MAX];
    u32 told;
    u64 calls;
    u64 why[3];                          /* not comparable: a stop, a sync point, too long */
    u64 passes, pages;
    int end;                             /* SA_WHOLE_END */
    struct { u32 fn, pc; u64 n; } went[64]; /* where the plain runs left by themselves */
    u32 nwent;
    u32 bend;                            /* SA_WHOLE_BEND */
    u32 nload, sawload;
    Load load[LOADS];
    u32 nown, sawown;
    Load own[LOADS];                     /* the loads of the whole functions themselves */
    u32 nconst, sawconst, konst[64];     /* constants of the instructions that ran */
    Bend b[BENDS];
    u32 nb;
    int bent;                            /* a bent call is on */
    u32 most;                            /* instructions that walk may take */
    u32 nirq;                            /* interrupts taken inside compared runs */
    s32 given;                           /* the slices of the run that is on */
    u32 goals;                           /* SA_WHOLE_GOALS */
    Load tl[TRACK];
    u32 ntl, tother;                     /* tother: what the last comparison compared with */
    u16 src[36];                         /* r0 to r15, fr0 to fr15, T, FPUL, MACL: where the value comes from (ARG) */
    struct { u32 at; u16 src; } msrc[4096]; /* the words that the call wrote: where they came from */
    Goal goal[GOALS], aim[GOALS], aim0[GOALS]; /* of the last walk; of the state that is bent further; of the call as it is */
    u32 ngoal, sawgoal, naim, naim0;
    u64 goal_n, goal_hit;                /* aimed calls compared; with something new */
    u32 storm;                           /* SA_WHOLE_STORM */
    u32 st_leave, st_code;               /* a leave at one test in so many; a store into code at this test. 0: none */
    int st_floor, st_slice, st_stored;
    uintptr_t floor;
    u64 st_n[4];                         /* leaves, stores into code, rows that refused by the floor, slices begun */
    u32 mark[MARKS], nmark;
    int how;                             /* how the reference ended: BACK or SYNC */
    u32 forge;                           /* SA_WHOLE_FORGE */
    u32 ncallee;
    u32 callee[32];                      /* whom the whole functions' code called */
    u8 callee_pr[32], redir_pr;          /* the word of the caller's frame, from r15 up, that holds its own return address; 255: none near */
    u32 ndirect, direct[32];             /* the whole functions that it called */
    u32 post_fn, post_ret, post_sp, post_reg, post_v; /* one of them comes back with this register (r8 to r14; 16: PR) changed: xor, for PR add */
    int post_in, post_done;
    u32 npr, pr_at[16];                  /* where the return addresses were stored that are not loaded again yet */
    u32 nlit, lit[64];                   /* the literals that the whole functions' code read */
    u32 patch;                           /* SA_WHOLE_PATCH */
    int blocks;                          /* SA_WHOLE_REF: the blocks are the reference */
    u32 redir, redirs, redir_else;       /* the callee whose place the forged routine takes; how often; by other code */
    u32 self;                            /* the function that is checked */
    int last_of;                         /* the last instruction was a call by a whole function's code */
    struct { u32 pc; int yes; } form[512]; /* the callees met so far: a native with a called form? */
    u32 nform;
    u64 pt_ran;                          /* calls with changed code in which whole functions ran all the same */
    int patching;
    u32 fg_irq;
    int fg_shut, fg_form;                /* no row opens once the forged callee has run; the callee is a native with a called form */
    u64 fg_n[16], fg_else;               /* per kind; not judged: the function whose frame was to be changed ran by the blocks */
    u64 fg_sync, fg_far;        /* ended at a sync point; the slice ended inside */
    int stopped;                         /* the run came to the return address in the dispatcher's loop */
    u32 went_at;                         /* where the last plain run left; 0: it did not */
    u32 way[WAY_ON + 1][WAY_WORDS];
    char way_text[96];          /* what a register that differs was read into */
    /* SA_WHOLE_FORCE */
    u32 force_n;
    u64 force_tests, force_left;
    u32 fpu_on, fpu_n;                   /* 1 + the test at which a function went on with PR or SZ set; how often */
} State;

static State *g_s;     /* written once, before the first run */
static u8 *g_keep, *g_fin; /* the pages' bytes before the run; the reference's pages after it */
static u32 *g_site_left; /* per way out: how often it was taken */
static u8 *g_seen;       /* per instruction of main RAM: OF: of a whole function; RAN: compared; YES, NO: its branch taken, not.
                          * Shifted by four: the same in the reference that is on */
enum { OF = 1, RAN = 2, YES = 4, NO = 8 };
static u8 *g_aimed;      /* per instruction: how often a bend was aimed at this branch */
static u8 *g_tried, *g_bent; /* per instruction: bends made for the word that it loads; bent calls compared with one */
static Fn *g_fn;

static u32 rnd(void) {
    g_s->rng = g_s->rng * 1664525u + 1013904223u;
    return g_s->rng >> 8;
}

/* ---- keeping and putting back ---- */
static LONG CALLBACK on_fault(EXCEPTION_POINTERS *e) {
    State *const s = g_s;
    const EXCEPTION_RECORD *x = e->ExceptionRecord;
    if (!s || !s->armed || x->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || x->NumberParameters < 2 || x->ExceptionInformation[0] != 1)
        return EXCEPTION_CONTINUE_SEARCH;
    u8 *const p = (u8 *)(x->ExceptionInformation[1] & ~(ULONG_PTR)(PAGE - 1));
    for (u32 i = 0; i < s->nr; i++)
        if (p >= s->r[i].lo && p < s->r[i].hi) {
            DWORD was;
            memcpy(g_keep + (size_t)s->n * PAGE, p, PAGE);
            s->addr[s->n++] = p;
            VirtualProtect(p, PAGE, PAGE_READWRITE, &was);
            return EXCEPTION_CONTINUE_EXECUTION;
        }
    return EXCEPTION_CONTINUE_SEARCH;
}

static void range_add(void *p, size_t n) {
    State *const s = g_s;
    if (!p || !n) return;
    if (s->nr >= RANGES) { printf("wholecheck: too many ranges\n"); exit(1); }
    Range *r = &s->r[s->nr++];
    r->p = (u8 *)p;
    r->n = n;
    r->lo = (u8 *)(((uintptr_t)p + PAGE - 1) & ~(uintptr_t)(PAGE - 1));
    r->hi = (u8 *)(((uintptr_t)p + n) & ~(uintptr_t)(PAGE - 1));
    if (r->hi <= r->lo || r->hi - r->lo < 4 * PAGE) r->lo = r->hi = (u8 *)p; /* small: copied whole */
    r->edge = (u8 *)malloc(n - (size_t)(r->hi - r->lo) + 1);
    r->ref = NULL;
    if (p == g_vram || p == g_aram) r->ref = (u8 *)malloc(n - (size_t)(r->hi - r->lo) + 1);
}
static void edges(int back) {
    State *const s = g_s;
    for (u32 i = 0; i < s->nr; i++) {
        Range *r = &s->r[i];
        const size_t a = (size_t)(r->lo - r->p), b = r->n - (size_t)(r->hi - r->p);
        if (back) { memcpy(r->p, r->edge, a); memcpy(r->hi, r->edge + a, b); }
        else { memcpy(r->edge, r->p, a); memcpy(r->edge + a, r->hi, b); }
    }
}
static void protect(DWORD how) {
    State *const s = g_s;
    DWORD was;
    for (u32 i = 0; i < s->nr; i++)
        if (s->r[i].hi > s->r[i].lo && !VirtualProtect(s->r[i].lo, (size_t)(s->r[i].hi - s->r[i].lo), how, &was)) {
            printf("wholecheck: VirtualProtect failed (%lu)\n", GetLastError());
            exit(1);
        }
}
static void arm(void) {
    State *const s = g_s;
    fflush(stdout); /* its state is among the program's data: nothing waits in it */
    edges(0);
    s->n = 0;
    s->fpu_on = 0;
    s->passes++;
    protect(PAGE_READONLY);
    s->armed = 1;
}
static void disarm(void) {
    State *const s = g_s;
    s->armed = 0;
    protect(PAGE_READWRITE);
    s->pages += s->n;
}
static void undo(u32 csr) {
    State *const s = g_s;
    for (u32 i = 0; i < s->n; i++) memcpy(s->addr[i], g_keep + (size_t)i * PAGE, PAGE);
    edges(1);
    _mm_setcsr(csr);
}

/* ---- what a run leaves ---- */
typedef struct End { Sh4 cpu; s32 used; u32 ta, stores, hw, irq, sq[16]; u32 p4[256 * 64]; } End;
static End *g_e0, *g_e1; /* the reference's, the other one's */

static u32 g_stores0; /* c->mem_stores at the call */
static Sh4 g_c0;      /* the registers at the call */
/* Before disarm: what the hashes change on their way (the sound chip's owed work) is undone with the rest. */
static void end_take(End *e, Sh4 *c) {
    u32 ta;
    e->cpu = *c;
    e->used = g_s->given - c->slice_left;
    e->stores = c->mem_stores - g_stores0;
    e->ta = dc_ta_ep_take();
    memcpy(e->sq, g_sq, sizeof e->sq);
    memcpy(e->p4, g_p4, sizeof e->p4);
    *c = g_c0; /* the hashes take the registers too: those are compared one by one */
    dc_extra_hash(&ta, &e->hw);
    e->irq = dc_cpu_hash();
    *c = e->cpu;
}

/* the memories' pages by number */
static inline u32 page_no(const u8 *p) {
    for (u32 k = 0; k < 3; k++) {
        const Mem *m = &g_s->mem[k];
        if (p >= m->base && p < m->p + m->size) return m->first + (u32)(p - m->base) / PAGE;
    }
    return ~0u;
}
static inline const Mem *page_mem(u32 pg) { return &g_s->mem[pg >= g_s->mem[2].first ? 2 : pg >= g_s->mem[1].first ? 1 : 0]; }
static inline u8 *page_at(u32 pg) { const Mem *m = page_mem(pg); return m->base + (size_t)(pg - m->first) * PAGE; }
/* the part of page pg that belongs to its memory: [*from, the result) */
static inline u32 page_part(u32 pg, u32 *from) {
    const Mem *m = page_mem(pg);
    const ptrdiff_t o = page_at(pg) - m->p; /* its offset in the memory */
    *from = o < 0 ? (u32)-o : 0;
    return o + (ptrdiff_t)PAGE > (ptrdiff_t)m->size ? (u32)((ptrdiff_t)m->size - o) : PAGE;
}
static void mems_init(void) {
    u8 *const p[3] = {g_ram_arr, g_vram, g_aram};
    const u32 n[3] = {RAM_SIZE, VRAM_SIZE, ARAM_SIZE}, at[3] = {0x8C000000u, 0xA4000000u, 0xA0800000u};
    u32 first = 0;
    for (u32 k = 0; k < 3; k++) {
        Mem *m = &g_s->mem[k];
        m->p = p[k];
        m->base = (u8 *)((uintptr_t)p[k] & ~(uintptr_t)(PAGE - 1));
        m->size = n[k];
        m->addr = at[k];
        m->first = first;
        m->pages = (u32)(p[k] + n[k] - m->base + PAGE - 1) / PAGE;
        first += m->pages;
    }
    for (u32 k = 0; k < MEM_PAGES; k++) g_s->fin_at[k] = -1;
}

static void ref_pages(void) { /* after the reference's run: its memories */
    State *const s = g_s;
    for (u32 i = 0; i < s->fin_n; i++) s->fin_at[s->fin_page[i]] = -1;
    s->fin_n = 0;
    for (u32 i = 0; i < s->n; i++) {
        const u32 pg = page_no(s->addr[i]);
        if (pg == ~0u) continue;
        memcpy(g_fin + (size_t)s->fin_n * PAGE, s->addr[i], PAGE);
        s->fin_page[s->fin_n] = pg;
        s->fin_at[pg] = (s32)s->fin_n++;
    }
    for (u32 i = 0; i < s->nr; i++) {
        Range *r = &s->r[i];
        const size_t a = (size_t)(r->lo - r->p), b = r->n - (size_t)(r->hi - r->p);
        if (r->ref) { memcpy(r->ref, r->p, a); memcpy(r->ref + a, r->hi, b); }
    }
}

/* The memories now against the reference's: the bytes that differ; the first ones into at/ref/is */
typedef struct Diff { u32 n, at[8]; u8 ref[8], is[8]; } Diff;
static void diff_part(Diff *d, u32 addr, const u8 *ref, const u8 *is, u32 n) {
    if (!memcmp(ref, is, n)) return;
    for (u32 k = 0; k < n; k++)
        if (ref[k] != is[k]) {
            if (d->n < 8) { d->at[d->n] = addr + k; d->ref[d->n] = ref[k]; d->is[d->n] = is[k]; }
            d->n++;
        }
}
static void diff_page(Diff *d, u32 pg, const u8 *ref, const u8 *is) {
    const Mem *m = page_mem(pg);
    u32 from;
    const u32 to = page_part(pg, &from);
    diff_part(d, m->addr + (u32)(page_at(pg) + from - m->p), ref + from, is + from, to - from);
}
static u32 mem_cmp(Diff *d) {
    State *const s = g_s;
    d->n = 0;
    for (u32 i = 0; i < s->fin_n; i++) /* pages that the reference wrote */
        diff_page(d, s->fin_page[i], g_fin + (size_t)i * PAGE, page_at(s->fin_page[i]));
    for (u32 i = 0; i < s->n; i++) {   /* and those that only this run wrote: the reference left them as they were */
        const u32 pg = page_no(s->addr[i]);
        if (pg != ~0u && s->fin_at[pg] < 0) diff_page(d, pg, g_keep + (size_t)i * PAGE, s->addr[i]);
    }
    for (u32 i = 0; i < s->nr; i++) {  /* the memories' first and last bytes, which are in no page of their own */
        const Range *r = &s->r[i];
        if (!r->ref) continue;
        const u32 a = (u32)(r->lo - r->p), b = (u32)(r->n - (size_t)(r->hi - r->p)), at = r->p == g_vram ? 0xA4000000u : 0xA0800000u;
        diff_part(d, at, r->ref, r->p, a);
        diff_part(d, at + (u32)(r->hi - r->p), r->ref + a, r->hi, b);
    }
    return d->n;
}

/* ---- the runs ---- */
static void bends_put(Sh4 *c);
enum { BACK = 1, STOPPED = -1, SYNC = -2, LONG_ = -3, PAST = -4 };

/* On from c->pc by the interpreter, until the game is at ret with r15 = sp. No interrupt is taken: every run of the check goes
 * on without, so they stay comparable. */
/* The engine's check behind every instruction (sh4.c sh4_run): an interrupt that was pending is taken where the code unmasks
 * SR, also in the middle of a compared call. A whole function leaves there, and the rest must take it too. */
static inline void irq_check(Sh4 *c) {
    if (LIKELY(!c->irq_dirty)) return;
    c->irq_dirty = 0;
    g_s->nirq += sh4_check_interrupts(c) != 0;
}
static void post_do(State *s, Sh4 *c) {
    s->post_done = 1;
    if (s->post_reg == 16) c->pc = c->pr = c->pr + s->post_v;
    else c->r[s->post_reg] ^= s->post_v;
}
static void post_step(State *s, Sh4 *c, int look) { /* before each instruction of the interpreter's */
    if (!s->post_in) {
        if (c->pc != s->post_fn) return;
        s->post_in = 1;
        s->post_ret = c->pr;
        s->post_sp = c->r[15];
        if (look) s->redir_else = !s->last_of;
    } else if (!s->post_done && c->pc == s->post_ret && c->r[15] == s->post_sp) post_do(s, c);
}
static int walk(Sh4 *c, u32 ret, u32 sp, int moved) {
    if (moved) irq_check(c);
    for (u32 n = 0; n < g_s->most; n++) {
        if (UNLIKELY(c->pc == g_s->redir) && !g_s->redirs++) c->pc = FORGE;
        if (UNLIKELY(g_s->post_fn)) post_step(g_s, c, 0);
        const u32 pc = c->pc;
        if ((n || moved) && pc == ret && c->r[15] == sp) return BACK;
        if (UNLIKELY(fast_head_maybe(pc)) && fast_sync_touch(pc, 2)) return SYNC;
        if ((pc & 0xFFFFF000u) == 0x8C001000u) return SYNC; /* the boot ROM's calls */
        sh4_step1_body(c);
        irq_check(c);
        if (UNLIKELY(c->stop)) return STOPPED;
    }
    return LONG_;
}

/* The memory access of an instruction, before it runs: 0 none, 1 a load, 2 a store, 3 both. Loads of the code's own literals
 * are none. */
static int access_of(const Sh4 *c, u16 op, u32 *at, u32 *size) {
    const u32 rn = c->r[(op >> 8) & 15], rm = c->r[(op >> 4) & 15], r0 = c->r[0], d = op & 15u, d8 = op & 0xFFu;
    const u32 f = c->fpscr & FPSCR_SZ ? 8 : 4;
    *size = 1u << (op & 3);
    switch (op >> 12) {
    case 0x0:
        if (d >= 4 && d <= 6) { *at = rn + r0; return 2; }
        if (d >= 12 && d <= 14) { *at = rm + r0; return 1; }
        *size = 4;
        if (d == 15) { *at = rm; return 1; }
        if ((op & 0xFF) == 0x83) { *at = rn; return (rn >> 26) == 0x38 ? 0 : 1; } /* pref: a store queue goes out */
        if ((op & 0xFF) == 0xC3) { *at = rn; return 2; }                          /* movca.l */
        return 0;
    case 0x1: *size = 4; *at = rn + 4 * d; return 2;
    case 0x2:
        if (d <= 2) { *at = rn; return 2; }
        if (d >= 4 && d <= 6) { *at = rn - *size; return 2; }
        return 0;
    case 0x4:
        *size = 4;
        if (d == 2 || d == 3) { *at = rn - 4; return 2; }
        if (d == 6 || d == 7) { *at = rn; return 1; }
        if ((op & 0xFF) == 0x1B) { *size = 1; *at = rn; return 3; }
        if (d == 15) { *size = 2; *at = rm; return 1; }
        return 0;
    case 0x5: *size = 4; *at = rm + 4 * d; return 1;
    case 0x6:
        if (d <= 2 || (d >= 4 && d <= 6)) { *at = rm; return 1; }
        return 0;
    case 0x8:
        switch ((op >> 8) & 15) {
        case 0: *size = 1; *at = rm + d; return 2;
        case 1: *size = 2; *at = rm + 2 * d; return 2;
        case 4: *size = 1; *at = rm + d; return 1;
        case 5: *size = 2; *at = rm + 2 * d; return 1;
        default: return 0;
        }
    case 0xC: {
        const u32 k = (op >> 8) & 15;
        if (k <= 2) { *size = 1u << k; *at = c->gbr + (d8 << k); return 2; }
        if (k >= 4 && k <= 6) { *size = 1u << (k - 4); *at = c->gbr + (d8 << (k - 4)); return 1; }
        if (k >= 12) { *size = 1; *at = c->gbr + r0; return k == 12 ? 1 : 3; }
        return 0;
    }
    case 0xF:
        *size = f;
        if (d == 6) { *at = rm + r0; return 1; }
        if (d == 7) { *at = rn + r0; return 2; }
        if (d == 8 || d == 9) { *at = rm; return 1; }
        if (d == 10) { *at = rn; return 2; }
        if (d == 11) { *at = rn - f; return 2; }
        return 0;
    default: return 0;
    }
}
static inline int is_ram(u32 a) { return (a & 0x1C000000u) == 0x0C000000u && a < 0xE0000000u; }
static inline int is_sq(u32 a) { return a >> 26 == 0x38; }

/* what a call read and what constants ran by: material for the bends */
static void look(State *s, const Sh4 *c, u32 pc, u16 op, int bent, int *stop) { /* op stands at pc */
    u32 at, size;
    const int k = access_of(c, op, &at, &size);
    const u32 kind = op >> 12;
    if (k) {
        if (bent && !is_ram(at) && !is_sq(at)) *stop = 1;                               /* a device */
        if (bent && (at & (size - 1))) *stop = 1;                                       /* an address error on the machine */
        if (is_ram(at) && (k & 2) && bent && (g_code_line[(at & (RAM_SIZE - 1)) >> 5]) && pc - FORGE > 256) *stop = 1; /* code */
        if ((k & 1) && is_ram(at) && !(at & (size - 1)) && !g_code_line[(at & (RAM_SIZE - 1)) >> 5]) {
            const u32 by = g_seen[(pc & (RAM_SIZE - 1)) >> 1] & OF ? (pc & (RAM_SIZE - 1)) >> 1 : 0;
            const Load l = {at, size, by};
            u32 j = s->sawload++;
            if (j >= LOADS) j = rnd() % s->sawload;
            if (j < LOADS) { s->load[j] = l; if (j >= s->nload) s->nload = j + 1; }
            if (by) {
                j = s->sawown++;
                if (j >= LOADS) j = rnd() % s->sawown;
                if (j < LOADS) { s->own[j] = l; if (j >= s->nown) s->nown = j + 1; }
            }
        }
    }
    if (bent && (op & 0xF0FF) == 0x0083 && is_sq(c->r[(op >> 8) & 15])) { /* a store queue may go to the drawing chip or to RAM */
        const u32 a = c->r[(op >> 8) & 15], to = (((sh4_qacr((a >> 5) & 1) >> 2) & 7) << 26) | (a & 0x03FFFFE0u);
        if ((to >> 26) != 4 && !(is_ram(to) && !g_code_line[(to & (RAM_SIZE - 1)) >> 5])) *stop = 1;
    }
    u32 v = 0;
    int has = 1;
    if (kind == 0xE || (kind == 0x8 && ((op >> 8) & 15) == 8)) v = (u32)(s32)(s8)op;    /* mov #, cmp/eq # */
    else if (kind == 0xC && ((op >> 8) & 15) >= 8 && ((op >> 8) & 15) <= 11) v = op & 0xFFu; /* tst, and, xor, or # */
    else if (kind == 0xD) v = mem_read32(((c->pc + 4) & ~3u) + 4 * (op & 0xFFu));
    else if (kind == 0x9) v = (u32)(s32)(s16)mem_read16(c->pc + 4 + 2 * (op & 0xFFu));
    else has = 0;
    if (kind == 0xD && g_seen[(pc & (RAM_SIZE - 1)) >> 1] & OF) { /* a literal that a whole function read */
        const u32 l = ((pc + 4) & ~3u) + 4 * (op & 0xFFu);
        u32 k = 0;
        while (k < s->nlit && s->lit[k] != l) k++;
        if (k == s->nlit && k < 64) s->lit[s->nlit++] = l;
    }
    if (has) {
        u32 j = s->sawconst++;
        if (j >= 64) j = rnd() % s->sawconst;
        if (j < 64) { s->konst[j] = v; if (j + 1 > s->nconst) s->nconst = j + 1; }
    }
}
/* Where the registers' values come from, one instruction on (goals): the words the call read and its arguments. Of two of them
 * one by chance: there are many tries */
enum { S_T = 32, S_UL, S_ML };
static inline u16 either(u16 a, u16 b) { return !a ? b : !b ? a : rnd() & 1 ? a : b; }
static u16 track_load(State *s, u32 at, u32 size, u32 pc) {
    if (!is_ram(at) || (at & (size - 1))) return 0;
    const u32 h = (at >> 2) & 4095, in = (pc & (RAM_SIZE - 1)) >> 1;
    if (s->msrc[h].at == at >> 2) return s->msrc[h].src; /* the call wrote it itself */
    if (s->ntl >= TRACK || g_code_line[(at & (RAM_SIZE - 1)) >> 5]) return 0;
    s->tl[s->ntl] = (Load){at, size, g_seen[in] & OF ? in : 0};
    return (u16)++s->ntl;
}
static void track(State *s, const Sh4 *c, u32 pc, u16 op) { /* before it runs */
    u16 *const q = s->src, *const qf = s->src + 16;
    const u32 n = (op >> 8) & 15, m = (op >> 4) & 15, d = op & 15, lo = op & 0xFFu;
    u32 at, size;
    const int k = access_of(c, op, &at, &size);
    const u16 from = k == 1 ? track_load(s, at, size, pc) : 0;
    const int wide = op >> 12 == 0xF && k && size == 8;
    u16 put = 0;
#define CMP(a, b, va, vb) do { const int x_ = !q[a] || (q[b] && (rnd() & 1)); q[S_T] = q[x_ ? (b) : (a)]; s->tother = x_ ? (va) : (vb); } while (0)
#define TBIT(r, v) do { q[S_T] = q[r]; s->tother = (v); } while (0)
    switch (op >> 12) {
    case 0x0:
        if (d >= 12 && d <= 14) q[n] = from;
        else if (d >= 4 && d <= 6) put = q[m];
        else if (d == 7) q[S_ML] = either(q[n], q[m]);
        else if (lo == 0x1A || lo == 0x0A) q[n] = q[S_ML];
        else if (lo == 0x5A) q[n] = q[S_UL];
        else if (lo == 0x29) q[n] = q[S_T];
        else if (lo == 0x08 || lo == 0x18) q[S_T] = 0;
        else if (d == 2 || d == 10) q[n] = 0; /* stc, sts */
        break;
    case 0x1: put = q[m]; break;
    case 0x2:
        if (d <= 2 || (d >= 4 && d <= 6)) put = q[m];
        else if (d == 8 || d == 12) CMP(n, m, c->r[n], c->r[m]);
        else if (d >= 14) q[S_ML] = either(q[n], q[m]);
        else if (d >= 9) q[n] = d == 10 && n == m ? 0 : either(q[n], q[m]);
        break;
    case 0x3:
        if (d == 0 || d == 2 || d == 3 || d == 6 || d == 7) CMP(n, m, c->r[n], c->r[m]);
        else if (d == 5 || d == 13) q[S_ML] = either(q[n], q[m]);
        else {
            q[n] = d == 8 && n == m ? 0 : either(q[n], q[m]);
            if (d == 4 || d >= 10) if (d != 12) TBIT(n, c->r[m]);
        }
        break;
    case 0x4:
        if (lo == 0x00 || lo == 0x04 || lo == 0x20 || lo == 0x24) TBIT(n, 0x80000000u);
        else if (lo == 0x01 || lo == 0x05 || lo == 0x21 || lo == 0x25 || lo == 0x10) TBIT(n, 1);
        else if (lo == 0x11 || lo == 0x15) TBIT(n, 0);
        else if (lo == 0x5A) q[S_UL] = q[n];
        else if (lo == 0x56) q[S_UL] = from;
        else if (d == 12 || d == 13) q[n] = either(q[n], q[m]);
        break;
    case 0x5: q[n] = from; break;
    case 0x6: q[n] = k ? from : q[m]; break;
    case 0x8:
        if (n <= 1) put = q[0];
        else if (n == 4 || n == 5) q[0] = from;
        else if (n == 8) TBIT(0, (u32)(s32)(s8)op);
        else if (n == 9 || n == 11 || n == 13 || n == 15) {
            const u32 in = (pc & (RAM_SIZE - 1)) >> 1;
            const u8 have = g_seen[in] | g_seen[in] >> 4, side = ((c->sr & SR_T) != 0) == (n == 9 || n == 13) ? NO : YES;
            if ((have & OF) && !(have & side) && q[S_T]) {
                u32 j = s->sawgoal++;
                if (j >= GOALS) j = rnd() % s->sawgoal;
                if (j < GOALS) {
                    const u16 a = q[S_T];
                    s->goal[j] = (Goal){in, s->tother, a >= ARG ? (Load){0, 4, 0} : s->tl[a - 1], a >= ARG ? a : 0, side};
                    if (j >= s->ngoal) s->ngoal = j + 1;
                }
            }
        }
        break;
    case 0x9: case 0xD: case 0xE: q[n] = 0; break;
    case 0xC:
        if (n <= 2) put = q[0];
        else if (n >= 4 && n <= 6) q[0] = from;
        else if (n == 7) q[0] = 0;
        else if (n == 8) TBIT(0, op & 0xFFu);
        else if (n == 12) { q[S_T] = from; s->tother = op & 0xFFu; }
        break;
    case 0xF:
        if (d == 6 || d == 8 || d == 9) { if (wide) qf[n & 14] = qf[n | 1] = from; else qf[n] = from; }
        else if (d == 7 || d == 10 || d == 11) put = qf[m];
        else if (d <= 3) qf[n] = d == 1 && n == m ? 0 : either(qf[n], qf[m]);
        else if (d <= 5) CMP(16 + n, 16 + m, c->fr[n], c->fr[m]);
        else if (d == 12) { qf[n] = qf[m]; if (c->fpscr & FPSCR_SZ) qf[n ^ 1] = qf[m ^ 1]; }
        else if (d == 14) qf[n] = either(either(qf[0], qf[m]), qf[n]);
        else if (m == 0 || m == 2) qf[n] = q[S_UL];
        else if (m == 1 || m == 3) q[S_UL] = qf[n];
        else if (m == 8 || m == 9) qf[n] = 0;
        else if (m == 14) { const u32 a = rnd() % 8; qf[n | 3] = qf[a & 4 ? (n & 12) + (a & 3) : ((n & 3) << 2) + a]; }
        else if (m == 15 && lo == 0xFD) {
            if (!(n & 1)) qf[n] = qf[n + 1] = q[S_UL];
            else if ((n & 3) == 1) { const u32 v = n & 12, a = qf[v + rnd() % 4], b = qf[v + rnd() % 4]; for (u32 j = 0; j < 4; j++) qf[v + j] = (u16)(j & 1 ? a : b); }
        }
        break;
    }
#undef CMP
#undef TBIT
    if ((k & 2) && is_ram(at)) {
        s->msrc[(at >> 2) & 4095].at = at >> 2;
        s->msrc[(at >> 2) & 4095].src = put;
        if (wide) { s->msrc[((at >> 2) + 1) & 4095].at = (at >> 2) + 1; s->msrc[((at >> 2) + 1) & 4095].src = qf[m ^ 1]; }
    }
}
static void track_start(State *s) {
    memset(s->src, 0, sizeof s->src);
    memset(s->msrc, 0, sizeof s->msrc);
    for (u32 r = 4; r < 8; r++) s->src[r] = (u16)(ARG + r);
    for (u32 r = 4; r < 12; r++) s->src[16 + r] = (u16)(ARG + 16 + r);
    s->ntl = s->ngoal = s->sawgoal = s->tother = 0;
}
static inline int delayed(u16 op) {
    const u32 k = op >> 12, lo = op & 0xFFu;
    return k == 0xA || k == 0xB || op == 0x000B || (k == 0x4 && (lo == 0x0B || lo == 0x2B)) || (k == 0 && (lo == 0x03 || lo == 0x23)) ||
           (op & 0xFD00) == 0x8D00;
}

static void callee_note(State *s, u32 pc) { /* a whole function's code called pc */
    u32 k = 0;
    for (u32 j = 0; j < g_whole_row_count; j++)
        if (g_whole_rows[j].pc == pc) { /* another whole function: called direct */
            while (k < s->ndirect && s->direct[k] != pc) k++;
            if (k == s->ndirect && k < 32 && pc != s->self) s->direct[s->ndirect++] = pc;
            return;
        }
    while (k < s->ncallee && s->callee[k] != pc) k++;
    if (k < s->ncallee || k >= 32) return;
    const u32 up = s->npr && s->npr <= 16 ? s->pr_at[s->npr - 1] - g_cpu.r[15] : ~0u;
    s->callee_pr[s->ncallee] = up < 64 && !(up & 3) ? (u8)(up / 4) : 255;
    s->callee[s->ncallee++] = pc;
}
/* The reference: as walk, and it writes down what it reads, and what of the whole functions it runs (fresh: how much of that
 * no compared call had). bent: a state that the game may never have: it ends at a device and where it writes over code. */
static int walk_look(Sh4 *c, u32 ret, u32 sp, int bent) {
    State *const s = g_s;
    int stop = 0;
    s->nload = s->sawload = s->nown = s->sawown = s->nconst = s->sawconst = s->nmark = s->ncallee = s->ndirect = s->nlit = 0;
    s->last_of = 0;
    s->npr = 0;
    if (s->goals) track_start(s);
    for (u32 n = 0; n < s->most; n++) {
        if (UNLIKELY(c->pc == s->redir) && !s->redirs++) { c->pc = FORGE; s->redir_else = !s->last_of; }
        if (UNLIKELY(s->post_fn)) post_step(s, c, 1);
        const u32 pc = c->pc;
        if (n && pc == ret && c->r[15] == sp) return BACK;
        if (UNLIKELY(fast_head_maybe(pc)) && fast_sync_touch(pc, 2)) return SYNC;
        if ((pc & 0xFFFFF000u) == 0x8C001000u) return SYNC;
        if (bent && ((pc & 1) || !is_ram(pc))) return STOPPED;
        const u16 op = mem_fetch16(pc);
        look(s, c, pc, op, bent, &stop);
        const int slot = delayed(op);
        if (slot) look(s, c, pc + 2, mem_fetch16(pc + 2), bent, &stop);
        if (UNLIKELY(stop)) return STOPPED;
        if (s->goals) {
            track(s, c, pc, op);
            if (slot) track(s, c, pc + 2, mem_fetch16(pc + 2));
        }
        u8 *const in = &g_seen[(pc & (RAM_SIZE - 1)) >> 1];
        sh4_step1_body(c);
        if (op == 0x4F22) { if (s->npr++ < 16) s->pr_at[s->npr - 1] = c->r[15]; } /* sts.l pr,@-r15 */
        else if (op == 0x4F26 && s->npr) s->npr--;                                 /* lds.l @r15+,pr */
        s->last_of = (*in & OF) && slot && ((op & 0xF0FF) == 0x400B || (op & 0xF000) == 0xB000 || (op & 0xF0FF) == 0x0003);
        if (s->last_of) callee_note(s, c->pc);
        if (*in & OF) {
            u8 what = RAN;
            if ((op & 0xF900) == 0x8900) what |= c->pc == pc + (slot ? 4u : 2u) ? NO : YES; /* bt, bf, bt/s, bf/s */
            if (what & ~(*in | *in >> 4) && s->nmark < MARKS) {
                s->mark[s->nmark++] = (u32)(in - g_seen) << 8 | what;
                *in |= (u8)(what << 4);
            }
        }
        irq_check(c);
        if (UNLIKELY(c->stop)) return STOPPED;
    }
    return LONG_;
}
/* the marks of the reference: kept when the call has been compared and was right. How many instructions or sides are new */
static u32 marks_done(int keep) {
    State *const s = g_s;
    u32 fresh = 0;
    for (u32 k = 0; k < s->nmark; k++) {
        u8 *const in = &g_seen[s->mark[k] >> 8];
        const u8 what = (u8)s->mark[k];
        *in &= 15;
        if (!keep) continue;
        fresh += (what & ~*in) != 0;
        *in |= what;
    }
    s->nmark = 0;
    return fresh;
}

/* A call that never comes back to a whole function that waits for it (its own frame unwound by the blocks) goes on in the
 * dispatcher's loop, past the end of the call that is compared. So while the check looks on, the block at the return address
 * is this one: it ends the run there. */
static RecompFn g_stop_fn;
static u32 g_stop_pc, g_stop_sp;
static void stopper(Sh4 *restrict c) {
    if (c->pc == g_stop_pc && c->r[15] == g_stop_sp) { c->stop = 1; g_s->stopped = 1; return; }
    if (!g_stop_fn) { sh4_step1(c); return; } /* no block there: the caller runs in the interpreter */
    RECOMP_MUSTTAIL return g_stop_fn(c);
}
static void stopper_set(u32 ret, u32 sp) { /* before arm */
    g_stop_fn = NULL;
    g_stop_pc = ret;
    g_stop_sp = sp;
}
static RecompFn stopper_pick(u32 pc, RecompFn fn) { /* g_whole_pick_hook: whenever the look-up fills that place */
    if (pc != g_stop_pc) return fn;
    g_stop_fn = fn;
    return stopper;
}
static RecompFn stopper_note(u32 pc, RecompFn fn) { return fn == stopper ? fn : stopper_pick(pc, fn); } /* g_whole_note_hook: a native's place */
static int stopper_rl(Sh4 *c, const struct Sh4RetLink *e) { return e->pc != g_stop_pc || c->r[15] != g_stop_sp; } /* g_rl_hook */
static void stopper_in(void) { /* after arm */
    RecompFront *const b = &g_recomp_front[RECOMP_SLOT(g_stop_pc)];
    if (b->pc == g_stop_pc) b->pc = 1; /* empty: the look-up fills it again */
    g_whole_pick_hook = stopper_pick;
    g_whole_note_hook = stopper_note;
    g_rl_hook = stopper_rl;
}

static int blocks_on(Sh4 *c, u32 ret, u32 sp, u32 steps);
static int blocks_alone(Sh4 *c, u32 ret, u32 sp) { /* after arm: the blocks and natives with the whole functions shut */
    g_s->stopped = 0;
    g_s->st_slice = 0;
    stopper_in();
    g_whole_floor = UINTPTR_MAX;
    return blocks_on(c, ret, sp, 0);
}
/* the rest of a call behind a leave, as the reference does it */
static int rest(Sh4 *c, u32 ret, u32 sp) {
    if (!g_s->blocks) return walk(c, ret, sp, 1);
    if (c->pc == ret && c->r[15] == sp) return BACK;
    return blocks_alone(c, ret, sp);
}
/* the reference of a call that walk_look has gone through: the blocks' run in its place, when they are the reference */
static int ref_blocks(Sh4 *c, u32 ret, u32 sp, u32 csr, int how, int bent) {
    if (!g_s->blocks || (how != BACK && how != SYNC)) return how;
    arm();
    if (bent) bends_put(c);
    how = blocks_alone(c, ret, sp);
    ref_pages();
    end_take(g_e0, c);
    disarm();
    undo(csr);
    return how;
}

/* Function i as its row runs it. 1: it came back, 0: it left (the state is written) */
static int whole_once(Sh4 *c, u32 i) {
    const u32 sp = c->r[15];
    g_s->stopped = 0;
    if (g_s->armed) stopper_in();
    const s32 left = whole_run(c, i);
    if (g_s->stopped) c->stop = 0;
    if (left == WHOLE_LEFT) return 0;
    c->slice_left = left;
    c->r[15] = sp;
    c->pc = c->pr;
    return !g_s->armed || c->pc == g_stop_pc; /* its return address was changed in its frame: the row goes on there */
}

static int on_test(u32 site) { /* g_whole_force */
    State *const s = g_s;
    if (UNLIKELY(g_cpu.fpscr & (FPSCR_PR | FPSCR_SZ))) { /* no function is made for that: it must have left */
        s->fpu_on = site + 1;
        s->fpu_n++;
    }
    if (s->mode == 1) {        /* write down the tests of the plain run */
        if (s->ntests < TESTS_MAX) s->test[s->ntests] = site;
        s->ntests++;
        return 0;
    }
    if (s->mode == 2) return s->ntests++ == s->target && (s->taken_at = site, 1);
    if (s->mode == 6) {        /* a leave as an interrupt makes it: whoever waits leaves too, and no block goes on */
        if (s->ntests++ != s->target) return 0;
        s->taken_at = site;
        g_cpu.irq_dirty = 1;
        return 1;
    }
    if (s->mode == 5) {        /* a storm */
        const u32 n = ++s->ntests;
        if (n == s->st_code && site < g_whole_site_count) {
            const u32 pc = g_whole_rows[g_whole_sites[site].fn].pc;
            mem_write32(pc & ~3u, mem_read32(pc & ~3u));
            s->st_stored = 1;
            s->st_n[1]++;
        }
        if (s->st_floor && !(rnd() & 3)) g_whole_floor = g_whole_floor == UINTPTR_MAX ? s->floor : (s->st_n[2]++, UINTPTR_MAX);
        if (!s->st_leave || rnd() % s->st_leave) return 0;
        s->st_n[0]++;
        if (site < g_whole_site_count) g_site_left[site]++;
        return 1;
    }
    if (s->mode == 3) {        /* the whole recording */
        s->force_tests++;
        if (rnd() % s->force_n) return 0;
        s->force_left++;
        if (site < g_whole_site_count) g_site_left[site]++;
        return 1;
    }
    return 0;
}

/* ---- the comparison ---- */
static const char *fn_name(char *b, u32 i) { snprintf(b, 24, "%08X", g_whole_rows[i].pc); return b; }

enum { SPARE_R = 0x00FF, SPARE_F = 0x0FFF };
/* the registers: bit set of what differs. live: a call keeps it, or the caller reads it for sure */
static int regs_cmp(const Sh4 *a, const Sh4 *b, int *spare, char *text, u32 size) {
    int live = 0;
    u32 n = 0;
    text[0] = 0;
#define SAY(...) do { if (n < size) n += (u32)snprintf(text + n, size - n, __VA_ARGS__); } while (0)
    *spare = 0;
    for (int i = 0; i < 16; i++)
        if (a->r[i] != b->r[i]) { if ((SPARE_R >> i) & 1) *spare = 1; else live = 1; SAY(" r%d %08X/%08X", i, a->r[i], b->r[i]); }
    for (int i = 0; i < 16; i++)
        if (a->fr[i] != b->fr[i]) { if ((SPARE_F >> i) & 1) *spare = 1; else live = 1; SAY(" fr%d %08X/%08X", i, a->fr[i], b->fr[i]); }
    for (int i = 0; i < 16; i++) if (a->xf[i] != b->xf[i]) { live = 1; SAY(" xf%d %08X/%08X", i, a->xf[i], b->xf[i]); }
    for (int i = 0; i < 8; i++) if (a->r_bank[i] != b->r_bank[i]) { live = 1; SAY(" bank%d %08X/%08X", i, a->r_bank[i], b->r_bank[i]); }
#define ONE(f, sp_) if (a->f != b->f) { if (sp_) *spare = 1; else live = 1; SAY(" " #f " %08X/%08X", (u32)a->f, (u32)b->f); }
    ONE(fpul, 1) ONE(mach, 1) ONE(macl, 1)
    ONE(gbr, 0) ONE(vbr, 0) ONE(ssr, 0) ONE(spc, 0) ONE(sgr, 0) ONE(dbr, 0) ONE(pr, 0) ONE(pc, 0) ONE(fpscr, 0)
    ONE(expevt, 0) ONE(intevt, 0) ONE(tra, 0) ONE(sleeping, 0) ONE(stop, 0) ONE(irq_dirty, 0)
    if ((a->sr ^ b->sr) & ~SR_T) { live = 1; SAY(" sr %08X/%08X", a->sr, b->sr); }
    else if (a->sr != b->sr) { *spare = 1; SAY(" T %u/%u", a->sr & 1, b->sr & 1); }
    return live;
}

static void way_note(u32 *w, const Sh4 *c) {
    memcpy(w, c->r, 64);
    memcpy(w + 16, c->fr, 64);
    w[32] = c->sr & SR_T; w[33] = c->fpul; w[34] = c->mach; w[35] = c->macl;
    w[36] = c->pc; w[37] = c->pr; w[38] = c->fpscr ^ c->sr >> 1; w[39] = c->gbr;
    memcpy(w + 40, c->xf, 64); /* the other bank: a register that frchg puts there still differs */
}

/* The registers that differ behind the return address: is one of them read? From both states the interpreter goes on, and a
 * difference may only go away. 1: gone without being read, 0: read (at: the PC), -1: the way was too short to tell. */
static int way_on(Sh4 *c, const Sh4 *ref, const Sh4 *own, u32 csr, u32 *at) {
    State *const s = g_s;
    int say = -1;
    u32 n = 0;
    s->way_text[0] = 0;
    arm();
    *c = *ref;
    way_note(s->way[0], c);
    while (n < WAY_ON) {
        const u32 pc = c->pc;
        if ((UNLIKELY(fast_head_maybe(pc)) && fast_sync_touch(pc, 2)) || (pc & 0xFFFFF000u) == 0x8C001000u) break;
        sh4_step1_body(c);
        way_note(s->way[++n], c);
        if (c->stop) break;
    }
    ref_pages();
    end_take(g_e1, c);
    disarm();
    undo(csr);
    arm();
    *c = *own;
    u64 diff = 0;
    u32 w[WAY_WORDS];
    way_note(w, c);
    for (u32 k = 0; k < WAY_WORDS; k++) if (w[k] != s->way[0][k]) diff |= 1ull << k;
    for (u32 i = 1; i <= n; i++) {
        const u32 pc = c->pc, bank = c->fpscr & FPSCR_FR;
        sh4_step1_body(c);
        way_note(w, c);
        if ((c->fpscr & FPSCR_FR) != bank) /* fr (bits 16 to 31) and xf (40 to 55) have changed places, the differences with them */
            diff = (diff & 0xFF0000FFFFull) | (diff >> 16 & 0xFFFFu) << 40 | (diff >> 40 & 0xFFFFu) << 16;
        u64 d = 0;
        for (u32 k = 0; k < WAY_WORDS; k++) if (w[k] != s->way[i][k]) d |= 1ull << k;
        if (d & ~diff) {
            for (u32 k = 0; k < WAY_WORDS && !s->way_text[0]; k++)
                if ((d & ~diff) >> k & 1)
                    snprintf(s->way_text, sizeof s->way_text, "word %u (0 r0, 16 fr0, 32 T, 36 pc, 40 xf0) became %08X/%08X", k, s->way[i][k], w[k]);
            say = 0;
            *at = pc;
            break;
        }
        diff = d;
    }
    if (say < 0 && !diff) say = 1;
    if (say) {
        Diff d;
        if (mem_cmp(&d) || dc_ta_ep_take() != g_e1->ta || memcmp(g_sq, g_e1->sq, sizeof g_e1->sq)) { say = 0; *at = 0; }
    }
    disarm();
    undo(csr);
    return say;
}

/* The run that is about to end (before disarm) against the reference. 1: equal in all that counts */
static int judge(Sh4 *c, u32 i, const Sh4 *c0, int leave, int *spare, int *count) {
    State *const s = g_s;
    char text[1500], nm[24];
    Diff d;
    const u32 ram = mem_cmp(&d);
    end_take(g_e1, c);
    const int live = regs_cmp(&g_e0->cpu, &g_e1->cpu, spare, text, sizeof text);
    const int hw = g_e0->hw != g_e1->hw || g_e0->irq != g_e1->irq, ta = g_e0->ta != g_e1->ta, sq = memcmp(g_e0->sq, g_e1->sq, sizeof g_e0->sq) != 0,
              p4 = memcmp(g_e0->p4, g_e1->p4, sizeof g_e0->p4) != 0;
    const int n = g_e0->used != g_e1->used, st = g_e0->stores && !g_e1->stores;
    *count = n;
    const u32 fpu = s->fpu_on;
    if (!live && !ram && !ta && !sq && !p4 && !hw && !st && !fpu && (!n || (g_trifar_on && !s->blocks)) && !(s->bent && *spare)) return 1;
    if (s->told++ < TOLD_MAX) {
        printf("whole-shadow: WRONG %s call %llu of it (%llu in all)%s from pr %08X r15 %08X:%s%s%s%s%s%s", fn_name(nm, i),
               (unsigned long long)g_fn[i].seen, (unsigned long long)s->calls,
               s->bent ? leave ? leave == 2 ? ", bent, in a storm" : ", bent, with a leave" : ", bent" : leave ? leave == 2 ? ", in a storm" : ", with a leave" : "", c0->pr, c0->r[15],
               live || (s->bent && *spare) ? " registers" : "", ta ? " drawing" : "", sq ? " store queues" : "", p4 ? " p4" : "",
               hw ? " hardware" : "", st ? " stores not counted" : "");
        if (fpu) printf(" goes on with PR or SZ set, way out %u", fpu - 1);
        if (n) printf(" instructions %d/%d", g_e0->used, g_e1->used);
        printf("\n");
        if (leave == 1) {
            if (s->taken_at < g_whole_site_count)
                printf("  the leave: way out %u, on at %08X, kind %u, of %08X\n", s->taken_at, g_whole_sites[s->taken_at].pc,
                       g_whole_sites[s->taken_at].kind, g_whole_rows[g_whole_sites[s->taken_at].fn].pc);
            else printf("  the leave: way out %u, test %u\n", s->taken_at, s->target);
        }
        if (text[0]) printf("  registers, reference/this:%s\n", text);
        if (ram) {
            printf("  memory: %u bytes differ, reference/this:", ram);
            for (u32 k = 0; k < ram && k < 8; k++) printf(" %08X %02X/%02X", d.at[k], d.ref[k], d.is[k]);
            printf("\n");
        }
        if (s->bent) {
            printf("  bent:");
            for (u32 k = 0; k < s->nb; k++) {
                const Bend *b = &s->b[k];
                if (b->reg == 254) printf(" fpscr^%X", b->v);
                else if (b->reg && b->reg < 255) printf(" %s%u=%08X", b->reg > 16 ? "fr" : "r", (b->reg - 1u) & 15u, b->v);
                else printf(" @%08X.%u=%X", b->at, b->size, b->v);
            }
            printf("\n");
        }
        fflush(stdout);
    }
    return 0;
}

/* where a run left of its own accord: the game goes on there in the blocks */
static void went_note(u32 i, u32 pc) {
    State *const s = g_s;
    u32 k = 0;
    while (k < s->nwent && (s->went[k].fn != i || s->went[k].pc != pc)) k++;
    if (k == s->nwent) {
        if (k == sizeof s->went / sizeof s->went[0]) return;
        s->went[s->nwent++].fn = i;
        s->went[k].pc = pc;
    }
    s->went[k].n++;
}

static int nested_ref(Sh4 *c, u32 i) { /* a hook for the narrowing: the functions inside run by the interpreter */
    (void)i;
    if (g_s->mode != 4) return 0;
    g_s->mode = 5;
    const u32 ret = c->pr, sp = c->r[15];
    walk(c, ret, sp, 0);
    g_s->mode = 4;
    return 1;
}

/* A wrong call twice more: the whole functions inside by the interpreter; the natives by the general way, not their called
 * forms. So the line says where to look. */
static void narrow(Sh4 *c, u32 i, const Sh4 *c0, u32 csr, u32 ret, u32 sp) {
    static const char *const k_what[2] = {"with the whole functions inside run by the interpreter", "without the natives' called forms"};
    State *const s = g_s;
    int ok[2];
    u32 at[2], end[2];
    const u32 told = s->told;
    s->told = TOLD_MAX;
    for (int k = 0; k < 2; k++) {
        int spare, count;
        arm();
        if (s->bent) bends_put(c);
        if (k) for (u32 q = 0; q < g_whole_cell_count; q++) if (g_whole_cell[q].call) g_whole_cell[q].call = NULL;
        s->mode = k ? 0 : 4;
        const int came = whole_once(c, i);
        at[k] = came ? 0 : c->pc;
        const int back = (came ? BACK : rest(c, ret, sp)) == s->how;
        end[k] = c->pc;
        s->mode = 0;
        ok[k] = judge(c, i, c0, 0, &spare, &count) && back;
        disarm();
        undo(csr);
    }
    s->told = told;
    printf("  the run that was wrong %s", s->went_at ? "left by itself, " : "did not leave");
    if (s->went_at) printf("the game went on at %08X", s->went_at);
    printf("\n");
    for (int k = 0; k < 2; k++) {
        printf("  %s: %s", k_what[k], ok[k] ? "RIGHT" : "wrong too");
        if (at[k]) printf(" (left, on at %08X)", at[k]);
        if (!ok[k]) printf(" (ended at %08X)", end[k]);
        printf("\n");
    }
    fflush(stdout);
}

/* The call once more with a leave at the way out taken least so far. 0: wrong */
static int leave_once(Sh4 *c, u32 i, const Sh4 *c0, u32 csr, u32 ret, u32 sp) {
    State *const s = g_s;
    const u32 nt = s->nplain < TESTS_MAX ? s->nplain : TESTS_MAX;
    u32 pick = rnd() % nt, best = ~0u;
    int spare = 0, count = 0;
    for (u32 t = 0, o = rnd() % nt; t < nt && t < 4096; t++) {
        const u32 at = (o + t) % nt, st = s->test[at], n = st < g_whole_site_count ? g_site_left[st] : 0;
        if (n < best) { best = n; pick = at; }
    }
    s->target = pick;
    s->ntests = 0;
    s->taken_at = ~0u;
    arm();
    if (s->bent) bends_put(c);
    s->mode = 2;
    const int came = whole_once(c, i);
    s->mode = 0;
    const int back = (came ? BACK : rest(c, ret, sp)) == s->how;
    const int ok = judge(c, i, c0, 1, &spare, &count) && back && s->taken_at != ~0u;
    disarm();
    undo(csr);
    g_fn[i].leaves++;
    if (s->taken_at < g_whole_site_count) g_site_left[s->taken_at]++;
    if (!ok) g_fn[i].leaves_bad++;
    return ok;
}

/* ---- storms ---- */
static s32 storm_slice(u32 steps) {
    State *const s = g_s;
    if (!s->st_slice) return 0x3FFFFFFF;
    s->st_n[3]++;
    switch (rnd() & 3) {
    case 0: return 1 + (s32)(rnd() % 300);
    case 1: return WHOLE_ROOM - 40 + (s32)(rnd() % 80);
    default: return WHOLE_ROOM + (s32)(rnd() % (steps + 64));
    }
}
/* On from c->pc as the dispatcher goes (sh4.c sh4_run), a new slice whenever one is over, until the game is at ret. PAST: the
 * game is above the call's frame without having been at ret: a native that answers a whole recursion, however deep it was
 * entered (the tree search 8C056678), does that */
static int blocks_on(Sh4 *c, u32 ret, u32 sp, u32 steps) {
    State *const s = g_s;
    for (u32 n = 0; n < s->most; n++) {
        if (s->stopped) { c->stop = 0; return BACK; }
        if (n && c->pc == ret && c->r[15] == sp) return BACK;
        if (c->r[15] - sp - 1u < 0x10000u) return PAST;
        if (c->stop) return STOPPED;
        if (c->slice_left <= 0) {
            const s32 more = storm_slice(steps);
            s->given += more;
            c->slice_left += more;
        }
        irq_check(c);
        const RecompFront *const b = recomp_find(c->pc, c->slice_left);
        if (b) { b->fn(c); continue; }
        if ((UNLIKELY(fast_head_maybe(c->pc)) && fast_sync_touch(c->pc, 2)) || (c->pc & 0xFFFFF000u) == 0x8C001000u) return SYNC;
        sh4_step1_body(c);
    }
    return LONG_;
}
/* shut: no whole function runs, the blocks and natives alone, in slices as before. The way the run ended (BACK), and *ok */
static int storm_run(Sh4 *c, u32 i, const Sh4 *c0, u32 csr, u32 ret, u32 sp, u32 steps, int shut, int *ok) {
    extern int g_log_quiet;
    State *const s = g_s;
    const u32 most = s->most;
    int spare = 0, count = 0;
    s->st_stored = 0;
    s->floor = g_whole_floor;
    s->ntests = 0;
    s->stopped = 0;
    s->most = STEP_MAX;
    g_log_quiet = 1;
    arm();
    if (s->bent) bends_put(c);
    stopper_in();
    if (shut) g_whole_floor = UINTPTR_MAX;
    s->given = c->slice_left = storm_slice(steps);
    s->mode = 5;
    const u32 entries = (u32)g_whole_stats.entries;
    const int how = blocks_on(c, ret, sp, steps);
    s->mode = 0;
    if (s->st_stored || s->patching) c->irq_dirty = g_e0->cpu.irq_dirty; /* the links verify again at the next interrupt check */
    if (s->patching && !shut) s->pt_ran += g_whole_stats.entries != entries;
    *ok = how != PAST && judge(c, i, c0, 2, &spare, &count) && how == s->how;
    disarm();
    undo(csr);
    if (!s->patching) g_log_quiet = 0;
    s->given = c0->slice_left;
    s->most = most;
    return how;
}
/* 0: wrong. A bent state can be one for which a native or the blocks have never been right (the game cannot be in it): so a
 * wrong storm runs again without whole functions, and when that is wrong too, it says nothing about them. */
static int storm_once(Sh4 *c, u32 i, const Sh4 *c0, u32 csr, u32 ret, u32 sp, u32 steps) {
    State *const s = g_s;
    const u32 told = s->told;
    int ok, alone;
    s->st_leave = rnd() & 3 ? 2 + rnd() % 6 : 0;
    s->st_slice = (rnd() & 1) != 0;
    s->st_floor = !(rnd() & 3);
    s->st_code = rnd() % 6 ? 0 : 1 + rnd() % (s->nplain + 1);
    const int how = storm_run(c, i, c0, csr, ret, sp, steps, 0, &ok);
    g_fn[i].storms++;
    if (ok) return 1;
    if (how == PAST) { /* the blocks and natives alone, in one long slice: past it too? */
        s->st_slice = 0;
        if (storm_run(c, i, c0, csr, ret, sp, steps, 1, &alone) == PAST) { g_fn[i].storms_past++; return 1; }
    }
    if (told < TOLD_MAX) {
        printf("  the storm: %s, a leave in %u, slices %d, floor %d, a store into code at test %u (%s), tests %u\n",
               how == BACK ? "it came back" : how == PAST ? "it went past the return address" : how == LONG_ ? "it never came back" : how == SYNC ? "it came to a sync point" : "it stopped",
               s->st_leave, s->st_slice, s->st_floor, s->st_code, s->st_stored ? "done" : "none", s->ntests);
        printf("  the blocks alone:\n");
    }
    storm_run(c, i, c0, csr, ret, sp, steps, 1, &alone);
    if (told < TOLD_MAX) { printf("  the blocks alone are %s\n", alone ? "RIGHT" : "wrong too"); fflush(stdout); }
    if (alone) g_fn[i].storms_bad++;
    else g_fn[i].storms_old++;
    return alone ? 0 : 1;
}

static u32 bend_value(u32 old, u32 size);
/* ---- forged callees ----
 * One of the routines that the call calls is replaced the first time it is called, in the look-up and for the interpreter
 * alike, by one that does what no routine of a recording need do. Not the natives that have a called form: they are known
 * code, and the functions rest on what the list says of them (whole_natives.txt). Nor another whole function that is called
 * direct: its caller knows what it reads and writes. But that one may come back with a register changed that it had put on the
 * stack, or to another address, as if somebody had written over its frame (FG_SAVED, FG_BACK). */
enum { FG_CHANGE, FG_KEPT, FG_READS, FG_SKIPS, FG_NEVER, FG_MODE, FG_CODE, FG_LIT, FG_FRAME, FG_IRQ, FG_AGAIN, FG_SAVED, FG_BACK, FG_N, FG_MADE = FG_SAVED };
static const char *const k_forge[FG_N] = {"changes what it may", "changes kept registers", "reads every register", "comes back to another address",
                                       "never comes back", "comes back with SZ or FR changed", "stores into the caller's code", "changes a constant of the caller's code",
                                          "changes a word of its caller's frame", "lets an interrupt in", "calls the function again",
                                       "is a whole function and comes back with a saved register changed", "is a whole function and comes back to another address"};
static RecompFn g_fg_was;            /* what stands there else */
static void forged(Sh4 *restrict c) { /* a block in the look-up's eyes */
    if (g_s->redirs++) RECOMP_MUSTTAIL return g_fg_was(c);
    c->pc = FORGE;
    if (g_s->fg_shut) g_whole_floor = UINTPTR_MAX;
}
static RecompFn forged_note(u32 pc, RecompFn fn) { /* g_whole_note_hook */
    if (pc != g_s->redir) return stopper_note(pc, fn);
    if (fn != forged) g_fg_was = fn;
    return forged;
}
static RecompFn forged_pick(u32 pc, RecompFn fn) { return pc == g_s->redir ? forged_note(pc, fn) : stopper_pick(pc, fn); } /* g_whole_pick_hook */
static RecompFn form_probe(u32 pc, RecompFn fn, WholeCalled call) { (void)pc; g_s->fg_form = call != NULL; return fn; } /* g_whole_probe */
static int has_form(u32 pc) { /* between arm and disarm; the answer is kept: it is the same all the time */
    State *const s = g_s;
    for (u32 k = 0; k < s->nform; k++) if (s->form[k].pc == pc) return s->form[k].yes;
    s->fg_form = 0;
    g_whole_probe = form_probe;
    const RecompFront *const b = recomp_lookup_slow(pc);
    g_whole_probe = NULL;
    const int yes = !b || s->fg_form;
    if (s->nform < sizeof s->form / sizeof s->form[0]) { s->form[s->nform].pc = pc; s->form[s->nform++].yes = yes; }
    return yes;
}

/* what the function at pc puts on the stack at its start: r8 to r14, PR (bit 16) */
static u32 saves_of(u32 pc) {
    u32 m = 0;
    for (u32 k = 0; k < 24; k++, pc += 2) {
        const u16 op = mem_fetch16(pc);
        if ((op & 0xFF0F) == 0x2F06 && (op >> 4 & 15) >= 8 && (op >> 4 & 15) < 15) m |= 1u << (op >> 4 & 15);
        else if (op == 0x4F22) m |= 1u << 16;
        else if (delayed(op) || (op & 0xFD00) == 0x8900) break;
    }
    return m;
}
/* a direct call, or a row, of the function whose frame has been changed */
static int posted(Sh4 *c, u32 i) {
    State *const s = g_s;
    s->post_in = 1;
    s->post_ret = c->pr;
    s->post_sp = c->r[15];
    const s32 left = g_whole_rows[i].fn(c, c->slice_left, WHOLE_SPH(c->r[15]));
    if (left == WHOLE_LEFT) return 1; /* the interpreter goes on, and does it there */
    c->slice_left = left;
    c->r[15] = s->post_sp;
    c->pc = c->pr;
    if (c->pr == s->post_ret) post_do(s, c);
    return 1;
}
/* n instructions on registers, the manual's encodings. kept: r8-r14 and fr12-fr15 among them */
static u32 forge_random(u16 *w, u32 n, int kept) {
    /* on two registers: mov, add, sub, xor, or, and, not, neg, extu.w, exts.b, cmp/gt, cmp/hi, cmp/eq, mul.l, dmuls.l, addc */
    static const u16 k_two[16] = {0x6003, 0x300C, 0x3008, 0x200A, 0x200B, 0x2009, 0x6007, 0x600B, 0x600D, 0x600E, 0x3007, 0x3006, 0x3000, 0x0007, 0x300D, 0x300E};
    /* on one: shll, shlr, rotl, rotcl, shar, movt; sts mach, macl, fpul; lds mach, macl, fpul */
    static const u16 k_one[12] = {0x4000, 0x4001, 0x4004, 0x4024, 0x4021, 0x0029, 0x000A, 0x001A, 0x005A, 0x400A, 0x401A, 0x405A};
    static const u16 k_none[3] = {0x0008, 0x0018, 0x0028};                    /* clrt, sett, clrmac */
    static const u16 k_ftwo[5] = {0xF000, 0xF001, 0xF002, 0xF00C, 0xF00E};    /* fadd, fsub, fmul, fmov, fmac */
    static const u16 k_fone[7] = {0xF02D, 0xF04D, 0xF05D, 0xF01D, 0xF00D, 0xF08D, 0xF09D}; /* float, fneg, fabs, flds, fsts, fldi0, fldi1 */
    for (u32 k = 0; k < n; k++) {
        const u32 r = (kept && rnd() & 1 ? 8 + rnd() % 7 : rnd() % 8) << 8, m = rnd() % 15 << 4;
        const u32 fr = (kept && rnd() & 1 ? 12 + rnd() % 4 : rnd() % 12) << 8, fm = rnd() % 16 << 4;
        switch (rnd() % 8) {
        case 0: case 1: case 2: w[k] = (u16)(k_two[rnd() % 16] | r | m); break;
        case 3: w[k] = (u16)(k_one[rnd() % 12] | r); break;
        case 4: w[k] = (u16)(0x7000 | r | (rnd() & 0xFF)); break;             /* add # */
        case 5: w[k] = k_none[rnd() % 3]; break;
        case 6: w[k] = (u16)(k_ftwo[rnd() % 5] | fr | fm); break;
        default: w[k] = (u16)(k_fone[rnd() % 7] | fr); break;
        }
    }
    return n;
}
static u32 forge_make(u16 *w, u32 kind, u32 i, const Sh4 *c0) { /* how many halfwords */
    u32 n = 0;
#define W(v) (w[n++] = (u16)(v))
#define LIT(at, v) (w[at] = (u16)(v), w[(at) + 1] = (u16)((v) >> 16))
    switch (kind) {
    case FG_CHANGE: n = forge_random(w, 4 + rnd() % 16, 0); break;
    case FG_KEPT: n = forge_random(w, 1 + rnd() % 3, 1); break;
    case FG_READS:
        for (u32 r = 0; r < 15; r++) W(0x2F06 | r << 4);                 /* mov.l Rm,@-r15 */
        W(0x0029); W(0x2F06);                                             /* T */
        W(0x4F22); W(0x4F12); W(0x4F02); W(0x4F52);                       /* pr, macl, mach, fpul */
        for (u32 r = 0; r < 16; r++) W(0xFF0B | r << 4);                  /* fmov.s FRm,@-r15 */
        W(0x7F48); W(0x7F48);                                             /* 36 words */
        break;
    case FG_SKIPS:
        W(0x002A); W(0x7000 | 2 * (1 + rnd() % 3)); W(0x402B); W(0x0009); /* sts pr,r0; add #2n,r0; jmp @r0 */
        return n;
    case FG_NEVER:
        W(0xD001); W(0x402B); W(0x0009); W(0x0009);                       /* mov.l lit,r0; jmp @r0 */
        LIT(n, 0x8C051794u);                                              /* the frame wait */
        return n + 2;
    case FG_MODE:
        n = forge_random(w, rnd() % 4, 0);
        W(rnd() & 3 ? 0xF3FD : 0xFBFD);                                   /* fschg, frchg */
        break;
    case FG_CODE: {                                                       /* the first word of the function, written over itself */
        const u32 at = g_whole_rows[i].pc & ~3u;
        W(0xD002); W(0x6102); W(0x2012); W(0x000B); W(0x0009); W(0x0009); /* mov.l lit,r0; mov.l @r0,r1; mov.l r1,@r0; rts */
        LIT(n, at);
        return n + 2;
    }
    case FG_LIT: {
        const u32 at = g_s->nlit ? g_s->lit[rnd() % g_s->nlit] : g_whole_rows[i].pc & ~3u;
        W(0xD002); W(0xD103); W(0x2012); W(0x000B); W(0x0009); W(0x0009); /* mov.l lit,r0; mov.l lit,r1; mov.l r1,@r0; rts */
        LIT(n, at);
        LIT(n + 2, g_s->nlit ? bend_value(mem_read32(at), 4) : mem_read32(at));
        return n + 4;
    }
    case FG_FRAME: { /* a word of it, or its return address: the caller comes back a few instructions further on */
        const int pr = g_s->redir_pr < 16 && rnd() & 1;
        const u32 k = pr ? g_s->redir_pr : rnd() % 16;
        W(0x51F0 | k); W(0x7100 | (pr ? 2 * (1 + rnd() % 3) : rnd() & 0xFF)); W(0x1F10 | k); /* mov.l @(k,r15),r1; add #,r1; mov.l r1,@(k,r15) */
        break;
    }
    case FG_IRQ:
        W(0x0002); W(0xE20F); W(0x4208); W(0x4208);                       /* stc sr,r0; r2 = 0xF0 */
        W(0x6103); W(0x212B); W(0x410E);                                  /* all masked */
        W(0x6227); W(0x2129); W(0x410E);                                  /* none: the one that waits is taken here */
        W(0x0009); W(0x400E);                                             /* ldc r0,sr */
        break;
    default: /* FG_AGAIN: the first time it calls function i with the arguments that it had */
        W(0xC708); W(0x6102); W(0x2118); W(0x8919);                       /* 00 mova flag,r0; mov.l @r0,r1; tst r1,r1; bt out */
        W(0xE100); W(0x2012); W(0x4F22);                                  /* 08 mov #0,r1; mov.l r1,@r0; sts.l pr,@-r15 */
        W(0xD006); W(0xD406); W(0xD507); W(0xD607); W(0xD708);            /* 0E the function, r4 to r7 */
        W(0x400B); W(0x0009);                                             /* 18 jsr @r0 */
        W(0x4F26); W(0x000B); W(0x0009); W(0x0009);                       /* 1C lds.l @r15+,pr; rts */
        LIT(18, 1u); LIT(20, g_whole_rows[i].pc);                         /* 24 flag; 28 */
        for (u32 r = 0; r < 4; r++) LIT(22 + 2 * r, c0->r[4 + r]);        /* 2C */
        w[30] = 0x000B; w[31] = 0x0009;                                   /* 3C out: rts */
        return 32;
    }
    W(0x000B); W(0x0009);
#undef W
#undef LIT
    return n;
}

static void forge_in(const u16 *w, u32 n, u32 kind) { /* after arm */
    if (n) memcpy(g_ram_arr + (FORGE & (RAM_SIZE - 1)), w, 2 * n);
    g_s->redirs = g_s->redir_else = 0;
    g_s->post_in = g_s->post_done = 0;
    if (kind == FG_IRQ) { /* one of the interrupts that the game has let through waits */
        const u32 on = mem_read32(0xA05F6910u) | mem_read32(0xA05F6920u) | mem_read32(0xA05F6930u);
        for (u32 k = g_s->fg_irq % 22, n_ = 0; n_ < 22; n_++, k = (k + 1) % 22) /* the same one every time */
            if (on >> k & 1) { holly_raise(1u << k); break; }
    }
}
/* The whole function with the forged callee, leaving at test `leave` (~0: nowhere), the rest by the interpreter. The way it ended */
static int forged_run(Sh4 *c, u32 i, u32 ret, u32 sp, u32 leave) {
    State *const s = g_s;
    s->stopped = 0;
    stopper_in();
    g_whole_note_hook = forged_note;
    g_whole_pick_hook = forged_pick;
    whole_kill(); /* the cells: filled again by the look-up, with ours */
    if (s->redir) recomp_lookup_slow(s->redir);
    s->mode = leave == ~0u ? 1 : 6;
    s->ntests = 0;
    s->target = leave;
    s->taken_at = ~0u;
    const s32 left = whole_run(c, i);
    s->mode = 0;
    if (s->stopped) c->stop = 0;
    if (left != WHOLE_LEFT) {
        c->slice_left = left;
        c->r[15] = sp;
        c->pc = c->pr;
        if (c->pc == ret) return BACK; /* else its return address was changed in its frame: the row goes on there */
    }
    return walk(c, ret, sp, 1);
}
static void forged_calls(Sh4 *c, u32 i, const Sh4 *c0, u32 csr, u32 ret, u32 sp, u32 steps) {
    extern int g_log_quiet;
    State *const s = g_s;
    Fn *const f = &g_fn[i];
    u32 callee[32], ncallee = s->ncallee, direct[32], saves[32], ndirect = 0;
    u8 pr[32];
    u16 w[128];
    if (steps > BENT_MAX) return;
    arm();
    u32 n_ = 0;
    for (u32 k = 0; k < ncallee; k++) if (!has_form(s->callee[k])) { pr[n_] = s->callee_pr[k]; callee[n_++] = s->callee[k]; }
    disarm();
    undo(csr);
    ncallee = n_;
    for (u32 k = 0; k < s->ndirect; k++) if ((saves[ndirect] = saves_of(s->direct[k])) != 0) direct[ndirect++] = s->direct[k];
    if (!ncallee && !ndirect) return;
    s->bent = 1; /* the reference looks out for devices; every register must be equal */
    s->nb = 0;
    s->most = 4 * steps + 20000;
    g_log_quiet = 1;
    for (u32 t = 0; t < s->forge; t++) {
        u32 kind = rnd() % FG_MADE, n = 0;
        if (ndirect && (!ncallee || !(rnd() & 3))) { /* a whole function that is called direct */
            const u32 who = rnd() % ndirect, m = saves[who];
            u32 r = 8 + rnd() % 9;
            while (!(m >> r & 1)) r = r == 16 ? 8 : r + 1;
            kind = r == 16 ? FG_BACK : FG_SAVED;
            s->redir = 0;
            s->post_fn = direct[who];
            s->post_reg = r;
            s->post_v = r == 16 ? 2 * (1 + rnd() % 3) : rnd() & 1 ? 1u << rnd() % 32 : rnd() | 1u;
        } else {
            const u32 who = rnd() % ncallee;
            s->redir_pr = pr[who];
            n = forge_make(w, kind, i, c0);
            s->redir = callee[who];
            s->post_fn = 0;
        }
        s->fg_irq = rnd();
        arm();
        forge_in(w, n, kind);
        s->most = 4 * steps + (kind == FG_IRQ ? IRQ_MAX : 20000);
        const int how = walk_look(c, ret, sp, kind != FG_IRQ); /* a handler asks the devices */
        ref_pages();
        end_take(g_e0, c);
        const int use = (how == BACK || how == SYNC) && (s->post_fn ? s->post_done : s->redirs) && !s->redir_else;
        disarm();
        undo(csr);
        marks_done(0);
        if (!use) { f->forged_out++; continue; }
        s->how = how;
        s->fg_n[kind]++;
        s->fg_sync += how == SYNC;
        f->forged++;
        u32 leave = ~0u;
        for (int k = 0; k < 2; k++) { /* as it is; then with a forced leave */
            int spare = 0, count = 0;
            arm();
            forge_in(w, n, kind);
            s->fg_shut = rnd() & 1;
            if (!s->post_fn && rnd() & 1) { s->given = c->slice_left = WHOLE_ROOM + (s32)(rnd() % (steps + 64)); s->fg_far++; } /* the slice ends inside */
            const int end = forged_run(c, i, ret, sp, leave);
            const u32 nt = s->ntests < TESTS_MAX ? s->ntests : TESTS_MAX;
            const int else_ = s->post_fn && !s->post_done; /* its row was refused: the blocks ran it, and they know nothing of this */
            const int told = s->told, ok = else_ || (judge(c, i, c0, k, &spare, &count) && end == how);
            disarm();
            undo(csr);
            s->given = c0->slice_left;
            if (else_) { s->fg_else += !k; break; }
            if (!ok) {
                f->forged_bad++;
                if (told < (int)TOLD_MAX) {
                    printf("  a forged callee: it %s, in the place of %08X; the end %d, the reference's %d\n", k_forge[kind], s->redir | s->post_fn, end, how);
                    fflush(stdout);
                }
                if (s->end) exit(3);
                break;
            }
            if (!nt) break;
            leave = rnd() % nt;
        }
    }
    g_log_quiet = 0;
    s->redir = s->post_fn = 0;
    s->bent = 0;
    s->most = STEP_MAX;
}

/* ---- bent calls ---- */
static u32 bend_value(u32 old, u32 size) {
    static const u32 k_float[16] = {0x80000000u, 0x3F800000u, 0xBF800000u, 0x3F000000u, 0x7F800000u, 0xFF800000u, 0x7F7FFFFFu, 0x7FBFFFFFu,
                                    0x7FC00000u, 0x00000001u, 0x00800000u, 0x4F000000u, 0xCF000000u, 0x3F7FFFFFu, 0x40490FDBu, 0x34000000u};
    State *const s = g_s;
    if (size == 4 && !(old & 1) && old - 0x8C010000u < 0x6F0000u && g_code_line[(old & (RAM_SIZE - 1)) >> 5] && rnd() & 1) /* a function? another one */
        switch (rnd() & 3) {
        case 0: if (g_whole_back_count) return g_whole_backs[rnd() % g_whole_back_count]; /* fall through */
        case 1: return g_whole_rows[rnd() % g_whole_row_count].pc;
        case 2: if (g_whole_cell_count) return g_whole_cell_pc[rnd() % g_whole_cell_count]; /* fall through */
        default: return old + 2 * (rnd() % 16);
        }
    if (size < 4 && !(rnd() % 3)) return rnd() | 0x80u << 8 * (size - 1); /* negative */
    switch (rnd() % 14) {
    case 0: case 1: return old ^ 1u << rnd() % (8 * size);
    case 2: return 0;
    case 3: return 1;
    case 4: return ~0u;
    case 5: return rnd() % 16;
    case 6: case 7: case 8: return s->nconst ? s->konst[rnd() % s->nconst] + (rnd() & 3 ? 0u : rnd() % 3 - 1u) : 2;
    case 9: case 10: return s->nload ? mem_read32(s->load[rnd() % s->nload].at & ~3u) : 3;
    case 11: return k_float[rnd() % 16];
    case 12: return old ^ 0x80000000u >> (8 * (4 - size));
    default: return old + (rnd() & 1 ? 1u : ~0u);
    }
}
static void bend_make(Bend *b, const Sh4 *c0) {
    State *const s = g_s;
    b->at = b->by = 0;
    b->size = 4;
    if (s->nload && rnd() % 6) {
        Load l = s->load[rnd() % s->nload];
        if (s->nown && rnd() & 3) { /* of sixteen loads of the whole functions the one that was tried least */
            u32 least = ~0u;
            for (u32 k = 0; k < 16; k++) {
                const Load *const o = &s->own[rnd() % s->nown];
                if (g_tried[o->by] < least) { least = g_tried[o->by]; l = *o; }
            }
        }
        const u32 at = l.at, n = l.size;
        if (l.by && g_tried[l.by] < 255) g_tried[l.by]++;
        b->by = l.by;
        b->reg = 0;
        b->size = (u8)(n > 4 ? 4 : n);
        b->at = n > 4 ? at + 4 * (rnd() & 1) : at;
        b->v = bend_value(n == 1 ? mem_read8(at) : n == 2 ? mem_read16(at) : mem_read32(b->at), b->size);
    } else if (rnd() % 3) {
        const u32 r = 4 + rnd() % 4;
        b->reg = (u8)(1 + r);
        b->v = bend_value(c0->r[r], 4);
    } else {
        const u32 r = 4 + rnd() % 8;
        b->reg = (u8)(17 + r);
        b->v = bend_value(c0->fr[r], 4);
    }
}
/* a bend that is aimed: at the branch on the way of the state to be bent that was tried least. 0: every side was seen meanwhile */
static int bend_aim(Bend *b, const Sh4 *c0) {
    State *const s = g_s;
    const Goal *g = NULL;
    for (u32 k = 0; k < 8 && s->naim; k++) {
        const Goal *const o = &s->aim[rnd() % s->naim];
        if (!(g_seen[o->br] & o->side) && (!g || g_aimed[o->br] < g_aimed[g->br])) g = o;
    }
    if (!g) return 0;
    if (g_aimed[g->br] < 255) g_aimed[g->br]++;
    u32 old, v = g->other;
    b->at = b->by = 0;
    b->size = 4;
    if (g->arg) {
        const u32 r = g->arg - ARG;
        b->reg = (u8)(1 + r);
        old = r < 16 ? c0->r[r] : c0->fr[r - 16];
    } else {
        b->reg = 0;
        b->by = g->l.by;
        b->at = g->l.at;
        b->size = (u8)(g->l.size > 4 ? 4 : g->l.size);
        if (g->l.size > 4 && rnd() & 1) b->at += 4;
        old = b->size == 1 ? mem_read8(b->at) : b->size == 2 ? mem_read16(b->at) : mem_read32(b->at);
    }
    switch (rnd() % 16) {
    case 0: case 1: case 2: break;
    case 3: case 4: v++; break;
    case 5: case 6: v--; break;
    case 7: v |= old; break;
    case 8: v = old & ~v; break;
    case 9: v ^= old; break;
    case 10: v = old ^ 0x80000000u >> (8 * (4 - b->size)); break;
    default: v = bend_value(old, b->size); break;
    }
    b->v = v;
    return 1;
}
static void bends_put(Sh4 *c) { /* between arm and disarm: undone with the rest */
    State *const s = g_s;
    for (u32 k = 0; k < s->nb; k++) {
        const Bend *b = &s->b[k];
        if (b->reg == 254) c->fpscr ^= b->v;
        else if (b->reg == 255) mem_write32(b->at, b->v); /* code: as the game would write it */
        else if (!b->reg) memcpy(g_ram_arr + (b->at & (RAM_SIZE - 1)), &b->v, b->size);
        else if (b->reg <= 16) c->r[b->reg - 1] = b->v;
        else c->fr[b->reg - 17] = b->v;
    }
}

/* Changed code: a constant or an instruction of the whole functions that the call runs is another one, written before the call
 * as the game would write it. Their rows must not be given out for it any more: the call as the dispatcher runs it, in a storm.
 * Or the FPU stands in another mode, for which the functions are not made: a row must refuse. */
static void patched_calls(Sh4 *c, u32 i, const Sh4 *c0, u32 csr, u32 ret, u32 sp, u32 steps) {
    extern int g_log_quiet;
    State *const s = g_s;
    Fn *const f = &g_fn[i];
    u32 lit[64], nlit = s->nlit;
    memcpy(lit, s->lit, sizeof lit);
    if (steps > BENT_MAX) return;
    s->bent = 1;
    s->most = 4 * steps + 20000;
    g_log_quiet = 1;
    for (u32 t = 0; t < s->patch; t++) {
        Bend *const b = &s->b[0];
        const WholeRow *const w = &g_whole_rows[i];
        const WholeRange *const r = &g_whole_ranges[w->range0 + rnd() % w->nrange];
        memset(b, 0, sizeof *b);
        b->reg = 255;
        b->size = 4;
        if (!(rnd() % 6)) { /* not the code: the FPU's mode */
            b->reg = 254;
            b->v = rnd() & 1 ? FPSCR_SZ : FPSCR_PR;
        } else if (nlit && rnd() & 1) {
            b->at = lit[rnd() % nlit];
            b->v = bend_value(mem_read32(b->at), 4);
        } else {
            const u32 at = r->lo + 2 * (rnd() % (r->bytes / 2)), op = rnd() & 1 ? 0x0009u : 0x7001u | rnd() % 15 << 8; /* nop; add #1,rn */
            b->at = at & ~3u;
            b->v = at & 2 ? (mem_read32(b->at) & 0xFFFFu) | op << 16 : (mem_read32(b->at) & 0xFFFF0000u) | op;
        }
        s->nb = 1;
        arm();
        bends_put(c);
        const int how = walk_look(c, ret, sp, 1);
        ref_pages();
        end_take(g_e0, c);
        disarm();
        undo(csr);
        marks_done(0);
        if (how != BACK && how != SYNC) { f->patched_out++; continue; }
        s->how = how;
        f->patched++;
        const u64 was = f->storms_bad;
        s->patching = 1;
        const int ok = storm_once(c, i, c0, csr, ret, sp, steps);
        s->patching = 0;
        if (f->storms_bad != was) { f->storms_bad = was; f->patched_bad++; }
        if (!ok && s->end) exit(3);
    }
    g_log_quiet = 0;
    s->nb = 0;
    s->bent = 0;
    s->most = STEP_MAX;
}

static void bent_calls(Sh4 *c, u32 i, const Sh4 *c0, u32 csr, u32 ret, u32 sp, u32 steps) {
    State *const s = g_s;
    Fn *const f = &g_fn[i];
    if (steps > BENT_MAX) return;
    s->bent = 1;
    s->nb = 0;
    s->most = 4 * steps + 20000;
    memcpy(s->aim, s->aim0, sizeof s->aim);
    s->naim = s->naim0;
    for (u32 t = 0, aims = s->naim ? s->goals : 0, end = s->bend + aims; t < end; t++) {
        if (s->nb + 3 > BENDS) { /* from the call as it is again */
            s->nb = 0;
            memcpy(s->aim, s->aim0, sizeof s->aim);
            s->naim = s->naim0;
        }
        const u32 was = s->nb;
        int aimed = 0;
        if (aims) {
            aims--;
            if (!(aimed = bend_aim(&s->b[s->nb], c0))) { end -= aims + 1; aims = 0; t--; continue; }
            s->nb++;
        }
        if (!aimed || !(rnd() & 3)) for (u32 k = rnd() % (3 - (u32)aimed) + 1; k; k--) bend_make(&s->b[s->nb++], c0);
        arm();
        bends_put(c);
        int how = walk_look(c, ret, sp, 1);
        ref_pages();
        end_take(g_e0, c);
        disarm();
        undo(csr);
        how = ref_blocks(c, ret, sp, csr, how, 1);
        if (how != BACK && how != SYNC) {
            marks_done(0);
            f->bent_out++;
            s->nb = was;
            continue;
        }
        s->how = how;
        f->bent_sync += how == SYNC;
        int spare = 0, count = 0;
        arm();
        bends_put(c);
        s->mode = 1;
        s->ntests = 0;
        const int came = whole_once(c, i);
        s->mode = 0;
        s->nplain = s->ntests;
        s->went_at = came ? 0 : c->pc;
        const int back = (came ? BACK : rest(c, ret, sp)) == how, ok = judge(c, i, c0, 0, &spare, &count) && back;
        disarm();
        undo(csr);
        f->bent++;
        for (u32 k = 0; ok && k < s->nb; k++)
            if (s->b[k].by && g_bent[s->b[k].by] < 255) g_bent[s->b[k].by]++;
        const u32 fresh = marks_done(ok);
        if (!ok) {
            if (!back && s->told < TOLD_MAX) printf("whole-shadow: WRONG %08X, bent, did not end where the reference did\n", g_whole_rows[i].pc);
            f->bent_bad++;
            if (s->told < TOLD_MAX) narrow(c, i, c0, csr, ret, sp);
            if (s->end) exit(3);
        } else {
            if (s->nplain && s->leaves && !leave_once(c, i, c0, csr, ret, sp) && s->end) exit(3);
            if (s->storm && !storm_once(c, i, c0, csr, ret, sp, steps) && s->end) exit(3);
        }
        s->goal_n += (u64)aimed;
        if (fresh) { /* something new: the next ones are built on this one, and there are more of them */
            f->bent_new++;
            s->goal_hit += (u64)aimed;
            if (end < 64 * (s->bend + s->goals)) {
                end += s->bend;
                if (aimed) { end += s->goals / 2; aims += s->goals / 2; }
            }
            if (s->goals) {
                memcpy(s->aim, s->goal, sizeof s->aim);
                s->naim = s->ngoal;
            }
        } else s->nb = was;
    }
    s->nb = 0;
    s->bent = 0;
    s->most = STEP_MAX;
}

static int shadow(Sh4 *c, u32 i) {
    State *const s = g_s;
    Fn *const f = &g_fn[i];
    if (s->in) return s->mode == 4 ? nested_ref(c, i) : s->post_fn == g_whole_rows[i].pc && !s->post_in ? posted(c, i) : 0;
    s->calls++;
    f->seen++;
    if (s->only_n) {
        u32 k = 0;
        while (k < s->only_n && s->only[k] != g_whole_rows[i].pc) k++;
        if (k == s->only_n) return 0;
    }
    if (f->seen > s->first && (!s->every || f->seen % s->every)) return 0;
    if (c->pc != g_whole_rows[i].pc) c->pc = g_whole_rows[i].pc; /* a direct call need not write it */
    s->in = 1;
    s->mode = 0;
    s->most = STEP_MAX;
    s->self = g_whole_rows[i].pc;
    f->run++;
    ta_host_room();
    g_state_extra = 1;
    const u32 csr = _mm_getcsr(), ret = c->pr, sp = c->r[15];
    const Sh4 c0 = *c;
    int spare = 0, count = 0, ok = 0;
    dc_ta_ep_take();
    g_stores0 = c->mem_stores;
    s->given = c->slice_left;
    g_c0 = c0;
    stopper_set(ret, sp);

    /* the reference */
    arm();
    int how = walk_look(c, ret, sp, 0);
    ref_pages();
    end_take(g_e0, c);
    disarm();
    undo(csr);
    memcpy(s->aim0, s->goal, sizeof s->aim0);
    s->naim0 = s->ngoal;
    how = ref_blocks(c, ret, sp, csr, how, 0);
    if (how != BACK) {
        marks_done(0);
        s->why[how == PAST ? 2 : -how - 1]++;
        f->out++;
        if (!whole_once(c, i)) f->left++;
        s->in = 0;
        return 1;
    }
    s->how = BACK;
    const u32 steps = (u32)g_e0->used;
    f->insns += steps;

    /* the whole function */
    arm();
    s->mode = 1;
    s->ntests = 0;
    const int plain_back = whole_once(c, i);
    s->mode = 0;
    s->nplain = s->ntests;
    s->went_at = plain_back ? 0 : c->pc;
    if (!plain_back) went_note(i, c->pc);
    const int back = plain_back || rest(c, ret, sp) == BACK;
    ok = judge(c, i, &c0, 0, &spare, &count) && back;
    disarm();
    if (!back) { printf("whole-shadow: WRONG %08X never came back to %08X\n", g_whole_rows[i].pc, ret); fflush(stdout); }
    const Sh4 own = g_e1->cpu;
    undo(csr);
    f->same++;
    if (!ok) f->bad++;
    if (!plain_back) f->left++;
    if (count) f->count++;
    if (!ok && s->told < TOLD_MAX) narrow(c, i, &c0, csr, ret, sp);
    marks_done(ok);
    if (!ok && s->end) exit(3);

    /* forced leaves: the ways out taken least so far; then the bent calls (they use the reference's place: the last) */
    for (u32 k = 0; ok && k < s->leaves && s->nplain; k++)
        if (!leave_once(c, i, &c0, csr, ret, sp) && s->end) exit(3);
    for (u32 k = 0; ok && k < s->storm; k++)
        if (!storm_once(c, i, &c0, csr, ret, sp, steps) && s->end) exit(3);
    if (ok && (s->bend || s->goals || s->forge || s->patch)) {
        const Sh4 e0 = g_e0->cpu;
        if (s->patch) patched_calls(c, i, &c0, csr, ret, sp, steps);
        if (s->forge) forged_calls(c, i, &c0, csr, ret, sp, steps);
        if (s->bend || s->goals) bent_calls(c, i, &c0, csr, ret, sp, steps);
        g_e0->cpu = e0; /* below: the registers that differ */
    }

    /* and on, as the game would (after a wrong call: by the interpreter) */
    if (ok) {
        const int came = whole_once(c, i);
        if (came && spare) {
            const Sh4 now = *c;
            Sh4 a = now, b = now;
            u32 at = 0;
            memcpy(a.r, g_e0->cpu.r, 64); memcpy(a.fr, g_e0->cpu.fr, 64);
            a.sr = g_e0->cpu.sr; a.fpul = g_e0->cpu.fpul; a.mach = g_e0->cpu.mach; a.macl = g_e0->cpu.macl;
            memcpy(b.r, own.r, 64); memcpy(b.fr, own.fr, 64);
            f->spare++;
            const int say = way_on(c, &a, &b, csr, &at);
            *c = now;
            if (say == 1) f->spare_dead++;
            else if (say < 0) f->spare_open++;
            else {
                char text[1500];
                int x;
                f->bad++;
                regs_cmp(&g_e0->cpu, &own, &x, text, sizeof text);
                if (s->told++ < TOLD_MAX)
                    printf("whole-shadow: WRONG %08X call %llu: a register that differs is read behind the return address %08X, at %08X:%s\n  %s\n",
                           g_whole_rows[i].pc, (unsigned long long)f->seen, ret, at, text, s->way_text[0] ? s->way_text : "memory became different");
                if (s->end) exit(3);
            }
        }
    } else {
        walk(c, ret, sp, 0);
    }
    dc_ta_ep_take();
    s->in = 0;
    return 1;
}

/* ---- on and off ---- */
static void report(void) {
    State *const s = g_s;
    Fn t = {0};
    u32 met = 0, quiet = 0, sites = 0, bad_fn = 0;
    for (u32 k = 0; k < g_whole_site_count; k++) sites += g_site_left[k] != 0;
    if (s->on == 1) {
        printf("whole-shadow: per function: PC, calls, run in the shadow, compared, wrong, left by itself, other registers "
               "(never read, not told), other count, forced leaves, wrong, instructions a call; bent calls, wrong\n");
        for (u32 i = 0; i < g_whole_row_count; i++) {
            const Fn *f = &g_fn[i];
            if (!f->seen) { quiet++; continue; }
            met += f->same != 0;
            const int wrong = f->bad || f->leaves_bad || f->bent_bad || f->storms_bad || f->forged_bad || f->patched_bad;
            bad_fn += wrong;
            printf("  %08X %9llu %7llu %7llu %5llu %5llu %6llu (%llu, %llu) %6llu %7llu %5llu %8.0f %7llu %5llu%s\n", g_whole_rows[i].pc,
                   (unsigned long long)f->seen, (unsigned long long)f->run, (unsigned long long)f->same, (unsigned long long)f->bad,
                   (unsigned long long)f->left, (unsigned long long)f->spare, (unsigned long long)f->spare_dead,
                   (unsigned long long)f->spare_open, (unsigned long long)f->count, (unsigned long long)f->leaves,
                   (unsigned long long)f->leaves_bad, f->same ? (double)f->insns / (double)f->same : 0.0,
                   (unsigned long long)f->bent, (unsigned long long)f->bent_bad, wrong ? "  WRONG" : "");
            t.seen += f->seen; t.run += f->run; t.same += f->same; t.out += f->out; t.bad += f->bad; t.left += f->left;
            t.spare += f->spare; t.spare_dead += f->spare_dead; t.spare_open += f->spare_open; t.count += f->count;
            t.leaves += f->leaves; t.leaves_bad += f->leaves_bad;
            t.storms += f->storms; t.storms_bad += f->storms_bad; t.storms_old += f->storms_old; t.storms_past += f->storms_past;
            t.bent_sync += f->bent_sync; t.forged += f->forged; t.forged_out += f->forged_out; t.forged_bad += f->forged_bad;
            t.patched += f->patched; t.patched_out += f->patched_out; t.patched_bad += f->patched_bad;
            t.bent += f->bent; t.bent_out += f->bent_out; t.bent_bad += f->bent_bad; t.bent_new += f->bent_new;
        }
        if (quiet) {
            printf("  never called:");
            for (u32 i = 0; i < g_whole_row_count; i++) if (!g_fn[i].seen) printf(" %08X", g_whole_rows[i].pc);
            printf("\n");
        }
        if (g_whole_site_count) {
            u32 n = 0;
            for (u32 k = 0; k < g_whole_site_count; k++)
                if (!g_site_left[k] && g_fn[g_whole_sites[k].fn].seen && n++ < 400)
                    printf("%s%u:%08X/%u", n == 1 ? "  ways out never taken, of functions that ran: " : " ", k, g_whole_sites[k].pc, g_whole_sites[k].kind);
            if (n) printf(" (%u)\n", n);
        }
        if (s->nwent) {
            printf("  left by itself, the function and where the game went on: ");
            for (u32 k = 0; k < s->nwent; k++)
                printf(" %08X>%08X:%llu", g_whole_rows[s->went[k].fn].pc, s->went[k].pc, (unsigned long long)s->went[k].n);
            printf("\n");
        }
        if (s->blocks) printf("whole-shadow: against the blocks and natives as they are set (SA_WHOLE_REF)\n");
        printf("whole-shadow: functions %u, compared %u, calls %llu, in the shadow %llu, compared %llu, not comparable %llu (stop %llu, sync %llu, long %llu), "
               "other registers %llu (never read %llu, not told %llu), other count %llu, failed %llu\n",
               g_whole_row_count, met, (unsigned long long)t.seen, (unsigned long long)t.run, (unsigned long long)t.same, (unsigned long long)t.out,
               (unsigned long long)s->why[0], (unsigned long long)s->why[1], (unsigned long long)s->why[2],
               (unsigned long long)t.spare, (unsigned long long)t.spare_dead, (unsigned long long)t.spare_open, (unsigned long long)t.count,
               (unsigned long long)t.bad);
        printf("whole-leaves: ways out %u, taken %u, forced leaves %llu, failed %llu\n", g_whole_site_count, sites, (unsigned long long)t.leaves,
               (unsigned long long)t.leaves_bad);
        printf("whole-storm: %u a call: runs %llu, leaves %llu, stores into code %llu, rows shut %llu, slices %llu, failed %llu, wrong as the blocks alone are %llu, past the call as a native goes %llu; interrupts inside compared runs of all kinds %u\n", s->storm,
               (unsigned long long)t.storms, (unsigned long long)s->st_n[0], (unsigned long long)s->st_n[1], (unsigned long long)s->st_n[2],
               (unsigned long long)s->st_n[3], (unsigned long long)t.storms_bad, (unsigned long long)t.storms_old, (unsigned long long)t.storms_past, s->nirq);
        printf("whole-patched: %u a call: compared %llu (in %llu whole functions ran all the same), not comparable %llu, failed %llu\n", s->patch,
               (unsigned long long)t.patched, (unsigned long long)s->pt_ran, (unsigned long long)t.patched_out, (unsigned long long)t.patched_bad);
        printf("whole-forged: %u a call: compared %llu, not comparable %llu, ended at a sync point %llu, a slice that ends inside %llu, failed %llu\n", s->forge,
               (unsigned long long)(t.forged - s->fg_else), (unsigned long long)(t.forged_out + s->fg_else), (unsigned long long)s->fg_sync, (unsigned long long)s->fg_far,
               (unsigned long long)t.forged_bad);
        for (u32 k = 0; s->forge && k < FG_N; k++) printf("  a callee that %s: %llu\n", k_forge[k], (unsigned long long)s->fg_n[k]);
        u32 ran = 0, side[2] = {0, 0};
        const char *cover = getenv("SA_WHOLE_COVER");
        FILE *cf = cover && *cover ? fopen(cover, "w") : NULL;
        for (u32 k = 0; k < RAM_SIZE >> 1; k++) {
            const u8 v = g_seen[k];
            if (!(v & RAN)) continue;
            ran++;
            side[0] += (v & YES) != 0;
            side[1] += (v & NO) != 0;
            if (cf) fprintf(cf, "%08X%s%s%s\n", 0x8C000000u + 2 * k, v & YES ? " taken" : "", v & NO ? " passed" : "", g_bent[k] ? " bent" : "");
        }
        for (u32 k = 0; cf && k < g_whole_site_count; k++) /* the ways out: which test, where the code goes on, its kind, the function, how often */
            fprintf(cf, "way %u %08X %u %08X %u\n", k, g_whole_sites[k].pc, g_whole_sites[k].kind, g_whole_rows[g_whole_sites[k].fn].pc, g_site_left[k]);
        if (cf) fclose(cf);
        printf("whole-bent: %u a call: compared %llu (%llu ended at a sync point), not comparable %llu, with something new %llu, failed %llu; instructions compared in all %u, "
               "branches taken %u, passed %u\n", s->bend, (unsigned long long)t.bent, (unsigned long long)t.bent_sync, (unsigned long long)t.bent_out,
               (unsigned long long)t.bent_new, (unsigned long long)t.bent_bad, ran, side[0], side[1]);
        if (s->goals) printf("whole-goals: %u a call: compared %llu, with something new %llu\n", s->goals, (unsigned long long)s->goal_n, (unsigned long long)s->goal_hit);
        printf("whole-shadow: %llu runs, %.0f pages a run; functions with a fault: %u\n", (unsigned long long)s->passes,
               s->passes ? (double)s->pages / (double)s->passes : 0.0, bad_fn);
    } else {
        printf("whole-force: tests %llu, leaves %llu (one in %u, seed %u), ways out %u, taken %u\n", (unsigned long long)s->force_tests,
               (unsigned long long)s->force_left, s->force_n, s->seed, g_whole_site_count, sites);
        if (s->fpu_n) {
            printf("whole-force: WRONG, %u times a function went on with PR or SZ set, last at way out %u\n", s->fpu_n, s->fpu_on - 1);
            t.bad++;
        }
    }
    fflush(stdout);
    if (t.bad || t.leaves_bad || t.bent_bad || t.storms_bad || t.forged_bad || t.patched_bad) _exit(3); /* the first handler registered is the last one that runs */
}

static u32 env_num(const char *n, u32 d) {
    const char *v = getenv(n);
    return v && *v ? (u32)strtoul(v, NULL, 0) : d;
}

/* The program's own data, by its header: everything that is static anywhere in it, main RAM (a static array here) included */
static void program_data(void) {
    u8 *const base = (u8 *)GetModuleHandleA(NULL);
    const IMAGE_NT_HEADERS *nt = (const IMAGE_NT_HEADERS *)(base + ((const IMAGE_DOS_HEADER *)base)->e_lfanew);
    const IMAGE_SECTION_HEADER *h = IMAGE_FIRST_SECTION(nt);
    for (u32 i = 0; i < nt->FileHeader.NumberOfSections; i++, h++)
        if (!memcmp(h->Name, ".data\0\0\0", 8)) range_add(base + h->VirtualAddress, (h->Misc.VirtualSize + PAGE - 1) & ~(size_t)(PAGE - 1));
}

static void range_heap(void *p, size_t n) { range_add(p, n); }

/* The first call: everything that is allocated at the start is there now */
static int first_call(Sh4 *c, u32 i) {
    ta_host_room();
    program_data();
    range_add(g_vram, VRAM_SIZE);
    range_add(g_aram, ARAM_SIZE);
    recomp_host_state(range_heap);
    whole_host_state(range_heap);
    mems_init();
    for (u32 k = 0; k < g_whole_row_count; k++)
        for (u32 j = g_whole_rows[k].range0; j < (u32)g_whole_rows[k].range0 + g_whole_rows[k].nrange; j++)
            for (u32 a = g_whole_ranges[j].lo; a < g_whole_ranges[j].lo + g_whole_ranges[j].bytes; a += 2) g_seen[(a & (RAM_SIZE - 1)) >> 1] = OF;
    g_whole_force = on_test;
    g_whole_hook = shadow;
    return shadow(c, i);
}

__attribute__((constructor)) static void wholecheck_init(void) {
    const char *f = getenv("SA_WHOLE_FORCE"), *o = getenv("SA_WHOLE_ONLY");
    const int on = env_num("SA_WHOLE_SHADOW", 0) != 0;
    if (!on && !(f && *f && strcmp(f, "0"))) return;
    if (!g_whole_row_count) { printf("wholecheck: this build has no whole functions\n"); return; }
    State *s = (State *)VirtualAlloc(NULL, sizeof *s, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    g_fn = (Fn *)VirtualAlloc(NULL, sizeof(Fn) * (g_whole_row_count + 1), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    g_seen = (u8 *)VirtualAlloc(NULL, RAM_SIZE >> 1, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    g_tried = (u8 *)VirtualAlloc(NULL, RAM_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    g_site_left = (u32 *)VirtualAlloc(NULL, 4 * ((size_t)g_whole_site_count + 1), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    g_aimed = (u8 *)VirtualAlloc(NULL, RAM_SIZE >> 1, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!s || !g_fn || !g_site_left || !g_seen || !g_tried || !g_aimed) { printf("wholecheck: out of memory\n"); exit(1); }
    g_bent = g_tried + (RAM_SIZE >> 1);
    s->seed = env_num("SA_WHOLE_SEED", 1);
    g_s = s;
    if (on) {
        g_keep = (u8 *)VirtualAlloc(NULL, (size_t)KEEP_MAX * PAGE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        g_fin = (u8 *)VirtualAlloc(NULL, (size_t)MEM_PAGES * PAGE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        g_e0 = (End *)VirtualAlloc(NULL, 2 * sizeof(End), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (!g_keep || !g_fin || !g_e0) { printf("wholecheck: out of memory\n"); exit(1); }
        g_e1 = g_e0 + 1;
        s->on = 1;
        s->end = env_num("SA_WHOLE_END", 0) != 0;
        s->first = env_num("SA_WHOLE_FIRST", 64);
        s->every = env_num("SA_WHOLE_EVERY", 512);
        s->leaves = env_num("SA_WHOLE_LEAVES", 2);
        s->bend = env_num("SA_WHOLE_BEND", 0);
        s->goals = env_num("SA_WHOLE_GOALS", 0);
        s->storm = env_num("SA_WHOLE_STORM", 0);
        s->forge = env_num("SA_WHOLE_FORGE", 0);
        s->patch = env_num("SA_WHOLE_PATCH", 0);
        if ((s->blocks = env_num("SA_WHOLE_REF", 0) != 0)) s->forge = s->patch = 0;
        while (o && *o && s->only_n < 64) {
            char *e;
            const u32 pc = (u32)strtoul(o, &e, 16);
            if (e == o) break;
            s->only[s->only_n++] = pc;
            o = *e == ',' ? e + 1 : e;
        }
        _putenv("SA_GD_THREAD=0"); /* nobody else may write the program's data meanwhile */
        AddVectoredExceptionHandler(1, on_fault);
        g_whole_hook = first_call;
        printf("wholecheck: the shadow run: the first %u calls of a function, then one in %u; %u forced leaves a call\n", s->first, s->every, s->leaves);
    } else {
        char *e;
        s->on = 2;
        s->force_n = (u32)strtoul(f, &e, 0);
        if (*e == ':') s->seed = (u32)strtoul(e + 1, NULL, 0);
        if (!s->force_n) s->force_n = 1;
        s->mode = 3;
        g_whole_force = on_test;
        printf("wholecheck: a leave at one test in %u, seed %u\n", s->force_n, s->seed);
    }
    s->rng = s->seed * 2654435761u + 1;
    atexit(report);
}
#endif /* WHOLE_BUILT */
#endif /* _WIN32 */

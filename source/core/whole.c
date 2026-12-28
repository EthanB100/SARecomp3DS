/* Whole functions (whole.h): what the look-up gives out for them, the cells of their calls, and the way out through the
 * dispatcher's loop and back. The functions themselves are generated. */
#include "core/whole.h"
#include "core/fast/fast_sync.h"
#include "core/natives/native_common.h" /* sh4_step1 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int g_whole_on = 1;
int g_whole_n;
WholeStats g_whole_stats;

#if !WHOLE_BUILT
/* the exact set, a set without direct links, or none: the blocks run */
void whole_refresh(void) {}
RecompFn whole_pick(u32 pc, RecompFn fn) { (void)pc; return fn; }
void whole_note(u32 pc, const RecompFront *fe) { (void)pc; (void)fe; }
void whole_kill(void) {}
void whole_links_built(void) {}
void whole_host_stack(const void *lowest) { (void)lowest; }
int whole_say(char *line, u32 size) { (void)line; (void)size; return 0; }
#ifndef __3DS__
void whole_probe(u32 pc, RecompFront *fe) { (void)pc; (void)fe; }
#endif

#else
uintptr_t g_whole_floor = UINTPTR_MAX;
s32 (*g_whole_near)(Sh4 *c, s32 left, u8 *sph, WholeFn fn);

#ifndef __3DS__
int (*g_whole_hook)(Sh4 *c, u32 i);
int (*g_whole_force)(u32 site);
RecompFn (*g_whole_pick_hook)(u32 pc, RecompFn fn), (*g_whole_note_hook)(u32 pc, RecompFn fn);
int g_whole_plant;
RecompFn (*g_whole_probe)(u32 pc, RecompFn fn, WholeCalled call);

__attribute__((constructor)) static void whole_host_init(void) {
    const char *v = getenv("SA_WHOLE"), *p = getenv("SA_WHOLE_PLANT");
    if (v && *v) g_whole_on = atoi(v) != 0;
    if (p && *p) g_whole_plant = atoi(p);
}
#endif

/* ---- the natives' called forms ----
 * One table a file, named here. */
#ifndef NO_NATIVE_MATRIX
extern const WholeCalledRow k_mx_called[]; /* matrix_native.c */
#endif
#ifndef NO_NATIVE_GAME
extern const WholeCalledRow k_gn_called[]; /* game_native.c */
#endif
#ifndef NO_NATIVE_GAME2
extern const WholeCalledRow k_g2_called[]; /* game_native2.c */
#endif
#ifndef NO_NATIVE_SHCDIV
extern const WholeCalledRow k_dv_called[]; /* shcdiv_native.c */
#endif
static const WholeCalledRow *const k_called[] = {
#ifndef NO_NATIVE_MATRIX
    k_mx_called,
#endif
#ifndef NO_NATIVE_GAME
    k_gn_called,
#endif
#ifndef NO_NATIVE_GAME2
    k_g2_called,
#endif
#ifndef NO_NATIVE_SHCDIV
    k_dv_called,
#endif
    NULL,
};

static WholeCalled called_form(u32 pc, RecompFn fn) {
    for (u32 t = 0; k_called[t]; t++)
        for (const WholeCalledRow *r = k_called[t]; r->fn; r++)
            if (r->fn == fn && (!r->pc || r->pc == pc || WHOLE_PLANT(13))) return r->call;
    return NULL;
}

/* ---- the tables by PC ---- */
typedef struct Slot { u32 pc, id; } Slot;
#define SLOT_NONE 1u                /* no PC is odd */
typedef struct Map { Slot *s; u32 mask; } Map;
static Map g_at, g_cells;           /* the rows, then the return addresses; the cells */

static inline u32 map_hash(u32 pc) { return (pc >> 1) * 0x9E3779B1u >> 16; }

static int map_make(Map *m, u32 n) {
    u32 size = 16;
    while (size < 4 * n) size *= 2;
    if (size > 65536) return 0;
    free(m->s);
    m->s = (Slot *)malloc(sizeof(Slot) * size);
    m->mask = size - 1;
    if (!m->s) return 0;
    for (u32 i = 0; i < size; i++) m->s[i].pc = SLOT_NONE;
    return 1;
}
static void map_put(Map *m, u32 pc, u32 id) {
    u32 h = map_hash(pc) & m->mask;
    while (m->s[h].pc != SLOT_NONE) h = (h + 1) & m->mask;
    m->s[h].pc = pc;
    m->s[h].id = id;
}
static inline u32 map_get(const Map *m, u32 pc) { /* the id, or ~0 */
    for (u32 h = map_hash(pc) & m->mask;; h = (h + 1) & m->mask) {
        if (m->s[h].pc == pc) return m->s[h].id;
        if (m->s[h].pc == SLOT_NONE) return ~0u;
    }
}

/* Per row: touches a sync range (never given out); g_cpu.code_gen of the last check, and what it said. Per range:
 * recomp_range_ok's own. Per return address: what stands there, and the emptying it is from. */
static struct { u8 *bad, *ok; u32 *gen; u32 *repoch; u8 *rstate; RecompFn *back; u32 *back_gen; u16 *live; } g_st;
static u32 g_ranges, g_nlive, g_kills = 1;

static int tables_make(void) {
    static int state; /* 0 not tried, 1 made, 2 cannot */
    const u32 nr = g_whole_row_count, nb = g_whole_back_count, nc = g_whole_cell_count;
    if (state) return state == 1;
    state = 2;
    for (u32 i = 0; i < nr; i++) {
        const u32 end = (u32)g_whole_rows[i].range0 + g_whole_rows[i].nrange;
        if (end > g_ranges) g_ranges = end;
    }
    g_st.bad = (u8 *)calloc(nr + 1, 1);
    g_st.ok = (u8 *)calloc(nr + 1, 1);
    g_st.gen = (u32 *)calloc(nr + 1, 4);
    g_st.repoch = (u32 *)calloc(g_ranges + 1, 4);
    g_st.rstate = (u8 *)calloc(g_ranges + 1, 1);
    g_st.back = (RecompFn *)calloc(nb + 1, sizeof(RecompFn));
    g_st.back_gen = (u32 *)calloc(nb + 1, 4);
    g_st.live = (u16 *)calloc(nc + 1, 2);
    if (!g_st.bad || !g_st.ok || !g_st.gen || !g_st.repoch || !g_st.rstate || !g_st.back || !g_st.back_gen || !g_st.live ||
        !map_make(&g_at, nr + nb) || !map_make(&g_cells, nc)) {
        dc_log("whole: no memory for the tables: the blocks run\n");
        return 0;
    }
    for (u32 i = 0; i < nr; i++) map_put(&g_at, g_whole_rows[i].pc, i);
    for (u32 i = 0; i < nb; i++) map_put(&g_at, g_whole_backs[i], nr + i);
    for (u32 i = 0; i < nc; i++) map_put(&g_cells, g_whole_cell_pc[i], i);
    state = 1;
    return 1;
}

/* The functions read and write the game's stack, and constant addresses of its data, without asking for watched code:
 * nothing that the look-up can give out lies there. */
static int no_code_in(u32 lo, u32 n) {
    const u32 a = (lo & (RAM_SIZE - 1)) >> 6, b = ((lo & (RAM_SIZE - 1)) + n + 63) >> 6;
    return g_recomp_dir[a] == g_recomp_dir[b];
}

void whole_refresh(void) {
    const u32 nr = g_whole_row_count;
    static int logged;
    u32 bad = 0;
    g_whole_n = 0;
    whole_kill();
    if (!nr) {
        if (!logged++) dc_log("whole: no whole functions in this build: the blocks run\n");
        return;
    }
    if (!no_code_in(WHOLE_STACK_LO, WHOLE_STACK_N) || !no_code_in(WHOLE_DATA_LO, WHOLE_DATA_N)) {
        if (!logged++) dc_log("whole: the set has code where the game keeps its stack or data: the blocks run\n");
        return;
    }
    if (!tables_make()) return;
#ifndef __3DS__
    if (g_whole_floor == UINTPTR_MAX) g_whole_floor = whole_host_sp() - 0x60000u; /* of 1 MB */
#endif
    for (u32 i = 0; i < nr; i++) {
        const WholeRow *w = &g_whole_rows[i];
        u8 touch = 0;
        for (u32 j = 0; j < w->nrange && !touch; j++) {
            const WholeRange *r = &g_whole_ranges[w->range0 + j];
            touch = (u8)fast_sync_touch(r->lo, r->bytes);
        }
        g_st.bad[i] = touch;
        g_st.gen[i] = 0;
        bad += touch;
    }
    g_whole_n = (int)(nr - bad);
    if (!logged++)
        dc_log("whole: %u whole functions (%u more wait in their code: refused), %u return addresses, %u call targets%s%s\n", nr - bad,
               bad, g_whole_back_count, g_whole_cell_count, g_whole_on ? "" : "; OFF (key whole 0): the blocks run",
               g_whole_floor == UINTPTR_MAX ? "; OFF: the stack's end is not known" : "");
}

void whole_host_stack(const void *lowest) {
    const uintptr_t lo = (uintptr_t)lowest, sp = whole_host_sp();
    g_whole_floor = sp > lo && sp - lo <= 0x8000u ? lo + WHOLE_KEEP : UINTPTR_MAX;
}

/* ---- the look-up ---- */
static int row_ok(u32 i) {
    const WholeRow *w = &g_whole_rows[i];
    if (g_st.bad[i]) return 0;
    if (g_st.gen[i] == g_cpu.code_gen) return g_st.ok[i];
    u8 ok = 1;
    for (u32 j = w->range0; ok && j < (u32)w->range0 + w->nrange; j++) {
        const WholeRange *r = &g_whole_ranges[j];
        ok = (u8)(recomp_range_ok(r->lo, r->bytes, r->hash, &g_st.repoch[j], &g_st.rstate[j]) || WHOLE_PLANT(6));
    }
    for (u32 j = w->range0; ok && !WHOLE_PLANT(7) && j < (u32)w->range0 + w->nrange; j++)
        recomp_links_mark(g_whole_ranges[j].lo, g_whole_ranges[j].bytes); /* a store there: c->irq_dirty, and the function leaves */
    g_st.gen[i] = g_cpu.code_gen;
    g_st.ok[i] = ok;
    return ok;
}

void whole_links_built(void) {
    for (u32 i = 0; g_whole_n && i < g_whole_row_count; i++)
        if (g_st.gen[i] == g_cpu.code_gen && g_st.ok[i])
            for (u32 j = g_whole_rows[i].range0; j < (u32)g_whole_rows[i].range0 + g_whole_rows[i].nrange; j++)
                recomp_links_mark(g_whole_ranges[j].lo, g_whole_ranges[j].bytes);
}

static inline int whole_wanted(void) {
#if KEYMIX_BUILT
    return g_whole_on || keymix_mask() != 0; /* the rows are doors then: they read the switch at every call */
#else
    return g_whole_on;
#endif
}

static inline RecompFn pick(u32 pc, RecompFn fn) {
    if (!g_whole_n || !g_fast) return fn;
    const u32 id = map_get(&g_at, pc), nr = g_whole_row_count;
    if (id == ~0u) return fn;
    if (id < nr) {
        if (!whole_wanted() || !row_ok(id)) return fn;
        g_whole_behind[id] = fn;
        return g_whole_rows[id].row;
    }
    g_st.back[id - nr] = fn; /* with the key at 0 as well: the blocks' own return links name whole_back */
    g_st.back_gen[id - nr] = g_kills;
    return whole_wanted() ? whole_back : fn;
}

RecompFn whole_pick(u32 pc, RecompFn fn) {
    fn = pick(pc, fn);
#ifndef __3DS__
    if (UNLIKELY(g_whole_pick_hook != NULL)) fn = g_whole_pick_hook(pc, fn);
#endif
    return fn;
}

void whole_note(u32 pc, const RecompFront *fe) {
    if (!g_whole_n || fe->n == RECOMP_NONE || !fe->fn) return;
#ifndef __3DS__
    if (UNLIKELY(g_whole_note_hook != NULL)) ((RecompFront *)fe)->fn = g_whole_note_hook(pc, fe->fn);
#endif
    const u32 k = map_get(&g_cells, pc);
    if (k == ~0u) return;
    WholeCell *q = &g_whole_cell[k];
    if (q->fn) return; /* since the last emptying: the same answer */
    q->pc = pc;
    q->n = fe->n;
    q->fn = fe->fn;
    q->call = called_form(pc, fe->fn);
#ifdef SA_HWTEST
    q->pad = WH_GET(fe);
#endif
    g_st.live[g_nlive++] = (u16)k;
}

#ifndef __3DS__
void whole_probe(u32 pc, RecompFront *fe) {
    if (LIKELY(g_whole_probe == NULL) || !g_fast) return;
    const WholeCalled call = called_form(pc, fe->fn);
    if (!call) return;
    whole_note(pc, fe);
    fe->fn = g_whole_probe(pc, fe->fn, call);
}
#endif

void whole_kill(void) {
    if (WHOLE_PLANT(5)) { g_kills++; return; }
    for (u32 i = 0; i < g_nlive; i++) {
        WholeCell *q = &g_whole_cell[g_st.live[i]];
        q->pc = SLOT_NONE;
        q->fn = NULL;
        q->call = NULL;
    }
    g_nlive = 0;
    g_kills++;
}

/* ---- out and back ---- */
#ifdef __3DS__
/* into a block as the dispatcher goes (sh4.c recomp_call): recomp_enter keeps r4-r10, which the blocks do not */
static inline __attribute__((always_inline)) void whole_enter(RecompFn fn, Sh4 *c) {
    register Sh4 *r0_ __asm__("r0") = c;
    register RecompFn r3_ __asm__("r3") = fn;
    __asm__ volatile("bl recomp_enter" : "+r"(r0_), "+r"(r3_) : : "r1", "r2", "r12", "lr", "cc", "memory",
                     "d0", "d1", "d2", "d3", "d4", "d5", "d6", "d7");
}
#else
static inline void whole_enter(RecompFn fn, Sh4 *c) { fn(c); }
#endif

static struct { u32 pc, sp; } g_wait = {SLOT_NONE, 0}; /* the innermost call out: where it comes back to */

void whole_back(Sh4 *restrict c) {
    const u32 pc = c->pc;
    if (LIKELY(g_wait.pc == pc && g_wait.sp == c->r[15])) return; /* to out_loop, below */
    const u32 id = g_whole_n ? map_get(&g_at, pc) : ~0u;
    if (id == ~0u || g_st.back_gen[id - g_whole_row_count] != g_kills) return; /* the dispatcher looks it up */
    RecompFn fn = g_st.back[id - g_whole_row_count];
    WH_SET(c, WH_V2);
    RECOMP_MUSTTAIL return fn(c);
}

/* The dispatcher's loop (sh4.c sh4_run) with fn first, until the game is at ret with this r15. What only sh4_run can do
 * (the sync points, the boot ROM's calls) is left to it, and so are the interrupts: they are taken with no function on the
 * stack. */
static s32 out_loop(Sh4 *c, RecompFn fn, u32 ret) {
    const u32 was_pc = g_wait.pc, was_sp = g_wait.sp, sp = c->r[15];
    s32 left = WHOLE_LEFT;
    g_whole_stats.outs++;
    g_wait.pc = ret;
    g_wait.sp = sp;
    struct Sh4RetLink *const e = RL_ENTRY(c, ret);
    e->pc = ret;
    e->fn = whole_back;
    for (;;) {
        if (LIKELY(fn != NULL)) whole_enter(fn, c);
        else {
            const u32 pc = c->pc;
            if (fast_head_maybe(pc) || (pc & 0xFFFFF000u) == 0x8C001000u) break;
            WH_SET(c, WH_INT);
            sh4_step1(c);
        }
        if ((UNLIKELY(c->irq_dirty) && !WHOLE_PLANT(4)) || UNLIKELY(c->stop) || UNLIKELY(c->slice_left < WHOLE_ROOM)) break;
        const u32 pc = c->pc;
        if (LIKELY(pc == ret && c->r[15] == sp) || (WHOLE_PLANT(1) && pc == ret) || (WHOLE_PLANT(2) && pc - ret < 8u)) {
            /* back: but the functions are made for PR = SZ = 0 */
            if (LIKELY(!(c->fpscr & (FPSCR_PR | FPSCR_SZ))) || WHOLE_PLANT(3)) left = c->slice_left;
            break;
        }
        const RecompFront *const b = recomp_find(pc, c->slice_left);
        fn = b ? b->fn : NULL;
        if (b) WH_SET(c, WH_GET(b));
    }
    g_wait.pc = was_pc;
    g_wait.sp = was_sp;
    WH_SET(c, WH_FN);
    return left;
}

#ifndef __3DS__
/* SA_WHOLE_OUTS=n: at the end the n callees that the functions called out most, and how many of those calls a native's called
 * form had refused */
static struct { u32 pc, n, refused; } g_outs[4096];
static u32 g_outs_say;
static void out_count(u32 pc, int refused) {
    u32 h = (pc >> 1) * 0x9E3779B1u >> 20;
    while (g_outs[h].n && g_outs[h].pc != pc) h = (h + 1) & 4095u;
    g_outs[h].pc = pc;
    g_outs[h].n++;
    g_outs[h].refused += refused != 0;
}
static void outs_print(void) {
    for (u32 i = 0; i < g_outs_say; i++) {
        u32 best = 0;
        for (u32 j = 1; j < 4096; j++)
            if (g_outs[j].n > g_outs[best].n) best = j;
        if (!g_outs[best].n) break;
        printf("whole: called out %08X: %u, of them refused %u\n", (unsigned)g_outs[best].pc, (unsigned)g_outs[best].n, (unsigned)g_outs[best].refused);
        g_outs[best].n = 0;
    }
}
__attribute__((constructor)) static void outs_init(void) {
    const char *v = getenv("SA_WHOLE_OUTS");
    if (v && (g_outs_say = (u32)atoi(v)) != 0) atexit(outs_print);
}
#define OUT_COUNT(pc, refused) do { if (UNLIKELY(g_outs_say)) out_count((pc), (refused)); } while (0)
#else
#define OUT_COUNT(pc, refused) ((void)0)
#endif

/* The general way out to pc */
static s32 out_at(Sh4 *c, u32 pc, u32 ret, s32 left) {
    c->pc = pc;
    c->slice_left = left;
    const RecompFront *const b = recomp_find(pc, left);
    if (b) WH_SET(c, WH_GET(b));
    return out_loop(c, b ? b->fn : NULL, ret);
}

/* A computed call: the last targets, and what the look-up gave out there: a native's called form, or a whole function. Both
 * run without the way out. Since the last emptying of the front cache (kills), so what the look-up said still holds. */
typedef struct WholeAt { u32 pc, kills; WholeCalled call; WholeFn fn; u32 row, pad; } WholeAt;
static WholeAt g_ats[64];

static __attribute__((noinline)) void at_fill(WholeAt *t, u32 pc, s32 left) {
    const RecompFront *const b = recomp_find(pc, left);
    const u32 id = map_get(&g_at, pc);
    if (!b) { t->pc = SLOT_NONE; return; }
    t->pc = pc;
    t->kills = g_kills;
    t->call = called_form(pc, b->fn);
    t->row = id;
    t->fn = id < g_whole_row_count && b->fn == g_whole_rows[id].row ? g_whole_rows[id].fn : NULL;
#ifdef SA_HWTEST
    t->pad = WH_GET(b);
#endif
}

s32 whole_out_at(Sh4 *c, u32 pc, u32 ret, s32 left) {
    WholeAt *const t = &g_ats[(pc >> 1) * 0x9E3779B1u >> 26];
    if (UNLIKELY(t->pc != pc || (t->kills != g_kills && !WHOLE_PLANT(9)))) at_fill(t, pc, left);
    if (LIKELY(t->pc == pc)) {
        if (t->call) {
            WH_SET(c, WH_GET(t));
            const s32 v = t->call(c, left);
            WH_SET(c, WH_FN);
            if (LIKELY(v != WHOLE_REFUSED)) return v;
        } else if (t->fn && LIKELY(left >= WHOLE_ROOM) && !WHOLE_DEEP()) {
            const u32 sp = c->r[15];
            const s32 v = WHOLE_DIRECT(c, t->row, t->fn, left, WHOLE_SPH(sp));
            if (LIKELY(v != WHOLE_LEFT) && UNLIKELY(c->pr != ret) && !WHOLE_PLANT(8)) return whole_leave(c, c->pr, sp, v);
            return v;
        }
    }
    OUT_COUNT(pc, t->pc == pc && t->call);
    return out_at(c, pc, ret, left);
}

s32 whole_out(Sh4 *c, u32 k, u32 ret, s32 left) {
    const WholeCell *const q = &g_whole_cell[k];
    OUT_COUNT(g_whole_cell_pc[k], q->call != NULL);
    if (UNLIKELY(!q->fn) || UNLIKELY(q->n > left)) return out_at(c, g_whole_cell_pc[k], ret, left); /* the look-up fills it */
    c->pc = q->pc;
    c->slice_left = left;
    WH_SET(c, WH_GET(q));
    return out_loop(c, q->fn, ret);
}

#ifndef __3DS__
/* what lies on the heap and changes while the game runs (platform/host/wholecheck.c puts it back between its runs) */
void whole_host_state(void (*f)(void *p, size_t n)) {
    const u32 nr = g_whole_row_count, nb = g_whole_back_count, nc = g_whole_cell_count;
    f(g_st.ok, nr);
    f(g_st.gen, 4 * (size_t)nr);
    f(g_st.repoch, 4 * (size_t)g_ranges);
    f(g_st.rstate, g_ranges);
    f(g_st.back, sizeof(RecompFn) * nb);
    f(g_st.back_gen, 4 * (size_t)nb);
    f(g_st.live, 2 * (size_t)nc);
}

s32 whole_run(Sh4 *c, u32 i) { return g_whole_rows[i].fn(c, c->slice_left, WHOLE_SPH(c->r[15])); }

/* a direct call while a test looks on: the hook wants r15 and the slice in c, as at a row */
s32 whole_direct_hook(Sh4 *c, u32 i, s32 left, u8 *sph) {
    const u32 sp = 0x8C000000u + (u32)(sph - g_ram_arr);
    c->slice_left = left;
    c->r[15] = sp;
    if (!g_whole_hook(c, i)) return g_whole_rows[i].fn(c, left, sph);
    return c->pc == c->pr && c->r[15] == sp ? c->slice_left : WHOLE_LEFT;
}
#endif

int whole_say(char *line, u32 size) {
    if (!g_whole_row_count) return snprintf(line, size, "whole: no whole functions in this build");
    return snprintf(line, size, "whole: key %d, %d of %u functions, entries %u, calls out %u, leaves %u, blocks instead %u", g_whole_on,
                    g_whole_n, g_whole_row_count, (unsigned)g_whole_stats.entries, (unsigned)g_whole_stats.outs,
                    (unsigned)g_whole_stats.lefts, (unsigned)g_whole_stats.refused);
}
#endif /* WHOLE_BUILT */

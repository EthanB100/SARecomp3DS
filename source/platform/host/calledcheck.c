/* The natives' called forms (core/whole.h WholeCalled) on the calls that the game really makes. Host only; the fast engine.
 *
 * A whole function calls a native through its called form, the blocks call the native itself. Here the called forms are tried on
 * the calls from the blocks too: the look-up gives out a probe in place of each native that has one. At a sampled call the form
 * runs on a copy of the CPU; then main RAM is put back, with the store queues and the two registers that say where they go (a
 * small sprite's draw writes them), and the interpreter, which shares no line with it, runs the same instructions from the same
 * state; then all of it is put back again and the native runs as always. So the run itself, its state lines too, is the same as
 * without the check, and every form is checked whether a whole function calls it yet or not.
 *
 * Compared: where the game goes on, the slice, the CPU (every register, both FP banks, the control registers, stop, irq_dirty),
 * the idle detector, whether anything was stored, the store queues, and all of main RAM. A form that refuses must have left all of it as it was. A
 * form that goes on elsewhere (WHOLE_LEFT) did something that the interpreter's step for step run has no name for: the step over far
 * triangles, which tests/run.sh trifar and matrix_leaf check. The model draw sends to the graphics chip and cannot run twice:
 * it is only counted (tests/run.sh onepass_draw, and the whole functions' own check of the machine).
 *
 *   SA_CALLED_CHECK=1    on
 *   SA_CALLED_CHECK=2    another way: every call goes to the called form and stays there, the model draw's too; the native runs
 *                        only when the form refuses, as in a whole function. The run's state lines must be those of a run without
 *   SA_CALLED_SITES=1    at the end also one line for each place that calls a form: how many of its calls the form refused
 *   SA_CALLED_FIRST=n    the first n calls of a form from each return address (default 8), and after that
 *   SA_CALLED_EVERY=n    every n-th call of the form (default 2048; 0: none)
 *   SA_CALLED_FORGE=n    with 1: beside each sampled call n more from the same state with a part of it changed, for the ways that no
 *                        recording takes: the numbers (no number, infinite, 0, 1, very small and large ones), the addresses (over
 *                        each other, on the stack, misaligned, in another mirror, at the end of RAM), the words they point to, the
 *                        slice too short, a watched line under what is written, FPSCR.PR and SZ, the idle detector. The interpreter
 *                        runs only what the form answered, so no address that is none reaches the machine
 *   SA_CALLED_PLANT=n    with 1: a wrong register (1), a wrong word on the stack (2), a slice one short (3), a form that refuses
 *                        after it has written (4), a wrong word in a store queue (5): the check must report it
 *
 * At the end one line a form and "called check: ... 0 differ". */
#include "core/whole.h"
#if WHOLE_BUILT
#include "core/hw/dc_hw.h" /* g_p4: the two registers of the store queues */
#include "core/hw/mem.h"
#include "core/natives/native_common.h"
#include "platform/host/host_env.h"

typedef struct Form {
    u32 pc;
    RecompFn fn;                /* what the look-up found */
    WholeCalled call;
    u32 end;                    /* a search inside a routine: where it ends; else 0, the return address */
    int once;                   /* it cannot run twice */
    u64 calls;
    u64 tried, answered, refused, elsewhere;
    u64 forged, fanswered;      /* of these: from a changed state */
    u32 bad;
} Form;

/* the searches that begin inside a routine (tools/recomp/whole_functions.txt "inside") */
static const u32 k_inside[][2] = {{0x8C028C6Au, 0x8C028C72u}, {0x8C029BA0u, 0x8C029BA6u}, {0x8C057C1Cu, 0x8C057C2Cu}};
/* the model draw's entries (game_native2.c) */
static const u32 k_once[] = {0x8C03700Cu, 0x8C037098u, 0x8C037108u};

static Form g_form[64];
static int g_forms, g_printed;
static u32 g_first = 8, g_every = 2048, g_plant, g_forge;
static u8 *g_was, *g_got;       /* main RAM before the call, and as the form left it */
#define MEM_BYTES (RAM_SIZE + RAM_PAD)

/* the calls seen from a return address */
#define SITES 4096u
typedef struct Site { u32 pc, ret, n, tried, refused, elsewhere; } Site;
static Site g_site[SITES + 1];
static int g_all, g_say_sites;  /* SA_CALLED_CHECK=2, SA_CALLED_SITES */
static Site *site_of(u32 pc, u32 ret) {
    u32 h = ((pc >> 1) * 0x9E3779B1u ^ (ret >> 1) * 0x85EBCA6Bu) >> 20;
    for (u32 i = 0; i < SITES; i++, h = (h + 1) & (SITES - 1)) {
        if (!g_site[h].n) { g_site[h].pc = pc; g_site[h].ret = ret; return &g_site[h]; }
        if (g_site[h].pc == pc && g_site[h].ret == ret) return &g_site[h];
    }
    g_site[SITES].n = ~0u >> 1; /* no room: never one of the first */
    return &g_site[SITES];
}

static int differ(const char *what, u32 form, u32 interp, int print) {
    if (form == interp) return 0;
    if (print) printf(" %s %08X/%08X", what, (unsigned)form, (unsigned)interp);
    return 1;
}

/* the CPU as the form left it (a) against the reference (b) */
static int cpu_cmp(const Sh4 *a, const Sh4 *b, const Sh4 *before, int print) {
    static const char *const k_ctl[8] = {"gbr", "vbr", "ssr", "spc", "sgr", "dbr", "mach", "macl"};
    int bad = 0;
    char n[16];
#define F(field) bad += differ(#field, (u32)a->field, (u32)b->field, print)
    F(pc); F(slice_left); F(sr); F(pr); F(fpscr); F(fpul); F(stop); F(sleeping); F(irq_dirty); F(code_gen);
    for (int i = 0; i < 16; i++) { snprintf(n, sizeof n, "r%d", i); bad += differ(n, a->r[i], b->r[i], print); }
    for (int i = 0; i < 8; i++) { snprintf(n, sizeof n, "bank%d", i); bad += differ(n, a->r_bank[i], b->r_bank[i], print); }
    for (int i = 0; i < 8; i++) bad += differ(k_ctl[i], (&a->gbr)[i], (&b->gbr)[i], print);
    for (int i = 0; i < 16; i++) { snprintf(n, sizeof n, "fr%d", i); bad += differ(n, a->fr[i], b->fr[i], print); }
    for (int i = 0; i < 16; i++) { snprintf(n, sizeof n, "xf%d", i); bad += differ(n, a->xf[i], b->xf[i], print); }
    F(expevt); F(intevt); F(tra);
    /* a native counts its stores as one (a block does too): only whether any was made is the detector's business */
    bad += differ("stored", a->mem_stores != before->mem_stores, b->mem_stores != before->mem_stores, print);
    F(idle_target); F(idle_valid); F(idle_passes);
    bad += differ("idle_stores", a->mem_stores - a->idle_stores != 0, b->mem_stores - b->idle_stores != 0, print);
    if (a->idle_valid && b->idle_valid)
        for (int i = 0; i < IDLE_WORDS; i++) { snprintf(n, sizeof n, "snap%d", i); bad += differ(n, a->idle_snap[i], b->idle_snap[i], print); }
#undef F
    return bad;
}

/* the store queues, and where they go (QACR0, QACR1) */
typedef struct Queues { u32 w[18]; } Queues;
static Queues queues(void) {
    Queues q;
    memcpy(q.w, g_sq, 64);
    memcpy(q.w + 16, &g_p4[0][14], 8);
    return q;
}
static void queues_back(const Queues *q) {
    memcpy(g_sq, q->w, 64);
    memcpy(&g_p4[0][14], q->w + 16, 8);
}
static int queues_cmp(const Queues *a, const Queues *b, int print) {
    int bad = 0;
    char n[16];
    for (int i = 0; i < 18; i++) { snprintf(n, sizeof n, i < 16 ? "sq%d" : "qacr%d", i & 15); bad += differ(n, a->w[i], b->w[i], print); }
    return bad;
}

static int ram_cmp(const u8 *a, const u8 *b, int print) {
    if (!memcmp(a, b, MEM_BYTES)) return 0;
    int k = 0;
    for (u32 o = 0; print && o < MEM_BYTES && k < 8; o += 4)
        if (memcmp(a + o, b + o, 4)) {
            u32 x, y;
            memcpy(&x, a + o, 4);
            memcpy(&y, b + o, 4);
            printf(" [%08X] %08X/%08X", (unsigned)(0x8C000000u + o), (unsigned)x, (unsigned)y);
            k++;
        }
    return 1;
}

/* ---- a part of the state changed (SA_CALLED_FORGE) ---- */
static u64 g_x = 0x9E3779B97F4A7C15ull;
static u32 rnd(void) { g_x ^= g_x << 13; g_x ^= g_x >> 7; g_x ^= g_x << 17; return (u32)(g_x >> 16); }
static u32 below(u32 n) { return (u32)(((u64)rnd() * n) >> 32); }
static int one_in(u32 n) { return below(n) == 0; }
static u32 number(void) {
    static const u32 k_edge[] = {0, 1, 0x00800000u, 0x007FFFFFu, 0x3F000000u, 0x3F7FFFFFu, 0x3F800000u, 0x3F800001u, 0x4F800000u,
                                 0x7F7FFFFFu, 0x7F800000u, 0x7F800001u, 0x7FC00000u, 0x7FFFFFFFu};
    const u32 sign = rnd() & 0x80000000u;
    switch (below(4)) {
    case 0: return sign | k_edge[below(sizeof k_edge / sizeof k_edge[0])];
    case 1: return rnd();
    default: return f2u((f32)((double)(s32)rnd() / 2147483648.0 * (one_in(2) ? 1.0 : 5000.0)));
    }
}
static struct { u32 o, was; } g_undo[8];        /* the words changed in main RAM */
static int g_undos, g_watched = -1;             /* and the line that is watched for the call only */
static void forge(Sh4 *a) {
    u32 *const r = a->r;
    if (one_in(2)) for (int i = 0; i < 16; i++) if (one_in(3)) a->fr[i] = number();
    if (one_in(3)) {
        const u32 i = 4 + below(4);
        switch (below(7)) {
        case 0: r[i] ^= 1u << below(8); break;
        case 1: r[i] = r[4 + below(4)] + 4 * below(32) - 64u; break;
        case 2: r[i] = r[15] - 4 * below(32); break;
        case 3: r[i] = 0x8D000000u - 4 * below(40); break;
        case 4: r[i] ^= one_in(2) ? 0x80000000u : 0x20000000u; break;
        case 5: r[i] = below(9) - 1u; break;
        default: r[i] = rnd(); break;
        }
    }
    if (one_in(4)) a->pr = 0x8C010000u | (rnd() & 0xFFFFEu);
    if (one_in(8)) r[15] += one_in(3) ? 1 + below(3) : 4 * below(64) - 128u;
    if (one_in(4)) a->slice_left = (s32)below(one_in(2) ? 60 : 900);
    if (one_in(24)) a->fpscr ^= one_in(2) ? FPSCR_PR : FPSCR_SZ;
    if (one_in(6)) {
        a->idle_valid = (int)below(2);
        a->idle_passes = below(12);
        a->idle_stores = a->mem_stores - below(3);
    }
    for (u32 n = one_in(2) ? 1 + below(6) : 0; n; n--) {
        const u32 at = (one_in(6) ? r[15] - 128u : r[4 + below(4)]) + 4 * below(20), o = at & (RAM_SIZE - 1u);
        if (!MEM_RAM(at) || (at & 3u) || g_code_line[o >> 5]) continue;
        g_undo[g_undos].o = o;
        memcpy(&g_undo[g_undos++].was, g_ram_arr + o, 4);
        const u32 v = number();
        memcpy(g_ram_arr + o, &v, 4);
    }
    if (one_in(6)) {
        const u32 at = one_in(2) ? r[15] - 1u - below(100) : r[4 + below(4)] + below(64), k = (at & (RAM_SIZE - 1u)) >> 5;
        if (MEM_RAM(at) && !g_code_line[k]) { g_code_line[k] = 1; g_watched = (int)k; }
    }
}
static void unforge(void) {
    while (g_undos) { g_undos--; memcpy(g_ram_arr + g_undo[g_undos].o, &g_undo[g_undos].was, 4); }
    if (g_watched >= 0) g_code_line[g_watched] = 0;
    g_watched = -1;
}

static void try_form(Form *w, const Sh4 *c, Site *s, int forged) {
    static Sh4 a, b;
    const s32 left = c->slice_left;
    const char *what = "refused, but wrote";
    const Queues q_was = queues();
    a = *c;
    memcpy(g_was, g_ram_arr, MEM_BYTES);
    s32 v = w->call(&a, left);
    w->tried++;
    s->tried++;
    w->forged += (u64)forged;
    w->fanswered += (u64)(forged && v >= 0);
    if (UNLIKELY(g_plant) && w->tried == 3 && v != WHOLE_LEFT) {
        if (g_plant == 1) a.r[3] ^= 4;
        if (g_plant == 2) g_ram_arr[(c->r[15] - 4u) & (RAM_SIZE - 1u)] ^= 1;
        if (g_plant == 3 && v >= 0) v--;
        if (g_plant == 4) { v = WHOLE_REFUSED; a.fr[4] ^= 1; }
        if (g_plant == 5) g_sq[3] ^= 1;
    }
    const Queues q_got = queues();
    queues_back(&q_was);
    if (v == WHOLE_LEFT) {
        w->elsewhere++;
        s->elsewhere++;
        memcpy(g_ram_arr, g_was, MEM_BYTES);
        return;
    }
    memcpy(g_got, g_ram_arr, MEM_BYTES);
    memcpy(g_ram_arr, g_was, MEM_BYTES);
    b = *c;
    if (v == WHOLE_REFUSED) {
        w->refused++;
        s->refused++;
        a.pc = c->pc;           /* (these two are a form's to use) */
        a.slice_left = left;
    } else {
        const u32 end = w->end ? w->end : c->pr;
        w->answered++;
        what = "differs from the interpreter";
        a.pc = end;
        a.slice_left = v;
        while (b.slice_left > v && !b.stop) sh4_step1_body(&b);
    }
    const Queues q_ref = queues();
    const int first = g_printed < 20, cpu = cpu_cmp(&a, &b, c, 0), ram = ram_cmp(g_got, g_ram_arr, 0), sq = queues_cmp(&q_got, &q_ref, 0);
    if (cpu | ram | sq) {
        w->bad++;
        if (first) {
            g_printed++;
            printf("called check: %08X (from %08X, call %llu%s) %s, form/reference:", (unsigned)w->pc, (unsigned)c->pr,
                   (unsigned long long)w->calls, forged ? ", changed" : "", what);
            cpu_cmp(&a, &b, c, 1);
            ram_cmp(g_got, g_ram_arr, 1);
            queues_cmp(&q_got, &q_ref, 1);
            printf("\n    before: slice %d, r4 %08X r5 %08X r6 %08X r7 %08X r15 %08X fr4 %08X fr5 %08X fr6 %08X fr7 %08X, watched line %X\n", (int)left,
                   c->r[4], c->r[5], c->r[6], c->r[7], c->r[15], c->fr[4], c->fr[5], c->fr[6], c->fr[7], (unsigned)g_watched);
        }
    }
    if (v != WHOLE_REFUSED) memcpy(g_ram_arr, g_was, MEM_BYTES);
    queues_back(&q_was);
}

static void probe(Sh4 *restrict c) {
    const u32 pc = c->pc;
    Form *w = g_form;
    while (w->pc != pc) w++;
    const u32 ret = c->pr, end = w->end ? w->end : ret;
    const s32 left = c->slice_left;
    Site *const s = site_of(pc, w->end ? 0 : ret);
    w->calls++;
    s->n++;
    if (g_all) {
        const s32 v = w->call(c, left);
        w->tried++;
        s->tried++;
        if (LIKELY(v >= 0)) {
            w->answered++;
            c->pc = end;
            c->slice_left = v;
            return;
        }
        if (v == WHOLE_LEFT) { w->elsewhere++; s->elsewhere++; return; }
        w->refused++;
        s->refused++;
        c->pc = pc;
        c->slice_left = left;
    } else if (!w->once && (s->n <= g_first || (g_every && w->calls % g_every == 0))) {
        try_form(w, c, s, 0);
        for (u32 i = 0; i < g_forge; i++) {
            static Sh4 in;
            in = *c;
            forge(&in);
            try_form(w, &in, s, 1);
            unforge();
        }
    }
    RECOMP_MUSTTAIL return w->fn(c);
}

static RecompFn probe_pick(u32 pc, RecompFn fn, WholeCalled call) {
    Form *w = g_form;
    if (fn == probe) return fn;
    while (w < g_form + g_forms && w->pc != pc) w++;
    if (w == g_form + g_forms) {
        if (g_forms == (int)(sizeof g_form / sizeof g_form[0])) return fn;
        g_forms++;
        w->pc = pc;
        for (unsigned i = 0; i < sizeof k_inside / sizeof k_inside[0]; i++)
            if (k_inside[i][0] == pc) w->end = k_inside[i][1];
        for (unsigned i = 0; i < sizeof k_once / sizeof k_once[0]; i++)
            if (k_once[i] == pc) w->once = 1;
    }
    w->fn = fn;
    w->call = call;
    return probe;
}

static void report(void) {
    u32 bad = 0, sites = 0;
    u64 tried = 0, forged = 0, fanswered = 0;
    for (u32 i = 0; i < SITES; i++) sites += g_site[i].n != 0;
    for (int i = 0; i < g_forms; i++) {
        const Form *w = &g_form[i];
        printf("called form %08X: %llu calls, %llu tried: %llu answered, %llu refused, %llu on elsewhere; %u differ%s", (unsigned)w->pc,
               (unsigned long long)w->calls, (unsigned long long)w->tried, (unsigned long long)w->answered,
               (unsigned long long)w->refused, (unsigned long long)w->elsewhere, w->bad,
               w->once && !g_all ? " (it cannot run twice: counted only)" : "");
        if (w->forged) printf("; changed states %llu, %llu answered", (unsigned long long)w->forged, (unsigned long long)w->fanswered);
        printf("\n");
        forged += w->forged;
        fanswered += w->fanswered;
        tried += w->tried;
        bad += w->bad;
    }
    for (u32 i = 0; g_say_sites && i <= SITES; i++) {
        const Site *s = &g_site[i];
        if (s->tried) printf("called from %08X: %08X, %u calls, %u tried, %u refused, %u on elsewhere\n", (unsigned)s->ret, (unsigned)s->pc, s->n,
                             s->tried, s->refused, s->elsewhere);
    }
    if (forged) printf("called check: %llu of the calls from changed states, %llu answered\n", (unsigned long long)forged, (unsigned long long)fanswered);
    printf("called check: %d forms from %u places, %llu calls tried, %u differ%s\n", g_forms, sites, (unsigned long long)tried, bad,
           g_all ? " (all calls through the forms: the state lines are the check)" : "");
    fflush(stdout);
}

__attribute__((constructor)) static void called_check_init(void) {
    const char *f = getenv("SA_CALLED_FIRST"), *e = getenv("SA_CALLED_EVERY"), *p = getenv("SA_CALLED_PLANT"), *g = getenv("SA_CALLED_FORGE");
    if (!env_on("SA_CALLED_CHECK")) return;
    g_all = atoi(getenv("SA_CALLED_CHECK")) == 2;
    g_say_sites = env_on("SA_CALLED_SITES");
    if (f) g_first = (u32)atoi(f);
    if (e) g_every = (u32)atoi(e);
    if (p) g_plant = (u32)atoi(p);
    if (g) g_forge = (u32)atoi(g);
    g_was = host_realloc(NULL, MEM_BYTES);
    g_got = host_realloc(NULL, MEM_BYTES);
    g_whole_probe = probe_pick;
    atexit(report);
}
#endif /* WHOLE_BUILT */

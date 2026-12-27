/* The fast engine's untimed runtime, F1 (fast.h; docs/design/fast-runtime.md). */
#include "core/fast/fast.h"

#if !FAST_RT
typedef int fast_unused_in_exact_3ds; /* the exact engine's 3DS builds (no longer made) had no fast runtime */
#else

#include "core/hw/dc_hw.h"
#include "core/hw/mem.h"
#include "core/recomp.h"
#include "core/idle_skip.h"
#include "core/game/fps60.h"
#include "core/game/scene.h"
#include "core/fast/lagstep.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int g_fast, g_fast_switch, g_fast_aica_line;
int g_fast_proven = 1;
#ifndef __3DS__
int g_fast_ovl_off, g_fast_yields_all;
#endif
#ifndef __3DS__
u64 g_fast_sample_lo, g_fast_sample_hi; /* host diagnosis: SA_FAST_SAMPLE=a-b (samples, trace lines) */
#endif
FastStats g_fast_stats;
u64 (*g_fast_clock_ms)(void);
#ifdef __3DS__
#define WD_TIME "wall time" /* what that clock counts */
#else
#define WD_TIME "processor time" /* host/threadtime.h */
#endif
u32 g_fast_watchdog_ms = 250;
u8 g_fast_head_filter[8192];

#ifdef SA_STAMPS
/* The stamps (where.h): the hardware test's record of one field. The host has no platform to hand a
 * record to each field and read it: a stub clock (never a state), the record then only fills and drops. */
StampField g_sfield;
#ifdef __3DS__
u32 (*g_sfield_clock)(void);
#else
static u32 st_host_clock(void) { static u32 t; return t += 7; }
u32 (*g_sfield_clock)(void) = st_host_clock;
#endif
/* One clock read per boundary: a step's end is the next step's start (the few microseconds of the loop between them
 * go to the later step), so a run and the advance after it cost two reads, not four. st_last is the last reading of the
 * field; a field starts with the platform's t0. */
static u32 st_last, st_last_t0;
static inline u32 stamp_chain(void) {
    if (st_last_t0 != g_sfield.t0) { st_last_t0 = g_sfield.t0; st_last = g_sfield.t0; }
    return st_last;
}
static inline u32 stamp_mark(void) { return st_last = stamp_now(); }
static inline u32 stamp_run_begin(void) { /* a run starts where the last step ended */
    if (!STAMP_ON()) return 0;
    u32 t = stamp_chain();
    stamp_ev_at(t, SE_RUN);
    g_sfield.n_run++;
    return t;
}
static inline int stamp_wait_code(u32 pc) {
    return pc == 0x8C051794u ? SE_FW : pc == 0x8C0517FAu ? SE_SW : pc == 0x8C641F98u ? SE_RW : SE_WO;
}
#define ST_RUN_BEGIN() stamp_run_begin()
#else
#define ST_RUN_BEGIN() 0u
#endif

/* ---- the sync table (fast_sync.def) ----------------------------------------------------------------------- */
enum { FS_NONE, FS_WAIT, FS_POLL, FS_BIOS, FS_TAKE, FS_EPOINT };
typedef struct FsEnt { u32 lo, hi; int kind; const char *name; } FsEnt;
static const FsEnt k_fs[] = {
#define FS(lo, hi, kind, name) {lo, hi, kind, name},
#include "core/fast/fast_sync.def"
#undef FS
};
#define FS_N ((int)(sizeof k_fs / sizeof k_fs[0]))

/* RAM offsets (any area-3 mirror runs the same code) */
static inline u32 ram_off(u32 a) { return a & 0x00FFFFFFu; }
static inline int is_ram(u32 a) { return (a & 0x1C000000u) == 0x0C000000u; }

/* the ranges sorted by start, for the lookup refusal; the stop points (heads) sorted by pc, for the interpreter */
typedef struct FsRange { u32 lo, hi; } FsRange;
static FsRange g_rng[FS_N];
static int g_nrng;
typedef struct FsHead { u32 off; u8 kind, pace, overlay; s16 ent; } FsHead;
#define HEAD_MAX 256
static FsHead g_head[HEAD_MAX];
static int g_nhead;
static u8 g_ent_ok[FS_N]; /* the entry's code matched at boot (static code) */
static int g_nep_heads; /* E points added to the heads (the stamps, the lag step: fast_epoints_on): not stops */

static void head_add(u32 pc, int kind, int ent) {
    if (g_nhead >= HEAD_MAX) return;
    FsHead *h = &g_head[g_nhead++];
    h->off = ram_off(pc);
    h->kind = (u8)kind;
    h->ent = (s16)ent;
    /* the waits that pace a game frame: a field that ends there is a normal field end */
    h->pace = (u8)(kind == FS_WAIT && (pc == 0x8C051794u || pc == 0x8C0517FAu || pc == 0x8C641F98u));
    h->overlay = (u8)(pc >= 0x8C900000u);
    u32 b = (h->off >> 1) & 0xFFFFu;
    g_fast_head_filter[b >> 3] |= (u8)(1u << (b & 7));
}

static int head_cmp(const void *a, const void *b) {
    u32 x = ((const FsHead *)a)->off, y = ((const FsHead *)b)->off;
    return x < y ? -1 : x > y;
}
static int rng_cmp(const void *a, const void *b) {
    u32 x = ((const FsRange *)a)->lo, y = ((const FsRange *)b)->lo;
    return x < y ? -1 : x > y;
}

static const FsHead *head_find(u32 pc) {
    if (!is_ram(pc)) return NULL;
    u32 o = ram_off(pc);
    int lo = 0, hi = g_nhead;
    while (lo < hi) {
        int m = (lo + hi) >> 1;
        if (g_head[m].off < o) lo = m + 1;
        else hi = m;
    }
    return lo < g_nhead && g_head[lo].off == o ? &g_head[lo] : NULL;
}

static int ovl_guarded(u32 a, u32 b);

int fast_sync_touch(u32 pc, u32 bytes) {
    if (!is_ram(pc) || !g_nrng) return 0;
    u32 a = ram_off(pc), b = a + (bytes ? bytes : 2) - 1;
    if (ovl_guarded(a, b)) return 1;
    /* the first range ending at or after a */
    int lo = 0, hi = g_nrng;
    while (lo < hi) {
        int m = (lo + hi) >> 1;
        if (g_rng[m].hi < a) lo = m + 1;
        else hi = m;
    }
    for (int i = lo; i < g_nrng && g_rng[i].lo <= b; i++)
        if (g_rng[i].hi >= a) return 1;
    return 0;
}

/* the card-wait shape `jsr @rX ; mov.l @rY,r4 ; cmp/eq #-1,r0 ; bt H` at a (U1, the untimed mode) */
static int card_shape(u32 a) {
    u16 w[4];
    memcpy(w, g_ram + (a & (RAM_SIZE - 1)), 8);
    return (w[0] & 0xF0FFu) == 0x400Bu && (w[1] & 0xFF0Fu) == 0x6402u && w[2] == 0x88FFu && w[3] == 0x89FBu;
}

/* what the static entries' first words must be (PAL v1.003; a mod that moved them loses that stop, logged) */
static int entry_matches(const FsEnt *e) {
    if (e->lo >= 0x8C900000u) return 1; /* overlay code: checked when the CPU gets there */
    if (!strcmp(e->name, "card wait")) return card_shape(e->lo) && e->hi == e->lo + 6;
    static const struct { u32 pc; u16 w; } k[] = {
        {0x8C051790u, 0x4F22u}, {0x8C051794u, 0x6242u}, {0x8C051798u, 0x89FCu}, {0x8C0517F6u, 0x4F22u},
        {0x8C0517FAu, 0x6252u}, {0x8C0517FEu, 0x89FCu}, {0x8C641F98u, 0xD300u}, {0x8C650F46u, 0xBFB7u},
        {0x8C650F4Cu, 0x8BFBu},
    };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        if (k[i].pc < e->lo || k[i].pc > e->hi) continue;
        u16 w;
        memcpy(&w, g_ram + (k[i].pc & (RAM_SIZE - 1)), 2);
        if (k[i].pc == 0x8C641F98u ? (w & 0xFF00u) != k[i].w : w != k[i].w) return 0;
    }
    return 1;
}

/* The overlay stops: overlay code is a stop only while its first 16 bytes are the ones listed here (FNV-1a; the code
 * is not kept here). Other bytes there (the title screen's data, a stage overlay): no stop.
 *   MOVIE.BIN's two entries (FS_POLL, FS_TAKE of fast_sync.def), read from RAM at movie fields of movie1 (3000: the
 *   Sonic Team logo, 6900: the intro) and play3b (400), the same in all three (the server's register pushes; the
 *   thread loop). Every overlay entry of fast_sync.def must be listed here.
 *   The Chao garden module's two memory-card waits (the garden's save: its Quit, at 0x0C90xxxx), `H: jsr @r13 (the
 *   backup library's status call 0x8C603324) ; ... ; tst r4,r4 ; bt done ; bsr (error check) ; tst r0,r0 ; bf H`,
 *   read from RAM in gardens 39, 40 and 41 (the same bytes in all three). Not of 1ST_READ's `cmp/eq #-1` shape, so
 *   the boot scan cannot see them. FS_WAIT stop heads (table_build) and guarded ranges (ovl_guarded), not FS lines:
 *   the installed fast set has blocks of another overlay over these addresses, which a plain range would refuse
 *   whatever is loaded there (docs/design/fast-runtime.md "Overlay card waits"); the lines come with the next
 *   regeneration of the set. Without them each field of the garden's save cost a yield, 6.67 M instructions without
 *   a wait (a garden's Quit took 85-90 s of still screen on the console for its 383 fields). The proven waits (below)
 *   take such loops without any list (the garden's entry save has two more); with these two heads off (host
 *   SA_FAST_OVL_OFF=1) they take the Quit's save too, with the same game. The heads stay: the console has run them. */
enum { OV_MOVIE, OV_CHAO };
static const struct { u32 off, fnv; u8 who; } k_ovl_sig[] = {
    {0x00ECF91Cu, 0x07D9BBC1u, OV_MOVIE},
    {0x00ECF9FAu, 0x4474DD2Eu, OV_MOVIE},
    {0x00901FC4u, 0xA6ADBC76u, OV_CHAO},
    {0x00902004u, 0x07F99E36u, OV_CHAO},
};
#define OVL_N (sizeof k_ovl_sig / sizeof k_ovl_sig[0])
static const char *const k_ovl_name[] = {"MOVIE.BIN's bytes", "the Chao garden's card wait"};
/* the index of off's signature, or -1 */
static int ovl_index(u32 off) {
    for (int i = 0; i < (int)OVL_N; i++)
        if (k_ovl_sig[i].off == off) return i;
    return -1;
}
static int ovl_bytes(int i) {
    u32 h = 0x811C9DC5u, off = k_ovl_sig[i].off;
    for (u32 j = 0; j < 16; j++) h = (h ^ g_ram[off + j]) * 0x01000193u;
    return h == k_ovl_sig[i].fnv;
}
static int movie_bytes(u32 off) {
    int i = ovl_index(off);
    return i >= 0 && k_ovl_sig[i].who == OV_MOVIE && ovl_bytes(i);
}
/* The Chao loops' guarded ranges: the 16 signed bytes (8 instructions, the head to the `bf` back), a sync range
 * only while those bytes are there. The installed fast set has blocks with the loops' bytes (0x0C902004 +4, ...),
 * which would run them compiled: the interpreter's head would never see a pass. So, while the Chao bytes are in RAM,
 * recomp.c refuses every block that touches them, as it does for fast_sync.def's ranges, and the loops run in the
 * interpreter. Another overlay's blocks there are not refused (their bytes are other bytes). After fast_init only. */
#define OVL_GUARD_LO 0x00901FC4u
#define OVL_GUARD_HI 0x00902013u
static int g_ovl_guard_on;
static int ovl_guarded(u32 a, u32 b) {
    if (!g_ovl_guard_on || b < OVL_GUARD_LO || a > OVL_GUARD_HI) return 0;
    for (int i = 0; i < (int)OVL_N; i++)
        if (k_ovl_sig[i].who == OV_CHAO && b >= k_ovl_sig[i].off && a <= k_ovl_sig[i].off + 15 && ovl_bytes(i))
            return 1;
    return 0;
}
int fast_sync_guarded(u32 pc) {
    if (!is_ram(pc)) return 0;
    u32 a = ram_off(pc);
    return ovl_guarded(a, a + 1);
}
static int overlay_matches(u32 off) {
    int i = ovl_index(off);
    if (i >= 0 && ovl_bytes(i)) return 1;
    static u8 logged[OVL_N];
    if (i >= 0 && !logged[i]++)
        dc_log("fast: overlay sync entry %08X: not %s there: no stop (logged once)\n",
               (unsigned)(0x8C000000u | off), k_ovl_name[k_ovl_sig[i].who]);
    return 0;
}

/* idle_skip.c's probe (proven waits, below): 1 if pc is a stop point that fast_sync_hit could act on (an overlay head
 * whose bytes are not in RAM never is) */
int fast_probe_head(u32 pc) {
    const FsHead *h = head_find(pc);
    if (!h) return 0;
    if (h->overlay) {
        int i = ovl_index(h->off);
        if (i < 0 || !ovl_bytes(i)) return 0;
    }
    return 1;
}

static void table_build(void) {
    g_nrng = 0;
    g_nhead = 0;
    g_nep_heads = 0;
    memset(g_fast_head_filter, 0, sizeof g_fast_head_filter);
    int bad = 0;
    for (int i = 0; i < FS_N; i++) {
        const FsEnt *e = &k_fs[i];
        g_ent_ok[i] = (u8)entry_matches(e);
        if (!g_ent_ok[i]) {
            bad++;
            dc_log("fast: sync %08X-%08X %s: the code there is not the European release's: no stop there\n", e->lo, e->hi, e->name);
            continue;
        }
        g_rng[g_nrng].lo = ram_off(e->lo);
        g_rng[g_nrng].hi = ram_off(e->hi);
        g_nrng++;
        switch (e->kind) {
        case FS_WAIT: case FS_POLL: case FS_TAKE: head_add(e->lo, e->kind, i); break;
        case FS_BIOS: for (u32 a = e->lo; a <= e->hi; a += 2) head_add(a, FS_BIOS, i); break;
        default: /* FS_EPOINT: refused for blocks, no stop */
#ifdef SA_STAMPS
            /* the stamps see the arrival (fast_sync_hit returns at once: no stop, no interrupt taken there) */
            if (e->kind == FS_EPOINT && (e->lo == 0x8C051790u || e->lo == 0x8C0517F6u)) {
                head_add(e->lo, FS_EPOINT, i);
                g_nep_heads++;
            }
#endif
            break;
        }
    }
    /* the Chao garden's card waits (k_ovl_sig): stop heads only, no range (no block is refused for them) */
    int ovl_waits = 0;
    for (int i = 0; i < (int)OVL_N; i++)
        if (k_ovl_sig[i].who == OV_CHAO && !g_fast_ovl_off) {
            head_add(0x8C000000u | k_ovl_sig[i].off, FS_WAIT, -1);
            ovl_waits++;
        }
    g_ovl_guard_on = !g_fast_ovl_off;
    dc_log("fast: overlay card waits: %d stop heads and guarded ranges (the Chao garden's save), byte-checked\n",
           ovl_waits);
    qsort(g_head, (size_t)g_nhead, sizeof g_head[0], head_cmp);
    qsort(g_rng, (size_t)g_nrng, sizeof g_rng[0], rng_cmp);
    /* card waits of the same shape that the table does not list (a mod, another version): logged for review */
    int extra = 0;
    for (u32 a = 0x8C010000u; a + 8 <= 0x8C1121D4u; a += 2) {
        if (!card_shape(a)) continue;
        const FsHead *h = head_find(a);
        if (!h || h->kind != FS_WAIT) {
            if (extra++ < 8) dc_log("fast: a card wait at %08X is not in the sync table (fast_sync.def): no stop there\n", a);
        }
    }
    dc_log("fast: sync table: %d entries (%d not matching), %d ranges, %d stop points, %d unlisted card waits\n", FS_N,
           bad, g_nrng, g_nhead - g_nep_heads, extra);
}

static const FsHead *g_stop_head; /* the head of the last sync stop (fast_epoints_on keeps it on its entry) */

/* The lag step (lagstep.h) and the platform's hook (g_fast_step_hook): the frame and step waits' E points become heads too
 * (fast_sync_hit returns at once there: no stop, no interrupt taken), when one of them is in effect only, so that a run
 * without them has the other heads and their filter exactly. After fast_init, between two fields (the play app arms the step when the player turns it on). */
void fast_epoints_on(void) {
    int added = 0;
    for (int i = 0; i < FS_N; i++) {
        const FsEnt *e = &k_fs[i];
        if (e->kind != FS_EPOINT || !g_ent_ok[i] || (e->lo != 0x8C051790u && e->lo != 0x8C0517F6u)) continue;
        if (head_find(e->lo)) continue; /* already a head (the stamps) */
        head_add(e->lo, FS_EPOINT, i);
        g_nep_heads++;
        added++;
    }
    if (!added) return;
    u32 stop_off = g_stop_head ? g_stop_head->off : 0;
    qsort(g_head, (size_t)g_nhead, sizeof g_head[0], head_cmp);
    if (g_stop_head) /* the CPU may be parked at a stop across fields: the same head, moved by the sort */
        for (int i = 0; i < g_nhead; i++)
            if (g_head[i].off == stop_off) { g_stop_head = &g_head[i]; break; }
}

/* ---- the runtime's state -------------------------------------------------------------------------------- */
enum { ST_RUN, ST_WAIT, ST_PARK };
enum { WK_IRQ, WK_EVENT, WK_LINE };
enum { FW_NONE, FW_ACCEPT, FW_WAIT, FW_POLL, FW_LINE, FW_PARK };
static int g_st = ST_RUN, g_wk, g_field_open, g_why, g_taking;
static u32 g_last_sync = ~0u; /* the last sync point the CPU came to (reset by interrupts and by time) */
static u32 g_skip_pc = ~0u;   /* resume here without stopping once */
static u32 g_stop_pc;         /* where the last sync stop was */
static u32 g_park_pc = ~0u, g_park_lines; /* a yield: the CPU parked here, this many lines still to pass */
static u64 g_run_ins;         /* instructions since time last passed (the yield budget) */
/* proven waits (below): armed by a yield that is a proven wait, until a probe fails or the game's frames go on (a
 * pace wait); the next probe at g_run_ins >= g_pw_next (PW_STEP after time last passed) */
static int g_pw_armed;
static u64 g_pw_next;
#define PW_STEP ((u64)dc_fast_field_cycles() / 64u)
static u32 g_aica_acc;        /* SA_FAST_AICA=line: instructions not yet posted to the sound side */
static u32 g_logs, g_logs_gp; /* log lines written (gameplay lines have their own budget) */
static u64 g_field_t0;
static int g_wd_logged;
/* the last field end: why and where */
static const char *g_end_kind = "none";
static u32 g_end_pc;

const char *fast_field_end_kind(u32 *pc) {
    if (pc) *pc = g_end_pc;
    return g_end_kind;
}

/* ---- the movie clock --------------------------------------------------------------------------------------
 * While a movie plays (Kamui's vsync callback lies in MOVIE.BIN and MOVIE.BIN's bytes are at its two sync entries,
 * latched at each field's start), time also passes with the CPU's instructions, as in the exact engine: the CPU runs
 * at most to the next event line (dc_fast_event_lines), then those lines pass in one dc_fast_advance and what they
 * raised is taken there, as at an exact slice end. The waits still let time pass to the next event (the server's
 * idle passes cost nothing), and any time that passes takes its lines off the account (a wait's jump covers the
 * instructions run before it). The movie decoder is CPU-bound: without this its pictures decode in zero emulated
 * time, a whole picture (5-9 M instructions) in one field, and the console's field times follow each picture's cost
 * (docs/design/fast-runtime.md "Movies"). Off (g_fast_movie_clock = 0, host SA_FAST_MOVIE=off): diagnosis only. */
int g_fast_movie_clock = 1;
static int g_mv;      /* this field runs on the movie clock */
static u32 g_mv_acc;  /* instructions run on the movie clock that have not passed as time yet */
static int movie_bytes(u32 off);
static int movie_playing(void) {
    u32 vcb;
    memcpy(&vcb, g_ram + (0x8C8A2EFCu & (RAM_SIZE - 1)), 4); /* SA_V_VSYNC_CB */
    return vcb >= 0x8CEB0000u && vcb < 0x8CEE0000u && movie_bytes(0x00ECF91Cu) && movie_bytes(0x00ECF9FAu);
}
/* at a field's start (and a switch inside a field): on or off for the whole field */
static void movie_latch(void) {
    int on = g_fast_movie_clock && movie_playing();
    if (on != g_mv) g_mv_acc = 0;
    g_mv = on;
    if (on) g_fast_stats.movie_fields++;
}

#ifndef __3DS__
static int trace_on(void) {
    return g_fast_sample_hi && dc_stats()->frames >= g_fast_sample_lo && dc_stats()->frames <= g_fast_sample_hi;
}
#define FTRACE(...) do { if (trace_on()) dc_log(__VA_ARGS__); } while (0)
#else
#define FTRACE(...) ((void)0)
#endif
static inline int acceptable(const Sh4 *c) {
    if (c->sr & SR_BL) return 0;
    u32 evt;
    return intc_pending(&evt) > (int)((c->sr & SR_IMASK) >> 4);
}

/* an interrupt is taken now: whatever the CPU was waiting for may have changed */
static inline int take(Sh4 *c) {
    g_taking = 1;
    int r = sh4_take_interrupt(c);
    g_taking = 0;
    if (r) {
        g_last_sync = ~0u;
        g_fast_stats.takes_runtime++;
        /* A handler the runtime starts never begins with the yield budget spent. Taken at a yield's park before
         * any time passed (a completion left pending by the stretch), it would run one instruction, yield inside
         * the handler and hold every other interrupt there for a field (the next vsync late). With a fresh budget
         * it runs to its rte, which stops at the park as usual. */
        if (g_run_ins >= (u64)FAST_YIELD_FIELDS * dc_fast_field_cycles()) g_run_ins = 0;
        FTRACE("ftrace: field %u line %u: taken %03X at %08X (istnrm %08X queued %08X)\n", (unsigned)dc_stats()->frames,
               (unsigned)dc_fast_line(), c->intevt, c->spc, dc_fast_istnrm(), dc_fast_holly_queued());
    }
    return r;
}

static inline void stop(Sh4 *c, int why, u32 pc, const FsHead *h) {
    g_why = why;
    g_stop_pc = pc;
    g_stop_head = h;
    sh4_stop(c);
}

void (*g_fast_step_hook)(void);

int fast_sync_hit(Sh4 *c, u32 pc) {
    const FsHead *h = head_find(pc);
    if (!h) return 0;
    if (h->kind == FS_EPOINT) { /* an E point (the stamps, the lag step, the platform's hook): noted, never a stop */
#ifdef SA_STAMPS
        if (STAMP_ON()) {
            if (g_sfield.n_ev < SE_EV_MAX) stamp_ev_at(stamp_now(), pc == 0x8C051790u ? SE_EP_FRAME : SE_EP_STEP);
            else g_sfield.n_drop++; /* (no clock read for an event that would be dropped) */
        }
#endif
        if (g_lag_on) lagstep_epoint(c, pc);
        if (g_fast_step_hook && pc == 0x8C0517F6u) g_fast_step_hook();
        return 0;
    }
    if (pc == g_skip_pc) { g_skip_pc = ~0u; return 0; }
    if (h->overlay && !overlay_matches(h->off)) return 0;
    if (acceptable(c)) { stop(c, FW_ACCEPT, pc, h); return 1; }
    switch (h->kind) {
    case FS_WAIT:
        if (g_last_sync == pc) { stop(c, FW_WAIT, pc, h); return 1; }
        g_last_sync = pc;
#ifdef SA_STAMPS
        if (STAMP_ON()) { /* a spin pass: the loop runs once more before the stop */
            int sc = stamp_wait_code(pc);
            if (sc == SE_FW) g_sfield.pass_f++;
            else if (sc == SE_SW) g_sfield.pass_s++;
            else if (sc == SE_RW) g_sfield.pass_k++;
            else g_sfield.pass_o++;
        }
#endif
        return 0;
    case FS_POLL:
        if (g_last_sync == pc) { stop(c, FW_POLL, pc, h); return 1; }
        g_last_sync = pc;
        return 0;
    case FS_BIOS:
        if (g_last_sync == pc) { stop(c, FW_LINE, pc, h); return 1; }
        g_last_sync = pc;
        return 0;
    default: return 0; /* FS_TAKE: only the pending interrupts above */
    }
}

/* sh4_check_interrupts in fast mode. The runtime's own acceptances come through take(); every other call is an
 * engine's check after something set c->irq_dirty: only an unmask point (g_sr_unmasked: an SR write cleared BL or
 * lowered IMASK) takes what is pending, as the hardware does for an interrupt that was pending while masked.
 * Back at the park point of a yield (the handler's rte returned there) the CPU stops: the runtime lets the rest
 * of the yield's time pass (no extra stop when an rte returns: the waits are covered by the unmask
 * point itself, which takes what is pending before the loop re-tests). */
int fast_check_interrupts(Sh4 *c) {
    int unm = g_sr_unmasked;
    g_sr_unmasked = 0;
    if (g_taking) return sh4_take_interrupt(c);
    if (!unm) return 0;
    if (g_park_pc != ~0u && c->pc == g_park_pc) {
        stop(c, FW_PARK, c->pc, NULL);
        return 0;
    }
    int r = sh4_take_interrupt(c);
    if (r) {
        g_last_sync = ~0u;
        g_fast_stats.takes_unmask++;
        FTRACE("ftrace: field %u line %u: taken %03X at an unmask, %08X (istnrm %08X queued %08X)\n",
               (unsigned)dc_stats()->frames, (unsigned)dc_fast_line(), c->intevt, c->spc, dc_fast_istnrm(),
               dc_fast_holly_queued());
    }
    return r;
}

/* ---- logs ---------------------------------------------------------------------------------------------- */
/* the scene classifier (scene.h), stepped once per field end (its results latch wants one step per boundary) */
static SceneCtx g_sc;
static SceneInfo g_si;
static int g_sc_init;
static void scene_step(void) {
    if (!g_sc_init) { scene_ctx_init(&g_sc); g_sc_init = 1; }
    scene_read(&g_sc, &g_si);
}
static int scene_gameplay(char *name, int n) {
    if (!g_sc_init) scene_step();
    if (name) scene_name(&g_si, name, n);
    return g_si.cat == SC_GAMEPLAY;
}

/* ---- one field ------------------------------------------------------------------------------------------- */
/* time passes; returns 1 when the field ended (the caller returns to the platform) */
static int advance(u32 max_lines, u32 *passed) {
    u32 n = 0;
    FTRACE("ftrace: field %u line %u: time passes (state %d kind %d, pc %08X, %llu instructions since the last)\n",
           (unsigned)dc_stats()->frames, (unsigned)dc_fast_line(), g_st, g_wk, g_cpu.pc, (unsigned long long)g_run_ins);
#ifdef SA_STAMPS
    u32 st_a0 = STAMP_ON() ? stamp_chain() : 0;
#endif
    int end = dc_fast_advance(max_lines, &n);
#ifdef SA_STAMPS
    if (STAMP_ON()) { g_sfield.adv_t += stamp_mark() - st_a0; g_sfield.n_adv++; }
#endif
    if (passed) *passed = n;
    g_fast_stats.advances++;
    g_fast_stats.lines += n;
    g_last_sync = ~0u;
    g_run_ins = 0;
    g_pw_next = PW_STEP;
    if (g_mv) { /* the movie clock: these lines cover that many lines of instructions already run */
        u32 t = n * (dc_fast_field_cycles() / dc_fast_lines());
        g_mv_acc = g_mv_acc > t ? g_mv_acc - t : 0;
    }
    return end;
}

static void field_ended(Sh4 *c) {
#ifdef SA_STAMPS
    u32 st_f0 = STAMP_ON() ? stamp_chain() : 0;
#endif
    g_field_open = 0;
    g_fast_stats.fields++;
    /* where the CPU is parked: a normal end is at the frame, step or render wait */
    int normal = 0;
    if (g_st == ST_WAIT && g_wk == WK_IRQ && g_stop_head && g_stop_head->pace) {
        normal = 1;
        g_end_kind = "pace wait";
        g_pw_armed = 0;
    }
    else if (g_st == ST_WAIT && g_wk == WK_IRQ && g_stop_head) g_end_kind = "wait";
    else if (g_st == ST_WAIT && g_wk == WK_IRQ) g_end_kind = c->sleeping ? "sleep" : "wait";
    else if (g_st == ST_WAIT && g_wk == WK_EVENT) g_end_kind = "poll";
    else if (g_st == ST_WAIT && g_wk == WK_LINE) g_end_kind = g_stop_head ? "bios" : "idle";
    else if (g_st == ST_PARK) g_end_kind = "yield";
    else g_end_kind = g_mv ? "movie clock" : "run";
    g_end_pc = c->pc;
    scene_step();
    if (!normal) {
        g_fast_stats.nonwait_ends++;
        char nm[96];
        if (scene_gameplay(nm, sizeof nm)) {
            g_fast_stats.nonwait_gameplay++;
            if (g_logs_gp++ < 200)
                dc_log("fast: field %u ends outside the frame/step/render waits in gameplay (%s): %s at %08X pr %08X\n",
                       (unsigned)dc_stats()->frames, nm, g_end_kind, c->pc, c->pr);
        }
    }
    if (g_fast_clock_ms) {
        u64 t = g_fast_clock_ms();
        /* the wall clock can step back a little (the 3DS's osGetTime is corrected now and then), so t can be earlier
         * than the field's stamp: the difference counts only when positive (unsigned, it once printed 4294967251 ms) */
        if (g_field_t0 && t > g_field_t0 && t - g_field_t0 > g_fast_watchdog_ms && !g_wd_logged) {
            g_fast_stats.watchdog++;
            if (g_logs++ < 200)
                dc_log("fast: watchdog: field %u took %u ms of " WD_TIME " (pc %08X pr %08X)\n", (unsigned)dc_stats()->frames,
                       (unsigned)(t - g_field_t0), c->pc, c->pr);
        }
        g_field_t0 = 0;
        g_wd_logged = 0;
    }
#ifdef SA_STAMPS
    if (STAMP_ON()) g_sfield.fix_t += stamp_mark() - st_f0;
#endif
}

static void watchdog_check(Sh4 *c) {
    if (!g_fast_clock_ms || g_wd_logged) return;
    u64 t = g_fast_clock_ms();
    if (!g_field_t0) { g_field_t0 = t; return; }
    if (t > g_field_t0 && t - g_field_t0 > g_fast_watchdog_ms) { /* (not wrapped: field_ended) */
        g_wd_logged = 1;
        g_fast_stats.watchdog++;
        if (g_logs++ < 200)
            dc_log("fast: watchdog: field %u has run %u ms of " WD_TIME ": pc %08X pr %08X (logged only)\n",
                   (unsigned)dc_stats()->frames, (unsigned)(t - g_field_t0), c->pc, c->pr);
    }
}

/* ---- proven waits (docs/design/fast-runtime.md "Waits the table does not list") -------------------------------
 * A yield parks the CPU after FAST_YIELD_FIELDS fields of instructions with no time passing. When the CPU is in a
 * wait the sync table does not list (a memory-card wait in an overlay, any polling loop), every field of the wait
 * then costs those instructions: about 0.23 s of still screen a field on the console (the Chao garden's saves).
 * The rule. At a yield the runtime asks idle_skip.c's observing interpreter whether the CPU is in a pass that
 * changes nothing (idle_probe_pass: back where it started in the same registers, every stored byte back at its old
 * value, nothing read outside main RAM but stopped timers, no interrupt, HLE call, trap or stop point; the probe is
 * rolled back, so asking changes nothing). Proven: the yield is a wait, and the runtime arms. While armed, the
 * runtime asks again PW_STEP instructions after time last passed; proven again, it parks there at once: with no
 * time passing in fast mode, every further pass would be the same until time passes or an interrupt is taken, so
 * the rest of the budget could only repeat it. The park is the yield's (one field of time), at the same emulated
 * time (instructions take none): the wait sees the world at the same moments as before, field by field, and ends
 * at the same field. Only where in its identical passes the CPU stands while time passes differs (an interrupt
 * taken during the park returns there), and the instruction count. Not proven at a yield: nothing changes (no
 * probe point, no slice cut). Not proven while armed: disarmed, today's budget from there. A pace wait (the game's
 * frames go on) disarms too. Never on the movie clock (time passes with instructions there) nor with the host's
 * SA_FAST_AICA=line. */
static u32 g_pw_logged_field = ~0u, g_pw_stretch;
static u64 g_pw_fail[IS_PROBE_HEAD + 2];

static int pw_allowed(void) { return g_fast_proven && !g_mv && !g_fast_aica_line; }

/* one probe (rolled back): 1 = proven */
static int pw_probe(Sh4 *c) {
    g_fast_stats.probes++;
    int r = idle_probe_pass(c);
    FTRACE("ftrace: field %u line %u: probe at %08X pr %08X (%llu instructions, armed %d): %d\n",
           (unsigned)dc_stats()->frames, (unsigned)dc_fast_line(), c->pc, c->pr, (unsigned long long)g_run_ins,
           g_pw_armed, r);
    if (r == 1) return 1;
    r = -r - 1;
    g_pw_fail[r >= 0 && r <= IS_PROBE_HEAD ? r : IS_PROBE_HEAD + 1]++;
    return 0;
}

static int pw_due(const Sh4 *c) {
    return g_pw_armed && pw_allowed() && g_park_pc == ~0u && g_run_ins >= g_pw_next && !acceptable(c) &&
           !c->irq_dirty && !c->sleeping;
}

static void proven_park(Sh4 *c) {
    g_fast_stats.proven_parks++;
    u32 fl = (u32)dc_stats()->frames;
    /* one line per stretch of proven parks (a wait of N fields parks N times) */
    int cont = g_pw_logged_field != ~0u && fl >= g_pw_logged_field && fl <= g_pw_logged_field + 4;
    if (!cont) g_pw_stretch = 0;
    g_pw_logged_field = fl;
    if (!g_pw_stretch++ && g_logs++ < 200) {
        char nm[96];
        scene_gameplay(nm, sizeof nm);
        dc_log("fast: a proven wait at %08X pr %08X (field %u, %s): it parks there, a field passes each time\n", c->pc,
               c->pr, fl, nm);
    }
    g_park_pc = c->pc;
    g_park_lines = dc_fast_lines(); /* as a yield: one field */
    g_st = ST_PARK;
}

static void yield_here(Sh4 *c) {
    g_fast_stats.yields++;
    char nm[96];
    int gp = scene_gameplay(nm, sizeof nm);
    if (gp) g_fast_stats.yields_gameplay++;
    /* one line per stretch of yields (a movie decodes for whole fields: a yield every field) */
    static u64 last_field = ~0ull, stretch0;
    static int stretch_logged;
    u64 fl = dc_stats()->frames;
    int cont = fl >= last_field && fl <= last_field + 4;
    last_field = fl;
    if (!cont) { stretch0 = fl; stretch_logged = 0; }
    if (g_fast_yields_all || (gp ? g_logs_gp++ < 200 : !cont && g_logs++ < 200))
        dc_log("fast: %syield at %08X pr %08X: %llu instructions without a wait, one field passes there (field %u, %s)\n",
               gp ? "YIELD IN GAMEPLAY: " : "", c->pc, c->pr, (unsigned long long)g_run_ins, (unsigned)dc_stats()->frames,
               nm);
    /* a stretch of yields that goes on (outside a movie): a wait the sync table does not know runs a field per yield,
     * a still screen on the console (as the Chao garden's save once was); one line per stretch, for the first log */
    if (cont && !g_mv && !stretch_logged && fl - stretch0 >= 60 && g_logs++ < 200) {
        stretch_logged = 1;
        dc_log("fast: yields for %u fields in a row, now at %08X pr %08X (field %u, %s): an unlisted wait?\n",
               (unsigned)(fl - stretch0), c->pc, c->pr, (unsigned)fl, nm);
    }
    g_park_pc = c->pc;
    g_park_lines = dc_fast_lines(); /* one field: never two vsyncs without the CPU running in between */
    g_st = ST_PARK;
    /* a yield that is a wait arms the proven waits (above) */
    g_pw_armed = pw_allowed() && !c->irq_dirty && !c->sleeping && pw_probe(c);
}

#ifndef __3DS__
#define SMP_N 64
static u32 g_smp_pc[SMP_N], g_smp_pr[SMP_N], g_smp_n[SMP_N];
static void fast_sample(Sh4 *c) {
    int i;
    for (i = 0; i < SMP_N && g_smp_n[i]; i++)
        if (g_smp_pc[i] == c->pc) { g_smp_n[i]++; return; }
    if (i < SMP_N) { g_smp_pc[i] = c->pc; g_smp_pr[i] = c->pr; g_smp_n[i] = 1; }
}
void fast_sample_report(void) {
    for (int r = 0; r < 20; r++) {
        int b = -1;
        for (int i = 0; i < SMP_N; i++) if (g_smp_n[i] && (b < 0 || g_smp_n[i] > g_smp_n[b])) b = i;
        if (b < 0) break;
        dc_log("fast: sample %08X (pr %08X): %u slices of 10,000\n", g_smp_pc[b], g_smp_pr[b], g_smp_n[b]);
        g_smp_n[b] = 0;
    }
}
#endif

void dc_run_field_fast(void) {
    Sh4 *c = &g_cpu;
    if (!g_field_open) {
#ifdef SA_STAMPS
        u32 st_b0 = STAMP_ON() ? stamp_chain() : 0;
#endif
        dc_fast_field_begin();
        g_field_open = 1;
        movie_latch();
#ifdef RECOMP_LINKS_ON
        recomp_links_field(); /* (the host's SA_LINKS_KILL test) */
#endif
#ifdef SA_STAMPS
        if (STAMP_ON()) g_sfield.fix_t += stamp_mark() - st_b0;
#endif
    }
    if (g_fast_clock_ms && !g_field_t0) g_field_t0 = g_fast_clock_ms();
    for (;;) {
        if (g_st == ST_RUN) {
            if (c->sleeping) { g_st = ST_WAIT; g_wk = WK_IRQ; g_stop_head = NULL; g_fast_stats.stops_sleep++; continue; }
            u32 yb = FAST_YIELD_FIELDS * dc_fast_field_cycles();
            s32 budget = g_run_ins < yb ? (s32)(yb - g_run_ins) : 1;
            if (g_fast_aica_line) {
                u32 cpl = dc_fast_field_cycles() / dc_fast_lines();
                s32 left = (s32)(cpl - g_aica_acc);
                if (left < budget) budget = left > 0 ? left : 1;
            }
            u32 mv_lines = 0, mv_cpl = 0;
            if (g_mv) { /* the movie clock: at most to the next event line */
                mv_lines = dc_fast_event_lines();
                mv_cpl = dc_fast_field_cycles() / dc_fast_lines();
                s32 left = (s32)(mv_lines * mv_cpl) - (s32)g_mv_acc;
                if (left < budget) budget = left > 0 ? left : 1;
            }
#ifndef __3DS__
            /* host diagnosis (SA_FAST_SAMPLE): slices of 10,000 instructions in the chosen fields, a PC sample at
             * each slice end (a slice end changes nothing in fast mode: no interrupt is taken there) */
            int sample = g_fast_sample_hi && dc_stats()->frames >= g_fast_sample_lo && dc_stats()->frames <= g_fast_sample_hi;
            if (sample && budget > 10000) budget = 10000;
#endif
            /* proven waits (armed): the probe is due now (it runs nothing), or this run ends where it is due */
            if (pw_due(c)) {
                if (pw_probe(c)) { proven_park(c); continue; }
                g_pw_armed = 0; /* not (or no longer) a wait: today's budget from here */
            }
            if (g_pw_armed && g_pw_next > g_run_ins && (u64)budget > g_pw_next - g_run_ins)
                budget = (s32)(g_pw_next - g_run_ins);
            u64 i0 = c->cycles;
            g_why = FW_NONE;
            u32 st_r0 = ST_RUN_BEGIN();
            (void)st_r0;
            sh4_run(c, budget);
#ifdef SA_STAMPS
            if (STAMP_ON()) { /* why the run ended: the stop's kind (and for a wait, which one) */
                int sc = SE_OTHER;
                if (c->stop) {
                    switch (g_why) {
                    case FW_WAIT: sc = stamp_wait_code(g_stop_pc); break;
                    case FW_ACCEPT: sc = SE_ACC; break;
                    case FW_POLL: sc = SE_POLL; break;
                    case FW_LINE: sc = SE_BIOS; break;
                    case FW_PARK: sc = SE_PARK; break;
                    default: if (c->idle_valid && c->pc == c->idle_target) sc = SE_IDLE; break;
                    }
                } else if (g_run_ins + (c->cycles - i0) >= yb) sc = SE_YIELD;
                u32 st_r1 = stamp_mark();
                g_sfield.run_t += st_r1 - st_r0;
                stamp_ev_n(st_r1, sc, (u32)(c->cycles - i0));
            }
#endif
            u64 ran = c->cycles - i0;
            g_run_ins += ran;
            if (g_mv) g_mv_acc += (u32)ran;
#ifndef __3DS__
            if (sample && !c->stop && g_run_ins < yb) fast_sample(c);
#endif
            if (g_fast_aica_line) {
                u32 cpl = dc_fast_field_cycles() / dc_fast_lines();
                g_aica_acc += (u32)ran;
                while (g_aica_acc >= cpl) { g_aica_acc -= cpl; dc_fast_aica_cycles(cpl); }
            }
            if (g_fast_clock_ms) watchdog_check(c);
            if (!c->stop) {
                if (g_mv && g_mv_acc >= mv_lines * mv_cpl) {
                    /* the movie clock: the lines the instructions took pass (advance takes them off the account);
                     * what they raised is taken here, as at an exact slice end */
                    g_fast_stats.movie_events++;
                    u32 passed = 0;
                    if (advance(mv_lines, &passed)) {
                        field_ended(c);
                        return;
                    }
                    if (acceptable(c)) take(c);
                    continue;
                }
                if (g_run_ins >= yb) yield_here(c);
                continue;
            }
            c->stop = 0;
            if (g_why != FW_PARK) g_park_pc = ~0u; /* stopped elsewhere: the park (if any) is over */
            FTRACE("ftrace: field %u line %u: stop %d at %08X pr %08X (%llu instructions)\n", (unsigned)dc_stats()->frames,
                   (unsigned)dc_fast_line(), g_why, c->pc, c->pr, (unsigned long long)g_run_ins);
            switch (g_why) {
            case FW_ACCEPT: g_fast_stats.stops_accept++; take(c); continue;
            case FW_WAIT:
                g_fast_stats.stops_wait++;
                g_st = ST_WAIT;
                g_wk = WK_IRQ;
                if (g_stop_head && g_stop_head->pace) g_pw_armed = 0; /* the game's frames go on: no more probes */
                continue;
            case FW_POLL: g_fast_stats.stops_poll++; g_st = ST_WAIT; g_wk = WK_EVENT; continue;
            case FW_LINE: g_fast_stats.stops_bios++; g_st = ST_WAIT; g_wk = WK_LINE; continue;
            case FW_PARK: g_fast_stats.stops_park++; g_st = ST_PARK; continue;
            default: break;
            }
            g_stop_head = NULL;
            if (c->sleeping) { g_fast_stats.stops_sleep++; g_st = ST_WAIT; g_wk = WK_IRQ; continue; }
            if (c->idle_valid && c->pc == c->idle_target) { /* the idle detector: a polling loop */
                g_fast_stats.stops_idle++;
                if (acceptable(c)) { take(c); continue; }
                g_st = ST_WAIT;
                g_wk = WK_LINE;
                continue;
            }
            g_fast_stats.stops_other++; /* illegal instruction, a host tool's stop: go on */
            continue;
        }
        /* ST_WAIT, ST_PARK: the CPU waits; what is pending and acceptable is taken first, then time passes */
        if (acceptable(c)) {
            if (g_st == ST_WAIT && c->sleeping) c->sleeping = 0; /* (sh4_take_interrupt clears it too) */
            take(c);
            if (g_st == ST_WAIT) g_st = ST_RUN; /* the handler runs; back at the wait the loop decides again */
            else g_st = ST_RUN;                 /* a parked yield: its handler's rte stops at the park point */
            continue;
        }
        u32 passed = 0;
        int end;
        if (g_st == ST_PARK) {
            if (!g_park_lines) { g_park_pc = ~0u; g_st = ST_RUN; continue; }
            end = advance(g_park_lines, &passed);
            g_park_lines -= passed < g_park_lines ? passed : g_park_lines;
        } else if (g_wk == WK_IRQ) {
            end = advance(0xFFFFFFFFu, &passed);
        } else if (g_wk == WK_EVENT) {
            end = advance(64, &passed);
            if (!end) { g_st = ST_RUN; }
        } else {
            end = advance(1, &passed);
            if (!end) { g_st = ST_RUN; }
        }
        if (end) {
            /* a poll or a line wait goes on in the next field as the CPU (they looked once already) */
            field_ended(c);
            if (g_st == ST_WAIT && g_wk != WK_IRQ) g_st = ST_RUN;
            return;
        }
    }
}

void fast_switch_request(void) {
    if (g_fast) return;
    g_fast_switch = 1;
    sh4_stop(&g_cpu);
}

static void enter(void) {
    g_is_enabled = 0;
    idle_skip_reset();
    recomp_fast_refresh();
    g_st = ST_RUN;
    g_last_sync = ~0u;
    g_skip_pc = ~0u;
    g_park_pc = ~0u;
    g_run_ins = 0;
    g_pw_armed = 0;
    g_pw_next = PW_STEP;
    g_mv = 0;
    g_mv_acc = 0;
    g_fast = 1;
}

void fast_takeover(void) {
    g_fast_switch = 0;
    if (!g_fast) {
        enter();
        dc_log("fast: fast mode from field %u line %u (pc %08X)\n", (unsigned)dc_stats()->frames, (unsigned)dc_fast_line(),
               g_cpu.pc);
    }
    g_field_open = 1;
    movie_latch(); /* the rest of this field */
    dc_run_field_fast();
}

/* The self-check: which engine ran each sync range in the exact engine, and that fast mode refuses it */
static void self_check(void) {
    int owned = 0, leaks = 0;
    for (int i = 0; i < FS_N; i++) {
        const FsEnt *e = &k_fs[i];
        if (!g_ent_ok[i] || e->lo >= 0x8C900000u) continue;
        const char *own = "interpreter";
        u32 opc = 0;
        for (u32 a = e->lo; a <= e->hi; a += 2) {
            RecompFront t;
            if (recomp_lookup_real(a, &t) && t.fn) { own = "compiled or native code"; opc = a; break; }
        }
        if (opc) {
            owned++;
            if (owned <= 40) dc_log("fast: sync %08X-%08X %s: exact build %s at %08X; fast mode: the interpreter\n", e->lo,
                                    e->hi, e->name, own, opc);
        }
    }
    /* in fast mode recomp.c must refuse every block touching a range: probe each range's PCs again */
    g_fast = 1;
    for (int i = 0; i < FS_N; i++) {
        const FsEnt *e = &k_fs[i];
        if (!g_ent_ok[i] || e->lo >= 0x8C900000u) continue;
        for (u32 a = e->lo; a <= e->hi; a += 2) {
            const RecompFront *r = recomp_lookup_slow(a);
            if (r && r->fn) { leaks++; dc_log("fast: SELF-CHECK FAILED: a block runs at %08X (%s) in fast mode\n", a, e->name); }
        }
    }
    g_fast = 0;
    recomp_fast_refresh();
    dc_log("fast: self-check: %d ranges ran compiled or native code in the exact build, %d in fast mode\n", owned, leaks);
}

int fast_init(void) {
    if (g_fps60_on) { dc_log("fast: the 60 fps option is refused in fast mode\n"); return 0; }
    table_build();
    self_check();
    /* the probe's observing interpreter (its handler table) is made now, not at the first yield */
    if (g_fast_proven && !idle_probe_ready()) g_fast_proven = 0;
    dc_log("fast: proven waits %s\n", g_fast_proven ? "on (a wait found at a yield parks at once)" : "off");
    return 1;
}

void fast_start(void) {
    if (g_fast) return;
    enter();
    dc_log("fast: fast mode on from field %u (engine abi %d): interrupts at sync stops and unmask points, time while"
           " the CPU waits (and with its instructions while a movie plays), a yield after %d fields' cycles of"
           " instructions without a wait\n",
           (unsigned)dc_stats()->frames, FAST_ENGINE_ABI, FAST_YIELD_FIELDS);
}

void fast_report(void (*out)(const char *line)) {
    char b[640];
    const FastStats *s = &g_fast_stats;
    snprintf(b, sizeof b,
             "fast: %llu fields; stops: %llu wait, %llu accept, %llu poll, %llu bios, %llu idle, %llu sleep, %llu park, %llu other;"
             " interrupts taken: %llu by the runtime, %llu at unmask points; %llu advances (%llu lines); %llu yields"
             " (%llu in gameplay); %llu field ends outside the pace waits (%llu in gameplay); %llu watchdog;"
             " %llu fields on the movie clock (%llu event advances)",
             (unsigned long long)s->fields, (unsigned long long)s->stops_wait, (unsigned long long)s->stops_accept,
             (unsigned long long)s->stops_poll, (unsigned long long)s->stops_bios, (unsigned long long)s->stops_idle,
             (unsigned long long)s->stops_sleep, (unsigned long long)s->stops_park, (unsigned long long)s->stops_other,
             (unsigned long long)s->takes_runtime, (unsigned long long)s->takes_unmask, (unsigned long long)s->advances,
             (unsigned long long)s->lines, (unsigned long long)s->yields, (unsigned long long)s->yields_gameplay,
             (unsigned long long)s->nonwait_ends, (unsigned long long)s->nonwait_gameplay, (unsigned long long)s->watchdog,
             (unsigned long long)s->movie_fields, (unsigned long long)s->movie_events);
    out(b);
    /* proven waits: parks, probes, and the probes that proved nothing by reason (idle_skip_reason) */
    int n = snprintf(b, sizeof b, "fast: proven waits: %llu parks, %llu probes; not proven:",
                     (unsigned long long)s->proven_parks, (unsigned long long)s->probes);
    for (int r = 0; r <= IS_PROBE_HEAD + 1 && n > 0 && n < (int)sizeof b - 24; r++)
        if (g_pw_fail[r])
            n += snprintf(b + n, sizeof b - (size_t)n, " %s %llu", r <= IS_PROBE_HEAD ? idle_skip_reason(r) : "?",
                          (unsigned long long)g_pw_fail[r]);
    out(b);
#if defined(SA_STAMPS) && !defined(__3DS__) /* a host test build: its record is never emptied */
    snprintf(b, sizeof b, "fast: stamps: the level's task came back %u times", (unsigned)g_sfield.n_lvl);
    out(b);
#endif
}

#endif /* FAST_RT */

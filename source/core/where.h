#pragma once

/* Hardware-test profiling marker ("where", docs/CONSOLE_TESTING.md): what kind of code the emulation thread
 * runs, for the sampler thread in platform/3ds/whereprof.c (1 ms samples, shares per second in the log).
 *
 * Compiled only with -DSA_HWTEST (the 3DS hardware-test build). Everywhere else WH_SET and WH_FILL are
 * empty, so the play app and the host runner compile exactly as before. Logging only: nothing
 * here changes what the emulation computes.
 *
 * The marker is Sh4.where (a volatile word at the end of the CPU struct, so a block's store is one
 * `str` off its c register): a plain store per transition, no locks, no atomics. Where the dispatcher
 * or a chain exit enters a front-cache entry it stores the entry's kind (RecompFront.pad, filled when
 * recomp_lookup_slow fills the slot): generated v2 block, threaded block, function-tier function, a
 * native family, or the idle-skip wrapper. The interpreter sets WH_INT per instruction. Waits and
 * the renderer are told apart by g_emu_where (dc_hw.h), which the sampler reads first. Chained blocks
 * set the kind of the block they enter (RECOMP_NEXT / CX_NEXT), so the marker follows chains too.
 *
 * Fine kinds: the natives of ninja_native.c, matrix_native.c and game_native2.c fill their entry's
 * pad with a kind of their own (WH_F_*, from WH_F_BASE up) instead of the family's (WH_NJ, WH_MX, WH_LM):
 * their lookups store it, and WH_FILL (which recomp.c calls with the family after the lookup succeeded)
 * keeps it when it belongs to that family. The marker carries it the same way as a family kind, with no
 * store of its own at the native's entry. The sampler counts a fine kind under its family (the `where:`
 * line is unchanged) and by itself (the `wherefine:` line). */

#include "core/types.h"

enum {
    WH_OTH,    /* host work outside the kinds below (HLE, timers, AICA post, input, hashing, ...) */
    WH_V2,     /* generated v2 block */
    WH_THR,    /* threaded (compact) block */
    WH_FN,     /* function-tier function */
    WH_INT,    /* the interpreter */
    WH_NJ,     /* Ninja/draw natives (ninja_native.c) */
    WH_MX,     /* matrix natives (matrix_native.c) */
    WH_LM,     /* libm, the SHC division helpers (shcdiv_native.c) and game_native2.c natives */
    WH_MV,     /* the movie native (movie_native.c) */
    WH_NAT,    /* other natives (game_native.c) */
    WH_TA,     /* TA capture / render hook (the sampler maps g_emu_where here) */
    WH_PRS,    /* present and GPU wait */
    WH_SND,    /* sound sync waits (g_emu_where) */
    WH_GD,     /* disc waits and reads (g_emu_where) */
    WH_LOG,    /* log write / flush */
    WH_IDLE,   /* idle skip, frame limiter sleep */
    WH_N
};

/* Fine kinds, in the order of their family's groups (wh_fine_family relies on it). The names are the
 * `wherefine:` line's keys. */
#define WH_F_BASE 32
enum {
    /* ninja_native.c (family WH_NJ) */
    WH_F_NJ_TEX = WH_F_BASE,   /* nj_tex_strips: texture strips and vertices to the TA */
    WH_F_NJ_TR,                /* nj_transform */
    WH_F_NJ_LT,                /* nj_light */
    WH_F_NJ_CW,                /* nj_clip_walk */
    WH_F_NJ_CL,                /* nj_clipper */
    WH_F_NJ_END,
    /* matrix_native.c (family WH_MX), from WH_F_MX0 */
    WH_F_MX0 = WH_F_BASE + 8,
    WH_F_MX_PUSH = WH_F_MX0, WH_F_MX_POP, WH_F_MX_GET, WH_F_MX_LOAD, WH_F_MX_CALC_POINT, WH_F_MX_CALC_VEC,
    WH_F_MX_TRANSLATE, WH_F_MX_TRANSLATE_V, WH_F_MX_SCALE, WH_F_MX_ROT_ZXY, WH_F_MX_ROT_X, WH_F_MX_ROT_Y,
    WH_F_MX_ROT_Z, WH_F_MX_NORMALIZE, WH_F_MX_LENGTH, WH_F_MX_SSQRT, WH_F_MX_SINCOS, WH_F_MX_COS, WH_F_MX_DET,
    WH_F_MX_INV, WH_F_MX_END,
    /* game_native2.c (family WH_LM), from WH_F_G20 */
    WH_F_G20 = WH_F_MX0 + 24,
    WH_F_G2_MESH = WH_F_G20, WH_F_G2_WALK, WH_F_G2_MODEL, WH_F_G2_KCTX, WH_F_G2_ATAN,
    WH_F_G2_SCALBN, WH_F_G2_ASIN, WH_F_G2_ATAN2, WH_F_G2_ATAN2W, WH_F_G2_NORMALS,
    WH_F_END
};
#define WH_F_N (WH_F_END - WH_F_BASE)  /* counters from WH_F_BASE (some indices between the groups stay unused) */
/* the names, in kind order (an empty string: unused) */
#define WH_F_NAMES                                                                                                   \
    "nj_tex", "nj_tr", "nj_lt", "nj_cw", "nj_cl", "", "", "",                                                        \
    "mx_push", "mx_pop", "mx_get", "mx_load", "mx_calcpt", "mx_calcvec", "mx_trans", "mx_transv", "mx_scale",        \
    "mx_rotzxy", "mx_rotx", "mx_roty", "mx_rotz", "mx_norm", "mx_len", "mx_ssqrt", "mx_sincos", "mx_cos", "mx_det",  \
    "mx_inv", "", "", "", "",                                                                                        \
    "g2_mesh", "g2_walk", "g2_model", "g2_kctx", "g2_atan", "g2_scalbn", "g2_asin", "g2_atan2", "g2_atan2w",         \
    "g2_normals"
static inline int wh_is_fine(u32 k) { return k >= WH_F_BASE && k < WH_F_END; }
static inline u32 wh_fine_family(u32 k) { return k >= WH_F_G20 ? WH_LM : k >= WH_F_MX0 ? WH_MX : WH_NJ; }

#ifdef SA_HWTEST
#define WH_SET(c, k) ((c)->where = (k))
/* the family after a lookup: keep a fine kind the lookup stored in the entry when it belongs to that family */
static inline u32 wh_fill_kind(u32 old, u32 k) { return wh_is_fine(old) && wh_fine_family(old) == k ? old : k; }
#define WH_FILL(fe, k) ((fe)->pad = wh_fill_kind((fe)->pad, (k)))
/* a native's lookup: the kind of the entry it fills (recomp.c's WH_FILL with the family follows) */
#define WH_FILL_FINE(fe, k) ((fe)->pad = (k))
#define WH_GET(fe) ((fe)->pad)
#else
#define WH_SET(c, k) ((void)0)
#define WH_FILL(fe, k) ((void)0)
#define WH_FILL_FINE(fe, k) ((void)0)
#define WH_GET(fe) 0u
#endif

/* ---- stamps: the fast runtime's logic/draw split on the console -------------------------------------
 *
 * The hardware test only (-DSA_HWTEST with -DSA_FAST_BUILD; a host test build may define SA_STAMPS
 * itself with a stub clock): nothing in the play app or the exact engine changes, and nothing here changes what the
 * emulation computes (a clock read and stores into a private record; the g5600-fast state lines are the same
 * with the stamps on). The platform (main.c) hands every field a fresh record (g_sfield) and reads it after
 * dc_run_frame: per field the time inside sh4_run and inside dc_fast_advance, the time of the field's own
 * work (begin, end), the spin passes the game's waits made, and an event list: when sh4_run was called, why it
 * returned (the stop that ended it: the frame wait, the step wait, the Kamui render wait, other waits ...), the
 * E points (the game's frame wait and step wait entries: the end of a logic step), STARTRENDER and the time its
 * handler took. Offsets are in ticks from the field's start; frames.csv has them as microseconds (docs/
 * CONSOLE_TESTING.md "Stamps"). */
#if defined(SA_HWTEST) && defined(SA_FAST_BUILD) && !defined(SA_STAMPS)
#define SA_STAMPS 1
#endif

#ifdef SA_STAMPS
/* event codes (one letter each in frames.csv's st_ev column) */
enum {
    SE_RUN = 'r',   /* sh4_run called */
    SE_FW = 'F',    /* run ended: stopped at the frame wait (0x8C051794) */
    SE_SW = 'S',    /* ... the step wait (0x8C0517FA) */
    SE_RW = 'K',    /* ... the Kamui render wait (0x8C641F98) */
    SE_WO = 'W',    /* ... another FS_WAIT stop (card waits, Kamui's table wait) */
    SE_POLL = 'P',  /* ... the movie server's poll */
    SE_BIOS = 'B',  /* ... a BIOS stub / line wait */
    SE_IDLE = 'I',  /* ... the idle detector's loop */
    SE_ACC = 'A',   /* ... an interrupt became acceptable at a sync point (taken there) */
    SE_PARK = 'Q',  /* ... the park point of a yield */
    SE_YIELD = 'Y', /* ... the yield budget ran out */
    SE_EP_FRAME = 'e', /* E point: the frame wait's entry (0x8C051790): the last logic step and the frame's passes are done */
    SE_EP_STEP = 'g',  /* E point: the step wait's entry (0x8C0517F6): a logic step is done */
    SE_SR = 'R',    /* STARTRENDER written (before the handler) */
    SE_SR_END = 'T',/* the STARTRENDER handler returned */
    SE_OTHER = 'O'  /* any other end of the run (a host tool's stop, a movie-clock event) */
};
#define SE_EV_MAX 48
typedef struct StampField {
    u32 t0;                          /* the field's start tick (the platform sets it) */
    u32 n_run, n_adv;                /* sh4_run and dc_fast_advance calls */
    u32 run_t, adv_t, fix_t;         /* ticks inside sh4_run, inside dc_fast_advance, in the runtime's per-field work */
    u32 pass_f, pass_s, pass_k, pass_o; /* spin passes at the frame, step, render and other waits (arrivals that did not stop) */
    u32 n_lvl, lvl_t;                /* the level's task (game_native.c gn_level_in): calls that ended here, ticks inside them */
    u32 n_ev, n_drop;                /* events kept, dropped (the list is full) */
    u32 ev_t[SE_EV_MAX];             /* tick offsets */
    u32 ev_n[SE_EV_MAX];             /* guest instructions the run that this event ends executed (0 for the other events) */
    u8 ev_c[SE_EV_MAX];
    u32 reads;                       /* clock reads this field (the stamps' own cost) */
} StampField;
extern StampField g_sfield;
extern u32 (*g_sfield_clock)(void);      /* the platform's tick (low 32 bits); NULL: the stamps are off */
static inline u32 stamp_now(void) { g_sfield.reads++; return g_sfield_clock(); }
static inline void stamp_ev_n(u32 t, int code, u32 insns) {
    if (g_sfield.n_ev < SE_EV_MAX) {
        g_sfield.ev_t[g_sfield.n_ev] = t - g_sfield.t0;
        g_sfield.ev_n[g_sfield.n_ev] = insns;
        g_sfield.ev_c[g_sfield.n_ev++] = (u8)code;
    } else g_sfield.n_drop++;
}
static inline void stamp_ev_at(u32 t, int code) { stamp_ev_n(t, code, 0); }
#define STAMP_ON() (__builtin_expect(g_sfield_clock != 0, 0))
#define STAMP_EV(code) do { if (STAMP_ON()) stamp_ev_at(stamp_now(), (code)); } while (0)
#else
#define STAMP_ON() 0
#define STAMP_EV(code) ((void)0)
#endif

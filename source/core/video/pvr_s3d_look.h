#pragma once
/* Stereo 3D: where the glass sits (the screen distance Zc) and how far things may come out (the pop-out P), per
 * picture: the looks A, K and E.
 *
 *   A  the fixed look: Zc fixed (50), P as configured (0 by default).
 *
 * The game uses K only, with P 0 (no pop-out): it has no setting for the look or the pop-out (pvr_c3d.c s3d_post).
 * A and E, and K with a pop-out, are the PC tools' (the host runner's SA_S3D_LOOK, the cut proof, the tests).
 *   K  Zc fixed per kind of scene, P as configured (nothing comes out with P 0): stages and fields 30;
 *      bosses, Chao gardens, pause and results 20; sub-games 45 (Sand Hill 30); the game's menus 40; cutscenes and
 *      everything else as A.
 *   E  the glass follows the character: Zc = 0.70 of his view depth, held to 10..100, P 0.25. His view depth is
 *      (P - C) . V with the camera's position C (0x8C788904) and unit view direction V (0x8C788910) and the player's
 *      position P ([0x8C78C548] + 0x20). Valid only in a running action stage, field, boss arena, garden or
 *      sub-game with control on, when the player object exists, the values are finite, V is a unit vector and the
 *      depth is at least 1 (the player in front of the camera). Filtered: Zc moves on a log scale, eases towards
 *      its target with a time constant of 0.5 s, at most a factor of 4 a second, not at all inside a dead band of
 *      0.03 (a quarter pixel on the character), and jumps at a cut (a change of kind, level, act or level state,
 *      the depth changing more than 1.6 times, the camera moving more than max(40, 0.6 D), the app's menu closed,
 *      the first picture). E is entered (from no valid read) only when two consecutive reads are valid and agree
 *      (no cut between them), so a stale read just after a load cannot put the glass far off for a picture. Without
 *      a valid focus: A's Zc (50) with E's P in play, A in the menus (40), cutscenes and the rest; a pause keeps the
 *      glass where it was and leaves the filter's state alone, so that play takes the glass up again without a jump
 *      (the first picture after it shows the last read before it). The RAM read at the post is one game step ahead of the picture it posts, so E uses the
 *      previous post's read: a cut lands on the picture that shows it.
 *
 * The look's Zc is final, the menus' 40 included (K's stereo_k_menus, the focus): pass it to pvr_s3d_vectors with
 * menus 0 and to pvr_s3d_cut_setup as it is, not through pvr_s3d_zc_at. Its P is at most PVR_S3D_POP_MAX.
 *
 * The default is A (the fixed look), so that the PC model with every new key off draws the basic picture bit for bit.
 * The 3DS builds use K (PVR_S3D_LOOK_DEFAULT_3DS; pvr_c3d.c sets it at every post).
 *
 * Every table value is a named field of PvrS3dLookCfg with a config key (pvr_s3d_look_key), so an environment
 * variable (the host's SA_S3D_* = the key in capitals) changes it for a test; the 3DS takes only K's table from
 * config.txt (the test keys stereo_k_<kind>).
 *
 * pvr_s3d_look() is a pure function of the configuration, the values read at the post (PvrS3dPost) and its own
 * state (PvrS3dLookState, kept by the caller from post to post); the 3DS reads RAM on the emulation thread at the
 * post and passes the values here, the host's model reads the same addresses (stereo_soft.c). Nothing here reads
 * or writes game memory. */
#include "core/types.h"
#include "core/video/pvr_s3d.h"
#include <math.h>
#include <string.h>

enum { PVR_S3D_LOOK_A = 0, PVR_S3D_LOOK_K = 1, PVR_S3D_LOOK_E = 2 };
#define PVR_S3D_LOOK_DEFAULT_3DS PVR_S3D_LOOK_K /* the 3DS builds' default; the PC's is A */

/* kinds of scene (pvr_s3d_kind) */
enum {
    PVR_S3D_KIND_OTHER = 0, /* boot, loading, movies, a story start, anything unknown */
    PVR_S3D_KIND_STAGE,     /* action stages: levels 1-10 and 12 */
    PVR_S3D_KIND_FIELD,     /* adventure fields: 26, 29, 32, 33, 34 */
    PVR_S3D_KIND_BOSS,      /* 15-25 */
    PVR_S3D_KIND_GARDEN,    /* Chao gardens and the race: 39-42 */
    PVR_S3D_KIND_SUBGAME,   /* Hedgehog Hammer 0, Twinkle Circuit 35, Sky Chase 36 and 37 */
    PVR_S3D_KIND_SANDHILL,  /* 38 */
    PVR_S3D_KIND_PAUSE,     /* a level paused (level state 0x10) */
    PVR_S3D_KIND_RESULTS,   /* the results latch outside the adventure fields */
    PVR_S3D_KIND_MENUS,     /* pvr_s3d_menus() */
    PVR_S3D_KIND_CUTSCENE,  /* an event, or a running level with control off */
    PVR_S3D_NKIND
};

typedef struct PvrS3dLookCfg {
    int look;                 /* stereo_look: 0 A, 1 K, 2 E */
    f32 zc;                   /* stereo_zc: A's Zc (and the fallback of K and E) */
    f32 pop;                  /* stereo_pop / 100: A's and K's P */
    f32 k_zc[PVR_S3D_NKIND];  /* K: Zc per kind; 0 = A's */
    f32 e_frac;               /* E: Zc = e_frac * D (0.70) */
    f32 e_pop;                /* E: P (0.25) */
    f32 e_min, e_max;         /* E: Zc held to these (10, 100) */
    f32 e_tc;                 /* E: the filter's time constant in s (0.5); 0 = no smoothing */
    f32 e_slew;               /* E: at most this many natural-log units a second (1.4: a factor of 4) */
    f32 e_band;               /* E: no move while the target is within this in natural-log units (0.03) */
    f32 e_dt_cap;             /* E: the time step is capped at this (0.25 s) */
    f32 e_cut_ratio;          /* E: a depth change of more than this between posts is a cut (1.6) */
    f32 e_cut_move, e_cut_movek; /* E: a camera move of more than max(e_cut_move, e_cut_movek D) is a cut (40, 0.6) */
    f32 e_dmax;               /* E: a depth above this is not valid (1e5; the cap e_max takes over long before; the
                               * design's 5000 rejected valid depths in Casinopolis) */
} PvrS3dLookCfg;

/* What the 3DS reads at the post (emulation thread). */
typedef struct PvrS3dPost {
    u32 mode;        /* game mode 0x8C7608B0 */
    u32 ls;          /* level state 0x8C7492F4 */
    u32 lv, act;     /* 0x8C7492FA, 0x8C7492FC */
    s32 ev;          /* event 0x8C19C030, -1 none */
    int ctrl, p1;    /* control on 0x8C19E2E8, player 1's controller on 0x8C19E2E9 */
    int results;     /* the scene classifier's results latch (core/game/scene.h) */
    int menus;       /* pvr_s3d_menus() */
    int movie;       /* a movie plays (the scene classifier's movie test) */
    int cam_ok;      /* the camera's values were read */
    f32 cam[3], dir[3]; /* 0x8C788904 position, 0x8C788910 unit view direction */
    int player_ok;   /* the player object [0x8C78C548] exists (non-zero, in RAM) */
    f32 pos[3];      /* its position, +0x20 */
    f32 dt;          /* seconds since the previous post (wall time on the 3DS) */
    int resumed;     /* the app's menu was closed since the previous post */
} PvrS3dPost;

/* E's filter, kept by the caller from post to post (zeroed = the first post). */
typedef struct PvrS3dLookState {
    int have;          /* u holds a value */
    f32 u;             /* ln Zc */
    int prev_valid;    /* the previous post's read: a focus was valid */
    f32 prev_target;   /* its target (ln) */
    int prev_cut;      /* it was a cut */
    int last_kind;
    u32 last_lv, last_act, last_ls;
    f32 last_d;        /* the last valid depth, 0 = none */
    f32 last_cam[3];
} PvrS3dLookState;

typedef struct PvrS3dLook {
    f32 zc;      /* Zc of WORLD polygons for the vectors and the cut (already 40 in the menus) */
    f32 pop;     /* P for the vectors and the cut */
    int kind;    /* PVR_S3D_KIND_* */
    int focus;   /* E: 1 when Zc follows the character this picture */
    int cut;     /* E: a cut was applied this picture */
    f32 d;       /* E: the view depth read at this post (0 if not valid) */
} PvrS3dLook;

static inline void pvr_s3d_look_defaults(PvrS3dLookCfg *c) {
    c->look = PVR_S3D_LOOK_A;
    c->zc = 50.0f;
    c->pop = 0.0f;
    for (int k = 0; k < PVR_S3D_NKIND; k++) c->k_zc[k] = 0.0f;
    c->k_zc[PVR_S3D_KIND_STAGE] = 30.0f;
    c->k_zc[PVR_S3D_KIND_FIELD] = 30.0f;
    c->k_zc[PVR_S3D_KIND_BOSS] = 20.0f;
    c->k_zc[PVR_S3D_KIND_GARDEN] = 20.0f;
    c->k_zc[PVR_S3D_KIND_SUBGAME] = 45.0f;
    c->k_zc[PVR_S3D_KIND_SANDHILL] = 30.0f;
    c->k_zc[PVR_S3D_KIND_PAUSE] = 20.0f;
    c->k_zc[PVR_S3D_KIND_RESULTS] = 20.0f;
    c->k_zc[PVR_S3D_KIND_MENUS] = 40.0f;
    c->e_frac = 0.70f;
    c->e_pop = 0.25f;
    c->e_min = 10.0f;
    c->e_max = 100.0f;
    c->e_tc = 0.5f;
    c->e_slew = 1.4f;
    c->e_band = 0.03f;
    c->e_dt_cap = 0.25f;
    c->e_cut_ratio = 1.6f;
    c->e_cut_move = 40.0f;
    c->e_cut_movek = 0.6f;
    c->e_dmax = 1e5f;
}

/* The kind of a level (SADX ids) while it plays. */
static inline int pvr_s3d_level_kind(u32 lv) {
    if ((lv >= 1 && lv <= 10) || lv == 12) return PVR_S3D_KIND_STAGE;
    if (lv >= 15 && lv <= 25) return PVR_S3D_KIND_BOSS;
    if (lv == 26 || lv == 29 || lv == 32 || lv == 33 || lv == 34) return PVR_S3D_KIND_FIELD;
    if (lv == 0 || lv == 35 || lv == 36 || lv == 37) return PVR_S3D_KIND_SUBGAME;
    if (lv == 38) return PVR_S3D_KIND_SANDHILL;
    if (lv >= 39 && lv <= 42) return PVR_S3D_KIND_GARDEN;
    return PVR_S3D_KIND_OTHER;
}

/* The kind of scene at the post. */
static inline int pvr_s3d_kind(const PvrS3dPost *p) {
    if (p->menus) return PVR_S3D_KIND_MENUS;
    if (p->movie) return PVR_S3D_KIND_OTHER;
    if (!(p->mode == 4 || p->mode == 5 || p->mode == 9)) return PVR_S3D_KIND_OTHER;
    if (p->ls == 0x10) return PVR_S3D_KIND_PAUSE;
    if (p->ev != -1) return PVR_S3D_KIND_CUTSCENE;
    if (p->results && p->mode != 5) return PVR_S3D_KIND_RESULTS; /* the latch also sits on field dialogue */
    if (p->ls == 0xF && !p->ctrl) return PVR_S3D_KIND_CUTSCENE;     /* boss intros, scripted sequences */
    return pvr_s3d_level_kind(p->lv);
}

/* K's Zc of a kind (the configured A's where the table says 0). */
static inline f32 pvr_s3d_look_kzc(const PvrS3dLookCfg *c, int kind) {
    f32 z = kind >= 0 && kind < PVR_S3D_NKIND ? c->k_zc[kind] : 0.0f;
    if (kind == PVR_S3D_KIND_MENUS && !(z > 0.0f)) z = 40.0f;
    return z > 0.0f ? z : c->zc;
}

/* The fallback Zc of a kind when nothing follows: the menus 40, everything else A's. */
static inline f32 pvr_s3d_look_fixed(const PvrS3dLookCfg *c, int kind) {
    return kind == PVR_S3D_KIND_MENUS ? pvr_s3d_look_kzc(c, kind) : c->zc;
}

static inline int pvr_s3d_finite3(const f32 *v) {
    for (int k = 0; k < 3; k++)
        if (!(v[k] > -1e30f && v[k] < 1e30f)) return 0;
    return 1;
}

/* The character's view depth (P - C) . V, or 0 when not valid. */
static inline f32 pvr_s3d_view_depth(const PvrS3dLookCfg *c, const PvrS3dPost *p) {
    if (!p->cam_ok || !p->player_ok) return 0.0f;
    if (!pvr_s3d_finite3(p->cam) || !pvr_s3d_finite3(p->dir) || !pvr_s3d_finite3(p->pos)) return 0.0f;
    f32 n2 = p->dir[0] * p->dir[0] + p->dir[1] * p->dir[1] + p->dir[2] * p->dir[2];
    if (!(n2 > 0.9f && n2 < 1.1f)) return 0.0f;
    f32 d = (p->pos[0] - p->cam[0]) * p->dir[0] + (p->pos[1] - p->cam[1]) * p->dir[1] + (p->pos[2] - p->cam[2]) * p->dir[2];
    if (!(d >= 1.0f && d <= c->e_dmax)) return 0.0f;
    return d;
}

static inline int pvr_s3d_kind_follows(int kind) {
    return kind == PVR_S3D_KIND_STAGE || kind == PVR_S3D_KIND_FIELD || kind == PVR_S3D_KIND_BOSS ||
           kind == PVR_S3D_KIND_GARDEN || kind == PVR_S3D_KIND_SUBGAME || kind == PVR_S3D_KIND_SANDHILL;
}

/* The look of the picture posted now. st: the caller's state (zeroed before the first post, and again whenever the
 * look key changes). */
static inline PvrS3dLook pvr_s3d_look(const PvrS3dLookCfg *c, const PvrS3dPost *p, PvrS3dLookState *st) {
    PvrS3dLook o;
    o.kind = pvr_s3d_kind(p);
    o.focus = 0;
    o.cut = 0;
    o.d = 0.0f;
    if (c->look == PVR_S3D_LOOK_K) {
        o.zc = pvr_s3d_look_kzc(c, o.kind);
        o.pop = pvr_s3d_pop_max(c->pop);
        return o;
    }
    if (c->look != PVR_S3D_LOOK_E) {
        o.zc = pvr_s3d_look_fixed(c, o.kind);
        o.pop = pvr_s3d_pop_max(c->pop);
        return o;
    }
    /* E: this post's read (used at the next post) */
    o.pop = pvr_s3d_pop_max(c->e_pop);
    if (o.kind == PVR_S3D_KIND_PAUSE) {
        /* paused: the glass stays where it was, and the pause leaves the filter's state alone (the reads, the last
         * kind and level state), so that play takes the glass up again where it was, without a picture at the
         * fallback and without a jump: the first read after the pause is compared with the last one before it */
        if (st->have) {
            o.zc = expf(st->u);
            o.focus = 1;
        } else { /* nothing held: A's Zc, and the P play had before the pause (E's in play, so the frame in front
                  * does not come and go with the pause; A's after menus, cutscenes and the rest) */
            o.zc = pvr_s3d_look_fixed(c, o.kind);
            o.pop = pvr_s3d_pop_max(pvr_s3d_kind_follows(st->last_kind) ? c->e_pop : c->pop);
        }
        return o;
    }
    int follows = pvr_s3d_kind_follows(o.kind) && p->ctrl && p->ls != 0x10;
    f32 d = follows ? pvr_s3d_view_depth(c, p) : 0.0f;
    o.d = d;
    int valid = d > 0.0f;
    f32 target = 0.0f;
    int scene_cut = p->resumed || o.kind != st->last_kind || p->lv != st->last_lv || p->act != st->last_act ||
                    p->ls != st->last_ls;
    int cut = scene_cut; /* this read against the previous one (entering E snaps anyway) */
    int agree = 0; /* this read is valid, the previous one was, and nothing cuts between them */
    if (valid) {
        f32 z = c->e_frac * d;
        if (z < c->e_min) z = c->e_min;
        if (z > c->e_max) z = c->e_max;
        target = logf(z);
        if (st->last_d > 0.0f) {
            f32 r = d > st->last_d ? d / st->last_d : st->last_d / d;
            f32 dx = p->cam[0] - st->last_cam[0], dy = p->cam[1] - st->last_cam[1], dz = p->cam[2] - st->last_cam[2];
            f32 lim = c->e_cut_movek * d > c->e_cut_move ? c->e_cut_movek * d : c->e_cut_move;
            int jump = r > c->e_cut_ratio || dx * dx + dy * dy + dz * dz > lim * lim;
            if (jump) cut = 1;
            agree = !jump && !scene_cut;
        } else
            cut = 1; /* the first valid read after none */
        st->last_d = d;
        st->last_cam[0] = p->cam[0], st->last_cam[1] = p->cam[1], st->last_cam[2] = p->cam[2];
    } else
        st->last_d = 0.0f;
    st->last_kind = o.kind;
    st->last_lv = p->lv;
    st->last_act = p->act;
    st->last_ls = p->ls;
    /* the picture now: the previous read when it was valid in the same scene, this read when this is the first */
    int use_valid = st->prev_valid, use_cut = st->prev_cut;
    f32 use_target = st->prev_target;
    if (!follows) use_valid = 0;                      /* menus, cutscenes: no delay, the fallback now */
    else if (!st->have && use_valid && !agree) use_valid = 0; /* entering E: this read must confirm the previous one */
    st->prev_valid = valid;
    st->prev_target = target;
    st->prev_cut = cut;
    if (!use_valid) {
        st->have = 0;
        o.zc = pvr_s3d_look_fixed(c, o.kind);
        /* in play with no valid read: A's Zc with E's P (P does not flicker); menus, cutscenes and the rest: A */
        o.pop = pvr_s3d_pop_max(pvr_s3d_kind_follows(o.kind) ? c->e_pop : c->pop);
        return o;
    }
    f32 dt = p->dt;
    if (!(dt >= 0.0f)) dt = 0.0f;
    if (dt > c->e_dt_cap) dt = c->e_dt_cap;
    if (!st->have || use_cut || !(c->e_tc > 0.0f)) {
        st->u = use_target;
        o.cut = st->have && use_cut;
    } else {
        f32 e = use_target - st->u;
        if (e > c->e_band || e < -c->e_band) {
            f32 step = e * (1.0f - expf(-dt / c->e_tc));
            f32 lim = c->e_slew * dt;
            if (step > lim) step = lim;
            if (step < -lim) step = -lim;
            st->u += step;
        }
    }
    st->have = 1;
    o.zc = expf(st->u);
    o.focus = 1;
    return o;
}

/* A config key of the looks ("stereo_look", "stereo_k_stage", ...; the value as config.txt holds it: whole numbers,
 * Zc in units, fractions in percent, times in ms). Returns 1 when the key is one of these. */
static inline int pvr_s3d_look_key(PvrS3dLookCfg *c, const char *key, const char *val) {
    static const char *const kinds[PVR_S3D_NKIND] = {"other", "stage", "field", "boss", "garden", "subgame",
                                                     "sandhill", "pause", "results", "menus", "cutscene"};
    long n = 0;
    int neg = 0;
    const char *q = val;
    if (*q == '-') neg = 1, q++;
    if (*q < '0' || *q > '9') return 0;
    while (*q >= '0' && *q <= '9') n = n * 10 + (*q++ - '0');
    if (neg) n = -n;
    f32 v = (f32)n;
#define PVR_S3D_KEYIS(s) (strcmp(key, s) == 0)
    if (PVR_S3D_KEYIS("stereo_look")) c->look = n == 1 ? PVR_S3D_LOOK_K : n == 2 ? PVR_S3D_LOOK_E : PVR_S3D_LOOK_A;
    else if (PVR_S3D_KEYIS("stereo_zc")) c->zc = v > 0.0f ? v : 50.0f;
    /* the pop-outs are held to PVR_S3D_POP_MAX (pvr_s3d.h: the cut's knee and the shader's agree); a fraction, a
     * bound or a depth limit of 0 or less is not taken (a Zc of 0 would turn the cut off unseen) */
    else if (PVR_S3D_KEYIS("stereo_pop")) c->pop = pvr_s3d_pop_max(v / 100.0f);
    else if (PVR_S3D_KEYIS("stereo_e_frac")) { if (v > 0.0f) c->e_frac = v / 100.0f; else return 0; }
    else if (PVR_S3D_KEYIS("stereo_e_pop")) c->e_pop = pvr_s3d_pop_max(v / 100.0f);
    else if (PVR_S3D_KEYIS("stereo_e_min")) { if (v > 0.0f) c->e_min = v; else return 0; }
    else if (PVR_S3D_KEYIS("stereo_e_max")) { if (v > 0.0f) c->e_max = v; else return 0; }
    /* the filter's: a time, a band or a move below 0, a slew or a time step of 0 or less, a cut ratio under 100%
     * (every post would cut) is not taken */
    else if (PVR_S3D_KEYIS("stereo_e_ms")) { if (v >= 0.0f) c->e_tc = v / 1000.0f; else return 0; }
    else if (PVR_S3D_KEYIS("stereo_e_slew")) { if (v > 0.0f) c->e_slew = v / 100.0f; else return 0; }
    else if (PVR_S3D_KEYIS("stereo_e_band")) { if (v >= 0.0f) c->e_band = v / 1000.0f; else return 0; }
    else if (PVR_S3D_KEYIS("stereo_e_cut")) { if (v >= 100.0f) c->e_cut_ratio = v / 100.0f; else return 0; }
    else if (PVR_S3D_KEYIS("stereo_e_dtcap")) { if (v > 0.0f) c->e_dt_cap = v / 1000.0f; else return 0; } /* ms */
    else if (PVR_S3D_KEYIS("stereo_e_cutmove")) { if (v >= 0.0f) c->e_cut_move = v; else return 0; } /* units */
    else if (PVR_S3D_KEYIS("stereo_e_cutmovek")) { if (v >= 0.0f) c->e_cut_movek = v / 100.0f; else return 0; } /* % of D */
    else if (PVR_S3D_KEYIS("stereo_e_dmax")) { if (v > 0.0f) c->e_dmax = v; else return 0; }
    else {
        if (key[0] == 's' && strncmp(key, "stereo_k_", 9) == 0)
            for (int k = 0; k < PVR_S3D_NKIND; k++)
                if (strcmp(key + 9, kinds[k]) == 0) {
                    c->k_zc[k] = v > 0.0f ? v : 0.0f;
                    return 1;
                }
        return 0;
    }
#undef PVR_S3D_KEYIS
    return 1;
}

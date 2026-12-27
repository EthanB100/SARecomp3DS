/* Skipping story cutscenes and story movies (sceneskip.h, docs/design/scene-skip.md). */
#include "core/game/sceneskip.h"
#include "core/game/sawarp.h"

#include <stdio.h>
#include <string.h>

static struct {
    void (*log)(const char *line);
    void (*fence)(int on);
    int (*guard)(u32 frame); /* sceneskip_set_guard */
    int live, row_scene, row_movie;
    /* the watch (at the last boundary) */
    int latch;            /* the story latch: a story start seen (sceneskip_boundary), not left for boot, title or
                             menus */
    u32 pmode;            /* the game mode at the last boundary */
    s32 ev;               /* the event, -1 none */
    u32 handle;           /* the handle at the last boundary */
    int reg;              /* this event's registration was seen (the handle went 0 -> the descriptor) */
    int verdict;          /* the code verdict of this event's row: 1 good, 0 bad, -1 no row */
    int proven;           /* this event is a proven row for the character playing, its window hashes as listed and
                             the row's context matches the saved state (taken at the registration): it may be skipped
                             on an open card */
    u32 ctx_addr;         /* a proven row whose context did not match (taken at the registration): the first byte
                             that differs, its value and the row's (ctx_addr 0: none) */
    u8 ctx_have, ctx_want;
    int defer;            /* a scene request waits while the scene's start task runs (sceneskip_set_defer) */
    int movie;            /* a story movie plays */
    int movie_done;       /* this movie was skipped */
    u32 ctx;              /* +1 at every new scene or movie (the hint's and SA_SKIP_AUTO's "a new one began") */
    u32 mctx;             /* +1 at every start and every end of a scene or movie (the press rules' context) */
    int fenced;           /* the stop fence is on until the movie has gone */
    /* the press */
    u32 ctx_up;           /* the context in which the skip buttons were seen up */
    u16 prev, mask;       /* the skip buttons held at the last input; the buttons kept from the game */
    u32 mask_ctx;         /* the context the mask belongs to (further presses masked until it changes) */
    int neutral;          /* after a scene skip: an empty pad until the event changes (SKIP_NEUTRAL_MAX fields) */
    u32 neutral_n;
    s32 neutral_ev;
    /* the request */
    int pend;             /* SKIP_NONE / SKIP_SCENE / SKIP_MOVIE */
    s32 pend_ev;
    u32 pend_frame, pend_ctx;
    int settle;           /* fields SELECT must still stay up */
    u32 cam_n;            /* boundaries this request has waited for the level's camera alone (SKIP_CAM_MAX) */
    const char *wait_why; /* the last wait's reason (a time-out names it) */
    s32 done_ev;          /* already skipped (event and thread) */
    u32 done_thr;
    u32 note_n, note_ctx; /* sceneskip_note: the notes so far, the context of the last */
    int note_kind;
    SkipStats st;
} S;

static void out(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#include <stdarg.h>
static void out(const char *fmt, ...) {
    char b[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (S.log) S.log(b);
}

void sceneskip_init(void (*log)(const char *line), void (*fence)(int on), int live) {
    memset(&S, 0, sizeof S);
    S.log = log;
    S.fence = fence;
    S.live = live;
    S.ev = -1;
    S.done_ev = -1;
    S.neutral_ev = -1;
    S.row_scene = S.row_movie = 1;
    S.verdict = -1;
    S.defer = 1;
}

void sceneskip_set_defer(int on) { S.defer = on != 0; }

void sceneskip_set_rows(int cutscenes, int movies) {
    S.row_scene = cutscenes != 0;
    S.row_movie = movies != 0;
}

void sceneskip_set_guard(int (*guard)(u32 frame)) { S.guard = guard; }

static void drop(u32 frame, const char *why);
/* an open card: the platform's guard (the card copy) before the first write; 1 go on, 0 dropped */
static int guard_ok(u32 frame, int closed) {
    if (closed || !S.guard || S.guard(frame)) return 1;
    drop(frame, "card-copy");
    return 0;
}

const SkipStats *sceneskip_stats(void) { return &S.st; }
u32 sceneskip_context(void) { return S.ctx; }
u32 sceneskip_note(int *kind) {
    if (kind) *kind = S.note_kind;
    return S.note_n;
}

u32 sceneskip_fnv(u32 a, u32 n) {
    u32 h = 0x811C9DC5u;
    for (u32 i = 0; i < n; i++) h = (h ^ sa_rd8(a + i)) * 0x01000193u;
    return h;
}

static u32 phys(u32 a) { return a & (RAM_SIZE - 1); }

int sceneskip_movie_on(void) {
    u32 v = sa_rd32(SA_V_VSYNC_CB);
    if (v < SA_MOVIE_LO || v >= SA_MOVIE_HI || sa_rd32(SA_V_GAMEMODE) == 8) return 0;
    for (int i = 0; i < 2; i++)
        if (sceneskip_fnv(0x8C000000u | g_skip_movie_sig[i].off, 16) != g_skip_movie_sig[i].fnv) return 0;
    return 1;
}

static int listed(const u16 *l, s32 ev) {
    for (; *l != 0xFFFFu; l++)
        if ((s32)*l == ev) return 1;
    return 0;
}
/* a proven row of this event for the character playing, its window hashing as listed and its context matching the
 * saved state now (at the registration: the scene begins); else the first context byte that differs, of the first
 * row whose window matched, goes to S.ctx_addr */
static int proven_now(s32 ev) {
    u32 ch = sa_rd16(SA_V_CHAR);
    S.ctx_addr = 0;
    for (const SkipProven *p = g_skip_proven; p->ev != 0xFFFFu; p++) {
        if ((s32)p->ev != ev || p->chr != ch || !p->win || sceneskip_fnv(sa_rd32(SK_DESC), p->win) != p->hash) continue;
        u16 i = 0;
        while (i < p->nctx && (u8)sa_rd8(p->ctx[i].addr) == p->ctx[i].val) i++;
        if (i == p->nctx) {
            S.ctx_addr = 0;
            return 1;
        }
        if (!S.ctx_addr) {
            S.ctx_addr = p->ctx[i].addr;
            S.ctx_have = (u8)sa_rd8(p->ctx[i].addr);
            S.ctx_want = p->ctx[i].val;
        }
    }
    return 0;
}

/* the scene's start task (SK_STARTTASK) is in one of the task lists */
static int start_task(void) {
    for (u32 l = 0; l < 8; l++) {
        u32 t = sa_rd32(SK_TASKS + l * 4);
        for (u32 g = 0; t && (t & 0x1C000000u) == 0x0C000000u && g < SK_TASKS_MAX; g++) {
            if (sa_rd32(t + 16) == SK_STARTTASK) return 1;
            t = sa_rd32(t);
        }
    }
    return 0;
}
static const SkipRepair *repair_row(s32 ev) {
    for (const SkipRepair *r = g_skip_repair; r->ev != 0xFFFFu; r++)
        if ((s32)r->ev == ev) return r;
    return NULL;
}

/* The session allows this kind (and scene) at all: the rows, the closed-card rule, the proven list (an open card:
 * the running event's proven row, character and window checked at its registration) */
/* the story movie playing now is open on an open card (its file index, g_skip_movies_open) */
static int movie_open(void) {
    u32 i = sa_rd32(SK_MV_FILE);
    return i < 16 && (g_skip_movies_open >> i & 1u);
}
static int allowed(int kind, s32 ev, int closed) {
    if (kind == SKIP_MOVIE) return S.row_movie && (closed || movie_open());
    return S.row_scene && (closed || (ev == S.ev && S.proven));
}

/* the story, not attract mode */
static int story(int scene) {
    u32 mode = sa_rd32(SA_V_GAMEMODE);
    if (!S.latch || sa_rd32(SA_V_DEMO)) return 0;
    return scene ? (mode == 4 || mode == 5) : 1;
}

int sceneskip_possible(int closed) {
    if (!S.live) return SKIP_NONE;
    if (S.movie) {
        u32 st = sa_rd32(SK_MV_STATE);
        return allowed(SKIP_MOVIE, -1, closed) && story(0) && st <= 1 && !S.movie_done ? SKIP_MOVIE : SKIP_NONE;
    }
    if (S.ev < 0 || S.done_ev == S.ev || listed(g_skip_denied, S.ev) || S.verdict == 0) return SKIP_NONE;
    const SkipRepair *r = repair_row(S.ev);
    if (r && !r->win) return SKIP_NONE; /* a repair row not measured yet: the scene plays to the end */
    return allowed(SKIP_SCENE, S.ev, closed) && story(1) ? SKIP_SCENE : SKIP_NONE;
}

static void take(u32 frame, int kind) {
    S.pend = kind;
    S.pend_ev = kind == SKIP_SCENE ? S.ev : -1;
    S.pend_frame = frame;
    S.pend_ctx = S.ctx;
    S.settle = SKIP_SETTLE;
    S.cam_n = 0;
    S.wait_why = "none";
    S.st.presses++;
    if (kind == SKIP_SCENE) out("skip: frame %u press scene EV%04X", (unsigned)frame, (unsigned)S.ev);
    else out("skip: frame %u press movie", (unsigned)frame);
}

void sceneskip_request(u32 frame, int closed) {
    if (!S.live || S.pend) return;
    int k = sceneskip_possible(closed);
    if (k) take(frame, k);
}

void sceneskip_input(u32 frame, DcInput *in, int select_held, int closed, int pad_presses) {
    if (!S.live) return;
    if (S.neutral && ++S.neutral_n > SKIP_NEUTRAL_MAX) { /* a skipped scene that does not end: the pad again */
        S.neutral = 0;
        out("skip: frame %u neutral pad ended after %u fields", (unsigned)frame, (unsigned)SKIP_NEUTRAL_MAX);
    }
    if (S.neutral) { /* the skipped scene is ending: the pad the game ignores while watching */
        memset(in, 0, sizeof *in);
        S.prev = 0;
        return;
    }
    if (S.pend && select_held) {
        S.pend = SKIP_NONE;
        S.mask_ctx = 0; /* the press is spent: the buttons are kept from the game only until released */
        out("skip: frame %u refused select", (unsigned)frame);
    }
    const u16 reset = DC_BTN_A | DC_BTN_B | DC_BTN_X;
    const u32 here = S.mctx + 1; /* this scene or movie, or the play between them (0: none seen) */
    int k = sceneskip_possible(closed);
    u16 btns = k == SKIP_MOVIE ? (u16)(DC_BTN_START | DC_BTN_A) : (u16)DC_BTN_START;
    u16 held = in->buttons & btns;
    if ((in->buttons & reset) == reset) { /* the reset combination reaches the game whole */
        S.prev = held;
        S.mask = 0;
        return;
    }
    if (k && !held) S.ctx_up = here; /* seen up since this scene or movie began */
    /* the note: START pressed in a scene or movie a temporary save could skip, closed on this card; once per scene or
     * movie, nothing kept from the game */
    if (pad_presses && !closed && !k && !select_held && (held & ~S.prev & DC_BTN_START) && S.note_ctx != here) {
        int any = sceneskip_possible(1);
        if (any) {
            S.note_ctx = here;
            S.note_kind = any;
            S.note_n++;
            if (any == SKIP_SCENE && S.ctx_addr)
                out("skip: frame %u not open on the player's own save: scene EV%04X (saved byte %08X is %02X, the "
                    "proof had %02X)", (unsigned)frame, (unsigned)S.ev, (unsigned)S.ctx_addr, (unsigned)S.ctx_have,
                    (unsigned)S.ctx_want);
            else if (any == SKIP_SCENE)
                out("skip: frame %u not open on the player's own save: scene EV%04X", (unsigned)frame, (unsigned)S.ev);
            else
                out("skip: frame %u not open on the player's own save: movie file %d", (unsigned)frame,
                    (int)sa_rd32(SK_MV_FILE));
        }
    }
    if (pad_presses && k && !S.pend && !select_held && (held & ~S.prev) && S.ctx_up == here &&
        !(S.mask && S.mask_ctx == here)) {
        take(frame, k);
        S.mask = btns;
        S.mask_ctx = here;
    }
    S.prev = held;
    if (S.mask) {
        if (S.mask_ctx != here) S.mask &= in->buttons; /* spent or ended: kept from the game until released */
        in->buttons &= (u16)~S.mask;
    }
}

int sceneskip_frame_words(u32 t, u32 top, u32 entry, const SkipCpu *c, u32 *addr, u32 *val) {
    int n = 0;
    u32 p = top;
#define SKW(v) do { p -= 4; addr[n] = p; val[n] = (v); n++; } while (0)
    SKW(SK_THREXIT);
    SKW(SK_ENDFN);
    SKW(c->gbr);
    SKW(c->mach);
    SKW(c->macl);
    p -= 28; /* r14-r8: left as they are */
    SKW(entry);
    SKW(c->fr15);
    SKW(c->fr14);
    SKW(c->fr13);
    SKW(c->fr12);
#undef SKW
    addr[n] = t + 16;
    val[n] = p; /* top - 68 */
    n++;
    return n;
}

static void poke(u32 frame, u32 a, int size, u32 v, const char *why) {
    u32 old = sa_rd(a, size);
    out("poke: frame %u w%d %08X %0*X old %0*X req 0 %s", (unsigned)frame, size * 8, (unsigned)a, size * 2,
        (unsigned)v, size * 2, (unsigned)old, why);
    sa_write(a, size, v);
}

static void drop(u32 frame, const char *why) {
    out("skip: frame %u refused %s", (unsigned)frame, why);
    S.pend = SKIP_NONE;
    S.mask_ctx = 0; /* a new press may be taken; the buttons held now are kept from the game until released */
    S.st.refused++;
}

/* the movie request: 1 done or dropped, 0 waits */
static int try_movie(u32 frame, int closed, int room) {
    if (!S.movie) { drop(frame, "scene-changed"); return 1; }
    if (!story(0)) { drop(frame, "not-story"); return 1; }
    if (!allowed(SKIP_MOVIE, -1, closed)) { drop(frame, "not-listed"); return 1; }
    u32 st = sa_rd32(SK_MV_STATE);
    if (st >= 2) { drop(frame, "ending"); return 1; }
    if (!room) { S.wait_why = "log"; return 0; }
    if (st == 0) { S.wait_why = "starting"; return 0; }
    if (!guard_ok(frame, closed)) return 1;
    if (S.fence) S.fence(1); /* every queued picture lands; each later one is waited for until the movie has gone */
    S.fenced = 1;
    out("skip: frame %u movie", (unsigned)frame);
    poke(frame, SK_MV_STATE, 4, 4, "movie_skip:stop");
    S.pend = SKIP_NONE;
    S.movie_done = 1;
    S.st.movies++;
    S.st.last_frame = frame;
    S.st.last_kind = SKIP_MOVIE;
    S.st.last_ev = -1;
    return 1;
}

/* 1 while a cut would leave the level's camera without a place (SK_CAMSTART) */
static int cam_bare(void) {
    u32 reg = sa_rd32(SK_CAMREGIONS), modes = sa_rd32(SK_CAMMODES);
    if (sa_rd32(SK_CAMFRAMES) > SK_CAMSTART || (reg & 0x1C000000u) != 0x0C000000u ||
        (modes & 0x1C000000u) != 0x0C000000u)
        return 0;
    return sa_rd32(modes + sa_rd8(reg) * 16u + 12) != 0;
}

/* the scene request: 1 done or dropped, 0 waits */
static int try_scene(u32 frame, const SkipCpu *c, int closed, int busy, int room) {
    s32 ev = S.ev;
    if (ev != S.pend_ev || ev < 0) { drop(frame, "scene-changed"); return 1; }
    if (!story(1)) { drop(frame, "not-story"); return 1; }
    if (!allowed(SKIP_SCENE, ev, closed)) { drop(frame, "not-listed"); return 1; }
    if (listed(g_skip_denied, ev)) { drop(frame, "not-skippable"); return 1; }
    if (S.verdict == 0) { drop(frame, "other-code"); return 1; }
    /* a press in the scene's start-up: kept while the scene's start task runs (it would write the event flag 0 after
     * the end function's 1), the level is in its start (a cut there puts the stage's exit off by about 200 fields,
     * and gives the player control meanwhile) or the level's camera would be left without a place (cam_bare); the
     * wait does not count towards SKIP_WAIT_MAX. Only the camera's has an end of its own: a camera that stands still
     * must not hold a press */
    if (S.defer && (sa_rd16(SA_V_LSTATE) == SK_LSTATE_START || start_task() ||
                    (cam_bare() && S.cam_n++ < SKIP_CAM_MAX))) {
        S.wait_why = "start";
        S.pend_frame = frame;
        return 0;
    }
    if (busy) { S.wait_why = "warp"; return 0; }
    if (sa_rd32(SA_V_VMS_SAVE)) { S.wait_why = "card"; return 0; }
    if (!room) { S.wait_why = "log"; return 0; }
    u32 h = sa_rd32(SK_HANDLE);
    if (!h) { S.wait_why = "registration"; return 0; }
    if (h != SK_DESC || !S.reg) { drop(frame, "stale-registration"); return 1; }
    if (S.verdict < 0 && repair_row(ev)) { S.wait_why = "code"; return 0; } /* the row's verdict comes with it */
    u32 t = sa_rd32(SK_DESC + 4);
    if (!t || (t & 0x1C000000u) != 0x0C000000u) { S.wait_why = "thread"; return 0; }
    u32 tst = sa_rd32(t + 32);
    if (tst == 2) { drop(frame, "ending"); return 1; }
    if (tst != 1) { S.wait_why = "thread-state"; return 0; }
    if (S.done_ev == ev && S.done_thr == t) { S.pend = SKIP_NONE; return 1; }
    u32 top = sa_rd32(t + 20), sp = sa_rd32(t + 16);
    if (phys(sa_rd32(SK_CURTHR)) == phys(t) || (phys(c->r15) >= phys(t) && phys(c->r15) <= phys(top)) ||
        (phys(c->pc) >= phys(SK_THRLIB_LO) && phys(c->pc) < phys(SK_THRLIB_HI))) {
        S.wait_why = "running";
        return 0;
    }
    if (c->gbr != SK_GBR) { S.wait_why = "gbr"; return 0; }
    if ((top & 0x1C000000u) != 0x0C000000u || phys(sp) + 64 > phys(top) ||
        phys(sa_rd32(sp + 60)) != phys(SK_FRAMEWAIT)) {
        S.wait_why = "not-parked";
        return 0;
    }
    u32 addr[11], val[11];
    int n = sceneskip_frame_words(t, top, sa_rd32(SK_DESC), c, addr, val);
    const SkipRepair *r = repair_row(ev);
    /* the allow list (design 1.1): the frame below the top, T+16 and the flag bytes, the frame clear of the thread */
    int okw = n == 11 && phys(top) >= SK_FRAME_BYTES && addr[n - 1] == t + 16 &&
              (phys(top) <= phys(t) || phys(top) - SK_FRAME_BYTES >= phys(t) + 36u) && (!r || r->flag < 512u);
    for (int i = 0; okw && i < n - 1; i++)
        okw = !(addr[i] & 3) && phys(addr[i]) >= phys(top) - SK_FRAME_BYTES && phys(addr[i]) < phys(top);
    if (!okw) {
        out("skip: frame %u bug: a write outside the allow list (thread %08X top %08X)", (unsigned)frame, (unsigned)t,
            (unsigned)top);
        drop(frame, "bug");
        return 1;
    }
    if (!guard_ok(frame, closed)) return 1;
    out("skip: frame %u scene EV%04X char %u thread %08X top %08X sp %08X oldsp %08X pokes %d", (unsigned)frame,
        (unsigned)ev, (unsigned)sa_rd16(SA_V_CHAR), (unsigned)t, (unsigned)top, (unsigned)val[n - 1], (unsigned)sp,
        n + (r ? 1 : 0));
    for (int i = 0; i < n; i++) poke(frame, addr[i], 4, val[i], i == n - 1 ? "scene_skip:sp" : "scene_skip:frame");
    if (r) {
        char why[32];
        u32 fa = SA_V_EVFLAGS + r->flag;
        snprintf(why, sizeof why, "scene_skip:flag_%02X", (unsigned)r->flag);
        poke(frame, fa, 1, r->op ? (sa_rd8(fa) | r->val) : r->val, why);
    }
    S.pend = SKIP_NONE;
    S.done_ev = ev;
    S.done_thr = t;
    S.neutral = 1;
    S.neutral_n = 0;
    S.neutral_ev = ev;
    S.st.scenes++;
    S.st.last_frame = frame;
    S.st.last_kind = SKIP_SCENE;
    S.st.last_ev = ev;
    return 1;
}

void sceneskip_replay_stop(void) {
    if (S.fence) S.fence(1);
    S.fenced = 1;
}

void sceneskip_boundary(u32 frame, const SkipCpu *cpu, int closed, int busy, int room) {
    u32 mode = sa_rd32(SA_V_GAMEMODE);
    /* The story start: its game mode 0x10 or its recap 0x11 at a boundary, or a story's level (4, 5) straight after the
     * title with no attract demo: on the console 0x10 can pass inside one field (the title's Adventure, then the level
     * at the next boundary), as it does for the warp machine (warp.c: progress is the game taking the write) */
    if (mode == 0x10 || mode == 0x11) S.latch = 1;
    else if ((mode == 4 || mode == 5) && (S.pmode == 0xA || S.pmode == 0xB) && !sa_rd32(SA_V_DEMO)) S.latch = 1;
    else if (mode == 1 || mode == 8 || mode == 0xA || mode == 0xB) S.latch = 0;
    S.pmode = mode;
    s32 ev = (s32)sa_rd32(SA_V_EVENT);
    u32 h = sa_rd32(SK_HANDLE);
    int mv = sceneskip_movie_on();
    if (ev != S.ev) {
        S.ev = ev;
        S.reg = 0;
        S.verdict = -1;
        S.proven = 0;
        S.ctx_addr = 0;
        S.mctx++; /* a scene began or ended: a mask of the scene before becomes "until released" */
        if (ev >= 0) S.ctx++;
        if (S.done_ev >= 0 && S.done_ev != ev) S.done_ev = -1;
    }
    if (S.neutral && ev != S.neutral_ev) S.neutral = 0; /* the event changed: the player's pad again */
    if (ev >= 0 && h == SK_DESC && S.handle == 0 && !S.reg) {
        S.reg = 1;
        const SkipRepair *r = repair_row(ev);
        if (r) S.verdict = r->win && sceneskip_fnv(sa_rd32(SK_DESC), r->win) == r->hash;
        S.proven = proven_now(ev);
    }
    S.handle = h;
    if (mv != S.movie) {
        S.movie = mv;
        S.mctx++;
        if (mv) S.ctx++;
        else {
            S.movie_done = 0;
            if (S.fenced) {
                S.fenced = 0;
                if (S.fence) S.fence(0);
            }
        }
    }
    if (!S.live || !S.pend) return;
    if (S.settle > 0) { /* SELECT must stay up for the fields after the press */
        S.settle--;
        return;
    }
    int done = S.pend == SKIP_MOVIE ? try_movie(frame, closed, room) : try_scene(frame, cpu, closed, busy, room);
    if (!done && frame - S.pend_frame >= SKIP_WAIT_MAX) {
        char b[48];
        snprintf(b, sizeof b, "timeout %s", S.wait_why ? S.wait_why : "none");
        drop(frame, b);
    }
}

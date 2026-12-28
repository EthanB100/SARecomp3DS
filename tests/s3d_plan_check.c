/* Check of the top screen's decisions (source/platform/3ds/s3d_plan.h; host only, no game data).
 *
 * 1. The start's decision "3D possible": every combination of its inputs against the rule written out here once more,
 *    plus the cases the rule exists for.
 *      - the 2DS family (a model read of 3, the original 2DS, or 5, the New 2DS XL) never arms, whatever else;
 *      - stereo=0 without a forced strength: never;
 *      - supersampling on: armed beside it (the test key ssaa3d=1, the default); with ssaa3d=0 never (the earlier rule);
 *      - a build without raw commands: never;
 *      - the guard is asked only when everything else says yes, and its "stopped" says no;
 *      - a model that could not be read never arms (it may be a 2DS), and no text mentions 3D there;
 *    and the Supersampling row's help (s3d_help_ssaa) says what the decision does for every state.
 * 2. How each picture is shown (s3d_show): target, scale and mode, for every start and every kind of picture, against
 *    the table written out here; the scale a build is made for against the target it is drawn on.
 * 3. The screen itself: a model of libctru's and citro3d's double buffering (the mode byte read at the swap, the swap
 *    after the graphics chip's copy, the screen taking the presented buffer at the next vertical blank, a swap missed
 *    after a hang) runs the app's order of steps (pvr_c3d.c) with these functions over slider sequences, every start,
 *    pauses with and without a redraw, a picture shown again, a hang at any moment, the console at the end: the buffer
 *    the screen reads always holds a picture laid out for the mode it reads it in.
 * 4. The hold at the slider's bottom end (s3d_dwell).
 * 5. 800 dots or 400 (s3d_top800): every model and an unread one, a console and an emulator, the game and the hardware
 *    test, with and without a line top800 in the config; and that the log's word names the rule that decided.
 * 6. The full strength in force (s3d_full_step, core/video/pvr_s3d.h pvr_s3d_full): with the slider down it is the start's
 *    and the sides are the narrow ones, always; over random slider moves, sending and showing, no picture is shown above
 *    the strength it was cut for, none of a higher strength was sent with the narrow sides, the wide sides are asked for
 *    only near and above 15 px, and what the slider needs is in force two pictures later at the latest.
 * Exit code: 1 if any check failed. */
#include <stdio.h>
#include <string.h>
#include "platform/3ds/s3d_plan.h"
#include "core/video/pvr_s3d.h"

static int g_fail, g_checks;
#define CHECK(c, ...)                                                                                                  \
    do {                                                                                                               \
        g_checks++;                                                                                                    \
        if (!(c)) {                                                                                                    \
            g_fail++;                                                                                                  \
            if (g_fail <= 40) {                                                                                        \
                printf("FAIL line %d: ", __LINE__);                                                                   \
                printf(__VA_ARGS__);                                                                                   \
                printf("\n");                                                                                          \
            }                                                                                                          \
        }                                                                                                              \
    } while (0)

/* ---- 1. the start's decision ------------------------------------------------------------------------------------- */

/* the rule, written out again from the header's comment (not from its code) */
static int want(const S3dPlanIn *in) {
    if (!in->model_read) return S3D_PLAN_NO_MODEL;
    const int no_screen = in->model == 3 || in->model == 5;
    if (no_screen) return S3D_PLAN_NO_SCREEN;
    if (in->stereo == 0 && in->force == 0) return S3D_PLAN_OFF;
    if (in->ssaa && !in->ssaa3d) return S3D_PLAN_SSAA;
    if (!in->raw_cmds) return S3D_PLAN_NO_RAW;
    switch (in->guard) {
    case S3D_GUARD_UNREAD: return S3D_PLAN_ASK_GUARD;
    case S3D_GUARD_STOPPED: return S3D_PLAN_STOPPED;
    default: return S3D_PLAN_YES;
    }
}

static int g_all, g_yes;

static void check_plan(void) {
    for (int mr = 0; mr < 2; mr++)
        for (unsigned m = 0; m <= 7; m++)
            for (int ss = 0; ss < 2; ss++)
                for (int raw = 0; raw < 2; raw++)
                    for (int st = 0; st < 2; st++)
                        for (int f = 0; f < 2; f++)
                            for (int g = S3D_GUARD_UNREAD; g <= S3D_GUARD_STOPPED; g++)
                                for (int s3 = 0; s3 < 2; s3++) {
                                    S3dPlanIn in = {mr, mr ? m : 0xFFu, ss, raw, st, f, g, s3};
                                    const int p = s3d_plan(&in);
                                    g_all++;
                                    g_yes += p == S3D_PLAN_YES;
                                    CHECK(p == want(&in), "model_read %d model %u ssaa %d raw %d stereo %d force %d "
                                          "guard %d ssaa3d %d: %s, wanted %s", mr, m, ss, raw, st, f, g, s3,
                                          s3d_plan_name(p), s3d_plan_name(want(&in)));
                                    /* the properties the rule exists for, each on its own */
                                    if (p == S3D_PLAN_YES || p == S3D_PLAN_ASK_GUARD) {
                                        CHECK(mr, "an unread model arms");
                                        CHECK(!(m == 3 || m == 5), "a 2DS arms (model %u)", m);
                                        CHECK(!ss || s3, "3D with supersampling on and ssaa3d=0");
                                        CHECK(raw, "3D without raw commands");
                                        CHECK(st || f, "3D with stereo=0");
                                    }
                                    if (p == S3D_PLAN_YES) CHECK(g == S3D_GUARD_GO, "3D without the guard's go");
                                    if (g != S3D_GUARD_UNREAD) {
                                        /* the guard is read only after an ASK: the same inputs unread must ask */
                                        S3dPlanIn u = in;
                                        u.guard = S3D_GUARD_UNREAD;
                                        const int pu = s3d_plan(&u);
                                        if (p == S3D_PLAN_YES || p == S3D_PLAN_STOPPED)
                                            CHECK(pu == S3D_PLAN_ASK_GUARD, "the guard's verdict used without asking");
                                        else CHECK(pu == p, "the guard changed a decision it was not asked for");
                                    }
                                    /* the help's rule against the decision: the Supersampling row mentions the slider
                                     * only where a start can show 3D, and its sentence is what its On does */
                                    if (g == S3D_GUARD_GO) {
                                        const int can = s3d_can3d(mr, mr ? m : 0xFFu, raw, st, f, 0);
                                        S3dPlanIn so = in;
                                        so.ssaa = 1;
                                        const int on_arms = s3d_plan(&so) == S3D_PLAN_YES;
                                        const int hs = s3d_help_ssaa(can, s3);
                                        CHECK((hs == S3D_HELP_SSAA_PLAIN) == on_arms, "ssaa help %d, but ssaa on arms %d", hs,
                                              on_arms);
                                        CHECK((hs == S3D_HELP_SSAA_NO3D) == (can && !on_arms),
                                              "ssaa help %d: 'the slider does nothing' wrong (arms %d)", hs, on_arms);
                                        CHECK(!can || (mr && m != 3 && m != 5), "a 2DS or an unread model mentions 3D");
                                    }
                                }
    /* the named cases: model_read, model, ssaa, raw_cmds, stereo, force, guard, ssaa3d */
    S3dPlanIn n3 = {1, 2, 0, 1, 1, 0, S3D_GUARD_GO, 1}; /* a New 3DS, the defaults */
    CHECK(s3d_plan(&n3) == S3D_PLAN_YES, "a New 3DS with the defaults does not arm");
    S3dPlanIn un = {0, 0xFF, 0, 1, 1, 0, S3D_GUARD_GO, 1}; /* the model unread */
    CHECK(s3d_plan(&un) == S3D_PLAN_NO_MODEL, "an unread model: %s (the rule: no 3D)", s3d_plan_name(s3d_plan(&un)));
    un.force = 1;
    CHECK(s3d_plan(&un) == S3D_PLAN_NO_MODEL, "an unread model with a forced strength arms");
    S3dPlanIn o2 = {1, 3, 0, 1, 1, 1, S3D_GUARD_GO, 1};
    CHECK(s3d_plan(&o2) == S3D_PLAN_NO_SCREEN, "the original 2DS with a forced strength: %s", s3d_plan_name(s3d_plan(&o2)));
    S3dPlanIn n2 = {1, 5, 0, 1, 1, 0, S3D_GUARD_GO, 1};
    CHECK(s3d_plan(&n2) == S3D_PLAN_NO_SCREEN, "the New 2DS XL: %s", s3d_plan_name(s3d_plan(&n2)));
    S3dPlanIn sa = {1, 4, 1, 1, 1, 0, S3D_GUARD_GO, 0};
    CHECK(s3d_plan(&sa) == S3D_PLAN_SSAA, "supersampling with ssaa3d=0: %s", s3d_plan_name(s3d_plan(&sa)));
    sa.ssaa3d = 1;
    CHECK(s3d_plan(&sa) == S3D_PLAN_YES, "supersampling with ssaa3d=1 (the default) does not arm");
    sa.guard = S3D_GUARD_UNREAD;
    CHECK(s3d_plan(&sa) == S3D_PLAN_ASK_GUARD, "supersampling with ssaa3d=1: the guard not asked");
    S3dPlanIn fo = {1, 0, 0, 1, 0, 1, S3D_GUARD_GO, 1};
    CHECK(s3d_plan(&fo) == S3D_PLAN_YES, "stereo=0 with a forced strength (the hardware test's key) does not arm");
    /* the texts' rule (s3d_model_3d: whether Settings may mention 3D or the slider), over the model values 0 to 5 and
     * an unread model: only the two 2DS models (read) are without 3D, and it agrees with the decision's first rule */
    {
        static const int has3d[6] = {1, 1, 1, 0, 1, 0}; /* Old 3DS, Old 3DS XL, New 3DS, Old 2DS, New 3DS XL, New 2DS XL */
        for (unsigned m = 0; m < 6; m++) {
            CHECK(s3d_model_3d(1, m) == has3d[m], "model %u: texts say %s 3D", m, s3d_model_3d(1, m) ? "with" : "without");
            S3dPlanIn t = {1, m, 0, 1, 1, 1, S3D_GUARD_GO, 1};
            CHECK((s3d_plan(&t) != S3D_PLAN_NO_SCREEN) == has3d[m], "model %u: the decision and the texts disagree", m);
        }
        CHECK(s3d_model_3d(0, 0xFFu) == 0 && s3d_model_3d(0, 2) == 0 && s3d_model_3d(0, 3) == 0,
              "an unread model is treated as a 3D console (the texts would mention the slider)");
        CHECK(s3d_can3d(0, 0xFFu, 1, 1, 1, 0) == 0, "an unread model: the texts mention 3D");
        CHECK(s3d_can3d(1, 2, 1, 1, 0, 1) == 0, "a lasting stop of the guard: the texts mention 3D");
        CHECK(s3d_can3d(1, 2, 1, 1, 0, 0) == 1, "a New 3DS: the texts do not mention 3D");
    }
    for (int p = 0; p <= S3D_PLAN_NO_MODEL; p++) CHECK(strcmp(s3d_plan_name(p), "?") != 0, "plan %d has no name", p);
    CHECK(TOP_MODE_PLAIN == 0, "the plain mode is not libctru's start (0)");
}

/* ---- 2. how each picture is shown -------------------------------------------------------------------------------- */

/* A start as pvr_c3d_init leaves it: the plain eye exists exactly when it is armed and needs one. A target that could
 * not be made: no 800 columns -> top800 0; no eyes -> armed 0 (pvr_c3d.c s3d_unmake). */
static S3dTop start_of(int ssaa, int top800, int armed) {
    S3dTop t = {ssaa, top800, armed && s3d_need_eye(ssaa, top800), armed};
    return t;
}

/* the level bias a flat picture gets on a target of this scale, as pvr_c3d.c pic_flat_lod's ratio (its larger one);
 * w x h the frame, tw the picture's width in dots (400, or 320 in 4:3) */
static double bias_ratio(int w, int h, int tw, S3dScale s) {
    const double rx = (double)w / (tw * s.sx), ry = (double)h / (240 * s.sy);
    const double r = rx > ry ? rx : ry;
    return r > 1.0 ? r : 1.0;
}

static void check_show(void) {
    for (int ss = 0; ss < 2; ss++)
        for (int w8 = 0; w8 < 2; w8++)
            for (int armed = 0; armed < 2; armed++) {
                const S3dTop t = start_of(ss, w8, armed);
                CHECK(t.eye == (armed && (ss || w8)), "ssaa %d top800 %d armed %d: eye %d", ss, w8, armed, t.eye);
                for (int fb = 0; fb < 2; fb++)
                    for (int s3d = 0; s3d <= armed; s3d++) /* a render is classified only while armed */
                        for (int on = 0; on <= armed; on++) { /* the strength is 0 unless armed */
                            const S3dShow w = s3d_show(&t, fb, s3d, on);
                            const int pair = armed && !fb && s3d && on;
                            /* the table, row by row */
                            int eye, mode;
                            if (fb || !s3d) { /* flat */
                                eye = 0;
                                mode = w8 ? TOP_MODE_WIDE : on ? TOP_MODE_3D : TOP_MODE_PLAIN;
                            } else if (on) { /* built for 3D, the strength on: a pair, or one eye for both */
                                eye = ss || w8;
                                mode = TOP_MODE_3D;
                            } else if (w8 && !ss) { /* the slider went down: at 800 dots at once */
                                eye = 0;
                                mode = TOP_MODE_WIDE;
                            } else { /* ... with supersampling, or at 400 dots: the plain eye, 2D */
                                eye = ss;
                                mode = TOP_MODE_PLAIN;
                            }
                            CHECK(w.on_eye == eye && w.mode == mode,
                                  "ssaa %d top800 %d armed %d, view %d built3d %d on %d: eye %d mode %d, wanted %d %d", ss,
                                  w8, armed, fb, s3d, on, w.on_eye, w.mode, eye, mode);
                            /* the properties, each on its own */
                            CHECK(!w.on_eye || t.eye, "a picture on an eye that does not exist");
                            CHECK((w.mode == TOP_MODE_WIDE) == (w8 && !w.on_eye),
                                  "the wide mode is not exactly the 800-dot target's");
                            CHECK(!pair || (w.mode == TOP_MODE_3D && w.sc.sx == 1 && w.sc.sy == 1 && w.on_eye == t.eye),
                                  "a pair: mode %d scale %dx%d eye %d", w.mode, w.sc.sx, w.sc.sy, w.on_eye);
                            CHECK(w.mode != TOP_MODE_3D || armed, "3D mode in a start that is not armed");
                            CHECK(!on || !s3d || fb || w.mode == TOP_MODE_3D, "a 3D build with the slider up leaves 3D mode");
                            CHECK(w.sc.sx == (w.on_eye ? 1 : ss || w8 ? 2 : 1) && w.sc.sy == (!w.on_eye && ss ? 2 : 1),
                                  "scale %dx%d on the %s target", w.sc.sx, w.sc.sy, w.on_eye ? "eye" : "flat");
                            if (!armed && !w8) CHECK(!w.on_eye && w.mode == TOP_MODE_PLAIN, "not armed, 400 dots: not as ever");
                            /* the scale the build was made for (at its post) against the target it is drawn on: the same
                             * target, or one that gives its flat pictures the same level bias (both picture shapes) */
                            if (!fb) {
                                const S3dScale b = s3d_scale(ss, w8, s3d);
                                const int same = b.sx == w.sc.sx && b.sy == w.sc.sy;
                                CHECK(same || (bias_ratio(640, 480, 400, b) == bias_ratio(640, 480, 400, w.sc) &&
                                               bias_ratio(640, 480, 320, b) == bias_ratio(640, 480, 320, w.sc)),
                                      "ssaa %d top800 %d built3d %d on %d: built for %dx%d, drawn at %dx%d", ss, w8, s3d, on,
                                      b.sx, b.sy, w.sc.sx, w.sc.sy);
                                if (!s3d) CHECK(same, "a flat build is drawn on another target than its own");
                                if (pair) CHECK(same, "a pair is drawn on another target than its build's");
                            }
                        }
                if (!armed) /* whatever it is told, a start without 3D shows every picture on the flat target, never in 3D */
                    for (int k = 0; k < 8; k++) {
                        const S3dShow w = s3d_show(&t, k & 1, k >> 1 & 1, k >> 2 & 1);
                        CHECK(!w.on_eye && w.mode == (w8 ? TOP_MODE_WIDE : TOP_MODE_PLAIN), "not armed: eye %d mode %d", w.on_eye,
                              w.mode);
                    }
                const S3dShow l = s3d_show_left(&t);
                CHECK(l.mode == TOP_MODE_PLAIN && l.on_eye == t.eye && l.sc.sx == 1 && l.sc.sy == 1,
                      "a pair's left eye kept: mode %d eye %d", l.mode, l.on_eye);
            }
    for (int a = 0; a < 3; a++)
        for (int b = 0; b < 3; b++)
            CHECK(s3d_lcd_wait(a, b) == ((a == TOP_MODE_WIDE) ^ (b == TOP_MODE_WIDE)), "wait %d -> %d", a, b);
    CHECK(s3d_still_mode(TOP_MODE_WIDE) == TOP_MODE_WIDE && s3d_still_mode(TOP_MODE_3D) == TOP_MODE_PLAIN &&
              s3d_still_mode(TOP_MODE_PLAIN) == TOP_MODE_PLAIN, "the console's mode");
}

/* ---- 3. the screen ------------------------------------------------------------------------------------------------ */

/* What each half of a framebuffer holds. 800 columns fill both halves; a picture of 400 columns, or a pair's left eye,
 * fills the first and leaves the second as it was; a pair's right eye fills the second. Black is right in every mode. */
enum { HALF_BLACK, HALF_800, HALF_400 };
enum { PIC_800, PIC_400, PIC_PAIR }; /* the pictures the chip copies */

typedef struct {
    int lo, hi, id_lo, id_hi; /* the halves, and the number of the picture each is from */
} Fb;

typedef struct {
    Fb fb[2];
    int cur;                  /* the buffer presented last; the other one is the back buffer */
    int byte;                 /* libctru's gfxTopMode */
    int pend, pend_mode, pend_right; /* a presented buffer the screen has not taken yet (gspIsPresentPending) */
    int lcd, lcd_mode, lcd_right;    /* what the screen reads: buffer, mode, a right eye of its own */
    int busy, copy, need_swap, pair; /* the frame on the graphics chip: its copy still to come, its swap */
    int hung;                 /* the last frame was given up (gpu_kick_queue) */
    int copy_in, copy_id;     /* PIC_*, and its number */
    int filled[2];            /* the app's record: the mode of the picture last put into each buffer (pvr_c3d.c) */
    int made, changes, waits; /* pictures made, changes of the byte, waits for the screen */
    unsigned long ms;
} Scr;

static S3dTop g_t;
static const char *g_where = "";

static void scr_ok(const Scr *s) {
    const Fb *f = &s->fb[s->lcd];
    int good;
    if (s->lcd_mode == TOP_MODE_WIDE) good = f->lo != HALF_400 && f->hi != HALF_400;
    else good = f->lo != HALF_800 && (s->lcd_mode != TOP_MODE_3D || !s->lcd_right || f->hi != HALF_800);
    CHECK(good, "%s: ssaa %d top800 %d armed %d: the screen reads halves %d %d in mode %d (right eye %d)", g_where, g_t.ssaa,
          g_t.top800, g_t.armed, f->lo, f->hi, s->lcd_mode, s->lcd_right);
}

static void vblank(Scr *s) { /* the screen takes the presented buffer, whole */
    if (s->pend) {
        s->lcd = s->cur;
        s->lcd_mode = s->pend_mode;
        s->lcd_right = s->pend_right;
        s->pend = 0;
    }
    s->ms += 17;
    scr_ok(s);
}

static void swap(Scr *s, int has_right) { /* gfxPresentFramebuffer: the byte is read here */
    s->cur ^= 1;
    s->pend = 1;
    s->pend_mode = s->byte;
    s->pend_right = s->byte == TOP_MODE_3D && has_right;
}

static void chip_copies(Scr *s) { /* the display transfer into the back buffer, at once visible if the screen reads it */
    if (!s->copy) return;
    Fb *f = &s->fb[s->cur ^ 1];
    f->lo = s->copy_in == PIC_800 ? HALF_800 : HALF_400;
    f->id_lo = s->copy_id;
    if (s->copy_in != PIC_400) {
        f->hi = f->lo;
        f->id_hi = s->copy_id;
    }
    s->copy = 0;
    scr_ok(s);
}

static void chip_ends(Scr *s) { /* the queue is done: citro3d's callback swaps */
    if (!s->busy) return;
    chip_copies(s);
    if (s->need_swap) swap(s, s->pair);
    s->need_swap = s->pair = s->busy = 0;
}

static void chip_hangs(Scr *s, int copied) { /* the GPU wait's recovery (gpu_kick_queue): no callback, the swap is missed */
    if (!s->busy) return;
    if (copied) chip_copies(s);
    s->copy = s->busy = 0; /* need_swap stays: the next frame's end swaps, also a frame without a top picture */
    s->hung = 1;
}

static void frame_begin(Scr *s) { /* C3D_FrameBegin returns when the queue is done */
    chip_ends(s);
    if (s->hung) { /* pvr_c3d.c top_fb_lost: whether the given-up frame's copy was made is not known */
        s->fb[s->cur ^ 1].lo = s->fb[s->cur ^ 1].hi = HALF_BLACK;
        s->hung = 0;
    }
}

/* the frame's end with a top picture: the copy is set up for the back buffer, a pair's right eye half a buffer on, but
 * only while the byte says 3D (gfxGetFramebuffer) */
static void frame_end(Scr *s, int in, int id) {
    CHECK(in != PIC_PAIR || s->byte == TOP_MODE_3D, "%s: a pair's right eye copied over its left one (byte %d)", g_where,
          s->byte);
    s->busy = s->copy = s->need_swap = 1;
    s->pair = in == PIC_PAIR;
    s->copy_in = in;
    s->copy_id = id;
}
static void frame_end_bottom(Scr *s) { /* a frame without a top picture: a missed swap is made at its end */
    s->busy = 1;
    s->pair = 0;
}

/* pvr_c3d.c top_pic_mode: the mode of the top picture of the frame that is open */
static void pic_mode(Scr *s, int mode) {
    const int back = s->cur ^ 1;
    if (s3d_lcd_wait(s->filled[back], mode) && s->pend) {
        s->waits++;
        while (s->pend) vblank(s);
    }
    s->filled[back] = mode;
    if (s->byte != mode) s->changes++;
    s->byte = mode;
}

/* what is copied: the columns of the target the picture was drawn on */
static int in_of(S3dShow w, int pair) { return pair ? PIC_PAIR : g_t.top800 && !w.on_eye ? PIC_800 : PIC_400; }

typedef struct { /* the app's side */
    int job, job_id; /* the render applied: built for 3D, its number */
    int in_3d;       /* the top shows a pair, or at 800 dots any picture in 3D mode (g_s3d_pair_shown) */
    int slider, id;
} App;

static void app_start(Scr *s, App *a) {
    memset(s, 0, sizeof *s);
    memset(a, 0, sizeof *a);
    s->byte = g_t.top800 ? TOP_MODE_WIDE : TOP_MODE_PLAIN; /* pvr_c3d_init, both buffers cleared: black in every mode */
    s->filled[0] = s->filled[1] = s->byte;
    s->lcd_mode = s->byte;
}

static int strength(const App *a) { return g_t.armed && a->slider; }

static void post(App *a) { /* a STARTRENDER: the kind is fixed for good */
    a->job = strength(a);
    a->job_id = ++a->id;
}

/* a top present: the render applied (moves: something in it moves), or the framebuffer view */
static void present(Scr *s, App *a, int fb, int moves) {
    frame_begin(s);
    const int on = strength(a);
    const int pair = !fb && a->job && moves && on;
    const S3dShow w = s3d_show(&g_t, fb, a->job, on);
    pic_mode(s, w.mode);
    frame_end(s, in_of(w, pair), fb ? 0 : a->job_id);
    a->in_3d = pair || (g_t.top800 && w.mode == TOP_MODE_3D);
    s->made++;
}

/* a present without a new picture: the bottom screen alone, and a picture in 3D taken back when the slider is down */
static void present_none(Scr *s, App *a, int can_redraw) {
    frame_begin(s);
    if (a->in_3d && !strength(a)) {
        const S3dShow w = can_redraw ? s3d_show(&g_t, 0, 1, 0) : s3d_show_left(&g_t);
        pic_mode(s, w.mode);
        frame_end(s, in_of(w, 0), a->job_id);
        a->in_3d = 0;
        s->made++;
    } else frame_end_bottom(s);
}

/* the text console at the end (pvr_c3d_stereo_off waits for the last frame's swap in a frame of its own, with nothing in
 * it: such a frame gives the chip no work and swaps nothing; then consoleInit's gfxSwapBuffers presents the back buffer) */
static void console(Scr *s) {
    frame_begin(s);
    s->byte = s3d_still_mode(s->filled[s->cur ^ 1]);
    swap(s, 1);
    vblank(s);
    vblank(s);
}

static unsigned g_rng = 1;
static unsigned rnd(unsigned n) {
    g_rng = g_rng * 1664525u + 1013904223u;
    return (g_rng >> 16) % n;
}

/* one step: 0..n-1; the chip and the screen run on between the app's steps, in any order */
enum { EV_UP, EV_DOWN, EV_RENDER, EV_RENDER_STILL, EV_SHOW, EV_VIEW, EV_NONE, EV_NONE_KEPT, EV_AGAIN, EV_VBL, EV_CHIP,
       EV_COPY, EV_HANG, EV_N };
static int g_moves;
static void step(Scr *s, App *a, int ev) {
    switch (ev) {
    case EV_UP: a->slider = 1; break;
    case EV_DOWN: a->slider = 0; break;
    case EV_RENDER: post(a); g_moves = 1; break;
    case EV_RENDER_STILL: post(a); g_moves = 0; break;
    case EV_SHOW: if (a->job_id) present(s, a, 0, g_moves); break;
    case EV_VIEW: present(s, a, 1, 0); break;
    case EV_NONE: present_none(s, a, 1); break;
    case EV_NONE_KEPT: present_none(s, a, 0); break;
    case EV_AGAIN: if (a->job_id) present(s, a, 0, 0); break; /* the same picture shown again: one eye */
    case EV_VBL: vblank(s); break;
    case EV_CHIP: chip_ends(s); break;
    case EV_COPY: chip_copies(s); break;
    case EV_HANG: chip_hangs(s, (int)rnd(2)); break;
    }
}

static void check_screen(void) {
    int paths = 0;
    for (int c = 0; c < 8; c++) {
        g_t = start_of(c & 1, c >> 1 & 1, c >> 2 & 1);
        /* every sequence of six of the app's steps, from a flat and from a 3D picture, the screen keeping up */
        g_where = "every sequence";
        static const int ev6[7] = {EV_UP, EV_DOWN, EV_RENDER, EV_SHOW, EV_VIEW, EV_NONE, EV_NONE_KEPT};
        for (int first = 0; first < 2; first++)
            for (int n = 0; n < 7 * 7 * 7 * 7 * 7 * 7; n++) {
                Scr s;
                App a;
                app_start(&s, &a);
                a.slider = first;
                post(&a), g_moves = 1, present(&s, &a, 0, 1), vblank(&s);
                for (int k = 0, v = n; k < 6; k++, v /= 7) {
                    step(&s, &a, ev6[v % 7]);
                    if (k & 1) vblank(&s);
                }
                paths++;
            }
        /* long runs, the chip, the screen and a hang at any moment */
        g_where = "long runs";
        for (int r = 0; r < 60; r++) {
            Scr s;
            App a;
            app_start(&s, &a);
            for (int k = 0; k < 4000; k++) step(&s, &a, (int)rnd(EV_N));
            g_where = "the console after a long run";
            console(&s);
            g_where = "long runs";
            paths++;
        }
        /* the console after each kind of last picture, the last two of different kinds included */
        g_where = "the console";
        for (int last = 0; last < 4; last++) {
            Scr s;
            App a;
            app_start(&s, &a);
            a.slider = last & 1, post(&a), present(&s, &a, 0, 1);
            a.slider = last >> 1 & 1, post(&a), present(&s, &a, 0, 1);
            console(&s);
        }
        /* two pictures of different kinds finished within one vertical blank: the second one waits for the screen */
        g_where = "one blank";
        if (g_t.armed && g_t.top800) {
            Scr s;
            App a;
            app_start(&s, &a);
            for (int k = 0; k < 4; k++) post(&a), present(&s, &a, 0, 1), chip_ends(&s), vblank(&s);
            const int w0 = s.waits;
            a.slider = 1;
            post(&a), present(&s, &a, 0, 1), chip_ends(&s); /* the pair: presented, not taken yet */
            post(&a), present(&s, &a, 0, 1), chip_ends(&s); /* the next pair's buffer is the 800-dot one still read */
            CHECK(s.waits == w0 + 1, "the screen was not waited for (%d waits)", s.waits - w0);
            const int w1 = s.waits;
            for (int k = 0; k < 6; k++) post(&a), present(&s, &a, 0, 1), chip_ends(&s); /* pairs only: never a wait */
            CHECK(s.waits == w1, "a wait between two pictures of one kind");
        }
    }

    /* what the player sees when the slider moves, in play (a render held for the game's flip, as present=flip has it)
     * and paused; the number of mode changes */
    for (int ss = 0; ss < 2; ss++) {
        g_t = start_of(ss, 1, 1);
        g_where = "the slider moves";
        Scr s;
        App a;
        app_start(&s, &a);
        CHECK(s.byte == TOP_MODE_WIDE && s.changes == 0, "a start at 800 dots: mode %d", s.byte);
        for (int k = 0; k < 6; k++) post(&a), present(&s, &a, 0, 1), vblank(&s), vblank(&s);
        CHECK(s.changes == 0 && s.lcd_mode == TOP_MODE_WIDE, "slider down: %d changes, mode %d", s.changes, s.lcd_mode);
        post(&a);
        a.slider = 1; /* up: the held flat render is still shown at 800 dots, the next one is a pair */
        present(&s, &a, 0, 1), vblank(&s), vblank(&s);
        CHECK(s.changes == 0 && s.lcd_mode == TOP_MODE_WIDE, "the held flat render after the slider went up: mode %d", s.lcd_mode);
        for (int k = 0; k < 6; k++) {
            post(&a), present(&s, &a, 0, k != 3), chip_ends(&s), vblank(&s), vblank(&s); /* k 3: nothing in it moves (a fade) */
            CHECK(s.lcd_mode == TOP_MODE_3D && s.lcd_right == (k != 3), "slider up, picture %d: mode %d", k, s.lcd_mode);
        }
        CHECK(s.changes == 1, "the slider up: %d changes, wanted 1", s.changes);
        post(&a);
        a.slider = 0; /* down in play: the held render, built for 3D, is shown at once with one eye */
        const int c0 = s.changes;
        present(&s, &a, 0, 1), chip_ends(&s), vblank(&s), vblank(&s);
        CHECK(s.lcd_mode == (ss ? TOP_MODE_PLAIN : TOP_MODE_WIDE), "down in play, ssaa %d: mode %d", ss, s.lcd_mode);
        for (int k = 0; k < 4; k++) post(&a), present(&s, &a, 0, 1), chip_ends(&s), vblank(&s), vblank(&s);
        CHECK(s.lcd_mode == TOP_MODE_WIDE && s.changes - c0 == (ss ? 2 : 1), "down in play, ssaa %d: %d changes, mode %d", ss,
              s.changes - c0, s.lcd_mode);
        /* paused on a pair, the slider down: drawn again at 800 dots (with supersampling on the plain eye) */
        a.slider = 1, post(&a), present(&s, &a, 0, 1), chip_ends(&s), vblank(&s);
        a.slider = 0, present_none(&s, &a, 1), chip_ends(&s), vblank(&s);
        CHECK(s.lcd_mode == (ss ? TOP_MODE_PLAIN : TOP_MODE_WIDE), "paused, ssaa %d: mode %d", ss, s.lcd_mode);
        const int c1 = s.changes, m1 = s.made;
        for (int k = 0; k < 20; k++) present_none(&s, &a, 1), chip_ends(&s), vblank(&s);
        CHECK(s.changes == c1 && s.made == m1, "paused: the bottom screen's presents changed the top one");
        /* paused, the slider up again: the flat picture stays, in its own mode */
        a.slider = 1;
        for (int k = 0; k < 20; k++) present_none(&s, &a, 1), chip_ends(&s), vblank(&s);
        CHECK(s.changes == c1 && s.made == m1, "paused with the slider up: the picture changed");
        /* paused on a picture in 3D mode in which nothing moves (a menu of the game's): the same */
        post(&a), present(&s, &a, 0, 0), chip_ends(&s), vblank(&s);
        CHECK(s.lcd_mode == TOP_MODE_3D && !s.lcd_right, "nothing moves, the slider up: mode %d", s.lcd_mode);
        a.slider = 0, present_none(&s, &a, 1), chip_ends(&s), vblank(&s);
        CHECK(s.lcd_mode == (ss ? TOP_MODE_PLAIN : TOP_MODE_WIDE), "paused, nothing moves, ssaa %d: mode %d", ss, s.lcd_mode);
        a.slider = 1;
        /* paused, no redraw possible: the left eye's picture, in 2D mode */
        post(&a), present(&s, &a, 0, 1), chip_ends(&s), vblank(&s);
        a.slider = 0, present_none(&s, &a, 0), chip_ends(&s), vblank(&s);
        CHECK(s.lcd_mode == TOP_MODE_PLAIN, "paused, the left eye kept: mode %d", s.lcd_mode);
    }
    /* starts that show 800 dots only, or none of it: one mode for good, whatever the slider reads */
    for (int c = 0; c < 6; c++) {
        static const struct { int ss, w8, armed, mode; const char *n; } k[6] = {
            {0, 1, 0, TOP_MODE_WIDE, "New 2DS XL"},          {1, 1, 0, TOP_MODE_WIDE, "New 2DS XL, supersampling"},
            {0, 0, 0, TOP_MODE_PLAIN, "Old 2DS"},            {1, 0, 0, TOP_MODE_PLAIN, "Old 2DS, supersampling"},
            {0, 1, 0, TOP_MODE_WIDE, "the eyes not made"},   {0, 0, 0, TOP_MODE_PLAIN, "no target, no eyes"}};
        g_t = start_of(k[c].ss, k[c].w8, k[c].armed);
        g_where = k[c].n;
        Scr s;
        App a;
        app_start(&s, &a);
        for (int n = 0; n < 400; n++) {
            step(&s, &a, (int)rnd(EV_N));
            CHECK(s.byte == k[c].mode && s.lcd_mode == k[c].mode, "%s: mode %d", k[c].n, s.byte);
        }
        CHECK(s.changes == 0, "%s: %d mode changes", k[c].n, s.changes);
    }
    /* top800=0: the modes of the version before (2D with the slider down, 3D with it up), never the wide one */
    for (int ss = 0; ss < 2; ss++) {
        g_t = start_of(ss, 0, 1);
        g_where = "top800=0";
        Scr s;
        App a;
        app_start(&s, &a);
        for (int n = 0; n < 4000; n++) {
            step(&s, &a, (int)rnd(EV_N));
            CHECK(s.byte != TOP_MODE_WIDE && s.lcd_mode != TOP_MODE_WIDE, "top800=0, ssaa %d: the wide mode", ss);
        }
    }
    printf("  the screen's model: %d sequences\n", paths);
}

/* ---- 4. the hold at the slider's bottom end ----------------------------------------------------------------------- */

static void check_dwell(void) {
    S3dDwell d = {0, 0, 0};
    CHECK(s3d_dwell(&d, 1, 5) == 1, "the first time on is held");
    CHECK(s3d_dwell(&d, 1, 6) == 1 && s3d_dwell(&d, 0, 7) == 0, "off is not at once");
    CHECK(s3d_dwell(&d, 1, 8) == 0 && s3d_dwell(&d, 1, 7 + S3D_DWELL_MS - 1) == 0, "on again before the hold ended");
    CHECK(s3d_dwell(&d, 1, 7 + S3D_DWELL_MS) == 1, "still held after the hold");
    CHECK(s3d_dwell(&d, 0, 9000) == 0 && s3d_dwell(&d, 0, 9400) == 0 && s3d_dwell(&d, 1, 9500) == 1,
          "the hold runs from the first off, not from the last reading below");
    d.on = 0, d.had_off = 1, d.off_ms = 0xFFFFFF00u; /* the clock wraps */
    CHECK(s3d_dwell(&d, 1, 0xFFFFFF10u) == 0 && s3d_dwell(&d, 1, 0x00000100u) == 1, "the clock's wrap");
    /* a finger that trembles across the threshold: at most four changes in any second, and never above two "on" */
    for (int seed = 1; seed <= 40; seed++) {
        static unsigned at[4096];
        int n = 0, was = 0;
        S3dDwell t = {0, 0, 0};
        g_rng = (unsigned)seed;
        for (unsigned ms = 0; ms < 60000; ms += 8 + rnd(9)) { /* sampled once or twice a field */
            const int on = s3d_dwell(&t, seed & 1 ? (int)rnd(2) : (int)(ms / 16 & 1), ms);
            if (on != was && n < 4096) at[n++] = ms;
            was = on;
        }
        CHECK(n > 60, "seed %d: the test itself never trembled (%d changes)", seed, n);
        for (int i = 0; i + 4 < n; i++)
            CHECK(at[i + 4] - at[i] >= 1000, "seed %d: five changes within %u ms", seed, at[i + 4] - at[i]);
    }
}

/* ---- 5. 800 dots or 400 ------------------------------------------------------------------------------------------- */

static void check_dots(void) {
    for (int mr = 0; mr < 2; mr++)
        for (unsigned m = 0; m <= 7; m++)
            for (int n3 = 0; n3 < 2; n3++)
                for (int emu = 0; emu < 2; emu++)
                    for (int hw = 0; hw < 2; hw++)
                        for (int line = -1; line <= 1; line++) {
                            const S3dTop800In in = {mr, mr ? m : 0xFFu, n3, emu, hw, line};
                            const int d = s3d_top800(&in), on = s3d_top800_on(d);
                            /* written out again: what this console can show, and what is asked of it (a line says it
                             * anywhere; without one the game asks for 800 dots on a console, the hardware test never) */
                            const int can = mr ? m != 3 : n3;
                            const int asked = line >= 0 ? line : !hw && !emu;
                            CHECK(on == (can && asked), "model_read %d model %u new3ds %d emulator %d hwtest %d line %d: %s", mr,
                                  m, n3, emu, hw, line, on ? "800" : "400");
                            /* the rule named in the log is the one that decided */
                            const int why = line == 0 ? TOP800_LINE_0 : !can ? (mr ? TOP800_OLD_2DS : TOP800_NO_MODEL)
                                            : line == 1 ? TOP800_LINE_1 : hw ? TOP800_HWTEST : emu ? TOP800_EMULATOR
                                                                                                   : TOP800_DEFAULT;
                            CHECK(d == why, "model_read %d model %u new3ds %d emulator %d hwtest %d line %d: \"%s\", wanted \"%s\"",
                                  mr, m, n3, emu, hw, line, s3d_top800_name(d), s3d_top800_name(why));
                        }
    /* the consoles by name (New 3DS as APT_CheckNew3DS answers there): the game without a line on the console, and what
     * a line top800=1 gives there or in an emulator with that model */
    static const struct { int read; unsigned model; int new3ds, wide; const char *n; } k[] = {
        {1, 0, 0, 1, "Old 3DS"},        {1, 1, 0, 1, "Old 3DS XL"},  {1, 2, 1, 1, "New 3DS"},
        {1, 3, 0, 0, "original 2DS"},   {1, 4, 1, 1, "New 3DS XL"},  {1, 5, 1, 1, "New 2DS XL"},
        {0, 0xFF, 1, 1, "New 3DS, its model unread"},                {0, 0xFF, 0, 0, "a model unread, no New 3DS"}};
    for (size_t i = 0; i < sizeof k / sizeof *k; i++)
        for (int emu = 0; emu < 2; emu++) {
            S3dTop800In in = {k[i].read, k[i].model, k[i].new3ds, emu, 0, -1};
            CHECK(s3d_top800_on(s3d_top800(&in)) == (k[i].wide && !emu), "%s, %s, no line", k[i].n, emu ? "an emulator" : "a console");
            in.hwtest = 1;
            CHECK(!s3d_top800_on(s3d_top800(&in)), "%s, %s, the hardware test without a line", k[i].n, emu ? "an emulator" : "a console");
            for (int hw = 0; hw < 2; hw++) {
                in.hwtest = hw, in.line = 1;
                CHECK(s3d_top800_on(s3d_top800(&in)) == k[i].wide, "%s, emulator %d, hwtest %d, top800=1", k[i].n, emu, hw);
                in.line = 0;
                CHECK(!s3d_top800_on(s3d_top800(&in)), "%s, emulator %d, hwtest %d, top800=0", k[i].n, emu, hw);
            }
        }
    for (int d = TOP800_DEFAULT; d <= TOP800_NO_MODEL; d++) {
        CHECK(strcmp(s3d_top800_name(d), "?") != 0, "rule %d has no name", d);
        for (int e = 0; e < d; e++) CHECK(strcmp(s3d_top800_name(d), s3d_top800_name(e)) != 0, "rules %d and %d have one name", d, e);
    }
}

/* ---- 6. the full strength in force ---------------------------------------------------------------------------------- */

static int g_fulls, g_rises, g_falls, g_wides;

static void check_full(void) {
    const float N = PVR_S3D_S_NARROW, M = PVR_S3D_S_MAX;
    S3dFull f = {N, N, 0};
    CHECK(!s3d_full_wide(&f, N), "the start: the narrow sides");
    for (int i = 0; i < 5; i++) CHECK(s3d_full_step(&f, N) == N && !s3d_full_wide(&f, N), "15 px all the time: step %d", i);
    CHECK(s3d_full_step(&f, M) == N && s3d_full_wide(&f, N), "more, the first STARTRENDER: the wide sides, the old strength");
    CHECK(s3d_full_step(&f, M) == N && s3d_full_wide(&f, N), "more, the second");
    CHECK(s3d_full_step(&f, M) == M && s3d_full_wide(&f, N), "more, the third: the new strength");
    for (int i = 0; i < 5; i++) CHECK(s3d_full_step(&f, M) == M && s3d_full_wide(&f, N), "21 px all the time: step %d", i);
    CHECK(s3d_full_step(&f, N) == N && !s3d_full_wide(&f, N), "less again: at once");
    s3d_full_step(&f, M), s3d_full_step(&f, M), s3d_full_step(&f, N); /* more, more, less, more: the wait starts anew */
    CHECK(!s3d_full_wide(&f, N) && s3d_full_step(&f, M) == N && s3d_full_step(&f, M) == N && s3d_full_step(&f, M) == M,
          "more, less and more again before it counted");
    /* the slider down, for good or after it was up: the full strength of the start and the narrow sides at every STARTRENDER,
     * so the game sends for a flat picture what it sent when 15 px was the strongest 3D */
    f = (S3dFull){N, N, 0};
    for (int i = 0; i < 1000; i++) {
        if (i >= 500 && i < 510) s3d_full_step(&f, pvr_s3d_full(M, f.want));
        else CHECK(s3d_full_step(&f, pvr_s3d_full(0.0f, f.want)) == N && !s3d_full_wide(&f, N), "the slider down: step %d", i);
    }
    /* the app's order (pvr_c3d.c s3d_cull_xpad, s3d_sample): the game sends the picture that a STARTRENDER takes, half of it
     * before the STARTRENDER in front of that one at the worst; the slider moves at any time, by hand or all the way at
     * once; a present shows the picture made last at the slider's strength now, held to the strength in force and to the
     * picture's own */
    for (int seed = 1; seed <= 300; seed++) {
        g_rng = (unsigned)seed;
        float sl = (float)rnd(101) / 100.0f, to = sl, ask = 0.0f;
        int on = 0;
        PvrS3dFilter fl = {0, 0};
        f = (S3dFull){N, N, 0};
        int sent = 1, sent2 = 1, same = 0; /* the narrowest sides the next picture was sent with, 1 or 2; the one after it */
        float cut = N;                     /* the strength the shown picture was cut for */
        int cut_wide = 0;
        for (int i = 0; i < 400; i++) {
            if (rnd(12) == 0) to = rnd(4) ? (float)rnd(101) / 100.0f : (float)rnd(2), sl = rnd(2) ? to : sl;
            sl += to - sl > 0.05f ? 0.05f : to - sl < -0.05f ? -0.05f : to - sl;
            ask = pvr_s3d_slider_px(sl, &on); /* the sample, at a STARTRENDER and at a present */
            const float px = pvr_s3d_filter(&fl, ask, f.now);
            if (rnd(3)) { /* a STARTRENDER */
                const float was = f.now, want0 = f.want;
                s3d_full_step(&f, pvr_s3d_full(ask, f.want));
                same = f.want == want0 ? same + 1 : 1;
                g_fulls++;
                g_rises += f.now > was;
                g_falls += f.now < was;
                const int wide = s3d_full_wide(&f, N);
                g_wides += wide;
                cut = f.now, cut_wide = sent == 2;
                CHECK(cut == N || cut == M, "seed %d step %d: cut for %g px", seed, i, cut);
                CHECK(cut <= N || cut_wide, "seed %d step %d: a picture for %g px was sent with the narrow sides", seed, i, cut);
                CHECK(same < 3 || f.now == f.want, "seed %d step %d: %g px wanted %d pictures ago, in force %g", seed, i, f.want, same, f.now);
                CHECK(!wide || ask > N - 0.5f, "seed %d step %d: the wide sides at %g px", seed, i, ask);
                sent = sent2 < 1 + wide ? sent2 : 1 + wide;
                sent2 = 1 + wide;
            } else {      /* a present */
                const float shown = pvr_s3d_present_px(px, cut);
                CHECK(shown <= cut && (shown <= N || cut_wide), "seed %d step %d: shown at %g, cut for %g", seed, i, shown, cut);
                CHECK(sl >= PVR_S3D_SL_OFF || shown == 0.0f, "seed %d step %d: the slider down, shown at %g", seed, i, shown);
            }
        }
    }
    CHECK(g_rises > 500 && g_falls > 500 && g_wides < g_fulls, "the runs never switched: %d up, %d down, wide %d of %d", g_rises,
          g_falls, g_wides, g_fulls);
}

int main(void) {
    check_plan();
    check_show();
    check_screen();
    check_dwell();
    check_dots();
    check_full();
    printf("%s: s3d_plan %d checks, %d combinations, %d arm\n", g_fail ? "FAIL" : "OK", g_checks, g_all, g_yes);
    return g_fail ? 1 : 0;
}

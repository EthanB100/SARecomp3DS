#pragma once
/* The start's one decision "3D possible" (pvr_c3d_init), as a pure function (tests/s3d_plan_check.c).
 *
 * The one program arms stereo 3D (the right eye's target, the class buffer, the cut's buffers, the 3D program, the
 * draw order's margin hook, the post, the guard's file) only when this says S3D_PLAN_YES; else nothing of 3D is made
 * or called, and every frame is the 2D program's (pvr_c3d.c: every 3D entry point begins with its armed test).
 *
 * The inputs, as the start finds them (all known before the first picture; nothing here changes during a session):
 *   model_read, model  CFGU_GetSystemModel (hw_sys_detect): 0 Old 3DS, 1 Old 3DS XL, 2 New 3DS, 3 Old 2DS, 4 New 3DS
 *                      XL, 5 New 2DS XL. 3 and 5 have no 3D screen: never 3D.
 *   ssaa, ssaa3d       the 480x800 supersampled target is in use (config ssaa, its target made), and the test key
 *                      ssaa3d (1, the default; config.txt only). With both, 3D is armed beside supersampling: each
 *                      picture is drawn on the target of its kind (s3d_show below): a render built with the slider
 *                      down, and the framebuffer view, on the supersampled target exactly as without 3D; a render
 *                      built with the slider up (classified for 3D) on two plain 240x400 eyes exactly as with
 *                      supersampling off. ssaa3d=0: no 3D while supersampling is on (the earlier rule, kept so that a
 *                      console session can go on if the switching misbehaves).
 *   raw_cmds           the GPU vertex path with raw commands (PVR_RAW_CMDS): the pair's per-batch uniform writes.
 *   stereo, force      the test keys: stereo=0 switches 3D off for the session; stereo_force > 0 forces a strength.
 *   guard              the guard's verdict (s3d_guard.h) on 3d_check.txt: read only when everything else says yes, so
 *                      that a start that cannot show 3D never touches the file.
 * The 800 dots (s3d_top800 below) are no input: libctru's one mode byte is 2D, 3D or wide, never two, but it is set
 * with each picture (s3d_show below), so the screen is wide while the slider is down and 3D while it is up.
 *
 * A model that could not be read: no 3D (S3D_PLAN_NO_MODEL), and no text mentions 3D or the slider. Such a console
 * may be a 2DS, which has no 3D screen; what the slider's reading (osGet3DSliderState, libctru os.h: the shared
 * page's slider_3d) is on a 2DS has been measured by nobody, so nothing of 3D may depend on it. A New 3DS whose model
 * read fails loses 3D for that start; the log says why (c3d: stereo not armed: model not read). */
enum {
    S3D_GUARD_UNREAD,  /* not asked yet */
    S3D_GUARD_GO,      /* untried, trying or good: 3D may be shown (the guard writes "trying" before the first pair) */
    S3D_GUARD_STOPPED  /* a 3D picture never finished (this build, or one not yet told): 3D off for the session */
};

enum {
    S3D_PLAN_YES,        /* arm 3D: the slider decides from the first picture on */
    S3D_PLAN_ASK_GUARD,  /* everything else says yes: read the guard's file, then ask again */
    S3D_PLAN_NO_SCREEN,  /* the 2DS family (a model read of 3 or 5) */
    S3D_PLAN_OFF,        /* the test key stereo=0 (and no forced strength) */
    S3D_PLAN_SSAA,       /* supersampling on */
    S3D_PLAN_NO_RAW,     /* a build without raw commands */
    S3D_PLAN_STOPPED,    /* the guard */
    S3D_PLAN_NO_MODEL    /* the console's model could not be read */
};

typedef struct {
    int model_read;
    unsigned model;
    int ssaa, raw_cmds, stereo, force, guard;
    int ssaa3d; /* the test key ssaa3d (default 1): 3D beside supersampling */
} S3dPlanIn;

/* The console has a 3D screen: its model was read and is not 3 (Old 2DS) or 5 (New 2DS XL); an unread model does not
 * count as one (the rule above). The start's decision and every text a player sees about 3D or the 3D slider
 * (warpmenu.c through pvr_c3d_console_3d and s3d_can3d) use this one rule. */
static inline int s3d_model_3d(int model_read, unsigned model) { return model_read && model != 3 && model != 5; }

/* 3D can be shown at a start whatever the Picture rows say (the model, the build, the test keys stereo and
 * stereo_force, and a guard's stop that lasts to the next start, s3d_guard_stop_lasts): the part of the decision no
 * Settings row changes. The Supersampling row's help mentions the 3D slider only when this says yes. */
static inline int s3d_can3d(int model_read, unsigned model, int raw_cmds, int stereo, int force, int stop_lasts) {
    return s3d_model_3d(model_read, model) && raw_cmds && (stereo || force) && !stop_lasts;
}

static inline int s3d_plan(const S3dPlanIn *in) {
    if (!in->model_read) return S3D_PLAN_NO_MODEL;
    if (!s3d_model_3d(in->model_read, in->model)) return S3D_PLAN_NO_SCREEN;
    if (!in->stereo && !in->force) return S3D_PLAN_OFF;
    if (in->ssaa && !in->ssaa3d) return S3D_PLAN_SSAA;
    if (!in->raw_cmds) return S3D_PLAN_NO_RAW;
    if (in->guard == S3D_GUARD_UNREAD) return S3D_PLAN_ASK_GUARD;
    if (in->guard == S3D_GUARD_STOPPED) return S3D_PLAN_STOPPED;
    return S3D_PLAN_YES;
}

static inline const char *s3d_plan_name(int p) {
    static const char *const n[] = {"yes", "ask the guard", "no 3D screen", "stereo=0", "supersampling on (ssaa3d=0)",
                                    "raw commands off", "stopped by the guard", "model not read"};
    return (unsigned)p < sizeof n / sizeof n[0] ? n[p] : "?";
}

/* The display mode of the top screen (pvr_c3d_top_mode): libctru's one byte, set through one setter only. */
enum { TOP_MODE_PLAIN, TOP_MODE_3D, TOP_MODE_WIDE };

/* ---- 800 dots across or 400: decided once, before the first target is made (pvr_c3d.c top_target_create) ------------
 * How wide the flat pictures are (libctru's wide mode), from the config's line top800 and from what hw_sys_detect
 * found. The first rule that fits decides:
 *   the line top800=0                 400 dots
 *   the original 2DS                  400: the wide mode does not work there (libctru gfx.h); a model read of 3
 *   a model that could not be read    400 unless this is a New 3DS: it may be that 2DS
 *   the line top800=1                 800, in an emulator too (the hardware test's own screenshots have every column)
 *   no line, the hardware test        400, so that a run file without the line means what it always meant
 *   no line, the game                 800 on a console; 400 in an emulator, whose window shows the first 400 of the
 *                                     800 columns only (Azahar): the left half of the picture
 * The c3d: top800 line in the log names the rule that decided. */
enum {
    TOP800_DEFAULT,  /* 800: no line, the game on a console */
    TOP800_LINE_1,   /* 800: the line top800=1 */
    TOP800_LINE_0,   /* 400: the line top800=0 */
    TOP800_HWTEST,   /* 400: no line, the hardware test */
    TOP800_EMULATOR, /* 400: no line, the game in an emulator */
    TOP800_OLD_2DS,  /* 400: the original 2DS */
    TOP800_NO_MODEL  /* 400: the model could not be read, and this is no New 3DS */
};

typedef struct {
    int model_read;
    unsigned model;
    int new3ds, emu, hwtest;
    int line; /* the config's line top800: 0, 1, or -1 for none */
} S3dTop800In;

static inline int s3d_top800(const S3dTop800In *in) {
    if (in->line == 0) return TOP800_LINE_0;
    if (in->model_read && in->model == 3) return TOP800_OLD_2DS;
    if (!in->model_read && !in->new3ds) return TOP800_NO_MODEL;
    if (in->line > 0) return TOP800_LINE_1;
    if (in->hwtest) return TOP800_HWTEST;
    return in->emu ? TOP800_EMULATOR : TOP800_DEFAULT;
}

/* the decision says 800 dots (the target may still fail to be made: 400 then, and the log says so) */
static inline int s3d_top800_on(int d) { return d == TOP800_DEFAULT || d == TOP800_LINE_1; }

static inline const char *s3d_top800_name(int d) {
    static const char *const n[] = {"the default", "top800=1", "top800=0", "the hardware test without a top800 line",
                                    "an emulator, whose window shows only the left half", "the original 2DS",
                                    "console model unknown"};
    return (unsigned)d < sizeof n / sizeof n[0] ? n[d] : "?";
}

/* ---- each picture on the target of its kind, shown in that target's mode (pvr_c3d.c; tests/s3d_plan_check.c) --------
 * The top screen's targets are all made at the start: the flat one (240x400; 240x800 at 800 dots; 480x800
 * supersampled) and, armed, two plain 240x400 eyes: the right one, and a left one of its own when the flat target is
 * not a plain 240x400 one (s3d_need_eye). A render's kind is fixed at its post: classified for 3D (the slider up at
 * its STARTRENDER: RjJob.s3d) or flat. Its build takes the size of that kind's target (s3d_scale: the flat pictures'
 * level bias), and the present asks once, for the picture it is about to draw, which target, which scale and which
 * mode of the screen (s3d_show): the three cannot disagree. libctru reads the mode at the swap, after the frame's
 * copy into the back buffer, so the mode is set inside the frame that draws the picture and nowhere else. */

typedef struct {
    int ssaa;   /* the flat target is the supersampled one */
    int top800; /* the flat target is shown at 800 dots across (240x800, or 480x800 with ssaa) */
    int eye;    /* the plain left eye exists beside the flat target */
    int armed;  /* 3D can be shown */
} S3dTop;

/* an armed start needs a plain left eye beside the flat target (which is the left eye itself when it is plain) */
static inline int s3d_need_eye(int ssaa, int top800) { return ssaa || top800; }

/* a target's pixels for each dot of the 400x240 picture: sx across the screen, sy down */
typedef struct {
    int sx, sy;
} S3dScale;

/* the scale of a plain eye (eye 1) or of the flat target; for a build, eye: the render was classified for 3D */
static inline S3dScale s3d_scale(int ssaa, int top800, int eye) {
    S3dScale s = {1, 1};
    if (!eye) {
        s.sx = ssaa || top800 ? 2 : 1;
        s.sy = ssaa ? 2 : 1;
    }
    return s;
}

/* how a picture is shown: on the plain eye(s) or on the flat target, at which scale, in which mode of the screen */
typedef struct {
    int on_eye;
    S3dScale sc;
    int mode; /* TOP_MODE_* */
} S3dShow;

/* fb_view: the framebuffer view (no build: flat); built3d: the render's build was classified for 3D (RjJob.s3d as
 * applied); on: the strength is above 0 now.
 *   flat                         the flat target; wide at 800 dots, else 2D (3D while the strength is on: the render
 *                                before the first pair, the same picture for both eyes)
 *   built for 3D, on             the plain eye(s), 3D: a pair, or one eye when nothing in it moves (a menu, a fade): the
 *                                screen stays in 3D and gives both eyes that picture, so it does not switch at a fade
 *   built for 3D, not on         the slider went down after the post. At 800 dots without supersampling the flat target,
 *                                wide: the build fits it (the rows decide the level bias, and they are the same), so the
 *                                picture is at 800 dots at once, also the paused one drawn again. With supersampling the
 *                                build's bias is the plain eye's: it is drawn there, in 2D, until the next render */
static inline S3dShow s3d_show(const S3dTop *t, int fb_view, int built3d, int on) {
    S3dShow w;
    w.on_eye = t->eye && !fb_view && built3d && (on || t->ssaa);
    w.sc = s3d_scale(t->ssaa, t->top800, w.on_eye);
    w.mode = t->top800 && !w.on_eye ? TOP_MODE_WIDE : t->armed && on ? TOP_MODE_3D : TOP_MODE_PLAIN;
    return w;
}

/* a shown pair taken back to 2D without drawing it again (it cannot be: its vertices are gone): its left eye's picture
 * is presented once more, from the target it is on */
static inline S3dShow s3d_show_left(const S3dTop *t) {
    S3dShow w = {t->eye, {1, 1}, TOP_MODE_PLAIN};
    return w;
}

/* The buffer a picture is about to be copied into was last filled for the mode `last`; the next picture is for `next`.
 * 1: they lie differently in the buffer (800 columns against 400), so the screen must not be reading it any more: the
 * frame waits until the buffer presented after it has been taken (two pictures finished within one vertical blank).
 * Between two pictures of one width an early copy is at worst a tear, as ever. */
static inline int s3d_lcd_wait(int last, int next) { return (last == TOP_MODE_WIDE) != (next == TOP_MODE_WIDE); }

/* The mode for a swap that brings no new picture (the text console opened at the end of a run swaps both screens
 * once, so it shows the back buffer): that of the picture in that buffer, a pair as its left eye. */
static inline int s3d_still_mode(int back) { return back == TOP_MODE_WIDE ? TOP_MODE_WIDE : TOP_MODE_PLAIN; }

/* 800 dots and 3D change with the slider's bottom end, so a finger resting there must not switch the screen more than
 * a few times a second, on top of the slider's own hysteresis (core/video/pvr_s3d.h pvr_s3d_slider_px): off at once,
 * on again S3D_DWELL_MS after the last off at the earliest. The first time, and after a longer pause, on at once.
 * now_ms: any clock that only goes forward (it may wrap). Returns whether the strength counts. */
#define S3D_DWELL_MS 500u
typedef struct {
    int on, had_off;
    unsigned off_ms;
} S3dDwell;
static inline int s3d_dwell(S3dDwell *d, int want, unsigned now_ms) {
    if (!want) {
        if (d->on) {
            d->off_ms = now_ms;
            d->had_off = 1;
        }
        d->on = 0;
    } else if (!d->on && (!d->had_off || now_ms - d->off_ms >= S3D_DWELL_MS)) d->on = 1;
    return d->on;
}

/* The full strength in force (pvr_s3d.h pvr_s3d_full: 15 px per eye at infinity with the 3D slider down or up to about
 * three fifths of its way, 21 above), and when it may change. The slider moves while pictures made for the old strength
 * are still on their way: one is held and shown, the next ones are half sent. Each picture is cut for the strength in
 * force at its STARTRENDER and is never shown above it (pvr_s3d.h pvr_s3d_present_px); this is for what is decided
 * earlier, while the game draws: what lies beside the picture is left out by the strength then in force
 * (natives/offscreen.h g_off_wide).
 * One step at every STARTRENDER, before the post reads the strength: a lower one counts at once, since a picture sent for
 * the higher one has more than it needs. A higher one counts from the third STARTRENDER on: from the first one on the
 * game's models are asked with the wide sides (s3d_full_wide), so every picture of the higher strength was sent whole
 * with them; a slider that is pushed up fast stands at 15 px for those two pictures. So with the slider down the game
 * sends what it sent before there was a stronger 3D than 15 px, and 3D costs more only where it is stronger. */
#define S3D_FULL_WAIT 2
typedef struct {
    float now, want; /* in force; asked for */
    int wait;        /* STARTRENDERs since a higher one was asked for */
} S3dFull;
static inline float s3d_full_step(S3dFull *f, float want) {
    if (want != f->want) f->want = want, f->wait = 0;
    if (want <= f->now || f->wait++ >= S3D_FULL_WAIT) f->now = want, f->wait = 0;
    return f->now;
}
/* what the game sends from now on needs the wide sides: more than `narrow` px is in force or asked for */
static inline int s3d_full_wide(const S3dFull *f, float narrow) { return f->now > narrow || f->want > narrow; }

/* The end of the Supersampling row's help (warpmenu.c settings_help): which sentence, from the same rule as the
 * decision. can3d: s3d_can3d; ssaa3d: the test key. */
enum {
    S3D_HELP_NONE,        /* nothing about 3D: "Applies at the next start." */
    S3D_HELP_SSAA_PLAIN,  /* with the slider up the game draws without it */
    S3D_HELP_SSAA_NO3D    /* ssaa3d=0: while it is on, the slider does nothing */
};
static inline int s3d_help_ssaa(int can3d, int ssaa3d) {
    if (!can3d) return S3D_HELP_NONE;
    return ssaa3d ? S3D_HELP_SSAA_PLAIN : S3D_HELP_SSAA_NO3D;
}

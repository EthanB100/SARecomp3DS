/* Stereo 3D's guard against a hang: the file's text and the rules (s3d_guard.h). Pure: no system call. */
#include "s3d_guard.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char k_head[] = "# Sonic Adventure 3DS: has 3D worked on this console? Delete this file to try 3D again.";
static const char *const k_state[4] = {"none", "trying", "ok", "failed"};
static const char *const k_why[3] = {"none", "first", "gpu_wait"};

const char *s3d_guard_file_name(int state) { return state >= 0 && state < 4 ? k_state[state] : "?"; }

const char *s3d_guard_state_name(int st) {
    switch (st) {
    case S3DG_UNTRIED: return "untried";
    case S3DG_TRYING: return "trying";
    case S3DG_GOOD: return "ok";
    case S3DG_STOPPED: return "stopped";
    case S3DG_NOWRITE: return "nowrite";
    }
    return "?";
}

void s3d_guard_build_word(const char *build_id, char *out) {
    int n = 0;
    if (build_id)
        while (build_id[n] && build_id[n] != ' ' && build_id[n] != '\n' && n < S3DG_BUILD_MAX - 1) {
            out[n] = build_id[n];
            n++;
        }
    out[n] = 0;
}

unsigned s3d_guard_combo(int pop, int flat, int glow, int edge, int list, int look, int split, int eye, int wide) {
    /* pop 0..100, flat > 0 (FRONT moves only with both), glow 0..3, edge > 0 (a scissor narrower than the picture: the
     * fixed bars or the frame in front), list 0..3, look 0..3 (where the glass sits: the cut and the vectors), split on
     * (the cut's pieces: more batches, a second vertex buffer), eye on (3D beside supersampling: the left eye on the
     * plain 240x400 target, linked to the left output inside frames, next to the 480x800 one: another GPU path, so an
     * "ok" of plain 3D does not cover it), wide on (3D beside the 800 dots: the same with the 240x800 target, or the
     * 480x800 one with eye on, and the screen's mode changes with the pictures: a path of its own again); 18 bits in
     * all, the file's limit (S3DG_COMBO_MAX) */
    return (unsigned)(pop & 0x7F) | (unsigned)(flat > 0) << 7 | (unsigned)(glow & 3) << 8 | (unsigned)(edge > 0) << 10 |
           (unsigned)(list & 3) << 11 | (unsigned)(look & 3) << 13 | (unsigned)(split != 0) << 15 |
           (unsigned)(eye != 0) << 16 | (unsigned)(wide != 0) << 17;
}

int s3d_guard_format(const S3dGuardFile *f, char *out, int cap) {
    int st = f->state >= S3DG_FILE_TRYING && f->state <= S3DG_FILE_FAILED ? f->state : S3DG_FILE_TRYING;
    int n;
    if (st == S3DG_FILE_FAILED)
        n = snprintf(out, (size_t)cap, "%s\nstate=%s\nbuild=%s\ncombo=%u\nframe=%lu\nwhy=%s\nnotice=%d\n# end\n", k_head,
                     k_state[st], f->build, f->combo, f->frame,
                     k_why[f->why >= S3DG_WHY_FIRST && f->why <= S3DG_WHY_GPU_WAIT ? f->why : S3DG_WHY_FIRST],
                     f->notice ? 1 : 0);
    else
        n = snprintf(out, (size_t)cap, "%s\nstate=%s\nbuild=%s\ncombo=%u\nframe=%lu\n# end\n", k_head, k_state[st],
                     f->build, f->combo, f->frame);
    return n < 0 || n >= cap ? -1 : n;
}

/* the next line of s[*p..n) without its '\n'; 0 at the end or a line without '\n'. A '\r' stays in the line: a file
 * an editor saved with CRLF line ends is damaged and counts as none (its head says to delete it, not to edit it). */
static int next_line(const char *s, int n, int *p, const char **line, int *len) {
    if (*p >= n) return 0;
    const char *b = s + *p;
    const char *e = memchr(b, '\n', (size_t)(n - *p));
    if (!e) return 0;
    *line = b;
    *len = (int)(e - b);
    *p = (int)(e - s) + 1;
    return 1;
}

/* "key=value" with that key: the value's start and length */
static int keyval(const char *line, int len, const char *key, const char **v, int *vl) {
    int kl = (int)strlen(key);
    if (len <= kl || memcmp(line, key, (size_t)kl) || line[kl] != '=') return 0;
    *v = line + kl + 1;
    *vl = len - kl - 1;
    return 1;
}

static int word_is(const char *v, int vl, const char *w) { return (int)strlen(w) == vl && !memcmp(v, w, (size_t)vl); }

/* a decimal number of 1..10 digits, no leading zero (the text is exactly what s3d_guard_format writes) */
static int number(const char *v, int vl, unsigned long *out) {
    if (vl < 1 || vl > 10 || (vl > 1 && v[0] == '0')) return 0;
    unsigned long long x = 0;
    for (int i = 0; i < vl; i++) {
        if (v[i] < '0' || v[i] > '9') return 0;
        x = x * 10u + (unsigned long long)(v[i] - '0');
    }
    if (x > 0xFFFFFFFFull) return 0;
    *out = (unsigned long)x;
    return 1;
}

int s3d_guard_parse(const char *s, int n, S3dGuardFile *f) {
    const char *l, *v;
    int ll, vl, p = 0;
    unsigned long x;
    memset(f, 0, sizeof *f);
    if (!s || n <= 0 || n > S3DG_TEXT_MAX) return 0;
    if (!next_line(s, n, &p, &l, &ll) || ll < 1 || l[0] != '#') return 0; /* the head (its words may change) */
    if (!next_line(s, n, &p, &l, &ll) || !keyval(l, ll, "state", &v, &vl)) return 0;
    if (word_is(v, vl, "trying")) f->state = S3DG_FILE_TRYING;
    else if (word_is(v, vl, "ok")) f->state = S3DG_FILE_OK;
    else if (word_is(v, vl, "failed")) f->state = S3DG_FILE_FAILED;
    else return 0;
    if (!next_line(s, n, &p, &l, &ll) || !keyval(l, ll, "build", &v, &vl) || vl < 1 || vl >= S3DG_BUILD_MAX) return 0;
    for (int i = 0; i < vl; i++)
        if (v[i] <= ' ' || v[i] > '~') return 0;
    memcpy(f->build, v, (size_t)vl);
    f->build[vl] = 0;
    if (!next_line(s, n, &p, &l, &ll) || !keyval(l, ll, "combo", &v, &vl) || !number(v, vl, &x) || x > S3DG_COMBO_MAX) return 0;
    f->combo = (unsigned)x;
    if (!next_line(s, n, &p, &l, &ll) || !keyval(l, ll, "frame", &v, &vl) || !number(v, vl, &x)) return 0;
    f->frame = x;
    if (f->state == S3DG_FILE_FAILED) {
        if (!next_line(s, n, &p, &l, &ll) || !keyval(l, ll, "why", &v, &vl)) return 0;
        if (word_is(v, vl, "first")) f->why = S3DG_WHY_FIRST;
        else if (word_is(v, vl, "gpu_wait")) f->why = S3DG_WHY_GPU_WAIT;
        else return 0;
        if (!next_line(s, n, &p, &l, &ll) || !keyval(l, ll, "notice", &v, &vl)) return 0;
        if (word_is(v, vl, "0")) f->notice = 0;
        else if (word_is(v, vl, "1")) f->notice = 1;
        else return 0;
    }
    if (!next_line(s, n, &p, &l, &ll) || !word_is(l, ll, "# end")) return 0;
    return p == n; /* nothing after "# end" */
}

static void act_none(S3dGuardAct *a) { memset(a, 0, sizeof *a); }

static void act_write(S3dGuardAct *a, const S3dGuardFile *f) {
    a->op = S3DG_ACT_WRITE;
    a->f = *f;
}

void s3d_guard_boot(S3dGuard *g, const char *build_id, int found, const S3dGuardFile *f, int retry, int drill,
                    S3dGuardAct *a) {
    memset(g, 0, sizeof *g);
    act_none(a);
    s3d_guard_build_word(build_id, g->build);
    g->drill = drill;
    if (retry) { /* the test key: as if there were no file (a measuring run never blocked by an old drill) */
        if (found) a->op = S3DG_ACT_DELETE;
        g->st = S3DG_UNTRIED;
        return;
    }
    if (found != 1) { /* none, or damaged / unreadable: the next "trying" replaces it */
        g->st = S3DG_UNTRIED;
        return;
    }
    g->had_prev = 1;
    g->prev = *f;
    g->cur = *f;
    const int same = !strcmp(f->build, g->build);
    switch (f->state) {
    /* ok for this build: no "trying" again, except for the drill (test key), which acts only inside that write */
    case S3DG_FILE_OK: g->st = same && !drill ? S3DG_GOOD : S3DG_UNTRIED; break;
    case S3DG_FILE_TRYING: { /* the last 3D picture never finished, whichever build drew it: stopped, and said once */
        S3dGuardFile w = *f;
        w.state = S3DG_FILE_FAILED;
        w.why = S3DG_WHY_FIRST;
        w.notice = 1;
        act_write(a, &w);
        g->st = S3DG_STOPPED;
        g->notice = 1;
        break;
    }
    case S3DG_FILE_FAILED:
        if (f->notice) { /* not told yet (a GPU wait in a session that never came back, or a page never seen) */
            g->st = S3DG_STOPPED;
            g->notice = 1;
        } else g->st = same ? S3DG_STOPPED : S3DG_UNTRIED; /* a newer build is tried again (and guarded again) */
        break;
    default: g->st = S3DG_UNTRIED; break;
    }
}

int s3d_guard_pair_next(S3dGuard *g, unsigned combo, unsigned long frame, S3dGuardAct *a) {
    act_none(a);
    switch (g->st) {
    case S3DG_TRYING: return 1;
    case S3DG_GOOD:
        if (g->cur.state == S3DG_FILE_OK && g->cur.combo == combo) return 1;
        /* other test keys than the ones that worked: guarded again */
        break;
    case S3DG_UNTRIED: break;
    default: return 0; /* stopped, or "trying" cannot be written */
    }
    S3dGuardFile w;
    memset(&w, 0, sizeof w);
    w.state = S3DG_FILE_TRYING;
    snprintf(w.build, sizeof w.build, "%s", g->build);
    w.combo = combo;
    w.frame = frame;
    act_write(a, &w);
    return 1;
}

void s3d_guard_written(S3dGuard *g, const S3dGuardAct *a, int ok) {
    if (a->op == S3DG_ACT_DELETE) {
        if (ok) memset(&g->cur, 0, sizeof g->cur);
        return;
    }
    if (a->op != S3DG_ACT_WRITE) return;
    if (ok) g->cur = a->f;
    switch (a->f.state) {
    case S3DG_FILE_TRYING:
        if (!ok) { /* never draw 3D unguarded */
            g->st = S3DG_NOWRITE;
            return;
        }
        g->pairs = 0;
        g->ok_due = 0;
        if (g->drill) { /* left on the card, as a freeze leaves it: this session draws no 3D picture */
            g->st = S3DG_STOPPED;
            return;
        }
        g->st = S3DG_TRYING;
        return;
    case S3DG_FILE_OK:
        /* Only this build's "ok" (pair_done's, or withdraw's after four) makes the session good. An "ok" of another
         * build written back by a withdraw (the file as the start found it) leaves the state the withdraw set
         * (untried), so that the next 3D picture writes "trying" again: never a 3D picture unguarded. */
        if (strcmp(a->f.build, g->build)) return;
        if (ok) {
            g->st = S3DG_GOOD;
            g->ok_due = 0;
        } else g->ok_due = 1; /* again at the next withdraw (HOME, sleep, exit) */
        return;
    default: return; /* failed: the session state was set by the caller of the act */
    }
}

void s3d_guard_pair_done(S3dGuard *g, S3dGuardAct *a) {
    act_none(a);
    if (g->st != S3DG_TRYING || g->ok_due) return;
    if (++g->pairs < S3DG_PAIRS_OK) return;
    S3dGuardFile w = g->cur;
    w.state = S3DG_FILE_OK;
    w.why = S3DG_WHY_NONE;
    w.notice = 0;
    act_write(a, &w);
}

void s3d_guard_gpu_stuck(S3dGuard *g, unsigned long frame, S3dGuardAct *a) {
    act_none(a);
    if (g->st != S3DG_TRYING && g->st != S3DG_GOOD) return;
    S3dGuardFile w;
    memset(&w, 0, sizeof w);
    w.state = S3DG_FILE_FAILED;
    snprintf(w.build, sizeof w.build, "%s", g->build);
    w.combo = g->cur.combo;
    w.frame = frame;
    w.why = S3DG_WHY_GPU_WAIT;
    w.notice = 1;
    act_write(a, &w);
    g->st = S3DG_STOPPED;
}

void s3d_guard_withdraw(S3dGuard *g, S3dGuardAct *a) {
    act_none(a);
    if (g->st != S3DG_TRYING) return;
    if (g->ok_due || g->pairs >= S3DG_PAIRS_OK) { /* it worked: "ok" (the write that failed before, again) */
        S3dGuardFile w = g->cur;
        w.state = S3DG_FILE_OK;
        w.why = S3DG_WHY_NONE;
        w.notice = 0;
        act_write(a, &w);
        g->ok_due = 0;
        g->st = S3DG_GOOD; /* if this write fails, the card keeps "trying": the next start is stopped (a false alarm
                            * the player can undo), never a 3D picture unguarded */
        return;
    }
    if (g->had_prev) act_write(a, &g->prev);
    else a->op = S3DG_ACT_DELETE;
    g->st = S3DG_UNTRIED;
    g->pairs = 0;
}

void s3d_guard_retry(S3dGuard *g, S3dGuardAct *a) {
    act_none(a);
    if (g->st != S3DG_STOPPED && g->st != S3DG_NOWRITE) return;
    a->op = S3DG_ACT_DELETE;
    g->st = S3DG_UNTRIED;
    g->had_prev = 0;
    g->notice = 0;
    g->drill = 0;
}

int s3d_guard_boot_stops(const char *build_id, int found, const S3dGuardFile *f, int retry, int drill) {
    S3dGuard g;
    S3dGuardAct a;
    s3d_guard_boot(&g, build_id, found, f, retry, drill, &a); /* the act is not carried out: nothing is written */
    return g.st == S3DG_STOPPED;
}

int s3d_guard_stop_lasts(const S3dGuard *g) {
    if (g->cur.state == S3DG_FILE_TRYING) return 1; /* the write of "failed" failed: the next start finds "trying" */
    return g->cur.state == S3DG_FILE_FAILED && !strcmp(g->cur.build, g->build);
}

void s3d_guard_notice_seen(S3dGuard *g, S3dGuardAct *a) {
    act_none(a);
    g->notice = 0;
    if (g->cur.state == S3DG_FILE_FAILED && g->cur.notice) {
        S3dGuardFile w = g->cur;
        w.notice = 0;
        act_write(a, &w);
    }
}

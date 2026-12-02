/* Queue control for the 3DS audio output: see audio_ctl.h. */
#include "audio_ctl.h"

#define MASK (AC_CHUNKS - 1)
#define FRAMES(ms) ((ms) * (AC_HZ / 1000.0f))
#define XFADE 64 /* frames of crossfade where samples are dropped */
#define RATCHET_MS 5.0f /* ref follows a queue that came back by itself, this far below it (noise) */

/* Chosen with tools/research/audio_sim.c on the play3 session (see docs/design/sound.md,
 * "Audio output (3DS)"): 90 ms leaves 35 ms after the 55 ms checkpoint hash of the
 * exact engine's play build of that time, enough for the slow frames that follow while the queue is
 * rebuilt at slew; 5% keeps sound gapless down to about 96% speed; draining
 * extra depth has no hurry, so at most 0.5% faster. recur_s: the slow
 * rebuild takes up to 12 s (60 ms, the deepest step above the floor, at
 * 0.5%), so a stall within 12 s of the previous one finds the queue still
 * low; catchup_s: the frame limiter gives back a 55 ms loss within 0.2-0.5 s
 * when frames have 2-5 ms to spare, the rate control could not (25 ms at
 * the whole 5%).
 * The load settings (resume_ms .. fade_in_ms) were chosen with a recorded Azahar
 * session (21 min, 16 loads; audio_sim --session, docs/design/sound.md): 135 ms
 * is the first raise step (90 x 1.5) and survives a 60 ms stall right after a start;
 * 12 s covers the uneven seconds after a level opens; 0.4 s of calm is longer than
 * the 0.25-0.3 s between a load's first long frame and its real one, and longer
 * waits cost silence without removing more cuts; with a rate slew of 0.3%/s the
 * seconds in which the pitch moved by 0.5% or more fell from 177 to 13 (0.5%/s: 50)
 * and the gap count did not change (0.2%/s: the same). */
void ac_defaults(AcCfg *c) {
    c->target_ms = 90.0f;
    c->max_ms = 160.0f;
    c->stretch = 0.01f; /* pitch moves at most 1% */
    c->stretch_up = 0.005f;
    c->low_ms = 20.0f;
    c->low_pumps = 1.5f;
    c->fade_ms = 6.0f;
    c->kp = 0.05f;
    c->ki = 0.03f;
    c->unwind = 4.0f;
    c->tau_s = 0.2f;
    c->step_ms = 30.0f;
    c->slew = 0.005f;
    c->floor_ms = 5.0f;
    c->recur_s = 12.0f;
    c->catchup_s = 0.5f;
    c->resume_ms = 135.0f;
    c->hold_s = 12.0f;
    c->rate_slew = 0.3f;
    c->ref_slew = 0.0025f;
    c->long_ms = 80.0f;
    c->calm_s = 0.4f;
    c->fade_in_ms = 60.0f;
}

static void stats_clear(AcStats *s) {
    memset(s, 0, sizeof *s);
    s->ratio_min = 9.0f;
    s->depth_min_ms = 1e9f;
}

void ac_init(AudCtl *a, const AcCfg *cfg, const AcOps *ops, s16 *mem) {
    memset(a, 0, sizeof *a);
    a->cfg = *cfg;
    a->ops = *ops;
    for (int i = 0; i < AC_CHUNKS; i++) a->data[i] = mem + (size_t)i * AC_CHUNK * 2;
    a->state = AC_STOPPED;
    a->ratio = a->ratio_set = 1.0f;
    a->target_ms = cfg->target_ms;
    a->dt_avg = 1.0f / 60.0f;
    a->since_under = a->since_stall = 1e9f;
    stats_clear(&a->st);
}

void ac_stats(AudCtl *a, AcStats *s, int reset) {
    *s = a->st;
    if (reset) stats_clear(&a->st);
}

static inline int pend_first(const AudCtl *a) { return (a->head + a->nq) & MASK; }

static u32 pending(const AudCtl *a) {
    u32 s = 0;
    for (int k = 0, i = pend_first(a); k < a->np; k++, i = (i + 1) & MASK) s += a->n[i];
    return s;
}

/* Everything the AICA has produced into pending chunks; what does not fit
 * (every wave buffer in use) waits in the AICA ring. */
static void pull(AudCtl *a) {
    for (;;) {
        int i = (a->head + a->nq + a->np - 1) & MASK; /* last pending chunk */
        if (!a->np || a->n[i] == AC_CHUNK) {
            if (a->nq + a->np >= AC_CHUNKS) return;
            i = (a->head + a->nq + a->np) & MASK;
            a->n[i] = 0;
            a->np++;
        }
        u32 room = AC_CHUNK - a->n[i];
        u32 got = a->ops.pop(a->ops.u, a->data[i] + a->n[i] * 2, room);
        a->n[i] += got;
        a->st.in += got;
        if (got < room) {
            if (!a->n[i]) a->np--;
            return;
        }
    }
}

/* Gain ramp over pending frames [from, from + len): smoothstep up or down. */
static void ramp(AudCtl *a, u32 from, u32 len, int up) {
    if (!len) return;
    u32 idx = 0, k = 0;
    float inv = 1.0f / (float)len;
    for (int c = 0, i = pend_first(a); c < a->np && k < len; c++, i = (i + 1) & MASK) {
        u32 n = a->n[i];
        if (idx + n > from) {
            s16 *d = a->data[i];
            for (u32 j = from > idx ? from - idx : 0; j < n && k < len; j++, k++) {
                float t = ((float)k + 0.5f) * inv;
                float g = t * t * (3.0f - 2.0f * t);
                if (!up) g = 1.0f - g;
                d[j * 2] = (s16)((float)d[j * 2] * g);
                d[j * 2 + 1] = (s16)((float)d[j * 2 + 1] * g);
            }
        }
        idx += n;
    }
}

static void submit_pending(AudCtl *a) {
    for (int k = 0, np = a->np; k < np; k++) {
        int i = pend_first(a);
        a->ops.submit(a->ops.u, i, a->data[i], a->n[i]);
        a->st.out += a->n[i];
        a->nq++;
        a->np--;
    }
}

static void discard_pending(AudCtl *a) {
    for (int k = 0, i = pend_first(a); k < a->np; k++, i = (i + 1) & MASK) {
        a->st.discarded += a->n[i];
        a->n[i] = 0;
    }
    a->np = 0;
}

/* Drop up to k frames from the start of the pending data, keeping at least `keep` frames of it. Nothing of it is
 * queued yet, so only the ring changes (a pending chunk at the ring's head is released whole). */
static u32 trim_front(AudCtl *a, u32 k, u32 keep) {
    u32 pend = pending(a), done = 0;
    if (pend <= keep) return 0;
    if (k > pend - keep) k = pend - keep;
    while (k && a->np) {
        int i = pend_first(a);
        u32 n = a->n[i];
        if (a->nq == 0 && a->np > 1 && n <= k) {
            a->st.discarded += n;
            a->n[i] = 0;
            a->head = (a->head + 1) & MASK;
            a->np--;
            k -= n;
            done += n;
            continue;
        }
        if (n > k) {
            memmove(a->data[i], a->data[i] + (size_t)k * 2, (size_t)(n - k) * 4);
            a->n[i] = n - k;
            a->st.discarded += k;
            done += k;
        }
        break;
    }
    return done;
}

/* Far too much queued (should not happen with the gate and the target in
 * place): drop up to 1024 frames from the start of this pump's block, with
 * a crossfade so the stream stays continuous. */
static u32 drop_excess(AudCtl *a, u32 excess) {
    if (a->np != 1) return 0;
    int i = pend_first(a);
    u32 n = a->n[i];
    if (n < XFADE * 2) return 0;
    u32 k = excess;
    if (k > 1024) k = 1024;
    if (k > n - XFADE) k = n - XFADE;
    s16 *d = a->data[i];
    for (u32 j = 0; j < XFADE; j++) {
        float w = ((float)j + 0.5f) / XFADE;
        for (int ch = 0; ch < 2; ch++)
            d[j * 2 + ch] = (s16)((float)d[j * 2 + ch] * (1.0f - w) + (float)d[(j + k) * 2 + ch] * w);
    }
    memmove(d + XFADE * 2, d + (XFADE + k) * 2, (size_t)(n - XFADE - k) * 4);
    a->n[i] = n - k;
    a->st.dropped += k;
    a->st.drops++;
    return k;
}

/* Target x1.5 (up to max_ms); it drifts back 5 s after the last underrun or
 * recurring stall. */
static void raise_target(AudCtl *a) {
    if (a->target_ms < a->cfg.max_ms) {
        a->target_ms *= 1.5f;
        if (a->target_ms > a->cfg.max_ms) a->target_ms = a->cfg.max_ms;
        a->st.raised++;
    }
}

/* An underrun (soft or hard): one less than 3 s after the previous raises the target. */
static void underrun(AudCtl *a) {
    if (a->since_under < 3.0f) raise_target(a);
    a->since_under = 0.0f;
}

void ac_pump(AudCtl *a, int play, float dt, float lead) {
    const AcCfg *c = &a->cfg;
    AcStats *st = &a->st;
    st->pumps++;
    if (!(dt >= 0.0f)) dt = 0.0f;
    if (dt > 0.25f) dt = 0.25f;
    if (!(lead >= 0.0f)) lead = 0.0f;
    if (lead > 0.25f) lead = 0.25f;
    /* real time passes while the stream is stopped too: a load is not a calm that forgives the underruns before it */
    a->since_under += dt;
    a->since_stall += dt;
    if (a->hold > 0.0f) a->hold -= dt;
    if (dt * 1000.0f > c->long_ms) a->since_long = 0.0f;
    else a->since_long += dt;

    /* played chunks (they finish in queue order), then the DSP queue's depth */
    while (a->nq && a->ops.done(a->ops.u, a->head)) {
        a->n[a->head] = 0;
        a->head = (a->head + 1) & MASK;
        a->nq--;
    }
    u32 q = 0;
    for (int k = 0, i = a->head; k < a->nq; k++, i = (i + 1) & MASK) q += a->n[i];
    if (a->nq) {
        u32 p = a->ops.played(a->ops.u, a->head);
        q = q > p ? q - p : 0;
    }
    u32 fl = (u32)FRAMES(c->fade_ms);

    if (!play) {
        if (a->state == AC_PLAY) {
            /* the gate just closed: the field mixed while it was open ends the stream */
            pull(a);
            u32 pend = pending(a), f = fl < pend ? fl : pend;
            ramp(a, pend - f, f, 0);
            submit_pending(a);
        }
        discard_pending(a);
        static s16 scratch[512 * 2];
        u32 got;
        while ((got = a->ops.pop(a->ops.u, scratch, 512)) > 0) st->discarded += got;
        a->state = AC_STOPPED;
        a->depth = q;
        return;
    }

    if (a->state == AC_STOPPED) { /* a new stream: fill to the target, then fade in */
        a->state = AC_FILL;
        a->e = a->integ = 0.0f;
        a->fs_ok = 0;
        a->ratio = 1.0f;
        a->target_ms = c->resume_ms > c->target_ms ? c->resume_ms : c->target_ms;
        if (a->target_ms > c->max_ms) a->target_ms = c->max_ms;
        a->hold = c->hold_s;
        a->fill_long = 1;
        a->fill_calm = 0; /* a gate opening starts at once: its first samples are the sound's start (a sound keyed on
                           * during the muted load is lost anyway) */
        a->since_stall = 1e9f;
        a->stall_lost = 0;
    } else if (a->state == AC_PLAY && q == 0) {
        st->hard++; /* ran dry before this pump (a long frame): refill, fade in */
        underrun(a);
        a->state = AC_FILL;
        a->fill_calm = 1;
        a->fill_long = 1;
    }
    /* The depth is a sawtooth (a field's samples arrive at once, the DSP plays
     * them steadily), and where in it a pump lands depends on how long its
     * frame took. The rate control sees the depth as of the frame's start
     * instead: this pump's depth before the new samples plus what the DSP
     * played since the frame started. Under the frame limiter frames start
     * on a fixed beat, so that is flat at full speed. */
    float fs = (float)(q + pending(a)) + a->ratio_set * AC_HZ * lead;
    pull(a);
    u32 pend = pending(a), d = q + pend;

    /* one long frame says little about the next one: it counts as at most
     * 2 average frames (else a stall raised the soft threshold for a second,
     * just while the queue it emptied is low) */
    a->dt_avg += ((dt < 2.0f * a->dt_avg ? dt : 2.0f * a->dt_avg) - a->dt_avg) * 0.05f;
    if (a->since_under > 5.0f && a->hold <= 0.0f && a->target_ms > c->target_ms) {
        a->target_ms -= (a->target_ms - c->target_ms) * (dt / 4.0f);
        if (a->target_ms < c->target_ms + 0.5f) a->target_ms = c->target_ms;
    }

    /* rate control */
    float tgt = FRAMES(a->target_ms);
    float low = FRAMES(c->low_ms), lowp = c->low_pumps * a->dt_avg * AC_HZ;
    if (lowp > low) low = lowp;
    if (a->state == AC_PLAY) {
        /* The depth the rate control holds (ref) is the target, except after
         * a one-off stall: one frame far longer than the others (the play
         * build's 55 ms checkpoint hash, a load the limiter resyncs past)
         * takes its length out of the queue at once, and the game is at full
         * speed again right after it. That is not slowness: ref drops with
         * the frame-start depth and climbs back at slew (0.5% of real time),
         * so the queue is rebuilt over seconds with the rate within about
         * slew of 1, not in a second with a sag of several percent. A gradual
         * fall (sustained slowness) leaves ref at the target and gets the
         * whole stretch. ref stays at or above floor (low + floor_ms): the
         * part of a step that would take it lower is taken back like
         * slowness.
         * If the queue comes back by itself (the limiter catching up after a
         * long frame), ref follows it up instead of draining it again.
         *
         * Stalls that recur are slowness after all: stalls 2-3 s apart cost
         * more than slew, and if each were forgiven, ref would walk down to
         * floor and the next long frame would empty the queue (a cut). A
         * stall less than recur_s after the previous one raises the target
         * like an underrun (more room for the next one; ref climbs to it at
         * slew), and its loss is forgiven only if the previous stall's loss
         * came back by itself within catchup_s (the limiter caught up: that
         * one cost nothing). Otherwise ref stays where it was: the loss is a
         * deficit the controller takes back with the whole stretch, and the
         * integral learns it like slowness. So of a series of stalls whose
         * losses last, only the first is rebuilt slowly. */
        float floor = low + FRAMES(c->floor_ms);
        if (floor > tgt) floor = tgt;
        /* first pump after a (re)fill: the fill stops when queued + pending
         * reach the target, so the frame-start depth is about a field less;
         * start from there instead of rushing that field back in */
        if (!a->fs_ok) {
            float top = c->ref_slew > 0.0f ? tgt + FRAMES(RATCHET_MS * 5.0f) : tgt;
            a->ref = fs < top ? fs : top;
        }
        else if (a->fs_prev - fs > FRAMES(c->step_ms)) {
            int recur = a->since_stall < c->recur_s;
            st->steps++;
            if (recur) {
                st->recur++;
                if (a->hold <= 0.0f) { /* right after a resume the target is high already */
                    raise_target(a);
                    a->since_under = 0.0f;
                }
            }
            if (!recur || !a->stall_lost) a->ref -= a->fs_prev - fs;
            else st->kept++;
            a->since_stall = 0.0f;
            a->stall_fs = a->fs_prev;
            a->stall_lost = 1;
        } else if (a->stall_lost && a->since_stall < c->catchup_s && fs >= a->stall_fs - FRAMES(RATCHET_MS))
            a->stall_lost = 0; /* the limiter caught up: the loss came back by itself */
        if (a->ref > tgt && c->ref_slew > 0.0f) {
            /* a lowered target (or a fill that overshot): the held depth falls to it gently, so the rate follows
             * a ramp instead of saturating at the speed-up limit on the whole excess */
            a->ref -= c->ref_slew * AC_HZ * dt;
            if (a->ref < tgt) a->ref = tgt;
        } else a->ref += c->slew * AC_HZ * dt;
        if (a->ref < fs - FRAMES(RATCHET_MS)) {
            float cap = a->ref > tgt ? a->ref : tgt;
            a->ref = fs - FRAMES(RATCHET_MS) < cap ? fs - FRAMES(RATCHET_MS) : cap;
        }
        if (a->ref > tgt && c->ref_slew <= 0.0f) a->ref = tgt;
        if (a->ref < floor) a->ref = floor;
        a->fs_prev = fs;
        a->fs_ok = 1;
        float x = (fs - a->ref) / tgt;
        a->e += (x - a->e) * (dt / (c->tau_s + dt));
    }
    if (a->state == AC_PLAY && c->stretch > 0.0f) {
        /* slower by up to stretch (the queue runs low), faster by up to
         * stretch_up (only to drain extra depth: after catch-up bursts or a
         * lowered target; there is no hurry, so it stays smaller) */
        float lo = 1.0f - c->stretch, hi = 1.0f + c->stretch_up, r = 1.0f + c->kp * a->e + a->integ;
        /* the integral unwinds 4x faster than it builds: when the game is back
         * to full speed after a slow stretch, the queue overshoots less */
        float ki = a->e * a->integ < 0.0f ? c->ki * c->unwind : c->ki;
        if (!((r >= hi && a->e > 0.0f) || (r <= lo && a->e < 0.0f))) a->integ += ki * a->e * dt;
        if (a->integ > hi - 1.0f) a->integ = hi - 1.0f;
        if (a->integ < lo - 1.0f) a->integ = lo - 1.0f;
        r = 1.0f + c->kp * a->e + a->integ;
        if (r > hi) r = hi;
        if (r < lo) r = lo;
        if (c->rate_slew > 0.0f) { /* no wow: the pitch moves at most rate_slew per second */
            float mx = c->rate_slew * c->stretch * dt;
            if (r > a->ratio + mx) r = a->ratio + mx;
            else if (r < a->ratio - mx) r = a->ratio - mx;
        }
        a->ratio = r;
    }

    if (a->state == AC_FILL) {
        int calm = !a->fill_calm || a->since_long >= c->calm_s;
        if (!calm) {
            /* A load's long frames come in a storm (a cut, a blip of sound, the next cut). The sound stays off until
             * the frames are back to normal, so there is one cut and one fade-in. What is pulled meanwhile is kept at
             * about the target (nothing queued: the oldest pending buffers go, the music is ahead of the picture
             * anyway after a stall). */
            if ((float)d > tgt) trim_front(a, d - (u32)tgt, fl * 2);
            pend = pending(a);
            d = q + pend;
        }
        if ((float)d >= tgt && calm) {
            u32 fi = a->fill_long ? (u32)FRAMES(c->fade_in_ms) : fl; /* after a cut or a gate opening: a gentle fade-in */
            if (fi < fl) fi = fl;
            a->fill_calm = a->fill_long = 0;
            /* the queue starts at the target, not up to a field and a chunk above it (or the backlog of a calm wait):
             * that excess would be drained at the speed-up limit for seconds ("runs fast"). The oldest samples go,
             * 17 ms or so of a gate opening's start (measured: keeping them doubles the seconds at the fast limit) */
            if ((float)d > tgt) trim_front(a, d - (u32)tgt, fl * 2);
            pend = pending(a);
            d = q + pend;
            if (c->rate_slew > 0.0f) { /* the rate was not followed while the stream was down: start from the learned one */
                a->ratio = 1.0f + a->integ;
                if (a->ratio > 1.0f + c->stretch_up) a->ratio = 1.0f + c->stretch_up;
                if (a->ratio < 1.0f - c->stretch) a->ratio = 1.0f - c->stretch;
            }
            ramp(a, 0, fi < pend ? fi : pend, 1);
            submit_pending(a);
            a->state = AC_PLAY;
            st->restarts++;
            /* the queue is at the target again: the filtered error starts
             * over (the stale one kept the rate low after every refill); the
             * integral, the slowness estimate, is kept */
            a->e = 0.0f;
            a->fs_ok = 0;
        }
    } else if ((float)d < low) {
        /* would run dry before the next pump: end with a fade, refill */
        u32 f = fl < pend ? fl : pend;
        ramp(a, pend - f, f, 0);
        submit_pending(a);
        a->state = AC_FILL;
        a->fill_calm = a->fill_long = 0;
        st->soft++;
        underrun(a);
    } else {
        float ceil = FRAMES((c->max_ms > a->target_ms ? c->max_ms : a->target_ms) + 50.0f);
        if ((float)d > ceil) d -= drop_excess(a, d - (u32)tgt);
        if (pend >= 256 || (float)q < 2.0f * low) submit_pending(a); /* a few frames wait for the next pump */
    }
    a->depth = d;

    if (a->ratio != a->ratio_set && (a->ratio - a->ratio_set > 1e-4f || a->ratio_set - a->ratio > 1e-4f || a->ratio == 1.0f)) {
        a->ops.rate(a->ops.u, a->ratio);
        a->ratio_set = a->ratio;
    }
    if (a->state == AC_PLAY) {
        float dev = a->ratio_set - 1.0f, ms = (float)d / (AC_HZ / 1000.0f);
        st->play_s += dt;
        st->dev_s += (dev < 0 ? -dev : dev) * dt;
        if (a->ratio_set < st->ratio_min) st->ratio_min = a->ratio_set;
        if (a->ratio_set > st->ratio_max) st->ratio_max = a->ratio_set;
        if (ms < st->depth_min_ms) st->depth_min_ms = ms;
        if (ms > st->depth_max_ms) st->depth_max_ms = ms;
    }
}

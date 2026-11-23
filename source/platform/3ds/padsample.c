/* The pad sampler: every pad sample since the field before goes to the latch (padlatch.h), not only the one
 * hidScanInput returns, so no press and no release of a button is lost however long a field takes.
 *
 * The HID module writes the pad into a ring of 8 entries in its shared memory (libctru maps it read-only:
 * hidSharedMem) at about 234 samples a second (34 ms of history; not documented by libctru, so it is measured
 * below). Two readers take samples from it:
 * - the game thread, at every field (pad_take, right after the loop's own hidScanInput): the newest samples, with
 *   no delay;
 * - a sampler thread on core 1, every quarter of the ring's time (8 ms): it copies the samples into a history of
 *   PAD_HIST entries (1.1 s), so a field longer than the ring's 34 ms loses nothing.
 * The samples' stamps (padlatch.h) merge the two without a gap or a repeat. The thread first checks for a second
 * that the ring behaves as described (the index advances once per sample, the round time is plausible, the
 * count matches it; a failure that may pass, such as a late wake, is checked again, up to five seconds in all); if
 * it does not, or without the thread (an Old 3DS, a thread that never ran), the latch is fed with the loop's own
 * snapshot, one per field: the input of before, each state held two fields. After the check the thread counts the
 * copies whose new samples do not match the index's advance (a copy taken while the module was between two of its
 * stores): pad_stop logs the count.
 *
 * The thread logs nothing, takes no lock and the game thread never waits for it: the history has one writer (the
 * thread: the entry, then the write index with release order) and one reader (the game thread). Not used in a
 * replay (the logged input is delivered untouched); a recording logs the delivered input, so it replays exactly. */
#include "hw.h"
#include "padlatch.h"

_Static_assert(PADLATCH_KEYS == (KEY_A | KEY_B | KEY_START | KEY_DRIGHT | KEY_DLEFT | KEY_DUP | KEY_DDOWN | KEY_R | KEY_L |
                                 KEY_X | KEY_Y),
               "PADLATCH_KEYS: the pad word's bits the game can get");

#define PAD_HIST 256          /* the history: 1.1 s at 234 samples a second, 4 KiB */
#define PAD_CHECK_WAKE_NS 4000000LL
#define PAD_CHECK_TRIES 5     /* seconds of checks at most, when a failure may pass */
#define PAD_MS(t) ((double)(t) * 1000.0 / SYSCLOCK_ARM11)

static PadSmp g_hist[PAD_HIST];
static volatile u32 g_hist_w, g_hist_r; /* written by the thread / by the game thread only */
static volatile u32 g_hist_full;        /* samples dropped with the history full (thread) */
static volatile u32 g_thr_misses;       /* the thread's ring copies that failed after the check */
static volatile u32 g_thr_copies, g_thr_odd; /* its good copies, and those whose new samples miss the index's advance */
static volatile int g_pad_go;           /* 0 wait, 1 run, 2 stop */
static volatile s32 g_pad_core = -1;
/* the verdict: 0 the check runs, 1 the ring is used, -1 not (g_pad_why); the figures below are written before it */
static volatile int g_pad_verdict;
static const char *volatile g_pad_why;
static volatile u32 g_chk_round, g_chk_samples, g_chk_span; /* ticks of a round, samples counted in g_chk_span ticks */
static volatile u32 g_pad_period_us;
static Thread g_pad_th;
static s32 g_pad_prio;

/* the game thread's side */
static int g_seen_verdict, g_use_hist, g_seat; /* g_seat: the cursor is to be set at the next good copy */
static u64 g_cursor;
static PadLatch g_latch;
static u32 g_fields, g_samples, g_gt_misses;
static u32 g_buf[PAD_HIST + PADRING_N];

/* A copy of the ring: the ticks and the index, the 8 held words, then the ticks and the index again; a copy that
 * the module wrote into is taken again (at most 4 times). 0: no good copy. */
static int ring_read(PadRing *r) {
    const vu32 *m = hidSharedMem;
    if (!m) return 0;
    for (int tries = 0; tries < 4; tries++) {
        const u32 w0 = m[0], w1 = m[1], w2 = m[2], w3 = m[3], ix = m[4];
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        for (int i = 0; i < PADRING_N; i++) r->held[i] = m[10 + 4 * i];
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (m[0] != w0 || m[1] != w1 || m[4] != ix) continue;
        r->t0 = (s64)(((u64)w1 << 32) | w0);
        r->t1 = (s64)(((u64)w3 << 32) | w2);
        r->idx = ix;
        return 1;
    }
    return 0;
}

static int ring_samples(PadSmp s[PADRING_N]) {
    PadRing r;
    return ring_read(&r) ? padring_samples(&r, s) : 0;
}

/* The check: one second of copies every 4 ms. Returns 1 when the ring behaves as described (padsample.c's header),
 * with the figures published; 0 (final) or 2 (may pass at the next try) with g_pad_why set; -1 when it was told to
 * stop. */
static int pad_check(u64 *cursor) {
    for (;;) {
        u32 reads = 0, fails = 0, wakes = 0, mism = 0, count = 0, last_idx = 0;
        int have = 0, paused = 0;
        u64 t_first = 0, t_last = 0, t_start = svcGetSystemTick();
        s64 round = 0;
        while (svcGetSystemTick() - t_start < SYSCLOCK_ARM11) {
            svcSleepThread(PAD_CHECK_WAKE_NS);
            if (g_pad_go != 1) return -1;
            if (g_hw_paused) { paused = 1; break; } /* HOME or sleep: the second starts again */
            reads++;
            PadRing r;
            PadSmp s[PADRING_N];
            if (!ring_read(&r) || !padring_samples(&r, s)) { fails++; continue; }
            const u64 now = svcGetSystemTick();
            round = r.t0 - r.t1;
            if (!have) { /* the first copy only sets the cursor */
                have = 1;
                *cursor = s[PADRING_N - 1].stamp;
                last_idx = r.idx;
                t_first = now;
                continue;
            }
            u32 dummy[PADRING_N];
            const u32 n = (u32)padsmp_newer(cursor, s, PADRING_N, dummy);
            wakes++;
            if (n != ((r.idx - last_idx) & (PADRING_N - 1))) mism++;
            last_idx = r.idx;
            count += n;
            t_last = now;
        }
        if (paused) {
            while (g_hw_paused && g_pad_go == 1) svcSleepThread(PAD_CHECK_WAKE_NS);
            if (g_pad_go != 1) return -1;
            continue;
        }
        const s64 lo = SYSCLOCK_ARM11 / 125, hi = SYSCLOCK_ARM11 / 10; /* 8 to 100 ms */
        const double span = (double)(t_last - t_first), expect = round > 0 ? 8.0 * span / (double)round : 0.0;
        if (!have) {
            g_pad_why = "the system's pad ring could not be read";
            return 0;
        }
        if (wakes < 10) g_pad_why = "the system's pad ring could not be read";
        else if (fails * 10 > reads) g_pad_why = "too many copies of the system's pad ring failed";
        else if (mism > 2) g_pad_why = "the system's pad ring does not advance once per sample";
        else if (round < lo || round > hi) {
            g_pad_why = "the system's pad ring has an unexpected round time";
            return 0;
        } else if ((double)count < 0.5 * expect || (double)count > 1.5 * expect)
            g_pad_why = "the system's pad ring gives an unexpected number of samples";
        else {
            u64 p = (u64)round * 1000000ull / SYSCLOCK_ARM11 / 4; /* a quarter of the ring's time, 2 to 8 ms */
            if (p < 2000) p = 2000;
            if (p > 8000) p = 8000;
            g_chk_round = (u32)round;
            g_chk_samples = count;
            g_chk_span = (u32)(t_last - t_first);
            g_pad_period_us = (u32)p;
            return 1;
        }
        return 2;
    }
}

static void pad_thread(void *arg) {
    (void)arg;
    g_pad_core = svcGetProcessorID();
    while (g_pad_go == 0) svcSleepThread(1000000);
    u64 cursor = 0;
    int ok, tries = 0;
    do ok = pad_check(&cursor);
    while (ok == 2 && ++tries < PAD_CHECK_TRIES);
    if (ok != 1) {
        if (ok >= 0) __atomic_store_n(&g_pad_verdict, -1, __ATOMIC_RELEASE);
        return;
    }
    __atomic_store_n(&g_pad_verdict, 1, __ATOMIC_RELEASE);
    const s64 period = (s64)g_pad_period_us * 1000;
    u32 w = g_hist_w, last_idx = 0;
    u64 last_t = 0; /* the tick of the last good copy (0: none since the start or a pause) */
    while (g_pad_go == 1) {
        svcSleepThread(period);
        /* suspended by HOME or sleep, or the Menu is open (no field takes samples): the first field after it
         * starts the latch again */
        if (g_hw_paused || g_hw_menu) { last_t = 0; continue; }
        PadRing r;
        PadSmp s[PADRING_N];
        if (!ring_read(&r) || !padring_samples(&r, s)) { g_thr_misses++; continue; }
        const u64 now = svcGetSystemTick();
        u32 n = 0;
        for (int i = 0; i < PADRING_N; i++) {
            if (s[i].stamp <= cursor) continue;
            cursor = s[i].stamp;
            n++;
            if (w - __atomic_load_n(&g_hist_r, __ATOMIC_ACQUIRE) >= PAD_HIST) { g_hist_full++; continue; }
            g_hist[w % PAD_HIST] = s[i];
            __atomic_store_n(&g_hist_w, ++w, __ATOMIC_RELEASE);
        }
        /* the check's comparison, kept: within half a round of the last copy the index cannot have gone round */
        if (last_t && now - last_t < g_chk_round / 2 && n != ((r.idx - last_idx) & (PADRING_N - 1))) g_thr_odd++;
        g_thr_copies++;
        last_idx = r.idx;
        last_t = now;
    }
}

static void pad_off(const char *why) {
    g_pad_why = why;
    __atomic_store_n(&g_pad_verdict, -1, __ATOMIC_RELEASE);
}

void pad_start(void) {
    if (!g_is_new3ds) { pad_off("Old 3DS: core 1 belongs to the sound"); return; }
    s32 prio = 0x30;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    prio -= 2; /* above the game thread and the movie worker: the wake is not late, its work is a few microseconds */
    if (prio < 0x18) prio = 0x18;
    g_pad_prio = prio;
    u32 pct = 0;
    APT_GetAppCpuTimeLimit(&pct);
    if (pct < 5 && R_FAILED(APT_SetAppCpuTimeLimit(25))) { pad_off("no CPU-time share of core 1"); return; }
    const int main_core = svcGetProcessorID();
    g_pad_core = -1;
    g_pad_go = 0;
    Thread th = threadCreate(pad_thread, NULL, 4 * 1024, prio, 1, false);
    if (!th) { pad_off("no thread on core 1"); return; }
    const u64 t0 = svcGetSystemTick();
    while (g_pad_core < 0 && svcGetSystemTick() - t0 < SYSCLOCK_ARM11 / 2) svcSleepThread(1000000);
    /* Azahar does not set r0 for svcGetProcessorID (whereprof.c): the core only means something on the console */
    if (g_pad_core < 0 || (!g_is_emu && g_pad_core == main_core)) {
        g_pad_go = 2;
        if (g_pad_core >= 0 && R_SUCCEEDED(threadJoin(th, 1000000000ULL))) threadFree(th);
        pad_off(g_pad_core < 0 ? "the thread never ran" : "the thread runs on the game thread's core");
        return;
    }
    g_pad_th = th;
    g_pad_go = 1;
}

/* Empties the history and sets the game thread's cursor to the ring's newest sample: what came before is not
 * delivered. */
static void pad_seat(void) {
    const u32 w = __atomic_load_n(&g_hist_w, __ATOMIC_ACQUIRE);
    if (g_hist_r != w && g_hist[(w - 1) % PAD_HIST].stamp > g_cursor) g_cursor = g_hist[(w - 1) % PAD_HIST].stamp;
    __atomic_store_n(&g_hist_r, w, __ATOMIC_RELEASE);
    PadSmp s[PADRING_N];
    if (ring_samples(s)) {
        if (s[PADRING_N - 1].stamp > g_cursor) g_cursor = s[PADRING_N - 1].stamp;
        g_seat = 0;
    } else {
        g_gt_misses++;
        g_seat = 1;
    }
}

u32 pad_take(u32 held, int reset) {
    const u32 raw = held & PADLATCH_KEYS;
    const int v = __atomic_load_n(&g_pad_verdict, __ATOMIC_ACQUIRE);
    if (v != g_seen_verdict) {
        g_seen_verdict = v;
        if (v > 0) {
            hwlog_printf("sys: pad sampler core %ld prio 0x%lX: 8 samples in %.1f ms, %lu samples in %.0f ms, wakes every %.1f ms\n",
                         (long)g_pad_core, (unsigned long)g_pad_prio, PAD_MS(g_chk_round), (unsigned long)g_chk_samples,
                         PAD_MS(g_chk_span), g_pad_period_us / 1000.0);
            g_use_hist = 1;
            pad_seat();
        } else
            hwlog_printf("sys: pad sampler off (%s): the buttons are read once per field\n", g_pad_why ? g_pad_why : "?");
    }
    if (reset) { /* the samples up to now are thrown away; the latch starts at the keys held now */
        if (g_use_hist) pad_seat();
        padlatch_reset(&g_latch, raw);
        g_latch.young = PADLATCH_KEYS; /* this field delivers that level: it lasts one more, as every other */
        return held;
    }
    g_fields++;
    int n = 0;
    if (g_use_hist) {
        if (g_seat) pad_seat();
        /* the history first, then the ring: the samples since the last field, oldest first, none twice */
        const u32 w = __atomic_load_n(&g_hist_w, __ATOMIC_ACQUIRE);
        for (u32 r = g_hist_r; r != w; r++) n += padsmp_newer(&g_cursor, &g_hist[r % PAD_HIST], 1, g_buf + n);
        __atomic_store_n(&g_hist_r, w, __ATOMIC_RELEASE);
        PadSmp s[PADRING_N];
        if (ring_samples(s)) n += padsmp_newer(&g_cursor, s, PADRING_N, g_buf + n);
        else g_gt_misses++;
    }
    if (n == 0 && raw != g_latch.cur) g_buf[n++] = raw; /* no sample: the loop's own snapshot */
    g_samples += (u32)n;
    return (held & ~PADLATCH_KEYS) | padlatch_step(&g_latch, g_buf, n);
}

void pad_stop(void) {
    if (g_pad_th) {
        g_pad_go = 2;
        if (R_SUCCEEDED(threadJoin(g_pad_th, 100000000ULL))) threadFree(g_pad_th);
        g_pad_th = NULL;
    }
    if (g_use_hist) /* the ring's health: no press in it */
        hwlog_printf("sys: pad ring copies %lu odd %lu history-full %lu ring-misses %lu\n", (unsigned long)g_thr_copies,
                     (unsigned long)g_thr_odd, (unsigned long)g_hist_full, (unsigned long)(g_gt_misses + g_thr_misses));
    if (g_cfg.record && g_fields) /* a recording only: counts of presses do not belong in a plain session log */
        hwlog_printf("sys: pad fields %lu samples %lu saved presses %lu releases %lu\n", (unsigned long)g_fields,
                     (unsigned long)g_samples, (unsigned long)g_latch.saved_press,
                     (unsigned long)g_latch.saved_release);
}

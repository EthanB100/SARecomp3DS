/* Check of the movie worker: the queue of picture jobs between the game's thread and the worker (source/core/natives/
 * movie_native.c, included whole) with its real decoder, and the 3DS worker thread's own lines (main.c, cut out by
 * tests/cut_functions.py), on two threads of the PC. Host only, no game data: the movies are made up here (I, P and B
 * pictures of 320 x 240 and 320 x 448, as the game's two sizes; random blocks, coefficients and motion).
 *
 * LightEvent is a model of libctru's one-shot event and of the system behind it: a signal while an older one has not been
 * taken does nothing, and its first look at the event is a plain load; a worker that finds no signal sleeps in the system
 * until a signal's call to the system wakes it. Two moments that the console can have, and a PC nearly never, are forced:
 *   hold 1  core 1 is taken from the worker while an older signal still waits for it. The game then queues a picture. If
 *           nothing makes the queue's new head visible before the event is looked at, the worker may take the old signal,
 *           still see the old head and sleep: the wake-up is lost.
 *   hold 2  core 1 is taken from the worker between that signal and its look at the queue, until the next picture is there.
 *
 * 1. Movies with START in their middle (movie_native_stop_fence), the game asking for more pictures after it, with every
 *    pause between the pictures, without a hold and with each: every picture is the one the decoder makes alone, it is there
 *    when it is shown, after START it is there when the call comes back, no job is counted twice and nothing waits for ever.
 *    The same decoded inside the call, deferred, and ahead without a worker.
 * 2. The app closed in the middle of a movie (main.c's stop_movie_worker), also with an older signal still waiting: the
 *    worker ends, and the pictures queued before are there.
 * 3. Films on the console's beat (two fields a picture, each waited for at the end of the fourth field) in which the worker
 *    does not come: one wake-up lost in the system, also the last picture's; every wake-up lost from a picture on; a worker
 *    that was woken but gets no time before it has begun the picture, until the game's thread is just decoding it, or until
 *    the film is over; one that stands in a picture it has begun and comes back; and the hardware test's own way to lose
 *    wake-ups (config movie_lose, main.c). Also after START. The film goes on: every picture is right and there in time,
 *    one that nobody has begun is decoded by the game's thread and the log says so, one that the worker has begun is waited
 *    for, the worker is called for the pictures behind it, and after a lost wake-up the next kick reaches the worker. The first
 *    stand, a long one, ends while the game's thread is between two looks and gets no time: that is no standstill.
 * 4. Films in which the worker finishes its last picture between two looks that the game's thread takes at the count of
 *    finished pictures, at the end of the field that waits for this picture: the film goes on. (The wait was once for a
 *    picture behind the queue's end, which nobody had asked for, and never ended.) In the source the count's name is a call
 *    here, t_done(), so that every look at it can be the one that takes long.
 * 5. Damaged pictures (the first slice without a first address; random bits turned): the memory in front of the frames and
 *    behind them stays as it is.
 * tests/run.sh also builds copies with a part taken out; each must fail.
 * usage: movie_worker [MOVIES [DAMAGED [HOLDS]]]    40 movies (and as many closings) and 3000 damaged pictures if not given;
 * HOLDS 0: nothing is forced, and no wake-up lost. Exit code: 1 if any check failed. */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- memory with a guard on both sides of every block (the decoder's frames, the jobs' bytes) ---- */
#define GUARD 64u
static void die(const char *what);
static void *t_malloc(size_t n) {
    unsigned char *p = (unsigned char *)malloc(n + 3 * GUARD);
    if (!p) die("no memory");
    memcpy(p, &n, sizeof n);
    memset(p + GUARD, 0xC5, GUARD);
    memset(p + 2 * GUARD + n, 0xC5, GUARD);
    return p + 2 * GUARD;
}
static int t_guards_ok(const void *v) {
    const unsigned char *p = (const unsigned char *)v - 2 * GUARD;
    size_t n;
    memcpy(&n, p, sizeof n);
    for (unsigned i = 0; i < GUARD; i++) if (p[GUARD + i] != 0xC5 || p[2 * GUARD + n + i] != 0xC5) return 0;
    return 1;
}
static void t_free(void *v) {
    if (!v) return;
    if (!t_guards_ok(v)) die("a block was written outside (seen when it was given back)");
    free((unsigned char *)v - 2 * GUARD);
}
static void *t_calloc(size_t a, size_t b) { return memset(t_malloc(a * b), 0, a * b); }
static void t_sync(void);
static int t_cas(volatile unsigned *p, unsigned a, unsigned b);
#define malloc t_malloc
#define calloc t_calloc
#define free t_free
#define __sync_synchronize() t_sync()
#define __sync_bool_compare_and_swap(p, a, b) t_cas(p, a, b)
/* every look at the queue's two counts is a call; the source's own line "static volatile u32 g_q_head, g_q_done;" declares both */
#define g_q_head (*t_head())
#define g_q_done (*t_done())
#include "core/natives/movie_native.c"
#undef g_q_head
#undef g_q_done
static volatile u32 g_q_head, g_q_done; /* the counts themselves, for the check and main.c's lines */
#undef malloc
#undef calloc
#undef free
#undef __sync_synchronize
#undef __sync_bool_compare_and_swap

/* ---- threads ---- */
#ifdef _WIN32
#include <process.h>
__declspec(dllimport) unsigned long __stdcall WaitForSingleObject(void *, unsigned long);
__declspec(dllimport) int __stdcall CloseHandle(void *);
__declspec(dllimport) void __stdcall Sleep(unsigned long);
__declspec(dllimport) int __stdcall SwitchToThread(void);
__declspec(dllimport) int __stdcall QueryPerformanceCounter(long long *);
__declspec(dllimport) int __stdcall QueryPerformanceFrequency(long long *);
typedef void *Th;
#define TH_FN(name) static unsigned __stdcall name(void *a)
#define TH_START(fn) (void *)_beginthreadex(NULL, 0, fn, NULL, 0, NULL)
static void th_join(Th t) { WaitForSingleObject(t, 0xFFFFFFFFu); CloseHandle(t); }
static void give_way(void) { SwitchToThread(); }
static void nap_ms(unsigned n) { Sleep(n); }
static double now_us(void) {
    static double per;
    long long f, t;
    if (per == 0) { QueryPerformanceFrequency(&f); per = 1e6 / (double)f; }
    QueryPerformanceCounter(&t);
    return (double)t * per;
}
#else
#include <pthread.h>
#include <sched.h>
#include <time.h>
#include <unistd.h>
typedef pthread_t Th;
#define TH_FN(name) static void *name(void *a)
static Th th_start(void *(*fn)(void *)) { pthread_t t; pthread_create(&t, NULL, fn, NULL); return t; }
#define TH_START(fn) th_start(fn)
static void th_join(Th t) { pthread_join(t, NULL); }
static void give_way(void) { sched_yield(); }
static void nap_ms(unsigned n) { usleep(n * 1000); }
static double now_us(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e6 + t.tv_nsec / 1e3; }
#endif

static const char *g_where = "start";
static volatile u32 g_progress;
static void die(const char *what) { /* from either thread, at once: the other one may never come back */
    printf("movie_worker: FAIL: %s (%s, picture %u queued, %u counted as done)\n", what, g_where, (unsigned)g_q_head, (unsigned)g_q_done);
    fflush(stdout);
    _exit(1);
}

/* ---- the console's calls, for main.c's own lines ---- */
typedef struct { volatile int state; } LightEvent; /* 0 signalled, -1 not */
static volatile int g_hold;                         /* the moment that is forced (above) */
static volatile int g_parked;                       /* the worker: 0 runs, 1 sleeps, 2 held before the signal, 3 after it */
static volatile u32 g_sig_begun, g_signals;         /* the signals so far: begun, and given */
static volatile int g_game_waits;                   /* the game's thread waits for a picture */
static volatile int g_took;                         /* the held worker has taken the old signal and seen the old head */
static u32 g_head_seen;                             /* the newest head that the other core surely sees: at the last barrier */
static volatile int g_mv_quit;                      /* main.c's, below */
static int g_quit_seen;                             /* and what it surely sees of that */
static volatile int g_quit_all;
static __thread int g_is_worker;
/* the system behind the event: the worker sleeps there until a signal's call wakes it */
static volatile int g_asleep, g_klock;
static volatile int g_lose;                         /* so many of the next calls that should wake it are lost */
static u32 g_lost, g_void;                          /* calls lost; signals that did not even call the system while it slept */
static volatile int g_late, g_late_now;             /* 1, 2: the woken worker gets no time before its look at the queue (2: until
                                                     * the game's thread is decoding); it stands there now */
static volatile u32 g_stand;                        /* it stands in this picture (its number + 1) until the game's thread has */
static u32 g_npaused;                               /* the long stand ended while the game's thread had no time */
static volatile int g_standing;                     /* looked for it 400 times (the first time 6000); it stands there now */
static volatile int g_gap;                          /* the worker finishes all it has just before the game's thread looks at the
                                                     * count for the g_gap-th time from now on */
static volatile u32 g_old_head;                     /* the worker's next look at the head sees this one, but the newest count */
static u32 g_own;                                   /* the picture the game's thread decoded last */
static u32 g_helped, g_keyed;                       /* the log's lines: pictures the game's thread decoded, wake-ups lost by the key */

static void k_lock(void) { int is = 0; while (!__atomic_compare_exchange_n(&g_klock, &is, 1, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) { is = 0; give_way(); } }
static void k_unlock(void) { __atomic_store_n(&g_klock, 0, __ATOMIC_SEQ_CST); }
static __attribute__((unused)) int t_cas(volatile unsigned *p, unsigned a, unsigned b) {
    const int ok = __sync_bool_compare_and_swap(p, a, b);
    if (ok && !g_is_worker && g_late == 2 && g_late_now) { /* the game's thread has a picture, and just now the worker runs again: */
        g_late = 0;                                        /* it finds nothing it could take, and sleeps */
        while (g_parked != 1) give_way();
    }
    return ok;
}

static volatile u32 *t_done(void) {
    if (!g_is_worker && g_gap && !--g_gap) {
        g_stand = 0;
        while (g_q_done != g_q_head) give_way();
    }
    return &g_q_done;
}
static volatile u32 *t_head(void) {
    static u32 old;
    if (!g_is_worker || !g_old_head) return &g_q_head;
    old = g_old_head;
    g_old_head = 0;
    return &old;
}

static void t_sync(void) {
    __sync_synchronize();
    if (!g_is_worker) { g_head_seen = g_q_head; g_quit_seen = g_mv_quit; }
}
static __attribute__((unused)) void LightEvent_Clear(LightEvent *e) {
    int is = 0;
    __atomic_compare_exchange_n(&e->state, &is, -1, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}
static void LightEvent_Signal(LightEvent *e) {
    g_sig_begun++;
    if (__atomic_load_n(&e->state, __ATOMIC_RELAXED) == 0) { /* an older signal waits: nothing to do */
        if (g_asleep) g_void++;
        if (g_parked == 2 && g_q_done == g_head_seen && (g_head_seen != g_q_head || g_quit_seen != g_mv_quit)) {
            /* the new head, or the word to end, is still on its way */
            __atomic_store_n(&e->state, -1, __ATOMIC_SEQ_CST);
            g_took = 1;
        }
    } else {
        __atomic_store_n(&e->state, 0, __ATOMIC_SEQ_CST);
        k_lock(); /* the call to the system */
        if (g_asleep && g_lose > 0) { g_lose--; g_lost++; }
        else __atomic_store_n(&g_asleep, 0, __ATOMIC_SEQ_CST);
        k_unlock();
    }
    __atomic_fetch_add(&g_signals, 1, __ATOMIC_SEQ_CST);
}
static int ev_wait(LightEvent *e, double limit_us) {
    const double t0 = limit_us > 0 ? now_us() : 0;
    for (;;) {
        if (g_hold == 1 && __atomic_load_n(&e->state, __ATOMIC_SEQ_CST) == 0 && g_q_done == g_q_head) {
            const u32 s = g_signals;
            g_took = 0;
            __atomic_store_n(&g_parked, 2, __ATOMIC_SEQ_CST);
            while (g_signals == s && g_hold == 1) give_way();
            __atomic_store_n(&g_parked, 0, __ATOMIC_SEQ_CST);
            if (g_took) { g_took = 0; continue; } /* it looked at the queue, saw nothing new, and sleeps again */
        }
        int is = 0;
        __atomic_store_n(&g_parked, 0, __ATOMIC_SEQ_CST);
        if (__atomic_compare_exchange_n(&e->state, &is, -1, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) break;
        k_lock(); /* the system: it sleeps if there is still no signal */
        g_asleep = __atomic_load_n(&e->state, __ATOMIC_SEQ_CST) < 0;
        k_unlock();
        while (__atomic_load_n(&g_asleep, __ATOMIC_SEQ_CST)) {
            __atomic_store_n(&g_parked, 1, __ATOMIC_SEQ_CST);
            give_way();
            if (limit_us > 0 && now_us() - t0 > limit_us) {
                k_lock();
                g_asleep = 0;
                k_unlock();
                return 1;
            }
        }
    }
    __atomic_store_n(&g_parked, 0, __ATOMIC_SEQ_CST);
    if (g_late) { /* it has its signal, and no time */
        __atomic_store_n(&g_parked, 3, __ATOMIC_SEQ_CST);
        g_late_now = 1;
        const u32 h = g_q_head;
        while (g_late) give_way();
        g_old_head = h; /* (a processor may read the head before the count, though the program has them the other way round) */
        g_late_now = 0;
        __atomic_store_n(&g_parked, 0, __ATOMIC_SEQ_CST);
    }
    if (g_hold && g_q_done != g_q_head) { /* a slow worker: the next picture comes while it has this one, so its signal stays */
        const u32 s = g_sig_begun;
        while ((s32)(g_signals - s) <= 0 && !g_game_waits && g_hold) give_way();
    }
    if (g_hold == 2 && g_q_done == g_q_head) { /* an older signal: nothing to do, but it has not looked yet */
        __atomic_store_n(&g_parked, 3, __ATOMIC_SEQ_CST);
        while (g_q_done == g_q_head && g_hold == 2) give_way();
        __atomic_store_n(&g_parked, 0, __ATOMIC_SEQ_CST);
    }
    return 0;
}
static __attribute__((unused)) void LightEvent_Wait(LightEvent *e) { ev_wait(e, 0); }
/* (a picture takes about a fiftieth of the console's time here: so does the limit) */
static __attribute__((unused)) int LightEvent_WaitTimeout(LightEvent *e, s64 ns) { return ev_wait(e, (double)ns / 1000.0 / 50.0); }
static void svcSleepThread(s64 ns);
typedef Th Thread;
#define R_SUCCEEDED(r) ((r) >= 0)
static int threadJoin(Thread t, u64 ns);
static void threadFree(Thread t) { (void)t; }
/* the hardware test's lines too, for its key movie_lose */
#define HWTEST 1
static __attribute__((unused)) struct { int movie_lose_at, movie_lose_n; } g_cfg;
static __attribute__((unused)) u64 svcGetSystemTick(void) { return 1; }
static __attribute__((unused)) void hwlog_printf(const char *f, ...) { if (strstr(f, "lost on purpose")) { g_keyed++; g_lost++; } }
#define __sync_synchronize() t_sync()
#include "movie_worker_frag.inc" /* main.c: g_mv_ev, mv_kick, mv_wait, mv_thread_fn, stop_movie_worker */
#undef __sync_synchronize
static volatile int g_ended; /* the worker has come to its end */
static int threadJoin(Thread t, u64 ns) {
    (void)ns; /* 2 s on the console, then it closes without the worker */
    while (!g_ended) {
        if (__atomic_load_n(&g_mv_ev.state, __ATOMIC_SEQ_CST) == -1 && __atomic_load_n(&g_parked, __ATOMIC_SEQ_CST) == 1)
            die("the app closes, but the worker sleeps for good and no signal is there");
        give_way();
    }
    th_join(t);
    return 0;
}
static void svcSleepThread(s64 ns) { /* mv_wait: the game's thread waits for a picture */
    (void)ns;
    g_game_waits = 1;
    if (__atomic_load_n(&g_mv_ev.state, __ATOMIC_SEQ_CST) == -1 && __atomic_load_n(&g_parked, __ATOMIC_SEQ_CST) == 1 &&
        g_q_done != g_q_head)
        die("the wake-up is lost: the game waits for a picture, the worker sleeps and no signal is there");
    static u32 done, looks, stand_looks = 6000; /* the looks since a picture was finished; the first stand is longer than a second */
    if (g_q_done != done) { done = g_q_done; looks = 0; }
    looks++;
    while (g_stand && !g_standing) give_way(); /* it has its signal: this look takes until it has begun its picture */
    if (g_standing) {
        g_progress++; /* (this comes to its end, however slow the PC is) */
        if (looks > stand_looks) {
            g_stand = 0;
            stand_looks = 400;
            /* and just now the game's thread gets no time, until the worker has finished and sleeps (it does so by itself on a busy PC) */
            if (looks > 5000) {
                for (const double t0 = now_us(); !g_asleep && now_us() - t0 < 1e6;) give_way();
                g_npaused += g_asleep && g_q_done != done;
            }
        }
    }
    /* A standstill: 5000 looks, and still no picture more. The count is read once more, after the worker's sleep: it may have finished
     * since the look above, and then the game goes on at its next look. */
    const int asleep = g_asleep, idle = looks > 5000 && (asleep || g_late_now);
    if (idle && g_q_done == done)
        die(asleep && done == g_q_head ? "the game stands still: it waits for a picture that nobody has asked for"
                                       : "the game stands still: it waits for a picture that nobody has begun, and the worker sleeps or gets no time");
    give_way();
}

TH_FN(worker) { (void)a; g_is_worker = 1; mv_thread_fn(NULL); g_ended = 1; return 0; }
TH_FN(watch) { /* nothing goes on for 20 seconds: a freeze */
    (void)a;
    u32 last = g_progress, still = 0;
    while (!g_quit_all) {
        nap_ms(50);
        if (g_progress != last) { last = g_progress; still = 0; }
        else if (++still > 400) die("nothing goes on any more");
    }
    return 0;
}
static u64 t_clock(void) { /* every job asks for the time: a count that has passed the queue's end never stops */
    if ((s32)(g_q_done - g_q_head) > 0) die("a picture was decoded by both threads: counted twice");
    if (!g_is_worker) g_own = g_q_done;
    static int in_job; /* the worker asks when it begins a picture and when it has it */
    if (g_is_worker && (in_job = !in_job) && g_stand && g_q_done == g_stand - 1) {
        g_standing = 1;
        while (g_stand) give_way();
        g_standing = 0;
    }
    return 1;
}

/* ---- what movie_native.c needs of the rest ---- */
u8 g_ram_arr[RAM_SIZE + RAM_PAD], g_code_line[RAM_SIZE >> 5];
u8 *g_ram = g_ram_arr, *g_vram;
OpFn g_ops[65536];
u64 g_native_insns;
int g_fast = 1;
void dc_log(const char *f, ...) {
    va_list a;
    if (!strstr(f, "was not begun")) return;
    va_start(a, f);
    if (va_arg(a, unsigned long) != g_own) die("the log names another picture than the one the game's thread decoded");
    va_end(a);
    if (g_standing) die("the game's thread decodes a picture that the worker has begun");
    g_helped++;
}
void mem_code_write_range(u32 off, u32 len) { (void)off; (void)len; }
int gd_read_file(const char *path, u8 **data, u32 *size) { (void)path; (void)data; (void)size; return 0; }
int gd_iso_root(u32 *lba, u32 *size) { (void)lba; (void)size; return 0; }
int gd_iso_find(u32 d, u32 n, const char *name, u32 *lba, u32 *size, int *dir) { (void)d; (void)n; (void)name; (void)lba; (void)size; (void)dir; return 0; }
int gd_read_sectors(u32 fad, u32 count, u8 *dst) { (void)fad; (void)count; (void)dst; return 0; }
u16 mem_read16_slow(u32 a) { (void)a; return 0; }
int pvr_tex_decode_yuv_pica_part(const PvrFrame *f, u32 tcw, u32 tsp, u32 *dst, u32 cols, u32 rows) {
    (void)f; (void)tcw; (void)tsp; (void)dst; (void)cols; (void)rows;
    return 0;
}


/* ---- a made-up movie ---- */
static u64 g_rng = 1;
static u32 rnd(void) { g_rng = g_rng * 6364136223846793005ull + 1442695040888963407ull; return (u32)(g_rng >> 33); }
static u32 below(u32 n) { return rnd() % n; }
static u8 *g_bw;
static u32 g_bits;
static void put(u32 v, u32 n) { while (n--) { if (!(g_bits & 7)) g_bw[g_bits >> 3] = 0; g_bw[g_bits >> 3] |= (u8)((v >> n & 1) << (7 - (g_bits & 7))); g_bits++; } }
static void align(void) { while (g_bits & 7) put(0, 1); }
static void code(u32 c) { align(); put(1, 24); put(c, 8); }
static void puts_b(const char *s) { for (; *s; s++) put((u32)(*s - '0'), 1); }

static int g_dc[3];
static void put_block(int plane) { /* an intra block: its level, and up to three coefficients */
    static const char *const ky[7] = {"100", "00", "01", "101", "110", "1110", "11110"};
    static const char *const kc[7] = {"00", "01", "10", "110", "1110", "11110", "111110"};
    int v = (int)below(224) + 16, d = v - g_dc[plane], n = 0;
    if (d > 63) d = 63;
    if (d < -63) d = -63;
    g_dc[plane] += d;
    while ((d < 0 ? -d : d) >> n) n++;
    puts_b(plane ? kc[n] : ky[n]);
    if (n) put((u32)(d < 0 ? d + (1 << n) - 1 : d), (u32)n);
    for (u32 k = below(4); k; k--) { puts_b("11"); put(below(2), 1); }
    puts_b("10");
}
static void put_intra(void) { for (int b = 0; b < 6; b++) put_block(b < 4 ? 0 : b - 3); }
static void put_motion(int *v, int lo, int hi) { /* a step of at most 3 to a place inside the picture */
    static const char *const k[7] = {"00011", "0011", "011", "1", "010", "0010", "00010"};
    int a = *v - 3 > lo ? *v - 3 : lo, b = *v + 3 < hi ? *v + 3 : hi, t = a + (int)below((u32)(b - a + 1));
    puts_b(k[t - *v + 3]);
    *v = t;
}
/* one picture's slices; type 1 I, 2 P, 3 B; damage: slice 1 begins with eight bits that are no address */
static void put_picture(int type, int mbw, int mbh, int damage) {
    for (int y = 0; y < mbh; y++) {
        int fh = 0, fv = 0, bh = 0, bv = 0;
        code((u32)y + 1);
        put(1 + below(31), 5);
        put(0, 1);
        g_dc[0] = g_dc[1] = g_dc[2] = 128;
        for (int x = 0; x < mbw; x++) {
            const int l = x ? -3 : 0, r = x < mbw - 1 ? 3 : 0, u = y ? -3 : 0, d = y < mbh - 1 ? 3 : 0;
            if (damage && !x && !y) put(0, 8); else put(1, 1); /* the next macroblock */
            /* (the picture's last one is always a long one: the decoder leaves it out when fewer than 23 bits are left) */
            const u32 w = x == mbw - 1 && y == mbh - 1 ? 0 : below(10);
            if (type == 1 || w < 2) {
                puts_b(type == 1 ? "1" : "00011");
                put_intra();
                fh = fv = bh = bv = 0;
                continue;
            }
            g_dc[0] = g_dc[1] = g_dc[2] = 128;
            const int fwd = type == 2 || w > 4, back = type == 3 && w < 8;
            puts_b(type == 2 ? "001" : fwd && back ? "10" : fwd ? "0010" : "010");
            if (fwd) { put_motion(&fh, l, r); put_motion(&fv, u, d); }
            if (back) { put_motion(&bh, l, r); put_motion(&bv, u, d); }
        }
    }
}
#define PICS 24
#define STREAM 0x8C100000u
#define CTX 0x8C010000u
#define DEST(i) (0x8C900000u + (u32)(i) % 4u * 0x40000u)
typedef struct { u32 at, len, used; int type; u8 *want; } Pic;
typedef struct { int w, h, mc; u32 bytes; Pic p[PICS]; } Movie;
static u32 g_end; /* the stream's end in main RAM */

static u32 g_seq_at;
static void put_headers(const Movie *m, int type, int seq) {
    align();
    g_seq_at = g_bits >> 3;
    if (seq) {
        code(0xB3);
        put((u32)m->w, 12); put((u32)m->h, 12); put(1, 4); put(4, 4); put(1000, 18); put(1, 1); put(20, 10); put(0, 3);
        code(0xB8);
        put(0, 27);
    }
    code(0);
    put(0, 10); put((u32)type, 3); put(0xFFFF, 16);
    if (type >= 2) put(1, 4); /* whole pixels off, the smallest range */
    if (type == 3) put(1, 4);
    align();
}
static MnPicParams params(const Movie *m, int type) { MnPicParams pp = {type, 0, 0, 0, 0, 0, m->mc == 0}; return pp; }
static void make_movie(Movie *m, MnDec *d) {
    static const int kind[12] = {1, 2, 3, 3, 2, 3, 3, 2, 3, 3, 2, 3};
    m->w = 320; m->h = below(3) ? 240 : 448; m->mc = (int)below(2);
    m->bytes = (u32)(m->w / 16 * m->h / 16 * 384);
    g_bw = MEM_RAM_PTR(STREAM);
    g_bits = 0;
    for (int i = 0; i < PICS; i++) {
        Pic *p = &m->p[i];
        p->type = kind[i % 12];
        put_headers(m, p->type, i % 12 == 0);
        p->at = g_bits >> 3;
        put_picture(p->type, m->w / 16, m->h / 16, 0);
        code(0xB7);
        p->len = (g_bits >> 3) - p->at;
        /* what the decoder makes of it alone, on this thread */
        const MnPicParams pp = params(m, p->type);
        if (i % 12 == 0 && !mn_sequence(d, g_bw + g_seq_at, 256)) die("the made-up movie's header is not taken");
        p->used = (u32)mn_decode_slices(d, g_bw + p->at, p->len, &pp);
        if (p->used != p->len - 4 || d->v->mb_size * 384 != (int)m->bytes) die("a made-up picture is not read to its end");
        p->want = (u8 *)malloc(m->bytes);
        mn_pack_mb(d, p->want);
        if (i && !memcmp(p->want, m->p[i - 1].want, m->bytes)) die("two made-up pictures are the same");
    }
    g_end = g_bits >> 3;
}

static void wr(u32 a, u32 v) { memcpy(MEM_RAM_PTR(a), &v, 4); }
static u32 rd(u32 a) { u32 v; memcpy(&v, MEM_RAM_PTR(a), 4); return v; }
static int ask(const Movie *m, u32 at, u32 len, int type, u32 dest) { /* the player's call for one picture */
    static Sh4 c;
    wr(CTX + 0x184, (u32)m->mc); wr(CTX + 0x198, (u32)m->w); wr(CTX + 0x19C, (u32)m->h);
    wr(CTX + 0x1AC, 0); wr(CTX + 0x1B0, (u32)type);
    wr(CTX + 0x25C, 0); wr(CTX + 0x260, 0); wr(CTX + 0x280, 0); wr(CTX + 0x284, 0);
    wr(CTX + 0x400, STREAM + at); wr(CTX + 0x404, len);
    for (u32 i = 0; i < 12; i++) wr(CTX + 0x440 + 4 * i, 0);
    wr(CTX + 0x440 + 32, dest); wr(CTX + 0x440 + 36, CTX + 0x500);
    wr(CTX + 0x480, 0);
    c.r[4] = CTX; c.r[5] = CTX + 0x400; c.r[6] = CTX + 0x480; c.r[7] = CTX + 0x440;
    g_game_waits = 0;
    const int ok = mn_call_job(&c, mn_mode());
    g_progress++;
    return ok;
}
static u32 g_npics, g_nafter, g_nheld[2];
static void pause_us(double us) { const double t0 = now_us(); while (now_us() - t0 < us) {} }
static void look(const Movie *m, int i, const char *what) { if (memcmp(MEM_RAM_PTR(DEST(i)), m->p[i].want, m->bytes)) die(what); }

static void play(const Movie *m) {
    static const double k_pause[6] = {0, 0, 1, 10, 100, 1000};
    const int skip = 1 + (int)(g_hold ? 9 + below(PICS - 15) : below(PICS - 6)), burst = g_hold ? 1 + (int)below(2) : 1 + (int)below(5);
    const double wait = k_pause[below(g_hold ? 3 : 6)]; /* (a worker that lags has an older signal waiting) */
    int shown = 0, stopped = 0;
    for (int i = 0; i < PICS; i++) {
        if (i == skip) {
            movie_native_stop_fence(1);
            for (; shown < i; shown++) if (i - shown <= 4) look(m, shown, "a picture queued before START is not there after it");
            stopped = 1;
        }
        /* the moments that are forced need the worker at rest */
        if (g_hold && g_q_head == g_q_done)
            for (u32 k = 0; k < 100000000u && !g_parked; k++) give_way();
        const Pic *p = &m->p[i];
        const int held = g_parked;
        if (!ask(m, p->at, p->len, p->type, DEST(i))) die("a picture is refused");
        if (rd(CTX + 0x480) != p->used) die("the bytes taken from the stream are wrong");
        g_npics++;
        /* (and the worker must have taken this signal before the next picture gives one, or none is left over; it is held
         * with this one if the game's thread has decoded the picture already) */
        if (g_hold && i == shown && mn_mode() == MN_AHEAD) while (__atomic_load_n(&g_mv_ev.state, __ATOMIC_SEQ_CST) == 0 && g_parked < 2) give_way();
        if (held >= 2) { g_nheld[held - 2]++; if (below(2)) movie_native_fence_all(); } /* waited for before the next signal */
        if (stopped) { /* START: the picture is there when the call comes back */
            look(m, i, "after START a picture is not there when the call comes back, or is another");
            if (g_q_done != g_q_head) die("after START a job is left in the queue");
            g_nafter++;
            shown = i + 1;
        } else {
            if (i - shown >= burst) for (; shown <= i; shown++) { /* the transfers that show them */
                movie_native_fence_range(DEST(shown), m->bytes);
                look(m, shown, "a picture is not there when it is shown, or is another");
            }
            if (i - shown >= 3) { /* its place is asked for again by the next */
                movie_native_fence_range(DEST(shown), m->bytes);
                look(m, shown, "a picture is not there when its place is needed, or is another");
                shown++;
            }
        }
        if (below(2)) movie_native_field_end();
        if (wait > 0) pause_us(wait);
    }
    movie_native_fence_all();
    for (; shown < PICS; shown++) look(m, shown, "a picture is missing at the end");
    movie_native_stop_fence(0);
}

/* A film on the console's beat in which the worker does not come from picture `at` on (the head comment's 3.) */
enum { L_ONE = 1, L_ALL, L_LATE, L_MEET, L_STAND, L_KEY, L_GAP };
static u32 g_nlost, g_nhelped, g_nstood, g_nlate, g_ngaps;
static void play_lost(const Movie *m, int how) {
    const int at = !below(3) ? PICS - (how == L_MEET ? 2 : 1) : 1 + (int)below(PICS - 7), s = below(3) ? PICS : (int)below(PICS);
    const int start = how == L_GAP && s <= at ? PICS : s; /* (after START the call waits already, not the field's end) */
    const int keyed = how == L_KEY ? 1 + (int)below(5) : 0;
    const u32 lost0 = g_lost, void0 = g_void, keyed0 = g_keyed;
    u32 helped0 = 0;
    int stood = 0;
    for (int i = 0; i < PICS; i++) {
        const Pic *p = &m->p[i];
        if (i == start) movie_native_stop_fence(1);
        if (i == at) {
            while (!g_asleep || g_q_done != g_q_head) give_way(); /* the worker has done all and sleeps */
            helped0 = g_helped; /* (on a busy PC the game's thread may have helped before: that is no fault) */
            if (how == L_ONE) g_lose = 1;
            if (how == L_ALL) g_lose = 1 << 30;
            if (how == L_LATE) g_late = 1;
            if (how == L_MEET) g_late = 2;
            if (how == L_STAND || how == L_GAP) { g_stand = g_q_head + 1; stood = 1; }
            if (how == L_KEY) { g_cfg.movie_lose_at = (int)g_q_head; g_cfg.movie_lose_n = keyed; }
        }
        if (!ask(m, p->at, p->len, p->type, DEST(i))) die("a picture is refused");
        g_npics++;
        if (i >= start) {
            look(m, i, "after START a picture is not there when the call comes back, or is another");
            if (g_q_done != g_q_head) die("after START a job is left in the queue");
        }
        movie_native_field_end();
        movie_native_field_end();
        if (how == L_GAP && i == at) { /* the last picture asked for is the oldest, and just now it is finished */
            while (!g_standing) give_way();
            movie_native_field_end();
            g_gap = 2 + (int)(g_ngaps % 3u); /* before the second look, the third or the fourth */
            movie_native_field_end();
            look(m, i, "a picture is not there four fields after it was asked for, or is another");
            if (g_gap) die("the end of the field does not look at the count again");
            g_ngaps++;
        }
        if (i) look(m, i - 1, "a picture is not there four fields after it was asked for, or is another");
    }
    movie_native_fence_all();
    look(m, PICS - 1, "a picture is missing at the end");
    movie_native_stop_fence(0);
    const u32 helped = g_helped - helped0, lost = g_lost - lost0;
    if (g_void != void0) die("a kick did not reach the system: after a lost wake-up the worker sleeps on");
    if (how == L_ONE && lost != 1) die("the wake-up that should be lost was not");
    if ((how == L_ALL || how == L_LATE) && helped != (u32)(PICS - at)) die("the worker did not come any more, but the log does not name every picture");
    if ((how == L_MEET || (how == L_ONE && (at == PICS - 1 || at >= start))) && !helped)
        die("the worker did not come, but the log does not say that the game's thread decoded");
    if (how == L_KEY && (g_keyed == keyed0 || (at < PICS - 1 && !helped && keyed > 1))) die("movie_lose loses nothing");
    if (stood && g_stand) die("the worker did not stand in its picture");
    if (how == L_LATE) while (!g_late_now) give_way();
    g_nlate += how == L_LATE || how == L_MEET;
    g_lose = g_late = g_cfg.movie_lose_n = 0;
    g_nlost += lost;
    g_nhelped += helped;
    g_nstood += how == L_STAND;
}

/* The app closes while the worker w has pictures to do. hold 1: an older signal is still there when it has done them (now
 * and then, on a busy PC, the worker has taken it: then it sleeps, and this is a closing like the others). */
static u32 g_nclosed[2];
static void closing(const Movie *m, Th w, int hold) {
    const int n = 2 + (int)below(3);
    g_where = hold ? "closing, held before the signal" : "closing";
    g_movie_native = MN_AHEAD;
    movie_native_set_worker(mv_kick, mv_wait);
    g_hold = hold;
    for (int i = 0; i < n; i++) {
        const Pic *p = &m->p[i];
        if (!ask(m, p->at, p->len, p->type, DEST(i))) die("a picture is refused");
        if (hold && !i) while (__atomic_load_n(&g_mv_ev.state, __ATOMIC_SEQ_CST) == 0) give_way(); /* it has this one: the next one's signal stays */
    }
    int older = 0;
    if (hold) {
        g_game_waits = 1; /* no more pictures: a worker that waits for the next one's signal goes on */
        while (g_q_done != g_q_head || (g_parked != 1 && g_parked != 2)) give_way();
        older = g_parked == 2;
        if (!older) g_hold = 0;
    }
    stop_movie_worker(w);
    if (g_movie_native != MN_SYNC || g_q_done != g_q_head) die("the closing leaves something in the queue");
    for (int i = 0; i < n; i++) look(m, i, "a picture queued before the closing is missing");
    g_hold = 0;
    g_nclosed[older]++;
}
static Th new_worker(void) {
    g_mv_quit = 0;
    g_quit_seen = 0;
    g_ended = 0;
    g_mv_ev.state = -1; /* (LightEvent_Init) */
    return TH_START(worker);
}

int main(int argc, char **argv) {
    const u32 movies = argc > 1 ? (u32)atoi(argv[1]) : 40, damaged = argc > 2 ? (u32)atoi(argv[2]) : 3000;
    const int holds = argc > 3 ? atoi(argv[3]) : 1;
    MnDec *alone = mn_create();
    static Movie m;
    g_mn_clock_us = t_clock;
    const Th dog = TH_START(watch);
    Th w = 0;
    enum { WAYS = 13 };
    static const struct { int mode, worker, hold, lost; const char *name; } k_way[WAYS] = {
        {MN_SYNC, 0, 0, 0, "decoded inside the call"}, {MN_DEFERRED, 0, 0, 0, "deferred"}, {MN_AHEAD, 0, 0, 0, "ahead, no worker"},
        {MN_AHEAD, 1, 0, 0, "ahead"}, {MN_AHEAD, 1, 1, 0, "ahead, held before the signal"}, {MN_AHEAD, 1, 2, 0, "ahead, held after the signal"},
        {MN_AHEAD, 1, 0, L_GAP, "the last picture finished between two looks at the count"},
        {MN_AHEAD, 1, 0, L_ONE, "one wake-up lost"}, {MN_AHEAD, 1, 0, L_ALL, "all wake-ups lost from a picture on"},
        {MN_AHEAD, 1, 0, L_LATE, "the worker woken, but without time"},
        {MN_AHEAD, 1, 0, L_MEET, "the worker woken, but without time until the game's thread decodes"},
        {MN_AHEAD, 1, 0, L_STAND, "the worker stands in a picture and comes back"}, {MN_AHEAD, 1, 0, L_KEY, "wake-ups lost by movie_lose"}};
    const u32 first = (movies + 3) / 4; /* some for the three ways without a worker thread, which starts after them */
    for (u32 n = 0; n < first + movies; n++) {
        make_movie(&m, alone);
        if (n == first) w = new_worker();
        for (u32 k = n < first ? 0 : 3; k < (n < first ? 3u : (u32)WAYS); k++) {
            if ((k_way[k].hold || k_way[k].lost) && !holds) continue;
            g_where = k_way[k].name;
            g_movie_native = k_way[k].mode;
            movie_native_set_worker(k_way[k].worker ? mv_kick : NULL, k_way[k].worker ? mv_wait : NULL);
            g_hold = k_way[k].hold;
            if (k_way[k].lost) play_lost(&m, k_way[k].lost);
            else play(&m);
            g_hold = 0;
            while (n >= first && g_parked != 1) give_way(); /* the worker sleeps before the next way begins */
        }
        if (n >= first) { /* the app closed in this movie, and the next one's worker */
            closing(&m, w, 0);
            if (holds) closing(&m, new_worker(), 1);
            if (n + 1 < first + movies) w = new_worker();
        }
        for (int i = 0; i < PICS; i++) free(m.p[i].want);
    }
    if (g_rs.failures) die("a picture failed");

    /* damaged pictures, inside the call: slice 1 without an address in a fresh set of frames, then bits turned at random */
    g_where = "a damaged first slice";
    g_movie_native = MN_SYNC;
    movie_native_set_worker(NULL, NULL);
    u32 hurt = 0;
    for (u32 n = 0; n < damaged; n++) {
        const int first = n < 8;
        m.w = 320; m.h = (n / 4 & 1) ? 240 : 448; m.mc = (int)(n & 1);
        m.bytes = (u32)(m.w / 16 * m.h / 16 * 384);
        const int type = first || n % 12 == 8 ? 1 : 1 + (int)below(3);
        g_bw = MEM_RAM_PTR(STREAM);
        g_bits = 0;
        if (first) { mn_destroy(g_jdec); g_jdec = NULL; } /* the first of the three frames is the next to be filled */
        put_headers(&m, type, first || n % 12 == 8);
        const u32 at = g_bits >> 3;
        put_picture(type, m.w / 16, first ? 3 : 1 + (int)below(3), first);
        code(0xB7);
        const u32 len = (g_bits >> 3) - at;
        if (!first) {
            g_where = "bits turned at random";
            for (u32 k = 1 + below(12); k; k--) g_bw[at + 4 + below(len - 4)] ^= (u8)(1u << below(8));
        }
        if (!ask(&m, at, len, type, DEST(0)) && first) die("the damaged picture is refused before it is decoded");
        if (!t_guards_ok(g_jdec->v->frames_data)) die("the memory beside the frames was written");
        hurt++;
    }
    g_quit_all = 1;
    th_join(dog);
    if (g_nstood && !g_npaused) die("the long stand did not end while the game's thread had no time");
    if (holds && movies && (g_nheld[0] < movies || g_nheld[1] < movies)) { printf("(%u and %u) ", g_nheld[0], g_nheld[1]); die("the bad moments did not come up"); }
    printf("movie_worker: OK: %u pictures of %u movies, %u of them after START, %u and %u at the two bad moments, each there in time and none decoded twice; "
           "%u wake-ups lost and %u times a worker without time: %u pictures decoded by the game's thread instead, none that the worker had begun (%u times it "
           "stood in one, once ending while the game's thread had no time); %u finished between two looks of the game's thread; %u closings in a movie, %u of them with an older signal waiting; %u damaged pictures write nothing outside the frames\n",
           g_npics, first + movies, g_nafter, g_nheld[0], g_nheld[1], g_nlost, g_nlate, g_nhelped, g_nstood, g_ngaps, g_nclosed[0] + g_nclosed[1], g_nclosed[1], hurt);
    return 0;
}

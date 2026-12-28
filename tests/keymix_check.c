/* The switch mixer (source/core/keymix.h, keymix.c) against stand-ins for the switches and the renderer:
 *
 *   - the pattern: of every 16 pictures one has every switch on and one none; each switch is on in half of the others,
 *     any two agree in half, and a picture says nothing about the next; the fold of the first 4,096 words is the one
 *     that tests/keymix_tool_check.py prints for the report tool's copy of it (tests/run.sh compares the two)
 *   - the table: only a switch that is on at the start is mixed, the others keep their value and are named; other bits
 *     of a switch's variable are never touched; the line that names the rows, which the report tool reads, fits a line
 *     of the 3DS log (hw.h HWLOG_LINE_MAX, main.c keymix_begin) with every row in it
 *   - the change: once a STARTRENDER, after the platform's hook has had the finished picture with the switches it was
 *     drawn with, and the word reported is the pattern's
 *   - without keymix_start() nothing is changed and no hook is taken
 *   - a door's other side runs what the lookup finds behind the native, and never more than the slice holds
 *   - the extra work for the render job (source/core/extrawork.h, extrawork.c): of every 8 pictures each kind has one and
 *     two have none, whatever the switches are, and its fold is the one of tests/keymix_price_check.py; the job of a
 *     picture gets the kind that was set for it; each kind reads and writes as much as the log says, inside its own
 *     buffers and never in the picture; without memory for them there is no extra work, and nothing is left behind
 */
#include "core/keymix.c"
#include "core/extrawork.c"
#include <math.h>
#include <stdlib.h>

/* the stand-ins: every variable that the table names (a new row's switch needs one here) */
int g_walkcf_on = 63, g_nj_draw = 3 | 16;
int g_trifar_on = 1, g_onepass = 63, g_routines = 255, g_ta_stripjob = 1, g_mx_leaf = 255, g_nj_clip = 7, g_hidden_on = 1, g_ta_stripidx = 1, g_objfar_on = 1, g_tails_once,
    g_offscreen = 7, g_unseen_on = 1, g_whole_on = 1, g_trails = TRL_BUILT, g_water = 31;
const unsigned g_whole_row_count = 1; /* whole.h: a set that has whole functions */
void (*g_pvr_render_hook)(const PvrFrame *frame);
int g_ta_job_deferred;
static int g_released, g_lookups;
void ta_frame_release(const PvrFrame *f) { (void)f; g_released++; }
int native_lookup(u32 pc, RecompFront *fe) { (void)pc; (void)fe; g_lookups++; return 0; }
int game_native_lookup(u32 pc, RecompFront *fe) { (void)pc; (void)fe; g_lookups++; return 0; }
int game_native2_lookup(u32 pc, RecompFront *fe) { (void)pc; (void)fe; g_lookups++; return 0; }
int trails_lookup(u32 pc, RecompFront *fe) { (void)pc; (void)fe; return 0; }

/* the block behind a door: what the lookups say, and who ran */
enum { BLOCK = 1, SHORTER, STEP };
static int g_behinds, g_ran, g_block_n;
static void block(Sh4 *c) { (void)c; g_ran = BLOCK; }
static void shorter(Sh4 *c) { (void)c; g_ran = SHORTER; }
static void one_step(Sh4 *c, u16 op) { (void)c; (void)op; g_ran = STEP; }
u8 g_ram_arr[RAM_SIZE + RAM_PAD]; /* the single step's fetch: an opcode 0 everywhere */
OpFn g_ops[65536] = {one_step};
u16 mem_read16_slow(u32 a) { (void)a; return 0; }
void recomp_lookup_behind(u32 pc, RecompFront *fe) {
    g_behinds++;
    fe->pc = pc;
    fe->n = g_block_n;
    fe->fn = block;
}
const RecompFront *recomp_lookup_fit(u32 pc, s32 budget) {
    static RecompFront fit;
    fit.pc = pc;
    fit.n = 2;
    fit.fn = shorter;
    return budget >= 2 ? &fit : 0;
}

static int g_bad;
static void check(int ok, const char *what) {
    if (!ok) { g_bad++; printf("wrong: %s\n", what); }
}

static u32 g_drawn[4096], g_kind[4096], g_drawn_n;
static const PvrFrame *g_seen;
static void platform_hook(const PvrFrame *f) { /* the renderer: the switches as the finished picture had them, its job's kind */
    g_seen = f;
    if (g_drawn_n < 4096) g_kind[g_drawn_n] = keymix_extra(), g_drawn[g_drawn_n++] = keymix_word();
}

static void pattern(void) {
    enum { N = 16384 };
    static u32 w[N + 1];
    u32 fold = 2166136261u;
    for (u32 n = 0; n <= N; n++) w[n] = keymix_pattern(n);
    for (u32 n = 0; n < 4096; n++) fold = (fold ^ w[n]) * 16777619u;
    for (u32 b = 0; b < N / 16; b++) {
        int on = 0, off = 0;
        for (u32 k = 0; k < 16; k++) { on += w[b * 16 + k] == 0xFFFFFFFFu; off += w[b * 16 + k] == 0; }
        if (on != 1 || off != 1) { check(0, "one picture of 16 with all on and one with all off"); break; }
    }
    double worst = 0, pair = 0, next = 0; /* in standard errors */
    int n = 0;
    static int ok[N];
    for (int t = 0; t < N; t++) n += ok[t] = w[t] != 0 && w[t] != 0xFFFFFFFFu;
    for (int i = 0; i < 32; i++) {
        int s = 0;
        for (int t = 0; t < N; t++) if (ok[t]) s += w[t] >> i & 1 ? 1 : -1;
        worst = fmax(worst, fabs(s / sqrt(n)));
        for (int j = 0; j < 32; j++) {
            int a = 0, m = 0, l = 0;
            for (int t = 0; t < N; t++) {
                if (ok[t]) a += ((w[t] >> i ^ w[t] >> j) & 1) ? -1 : 1;
                if (ok[t] && t + 1 < N && ok[t + 1]) { m++; l += ((w[t] >> i ^ w[t + 1] >> j) & 1) ? -1 : 1; }
            }
            if (i != j) pair = fmax(pair, fabs(a / sqrt(n)));
            next = fmax(next, fabs(l / sqrt(m)));
        }
    }
    check(worst < 4, "a switch is on in half of the pictures");
    check(pair < 5, "two switches agree in half of the pictures");
    check(next < 5, "a picture says nothing about the next");
    printf("pattern %d fold %08X\n", KEYMIX_PATTERN, fold);
}

/* the other side of the door at pc with left instructions left in the slice: who must run, and how many lookups so far */
static Sh4 g_door;
static void behind(u32 pc, s32 left, int who, int lookups) {
    g_door.pc = pc;
    g_door.slice_left = left;
    keymix_behind(&g_door);
    if (g_ran == who && g_behinds == lookups) return;
    printf("door %08X, %d left: ran %d, %d lookups\n", pc, left, g_ran, g_behinds);
    check(0, "a door's other side");
}

/* ------------------------------------------------------------ the extra work */

static void extra_pattern(void) {
    enum { N = 65536 };
    static u8 k[N + 1];
    static u32 at[XW_N][8];
    u32 fold = 2166136261u;
    for (u32 n = 0; n <= N; n++) k[n] = (u8)extrawork_pattern(n);
    for (u32 n = 0; n < 4096; n++) fold = (fold ^ k[n]) * 16777619u;
    for (u32 b = 0; b < N / 8; b++) {
        int times[XW_N] = {0};
        for (u32 i = 0; i < 8; i++) times[k[b * 8 + i] % XW_N]++, at[k[b * 8 + i] % XW_N][i]++;
        int right = times[XW_NONE] == 2;
        for (u32 q = 1; q < XW_N; q++) right &= times[q] == 1;
        if (!right) { check(0, "of eight pictures each kind has one and two have none"); break; }
    }
    double worst = 0, with = 0; /* in standard errors */
    for (u32 q = 0; q < XW_N; q++)
        for (u32 i = 0; i < 8; i++) {
            const double p = q ? 1 / 8.0 : 1 / 4.0, m = N / 8;
            worst = fmax(worst, fabs(at[q][i] - m * p) / sqrt(m * p * (1 - p)));
        }
    check(worst < 4, "a kind has every place of the eight equally often");
    for (u32 q = 1; q < XW_N; q++) /* a kind against each switch, in its own picture and in the ones beside it */
        for (int i = 0; i < 32; i++)
            for (int d = -1; d <= 1; d++) {
                int on = 0, all = 0;
                for (u32 t = 1; t < N; t++) {
                    const u32 w = keymix_pattern(t);
                    if (k[t + (u32)d] == q && w && w != 0xFFFFFFFFu) all++, on += w >> i & 1 ? 1 : -1;
                }
                with = fmax(with, fabs(on / sqrt(all)));
            }
    check(with < 4.5, "a kind says nothing about the switches"); /* the largest of 576 */
    printf("extra pattern %d fold %08X\n", EXTRAWORK_PATTERN, fold);
}

/* memory with a fence on both sides; the refuse-th request gets none */
enum { FENCE = 256 };
static struct { u8 *raw, *p; u32 n; } g_mem[8];
static int g_taken, g_given, g_refuse;
static void *take(u32 n) {
    if (g_taken == g_refuse) { g_refuse = -1; return NULL; }
    u8 *const raw = malloc(n + 2 * FENCE + 32), *const p = (u8 *)(((uintptr_t)raw + FENCE + 31) & ~(uintptr_t)31);
    memset(raw, 0xEE, n + 2 * FENCE + 32);
    g_mem[g_taken].raw = raw;
    g_mem[g_taken].p = p;
    g_mem[g_taken++].n = n;
    return p;
}
static int fences_whole(void) {
    for (int i = 0; i < g_taken; i++) {
        if (!g_mem[i].raw) continue;
        for (u8 *q = g_mem[i].raw; q < g_mem[i].p; q++) if (*q != 0xEE) return 0;
        for (u8 *q = g_mem[i].p + g_mem[i].n; q < g_mem[i].raw + g_mem[i].n + 2 * FENCE + 32; q++) if (*q != 0xEE) return 0;
    }
    return 1;
}
static void give(void *p) {
    for (int i = 0; i < g_taken; i++)
        if (g_mem[i].p == p && g_mem[i].raw) { free(g_mem[i].raw); g_mem[i].raw = NULL; g_given++; return; }
    check(0, "only what was taken is given back, once");
}

/* a clock for the calibration: every reading is g_step ticks after the last */
static u64 g_now, g_step;
static u64 tick(void) { return g_now += g_step; }

static const void *g_cleaned;
static u32 g_cleaned_n;
static int g_cleans, g_ctx;
static void clean(void *ctx, const void *p, u32 n) { g_cleans += ctx == &g_ctx; g_cleaned = p; g_cleaned_n = n; }

/* how many of the words differ from b */
static u32 other_than(const u32 *p, u32 words, u32 b) {
    u32 n = 0;
    for (u32 i = 0; i < words; i++) n += p[i] != b;
    return n;
}

static void extra_memory(void) {
    char line[512];
    extrawork_run(XW_WRITE, NULL, NULL, NULL); /* nothing is open: nothing happens */
    check(!extrawork_ready() && !extrawork_say(0, line, sizeof line), "closed at the start");
    for (int i = 0; i < 4; i++) {
        g_taken = g_given = 0;
        g_refuse = i;
        check(!extrawork_open(take, give, NULL, 0) && !extrawork_ready() && g_taken == g_given, "without one buffer the others go back");
        extrawork_say(0, line, sizeof line);
        check(!strcmp(line, "keymix: no extra work: not enough memory for its buffers"), line);
        check(!extrawork_say(1, line, sizeof line), "and no amounts");
    }
    g_refuse = -1;
    /* the clock: 2 ms of math, never less than the trial nor more than forty times it */
    const struct { u64 step; u32 ms, rounds; } k_clock[] = {
        {0, 268111, MATH_TRY}, {53622, 268111, 200002}, {1, 268111, 40 * MATH_TRY}, {1u << 30, 268111, MATH_TRY}};
    for (int i = 0; i < 4; i++) {
        g_taken = g_given = 0;
        g_step = k_clock[i].step;
        check(extrawork_open(take, give, tick, k_clock[i].ms) && g_xw.rounds >= k_clock[i].rounds - 2 && g_xw.rounds <= k_clock[i].rounds,
              "the rounds that 2 ms take");
        extrawork_close();
        check(g_taken == 4 && g_given == 4 && !extrawork_ready(), "everything goes back at the end");
    }
    g_taken = g_given = 0;
    check(extrawork_open(take, give, NULL, 0) && extrawork_open(take, give, NULL, 0) && g_taken == 4, "opened once");

    /* the loops, one by one, on a picture whose every word is a number of its own */
    enum { TRIS = 3000, WORDS = TRIS * 3 * VERT_WORDS };
    _Static_assert(sizeof(PvrVert) == VERT_WORDS * 4, "a vertex is seven words");
    static u32 verts[WORDS + 16], was[WORDS + 16];
    for (u32 i = 0; i < WORDS + 16; i++) verts[i] = was[i] = 0x40000000u + i;
    PvrFrame f;
    memset(&f, 0, sizeof f);
    f.verts = (PvrVert *)(void *)verts;
    f.ntris = TRIS;
    f.frame_id = 77;
    u32 *const nearb = g_xw.nearb, *const farb = g_xw.farb, *const w = g_xw.writeb, *const o = g_xw.outb;
    memset(w, 0xEE, WRITE_BYTES * WRITE_PIECES);
    memset(o, 0xEE, COPY_BYTES);
    extrawork_run(XW_MATH, &f, clean, &g_ctx);
    extrawork_run(XW_NEAR, &f, clean, &g_ctx);
    extrawork_run(XW_FAR, &f, clean, &g_ctx);
    extrawork_run(XW_NONE, &f, clean, &g_ctx);
    check(!other_than(w, WRITE_BYTES * WRITE_PIECES / 4, 0xEEEEEEEEu) && !other_than(o, COPY_BYTES / 4, 0xEEEEEEEEu)
              && !other_than(nearb, NEAR_BYTES / 4, 0x11111111u) && !other_than(farb, FAR_BYTES * FAR_PIECES / 4, 0x22222222u),
          "math, near and far write nothing");
    check(g_xw.far_at == 1, "the next piece of far");
    for (u32 i = 0; i < 3; i++) { /* the two pieces in turn, each whole */
        const u32 at = (i & 1) * (WRITE_BYTES / 4);
        memset(w, 0xEE, WRITE_BYTES * WRITE_PIECES);
        extrawork_run(XW_WRITE, &f, clean, &g_ctx);
        check(other_than(w + at, WRITE_BYTES / 4, 0xEEEEEEEEu) == WRITE_BYTES / 4
                  && other_than(w, WRITE_BYTES * WRITE_PIECES / 4, 0xEEEEEEEEu) == WRITE_BYTES / 4, "write fills its piece and nothing else");
        check(w[at] == 77 && w[at + 6] == 83 && w[at + WRITE_BYTES / 4 - 1] == 83, "in vertices of seven words");
    }
    check(!g_cleans && !other_than(o, COPY_BYTES / 4, 0xEEEEEEEEu), "none of these cleans");
    extrawork_run(XW_CLEAN, &f, clean, &g_ctx);
    check(g_cleans == 1 && g_cleaned == o && g_cleaned_n == WRITE_BYTES && other_than(o, COPY_BYTES / 4, 0xEEEEEEEEu) == WRITE_BYTES / 4,
          "clean writes as much and cleans just that");
    memset(o, 0xEE, COPY_BYTES);
    extrawork_run(XW_COPY, &f, clean, &g_ctx);
    check(g_cleans == 2 && g_cleaned == o && g_cleaned_n == COPY_BYTES, "copy cleans what it wrote");
    int right = 1;
    const u32 step = (WORDS - COPY_LONGEST) / (COPY_STRIPS - 1);
    u32 last = 0, read = 0;
    for (u32 j = 0, n = 0; j < COPY_STRIPS; j++) { /* the triangles of the strips, written out the plain way */
        const u32 ns = 6 + (j & 1);
        read += ns * COPY_IN_WORDS * 4;
        for (u32 t = 0; t + 2 < ns; t++)
            for (u32 v = 0; v < 3; v++)
                for (u32 q = 0; q < VERT_WORDS; q++, n++) {
                    const u32 at = j * step + 8 * (t & 1 ? (v == 0 ? t + 1 : v == 1 ? t : t + 2) : t + v) + q;
                    right &= o[n] == 0x40000000u + at;
                    last = at > last ? at : last;
                }
        if (j == COPY_STRIPS - 1) right &= n == COPY_BYTES / 4;
    }
    check(right, "copy writes the strips' triangles, all of its buffer");
    check(read == COPY_READ && last < WORDS && last > WORDS - COPY_LONGEST - COPY_STRIPS, "from the whole of the picture and not past its end");
    f.ntris = 0;
    extrawork_run(XW_COPY, &f, NULL, NULL);
    check(!other_than(o, COPY_BYTES / 4, 0x22222222u), "an empty picture's job copies from the work's own memory");
    f.ntris = 1; /* 21 words, less than a strip */
    extrawork_run(XW_COPY, &f, NULL, NULL);
    check(!other_than(o, COPY_BYTES / 4, 0x22222222u) && g_cleans == 2, "a tiny one too, and without a renderer nothing is cleaned");
    f.ntris = TRIS;
    check(!memcmp(verts, was, sizeof verts) && fences_whole(), "no kind writes in the picture or outside its buffers");
    check(extrawork_runs(XW_COPY) == 3 && extrawork_runs(XW_WRITE) == 3 && extrawork_runs(XW_MATH) == 1, "the count of the runs");
    g_extrawork_plant = 1;
    extrawork_run(XW_COPY, &f, clean, &g_ctx);
    check(memcmp(verts, was, sizeof verts), "the planted fault does");
    g_extrawork_plant = 0;
    extrawork_say(0, line, sizeof line);
    check(!strcmp(line, "keymix: extra work pattern 1 kinds 1 math 2 near 3 far 4 write 5 clean 6 copy"), line);
    extrawork_say(1, line, sizeof line);
    check(!strcmp(line, "keymix: extra work KB read+written: math 0+0 near 1792+0 far 400+0 write 0+400 clean 0+400 copy 229+416;"
                        " math 20000 rounds, buffers 2479 KB"), line);
}

/* the mixer with the extra work, alone (keymix=2) and with the switches (3) */
static void extra_mixed(void) {
    char line[512];
    static PvrFrame f;
    for (int what = KEYMIX_EXTRA; what <= (KEYMIX_EXTRA | KEYMIX_SWITCHES); what++) {
        const int both = what & KEYMIX_SWITCHES;
        g_what = g_extra_on = 0; /* as at a start */
        g_extra = g_mask = g_n = g_drawn_n = 0;
        g_pvr_render_hook = platform_hook;
        g_walkcf_on = 5;
        g_nj_draw = 3 | 16;
        check(keymix_start(what) == (both ? 5 : 1) && keymix_mask() == (both ? 0x1Du : 0u) && !keymix_extra(), "the start of the extra work");
        check(!!keymix_say(0, line, sizeof line) == both && keymix_say(4, line, sizeof line) && keymix_say(5, line, sizeof line),
              "the lines of what is on, and no others");
        for (u32 n = 0; n < 4000; n++) {
            g_pvr_render_hook(&f);
            if (keymix_extra() != extrawork_pattern(n) || keymix_word() != (both ? keymix_pattern(n) & 0x1D : 0)) {
                check(0, "the kind is the pattern's, with the switches and without");
                break;
            }
            if (!both && (g_walkcf_on != 5 || g_nj_draw != (3 | 16))) { check(0, "keymix=2 touches no switch"); break; }
        }
        check(g_kind[0] == 0, "the first job has none");
        for (u32 n = 1; n < 4000; n++)
            if (g_kind[n] != extrawork_pattern(n - 1)) { check(0, "a picture's job gets the kind that was set for the picture"); break; }
    }
    extrawork_close();
    g_what = g_extra_on = 0;
    g_pvr_render_hook = platform_hook;
    check(keymix_start(KEYMIX_EXTRA) == 0 && g_pvr_render_hook == platform_hook, "without its memory the extra work takes nothing");
}

int main(void) {
    char line[2048];
    pattern();
    for (u32 i = 0; i < ROWS; i++) {
        check(k_row[i].name && k_row[i].var && k_row[i].bits, "a row has a name, a switch and its bits");
        for (u32 j = 0; j < i; j++)
            check(strcmp(k_row[i].name, k_row[j].name) && (k_row[i].var != k_row[j].var || !(k_row[i].bits & k_row[j].bits)),
                  "a row has a name and bits of its own");
        const char *dot = strchr(k_row[i].name, '.');   /* the reader of a table takes the bits from the name */
        check(!dot || (u32)strtoul(dot + 1, NULL, 10) == (u32)k_row[i].bits, "the number in a row's name is its bits");
    }
    /* what follows uses the first six rows: later ones are off, so that a new row changes nothing here */
    for (u32 i = 6; i < ROWS; i++) *k_row[i].var &= ~k_row[i].bits;

    /* not started: nothing is taken, nothing is on in the word */
    g_pvr_render_hook = platform_hook;
    check(keymix_word() == 0 && keymix_mask() == 0 && g_pvr_render_hook == platform_hook, "off until it is started");

    /* Tails drawn as the game does (the second row), njdraw 3 and a bit that is no row, the lights' switch off (the sixth) */
    g_walkcf_on = 5;
    check(keymix_start(KEYMIX_SWITCHES) == 4, "four rows of the six are on");
    check(g_lookups == 3, "the natives' own samples are made before the switches are read");
    check(keymix_mask() == 0x1D, "the mask");
    check(keymix_start(KEYMIX_SWITCHES) == 4 && g_pvr_render_hook != platform_hook, "a second start changes nothing");
    check(keymix_say(0, line, sizeof line) == (int)strlen(line), "the length of a line");
    check(!strcmp(line, "keymix: pattern 1 mask 1D rows 1 walkcf.1 4 walkcf.4 8 njdraw.1 10 njdraw.2"), line);
    keymix_say(1, line, sizeof line);
    static const char k_left[] = "keymix: left out: tails_once (off at the start), routines.32768 (off at the start)";
    check(!strncmp(line, k_left, sizeof k_left - 1) && (ROWS > 6 || !line[sizeof k_left - 1]), line);
    check(keymix_say(2, line, sizeof line) == 0 && !line[0], "no row that changes the instruction count, no line");
    for (u32 i = 6; i < ROWS; i++) {
        if (!k_row[i].counts) continue;
        g_mask |= 1u << i;
        keymix_say(2, line, sizeof line);
        check(keymix_counts() && strstr(line, k_row[i].name), "a mixed row that changes the instruction count is named");
        g_mask &= ~(1u << i);
    }
    check(!keymix_counts(), "the other rows do not change the instruction count");
    check(keymix_say(3, line, sizeof line) == 0 && !line[0], "no row whose work another core does, no line");
    for (u32 i = 0; i < ROWS; i++) {
        check(moves(&k_row[i]) ||
                  (k_row[i].var != &g_ta_stripjob && k_row[i].var != &g_ta_stripidx && k_row[i].var != &g_offscreen &&
                   k_row[i].var != &g_unseen_on && k_row[i].var != &g_tails_once),
              "what is done with the strips changes another core's work");
        if (!moves(&k_row[i])) continue;
        g_mask |= 1u << i;
        keymix_say(3, line, sizeof line);
        check(strstr(line, "keymix: done by another core beside the next picture: ") == line && strstr(line, k_row[i].name),
              "a row whose work another core does is named");
        g_mask &= ~(1u << i);
    }
    for (int i = 4; i < KEYMIX_LINES; i++) check(!keymix_say(i, line, sizeof line) && !line[0], "no extra work, no line of it");
    char small[24];
    keymix_say(0, small, sizeof small);
    check(strlen(small) < sizeof small, "a short line is cut, not overrun");
    const u32 four = g_mask;
    g_mask = (u32)((1ull << ROWS) - 1u);
    check(keymix_say(0, line, sizeof line) < 767 - 8, "with every row mixed the row line is no longer than the 3DS log's");
    g_mask = four;

    /* the pictures: picture 0 is drawn with the switches as they were, picture n + 1 with the pattern's word n */
    static PvrFrame f[2];
    for (u32 n = 0; n < 4000; n++) {
        void (*const mine)(const PvrFrame *) = g_pvr_render_hook;
        mine(&f[n & 1]);
        const u32 want = keymix_pattern(n) & 0x1D;
        if (keymix_word() != want) { check(0, "the word is the pattern's"); break; }
        if (g_walkcf_on != (int)((want & 1) | (want & 4)) || g_nj_draw != (int)(16 | (want >> 3 & 3))) {
            check(0, "the switches are the word's, their other bits are left alone");
            break;
        }
        if (g_seen != &f[n & 1]) { check(0, "the platform's hook gets the picture"); break; }
    }
    check(g_drawn_n == 4000 && g_drawn[0] == 0x1D, "picture 0 has the switches as they were");
    for (u32 n = 1; n < 4000; n++)
        if (g_drawn[n] != (keymix_pattern(n - 1) & 0x1D) || g_kind[n]) { check(0, "the change comes after the platform's hook"); break; }
    check(keymix_pictures() == 4000, "one change a STARTRENDER");
    check(g_released == 0, "the frame's end is the platform's hook's");
    const u32 w = keymix_word();
    keymix_flip(1);
    check(keymix_word() == (w ^ 4), "the planted fault turns the second mixed row over");

    /* a door's other side: the block, a shorter one when the slice is nearly over, else one instruction; looked up once
     * until code is written */
    const u32 path = 0x8C089738u, range = 0x8C09190Cu;
    g_block_n = 16;
    behind(path, 100, BLOCK, 1);
    behind(path, 16, BLOCK, 1);
    behind(path, 15, SHORTER, 1);
    behind(path, 1, STEP, 1);
    behind(range, 16, BLOCK, 2);
    behind(path, 16, BLOCK, 2);
    g_door.code_gen++; /* code was written: looked up anew */
    behind(path, 16, BLOCK, 3);

    extra_pattern();
    extra_memory();
    extra_mixed();

    printf("%s\n", g_bad ? "FAIL" : "the pattern, the table, the moment, the log's lines, the doors and the extra work");
    return g_bad != 0;
}

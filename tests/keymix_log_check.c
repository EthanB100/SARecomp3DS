/* What a mixed run of the hardware test writes about its render jobs (frames.csv's columns mix, extra, jobf, job_us and
 * extra_us), made here by the console's own lines and read back by the report tool (tests/keymix_log_check.py). Host only,
 * no game data.
 *
 * The lines are cut out unchanged by tests/cut_functions.py: from source/platform/3ds/pvr_c3d.c what a job is given when it
 * is posted, its clock, the note of one that has ended and the note's way into a row; from main.c the header, the number a
 * row has and the row's last columns. They run with the real mixer and the real extra work (tests/keymix_check.c, whose
 * stand-ins for the switches serve here too) in a model of the game's loop:
 *
 *   - a picture lasts two fields, some one or three; its STARTRENDER lies inside a field, and the counter of the fields goes
 *     up when that field is over (hw/dc_hw.c)
 *   - its job is joined in the same field, in one of the next two, or only at the next STARTRENDER, so a field may end two
 *     jobs; now and then there was no memory for it and the picture is built without a job
 *   - the clock moves only by what the model says a job takes: 2 ms or so for the extra work, and the rest of it
 *
 * A picture beside a job with a kind of extra work takes longer by a known amount, so the prices the tool prints are known.
 * usage: keymix_log_check FOLDER WHAT   writes FOLDER/frames.csv, log.txt and truth.csv (one line a picture: its first
 * field, the kind of the job beside it, that job's time and the extra work's part, 0 without a job). WHAT: the key's value,
 * 2 or 3. */
#define main keymix_check_main /* the mixer, the extra work and their stand-ins; the check itself is not run */
#include "keymix_check.c"
#undef main

/* ---- the names in the cut lines ---- */
#define HWTEST 1
#define TICKS_PER_MS 268111.856
typedef struct { int built; } RjResult;
typedef struct RjJob {
    const PvrFrame *f;
    int tgt;
    RjResult res;
    int timed;
    u32 extra, field;
    u64 extra_ticks, job_ticks;
} RjJob;
static RjJob g_rj;
static int g_rj_open;
static struct { int keymix; } g_cfg;
static struct { u64 frames; } g_stats;
#define dc_stats() (&g_stats)
enum { EW_C3D_JOIN = 1, RJ_STEP_RELEASE = 1 };
static u32 g_emu_where, g_hw_frame;
static u32 emu_where_set(u32 w) { const u32 was = g_emu_where; g_emu_where = w; return was; }

static u64 g_clock, g_extra_len, g_build_len; /* the job's clock, and how long the model's next job takes */
static u64 svcGetSystemTick(void) { return g_clock; }
static void rj_extra_clean(void *ctx, const void *p, u32 n) { (void)ctx, (void)p, (void)n; }
static void rj_build(RjJob *j, int *tgt, RjResult *r) { (void)j, (void)tgt; r->built++; g_clock += g_build_len; }
static void render_job_step(int step) { (void)step; }
static void rj_apply(const RjJob *j) { (void)j; }
static void timed_extrawork(u32 kind, const PvrFrame *f, void (*clean_)(void *, const void *, u32), void *ctx) {
    extrawork_run(kind, f, clean_, ctx);
    g_clock += g_extra_len;
}
static void render_job_join(void);

static FILE *g_csv;
static void hwlog_csv(const char *p, u32 n) { fwrite(p, 1, n, g_csv); }

#define extrawork_run timed_extrawork
#include "keymix_log_job.inc" /* pvr_c3d.c: the notes, rj_note, pvr_c3d_job_take, rj_join, rj_job_main */
#undef extrawork_run
#include "keymix_log_csv.inc" /* main.c: the columns' names, put_u, put_xs */

static void render_job_join(void) { rj_job_main(&g_rj); } /* (when the job ran is no matter: it writes only to itself) */

/* ---- the model ---- */
static u32 g_seed = 20261223u;
static u32 dice(u32 n) { g_seed ^= g_seed << 13; g_seed ^= g_seed >> 17; g_seed ^= g_seed << 5; return g_seed % n; }
static double wander(void) { /* about a normal distribution, spread 1 */
    double s = -6.0;
    for (int i = 0; i < 12; i++) s += dice(10001) / 10000.0;
    return s;
}

#define MS (TICKS_PER_MS)
static const double k_extra_ms[XW_N] = {0, 2.0, 1.6, 1.3, 1.1, 1.7, 2.4}; /* what the extra work takes ... */
static const double k_loss_ms[XW_N] = {0, 0.0, 0.2, 0.8, 0.5, 1.0, 1.0}; /* ... and what the picture beside it loses */
static int g_async, g_pictures;
static u32 g_job_kind;                /* the kind of the job posted last, as the pattern has it */
static FILE *g_truth;

static void the_renderer(const PvrFrame *f) { /* STARTRENDER: the renderer's hook with the finished picture */
    rj_join();
    RjJob *const j = &g_rj;
    const int async = g_async;
    memset(j, 0, sizeof *j);
    j->f = f;
#include "keymix_log_post.inc" /* pvr_c3d.c rj_render: what a job is given */
    /* the truth, by the pattern and the model alone: the finished picture is number g_pictures - 1 */
    g_job_kind = async && g_pictures ? extrawork_pattern((u32)g_pictures - 1u) : 0;
    g_extra_len = g_job_kind ? (u64)((k_extra_ms[g_job_kind] + 0.05 * wander()) * MS) : 0;
    g_build_len = (u64)((6.0 + 0.5 * wander()) * MS);
    fprintf(g_truth, "%d,%u,%.3f,%.3f\n", (int)g_stats.frames + 1, g_job_kind, async ? (double)(g_extra_len + g_build_len) / MS : 0.0,
            async ? (double)g_extra_len / MS : 0.0);
    g_pictures++;
    if (async) g_rj_open = 1;
}

/* one column of a row before the cut ones, by its name */
static char *column(char *p, const char *name, size_t n, u32 fr, u32 wall_us, u32 insns, u32 verts, int render, u32 at_us) {
#define IS(s) (n == sizeof s - 1 && !memcmp(name, s, n))
    if (IS("st_ev")) return p + sprintf(p, render ? "^5/R%u," : "^4,", at_us);
    if (IS("flags")) return put_xs(p, render ? F_RENDER | 1u << 16 : 0u); /* and the renders of the field */
    return put_u(p, IS("frame") ? fr : IS("wall") ? wall_us : IS("insns") ? insns : IS("verts") ? verts : IS("batches") ? verts / 110 : 0);
#undef IS
}

int main(int argc, char **argv) {
    enum { PICTURES = 2400 };
    if (argc != 3) { fprintf(stderr, "usage: keymix_log_check FOLDER WHAT\n"); return 2; }
    char path[1024];
    static char line[2048];
    FILE *f[3];
    static const char *const k_file[3] = {"frames.csv", "log.txt", "truth.csv"};
    for (int i = 0; i < 3; i++) {
        snprintf(path, sizeof path, "%s/%s", argv[1], k_file[i]);
        if (!(f[i] = fopen(path, "wb"))) { fprintf(stderr, "cannot write %s\n", path); return 2; }
    }
    g_csv = f[0], g_truth = f[2];
    g_cfg.keymix = atoi(argv[2]);
    /* as main.c keymix_begin: after the renderer has taken the hook, before the game's first field */
    g_pvr_render_hook = the_renderer;
    g_refuse = -1;
    if (g_cfg.keymix & KEYMIX_EXTRA && !extrawork_open(take, give, NULL, 0)) return 2;
    if (!keymix_start(g_cfg.keymix)) return 2;
    fprintf(f[1], "sarecomp log\n");
    for (int i = 0; i < KEYMIX_LINES; i++) if (keymix_say(i, line, sizeof line)) fprintf(f[1], "%s\n", line);

    hwlog_csv(line, (u32)sprintf(line, "# sarecomp frames v2 build 1234567 2026-01-01T00:00Z tick_hz 1000000 model invented run 0001\n"));
#include "keymix_log_head.inc" /* main.c: the header with the mixer's columns */
        fprintf(stderr, "no header without the mixer\n"); /* (what follows its else) */

    static u32 verts_ram[9000 * 7];
    static PvrFrame frame;
    frame.verts = (PvrVert *)(void *)verts_ram;
    frame.ntris = 3000;
    double slow = 0, left = 0; /* ms: how the pictures' times wander; what is left of the picture being drawn */
    u32 next = 3, due = 0, insns = 0, verts = 0;
    for (u32 field = 1; g_pictures < PICTURES; field++) {
        const int render = field == next;
        const u32 at_us = render ? (u32)(left * 1000.0 + 0.5) : 0; /* R's place in the field: the old picture's end */
        double wall = at_us / 1000.0;
        if (g_rj_open && field >= due) rj_join();              /* the picture's present, a field or two after its render */
        if (render) {
            g_async = g_pictures < 3 || dice(400) != 0;
            g_pvr_render_hook(&frame);
            due = field + dice(4);                             /* 0: joined in this field; 3: rarely before the next render */
            if (g_rj_open && due == field) rj_join();
            insns = 6000000u + dice(1500000);
            next = field + (dice(10) == 0 ? 1 : dice(6) == 0 ? 3 : 2);
            slow = 0.6 * slow + 0.45 * wander();
            left = 30.0 + slow + insns / 1.0e6 + k_loss_ms[g_job_kind] + 0.2 * wander();
            verts = 12000 + dice(6000);
        }
        /* the picture's time goes to its fields, the last part of it before the next STARTRENDER */
        if (g_pictures) {
            const double part = left / (next - field + 1);
            wall += part, left -= part;
        } else wall = 16.0;                                    /* before the first */
        g_stats.frames++;                                      /* hw/dc_hw.c: the field is over */
#include "keymix_log_fr.inc" /* main.c: the number of the row */
        static char row[1104];
        char *p = row;
        for (const char *c = k_csv_cols; ; ) {
            const size_t n = strcspn(c, ",\n");
            p = column(p, c, n, fr, (u32)(wall * 1000.0 + 0.5), render ? insns : 0, render ? verts : 0, render, at_us);
            if (c[n] != ',') break;
            c += n + 1;
        }
#include "keymix_log_row.inc" /* main.c: the mixer's columns */
        p[-1] = '\n';
        hwlog_csv(row, (u32)(p - row));
    }
    fprintf(f[1], "scene: frame 1 gameplay Test act 1\nsys: run replay 1 stop_at %u limiter 0\nend: frame %u t 90.0 hashes 1/1 bad 0 reason done\n",
            (unsigned)g_hw_frame, (unsigned)g_hw_frame);
    for (int i = 0; i < 3; i++) if (fclose(f[i])) return 2;
    printf("keymix_log: %d pictures in %u fields written\n", g_pictures, (unsigned)g_hw_frame);
    return g_bad != 0;
}

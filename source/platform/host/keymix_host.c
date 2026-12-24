/* The switch mixer (core/keymix.h) on the PC runner, and the check of its moment.
 *
 *   SA_KEYMIX=1         every switch of the table on or off anew at each STARTRENDER, as the hardware test's keymix=1
 *                       (the switches' own variables say which of them take part: SA_WALKCF, SA_NJ_DRAW, ...)
 *   SA_KEYMIX=2         the extra work for the render job (core/extrawork.h) as the hardware test's keymix=2: with
 *                       SA_RJ_CHECK on the job's own thread, without a render job here, at the STARTRENDER
 *   SA_KEYMIX=3         both
 *   SA_EXTRAWORK_PLANT=1  a planted fault: the extra work called copy changes a vertex of the picture it reads
 *   SA_KEYMIX_LOG=path  a line for each field: its number, the rows that are on (frames.csv's column mix) and, with the
 *                       extra work, its kind (the column extra)
 *   SA_KEYMIX_PLANT=n   a planted fault: one switch is turned over in the middle of a list, in the first capture from
 *                       picture n on that gets 200 parameters (a run that ends before that says FAULT too)
 *
 * What is checked, at every write to the polygon FIFO and at every change: that no list is open when the switches
 * change, that they never change between the first and the last parameter of a capture (a TA_LIST_INIT to its last
 * write), and that no capture goes on after a STARTRENDER. The writes are seen where the state log hashes them
 * (dc_hw.c ta_hash_add), so the mixer turns that hash on (g_state_extra: output only). The last line of the run,
 * "keymix: OK ..." or "keymix: FAULT ...", says what was found. The extra work's buffers have a fence on both sides: one
 * that was written to is a fault too. That the work changes no picture is for the pictures' hashes to say (SA_RJ_ALONE). */
#include "core/keymix.h"
#include "core/extrawork.h"
#include "core/hw/dc_hw.h"
#include "core/video/ta.h"
#include "platform/host/host_env.h"

static struct { u32 captures, open, inside, across; unsigned long long writes; } g_seen;
static u32 g_plant, g_here, g_planted;    /* the planted fault; the parameters of the capture being watched */
static u32 g_stamp, g_word, g_picture;   /* the capture being watched: its number, the switches and the picture at its start */
static int g_have;
static void (*g_next)(const PvrFrame *frame);
static FILE *g_log;

/* the extra work's buffers, each with a fence on both sides */
enum { FENCE = 4096, FENCED = 8 };
static struct { u8 *all; u32 bytes; } g_mem[FENCED];
static u32 g_mem_n;
static int g_extra; /* the extra work is on */

static void *fenced(u32 bytes) {
    u8 *const all = g_mem_n < FENCED ? (u8 *)malloc(bytes + 2 * FENCE + 32) : NULL;
    if (!all) return NULL;
    memset(all, 0xA5, bytes + 2 * FENCE + 32);
    g_mem[g_mem_n].all = all;
    g_mem[g_mem_n++].bytes = bytes;
    return (void *)(((uintptr_t)all + FENCE + 31) & ~(uintptr_t)31); /* 32-byte aligned: the fences are up to 31 bytes off */
}
static int fences_whole(void) {
    for (u32 i = 0; i < g_mem_n; i++) {
        const u8 *const p = (const u8 *)(((uintptr_t)g_mem[i].all + FENCE + 31) & ~(uintptr_t)31);
        for (u32 k = 1; k <= FENCE; k++)
            if (p[-(s32)k] != 0xA5 || p[g_mem[i].bytes + k - 1] != 0xA5) return 0;
    }
    return 1;
}
static void unfenced(void *p) { (void)p; } /* kept to the end: the report looks at the fences */

static void said(const char *what) {
    static int n;
    if (n++ < 8) printf("keymix: field %u, picture %u: %s\n", (unsigned)dc_stats()->frames, (unsigned)keymix_pictures(), what);
}

/* every write to the polygon FIFO (dc_hw.c g_ta_watch) */
static void on_write(void) {
    u32 stamp;
    ta_capture_open(&stamp);
    g_seen.writes++;
    g_here = g_have && stamp == g_stamp ? g_here + 1 : 1;
    if (g_plant && !g_planted && g_here == 200 && keymix_pictures() >= g_plant) {
        g_planted = 1;
        printf("keymix: PLANTED FAULT (SA_KEYMIX_PLANT=%u): one switch turned over inside a list\n", (unsigned)g_plant);
        keymix_flip(0);
    }
    const u32 word = keymix_word();
    if (!g_have || stamp != g_stamp) {
        g_have = 1;
        g_stamp = stamp;
        g_word = word;
        g_picture = keymix_pictures();
        g_seen.captures++;
        return;
    }
    if (word != g_word) {
        g_seen.inside++;
        said("the switches changed inside a capture");
        g_word = word;
    }
    if (keymix_pictures() != g_picture) {
        g_seen.across++;
        said("a capture goes on after a STARTRENDER");
        g_picture = keymix_pictures();
    }
}

/* STARTRENDER, before the mixer changes anything */
static void on_render(const PvrFrame *frame) {
    u32 stamp;
    if (ta_capture_open(&stamp)) {
        g_seen.open++;
        said("a list is open at a change");
    }
    if (g_extra && !g_ta_job_deferred) extrawork_run(keymix_extra(), frame, NULL, NULL); /* no job on another thread */
    g_next(frame);
}

static void report(void) {
    const int whole = fences_whole(), bad = g_seen.open || g_seen.inside || g_seen.across || (g_plant && !g_planted) || !whole;
    printf("keymix: %s: %u pictures, %u captures, %llu TA parameters; lists open at a change %u, changes inside a"
           " capture %u, captures past a STARTRENDER %u\n", bad ? "FAULT" : "OK", (unsigned)keymix_pictures(),
           (unsigned)g_seen.captures, g_seen.writes, (unsigned)g_seen.open, (unsigned)g_seen.inside, (unsigned)g_seen.across);
    if (g_extra)
        printf("keymix: extra work %s: math %u, near %u, far %u, write %u, clean %u, copy %u, none %u pictures; the fences of its"
               " buffers are %s\n", g_ta_job_deferred ? "on the job's thread" : "at the STARTRENDER", (unsigned)extrawork_runs(XW_MATH),
               (unsigned)extrawork_runs(XW_NEAR), (unsigned)extrawork_runs(XW_FAR), (unsigned)extrawork_runs(XW_WRITE),
               (unsigned)extrawork_runs(XW_CLEAN), (unsigned)extrawork_runs(XW_COPY), (unsigned)extrawork_runs(XW_NONE),
               whole ? "whole" : "BROKEN");
    if (g_plant && !g_planted) printf("keymix: the fault of SA_KEYMIX_PLANT=%u found no list to go into\n", (unsigned)g_plant);
    if (g_log) fclose(g_log);
}

int keymix_host_start(void) {
    char line[1024];
    if (!env_on("SA_KEYMIX")) return 0;
    if (getenv("SA_STRIPJOB")) g_ta_stripjob = atoi(getenv("SA_STRIPJOB")); /* ta.c reads it at the first list: too late */
    if (getenv("SA_STRIPIDX")) g_ta_stripidx = atoi(getenv("SA_STRIPIDX"));
    int what = atoi(getenv("SA_KEYMIX")) & (KEYMIX_SWITCHES | KEYMIX_EXTRA);
    if (!what) what = KEYMIX_SWITCHES;
    if (what & KEYMIX_EXTRA) extrawork_open(fenced, unfenced, NULL, 0);
    if (getenv("SA_EXTRAWORK_PLANT")) g_extrawork_plant = atoi(getenv("SA_EXTRAWORK_PLANT"));
    if (!keymix_start(what)) {
        printf("keymix: nothing to mix: every switch of the table is off\n");
        return 0;
    }
    g_extra = extrawork_ready();
    for (int i = 0; i < KEYMIX_LINES; i++)
        if (keymix_say(i, line, sizeof line)) printf("%s\n", line);
    g_next = g_pvr_render_hook;
    g_pvr_render_hook = on_render;
    g_ta_watch = on_write;
    g_state_extra = 1;
    if (getenv("SA_KEYMIX_PLANT")) g_plant = (u32)strtoul(getenv("SA_KEYMIX_PLANT"), NULL, 0);
    if (getenv("SA_KEYMIX_LOG") && !(g_log = fopen(getenv("SA_KEYMIX_LOG"), "w"))) {
        fprintf(stderr, "cannot write %s\n", getenv("SA_KEYMIX_LOG"));
        exit(1);
    }
    atexit(report);
    return 1;
}

void keymix_host_field(u32 field) {
    if (g_log && g_extra) fprintf(g_log, "%u %X %u\n", (unsigned)field, (unsigned)keymix_word(), (unsigned)keymix_extra());
    else if (g_log) fprintf(g_log, "%u %X\n", (unsigned)field, (unsigned)keymix_word());
}

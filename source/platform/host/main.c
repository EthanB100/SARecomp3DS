/* Headless PC test runner for the portable core.
 * usage: sarecomp-host <content_dir> <gdi_path> [frames] [out.ppm]
 * A frame here is one emulated field (dc_run_frame): 1/50 s in the game's
 * PAL mode (SA_VIDEO=50), 1/59.94 s in its NTSC mode (SA_VIDEO=60, default).
 * On/off switches (SA_NO_RECOMP, SA_STATELOG, ...) are on when set to
 * anything but 0 (host_env.h). */
#include "core/hw/dc_hw.h"
#include "core/sh4.h"
#include "core/hw/mem.h"
#include "core/video/ta.h"
#include "core/sound/aica.h"
#include "core/sound/arm7.h"
#include "core/recomp.h"
#include "core/recomp_func.h"
#include "core/whole.h"
#include "core/hw/hle.h"
#include "core/idle_skip.h"
#include "core/hw/gameid.h"
#include "core/game/fps60.h"
#include "core/fast/lagstep.h"
#include "core/game/sa_vars.h"
#include "core/fast/stephash.h"
#include "core/fast/irqsync.h"
#include "core/census.h"
#include "core/keymix.h"
#include "core/fast/fast.h"
#include "core/hw/coldboot.h"
#include "core/hw/snapcopy.h"
#include "core/hw/statehash.h"
#include "core/natives/hidden.h" /* g_hidden_on (SA_HIDDEN) and its counters */
#include "core/natives/objfar.h" /* g_objfar_on (SA_OBJFAR) and its counters */
#include "core/natives/offscreen.h" /* g_unseen_on (SA_UNSEEN) and its counter */
#include "core/natives/tailsonce.h" /* g_tails_once (SA_TAILS_ONCE) and its counters */
#include "core/natives/trifar_guest.h" /* g_trifar_on (SA_TRIFAR) and its counters */
#include "core/natives/water.h" /* g_water (SA_WATER) and its counters */
/* which generated set this runner links, for the fast log's engine line (docs/design/fast-generated-set.md) */
#if defined(SA_FAST_SLICES)
#define HOST_FAST_TABLES "untimed-slices"
#elif defined(SA_FAST_UNTIMED)
#define HOST_FAST_TABLES "untimed"
#else
#define HOST_FAST_TABLES "exact"
#endif
#include "host_env.h"
#include "dnstats.h" /* SA_DN_STATS: the draw natives' and walks' counters per act */
#include "walkcheck.h" /* SA_WALK_FUZZ: the searches' forged test (and their oracle and counters) */
#include "tricheck.h"  /* SA_TRIFAR_SHADOW, SA_TRIFAR_FUZZ: the proofs of the sphere query's far triangles */
#include "watercheck.h" /* SA_WATER_CHECK: the proof of the sheets of water */
#include "hidcheck.h"  /* SA_HIDDEN_SHADOW, SA_HIDDEN_FORGE: the proofs of the work of the step that is not drawn */
#include "objfarcheck.h" /* SA_OBJFAR_CHECK: the proof of the placed objects that are far away */
#include "unseenmask.h" /* SA_UNSEEN_MASK: the words that differ when a model outside the picture is left at once */
#include "tailscheck.h" /* SA_TAILS_LISTS, SA_TAILS_CHECK: the proofs of Tails drawn once */
#include "paircheck.h" /* SA_PAIRS_FORGE: the pass over all pairs of objects, forged out of the running game's */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <xmmintrin.h>
#include <intrin.h>
#include <pmmintrin.h>
#include <process.h>

int g_log_quiet; /* a check runs the game's code many times over (wholecheck.c) */
void dc_log(const char *fmt, ...) {
    va_list ap;
    if (g_log_quiet) return;
    va_start(ap, fmt);
    vfprintf(stdout, fmt, ap);
    va_end(ap);
    fflush(stdout);
}

#define HIST 4096
/* vmu_host.c: the VMU image's file (SA_VMU) */
void host_vmu_boot(const char *replay);
void host_vmu_frame(u32 frame);
void host_vmu_exit(void);
void host_vmu_log_line(FILE *f);
/* scenelog.c: the run's scene map (SA_SCENELOG) */
void scenelog_open(const char *path, const char *raw);
void scenelog_frame(u32 frame);
void scenelog_close(void);
void pvr_soft_render(const PvrFrame *f);
/* warpbot.c: the warp bot (SA_WARP; docs/COVERAGE.md) */
int warpbot_init(void);
void warpbot_input(int f, DcInput *in);
int warpbot_frame(u32 frame);
int warpbot_render_soon(void);
int warpbot_shot_name(char *buf, size_t n);
void warpbot_close(void);
int warpbot_missed(void);
extern int g_warpbot_active;
/* chaos7bot.c: the bot of the last fight (SA_CHAOS7) */
int chaos7bot_init(void);
void chaos7bot_input(int f, DcInput *in);
/* soundlog.c: the sound chip's load per field (SA_SOUNDLOG) */
void soundlog_field(u32 field);
/* warprun.c: the warp machine's scripted sessions, replayed pokes and the shadow check */
#include "core/game/replog.h"
#include "core/natives/movie_native.h"
int datarun_open(const char *replay, FILE *flog);
int datarun_input(int f, DcInput *in);
void datarun_boundary(u32 frame);
const RepHash *datarun_hashes(u32 frame, u32 *n);
u32 datarun_hash_lines(void);
void datarun_hashed(u32 frame);
int datarun_hash_due(u32 frame);
int datarun_close(u32 last, u32 *first_bad, char *summary, int n);
extern int g_pvr_soft_debug;
void pvr_soft_dump(const char *path);

static void write_ppm(const char *path) {
    static u32 px[1024 * 1024];
    int w = 0, h = 0;
    if (!dc_framebuffer_rgba(px, 1024, 1024, &w, &h)) return;
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int i = 0; i < w * h; i++) {
        u8 rgb[3] = {(u8)px[i], (u8)(px[i] >> 8), (u8)(px[i] >> 16)};
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
    printf("wrote %s (%dx%d)\n", path, w, h);
}

/* SA_WAV=path: write the AICA output as a 44.1 kHz stereo WAV.
 * SA_WAV_INDEX=path (with SA_WAV): the WAV's length in sample frames after
 * each emulated field, one line per field, so tools/research/audio_sim.c can hand the
 * 3DS output code each field's samples at the point where its pump runs. */
static FILE *g_wav, *g_wav_index;
static u32 g_wav_frames;

static void wav_header(FILE *f, u32 frames) {
    u32 data = frames * 4, riff = 36 + data, fmt = 16, rate = 44100, bps = rate * 4;
    u16 pcm = 1, ch = 2, align = 4, bits = 16;
    fseek(f, 0, SEEK_SET);
    fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f);
    fwrite(&fmt, 4, 1, f); fwrite(&pcm, 2, 1, f); fwrite(&ch, 2, 1, f); fwrite(&rate, 4, 1, f);
    fwrite(&bps, 4, 1, f); fwrite(&align, 2, 1, f); fwrite(&bits, 2, 1, f);
    fwrite("data", 1, 4, f); fwrite(&data, 4, 1, f);
}

/* movielog.c (SA_MOVIELOG) */
int movielog_open(const char *path);
void movielog_field(u32 field);
void movielog_close(void);

/* rtsim.c (SA_AUDIO_CLOCK=real): the producer's samples as it makes them */
void host_wav_put(const s16 *buf, u32 n) {
    if (g_wav) { fwrite(buf, 4, n, g_wav); g_wav_frames += n; }
}
int rtsim_init(void);
void rtsim_field_end(u32 field);
void rtsim_report(void);

static void wav_drain(void) {
    static s16 buf[4096 * 2];
    u32 n;
    while (!g_aica_rt && (n = aica_pop_audio(buf, 4096)) > 0) { /* the real-time clock's producer pops (rtsim.c) */
        if (g_wav) { fwrite(buf, 4, n, g_wav); g_wav_frames += n; }
    }
    if (g_wav_index) fprintf(g_wav_index, "%u\n", g_wav_frames);
}

/* SA_TRACE_BLOCKS=file: record every distinct executed block (PC + a
 * snapshot of the code there) for tools/recomp/sh4recomp.py. */
typedef struct TraceBlk { u32 pc, hash, count; u8 code[256]; } TraceBlk;
static TraceBlk *g_tb;
static u32 g_tb_n, g_tb_cap;
static u32 *g_tb_index; /* open-addressing table of indices + 1 */
/* with SA_WARP: per block the frame it was first entered and its entries in the bot's
 * windows, written next to the trace as <file>.first.txt */
static u32 *g_tb_first, *g_tb_bot;
static int g_tb_side;
static u64 g_frame_now;
#define TB_INDEX 0x100000u

static u32 code_hash(const u8 *p) {
    u32 h = 2166136261u;
    for (int i = 0; i < 64; i++) h = (h ^ p[i]) * 16777619u;
    return h;
}

static void trace_block(u32 pc) {
    u8 code[256];
    /* the key hashes the first 64 bytes; the rest is read for new blocks only */
    for (int i = 0; i < 64; i += 2) { u16 w = mem_read16(pc + (u32)i); memcpy(code + i, &w, 2); }
    u32 h = code_hash(code);
    u32 slot = ((pc >> 1) * 2654435761u ^ h) & (TB_INDEX - 1);
    for (;;) {
        u32 e = g_tb_index[slot];
        if (!e) break;
        TraceBlk *b = &g_tb[e - 1];
        if (b->pc == pc && b->hash == h) {
            b->count++;
            if (g_tb_side && g_warpbot_active) g_tb_bot[e - 1]++;
            return;
        }
        slot = (slot + 1) & (TB_INDEX - 1);
    }
    if (g_tb_n >= g_tb_cap) {
        g_tb_cap = g_tb_cap ? g_tb_cap * 2 : 65536;
        g_tb = (TraceBlk *)host_realloc(g_tb, (size_t)g_tb_cap * sizeof(TraceBlk));
        if (g_tb_side) {
            g_tb_first = (u32 *)host_realloc(g_tb_first, (size_t)g_tb_cap * 4);
            g_tb_bot = (u32 *)host_realloc(g_tb_bot, (size_t)g_tb_cap * 4);
        }
    }
    if (g_tb_side) {
        g_tb_first[g_tb_n] = (u32)g_frame_now + 1;
        g_tb_bot[g_tb_n] = g_warpbot_active ? 1u : 0u;
    }
    TraceBlk *b = &g_tb[g_tb_n++];
    b->pc = pc; b->hash = h; b->count = 1;
    for (int i = 64; i < 256; i += 2) { u16 w = mem_read16(pc + (u32)i); memcpy(code + i, &w, 2); }
    memcpy(b->code, code, 256);
    g_tb_index[slot] = g_tb_n;
}

__declspec(dllimport) int __stdcall MoveFileExA(const char *from, const char *to, unsigned long flags);

/* The trace goes to <path>.tmp first and replaces <path> only when it is
 * complete, so a full disk or a kill during the write never leaves a cut
 * trace under the real name. Returns 0 when it could not be written. */
static int trace_write(const char *path) {
    char tmp[1024];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    int ok = f != NULL;
    if (ok) {
        ok = fwrite("SATB", 1, 4, f) == 4 && fwrite(&g_tb_n, 4, 1, f) == 1;
        for (u32 i = 0; ok && i < g_tb_n; i++) ok = fwrite(&g_tb[i], sizeof(TraceBlk), 1, f) == 1;
        ok = fclose(f) == 0 && ok;
    }
    if (ok) ok = MoveFileExA(tmp, path, 1 /* MOVEFILE_REPLACE_EXISTING */) != 0;
    if (!ok) {
        remove(tmp);
        printf("trace: cannot write %s (%u blocks lost)\n", path, g_tb_n);
        return 0;
    }
    printf("trace: %u blocks -> %s\n", g_tb_n, path);
    if (g_tb_side) { /* pc hash count first_frame bot_entries */
        char side[1024];
        snprintf(side, sizeof side, "%s.first.txt", path);
        if ((f = fopen(side, "w")) != NULL) {
            for (u32 i = 0; i < g_tb_n; i++)
                fprintf(f, "%08X %08X %u %u %u\n", g_tb[i].pc, g_tb[i].hash, g_tb[i].count, g_tb_first[i], g_tb_bot[i]);
            fclose(f);
        }
    }
    return 1;
}

/* SA_INTERP_DUMP=file: where interpreted instructions come from. Every
 * interpreted instruction is charged to its entry: the first instruction of
 * a run, or the target of a jump inside one. Entries are keyed by PC, the
 * tracer's code hash there, how the interpreter was reached (INTERP_CTX_*,
 * plus 6 = after a jump inside a run, 7 = after an HLE call) and what the
 * block table had for the PC (recomp_probe; 2 with a block = it did not fit
 * the slice). tools/recomp/interp_report.py classifies the dump against the traces. */
typedef struct InterpEnt { u32 pc, hash, entries; u8 ctx, cls; u64 insns; } InterpEnt;
#define IE_INDEX 0x400000u
static InterpEnt *g_ie;
static u32 g_ie_n, g_ie_cap;
static u32 *g_ie_index;
static InterpEnt *g_ie_cur;
static u32 g_ie_prev_pc;
static u64 g_ie_total;
int recomp_probe(u32 pc);

static int g_ie_bot_only; /* SA_INTERP_BOT_ONLY=1: only the warp bot's windows */
static void interp_hook(u32 pc, int ctx) {
    if (g_ie_bot_only && !g_warpbot_active) { g_ie_cur = NULL; g_ie_prev_pc = 0; return; }
    g_ie_total++;
    if (ctx == INTERP_CTX_INTERP && pc == g_ie_prev_pc + 2 && g_ie_cur) {
        g_ie_cur->insns++;
        g_ie_prev_pc = pc;
        return;
    }
    if (ctx == INTERP_CTX_INTERP) ctx = (g_ie_prev_pc & 0xFFFFF000u) == 0x8C001000u ? 7 : 6;
    int cls = recomp_probe(pc);
    u8 code[64];
    for (int i = 0; i < 64; i += 2) { u16 w = mem_read16(pc + (u32)i); memcpy(code + i, &w, 2); }
    u32 h = code_hash(code);
    u32 slot = ((pc >> 1) * 2654435761u ^ h ^ (u32)(ctx * 0x9E3779B9u) ^ (u32)(cls << 29)) & (IE_INDEX - 1);
    InterpEnt *e = NULL;
    for (;;) {
        u32 k = g_ie_index[slot];
        if (!k) break;
        InterpEnt *x = &g_ie[k - 1];
        if (x->pc == pc && x->hash == h && x->ctx == ctx && x->cls == cls) { e = x; break; }
        slot = (slot + 1) & (IE_INDEX - 1);
    }
    if (!e) {
        if (g_ie_n >= g_ie_cap) {
            g_ie_cap = g_ie_cap ? g_ie_cap * 2 : 65536;
            g_ie = (InterpEnt *)host_realloc(g_ie, (size_t)g_ie_cap * sizeof(InterpEnt));
        }
        e = &g_ie[g_ie_n++];
        memset(e, 0, sizeof(*e));
        e->pc = pc; e->hash = h; e->ctx = (u8)ctx; e->cls = (u8)cls;
        g_ie_index[slot] = g_ie_n;
    }
    e->entries++;
    e->insns++;
    g_ie_cur = e;
    g_ie_prev_pc = pc;
}

static void interp_dump(const char *path) {
    extern u32 *g_reject_hist, *g_reject_miss_hist;
    FILE *f = path ? fopen(path, "w") : NULL;
    if (!f) return;
    fprintf(f, "# total_insns %llu interpreted %llu\n", (unsigned long long)dc_stats()->instructions,
            (unsigned long long)g_ie_total);
    for (u32 i = 0; i < g_ie_n; i++)
        fprintf(f, "E %08X %08X %u %u %u %llu\n", g_ie[i].pc, g_ie[i].hash, g_ie[i].ctx, g_ie[i].cls, g_ie[i].entries,
                (unsigned long long)g_ie[i].insns);
    for (u32 i = 0; i < (RAM_SIZE >> 1); i++)
        if (g_reject_hist[i]) fprintf(f, "R %08X %u %u\n", 0x8C000000u + i * 2, g_reject_hist[i], g_reject_miss_hist[i]);
    fclose(f);
    printf("interp dump: %u entries, %llu interpreted -> %s\n", g_ie_n, (unsigned long long)g_ie_total, path);
}

/* Finding game variables (with SA_NO_RECOMP=1: the hook sees interpreted instructions only):
 * SA_WATCH="addr:size,..." logs every change of those main-RAM variables with the PC of the
 * instruction that made it and PR; SA_CALLS="pc,pc,..." logs the first 64 entries of those
 * functions (PR, r4-r6); SA_TRAP=pc logs the first 4 arrivals at pc with the 64 PCs before.
 * Replaces SA_INTERP_DUMP's hook. */
static struct { u32 addr, size, last; } g_watch[64];
static int g_watch_n, g_calls_n;
static u32 g_calls[16], g_calls_hits[16], g_trap_pc, g_trap_hits, g_ring[64], g_ring_i;
static u32 g_watch_prev_pc, g_watch_prev_pr;
static u32 g_calls_max = 64; /* SA_CALLS_MAX: entries logged per function */
static u32 watch_rd(u32 a, u32 sz) {
    u32 v = 0;
    memcpy(&v, g_ram + (a & (RAM_SIZE - 1)), sz);
    return v;
}
static void watch_hook(u32 pc, int ctx) {
    (void)ctx;
    g_ring[g_ring_i++ & 63] = pc;
    for (int k = 0; k < g_calls_n; k++)
        if (pc == g_calls[k] && g_watch_prev_pc != pc && g_calls_hits[k] < g_calls_max) {
            g_calls_hits[k]++;
            printf("call: frame %llu line %u %08X pr %08X r4 %08X r5 %08X r6 %08X i %u\n", (unsigned long long)g_frame_now + 1, (unsigned)dc_cur_line(), pc,
                   g_cpu.pr, g_cpu.r[4], g_cpu.r[5], g_cpu.r[6], watch_rd(0x8C754E08u, 4)); /* i: the game's step */
        }
    if (pc == g_trap_pc && g_watch_prev_pc != pc && g_trap_hits < 4) {
        g_trap_hits++;
        printf("trap: frame %llu pc %08X from %08X pr %08X r0 %08X r4 %08X r5 %08X\n  last pcs:",
               (unsigned long long)g_frame_now + 1, pc, g_watch_prev_pc, g_cpu.pr, g_cpu.r[0], g_cpu.r[4], g_cpu.r[5]);
        for (int k = 0; k < 64; k++) printf(" %08X", g_ring[(g_ring_i + (u32)k) & 63]);
        printf("\n");
    }
    for (int i = 0; i < g_watch_n; i++) {
        u32 v = watch_rd(g_watch[i].addr, g_watch[i].size);
        if (v != g_watch[i].last) {
            printf("watch: frame %llu line %u %08X %X -> %X at pc %08X pr %08X\n", (unsigned long long)g_frame_now + 1, (unsigned)dc_cur_line(),
                   g_watch[i].addr, g_watch[i].last, v, g_watch_prev_pc, g_watch_prev_pr);
            g_watch[i].last = v;
        }
    }
    g_watch_prev_pc = pc;
    g_watch_prev_pr = g_cpu.pr;
}
static void watch_open(void) {
    const char *p = getenv("SA_WATCH");
    while (p && *p && g_watch_n < 64) {
        char *e;
        u32 a = (u32)strtoul(p, &e, 16), sz = 4;
        if (e == p) break;
        if (*e == ':') sz = (u32)strtoul(e + 1, &e, 10);
        if (sz != 1 && sz != 2) sz = 4;
        g_watch[g_watch_n].addr = a;
        g_watch[g_watch_n].size = sz;
        g_watch[g_watch_n].last = watch_rd(a, sz);
        g_watch_n++;
        for (p = e; *p == ','; p++) {}
    }
    p = getenv("SA_CALLS");
    while (p && *p && g_calls_n < 16) {
        char *e;
        g_calls[g_calls_n] = (u32)strtoul(p, &e, 16);
        if (e == p) break;
        g_calls_n++;
        for (p = e; *p == ','; p++) {}
    }
    if (getenv("SA_TRAP")) g_trap_pc = (u32)strtoul(getenv("SA_TRAP"), NULL, 16);
    if (getenv("SA_CALLS_MAX")) g_calls_max = (u32)strtoul(getenv("SA_CALLS_MAX"), NULL, 10);
    g_interp_hook = watch_hook;
}


static u32 g_hist_pc[HIST];
static u32 g_hist_n[HIST];

static u64 host_ticks(void) { return __rdtsc(); }
static u32 g_bucket[0x10000];  /* SA_PROF: 256-byte PC buckets */
static int g_prof;
static u64 g_prof_from; /* SA_PROF_FROM=frame: start sampling at that frame */
static void sample_pc(void) {
    u32 pc = g_cpu.pc;
    if (g_prof && g_frame_now >= g_prof_from && (pc & 0xFF000000u) == 0x8C000000u) g_bucket[(pc >> 8) & 0xFFFF]++;
    u32 h = (pc >> 1) * 2654435761u >> 20;
    for (int i = 0; i < HIST; i++) {
        u32 k = (h + (u32)i) & (HIST - 1);
        if (g_hist_n[k] == 0) { g_hist_pc[k] = pc; g_hist_n[k] = 1; return; }
        if (g_hist_pc[k] == pc) { g_hist_n[k]++; return; }
    }
}

static void dump_hot(void) {
    printf("hot PCs:\n");
    for (int r = 0; r < 12; r++) {
        int best = -1;
        for (int i = 0; i < HIST; i++) if (g_hist_n[i] && (best < 0 || g_hist_n[i] > g_hist_n[best])) best = i;
        if (best < 0) break;
        printf("  %08X  %u\n", g_hist_pc[best], g_hist_n[best]);
        g_hist_n[best] = 0;
    }
    memset(g_hist_n, 0, sizeof(g_hist_n));
}

/* SA_REPLAY=<3DS log.txt>: replay a recorded play session. A 3DS recording
 * (config record=1, always in the test builds) logs its RTC base ("rtc: base
 * N"), the video mode ("video: mode N", from the core) and every controller
 * change ("input: frame F btn B lt L rt R jx X jy Y"); emulation is
 * deterministic, so feeding the same inputs at the same frames in the same
 * mode reproduces the session exactly. */
typedef struct ReplayInput { u32 frame; DcInput in; } ReplayInput;
static ReplayInput *g_replay;
static u32 g_replay_n;
static int g_replay_video; /* "video: mode N" of the session, 0 if it has none */
static int g_replay_fps60 = -1; /* "fps60: mode M ..." of the session (-1: none, a log from before the option) */
static u32 g_replay_fps60_from;
static int g_replay_lag = -1; /* "lag: mode M ..." of the session (-1: none; core/fast/lagstep.h) */
static int g_replay_lag_eff, g_replay_lag_step; /* its "effective E" and "step S" (no "step": step 1) */
/* "engine: fast <abi> ..." of the session (the fast engine's log, core fast.h): -1 none (the exact engine's log) */
static int g_replay_fast_abi = -1;
static int g_replay_sound_real; /* "engine: fast ... sound=real": recorded with the real-time sound clock */
/* "fast: proven waits on|off" of the session (core fast.h): 1, 0, or -1 none (a log from before the rule: off) */
static int g_replay_proven = -1;
/* "fast: trifar on|off" of the session (core natives/trifar_guest.h): 1, 0, or -1 none (off) */
static int g_replay_trifar = -1;
/* "keymix: other instruction counts: ..." of the session, made while the mixer switched them: keymix_counts() of then (0: no
 * such line) */
static int g_replay_mixed;
static int g_replay_unseen = -1; /* the same for "fast: unseen on|off" (core natives/unseen.h) */
/* "fast: hidden on|off" of the session (core natives/hidden.h): 1, 0, or -1 none (off) */
static int g_replay_hidden = -1;
static int g_replay_objfar = -1; /* the same for "fast: objfar on|off" (core natives/objfar.h) */
static int g_replay_tails_once = -1; /* the same for "fast: tails once on|off" (core natives/tailsonce.h) */
static int g_replay_water = -1; /* "fast: water N" (core natives/water.h): the parts that were on, or -1 none */
/* "sound: output mono|stereo" the session started with (core dc_hw.h dc_set_sound_output): 1, 0, or -1 none (stereo) */
static int g_replay_sound = -1;
/* "maple: busword on|off" of the session (core dc_hw.h g_busword): 1, 0, or -1 none (a log from before the rule: off) */
static int g_replay_busword = -1;
static int g_replay_without; /* what the checkpoints leave out where this run's state is the other one, or mixed (replog_hash_ok) */
/* The recorded session's "hash: frame N cpu ram aram" checkpoints, poke: and
 * warp: arrival lines are read by warprun.c (core/game/replog.c, growable). */

/* The Sound Output this run starts with (main): 1 mono, 0 stereo, -1 a word that is neither */
static int sound_output_choice(void) {
    const char *v = getenv("SA_SOUND_OUTPUT");
    if (!v || !*v) return getenv("SA_REPLAY") && g_replay_sound > 0;
    const int mono = !strcmp(v, "mono");
    if (!mono && strcmp(v, "stereo")) return -1;
    if (getenv("SA_REPLAY") && mono != (g_replay_sound > 0))
        printf("replay: recorded with the sound output %s, SA_SOUND_OUTPUT=%s overrides\n",
               g_replay_sound > 0 ? "mono" : "stereo", v);
    return mono;
}

static int load_replay(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char line[256];
    u32 cap = 0;
    int have_rtc = 0;
    while (fgets(line, sizeof(line), f)) {
        unsigned long base;
        unsigned fr, btn, lt, rt;
        int jx, jy;
        int vm;
        if (sscanf(line, "rtc: base %lu", &base) == 1) { aica_set_rtc_base((u32)base); have_rtc = 1; }
        else if (sscanf(line, "video: mode %d", &vm) == 1) { if (!g_replay_video) g_replay_video = vm; }
        else if (sscanf(line, "engine: fast %d", &vm) == 1) {
            if (g_replay_fast_abi < 0) g_replay_fast_abi = vm;
            if (strstr(line, " sound=real")) g_replay_sound_real = 1;
        }
        else if (!strncmp(line, "fast: proven waits on", 21) && (line[21] == ' ' || line[21] == '\n' || line[21] == '\r')) {
            if (g_replay_proven < 0) g_replay_proven = 1;
        } else if (!strncmp(line, "fast: proven waits off", 22)) {
            if (g_replay_proven < 0) g_replay_proven = 0;
        } else if (!strncmp(line, "fast: trifar o", 14)) {
            if (g_replay_trifar < 0) g_replay_trifar = line[14] == 'n';
        } else if (!strncmp(line, "keymix: other instruction counts: ", 34)) {
            g_replay_mixed = strstr(line, "hidden_draw") || strstr(line, "unseen") || strstr(line, "tails_once") ||
                             strstr(line, "water") ? 2 : 1;
        } else if (!strncmp(line, "fast: unseen o", 14)) {
            if (g_replay_unseen < 0) g_replay_unseen = line[14] == 'n';
        } else if (!strncmp(line, "fast: water ", 12)) {
            if (g_replay_water < 0) g_replay_water = atoi(line + 12);
        } else if (!strncmp(line, "fast: hidden o", 14)) {
            if (g_replay_hidden < 0) g_replay_hidden = line[14] == 'n';
        } else if (!strncmp(line, "fast: objfar o", 14)) {
            if (g_replay_objfar < 0) g_replay_objfar = line[14] == 'n';
        } else if (!strncmp(line, "fast: tails once o", 18)) {
            if (g_replay_tails_once < 0) g_replay_tails_once = line[18] == 'n';
        } else if (!strncmp(line, "maple: busword o", 16)) {
            if (g_replay_busword < 0) g_replay_busword = line[16] == 'n';
        } else if (g_replay_sound < 0 && (vm = replog_sound_output(line)) >= 0) g_replay_sound = vm;
        else if (sscanf(line, "fps60: mode %d video %*d from %u", &vm, &fr) == 2) {
            if (g_replay_fps60 < 0) { g_replay_fps60 = vm; g_replay_fps60_from = fr; }
        } else if (sscanf(line, "lag: mode %d", &vm) == 1) {
            if (g_replay_lag < 0) {
                const char *s = strstr(line, " step ");
                g_replay_lag = vm;
                if (sscanf(line, "lag: mode %*d effective %d", &g_replay_lag_eff) != 1) g_replay_lag_eff = vm;
                g_replay_lag_step = s ? atoi(s + 6) : 1;
            }
        } else if (strchr(line, '\n') && /* a last line cut by closing the emulator ('jy -100' -> 'jy -1') is no input */
                 sscanf(line, "input: frame %u btn %x lt %u rt %u jx %d jy %d", &fr, &btn, &lt, &rt, &jx, &jy) == 6) {
            if (g_replay_n == cap) {
                cap = cap ? cap * 2 : 1024;
                g_replay = (ReplayInput *)host_realloc(g_replay, cap * sizeof(ReplayInput));
            }
            ReplayInput *r = &g_replay[g_replay_n++];
            r->frame = fr;
            r->in.buttons = (u16)btn;
            r->in.ltrig = (u8)lt;
            r->in.rtrig = (u8)rt;
            r->in.joyx = (s8)jx;
            r->in.joyy = (s8)jy;
        }
    }
    fclose(f);
    printf("replay: %u input changes from %s\n", g_replay_n, path);
    /* A 3DS play log made without config record=1 has no start time and no inputs: it runs, but replays nothing */
    if (!have_rtc) printf("replay: %s has no rtc: base line: not a recording (a play build records with record=1)\n", path);
    return 1;
}

/* The per-field input of any field (SA_STEPLOCK's gaps): the replay's, then the main loop's START taps and SA_HOLD,
 * as the main loop computes them for the field it runs. */
static void field_input_at(int f, int press_start, int press_start40, DcInput *in) {
    DcInput r = {0};
    if (f < 0) f = 0;
    u32 lo = 0, hi = g_replay_n; /* the last change at or before f */
    while (lo < hi) {
        u32 mid = (lo + hi) / 2;
        if (g_replay[mid].frame <= (u32)f) lo = mid + 1;
        else hi = mid;
    }
    if (lo) r = g_replay[lo - 1].in;
    if (press_start && (f % 120) >= 100 && (f % 120) < 106) r.buttons |= DC_BTN_START;
    if (press_start40 && f < 2500 && (f % 40) >= 30 && (f % 40) < 36) r.buttons |= DC_BTN_START;
    if (getenv("SA_HOLD") && f >= 250) r.buttons |= (u16)strtol(getenv("SA_HOLD"), NULL, 0);
    *in = r;
}

/* SA_BLKPROF=path: every compiled block the dispatcher ran (sh4.c g_blk_prof_hook; build with
 * -DRECOMP_NO_CHAIN, or chained runs are not seen), per category of the scene map SA_BLKPROF_SCENES
 * ("start end category name" lines, inclusive; other frames count as "-"). Writes "b CAT PC FI N RUNS INSNS FIELDS"
 * (FI: the g_recomp_blocks index of the first entry with that function, -1 for a native or idle-skip block;
 * N: the slice cost the front cache gave; INSNS: instructions run; FIELDS: the fields in which it ran) and
 * "e CAT PC FI NEXT COUNT" (c->pc after the block) lines. For tools/recomp/sh4func_prof.py and tools/layout/linkorder.py. */
extern void (*g_blk_prof_hook)(u32 pc, void *fn, s32 n, u32 next, s32 ran); /* core sh4.c */
#define BP_BITS 20
typedef struct { u32 pc, next; uintptr_t fn; s32 n; u8 cat, used; u64 cnt, ins; u32 lastf, nf; } BpEnt;
static BpEnt *g_bp_blk, *g_bp_edge;
static u8 *g_bp_cat;            /* per frame */
static u32 g_bp_nframes;
static char g_bp_names[32][24];
static int g_bp_ncat = 1;       /* 0 = "-" */
static BpEnt *bp_slot(BpEnt *t, u32 pc, uintptr_t fn, u32 next, u8 cat) {
    u32 h = (u32)(((pc >> 1) * 2654435761u) ^ ((u32)(fn >> 3) * 40503u) ^ (next * 97u) ^ cat) & ((1u << BP_BITS) - 1);
    for (;;) {
        BpEnt *e = &t[h];
        if (!e->used) { e->used = 1; e->pc = pc; e->fn = fn; e->next = next; e->cat = cat; return e; }
        if (e->pc == pc && e->fn == fn && e->next == next && e->cat == cat) return e;
        h = (h + 1) & ((1u << BP_BITS) - 1);
    }
}
static void bp_hook(u32 pc, void *fn, s32 n, u32 next, s32 ran) {
    u8 cat = g_frame_now < g_bp_nframes ? g_bp_cat[g_frame_now] : 0;
    BpEnt *b = bp_slot(g_bp_blk, pc, (uintptr_t)fn, 0, cat);
    b->n = n; b->cnt++; b->ins += (u64)ran;
    if (b->lastf != (u32)g_frame_now + 1) { b->lastf = (u32)g_frame_now + 1; b->nf++; }
    BpEnt *e = bp_slot(g_bp_edge, pc, (uintptr_t)fn, next, cat);
    e->cnt++;
}
static void bp_open(const char *scenes) {
    g_bp_blk = (BpEnt *)calloc(1u << BP_BITS, sizeof(BpEnt));
    g_bp_edge = (BpEnt *)calloc(1u << BP_BITS, sizeof(BpEnt));
    strcpy(g_bp_names[0], "-");
    if (scenes) {
        FILE *f = fopen(scenes, "r");
        char line[512];
        g_bp_nframes = 1u << 20;
        g_bp_cat = (u8 *)calloc(g_bp_nframes, 1);
        while (f && fgets(line, sizeof line, f)) {
            unsigned a, b;
            char cat[64];
            if (line[0] == '#' || sscanf(line, "%u %u %63s", &a, &b, cat) != 3) continue;
            int k;
            for (k = 1; k < g_bp_ncat && strcmp(g_bp_names[k], cat); k++) {}
            if (k == g_bp_ncat && g_bp_ncat < 32) { snprintf(g_bp_names[k], sizeof g_bp_names[k], "%s", cat); g_bp_ncat++; }
            /* scene-map frame N = the N-th field (1-based); g_frame_now is 0-based */
            for (u64 fr = a; fr <= b && fr >= 1 && fr - 1 < g_bp_nframes; fr++) g_bp_cat[fr - 1] = (u8)k;
        }
        if (f) fclose(f);
    }
    g_blk_prof_hook = bp_hook;
}
static int bp_fn_cmp(const void *a, const void *b) {
    const uintptr_t *x = (const uintptr_t *)a, *y = (const uintptr_t *)b;
    if (x[0] != y[0]) return x[0] < y[0] ? -1 : 1;
    return x[1] < y[1] ? -1 : x[1] > y[1];
}
static void bp_write(const char *path) {
    FILE *f = fopen(path, "w");
    if (!f) return;
    /* function pointer -> first table index */
    unsigned nb = g_recomp_block_count;
    uintptr_t *m = (uintptr_t *)malloc(sizeof(uintptr_t) * 2 * (nb ? nb : 1));
    for (unsigned i = 0; i < nb; i++) { m[2 * i] = (uintptr_t)g_recomp_blocks[i].fn; m[2 * i + 1] = i; }
    /* sorted by (fn, index): the leftmost match is the smallest index */
    qsort(m, nb, 2 * sizeof(uintptr_t), bp_fn_cmp);
    /* the entry with this function at this pc (threaded functions are shared by blocks at many PCs);
     * a function that is not a table entry (a native or idle-skip block, a function-tier function) gives -1 */
    #define BP_FI(fn_, pc_) ({ long lo_ = 0, hi_ = (long)nb - 1, r_ = -1; while (lo_ <= hi_) { long md_ = (lo_ + hi_) / 2; \
        if (m[2 * md_] < (fn_)) lo_ = md_ + 1; else { if (m[2 * md_] == (fn_)) r_ = md_; hi_ = md_ - 1; } } \
        long q_ = -1; for (long k_ = r_; k_ >= 0 && k_ < (long)nb && m[2 * k_] == (fn_); k_++) \
            if (g_recomp_blocks[m[2 * k_ + 1]].pc == (pc_)) { q_ = (long)m[2 * k_ + 1]; break; } \
        q_; })
    for (u32 i = 0; i < (1u << BP_BITS); i++) {
        BpEnt *e = &g_bp_blk[i];
        if (e->used) fprintf(f, "b %s %08X %ld %d %llu %llu %u\n", g_bp_names[e->cat], e->pc, BP_FI(e->fn, e->pc), e->n,
                             (unsigned long long)e->cnt, (unsigned long long)e->ins, e->nf);
    }
    for (u32 i = 0; i < (1u << BP_BITS); i++) {
        BpEnt *e = &g_bp_edge[i];
        if (e->used) fprintf(f, "e %s %08X %ld %08X %llu\n", g_bp_names[e->cat], e->pc, BP_FI(e->fn, e->pc), e->next,
                             (unsigned long long)e->cnt);
    }
    #undef BP_FI
    free(m);
    fclose(f);
    printf("blkprof: written to %s\n", path);
}

/* SA_FRONTLOG=path: the front cache per field (core recomp.h RecompFrontLog): an "f" line for every
 * field with slow lookups, code-line writes or fit lookups (lk slow lookups, of them empty / conf(lict),
 * cw code-line writes, cwd of them by DMA, fl full flushes, emptied slots, fits), and a "cw" line for
 * every code-line write (field, RAM offset of the line, by DMA or a store, whether it emptied the whole
 * front cache, slots filled since the previous write, the CPU's pc) */
static FILE *g_front_file;
static void front_hook(u32 line, int dma, int flushed, u32 filled) {
    fprintf(g_front_file, "cw %llu %06X %s %d %u %08X\n", (unsigned long long)g_frame_now + 1, line << 5,
            dma ? "dma" : "store", flushed, filled, g_cpu.pc);
}
static void front_field(u32 frame) {
    static RecompStats ls;
    static RecompFrontLog lf;
    const RecompStats *s = &g_recomp_stats;
    const RecompFrontLog *f = &g_front_log;
    if (s->lookups != ls.lookups || s->cwrites != ls.cwrites || f->fits != lf.fits)
        fprintf(g_front_file, "f %u lk %llu l2 %llu empty %llu conf %llu cw %llu cwd %llu fl %llu emptied %llu fits %llu\n",
                frame, (unsigned long long)(s->lookups - ls.lookups), (unsigned long long)(s->l2hits - ls.l2hits),
                (unsigned long long)(f->lk_empty - lf.lk_empty),
                (unsigned long long)(f->lk_conflict - lf.lk_conflict), (unsigned long long)(s->cwrites - ls.cwrites),
                (unsigned long long)(s->cw_dma - ls.cw_dma), (unsigned long long)(s->flushes - ls.flushes),
                (unsigned long long)(f->emptied - lf.emptied), (unsigned long long)(f->fits - lf.fits));
    ls = *s;
    lf = *f;
}

/* The 60 fps option's lines (core/game/fps60.c): stdout and the framelog; a replay checks every switch. */
static FILE *g_flog;
int datarun_fps60_switch(const char *line);
void datarun_fps60_input(u32 frame);
static void host_fps60_log(const char *line) {
    printf("%s\n", line);
    if (g_flog) fprintf(g_flog, "%s\n", line);
    if (getenv("SA_REPLAY") && !strncmp(line, "fps60: field ", 13) && strstr(line, " cadence ")) datarun_fps60_switch(line);
}
/* SA_FAST_EPOINTS=1: the frame and step waits are heads and the platform's hook runs at the step wait, as in the 3DS apps
 * with present_early=2; the hook only counts here. Nothing the game sees may change: the fast gates give the same lines with
 * EXTRA_CFLAGS=-DHOST_FAST_EPOINTS=1 (gates.sh clears the environment). */
#ifndef HOST_FAST_EPOINTS
#define HOST_FAST_EPOINTS 0
#endif
static u64 g_step_waits;
static void step_wait_hook(void) { g_step_waits++; }

/* The lag step's lines (core/fast/lagstep.c): stdout and the framelog; a replay checks every decision line. */
int datarun_lag_switch(const char *line);
void datarun_lag_input(u32 frame);
static void host_lag_log(const char *line) {
    printf("%s\n", line);
    if (g_flog) fprintf(g_flog, "%s\n", line);
    if (getenv("SA_REPLAY") && (!strncmp(line, "lag: third ", 11) ||
                                (!strncmp(line, "lag: field ", 11) && strstr(line, " total "))))
        datarun_lag_switch(line);
}
/* SA_LAGSTEP_PATTERN="0110...@F" (mode 4, live): the step for picture n of play when the n-th digit is 1 (over again from
 * its first digit), until field F (none: to the end), then the account on simulated times (SA_LAGSTEP_SIM). Every order
 * of pictures with two and three bodies can be made so. */
static const char *g_lpat;
static u32 g_lpat_n, g_lpat_end = ~0u;
static void lag_pattern_parse(const char *s) {
    u32 n = 0;
    while (s && (s[n] == '0' || s[n] == '1')) n++;
    if (!n) return;
    g_lpat = s;
    g_lpat_n = n;
    if (s[n] == '@') g_lpat_end = (u32)strtoul(s + n + 1, NULL, 10);
}
/* Mode 4 without a console: a field's work as in SA_LAGSTEP_SIM, on a clock that sleeps as the app's frame limiter does (it
 * gives the account times such as the app's: wall time, the sleep in it). In microseconds. */
typedef struct LagSim { s64 now, next; } LagSim;
static s64 lag_sim_field(LagSim *m, s64 work, s64 field) {
    const s64 t0 = m->now;
    m->now += work;
    m->next += field;
    if (m->now > m->next + 4 * field) m->next = m->now - 4 * field;
    if (m->now < m->next) m->now = m->next;
    return m->now - t0;
}
/* SA_LAGSTEP_WANT="F:1;F:0;...": modes 2 and 3's wishes at those frames (scripted runs, the gate lag-replay) */
typedef struct LagWant { u32 frame; int on; } LagWant;
static LagWant g_lwant[256];
static int g_lwant_n, g_lwant_i;
static void lag_script_parse(const char *s) {
    while (s && *s && g_lwant_n < 256) {
        char *e;
        unsigned long fr = strtoul(s, &e, 10);
        if (e == s || *e != ':') break;
        long w = strtol(e + 1, &e, 10);
        g_lwant[g_lwant_n].frame = (u32)fr;
        g_lwant[g_lwant_n].on = w != 0;
        g_lwant_n++;
        while (*e == ';' || *e == ',' || *e == ' ') e++;
        s = e;
    }
}
/* The fast runtime (core fast.h): its summary lines, its watchdog's clock, SA_FAST_FROM_E's E point hook (chained in
 * front of stepx.c's). The switch stops the slice right after the E point's instruction (as SA_STEPX_U1_AT does), so
 * every engine switches at the same instruction. */
static void host_print_line(const char *line) { printf("%s\n", line); }
#include "threadtime.h" /* this thread's processor time: a full PC makes no watchdog line */
static u64 host_ms(void) { return (u64)thread_ms(); }
/* SA_FAST_SNDPHASE=1 (fast mode, sound S1's cost): the SH-4's reads of the sound driver's status window (sound RAM
 * 0x13000-0x13FFF) by the eighth of the field the device clock is in, and by the lines the clock passed since the
 * previous such read (the sound worker's work that a read may wait for, S1) */
extern u32 (*g_io_read_hook)(u32 a, int size, u32 v);
static u64 g_snd_phase[8], g_snd_lag[6], g_snd_reads, g_snd_lines0;
static u32 snd_phase_hook(u32 a, int size, u32 v) {
    (void)size;
    u32 p = a & 0x1FFFFFFFu;
    if (g_fast && p >= 0x00813000u && p < 0x00814000u) {
        g_snd_reads++;
        g_snd_phase[(dc_fast_line() * 8u) / (dc_fast_lines() ? dc_fast_lines() : 1u) & 7u]++;
        u64 d = g_fast_stats.lines - g_snd_lines0;
        g_snd_lines0 = g_fast_stats.lines;
        g_snd_lag[d == 0 ? 0 : d <= 8 ? 1 : d <= 64 ? 2 : d <= 262 ? 3 : d <= 525 ? 4 : 5]++;
    }
    return v;
}
static void snd_phase_report(void) {
    printf("fast: sound status reads %llu; by eighth of the field:", (unsigned long long)g_snd_reads);
    for (int i = 0; i < 8; i++) printf(" %llu", (unsigned long long)g_snd_phase[i]);
    printf("; by lines passed since the previous read (0, 1-8, 9-64, 65-262, 263-525, more):");
    for (int i = 0; i < 6; i++) printf(" %llu", (unsigned long long)g_snd_lag[i]);
    printf("\n");
}
static u64 g_fast_from_e = ~0ull;
static void (*g_fast_ext_prev)(u32 pc, u64 n);
static void fast_from_e_hook(u32 pc, u64 n) {
    if (g_fast_ext_prev) g_fast_ext_prev(pc, n);
    if (n == g_fast_from_e && !g_fast) {
        printf("fast: switching to fast mode at E%llu (pc %08X, field %llu)\n", (unsigned long long)n, pc,
               (unsigned long long)dc_stats()->frames);
        fast_switch_request();
    }
}
/* SA_FPS60_WANT="F:30;F:60;...": mode 2's wishes at those frames (scripted runs; a 3DS session's come from
 * its wall time and are replayed from its log) */
typedef struct FpsWant { u32 frame; int draw60; } FpsWant;
static FpsWant g_fwant[256];
static int g_fwant_n, g_fwant_i;
static void fps60_script_parse(const char *s) {
    while (s && *s && g_fwant_n < 256) {
        char *e;
        unsigned long fr = strtoul(s, &e, 10);
        if (e == s || *e != ':') break;
        long w = strtol(e + 1, &e, 10);
        g_fwant[g_fwant_n].frame = (u32)fr;
        g_fwant[g_fwant_n].draw60 = w == 60;
        g_fwant_n++;
        while (*e == ';' || *e == ',' || *e == ' ') e++;
        s = e;
    }
}

static unsigned __stdcall aica_thread_main(void *arg) { (void)arg; aica_worker(NULL); return 0; }

/* SA_AICA_PARK=1 (with SA_AICA_THREAD=1): the worker parks on an auto-reset
 * event like the 3DS build's LightEvent, and SH-4-side waits yield; tests the
 * park/kick hand-off (results must stay identical). Win32 declared by hand
 * to keep windows.h out of the core headers' way. */
__declspec(dllimport) void *__stdcall CreateEventA(void *attr, int manual, int initial, const char *name);
__declspec(dllimport) int __stdcall SetEvent(void *ev);
__declspec(dllimport) unsigned long __stdcall WaitForSingleObject(void *h, unsigned long ms);
__declspec(dllimport) int __stdcall SwitchToThread(void);
__declspec(dllimport) int __stdcall QueryPerformanceCounter(long long *count);
__declspec(dllimport) int __stdcall QueryPerformanceFrequency(long long *freq);
__declspec(dllimport) int __stdcall CloseHandle(void *h);
__declspec(dllimport) int __stdcall SetThreadPriority(void *h, int prio);
__declspec(dllimport) int __stdcall GetProcessTimes(void *h, void *creation, void *exit, void *kernel, void *user);
__declspec(dllimport) void *__stdcall GetCurrentProcess(void);
static void *g_park_ev;
static void host_park(void) { WaitForSingleObject(g_park_ev, 0xFFFFFFFFu); }
static void host_kick(void) { SetEvent(g_park_ev); }
static void host_wait(void) { SwitchToThread(); }
static u64 qpc(void) { long long c = 0; QueryPerformanceCounter(&c); return (u64)c; }
#if MOVIE_NATIVE_ON
static u64 mn_clock_us(void) {
    static long long hz;
    if (!hz) QueryPerformanceFrequency(&hz);
    return (u64)((double)qpc() * 1e6 / (double)hz);
}
#endif

/* Disc read-ahead worker (hle.h), on by default as on the New 3DS;
 * SA_GD_THREAD=0 keeps every disc read on the emulation thread (same
 * results either way), and then no file is kept. SA_GD_KEEP=N: N KB for the
 * files read again (default 2048, 0: none). Auto-reset events like the 3DS build's LightEvents. */
static void *g_gd_work_ev, *g_gd_done_ev;
static void gd_host_park(void) { WaitForSingleObject(g_gd_work_ev, 0xFFFFFFFFu); }
static void gd_host_kick(void) { SetEvent(g_gd_work_ev); }
static void gd_host_wait(void) { WaitForSingleObject(g_gd_done_ev, 0xFFFFFFFFu); }
static void gd_host_done(void) { SetEvent(g_gd_done_ev); }
static unsigned __stdcall gd_thread_main(void *arg) { (void)arg; gd_worker(); return 0; }

/* "gd:" line: disc reads since *last (or since boot), then *last = now. */
static void gd_line(const char *what, u64 frame, GdStats *last) {
    GdStats s;
    gd_stats(&s);
    GdStats z;
    memset(&z, 0, sizeof z);
    const GdStats *l = last ? last : &z;
    printf("gd: %s frame %llu calls %u sectors %u fsreads %u seeks %u hits %u waits %u ahead %u unused %u cancels %u"
           " errors %u kept %u keptsec %u%s\n", what, (unsigned long long)frame, s.calls - l->calls, s.sectors - l->sectors,
           s.fsreads - l->fsreads, s.seeks - l->seeks, s.hits - l->hits, s.waits - l->waits, s.ahead - l->ahead,
           s.unused - l->unused, s.cancels - l->cancels, s.errors, s.kept - l->kept, s.kept_sectors - l->kept_sectors, gd_async_on() ? " (read-ahead)" : "");
    if (g_prof_clock) /* SA_TIMING: rdtsc ticks in gd_read_sectors, of them waiting, and in worker reads */
        printf("gd: %s ticks %llu waitticks %llu busyticks %llu\n", what, (unsigned long long)(s.ticks - l->ticks),
               (unsigned long long)(s.wait_ticks - l->wait_ticks), (unsigned long long)(s.busy_ticks - l->busy_ticks));
    if (last) *last = s;
}

/* SA_FRAMELOG=dir: a run folder like the 3DS hardware-test build writes
 * (log.txt with hash/check/end lines, frames.csv with the same columns; only
 * wall/emu timing in QueryPerformanceCounter ticks and the deterministic
 * counters are filled), for tools/reports/hwlog.py. Like a 3DS session log, log.txt
 * also has the rtc:, game:, video:, vmu: and input: lines, so it replays itself
 * (SA_REPLAY=dir/log.txt, or as a 3DS replay.txt) with this build's hashes. */
static FILE *g_fcsv;
static long long g_qpc_hz = 1;
static void framelog_open(const char *dir, const char *replay) {
    char p[600];
    snprintf(p, sizeof p, "%s/log.txt", dir);
    g_flog = fopen(p, "w");
    snprintf(p, sizeof p, "%s/frames.csv", dir);
    g_fcsv = fopen(p, "w");
    if (!g_flog || !g_fcsv) { fprintf(stderr, "SA_FRAMELOG: cannot write to %s\n", dir); exit(1); }
    long long hz = 0;
    QueryPerformanceFrequency(&hz);
    if (hz > 0) g_qpc_hz = hz;
    fprintf(g_flog, "sys: build host-runner %s\n", __DATE__);
    fprintf(g_flog, "sys: model host\n");
    fprintf(g_flog, "sys: env host replay %s tick_hz %lld\n", replay ? replay : "none", hz);
    host_vmu_log_line(g_flog); /* the boot "vmu:" line, as the 3DS log has it */
    fprintf(g_flog, "rtc: base %lu\n", (unsigned long)aica_get_rtc_base());
    /* the boot's identity (gameid.h), as a 3DS session log has it: a replay of this log compares it */
    if (gameid_line()[0]) fprintf(g_flog, "game: %s\n", gameid_line());
    fprintf(g_fcsv, "# sarecomp frames v1 build host tick_hz %lld model host\n", hz);
    fprintf(g_fcsv, "frame,t_end,wall,emu,sh4,rnd,tex,aica,gd,syncw,qfull,prs,gpuw,snd,sleep,excl,wrk,insns,rins,nins,"
                    "chash,pc,verts,batches,texdec,gdsec,flags,ccnt,pmn0,pmn1,gpu_us\n");
}

/* SA_PVRHASH=path: one line per STARTRENDER with a hash of the whole captured
 * PvrFrame (every vertex, triangle polygon index, the draw order, the
 * polygons the triangles use, the z range, the background, the register
 * window), then the hook that was installed runs. Two runners that capture
 * the same frames write the same file: the check for changes to the TA
 * capture (a native's direct vertices, ta.c's fast paths) over whole replays.
 * Works with SA_NO_RENDER=1 (then nothing is drawn). */
static FILE *g_pvrhash;
static void (*g_pvrhash_next)(const PvrFrame *f);
u32 host_fnv(u32 h, const void *p, size_t n) {
    const u8 *b = (const u8 *)p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 16777619u;
    return h;
}
#define pvrhash_fnv host_fnv
static u32 pvrhash_npolys(const PvrFrame *f) { /* the polygons the triangles use */
    u32 np = 0;
    for (u32 t = 0; t < f->ntris; t++) if (f->tri_poly[t] + 1 > np) np = f->tri_poly[t] + 1;
    return np;
}
/* the first np polygons (of them those with a mark, if there are marks), the background, the registers */
static u32 pvrhash_rest(u32 h, const PvrFrame *f, u32 np, const u32 *mark) {
    for (u32 i = 0; i < np; i++) { /* field by field: PvrPoly has padding */
        if (mark && !mark[i]) continue;
        const PvrPoly *q = &f->polys[i];
        const u32 w[4] = {q->pcw, q->isp, q->tsp, mark && !(q->isp & 0x02000000u) ? 0u : q->tcw};
        h = pvrhash_fnv(h, w, 16);
        h = pvrhash_fnv(h, &q->list, 1);
        h = pvrhash_fnv(h, &q->user_clip, 1);
        h = pvrhash_fnv(h, q->clip, 8);
    }
    h = pvrhash_fnv(h, &f->has_bg, sizeof f->has_bg);
    if (f->has_bg) {
        h = pvrhash_fnv(h, &f->bg_poly.pcw, 16);
        h = pvrhash_fnv(h, f->bg, sizeof f->bg);
    }
    return pvrhash_fnv(h, f->regs, sizeof f->regs);
}
u32 pvr_frame_hash(const PvrFrame *f) { /* of a completed and ordered frame (also rjcheck.c's SA_RJ_ALONE, on its worker) */
    const u32 nd = f->n_opaque + f->n_punch + f->n_trans, np = pvrhash_npolys(f);
    u32 h = 2166136261u;
    h = pvrhash_fnv(h, &f->ntris, 4);
    h = pvrhash_fnv(h, &f->n_opaque, 4);
    h = pvrhash_fnv(h, &f->n_punch, 4);
    h = pvrhash_fnv(h, &f->n_trans, 4);
    h = pvrhash_fnv(h, f->verts, (size_t)f->ntris * 3 * sizeof(PvrVert));
    h = pvrhash_fnv(h, f->tri_poly, (size_t)f->ntris * 4);
    h = pvrhash_fnv(h, f->order, (size_t)nd * 4);
    h = pvrhash_fnv(h, &f->vert_zmin, 4);
    h = pvrhash_fnv(h, &f->vert_zmax, 4);
    return pvrhash_rest(h, f, np, NULL);
}
/* SA_PVRHASH_IN=dots: the pictures without what lies outside of them. A triangle whose corners are all more than that many
 * dots beyond one same edge of the 640 x 480 is left out of the hash, of the counts and of the drawing order; the line ends
 * with how many those are. So two runs that differ in such triangles alone (SA_OFFSCREEN: 32 dots) write the same but for
 * that number. What else the renderers take from a polygon's triangles is in the hash too: the first one of its last run,
 * by which 3D sorts the polygons (pvr_s3d.h), be it inside or not, and the frame's range of depths. SA_RJ_ALONE's lines
 * (rjcheck.c) say the same of what the render job draws. SA_PVRHASH_IN=SIDESxTOP (49.9x31.9): the first number for the left
 * and the right edge, the second for the upper and the lower one (SA_OFFSCREEN_WIDE moves the sides alone). With a p at
 * the end the polygons without a triangle inside are left out too, and the others counted without them: SA_UNSEEN does not
 * send the headers of the models it leaves. And two words count only where the polygon uses them, as for the renderers: the
 * texture's with the texture bit, a corner's offset colour with that and the offset bit. Elsewhere the game sends what the
 * store queue or the light of some model before has left. */
f32 g_pvrhash_in, g_pvrhash_in_y;
static int g_pvrhash_in_p;
static u32 pvrhash_tri(u32 h, const PvrFrame *f, u32 t) {
    PvrVert v[3];
    memcpy(v, f->verts + (size_t)t * 3, sizeof v);
    if (g_pvrhash_in_p && (~f->polys[f->tri_poly[t]].isp & 0x03000000u)) v[0].ofs = v[1].ofs = v[2].ofs = 0;
    return pvrhash_fnv(h, v, sizeof v);
}
int pvr_tri_outside(const PvrVert *v) {
    const f32 x0 = -g_pvrhash_in, x1 = 640 + g_pvrhash_in, y0 = -g_pvrhash_in_y, y1 = 480 + g_pvrhash_in_y;
    return (v[0].x < x0 && v[1].x < x0 && v[2].x < x0) || (v[0].x > x1 && v[1].x > x1 && v[2].x > x1) ||
           (v[0].y < y0 && v[1].y < y0 && v[2].y < y0) || (v[0].y > y1 && v[1].y > y1 && v[2].y > y1);
}
u32 pvr_frame_hash_in(const PvrFrame *f, u32 *in, u32 *drawn) {
    u32 h = 2166136261u, n = 0, np = 0, nd = 0;
    const u32 all = pvrhash_npolys(f);
    u32 *const at = (u32 *)malloc(((size_t)f->ntris + 2 * (size_t)all + 1) * 4), /* a triangle's number among those inside */
        *const first = at + f->ntris, *const seen = first + all;                 /* a polygon's first triangle; has it one inside */
    if (!at) { fprintf(stderr, "SA_PVRHASH_IN: no memory\n"); exit(1); }
    memset(seen, 0, (size_t)all * 4);
    for (u32 t = 0; t < f->ntris; t++) {
        const PvrVert *const v = f->verts + (size_t)t * 3;
        const u32 p = f->tri_poly[t];
        if (!t || p != f->tri_poly[t - 1]) first[p] = t;
        at[t] = 0xFFFFFFFFu;
        if (pvr_tri_outside(v)) continue;
        at[t] = n++;
        seen[p] = 1;
        if (p + 1 > np) np = p + 1;
    }
    if (g_pvrhash_in_p) for (u32 p = 0, k = 0; p < np; p++) if (seen[p]) seen[p] = ++k; /* its number among those, from 1 */
    for (u32 t = 0; t < f->ntris; t++) {
        const u32 p = f->tri_poly[t], num = g_pvrhash_in_p ? seen[p] - 1 : p;
        if (at[t] != 0xFFFFFFFFu) h = pvrhash_fnv(pvrhash_tri(h, f, t), &num, 4);
    }
    for (u32 p = 0; p < np; p++) if (seen[p]) h = pvrhash_tri(h, f, first[p]);
    const u32 end[3] = {f->n_opaque, f->n_opaque + f->n_punch, f->n_opaque + f->n_punch + f->n_trans};
    for (u32 k = 0, i = 0; k < 3; k++) {
        for (; i < end[k]; i++) if (at[f->order[i]] != 0xFFFFFFFFu) { h = pvrhash_fnv(h, &at[f->order[i]], 4); nd++; }
        h = pvrhash_fnv(h, &nd, 4);
    }
    h = pvrhash_fnv(pvrhash_fnv(h, &f->vert_zmin, 4), &f->vert_zmax, 4);
    *in = n;
    *drawn = nd;
    h = pvrhash_rest(h, f, np, g_pvrhash_in_p ? seen : NULL);
    free(at);
    return h;
}
#undef pvrhash_fnv
static void pvrhash_hook(const PvrFrame *f) {
    if (!g_pvrhash) return;
    if (g_pvrhash_in) {
        u32 in, drawn;
        const u32 h = pvr_frame_hash_in(f, &in, &drawn);
        fprintf(g_pvrhash, "pvr %u field %llu in %u drawn %u hash %08X out %u\n", (unsigned)f->frame_id,
                (unsigned long long)dc_stats()->frames, (unsigned)in, (unsigned)drawn, (unsigned)h, (unsigned)(f->ntris - in));
        if (g_pvrhash_next) g_pvrhash_next(f);
        return;
    }
    fprintf(g_pvrhash, "pvr %u field %llu tris %u drawn %u polys %u hash %08X\n", (unsigned)f->frame_id,
            (unsigned long long)dc_stats()->frames, (unsigned)f->ntris, (unsigned)(f->n_opaque + f->n_punch + f->n_trans),
            (unsigned)pvrhash_npolys(f), (unsigned)pvr_frame_hash(f));
    if (g_pvrhash_next) g_pvrhash_next(f);
}
/* The render hook for the frame to come: with SA_PVRHASH the hash hook stays installed (it hashes every
 * render, drawn or not) and h runs after it. The per-frame hook choices (SA_RENDER_SPARSE, SA_BOT_SHOTS)
 * go through this. */
static void set_render_hook(void (*h)(const PvrFrame *f)) {
    if (g_pvrhash) { g_pvrhash_next = h; h = pvrhash_hook; }
    if (!tails_check_next(h)) g_pvr_render_hook = h; /* SA_TAILS_LISTS (tailscheck.c): its hook runs first */
}

/* SA_BATCH_STATS=1: how many draw batches the 3DS renderer makes per frame (a new
 * batch per polygon header) against merging runs of identical render state. */
static u64 g_bs_frames, g_bs_tris, g_bs_poly, g_bs_state;
static u32 g_bs_max_tris, g_bs_max_tris_frame, g_bs_max_batches, g_bs_max_tex, g_bs_max_tex_w, g_bs_max_tex_h;
static int g_bs_draw;
static void batch_stats_hook(const PvrFrame *f) {
    u32 total = f->n_opaque + f->n_punch + f->n_trans, cur = 0xFFFFFFFFu, batches = 0;
    const PvrPoly *last = NULL;
    g_bs_frames++;
    g_bs_tris += total;
    if (total > g_bs_max_tris) { g_bs_max_tris = total; g_bs_max_tris_frame = (u32)dc_stats()->frames; }
    for (u32 i = 0; i < total; i++) {
        u32 pi = f->tri_poly[f->order[i]];
        const PvrPoly *pp = &f->polys[pi];
        if (pi != cur) { g_bs_poly++; cur = pi; }
        if (!last || pp->isp != last->isp || pp->tsp != last->tsp || pp->tcw != last->tcw || pp->list != last->list) {
            g_bs_state++;
            batches++;
            if ((pp->isp >> 25) & 1) { /* textured: size of the decode the 3DS renderer needs */
                u32 w = (u32)pvr_tex_w(pp->tsp), h = (pp->tcw >> 31) & 1 ? w : (u32)pvr_tex_h(pp->tsp);
                if (w * h > g_bs_max_tex) { g_bs_max_tex = w * h; g_bs_max_tex_w = w; g_bs_max_tex_h = h; }
            }
        }
        last = pp;
    }
    if (batches > g_bs_max_batches) g_bs_max_batches = batches;
    if (g_bs_draw) pvr_soft_render(f);
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: %s <content_dir> <gdi_path> [frames] [out.ppm]\n", argv[0]);
        return 1;
    }
    int frames = argc > 3 ? atoi(argv[3]) : 300;
    const char *ppm = argc > 4 ? argv[4] : NULL;
    /* Denormals flush to zero (FTZ) and read as zero (DAZ) on this thread,
     * which runs the SH-4: the 3DS VFP always runs flush-to-zero (libctru's
     * FPSCR 0x03000000), and the game always sets FPSCR.DN = 1, under which
     * the SH-4 does the same. SA_FTZ=0 (or SA_NO_FTZ) keeps IEEE denormals,
     * for experiments only: the host then no longer matches the 3DS. */
    {
        const char *ftz = getenv("SA_FTZ");
        if (!(ftz && ftz[0] == '0') && !env_on("SA_NO_FTZ")) {
            _MM_SET_FLUSH_ZERO_MODE(_MM_FLUSH_ZERO_ON);
            _MM_SET_DENORMALS_ZERO_MODE(_MM_DENORMALS_ZERO_ON);
        } else printf("fpu: denormals kept (SA_FTZ=0): results can differ from the 3DS\n");
    }
    /* SA_NO_FUNCS=1: no function tier (core recomp_func.h), the blocks only. Read before dc_boot, whose
     * recomp_init resolves the tier (read after it, it would do nothing) */
    if (env_on("SA_NO_FUNCS")) g_recomp_func_enabled = 0;
    /* SA_COLDBOOT=<folder>: make the RAM snapshot from the disc alone (coldboot.c), then exit; argv[1] is unused */
    if (getenv("SA_COLDBOOT")) { int coldboot_main(const char *gdi, const char *dir); return coldboot_main(argv[2], getenv("SA_COLDBOOT")); }
    /* SA_SNAPCOPY=<file>: the start-up image from its packed copy, made there when there is none (core snapcopy.h) */
    g_snapcopy_path = getenv("SA_SNAPCOPY");
    /* SA_PREPARE=1 and no postpal-main-ram.bin in the content folder: the 3DS apps' first-start route (core
     * coldboot.h), the image prepared from the disc, checked, written there (or kept in memory when it cannot be),
     * then the start as usual. Without the switch, or with the file there (even one that cannot be read), nothing
     * of it runs: a mistyped content folder fails as before. */
    if (env_on("SA_PREPARE") && cold_image_absent(argv[1])) {
        printf("prepare: no %s/postpal-main-ram.bin: preparing the game from the disc\n", argv[1]);
        {
            u32 fnv = 0;
            int st = cold_make_file(argv[1], argv[2], NULL, NULL, &fnv);
            if (st != COLD_WRITTEN && st != COLD_IN_MEMORY) return 2;
            if (st == COLD_IN_MEMORY) {
                if (!dc_boot_ram(argv[2])) return 2;
                goto booted;
            }
        }
    }
    if (!dc_boot(argv[1], argv[2])) return 2;
booted:
    /* SA_WALK_FUZZ=n: the searches' forged test through the natives (walkcheck.c), then exit */
    if (getenv("SA_WALK_FUZZ")) return wcf_fuzz(atol(getenv("SA_WALK_FUZZ"))) ? 1 : 0;
    /* SA_TRIFAR_FUZZ=n: the sphere query's look-ahead against the game's code on forged queries (tricheck.c), then exit */
    if (getenv("SA_TRIFAR_FUZZ")) return tri_fuzz(atol(getenv("SA_TRIFAR_FUZZ"))) ? 1 : 0;
    /* SA_HIDDEN_FORGE=dir: every row of the table of the work of the step that is not drawn (hidcheck.c), then exit */
    if (getenv("SA_HIDDEN_FORGE")) return hid_forge(getenv("SA_HIDDEN_FORGE")) ? 1 : 0;
#if MOVIE_NATIVE_ON
    /* SA_MOVIE_BENCH=1: the console movie bench's run on the PC (core movie_native.c), then exit */
    if (getenv("SA_MOVIE_BENCH")) {
        static MnBenchRes res;
        static const struct { const char *name; u32 bytes, pics; } k_files[] = {
            {"SLH448_1.SFD", 8u << 20, 2048}, {"SAH448_6.SFD", 8u << 20, 300},
            /* SA_MOVIE_BENCH_ALL=1: also every other movie on the disc (the first 64 MB, every picture) */
            {"SAH448_6.SFD", 64u << 20, 2048}, {"SA1_600.SFD", 64u << 20, 2048}, {"SA2_600.SFD", 64u << 20, 2048},
            {"SA3_600.SFD", 64u << 20, 2048}, {"SA4_600.SFD", 64u << 20, 2048}, {"SA5_600.SFD", 64u << 20, 2048},
            {"SA6_600.SFD", 64u << 20, 2048}, {"SA7_300.SFD", 64u << 20, 2048}, {"SA8_600.SFD", 64u << 20, 2048}};
        const int nfiles = getenv("SA_MOVIE_BENCH_ALL") ? 11 : 2;
        for (int i = 0; i < nfiles; i++) {
            u8 *es;
            u32 n;
            if (!mn_bench_load("SONICAD", k_files[i].name, k_files[i].bytes, &es, &n)) { printf("mnbench: %s not loaded\n", k_files[i].name); continue; }
            printf("mnbench: %s video %u bytes\n", k_files[i].name, (unsigned)n);
            mn_bench_es(es, n, k_files[i].pics, mn_clock_us, &res);
            mn_bench_log(k_files[i].name, &res, atoi(getenv("SA_MOVIE_BENCH")) > 1);
            free(es);
        }
        return 0;
    }
#endif
    g_line_hook = sample_pc;
    g_prof = env_on("SA_PROF");
    /* SA_STATELOG=1: a state line per field, by the state lines' hash (dc_line_hash). "old": by the hash they had before
     * it, the checkpoints' (to compare with a runner of then); "both": the new lines, and the old ones as "oldstate" */
    int statelog = env_on("SA_STATELOG");
    const int line_new = statelog && strcmp(getenv("SA_STATELOG"), "old") != 0;
    const int line_old = statelog && (!line_new || !strcmp(getenv("SA_STATELOG"), "both"));
    if (line_new) printf(SH_LINE "\n"); /* (tools/gates.sh takes the reference lines by it) */
    int statelog_regs = statelog && env_on("SA_STATELOG_REGS"); /* one more line per field: "regs F H" */
    g_state_extra = statelog; /* TA and mixer hashes accumulate from the first frame */
    if (env_on("SA_TRACE_BLOCKS")) {
        g_tb_index = (u32 *)calloc(TB_INDEX, 4);
        g_sh4_block_hook = trace_block;
    }
    int code_writes = env_on("SA_CODE_WRITES"), arm7_reads = env_on("SA_ARM7_READS");
    int interp_prof = env_on("SA_INTERP_PROF"), aica_access = env_on("SA_AICA_ACCESS");
    if (code_writes) { extern u32 *g_code_write_hist; g_code_write_hist = (u32 *)calloc(RAM_SIZE >> 5, 4); }
    if (arm7_reads) {
        extern u32 *g_arm_read_hist, *g_arm_pc_hist;
        g_arm_read_hist = (u32 *)calloc(0x4000, 4);
        g_arm_pc_hist = (u32 *)calloc(0x8000, 4);
    }
    if (interp_prof) { extern u32 *g_interp_hist; g_interp_hist = (u32 *)calloc(0x20000, 4); }
    if (env_on("SA_INTERP_DUMP")) {
        extern u32 *g_reject_hist, *g_reject_miss_hist;
        g_reject_hist = (u32 *)calloc(RAM_SIZE >> 1, 4);
        g_reject_miss_hist = (u32 *)calloc(RAM_SIZE >> 1, 4);
        g_ie_index = (u32 *)calloc(IE_INDEX, 4);
        g_interp_hook = interp_hook;
        g_ie_bot_only = env_on("SA_INTERP_BOT_ONLY");
    }
    if (getenv("SA_WATCH") || getenv("SA_CALLS") || getenv("SA_TRAP")) watch_open();
    /* SA_WARP: the warp bot (warpbot.c) drives the controller and, through the warp machine
     * (core/game/warp.c, warprun.c), the level changes; it starts once the machine is set up */
    int warpbot = getenv("SA_WARP") != NULL;
    g_tb_side = warpbot && g_sh4_block_hook != NULL;
    int bot_shots = warpbot && getenv("SA_BOT_SHOTS") && atoi(getenv("SA_BOT_SHOTS")) > 0;
    if (getenv("SA_GD_LOG_MAX")) g_gd_log_max = (u32)atoi(getenv("SA_GD_LOG_MAX")); /* "gd:" log lines at most */
    if (getenv("SA_PROF_FROM")) g_prof_from = strtoull(getenv("SA_PROF_FROM"), NULL, 0);
    if (getenv("SA_WAV") && (g_wav = fopen(getenv("SA_WAV"), "wb")) != NULL) wav_header(g_wav, 0);
    if (g_wav && getenv("SA_WAV_INDEX")) g_wav_index = fopen(getenv("SA_WAV_INDEX"), "w");
    g_pvr_render_hook = env_on("SA_NO_RENDER") ? NULL : pvr_soft_render;
    /* SA_RENDER_SPARSE=1 (with SA_DUMP_EVERY): draw only the 4 frames before each dump, like
     * SA_NO_RENDER otherwise (cheap pictures of a long run) */
    int render_sparse = env_on("SA_RENDER_SPARSE") && g_pvr_render_hook == pvr_soft_render;
    if (env_on("SA_BATCH_STATS")) { g_bs_draw = g_pvr_render_hook != NULL; g_pvr_render_hook = batch_stats_hook; }
    /* SA_HUD_SPLIT=N: N is the dump interval (0 = no periodic dumps), so any value turns it on */
    if (getenv("SA_HUD_SPLIT")) { void hud_split_hook(const PvrFrame *f); g_pvr_render_hook = hud_split_hook; } /* hud_split.c */
    /* SA_S3D_TABLE / SA_S3D_SHOTS (stereo_soft.c, research): polygon tables and left/right-eye pictures of chosen renders */
    { int s3d_init(void (**hook)(const PvrFrame *f)); s3d_init(&g_pvr_render_hook); }
    /* SA_S3D_CENSUS=dir (s3d_census.c, research): every picture's flat candidates and kept full frames */
    { int s3d_census_init(void (**hook)(const PvrFrame *f)); s3d_census_init(&g_pvr_render_hook); }
    if (getenv("SA_PVRHASH_IN")) {
        char *e;
        g_pvrhash_in = g_pvrhash_in_y = strtof(getenv("SA_PVRHASH_IN"), &e);
        if (*e == 'x') g_pvrhash_in_y = strtof(e + 1, &e);
        if (*e == 'p') { g_pvrhash_in_p = 1; e++; }
        if (*e || !(g_pvrhash_in > 0) || !(g_pvrhash_in_y > 0)) { fprintf(stderr, "SA_PVRHASH_IN=DOTS or SIDESxTOP, with or without a p at the end\n"); return 1; }
    }
    if (getenv("SA_PVRHASH")) { /* SA_PVRHASH=path: a whole-frame hash per render (pvrhash_hook) */
        if (!(g_pvrhash = fopen(getenv("SA_PVRHASH"), "w"))) { fprintf(stderr, "cannot write %s\n", getenv("SA_PVRHASH")); return 1; }
        g_pvrhash_next = g_pvr_render_hook;
        g_pvr_render_hook = pvrhash_hook;
    }
    if (!tails_check_open()) return 1; /* SA_TAILS_LISTS, SA_TAILS_CHECK (tailscheck.c) */
    /* SA_MOVIELOG=path (movielog.c, diagnosis): per field instructions, renders with their textures' hash, how the
     * field ended in fast mode */
    if (getenv("SA_MOVIELOG") && !movielog_open(getenv("SA_MOVIELOG"))) {
        fprintf(stderr, "cannot write %s\n", getenv("SA_MOVIELOG"));
        return 1;
    }
    /* SA_RJ_CHECK=1|2 (rjcheck.c, docs/design/fast-apps.md "Render job"): the render job's equality check; its hook goes over
     * the ones above (they run after it with SA_RJ_SOFT=1), and the per-frame hook choices are not available with it */
    {
        int rjcheck_open(void);
        if (rjcheck_open() && (render_sparse || bot_shots || getenv("SA_MOVIELOG"))) {
            fprintf(stderr, "SA_RJ_CHECK does not go with SA_RENDER_SPARSE, SA_BOT_SHOTS or SA_MOVIELOG (they change the render hook)\n");
            return 1;
        }
    }
    if (env_on("SA_NO_RECOMP")) { g_recomp_enabled = 0; arm7_static_reset(); } /* interpreters only */
    /* The step hash and its studies (docs/design/step-hash.md), logging only. SA_WRITERS=path: who stores where in main
     * RAM (writers.c; interpreter only). SA_IRQ_SYNC=1: the U1 research mode, interrupts only at sync points
     * (core irqsync.h; interpreter only), =count: where interrupts are taken, normal timing; SA_IRQ_SYNC_FORCE=lines:
     * its watchdog. SA_STEPHASH=path: the masked state hash after every logic step (core stephash.h), with
     * SA_STEPHASH_DUMP="n,..." (main RAM after those E points) and SA_STEPHASH_ACT=path (per-page change counts). */
    int writers_open(const char *path);
    void writers_close(void);
    if (getenv("SA_WRITERS")) {
        if (g_recomp_enabled) { g_recomp_enabled = 0; printf("writers: SA_WRITERS runs the interpreter (recompiler off)\n"); }
        if (!writers_open(getenv("SA_WRITERS"))) { fprintf(stderr, "writers: out of memory\n"); return 1; }
    }
    tri_env();
    if (env_on("SA_TRIFAR_SHADOW")) tri_shadow_open(); /* interpreter only (tricheck.h) */
    hid_env();
    if (getenv("SA_TAILS_PLANT")) g_to_plant = atoi(getenv("SA_TAILS_PLANT")); /* a planted fault (natives/tailsonce.h) */
    if (env_on("SA_HIDDEN_SHADOW")) hid_shadow_open(); /* interpreter only (hidcheck.h) */
    water_check_open(); /* SA_WATER_CHECK and what goes with it (watercheck.h) */
    pair_check_open(); /* SA_PAIRS_FORGE (paircheck.h) */
    objfar_check_open(); /* SA_OBJFAR_CHECK, SA_OBJFAR_PLANT (objfarcheck.h) */
    if (env_on("SA_IRQ_SYNC")) {
        int m = !strcmp(getenv("SA_IRQ_SYNC"), "count") ? IRQSYNC_COUNT : IRQSYNC_DEFER;
        if (m == IRQSYNC_DEFER && g_recomp_enabled) {
            g_recomp_enabled = 0;
            printf("irqsync: SA_IRQ_SYNC=1 runs the interpreter (recompiler off)\n");
        }
        irqsync_init(m, getenv("SA_IRQ_SYNC_FORCE") ? (u32)strtoul(getenv("SA_IRQ_SYNC_FORCE"), NULL, 10) : 0);
        printf("irqsync: mode %s (research: interrupts %s)\n", m == IRQSYNC_COUNT ? "count" : "1",
               m == IRQSYNC_COUNT ? "at their exact cycle, counted" : "only at sync points");
    }
    if (getenv("SA_STEPHASH")) {
        if (!stephash_open(getenv("SA_STEPHASH"), getenv("SA_STEPHASH_DUMP"), getenv("SA_STEPHASH_ACT"))) {
            fprintf(stderr, "cannot write %s\n", getenv("SA_STEPHASH"));
            return 1;
        }
        printf("stephash: logging to %s\n", getenv("SA_STEPHASH"));
        g_stephash_mask = unseen_mask; /* nothing without SA_UNSEEN_MASK=1 */
        /* SA_STEPLOCK=reference step log (research): every step gets the reference step's input (stephash.h) */
        if (getenv("SA_STEPLOCK")) {
            if (!stephash_steplock_open(getenv("SA_STEPLOCK"))) {
                fprintf(stderr, "cannot read the pads of %s (a stephash 2 log)\n", getenv("SA_STEPLOCK"));
                return 1;
            }
            printf("stephash: input locked to the steps of %s\n", getenv("SA_STEPLOCK"));
        }
    }
    /* the fast engine's gameplay check (stepx.c, docs/FASTCHECK.md): SA_STEPX=path, SA_STEPLOCK_POLLS,
     * SA_STEPLOCK_ANCHORS, SA_STEPSHOT, SA_STEPX_U1_AT, SA_STEPX_POKE (test), SA_STEPX_MARK; off unless one of them is
     * set */
    void capture_init(void); /* SA_CAPTURE (capture.c): pictures of the game for the code layout's counts */
    capture_init();
    int stepx_init(void);
    void stepx_field(u32 field);
    void stepx_close(void);
    if (stepx_init() < 0) return 1;
    if (getenv("SA_RTRACE")) { /* diagnosis: SA_RTRACE=a-b, every Holly raise and STARTRENDER in those fields (core dc_hw.c) */
        extern u32 g_rtrace_lo, g_rtrace_hi;
        sscanf(getenv("SA_RTRACE"), "%u-%u", &g_rtrace_lo, &g_rtrace_hi);
    }
    if (getenv("SA_REPLAY") && !load_replay(getenv("SA_REPLAY"))) { fprintf(stderr, "cannot read %s\n", getenv("SA_REPLAY")); return 1; }
    /* SA_VIDEO=60|50: the video mode (dc_set_video_mode), 60 by default. A
     * replay runs in its session's mode. A log from before video modes has
     * no "video: mode" line and runs in 50, the game's own choice in those
     * sessions; they were recorded with 60 fields per emulated second in
     * every mode, so they no longer replay exactly anyway. An explicit
     * SA_VIDEO wins over the replay's mode. */
    int video = 60;
    if (getenv("SA_REPLAY")) {
        video = g_replay_video ? g_replay_video : 50;
        if (!g_replay_video)
            printf("replay: no 'video: mode' line (recorded before video modes): mode 50, old timing, it will diverge\n");
    }
    if (getenv("SA_VIDEO")) {
        int v = atoi(getenv("SA_VIDEO"));
        if (v != 50 && v != 60) { fprintf(stderr, "SA_VIDEO must be 60 or 50\n"); return 1; }
        if (getenv("SA_REPLAY") && v != video) printf("replay: recorded in mode %d, SA_VIDEO=%d overrides\n", video, v);
        video = v;
    }
    if (!dc_set_video_mode(video)) { fprintf(stderr, "video mode %d refused\n", video); return 1; }
    /* SA_SOUND_OUTPUT=mono|stereo: the game's own Sound Output as the app has kept it (dc_set_sound_output), stereo by
     * default. A replay starts as its session did (no line: a log from before the choice was kept, stereo) */
    const int sound_out = sound_output_choice();
    if (sound_out < 0) { fprintf(stderr, "SA_SOUND_OUTPUT must be mono or stereo\n"); return 1; }
    if (!dc_set_sound_output(sound_out)) { fprintf(stderr, "sound output %d refused\n", sound_out); return 1; }
    if (sound_out) printf("sound: output mono\n");
    host_vmu_boot(getenv("SA_REPLAY"));
    if (env_on("SA_NO_NATIVE")) { extern int g_native_enabled; g_native_enabled = 0; } /* no native blocks */
    /* SA_NO_IDLE_SKIP=1: no idle-pass skip (idle_skip.c); SA_IDLE_SKIP=count: only count the idle
     * passes it would look at; SA_IDLE_LOG=path: per frame "frame insns skipped verified rerun idle_run" */
    if (env_on("SA_NO_IDLE_SKIP")) g_is_enabled = 0;
    else if (getenv("SA_IDLE_SKIP") && !strcmp(getenv("SA_IDLE_SKIP"), "count")) g_is_enabled = -1;
#ifdef SA_CENSUS
    /* SA_CENSUS=dir: the native-port census (core/census.h, docs/design/native-sets.md). It needs the pure interpreter
     * (every instruction, load and store seen at its PC), which is state-identical to the other engines (the g5600
     * gate), so these three are forced. Logging only. */
    if (getenv("SA_CENSUS") && getenv("SA_CENSUS")[0]) {
        extern int g_native_enabled;
        g_recomp_enabled = 0; arm7_static_reset();
        g_native_enabled = 0;
        g_is_enabled = 0;
        cs_open(getenv("SA_CENSUS"));
        printf("census: logging to %s (pure interpreter)\n", getenv("SA_CENSUS"));
    }
#endif
    FILE *is_log = getenv("SA_IDLE_LOG") ? fopen(getenv("SA_IDLE_LOG"), "w") : NULL;
    FILE *vram_log = NULL;
    int vram_every = 1;
    if (getenv("SA_VRAMLOG")) { /* SA_VRAMLOG=path[,every] */
        char vp[512];
        snprintf(vp, sizeof vp, "%s", getenv("SA_VRAMLOG"));
        char *comma = strchr(vp, ',');
        if (comma) { *comma = 0; vram_every = atoi(comma + 1); }
        if (vram_every < 1) vram_every = 1;
        vram_log = fopen(vp, "w");
    }
    IdleSkipStats is_prev = g_is_stats;
    u64 is_prev_i = g_cpu.cycles;
    if (env_on("SA_TA_SLOW")) g_ta_direct = 0; /* native vertices through mem_sq_flush, not ta_strip_vertex */
    if (env_on("SA_NO_FUSED")) { extern int g_tx_fused; g_tx_fused = 0; } /* textured strips per vertex (ninja_native.h) */
    if (getenv("SA_DRAW_SKIP")) { /* the measuring key (core ninja_native.h): bit 1 the lighting, bit 2 the fused strips */
        extern int g_draw_skip;
        g_draw_skip = atoi(getenv("SA_DRAW_SKIP")) & 3;
        if (g_draw_skip) printf("draw skip: %d (measurement only: the picture is wrong)\n", g_draw_skip);
    }
    if (env_on("SA_NO_MIX")) g_aica_mix = 0;
    if (env_on("SA_STREAMCHECK")) { g_aica_stream_check = 1; g_aica_stream.min_age = ~0u; } /* aica.c, rtsim.c */
    if (aica_access) { extern u32 *g_aica_acc_hist; g_aica_acc_hist = (u32 *)calloc(0x80000, 4); }
    if (env_on("SA_TIMING")) g_prof_clock = host_ticks;
#if MOVIE_NATIVE_ON
    /* SA_MOVIE_NATIVE=game|shadow|sync|ahead|deferred (or 0-4): native movie decoding (core movie_native.h);
     * unset: sync in fast mode, the game's decoder otherwise. ahead has no worker thread here (it decodes
     * inline); deferred decodes at the fences only, with the buffer poisoned until then (a test). */
    g_mn_clock_us = mn_clock_us;
    if (getenv("SA_MOVIE_NATIVE")) {
        static const char *const k_mn[] = {"game", "shadow", "sync", "ahead", "deferred"};
        const char *v = getenv("SA_MOVIE_NATIVE");
        g_movie_native = atoi(v);
        for (int i = 0; i < 5; i++) if (!strcmp(v, k_mn[i])) g_movie_native = i;
    }
#endif
    g_pvr_fullbright = env_on("SA_FULLBRIGHT");
    /* SA_TSORT=0|1|2|3: translucent draw order (ta.h g_ta_tsort; the 3DS config key tsort) */
    if (getenv("SA_TSORT")) g_ta_tsort = atoi(getenv("SA_TSORT"));
    /* SA_TLOCAL=0|1|2: the local-pair pass of the order (modes 2 and 3; 0 off; 1 on; 2 in story events only, the default;
     * ta.h g_ta_tlocal; the 3DS config key tlocal) */
    if (getenv("SA_TLOCAL")) g_ta_tlocal = atoi(getenv("SA_TLOCAL"));
    if (getenv("SA_PVR_DEBUG")) g_pvr_soft_debug = atoi(getenv("SA_PVR_DEBUG"));
    /* SA_AICA_BULK=0: the AICA DMA word by word (aica.h aica_aram_write_bulk; on by default) */
    if (getenv("SA_AICA_BULK")) g_aica_bulk = atoi(getenv("SA_AICA_BULK"));
    if (getenv("SA_TA_PLD")) g_ta_pld = atoi(getenv("SA_TA_PLD"));
    /* SA_AICA_THREAD=1: AICA/ARM7 on a second thread, as on the 3DS (same hashes expected) */
    if (env_on("SA_AICA_THREAD") && env_on("SA_AICA_PARK")) {
        g_park_ev = CreateEventA(NULL, 0, 0, NULL); /* auto-reset: a kick before the wait is kept */
        aica_set_hooks(host_park, host_kick, host_wait);
    }
    int aica_thread = env_on("SA_AICA_THREAD") && _beginthreadex(NULL, 0, aica_thread_main, NULL, 0, NULL);
    if (aica_thread) aica_set_threaded(1);
    /* SA_GD_BIG=0: long disc commands by runs of 16 sectors (hle.h g_gd_big; on by default) */
    if (getenv("SA_GD_BIG")) g_gd_big = atoi(getenv("SA_GD_BIG"));
    uintptr_t gd_th = 0;
    {
        const char *gt = getenv("SA_GD_THREAD");
        if (!(gt && gt[0] == '0')) {
            g_gd_work_ev = CreateEventA(NULL, 0, 0, NULL);
            g_gd_done_ev = CreateEventA(NULL, 0, 0, NULL);
            if (g_gd_work_ev && g_gd_done_ev && gd_async_open(gd_host_park, gd_host_kick, gd_host_wait, gd_host_done)) {
                gd_th = _beginthreadex(NULL, 0, gd_thread_main, NULL, 0, NULL);
                if (gd_th) {
                    /* above the emulation thread, as on the 3DS: it only issues reads and waits,
                     * and on a busy PC it then runs as soon as a read is queued */
                    SetThreadPriority((void *)gd_th, 1 /* THREAD_PRIORITY_ABOVE_NORMAL */);
                    gd_async_set(1);
                    /* SA_GD_KEEP=0: the files read again (hle.h gd_keep_open) come from the disc image each time */
                    const char *gk = getenv("SA_GD_KEEP");
                    const u32 kb = gk ? (u32)atoi(gk) : 2048u;
                    if (kb) gd_keep_open(malloc((size_t)kb << 10), kb << 10);
                } else gd_async_close();
            }
        }
    }
    /* SA_GD_STATS=1: a gd: line every 60 frames (disc reads in them); =N: every N frames */
    int gd_every = getenv("SA_GD_STATS") ? atoi(getenv("SA_GD_STATS")) : 0;
    if (gd_every == 1) gd_every = 60;
    GdStats gd_last;
    gd_stats(&gd_last);
    /* SA_DUMP_EVERY=N writes build/host/frame_NNNNN.ppm every N frames. */
    int dump_every = getenv("SA_DUMP_EVERY") ? atoi(getenv("SA_DUMP_EVERY")) : 0;
    int dump_from = getenv("SA_DUMP_FROM") ? atoi(getenv("SA_DUMP_FROM")) : 0;
    if (getenv("SA_FRAMELOG")) framelog_open(getenv("SA_FRAMELOG"), getenv("SA_REPLAY"));
    if (g_flog) fprintf(g_flog, "video: mode %d\n", video);
    if (g_flog) fprintf(g_flog, "sound: output %s\n", sound_out ? "mono" : "stereo"); /* for this log's replay */
    {   /* the controller bus's list (core dc_hw.h g_busword): on in every engine; a replay reads it as its session did (its
         * "maple: busword on|off" line; none: a log from before the rule, off). SA_BUSWORD=0|1 wins over both */
        const int replaying = getenv("SA_REPLAY") != NULL, key = getenv("SA_BUSWORD") ? env_on("SA_BUSWORD") : -1;
        g_busword = replog_trifar_state(key, replaying, g_replay_busword, 1);
        const int other = replaying && g_busword != (g_replay_busword > 0);
        if (replaying || !g_busword)
            printf("maple: busword %s%s\n", g_busword ? "on" : "off", !replaying ? ""
                   : other ? ": not as recorded: checkpoints after the first use of the memory card may differ"
                   : g_replay_busword >= 0 ? " (recorded)" : " (none recorded: a log from before the rule)");
        if (g_flog) fprintf(g_flog, "maple: busword %s\n", g_busword ? "on" : "off");
    }
    {   /* SA_FPS60=0|1|2 (fps60.h): a replay runs in its session's mode (its "fps60: mode" line; none: 0);
         * SA_FPS60 wins over it. SA_FPS60_FROM=F: the option acts from field F on (experiments). Mode 2's
         * wishes: a replay's want lines, else SA_FPS60_WANT="F:30;F:60;..." (else always 60). */
        int m = 0;
        u32 from = 0;
        if (getenv("SA_REPLAY") && g_replay_fps60 >= 0) { m = g_replay_fps60; from = g_replay_fps60_from; }
        if (getenv("SA_FPS60")) {
            int v = atoi(getenv("SA_FPS60"));
            if (getenv("SA_REPLAY") && v != m) printf("replay: recorded with fps60 %d, SA_FPS60=%d overrides\n", m, v);
            m = v;
        }
        if (getenv("SA_FPS60_FROM")) from = (u32)strtoul(getenv("SA_FPS60_FROM"), NULL, 10);
        fps60_set_log(host_fps60_log);
        if (env_on("SA_FPS60_NOFIX")) fps60_set_fixes(0); /* experiments: the cadence without the effect fixes */
        fps60_init(m, video, from);
        if (getenv("SA_FPS60_WANT")) fps60_script_parse(getenv("SA_FPS60_WANT"));
    }
    /* The fast runtime (core fast.h, docs/design/fast-runtime.md), off by default. SA_FAST=1: fast mode from the first field;
     * SA_FAST_FROM=f: the exact engine to field f, fast from there; SA_FAST_FROM_E=n (with SA_STEPHASH): exact up to E
     * point n, fast from its instruction on (the rest of that field included); SA_FAST_AICA=line: the sound side also
     * advances by the CPU's own instructions; SA_FAST_WATCHDOG_MS=ms: log a field that takes more than
     * that of this thread's processor time (default 2000; logging only). A replay of a fast build's log ("engine: fast
     * <abi>") runs in fast mode; another abi is refused, and so is SA_FAST=0 with a fast log. An exact log in fast
     * mode cannot match its checkpoints (docs/FASTCHECK.md: the check locks the input per step, SA_STEPLOCK). */
    int fast_from = -1;
    {
        const char *fe = getenv("SA_FAST_FROM_E"), *ff = getenv("SA_FAST_FROM"), *fs = getenv("SA_FAST");
        int want = env_on("SA_FAST") || fe || ff;
#ifdef SA_FAST_UNTIMED
        /* this runner links an untimed set (docs/design/fast-generated-set.md): its blocks keep no exact time, so it runs only in
         * fast mode, from the first field (no exact stretch before it: SA_FAST_FROM / SA_FAST_FROM_E need F1) */
        if (fe || ff) {
            fprintf(stderr, "fast: this runner links the untimed tables (%s): fast mode from the first field only; "
                            "SA_FAST_FROM / SA_FAST_FROM_E need the exact tables (F1)\n", HOST_FAST_TABLES);
            return 1;
        }
        if (fs && !env_on("SA_FAST")) {
            fprintf(stderr, "fast: this runner links the untimed tables (%s): SA_FAST=0 refused\n", HOST_FAST_TABLES);
            return 1;
        }
        /* (a fast build's recording turns fast mode on below, with its own line) */
        if (!want && !(getenv("SA_REPLAY") && g_replay_fast_abi >= 0)) {
            printf("fast: this runner links the untimed tables (%s): fast mode from the first field\n", HOST_FAST_TABLES);
            want = 1;
        }
#endif
        if (getenv("SA_REPLAY") && g_replay_fast_abi >= 0) {
            if (g_replay_sound_real) { /* aica.h: what the game read of the sound side depended on wall time */
                fprintf(stderr, "replay: recorded with the real-time sound clock (engine: ... sound=real): not exactly"
                                " replayable (refused)\n");
                return 1;
            }
            if (g_replay_fast_abi != FAST_ENGINE_ABI) {
                fprintf(stderr, "replay: recorded by fast engine abi %d; this runner is abi %d (refused)\n", g_replay_fast_abi,
                        FAST_ENGINE_ABI);
                return 1;
            }
            if (fs && !env_on("SA_FAST")) {
                fprintf(stderr, "replay: a fast build's recording (engine: fast %d) with SA_FAST=0 (refused)\n", g_replay_fast_abi);
                return 1;
            }
            if (!want) printf("replay: a fast build's recording (engine: fast %d): fast mode\n", g_replay_fast_abi);
            want = 1;
        } else if (getenv("SA_REPLAY") && want && !getenv("SA_STEPLOCK"))
            printf("replay: an exact build's recording in fast mode: its checkpoints cannot match (the inputs are per field;"
                   " SA_STEPLOCK locks them per step)\n");
        if (want) {
            if (g_irq_sync || fps60_mode() != 0) {
                fprintf(stderr, "fast: SA_FAST excludes SA_IRQ_SYNC and SA_FPS60\n");
                return 1;
            }
            if (env_on("SA_FAST_AICA")) g_fast_aica_line = !strcmp(getenv("SA_FAST_AICA"), "line");
            if (getenv("SA_FAST_MOVIE") && !strcmp(getenv("SA_FAST_MOVIE"), "off")) { /* diagnosis: no movie clock */
                g_fast_movie_clock = 0;
                printf("fast: SA_FAST_MOVIE=off: no movie clock (diagnosis)\n");
            }
            /* proven waits (fast.h): a replay runs in its session's state (its "fast: proven waits on|off" line; none:
             * a log from before the rule, off), as for the video mode; SA_FAST_PROVEN overrides */
            if (getenv("SA_REPLAY") && !getenv("SA_FAST_PROVEN")) {
                g_fast_proven = g_replay_proven > 0;
                printf("replay: proven waits %s\n", g_replay_proven > 0 ? "on (recorded)"
                                                    : g_replay_proven == 0 ? "off (recorded)"
                                                                           : "off (none recorded: a log from before the rule)");
            } else if (getenv("SA_REPLAY") && g_replay_proven >= 0 && env_on("SA_FAST_PROVEN") != (g_replay_proven > 0))
                printf("replay: recorded with proven waits %s, SA_FAST_PROVEN overrides\n", g_replay_proven ? "on" : "off");
            if (getenv("SA_FAST_PROVEN")) { /* proven waits (fast.h): 0 = off, unsafe = the negative control */
                const char *v = getenv("SA_FAST_PROVEN");
                if (!strcmp(v, "unsafe")) {
                    g_is_probe_unsafe = 1;
                    printf("fast: SA_FAST_PROVEN=unsafe: any pass back at its start parks (a negative control)\n");
                } else if (!env_on("SA_FAST_PROVEN")) {
                    g_fast_proven = 0;
                    printf("fast: SA_FAST_PROVEN=0: no proven waits\n");
                }
            }
            /* the sphere query's far triangles (natives/trifar_guest.h), stepped over by the compiled code only and
             * without counting their instructions, which the checks compare with the interpreter's: off, unless
             * SA_TRIFAR=1 asks for the apps' default or the replayed session had them on. A replay in the other state
             * compares main and sound RAM */
            const int replaying = getenv("SA_REPLAY") != NULL;
            g_trifar_on = replog_trifar_state(getenv("SA_TRIFAR") ? env_on("SA_TRIFAR") : -1, replaying, g_replay_trifar, 0) &&
                          g_recomp_enabled;
            g_replay_without = replog_trifar_no_cpu(g_trifar_on, replaying, g_replay_trifar);
            if (g_trifar_on || g_replay_without)
                printf("fast: trifar %s%s\n", g_trifar_on ? "on" : "off", !g_replay_without ? ""
                       : ", not as recorded: the checkpoints compare main and sound RAM, not the CPU's hash");
            /* a model outside the picture left at once (natives/unseen.h; with SA_OFFSCREEN's bits 1 and 2): the same with
             * SA_UNSEEN=1. A replay in the other state compares sound RAM alone */
            g_unseen_on = replog_trifar_state(getenv("SA_UNSEEN") ? env_on("SA_UNSEEN") : -1, replaying, g_replay_unseen, 0) &&
                          g_recomp_enabled && (g_offscreen & NJO_MODELS) == NJO_MODELS;
            const int unseen_other = replog_trifar_no_cpu(g_unseen_on, replaying, g_replay_unseen);
            if (unseen_other) g_replay_without = 2;
            if (g_unseen_on || unseen_other)
                printf("fast: unseen %s%s\n", g_unseen_on ? "on" : "off", !unseen_other ? ""
                       : ", not as recorded: the checkpoints compare sound RAM alone");
            /* the work of the step that is not drawn (natives/hidden.h), left out by the compiled code only: the same
             * with SA_HIDDEN=1. A replay in the other state compares sound RAM alone */
            g_hidden_on = replog_trifar_state(getenv("SA_HIDDEN") ? env_on("SA_HIDDEN") : -1, replaying, g_replay_hidden, 0) &&
                          g_recomp_enabled;
            if (g_hidden_on && !g_hid_nmain) {
                g_hidden_on = 0;
                printf("fast: hidden: this runner has no table (source/recomp/hidden_table.inc: tools/make_set.sh)\n");
            }
            const int hidden_other = replog_trifar_no_cpu(g_hidden_on, replaying, g_replay_hidden);
            if (hidden_other) g_replay_without = 2;
            if (g_hidden_on || hidden_other)
                printf("fast: hidden %s%s\n", g_hidden_on ? "on" : "off", !hidden_other ? ""
                       : ", not as recorded: the checkpoints compare sound RAM alone");
            /* the placed objects that are far away (natives/objfar.h): as for the far triangles, with SA_OBJFAR=1 */
            g_objfar_on = replog_trifar_state(getenv("SA_OBJFAR") ? env_on("SA_OBJFAR") : -1, replaying, g_replay_objfar, 0) &&
                          g_recomp_enabled;
            const int objfar_other = replog_trifar_no_cpu(g_objfar_on, replaying, g_replay_objfar);
            if (objfar_other && !g_replay_without) g_replay_without = 1;
            if (g_objfar_on || objfar_other)
                printf("fast: objfar %s%s\n", g_objfar_on ? "on" : "off", !objfar_other ? ""
                       : ", not as recorded: the checkpoints compare main and sound RAM, not the CPU's hash");
            /* Tails drawn once (natives/tailsonce.h): the same with SA_TAILS_ONCE=1 */
            g_tails_once = replog_trifar_state(getenv("SA_TAILS_ONCE") ? env_on("SA_TAILS_ONCE") : -1, replaying, g_replay_tails_once, 0) &&
                           g_recomp_enabled;
            const int tails_other = replog_trifar_no_cpu(g_tails_once, replaying, g_replay_tails_once);
            if (tails_other) g_replay_without = 2;
            if (g_tails_once || tails_other)
                printf("fast: tails once %s%s\n", g_tails_once ? "on" : "off", !tails_other ? ""
                       : ", not as recorded: the checkpoints compare sound RAM alone");
            /* the sheets of water (natives/water.h): SA_WATER=parts, 31 all as in the apps; the records' order and dead stack
             * words are not the recording's when it had others on: sound RAM alone */
            g_water = replog_water_state(getenv("SA_WATER") ? atoi(getenv("SA_WATER")) & WA_ALL : -1, replaying, g_replay_water, 0);
            if (!g_recomp_enabled) g_water = 0;
            const int water_other = replaying && g_water != (g_replay_water > 0 ? g_replay_water : 0);
            if (water_other) g_replay_without = 2;
            if (g_water || water_other)
                printf("fast: water %d%s\n", g_water, !water_other ? ""
                       : ", not as recorded: the checkpoints compare sound RAM alone");
            if (env_on("SA_FAST_OVL_OFF")) { /* diagnosis: without the Chao garden's two listed card waits */
                g_fast_ovl_off = 1;
                printf("fast: SA_FAST_OVL_OFF=1: the Chao garden's listed card waits are off (diagnosis)\n");
            }
            g_fast_yields_all = env_on("SA_FAST_YIELDS"); /* diagnosis: a log line for every yield (fast.h) */
            if (env_on("SA_FAST_SNDPHASE")) g_io_read_hook = snd_phase_hook;
            { extern int g_fast_hq; if (getenv("SA_FAST_HQ")) g_fast_hq = env_on("SA_FAST_HQ"); } /* diagnosis: no raise queue */
            if (getenv("SA_FAST_SAMPLE")) { /* diagnosis: SA_FAST_SAMPLE=a-b, PC samples every 10,000 instructions in those fields */
                extern u64 g_fast_sample_lo, g_fast_sample_hi;
                unsigned long long a = 0, b = 0;
                sscanf(getenv("SA_FAST_SAMPLE"), "%llu-%llu", &a, &b);
                g_fast_sample_lo = a;
                g_fast_sample_hi = b;
            }
            g_fast_watchdog_ms = getenv("SA_FAST_WATCHDOG_MS") ? (u32)strtoul(getenv("SA_FAST_WATCHDOG_MS"), NULL, 10) : 2000u;
            g_fast_clock_ms = host_ms;
            if (!fast_init()) return 1;
            if (fe) {
                if (!g_stephash_on) { fprintf(stderr, "SA_FAST_FROM_E needs SA_STEPHASH (its E points)\n"); return 1; }
                g_fast_from_e = strtoull(fe, NULL, 10);
                g_fast_ext_prev = g_stephash_ext;
                g_stephash_ext = fast_from_e_hook;
                printf("fast: fast mode from E point %llu\n", (unsigned long long)g_fast_from_e);
            } else if (ff) {
                fast_from = atoi(ff);
                printf("fast: fast mode from field %d\n", fast_from);
            } else fast_start();
            if (getenv("SA_FAST_EPOINTS") ? env_on("SA_FAST_EPOINTS") : HOST_FAST_EPOINTS) {
                g_fast_step_hook = step_wait_hook;
                fast_epoints_on();
            }
            /* SA_AUDIO_CLOCK=real: the real-time sound clock, simulated (rtsim.c); such a log is not replayable */
            if (getenv("SA_REPLAY") && getenv("SA_AUDIO_CLOCK") && !strcmp(getenv("SA_AUDIO_CLOCK"), "real") && !getenv("SA_STEPLOCK"))
                printf("rtsim: a replay with the real-time sound clock: its checkpoints cannot match (SA_STEPLOCK locks the input"
                       " per step)\n");
            int rtsim = rtsim_init();
            if (g_flog) fprintf(g_flog, "engine: fast %d %s fast%s\n", FAST_ENGINE_ABI, HOST_FAST_TABLES, rtsim ? " sound=real" : "");
            /* the proven waits' state in force (fast_init may have turned them off), as the 3DS log has it: a replay of
             * this log runs in it (unsafe, the negative control, is logged as on: its runs are not to be replayed) */
            if (g_flog) fprintf(g_flog, "fast: proven waits %s\n", g_fast_proven ? "on" : "off");
            if (g_flog) fprintf(g_flog, "fast: trifar %s\n", g_trifar_on ? "on" : "off");
            if (g_flog) fprintf(g_flog, "fast: unseen %s\n", g_unseen_on ? "on" : "off");
            if (g_flog) fprintf(g_flog, "fast: hidden %s\n", g_hidden_on ? "on" : "off");
            if (g_flog) fprintf(g_flog, "fast: objfar %s\n", g_objfar_on ? "on" : "off");
            if (g_flog) fprintf(g_flog, "fast: tails once %s\n", g_tails_once ? "on" : "off");
            if (g_flog) fprintf(g_flog, "fast: water %d\n", g_water);
            if (rtsim && g_flog) fprintf(g_flog, "sys: audio_clock real: this session is not exactly replayable\n");
            if (g_fast_aica_line) printf("fast: SA_FAST_AICA=line: the sound side also runs by the CPU's instructions\n");
        }
    }
    /* The lag step (core/fast/lagstep.h), fast mode from the first field only: SA_LAGSTEP=0|1|2|3|4; a replay runs in
     * its session's mode (its "lag: mode" line; none: 0), SA_LAGSTEP wins over it. Modes 2 and 3 take a replay's want
     * lines, else SA_LAGSTEP_WANT="F:1;F:0;...", else (SA_LAGSTEP_SIM=p) the policy on simulated work: a field's SH-4
     * instructions over 940,000 take 100/p of a field (deterministic: a late picture without a slow PC). Mode 4 takes the
     * replay's lines, else SA_LAGSTEP_PATTERN, else SA_LAGSTEP_SIM (its account, fed with that work on a simulated
     * limiter).
     * SA_LAG_TRACE=1: a line per gameplay field (frame total, C, and the sound side's counts so far: key-ons, bulk DMAs
     * taken whole and not), also in mode 0, and a line where the game's cadence (P, N), mode, place, level state, cutscene
     * or demonstration changes. A replay refuses a recording made with another step than this runner's. */
    int lag_sim = 0, lag_from = 0, lag_from_mode = 0;
    LagPolicy lag_pol;
    LagClock lag_clk;
    LagSim lag_clock_sim = {0, 0};
    lagstep_clock_init(&lag_clk);
    {
        int m = getenv("SA_REPLAY") && g_replay_lag >= 0 ? g_replay_lag : 0;
        if (getenv("SA_LAGSTEP")) {
            int v = atoi(getenv("SA_LAGSTEP"));
            if (getenv("SA_REPLAY") && v != m)
                printf("replay: recorded with lag mode %d, SA_LAGSTEP=%d overrides\n", m, v);
            m = v;
        }
        if (getenv("SA_REPLAY") && m > 0 && g_replay_lag > 0 && g_replay_lag_eff > 0 && g_replay_lag_step != LAG_STEP) {
            fprintf(stderr, "replay: recorded with lag step %d (mode %d); this runner runs step %d: the lag pictures'"
                    " game state differs (refused)\n", g_replay_lag_step, g_replay_lag, LAG_STEP);
            return 1;
        }
        lagstep_set_log(host_lag_log);
        /* SA_LAGSTEP_FROM=F (not in a replay): armed before field F instead of at the start, as the play app arms
         * it when the player turns "Keep game speed" On (the gate lag-replay records so; its replay arms at 0) */
        if (m && getenv("SA_LAGSTEP_FROM") && !getenv("SA_REPLAY")) {
            lag_from = atoi(getenv("SA_LAGSTEP_FROM"));
            lag_from_mode = m;
            m = 0;
        }
        if (m) lagstep_init(m);
        if (getenv("SA_LAGSTEP_WANT")) lag_script_parse(getenv("SA_LAGSTEP_WANT"));
        if (getenv("SA_LAGSTEP_SIM")) lag_sim = atoi(getenv("SA_LAGSTEP_SIM"));
        lag_pattern_parse(getenv("SA_LAGSTEP_PATTERN"));
        lagstep_policy_init(&lag_pol, lagstep_mode());
    }
    u64 lag_ins0 = g_cpu.cycles;
    int lag_trace = env_on("SA_LAG_TRACE");
    /* SA_WARP_SCRIPT / SA_WARP (the warp machine), SA_REPLAY (pokes, arrivals, hash lines), SA_WARP_SHADOW */
    int datarun = datarun_open(getenv("SA_REPLAY"), g_flog);
    if (warpbot && !warpbot_init()) warpbot = 0;
    const int chaos7 = !getenv("SA_REPLAY") && chaos7bot_init();
    /* SA_SCENELOG=path: the run's scene map, every frame classified as movie, cutscene, gameplay,
     * menu, loading or saving from the game's state (scenelog.c); SA_SCENELOG_RAW=path also logs
     * every change of the variables the rules read. Reads RAM only. */
    if (getenv("SA_SCENELOG")) scenelog_open(getenv("SA_SCENELOG"), getenv("SA_SCENELOG_RAW"));
    /* SA_KEYMIX=1 (keymix_host.c): the switch mixer, the hardware test's keymix=1. Its render hook goes over every other,
     * and these two change the hook during the run */
    if (env_on("SA_KEYMIX") && (render_sparse || bot_shots)) {
        fprintf(stderr, "SA_KEYMIX does not go with SA_RENDER_SPARSE or SA_BOT_SHOTS\n");
        return 1;
    }
    const int mixer = keymix_host_start(), mixing = mixer ? keymix_counts() : 0;
    if (mixer && g_flog) { /* as the 3DS log has them: load_replay has to know of a recording made so */
        char line[1024];
        for (int i = 0; i < KEYMIX_LINES; i++)
            if (keymix_say(i, line, sizeof line)) fprintf(g_flog, "%s\n", line);
    }
    const int mixed = mixing > g_replay_mixed ? mixing : g_replay_mixed;
    if (mixed > g_replay_without && getenv("SA_REPLAY")) {
        g_replay_without = mixed;
        printf("keymix: %sthe checkpoints compare %s\n", mixing ? "" : "this session was recorded with switches mixed: ",
               mixed > 1 ? "sound RAM alone" : "main and sound RAM, not the CPU's hash");
    }
    if (getenv("SA_FRONTLOG") && (g_front_file = fopen(getenv("SA_FRONTLOG"), "w")) != NULL) {
        g_front_log.on = 1;
        g_front_log.hook = front_hook;
    }
    /* SA_L2_CHECK=1: every hit of the front cache's second level is looked up again in full and compared
     * (core recomp.c l2_check; the summary's "second level" line, check_bad must be 0) */
    if (env_on("SA_L2_CHECK")) g_front_log.check = 1;
    if (getenv("SA_BLKPROF")) bp_open(getenv("SA_BLKPROF_SCENES"));
    /* The bottom screen's stage progress tracker (hud_split.c, core/game/bottom_info.c) once per frame,
     * as the 3DS's present does: with SA_HUD_SPLIT (its bottom images) or SA_PROGRESS_LOG. Reads RAM only. */
    void hud_split_frame(u32 frame);
    int bottom_track = getenv("SA_HUD_SPLIT") || getenv("SA_PROGRESS_LOG");
    u64 fl_t0 = qpc(), fl_prev = fl_t0, fl_i = g_cpu.cycles, fl_r = g_recomp_stats.insns;
    u64 fl_work = 0; /* the fields' work, as frames.csv has it: wall minus excl (the logging after the field) */
    u32 fl_sec = gd_sectors_read(), fl_ok = 0, fl_bad = 0, fl_first_bad = 0;
    extern u64 g_native_insns;
    u64 fl_n = g_native_insns;
    int press_start = env_on("SA_PRESS_START"), press_start40 = env_on("SA_PRESS_START40");
    int fps60_trace = getenv("SA_FPS60_TRACE") ? atoi(getenv("SA_FPS60_TRACE")) : 0;
    /* SA_FPS60_SITES=F: after field F, one line per effect-fix site of the 60 fps option (its code hash as RAM
     * holds it: patched, original or other code; a mod or another version shows here) */
    int fps60_sites_at = getenv("SA_FPS60_SITES") ? atoi(getenv("SA_FPS60_SITES")) : 0;
    FILE *ta_log = getenv("SA_TALOG") ? fopen(getenv("SA_TALOG"), "w") : NULL;

    clock_t t0 = clock();
    int pad_hit = 0; /* mem_pad_check reported */
    for (int f = 0; f < frames; f++) {
        DcInput in = {0};
        if (g_replay_n) { /* inputs hold until the next recorded change */
            static u32 ri;
            static DcInput cur;
            while (ri < g_replay_n && g_replay[ri].frame <= (u32)f) cur = g_replay[ri++].in;
            in = cur;
        }
        /* Tap START now and then so menus advance during unattended runs. */
        if (press_start && (f % 120) >= 100 && (f % 120) < 106) in.buttons |= DC_BTN_START;
        /* SA_PRESS_START40: the 3DS auto-START pattern (every 40 frames until 2500) */
        if (press_start40 && f < 2500 && (f % 40) >= 30 && (f % 40) < 36) in.buttons |= DC_BTN_START;
        if (getenv("SA_HOLD") && f >= 250) in.buttons |= (u16)strtol(getenv("SA_HOLD"), NULL, 0);
        if (warpbot) warpbot_input(f, &in);
        if (chaos7) chaos7bot_input(f, &in);
        if (fps60_mode() == FPS60_ADAPTIVE) { /* the wishes for field f, before it runs */
            if (getenv("SA_REPLAY")) datarun_fps60_input((u32)f);
            for (; g_fwant_i < g_fwant_n && g_fwant[g_fwant_i].frame <= (u32)f; g_fwant_i++)
                fps60_want((u32)f, g_fwant[g_fwant_i].draw60);
        }
        if (lag_from_mode && f >= lag_from) { /* SA_LAGSTEP_FROM: armed now */
            lagstep_init(lag_from_mode);
            lagstep_policy_init(&lag_pol, lagstep_mode());
            lag_from_mode = 0;
        }
        if (lagstep_mode() >= LAG_SELECTIVE) { /* the lag step's wishes for field f, before it runs */
            if (getenv("SA_REPLAY")) datarun_lag_input((u32)f);
            else if (lagstep_mode() == LAG_CLOCK) {
                if (g_lpat && (u32)f < g_lpat_end) lagstep_want((u32)f, g_lpat[lagstep_stats()->pictures % g_lpat_n] == '1');
                else if (lag_sim > 0) lagstep_want((u32)f, lag_clk.want);
            }
            else if (g_lwant_n)
                for (; g_lwant_i < g_lwant_n && g_lwant[g_lwant_i].frame <= (u32)f; g_lwant_i++)
                    lagstep_want((u32)f, g_lwant[g_lwant_i].on);
            else if (lag_sim > 0 && lag_pol.want != lagstep_wanted()) {
                printf("lagpol: frame %d %s pred2 %.2f pred3 %.2f ratio %.3f budgets %.2f %.2f min %u ups %u downs %u"
                       " flips %u clears %u\n", f, lag_pol.why, lag_pol.pred2, lag_pol.pred3, lag_pol.ratio, lag_pol.b2,
                       lag_pol.b3, lag_pol.min, lag_pol.ups, lag_pol.downs, lag_pol.flips, lag_pol.clears);
                lagstep_want((u32)f, lag_pol.want);
            }
        }
        if (datarun && datarun_input(f, &in)) { /* the script's "end": the session ends at this boundary */
            frames = f;
            break;
        }
        if (render_sparse && dump_every > 0)
            set_render_hook(f + 5 >= dump_from && ((f + 1) % dump_every == 0 || (f + 1) % dump_every > dump_every - 4)
                                    ? pvr_soft_render : NULL);
        if (bot_shots) set_render_hook(warpbot_render_soon() ? pvr_soft_render : NULL); /* SA_BOT_SHOTS */
        if (g_stephash_on) { /* SA_STEPLOCK (research, stephash.h): the reference step's input instead */
            int off;
            DcInput li;
            int lm = stephash_steplock_mode(&off, &li);
            if (lm == STEPLOCK_PAD) in = li;
            else if (lm == STEPLOCK_GAP) field_input_at(f + off, press_start, press_start40, &in);
            static int dbg_a = -2, dbg_b;
            if (dbg_a == -2) { dbg_a = -1; if (getenv("SA_LOCKDBG")) sscanf(getenv("SA_LOCKDBG"), "%d-%d", &dbg_a, &dbg_b); }
            if (f >= dbg_a && f <= dbg_b)
                printf("lockdbg: field %d E %llu mode %d off %d btn %04X jx %d\n", f, (unsigned long long)stephash_points(), lm, off,
                       in.buttons, in.joyy);
        }
        dc_set_input(&in);
        if (g_flog) { /* every controller change, as the 3DS session log has them */
            static DcInput fl_last;
            if (f == 0 || memcmp(&in, &fl_last, sizeof in) != 0)
                fprintf(g_flog, "input: frame %d btn %04X lt %u rt %u jx %d jy %d\n", f, in.buttons, in.ltrig, in.rtrig,
                        in.joyx, in.joyy);
            fl_last = in;
        }
        g_frame_now = (u64)f;
        if (f == fast_from) fast_start(); /* SA_FAST_FROM=f: fast mode from this field on */
        u64 fe0 = g_fcsv ? qpc() : 0;
        recomp_probe_field(); /* SA_LOOKUP_PROBE (recomp.c): lookups nobody asked for; off without it */
        dc_run_frame();
#if MOVIE_NATIVE_ON
        movie_native_field_end();
        if (g_movie_native != MN_DEFERRED) movie_native_fence_all(); /* hashes and dumps see finished pictures */
#endif
        u64 fe1 = g_fcsv ? qpc() : 0;
        movielog_field((u32)(f + 1)); /* SA_MOVIELOG */
        CS(cs_field((u32)(f + 1)));
        rtsim_field_end((u32)(f + 1));
        if (lagstep_mode() || lag_trace) {
            u64 ins = g_cpu.cycles - lag_ins0;
            lag_ins0 = g_cpu.cycles;
            if (lag_sim > 0 && lagstep_mode() == LAG_CLOCK && !getenv("SA_REPLAY")) {
                const s64 fus = (s64)((u64)dc_stats()->field_cycles * 1000000u / DC_CPU_HZ);
                const s64 spent = lag_sim_field(&lag_clock_sim, (s64)((double)ins / 940000.0 * (double)fus * 100.0 / lag_sim), fus);
                lagstep_clock_field(&lag_clk, lagstep_play(), spent, fus, lagstep_stats()->pictures, lagstep_stats()->steps,
                                    fps60_scene());
            } else if (lag_sim > 0 && lagstep_mode() >= LAG_SELECTIVE && !getenv("SA_REPLAY") && !g_lwant_n) {
                double fms = 1000.0 * (double)dc_stats()->field_cycles / DC_CPU_HZ;
                lagstep_policy_field(&lag_pol, lagstep_cadence(), dc_stats()->renders != 0,
                                     (double)ins / 940000.0 * fms * 100.0 / (double)lag_sim, fms,
                                     lagstep_stats()->steps, fps60_scene());
            }
            if (lag_trace && lagstep_gameplay()) /* also in mode 0 (the A/B's base) */
                printf("lagtrace: frame %d ins %llu renders %u total %u C %d i %u steps %u fired %u missed %u"
                       " natural %u keyons %u bulk %u fall %u pictures %u want %d\n", f + 1,
                       (unsigned long long)ins, dc_stats()->renders, sa_rd32(0x8C752B28u), (int)sa_rd32(LAG_C_ADDR),
                       sa_rd32(LAG_I_ADDR), lagstep_stats()->steps, lagstep_stats()->fired, lagstep_stats()->missed,
                       lagstep_stats()->natural, aica_stats()->key_ons, g_aica_bulk_n, g_aica_bulk_fall,
                       lagstep_stats()->pictures, lagstep_wanted());
            if (lag_trace) {
                static u32 c_last[9];
                const u32 c_now[9] = {sa_rd32(LAG_P_ADDR), sa_rd32(LAG_N_ADDR), sa_rd32(SA_V_GAMEMODE), sa_rd16(SA_V_LEVEL),
                                      sa_rd16(SA_V_ACT), sa_rd16(SA_V_LSTATE), sa_rd32(SA_V_EVENT), sa_rd16(SA_V_CHAR),
                                      sa_rd32(SA_V_DEMO)};
                if (memcmp(c_last, c_now, sizeof c_now)) {
                    memcpy(c_last, c_now, sizeof c_now);
                    printf("cadence: frame %d P %u N %u mode %X lv %u act %u ls %X ev %d ch %u play %d demo %u\n", f + 1, c_now[0],
                           c_now[1], c_now[2], c_now[3], c_now[4], c_now[5], (int)c_now[6], c_now[7], lagstep_play(), c_now[8]);
                }
            }
        }
        stepx_field((u32)(f + 1));
        if (!pad_hit) { /* a guest store past the end of RAM (core mem.h): the 3DS's guard check stops there */
            int k = mem_pad_check();
            if (k >= 0) {
                pad_hit = 1;
                printf("mem: frame %d: a guest store reached the pad after RAM (byte %d); the 3DS would end its run"
                       " (end reason guard)\n", f + 1, k);
            }
        }
        { /* the game's CPU lost in empty memory this field (core sh4.h cpu_lost_field): the play app's stop, the
           * hardware test's log line. SA_LOST_STOP=1 stops here as the play app does; SA_POKE16=F:ADDR=V,... (test
           * only) writes u16 V into main RAM at boundary F (after field F-1), e.g. to plant the console's crawl */
            static const char *pk = (const char *)1;
            if (pk == (const char *)1) pk = getenv("SA_POKE16");
            for (const char *p = pk; p && *p;) {
                int pf = 0, used = 0;
                unsigned pa = 0, pv = 0;
                if (sscanf(p, "%d:%x=%x%n", &pf, &pa, &pv, &used) != 3) {
                    fprintf(stderr, "SA_POKE16: %s\n", p);
                    exit(1);
                }
                if (pf == f + 1) {
                    u16 v = (u16)pv;
                    memcpy(g_ram + (pa & (RAM_SIZE - 1) & ~1u), &v, 2);
                    printf("poke16: frame %d %08X = %04X (test)\n", f + 1, pa, (unsigned)v);
                }
                p += used;
                while (*p == ',' || *p == ' ') p++;
            }
            if (hle_left()) { /* as the 3DS app does (hle.h) */
                printf("exit: frame %d: the game left for the console's menu\n", f + 1);
                frames = f + 1;
                break;
            }
            u32 nl = cpu_lost_field();
            if (nl) {
                printf("cpu: frame %d: lost: %u illegal instructions outside main RAM in this field"
                       " (pc %08X pr %08X)%s\n",
                       f + 1, nl, g_cpu.pc, g_cpu.pr, getenv("SA_LOST_STOP") ? "; stopped (SA_LOST_STOP)" : "");
                if (getenv("SA_LOST_STOP")) {
                    frames = f + 1;
                    break;
                }
            }
        }
        if (vram_log && (f + 1) % vram_every == 0) { /* SA_VRAMLOG=path[,every]: FNV-1a of all of VRAM */
            u32 h = 2166136261u;
            const u32 *w = (const u32 *)g_vram;
            for (u32 i = 0; i < VRAM_SIZE / 4; i++) h = (h ^ w[i]) * 16777619u;
            fprintf(vram_log, "vram %d %08X\n", f, h);
        }
        if (is_log) {
            fprintf(is_log, "%d %llu %llu %llu %llu %llu\n", f, (unsigned long long)(g_cpu.cycles - is_prev_i),
                    (unsigned long long)(g_is_stats.skipped - is_prev.skipped),
                    (unsigned long long)(g_is_stats.verify_insns - is_prev.verify_insns),
                    (unsigned long long)(g_is_stats.mat_insns - is_prev.mat_insns),
                    (unsigned long long)(g_is_stats.idle_run - is_prev.idle_run));
            is_prev = g_is_stats;
            is_prev_i = g_cpu.cycles;
        }
        wav_drain();
        if (ta_log) { /* SA_TALOG=path: per field, what went to the TA (a draw missing every other field shows) */
            const DcStats *s = dc_stats();
            fprintf(ta_log, "%d %u %u %u\n", f + 1, s->ta_lists, s->ta_bytes, s->renders);
        }
        if (fps60_trace) { /* SA_FPS60_TRACE=1: every change of the game's cadence, game mode, level or act */
            static u32 lp = 0xFFFFFFFFu, ln, lm, llv, lact;
            u32 P = sa_rd32(FPS60_P_ADDR), N = sa_rd32(FPS60_N_ADDR), M = sa_rd32(SA_V_GAMEMODE),
                LV = sa_rd16(SA_V_LEVEL), ACT = sa_rd16(SA_V_ACT);
            if (fps60_trace == 2) /* SA_FPS60_TRACE=2: every field, with the game's step total (0x8C752B28) */
                printf("fps60steps: frame %d total %u P %u N %u C %d i %u cad %d\n", f + 1, sa_rd32(0x8C752B28u), P, N,
                       (int)sa_rd32(FPS60_C_ADDR), sa_rd32(FPS60_I_ADDR), fps60_cadence());
            if (P != lp || N != ln || M != lm || LV != llv || ACT != lact)
                printf("fps60trace: frame %d P %u N %u C %d i %u mode %X lv %u act %u ev %d cad %d\n", f + 1, P, N,
                       (int)sa_rd32(FPS60_C_ADDR), sa_rd32(FPS60_I_ADDR), M, LV, ACT, (int)sa_rd32(SA_V_EVENT),
                       fps60_cadence());
            lp = P; ln = N; lm = M; llv = LV; lact = ACT;
        }
        if (fps60_sites_at && f + 1 == fps60_sites_at) fps60_sites_dump();
        host_vmu_frame((u32)(f + 1));
        scenelog_frame((u32)(f + 1));
        soundlog_field((u32)(f + 1));
        keymix_host_field((u32)(f + 1)); /* SA_KEYMIX_LOG */
        if (g_dn_on) dn_field((u32)(f + 1), dc_stats()->renders);
        if (g_front_file) front_field((u32)(f + 1));
        if (bottom_track) hud_split_frame((u32)(f + 1));
        int hashed = 0;
        u32 nrh = 0;
        const RepHash *rh = datarun ? datarun_hashes((u32)(f + 1), &nrh) : NULL;
        for (u32 k = 0; k < nrh; k++) { /* compare with the recorded session at every listed frame */
            u32 h[3];
            dc_state_hash(&h[0], &h[1], &h[2]);
            int ok = replog_hash_ok(&rh[k], h[0], h[1], h[2], g_replay_without);
            printf("replay check frame %u: %s\n", (unsigned)(f + 1), ok ? "match" : "MISMATCH");
            if (!ok) {
                printf("  recorded %08X %08X %08X, replay %08X %08X %08X (differ:%s%s%s)\n", rh[k].h[0], rh[k].h[1],
                       rh[k].h[2], h[0], h[1], h[2], h[0] != rh[k].h[0] ? " cpu" : "", h[1] != rh[k].h[1] ? " ram" : "",
                       h[2] != rh[k].h[2] ? " aram" : "");
                if (!fl_first_bad) fl_first_bad = (u32)(f + 1);
            }
            if (g_flog && !hashed) {
                fprintf(g_flog, "hash: frame %u %08X %08X %08X\n", (unsigned)(f + 1), h[0], h[1], h[2]);
                fprintf(g_flog, "check: frame %u replay %s\n", (unsigned)(f + 1), ok ? "match" : "MISMATCH");
            }
            if (ok) fl_ok++; else fl_bad++;
            hashed = 1;
        }
        /* every 3000 fields, and at the boundary after a warp's arrival (warprun.c) */
        if (g_flog && !hashed && ((f + 1) % 3000 == 0 || (datarun && datarun_hash_due((u32)(f + 1))))) {
            u32 h[3];
            dc_state_hash(&h[0], &h[1], &h[2]);
            fprintf(g_flog, "hash: frame %u %08X %08X %08X\n", (unsigned)(f + 1), h[0], h[1], h[2]);
            hashed = 1;
        }
        if (datarun) {
            if (hashed) datarun_hashed((u32)(f + 1));
            datarun_boundary((u32)(f + 1)); /* the warp machine's writes, or the logged pokes of this boundary */
        }
        if (g_fcsv) {
            u64 now = qpc();
            u32 sec = gd_sectors_read();
            fprintf(g_fcsv, "%d,%llu,%llu,%llu,0,0,0,0,0,0,0,0,0,0,0,%llu,0,%llu,%llu,%llu,%08X,%08X,0,0,0,%u,%08X,0,0,0,0\n",
                    f + 1, (unsigned long long)(now - fl_t0), (unsigned long long)(now - fl_prev),
                    (unsigned long long)(fe1 - fe0), (unsigned long long)(now - fe1),
                    (unsigned long long)(g_cpu.cycles - fl_i), (unsigned long long)(g_recomp_stats.insns - fl_r),
                    (unsigned long long)(g_native_insns - fl_n), dc_cpu_hash(), g_cpu.pc, sec - fl_sec,
                    (unsigned)(dc_stats()->renders ? 1u : 0u) | (g_replay_n ? 1u << 8 : 0u) | ((dc_stats()->renders & 0xFFu) << 16) |
                        (fps60_cadence() == 2 ? 1u << 26 : 0u)); /* bit 26: the 60 fps option's cadence (fps60.h) */
            fl_work += (now - fl_prev) - (now - fe1); /* the row's wall minus its excl */
            fl_prev = now;
            fl_i = g_cpu.cycles;
            fl_r = g_recomp_stats.insns;
            fl_n = g_native_insns;
            fl_sec = sec;
            if ((f + 1) % 250 == 0 && g_flog)
                fprintf(g_flog, "bench: frame %d at %.1f s work %.1f s emu %.1f s\n", f + 1,
                        (double)(now - fl_t0) / (double)g_qpc_hz, (double)fl_work / (double)g_qpc_hz,
                        (double)dc_stats()->emu_cycles / DC_CPU_HZ);
        }
        if (statelog) {
            if (f == 0) {
                FILE *rf = fopen("build/host/ram_f0.bin", "wb");
                if (rf) { fwrite(g_ram, 1, 16u << 20, rf); fclose(rf); }
            }
            /* ta/ex: the TA stream and the state the first three hashes do not cover (dc_hw.h) */
            hid_mask(1); /* SA_HIDDEN_MASK=1 */
            unseen_mask(1); /* SA_UNSEEN_MASK=1 */
            if (line_new) {
                DcLineHash l;
                dc_line_hash(&l);
                printf("state %d %08X %08X %08X pc %08X ta %08X ex %08X\n", f, l.cpu, l.ram, l.aram, g_cpu.pc, l.ta, l.ex);
            }
            if (line_old) {
                u32 hc, hr, ha, ht, hx;
                dc_state_hash(&hc, &hr, &ha);
                dc_extra_hash(&ht, &hx);
                printf("%sstate %d %08X %08X %08X pc %08X ta %08X ex %08X\n", line_new ? "old" : "", f, hc, hr, ha, g_cpu.pc, ht, hx);
            }
            unseen_mask(0);
            hid_mask(0);
            if (statelog_regs) { /* the CPU's registers without its instruction count (the A/B of a speed change) */
                u32 w[72] = {0};
                memcpy(w, g_cpu.r, 16 * 4);
                memcpy(w + 16, g_cpu.r_bank, 8 * 4);
                w[24] = g_cpu.gbr; w[25] = g_cpu.vbr; w[26] = g_cpu.ssr; w[27] = g_cpu.spc; w[28] = g_cpu.sgr;
                w[29] = g_cpu.dbr; w[30] = g_cpu.mach; w[31] = g_cpu.macl; w[32] = g_cpu.sr; w[33] = g_cpu.pr;
                w[34] = g_cpu.pc; w[35] = g_cpu.fpscr; w[36] = g_cpu.fpul;
                memcpy(w + 37, g_cpu.fr, 16 * 4);
                memcpy(w + 53, g_cpu.xf, 16 * 4);
                if (hid_masking()) memset(w + 36, 0, 13 * 4); /* FPUL and fr0-fr11: no row sets them */
                if (unseen_mask_walk()) { memset(w + 16, 0, 8 * 4); w[26] &= ~1u; w[27] = 0; }
                printf("regs %d %08X\n", f, state_hash(w, 72));
            }
        }
        if (getenv("SA_RAM_DUMP") && f + 1 == atoi(getenv("SA_RAM_DUMP"))) {
            extern u8 *g_ram;
            FILE *rf = fopen("build/host/ram.bin", "wb");
            if (rf) { fwrite(g_ram, 1, 16u << 20, rf); fclose(rf); }
            extern u8 *g_aram; aica_sync(); rf = fopen("build/host/aram.bin", "wb");
            if (rf) { fwrite(g_aram, 1, 2u << 20, rf); fclose(rf); }
        }
        if (getenv("SA_RAM_DUMPS")) { /* "a,b,...": main RAM after frame a, b, ... as build/host/ram_NNNNN.bin */
            for (const char *p = getenv("SA_RAM_DUMPS"); *p;) {
                char *e;
                long x = strtol(p, &e, 10);
                if (e == p) break;
                if (x == f + 1) {
                    char name[64];
                    snprintf(name, sizeof(name), "build/host/ram_%05ld.bin", x);
                    FILE *rf = fopen(name, "wb");
                    if (rf) { fwrite(g_ram, 1, 16u << 20, rf); fclose(rf); }
                }
                p = e;
                while (*p == ',' || *p == ' ') p++;
            }
        }
        if (dump_every > 0 && (f + 1) % dump_every == 0 && f + 1 >= dump_from) { /* SA_DUMP_FROM=F: none before F */
            char name[64];
            snprintf(name, sizeof(name), "build/host/frame_%05d.ppm", f + 1);
            write_ppm(name);
            snprintf(name, sizeof(name), "build/host/rt_%05d.ppm", f + 1);
            pvr_soft_dump(name);
        }
        if (gd_every > 0 && (f + 1) % gd_every == 0) gd_line("last", (u64)(f + 1), &gd_last);
        if (warpbot) {
            int done = warpbot_frame((u32)(f + 1));
            char shot[64], name[96];
            if (bot_shots && warpbot_shot_name(shot, sizeof shot)) {
                snprintf(name, sizeof(name), "build/host/%s.ppm", shot);
                write_ppm(name);
            }
            if (done) { /* the warp bot's last target is done */
                frames = f + 1;
                break;
            }
        }
        if ((f + 1) % 60 == 0) {
            const DcStats *s = dc_stats();
            double secs = (double)(clock() - t0) / CLOCKS_PER_SEC;
            printf("frame %llu: pc=%08X ta_lists=%u ta_bytes=%u gd_sectors=%u maple=%u  (%.1f MIPS host)\n",
                   (unsigned long long)s->frames, s->last_pc, s->ta_lists, s->ta_bytes, s->gd_reads, s->maple_dmas,
                   secs > 0 ? (double)s->instructions / secs / 1e6 : 0.0);
            DcFramebuffer fb = dc_framebuffer();
            printf("  fb: valid=%d %dx%d fmt=%d sof1=%06X stride=%u\n", fb.valid, fb.width, fb.height, fb.format,
                   fb.vram_offset, fb.stride_bytes);
            const AicaStats *as = aica_stats();
            printf("  aica: arm %llu instr, key-ons %u, active %u, sh4 irqs %u, far %u\n",
                   (unsigned long long)as->arm_instructions, as->key_ons, as->active_channels, as->sh4_irqs, g_arm7_far);
            printf("  sh4 idle exits %llu\n", (unsigned long long)g_cpu.idle_exits);
            printf("  sh4 instructions %llu\n", (unsigned long long)s->instructions);
            dump_hot();
        }
    }
    if (interp_prof) {
        extern u32 *g_interp_hist;
        u64 nb = 0, bm = 0;
        for (int i = 0; i < 0x10000; i++) { nb += g_interp_hist[i]; bm += g_interp_hist[0x10000 + i]; }
        printf("interpreted: %llu with no block, %llu where the block did not fit the slice\n",
               (unsigned long long)nb, (unsigned long long)bm);
        for (int r = 0; r < 30; r++) {
            int b = 0;
            for (int i = 0; i < 0x10000; i++) if (g_interp_hist[i] > g_interp_hist[b]) b = i;
            if (!g_interp_hist[b]) break;
            printf("  no block %08X %u\n", 0x8C000000u | ((u32)b << 8), g_interp_hist[b]);
            g_interp_hist[b] = 0;
        }
    }
    if (g_prof) {
        for (int r = 0; r < 30; r++) {
            int b = 0;
            for (int i = 0; i < 0x10000; i++) if (g_bucket[i] > g_bucket[b]) b = i;
            if (!g_bucket[b]) break;
            printf("bucket %08X %u\n", 0x8C000000u | ((u32)b << 8), g_bucket[b]);
            g_bucket[b] = 0;
        }
    }
    if (g_wav) { wav_header(g_wav, g_wav_frames); fclose(g_wav); printf("wrote %u audio frames\n", g_wav_frames); }
    if (g_wav_index) fclose(g_wav_index);
    if (g_prof_clock) {
        extern u64 g_prof_ta;
        printf("timing: sh4 %.2f Gcyc (TA parse %.2f of it), aica %.2f Gcyc\n", g_prof_sh4 / 1e9, g_prof_ta / 1e9,
               g_prof_aica / 1e9);
    }
    if (aica_access) {
        extern u32 *g_aica_acc_hist;
        for (int r = 0; r < 24; r++) {
            u32 b = 0;
            for (u32 i = 0; i < 0x80000u; i++) if (g_aica_acc_hist[i] > g_aica_acc_hist[b]) b = i;
            if (!g_aica_acc_hist[b]) break;
            printf("  aica %s %08X: %.1f per frame\n", (b & 0x40000u) ? "write" : "read ", 0x00700000u + ((b & 0x3FFFFu) << 4),
                   frames > 0 ? (double)g_aica_acc_hist[b] / frames : 0.0);
            g_aica_acc_hist[b] = 0;
        }
    }
    if (g_bs_frames) {
        u32 tab, tvert, tfail, tdrop;
        ta_mem_stats(&tab, &tvert, &tfail, &tdrop);
        (void)tvert; /* part of tab (the host keeps vertex arrays in the heap) */
        printf("batches per frame: %.1f by polygon header, %.1f by render state (%.1f triangles)\n",
               (double)g_bs_poly / g_bs_frames, (double)g_bs_state / g_bs_frames, (double)g_bs_tris / g_bs_frames);
        printf("peaks: %u triangles (frame %u), %u batches, largest texture %ux%u; TA capture %u bytes (%u failed, %u dropped)\n",
               g_bs_max_tris, g_bs_max_tris_frame, g_bs_max_batches, g_bs_max_tex_w, g_bs_max_tex_h, tab, tfail, tdrop);
    }
    if (aica_thread) {
        aica_stop_worker();
        printf("aica worker: %u late SH-4 interrupts, %u syncs (%.1f per frame), %u waited\n", aica_stats()->late_irqs,
               g_aica_syncs, frames > 0 ? (double)g_aica_syncs / frames : 0.0, g_aica_sync_waits);
    }
    gd_line("total", (u64)frames, NULL);
    if (gd_th) {
        gd_async_stop();
        WaitForSingleObject((void *)gd_th, 0xFFFFFFFFu);
        CloseHandle((void *)gd_th);
        gd_async_close();
    }
    if (warpbot) warpbot_close();
    stepx_close();
    if (g_stephash_on) { /* before the interp-dump test below: its hook is chained under these */
        printf("stephash: %llu E points\n", (unsigned long long)stephash_points());
        stephash_close();
    }
    writers_close();
    const long tri_bad = env_on("SA_TRIFAR_SHADOW") ? tri_shadow_report() : 0;
    const long hid_bad = env_on("SA_HIDDEN_SHADOW") ? hid_shadow_report() : 0;
    const long water_bad = water_check_close();
    { char line[320]; if (water_say(line, sizeof line)) printf("%s\n", line); }
    const long pair_bad = pair_check_close();
    const long objfar_bad = objfar_check_close(warpbot_missed());
    const int tails_bad = tails_check_close();
    irqsync_report();
    if (g_fast) fast_report(host_print_line);
    if (g_fast_step_hook) printf("fast: step waits: %llu (SA_FAST_EPOINTS)\n", (unsigned long long)g_step_waits);
    /* (a mixed run ends with a switch on or off, as its pattern falls: what was counted says that the rule ran) */
    if (g_trifar_on || g_trifar_run || g_trifar_skipped)
        printf("fast: trifar: %u candidate triangles run, %u stepped over\n", g_trifar_run, g_trifar_skipped);
    if (g_unseen_on || g_unseen_left) printf("fast: unseen: %u models left at once\n", g_unseen_left);
    if (g_hidden_on || g_hidden_left || g_hidden_ran)
        printf("fast: hidden: %u pieces left out, %u refused by a check, %u inverses left out\n", g_hidden_left, g_hidden_ran,
               g_hidden_inv);
    if (g_objfar_on || g_objfar_left)
        printf("fast: objfar: %u placed objects passed over, %u asked for in full\n", g_objfar_left, g_objfar_seen);
    if (g_tails_once || g_to_left)
        printf("fast: tails once: %u models left out, %u drawn again\n", g_to_left, g_to_drawn);
    printf("cpu: lost fields %u, illegal instructions outside main RAM %u\n", cpu_lost_fields(), g_illegal_out);
    if (lagstep_mode()) {
        const LagStats *ls = lagstep_stats();
        printf("lag: end frame %d mode %d pictures %u steps %u twin %u fired %u missed %u natural %u runs %u"
               " wants %u\n", frames, lagstep_mode(), ls->pictures, ls->steps, ls->twin, ls->fired, ls->missed,
               ls->natural, ls->runs, ls->wants);
    }
#if MOVIE_NATIVE_ON
    movie_native_report();
#endif
    rtsim_report();
    dn_close();
    if (getenv("SA_FAST_SAMPLE")) { void fast_sample_report(void); fast_sample_report(); }
    if (g_io_read_hook == snd_phase_hook) snd_phase_report();
    movielog_close();
    { void rjcheck_close(void); rjcheck_close(); } /* SA_RJ_CHECK's report */
    int trace_lost = g_sh4_block_hook && !trace_write(getenv("SA_TRACE_BLOCKS"));
    if (g_interp_hook == interp_hook) interp_dump(getenv("SA_INTERP_DUMP")); /* not the SA_WATCH hook */
    if (g_blk_prof_hook == bp_hook) bp_write(getenv("SA_BLKPROF"));
    {
        double secs = (double)(clock() - t0) / CLOCKS_PER_SEC;
        const DcStats *ds = dc_stats();
        double emu_s = (double)ds->emu_cycles / DC_CPU_HZ;
        aica_sync();
        printf("emulated: %.3f s in %llu fields (%.3f per emulated s), %.2f M SH-4 instructions and %.1f AICA samples"
               " per emulated s\n", emu_s, (unsigned long long)ds->frames, emu_s > 0 ? (double)ds->frames / emu_s : 0.0,
               emu_s > 0 ? (double)ds->instructions / emu_s / 1e6 : 0.0,
               emu_s > 0 ? (double)aica_stats()->samples / emu_s : 0.0);
        printf("run: %.2f s, recomp blocks %u, %.1f%% of insns, block runs %llu, verifies %llu, rejects %llu\n", secs,
               g_recomp_block_count, 100.0 * (double)g_recomp_stats.insns / (double)dc_stats()->instructions,
               (unsigned long long)g_recomp_stats.runs,
               (unsigned long long)g_recomp_stats.verifies, (unsigned long long)g_recomp_stats.rejects);
        extern u64 g_native_insns;
        printf("native: %llu insns, %.1f%% of insns, %.0f per frame\n", (unsigned long long)g_native_insns,
               100.0 * (double)g_native_insns / (double)dc_stats()->instructions,
               frames > 0 ? (double)g_native_insns / frames : 0.0);
        extern u64 g_shcdiv_insns;
        printf("shc division native: %llu insns, %.1f%% of insns\n", (unsigned long long)g_shcdiv_insns,
               100.0 * (double)g_shcdiv_insns / (double)dc_stats()->instructions);
        /* the process's CPU time (the PC is shared: wall time alone says little about speed) */
        u64 pt[4] = {0, 0, 0, 0}; /* FILETIMEs in 100 ns: creation, exit, kernel, user */
        if (GetProcessTimes(GetCurrentProcess(), &pt[0], &pt[1], &pt[2], &pt[3]))
            printf("cpu: user %.2f s, kernel %.2f s, %.2f M SH-4 instructions per user second\n", (double)pt[3] / 1e7,
                   (double)pt[2] / 1e7, pt[3] ? (double)dc_stats()->instructions / ((double)pt[3] / 1e7) / 1e6 : 0.0);
    }
    { const AicaStats *as = aica_stats(); printf("aica: %.2f active channels per sample, %.1f ARM7 instructions per sample\n", as->samples ? (double)as->channel_samples / (double)as->samples : 0.0, as->samples ? (double)as->arm_instructions / (double)as->samples : 0.0); }
    printf("aica dma: bulk %d: %u transfers in one piece (%llu KB), %u word by word\n", g_aica_bulk, g_aica_bulk_n,
           (unsigned long long)(g_aica_bulk_bytes >> 10), g_aica_bulk_fall);
#ifdef RECOMP_CLINKS_ON
    {   /* call links (recomp.h RECOMP_CLINK): entries, filled now, fills, emptyings, hits seen by SA_CLINK_CHECK>=2 */
        u32 ct, cl, cf, ck, ch;
        recomp_clinks_stats(&ct, &cl, &cf, &ck, &ch);
        printf("clinks: on %d: %u entries, %u filled at the end, %u fills, %u emptyings, %u hits checked\n", g_clinks_on, ct, cl, cf, ck, ch);
        printf("clinks: exits %llu, took the entry %llu (%.1f%%), to the front cache %llu\n",
               (unsigned long long)(g_clink_hits + g_clink_misses), (unsigned long long)g_clink_hits,
               g_clink_hits + g_clink_misses ? 100.0 * (double)g_clink_hits / (double)(g_clink_hits + g_clink_misses) : 0.0,
               (unsigned long long)g_clink_misses);
    }
#endif
#ifdef RECOMP_RLINKS_ON
    recomp_rl_report(); /* return links (recomp.h RECOMP_RPOP): hits and misses per kind */
#endif
    recomp_probe_report();
    printf("code gen: %u (stores into watched code words)\n", g_cpu.code_gen);
    printf("front cache: %llu slow lookups (%.0f per frame), %llu full flushes\n",
           (unsigned long long)g_recomp_stats.lookups, frames > 0 ? (double)g_recomp_stats.lookups / frames : 0.0,
           (unsigned long long)g_recomp_stats.flushes);
    printf("code writes: %llu code-line writes (%llu by DMA)\n", (unsigned long long)g_recomp_stats.cwrites,
           (unsigned long long)g_recomp_stats.cw_dma);
    printf("second level: %llu of the slow lookups answered (%.1f%%)", (unsigned long long)g_recomp_stats.l2hits,
           g_recomp_stats.lookups ? 100.0 * (double)g_recomp_stats.l2hits / (double)g_recomp_stats.lookups : 0.0);
    if (g_front_log.check)
        printf("; check: %llu hits looked up again, %llu differ", (unsigned long long)g_front_log.check_hits,
               (unsigned long long)g_front_log.check_bad);
    printf("\n");
    printf("address groups: %llu grouped accesses took the plain path (a group check that failed: not main RAM, a"
           " 16 MiB mirror end crossed, or a watched code line)\n", (unsigned long long)g_mem_grp_plain);
    if (g_recomp_func_count)
        printf("function tier: %u functions, %llu entries (%.0f per frame), %llu internal branches taken (%.0f per frame), "
               "%llu left, %llu picks, %llu fails\n", g_recomp_func_count, (unsigned long long)g_func_stats.entries,
               frames > 0 ? (double)g_func_stats.entries / frames : 0.0, (unsigned long long)g_func_stats.gotos,
               frames > 0 ? (double)g_func_stats.gotos / frames : 0.0, (unsigned long long)g_func_stats.leaves,
               (unsigned long long)g_func_stats.picks, (unsigned long long)g_func_stats.fails);
    if (g_whole_row_count) {
        char line[200];
        if (whole_say(line, sizeof line)) printf("%s\n", line);
    }
    if (g_front_file) {
        const RecompFrontLog *f = &g_front_log;
        printf("front log: slow lookups that found the slot empty %llu, holding another PC %llu; slots emptied by"
               " code-line writes %llu; fit lookups %llu\n",
               (unsigned long long)f->lk_empty, (unsigned long long)f->lk_conflict, (unsigned long long)f->emptied,
               (unsigned long long)f->fits);
        recomp_front_report(20);
        fclose(g_front_file);
    }
    {
        const IdleSkipStats *is = &g_is_stats;
        printf("idle skip: %llu insns skipped (%.2f%%), %u arrivals, %u verifications (%llu insns), %u certified,"
               " %u entries, %u materialisations (%u irq, %u field end, %u test, %u reset; %llu insns), %u breaks,"
               " idle passes run %llu insns\n",
               (unsigned long long)is->skipped, 100.0 * (double)is->skipped / (double)dc_stats()->instructions,
               is->arrivals, is->verifies, (unsigned long long)is->verify_insns, is->certified, is->entries, is->mats,
               is->mats_irq, is->mats_field, is->mats_test, is->mats_reset, (unsigned long long)is->mat_insns, is->breaks,
               (unsigned long long)is->idle_run);
        printf("idle skip rejects:");
        for (int r = 0; r < IS_REJ_N; r++) if (is->rej[r]) printf(" %s %u", idle_skip_reason(r), is->rej[r]);
        printf("\n");
    }
    if (is_log) fclose(is_log);
    if (vram_log) fclose(vram_log);
    if (ta_log) fclose(ta_log);
    if (g_pvrhash) { fflush(g_pvrhash); fclose(g_pvrhash); g_pvrhash = NULL; } /* SA_PVRHASH */
    if (code_writes) {
        extern u32 *g_code_write_hist;
        for (int r = 0; r < 16; r++) {
            u32 b = 0;
            for (u32 i = 0; i < (RAM_SIZE >> 5); i++) if (g_code_write_hist[i] > g_code_write_hist[b]) b = i;
            if (!g_code_write_hist[b]) break;
            printf("  code-line writes %08X: %u\n", 0x8C000000u + b * 32, g_code_write_hist[b]);
            g_code_write_hist[b] = 0;
        }
    }
    if (arm7_reads) {
        extern u32 *g_arm_read_hist;
        extern u32 g_arm_stat[4];
        extern u32 *g_arm_pc_hist;
        if (getenv("SA_ARM7_PCS")) { /* executed ARM7 word addresses, for tools/recomp/arm7gen.py */
            FILE *pf = fopen(getenv("SA_ARM7_PCS"), "w");
            if (pf) {
                for (int i = 0; i < 0x8000; i++) if (g_arm_pc_hist[i]) fprintf(pf, "%05X %u\n", i * 4, g_arm_pc_hist[i]);
                fclose(pf);
            }
        }
        {
            u64 tot = 0;
            for (int i = 0; i < 0x8000; i++) tot += g_arm_pc_hist[i];
            for (int r = 0; r < 24; r++) {
                int b = 0;
                for (int i = 0; i < 0x8000; i++) if (g_arm_pc_hist[i] > g_arm_pc_hist[b]) b = i;
                if (!g_arm_pc_hist[b]) break;
                printf("  arm7 pc %05X: %5.2f%%\n", b * 4, 100.0 * g_arm_pc_hist[b] / (double)tot);
                g_arm_pc_hist[b] = 0;
            }
        }
        printf("arm7 runs: %u executed, %u deep-idle skips, %u woken by SH-4 writes, %u by FIQ\n",
               g_arm_stat[0], g_arm_stat[1], g_arm_stat[2], g_arm_stat[3]);
        for (int r = 0; r < 12; r++) {
            int b = 0;
            for (int i = 0; i < 0x4000; i++) if (g_arm_read_hist[i] > g_arm_read_hist[b]) b = i;
            if (!g_arm_read_hist[b]) break;
            printf("  arm7 reads reg %04X: %u\n", b * 2, g_arm_read_hist[b]);
            g_arm_read_hist[b] = 0;
        }
    }
    char dsum[256] = "";
    u32 d_first = 0;
    int d_bad = datarun ? datarun_close((u32)frames, &d_first, dsum, sizeof dsum) : 0;
    if (g_flog) {
        double secs = (double)(qpc() - fl_t0) / (double)g_qpc_hz;
        fprintf(g_flog, "end: frame %d t %.3f work %.3f excl 0.000 avgfps %.2f hashes %u/%u bad %u reason done\n", frames,
                secs, secs, secs > 0 ? frames / secs : 0.0, fl_ok, fl_ok + fl_bad, fl_bad);
        fclose(g_flog);
        fclose(g_fcsv);
    }
    host_vmu_exit();
    scenelog_close();
#ifdef SA_CENSUS
    cs_close();
#endif
    if (ppm) write_ppm(ppm);
    /* SA_CPU_END=1: the CPU fields after the last field (comparing two starts, e.g. a cold-booted snapshot's) */
    if (env_on("SA_CPU_END")) {
        printf("cpu end: pc %08X pr %08X sr %08X gbr %08X mach %08X macl %08X fpscr %08X fpul %08X cycles %llu\n", g_cpu.pc,
               g_cpu.pr, g_cpu.sr, g_cpu.gbr, g_cpu.mach, g_cpu.macl, g_cpu.fpscr, g_cpu.fpul, (unsigned long long)g_cpu.cycles);
        for (int i = 0; i < 16; i++) { u32 v; memcpy(&v, &g_cpu.fr[i], 4); printf("cpu end: r%d %08X fr%d %08X\n", i, g_cpu.r[i], i, v); }
    }
    /* Replay verdict: the checkpoints of the recorded session that this run
     * reached. Any mismatch makes the exit code 3 (scripts can test it). */
    if (datarun && getenv("SA_REPLAY")) {
        u32 nh = datarun_hash_lines();
        u32 unreached = nh - fl_ok - fl_bad;
        u32 first = fl_first_bad;
        if (d_first && (!first || d_first < first)) first = d_first;
        if (fl_bad || d_bad)
            printf("replay: FAILED, %u of %u checkpoints match%s, first mismatch at frame %u", fl_ok, fl_ok + fl_bad, dsum,
                   first);
        else
            printf("replay: OK, %u of %u checkpoints match%s", fl_ok, fl_ok + fl_bad, dsum);
        if (unreached) printf(" (%u more after frame %d, not reached)", unreached, frames);
        printf(" [%u hash lines]\n", nh);
        if (g_replog_image_differs && fl_bad) /* replog.c game_compare: the reason, in plain words */
            printf("replay: the checkpoints differ because the start-up image is not the one this recording was made on\n");
        if (fl_bad || d_bad) return 3;
    }
    if (tri_bad) return 5; /* SA_TRIFAR_SHADOW: a candidate stepped over that mattered */
    if (hid_bad) return 5; /* SA_HIDDEN_SHADOW: a piece that leaves something else than its row says */
    if (water_bad) return 9; /* SA_WATER_CHECK: an answer that is not the game's */
    if (pair_bad) return 6; /* SA_PAIRS_FORGE */
    if (objfar_bad) return 8; /* SA_OBJFAR_CHECK: a search that is not the game's, or a session that says nothing */
    if (tails_bad) return 7; /* SA_TAILS_CHECK: a model was left out that is not the one drawn first */
    return trace_lost ? 4 : 0; /* 4: SA_TRACE_BLOCKS could not be written */
}

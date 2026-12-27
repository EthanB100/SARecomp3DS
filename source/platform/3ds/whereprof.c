/* Hardware-test profiling: where the emulation thread spends its time (docs/CONSOLE_TESTING.md "Where the time
 * goes"). A sampler thread wakes about every millisecond, reads the emulation thread's marker (core where.h:
 * Sh4.where, what kind of code runs, plus g_emu_where: the renderer's and the waits' steps), counts it, and
 * once per second the main loop logs the shares ("where:" line). Logging only: the sampler writes nothing
 * the emulation reads, takes no lock and never waits for it.
 *
 * The same sample also counts the fine kind of a native (core where.h WH_F_*: "wherefine:" line,
 * once per second, the kinds that had samples) and the guest PC (Sh4.pc, the entry of the block, native or function
 * that runs: every block exit stores the next block's PC before it jumps) in a histogram of 64-byte buckets of main
 * RAM, dumped as "wpc:" lines every WHP_PC_EVERY seconds (the buckets with at least WHP_PC_MIN samples) while the
 * emulation runs guest or native code: per-function shares of the console time once joined to a function list
 * (tools/reports/whereprof.py --funcs). */
#include "hw.h"
#include "core/recomp.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static volatile u32 g_whp_cnt[WH_N];   /* samples per kind: written by the sampler only */
static volatile u32 g_whp_fine[WH_F_N]; /* samples per fine kind (also counted under their family above) */
/* 64-byte buckets of the 16 MB of main RAM. A PC in any of its mirrors counts in the same bucket (the game's stage
 * overlays run at 0x0C9xxxxx, not at 0x8C9xxxxx); a dump prints the bucket's 0x8C address. */
#define WHP_PC_SHIFT 6
#define WHP_PC_N (1u << (24 - WHP_PC_SHIFT))
#define WHP_PC_EVERY 10                 /* seconds between two dumps */
#define WHP_PC_MIN 3                    /* buckets with fewer samples go into "rest" */
static u16 *g_whp_pc;                   /* saturating counters, written by the sampler only (the dump clears them) */
/* The wpk: line (docs/CONSOLE_TESTING.md "The kind of the sampled code"): after each wpc: dump the main loop asks
 * the generated set's table (recomp.c recomp_span_kind, read-only) what each listed bucket holds now, and writes
 * the buckets whose code runs only as threaded code or has no matching row, the most sampled first. */
#define WPK_SEEN 512                    /* listed buckets remembered per dump (the console's dumps list about 240) */
#define WPK_MAX 30                      /* buckets written per dump (two lines of 15): under 1 KB with the summary */
#define WPK_HASH_FROM 0x900000u         /* buckets at this main-RAM offset and above (the stage overlays, the events'
                                           and the movie's code) also get the FNV-1a of their 64 code bytes */
static u32 g_wpk_b[WPK_SEEN];           /* bucket index and samples of the dump's listed buckets */
static u16 g_wpk_s[WPK_SEEN];
#ifdef SA_STAMPS
/* The same samples by kind of field and by phase of the field (docs/CONSOLE_TESTING.md "Where, by kind of field").
 * A field "with a render" has a STARTRENDER in its stamp record so far, an "empty" one has none (the sampler reads
 * the stamp record the emulation thread fills: g_sfield, a private record; nothing is written to it). The phase is
 * the number of stamp events the field has so far (the pair table's intervals: 1 = before the first stop ...), the
 * last one (WF_SEG - 1) holds everything later, and the time after a field's last event up to the next field's
 * start (the platform's present, audio and record) stays with that field's last phase. */
#define WF_SEG 16
static volatile u32 g_wf_cnt[2][WF_SEG][WH_N];
static u16 *g_wf_pc[2];                 /* the guest PC histogram per kind of field (as g_whp_pc) */
#endif
static const char *const k_fine_name[WH_F_N] = {WH_F_NAMES};
#if HWTEST
/* The where: line's sub-shares (the hardware test; docs/CONSOLE_TESTING.md "More measuring lines (the hardware test)"):
 * the samples by the raw g_emu_where step (the present's parts), the samples inside the strip mark (core EW_TA_STRIP:
 * they count under the kind of the native around it, as before the mark), and the prs samples with no renderer step
 * (main.c's own marker around the present). Written by the sampler only. */
static volatile u32 g_whp_ew[EW_N_ALL];
static volatile u32 g_whp_strip, g_whp_prs_main;
#endif
static volatile u32 g_whp_go;          /* 1 run, 2 stop; 0 not started */
static volatile s32 g_whp_core = -1;
static Thread g_whp_th;
static int g_whp_main_core = -1;

/* The kind a sample counts as. g_emu_where first: the steps the core and the renderer already publish (they nest,
 * and put the previous value back); EW_GUEST says the thread is in code the marker describes. */
static u32 classify(u32 ew, u32 w) {
    switch (ew) {
    case EW_GUEST: return w < WH_N ? w : wh_is_fine(w) ? wh_fine_family(w) : WH_OTH;
    case EW_RENDER: return WH_TA;
    case EW_AICA_SYNC:
    case EW_AICA_QFULL: return WH_SND;
    case EW_GD_WAIT:
    case EW_GD_READ: return WH_GD;
    case EW_C3D_RENDER:
    case EW_C3D_BUILD:
    case EW_C3D_TEX: return WH_TA;      /* the render hook: batches, index buffer, texture decode and upload */
    case EW_C3D_DRAW:                   /* C3D_FrameEnd and the commands: made by a present */
    case EW_C3D_FLIP:
    case EW_C3D_GPU_WAIT:
    case EW_C3D_BOTTOM:
#if HWTEST
    case EW_C3D_FBEGIN:                 /* the hardware test's frame begin and end, inside a present */
    case EW_C3D_FEND:
#endif
    case EW_C3D_PRESENT: return WH_PRS;
    default: return WH_OTH;
    }
}

static void whp_thread(void *arg) {
    (void)arg;
    g_whp_core = svcGetProcessorID();
    while (g_whp_go == 0) svcSleepThread(1000000);
    while (g_whp_go == 1) {
        svcSleepThread(1000000);
        g_core1_beat[C1_SAMPLER]++;
        if (g_hw_paused) continue; /* suspended by HOME or sleep: not a sample of anything */
#if HWTEST
        const u32 ew0 = g_emu_where;
        /* the strip mark is a part of the native that runs it: the kind is the marker's, as without the mark */
        const u32 ew = ew0 == EW_TA_STRIP ? EW_GUEST : ew0;
#else
        const u32 ew = g_emu_where;
#endif
        const u32 w = HW_WH_GET(), pc = *(volatile u32 *)&g_cpu.pc; /* w: 0 without where-marks */
        const u32 k = classify(ew, w);
        g_whp_cnt[k]++;
#if HWTEST
        if (ew0 == EW_TA_STRIP) g_whp_strip++;
        else if (ew0 < EW_N_ALL) g_whp_ew[ew0]++;
        if (k == WH_PRS && ew == EW_GUEST) g_whp_prs_main++;
#endif
#ifdef SA_STAMPS
        if (g_sfield_clock) { /* the stamps are on: count by kind of field and phase */
            const u32 n = g_sfield.n_ev < SE_EV_MAX ? g_sfield.n_ev : SE_EV_MAX;
            u32 cls = 0;
            for (u32 i = 0; i < n; i++)
                if (g_sfield.ev_c[i] == SE_SR) { cls = 1; break; }
            g_wf_cnt[cls][n < WF_SEG ? n : WF_SEG - 1][k]++;
            if (g_wf_pc[cls] && ew == EW_GUEST && k >= WH_V2 && k <= WH_NAT && (pc & 0x1F000000u) == 0x0C000000u) {
                u16 *e = &g_wf_pc[cls][(pc & 0x00FFFFFFu) >> WHP_PC_SHIFT];
                if (*e != 0xFFFFu) ++*e;
            }
        }
#endif
        if (ew == EW_GUEST) {
            if (wh_is_fine(w)) g_whp_fine[w - WH_F_BASE]++;
#if HWTEST
            const int guest = k >= WH_V2 && k <= WH_NAT;
#else
            /* the play app has no where-marks (core where.h: WH_SET is the hardware test's): game code is EW_GUEST
             * while the main loop runs the field (not its log, present, sleep or input steps) */
            const int guest = g_hw_phase == PH_EMU;
#endif
            if (g_whp_pc && guest && (pc & 0x1F000000u) == 0x0C000000u) {
                u16 *e = &g_whp_pc[(pc & 0x00FFFFFFu) >> WHP_PC_SHIFT];
                if (*e != 0xFFFFu) ++*e;
            }
        }
    }
}

int whp_start(void) {
    /* the sampler only feeds the log's where: lines: with the log off (the play app's default) no thread at all */
    if (!LOG_ALWAYS && !g_cfg.log) return -1;
    if (!g_cfg.whereprof) {
        hwlog_printf("sys: whereprof off (config)\n");
        return -1;
    }
    s32 prio = 0x30;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    prio -= 2; /* above the emulation thread (and the workers): the 1 ms wake-up is not late, its work is a few microseconds */
    if (prio < 0x18) prio = 0x18;
    g_whp_main_core = svcGetProcessorID();
    if (!g_is_new3ds) {
        hwlog_printf("sys: whereprof off (Old 3DS: core 1 belongs to sound)\n");
        return -1;
    }
    if (g_cfg.whp_core == 0) {
        hwlog_printf("sys: whereprof off (config whp_core=0: the emulation thread's core)\n");
        return -1;
    }
    /* config whp_core: core 1 first (the default), else core 2; whp_core=2: core 2 first, which needs no CPU-time share of core 1, then
     * core 1 */
    const int order[2] = {g_cfg.whp_core == 2 ? 2 : 1, g_cfg.whp_core == 2 ? 1 : 2};
    for (int ci = 0; ci < 2; ci++) {
        const int c = order[ci];
        u32 pct = 0;
        if (c == 1) { /* a thread on core 1 needs an app CPU-time share (the disc worker's start-up sets one) */
            APT_GetAppCpuTimeLimit(&pct);
            if (pct < 5 && R_FAILED(APT_SetAppCpuTimeLimit(25))) continue;
        }
        g_whp_core = -1;
        g_whp_go = 0;
        Thread th = threadCreate(whp_thread, NULL, 8 * 1024, prio, c, false);
        if (!th) {
            hwlog_printf("sys: whereprof: threadCreate on core %d failed (cpu limit %lu%%)\n", c, (unsigned long)pct);
            continue;
        }
        u64 t0 = svcGetSystemTick();
        while (g_whp_core < 0 && svcGetSystemTick() - t0 < SYSCLOCK_ARM11 / 2) svcSleepThread(1000000);
        /* Azahar does not set r0 for svcGetProcessorID (the sound and disc workers read stale values there too, and a
         * worker "on core 0" is really on its own core): the id only means something on the console */
        if (g_whp_core < 0 || (!g_is_emu && g_whp_core == g_whp_main_core)) {
            hwlog_printf("sys: whereprof: core %d: the thread %s (core %ld, main core %d)\n", c,
                         g_whp_core < 0 ? "never ran" : "runs on the emulation thread's core", (long)g_whp_core, g_whp_main_core);
            /* never ran (Azahar in some modes), or runs on the emulation thread's core: no sampler is better than one
             * that preempts the emulation every millisecond */
            g_whp_go = 2;
            if (g_whp_core >= 0 && R_SUCCEEDED(threadJoin(th, 1000000000ULL))) threadFree(th);
            continue;
        }
        g_whp_th = th;
        if (!g_whp_pc) g_whp_pc = (u16 *)calloc(WHP_PC_N, sizeof(u16)); /* NULL: no histogram (the counters above still work) */
#ifdef SA_STAMPS
        if (!g_wf_pc[0]) { /* NULL: no histogram by kind of field */
            g_wf_pc[0] = (u16 *)calloc(WHP_PC_N, sizeof(u16));
            g_wf_pc[1] = (u16 *)calloc(WHP_PC_N, sizeof(u16));
            if (!g_wf_pc[0] || !g_wf_pc[1]) { free(g_wf_pc[0]); free(g_wf_pc[1]); g_wf_pc[0] = g_wf_pc[1] = NULL; }
        }
#endif
        g_whp_go = 1;
        hwlog_printf("sys: whereprof sampler on core %ld (requested %d) prio 0x%lX, 1 ms; thr band from 0x%08lX\n", (long)g_whp_core, c,
                     (unsigned long)prio,
#if HWTEST
                     (unsigned long)g_wh_thr_lo);
#else
                     0ul); /* no where-marks in the play app */
#endif
        hwlog_printf("sys: whereprof pc histogram %s: %u-byte buckets of guest main RAM, a wpc: dump every %d s (buckets with %d+ samples)\n",
                     g_whp_pc ? "on" : "off (no memory)", 1u << WHP_PC_SHIFT, WHP_PC_EVERY, WHP_PC_MIN);
        return (int)g_whp_core;
    }
    hwlog_printf("sys: whereprof off (no thread on another core)\n");
    return -1;
}

void whp_stop(void) {
    if (!g_whp_th) return;
    g_whp_go = 2;
    if (R_SUCCEEDED(threadJoin(g_whp_th, 100000000ULL))) threadFree(g_whp_th);
    g_whp_th = NULL;
}

#ifdef SA_STAMPS
/* wfield: frame N kind empty|render phase P samples S <kind> <samples> ...   (one line per kind of field and phase that had
 * samples in the last WHP_PC_EVERY seconds; the kinds are the where: names)
 * wpcf: frame N kind empty|render <addr>:<n> ...   (the guest PC histogram of that kind of field, buckets with WHP_PC_MIN+) */
static void whp_log_fields(u32 frame) {
    static const char *const nm[WH_N] = {"oth", "v2", "thr", "fn", "int", "nj", "mx", "lm", "mv", "nat", "ta", "prs", "snd", "gd",
                                         "log", "idle"};
    static const char *const cn[2] = {"empty", "render"};
    for (int cls = 0; cls < 2; cls++) {
        for (int sg = 0; sg < WF_SEG; sg++) {
            char dl[420], *q = dl;
            u32 tot = 0;
            for (int i = 0; i < WH_N; i++) tot += g_wf_cnt[cls][sg][i];
            if (!tot) continue;
            q += snprintf(q, sizeof dl, "wfield: frame %lu kind %s phase %d samples %lu", (unsigned long)frame, cn[cls], sg,
                          (unsigned long)tot);
            for (int i = 0; i < WH_N; i++) {
                u32 c = g_wf_cnt[cls][sg][i];
                g_wf_cnt[cls][sg][i] = 0;
                if (c) q += snprintf(q, (size_t)(dl + sizeof dl - q), " %s %lu", nm[i], (unsigned long)c);
            }
            *q++ = '\n';
            hwlog_write(dl, (u32)(q - dl));
        }
        if (!g_wf_pc[cls]) continue;
        char pl[640];
        char *r = pl;
        int n = 0;
        for (u32 b = 0; b < WHP_PC_N; b++) {
            u32 cnt = g_wf_pc[cls][b];
            if (!cnt) continue;
            g_wf_pc[cls][b] = 0;
            if (cnt < WHP_PC_MIN) continue;
            if (!n) r = pl + snprintf(pl, sizeof pl, "wpcf: frame %lu kind %s", (unsigned long)frame, cn[cls]);
            r += snprintf(r, (size_t)(pl + sizeof pl - r), " %lX:%u", (unsigned long)(0x8C000000u + (b << WHP_PC_SHIFT)), (unsigned)cnt);
            if (++n == 40) {
                *r++ = '\n';
                hwlog_write(pl, (u32)(r - pl));
                n = 0;
            }
        }
        if (n) {
            *r++ = '\n';
            hwlog_write(pl, (u32)(r - pl));
        }
    }
}
#endif

/* wpk: the kind of the code in the dump's listed buckets (n of them in g_wpk_b/g_wpk_s, over more than WPK_SEEN).
 *   wpk: frame N <addr>:<samples>:<kind>[:<hash>] ...   (at most 15 a line, WPK_MAX in all, the most samples first;
 *       with map 0 the buckets at 0x8C900000 and above first)
 *   wpk: frame N buckets B v V t T n M st ST sn SN written W dropped D over O us U pcs P rows R bytes Y map K
 * kind t: rows match the code now and none is a v2 row for certain (threaded code; without the set's row-kind map,
 * map 0 (recomp.h), also v2 rows nothing links to, which the PC side tells apart);
 * kind n: no row matches (the interpreter or a native block). v buckets are counted, not written. hash: the FNV-1a
 * of the bucket's 64 bytes, for buckets at 0x8C900000 and above (which stage's code). ST, SN: samples of the t and n
 * buckets; dropped: t and n buckets not written (the fewest samples); over: listed buckets beyond WPK_SEEN, not
 * looked at; us: the line's own time; pcs, rows, bytes: the table query's work (PCs and rows examined, code bytes
 * hashed). Main thread, between fields (the sampler only counts): game code addresses, counts and hashes of game
 * code only. */
static void whp_log_kinds(u32 frame, u32 n, u32 over) {
    const u64 t0 = svcGetSystemTick();
    RecompSpanWork wk = {0, 0, 0};
    u32 nk[3] = {0, 0, 0}, st = 0, sn = 0, nc = 0;
    static u32 cand[WPK_SEEN];          /* index into g_wpk_*, kind in bits 16.. */
    for (u32 i = 0; i < n; i++) {
        const int k = recomp_span_kind(0x8C000000u + (g_wpk_b[i] << WHP_PC_SHIFT), &wk);
        nk[k]++;
        if (k == RECOMP_SPAN_V2) continue;
        if (k == RECOMP_SPAN_THR) st += g_wpk_s[i];
        else sn += g_wpk_s[i];
        cand[nc++] = i | (u32)k << 16;
    }
    /* the WPK_MAX with the most samples, in that order (a selection over a few dozen). Without the row-kind map the
     * t buckets below 0x8C900000 include hot v2 code nothing links to, which the PC side can classify from the wpc:
     * line alone (one variant a PC there): the overlay buckets, which only the console can identify, go first. */
    const u32 nw = nc < WPK_MAX ? nc : WPK_MAX, ovl = recomp_span_map() ? 0 : 0x10000u;
#define WPK_KEY(c) (g_wpk_s[(c) & 0xFFFFu] + ((g_wpk_b[(c) & 0xFFFFu] << WHP_PC_SHIFT) >= WPK_HASH_FROM ? ovl : 0))
    for (u32 a = 0; a < nw; a++) {
        u32 best = a;
        for (u32 b = a + 1; b < nc; b++)
            if (WPK_KEY(cand[b]) > WPK_KEY(cand[best])) best = b;
        const u32 x = cand[a];
        cand[a] = cand[best];
        cand[best] = x;
    }
#undef WPK_KEY
    char pl[480], *r = pl;
    int m = 0;
    for (u32 a = 0; a < nw; a++) {
        const u32 i = cand[a] & 0xFFFFu, k = cand[a] >> 16, off = g_wpk_b[i] << WHP_PC_SHIFT;
        if (!m) r = pl + snprintf(pl, sizeof pl, "wpk: frame %lu", (unsigned long)frame);
        r += snprintf(r, (size_t)(pl + sizeof pl - r), " %lX:%u:%c", (unsigned long)(0x8C000000u + off),
                      (unsigned)g_wpk_s[i], k == RECOMP_SPAN_THR ? 't' : 'n');
        if (off >= WPK_HASH_FROM) {
            u32 h = 2166136261u;
            for (u32 j = 0; j < (1u << WHP_PC_SHIFT); j++) h = (h ^ g_ram[off + j]) * 16777619u;
            r += snprintf(r, (size_t)(pl + sizeof pl - r), ":%08lX", (unsigned long)h);
        }
        if (++m == 15) {
            *r++ = '\n';
            hwlog_write(pl, (u32)(r - pl));
            m = 0;
        }
    }
    if (m) {
        *r++ = '\n';
        hwlog_write(pl, (u32)(r - pl));
    }
    const u32 us = (u32)((svcGetSystemTick() - t0) / (SYSCLOCK_ARM11 / 1000000u));
    char sl[200];
    const int len = snprintf(sl, sizeof sl, "wpk: frame %lu buckets %lu v %lu t %lu n %lu st %lu sn %lu written %lu"
                             " dropped %lu over %lu us %lu pcs %lu rows %lu bytes %lu map %d\n", (unsigned long)frame,
                             (unsigned long)n, (unsigned long)nk[RECOMP_SPAN_V2], (unsigned long)nk[RECOMP_SPAN_THR],
                             (unsigned long)nk[RECOMP_SPAN_NONE], (unsigned long)st, (unsigned long)sn,
                             (unsigned long)nw, (unsigned long)(nc - nw), (unsigned long)over, (unsigned long)us,
                             (unsigned long)wk.pcs, (unsigned long)wk.rows, (unsigned long)wk.bytes,
                             recomp_span_map());
    hwlog_write(sl, (u32)(len < (int)sizeof sl ? len : (int)sizeof sl - 1));
}

void whp_log(u32 frame, double t) {
    static u32 last[WH_N];
    if (!g_whp_th) return;
    u32 d[WH_N], tot = 0;
    for (int i = 0; i < WH_N; i++) {
        u32 c = g_whp_cnt[i];
        d[i] = c - last[i];
        last[i] = c;
        tot += d[i];
    }
    if (!tot) return;
    static const char *const nm[WH_N] = {"oth", "v2", "thr", "fn", "int", "nj", "mx", "lm", "mv", "nat", "ta", "prs", "snd", "gd",
                                         "log", "idle"};
    /* v2 thr fn int nj mx lm mv nat ta prs snd gd log idle oth: percent of the second's samples */
    static const int order[WH_N] = {WH_V2, WH_THR, WH_FN, WH_INT, WH_NJ, WH_MX, WH_LM, WH_MV, WH_NAT, WH_TA, WH_PRS, WH_SND, WH_GD,
                                    WH_LOG, WH_IDLE, WH_OTH};
#if HWTEST
    char line[440], *p = line; /* with the sub-shares below */
#else
    char line[300], *p = line;
#endif
    p += snprintf(p, sizeof line, "where: frame %lu t %.3f samples %lu", (unsigned long)frame, t, (unsigned long)tot);
    for (int i = 0; i < WH_N; i++)
        p += snprintf(p, (size_t)(line + sizeof line - p), " %s %.1f", nm[order[i]], 100.0 * d[order[i]] / tot);
#if HWTEST
    /* Sub-shares, in percent of the same samples (docs/CONSOLE_TESTING.md "More measuring lines (the hardware test)"):
     * strip is a part of the kinds above (normally nj); the p_ fields add up to prs. Two decimals: a share of 1% is
     * about 10 samples. */
    {
        static u32 last_ew[EW_N_ALL], last_strip, last_pm;
        u32 de[EW_N_ALL];
        for (int i = 0; i < EW_N_ALL; i++) {
            const u32 c = g_whp_ew[i];
            de[i] = c - last_ew[i];
            last_ew[i] = c;
        }
        const u32 cs = g_whp_strip, cm = g_whp_prs_main, ds = cs - last_strip, dm = cm - last_pm;
        last_strip = cs;
        last_pm = cm;
        const double f = 100.0 / tot;
        p += snprintf(p, (size_t)(line + sizeof line - p),
                      " strip %.2f p_pres %.2f p_bot %.2f p_fbeg %.2f p_gpuw %.2f p_draw %.2f p_fend %.2f p_flip %.2f"
                      " p_main %.2f", f * ds, f * de[EW_C3D_PRESENT], f * de[EW_C3D_BOTTOM], f * de[EW_C3D_FBEGIN],
                      f * de[EW_C3D_GPU_WAIT], f * de[EW_C3D_DRAW], f * de[EW_C3D_FEND], f * de[EW_C3D_FLIP], f * dm);
        if (p > line + sizeof line - 2) p = line + sizeof line - 2;
    }
#endif
    *p++ = '\n';
    hwlog_write(line, (u32)(p - line));

    /* wherefine: the fine kinds that had samples this second, in percent of the same samples (they are also in
     * the family's share above: nj includes nj_tex ... nj_cl) */
    {
        static u32 lastf[WH_F_N];
        char fl[700], *q = fl;
        q += snprintf(q, sizeof fl, "wherefine: frame %lu t %.3f samples %lu", (unsigned long)frame, t, (unsigned long)tot);
        int any = 0;
        for (int i = 0; i < WH_F_N; i++) {
            u32 c = g_whp_fine[i], df = c - lastf[i];
            lastf[i] = c;
            if (!df || !k_fine_name[i][0] || q > fl + sizeof fl - 40) continue;
            q += snprintf(q, (size_t)(fl + sizeof fl - q), " %s %.2f", k_fine_name[i], 100.0 * df / tot);
            any = 1;
        }
        if (any) {
            *q++ = '\n';
            hwlog_write(fl, (u32)(q - fl));
        }
    }

    /* wpc: the guest PC histogram, every WHP_PC_EVERY seconds: "wpc: frame N t T samples S shown K rest R" first, then
     * lines "wpc: frame N <bucket>:<samples> ...": the bucket is the guest address of its first byte in hex */
    static u32 secs;
    if (g_whp_pc && ++secs >= WHP_PC_EVERY) {
        secs = 0;
        u32 total = 0, shown = 0, rest = 0, nk = 0, over = 0;
        char pl[640];
        int n = 0;
        char *r = pl;
        for (u32 b = 0; b < WHP_PC_N; b++) {
            u32 cnt = g_whp_pc[b];
            if (!cnt) continue;
            g_whp_pc[b] = 0;
            total += cnt;
            if (cnt < WHP_PC_MIN) { rest += cnt; continue; }
            shown += cnt;
            if (nk < WPK_SEEN) { /* for the wpk: line after this dump */
                g_wpk_b[nk] = b;
                g_wpk_s[nk++] = (u16)cnt;
            } else over++;
            if (!n) r = pl + snprintf(pl, sizeof pl, "wpc: frame %lu", (unsigned long)frame);
            r += snprintf(r, (size_t)(pl + sizeof pl - r), " %lX:%u", (unsigned long)(0x8C000000u + (b << WHP_PC_SHIFT)), (unsigned)cnt);
            if (++n == 40) {
                *r++ = '\n';
                hwlog_write(pl, (u32)(r - pl));
                n = 0;
            }
        }
        if (n) {
            *r++ = '\n';
            hwlog_write(pl, (u32)(r - pl));
        }
#ifdef SA_STAMPS
        if (g_sfield_clock) whp_log_fields(frame);
#endif
        char sl[160];
        int m = snprintf(sl, sizeof sl, "wpc: frame %lu t %.3f samples %lu shown %lu rest %lu bucket %u\n", (unsigned long)frame, t,
                         (unsigned long)total, (unsigned long)shown, (unsigned long)rest, 1u << WHP_PC_SHIFT);
        hwlog_write(sl, (u32)m);
        whp_log_kinds(frame, nk, over);
    }
}

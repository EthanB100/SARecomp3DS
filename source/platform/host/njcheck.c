/* Host only: the switch and the self-check of the draw natives' second pass (njcheck.h; core natives/ninja_native.h
 * g_nj_draw; docs/design/natives.md, "Strips bound for a RAM list", "The clip walk's all-in runs" and "The lighting
 * clamp in integer"). Three checks share the pattern below: the strip submit's RAM sink (njc_txram), the clip walk's
 * runs of all-in triangles (njc_cwrun: its vertices are compared as records, njcheck.h) and the lighting's batches with
 * the clamp in integer (njc_ltclamp); each counts and samples on its own.
 *
 * The self-check (SA_NJ_CHECK=1), as for the RAM sink. The reference is the project's interpreter, which shares no line
 * with the RAM sink: before a sampled run of tx_ram_fused the CPU, both store queues, QACR0/1, all 16 MB of main RAM
 * and the code-line table are copied; after it the sink's results are copied, the snapshot is put back, and the
 * interpreter runs from the strip head 0x8C0379AC for exactly as many instructions as the sink charged (no step after a
 * stop). Then the interpreter must stand where the sink says the segments stand: at 0x8C0379AC (the counter not 0) or
 * 0x8C037A4C (0), with every register, bank, T and the other SR bits, gbr, pr, mach, macl, fpscr, fpul, fr, xf and the
 * slice equal, both store queues, QACR0/1, every byte of main RAM and of the code-line table equal, code_gen, irq_dirty
 * and stop unchanged. The store count is not compared with the interpreter's (the natives count once a segment; the
 * forged test tests/njdraw_check.c compares it with the segments'); it must have moved in both. A declined run (0) must
 * leave the CPU, the store queues and all 16 MB as they were. Afterwards the sink's own state is put back, so the
 * program goes on exactly as without the check. QACR names area 3 in every sink run, so neither run sends anything to
 * the TA; the walk's runs keep their vertices pending, and the lighting sends nothing. */
#include "platform/host/njcheck.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/hw/dc_hw.h"   /* g_p4: QACR0/1 */
#include "core/hw/mem.h"
#include "core/natives/native_common.h" /* sh4_step1_body */
#include "core/natives/ninja_native.h"
#include "core/video/ta.h"   /* g_ta_640_other */

#define NJC_STRIP 0x8C0379ACu
#define NJC_EXIT  0x8C037A4Cu

static int g_njc_on;
static u32 g_njc_first = 256, g_njc_every = 64, g_njc_printed;
static u64 g_njc_calls, g_njc_checks, g_njc_fails, g_njc_short, g_njc_decl, g_njc_declbad, g_njc_insns;
static u8 *g_njc_ram0, *g_njc_ram1, *g_njc_cl0, *g_njc_cl1;

static void njc_report(void) {
    printf("selftest nj_txram calls %llu checks %llu fails %llu short %llu declines %llu (changed %llu) insns %llu\n",
           (unsigned long long)g_njc_calls, (unsigned long long)g_njc_checks, (unsigned long long)g_njc_fails,
           (unsigned long long)g_njc_short, (unsigned long long)g_njc_decl, (unsigned long long)g_njc_declbad,
           (unsigned long long)g_njc_insns);
    fflush(stdout);
}

/* ---- the clip walk's runs (njcheck.h njc_cwrun) ---- */
#define NJC_CW_TRI 0x8C037D5Au
static u64 g_ncw_calls, g_ncw_checks, g_ncw_fails, g_ncw_short, g_ncw_decl, g_ncw_declbad, g_ncw_insns, g_ncw_verts;
static u32 g_ncw_printed;

static void ncw_report(void) {
    printf("selftest nj_cwrun calls %llu checks %llu fails %llu short %llu declines %llu (changed %llu) verts %llu insns %llu\n",
           (unsigned long long)g_ncw_calls, (unsigned long long)g_ncw_checks, (unsigned long long)g_ncw_fails,
           (unsigned long long)g_ncw_short, (unsigned long long)g_ncw_decl, (unsigned long long)g_ncw_declbad,
           (unsigned long long)g_ncw_verts, (unsigned long long)g_ncw_insns);
    fflush(stdout);
}

static void nlt_report(void);
static void off_report(void) {
    printf("offscreen: %u models left out, %u triangles of them; %u triangles cut by the near plane; %u pictures of another size\n",
           g_nj_out.models, g_nj_out.tris, g_nj_out.cuts, g_ta_640_other);
    fflush(stdout);
}

__attribute__((constructor)) static void njc_init(void) {
    const char *m = getenv("SA_NJ_DRAW");
    if (m && *m) g_nj_draw = (int)strtol(m, NULL, 0) & NJD_BUILT;
    const char *cl = getenv("SA_NJ_CLIP");
    if (cl && *cl) { g_nj_clip = (int)strtol(cl, NULL, 0) & NJC_BUILT; printf("njclip: mask %d (built %d)\n", g_nj_clip, NJC_BUILT); }
    const char *of = getenv("SA_OFFSCREEN"); /* what lies outside the picture (ninja_native.h); 0 unless named */
    if (of && *of) {
        const char *wide = getenv("SA_OFFSCREEN_WIDE"); /* 1: its sides 50 dots out instead of 32 */
        g_offscreen = (int)strtol(of, NULL, 0) & NJO_BUILT;
        g_off_wide = wide && *wide == '1';
        printf("offscreen: mask %d (built %d)%s\n", g_offscreen, NJO_BUILT, g_off_wide ? ", the wide sides" : "");
        atexit(off_report);
    }
    const char *k = getenv("SA_NJ_CHECK");
#ifdef NATIVE_SELFTEST
    g_njc_on = !(k && !strcmp(k, "0"));   /* the natives' self-test builds (the native-selftest gate): on unless 0 */
#else
    g_njc_on = k && *k && strcmp(k, "0");
#endif
    if (getenv("SA_NJ_FIRST")) g_njc_first = (u32)strtoul(getenv("SA_NJ_FIRST"), NULL, 0);
    if (getenv("SA_NJ_EVERY")) g_njc_every = (u32)strtoul(getenv("SA_NJ_EVERY"), NULL, 0);
    if (!g_njc_every) g_njc_every = 1;
    if (m || g_njc_on)
        printf("njdraw: mask %d (built %d)%s\n", g_nj_draw, NJD_BUILT, g_njc_on ? ", self-check on" : "");
    if (g_njc_on) {
        g_njc_ram0 = (u8 *)malloc(RAM_SIZE);
        g_njc_ram1 = (u8 *)malloc(RAM_SIZE);
        g_njc_cl0 = (u8 *)malloc(RAM_SIZE >> 5);
        g_njc_cl1 = (u8 *)malloc(RAM_SIZE >> 5);
        if (!g_njc_ram0 || !g_njc_ram1 || !g_njc_cl0 || !g_njc_cl1) { printf("njcheck: out of memory\n"); exit(1); }
        atexit(njc_report);
        atexit(ncw_report);
        atexit(nlt_report);
    }
}

#define NJC_CMP(f) do { if (a->f != b->f) { bad = 1; if (g_njc_printed < 40) printf("  %s: sink %08X interp %08X\n", #f, (unsigned)a->f, (unsigned)b->f); } } while (0)

static int njc_cpu_cmp(const Sh4 *a, const Sh4 *b) {
    int bad = 0;
    for (int i = 0; i < 16; i++) NJC_CMP(r[i]);
    for (int i = 0; i < 8; i++) NJC_CMP(r_bank[i]);
    NJC_CMP(sr); NJC_CMP(gbr); NJC_CMP(vbr); NJC_CMP(ssr); NJC_CMP(spc); NJC_CMP(sgr); NJC_CMP(dbr);
    NJC_CMP(mach); NJC_CMP(macl); NJC_CMP(pr); NJC_CMP(pc); NJC_CMP(fpscr); NJC_CMP(fpul);
    for (int i = 0; i < 16; i++) NJC_CMP(fr[i]);
    for (int i = 0; i < 16; i++) NJC_CMP(xf[i]);
    NJC_CMP(slice_left); NJC_CMP(stop); NJC_CMP(irq_dirty); NJC_CMP(code_gen);
    return bad;
}

int njc_txram(Sh4 *c, s32 *pleft, u32 gen, NjcTxFn fn) {
    if (!g_njc_on) return fn(c, pleft, gen);
    const u64 n = g_njc_calls++;
    if (!(n < g_njc_first || n % g_njc_every == 0)) {
        const s32 l = *pleft;
        const int ok = fn(c, pleft, gen);
        g_njc_insns += (u64)(l - *pleft);
        return ok;
    }
    /* the snapshot */
    const Sh4 c0 = *c;
    const s32 left0 = *pleft;
    u32 sq0[16], sq1[16];
    memcpy(sq0, g_sq, sizeof sq0);
    const u32 qa0 = g_p4[0][14], qb0 = g_p4[0][15];
    memcpy(g_njc_ram0, g_ram_arr, RAM_SIZE);
    memcpy(g_njc_cl0, g_code_line, RAM_SIZE >> 5);
    /* the sink */
    const int ok = fn(c, pleft, gen);
    const s32 cost = left0 - *pleft;
    g_njc_insns += (u64)cost;
    if (!ok) {   /* a decline changes nothing */
        g_njc_decl++;
        if (cost || memcmp(c, &c0, sizeof c0) || memcmp(sq0, g_sq, sizeof sq0) ||
            memcmp(g_njc_ram0, g_ram_arr, RAM_SIZE) || memcmp(g_njc_cl0, g_code_line, RAM_SIZE >> 5)) {
            g_njc_declbad++;
            g_njc_fails++;
            if (g_njc_printed++ < 40) printf("selftest MISMATCH nj_txram: a declined run changed the state (run %llu)\n", (unsigned long long)n);
        }
        return 0;
    }
    const Sh4 c1 = *c;
    memcpy(sq1, g_sq, sizeof sq1);
    const u32 qa1 = g_p4[0][14], qb1 = g_p4[0][15];
    memcpy(g_njc_ram1, g_ram_arr, RAM_SIZE);
    memcpy(g_njc_cl1, g_code_line, RAM_SIZE >> 5);
    /* where the sink says the segments stand: c1 with the PC and the slice the native publishes at its exit */
    Sh4 want = c1;
    want.pc = c1.r[0] != 0 ? NJC_STRIP : NJC_EXIT;
    want.slice_left = left0 - cost;
    /* the reference: the interpreter from the snapshot, from the strip head, for as many instructions */
    *c = c0;
    memcpy(g_sq, sq0, sizeof sq0);
    g_p4[0][14] = qa0;
    g_p4[0][15] = qb0;
    memcpy(g_ram_arr, g_njc_ram0, RAM_SIZE);
    memcpy(g_code_line, g_njc_cl0, RAM_SIZE >> 5);
    c->pc = NJC_STRIP;
    c->slice_left = left0;
    const u32 ms0 = c->mem_stores;
    while (left0 - c->slice_left < cost && !c->stop) sh4_step1_body(c);
    g_njc_checks++;
    int bad = 0;
    if (left0 - c->slice_left != cost) {
        bad = 1;
        g_njc_short++;
        if (g_njc_printed < 40) printf("  the interpreter stopped after %d of %d instructions\n", (int)(left0 - c->slice_left), (int)cost);
    }
    bad |= njc_cpu_cmp(&want, c);
    if (c1.mem_stores == c0.mem_stores || c->mem_stores == ms0) {
        bad = 1;
        if (g_njc_printed < 40) printf("  store count: sink +%u interp +%u\n", (unsigned)(c1.mem_stores - c0.mem_stores), (unsigned)(c->mem_stores - ms0));
    }
    if (memcmp(sq1, g_sq, sizeof sq1)) {
        bad = 1;
        if (g_njc_printed < 40) printf("  store queues differ\n");
    }
    if (qa1 != g_p4[0][14] || qb1 != g_p4[0][15]) {
        bad = 1;
        if (g_njc_printed < 40) printf("  QACR differs\n");
    }
    if (memcmp(g_njc_cl1, g_code_line, RAM_SIZE >> 5)) {
        bad = 1;
        if (g_njc_printed < 40) printf("  code-line table differs\n");
    }
    if (memcmp(g_njc_ram1, g_ram_arr, RAM_SIZE)) {
        bad = 1;
        if (g_njc_printed < 40)
            for (u32 i = 0, shown = 0; i < RAM_SIZE && shown < 8; i++)
                if (g_njc_ram1[i] != g_ram_arr[i]) {
                    printf("  RAM %08X: sink %02X interp %02X\n", (unsigned)(0x8C000000u + i), g_njc_ram1[i], g_ram_arr[i]);
                    shown++;
                }
    }
    if (bad) {
        g_njc_fails++;
        if (g_njc_printed++ < 40)
            printf("selftest MISMATCH nj_txram at run %llu (%d insns, r14 %08X, QACR %08X %08X)\n", (unsigned long long)n,
                   (int)cost, (unsigned)c0.r[14], (unsigned)qa0, (unsigned)qb0);
        fflush(stdout);
    }
    /* go on from the sink's own state */
    *c = c1;
    memcpy(g_sq, sq1, sizeof sq1);
    g_p4[0][14] = qa1;
    g_p4[0][15] = qb1;
    memcpy(g_ram_arr, g_njc_ram1, RAM_SIZE);
    memcpy(g_code_line, g_njc_cl1, RAM_SIZE >> 5);
    return 1;
}

u32 njc_cwrun(Sh4 *c, s32 *pleft, u32 gen, u32 *pnp, u32 *pa0, u32 (*w)[8], NjcCwFn fn) {
    if (!g_njc_on) return fn(c, pleft, gen, pnp, pa0);
    const u64 n = g_ncw_calls++;
    if (!(n < g_njc_first || n % g_njc_every == 0)) {
        const s32 l = *pleft;
        const u32 k = fn(c, pleft, gen, pnp, pa0);
        g_ncw_insns += (u64)(l - *pleft);
        return k;
    }
    /* the snapshot */
    const Sh4 c0 = *c;
    const s32 left0 = *pleft;
    const u32 np0 = *pnp, a00 = *pa0;
    u32 sq0[16], sq1[16];
    memcpy(sq0, g_sq, sizeof sq0);
    const u32 qa0 = g_p4[0][14], qb0 = g_p4[0][15];
    memcpy(g_njc_ram0, g_ram_arr, RAM_SIZE);
    memcpy(g_njc_cl0, g_code_line, RAM_SIZE >> 5);
    /* the run */
    const u32 k = fn(c, pleft, gen, pnp, pa0);
    const s32 cost = left0 - *pleft;
    g_ncw_insns += (u64)cost;
    if (!k) {   /* a decline changes nothing */
        g_ncw_decl++;
        if (cost || *pnp != np0 || *pa0 != a00 || memcmp(c, &c0, sizeof c0) || memcmp(sq0, g_sq, sizeof sq0) ||
            memcmp(g_njc_ram0, g_ram_arr, RAM_SIZE) || memcmp(g_njc_cl0, g_code_line, RAM_SIZE >> 5)) {
            g_ncw_declbad++;
            g_ncw_fails++;
            if (g_ncw_printed++ < 40) printf("selftest MISMATCH nj_cwrun: a declined run changed the state (run %llu)\n", (unsigned long long)n);
        }
        return 0;
    }
    const Sh4 c1 = *c;
    const u32 np1 = *pnp, a01 = *pa0, nv = np1 - np0;
    g_ncw_verts += nv;
    memcpy(sq1, g_sq, sizeof sq1);
    const u32 qa1 = g_p4[0][14], qb1 = g_p4[0][15];
    memcpy(g_njc_ram1, g_ram_arr, RAM_SIZE);
    memcpy(g_njc_cl1, g_code_line, RAM_SIZE >> 5);
    Sh4 want = c1;
    want.pc = k;
    want.slice_left = left0 - cost;
    /* the store queues the per-vertex code leaves: the snapshot's, with the run's last two vertices in their halves */
    u32 sqw[16];
    memcpy(sqw, sq0, sizeof sqw);
    for (u32 i = nv > 2 ? nv - 2 : 0; i < nv; i++) memcpy(&sqw[((c0.r[14] + 32u * i) >> 2) & 8], w[np0 + i], 32);
    /* the reference: the interpreter from the snapshot, from the triangle head, for as many instructions; each pref of
     * a store-queue address records the vertex the queue holds instead of sending it */
    *c = c0;
    memcpy(g_sq, sq0, sizeof sq0);
    g_p4[0][14] = qa0;
    g_p4[0][15] = qb0;
    memcpy(g_ram_arr, g_njc_ram0, RAM_SIZE);
    memcpy(g_code_line, g_njc_cl0, RAM_SIZE >> 5);
    c->pc = NJC_CW_TRI;
    c->slice_left = left0;
    const u32 ms0 = c->mem_stores;
    u32 nrec = 0;
    int bad = 0;
    while (left0 - c->slice_left < cost && !c->stop) {
        const u32 pc = c->pc;
        const u16 op = mem_fetch16(pc);
        const u32 a = c->r[(op >> 8) & 15];
        if ((op & 0xF0FFu) == 0x0083u && (a & 0xFC000000u) == 0xE0000000u) {   /* pref @Rn into the store queues */
            const u32 *const q = &g_sq[(a >> 2) & 8];
            if (nrec >= nv || a != c0.r[14] + 32u * nrec || memcmp(q, w[np0 + nrec], 32)) {
                if (!bad && g_ncw_printed < 40) {
                    printf("  vertex %u: interp at %08X", nrec, (unsigned)a);
                    for (int i = 0; i < 8; i++) printf(" %08X", q[i]);
                    if (nrec < nv) {
                        printf("\n  vertex %u: run at %08X", nrec, (unsigned)(c0.r[14] + 32u * nrec));
                        for (int i = 0; i < 8; i++) printf(" %08X", w[np0 + nrec][i]);
                    }
                    printf("\n");
                }
                bad = 1;
            }
            nrec++;
            c->cur_pc = pc;
            c->pc = pc + 2;
            c->slice_left--;
            continue;
        }
        sh4_step1_body(c);
    }
    g_ncw_checks++;
    if (left0 - c->slice_left != cost) {
        bad = 1;
        g_ncw_short++;
        if (g_ncw_printed < 40) printf("  the interpreter stopped after %d of %d instructions\n", (int)(left0 - c->slice_left), (int)cost);
    }
    if (nrec != nv) {
        bad = 1;
        if (g_ncw_printed < 40) printf("  vertices: run %u interp %u\n", (unsigned)nv, (unsigned)nrec);
    }
    if (a01 != (np0 ? a00 : c0.r[14])) {
        bad = 1;
        if (g_ncw_printed < 40) printf("  first pending address %08X, want %08X\n", (unsigned)a01, (unsigned)(np0 ? a00 : c0.r[14]));
    }
    {
        u32 save = g_njc_printed;
        g_njc_printed = g_ncw_printed;   /* njc_cpu_cmp prints while the count is under 40 */
        bad |= njc_cpu_cmp(&want, c);
        g_njc_printed = save;
    }
    if (c1.mem_stores == c0.mem_stores || c->mem_stores == ms0) {
        bad = 1;
        if (g_ncw_printed < 40) printf("  store count: run +%u interp +%u\n", (unsigned)(c1.mem_stores - c0.mem_stores), (unsigned)(c->mem_stores - ms0));
    }
    if (memcmp(sq1, sq0, sizeof sq1)) {
        bad = 1;
        if (g_ncw_printed < 40) printf("  the run wrote the store queues\n");
    }
    if (memcmp(sqw, g_sq, sizeof sqw)) {
        bad = 1;
        if (g_ncw_printed < 40) printf("  store queues differ\n");
    }
    if (qa1 != g_p4[0][14] || qb1 != g_p4[0][15]) {
        bad = 1;
        if (g_ncw_printed < 40) printf("  QACR differs\n");
    }
    if (memcmp(g_njc_cl1, g_code_line, RAM_SIZE >> 5)) {
        bad = 1;
        if (g_ncw_printed < 40) printf("  code-line table differs\n");
    }
    if (memcmp(g_njc_ram1, g_ram_arr, RAM_SIZE)) {
        bad = 1;
        if (g_ncw_printed < 40)
            for (u32 i = 0, shown = 0; i < RAM_SIZE && shown < 8; i++)
                if (g_njc_ram1[i] != g_ram_arr[i]) {
                    printf("  RAM %08X: run %02X interp %02X\n", (unsigned)(0x8C000000u + i), g_njc_ram1[i], g_ram_arr[i]);
                    shown++;
                }
    }
    if (bad) {
        g_ncw_fails++;
        if (g_ncw_printed++ < 40)
            printf("selftest MISMATCH nj_cwrun at run %llu (%d insns, %u vertices, r14 %08X, pending before %u)\n",
                   (unsigned long long)n, (int)cost, (unsigned)nv, (unsigned)c0.r[14], (unsigned)np0);
        fflush(stdout);
    }
    /* go on from the run's own state */
    *c = c1;
    memcpy(g_sq, sq1, sizeof sq1);
    g_p4[0][14] = qa1;
    g_p4[0][15] = qb1;
    memcpy(g_ram_arr, g_njc_ram1, RAM_SIZE);
    memcpy(g_code_line, g_njc_cl1, RAM_SIZE >> 5);
    return k;
}

/* ---- the lighting's batches with the clamp in integer (njcheck.h njc_ltclamp) ---- */
#define NJC_LT_LOOP 0x8C0373D2u
static u64 g_nlt_calls, g_nlt_checks, g_nlt_fails, g_nlt_short, g_nlt_insns, g_nlt_passes;
static u32 g_nlt_printed;

static void nlt_report(void) {
    printf("selftest nj_light calls %llu checks %llu fails %llu short %llu passes %llu insns %llu\n",
           (unsigned long long)g_nlt_calls, (unsigned long long)g_nlt_checks, (unsigned long long)g_nlt_fails,
           (unsigned long long)g_nlt_short, (unsigned long long)g_nlt_passes, (unsigned long long)g_nlt_insns);
    fflush(stdout);
}

u32 njc_ltclamp(Sh4 *c, s32 *pleft, u32 npass, NjcLtFn fn) {
    if (!g_njc_on) return fn(c, pleft, npass);
    const u64 n = g_nlt_calls++;
    const u32 r2in = c->r[2];
    if (!(n < g_njc_first || n % g_njc_every == 0)) {
        const s32 l = *pleft;
        const u32 k = fn(c, pleft, npass);
        g_nlt_insns += (u64)(l - *pleft);
        g_nlt_passes += (c->r[2] - r2in) / 24u;
        return k;
    }
    /* the snapshot */
    const Sh4 c0 = *c;
    const s32 left0 = *pleft;
    u32 sq0[16], sq1[16];
    memcpy(sq0, g_sq, sizeof sq0);
    const u32 qa0 = g_p4[0][14], qb0 = g_p4[0][15];
    memcpy(g_njc_ram0, g_ram_arr, RAM_SIZE);
    memcpy(g_njc_cl0, g_code_line, RAM_SIZE >> 5);
    /* the batch */
    const u32 k = fn(c, pleft, npass);
    const s32 cost = left0 - *pleft;
    g_nlt_insns += (u64)cost;
    g_nlt_passes += (c->r[2] - r2in) / 24u;
    const Sh4 c1 = *c;
    memcpy(sq1, g_sq, sizeof sq1);
    const u32 qa1 = g_p4[0][14], qb1 = g_p4[0][15];
    memcpy(g_njc_ram1, g_ram_arr, RAM_SIZE);
    memcpy(g_njc_cl1, g_code_line, RAM_SIZE >> 5);
    Sh4 want = c1;
    want.pc = k;
    want.slice_left = left0 - cost;
    /* the reference: the interpreter from the snapshot, from the loop head, for as many instructions */
    *c = c0;
    memcpy(g_sq, sq0, sizeof sq0);
    g_p4[0][14] = qa0;
    g_p4[0][15] = qb0;
    memcpy(g_ram_arr, g_njc_ram0, RAM_SIZE);
    memcpy(g_code_line, g_njc_cl0, RAM_SIZE >> 5);
    c->pc = NJC_LT_LOOP;
    c->slice_left = left0;
    const u32 ms0 = c->mem_stores;
    while (left0 - c->slice_left < cost && !c->stop) sh4_step1_body(c);
    g_nlt_checks++;
    int bad = 0;
    if (left0 - c->slice_left != cost) {
        bad = 1;
        g_nlt_short++;
        if (g_nlt_printed < 40) printf("  the interpreter stopped after %d of %d instructions\n", (int)(left0 - c->slice_left), (int)cost);
    }
    {
        u32 save = g_njc_printed;
        g_njc_printed = g_nlt_printed;   /* njc_cpu_cmp prints while the count is under 40 */
        bad |= njc_cpu_cmp(&want, c);
        g_njc_printed = save;
    }
    if (c1.mem_stores == c0.mem_stores || c->mem_stores == ms0) {
        bad = 1;
        if (g_nlt_printed < 40) printf("  store count: batch +%u interp +%u\n", (unsigned)(c1.mem_stores - c0.mem_stores), (unsigned)(c->mem_stores - ms0));
    }
    if (memcmp(sq1, g_sq, sizeof sq1)) {
        bad = 1;
        if (g_nlt_printed < 40) printf("  store queues differ\n");
    }
    if (qa1 != g_p4[0][14] || qb1 != g_p4[0][15]) {
        bad = 1;
        if (g_nlt_printed < 40) printf("  QACR differs\n");
    }
    if (memcmp(g_njc_cl1, g_code_line, RAM_SIZE >> 5)) {
        bad = 1;
        if (g_nlt_printed < 40) printf("  code-line table differs\n");
    }
    if (memcmp(g_njc_ram1, g_ram_arr, RAM_SIZE)) {
        bad = 1;
        if (g_nlt_printed < 40)
            for (u32 i = 0, shown = 0; i < RAM_SIZE && shown < 8; i++)
                if (g_njc_ram1[i] != g_ram_arr[i]) {
                    printf("  RAM %08X: batch %02X interp %02X\n", (unsigned)(0x8C000000u + i), g_njc_ram1[i], g_ram_arr[i]);
                    shown++;
                }
    }
    if (bad) {
        g_nlt_fails++;
        if (g_nlt_printed++ < 40)
            printf("selftest MISMATCH nj_light at batch %llu (%d insns, %u passes allowed, r2 %08X r8 %08X r9 %08X)\n",
                   (unsigned long long)n, (int)cost, (unsigned)npass, (unsigned)c0.r[2], (unsigned)c0.r[8], (unsigned)c0.r[9]);
        fflush(stdout);
    }
    /* go on from the batch's own state */
    *c = c1;
    memcpy(g_sq, sq1, sizeof sq1);
    g_p4[0][14] = qa1;
    g_p4[0][15] = qb1;
    memcpy(g_ram_arr, g_njc_ram1, RAM_SIZE);
    memcpy(g_code_line, g_njc_cl1, RAM_SIZE >> 5);
    return k;
}

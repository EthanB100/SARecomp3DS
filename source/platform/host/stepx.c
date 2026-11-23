/* Host runner: the fast engine's gameplay check's side of the step hash (docs/FASTCHECK.md).
 * Logging only, except the two test switches marked "test" below. Off unless one of its switches is set; every
 * switch needs SA_STEPHASH (the E points are the step hash's: core stephash.h).
 *
 * SA_STEPX=path        the extended step log, text, one line per E point (X), per controller poll (M) and per
 *                      field (F); 1 KiB page hashes go to path.pages (binary, below):
 *   X n field.line pc mode lv act ls ev ctrl p1 demo C ta rend W SK acc bw d
 *     n: the E point (the E line's index); mode, lv, act, ls, ev, ctrl, p1, demo: the scene variables of
 *     core/game/scene.h (game mode, level, act, level state, event, control on, player 1 control on, demo flag); C:
 *     the frame-rate countdown 0x8C754E00; ta: hash of everything written to the TA since the previous E point
 *     (dc_ta_ep_take); rend: STARTRENDERs since boot; W: the MASKED hash again, over 1 KiB pages, with the benign
 *     words zeroed (below); SK: the live stack [r15, 8C00F400) with GameFrame's accumulator zeroed; acc: that
 *     accumulator (@(8,r15) at the step wait; "-" at the frame wait); bw: the benign words' values (u32 words,
 *     '.' within a word group, ',' between groups); d: the step lock's anchor offset (the reference's E point
 *     paired with this one is n + d).
 *   M e k pad [L|l]     controller poll k (from 0) since the last E point, e = E points so far (the next E point's
 *                       index); pad as the E line has it; L: replaced by the poll lock, l: the lock had no poll
 *                       k at that E point and gave its last one
 *   F field pc pr sof1 rend e   after each field: where the CPU stopped, FB_R_SOF1 (the displayed buffer), the
 *                       field's STARTRENDERs, E points so far
 * path.pages: "SXPG", u32 version 1, u32 pages 16384, u32 base 8C000000, u32 page size 1024; then per E point a
 *   record u32 n, u32 count (bit 31: a full snapshot follows, the reader starts over), count x (u32 page,
 *   u32 hash): the pages of the mask (core stephash.c's MASK_IN regions; the bytes of a page outside them and the
 *   benign words zeroed) whose hash changed since the previous E point.
 * SA_STEPX_PAGES=all|0|a-b,c-d   which E points write page records (default all; ranges: a full snapshot at the
 *                      first E point of each)
 * SA_STEPX_WMASK=addr:size,...|none   the benign words (default: the RTC copy 8C6B67A0:8 the saves stamp, the
 *                      RTC copy 8C7A7F30:4 a periodic Maple callback writes every field): hashed out of W and the
 *                      pages, logged by value in bw
 * SA_STEPLOCK_POLLS=ref stepx log   with SA_STEPLOCK: the lock by poll index: while the step lock is
 *                      in its pad mode, the k-th controller poll after E point n returns the reference's k-th poll
 *                      after its E point n + d (its last one when it had fewer)
 * SA_STEPLOCK_ANCHORS=refE:mode:lv:act:ls:ev:ctrl:p1[:k];...   re-anchor the lock (and d) at the k-th (default 1st)
 *                      entry into that state (an E point with it after one without it) since the previous anchor,
 *                      in order: this E point is the reference's refE (fast runs from boot: R3; without SA_STEPLOCK
 *                      only d moves: the demos, R5)
 * SA_STEPSHOT=n,...    the first STARTRENDER after these E points (the reference's numbering: n + d) rendered with
 *                      pvr_soft into SA_STEPSHOT_DIR (default build/host) as shot_<n>.ppm
 * SA_STEPX_U1_AT=n     research: the U1 mode (core irqsync.h, interrupts only at sync points) from E point n on, in
 *                      the interpreter; the exact engine (blocks or not: the same state) before it. The slice ends
 *                      after E point n's instruction, so every rerun switches at the same instruction
 * SA_STEPX_INTERP_AT=n the interpreter from E point n on (exact: for SA_WATCH, which sees interpreted stores only)
 * SA_STEPX_POKE=n:addr:size:value,...   test: write value into main RAM right after E point n (a planted
 *                      divergence: the check must find it)
 * SA_STEPX_MARK=a-b    print "mark: E n field f d" at those E points (pairs SA_WATCH output with E points)
 */
#include "core/fast/stephash.h"
#include "core/hw/dc_hw.h"
#include "core/hw/mem.h"
#include "core/sh4.h"
#include "core/game/sa_vars.h"
#include "core/fast/irqsync.h"
#include "core/video/ta.h"
#include "host_env.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void pvr_soft_render(const PvrFrame *f);
void pvr_soft_dump(const char *path);

#define NPAGES (RAM_SIZE >> 10)
#define F64_OFF 0xCBF29CE484222325ull
#define F64_PRIME 0x100000001B3ull
#define F32_OFF 2166136261u
#define F32_PRIME 16777619u

static u32 hash_bytes(const u8 *p, u32 n) { /* stephash.c's: four FNV-1a 64 lanes folded to 32 bits */
    u64 l0 = F64_OFF, l1 = F64_OFF ^ 1, l2 = F64_OFF ^ 2, l3 = F64_OFF ^ 3;
    u32 i = 0;
    for (; i + 32 <= n; i += 32) {
        u64 w0, w1, w2, w3;
        memcpy(&w0, p + i, 8); memcpy(&w1, p + i + 8, 8); memcpy(&w2, p + i + 16, 8); memcpy(&w3, p + i + 24, 8);
        l0 = (l0 ^ w0) * F64_PRIME; l1 = (l1 ^ w1) * F64_PRIME; l2 = (l2 ^ w2) * F64_PRIME; l3 = (l3 ^ w3) * F64_PRIME;
    }
    for (; i + 8 <= n; i += 8) { u64 w; memcpy(&w, p + i, 8); l0 = (l0 ^ w) * F64_PRIME; }
    if (i + 4 <= n) { u32 w; memcpy(&w, p + i, 4); l0 = (l0 ^ w) * F64_PRIME; }
    u32 lanes[8] = {(u32)l0, (u32)(l0 >> 32), (u32)l1, (u32)(l1 >> 32), (u32)l2, (u32)(l2 >> 32), (u32)l3, (u32)(l3 >> 32)};
    u32 h = F32_OFF;
    for (int k = 0; k < 8; k++) h = (h ^ lanes[k]) * F32_PRIME;
    return h;
}

static void pad_fmt(char *b, const DcInput *in) { /* stephash.c's token */
    snprintf(b, 16, "%04X%02X%02X%02X%02X", in->buttons, in->ltrig, in->rtrig, (u8)in->joyx, (u8)in->joyy);
}
static int pad_parse(const char *t, DcInput *in) {
    unsigned b, l, r, x, y;
    if (sscanf(t, "%4x%2x%2x%2x%2x", &b, &l, &r, &x, &y) != 5) return 0;
    in->buttons = (u16)b; in->ltrig = (u8)l; in->rtrig = (u8)r; in->joyx = (s8)(u8)x; in->joyy = (s8)(u8)y;
    return 1;
}

/* ---- the pages of the mask and the benign words -------------------------------------------------------------- */
typedef struct { u32 addr, size; } WMask;
#define MAX_WMASK 32
#define STEPX_WMASK_MAX 64 /* bytes of one watched mask (SA_STEPX_WMASK addr:size) */
static WMask g_wm[MAX_WMASK];
static int g_nwm;
static u8 g_pg_kind[NPAGES];  /* 0: not in the mask, 1: whole page in, 2: in with bytes to zero */
typedef struct { u32 page, off, len; } ZRange;
static ZRange *g_zr;          /* sorted by page */
static u32 g_nzr;
static u32 *g_zr_first;       /* per page: first index into g_zr (kind 2) */
static u32 g_pg_hash[NPAGES], g_pg_prev[NPAGES];
static int g_pg_have;
static u32 g_stack_lo = 0x8C00A000u, g_stack_hi = 0x8C00F400u;

static void zr_add(u32 a, u32 b) { /* zero the guest bytes [a, b) wherever they fall in paged pages */
    while (a < b) {
        u32 page = (a - 0x8C000000u) >> 10, off = (a - 0x8C000000u) & 1023u, n = 1024u - off;
        if (n > b - a) n = b - a;
        if (page < NPAGES) {
            if (!(g_nzr & 255)) g_zr = (ZRange *)host_realloc(g_zr, (g_nzr + 256) * sizeof *g_zr);
            g_zr[g_nzr].page = page; g_zr[g_nzr].off = off; g_zr[g_nzr].len = n;
            g_nzr++;
        }
        a += n;
    }
}
static int zr_cmp(const void *x, const void *y) {
    const ZRange *a = (const ZRange *)x, *b = (const ZRange *)y;
    return a->page != b->page ? (a->page < b->page ? -1 : 1) : (a->off < b->off ? -1 : a->off > b->off);
}

static void pages_setup(void) {
    int nr;
    const StepRegion *r = stephash_regions(&nr);
    static u8 in[NPAGES];
    memset(g_pg_kind, 0, sizeof g_pg_kind);
    for (int i = 0; i < nr; i++) {
        if (r[i].in_mask == 2) { g_stack_lo = r[i].lo; g_stack_hi = r[i].hi; }
        if (r[i].in_mask != 1) continue;
        for (u32 a = r[i].lo & ~1023u; a < r[i].hi; a += 1024u) in[(a - 0x8C000000u) >> 10] = 1;
    }
    /* the bytes of in-mask pages that are outside the mask (a region boundary inside a page) */
    for (int i = 0; i < nr; i++) {
        if (r[i].in_mask == 1) continue;
        u32 lo = r[i].lo, hi = r[i].hi;
        u32 p0 = (lo - 0x8C000000u) >> 10, p1 = (hi - 1 - 0x8C000000u) >> 10;
        if (in[p0]) zr_add(lo, hi < 0x8C000000u + ((p0 + 1) << 10) ? hi : 0x8C000000u + ((p0 + 1) << 10));
        if (p1 != p0 && in[p1]) zr_add(0x8C000000u + (p1 << 10), hi);
    }
    for (int i = 0; i < g_nwm; i++) zr_add(g_wm[i].addr | 0x8C000000u, (g_wm[i].addr | 0x8C000000u) + g_wm[i].size);
    qsort(g_zr, g_nzr, sizeof *g_zr, zr_cmp);
    g_zr_first = (u32 *)calloc(NPAGES, 4);
    for (u32 p = 0; p < NPAGES; p++) g_pg_kind[p] = in[p];
    for (u32 k = g_nzr; k-- > 0;) {
        if (!in[g_zr[k].page]) continue;
        g_pg_kind[g_zr[k].page] = 2;
        g_zr_first[g_zr[k].page] = k;
    }
}

static u32 page_hash(u32 p) {
    const u8 *src = g_ram + (p << 10);
    if (g_pg_kind[p] != 2) return hash_bytes(src, 1024);
    u8 tmp[1024];
    memcpy(tmp, src, 1024);
    for (u32 k = g_zr_first[p]; k < g_nzr && g_zr[k].page == p; k++) memset(tmp + g_zr[k].off, 0, g_zr[k].len);
    return hash_bytes(tmp, 1024);
}

/* ---- switches -------------------------------------------------------------------------------------------------- */
static FILE *g_xf, *g_pf;
static int g_pages_mode = 1; /* 0 none, 1 all, 2 ranges */
typedef struct { u64 a, b; } Range;
static Range *g_rng;
static int g_nrng;
static int g_in_range;
static u64 g_mark_a = 1, g_mark_b = 0;
static u64 g_u1_at = ~0ull, g_interp_at = ~0ull;
typedef struct { u64 n; u32 addr, size, value; } Poke;
static Poke *g_poke;
static int g_npoke;
static u64 *g_shot;
static int g_nshot, g_shot_i;
static int g_shot_armed;
static u64 g_shot_n;
static char g_shot_dir[400] = "build/host";
static void (*g_prev_render)(const PvrFrame *f);
static u64 g_rend_base;
/* polls */
static u64 g_poll_k;
static DcInput *g_lp_pad;    /* the reference's polls, by E point */
static u32 *g_lp_first, *g_lp_cnt;
static u64 g_lp_ne;
static int g_lock_polls;
static u64 g_locked, g_locked_last, g_unlocked;
/* anchors */
typedef struct { u64 ref; u32 st[7]; unsigned nth; } Anchor;
static Anchor *g_anc;
static int g_nanc, g_anc_i, g_anc_prev; /* g_anc_prev: the previous E point had the pending anchor's state */
static unsigned g_anc_cnt;              /* entries into the pending anchor's state since the previous anchor */

static int parse_ranges(const char *s) {
    for (const char *p = s; *p;) {
        char *e;
        u64 a = strtoull(p, &e, 10), b = a;
        if (e == p) return 0;
        if (*e == '-') { p = e + 1; b = strtoull(p, &e, 10); if (e == p) return 0; }
        g_rng = (Range *)host_realloc(g_rng, (size_t)(g_nrng + 1) * sizeof *g_rng);
        g_rng[g_nrng].a = a; g_rng[g_nrng].b = b; g_nrng++;
        p = e;
        while (*p == ',' || *p == ' ') p++;
    }
    return 1;
}

#define LP_MAX_E (1ull << 28) /* E points of a reference log: far above any session's (a field has a few) */
static int load_polls(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    static char line[512];
    u64 cap = 4096, n = 0;
    g_lp_pad = (DcInput *)calloc((size_t)cap, sizeof *g_lp_pad);
    u64 *pe = (u64 *)calloc((size_t)cap, 8);
    u32 *pk = (u32 *)calloc((size_t)cap, 4);
    if (!g_lp_pad || !pe || !pk) { fprintf(stderr, "stepx: out of memory\n"); exit(1); }
    u64 maxe = 0;
    while (fgets(line, sizeof line, f)) {
        if (line[0] != 'M' || line[1] != ' ') continue;
        unsigned long long e, k;
        char tok[32];
        if (sscanf(line + 2, "%llu %llu %31s", &e, &k, tok) != 3) continue;
        if (e >= LP_MAX_E) { fprintf(stderr, "stepx: %s: E point %llu out of range\n", path, e); fclose(f); free(pe); free(pk); return 0; }
        if (n == cap) {
            cap *= 2;
            g_lp_pad = (DcInput *)host_realloc(g_lp_pad, (size_t)cap * sizeof *g_lp_pad);
            pe = (u64 *)host_realloc(pe, (size_t)cap * 8);
            pk = (u32 *)host_realloc(pk, (size_t)cap * 4);
        }
        if (!pad_parse(tok, &g_lp_pad[n])) continue;
        pe[n] = e; pk[n] = (u32)k;
        if (e > maxe) maxe = e;
        n++;
    }
    fclose(f);
    if (!n) { free(pe); free(pk); return 0; }
    g_lp_ne = maxe + 1;
    g_lp_first = (u32 *)calloc((size_t)g_lp_ne, 4);
    g_lp_cnt = (u32 *)calloc((size_t)g_lp_ne, 4);
    if (!g_lp_first || !g_lp_cnt) { fprintf(stderr, "stepx: out of memory\n"); exit(1); }
    for (u64 i = n; i-- > 0;) { g_lp_first[pe[i]] = (u32)i; g_lp_cnt[pe[i]]++; } /* polls are in order: k = 0.. */
    free(pe); free(pk);
    printf("stepx: %llu reference polls over %llu E points from %s\n", (unsigned long long)n, (unsigned long long)g_lp_ne, path);
    return 1;
}

static int parse_anchors(const char *s) {
    for (const char *p = s; *p;) {
        Anchor a;
        unsigned long long ref;
        unsigned m, lv, act, ls, ctrl, p1;
        int ev, used = 0;
        if (sscanf(p, "%llu:%x:%u:%u:%x:%d:%u:%u%n", &ref, &m, &lv, &act, &ls, &ev, &ctrl, &p1, &used) != 8) return 0;
        a.ref = ref; a.st[0] = m; a.st[1] = lv; a.st[2] = act; a.st[3] = ls; a.st[4] = (u32)ev; a.st[5] = ctrl; a.st[6] = p1;
        a.nth = 1;
        if (p[used] == ':') { /* the nth entry into that state (a one-step blip of the same state comes first) */
            int u2 = 0;
            if (sscanf(p + used + 1, "%u%n", &a.nth, &u2) != 1 || !a.nth) return 0;
            used += 1 + u2;
        }
        g_anc = (Anchor *)host_realloc(g_anc, (size_t)(g_nanc + 1) * sizeof *g_anc);
        g_anc[g_nanc++] = a;
        p += used;
        while (*p == ';' || *p == ',' || *p == ' ') p++;
    }
    return 1;
}

static int cmp_u64(const void *a, const void *b) {
    u64 x = *(const u64 *)a, y = *(const u64 *)b;
    return x < y ? -1 : x > y;
}

/* ---- hooks ------------------------------------------------------------------------------------------------------ */
static void shot_hook(const PvrFrame *f) {
    int drawn = 0;
    if (g_shot_armed) {
        g_shot_armed = 0;
        pvr_soft_render(f);
        char p[512];
        snprintf(p, sizeof p, "%s/shot_%llu.ppm", g_shot_dir, (unsigned long long)g_shot_n);
        pvr_soft_dump(p);
        printf("stepx: shot E%llu field %llu -> %s\n", (unsigned long long)g_shot_n, (unsigned long long)dc_stats()->frames, p);
        drawn = 1;
    }
    if (g_prev_render && !(drawn && g_prev_render == pvr_soft_render)) g_prev_render(f);
}

static void poll_hook(DcInput *in) {
    u64 e = stephash_points(), k = g_poll_k++;
    int how = 0;
    if (g_lock_polls) {
        int off;
        DcInput li;
        if (stephash_steplock_mode(&off, &li) == STEPLOCK_PAD) {
            s64 r = (s64)e + stephash_steplock_offset();
            if (r >= 0 && (u64)r < g_lp_ne && g_lp_cnt[r]) {
                u32 c = g_lp_cnt[r];
                *in = g_lp_pad[g_lp_first[r] + (k < c ? k : c - 1)];
                how = k < c ? 1 : 2;
                if (how == 1) g_locked++; else g_locked_last++;
            } else
                g_unlocked++;
        }
    }
    if (g_xf) {
        char pb[16];
        pad_fmt(pb, in);
        fprintf(g_xf, "M %llu %llu %s%s\n", (unsigned long long)e, (unsigned long long)k, pb, how == 1 ? " L" : how == 2 ? " l" : "");
    }
}

static void ext_at(u32 pc, u64 n) {
    const Sh4 *c = &g_cpu;
    u32 st[7] = {sa_rd32(SA_V_GAMEMODE), sa_rd16(SA_V_LEVEL), sa_rd16(SA_V_ACT), sa_rd16(SA_V_LSTATE), sa_rd32(SA_V_EVENT),
                 sa_rd8(SA_V_CTRL), sa_rd8(SA_V_CTRL_P1)};
    /* anchors: the first E point with the anchor's state after one without it */
    if (g_anc_i < g_nanc) {
        int eq = !memcmp(st, g_anc[g_anc_i].st, sizeof st);
        if (eq && !g_anc_prev && ++g_anc_cnt == g_anc[g_anc_i].nth) {
            stephash_steplock_shift((s64)g_anc[g_anc_i].ref - (s64)n);
            printf("stepx: anchor %d: E%llu is the reference's E%llu (d %+lld)\n", g_anc_i, (unsigned long long)n,
                   (unsigned long long)g_anc[g_anc_i].ref, (long long)stephash_steplock_offset());
            g_anc_i++;
            g_anc_cnt = 0;
            eq = g_anc_i < g_nanc && !memcmp(st, g_anc[g_anc_i].st, sizeof st);
        }
        g_anc_prev = eq;
    }
    s64 d = stephash_steplock_offset();
    if (g_xf) {
        u32 ta = dc_ta_ep_take();
        u64 rend = g_rend_base + dc_stats()->renders;
        u32 w = F32_OFF;
        for (u32 p = 0; p < NPAGES; p++) {
            if (!g_pg_kind[p]) continue;
            g_pg_hash[p] = page_hash(p);
            w = (w ^ g_pg_hash[p]) * F32_PRIME;
        }
        /* the live stack, GameFrame's accumulator zeroed (at the step wait: @(8,r15)) */
        u32 sp = c->r[15] & ~3u, lo = sp > g_stack_lo && sp < g_stack_hi ? sp : g_stack_lo;
        static u8 sbuf[0x8000];
        u32 sn = g_stack_hi - lo;
        if (sn > sizeof sbuf) sn = sizeof sbuf;
        memcpy(sbuf, g_ram + (lo & (RAM_SIZE - 1)), sn);
        char acc[12] = "-";
        if (pc == STEPHASH_STEP_WAIT && sp + 8 >= lo && sp + 12 <= lo + sn) {
            u32 v;
            memcpy(&v, sbuf + (sp + 8 - lo), 4);
            snprintf(acc, sizeof acc, "%08X", v);
            memset(sbuf + (sp + 8 - lo), 0, 4);
        }
        u32 sk = hash_bytes(sbuf, sn);
        w = (w ^ sk) * F32_PRIME;
        char bw[400] = "", *bp = bw;
        for (int i = 0; i < g_nwm && bp < bw + sizeof bw - 40; i++) {
            if (i) *bp++ = ',';
            for (u32 o = 0; o < g_wm[i].size && bp < bw + sizeof bw - 10; o += 4) /* 9 characters a word */
                bp += snprintf(bp, (size_t)(bw + sizeof bw - bp), "%s%08X", o ? "." : "", sa_rd32(g_wm[i].addr + o));
        }
        if (!g_nwm) strcpy(bw, "-");
        fprintf(g_xf, "X %llu %u.%u %08X %X %u %u %X %d %u %u %X %08X %08X %llu %08X %08X %s %s %lld\n",
                (unsigned long long)n, (unsigned)dc_stats()->frames, (unsigned)dc_cur_line(), pc, st[0], st[1], st[2],
                st[3], (int)st[4], st[5], st[6], sa_rd32(SA_V_DEMO), sa_rd32(0x8C754E00u), ta, (unsigned long long)rend, w,
                sk, acc, bw, (long long)d);
        /* the page record */
        int want = g_pages_mode == 1;
        if (g_pages_mode == 2) {
            want = 0;
            for (int i = 0; i < g_nrng; i++) if (n >= g_rng[i].a && n <= g_rng[i].b) { want = 1; break; }
        }
        if (g_pf && want) {
            int full = !g_in_range || !g_pg_have;
            u32 cnt = 0;
            for (u32 p = 0; p < NPAGES; p++) if (g_pg_kind[p] && (full || g_pg_hash[p] != g_pg_prev[p])) cnt++;
            u32 hdr[2] = {(u32)n, cnt | (full ? 0x80000000u : 0u)};
            fwrite(hdr, 4, 2, g_pf);
            for (u32 p = 0; p < NPAGES; p++)
                if (g_pg_kind[p] && (full || g_pg_hash[p] != g_pg_prev[p])) {
                    u32 rec[2] = {p, g_pg_hash[p]};
                    fwrite(rec, 4, 2, g_pf);
                }
        }
        g_in_range = want;
        memcpy(g_pg_prev, g_pg_hash, sizeof g_pg_prev);
        g_pg_have = 1;
    }
    if (n >= g_mark_a && n <= g_mark_b)
        printf("mark: E %llu field %llu d %lld\n", (unsigned long long)n, (unsigned long long)dc_stats()->frames, (long long)d);
    /* pictures: listed in the reference's numbering */
    while (g_shot_i < g_nshot && g_shot[g_shot_i] < n + (u64)d) g_shot_i++;
    if (g_shot_i < g_nshot && g_shot[g_shot_i] == n + (u64)d) {
        g_shot_armed = 1;
        g_shot_n = g_shot[g_shot_i++];
    }
    /* test: planted divergences */
    for (int i = 0; i < g_npoke; i++)
        if (g_poke[i].n == n) {
            u32 a = g_poke[i].addr & (RAM_SIZE - 1), v = g_poke[i].value;
            memcpy(g_ram + a, &v, g_poke[i].size);
            printf("stepx: poke E%llu %08X:%u = %X\n", (unsigned long long)n, g_poke[i].addr, g_poke[i].size, v);
        }
    if (n == g_interp_at && g_recomp_enabled) {
        /* exact either way (the gates: interpreter == recompiled); the slice under way finishes on blocks */
        g_recomp_enabled = 0;
        printf("stepx: interpreter from E%llu, field %llu\n", (unsigned long long)n, (unsigned long long)dc_stats()->frames);
    }
    if (n == g_u1_at) {
        /* the U1 mode needs the interpreter (its sync points are PCs inside the wait loops). The slice ends after
         * this E point's instruction (as an idle exit: the rest of the line passes without instructions), so the
         * switch happens at the same instruction whichever engine ran up to here (a block run and its interpreted
         * triage reruns stay identical). */
        g_recomp_enabled = 0;
        irqsync_init(IRQSYNC_DEFER, getenv("SA_IRQ_SYNC_FORCE") ? (u32)strtoul(getenv("SA_IRQ_SYNC_FORCE"), NULL, 10) : 0);
        sh4_stop(&g_cpu);
        printf("stepx: U1 mode (interrupts at sync points, interpreter) from E%llu, field %llu\n", (unsigned long long)n,
               (unsigned long long)dc_stats()->frames);
    }
    g_poll_k = 0;
}

/* ---- the runner's calls ----------------------------------------------------------------------------------------- */
static int g_on;

int stepx_init(void) {
    const char *x = getenv("SA_STEPX"), *lp = getenv("SA_STEPLOCK_POLLS"), *an = getenv("SA_STEPLOCK_ANCHORS"),
               *sh = getenv("SA_STEPSHOT"), *u1 = getenv("SA_STEPX_U1_AT"), *pk = getenv("SA_STEPX_POKE"),
               *mk = getenv("SA_STEPX_MARK"), *ia = getenv("SA_STEPX_INTERP_AT");
    if (!x && !lp && !an && !sh && !u1 && !pk && !mk && !ia) return 0;
    if (!g_stephash_on) { fprintf(stderr, "stepx: SA_STEPX, SA_STEPLOCK_POLLS/ANCHORS, SA_STEPSHOT, SA_STEPX_* need SA_STEPHASH\n"); return -1; }
    if (lp && !getenv("SA_STEPLOCK")) { fprintf(stderr, "stepx: SA_STEPLOCK_POLLS needs SA_STEPLOCK\n"); return -1; }
    /* the benign words */
    const char *wm = getenv("SA_STEPX_WMASK");
    if (!wm) wm = "8C6B67A0:8,8C7A7F30:4";
    if (strcmp(wm, "none") != 0)
        for (const char *p = wm; *p && g_nwm < MAX_WMASK;) {
            char *e;
            u32 a = (u32)strtoul(p, &e, 16), s = 4;
            if (e == p) break;
            if (*e == ':') s = (u32)strtoul(e + 1, &e, 10);
            if (s > STEPX_WMASK_MAX) s = STEPX_WMASK_MAX;
            s = (s + 3) & ~3u;
            g_wm[g_nwm].addr = a | 0x8C000000u; g_wm[g_nwm].size = s ? s : 4; g_nwm++;
            for (p = e; *p == ','; p++) {}
        }
    if (x) {
        if (!(g_xf = fopen(x, "w"))) { fprintf(stderr, "stepx: cannot write %s\n", x); return -1; }
        const char *pm = getenv("SA_STEPX_PAGES");
        if (pm && !strcmp(pm, "0")) g_pages_mode = 0;
        else if (pm && strcmp(pm, "all") != 0) {
            if (!parse_ranges(pm)) { fprintf(stderr, "stepx: SA_STEPX_PAGES: bad ranges %s\n", pm); return -1; }
            g_pages_mode = 2;
        }
        pages_setup();
        if (g_pages_mode) {
            char pp[600];
            snprintf(pp, sizeof pp, "%s.pages", x);
            if (!(g_pf = fopen(pp, "wb"))) { fprintf(stderr, "stepx: cannot write %s\n", pp); return -1; }
            u32 hdr[5] = {0x47505853u /* "SXPG" */, 1, NPAGES, 0x8C000000u, 1024};
            fwrite(hdr, 4, 5, g_pf);
        }
        u32 np = 0;
        for (u32 p = 0; p < NPAGES; p++) np += g_pg_kind[p] != 0;
        fprintf(g_xf, "# stepx 1: X n field.line pc mode lv act ls ev ctrl p1 demo C ta rend W SK acc bw d | M e k pad [L|l] |"
                      " F field pc pr sof1 rend e (docs/FASTCHECK.md)\n");
        fprintf(g_xf, "# pages %u of 1 KiB in the mask, %u zeroed ranges, page records %s\n", np, g_nzr,
                g_pages_mode == 0 ? "off" : g_pages_mode == 1 ? "all" : "in ranges");
        for (int i = 0; i < g_nwm; i++) fprintf(g_xf, "# wmask %08X %u\n", g_wm[i].addr, g_wm[i].size);
        g_state_extra = 1; /* the TA stream hash (dc_ta_ep_take); output only */
        dc_ta_ep_take();
    }
    if (lp) {
        if (!load_polls(lp)) { fprintf(stderr, "stepx: no M lines in %s (a reference SA_STEPX log)\n", lp); return -1; }
        g_lock_polls = 1;
    }
    if (an && !parse_anchors(an)) { fprintf(stderr, "stepx: SA_STEPLOCK_ANCHORS: cannot parse %s\n", an); return -1; }
    if (sh) {
        for (const char *p = sh; *p;) {
            char *e;
            u64 v = strtoull(p, &e, 10);
            if (e == p) break;
            g_shot = (u64 *)host_realloc(g_shot, (size_t)(g_nshot + 1) * 8);
            g_shot[g_nshot++] = v;
            for (p = e; *p == ',' || *p == ' '; p++) {}
        }
        qsort(g_shot, (size_t)g_nshot, 8, cmp_u64);
        if (getenv("SA_STEPSHOT_DIR")) snprintf(g_shot_dir, sizeof g_shot_dir, "%s", getenv("SA_STEPSHOT_DIR"));
        g_prev_render = g_pvr_render_hook;
        g_pvr_render_hook = shot_hook;
    }
    if (u1) g_u1_at = strtoull(u1, NULL, 10);
    if (ia) g_interp_at = strtoull(ia, NULL, 10);
    if (pk) {
        for (const char *p = pk; *p;) {
            Poke q;
            unsigned long long n;
            unsigned a, s, v;
            int used = 0;
            if (sscanf(p, "%llu:%x:%u:%x%n", &n, &a, &s, &v, &used) != 4) { fprintf(stderr, "stepx: SA_STEPX_POKE: %s\n", p); return -1; }
            q.n = n; q.addr = a | 0x8C000000u; q.size = s == 1 || s == 2 ? s : 4; q.value = v;
            g_poke = (Poke *)host_realloc(g_poke, (size_t)(g_npoke + 1) * sizeof *g_poke);
            g_poke[g_npoke++] = q;
            p += used;
            while (*p == ',' || *p == ' ') p++;
        }
    }
    if (mk) {
        unsigned long long a, b;
        if (sscanf(mk, "%llu-%llu", &a, &b) == 2) { g_mark_a = a; g_mark_b = b; }
    }
    g_maple_pad_hook = poll_hook;
    g_stephash_ext = ext_at;
    g_on = 1;
    printf("stepx: on%s%s%s%s%s%s\n", x ? " (log)" : "", g_lock_polls ? " (lock by poll index)" : "", g_nanc ? " (anchors)" : "",
           g_nshot ? " (shots)" : "", u1 ? " (U1 switch)" : "", g_npoke ? " (TEST pokes)" : "");
    return 1;
}

void stepx_field(u32 field) {
    if (!g_on) return;
    u32 r = dc_stats()->renders;
    if (g_xf)
        fprintf(g_xf, "F %u %08X %08X %06X %u %llu\n", field, g_cpu.pc, g_cpu.pr, dc_framebuffer().vram_offset, r,
                (unsigned long long)stephash_points());
    g_rend_base += r;
}

void stepx_close(void) {
    if (!g_on) return;
    if (g_lock_polls)
        printf("stepx: polls locked %llu, given the E point's last poll %llu, not in the reference %llu\n",
               (unsigned long long)g_locked, (unsigned long long)g_locked_last, (unsigned long long)g_unlocked);
    if (g_nanc) printf("stepx: %d of %d anchors met\n", g_anc_i, g_nanc);
    if (g_xf) { fprintf(g_xf, "# end\n"); fclose(g_xf); g_xf = NULL; }
    if (g_pf) { fclose(g_pf); g_pf = NULL; }
    g_stephash_ext = NULL;
    g_maple_pad_hook = NULL;
    if (g_pvr_render_hook == shot_hook) g_pvr_render_hook = g_prev_render;
    g_on = 0;
}

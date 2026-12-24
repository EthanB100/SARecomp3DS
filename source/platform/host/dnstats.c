/* Host-only measurement counters of the Ninja draw natives and the collision list walks (dnstats.h). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "dnstats.h"
#include "core/hw/mem.h"
#include "core/game/sa_vars.h"
#include "core/hw/dc_hw.h"

int g_dn_on;
unsigned g_dn_b;
u64 g_dn[DN_NB][DN_N];
u32 g_dn_hist[4][DN_NB][DN_HMAX + 1];
u32 g_dn_hmax[4][DN_NB];
DnWalk g_dn_walk[4];

static u64 g_dn_fields[DN_NB], g_dn_pics[DN_NB];
static const char *g_dn_path;

/* the six acts of the yardstick: level, act (SADX ids) */
static const int k_dn_acts[6][2] = {{6, 2}, {10, 1}, {4, 2}, {2, 0}, {2, 1}, {5, 0}};
static const char *const k_dn_act_name[DN_NB] = {"other", "SD3", "FE2", "SH3", "WV1", "WV2", "RM1", "-"};

static const char *const k_dn_name[DN_SQ0] = {
    "tx_run", "tx_fused_strips", "tx_fused_verts", "tx_envfused_strips", "tx_envfused_verts", "tx_seg_strips",
    "tx_seg_verts", "tx_segenv_strips", "tx_segenv_verts", "tx_tastrips_ok", "tx_tastrips_fallback", "tx_insns",
    "tr_run", "tr_loopcalls", "tr_loop_ran_fast", "tr_passes", "tr_insns",
    "lt_run", "lt_loopcalls", "lt_loop_ran_fast", "lt_passes", "lt_insns",
    "ms_run", "ms_meshsets", "ms_insns",
    "cw_run", "cw_strips", "cw_tris", "cw_verts", "cw_clipcalls", "cw_dropped", "cw_insns",
    "cl_run", "cl_body", "cl_none_in_front", "cl_edges", "cl_crossings", "cl_outputs", "cl_insns",
    "md_run", "md_entries", "md_insns",
    "txb0_none", "txb1_count_read", "txb2_n_below_2", "txb3_buffer_full", "txb4_slice", "txb5_sq_address",
    "txb6_index_ram", "txb7_uv_ram", "txb8_test_exit", "txb9_last_strip", "tx_runs_without_fuse",
    "tx_entered_at_entry", "tx_entered_at_strip", "tx_entered_at_vert", "tx_entered_other",
    "nofuse_ta_direct_off", "nofuse_qacr", "nofuse_ta_strip_fast_no", "nofuse_colour_window", "nofuse_vbuf_window",
    "nofuse_counter_word"};
static const char *const k_dn_wname[4] = {"gn_listc", "gn_liste", "gn_listd", "g2_walk"};
static const char *const k_dn_witem[DN_WN] = {"runs", "nodes", "entered_at_next", "entered_mid_walk",
                                              "entered_after_test", "exit_found", "exit_end", "exit_cut",
                                              "exit_idle_stop", "back_branches", "runs_with_back",
                                              "first_back_resets", "insns"};

__attribute__((constructor)) static void dn_init(void) {
    const char *p = getenv("SA_DN_STATS");
    if (p && *p) { g_dn_on = 1; g_dn_path = p; }
}

/* ---- the draw natives' second pass: where their store queues point, and who reads that RAM ---- */
int g_dn_site;
int g_dn_cw_opened;
static u32 g_dn_fieldno;

static const char *dn_bname(unsigned k) {
    static char b[64];
    static const char *const cls[4] = {"ta", "ram", "ram_watched", "other"};
    static const char *const site[4] = {"strip", "envstrip", "clipwalk", "clipper"};
    static const char *const fixed[] = {
        "txr_calls", "txr_verts", "txr_jump", "txr_unaligned", "txr_ovl_vbwin", "txr_ovl_colwin", "txr_ovl_index",
        "txr_ovl_uv", "txr_ovl_counter", "txr_ovl_stack", "txr_other_fuse_tests_ok", "txr_feasible_calls",
        "txr_feasible_verts",
        "dma_ch2", "dma_ch2_to_ta_fifo", "dma_ch2_from_ram", "dma_ch2_hits_native_output", "dma_ch2_hit_bytes",
        "dma_ch2_bytes", "nj_ram_bytes", "nj_consumed_age0", "nj_consumed_age1", "nj_consumed_age2",
        "nj_consumed_age3plus", "nj_not_consumed", "nj_registry_full",
        "cws_open", "cws_close_out", "cws_close_end", "cws_split", "cws_len2", "cws_len3_4", "cws_len5_8",
        "cws_len9_16", "cws_len17plus",
        "lt_nonfinite_passes", "lt_nan_positions", "lt_alias_normals_out", "lt_alias_out_out", "lt_alias_lut_out",
        "tx_once_calls", "tx_once_strips", "tx_once_verts", "tx_once_ram_strips",
        "txm_calls", "txm_runs", "txm_strips", "txm_verts", "txm_nok_bit_off", "txm_nok_qacr", "txm_nok_window",
        "txmb0_none", "txmb1_count_read", "txmb2_n_range", "txmb3_unused", "txmb4_slice", "txmb5_sq_address",
        "txmb6_output_ram", "txmb7_list_ram", "txmb8_test_exit", "txmb9_last_strip",
        "cwr_ok", "cwr_nok", "cwr_tries", "cwr_no_reg", "cwr_no_budget", "cwr_no_span", "cwr_runs", "cwr_tris",
        "cwr_verts", "cwrb0_none", "cwrb1_fit_budget_exit", "cwrb2_vertex_out", "cwrb3_strip_end", "cwr_send_each",
        "cwr_send_each_verts", "cwr_send_whole", "cwr_send_whole_verts", "cwr_whole_declined", "cwr_close_noroom",
        "ltc_batches", "ltc_passes", "ltc_recounts", "ltc_nok_sample", "ltc_nok_overlap"};
    if (k <= DN_SQ15) { snprintf(b, sizeof b, "sq_%s_%s", site[(k - DN_SQ0) / 4], cls[(k - DN_SQ0) % 4]); return b; }
    if (k <= DN_TXQ_A7) { snprintf(b, sizeof b, "txq_qacr0_area%u", k - DN_TXQ_A0); return b; }
    if (k == DN_TXQ_SAME) return "txq_qacr1_same_area";
    return fixed[k - DN_TXR_CALLS];
}

/* RAM ranges (offsets in the 16 MB) the natives' store queues wrote, until a channel-2 DMA reads them */
typedef struct { u32 lo, hi, field; unsigned b; } DnIv;
#define DN_IVMAX 65536
static DnIv g_dn_iv[DN_IVMAX];
static unsigned g_dn_niv;

/* the strip submit's call: its RAM output span and what it read */
static struct { int on, n, jump, unal; u32 lo, last; u32 r1, r8; int ram_watch; } g_dn_tx;

static int dn_ovl(u32 a0, u32 a1, u32 b0, u32 b1) { return a0 < b1 && b0 < a1; }

void dn_sq(u32 a) {
    if (!g_dn_on) return;
    const u32 sq = (a >> 5) & 1, area = (sh4_qacr((int)sq) >> 2) & 7;
    const u32 dst = (area << 26) | (a & 0x03FFFFE0u);
    unsigned cl;
    if (area == 4) cl = 0;
    else if (MEM_RAM(dst)) cl = MEM_STORE_FAST(dst) ? 1 : 2;
    else cl = 3;
    DN(DN_SQ0 + 4 * (g_dn_site & 3) + cl);
    if (cl == 1 || cl == 2) {
        const u32 off = dst & (RAM_SIZE - 1);
        DN_ADD(DN_NJ_RAMBYTES, 32);
        if (g_dn_niv && g_dn_iv[g_dn_niv - 1].hi == off && g_dn_iv[g_dn_niv - 1].field == g_dn_fieldno)
            g_dn_iv[g_dn_niv - 1].hi += 32;
        else if (g_dn_niv < DN_IVMAX) g_dn_iv[g_dn_niv++] = (DnIv){off, off + 32, g_dn_fieldno, g_dn_b};
        else DN(DN_NJ_REG_FULL);
        if (g_dn_tx.on && g_dn_site <= 1) {
            if (!g_dn_tx.n) g_dn_tx.lo = off;
            else if (off != g_dn_tx.last + 32) g_dn_tx.jump++;
            if (a & 31) g_dn_tx.unal++;
            if (cl == 2) g_dn_tx.ram_watch++;
            g_dn_tx.last = off;
            g_dn_tx.n++;
        }
    }
}

void dn_tx_begin(const Sh4 *c) {
    if (!g_dn_on) return;
    g_dn_tx.on = 1; g_dn_tx.n = 0; g_dn_tx.jump = 0; g_dn_tx.unal = 0; g_dn_tx.ram_watch = 0;
    (void)c;
    g_dn_tx.r1 = g_dn_tx.r8 = 0;   /* the list pointers: at the first strip head (dn_tx_lists) */
    if (!(((sh4_qacr(0) >> 2) & 7) == 4 && ((sh4_qacr(1) >> 2) & 7) == 4)) {
        DN(DN_TXQ_A0 + ((sh4_qacr(0) >> 2) & 7));
        if (((sh4_qacr(0) >> 2) & 7) == ((sh4_qacr(1) >> 2) & 7)) DN(DN_TXQ_SAME);
    }
}

void dn_tx_lists(const Sh4 *c) {
    if (g_dn_tx.on && !g_dn_tx.r8) { g_dn_tx.r8 = c->r[8]; g_dn_tx.r1 = c->r[1]; }
}

void dn_tx_end(const Sh4 *c) {
    if (!g_dn_on || !g_dn_tx.on) return;
    g_dn_tx.on = 0;
    if (!g_dn_tx.n) return;
    DN(DN_TXR_CALLS);
    DN_ADD(DN_TXR_VERTS, g_dn_tx.n);
    if (g_dn_tx.jump) DN(DN_TXR_JUMP);
    if (g_dn_tx.unal) DN(DN_TXR_UNALIGNED);
    const u32 M = RAM_SIZE - 1, lo = g_dn_tx.lo, hi = g_dn_tx.last + 32;
    /* the windows tx_fuse_ok uses, the lists read in this call, the counter words, the stack word (offsets; a
     * window that wraps the 16 MB is counted as overlapping) */
    const u32 r9 = c->r[9] & M, r3 = c->r[3] & M, g = c->gbr & M, s = c->r[15] & M;
    const u32 i0 = (g_dn_tx.r8 ? g_dn_tx.r8 : c->r[8]) & M, i1 = c->r[8] & M;
    const u32 u0 = (g_dn_tx.r1 ? g_dn_tx.r1 : c->r[1]) & M, u1 = c->r[1] & M;
    int ovl = 0, o;
    o = r9 < 0x80000u || r9 + 0x80000u > RAM_SIZE || dn_ovl(lo, hi, r9 - 0x80000u, r9 + 0x80000u);
    if (o) { DN(DN_TXR_OVL_VB); ovl = 1; }
    o = r3 < 0x20000u || r3 + 0x20000u > RAM_SIZE || dn_ovl(lo, hi, r3 - 0x20000u, r3 + 0x20000u);
    if (o) { DN(DN_TXR_OVL_COL); ovl = 1; }
    if (i1 > i0 ? dn_ovl(lo, hi, i0, i1) : 0) { DN(DN_TXR_OVL_IDX); ovl = 1; }
    if (u1 > u0 ? dn_ovl(lo, hi, u0, u1) : 0) { DN(DN_TXR_OVL_UV); ovl = 1; }
    if (dn_ovl(lo, hi, g + 68u, g + 88u)) { DN(DN_TXR_OVL_CNT); ovl = 1; }
    if (dn_ovl(lo, hi, s - 4u, s + 4u)) { DN(DN_TXR_OVL_STACK); ovl = 1; }
    const u32 clo = c->r[3] - 0x20000u, elo = c->r[9] - 0x80000u, cnt = c->gbr + 68u;
    const int other_ok = MEM_RAM(clo) && (clo & M) <= RAM_SIZE - 0x40000u && MEM_RAM(elo) &&
                         (elo & M) <= RAM_SIZE - 0x100000u && MEM_RAM(cnt) && (cnt & M) <= RAM_SIZE - 20u &&
                         !(cnt & 3u);
    if (other_ok) DN(DN_TXR_OTHEROK);
    if (other_ok && !ovl && !g_dn_tx.jump && !g_dn_tx.unal && !g_dn_tx.ram_watch && hi <= RAM_SIZE) {
        DN(DN_TXR_FEAS);
        DN_ADD(DN_TXR_FEAS_VERTS, g_dn_tx.n);
    }
}

void dn_ch2(u32 src, u32 len, u32 dst) {
    if (!g_dn_on) return;
    DN(DN_DMA_N);
    DN_ADD(DN_DMA_BYTES, len);
    const u32 p = dst & 0x1FFFFFFFu;
    if (p >= 0x10000000u && p < 0x14000000u && !(p & 0x01800000u)) DN(DN_DMA_TA);
    if (!MEM_RAM(src)) return;
    DN(DN_DMA_RAM);
    const u32 lo = src & (RAM_SIZE - 1), hi = lo + len;
    static DnIv tmp[DN_IVMAX];
    u64 hit = 0;
    unsigned j = 0;
    for (unsigned i = 0; i < g_dn_niv; i++) {
        DnIv v = g_dn_iv[i];
        if (dn_ovl(v.lo, v.hi, lo, hi)) {
            const u32 a = v.lo > lo ? v.lo : lo, b = v.hi < hi ? v.hi : hi;
            const u32 age = g_dn_fieldno - v.field;
            hit += b - a;
            DN_ADD(DN_NJ_AGE0 + (age < 3 ? age : 3), b - a);
            if (v.lo < a && j < DN_IVMAX) tmp[j++] = (DnIv){v.lo, a, v.field, v.b};
            if (b < v.hi) v.lo = b; else continue;
        }
        if (j < DN_IVMAX) tmp[j++] = v;
    }
    memcpy(g_dn_iv, tmp, j * sizeof tmp[0]);
    g_dn_niv = j;
    if (hit) { DN(DN_DMA_HIT); DN_ADD(DN_DMA_HITBYTES, hit); }
}

void dn_cw_close(u32 len, int at_end) {
    if (!g_dn_on) return;
    DN(at_end ? DN_CWS_CLOSE_END : DN_CWS_CLOSE_OUT);
    if (!g_dn_cw_opened) DN(DN_CWS_SPLIT);
    g_dn_cw_opened = 0;
    DN(DN_CWS_L0 + (len <= 2 ? 0 : len <= 4 ? 1 : len <= 8 ? 2 : len <= 16 ? 3 : 4));
}

void dn_field(u32 frame, u32 renders) {
    (void)frame;
    if (g_dn_on) {   /* the natives' RAM output not read by a DMA within 8 fields */
        g_dn_fieldno++;
        unsigned j = 0;
        for (unsigned i = 0; i < g_dn_niv; i++) {
            if (g_dn_fieldno - g_dn_iv[i].field > 8) g_dn[g_dn_iv[i].b][DN_NJ_EXPIRED] += g_dn_iv[i].hi - g_dn_iv[i].lo;
            else g_dn_iv[j++] = g_dn_iv[i];
        }
        g_dn_niv = j;
    }
    g_dn_fields[g_dn_b]++;
    g_dn_pics[g_dn_b] += renders;
    unsigned b = 0;
    if (sa_rd32(SA_V_GAMEMODE) == 4 && sa_rd16(SA_V_LSTATE) == 0xF && (s32)sa_rd32(SA_V_EVENT) == -1) {
        const int lv = (int)(s16)sa_rd16(SA_V_LEVEL), act = (int)sa_rd16(SA_V_ACT);
        for (unsigned i = 0; i < 6; i++)
            if (k_dn_acts[i][0] == lv && k_dn_acts[i][1] == act) b = i + 1;
    }
    g_dn_b = b;
}

void dn_close(void) {
    if (!g_dn_on) return;
    for (unsigned i = 0; i < g_dn_niv; i++) g_dn[g_dn_iv[i].b][DN_NJ_EXPIRED] += g_dn_iv[i].hi - g_dn_iv[i].lo;
    g_dn_niv = 0;
    FILE *f = fopen(g_dn_path, "w");
    if (!f) { printf("dnstats: cannot write %s\n", g_dn_path); return; }
    fprintf(f, "item");
    for (unsigned b = 0; b < 7; b++) fprintf(f, ",%s", k_dn_act_name[b]);
    fprintf(f, "\nfields");
    for (unsigned b = 0; b < 7; b++) fprintf(f, ",%llu", (unsigned long long)g_dn_fields[b]);
    fprintf(f, "\npictures");
    for (unsigned b = 0; b < 7; b++) fprintf(f, ",%llu", (unsigned long long)g_dn_pics[b]);
    fprintf(f, "\n");
    for (unsigned k = 0; k < DN_N; k++) {
        if (k < DN_SQ0) fprintf(f, "%s", k_dn_name[k]);
        else if (k < DN_W0) fprintf(f, "%s", dn_bname(k));
        else fprintf(f, "%s_%s", k_dn_wname[(k - DN_W0) / DN_WN], k_dn_witem[(k - DN_W0) % DN_WN]);
        for (unsigned b = 0; b < 7; b++) fprintf(f, ",%llu", (unsigned long long)g_dn[b][k]);
        fprintf(f, "\n");
    }
    for (unsigned w = 0; w < 4; w++) {
        fprintf(f, "%s_max", k_dn_wname[w]);
        for (unsigned b = 0; b < 7; b++) fprintf(f, ",%u", g_dn_hmax[w][b]);
        fprintf(f, "\n");
        for (unsigned h = 0; h <= DN_HMAX; h++) {
            u32 any = 0;
            for (unsigned b = 0; b < 7; b++) any |= g_dn_hist[w][b][h];
            if (!any) continue;
            fprintf(f, "%s_hist_%u", k_dn_wname[w], h);
            for (unsigned b = 0; b < 7; b++) fprintf(f, ",%u", g_dn_hist[w][b][h]);
            fprintf(f, "\n");
        }
    }
    fclose(f);
    printf("dnstats: wrote %s\n", g_dn_path);
}

#pragma once
/* Host-only measurement counters (SA_DN_STATS=file): the seven Ninja draw natives' loops and the four collision list
 * walks, per act of the yardstick. Every use in a core file sits inside
 * #ifndef __3DS__, so no 3DS object changes. main.c sets the bucket once a field (dn_field); the counters go to the
 * bucket of the field they ran in. Bucket 0: anything that is not gameplay of one of the six acts. */
#include "core/sh4.h"

enum {
    DN_TX_RUN, DN_TX_FSTRIP, DN_TX_FVERT, DN_TX_EFSTRIP, DN_TX_EFVERT, DN_TX_SSTRIP, DN_TX_SVERT, DN_TX_SESTRIP,
    DN_TX_SEVERT, DN_TX_TAOK, DN_TX_TAFALL, DN_TX_INSN,
    DN_TR_RUN, DN_TR_LCALL, DN_TR_DECL, DN_TR_PASS, DN_TR_INSN,
    DN_LT_RUN, DN_LT_LCALL, DN_LT_DECL, DN_LT_PASS, DN_LT_INSN,
    DN_MS_RUN, DN_MS_SET, DN_MS_INSN,
    DN_CW_RUN, DN_CW_STRIP, DN_CW_TRI, DN_CW_VTX, DN_CW_CLIP, DN_CW_DROP, DN_CW_INSN,
    DN_CL_RUN, DN_CL_BODY, DN_CL_NONE, DN_CL_EDGE, DN_CL_CROSS, DN_CL_OUT, DN_CL_INSN,
    DN_MD_RUN, DN_MD_ENTRY, DN_MD_INSN,
    /* why a fused strip run ended (the strip after it goes to the segments unless 9): 1 count read, 2 n < 2, 3 the
     * 256-vertex buffer full, 4 the slice, 5 store-queue address, 6 index RAM, 7 UV RAM, 8 test exit, 9 the last strip */
    DN_TXB0, DN_TXB9 = DN_TXB0 + 9, DN_TX_NOFUSE, DN_TXE_ENTRY, DN_TXE_STRIP, DN_TXE_VERT, DN_TXE_OTHER,
    /* why tx_fuse_ok said no (the first failing test): TA direct off, a QACR not area 4, ta_strip_fast() no, the
     * offset-colour window, the vertex-buffer window, the counter word (RAM, alignment, watched) */
    DN_FOK_DIRECT, DN_FOK_QACR, DN_FOK_TAFAST, DN_FOK_COLWIN, DN_FOK_VBWIN, DN_FOK_CNT,
    /* The draw natives' second pass: where the store queues point. DN_SQ0 + 4 * site + class: site 0 strip segments,
     * 1 env strip segments, 2 clip walk, 3 clipper; class 0 TA area, 1 main RAM (fast store), 2 main RAM (watched
     * line), 3 other */
    DN_SQ0, DN_SQ15 = DN_SQ0 + 15,
    /* the QACR0 area when tx_fuse_ok failed on the QACR test (8), and QACR1 the same area */
    DN_TXQ_A0, DN_TXQ_A7 = DN_TXQ_A0 + 7, DN_TXQ_SAME,
    /* strip-submit calls that flushed to RAM: calls, vertices, a flush not at last + 32, an r14 not 32-aligned, the
     * output span overlapping the vertex window, the colour window, the index list read, the UV list read, the
     * counter words (gbr+68..+87), the stack word; the other tx_fuse_ok tests held; every test of a RAM-fused run held
     * (calls, vertices) */
    DN_TXR_CALLS, DN_TXR_VERTS, DN_TXR_JUMP, DN_TXR_UNALIGNED, DN_TXR_OVL_VB, DN_TXR_OVL_COL, DN_TXR_OVL_IDX,
    DN_TXR_OVL_UV, DN_TXR_OVL_CNT, DN_TXR_OVL_STACK, DN_TXR_OTHEROK, DN_TXR_FEAS, DN_TXR_FEAS_VERTS,
    /* the channel-2 DMA: count, to the polygon FIFO, from main RAM, sources overlapping bytes the natives' store
     * queues wrote to RAM (DMAs, bytes); all bytes; the natives' RAM bytes, consumed by a DMA at an age of 0, 1, 2,
     * 3+ fields, never consumed within 8 fields, still pending at the end */
    DN_DMA_N, DN_DMA_TA, DN_DMA_RAM, DN_DMA_HIT, DN_DMA_HITBYTES, DN_DMA_BYTES, DN_NJ_RAMBYTES, DN_NJ_AGE0,
    DN_NJ_AGE3 = DN_NJ_AGE0 + 3, DN_NJ_EXPIRED, DN_NJ_REG_FULL,
    /* the clip walk's strips: opened, closed by a triangle with a vertex out, closed at the strip's end, closed in
     * another native call than the one that opened it; closed strips of 2, 3-4, 5-8, 9-16, 17+ vertices */
    DN_CWS_OPEN, DN_CWS_CLOSE_OUT, DN_CWS_CLOSE_END, DN_CWS_SPLIT, DN_CWS_L0, DN_CWS_L4 = DN_CWS_L0 + 4,
    /* lighting: passes with a non-finite palette position, NaN positions, batches whose normals overlap an output,
     * batches whose two outputs overlap, batches whose LUT overlaps an output */
    DN_LT_NONFIN, DN_LT_NAN, DN_LT_ALIAS_IN, DN_LT_ALIAS_OUT, DN_LT_ALIAS_LUT,
    /* The second pass, the strip submit's RAM sink (NJD_TXRAM): calls whose first strip head chose it, runs (attempts),
     * strips and vertices it wrote; tx_ram_ok's first failing test: the bit off, a QACR not area 3, a window or the
     * counter word; why a run ended (DN_TXMB0 + why, as DN_TXB0: 1 count read, 2 n < 2 or > NJ_RAM_NMAX, 4 the slice,
     * 5 store-queue address, 6 output wraps or holds a watched line, 7 index or UV list, 8 test exit, 9 the last
     * strip) */
    DN_TX_ONCE, DN_TX_OSTRIP, DN_TX_OVERT, DN_TX_ORAM,
    DN_TXM_CALL, DN_TXM_RUN, DN_TXM_STRIP, DN_TXM_VERT, DN_TXM_NOK_BIT, DN_TXM_NOK_QACR, DN_TXM_NOK_WIN,
    DN_TXMB0, DN_TXMB9 = DN_TXMB0 + 9,
    /* The second pass, the clip walk's runs of all-in triangles (NJD_CWRUN): cw_run_ok held / said no; run
     * attempts, those declined at the start (a register: pending, r7, r11, r14), for the vertex budget, for an
     * address span; runs with one triangle or more, their triangles and vertices; why a run ended (DN_CWRB0 + why:
     * 0 none, 1 the fit test, the budget or a test exit, 2 a triangle with a vertex out, 3 the strip's end); sends one
     * by one (calls, vertices), strips sent whole at a close (calls, vertices), whole sends ta_strips declined, closes
     * with no room */
    DN_CWR_OK, DN_CWR_NOK, DN_CWR_TRY, DN_CWR_NO_REG, DN_CWR_NO_BUDGET, DN_CWR_NO_SPAN, DN_CWR_RUN, DN_CWR_TRI,
    DN_CWR_VTX, DN_CWRB0, DN_CWRB3 = DN_CWRB0 + 3, DN_CWR_EACH, DN_CWR_EACHV, DN_CWR_WHOLE, DN_CWR_WHOLEV,
    DN_CWR_WHOLE_DECL, DN_CWR_CLOSE_NOROOM,
    /* The second pass, the lighting's clamp in integer (NJD_LTCLAMP): batches and passes on it, batches recounted
     * (a NaN, an infinity or an overflow among the positions); with the bit on, batches left to the first pass
     * because the boot sample had not held or a batch overlapped */
    DN_LTC_RUN, DN_LTC_PASS, DN_LTC_RECOUNT, DN_LTC_NOK_SAMPLE, DN_LTC_NOK_OVL,
    DN_W0, /* the walks: DN_W0 + DN_WN * w + item, w = 0 gn_listc, 1 gn_liste, 2 gn_listd, 3 g2_walk */
};
enum {
    DN_WRUN, DN_WNODE, DN_WENEXT, DN_WEMID, DN_WERES, DN_WXFOUND, DN_WXEND, DN_WXCUT, DN_WXSTOP, DN_WBACK,
    DN_WFB, DN_WFBRESET, DN_WINSN, DN_WN
};
#define DN_N (DN_W0 + 4 * DN_WN)
#define DN_NB 8
#define DN_HMAX 1024

extern int g_dn_on;
extern unsigned g_dn_b;
extern u64 g_dn[DN_NB][DN_N];
extern u32 g_dn_hist[4][DN_NB][DN_HMAX + 1];
extern u32 g_dn_hmax[4][DN_NB];

#define DN(k) (g_dn[g_dn_b][(k)]++)
#define DN_ADD(k, n) (g_dn[g_dn_b][(k)] += (u64)(n))
#define DN_W(w, i) (g_dn[g_dn_b][DN_W0 + DN_WN * (w) + (i)]++)
#define DN_WADD(w, i, n) (g_dn[g_dn_b][DN_W0 + DN_WN * (w) + (i)] += (u64)(n))

/* One walk run that visited `nodes` nodes (the histogram of nodes a run). */
static inline void dn_walk_nodes(int w, u32 nodes) {
    g_dn_hist[w][g_dn_b][nodes < DN_HMAX ? nodes : DN_HMAX]++;
    if (nodes > g_dn_hmax[w][g_dn_b]) g_dn_hmax[w][g_dn_b] = nodes;
    DN_WADD(w, DN_WNODE, nodes);
}

/* A walk's state between runs, to tell a run that goes on after a cut from a fresh search. */
typedef struct DnWalk { u32 cut_pc, cut_ptr; } DnWalk;
extern DnWalk g_dn_walk[4];

/* A walk's taken backward branch to tgt; cnt counts the run's branches (the first one: does it reset the idle
 * detector? sh4_ops.h idle_check resets when the target or the store count moved, game_native.c cw_reset). */
#define DN_BACK(w, cnt, c, tgt) do { \
    if (!(cnt)++) { \
        DN_W((w), DN_WFB); \
        if ((c)->idle_target != (tgt) || (c)->mem_stores != (c)->idle_stores) DN_W((w), DN_WFBRESET); \
    } \
    DN_W((w), DN_WBACK); \
} while (0)

/* A walk run starts at pc (next_pc: the walk's own continuation entry), its pointer register ptr. */
static inline void dn_walk_enter(int w, u32 pc, u32 next_pc, u32 next_pc2, u32 ptr) {
    if (g_dn_walk[w].cut_pc == pc && g_dn_walk[w].cut_ptr == ptr) DN_W(w, DN_WEMID);
    else if (pc == next_pc || pc == next_pc2) DN_W(w, DN_WENEXT);
}
/* A walk run leaves at pc: x 1 found (g2_walk: to the exact test), 2 the end of the list or the bound, 0 otherwise
 * (a cut: the slice, or nothing fitted); c->stop: the idle detector ended the slice. */
static inline void dn_walk_exit(int w, const Sh4 *c, u32 pc, u32 ptr, u32 nodes, int x, s32 insns) {
    int cut = 0;
    DN_W(w, DN_WRUN);
    dn_walk_nodes(w, nodes);
    DN_WADD(w, DN_WINSN, insns);
    if (c->stop) { DN_W(w, DN_WXSTOP); cut = 1; }
    else if (x == 1) DN_W(w, DN_WXFOUND);
    else if (x == 2) DN_W(w, DN_WXEND);
    else { DN_W(w, DN_WXCUT); cut = 1; }
    g_dn_walk[w].cut_pc = cut ? pc : 0;
    g_dn_walk[w].cut_ptr = ptr;
}

/* The second pass: the store-queue flush of a draw native at a (site g_dn_site), the strip submit's call bracket, the
 * channel-2 DMA (dc_hw.c) */
extern int g_dn_site;
void dn_sq(u32 a);
void dn_tx_begin(const Sh4 *c);
void dn_tx_lists(const Sh4 *c);
void dn_tx_end(const Sh4 *c);
void dn_ch2(u32 src, u32 len, u32 dst);
void dn_cw_close(u32 len, int at_end);
extern int g_dn_cw_opened;

void dn_field(u32 frame, u32 renders);   /* main.c, after every field */
void dn_close(void);                      /* main.c, at the end: writes the file */

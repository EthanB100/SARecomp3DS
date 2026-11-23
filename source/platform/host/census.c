/* The native-port census, host side (core/census.h, docs/design/native-sets.md, tools/research/census_*.py).
 *
 * Everything here is logging: it reads emulated state and writes files, never the other way round.
 * Build with -DSA_CENSUS (tools/research/census_build.sh) and run with SA_CENSUS=dir on the pure interpreter
 * (SA_NO_RECOMP=1 SA_NO_NATIVE=1 SA_NO_IDLE_SKIP=1), where each guest instruction, load and store is seen with
 * its exact PC. Counts are per scene category: movie, cutscene, gameplay, menu, loading, saving (core/game/scene.h;
 * SA_CENSUS_SCENES=map overrides it with a scene map file).
 *
 * Tables are keyed by PC and address (open addressing, entries never move). Output is tab-separated, written at
 * the end of the run (and every 20,000 fields as a checkpoint) into the directory; see cs_close(). The files are
 * game-derived (PCs, code bytes): they stay out of git. */
#ifdef SA_CENSUS
#include "core/census.h"
#include "core/sh4.h"
#include "core/hw/mem.h"
#include "core/hw/dc_hw.h"
#include "core/game/scene.h"
#include "host_env.h"

#include <direct.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NC SC_NCAT   /* 6: movie cutscene gameplay menu loading saving */

int g_cs_on, g_cs_cap, g_cs_tv, g_cs_irq;
u8 cs_xbm[RAM_SIZE >> 4];
u8 cs_linef[RAM_SIZE >> 5];
u32 g_cs_hwcount, g_cs_hlecount;

static int g_cat = SC_LOADING;     /* the category of the field being run */
static u32 g_field = 1;            /* 1-based number of the field being run */
static char g_dir[600];
static u64 g_ins_cat[NC], g_fields_cat[NC], g_last_cycles;

/* ---- tables -------------------------------------------------------------- */

typedef struct { u32 k[4]; } Key;                      /* k[3] has bit 31 set once the entry is in use */
typedef struct { Key key; u64 n[NC]; u32 first, last; } Base;
typedef struct { u32 *idx; u32 icap; u8 **chunks; u32 nchunks, n, esz; const char *name; } Tab;
#define CHUNK 4096

static u32 hash4(u32 a, u32 b, u32 c, u32 d) {
    u32 h = a * 0x9E3779B1u;
    h ^= h >> 15; h = (h + b) * 0x85EBCA6Bu;
    h ^= h >> 13; h = (h + c) * 0xC2B2AE35u;
    h ^= h >> 16; h = (h + d) * 0x27D4EB2Fu;
    h ^= h >> 15;
    return h;
}
static void tab_init(Tab *t, const char *name, u32 esz) {
    memset(t, 0, sizeof *t);
    t->name = name;
    t->esz = (esz + 7) & ~7u;
    t->icap = 1024;
    t->idx = (u32 *)calloc(t->icap, 4);
}
static inline u8 *tab_ent(const Tab *t, u32 id) { return t->chunks[(id - 1) / CHUNK] + (size_t)((id - 1) % CHUNK) * t->esz; }
static void tab_rehash(Tab *t) {
    u32 ncap = t->icap * 2;
    u32 *ni = (u32 *)calloc(ncap, 4);
    for (u32 id = 1; id <= t->n; id++) {
        const Key *k = (const Key *)tab_ent(t, id);
        u32 s = hash4(k->k[0], k->k[1], k->k[2], k->k[3]) & (ncap - 1);
        while (ni[s]) s = (s + 1) & (ncap - 1);
        ni[s] = id;
    }
    free(t->idx);
    t->idx = ni;
    t->icap = ncap;
}
static void *tab_get(Tab *t, u32 k0, u32 k1, u32 k2, u32 k3, int *isnew) {
    k3 |= 0x80000000u;
    u32 s = hash4(k0, k1, k2, k3) & (t->icap - 1);
    for (;;) {
        u32 id = t->idx[s];
        if (!id) break;
        Key *k = (Key *)tab_ent(t, id);
        if (k->k[0] == k0 && k->k[1] == k1 && k->k[2] == k2 && k->k[3] == k3) { if (isnew) *isnew = 0; return k; }
        s = (s + 1) & (t->icap - 1);
    }
    if ((t->n + 1) * 2 > t->icap) { tab_rehash(t); s = hash4(k0, k1, k2, k3) & (t->icap - 1); while (t->idx[s]) s = (s + 1) & (t->icap - 1); }
    if (t->n / CHUNK >= t->nchunks) {
        t->chunks = (u8 **)host_realloc(t->chunks, (t->nchunks + 1) * sizeof(u8 *));
        t->chunks[t->nchunks++] = (u8 *)calloc(CHUNK, t->esz);
    }
    u32 id = ++t->n;
    Key *k = (Key *)tab_ent(t, id);
    k->k[0] = k0; k->k[1] = k1; k->k[2] = k2; k->k[3] = k3;
    t->idx[s] = id;
    if (isnew) *isnew = 1;
    return k;
}
static inline void touch(Base *b) {
    b->n[g_cat]++;
    if (!b->first) b->first = g_field;
    b->last = g_field;
}

/* ---- the tables ---------------------------------------------------------- */

typedef struct { Base b; u32 fcnt, ffield, fmax, vor, vand, vfirst, vlast, vmin, vmax; } Hw;
typedef struct { Base b; u32 amin, amax; } Reg;
typedef struct { Base b; u32 h64, irq; } Call;   /* irq: calls made inside an interrupt handler */
typedef struct { Base b; u32 nt, over, tg[16], tc[16]; } Jmp;
typedef struct { u32 pc, a, sz, v; } LdRec;
typedef struct {
    Base b;
    u64 idle[NC], pure, hw, hle;
    u32 fcnt, ffield, fmax, last_stores, last_hw, last_hle, nld, exits, maxrep, capwin;
    u32 nhwk, hwk[6], nhlk, hlk[4];   /* hardware registers and BIOS calls seen between its passes */
    u64 last_seq;                     /* g_back_seq at its latest pass */
    LdRec ld[8];
} Loop;
typedef struct { Base b; u32 from, to, exp, got; } Ret;
typedef struct { Base b; u64 len; u32 minlen, maxlen, s0, s1; } Dma;
typedef struct { Base b; u32 a; } Tv;

static Tab t_hw, t_reg, t_call, t_jmp, t_loop, t_ret, t_ss, t_cst, t_cad, t_hle, t_irq, t_dma, t_tv, t_sr, t_fp, t_irqw, t_irqr, t_irqs;
static u8 g_irqw_bm[RAM_SIZE >> 5];   /* one bit per word of main RAM: stored to inside an interrupt handler */
static u32 g_irq_resets;
static u32 g_irqstk[8];   /* interrupted PCs of the handlers being run (accepted, not yet rte) */
static int g_irqn;

/* ---- device classification (hardware accesses) --------------------------- */

enum {
    D_RAM, D_SQ, D_CCN, D_UBC, D_BSC, D_DMAC, D_CPG, D_RTC4, D_INTC, D_TMU, D_SCI, D_SCIF, D_UDI, D_P4OTHER, D_CACHEARR,
    D_BIOS, D_FLASH, D_SB, D_MAPLE, D_GDROM, D_GDDMA, D_G2DMA, D_PVRDMA, D_PVR, D_FOG, D_PALETTE, D_HOLLYOTHER, D_EXT,
    D_AICA, D_AICARTC, D_ARAM, D_VRAM64, D_VRAM32, D_TAFIFO, D_TAYUV, D_TATEX64, D_TATEX32, D_UNMAPPED, D_N
};
static const char *const k_dev[D_N] = {
    "RAM", "SQ", "SH4_CCN", "SH4_UBC", "SH4_BSC", "SH4_DMAC", "SH4_CPG", "SH4_RTC", "SH4_INTC", "SH4_TMU", "SH4_SCI",
    "SH4_SCIF", "SH4_UDI", "SH4_OTHER", "CACHE_ARRAY", "BIOS_ROM", "FLASH", "SYSBUS", "MAPLE", "GDROM_ATA", "GD_DMA",
    "G2_DMA", "PVR_DMA", "PVR", "PVR_FOG", "PVR_PALETTE", "HOLLY_OTHER", "G2_EXT", "AICA", "AICA_RTC", "ARAM", "VRAM64",
    "VRAM32", "TA_FIFO", "TA_YUV", "TA_TEX64", "TA_TEX32", "UNMAPPED"
};

/* the device of an address and the address as keyed (exact for registers; a bucket for memory-like areas) */
static int classify(u32 a, u32 wr, u32 *keya) {
    *keya = a;
    if (CS_RAMTOP(a)) { *keya = a & 0xFFFFF000u; return D_RAM; }
    if (a >= 0xE0000000u) {
        if (a < 0xE4000000u) { *keya = 0xE0000000u | (a & 0x20u); return D_SQ; }
        if (a >= 0xFF000000u) {
            switch (a >> 16) {
            case 0xFF00: return D_CCN;
            case 0xFF20: return D_UBC;
            case 0xFF80: case 0xFF90: return D_BSC;
            case 0xFFA0: return D_DMAC;
            case 0xFFC0: return D_CPG;
            case 0xFFC8: return D_RTC4;
            case 0xFFD0: return D_INTC;
            case 0xFFD8: return D_TMU;
            case 0xFFE0: return D_SCI;
            case 0xFFE8: return D_SCIF;
            case 0xFFF0: return D_UDI;
            default: return D_P4OTHER;
            }
        }
        if (a >= 0xF0000000u && a < 0xF8000000u) { *keya = a & 0xFFFFF000u; return D_CACHEARR; }
        return D_P4OTHER;
    }
    u32 p = a & 0x1FFFFFFFu;
    if (p >= 0x1C000000u) return classify(p | 0xE0000000u, wr, keya);   /* area 7 mirrors the on-chip registers */
    *keya = p;
    if (p < 0x00200000u) return D_BIOS;
    if (p < 0x00220000u) return D_FLASH;
    if (p >= 0x005F0000u && p < 0x00600000u) {
        if (p >= 0x005F6800u && p < 0x005F6A00u) return D_SB;
        if (p >= 0x005F6C00u && p < 0x005F6D00u) return D_MAPLE;
        if (p >= 0x005F7000u && p < 0x005F7100u) return D_GDROM;
        if (p >= 0x005F7400u && p < 0x005F7500u) return D_GDDMA;
        if (p >= 0x005F7800u && p < 0x005F7900u) return D_G2DMA;
        if (p >= 0x005F7C00u && p < 0x005F7D00u) return D_PVRDMA;
        if (p >= 0x005F8200u && p < 0x005F8400u) return D_FOG;
        if (p >= 0x005F8000u && p < 0x005F9000u) return D_PVR;
        if (p >= 0x005F9000u && p < 0x005FA000u) return D_PALETTE;
        return D_HOLLYOTHER;
    }
    if (p >= 0x00600000u && p < 0x00700000u) return D_EXT;
    if (p >= 0x00710000u && p < 0x00710010u) return D_AICARTC;
    if (p >= 0x00700000u && p < 0x00800000u) return D_AICA;
    if (p >= 0x00800000u && p < 0x01000000u) { *keya = wr ? (p & ~0xFFu) : (p & ~3u); return D_ARAM; }
    if (p >= 0x04000000u && p < 0x05000000u) { *keya = p & ~0xFFFu; return D_VRAM64; }
    if (p >= 0x05000000u && p < 0x08000000u) { *keya = p & ~0xFFFu; return D_VRAM32; }
    if (p >= 0x10000000u && p < 0x10800000u) { *keya = p & ~0xFFFu; return D_TAFIFO; }
    if (p >= 0x10800000u && p < 0x11000000u) { *keya = p & ~0xFFFu; return D_TAYUV; }
    if (p >= 0x11000000u && p < 0x12000000u) { *keya = p & ~0xFFFu; return D_TATEX64; }
    if (p >= 0x12000000u && p < 0x14000000u) { *keya = p & ~0xFFFu; return D_TATEX32; }
    return D_UNMAPPED;
}

/* a timer-like read: the next stores of its value are logged (a heuristic for "where the time goes") */
static u32 g_tv_val, g_tv_pc, g_tv_keya, g_tv_slice;
static int g_tv_aram;
static u32 g_tv_seen[64];
static int g_ntv;
static int is_timer_read(int dev, u32 keya) {
    if (dev == D_TMU) return keya == 0xFFD8000Cu || keya == 0xFFD80018u || keya == 0xFFD80024u;
    if (dev == D_AICARTC || dev == D_RTC4) return 1;
    if (dev == D_ARAM) return 1;   /* the sound driver's status words and clock */
    if (dev == D_PVR) return keya == 0x005F810Cu;   /* SPG_STATUS */
    return 0;
}

static u32 g_hw_ring[4], g_hw_ri;   /* the latest hardware registers read, and BIOS calls made (stub << 16 | function) */
static u32 g_hl_ring[4], g_hl_ri;

static void hw_access(u32 pc, u32 a, u32 sz, u32 v, int wr, u32 flag) {
    u32 keya;
    int dev = classify(a, (u32)wr, &keya);
    int isnew;
    Hw *e = (Hw *)tab_get(&t_hw, pc, keya, (u32)wr | sz << 1 | flag << 7 | (u32)dev << 8, 0, &isnew);
    touch(&e->b);
    if (e->ffield != g_field) { if (e->fcnt > e->fmax) e->fmax = e->fcnt; e->fcnt = 0; e->ffield = g_field; }
    e->fcnt++;
    if (isnew) { e->vand = 0xFFFFFFFFu; e->vmin = e->vmax = e->vfirst = v; }
    e->vor |= v; e->vand &= v; e->vlast = v;
    if (v < e->vmin) e->vmin = v;
    if (v > e->vmax) e->vmax = v;
    if (!wr) {
        if (!g_cs_irq) {   /* a loop's own reads: not the interrupt handlers that run between its passes */
            g_cs_hwcount++;
            g_hw_ring[g_hw_ri++ & 3] = keya;
        }
        if (is_timer_read(dev, keya)) {
            g_cs_tv = 1; g_tv_val = v; g_tv_pc = pc; g_tv_keya = keya; g_tv_slice = (u32)g_cpu.slice_left; g_tv_aram = dev == D_ARAM;
        }
    }
}

/* ---- watched regions (the draw scratch) ----------------------------------- */

typedef struct { char name[16]; u32 lo, hi; } Region;   /* main-RAM offsets */
static Region g_regs[128];
static int g_nregs;
static u8 g_line_reg[(RAM_SIZE >> 5) * 3];   /* per 32-byte line: up to three region ids + 1 */

static void add_region(const char *name, u32 addr, u32 size) {
    if (g_nregs >= 127 || !size) return;
    int id = g_nregs++;
    Region *r = &g_regs[id];
    snprintf(r->name, sizeof r->name, "%s", name);
    r->lo = addr & 0xFFFFFFu;
    r->hi = r->lo + size;
    if (r->hi > RAM_SIZE) r->hi = RAM_SIZE;
    for (u32 l = r->lo >> 5; l <= (r->hi - 1) >> 5; l++) {
        for (int k = 0; k < 3; k++) if (!g_line_reg[l * 3 + (u32)k]) { g_line_reg[l * 3 + (u32)k] = (u8)(id + 1); break; }
        cs_linef[l] |= 1;
    }
}

static void region_hit(u32 pc, u32 off, u32 sz, int wr, u32 v) {
    (void)v;
    const u8 *sl = &g_line_reg[(off >> 5) * 3];
    for (int k = 0; k < 3 && sl[k]; k++) {
        int i = sl[k] - 1;
        const Region *r = &g_regs[i];
        if (off < r->hi && off + sz > r->lo) {
            int isnew;
            Reg *e = (Reg *)tab_get(&t_reg, pc, (u32)i, (u32)wr | sz << 1, 0, &isnew);
            touch(&e->b);
            if (isnew) e->amin = e->amax = off;
            if (off < e->amin) e->amin = off;
            if (off + sz - 1 > e->amax) e->amax = off + sz - 1;
        }
    }
}

/* ---- code pages: executed halfwords, generations, overwrites -------------- */

typedef struct Snap {
    u32 page, first, last, next;      /* page: main-RAM offset >> 12; next: older snapshot of the page (id) */
    u8 data[4096];                    /* the page when first executed in; executed halfwords refreshed on each first execution */
    u8 mask[256];                     /* executed halfwords of this generation */
} Snap;
static Snap **g_snaps;
static u32 g_nsnaps, g_capsnaps;
static u32 pg_cur[4096], pg_head[4096], pg_ver[4096];
static u8 pg_stale[4096];
static FILE *f_chg;                    /* codechg.tsv: events as they happen */
static u32 g_chg_lines;

static void chg_log(const char *what, u32 page, u32 a, u32 b, u32 c) {
    if (!f_chg || g_chg_lines > 400000) return;
    g_chg_lines++;
    fprintf(f_chg, "%u\t%s\t%06X\t%u\t%u\t%u\t%u\t%08X\n", g_field, what, page << 12, a, b, c, (unsigned)g_cat, g_cpu.cur_pc);
}

static void fold(u32 p, Snap *s) {
    const u8 *x = cs_xbm + p * 256;
    for (int i = 0; i < 256; i++) s->mask[i] |= x[i];
}

static int matches_at_mask(const Snap *s, const u8 *ram) {
    for (int i = 0; i < 256; i++) {
        u8 m = s->mask[i];
        while (m) {
            int b = __builtin_ctz(m);
            m &= m - 1;
            u32 o = ((u32)i * 8 + (u32)b) * 2;
            if (s->data[o] != ram[o] || s->data[o + 1] != ram[o + 1]) return 0;
        }
    }
    return 1;
}

static void resync(u32 p) {
    const u8 *ram = g_ram_arr + (size_t)p * 4096;
    u32 cur = pg_cur[p];
    if (cur) {
        Snap *s = g_snaps[cur - 1];
        fold(p, s);
        if (matches_at_mask(s, ram)) {   /* the same code: bring back the executed bits an overwrite cleared */
            memcpy(cs_xbm + p * 256, s->mask, 256);
            pg_stale[p] = 0;
            return;
        }
        s->last = g_field;
    }
    for (u32 id = pg_head[p]; id; id = g_snaps[id - 1]->next) {
        if (id != cur && memcmp(g_snaps[id - 1]->data, ram, 4096) == 0) {   /* an earlier generation comes back */
            Snap *s = g_snaps[id - 1];
            pg_cur[p] = id;
            memcpy(cs_xbm + p * 256, s->mask, 256);
            pg_stale[p] = 0;
            pg_ver[p]++;
            chg_log("back", p, cur, id, 0);
            return;
        }
    }
    if (g_nsnaps == g_capsnaps) {
        g_capsnaps = g_capsnaps ? g_capsnaps * 2 : 1024;
        g_snaps = (Snap **)host_realloc(g_snaps, g_capsnaps * sizeof(Snap *));
    }
    Snap *s = (Snap *)calloc(1, sizeof(Snap));
    memcpy(s->data, ram, 4096);
    s->page = p;
    s->first = s->last = g_field;
    s->next = pg_head[p];
    g_snaps[g_nsnaps++] = s;
    pg_head[p] = g_nsnaps;
    pg_cur[p] = g_nsnaps;
    memset(cs_xbm + p * 256, 0, 256);
    pg_stale[p] = 0;
    pg_ver[p]++;
    chg_log(cur ? "new" : "first", p, cur, g_nsnaps, 0);
}

void cs_exec_new(u32 pc) {
    u32 off = pc & 0xFFFFFFu, p = off >> 12;
    if (!pg_cur[p] || pg_stale[p]) resync(p);
    if ((cs_xbm[off >> 4] >> ((off >> 1) & 7)) & 1) return;   /* resync restored it */
    cs_xbm[off >> 4] |= (u8)(1u << ((off >> 1) & 7));
    cs_linef[off >> 5] |= 2;
    Snap *s = g_snaps[pg_cur[p] - 1];
    memcpy(s->data + (off & 0xFFE), g_ram_arr + (off & ~1u), 2);
}

/* a write over [off, off+len) of main RAM: executed halfwords in it are no longer known code */
static u32 overwrite_range(u32 off, u32 len, const char *why) {
    u32 hit = 0;
    u32 end = off + len;
    if (end > RAM_SIZE) end = RAM_SIZE;
    for (u32 p = off >> 12; p <= (end - 1) >> 12 && p < 4096; p++) {
        if (!pg_cur[p]) continue;
        u32 lo = p << 12 > off ? 0 : off & 0xFFF, hi = (p + 1) << 12 < end ? 4096 : ((end - 1) & 0xFFF) + 1;
        u32 any = 0;
        for (u32 h = lo >> 1; h <= (hi - 1) >> 1; h++) {
            u32 idx = p * 2048 + h;
            if ((cs_xbm[idx >> 3] >> (idx & 7)) & 1) { any++; }
        }
        if (!any) continue;
        Snap *s = g_snaps[pg_cur[p] - 1];
        fold(p, s);
        for (u32 h = lo >> 1; h <= (hi - 1) >> 1; h++) {
            u32 idx = p * 2048 + h;
            cs_xbm[idx >> 3] &= (u8)~(1u << (idx & 7));
        }
        int was_stale = pg_stale[p];
        pg_stale[p] = 1;
        pg_ver[p]++;
        hit += any;
        if (!was_stale) chg_log(why, p, lo, hi - lo, any);   /* once per page until it is executed in again */
    }
    return hit;
}

void cs_ramw(u32 off, u32 len) {
    Dma *e = (Dma *)tab_get(&t_dma, CS_DMA_RAMW, g_cpu.cur_pc, 0, 0, NULL);
    touch(&e->b);
    e->len += len;
    if (!e->minlen || len < e->minlen) e->minlen = len;
    if (len > e->maxlen) e->maxlen = len;
    overwrite_range(off, len, "ramw");
}

static void code_store(u32 pc, u32 off, u32 sz, u32 v) {
    int any = 0;
    for (u32 h = off >> 1; h <= (off + sz - 1) >> 1; h++) if ((cs_xbm[h >> 3] >> (h & 7)) & 1) any = 1;
    if (!any) return;
    int changed = memcmp(g_ram_arr + off, &v, sz) != 0;
    Base *e = (Base *)tab_get(&t_cst, pc, off & ~31u, (u32)changed, 0, NULL);
    touch(e);
    if (changed) overwrite_range(off, sz, "store");
}

/* ---- loops, polls and the idle detector ------------------------------------ */

static u32 g_cap_branch, g_cap_target, g_cap_n, g_cap_cnt[16], g_cap_max;
static LdRec g_cap[16];
static Loop *g_cap_loop, *g_cur_loop;   /* the loop being captured; the loop of the latest backward branch */

typedef struct { u32 pc, target; Loop *e; } LoopC;
static LoopC g_lc[4096];

/* A capture window (from the idle detector's snapshot on) ends: how often the same load repeated says whether the
 * loop re-reads one address (a poll) or walks through memory (a search or a copy) */
static void cap_fold(void) {
    if (g_cap_loop) {
        if (g_cap_max > g_cap_loop->maxrep) g_cap_loop->maxrep = g_cap_max;
        g_cap_loop->capwin++;
    }
    g_cap_loop = NULL;
}

static u64 g_back_seq;   /* every backward branch counts one: a loop's pass belongs to the same visit when few others came between */

void cs_back(u32 branch_pc, u32 target) {
    LoopC *c = &g_lc[(branch_pc >> 1) & 4095];
    Loop *e;
    if (c->pc == branch_pc && c->target == target) e = c->e;
    else {
        e = (Loop *)tab_get(&t_loop, branch_pc, target, 0, 0, NULL);
        c->pc = branch_pc; c->target = target; c->e = e;
    }
    g_back_seq++;
    int cont = e->last_seq && g_back_seq - e->last_seq <= 32;   /* not the first pass of a visit: what happened since the last pass belongs to the loop */
    e->last_seq = g_back_seq;
    g_cur_loop = e;
    touch(&e->b);
    if (e->ffield != g_field) { if (e->fcnt > e->fmax) e->fmax = e->fcnt; e->fcnt = 0; e->ffield = g_field; }
    e->fcnt++;
    if (cont) {
        if (e->last_stores == g_cpu.mem_stores) e->pure++;
        if (e->last_hw != g_cs_hwcount) {
            e->hw++;
            u32 nn = g_cs_hwcount - e->last_hw;
            for (u32 k = 0; k < nn && k < 4; k++) {
                u32 key = g_hw_ring[(g_hw_ri - 1 - k) & 3];
                u32 j;
                for (j = 0; j < e->nhwk; j++) if (e->hwk[j] == key) break;
                if (j == e->nhwk && e->nhwk < 6) e->hwk[e->nhwk++] = key;
            }
        }
        if (e->last_hle != g_cs_hlecount) {
            e->hle++;
            u32 nn = g_cs_hlecount - e->last_hle;
            for (u32 k = 0; k < nn && k < 4; k++) {
                u32 key = g_hl_ring[(g_hl_ri - 1 - k) & 3];
                u32 j;
                for (j = 0; j < e->nhlk; j++) if (e->hlk[j] == key) break;
                if (j == e->nhlk && e->nhlk < 4) e->hlk[e->nhlk++] = key;
            }
        }
    }
    e->last_stores = g_cpu.mem_stores;
    e->last_hw = g_cs_hwcount;
    e->last_hle = g_cs_hlecount;
    if (g_cs_cap && target != g_cap_target) { cap_fold(); g_cs_cap = 0; }
}

void cs_idle_arm(u32 branch_pc, u32 target) {
    if (g_cs_cap) cap_fold();
    g_cs_cap = 1;
    g_cap_branch = branch_pc;
    g_cap_target = target;
    g_cap_n = 0;
    g_cap_max = 0;
    g_cap_loop = g_cur_loop;
}

void cs_idle_exit(u32 branch_pc, u32 target) {
    Loop *e = (Loop *)tab_get(&t_loop, branch_pc, target, 0, 0, NULL);
    e->idle[g_cat]++;
    e->exits++;
    if (g_cs_cap && g_cap_branch == branch_pc && g_cap_target == target) {
        for (u32 i = 0; i < g_cap_n; i++) {
            u32 j;
            for (j = 0; j < e->nld; j++) if (e->ld[j].pc == g_cap[i].pc && e->ld[j].a == g_cap[i].a && e->ld[j].sz == g_cap[i].sz) break;
            if (j == e->nld && e->nld < 8) e->ld[e->nld++] = g_cap[i];
            else if (j < e->nld) e->ld[j].v = g_cap[i].v;
        }
        cap_fold();
    }
    g_cs_cap = 0;
}

static void cap_load(u32 pc, u32 a, u32 sz, u32 v) {
    for (u32 i = 0; i < g_cap_n; i++)
        if (g_cap[i].pc == pc && g_cap[i].a == a && g_cap[i].sz == sz) {
            g_cap[i].v = v;
            if (++g_cap_cnt[i] > g_cap_max) g_cap_max = g_cap_cnt[i];
            return;
        }
    if (g_cap_n < 16) {
        g_cap[g_cap_n].pc = pc; g_cap[g_cap_n].a = a; g_cap[g_cap_n].sz = sz; g_cap[g_cap_n].v = v;
        g_cap_cnt[g_cap_n] = 1;
        if (g_cap_max < 1) g_cap_max = 1;
        g_cap_n++;
    }
}

/* ---- loads and stores ------------------------------------------------------ */

void cs_ld_slow(u32 a, u32 sz, u32 v) {
    u32 pc = g_cpu.cur_pc;
    if (g_cs_cap) cap_load(pc, a, sz, v);
    if (!CS_RAMTOP(a)) { hw_access(pc, a, sz, v, 0, 0); return; }
    u32 off = a & 0xFFFFFFu;
    u8 f = cs_linef[off >> 5];
    if (f & 1) region_hit(pc, off, sz, 0, v);
    if ((f & 4) && ((g_irqw_bm[off >> 5] >> ((off >> 2) & 7)) & 1))   /* a variable an interrupt handler sets */
        touch((Base *)tab_get(&t_irqr, pc, off & ~3u, g_irqn > 0 ? 1u : 0u, 0, NULL));
    if (f & 2) {   /* code read as data: a halfword that was executed */
        int any = 0;
        for (u32 h = off >> 1; h <= (off + sz - 1) >> 1; h++) if ((cs_xbm[h >> 3] >> (h & 7)) & 1) any = 1;
        if (any) touch((Base *)tab_get(&t_cad, pc, off & ~15u, sz, 0, NULL));
    }
}

void cs_st_slow(u32 a, u32 sz, u32 v) {
    u32 pc = g_cpu.cur_pc;
    if (g_cs_tv) {
        if ((u32)(g_tv_slice - (u32)g_cpu.slice_left) > 64u) g_cs_tv = 0;
        else {
            u32 mask = sz == 4 ? 0xFFFFFFFFu : sz == 2 ? 0xFFFFu : 0xFFu;
            if ((v & mask) == (g_tv_val & mask) && (g_tv_val > 0xFFu || (g_tv_aram && g_tv_val))) {
                Tv *e = (Tv *)tab_get(&t_tv, pc, g_tv_pc, g_tv_keya, 0, NULL);
                touch(&e->b);
                e->a = a;
                /* watch the variable that now holds a time or sound-status value: its readers are what time feeds */
                if (CS_RAMTOP(a) && (a - (g_cpu.r[15] - 0x400u)) >= 0x2000u && g_ntv < 60 && !(cs_linef[(a & 0xFFFFFFu) >> 5] & 2)) {
                    u32 w = a & 0xFFFFFCu;
                    int k;
                    for (k = 0; k < g_ntv; k++) if (g_tv_seen[k] == w) break;
                    if (k == g_ntv) {
                        char nm[16];
                        snprintf(nm, sizeof nm, "tv_%06X", w);
                        g_tv_seen[g_ntv++] = w;
                        add_region(nm, w, 4);
                    }
                }
            }
        }
    }
    if (!CS_RAMTOP(a)) { hw_access(pc, a, sz, v, 1, 0); return; }
    u32 off = a & 0xFFFFFFu;
    /* a store inside an interrupt handler: the variable is one the main code may poll (stack slots near r15 are not) */
    if (g_cs_irq && (a - (g_cpu.r[15] - 0x400u)) >= 0x2000u) {
        for (u32 w = off >> 2; w <= (off + sz - 1) >> 2; w++) {
            g_irqw_bm[w >> 3] |= (u8)(1u << (w & 7));
            cs_linef[(w << 2) >> 5] |= 4;
            touch((Base *)tab_get(&t_irqw, pc, w << 2, 0, 0, NULL));
        }
    }
    u8 f = cs_linef[off >> 5];
    if (f & 1) region_hit(pc, off, sz, 1, v);
    if (f & 2) code_store(pc, off, sz, v);
}

void cs_pref(u32 a) {
    u32 sq = (a >> 5) & 1;
    u32 dst = (((sh4_qacr((int)sq) >> 2) & 7) << 26) | (a & 0x03FFFFE0u);
    hw_access(g_cpu.cur_pc, dst, 32, 0, 1, 1);
}

/* ---- calls, jumps, returns, stacks ----------------------------------------- */

typedef struct { u32 target, h, v0, v1, ok; } CCache;
static CCache g_cc[16384];

static u32 callee_hash(u32 target) {
    if (!CS_RAMTOP(target)) return 0;
    u32 off = target & 0xFFFFFFu;
    u32 p0 = off >> 12, p1 = ((off + 63) & 0xFFFFFFu) >> 12;
    CCache *c = &g_cc[(off >> 1) & 16383];
    if (c->ok && c->target == target && c->v0 == pg_ver[p0] && c->v1 == pg_ver[p1]) return c->h;
    u32 h = 2166136261u;
    u32 n = off + 64 <= RAM_SIZE ? 64 : RAM_SIZE - off;
    for (u32 i = 0; i < n; i++) h = (h ^ g_ram_arr[off + i]) * 16777619u;
    c->ok = 1; c->target = target; c->h = h; c->v0 = pg_ver[p0]; c->v1 = pg_ver[p1];
    return h;
}

typedef struct { u32 region; int n, resynced; u32 ret[256]; } Shadow;
static Shadow g_sh[16];
static int g_nsh;

static Shadow *shadow_for(u32 r15) {
    u32 reg = r15 >> 16;
    for (int i = 0; i < g_nsh; i++) if (g_sh[i].region == reg) return &g_sh[i];
    Shadow *s;
    if (g_nsh < 16) s = &g_sh[g_nsh++];
    else s = &g_sh[reg & 15];
    s->region = reg;
    s->n = 0;
    s->resynced = 0;
    return s;
}

static u32 g_ss_r15, g_ss_pc;
static int g_ss_have;
static void ss_check(u32 pc, int kind) {
    u32 r = g_cpu.r[15];
    if (g_ss_have && (r - g_ss_r15 + 0x10000u) > 0x20000u) {
        Ret *e = (Ret *)tab_get(&t_ss, g_ss_pc, pc, (u32)kind, 0, NULL);
        touch(&e->b);
        e->from = g_ss_r15; e->to = r;
    }
    g_ss_r15 = r; g_ss_pc = pc; g_ss_have = 1;
}

void cs_call(int kind, u32 pc, u32 target) {
    u32 h = callee_hash(target);
    Call *e = (Call *)tab_get(&t_call, pc, target, (u32)kind, h & 0x7FFFFFFFu, NULL);
    touch(&e->b);
    e->h64 = h;
    if (g_cs_irq) e->irq++;
    Shadow *s = shadow_for(g_cpu.r[15]);
    if (s->n < 256) s->ret[s->n++] = pc + 4;
    ss_check(pc, kind);
}

void cs_jump(int kind, u32 pc, u32 target) {
    Jmp *e = (Jmp *)tab_get(&t_jmp, pc, (u32)kind, 0, 0, NULL);
    touch(&e->b);
    u32 i;
    for (i = 0; i < e->nt; i++) if (e->tg[i] == target) break;
    if (i < e->nt) e->tc[i]++;
    else if (e->nt < 16) { e->tg[e->nt] = target; e->tc[e->nt] = 1; e->nt++; }
    else e->over++;
    ss_check(pc, kind);
}

/* return kinds in the table: 0 unwind (the target is deeper in the call stack), 1 mismatch, 2 empty stack,
 * 3 rte without an accepted interrupt, 4 rte to another place than the interrupted one */
void cs_ret(int kind, u32 pc, u32 target) {
    int bad = -1;
    u32 expect = 0;
    if (kind == CS_RTS) {
        Shadow *s = shadow_for(g_cpu.r[15]);
        if (s->n > 0 && s->ret[s->n - 1] == target) s->n--;
        else {
            int found = -1;
            for (int i = s->n - 2; i >= 0; i--) if (s->ret[i] == target) { found = i; break; }
            if (found >= 0) { expect = s->ret[s->n - 1]; s->n = found; bad = 0; }
            else if (s->n == 0) { if (!s->resynced) bad = 2; }   /* after a resume the frames above it are unknown: quiet */
            else { expect = s->ret[s->n - 1]; bad = 1; s->n = 0; s->resynced = 1; }   /* a saved context is resumed (longjmp, thread switch) */
        }
    } else {
        if (g_irqn > 0) { g_irqn--; g_cs_irq = g_irqn > 0; if (g_irqstk[g_irqn] != target) { bad = 4; expect = g_irqstk[g_irqn]; } }
        else bad = 3;
    }
    if (bad >= 0) {
        Ret *e = (Ret *)tab_get(&t_ret, pc, (u32)bad, 0, 0, NULL);
        touch(&e->b);
        e->exp = expect; e->got = target;
    }
    ss_check(pc, kind);
}

/* SR changes of IMASK / BL / MD / RB (where the game masks interrupts and switches banks) and FPSCR changes of
 * RM / DN / PR / SZ / FR (where it changes the float mode) */
void cs_sr(u32 old, u32 v) {
    const u32 m = SR_IMASK | SR_BL | SR_MD | SR_RB;
    if (((old ^ v) & m) == 0) return;
    touch((Base *)tab_get(&t_sr, g_cpu.cur_pc, old & m, v & m, 0, NULL));
}
void cs_fpscr(u32 old, u32 v) {
    const u32 m = FPSCR_RM | FPSCR_DN | FPSCR_PR | FPSCR_SZ | FPSCR_FR;
    if (((old ^ v) & m) == 0) return;
    touch((Base *)tab_get(&t_fp, g_cpu.cur_pc, old & m, v & m, 0, NULL));
}

void cs_misc(int kind, u32 arg) {   /* trapa, cache operations, ldtlb, sleep: in the hle table as stubs 1-4 */
    touch((Base *)tab_get(&t_hle, (u32)kind, arg, g_cpu.cur_pc, 0, NULL));
}

void cs_irq(u32 evt, u32 spc) {
    Base *e = (Base *)tab_get(&t_irq, evt, spc, 0, 0, NULL);
    touch(e);
    /* what Holly had pending when the interrupt was accepted (SB_ISTNRM: render done, vblank in/out, hblank, DMA ends...) */
    touch((Base *)tab_get(&t_irqs, evt, holly_read(0x005F6900u, 4), holly_read(0x005F6908u, 4) != 0, 0, NULL));
    if (g_irqn < 8) g_irqstk[g_irqn++] = spc;
    g_cs_irq = 1;
}

void cs_hle(u32 stub) {
    u32 fn = g_cpu.r[7] | ((s32)g_cpu.r[6] == -1 ? 0x100u : 0);
    u32 k3 = (stub == 0x8C001160u && fn == 0) ? (g_cpu.r[4] & 0xFFFFu) : 0;
    Base *e = (Base *)tab_get(&t_hle, stub, fn, g_cpu.pr, k3, NULL);
    touch(e);
    if (!g_cs_irq) {
        g_cs_hlecount++;
        g_hl_ring[g_hl_ri++ & 3] = (stub << 16) | (fn & 0xFF) | (k3 << 8 & 0xFF00);
    }
}

static FILE *f_gd;
static u32 g_gd_lines;
static int g_nmaple;
void cs_dma(int kind, u32 dst, u32 src, u32 len) {
    if (kind == CS_DMA_MAPLE && CS_RAMTOP(dst)) {   /* where the game finds the pad: watch the receive buffer too */
        u32 off = dst & 0xFFFFFFu;
        int known = 0;
        for (int i = 0; i < g_nregs; i++) if (!strncmp(g_regs[i].name, "maple_rx", 8) && off >= g_regs[i].lo && off < g_regs[i].hi) known = 1;
        if (!known && g_nmaple < 16) {
            char nm[16];
            snprintf(nm, sizeof nm, "maple_rx%d", g_nmaple++);
            add_region(nm, dst, 0x40);
        }
    }
    u32 k3 = kind == CS_DMA_GD ? 0 : (src >> 12);
    Dma *e = (Dma *)tab_get(&t_dma, (u32)kind, g_cpu.cur_pc, dst >> 12, k3, NULL);
    touch(&e->b);
    e->len += len;
    if (!e->minlen || len < e->minlen) e->minlen = len;
    if (len > e->maxlen) e->maxlen = len;
    if (!e->s0) { e->s0 = dst; e->s1 = src; }
    if (kind == CS_DMA_GD && f_gd && g_gd_lines < 200000) {
        g_gd_lines++;
        fprintf(f_gd, "%u\t%u\t%u\t%08X\t%08X\n", g_field, src, len / 2048, dst, g_cpu.cur_pc);
    }
}

/* ---- scene categories ------------------------------------------------------ */

typedef struct { u32 a, b; int cat; } MapRun;
static MapRun *g_map;
static u32 g_nmap;
static SceneCtx g_sc;
static struct { u32 a, b; int cat; } g_runs[100000];
static u32 g_nruns;

static int cat_from_name(const char *n) {
    static const char *const nm[NC] = {"movie", "cutscene", "gameplay", "menu", "loading", "saving"};
    for (int i = 0; i < NC; i++) if (!strcmp(n, nm[i])) return i;
    return -1;
}
static int map_cat(u32 field) {
    for (u32 i = 0; i < g_nmap; i++) if (field >= g_map[i].a && field <= g_map[i].b) return g_map[i].cat;
    return SC_LOADING;
}
static void load_map(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) { fprintf(stderr, "SA_CENSUS_SCENES: cannot read %s\n", path); exit(1); }
    char line[512], cat[64];
    u32 cap = 0;
    while (fgets(line, sizeof line, f)) {
        unsigned a, b;
        if (line[0] == '#' || sscanf(line, "%u %u %63s", &a, &b, cat) != 3) continue;
        int c = cat_from_name(cat);
        if (c < 0) continue;
        if (g_nmap == cap) { cap = cap ? cap * 2 : 256; g_map = (MapRun *)host_realloc(g_map, cap * sizeof(MapRun)); }
        g_map[g_nmap].a = a; g_map[g_nmap].b = b; g_map[g_nmap].cat = c; g_nmap++;
    }
    fclose(f);
}

/* ---- output ---------------------------------------------------------------- */

static FILE *outf(const char *name, const char *header) {
    char p[700];
    snprintf(p, sizeof p, "%s/%s", g_dir, name);
    FILE *f = fopen(p, "w");
    if (!f) { fprintf(stderr, "census: cannot write %s\n", p); return NULL; }
    fprintf(f, "# %s\n", header);
    return f;
}
#define CNT(b) (unsigned long long)(b).n[0], (unsigned long long)(b).n[1], (unsigned long long)(b).n[2], \
               (unsigned long long)(b).n[3], (unsigned long long)(b).n[4], (unsigned long long)(b).n[5]
#define CNTF "%llu\t%llu\t%llu\t%llu\t%llu\t%llu"
#define CATHDR "n_movie\tn_cutscene\tn_gameplay\tn_menu\tn_loading\tn_saving"
#define EACH(T, t, v) for (u32 _i = 1; _i <= (t).n; _i++) for (T *v = (T *)tab_ent(&(t), _i), *_o = v + 1; v < _o; v++)

static void dump_hw(void) {
    FILE *f = outf("hw.tsv", "pc\tdevice\taddr\tsize\trw\tpref\t" CATHDR "\tfirst\tlast\tmax_per_field\tvor\tvand\tvfirst\tvlast\tvmin\tvmax");
    if (!f) return;
    EACH(Hw, t_hw, e) {
        u32 k2 = e->b.key.k[2];
        u32 mx = e->fcnt > e->fmax ? e->fcnt : e->fmax;
        fprintf(f, "%08X\t%s\t%08X\t%u\t%c\t%u\t" CNTF "\t%u\t%u\t%u\t%08X\t%08X\t%08X\t%08X\t%08X\t%08X\n", e->b.key.k[0],
                k_dev[(k2 >> 8) & 0xFF], e->b.key.k[1], (k2 >> 1) & 63, (k2 & 1) ? 'W' : 'R', (k2 >> 7) & 1, CNT(e->b),
                e->b.first, e->b.last, mx, e->vor, e->vand, e->vfirst, e->vlast, e->vmin, e->vmax);
    }
    fclose(f);
}
static void dump_regions(void) {
    FILE *f = outf("scratch.tsv", "pc\tregion\trw\tsize\t" CATHDR "\tfirst\tlast\tmin_addr\tmax_addr");
    if (!f) return;
    EACH(Reg, t_reg, e) {
        u32 k2 = e->b.key.k[2];
        fprintf(f, "%08X\t%s\t%c\t%u\t" CNTF "\t%u\t%u\t%06X\t%06X\n", e->b.key.k[0], g_regs[e->b.key.k[1]].name,
                (k2 & 1) ? 'W' : 'R', k2 >> 1, CNT(e->b), e->b.first, e->b.last, e->amin, e->amax);
    }
    fclose(f);
    f = outf("regions.tsv", "name\tlo\thi (main-RAM offsets)");
    if (!f) return;
    for (int i = 0; i < g_nregs; i++) fprintf(f, "%s\t%06X\t%06X\n", g_regs[i].name, g_regs[i].lo, g_regs[i].hi);
    fclose(f);
}
static void dump_calls(void) {
    FILE *f = outf("calls.tsv", "site\tkind(0 bsr 1 bsrf 2 jsr)\ttarget\th64\t" CATHDR "\tfirst\tlast\tcalls_in_interrupt_handlers");
    if (!f) return;
    EACH(Call, t_call, e)
        fprintf(f, "%08X\t%u\t%08X\t%08X\t" CNTF "\t%u\t%u\t%u\n", e->b.key.k[0], e->b.key.k[2], e->b.key.k[1], e->h64, CNT(e->b),
                e->b.first, e->b.last, e->irq);
    fclose(f);
}
static void dump_jumps(void) {
    FILE *f = outf("jumps.tsv", "pc\tkind(3 jmp 4 braf)\t" CATHDR "\tfirst\tlast\tdistinct\toverflow\ttargets(addr:count,...)");
    if (!f) return;
    EACH(Jmp, t_jmp, e) {
        fprintf(f, "%08X\t%u\t" CNTF "\t%u\t%u\t%u\t%u\t", e->b.key.k[0], e->b.key.k[1], CNT(e->b), e->b.first, e->b.last, e->nt, e->over);
        for (u32 i = 0; i < e->nt; i++) fprintf(f, "%s%08X:%u", i ? "," : "", e->tg[i], e->tc[i]);
        fprintf(f, "\n");
    }
    fclose(f);
}
static void dump_loops(void) {
    FILE *f = outf("loops.tsv", "branch_pc\ttarget\t" CATHDR "\tidle_movie\tidle_cutscene\tidle_gameplay\tidle_menu\tidle_loading\tidle_saving"
                   "\tpure\thw\thle\tmaxrep\tcapwin\tmax_per_field\tfirst\tlast\tloads(pc:addr:size:value,...)\thw_registers_read\tbios_calls(stub:cmd:fn)");
    if (!f) return;
    EACH(Loop, t_loop, e) {
        u32 mx = e->fcnt > e->fmax ? e->fcnt : e->fmax;
        fprintf(f, "%08X\t%08X\t" CNTF "\t" CNTF "\t%llu\t%llu\t%llu\t%u\t%u\t%u\t%u\t%u\t", e->b.key.k[0], e->b.key.k[1], CNT(e->b),
                (unsigned long long)e->idle[0], (unsigned long long)e->idle[1], (unsigned long long)e->idle[2],
                (unsigned long long)e->idle[3], (unsigned long long)e->idle[4], (unsigned long long)e->idle[5],
                (unsigned long long)e->pure, (unsigned long long)e->hw, (unsigned long long)e->hle, e->maxrep, e->capwin, mx,
                e->b.first, e->b.last);
        for (u32 i = 0; i < e->nld; i++) fprintf(f, "%s%08X:%08X:%u:%08X", i ? "," : "", e->ld[i].pc, e->ld[i].a, e->ld[i].sz, e->ld[i].v);
        fprintf(f, "\t");
        for (u32 i = 0; i < e->nhwk; i++) fprintf(f, "%s%08X", i ? "," : "", e->hwk[i]);
        fprintf(f, "\t");
        for (u32 i = 0; i < e->nhlk; i++) fprintf(f, "%s%04X:%02X:%02X", i ? "," : "", e->hlk[i] >> 16, (e->hlk[i] >> 8) & 0xFF, e->hlk[i] & 0xFF);
        fprintf(f, "\n");
    }
    fclose(f);
}
static void dump_rets(void) {
    FILE *f = outf("rets.tsv", "pc\tkind(0 unwind 1 mismatch 2 empty 3 rte-no-irq 4 rte-elsewhere)\t" CATHDR "\tfirst\tlast\texpected\tgot");
    if (f) {
        EACH(Ret, t_ret, e)
            fprintf(f, "%08X\t%u\t" CNTF "\t%u\t%u\t%08X\t%08X\n", e->b.key.k[0], e->b.key.k[1], CNT(e->b), e->b.first, e->b.last, e->exp, e->got);
        fclose(f);
    }
    f = outf("stackswitch.tsv", "prev_transfer_pc\tpc\tkind\t" CATHDR "\tfirst\tlast\tr15_from\tr15_to");
    if (f) {
        EACH(Ret, t_ss, e)
            fprintf(f, "%08X\t%08X\t%u\t" CNTF "\t%u\t%u\t%08X\t%08X\n", e->b.key.k[0], e->b.key.k[1], e->b.key.k[2], CNT(e->b),
                    e->b.first, e->b.last, e->from, e->to);
        fclose(f);
    }
}
static void dump_misc(void) {
    FILE *f = outf("codestore.tsv", "pc\tline_addr(RAM offset)\tchanged\t" CATHDR "\tfirst\tlast");
    if (f) {
        EACH(Base, t_cst, e)
            fprintf(f, "%08X\t%06X\t%u\t" CNTF "\t%u\t%u\n", e->key.k[0], e->key.k[1], e->key.k[2], CNT(*e), e->first, e->last);
        fclose(f);
    }
    f = outf("codeasdata.tsv", "pc\taddr16(RAM offset)\tsize\t" CATHDR "\tfirst\tlast");
    if (f) {
        EACH(Base, t_cad, e)
            fprintf(f, "%08X\t%06X\t%u\t" CNTF "\t%u\t%u\n", e->key.k[0], e->key.k[1], e->key.k[2], CNT(*e), e->first, e->last);
        fclose(f);
    }
    f = outf("hle.tsv", "stub\tfn(+0x100 for MISC)\tcaller_pr\tgd_cmd\t" CATHDR "\tfirst\tlast"
                        "\t# stubs 0x8C001100.. are BIOS calls (r7 = function, r4 = GD command for 0x8C001160); stub 1 trapa (fn = #imm),"
                        " 2 cache op (fn = opcode), 3 ldtlb, 4 sleep: caller_pr is then the PC");
    if (f) {
        EACH(Base, t_hle, e)
            fprintf(f, "%08X\t%X\t%08X\t%u\t" CNTF "\t%u\t%u\n", e->key.k[0], e->key.k[1], e->key.k[2], e->key.k[3] & 0x7FFFFFFFu,
                    CNT(*e), e->first, e->last);
        fclose(f);
    }
    f = outf("irq_writes.tsv", "store_pc\tword_addr(RAM offset)\t" CATHDR "\tfirst\tlast\t# stores made inside interrupt handlers");
    if (f) {
        EACH(Base, t_irqw, e)
            fprintf(f, "%08X\t%06X\t" CNTF "\t%u\t%u\n", e->key.k[0], e->key.k[1], CNT(*e), e->first, e->last);
        fclose(f);
    }
    f = outf("irq_reads.tsv", "load_pc\tword_addr(RAM offset)\tin_handler\t" CATHDR "\tfirst\tlast\t# loads of words an interrupt handler stored to");
    if (f) {
        EACH(Base, t_irqr, e)
            fprintf(f, "%08X\t%06X\t%u\t" CNTF "\t%u\t%u\n", e->key.k[0], e->key.k[1], e->key.k[2], CNT(*e), e->first, e->last);
        fclose(f);
    }
    f = outf("sr.tsv", "pc\told(SR: IMASK BL MD RB)\tnew\t" CATHDR "\tfirst\tlast");
    if (f) {
        EACH(Base, t_sr, e)
            fprintf(f, "%08X\t%08X\t%08X\t" CNTF "\t%u\t%u\n", e->key.k[0], e->key.k[1], e->key.k[2], CNT(*e), e->first, e->last);
        fclose(f);
    }
    f = outf("fpscr.tsv", "pc\told(FPSCR: RM DN PR SZ FR)\tnew\t" CATHDR "\tfirst\tlast");
    if (f) {
        EACH(Base, t_fp, e)
            fprintf(f, "%08X\t%08X\t%08X\t" CNTF "\t%u\t%u\n", e->key.k[0], e->key.k[1], e->key.k[2], CNT(*e), e->first, e->last);
        fclose(f);
    }
    f = outf("irq_source.tsv", "intevt\tSB_ISTNRM_pending\terror_pending\t" CATHDR "\tfirst\tlast");
    if (f) {
        EACH(Base, t_irqs, e)
            fprintf(f, "%03X\t%08X\t%u\t" CNTF "\t%u\t%u\n", e->key.k[0], e->key.k[1], e->key.k[2], CNT(*e), e->first, e->last);
        fclose(f);
    }
    f = outf("irq.tsv", "intevt\tinterrupted_pc\t" CATHDR "\tfirst\tlast");
    if (f) {
        EACH(Base, t_irq, e)
            fprintf(f, "%03X\t%08X\t" CNTF "\t%u\t%u\n", e->key.k[0], e->key.k[1], CNT(*e), e->first, e->last);
        fclose(f);
    }
    f = outf("dma.tsv", "kind(0 ch2 1 pvr 2 aica 3 maple 4 gd 5 ramw)\tpc\tdst_page\tsrc_page\t" CATHDR "\tfirst\tlast\ttotal_bytes\tmin\tmax\tfirst_dst\tfirst_src");
    if (f) {
        EACH(Dma, t_dma, e)
            fprintf(f, "%u\t%08X\t%X\t%X\t" CNTF "\t%u\t%u\t%llu\t%u\t%u\t%08X\t%08X\n", e->b.key.k[0], e->b.key.k[1], e->b.key.k[2],
                    e->b.key.k[3] & 0x7FFFFFFFu, CNT(e->b), e->b.first, e->b.last, (unsigned long long)e->len, e->minlen, e->maxlen, e->s0, e->s1);
        fclose(f);
    }
    f = outf("timervals.tsv", "store_pc\ttimer_read_pc\ttimer_addr\t" CATHDR "\tfirst\tlast\tstore_addr");
    if (f) {
        EACH(Tv, t_tv, e)
            fprintf(f, "%08X\t%08X\t%08X\t" CNTF "\t%u\t%u\t%08X\n", e->b.key.k[0], e->b.key.k[1], e->b.key.k[2], CNT(e->b), e->b.first, e->b.last, e->a);
        fclose(f);
    }
}
static void dump_snaps(void) {
    FILE *f = outf("snaps.tsv", "id\tpage_off\tfirst\tlast\texec_halfwords");
    FILE *b = NULL;
    char p[700];
    snprintf(p, sizeof p, "%s/codepages.bin", g_dir);
    b = fopen(p, "wb");
    if (b) { fwrite("SACP", 1, 4, b); fwrite(&g_nsnaps, 4, 1, b); }
    for (u32 pg = 0; pg < 4096; pg++) if (pg_cur[pg]) fold(pg, g_snaps[pg_cur[pg] - 1]);
    u32 stale = 0;
    for (u32 i = 0; i < g_nsnaps; i++) {
        Snap *s = g_snaps[i];
        u32 n = 0;
        for (int k = 0; k < 256; k++) n += (u32)__builtin_popcount(s->mask[k]);
        if (f) fprintf(f, "%u\t%06X\t%u\t%u\t%u\n", i + 1, s->page << 12, s->first, s->last, n);
        if (b) {
            u32 hdr[4] = {i + 1, s->page << 12, s->first, s->last};
            fwrite(hdr, 4, 4, b);
            fwrite(s->data, 1, 4096, b);
            fwrite(s->mask, 1, 256, b);
        }
        if (pg_cur[s->page] == i + 1 && !matches_at_mask(s, g_ram_arr + (size_t)s->page * 4096)) stale++;
    }
    if (f) { fprintf(f, "# current generations whose executed halfwords were overwritten later (the page holds other code or data now): %u\n", stale); fclose(f); }
    if (b) fclose(b);
}
static void dump_meta(void) {
    FILE *f = outf("meta.txt", "census run");
    if (!f) return;
    fprintf(f, "fields\t%u\n", g_field - 1);
    static const char *const nm[NC] = {"movie", "cutscene", "gameplay", "menu", "loading", "saving"};
    for (int i = 0; i < NC; i++) fprintf(f, "category\t%s\tfields\t%llu\tinstructions\t%llu\n", nm[i], (unsigned long long)g_fields_cat[i],
                                          (unsigned long long)g_ins_cat[i]);
    fprintf(f, "tables\thw %u\tscratch %u\tcalls %u\tjumps %u\tloops %u\trets %u\tstackswitch %u\tcodestore %u\tcodeasdata %u\thle %u\tirq %u\tdma %u\ttimervals %u\n",
            t_hw.n, t_reg.n, t_call.n, t_jmp.n, t_loop.n, t_ret.n, t_ss.n, t_cst.n, t_cad.n, t_hle.n, t_irq.n, t_dma.n, t_tv.n);
    fprintf(f, "irq_vars\twritten %u\tread_sites %u\n", t_irqw.n, t_irqr.n);
    fprintf(f, "code_snapshots\t%u\n", g_nsnaps);
    fprintf(f, "irq_depth_resets\t%u\n", g_irq_resets);
    fprintf(f, "scene_map\t%s\n", getenv("SA_CENSUS_SCENES") ? getenv("SA_CENSUS_SCENES") : "live (core/game/scene.c)");
    fclose(f);
    f = outf("scenes_used.tsv", "start_field\tend_field\tcategory");
    if (f) {
        for (u32 i = 0; i < g_nruns; i++) fprintf(f, "%u\t%u\t%s\n", g_runs[i].a, g_runs[i].b, nm[g_runs[i].cat]);
        fclose(f);
    }
}
static void dump_all(void) {
    dump_meta();
    dump_hw();
    dump_regions();
    dump_calls();
    dump_jumps();
    dump_loops();
    dump_rets();
    dump_misc();
    dump_snaps();
}

/* ---- control ---------------------------------------------------------------- */

int cs_open(const char *dir) {
    snprintf(g_dir, sizeof g_dir, "%s", dir);
    _mkdir(dir);
    tab_init(&t_hw, "hw", sizeof(Hw));
    tab_init(&t_reg, "reg", sizeof(Reg));
    tab_init(&t_call, "call", sizeof(Call));
    tab_init(&t_jmp, "jmp", sizeof(Jmp));
    tab_init(&t_loop, "loop", sizeof(Loop));
    tab_init(&t_ret, "ret", sizeof(Ret));
    tab_init(&t_ss, "ss", sizeof(Ret));
    tab_init(&t_cst, "cst", sizeof(Base));
    tab_init(&t_cad, "cad", sizeof(Base));
    tab_init(&t_hle, "hle", sizeof(Base));
    tab_init(&t_irq, "irq", sizeof(Base));
    tab_init(&t_dma, "dma", sizeof(Dma));
    tab_init(&t_tv, "tv", sizeof(Tv));
    tab_init(&t_sr, "sr", sizeof(Base));
    tab_init(&t_fp, "fp", sizeof(Base));
    tab_init(&t_irqw, "irqw", sizeof(Base));
    tab_init(&t_irqr, "irqr", sizeof(Base));
    tab_init(&t_irqs, "irqs", sizeof(Base));
    /* the draw scratch (docs/design/native-sets.md): main-RAM addresses of the PAL v1.003 build */
    add_region("vtxbuf", 0x8C7AC820u, 0x40000);    /* [0x8C88F58C]; the matrix stack starts 0x40000 after it */
    add_region("mtxstack", 0x8C7EC820u, 0x1000);   /* the matrix stack, pointer at 0x8C88F538 */
    add_region("njglob", 0x8C88F500u, 0x100);      /* Ninja globals 0x8C88F524-0x8C88F5A8 and a little past */
    add_region("kctx_a", 0x8C88F774u, 0x180);      /* Kamui context blocks, [0x8C88FBF4] */
    add_region("kctx_b", 0x8C8A3300u, 0x100);      /* [0x8C88FC14] */
    add_region("listptr", 0x8C890040u, 0x40);      /* list pointers 0x8C890054 / 0x8C890058 */
    add_region("gbr", 0x8C8FFE00u, 0x200);         /* the GBR area */
    add_region("offtab0", 0x8C03CF60u, 0x800);     /* offset-colour tables */
    add_region("offtab1", 0x8C03D760u, 0x1000);
    add_region("alpha_ram", 0x8CF60000u, 0xA0000); /* the alpha list buffer 0x0CF6xxxx..., DMA'd to the TA */
    const char *extra = getenv("SA_CENSUS_REGIONS");   /* "name=addr:size;name=addr:size" (hex) */
    while (extra && *extra) {
        char name[16];
        unsigned addr, size;
        int used = 0;
        if (sscanf(extra, "%15[^=]=%x:%x%n", name, &addr, &size, &used) < 3) break;
        add_region(name, addr, size);
        extra += used;
        while (*extra == ';' || *extra == ' ') extra++;
    }
    if (getenv("SA_CENSUS_SCENES")) load_map(getenv("SA_CENSUS_SCENES"));
    scene_ctx_init(&g_sc);
    g_cat = g_nmap ? map_cat(1) : SC_LOADING;
    char p[700];
    snprintf(p, sizeof p, "%s/codechg.tsv", dir);
    f_chg = fopen(p, "w");
    if (f_chg) fprintf(f_chg, "# field\tevent(first|new|back|ramw|store)\tpage_off\ta\tb\tc\tcategory\tpc\n");
    snprintf(p, sizeof p, "%s/gdreads.tsv", dir);
    f_gd = fopen(p, "w");
    if (f_gd) fprintf(f_gd, "# field\tfad\tsectors\tdst\tpc\n");
    g_cs_on = 1;
    return 1;
}

void cs_field(u32 frame) {
    u64 cyc = g_cpu.cycles;
    g_ins_cat[g_cat] += cyc - g_last_cycles;
    g_last_cycles = cyc;
    g_fields_cat[g_cat]++;
    if (g_nruns && g_runs[g_nruns - 1].cat == g_cat && g_runs[g_nruns - 1].b + 1 == frame) g_runs[g_nruns - 1].b = frame;
    else if (g_nruns < 100000) { g_runs[g_nruns].a = g_runs[g_nruns].b = frame; g_runs[g_nruns].cat = g_cat; g_nruns++; }
    g_field = frame + 1;
    if (g_irqn > 0) { g_irq_resets++; g_irqn = 0; g_cs_irq = 0; }   /* a handler does not span a field: an rte went missing */
    if (g_nmap) g_cat = map_cat(frame + 1);
    else {
        SceneInfo si;
        scene_read(&g_sc, &si);
        g_cat = si.cat;
    }
    if (frame % 20000 == 0) { dump_all(); fprintf(stderr, "census: checkpoint at field %u\n", frame); }
}

void cs_close(void) {
    if (!g_cs_on) return;
    g_cs_on = 0;
    dump_all();
    if (f_chg) fclose(f_chg);
    if (f_gd) fclose(f_gd);
    printf("census: %u hw rows, %u loops, %u call edges, %u jumps, %u code snapshots -> %s\n", t_hw.n, t_loop.n, t_call.n, t_jmp.n,
           g_nsnaps, g_dir);
}
#endif /* SA_CENSUS */

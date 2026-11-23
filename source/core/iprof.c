/* Interpreted-PC profile (iprof.h). */
#include "core/iprof.h"
#include "core/hw/mem.h"
#include "core/hw/dc_hw.h"
#include "core/recomp.h"
#include "core/natives/ninja_native.h"
#include "core/game/sawarp.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

Iprof *g_iprof;

static Iprof g_ip;

int iprof_init(void) {
    if (g_iprof) return 1;
    memset(&g_ip, 0, sizeof g_ip);
    g_ip.bucket = (u64 *)calloc(IPROF_BUCKETS, sizeof(u64));
    g_ip.ent = (IprofEnt *)calloc(IPROF_ENTRIES, sizeof(IprofEnt));
    g_ip.index = (u16 *)calloc(IPROF_SLOTS, sizeof(u16));
    if (!g_ip.bucket || !g_ip.ent || !g_ip.index) {
        free(g_ip.bucket);
        free(g_ip.ent);
        free(g_ip.index);
        memset(&g_ip, 0, sizeof g_ip);
        return 0;
    }
    g_ip.cur = &g_ip.spill;
    g_ip.next = 0xFFFFFFFFu;
    iprof_reset(0);
    g_ip.win = 0;
    g_iprof = &g_ip;
    return 1;
}

static u32 code_hash(u32 pc) { /* the tracer's key: FNV-1a of the 64 code bytes */
    u32 h = 2166136261u;
    for (int i = 0; i < 64; i += 2) {
        u16 w = mem_read16(pc + (u32)i);
        h = (h ^ (u8)w) * 16777619u;
        h = (h ^ (u8)(w >> 8)) * 16777619u;
    }
    return h;
}

void iprof_entry(u32 pc) {
    Iprof *p = &g_ip;
    u32 word = mem_read16(pc);
    u32 slot = ((pc >> 1) * 2654435761u ^ word * 0x9E3779B9u) & (IPROF_SLOTS - 1);
    for (;;) {
        u32 k = p->index[slot];
        if (!k) break;
        IprofEnt *e = &p->ent[k - 1];
        if (e->pc == pc && e->word == word) {
            e->entries++;
            p->cur = e;
            return;
        }
        slot = (slot + 1) & (IPROF_SLOTS - 1);
    }
    if (p->n >= IPROF_ENTRIES) { /* full: counted, but under no entry */
        p->dropped++;
        p->spill.entries++;
        p->cur = &p->spill;
        return;
    }
    IprofEnt *e = &p->ent[p->n++];
    e->pc = pc;
    e->word = word;
    e->hash = code_hash(pc);
    e->entries = 1;
    e->insns = 0;
    p->index[slot] = (u16)p->n;
    p->cur = e;
}

static void key(u32 *mode, u32 *lv, u32 *act) {
    *mode = sa_rd32(SA_V_GAMEMODE);
    *lv = sa_rd16(SA_V_LEVEL);
    *act = sa_rd16(SA_V_ACT);
}

int iprof_window(u32 frame, IprofWindow *c) {
    Iprof *p = &g_ip;
    u32 mode, lv, act;
    key(&mode, &lv, &act);
    if (!p->have) {
        p->have = 1;
        p->mode = mode; p->lv = lv; p->act = act;
        p->ch = sa_rd16(SA_V_CHAR);
        return 0;
    }
    if (mode == p->mode && lv == p->lv && act == p->act) {
        p->ch = sa_rd16(SA_V_CHAR);
        return 0;
    }
    if (c) {
        c->win = p->win; c->from = p->from; c->to = frame;
        c->mode = p->mode; c->lv = p->lv; c->act = p->act; c->ch = p->ch;
    }
    return 1;
}

void iprof_reset(u32 frame) {
    Iprof *p = &g_ip;
    if (p->bucket) memset(p->bucket, 0, IPROF_BUCKETS * sizeof(u64));
    if (p->ent) memset(p->ent, 0, IPROF_ENTRIES * sizeof(IprofEnt));
    if (p->index) memset(p->index, 0, IPROF_SLOTS * sizeof(u16));
    memset(&p->spill, 0, sizeof p->spill);
    p->n = p->dropped = 0;
    p->cur = &p->spill;
    p->next = 0xFFFFFFFFu;
    p->i0 = dc_stats()->instructions;
    p->r0 = g_recomp_stats.insns;
    p->n0 = g_native_insns;
    if (p->have) p->win++;
    p->from = frame;
    p->have = 0; /* the next iprof_window records the new key */
    {
        u32 mode, lv, act;
        key(&mode, &lv, &act);
        p->mode = mode; p->lv = lv; p->act = act;
        p->ch = sa_rd16(SA_V_CHAR);
        p->have = 1;
    }
}

int iprof_dump_size(void) {
    u32 nb = 0;
    for (u32 i = 0; i < IPROF_BUCKETS; i++) nb += g_ip.bucket[i] != 0;
    return 512 + (int)nb * 34 + (int)g_ip.n * 64;
}

int iprof_dump(char *buf, int cap, const char *header) {
    Iprof *p = &g_ip;
    int len = 0;
    char line[160];
#define PUT(...)                                                                          \
    do {                                                                                  \
        int k_ = snprintf(line, sizeof line, __VA_ARGS__);                                \
        if (k_ > 0) {                                                                     \
            if (buf && len + k_ < cap) memcpy(buf + len, line, (size_t)k_);               \
            else if (buf && len < cap) memcpy(buf + len, line, (size_t)(cap - 1 - len));  \
            len += k_;                                                                    \
        }                                                                                 \
    } while (0)
    if (header) {
        size_t hl = strlen(header);
        if (buf && len + (int)hl < cap) memcpy(buf + len, header, hl);
        len += (int)hl;
        PUT("\n");
    }
    u64 di = dc_stats()->instructions - p->i0, dr = g_recomp_stats.insns - p->r0, dn = g_native_insns - p->n0;
    u64 interp = p->spill.insns;
    for (u32 i = 0; i < p->n; i++) interp += p->ent[i].insns;
    PUT("# insns %.3e recomp %.3e native %.3e interp %.3e entries %u dropped %u\n", (double)di, (double)dr, (double)dn,
        (double)interp, (unsigned)p->n, (unsigned)p->dropped);
    for (u32 i = 0; i < IPROF_BUCKETS; i++)
        if (p->bucket[i]) PUT("B %08X %llu\n", (unsigned)(0x8C000000u | (i << 8)), (unsigned long long)p->bucket[i]);
    for (u32 i = 0; i < p->n; i++)
        PUT("E %08X %08X 0 255 %u %llu\n", (unsigned)p->ent[i].pc, (unsigned)p->ent[i].hash, (unsigned)p->ent[i].entries,
            (unsigned long long)p->ent[i].insns);
    if (p->dropped) PUT("E 00000000 00000000 0 255 %u %llu\n", (unsigned)p->spill.entries, (unsigned long long)p->spill.insns);
#undef PUT
    if (buf && cap > 0) buf[len < cap ? len : cap - 1] = 0;
    return len;
}

/* Host runner, research tool: the scene skip's proving log (tools/research/sceneprove.py; docs/design/scene-skip.md,
 * "The player's own save"). Host only, observation only unless SA_PROVE_RACE is given; interpreter-only runners
 * (a runner built without generated tables, or SA_NO_RECOMP=1), since only the interpreter calls g_interp_hook
 * before every instruction.
 *
 *   SA_PROVE=1     the log, on stdout:
 *     "pst: F ev E thr T pc P ADDR OLD NEW"  every byte a store instruction wrote into the saved regions (below),
 *                  equal values included; F the field being run, E the running event, T the thread running
 *                  (the game's current-thread word), P the store's address
 *     "prd: F ev E thr T pc P ADDR V"        the first read of a byte of the saved regions since the last event
 *                  change (a later read of the same byte in the same stretch is not logged; the save packer's reads
 *                  are all logged and do not count as the first, is_packer below)
 *     "pch: F ADDR OLD NEW"                 a byte of the saved regions that changed during field F with no store
 *                  instruction logged for it (a DMA, a native, the runner): the store log's blind spots
 *     "ptk: F ctrl C lv L act A n N h H"    the live task lists at every change of the control byte and at every
 *                  event change, and 30, 60, 120, 240, 480, 960 and 1920 fields after the last such change: N
 *                  tasks, H an FNV-1a hash over each list's sequence of main routines
 *     "ptl: F |0 R R ... |1 ..."            after each ptk: line, the main routine of every task, list by list
 *     "pcall: F play|load ev E pr P"     every entry of the play-event routine 0x8C0903E8 or the loader 0x8C049882
 *                  (E the event asked for, P the caller's return address)
 *     "pev: F ev E mode M lv L act A ch C story S step P rec R pos N place Q"  every change of the running event
 *                  (S the story script, P its step routine, R the story record, N its step, Q the place it waits for)
 *     "pxr: F ev E thr T pc P ADDR V" / "pxw: ..."  a load / store of the story index u8 0x8C78B39D or the last-story
 *                  word u32 0x8C1BFF5C (outside the saved regions; written by the title's Adventure), once per field
 *                  and pc; V the value before the instruction
 *     "pss: F start on|off"                 the scene's start task (SK_STARTTASK, sceneskip.h) appears in or goes
 *                  from the task lists, and "psl: F lstate V" every change of the level state 0x8C7492F4 (the
 *                  boundary of a press in a scene's start-up)
 *   SA_PROVE_TASKS=F,F,...  also a "ptk:" line at these fields (boundaries)
 *   SA_PROVE_RACE=N (measurement only, not a proof: the skip that lets the script finish) N fields after a scene
 *                  registered, its frame waits return at once and its voice waits see "no voice", to its end
 *
 * The saved regions: the save record 0x8C7988DC-0x8C798E40 (its checksum and step total, 0x8C7988E0-0x8C7988E8,
 * left out as in the proving trace), the level clears, flags, story positions, the 8 bytes and the seen bytes
 * 0x8C799708-0x8C799CC8, the lives 0x8C752B20 and the character 0x8C749308. Delay slots are decoded with their
 * branch (the interpreter runs them inside it). */
#include "core/hw/mem.h"
#include "core/sh4.h"
#include "core/game/sa_vars.h"
#include "core/game/sceneskip.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const u32 g_reg[][2] = {{0x0C7988DCu, 0x0C7988E0u}, {0x0C7988E8u, 0x0C798E40u}, {0x0C799708u, 0x0C799CC8u},
                               {0x0C752B20u, 0x0C752B21u}, {0x0C749308u, 0x0C74930Au}};
#define NREG (sizeof g_reg / sizeof g_reg[0])
#define WLO 0x0C749308u /* the lowest and highest byte of all regions (a fast reject) */
#define WHI 0x0C799CC8u

static int p_on, p_race = -1;
static void (*p_prev)(u32, int);
static u32 p_field;                 /* the field being run (the last boundary + 1) */
static u32 p_epoch = 1;             /* bumped at each event change: the read log's stretches */
static u32 *p_touch;                /* per byte of [WLO, WHI): the epoch of its last logged access */
static u8 *p_shadow;                /* per byte: its value as the log knows it (boundary check) */
static struct { u32 pc, ea, n; u8 old[8]; } p_pend[4];
static int p_npend;
static u32 p_lev = 0xFFFFFFFEu, p_lctrl = 0x100;
static u32 p_tasks_at[64];
static int p_ntasks_at;

static int in_reg(u32 a) {
    a &= 0x1FFFFFFFu;
    if (a < WLO || a >= WHI) return 0;
    for (u32 r = 0; r < NREG; r++)
        if (a >= g_reg[r][0] && a < g_reg[r][1]) return 1;
    return 0;
}
static int touches(u32 ea, u32 n) {
    u32 a = ea & 0x1FFFFFFFu;
    if (a + n <= WLO || a >= WHI || (a & 0x1C000000u) != 0x0C000000u) return 0;
    for (u32 k = 0; k < n; k++)
        if (in_reg(a + k)) return 1;
    return 0;
}
static u32 cur_thr(void) { return sa_rd32(SK_CURTHR); }
static u32 cur_ev(void) { return sa_rd32(SA_V_EVENT); }

/* the accesses of one instruction: stores (st 1) and loads (st 0); up to two each */
typedef struct { u32 ea, n; } Acc;
static int decode(u16 op, Acc *ld, int *nld, Acc *st, int *nst) {
    const u32 *R = g_cpu.r;
    u32 n = (op >> 8) & 15, m = (op >> 4) & 15, d = op & 15, i8 = op & 0xFF;
    u32 fsz = (g_cpu.fpscr & (1u << 20)) ? 8 : 4;
    *nld = *nst = 0;
#define ST(a, s) (st[(*nst)++] = (Acc){(a), (s)})
#define LD(a, s) (ld[(*nld)++] = (Acc){(a), (s)})
    switch (op >> 12) {
    case 0x0:
        switch (d) {
        case 4: ST(R[0] + R[n], 1); break;
        case 5: ST(R[0] + R[n], 2); break;
        case 6: ST(R[0] + R[n], 4); break;
        case 0xC: LD(R[0] + R[m], 1); break;
        case 0xD: LD(R[0] + R[m], 2); break;
        case 0xE: LD(R[0] + R[m], 4); break;
        case 0xF: LD(R[m], 4); LD(R[n], 4); break; /* mac.l */
        case 3: if (m == 0xC) ST(R[n], 4); break; /* movca.l */
        }
        break;
    case 0x1: ST(R[n] + d * 4, 4); break;
    case 0x2:
        switch (d) {
        case 0: ST(R[n], 1); break;
        case 1: ST(R[n], 2); break;
        case 2: ST(R[n], 4); break;
        case 4: ST(R[n] - 1, 1); break;
        case 5: ST(R[n] - 2, 2); break;
        case 6: ST(R[n] - 4, 4); break;
        }
        break;
    case 0x4:
        if (d == 2 || d == 3) ST(R[n] - 4, 4);              /* sts.l / stc.l @-Rn */
        else if (d == 6 || d == 7) LD(R[n], 4);             /* lds.l / ldc.l @Rm+ */
        else if (d == 0xF) { LD(R[m], 2); LD(R[n], 2); }    /* mac.w */
        else if ((op & 0xFF) == 0x1B) { LD(R[n], 1); ST(R[n], 1); } /* tas.b */
        break;
    case 0x5: LD(R[m] + d * 4, 4); break;
    case 0x6:
        switch (d) {
        case 0: case 4: LD(R[m], 1); break;
        case 1: case 5: LD(R[m], 2); break;
        case 2: case 6: LD(R[m], 4); break;
        }
        break;
    case 0x8:
        switch (n) {
        case 0: ST(R[m] + d, 1); break;
        case 1: ST(R[m] + d * 2, 2); break;
        case 4: LD(R[m] + d, 1); break;
        case 5: LD(R[m] + d * 2, 2); break;
        }
        break;
    case 0xC:
        switch (n) {
        case 0: ST(g_cpu.gbr + i8, 1); break;
        case 1: ST(g_cpu.gbr + i8 * 2, 2); break;
        case 2: ST(g_cpu.gbr + i8 * 4, 4); break;
        case 4: LD(g_cpu.gbr + i8, 1); break;
        case 5: LD(g_cpu.gbr + i8 * 2, 2); break;
        case 6: LD(g_cpu.gbr + i8 * 4, 4); break;
        case 0xC: LD(g_cpu.gbr + R[0], 1); break;
        case 0xD: case 0xE: case 0xF: LD(g_cpu.gbr + R[0], 1); ST(g_cpu.gbr + R[0], 1); break;
        }
        break;
    case 0xF:
        switch (d) {
        case 0xA: ST(R[n], fsz); break;
        case 0xB: ST(R[n] - fsz, fsz); break;
        case 0x7: ST(R[0] + R[n], fsz); break;
        case 0x8: case 0x9: LD(R[m], fsz); break;
        case 0x6: LD(R[0] + R[m], fsz); break;
        }
        break;
    }
#undef ST
#undef LD
    return 0;
}

/* a delayed branch: bra, bsr, bt/s, bf/s, rts, rte, jmp, jsr, braf, bsrf */
static int delayed(u16 op) {
    return (op >> 12) == 0xA || (op >> 12) == 0xB || (op & 0xFD00) == 0x8D00 || op == 0x000B || op == 0x002B ||
           (op & 0xF0DF) == 0x400B || (op & 0xF0DF) == 0x0003;
}

static void flush(void) {
    for (int k = 0; k < p_npend; k++) {
        u32 ev = cur_ev(), thr = cur_thr();
        for (u32 j = 0; j < p_pend[k].n; j++) {
            u32 a = (p_pend[k].ea + j) & 0x1FFFFFFFu;
            if (!in_reg(a)) continue;
            u8 v = (u8)sa_rd8(a);
            printf("pst: %u ev %X thr %08X pc %08X %08X %02X %02X\n", (unsigned)p_field, ev, thr, p_pend[k].pc,
                   a | 0x80000000u, p_pend[k].old[j], v);
            p_touch[a - WLO] = p_epoch;
            p_shadow[a - WLO] = v;
        }
    }
    p_npend = 0;
}

/* two bytes outside the saved regions that a story start writes and the story code may read (the title's write set):
 * every load and store of them, once per field and pc ("pxr:" / "pxw:" F ev E thr T pc P ADDR V) */
static const u32 g_xw[][2] = {{0x0C78B39Du, 1}, {0x0C1BFF5Cu, 4}};
static u32 g_xlast[2][2][2]; /* [watch][load, store]: field, pc */
static void xwatch(u32 pc, const Acc *a, int n, int store) {
    for (int k = 0; k < n; k++) {
        u32 ea = a[k].ea & 0x1FFFFFFFu;
        for (int w = 0; w < 2; w++) {
            if (ea + a[k].n <= g_xw[w][0] || ea >= g_xw[w][0] + g_xw[w][1]) continue;
            if (g_xlast[w][store][0] == p_field && g_xlast[w][store][1] == pc) continue;
            g_xlast[w][store][0] = p_field;
            g_xlast[w][store][1] = pc;
            u32 v = g_xw[w][1] == 1 ? sa_rd8(g_xw[w][0]) : sa_rd32(g_xw[w][0] | 0x80000000u);
            printf("%s: %u ev %X thr %08X pc %08X %08X %X\n", store ? "pxw" : "pxr", (unsigned)p_field, cur_ev(),
                   cur_thr(), pc, g_xw[w][0] | 0x80000000u, (unsigned)v);
        }
    }
}

/* the save's packing code (it copies every flag into the save buffer; sceneprove.py leaves its reads out of a
 * scene's context and checks that they come only at a pack): its reads are all logged and do not count as a byte's
 * first read, so a later read by the game's own decisions in the same stretch is logged too */
static int is_packer(u32 pc) {
    pc |= 0x80000000u;
    return (pc >= 0x8C088470u && pc < 0x8C088C74u) || (pc >= 0x8C10CD74u && pc < 0x8C10CDDAu) ||
           (pc >= 0x8C10D180u && pc < 0x8C10D258u);
}

static void one(u32 pc, u16 op) {
    Acc ld[2], st[2];
    int nld, nst;
    decode(op, ld, &nld, st, &nst);
    xwatch(pc, ld, nld, 0);
    xwatch(pc, st, nst, 1);
    int pk = is_packer(pc);
    for (int k = 0; k < nld; k++) {
        if (!touches(ld[k].ea, ld[k].n)) continue;
        for (u32 j = 0; j < ld[k].n; j++) {
            u32 a = (ld[k].ea + j) & 0x1FFFFFFFu;
            if (!in_reg(a) || (!pk && p_touch[a - WLO] == p_epoch)) continue;
            if (!pk) p_touch[a - WLO] = p_epoch;
            printf("prd: %u ev %X thr %08X pc %08X %08X %02X\n", (unsigned)p_field, cur_ev(), cur_thr(), pc,
                   a | 0x80000000u, (unsigned)sa_rd8(a));
        }
    }
    for (int k = 0; k < nst && p_npend < 4; k++) {
        if (!touches(st[k].ea, st[k].n)) continue;
        p_pend[p_npend].pc = pc;
        p_pend[p_npend].ea = st[k].ea;
        p_pend[p_npend].n = st[k].n > 8 ? 8 : st[k].n;
        for (u32 j = 0; j < p_pend[p_npend].n; j++) p_pend[p_npend].old[j] = (u8)sa_rd8(st[k].ea + j);
        p_npend++;
    }
}

/* SA_PROVE_RACE (from the race-the-script research hook): frames and voices of the scene thread return at once */
static int r_racing;
static u32 r_ev = 0xFFFFFFFFu, r_reg_at, r_done_ev = 0xFFFFFFFFu, r_start;
static u64 r_frames, r_voice;

static void hook(u32 pc, int ctx) {
    if (p_prev) p_prev(pc, ctx);
    if (p_npend) flush();
    if (r_racing && sa_rd32(SK_CURTHR) == sa_rd32(SK_DESC + 4)) {
        if (pc == 0x8C04B3CCu || pc == 0x8C04B3E2u) { /* the voice wait's status read */
            if (g_cpu.r[0] != 0 && g_cpu.r[0] != 5) r_voice++;
            g_cpu.r[0] = 0;
        } else if (pc == 0x8C049A7Eu && g_cpu.r[14]) { /* the frame wait's count */
            r_frames += g_cpu.r[14];
            g_cpu.r[14] = 0;
        }
    }
    if (!p_on) return;
    /* who starts a scene: the play-event routine and the loader, with the event and the caller's return address */
    if (pc == 0x8C0903E8u || pc == 0x8C049882u)
        printf("pcall: %u %s ev %X pr %08X\n", (unsigned)p_field, pc == 0x8C0903E8u ? "play" : "load", g_cpu.r[4],
               g_cpu.pr);
    u16 op = mem_fetch16(pc);
    one(pc, op);
    if (delayed(op)) one(pc + 2, mem_fetch16(pc + 2)); /* the slot runs inside its branch (sh4_ops.h exec_slot) */
}

static void tasks_line(u32 f) {
    u32 h = 2166136261u, cnt = 0;
    static char buf[65536];
    size_t k = 0;
    for (u32 l = 0; l < 8; l++) {
        u32 t = sa_rd32(0x8C79EF8Cu + l * 4);
        h = (h ^ (0x100u + l)) * 16777619u;
        if (k + 4 < sizeof buf) k += (size_t)snprintf(buf + k, sizeof buf - k, " |%u", (unsigned)l);
        for (u32 guard = 0; t && (t & 0x1C000000u) == 0x0C000000u && guard < 4096; guard++) {
            u32 fn = sa_rd32(t + 16);
            for (int b = 0; b < 4; b++) h = (h ^ ((fn >> (8 * b)) & 0xFF)) * 16777619u;
            if (k + 10 < sizeof buf) k += (size_t)snprintf(buf + k, sizeof buf - k, " %08X", (unsigned)fn);
            cnt++;
            t = sa_rd32(t);
        }
    }
    printf("ptk: %u ctrl %u lv %u act %u n %u h %08X\n", (unsigned)f, (unsigned)sa_rd8(SA_V_CTRL),
           (unsigned)sa_rd16(SA_V_LEVEL), (unsigned)sa_rd16(SA_V_ACT), (unsigned)cnt, h);
    printf("ptl: %u%s\n", (unsigned)f, buf);
    buf[0] = 0;
}

void sceneprove_open(void) {
    const char *r = getenv("SA_PROVE_RACE");
    if (r) p_race = atoi(r);
    p_on = getenv("SA_PROVE") && getenv("SA_PROVE")[0] == '1';
    if (!p_on && p_race < 0) return;
    if (p_on) {
        p_touch = (u32 *)calloc(WHI - WLO, sizeof *p_touch);
        p_shadow = (u8 *)calloc(WHI - WLO, 1);
        if (!p_touch || !p_shadow) { fprintf(stderr, "SA_PROVE: out of memory\n"); exit(1); }
        for (u32 a = WLO; a < WHI; a++) p_shadow[a - WLO] = (u8)sa_rd8(a);
    }
    for (const char *p = getenv("SA_PROVE_TASKS"); p && *p && p_ntasks_at < 64;) {
        char *e;
        p_tasks_at[p_ntasks_at++] = (u32)strtoul(p, &e, 10);
        if (*e != ',') break;
        p = e + 1;
    }
    p_prev = g_interp_hook;
    g_interp_hook = hook;
    printf("prove: log %s, race %d (sceneprove.c; interpreter only; packer reads all logged)\n", p_on ? "on" : "off",
           p_race);
}

/* Boundary `frame` (fields 1..frame have run): the field's leftovers, the blind-spot check, the event lines. */
void sceneprove_boundary(u32 frame) {
    if (!p_on && p_race < 0) return;
    if (p_npend) flush();
    u32 ev = cur_ev();
    if (p_on) {
        for (u32 r = 0; r < NREG; r++)
            for (u32 a = g_reg[r][0]; a < g_reg[r][1]; a++) {
                u8 v = (u8)sa_rd8(a);
                if (v != p_shadow[a - WLO]) {
                    printf("pch: %u %08X %02X %02X\n", (unsigned)p_field, a | 0x80000000u, p_shadow[a - WLO], v);
                    p_shadow[a - WLO] = v;
                }
            }
        u32 ctrl = sa_rd8(SA_V_CTRL);
        int tk = ctrl != p_lctrl || ev != p_lev;
        static u32 p_trig;
        if (tk) p_trig = frame;
        else { /* samples after each change: the lists settle (or not) after control comes back */
            u32 d = frame - p_trig;
            tk = d == 30 || d == 60 || d == 120 || d == 240 || d == 480 || d == 960 || d == 1920;
        }
        for (int k = 0; k < p_ntasks_at; k++) tk |= p_tasks_at[k] == frame;
        if (ev != p_lev) {
            u32 sp = sa_rd32(0x8C79A234u), rec = sa_rd32(0x8C754B30u);
            int spok = (sp & 0x1C000000u) == 0x0C000000u, rok = (rec & 0x1C000000u) == 0x0C000000u;
            printf("pev: %u ev %X mode %X lv %u act %u ch %u story %08X step %08X rec %08X pos %04X place %04X\n",
                   (unsigned)frame, ev, (unsigned)sa_rd32(SA_V_GAMEMODE), (unsigned)sa_rd16(SA_V_LEVEL),
                   (unsigned)sa_rd16(SA_V_ACT), (unsigned)sa_rd16(SA_V_CHAR), (unsigned)sp,
                   (unsigned)(spok ? sa_rd32(sp + 4) : 0), (unsigned)rec, (unsigned)(rok ? sa_rd16(rec + 2) : 0),
                   (unsigned)(rok ? sa_rd16(rec + 10) : 0));
            p_epoch++;
        }
        if (tk) tasks_line(frame);
        p_lctrl = ctrl;
        static int p_start;
        int st = 0;
        for (u32 l = 0; l < 8 && !st; l++) {
            u32 t = sa_rd32(SK_TASKS + l * 4);
            for (u32 g = 0; t && (t & 0x1C000000u) == 0x0C000000u && g < SK_TASKS_MAX && !st; g++) {
                st = sa_rd32(t + 16) == SK_STARTTASK;
                t = sa_rd32(t);
            }
        }
        if (st != p_start) printf("pss: %u start %s\n", (unsigned)frame, st ? "on" : "off");
        p_start = st;
        static u32 p_ls = 0xFFFFFFFFu;
        u32 ls = sa_rd16(SA_V_LSTATE);
        if (ls != p_ls) printf("psl: %u lstate %X\n", (unsigned)frame, (unsigned)ls);
        p_ls = ls;
    }
    p_lev = ev;
    if (p_race >= 0) {
        u32 h = sa_rd32(SK_HANDLE);
        if (ev != r_ev) {
            if (r_racing)
                printf("prace: %u end EV%04X raced %u fields from %u, %llu frames and %llu voice waits cut\n",
                       (unsigned)frame, r_ev & 0xFFFF, (unsigned)(frame - r_start), (unsigned)r_start,
                       (unsigned long long)r_frames, (unsigned long long)r_voice);
            r_racing = 0;
            r_ev = ev;
            r_reg_at = 0;
        }
        if ((s32)ev >= 0 && h == SK_DESC && !r_reg_at) r_reg_at = frame;
        if (!r_racing && r_reg_at && r_done_ev != ev && frame >= r_reg_at + (u32)p_race) {
            u32 t = sa_rd32(SK_DESC + 4);
            if (t && sa_rd32(t + 32) == 1) {
                r_racing = 1;
                r_start = frame;
                r_done_ev = ev;
                r_frames = r_voice = 0;
                printf("prace: %u start EV%04X (registered at %u)\n", (unsigned)frame, ev & 0xFFFF, (unsigned)r_reg_at);
            }
        }
    }
    p_field = frame + 1;
}

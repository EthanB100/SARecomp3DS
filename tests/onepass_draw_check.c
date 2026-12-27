/* The forged test of the model draw's steps in one pass (host only; source/core/natives/onepass_draw.h): the loop over a
 * model's mesh sets (0x8C0376D0, ms_run) and what surrounds the draw's stages in a model (0x8C03700C, 0x8C037098, 0x8C037108,
 * md_run). Each case is a constructed state, run twice through the natives of game_native2.c, which this file includes whole:
 * with the new forms' bits of g_onepass off (the forms that go step by step, checked against the interpreter by the
 * native self-test) and with them on. Everything is compared: the whole CPU struct (registers, T, the instruction and store
 * counts, the idle detector), the store queues, QACR0/1, RAM (what the case can reach, all 16 MB in every 256th case) and
 * the events on the way, one by one.
 *
 * The stand-ins. The stages (the transform, the lights, the two textured strip routines and the two others) are made here: each
 * notes the state it is called with as an event (the CPU and the draw's own words), then does what a stage may do, drawn from
 * the case's own numbers: charges instructions, changes the registers a stage changes, sometimes others, sometimes writes over
 * any of the words the loop reads, leaves the slice nearly empty, comes back elsewhere, with an interrupt pending, after a store
 * into watched code, or in another FPU mode. mem_sq_flush notes the 32 bytes and QACR and does what mem.c's does, to the TA
 * or into main RAM, also over the words read next. An instruction for the interpreter ends the case (both forms must ask for
 * it in the same state). dg_run and the front cache are the real ones: some stages are not to be called.
 *
 * The cases: entered at the start, at the loop's head and where a stage returns; 1 to 5 sets with any flags; the masks on
 * and off; the same texture again or another; translucent sets with the alpha there or not, by byte and by word; models hidden,
 * thrown away by each of the cull's comparisons and seen; odd, foreign and overlapping addresses; watched lines, the one under
 * the loop's stack word and the last one under the vertices among them; short slices; an interrupt pending at the entry; both
 * rounding modes, with and without flush to zero; every combination of the two bits.
 *
 * What lies outside the picture (offscreen.h): the transform's stand-in puts the points of most models beyond one edge, or all
 * but one of them, in front of the near plane or on both sides of it. Every stage of a model drawn in one pass looks at
 * g_nj_out: set exactly for the models that lie outside, with their range of depths, by the mask's bits; elsewhere never.
 *
 * A case that differs is made once more, on empty RAM with all 16 MB put back between its two runs, and counts if it differs
 * again: one in some 200,000 gets the vertices' own pointer written over and stores where no window is.
 *
 *   clang -O2 -std=gnu11 -w -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource tests/onepass_draw_check.c
 *       -o build/tests/onepass_draw.exe
 *   build/tests/onepass_draw.exe CASES [SEED] [PLANT [CASE]]   (CASE: that one alone, with its events and what differs at each)
 *
 * PLANT k builds in a planted fault (OP_PLANT). In the sets: 1 one store too few counted for another texture, 2 one
 * instruction too few, 3 the scratch register r10 left as it was, 4 the set not read again after its header went out, 5
 * watched lines under the draw's words not looked at, 6 the vertex's alpha compared without its sign, 7 watched lines under
 * the vertices not looked at, 8 a set stopped at its header with one store too many, 9 the same with a wrong T, 10 the idle
 * detector's store count one off, 11 the list's pointer stored back to the other list's place, 12 another texture's size bits
 * left out, 13 a wrong QACR1, 23 the slice not looked at. In the model: 14 r14 missing among the registers saved, 15 a wrong r3
 * after the cull's fourth comparison, 16 one instruction too few without vertices, 17 the wrong sign at gbr + 40, 18 a wrong
 * fr11 after the fifth comparison, 19 a wrong r1 with masks, 20 the idle detector's address wrong, 21 a stage's FPU mode not
 * looked at, 22 the line of the last saved word not looked at, 24 the slice not looked at, 27 an interrupt pending at the entry
 * not looked at, 29 a model's g_nj_out.on left set for the next one, 30 the points behind the near plane not looked at, 31 the
 * picture's size not looked at. In the sets again: 25 the line under the loop's stack word not looked at, 26 the last line under the vertices
 * not looked at, 28 an interrupt pending at the entry not looked at. The run must then find a mismatch: that is its OK, and
 * its end. Last line: "onepass_draw: OK ..." (exit 0) or "onepass_draw: FAIL ..." (exit 1). With no plant every way named in
 * onepass_draw.h (OP_SEEN) must have been taken. */
static int g_plant;
#define OP_PLANT(k) (g_plant == (k))
static void way_taken(const char *name);
#define OP_SEEN(name) way_taken(name)
#define nj_transform t_transform
#define nj_light t_light
#define nj_tex_strips t_tex_strips
#define nj_clip_walk t_clip_walk
#define nj_clipper t_clipper
#include "core/natives/game_native2.c"
#include "core/video/drawglue.c"
#include "game_native2_alone.h"
#include <fenv.h>
#include <stdarg.h>
#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64)
#include <xmmintrin.h>
#define FLUSH_ZERO(on) _mm_setcsr((_mm_getcsr() & ~0x8040u) | ((on) ? 0x8040u : 0))
#else
#define FLUSH_ZERO(on) ((void)(on))
#endif

/* ---- random ---- */
static u64 g_x, g_sx;       /* the case's numbers; the stand-ins' own, the same in both runs */
static u32 next(u64 *x) { *x ^= *x << 13; *x ^= *x >> 7; *x ^= *x << 17; return (u32)(*x >> 16); }
static u32 rnd(void) { return next(&g_x); }
static u32 below(u32 n) { return (u32)(((u64)rnd() * n) >> 32); }
static int one_in(u32 n) { return below(n) == 0; }
static u32 srnd(void) { return next(&g_sx); }
static u32 sbelow(u32 n) { return (u32)(((u64)srnd() * n) >> 32); }
static int s_one_in(u32 n) { return sbelow(n) == 0; }
#define PICK(...) ((const u32[]){__VA_ARGS__}[below(sizeof((const u32[]){__VA_ARGS__}) / 4)])

/* ---- the ways taken ---- */
static struct { const char *name; u64 n; } g_seen[64];
static int g_count_ways;
static int g_md;            /* in a model drawn in one pass (md_draw), by the ways it takes */
static void way_taken(const char *name) {
    int i = 0;
    if (!strncmp(name, "model: drawn", 12)) g_md = 1;
    if (!strcmp(name, "model: a stage left elsewhere") || !strcmp(name, "model: the steps go on after a stage") ||
        !strcmp(name, "model: no vertices") || !strcmp(name, "model: the end")) g_md = 0;
    if (!g_count_ways) return;
    while (g_seen[i].name && strcmp(g_seen[i].name, name)) i++;
    g_seen[i].name = name;
    g_seen[i].n++;
}
static const char *const k_ways[] = {
    "sets: entered", "sets: from the loop's head", "sets: the end", "sets: the first declined", "sets: a later one declined",
    "set: plain", "set: textured", "set: translucent", "set: translucent, textured", "set: another texture",
    "set: stopped at its header", "set: to an untextured strip routine", "set: its stage not ready",
    "set: its stage left elsewhere", "fade: the alpha is there", "fade: written", "fade: declined",
    "cull: 1 near", "cull: 2 far", "cull: 3 one side", "cull: 4 the other side", "cull: 5 above or below", "cull: 6 the last",
    "model: drawn, entry 0", "model: drawn, entry 1", "model: drawn, entry 2", "model: no vertices",
    "model: a stage left elsewhere", "model: the steps go on after a stage", "model: the end",
    "model: outside, clear of the near plane", "model: outside, at the near plane",
};

/* ---- the RAM the draw uses ---- */
typedef struct { u32 lo, hi; } Reg;
#define DATA0 0x900000u
#define DATA1 0x013000u
#define LISTR 0xF70000u
static const Reg k_reg[] = {
    {0x00F000u, 0x010100u}, {DATA1, DATA1 + 0x2000u}, {0x037900u, 0x037A00u}, {0x038F00u, 0x038F40u}, {0x673380u, 0x673400u},
    {0x754E00u, 0x754E20u}, {0x760000u, 0x760400u}, {0x7AC800u, 0x7AD800u}, {0x88F500u, 0x88FC40u}, {0x890000u, 0x890100u},
    {0x898000u, 0x898200u}, {0x8FFDC0u, 0x8FFF00u}, {DATA0, DATA0 + 0x4000u}, {LISTR, LISTR + 0x1000u},
};
#define NREG (sizeof k_reg / sizeof k_reg[0])
/* the same and, for the case, the places its pointers lead to */
static Reg g_reg[NREG + 16];
static u32 g_nreg;
static void window(u32 a, u32 n) {
    const u32 lo = a & (RAM_SIZE - 1), hi = lo + n;
    g_reg[g_nreg++] = (Reg){lo, hi < RAM_SIZE ? hi : RAM_SIZE};
    if (hi > RAM_SIZE) g_reg[g_nreg++] = (Reg){0, hi - RAM_SIZE};
}
static u8 *g_save, *g_after;
static void ram_copy(u8 *to, const u8 *from, int all) {
    if (all) { memcpy(to, from, RAM_SIZE); return; }
    for (u32 i = 0; i < g_nreg; i++) memcpy(to + g_reg[i].lo, from + g_reg[i].lo, g_reg[i].hi - g_reg[i].lo);
}
static u32 ram_diff(const u8 *a, const u8 *b, int all) {
    for (u32 i = 0; i < (all ? 1 : g_nreg); i++) {
        const u32 lo = all ? 0 : g_reg[i].lo, hi = all ? RAM_SIZE : g_reg[i].hi;
        if (!memcmp(a + lo, b + lo, hi - lo)) continue;
        for (u32 o = lo; o < hi; o++) if (a[o] != b[o]) return o;
    }
    return ~0u;
}
static void w32(u32 o, u32 v) { memcpy(g_ram_arr + (o & (RAM_SIZE - 1)), &v, 4); }
static void w16(u32 o, u32 v) { const u16 h = (u16)v; memcpy(g_ram_arr + (o & (RAM_SIZE - 1)), &h, 2); }
static u32 r32(u32 o) { u32 v; memcpy(&v, g_ram_arr + (o & (RAM_SIZE - 1)), 4); return v; }
static void wf(u32 o, f32 v) { memcpy(g_ram_arr + (o & (RAM_SIZE - 1)), &v, 4); }

/* ---- the events ---- */
enum { EV_FLUSH = 1, EV_STAGE = 16, EV_STEP = 64, EV_IO, EV_CHAIN };
typedef struct { u32 what, at; u64 h; } Ev;
#define NEV 256
#define EV_END 48       /* after so many the stand-ins ask for an interrupt: a loop without end stops, in both runs at the same place */
static Ev g_ev[2][NEV];
static Sh4 *g_ev_cpu;           /* the CPU at every event, for the one case looked at */
static u8 *g_ev_ram;
static int g_nev[2], g_run, g_end;
static u64 mix(u64 h, const void *p, size_t n) {
    const u8 *b = p;
    for (; n >= 8; n -= 8, b += 8) { u64 v; memcpy(&v, b, 8); h = (h ^ v) * 0x9E3779B97F4A7C15ull; h ^= h >> 29; }
    for (; n; n--, b++) h = (h ^ *b) * 0x100000001B3ull;
    return h;
}
static void ev(u32 what, u32 at, u64 h) {
    const int i = g_nev[g_run]++;
    if (i < NEV) g_ev[g_run][i] = (Ev){what, at, h};
    if (i < NEV && g_ev_cpu) {
        g_ev_cpu[g_run * NEV + i] = g_cpu;
        for (u32 k = 0; k < 16; k++) g_ev_cpu[g_run * NEV + i].idle_snap[k] = g_sq[k];
        memcpy(g_ev_ram + (g_run * NEV + i) * 0x1000u, g_ram_arr + 0x8FFDC0u, 0x140u);
        memcpy(g_ev_ram + (g_run * NEV + i) * 0x1000u + 0x200u, g_ram_arr + 0x890000u, 0x100u);
        memcpy(g_ev_ram + (g_run * NEV + i) * 0x1000u + 0x300u, g_ram_arr + 0x673380u, 0x80u);
        memcpy(g_ev_ram + (g_run * NEV + i) * 0x1000u + 0x400u, g_ram_arr + 0x7AC800u, 0x200u);
        memcpy(g_ev_ram + (g_run * NEV + i) * 0x1000u + 0x800u, g_ram_arr + 0x00F200u, 0x800u);
    }
    if (i >= EV_END) g_cpu.irq_dirty = 1;
}
/* the CPU and the draw's own words, the stack, the vertices */
static u64 state_hash(const Sh4 *c) {
    u64 h = mix(1, c, sizeof *c);
    h = mix(h, g_ram_arr + 0x00F000u, 0x1100u);
    h = mix(h, g_ram_arr + 0x673380u, 0x80u);
    h = mix(h, g_ram_arr + 0x7AC800u, 0x200u);
    h = mix(h, g_ram_arr + 0x890000u, 0x100u);
    h = mix(h, g_ram_arr + 0x8FFDC0u, 0x140u);
    h = mix(h, g_sq, sizeof g_sq);
    return mix(h, &g_p4[0][14], 8);
}

/* ---- memory outside the plain paths ---- */
/* The words a case writes through stay pointers into its windows, whatever is written there: the vertices' (gbr + 60), the
 * list pointer's address (0x8C89006C) and Kamui's two. */
#define LISTW 0x89006Cu
#define KCTX0 0x88FBF4u
#define KCTX1 0x88FC14u
#define REACH 0x3C000u          /* how far the vertex loop can get in a case's slice (SLICE / 11 passes of 64 bytes) */
#define SLICE 40000
static u32 g_vp;                /* where the vertices' pointer lies in this case */
static u32 keep(u32 o, u32 v) {
    if (o == g_vp) return 0x8C7AC800u + (v & 0x3FFu);
    if (o == LISTW) return 0x8C890040u + (v & 0x3Cu);
    if (o == KCTX0 || o == KCTX1) return 0x8C898000u + (v & 0x1C0u);
    return v;
}
/* A store the stand-ins make: anywhere in RAM, undone from a list after the run; both runs must make the same ones. */
static struct { u32 o, v, n; } g_undo[8192];
static u32 g_nundo;
static u64 g_puts[2];
static void put(u32 a, u32 v, u32 n) {
    const u32 o = a & (RAM_SIZE - 1);
    if (g_code_line[o >> 5]) { g_cpu.code_gen++; g_cpu.irq_dirty |= s_one_in(3); }
    if (n == 4) v = keep(o, v);
    if (g_nundo == sizeof g_undo / sizeof g_undo[0]) { printf("onepass_draw: FAIL too many stores\n"); exit(1); }
    g_undo[g_nundo].o = o;
    g_undo[g_nundo].n = n;
    memcpy(&g_undo[g_nundo++].v, g_ram_arr + o, n);
    memcpy(g_ram_arr + o, &v, n);
    g_puts[g_run] = (g_puts[g_run] ^ ((u64)v << 32 | (o ^ n << 28))) * 0x9E3779B97F4A7C15ull;
}
static void undo(void) { while (g_nundo) { g_nundo--; memcpy(g_ram_arr + g_undo[g_nundo].o, &g_undo[g_nundo].v, g_undo[g_nundo].n); } }
static u32 io_read(u32 a) { return (a ^ 0x5A5A1234u) * 0x9E3779B1u; }
u8 mem_read8_slow(u32 a) { return (u8)io_read(a); }
u16 mem_read16_slow(u32 a) { return (u16)io_read(a); }
u32 mem_read32_slow(u32 a) { return a - 0xFF000038u < 8u ? g_p4[0][(a & 0xFF) >> 2] : io_read(a); }
static u32 other(u32 a, u32 v, u32 n) {
    if (MEM_RAM(a)) { put(a, v, n); return 0; }
    if (a - 0xFF000038u < 8u) g_p4[0][(a & 0xFF) >> 2] = v;     /* QACR0, QACR1 */
    else ev(EV_IO, a, v);
    return 1;
}
u32 mem_w8_other(u32 a, u8 v) { return other(a, v, 1); }
u32 mem_w16_other(u32 a, u16 v) { return other(a, v, 2); }
u32 mem_w32_other(u32 a, u32 v) { return other(a, v, 4); }

void mem_sq_flush(u32 a) {
    const u32 sq = a >> 5 & 1u, dst = (g_p4[0][14 + sq] >> 2 & 7u) << 26 | (a & 0x03FFFFE0u);
    u64 h = mix(dst, g_sq + 8 * sq, 32);
    ev(EV_FLUSH, dst, mix(h, &g_p4[0][14], 8));
    if (MEM_RAM(dst)) {
        for (u32 i = 0; i < 8; i++) put(dst + 4 * i, g_sq[8 * sq + i], 4);
        g_cpu.mem_stores += 8;
    }
    if (s_one_in(40)) g_cpu.irq_dirty = 1;
    if (s_one_in(60)) g_cpu.code_gen++;
}

/* ---- the stages ---- */
static u32 data_at(u32 (*b)(u32), u32 n) {      /* a place for n bytes of model data, in one of the two mirrors */
    const u32 o = b(5) ? DATA0 + 4 * b((0x4000u - n) / 4) : DATA1 + 4 * b((0x2000u - n) / 4);
    return (b(3) ? 0x8C000000u : 0x0C000000u) | o;
}
static void scribble(void) {        /* any word the draw reads, over with something it could hold */
    static const u32 k_at[][2] = {{0x8FFE00u, 0x90u}, {0x890040u, 0x40u}, {0x6733C0u, 16}, {0x00F200u, 0x600u}, {0x7AC820u, 0x100u},
                                  {DATA0, 0x4000u}, {DATA1, 0x2000u}, {0x88F530u, 0x80u}, {0x037980u, 16}};
    const u32 i = sbelow(9), v = srnd(), o = k_at[i][0] + 4 * sbelow(k_at[i][1] / 4);
    w32(o, keep(o, s_one_in(2) ? v : s_one_in(2) ? data_at(sbelow, 256) : v & 0x03FFFFE0u));
}
enum { T_TR, T_LT, T_TX, T_CW, T_UT, T_UC };
/* What lies outside the picture: the points as the transform leaves them, and what g_nj_out must then hold in a model drawn
 * in one pass (offscreen.h's own answers are checked in tests/offscreen_check.c). */
static struct { u32 on, zlo, zhi; } g_want;
static long g_out_bad, g_out_n[2];
static void points(Sh4 *c) {
    const u32 mo = c->r[4] & (RAM_SIZE - 1), vp = r32(g_vp) & (RAM_SIZE - 1), nv = r32(mo + 8);
    if (!(mo & 3u) && !(vp & 3u) && vp - 0x7AC800u < 0x420u && nv - 1u < 40u) {
        const u32 e = sbelow(5), odd = s_one_in(3) ? sbelow(nv) : ~0u, near = s_one_in(3);
        u32 behind = 0;
        for (u32 i = 0; i < nv; i++) {
            f32 w = 0.001f + (f32)sbelow(900) / 1000.0f, v[2] = {(f32)sbelow(480), (f32)sbelow(480)};
            if (near && s_one_in(3)) { behind++; w = s_one_in(2) ? 1.0f + (f32)sbelow(50) : -w; }
            if (e < 4 && i != odd) {
                const f32 at = (f32[]){-32, 672, -32, 512}[e], far = 0.01f + (f32)sbelow(s_one_in(4) ? 3000 : 90000) / 100.0f;
                v[e >> 1] = (e & 1) == (w > 0) ? at + far : at - far;
            }
            for (u32 k = 0; k < 2; k++) wf(vp + 16 * i + 4 * k, v[k]);
            wf(vp + 16 * i + 8, w);
        }
        if (near) c->r[13] = behind;
    }
    g_want.on = 0;
    const u32 vo = dw_at(r32(g_vp));
    if (!g_offscreen || !g_ta_640 || !DW_VERT(vo) || (vo & 3u) || nv - 1u >= 0x1000u) return;
    u32 m = 15, lo = 0xFFFFFFFFu, hi = 0;
    /* with the wide sides too, the first point must lie beyond a narrow one (behind the eye a wide side holds more) */
    const u32 q[3] = {r32(vp), r32(vp + 4), r32(vp + 8)};
    if (g_off_wide && !off_code((const OffU32 *)q)) m = 0;
    for (u32 i = 0; i < nv; i++) {
        const u32 w = r32(vp + 16 * i + 8);
        u32 p[3] = {r32(vp + 16 * i), r32(vp + 16 * i + 4), w};
        m &= g_off_wide ? off_code_wide((const OffU32 *)p) : off_code((const OffU32 *)p);
        if (c->r[13] && w - 0x00800000u >= 0x3EFFFFFFu) continue;
        if (w < lo) lo = w;
        if (w > hi) hi = w;
    }
    if (c->r[13] ? !(g_offscreen & NJO_NEAR) : !(g_offscreen & NJO_CLEAR) || lo < 0x00800000u || hi > 0x7149F2CAu) return;
    g_want.on = m != 0;
    g_want.zlo = lo;
    g_want.zhi = hi;
}
static void out_look(void) {        /* at every stage after the transform, and at the end of a case */
    const u32 want = g_md && g_want.on;
    g_out_bad += g_nj_out.on != want || (want && (g_nj_out.zlo != g_want.zlo || g_nj_out.zhi != g_want.zhi));
    g_out_n[want]++;
}
static void stage(Sh4 *c, int id) {
    const u32 pc = c->pc, ret = c->pr;
    if (g_run && id != T_TR) out_look();
    way_taken(g_dg_ret ? "(stages called)" : "(stages dispatched)");
    ev(EV_STAGE + (u32)id, pc, state_hash(c));
    const s32 n = 1 + (s32)sbelow(400);
    c->slice_left -= n;
    c->native_insns += (u32)n;
    c->mem_stores += sbelow(50);
    /* the scratch registers; the strip routines give back where the list goes on */
    for (u32 i = 0; i < 16; i++)
        if ((id <= T_LT ? 0x1F03u | 0xE0u : 0x5FF3u & ~0x90u) >> i & 1u) if (!s_one_in(3)) c->r[i] = srnd();
    for (u32 i = 0; i < 12; i++) if (!s_one_in(3)) c->fr[i] = srnd();
    if (id >= T_TX) c->r[0] = 0xE0000000u | ((c->r[14] + 32 * sbelow(64)) & 0x03FFFFE0u) | (s_one_in(40) ? sbelow(32) : 0);
    c->macl = srnd();
    c->fpul = srnd();
    SETT(srnd() & 1);
    if (s_one_in(3)) for (u32 i = 1 + sbelow(3); i; i--) scribble();
    if (s_one_in(20)) c->r[((const u8[]){2, 3, 7, 13})[sbelow(4)]] = s_one_in(2) ? srnd() : data_at(sbelow, 256);
    if (s_one_in(20)) c->r[4] = s_one_in(3) ? srnd() : data_at(sbelow, 64);
    if (s_one_in(20)) c->fr[12 + sbelow(4)] = srnd();
    c->pc = ret;
    if (s_one_in(30)) c->irq_dirty = 1;
    if (s_one_in(40)) c->code_gen++;
    if (s_one_in(40)) c->fpscr ^= s_one_in(2) ? FPSCR_PR : FPSCR_SZ;
    if (s_one_in(20)) c->slice_left = (s32)sbelow(320) - 20;
    if (s_one_in(40)) c->pc = s_one_in(2) ? 0x8C0376DAu : srnd() & ~1u;
}
void t_transform(Sh4 *c) {
    if (g_run) g_out_bad += g_nj_out.on != 0;
    stage(c, T_TR);
    points(c);
}
void t_light(Sh4 *c) { stage(c, T_LT); }
void t_tex_strips(Sh4 *c) { stage(c, T_TX); }
void t_clip_walk(Sh4 *c) { stage(c, T_CW); }
void t_clipper(Sh4 *c) { stage(c, T_CW); }
/* an instruction for the interpreter: the case ends here */
static void t_op(Sh4 *c, u16 op) { ev(EV_STEP, c->cur_pc, state_hash(c)); g_end = 1; }

/* A block reached by a chain (native_common.h) instead of by a return: where a stage returns it must not happen while g_dg_ret
 * is set. The dispatcher goes on from the same PC. */
static void t_chained(Sh4 *c) { ev(EV_CHAIN, c->pc, g_dg_ret); }

/* ---- the dispatcher ---- */
static void drive(Sh4 *c) {
    g_end = 0;
    for (int first = 1; !g_end && (first || !c->irq_dirty) && !c->stop && c->slice_left > 0; first = 0) {
        const u32 pc = c->pc;
        RecompFront fe;
        if (pc == 0x8C037294u) t_transform(c);
        else if (pc == 0x8C037350u) t_light(c);
        else if (pc == 0x8C037990u) t_tex_strips(c);
        else if (pc == 0x8C037CCCu) t_clip_walk(c);
        else if (pc == 0x8C037C3Cu) stage(c, T_UT);
        else if (pc == 0x8C038668u) stage(c, T_UC);
        else if ((pc - 0x8C037000u < 0x1000u || pc - 0x8C605CECu < 0x100u) && game_native2_lookup(pc, &fe)) fe.fn(c);
        else break;
    }
}

/* ---- the cases ---- */
static f32 rf(void) {
    switch (below(24)) {
    case 0: return u2f(PICK(0u, 0x80000000u, 0x7F800000u, 0xFF800000u, 0x7FC00000u, 0x7F800001u, 1u, 0x80000001u, 0x007FFFFFu));
    case 1: return u2f(rnd());
    case 2: case 3: return (f32)(s32)(below(41) - 20u);
    default: return (f32)((s32)rnd() / 2147483648.0 * PICK(1, 4, 60, 400));
    }
}
static u32 mirror(u32 o) { return PICK(0x8C000000u, 0x8C000000u, 0x8C000000u, 0x0C000000u, 0x0C000000u, 0xAC000000u, 0x8D000000u) | o; }
static u32 any_at(void) {       /* an address the tests must not take, or one they may */
    switch (below(8)) {
    case 0: return rnd();
    case 1: return mirror(4 * below(RAM_SIZE / 4));
    case 2: return 0x8C000000u | PICK(0x8FFE00u, 0x890040u, 0x6733C0u, 0x00F200u, 0x7AC820u, 0x760000u) + 4 * below(32);
    case 3: return 0x8C000000u | PICK(0xFFFFF0u, 0xFFFFD8u, 0xFEFFFCu, 0xFF0000u, 0x65FFFCu, 0x660000u, 0x00FFFCu, 0x010000u, 0x8FFFFCu);
    default: return data_at(below, 256) + (one_in(4) ? 1 + below(3) : 0);
    }
}
static Sh4 g_in;
static u32 g_in_sq[16], g_in_q[2], g_in_ok, g_in_gen;
static int g_in_glue, g_rm, g_fz, g_in_off, g_in_wide, g_in_640;
static u64 g_in_sx;
static u32 g_line_at[8], g_nline;

static const u32 k_mesh_ret[] = {0x8C0377FAu, 0x8C037816u, 0x8C037836u, 0x8C037852u};
static const u32 k_model_ret[] = {0x8C037048u, 0x8C037052u, 0x8C03705Au, 0x8C037060u, 0x8C037064u, 0x8C03706Au, 0x8C0370D4u,
                                  0x8C0370DEu, 0x8C0370E2u, 0x8C037126u, 0x8C03715Au, 0x8C03715Eu};
static void forge(void) {
    Sh4 *const c = &g_in;
    for (u32 i = 0; i < g_nline; i++) g_code_line[g_line_at[i]] = 0;
    g_nline = 0;
    /* RAM: noise of plausible words, then the draw's */
    for (u32 i = 0; i < NREG; i++) if (one_in(4)) for (u32 o = k_reg[i].lo; o < k_reg[i].hi; o += 4) w32(o, rnd());
    const u32 M = data_at(below, 40), S = data_at(below, 24 * 6), A = data_at(below, 20 * 9), L1 = data_at(below, 4),
              L2 = data_at(below, 12 * 9);
    const u32 ns = one_in(30) ? below(3) * 0x7FFFu : 1 + below(5);
    for (u32 i = 0; i < 6; i++) w16(S + 24 * i, rnd() << 14 | (one_in(60) ? rnd() & 0x3FFF : below(8)));
    u32 alpha = 0;
    for (u32 i = 0; i < 9; i++) {
        const u32 at = A + 20 * i;
        u32 f = rnd() & ~(1u << 20 | 1u << 21 | 1u << 25);
        if (!one_in(6)) f |= 1u << 21;
        if (one_in(3)) f |= 1u << 20;
        if (one_in(4)) f |= 1u << 25;
        w32(at, rnd());
        if (i == below(9)) alpha = g_ram_arr[(at + 3) & (RAM_SIZE - 1)];
        w32(at + 12, (rnd() & 0xC0000000u) | (one_in(80) ? rnd() & 0x3FFFFFFFu : below(8)));
        w32(at + 16, f);
    }
    for (u32 i = 0; i < 8; i++) {
        w32(0x760000u + 64 * i, below(3) + 0x100);
        w32(0x760000u + 64 * i + 8, rnd());
        w32(0x760000u + 64 * i + 12, rnd());
        w32(L2 + 12 * i + 8, one_in(60) ? any_at() : (one_in(3) ? 0x0C000000u : 0x8C000000u) | (0x760000u + 64 * i));
    }
    w32(0x6733C0u, one_in(60) ? any_at() : L1);
    w32(0x6733CCu, below(3) + 0x100);
    w32(L1, one_in(60) ? any_at() : L2);
    w32(M + 8, one_in(10) ? PICK(0, 0xFFFFFFFFu, 0x80000000u, 1000, 5000, 1, 4, 5) : 1 + below(40));
    w32(M + 12, one_in(60) ? any_at() : S);
    w32(M + 16, one_in(60) ? any_at() : A);
    w16(M + 20, ns);
    for (u32 i = 0; i < 3; i++) wf(M + 24 + 4 * i, rf());
    wf(M + 36, one_in(4) ? rf() : fabsf(rf()) * 0.25f);
    const int inside = below(3) != 0;       /* a model in front of the camera (xf below) */
    if (inside) {
        for (u32 i = 0; i < 2; i++) wf(M + 24 + 4 * i, rf() * 0.03f);
        wf(M + 32, 12.0f + (f32)below(80));
        wf(M + 36, 1.0f + (f32)below(8));
    }
    /* the words at gbr */
    const u32 G = 0x8FFE00u, P = 0x890040u, K = 0x88F530u;
    wf(G + 8, one_in(4) ? rf() : 320.0f);
    wf(G + 12, one_in(4) ? rf() : 240.0f);
    wf(G + 16, one_in(4) ? rf() : PICK(1, 2, 10));
    w32(G + 28, one_in(3) ? 0 : one_in(4) ? rnd() : 1);
    w32(G + 32, one_in(3) ? rnd() : 0xFFFFFFFFu);
    w32(G + 36, one_in(3) ? rnd() & rnd() : 0x2000u);
    w32(G + 40, one_in(6) ? PICK(0, 1, 2, 0x80000000u, 0x7FFFFFFFu) : 0xFFFFFFFFu);
    w32(G + 64, 0x8C03D760u + 4 * below(4));
    for (u32 i = 0; i < 12; i++) w32(G + 0x5C + 4 * i, rnd());
    for (u32 i = 0; i < 12; i++) w32(P + 4 * i, rnd());
    w32(P + 20, (one_in(4) ? rnd() & 0xFC000000u : 0x10000000u) | (rnd() & 0x00FFFFE0u) | (one_in(40) ? below(32) : 0));
    u32 l = LISTR + 32 * below(0x60);
    if (one_in(5))
        l = PICK(S, A, M, L1, L2, G, G + 32, G + 64, G + 96, P, P + 32, 0x6733C0u, 0x7AC820u, 0x00F200u, 0x037980u, K, 0x760000u) &
            0xFFFFE0u;
    w32(P + 24, (one_in(5) ? 0x10000000u : one_in(6) ? rnd() & 0xFC000000u : 0xAC000000u) | (l & 0x03FFFFE0u) |
                (one_in(40) ? below(32) : 0));
    w32(P + 40, rnd() & 0xFC000000u);
    w32(P + 44, one_in(30) ? any_at() : 0x8C890054u + 4 * below(2));
    /* the cull's words, Kamui's pointers, the constants of the alpha */
    wf(K, one_in(6) ? rf() : 320.0f);
    wf(K + 4, one_in(6) ? rf() : 240.0f);
    wf(K + 0x10, one_in(6) ? rf() : 0.0f);
    wf(K + 0x14, one_in(6) ? rf() : 0.0f);
    wf(K + 0x18, one_in(6) ? rf() : 640.0f);
    wf(K + 0x1C, one_in(6) ? rf() : 480.0f);
    wf(K + 0x24, one_in(6) ? rf() : PICK(100, 400));
    w32(K + 0x3C, rnd());
    w32(K + 0x70, one_in(3) ? rnd() : 0xFFFFFFFFu);
    w32(K + 0x74, one_in(3) ? rnd() & rnd() : 0x2000u);
    wf(K + 0x78, one_in(3) ? rf() / 100.0f : 0.0f);
    w32(0x88FBF4u, one_in(30) ? any_at() : 0x8C898000u);
    w32(0x88FC14u, one_in(30) ? any_at() : 0x8C898100u);
    wf(0x038F10u, one_in(30) ? rf() : 1.0f / 255.0f);
    wf(0x038F1Cu, one_in(30) ? rf() : 255.0f);
    w32(0x754E08u, one_in(8) ? rnd() : 0);
    for (u32 i = 0; i < 4; i++) w32(0x037980u + 4 * i, one_in(4) ? rnd() : (const u32[]){3, 4, 0, 0}[i]);
    /* the vertices: the alpha of one of the materials, or not */
    for (u32 i = 0; i < 8; i++) w32(0x7AC820u + 12 + 16 * i, one_in(2) ? alpha << 24 | 0xFFFFFFu : rnd());
    /* the CPU */
    c->fpscr = one_in(60) ? PICK(0x000C0001u, 0x00140001u) : 0x00040000u | below(2) | (one_in(10) ? FPSCR_FR : 0);
    g_rm = c->fpscr & 1;
    g_fz = below(2);
    for (u32 i = 0; i < 16; i++) {
        c->r[i] = rnd();
        c->fr[i] = f2u(rf());
        c->xf[i] = f2u(one_in(20) ? rf() : (i % 5 ? 0.3f : 1.0f) * rf() * 0.02f);
    }
    if (inside || one_in(3)) for (u32 i = 0; i < 16; i++) c->xf[i] = f2u(i % 5 == 0 ? 1.0f : i >= 12 ? rf() * 0.2f : 0.0f);
    if (inside && one_in(3)) {              /* one of the cull's six comparisons at its very edge: both sides equal */
        fesetround(g_rm ? FE_TOWARDZERO : FE_TONEAREST);
#define AT(o) u2f(r32(o))
#define ROW(i) FCANON(u2f(c->xf[i]) * AT(M + 24) + u2f(c->xf[4 + i]) * AT(M + 28) + u2f(c->xf[8 + i]) * AT(M + 32) + \
                      u2f(c->xf[12 + i]) * 1.0f)
        volatile f32 x = ROW(0), y = ROW(1), z = ROW(2), rad = AT(M + 36);
        const u32 k = below(6);
        if (k == 0) { volatile f32 v = z + rad; wf(0x8FFE00u + 16, v); }
        if (k == 1) { volatile f32 v = z - rad; wf(0x88F530u + 0x24, v); }
        volatile f32 z2 = z + rad, f5 = 1.0f / z2, f6 = AT(0x8FFE00u + 8) * f5;
        volatile f32 x2 = x + rad, x1 = x - rad, y2 = y + rad, y1 = y - rad;
        x2 = x2 * f6; x2 = x2 + AT(0x88F530u);
        x1 = x1 * f6; x1 = x1 + AT(0x88F530u);
        volatile f32 f7 = AT(0x8FFE00u + 12) * AT(0x88F530u);
        f7 = f7 * f5;
        y2 = y2 * f7; y2 = y2 + AT(0x88F534u);
        y1 = y1 * f6; y1 = y1 + AT(0x88F534u);
        if (k == 2) wf(0x88F540u, x2);
        if (k == 3) wf(0x88F548u, x1);
        if (k == 4) wf(0x88F544u, y2);
        if (k == 5) wf(0x88F548u, y1);
#undef ROW
#undef AT
        fesetround(FE_TONEAREST);
    }
    for (u32 i = 0; i < 8; i++) c->r_bank[i] = rnd();
    c->vbr = rnd(); c->ssr = rnd(); c->spc = rnd(); c->mach = rnd(); c->macl = rnd(); c->fpul = rnd();
    c->gbr = one_in(50) ? PICK(0x0C8FFE00u, 0x8C8FFE04u, 0x8C8FFDE0u) : 0x8C8FFE00u;
    /* the vertices: at their place, or anywhere, but not where writing them could reach one of the pointers */
    g_vp = (c->gbr + 60) & (RAM_SIZE - 1);
    u32 vp = 0x8C7AC820u;
    if (one_in(4)) vp += 4 * below(8);          /* (also across a line's edge) */
    if (one_in(12)) {
#define NEAR(o) (((o) - vp) % RAM_SIZE < REACH + 16)
        do vp = one_in(2) ? any_at() : 0x8C7AC800u + below(0x400);
        while (NEAR(g_vp) || NEAR(LISTW) || NEAR(KCTX0) || NEAR(KCTX1));
#undef NEAR
    }
    w32(g_vp, vp);
    c->sr = 0x40000000u | (rnd() & 0x303u);
    c->pr = one_in(4) ? 0x8C0376DAu : 0x8C100000u | (rnd() & 0xFFFEu);
    c->r[4] = one_in(40) ? any_at() : M;
    c->r[14] = c->r[4];
    c->r[2] = one_in(40) ? any_at() : S;
    c->r[3] = one_in(40) ? any_at() : A;
    c->r[7] = ns;
    c->r[13] = one_in(4) ? rnd() : below(3) ? 0 : 1;
    c->r[15] = one_in(20) ? any_at() : 0x8C00F200u + 4 * below(0x100);
    if (one_in(60)) c->r[15] = PICK(0x8C010000u, 0x8C010004u, 0x8C000000u, 0x8C000004u, 0x0C00F300u, 0x8D00F300u);
    c->slice_left = one_in(3) ? 1 + (s32)below(3000) : SLICE;
    c->irq_dirty = one_in(40);
    c->stop = 0;
    c->mem_stores = rnd();
    c->code_gen = rnd();
    c->idle_target = PICK(0x8C0376DAu, 0x8C036FFCu, 0xFFFFFFFFu);
    c->idle_stores = one_in(3) ? c->mem_stores : rnd();
    c->idle_valid = below(2);
    c->idle_passes = below(9);
    for (u32 i = 0; i < IDLE_WORDS; i++) c->idle_snap[i] = rnd();
    switch (below(10)) {
    case 0: case 1: case 2: c->pc = 0x8C0376D0u; break;
    case 3: c->pc = 0x8C0376DAu; break;
    case 4: c->pc = k_mesh_ret[below(4)]; c->r[0] = 0xE0000000u | (rnd() & 0x03FFFFE0u); break;
    case 5: case 6: c->pc = 0x8C03700Cu; break;
    case 7: c->pc = 0x8C037098u; break;
    case 8: c->pc = 0x8C037108u; break;
    default: c->pc = k_model_ret[below(12)]; break;
    }
    for (u32 i = 0; i < 16; i++) g_in_sq[i] = rnd();
    g_in_q[0] = rnd() & 0x1C;
    g_in_q[1] = rnd() & 0x1C;
    /* the stages that may be called */
    g_in_glue = !one_in(30);
    g_in_off = one_in(3) ? (int)below(8) : 7;
    g_in_wide = one_in(3);
    g_in_640 = !one_in(10);
    g_in_gen = one_in(12) ? rnd() : c->code_gen;
    g_in_ok = 0;
    for (u32 k = 0; k < DG_N; k++) {
        RecompFront *const fe = &g_recomp_front[RECOMP_SLOT(g_dg_pc[k])];
        const int ok = !one_in(60);
        *fe = ok ? (RecompFront){g_dg_pc[k], 1, k_dg_fn[k]} : (RecompFront){1, RECOMP_NONE, NULL};
        if (ok && !one_in(60)) g_in_ok |= 1u << k;
    }
    if (one_in(7))
        for (u32 i = 1 + below(3); i; i--) {
            const u32 o = PICK(G, G + 32, G + 64, G + 96, G + 128, P, P + 32, 0x6733C0u, 0x00F200u + 32 * below(32), 0x7AC820u,
                               0x7AC820u + 32 * below(20), M & 0xFFFFFFu, S & 0xFFFFFFu, A & 0xFFFFFFu, l, 0x898090u, 0x898100u,
                               0x754E08u, K);
            g_code_line[o >> 5] = 1;
            g_line_at[g_nline++] = o >> 5;
        }
    if (one_in(12)) {                           /* the line of the loop's stack word, the last one under the vertices */
        const u32 nv = r32(M + 8), k = (s32)(nv - 4u) <= 0 ? 1u : (nv + 3u) >> 2;
        const u32 o = (one_in(2) ? c->r[15] - 4u : vp + 64u * (k & 0xFFu) - 4u) & (RAM_SIZE - 1u);
        g_code_line[o >> 5] = 1;
        g_line_at[g_nline++] = o >> 5;
    }
    g_in_sx = (u64)rnd() << 32 | rnd() | 1u;
    memcpy(g_reg, k_reg, sizeof k_reg);
    g_nreg = NREG;
    window(0x7AC800u, REACH);
    if (vp - 0x8C7AC800u > 0x400u) window(vp, REACH);
    window(c->r[15] - 64, 128);
    window(r32(LISTW) - 8, 16);
    window(r32(KCTX0) - 8, 0x200);
    window(r32(KCTX1) - 8, 0x200);
}

static void run_case(int which, int mask) {
    g_run = which;
    g_nev[which] = 0;
    g_puts[which] = 1;
    g_cpu = g_in;
    memcpy(g_sq, g_in_sq, sizeof g_sq);
    g_p4[0][14] = g_in_q[0];
    g_p4[0][15] = g_in_q[1];
    g_drawglue = g_in_glue;
    g_dg_gen = g_in_gen;
    g_dg_ok = g_in_ok;
    g_dg_ret = 0;
    g_sx = g_in_sx;
    g_onepass = mask;
    g_offscreen = which ? g_in_off : 0;
    g_off_wide = g_in_wide;
    g_ta_640 = g_in_640;
    g_nj_out.on = 0;
    g_out_bad = 0;
    g_md = 0;
    drive(&g_cpu);
    g_md = 0;
    out_look();
}

/* the RAM of a case put back: is any byte not as it was? */
static int outside(void) { return ram_diff(g_save, g_ram_arr, 1) != ~0u; }

static const char *cpu_word(u32 o) {
    static char b[32];
    if (o < 64) sprintf(b, "r%u", o / 4);
    else if (o >= offsetof(Sh4, fr) && o < offsetof(Sh4, fr) + 64) sprintf(b, "fr%u", (o - (u32)offsetof(Sh4, fr)) / 4);
    else {
#define F(f) if (o >= offsetof(Sh4, f) && o < offsetof(Sh4, f) + sizeof(((Sh4 *)0)->f)) return #f
        F(macl); F(sr); F(pr); F(pc); F(cur_pc); F(fpscr); F(fpul); F(xf); F(slice_left); F(irq_dirty); F(mem_stores); F(code_gen);
        F(idle_target); F(idle_stores); F(native_insns); F(idle_valid); F(idle_passes); F(idle_snap);
#undef F
        sprintf(b, "+%u", o);
    }
    return b;
}

/* what differs between two CPUs and the words kept beside them */
static void show_diff(const Sh4 *a, const Sh4 *b, const u8 *ra, const u8 *rb) {
    static const struct { u32 at, lo, n; } k_w[] = {{0, 0x8FFDC0u, 0x140u}, {0x200u, 0x890000u, 0x100u}, {0x300u, 0x673380u, 0x80u},
                                                    {0x400u, 0x7AC800u, 0x200u}, {0x800u, 0x00F200u, 0x800u}};
    for (u32 o = 0; o < offsetof(Sh4, idle_snap); o += 4)
        if (memcmp((const u8 *)a + o, (const u8 *)b + o, 4))
            printf("      %s %08X, %08X\n", cpu_word(o), *(const u32 *)((const u8 *)a + o), *(const u32 *)((const u8 *)b + o));
    for (u32 i = 0; ra && i < 16; i++)
        if (a->idle_snap[i] != b->idle_snap[i]) printf("      sq[%u] %08X, %08X\n", i, a->idle_snap[i], b->idle_snap[i]);
    for (u32 k = 0; ra && k < 5; k++)
        for (u32 o = 0; o < k_w[k].n; o += 4)
            if (memcmp(ra + k_w[k].at + o, rb + k_w[k].at + o, 4))
                printf("      RAM %06X %08X, %08X\n", k_w[k].lo + o, *(const u32 *)(ra + k_w[k].at + o),
                       *(const u32 *)(rb + k_w[k].at + o));
}

int main(int argc, char **argv) {
    const long n = argc > 1 ? atol(argv[1]) : 40000;
    const u64 seed = argc > 2 ? strtoull(argv[2], NULL, 0) : 1;
    g_plant = argc > 3 ? atoi(argv[3]) : 0;
    const long only = argc > 4 ? atol(argv[4]) : -1;
    long bad = 0, stages = 0, twice = 0, done = n;
    if (only >= 0) { g_ev_cpu = calloc(2 * NEV, sizeof(Sh4)); g_ev_ram = calloc(2 * NEV, 0x1000); }
    g_save = malloc(RAM_SIZE + RAM_PAD);
    g_after = malloc(RAM_SIZE + RAM_PAD);
    for (u32 i = 0; i < 65536; i++) g_ops[i] = t_op;
    for (u32 i = 0; i < RECOMP_FRONT; i++) g_recomp_front[i] = (RecompFront){1, RECOMP_NONE, NULL};  /* empty: no PC is odd */
    for (u32 i = 0; i < 16; i++) {
        const u32 pc = i < 4 ? k_mesh_ret[i] : k_model_ret[i - 4];
        g_recomp_front[RECOMP_SLOT(pc)] = (RecompFront){pc, 1, t_chained};
    }
    const int old = ONEPASS_NORMALS | ONEPASS_CONTEXT;
    for (long i = only >= 0 ? only : 0; i < (only >= 0 ? only + 1 : n); i++) {
        int again = 0;
    once_more:;
        const int all = i % 256 == 255 || again;
        g_x = ((seed << 32) + (u64)i) * 0x9E3779B97F4A7C15ull | 1u;
        for (int k = 0; k < 4; k++) rnd();
        forge();
        const int mask = old | (one_in(8) ? PICK(ONEPASS_SETS, ONEPASS_MODEL) : ONEPASS_SETS | ONEPASS_MODEL);
        fesetround(g_rm ? FE_TOWARDZERO : FE_TONEAREST);
        FLUSH_ZERO(g_fz);
        ram_copy(g_save, g_ram_arr, all);
        run_case(0, old);
        const Sh4 a = g_cpu;
        u32 sq[16], qa[2] = {g_p4[0][14], g_p4[0][15]};
        const u32 oka = g_dg_gen == a.code_gen ? g_dg_ok : 0;
        const int reta = g_dg_ret;
        memcpy(sq, g_sq, sizeof sq);
        ram_copy(g_after, g_ram_arr, all);
        undo();
        ram_copy(g_ram_arr, g_save, again);
        if (all && !again && outside()) goto twice_;
        g_count_ways = 1;
        run_case(1, mask);
        g_count_ways = 0;
        FLUSH_ZERO(0);
        fesetround(FE_TONEAREST);
        const char *what = NULL;
        char text[200];
        const int ne = g_nev[0] < g_nev[1] ? g_nev[0] : g_nev[1];
        for (int k = 0; k < ne && k < NEV && !what; k++)
            if (memcmp(&g_ev[0][k], &g_ev[1][k], sizeof(Ev))) {
                sprintf(text, "event %d: %u at %08X, %u at %08X", k, g_ev[0][k].what, g_ev[0][k].at, g_ev[1][k].what,
                        g_ev[1][k].at);
                what = text;
            }
        if (!what && g_nev[0] != g_nev[1]) { sprintf(text, "%d events, %d", g_nev[0], g_nev[1]); what = text; }
        if (!what && memcmp(&a, &g_cpu, sizeof a)) {
            u32 o = 0;
            while (!memcmp((const u8 *)&a + o, (const u8 *)&g_cpu + o, 4)) o += 4;
            sprintf(text, "%s %08X, %08X", cpu_word(o), *(const u32 *)((const u8 *)&a + o),
                    *(const u32 *)((const u8 *)&g_cpu + o));
            what = text;
        }
        const u32 o = what ? 0 : ram_diff(g_after, g_ram_arr, all);
        if (!what && o != ~0u) { sprintf(text, "RAM %06X", o); what = text; }
        if (!what && g_puts[0] != g_puts[1]) what = "the stores into watched lines and of the headers";
        if (!what && memcmp(sq, g_sq, sizeof sq)) what = "the store queues";
        if (!what && (qa[0] != g_p4[0][14] || qa[1] != g_p4[0][15])) what = "QACR";
        if (!what && (reta || g_dg_ret)) what = "g_dg_ret";
        if (!what && g_out_bad) what = "what lies outside the picture";
        if (!what && oka != (g_dg_gen == g_cpu.code_gen ? g_dg_ok : 0)) what = "the stages ready";
        stages += g_nev[1];
        if (only >= 0) {
            printf("case %ld from %08X, mask %d, slice %d, pr %08X, glue %d, ready %X\n", i, g_in.pc, mask, g_in.slice_left,
                   g_in.pr, g_in_glue, g_in_ok);
            for (int k = 0; k < ne + 1 && k < NEV; k++) {
                printf("  %d: %u at %08X, %u at %08X%s\n", k, g_ev[0][k].what, g_ev[0][k].at, g_ev[1][k].what, g_ev[1][k].at,
                       memcmp(&g_ev[0][k], &g_ev[1][k], sizeof(Ev)) ? " <- differ" : "");
                if (memcmp(&g_ev[0][k], &g_ev[1][k], sizeof(Ev))) {
                    show_diff(&g_ev_cpu[k], &g_ev_cpu[NEV + k], g_ev_ram + k * 0x1000u, g_ev_ram + (NEV + k) * 0x1000u);
                    break;
                }
            }
            printf("  at the end:\n");
            show_diff(&a, &g_cpu, NULL, NULL);
        }
        if (what && !again) {
            if (!g_plant) printf("case %ld (seed %llu): %s; once more, on empty RAM\n", i, (unsigned long long)seed, what);
            goto twice_;
        }
        if (what && ++bad <= (g_plant ? 1 : 12))
            printf("case %ld (seed %llu) from %08X, mask %d, slice %d: %s\n", i, (unsigned long long)seed, g_in.pc, mask,
                   g_in.slice_left, what);
        undo();
        ram_copy(g_ram_arr, g_save, again);
        if (g_plant && bad) { done = i + 1; break; }            /* found */
        if (!all || again || !outside()) continue;
    twice_:                                     /* on empty RAM, all of it put back */
        again = 1;
        twice++;
        FLUSH_ZERO(0);
        fesetround(FE_TONEAREST);
        undo();
        memset(g_ram_arr, 0, RAM_SIZE);
        goto once_more;
    }
    if (!g_plant && twice > 2 + n / 20000) { printf("onepass_draw: FAIL %ld cases stored outside their windows\n", twice); return 1; }
    int missing = 0;
    for (u32 i = 0; i < sizeof k_ways / sizeof k_ways[0] && !g_plant && only < 0; i++) {
        int k = 0;
        while (g_seen[k].name && strcmp(g_seen[k].name, k_ways[i])) k++;
        if (!g_seen[k].name) { missing++; printf("way never taken: %s\n", k_ways[i]); }
    }
    if (!g_plant)
        for (int k = 0; g_seen[k].name; k++) printf("  %-44s %llu\n", g_seen[k].name, (unsigned long long)g_seen[k].n);
    const int ok = g_plant ? bad > 0 : !bad && !missing;
    if (g_plant) printf("onepass_draw: %s planted fault %d: %s %ld cases\n", ok ? "OK" : "FAIL", g_plant,
                        ok ? "found after" : "not found in", done);
    else printf("onepass_draw: %s %ld cases, %ld events (%ld in models outside the picture), %ld mismatches, %d ways never taken "
                "(%ld cases made twice)\n", ok ? "OK" : "FAIL", n, stages, g_out_n[1], bad, missing, twice);
    return !ok;
}

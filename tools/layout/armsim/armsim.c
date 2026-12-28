/* armsim.c - pictures of the game computed by the finished 3DS program itself, in a simulator, and counted
 * (docs/design/code-order.md).
 *
 * usage: armsim APP.elf OUT [-at FILE] [-map FILE]... [-ends] [-set NAME=VALUE]... NAME.cap...
 *
 * Each .cap (SA_CAPTURE, source/platform/host/capture.c; tools/layout/captures.py) is the machine at the start of one of
 * the game's picture functions: 0x8C04CA40 (stages, fights) or 0x8C04DA20 (towns). The function runs to its return RUNS
 * times, so that the lookup tables, the caches and what a native learned of the game's pieces (natives/water.c, over the
 * first few steps) are warm in the last run, the one counted. Main RAM is put back before each run, but for the pieces'
 * triangles: the game's next step finds those as the step before left them. A capture may also stand at the
 * entry of a routine that the main loop calls beside the picture, or at an interrupt's way in (SA_CAPTURE_OUTSIDE): then
 * its head names the address, the devices' state comes with it, it runs twice, and the caches are emptied before the second run, as the
 * picture before it leaves nothing of such code there. For each capture:
 *   OUT/NAME.cnt   u32 pairs: address of a code word, how often it was fetched (-at: only for the addresses in FILE)
 *   OUT/NAME.edg   one line for each caller and callee: "CALLER CALLEE times" (addresses of the functions)
 *   OUT/NAME.jmp   u32 triples: address of a branch, where it went, how often (only when it was taken)
 *   OUT/NAME.end   with -ends: the end state (main RAM, the CPU, then all of the program's own data and what it allocated: the
 *                  drawing's records and vertices too), for comparing programs
 * and two lines on the standard output: the counts, and hashes of the end state (main RAM, r0-r15, the floats, the rest).
 * -map: a trial of another layout without a build: FILE has the new address of every code word (u32, from 0x100000 to
 * 0x2800000); a line MAP then says what the instruction cache would do.
 *
 * What the picture function does not do is not here: sound, the second half of the drawing (ta_start_render does nothing
 * here), the bottom screen, loads. The switches stand as the app sets them for a player without a config.txt; -set puts
 * another value into one of the program's variables (a u32 or an int) before the start. */
#include "arm11.h"

/* ---- the program ---- */
typedef struct { u32 a, z; const char *n; u8 t; } Sym;
static Sym *sy, **byname;
static int nsy;
static u32 data_lo = ~0u, data_hi; /* the program's data behind its code */

static int cmpa(const void *a, const void *b) { const Sym *x = a, *y = b; return x->a < y->a ? -1 : x->a > y->a; }
static int cmpn(const void *a, const void *b) { return strcmp((*(Sym *const *)a)->n, (*(Sym *const *)b)->n); }
static const char *symname(u32 a) {
    int lo = 0, hi = nsy;
    while (lo < hi) { int m = (lo + hi) / 2; if (sy[m].a <= a) lo = m + 1; else hi = m; }
    return lo ? sy[lo - 1].n : "?";
}
static const Sym *find(const char *n) {
    int lo = 0, hi = nsy;
    while (lo < hi) { int m = (lo + hi) / 2; if (strcmp(byname[m]->n, n) < 0) lo = m + 1; else hi = m; }
    return lo < nsy && !strcmp(byname[lo]->n, n) ? byname[lo] : NULL;
}
static u32 sym0(const char *n) { const Sym *s = find(n); return s ? s->a : 0; }
static u32 sym(const char *n) { u32 a = sym0(n); if (!a) { fprintf(stderr, "armsim: the program has no %s\n", n); exit(2); } return a; }

static void load_elf(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "armsim: cannot open %s\n", path); exit(2); }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    u8 *d = malloc(n);
    if (!d || fread(d, 1, n, f) != (size_t)n) exit(2);
    fclose(f);
    u32 phoff, shoff; u16 phn, shn;
    memcpy(&phoff, d + 28, 4); memcpy(&shoff, d + 32, 4); memcpy(&phn, d + 44, 2); memcpy(&shn, d + 48, 2);
    for (int i = 0; i < phn; i++) {
        u32 h[8]; memcpy(h, d + phoff + 32 * i, 32);
        if (h[0] != 1 || !h[5]) continue;
        if (h[4]) wrb(h[2], d + h[1], h[4]);
        for (u32 a = h[2] >> 16; a <= (h[2] + h[5] - 1) >> 16; a++) if (!pg[a]) newpage(a << 16);
        if (h[6] & 2) { if (h[2] < data_lo) data_lo = h[2]; if (h[2] + h[5] > data_hi) data_hi = h[2] + h[5]; }
    }
    for (int i = 0; i < shn; i++) {
        u32 s[10], st[10]; memcpy(s, d + shoff + 40 * i, 40);
        if (s[1] != 2) continue;
        memcpy(st, d + shoff + 40 * s[6], 40);
        sy = realloc(sy, (nsy + s[5] / 16) * sizeof *sy);
        for (u32 k = 0; k < s[5] / 16; k++) {
            u32 e[4]; memcpy(e, d + s[4] + 16 * k, 16);
            const u8 ty = e[3] & 15;
            if ((ty != 1 && ty != 2) || !e[0] || (e[3] >> 16) == 0 || (e[3] >> 16) == 0xFFF1) continue;
            sy[nsy++] = (Sym){e[1] & ~(ty == 2 ? 1u : 0u), e[2], (char *)d + st[4] + e[0], ty};
        }
    }
    qsort(sy, nsy, sizeof *sy, cmpa);
    byname = malloc(nsy * sizeof *byname);
    for (int i = 0; i < nsy; i++) byname[i] = &sy[i];
    qsort(byname, nsy, sizeof *byname, cmpn);
}

/* ---- what stands for the console's system ---- */
static u32 brk_ = 0x20000000u;
static u32 alloc(u32 n) {
    u32 a = brk_; brk_ += (n + 95) & ~63u;
    if (brk_ > 0x2F000000u) die("the simulated heap is full", n, 0);
    po32(a, n);
    return a + 32;
}
static int h_malloc(void) { R[0] = alloc(R[0]); return 0; }
static int h_calloc(void) { R[0] = alloc(R[0] * R[1]); return 0; }
static int h_memalign(void) { R[0] = alloc(R[1]); return 0; }
static int h_realloc(void) {
    const u32 o = R[0], n = R[1], a = alloc(n);
    if (o) { u32 k = pk32(o - 32); if (k > n) k = n; u8 *t = malloc(k + 1); rdb(o, t, k); wrb(a, t, k); free(t); }
    R[0] = a;
    return 0;
}
static int h_free(void) { return 0; }
static int h_ret0(void) { R[0] = 0; return 0; }
static u32 g_reent;
static int h_reent(void) { R[0] = g_reent; return 0; }
#define STOP_PC 0x8CFFFFF0u /* the picture function returns there */
static int h_lookup(void) { return R[0] == STOP_PC ? 2 : 1; }
static u64 g_ticks = 1000000;
static void svc(u32 n) {
    if (n == 0x28) { g_ticks += 1000; R[0] = (u32)g_ticks; R[1] = (u32)(g_ticks >> 32); return; } /* svcGetSystemTick */
    static u8 seen[256];
    if (n < 256 && !seen[n]) { seen[n] = 1; fprintf(stderr, "armsim: system call %02X at %08X %s: ignored\n", n, R[15], symname(R[14])); }
    R[0] = 0;
}
static u32 call(const char *n, u32 a) {
    R[0] = a; R[1] = R[2] = R[3] = 0; R[13] = 0x300F8000u;
    sim_run(sym(n), 4000000000ull);
    return R[0];
}
static void setv(const char *n, u32 v) { u32 a = sym0(n); if (a) po32(a, v); else fprintf(stderr, "armsim: (no %s)\n", n); }

/* the hardware models' state (core/hw/dc_hw.c): the same before every run */
static struct { u32 a, n; u8 *d; } hwst[4];
static int nhw;
static void hw_range(const char *lo, const char *hi) {
    const Sym *b = find(hi);
    const u32 a = sym(lo), e = b ? b->a + b->z : 0;
    if (e <= a) die("the hardware's state is not in one piece", a, e);
    hwst[nhw].a = a; hwst[nhw].n = e - a; hwst[nhw++].d = malloc(e - a);
}

static u32 fnv(const u8 *p, u32 n, u32 h) { for (u32 i = 0; i < n; i++) h = (h ^ p[i]) * 16777619u; return h; }

static u32 *read_words(const char *path, u32 *n) {
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "armsim: cannot open %s\n", path); exit(2); }
    fseek(f, 0, SEEK_END); long z = ftell(f); fseek(f, 0, SEEK_SET);
    u32 *d = malloc(z + 4);
    if (!d || fread(d, 1, z, f) != (size_t)z) exit(2);
    fclose(f);
    *n = z / 4;
    return d;
}

static void wipe(Tally *t) { memset(t->e, 0, sizeof(Pair) << t->bits); t->used = 0; }

/* where the program has main RAM (its variable g_ram as the linker left it) and the code watch's table (core/hw/mem.h) */
static u32 ram_at, line_at;

/* ---- one capture ---- */
static u32 *g_at, g_nat;
static u8 ram0[16 << 20], ram1[16 << 20];
#define CPU_N 0x148

#define RUNS 5                /* (the water's price stands still from the fifth run on) */
#define NODES_AT 0x02D540u     /* the lists of the pieces' triangles (natives/water.c, WA_RECS) and their pool (WA_POOL) */
#define POOL_AT 0x6BB1BCu

static void run_cap(const char *path, const char *out, int ends) {
    static int first = 1;
    u32 h[8]; u8 C0[CPU_N], Q0[64]; static u8 P0[65536];
    FILE *f = fopen(path, "rb");
    if (!f || fread(h, 1, 32, f) != 32 || h[0] != 0x31504143u || fread(C0, 1, CPU_N, f) != CPU_N || fread(Q0, 1, 64, f) != 64 ||
        fread(P0, 1, 65536, f) != 65536 || fread(ram0, 1, sizeof ram0, f) != sizeof ram0) { fprintf(stderr, "armsim: %s is no capture\n", path); exit(2); }
    const int outside = h[7] >= 0x8C000000u, irq = h[7] == 0x8C65E898u;
    const u32 start = outside ? h[7] : h[7] == 5 ? 0x8C04DA20u : 0x8C04CA40u;
    static struct { u32 a, n; u8 d[65536]; } dev[24]; /* the devices' state of a capture outside the picture */
    int ndev = 0;
    for (struct { char name[28]; u32 n; } v; fread(&v, 1, 32, f) == 32; ndev++) {
        v.name[27] = 0;
        const Sym *s = find(v.name);
        if (ndev == 24 || v.n > 65536 || !s || s->z != v.n || fread(dev[ndev].d, 1, v.n, f) != v.n) { fprintf(stderr, "armsim: %s: the program has no %s of %u bytes\n", path, v.name, v.n); exit(2); }
        dev[ndev].a = s->a; dev[ndev].n = v.n;
    }
    fclose(f);
    const u32 cpu = sym("g_cpu"), sq = sym("g_sq"), p4 = sym("g_p4");
    char name[256];
    { const char *b = path, *e = NULL; for (const char *q = path; *q; q++) if (*q == '/' || *q == '\\') { b = q + 1; e = NULL; } else if (*q == '.') e = q;
      snprintf(name, sizeof name, "%.*s", (int)(e ? e - b : (long)strlen(b)), b); }

    /* a cold start of the engine with this RAM */
    g_count = 0;
    for (u32 k = 0; k < 256; k++) memcpy(PG(ram_at + (k << 16)), ram0 + (k << 16), 65536);
    for (u32 a = line_at; a < line_at + 0x80000u; a += 65536) memset(PG(a), 0, 65536);
    po32(sym("g_fast"), 0);
    call("recomp_init", 0);
    if (first) call("hle_init", 0);
    wrb(p4, P0, 65536);
    call("fast_init", 0);
    call("fast_start", 0);
    if (first) {
        hw_range("g_isterr", "g_render_pending_lines"); hw_range("g_holly", "g_holly"); hw_range("g_run_ins", "g_field_t0");
        for (int i = 0; i < nhw; i++) rdb(hwst[i].a, hwst[i].d, hwst[i].n);
        first = 0;
    }
    int st = 0; u32 used = 0;
    u64 n0 = 0, dm0 = 0, da0 = 0;
    const int run0 = outside ? RUNS - 2 : 0;
    for (int run = run0; run < RUNS; run++) {
        const int pass = run == RUNS - 1;
        if (run > run0) {
            static u8 nodes[0x420], pool[0x83B7C];
            if (!outside) { rdb(ram_at + NODES_AT, nodes, sizeof nodes); rdb(ram_at + POOL_AT, pool, sizeof pool); }
            for (u32 k = 0; k < 256; k++) memcpy(PG(ram_at + (k << 16)), ram0 + (k << 16), 65536);
            if (!outside) { wrb(ram_at + NODES_AT, nodes, sizeof nodes); wrb(ram_at + POOL_AT, pool, sizeof pool); }
        }
        for (int i = 0; i < nhw; i++) wrb(hwst[i].a, hwst[i].d, hwst[i].n);
        for (int i = 0; i < ndev; i++) wrb(dev[i].a, dev[i].d, dev[i].n);
        setv("g_last_sync", ~0u); setv("g_park_pc", ~0u); setv("g_skip_pc", ~0u);
        g_count = 0;
        call("ta_list_init", 0);
        wrb(cpu, C0, CPU_N); wrb(sq, Q0, 64); wrb(p4, P0, 65536);
        if (irq) { po32(cpu + 0x6C, STOP_PC); po32(cpu + 0x68, pk32(cpu + 0x68) | 0xF0); } /* back to there by its rte, and no other interrupt then */
        else po32(cpu + 0x84, STOP_PC);
        po32(cpu + 0x88, start); po32(cpu + 0x140, 0); po32(cpu + 0x144, 0); po32(cpu + 0x148, 0);
        set_fpscr(0x03000000u | ((pk32(cpu + 0x90) & 3) == 1 ? 3u << 22 : 0));
        if (pass) { memset(g_cnt, 0, TEXT_HI - TEXT_LO); wipe(&g_calls); wipe(&g_jumps); }
        n0 = g_n; dm0 = g_dm; da0 = g_dacc;
        for (int k = 0; k < g_nlay; k++) {
            g_lay[k].im = g_lay[k].im2 = g_lay[k].tk = 0;
            if (outside) { memset(g_lay[k].tag, 0xFF, sizeof g_lay[k].tag); memset(g_lay[k].tag2, 0xFF, sizeof g_lay[k].tag2); }
        }
        if (outside) memset(dc_tag, 0xFF, sizeof dc_tag);
        const u32 slice = 0x3FFFFFFFu;
        R[0] = cpu; R[1] = slice; R[13] = 0x300F8000u;
        g_count = 1; /* (the first run fills the caches) */
        st = sim_run(sym("sh4_run"), 40000000ull);
        g_count = 0;
        used = slice - pk32(cpu + 0x140);
        if (st != 2 && !outside) { /* it waits for the hardware (a load, say): no picture for the counts; blockorder.py goes on behind it. Outside a picture: counted up to there */
            fflush(stdout); fprintf(stderr, "armsim: STUCK %s: the picture function did not return (at %08X)\n", name, pk32(cpu + 0x88)); exit(4);
        }
    }
    printf("PIC %s field %u mode %u level %u act %u char %u arm %llu sh4 %u im %llu im2 %llu dm %llu dacc %llu taken %llu\n", name, h[1], h[7], h[6] & 0xFF,
           h[6] >> 8 & 0xFF, h[6] >> 16, (unsigned long long)(g_n - n0), used, (unsigned long long)g_lay[0].im, (unsigned long long)g_lay[0].im2,
           (unsigned long long)(g_dm - dm0), (unsigned long long)(g_dacc - da0), (unsigned long long)g_lay[0].tk);
    for (int k = 1; k < g_nlay; k++) printf("MAP %s %d im %llu im2 %llu taken %llu\n", name, k, (unsigned long long)g_lay[k].im, (unsigned long long)g_lay[k].im2, (unsigned long long)g_lay[k].tk);

    for (u32 k = 0; k < 256; k++) memcpy(ram1 + (k << 16), PG(ram_at + (k << 16)), 65536);
    u8 C1[CPU_N]; rdb(cpu, C1, CPU_N);
    const u32 basis = 2166136261u;
    printf("END %s ram %08X r %08X fr %08X cpu %08X\n", name, fnv(ram1, sizeof ram1, basis), fnv(C1, 64, basis), fnv(C1 + 0x98, 128, basis), fnv(C1, 0x140, basis));
    fflush(stdout);
    char p[1200];
    if (ends) {
        snprintf(p, sizeof p, "%s/%s.end", out, name);
        FILE *o = fopen(p, "wb");
        const u32 nd = data_hi - data_lo, nh = brk_ - 0x20000000u, hd[5] = {0x32444E45u, sizeof ram1, data_lo, nd, nh};
        u8 *d = malloc(nd + nh);
        if (!d) exit(2);
        rdb(data_lo, d, nd); rdb(0x20000000u, d + nd, nh);
        if (!o || fwrite(hd, 1, 20, o) != 20 || fwrite(ram1, 1, sizeof ram1, o) != sizeof ram1 || fwrite(C1, 1, CPU_N, o) != CPU_N || fwrite(d, 1, nd + nh, o) != nd + nh) exit(2);
        fclose(o); free(d);
        return;
    }
    snprintf(p, sizeof p, "%s/%s.edg", out, name);
    FILE *o = fopen(p, "wb");
    if (!o) { fprintf(stderr, "armsim: cannot write %s\n", p); exit(2); }
    for (u32 k = 0; k < 1u << g_calls.bits; k++) if (g_calls.e[k].n) fprintf(o, "%08X %08X %u\n", g_calls.e[k].a, g_calls.e[k].b, g_calls.e[k].n);
    fclose(o);
    snprintf(p, sizeof p, "%s/%s.jmp", out, name);
    o = fopen(p, "wb");
    if (!o) exit(2);
    for (u32 k = 0; k < 1u << g_jumps.bits; k++) if (g_jumps.e[k].n) fwrite(&g_jumps.e[k], sizeof(Pair), 1, o);
    if (fclose(o)) { fprintf(stderr, "armsim: cannot write %s\n", p); exit(2); }
    snprintf(p, sizeof p, "%s/%s.cnt", out, name);
    o = fopen(p, "wb");
    if (!o) exit(2);
    for (u32 k = 0; k < (g_at ? g_nat : (TEXT_HI - TEXT_LO) >> 2); k++) {
        const u32 e[2] = {g_at ? g_at[k] : TEXT_LO + 4 * k, g_cnt[g_at ? (g_at[k] - TEXT_LO) >> 2 : k]};
        if (e[1]) fwrite(e, 4, 2, o);
    }
    if (fclose(o)) { fprintf(stderr, "armsim: cannot write %s\n", p); exit(2); }
}

int main(int argc, char **argv) {
    int i = 3, ends = 0, nset = 0;
    char *set[16];
    for (; i < argc && argv[i][0] == '-'; i++) {
        u32 n;
        if (!strcmp(argv[i], "-ends")) ends = 1;
        else if (!strcmp(argv[i], "-at") && i + 1 < argc) {
            g_at = read_words(argv[++i], &g_nat);
            for (u32 k = 0; k < g_nat; k++) if (g_at[k] < TEXT_LO || g_at[k] >= TEXT_HI) { fprintf(stderr, "armsim: %s: %08X is no code\n", argv[i], g_at[k]); return 2; }
        } else if (!strcmp(argv[i], "-map") && i + 1 < argc && g_nlay < MAXLAY) {
            g_lay[g_nlay++].at = read_words(argv[++i], &n);
            if (n != (TEXT_HI - TEXT_LO) / 4) { fprintf(stderr, "armsim: %s is no map\n", argv[i]); return 2; }
        } else if (!strcmp(argv[i], "-set") && i + 1 < argc && nset < 16 && strchr(argv[i + 1], '=')) set[nset++] = argv[++i];
        else break;
    }
    if (i >= argc || argv[i][0] == '-') { fprintf(stderr, "usage: armsim APP.elf OUT [-at FILE] [-map FILE]... [-ends] [-set NAME=VALUE]... NAME.cap...\n"); return 2; }
    load_elf(argv[1]);
    g_cnt = calloc((TEXT_HI - TEXT_LO) >> 2, 4);
    g_fidx = calloc((TEXT_HI - TEXT_LO) >> 2, 4);
    g_calls.e = calloc(1u << g_calls.bits, sizeof(Pair));
    g_jumps.e = calloc(1u << g_jumps.bits, sizeof(Pair));
    if (!g_cnt || !g_fidx || !g_calls.e || !g_jumps.e) return 2;
    for (int k = 0; k < nsy; k++)
        if (sy[k].t == 2 && sy[k].z && sy[k].a >= TEXT_LO && sy[k].a + sy[k].z < TEXT_HI)
            for (u32 q = 0; q < sy[k].z; q += 4) g_fidx[(sy[k].a + q - TEXT_LO) >> 2] = sy[k].a;
    /* the app's memory: main RAM and what lies next to it, the fixed tables (core/hw/mem.h), the stack, the thread's block */
    ram_at = pk32(sym("g_ram"));
    line_at = ram_at == 0x0C000000u ? 0x0D800000u : 0x0C000000u;
    for (u32 a = ram_at - 0x10000u; a < ram_at + 0x1010000u; a += 65536) newpage(a);
    for (u32 a = line_at; a < line_at + 0x90000u; a += 65536) newpage(a);
    for (u32 a = line_at + 0x100000u; a < line_at + 0x180000u; a += 65536) newpage(a);
    for (u32 a = line_at + 0x200000u; a < line_at + 0x240000u; a += 65536) newpage(a);
    for (u32 a = 0x30000000u; a < 0x30100000u; a += 65536) newpage(a);
    newpage(g_tls_page);
    for (u32 k = 0; k < 256; k++) PG(line_at + 0x200000u)[k] = (k & 0x1C) == 0x0C && k < 0xE0;
    g_svc = svc;
    set_fpscr(0x03000000u);
    hook(sym("malloc"), h_malloc); hook(sym("calloc"), h_calloc); hook(sym("realloc"), h_realloc); hook(sym("free"), h_free); hook(sym("memalign"), h_memalign);
    hook(sym0("linearAlloc"), h_malloc); hook(sym0("linearMemAlign"), h_memalign); hook(sym0("linearFree"), h_free);
    hook(sym("dc_log"), h_ret0); hook(sym0("hwlog_printf"), h_ret0); hook(sym0("printf"), h_ret0);
    hook(sym("ta_start_render"), h_ret0); hook(sym0("mem_fixed_tables_check"), h_ret0); hook(sym("recomp_lookup_slow"), h_lookup);
    { u32 ip = sym0("_impure_ptr"); g_reent = ip ? pk32(ip) : sym0("_impure_data"); hook(sym0("__syscall_getreent"), h_reent); hook(sym0("__getreent"), h_reent); }
    g_count = 0;
    call("sh4_init_tables", 0);
    if (!call("mem_init_keep", 1)) { fprintf(stderr, "armsim: mem_init_keep failed\n"); return 2; }
    call("hw_reset_defaults", 0);
    /* the switches as the app sets them for a player without a config.txt (tests/run.sh order_tools compares the two); a name that this program
     * does not have is passed over */
    static const struct { const char *n; u32 v; } on[] = {{"g_ta_tsort", 2}, {"g_ta_tlocal", 2}, {"g_cwi_on", 1}, {"g_aica_bulk", 1}, {"g_ta_pld", 1}, {"g_clinks_on", 1},
        {"g_drawglue", 1}, {"g_trifar_on", 1}, {"g_ta_stripjob", 0}, {"g_ta_defer", 1}, {"g_ta_job_deferred", 1}, {"g_recomp_func_enabled", 1}, {"g_whole_on", 1},
        {"g_hidden_on", 1}, {"g_objfar_on", 1}, {"g_offscreen", 7}, {"g_unseen_on", 1}, {"g_tails_once", 1}, {"g_water", 31}, {"g_whole_floor", 0x30001000u}}; /* what whole_host_stack() sets in the app: without it no whole function calls another */
    for (u32 k = 0; k < sizeof on / sizeof *on; k++) setv(on[k].n, on[k].v);
    call("recomp_rl_set", 1);
    for (int k = 0; k < nset; k++) { char *v = strchr(set[k], '='); *v = 0; po32(sym(set[k]), (u32)strtol(v + 1, NULL, 0)); }
    for (; i < argc; i++) run_cap(argv[i], argv[2], ends);
    return 0;
}

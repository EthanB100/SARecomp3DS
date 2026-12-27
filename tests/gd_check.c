/* The disc layer's ways of serving a command (source/core/hw/hle.c gd_read_to_guest) on a disc of this test's own: 40 files of 1
 * to 300 sectors in a data track with ISO9660 directories. The same random commands (whole files again and again, pieces, runs
 * from piece to piece, over the ends of files and of the track; into main RAM, over its end, video memory) are served by the
 * parts of 16 sectors alone, by the long requests and by the kept files, each with and without the read-ahead worker. Compared with the disc itself
 * after every command: every byte written, the bytes round them; and between the ways: the ranges the memory layer is told
 * of, in their order, the sector counter and the unreadable sectors. The track is 2,352 or 2,048 bytes a sector, whole or cut
 * short, so that some files end in sectors that cannot be read (with 2,352 the disc layer believes they are there, as when a
 * card stops answering).
 *
 * usage: gd_check <folder> [commands] [seed] [planted fault]
 *   planted: 1 a file's last sector is not kept, 2 a file with an unreadable sector is kept, 3 a kept file served from its second
 *            sector on, 4 the memory layer told of a long command in one piece, 5 the header of a sector taken for data,
 *            6 a long request that came short taken as whole, 7 no second try after a request that brought nothing
 *
 * Then the same with a card that now and then refuses a request, or breaks it off, and serves the next one: not a byte may be
 * missing for it. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int g_plant;
#define GD_PLANT(k) (g_plant == (k))
/* the card: with g_moody one request in six (of each thread) brings nothing or only its beginning, never two on end */
static int g_moody;
static unsigned g_refused;
static size_t card_read(void *to, size_t size, size_t n, FILE *f) {
    static __thread unsigned rng = 7, refused;
    if (g_moody && !refused && ((rng = rng * 1664525u + 1013904223u) >> 16) % 6 == 0) {
        refused = 1;
        __atomic_fetch_add(&g_refused, 1, __ATOMIC_RELAXED);
        return rng >> 20 & 1 ? fread(to, size, n / 3, f) : 0;
    }
    refused = 0;
    return fread(to, size, n, f);
}
#define fread card_read
#include "../source/core/hw/hle.c"
#undef fread

/* the read-ahead worker's thread */
#ifdef _WIN32
#include <process.h>
__declspec(dllimport) void *__stdcall CreateEventA(void *, int, int, const char *);
__declspec(dllimport) int __stdcall SetEvent(void *);
__declspec(dllimport) unsigned long __stdcall WaitForSingleObject(void *, unsigned long);
__declspec(dllimport) int __stdcall CloseHandle(void *);
static void *g_ev_work, *g_ev_done, *g_th;
static void h_park(void) { WaitForSingleObject(g_ev_work, 0xFFFFFFFFu); }
static void h_kick(void) { SetEvent(g_ev_work); }
static void h_wait(void) { WaitForSingleObject(g_ev_done, 0xFFFFFFFFu); }
static void h_done(void) { SetEvent(g_ev_done); }
static unsigned __stdcall h_worker(void *a) { (void)a; gd_worker(); return 0; }
static void h_start(void) {
    if (!g_ev_work) { g_ev_work = CreateEventA(NULL, 0, 0, NULL); g_ev_done = CreateEventA(NULL, 0, 0, NULL); }
    g_th = (void *)_beginthreadex(NULL, 0, h_worker, NULL, 0, NULL);
}
static void h_join(void) { WaitForSingleObject(g_th, 0xFFFFFFFFu); CloseHandle(g_th); }
#else
#include <pthread.h>
#define h_park NULL     /* (no hooks: both sides look again and again) */
#define h_kick NULL
#define h_wait NULL
#define h_done NULL
static pthread_t g_th;
static void *h_worker(void *a) { (void)a; gd_worker(); return NULL; }
static void h_start(void) { pthread_create(&g_th, NULL, h_worker, NULL); }
static void h_join(void) { pthread_join(g_th, NULL); }
#endif

/* ---- what hle.c needs of the rest ---- */
static u8 *g_mem_ram, *g_mem_vram;
u8 *g_ram, *g_vram;
static u32 g_marks, g_mark_hash;        /* the ranges told to the memory layer */
static void mark(u32 a, u32 n) { g_marks++; g_mark_hash = (g_mark_hash ^ a) * 16777619u; g_mark_hash = (g_mark_hash ^ n) * 16777619u; }
u8 *mem_phys_ptr(u32 a, u32 len) {
    const u32 p = a & 0x1FFFFFFFu;
    mark(a, len);
    if (p >= 0x0C000000u && p < 0x10000000u && len <= RAM_SIZE - (p & (RAM_SIZE - 1))) return g_ram + (p & (RAM_SIZE - 1));
    if (p >= 0x04000000u && p < 0x05000000u && len <= VRAM_SIZE - (p & (VRAM_SIZE - 1))) return g_vram + (p & (VRAM_SIZE - 1));
    return NULL;
}
static int g_log_lines;
void dc_log(const char *f, ...) { (void)f; g_log_lines++; }
u64 (*g_prof_clock)(void);
u64 g_prof_exact;
u8 g_ram_arr[RAM_SIZE + RAM_PAD], g_code_line[RAM_SIZE >> 5];
u32 g_sq[16];
Sh4 g_cpu;
volatile u32 g_emu_where, g_emu_wakes;
int g_cold_oom;
u8 *flash_data(void) { static u8 f[16]; return f; }
void holly_raise(u32 b) { (void)b; }
int dc_sound_output(void) { return 0; } /* (hle.c's flash calls: no command of the disc layer) */
void dc_flash_settings_written(void) {}
u8 mem_read8_slow(u32 a) { (void)a; return 0; }
u32 mem_read32_slow(u32 a) { (void)a; return 0; }
u32 mem_w32_other(u32 a, u32 v) { (void)a; (void)v; return 0; }
u32 mem_w8_other(u32 a, u8 v) {
    const u32 p = a & 0x1FFFFFFFu;
    if (p >= 0x04000000u && p < 0x05000000u) g_vram[p & (VRAM_SIZE - 1)] = v;
    return 0;
}

/* ---- the disc ---- */
#define T3 45000u
#define FILES 40
static u32 g_file_lba[FILES], g_file_n[FILES], g_track_n, g_cut;    /* the first g_cut sectors of the track can be read */
static u32 g_ss;
static u8 *g_disc;                                                  /* the payloads */
static u64 g_rng = 1;
static u32 rnd(void) { g_rng = g_rng * 6364136223846793005ull + 1442695040888963407ull; return (u32)(g_rng >> 33); }
static u32 below(u32 n) { return rnd() % n; }
static void put32le(u8 *p, u32 v) { memcpy(p, &v, 4); }
static u32 rec(u8 *p, u32 lba, u32 size, int dir, const char *name) {
    const u32 nl = (u32)strlen(name), len = (33 + nl + 1) & ~1u;
    memset(p, 0, len);
    p[0] = (u8)len; put32le(p + 2, lba); put32le(p + 10, size); p[25] = dir ? 2 : 0; p[32] = (u8)nl;
    memcpy(p + 33, name, nl);
    return len;
}
static void make_disc(const char *dir, u32 ss, u32 cut) {
    char path[600];
    u32 at = 40;
    g_ss = ss;
    for (int i = 0; i < FILES; i++) {
        g_file_lba[i] = T3 + at;
        g_file_n[i] = i < 24 ? 1 + below(100) : i < 34 ? 1 + below(300) : 1 + below(6);
        at += g_file_n[i] + below(3);
    }
    g_track_n = at;
    g_disc = (u8 *)malloc((size_t)at * 2048);
    for (size_t i = 0; i < (size_t)at * 2048; i += 4) put32le(g_disc + i, rnd() * 2654435761u + (u32)i);
    u8 *pvd = g_disc + 16 * 2048, *root = g_disc + 20 * 2048;
    memset(pvd, 0, 2048); memset(root, 0, 4096);
    pvd[0] = 1; memcpy(pvd + 1, "CD001", 5);
    put32le(pvd + 156 + 2, T3 + 20); put32le(pvd + 156 + 10, 4096);
    u32 o = 0;
    for (int i = 0; i < FILES; i++) {
        char n[32];
        snprintf(n, sizeof n, "FILE%02d.BIN;1", i);
        if (o / 2048 != (o + 50) / 2048) o = 2048;
        o += rec(root + o, g_file_lba[i], g_file_n[i] * 2048 - below(2000), 0, n);
    }
    snprintf(path, sizeof path, "%s/disc.gdi", dir);
    FILE *f = fopen(path, "wb");
    if (!f) { printf("gd_check: cannot write to %s\n", dir); exit(2); }
    fprintf(f, "3\n1 0 4 2352 track01.bin 0\n2 600 0 2352 track02.raw 0\n3 45000 4 %u track03.bin 0\n", (unsigned)ss);
    fclose(f);
    for (int k = 1; k <= 3; k++) {
        snprintf(path, sizeof path, "%s/track%02d.%s", dir, k, k == 2 ? "raw" : "bin");
        f = fopen(path, "wb");
        u8 raw[2352];
        const u32 n = k == 3 ? cut < at ? cut : at : 4;
        for (u32 i = 0; i < n; i++) {
            for (u32 b = 0; b < 2352; b++) raw[b] = (u8)rnd();
            const u32 z = k == 3 ? ss : 2352;
            if (k == 3) memcpy(raw + (z == 2352 ? 16 : 0), g_disc + (size_t)i * 2048, 2048);
            fwrite(raw, 1, z, f);
        }
        if (k == 3 && cut < at) fwrite(raw, 1, 700, f);     /* a part of the next sector */
        fclose(f);
    }
    g_cut = cut < at ? cut : at;
}

/* ---- the commands ---- */
typedef struct { u32 fad, count, addr; } Cmd;
static Cmd *g_cmd;
static void make_cmds(u32 n) {
    u32 run = 0, run_left = 0;
    for (u32 i = 0; i < n; i++) {
        Cmd *c = &g_cmd[i];
        const u32 w = below(20), f = below(3) ? below(12) : below(FILES);     /* a few files often */
        c->fad = g_file_lba[f] + 150; c->count = g_file_n[f];
        if (run_left) { c->fad = run; c->count = 1 + below(below(4) ? 14 : 60); run += c->count; run_left--; }
        else if (w < 12) { }                                    /* a whole file */
        else if (w == 12) { c->fad += below(c->count); c->count = 1 + below(c->count); }        /* a piece, perhaps past its end */
        else if (w == 13) { c->count = 1 + below(c->count); }   /* its beginning */
        else if (w == 14) { c->count += 1 + below(40); }        /* and on into the next */
        else if (w == 15) { run = c->fad; run_left = 3 + below(20); c->count = 1 + below(30); run += c->count; }
        else if (w == 16) { c->fad = T3 + 150 + g_track_n - below(60); c->count = 1 + below(80); }
        else if (w == 17) { c->count = 1; }
        const u32 bytes = c->count * 2048;
        const u32 t = below(20);
        c->addr = t == 0 ? 0x8C000000u + RAM_SIZE - below(bytes + 1) : t == 1 ? 0xA4000000u + below(VRAM_SIZE - bytes) :
                  t == 2 ? 0x8C000000u + RAM_SIZE - bytes : t == 3 ? 0x0C100000u + below(0x100000) :
                  (below(2) ? 0x8C000000u : 0x0C000000u) + 0x100000u + 32 * below((RAM_SIZE - 0x100000u - bytes) / 32);
    }
}

/* ---- one way ---- */
typedef struct { u32 marks, mark_hash, sectors, errors, bad; GdStats st; } Out;
static u8 *guest(u32 a) { const u32 p = a & 0x1FFFFFFFu; return p >= 0x0C000000u ? g_mem_ram + (p & (RAM_SIZE - 1)) : g_mem_vram + (p & (VRAM_SIZE - 1)); }

static Out one_way(const char *gdi, u32 n, int worker, u32 keep_kb, int big, const char *name) {
    Out o;
    memset(&o, 0, sizeof o);
    for (int i = 0; i < g_ntracks; i++) if (g_tracks[i].f) { fclose(g_tracks[i].f); g_tracks[i].f = NULL; }
    g_ntracks = 0; g_gd_ct = NULL; g_gd_cn = 0; g_sectors_read = 0; memset(&g_gd, 0, sizeof g_gd); g_gd_next_fad = 0;
    g_aw_reads = 0;
    g_gd_big = big;
    if (!gd_open(gdi)) { printf("gd_check: %s: %s\n", gdi, gd_open_error()); exit(2); }
    if (g_ss == 2352) for (int i = 0; i < g_ntracks; i++) if (g_tracks[i].fad == T3 + 150) g_tracks[i].sectors = g_track_n;
    if (!gd_async_open(h_park, h_kick, h_wait, h_done)) { printf("gd_check: no read-ahead\n"); exit(2); }
    if (worker) { h_start(); gd_async_set(1); }
    void *mem = keep_kb ? malloc((size_t)keep_kb << 10) : NULL;
    if (mem && !gd_keep_open(mem, keep_kb << 10)) { printf("gd_check: the kept files did not open\n"); exit(2); }
    g_marks = 0; g_mark_hash = 2166136261u;
    memset(g_mem_ram, 0x5A, RAM_SIZE); memset(g_mem_vram, 0x5A, VRAM_SIZE);
    static const u8 zero[2048];
    for (u32 i = 0; i < n; i++) {
        const Cmd *c = &g_cmd[i];
        const u32 bytes = c->count * 2048;
        /* the guards: 32 bytes before and after (in the same memory, wrapping as the addresses do) */
        u8 g0[64];
        for (u32 k = 0; k < 64; k++) { u8 *p = guest(k < 32 ? c->addr - 1 - k : c->addr + bytes + k - 32); *p ^= (u8)(i * 7 + k); g0[k] = *p; }
        gd_read_to_guest(c->fad, c->count, c->addr);
        int bad = 0;
        for (u32 s = 0; s < c->count && !bad; s++) {
            const u32 rel = c->fad + s - (T3 + 150);
            const u8 *want = rel < g_cut ? g_disc + (size_t)rel * 2048 : zero;
            if ((c->addr & (RAM_SIZE - 1)) + bytes <= RAM_SIZE) bad = memcmp(guest(c->addr + s * 2048), want, 2048) != 0;
            else for (u32 b = 0; b < 2048; b++) if (*guest(c->addr + s * 2048 + b) != want[b]) { bad = 1; break; }
            if (bad && o.bad < 5) printf("%s: command %u (fad %u count %u to %08X): sector %u differs\n", name, i, c->fad, c->count, c->addr, s);
        }
        for (u32 k = 0; k < 64; k++) if (*guest(k < 32 ? c->addr - 1 - k : c->addr + bytes + k - 32) != g0[k]) {
            if (o.bad < 5) printf("%s: command %u wrote outside its range\n", name, i);
            bad = 1; break;
        }
        o.bad += (u32)bad;
        if (mem && i == n * 9 / 10) { if (gd_keep_close() != mem) { printf("%s: the memory did not come back\n", name); o.bad++; } }
    }
    o.marks = g_marks; o.mark_hash = g_mark_hash; o.sectors = gd_sectors_read(); o.errors = g_gd.errors;
    gd_stats(&o.st);
    if (worker) { gd_async_stop(); h_join(); }
    gd_keep_close();
    gd_async_close();
    free(mem);
    return o;
}

int main(int argc, char **argv) {
    if (argc < 2) { printf("usage: gd_check <folder> [commands] [seed] [planted fault]\n"); return 2; }
    const u32 n = argc > 2 ? (u32)atoi(argv[2]) : 1500;
    g_rng = argc > 3 ? strtoull(argv[3], NULL, 0) : 1;
    g_plant = argc > 4 ? atoi(argv[4]) : 0;
    g_ram = g_mem_ram = g_ram_arr; g_vram = g_mem_vram = (u8 *)malloc(VRAM_SIZE);
    g_cmd = (Cmd *)malloc(n * sizeof *g_cmd);
    /* the system call 0x8C0000E0: with r4 = 1 the game leaves for the console's menu (hle_left), with any other value not */
    {
        static Sh4 c;
        u32 wrong = 0;
        for (u32 r4 = 0; r4 < 6; r4++) {
            hle_init();
            wrong += hle_left() != 0;
            c.r[4] = r4 == 5 ? 0xFFFFFFFFu : r4; c.r[7] = 0; c.r[0] = 9; c.pr = 0x8C604290u; c.pc = STUB_SYSTEM;
            wrong += hle_dispatch(&c, STUB_SYSTEM) != 1 || c.pc != c.pr || c.r[0] != 0 || hle_left() != (r4 == 1);
        }
        hle_init();
        wrong += hle_left() != 0;
        if (wrong) { printf("gd_check: FAIL the call to the console's menu: %u wrong\n", wrong); return 1; }
    }
    char gdi[600];
    snprintf(gdi, sizeof gdi, "%s/disc.gdi", argv[1]);
    u32 bad = 0, kept = 0, errs = 0, runs = 0, reads[2] = {0, 0};
    for (int d = g_plant ? 2 : 0; d < 4; d++) {       /* (a planted fault: the cut discs) */
        make_disc(argv[1], d & 1 ? 2048 : 2352, d & 2 ? 1400 + below(600) : ~0u);
        make_cmds(n);
        const Out ref = one_way(gdi, n, 0, 0, 0, "parts");
        bad += ref.bad; errs += ref.errors; runs++;
        /* the read-ahead worker, KB for kept files, long requests */
        static const int k_way[6][3] = {{1, 0, 0}, {1, 2048, 0}, {0, 0, 1}, {1, 0, 1}, {1, 256, 1}, {0, 2048, 1}};
        for (int w = 0; w < 6; w++) {
            char name[64];
            snprintf(name, sizeof name, "disc %d worker %d kept %dK long %d", d, k_way[w][0], k_way[w][1], k_way[w][2]);
            const Out o = one_way(gdi, n, k_way[w][0], (u32)k_way[w][1], k_way[w][2], name);
            runs++;
            reads[k_way[w][2]] += w == 3 || w == 0 ? o.st.fsreads + o.st.ahead : 0;
            bad += o.bad; kept += o.st.kept;
            if (o.marks != ref.marks || o.mark_hash != ref.mark_hash) { printf("%s: the memory layer was told of other ranges\n", name); bad++; }
            if (o.sectors != ref.sectors) { printf("%s: %u sectors counted, not %u\n", name, o.sectors, ref.sectors); bad++; }
            if (o.errors != ref.errors) { printf("%s: %u unreadable sectors, not %u\n", name, o.errors, ref.errors); bad++; }
        }
        g_moody = 1;
        for (int w = 0; w < 4; w++) { /* the worker or not, long requests or not */
            char name[64];
            snprintf(name, sizeof name, "disc %d, a moody card, worker %d long %d", d, w & 1, w >> 1);
            const Out o = one_way(gdi, n, w & 1, 0, w >> 1, name);
            runs++;
            bad += o.bad;
            if (o.sectors != ref.sectors) { printf("%s: %u sectors counted, not %u\n", name, o.sectors, ref.sectors); bad++; }
            if (o.errors != ref.errors) { printf("%s: %u unreadable sectors, not %u\n", name, o.errors, ref.errors); bad++; }
        }
        g_moody = 0;
        free(g_disc);
    }
    if (g_plant) {
        printf("gd_check: %s planted fault %d: %u differences\n", bad ? "OK" : "FAIL", g_plant, bad);
        return !bad;
    }
    const int ok = !bad && kept > n / 2 && errs > 20 && reads[1] < reads[0] && g_refused > n / 2;
    printf("gd_check: %s %u commands in %u ways of serving them, %u from kept files, %u requests with long ones for %u, %u unreadable sectors, %u requests refused once, %u differences\n", ok ? "OK" : "FAIL",
           n * runs, runs, kept, reads[1], reads[0], errs, g_refused, bad);
    return !ok;
}

/* A copy of the disc that broke off is refused, and a disc that works never is (source/core/hw/gameid.c with the disc layer
 * source/core/hw/hle.c, the code itself). On made-up discs in a folder: a .gdi with its track files, a header, a root directory
 * with 1ST_READ.BIN and files the game never opens, and /SONICAD, in 2,352 and 2,048 bytes a sector, in the original's order
 * (1ST_READ.BIN last), with it first, and with the last files in a track of their own; the game's own file table in main RAM.
 *   - refused with checks 1 and 2, logged and started with check 0: the data track cut at many places from its first byte to
 *     the last byte of its last file; a track file of full length whose end is empty (00 or FF) or holds other data; a missing
 *     track with files in it. The last line says so, names no key and fits the 255 characters the 3DS keeps of a line;
 *   - started with every check, without a word about the copy: whole discs, also longer or shorter than the original or than their
 *     header says, without the empty end, with a last sector that is not filled up, with files moved, without the raw
 *     sectors' marks, without 1ST_READ.BIN, with a record that points behind the end (a file the game never opens; one of its
 *     table when the header says the track is whole), with a file of no length anywhere;
 *   - another release's disc is refused as another release's, cut or not;
 *   - after a preparation that failed (gameid_copy): cut, damaged, or not to say.
 * Host only, no game data:
 *   clang -O2 -std=gnu11 -Wall -D_CRT_SECURE_NO_WARNINGS -Isource tests/disc_whole_check.c -o build/tests/disc_whole.exe
 * usage: disc_whole <folder> [planted fault]     a planted fault must be reported (exit 1)
 *   1 no file is ever missed (as until 0.5.1), 2 an end that was never written is not seen, 3 whole sectors are counted, not
 *   bytes, 4 the header's length is not looked at, 5 a raw sector without its mark counts as empty on every disc,
 *   6 the table's files are not looked at, 7 a track is refused for being shorter than its header says
 * Prints one line per failure and "disc_whole: N checks, K failed" (exit 1 on a failure). */
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../source/core/hw/hle.c"

static int g_plant;
/* the disc layer's answers, with the planted faults */
static int t_holds(u32 fad, u32 bytes) {
    if (g_plant == 1) return 1;
    if (g_plant == 3) return gd_holds(fad, (bytes + 2047) / 2048 * 2048);
    if (g_plant == 6 && bytes <= 20000 && bytes % 2048) return 1;    /* (the header and the directories are whole sectors) */
    if (g_plant == 7 && gd_track_sectors(45150) < 700) return 0;
    return gd_holds(fad, bytes);
}
static int t_unwritten(u32 fad, u32 n) {
    u8 raw[2352];
    if (g_plant == 2) return 0;
    if (g_plant == 5 && gd_track_for(fad)->sector_size == 2352)
        return gd_probe_read(fad + n - 1, 1, raw) && memcmp(raw, "\0\xFF\xFF\xFF\xFF\xFF\xFF\xFF\xFF\xFF\xFF", 12);
    return gd_unwritten(fad, n);
}
static int t_read(u32 fad, u32 n, u8 *dst) {
    const int r = gd_read_sectors(fad, n, dst);
    if (g_plant == 4 && fad == 45166 && n == 1) memset(dst + 80, 0, 4);
    return r;
}
#define gd_holds t_holds
#define gd_unwritten t_unwritten
#define gd_read_sectors t_read
#include "../source/core/hw/gameid.c"
#undef gd_holds
#undef gd_unwritten
#undef gd_read_sectors

/* ---- what the two files need of the rest ---- */
u8 *g_ram, *g_vram;
u8 g_ram_arr[RAM_SIZE + RAM_PAD], g_code_line[RAM_SIZE >> 5];
u8 *mem_phys_ptr(u32 a, u32 len) { (void)a; (void)len; return NULL; }
static char g_last[1024], g_all[65536];     /* the last line, every line of this start */
void dc_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_last, sizeof g_last, fmt, ap);
    va_end(ap);
    const size_t n = strlen(g_all);
    snprintf(g_all + n, sizeof g_all - n, "%s", g_last);
}
const char *g_replog_game_now;
u64 (*g_prof_clock)(void);
u64 g_prof_exact;
u32 g_sq[16];
Sh4 g_cpu;
volatile u32 g_emu_where, g_emu_wakes;
int g_cold_oom;
u8 *flash_data(void) { static u8 f[16]; return f; }
void holly_raise(u32 b) { (void)b; }
int dc_sound_output(void) { return 0; }
void dc_flash_settings_written(void) {}
u8 mem_read8_slow(u32 a) { (void)a; return 0; }
u32 mem_read32_slow(u32 a) { (void)a; return 0; }
u32 mem_w32_other(u32 a, u32 v) { (void)a; (void)v; return 0; }
u32 mem_w8_other(u32 a, u8 v) { (void)a; (void)v; return 0; }

static int g_checks, g_fail;
#define CHECK(c, ...)                                          \
    do {                                                       \
        g_checks++;                                            \
        if (!(c) && g_fail++ < 20) {                           \
            printf("FAIL %d: ", __LINE__);                     \
            printf(__VA_ARGS__);                               \
            printf("\n");                                      \
        }                                                      \
    } while (0)

/* ---- the disc ---- */
#define T3 45000u
#define NF 60                                   /* files in /SONICAD */
#define N_SEC 1400                              /* sectors at most */
enum { LAST, FIRST, OWN_TRACK };                /* where 1ST_READ.BIN lies: OWN_TRACK: with ten more files in a fifth track */
typedef struct {
    u32 ss;                                     /* bytes a sector of the data tracks */
    int order;
    const char *product, *version;              /* NULL: the European release's */
    u32 volume;                                 /* the header's length; 0: the true one, 1: none, else this */
    u32 extra;                                  /* empty sectors behind the last file */
    int no_marks, no_first, web_out, table_out; /* the odd discs of the head of this file */
    u32 first_size;                             /* 1ST_READ.BIN's size, 0: 100,000 bytes and a bit */
} Disc;
static u8 g_pay[N_SEC][2048];                   /* the payloads, from LBA 45000 */
static u32 g_n, g_own, g_need;                  /* sectors; the first of the fifth track (0: none); bytes of the last file's last sector */
static u32 g_end;                               /* the sector behind the last file */
static char g_dir[400], g_gdi[500];

static void put32(u8 *p, u32 v) { memcpy(p, &v, 4); }
static u8 *g_rec;
static u32 g_rec_n;
static void rec(const char *name, u32 lba, u32 size, int dir, int special) {
    u8 r[64] = {0};
    const u32 nl = special ? 1 : (u32)strlen(name), len = (33 + nl + 1) & ~1u;
    r[0] = (u8)len; put32(r + 2, lba); put32(r + 10, size); r[25] = dir ? 2 : 0; r[32] = (u8)nl;
    if (special) r[33] = (u8)(special - 1);
    else memcpy(r + 33, name, nl);
    if (g_rec_n / 2048 != (g_rec_n + len - 1) / 2048) g_rec_n = (g_rec_n / 2048 + 1) * 2048;
    memcpy(g_rec + g_rec_n, r, len);
    g_rec_n += len;
}
static void slot(u32 i, const char *name, u32 lba, u32 size) { /* the game's table in main RAM (gameid.h) */
    u8 *p = g_ram + ((0x8C6959B0u + i * 44) & (RAM_SIZE - 1));
    memset(p, 0, 44);
    put32(p, lba); put32(p + 4, size);
    strcpy((char *)p + 10, name);
}
static u32 g_file_lba[NF], g_file_size[NF], g_1st_lba, g_1st_size;

static void field(u32 at, const char *s, u32 n) {
    memset(g_pay[0] + at, ' ', n);
    memcpy(g_pay[0] + at, s, strlen(s) < n ? strlen(s) : n);
}
static void make(const Disc *d) {
    for (u32 i = 0; i < N_SEC; i++)
        for (u32 b = 0; b < 2048; b++) g_pay[i][b] = (u8)(1 + (i * 31 + b * 7 + (b >> 8)) % 251);
    memset(g_pay[0], 0, 2048);
    field(0, GAMEID_IP_HW, 16);
    field(0x30, GAMEID_IP_AREA, 8);
    field(0x40, d->product ? d->product : GAMEID_IP_PRODUCT, 10);
    field(0x4A, d->version ? d->version : GAMEID_IP_VERSION, 6);
    memset(g_pay[16], 0, (32 - 16) * 2048);
    u32 at = 32;
    g_1st_size = d->first_size ? d->first_size : 100001;
    if (d->order == FIRST) { g_1st_lba = T3 + at; at += (g_1st_size + 2047) / 2048; }
    g_own = 0;
    for (u32 i = 0; i < NF; i++) {
        if (d->order == OWN_TRACK && i == NF - 10) at = g_own = at + 300; /* the audio track lies between */
        g_file_size[i] = i == 7 ? 0 : 1 + (i * 7919u) % 20000;
        g_file_lba[i] = i == 7 ? 0 : T3 + at;
        at += (g_file_size[i] + 2047) / 2048;
    }
    const u32 web = T3 + at;
    at += 3;
    if (d->order != FIRST) { g_1st_lba = T3 + at; at += (g_1st_size + 2047) / 2048; }
    g_end = at;
    g_need = d->order == FIRST ? 2048 : (g_1st_size - 1) % 2048 + 1;
    g_n = at + d->extra;
    if (g_n > N_SEC) { printf("disc_whole: the disc is too large\n"); exit(2); }
    for (u32 i = at; i < g_n; i++) memset(g_pay[i], 0, 2048);
    /* a disc whose table and records part company */
    if (d->table_out) { g_file_lba[20] = T3 + g_n + 50; g_file_size[20] = 5000; }
    g_rec = g_pay[20]; g_rec_n = 0;             /* the root: two sectors */
    rec("", T3 + 20, 4096, 1, 1); rec("", T3 + 20, 4096, 1, 2);
    rec("WEB.GIF;1", d->web_out ? T3 + g_n + 9000 : web, 6000, 0, 0);
    if (!d->no_first) rec("1ST_READ.BIN;1", g_1st_lba, g_1st_size, 0, 0);
    rec("SONICAD", T3 + 24, 6144, 1, 0);
    g_rec = g_pay[24]; g_rec_n = 0;             /* /SONICAD: three sectors */
    rec("", T3 + 24, 6144, 1, 1); rec("", T3 + 20, 4096, 1, 2);
    slot(0, ".", T3 + 24, 6144); slot(1, "..", T3 + 20, 4096);
    for (u32 i = 0; i < NF; i++) {
        char n[24], v[28];
        snprintf(n, sizeof n, "FILE%02u.PRS", (unsigned)i);
        snprintf(v, sizeof v, "%s;1", n);
        rec(v, g_file_lba[i], g_file_size[i], 0, 0);
        slot(2 + i, n, 100 + i, 200 + i);       /* the original's places: all moved here */
    }
    rec("NOT_IN_TABLE.BIN;1", T3 + g_n + 7000, 5000, 0, 0);
    u8 *h = g_ram + (0x8C6959A0u & (RAM_SIZE - 1));
    put32(h, NF + 2); put32(h + 4, NF + 2); put32(h + 8, T3 + 24 + 150); put32(h + 12, 0);
    u8 *pvd = g_pay[16];
    pvd[0] = 1; memcpy(pvd + 1, "CD001", 5);
    put32(pvd + 80, d->volume == 0 ? g_n : d->volume == 1 ? 0 : d->volume);
    put32(pvd + 156 + 2, T3 + 20); put32(pvd + 156 + 10, 4096);
}

/* One track file: sectors [from, to), cut after `bytes` bytes; from that byte on `fill` instead (-1: the file ends, -2: noise) */
static void track(const Disc *d, const char *name, u32 from, u32 to, u32 bytes, int fill) {
    char path[600];
    snprintf(path, sizeof path, "%s/%s", g_dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) { printf("disc_whole: cannot write to %s\n", g_dir); exit(2); }
    static u8 out[N_SEC * 2352];
    u32 n = 0;
    for (u32 i = from; i < to; i++) {
        if (d->ss == 2352) {
            memset(out + n, 0, 2352);
            if (!d->no_marks) {
                memset(out + n + 1, 0xFF, 10);
                out[n + 12] = (u8)i; out[n + 15] = 1;
            }
            memcpy(out + n + 16, g_pay[i], 2048);
            memset(out + n + 2064, 0x5A, 288);
        } else memcpy(out + n, g_pay[i], 2048);
        n += d->ss;
    }
    if (bytes < n) {
        if (fill == -1) n = bytes;
        else for (u32 i = bytes; i < n; i++) out[i] = fill == -2 ? (u8)(i * 2654435761u >> 24) | 1 : (u8)fill;
    }
    fwrite(out, 1, n, f);
    fclose(f);
}
#define WHOLE 0xFFFFFFFFu
static void write_disc(const Disc *d, u32 bytes, int fill) {    /* bytes: of the track with the last files */
    FILE *f = fopen(g_gdi, "wb");
    if (!f) { printf("disc_whole: cannot write to %s\n", g_dir); exit(2); }
    fprintf(f, "%d\r\n1 0 4 2352 track01.bin 0\r\n2 600 0 2352 track02.raw 0\r\n3 45000 4 %u track03.bin 0\r\n", g_own ? 5 : 3,
            (unsigned)d->ss);
    if (g_own) fprintf(f, "4 %u 0 2352 track04.raw 0\r\n5 %u 4 %u \"track 05.bin\" 0\r\n", (unsigned)(T3 + g_own - 100),
                       (unsigned)(T3 + g_own), (unsigned)d->ss);
    fclose(f);
    track(d, "track03.bin", 0, g_own ? g_own - 200 : g_n, g_own ? WHOLE : bytes, g_own ? -1 : fill);
    if (g_own) track(d, "track 05.bin", g_own, g_n, bytes, fill);
}

static const char NOT_WHOLE[] = "the copy of the disc is not complete: ";
static int names_a_key(const char *s) {         /* (as tests/boot_refusal_check.c) */
    for (const char *p = s; (p = strstr(p, "=0")) != NULL; p += 2)
        if (p > s && (isalnum((unsigned char)p[-1]) || p[-1] == '_')) return 1;
    return strstr(s, "skips this check") != NULL;
}
static void close_disc(void) {
    for (int i = 0; i < g_ntracks; i++) if (g_tracks[i].f) fclose(g_tracks[i].f);
    g_ntracks = 0;
}
static int copy_state(void) { close_disc(); return gameid_copy(g_gdi); } /* (cold_finish closes the disc) */
static int start(int mode) {
    close_disc();
    g_all[0] = g_last[0] = 0;
    gameid_set_check(mode);
    gameid_set_hint("disc_check");
    if (!gd_open(g_gdi)) return -1;
    GdStats a, b;
    gd_stats(&a);
    const int ok = gameid_disc();
    gd_stats(&b);
    CHECK(!memcmp(&a, &b, sizeof a), "the check's own reads are in the disc counters");
    return ok;
}
static int g_refused, g_started;
static void refused(const Disc *d, const char *what, u32 at) {
    make(d); /* (the table as the image holds it) */
    for (int mode = 0; mode <= 2; mode++) {
        const int ok = start(mode);
        CHECK(ok == !mode, "%s, %u bytes a sector, order %d, at %u, check %d: %s: %s", what, (unsigned)d->ss, d->order, (unsigned)at,
              mode, ok ? "started" : "refused", g_last);
        CHECK(!strncmp(g_last, NOT_WHOLE, sizeof NOT_WHOLE - 1) && strstr(g_last, "Copy the .gdi and all of its tracks again"),
              "%s, order %d, at %u, check %d: the last line does not say it: %s", what, d->order, (unsigned)at, mode, g_last);
        CHECK(strlen(g_last) <= 255 && !names_a_key(g_last), "%s: the line is too long or names a key: %s", what, g_last);
        CHECK(!strstr(g_last, "check 0: booting anyway") == !!mode, "%s, check %d: %s", what, mode, g_last);
        CHECK(gameid_copy_cut(), "%s, check %d: the page is not told", what, mode);
    }
    g_refused++;
}
static void started(const Disc *d, const char *what) {
    make(d);
    for (int mode = 0; mode <= 2; mode++) {
        const int ok = start(mode);
        CHECK(ok == 1 && !strstr(g_all, NOT_WHOLE) && !gameid_copy_cut(), "%s, %u bytes a sector, order %d, check %d: refused: %s", what,
              (unsigned)d->ss, d->order, mode, g_last);
    }
    CHECK(copy_state() == GAMEID_COPY_DAMAGED, "%s: after a failed preparation it is not \"damaged\"", what);
    g_started++;
}

int main(int argc, char **argv) {
    if (argc < 2) { printf("usage: disc_whole <folder> [planted fault]\n"); return 2; }
    if (argc > 2) g_plant = atoi(argv[2]);
    snprintf(g_dir, sizeof g_dir, "%s", argv[1]);
    snprintf(g_gdi, sizeof g_gdi, "%s/disc.gdi", g_dir);
    g_ram = g_ram_arr;
    char p[600];
    for (int k = 0; k < 3; k++) { /* the audio tracks: a few sectors, never read */
        snprintf(p, sizeof p, "%s/%s", g_dir, k == 0 ? "track01.bin" : k == 1 ? "track02.raw" : "track04.raw");
        FILE *f = fopen(p, "wb");
        if (!f) { printf("disc_whole: cannot write to %s\n", g_dir); return 2; }
        for (u32 i = 0; i < 4 * 2352; i++) fputc(0, f);
        fclose(f);
    }

    for (int s = 0; s < 2; s++)
        for (int order = LAST; order <= OWN_TRACK; order++) {
            const Disc base = {.ss = s ? 2048 : 2352, .order = order, .extra = 150};
            const u32 skip = s ? 0 : 16;
            Disc d = base;
            /* whole */
            make(&d); write_disc(&d, WHOLE, -1); started(&d, "a whole disc");
            const u32 first = g_own; /* the first sector of the track that is cut */
            const u32 last_byte = (g_end - 1 - first) * d.ss + skip + (order == FIRST ? 1 : g_need); /* of the last file */
            /* the last file of FIRST is the web file, which the game never opens: its table's last file counts */
            const u32 tab_end = (g_file_lba[NF - 1] - T3 + (g_file_size[NF - 1] - 1) / 2048 - first) * d.ss + skip +
                                (g_file_size[NF - 1] - 1) % 2048 + 1;
            const u32 need = order == FIRST ? tab_end : last_byte;
            write_disc(&d, need, -1); started(&d, "no empty end, and the last sector not filled up");
            write_disc(&d, (g_end - first) * d.ss, -1); started(&d, "no empty end");
            /* cut */
            const u32 cuts[] = {0, 1, 2000, d.ss, 5 * d.ss, 16 * d.ss + skip + 2047, 17 * d.ss, 20 * d.ss + 100, 21 * d.ss, 24 * d.ss,
                                25 * d.ss + 7, 27 * d.ss, 32 * d.ss, 40 * d.ss, 100 * d.ss + 1};
            for (u32 i = 0; i < sizeof cuts / sizeof *cuts; i++) {
                if (cuts[i] >= need) continue;
                write_disc(&d, cuts[i], -1); refused(&d, "a cut near the start", cuts[i]);
                CHECK(copy_state() == GAMEID_COPY_CUT || order != LAST, "after a failed preparation, cut at %u: not \"cut\"",
                      (unsigned)cuts[i]);
            }
            for (u32 k = 1; k < 40; k++) {
                const u32 at = (u32)((u64)need * k / 40) + k;
                if (at >= need) break;
                write_disc(&d, at, -1); refused(&d, "a cut", at);
                CHECK(copy_state() == GAMEID_COPY_CUT || order != LAST, "after a failed preparation, cut at %u: not \"cut\"",
                      (unsigned)at);
            }
            write_disc(&d, need - 1, -1); refused(&d, "the last byte of the last file missing", need - 1);
            write_disc(&d, need - d.ss, -1); refused(&d, "a sector of the last file missing", need - d.ss);
            /* the full length, but nothing (or something else) written from there on: 1ST_READ.BIN is looked at */
            if (order != FIRST) {
                const u32 b1 = (g_1st_lba - T3 - first) * d.ss;
                const int fills[] = {0, 0xFF, -2};
                for (int f = 0; f < 3; f++)
                    for (u32 at = order == LAST ? 30 * d.ss : 0; at <= b1; at += order == LAST ? (b1 - 30 * d.ss) / 3 : b1 / 3) {
                        if (s && fills[f] == -2) continue; /* 2,048 bytes a sector: other data cannot be told from a disc's */
                        write_disc(&d, at, fills[f]); refused(&d, "an end that was never written", at);
                        CHECK(copy_state() == GAMEID_COPY_CUT, "after a failed preparation, an empty end: not \"cut\"");
                    }
                if (!s) { write_disc(&d, b1 + 20 * d.ss, 0); refused(&d, "1ST_READ.BIN half written", b1 + 20 * d.ss); }
            }
            /* whole, but not like the original */
            d.extra = 0; make(&d); write_disc(&d, WHOLE, -1); started(&d, "without the 150 empty sectors");
            d.extra = 400; make(&d); write_disc(&d, WHOLE, -1); started(&d, "a longer track");
            d = base; d.volume = 1; make(&d); write_disc(&d, WHOLE, -1); started(&d, "no length in the header");
            d.volume = 504150; make(&d); write_disc(&d, WHOLE, -1); started(&d, "the original's length in the header of a shorter disc");
            CHECK(strstr(g_all, "sectors, the disc's header says 504150\n"), "the odd length is not in the log");
            d.volume = 9; make(&d); write_disc(&d, WHOLE, -1); started(&d, "a header that says less than there is");
            d = base; d.web_out = 1; make(&d); write_disc(&d, WHOLE, -1); started(&d, "a file the game never opens lies behind the end");
            d = base; d.no_marks = 1; make(&d); write_disc(&d, WHOLE, -1); started(&d, "raw sectors without their marks");
            d = base; d.first_size = 1; make(&d); write_disc(&d, WHOLE, -1); started(&d, "a 1ST_READ.BIN of one byte");
            d = base; d.first_size = 204800; make(&d); write_disc(&d, WHOLE, -1); started(&d, "a larger 1ST_READ.BIN");
            d = base; d.no_first = 1; make(&d); write_disc(&d, WHOLE, -1); started(&d, "no 1ST_READ.BIN");
            if (order != OWN_TRACK) {
                d = base; d.table_out = 1; make(&d); write_disc(&d, WHOLE, -1);
                started(&d, "a file of the table lies behind the end of a track that the header calls whole");
                CHECK(strstr(g_all, "gdi: track 3") && copy_state() == GAMEID_COPY_DAMAGED, "that disc after a failed preparation");
            } else {
                d = base; make(&d); write_disc(&d, WHOLE, -1);
                snprintf(p, sizeof p, "%s/track 05.bin", g_dir);
                close_disc();
                CHECK(!remove(p), "cannot remove %s", p);
                refused(&d, "a missing track with files in it", 0);
            }
            /* another release: said as before, cut or not */
            d = base; d.product = "MK-51000"; d.version = "V1.005"; make(&d);
            for (int c = 0; c < 2; c++) {
                write_disc(&d, c && order != OWN_TRACK ? 300 * d.ss : WHOLE, -1);
                for (int mode = 1; mode <= 2; mode++)
                    CHECK(!start(mode) && strstr(g_last, "this app runs only the European Sonic Adventure") && !gameid_copy_cut(),
                          "an American disc, check %d: %s", mode, g_last);
                CHECK(copy_state() == GAMEID_COPY_UNKNOWN, "an American disc after a failed preparation");
            }
        }
    close_disc();
    remove(g_gdi);
    CHECK(copy_state() == GAMEID_COPY_UNKNOWN, "no .gdi: not \"unknown\"");
    printf("disc_whole: %d checks, %d failed (%d broken copies refused, %d discs started)\n", g_checks, g_fail, g_refused, g_started);
    return g_fail != 0;
}

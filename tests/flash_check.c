/* The console's settings in the system flash (source/core/hw/flash_settings.h, hle.c's flash calls). No game data.
 *
 * The program's settings library is played here from its description: it looks for the header, formats a partition
 * without one (DELETE, then WRITE of an 18-byte header), finds the last good copy of a block by id and CRC, writes a
 * changed copy into the next free block and marks it in the bitmap, and clears out a full partition (reads what lives,
 * DELETE, header, writes it back). Everything goes through hle_flashrom, by the calls the boot ROM offers. Required:
 *   1. the flash stays empty until the program formats it (recordings made before see no other flash)
 *   2. after that the sound mode is answered (stereo), in the first try, and the language is English
 *   3. a change is kept: mono, stereo, 600 times, through the clearing out; never an unanswered question
 *   4. the clearing out gets an empty partition: a DELETE with a header there puts nothing in
 *   5. a DELETE of another partition is plain, and touches no other
 *   6. the preparation from the disc (flash_settings_format) gives the same partition as the program's formatting
 *   7. the core knows each change as soon as it is written (dc_flash_settings_written, flash_settings_sound), once, also
 *      through a clearing out: that is what the app keeps
 *   8. a kept Mono is answered at the first question of the next start
 *
 * usage: flash_check [planted fault]
 *   1 nothing is put in at the formatting (0.5.0: the program asks 500,000 times), 2 the block is put in at every DELETE,
 *   3 the flash is formatted from the start, 4 a wrong CRC, 5 the bitmap says the block is free, 6 the kept choice is not
 *   put in, 7 the core reads the oldest block, 8 the core takes a block with a wrong CRC
 * Exit code: 0 all as required, 1 not (which run.sh wants for a planted fault). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core/hw/flash_settings.h"
static int g_plant;
static void plant_format(u8 *flash, int mono) {
    if (g_plant == 1) return;
    flash_settings_format(flash, g_plant == 6 ? 0 : mono);
    if (g_plant == 4) flash[FLASH_SYS_OFF + 64 + 62] ^= 1;
    if (g_plant == 5) flash[FLASH_SYS_OFF + 0x3FC0] = 0xFF;
}
static int plant_formatted(const u8 *flash) { return g_plant == 2 ? 0 : flash_settings_formatted(flash); }
#define flash_settings_format plant_format
#define flash_settings_formatted plant_formatted
#include "../source/core/hw/hle.c"
#undef flash_settings_format
#undef flash_settings_formatted

/* ---- what hle.c needs of the rest ---- */
u8 *g_ram, *g_vram;
u8 g_ram_arr[RAM_SIZE + RAM_PAD], g_code_line[RAM_SIZE >> 5];
u64 (*g_prof_clock)(void);
u64 g_prof_exact;
u32 g_sq[16];
Sh4 g_cpu;
volatile u32 g_emu_where, g_emu_wakes;
int g_cold_oom;
static u8 g_flash[0x20000];
u8 *flash_data(void) { return g_flash; }
void dc_log(const char *f, ...) { (void)f; }
/* dc_hw.c's two */
static int g_sound; static u32 g_changes;
int dc_sound_output(void) { return g_sound; }
static int seen_sound(void) {
    if (g_plant == 7) return flash_settings_formatted(g_flash) ? g_flash[FLASH_SYS_OFF + 72] & 1 : -1;
    if (g_plant == 8) { /* the last block the bitmap calls written, good or not */
        int n = 0;
        while (n < 254 && !(g_flash[FLASH_SYS_OFF + 0x3FC0 + (n >> 3)] & (0x80u >> (n & 7)))) n++;
        return n ? g_flash[FLASH_SYS_OFF + 64 * n + 8] : -1;
    }
    return flash_settings_sound(g_flash);
}
void dc_flash_settings_written(void) {
    const int s = seen_sound();
    if (s < 0 || s == g_sound) return;
    g_sound = s;
    g_changes++;
}
void holly_raise(u32 b) { (void)b; }
u8 *mem_phys_ptr(u32 a, u32 len) { (void)len; return g_ram + (a & (RAM_SIZE - 1)); }
u8 mem_read8_slow(u32 a) { return g_ram[a & (RAM_SIZE - 1)]; }
u32 mem_read32_slow(u32 a) { u32 v; memcpy(&v, g_ram + (a & (RAM_SIZE - 1)), 4); return v; }
u32 mem_w32_other(u32 a, u32 v) { memcpy(g_ram + (a & (RAM_SIZE - 1)), &v, 4); return 0; }
u32 mem_w8_other(u32 a, u8 v) { g_ram[a & (RAM_SIZE - 1)] = v; return 0; }

/* ---- the boot ROM's calls ---- */
#define BUF 0x8C100000u     /* the program's buffer */
static u8 *buf(void) { return g_ram + (BUF & (RAM_SIZE - 1)); }
static u32 rom(u32 fn, u32 r4, u32 r5, u32 r6) {
    Sh4 *c = &g_cpu;
    c->r[4] = r4; c->r[5] = r5; c->r[6] = r6; c->r[7] = fn;
    hle_flashrom(c);
    return c->r[0];
}
static u32 g_deletes, g_part_off, g_part_size;
static void f_read(u32 at, void *to, u32 n) { rom(1, g_part_off + at, BUF, n); memcpy(to, buf(), n); }
static void f_write(u32 at, const void *from, u32 n) { memcpy(buf(), from, n); rom(2, g_part_off + at, BUF, n); }

/* ---- the program's library, as described ---- */
#define DATA_BLOCKS 254     /* 64 bytes each, between the header and the bitmap (0x3FC0) */
static int lib_header(void) {
    u8 h[18];
    f_read(0, h, 18);
    return !memcmp(h, "KATANA_FLASH____", 16) && h[16] == 2 && h[17] == 0;
}
static void lib_write_header(void) {
    u8 h[18];
    memcpy(h, "KATANA_FLASH____", 16); h[16] = 2; h[17] = 0;
    f_write(0, h, 18);
}
static int g_left;          /* the bytes that were not empty after a DELETE with a header there (rule 4) */
static void lib_delete(int clearing) {
    rom(3, g_part_off, 0, 0);
    g_deletes++;
    if (clearing) for (u32 i = 0; i < g_part_size; i++) g_left += g_flash[g_part_off + i] != 0xFF;
}
static u32 lib_used(void) { /* the data blocks the bitmap calls written: they fill up from the front */
    u8 m[64]; u32 n = 0;
    f_read(0x3FC0, m, 64);
    while (n < DATA_BLOCKS && !(m[n >> 3] & (0x80u >> (n & 7)))) n++;
    return n;
}
static int lib_find(u32 id, u8 *b) { /* the last good copy */
    for (u32 n = lib_used(); n-- > 0;) {
        f_read(64 + n * 64, b, 64);
        const u16 crc = flash_settings_crc(b, 62);
        if ((u32)(b[0] | b[1] << 8) == id && b[62] == (u8)crc && b[63] == (u8)(crc >> 8)) return 1;
    }
    return 0;
}
static void lib_put(u32 n, u8 *b) {
    const u16 crc = flash_settings_crc(b, 62);
    u8 m;
    b[62] = (u8)crc; b[63] = (u8)(crc >> 8);
    f_read(0x3FC0 + (n >> 3), &m, 1);
    m &= (u8)~(0x80u >> (n & 7));
    f_write(0x3FC0 + (n >> 3), &m, 1);
    f_write(64 + n * 64, b, 64);
}
static void lib_mount(void) {
    if (lib_header()) return;
    lib_delete(0);
    lib_write_header();
}
static int get_sound(void) { /* 0 stereo, 1 mono, -1 no answer: the program asks again */
    u8 b[64];
    lib_mount();
    return lib_find(5, b) && b[8] <= 1 ? b[8] : -1;
}
static int set_sound(int mode) {
    u8 b[64];
    lib_mount();
    if (!lib_find(5, b)) return -1;
    b[8] = (u8)mode;
    u32 n = lib_used();
    if (n == DATA_BLOCKS) { lib_delete(1); lib_write_header(); n = 0; }
    lib_put(n, b);
    return 0;
}

static int g_bad;
static void want(int ok, const char *what) { if (!ok && ++g_bad <= 8) printf("  not so: %s\n", what); }
static int all_ff(u32 off, u32 n) { for (u32 i = 0; i < n; i++) if (g_flash[off + i] != 0xFF) return 0; return 1; }

int main(int argc, char **argv) {
    static u8 before[0x20000], cold[0x20000];
    g_plant = argc > 1 ? atoi(argv[1]) : 0;
    g_ram = g_ram_arr;
    memset(g_flash, 0xFF, sizeof g_flash);
    memcpy(g_flash + 0x1A000, "00211Dreamcast  ", 16);
    if (g_plant == 3) flash_settings_format(g_flash, 0);

    /* 1: reading and asking for the partition's place change nothing */
    want(rom(0, 2, BUF, 0) == 0, "INFO answers for partition 2");
    memcpy(&g_part_off, buf(), 4); memcpy(&g_part_size, buf() + 4, 4);
    want(g_part_off == FLASH_SYS_OFF && g_part_size == FLASH_SYS_SIZE, "partition 2 lies at 0x1C000, 16 KiB");
    if (g_part_off != FLASH_SYS_OFF || g_part_size != FLASH_SYS_SIZE) return 1;
    lib_header();
    want(all_ff(FLASH_SYS_OFF, FLASH_SYS_SIZE), "the flash is empty until the program formats it");

    /* 2: the first question */
    u32 tries = 1;
    while (get_sound() < 0 && tries < 1000) tries++;
    want(tries == 1 && get_sound() == 0, "the first question for the sound is answered: stereo");
    u8 b[64] = {0};
    want(lib_find(5, b) && b[7] == 1, "the language is English");
    want(g_deletes == 1 || g_plant == 3, "the program formatted once");

    /* 6: the preparation from the disc */
    memset(cold, 0xFF, sizeof cold);
    flash_settings_format(cold, 0);
    want(!memcmp(cold + FLASH_SYS_OFF, g_flash + FLASH_SYS_OFF, FLASH_SYS_SIZE), "both ways of formatting give the same bytes");

    /* 3, 4: changes, through the clearing out */
    u32 changes = 0;
    for (; changes < 600 && !g_bad; changes++) {
        const int m = !(changes & 1);
        want(set_sound(m) == 0, "a change is taken");
        want(get_sound() == m, "a change is kept");
        want(g_sound == m && g_changes == changes + 1, "the core knows the change, and sees it once");
    }
    want(g_deletes >= 3, "the partition was cleared out twice");
    want(g_left == 0, "the clearing out gets an empty partition");
    want(lib_find(5, b) && b[7] == 1, "the language is still English");

    /* 5: the other partitions */
    static const u32 other[4] = {0x1A000, 0x18000, 0x10000, 0};
    static const u32 size[4] = {0x2000, 0x2000, 0x8000, 0x10000};
    for (int i = 0; i < 4; i++) {
        memset(g_flash + other[i], 0x5A, size[i]);
        memcpy(before, g_flash, sizeof before);
        rom(3, other[i], 0, 0);
        want(all_ff(other[i], size[i]), "another partition is plainly emptied");
        memset(before + other[i], 0xFF, size[i]);
        want(!memcmp(before, g_flash, sizeof before), "and nothing else is touched");
    }
    /* 8: the next start, the flash empty again and Mono kept */
    memset(g_flash + FLASH_SYS_OFF, 0xFF, FLASH_SYS_SIZE);
    g_sound = 1;
    want(get_sound() == 1 && g_sound == 1, "a kept Mono is answered at the next start");
    want(lib_find(5, b) && b[7] == 1, "in English");
    want(set_sound(0) == 0 && get_sound() == 0 && g_sound == 0, "and can be taken back");

    if (g_bad) { printf("flash: %d not as required (plant %d), first question answered after %u tries\n", g_bad, g_plant, tries); return 1; }
    printf("flash: the sound is answered at the first question; %u changes kept through %u clearings out\n", changes, g_deletes - 1);
    return 0;
}

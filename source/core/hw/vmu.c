/* Dreamcast Visual Memory Unit on the Maple bus (see vmu.h).
 *
 * Protocol (Maple storage function, as the real VMU and other emulators
 * answer it):
 *   DEVICE_REQUEST / ALL_STATUS_REQUEST -> device info: functions storage |
 *       LCD | clock, with their function definition words.
 *   GET_MEMORY_INFO (10) -> the 24-byte media info, which on a VMU is the
 *       system block at offset 0x40 (sizes and locations of FAT, directory,
 *       user area).
 *   BLOCK_READ (11)  -> location word echoed + 512 bytes (one phase).
 *   BLOCK_WRITE (12) -> 128 bytes at phase 0-3 of the block (4 writes per
 *       block, as the storage definition word says), ACK.
 *   GET_LAST_ERROR (13, "block complete write", phase 4) -> ACK.
 *   LCD block write: the 48x32 picture, kept for display. Clock: read gives
 *   the emulated RTC, write and beep (SET_CONDITION) are accepted.
 * The location word holds the partition in byte 0, the phase in byte 1 and
 * the block number big-endian in bytes 2-3. Block data is copied byte for
 * byte in memory order, so the image is a standard raw VMU dump. */
#include "core/hw/vmu.h"

#include <stdio.h>
#include <stdlib.h>

#define F_STORAGE 0x02000000u
#define F_LCD     0x04000000u
#define F_CLOCK   0x08000000u

/* Maple response codes */
#define R_DEVINFO   5u
#define R_ALLINFO   6u
#define R_ACK       7u
#define R_DATA      8u
#define R_FILEERR   0xFBu
#define R_BADCMD    0xFDu
#define R_BADFUNC   0xFEu

static u8 g_img[VMU_SIZE];
static int g_plugged, g_have_img;
static u32 g_writes, g_last_wblock = 0xFFFFFFFFu, g_last_wphase;
static u32 g_clock_reads; /* F_CLOCK block reads (vmu.h) */
static u8 g_lcd[192];
static u32 g_lcd_gen;
int g_vmu_log;
const u8 *g_vmu_minfo; /* vmu.h */
int g_vmu_storage_only; /* vmu.h */

static void put16(u8 *p, u32 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); }

/* One block of a freshly formatted image (vmu_format, and vmu_fresh_hash without a 128 KB buffer). */
static void format_block(u32 blk, u8 *b) {
    memset(b, 0, VMU_BLOCK);
    if (blk == 255) { /* system (root) block */
        u8 *root = b;
        memset(root, 0x55, 16);                 /* format mark */
        static const u8 date[8] = {0x19, 0x99, 0x09, 0x09, 0x00, 0x00, 0x00, 0x03}; /* BCD 1999-09-09 00:00:00, Thursday */
        memcpy(root + 0x30, date, 8);
        /* Media info (what GET_MEMORY_INFO returns). */
        put16(root + 0x40, 255);                /* last block number */
        put16(root + 0x42, 0);                  /* partition */
        put16(root + 0x44, 255);                /* system block */
        put16(root + 0x46, 254);                /* FAT block */
        put16(root + 0x48, 1);                  /* FAT size in blocks */
        put16(root + 0x4A, 253);                /* directory, first (highest) block */
        put16(root + 0x4C, 13);                 /* directory size in blocks (253..241) */
        put16(root + 0x4E, 0);                  /* volume icon */
        put16(root + 0x50, 200);                /* user blocks (0..199) */
        put16(root + 0x52, 31);                 /* as on a card formatted by the Dreamcast BIOS */
        put16(root + 0x56, 128);                /* largest mini-game (executable) file, blocks */
    } else if (blk == 254) { /* FAT block 254: 0xFFFC free, 0xFFFA end of chain, else the next block. */
        u8 *fat = b;
        for (u32 k = 0; k < 256; k++) put16(fat + k * 2, 0xFFFC);
        put16(fat + 255 * 2, 0xFFFA);           /* system block */
        put16(fat + 254 * 2, 0xFFFA);           /* FAT */
        for (u32 k = 253; k > 241; k--) put16(fat + k * 2, k - 1); /* directory chain, downwards */
        put16(fat + 241 * 2, 0xFFFA);
    }
    /* Directory blocks 241-253 and the user blocks: all zero = no files. */
}

void vmu_format(u8 *img) {
    for (u32 k = 0; k < VMU_SIZE / VMU_BLOCK; k++) format_block(k, img + k * VMU_BLOCK);
}

int vmu_image_ok(const u8 *img, u32 size) {
    if (!img || size != VMU_SIZE) return 0;
    for (int i = 0; i < 16; i++) if (img[255 * VMU_BLOCK + i] != 0x55) return 0;
    return 1;
}

void vmu_set_image(const u8 *img) {
    if (img) memcpy(g_img, img, VMU_SIZE);
    else vmu_format(g_img);
    g_have_img = 1;
}

void vmu_plug(int plugged) {
    g_plugged = plugged != 0;
    if (g_plugged && !g_have_img) vmu_set_image(NULL);
}
int vmu_plugged(void) { return g_plugged; }
void vmu_reset(void) {
    g_plugged = 0;
    g_have_img = 0;
    memset(g_img, 0, sizeof g_img);
    g_writes = 0;
    g_last_wblock = 0xFFFFFFFFu;
    g_last_wphase = 0;
    g_clock_reads = 0;
    memset(g_lcd, 0, sizeof g_lcd);
    g_lcd_gen = 0;
}
const u8 *vmu_image(void) { return g_img; }
u32 vmu_writes(void) { return g_writes; }
u32 vmu_clock_reads(void) { return g_clock_reads; }

static u32 fnv_bytes(const u8 *p, u32 n) {
    u32 h = 2166136261u;
    for (u32 i = 0; i < n; i++) h = (h ^ p[i]) * 16777619u;
    return h;
}
u32 vmu_hash(void) { return fnv_bytes(g_img, VMU_SIZE); }
u32 vmu_hash_of(const u8 *img) { return fnv_bytes(img, VMU_SIZE); }
int vmu_save_finished(void) {
    const u8 *root = g_img + 255 * VMU_BLOCK;
    u32 fat = root[0x46] | (u32)root[0x47] << 8;
    return g_last_wblock == fat && g_last_wphase == 3;
}
u32 vmu_fresh_hash(void) { /* block by block: no 128 KB allocation that could fail (and return a wrong 0) */
    static u32 h;
    if (!h) {
        u8 b[VMU_BLOCK];
        u32 x = 2166136261u;
        for (u32 k = 0; k < VMU_SIZE / VMU_BLOCK; k++) {
            format_block(k, b);
            for (u32 i = 0; i < VMU_BLOCK; i++) x = (x ^ b[i]) * 16777619u;
        }
        h = x;
    }
    return h;
}
const u8 *vmu_lcd(u32 *gen) { if (gen) *gen = g_lcd_gen; return g_lcd; }

/* ---- Maple ------------------------------------------------------------------- */

static void put_bytes(u32 *out, const u8 *src, u32 nbytes) {
    for (u32 i = 0; i < nbytes; i += 4) memcpy(&out[i / 4], src + i, 4);
}

static u32 devinfo(u32 *out) {
    u8 info[112];
    memset(info, 0, sizeof(info));
    u32 w[4] = {
        F_STORAGE | F_LCD | F_CLOCK,
        0x403F7E7Eu, /* clock definition */
        0x00100500u, /* LCD: 48x32, 1 bit (bytes 00 05 10 00) */
        0x00410F00u, /* storage: 1 partition, 512-byte blocks, 1 read / 4 write accesses (bytes 00 0F 41 00) */
    };
    memcpy(info, w, 16);
    if (g_vmu_storage_only) { /* the cold boot's card: a storage unit only (vmu.h) */
        const u32 s[4] = {F_STORAGE, w[3], 0, 0};
        memcpy(info, s, 16);
    }
    info[16] = 0xFF;  /* area code: all regions */
    info[17] = 0;     /* connector direction */
    memcpy(info + 18, "Visual Memory                 ", 30);
    memcpy(info + 48, "Produced By or Under License From SEGA ENTERPRISES,LTD.     ", 60);
    info[108] = 0x7C; info[109] = 0x00; /* standby current 12.4 mA */
    info[110] = 0x82; info[111] = 0x00; /* max current 13.0 mA */
    put_bytes(out, info, 112);
    return 28;
}

/* Seconds since 1950 -> year, month, day, hour, minute, second, weekday (0 = Monday). */
static void rtc_split(u32 rtc, u32 *t) {
    s64 days = rtc / 86400u, z = days - 7305 + 719468; /* 1950 -> 1970 is 7305 days */
    u32 sec = rtc % 86400u;
    s64 era = (z >= 0 ? z : z - 146096) / 146097;
    u32 doe = (u32)(z - era * 146097);
    u32 yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    u32 doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    u32 mp = (5 * doy + 2) / 153;
    u32 d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9;
    t[0] = (u32)(yoe + era * 400) + (m <= 2);
    t[1] = m; t[2] = d;
    t[3] = sec / 3600; t[4] = sec / 60 % 60; t[5] = sec % 60;
    t[6] = (u32)((days + 6) % 7); /* 1950-01-01 was a Sunday */
}

static const char *cmd_name(u32 cmd) {
    switch (cmd) {
    case 1: return "DEVICE_REQUEST";
    case 2: return "ALL_STATUS";
    case 3: return "RESET";
    case 4: return "SHUTDOWN";
    case 9: return "GET_CONDITION";
    case 10: return "GET_MEMORY_INFO";
    case 11: return "BLOCK_READ";
    case 12: return "BLOCK_WRITE";
    case 13: return "GET_LAST_ERROR";
    case 14: return "SET_CONDITION";
    default: return "?";
    }
}

static u32 vmu_cmd(u32 cmd, const u32 *in, u32 nin, u32 *out, u32 *nout, u32 rtc) {
    *nout = 0;
    switch (cmd) {
    case 1: *nout = devinfo(out); return R_DEVINFO;
    case 2: *nout = devinfo(out); return R_ALLINFO;
    case 3: case 4: return R_ACK;
    default: break;
    }
    if (nin < 1) return R_BADCMD;
    u32 func = in[0], loc = nin > 1 ? in[1] : 0;
    u32 phase = (loc >> 8) & 0xFF, block = ((loc >> 16) & 0xFF) << 8 | (loc >> 24);
    switch (cmd) {
    case 10: /* GET_MEMORY_INFO */
        if (func != F_STORAGE) return R_BADFUNC;
        out[0] = F_STORAGE;
        if (g_vmu_minfo) { put_bytes(out + 1, g_vmu_minfo, 24); *nout = 7; return R_DATA; } /* the cold boot's card */
        put_bytes(out + 1, g_img + 255 * VMU_BLOCK + 0x40, 24);
        *nout = 7;
        return R_DATA;
    case 11: /* BLOCK_READ */
        if (func == F_STORAGE) {
            if (nin < 2 || block > 255 || phase != 0) return R_FILEERR;
            out[0] = F_STORAGE;
            out[1] = loc;
            put_bytes(out + 2, g_img + block * VMU_BLOCK, VMU_BLOCK);
            *nout = 2 + VMU_BLOCK / 4;
            return R_DATA;
        }
        if (func == F_CLOCK) {
            u32 t[7];
            u8 b[8];
            rtc_split(rtc, t);
            b[0] = (u8)t[0]; b[1] = (u8)(t[0] >> 8);
            for (int i = 1; i < 7; i++) b[i + 1] = (u8)t[i];
            out[0] = F_CLOCK;
            put_bytes(out + 1, b, 8);
            *nout = 3;
            g_clock_reads++;
            return R_DATA;
        }
        return R_BADFUNC;
    case 12: /* BLOCK_WRITE */
        if (func == F_STORAGE) {
            u32 nbytes = (nin - 2) * 4, off = block * VMU_BLOCK + phase * (VMU_BLOCK / 4);
            if (nin < 3 || block > 255 || phase > 3 || nbytes > VMU_BLOCK / 4) return R_FILEERR;
            memcpy(g_img + off, in + 2, nbytes);
            g_writes++;
            g_last_wblock = block;
            g_last_wphase = phase;
            return R_ACK;
        }
        if (func == F_LCD) {
            u32 nbytes = nin > 2 ? (nin - 2) * 4 : 0;
            if (nbytes > sizeof(g_lcd)) nbytes = sizeof(g_lcd);
            memcpy(g_lcd, in + 2, nbytes);
            g_lcd_gen++;
            return R_ACK;
        }
        if (func == F_CLOCK) return R_ACK; /* setting the clock: the emulated RTC stays */
        return R_BADFUNC;
    case 13: /* GET_LAST_ERROR: completes a block write (phase 4) */
        if (func != F_STORAGE) return R_BADFUNC;
        return R_ACK;
    case 14: /* SET_CONDITION: clock beep */
        if (func != F_CLOCK) return R_BADFUNC;
        return R_ACK;
    default:
        return R_BADCMD;
    }
}

u32 vmu_maple(u32 cmd, const u32 *in, u32 nin, u32 *out, u32 *nout, u32 rtc) {
    u32 r = vmu_cmd(cmd, in, nin, out, nout, rtc);
    if (g_vmu_log) {
        static u32 devreqs;
        u32 func = nin ? in[0] : 0, loc = nin > 1 ? in[1] : 0;
        if ((cmd != 1 && cmd != 2) || devreqs++ < 8)
            dc_log("vmu: %s func %08X loc %08X (block %u phase %u) words %u -> %02X len %u\n", cmd_name(cmd), func, loc,
                   ((loc >> 16) & 0xFF) << 8 | (loc >> 24), (loc >> 8) & 0xFF, nin, r, *nout);
    }
    return r;
}

/* ---- session logs ----------------------------------------------------------------- */

int vmu_log_line(char *out, u32 size, int from_file) {
    if (!g_plugged) return snprintf(out, size, "vmu: a1 none\n");
    return snprintf(out, size, "vmu: a1 %s hash %08lX\n", from_file ? "file" : "fresh", (unsigned long)vmu_hash());
}

int vmu_parse_log_line(const char *line, int *kind, u32 *hash) {
    char k[16];
    unsigned long h = 0;
    if (sscanf(line, "vmu: a1 %15s hash %lx", k, &h) == 2) {
        if (!strcmp(k, "fresh")) *kind = VMU_LOG_FRESH;
        else if (!strcmp(k, "file")) *kind = VMU_LOG_FILE;
        else return 0;
        *hash = (u32)h;
        return 1;
    }
    if (sscanf(line, "vmu: a1 %15s", k) == 1 && !strcmp(k, "none")) { *kind = VMU_LOG_NONE; *hash = 0; return 1; }
    return 0;
}

/* The console's settings in the system flash, as a Dreamcast that has been set up holds them.
 *
 * Partition 2 (0x1C000, 16 KiB) is a row of 64-byte blocks: block 0 the header ("KATANA_FLASH____", the partition
 * number, 0), then the data blocks, each a 16-bit block id, 60 bytes and a CRC-16 (CCITT, start 0xFFFF, inverted, over
 * the first 62 bytes, little-endian), and at the end a bitmap of the data blocks in which a 0 bit marks a block written
 * (most significant bit first). The system settings are the block with id 5: the time of the last change (u32 at 2),
 * the language (byte 7, 1 = English), the sound (byte 8, 0 = stereo, 1 = mono), no auto-start (byte 9).
 *
 * The console's boot ROM writes that block; a game only changes it. The game's library formats a partition without a
 * header by itself, but it has no block 5 to put in, and whoever asks for the sound then asks again and again: up to
 * 500,000 times with nothing moving, which a player takes for a crash (the game's Options, "Sound Output").
 * So the block is there whenever the partition is formatted: from the start in the preparation from the disc
 * (dc_boot_cold), and, for a start from the snapshot, from the moment the game formats the partition (hle.c, flash
 * DELETE). Until then the flash stays empty, so that recordings made before replay unchanged, unless Sound Output was
 * opened in them.
 *
 * The flash itself is not kept when the app closes; the sound is: the app writes the player's choice among its settings
 * and gives it back at the next start (dc_hw.h dc_set_sound_output), and the block is then made with it. */
#pragma once
#include "core/types.h"
#include <string.h>

#define FLASH_SYS_OFF  0x1C000u
#define FLASH_SYS_SIZE 0x04000u
#define FLASH_SYS_MAGIC "KATANA_FLASH____"

static inline u16 flash_settings_crc(const u8 *p, u32 n) {
    u32 c = 0xFFFFu;
    for (u32 i = 0; i < n; i++) {
        c ^= (u32)p[i] << 8;
        for (int k = 0; k < 8; k++) c = (c & 0x8000u) ? ((c << 1) ^ 0x1021u) & 0xFFFFu : (c << 1) & 0xFFFFu;
    }
    return (u16)~c;
}

static inline int flash_settings_formatted(const u8 *flash) {
    return memcmp(flash + FLASH_SYS_OFF, FLASH_SYS_MAGIC, 16) == 0;
}

/* The partition formatted, with the settings block (English, and the sound: 0 stereo, 1 mono) as its only one. */
static inline void flash_settings_format(u8 *flash, int mono) {
    u8 *part = flash + FLASH_SYS_OFF, *b = part + 64; /* the first data block */
    memset(part, 0xFF, FLASH_SYS_SIZE);
    memcpy(part, FLASH_SYS_MAGIC, 16);
    part[16] = 2;
    part[17] = 0;
    b[0] = 5;
    b[1] = 0;
    memset(b + 2, 0, 8);
    b[7] = 1; /* English */
    b[8] = mono ? 1 : 0;
    u16 crc = flash_settings_crc(b, 62);
    b[62] = (u8)crc;
    b[63] = (u8)(crc >> 8);
    part[0x3FC0] = 0x7F;
}

/* The sound the partition holds, as a program reads it: the last written copy of the block with a good CRC. 0 stereo, 1
 * mono, -1 none (not formatted, or in the middle of a change). */
static inline int flash_settings_sound(const u8 *flash) {
    const u8 *part = flash + FLASH_SYS_OFF, *map = part + 0x3FC0;
    if (!flash_settings_formatted(flash)) return -1;
    for (int i = 253; i >= 0; i--) {
        const u8 *b = part + 64 * (i + 1);
        if ((map[i >> 3] & (0x80u >> (i & 7))) || b[0] != 5 || b[1] != 0) continue;
        const u16 crc = flash_settings_crc(b, 62);
        if (b[62] == (u8)crc && b[63] == (u8)(crc >> 8)) return b[8] <= 1 ? b[8] : -1;
    }
    return -1;
}

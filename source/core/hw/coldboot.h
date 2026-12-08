/* The preparation from the disc: the 16 MiB start-up RAM image (postpal-main-ram.bin) made by running the game's
 * own start-up code, from the boot ROM's hand-over through IP.BIN, the memory-card check and the TV Setting screen
 * (50 Hz, START), up to the main loop's first pass in game mode 1, where the image is taken (coldboot.c).
 *
 * It runs on the exact engine's interpreter (no generated code, no idle skip, no fast runtime), so every host
 * makes the same bytes; the image's FNV must equal GAMEID_COLD_FNV (gameid_tab.h) before anyone uses it. Users:
 * the PC tool (platform/host/coldboot.c, SA_COLDBOOT) and the 3DS apps' first start when the SD card holds no
 * image (platform/3ds/main.c). After cold_finish, dc_boot starts the machine afresh, from a file or (dc_boot_ram)
 * from the image left in main RAM. */
#pragma once
#include "core/types.h"

typedef struct ColdOpts {
    u32 cable;          /* the cable type the console reports: 3 composite (the TV screen needs one that is not VGA) */
    u32 pc;             /* where the CPU starts: 0xAC008300, IP.BIN's bootstrap, as the boot ROM */
    u32 gd_lines;       /* a GD-ROM command completes this many scanlines after it was sent (64) */
    u32 rtc;            /* the clock's start, seconds since 1950 (2000-01-01 00:00:01) */
    u32 delay_card;     /* fields from the memory-card notice to its first START (1) */
    u32 delay_tv;       /* fields from the TV Setting screen to its first START (37) */
    u32 press_held;     /* START held this many fields of every press_period (1 of 2) */
    u32 press_period;
    u32 max_fields;     /* give up after this many fields (600) */
    u64 stop_at;        /* the instruction count of the snapshot point (GAMEID_COLD_CYCLES); 0: never stop (the PC
                         * tool's search mode, which finds it by the PC) */
    int card;           /* 1: plug the empty card made in memory (cold_card); 0: the caller plugs one or none */
} ColdOpts;

typedef struct ColdResult {
    int stopped;        /* 1: the instruction count was reached */
    int ended;          /* 1: the caller's ColdFieldFn ended it early (the app is being closed) */
    int checked;        /* 1: the disc's IP.BIN and boot file passed their checks and the start-up code ran */
    int no_memory;      /* 1: no memory for the memory card made in memory (g_cold_oom covers the other
                         * allocations of the preparation) */
    u32 fields;         /* fields run (the last one unfinished when stopped) */
    u32 pc;             /* the CPU's PC there (COLD_STOP_PC when all is well) */
    char boot_name[32]; /* the boot file IP.BIN names */
    u32 boot_size;
} ColdResult;

#define COLD_STOP_PC 0x8C053CA2u /* where the snapshot is taken: the state of boot_apply_postpal_state (hle.c) */

void cold_opts_default(ColdOpts *o);
/* Called after every field with the fields run so far; returning 0 ends the preparation early. */
typedef int (*ColdFieldFn)(u32 fields, void *ctx);
/* Runs the preparation; main RAM then holds the image. 1: stopped at the PC expected, 0: not (r says how far;
 * dc_log says why). Always follow it with cold_finish. */
int cold_prepare(const char *gdi_path, const ColdOpts *o, ColdFieldFn each, void *ctx, ColdResult *r);
/* FNV-1a over main RAM's 32-bit words (as gameid_tab.h's hashes). */
u32 cold_ram_fnv(void);
/* Everything the preparation changed beyond what dc_boot sets again, back to the state of a fresh start. */
void cold_finish(void);

/* 1 only when <content_dir>/postpal-main-ram.bin certainly does not exist (stat says ENOENT): a file that is there
 * but cannot be read is not absent, and the route below is never taken for it. */
int cold_image_absent(const char *content_dir);

/* The start's route when the content folder holds no image (cold_image_absent: the 3DS apps' first start, and the
 * PC runner with SA_PREPARE=1): the preparation, the check of its FNV against GAMEID_COLD_FNV, and the image
 * written to <content_dir>/postpal-main-ram.bin (through a .tmp file, read back and renamed when its FNV is
 * the expected one, never over a file that is there by then). It always ends with cold_finish. */
enum {
    COLD_FAILED = 0,     /* refused before it ran: the disc's IP.BIN or boot file (the last dc_log line says why);
                          * nothing written */
    COLD_WRITTEN = 1,    /* written: start with dc_boot as from a file that was there */
    COLD_IN_MEMORY = 2,  /* prepared and checked but not written (the card is full or read-only, returned other
                          * bytes when read back, or a file is there by then): dc_boot_ram */
    COLD_MISMATCH = 3,   /* the disc's IP.BIN and boot file passed, but the run did not reach its stop or the image
                          * is not the expected one (dc_log says which, with each MiB's hash); nothing written */
    COLD_ENDED = 4,      /* ended early by the ColdFieldFn or the saving hook (the app is being closed): nothing
                          * written */
    COLD_NO_MEMORY = 5,  /* an allocation of the preparation failed (g_cold_oom, or the memory card made in memory):
                          * nothing written */
};
int cold_make_file(const char *content_dir, const char *gdi_path, ColdFieldFn each, void *ctx, u32 *fnv_out);
/* Optional (the 3DS app): called by cold_make_file with 0 once before the image is saved (show a line), then with 1
 * between pieces of the write and the read-back; returning 0 there ends the saving (the app is being closed:
 * COLD_ENDED, the .tmp removed). */
typedef int (*ColdSavingFn)(int step);
extern ColdSavingFn g_cold_saving;

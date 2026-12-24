/* The preparation from the disc (coldboot.h): the start-up RAM image made by running the game's own start-up code.
 *
 * dc_boot_cold (dc_hw.c) builds main RAM as the boot ROM leaves it and hands the CPU to IP.BIN's bootstrap; the
 * machine then runs field by field on the exact engine's interpreter, with what the start-up code needs and the
 * snapshot start never uses: a formatted flash system partition, a composite cable, the operand cache as RAM,
 * the Maple list's NOP entries read as one word, the GD-ROM answers of IP.BIN's bootstrap, a disc time, and an
 * empty memory card made in memory. Each is a switch that only dc_boot_cold and cold_card turn on, and
 * cold_finish turns all of them off again. START is pressed on the memory-card notice (game mode 0xD, shown when
 * no card is ready) and on the TV Setting screen (mode 0x17: 50 Hz is preselected, as in the installer's
 * snapshot). The run stops at an instruction count (GAMEID_COLD_CYCLES), at the main loop's first pass in game
 * mode 1, where the snapshot the app has always started from was taken. */
#include "core/hw/coldboot.h"
#include "core/hw/dc_hw.h"
#include "core/hw/hle.h"
#include "core/hw/mem.h"
#include "core/hw/vmu.h"
#include "core/sh4.h"
#include "core/sound/aica.h"
#include "core/recomp.h"
#include "core/idle_skip.h"
#include "core/fast/fast.h"
#include "core/hw/gameid_tab.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define GAME_MODE 0x8C7608B0u /* sa_vars.h: 0xD the memory-card notice, 0x17 the TV Setting screen, 1 after it */

void cold_opts_default(ColdOpts *o) {
    memset(o, 0, sizeof *o);
    o->cable = 3;
    o->pc = 0xAC008300u;
    o->gd_lines = 64;
    o->rtc = 1577836801u;
    o->delay_card = 1;
    o->delay_tv = 37;
    o->press_held = 1;
    o->press_period = 2;
    o->max_fields = 600;
    o->card = 1;
}

/* The card the installer's snapshot read at start-up, made in memory (never read from or written to a file): an
 * empty card as vmu_format makes it, but with the system block the snapshot holds (its copy of the card's block
 * 255 at 0x8C6B0534): formatted on 2000-01-01 00:00:00 (BCD, weekday 5), and zero in the media-info words that
 * vmu_format fills at 0x40 (last block), 0x44 (system block), 0x52 and 0x56. GET_MEMORY_INFO still answers
 * vmu_format's media info (g_vmu_minfo): with the zeros the game finds the card unusable, and the snapshot's
 * parsed media info (0x8C6B2369) is that of the standard answer. It answers DEVICE_REQUEST as a storage unit
 * without the LCD and the clock (g_vmu_storage_only): with the LCD the game draws the card's screen, which the
 * installer's run did not. */
static u8 g_card_minfo[24];
static int cold_card(void) {
    u8 *img = (u8 *)malloc(VMU_SIZE); /* vmu_set_image copies it: no 128 KB kept in the 3DS image's memory */
    if (!img) return 0;
    vmu_format(img);
    u8 *root = img + 255 * VMU_BLOCK;
    memcpy(g_card_minfo, root + 0x40, sizeof g_card_minfo);
    static const u8 date[8] = {0x20, 0x00, 0x01, 0x01, 0x00, 0x00, 0x00, 0x05};
    memcpy(root + 0x30, date, 8);
    root[0x40] = root[0x41] = 0;
    root[0x44] = root[0x45] = 0;
    root[0x52] = root[0x53] = 0;
    root[0x56] = root[0x57] = 0;
    g_vmu_minfo = g_card_minfo;
    g_vmu_storage_only = 1;
    vmu_set_image(img);
    free(img);
    vmu_plug(1);
    return 1;
}

static int g_saved_recomp, g_saved_is;
static Sh4 g_saved_cpu;
static int g_prepared;

u32 cold_ram_fnv(void) {
    u32 h = 2166136261u;
    for (u32 i = 0; i < RAM_SIZE; i += 4) {
        u32 w;
        memcpy(&w, g_ram + i, 4);
        h = (h ^ w) * 16777619u;
    }
    return h;
}

int cold_prepare(const char *gdi_path, const ColdOpts *o, ColdFieldFn each, void *ctx, ColdResult *r) {
    memset(r, 0, sizeof *r);
    g_saved_recomp = g_recomp_enabled;
    g_saved_is = g_is_enabled;
    g_saved_cpu = g_cpu; /* a fresh start's CPU, engine fields included (cycles, code_gen ...) */
    g_prepared = 1;
    g_cold_oom = 0;
    if (!dc_boot_cold(gdi_path, o->cable, o->pc, r->boot_name, sizeof r->boot_name, &r->boot_size)) return 0;
    /* the boot file must be PAL v1.003's (gameid_tab.h): another one, or one the disc image does not hold whole (a
     * damaged or short track), is refused before anything runs */
    u32 h = 2166136261u;
    for (u32 i = 0; i + 4 <= r->boot_size; i += 4) {
        u32 w;
        memcpy(&w, g_ram + 0x10000 + i, 4);
        h = (h ^ w) * 16777619u;
    }
    if (r->boot_size != GAMEID_1ST_SIZE || h != GAMEID_1ST_FNV) {
        dc_log("prepare: %s is not the European release's (size %u, fnv %08X; expected %u, %08X)\n", r->boot_name,
               (unsigned)r->boot_size, (unsigned)h, (unsigned)GAMEID_1ST_SIZE, (unsigned)GAMEID_1ST_FNV);
        return 0;
    }
    r->checked = 1;
    aica_set_rtc_base(o->rtc);
    hle_cold_gd_time(o->gd_lines);
    g_recomp_enabled = 0; /* the interpreter: the same instructions on every host */
    g_is_enabled = 0;
    if (o->card && !cold_card()) {
        dc_log("prepare: out of memory for the memory card\n");
        r->no_memory = 1;
        return 0;
    }
    DcInput in;
    memset(&in, 0, sizeof in);
    u32 mode_seen = ~0u, mode_from = 0, delay = 0;
    for (u32 f = 0; f < o->max_fields; f++) {
        u32 mode;
        memcpy(&mode, g_ram + (GAME_MODE & (RAM_SIZE - 1)), 4);
        if (mode != mode_seen) {
            mode_seen = mode;
            mode_from = f;
            delay = mode == 0x17 ? o->delay_tv : o->delay_card;
        }
        in.buttons = (mode == 0x0D || mode == 0x17) && f >= mode_from + delay &&
                     (f - mode_from - delay) % (o->press_period ? o->press_period : 2) < o->press_held ? 8 : 0;
        dc_set_input(&in);
        int stopped = o->stop_at ? dc_cold_run_field(o->stop_at) : (dc_run_frame(), 0);
        r->fields = f + 1;
        r->pc = g_cpu.pc;
        if (stopped) {
            r->stopped = 1;
            if (g_cpu.pc != COLD_STOP_PC) {
                dc_log("prepare: stopped at pc %08X after %u fields, not at %08X\n", g_cpu.pc, f + 1, COLD_STOP_PC);
                return 0;
            }
            return 1;
        }
        if (each && !each(f + 1, ctx)) {
            r->ended = 1;
            return 0;
        }
    }
    dc_log("prepare: no stop in %u fields (pc %08X)\n", o->max_fields, g_cpu.pc);
    return 0;
}

void cold_finish(void) {
    if (!g_prepared) return;
    g_prepared = 0;
    dc_cold_end();
    hle_cold_reset();
    g_vmu_minfo = NULL;
    g_vmu_storage_only = 0;
    vmu_reset(); /* unplugged, no image, its counters at 0: as a fresh process has the module */
    DcInput in;
    memset(&in, 0, sizeof in);
    dc_set_input(&in);
    g_recomp_enabled = g_saved_recomp;
    g_is_enabled = g_saved_is;
    g_cpu = g_saved_cpu;
    g_sr_unmasked = 0; /* sh4.c: set by the preparation's SR writes; a fresh start's first check finds it 0 */
    /* counters only the logs read, as a fresh start has them (the preparation's block checks and sound DMA) */
    memset(&g_recomp_stats, 0, sizeof g_recomp_stats);
    g_aica_bulk_n = g_aica_bulk_fall = 0;
    g_aica_bulk_bytes = 0;
    g_aica_ring_drops = 0; /* nobody drains the sound ring before the sound starts */
}

int cold_image_absent(const char *content_dir) {
    char path[512];
    struct stat st;
    snprintf(path, sizeof path, "%s/postpal-main-ram.bin", content_dir);
    errno = 0;
    return stat(path, &st) != 0 && errno == ENOENT;
}

static const u32 g_cold_mib[16] = GAMEID_COLD_MIB;

ColdSavingFn g_cold_saving;

/* The FNV of a 16 MiB file as cold_ram_fnv hashes RAM (32-bit words), read unbuffered in 64 KiB pieces (through
 * stdio's buffer the 3DS makes thousands of small card reads); 0 when it cannot be read whole, -1 when the saving hook
 * says the app is being closed. */
static int cold_file_fnv(const char *path, u32 *out) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    setvbuf(f, NULL, _IONBF, 0);
    u8 *buf = (u8 *)malloc(1u << 16);
    u32 h = 2166136261u, total = 0;
    int ok = buf != NULL;
    while (ok) {
        if (g_cold_saving && (total & ((1u << 20) - 1)) == 0 && !g_cold_saving(1)) { ok = -1; break; }
        size_t n = fread(buf, 1, 1u << 16, f);
        if (!n) break;
        if (n & 3u) { ok = 0; break; }
        for (size_t i = 0; i < n; i += 4) {
            u32 w;
            memcpy(&w, buf + i, 4);
            h = (h ^ w) * 16777619u;
        }
        total += (u32)n;
    }
    if (ok == 1 && ferror(f)) ok = 0;
    fclose(f);
    free(buf);
    if (ok == -1) return -1;
    if (!ok || total != RAM_SIZE) return 0;
    *out = h;
    return 1;
}

int cold_make_file(const char *content_dir, const char *gdi_path, ColdFieldFn each, void *ctx, u32 *fnv_out) {
    ColdOpts o;
    ColdResult r;
    cold_opts_default(&o);
    o.stop_at = GAMEID_COLD_CYCLES;
    int ok = cold_prepare(gdi_path, &o, each, ctx, &r);
    u32 fnv = ok ? cold_ram_fnv() : 0;
    if (fnv_out) *fnv_out = fnv;
    cold_finish();
    if (!ok && r.ended) {
        dc_log("prepare: ended early after %u fields (the app was closed); the next start prepares again\n", r.fields);
        return COLD_ENDED;
    }
    if (!ok && (r.no_memory || g_cold_oom)) return COLD_NO_MEMORY;
    if (!ok && !r.checked) return COLD_FAILED; /* the disc layer's or the boot file's reason is the last line logged */
    if (!ok) {
        dc_log("prepare: the disc's boot files passed, but the start-up did not reach its stop (%u fields, pc %08X)\n",
               r.fields, r.pc);
        return COLD_MISMATCH;
    }
    if (fnv != GAMEID_COLD_FNV) {
        /* the disc and its boot file passed their checks, so the difference is this machine's: each MiB's hash next
         * to the expected one says where (the image is not kept) */
        dc_log("prepare: the prepared image is not the expected one: fnv %08X, expected %08X\n", fnv, GAMEID_COLD_FNV);
        for (u32 m = 0; m < 16; m++) {
            u32 h = 2166136261u;
            for (u32 i = m << 20; i < (m + 1) << 20; i += 4) {
                u32 w;
                memcpy(&w, g_ram + i, 4);
                h = (h ^ w) * 16777619u;
            }
            dc_log("prepare: MiB %2u fnv %08X expected %08X%s\n", (unsigned)m, (unsigned)h, (unsigned)g_cold_mib[m],
                   h == g_cold_mib[m] ? "" : " DIFFERS");
        }
        return COLD_MISMATCH;
    }
    dc_log("prepare: image ready in %u fields, fnv %08X (expected %08X)\n", r.fields, fnv, GAMEID_COLD_FNV);
    char path[512], tmp[520];
    snprintf(path, sizeof path, "%s/postpal-main-ram.bin", content_dir);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    if (g_cold_saving) g_cold_saving(0); /* "saving": the write and the read-back take a while on a card */
    FILE *f = fopen(tmp, "wb");
    int wrote = 0, closed = 0;
    if (f) {
        setvbuf(f, NULL, _IONBF, 0);
        size_t put = 0;
        while (put < RAM_SIZE) {
            if (g_cold_saving && !g_cold_saving(1)) { closed = 1; break; }
            size_t n = fwrite(g_ram + put, 1, RAM_SIZE - put < (1u << 20) ? RAM_SIZE - put : (1u << 20), f);
            if (!n) break;
            put += n;
        }
        wrote = fclose(f) == 0 && put == RAM_SIZE;
        /* read back before it gets its name: the card must return the bytes written */
        if (wrote) {
            u32 back = 0;
            int rb = cold_file_fnv(tmp, &back);
            if (rb < 0) {
                closed = 1;
                wrote = 0;
            } else if (!rb) {
                dc_log("prepare: could not read %s back\n", tmp);
                wrote = 0;
            } else if (back != GAMEID_COLD_FNV) {
                dc_log("prepare: the SD card returned other bytes than were written (fnv %08X, written %08X)\n",
                       (unsigned)back, (unsigned)GAMEID_COLD_FNV);
                wrote = 0;
            }
        }
        /* never over a file that is there now (one that appeared meanwhile, or one that could not be read): the start
         * then goes on from memory */
        if (wrote) wrote = cold_image_absent(content_dir) && rename(tmp, path) == 0;
        if (!wrote) remove(tmp); /* the .tmp is ours */
    }
    if (closed) {
        dc_log("prepare: ended while saving (the app was closed); nothing written, the next start prepares again\n");
        return COLD_ENDED;
    }
    if (!wrote) {
        dc_log("prepare: could not write %s: the game starts from memory and prepares again next time\n", path);
        return COLD_IN_MEMORY;
    }
    dc_log("prepare: wrote %s\n", path);
    return COLD_WRITTEN;
}

/* The step hash (stephash.h, docs/design/step-hash.md): host only, logging only. */
#include "core/fast/stephash.h"

#ifdef __3DS__
typedef int stephash_unused_on_3ds; /* the 3DS build has no step hash: an empty unit */
#else

#include "core/hw/dc_hw.h"
#include "core/hw/mem.h"
#include "core/sh4.h"
#include "core/idle_skip.h"     /* g_sh4_slice */
#include "core/natives/ninja_native.h"  /* recomp_code_ok */
#include "core/natives/native_common.h" /* sh4_step1 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- the mask ---------------------------------------------------------------------------------
 *
 * Main RAM (16 MiB at 0x8C000000) cut into regions, in address order, covering all of it.
 * MASK_IN: game state, hashed into MASKED (an engine that agrees reproduces it byte for byte at every
 * step). MASK_OUT: left out of MASKED (still hashed and logged on its own, so a difference there
 * shows). MASK_STACK: the main stack, of which only the live part [r15, top) is game state; the dead
 * part below r15 (interrupt frames, finished calls) is not hashed at all.
 * Why each region is where it is: docs/design/step-hash.md "The mask" (the writer census and the
 * per-page change counts over play3b, attract1 and movie1). */
enum { MASK_OUT = 0, MASK_IN = 1, MASK_STACK = 2, MASK_HEAP = 3 };
static const StepRegion k_regions[] = {
    {"bios",        0x8C000000u, 0x8C00A000u, MASK_OUT,   "BIOS work RAM, syscall vectors, IP.BIN: constant, not the game's"},
    {"stack",       0x8C00A000u, 0x8C00F400u, MASK_STACK, "main stack: the live frames [r15, 8C00F400) only"},
    {"vectors",     0x8C00F400u, 0x8C00F800u, MASK_IN,    "exception vectors (code)"},
    {"irq_work",    0x8C00F800u, 0x8C00FC00u, MASK_OUT,   "written only by the interrupt entry code (saved state)"},
    {"sys_rest",    0x8C00FC00u, 0x8C010000u, MASK_IN,    "constant"},
    {"code",        0x8C010000u, 0x8C038C00u, MASK_IN,    "1ST_READ code, with game data words at 8C02D400-8C02DC00"},
    {"nm_data",     0x8C038C00u, 0x8C039000u, MASK_OUT,   "Ninja model module's work data (draw scratch)"},
    {"code_b",      0x8C039000u, 0x8C03D400u, MASK_IN,    "1ST_READ code and data"},
    {"nm_tables",   0x8C03D400u, 0x8C03EC00u, MASK_OUT,   "Ninja model module's offset-colour tables (draw scratch)"},
    {"code_c",      0x8C03EC00u, 0x8C1121D4u, MASK_IN,    "1ST_READ code"},
    {"data_0",      0x8C1121D4u, 0x8C200000u, MASK_IN,    "1ST_READ data: game globals (event 8C19C030, exit request 8C19DD64, control 8C19E2E8, demo 8C1BFD60), motion/matrix results in game structures"},
    {"data_1",      0x8C200000u, 0x8C300000u, MASK_IN,    "1ST_READ data: tables, models"},
    {"data_2",      0x8C300000u, 0x8C400000u, MASK_IN,    "1ST_READ data: tables, models"},
    {"data_3",      0x8C400000u, 0x8C500000u, MASK_IN,    "1ST_READ data: tables, models"},
    {"data_4",      0x8C500000u, 0x8C5FAEA0u, MASK_IN,    "1ST_READ data: tables, models"},
    {"libcode",     0x8C5FAEA0u, 0x8C5FB400u, MASK_IN,    "library code"},
    {"ctx_save",    0x8C5FB400u, 0x8C5FBA48u, MASK_OUT,   "saved CPU contexts (SR, PR, registers) of the library's threads and waits"},
    {"rand",        0x8C5FBA48u, 0x8C5FBA4Cu, MASK_IN,    "the SHC runtime's rand() state (rand 0x8C10D274, srand 0x8C10D2DC): game state (N1a)"},
    {"ctx_save_b",  0x8C5FBA4Cu, 0x8C5FC000u, MASK_OUT,   "saved CPU contexts (SR, PR, registers) of the library's threads and waits"},
    {"libcode_a",   0x8C5FC000u, 0x8C65E800u, MASK_IN,    "library code"},
    {"adx_irq",     0x8C65E800u, 0x8C65EC00u, MASK_OUT,   "sound library data written by the interrupt handler"},
    {"libcode_b",   0x8C65EC00u, 0x8C673000u, MASK_IN,    "library code and constant data"},
    {"lib_globals", 0x8C673000u, 0x8C674000u, MASK_OUT,   "Ninja and Kamui globals (draw state)"},
    {"libdata",     0x8C674000u, 0x8C67BC00u, MASK_IN,    "library constant data"},
    {"lib_bss_a",   0x8C67BC00u, 0x8C6B6400u, MASK_OUT,   "Kamui/ADX data, disc buffers, gdFs state, handles and the SONICAD table, sound and memcpy'd library work"},
    {"bss",         0x8C6B6400u, 0x8C740000u, MASK_IN,    "game BSS"},
    {"bss_c2",      0x8C740000u, 0x8C749060u, MASK_IN,    "game BSS"},
    {"flat_lists",  0x8C749060u, 0x8C749068u, MASK_OUT,   "two places in the picture's list that the game's routines for flat pieces keep (0x8C042000-0x8C042CFF): draw state"},
    {"bss_lvl",     0x8C749068u, 0x8C754C00u, MASK_IN,    "game BSS: level and act 8C7492FA, level state 8C7492F4, lives 8C752B20, step total 8C752B28, video flag 8C754B44"},
    {"vsync_state", 0x8C754C00u, 0x8C754E00u, MASK_IN,    "frame-rate state 8C754DFC-8C754E0C (the vsync callback counts C down), written in handlers too"},
    {"frame_c",     0x8C754E00u, 0x8C754E04u, MASK_IN,    "SetFrameRate's countdown C (the vsync callback 0x8C051810 counts it down, the frame wait sets it to P): N1a"},
    {"vsync_st_b",  0x8C754E04u, 0x8C755000u, MASK_IN,    "frame-rate state after C (N, the step index 8C754E08)"},
    {"bss_mode",    0x8C755000u, 0x8C760800u, MASK_IN,    "game BSS: game mode 8C7608B0"},
    {"lib_bss_b",   0x8C760800u, 0x8C782800u, MASK_OUT,   "Kamui and Ninja BSS (written by library code only)"},
    {"bss_b",       0x8C782800u, 0x8C789000u, MASK_IN,    "game BSS"},
    {"nj_work",     0x8C789000u, 0x8C78A800u, MASK_OUT,   "written by the Ninja library only, about every step (draw work)"},
    {"bss_c",       0x8C78A800u, 0x8C78C540u, MASK_IN,    "game BSS: restart point 8C78C4D0"},
    {"tmu_stamp",   0x8C78C540u, 0x8C78C548u, MASK_OUT,   "TMU1 counter samples of the lag check (0x8C06C0C2, 0x8C06C118): timer reads, not logic"},
    {"bss_p",       0x8C78C548u, 0x8C798658u, MASK_IN,    "game BSS: players 8C78C548, player work 8C78C5A8"},
    {"weld_mx",     0x8C798658u, 0x8C798698u, MASK_OUT,   "the vertex weld loop's copy of the first bone's matrix: scratch, not inverted with config hidden_draw"},
    {"bss_p_b",     0x8C798698u, 0x8C799000u, MASK_IN,    "game BSS"},
    {"bss_obj",     0x8C799000u, 0x8C79F000u, MASK_IN,    "game BSS: story flags 8C799860, object list 8C79A30C, SET entries 8C79A318"},
    {"lib_bss_c",   0x8C79F000u, 0x8C7A0800u, MASK_OUT,   "Ninja and Kamui BSS (library only)"},
    {"bss_d",       0x8C7A0800u, 0x8C7A641Cu, MASK_IN,    "game BSS: task lists 8C7A0C58-8C7A0C64, game globals"},
    {"snd_mgr",     0x8C7A641Cu, 0x8C7A7D1Cu, MASK_IN,    "the game's sound manager pass 0x8C109CB2 (main loop, per frame): toggle 8C7A6420, frame counter 8C7A6424, four slots of 0x63C bytes from 8C7A642C (N1a)"},
    {"periph",      0x8C7A7D1Cu, 0x8C7A8000u, MASK_IN,    "a counter at 8C7A7F30 that a periodic callback (0x8C10B9C0, registered at 0x8C64588C) updates"},
    {"bss_d2",      0x8C7A8000u, 0x8C7AC400u, MASK_IN,    "game BSS"},
    {"nj_vbuf",     0x8C7AC400u, 0x8C7B0C00u, MASK_OUT,   "Ninja vertex buffer 8C7AC820 (draw scratch)"},
    {"filebuf",     0x8C7B0C00u, 0x8C7EC800u, MASK_IN,    "file buffers written by disc reads"},
    {"draw_buf",    0x8C7EC800u, 0x8C7ED000u, MASK_OUT,   "hot buffer of the 2D/sprite draw path (game, Ninja and Kamui; rewritten every step)"},
    {"heap_pre",    0x8C7ED000u, 0x8C7EE820u, MASK_IN,    "game data before the heap"},
    {"heap",        0x8C7EE820u, 0x8C87E830u, MASK_HEAP,  "the game heap (malloc 0x8C0989C0, free 0x8C098A82): block headers and allocated blocks; free blocks' contents and the dead part of event-thread stacks are left out"},
    {"heap_post",   0x8C87E830u, 0x8C88F000u, MASK_IN,    "game data after the heap"},
    {"lib_bss_d",   0x8C88F000u, 0x8C8A3400u, MASK_OUT,   "Ninja globals, list pointers, IRQ chain, backup/VMS state, Kamui vsync and render state"},
    {"snd_bss",     0x8C8A3400u, 0x8C8EC000u, MASK_OUT,   "CRI ADX and sound library work"},
    {"bss_e",       0x8C8EC000u, 0x8C8FFC00u, MASK_IN,    "(constant in every run)"},
    {"gbr_area",    0x8C8FFC00u, 0x8C900000u, MASK_OUT,   "Ninja model module's GBR area (draw scratch)"},
    {"ovl_0",       0x8C900000u, 0x8C980000u, MASK_IN,    "overlay slot 0C900000 (stages, bosses, fields, menus)"},
    {"ovl_1",       0x8C980000u, 0x8CA00000u, MASK_IN,    "overlay data and the game heap (also the movie decoder's buffers during movies)"},
    {"ovl_2",       0x8CA00000u, 0x8CB00000u, MASK_IN,    "the game heap (also the movie decoder's buffers during movies)"},
    {"ovl_3",       0x8CB00000u, 0x8CB80000u, MASK_IN,    "overlay slot 0CB00000 (TIKAL_PROG) and heap"},
    {"ovl_4",       0x8CB80000u, 0x8CC00000u, MASK_IN,    "overlay slot 0CB80000 (events, Chao)"},
    {"ovl_5",       0x8CC00000u, 0x8CCA8000u, MASK_IN,    "the game heap"},
    {"adx_stream",  0x8CCA8000u, 0x8CCE4000u, MASK_OUT,   "ADX stream buffers"},
    {"heap_hi",     0x8CCE4000u, 0x8CE00000u, MASK_IN,    "game heap and decompression buffers"},
    {"heap_hi2",    0x8CE00000u, 0x8CEB0000u, MASK_IN,    "game heap and decompression buffers"},
    {"movie",       0x8CEB0000u, 0x8CF00000u, MASK_OUT,   "MOVIE.BIN and its work areas while a movie plays (left over afterwards)"},
    {"kamui_lists", 0x8CF00000u, 0x8D000000u, MASK_OUT,   "Kamui list and vertex buffers (draw scratch)"},
};
#define NREG ((int)(sizeof k_regions / sizeof k_regions[0]))

const StepRegion *stephash_regions(int *n) { *n = NREG; return k_regions; }

/* ---- hashing ----------------------------------------------------------------------------------
 * Per region: four FNV-1a-64 lanes over its 8-byte words (word k into lane k mod 4; a last 4 bytes
 * into lane 0), folded to 32 bits by FNV-1a 32 over the lanes' eight halves. MASKED is FNV-1a 32
 * over the in-mask regions' values in table order; CPU is FNV-1a 32 over r8-r15, pr and the wait's
 * pc. */
#define F64_OFF 0xCBF29CE484222325ull
#define F64_PRIME 0x100000001B3ull
#define F32_OFF 2166136261u
#define F32_PRIME 16777619u

static u32 hash_bytes(const u8 *p, u32 n) {
    u64 l0 = F64_OFF, l1 = F64_OFF ^ 1, l2 = F64_OFF ^ 2, l3 = F64_OFF ^ 3;
    u32 i = 0;
    for (; i + 32 <= n; i += 32) {
        u64 w0, w1, w2, w3;
        memcpy(&w0, p + i, 8); memcpy(&w1, p + i + 8, 8); memcpy(&w2, p + i + 16, 8); memcpy(&w3, p + i + 24, 8);
        l0 = (l0 ^ w0) * F64_PRIME; l1 = (l1 ^ w1) * F64_PRIME; l2 = (l2 ^ w2) * F64_PRIME; l3 = (l3 ^ w3) * F64_PRIME;
    }
    for (; i + 8 <= n; i += 8) { u64 w; memcpy(&w, p + i, 8); l0 = (l0 ^ w) * F64_PRIME; }
    if (i + 4 <= n) { u32 w; memcpy(&w, p + i, 4); l0 = (l0 ^ w) * F64_PRIME; }
    u32 lanes[8] = {(u32)l0, (u32)(l0 >> 32), (u32)l1, (u32)(l1 >> 32), (u32)l2, (u32)(l2 >> 32), (u32)l3, (u32)(l3 >> 32)};
    u32 h = F32_OFF;
    for (int k = 0; k < 8; k++) h = (h ^ lanes[k]) * F32_PRIME;
    return h;
}

static inline const u8 *ram_at(u32 a) { return g_ram + (a & (RAM_SIZE - 1)); }

/* The game heap (MASK_HEAP, from the untimed mode's study). The allocator (init 0x8C098950: 0x90000 bytes at 0x8C7EE820, free-list head
 * 0x8C79EF7C; malloc 0x8C0989C0, first fit, sizes (n + 31) & ~15; free 0x8C098A82) puts a 16-byte header
 * before every block: next free, previous free, next block, previous block. An allocated block has both
 * free links 0; the chain of blocks ends at a sentinel header whose next-block word is 0 (0x8C87E820).
 * Hashed: every header and every allocated block, except the dead part of an event thread's stack: the
 * thread runner (create 0x8C099B7C) allocates a thread's struct and stack as one block, the struct at its
 * start (36 bytes: +16 the saved stack pointer, +20 the stack top); below the saved stack pointer lie only
 * finished calls and interrupt frames (an interrupt taken while the thread ran pushes its frame there).
 * Free blocks keep whatever their last owner left (another engine leaves other leftovers); left out.
 * Any header that does not chain (corruption, another game version) ends the walk: the rest is hashed
 * as it is. */
static u8 *g_heap_buf;
static u32 hash_bytes(const u8 *p, u32 n);
static u32 hash_heap(u32 lo, u32 hi) {
    u32 n = hi - lo;
    if (!g_heap_buf && !(g_heap_buf = (u8 *)malloc(n))) return hash_bytes(ram_at(lo), n);
    memcpy(g_heap_buf, ram_at(lo), n);
    u32 b = lo;
    for (int guard = 0; guard < 200000 && b + 16 <= hi; guard++) {
        u32 h[4];
        memcpy(h, ram_at(b), 16);
        u32 nb = h[2], d = b + 16;
        if (nb == 0) break;                    /* the sentinel */
        if (nb < d || nb > hi - 16) break;     /* not a chain: hash the rest as it is */
        if (h[0] | h[1]) memset(g_heap_buf + (d - lo), 0, nb - d); /* free */
        else if (nb - d >= 36) {
            u32 sp, top;
            memcpy(&sp, ram_at(d + 16), 4);
            memcpy(&top, ram_at(d + 20), 4);
            if (top > d + 36 && top <= nb && sp >= d + 36 && sp <= top) memset(g_heap_buf + (d + 36 - lo), 0, sp - (d + 36));
        }
        b = nb;
    }
    return hash_bytes(g_heap_buf, n);
}

/* the controller state as one token: buttons, l, r (2 hex each), x, y (as u8) */
static void pad_fmt(char *b, const DcInput *in) {
    snprintf(b, 16, "%04X%02X%02X%02X%02X", in->buttons, in->ltrig, in->rtrig, (u8)in->joyx, (u8)in->joyy);
}
static int pad_parse(const char *t, DcInput *in) {
    unsigned b, l, r, x, y;
    if (sscanf(t, "%4x%2x%2x%2x%2x", &b, &l, &r, &x, &y) != 5) return 0;
    in->buttons = (u16)b; in->ltrig = (u8)l; in->rtrig = (u8)r; in->joyx = (s8)(u8)x; in->joyy = (s8)(u8)y;
    return 1;
}

/* ---- state ------------------------------------------------------------------------------------ */
int g_stephash_on;
static FILE *g_f;
static u64 g_n;                  /* E points so far */
static u64 g_last_pos = ~0ull;   /* instruction position of the last E point (dedupe) */
static u32 g_last_pc;
static u32 *g_dumps;             /* sorted E-point indices to dump RAM at */
static int g_ndumps, g_dump_i;
static char g_path[512];
/* the activity map: per 1 KiB page, the hash at the last E point and how often it changed */
#define ACT_PAGES (RAM_SIZE >> 10)
static u32 *g_act_hash, *g_act_count;
static char g_act_path[512];
static void (*g_prev_interp_hook)(u32 pc, int ctx);
/* step-locked input (stephash_steplock_open): the reference log's controller state and field per E point */
static DcInput *g_lock_pad;
static u32 *g_lock_field;
static u64 g_lock_n;
static DcInput g_lock_in;
static int g_lock_on, g_lock_mode = STEPLOCK_GAP, g_lock_off;
static s64 g_lock_d; /* the reference's E index = this run's + g_lock_d (stephash_steplock_shift) */
void (*g_stephash_ext)(u32 pc, u64 n);
void (*g_stephash_mask)(int on);

u64 stephash_points(void) { return g_n; }
void stephash_steplock_shift(s64 d) { g_lock_d = d; }
s64 stephash_steplock_offset(void) { return g_lock_d; }

static void interp_hook(u32 pc, int ctx) {
    if (UNLIKELY(pc == STEPHASH_FRAME_WAIT || pc == STEPHASH_STEP_WAIT)) stephash_at(pc);
    if (g_prev_interp_hook) g_prev_interp_hook(pc, ctx);
}

static int cmp_u32(const void *a, const void *b) {
    u32 x = *(const u32 *)a, y = *(const u32 *)b;
    return x < y ? -1 : x > y;
}

int stephash_open(const char *path, const char *dumps, const char *act) {
    g_f = fopen(path, "w");
    if (!g_f) return 0;
    snprintf(g_path, sizeof g_path, "%s", path);
    fprintf(g_f, "# stephash 2: E n field.line pc steps mode MASKED CPU pad regions... (docs/design/step-hash.md)\n");
    for (int i = 0; i < NREG; i++)
        fprintf(g_f, "# region %d %s %08X %08X %s %s\n", i, k_regions[i].name, k_regions[i].lo, k_regions[i].hi,
                k_regions[i].in_mask == MASK_IN ? "mask" : k_regions[i].in_mask == MASK_STACK ? "mask-live" :
                k_regions[i].in_mask == MASK_HEAP ? "mask-heap" : "out",
                k_regions[i].why);
    if (dumps && *dumps) {
        int cap = 1;
        for (const char *p = dumps; *p; p++) cap += *p == ',';
        g_dumps = (u32 *)calloc((size_t)cap, 4);
        for (const char *p = dumps; *p;) {
            g_dumps[g_ndumps++] = (u32)strtoul(p, NULL, 10);
            p = strchr(p, ',');
            if (!p) break;
            p++;
        }
        qsort(g_dumps, (size_t)g_ndumps, 4, cmp_u32);
    }
    if (act && *act) {
        g_act_hash = (u32 *)calloc(ACT_PAGES, 4);
        g_act_count = (u32 *)calloc(ACT_PAGES, 4);
        snprintf(g_act_path, sizeof g_act_path, "%s", act);
    }
    g_prev_interp_hook = g_interp_hook;
    g_interp_hook = interp_hook;
    g_stephash_on = 1;
    return 1;
}

int stephash_steplock_open(const char *ref) {
    FILE *f = fopen(ref, "r");
    if (!f) return 0;
    static char line[4096];
    u64 cap = 1024;
    g_lock_pad = (DcInput *)calloc((size_t)cap, sizeof *g_lock_pad);
    g_lock_field = (u32 *)calloc((size_t)cap, sizeof *g_lock_field);
    g_lock_n = 0;
    while (fgets(line, sizeof line, f)) {
        if (line[0] != 'E') continue;
        char tok[9][32];
        if (sscanf(line, "%31s %31s %31s %31s %31s %31s %31s %31s %31s", tok[0], tok[1], tok[2], tok[3], tok[4], tok[5],
                   tok[6], tok[7], tok[8]) != 9)
            continue;
        if (g_lock_n == cap) {
            cap *= 2;
            DcInput *np = (DcInput *)realloc(g_lock_pad, (size_t)cap * sizeof *g_lock_pad);
            if (np) g_lock_pad = np;
            u32 *nf = np ? (u32 *)realloc(g_lock_field, (size_t)cap * sizeof *g_lock_field) : NULL;
            if (nf) g_lock_field = nf;
            if (!np || !nf) { fprintf(stderr, "stephash: out of memory reading the lock log\n"); fclose(f); return 0; }
        }
        if (!pad_parse(tok[8], &g_lock_pad[g_lock_n])) { fclose(f); return 0; }
        g_lock_field[g_lock_n] = (u32)strtoul(tok[2], NULL, 10);
        g_lock_n++;
    }
    fclose(f);
    if (!g_lock_n) return 0;
    g_lock_on = 1;
    g_lock_mode = STEPLOCK_GAP; /* before the first E point: the per-field input */
    g_lock_off = 0;
    return 1;
}

int stephash_steplock_mode(int *field_offset, DcInput *in) {
    if (!g_lock_on) return STEPLOCK_OFF;
    *field_offset = g_lock_off;
    *in = g_lock_in;
    return g_lock_mode;
}

void stephash_close(void) {
    if (!g_stephash_on) return;
    g_stephash_on = 0;
    if (g_interp_hook == interp_hook) g_interp_hook = g_prev_interp_hook;
    if (g_f) {
        fprintf(g_f, "# end: %llu E points\n", (unsigned long long)g_n);
        fclose(g_f);
        g_f = NULL;
    }
    if (g_act_count) {
        FILE *a = fopen(g_act_path, "w");
        if (a) {
            fprintf(a, "# per 1 KiB page of main RAM: changes between consecutive E points (of %llu)\n",
                    (unsigned long long)g_n);
            for (u32 p = 0; p < ACT_PAGES; p++)
                if (g_act_count[p]) fprintf(a, "%08X %u\n", 0x8C000000u + (p << 10), g_act_count[p]);
            fclose(a);
        }
        free(g_act_hash); free(g_act_count);
        g_act_hash = g_act_count = NULL;
    }
    free(g_dumps);
    g_dumps = NULL;
    free(g_lock_pad);
    free(g_lock_field);
    g_lock_pad = NULL;
    g_lock_field = NULL;
    g_lock_on = 0;
}

void stephash_at(u32 pc) {
    if (!g_f) return;
    const Sh4 *c = &g_cpu;
    u64 pos = c->cycles + (u64)(s64)(g_sh4_slice - c->slice_left);
    if (pos == g_last_pos && pc == g_last_pc) return; /* the same arrival seen twice */
    g_last_pos = pos;
    g_last_pc = pc;
    u32 rh[NREG], masked = F32_OFF;
    if (g_stephash_mask) g_stephash_mask(1);
    for (int i = 0; i < NREG; i++) {
        u32 lo = k_regions[i].lo, hi = k_regions[i].hi;
        if (k_regions[i].in_mask == MASK_STACK) {
            u32 sp = c->r[15] & ~3u;
            if (sp > lo && sp < hi) lo = sp;
        }
        rh[i] = k_regions[i].in_mask == MASK_HEAP ? hash_heap(lo, hi) : hash_bytes(ram_at(lo), hi - lo);
        if (k_regions[i].in_mask != MASK_OUT) masked = (masked ^ rh[i]) * F32_PRIME;
    }
    if (g_stephash_mask) g_stephash_mask(0);
    u32 cw[10];
    memcpy(cw, c->r + 8, 8 * 4);
    cw[8] = c->pr;
    cw[9] = pc;
    u32 ch = F32_OFF;
    for (int k = 0; k < 10; k++) ch = (ch ^ cw[k]) * F32_PRIME;
    u32 steps, mode;
    memcpy(&steps, ram_at(0x8C752B28u), 4);
    memcpy(&mode, ram_at(0x8C7608B0u), 4);
    DcInput pad;
    dc_pad_polled(&pad);
    char pb[16];
    pad_fmt(pb, &pad);
    fprintf(g_f, "E %llu %u.%u %08X %u %X %08X %08X %s", (unsigned long long)g_n, (unsigned)dc_stats()->frames,
            (unsigned)dc_cur_line(), pc, steps, mode, masked, ch, pb);
    for (int i = 0; i < NREG; i++) fprintf(g_f, " %08X", rh[i]);
    fputc('\n', g_f);
    if (g_act_count) {
        for (u32 p = 0; p < ACT_PAGES; p++) {
            u32 h = hash_bytes(g_ram + (p << 10), 1024);
            if (g_n && h != g_act_hash[p]) g_act_count[p]++;
            g_act_hash[p] = h;
        }
    }
    while (g_dump_i < g_ndumps && g_dumps[g_dump_i] < g_n) g_dump_i++;
    if (g_dump_i < g_ndumps && g_dumps[g_dump_i] == g_n) {
        char p[600];
        snprintf(p, sizeof p, "%s.ram_%llu.bin", g_path, (unsigned long long)g_n);
        FILE *d = fopen(p, "wb");
        if (d) { fwrite(g_ram, 1, RAM_SIZE, d); fclose(d); }
        g_dump_i++;
    }
    /* the fast engine's gameplay check's extensions (host stepx.c: its log, poll lock, anchors, shots), before the
     * lock below so that an anchor it sets applies from this E point on */
    if (g_stephash_ext) g_stephash_ext(pc, g_n);
    /* step-locked input: from here to the next E point the game polls what the reference had polled
     * last before its next E point; across a gap in the reference (no E point for more than 4 fields:
     * a movie, a load) the per-field input instead, shifted by the fields this run is behind or ahead.
     * r: the reference's E point paired with this one (g_lock_d: 0 unless an anchor moved it) */
    if (g_lock_on) {
        u32 now = (u32)dc_stats()->frames;
        s64 r = (s64)g_n + g_lock_d;
        if (r >= 0 && (u64)r < g_lock_n) g_lock_off = (int)g_lock_field[r] - (int)now;
        if (r >= 0 && (u64)r + 1 < g_lock_n && g_lock_field[r + 1] - g_lock_field[r] <= 4u) {
            g_lock_mode = STEPLOCK_PAD;
            g_lock_in = g_lock_pad[r + 1];
            dc_set_input(&g_lock_in);
        } else
            g_lock_mode = STEPLOCK_GAP;
    }
    g_n++;
}

/* ---- the native block at the two entries ------------------------------------------------------
 * Both start with sts.l pr,@-r15 (0x4F22): the hook, then that one instruction as the interpreter
 * runs it (sh4_step1), and back to the dispatcher. */
static void sh_entry(Sh4 *c) {
    stephash_at(c->pc);
    sh4_step1(c);
}

int stephash_lookup(u32 pc, RecompFront *fe) {
    static u32 ep[2];
    static u8 ok[2];
    int k = pc == STEPHASH_FRAME_WAIT ? 0 : pc == STEPHASH_STEP_WAIT ? 1 : -1;
    if (k < 0 || !g_stephash_on) return 0;
    /* the first instruction is sts.l pr,@-r15 (FNV-1a 32 of the bytes 22 4F) */
    if (!recomp_code_ok(pc, 2u, 0x62CB465Eu, &ep[k], &ok[k])) {
        static int logged;
        if (!logged++) dc_log("stephash: the wait at %08X is not the European release's code: no E point there\n", pc);
        return 0;
    }
    fe->n = 1;
    fe->fn = sh_entry;
    return 1;
}

#endif /* __3DS__ */

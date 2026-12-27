/* Check of the line a refused start ends with (source/core/hw/gameid.c, the code itself). The 3DS shows the core's last
 * line under "Boot failed": it is all a player has in hand then. Run with forged discs and a forged start-up image:
 *   - a disc of another release is refused with checks 1 and 2; the last line names the disc, says that only the
 *     European release runs and where a modified European disc is explained (docs/MODS.md), and names no key that
 *     skips the check: with the check off the European program would run on another release's files;
 *   - with check 0 the same disc is logged and the start goes on;
 *   - the European disc is accepted with every check and nothing of this is said;
 *   - an image of another program is refused, and that line does name the key (a mod's author may mean it);
 *   - each of these lines fits the 255 characters the 3DS keeps of a line.
 * The words about a cut-off postpal-main-ram.bin (dc_hw.c) are held by tests/disc_wording_check.py. Host only, no game
 * data:
 *   clang -O2 -std=c11 -Wall -D_CRT_SECURE_NO_WARNINGS -Isource tests/boot_refusal_check.c source/core/hw/gameid.c
 *     -o build/tests/boot_refusal.exe
 * Prints one line per failure and "boot_refusal: N checks, K failed" (exit 1 on a failure). */
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "core/game/replog.h"
#include "core/hw/gameid.h"
#include "core/hw/gameid_tab.h"
#include "core/hw/hle.h"
#include "core/hw/mem.h"

/* ---- what gameid.c links against ---- */
static u8 g_ram_arr[RAM_SIZE + RAM_PAD];
u8 *g_ram = g_ram_arr;
const char *g_replog_game_now;

static char g_last[1024], g_all[8192]; /* the last line, every line of this start */
void dc_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_last, sizeof g_last, fmt, ap);
    va_end(ap);
    const size_t n = strlen(g_all);
    snprintf(g_all + n, sizeof g_all - n, "%s", g_last);
}

static u8 g_ip[2048]; /* the forged disc's IP.BIN; it has no directory (gd_iso_root finds none) */
int gd_read_sectors(u32 fad, u32 count, u8 *dst) {
    memset(dst, 0, (size_t)count * 2048);
    if (fad == 45150u) memcpy(dst, g_ip, sizeof g_ip);
    return 1;
}
int gd_iso_root(u32 *lba, u32 *size) { *lba = *size = 0; return 0; }
int gd_iso_find(u32 dl, u32 ds, const char *name, u32 *lba, u32 *size, int *is_dir) {
    (void)dl, (void)ds, (void)name, (void)lba, (void)size, (void)is_dir;
    return 0;
}
size_t gd_iso_name_len(const char *en, size_t nl) { (void)en; return nl; }
int gd_holds(u32 fad, u32 bytes) { (void)fad, (void)bytes; return 1; } /* a whole copy: tests/disc_whole_check.c has the others */
int gd_unwritten(u32 fad, u32 sectors) { (void)fad, (void)sectors; return 0; }
u32 gd_track_sectors(u32 fad) { (void)fad; return 0; }
int gd_open(const char *gdi_path) { (void)gdi_path; return 0; }
void gd_quiet(int on) { (void)on; }

/* ---- the check ---- */
static int g_checks, g_fail;
#define CHECK(c, ...)                                          \
    do {                                                       \
        g_checks++;                                            \
        if (!(c)) {                                            \
            g_fail++;                                          \
            printf("FAIL %d: ", __LINE__);                     \
            printf(__VA_ARGS__);                               \
            printf("\n");                                      \
        }                                                      \
    } while (0)

static void field(u32 at, const char *s, u32 n) {
    memset(g_ip + at, ' ', n);
    memcpy(g_ip + at, s, strlen(s) < n ? strlen(s) : n);
}
static void disc(const char *hw, const char *area, const char *product, const char *version) {
    memset(g_ip, 0, sizeof g_ip);
    field(0, hw, 16), field(0x30, area, 8), field(0x40, product, 10), field(0x4A, version, 6);
}
static void start(int mode, const char *key) {
    gameid_set_check(mode);
    gameid_set_hint(key);
    g_all[0] = g_last[0] = 0;
}
/* a "=0" after a word of the text: a key that switches something off */
static int names_a_key(const char *s) {
    for (const char *p = s; (p = strstr(p, "=0")) != NULL; p += 2)
        if (p > s && (isalnum((unsigned char)p[-1]) || p[-1] == '_')) return 1;
    return strstr(s, "skips this check") != NULL;
}

int main(void) {
    static const struct {
        const char *what, *area, *product, *version;
    } other[] = {
        {"an American disc", "  U     ", "MK-51000", "V1.005"},
        {"a Japanese disc", "J       ", "HDR-0001", "V1.007"},
        {"another game's European disc", "  E     ", "MK-5105350", "V1.001"},
        {"the European number with another version", "  E     ", GAMEID_IP_PRODUCT, "V1.001"},
        {"no readable header", "", "", ""},
    };
    static const char *const key[] = {"disc_check", "SA_DISC_CHECK"};
    char want[128];

    for (size_t d = 0; d < sizeof other / sizeof *other; d++) {
        disc(GAMEID_IP_HW, other[d].area, other[d].product, other[d].version);
        for (int k = 0; k < 2; k++) {
            for (int mode = 1; mode <= 2; mode++) {
                start(mode, key[k]);
                CHECK(!gameid_disc(), "%s is accepted with check %d", other[d].what, mode);
                CHECK(strstr(g_last, "this app runs only the European Sonic Adventure") &&
                          strstr(g_last, other[d].product) && strstr(g_last, other[d].version),
                      "%s, check %d: the last line is not the refusal: %s", other[d].what, mode, g_last);
                CHECK(strstr(g_last, "A modified European disc: docs/MODS.md\n"),
                      "%s, check %d: the refusal does not say where a modified European disc is explained: %s",
                      other[d].what, mode, g_last);
                CHECK(!names_a_key(g_last) && !strstr(g_last, key[k]),
                      "%s, check %d: the refusal offers to skip the check: %s", other[d].what, mode, g_last);
                CHECK(strlen(g_last) <= 255, "%s, check %d: %u characters", other[d].what, mode, (unsigned)strlen(g_last));
            }
            start(0, key[k]);
            CHECK(gameid_disc() && strstr(g_all, "this app runs only") && strstr(g_all, "(check 0: booting anyway)\n"),
                  "%s, check 0: not logged and booted: %s", other[d].what, g_all);
        }
    }
    for (int mode = 0; mode <= 2; mode++) {
        disc(GAMEID_IP_HW, GAMEID_IP_AREA, GAMEID_IP_PRODUCT, GAMEID_IP_VERSION);
        start(mode, key[0]);
        CHECK(gameid_disc() && !strstr(g_all, "this app runs only"), "the European disc, check %d: %s", mode, g_all);
    }
    /* the start-up image: main RAM without the game's program */
    for (int k = 0; k < 2; k++)
        for (int mode = 0; mode <= 2; mode++) {
            start(mode, key[k]);
            const int ok = gameid_snapshot(NULL);
            CHECK(ok == !mode && strstr(g_last, "postpal-main-ram.bin is not the European release's snapshot"),
                  "another image, check %d: %d, %s", mode, ok, g_last);
            snprintf(want, sizeof want, ". %s=0 skips this check (docs/MODS.md)\n", key[k]);
            CHECK(strstr(g_last, mode ? want : "(check 0: booting anyway)\n") && strlen(g_last) <= 255,
                  "another image, check %d: the way on is missing or the line too long: %s", mode, g_last);
        }

    printf("boot_refusal: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}

/* Check of the settings at a start without any file (the very first one): the switches that the game's code reads
 * (source/platform/3ds/hwsys.c cfg_finish puts them in force) must be what the defaults say, as at every later start. Host
 * only, no game data. first_start_frag.inc is hwsys.c's own hw_config_defaults, cfg_finish, cfg_read, cfg_log_rules and
 * hw_config_load (tests/cut_functions.py); tests/run.sh builds it as the game and as the hardware test (-DAS_HWTEST), and a
 * copy without the call in hw_config_load, which must fail.
 *
 * With no config.txt, with an empty one and with one that names a key: every switch equals its setting; the settings
 * themselves are the same with no file and with an empty one, and cfg_finish leaves the defaults as they are.
 * usage: first_start FOLDER       a folder for the made-up config.txt. Exit code: 1 if any check failed. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/natives/game_native.h"
#include "core/natives/game_native2.h"
#include "core/natives/matrix_leaf.h"
#include "core/natives/ninja_native.h"
#include "core/natives/offscreen.h"
#include "core/natives/trails_on.h"
#include "core/natives/water.h"
#ifdef AS_HWTEST /* (after the core's headers: with it they want a console's 32-bit pointers) */
#define SA_HWTEST
#endif
#include "platform/3ds/hw.h"

/* ---- the switches cfg_finish sets (one more there does not link until it stands here, and in k_switch) ---- */
int g_nj_clip, g_offscreen, g_nj_draw, g_mx_leaf, g_whole_on, g_walkcf_on, g_onepass, g_routines, g_trails;

/* ---- what the cut functions need of the rest of hwsys.c ---- */
#define SA_LINEAR_CAP_MB 1 /* (any number) */
HwConfig g_cfg;
static int g_cfg_lines, g_cfg_found, g_cfg_hash_set, g_cfg_log_src, g_cfg_record_line = -1;
#define CFG_LINE 256
#define CFG_LONG_MAX 8
static int g_cfg_long[CFG_LONG_MAX], g_cfg_nlong;
static int cfg_line_goes_on(FILE *f) { (void)f; return 0; }
static int s_ignored;
static void cfg_ignored(const char *k) { (void)k; s_ignored++; }
static void cfg_key(const char *k, const char *v) { if (!strcmp(k, "offscreen")) g_cfg.offscreen = atoi(v); }
static char s_path[600];
const char *hw_config_path(void) { return s_path; }
#if SETTINGS_ON
static void cfg_log_rules(void);
static void cfg_settings(void) { cfg_log_rules(); } /* no settings.txt: the first start, or an answer that could not be saved */
#endif
#include "first_start_frag.inc"

static int g_fail;
#define CHECK(c, ...) do { if (!(c)) { g_fail++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)
static void file(const char *text) { /* the card's config.txt (NULL: none) */
    remove(s_path);
    if (!text) return;
    FILE *f = fopen(s_path, "wb");
    if (!f) { printf("first_start: FAIL: cannot write %s\n", s_path); exit(1); }
    fputs(text, f);
    fclose(f);
}
static const struct { const char *name; int *now, *cfg; } k_switch[] = {
    {"njclip", &g_nj_clip, &g_cfg.njclip}, {"offscreen", &g_offscreen, &g_cfg.offscreen}, {"njdraw", &g_nj_draw, &g_cfg.njdraw},
    {"leaves", &g_mx_leaf, &g_cfg.leaves}, {"whole", &g_whole_on, &g_cfg.whole}, {"walkcf", &g_walkcf_on, &g_cfg.walkcf},
    {"onepass", &g_onepass, &g_cfg.onepass}, {"routines", &g_routines, &g_cfg.routines},
    {"trails", &g_trails, &g_cfg.trails}};
#define N_SWITCH (int)(sizeof k_switch / sizeof k_switch[0])
static HwConfig start(const char *what, const char *text) {
    file(text);
    for (int i = 0; i < N_SWITCH; i++) *k_switch[i].now = -77; /* whatever the program was built with */
    hw_config_load();
    for (int i = 0; i < N_SWITCH; i++)
        CHECK(*k_switch[i].now == *k_switch[i].cfg, "%s: %s is %d, the settings say %d", what, k_switch[i].name, *k_switch[i].now, *k_switch[i].cfg);
    return g_cfg;
}

int main(int argc, char **argv) {
    static HwConfig d, none, empty, named;
    snprintf(s_path, sizeof s_path, "%s/config.txt", argc > 1 ? argv[1] : ".");
    hw_config_defaults();
    d = g_cfg;
    cfg_finish();
    CHECK(!memcmp(&d, &g_cfg, sizeof d) && !s_ignored, "cfg_finish changes the defaults");
    none = start("no config.txt", NULL);
    empty = start("an empty config.txt", "# nothing\n");
    named = start("a config.txt with offscreen=0", "offscreen=0\n");
    CHECK(!memcmp(&none, &empty, sizeof none), "no config.txt and an empty one give other settings");
    CHECK(none.offscreen == NJO_BUILT && named.offscreen == 0, "offscreen: %d by default, %d with offscreen=0", none.offscreen, named.offscreen);
    file(NULL);
    printf("first_start: %s: %d switches as the settings say with no file, an empty one and a named key (%s); %d failed\n",
           g_fail ? "FAIL" : "OK", N_SWITCH, HWTEST ? "hardware test" : "game", g_fail);
    return g_fail != 0;
}

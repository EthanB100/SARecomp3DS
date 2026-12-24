/* Check of the play app's settings file (source/platform/3ds/settings.c, the half that needs no 3DS; host only,
 * no game data). Standalone:
 *   clang -O2 -std=c11 -D_CRT_SECURE_NO_WARNINGS -Isource tests/settings_check.c -o build/tests/settings.exe
 *   build/tests/settings.exe
 *
 * 1. The whitelist: the 21 menu keys are found (in any case); other config keys (card, gdi, fps60, ...), keys of earlier versions (hud_layout, lagstep,
 *    skip_cutscenes, skip_movies, the earlier 3D game's stereo, stereo_depth, stereo_pop, stereo_look, and top800), test keys
 *    (keep_speed_rule, the 3D test keys stereo_force, stereo_edge, stereo_zc, stereo_glow, stereo_split, stereo_focus,
 *    stereo_k_stage) and near misses are not.
 * 2. The words: every value of every key has a word, and no two values of a key share one.
 * 3. A round trip: random models are written (settings_serialise) and read back (settings_parse) to the same
 *    key=value pairs, in table order, with the "# end" line last.
 * 4. Completeness: a text without its "# end" line (cut anywhere) is refused; blank lines after it are fine.
 * 5. Junk: over-long lines are skipped and counted, random bytes never crash the parser or overrun the buffer.
 * 6. The model: a value equal to config.txt's removes the key (but log), Reset keeps log, the counts, the
 *    bug-report recording writes and removes record=1 and audio_clock=emulated together, the Session log
 *    turned off takes the recording with it, and so does a file read at boot with log=0 and record=1. The
 *    menu's launch marks: a file of an earlier launch shows none, this launch's changes (and Reset) count, a
 *    change undone counts none, and the Session log compares the log its row shows (config.txt's record=1).
 *    Leaving the Settings pages (settings_marks_settle), by every key's own apply kind: a change in effect loses its
 *    mark, one that waits for the next start keeps it until that start.
 * 7. An old file with skip_cutscenes=0 and skip_movies=0 (keys of earlier versions): read as boot reads it, the two
 *    lines are skipped, every other key keeps its value, and the next save writes the file without them. The same for
 *    a file with top800=0 or top800=1 (the row "800 px mode" of test builds): no value, no mark, gone at the next save.
 * 8. Pictures (bottom_bg) is On or Off: a file with 2, "froggy" or "normal" (values of earlier test builds) means On,
 *    with no error and no changed mark, and the next save writes 1; hwsys.c's own line for the key is compared with the
 *    one used here (run from the checkout's root).
 * Exit code: 1 if any check failed (a count of failures could wrap to 0 in the shell's 8 bits). */
#define SETTINGS_NO_3DS
#include "../source/platform/3ds/settings.c"

#include <stdlib.h>

static int g_fail, g_checks;
#define CHECK(cond, ...) \
    do { \
        g_checks++; \
        if (!(cond)) { \
            g_fail++; \
            printf("FAIL: " __VA_ARGS__); \
            printf("\n"); \
        } \
    } while (0)

static unsigned g_rng = 12345u;
static unsigned rnd(void) {
    g_rng = g_rng * 1103515245u + 12345u;
    return g_rng >> 8;
}
static int settle_wait_all(int id) { (void)id; return 1; }
static int rnd_value(int id) { return settings_min(id) + (int)(rnd() % (unsigned)(settings_max(id) - settings_min(id) + 1)); }

static int parse_text(const char *text, SettingsPair *p, int max, int *nlong, char *buf, int cap) {
    int len = (int)strlen(text);
    if (len + 1 > cap) return -99;
    memcpy(buf, text, (size_t)len + 1);
    return settings_parse(buf, len, p, max, nlong);
}

static int has_line(const char *text, const char *line) {
    size_t n = strlen(line);
    for (const char *s = text; *s;) {
        const char *e = strchr(s, '\n');
        size_t l = e ? (size_t)(e - s) : strlen(s);
        if (l == n && !memcmp(s, line, n)) return 1;
        if (!e) break;
        s = e + 1;
    }
    return 0;
}

/* hwsys.c cfg_key's line for bottom_bg (PICTURES_LINE), with word_val's number for the values used below */
#define PICTURES_LINE "g_cfg.bottom_bg = x > 0 || !strcasecmp(v, \"froggy\") || !strcasecmp(v, \"normal\");"
static int pictures_val(const char *v) { return strtol(v, NULL, 0) > 0 || same_key(v, "froggy") || same_key(v, "normal"); }
/* how many lines of a source file hold text (-1: the file cannot be read) */
static int src_lines(const char *path, const char *t) {
    FILE *f = fopen(path, "rb");
    char b[1024];
    int n = 0;
    if (!f) return -1;
    while (fgets(b, sizeof b, f)) n += strstr(b, t) != NULL;
    fclose(f);
    return n;
}

int main(void) {
    static const char *const keys[SK_COUNT] = {"aspect", "ssaa", "text_filter", "mips", "hud", "hud_gauge",
        "bottom_bg", "bottom_dim", "bottom_progress", "bottom_names", "bottom_rings", "audio_gain_db",
        "buttons", "log", "record", "audio_clock", "bottom_fps", "keep_speed", "tails_follows", "video",
        "update_check",
    };
    static char buf[SETTINGS_FILE_MAX + 8192], text[SETTINGS_FILE_MAX];
    SettingsPair p[SETTINGS_PAIRS_MAX];
    int nlong;

    /* 1. the whitelist */
    CHECK(SK_COUNT == 21, "%d keys, not 21", SK_COUNT);
    for (int i = 0; i < SK_COUNT; i++) /* a key without a table entry: a named failure (the rest would crash) */
        if (!settings_key_name(i)) {
            printf("settings_check: key %d (%s) has no entry in settings.c's table: stopped\n", i, keys[i]);
            return 1;
        }
    for (int i = 0; i < SK_COUNT; i++) {
        CHECK(settings_key_id(keys[i]) == i, "key %s not found as %d", keys[i], i);
        CHECK(!strcmp(settings_key_name(i), keys[i]), "name of %d is not %s", i, keys[i]);
    }
    CHECK(settings_key_id("HUD") == SK_HUD && settings_key_id("Audio_Clock") == SK_AUDIO_CLOCK, "keys in another case");
    static const char *const refused[] = {"card", "gdi", "videos", "vide", "video_mode", "fps60", "render_job",
        "hud_name", "home", "audio_ms", "audio_hold_ms", "tlocal", "tsort", "replay_any", "disc_check", "console",
        "hash_every",
        "hud_layout", "skip_cutscenes", "skip_movies", "Skip_Cutscenes", "skip", "", "log ", "logx", "hu", "hudd", "audio_clock2", "bottom_fp", "fps", "bottom_redraw",
        "lagstep", "keep_speed_rule", "keep_speed2", "keep", "tails", "tails_follow", "follower",
        /* the update's test keys (config.txt only) and near misses */
        "update_test_version", "update_install_overwrite", "update_rcvbuf", "update", "update_checks", "updates", "check_updates",
        /* the 800-dot picture is no setting (it follows the 3D slider) */
        "top800", "Top800", "wide", "800",
        /* the earlier 3D game's row and its test keys: the one game has no 3D row (the slider alone) */
        "stereo", "stereo_depth", "stereo_pop", "stereo_look", "stereo_force", "stereo_zc"};
    for (size_t i = 0; i < sizeof refused / sizeof *refused; i++)
        CHECK(settings_key_id(refused[i]) < 0, "key \"%s\" accepted", refused[i]);
    CHECK(settings_key_name(-1) == NULL && settings_key_name(SK_COUNT) == NULL, "bad ids have names");

    /* 2. the words */
    for (int i = 0; i < SK_COUNT; i++)
        for (int a = settings_min(i); a <= settings_max(i); a++) {
            char wa[16], wb[16];
            settings_word(i, a, wa, sizeof wa);
            CHECK(wa[0] != 0, "%s=%d has no word", keys[i], a);
            for (int b = a + 1; b <= settings_max(i); b++)
                CHECK(strcmp(wa, settings_word(i, b, wb, sizeof wb)), "%s: %d and %d are both \"%s\"", keys[i], a, b, wa);
        }
    {
        char w[16];
        CHECK(!strcmp(settings_word(SK_HUD, 1, w, sizeof w), "top"), "hud=1 is not top");
        CHECK(!strcmp(settings_word(SK_ASPECT, 0, w, sizeof w), "4:3"), "aspect=0 is not 4:3");
        CHECK(!strcmp(settings_word(SK_AUDIO_CLOCK, 0, w, sizeof w), "emulated"), "audio_clock=0 is not emulated");
        CHECK(!strcmp(settings_word(SK_BOTTOM_DIM, 60, w, sizeof w), "60"), "bottom_dim=60 is not 60");
        CHECK(!strcmp(settings_word(SK_BOTTOM_FPS, 0, w, sizeof w), "0") && !settings_valid(SK_BOTTOM_FPS, 2),
              "bottom_fps is not 0/1");
        CHECK(!strcmp(settings_word(SK_KEEP_SPEED, 1, w, sizeof w), "1") && !settings_valid(SK_KEEP_SPEED, 2) &&
                  !settings_valid(SK_KEEP_SPEED, -1),
              "keep_speed is not 0/1");
        CHECK(!strcmp(settings_word(SK_TAILS_FOLLOWS, 0, w, sizeof w), "0") &&
                  !strcmp(settings_word(SK_TAILS_FOLLOWS, 1, w, sizeof w), "1") &&
                  !settings_valid(SK_TAILS_FOLLOWS, 2) && !settings_valid(SK_TAILS_FOLLOWS, -1),
              "tails_follows is not 0/1");
        CHECK(!strcmp(settings_word(SK_VIDEO, 0, w, sizeof w), "60") &&
                  !strcmp(settings_word(SK_VIDEO, 1, w, sizeof w), "50") && !settings_valid(SK_VIDEO, 2) &&
                  !settings_valid(SK_VIDEO, -1) && settings_key_id("VIDEO") == SK_VIDEO,
              "video is not 60/50 (values 0/1)");
        CHECK(!strcmp(settings_word(SK_UPDATE_CHECK, 0, w, sizeof w), "0") &&
                  !strcmp(settings_word(SK_UPDATE_CHECK, 1, w, sizeof w), "1") && !settings_valid(SK_UPDATE_CHECK, 2) &&
                  !settings_valid(SK_UPDATE_CHECK, -1) && settings_key_id("Update_Check") == SK_UPDATE_CHECK,
              "update_check is not 0/1");
        /* settings_boot_log's line with every key set: " key=value(config value)", each value its longest word and
         * config.txt's its longest word or "default" (settings.h SETTINGS_LOG_LINE) */
        {
            int len = (int)strlen("sys: settings file settings.txt keys 99:");
            for (int i = 0; i < SK_COUNT; i++) {
                int wmax = 0;
                for (int a = settings_min(i); a <= settings_max(i); a++) {
                    char wa[16];
                    if (!settings_valid(i, a)) continue;
                    int l = (int)strlen(settings_word(i, a, wa, sizeof wa));
                    if (l > wmax) wmax = l;
                }
                int cmax = wmax > (int)strlen("default") ? wmax : (int)strlen("default");
                int piece = (int)strlen(" =(config )") + (int)strlen(keys[i]) + wmax + cmax;
                CHECK(piece < 96, "key %s's piece of the boot log line is %d long, its buffer 96", keys[i], piece);
                if (len + piece > SETTINGS_LOG_CHUNK) { /* settings_boot_log goes on in a second line */
                    CHECK(len <= 766, "a boot log line of %d is cut by the log (HWLOG_LINE_MAX 767)", len);
                    len = (int)strlen("sys: settings file settings.txt keys (continued):");
                }
                len += piece;
            }
            int whole = len + (int)strlen("; log= line in settings.txt\n");
            CHECK(len < SETTINGS_LOG_LINE, "the boot log line can be %d long, its buffer is %d", len, SETTINGS_LOG_LINE);
            CHECK(whole <= 767, "the boot log's last settings line can be %d long with its ending: the log cuts at 767",
                  whole);
            printf("settings_check: the longest boot log line %d of %d (with its ending %d of 767)\n", len,
                   SETTINGS_LOG_LINE, whole);
        }
        CHECK(!settings_valid(SK_BOTTOM_DIM, 5) && !settings_valid(SK_AUDIO_GAIN_DB, 13) && !settings_valid(SK_HUD, 3),
              "out-of-range values valid");
    }

    /* 3. round trips */
    for (int t = 0; t < 2000; t++) {
        settings_model_clear();
        for (int i = 0; i < SK_COUNT; i++) {
            settings_model_config(i, rnd_value(i));
            if (rnd() % 2) settings_model_hold(i, rnd_value(i));
        }
        int n = settings_serialise(text, sizeof text);
        CHECK(n > 0 && n == (int)strlen(text), "serialise %d", n);
        if (n <= 0) continue;
        CHECK(settings_complete(text, n), "a written text is not complete");
        int k = parse_text(text, p, SETTINGS_PAIRS_MAX, &nlong, buf, sizeof buf);
        CHECK(k == settings_count_set() && nlong == 0, "round trip: %d pairs for %d keys (long %d)", k, settings_count_set(), nlong);
        for (int j = 0, i = 0; j < k; j++, i++) {
            while (i < SK_COUNT && !settings_is_set(i)) i++;
            char w[16];
            CHECK(i < SK_COUNT && p[j].id == i && !strcmp(p[j].key, keys[i]) &&
                      !strcmp(p[j].value, settings_word(i, settings_value(i), w, sizeof w)),
                  "round trip pair %d: %s=%s", j, p[j].key, p[j].value);
        }
        /* 4. cut anywhere before the "# end" line: refused */
        int cut = (int)(rnd() % (unsigned)(n - 2));
        memcpy(buf, text, (size_t)cut);
        CHECK(settings_parse(buf, cut, p, SETTINGS_PAIRS_MAX, &nlong) == SETTINGS_INCOMPLETE, "cut at %d of %d accepted", cut, n);
    }
    {   /* the full table fits, and a buffer too small is refused */
        settings_model_clear();
        for (int i = 0; i < SK_COUNT; i++) settings_model_hold(i, settings_max(i));
        int n = settings_serialise(text, sizeof text);
        CHECK(n > 0 && n < SETTINGS_FILE_MAX / 2, "full table %d bytes", n);
        for (int cap = 0; cap < n + 1; cap += 7) CHECK(settings_serialise(text, cap) == -1, "cap %d accepted", cap);
        CHECK(settings_serialise(text, n + 1) == n, "exact cap refused");
    }

    /* 4. completeness */
    CHECK(parse_text("hud=top\n", p, 8, &nlong, buf, sizeof buf) == SETTINGS_INCOMPLETE, "no end line accepted");
    CHECK(parse_text("", p, 8, &nlong, buf, sizeof buf) == SETTINGS_INCOMPLETE, "empty text accepted");
    CHECK(parse_text("hud=top\n#end\n", p, 8, &nlong, buf, sizeof buf) == SETTINGS_INCOMPLETE, "#end accepted");
    CHECK(parse_text("hud=top\n# end\nmips=0\n", p, 8, &nlong, buf, sizeof buf) == SETTINGS_INCOMPLETE, "a line after the end accepted");
    CHECK(parse_text("hud=top\n# end", p, 8, &nlong, buf, sizeof buf) == 1, "an end line without a newline refused");
    CHECK(parse_text("hud=top\r\n  # end  \r\n\r\n\n", p, 8, &nlong, buf, sizeof buf) == 1, "end line with blanks refused");
    CHECK(parse_text("# end\n", p, 8, &nlong, buf, sizeof buf) == 0, "an empty file is not 0 pairs");
    {
        int k = parse_text("\xEF\xBB\xBFHud = Top # set here\n gdi=x.gdi\nnonsense\n=1\ncard=0\n# end\n", p, 8,
                           &nlong, buf, sizeof buf);
        CHECK(k == 3 && p[0].id == SK_HUD && !strcmp(p[0].value, "Top") && p[1].id < 0 && !strcmp(p[1].key, "gdi") &&
                  p[2].id < 0 && !strcmp(p[2].key, "card"),
              "BOM, comment, spaces, unknown keys: %d pairs", k);
    }

    /* 5. junk */
    {
        char *t = text;
        memset(t, 'a', 1000);
        memcpy(t, "hud=", 4);
        strcpy(t + 1000, "\nmips=0\n# end\n");
        int k = parse_text(t, p, 8, &nlong, buf, sizeof buf);
        CHECK(k == 1 && p[0].id == SK_MIPS && nlong == 1, "over-long line: %d pairs, %d long", k, nlong);
        k = parse_text("a=1\nb=2\nc=3\nd=4\n# end\n", p, 2, &nlong, buf, sizeof buf);
        CHECK(k == 2, "more pairs than room: %d", k);
    }
    for (int t = 0; t < 20000; t++) {
        int len = (int)(rnd() % 3000);
        static const char pick[] = "=#\n\r \tabhud0123456789_:\xEF\xBB\xBF";
        for (int i = 0; i < len; i++) buf[i] = rnd() % 4 ? pick[rnd() % (sizeof pick - 1)] : (char)(rnd() & 0xFF);
        if (t & 1 && len >= 6) memcpy(buf + len - 6, "# end\n", 6);
        buf[len] = 'Z'; /* the parser writes at most buf[len] */
        buf[len + 1] = 'Y';
        int k = settings_parse(buf, len, p, SETTINGS_PAIRS_MAX, &nlong);
        CHECK(k >= SETTINGS_INCOMPLETE && k <= SETTINGS_PAIRS_MAX && buf[len + 1] == 'Y', "junk %d: %d", t, k);
        for (int j = 0; j < k; j++)
            CHECK(p[j].key >= buf && p[j].key <= buf + len && p[j].value >= buf && p[j].value <= buf + len &&
                      strlen(p[j].key) <= SETTINGS_LINE_MAX,
                  "junk %d pair %d outside the buffer", t, j);
    }

    /* 6. the model */
    settings_model_clear();
    for (int i = 0; i < SK_COUNT; i++) settings_model_config(i, settings_min(i));
    settings_model_config(SK_HUD, 0);
    settings_model_config(SK_AUDIO_CLOCK, -1); /* config.txt has no audio_clock line */
    CHECK(settings_set(SK_HUD, 1) == 0 && settings_is_set(SK_HUD) && settings_differs(SK_HUD) && settings_dirty(),
          "hud=top not set here");
    CHECK(settings_set(SK_HUD, 0) == 0 && !settings_is_set(SK_HUD) && settings_value(SK_HUD) == 0, "hud back to config.txt's value kept");
    CHECK(settings_set(SK_HUD, 3) == -1 && settings_set(SK_BOTTOM_DIM, 105) == -1 && !settings_is_set(SK_BOTTOM_DIM),
          "invalid values set");
    CHECK(settings_set(SK_LOG, settings_config_value(SK_LOG)) == 0 && settings_is_set(SK_LOG) && !settings_differs(SK_LOG),
          "log equal to config.txt's not kept");
    settings_set(SK_BOTTOM_DIM, 60);
    settings_set(SK_AUDIO_GAIN_DB, 9);
    CHECK(settings_count_differs() == 2 && settings_count_set() == 3 && settings_count_resettable() == 2, "counts %d %d %d",
          settings_count_differs(), settings_count_set(), settings_count_resettable());
    settings_set_recording(1);
    CHECK(settings_recording() && settings_is_set(SK_RECORD) && settings_value(SK_RECORD) == 1 &&
              settings_is_set(SK_AUDIO_CLOCK) && settings_value(SK_AUDIO_CLOCK) == 0,
          "recording on: record %d audio_clock %d", settings_value(SK_RECORD), settings_value(SK_AUDIO_CLOCK));
    int n = settings_serialise(text, sizeof text);
    CHECK(n > 0 && has_line(text, "record=1") && has_line(text, "audio_clock=emulated") && has_line(text, "log=0") &&
              has_line(text, "bottom_dim=60") && has_line(text, "audio_gain_db=9") && has_line(text, "# end"),
          "recording on: text\n%s", text);
    settings_set_recording(0);
    n = settings_serialise(text, sizeof text);
    CHECK(!settings_recording() && !settings_is_set(SK_RECORD) && !settings_is_set(SK_AUDIO_CLOCK) &&
              !strstr(text, "record=") && !strstr(text, "audio_clock="),
          "recording off: text\n%s", text);
    settings_model_config(SK_RECORD, 1); /* config.txt itself records */
    settings_set_recording(1);
    settings_set_recording(0);
    CHECK(!settings_recording() && settings_is_set(SK_RECORD) && settings_value(SK_RECORD) == 0 &&
              !settings_is_set(SK_AUDIO_CLOCK),
          "recording off over config.txt's record=1");
    settings_set_recording(1);
    settings_reset_all();
    CHECK(settings_count_set() == 1 && settings_is_set(SK_LOG) && settings_count_resettable() == 0 &&
              settings_recording() == 1 /* config.txt's record=1 again */,
          "reset: %d keys set", settings_count_set());
    n = settings_serialise(text, sizeof text);
    CHECK(has_line(text, "log=0") && !strstr(text, "bottom_dim=") && !strstr(text, "record="), "reset: text\n%s", text);
    /* the Session log off takes the recording with it (settings_set_log, the menu's row) */
    settings_model_clear();
    for (int i = 0; i < SK_COUNT; i++) settings_model_config(i, settings_min(i));
    settings_model_config(SK_AUDIO_CLOCK, -1);
    CHECK(settings_set_log(1) == 0 && settings_value(SK_LOG) == 1, "log on");
    settings_set_recording(1);
    CHECK(settings_set_log(0) == 1 && settings_value(SK_LOG) == 0 && !settings_recording(), "log off: recording still on");
    n = settings_serialise(text, sizeof text);
    CHECK(has_line(text, "log=0") && !strstr(text, "record=1") && !strstr(text, "audio_clock="), "log off: text\n%s", text);
    CHECK(settings_set_log(0) == 0 && settings_set_log(1) == 0 && !settings_recording(), "log on again: recording back");
    settings_model_config(SK_RECORD, 1); /* config.txt itself records: the file keeps record=0 */
    settings_set_recording(1);
    CHECK(settings_set_log(0) == 1 && !settings_recording(), "log off over config.txt's record=1");
    n = settings_serialise(text, sizeof text);
    CHECK(has_line(text, "record=0") && !strstr(text, "record=1") && !strstr(text, "audio_clock="),
          "log off over config.txt's record=1: text\n%s", text);
    /* a hand-edited file read at boot with log=0 and record=1: the recording leaves the model, so turning the
     * Session log on later never brings it back (settings_model_log_off) */
    settings_model_clear();
    for (int i = 0; i < SK_COUNT; i++) settings_model_config(i, settings_min(i));
    settings_model_config(SK_AUDIO_CLOCK, -1);
    settings_model_hold(SK_LOG, 0);
    settings_model_hold(SK_RECORD, 1);
    settings_model_hold(SK_AUDIO_CLOCK, 0);
    settings_model_hold(SK_HUD, 1);
    CHECK(settings_model_log_off() == 1 && !settings_recording() && !settings_is_set(SK_RECORD) &&
              !settings_is_set(SK_AUDIO_CLOCK) && settings_is_set(SK_LOG) && settings_is_set(SK_HUD),
          "boot log=0 record=1: recording kept");
    CHECK(settings_set_log(1) == 0 && !settings_recording(), "boot log=0 record=1: log on brings the recording back");
    n = settings_serialise(text, sizeof text);
    CHECK(has_line(text, "log=1") && has_line(text, "hud=top") && !strstr(text, "record=") && !strstr(text, "audio_clock="),
          "boot log=0 record=1: text\n%s", text);
    settings_model_clear(); /* config.txt itself records: record=0 stays, as the Session log row's Off writes */
    for (int i = 0; i < SK_COUNT; i++) settings_model_config(i, settings_min(i));
    settings_model_config(SK_RECORD, 1);
    settings_model_hold(SK_LOG, 0);
    settings_model_hold(SK_RECORD, 1);
    CHECK(settings_model_log_off() == 1 && settings_is_set(SK_RECORD) && settings_value(SK_RECORD) == 0 &&
              settings_set_log(1) == 0 && !settings_recording(),
          "boot log=0 record=1 over config.txt's record=1");
    settings_model_clear(); /* nothing to drop: log=1, or no record=1, or no log line in the file */
    settings_model_hold(SK_LOG, 1);
    settings_model_hold(SK_RECORD, 1);
    CHECK(settings_model_log_off() == 0 && settings_recording(), "log=1 record=1 dropped");
    settings_model_clear();
    settings_model_hold(SK_LOG, 0);
    settings_model_hold(SK_AUDIO_CLOCK, 0);
    CHECK(settings_model_log_off() == 0 && settings_is_set(SK_AUDIO_CLOCK), "log=0 audio_clock alone dropped");
    settings_model_clear();
    settings_model_hold(SK_RECORD, 1);
    CHECK(settings_model_log_off() == 0 && settings_recording(), "record=1 without a log line dropped");

    /* the menu's marks count this launch only: a file of an earlier launch (log=1, hud=top) shows none at boot */
    settings_model_clear();
    for (int i = 0; i < SK_COUNT; i++) settings_model_config(i, settings_min(i));
    settings_model_config(SK_HUD, 0);
    settings_model_hold(SK_LOG, 1);
    settings_model_hold(SK_HUD, 1);
    settings_model_launch();
    CHECK(settings_differs(SK_LOG) && settings_differs(SK_HUD) && settings_count_differs() == 2 &&
              !settings_changed_now(SK_LOG) && !settings_changed_now(SK_HUD) && settings_count_changed_now() == 0,
          "launch: earlier changes marked (%d)", settings_count_changed_now());
    settings_set(SK_BOTTOM_DIM, 60);
    settings_set(SK_HUD, 0); /* back to config.txt's value: the key leaves the file, a change of this launch */
    CHECK(settings_changed_now(SK_BOTTOM_DIM) && settings_changed_now(SK_HUD) && !settings_changed_now(SK_LOG) &&
              settings_count_changed_now() == 2,
          "launch: changes %d", settings_count_changed_now());
    settings_set(SK_HUD, 1);
    settings_set(SK_BOTTOM_DIM, settings_config_value(SK_BOTTOM_DIM));
    CHECK(settings_count_changed_now() == 0 && settings_dirty(), "launch: changed and back still marked (%d)",
          settings_count_changed_now());
    settings_set_log(0);
    CHECK(settings_changed_now(SK_LOG) && settings_count_changed_now() == 1, "launch: log off not marked");
    settings_reset_all();
    CHECK(settings_changed_now(SK_HUD) && settings_changed_now(SK_LOG) && settings_count_changed_now() == 2,
          "launch: reset of an earlier change not marked (%d)", settings_count_changed_now());
    settings_model_launch(); /* the next launch starts from what was saved */
    CHECK(settings_count_changed_now() == 0, "launch: the next start still marked");

    /* the Session log's mark compares the log the row shows: config.txt's record=1 with no log line in either file
     * starts with the log on (the boot's value), so Off is a change and Off then On is none */
    settings_model_clear();
    for (int i = 0; i < SK_COUNT; i++) settings_model_config(i, settings_min(i));
    settings_model_config(SK_RECORD, 1);
    settings_model_boot(SK_LOG, 1);
    settings_model_launch();
    CHECK(settings_count_changed_now() == 0, "launch: record=1 in config.txt marked (%d)",
          settings_count_changed_now());
    settings_set_log(0);
    CHECK(settings_changed_now(SK_LOG) && settings_changed_now(SK_RECORD), "launch: log off with record=1 not marked");
    settings_set_log(1);
    CHECK(!settings_changed_now(SK_LOG) && settings_changed_now(SK_RECORD), "launch: log back on still marked");
    settings_model_clear();
    for (int i = 0; i < SK_COUNT; i++) settings_model_config(i, settings_min(i));
    settings_model_config(SK_RECORD, 1);
    settings_model_boot(SK_LOG, 1);
    settings_model_launch();
    settings_set(SK_LOG, 1); /* the recording row turned off keeps the log the row showed: no mark on the log */
    settings_set_recording(0);
    CHECK(!settings_changed_now(SK_LOG) && settings_changed_now(SK_RECORD) && settings_count_changed_now() == 1,
          "launch: recording off marked the log (%d)", settings_count_changed_now());

    /* 6b. the "N changed" marks once the player leaves the Settings pages (settings_marks_settle): by every key's own
     * apply kind, never a list here. Every key has a kind; a change of any key is marked until the pages are left;
     * after it, only a key whose change waits for the next start (NEXT; a LIVEIF On that waits) is still marked. */
    for (int i = 0; i < SK_COUNT; i++) {
        const int a = settings_apply(i);
        CHECK(a == SETTINGS_APPLY_LIVE || a == SETTINGS_APPLY_CLOSE || a == SETTINGS_APPLY_NEXT ||
                  a == SETTINGS_APPLY_LIVEIF,
              "settle: %s has no apply kind (%d)", settings_key_name(i), a);
    }
    CHECK(settings_apply(-1) == SETTINGS_APPLY_NONE && settings_apply(SK_COUNT) == SETTINGS_APPLY_NONE,
          "settle: a bad id has an apply kind");
    /* each key's kind, written here by hand from its row's help and what the row does ("Applies at the next start"
     * is NEXT; "Shows when you resume" and "Shows at once" are LIVE; the boss gauge, taken when the Menu closes, is
     * CLOSE; a row that waits only when On needs what the boot did not make is LIVEIF), compared both ways: a key
     * with a wrong kind fails, and a new key fails until it has a line here */
    {
        static const struct {
            const char *name;
            int kind;
        } want[] = {
            {"aspect", SETTINGS_APPLY_NEXT},       {"ssaa", SETTINGS_APPLY_NEXT},
            {"text_filter", SETTINGS_APPLY_LIVE},  {"mips", SETTINGS_APPLY_NEXT},
            {"hud", SETTINGS_APPLY_LIVE},          {"hud_gauge", SETTINGS_APPLY_CLOSE},
            {"bottom_bg", SETTINGS_APPLY_LIVEIF},  {"bottom_dim", SETTINGS_APPLY_LIVE},
            {"bottom_progress", SETTINGS_APPLY_LIVEIF}, {"bottom_names", SETTINGS_APPLY_LIVEIF},
            {"bottom_rings", SETTINGS_APPLY_LIVE}, {"audio_gain_db", SETTINGS_APPLY_LIVE},
            {"buttons", SETTINGS_APPLY_LIVE},      {"log", SETTINGS_APPLY_NEXT},
            {"record", SETTINGS_APPLY_NEXT},       {"audio_clock", SETTINGS_APPLY_NEXT},
            {"bottom_fps", SETTINGS_APPLY_LIVE},   {"keep_speed", SETTINGS_APPLY_LIVE},
            {"tails_follows", SETTINGS_APPLY_LIVE}, {"video", SETTINGS_APPLY_NEXT},
            {"update_check", SETTINGS_APPLY_NEXT},
        };
        const int nw = (int)(sizeof want / sizeof want[0]);
        for (int i = 0; i < SK_COUNT; i++) {
            int f = -1;
            for (int k = 0; k < nw; k++)
                if (!strcmp(want[k].name, settings_key_name(i))) f = k;
            CHECK(f >= 0, "kinds: %s has no line in the test's table", settings_key_name(i));
            if (f >= 0) {
                CHECK(settings_apply(i) == want[f].kind, "kinds: %s is kind %d, its row's help says %d",
                      settings_key_name(i), settings_apply(i), want[f].kind);
            }
        }
        for (int k = 0; k < nw; k++) {
            int f = 0;
            for (int i = 0; i < SK_COUNT; i++) f |= !strcmp(want[k].name, settings_key_name(i));
            CHECK(f, "kinds: the test names %s, which is not a key", want[k].name);
        }
    }
    for (int w = 0; w < 2; w++) /* waits: never, then always (what On needs was not made at boot) */
        for (int i = 0; i < SK_COUNT; i++) {
            settings_model_clear();
            for (int k = 0; k < SK_COUNT; k++) settings_model_config(k, settings_min(k));
            settings_model_launch();
            const int v = settings_min(i) + settings_step(i); /* a value other than the start's: On for a switch */
            if (i == SK_LOG) settings_set_log(1);
            else if (i == SK_RECORD) settings_set_recording(1);
            else settings_set(i, v);
            CHECK(settings_changed_now(i), "settle: %s's change not marked", settings_key_name(i));
            settings_marks_settle(w ? settle_wait_all : NULL);
            const int a = settings_apply(i);
            const int keep = a == SETTINGS_APPLY_NEXT || (a == SETTINGS_APPLY_LIVEIF && w);
            CHECK(settings_changed_now(i) == keep, "settle (waits %d): %s (kind %d) marked %d, want %d", w,
                  settings_key_name(i), a, settings_changed_now(i), keep);
            settings_marks_settle(w ? settle_wait_all : NULL); /* a second leave changes nothing */
            CHECK(settings_changed_now(i) == keep, "settle twice: %s", settings_key_name(i));
            if (keep) { /* only the next start takes the mark away */
                settings_model_launch();
                CHECK(!settings_changed_now(i), "settle: %s still marked after the next start", settings_key_name(i));
            }
        }
    /* a LIVEIF row set back to Off applies at once even when On would wait */
    settings_model_clear();
    for (int k = 0; k < SK_COUNT; k++) settings_model_config(k, settings_min(k));
    settings_model_config(SK_BOTTOM_BG, 1);
    settings_model_launch();
    settings_set(SK_BOTTOM_BG, 0);
    CHECK(settings_changed_now(SK_BOTTOM_BG), "settle: Pictures Off not marked");
    settings_marks_settle(settle_wait_all);
    CHECK(!settings_changed_now(SK_BOTTOM_BG), "settle: Pictures Off still marked");

    /* 7. an old file with the two skip keys of earlier versions, read as hwsys.c cfg_read_settings reads it: a key
     * outside the table is skipped (named in the log), every other key is held at its value; the next save (the
     * menu's close after a change) writes the file without the two lines */
    {
        settings_model_clear();
        for (int i = 0; i < SK_COUNT; i++) settings_model_config(i, settings_min(i));
        settings_model_config(SK_AUDIO_CLOCK, -1);
        int k = parse_text("# Written by the menu's Settings (hold SELECT). These lines win over config.txt.\n"
                           "hud=top\nlog=1\nkeep_speed=1\ntails_follows=1\nskip_cutscenes=0\nskip_movies=0\nvideo=50\n"
                           "# end\n", p, SETTINGS_PAIRS_MAX, &nlong, buf, sizeof buf);
        int skipped = 0, held = 0;
        for (int j = 0; j < k; j++) {
            if (p[j].id < 0) {
                skipped += !strcmp(p[j].key, "skip_cutscenes") || !strcmp(p[j].key, "skip_movies");
                continue;
            }
            int v = -999; /* the value of the file's word (cfg_key's job on the 3DS; the table's words here) */
            for (int a = settings_min(p[j].id); a <= settings_max(p[j].id); a++) {
                char w[16];
                if (!strcmp(settings_word(p[j].id, a, w, sizeof w), p[j].value)) v = a;
            }
            CHECK(v != -999, "old file: %s=%s has no value", p[j].key, p[j].value);
            settings_model_hold(p[j].id, v);
            held++;
        }
        CHECK(k == 7 && skipped == 2 && held == 5 && nlong == 0, "old file: %d pairs, %d skipped, %d held", k, skipped,
              held);
        CHECK(settings_value(SK_HUD) == 1 && settings_value(SK_LOG) == 1 && settings_value(SK_KEEP_SPEED) == 1 &&
                  settings_value(SK_TAILS_FOLLOWS) == 1 && settings_value(SK_VIDEO) == 1 && settings_count_set() == 5,
              "old file: the other keys changed (%d set)", settings_count_set());
        for (int i = 0; i < SK_COUNT; i++)
            if (i != SK_HUD && i != SK_LOG && i != SK_KEEP_SPEED && i != SK_TAILS_FOLLOWS && i != SK_VIDEO)
                CHECK(!settings_is_set(i) && settings_value(i) == settings_config_value(i), "old file: %s set",
                      keys[i]);
        settings_set(SK_BOTTOM_DIM, 60); /* a change in the menu: its close saves the file */
        n = settings_serialise(text, sizeof text);
        CHECK(n > 0 && !strstr(text, "skip_") && has_line(text, "hud=top") && has_line(text, "log=1") &&
                  has_line(text, "keep_speed=1") && has_line(text, "tails_follows=1") && has_line(text, "video=50") &&
                  has_line(text, "bottom_dim=60") && has_line(text, "# end"),
              "old file saved: text\n%s", text);
        k = parse_text(text, p, SETTINGS_PAIRS_MAX, &nlong, buf, sizeof buf);
        CHECK(k == 6, "old file saved: %d pairs read back", k);
    }
    /* the same for the row "800 px mode" of test builds, saved Off or On: whatever it says, no value is taken from it, a
     * fresh start marks nothing as changed, and the line is gone after the next save */
    for (int v8 = 0; v8 < 2; v8++) {
        settings_model_clear();
        for (int i = 0; i < SK_COUNT; i++) settings_model_config(i, settings_min(i));
        char old[256];
        snprintf(old, sizeof old, "# Written by the menu's Settings (hold SELECT).\nhud=top\ntop800=%d\nbottom_fps=1\n# end\n", v8);
        int k = parse_text(old, p, SETTINGS_PAIRS_MAX, &nlong, buf, sizeof buf), skipped = 0, held = 0;
        for (int j = 0; j < k; j++) {
            if (p[j].id < 0) {
                skipped += !strcmp(p[j].key, "top800");
                continue;
            }
            settings_model_hold(p[j].id, 1);
            held++;
        }
        settings_model_launch();
        CHECK(k == 3 && skipped == 1 && held == 2 && nlong == 0, "top800=%d: %d pairs, %d skipped, %d held", v8, k, skipped, held);
        CHECK(settings_count_set() == 2 && settings_count_changed_now() == 0 && settings_value(SK_HUD) == 1 &&
                  settings_value(SK_BOTTOM_FPS) == 1,
              "top800=%d: %d set, %d marked as changed", v8, settings_count_set(), settings_count_changed_now());
        settings_set(SK_BOTTOM_DIM, 60);
        n = settings_serialise(text, sizeof text);
        CHECK(n > 0 && !strstr(text, "top800") && has_line(text, "hud=top") && has_line(text, "bottom_fps=1") &&
                  has_line(text, "bottom_dim=60") && has_line(text, "# end"),
              "top800=%d saved: text\n%s", v8, text);
    }

    /* 8. Pictures from files of earlier versions and test builds, and from this one, read as boot reads them */
    {
        static const struct {
            const char *line;
            int want; /* -1: no line, config.txt's value */
        } old[] = {{"bottom_bg=2\n", 1}, {"bottom_bg=froggy\n", 1}, {"bottom_bg=Froggy\n", 1}, {"bottom_bg=normal\n", 1},
                   {"bottom_bg=1\n", 1}, {"bottom_bg=0\n", 0}, {"", -1}};
        CHECK(settings_min(SK_BOTTOM_BG) == 0 && settings_max(SK_BOTTOM_BG) == 1 && !settings_valid(SK_BOTTOM_BG, 2),
              "Pictures: not 0 or 1");
        CHECK(src_lines("source/platform/3ds/hwsys.c", PICTURES_LINE) == 1 &&
                  src_lines("source/platform/3ds/hwsys.c", "g_cfg.bottom_bg = 1;") == 1 &&
                  src_lines("source/platform/3ds/hwsys.c", "g_cfg.bottom_bg = ") == 2,
              "Pictures: hwsys.c's line for the key is not the one checked here, or the default is not On");
        CHECK(src_lines("source/platform/3ds/warpmenu.c", "{G_HUD, SK_BOTTOM_BG, \"Pictures\", OPT(o_on_off),") == 1,
              "Pictures: the Menu's row does not offer On and Off");
        /* no row in the Menu, so config.txt is the only way back for a console on which 800 dots or 3D go wrong */
        CHECK(src_lines("source/platform/3ds/hwsys.c", "if (!strcmp(v, \"0\") || !strcmp(v, \"1\")) g_cfg.top800 = x;") == 1,
              "top800: hwsys.c does not take 0 and 1 from config.txt");
        CHECK(src_lines("source/platform/3ds/hwsys.c", "if (!strcmp(v, \"0\") || !strcmp(v, \"1\")) g_cfg.stereo = x;") == 1,
              "stereo: hwsys.c does not take 0 and 1 from config.txt");
        /* a chip that does not take that vertex layout stops at the first picture: off until a console has drawn with it
         * (docs/CONSOLE_TESTING.md "The first pictures drawn by index"). Whoever turns it on names the run here */
        CHECK(src_lines("source/platform/3ds/hw.h", "#define HW_CFG_STRIPIDX 0") == 1, "stripidx: hw.h's default is not off");
        for (size_t o = 0; o < sizeof old / sizeof *old; o++)
            for (int cfg = 0; cfg < 2; cfg++) { /* config.txt's value (without its line: 1) */
                settings_model_clear();
                for (int i = 0; i < SK_COUNT; i++) settings_model_config(i, settings_min(i));
                settings_model_config(SK_BOTTOM_BG, cfg);
                char t[128];
                snprintf(t, sizeof t, "hud=top\n%s# end\n", old[o].line);
                const int k = parse_text(t, p, SETTINGS_PAIRS_MAX, &nlong, buf, sizeof buf);
                CHECK(k == 1 + (old[o].want >= 0) && nlong == 0, "Pictures: \"%s\": %d pairs", t, k);
                for (int j = 0; j < k; j++)
                    settings_model_hold(p[j].id, p[j].id == SK_BOTTOM_BG ? pictures_val(p[j].value) : 1);
                settings_model_launch();
                const int want = old[o].want >= 0 ? old[o].want : cfg;
                CHECK(settings_value(SK_BOTTOM_BG) == want && settings_is_set(SK_BOTTOM_BG) == (old[o].want >= 0) &&
                          settings_count_changed_now() == 0,
                      "Pictures: \"%s\" gives %d (%d changed)", t, settings_value(SK_BOTTOM_BG),
                      settings_count_changed_now());
                settings_set(SK_BOTTOM_DIM, 60); /* a change in the menu: its close saves the file */
                n = settings_serialise(text, sizeof text);
                CHECK(n > 0 && (old[o].want < 0 ? !strstr(text, "bottom_bg=")
                                                : has_line(text, want ? "bottom_bg=1" : "bottom_bg=0")) &&
                          has_line(text, "hud=top") && has_line(text, "bottom_dim=60"),
                      "Pictures: \"%s\" saved: text\n%s", t, text);
            }
    }

    settings_model_clear();
    CHECK(!settings_dirty() && settings_count_set() == 0 && settings_count_changed_now() == 0, "clear");

    printf("settings_check: %d checks, %d failed (whitelist of %d keys, words, 2000 round trips, the end line, junk, "
           "the model, three kinds of old files)\n",
           g_checks, g_fail, SK_COUNT);
    return g_fail ? 1 : 0;
}

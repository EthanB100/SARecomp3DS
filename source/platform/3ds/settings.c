/* The play app's settings file, settings.txt (settings.h). The first half needs no 3DS call, so that
 * tests/settings_check.c can compile it with -DSETTINGS_NO_3DS; the second half (the SD card, the HwConfig
 * fields, the boot log line) is the play app's only. Nothing of it is in the hardware test or the benchmark builds
 * (LOG_ALWAYS), which never read or write the file. */
#include <stdio.h>
#include <string.h>

#ifndef SETTINGS_NO_3DS
#include "hw.h"
#endif
#include "settings.h"

#if defined(SETTINGS_NO_3DS) || SETTINGS_ON

/* ---- the table ---- */

static const char *const w_bool[] = {"0", "1"};
static const char *const w_ssaa[] = {"auto", "0", "1"};
static const char *const w_aspect[] = {"4:3", "stretch"};
static const char *const w_hud[] = {"bottom", "top", "off"};
static const char *const w_gauge[] = {"corner", "center"};
static const char *const w_clock[] = {"emulated", "real"};
static const char *const w_video[] = {"60", "50"}; /* the game's 60 Hz and 50 Hz modes (hw.h video) */
static const char *const w_sound[] = {"stereo", "mono"};

/* words NULL: a number min..max. The words are ones config.txt's value parser takes (hwsys.c cfg_key), value = min +
 * the word's index. */
typedef struct SKey {
    const char *name;
    short min, max, step;
    const char *const *words;
    int apply; /* SETTINGS_APPLY_* (settings.h): every key has one */
} SKey;
#define A_LIVE SETTINGS_APPLY_LIVE
#define A_CLOSE SETTINGS_APPLY_CLOSE
#define A_NEXT SETTINGS_APPLY_NEXT
#define A_LIVEIF SETTINGS_APPLY_LIVEIF
static const SKey k_keys[SK_COUNT] = {
    [SK_ASPECT] = {"aspect", 0, 1, 1, w_aspect, A_NEXT},
    [SK_SSAA] = {"ssaa", -1, 1, 1, w_ssaa, A_NEXT},
    [SK_TEXT_FILTER] = {"text_filter", 0, 1, 1, w_bool, A_LIVE},
    [SK_MIPS] = {"mips", 0, 1, 1, w_bool, A_NEXT},
    [SK_HUD] = {"hud", 0, 2, 1, w_hud, A_LIVE},
    [SK_HUD_GAUGE] = {"hud_gauge", 0, 1, 1, w_gauge, A_CLOSE},
    [SK_BOTTOM_BG] = {"bottom_bg", 0, 1, 1, w_bool, A_LIVEIF},
    [SK_BOTTOM_DIM] = {"bottom_dim", 10, 100, 10, NULL, A_LIVE},
    [SK_BOTTOM_PROGRESS] = {"bottom_progress", 0, 1, 1, w_bool, A_LIVEIF},
    [SK_BOTTOM_NAMES] = {"bottom_names", 0, 1, 1, w_bool, A_LIVEIF},
    [SK_BOTTOM_RINGS] = {"bottom_rings", 0, 1, 1, w_bool, A_LIVE},
    [SK_AUDIO_GAIN_DB] = {"audio_gain_db", 0, 12, 1, NULL, A_LIVE},
    [SK_BUTTONS] = {"buttons", 0, 1, 1, w_bool, A_LIVE},
    [SK_LOG] = {"log", 0, 1, 1, w_bool, A_NEXT},
    [SK_RECORD] = {"record", 0, 1, 1, w_bool, A_NEXT},
    [SK_AUDIO_CLOCK] = {"audio_clock", 0, 1, 1, w_clock, A_NEXT},
    [SK_BOTTOM_FPS] = {"bottom_fps", 0, 1, 1, w_bool, A_LIVE},
    [SK_KEEP_SPEED] = {"keep_speed", 0, 1, 1, w_bool, A_LIVE},
    [SK_TAILS_FOLLOWS] = {"tails_follows", 0, 1, 1, w_bool, A_LIVE},
    [SK_BOSS_RINGS] = {"boss_rings", 0, 1, 1, w_bool, A_LIVE},
    [SK_VIDEO] = {"video", 0, 1, 1, w_video, A_NEXT},
    [SK_UPDATE_CHECK] = {"update_check", 0, 1, 1, w_bool, A_NEXT},
    [SK_SOUND_OUTPUT] = {"sound_output", 0, 1, 1, w_sound, A_LIVE},
    [SK_STEREO_STRONG] = {"stereo_strong", 0, 1, 1, w_bool, A_LIVE},
};

static int ok_id(int id) { return id >= 0 && id < SK_COUNT; }
int settings_apply(int id) { return ok_id(id) ? k_keys[id].apply : SETTINGS_APPLY_NONE; }

/* ASCII, any case (no strcasecmp: the PC test's C runtime may not have it) */
static int same_key(const char *a, const char *b) {
    for (;; a++, b++) {
        int c = (unsigned char)*a, d = (unsigned char)*b;
        if (c >= 'A' && c <= 'Z') c += 32;
        if (d >= 'A' && d <= 'Z') d += 32;
        if (c != d) return 0;
        if (!c) return 1;
    }
}

int settings_key_id(const char *key) {
    for (int i = 0; i < SK_COUNT; i++)
        if (same_key(key, k_keys[i].name)) return i;
    return -1;
}
const char *settings_key_name(int id) { return ok_id(id) ? k_keys[id].name : NULL; }
int settings_min(int id) { return ok_id(id) ? k_keys[id].min : 0; }
int settings_max(int id) { return ok_id(id) ? k_keys[id].max : 0; }
int settings_step(int id) { return ok_id(id) ? k_keys[id].step : 1; }
int settings_valid(int id, int v) { return ok_id(id) && v >= k_keys[id].min && v <= k_keys[id].max; }

const char *settings_word(int id, int v, char *buf, int cap) {
    if (cap <= 0) return buf;
    if (settings_valid(id, v) && k_keys[id].words) snprintf(buf, (size_t)cap, "%s", k_keys[id].words[v - k_keys[id].min]);
    else snprintf(buf, (size_t)cap, "%d", v);
    return buf;
}

/* ---- the file's text ---- */

static int blank(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

int settings_complete(const char *buf, int len) {
    int e = len;
    while (e > 0 && blank(buf[e - 1])) e--;
    int s = e;
    while (s > 0 && buf[s - 1] != '\n') s--;
    while (s < e && (buf[s] == ' ' || buf[s] == '\t')) s++;
    return e - s == 5 && !memcmp(buf + s, "# end", 5);
}

int settings_parse(char *buf, int len, SettingsPair *out, int max, int *nlong) {
    if (nlong) *nlong = 0;
    if (len < 0 || !settings_complete(buf, len)) return SETTINGS_INCOMPLETE;
    buf[len] = 0;
    char *p = buf, *end = buf + len;
    int n = 0, first = 1;
    while (p < end) {
        char *le = memchr(p, '\n', (size_t)(end - p));
        if (!le) le = end;
        *le = 0;
        char *s = p;
        p = le + 1;
        if (le - s > SETTINGS_LINE_MAX) { /* never parsed in pieces */
            if (nlong) (*nlong)++;
            first = 0;
            continue;
        }
        if (first && (unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF) s += 3;
        first = 0;
        char *h = strchr(s, '#');
        if (h) *h = 0;
        char *eq = strchr(s, '=');
        if (!eq) continue;
        *eq = 0;
        char *k = s, *v = eq + 1;
        while (*k == ' ' || *k == '\t') k++;
        for (char *e = k + strlen(k); e > k && blank(e[-1]); e--) e[-1] = 0;
        while (*v == ' ' || *v == '\t') v++;
        for (char *e = v + strlen(v); e > v && blank(e[-1]); e--) e[-1] = 0;
        if (!*k || n >= max) continue;
        out[n].id = settings_key_id(k);
        out[n].key = k;
        out[n].value = v;
        n++;
    }
    return n;
}

/* ---- the "set here" model ---- */

static int s_set[SK_COUNT], s_val[SK_COUNT], s_cfg[SK_COUNT], s_boot[SK_COUNT], s_dirty;
static int s_launch[SK_COUNT]; /* the wanted values this launch started with (settings_model_launch) */

static const char k_head[] =
    "# Written by the menu's Settings (hold SELECT). These lines win over config.txt.\n"
    "# sound_output is Sound Output in the game's own Options.\n"
    "# To go back: Reset in the menu's Settings, or delete this file.\n"
    "# Keep \"# end\" as the last line: without it the whole file is ignored.\n";

int settings_serialise(char *buf, int cap) {
    int n = (int)sizeof k_head - 1;
    if (cap <= n) return -1;
    memcpy(buf, k_head, (size_t)n);
    for (int i = 0; i < SK_COUNT; i++) {
        if (!s_set[i]) continue;
        char w[16];
        int m = snprintf(buf + n, (size_t)(cap - n), "%s=%s\n", k_keys[i].name, settings_word(i, s_val[i], w, sizeof w));
        if (m < 0 || m >= cap - n) return -1;
        n += m;
    }
    if (cap - n <= 6) return -1;
    memcpy(buf + n, "# end\n", 7);
    return n + 6;
}

void settings_model_clear(void) {
    memset(s_set, 0, sizeof s_set);
    memset(s_val, 0, sizeof s_val);
    memset(s_cfg, 0, sizeof s_cfg);
    memset(s_boot, 0, sizeof s_boot);
    memset(s_launch, 0, sizeof s_launch);
    s_dirty = 0;
}
/* the value a launch mark compares, as the rows show it: the log the next start gets (the file's answer, else what
 * this session runs with) and the recording's on/off */
static int mark_value(int i) {
    if (i == SK_LOG && !s_set[i]) return s_boot[i];
    if (i == SK_RECORD) return settings_value(i) == 1;
    return settings_value(i);
}
void settings_model_launch(void) {
    for (int i = 0; i < SK_COUNT; i++) s_launch[i] = settings_value(i);
    s_launch[SK_LOG] = mark_value(SK_LOG);
    s_launch[SK_RECORD] = mark_value(SK_RECORD);
}
void settings_model_config(int id, int v) { if (ok_id(id)) s_cfg[id] = v; }
void settings_model_boot(int id, int v) { if (ok_id(id)) s_boot[id] = v; }
void settings_model_hold(int id, int v) {
    if (!ok_id(id)) return;
    s_set[id] = 1;
    s_val[id] = v;
}
int settings_is_set(int id) { return ok_id(id) && s_set[id]; }
int settings_value(int id) { return !ok_id(id) ? 0 : s_set[id] ? s_val[id] : s_cfg[id]; }
int settings_config_value(int id) { return ok_id(id) ? s_cfg[id] : 0; }
int settings_boot_value(int id) { return ok_id(id) ? s_boot[id] : 0; }
int settings_differs(int id) { return ok_id(id) && s_set[id] && s_val[id] != s_cfg[id]; }
int settings_dirty(void) { return s_dirty; }

int settings_changed_now(int id) { return ok_id(id) && mark_value(id) != s_launch[id]; }
int settings_launch_value(int id) { return ok_id(id) ? s_launch[id] : 0; }
void settings_marks_settle(int (*waits)(int id)) {
    for (int i = 0; i < SK_COUNT; i++) {
        const int a = k_keys[i].apply;
        if (a == SETTINGS_APPLY_LIVE || a == SETTINGS_APPLY_CLOSE ||
            (a == SETTINGS_APPLY_LIVEIF && (settings_value(i) == 0 || !waits || !waits(i))))
            s_launch[i] = mark_value(i);
    }
}

int settings_count_differs(void) {
    int n = 0;
    for (int i = 0; i < SK_COUNT; i++) n += settings_differs(i);
    return n;
}
int settings_count_changed_now(void) {
    int n = 0;
    for (int i = 0; i < SK_COUNT; i++) n += settings_changed_now(i);
    return n;
}
int settings_count_set(void) {
    int n = 0;
    for (int i = 0; i < SK_COUNT; i++) n += s_set[i];
    return n;
}
/* what the Menu's Reset leaves: the log choice is the player's consent, Sound Output is the game's own page */
static int reset_keeps(int id) { return id == SK_LOG || id == SK_SOUND_OUTPUT; }
int settings_count_resettable(void) {
    int n = 0;
    for (int i = 0; i < SK_COUNT; i++) n += s_set[i] && !reset_keeps(i);
    return n;
}

void settings_unset(int id) {
    if (!ok_id(id) || !s_set[id]) return;
    s_set[id] = 0;
    s_dirty = 1;
}

/* the model only: no "same as config.txt" rule (log, record and audio_clock keep their lines) */
static void hold(int id, int v) {
    if (s_set[id] && s_val[id] == v) return;
    s_set[id] = 1;
    s_val[id] = v;
    s_dirty = 1;
}

int settings_set(int id, int v) {
    if (!settings_valid(id, v)) return -1;
    if (id != SK_LOG && id != SK_RECORD && id != SK_AUDIO_CLOCK && v == s_cfg[id]) settings_unset(id);
    else hold(id, v);
    return 0;
}

int settings_recording(void) { return settings_value(SK_RECORD) == 1; }

void settings_set_recording(int on) {
    if (on) {
        hold(SK_RECORD, 1);
        hold(SK_AUDIO_CLOCK, 0); /* emulated: a recording on the real clock does not replay (docs/CONFIG.md) */
    } else {
        settings_unset(SK_RECORD);
        settings_unset(SK_AUDIO_CLOCK);
        if (s_cfg[SK_RECORD] == 1) hold(SK_RECORD, 0);
    }
}

int settings_set_log(int on) {
    hold(SK_LOG, on ? 1 : 0);
    if (on || !settings_recording()) return 0;
    settings_set_recording(0); /* the recording lives in the log: it never waits, hidden, for the log to come back */
    return 1;
}

int settings_model_log_off(void) {
    if (!s_set[SK_LOG] || s_val[SK_LOG] || !s_set[SK_RECORD] || s_val[SK_RECORD] != 1) return 0;
    /* record=1 does nothing under log=0, but would come back with a later Session log On: the row's own Off rule */
    settings_set_recording(0);
    return 1;
}

void settings_reset_all(void) {
    for (int i = 0; i < SK_COUNT; i++)
        if (!reset_keeps(i)) settings_unset(i);
}

/* ---- the 3DS half ---- */
#ifndef SETTINGS_NO_3DS

#define SET_TXT APP_DIR "/settings.txt"
#define SET_TMP APP_DIR "/settings.tmp"

int settings_cfg_get(const HwConfig *c, int id) {
    switch (id) {
    case SK_ASPECT: return c->aspect;
    case SK_SSAA: return c->ssaa;
    case SK_TEXT_FILTER: return c->text_filter;
    case SK_MIPS: return c->mips;
    case SK_HUD: return c->hud;
    case SK_HUD_GAUGE: return c->hud_gauge;
    case SK_BOTTOM_BG: return c->bottom_bg;
    case SK_BOTTOM_DIM: return c->bottom_dim;
    case SK_BOTTOM_PROGRESS: return c->bottom_progress;
    case SK_BOTTOM_NAMES: return c->bottom_names;
    case SK_BOTTOM_RINGS: return c->bottom_rings;
    case SK_AUDIO_GAIN_DB: return c->audio_gain_db;
    case SK_BUTTONS: return c->buttons;
    case SK_LOG: return c->log;
    case SK_RECORD: return c->record;
    case SK_AUDIO_CLOCK: return c->fast_audio_clock;
    case SK_BOTTOM_FPS: return c->bottom_fps;
    case SK_KEEP_SPEED: return c->keep_speed;
    case SK_TAILS_FOLLOWS: return c->tails_follows;
    case SK_BOSS_RINGS: return c->boss_rings;
    case SK_VIDEO: return c->video == 50;
    case SK_UPDATE_CHECK: return c->update_check;
    case SK_SOUND_OUTPUT: return c->sound_output;
    case SK_STEREO_STRONG: return c->stereo_strong;
    }
    return 0;
}

/* The SD card through its own archive handle (raw FS calls, as vmu_sd.c and hwlog.c: stdio does not commit) */
static FS_Archive s_arch;
static int s_arch_open;
static Result s_arch_rc;
static int sd_arch(void) {
    if (!s_arch_open) {
        s_arch_rc = FSUSER_OpenArchive(&s_arch, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""));
        s_arch_open = R_SUCCEEDED(s_arch_rc);
    }
    return s_arch_open;
}
static int fs_notfound(Result rc) { return R_MODULE(rc) == RM_FS && R_SUMMARY(rc) == RS_NOTFOUND; }

/* A whole small file: its length, -1 not found, -2 cannot be read (*rc), -3 larger than cap - 1 bytes. */
static int sd_read(const char *path, char *buf, int cap, Result *rc) {
    Handle fh;
    *rc = FSUSER_OpenFile(&fh, s_arch, fsMakePath(PATH_ASCII, path), FS_OPEN_READ, 0);
    if (R_FAILED(*rc)) return fs_notfound(*rc) ? -1 : -2;
    u64 size = 0;
    u32 got = 0;
    int r;
    *rc = FSFILE_GetSize(fh, &size);
    if (R_FAILED(*rc)) r = -2;
    else if (size > (u64)(cap - 1)) r = -3;
    else if (R_FAILED(*rc = FSFILE_Read(fh, &got, 0, buf, (u32)size)) || got != (u32)size) r = -2;
    else r = (int)got;
    FSFILE_Close(fh);
    if (r >= 0) buf[r] = 0;
    return r;
}

/* ---- boot ---- */

/* What boot found: no settings.txt; one read and used; one there but not used (no "# end" last line, or too large:
 * the answer in it cannot be read, so the question comes again and the first save keeps it as settings.old); one
 * that could not be read (or, without it, a settings.tmp that could not be read), or no SD card archive (the file
 * may hold the answer: no question, and nothing replaces it this session). */
enum { ST_NONE, ST_READ, ST_INCOMPLETE, ST_TOOBIG, ST_ERROR, ST_NOSD };
/* s_tmp: what boot did with a settings.tmp (1 renamed to settings.txt, 2 ignored: incomplete, 3 used but not
 * renamed, 4 deleted: a leftover beside settings.txt, 5 cannot be read without a settings.txt: ST_ERROR);
 * s_kept_old: 1 a save has just kept the unused settings.txt as settings.old (its log line is due), 2 logged */
static int s_state = ST_NONE, s_tmp, s_nlong, s_log_src, s_record_line = -1, s_kept_old;
static Result s_rc, s_tmp_rc;
static char s_ignored[96], s_refused[96];

static void list_add(char *list, size_t cap, const char *k) {
    size_t n = strlen(list), lk = strlen(k);
    if (n + 1 + lk >= cap) return; /* entries that do not fit are left out */
    list[n] = ' ';
    memcpy(list + n + 1, k, lk + 1);
}

void settings_boot_note(int what, const char *key, int n) {
    if (what == SN_IGNORED) list_add(s_ignored, sizeof s_ignored, key);
    else if (what == SN_REFUSED) list_add(s_refused, sizeof s_refused, key);
    else if (what == SN_LONG) s_nlong += n;
}

int settings_boot_read(char *buf, int cap) {
    if (!sd_arch()) {
        s_state = ST_NOSD;
        return -1;
    }
    int n = sd_read(SET_TXT, buf, cap, &s_rc);
    if (n == -1) {
        /* a save cut short between the delete and the rename: a complete settings.tmp takes its place */
        int t = sd_read(SET_TMP, buf, cap, &s_tmp_rc);
        if (t >= 0 && settings_complete(buf, t)) {
            s_tmp_rc = FSUSER_RenameFile(s_arch, fsMakePath(PATH_ASCII, SET_TMP), s_arch, fsMakePath(PATH_ASCII, SET_TXT));
            s_tmp = R_SUCCEEDED(s_tmp_rc) ? 1 : 3; /* 3: used from settings.tmp all the same */
            n = t;
        } else if (t >= 0 || t == -3) s_tmp = 2; /* incomplete: left alone, the next save replaces it */
        else if (t == -2) { /* it may be the only copy: no question, saves refused, nothing deletes it */
            s_tmp = 5;
            n = -2;
            s_rc = s_tmp_rc;
        }
    } else if (n >= 0 || n == -3) {
        /* settings.txt is there: a settings.tmp beside it is a save that never replaced it (the app's own file, never
         * to be taken for settings.txt later) */
        if (R_SUCCEEDED(FSUSER_DeleteFile(s_arch, fsMakePath(PATH_ASCII, SET_TMP)))) s_tmp = 4;
    }
    if (n == -1) s_state = ST_NONE;
    else if (n == -2) s_state = ST_ERROR;
    else if (n == -3) s_state = ST_TOOBIG;
    else if (!settings_complete(buf, n)) s_state = ST_INCOMPLETE;
    else {
        s_state = ST_READ;
        return n;
    }
    return -1;
}

void settings_boot_done(int log_src, int record_line) {
    s_log_src = log_src;
    s_record_line = record_line;
    s_dirty = 0;
    settings_model_launch(); /* the menu's marks count from here: a fresh start shows none */
}

void settings_boot_log(void) {
    static const char *const src[3] = {"none", "config.txt", "settings.txt"};
    const char *ls = src[s_log_src >= 0 && s_log_src <= 2 ? s_log_src : 0];
    char line[SETTINGS_LOG_LINE]; /* every key with its config.txt value (settings.h; tests/settings_check.c) */
    int n = 0;
    switch (s_state) {
    case ST_READ:
        n = snprintf(line, sizeof line, "sys: settings file settings.txt keys %d:", settings_count_set());
        for (int i = 0; i < SK_COUNT && n > 0 && n < (int)sizeof line; i++) {
            if (!s_set[i]) continue;
            char a[16], b[16], piece[96];
            /* config.txt's value outside the table (audio_clock without a line: -1) is the build's default */
            int k = snprintf(piece, sizeof piece, " %s=%s(config %s)", k_keys[i].name,
                             settings_word(i, s_val[i], a, sizeof a),
                             settings_valid(i, s_cfg[i]) ? settings_word(i, s_cfg[i], b, sizeof b) : "default");
            if (k < 0 || k >= (int)sizeof piece) continue;
            if (n + k > SETTINGS_LOG_CHUNK) { /* the log cuts a line at HWLOG_LINE_MAX: go on in a second line */
                hwlog_printf("%.*s\n", n, line);
                n = snprintf(line, sizeof line, "sys: settings file settings.txt keys (continued):");
            }
            n += snprintf(line + n, sizeof line - (size_t)n, "%s", piece);
        }
        break;
    case ST_NONE: n = snprintf(line, sizeof line, "sys: settings file none"); break;
    case ST_INCOMPLETE:
        n = snprintf(line, sizeof line, "sys: settings file settings.txt ignored: no '# end' line (incomplete)");
        break;
    case ST_TOOBIG:
        n = snprintf(line, sizeof line, "sys: settings file settings.txt ignored: larger than %d bytes",
                     SETTINGS_FILE_MAX - 1);
        break;
    case ST_ERROR:
        if (s_tmp == 5)
            n = snprintf(line, sizeof line,
                         "sys: settings file settings.txt none, settings.tmp of a save cut short cannot be "
                         "read: rc %08lX (not replaced)", (unsigned long)s_rc);
        else
            n = snprintf(line, sizeof line, "sys: settings file settings.txt cannot be read: rc %08lX (not replaced)",
                         (unsigned long)s_rc);
        break;
    default:
        n = snprintf(line, sizeof line, "sys: settings file: the SD card cannot be opened: rc %08lX", (unsigned long)s_arch_rc);
        break;
    }
    if (n < 0 || n >= (int)sizeof line) n = (int)sizeof line - 1;
    hwlog_printf("%.*s; log= line in %s\n", n, line, ls);
    if (s_tmp == 1) hwlog_printf("sys: settings file settings.tmp of a save cut short renamed to settings.txt\n");
    if (s_tmp == 2) hwlog_printf("sys: settings file settings.tmp ignored: incomplete (a save cut short)\n");
    if (s_tmp == 3)
        hwlog_printf("sys: settings file settings.tmp used, but not renamed: rc %08lX\n", (unsigned long)s_tmp_rc);
    if (s_tmp == 4) hwlog_printf("sys: settings file settings.tmp deleted: a save that never replaced settings.txt\n");
    if (s_ignored[0]) hwlog_printf("sys: settings file keys ignored:%s (it holds only the menu's keys)\n", s_ignored);
    if (s_refused[0]) hwlog_printf("sys: settings file values refused:%s\n", s_refused);
    if (s_nlong) hwlog_printf("sys: settings file %d lines longer than %d characters ignored\n", s_nlong, SETTINGS_LINE_MAX);
}

int settings_question_due(void) {
    /* a file that could not be read may hold the answer */
    return s_state != ST_ERROR && s_state != ST_NOSD && s_log_src == 0 && s_record_line != 1;
}

int settings_file_state(void) {
    if (s_state == ST_INCOMPLETE || s_state == ST_TOOBIG) return SF_UNUSED;
    if (s_state == ST_ERROR || s_state == ST_NOSD) return SF_UNREAD;
    return SF_OK;
}

/* ---- saving ---- */

#define SET_OLD APP_DIR "/settings.old"

static char s_text[SETTINGS_FILE_MAX], s_back[SETTINGS_FILE_MAX];
static const char *s_step; /* the step a save failed at, for its log line */
static int s_tmp_left;     /* the last save failed at the rename: its complete settings.tmp is on the card */

/* A failure after settings.tmp was made and before the rename: the tmp goes (best effort), so that it is never taken
 * for settings.txt at a later boot. Returns r. */
static int drop_tmp(FS_Path tmp, int r) {
    FSUSER_DeleteFile(s_arch, tmp);
    return r;
}

/* The boot's recovery, before a save starts a new settings.tmp: settings.txt missing and a complete settings.tmp
 * there (a save cut short, or a boot whose rename failed) becomes settings.txt first, so that a retry never deletes
 * the only copy. A settings.tmp that cannot be read there may be that copy: the save is refused (never deleted).
 * 0 go on, else SETTINGS_RC_UNREAD or the FS result. */
static int save_recover(FS_Path tmp, FS_Path txt) {
    Result rc;
    if (sd_read(SET_TXT, s_back, sizeof s_back, &rc) != -1) return 0; /* there (or unreadable: left alone) */
    int t = sd_read(SET_TMP, s_back, sizeof s_back, &rc);
    if (t == -2) return SETTINGS_RC_UNREAD;
    if (t < 0 || !settings_complete(s_back, t)) return 0;
    rc = FSUSER_RenameFile(s_arch, tmp, s_arch, txt);
    return R_FAILED(rc) ? (int)rc : 0;
}

/* The vmu_sd.c pattern: settings.tmp written in one flushed write and read back, then settings.txt deleted (or, if
 * boot did not use it, kept as settings.old) and settings.tmp renamed (FAT has no atomic replace). What a failure
 * leaves: before the delete, settings.txt as it was and no settings.tmp; at the rename, no settings.txt and the
 * complete settings.tmp, which the next save or boot renames (s_tmp_left). A settings.txt boot could not read, or a
 * settings.tmp that cannot be read while settings.txt is missing, is never replaced or deleted. 0 ok, else
 * SETTINGS_RC_* or the FS result. */
static int save_steps(int n) {
    FS_Path tmp = fsMakePath(PATH_ASCII, SET_TMP), txt = fsMakePath(PATH_ASCII, SET_TXT);
    Handle fh;
    u32 w = 0;
    Result rc;
    s_tmp_left = 0;
    s_step = "text";
    if (n < 0) return SETTINGS_RC_TOOBIG;
    /* past this the SD archive is open: boot opened it (settings_boot_read), and a failed open is ST_NOSD */
    s_step = "unread file";
    if (s_state == ST_ERROR || s_state == ST_NOSD) return SETTINGS_RC_UNREAD;
    s_step = "recover";
    int rr = save_recover(tmp, txt);
    if (rr) return rr;
    s_step = "delete tmp"; /* a stale copy: start from an empty file */
    rc = FSUSER_DeleteFile(s_arch, tmp);
    if (R_FAILED(rc) && !fs_notfound(rc)) return (int)rc;
    s_step = "create";
    rc = FSUSER_OpenFile(&fh, s_arch, tmp, FS_OPEN_WRITE | FS_OPEN_CREATE, 0);
    if (R_FAILED(rc)) return (int)rc;
    s_step = "write";
    rc = FSFILE_Write(fh, &w, 0, s_text, (u32)n, FS_WRITE_FLUSH);
    Result rc2 = FSFILE_Close(fh);
    if (R_FAILED(rc)) return drop_tmp(tmp, (int)rc);
    if (R_FAILED(rc2)) return drop_tmp(tmp, (int)rc2);
    if (w != (u32)n) return drop_tmp(tmp, SETTINGS_RC_VERIFY);
    s_step = "read back";
    int b = sd_read(SET_TMP, s_back, sizeof s_back, &rc);
    if (b < 0) return drop_tmp(tmp, R_FAILED(rc) ? (int)rc : SETTINGS_RC_VERIFY);
    if (b != n || memcmp(s_text, s_back, (size_t)n)) return drop_tmp(tmp, SETTINGS_RC_VERIFY);
    if (s_state == ST_INCOMPLETE || s_state == ST_TOOBIG) {
        /* boot did not use it (an edit, or damage): kept for the player, replacing an older settings.old */
        FS_Path old = fsMakePath(PATH_ASCII, SET_OLD);
        s_step = "delete old";
        rc = FSUSER_DeleteFile(s_arch, old);
        if (R_FAILED(rc) && !fs_notfound(rc)) return drop_tmp(tmp, (int)rc);
        s_step = "keep old";
        rc = FSUSER_RenameFile(s_arch, txt, s_arch, old);
        if (R_FAILED(rc) && !fs_notfound(rc)) return drop_tmp(tmp, (int)rc);
        s_state = ST_NONE; /* settings.txt is gone: a later save must not move this save's file over settings.old */
        if (R_SUCCEEDED(rc)) s_kept_old = 1;
    } else {
        s_step = "delete";
        rc = FSUSER_DeleteFile(s_arch, txt);
        if (R_FAILED(rc) && !fs_notfound(rc)) return drop_tmp(tmp, (int)rc);
    }
    s_step = "rename"; /* a failure here keeps settings.tmp: it is the only copy now */
    rc = FSUSER_RenameFile(s_arch, tmp, s_arch, txt);
    if (R_FAILED(rc)) {
        s_tmp_left = 1;
        return (int)rc;
    }
    s_state = ST_READ;
    return 0;
}

int settings_save(unsigned frame) {
    int n = settings_serialise(s_text, sizeof s_text), r = save_steps(n);
    if (s_kept_old == 1) {
        hwlog_printf("ui: frame %u settings file settings.txt (not used at the start) kept as settings.old\n", frame);
        s_kept_old = 2;
    }
    if (!r) {
        s_dirty = 0;
        hwlog_printf("ui: frame %u settings saved settings.txt keys %d bytes %d ok\n", frame, settings_count_set(), n);
    } else
        hwlog_printf("ui: frame %u settings saved settings.txt keys %d bytes %d FAILED rc %08lX at %s\n", frame,
                     settings_count_set(), n < 0 ? 0 : n, (unsigned long)(u32)r, s_step);
    return r;
}

int settings_store_answer(int on, unsigned frame) {
    int set0 = s_set[SK_LOG], val0 = s_val[SK_LOG], dirty0 = s_dirty;
    settings_set(SK_LOG, on ? 1 : 0);
    int r = settings_save(frame);
    /* failed at the rename: the complete settings.tmp holds the answer and the next boot or save renames it, so it
     * counts as stored; the dirty flag stays set, so the next menu close tries the rename again */
    if (r && s_tmp_left) return 0;
    if (r) { /* not saved: the model as it was, so the question comes again and no menu close saves it later */
        s_set[SK_LOG] = set0;
        s_val[SK_LOG] = val0;
        s_dirty = dirty0;
    }
    return r;
}

#endif /* !SETTINGS_NO_3DS */
#endif /* SETTINGS_NO_3DS || SETTINGS_ON */

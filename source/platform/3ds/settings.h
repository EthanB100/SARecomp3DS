/* The play app's settings file, sdmc:/3ds/sarecomp/settings.txt (settings.c): the keys the Menu's Settings pages
 * and the first-start question set, read at boot after config.txt (hwsys.c hw_config_load) so that they win over
 * it. Only the keys of the table below are taken from the file; any other key is ignored and named in the log,
 * and the next save drops it (so do the keys of earlier versions: hud_layout, skip_cutscenes, skip_movies, the
 * stereo, stereo_depth, stereo_pop and stereo_look of the separate 3D game of 0.2.0-3d and of test builds, and the
 * top800 of test builds: the 800-dot picture follows the 3D slider, it is no choice). The file
 * is written whole, from the main thread, inside the paused menu, or between two fields when the player changes Sound
 * Output in the game's own Options: settings.tmp, read back, settings.txt deleted, settings.tmp renamed. Its last
 * line is "# end"; a file without it is ignored (and kept as settings.old by the next save). config.txt is never
 * written.
 *
 * Two halves. The table, the "set here" model, the parse of a file held in memory and the writer of its text
 * need no 3DS call (tests/settings_check.c compiles settings.c with -DSETTINGS_NO_3DS). The SD card, the
 * HwConfig fields and the boot log line sit in the 3DS half. On the 3DS the file is compiled only where
 * SETTINGS_ON (hw.h): the play app, not its benchmark builds.
 * Values are the HwConfig encodings (hw.h): hud 0 bottom 1 top 2 off, aspect 1 stretch 0 4:3, audio_clock
 * 1 real 0 emulated (-1: config.txt has no line), ssaa -1 auto, and so on. */
#pragma once

enum {
    SK_ASPECT,
    SK_SSAA,
    SK_TEXT_FILTER,
    SK_MIPS,
    SK_HUD,
    SK_HUD_GAUGE,
    SK_BOTTOM_BG,
    SK_BOTTOM_DIM,
    SK_BOTTOM_PROGRESS,
    SK_BOTTOM_NAMES,
    SK_BOTTOM_RINGS,
    SK_AUDIO_GAIN_DB,
    SK_BUTTONS,
    SK_LOG,
    SK_RECORD,
    SK_AUDIO_CLOCK,
    SK_BOTTOM_FPS, /* the 17th (the file names keys, so the order is free) */
    SK_KEEP_SPEED, /* the 18th: "Keep game speed" (hw.h keep_speed) */
    SK_TAILS_FOLLOWS, /* the 19th: "Tails follows Sonic" (hw.h tails_follows) */
    SK_BOSS_RINGS, /* the 24th: "Reset rings at bosses" (hw.h boss_rings) */
    SK_VIDEO, /* the 20th: "Video mode" (hw.h video: 0 = 60, 1 = 50 here; the file's words are 60 and 50) */
    SK_UPDATE_CHECK, /* the 21st: "Check for updates" (hw.h update_check; update.c) */
    SK_SOUND_OUTPUT, /* the 22nd: Sound Output of the game's own Options (hw.h sound_output): no row in the Menu, whose
                      * Reset leaves it alone */
    SK_STEREO_STRONG, /* the 23rd: "Stronger 3D" (hw.h stereo_strong); its row only where this console can show 3D */
    SK_COUNT
};

/* settings_boot_log's line: every key set, each with its value and config.txt's ("default" when that is outside the
 * table), " key=value(config value)"; tests/settings_check.c checks that the longest possible line fits. The log
 * itself cuts a line at HWLOG_LINE_MAX (767), so a key that would take the line past SETTINGS_LOG_CHUNK starts a
 * second line ("keys (continued):"), leaving room for the ending "; log= line in settings.txt" (the separate 3D game's 25
 * keys of earlier versions needed it; a table that grows may again). */
#define SETTINGS_LOG_CHUNK 727
#define SETTINGS_LOG_LINE 704
#define SETTINGS_FILE_MAX 2048  /* the largest file read or written, in bytes (the full table needs about 400) */
#define SETTINGS_LINE_MAX 120   /* longer lines are skipped (and counted) */
#define SETTINGS_PAIRS_MAX 48   /* key lines kept per file; later ones are dropped */
#define SETTINGS_INCOMPLETE (-1) /* settings_parse: the last line that is not blank is not "# end" */

/* settings_save results besides 0 (ok) and a negative FS result code */
#define SETTINGS_RC_TOOBIG 1    /* the text does not fit SETTINGS_FILE_MAX (cannot happen with the table) */
#define SETTINGS_RC_VERIFY 2    /* settings.tmp read back differs, or has another size */
#define SETTINGS_RC_UNREAD 3    /* settings.txt (or, without it, settings.tmp) could not be read: never replaced */

/* ---- the table (no 3DS) ---- */
/* When a change of a key takes effect (the table's own column, so that the Menu's rows and the "N changed" marks
 * read it from one place; tests/settings_check.c fails a key without one): at once; when the Menu closes; at the
 * next start; at once when what On needs was made at boot, else On at the next start (Off always at once). */
enum { SETTINGS_APPLY_NONE, SETTINGS_APPLY_LIVE, SETTINGS_APPLY_CLOSE, SETTINGS_APPLY_NEXT, SETTINGS_APPLY_LIVEIF };
int settings_apply(int id);                  /* SETTINGS_APPLY_*; NONE for a bad id */
int settings_key_id(const char *key);        /* the id of a key name (any case), -1 if not in the table */
const char *settings_key_name(int id);       /* "hud", ...; NULL for a bad id */
int settings_min(int id);                    /* the values a key takes in the file: min..max */
int settings_max(int id);
/* the menu's step for a row without options (10 for bottom_dim, else 1) */
int settings_step(int id);
/* 1 if min <= v <= max */
int settings_valid(int id, int v);
/* The value in the parser's own words (hud=top, aspect=4:3, hud_gauge=center, bottom_dim=60, ...), for the file
 * and for the ui: lines. Returns buf. */
const char *settings_word(int id, int v, char *buf, int cap);

/* ---- the file's text (no 3DS) ---- */
typedef struct SettingsPair {
    int id;              /* -1: a key outside the table (ignored by the reader, named in the log) */
    const char *key;     /* points into the parsed buffer */
    const char *value;
} SettingsPair;
/* Parses a whole file held in buf[0..len) (cap at least len + 1: lines are cut in place). A UTF-8 BOM, blank
 * lines, comments ('#' to the end of the line) and lines without '=' are skipped as config.txt's reader does.
 * Returns the number of key lines put in out (at most max), or SETTINGS_INCOMPLETE. *nlong (may be NULL):
 * the lines longer than SETTINGS_LINE_MAX, skipped. */
int settings_parse(char *buf, int len, SettingsPair *out, int max, int *nlong);
int settings_complete(const char *buf, int len); /* 1 if the last line that is not blank is "# end" */
/* The file's text for the keys set here: a header comment, key=value lines in table order, "# end". Returns
 * the length (without the closing 0), or -1 if it does not fit. */
int settings_serialise(char *buf, int cap);

/* ---- the "set here" model (no 3DS) ---- */
void settings_model_clear(void);                  /* nothing set here, config and boot values 0 */
void settings_model_config(int id, int v);        /* config.txt's value (after config.txt alone) */
void settings_model_boot(int id, int v);          /* the value this session started with (after every file) */
void settings_model_hold(int id, int v);          /* the file holds id=v (boot: not dirty) */
int settings_is_set(int id);                      /* 1 if the file holds the key */
int settings_value(int id);                       /* the wanted value: the file's if set here, else config.txt's */
int settings_config_value(int id);                /* config.txt's value (hw.h's default when config.txt has no line) */
int settings_boot_value(int id);                  /* what this session runs with, for next-start rows */
int settings_differs(int id);                     /* set here and not config.txt's value (the help's "Default:") */
int settings_count_differs(void);                 /* keys that differ */
/* This launch's changes: the menu's gold values and "N changed" count only what was changed since the boot
 * (settings_boot_done takes the snapshot), never what settings.txt brought from an earlier launch. */
void settings_model_launch(void);                 /* the wanted values now are this launch's start */
int settings_changed_now(int id);                 /* the wanted value differs from the launch's start (log: the
                                                   * log the next start gets; record: on or off) */
int settings_launch_value(int id);                /* the launch's start (Supersampling's row compares its effect) */
int settings_count_changed_now(void);             /* keys changed this launch (the test's; the menu counts rows) */
/* The player leaves the Settings pages (back to the Menu's first page, or the Menu closes): a change already in
 * effect is no longer marked, one that waits for the next start stays marked until that start. By the table's apply
 * column: LIVE and CLOSE keys take their wanted value as their new start; NEXT keys never; LIVEIF keys when the
 * wanted value is Off or waits(id) is 0 (waits: On would wait for the next start; NULL: never waits). */
void settings_marks_settle(int (*waits)(int id));
int settings_count_set(void);                     /* keys set here, log included */
int settings_count_resettable(void);              /* keys Reset removes: Reset is disabled at 0 */
/* Sets a key (an invalid value is refused: -1, nothing changes; else 0). A value equal to config.txt's removes
 * the key, so that "set here" means "differs" and a later config.txt edit counts again; except log, which is
 * always kept (the player's answer), and record and audio_clock, which settings_set_recording handles. */
int settings_set(int id, int v);
void settings_unset(int id);                      /* back to config.txt's value */
int settings_recording(void);                     /* "Bug-report recording": 1 if the wanted record is 1 */
/* On: record=1 and audio_clock=emulated, together. Off: both lines removed; when config.txt itself has
 * record=1, record=0 is kept instead (the only way to turn it off from the menu). */
void settings_set_recording(int on);
/* The Session log row: log=on, kept as the player's answer. Off also turns the recording off
 * (settings_set_recording(0)): it never waits, hidden, for the log to come back. Returns 1 if it did. */
int settings_set_log(int on);
void settings_reset_all(void);                    /* Reset to config.txt: every key but log and sound_output removed */
/* Boot, after the file is read: a file holding log=0 and record=1 loses its recording (settings_set_recording(0),
 * the Session log row's Off rule), so that a later Session log On never brings back a recording nobody chose in the
 * menu; the next save writes the file without it. Returns 1 if it did. */
int settings_model_log_off(void);
int settings_dirty(void);                         /* changed since the boot or the last good save */

/* ---- the 3DS half (play app only; settings.c) ---- */
struct HwConfig;
int settings_cfg_get(const struct HwConfig *c, int id); /* a key's HwConfig field */
/* Boot (hwsys.c hw_config_load): recovers a complete settings.tmp left without settings.txt (or deletes a leftover
 * one beside settings.txt), then reads settings.txt into buf (cap bytes). Returns its length, or -1 when there is
 * none or it cannot be used (said by settings_boot_log). A settings.tmp that cannot be read without a settings.txt
 * counts as a settings.txt that cannot be read. */
int settings_boot_read(char *buf, int cap);
void settings_boot_note(int what, const char *key, int n); /* SN_*: what the reader did (for the log) */
enum { SN_IGNORED, SN_REFUSED, SN_LONG };
/* After every file and the log rules (hwsys.c fills the model first): log_src 0 nowhere, 1 config.txt,
 * 2 settings.txt; record_line -1 no record= line, else the last one's value. */
void settings_boot_done(int log_src, int record_line);
void settings_boot_log(void);                     /* the sys: settings file lines (hw_config_log) */
/* The config part of the first-start question's conditions: not a test build (LOG_ALWAYS), no log= line in
 * any file, no explicit record=1, and no settings.txt that could not be read (it may hold the answer). The menu
 * adds: the bottom UI is up, asked once a session. */
int settings_question_due(void);
/* settings.txt as boot found it, for the Settings page's help: SF_UNUSED there but not used (no "# end" last line,
 * or too large; the next save keeps it as settings.old), SF_UNREAD it could not be read (saves are refused) */
enum { SF_OK, SF_UNUSED, SF_UNREAD };
int settings_file_state(void);
/* Saves the file now (main thread, between two fields): 0 ok, else SETTINGS_RC_* or the FS result code. The values
 * stay for this session either way. After a failure: before the old settings.txt is deleted (or kept as
 * settings.old), it is as it was and the new settings.tmp is deleted; at the last step (the rename) settings.txt is
 * gone and the complete settings.tmp stays, which the next save or boot renames. Logs "ui: frame N settings
 * saved ...". */
int settings_save(unsigned frame);
/* The question's answer: log=on, saved at once. 0 when it is on the card: saved, or a save that failed at its last
 * step (the rename), whose complete settings.tmp the next boot or save renames (the change stays unsaved for the
 * session, so the next menu close tries again). Any other failure puts the model back as it was and returns the
 * code (the question comes again; no later menu close saves the answer). */
int settings_store_answer(int on, unsigned frame);

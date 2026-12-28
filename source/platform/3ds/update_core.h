/* The update check's pure core (update_core.c): no 3DS call, no network, no file. update.c (the worker thread and
 * the main thread's slot) feeds it bytes and prints what it returns; tests/update_check.c runs the same C on the PC,
 * and so does the PC tool build/host/update_verify.exe that the release routine runs on the published file.
 *
 * The manifest (frozen: every installed copy reads it for years; a later format goes to manifest-v2.txt beside it):
 *
 *   sarecomp3ds-update 1 release                      line 1: the channel word, inside the signed bytes
 *   seq 3                                             exactly one, 1 to 2^31-1; a lower one than seen is stale
 *   game sarecomp3ds 0.5.2 <size> <sha256> <path>     at most one line per name; only the app's own name is read
 *   game sarecomp3ds-3d 0.2.0 <size> <sha256> <path>  the retired 3D game: 0.2.0 for good
 *   point sarecomp3ds <text>                          what is new, a bullet point each (docs/design/update-notes.md)
 *   note sarecomp3ds <text>                           the longer list, behind the page's row "What's new" (since 0.5.1)
 *   end
 *   sig k1 <88 base64 characters>                     Ed25519 over every byte from line 1 through "end\n"
 *
 * ASCII 0x20-0x7E and "\n" only (a CR, a BOM, a NUL, a tab, a byte above 0x7E: unreadable), at most 4,096 bytes.
 * The signature is checked before anything inside the signed part is believed. Unknown line kinds and tokens after
 * a game line's version are ignored (room to grow). A version is N.N.N, each part 1 to 3 decimal digits, no leading
 * zero but a lone 0, compared part by part.
 *
 * Every function here bounds its reads by the length it is given and its writes by the capacity it is given; none
 * keeps state between calls. */
#pragma once

#include <stddef.h>
#include <stdint.h>

#define UPD_BODY_MAX 4096   /* the manifest's whole size, frozen */
#define UPD_STATE_MAX 1024  /* update.txt: two flavours' lines */
#define UPD_TEXT_MAX 512    /* every text of the page, the note, the Menu line, the help and its "Last check" line */
#define UPD_KEEP_SECONDS (14 * 24 * 60 * 60) /* a kept answer older than this (console clock) is not shown */
#define UPD_POINTS_MAX 4    /* "point" lines kept for the app's own name (later ones are ignored) */
#define UPD_POINT_MAX 56    /* bytes of one point's text (a longer point is ignored) */
#define UPD_NOTES_MAX 12    /* "note" lines kept for the app's own name (later ones are ignored) */
#define UPD_NOTE_MAX 110    /* bytes of one note's text (a longer note is ignored) */

/* the channel word of line 1: a release app reads only "release", a test build only "test", the key check only
 * "keycheck" */
enum { UPD_CH_RELEASE, UPD_CH_TEST, UPD_CH_KEYCHECK, UPD_CH_COUNT };
/* the two flavours: their names in the manifest and in update.txt */
enum { UPD_FL_NORMAL, UPD_FL_3D, UPD_FL_COUNT };

typedef struct UpdVersion {
    uint16_t p[3]; /* major, minor, patch: 0..999 each */
} UpdVersion;

typedef struct UpdKeys {
    uint8_t key[2][32]; /* k1, k2 */
    uint8_t set[2];     /* 0: all zero in update_source.h, never accepted */
} UpdKeys;

/* upd_read's answer */
typedef enum UpdReadErr {
    UPD_READ_OK = 0,
    UPD_READ_EMPTY,   /* no byte */
    UPD_READ_SIZE,    /* more than UPD_BODY_MAX bytes */
    UPD_READ_BYTES,   /* a byte that is not 0x20-0x7E or "\n" (CR, BOM, NUL, tab, UTF-8) */
    UPD_READ_LAYOUT,  /* no "end" line, or the sig line is not right after it and last, or not "sig kN <base64>" */
    UPD_READ_KEY,     /* a key name that is not k1 or k2, or a key that is not set in this build */
    UPD_READ_SIG,     /* the signature does not verify */
    UPD_READ_CHANNEL, /* line 1 is not "sarecomp3ds-update 1 <the expected channel>" */
    UPD_READ_BODY,    /* inside the signed part: seq missing, twice or out of range; a game line short; a name twice;
                         the app's own version malformed */
    UPD_READ_COUNT
} UpdReadErr;

/* The file a game line names (its tokens after the version: size, sha256, path; update_dl.h). ok = 0 when they are
 * missing or not well formed: the check still reads the version (a later format may write them otherwise), only the
 * second step, the download, is not offered. */
typedef struct UpdFile {
    int ok;
    uint32_t size;      /* bytes, 1..UPD_DL_SIZE_MAX */
    uint8_t sha[32];    /* SHA-256 of the whole file */
    char path[128];     /* "TAG/FILE" under UPD_DOWNLOAD_PREFIX (upd_dl_path_ok) */
} UpdFile;

typedef struct UpdManifest {
    int key;          /* 1 or 2: the key that signed it */
    int32_t seq;      /* 1..2^31-1 */
    int has_game;     /* the app's own name has a line */
    UpdVersion version;
    UpdFile file;     /* its file (with has_game) */
    int npoints;      /* the app's own "point" lines, in the file's order: what the new version changes */
    char point[UPD_POINTS_MAX][UPD_POINT_MAX + 1];
    int nnotes;       /* the app's own "note" lines, in the file's order: the longer list of the same */
    char note[UPD_NOTES_MAX][UPD_NOTE_MAX + 1];
} UpdManifest;

/* What the check found, for the log, the Settings line and the decisions. */
typedef enum UpdResult {
    UPD_R_NONE = 0,   /* still running (or never started) */
    UPD_R_CURRENT,    /* the manifest names no newer version for this flavour */
    UPD_R_NEWER,      /* it names a newer one */
    UPD_R_OFFLINE,    /* the console was not online within 10 s of the start */
    UPD_R_NO_ANSWER,  /* DNS, connect, TLS or the deadline */
    UPD_R_BUSY,       /* HTTP 403, 429 or 5xx */
    UPD_R_UNREADABLE, /* any UpdReadErr but OK, or an HTTP answer the check could not use */
    UPD_R_STALE,      /* a valid manifest with a lower seq than the highest kept */
    UPD_R_ERROR,      /* the check could not start (thread, memory, a service) */
    UPD_R_OFF,        /* Check for updates was Off at this start */
    UPD_R_COMPILED_OUT, /* this build has no address or no key */
    UPD_R_COUNT
} UpdResult;

/* One flavour's lines of update.txt. */
typedef struct UpdFlavourState {
    int has_announced;
    UpdVersion announced;   /* the version whose page the player closed with OK */
    int has_known;
    UpdVersion known;       /* the last accepted answer's version for this flavour */
    int32_t known_seq;      /* its manifest's seq: the highest seq accepted */
    uint64_t known_time;    /* the console time (seconds) it was seen */
    int has_plain;
    UpdVersion plain;       /* the app's version whose Update now failed with the larger receive buffer (update.c,
                             * ix_remember): that version asks for none any more */
} UpdFlavourState;

/* ---- names ---- */
const char *upd_flavour_name(int flavour);  /* "sarecomp3ds", "sarecomp3ds-3d" */
const char *upd_channel_word(int channel);  /* "release", "test", "keycheck" */
const char *upd_read_err_name(UpdReadErr e);
const char *upd_result_name(UpdResult r);

/* ---- versions ---- */
/* s[0..n): exactly N.N.N (each part 1-3 digits, no leading zero but a lone 0). 1 = ok; 0 leaves *v unchanged. */
int upd_version_parse(const char *s, size_t n, UpdVersion *v);
int upd_version_cmp(const UpdVersion *a, const UpdVersion *b); /* <0, 0, >0 */
/* "999.999.999" at most: out needs 12 bytes */
void upd_version_str(const UpdVersion *v, char out[12]);

/* ---- keys and base64 ---- */
/* 1 = a key no signature may be checked against: all zero ("not set") or 01 00..00 (small order: one fixed
 * signature would verify for every message). upd_sig_check refuses it too. */
int upd_key_weak(const uint8_t key[32]);
/* 64 hex digits (either case) into 32 bytes; 1 = ok. set = 0 for a weak key (upd_key_weak: all zero is "not set"). */
int upd_key_from_hex(const char *hex, uint8_t out[32], uint8_t *set);
/* both keys of update_source.h (or a test's); 1 = both strings are 64 hex digits */
int upd_keys_from_hex(const char *k1, const char *k2, UpdKeys *keys);
/* exactly 88 characters: 86 of the alphabet A-Z a-z 0-9 + / then "==", the unused low bits zero (one spelling per
 * signature). 1 = ok, 64 bytes in out. */
int upd_b64_sig(const char *s, size_t n, uint8_t out[64]);

/* ---- the manifest ---- */
/* The layout without the signature: the byte rules, the "end" line, the sig line right after it and last (one final
 * "\n" allowed), its key name and base64. On UPD_READ_OK: signed_len (bytes from 0 through "end\n"), key 1 or 2 and
 * the 64 signature bytes. */
UpdReadErr upd_split(const char *buf, size_t len, size_t *signed_len, int *key, uint8_t sig[64]);
/* The signed part's grammar (buf[0..len) ends in "end\n"): line 1 for the channel, the one seq line, the game lines
 * (no name twice; the own line's version well formed). Believed only after the signature: upd_read calls it last.
 * tests/update_check.c also calls it directly to test the grammar without a signature. */
UpdReadErr upd_parse_body(const char *buf, size_t len, int channel, const char *name, UpdManifest *out);
/* Everything: upd_split, the Ed25519 check with the key it names (upd_sig_check), upd_parse_body. */
UpdReadErr upd_read(const char *buf, size_t len, const UpdKeys *keys, int channel, const char *name,
                    UpdManifest *out);

/* The Ed25519 check (RFC 8032), 1 = valid; 0 for a weak key (upd_key_weak), whatever the caller's "set" flag says. Not in update_core.c: update_sig.c holds it (Monocypher's
 * crypto_ed25519_check), so that update_core.c needs no third-party code and a test can name the one function. */
int upd_sig_check(const uint8_t pub[32], const uint8_t sig[64], const uint8_t *msg, size_t len);

/* ---- the check's two tries (update.c's worker) ----
 * One try is the whole way: is the console online, the network's start, the request, the network's end. When the network
 * ends the first one (UPD_R_NO_ANSWER: no name, no connection, an answer cut off), a second follows after a pause of
 * UPD_AGAIN_MS, if UPD_AGAIN_LEFT_MS of the check's whole time are left after it. A whole answer from any server (busy, a
 * sign-in page, a wrong signature), a console that is not online and a step that could not start: no second try.
 * The second waits longer for its connection. Why: on a New 3DS XL a start's lookup of the host's name took over 5 s. It
 * found the address, but curl counts the lookup into the connection's limit, so the check ended there; the next start's
 * came through at once. */
#define UPD_DEADLINE_MS 30000u   /* the worker's whole time, both tries together */
#define UPD_AGAIN_MS 2000u
#define UPD_AGAIN_LEFT_MS 5000u
/* 1: a second try follows. tries: how many there were; r: how the last one ended; answers: the whole HTTP answers it got
 * (the first address may have answered before the second one was cut off); ms: the check's time so far. */
int upd_check_again(int tries, UpdResult r, int answers, uint32_t ms);
/* The limits of try n (1 or 2) in ms, the connection's (with the lookup before it) and the whole request's, never past
 * the left ms of the check's time. */
void upd_check_limits(int n, uint32_t left, long *connect_ms, long *whole_ms);

/* A read manifest against this copy: UPD_R_STALE when its seq is below the highest kept (has_kept_seq), else
 * UPD_R_NEWER when it has a line for this flavour with a version above installed, else UPD_R_CURRENT. */
UpdResult upd_judge(const UpdManifest *m, const UpdVersion *installed, int has_kept_seq, int32_t kept_seq);

/* ---- the decisions ---- */
typedef struct UpdDecideIn {
    UpdResult fresh;            /* this start's result at the moment of the decision (UPD_R_NONE: not done yet) */
    UpdVersion fresh_version;   /* with UPD_R_NEWER */
    const UpdFlavourState *st;  /* this flavour's kept lines (all zero: none; with update_test_version: none) */
    uint64_t now;               /* the console time, seconds */
    UpdVersion installed;       /* SA_VERSION, or update_test_version */
    int question_shown;         /* the first-start question was shown at this start */
    int notice3d_shown;         /* the 3D notice was shown at this start */
} UpdDecideIn;
/* The newer version the player should know of now: this start's NEWER answer; when this start has no usable answer
 * (anything but CURRENT and NEWER), the kept one if it is at most UPD_KEEP_SECONDS old and not in the future.
 * 1 = there is one above installed, in *v. Feeds the Menu line and the page. */
int upd_known_newer(const UpdDecideIn *in, UpdVersion *v);
/* The page at the slot: a known newer version (upd_known_newer) above the one announced for this flavour, and
 * neither the first-start question nor the 3D notice shown at this start. 1 = show it for *v. */
int upd_page_decision(const UpdDecideIn *in, UpdVersion *v);

/* Where the start stands, for an answer that comes after the slot (update.h update_late_due): the page may still come
 * while nothing is being played, at the start (black, then the SEGA logo) and at the title with its menus. It waits while
 * a boot movie or one of the title's demos runs. Play begins with the first moment that is none of these, and from then
 * on it is play for good, at the title too. */
typedef enum UpdPlace { UPD_AT_START, UPD_AT_MOVIE, UPD_AT_TITLE, UPD_AT_PLAY } UpdPlace;
/* before: this function's last answer (UPD_AT_START at first); mode: the game's mode (core/game/scene.h); demo: one of the
 * title's demos is playing. */
UpdPlace upd_place(UpdPlace before, uint32_t mode, int demo);

/* ---- update.txt ---- */
/* Reads this flavour's lines out of the file text old[0..n) (missing or damaged lines: has_* 0). */
void upd_state_parse(const char *old, size_t n, int flavour, UpdFlavourState *st);
/* The file's new text: every line of old that belongs to another flavour, unchanged and in order, then this
 * flavour's lines from st; when that does not fit cap, this flavour's lines alone (the other's are dropped). Returns
 * the length (out is NUL-terminated), -1 if even this flavour's lines do not fit cap. */
int upd_state_write(const char *old, size_t n, int flavour, const UpdFlavourState *st, char *out, size_t cap);

/* ---- the texts (British spelling; drawn by the Menu's own text drawing) ---- */
typedef enum UpdText {
    UPD_T_PAGE_TITLE,
    UPD_T_PAGE_P1,
    UPD_T_PAGE_P2,
    UPD_T_PAGE_P3,
    UPD_T_PAGE_OK,
    UPD_T_NOTES_ROW,   /* the page's row that opens the longer list, when the notice brings one */
    UPD_T_NOTES_TITLE, /* that list's title */
    UPD_T_NOTE,       /* the status pill, for an answer that came after the slot */
    UPD_T_MENU_LINE,  /* the Menu's first page while a newer version is known */
    UPD_T_ROW,        /* the Settings row's name */
    UPD_T_HELP,       /* the Settings row's help, before its "Last check" line */
    UPD_T_CHECK_ROW,  /* the Settings row "Check now" */
    UPD_T_CHECK_HELP, /* its help, before the "Last check" line (or UPD_T_CHECKING) */
    UPD_T_CHECKING,   /* its value and its help's last line while the check runs */
    UPD_T_CHECK_OFF,  /* its help while Check for updates is Off (the row is greyed) */
    UPD_T_COUNT
} UpdText;
typedef struct UpdTextArgs {
    UpdVersion newer;     /* %v */
    UpdVersion installed; /* %i */
    int flavour;          /* %g "Sonic Adventure", %t "v0.5.2" (of newer); never UPD_FL_3D, the notice's retired line */
    unsigned err;         /* %x, with UPD_R_ERROR */
    uint64_t total;       /* %m: bytes, shown as megabytes with one decimal (the update's file) */
    uint64_t done;        /* %d: bytes so far, as %m */
    uint64_t need;        /* %n: the free space the update asks, as %m */
} UpdTextArgs;
/* The template of a text, with its %v %i %g %t %x %m %d %n left in (for the tests' word-for-word pins). */
const char *upd_text_template(UpdText t);
const char *upd_last_check_template(UpdResult r);
/* A template filled in (%v %i %g %t %x %m %d %n); returns its length, or -1 (out empty) when it does not fit cap.
 * update_dl.c fills its texts with it. */
int upd_fill(const char *tpl, const UpdTextArgs *a, char *out, size_t cap);
/* A text filled in; returns its length, or -1 (out empty) when it does not fit cap. */
int upd_text(UpdText t, const UpdTextArgs *a, char *out, size_t cap);
/* The Settings help's own line for the result of this start: UPD_R_NONE "still waiting", UPD_R_OFF "none this
 * session", UPD_R_COMPILED_OUT "This build does not check for updates.", and one per result. */
int upd_last_check_text(UpdResult r, const UpdTextArgs *a, char *out, size_t cap);
/* The status line's note when this start's check ended without an answer it could use: one sentence per reason
 * (UPD_R_OFFLINE, NO_ANSWER, BUSY, UNREADABLE, STALE, ERROR); NULL / -1 (out empty) for every other result, so never
 * for Off, up to date or a newer version. Each fits the status line (at most 63 bytes, tests/update_check.c). */
const char *upd_fail_note_template(UpdResult r);
int upd_fail_note_text(UpdResult r, const UpdTextArgs *a, char *out, size_t cap);
/* The page's room for the points (docs/design/update-notes.md): p1 is paragraph 1 with one line per
 * point, each led by a line feed; while fits(p1, ctx) says no, the last point's line is cut off (never paragraph 1's own first line). Returns how many
 * points were left out (0: all fit). The 3DS asks its real font through fits; the host test a model of it. */
int upd_points_trim(char *p1, int (*fits)(const char *p1, void *ctx), void *ctx);

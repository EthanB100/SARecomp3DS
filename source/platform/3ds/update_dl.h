/* The update's second step, its pure core (update_dl.c): what "Update now" decides, with no 3DS call, no network and
 * no file. update.c (the download and install worker and the page) asks it every question whose answer must be
 * right; tests/update_check.c runs the same C on the PC.
 *
 * What it decides:
 *   - the file a manifest names: its game line's size, SHA-256 and path (update_core.c reads them into UpdFile);
 *   - where that file is fetched (UPD_DOWNLOAD_PREFIX + path) and which redirects are followed (https, GitHub's own
 *     hosts, at most UPD_DL_MAX_REDIRECTS);
 *   - what an HTTP answer means for the file on the SD card (take it whole, take the rest, refuse it);
 *   - whether a part kept from an earlier try is resumed or started again;
 *   - whether a try that the network ended is followed by another, and with which sockets;
 *   - whether the downloaded bytes are the file (size and SHA-256 against the signed values);
 *   - the path rule: the update writes, renames or deletes nothing but UPD_DL_DIR's own files;
 *   - the battery and free-space checks before a download;
 *   - every text of the step's pages.
 *
 * Every function bounds its reads by the length it is given and its writes by the capacity it is given; none keeps
 * state between calls (but the SHA-256 context the caller owns). */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "update_core.h"

/* the update's own folder on the SD card: everything it writes is in it (upd_dl_write_path_ok); update.c checks at
 * run time that it is DATA_DIR "/update" */
#define UPD_DL_DIR "sdmc:/3ds/sarecomp/update"
#define UPD_DL_MAX_REDIRECTS 4
#define UPD_DL_URL_MAX 2048          /* GitHub's signed file-server addresses are about 910 characters */
#define UPD_DL_SIZE_MAX (512u << 20) /* a release file above this is not believed (today's are about 38 MB) */
#define UPD_DL_SPACE_EXTRA (8u << 20) /* the free space asked beyond twice the file: AM's own bookkeeping */
#define UPD_DL_SPACE_UNKNOWN UINT64_MAX /* the card did not say how much is free: the space checks pass */
#define UPD_DL_FILE_PATH_MAX 160     /* UPD_DL_DIR "/" + "sarecomp3ds-3d-" + 64 hex digits + ".part", and room */
#define UPD_DL_NAME_MAX 96           /* a name in UPD_DL_DIR the update may have made is shorter than this */

/* ---- SHA-256 (FIPS 180-4), written from the standard ---- */
typedef struct UpdSha256 {
    uint32_t h[8];
    uint64_t len;   /* bytes so far */
    uint8_t buf[64];
    uint32_t n;     /* bytes in buf */
} UpdSha256;
void upd_sha256_init(UpdSha256 *s);
void upd_sha256_add(UpdSha256 *s, const void *p, size_t n);
void upd_sha256_end(UpdSha256 *s, uint8_t out[32]);

/* ---- the manifest's file fields ---- */
/* "TAG/FILE": letters, digits, '.', '_', '-' and exactly one '/', each part 1 to 63 characters and not starting with
 * '.', ending in ".cia", at most 127 characters. 1 = a path the download may ask for. */
int upd_dl_path_ok(const char *p, size_t n);
/* The size: decimal, no leading zero, 1 to UPD_DL_SIZE_MAX. 1 = ok. */
int upd_dl_size_parse(const char *t, size_t n, uint32_t *out);
/* 64 hex digits (either case) into 32 bytes. 1 = ok. */
int upd_dl_sha_parse(const char *t, size_t n, uint8_t out[32]);
/* the 64 lower-case hex digits of a SHA-256 (out needs 65 bytes) */
void upd_dl_sha_hex(const uint8_t sha[32], char out[65]);

/* ---- where it is fetched ---- */
/* prefix + path (both checked: path by upd_dl_path_ok). Returns the length, -1 if it does not fit or is refused. */
int upd_dl_url(const char *prefix, const UpdFile *f, char *out, size_t cap);
/* A redirect's target. With test_host NULL (a release build): "https://" then the host github.com or a host ending in
 * ".githubusercontent.com" (letters, digits, '-' and '.' only: no port, no user, no other scheme), then '/', at most
 * UPD_DL_URL_MAX characters, printable ASCII without spaces. With test_host ("127.0.0.1", a test build of the step):
 * "http://" test_host ":" a port of 1 to 5 digits "/" and the same character rule. 1 = follow it. */
int upd_dl_redirect_ok(const char *url, const char *test_host);

/* ---- an HTTP answer ---- */
typedef struct UpdDlAnswer {
    long http;          /* the status */
    uint64_t offset;    /* the byte the request asked from (0: the whole file, no Range header) */
    int has_length;     /* a Content-Length header */
    uint64_t length;
    int has_range;      /* a Content-Range header "bytes A-B/T" */
    uint64_t range_a, range_b, range_t;
    uint32_t size;      /* the signed size */
} UpdDlAnswer;
typedef enum UpdDlTake {
    UPD_TAKE_WHOLE,     /* 200 with Content-Length equal to the signed size: the part is emptied, written from 0 */
    UPD_TAKE_REST,      /* 206 for exactly the bytes from offset to the end: appended to the part */
    UPD_TAKE_REDIRECT,  /* 301, 302, 303, 307, 308: the caller follows Location if upd_dl_redirect_ok */
    UPD_TAKE_RESTART,   /* 416 to a Range (the part does not fit what the server has): the part goes, the next try
                         * starts at 0; a 416 to a request without Range is UPD_TAKE_BAD */
    UPD_TAKE_BUSY,      /* 403, 429, 5xx: try later, the part stays */
    UPD_TAKE_BAD_LENGTH,/* 200 or 206 whose length or range is not the signed file's: nothing written */
    UPD_TAKE_BAD,       /* any other answer: nothing written */
    UPD_TAKE_COUNT
} UpdDlTake;
UpdDlTake upd_dl_take(const UpdDlAnswer *a);
const char *upd_dl_take_name(UpdDlTake t);
/* A "Content-Range: bytes A-B/T" header's value (after the colon, spaces allowed before it): 1 = read. */
int upd_dl_content_range(const char *v, size_t n, uint64_t *a, uint64_t *b, uint64_t *t);

/* ---- a part from an earlier try ---- */
/* part: its size on the SD card, -1 for none. Returns where the download goes on: 0 (none, or a part longer than the
 * file: the caller deletes it first, *drop = 1), the part's size (resumed), or size (complete: only the check is
 * left). */
uint64_t upd_dl_resume(int64_t part, uint32_t size, int *drop);

/* ---- the downloaded bytes ---- */
/* 1 = got_size bytes with the SHA-256 got are the signed file */
int upd_dl_match(uint64_t got_size, const uint8_t got[32], const UpdFile *f);

/* ---- the path rule ---- */
/* The two flavours (UPD_FL_NORMAL, and UPD_FL_3D of the notice's retired 3D line, which no app uses now) share
 * UPD_DL_DIR. Each flavour's names begin with its own manifest name and a '-' (upd_flavour_name: "sarecomp3ds-",
 * "sarecomp3ds-3d-"), so that neither ever writes, resumes, renames or deletes the other's files (test builds of
 * the 3D game had their own): a download stopped in one stays for that flavour's next Update now.
 * 1 = path is UPD_DL_DIR itself or UPD_DL_DIR "/" + this flavour's own name (upd_dl_own_name): the only paths this
 * flavour's update creates, writes, renames or deletes. update.c's file calls all go through one function that asks
 * this. */
int upd_dl_write_path_ok(int flavour, const char *path);
/* UPD_DL_DIR "/" + the flavour's name + "-" + the hex of sha + ext (".part" or ".cia"); -1 if it does not fit, ext is
 * another or the flavour does not exist */
int upd_dl_file_path(int flavour, const uint8_t sha[32], const char *ext, char *out, size_t cap);
/* a name in UPD_DL_DIR that this flavour's update itself made: its name, '-', 64 lower-case hex digits, ".part" or
 * ".cia" */
int upd_dl_own_name(int flavour, const char *name);
/* The clearing before a download: 1 = delete this name of UPD_DL_DIR, i.e. it is this flavour's own name but for
 * another file than sha (an earlier version's download). The other game's files, the player's and this file's own
 * part and .cia are never deleted by it. */
int upd_dl_sweep(int flavour, const char *name, const uint8_t sha[32]);

/* ---- before a download ---- */
typedef enum UpdDlPre { UPD_PRE_OK, UPD_PRE_BATTERY, UPD_PRE_SPACE } UpdDlPre;
/* battery: 0..5 (PTMU_GetBatteryLevel), charging: the charger is in. free_bytes: the SD card's free space; part: the
 * bytes of this file's part already on it (they count as free: the download only adds the rest). *need: the free
 * space asked, 2 x size + UPD_DL_SPACE_EXTRA. UPD_DL_SPACE_UNKNOWN passes, as a battery that cannot be read does
 * (update.c): a page "not enough free space" that is not true would send the player looking for a fault that is not
 * there, and every write to the card is checked. */
UpdDlPre upd_dl_precheck(int battery, int charging, uint64_t free_bytes, uint64_t part, uint32_t size,
                         uint64_t *need);

/* ---- the step's states and pages ---- */
typedef enum UpdInst {
    UPI_CONNECT,     /* waiting for the network, then GitHub */
    UPI_DOWNLOAD,    /* bytes coming */
    UPI_VERIFY,      /* the SHA-256 of the file on the SD card */
    UPI_INSTALL,     /* the system's installer is writing it: HOME and sleep held */
    UPI_DONE,        /* installed: A closes the game */
    UPI_STOPPED,     /* B stopped the download or the check: the part stays */
    UPI_F_OFFLINE,   /* the console is not online */
    UPI_F_BATTERY,
    UPI_F_SPACE,
    UPI_F_NET,       /* no answer, the line cut, too slow: the part stays */
    UPI_F_BUSY,      /* GitHub busy: the part stays */
    UPI_F_ANSWER,    /* an answer that was not the file (length, redirect, status): nothing written */
    UPI_F_BADFILE,   /* the bytes are not the signed file: the part is deleted */
    UPI_F_SD,        /* the SD card could not be read or written */
    UPI_F_TITLE,     /* the file is not this game's title: deleted, nothing installed */
    UPI_F_INSTALL,   /* the system's installer stopped */
    UPI_F_MEMORY,    /* no memory or no thread for the step */
    UPI_COUNT
} UpdInst;
const char *upd_inst_name(UpdInst s);

/* ---- the tries ---- */
/* As the game ships (update_rcvbuf 0) one Update now is one plain try: each socket exactly as the system gives it. If
 * it fails, the update ends as its state says; what came stays for the next one.
 * The test key update_rcvbuf=N asks each socket of the first try for a larger receive buffer (nobody has measured on a
 * console whether the download is faster with it). Then there are at most two tries. If the network ends the first (no
 * answer, cut, too slow, ended short, no address for the file's host), a second one follows at once: the network opened
 * anew, plain sockets, going on from the bytes that came. From then on only plain tries are made until the game is
 * started again; a default that asked for a buffer would keep that for its later starts too (update.c, ix_remember). So
 * no choice of ours can keep a player from an update; a plain try that fails ends it, and so does a first lookup that
 * finds no address: no socket was made before it. */
typedef enum UpdDlTry {
    UPD_TRY_NONE,   /* before the first; as an answer: none follows, the last try's state stands */
    UPD_TRY_BUFFER, /* each socket asked for the larger receive buffer */
    UPD_TRY_PLAIN   /* each socket as the system gives it */
} UpdDlTry;
/* How long one request's name lookup, connection and handshake may take together. The start's update check needed 1.3
 * to 1.5 s for its whole request on a New 3DS XL: a try with the buffer may give up early, a plain one is the last. */
#define UPD_DL_CONNECT_BUFFER_MS 8000
#define UPD_DL_CONNECT_PLAIN_MS 15000
#define UPD_DL_QUIET_MS 3000 /* B after so long without a byte counts against the larger buffer too */
typedef struct UpdDlEnd { /* how a try ended */
    UpdInst state;
    int no_name;       /* its last request found no address for the host's name: no socket was made for it */
    int changed;       /* the larger buffer was asked for on a socket of this try, for whichever host */
    uint32_t quiet_ms; /* the time without a byte when its last request ended */
    int stop;          /* B was pressed, or the app closes */
} UpdDlEnd;
/* The try after last (UPD_TRY_NONE: the first one, e is not read), which ended as e says. rcvbuf: update_rcvbuf, the
 * bytes to ask for (0: never ask). *plain: the caller's memory, 0 until a try with the larger buffer has failed; set to
 * 1 here once only plain tries are left. */
UpdDlTry upd_dl_next_try(UpdDlTry last, const UpdDlEnd *e, int rcvbuf, int *plain);
long upd_dl_connect_ms(UpdDlTry t);

/* the step's texts outside the state pages */
typedef enum UpdDlText {
    UPD_DT_PAGE_P2,      /* the page "A new version is out" when the update can be installed from it */
    UPD_DT_NOT_NOW,      /* its first row (preselected) */
    UPD_DT_UPDATE_NOW,   /* its second row */
    UPD_DT_MENU_ROW,     /* the Menu's first page: the row while the update can be installed */
    UPD_DT_ASK_TITLE,    /* the page that row opens */
    UPD_DT_ASK_WARN,     /* its third paragraph: from play */
    UPD_DT_MENU_LINE,    /* the Menu's reminder while that row offers the version (instead of UPD_T_MENU_LINE, which
                          * sends the player to the Releases page) */
    UPD_DT_COUNT
} UpdDlText;
const char *upd_dl_text_template(UpdDlText t);
int upd_dl_text(UpdDlText t, const UpdTextArgs *a, char *out, size_t cap);

/* One state's page. title and body filled in (with the version, the sizes, the error), the row's text (NULL: a page
 * without a row, while the step works), bar: 1 = the progress bar shows (args->done of args->total), b_stops: 1 = B
 * stops the step here (the hint shows), hold: 1 = HOME and sleep are held (the install), closes: 1 = A on the row
 * closes the game. Returns 0, -1 if a text does not fit (out empty). */
typedef struct UpdInstView {
    char title[UPD_TEXT_MAX];
    char body[UPD_TEXT_MAX];
    const char *row;
    int bar, b_stops, hold, closes;
} UpdInstView;
int upd_inst_view(UpdInst s, const UpdTextArgs *a, UpdInstView *v);

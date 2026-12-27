/* Check of Update now's download (source/platform/3ds/update.c, step 2): as the game ships it, with plain sockets and one
 * try, and with the larger receive buffer and the second try that only a test key asks for today (config.txt's
 * update_rcvbuf); what a failed one leaves, the log's line for each request. Host only, no game data, no network.
 *
 * update_download_frag.inc is the whole of step 2, with update.txt's reader and writer, cut out of update.c unchanged by
 * tests/update/install_extract.py --download (tests/run.sh makes it in build/tests/), and update_rcvbuf's default from
 * hwsys.c (SHIPPED_RCVBUF). Everything it calls is a model here: ac, sslc, soc, curl with a scripted server behind it,
 * the SD card (in memory), AM, APT and the clock; the rules, the SHA-256 and the pages are the real update_dl.c and
 * update_core.c. It runs on one thread and a clock of its own: whenever the worker waits (a sleep, a connection, a
 * silent server) the clock goes on and the page turns, so B, the HOME Menu and the app's end come at any chosen moment,
 * and an hour of silence takes no time.
 *
 * The models follow what the installed curl does: the name lookup blocks and calls nothing; the connection's limit
 * counts the lookup, the connection and the handshake; its own time of the connection stays 0 when the handshake never
 * ends; the callbacks come at least once a second; every failure of a lookup has the one code "no name". A transfer runs in
 * one piece here, also under curl_multi_perform (the wait for a connection is tests/update_again_check.c's). What a console's
 * sockets do is not proven here: in the scenarios that ask what happens then, a socket whose buffer was changed is simply
 * mute, or no name is found any more after it, or nothing answers until the game is started again, or soc cannot be
 * opened again for a while.
 *
 * Scenarios with fixed ends. First the game as it ships (as_it_ships): whatever the network does, one try, how long it
 * waits, its page, the part that stays, nothing written to update.txt, and the next Update now comes through. Then, with
 * 32 KB as the default, which no version ships (scenarios), what belongs to it: first of all a server that takes the
 * connection and never answers the first time, then answers. Then random sessions of both (a server with random moods,
 * B, HOME visits, the app's end, new starts, Wi-Fi that goes and comes, a kept part or an update.txt that cannot be read
 * or written) against the rules that always hold: with plain sockets one try and no changed socket, else at most two
 * tries, the second with plain sockets, and nothing but plain ones from then on, at later starts too; every wait ends;
 * what was opened is closed; the kept part never loses a byte to the network; only the signed file is installed; one
 * line for each request, with no address in it; and once the network is well again, the update always comes through.
 * tests/run.sh also builds copies with one of the rules taken out (install_extract.py --download --list): each must
 * fail. usage: update_download_check [RANDOM_SESSIONS]   (default 3000). Exit code: 1 if any check failed. */
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "update_core.h"
#include "update_dl.h"
#include "update_source.h"
#include "version.h"

typedef uint8_t u8;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int32_t Result;
typedef u32 Handle;
#define R_FAILED(r) ((r) < 0)
#define R_SUCCEEDED(r) ((r) >= 0)

static int g_fail;
static const char *g_name = "";
#define CHECK(c, ...) \
    do { \
        if (!(c)) { \
            if (g_fail++ < 40) { \
                printf("  FAIL: %s: ", g_name); \
                printf(__VA_ARGS__); \
                printf("\n"); \
            } \
        } \
    } while (0)

/* ---- the world of one scenario ---- */
enum {
    K_OK,        /* the first host redirects to the second, that one sends the file (or its rest) */
    K_REFUSED,   /* the connection is refused */
    K_NO_TCP,    /* no answer to the connection */
    K_MUTE,      /* the connection is taken, then nothing: the handshake never ends */
    K_TLS_ERR,   /* the handshake fails */
    K_SILENT,    /* the handshake is done, the request never answered */
    K_STALL,     /* the file stops coming half way */
    K_CUT,       /* the connection breaks half way */
    K_SHORT,     /* the server ends the answer half way */
    K_SLOW,      /* 500 bytes a second */
    K_NORANGE,   /* a Range is ignored: the whole file */
    K_416, K_BUSY,
    K_LOGIN,     /* a Wi-Fi sign-in page in the file's place */
    K_PORTAL,    /* a redirect to one */
    K_WRONG,     /* one byte of the file changed */
    K_COUNT
};
static const char *const k_kind[K_COUNT] = {"ok", "refused", "no tcp", "mute", "tls error", "silent", "stall", "cut", "short",
                                            "slow", "no range", "416", "busy", "login", "portal", "wrong"};
#define SCRIPT 24
typedef struct World {
    int script[SCRIPT];  /* what each connection of this update meets (after the last: rest) */
    int rest;
    int mute_buffer;     /* a socket asked for at least so many bytes gets no answer (0: none is) */
    int dns_ms, no_name; /* each lookup's time; no_name N: from the N-th request on no name is found */
    int kbs;             /* the file's speed */
    u64 off_from, off_to; /* Wi-Fi away between these times of the clock */
    int off_kills;       /* it breaks the connections at once (sleep), else they fall silent */
    int soc_opens;       /* soc can be opened so many times in this session (0: always) */
    int soc_keeps;       /* soc still holds the block it was given last: it cannot be given again */
    int one_block;       /* no memory for a second one */
    int soc_late;        /* soc can be opened again only so many ms after it was closed */
    int soc_end;         /* what soc answers the next time it is closed */
    int lookup_breaks;   /* once a socket's buffer was changed, no name is found until soc is opened anew */
    int spoils_start;    /* once a socket's buffer was changed, nobody answers until the game is started again */
    int card;            /* what the SD card does with update.txt (CARD_*) */
    u64 look_at;         /* what a start would read then is kept in g_looked (the console is switched off) */
    u64 b_at, exit_at, home_at, home_ms; /* events, times of the clock (0: none) */
    int spoil_hash;      /* a bit of the hash taken as the bytes are written flips on the way */
    int page_ms;
} World;
static World W;
enum { CARD_OK, CARD_NO_CREATE, CARD_SHORT, CARD_FLIP, CARD_NO_RENAME, CARD_COUNT };
static u64 g_now;        /* ms */
static u64 g_deadline;   /* an update that still runs then never ends */

/* ---- what the models saw in one update ---- */
typedef struct Conn {
    int tries, touched, kind, curl;
    char host[64];
    u64 from, ms;
} Conn;
static Conn g_conn[64];
static int g_conns, g_net_opens, g_soc_total, g_whole, g_wrong_sent, g_closed, g_b_done;
static u64 g_b_time, g_worker_end;
static u32 g_body_bytes;
static int ac_open, ssl_open, soc_open, cg_open, easy_open, multi_open;
static void *g_sbuf[2], *g_soc_block; /* soc's buffers; the one it was given last */
static int g_soc_changed, g_connect_again; /* a socket's buffer was changed since soc was opened; "Connecting" after bytes */
static int g_start_spoiled;                /* W.spoils_start, and a socket's buffer was changed in this start */
static u64 g_soc_closed;
static char g_log[1 << 16];
static size_t g_logn;

static void hwlog_printf(const char *f, ...) {
    va_list ap;
    va_start(ap, f);
    int n = vsnprintf(g_log + g_logn, sizeof g_log - g_logn, f, ap);
    va_end(ap);
    if (n > 767) CHECK(0, "a log line of %d characters", n);
    if (n > 0 && g_logn + (size_t)n < sizeof g_log) g_logn += (size_t)n;
}
static void hwlog_flush(void) {}

/* ---- the clock, the page and the events ---- */
static void page_turn(void);
static void pass(u64 ms) {
    while (ms) {
        u64 k = (u64)W.page_ms - g_now % (u64)W.page_ms;
        if (k > ms) k = ms;
        g_now += k;
        ms -= k;
        if (g_deadline && g_now > g_deadline) {
            printf("  FAIL: %s: the worker never ends\ndownload: FAILED\n", g_name);
            exit(1);
        }
        if (g_now % (u64)W.page_ms == 0) page_turn();
    }
}
static u64 svcGetSystemTick(void) { return g_now; }
static u32 ms_since(u64 t0) { return (u32)(g_now - t0); }
static void svcSleepThread(long long ns) { pass((u64)ns / 1000000u); }
static int wifi(void) { return !(g_now >= W.off_from && g_now < W.off_to); }

/* ---- the SD card ---- */
#define FSIZE 300007u
static u8 g_good[FSIZE];
typedef struct MFile {
    int used;
    char name[UPD_DL_FILE_PATH_MAX];
    u8 b[FSIZE + 4096];
    u32 n;
    u32 bad; /* the read of byte bad - 1 fails (0: none does) */
    int shut; /* it cannot be opened for reading (its size is there all the same) */
} MFile;
#define NFILES 6
static MFile g_fs[NFILES];
typedef struct HFILE {
    MFile *f;
    u32 pos;
    int err, wr, ops;
} HFILE;
static HFILE g_hf[4];
static int g_files_open;

static MFile *fs_find(const char *p) {
    for (int i = 0; i < NFILES; i++)
        if (g_fs[i].used && !strcmp(g_fs[i].name, p)) return &g_fs[i];
    return NULL;
}
static MFile *fs_new(const char *p) {
    for (int i = 0; i < NFILES; i++)
        if (!g_fs[i].used) {
            memset(&g_fs[i], 0, sizeof g_fs[i]);
            g_fs[i].used = 1;
            snprintf(g_fs[i].name, sizeof g_fs[i].name, "%s", p);
            return &g_fs[i];
        }
    return NULL;
}
/* the two names update.txt's writer uses, the only ones outside the update's folder */
#define DATA_DIR "sdmc:/3ds/sarecomp"
#define UPD_FILE_NAME "update.txt"
#define UPD_FILE DATA_DIR "/" UPD_FILE_NAME
#define UPD_TMP DATA_DIR "/update.tmp"
static int state_file(const char *p) { return !strcmp(p, UPD_FILE) || !strcmp(p, UPD_TMP); }
static int may_change(const char *p) { return upd_dl_write_path_ok(UPD_FL_NORMAL, p) || state_file(p); }
static HFILE *h_fopen(const char *p, const char *mode) {
    MFile *f = fs_find(p);
    int wr = strcmp(mode, "rb") != 0;
    if (wr) CHECK(may_change(p) && strcmp(p, UPD_FILE), "written outside the update's folder: %s", p);
    if (wr && state_file(p) && W.card == CARD_NO_CREATE) return NULL;
    if (!f) {
        if (strcmp(mode, "wb") || !(f = fs_new(p))) return NULL;
    }
    if (!wr && f->shut) return NULL;
    if (!strcmp(mode, "wb")) f->n = 0, f->bad = 0, f->shut = 0;
    for (int i = 0; i < 4; i++)
        if (!g_hf[i].f) {
            memset(&g_hf[i], 0, sizeof g_hf[i]);
            g_hf[i].f = f;
            g_hf[i].wr = wr;
            g_files_open++;
            return &g_hf[i];
        }
    return NULL;
}
static int h_setvbuf(HFILE *h, char *b, int m, size_t n) {
    (void)b, (void)m, (void)n;
    CHECK(!h->ops, "setvbuf after another operation");
    return 0;
}
static int h_fseek(HFILE *h, long o, int w) {
    CHECK(w == SEEK_SET, "fseek from elsewhere");
    h->ops++;
    h->pos = (u32)o;
    return 0;
}
static size_t h_fwrite(const void *p, size_t s, size_t n, HFILE *h) {
    size_t k = s * n;
    h->ops++;
    if (state_file(h->f->name) && W.card == CARD_SHORT) k /= 2, n /= 2;
    if (!h->wr || h->pos + k > sizeof h->f->b) {
        h->err = 1;
        return 0;
    }
    memcpy(h->f->b + h->pos, p, k);
    h->pos += (u32)k;
    if (h->pos > h->f->n) h->f->n = h->pos;
    return n;
}
static size_t h_fread(void *p, size_t s, size_t n, HFILE *h) {
    size_t k = s * n, left = h->f->n - h->pos;
    h->ops++;
    if (k > left) k = left;
    if (h->f->bad && h->pos < h->f->bad && h->pos + k >= h->f->bad) {
        k = h->f->bad - 1 - h->pos;
        h->err = 1;
    }
    memcpy(p, h->f->b + h->pos, k);
    h->pos += (u32)k;
    pass(k >> 12); /* 4 MB a second */
    return k / s;
}
static int h_ferror(HFILE *h) { return h->err; }
static int h_fgetc(HFILE *h) {
    h->ops++;
    return h->pos < h->f->n ? h->f->b[h->pos++] : EOF;
}
static int h_fclose(HFILE *h) {
    if (h->wr && state_file(h->f->name) && W.card == CARD_FLIP && h->f->n) h->f->b[h->f->n / 2] ^= 4;
    h->f = NULL;
    g_files_open--;
    return 0;
}
static int h_remove(const char *p) {
    MFile *f = fs_find(p);
    CHECK(may_change(p), "deleted outside the update's folder: %s", p);
    if (!f) return -1;
    f->used = 0;
    return 0;
}
static int h_rename(const char *a, const char *b) {
    MFile *f = fs_find(a);
    const int st = !strcmp(a, UPD_TMP) && !strcmp(b, UPD_FILE);
    CHECK(st || (upd_dl_write_path_ok(UPD_FL_NORMAL, a) && upd_dl_write_path_ok(UPD_FL_NORMAL, b)), "renamed outside the folder");
    if (!f || fs_find(b) || (st && W.card == CARD_NO_RENAME)) return -1;
    snprintf(f->name, sizeof f->name, "%s", b);
    return 0;
}
static int mkdir(const char *p, int m) {
    (void)p, (void)m;
    return 0;
}
struct stat {
    int st_mode;
    u32 st_size;
};
#define S_ISREG(m) ((m) != 0)
static int stat(const char *p, struct stat *s) {
    MFile *f = fs_find(p);
    if (!f) return -1;
    s->st_mode = 1;
    s->st_size = f->n;
    return 0;
}
struct dirent {
    char d_name[UPD_DL_FILE_PATH_MAX];
};
typedef struct DIR {
    int i;
    struct dirent e;
} DIR;
static DIR g_dir;
static DIR *opendir(const char *p) {
    (void)p;
    g_dir.i = 0;
    return &g_dir;
}
static struct dirent *readdir(DIR *d) {
    while (d->i < NFILES && (!g_fs[d->i].used || state_file(g_fs[d->i].name))) d->i++;
    if (d->i >= NFILES) return NULL;
    snprintf(d->e.d_name, sizeof d->e.d_name, "%s", strrchr(g_fs[d->i++].name, '/') + 1);
    return &d->e;
}
static int closedir(DIR *d) {
    (void)d;
    return 0;
}
#define SYSTEM_MEDIATYPE_SD 1
typedef struct FS_ArchiveResource {
    u32 sectorSize, clusterSize, totalClusters, freeClusters;
} FS_ArchiveResource;
static Result FSUSER_GetArchiveResource(FS_ArchiveResource *r, int m) {
    (void)m;
    r->clusterSize = 32768;
    r->freeClusters = 100000;
    return 0;
}

/* ---- memory ---- */
static void *h_memalign(size_t a, size_t n) {
    (void)a;
    int i = g_sbuf[0] != NULL;
    CHECK(!g_sbuf[i], "a third soc buffer");
    return i && W.one_block ? NULL : (g_sbuf[i] = malloc(n));
}
static void h_free(void *p) {
    for (int i = 0; i < 2; i++)
        if (p && p == g_sbuf[i]) {
            CHECK(!soc_open, "soc's buffer freed while soc uses it");
            g_sbuf[i] = NULL;
        }
    free(p);
}

/* ---- ac, sslc, soc ---- */
static Result acInit(void) {
    ac_open++;
    g_net_opens++;
    return 0;
}
static void acExit(void) { ac_open--; }
static Result ACU_GetWifiStatus(u32 *s) {
    CHECK(ac_open == 1, "ac asked while closed");
    *s = wifi() ? 2 : 0;
    return 0;
}
static Result sslcInit(u32 h) {
    (void)h;
    ssl_open++;
    return 0;
}
static void sslcExit(void) { ssl_open--; }
static Result socInit(u32 *b, u32 n) {
    CHECK(b && (b == g_sbuf[0] || b == g_sbuf[1]) && n == 0x40000, "soc's buffer");
    CHECK(!soc_open, "soc opened twice");
    if ((W.soc_opens && g_soc_total >= W.soc_opens) || (W.soc_keeps && b == g_soc_block) || g_now < g_soc_closed + (u64)W.soc_late)
        return (Result)0xD8A0A3E9;
    g_soc_changed = 0;
    g_soc_block = b;
    g_soc_total++;
    soc_open++;
    return 0;
}
static Result socExit(void) {
    CHECK(!cg_open && !easy_open && !multi_open, "soc closed under curl");
    soc_open--;
    g_soc_closed = g_now;
    const Result r = (Result)W.soc_end;
    W.soc_end = 0;
    return r;
}

/* ---- sockets ---- */
typedef int curl_socket_t;
#define socklen_t int
#define SOL_SOCKET 0xFFFF
#define SO_RCVBUF 0x1002
static struct {
    int open, touched, rcv;
} g_sock;
static int getsockopt(int fd, int lv, int o, void *v, socklen_t *l) {
    CHECK(fd == 7 && lv == SOL_SOCKET && o == SO_RCVBUF && *l == 4 && g_sock.open, "getsockopt");
    memcpy(v, &g_sock.rcv, 4);
    g_sock.touched |= 1;
    return 0;
}
static int setsockopt(int fd, int lv, int o, const void *v, socklen_t l) {
    CHECK(fd == 7 && lv == SOL_SOCKET && o == SO_RCVBUF && l == 4 && g_sock.open, "setsockopt");
    memcpy(&g_sock.rcv, v, 4);
    g_sock.touched |= 2;
    g_soc_changed = 1;
    if (W.spoils_start) g_start_spoiled = 1;
    return 0;
}

/* ---- curl ---- */
typedef enum CURLcode {
    CURLE_OK = 0, CURLE_COULDNT_RESOLVE_HOST = 6, CURLE_COULDNT_CONNECT = 7, CURLE_PARTIAL_FILE = 18, CURLE_WRITE_ERROR = 23,
    CURLE_OUT_OF_MEMORY = 27, CURLE_OPERATION_TIMEDOUT = 28, CURLE_SSL_CONNECT_ERROR = 35, CURLE_ABORTED_BY_CALLBACK = 42,
    CURLE_BAD_FUNCTION_ARGUMENT = 43, CURLE_GOT_NOTHING = 52, CURLE_RECV_ERROR = 56
} CURLcode;
typedef enum CURLMcode { CURLM_OK = 0, CURLM_OUT_OF_MEMORY = 3 } CURLMcode;
enum {
    CURLOPT_URL, CURLOPT_USERAGENT, CURLOPT_PROTOCOLS_STR, CURLOPT_FOLLOWLOCATION, CURLOPT_CONNECTTIMEOUT_MS,
    CURLOPT_LOW_SPEED_LIMIT, CURLOPT_LOW_SPEED_TIME, CURLOPT_NOSIGNAL, CURLOPT_IPRESOLVE, CURLOPT_HTTP_VERSION,
    CURLOPT_FORBID_REUSE, CURLOPT_BUFFERSIZE, CURLOPT_SSL_VERIFYPEER, CURLOPT_SSL_VERIFYHOST, CURLOPT_RANGE,
    CURLOPT_WRITEFUNCTION, CURLOPT_WRITEDATA, CURLOPT_HEADERFUNCTION, CURLOPT_HEADERDATA, CURLOPT_XFERINFOFUNCTION,
    CURLOPT_NOPROGRESS, CURLOPT_SOCKOPTFUNCTION, CURLOPT_SSL_CTX_FUNCTION, CURLOPT_SSL_CTX_DATA
};
typedef enum CURLINFO {
    CURLINFO_RESPONSE_CODE, CURLINFO_REDIRECT_URL, CURLINFO_OS_ERRNO, CURLINFO_NAMELOOKUP_TIME_T, CURLINFO_CONNECT_TIME_T,
    CURLINFO_APPCONNECT_TIME_T, CURLINFO_STARTTRANSFER_TIME_T
} CURLINFO;
#define CURL_IPRESOLVE_V4 1
#define CURL_HTTP_VERSION_1_1 2
#define CURL_GLOBAL_DEFAULT 3
#define CURL_SOCKOPT_OK 0
typedef enum curlsocktype { CURLSOCKTYPE_IPCXN, CURLSOCKTYPE_ACCEPT } curlsocktype;
typedef int64_t curl_off_t;
typedef struct CURL CURL;
typedef size_t (*data_cb)(char *, size_t, size_t, void *);
typedef int (*xfer_cb)(void *, curl_off_t, curl_off_t, curl_off_t, curl_off_t);
typedef int (*sock_cb)(void *, curl_socket_t, curlsocktype);
typedef CURLcode (*tls_cb)(CURL *, void *, void *);
struct CURL {
    char url[UPD_DL_URL_MAX + 1], range[32], redirect[UPD_DL_URL_MAX + 1], protocols[16];
    long connect_ms, low_limit, low_s, follow, nosignal, noprogress;
    data_cb write, header;
    void *write_u, *header_u, *tls_u;
    xfer_cb xfer;
    sock_cb sock;
    tls_cb tls;
    long http, oserr;
    curl_off_t t_name, t_tcp, t_tls, t_first; /* microseconds */
    u64 t0;
};
static CURLcode curl_global_init(long f) {
    (void)f;
    CHECK(soc_open == 1 && ssl_open == 1, "curl started without the network");
    cg_open++;
    return CURLE_OK;
}
static void curl_global_cleanup(void) { cg_open--; }
static CURL *curl_easy_init(void) {
    CURL *c = calloc(1, sizeof *c);
    c->low_s = c->connect_ms = 1 << 30;
    c->follow = c->noprogress = 1;
    easy_open++;
    return c;
}
static void curl_easy_cleanup(CURL *c) {
    easy_open--;
    free(c);
}
static CURLcode curl_easy_setopt(CURL *c, int o, ...) {
    va_list ap;
    va_start(ap, o);
    switch (o) {
    case CURLOPT_URL: snprintf(c->url, sizeof c->url, "%s", va_arg(ap, const char *)); break;
    case CURLOPT_RANGE: snprintf(c->range, sizeof c->range, "%s", va_arg(ap, const char *)); break;
    case CURLOPT_PROTOCOLS_STR: snprintf(c->protocols, sizeof c->protocols, "%s", va_arg(ap, const char *)); break;
    case CURLOPT_FOLLOWLOCATION: c->follow = va_arg(ap, long); break;
    case CURLOPT_CONNECTTIMEOUT_MS: c->connect_ms = va_arg(ap, long); break;
    case CURLOPT_LOW_SPEED_LIMIT: c->low_limit = va_arg(ap, long); break;
    case CURLOPT_LOW_SPEED_TIME: c->low_s = va_arg(ap, long); break;
    case CURLOPT_NOSIGNAL: c->nosignal = va_arg(ap, long); break;
    case CURLOPT_NOPROGRESS: c->noprogress = va_arg(ap, long); break;
    case CURLOPT_WRITEFUNCTION: c->write = va_arg(ap, data_cb); break;
    case CURLOPT_WRITEDATA: c->write_u = va_arg(ap, void *); break;
    case CURLOPT_HEADERFUNCTION: c->header = va_arg(ap, data_cb); break;
    case CURLOPT_HEADERDATA: c->header_u = va_arg(ap, void *); break;
    case CURLOPT_XFERINFOFUNCTION: c->xfer = va_arg(ap, xfer_cb); break;
    case CURLOPT_SOCKOPTFUNCTION: c->sock = va_arg(ap, sock_cb); break;
    case CURLOPT_SSL_CTX_FUNCTION: c->tls = va_arg(ap, tls_cb); break;
    case CURLOPT_SSL_CTX_DATA: c->tls_u = va_arg(ap, void *); break;
    default: break;
    }
    va_end(ap);
    return CURLE_OK;
}
static CURLcode curl_easy_getinfo(CURL *c, CURLINFO i, ...) {
    va_list ap;
    va_start(ap, i);
    switch (i) {
    case CURLINFO_RESPONSE_CODE: *va_arg(ap, long *) = c->http; break;
    case CURLINFO_OS_ERRNO: *va_arg(ap, long *) = c->oserr; break;
    case CURLINFO_REDIRECT_URL: *va_arg(ap, char **) = c->redirect[0] ? c->redirect : NULL; break;
    case CURLINFO_NAMELOOKUP_TIME_T: *va_arg(ap, curl_off_t *) = c->t_name; break;
    case CURLINFO_CONNECT_TIME_T: *va_arg(ap, curl_off_t *) = c->t_tcp; break;
    case CURLINFO_APPCONNECT_TIME_T: *va_arg(ap, curl_off_t *) = c->t_tls; break;
    case CURLINFO_STARTTRANSFER_TIME_T: *va_arg(ap, curl_off_t *) = c->t_first; break;
    }
    va_end(ap);
    return CURLE_OK;
}

static curl_off_t us_since(const CURL *c) { return (curl_off_t)(g_now - c->t0) * 1000 + 1; }
/* silence for ms, the callback every 200 ms: 0, or how it ended (B, the exit; a connection that sleep broke) */
static CURLcode silence(CURL *c, u64 ms) {
    for (u64 t = 0; t < ms; t += 200) {
        if (c->xfer && !c->noprogress && c->xfer(NULL, 0, 0, 0, 0)) return CURLE_ABORTED_BY_CALLBACK;
        if (!wifi() && W.off_kills) return CURLE_RECV_ERROR;
        pass(ms - t < 200 ? ms - t : 200);
    }
    return c->xfer(NULL, 0, 0, 0, 0) ? CURLE_ABORTED_BY_CALLBACK : CURLE_OK;
}
/* until the connection's limit */
static CURLcode no_connection(CURL *c) {
    u64 used = g_now - c->t0;
    CURLcode r = used < (u64)c->connect_ms ? silence(c, (u64)c->connect_ms - used) : CURLE_OK;
    return r ? r : CURLE_OPERATION_TIMEDOUT;
}
static CURLcode no_data(CURL *c) { /* until the low speed's limit */
    CURLcode r = silence(c, (u64)c->low_s * 1000);
    return r ? r : CURLE_OPERATION_TIMEDOUT;
}
static int head(CURL *c, const char *f, ...) {
    char l[UPD_DL_URL_MAX + 64];
    va_list ap;
    va_start(ap, f);
    int n = vsnprintf(l, sizeof l, f, ap);
    va_end(ap);
    if (!c->t_first) c->t_first = us_since(c);
    if (!strncmp(l, "HTTP/", 5)) c->http = atol(l + 9);
    return c->header(l, 1, (size_t)n, c->header_u) == (size_t)n;
}
static CURLcode body(CURL *c, const u8 *b, u32 n, u32 stop, int kbs) { /* up to stop, then as the caller says */
    const u32 piece = kbs < 80 ? (u32)kbs * 200 : 16384; /* a slow connection brings little at a time */
    for (u32 i = 0; i < n && i < stop;) {
        u32 k = n - i < piece ? n - i : piece;
        if (k > stop - i) k = stop - i;
        if (c->xfer(NULL, 0, 0, 0, 0)) return CURLE_ABORTED_BY_CALLBACK;
        if (!wifi()) {
            if (W.off_kills) return CURLE_RECV_ERROR;
            u64 back = W.off_to - g_now;
            if (back >= (u64)c->low_s * 1000) return no_data(c);
            CURLcode r = silence(c, back);
            if (r) return r;
        }
        pass(k / (u32)kbs);
        if (c->write((char *)b + i, 1, k, c->write_u) != k) return CURLE_WRITE_ERROR;
        i += k;
        g_body_bytes += k;
    }
    return CURLE_OK;
}

static const char k_assets[] = "https://release-assets.githubusercontent.com/file/1?sp=r&sig=SECRET%2Bword&se=2026";
static CURLcode answer(CURL *c, int kind, int first_host) {
    u32 from = c->range[0] ? (u32)strtoul(c->range, NULL, 10) : 0;
    CURLcode r;
    pass(30);
    if (!wifi()) return W.off_kills ? CURLE_RECV_ERROR : no_data(c);
    if (first_host) switch (kind) {
    case K_OK: case K_NORANGE: case K_WRONG: case K_SLOW:
        snprintf(c->redirect, sizeof c->redirect, "%s", k_assets);
        head(c, "HTTP/1.1 302 Found\r\n");
        head(c, "Location: %s\r\n", k_assets);
        head(c, "Content-Length: 0\r\n");
        head(c, "\r\n");
        return CURLE_OK;
    case K_STALL: return no_data(c);
    case K_CUT: return CURLE_RECV_ERROR;
    case K_SHORT: return CURLE_GOT_NOTHING;
    default: break;
    }
    static const char page[] = "<html>sign in, or: an error</html>";
    const u32 pn = sizeof page - 1;
    switch (kind) {
    case K_SILENT: return no_data(c);
    case K_BUSY: head(c, "HTTP/1.1 503 Service Unavailable\r\n"); break;
    case K_LOGIN: head(c, "HTTP/1.1 200 OK\r\n"); break;
    case K_PORTAL:
        snprintf(c->redirect, sizeof c->redirect, "http://portal.hotel.example/login?u=SECRET");
        head(c, "HTTP/1.1 302 Found\r\n");
        break;
    case K_416:
        head(c, "HTTP/1.1 416 Range Not Satisfiable\r\n");
        head(c, "Content-Range: bytes */%u\r\n", FSIZE);
        break;
    default: {
        if (kind == K_NORANGE) from = 0;
        u32 n = FSIZE - from, half = kind == K_STALL || kind == K_CUT || kind == K_SHORT ? n / 2 : n;
        if (from) {
            head(c, "HTTP/1.1 206 Partial Content\r\n");
            head(c, "Content-Range: bytes %u-%u/%u\r\n", from, FSIZE - 1, FSIZE);
        } else {
            head(c, "HTTP/1.1 200 OK\r\n");
            g_whole = 1; /* the whole file: the part starts again */
        }
        head(c, "Content-Length: %u\r\n", n);
        head(c, "\r\n");
        if (kind == K_SLOW) return no_data(c); /* below the limit from the first byte on */
        static u8 changed[FSIZE];
        const u8 *b = g_good + from;
        if (kind == K_WRONG) {
            memcpy(changed, b, n);
            changed[n / 3] ^= 0x40;
            b = changed;
            g_wrong_sent = 1;
        }
        if ((r = body(c, b, n, half, W.kbs))) return r;
        return kind == K_STALL ? no_data(c) : kind == K_CUT ? CURLE_RECV_ERROR : kind == K_SHORT ? CURLE_PARTIAL_FILE : CURLE_OK;
    }
    }
    head(c, "Content-Length: %u\r\n", pn);
    head(c, "\r\n");
    return body(c, (const u8 *)page, pn, pn, W.kbs);
}

static int short_waits(void); /* the request's wait for its connection is update.c's own (net_perform) */
static CURLcode curl_easy_perform(CURL *c) {
    const int n = g_conns < 64 ? g_conns++ : 63;
    Conn *q = &g_conn[n];
    memset(q, 0, sizeof *q);
    const char *h = strstr(c->url, "://") + 3;
    snprintf(q->host, sizeof q->host, "%.*s", (int)strcspn(h, "/"), h);
    const int first_host = !strcmp(q->host, "github.com");
    c->t0 = g_now;
    q->tries = g_net_opens;
    q->from = c->range[0] ? strtoul(c->range, NULL, 10) : 0;
    CHECK(ac_open == 1 && ssl_open == 1 && soc_open == 1 && cg_open == 1 && easy_open == 1, "a request without its network");
    CHECK(multi_open == short_waits(), "a request %s the short waits", multi_open ? "with" : "without");
    CHECK(!c->follow && c->nosignal && c->low_limit == 1024 && c->low_s == 30 && !strcmp(c->protocols, "https") && c->xfer &&
              !c->noprogress && c->connect_ms <= 15000,
          "a request without its limits (connection %ld ms, %ld bytes for %ld s)", c->connect_ms, c->low_limit, c->low_s);
    CHECK(first_host ? !strncmp(c->url, UPD_DOWNLOAD_PREFIX, strlen(UPD_DOWNLOAD_PREFIX)) : !strcmp(c->url, k_assets),
          "the address asked: %s", c->url);
    CURLcode r = CURLE_OK;
    int kind = n < SCRIPT ? W.script[n] : W.rest;
    pass((u64)W.dns_ms); /* the lookup blocks: no callback */
    if ((W.no_name && n + 1 >= W.no_name) || (W.lookup_breaks && g_soc_changed)) r = CURLE_COULDNT_RESOLVE_HOST;
    else {
        c->t_name = us_since(c);
        if (g_now - c->t0 >= (u64)c->connect_ms) r = CURLE_OPERATION_TIMEDOUT; /* before a socket is made */
    }
    if (!r) {
        g_sock.open = 1;
        g_sock.touched = 0;
        g_sock.rcv = 8192;
        if (c->sock && c->sock(NULL, 7, CURLSOCKTYPE_IPCXN) != CURL_SOCKOPT_OK) r = CURLE_COULDNT_CONNECT;
        q->touched = g_sock.touched;
        if ((q->touched && W.mute_buffer && g_sock.rcv >= W.mute_buffer) || g_start_spoiled) kind = K_MUTE;
        if (!wifi()) kind = K_NO_TCP;
        if (r) ;
        else if (kind == K_REFUSED) {
            pass(40);
            c->oserr = 111;
            r = CURLE_COULDNT_CONNECT;
        } else if (kind == K_NO_TCP) r = no_connection(c);
        else {
            r = silence(c, 60);
            if (!r && c->tls) c->tls(c, NULL, c->tls_u);
            curl_off_t tcp = us_since(c);
            if (!r && kind == K_MUTE) r = no_connection(c);
            if (!r && kind == K_TLS_ERR) r = CURLE_SSL_CONNECT_ERROR;
            if (!r) r = silence(c, 600);
            if (!r && g_now - c->t0 >= (u64)c->connect_ms) r = CURLE_OPERATION_TIMEDOUT;
            if (!r) { /* curl's own times: only now */
                c->t_tcp = tcp;
                c->t_tls = us_since(c);
                r = answer(c, kind, first_host);
            }
        }
        g_sock.open = 0;
    }
    q->kind = kind;
    q->curl = (int)r;
    q->ms = g_now - c->t0;
    return r;
}

typedef struct CURLMsg {
    union {
        CURLcode result;
    } data;
} CURLMsg;
typedef struct CURLM {
    CURL *c;
    CURLMsg msg;
} CURLM;
static CURLM *curl_multi_init(void) {
    multi_open++;
    return calloc(1, sizeof(CURLM));
}
static CURLMcode curl_multi_add_handle(CURLM *m, CURL *c) {
    m->c = c;
    return CURLM_OK;
}
static CURLMcode curl_multi_perform(CURLM *m, int *running) {
    m->msg.data.result = curl_easy_perform(m->c);
    *running = 0;
    return CURLM_OK;
}
static const CURLMsg *curl_multi_info_read(CURLM *m, int *left) {
    *left = 0;
    return &m->msg;
}
static CURLMcode curl_multi_poll(CURLM *m, void *fds, unsigned nfds, int ms, int *n) {
    (void)m, (void)fds, (void)nfds, (void)ms;
    *n = 0;
    CHECK(0, "a wait after the transfer's end");
    return CURLM_OUT_OF_MEMORY;
}
static CURLMcode curl_multi_remove_handle(CURLM *m, CURL *c) {
    CHECK(m->c == c, "another transfer removed");
    m->c = NULL;
    return CURLM_OK;
}
static CURLMcode curl_multi_cleanup(CURLM *m) {
    CHECK(!m->c, "the multi handle freed with its transfer");
    multi_open--;
    free(m);
    return CURLM_OK;
}

/* ---- AM, FS, APT, PTMU, threads ---- */
#define ARCHIVE_SDMC 9
#define PATH_EMPTY 1
#define PATH_ASCII 3
#define FS_OPEN_READ 1
#define MEDIATYPE_SD 1
#define fsMakePath(t, p) (p)
#define UPD_TID 0x000400000FF35E00ULL
typedef struct AM_TitleInfo {
    u64 titleID;
} AM_TitleInfo;
static u8 g_fed[FSIZE];
static u32 g_fed_n;
static int g_installed_ok, g_imports, g_finishes;
static MFile *g_cia_open;
static int home_allowed = 1, sleep_allowed = 1;
static Result amInit(void) { return 0; }
static void amExit(void) {}
static Result FSUSER_OpenFileDirectly(Handle *h, int a, const char *ap, const char *p, int f, int at) {
    char full[UPD_DL_FILE_PATH_MAX];
    (void)a, (void)ap, (void)f, (void)at;
    snprintf(full, sizeof full, "sdmc:%s", p);
    g_cia_open = fs_find(full);
    *h = 1;
    return g_cia_open ? 0 : -1;
}
static Result FSFILE_Close(Handle h) {
    (void)h;
    return 0;
}
static Result AM_GetCiaFileInfo(int m, AM_TitleInfo *t, Handle h) {
    (void)m, (void)h;
    t->titleID = UPD_TID;
    return 0;
}
static Result AM_GetCiaRequiredSpace(u64 *r, int m, Handle h) {
    (void)m, (void)h;
    *r = FSIZE;
    return 0;
}
static Result AM_StartCiaInstall(int m, Handle *h) {
    (void)m;
    CHECK(!ac_open && !soc_open, "the installer started with the network open");
    CHECK(!home_allowed && !sleep_allowed, "the installer started without HOME and sleep held");
    g_imports++;
    g_fed_n = 0;
    *h = 2;
    return 0;
}
static Result AM_StartCiaInstallOverwrite(Handle *h, int m) { return AM_StartCiaInstall(m, h); }
static Result AM_CancelCIAInstall(Handle h) {
    (void)h;
    return 0;
}
static Result AM_FinishCiaInstall(Handle h) {
    (void)h;
    g_finishes++;
    g_installed_ok = g_fed_n == FSIZE && !memcmp(g_fed, g_good, FSIZE);
    CHECK(g_installed_ok, "bytes installed that are not the signed file");
    return 0;
}
static Result FSFILE_Read(Handle h, u32 *rd, u64 off, void *b, u32 n) {
    (void)h;
    *rd = off + n <= g_cia_open->n ? n : 0;
    memcpy(b, g_cia_open->b + off, *rd);
    return 0;
}
static Result FSFILE_Write(Handle h, u32 *wr, u64 off, const void *b, u32 n, u32 fl) {
    (void)h, (void)fl;
    if (off + n > FSIZE) return -1;
    memcpy(g_fed + off, b, n);
    g_fed_n = (u32)off + n;
    *wr = n;
    return 0;
}
static bool aptIsHomeAllowed(void) { return home_allowed != 0; }
static bool aptIsSleepAllowed(void) { return sleep_allowed != 0; }
static void aptSetHomeAllowed(bool b) { home_allowed = b; }
static void aptSetSleepAllowed(bool b) { sleep_allowed = b; }
static int envIsHomebrew(void) { return 0; }
static Result APT_GetProgramID(u64 *p) {
    *p = UPD_TID;
    return 0;
}
static Result ptmuInit(void) { return 0; }
static void ptmuExit(void) {}
static Result PTMU_GetBatteryLevel(u8 *l) {
    *l = 5;
    return 0;
}
static Result PTMU_GetBatteryChargeState(u8 *c) {
    *c = 0;
    return 0;
}
static Result PTMU_GetAdapterState(bool *a) {
    *a = false;
    return 0;
}
static void *threadCreate(void (*fn)(void *), void *a, size_t s, int p, int core, bool det) {
    (void)s, (void)p, (void)core, (void)det;
    fn(a); /* the page turns whenever it waits (pass) */
    g_worker_end = g_now;
    return &g_now;
}

/* ---- update.c's side of step 1, as step 2 reads it ---- */
#define UPD_INSTALL 1
#define UPD_FLAVOUR UPD_FL_NORMAL
#define UPD_DL_PREFIX UPD_DOWNLOAD_PREFIX
#define UPD_DL_TEST_HOST NULL
#define UPD_SOC_SIZE 0x40000u
#define UPD_WIFI_MS 10000u
static const char k_install_marker[] = "the download check", k_protocols[] = "https";
static struct {
    int update_install_overwrite, update_rcvbuf, update_rcvbuf_given, update_wait;
} g_cfg;
static int g_use_file = 1, g_slot_done = 1, g_dirty, g_dirty_plain; /* update.txt's */
static UpdFlavourState g_st;
static char g_old[UPD_STATE_MAX];
static size_t g_old_n;
static struct {
    struct {
        UpdFile file;
    } m;
} g_out;
static int g_seen = 1;
static UpdResult g_res = UPD_R_NEWER;
static UpdVersion g_fresh = {{0, 3, 1}};
static void text_args(UpdTextArgs *a, const UpdVersion *v) {
    memset(a, 0, sizeof *a);
    a->newer = *v;
}

#define FILE HFILE
#define fopen h_fopen
#define setvbuf h_setvbuf
#define fseek h_fseek
#define fwrite h_fwrite
#define fread h_fread
#undef ferror
#define ferror h_ferror
#undef fgetc
#define fgetc h_fgetc
#define fclose h_fclose
#define remove h_remove
#define rename h_rename
#define memalign h_memalign
#define free h_free
#include "update_download_frag.inc"
#undef FILE
#undef setvbuf
#undef free
static int short_waits(void) { return g_cfg.update_wait && !g_net_own; }

/* update.txt as a start would read it: the file, or the complete update.tmp of a write cut short */
static const char *state_text(void) {
    static char t[UPD_STATE_MAX + 1];
    MFile *f = fs_find(UPD_FILE);
    if (!f) f = fs_find(UPD_TMP);
    const u32 n = f ? f->n < UPD_STATE_MAX ? f->n : UPD_STATE_MAX : 0;
    if (n) memcpy(t, f->b, n);
    t[n] = 0;
    return t;
}
static MFile *put_file(const char *name, const char *text, size_t n) {
    MFile *f = fs_find(name);
    if (!f) f = fs_new(name);
    memcpy(f->b, text, n);
    f->n = (u32)n;
    return f;
}
#define PLAIN_LINE "sarecomp3ds plain " SA_VERSION "\n"
static char g_looked[UPD_STATE_MAX + 1];

/* ---- the page: warpmenu_install_page's turn ---- */
static int g_states[UPI_COUNT];
static UpdInstView g_view;
static void page_turn(void) {
    static int inside;
    if (W.look_at && g_now >= W.look_at) {
        snprintf(g_looked, sizeof g_looked, "%s", state_text());
        W.look_at = 0;
    }
    if (inside || g_closed) return;
    if (W.home_at && g_now >= W.home_at && g_now < W.home_at + W.home_ms) return; /* in the HOME Menu */
    inside = 1;
    if (W.exit_at && g_now >= W.exit_at && ix_get(&g_ix_state) != UPI_INSTALL) {
        update_install_exit();
        update_pause(); /* the app's own end follows at once: what the worker does later is not seen any more */
        g_closed = 1;
    } else {
        int st = update_install_view(&g_view);
        g_connect_again += st == UPI_CONNECT && g_states[UPI_DOWNLOAD];
        g_states[st]++;
        if (W.spoil_hash && g_ix_sha_n > 50000) {
            g_ix_sha.h[3] ^= 1u << 9;
            W.spoil_hash = 0;
        }
        if (W.b_at && !g_b_done && g_now >= W.b_at && g_view.b_stops) {
            update_install_stop();
            g_b_done = 1;
            g_b_time = g_now;
        }
    }
    inside = 0;
}

/* ---- one update, from the question's yes until the page can be left ---- */
typedef struct Res {
    int st, tries, conns, touched;
    u64 ms;
    int64_t part;
} Res;
static char g_part[UPD_DL_FILE_PATH_MAX], g_cia[UPD_DL_FILE_PATH_MAX];
static int g_only_plain; /* this session's memory, kept by the check itself, */
static int g_card_plain; /* and what the SD card must know of it at the next start */
static int count(const char *s) {
    int n = 0;
    for (const char *p = g_log; (p = strstr(p, s)); p += strlen(s)) n++;
    return n;
}
/* what an earlier update left: the part, or the whole file, checked and named .cia, when B came before the installer */
static MFile *kept(void) {
    MFile *f = fs_find(g_part);
    return f ? f : fs_find(g_cia);
}
static int64_t part_size(void) {
    MFile *f = kept();
    return f ? (int64_t)f->n : -1;
}
static Res update(void) {
    Res r;
    const int64_t before = part_size();
    const int unreadable = before > 0 && (kept()->bad || kept()->shut);
    memset(&r, 0, sizeof r);
    g_conns = g_net_opens = g_whole = g_wrong_sent = g_closed = g_b_done = g_connect_again = 0;
    g_body_bytes = 0;
    g_installed_ok = g_imports = g_finishes = 0;
    g_logn = 0;
    g_log[0] = 0;
    memset(g_states, 0, sizeof g_states);
    const u64 t0 = g_now;
    g_deadline = t0 + 4 * 3600000;
    update_install_begin();
    r.st = ix_get(&g_ix_state);
    r.ms = g_worker_end - t0;
    for (int i = 0; i < 3; i++) pass((u64)W.page_ms);
    W.home_at = 0;
    pass((u64)W.page_ms); /* back from the HOME Menu at the latest now */
    r.tries = g_net_opens;
    r.conns = g_conns;
    r.part = part_size();
    for (int i = 0; i < g_conns; i++) r.touched += g_conn[i].touched != 0;

    /* what always holds */
    CHECK(!ix_get(&g_ix_running), "the worker still runs");
    CHECK(!ac_open && !ssl_open && !soc_open && !cg_open && !easy_open && !g_sbuf[0] && !g_sbuf[1] && !g_files_open,
          "left open: ac %d sslc %d soc %d curl %d request %d buffer %d files %d", ac_open, ssl_open, soc_open, cg_open, easy_open,
          (g_sbuf[0] != NULL) + (g_sbuf[1] != NULL), g_files_open);
    g_soc_block = NULL; /* by the next Update now it has long let go */
    CHECK(home_allowed && sleep_allowed, "HOME or sleep still held");
    CHECK(r.tries <= 2 && r.conns <= 20, "%d tries, %d requests", r.tries, r.conns);
    for (int i = 0; i < g_conns; i++) {
        if (g_conn[i].tries > 1) CHECK(!g_conn[i].touched, "the second try changed a socket (request %d)", i + 1);
        if (g_only_plain) CHECK(!g_conn[i].touched, "a socket changed after a try with the buffer had failed (request %d)", i + 1);
    }
    if (!g_cfg.update_rcvbuf)
        CHECK(r.tries <= 1 && !r.touched && !strstr(g_log, "saved"), "no buffer asked for: %d tries, %d changed sockets, log:\n%s", r.tries,
              r.touched, g_log);
    if (r.tries > 1) g_only_plain = 1;
    if (r.tries > 1 && !g_cfg.update_rcvbuf_given && (W.card == CARD_OK || W.card == CARD_NO_RENAME)) g_card_plain = 1;
    CHECK(!g_card_plain || strstr(state_text(), PLAIN_LINE), "a failed buffer is not in update.txt: \"%s\"", state_text());
    if (g_closed || g_b_done) CHECK(r.st == UPI_STOPPED || r.st == UPI_DONE || r.st >= UPI_F_OFFLINE, "state %s after B", upd_inst_name((UpdInst)r.st));
    if (g_b_done && g_b_time <= g_worker_end && r.st != UPI_DONE)
        CHECK(g_worker_end - g_b_time <= (u64)W.dns_ms + 1000, "B at %llu, the worker ended at %llu", (unsigned long long)g_b_time,
              (unsigned long long)g_worker_end);
    if (!g_body_bytes) /* no byte of a file or a page: the waits alone */
        CHECK(r.ms <= 5000 + 10000 + 2 * 3000 + 1000 + (u64)r.conns * ((u64)W.dns_ms + 15000 + 31000), "%llu ms without a byte",
              (unsigned long long)r.ms);
    CHECK((r.st == UPI_DONE) == (g_installed_ok != 0) && g_finishes == g_installed_ok, "state %s, installed %d", upd_inst_name((UpdInst)r.st),
          g_installed_ok);
    if (r.st == UPI_DONE) CHECK(r.part < 0 && !fs_find(g_cia), "a file left after the install");
    else if (r.st == UPI_F_NET || r.st == UPI_STOPPED || r.st == UPI_F_BUSY || r.st == UPI_F_ANSWER || r.st == UPI_F_OFFLINE) {
        int is416 = 0;
        for (int i = 0; i < g_conns; i++) is416 |= g_conn[i].kind == K_416 && g_conn[i].from;
        if (!g_whole && !unreadable && !is416 && before > 0) CHECK(r.part >= before, "the kept part went from %lld to %lld bytes (%s)", (long long)before,
                                                     (long long)r.part, upd_inst_name((UpdInst)r.st));
        static int poisoned; /* a byte changed on the way is in the part until its hash refuses it */
        if (before <= 0 || g_whole) poisoned = 0;
        poisoned |= g_wrong_sent;
        if (r.part > 0 && !poisoned) CHECK(!memcmp(kept()->b, g_good, (size_t)r.part), "the kept part is not the file's beginning");
    }
    /* the log: one line a request, one for the second try, one reason, never an address */
    CHECK(count("update: install request ") == r.conns || (g_closed && count("update: install request ") < r.conns),
          "%d requests, %d lines:\n%s", r.conns, count("update: install request "), g_log);
    CHECK(count("a second one with plain sockets") == (r.tries > 1) || g_closed, "%d tries, the second's line %d times", r.tries,
          count("a second one with plain sockets"));
    CHECK(count("update: install failed: ") <= 1 && (r.st < UPI_F_OFFLINE || g_closed || count("update: install failed: ") == 1),
          "state %s, its reason %d times", upd_inst_name((UpdInst)r.st), count("update: install failed: "));
    CHECK(!strchr(g_log, '?') && !strstr(g_log, "SECRET") && !strstr(g_log, "://"), "an address in the log:\n%s", g_log);
    W.b_at = W.exit_at = 0;
    return r;
}

/* a new start of the game (the SD card stays); tv: with update_test_version in config.txt */
static int g_tv;
static void new_session(void) {
    g_ix_started = 0;
    ix_set(&g_ix_state, 0);
    g_ix_plain = 0;
    g_ix_reqs = g_ix_req_logged = g_ix_tries = g_ix_try_logged = 0;
    g_dirty = g_dirty_plain = 0;
    g_use_file = !g_tv;
    load_state(); /* the slot's */
    g_only_plain = g_card_plain && !g_cfg.update_rcvbuf_given;
    g_start_spoiled = 0;
    g_soc_total = 1; /* the start's check opened it once */
}
/* a new scenario: an empty card, a good network; 32 KB as the default (the app's own: shipped) */
static void fresh(const char *name) {
    g_name = name;
    memset(g_fs, 0, sizeof g_fs);
    memset(&W, 0, sizeof W);
    W.dns_ms = 40;
    W.kbs = 400;
    W.page_ms = 100;
    g_cfg.update_rcvbuf = 32768;
    g_cfg.update_rcvbuf_given = 0;
    g_cfg.update_wait = 20;
    g_net_own = 0;
    g_card_plain = g_tv = 0;
    g_looked[0] = 0;
    g_now += 100000;
    new_session();
}
static void rest_of_world(int kind) {
    for (int i = 0; i < SCRIPT; i++) W.script[i] = kind;
    W.rest = kind;
}
static void keep_part(u32 n) { put_file(g_part, (const char *)g_good, n); } /* a part of n bytes from an earlier session */
static void line(const Res *r) {
    printf("%-74s %-9s tries %d requests %d (%d changed) %6.1f s\n", g_name, upd_inst_name((UpdInst)r->st), r->tries, r->conns, r->touched,
           (double)r->ms / 1000);
}
#define WANT(R, STATE, TRIES, CONNS, TOUCHED, MIN_MS, MAX_MS) \
    do { \
        line(&(R)); \
        CHECK((R).st == (STATE) && (R).tries == (TRIES) && (R).conns == (CONNS) && (R).touched == (TOUCHED) && (R).ms >= (MIN_MS) && \
                  (R).ms <= (MAX_MS), \
              "want %s, tries %d, requests %d (%d changed), %llu to %llu ms; log:\n%s", upd_inst_name(STATE), TRIES, CONNS, TOUCHED, \
              (unsigned long long)(MIN_MS), (unsigned long long)(MAX_MS), g_log); \
    } while (0)

/* ---- the game as it ships ---- */
static void shipped(const char *name) { /* no line in config.txt */
    fresh(name);
    g_cfg.update_rcvbuf = SHIPPED_RCVBUF;
}
static void no_line(void) {
    CHECK(!fs_find(UPD_FILE) && !fs_find(UPD_TMP), "update.txt was written: \"%s\"", state_text());
}
static void as_it_ships(void) {
    Res r;
    shipped("as it ships: a good network");
    r = update();
    WANT(r, UPI_DONE, 1, 2, 0, 1000, 5000);
    CHECK(strstr(g_log, "request 1 to github.com from 0 (plain socket): name 40, connected 100 (0 waits, 0 ended), "
                        "handshake 700, first byte 730, end 730 ms; http 302, 0 KB, 0 KB/s, curl 0\n"),
          "the first request's line:\n%s", g_log);
    no_line();
    shipped("as it ships: a console on which no changed socket would work");
    W.mute_buffer = W.lookup_breaks = W.spoils_start = 1;
    r = update();
    WANT(r, UPI_DONE, 1, 2, 0, 1000, 5000);
    no_line();
    /* what the network can do to the one try: how long the player waits, which page he gets, what stays on the card.
     * Then the network is well, and the next Update now goes on from there, in the same start and after a new one */
    static const struct {
        const char *name;
        int first, second, dns_ms, no_name, no_wifi, no_soc; /* the world: what each host does, ... */
        UpdInst st;
        int conns;
        u64 min, max;
        u32 before, after; /* the part's bytes */
        const char *page;
    } k[] = {
#define NET_PAGE "no internet, or GitHub did not answer in time. What came so far stays on the SD card"
        {"nobody answers the connection", K_NO_TCP, 0, 40, 0, 0, 0, UPI_F_NET, 1, 15000, 15500, 4321, 4321, NET_PAGE},
        {"the connection is taken, no more", K_MUTE, 0, 40, 0, 0, 0, UPI_F_NET, 1, 15000, 15500, 4321, 4321, NET_PAGE},
        {"the connection is refused", K_REFUSED, 0, 40, 0, 0, 0, UPI_F_NET, 1, 0, 500, 4321, 4321, NET_PAGE},
        {"the handshake fails", K_TLS_ERR, 0, 40, 0, 0, 0, UPI_F_NET, 1, 0, 500, 4321, 4321, NET_PAGE},
        {"the request is not answered", K_SILENT, 0, 40, 0, 0, 0, UPI_F_NET, 1, 30000, 31500, 4321, 4321, NET_PAGE},
        {"the most silence", K_SILENT, 0, 14000, 0, 0, 0, UPI_F_NET, 1, 44000, 45500, 4321, 4321, NET_PAGE},
        {"the file's host is mute", K_OK, K_MUTE, 40, 0, 0, 0, UPI_F_NET, 2, 15000, 16500, 4321, 4321, NET_PAGE},
        {"the file stops coming half way", K_OK, K_STALL, 40, 0, 0, 0, UPI_F_NET, 2, 31000, 37000, 0, FSIZE / 2, NET_PAGE},
        {"the connection breaks half way", K_OK, K_CUT, 40, 0, 0, 0, UPI_F_NET, 2, 1000, 7000, 0, FSIZE / 2, NET_PAGE},
        {"the server ends half way", K_OK, K_SHORT, 40, 0, 0, 0, UPI_F_NET, 2, 1000, 7000, 0, FSIZE / 2, NET_PAGE},
        {"no name is found", K_OK, 0, 40, 1, 0, 0, UPI_F_NET, 1, 0, 500, 4321, 4321, NET_PAGE},
        {"Wi-Fi is off", K_OK, 0, 40, 0, 1, 0, UPI_F_OFFLINE, 0, 5000, 5600, 4321, 4321, "The console is not online."},
        {"soc does not open", K_OK, 0, 40, 0, 0, 1, UPI_F_MEMORY, 0, 3000, 3500, 4321, 4321, "The update could not start"},
        {"GitHub is busy", K_BUSY, 0, 40, 0, 0, 0, UPI_F_BUSY, 1, 500, 2000, 4321, 4321, "GitHub was busy."},
        {"a Wi-Fi sign-in page", K_LOGIN, 0, 40, 0, 0, 0, UPI_F_ANSWER, 1, 500, 2000, 4321, 4321, "did not send the expected file"}};
    for (int i = 0; i < 2 * (int)(sizeof k / sizeof k[0]); i++) {
        const int c = i / 2, again = i % 2;
        char n[80];
        snprintf(n, sizeof n, "as it ships: %s%s", k[c].name, again ? ", new start" : "");
        shipped(n);
        W.script[0] = k[c].first, W.script[1] = k[c].second;
        W.dns_ms = k[c].dns_ms, W.no_name = k[c].no_name, W.soc_opens = k[c].no_soc;
        if (k[c].no_wifi) W.off_from = g_now, W.off_to = g_now + 10000000;
        if (k[c].before) keep_part(k[c].before);
        r = update();
        WANT(r, k[c].st, 1, k[c].conns, 0, k[c].min, k[c].max);
        CHECK(!strcmp(g_view.title, "Update stopped") && strstr(g_view.body, k[c].page) && g_view.row && !strcmp(g_view.row, "OK"),
              "the page: %s: %s", g_view.title, g_view.body);
        CHECK(r.part == (int64_t)k[c].after, "the part has %lld bytes", (long long)r.part);
        rest_of_world(K_OK);
        W.dns_ms = 40, W.no_name = W.soc_opens = 0, W.off_from = W.off_to = 0;
        if (again) new_session();
        r = update();
        WANT(r, UPI_DONE, 1, 2, 0, 500, 5000);
        CHECK(g_conn[0].from == k[c].after, "it went on from %llu", (unsigned long long)g_conn[0].from);
        no_line();
    }
    for (int i = 0; i < 4; i++) { /* B, or the game is closed, in the first silence: nothing of it is left behind */
        shipped(i & 1 ? "as it ships: closed in the first silence, then a new start" : "as it ships: B in the first silence, then once more");
        W.script[0] = i & 2 ? K_SILENT : K_MUTE;
        if (i & 1) W.exit_at = g_now + 4000;
        else W.b_at = g_now + 4000;
        r = update();
        WANT(r, UPI_STOPPED, 1, 1, 0, 4000, 4500);
        rest_of_world(K_OK);
        if (i & 1) new_session();
        r = update();
        WANT(r, UPI_DONE, 1, 2, 0, 1000, 5000);
        no_line();
    }
}

/* ---- with 32 KB as the default ---- */
static void scenarios(void) {
    Res r;
    fresh("a good network");
    r = update();
    WANT(r, UPI_DONE, 1, 2, 2, 1000, 5000);
    CHECK(strstr(g_log, "request 1 to github.com from 0 (receive buffer 8192, asked 32768, now 32768): name 40, "
                        "connected 100 (0 waits, 0 ended), handshake 700, first byte 730, end 730 ms; http 302, 0 KB, 0 KB/s, curl 0\n"),
          "the first request's line:\n%s", g_log);
    CHECK(!fs_find(UPD_FILE) && !fs_find(UPD_TMP), "a good download wrote update.txt: %s", state_text());

    /* the fault of 0.3.0's tests, and the test that would have caught it */
    fresh("the server takes the first connection and never answers, then answers");
    W.script[0] = K_MUTE;
    r = update();
    WANT(r, UPI_DONE, 2, 3, 1, 8000, 13000);
    CHECK(strstr(g_log, "request 1 to github.com from 0 (receive buffer 8192, asked 32768, now 32768): name 40, "
                        "connected 100 (0 waits, 0 ended), handshake -, first byte -, end 8000 ms; http 0, 0 KB, 0 KB/s, curl 28\n") &&
              strstr(g_log, "request 2 to github.com from 0 (plain socket): name 40"),
          "the requests' lines:\n%s", g_log);
    fresh("no socket with a changed buffer ever gets an answer");
    W.mute_buffer = 1;
    W.soc_end = (int)0xD8A0B3F8;
    r = update();
    WANT(r, UPI_DONE, 2, 3, 1, 8000, 13000);
    CHECK(strstr(g_log, "a second one with plain sockets (soc closed D8A0B3F8)\n"), "how soc closed:\n%s", g_log);
    fresh("only 64 KB gets no answer: 32 KB works at once");
    W.mute_buffer = 65536;
    r = update();
    WANT(r, UPI_DONE, 1, 2, 2, 1000, 5000);
    fresh("the same with update_rcvbuf=65536");
    W.mute_buffer = 65536;
    g_cfg.update_rcvbuf = 65536;
    r = update();
    WANT(r, UPI_DONE, 2, 3, 1, 8000, 13000);
    fresh("only the file's host gives a changed socket no answer");
    W.script[1] = K_MUTE;
    r = update();
    WANT(r, UPI_DONE, 2, 4, 2, 8000, 14000);

    /* with a part of an earlier session: it is hashed once, not again for the second try */
    fresh("a kept part, and no answer to a changed socket");
    W.mute_buffer = 1;
    keep_part(100000);
    r = update();
    WANT(r, UPI_DONE, 2, 3, 1, 8000, 13000);
    CHECK(g_conn[2].from == 100000, "the second try asked from %llu", (unsigned long long)g_conn[2].from);
    CHECK(strstr(g_log, "hash of the kept part 0.0 s 97 KB"), "the kept part's hash:\n%s", g_log);

    /* after the first bytes: the second try goes on from the last one */
    static const struct {
        int kind;
        const char *n;
        int min, max;
    } mid[] = {{K_CUT, "the connection breaks half way", 1000, 7000},
               {K_SHORT, "the server ends half way", 1000, 7000},
               {K_STALL, "the file stops coming half way", 31000, 37000}};
    for (int i = 0; i < 3; i++) {
        fresh(mid[i].n);
        W.script[1] = mid[i].kind;
        r = update();
        WANT(r, UPI_DONE, 2, 4, 2, mid[i].min, mid[i].max);
        CHECK(g_conn[2].from == FSIZE / 2 && g_conn[3].from == FSIZE / 2, "the second try asked from %llu", (unsigned long long)g_conn[2].from);
        CHECK(!strstr(g_log, "hash of the kept part"), "the bytes just written were read again:\n%s", g_log);
        CHECK(g_connect_again, "the page never went back to Connecting");
    }
    fresh("under 1 KB a second for 30 s, then a good second try");
    W.script[1] = K_SLOW;
    r = update();
    WANT(r, UPI_DONE, 2, 4, 2, 30000, 38000);
    fresh("a slow network that is not broken: 5 KB a second");
    W.kbs = 5;
    r = update();
    WANT(r, UPI_DONE, 1, 2, 2, 50000, 70000);

    /* both tries fail: the longest waits (and the part stays) */
    fresh("nobody ever answers a connection");
    rest_of_world(K_NO_TCP);
    keep_part(4321);
    r = update();
    WANT(r, UPI_F_NET, 2, 2, 1, 23000, 23500);
    CHECK(strstr(g_view.body, "no internet, or GitHub did not answer in time") && !strcmp(g_view.row, "OK"), "the page: %s", g_view.body);
    r = update();
    WANT(r, UPI_F_NET, 1, 1, 0, 15000, 15500);
    fresh("every connection is taken, no request answered");
    rest_of_world(K_SILENT);
    r = update();
    WANT(r, UPI_F_NET, 2, 2, 1, 60000, 63000);
    fresh("the most silence: late connections (7 s, then 14 s), then nothing");
    rest_of_world(K_SILENT);
    W.dns_ms = 7000;
    r = update();
    WANT(r, UPI_F_NET, 2, 2, 1, 74000, 77000);

    /* a lookup runs inside soc: once this try has changed a socket, its failure may be our doing */
    fresh("a changed socket, and no name is found until soc is opened anew");
    W.lookup_breaks = 1;
    r = update();
    WANT(r, UPI_DONE, 2, 4, 1, 1500, 6000);
    fresh("the name of the file's host is not found, nor any after it");
    W.no_name = 2;
    r = update();
    WANT(r, UPI_F_NET, 2, 3, 1, 700, 2000);
    W.no_name = 0;
    r = update();
    WANT(r, UPI_DONE, 1, 2, 0, 1000, 5000);

    /* the worst console: a changed socket spoils soc until the game is closed, the plain second try with it. The next
     * start is plain from its first request, and so is every later one of this version */
    fresh("a changed socket spoils the network for the whole start");
    W.spoils_start = 1;
    W.look_at = g_now + 8200;
    r = update();
    WANT(r, UPI_F_NET, 2, 2, 1, 23000, 23500);
    CHECK(strstr(g_log, "update: install: plain sockets from now on, at later starts too\nupdate: update.txt saved (") &&
              !strcmp(state_text(), PLAIN_LINE),
          "what is kept: \"%s\"; log:\n%s", state_text(), g_log);
    CHECK(!strcmp(g_looked, PLAIN_LINE), "0.2 s into the second try update.txt said: \"%s\"", g_looked);
    r = update();
    WANT(r, UPI_F_NET, 1, 1, 0, 15000, 15500);
    for (int i = 0; i < 2; i++) {
        new_session();
        r = update();
        WANT(r, UPI_DONE, 1, 2, 0, 1000, 5000);
        CHECK(count("update: install: plain sockets (remembered)\n") == 1 && !strstr(g_log, "saved") && !strcmp(state_text(), PLAIN_LINE),
              "a later start: \"%s\"; log:\n%s", state_text(), g_log);
    }
    fresh("B at 5 s of the first silence, then a new start: plain at once");
    W.mute_buffer = 1;
    W.b_at = g_now + 5000;
    r = update();
    WANT(r, UPI_STOPPED, 1, 1, 1, 5000, 5500);
    new_session();
    r = update();
    WANT(r, UPI_DONE, 1, 2, 0, 1000, 5000);
    fresh("the app closes in the second try: the next start is plain");
    W.mute_buffer = 1;
    W.exit_at = g_now + 8300;
    r = update();
    WANT(r, UPI_STOPPED, 2, 2, 1, 8000, 9000);
    new_session();
    r = update();
    WANT(r, UPI_DONE, 1, 2, 0, 1000, 5000);
    /* update.txt says nothing for this version, or cannot be read: not remembered, and nothing else happens */
    static const char *const other_text[] = {
        "", "rubbish \x01\xFF without an end", "sarecomp3ds plain 0.0.1\n", "sarecomp3ds plain\n", "sarecomp3ds plain x\n",
        "sarecomp3ds plain " SA_VERSION " 1\n", "sarecomp3ds-3d plain " SA_VERSION "\n", "sarecomp3ds announced " SA_VERSION "\n"};
    for (int i = 0; i < 11; i++) {
        fresh("update.txt has no such line for this version: the buffer is asked for");
        if (i < 8) put_file(UPD_FILE, other_text[i], strlen(other_text[i]));
        else { /* the line is there, in a file that is too long, cannot be read, cannot be opened */
            static char big[UPD_STATE_MAX + 100];
            memset(big, '\n', sizeof big);
            memcpy(big, PLAIN_LINE, strlen(PLAIN_LINE));
            MFile *f = put_file(UPD_FILE, big, i == 8 ? sizeof big : strlen(PLAIN_LINE));
            f->bad = i == 9 ? 5 : 0;
            f->shut = i == 10;
        }
        new_session();
        r = update();
        WANT(r, UPI_DONE, 1, 2, 2, 1000, 5000);
        CHECK(!strstr(g_log, "remembered") && !strstr(g_log, "saved"), "file %d:\n%s", i, g_log);
    }
    fresh("only the complete update.tmp of a write cut short: remembered");
    put_file(UPD_TMP, PLAIN_LINE, strlen(PLAIN_LINE));
    new_session();
    r = update();
    WANT(r, UPI_DONE, 1, 2, 0, 1000, 5000);
    /* the card does not take the line: the update still runs */
    static const struct {
        int card;
        const char *log;
    } nosave[] = {{CARD_NO_CREATE, "NOT saved (at write)"}, {CARD_SHORT, "NOT saved (at write)"}, {CARD_FLIP, "NOT saved (at read back)"},
                  {CARD_NO_RENAME, "NOT saved (at rename)"}};
    for (int i = 0; i < 4; i++) {
        fresh("the SD card does not take the line: the update still runs");
        W.mute_buffer = 1;
        W.card = nosave[i].card;
        r = update();
        WANT(r, UPI_DONE, 2, 3, 1, 8000, 13000);
        CHECK(count(nosave[i].log) == 1 && count("NOT saved") == 1, "card fault %d:\n%s", nosave[i].card, g_log);
        CHECK(!strcmp(state_text(), nosave[i].card == CARD_NO_RENAME ? PLAIN_LINE : ""), "card fault %d left \"%s\"", nosave[i].card,
              state_text());
    }
    /* update_rcvbuf= in config.txt: a test asks again, and what it did is not kept */
    fresh("update_rcvbuf=32768 given after a failure that is remembered: it asks");
    put_file(UPD_FILE, PLAIN_LINE, strlen(PLAIN_LINE));
    g_cfg.update_rcvbuf_given = 1;
    new_session();
    r = update();
    WANT(r, UPI_DONE, 1, 2, 2, 1000, 5000);
    CHECK(!strcmp(state_text(), PLAIN_LINE), "the key changed update.txt: \"%s\"", state_text());
    fresh("update_rcvbuf=65536 fails; a start without the line asks for the default");
    W.mute_buffer = 65536;
    g_cfg.update_rcvbuf = 65536, g_cfg.update_rcvbuf_given = 1;
    r = update();
    WANT(r, UPI_DONE, 2, 3, 1, 8000, 13000);
    CHECK(!fs_find(UPD_FILE) && !fs_find(UPD_TMP), "the key's failure was kept: \"%s\"", state_text());
    g_cfg.update_rcvbuf = 32768, g_cfg.update_rcvbuf_given = 0;
    new_session();
    r = update();
    WANT(r, UPI_DONE, 1, 2, 2, 1000, 5000);
    /* update_test_version: this line is written and read all the same, the check's own stay as they are */
    fresh("with update_test_version: remembered too, the check's lines untouched");
    static const char lines[] = "sarecomp3ds-3d announced 0.2.0\nsarecomp3ds announced 0.2.0\nsarecomp3ds known 0.2.0 2 1766480000\n";
    put_file(UPD_FILE, lines, sizeof lines - 1);
    g_tv = 1;
    new_session();
    CHECK(!g_st.has_announced && !g_st.has_known, "a test uses the check's kept lines");
    g_st.has_known = g_st.has_announced = 1; /* the test's own answer */
    g_st.known = g_st.announced = (UpdVersion){{9, 9, 9}};
    g_st.known_seq = 99;
    g_dirty = 1;
    g_logn = 0, g_log[0] = 0;
    update_pause();
    CHECK(!strcmp(state_text(), lines) && !strstr(g_log, "saved"), "a test wrote its answer: \"%s\"", state_text());
    g_dirty = 1;
    W.spoils_start = 1;
    r = update();
    WANT(r, UPI_F_NET, 2, 2, 1, 23000, 23500);
    CHECK(!strncmp(state_text(), lines, sizeof lines - 1) && !strcmp(state_text() + sizeof lines - 1, PLAIN_LINE),
          "update.txt after it: \"%s\"", state_text());
    new_session();
    r = update();
    WANT(r, UPI_DONE, 1, 2, 0, 1000, 5000);

    /* the ends that are not the socket's: one try */
    fresh("no name is found: the next update still asks for the buffer");
    W.no_name = 1;
    r = update();
    WANT(r, UPI_F_NET, 1, 1, 0, 0, 500);
    CHECK(!fs_find(UPD_FILE), "update.txt: \"%s\"", state_text());
    W.no_name = 0;
    new_session();
    r = update();
    WANT(r, UPI_DONE, 1, 2, 2, 1000, 5000);
    fresh("the lookup takes 9 s: past the first limit, not the second");
    W.dns_ms = 9000;
    r = update();
    WANT(r, UPI_DONE, 2, 3, 0, 27000, 32000);
    fresh("Wi-Fi is off");
    W.off_from = g_now, W.off_to = g_now + 10000000;
    r = update();
    WANT(r, UPI_F_OFFLINE, 1, 0, 0, 5000, 5600);
    static const struct {
        int kind, st;
    } other[] = {{K_BUSY, UPI_F_BUSY}, {K_LOGIN, UPI_F_ANSWER}, {K_PORTAL, UPI_F_ANSWER}};
    for (int i = 0; i < 3; i++) {
        char n[64];
        snprintf(n, sizeof n, "an answer that is not the file: %s", k_kind[other[i].kind]);
        fresh(n);
        rest_of_world(other[i].kind);
        keep_part(4321);
        r = update();
        WANT(r, (UpdInst)other[i].st, 1, 1, 1, 500, 2000);
        CHECK(r.part == 4321, "the part has %lld bytes", (long long)r.part);
    }
    fresh("a byte changed on the way: the file is refused, the next update brings it");
    W.script[1] = K_WRONG;
    r = update();
    WANT(r, UPI_F_BADFILE, 1, 2, 2, 1000, 5000);
    CHECK(r.part < 0, "the wrong file stayed");
    W.script[1] = K_OK;
    r = update();
    WANT(r, UPI_DONE, 1, 2, 2, 1000, 5000);

    /* sleep, or Wi-Fi lost: the second try waits for it to come back */
    fresh("the lid closed half way: online again after 8 s");
    W.off_from = g_now + 1700, W.off_to = g_now + 9700, W.off_kills = 1;
    r = update();
    WANT(r, UPI_DONE, 2, 4, 2, 9700, 14000);
    fresh("Wi-Fi lost half way for good");
    W.off_from = g_now + 1700, W.off_to = g_now + 10000000, W.off_kills = 1;
    r = update();
    WANT(r, UPI_F_OFFLINE, 2, 2, 2, 11000, 14000);

    /* soc and its block */
    fresh("soc still holds the first try's block: the second has its own");
    W.mute_buffer = 1;
    W.soc_keeps = 1;
    r = update();
    WANT(r, UPI_DONE, 2, 3, 1, 8000, 13000);
    fresh("no memory for a second block: the first one again");
    W.mute_buffer = 1;
    W.one_block = 1;
    r = update();
    WANT(r, UPI_DONE, 2, 3, 1, 8000, 13000);
    /* soc cannot be opened again: as the first try ended, and never stuck */
    fresh("the network cannot be opened a second time");
    W.mute_buffer = 1;
    W.soc_opens = 2;
    r = update();
    WANT(r, UPI_F_NET, 2, 1, 1, 11000, 11500);
    CHECK(strstr(g_log, "network (error D8A0A3E9"), "the reason:\n%s", g_log);
    W.soc_opens = 0;
    r = update();
    WANT(r, UPI_DONE, 1, 2, 0, 1000, 5000);
    /* or only after a while: it is asked again for 3 s, in the first try too (the second Update now of the last one) */
    static const int late[] = {1, 250, 1000, 2900};
    for (int i = 0; i < 4; i++) {
        char n[64];
        snprintf(n, sizeof n, "soc can be opened again only after %d ms", late[i]);
        fresh(n);
        W.mute_buffer = 1;
        W.soc_late = late[i];
        r = update();
        WANT(r, UPI_DONE, 2, 3, 1, 8000 + (u64)late[i], 13500 + (u64)late[i]);
    }
    fresh("soc can be opened again only after 5 s");
    W.mute_buffer = 1;
    W.soc_late = 5000;
    r = update();
    WANT(r, UPI_F_NET, 2, 1, 1, 11000, 11500);
    r = update();
    WANT(r, UPI_DONE, 1, 2, 0, 1000, 7000);
    fresh("B while soc cannot be opened again");
    W.mute_buffer = 1;
    W.soc_late = 60000;
    W.b_at = g_now + 9000;
    r = update();
    WANT(r, UPI_STOPPED, 2, 1, 1, 9000, 9500);
    fresh("the app closes while soc cannot be opened again");
    W.mute_buffer = 1;
    W.soc_late = 60000;
    W.exit_at = g_now + 9000;
    r = update();
    WANT(r, UPI_STOPPED, 2, 1, 1, 9000, 9500);

    /* B and the app's end */
    fresh("B at 2 s of the first silence: the buffer is tried again");
    W.mute_buffer = 1;
    W.b_at = g_now + 2000;
    r = update();
    WANT(r, UPI_STOPPED, 1, 1, 1, 2000, 2500);
    r = update();
    WANT(r, UPI_DONE, 2, 3, 1, 8000, 13000);
    fresh("B at 5 s of the first silence: the next update goes plain at once");
    W.mute_buffer = 1;
    W.b_at = g_now + 5000;
    r = update();
    WANT(r, UPI_STOPPED, 1, 1, 1, 5000, 5500);
    r = update();
    WANT(r, UPI_DONE, 1, 2, 0, 1000, 5000);
    fresh("B 5 s after the file stopped coming: the next update goes plain at once");
    W.script[1] = K_STALL;
    W.b_at = g_now + 6800;
    r = update();
    WANT(r, UPI_STOPPED, 1, 2, 2, 6700, 7300);
    W.script[1] = K_OK;
    r = update();
    WANT(r, UPI_DONE, 1, 2, 0, 1000, 5000);
    fresh("B 1 s after the file stopped coming: the buffer is tried again");
    W.script[1] = K_STALL;
    W.b_at = g_now + 2800;
    r = update();
    WANT(r, UPI_STOPPED, 1, 2, 2, 2700, 3300);
    W.script[1] = K_OK;
    r = update();
    WANT(r, UPI_DONE, 1, 2, 2, 1000, 5000);
    fresh("B in the second try");
    rest_of_world(K_MUTE);
    W.b_at = g_now + 12000;
    r = update();
    WANT(r, UPI_STOPPED, 2, 2, 1, 12000, 12500);
    fresh("B while the file comes: the next update goes on, buffer and all");
    W.b_at = g_now + 1700;
    r = update();
    WANT(r, UPI_STOPPED, 1, 2, 2, 1600, 2200);
    CHECK(r.part > 0, "nothing was kept");
    {
        int64_t kept = r.part;
        r = update();
        WANT(r, UPI_DONE, 1, 2, 2, 1000, 5000);
        CHECK((int64_t)g_conn[0].from == kept, "it went on from %llu, not %lld", (unsigned long long)g_conn[0].from, (long long)kept);
    }
    fresh("the app closes in the first silence");
    W.mute_buffer = 1;
    W.exit_at = g_now + 4000;
    r = update();
    WANT(r, UPI_STOPPED, 1, 1, 1, 4000, 4500);
    fresh("a HOME visit over the whole of both tries");
    W.mute_buffer = 1;
    W.home_at = g_now + 300, W.home_ms = 60000;
    W.soc_end = (int)0xD8A0B3F8;
    r = update();
    WANT(r, UPI_DONE, 2, 3, 1, 8000, 63000);
    CHECK(strstr(g_log, "(soc closed D8A0B3F8)"), "not how soc closed after the first try:\n%s", g_log);

    /* the key, and the ways back of the kept part and of the hash taken on the way */
    fresh("update_rcvbuf=0: plain sockets, one try, the long limit");
    g_cfg.update_rcvbuf = 0;
    W.script[0] = K_MUTE;
    r = update();
    WANT(r, UPI_F_NET, 1, 1, 0, 15000, 15500);
    r = update();
    WANT(r, UPI_F_NET, 1, 1, 0, 15000, 15500);
    W.script[0] = K_OK;
    r = update();
    WANT(r, UPI_DONE, 1, 2, 0, 1000, 5000);
    fresh("a kept part that cannot be read: it goes, the download starts from 0");
    keep_part(200000);
    fs_find(g_part)->bad = 150001;
    r = update();
    WANT(r, UPI_DONE, 1, 2, 2, 1000, 6000);
    CHECK(g_conn[0].from == 0, "asked from %llu", (unsigned long long)g_conn[0].from);
    fresh("the hash taken on the way is wrong, the file is right: the file decides");
    W.spoil_hash = 1;
    r = update();
    WANT(r, UPI_DONE, 1, 2, 2, 1000, 5000);
    CHECK(!W.spoil_hash && strstr(g_log, "; check 0."), "the file was not read again:\n%s", g_log);
    fresh("a complete part that cannot be read: the next update loads it again");
    keep_part(FSIZE);
    fs_find(g_part)->bad = 150001;
    r = update();
    WANT(r, UPI_F_SD, 0, 0, 0, 0, 500);
    r = update();
    WANT(r, UPI_DONE, 1, 2, 2, 1000, 5000);
    fresh("a complete part that cannot be opened: the next update loads it again");
    keep_part(FSIZE);
    fs_find(g_part)->shut = 1;
    r = update();
    WANT(r, UPI_F_SD, 0, 0, 0, 0, 500);
    r = update();
    WANT(r, UPI_DONE, 1, 2, 2, 1000, 5000);
    fresh("a complete part that is not the file: the next update loads it again");
    keep_part(FSIZE);
    fs_find(g_part)->b[777] ^= 1;
    r = update();
    WANT(r, UPI_F_BADFILE, 0, 0, 0, 0, 500);
    r = update();
    WANT(r, UPI_DONE, 1, 2, 2, 1000, 5000);
    fresh("a complete part: no network at all");
    W.off_from = g_now, W.off_to = g_now + 10000000;
    keep_part(FSIZE);
    r = update();
    WANT(r, UPI_DONE, 0, 0, 0, 0, 500);
    fresh("416 to a Range: once from 0");
    W.script[1] = K_416;
    keep_part(4321);
    r = update();
    WANT(r, UPI_DONE, 1, 4, 4, 1500, 6000);
}

static unsigned long long g_rng = 0x20261223ull;
static u32 rnd(u32 n) {
    g_rng = g_rng * 6364136223846793005ull + 1442695040888963407ull;
    return (u32)((g_rng >> 33) % n);
}
static void random_sessions(int n) {
    int done = 0, updates = 0, two = 0, later = 0;
    char name[96];
    for (int i = 0; i < n; i++) {
        snprintf(name, sizeof name, "random session %d", i);
        fresh(name);
        W.page_ms = 250;
        /* the game as it ships, a default of 32 KB, or a value from config.txt (it may be the default's own) */
        static const int keys[] = {SHIPPED_RCVBUF, SHIPPED_RCVBUF, SHIPPED_RCVBUF, 32768, 32768, 32768, 0, 65536};
        const int key = (int)rnd(8);
        g_cfg.update_rcvbuf = keys[key];
        g_cfg.update_rcvbuf_given = key > 5 || rnd(8) == 0;
        g_cfg.update_wait = i % 4 ? 20 : 0; /* 0: curl_easy_perform itself; */
        g_net_own = i % 5 == 0;             /* also after a check that only its second try brought through */
        /* what an earlier version or start left in update.txt, and what the check wrote there */
        static const char *const files[] = {"rubbish\n", "sarecomp3ds plain 0.0.1\n", PLAIN_LINE,
                                            "sarecomp3ds-3d announced 0.2.0\nsarecomp3ds announced 0.2.0\nsarecomp3ds known 0.2.0 2 1766480000\n"};
        const int file = (int)rnd(8);
        if (file < 4) put_file(UPD_FILE, files[file], strlen(files[file]));
        g_card_plain = file == 2;
        g_tv = rnd(4) == 0;
        new_session();
        W.card = rnd(8) ? CARD_OK : 1 + (int)rnd(CARD_COUNT - 1);
        if (rnd(6) == 0) W.spoils_start = 1;
        else if (rnd(3) == 0) W.mute_buffer = rnd(2) ? 1 : 65536;
        else if (rnd(4) == 0) W.lookup_breaks = 1;
        const int late = rnd(4) ? 0 : 1 + (int)rnd(2900); /* this console's soc */
        if (rnd(3) == 0) {
            keep_part(rnd(6) ? 1 + rnd(FSIZE) : FSIZE);
            if (rnd(4) == 0) fs_find(g_part)->bad = 1 + rnd(fs_find(g_part)->n);
            else if (rnd(6) == 0) fs_find(g_part)->shut = 1;
        }
        Res r;
        memset(&r, 0, sizeof r);
        for (int u = 0; u < 3; u++) {
            for (int k = 0; k < SCRIPT; k++) W.script[k] = rnd(3) ? K_OK : (int)rnd(K_COUNT);
            W.rest = K_OK;
            W.dns_ms = rnd(8) ? (int)rnd(300) : (int)rnd(20000);
            W.no_name = rnd(12) ? 0 : 1 + (int)rnd(5);
            W.kbs = 5 + (int)rnd(500);
            W.off_from = W.off_to = 0;
            if (rnd(5) == 0) W.off_from = g_now + rnd(20000), W.off_to = W.off_from + rnd(60000), W.off_kills = (int)rnd(2);
            W.soc_opens = rnd(20) ? 0 : 1 + (int)rnd(4);
            W.soc_keeps = rnd(4) == 0, W.one_block = rnd(6) == 0;
            W.soc_late = rnd(20) ? late : (int)rnd(20000);
            if (rnd(4) == 0) W.b_at = g_now + 1 + rnd(30000);
            else if (rnd(10) == 0) W.exit_at = g_now + 1 + rnd(30000);
            if (rnd(6) == 0) W.home_at = g_now + 1 + rnd(20000), W.home_ms = rnd(60000);
            r = update();
            updates++;
            two += r.tries > 1;
            if (g_closed || rnd(5) == 0) new_session();
            if (r.st == UPI_DONE) break;
        }
        if (file == 3) CHECK(!strncmp(state_text(), files[3], strlen(files[3])), "the check's lines are gone: \"%s\"", state_text());
        if (r.st == UPI_DONE) {
            done++;
            continue;
        }
        /* the network is well again (a socket with a changed buffer may still get no answer or keep names from being found,
         * and soc may need its moment): it comes through, in this session or after a new start, at the latest once what is
         * on the card has been refused; where a changed socket spoils the whole start, one start later (not with
         * update_rcvbuf=, which asks at every start) */
        if (W.spoils_start && g_cfg.update_rcvbuf_given && g_cfg.update_rcvbuf) continue;
        W.card = CARD_OK;
        rest_of_world(K_OK);
        W.dns_ms = 50, W.no_name = 0, W.kbs = 300, W.off_from = W.off_to = 0, W.soc_opens = W.soc_keeps = W.one_block = 0;
        W.soc_late = late;
        if (W.spoils_start || rnd(2)) new_session();
        int k = 0;
        for (;;) {
            r = update();
            if (r.st == UPI_DONE || ++k >= 2 + W.spoils_start) break;
            if (W.spoils_start) new_session();
        }
        CHECK(r.st == UPI_DONE, "the network is well and the update still ends in %s:\n%s", upd_inst_name((UpdInst)r.st), g_log);
        CHECK(!k || W.spoils_start || strstr(g_log, "from 0 "), "a second update that did not start from 0:\n%s", g_log);
        later++;
    }
    printf("random: %d sessions, %d updates (%d with a second try): %d came through at once, %d once the network was well\n", n, updates, two,
           done, later);
}

int main(int argc, char **argv) {
    int rounds = argc > 1 ? atoi(argv[1]) : 3000;
    setvbuf(stdout, NULL, _IONBF, 0);
    for (u32 i = 0; i < FSIZE; i++) g_good[i] = (u8)(i * 2654435761u >> 21 ^ i >> 9);
    UpdFile *f = &g_out.m.file;
    UpdSha256 s;
    upd_sha256_init(&s);
    upd_sha256_add(&s, g_good, FSIZE);
    upd_sha256_end(&s, f->sha);
    f->ok = 1;
    f->size = FSIZE;
    snprintf(f->path, sizeof f->path, "v0.3.1/sarecomp3ds.cia");
    upd_dl_file_path(UPD_FL_NORMAL, f->sha, ".part", g_part, sizeof g_part);
    upd_dl_file_path(UPD_FL_NORMAL, f->sha, ".cia", g_cia, sizeof g_cia);
    fresh("start");
    ix_log_marker();
    CHECK(!ix_running_now(), "a worker before the first update");
    as_it_ships();
    scenarios();
    random_sessions(rounds);
    printf(g_fail ? "download: %d FAILED\n" : "download: OK\n", g_fail);
    return g_fail != 0;
}

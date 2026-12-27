/* Check of the update check's two tries and of the wait for a connection (source/platform/3ds/update.c, the worker; the
 * rule is update_core.c's upd_check_again). Host only, no game data, no network.
 *
 * update_again_frag.inc is cut out of update.c unchanged by tests/cut_functions.py: everything from the check's constants
 * to the end of its worker (net_perform with it), the start of the check, Check now, the answer taken over, its lines in
 * the log and the note. What it calls is a model here: ac, sslc, soc, curl with a scripted server behind it, the clock.
 * It runs on one thread and a clock of its own: whenever the worker waits, the clock goes on and the game's fields run
 * (field), so the answer is looked for, and the game closed, at any moment.
 *
 * The curl model takes one step a curl_multi_perform, as the installed one does: the name lookup blocks and calls
 * nothing; the connection's limit counts the lookup, the connection and the handshake, so a lookup longer than that ends
 * there although the name was found; curl_multi_poll ends when the socket reports something, when one of curl's limits is
 * over or when its own time is; curl_easy_perform is the same loop with waits of 1000 ms. W.blind makes poll what a
 * console's log looks like: a finished connection is not reported. That a console really does so is not proven here, only
 * what the code makes of it either way.
 *
 * Checked: which ends get a second try and which never do (every end of a request, followed by every other); what the
 * player is told, and that nothing is told before the last try is over; the pause, with nothing open; the whole time;
 * that all that was opened is closed; the log's lines; the connection's time with poll blind and not, with update_wait 20
 * and 0; the wake-ups; the game closed in every phase, with nothing for its last moment to wait for; Check now. Then
 * random sessions against the rule written out again. tests/run.sh also builds copies with one rule taken out: they must
 * fail.
 * usage: update_again [SESSIONS] (20000; from the checkout's root)     exit code: 1 if any check failed. */
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#include <setjmp.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/types.h"
#include "platform/3ds/update_core.h"
#include "platform/3ds/version.h"
#include "update/test_key.h"

typedef int32_t Result;
#define R_FAILED(r) ((r) < 0)
#define R_SUCCEEDED(r) ((r) >= 0)

static int g_checks, g_fail;
static const char *g_name = "";
#define CHECK(c, ...)                         \
    do {                                      \
        g_checks++;                           \
        if (!(c) && g_fail++ < 30) {          \
            printf("FAIL %d, %s: ", __LINE__, g_name); \
            printf(__VA_ARGS__);              \
            printf("\n");                     \
        }                                     \
    } while (0)

/* ---- the world of one session ---- */
enum {
    K_OK,       /* the manifest */
    K_NO_NAME,  /* the lookup finds nothing */
    K_REFUSED, K_NO_TCP, /* the connection is refused; never answered */
    K_MUTE,     /* connected, the handshake never ends */
    K_TLS_ERR, K_SILENT, /* the handshake fails; the request is never answered */
    K_CUT,      /* cut off in the middle of the manifest */
    K_403, K_500, K_404, K_PORTAL, /* whole answers; PORTAL: a redirect to another host */
    K_PAGE, K_WRONG, K_LONG, /* a 200 that is a sign-in page; the manifest with a byte changed; longer than any manifest */
    K_COUNT
};
static const char *const k_kind[K_COUNT] = {"ok", "no name", "refused", "no tcp", "mute", "tls error", "silent", "cut",
                                            "403", "500", "404", "portal", "page", "wrong", "long"};
#define SCRIPT 8
typedef struct World {
    int kind[SCRIPT], dns[SCRIPT]; /* the n-th request's, and how long its lookup takes */
    int blind;                     /* poll does not report a finished connection */
    int rtt, tls, first;           /* ms: the connection, the handshake, the answer's first byte */
    u64 wifi_from, wifi_to;        /* no wireless between these times */
    int ac_fails, ssl_fails, soc_fails; /* the N-th opening fails (0: none) */
    u64 close_at;                  /* the game is closed then (0: never) */
    int slot;                      /* ms: the start's slot */
} World;
static World W;
#define NEVER ((u64)1 << 40)

/* what the models saw */
typedef struct Req { int kind, code, http, try_n, own; u64 from, end, lookup; } Req;
static Req g_req[SCRIPT];
static int g_reqs, g_try, g_polls, g_polls_up, g_empty; /* a try begins with acInit; polls, those once connected */
static u64 g_ms, g_begin[4], g_end[4], g_done_at;
static int ac_open, ssl_open, soc_open, cg_open, easy_open, multi_open, sbuf_out, ac_n, ssl_n, soc_n;
static int g_in_main, g_closed;
static jmp_buf g_gone;
static char g_log[8192];
static size_t g_logn;
static void hwlog_printf(const char *f, ...) {
    va_list ap;
    va_start(ap, f);
    int n = vsnprintf(g_log + g_logn, sizeof g_log - g_logn, f, ap);
    va_end(ap);
    CHECK(n > 0 && n < 768 && g_logn + (size_t)n < sizeof g_log, "a log line of %d characters", n);
    CHECK(g_in_main, "the worker writes the log: %s", g_log + g_logn);
    if (n > 0) g_logn += (size_t)n;
}

/* ---- the clock ---- */
#define SYSCLOCK_ARM11 268111856u
#define FIELD_MS 16
static void field(void);
static void pass(u64 ms) {
    CHECK(!g_in_main, "the game waits for the network");
    while (ms) {
        u64 k = FIELD_MS - g_ms % FIELD_MS;
        if (k > ms) k = ms;
        g_ms += k;
        ms -= k;
        if (g_ms > 10 * 60000) {
            printf("FAIL: %s: the worker never ends\n", g_name);
            exit(1);
        }
        if (g_ms % FIELD_MS == 0) field();
    }
}
static u64 svcGetSystemTick(void) { return g_ms * (SYSCLOCK_ARM11 / 1000); }
static void svcSleepThread(long long ns) { pass((u64)ns / 1000000u); }
static u64 now_s(void) { return 3900000000ull; }
static int wifi(void) { return !(g_ms >= W.wifi_from && g_ms < W.wifi_to); }

/* ---- the services ---- */
#define WORKER CHECK(!g_in_main, "%s called by the game's own thread", __func__)
static Result acInit(void) {
    WORKER;
    CHECK(!ac_open && !ssl_open && !soc_open && !cg_open && !easy_open && !multi_open, "a try begins with something open");
    if (++g_try < 4) g_begin[g_try] = g_ms;
    if (++ac_n == W.ac_fails) return -7;
    ac_open++;
    return 0;
}
static void acExit(void) {
    WORKER;
    ac_open--;
    if (g_try < 4) g_end[g_try] = g_ms;
}
static Result ACU_GetWifiStatus(u32 *s) {
    WORKER;
    *s = wifi() ? 2 : 0;
    return 0;
}
static Result sslcInit(u32 h) {
    WORKER;
    (void)h;
    pass(20);
    if (++ssl_n == W.ssl_fails) return -8;
    ssl_open++;
    return 0;
}
static void sslcExit(void) { ssl_open--; }
static u32 *g_block;
static Result socInit(u32 *b, u32 n) {
    WORKER;
    CHECK(b && b == g_block && sbuf_out == 1 && n == 0x40000 && !soc_open, "soc's buffer");
    pass(20);
    if (++soc_n == W.soc_fails) return -9;
    soc_open++;
    return 0;
}
static Result socExit(void) {
    CHECK(!cg_open && !easy_open && !multi_open, "soc closed under curl");
    soc_open--;
    return 0;
}
static void *h_memalign(size_t a, size_t n) {
    (void)a;
    sbuf_out++;
    return g_block = malloc(n);
}
static void h_free(void *p) {
    CHECK(p == g_block && sbuf_out == 1 && !soc_open, "soc's buffer freed %s", soc_open ? "under soc" : "twice");
    sbuf_out--;
    free(p);
}

/* ---- curl ---- */
typedef enum CURLcode {
    CURLE_OK = 0, CURLE_COULDNT_RESOLVE_HOST = 6, CURLE_COULDNT_CONNECT = 7, CURLE_WRITE_ERROR = 23, CURLE_OUT_OF_MEMORY = 27,
    CURLE_OPERATION_TIMEDOUT = 28, CURLE_SSL_CONNECT_ERROR = 35, CURLE_ABORTED_BY_CALLBACK = 42,
    CURLE_BAD_FUNCTION_ARGUMENT = 43, CURLE_RECV_ERROR = 56
} CURLcode;
typedef enum CURLMcode { CURLM_OK = 0, CURLM_OUT_OF_MEMORY = 3 } CURLMcode;
enum {
    CURLOPT_URL, CURLOPT_USERAGENT, CURLOPT_PROTOCOLS_STR, CURLOPT_FOLLOWLOCATION, CURLOPT_CONNECTTIMEOUT_MS,
    CURLOPT_TIMEOUT_MS, CURLOPT_NOSIGNAL, CURLOPT_IPRESOLVE, CURLOPT_HTTP_VERSION, CURLOPT_FORBID_REUSE, CURLOPT_BUFFERSIZE,
    CURLOPT_SSL_VERIFYPEER, CURLOPT_SSL_VERIFYHOST, CURLOPT_WRITEFUNCTION, CURLOPT_WRITEDATA, CURLOPT_HEADERFUNCTION,
    CURLOPT_HEADERDATA, CURLOPT_SOCKOPTFUNCTION, CURLOPT_SSL_CTX_FUNCTION, CURLOPT_SSL_CTX_DATA, CURLOPT_XFERINFOFUNCTION,
    CURLOPT_NOPROGRESS
};
typedef enum CURLINFO {
    CURLINFO_RESPONSE_CODE, CURLINFO_REDIRECT_URL, CURLINFO_NAMELOOKUP_TIME_T, CURLINFO_CONNECT_TIME_T,
    CURLINFO_APPCONNECT_TIME_T, CURLINFO_STARTTRANSFER_TIME_T
} CURLINFO;
#define CURL_IPRESOLVE_V4 1
#define CURL_HTTP_VERSION_1_1 2
#define CURL_GLOBAL_DEFAULT 3
#define CURL_SOCKOPT_OK 0
typedef enum curlsocktype { CURLSOCKTYPE_IPCXN } curlsocktype;
typedef int curl_socket_t;
typedef int64_t curl_off_t;
typedef struct CURL CURL;
typedef struct CURLMsg { union { CURLcode result; } data; } CURLMsg;
typedef struct CURLM { CURL *c; CURLMsg msg; int told; } CURLM;
typedef size_t (*data_cb)(char *, size_t, size_t, void *);
typedef int (*xfer_cb)(void *, curl_off_t, curl_off_t, curl_off_t, curl_off_t);
typedef int (*sock_cb)(void *, curl_socket_t, curlsocktype);
typedef CURLcode (*tls_cb)(CURL *, void *, void *);
enum { S_NEW, S_TCP, S_TLS, S_WAIT, S_BODY, S_DONE };
struct CURL {
    char url[512];
    long connect_ms, whole_ms, http;
    data_cb write, header;
    void *write_u, *header_u, *tls_u;
    xfer_cb xfer;
    sock_cb sock;
    tls_cb tls;
    curl_off_t t_name, t_tcp, t_tls, t_first;
    const char *redirect;
    int st, kind;
    u64 t0, due; /* the start; when the socket brings the next thing */
    CURLcode rc;
    Req *r;
};
static char g_good[UPD_BODY_MAX];
static size_t g_good_n;

static CURLcode curl_global_init(long f) {
    (void)f;
    CHECK(soc_open == 1 && ssl_open == 1, "curl started without the network");
    cg_open++;
    return CURLE_OK;
}
static void curl_global_cleanup(void) { cg_open--; }
static CURL *curl_easy_init(void) {
    CURL *c = calloc(1, sizeof *c);
    easy_open++;
    return c;
}
static void curl_easy_cleanup(CURL *c) {
    CHECK(!multi_open, "the transfer freed inside its multi handle");
    easy_open--;
    free(c);
}
static CURLcode curl_easy_setopt(CURL *c, int o, ...) {
    va_list ap;
    va_start(ap, o);
    switch (o) {
    case CURLOPT_URL: snprintf(c->url, sizeof c->url, "%s", va_arg(ap, const char *)); break;
    case CURLOPT_CONNECTTIMEOUT_MS: c->connect_ms = va_arg(ap, long); break;
    case CURLOPT_TIMEOUT_MS: c->whole_ms = va_arg(ap, long); break;
    case CURLOPT_WRITEFUNCTION: c->write = va_arg(ap, data_cb); break;
    case CURLOPT_WRITEDATA: c->write_u = va_arg(ap, void *); break;
    case CURLOPT_HEADERFUNCTION: c->header = va_arg(ap, data_cb); break;
    case CURLOPT_HEADERDATA: c->header_u = va_arg(ap, void *); break;
    case CURLOPT_SOCKOPTFUNCTION: c->sock = va_arg(ap, sock_cb); break;
    case CURLOPT_SSL_CTX_FUNCTION: c->tls = va_arg(ap, tls_cb); break;
    case CURLOPT_SSL_CTX_DATA: c->tls_u = va_arg(ap, void *); break;
    case CURLOPT_XFERINFOFUNCTION: c->xfer = va_arg(ap, xfer_cb); break;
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
    case CURLINFO_REDIRECT_URL: *va_arg(ap, char **) = (char *)c->redirect; break;
    case CURLINFO_NAMELOOKUP_TIME_T: *va_arg(ap, curl_off_t *) = c->t_name; break;
    case CURLINFO_CONNECT_TIME_T: *va_arg(ap, curl_off_t *) = c->t_tcp; break;
    case CURLINFO_APPCONNECT_TIME_T: *va_arg(ap, curl_off_t *) = c->t_tls; break;
    case CURLINFO_STARTTRANSFER_TIME_T: *va_arg(ap, curl_off_t *) = c->t_first; break;
    }
    va_end(ap);
    return CURLE_OK;
}
static curl_off_t us(const CURL *c) { return (curl_off_t)(g_ms - c->t0) * 1000 + 1; }
static int head(CURL *c, const char *l) { return c->header((char *)l, 1, strlen(l), c->header_u) == strlen(l); }
static CURLcode body(CURL *c, const char *b, size_t n) {
    return c->write((char *)b, 1, n, c->write_u) == n ? CURLE_OK : CURLE_WRITE_ERROR;
}
static int end(CURL *c, CURLcode rc) {
    c->st = S_DONE;
    c->rc = rc;
    c->r->code = (int)rc;
    c->r->http = rc == CURLE_OK ? (int)c->http : 0;
    c->r->end = g_ms;
    return 0;
}
/* the answer, at its first byte */
static int answer(CURL *c) {
    static const char page[] = "<html>please sign in</html>";
    static const struct { const char *line; long http; } l[K_COUNT] = {
        [K_OK] = {"HTTP/1.1 200 OK\r\n", 200}, [K_CUT] = {"HTTP/1.1 200 OK\r\n", 200}, [K_PAGE] = {"HTTP/1.1 200 OK\r\n", 200},
        [K_WRONG] = {"HTTP/1.1 200 OK\r\n", 200}, [K_LONG] = {"HTTP/1.1 200 OK\r\n", 200},
        [K_403] = {"HTTP/1.1 403 Forbidden\r\n", 403}, [K_500] = {"HTTP/1.1 500 Error\r\n", 500},
        [K_404] = {"HTTP/1.1 404 Not Found\r\n", 404}, [K_PORTAL] = {"HTTP/1.1 302 Found\r\n", 302}};
    c->t_first = us(c);
    c->http = l[c->kind].http;
    if (!head(c, l[c->kind].line) || !head(c, "\r\n")) return end(c, CURLE_WRITE_ERROR);
    char b[UPD_BODY_MAX];
    memcpy(b, g_good, g_good_n);
    CURLcode rc = CURLE_OK;
    switch (c->kind) {
    case K_OK: rc = body(c, b, g_good_n); break;
    case K_WRONG:
        b[g_good_n / 2] ^= 1;
        rc = body(c, b, g_good_n);
        break;
    case K_CUT: /* the rest never comes: the connection breaks a moment later */
        body(c, b, g_good_n / 2);
        c->st = S_BODY;
        c->due = g_ms + 40;
        return 1;
    case K_LONG:
        for (int i = 0; i < 3 && !rc; i++) rc = body(c, memset(b, 'x', sizeof b), sizeof b);
        break;
    case K_PORTAL: c->redirect = "http://portal.hotel.example/login"; break;
    default: rc = body(c, page, sizeof page - 1);
    }
    return end(c, rc);
}
/* one step of the transfer: 0 when it has ended */
static int step(CURL *c) {
    if (c->st == S_DONE) return 0;
    if (c->st == S_NEW) {
        const int n = g_reqs < SCRIPT ? g_reqs++ : SCRIPT - 1;
        CHECK(ac_open == 1 && ssl_open == 1 && soc_open == 1 && cg_open == 1 && easy_open == 1, "a request without its network");
        CHECK(c->connect_ms > 0 && c->whole_ms > 0 && c->connect_ms <= c->whole_ms && c->xfer && c->tls && c->tls_u, "its options");
        c->kind = W.kind[n];
        c->r = &g_req[n];
        *c->r = (Req){.kind = c->kind, .code = -1, .try_n = g_try, .own = !multi_open, .from = g_ms};
        c->t0 = g_ms;
        pass((u64)W.dns[n]); /* the lookup blocks: no callback, no limit */
        c->r->lookup = g_ms - c->t0;
        if (c->kind == K_NO_NAME || !wifi()) return end(c, CURLE_COULDNT_RESOLVE_HOST);
        c->t_name = us(c);
        if (g_ms - c->t0 >= (u64)c->connect_ms) return end(c, CURLE_OPERATION_TIMEDOUT); /* before a socket is made */
        c->sock(NULL, 7, CURLSOCKTYPE_IPCXN);
        c->st = S_TCP;
        c->due = c->kind == K_NO_TCP ? NEVER : g_ms + (u64)W.rtt;
    }
    if (c->xfer(NULL, 0, 0, 0, 0)) return end(c, CURLE_ABORTED_BY_CALLBACK);
    const u64 t = g_ms - c->t0;
    if (g_ms >= c->due) switch (c->st) {
    case S_TCP:
        if (c->kind == K_REFUSED) return end(c, CURLE_COULDNT_CONNECT);
        c->t_tcp = us(c);
        if (c->tls(c, NULL, c->tls_u) != CURLE_OK) return end(c, CURLE_SSL_CONNECT_ERROR);
        c->st = S_TLS;
        c->due = c->kind == K_MUTE ? NEVER : g_ms + (u64)W.tls;
        break;
    case S_TLS:
        if (c->kind == K_TLS_ERR) return end(c, CURLE_SSL_CONNECT_ERROR);
        c->t_tls = us(c);
        c->st = S_WAIT;
        c->due = c->kind == K_SILENT ? NEVER : g_ms + (u64)W.first;
        break;
    case S_WAIT: return answer(c);
    case S_BODY: return end(c, CURLE_RECV_ERROR);
    }
    if ((c->st <= S_TLS && t >= (u64)c->connect_ms) || t >= (u64)c->whole_ms) return end(c, CURLE_OPERATION_TIMEDOUT);
    return 1;
}
/* until the socket reports something, one of curl's own limits is over, or ms are */
static int wait_for(CURL *c, u64 ms) {
    u64 to = g_ms + ms, lim = c->t0 + (u64)(c->st <= S_TLS ? c->connect_ms : c->whole_ms);
    const u64 due = c->st == S_TCP && W.blind ? NEVER : c->due;
    g_polls++;
    g_polls_up += c->st > S_TCP;
    g_empty = ms ? 0 : g_empty + 1;
    if (g_empty > 1000) {
        printf("FAIL: %s: waits of 0 ms\n", g_name);
        exit(1);
    }
    if (lim < to) to = lim;
    const int woke = due <= to;
    if (woke) to = due;
    pass(to > g_ms ? to - g_ms : 0);
    return woke;
}
static CURLcode curl_easy_perform(CURL *c) {
    WORKER;
    while (step(c)) wait_for(c, 1000);
    return c->rc;
}
static CURLM *curl_multi_init(void) {
    WORKER;
    multi_open++;
    return calloc(1, sizeof(CURLM));
}
static CURLMcode curl_multi_add_handle(CURLM *m, CURL *c) {
    m->c = c;
    return CURLM_OK;
}
static CURLMcode curl_multi_perform(CURLM *m, int *running) {
    WORKER;
    *running = step(m->c);
    return CURLM_OK;
}
static const CURLMsg *curl_multi_info_read(CURLM *m, int *left) {
    *left = 0;
    if (m->c->st != S_DONE || m->told++) return NULL;
    m->msg.data.result = m->c->rc;
    return &m->msg;
}
static CURLMcode curl_multi_poll(CURLM *m, void *fds, unsigned nfds, int ms, int *n) {
    CHECK(!fds && !nfds && ms >= 0, "curl_multi_poll");
    *n = wait_for(m->c, (u64)ms);
    return CURLM_OK;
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

static void *threadCreate(void (*fn)(void *), void *a, size_t s, int p, int core, bool det) {
    CHECK(s == 64 * 1024 && p == 0x3F && core == 2 && det, "the worker's thread");
    const int was = g_in_main;
    g_in_main = 0;
    fn(a); /* the fields run whenever it waits (pass) */
    g_in_main = was;
    g_done_at = g_ms;
    return &g_ms;
}

/* ---- update.c's own, as there ---- */
static struct {
    int update_check, update_wait;
    char update_test_version[12];
} g_cfg;
#define UPD_FLAVOUR UPD_FL_NORMAL
#define UPD_CHANNEL UPD_CH_TEST
#define UPD_K1 UPD_TEST_KEY
#define UPD_K2 UPD_TEST_KEY_NONE
static const char k_allow1[] = "https://raw.githubusercontent.com/", k_allow2[] = "https://github.com/";
static const char k_url1[] = "https://raw.githubusercontent.com/a/b/manifest-v1.txt", k_url2[] = "https://github.com/a/b/manifest-v1.txt";
static const char k_protocols[] = "https";
static int g_late; /* the page after the slot: tests/update_late_check.c */
static void load_state(void) {}
static void ix_remember(void) {}
static int ix_running_now(void) { return 0; }
#define memalign h_memalign
#define free h_free
static void save_state(void);
#include "update_again_frag.inc"
#undef free
static void save_state(void) { g_dirty = 0; } /* tests/update_state_check.c */

/* ---- a session ---- */
static int g_phase_seen[UPH_DONE + 1], g_close_seen[UPH_DONE + 1]; /* phases met; those in which the game was closed */
static u64 g_note_at;
static int g_is_now; /* Check now's */
static int g_own_before; /* g_net_own as this check found it */

/* one field of the game while the worker waits */
static void field(void) {
    if (g_closed) return;
    g_in_main = 1;
    const int ph = __atomic_load_n(&g_phase, __ATOMIC_RELAXED);
    g_phase_seen[ph]++;
    if (ph == UPH_PAUSE)
        CHECK(!ac_open && !ssl_open && !soc_open && !cg_open && !easy_open && !multi_open, "something is open in the pause");
    const u64 t = g_ms;
    if (W.close_at && t >= W.close_at) { /* the exit: main.c calls update_pause; the worker is left alone */
        update_pause();
        g_closed = 1;
        CHECK(g_ms == t, "the exit waited");
        g_close_seen[ph]++;
        g_in_main = 0;
        longjmp(g_gone, 1); /* the process has ended, and the worker with it */
    }
    if (t >= (u64)W.slot) g_slot_done = 1;
    if (g_is_now) CHECK(update_checking() || g_seen || __atomic_load_n(&g_done, __ATOMIC_RELAXED), "Check now says nothing while it asks");
    update_poll((u32)(t / FIELD_MS));
    if (g_note && !g_note_at) g_note_at = t;
    CHECK(g_ms == t, "a field waited");
    g_in_main = 0;
}

static void idle(u64 ms) { /* the worker has ended: fields alone */
    for (const u64 to = g_ms + ms; g_ms < to && !g_closed;) {
        g_ms += FIELD_MS - g_ms % FIELD_MS;
        field();
    }
}

static void check_begins(void) { /* what the models count of one check */
    memset(g_req, 0, sizeof g_req);
    memset(g_begin, 0, sizeof g_begin);
    memset(g_end, 0, sizeof g_end);
    g_reqs = g_try = g_polls = g_polls_up = g_empty = ac_n = ssl_n = soc_n = g_note = 0;
    g_note_at = g_done_at = 0;
    g_logn = 0, g_log[0] = 0;
    g_own_before = g_net_own;
}

/* a new process: update.c's state as a start finds it, a quiet network */
static void fresh(const char *name) {
    g_name = name;
    memset(&W, 0, sizeof W);
    W.rtt = 30, W.tls = 260, W.first = 150, W.slot = 1460;
    for (int i = 0; i < SCRIPT; i++) W.dns[i] = 10;
    W.wifi_from = W.wifi_to = NEVER;
    memset(&g_out, 0, sizeof g_out);
    memset(&g_st, 0, sizeof g_st);
    g_done = g_phase = g_seen = g_slot_done = g_now = g_now_loaded = g_worker = g_dirty = 0;
    g_res = UPD_R_NONE, g_err = 0, g_late = 0, g_note_text[0] = 0, g_net_own = 0;
    ac_open = ssl_open = soc_open = cg_open = easy_open = multi_open = sbuf_out = 0;
    g_ms = 0, g_closed = g_in_main = g_is_now = 0;
    g_cfg.update_check = 1, g_cfg.update_wait = 20;
    strcpy(g_cfg.update_test_version, "0.1.0"); /* the manifest names 0.3.1 */
    check_begins();
}

static UpdResult ended_as(int t) { /* how try t ended, from what the models saw of it */
    const Req *l = NULL;
    for (int i = 0; i < g_reqs; i++)
        if (g_req[i].try_n == t) l = &g_req[i];
    if (!l)
        return (W.ac_fails && ac_n == W.ac_fails) || (W.ssl_fails && ssl_n == W.ssl_fails) || (W.soc_fails && soc_n == W.soc_fails)
                   ? UPD_R_ERROR
                   : UPD_R_OFFLINE;
    if (l->code) return l->code == CURLE_WRITE_ERROR ? UPD_R_UNREADABLE : UPD_R_NO_ANSWER;
    return l->kind == K_OK ? UPD_R_NEWER : l->kind == K_403 || l->kind == K_500 ? UPD_R_BUSY : UPD_R_UNREADABLE;
}
static int answers_in(int t) {
    int n = 0;
    for (int i = 0; i < g_reqs; i++) n += g_req[i].try_n == t && !g_req[i].code;
    return n;
}
static int g_seconds; /* second tries met */

/* what holds after every check that was not cut off by the game's end */
static void after(void) {
    if (g_closed) return;
    const UpdResult one = ended_as(1);
    const int again = one == UPD_R_NO_ANSWER && !answers_in(1) && g_end[1] <= UPD_DEADLINE_MS - UPD_AGAIN_MS - UPD_AGAIN_LEFT_MS;
    CHECK(g_try == 1 + again, "%d tries; the first ended as %s at %llu ms with %d answers", g_try, upd_result_name(one),
          (unsigned long long)g_end[1], answers_in(1));
    UpdResult want = again ? ended_as(2) : one;
    if (again && want == UPD_R_ERROR) want = UPD_R_NO_ANSWER; /* told as the first try ended */
    CHECK(g_res == want, "the result is %s, not %s", upd_result_name(g_res), upd_result_name(want));
    g_seconds += again;
    CHECK(!again || g_begin[2] - g_end[1] == UPD_AGAIN_MS, "a pause of %llu ms", (unsigned long long)(g_begin[2] - g_end[1]));
    for (int i = 0; i < g_reqs; i++) /* the second address only after a whole answer of the first that was not the file */
        CHECK(!i || g_req[i].try_n != g_req[i - 1].try_n ||
                  (!g_req[i - 1].code && g_req[i - 1].http != 200 && (i < 2 || g_req[i - 2].try_n != g_req[i].try_n)),
              "request %d follows another that needed none", i + 1);
    /* the second try is made as 0.5.0 made its only one, and so is the download after it, if it came through */
    for (int i = 0; i < g_reqs; i++) CHECK(g_req[i].own == (g_req[i].try_n == 2 || !g_cfg.update_wait), "request %d: own %d", i + 1, g_req[i].own);
    CHECK(g_net_own == (g_own_before || (again && g_out.res == UPD_R_CURRENT)), "the download's waits: own %d", g_net_own);
    CHECK(!ac_open && !ssl_open && !soc_open && !cg_open && !easy_open && !multi_open && !sbuf_out, "left open or not freed");
    const Req *l = g_reqs ? &g_req[g_reqs - 1] : NULL;
    u64 most = UPD_DEADLINE_MS + 250 + 40; /* the last look for the wireless, the services' own times */
    if (l && l->from + l->lookup > most) most = l->from + l->lookup;
    CHECK(g_done_at <= most, "the check took %llu ms", (unsigned long long)g_done_at);
    /* what the player sees: nothing before the last try is over, then a note for a check that failed, and never for
     * Check now, whose page shows the result itself */
    const int fails = want == UPD_R_NO_ANSWER || want == UPD_R_OFFLINE || want == UPD_R_BUSY || want == UPD_R_UNREADABLE || want == UPD_R_ERROR;
    if (g_is_now) CHECK(!g_note, "a note for Check now: %s", g_note_text);
    else CHECK(fails ? g_note == 1 && g_note_at >= g_done_at : !g_note || strstr(g_note_text, "is out"), "the note: %d %s", g_note, g_note_text);
    int lines = 0;
    for (const char *p = g_log; (p = strstr(p, "update: try ")); p++) lines++;
    CHECK(lines == g_try, "%d lines for %d tries: %s", lines, g_try, g_log);
}

static void a_start(void) {
    if (!setjmp(g_gone)) {
        g_in_main = 1;
        update_start();
        g_in_main = 0;
        idle(W.slot > (int)g_ms ? (u64)W.slot - g_ms + 100 : 100);
    }
    after();
}
static void a_check_now(void) {
    check_begins();
    g_is_now = 1;
    const u64 t0 = g_ms;
    if (!setjmp(g_gone)) {
        g_in_main = 1;
        CHECK(update_check_now() == 1, "Check now does not start");
        CHECK(update_checking() == 0, "Check now still asks"); /* the model's worker has ended inside threadCreate */
        g_in_main = 0;
        idle(100);
    }
    /* the times of this check */
    for (int i = 0; i < 4; i++) g_begin[i] -= t0, g_end[i] -= t0;
    for (int i = 0; i < g_reqs; i++) g_req[i].from -= t0, g_req[i].end -= t0;
    g_done_at -= t0;
    after();
}

static void fixed(void) {
    /* a check that comes through at once: one try, with the connection's time by both kinds of poll and both waits */
    static const struct { int blind, wait, tcp, waits, woke; } p[] = {
        {.wait = 20, .tcp = 40, .waits = 2, .woke = 1},     {.blind = 1, .wait = 20, .tcp = 50, .waits = 2},
        {.wait = 0, .tcp = 40},                             {.blind = 1, .wait = 0, .tcp = 1010},
        {.blind = 1, .wait = 100, .tcp = 110, .waits = 1},  {.blind = 1, .wait = 5, .tcp = 40, .waits = 6}};
    for (int i = 0; i < 6; i++) {
        fresh("comes through at once");
        W.blind = p[i].blind, g_cfg.update_wait = p[i].wait;
        a_start();
        const UpdTry *t = &g_out.t[0];
        CHECK(g_try == 1 && g_res == UPD_R_NEWER && t->name == 10 && t->tcp == p[i].tcp && t->tls == t->tcp + 260 &&
                  t->first == t->tls + 150 && t->waits == p[i].waits && t->woke == p[i].woke,
              "blind %d, wait %d: name %d, connected %d, handshake %d, first byte %d; %d waits, %d ended", p[i].blind, p[i].wait,
              t->name, t->tcp, t->tls, t->first, t->waits, t->woke);
        if (i == 1)
            CHECK(strstr(g_log, "update: try 1 from 0 ms: answered after 500 ms; source 1 asked at 40 ms: name 10, connected 50 "
                                "(2 waits of 20 ms, the socket ended 0), handshake 310, first byte 460, end 460 ms; http 200, curl 0\n"),
                  "the line: %s", g_log);
        if (i == 3) CHECK(strstr(g_log, "connected 1010 (curl's own waits), "), "the line: %s", g_log);
    }
    /* what was seen on a console: 1.25 s without wireless, a lookup of 5.04 s that finds the address, curl's limit of 5 s
     * for the connection; the next one came through */
    fresh("a lookup longer than the connection's limit, once");
    W.wifi_to = 1250, W.wifi_from = 0, W.dns[0] = 5040, W.blind = 1;
    a_start();
    CHECK(g_try == 2 && g_res == UPD_R_NEWER && g_done_at < 10000 && g_req[0].code == 28 && g_out.t[0].phase == UPH_DNS && g_out.t[0].tcp == -1,
          "%d tries, %s at %llu ms; curl %d", g_try, upd_result_name(g_res), (unsigned long long)g_done_at, g_req[0].code);
    CHECK(strstr(g_log, "update: try 1 from 0 ms: no answer after 6330 ms; source 1 asked at 1290 ms: name 5040, connected - (0 waits of "
                        "20 ms, the socket ended 0), handshake -, first byte -, end 5040 ms; http 0, curl 28, phase dns\n"
                        "update: try 2 from 8330 ms: answered after 1460 ms; source 1 asked at 8370 ms: name 10, connected 1010 (curl's own "
                        "waits), handshake 1270, first byte 1420, end 1420 ms; http 200, curl 0\n"),
          "the lines: %s", g_log);
    fresh("every lookup takes 6 s");
    for (int i = 0; i < SCRIPT; i++) W.dns[i] = 6000;
    a_start();
    CHECK(g_try == 2 && g_res == UPD_R_NEWER, "%d tries, %s", g_try, upd_result_name(g_res));
    fresh("a lookup that hangs for a minute");
    W.dns[0] = 60000;
    a_start();
    CHECK(g_try == 1 && g_res == UPD_R_NO_ANSWER && g_done_at < 60100, "%d tries, %s", g_try, upd_result_name(g_res));
    fresh("the second lookup hangs");
    W.kind[0] = K_NO_NAME, W.dns[1] = 60000;
    a_start();
    CHECK(g_try == 2 && g_res == UPD_R_NO_ANSWER, "%d tries, %s", g_try, upd_result_name(g_res));
    fresh("no name, twice"); /* nobody asks a third time */
    W.kind[0] = W.kind[1] = K_NO_NAME;
    a_start();
    CHECK(g_try == 2 && g_res == UPD_R_NO_ANSWER && g_done_at < 3000 && g_note_at >= g_done_at, "%d tries", g_try);
    CHECK(strstr(g_note_text, "Could not check for updates"), "the note: %s", g_note_text);

    /* every end of the first request, followed by every end of the second: after() knows what must follow */
    for (int a = 0; a < K_COUNT; a++)
        for (int b = 0; b < K_COUNT; b++) {
            char n[64];
            snprintf(n, sizeof n, "%s, then %s", k_kind[a], k_kind[b]);
            fresh(n);
            W.kind[0] = a, W.kind[1] = b;
            W.kind[2] = K_404;
            a_start();
            CHECK((g_try == 2) == (a == K_NO_NAME || a == K_REFUSED || a == K_NO_TCP || a == K_MUTE || a == K_TLS_ERR || a == K_SILENT || a == K_CUT),
                  "%d tries", g_try);
        }
    /* the longest: nothing answers at all */
    fresh("nothing answers");
    W.wifi_from = 0, W.wifi_to = 9900;
    W.kind[0] = W.kind[1] = K_NO_TCP;
    a_start();
    CHECK(g_try == 2 && g_done_at > 27000 && g_done_at <= 30000, "%d tries, %llu ms", g_try, (unsigned long long)g_done_at);
    CHECK(g_polls <= 265, "%d waits", g_polls); /* 5 s of 20 ms and 10 s of 1 s */
    fresh("a server that takes the request and is silent");
    W.kind[0] = W.kind[1] = K_SILENT;
    a_start();
    CHECK(g_try == 2 && g_polls_up <= 30, "%d waits once connected", g_polls_up);

    /* the wireless goes, soc does not open again */
    fresh("the wireless is gone at the second try");
    W.kind[0] = K_REFUSED, W.wifi_from = 500;
    a_start();
    CHECK(g_try == 2 && g_res == UPD_R_OFFLINE && strstr(g_log, "update: try 2 from ") && strstr(g_log, ", no request\n"), "%s: %s", upd_result_name(g_res), g_log);
    for (int i = 0; i < 6; i++) {
        fresh("a service that does not start");
        W.kind[0] = K_REFUSED;
        *(i / 2 == 0 ? &W.ac_fails : i / 2 == 1 ? &W.ssl_fails : &W.soc_fails) = 1 + i % 2;
        a_start();
        CHECK(g_try == 1 + i % 2 && g_res == (i % 2 ? UPD_R_NO_ANSWER : UPD_R_ERROR), "%d tries, %s", g_try, upd_result_name(g_res));
        CHECK(!(i % 2) || strstr(g_log, "update: no answer (curl 7, source 1, phase connect) in "), "%s", g_log);
    }

    /* the game closed at every field of four checks */
    for (int k = 0; k < 4; k++)
        for (u64 at = 1; at < 34000; at += k < 2 ? FIELD_MS : 10 * FIELD_MS) {
            fresh("closed in the middle");
            W.close_at = at;
            W.kind[0] = k == 0 ? K_CUT : k == 1 ? K_NO_NAME : K_NO_TCP;
            W.kind[1] = k == 3 ? K_SILENT : K_OK;
            W.wifi_from = 0, W.wifi_to = 300, W.dns[0] = k == 2 ? 3000 : 100;
            a_start();
            if (!g_closed) break;
        }

    /* Check now: the same two tries, "Checking..." until the last one is over, no note; then again */
    fresh("Check now after a start without an answer");
    W.kind[0] = W.kind[1] = K_NO_NAME;
    a_start();
    W.kind[0] = K_NO_NAME, W.kind[1] = K_OK;
    a_check_now();
    CHECK(g_try == 2 && g_res == UPD_R_NEWER && strstr(g_log, "update: check now: newer 0.3.1"), "%d tries: %s", g_try, g_log);
    W.kind[1] = K_REFUSED;
    a_check_now();
    CHECK(g_try == 2 && g_res == UPD_R_NO_ANSWER, "%d tries", g_try);
    W.kind[0] = K_500, W.kind[1] = K_NO_NAME; /* the first address answered: no second try */
    a_check_now();
    CHECK(g_try == 1 && g_reqs == 2 && g_res == UPD_R_NO_ANSWER, "%d tries, %d requests", g_try, g_reqs);
}

static u64 g_rnd;
static int rnd(int n) { /* 0 .. n-1 */
    g_rnd = g_rnd * 6364136223846793005ull + 1442695040888963407ull;
    return (int)((g_rnd >> 33) % (u32)n);
}
static void random_sessions(int n) {
    static const int dns[] = {8, 10, 11, 300, 4990, 5040, 7000, 9990, 12000, 40000}, waits[] = {20, 20, 0, 5, 100, 1000};
    for (int s = 0; s < n; s++) {
        char name[32];
        snprintf(name, sizeof name, "session %d", s);
        g_rnd = (u64)s * 2654435761u + 99;
        rnd(2), rnd(2);
        fresh(name);
        for (int i = 0; i < SCRIPT; i++) W.kind[i] = rnd(3) ? K_NO_NAME + rnd(K_COUNT - 1) : K_OK, W.dns[i] = dns[rnd(rnd(2) ? 3 : 10)];
        W.blind = rnd(2), W.rtt = 1 + rnd(rnd(4) ? 200 : 6000), W.tls = rnd(rnd(4) ? 600 : 6000), W.first = rnd(rnd(4) ? 500 : 12000);
        g_cfg.update_wait = waits[rnd(6)];
        if (rnd(3) == 0) W.wifi_from = (u64)rnd(8000), W.wifi_to = W.wifi_from + (u64)rnd(12000);
        if (rnd(4) == 0) W.wifi_from = 0, W.wifi_to = (u64)rnd(12000);
        if (rnd(8) == 0) *(rnd(2) ? &W.soc_fails : rnd(2) ? &W.ssl_fails : &W.ac_fails) = 1 + rnd(2);
        if (rnd(5) == 0) W.close_at = 1 + (u64)rnd(30000);
        a_start();
        if (!g_closed && rnd(3) == 0) {
            W.close_at = 0;
            W.ac_fails = W.ssl_fails = W.soc_fails = 0;
            for (int i = 0; i < SCRIPT; i++) W.kind[i] = rnd(3) ? K_NO_NAME + rnd(K_COUNT - 1) : K_OK, W.dns[i] = dns[rnd(rnd(2) ? 3 : 10)];
            a_check_now();
        }
    }
}

int main(int argc, char **argv) {
    const int n = argc > 1 ? atoi(argv[1]) : 20000;
    FILE *f = fopen("tests/update/fixture-newer.txt", "rb");
    g_good_n = f ? fread(g_good, 1, sizeof g_good, f) : 0;
    if (f) fclose(f);
    if (!g_good_n) return printf("update_again: tests/update/fixture-newer.txt is missing\n"), 1;
    fixed();
    static const int ph[] = {UPH_WIFI, UPH_START, UPH_DNS, UPH_CONNECT, UPH_RECEIVE, UPH_PAUSE};
    g_name = "phases";
    for (int i = 0; i < 6; i++) CHECK(g_close_seen[ph[i]], "the game was never closed in the phase %s", phase_name(ph[i]));
    random_sessions(n);
    printf("update_again: %d fixed and %d random sessions, %d second tries, %d checks, %d failed\n", 6 + 6 + K_COUNT * K_COUNT + 9, n, g_seconds,
           g_checks, g_fail);
    return g_fail != 0;
}

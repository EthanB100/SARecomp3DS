/* The play app's update check: the worker thread and the main thread's side (update.h).
 *
 * The worker (update_fn) runs once a start, detached, on core 2 at the lowest priority. Its steps, each writing the
 * phase byte that the log names when the slot comes before the answer:
 *   1. ac: is the console online? ACU_GetWifiStatus every 250 ms for up to 10 s (a console still connecting after
 *      power-on). Still not: OFFLINE.
 *   2. sslc first (Mbed TLS takes its random numbers from sslcGenerateRandomData and ignores its result: without sslc
 *      the handshake's randomness would be whatever the buffer held), then soc with a 256 KiB buffer, then curl.
 *   3. The sources (update_source.h): source 1, then source 2 only after source 1 gave an HTTP answer that was not 200
 *      (after a DNS or connect failure the network is down: not tried). One HTTP/1.1 GET each, no cookie, no query,
 *      the user agent "sarecomp3ds"; redirects by hand, only to the two allowed hosts, at most 3. HTTP 403, 429 or 5xx:
 *      BUSY; DNS, connect, TLS, the deadline: NO_ANSWER; any other answer: UNREADABLE.
 *   4. A 200's body (at most 4,096 bytes) is read and its signature checked (update_core.c upd_read).
 *   5. Everything it started is ended in reverse order.
 *   6. When the network ended that try (NO_ANSWER), steps 1 to 5 once more after a pause of 2 s (update_core.h, "the
 *      check's two tries"; net_perform). Then the result is published (release store) and the thread ends: nobody is told of a first
 *      try that failed, but the log has a line for each.
 * Its whole deadline is 30 s from its start, both tries together (the transfer callback); only a DNS lookup inside soc:U
 * can outlast it, and then nothing waits for it. It never logs, draws, writes a file or touches the game. Its soc buffer
 * is taken by the main thread in update_start (one block at a fixed point of the start, not among dc_boot's allocations)
 * and freed by the worker.
 *
 * The exit: a worker can still be running when the app ends (the Wi-Fi wait, a lookup, the handshake). libctru's own
 * __libctru_exit frees the application heap before it ends the process, and that heap holds the worker's stack and
 * every block curl and Mbed TLS use: a worker that ran between the two would fault (Luma's error screen). hwsys.c
 * therefore gives the apps their own __libctru_exit (libctru's is weak), which leaves the heaps to the kernel
 * (it frees a process's memory once its threads are gone) unless a 3dsx loader goes on in this same process.
 * SA_UPDATE_EXIT_DRILL (a test build only) makes the Wi-Fi wait spin for its 10 s instead of sleeping, so that an
 * exit inside it meets a running worker every time: the console check of that rule.
 *
 * The main thread never calls soc, ssl, ac, curl or Mbed TLS (libctru's soc requests share one session: a call from
 * the main thread could queue behind a stuck lookup and freeze the game), never joins the worker, never waits for it.
 *
 * A test build (build_cia.sh --test-build, with -DSA_UPDATE_TEST_HOST=<address> -DSA_UPDATE_TEST_PORT=<port>) asks the
 * local test server (tools/test/update_server.py) over plain http, believes only the test key and reads only the
 * channel "test"; a release app neither trusts that key nor reads plain http. */
#include "hw.h"

#if SETTINGS_ON
#define CURL_STATICLIB
#include <3ds.h>
#include <curl/curl.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>

#include "update.h"
#include "update_core.h"
#include "update_source.h"
#include "version.h"
#include "warpmenu.h"

/* ---- where to ask, and whom to believe ---- */
#if defined(SA_UPDATE_TEST_HOST) != defined(SA_UPDATE_TEST_PORT)
#error "a test build of the update check needs both SA_UPDATE_TEST_HOST and SA_UPDATE_TEST_PORT"
#endif
#if defined(SA_UPDATE_EXIT_DRILL) && !defined(SA_UPDATE_TEST_HOST)
#error "SA_UPDATE_EXIT_DRILL is for a test build of the update check (SA_UPDATE_TEST_HOST) only"
#endif
#ifdef SA_UPDATE_TEST_HOST
#include "../../../tests/update/test_key.h"
/* the address and port as compile-time tokens (build.sh keeps quotes out of EXTRA_CFLAGS): 127.0.0.1 and 8642 are
 * each one preprocessing number */
#define UPD_STR2(x) #x
#define UPD_STR(x) UPD_STR2(x)
#define UPD_TEST_ORIGIN "http://" UPD_STR(SA_UPDATE_TEST_HOST) ":" UPD_STR(SA_UPDATE_TEST_PORT) "/"
static const char k_url1[] = UPD_TEST_ORIGIN "manifest-v1.txt";
static const char k_url2[] = "";
static const char k_allow1[] = UPD_TEST_ORIGIN, k_allow2[] = UPD_TEST_ORIGIN;
static const char k_protocols[] = "http";
#define UPD_CHANNEL UPD_CH_TEST
#define UPD_K1 UPD_TEST_KEY
#define UPD_K2 UPD_TEST_KEY_NONE
#else
static const char k_url1[] = UPD_URL_1;
static const char k_url2[] = UPD_URL_2;
static const char k_allow1[] = UPD_HOST_1, k_allow2[] = UPD_HOST_2;
static const char k_protocols[] = "https";
#define UPD_CHANNEL UPD_CH_RELEASE
#define UPD_K1 UPD_KEY_K1
#define UPD_K2 UPD_KEY_K2
#endif

#define UPD_FLAVOUR UPD_FL_NORMAL

#define UPD_WIFI_MS 10000u        /* how long it waits for the console to be online */
#define UPD_SOC_SIZE 0x40000u     /* soc's buffer, 256 KiB */
#define UPD_MAX_REDIRECTS 3
#define UPD_HDR_MAX 32768u        /* one answer's header lines (GitHub's are about 2 to 5 KB); more: unreadable */
#define UPD_DROP_MAX 262144u      /* an error page's body past UPD_BODY_MAX is counted and dropped up to this */

/* the worker's phases (g_phase), named in the log line "not done at the page (phase dns, 2710 ms)" */
enum { UPH_NONE, UPH_WIFI, UPH_START, UPH_DNS, UPH_CONNECT, UPH_RECEIVE, UPH_CHECK, UPH_PAUSE, UPH_DONE };
static const char *phase_name(int p) {
    static const char *const n[] = {"none", "wifi", "start", "dns", "connect", "receive", "check", "pause", "done"};
    return (unsigned)p <= UPH_DONE ? n[p] : "?";
}

/* why an answer was unreadable */
enum { WHY_READ, WHY_HTTP, WHY_REDIRECT, WHY_HOPS, WHY_BIG, WHY_HDR };

/* the worker's error codes for a step that has no service result */
#define UPD_ERR_THREAD 0xF0000001u
#define UPD_ERR_MEMORY 0xF0000002u
#define UPD_ERR_CURL 0xF0000003u

/* One try of the check, for its line in the log (log_tries): how it ended, and what its last request got as far as. */
typedef struct UpdTry {
    int res;         /* its UpdResult (CURRENT: a manifest was read) */
    u32 from, ms;    /* ms from the check's start to the try's; its whole time */
    u32 err;         /* with ERROR */
    int answers;     /* its whole HTTP answers */
    int source;      /* 0: it made no request; the rest is the last one's */
    u32 asked, end;  /* ms from the check's start to the request; the request's whole time */
    int name, tcp, tls, first; /* ms from the request's start to the name found, connected, the handshake done, the
                      * answer's first byte; -1: it never got there */
    int brief, waits, woke; /* net_perform's */
    long http;
    int curl, phase;
} UpdTry;

/* What the worker publishes (written by it before the release store of g_done, read by the main thread after an
 * acquire load; never touched by both at once). res: OFFLINE, NO_ANSWER, BUSY, UNREADABLE or ERROR; or CURRENT for
 * "a manifest was read" (the main thread judges it against the kept seq and the installed version). */
typedef struct UpdOut {
    int res;
    UpdManifest m;
    UpdReadErr rerr;
    int why;
    int source;      /* 1 or 2: the last source asked */
    long http;       /* its last HTTP status, 0 none */
    int curl;        /* its last curl result, 0 none */
    int phase;       /* where a network failure happened */
    u32 err;         /* with ERROR */
    u32 ms;          /* from the worker's start to its result */
    int tries;       /* 1 or 2 */
    UpdTry t[2];
} UpdOut;

static UpdOut g_out;
static int g_done;          /* 1: g_out is complete (release/acquire) */
static int g_phase;         /* relaxed: only for the log line of an unfinished check */
static u64 g_t0;            /* the tick the worker was started at (written before threadCreate) */
static UpdKeys g_keys;      /* decoded on the main thread before threadCreate, read only afterwards */
static u32 *g_sbuf;         /* soc's buffer: taken by update_start, handed to the worker, freed by it */

static u32 ms_since(u64 t0) { return (u32)((svcGetSystemTick() - t0) / (SYSCLOCK_ARM11 / 1000)); }
static void set_phase(int p) { __atomic_store_n(&g_phase, p, __ATOMIC_RELAXED); }

/* ---- one request, and the wait for its connection (both workers) ----
 * curl_easy_perform waits for its socket up to 1000 ms at a time and looks again when the socket reports something or the
 * time is over. On a New 3DS XL both connections of the only download with such a log stood 1000 and 1001 ms after the
 * name was found: exactly that limit, so the console's poll does not seem to report a finished connection, and curl sees
 * it only when its own wait is over. So the same transfer is driven here, as curl_easy_perform does it, but until the
 * connection stands with waits of update_wait ms (20) at most: that second becomes some 20 ms, for one small call to the
 * socket service every 20 ms, on the worker's core and priority, and no longer than the connection's limit. From then on
 * the waits are curl's own 1000 ms again: what arrives does wake them.
 * curl_easy_perform itself, as in 0.5.0, makes the check's second try, so that no console depends on the short waits; it
 * makes the download after a check that only its second try brought through, and everything with update_wait=0 in
 * config.txt. */
static int g_net_own; /* 1: only a second try came through. Written by the check's worker, read by the download's, which
                       * starts only after that one has ended */

typedef struct NetWait {
    u64 t0;          /* the request's start */
    int brief;       /* the longest wait until the connection stands, in ms; 0: curl_easy_perform */
    int up;          /* the connection stands (its handshake begins) or the answer has begun */
    int tcp_ms;      /* when it stood; -1: never, or a request without a handshake */
    int waits, woke; /* the waits until then, and how many of them the socket ended (the others ran out) */
} NetWait;

static void net_begin(NetWait *w, int brief) {
    memset(w, 0, sizeof *w);
    w->tcp_ms = -1;
    w->brief = brief > 0 ? brief : 0;
    w->t0 = svcGetSystemTick();
}

/* curl calls this between the connection and the handshake. Its own time of the connection stays unset when the
 * handshake never ends, and the log has to tell the two apart. */
static CURLcode net_on_tls(CURL *c, void *conf, void *u) {
    NetWait *w = u;
    (void)c;
    (void)conf;
    w->tcp_ms = (int)ms_since(w->t0);
    w->up = 1;
    return CURLE_OK;
}

static CURLcode net_perform(CURL *c, NetWait *w) {
    if (!w->brief) return curl_easy_perform(c);
    CURLM *m = curl_multi_init();
    if (!m) return CURLE_OUT_OF_MEMORY;
    CURLcode rc = CURLE_OUT_OF_MEMORY;
    if (curl_multi_add_handle(m, c) == CURLM_OK) {
        for (;;) {
            int running = 0, n = 0;
            CURLMcode e = curl_multi_perform(m, &running);
            if (e == CURLM_OK && !running) { /* the transfer has ended */
                const CURLMsg *g = curl_multi_info_read(m, &n);
                rc = g ? g->data.result : CURLE_BAD_FUNCTION_ARGUMENT;
                break;
            }
            const int up = w->up;
            if (e == CURLM_OK) e = curl_multi_poll(m, NULL, 0, up ? 1000 : w->brief, &n);
            if (!up) {
                w->waits++;
                w->woke += n > 0;
            }
            if (e != CURLM_OK) { /* as curl_easy_perform answers it */
                rc = e == CURLM_OUT_OF_MEMORY ? CURLE_OUT_OF_MEMORY : CURLE_BAD_FUNCTION_ARGUMENT;
                break;
            }
        }
        curl_multi_remove_handle(m, c);
    }
    curl_multi_cleanup(m);
    return rc;
}

/* one of curl's times of the request in ms, -1 = it never got there */
static int net_curl_ms(CURL *c, CURLINFO what) {
    curl_off_t us = 0;
    return curl_easy_getinfo(c, what, &us) == CURLE_OK && us > 0 ? (int)(us / 1000) : -1;
}
/* the log's "12", or "-" for a step a request never reached */
static const char *ms_text(int ms, char out[12]) {
    if (ms < 0) snprintf(out, 12, "-");
    else snprintf(out, 12, "%d", ms);
    return out;
}
/* when the connection stood: curl's time, or net_on_tls's when the handshake never ended */
static int net_tcp_ms(CURL *c, const NetWait *w) {
    const int t = net_curl_ms(c, CURLINFO_CONNECT_TIME_T);
    return t < 0 ? w->tcp_ms : t;
}

/* ---- the worker ---- */

typedef struct Body {
    char b[UPD_BODY_MAX];
    size_t n;
    int over;        /* the body passed UPD_BODY_MAX */
    size_t dropped;  /* bytes of an error page past UPD_BODY_MAX, counted and dropped */
    size_t hdr;      /* header bytes of this answer */
    int hdr_over;    /* they passed UPD_HDR_MAX */
    CURL *h;         /* the transfer, for its status inside on_write */
} Body;
static Body g_body; /* the worker's only: one request at a time */
static NetWait g_wait; /* and its connection's wait */

/* The body: up to UPD_BODY_MAX bytes. Past it, a 200 aborts (more than a manifest may be: "too long"); any other
 * answer (an error page, often longer) is counted and dropped, so that its HTTP status decides what it was (busy, a
 * redirect, http N; and after a 5xx the second source is asked). */
static size_t on_write(char *p, size_t s, size_t n, void *u) {
    Body *b = u;
    size_t k = s * n;
    set_phase(UPH_RECEIVE);
    if (b->over || k > UPD_BODY_MAX - b->n) {
        long st = 0;
        b->over = 1;
        if (curl_easy_getinfo(b->h, CURLINFO_RESPONSE_CODE, &st) != CURLE_OK || st == 200 || st == 0 ||
            k > UPD_DROP_MAX - b->dropped)
            return 0; /* abort (CURLE_WRITE_ERROR) */
        b->dropped += k;
        return k;
    }
    memcpy(b->b + b->n, p, k);
    b->n += k;
    return k;
}

static size_t on_header(char *p, size_t s, size_t n, void *u) {
    Body *b = u;
    size_t k = s * n;
    (void)p;
    set_phase(UPH_RECEIVE);
    g_wait.up = 1;
    if (k > UPD_HDR_MAX - b->hdr) { /* header lines past any real answer's: abort (CURLE_WRITE_ERROR) */
        b->hdr_over = 1;
        return 0;
    }
    b->hdr += k;
    return k;
}

/* called once the socket exists, before it connects: the name is resolved by then */
static int on_sockopt(void *u, curl_socket_t fd, curlsocktype purpose) {
    (void)u;
    (void)fd;
    (void)purpose;
    set_phase(UPH_CONNECT);
    return CURL_SOCKOPT_OK;
}

static int on_xfer(void *u, curl_off_t a, curl_off_t b, curl_off_t c, curl_off_t d) {
    (void)u;
    (void)a;
    (void)b;
    (void)c;
    (void)d;
    return ms_since(g_t0) >= UPD_DEADLINE_MS; /* non-zero aborts the transfer */
}

static int allowed(const char *url) {
    return url && (!strncmp(url, k_allow1, strlen(k_allow1)) || !strncmp(url, k_allow2, strlen(k_allow2)));
}

/* One GET of url into g_body, in try n, noted in t for the log. CURLE_OK: *http holds the status and, for a redirect,
 * loc the target (empty when the answer named none). */
static CURLcode get_once(const char *url, int n, UpdTry *t, long *http, char *loc, size_t cap) {
    long connect_ms, whole_ms;
    *http = 0;
    loc[0] = 0;
    memset(&g_body, 0, sizeof g_body);
    u32 used = ms_since(g_t0);
    t->asked = used;
    t->end = 0;
    t->name = t->tcp = t->tls = t->first = -1;
    t->brief = t->waits = t->woke = 0;
    if (used >= UPD_DEADLINE_MS) return CURLE_OPERATION_TIMEDOUT;
    upd_check_limits(n, UPD_DEADLINE_MS - used, &connect_ms, &whole_ms);
    CURL *c = curl_easy_init();
    if (!c) return CURLE_OUT_OF_MEMORY;
    g_body.h = c;
    set_phase(UPH_DNS); /* curl resolves the name before it makes the socket (on_sockopt) */
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_USERAGENT, "sarecomp3ds");
    curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, k_protocols);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT_MS, connect_ms);
    curl_easy_setopt(c, CURLOPT_TIMEOUT_MS, whole_ms);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_IPRESOLVE, (long)CURL_IPRESOLVE_V4);
    curl_easy_setopt(c, CURLOPT_HTTP_VERSION, (long)CURL_HTTP_VERSION_1_1);
    curl_easy_setopt(c, CURLOPT_FORBID_REUSE, 1L);
    curl_easy_setopt(c, CURLOPT_BUFFERSIZE, 16384L);
    /* trust comes from the manifest's signature, not from the certificate (README, "Trust") */
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 0L);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, on_write);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &g_body);
    curl_easy_setopt(c, CURLOPT_HEADERFUNCTION, on_header);
    curl_easy_setopt(c, CURLOPT_HEADERDATA, &g_body);
    curl_easy_setopt(c, CURLOPT_SOCKOPTFUNCTION, on_sockopt);
    curl_easy_setopt(c, CURLOPT_SSL_CTX_FUNCTION, net_on_tls);
    curl_easy_setopt(c, CURLOPT_SSL_CTX_DATA, &g_wait);
    curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, on_xfer);
    curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
    net_begin(&g_wait, n > 1 ? 0 : g_cfg.update_wait);
    CURLcode rc = net_perform(c, &g_wait);
    t->end = ms_since(g_wait.t0);
    t->name = net_curl_ms(c, CURLINFO_NAMELOOKUP_TIME_T);
    t->tcp = net_tcp_ms(c, &g_wait);
    t->tls = net_curl_ms(c, CURLINFO_APPCONNECT_TIME_T);
    t->first = net_curl_ms(c, CURLINFO_STARTTRANSFER_TIME_T);
    t->brief = g_wait.brief;
    t->waits = g_wait.waits;
    t->woke = g_wait.woke;
    if (rc == CURLE_OK && g_body.over) { /* an error page past the limit: its bytes were dropped, none is kept */
        g_body.n = 0;
    }
    if (rc == CURLE_OK) {
        char *r = NULL;
        curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, http);
        if (curl_easy_getinfo(c, CURLINFO_REDIRECT_URL, &r) == CURLE_OK && r && strlen(r) < cap) strcpy(loc, r);
    }
    curl_easy_cleanup(c);
    g_body.h = NULL;
    return rc;
}

/* A network failure's class: NO_ANSWER for DNS, connect, TLS, a cut or the deadline; UNREADABLE for a 200's body
 * over the limit, an error page past UPD_DROP_MAX or header lines past UPD_HDR_MAX; ERROR when curl ran out of
 * memory. */
static void net_fail(UpdOut *o, CURLcode rc) {
    o->curl = (int)rc;
    o->phase = __atomic_load_n(&g_phase, __ATOMIC_RELAXED);
    if (rc == CURLE_WRITE_ERROR && g_body.hdr_over) {
        o->res = UPD_R_UNREADABLE;
        o->why = WHY_HDR;
    } else if (rc == CURLE_WRITE_ERROR && g_body.over) {
        o->res = UPD_R_UNREADABLE;
        o->why = WHY_BIG;
    } else if (rc == CURLE_OUT_OF_MEMORY) {
        o->res = UPD_R_ERROR;
        o->err = UPD_ERR_CURL;
    } else
        o->res = UPD_R_NO_ANSWER;
}

/* One source with its redirects. 1: a 200 is in g_body; 0: an HTTP answer that was not usable (o says which); -1: no
 * HTTP answer (o says why). */
static int ask_source(int source, const char *url0, UpdOut *o) {
    char url[512], loc[512];
    snprintf(url, sizeof url, "%s", url0);
    o->source = source;
    o->http = 0;
    o->curl = 0;
    for (int hops = 0;; hops++) {
        long http = 0;
        CURLcode rc = get_once(url, o->tries, &o->t[o->tries - 1], &http, loc, sizeof loc);
        if (rc != CURLE_OK) {
            net_fail(o, rc);
            return -1;
        }
        o->http = http;
        o->t[o->tries - 1].answers++;
        if (http == 200) return 1;
        if (http == 301 || http == 302 || http == 307 || http == 308) {
            o->res = UPD_R_UNREADABLE;
            if (hops == UPD_MAX_REDIRECTS) {
                o->why = WHY_HOPS;
                return 0;
            }
            if (!allowed(loc)) {
                o->why = WHY_REDIRECT;
                return 0;
            }
            snprintf(url, sizeof url, "%s", loc);
            continue;
        }
        if (http == 403 || http == 429 || (http >= 500 && http <= 599)) o->res = UPD_R_BUSY;
        else {
            o->res = UPD_R_UNREADABLE;
            o->why = WHY_HTTP;
        }
        return 0;
    }
}

/* One try: steps 1 to 5 (the top of this file), with soc on the caller's block. */
static void check_once(UpdOut *o, u32 *sbuf) {
    int ac = 0, ssl = 0, soc = 0, cg = 0;
    Result r;

    o->res = UPD_R_ERROR;
    o->err = 0;
    o->source = o->curl = 0;
    o->http = 0;
    set_phase(UPH_WIFI);
    if (R_FAILED(r = acInit())) {
        o->err = (u32)r;
        goto out;
    }
    ac = 1;
#ifdef SA_UPDATE_EXIT_DRILL
    while (ms_since(g_t0) < UPD_WIFI_MS) { /* the exit drill (top of this file): user code on core 2 for 10 s */
    }
#endif
    for (u32 waited = 0;; waited += 250) {
        u32 ws = 0;
        if (R_SUCCEEDED(ACU_GetWifiStatus(&ws)) && ws) break;
        if (waited >= UPD_WIFI_MS || ms_since(g_t0) >= UPD_DEADLINE_MS) {
            o->res = UPD_R_OFFLINE;
            goto out;
        }
        svcSleepThread(250000000LL);
    }

    set_phase(UPH_START);
    if (R_FAILED(r = sslcInit(0))) { /* before any TLS work: the entropy (see the top of this file) */
        o->err = (u32)r;
        goto out;
    }
    ssl = 1;
    if (R_FAILED(r = socInit(sbuf, UPD_SOC_SIZE))) {
        o->err = (u32)r;
        goto out;
    }
    soc = 1;
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
        o->err = UPD_ERR_CURL;
        goto out;
    }
    cg = 1;

    int got = ask_source(1, k_url1, o);
    if (got == 0 && k_url2[0]) got = ask_source(2, k_url2, o); /* only after an HTTP answer that was not 200 */
    if (got == 1) {
        set_phase(UPH_CHECK);
        o->rerr = upd_read(g_body.b, g_body.n, &g_keys, UPD_CHANNEL, upd_flavour_name(UPD_FLAVOUR), &o->m);
        if (o->rerr == UPD_READ_OK) o->res = UPD_R_CURRENT; /* read: the main thread judges it */
        else {
            o->res = UPD_R_UNREADABLE;
            o->why = WHY_READ;
        }
    }

out:
    if (cg) curl_global_cleanup();
    if (soc) socExit();
    if (ssl) sslcExit();
    if (ac) acExit();
}

static void update_fn(void *arg) {
    UpdOut o;
    memset(&o, 0, sizeof o);
    u32 *sbuf = arg; /* update_start's block, 0x1000-aligned; freed below whatever happens */
    for (;;) {
        UpdTry *t = &o.t[o.tries++];
        t->from = ms_since(g_t0);
        check_once(&o, sbuf);
        t->res = o.res;
        t->err = o.err;
        t->source = o.source;
        t->http = o.http;
        t->curl = o.curl;
        t->phase = o.phase;
        t->ms = ms_since(g_t0) - t->from;
        if (!upd_check_again(o.tries, (UpdResult)o.res, t->answers, ms_since(g_t0))) break;
        set_phase(UPH_PAUSE);
        svcSleepThread(UPD_AGAIN_MS * 1000000LL);
    }
    if (o.tries > 1 && o.res == UPD_R_CURRENT) g_net_own = 1;
    if (o.tries > 1 && o.res == UPD_R_ERROR) { /* the network did not open again: the check ended as its first try did */
        o.res = o.t[0].res;
        o.source = o.t[0].source;
        o.http = o.t[0].http;
        o.curl = o.t[0].curl;
        o.phase = o.t[0].phase;
    }
    free(sbuf);
    o.ms = ms_since(g_t0);
    set_phase(UPH_DONE);
    g_out = o;
    __atomic_store_n(&g_done, 1, __ATOMIC_RELEASE);
}

/* ---- the main thread ---- */

/* A test build keeps its answers in a file of its own: the test server's seq and versions (tests/update fixtures,
 * seq 10 to 12, "0.3.1") written into the release app's file would make that app call real answers stale and show
 * versions that do not exist, on the very card a release is tried on. */
#ifdef SA_UPDATE_TEST_HOST
#define UPD_FILE_NAME "update-test.txt"
#define UPD_TMP_NAME "update-test.tmp"
#else
#define UPD_FILE_NAME "update.txt"
#define UPD_TMP_NAME "update.tmp"
#endif
#define UPD_FILE DATA_DIR "/" UPD_FILE_NAME
#define UPD_TMP DATA_DIR "/" UPD_TMP_NAME

/* in the ELF for tools/packaging/build_cia.sh --release (version.h), and in the log once a start */
static const char k_version_marker[] = SA_VERSION_MARKER;
static void ix_log_marker(void); /* step 2's marker and whether this is the installed title (below) */
static void ix_remember(void);   /* step 2's line in update.txt (below) */

static UpdResult g_res;          /* this start's result once seen (UPD_R_NONE before) */
static int g_seen;               /* g_out was taken (or there is no worker) */
static u32 g_err;                /* with UPD_R_ERROR */
static UpdVersion g_installed;   /* SA_VERSION, or update_test_version */
static UpdVersion g_fresh;       /* with UPD_R_NEWER */
static int g_slot_done;          /* the slot has run: the Menu line, the note and the poll's late answers from here */
static int g_tv_bad;             /* update_test_version was given but is not a version: the app's own is used */
static int g_tv_given;           /* update_test_version was given: the check does not use update.txt */
static int g_worker;             /* a check's worker was started: g_done says when it has ended */
static int g_now;                /* the running or last check was started by Check now (Settings > Game) */
static int g_now_loaded;         /* update.txt is read for Check now (a start with the check Off did not read it) */

/* update.txt: this flavour's lines (g_st) and the file's text as read (the other flavour's lines are copied
 * unchanged by every write). Not used when the check is Off or not in this build. With update_test_version
 * (g_use_file 0) the check's own lines are neither used nor changed; Update now's line "plain" is, as it is no
 * version's answer but what this console's network does, and a test must meet the same. */
static int g_use_file;
static UpdFlavourState g_st;
static char g_old[UPD_STATE_MAX];
static size_t g_old_n;
static int g_dirty, g_dirty_plain; /* to be written: the check's lines; the line "plain" */

/* the note on the status line: 0 none, 1 due (waits for a moment the line allows it), 2 showing until g_note_until,
 * 3 shown (once a session) */
static int g_note;
static u64 g_note_until;
static char g_note_text[UPD_TEXT_MAX];

static u64 now_s(void) {
    time_t t = time(NULL);
    return t > 0 ? (u64)t : 0;
}

void update_start(void) {
    g_installed.p[0] = SA_VERSION_MAJOR;
    g_installed.p[1] = SA_VERSION_MINOR;
    g_installed.p[2] = SA_VERSION_PATCH;
    /* update_test_version: any value means a test (the check's lines in update.txt neither used nor changed); one
     * that is not a version N.N.N leaves the app's own (upd_version_parse writes only a whole version) and the slot
     * logs it */
    int tv_given = g_tv_given = g_cfg.update_test_version[0] != 0;
    g_tv_bad = tv_given &&
               !upd_version_parse(g_cfg.update_test_version, strlen(g_cfg.update_test_version), &g_installed);
    int keys = upd_keys_from_hex(UPD_K1, UPD_K2, &g_keys);
    if (!k_url1[0] || !keys || (!g_keys.set[0] && !g_keys.set[1])) { /* no address or no key: no check at all */
        g_res = UPD_R_COMPILED_OUT;
        g_seen = 1;
        return;
    }
    if (!g_cfg.update_check) { /* Off: nothing about updates at this start, not even a kept answer */
        g_res = UPD_R_OFF;
        g_seen = 1;
        return;
    }
    g_use_file = !tv_given;
    g_t0 = svcGetSystemTick();
    if (!(g_sbuf = memalign(0x1000, UPD_SOC_SIZE))) {
        g_res = UPD_R_ERROR;
        g_err = UPD_ERR_MEMORY;
        g_seen = 1;
        return;
    }
    /* detached, core 2 (idle until the render job starts there, which then outranks it), the lowest priority */
    if (!threadCreate(update_fn, g_sbuf, 64 * 1024, 0x3F, 2, true)) {
        free(g_sbuf);
        g_sbuf = NULL;
        g_res = UPD_R_ERROR;
        g_err = UPD_ERR_THREAD;
        g_seen = 1;
    } else
        g_worker = 1;
}

/* ---- update.txt (main thread only) ---- */

static int read_file(const char *path, char *buf, size_t cap) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    size_t n = fread(buf, 1, cap, f);
    int more = fgetc(f) != EOF;
    fclose(f);
    return more ? -2 : (int)n;
}

/* At the slot: the file, or a complete update.tmp of a write cut short between the delete and the rename. A missing,
 * damaged or too long file: nothing announced, nothing known, no "plain" (the worst result is the page once more and,
 * only if the default asks for a larger receive buffer, one more try with it). */
static void load_state(void) {
    memset(&g_st, 0, sizeof g_st);
    g_old_n = 0;
    int n = read_file(UPD_FILE, g_old, sizeof g_old);
    if (n == -1) n = read_file(UPD_TMP, g_old, sizeof g_old);
    if (n < 0) return;
    g_old_n = (size_t)n;
    UpdFlavourState f;
    upd_state_parse(g_old, g_old_n, UPD_FLAVOUR, &f);
    if (g_use_file) g_st = f;
    else g_st.has_plain = f.has_plain, g_st.plain = f.plain;
}

/* update.tmp written and read back, update.txt deleted, update.tmp renamed (FAT has no atomic replace: a cut between
 * the two leaves the complete update.tmp, which load_state reads). */
static void save_state(void) {
    static char text[UPD_STATE_MAX], back[UPD_STATE_MAX];
    const int plain = g_dirty_plain;
    if (!plain && !(g_dirty && g_use_file)) return;
    g_dirty = g_dirty_plain = 0;
    UpdFlavourState st = g_st;
    if (!g_use_file) { /* update_test_version: the check's lines stay as the file has them */
        upd_state_parse(g_old, g_old_n, UPD_FLAVOUR, &st);
        st.has_plain = g_st.has_plain, st.plain = g_st.plain;
    }
    const char *step = "text";
    int n = upd_state_write(g_old, g_old_n, UPD_FLAVOUR, &st, text, sizeof text);
    if (n < 0) goto fail;
    step = "write";
    FILE *f = fopen(UPD_TMP, "wb");
    if (!f) goto fail;
    size_t w = fwrite(text, 1, (size_t)n, f);
    if (fclose(f) != 0 || w != (size_t)n) goto fail_tmp;
    step = "read back";
    if (read_file(UPD_TMP, back, sizeof back) != n || memcmp(text, back, (size_t)n)) goto fail_tmp;
    step = "rename";
    remove(UPD_FILE);
    if (rename(UPD_TMP, UPD_FILE) != 0) goto fail; /* the complete update.tmp stays: load_state reads it */
    memcpy(g_old, text, (size_t)n);
    g_old_n = (size_t)n;
    hwlog_printf("update: " UPD_FILE_NAME " saved (%d bytes)\n", n);
    return;
fail_tmp:
    remove(UPD_TMP);
fail:
    hwlog_printf("update: " UPD_FILE_NAME " NOT saved (at %s): %s\n", step,
                 plain ? "a later start may ask for the larger receive buffer again" : "the page may show once more");
}

/* ---- the result ---- */

static const char *why_text(const UpdOut *o, char *buf, size_t n) {
    switch (o->why) {
    case WHY_READ: return upd_read_err_name(o->rerr);
    case WHY_HTTP: snprintf(buf, n, "http %ld", o->http); return buf;
    case WHY_REDIRECT: return "redirect to another host";
    case WHY_HOPS: return "too many redirects";
    case WHY_BIG: return "too long";
    case WHY_HDR: return "headers too long";
    }
    return "?";
}

/* A line for each try of the check that has just ended. "waits": how often net_perform looked whether the connection
 * stands, and how many of those waits the socket itself ended: with 0 of them the console's poll does not report it. */
static void log_tries(const UpdOut *o) {
    for (int i = 0; i < o->tries; i++) {
        const UpdTry *t = &o->t[i];
        char a[4][12], w[72];
        const char *how = t->res == UPD_R_CURRENT ? "answered" : upd_result_name((UpdResult)t->res);
        if (!t->source) {
            hwlog_printf("update: try %d from %lu ms: %s after %lu ms (error %08lX), no request\n", i + 1,
                         (unsigned long)t->from, how, (unsigned long)t->ms, (unsigned long)t->err);
            continue;
        }
        if (t->brief) snprintf(w, sizeof w, "%d waits of %d ms, the socket ended %d", t->waits, t->brief, t->woke);
        else snprintf(w, sizeof w, "curl's own waits");
        hwlog_printf("update: try %d from %lu ms: %s after %lu ms; source %d asked at %lu ms: name %s, connected %s (%s), "
                     "handshake %s, first byte %s, end %lu ms; http %ld, curl %d%s%s\n",
                     i + 1, (unsigned long)t->from, how, (unsigned long)t->ms, t->source, (unsigned long)t->asked,
                     ms_text(t->name, a[0]), ms_text(t->tcp, a[1]), w,
                     ms_text(t->tls, a[2]), ms_text(t->first, a[3]), (unsigned long)t->end,
                     t->http, t->curl, t->curl ? ", phase " : "", t->curl ? phase_name(t->phase) : "");
    }
}

static int announced_before(const UpdVersion *v) {
    return g_st.has_announced && upd_version_cmp(v, &g_st.announced) <= 0;
}

/* Takes the worker's result if it is there (one acquire load), judges a read manifest against the kept seq and the
 * installed version, keeps an accepted answer in g_st, and writes its log line into line (a NEWER line without its
 * ending: the caller adds it). 1: taken now. */
static int take(char *line, size_t n) {
    if (g_seen || !__atomic_load_n(&g_done, __ATOMIC_ACQUIRE)) return 0;
    g_seen = 1;
    const UpdOut *o = &g_out;
    char w[32], v[12], i[12];
    log_tries(o);
    upd_version_str(&g_installed, i);
    switch (o->res) {
    case UPD_R_CURRENT: /* a manifest was read */
        g_res = upd_judge(&o->m, &g_installed, g_st.has_known, g_st.known_seq);
        if (g_res == UPD_R_STALE) {
            snprintf(line, n, "update: stale (seq %ld < %ld, source %d) in %lu ms", (long)o->m.seq,
                     (long)g_st.known_seq, o->source, (unsigned long)o->ms);
            break;
        }
        { /* an accepted answer always replaces the kept one, also with a lower version after a withdrawal; the file
           * is written only when it changes what is kept, or when its time is a day old (so a reminder kept for
           * an offline console lasts 13 to 14 days from the last answer, never more than UPD_KEEP_SECONDS) */
            UpdVersion kv;
            if (o->m.has_game) kv = o->m.version;
            else memset(&kv, 0, sizeof kv); /* no line for this game: nothing newer */
            u64 now = now_s();
            int changed = !g_st.has_known || g_st.known_seq != o->m.seq || upd_version_cmp(&g_st.known, &kv) ||
                          now < g_st.known_time || now - g_st.known_time >= 24 * 60 * 60;
            g_st.has_known = 1;
            g_st.known = kv;
            g_st.known_seq = o->m.seq;
            if (changed) {
                g_st.known_time = now;
                g_dirty = 1;
            }
        }
        if (g_res == UPD_R_NEWER) {
            g_fresh = o->m.version;
            upd_version_str(&g_fresh, v);
            snprintf(line, n, "update: newer %s (installed %s) seq %ld source %d in %lu ms", v, i, (long)o->m.seq,
                     o->source, (unsigned long)o->ms);
        } else
            snprintf(line, n, "update: up to date (%s) seq %ld source %d in %lu ms", i, (long)o->m.seq, o->source,
                     (unsigned long)o->ms);
        break;
    case UPD_R_OFFLINE:
        g_res = UPD_R_OFFLINE;
        snprintf(line, n, "update: offline after %lu ms", (unsigned long)o->ms);
        break;
    case UPD_R_NO_ANSWER:
        g_res = UPD_R_NO_ANSWER;
        snprintf(line, n, "update: no answer (curl %d, source %d, phase %s) in %lu ms", o->curl, o->source,
                 phase_name(o->phase), (unsigned long)o->ms);
        break;
    case UPD_R_BUSY:
        g_res = UPD_R_BUSY;
        snprintf(line, n, "update: busy (http %ld, source %d) in %lu ms", o->http, o->source, (unsigned long)o->ms);
        break;
    case UPD_R_UNREADABLE:
        g_res = UPD_R_UNREADABLE;
        snprintf(line, n, "update: unreadable (%s, source %d) in %lu ms", why_text(o, w, sizeof w), o->source,
                 (unsigned long)o->ms);
        break;
    default:
        g_res = UPD_R_ERROR;
        g_err = o->err;
        snprintf(line, n, "update: could not start (error %08lX) in %lu ms", (unsigned long)o->err,
                 (unsigned long)o->ms);
        break;
    }
    return 1;
}

static void text_args(UpdTextArgs *a, const UpdVersion *newer) {
    memset(a, 0, sizeof *a);
    if (newer) a->newer = *newer;
    a->installed = g_installed;
    a->flavour = UPD_FLAVOUR;
    a->err = g_err;
}

static UpdDecideIn decide_in(int question_shown, int notice3d_shown) {
    UpdDecideIn in;
    memset(&in, 0, sizeof in);
    in.fresh = g_res;
    in.fresh_version = g_fresh;
    in.st = &g_st;
    in.now = now_s();
    in.installed = g_installed;
    in.question_shown = question_shown;
    in.notice3d_shown = notice3d_shown;
    return in;
}

/* The status line's note when this start's check ended without an answer it could use (upd_fail_note_text: one
 * sentence per reason; nothing for Off, up to date or newer). Never for a check started by Check now: its result is
 * on the Settings page the player is looking at. Once a session, as the newer version's note. */
static void fail_note(void) {
    if (g_now || g_note) return;
    UpdTextArgs a;
    text_args(&a, NULL);
    if (upd_fail_note_text(g_res, &a, g_note_text, sizeof g_note_text) > 0) {
        g_note = 1;
        hwlog_printf("update: note: %s\n", g_note_text);
    }
}

/* The page "A new version is out" for pv: its texts, and Update now when this start's own answer can be installed (a kept
 * one has no checked file here), nor points or notes. warpmenu_update_page's answer and row (*ok); -1 when a text does not
 * fit. */
static int show_page(u32 frame, const UpdVersion *pv, int *ok) {
    const int inst = update_install_offered() && !upd_version_cmp(pv, &g_fresh);
    static char t[6][UPD_TEXT_MAX];
    UpdTextArgs a;
    text_args(&a, pv);
    static const UpdText k[5] = {UPD_T_PAGE_TITLE, UPD_T_PAGE_P1, UPD_T_PAGE_P2, UPD_T_PAGE_P3, UPD_T_PAGE_OK};
    int fit = 1;
    for (int i = 0; i < 5; i++) fit &= upd_text(k[i], &a, t[i], sizeof t[i]) >= 0;
    if (inst) { /* paragraph 2 says what Update now does; the rows are Not now and Update now */
        a.total = g_out.m.file.size;
        fit &= upd_dl_text(UPD_DT_PAGE_P2, &a, t[2], sizeof t[2]) >= 0;
        fit &= upd_dl_text(UPD_DT_NOT_NOW, &a, t[4], sizeof t[4]) >= 0;
        fit &= upd_dl_text(UPD_DT_UPDATE_NOW, &a, t[5], sizeof t[5]) >= 0;
    }
    /* what is new: this start's answer's points for this game, under paragraph 1, one line each with a bullet; they
     * take paragraph 3's place (docs/design/update-notes.md: the page's room). A kept answer has none. */
    const int own = fit && g_seen && g_res == UPD_R_NEWER && !upd_version_cmp(pv, &g_fresh);
    if (own && g_out.m.npoints > 0) {
        size_t o = strlen(t[1]);
        for (int i = 0; i < g_out.m.npoints && o < sizeof t[1]; i++) {
            int k = snprintf(t[1] + o, sizeof t[1] - o, "\n%s %s", warpmenu_bullet(), g_out.m.point[i]);
            if (k < 0 || (size_t)k >= sizeof t[1] - o) {
                t[1][o] = 0; /* never met (4 of 56 bytes): the points that fit */
                break;
            }
            o += (size_t)k;
        }
        t[3][0] = 0;
    }
    /* the longer list, from the same answer: one more row, What's new, opens it */
    static char nr[64], nt[64];
    const char *text[UPD_NOTES_MAX];
    WarpMenuNotes notes = {nr, nt, text, 0};
    if (own && upd_text(UPD_T_NOTES_ROW, &a, nr, sizeof nr) >= 0 && upd_text(UPD_T_NOTES_TITLE, &a, nt, sizeof nt) >= 0)
        for (; notes.n < g_out.m.nnotes; notes.n++) text[notes.n] = g_out.m.note[notes.n];
    return fit ? warpmenu_update_page(frame, t[0], t[1], t[2], t[3], t[4], inst ? t[5] : NULL, notes.n ? &notes : NULL, ok)
               : -1;
}

/* What follows the rule's answer, at the slot and later: the page (pv; NULL: none is due), the log's line of this start's
 * answer (line; NULL: it has none yet), the note of a check that failed, and Update now if it was chosen. WM_APT_EXIT
 * when the app was closed on a page, else 0. */
static int answered(u32 frame, const UpdVersion *pv, const char *line) {
    char v[12];
    int ret = 0, ok = 0, shown = 0;
    if (pv) {
        int r = show_page(frame, pv, &ok);
        shown = r >= 0;
        if (r == WM_APT_EXIT) ret = WM_APT_EXIT;
    }
    /* this start's answer and the page, logged before an install they led to (Update now's page below) */
    if (line) {
        if (g_res == UPD_R_NEWER)
            hwlog_printf("%s, %s\n", line,
                         shown ? "page shown" : announced_before(&g_fresh) && !ok ? "announced before" : "kept for the next start");
        else hwlog_printf("%s\n", line);
    }
    if (line || g_res == UPD_R_ERROR) fail_note(); /* no wireless, no answer, ...: one sentence, no page */
    if (shown && !(line && g_res == UPD_R_NEWER)) { /* the page for a kept answer */
        upd_version_str(pv, v);
        hwlog_printf("update: page shown for %s (kept answer)%s\n", v, ok ? "" : ", not confirmed");
    } else if (shown && !ok)
        hwlog_printf("update: page closed without OK: shown again at the next start\n");
    if (ok == 2) { /* Update now: the version counts as announced (the page shows once), then the install's page */
        hwlog_printf("update: page: Update now chosen\n");
        if (ret != WM_APT_EXIT && warpmenu_install_page(frame, 0) == WM_APT_EXIT) ret = WM_APT_EXIT;
    }
    if (ok) { /* only a row chosen on the page marks a version as announced */
        g_st.has_announced = 1;
        g_st.announced = *pv;
        g_dirty = 1;
    }
    return ret;
}

/* ---- the page that was not ready at the slot ----
 * The slot comes some 1.46 s after the check began, and on a console the answer took 1.46 to 1.52 s: it missed the slot
 * by a moment each time. So while nothing is being played yet (upd_place) the page still comes when its answer does, in
 * a pause like the Menu's. Nothing ever waits for it, and a start without a page has no pause.
 *
 * g_late: 1 from a slot without an answer (where a page could have been shown) until its page is due, it wants none, the
 * Menu has shown it (catch_up) or play begins. 2: the same, and an answer kept from an earlier start wants the page. That
 * one comes at the title at the latest; until then it is held back, as this start's own answer brings Update now and
 * what is new with it. */
static int g_late;
static UpdVersion g_late_v;   /* once it is due: the page's version, */
static char g_late_line[200]; /* and the log's line of this start's answer, "" without one */

int update_late_due(UpdPlace at) {
    if (!g_late || at == UPD_AT_MOVIE) return 0;
    if (at == UPD_AT_PLAY) {
        g_late = 0;
        return 0;
    }
    g_late_line[0] = 0;
    const int fresh = take(g_late_line, sizeof g_late_line);
    if (!fresh && !(g_late == 2 && at == UPD_AT_TITLE)) return 0;
    g_late = 0;
    UpdDecideIn in = decide_in(0, 0);
    if (upd_page_decision(&in, &g_late_v)) return 1;
    if (fresh) answered(0, NULL, g_late_line); /* no page: update.txt waits for the next pause, as for any late answer */
    return 0;
}

int update_late_page(u32 frame) {
    hwlog_printf("update: frame %lu the page that was not ready at the start\n", (unsigned long)frame);
    int ret = answered(frame, &g_late_v, g_late_line[0] ? g_late_line : NULL);
    save_state();
    return ret;
}

int update_slot(int ui, int question_shown, int notice3d_shown, u32 frame) {
    char line[200];
    g_slot_done = 1;
    hwlog_printf("update: %s\n", k_version_marker);
    ix_log_marker();
    if (g_tv_bad)
        hwlog_printf("update: update_test_version %s is not a version N.N.N: the app's own is compared, the check does "
                     "not use " UPD_FILE_NAME "\n", g_cfg.update_test_version);
    if (g_res == UPD_R_OFF) {
        hwlog_printf("update: off\n");
        return 0;
    }
    if (g_res == UPD_R_COMPILED_OUT) {
        hwlog_printf("update: not in this build (no address or no key)\n");
        return 0;
    }
    load_state();
    int fresh_now = 0;
    if (g_res == UPD_R_ERROR) {
        line[0] = 0;
        hwlog_printf("update: could not start (error %08lX)\n", (unsigned long)g_err);
    } else if (take(line, sizeof line))
        fresh_now = 1;
    else {
        g_late = ui && g_cfg.update_late && !question_shown && !notice3d_shown;
        hwlog_printf("update: not done at the page (phase %s, %lu ms)%s\n",
                     phase_name(__atomic_load_n(&g_phase, __ATOMIC_RELAXED)), (unsigned long)ms_since(g_t0),
                     g_late ? ", it may still come before play" : "");
    }

    UpdDecideIn in = decide_in(question_shown, notice3d_shown);
    UpdVersion pv;
    int page = ui && upd_page_decision(&in, &pv);
    if (page && g_late) { /* a kept answer's: this start's own may come in a moment (g_late) */
        g_late = 2;
        page = 0;
    }
    int ret = answered(frame, page ? &pv : NULL, fresh_now ? line : NULL);
    save_state();
    return ret;
}

/* A result that came after the slot: logged and kept; from play (note 1; not while its page may still come: g_late) a
 * newer version not announced yet gets the status line's note. The Menu takes it too (update_menu_line,
 * update_last_check), without the note, and no page follows at this start: it shows the line itself. update.txt is never
 * written here, in the middle of play: the next pause or the exit does it (update_pause). */
static void catch_up(int note) {
    char line[200];
    if (!g_slot_done || (note && g_late) || !take(line, sizeof line)) return;
    g_late = 0;
    if (g_now) { /* Check now's answer (the Settings page shows it) */
        hwlog_printf("update: check now: %s\n", line + (strncmp(line, "update: ", 8) ? 0 : 8));
        return;
    }
    if (g_res != UPD_R_NEWER) {
        hwlog_printf("%s\n", line);
        fail_note(); /* the answer came after the slot: the note, from play or the Menu alike */
        return;
    }
    int before = announced_before(&g_fresh);
    hwlog_printf("%s, %s\n", line, before ? "announced before" : "kept for the next start");
    if (note && !before && !g_note) { /* the note, once a session; the page follows at the next start */
        UpdTextArgs a;
        text_args(&a, &g_fresh);
        if (upd_text(UPD_T_NOTE, &a, g_note_text, sizeof g_note_text) >= 0) g_note = 1;
    }
}

void update_poll(u32 frame) {
    (void)frame;
    catch_up(1);
}

void update_pause(void) {
    if (!g_slot_done) return;
    ix_remember(); /* a worker that ended after its page was left */
    save_state();
}

const char *update_note_due(void) {
    if (g_note == 1) return g_note_text;
    if (g_note == 2) {
        if (osGetTime() < g_note_until) return g_note_text;
        g_note = 3;
    }
    return NULL;
}

void update_note_shown(void) {
    if (g_note != 1) return;
    g_note = 2;
    g_note_until = osGetTime() + 6000; /* 6 s of wall time from the first field it shows */
}

int update_menu_line(char *out, size_t cap) {
    catch_up(0);
    if (!g_slot_done || g_res == UPD_R_OFF || g_res == UPD_R_COMPILED_OUT) return 0;
    UpdDecideIn in = decide_in(0, 0);
    UpdVersion v;
    if (!upd_known_newer(&in, &v)) return 0;
    UpdTextArgs a;
    text_args(&a, &v);
    /* while the row "Update to %v" just below offers this very version, the line points to it, not to Releases */
    if (update_install_offered() && !upd_version_cmp(&v, &g_fresh))
        return upd_dl_text(UPD_DT_MENU_LINE, &a, out, cap) > 0;
    return upd_text(UPD_T_MENU_LINE, &a, out, cap) > 0;
}

int update_in_build(void) { return g_res != UPD_R_COMPILED_OUT; }

/* ---- Check now (Settings > Game) ---- */

int update_checking(void) { return g_worker && !__atomic_load_n(&g_done, __ATOMIC_ACQUIRE); }

/* step 2's worker (below) uses the network too, and libctru's soc has one session: never both */
static int ix_running_now(void);

int update_check_now_ready(void) {
    return g_res != UPD_R_COMPILED_OUT && g_slot_done && !update_checking() && !ix_running_now();
}

/* The same worker as at the start, started again from the main thread, which never waits for it: its answer is taken
 * by the Settings page's next frame (update_check_now_text), the Menu or play (catch_up), as the start's late answer.
 * The earlier answer is taken first; g_out is written only by the worker and read only after its release store. */
int update_check_now(void) {
    if (!update_check_now_ready()) return 0;
    catch_up(0); /* the start's answer, if it came after the last look */
    if (!g_now_loaded) {
        g_now_loaded = 1;
        if (g_res == UPD_R_OFF) { /* the start had the check Off: update.txt was not read */
            g_use_file = !g_tv_given;
            load_state();
        }
    }
    if (!(g_sbuf = memalign(0x1000, UPD_SOC_SIZE))) {
        g_res = UPD_R_ERROR;
        g_err = UPD_ERR_MEMORY;
        g_seen = 1;
        hwlog_printf("update: check now: could not start (no memory)\n");
        return 0;
    }
    g_res = UPD_R_NONE;
    g_seen = 0;
    g_now = 1;
    __atomic_store_n(&g_done, 0, __ATOMIC_RELEASE);
    set_phase(UPH_NONE);
    g_t0 = svcGetSystemTick();
    g_worker = 1;
    if (!threadCreate(update_fn, g_sbuf, 64 * 1024, 0x3F, 2, true)) {
        free(g_sbuf);
        g_sbuf = NULL;
        __atomic_store_n(&g_done, 1, __ATOMIC_RELEASE);
        g_res = UPD_R_ERROR;
        g_err = UPD_ERR_THREAD;
        g_seen = 1;
        hwlog_printf("update: check now: could not start (thread)\n");
        return 0;
    }
    hwlog_printf("update: check now asked\n");
    return 1;
}

/* Check now's help: its sentence, then what the check is doing or found ("Checking...", or this session's "Last
 * check" line); with Check for updates Off (on: the row's present value) only why it is greyed. result >= 0: the
 * line for that result instead (the help band's measure), UPD_R_COUNT for "Checking...". */
int update_check_now_text(int on, int result, char *out, size_t cap) {
    UpdTextArgs a;
    char h[UPD_TEXT_MAX], l[UPD_TEXT_MAX];
    if (result < 0) catch_up(0);
    text_args(&a, &g_fresh);
    if (!on) return upd_text(UPD_T_CHECK_OFF, &a, out, cap);
    if (upd_text(UPD_T_CHECK_HELP, &a, h, sizeof h) < 0) return -1;
    int r;
    if (result == (int)UPD_R_COUNT || (result < 0 && update_checking()))
        r = upd_text(UPD_T_CHECKING, &a, l, sizeof l);
    else if (result >= 0)
        r = update_last_check_as(result, l, sizeof l);
    else
        r = upd_last_check_text(g_res, &a, l, sizeof l);
    if (r < 0) l[0] = 0;
    int n = snprintf(out, cap, "%s\n%s", h, l);
    return n >= 0 && (size_t)n < cap ? n : -1;
}

int update_check_now_row(char *out, size_t cap) {
    UpdTextArgs a;
    text_args(&a, NULL);
    return upd_text(UPD_T_CHECK_ROW, &a, out, cap);
}

int update_checking_word(char *out, size_t cap) {
    UpdTextArgs a;
    text_args(&a, NULL);
    return upd_text(UPD_T_CHECKING, &a, out, cap);
}

int update_help_text(char *out, size_t cap) {
    UpdTextArgs a;
    text_args(&a, NULL);
    return upd_text(UPD_T_HELP, &a, out, cap);
}

int update_last_check(char *out, size_t cap) {
    catch_up(0);
    UpdTextArgs a;
    text_args(&a, &g_fresh);
    return upd_last_check_text(g_res, &a, out, cap);
}

/* The same line for another result (the Settings help band measures every line the row can show). No catch-up: it
 * changes nothing. */
int update_last_check_as(int result, char *out, size_t cap) {
    if (result < 0 || result >= (int)UPD_R_COUNT) {
        if (cap) out[0] = 0;
        return -1;
    }
    UpdTextArgs a;
    text_args(&a, &g_fresh);
    /* the widest a newer version and an error code can print (each part 0..999): measured before this start's answer
     * has come, the line must not wrap later when it names a longer version */
    a.newer.p[0] = a.newer.p[1] = a.newer.p[2] = 999;
    a.err = 0xFFFFFFFFu;
    return upd_last_check_text((UpdResult)result, &a, out, cap);
}

/* ==== step 2: Update now (the rules are update_dl.c's, tested on the PC) ====
 *
 * Who gets it: a build with the install (SA_UPDATE_OFFICIAL, made only by ./build.sh --release; or SA_UPDATE_TEST_INSTALL
 * in a test build of the check, against tools/test/update_server.py), running as the installed title of its flavour
 * (envIsHomebrew false, APT_GetProgramID equal to UPD_TID), after this start's own answer named a newer version with its
 * file. Every other build compiles the worker out and keeps step 1's page.
 *
 * The worker (ix_fn, one at a time, started only after step 1's worker has ended: libctru's soc has one session):
 *   1. the update's folder: files this game's update made for another version are deleted (never the other game's:
 *      the two share the folder), this file's .cia (a check that passed earlier) goes back to .part;
 *   2. online? (ac, up to 5 s); sslc, soc (256 KiB), curl, as step 1;
 *   3. the download into UPD_DL_DIR/<game>-<sha256>.part from UPD_DOWNLOAD_PREFIX + the signed path, always from that
 *      first address (GitHub's redirect is signed and expires), Range from the part's size, redirects by hand (at most
 *      UPD_DL_MAX_REDIRECTS, upd_dl_redirect_ok), every answer judged by upd_dl_take before a byte is written, no byte
 *      past the signed size, 1 KB/s for 30 s or it stops, B or the exit stop it at the next callback. The sockets are
 *      the system's own and there is one try. Only with a larger receive buffer asked for (update_rcvbuf) is a try
 *      that the network ends followed at once by steps 2 and 3 with plain sockets, once (ix_fetch; update_dl.h, "the
 *      tries");
 *   4. the check: the part's size and SHA-256 against the signed ones; equal: renamed to .cia; not: deleted;
 *   5. the install: the file's title ID must be this flavour's, AM's required space must be free; then (the main thread
 *      has held HOME and sleep) AM_StartCiaInstall (AM_StartCiaInstallOverwrite with update_install_overwrite=1),
 *      256 KiB pieces, every result checked, the pieces hashed as they are fed (their SHA-256 must be the signed one
 *      before AM_FinishCiaInstall), or AM_CancelCIAInstall on any error, a hash that differs or the exit.
 *      Never AM_DeleteTitle: the installed game is replaced only by AM's own commit at the end. The .cia is deleted
 *      once installed.
 * Every file it creates, writes, renames or deletes goes through ix_path_ok (upd_dl_write_path_ok): nothing outside
 * UPD_DL_DIR. It never logs: the main thread logs each state as it sees it. */

#if defined(SA_UPDATE_OFFICIAL) && defined(SA_UPDATE_TEST_HOST)
#error "SA_UPDATE_OFFICIAL is the release build (./build.sh --release): never with the test server's address"
#endif
#if defined(SA_UPDATE_TEST_INSTALL) && !defined(SA_UPDATE_TEST_HOST)
#error "SA_UPDATE_TEST_INSTALL is for a test build of the update check (SA_UPDATE_TEST_HOST and SA_UPDATE_TEST_PORT)"
#endif
#if defined(SA_UPDATE_OFFICIAL) || defined(SA_UPDATE_TEST_INSTALL)
#define UPD_INSTALL 1
#else
#define UPD_INSTALL 0
#endif

/* in the ELF: tools/packaging/build_cia.sh --release requires the first and refuses the second */
#if defined(SA_UPDATE_OFFICIAL)
static const char k_install_marker[] = "sarecomp3ds update install: release";
#elif defined(SA_UPDATE_TEST_INSTALL)
static const char k_install_marker[] = "sarecomp3ds update install: TEST BUILD";
#else
static const char k_install_marker[] = "sarecomp3ds update install: none";
#endif

#define UPD_TID 0x000400000FF35E00ULL

#ifdef SA_UPDATE_TEST_INSTALL
#define UPD_DL_PREFIX UPD_TEST_ORIGIN "download/"
#define UPD_DL_TEST_HOST UPD_STR(SA_UPDATE_TEST_HOST)
#else
#define UPD_DL_PREFIX UPD_DOWNLOAD_PREFIX
#define UPD_DL_TEST_HOST NULL
#endif

#define IX_BUF (128u * 1024u)       /* the download's stdio buffer and the check's reads */
#define IX_PIECE (256u * 1024u)     /* the install's pieces */
#define IX_DROP_MAX (256u * 1024u)  /* an answer that is not the file: its body is dropped up to this, then refused */
#define IX_EXIT_WAIT_MS 60000u      /* the app's exit waits at most this long for a worker inside the installer */
#define IX_WIFI_MS 5000u            /* how long the first try waits for the console to be online (the second UPD_WIFI_MS:
                                     * a console waking from sleep needs a while) */
#define IX_SOC_MS 3000u             /* how long soc is asked again when it does not open */

/* the worker's private codes for g_ix_err when no service result applies */
#define IX_ERR_THREAD 0xF0000011u
#define IX_ERR_MEMORY 0xF0000012u
#define IX_ERR_CURL 0xF0000013u
#define IX_ERR_PATH 0xF0000014u
#define IX_ERR_SHORT 0xF0000015u
#define IX_ERR_FED 0xF0000016u      /* the bytes fed to the installer were not the signed ones */

/* shared between the worker and the main thread (atomics; the file fields are written before the worker starts) */
static UpdFile g_ix_file;          /* the signed file (copied from g_out.m at the start) */
static int g_ix_started;           /* the main thread started a worker (or a check refused): the page shows g_ix_state */
static int g_ix_running;           /* 1 from threadCreate until the worker's last store */
static int g_ix_state;             /* UpdInst */
static u32 g_ix_done, g_ix_total;  /* bytes, for the bar */
static u32 g_ix_span; /* the bar's whole while only a kept part is hashed (ix_hash_prefix): its size; 0 = the file's */
static int g_ix_cancel, g_ix_exit; /* B; the app closes */
static int g_ix_hold_req, g_ix_hold_ack; /* the install asks the main thread to hold HOME and sleep, and it has */
static u32 g_ix_err;               /* a service result or an IX_ERR_* code */
static long g_ix_http;             /* the last HTTP status */
static int g_ix_curl;              /* the last curl result */
static int g_ix_take = -1;         /* the last answer's UpdDlTake */
static int g_ix_hops;              /* redirects followed in the last attempt */
static u32 g_ix_resumed;           /* the part's bytes the download went on from */
static char g_ix_host[64];         /* the host the last redirect named (followed or refused), for the log */
static int g_ix_host_refused;      /* 1: that redirect was refused */
static int g_ix_begun;             /* 1: the system's installer was started: its failures have a page of their own */
static int g_ix_fed_ok;            /* 1: the bytes fed to the installer hashed to the signed SHA-256 (the log's line) */
static int g_ix_plain;             /* 1: only plain tries from now on (upd_dl_next_try's memory; ix_remember) */
static u64 g_ix_need;              /* the free space the update asked (the failure's text) */
static u64 g_ix_t0;
static u64 g_ix_cancel_t;          /* the tick B was seen (main thread) */

/* Each stage's time and bytes, for one log line once the worker has ended (the worker writes them before its last
 * release store, the main thread reads them after the acquire load that sees it ended). */
enum { IXS_PREP, IXS_NET, IXS_REHASH, IXS_DOWNLOAD, IXS_VERIFY, IXS_INSTALL, IXS_FINISH, IXS_COUNT };
static const char *const k_ixs_name[IXS_COUNT] = {"prepare",  "network start", "hash of the kept part", "download",
                                                  "check",    "install",       "finish"};
static u32 g_ixs_ms[IXS_COUNT];
static u64 g_ixs_bytes[IXS_COUNT];
static int g_ix_stages_logged;

/* Each request of the download, for one log line of its own that tells what a failed connection got as far as: the
 * worker fills the next record once the request has ended and then counts it (release store); the main thread prints
 * it (ix_log_requests). Never an address: GitHub's redirect is signed. */
#define IX_REQ_MAX (2 * 2 * (UPD_DL_MAX_REDIRECTS + 1)) /* two tries, each at most twice from the first address (a 416) */
typedef struct IxReq {
    char host[64];
    int tries;              /* the try it belongs to: 1 or 2 */
    int asked, was, now;    /* the receive buffer asked for (0: a plain socket), and SO_RCVBUF before and after (-1:
                             * no socket was made) */
    int name, tcp, tls, first; /* ms from its start to the name found, connected, the handshake done, the answer's
                             * first byte; -1: it never got there */
    int brief, waits, woke; /* net_perform's */
    u32 ms, from, bytes;    /* its whole time; the byte it asked from; the bytes written to the part */
    int http, curl, oserr;
} IxReq;
static IxReq g_ix_req[IX_REQ_MAX];
static int g_ix_reqs;           /* the records that are complete */
static int g_ix_tries;          /* the try under way, 0 before the first */
static u32 g_ix_soc_end;        /* what soc answered when the first try closed it (written before g_ix_tries is 2) */

static int ix_get(int *p) { return __atomic_load_n(p, __ATOMIC_ACQUIRE); }
static void ix_set(int *p, int v) { __atomic_store_n(p, v, __ATOMIC_RELEASE); }
static int ix_running_now(void) { return ix_get(&g_ix_running); }

#if UPD_INSTALL
static void ix_progress(u64 done) { __atomic_store_n(&g_ix_done, (u32)done, __ATOMIC_RELAXED); }
static void ix_stage(int s, u64 t, u64 bytes) {
    g_ixs_ms[s] += ms_since(t);
    g_ixs_bytes[s] += bytes;
}

/* The download hashes as it writes: the SHA-256 of the part's first g_ix_sha_n bytes, as they were written to it
 * (the worker's only). The rule: before a request from offset N the hash covers exactly the part's first N bytes
 * (else they are read from the SD card and hashed first); a whole answer starts it again from 0. So a complete part
 * is judged without a second read, and the bytes fed to the installer are still hashed again before the install is
 * finished (ix_install): nothing reaches the installer that was not hashed. */
static UpdSha256 g_ix_sha;
static u64 g_ix_sha_n;
static int g_ix_sha_ok;

/* ---- the path rule: the only file calls that change anything ---- */
static int ix_path_ok(const char *p) { return upd_dl_write_path_ok(UPD_FLAVOUR, p); }
static int ix_remove(const char *p) { return ix_path_ok(p) ? remove(p) : -1; }
static int ix_rename(const char *a, const char *b) { return ix_path_ok(a) && ix_path_ok(b) ? rename(a, b) : -1; }
static FILE *ix_fopen_w(const char *p, const char *mode) { return ix_path_ok(p) ? fopen(p, mode) : NULL; }
static int ix_mkdir(const char *p) { return ix_path_ok(p) ? mkdir(p, 0777) : -1; }

#endif /* UPD_INSTALL */

static int64_t file_size(const char *p) {
    struct stat st;
    return stat(p, &st) == 0 && S_ISREG(st.st_mode) ? (int64_t)st.st_size : -1;
}

static u64 sd_free(void) {
    FS_ArchiveResource r;
    if (R_FAILED(FSUSER_GetArchiveResource(&r, SYSTEM_MEDIATYPE_SD))) return UPD_DL_SPACE_UNKNOWN;
    return (u64)r.clusterSize * r.freeClusters;
}

#if UPD_INSTALL
/* ---- the download ---- */
typedef struct Dl {
    FILE *f;
    char *vbuf;
    const char *part;
    u64 offset;        /* the byte this request asked from */
    u64 got;           /* the part's bytes after this answer's writes */
    int decided, take; /* the answer was judged (at its first body byte, or after it for an answer without one) */
    int has_len, has_range;
    u64 len, ra, rb, rt;
    u32 dropped;       /* bytes of an answer that is not the file */
    u64 wrote;         /* bytes written to the part by this answer (the log's download speed) */
    int sd_fail, over;
    int rcv_was, rcv_now; /* for the log (IxReq): SO_RCVBUF */
    NetWait w;         /* the request's start, and the wait for its connection */
    u64 heard;         /* when the last of its answer came (w.t0 before the first) */
    CURL *h;
} Dl;
static Dl g_dl;
static UpdDlTry g_ix_try;      /* the try under way: which sockets */
static UpdDlEnd g_ix_end;      /* how its last request ended, for upd_dl_next_try */

static int ci_prefix(const char *p, size_t n, const char *name) {
    size_t k = strlen(name);
    if (n < k) return 0;
    for (size_t i = 0; i < k; i++) {
        char c = p[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        if (c != name[i]) return 0;
    }
    return 1;
}

static size_t ix_on_header(char *p, size_t s, size_t n, void *u) {
    Dl *d = u;
    size_t k = s * n;
    d->heard = svcGetSystemTick();
    d->w.up = 1;
    if (k >= 5 && !memcmp(p, "HTTP/", 5)) { /* a new answer (after a 100 Continue or in a redirect chain) */
        d->has_len = d->has_range = 0;
        d->len = d->ra = d->rb = d->rt = 0;
    } else if (ci_prefix(p, k, "content-length:")) {
        size_t i = 15;
        while (i < k && (p[i] == ' ' || p[i] == '\t')) i++;
        u64 v = 0;
        int digits = 0;
        while (i < k && p[i] >= '0' && p[i] <= '9' && digits < 12) v = v * 10 + (u64)(p[i++] - '0'), digits++;
        while (i < k && (p[i] == ' ' || p[i] == '\t' || p[i] == '\r' || p[i] == '\n')) i++;
        if (digits && digits < 12 && i == k) {
            d->has_len = 1;
            d->len = v;
        }
    } else if (ci_prefix(p, k, "content-range:")) {
        size_t e = k;
        while (e > 14 && (p[e - 1] == '\r' || p[e - 1] == '\n')) e--;
        d->has_range = upd_dl_content_range(p + 14, e - 14, &d->ra, &d->rb, &d->rt);
    }
    return k;
}

static int ix_decide(Dl *d) {
    UpdDlAnswer a;
    memset(&a, 0, sizeof a);
    curl_easy_getinfo(d->h, CURLINFO_RESPONSE_CODE, &a.http);
    a.offset = d->offset;
    a.has_length = d->has_len;
    a.length = d->len;
    a.has_range = d->has_range;
    a.range_a = d->ra;
    a.range_b = d->rb;
    a.range_t = d->rt;
    a.size = g_ix_file.size;
    d->decided = 1;
    d->take = (int)upd_dl_take(&a);
    __atomic_store_n(&g_ix_http, a.http, __ATOMIC_RELAXED);
    __atomic_store_n(&g_ix_take, d->take, __ATOMIC_RELAXED);
    if (d->take == UPD_TAKE_WHOLE || d->take == UPD_TAKE_REST) {
        int whole = d->take == UPD_TAKE_WHOLE;
        d->f = ix_fopen_w(d->part, whole ? "wb" : "r+b");
        if (d->f && d->vbuf) setvbuf(d->f, d->vbuf, _IOFBF, IX_BUF); /* C: before any other operation on the stream */
        if (!d->f || (!whole && fseek(d->f, (long)d->offset, SEEK_SET) != 0)) {
            d->sd_fail = 1;
            return 0;
        }
        d->got = whole ? 0 : d->offset;
        if (whole) {
            g_ix_resumed = 0;
            upd_sha256_init(&g_ix_sha);
            g_ix_sha_n = 0;
            g_ix_sha_ok = 1;
        } else if (g_ix_sha_n != d->offset)
            g_ix_sha_ok = 0; /* not expected (ix_download hashed the part first): the separate check decides */
        ix_set(&g_ix_state, UPI_DOWNLOAD);
        ix_progress(d->got);
    }
    return 1;
}

static size_t ix_on_write(char *p, size_t s, size_t n, void *u) {
    Dl *d = u;
    size_t k = s * n;
    d->heard = svcGetSystemTick();
    if (!d->decided && !ix_decide(d)) return 0;
    if (!d->f) { /* a redirect's or an error's page: dropped, never written */
        if (k > IX_DROP_MAX - d->dropped) return 0;
        d->dropped += (u32)k;
        return k;
    }
    if (k > g_ix_file.size - d->got) { /* never a byte past the signed size */
        d->over = 1;
        return 0;
    }
    if (fwrite(p, 1, k, d->f) != k) {
        d->sd_fail = 1;
        return 0;
    }
    if (g_ix_sha_ok) {
        upd_sha256_add(&g_ix_sha, p, k);
        g_ix_sha_n += k;
    }
    d->got += k;
    d->wrote += k;
    ix_progress(d->got);
    return k;
}

static int ix_on_xfer(void *u, curl_off_t a, curl_off_t b, curl_off_t c, curl_off_t d) {
    (void)u;
    (void)a;
    (void)b;
    (void)c;
    (void)d;
    return ix_get(&g_ix_cancel) || ix_get(&g_ix_exit); /* non-zero aborts the transfer */
}

/* The first try's receive buffer (update_rcvbuf), set before the socket connects: it is the TCP window the console
 * offers, so the bytes per round trip. The system gives 8 KB, and as the game ships that is what is used: a plain try
 * never comes here. On a New 3DS XL neither download tried with 64 KB, on two networks, got an answer (the window field
 * has 16 bits); 32 KB has not been tried there yet. */
static int ix_on_sockopt(void *u, curl_socket_t fd, curlsocktype purpose) {
    (void)u;
    if (purpose != CURLSOCKTYPE_IPCXN) return CURL_SOCKOPT_OK;
    int v = 0;
    socklen_t l = sizeof v;
    g_dl.rcv_was = getsockopt(fd, SOL_SOCKET, SO_RCVBUF, &v, &l) == 0 ? v : -1;
    g_ix_end.changed = 1;
    v = g_cfg.update_rcvbuf;
    setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &v, sizeof v); /* refused: the default stays, and the log says so */
    v = 0;
    l = sizeof v;
    g_dl.rcv_now = getsockopt(fd, SOL_SOCKET, SO_RCVBUF, &v, &l) == 0 ? v : -1;
    return CURL_SOCKOPT_OK;
}

/* the host of an address, for the log: what follows "://" up to '/', ':', '?' or '#', printable ASCII only, at most
 * cap - 1 characters ("(none)" for no address) */
static void ix_host_of(const char *url, char *out, size_t cap) {
    size_t i = 0, n = 0;
    const char *h = url ? strstr(url, "://") : NULL;
    h = h ? h + 3 : url;
    while (h && h[i] && h[i] != '/' && h[i] != ':' && h[i] != '?' && h[i] != '#' && n < cap - 1) {
        char c = h[i++];
        out[n++] = c > 0x20 && c < 0x7F ? c : '?';
    }
    if (!n) snprintf(out, cap, "(none)");
    else out[n] = 0;
}

/* the request has ended: what the next try's rule asks, and the log's record */
static void ix_note_request(CURL *c, const char *url, CURLcode rc, long http) {
    const u32 ms = ms_since(g_dl.w.t0);
    const int n = g_ix_reqs; /* only the worker writes it */
    g_ix_end.no_name = rc == CURLE_COULDNT_RESOLVE_HOST;
    g_ix_end.quiet_ms = ms_since(g_dl.heard);
    if (n >= IX_REQ_MAX) return;
    IxReq *q = &g_ix_req[n];
    long e = 0;
    ix_host_of(url, q->host, sizeof q->host);
    q->tries = g_ix_tries;
    q->asked = g_ix_try == UPD_TRY_BUFFER ? g_cfg.update_rcvbuf : 0;
    q->was = g_dl.rcv_was;
    q->now = g_dl.rcv_now;
    q->name = net_curl_ms(c, CURLINFO_NAMELOOKUP_TIME_T);
    q->tcp = net_tcp_ms(c, &g_dl.w);
    q->tls = net_curl_ms(c, CURLINFO_APPCONNECT_TIME_T);
    q->first = net_curl_ms(c, CURLINFO_STARTTRANSFER_TIME_T);
    q->brief = g_dl.w.brief;
    q->waits = g_dl.w.waits;
    q->woke = g_dl.w.woke;
    q->ms = ms;
    q->from = (u32)g_dl.offset;
    q->bytes = (u32)g_dl.wrote;
    q->http = (int)http;
    q->curl = (int)rc;
    q->oserr = rc != CURLE_OK && curl_easy_getinfo(c, CURLINFO_OS_ERRNO, &e) == CURLE_OK ? (int)e : 0;
    ix_set(&g_ix_reqs, n + 1);
}

/* One request of url from offset, its socket as the try says (g_ix_try). CURLE_OK with *http and, for a redirect,
 * loc. */
static CURLcode ix_get_once(const char *url, u64 offset, const char *part, char *vbuf, long *http, char *loc,
                            size_t cap) {
    char range[32];
    *http = 0;
    loc[0] = 0;
    memset(&g_dl, 0, sizeof g_dl);
    g_dl.part = part;
    g_dl.vbuf = vbuf;
    g_dl.offset = offset;
    g_dl.take = -1;
    g_dl.rcv_was = g_dl.rcv_now = -1;
    CURL *c = curl_easy_init();
    if (!c) return CURLE_OUT_OF_MEMORY;
    g_dl.h = c;
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_USERAGENT, "sarecomp3ds");
    curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, k_protocols);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT_MS, upd_dl_connect_ms(g_ix_try));
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 1024L); /* under 1 KB/s for 30 s: stopped, the part kept */
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 30L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_IPRESOLVE, (long)CURL_IPRESOLVE_V4);
    curl_easy_setopt(c, CURLOPT_HTTP_VERSION, (long)CURL_HTTP_VERSION_1_1);
    curl_easy_setopt(c, CURLOPT_FORBID_REUSE, 1L);
    curl_easy_setopt(c, CURLOPT_BUFFERSIZE, 65536L);
    /* as step 1: the signed size and SHA-256 decide what is installed, not the certificate */
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 0L);
    if (offset) {
        snprintf(range, sizeof range, "%llu-", (unsigned long long)offset);
        curl_easy_setopt(c, CURLOPT_RANGE, range);
    }
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, ix_on_write);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &g_dl);
    curl_easy_setopt(c, CURLOPT_HEADERFUNCTION, ix_on_header);
    curl_easy_setopt(c, CURLOPT_HEADERDATA, &g_dl);
    curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, ix_on_xfer);
    curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
    if (g_ix_try == UPD_TRY_BUFFER) curl_easy_setopt(c, CURLOPT_SOCKOPTFUNCTION, ix_on_sockopt);
    curl_easy_setopt(c, CURLOPT_SSL_CTX_FUNCTION, net_on_tls);
    curl_easy_setopt(c, CURLOPT_SSL_CTX_DATA, &g_dl.w);
    net_begin(&g_dl.w, g_net_own ? 0 : g_cfg.update_wait);
    g_dl.heard = g_dl.w.t0;
    CURLcode rc = net_perform(c, &g_dl.w);
    ix_stage(IXS_DOWNLOAD, g_dl.w.t0, g_dl.wrote);
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, http);
    ix_note_request(c, url, rc, *http);
    if (rc == CURLE_OK && !g_dl.decided) ix_decide(&g_dl); /* an answer without a body (a redirect, a 416) */
    if (rc == CURLE_OK) {
        char *r = NULL;
        if (curl_easy_getinfo(c, CURLINFO_REDIRECT_URL, &r) == CURLE_OK && r && strlen(r) < cap) strcpy(loc, r);
    }
    if (g_dl.f && fclose(g_dl.f) != 0) g_dl.sd_fail = 1; /* the buffer's last bytes reach the card here */
    g_dl.f = NULL;
    curl_easy_cleanup(c);
    g_dl.h = NULL;
    __atomic_store_n(&g_ix_curl, (int)rc, __ATOMIC_RELAXED);
    return rc;
}

/* the host a redirect named, for the log */
static void ix_note_host(const char *loc, int refused) {
    ix_host_of(loc, g_ix_host, sizeof g_ix_host);
    g_ix_host_refused = refused;
}

/* the bar's whole back to the file's (every way out of ix_hash_prefix); returns r */
static int ix_span_end(int r) {
    __atomic_store_n(&g_ix_span, 0, __ATOMIC_RELAXED);
    return r;
}

/* The part's first n bytes read from the SD card and hashed (a part kept from an earlier try): 0, UPI_STOPPED or
 * UPI_F_SD. The page says "Checking the file" meanwhile. */
static int ix_hash_prefix(const char *part, u64 n, char *buf) {
    u64 t = svcGetSystemTick();
    __atomic_store_n(&g_ix_span, (u32)n, __ATOMIC_RELAXED); /* "Checking the file: X of <the kept part> MB" */
    ix_progress(0);
    ix_set(&g_ix_state, UPI_VERIFY);
    upd_sha256_init(&g_ix_sha);
    g_ix_sha_n = 0;
    g_ix_sha_ok = 0;
    FILE *f = fopen(part, "rb");
    if (!f) return ix_span_end(UPI_F_SD);
    while (g_ix_sha_n < n) {
        if (ix_get(&g_ix_cancel) || ix_get(&g_ix_exit)) {
            fclose(f);
            return ix_span_end(UPI_STOPPED);
        }
        size_t want = n - g_ix_sha_n > IX_BUF ? IX_BUF : (size_t)(n - g_ix_sha_n);
        size_t k = fread(buf, 1, want, f);
        upd_sha256_add(&g_ix_sha, buf, k);
        g_ix_sha_n += k;
        ix_progress(g_ix_sha_n);
        if (k < want) break;
    }
    int bad = ferror(f) || g_ix_sha_n != n;
    fclose(f);
    ix_stage(IXS_REHASH, t, g_ix_sha_n);
    if (bad) return ix_span_end(UPI_F_SD);
    g_ix_sha_ok = 1;
    ix_set(&g_ix_state, UPI_CONNECT); /* the state first, then the bar's whole back to the file's */
    return ix_span_end(0);
}

/* One try's download, from the part's size to the signed size. Returns the next state: UPI_INSTALL when the part is
 * complete and its hash, taken as it was written, is the signed one (renamed to .cia); UPI_VERIFY when it is complete
 * and that hash is another or was not taken (the separate check reads the file and decides); else a failure or
 * UPI_STOPPED. vbuf is the file's stdio buffer while a request runs and the prefix hash's buffer between them. */
static int ix_download(const char *part, const char *cia, char *vbuf) {
    static char url[UPD_DL_URL_MAX + 1], loc[UPD_DL_URL_MAX + 1], first[UPD_DL_URL_MAX + 1];
    g_ix_hops = 0; /* the log's failure line is about the last try */
    g_ix_host[0] = 0;
    g_ix_host_refused = 0;
    __atomic_store_n(&g_ix_http, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&g_ix_curl, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&g_ix_take, -1, __ATOMIC_RELAXED);
    if (upd_dl_url(UPD_DL_PREFIX, &g_ix_file, first, sizeof first) < 0) return UPI_F_ANSWER;
    for (int restarts = 0;; restarts++) {
        int drop = 0;
        u64 offset = upd_dl_resume(file_size(part), g_ix_file.size, &drop);
        if (drop && ix_remove(part) != 0) return UPI_F_SD;
        g_ix_resumed = (u32)offset;
        ix_progress(offset);
        if (offset == g_ix_file.size) return UPI_VERIFY; /* complete from an earlier try: only the check is left */
        if (offset && (!g_ix_sha_ok || g_ix_sha_n != offset)) {
            int e = ix_hash_prefix(part, offset, vbuf);
            /* a kept part that cannot be read goes, once, and the download starts from 0: kept, it would end every
             * later Update now at this place */
            if (e == UPI_F_SD && !restarts && ix_remove(part) == 0) {
                ix_set(&g_ix_state, UPI_CONNECT);
                continue;
            }
            if (e) return e;
        }
        snprintf(url, sizeof url, "%s", first); /* always from the first address: GitHub's redirect expires */
        for (int hops = 0;; hops++) {
            long http = 0;
            g_ix_hops = hops;
            CURLcode rc = ix_get_once(url, offset, part, vbuf, &http, loc, sizeof loc);
            if (g_dl.sd_fail) return UPI_F_SD;
            if (ix_get(&g_ix_exit)) return UPI_STOPPED;
            if (rc != CURLE_OK) {
                if (ix_get(&g_ix_cancel)) return UPI_STOPPED;
                if (rc == CURLE_OUT_OF_MEMORY) {
                    g_ix_err = IX_ERR_CURL;
                    return UPI_F_MEMORY;
                }
                if (g_dl.over) return UPI_F_ANSWER;              /* more bytes than the signed size: refused */
                if (g_dl.decided && !g_dl.f && g_dl.take != UPD_TAKE_WHOLE && g_dl.take != UPD_TAKE_REST)
                    return g_dl.take == UPD_TAKE_BUSY ? UPI_F_BUSY : UPI_F_ANSWER; /* an error page past its limit */
                return UPI_F_NET; /* no answer, cut, too slow: what came stays */
            }
            switch (g_dl.take) {
            case UPD_TAKE_WHOLE:
            case UPD_TAKE_REST:
                if (g_dl.got != g_ix_file.size) return UPI_F_NET; /* ended short: the next try goes on from here */
                if (!g_ix_sha_ok || g_ix_sha_n != g_ix_file.size) return UPI_VERIFY;
                {
                    uint8_t got[32];
                    upd_sha256_end(&g_ix_sha, got);
                    g_ix_sha_ok = 0;
                    /* this hash only ever spares a read: a match is enough, on anything else the file decides */
                    if (!upd_dl_match(g_ix_file.size, got, &g_ix_file)) return UPI_VERIFY;
                    if (ix_rename(part, cia) != 0) return UPI_F_SD;
                    return UPI_INSTALL;
                }
            case UPD_TAKE_REDIRECT:
                if (hops >= UPD_DL_MAX_REDIRECTS || !loc[0] || !upd_dl_redirect_ok(loc, UPD_DL_TEST_HOST)) {
                    ix_note_host(loc, 1);
                    return UPI_F_ANSWER;
                }
                ix_note_host(loc, 0);
                snprintf(url, sizeof url, "%s", loc);
                continue;
            case UPD_TAKE_RESTART: /* 416 to a Range: the part does not fit; once from 0, then refused */
                if (restarts || ix_remove(part) != 0) return restarts ? UPI_F_ANSWER : UPI_F_SD;
                break;
            case UPD_TAKE_BUSY: return UPI_F_BUSY;
            default: return UPI_F_ANSWER;
            }
            break; /* the restart */
        }
    }
}

/* The network for one try: ac (online within wifi_ms, else UPI_F_OFFLINE), sslc before any TLS work (the top of this
 * file), soc on the caller's buffer, curl. 0, or the state that ends the try. ix_net_close ends what was started.
 * soc is asked again for IX_SOC_MS: the second try opens it about a millisecond after it was closed on a connection
 * that hung, and one refusal would end that try (libctru's socInit can be called again after a failure). */
typedef struct IxNet {
    int ac, ssl, soc, cg;
} IxNet;

static int ix_net_open(IxNet *n, u32 *sbuf, u32 wifi_ms) {
    Result r;
    memset(n, 0, sizeof *n);
    if (R_FAILED(r = acInit())) goto no;
    n->ac = 1;
    for (u32 waited = 0;; waited += 250) {
        u32 ws = 0;
        if (R_SUCCEEDED(ACU_GetWifiStatus(&ws)) && ws) break;
        if (ix_get(&g_ix_exit) || ix_get(&g_ix_cancel)) return UPI_STOPPED;
        if (waited >= wifi_ms) return UPI_F_OFFLINE;
        svcSleepThread(250000000LL);
    }
    if (R_FAILED(r = sslcInit(0))) goto no;
    n->ssl = 1;
    for (u32 waited = 0; R_FAILED(r = socInit(sbuf, UPD_SOC_SIZE)); waited += 250) {
        svcSleepThread(250000000LL); /* first: while soc still holds the block it refused, nobody may touch it */
        if (ix_get(&g_ix_exit) || ix_get(&g_ix_cancel)) return UPI_STOPPED;
        if (waited >= IX_SOC_MS) goto no;
    }
    n->soc = 1;
    r = (Result)IX_ERR_CURL;
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) goto no;
    n->cg = 1;
    return 0;
no:
    g_ix_err = (u32)r;
    return UPI_F_MEMORY;
}

/* returns what soc answered (0: it was not open) */
static Result ix_net_close(IxNet *n) {
    Result r = 0;
    if (n->cg) curl_global_cleanup();
    if (n->soc) r = socExit();
    if (n->ssl) sslcExit();
    if (n->ac) acExit();
    memset(n, 0, sizeof *n);
    return r;
}

/* The bytes the part lacks: one try and, if upd_dl_next_try says so (only after one with the larger receive buffer;
 * update_dl.h, "the tries"), a second at once.
 * Between them the network is closed and opened anew: nothing of a connection that hung is left in soc, and a console
 * that slept or lost its Wi-Fi gets UPD_WIFI_MS to be online again. Returns ix_download's state, or why there was no
 * network. The waits have an end: a connection nobody answers costs 15 s (a try with the larger buffer 8 s before
 * that), one that falls silent 30 s more (36 s after a fast run: curl's mean over the last seconds), a soc that does
 * not open 3 s; only a name lookup inside soc cannot be cut short (this file's top). */
static int ix_fetch(const char *part, const char *cia, char *vbuf) {
    u32 *sbuf = memalign(0x1000, UPD_SOC_SIZE), *sbuf2 = NULL; /* soc's buffer */
    if (!sbuf) {
        g_ix_err = IX_ERR_MEMORY;
        return UPI_F_MEMORY;
    }
    int st, plain = ix_get(&g_ix_plain);
    g_ix_try = upd_dl_next_try(UPD_TRY_NONE, NULL, g_cfg.update_rcvbuf, &plain);
    for (int n = 1;; n++) {
        IxNet net;
        u64 t = svcGetSystemTick();
        memset(&g_ix_end, 0, sizeof g_ix_end);
        ix_set(&g_ix_tries, n);
        ix_set(&g_ix_state, UPI_CONNECT);
        /* another block for the second try, if there is memory: soc shares the block with this process, and nothing
         * says that it has let go of the first one a few milliseconds after its end */
        if (n > 1) sbuf2 = memalign(0x1000, UPD_SOC_SIZE);
        st = ix_net_open(&net, sbuf2 ? sbuf2 : sbuf, n > 1 ? UPD_WIFI_MS : IX_WIFI_MS);
        ix_stage(IXS_NET, t, 0);
        if (!st) st = ix_download(part, cia, vbuf);
        else if (st == UPI_F_MEMORY && n > 1) st = UPI_F_NET; /* it does not open again: as the first try ended */
        const Result soc_end = ix_net_close(&net); /* before the check too: nothing else of the network is needed */
        if (n == 1) g_ix_soc_end = (u32)soc_end;
        g_ix_end.state = (UpdInst)st;
        g_ix_end.stop = ix_get(&g_ix_cancel) || ix_get(&g_ix_exit);
        if (g_ix_end.stop && st == UPI_F_NET) st = UPI_STOPPED;
        g_ix_try = upd_dl_next_try(g_ix_try, &g_ix_end, g_cfg.update_rcvbuf, &plain);
        ix_set(&g_ix_plain, plain); /* the main thread writes it down at its next look (ix_remember) */
        if (g_ix_try == UPD_TRY_NONE) break;
    }
    free(sbuf);
    free(sbuf2);
    return st;
}

/* The check: the part's size and SHA-256 against the signed ones. UPI_INSTALL (renamed to .cia), UPI_F_BADFILE
 * (deleted), UPI_STOPPED, UPI_F_SD (a part that cannot be opened or read is deleted too: kept, it would end every
 * later Update now here). */
static int ix_verify(const char *part, const char *cia, char *buf) {
    u64 t0 = svcGetSystemTick();
    ix_set(&g_ix_state, UPI_VERIFY);
    ix_progress(0);
    FILE *f = fopen(part, "rb"); /* a read: no path rule needed, and the path is the update's own anyway */
    if (!f) {
        ix_remove(part);
        return UPI_F_SD;
    }
    UpdSha256 s;
    upd_sha256_init(&s);
    u64 n = 0;
    for (;;) {
        if (ix_get(&g_ix_cancel) || ix_get(&g_ix_exit)) {
            fclose(f);
            return UPI_STOPPED;
        }
        size_t k = fread(buf, 1, IX_BUF, f);
        if (k) {
            upd_sha256_add(&s, buf, k);
            n += k;
            ix_progress(n > g_ix_file.size ? g_ix_file.size : n);
        }
        if (k < IX_BUF) break;
        if (n > g_ix_file.size) break; /* longer than signed: no match, whatever follows */
    }
    int err = ferror(f);
    fclose(f);
    ix_stage(IXS_VERIFY, t0, n);
    if (err) {
        ix_remove(part);
        return UPI_F_SD;
    }
    uint8_t got[32];
    upd_sha256_end(&s, got);
    if (!upd_dl_match(n, got, &g_ix_file)) {
        if (ix_remove(part) != 0) return UPI_F_SD;
        return UPI_F_BADFILE;
    }
    if (ix_rename(part, cia) != 0) return UPI_F_SD;
    return UPI_INSTALL;
}

/* The install of cia (stdio path) through AM. UPI_DONE or a failure: AM_FinishCiaInstall is called only for the signed
 * bytes, any other end cancels the import. What a console keeps of the installed game then has not been seen, so no
 * page promises it once AM has started (g_ix_begun, update_install_view). */
static int ix_install(const char *cia, char *buf) {
    ix_set(&g_ix_state, UPI_INSTALL);
    ix_progress(0);
    Result r;
    int am = 0, st = UPI_F_INSTALL;
    Handle fh = 0, ch = 0;
    const char *fspath = cia + 5; /* "sdmc:" off: the SD archive's own path */
    if (R_FAILED(r = amInit())) {
        g_ix_err = (u32)r;
        return UPI_F_INSTALL;
    }
    am = 1;
    if (R_FAILED(r = FSUSER_OpenFileDirectly(&fh, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""),
                                             fsMakePath(PATH_ASCII, fspath), FS_OPEN_READ, 0))) {
        g_ix_err = (u32)r;
        st = UPI_F_SD;
        goto out;
    }
    AM_TitleInfo ti;
    memset(&ti, 0, sizeof ti);
    if (R_FAILED(r = AM_GetCiaFileInfo(MEDIATYPE_SD, &ti, fh))) {
        g_ix_err = (u32)r;
        goto out;
    }
    if (ti.titleID != UPD_TID) { /* signed, but not this flavour's game: nothing installed, the file goes */
        FSFILE_Close(fh);
        fh = 0;
        ix_remove(cia);
        st = UPI_F_TITLE;
        goto out;
    }
    u64 req = 0;
    if (R_FAILED(r = AM_GetCiaRequiredSpace(&req, MEDIATYPE_SD, fh))) {
        g_ix_err = (u32)r;
        goto out;
    }
    if (req + UPD_DL_SPACE_EXTRA > sd_free()) {
        g_ix_need = req + UPD_DL_SPACE_EXTRA + g_ix_file.size;
        st = UPI_F_SPACE;
        goto out;
    }
    /* HOME and sleep held by the main thread before AM starts. The worker waits for it without a time limit: the
     * page answers at its next turn (a HOME visit, or sleep, only delays that, and the step goes on when the player is
     * back), and while the worker runs the page cannot be left (update_install_view gives a row only when the worker
     * has ended, or after B). Only the app's exit or a B seen before the install began end the wait: nothing was
     * installed, and the checked file stays for the next try. */
    ix_set(&g_ix_hold_req, 1);
    while (!ix_get(&g_ix_hold_ack)) {
        if (ix_get(&g_ix_exit) || ix_get(&g_ix_cancel)) {
            st = UPI_STOPPED;
            goto out;
        }
        svcSleepThread(10000000LL);
    }
    u64 t_ins = svcGetSystemTick();
    ix_set(&g_ix_begun, 1);
    r = g_cfg.update_install_overwrite ? AM_StartCiaInstallOverwrite(&ch, MEDIATYPE_SD)
                                       : AM_StartCiaInstall(MEDIATYPE_SD, &ch);
    if (R_FAILED(r)) {
        g_ix_err = (u32)r;
        ch = 0;
        goto out;
    }
    /* Nothing reaches the installer unhashed: the bytes fed to AM are hashed as they go and compared with the signed
     * SHA-256 before AM_FinishCiaInstall (the check before the install read the file once; this is the read AM gets) */
    UpdSha256 fed;
    upd_sha256_init(&fed);
    for (u64 off = 0; off < g_ix_file.size;) {
        if (ix_get(&g_ix_exit)) { /* the console closes the app: the import is cancelled */
            AM_CancelCIAInstall(ch);
            ch = 0;
            st = UPI_STOPPED;
            goto out;
        }
        u32 want = g_ix_file.size - off > IX_PIECE ? IX_PIECE : (u32)(g_ix_file.size - off), rd = 0, wr = 0;
        if (R_FAILED(r = FSFILE_Read(fh, &rd, off, buf, want)) || rd != want) {
            g_ix_err = R_FAILED(r) ? (u32)r : IX_ERR_SHORT;
            AM_CancelCIAInstall(ch);
            ch = 0;
            st = UPI_F_SD;
            goto out;
        }
        upd_sha256_add(&fed, buf, rd);
        if (R_FAILED(r = FSFILE_Write(ch, &wr, off, buf, rd, 0)) || wr != rd) {
            g_ix_err = R_FAILED(r) ? (u32)r : IX_ERR_SHORT;
            AM_CancelCIAInstall(ch);
            ch = 0;
            goto out;
        }
        off += rd;
        ix_progress(off);
    }
    ix_stage(IXS_INSTALL, t_ins, g_ix_file.size);
    uint8_t fed_sha[32];
    upd_sha256_end(&fed, fed_sha);
    if (!upd_dl_match(g_ix_file.size, fed_sha, &g_ix_file)) { /* not the bytes that were checked: cancelled, deleted */
        AM_CancelCIAInstall(ch);
        ch = 0;
        FSFILE_Close(fh);
        fh = 0;
        ix_remove(cia);
        g_ix_err = IX_ERR_FED;
        st = UPI_F_BADFILE;
        goto out;
    }
    ix_set(&g_ix_fed_ok, 1); /* the main thread logs it (update_install_view): a log shows the second hash ran */
    if (ix_get(&g_ix_exit)) { /* the app closes: no commit is begun (the exit waits only for one under way) */
        AM_CancelCIAInstall(ch);
        ch = 0;
        st = UPI_STOPPED;
        goto out;
    }
    u64 t_fin = svcGetSystemTick();
    r = AM_FinishCiaInstall(ch);
    ix_stage(IXS_FINISH, t_fin, 0);
    if (R_FAILED(r)) { /* AM has closed the handle */
        g_ix_err = (u32)r;
        ch = 0;
        goto out;
    }
    ch = 0;
    st = UPI_DONE;
out:
    if (ch) AM_CancelCIAInstall(ch);
    if (fh) FSFILE_Close(fh);
    if (am) amExit();
    if (st == UPI_DONE) ix_remove(cia); /* installed: the copy is not needed (a failure keeps it for the next try) */
    return st;
}

static void ix_fn(void *arg) {
    (void)arg;
    int st = UPI_F_MEMORY;
    u64 t = svcGetSystemTick();
    g_ix_sha_ok = 0;
    g_ix_sha_n = 0;
    char *vbuf = NULL, *buf = NULL;
    static char part[UPD_DL_FILE_PATH_MAX], cia[UPD_DL_FILE_PATH_MAX];
    if (upd_dl_file_path(UPD_FLAVOUR, g_ix_file.sha, ".part", part, sizeof part) < 0 ||
        upd_dl_file_path(UPD_FLAVOUR, g_ix_file.sha, ".cia", cia, sizeof cia) < 0) {
        g_ix_err = IX_ERR_PATH;
        goto out;
    }
    if (!(vbuf = malloc(IX_BUF)) || !(buf = malloc(IX_PIECE))) {
        g_ix_err = IX_ERR_MEMORY;
        goto out;
    }
    /* the folder: create it, clear what this game's update made for another version (upd_dl_sweep: never the other
     * game's files), bring a checked .cia back to .part */
    ix_mkdir(UPD_DL_DIR);
    DIR *dir = opendir(UPD_DL_DIR);
    if (dir) {
        static char p[UPD_DL_FILE_PATH_MAX];
        struct dirent *e;
        while ((e = readdir(dir))) {
            if (!upd_dl_sweep(UPD_FLAVOUR, e->d_name, g_ix_file.sha)) continue;
            if (snprintf(p, sizeof p, "%s/%s", UPD_DL_DIR, e->d_name) < (int)sizeof p) ix_remove(p);
        }
        closedir(dir);
    }
    if (file_size(cia) >= 0) {
        ix_remove(part);
        if (ix_rename(cia, part) != 0) {
            st = UPI_F_SD;
            goto out;
        }
    }
    int64_t have = file_size(part);
    ix_stage(IXS_PREP, t, 0);
    st = UPI_VERIFY; /* a complete part: only the check and the install are left */
    if (have != (int64_t)g_ix_file.size) { /* the network only when bytes are missing */
        st = ix_fetch(part, cia, vbuf);
        if (st != UPI_VERIFY && st != UPI_INSTALL) goto out;
    }
    if (st == UPI_VERIFY) st = ix_verify(part, cia, buf); /* a part not hashed as it was written */
    if (st != UPI_INSTALL) goto out;
    st = ix_install(cia, buf);
out:
    free(vbuf);
    free(buf);
    ix_set(&g_ix_hold_req, 0);
    ix_set(&g_ix_state, st);
    ix_set(&g_ix_running, 0);
}
#endif /* UPD_INSTALL */

/* ---- step 2, the main thread ---- */

static int g_ix_title_ok = -1;  /* running as the installed title of this flavour (once a start) */
static int g_ix_logged = -1;    /* the state last logged */
static int g_ix_fed_logged;     /* the second hash's match is logged (once an install) */
static int g_ix_req_logged;     /* the requests logged so far, and the highest try */
static int g_ix_try_logged;
static int g_ix_held;           /* HOME and sleep held by update_install_view */
static bool g_ix_home_was, g_ix_sleep_was;

static int ix_title(void) {
    if (g_ix_title_ok < 0) {
        u64 pid = 0;
        g_ix_title_ok = !envIsHomebrew() && R_SUCCEEDED(APT_GetProgramID(&pid)) && pid == UPD_TID;
    }
    return g_ix_title_ok;
}

static void ix_log_marker(void) {
    hwlog_printf("update: %s%s\n", k_install_marker, UPD_INSTALL && ix_title() ? " (running as the installed title)" : "");
}

int update_install_offered(void) {
    if (!UPD_INSTALL || !g_seen || g_res != UPD_R_NEWER || !g_out.m.file.ok) return 0;
    if (ix_get(&g_ix_running) || (g_ix_started && ix_get(&g_ix_state) == UPI_DONE)) return 0;
    return ix_title();
}

static void ix_args(UpdTextArgs *a) {
    text_args(a, &g_fresh);
    u32 span = __atomic_load_n(&g_ix_span, __ATOMIC_RELAXED);
    a->total = span ? span : g_ix_started ? g_ix_file.size : g_out.m.file.size;
    a->done = __atomic_load_n(&g_ix_done, __ATOMIC_RELAXED);
    a->need = g_ix_need;
    a->err = g_ix_err;
}

int update_install_row(char *out, size_t cap) {
    if (!update_install_offered()) return 0;
    UpdTextArgs a;
    ix_args(&a);
    return upd_dl_text(UPD_DT_MENU_ROW, &a, out, cap) > 0;
}

int update_install_ask(char *title, char *p1, char *p2, char *p3, char *no, char *yes, size_t cap) {
    UpdTextArgs a;
    ix_args(&a);
    return upd_dl_text(UPD_DT_ASK_TITLE, &a, title, cap) >= 0 && upd_text(UPD_T_PAGE_P1, &a, p1, cap) >= 0 &&
           upd_dl_text(UPD_DT_PAGE_P2, &a, p2, cap) >= 0 && upd_dl_text(UPD_DT_ASK_WARN, &a, p3, cap) >= 0 &&
           upd_dl_text(UPD_DT_NOT_NOW, &a, no, cap) >= 0 && upd_dl_text(UPD_DT_UPDATE_NOW, &a, yes, cap) >= 0;
}

static void ix_fail_now(int st) {
    ix_set(&g_ix_state, st);
    g_ix_started = 1;
}

static void ix_log_try(int n) {
    if (n <= g_ix_try_logged) return;
    g_ix_try_logged = n;
    if (n > 1)
        hwlog_printf("update: install: the network ended the first try: a second one with plain sockets (soc closed "
                     "%08lX)\n",
                     (unsigned long)g_ix_soc_end);
}

/* one line for each request that has ended since the last look, and one when the second try has begun */
static void ix_log_requests(void) {
    const int tries = ix_get(&g_ix_tries), n = ix_get(&g_ix_reqs); /* in this order: a second try begins after the
                                                                    * first one's last record */
    if (n == g_ix_req_logged && tries <= g_ix_try_logged) return;
    for (; g_ix_req_logged < n; g_ix_req_logged++) {
        const IxReq *q = &g_ix_req[g_ix_req_logged];
        char sock[72], waits[40], oserr[24], a[4][12];
        ix_log_try(q->tries);
        if (q->asked)
            snprintf(sock, sizeof sock, "receive buffer %d, asked %d, now %d", q->was, q->asked, q->now);
        else snprintf(sock, sizeof sock, "plain socket");
        waits[0] = 0; /* how often net_perform looked, and how many of these waits the socket itself ended */
        if (q->brief) snprintf(waits, sizeof waits, " (%d waits, %d ended)", q->waits, q->woke);
        oserr[0] = 0;
        if (q->oserr) snprintf(oserr, sizeof oserr, ", errno %d", q->oserr);
        const u32 body = q->first >= 0 && q->ms > (u32)q->first ? q->ms - (u32)q->first : 0;
        hwlog_printf("update: install request %d to %s from %lu (%s): name %s, connected %s%s, handshake %s, first byte "
                     "%s, end %lu ms; http %d, %lu KB, %lu KB/s, curl %d%s\n",
                     g_ix_req_logged + 1, q->host, (unsigned long)q->from, sock, ms_text(q->name, a[0]),
                     ms_text(q->tcp, a[1]), waits, ms_text(q->tls, a[2]), ms_text(q->first, a[3]),
                     (unsigned long)q->ms, q->http, (unsigned long)(q->bytes >> 10),
                     (unsigned long)(body ? (u64)(q->bytes >> 10) * 1000 / body : 0), q->curl, oserr);
    }
    ix_log_try(tries);
    hwlog_flush();
}

/* What this console's network does with a changed socket, kept across starts. As the game ships no socket is changed
 * (update_rcvbuf 0), and nothing of this is ever written: it is for a default that asks for a larger receive buffer. A
 * socket whose buffer was changed may spoil soc until the game is closed, the plain second try with it: then only a
 * start that is plain from its first request can update. So once the rule allows plain sockets only (g_ix_plain),
 * update.txt gets the line "plain" with this app's version, and every later start of this version makes plain tries
 * only. Another version (an update that was installed) asks anew. Not with update_rcvbuf= in config.txt: a test must be
 * able to ask again, and what another value did says nothing of the default. A file that cannot be written or read
 * costs only this memory. */
static const UpdVersion k_ix_app = {{SA_VERSION_MAJOR, SA_VERSION_MINOR, SA_VERSION_PATCH}};
static int ix_remembered(void) {
    return !g_cfg.update_rcvbuf_given && g_st.has_plain && !upd_version_cmp(&g_st.plain, &k_ix_app);
}
static void ix_remember(void) {
    if (g_cfg.update_rcvbuf_given || !ix_get(&g_ix_plain) || ix_remembered()) return;
    g_st.has_plain = 1;
    g_st.plain = k_ix_app;
    g_dirty_plain = 1;
    hwlog_printf("update: install: plain sockets from now on, at later starts too\n");
    save_state();
}

void update_install_begin(void) {
    char h[65], v[12];
    if (!update_install_offered()) { /* no longer offered (a worker that has not ended): the page says it could not start */
        if (!ix_get(&g_ix_running)) {
            g_ix_err = IX_ERR_THREAD;
            ix_fail_now(UPI_F_MEMORY);
        }
        return;
    }
    ix_log_requests(); /* what a stopped worker still did after the page was left */
    ix_remember();
    if (ix_remembered()) ix_set(&g_ix_plain, 1);
    g_ix_file = g_out.m.file;
    g_ix_total = g_ix_file.size;
    g_ix_cancel = g_ix_exit = g_ix_hold_req = g_ix_hold_ack = 0;
    g_ix_begun = 0;
    g_ix_err = 0;
    g_ix_http = 0;
    g_ix_curl = 0;
    g_ix_take = -1;
    g_ix_host[0] = 0;
    g_ix_host_refused = 0;
    g_ix_need = 0;
    g_ix_cancel_t = 0;
    g_ix_logged = -1;
    memset(g_ixs_ms, 0, sizeof g_ixs_ms);
    memset(g_ixs_bytes, 0, sizeof g_ixs_bytes);
    g_ix_stages_logged = 0;
    g_ix_reqs = g_ix_req_logged = 0;
    g_ix_tries = g_ix_try_logged = 0;
    __atomic_store_n(&g_ix_done, 0, __ATOMIC_RELAXED);
    upd_dl_sha_hex(g_ix_file.sha, h);
    upd_version_str(&g_fresh, v);
    hwlog_printf("update: install %s asked: %lu bytes, sha256 %.16s..., %s%s\n", v, (unsigned long)g_ix_file.size, h,
                 g_ix_file.path, g_cfg.update_install_overwrite ? " (overwrite)" : "");
    if (ix_get(&g_ix_plain)) hwlog_printf("update: install: plain sockets (remembered)\n");
    if (strcmp(DATA_DIR "/update", UPD_DL_DIR)) { /* the path rule's folder is the app's own */
        g_ix_err = IX_ERR_PATH;
        ix_fail_now(UPI_F_SD);
        return;
    }
    /* the checks before: battery (3 of 5, or the charger), the SD card's free space. A battery that cannot be read
     * passes on purpose (ptm:u is in the access list, so this is not expected): a page "The battery is low" that is
     * not true would stop the step for good on that console. A free space that cannot be read passes too
     * (UPD_DL_SPACE_UNKNOWN): every write to the card is checked. */
    u8 lvl = 0, chg = 0;
    bool ad = false;
    int battery = 5, charging = 1;
    if (R_SUCCEEDED(ptmuInit())) {
        if (R_SUCCEEDED(PTMU_GetBatteryLevel(&lvl))) battery = lvl;
        if (R_SUCCEEDED(PTMU_GetBatteryChargeState(&chg)) && R_SUCCEEDED(PTMU_GetAdapterState(&ad)))
            charging = chg || ad;
        ptmuExit();
    }
    char part[UPD_DL_FILE_PATH_MAX], cia[UPD_DL_FILE_PATH_MAX];
    u64 have = 0;
    if (upd_dl_file_path(UPD_FLAVOUR, g_ix_file.sha, ".part", part, sizeof part) >= 0 &&
        upd_dl_file_path(UPD_FLAVOUR, g_ix_file.sha, ".cia", cia, sizeof cia) >= 0) {
        int64_t a = file_size(part), b = file_size(cia);
        have = (u64)(a > 0 ? a : 0) + (u64)(b > 0 ? b : 0);
        if (have > g_ix_file.size) have = g_ix_file.size;
    }
    u64 need = 0, fr = sd_free();
    UpdDlPre pre = upd_dl_precheck(battery, charging, fr, have, g_ix_file.size, &need);
    g_ix_need = need;
    char frs[24] = "unknown";
    if (fr != UPD_DL_SPACE_UNKNOWN) snprintf(frs, sizeof frs, "%llu", (unsigned long long)fr);
    hwlog_printf("update: install checks: battery %d of 5%s, SD free %s, need %llu (have %llu)\n", battery,
                 charging ? " charging" : "", frs, (unsigned long long)need, (unsigned long long)have);
    if (pre == UPD_PRE_BATTERY) {
        ix_fail_now(UPI_F_BATTERY);
        return;
    }
    if (pre == UPD_PRE_SPACE) {
        ix_fail_now(UPI_F_SPACE);
        return;
    }
    g_ix_t0 = svcGetSystemTick();
    ix_set(&g_ix_fed_ok, 0);
    g_ix_fed_logged = 0;
    ix_set(&g_ix_state, UPI_CONNECT);
    ix_set(&g_ix_running, 1);
    g_ix_started = 1;
    /* detached, as step 1's worker (that one has ended: update_install_offered) */
#if UPD_INSTALL
    if (!threadCreate(ix_fn, NULL, 64 * 1024, 0x3F, 2, true)) {
#else
    {
#endif
        ix_set(&g_ix_running, 0);
        g_ix_err = IX_ERR_THREAD;
        ix_fail_now(UPI_F_MEMORY);
    }
}

static void ix_hold(int on) {
    if (on && !g_ix_held) {
        g_ix_home_was = aptIsHomeAllowed();
        g_ix_sleep_was = aptIsSleepAllowed();
        aptSetHomeAllowed(false);
        aptSetSleepAllowed(false);
        g_ix_held = 1;
        hwlog_printf("update: install: HOME and sleep held\n");
    } else if (!on && g_ix_held) {
        aptSetHomeAllowed(g_ix_home_was);
        aptSetSleepAllowed(g_ix_sleep_was);
        g_ix_held = 0;
        hwlog_printf("update: install: HOME and sleep given back\n");
    }
}

/* Why it failed: once, at the first look at the state, or at the close when the game was closed (from the HOME Menu)
 * before the page looked again. */
static void ix_log_failed(int st) {
    const u32 ms = g_ix_t0 ? ms_since(g_ix_t0) : 0;
    g_ix_logged = st;
    hwlog_printf("update: install failed: %s (error %08lX, http %ld, curl %d, answer %s, %lu of %lu%s%s) at "
                 "%lu ms\n",
                 upd_inst_name((UpdInst)st), (unsigned long)g_ix_err, g_ix_http, g_ix_curl,
                 g_ix_take >= 0 ? upd_dl_take_name((UpdDlTake)g_ix_take) : "none",
                 (unsigned long)__atomic_load_n(&g_ix_done, __ATOMIC_RELAXED), (unsigned long)g_ix_file.size,
                 !g_ix_host[0] ? "" : g_ix_host_refused ? ", refused a redirect to " : ", last redirect to ",
                 g_ix_host, (unsigned long)ms);
}

int update_install_view(UpdInstView *view) {
    int st = ix_get(&g_ix_state);
    if (ix_get(&g_ix_hold_req)) {
        ix_hold(1);
        ix_set(&g_ix_hold_ack, 1);
    } else if (!ix_get(&g_ix_running) || st != UPI_INSTALL)
        ix_hold(0);
    if (ix_get(&g_ix_fed_ok) && !g_ix_fed_logged) { /* before the state it led to (done, or the installer's error) */
        g_ix_fed_logged = 1;
        hwlog_printf("update: install: the bytes fed to the installer match the signed SHA-256\n");
    }
    ix_log_requests(); /* before the state they led to */
    ix_remember();
    if (st != g_ix_logged) {
        g_ix_logged = st;
        u32 ms = g_ix_t0 ? ms_since(g_ix_t0) : 0;
        if (st == UPI_DOWNLOAD)
            hwlog_printf("update: install download from %lu of %lu (http %ld, %d redirects%s%s) at %lu ms\n",
                         (unsigned long)g_ix_resumed, (unsigned long)g_ix_file.size, g_ix_http, g_ix_hops,
                         g_ix_hops && g_ix_host[0] ? ", the last to " : "", g_ix_hops ? g_ix_host : "",
                         (unsigned long)ms);
        else if (st >= UPI_F_OFFLINE)
            ix_log_failed(st);
        else
            hwlog_printf("update: install %s at %lu ms\n", upd_inst_name((UpdInst)st), (unsigned long)ms);
        hwlog_flush();
    }
    if (g_ix_t0 && !g_ix_stages_logged && !ix_get(&g_ix_running)) { /* the worker has ended: where the time went */
        g_ix_stages_logged = 1;
        char line[400];
        int o = snprintf(line, sizeof line, "update: install stages:");
        for (int s = 0; s < IXS_COUNT && o > 0 && o < (int)sizeof line; s++) {
            if (!g_ixs_ms[s] && !g_ixs_bytes[s]) continue;
            u32 ms = g_ixs_ms[s];
            if (g_ixs_bytes[s])
                o += snprintf(line + o, sizeof line - (size_t)o, " %s %lu.%01lu s %llu KB %llu KB/s;", k_ixs_name[s],
                              (unsigned long)(ms / 1000), (unsigned long)(ms % 1000 / 100),
                              (unsigned long long)(g_ixs_bytes[s] >> 10),
                              (unsigned long long)(ms ? (g_ixs_bytes[s] >> 10) * 1000 / ms : 0));
            else
                o += snprintf(line + o, sizeof line - (size_t)o, " %s %lu.%01lu s;", k_ixs_name[s],
                              (unsigned long)(ms / 1000), (unsigned long)(ms % 1000 / 100));
        }
        hwlog_printf("%s tries %d\n", line, ix_get(&g_ix_tries));
        hwlog_flush();
    }
    UpdTextArgs a;
    ix_args(&a);
    /* B seen and the worker still busy 2 s later (a name lookup inside soc cannot be cut short): the page says stopped
     * and can be left; the worker ends by itself, and Update now comes back once it has */
    int shown_st = st;
    if (ix_get(&g_ix_begun)) { /* whatever ended the install (a read, the second hash, AM): the installer's page, the
                                * only one that does not say the installed game is as it was (ix_install) */
        if (st >= UPI_F_OFFLINE) shown_st = UPI_F_INSTALL;
    } else if (g_ix_cancel_t && ix_get(&g_ix_running) && st != UPI_INSTALL && ms_since(g_ix_cancel_t) >= 2000)
        shown_st = UPI_STOPPED;
    if (upd_inst_view((UpdInst)shown_st, &a, view) < 0) { /* a text that does not fit (the host test rules it out) */
        view->title[0] = view->body[0] = 0;
        view->row = ix_get(&g_ix_running) ? NULL : "OK"; /* never a way off the page while the worker may need it */
    }
    return st;
}

void update_install_stop(void) {
    int st = ix_get(&g_ix_state);
    if (!ix_get(&g_ix_running) || st == UPI_INSTALL) return; /* the install is not stopped by B */
    ix_set(&g_ix_cancel, 1);
    if (!g_ix_cancel_t) g_ix_cancel_t = svcGetSystemTick();
    hwlog_printf("update: install: B pressed during %s\n", upd_inst_name((UpdInst)st));
}

int update_install_ended(void) { return !ix_get(&g_ix_running); }

void update_install_progress(uint64_t *done, uint64_t *total) {
    u32 span = __atomic_load_n(&g_ix_span, __ATOMIC_RELAXED);
    *done = __atomic_load_n(&g_ix_done, __ATOMIC_RELAXED);
    *total = span ? span : g_ix_file.size;
}

void update_install_exit(void) {
    if (!g_ix_started) return;
    ix_set(&g_ix_exit, 1);
    /* Inside the installer the worker is waited for: it cancels the import at its next piece (well under a second),
     * and an AM_FinishCiaInstall already under way is never cut off if waiting can avoid it (a commit of today's
     * file takes seconds). IX_EXIT_WAIT_MS only bounds a worker stuck inside AM. */
    if (ix_get(&g_ix_running) && ix_get(&g_ix_state) == UPI_INSTALL) {
        for (u32 w = 0; w < IX_EXIT_WAIT_MS && ix_get(&g_ix_running); w += 10) svcSleepThread(10000000LL);
    }
    ix_hold(0);
    const int st = ix_get(&g_ix_state);
    ix_log_requests();
    ix_remember();
    if (st >= UPI_F_OFFLINE && st != g_ix_logged) ix_log_failed(st);
    hwlog_printf("update: install: the app closes during %s%s\n", upd_inst_name((UpdInst)st),
                 ix_get(&g_ix_running) ? " (the worker still runs)" : "");
}

/* ---- the process exit (top of this file) ----
 * hwsys.c __libctru_exit: the kernel frees the heaps after the worker's thread is gone. */

#endif /* SETTINGS_ON */

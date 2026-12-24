/* The update's second step, its pure core (update_dl.h). No 3DS call: tests/update_check.c compiles it with
 * -DUPD_NO_3DS. On the 3DS it is compiled only where SETTINGS_ON (hw.h): the play apps, never the hardware tests.
 *
 * Everything here judges bytes that came from whatever network the player uses (a path, a header, a redirect's
 * address) or from the SD card; every read is bounded by the length given, every write by the capacity given. */
#include <string.h>

#ifndef UPD_NO_3DS
#include "hw.h"
#endif
#include "update_core.h"
#include "update_dl.h"

#if defined(UPD_NO_3DS) || SETTINGS_ON

/* ---- SHA-256 (FIPS 180-4, section 6.2) ---- */

static const uint32_t k_k[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};

static uint32_t ror(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

static void sha_block(uint32_t h[8], const uint8_t *b)
{
    uint32_t w[64];
    for (int t = 0; t < 16; t++)
        w[t] = (uint32_t)b[4 * t] << 24 | (uint32_t)b[4 * t + 1] << 16 | (uint32_t)b[4 * t + 2] << 8 | b[4 * t + 3];
    for (int t = 16; t < 64; t++) {
        uint32_t s0 = ror(w[t - 15], 7) ^ ror(w[t - 15], 18) ^ (w[t - 15] >> 3);
        uint32_t s1 = ror(w[t - 2], 17) ^ ror(w[t - 2], 19) ^ (w[t - 2] >> 10);
        w[t] = w[t - 16] + s0 + w[t - 7] + s1;
    }
    uint32_t a = h[0], bb = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int t = 0; t < 64; t++) {
        uint32_t t1 = hh + (ror(e, 6) ^ ror(e, 11) ^ ror(e, 25)) + ((e & f) ^ (~e & g)) + k_k[t] + w[t];
        uint32_t t2 = (ror(a, 2) ^ ror(a, 13) ^ ror(a, 22)) + ((a & bb) ^ (a & c) ^ (bb & c));
        hh = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = bb;
        bb = a;
        a = t1 + t2;
    }
    h[0] += a;
    h[1] += bb;
    h[2] += c;
    h[3] += d;
    h[4] += e;
    h[5] += f;
    h[6] += g;
    h[7] += hh;
}

void upd_sha256_init(UpdSha256 *s)
{
    static const uint32_t h0[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                                   0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
    memcpy(s->h, h0, sizeof h0);
    s->len = 0;
    s->n = 0;
}

void upd_sha256_add(UpdSha256 *s, const void *p, size_t n)
{
    const uint8_t *b = p;
    s->len += n;
    if (s->n) {
        size_t k = 64 - s->n < n ? 64 - s->n : n;
        memcpy(s->buf + s->n, b, k);
        s->n += (uint32_t)k;
        b += k;
        n -= k;
        if (s->n < 64)
            return;
        sha_block(s->h, s->buf);
        s->n = 0;
    }
    for (; n >= 64; b += 64, n -= 64)
        sha_block(s->h, b);
    memcpy(s->buf, b, n);
    s->n = (uint32_t)n;
}

void upd_sha256_end(UpdSha256 *s, uint8_t out[32])
{
    uint64_t bits = s->len * 8;
    uint8_t pad[72] = {0x80};
    size_t k = (s->n < 56 ? 56 : 120) - s->n;
    for (int i = 0; i < 8; i++)
        pad[k + (size_t)i] = (uint8_t)(bits >> (56 - 8 * i));
    upd_sha256_add(s, pad, k + 8);
    for (int i = 0; i < 8; i++) {
        out[4 * i] = (uint8_t)(s->h[i] >> 24);
        out[4 * i + 1] = (uint8_t)(s->h[i] >> 16);
        out[4 * i + 2] = (uint8_t)(s->h[i] >> 8);
        out[4 * i + 3] = (uint8_t)s->h[i];
    }
}

/* ---- the manifest's file fields ---- */

static int name_char(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' ||
           c == '-';
}

int upd_dl_path_ok(const char *p, size_t n)
{
    if (!p || n < 7 || n > 127 || memcmp(p + n - 4, ".cia", 4) != 0)
        return 0;
    size_t slash = n;
    for (size_t i = 0; i < n; i++) {
        if (p[i] == '/') {
            if (slash != n)
                return 0; /* a second '/' */
            slash = i;
        } else if (!name_char(p[i]))
            return 0;
    }
    if (slash == n)
        return 0;
    size_t a = slash, b = n - slash - 1; /* the two parts' lengths */
    if (a < 1 || a > 63 || b < 1 || b > 63 || p[0] == '.' || p[slash + 1] == '.')
        return 0;
    return 1;
}

int upd_dl_size_parse(const char *t, size_t n, uint32_t *out)
{
    if (!t || n == 0 || n > 9 || t[0] == '0')
        return 0;
    uint32_t v = 0;
    for (size_t i = 0; i < n; i++) {
        if (t[i] < '0' || t[i] > '9')
            return 0;
        v = v * 10 + (uint32_t)(t[i] - '0'); /* 9 digits: below 2^30, no overflow */
    }
    if (v < 1 || v > UPD_DL_SIZE_MAX)
        return 0;
    *out = v;
    return 1;
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

int upd_dl_sha_parse(const char *t, size_t n, uint8_t out[32])
{
    uint8_t o[32];
    if (!t || n != 64)
        return 0;
    for (int i = 0; i < 32; i++) {
        int h = hexval(t[2 * i]), l = hexval(t[2 * i + 1]);
        if (h < 0 || l < 0)
            return 0;
        o[i] = (uint8_t)(h << 4 | l);
    }
    memcpy(out, o, 32);
    return 1;
}

void upd_dl_sha_hex(const uint8_t sha[32], char out[65])
{
    static const char hx[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) {
        out[2 * i] = hx[sha[i] >> 4];
        out[2 * i + 1] = hx[sha[i] & 15];
    }
    out[64] = 0;
}

/* ---- where it is fetched ---- */

int upd_dl_url(const char *prefix, const UpdFile *f, char *out, size_t cap)
{
    if (cap)
        out[0] = 0;
    if (!prefix || !f || !f->ok)
        return -1;
    size_t pl = strlen(prefix), fl = strnlen(f->path, sizeof f->path);
    if (fl >= sizeof f->path || !upd_dl_path_ok(f->path, fl) || pl == 0 || pl + fl >= cap)
        return -1;
    memcpy(out, prefix, pl);
    memcpy(out + pl, f->path, fl);
    out[pl + fl] = 0;
    return (int)(pl + fl);
}

static int url_char(char c) { return c > 0x20 && c < 0x7F; }

int upd_dl_redirect_ok(const char *url, const char *test_host)
{
    if (!url)
        return 0;
    size_t n = strnlen(url, UPD_DL_URL_MAX + 1);
    if (n == 0 || n > UPD_DL_URL_MAX)
        return 0;
    for (size_t i = 0; i < n; i++)
        if (!url_char(url[i]))
            return 0;
    if (test_host) {
        size_t hl = strlen(test_host);
        if (hl == 0 || n < 7 + hl + 3 || memcmp(url, "http://", 7) != 0 || memcmp(url + 7, test_host, hl) != 0 ||
            url[7 + hl] != ':')
            return 0;
        size_t i = 8 + hl, d = 0;
        while (i < n && url[i] >= '0' && url[i] <= '9' && d < 6) {
            i++;
            d++;
        }
        return d >= 1 && d <= 5 && i < n && url[i] == '/';
    }
    if (n < 9 || memcmp(url, "https://", 8) != 0)
        return 0;
    const char *h = url + 8;
    size_t hl = 0;
    while (8 + hl < n && h[hl] != '/') {
        char c = h[hl];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.'))
            return 0; /* no port, no user, no upper case, no other character in the host */
        hl++;
    }
    if (8 + hl >= n) /* no '/' after the host */
        return 0;
    static const char gh[] = "github.com", gu[] = ".githubusercontent.com";
    if (hl == sizeof gh - 1 && memcmp(h, gh, hl) == 0)
        return 1;
    size_t ul = sizeof gu - 1;
    if (hl > ul && memcmp(h + hl - ul, gu, ul) == 0 && h[0] != '.' && h[0] != '-') {
        for (size_t i = 0; i + 1 < hl; i++)
            if (h[i] == '.' && h[i + 1] == '.')
                return 0;
        return 1;
    }
    return 0;
}

/* ---- an HTTP answer ---- */

UpdDlTake upd_dl_take(const UpdDlAnswer *a)
{
    long s = a->http;
    if (s == 301 || s == 302 || s == 303 || s == 307 || s == 308)
        return UPD_TAKE_REDIRECT;
    if (s == 403 || s == 429 || (s >= 500 && s <= 599))
        return UPD_TAKE_BUSY;
    if (s == 416) /* only a Range can be unsatisfiable: to a request without one it is an answer that is not the file */
        return a->offset ? UPD_TAKE_RESTART : UPD_TAKE_BAD;
    if (s == 200) /* the whole file (also when a Range was asked and the server sent it all) */
        return a->has_length && a->length == a->size ? UPD_TAKE_WHOLE : UPD_TAKE_BAD_LENGTH;
    if (s == 206) {
        if (a->offset == 0 || a->offset >= a->size || !a->has_range || a->range_a != a->offset ||
            a->range_b != (uint64_t)a->size - 1 || a->range_t != a->size ||
            (a->has_length && a->length != a->size - a->offset))
            return UPD_TAKE_BAD_LENGTH;
        return UPD_TAKE_REST;
    }
    return UPD_TAKE_BAD;
}

const char *upd_dl_take_name(UpdDlTake t)
{
    static const char *const n[UPD_TAKE_COUNT] = {"whole", "rest", "redirect", "restart", "busy", "bad length", "bad"};
    return (unsigned)t < UPD_TAKE_COUNT ? n[t] : "?";
}

static int num(const char *v, size_t n, size_t *i, uint64_t *out)
{
    size_t d = 0;
    uint64_t x = 0;
    while (*i < n && v[*i] >= '0' && v[*i] <= '9') {
        if (++d > 15)
            return 0;
        x = x * 10 + (uint64_t)(v[*i] - '0');
        (*i)++;
    }
    *out = x;
    return d > 0;
}

int upd_dl_content_range(const char *v, size_t n, uint64_t *a, uint64_t *b, uint64_t *t)
{
    size_t i = 0;
    while (i < n && v[i] == ' ')
        i++;
    if (n - i < 6 || memcmp(v + i, "bytes ", 6) != 0)
        return 0;
    i += 6;
    uint64_t x, y, z;
    if (!num(v, n, &i, &x) || i >= n || v[i++] != '-' || !num(v, n, &i, &y) || i >= n || v[i++] != '/' ||
        !num(v, n, &i, &z))
        return 0;
    while (i < n && (v[i] == ' ' || v[i] == '\r' || v[i] == '\n'))
        i++;
    if (i != n || y < x || y >= z)
        return 0;
    *a = x;
    *b = y;
    *t = z;
    return 1;
}

/* ---- a part, the bytes, the paths ---- */

uint64_t upd_dl_resume(int64_t part, uint32_t size, int *drop)
{
    *drop = 0;
    if (part <= 0)
        return 0;
    if ((uint64_t)part > size) {
        *drop = 1;
        return 0;
    }
    return (uint64_t)part;
}

int upd_dl_match(uint64_t got_size, const uint8_t got[32], const UpdFile *f)
{
    if (!f || !f->ok || got_size != f->size)
        return 0;
    uint8_t d = 0;
    for (int i = 0; i < 32; i++)
        d |= (uint8_t)(got[i] ^ f->sha[i]);
    return d == 0;
}

/* the length of this flavour's name before the hex digits ("sarecomp3ds-": 12), 0 for no flavour */
static size_t own_prefix(int flavour)
{
    if (flavour < 0 || flavour >= UPD_FL_COUNT)
        return 0;
    return strlen(upd_flavour_name(flavour)) + 1;
}

/* name[0..n) is the flavour's name, '-', 64 lower-case hex digits; *ext: what follows */
static int own_stem(int flavour, const char *name, size_t n, const char **ext)
{
    size_t pl = own_prefix(flavour);
    const char *fn = upd_flavour_name(flavour);
    if (!pl || n < pl + 64 || memcmp(name, fn, pl - 1) != 0 || name[pl - 1] != '-')
        return 0;
    for (size_t i = pl; i < pl + 64; i++)
        if (!((name[i] >= '0' && name[i] <= '9') || (name[i] >= 'a' && name[i] <= 'f')))
            return 0;
    *ext = name + pl + 64;
    return 1;
}

int upd_dl_own_name(int flavour, const char *name)
{
    if (!name)
        return 0;
    size_t n = strnlen(name, UPD_DL_NAME_MAX);
    const char *ext;
    if (n >= UPD_DL_NAME_MAX || !own_stem(flavour, name, n, &ext))
        return 0;
    size_t el = n - (size_t)(ext - name);
    return (el == 5 && memcmp(ext, ".part", 5) == 0) || (el == 4 && memcmp(ext, ".cia", 4) == 0);
}

int upd_dl_sweep(int flavour, const char *name, const uint8_t sha[32])
{
    if (!upd_dl_own_name(flavour, name) || !sha)
        return 0;
    char hx[65];
    upd_dl_sha_hex(sha, hx);
    return memcmp(name + own_prefix(flavour), hx, 64) != 0;
}

int upd_dl_write_path_ok(int flavour, const char *path)
{
    static const char dir[] = UPD_DL_DIR;
    size_t dl = sizeof dir - 1;
    if (!path || !own_prefix(flavour))
        return 0;
    size_t n = strnlen(path, UPD_DL_FILE_PATH_MAX);
    if (n >= UPD_DL_FILE_PATH_MAX || n < dl || memcmp(path, dir, dl) != 0)
        return 0;
    if (n == dl)
        return 1;
    return path[dl] == '/' && upd_dl_own_name(flavour, path + dl + 1) &&
           strnlen(path + dl + 1, UPD_DL_NAME_MAX) == n - dl - 1;
}

int upd_dl_file_path(int flavour, const uint8_t sha[32], const char *ext, char *out, size_t cap)
{
    if (cap)
        out[0] = 0;
    size_t pl = own_prefix(flavour);
    if (!pl || !ext || (strcmp(ext, ".part") != 0 && strcmp(ext, ".cia") != 0))
        return -1;
    char hx[65];
    upd_dl_sha_hex(sha, hx);
    const char *fn = upd_flavour_name(flavour);
    size_t d = sizeof UPD_DL_DIR, el = strlen(ext); /* d: the folder and its '/' */
    size_t n = d + pl + 64 + el;
    if (n >= cap)
        return -1;
    memcpy(out, UPD_DL_DIR "/", d);
    memcpy(out + d, fn, pl - 1);
    out[d + pl - 1] = '-';
    memcpy(out + d + pl, hx, 64);
    memcpy(out + d + pl + 64, ext, el + 1);
    return (int)n;
}

UpdDlPre upd_dl_precheck(int battery, int charging, uint64_t free_bytes, uint64_t part, uint32_t size,
                         uint64_t *need)
{
    *need = 2 * (uint64_t)size + UPD_DL_SPACE_EXTRA;
    if (!charging && battery < 3)
        return UPD_PRE_BATTERY;
    if (part > size)
        part = 0; /* a part longer than the file is deleted first: it does not count */
    if (free_bytes != UPD_DL_SPACE_UNKNOWN && free_bytes + part < *need)
        return UPD_PRE_SPACE;
    return UPD_PRE_OK;
}

/* ---- the tries ---- */

UpdDlTry upd_dl_next_try(UpdDlTry last, const UpdDlEnd *e, int rcvbuf, int *plain)
{
    if (last == UPD_TRY_NONE)
        return rcvbuf > 0 && !*plain ? UPD_TRY_BUFFER : UPD_TRY_PLAIN;
    if (last != UPD_TRY_BUFFER)
        return UPD_TRY_NONE; /* a plain try is the last one: never more than two */
    /* A name that is not found before this try made a socket is not the buffer's doing, and a second lookup would ask
     * the same. After one it may be: the file's host is looked up inside the same opening of soc, and curl has one code
     * for whatever goes wrong there. */
    int net = e->state == UPI_F_NET && (!e->no_name || e->changed);
    if (net || (e->stop && e->quiet_ms >= UPD_DL_QUIET_MS))
        *plain = 1;
    return net && !e->stop ? UPD_TRY_PLAIN : UPD_TRY_NONE;
}

long upd_dl_connect_ms(UpdDlTry t)
{
    return t == UPD_TRY_BUFFER ? UPD_DL_CONNECT_BUFFER_MS : UPD_DL_CONNECT_PLAIN_MS;
}

/* ---- the texts ---- */

static const char *const k_dtext[UPD_DT_COUNT] = {
    [UPD_DT_PAGE_P2] = "\"Update now\" downloads the new version from GitHub (%m MB, may take between 5-10 minutes), "
                       "checks it and installs over this version. Your save and settings stay as they are. The game "
                       "closes after the update is done. Start it again from the HOME Menu.",
    [UPD_DT_NOT_NOW] = "Not now",
    [UPD_DT_UPDATE_NOW] = "Update now",
    [UPD_DT_MENU_ROW] = "Update to %v",
    [UPD_DT_ASK_TITLE] = "Update to %v",
    [UPD_DT_ASK_WARN] = "Save first: the game closes at the end, and play since your last save is lost.",
    [UPD_DT_MENU_LINE] = "%g %v is out (you have %i). The row below, Update to %v, installs it.",
};

const char *upd_dl_text_template(UpdDlText t)
{
    return (unsigned)t < UPD_DT_COUNT ? k_dtext[t] : NULL;
}

int upd_dl_text(UpdDlText t, const UpdTextArgs *a, char *out, size_t cap)
{
    return upd_fill(upd_dl_text_template(t), a, out, cap);
}

const char *upd_inst_name(UpdInst s)
{
    static const char *const n[UPI_COUNT] = {
        "connect", "download", "verify",   "install", "done", "stopped", "offline",  "battery", "space",
        "network", "busy",     "answer",   "bad file", "sd card", "title", "installer", "memory"};
    return (unsigned)s < UPI_COUNT ? n[s] : "?";
}

/* each state: title, body, row (NULL while the step works), bar, b_stops, hold, closes */
typedef struct InstPage {
    const char *title, *body, *row;
    int bar, b_stops, hold, closes;
} InstPage;
#define KEPT "This version still works as before."
static const InstPage k_pages[UPI_COUNT] = {
    [UPI_CONNECT] = {"Updating to %v", "Connecting to GitHub...", NULL, 0, 1, 0, 0},
    [UPI_DOWNLOAD] = {"Updating to %v",
                      "Downloading: %d of %m MB. B stops; what came so far stays on the SD card, and a later Update "
                      "now to the same version goes on from there.",
                      NULL, 1, 1, 0, 0},
    [UPI_VERIFY] = {"Updating to %v", "Checking the file: %d of %m MB.", NULL, 1, 1, 0, 0},
    [UPI_INSTALL] = {"Updating to %v",
                     "Installing: %d of %m MB. Do not turn the console off. Until it is done, HOME does nothing and "
                     "closing the lid does not put the console to sleep.",
                     NULL, 1, 0, 1, 0},
    [UPI_DONE] = {"Update installed",
                  "%g %v is installed. Press A to close the game, then start it again from the HOME Menu.",
                  "Close the game", 0, 0, 0, 1},
    [UPI_STOPPED] = {"Update stopped",
                     "What came so far stays on the SD card: a later Update now to the same version goes on from "
                     "there. " KEPT,
                     "OK", 0, 0, 0, 0},
    [UPI_F_OFFLINE] = {"Update stopped",
                       "The console is not online. Connect to the internet (System Settings) and choose Update now "
                       "again. " KEPT,
                       "OK", 0, 0, 0, 0},
    [UPI_F_BATTERY] = {"Update stopped",
                       "The battery is low. Plug in the charger and choose Update now again. " KEPT, "OK", 0, 0, 0, 0},
    [UPI_F_SPACE] = {"Update stopped",
                     "The SD card needs %n MB free for the update (the download and the install). Make room and choose "
                     "Update now again. " KEPT,
                     "OK", 0, 0, 0, 0},
    [UPI_F_NET] = {"Update stopped",
                   "The download stopped: no internet, or GitHub did not answer in time. What came so far stays on the "
                   "SD card: choose Update now again to go on. If it stops again, start the game again, then choose "
                   "Update to %v in the Menu (hold SELECT). " KEPT,
                   "OK", 0, 0, 0, 0},
    [UPI_F_BUSY] = {"Update stopped",
                    "GitHub was busy. Try again later: what came so far stays on the SD card. " KEPT, "OK", 0, 0, 0, 0},
    [UPI_F_ANSWER] = {"Update stopped",
                      "GitHub did not send the expected file (a Wi-Fi sign-in page?). Try again later. " KEPT, "OK", 0,
                      0, 0, 0},
    [UPI_F_BADFILE] = {"Update stopped",
                       "The downloaded file is not the one this update names, so it was deleted and nothing was "
                       "installed. Choose Update now to download it again. " KEPT,
                       "OK", 0, 0, 0, 0},
    [UPI_F_SD] = {"Update stopped",
                  "The SD card could not be read or written (full, locked or damaged?). Nothing was installed. " KEPT,
                  "OK", 0, 0, 0, 0},
    [UPI_F_TITLE] = {"Update stopped",
                     "The downloaded file is for another title. It was deleted and nothing was installed. " KEPT, "OK",
                     0, 0, 0, 0},
    [UPI_F_INSTALL] = {"Update stopped",
                       "The system's installer stopped (error %x). Your save and settings stay as they are. Choose "
                       "Update now to try again. If the game no longer starts, install it again with the file from its "
                       "page on GitHub (EthanB100/SARecomp3DS, Releases).",
                       "OK", 0, 0, 0, 0},
    [UPI_F_MEMORY] = {"Update stopped",
                      "The update could not start (error %x). Start the game again, then choose Update to %v in the "
                      "Menu (hold SELECT). " KEPT,
                      "OK", 0, 0, 0, 0},
};
#undef KEPT

int upd_inst_view(UpdInst s, const UpdTextArgs *a, UpdInstView *v)
{
    memset(v, 0, sizeof *v);
    if ((unsigned)s >= UPI_COUNT)
        return -1;
    const InstPage *p = &k_pages[s];
    if (upd_fill(p->title, a, v->title, sizeof v->title) < 0 || upd_fill(p->body, a, v->body, sizeof v->body) < 0) {
        v->title[0] = v->body[0] = 0;
        return -1;
    }
    v->row = p->row;
    v->bar = p->bar;
    v->b_stops = p->b_stops;
    v->hold = p->hold;
    v->closes = p->closes;
    return 0;
}

#endif /* UPD_NO_3DS || SETTINGS_ON */

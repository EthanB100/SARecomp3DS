/* The update check's pure core (update_core.h): the manifest's layout and grammar, base64, versions, the decisions,
 * update.txt's text and every text a player reads. No 3DS call: tests/update_check.c and the PC tool update_verify
 * compile it with -DUPD_NO_3DS. On the 3DS it is compiled only where SETTINGS_ON (hw.h): the play app, not the
 * hardware test or the benchmark builds.
 *
 * The manifest comes from whatever network the player uses, so every read here is bounded by the length given and
 * every write by the capacity given; nothing is copied into a fixed buffer without its length checked first. */
#include <string.h>

#ifndef UPD_NO_3DS
#include "hw.h"
#endif
#include "update_core.h"
#include "update_dl.h"
#include "version.h"

#if defined(UPD_NO_3DS) || SETTINGS_ON

static const char *const k_flavour[UPD_FL_COUNT] = {"sarecomp3ds", "sarecomp3ds-3d"};
static const char *const k_game[UPD_FL_COUNT] = {"Sonic Adventure", "Sonic Adventure 3D"};
static const char *const k_tag_suffix[UPD_FL_COUNT] = {"", "-3d"};
static const char *const k_channel[UPD_CH_COUNT] = {"release", "test", "keycheck"};
#define UPD_MAGIC "sarecomp3ds-update 1 "

const char *upd_flavour_name(int flavour)
{
    return (flavour >= 0 && flavour < UPD_FL_COUNT) ? k_flavour[flavour] : "";
}

const char *upd_channel_word(int channel)
{
    return (channel >= 0 && channel < UPD_CH_COUNT) ? k_channel[channel] : "";
}

const char *upd_read_err_name(UpdReadErr e)
{
    static const char *const n[UPD_READ_COUNT] = {
        "ok", "empty", "too long", "bad byte", "bad layout", "unknown key", "bad signature", "wrong channel",
        "bad content"};
    return ((unsigned)e < UPD_READ_COUNT) ? n[e] : "?";
}

const char *upd_result_name(UpdResult r)
{
    static const char *const n[UPD_R_COUNT] = {
        "running", "up to date", "newer", "offline", "no answer", "busy", "unreadable", "stale", "error", "off",
        "compiled out"};
    return ((unsigned)r < UPD_R_COUNT) ? n[r] : "?";
}

/* ---- the check's two tries ---- */

int upd_check_again(int tries, UpdResult r, int answers, uint32_t ms)
{
    return tries == 1 && r == UPD_R_NO_ANSWER && !answers && ms <= UPD_DEADLINE_MS - UPD_AGAIN_MS - UPD_AGAIN_LEFT_MS;
}

void upd_check_limits(int n, uint32_t left, long *connect_ms, long *whole_ms)
{
    const uint32_t c = n > 1 ? 10000u : 5000u, w = n > 1 ? 15000u : 10000u;
    *connect_ms = (long)(c < left ? c : left);
    *whole_ms = (long)(w < left ? w : left);
}

/* ---- versions ---- */

static int is_digit(char c)
{
    return c >= '0' && c <= '9';
}

int upd_version_parse(const char *s, size_t n, UpdVersion *out)
{
    UpdVersion v; /* *out is written only for a whole version: a refused text leaves it as it was */
    size_t i = 0;
    for (int part = 0; part < 3; part++) {
        size_t start = i;
        unsigned val = 0;
        while (i < n && is_digit(s[i]) && i - start < 3) {
            val = val * 10 + (unsigned)(s[i] - '0');
            i++;
        }
        size_t len = i - start;
        if (len == 0)
            return 0;
        if (len > 1 && s[start] == '0')
            return 0; /* a leading zero */
        if (i < n && is_digit(s[i]))
            return 0; /* a fourth digit */
        v.p[part] = (uint16_t)val;
        if (part < 2) {
            if (i >= n || s[i] != '.')
                return 0;
            i++;
        }
    }
    if (i != n)
        return 0;
    *out = v;
    return 1;
}

int upd_version_cmp(const UpdVersion *a, const UpdVersion *b)
{
    for (int k = 0; k < 3; k++)
        if (a->p[k] != b->p[k])
            return a->p[k] < b->p[k] ? -1 : 1;
    return 0;
}

static size_t put_uint(char *out, unsigned long long v)
{
    char tmp[24];
    size_t n = 0;
    do {
        tmp[n++] = (char)('0' + v % 10);
        v /= 10;
    } while (v && n < sizeof tmp);
    for (size_t k = 0; k < n; k++)
        out[k] = tmp[n - 1 - k];
    return n;
}

void upd_version_str(const UpdVersion *v, char out[12])
{
    size_t n = 0;
    for (int k = 0; k < 3; k++) {
        n += put_uint(out + n, v->p[k] > 999 ? 999 : v->p[k]);
        if (k < 2)
            out[n++] = '.';
    }
    out[n] = 0;
}

/* ---- keys and base64 ---- */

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

int upd_key_weak(const uint8_t key[32])
{
    /* all zero ("not set" in update_source.h) and 01 00..00 (the neutral point): Ed25519 keys of small order, under
     * which one fixed signature verifies for every message (Monocypher accepts them by design) */
    uint8_t rest = 0;
    for (int k = 1; k < 32; k++)
        rest |= key[k];
    return rest == 0 && key[0] <= 1;
}

int upd_key_from_hex(const char *hex, uint8_t out[32], uint8_t *set)
{
    if (!hex)
        return 0;
    for (int k = 0; k < 32; k++) {
        int hi = hexval(hex[2 * k]);
        if (hi < 0)
            return 0;
        int lo = hexval(hex[2 * k + 1]);
        if (lo < 0)
            return 0;
        out[k] = (uint8_t)(hi << 4 | lo);
    }
    if (hex[64] != 0)
        return 0;
    *set = !upd_key_weak(out);
    return 1;
}

int upd_keys_from_hex(const char *k1, const char *k2, UpdKeys *keys)
{
    memset(keys, 0, sizeof *keys);
    if (!upd_key_from_hex(k1, keys->key[0], &keys->set[0]) || !upd_key_from_hex(k2, keys->key[1], &keys->set[1])) {
        memset(keys, 0, sizeof *keys);
        return 0;
    }
    return 1;
}

static int b64val(char c)
{
    if (c >= 'A' && c <= 'Z')
        return c - 'A';
    if (c >= 'a' && c <= 'z')
        return c - 'a' + 26;
    if (c >= '0' && c <= '9')
        return c - '0' + 52;
    if (c == '+')
        return 62;
    if (c == '/')
        return 63;
    return -1;
}

int upd_b64_sig(const char *s, size_t n, uint8_t out[64])
{
    /* 64 bytes = 21 groups of three (84 characters) and one byte left (two characters and "==") */
    if (n != 88 || s[86] != '=' || s[87] != '=')
        return 0;
    size_t o = 0;
    for (size_t i = 0; i < 84; i += 4) {
        int a = b64val(s[i]), b = b64val(s[i + 1]), c = b64val(s[i + 2]), d = b64val(s[i + 3]);
        if ((a | b | c | d) < 0)
            return 0;
        uint32_t w = (uint32_t)a << 18 | (uint32_t)b << 12 | (uint32_t)c << 6 | (uint32_t)d;
        out[o++] = (uint8_t)(w >> 16);
        out[o++] = (uint8_t)(w >> 8);
        out[o++] = (uint8_t)w;
    }
    int a = b64val(s[84]), b = b64val(s[85]);
    if ((a | b) < 0 || (b & 15) != 0)
        return 0;
    out[o] = (uint8_t)(a << 2 | b >> 4);
    return 1;
}

/* ---- the manifest ---- */

/* the line starting at buf[pos] (pos < len): its length without the "\n"; *next the position after the "\n", or
 * len when the line has none */
static size_t line_at(const char *buf, size_t len, size_t pos, size_t *next)
{
    size_t e = pos;
    while (e < len && buf[e] != '\n')
        e++;
    *next = e < len ? e + 1 : len;
    return e - pos;
}

static int line_is(const char *s, size_t n, const char *lit)
{
    size_t l = strlen(lit);
    return n == l && memcmp(s, lit, l) == 0;
}

UpdReadErr upd_split(const char *buf, size_t len, size_t *signed_len, int *key, uint8_t sig[64])
{
    if (len == 0)
        return UPD_READ_EMPTY;
    if (len > UPD_BODY_MAX)
        return UPD_READ_SIZE;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)buf[i];
        if (c != '\n' && (c < 0x20 || c > 0x7E))
            return UPD_READ_BYTES;
    }
    /* the first line that is exactly "end", ended by "\n" */
    size_t pos = 0, next = 0, end_next = 0;
    int found = 0;
    while (pos < len) {
        size_t n = line_at(buf, len, pos, &next);
        if (line_is(buf + pos, n, "end") && pos + n < len) {
            found = 1;
            end_next = next;
            break;
        }
        pos = next;
    }
    if (!found)
        return UPD_READ_LAYOUT;
    /* then exactly "sig kN <88>" and at most one "\n" */
    size_t n = line_at(buf, len, end_next, &next);
    if (next != len)
        return UPD_READ_LAYOUT; /* a line after the sig line, or no sig line */
    const char *s = buf + end_next;
    if (n != 4 + 2 + 1 + 88 || memcmp(s, "sig k", 5) != 0 || s[6] != ' ')
        return UPD_READ_LAYOUT;
    if (s[5] != '1' && s[5] != '2')
        return UPD_READ_KEY;
    if (!upd_b64_sig(s + 7, 88, sig))
        return UPD_READ_LAYOUT;
    *key = s[5] - '0';
    *signed_len = end_next;
    return UPD_READ_OK;
}

/* the tokens of a line, split at single spaces; 0 when a token is empty (a leading, trailing or double space) */
#define MAX_TOK 8
static int tokens(const char *s, size_t n, const char **tok, size_t *tl, int *count)
{
    int c = 0;
    size_t i = 0;
    if (n == 0)
        return 0;
    while (1) {
        size_t st = i;
        while (i < n && s[i] != ' ')
            i++;
        if (i == st)
            return 0;
        if (c < MAX_TOK) {
            tok[c] = s + st;
            tl[c] = i - st;
        }
        c++;
        if (i == n)
            break;
        i++; /* the space */
        if (i == n)
            return 0; /* a trailing space */
    }
    *count = c;
    return 1;
}

static int tok_is(const char *t, size_t n, const char *lit)
{
    return line_is(t, n, lit);
}

/* "1".."2147483647", no leading zero */
static int parse_seq(const char *t, size_t n, int32_t *out)
{
    if (n == 0 || n > 10 || t[0] == '0')
        return 0;
    uint64_t v = 0;
    for (size_t i = 0; i < n; i++) {
        if (!is_digit(t[i]))
            return 0;
        v = v * 10 + (uint64_t)(t[i] - '0');
    }
    if (v < 1 || v > 0x7FFFFFFFu) /* the lower bound repeats the leading-zero rule above */
        return 0;
    *out = (int32_t)v;
    return 1;
}

/* A "point" or "note" line's rest (after "point " or "note "): "<name> <text>". Kept in list[*count] (max texts of up to
 * longest bytes, each with its NUL) when name is the app's own, the text is 1 to longest bytes of 0x20-0x7E with no
 * space at either end, and fewer than max are kept already. Any other such line is ignored, never refused: it is shown
 * text, and a notice must never stop being read because of one (docs/design/update-notes.md). */
static void take_text(const char *s, size_t n, const char *name, char *list, size_t longest, int max, int *count)
{
    size_t k = strlen(name);
    if (n < k + 2 || memcmp(s, name, k) != 0 || s[k] != ' ')
        return; /* another name (also one that only starts with this one), or no text */
    const char *t = s + k + 1;
    size_t tl = n - k - 1;
    if (tl > longest || t[0] == ' ' || t[tl - 1] == ' ' || *count >= max)
        return;
    for (size_t i = 0; i < tl; i++)
        if ((unsigned char)t[i] < 0x20 || (unsigned char)t[i] > 0x7E)
            return;
    char *to = list + (size_t)*count * (longest + 1);
    memcpy(to, t, tl);
    to[tl] = 0;
    ++*count;
}

UpdReadErr upd_parse_body(const char *buf, size_t len, int channel, const char *name, UpdManifest *out)
{
    size_t pos = 0, next;
    memset(out, 0, sizeof *out);
    if (channel < 0 || channel >= UPD_CH_COUNT || len == 0)
        return UPD_READ_CHANNEL;
    /* line 1 */
    size_t n = line_at(buf, len, 0, &next);
    size_t ml = strlen(UPD_MAGIC), cl = strlen(k_channel[channel]);
    if (n != ml + cl || memcmp(buf, UPD_MAGIC, ml) != 0 || memcmp(buf + ml, k_channel[channel], cl) != 0)
        return UPD_READ_CHANNEL;
    pos = next;
    /* the game lines' names, for "no name twice": positions into buf */
    const char *gname[UPD_BODY_MAX / 8];
    size_t glen[UPD_BODY_MAX / 8];
    int games = 0, seqs = 0, ended = 0;
    while (pos < len) {
        n = line_at(buf, len, pos, &next);
        const char *s = buf + pos;
        if (n == 3 && memcmp(s, "end", 3) == 0 && pos + n < len) {
            ended = 1;
            pos = next;
            break;
        }
        /* these texts have spaces: read whole, not as tokens */
        if (n > 6 && memcmp(s, "point ", 6) == 0) {
            take_text(s + 6, n - 6, name, out->point[0], UPD_POINT_MAX, UPD_POINTS_MAX, &out->npoints);
            pos = next;
            continue;
        }
        if (n > 5 && memcmp(s, "note ", 5) == 0) {
            take_text(s + 5, n - 5, name, out->note[0], UPD_NOTE_MAX, UPD_NOTES_MAX, &out->nnotes);
            pos = next;
            continue;
        }
        const char *tok[MAX_TOK];
        size_t tl[MAX_TOK];
        int tc = 0;
        int ok = tokens(s, n, tok, tl, &tc);
        if (ok && tok_is(tok[0], tl[0], "seq")) {
            if (tc < 2 || !parse_seq(tok[1], tl[1], &out->seq))
                return UPD_READ_BODY;
            if (++seqs > 1)
                return UPD_READ_BODY;
        } else if (ok && tok_is(tok[0], tl[0], "game")) {
            if (tc < 3)
                return UPD_READ_BODY;
            for (int g = 0; g < games; g++)
                if (glen[g] == tl[1] && memcmp(gname[g], tok[1], tl[1]) == 0)
                    return UPD_READ_BODY;
            if (games >= (int)(sizeof gname / sizeof gname[0]))
                return UPD_READ_BODY; /* never met: a game line takes at least 10 bytes, so at most about 405 fit in
                                         UPD_BODY_MAX; kept as the table's own bound */
            gname[games] = tok[1];
            glen[games] = tl[1];
            games++;
            if (tok_is(tok[1], tl[1], name)) {
                if (!upd_version_parse(tok[2], tl[2], &out->version))
                    return UPD_READ_BODY;
                out->has_game = 1;
                /* its file (update_dl.h): size, sha256, path; anything else there leaves file.ok 0 (the check is
                 * not refused: only the download is not offered) */
                UpdFile *f = &out->file;
                if (tc >= 6 && upd_dl_size_parse(tok[3], tl[3], &f->size) && upd_dl_sha_parse(tok[4], tl[4], f->sha) &&
                    upd_dl_path_ok(tok[5], tl[5])) {
                    memcpy(f->path, tok[5], tl[5]);
                    f->path[tl[5]] = 0;
                    f->ok = 1;
                } else
                    memset(f, 0, sizeof *f);
            }
        } else if (n >= 4 && (memcmp(s, "seq ", 4) == 0 || (n >= 5 && memcmp(s, "game ", 5) == 0))) {
            return UPD_READ_BODY; /* a seq or game line with an empty token */
        } else if (line_is(s, n, "seq") || line_is(s, n, "game")) {
            return UPD_READ_BODY; /* never met: tokens() takes a bare "seq" or "game" as one token, and the branches
                                     above refuse it for too few tokens; kept so that the grammar reads whole here */
        }
        /* any other line: a kind this copy does not know, ignored */
        pos = next;
    }
    if (!ended || pos != len || seqs != 1)
        return UPD_READ_BODY;
    return UPD_READ_OK;
}

UpdReadErr upd_read(const char *buf, size_t len, const UpdKeys *keys, int channel, const char *name,
                    UpdManifest *out)
{
    size_t signed_len = 0;
    int key = 0;
    uint8_t sig[64];
    memset(out, 0, sizeof *out);
    UpdReadErr e = upd_split(buf, len, &signed_len, &key, sig);
    if (e != UPD_READ_OK)
        return e;
    if (!keys || !keys->set[key - 1])
        return UPD_READ_KEY;
    if (!upd_sig_check(keys->key[key - 1], sig, (const uint8_t *)buf, signed_len))
        return UPD_READ_SIG;
    e = upd_parse_body(buf, signed_len, channel, name, out);
    if (e != UPD_READ_OK) {
        memset(out, 0, sizeof *out);
        return e;
    }
    out->key = key;
    return UPD_READ_OK;
}

UpdResult upd_judge(const UpdManifest *m, const UpdVersion *installed, int has_kept_seq, int32_t kept_seq)
{
    if (has_kept_seq && m->seq < kept_seq)
        return UPD_R_STALE;
    if (m->has_game && upd_version_cmp(&m->version, installed) > 0)
        return UPD_R_NEWER;
    return UPD_R_CURRENT;
}

/* ---- the decisions ---- */

int upd_known_newer(const UpdDecideIn *in, UpdVersion *v)
{
    UpdVersion cand;
    if (in->fresh == UPD_R_NEWER) {
        cand = in->fresh_version;
    } else if (in->fresh == UPD_R_CURRENT) {
        return 0; /* this start's answer replaces the kept one */
    } else {
        const UpdFlavourState *st = in->st;
        if (!st || !st->has_known)
            return 0;
        if (in->now < st->known_time || in->now - st->known_time > UPD_KEEP_SECONDS)
            return 0;
        cand = st->known;
    }
    if (upd_version_cmp(&cand, &in->installed) <= 0)
        return 0;
    *v = cand;
    return 1;
}

int upd_page_decision(const UpdDecideIn *in, UpdVersion *v)
{
    UpdVersion cand;
    if (in->question_shown || in->notice3d_shown)
        return 0;
    if (!upd_known_newer(in, &cand))
        return 0;
    if (in->st && in->st->has_announced && upd_version_cmp(&cand, &in->st->announced) <= 0)
        return 0;
    *v = cand;
    return 1;
}

UpdPlace upd_place(UpdPlace before, uint32_t mode, int demo)
{
    if (before == UPD_AT_PLAY)
        return UPD_AT_PLAY;
    switch (mode) {
    case 0x0: /* no mode yet */
    case 0x1: /* the SEGA logo and the black before it; after a demo again */
        return UPD_AT_START;
    case 0x8:
        return UPD_AT_MOVIE;
    case 0xA:
    case 0xB:
        return UPD_AT_TITLE;
    case 0x4:
    case 0x5:
        return demo ? UPD_AT_MOVIE : UPD_AT_PLAY;
    default: /* the start of a story, and every mode this list does not know */
        return UPD_AT_PLAY;
    }
}

/* ---- update.txt ---- */

/* decimal 0..2^64-1, no sign; 1 = ok */
static int parse_u64(const char *t, size_t n, uint64_t *out)
{
    uint64_t v = 0;
    if (n == 0 || n > 20)
        return 0;
    for (size_t i = 0; i < n; i++) {
        if (!is_digit(t[i]))
            return 0;
        unsigned d = (unsigned)(t[i] - '0');
        if (v > (UINT64_MAX - d) / 10)
            return 0;
        v = v * 10 + d;
    }
    *out = v;
    return 1;
}

void upd_state_parse(const char *old, size_t n, int flavour, UpdFlavourState *st)
{
    memset(st, 0, sizeof *st);
    if (!old || flavour < 0 || flavour >= UPD_FL_COUNT)
        return;
    if (n > UPD_STATE_MAX)
        n = UPD_STATE_MAX;
    size_t pos = 0, next;
    while (pos < n) {
        size_t l = line_at(old, n, pos, &next);
        const char *tok[MAX_TOK];
        size_t tl[MAX_TOK];
        int tc = 0;
        if (tokens(old + pos, l, tok, tl, &tc) && tc >= 3 && tok_is(tok[0], tl[0], k_flavour[flavour])) {
            UpdVersion v;
            if (tc == 3 && tok_is(tok[1], tl[1], "announced") && upd_version_parse(tok[2], tl[2], &v)) {
                st->has_announced = 1;
                st->announced = v;
            } else if (tc == 3 && tok_is(tok[1], tl[1], "plain") && upd_version_parse(tok[2], tl[2], &v)) {
                st->has_plain = 1;
                st->plain = v;
            } else if (tc == 5 && tok_is(tok[1], tl[1], "known") && upd_version_parse(tok[2], tl[2], &v)) {
                int32_t seq;
                uint64_t t;
                if (parse_seq(tok[3], tl[3], &seq) && parse_u64(tok[4], tl[4], &t)) {
                    st->has_known = 1;
                    st->known = v;
                    st->known_seq = seq;
                    st->known_time = t;
                }
            }
        }
        pos = next;
    }
}

typedef struct Out {
    char *p;
    size_t cap, n;
    int over;
} Out;

static void out_put(Out *o, const char *s, size_t n)
{
    if (o->over || n > o->cap - o->n) {
        o->over = 1;
        return;
    }
    memcpy(o->p + o->n, s, n);
    o->n += n;
}

static void out_str(Out *o, const char *s)
{
    out_put(o, s, strlen(s));
}

static void out_u64(Out *o, unsigned long long v)
{
    char t[24];
    out_put(o, t, put_uint(t, v));
}

static int out_end(Out *o)
{
    if (o->over || o->n >= o->cap) {
        if (o->cap)
            o->p[0] = 0;
        return -1;
    }
    o->p[o->n] = 0;
    return (int)o->n;
}

static int state_write(const char *old, size_t n, int flavour, const UpdFlavourState *st, char *out, size_t cap)
{
    Out o = {out, cap, 0, 0};
    if (old && n > UPD_STATE_MAX)
        n = UPD_STATE_MAX;
    size_t pos = 0, next;
    while (old && pos < n) {
        size_t l = line_at(old, n, pos, &next);
        const char *tok[MAX_TOK];
        size_t tl[MAX_TOK];
        int tc = 0;
        if (tokens(old + pos, l, tok, tl, &tc) && tc >= 2) {
            for (int f = 0; f < UPD_FL_COUNT; f++)
                if (f != flavour && tok_is(tok[0], tl[0], k_flavour[f])) {
                    out_put(&o, old + pos, l);
                    out_put(&o, "\n", 1);
                }
        }
        pos = next;
    }
    char v[12];
    if (st && st->has_announced) {
        upd_version_str(&st->announced, v);
        out_str(&o, k_flavour[flavour]);
        out_str(&o, " announced ");
        out_str(&o, v);
        out_put(&o, "\n", 1);
    }
    if (st && st->has_known && st->known_seq >= 1) {
        upd_version_str(&st->known, v);
        out_str(&o, k_flavour[flavour]);
        out_str(&o, " known ");
        out_str(&o, v);
        out_put(&o, " ", 1);
        out_u64(&o, (unsigned long long)st->known_seq);
        out_put(&o, " ", 1);
        out_u64(&o, (unsigned long long)st->known_time);
        out_put(&o, "\n", 1);
    }
    if (st && st->has_plain) {
        upd_version_str(&st->plain, v);
        out_str(&o, k_flavour[flavour]);
        out_str(&o, " plain ");
        out_str(&o, v);
        out_put(&o, "\n", 1);
    }
    return out_end(&o);
}

int upd_state_write(const char *old, size_t n, int flavour, const UpdFlavourState *st, char *out, size_t cap)
{
    if (flavour < 0 || flavour >= UPD_FL_COUNT)
        return out_end(&(Out){out, cap, 0, 1});
    int r = state_write(old, n, flavour, st, out, cap);
    if (r < 0 && old) /* the other flavour's lines leave no room (a file made by hand or damaged): this flavour's
                         own lines alone, so that an OK on the page is never lost for good */
        r = state_write(NULL, 0, flavour, st, out, cap);
    return r;
}

/* ---- the texts ---- */

static const char *const k_text[UPD_T_COUNT] = {
    [UPD_T_PAGE_TITLE] = "A new version is out",
    [UPD_T_PAGE_P1] = "%g %v is out. You have %i.",
    [UPD_T_PAGE_P2] = "To get it, open the project's page on GitHub (EthanB100/SARecomp3DS), go to Releases and pick "
                      "%t. Scan its QR code with FBI (Remote Install, Scan QR Code), or copy the file to your SD card "
                      "and install it with FBI. Your save and settings stay as they are.",
    [UPD_T_PAGE_P3] = "This page shows once for each new version. The Menu (hold SELECT) shows a reminder.",
    [UPD_T_PAGE_OK] = "OK",
    [UPD_T_NOTES_ROW] = "What's new",
    [UPD_T_NOTES_TITLE] = "What's new in %v",
    [UPD_T_NOTE] = "Version %v is out: see the Menu",
    [UPD_T_MENU_LINE] = "%g %v is out (you have %i). See Releases on the project's GitHub page.",
    [UPD_T_ROW] = "Check for updates",
    [UPD_T_HELP] = "At each start the game asks GitHub for one small file that says whether a newer version is out. "
                   "Nothing about you, your console or your game is sent. A new version is downloaded only when you "
                   "choose Update now. Off: the game never connects to the internet. Applies at the next start.",
    [UPD_T_CHECK_ROW] = "Check now",
    [UPD_T_CHECK_HELP] = "A asks GitHub now whether a newer version is out, as at a start. Nothing about you, your "
                         "console or your game is sent.",
    [UPD_T_CHECKING] = "Checking...",
    [UPD_T_CHECK_OFF] = "Check for updates is Off: the game does not connect to the internet. Turn it On to check.",
};

static const char *const k_fail[UPD_R_COUNT] = {
    [UPD_R_OFFLINE] = "Could not check for updates. No wireless connection.",
    [UPD_R_NO_ANSWER] = "Could not check for updates. No internet, or no answer.",
    [UPD_R_BUSY] = "Could not check for updates. GitHub was busy.",
    [UPD_R_UNREADABLE] = "Could not check for updates. The answer was unreadable.",
    [UPD_R_STALE] = "Could not check for updates. GitHub sent an old notice.",
    [UPD_R_ERROR] = "Could not check for updates (error %x).",
};

static const char *const k_last[UPD_R_COUNT] = {
    [UPD_R_NONE] = "Last check: still waiting for an answer.",
    [UPD_R_CURRENT] = "Last check: you have the newest version (%i).",
    [UPD_R_NEWER] = "Last check: version %v is out. The Menu's first page has it.",
    [UPD_R_OFFLINE] = "Last check: skipped, the console was not online.",
    [UPD_R_NO_ANSWER] = "Last check: no answer (no internet on this network, or GitHub did not answer in time).",
    [UPD_R_BUSY] = "Last check: GitHub was busy; Check now or the next start asks again.",
    [UPD_R_UNREADABLE] = "Last check: the answer could not be read (a Wi-Fi sign-in page?).",
    [UPD_R_STALE] = "Last check: GitHub sent an older notice; Check now or the next start asks again.",
    [UPD_R_ERROR] = "Last check: the game could not start the check (error %x).",
    [UPD_R_OFF] = "Last check: none this session (Check for updates was Off).",
    [UPD_R_COMPILED_OUT] = "This build does not check for updates.",
};

const char *upd_text_template(UpdText t)
{
    return ((unsigned)t < UPD_T_COUNT) ? k_text[t] : NULL;
}

const char *upd_last_check_template(UpdResult r)
{
    return ((unsigned)r < UPD_R_COUNT) ? k_last[r] : NULL;
}

/* bytes as decimal megabytes with one decimal ("38.5"); how: 0 nearest, 1 down, 2 up */
static void out_mb(Out *o, uint64_t b, int how)
{
    uint64_t t = how == 1 ? b / 100000u : how == 2 ? (b + 99999u) / 100000u : (b + 50000u) / 100000u;
    char d[24];
    int n = 0;
    uint64_t w = t / 10;
    do {
        d[n++] = (char)('0' + w % 10);
        w /= 10;
    } while (w && n < 20);
    while (n)
        out_put(o, &d[--n], 1);
    char f[2] = {'.', (char)('0' + t % 10)};
    out_put(o, f, 2);
}

static int fill(const char *tpl, const UpdTextArgs *a, char *out, size_t cap)
{
    Out o = {out, cap, 0, 0};
    if (!tpl || !a)
        return out_end(&(Out){out, cap, 0, 1});
    int fl = (a->flavour >= 0 && a->flavour < UPD_FL_COUNT) ? a->flavour : 0;
    char v[12];
    for (const char *p = tpl; *p; p++) {
        if (p[0] != '%' || !p[1]) {
            out_put(&o, p, 1);
            continue;
        }
        p++;
        switch (*p) {
        case 'v':
            upd_version_str(&a->newer, v);
            out_str(&o, v);
            break;
        case 'i':
            upd_version_str(&a->installed, v);
            out_str(&o, v);
            break;
        case 'g':
            out_str(&o, k_game[fl]);
            break;
        case 't':
            upd_version_str(&a->newer, v);
            out_put(&o, "v", 1);
            out_str(&o, v);
            out_str(&o, k_tag_suffix[fl]);
            break;
        case 'x': {
            static const char hx[] = "0123456789ABCDEF";
            char t[8];
            for (int k = 0; k < 8; k++)
                t[k] = hx[(a->err >> (28 - 4 * k)) & 15];
            out_put(&o, t, 8);
            break;
        }
        case 'm':
            out_mb(&o, a->total, 0);
            break;
        case 'd':
            out_mb(&o, a->done, 1);
            break;
        case 'n':
            out_mb(&o, a->need, 2);
            break;
        default:
            out_put(&o, p - 1, 2);
            break;
        }
    }
    return out_end(&o);
}

int upd_fill(const char *tpl, const UpdTextArgs *a, char *out, size_t cap)
{
    return fill(tpl, a, out, cap);
}

int upd_text(UpdText t, const UpdTextArgs *a, char *out, size_t cap)
{
    return fill(upd_text_template(t), a, out, cap);
}

int upd_last_check_text(UpdResult r, const UpdTextArgs *a, char *out, size_t cap)
{
    return fill(upd_last_check_template(r), a, out, cap);
}

const char *upd_fail_note_template(UpdResult r)
{
    return ((unsigned)r < UPD_R_COUNT) ? k_fail[r] : NULL;
}

int upd_fail_note_text(UpdResult r, const UpdTextArgs *a, char *out, size_t cap)
{
    return fill(upd_fail_note_template(r), a, out, cap);
}

int upd_points_trim(char *p1, int (*fits)(const char *p1, void *ctx), void *ctx)
{
    int cut = 0;
    if (!p1 || !fits)
        return 0;
    while (!fits(p1, ctx)) {
        char *nl = strrchr(p1, '\n');
        if (!nl)
            break; /* paragraph 1 alone: the page's own sizes take over (draw_paras) */
        *nl = 0;
        cut++;
    }
    return cut;
}

#endif /* UPD_NO_3DS || SETTINGS_ON */

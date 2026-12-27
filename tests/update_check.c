/* Check of the update check's pure core (source/platform/3ds/update_core.c) and its Ed25519 check (update_sig.c,
 * Monocypher's); host only, no game data, no network. Standalone, from the repository's root:
 *   clang -O2 -std=c11 -Wall -D_CRT_SECURE_NO_WARNINGS -DUPD_NO_3DS -Isource tests/update_check.c
 *       source/platform/3ds/update_core.c source/platform/3ds/update_sig.c source/platform/3ds/update_mono.c
 *       -o build/tests/update_check.exe   (one command)
 *   (tests/run.sh also builds it with the address and undefined-behaviour
 *   sanitisers when the compiler has them). Argument: the number of junk inputs (default 40000).
 *
 * The keys: this file makes its own Ed25519 pairs from fixed seeds (Monocypher's crypto_ed25519_key_pair) and signs
 * with them, so that every manifest below is really signed and really checked. The committed fixtures in
 * tests/update/ are signed by OpenSSL with the test key (tests/update/test_key.h): they prove that the C verifies
 * what the release tool signs.
 *
 * 1. Versions: the grammar N.N.N (1-3 digits, no leading zero but a lone 0), the order part by part
 *    (0.2.10 > 0.2.9, 1.0.0 > 0.9.99), the text.
 * 2. Base64 and keys: 88 characters for 64 bytes, one spelling only; 64 hex digits; all zero = not set. RFC 8032's
 *    test vectors 1 to 3 verify, and fail with any one bit changed.
 * 3b. What is new ("point" lines, docs/design/update-notes.md): the own game's points in order, the other game's
 *    ignored, at most UPD_POINTS_MAX of at most UPD_POINT_MAX bytes, a bad point ignored and never refused, control
 *    characters, duplicates, a notice made too long by points; unknown line kinds ignored (pinned for later formats).
 *    The longer list ("note" lines): the same rules at UPD_NOTES_MAX and UPD_NOTE_MAX; a notice with any notes at all,
 *    good or bad, gives the version, file and points of the same notice without them.
 * 3. The manifest: a good one; unknown lines and extra tokens taken; each flavour reads only its own line
 *    (sarecomp3dsx is another name); no own line = up to date. Refused: a flipped bit at every position; another
 *    key; a key not set; the wrong channel (test or keycheck in a release app, release in a test build); a CR, a
 *    BOM, a NUL, a tab; 4,097 bytes; cut at every length; a name twice; seq twice, missing, 0, 2^31, a leading
 *    zero; sig not last; the versions 0.2, 0.2.1.4, 0.02.1, 1000.0.0, 0.2.x; an HTML page; GitHub's 404 body; empty.
 * 4. seq: lower = stale, equal accepted.
 * 5. The decisions: page or not, and the Menu line, for every combination of this start's answer, the kept answer
 *    and its age, the announced version, the question and the 3D notice, an installed version set by hand
 *    (update_test_version); against a model written here.
 * 6. update.txt: a round trip; a damaged file; both flavours, each writing only its own lines and copying the
 *    other's unchanged.
 * 7. The texts: pinned word for word (with Check now's and the failure notes of U3, each within 63 bytes); each fits
 *    UPD_TEXT_MAX at 999.999.999 in both flavours; a short buffer gives -1 and an empty string.
 * 8. Junk: random bytes and mutations of a good file through every reader, each input in a buffer of exactly its
 *    length (the sanitisers see any read past it); mutated files signed again, so that the grammar after the
 *    signature sees them too.
 * 9. The fixtures (tests/update/fixture-*.txt, OpenSSL's signatures by the test key): each verifies in the test
 *    channel with the versions and seq its name says, none in the release channel, none with a bit changed.
 * 10. The second step, the download and install (update_dl.c): SHA-256 against FIPS 180-4's examples and a million
 *    'a', in one piece and in random pieces; the game line's file fields (size, sha256, path) read, and a line
 *    without them or with bad ones still read for its version but with no file; the path and URL rules; the
 *    redirect rule (GitHub's hosts over https only; the test build's own host); every HTTP answer's decision and
 *    Content-Range; the resume rule; the size-and-hash decision; the path rule (nothing but this game's own files
 *    in update/: the save card, settings, update.txt, the snapshot, the logs, a "..", another folder and the other
 *    game's download all refused) and the clearing before a download (never the other game's files); the path,
 *    redirect and 206 rules also by their edges (any one character of a written path changed, added or cut; any
 *    character outside a-z 0-9 - . in a redirect's host; any one number of a 206 changed); the battery
 *    and space check; every state's page pinned word for word, its rows and keys, and every text fitting at the
 *    largest values; the tries (upd_dl_next_try): every end of every try against a table written here, and random
 *    sessions of updates (never more than two tries, the second always plain, nothing but plain tries once the
 *    network has ended one with the larger buffer);
 *  - the check's own two tries (upd_check_again, upd_check_limits).
 * Exit code: 1 if any check failed. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../source/platform/3ds/update_core.h"
#include "../source/platform/3ds/update_dl.h"
#include "../source/platform/3ds/update_source.h"
#include "../source/platform/3ds/version.h"
#include "../source/platform/3ds/third_party/monocypher/monocypher-ed25519.h"
#include "update/test_key.h"

static int g_fail, g_checks;
#define CHECK(cond, ...) \
    do { \
        g_checks++; \
        if (!(cond)) { \
            if (g_fail < 60) { \
                printf("FAIL: " __VA_ARGS__); \
                printf("\n"); \
            } \
            g_fail++; \
        } \
    } while (0)

static unsigned long long g_rng = 0x2026120806ull;
static unsigned rnd(void)
{
    g_rng = g_rng * 6364136223846793005ull + 1442695040888963407ull;
    return (unsigned)(g_rng >> 33);
}

#define MY UPD_FL_NORMAL
#define OTHER UPD_FL_3D
#define MYNAME upd_flavour_name(MY)

/* ---- signing, as the release tool does (Ed25519) ---- */
static uint8_t g_sk[3][64]; /* k1, k2, a stranger's key nobody accepts */
static void sign(int key, const uint8_t *msg, size_t len, uint8_t sig[64])
{
    crypto_ed25519_sign(sig, g_sk[key], msg, len);
}

static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static void b64_enc64(const uint8_t in[64], char out[89])
{
    size_t o = 0;
    for (int i = 0; i < 63; i += 3) {
        uint32_t w = (uint32_t)in[i] << 16 | (uint32_t)in[i + 1] << 8 | in[i + 2];
        out[o++] = B64[w >> 18 & 63];
        out[o++] = B64[w >> 12 & 63];
        out[o++] = B64[w >> 6 & 63];
        out[o++] = B64[w & 63];
    }
    out[o++] = B64[in[63] >> 2];
    out[o++] = B64[(in[63] & 3) << 4];
    out[o++] = '=';
    out[o++] = '=';
    out[o] = 0;
}

/* two test key pairs: k1 and k2 set; a third key nobody accepts */
static UpdKeys g_keys, g_keys_k1only;

/* body (the signed part, ending in "end\n") + "sig kN <base64>\n", signed with key (0: k1, 1: k2, 2: stranger) */
static size_t make_file(const char *body, int key, int name, char *out, size_t cap)
{
    size_t bl = strlen(body);
    uint8_t sig[64];
    char b64[89];
    sign(key, (const uint8_t *)body, bl, sig);
    b64_enc64(sig, b64);
    int n = snprintf(out, cap, "%ssig k%d %s\n", body, name, b64);
    return (n < 0 || (size_t)n >= cap) ? 0 : (size_t)n;
}

/* upd_read on an exact-length copy (the sanitisers see a read past it) */
static UpdReadErr read_exact(const char *buf, size_t len, const UpdKeys *keys, int channel, const char *name,
                             UpdManifest *m)
{
    char *p = malloc(len ? len : 1);
    if (len)
        memcpy(p, buf, len);
    UpdReadErr e = upd_read(p, len, keys, channel, name, m);
    free(p);
    return e;
}

static UpdVersion V(int a, int b, int c)
{
    UpdVersion v = {{(uint16_t)a, (uint16_t)b, (uint16_t)c}};
    return v;
}

static int vstr_parse(const char *s, UpdVersion *v)
{
    size_t n = strlen(s);
    char *p = malloc(n ? n : 1);
    memcpy(p, s, n);
    int ok = upd_version_parse(p, n, v);
    free(p);
    return ok;
}

/* ---- 1. versions ---- */
static void check_versions(void)
{
    static const char *const good[] = {"0.0.0", "0.2.0", "0.3.0", "1.0.0", "999.999.999", "10.20.30", "0.2.10"};
    static const char *const bad[] = {"", "0", "0.2", "0.2.", ".2.0", "0.2.1.4", "0.02.1", "00.1.1", "1000.0.0",
                                      "0.2.x", "0.2.1 ", " 0.2.1", "0..1", "v0.2.0", "0.2.0-3d", "1.2.3\n", "-1.0.0",
                                      "+1.0.0", "0.2.01", "0.1000.0", "1.2.3.", "a.b.c"};
    UpdVersion v;
    for (size_t i = 0; i < sizeof good / sizeof *good; i++) {
        CHECK(vstr_parse(good[i], &v), "version %s refused", good[i]);
        char s[12];
        upd_version_str(&v, s);
        CHECK(!strcmp(s, good[i]), "version %s printed as %s", good[i], s);
    }
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++)
        CHECK(!vstr_parse(bad[i], &v), "version \"%s\" taken", bad[i]);
    UpdVersion a, b;
    vstr_parse("0.2.10", &a), vstr_parse("0.2.9", &b);
    CHECK(upd_version_cmp(&a, &b) > 0 && upd_version_cmp(&b, &a) < 0, "0.2.10 > 0.2.9");
    vstr_parse("1.0.0", &a), vstr_parse("0.9.99", &b);
    CHECK(upd_version_cmp(&a, &b) > 0, "1.0.0 > 0.9.99");
    CHECK(upd_version_cmp(&a, &a) == 0, "equal");
    for (int i = 0; i < 20000; i++) { /* the order is the order of the three numbers */
        UpdVersion x = V(rnd() % 1000, rnd() % 1000, rnd() % 1000), y = V(rnd() % 4, rnd() % 4, rnd() % 4);
        if (rnd() & 1)
            y = x, y.p[rnd() % 3] = (uint16_t)(rnd() % 1000);
        long kx = x.p[0] * 1000000L + x.p[1] * 1000L + x.p[2], ky = y.p[0] * 1000000L + y.p[1] * 1000L + y.p[2];
        int c = upd_version_cmp(&x, &y);
        CHECK((c > 0) == (kx > ky) && (c < 0) == (kx < ky), "order of random versions");
        char s[12];
        upd_version_str(&x, s);
        UpdVersion z;
        CHECK(vstr_parse(s, &z) && upd_version_cmp(&x, &z) == 0, "round trip of %s", s);
    }
}

/* ---- 2. base64 and keys ---- */
static void check_b64_keys(void)
{
    for (int i = 0; i < 3000; i++) {
        uint8_t in[64], out[64];
        char s[89];
        for (int k = 0; k < 64; k++)
            in[k] = (uint8_t)rnd();
        b64_enc64(in, s);
        CHECK(strlen(s) == 88, "88 characters");
        CHECK(upd_b64_sig(s, 88, out) && !memcmp(in, out, 64), "base64 round trip");
        char t[89];
        memcpy(t, s, 89);
        t[rnd() % 86] = "!-_ .=\n\x80"[rnd() % 8];
        CHECK(!upd_b64_sig(t, 88, out), "a character outside the alphabet");
    }
    char s[89];
    uint8_t z[64] = {0}, out[64];
    b64_enc64(z, s);
    CHECK(upd_b64_sig(s, 88, out), "zero signature");
    CHECK(!upd_b64_sig(s, 87, out) && !upd_b64_sig(s, 86, out), "short");
    s[85] = 'B'; /* low bits not zero: a second spelling of the same bytes */
    CHECK(!upd_b64_sig(s, 88, out), "unused low bits set");
    b64_enc64(z, s);
    s[87] = 'A';
    CHECK(!upd_b64_sig(s, 88, out), "no padding");

    uint8_t k[32], set = 9, set1 = 9, set2 = 9;
    /* update_source.h's keys: both set (this project), or both zero (a fork that empties them, as the header says;
     * update_keys then says SKIP): never one of each */
    CHECK(upd_key_from_hex(UPD_KEY_K1, k, &set1) && upd_key_from_hex(UPD_KEY_K2, k, &set2) && set1 == set2,
          "update_source.h's k1 and k2 parse and are both set or both zero");
    CHECK(upd_key_from_hex("00112233445566778899aabbccddeeffFFEEDDCCBBAA99887766554433221100", k, &set) && set == 1 &&
              k[0] == 0 && k[1] == 0x11 && k[15] == 0xff && k[16] == 0xff && k[31] == 0,
          "a key in hex");
    CHECK(!upd_key_from_hex("0011", k, &set), "short key");
    CHECK(!upd_key_from_hex("00112233445566778899aabbccddeeffFFEEDDCCBBAA998877665544332211000", k, &set),
          "65 digits");
    CHECK(!upd_key_from_hex("g0112233445566778899aabbccddeeffFFEEDDCCBBAA99887766554433221100", k, &set), "a g");
    UpdKeys ks;
    CHECK(upd_keys_from_hex(UPD_KEY_K1, UPD_KEY_K2, &ks) && ks.set[0] == set1 && ks.set[1] == set1,
          "both keys as update_source.h has them");
    CHECK(!upd_keys_from_hex("12", UPD_KEY_K2, &ks) && !ks.set[0] && !ks.set[1], "a bad key leaves none set");
}

/* ---- 3, 4. the manifest ---- */
static char g_good[1024];

static void make_body(char *out, size_t cap, const char *channel, int seq, const char *v_normal, const char *v_3d,
                      const char *extra)
{
    char ln[256], l3[256];
    ln[0] = l3[0] = 0;
    if (v_normal)
        snprintf(ln, sizeof ln, "game sarecomp3ds %s 37650000 4c3dbaf95feb753c6357159b6a8367b79136165a3fa0f62d6e40aae"
                 "91a65cba1 v%s/sarecomp3ds.cia\n", v_normal, v_normal);
    if (v_3d)
        snprintf(l3, sizeof l3, "game sarecomp3ds-3d %s 37710000 add19bd28a79c231d48abd6fe965ab258945c00e083b469e3d61"
                 "4dd516d551bd v%s-3d/sarecomp3ds-3d.cia\n", v_3d, v_3d);
    snprintf(out, cap, "sarecomp3ds-update 1 %s\nseq %d\n%s%s%send\n", channel, seq, ln, l3, extra ? extra : "");
}

static void check_manifest(void)
{
    char body[2048], file[4096 + 256];
    UpdManifest m;
    size_t n;

    /* a good one */
    make_body(body, sizeof body, "release", 3, "0.3.1", "0.3.2", NULL);
    snprintf(g_good, sizeof g_good, "%s", body);
    n = make_file(body, 0, 1, file, sizeof file);
    CHECK(read_exact(file, n, &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_OK, "the good manifest");
    CHECK(m.key == 1 && m.seq == 3 && m.has_game, "its fields");
    CHECK(upd_version_cmp(&m.version, &(UpdVersion){{0, 3, 1}}) == 0, "the game reads its own line");
    /* without the final "\n" after the sig line */
    CHECK(read_exact(file, n - 1, &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_OK, "no final newline");
    /* by k2 */
    n = make_file(body, 1, 2, file, sizeof file);
    CHECK(read_exact(file, n, &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_OK && m.key == 2, "signed by k2");
    CHECK(read_exact(file, n, &g_keys_k1only, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_KEY, "k2 not set");
    /* by a stranger, named k1 */
    n = make_file(body, 2, 1, file, sizeof file);
    CHECK(read_exact(file, n, &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_SIG, "a stranger's signature");
    /* k1's signature named k2 */
    n = make_file(body, 0, 2, file, sizeof file);
    CHECK(read_exact(file, n, &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_SIG, "k1's signature named k2");
    /* key name k3, k0 */
    n = make_file(body, 0, 1, file, sizeof file);
    file[strlen(body) + 5] = '3';
    CHECK(read_exact(file, n, &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_KEY, "k3");
    file[strlen(body) + 5] = '0';
    CHECK(read_exact(file, n, &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_KEY, "k0");
    /* no keys at all (a build whose update_source.h holds zeros) */
    UpdKeys none;
    upd_keys_from_hex("0000000000000000000000000000000000000000000000000000000000000000",
                      "0000000000000000000000000000000000000000000000000000000000000000", &none);
    n = make_file(body, 0, 1, file, sizeof file);
    CHECK(read_exact(file, n, &none, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_KEY, "keys not set");
    CHECK(read_exact(file, n, NULL, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_KEY, "no keys");

    /* every signed byte matters, and so does the signature's: flip every bit at every position */
    n = make_file(body, 0, 1, file, sizeof file);
    int taken = 0;
    for (size_t i = 0; i < n; i++)
        for (int b = 0; b < 8; b++) {
            char t[4096 + 256];
            memcpy(t, file, n);
            t[i] ^= (char)(1 << b);
            if (i == n - 1 && t[i] != '\n')
                ; /* the final newline changed into a byte: refused below like any other */
            if (read_exact(t, n, &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_OK)
                taken++;
        }
    CHECK(taken == 0, "%d of %zu flipped bits taken", taken, n * 8);

    /* the channel word */
    n = make_file(body, 0, 1, file, sizeof file);
    CHECK(read_exact(file, n, &g_keys, UPD_CH_TEST, MYNAME, &m) == UPD_READ_CHANNEL, "release in a test build");
    CHECK(read_exact(file, n, &g_keys, UPD_CH_KEYCHECK, MYNAME, &m) == UPD_READ_CHANNEL, "release as a key check");
    make_body(body, sizeof body, "test", 3, "0.3.1", "0.3.2", NULL);
    n = make_file(body, 0, 1, file, sizeof file);
    CHECK(read_exact(file, n, &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_CHANNEL, "test in a release app");
    CHECK(read_exact(file, n, &g_keys, UPD_CH_TEST, MYNAME, &m) == UPD_READ_OK, "test in a test build");
    make_body(body, sizeof body, "keycheck", 3, "0.3.1", "0.3.2", NULL);
    n = make_file(body, 0, 1, file, sizeof file);
    CHECK(read_exact(file, n, &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_CHANNEL, "keycheck in a release app");
    CHECK(read_exact(file, n, &g_keys, UPD_CH_KEYCHECK, MYNAME, &m) == UPD_READ_OK, "keycheck as a key check");
    static const char *const heads[] = {"sarecomp3ds-update 2 release\n", "sarecomp3ds-update 1 release \n",
                                        "sarecomp3ds-update 1 Release\n", "sarecomp3ds-update  1 release\n",
                                        "sarecomp3ds-update 1 releases\n", "seq 3\n"};
    for (size_t h = 0; h < sizeof heads / sizeof *heads; h++) {
        snprintf(body, sizeof body, "%sseq 3\nend\n", heads[h]);
        n = make_file(body, 0, 1, file, sizeof file);
        UpdReadErr e = read_exact(file, n, &g_keys, UPD_CH_RELEASE, MYNAME, &m);
        CHECK(e == UPD_READ_CHANNEL || e == UPD_READ_BODY, "line 1 \"%.*s\" taken (%s)", (int)strlen(heads[h]) - 1,
              heads[h], upd_read_err_name(e));
    }

    /* unknown lines and extra tokens */
    make_body(body, sizeof body, "release", 4, "0.3.1", "0.3.2",
              "note anything at all here\nchannel beta 1\n\nzz\ngame sarecomp3dsx 9.9.9\n"
              "game other-thing not-a-version x y z\n");
    n = make_file(body, 0, 1, file, sizeof file);
    CHECK(read_exact(file, n, &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_OK && m.seq == 4, "unknown lines");
    /* only the own line */
    make_body(body, sizeof body, "release", 4, MY == UPD_FL_NORMAL ? NULL : "9.9.9",
              MY == UPD_FL_3D ? NULL : "9.9.9", "game sarecomp3dsx 9.9.9\ngame sarecomp3ds-3dx 9.9.9\n");
    n = make_file(body, 0, 1, file, sizeof file);
    CHECK(read_exact(file, n, &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_OK && !m.has_game,
          "the other flavour's line, sarecomp3dsx and sarecomp3ds-3dx are not this game's");
    UpdVersion inst = V(0, 3, 0);
    CHECK(upd_judge(&m, &inst, 0, 0) == UPD_R_CURRENT, "no own line: up to date");
    /* the own version malformed */
    static const char *const badv[] = {"0.2", "0.2.1.4", "0.02.1", "1000.0.0", "0.2.x"};
    for (size_t i = 0; i < sizeof badv / sizeof *badv; i++) {
        make_body(body, sizeof body, "release", 4, badv[i], badv[i], NULL);
        n = make_file(body, 0, 1, file, sizeof file);
        CHECK(read_exact(file, n, &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_BODY, "version %s", badv[i]);
    }
    /* the grammar */
    static const char *const badbody[] = {
        "sarecomp3ds-update 1 release\nend\n",                                    /* no seq */
        "sarecomp3ds-update 1 release\nseq 3\nseq 3\nend\n",                      /* seq twice */
        "sarecomp3ds-update 1 release\nseq 0\nend\n",                             /* seq 0 */
        "sarecomp3ds-update 1 release\nseq 2147483648\nend\n",                    /* 2^31 */
        "sarecomp3ds-update 1 release\nseq 03\nend\n",                            /* a leading zero */
        "sarecomp3ds-update 1 release\nseq -3\nend\n",
        "sarecomp3ds-update 1 release\nseq\nend\n",
        "sarecomp3ds-update 1 release\nseq  3\nend\n",
        "sarecomp3ds-update 1 release\nseq 3\ngame sarecomp3ds 0.3.1\ngame sarecomp3ds 0.3.2\nend\n",
        "sarecomp3ds-update 1 release\nseq 3\ngame x 0.3.1\ngame x 0.3.1\nend\n", /* any name twice */
        "sarecomp3ds-update 1 release\nseq 3\ngame sarecomp3ds\nend\n",           /* short */
        "sarecomp3ds-update 1 release\nseq 3\ngame\nend\n",
        "sarecomp3ds-update 1 release\nseq 3\ngame  sarecomp3ds 0.3.1\nend\n",
    };
    for (size_t i = 0; i < sizeof badbody / sizeof *badbody; i++) {
        n = make_file(badbody[i], 0, 1, file, sizeof file);
        CHECK(read_exact(file, n, &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_BODY, "body %zu taken", i);
    }
    CHECK(read_exact(file, n, &g_keys, UPD_CH_RELEASE, MYNAME, &m) != UPD_READ_OK && !m.has_game && m.seq == 0,
          "a refused file leaves nothing behind");
    {
        UpdManifest mm;
        const char *b = "sarecomp3ds-update 1 release\nseq 2147483647\nend\n";
        n = make_file(b, 0, 1, file, sizeof file);
        CHECK(read_exact(file, n, &g_keys, UPD_CH_RELEASE, MYNAME, &mm) == UPD_READ_OK && mm.seq == 2147483647,
              "seq 2^31-1");
    }

    /* the bytes */
    make_body(body, sizeof body, "release", 3, "0.3.1", "0.3.2", NULL);
    n = make_file(body, 0, 1, file, sizeof file);
    static const char bytes[] = {'\r', 0, '\t', (char)0xEF, (char)0x80, (char)0xFF, 0x7F, 0x1B};
    for (size_t b = 0; b < sizeof bytes; b++) {
        int bad = 0;
        for (size_t i = 0; i <= n; i++) {
            char t[4096 + 256];
            memcpy(t, file, i);
            t[i] = bytes[b];
            memcpy(t + i + 1, file + i, n - i);
            if (read_exact(t, n + 1, &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_OK)
                bad++;
        }
        CHECK(bad == 0, "byte %02X inserted: taken %d times", (unsigned char)bytes[b], bad);
    }
    { /* a BOM in front, CRLF line ends (git's or PowerShell's rewrite) */
        char t[4096 + 256], u[4096 + 512];
        memcpy(t, "\xEF\xBB\xBF", 3);
        memcpy(t + 3, file, n);
        CHECK(read_exact(t, n + 3, &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_BYTES, "a BOM");
        size_t o = 0;
        for (size_t i = 0; i < n; i++) {
            if (file[i] == '\n')
                u[o++] = '\r';
            u[o++] = file[i];
        }
        CHECK(read_exact(u, o, &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_BYTES, "CRLF");
    }
    /* cut at every length */
    {
        int bad = 0;
        for (size_t i = 0; i < n - 1; i++)
            if (read_exact(file, i, &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_OK)
                bad++;
        CHECK(bad == 0, "cut files taken %d times", bad);
        CHECK(read_exact(file, 0, &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_EMPTY, "empty");
    }
    /* sig not last; two sig lines; a line after it; sig before end */
    {
        char t[4096 + 512];
        snprintf(t, sizeof t, "%sx\n", file);
        CHECK(read_exact(t, strlen(t), &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_LAYOUT, "a line after sig");
        snprintf(t, sizeof t, "%s\n", file);
        CHECK(read_exact(t, strlen(t), &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_LAYOUT, "an empty line after");
        size_t bl = strlen(body);
        snprintf(t, sizeof t, "%s%s", file, file + bl);
        CHECK(read_exact(t, strlen(t), &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_LAYOUT, "two sig lines");
        /* sig moved before "end" */
        snprintf(t, sizeof t, "%.*s%send\n", (int)(bl - 4), body, file + bl);
        CHECK(read_exact(t, strlen(t), &g_keys, UPD_CH_RELEASE, MYNAME, &m) != UPD_READ_OK, "sig before end");
        /* "end" without a newline at the end of the file, no sig */
        CHECK(read_exact(body, bl - 1, &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_LAYOUT, "no sig line");
        CHECK(read_exact(body, bl, &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_LAYOUT, "no sig line 2");
        /* sig with a space too many, a base64 of 87 */
        snprintf(t, sizeof t, "%ssig k1  %s", body, file + bl + 7);
        CHECK(read_exact(t, strlen(t), &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_LAYOUT, "sig k1 two spaces");
        snprintf(t, sizeof t, "%.*s", (int)(n - 2), file);
        CHECK(read_exact(t, strlen(t), &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_LAYOUT, "short base64");
    }
    /* 4,096 bytes taken, 4,097 not */
    {
        char t[4200];
        size_t sig_line = 4 + 2 + 1 + 88 + 1;
        size_t fill = 4096 - sig_line - strlen(g_good);
        char b[4200];
        /* an unknown line of the right length before "end" */
        size_t gl = strlen(g_good) - 4;
        memcpy(b, g_good, gl);
        memset(b + gl, 'x', fill - 1);
        b[gl + fill - 1] = '\n';
        memcpy(b + gl + fill, "end\n", 5);
        n = make_file(b, 0, 1, t, sizeof t);
        CHECK(n == 4096, "the fill made %zu bytes", n);
        CHECK(read_exact(t, n, &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_OK, "4,096 bytes taken");
        memmove(b + gl + 1, b + gl, strlen(b + gl) + 1);
        b[gl] = 'y';
        n = make_file(b, 0, 1, t, sizeof t);
        CHECK(n == 4097 && read_exact(t, n, &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_SIZE, "4,097 refused");
    }
    /* what a network sends instead */
    static const char *const junk[] = {
        "<!DOCTYPE html>\n<html><head><title>Sign in to the Wi-Fi</title></head><body>end\n</body></html>\n",
        "404: Not Found",
        "",
        "{\"message\":\"API rate limit exceeded\"}\n",
        "end\n",
        "end\nsig k1 \n",
    };
    for (size_t j = 0; j < sizeof junk / sizeof *junk; j++)
        CHECK(read_exact(junk[j], strlen(junk[j]), &g_keys, UPD_CH_RELEASE, MYNAME, &m) != UPD_READ_OK, "junk %zu",
              j);

    /* 4. seq and the judgement */
    make_body(body, sizeof body, "release", 5, "0.3.1", "0.3.1", NULL);
    n = make_file(body, 0, 1, file, sizeof file);
    CHECK(read_exact(file, n, &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_OK, "seq 5");
    inst = V(0, 3, 0);
    CHECK(upd_judge(&m, &inst, 1, 6) == UPD_R_STALE, "a lower seq is stale");
    CHECK(upd_judge(&m, &inst, 1, 5) == UPD_R_NEWER, "an equal seq is taken");
    CHECK(upd_judge(&m, &inst, 0, 99) == UPD_R_NEWER, "no kept seq");
    inst = V(0, 3, 1);
    CHECK(upd_judge(&m, &inst, 1, 4) == UPD_R_CURRENT, "equal version: up to date");
    inst = V(0, 4, 0);
    CHECK(upd_judge(&m, &inst, 1, 4) == UPD_R_CURRENT, "older in the manifest: up to date");
}

/* ---- 3b. what is new: the "point" lines (docs/design/update-notes.md) ---- */
/* a model of the page's room: room[0] characters a line, word wrap at spaces (a longer word cut), each '\n' a new
 * line; fits when the lines are at most room[1] */
static int model_fits(const char *p, void *ctx)
{
    const int *room = ctx;
    int lines = 0;
    while (1) {
        const char *e = strchr(p, '\n');
        size_t n = e ? (size_t)(e - p) : strlen(p);
        int col = 0;
        lines++;
        for (size_t i = 0; i < n;) {
            size_t w = 0;
            while (i + w < n && p[i + w] != ' ') w++;
            if (col && col + 1 + (int)w > room[0]) {
                lines++;
                col = 0;
            }
            col += (col ? 1 : 0) + (int)w;
            while (col > room[0]) {
                lines++;
                col -= room[0];
            }
            i += w;
            while (i < n && p[i] == ' ') i++;
        }
        if (!e) break;
        p = e + 1;
    }
    return lines <= room[1];
}

static void check_points(void)
{
    static char body[8192], file[8192 + 256], ext[6000];
    char name[40], other[40];
    UpdManifest m;
    size_t n;
    snprintf(name, sizeof name, "%s", MYNAME);
    snprintf(other, sizeof other, "%s", upd_flavour_name(OTHER));

    /* a notice without points (as the live seq 2 notice): none, everything else as before */
    make_body(body, sizeof body, "release", 2, "0.2.0", "0.2.0", NULL);
    n = make_file(body, 0, 1, file, sizeof file);
    CHECK(read_exact(file, n, &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_OK && m.npoints == 0 && m.seq == 2 &&
              m.has_game && m.file.ok,
          "no points: read as before");

    /* the own points in order, the other game's ignored, a point before and after the game lines */
    snprintf(ext, sizeof ext,
             "point %s Knuckles' warp ends his movie\npoint %s Not this one\npoint %s Faster update download\n", name,
             other, name);
    make_body(body, sizeof body, "release", 7, "0.3.1", "0.3.1", ext);
    n = make_file(body, 0, 1, file, sizeof file);
    CHECK(read_exact(file, n, &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_OK && m.npoints == 2 &&
              !strcmp(m.point[0], "Knuckles' warp ends his movie") && !strcmp(m.point[1], "Faster update download"),
          "own points in order (%d)", m.npoints);
    CHECK(m.has_game && m.file.ok && m.seq == 7, "points change nothing else");
    {
        char b2[4096];
        snprintf(b2, sizeof b2, "sarecomp3ds-update 1 release\npoint %s First\nseq 3\n%s", name,
                 strstr(body, "game "));
        UpdManifest m2;
        CHECK(upd_parse_body(b2, strlen(b2), UPD_CH_RELEASE, MYNAME, &m2) == UPD_READ_OK && m2.npoints == 3 &&
                  !strcmp(m2.point[0], "First"),
              "a point before seq and the game lines (%d)", m2.npoints);
    }

    /* too many: the first UPD_POINTS_MAX kept, the rest ignored, the notice read */
    {
        size_t o = 0;
        for (int i = 0; i < 9; i++)
            o += (size_t)snprintf(ext + o, sizeof ext - o, "point %s Point number %d\n", name, i + 1);
        make_body(body, sizeof body, "release", 7, "0.3.1", "0.3.1", ext);
        CHECK(upd_parse_body(body, strlen(body), UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_OK &&
                  m.npoints == UPD_POINTS_MAX && !strcmp(m.point[UPD_POINTS_MAX - 1], "Point number 4"),
              "too many points: %d kept", m.npoints);
    }
    /* the length: UPD_POINT_MAX taken, one more ignored; empty, a space at either end, two spaces after the name */
    {
        char t56[UPD_POINT_MAX + 2], t57[UPD_POINT_MAX + 3];
        memset(t56, 'a', UPD_POINT_MAX);
        t56[UPD_POINT_MAX] = 0;
        memset(t57, 'b', UPD_POINT_MAX + 1);
        t57[UPD_POINT_MAX + 1] = 0;
        snprintf(ext, sizeof ext,
                 "point %s %s\npoint %s %s\npoint %s\npoint %s \npoint %s  two\npoint %s end \npoint %s  \n"
                 "point %sx y\npoint\npoint \npoints %s z\npointx %s z\nPoint %s z\npoint %s ok\n",
                 name, t57, name, t56, name, name, name, name, name, name, name, name, name, name);
        make_body(body, sizeof body, "release", 7, "0.3.1", "0.3.1", ext);
        CHECK(upd_parse_body(body, strlen(body), UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_OK && m.npoints == 2 &&
                  !strcmp(m.point[0], t56) && !strcmp(m.point[1], "ok"),
              "the length and the shape: %d kept (%s)", m.npoints, m.npoints ? m.point[0] : "");
    }
    /* control characters and bytes above 0x7E in a point: the point ignored by the grammar, the file refused by the
     * byte rule before it (the signed file is ASCII 0x20-0x7E and newlines only) */
    {
        static const char bad[] = {'\t', 0x01, 0x1B, 0x7F, (char)0x80, (char)0xE2, '\r'};
        for (size_t b = 0; b < sizeof bad; b++) {
            snprintf(ext, sizeof ext, "point %s A%cB\npoint %s fine\n", name, bad[b], name);
            make_body(body, sizeof body, "release", 7, "0.3.1", "0.3.1", ext);
            CHECK(upd_parse_body(body, strlen(body), UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_OK && m.npoints == 1 &&
                      !strcmp(m.point[0], "fine"),
                  "byte %02X in a point: ignored (%d)", (unsigned char)bad[b], m.npoints);
            n = make_file(body, 0, 1, file, sizeof file);
            CHECK(read_exact(file, n, &g_keys, UPD_CH_RELEASE, MYNAME, &m) != UPD_READ_OK, "byte %02X: file refused",
                  (unsigned char)bad[b]);
        }
    }
    /* duplicate kinds: the same point twice is shown twice; a second seq or game line is still refused with points */
    snprintf(ext, sizeof ext, "point %s Same\npoint %s Same\n", name, name);
    make_body(body, sizeof body, "release", 7, "0.3.1", "0.3.1", ext);
    CHECK(upd_parse_body(body, strlen(body), UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_OK && m.npoints == 2,
          "a point twice");
    snprintf(ext, sizeof ext, "point %s x\nseq 8\n", name);
    make_body(body, sizeof body, "release", 7, "0.3.1", "0.3.1", ext);
    n = make_file(body, 0, 1, file, sizeof file);
    CHECK(read_exact(file, n, &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_BODY && m.npoints == 0,
          "seq twice with a point: refused, nothing kept");
    snprintf(ext, sizeof ext, "point %s x\ngame %s 0.4.0\n", name, name);
    make_body(body, sizeof body, "release", 7, "0.3.1", "0.3.1", ext);
    CHECK(upd_parse_body(body, strlen(body), UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_BODY, "a game twice with points");
    /* a point line that would push the file past 4,096 bytes: refused as before (the size is the file's) */
    {
        size_t o = 0;
        for (int i = 0; i < 90 && o < sizeof ext - 80; i++)
            o += (size_t)snprintf(ext + o, sizeof ext - o, "point %s %.50s\n", other,
                                  "Filler filler filler filler filler filler filler fi");
        make_body(body, sizeof body, "release", 7, "0.3.1", "0.3.1", ext);
        n = make_file(body, 0, 1, file, sizeof file);
        CHECK(n > UPD_BODY_MAX && read_exact(file, n, &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_SIZE,
              "too long a notice (%zu bytes)", n);
    }
    /* unknown kinds stay ignored, now and later (the rule 0.5.0 is shipped with) */
    make_body(body, sizeof body, "release", 7, "0.3.1", "0.3.1",
              "note a b c\nwhatsnew x\nchangelog https://example.invalid/\nlink a\nimage x.png\n"
              "game-v2 sarecomp3ds 9.9.9\nmin sarecomp3ds 0.3.0\n");
    n = make_file(body, 0, 1, file, sizeof file);
    CHECK(read_exact(file, n, &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_OK && m.npoints == 0 &&
              upd_version_cmp(&m.version, &(UpdVersion){{0, 3, 1}}) == 0,
          "unknown line kinds ignored");

    /* the page's room (upd_points_trim): a model of the font, a fixed number of characters a line and of lines above
     * the rows; points that do not fit are left out, the last first, never paragraph 1 itself */
    {
        static const char p1[] = "Sonic Adventure 0.3.1 is out. You have 0.3.0.";
        char t[UPD_TEXT_MAX];
        int room[2];
        snprintf(t, sizeof t, "%s\n- %s\n- %s\n- %s\n- %s", p1,
                 "A point of fifty-six characters, as long as a point gets", "Two",
                 "A point of fifty-six characters, as long as a point gets", "Four is the last of them all");
        for (int lines = 0; lines <= 12; lines++) {
            char u[UPD_TEXT_MAX];
            memcpy(u, t, sizeof u);
            room[0] = 30;    /* characters a line */
            room[1] = lines; /* lines above the rows */
            int cut = upd_points_trim(u, model_fits, room);
            CHECK(!strncmp(u, t, strlen(u)) && !strncmp(u, p1, strlen(p1)), "trim %d: not a prefix", lines);
            CHECK(model_fits(u, room) || !strchr(u, '\n'), "trim %d: still too long with a point left", lines);
            int left = 0;
            for (const char *c = u; *c; c++) left += *c == '\n';
            CHECK(left + cut == 4, "trim %d: %d kept, %d cut", lines, left, cut);
            if (left < 4) { /* the next point would not have fitted */
                char w[UPD_TEXT_MAX];
                size_t wl = 0;
                int seen = 0;
                while (t[wl] && !(t[wl] == '\n' && ++seen == left + 2)) wl++; /* paragraph 1 and left + 1 points */
                memcpy(w, t, wl);
                w[wl] = 0;
                CHECK(!model_fits(w, room), "trim %d: a point that fits was cut", lines);
            }
        }
        CHECK(upd_points_trim(NULL, model_fits, room) == 0 && upd_points_trim(t, NULL, NULL) == 0, "trim: nulls");
    }
}

/* ---- 5. the decisions, against a model ---- */
static void check_decisions(void)
{
    static const UpdResult fresh[] = {UPD_R_NONE,     UPD_R_CURRENT, UPD_R_NEWER, UPD_R_OFFLINE, UPD_R_NO_ANSWER,
                                      UPD_R_BUSY,     UPD_R_UNREADABLE, UPD_R_STALE, UPD_R_ERROR, UPD_R_OFF,
                                      UPD_R_COMPILED_OUT};
    const UpdVersion vs[] = {V(0, 2, 0), V(0, 3, 0), V(0, 3, 1), V(0, 4, 0)};
    const int nv = 4;
    const uint64_t now = 1765170000ull, day = 86400;
    const uint64_t ages[] = {0, day, 14 * day, 14 * day + 1, 400 * day};
    int cases = 0, pages = 0;
    for (size_t f = 0; f < sizeof fresh / sizeof *fresh; f++)
        for (int fv = 0; fv < nv; fv++)
            for (int hk = 0; hk < 2; hk++)
                for (int kv = 0; kv < nv; kv++)
                    for (size_t ag = 0; ag < sizeof ages / sizeof *ages + 1; ag++) /* +1: in the future */
                        for (int ha = 0; ha < 2; ha++)
                            for (int av = 0; av < nv; av++)
                                for (int qs = 0; qs < 2; qs++)
                                    for (int ns = 0; ns < 2; ns++)
                                        for (int iv = 0; iv < nv; iv++) {
                                            if (fresh[f] != UPD_R_NEWER && fv)
                                                continue;
                                            if ((!hk && (kv || ag)) || (!ha && av))
                                                continue;
                                            UpdFlavourState st;
                                            memset(&st, 0, sizeof st);
                                            st.has_known = hk;
                                            st.known = vs[kv];
                                            st.known_seq = 4;
                                            st.known_time = ag < 5 ? now - ages[ag] : now + 60;
                                            st.has_announced = ha;
                                            st.announced = vs[av];
                                            UpdDecideIn in = {fresh[f], vs[fv], &st, now, vs[iv], qs, ns};
                                            /* the model */
                                            int known = 0;
                                            UpdVersion kvv = {{0}};
                                            if (fresh[f] == UPD_R_NEWER)
                                                known = 1, kvv = vs[fv];
                                            else if (fresh[f] != UPD_R_CURRENT && hk && ag < 5 &&
                                                     ages[ag] <= 14 * day)
                                                known = 1, kvv = vs[kv];
                                            if (known && upd_version_cmp(&kvv, &vs[iv]) <= 0)
                                                known = 0;
                                            int page = known && !qs && !ns &&
                                                       (!ha || upd_version_cmp(&kvv, &vs[av]) > 0);
                                            UpdVersion got = {{0}}, got2 = {{0}};
                                            int k = upd_known_newer(&in, &got);
                                            int p = upd_page_decision(&in, &got2);
                                            CHECK(k == known && (!k || !upd_version_cmp(&got, &kvv)),
                                                  "Menu line: fresh %s, known %d age %zu, installed %d",
                                                  upd_result_name(fresh[f]), hk, ag, iv);
                                            CHECK(p == page && (!p || !upd_version_cmp(&got2, &kvv)),
                                                  "page: fresh %s fv %d, known %d kv %d age %zu, announced %d av "
                                                  "%d, q %d n %d, installed %d",
                                                  upd_result_name(fresh[f]), fv, hk, kv, ag, ha, av, qs, ns, iv);
                                            cases++;
                                            pages += page;
                                        }
    CHECK(cases > 10000 && pages > 100, "%d cases, %d pages", cases, pages);
    /* no state at all (update_test_version: the file is neither read nor written) */
    UpdDecideIn in = {UPD_R_NEWER, V(0, 2, 0), NULL, 0, V(0, 1, 0), 0, 0};
    UpdVersion v;
    CHECK(upd_page_decision(&in, &v) && !upd_version_cmp(&v, &in.fresh_version), "update_test_version 0.1.0");
}

/* ---- 5b. where the start stands ---- */
static void check_place(void)
{
    /* every mode, with a demo and without, after each place: start and title only in the modes named here, play for good */
    for (uint32_t mode = 0; mode < 0x120; mode++)
        for (int demo = 0; demo < 2; demo++) {
            const int start = mode == 0 || mode == 1, title = mode == 0xA || mode == 0xB,
                      movie = mode == 8 || (demo && (mode == 4 || mode == 5));
            const UpdPlace want = start ? UPD_AT_START : title ? UPD_AT_TITLE : movie ? UPD_AT_MOVIE : UPD_AT_PLAY;
            for (int b = UPD_AT_START; b <= UPD_AT_PLAY; b++)
                CHECK(upd_place((UpdPlace)b, mode, demo) == (b == UPD_AT_PLAY ? UPD_AT_PLAY : want),
                      "mode %X, demo %d, after place %d: place %d", (unsigned)mode, demo, b, (int)upd_place((UpdPlace)b, mode, demo));
        }
}

/* ---- 6. update.txt ---- */
static void check_state(void)
{
    char out[UPD_STATE_MAX + 1], out2[UPD_STATE_MAX + 1];
    UpdFlavourState a, b, r;
    for (int i = 0; i < 5000; i++) {
        memset(&a, 0, sizeof a);
        a.has_announced = rnd() & 1;
        a.announced = V(rnd() % 1000, rnd() % 1000, rnd() % 1000);
        a.has_known = rnd() & 1;
        a.known = V(rnd() % 1000, rnd() % 1000, rnd() % 1000);
        a.known_seq = (int32_t)(1 + rnd() % 0x7FFFFFFF);
        a.known_time = (uint64_t)rnd() << 32 | rnd();
        a.has_plain = rnd() & 1;
        a.plain = V(rnd() % 1000, rnd() % 1000, rnd() % 1000);
        if (i == 0)
            a.has_announced = a.has_known = 1, a.known_seq = 0x7FFFFFFF, a.known_time = UINT64_MAX;
        memset(&b, 0, sizeof b);
        b.has_announced = 1;
        b.announced = V(0, 2, 0);
        b.has_known = rnd() & 1;
        b.known = V(0, 2, 1);
        b.known_seq = 7;
        b.known_time = 1765100000ull;
        int n1 = upd_state_write(NULL, 0, OTHER, &b, out, sizeof out);
        int n2 = upd_state_write(out, (size_t)n1, MY, &a, out2, sizeof out2);
        CHECK(n1 >= 0 && n2 >= 0, "written");
        upd_state_parse(out2, (size_t)n2, MY, &r);
        CHECK(r.has_announced == a.has_announced && r.has_known == a.has_known &&
                  (!a.has_announced || !upd_version_cmp(&r.announced, &a.announced)) &&
                  (!a.has_known || (!upd_version_cmp(&r.known, &a.known) && r.known_seq == a.known_seq &&
                                    r.known_time == a.known_time)) &&
                  r.has_plain == a.has_plain && (!a.has_plain || !upd_version_cmp(&r.plain, &a.plain)),
              "round trip of this flavour's lines");
        CHECK(n2 >= n1 && !memcmp(out, out2, (size_t)n1), "the other flavour's lines copied unchanged and first");
        upd_state_parse(out2, (size_t)n2, OTHER, &r);
        CHECK(r.has_announced && !upd_version_cmp(&r.announced, &b.announced) && r.has_known == b.has_known && !r.has_plain,
              "the other flavour's lines read back");
        /* this flavour writes again: its old lines go, the other's stay */
        char out3[UPD_STATE_MAX + 1];
        UpdFlavourState c;
        memset(&c, 0, sizeof c);
        int n3 = upd_state_write(out2, (size_t)n2, MY, &c, out3, sizeof out3);
        CHECK(n3 == n1 && !memcmp(out3, out, (size_t)n1), "an empty state removes only this flavour's lines");
    }
    /* a damaged file: nothing announced, nothing known */
    static const char *const bad[] = {
        "sarecomp3ds announced 0.3\n", "sarecomp3ds announced 0.3.1 x\n", "sarecomp3ds known 0.3.1 4\n",
        "sarecomp3ds known 0.3.1 0 5\n", "sarecomp3ds known 0.3.1 4 -5\n", "sarecomp3ds known 0.3.1 4 99999999999999999999\n",
        "sarecomp3ds  announced 0.3.1\n", "sarecomp3ds-3d announced 0.3.1\nsarecomp3ds-3d known 0.3.1 4 5\n",
        "\xEF\xBB\xBFsarecomp3ds announced 0.3.1\n", "sarecomp3dsannounced 0.3.1\n", "sarecomp3ds plain\n",
        "sarecomp3ds plain 0.3\n", "sarecomp3ds plain 0.3.1 x\n", "sarecomp3ds plain 00.3.1\n", "sarecomp3ds PLAIN 0.3.1\n",
        "sarecomp3ds plain -\n", "sarecomp3ds-3d plain 0.3.1\n"};
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        const char *s = bad[i];
        if (MY == UPD_FL_3D && strstr(s, "sarecomp3ds-3d"))
            continue;
        upd_state_parse(s, strlen(s), MY, &r);
        CHECK(!r.has_announced && !r.has_known && !r.has_plain, "damaged line %zu read", i);
    }
    /* word for word: this flavour's three lines */
    memset(&a, 0, sizeof a);
    a.has_announced = a.has_known = a.has_plain = 1;
    a.announced = a.known = V(0, 5, 1);
    a.known_seq = 4;
    a.known_time = 1766480000ull;
    a.plain = V(0, 5, 0);
    CHECK(upd_state_write(NULL, 0, UPD_FL_NORMAL, &a, out, sizeof out) > 0 &&
              !strcmp(out, "sarecomp3ds announced 0.5.1\nsarecomp3ds known 0.5.1 4 1766480000\nsarecomp3ds plain 0.5.0\n"),
          "update.txt: %s", out);
    upd_state_parse("garbage\nsarecomp3ds announced 0.3.1", 35, UPD_FL_NORMAL, &r);
    CHECK(r.has_announced && !upd_version_cmp(&r.announced, &(UpdVersion){{0, 3, 1}}), "a last line without newline");
    /* a full output buffer */
    memset(&a, 0, sizeof a);
    a.has_announced = a.has_known = 1;
    a.known_seq = 1;
    CHECK(upd_state_write(NULL, 0, MY, &a, out, 10) == -1 && out[0] == 0, "a short buffer");
    CHECK(upd_state_write(NULL, 0, 7, &a, out, sizeof out) == -1, "a flavour that does not exist");
}

/* ---- 7. the texts ---- */
static void check_texts(void)
{
    /* pinned word for word */
    static const char *const pin[UPD_T_COUNT] = {
        "A new version is out",
        "%g %v is out. You have %i.",
        "To get it, open the project's page on GitHub (EthanB100/SARecomp3DS), go to Releases and pick %t. Scan its "
        "QR code with FBI (Remote Install, Scan QR Code), or copy the file to your SD card and install it with FBI. "
        "Your save and settings stay as they are.",
        "This page shows once for each new version. The Menu (hold SELECT) shows a reminder.",
        "OK",
        "What's new",
        "What's new in %v",
        "Version %v is out: see the Menu",
        "%g %v is out (you have %i). See Releases on the project's GitHub page.",
        "Check for updates",
        "At each start the game asks GitHub for one small file that says whether a newer version is out. Nothing "
        "about you, your console or your game is sent. A new version is downloaded only when you choose Update now. "
        "Off: the game never connects to the internet. Applies at the next start.",
        "Check now",
        "A asks GitHub now whether a newer version is out, as at a start. Nothing about you, your console or your "
        "game is sent.",
        "Checking...",
        "Check for updates is Off: the game does not connect to the internet. Turn it On to check.",
    };
    static const char *const last[UPD_R_COUNT] = {
        "Last check: still waiting for an answer.",
        "Last check: you have the newest version (%i).",
        "Last check: version %v is out. The Menu's first page has it.",
        "Last check: skipped, the console was not online.",
        "Last check: no answer (no internet on this network, or GitHub did not answer in time).",
        "Last check: GitHub was busy; Check now or the next start asks again.",
        "Last check: the answer could not be read (a Wi-Fi sign-in page?).",
        "Last check: GitHub sent an older notice; Check now or the next start asks again.",
        "Last check: the game could not start the check (error %x).",
        "Last check: none this session (Check for updates was Off).",
        "This build does not check for updates.",
    };
    for (int t = 0; t < UPD_T_COUNT; t++)
        CHECK(upd_text_template((UpdText)t) && !strcmp(upd_text_template((UpdText)t), pin[t]), "text %d pinned", t);
    for (int r = 0; r < UPD_R_COUNT; r++)
        CHECK(upd_last_check_template((UpdResult)r) && !strcmp(upd_last_check_template((UpdResult)r), last[r]),
              "last-check line %d pinned", r);
    CHECK(upd_text_template(UPD_T_COUNT) == NULL && upd_last_check_template(UPD_R_COUNT) == NULL, "out of range");
    /* a "Last check" line shows the result of the start's check or of a Check now, whichever came last (both write
     * the one result): no line may say which of the two it was */
    for (int r = 0; r < UPD_R_COUNT; r++) {
        const char *t = upd_last_check_template((UpdResult)r);
        CHECK(t && !strstr(t, "started") && !strstr(t, "this start") && !strstr(t, "at the start") &&
                  !strstr(t, "at start"),
              "last-check line %d says which check it was: %s", r, t ? t : "(none)");
    }

    /* U3: the status line's note when the check ended without an answer it could use: one sentence per reason, word
     * for word; none for the other results (never for Off); each fits the status line (63 bytes) at the widest */
    static const char *const fail[UPD_R_COUNT] = {
        [UPD_R_OFFLINE] = "Could not check for updates. No wireless connection.",
        [UPD_R_NO_ANSWER] = "Could not check for updates. No internet, or no answer.",
        [UPD_R_BUSY] = "Could not check for updates. GitHub was busy.",
        [UPD_R_UNREADABLE] = "Could not check for updates. The answer was unreadable.",
        [UPD_R_STALE] = "Could not check for updates. GitHub sent an old notice.",
        [UPD_R_ERROR] = "Could not check for updates (error %x).",
    };
    for (int r = 0; r <= UPD_R_COUNT; r++) {
        const char *t = upd_fail_note_template((UpdResult)r);
        if (r < UPD_R_COUNT && fail[r])
            CHECK(t && !strcmp(t, fail[r]), "failure note %d pinned: %s", r, t ? t : "(none)");
        else
            CHECK(t == NULL, "result %d has no failure note", r);
        char nb[UPD_TEXT_MAX];
        UpdTextArgs w = {V(999, 999, 999), V(999, 999, 999), UPD_FL_3D, 0xFFFFFFFFu};
        int k = upd_fail_note_text((UpdResult)r, &w, nb, sizeof nb);
        CHECK(t ? k > 0 && k <= 63 && !strchr(nb, '%') : k == -1 && nb[0] == 0, "failure note %d: %d bytes", r, k);
    }
    CHECK(upd_fail_note_template(UPD_R_OFF) == NULL && upd_fail_note_template(UPD_R_CURRENT) == NULL &&
              upd_fail_note_template(UPD_R_NEWER) == NULL && upd_fail_note_template(UPD_R_NONE) == NULL,
          "no failure note for Off, up to date, newer, or a check still running");
    {
        char nb[UPD_TEXT_MAX];
        UpdTextArgs w = {V(0, 3, 1), V(0, 3, 0), UPD_FL_NORMAL, 0xD8E06406u};
        upd_fail_note_text(UPD_R_ERROR, &w, nb, sizeof nb);
        CHECK(!strcmp(nb, "Could not check for updates (error D8E06406)."), "error note: %s", nb);
    }

    char out[UPD_TEXT_MAX];
    UpdTextArgs a = {V(0, 3, 1), V(0, 3, 0), UPD_FL_NORMAL, 0};
    upd_text(UPD_T_PAGE_P1, &a, out, sizeof out);
    CHECK(!strcmp(out, "Sonic Adventure 0.3.1 is out. You have 0.3.0."), "P1: %s", out);
    a.flavour = UPD_FL_3D;
    upd_text(UPD_T_PAGE_P1, &a, out, sizeof out);
    CHECK(!strcmp(out, "Sonic Adventure 3D 0.3.1 is out. You have 0.3.0."), "P1 3D: %s", out);
    upd_text(UPD_T_PAGE_P2, &a, out, sizeof out);
    CHECK(strstr(out, "pick v0.3.1-3d. Scan") != NULL, "P2 3D tag: %s", out);
    a.flavour = UPD_FL_NORMAL;
    upd_text(UPD_T_PAGE_P2, &a, out, sizeof out);
    CHECK(strstr(out, "pick v0.3.1. Scan") != NULL, "P2 tag: %s", out);
    upd_text(UPD_T_MENU_LINE, &a, out, sizeof out);
    CHECK(!strcmp(out, "Sonic Adventure 0.3.1 is out (you have 0.3.0). See Releases on the project's GitHub page."),
          "Menu line: %s", out);
    upd_text(UPD_T_NOTE, &a, out, sizeof out);
    CHECK(!strcmp(out, "Version 0.3.1 is out: see the Menu"), "note: %s", out);
    a.err = 0xD8E06406u;
    upd_last_check_text(UPD_R_ERROR, &a, out, sizeof out);
    CHECK(!strcmp(out, "Last check: the game could not start the check (error D8E06406)."), "error: %s", out);
    upd_last_check_text(UPD_R_CURRENT, &a, out, sizeof out);
    CHECK(!strcmp(out, "Last check: you have the newest version (0.3.0)."), "current: %s", out);
    /* every text fits at 999.999.999, both flavours; a buffer one too short gives -1 and "" */
    int longest = 0;
    for (int fl = 0; fl < UPD_FL_COUNT; fl++) {
        UpdTextArgs w = {V(999, 999, 999), V(999, 999, 999), fl, 0xFFFFFFFFu};
        for (int t = 0; t < UPD_T_COUNT + UPD_R_COUNT; t++) {
            int n = t < UPD_T_COUNT ? upd_text((UpdText)t, &w, out, sizeof out)
                                    : upd_last_check_text((UpdResult)(t - UPD_T_COUNT), &w, out, sizeof out);
            CHECK(n > 0 && (size_t)n == strlen(out) && n < UPD_TEXT_MAX, "text %d flavour %d fits (%d)", t, fl, n);
            CHECK(strchr(out, '%') == NULL, "text %d: a %% left", t);
            if (n > longest)
                longest = n;
            char small[UPD_TEXT_MAX];
            int m = t < UPD_T_COUNT ? upd_text((UpdText)t, &w, small, (size_t)n)
                                    : upd_last_check_text((UpdResult)(t - UPD_T_COUNT), &w, small, (size_t)n);
            CHECK(m == -1 && small[0] == 0, "text %d in %d bytes", t, n);
        }
    }
    printf("texts: the longest is %d of %d bytes\n", longest, UPD_TEXT_MAX);
}

/* ---- 8. junk through every reader ---- */
static void check_junk(int iters)
{
    UpdManifest m;
    UpdFlavourState st;
    char *file = malloc(4200);
    char body[2048];
    make_body(body, sizeof body, "release", 3, "0.3.1", "0.3.2", "note x\n");
    size_t gn = make_file(body, 0, 1, file, 4200);
    size_t reached_body = 0;
    for (int i = 0; i < iters; i++) {
        size_t len;
        char *p;
        int mode = (int)(rnd() % 4);
        if (mode == 0) { /* random bytes, mostly printable */
            len = rnd() % 4200;
            p = malloc(len ? len : 1);
            for (size_t k = 0; k < len; k++)
                p[k] = (rnd() % 8) ? (char)(0x20 + rnd() % 95) : (rnd() % 3 ? '\n' : (char)rnd());
        } else { /* the good file with mutations */
            len = gn;
            p = malloc(4200 + 64);
            memcpy(p, file, gn);
            int muts = 1 + (int)(rnd() % 6);
            for (int k = 0; k < muts; k++) {
                size_t at = len ? rnd() % len : 0;
                switch (rnd() % 5) {
                case 0: p[at] = (char)rnd(); break;
                case 1: p[at] = " \n.0123456789eksqg"[rnd() % 18]; break;
                case 2: if (len < 4200) { memmove(p + at + 1, p + at, len - at); p[at] = (char)(0x20 + rnd() % 95); len++; } break;
                case 3: if (len) { memmove(p + at, p + at + 1, len - at - 1); len--; } break;
                case 4: len = at; break;
                }
            }
            char *q = malloc(len ? len : 1); /* exactly len */
            memcpy(q, p, len);
            free(p);
            p = q;
        }
        size_t sl;
        int key;
        uint8_t sig[64];
        (void)upd_split(p, len, &sl, &key, sig);
        (void)read_exact(p, len, &g_keys, UPD_CH_RELEASE, MYNAME, &m);
        (void)upd_parse_body(p, len, UPD_CH_RELEASE, MYNAME, &m);
        upd_state_parse(p, len, MY, &st);
        char out[UPD_STATE_MAX + 1];
        (void)upd_state_write(p, len, MY, &st, out, sizeof out);
        /* re-signed: the grammar after the signature sees the mutated body */
        if (mode && upd_split(p, len, &sl, &key, sig) == UPD_READ_OK) {
            char *f2 = malloc(sl + 95);
            uint8_t s2[64];
            char b64[89];
            sign(0, (const uint8_t *)p, sl, s2);
            b64_enc64(s2, b64);
            memcpy(f2, p, sl);
            memcpy(f2 + sl, "sig k1 ", 7);
            memcpy(f2 + sl + 7, b64, 88);
            UpdReadErr e = read_exact(f2, sl + 95, &g_keys, UPD_CH_RELEASE, MYNAME, &m);
            if (e != UPD_READ_KEY && e != UPD_READ_SIG)
                reached_body++;
            free(f2);
        }
        free(p);
    }
    free(file);
    printf("junk: %d inputs, %zu re-signed ones reached the grammar\n", iters, reached_body);
    CHECK(reached_body > (size_t)iters / 20, "too few inputs reached the grammar (%zu)", reached_body);
}

/* ---- 2b. RFC 8032's test vectors 1 to 3 (section 7.1) ---- */
static void hex2(const char *h, uint8_t *o, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        unsigned v = 0;
        sscanf(h + 2 * i, "%2x", &v);
        o[i] = (uint8_t)v;
    }
}

static void check_rfc8032(void)
{
    static const char *const pk[3] = {"d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a",
                                      "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c",
                                      "fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025"};
    static const char *const sg[3] = {
        "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595"
        "bbe24655141438e7a100b",
        "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e458f3613d0f11d8c387b2eaeb43"
        "02aeeb00d291612bb0c00",
        "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac18ff9b538d16f290ae67f760984dc6594a7c15e9716"
        "ed28dc027beceea1ec40a"};
    static const char *const ms[3] = {"", "72", "af82"};
    for (int t = 0; t < 3; t++) {
        uint8_t p[32], sig[64], m[2] = {0}, set;
        size_t n = strlen(ms[t]) / 2;
        CHECK(upd_key_from_hex(pk[t], p, &set) && set, "RFC 8032 key %d", t + 1);
        hex2(sg[t], sig, 64);
        hex2(ms[t], m, n);
        CHECK(upd_sig_check(p, sig, m, n), "RFC 8032 vector %d does not verify", t + 1);
        int taken = 0;
        for (int b = 0; b < 64 * 8; b++) {
            sig[b / 8] ^= (uint8_t)(1 << (b % 8));
            taken += upd_sig_check(p, sig, m, n);
            sig[b / 8] ^= (uint8_t)(1 << (b % 8));
        }
        for (size_t b = 0; b < n * 8; b++) {
            m[b / 8] ^= (uint8_t)(1 << (b % 8));
            taken += upd_sig_check(p, sig, m, n);
            m[b / 8] ^= (uint8_t)(1 << (b % 8));
        }
        for (int b = 0; b < 32 * 8; b += 7) {
            p[b / 8] ^= (uint8_t)(1 << (b % 8));
            taken += upd_sig_check(p, sig, m, n);
            p[b / 8] ^= (uint8_t)(1 << (b % 8));
        }
        CHECK(taken == 0, "RFC 8032 vector %d: %d changed bits taken", t + 1, taken);
    }
}

/* the longer list: "note" lines, by the points' rules at their own bounds */
static void check_notes(void)
{
    static char body[8192], file[8192 + 256], ext[6000];
    const char *name = MYNAME, *other = upd_flavour_name(OTHER);
    UpdManifest m;
    size_t n, o = 0;

    make_body(body, sizeof body, "release", 7, "0.5.2", "0.5.2", NULL);
    CHECK(upd_parse_body(body, strlen(body), UPD_CH_RELEASE, name, &m) == UPD_READ_OK && m.nnotes == 0, "no notes");

    /* the own notes in order, before, between and after the points; the other game's ignored */
    snprintf(ext, sizeof ext, "note %s First, before the points\npoint %s One\nnote %s Not this one\nnote %s Second\npoint %s Two\nnote %s Third\n",
             name, name, other, name, name, name);
    make_body(body, sizeof body, "release", 7, "0.5.2", "0.5.2", ext);
    n = make_file(body, 0, 1, file, sizeof file);
    CHECK(read_exact(file, n, &g_keys, UPD_CH_RELEASE, name, &m) == UPD_READ_OK && m.nnotes == 3 &&
              !strcmp(m.note[0], "First, before the points") && !strcmp(m.note[1], "Second") && !strcmp(m.note[2], "Third"),
          "own notes in order (%d)", m.nnotes);
    CHECK(m.npoints == 2 && !strcmp(m.point[0], "One") && !strcmp(m.point[1], "Two") && m.has_game && m.file.ok && m.seq == 7,
          "notes change nothing else");

    /* more than the list takes: the first UPD_NOTES_MAX, each of the longest length */
    char longest[UPD_NOTE_MAX + 2];
    memset(longest, 'n', sizeof longest);
    longest[UPD_NOTE_MAX] = 0;
    for (int i = 0; i < UPD_NOTES_MAX + 3; i++) o += (size_t)snprintf(ext + o, sizeof ext - o, "note %s %02d%s\n", name, i, longest + 2);
    make_body(body, sizeof body, "release", 7, "0.5.2", "0.5.2", ext);
    n = make_file(body, 0, 1, file, sizeof file);
    int right = 0;
    CHECK(read_exact(file, n, &g_keys, UPD_CH_RELEASE, name, &m) == UPD_READ_OK && m.nnotes == UPD_NOTES_MAX, "too many notes: %d kept", m.nnotes);
    for (int i = 0; i < m.nnotes; i++) right += atoi(m.note[i]) == i && strlen(m.note[i]) == UPD_NOTE_MAX;
    CHECK(right == UPD_NOTES_MAX && m.npoints == 0 && m.has_game && m.file.ok, "the longest list: %d of %d whole", right, UPD_NOTES_MAX);

    /* the length and the shape: one byte more, empty, a space at either end, another word or name: ignored */
    longest[UPD_NOTE_MAX] = 'n', longest[UPD_NOTE_MAX + 1] = 0;
    snprintf(ext, sizeof ext, "note %s %s\nnote %s\nnote %s \nnote %s  two\nnote %s end \nnote %sx y\nnote\nnote \nnotes %s z\nNote %s z\nnote %s ok\n",
             name, longest, name, name, name, name, name, name, name, name);
    make_body(body, sizeof body, "release", 7, "0.5.2", "0.5.2", ext);
    CHECK(upd_parse_body(body, strlen(body), UPD_CH_RELEASE, name, &m) == UPD_READ_OK && m.nnotes == 1 && !strcmp(m.note[0], "ok"),
          "the notes' length and shape: %d kept (%.20s)", m.nnotes, m.nnotes ? m.note[0] : "");
    static const char bad[] = {'\t', 0x01, 0x1B, 0x7F, (char)0x80, (char)0xE2, '\r'};
    for (size_t b = 0; b < sizeof bad; b++) {
        snprintf(ext, sizeof ext, "note %s A%cB\nnote %s fine\n", name, bad[b], name);
        make_body(body, sizeof body, "release", 7, "0.5.2", "0.5.2", ext);
        CHECK(upd_parse_body(body, strlen(body), UPD_CH_RELEASE, name, &m) == UPD_READ_OK && m.nnotes == 1 && !strcmp(m.note[0], "fine"),
              "byte %02X in a note: ignored (%d)", (unsigned char)bad[b], m.nnotes);
    }

    /* never in the way of a version: random notes, good and bad, anywhere in the body; everything but the notes is what
     * the notice says without them */
    for (int c = 0; c < 4000; c++) {
        UpdManifest plain, with;
        char *lines[10];
        static char b1[8192], b2[8192];
        int nl = 0;
        snprintf(ext, sizeof ext, "point %s One\npoint %s Theirs\npoint %s Two\n", name, other, name);
        make_body(b1, sizeof b1, "release", 7, "0.5.2", "0.5.3", ext);
        CHECK(upd_parse_body(b1, strlen(b1), UPD_CH_RELEASE, name, &plain) == UPD_READ_OK && plain.npoints == 2, "without notes");
        snprintf(ext, sizeof ext, "%s", b1);
        for (char *p = strtok(ext, "\n"); p && nl < 10; p = strtok(NULL, "\n")) lines[nl++] = p;
        o = 0;
        for (int i = 0; i < nl; i++) {
            o += (size_t)snprintf(b2 + o, sizeof b2 - o, "%s\n", lines[i]);
            for (unsigned k = i < nl - 1 ? rnd() % 4 : 0; k; k--) { /* after line 1, before "end" */
                o += (size_t)snprintf(b2 + o, sizeof b2 - o, "note%s%s ", rnd() % 8 ? " " : "", rnd() % 4 ? name : other);
                for (unsigned l = rnd() % 130; l; l--) b2[o++] = (char)(rnd() % 40 ? 32 + rnd() % 95 : 1 + rnd() % 9);
                b2[o++] = '\n';
                b2[o] = 0;
            }
        }
        const UpdReadErr e = upd_parse_body(b2, strlen(b2), UPD_CH_RELEASE, name, &with);
        int ends = 1;
        for (int i = 0; i < with.nnotes; i++)
            ends &= with.note[i][0] > ' ' && with.note[i][strlen(with.note[i]) - 1] > ' ' && strlen(with.note[i]) <= UPD_NOTE_MAX;
        with.nnotes = 0;
        memset(with.note, 0, sizeof with.note);
        CHECK(e == UPD_READ_OK && nl == 8 && ends && !memcmp(&with, &plain, sizeof with), "a notice with notes reads otherwise (%s):\n%s", upd_read_err_name(e), b2);
    }

    /* what refuses a notice refuses one with notes: seq or a game twice, more than 4,096 bytes */
    snprintf(ext, sizeof ext, "note %s x\nseq 8\n", name);
    make_body(body, sizeof body, "release", 7, "0.5.2", "0.5.2", ext);
    n = make_file(body, 0, 1, file, sizeof file);
    CHECK(read_exact(file, n, &g_keys, UPD_CH_RELEASE, name, &m) == UPD_READ_BODY && m.nnotes == 0, "seq twice with a note");
    o = 0;
    for (int i = 0; i < 32; i++) o += (size_t)snprintf(ext + o, sizeof ext - o, "note %s %.110s\n", other, longest);
    make_body(body, sizeof body, "release", 7, "0.5.2", "0.5.2", ext);
    n = make_file(body, 0, 1, file, sizeof file);
    CHECK(n > UPD_BODY_MAX && read_exact(file, n, &g_keys, UPD_CH_RELEASE, name, &m) == UPD_READ_SIZE, "too long a list (%zu bytes)", n);
}

/* ---- 9. the committed fixtures, signed by OpenSSL with the test key ---- */
static void check_fixtures(void)
{
    static const struct {
        const char *file;
        int seq;
        int v[3];
    } fx[] = {{"tests/update/fixture-current.txt", 10, {0, 3, 0}},
              {"tests/update/fixture-newer.txt", 11, {0, 3, 1}},
              {"tests/update/fixture-stale.txt", 2, {0, 3, 1}},
              {"tests/update/fixture-unknown-lines.txt", 12, {0, 3, 2}},
              {"tests/update/fixture-points.txt", 13, {0, 3, 3}},
              {"tests/update/fixture-notes.txt", 14, {0, 3, 4}}};
    UpdKeys tk;
    CHECK(upd_keys_from_hex(UPD_TEST_KEY, UPD_TEST_KEY_NONE, &tk) && tk.set[0] && !tk.set[1], "the test key");
    for (size_t i = 0; i < sizeof fx / sizeof *fx; i++) {
        static char buf[UPD_BODY_MAX + 16];
        FILE *f = fopen(fx[i].file, "rb");
        CHECK(f != NULL, "%s missing (run from the repository's root)", fx[i].file);
        if (!f)
            continue;
        size_t n = fread(buf, 1, sizeof buf, f);
        fclose(f);
        UpdManifest m;
        UpdReadErr e = read_exact(buf, n, &tk, UPD_CH_TEST, MYNAME, &m);
        UpdVersion want = V(fx[i].v[0], fx[i].v[1], fx[i].v[2]);
        CHECK(e == UPD_READ_OK && m.key == 1 && m.seq == fx[i].seq && m.has_game && !upd_version_cmp(&m.version, &want),
              "%s: %s, seq %d", fx[i].file, upd_read_err_name(e), (int)m.seq);
        CHECK(read_exact(buf, n, &tk, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_CHANNEL, "%s in a release app",
              fx[i].file);
        CHECK(read_exact(buf, n, &g_keys, UPD_CH_TEST, MYNAME, &m) == UPD_READ_SIG, "%s with other keys", fx[i].file);
        int taken = 0;
        for (size_t k = 0; k < n; k++)
            for (int b = 0; b < 8; b += 3) {
                buf[k] ^= (char)(1 << b);
                taken += read_exact(buf, n, &tk, UPD_CH_TEST, MYNAME, &m) == UPD_READ_OK;
                buf[k] ^= (char)(1 << b);
            }
        CHECK(taken == 0, "%s: %d changed bits taken", fx[i].file, taken);
        /* the points, as update_manifest.py wrote them (FIXTURES_NEWS): each game reads only its own */
        read_exact(buf, n, &tk, UPD_CH_TEST, MYNAME, &m);
        if (strstr(fx[i].file, "points"))
            CHECK(MY == UPD_FL_NORMAL ? m.npoints == 3 && !strcmp(m.point[0], "A faster update download") &&
                                            !strcmp(m.point[2], "Settings > Game > Check now")
                                      : m.npoints == 2 && !strcmp(m.point[1], "Shown only in the 3D game"),
                  "%s: the points (%d)", fx[i].file, m.npoints);
        else if (strstr(fx[i].file, "notes")) {
            CHECK(MY == UPD_FL_NORMAL ? m.npoints == 4 && m.nnotes == UPD_NOTES_MAX && strlen(m.note[0]) == UPD_NOTE_MAX &&
                                            !strcmp(m.note[2], "A short one") && strlen(m.note[11]) == UPD_NOTE_MAX
                                      : m.npoints == 0 && m.nnotes == 1 && !strcmp(m.note[0], "The 3D game's own note"),
                  "%s: the points and notes (%d, %d)", fx[i].file, m.npoints, m.nnotes);
            continue;
        } else
            CHECK(m.npoints == 0, "%s: no points", fx[i].file);
        CHECK(m.nnotes == 0, "%s: no notes", fx[i].file);
    }
}

/* ---- 10. faults of earlier versions of the check: each case failed before its repair ---- */

/* a text into a heap buffer of exactly its size and of one byte less (the sanitisers see a write past either) */
static void exact_text(int t, const UpdTextArgs *w, int want)
{
    char *b = malloc((size_t)want + 1);
    int n = t < UPD_T_COUNT ? upd_text((UpdText)t, w, b, (size_t)want + 1)
                            : upd_last_check_text((UpdResult)(t - UPD_T_COUNT), w, b, (size_t)want + 1);
    CHECK(n == want && (int)strlen(b) == want, "text %d in exactly %d bytes", t, want + 1);
    free(b);
    b = malloc((size_t)want);
    n = t < UPD_T_COUNT ? upd_text((UpdText)t, w, b, (size_t)want)
                        : upd_last_check_text((UpdResult)(t - UPD_T_COUNT), w, b, (size_t)want);
    CHECK(n == -1 && b[0] == 0, "text %d in one byte less", t);
    free(b);
    if (want < 2)
        return;
    b = malloc((size_t)want - 1); /* a bound one byte too wide writes past this one */
    n = t < UPD_T_COUNT ? upd_text((UpdText)t, w, b, (size_t)want - 1)
                        : upd_last_check_text((UpdResult)(t - UPD_T_COUNT), w, b, (size_t)want - 1);
    CHECK(n == -1 && b[0] == 0, "text %d in two bytes less", t);
    free(b);
}

static void check_review_repairs(void)
{
    /* the version: one source (version.h makes the text from the numbers) */
    {
        char s[32];
        snprintf(s, sizeof s, "%d.%d.%d", SA_VERSION_MAJOR, SA_VERSION_MINOR, SA_VERSION_PATCH);
        CHECK(!strcmp(s, SA_VERSION), "SA_VERSION %s is not the numbers %s", SA_VERSION, s);
        char mk[48];
        snprintf(mk, sizeof mk, "sarecomp3ds version %s", s);
        CHECK(!strcmp(mk, SA_VERSION_MARKER), "SA_VERSION_MARKER %s", SA_VERSION_MARKER);
        UpdVersion v;
        CHECK(vstr_parse(SA_VERSION, &v) && v.p[0] == SA_VERSION_MAJOR && v.p[1] == SA_VERSION_MINOR &&
                  v.p[2] == SA_VERSION_PATCH,
              "SA_VERSION parses to its numbers");
    }
    /* a refused version leaves the result untouched (update_test_version typos) */
    {
        static const char *const half[] = {"1.02.3", "0.1.0000", "10.20.0300", "1.1000.0", "9.01.0", "2.5.", "1.2.3456",
                                           "1.2.3.4", "1.2"};
        for (size_t i = 0; i < sizeof half / sizeof *half; i++) {
            UpdVersion v = V(7, 7, 7);
            CHECK(!vstr_parse(half[i], &v) && v.p[0] == 7 && v.p[1] == 7 && v.p[2] == 7, "%s half-applied: %u.%u.%u",
                  half[i], v.p[0], v.p[1], v.p[2]);
        }
    }
    /* weak keys: never "set", and upd_sig_check refuses them whatever the flag says */
    {
        uint8_t k[32], set = 9, sig[64] = {1}, msg[3] = {'a', 'b', 'c'};
        CHECK(upd_key_from_hex("0100000000000000000000000000000000000000000000000000000000000000", k, &set) && set == 0,
              "the neutral point 01 00..00 counted as a key");
        CHECK(upd_key_from_hex("0200000000000000000000000000000000000000000000000000000000000000", k, &set) && set == 1,
              "02 00..00 parses as set");
        uint8_t z[32] = {0}, one[32] = {1};
        for (size_t l = 0; l < sizeof msg; l++) {
            CHECK(!upd_sig_check(z, sig, msg, l), "the all-zero key verified a fixed signature");
            CHECK(!upd_sig_check(one, sig, msg, l), "the key 01 00..00 verified a fixed signature");
        }
        CHECK(upd_key_weak(z) && upd_key_weak(one) && !upd_key_weak(g_keys.key[0]), "upd_key_weak");
        /* a bad low hex digit, at the first and the last byte */
        CHECK(!upd_key_from_hex("0g112233445566778899aabbccddeeffFFEEDDCCBBAA99887766554433221100", k, &set),
              "a bad low digit at byte 0");
        CHECK(!upd_key_from_hex("00112233445566778899aabbccddeeffFFEEDDCCBBAA9988776655443322110z", k, &set),
              "a bad low digit at byte 31");
    }
    /* correctly signed bodies with a tab, a 0x7F, and a line that only begins with "end" */
    {
        char body[1024], file[2048];
        UpdManifest m;
        static const char *const bytes[] = {"note a\ttab\n", "note a \x7F byte\n"};
        for (int i = 0; i < 2; i++) {
            make_body(body, sizeof body, "release", 3, "0.3.1", "0.3.2", bytes[i]);
            size_t n = make_file(body, 0, 1, file, sizeof file);
            CHECK(read_exact(file, n, &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_BYTES, "a signed body with %s",
                  i ? "0x7F" : "a tab");
        }
        make_body(body, sizeof body, "release", 3, "0.3.1", "0.3.2", "endless\n");
        size_t n = make_file(body, 0, 1, file, sizeof file);
        CHECK(read_exact(file, n, &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_OK && m.seq == 3,
              "a line 'endless' before end (an unknown kind, ignored)");
        /* the only end-like line is "endless": no signed part */
        snprintf(body, sizeof body, "sarecomp3ds-update 1 release\nseq 3\nendless\n");
        n = make_file(body, 0, 1, file, sizeof file);
        CHECK(read_exact(file, n, &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_LAYOUT, "'endless' taken as end");
        snprintf(body, sizeof body, "sarecomp3ds-update 1 release\nseq 3\nend \n");
        n = make_file(body, 0, 1, file, sizeof file);
        CHECK(read_exact(file, n, &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_LAYOUT, "'end ' taken as end");
    }
    /* damaged lines of this flavour's own name (both flavours' runs) */
    {
        static const char *const tail[] = {" announced 0.3", " announced 0.3.1 x", " known 0.3.1 4", " known 0.3.1 0 5",
                                           " known 0.3.1 4 -5", " known 0.3.1 4 99999999999999999999",
                                           "  announced 0.3.1", " announced 0.03.1", " known 0.3.1 04 5"};
        for (size_t i = 0; i < sizeof tail / sizeof *tail; i++) {
            char s[96];
            UpdFlavourState r;
            snprintf(s, sizeof s, "%s%s\n", MYNAME, tail[i]);
            upd_state_parse(s, strlen(s), MY, &r);
            CHECK(!r.has_announced && !r.has_known, "damaged own line %s read", s);
        }
    }
    /* update.txt: the other flavour's lines leave no room: this flavour's own lines are written alone */
    {
        char old[UPD_STATE_MAX], out[UPD_STATE_MAX];
        size_t n = 0;
        while (n + 40 < UPD_STATE_MAX - 20) {
            int k = snprintf(old + n, sizeof old - n, "%s announced 0.2.%zu\n", upd_flavour_name(OTHER), n % 1000);
            n += (size_t)k;
        }
        UpdFlavourState a, r;
        memset(&a, 0, sizeof a);
        a.has_announced = 1;
        a.announced = V(0, 3, 1);
        a.has_known = 1;
        a.known = V(0, 3, 1);
        a.known_seq = 2147483647;
        a.known_time = 18446744073709551615ull;
        int w = upd_state_write(old, n, MY, &a, out, sizeof out);
        CHECK(w > 0, "an OK lost for good: upd_state_write %d with %zu bytes of the other game's lines", w, n);
        upd_state_parse(out, w > 0 ? (size_t)w : 0, MY, &r);
        CHECK(r.has_announced && !upd_version_cmp(&r.announced, &a.announced) && r.has_known, "own lines read back");
        /* the exact-size buffer and one byte less, on the heap */
        int need = upd_state_write(NULL, 0, MY, &a, out, sizeof out);
        char *b = malloc((size_t)need + 1);
        CHECK(upd_state_write(NULL, 0, MY, &a, b, (size_t)need + 1) == need, "state in exactly %d bytes", need + 1);
        free(b);
        b = malloc((size_t)need);
        CHECK(upd_state_write(NULL, 0, MY, &a, b, (size_t)need) == -1 && b[0] == 0, "state in one byte less");
        free(b);
        b = malloc((size_t)need - 1);
        CHECK(upd_state_write(NULL, 0, MY, &a, b, (size_t)need - 1) == -1 && b[0] == 0, "state in two bytes less");
        free(b);
    }
    /* every text, both flavours, at its widest: in exactly its size and in one byte less, on the heap */
    {
        char out[UPD_TEXT_MAX];
        for (int fl = 0; fl < UPD_FL_COUNT; fl++) {
            UpdTextArgs w = {V(999, 999, 999), V(999, 999, 999), fl, 0xFFFFFFFFu};
            for (int t = 0; t < UPD_T_COUNT + UPD_R_COUNT; t++) {
                int n = t < UPD_T_COUNT ? upd_text((UpdText)t, &w, out, sizeof out)
                                        : upd_last_check_text((UpdResult)(t - UPD_T_COUNT), &w, out, sizeof out);
                if (n > 0)
                    exact_text(t, &w, n);
            }
        }
    }
}


/* ---- 10. the second step: download and install (update_dl.c) ---- */
static void hex32(const char *h, uint8_t out[32])
{
    CHECK(upd_dl_sha_parse(h, strlen(h), out), "hex %s", h);
}

static void check_sha256(void)
{
    static const struct {
        const char *msg, *hex;
    } v[] = {
        {"", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"},
        {"abc", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"},
        {"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq",
         "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"},
        {"abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmnoijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopq"
         "rstu",
         "cf5b16a778af8380036ce59e7b0492370b249b11e8f07a51afac45037afee9d1"},
    };
    for (size_t i = 0; i < sizeof v / sizeof v[0]; i++) {
        uint8_t want[32], got[32];
        hex32(v[i].hex, want);
        UpdSha256 s;
        upd_sha256_init(&s);
        upd_sha256_add(&s, v[i].msg, strlen(v[i].msg));
        upd_sha256_end(&s, got);
        CHECK(!memcmp(got, want, 32), "sha256 example %d", (int)i);
    }
    /* a million 'a' (FIPS 180-2 appendix B.3), in pieces of random sizes; and every length 0..200 one piece against
     * byte by byte */
    static char buf[1000];
    memset(buf, 'a', sizeof buf);
    uint8_t want[32], got[32];
    hex32("cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0", want);
    UpdSha256 s;
    upd_sha256_init(&s);
    for (size_t left = 1000000; left;) {
        size_t k = 1 + (size_t)(rnd() % 997);
        if (k > left)
            k = left;
        upd_sha256_add(&s, buf, k);
        left -= k;
    }
    upd_sha256_end(&s, got);
    CHECK(!memcmp(got, want, 32), "sha256 of a million 'a' in random pieces");
    for (int n = 0; n <= 200; n++) {
        uint8_t m[200], a[32], b[32];
        for (int i = 0; i < n; i++)
            m[i] = (uint8_t)rnd();
        UpdSha256 x, y;
        upd_sha256_init(&x);
        upd_sha256_add(&x, m, (size_t)n);
        upd_sha256_end(&x, a);
        upd_sha256_init(&y);
        for (int i = 0; i < n; i++)
            upd_sha256_add(&y, m + i, 1);
        upd_sha256_end(&y, b);
        CHECK(!memcmp(a, b, 32), "sha256 length %d: one piece = byte by byte", n);
    }
}

static void check_file_fields(void)
{
    char body[2048], file[4096 + 256];
    UpdManifest m;
    size_t n;
    make_body(body, sizeof body, "release", 3, "0.3.1", "0.3.2", NULL);
    n = make_file(body, 0, 1, file, sizeof file);
    CHECK(read_exact(file, n, &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_OK && m.file.ok, "the file fields");
    uint8_t sha[32];
    hex32("4c3dbaf95feb753c6357159b6a8367b79136165a3fa0f62d6e40aae91a65cba1", sha);
    CHECK(m.file.size == 37650000 && !memcmp(m.file.sha, sha, 32) && !strcmp(m.file.path, "v0.3.1/sarecomp3ds.cia"),
          "file: %u %s", (unsigned)m.file.size, m.file.path);
    /* own lines with no or bad file fields: read for the version, no file */
    static const char *const bad[] = {
        "",                                                                                   /* no fields */
        " 37650000",                                                                          /* size only */
        " 37650000 4c3dbaf95feb753c6357159b6a8367b79136165a3fa0f62d6e40aae91a65cba1",        /* no path */
        " 037650000 4c3dbaf95feb753c6357159b6a8367b79136165a3fa0f62d6e40aae91a65cba1 v/x.cia", /* leading zero */
        " 0 4c3dbaf95feb753c6357159b6a8367b79136165a3fa0f62d6e40aae91a65cba1 v/x.cia",
        " 536870913 4c3dbaf95feb753c6357159b6a8367b79136165a3fa0f62d6e40aae91a65cba1 v/x.cia", /* over the limit */
        " 37650000 4c3dbaf95feb753c6357159b6a8367b79136165a3fa0f62d6e40aae91a65cba v/x.cia",   /* 63 digits */
        " 37650000 4c3dbaf95feb753c6357159b6a8367b79136165a3fa0f62d6e40aae91a65cbag v/x.cia",  /* not hex */
        " 37650000 4c3dbaf95feb753c6357159b6a8367b79136165a3fa0f62d6e40aae91a65cba1 ../x.cia",
        " 37650000 4c3dbaf95feb753c6357159b6a8367b79136165a3fa0f62d6e40aae91a65cba1 v/w/x.cia",
        " 37650000 4c3dbaf95feb753c6357159b6a8367b79136165a3fa0f62d6e40aae91a65cba1 v/x.3dsx",
        " 37650000 4c3dbaf95feb753c6357159b6a8367b79136165a3fa0f62d6e40aae91a65cba1 x.cia",
        " 37650000 4c3dbaf95feb753c6357159b6a8367b79136165a3fa0f62d6e40aae91a65cba1 /v/x.cia",
        " 37650000 4c3dbaf95feb753c6357159b6a8367b79136165a3fa0f62d6e40aae91a65cba1 v/x%20.cia",
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        char extra[300];
        snprintf(extra, sizeof extra, "game %s 0.4.0%s\n", MYNAME, bad[i]);
        snprintf(body, sizeof body, "sarecomp3ds-update 1 release\nseq 4\n%send\n", extra);
        n = make_file(body, 0, 1, file, sizeof file);
        CHECK(read_exact(file, n, &g_keys, UPD_CH_RELEASE, MYNAME, &m) == UPD_READ_OK && m.has_game &&
                  !upd_version_cmp(&m.version, &(UpdVersion){{0, 4, 0}}) && !m.file.ok,
              "bad file fields %d: read for the version, no file", (int)i);
    }
}

static void check_paths_and_redirects(void)
{
    static const struct {
        const char *p;
        int ok;
    } paths[] = {
        {"v0.3.0/sarecomp3ds.cia", 1}, {"v0.3.0-3d/sarecomp3ds-3d.cia", 1}, {"a/b.cia", 1}, {"v_1/A-b.cia", 1},
        {"v0.3.0/.cia", 0}, {".v/x.cia", 0}, {"v/.x.cia", 0}, {"v/x.cia/", 0}, {"v//x.cia", 0}, {"/x.cia", 0},
        {"v/x.CIA", 0}, {"v/x cia.cia", 0}, {"v\\x.cia", 0}, {"v/x?.cia", 0}, {"v/x.cia?x=1", 0}, {"", 0},
        {"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa/x.cia", 0}, /* a part of 64 */
    };
    for (size_t i = 0; i < sizeof paths / sizeof paths[0]; i++)
        CHECK(upd_dl_path_ok(paths[i].p, strlen(paths[i].p)) == paths[i].ok, "path %s", paths[i].p);

    UpdFile f;
    memset(&f, 0, sizeof f);
    f.ok = 1;
    f.size = 100;
    snprintf(f.path, sizeof f.path, "v0.3.1/sarecomp3ds.cia");
    char url[UPD_DL_URL_MAX + 1];
    CHECK(upd_dl_url(UPD_DOWNLOAD_PREFIX, &f, url, sizeof url) > 0 &&
              !strcmp(url, "https://github.com/EthanB100/SARecomp3DS/releases/download/v0.3.1/sarecomp3ds.cia"),
          "url %s", url);
    CHECK(upd_dl_url(UPD_DOWNLOAD_PREFIX, &f, url, 20) == -1 && url[0] == 0, "url in a short buffer");
    snprintf(f.path, sizeof f.path, "../x.cia");
    CHECK(upd_dl_url(UPD_DOWNLOAD_PREFIX, &f, url, sizeof url) == -1, "a bad path makes no url");
    f.ok = 0;
    snprintf(f.path, sizeof f.path, "v/x.cia");
    CHECK(upd_dl_url(UPD_DOWNLOAD_PREFIX, &f, url, sizeof url) == -1, "no file, no url");
    /* the prefix is the release's own: https on github.com, the repository's releases */
    CHECK(upd_dl_redirect_ok(UPD_DOWNLOAD_PREFIX "v/x.cia", NULL), "the prefix passes its own redirect rule");

    static const struct {
        const char *u;
        int ok;
    } red[] = {
        {"https://github.com/EthanB100/SARecomp3DS/releases/download/v0.3.0/sarecomp3ds.cia", 1},
        {"https://release-assets.githubusercontent.com/github-production-release-asset/1?sp=r&sv=2018&se=2026-12-08", 1},
        {"https://objects.githubusercontent.com/x", 1},
        {"https://a-b.c.githubusercontent.com/x", 1},
        {"http://github.com/x", 0},
        {"ftp://github.com/x", 0},
        {"https://github.com", 0},
        {"https://github.com.evil.example/x", 0},
        {"https://evilgithub.com/x", 0},
        {"https://github.com:443/x", 0},
        {"https://u" "@" "github.com/x", 0}, /* a user part (written in pieces for the guard's address rule) */
        {"https://GITHUB.com/x", 0},
        {"https://githubusercontent.com/x", 0},
        {"https://.githubusercontent.com/x", 0},
        {"https://a..githubusercontent.com/x", 0},
        {"https://-a.githubusercontent.com/x", 0},
        {"https://x.githubusercontent.com.evil.example/x", 0},
        /* the three weakenings the review found unnoticed: the suffix without its dot, a character the host may
         * not hold before ".githubusercontent.com", a user part */
        {"https://evilgithubusercontent.com/x", 0},
        {"https://evil.example?.githubusercontent.com/x", 0},
        {"https://evil.example#.githubusercontent.com/x", 0},
        {"https://u" "@" "x.githubusercontent.com/x", 0},
        {"https://github.com/x y", 0},
        {"//github.com/x", 0},
        {"/releases/x", 0},
        {"", 0},
    };
    for (size_t i = 0; i < sizeof red / sizeof red[0]; i++)
        CHECK(upd_dl_redirect_ok(red[i].u, NULL) == red[i].ok, "redirect %s", red[i].u);
    CHECK(!upd_dl_redirect_ok(NULL, NULL), "no redirect target");
    static char longu[UPD_DL_URL_MAX + 2];
    memcpy(longu, "https://github.com/", 19);
    memset(longu + 19, 'a', UPD_DL_URL_MAX - 19);
    longu[UPD_DL_URL_MAX] = 0;
    CHECK(upd_dl_redirect_ok(longu, NULL), "a redirect of exactly the limit");
    longu[UPD_DL_URL_MAX] = 'a';
    longu[UPD_DL_URL_MAX + 1] = 0;
    CHECK(!upd_dl_redirect_ok(longu, NULL), "a redirect over the limit");
    static const struct {
        const char *u;
        int ok;
    } tred[] = {
        {"http://127.0.0.1:8643/download/v/x.cia", 1}, {"http://127.0.0.1:1/", 1},
        {"http://127.0.0.1/x", 0},  {"http://127.0.0.10:80/x", 0}, {"https://127.0.0.1:8643/x", 0},
        {"http://127.0.0.1:123456/x", 0}, {"http://127.0.0.1:80", 0}, {"https://github.com/x", 0},
    };
    for (size_t i = 0; i < sizeof tred / sizeof tred[0]; i++)
        CHECK(upd_dl_redirect_ok(tred[i].u, "127.0.0.1") == tred[i].ok, "test redirect %s", tred[i].u);
}

static void check_answers(void)
{
    const uint32_t S = 38460864;
    UpdDlAnswer a;
#define ANS(st, off, hl, l, hr, ra, rb, rt) \
    (memset(&a, 0, sizeof a), a.http = st, a.offset = off, a.has_length = hl, a.length = l, a.has_range = hr, \
     a.range_a = ra, a.range_b = rb, a.range_t = rt, a.size = S, upd_dl_take(&a))
    CHECK(ANS(200, 0, 1, S, 0, 0, 0, 0) == UPD_TAKE_WHOLE, "200 whole");
    CHECK(ANS(200, 1000, 1, S, 0, 0, 0, 0) == UPD_TAKE_WHOLE, "200 to a Range: whole, from 0");
    CHECK(ANS(200, 0, 1, S - 1, 0, 0, 0, 0) == UPD_TAKE_BAD_LENGTH, "200 one byte short");
    CHECK(ANS(200, 0, 1, S + 1, 0, 0, 0, 0) == UPD_TAKE_BAD_LENGTH, "200 one byte long");
    CHECK(ANS(200, 0, 0, 0, 0, 0, 0, 0) == UPD_TAKE_BAD_LENGTH, "200 with no length");
    CHECK(ANS(206, 1000, 1, S - 1000, 1, 1000, S - 1, S) == UPD_TAKE_REST, "206 the rest");
    CHECK(ANS(206, 1000, 0, 0, 1, 1000, S - 1, S) == UPD_TAKE_REST, "206 the rest, no length");
    CHECK(ANS(206, 1000, 1, S - 1000, 1, 999, S - 1, S) == UPD_TAKE_BAD_LENGTH, "206 from another byte");
    CHECK(ANS(206, 1000, 1, S - 1001, 1, 1000, S - 2, S) == UPD_TAKE_BAD_LENGTH, "206 not to the end");
    CHECK(ANS(206, 1000, 1, S - 1000, 1, 1000, S - 1, S + 1) == UPD_TAKE_BAD_LENGTH, "206 of another total");
    CHECK(ANS(206, 1000, 1, S - 999, 1, 1000, S - 1, S) == UPD_TAKE_BAD_LENGTH, "206 a length that disagrees");
    CHECK(ANS(206, 1000, 1, S - 1000, 0, 0, 0, 0) == UPD_TAKE_BAD_LENGTH, "206 with no range");
    CHECK(ANS(206, 0, 1, S, 1, 0, S - 1, S) == UPD_TAKE_BAD_LENGTH, "206 to a request without Range");
    CHECK(ANS(416, 1000, 0, 0, 0, 0, 0, 0) == UPD_TAKE_RESTART, "416 to a Range: the part goes, from 0 again");
    CHECK(ANS(416, 0, 0, 0, 0, 0, 0, 0) == UPD_TAKE_BAD, "416 to a request without Range: not the file");
    for (long st = 100; st < 600; st++) {
        UpdDlTake t = ANS(st, 0, 1, S, 0, 0, 0, 0);
        UpdDlTake want = st == 200 ? UPD_TAKE_WHOLE
                         : (st == 301 || st == 302 || st == 303 || st == 307 || st == 308) ? UPD_TAKE_REDIRECT
                         : st == 416 ? UPD_TAKE_BAD /* no Range asked: nothing to restart */
                         : (st == 403 || st == 429 || st >= 500) ? UPD_TAKE_BUSY
                         : st == 206 ? UPD_TAKE_BAD_LENGTH
                                     : UPD_TAKE_BAD;
        CHECK(t == want, "status %ld: %s", st, upd_dl_take_name(t));
    }
#undef ANS
    uint64_t x, y, z;
    CHECK(upd_dl_content_range(" bytes 1000-38460863/38460864\r\n", 31, &x, &y, &z) && x == 1000 && y == 38460863 &&
              z == 38460864,
          "Content-Range read");
    static const char *const badcr[] = {"bytes */38460864", "bytes 5-4/10", "bytes 0-10/10", "items 0-1/2",
                                        "bytes 0-1/2x", "bytes -1/2", "bytes 1-/2", "bytes 0-1", "bytes 0-1/"};
    for (size_t i = 0; i < sizeof badcr / sizeof badcr[0]; i++)
        CHECK(!upd_dl_content_range(badcr[i], strlen(badcr[i]), &x, &y, &z), "Content-Range refused: %s", badcr[i]);

    int drop;
    CHECK(upd_dl_resume(-1, S, &drop) == 0 && !drop, "no part");
    CHECK(upd_dl_resume(0, S, &drop) == 0 && !drop, "an empty part");
    CHECK(upd_dl_resume(12345, S, &drop) == 12345 && !drop, "a part: resumed");
    CHECK(upd_dl_resume(S, S, &drop) == S && !drop, "a whole part: only the check");
    CHECK(upd_dl_resume((int64_t)S + 1, S, &drop) == 0 && drop, "a part longer than the file: deleted");

    UpdFile f;
    memset(&f, 0, sizeof f);
    f.ok = 1;
    f.size = 3;
    hex32("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", f.sha);
    uint8_t g[32];
    memcpy(g, f.sha, 32);
    CHECK(upd_dl_match(3, g, &f), "size and hash equal");
    CHECK(!upd_dl_match(4, g, &f) && !upd_dl_match(2, g, &f), "another size");
    for (int i = 0; i < 256; i++) {
        memcpy(g, f.sha, 32);
        g[i / 8] ^= (uint8_t)(1 << (i % 8));
        CHECK(!upd_dl_match(3, g, &f), "hash bit %d", i);
    }
    memcpy(g, f.sha, 32);
    f.ok = 0;
    CHECK(!upd_dl_match(3, g, &f), "no file");
}

static void check_write_paths(void)
{
    uint8_t sha[32], sha2[32];
    hex32("4c3dbaf95feb753c6357159b6a8367b79136165a3fa0f62d6e40aae91a65cba1", sha);
    hex32("685ba37d1016d2d5d64ed281101fcaba9bb4e4b22e3a2fdefce07d7380d9635c", sha2);
#define HX "4c3dbaf95feb753c6357159b6a8367b79136165a3fa0f62d6e40aae91a65cba1"
#define HX2 "685ba37d1016d2d5d64ed281101fcaba9bb4e4b22e3a2fdefce07d7380d9635c"
    /* each game's own names: its manifest name, '-', the SHA-256 */
    static const char *const own_part[UPD_FL_COUNT] = {"sarecomp3ds-" HX ".part", "sarecomp3ds-3d-" HX ".part"};
    static const char *const own_cia[UPD_FL_COUNT] = {"sarecomp3ds-" HX ".cia", "sarecomp3ds-3d-" HX ".cia"};
    char p[UPD_DL_FILE_PATH_MAX], want[UPD_DL_FILE_PATH_MAX];
    for (int fl = 0; fl < UPD_FL_COUNT; fl++) {
        int ot = 1 - fl;
        snprintf(want, sizeof want, "sdmc:/3ds/sarecomp/update/%s", own_part[fl]);
        CHECK(upd_dl_file_path(fl, sha, ".part", p, sizeof p) > 0 && !strcmp(p, want) && upd_dl_write_path_ok(fl, p),
              "the part's path %s", p);
        /* the other game's rule never takes this game's files (the two share the folder) */
        CHECK(!upd_dl_write_path_ok(ot, p), "game %d's rule refuses game %d's part %s", ot, fl, p);
        snprintf(want, sizeof want, "sdmc:/3ds/sarecomp/update/%s", own_cia[fl]);
        CHECK(upd_dl_file_path(fl, sha, ".cia", p, sizeof p) > 0 && !strcmp(p, want) && upd_dl_write_path_ok(fl, p),
              "the file's path %s", p);
        CHECK(!upd_dl_write_path_ok(ot, p), "game %d's rule refuses game %d's file %s", ot, fl, p);
        CHECK(upd_dl_file_path(fl, sha, ".txt", p, sizeof p) == -1 && p[0] == 0, "another extension");
        CHECK(upd_dl_file_path(fl, sha, ".part", p, 50) == -1 && p[0] == 0, "a short buffer");
        CHECK(upd_dl_write_path_ok(fl, "sdmc:/3ds/sarecomp/update"), "the folder itself");
        CHECK(upd_dl_own_name(fl, own_part[fl]) && upd_dl_own_name(fl, own_cia[fl]) &&
                  !upd_dl_own_name(fl, own_part[ot]) && !upd_dl_own_name(fl, own_cia[ot]),
              "game %d's own names, not game %d's", fl, ot);
        char nm0[UPD_DL_NAME_MAX];
        snprintf(nm0, sizeof nm0, "%s", own_part[fl]);
        nm0[0] = 'x'; /* the game's name in it, one letter changed */
        CHECK(!upd_dl_own_name(fl, nm0) && !upd_dl_sweep(fl, nm0, sha2), "game %d: not its name %s", fl, nm0);
        /* the clearing: this game's files for another version go; this file's, the other game's and the player's
         * never */
        char nm[UPD_DL_NAME_MAX];
        snprintf(nm, sizeof nm, "%s" HX2 ".part", fl ? "sarecomp3ds-3d-" : "sarecomp3ds-");
        CHECK(upd_dl_sweep(fl, nm, sha), "game %d clears its own older part %s", fl, nm);
        snprintf(nm, sizeof nm, "%s" HX2 ".cia", fl ? "sarecomp3ds-3d-" : "sarecomp3ds-");
        CHECK(upd_dl_sweep(fl, nm, sha), "game %d clears its own older file %s", fl, nm);
        CHECK(!upd_dl_sweep(fl, own_part[fl], sha) && !upd_dl_sweep(fl, own_cia[fl], sha),
              "game %d keeps this file's part and file", fl);
        snprintf(nm, sizeof nm, "%s" HX2 ".part", ot ? "sarecomp3ds-3d-" : "sarecomp3ds-");
        CHECK(!upd_dl_sweep(fl, nm, sha) && !upd_dl_sweep(fl, own_part[ot], sha) && !upd_dl_sweep(fl, own_cia[ot], sha),
              "game %d never clears game %d's download %s", fl, ot, nm);
        static const char *const keep[] = {"vmu_a1.bin", "update.txt", ".", "..", "", HX ".part", HX ".cia",
                                           "sarecomp3ds-" HX ".cia.bak", "sarecomp3ds-" HX ".tmp"};
        for (size_t i = 0; i < sizeof keep / sizeof keep[0]; i++)
            CHECK(!upd_dl_sweep(fl, keep[i], sha), "game %d never clears %s", fl, keep[i]);
        CHECK(!upd_dl_sweep(fl, NULL, sha), "no name");
    }
    CHECK(upd_dl_file_path(UPD_FL_COUNT, sha, ".part", p, sizeof p) == -1 && p[0] == 0 &&
              upd_dl_file_path(-1, sha, ".part", p, sizeof p) == -1 && !upd_dl_write_path_ok(UPD_FL_COUNT, "sdmc:/3ds/sarecomp/update") &&
              !upd_dl_own_name(-1, own_part[0]),
          "no flavour, no path");
    static const char *const no[] = {
        "sdmc:/3ds/sarecomp/vmu_a1.bin", "sdmc:/3ds/sarecomp/vmu_a1.tmp", "sdmc:/3ds/sarecomp/settings.txt",
        "sdmc:/3ds/sarecomp/update.txt", "sdmc:/3ds/sarecomp/update.tmp", "sdmc:/3ds/sarecomp/config.txt",
        "sdmc:/3ds/sarecomp/postpal-main-ram.bin", "sdmc:/3ds/sarecomp/log.txt", "sdmc:/3ds/sarecomp/logs/0001/log.txt",
        "sdmc:/3ds/sarecomp/sonic.gdi", "sdmc:/3ds/sarecomp/track03.bin", "sdmc:/3ds/sarecomp",
        "sdmc:/3ds/sarecomp/update/", "sdmc:/3ds/sarecomp/update2/sarecomp3ds-" HX ".cia",
        "sdmc:/3ds/sarecomp/updatex", "sdmc:/3ds/sarecomp/update/../vmu_a1.bin",
        "sdmc:/3ds/sarecomp/update/" HX ".cia", /* the bare hash: a name no game uses */
        "sdmc:/3ds/sarecomp/update/sarecomp3ds-4C3DBAF95FEB753C6357159B6A8367B79136165A3FA0F62D6E40AAE91A65CBA1.cia",
        "sdmc:/3ds/sarecomp/update/sarecomp3ds-4c3dbaf95feb753c6357159b6a8367b79136165a3fa0f62d6e40aae91a65cba.cia",
        "sdmc:/3ds/sarecomp/update/sarecomp3ds-" HX ".tmp", "sdmc:/3ds/sarecomp/update/sarecomp3ds-" HX ".cia/x",
        "sdmc:/3ds/sarecomp/update/sarecomp3ds-" HX ".part.cia",
        "sdmc:/3ds/sarecomp/update/x/sarecomp3ds-" HX ".cia",
        "sdmc:/3ds/sarecomp/update/sarecomp3ds_" HX ".cia", "sdmc:/3ds/sarecomp/update/sarecomp3ds" HX ".cia",
        /* the path rule weakened in three ways would take these: the folder not compared (a
         * path of the folder's length: the player's ip.bin), no '/' after the folder, only half the name checked */
        "sdmc:/3ds/sarecomp/ip.bin", "sdmc:/3ds/sarecomp/updateXsarecomp3ds-" HX ".cia",
        "sdmc:/3ds/sarecomp/updateX" HX ".part",
        "sdmc:/3ds/sarecomp/update/sarecomp3ds-4c3dbaf95feb753c6357159b6a8367b7/../../../cias/aaaaaaaaaaaaaaaaa.cia",
        "sdmc:/Nintendo 3DS/x", "sdmc:/3ds/sarecomp3ds.3dsx", "/3ds/sarecomp/update", "", "sdmc:/",
    };
    for (int fl = 0; fl < UPD_FL_COUNT; fl++) {
        for (size_t i = 0; i < sizeof no / sizeof no[0]; i++)
            CHECK(!upd_dl_write_path_ok(fl, no[i]), "a path game %d's update never writes: %s", fl, no[i]);
        CHECK(!upd_dl_write_path_ok(fl, NULL), "no path");
    }
#undef HX
#undef HX2

    uint64_t need;
    const uint32_t S = 38460864;
    CHECK(upd_dl_precheck(5, 0, 1ull << 40, 0, S, &need) == UPD_PRE_OK && need == 2ull * S + (8u << 20), "all well");
    CHECK(upd_dl_precheck(3, 0, 1ull << 40, 0, S, &need) == UPD_PRE_OK, "battery 3 of 5");
    CHECK(upd_dl_precheck(2, 0, 1ull << 40, 0, S, &need) == UPD_PRE_BATTERY, "battery 2 of 5");
    CHECK(upd_dl_precheck(0, 1, 1ull << 40, 0, S, &need) == UPD_PRE_OK, "battery empty but charging");
    CHECK(upd_dl_precheck(5, 0, need, 0, S, &need) == UPD_PRE_OK, "exactly the space");
    CHECK(upd_dl_precheck(5, 0, need - 1, 0, S, &need) == UPD_PRE_SPACE, "a byte short");
    CHECK(upd_dl_precheck(5, 0, need - 1000, 1000, S, &need) == UPD_PRE_OK, "a part counts as space");
    CHECK(upd_dl_precheck(5, 0, need - 1000, (uint64_t)S + 1, S, &need) == UPD_PRE_SPACE, "a part too long does not");
    CHECK(upd_dl_precheck(5, 0, 0, 0, S, &need) == UPD_PRE_SPACE, "a full card");
    /* a card that does not say how much is free is not a full one, with a part as without; the battery still counts */
    CHECK(upd_dl_precheck(5, 0, UPD_DL_SPACE_UNKNOWN, 0, S, &need) == UPD_PRE_OK && need == 2ull * S + (8u << 20), "free space unknown");
    CHECK(upd_dl_precheck(5, 0, UPD_DL_SPACE_UNKNOWN, 1000, S, &need) == UPD_PRE_OK, "free space unknown, with a part");
    CHECK(upd_dl_precheck(2, 0, UPD_DL_SPACE_UNKNOWN, 0, S, &need) == UPD_PRE_BATTERY, "free space unknown, battery 2 of 5");
}

/* ---- the rules by their edges, not by a list ----
 * A list of paths that must be refused pins only the cases somebody thought of. These loops pin the rule itself:
 *   - a path the update writes, with ANY one character changed, added or cut, is refused, unless the change is one
 *     lower-case hex digit for another in the name's hash (then it is another of this game's own files);
 *   - an address that passes, with ANY character outside a-z 0-9 - . put into or over its host, is refused, and the
 *     file servers' name needs its dot: nothing else may end in "githubusercontent.com";
 *   - a good 206, with ANY one of its numbers changed alone, with and without a Content-Length, is a bad length. */
static int lower_hex(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }

static void check_rule_edges(void)
{
    /* -- the path rule -- */
    static const char alt[] = "/\\.:%?#@ _-~*0aAfFgGxzZ9\x01\x7f\x80";
    uint8_t sha[32];
    hex32("4c3dbaf95feb753c6357159b6a8367b79136165a3fa0f62d6e40aae91a65cba1", sha);
    char v[3][UPD_DL_FILE_PATH_MAX], t[UPD_DL_FILE_PATH_MAX + 2];
    upd_dl_file_path(MY, sha, ".part", v[0], sizeof v[0]);
    upd_dl_file_path(MY, sha, ".cia", v[1], sizeof v[1]);
    snprintf(v[2], sizeof v[2], "%s", UPD_DL_DIR);
    const size_t dl = sizeof UPD_DL_DIR - 1, pl = strlen(MYNAME) + 1; /* the name's hex digits follow "<game>-" */
    for (int k = 0; k < 3; k++) {
        const size_t n = strlen(v[k]);
        CHECK(upd_dl_write_path_ok(MY, v[k]), "edges: the path itself %s", v[k]);
        for (size_t i = 0; i <= n; i++) {
            for (size_t j = 0; j < sizeof alt - 1; j++) {
                const char c = alt[j];
                if (i < n && c != v[k][i]) { /* one character changed */
                    memcpy(t, v[k], n + 1);
                    t[i] = c;
                    int still = k < 2 && i > dl + pl && i <= dl + pl + 64 && lower_hex(c);
                    CHECK(upd_dl_write_path_ok(MY, t) == still, "edges: path %d, character %u changed to 0x%02x: %s", k,
                          (unsigned)i, (unsigned char)c, t);
                }
                memcpy(t, v[k], i); /* one character added (also at the end) */
                t[i] = c;
                memcpy(t + i + 1, v[k] + i, n - i + 1);
                CHECK(!upd_dl_write_path_ok(MY, t), "edges: path %d, 0x%02x added at %u: %s", k, (unsigned char)c,
                      (unsigned)i, t);
            }
            if (i < n) {
                memcpy(t, v[k], i); /* one character cut */
                memcpy(t + i, v[k] + i + 1, n - i);
                CHECK(!upd_dl_write_path_ok(MY, t), "edges: path %d, character %u cut: %s", k, (unsigned)i, t);
                memcpy(t, v[k], i); /* cut short here: only the folder itself is a path */
                t[i] = 0;
                CHECK(upd_dl_write_path_ok(MY, t) == (i == dl), "edges: path %d cut short at %u: %s", k, (unsigned)i, t);
            }
        }
    }
    /* the player's real files of the folder's own length and shape (named, so that a reader sees them) */
    CHECK(!upd_dl_write_path_ok(MY, "sdmc:/3ds/sarecomp/ip.bin"), "edges: ip.bin is as long as the folder's path");

    /* -- the redirect rule -- */
    static const char *const good[] = {"https://github.com/x", "https://objects.githubusercontent.com/x",
                                       "https://a-b.c.githubusercontent.com/x",
                                       "https://release-assets.githubusercontent.com/a?b=c&d=e"};
    static char u[256];
    for (size_t g = 0; g < sizeof good / sizeof good[0]; g++) {
        const size_t n = strlen(good[g]);
        size_t he = 8;
        while (good[g][he] != '/')
            he++;
        CHECK(upd_dl_redirect_ok(good[g], NULL), "edges: the address itself %s", good[g]);
        for (size_t i = 8; i <= he; i++)
            for (int c = 1; c < 256; c++) {
                if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '/')
                    continue; /* '/' ends the host: another, shorter host, judged on its own below */
                if (i < he) {
                    memcpy(u, good[g], n + 1);
                    u[i] = (char)c;
                    CHECK(!upd_dl_redirect_ok(u, NULL), "edges: host character %u of %s changed to 0x%02x",
                          (unsigned)(i - 8), good[g], c);
                }
                memcpy(u, good[g], i);
                u[i] = (char)c;
                memcpy(u + i + 1, good[g] + i, n - i + 1);
                CHECK(!upd_dl_redirect_ok(u, NULL), "edges: 0x%02x added to the host of %s at %u", c, good[g],
                      (unsigned)(i - 8));
            }
        for (size_t i = 8; i < he; i++) { /* the host cut short by a '/': never one of the two */
            memcpy(u, good[g], n + 1);
            u[i] = '/';
            CHECK(!upd_dl_redirect_ok(u, NULL), "edges: the host of %s ended at %u", good[g], (unsigned)(i - 8));
        }
        static const char tail[] = ".githubusercontent.com";
        const size_t tl = sizeof tail - 1;
        if (he - 8 > tl && !memcmp(good[g] + he - tl, tail, tl)) { /* the dot before githubusercontent.com */
            static const char nodot[] = "abz09-";
            memcpy(u, good[g], he - tl); /* cut */
            memcpy(u + he - tl, good[g] + he - tl + 1, n - (he - tl));
            CHECK(!upd_dl_redirect_ok(u, NULL), "edges: no dot before githubusercontent.com: %s", u);
            for (size_t j = 0; j < sizeof nodot - 1; j++) {
                memcpy(u, good[g], n + 1);
                u[he - tl] = nodot[j];
                CHECK(!upd_dl_redirect_ok(u, NULL), "edges: '%c' for the dot before githubusercontent.com: %s",
                      nodot[j], u);
            }
        }
        memcpy(u, good[g], n + 1); /* https only */
        memmove(u + 4, u + 5, n - 4);
        CHECK(!upd_dl_redirect_ok(u, NULL), "edges: http for %s", good[g]);
    }

    /* -- a 206: one number changed alone -- */
    const uint32_t S = 38460864;
    for (int hl = 0; hl < 2; hl++)
        for (int f = 0; f < 9; f++) {
            UpdDlAnswer a;
            memset(&a, 0, sizeof a);
            a.http = 206, a.size = S, a.offset = 1000, a.has_length = hl, a.length = hl ? S - 1000 : 0;
            a.has_range = 1, a.range_a = 1000, a.range_b = S - 1, a.range_t = S;
            switch (f) {
            case 1: a.range_a--; break;
            case 2: a.range_a++; break;
            case 3: a.range_b--; break;
            case 4: a.range_b++; break;
            case 5: a.range_t--; break;
            case 6: a.range_t++; break;
            case 7: a.has_range = 0; break;
            case 8: a.offset = 0; break;
            }
            CHECK(upd_dl_take(&a) == (f ? UPD_TAKE_BAD_LENGTH : UPD_TAKE_REST), "edges: 206, change %d, length %d: %s",
                  f, hl, upd_dl_take_name(upd_dl_take(&a)));
        }
}

static void check_step2_texts(void)
{
    static const char *const pin[UPD_DT_COUNT] = {
        "\"Update now\" downloads the new version from GitHub (%m MB, may take between 5-10 minutes), checks it and "
        "installs over this version. Your save and settings stay as they are. The game closes after the update is "
        "done. Start it again from the HOME Menu.",
        "Not now",
        "Update now",
        "Update to %v",
        "Update to %v",
        "Save first: the game closes at the end, and play since your last save is lost.",
        "%g %v is out (you have %i). The row below, Update to %v, installs it.",
    };
    for (int t = 0; t < UPD_DT_COUNT; t++)
        CHECK(upd_dl_text_template((UpdDlText)t) && !strcmp(upd_dl_text_template((UpdDlText)t), pin[t]),
              "step 2 text %d pinned", t);
    CHECK(upd_dl_text_template(UPD_DT_COUNT) == NULL, "step 2 text out of range");

    UpdTextArgs a = {V(0, 3, 1), V(0, 3, 0), UPD_FL_NORMAL, 0, 38460864, 12345678, 2ull * 38460864 + (8u << 20)};
    char out[UPD_TEXT_MAX];
    upd_dl_text(UPD_DT_PAGE_P2, &a, out, sizeof out);
    CHECK(!strcmp(out, "\"Update now\" downloads the new version from GitHub (38.5 MB, may take between 5-10 minutes), "
                       "checks it and installs over this version. Your save and settings stay as they are. The game "
                       "closes after the update is done. Start it again from the HOME Menu."),
          "P2 word for word: %s", out);
    upd_dl_text(UPD_DT_MENU_ROW, &a, out, sizeof out);
    CHECK(!strcmp(out, "Update to 0.3.1"), "Menu row: %s", out);
    UpdInstView v;
    CHECK(upd_inst_view(UPI_DOWNLOAD, &a, &v) == 0 && !strcmp(v.title, "Updating to 0.3.1") &&
              !strncmp(v.body, "Downloading: 12.3 of 38.5 MB. B stops", 37),
          "download page: %s / %s", v.title, v.body);
    a.done = 38460864;
    CHECK(upd_inst_view(UPI_VERIFY, &a, &v) == 0 && !strcmp(v.body, "Checking the file: 38.4 of 38.5 MB."),
          "the bytes so far round down: %s", v.body);
    CHECK(upd_inst_view(UPI_F_SPACE, &a, &v) == 0 && !strncmp(v.body, "The SD card needs 85.4 MB free", 30),
          "space page rounds up: %s", v.body);
    a.err = 0xC8A04015u;
    CHECK(upd_inst_view(UPI_F_INSTALL, &a, &v) == 0 && strstr(v.body, "(error C8A04015)"), "installer page: %s",
          v.body);
    a.flavour = UPD_FL_3D;
    CHECK(upd_inst_view(UPI_DONE, &a, &v) == 0 &&
              !strcmp(v.body, "Sonic Adventure 3D 0.3.1 is installed. Press A to close the game, then start it again "
                              "from the HOME Menu.") &&
              v.closes && v.row && !strcmp(v.row, "Close the game"),
          "done page: %s", v.body);

    /* every state's page word for word (title, body, row), with fixed values, so that any changed sentence fails a
     * check; the game's name is the normal game's in both builds of this test */
    static const struct {
        const char *title, *body, *row;
    } page_pin[UPI_COUNT] = {
        [UPI_CONNECT] = {"Updating to 0.3.1",
                 "Connecting to GitHub...",
                 NULL},
        [UPI_DOWNLOAD] = {"Updating to 0.3.1",
                 "Downloading: 12.3 of 38.5 MB. B stops; what came so far stays on the SD card, and a later "
                 "Update now to the same version goes on from there.",
                 NULL},
        [UPI_VERIFY] = {"Updating to 0.3.1",
                 "Checking the file: 12.3 of 38.5 MB.",
                 NULL},
        [UPI_INSTALL] = {"Updating to 0.3.1",
                 "Installing: 12.3 of 38.5 MB. Do not turn the console off. Until it is done, HOME does "
                 "nothing and closing the lid does not put the console to sleep.",
                 NULL},
        [UPI_DONE] = {"Update installed",
                 "Sonic Adventure 0.3.1 is installed. Press A to close the game, then start it again from the "
                 "HOME Menu.",
                 "Close the game"},
        [UPI_STOPPED] = {"Update stopped",
                 "What came so far stays on the SD card: a later Update now to the same version goes on from "
                 "there. This version still works as before.",
                 "OK"},
        [UPI_F_OFFLINE] = {"Update stopped",
                 "The console is not online. Connect to the internet (System Settings) and choose Update now "
                 "again. This version still works as before.",
                 "OK"},
        [UPI_F_BATTERY] = {"Update stopped",
                 "The battery is low. Plug in the charger and choose Update now again. This version still "
                 "works as before.",
                 "OK"},
        [UPI_F_SPACE] = {"Update stopped",
                 "The SD card needs 85.4 MB free for the update (the download and the install). Make room and "
                 "choose Update now again. This version still works as before.",
                 "OK"},
        [UPI_F_NET] = {"Update stopped",
                 "The download stopped: no internet, or GitHub did not answer in time. What came so far stays "
                 "on the SD card: choose Update now again to go on. If it stops again, start the game again, then "
                 "choose Update to 0.3.1 in the Menu (hold SELECT). This version still works as before.",
                 "OK"},
        [UPI_F_BUSY] = {"Update stopped",
                 "GitHub was busy. Try again later: what came so far stays on the SD card. This version still "
                 "works as before.",
                 "OK"},
        [UPI_F_ANSWER] = {"Update stopped",
                 "GitHub did not send the expected file (a Wi-Fi sign-in page?). Try again later. This version "
                 "still works as before.",
                 "OK"},
        [UPI_F_BADFILE] = {"Update stopped",
                 "The downloaded file is not the one this update names, so it was deleted and nothing was "
                 "installed. Choose Update now to download it again. This version still works as before.",
                 "OK"},
        [UPI_F_SD] = {"Update stopped",
                 "The SD card could not be read or written (full, locked or damaged?). Nothing was installed. "
                 "This version still works as before.",
                 "OK"},
        [UPI_F_TITLE] = {"Update stopped",
                 "The downloaded file is for another title. It was deleted and nothing was installed. This "
                 "version still works as before.",
                 "OK"},
        [UPI_F_INSTALL] = {"Update stopped",
                 "The system's installer stopped (error C8A04015). Your save and settings stay as they are. "
                 "Choose Update now to try again. If the game no longer starts, install it again with the file "
                 "from its page on GitHub (EthanB100/SARecomp3DS, Releases).",
                 "OK"},
        [UPI_F_MEMORY] = {"Update stopped",
                 "The update could not start (error C8A04015). Start the game again, then choose Update to 0.3.1 "
                 "in the Menu (hold SELECT). This version still works as before.",
                 "OK"},
    };
    UpdTextArgs pa = {V(0, 3, 1), V(0, 3, 0), UPD_FL_NORMAL, 0xC8A04015u, 38460864, 12345678,
                      2ull * 38460864 + (8u << 20)};
    for (int s = 0; s < UPI_COUNT; s++) {
        CHECK(page_pin[s].title && upd_inst_view((UpdInst)s, &pa, &v) == 0 && !strcmp(v.title, page_pin[s].title) &&
                  !strcmp(v.body, page_pin[s].body) &&
                  (page_pin[s].row ? v.row && !strcmp(v.row, page_pin[s].row) : v.row == NULL),
              "state %s pinned: %s / %s / %s", upd_inst_name((UpdInst)s), v.title, v.body, v.row ? v.row : "(no row)");
    }
    upd_dl_text(UPD_DT_MENU_LINE, &pa, out, sizeof out);
    CHECK(!strcmp(out, "Sonic Adventure 0.3.1 is out (you have 0.3.0). The row below, Update to 0.3.1, installs it."),
          "the Menu's line while Update to 0.3.1 is offered: %s", out);

    /* every state: its keys; every page fits at the largest values; a short buffer fails whole */
    int longest = 0;
    for (int fl = 0; fl < UPD_FL_COUNT; fl++) {
        UpdTextArgs w = {V(999, 999, 999), V(999, 999, 999), fl, 0xFFFFFFFFu, UPD_DL_SIZE_MAX, UPD_DL_SIZE_MAX,
                         2ull * UPD_DL_SIZE_MAX + UPD_DL_SPACE_EXTRA};
        for (int s = 0; s < UPI_COUNT; s++) {
            CHECK(upd_inst_view((UpdInst)s, &w, &v) == 0 && v.title[0] && v.body[0], "state %s fits", upd_inst_name((UpdInst)s));
            CHECK(!strchr(v.title, '%') && !strchr(v.body, '%'), "state %s: a %% left", upd_inst_name((UpdInst)s));
            int working = s == UPI_CONNECT || s == UPI_DOWNLOAD || s == UPI_VERIFY || s == UPI_INSTALL;
            CHECK(working ? v.row == NULL : v.row != NULL, "state %s: a row only when the step has ended",
                  upd_inst_name((UpdInst)s));
            CHECK(v.hold == (s == UPI_INSTALL), "state %s: HOME and sleep held only while installing",
                  upd_inst_name((UpdInst)s));
            CHECK(v.b_stops == (s == UPI_CONNECT || s == UPI_DOWNLOAD || s == UPI_VERIFY), "state %s: B stops",
                  upd_inst_name((UpdInst)s));
            CHECK(v.closes == (s == UPI_DONE), "state %s: only the installed page closes the game",
                  upd_inst_name((UpdInst)s));
            CHECK(v.bar == (s == UPI_DOWNLOAD || s == UPI_VERIFY || s == UPI_INSTALL), "state %s: the bar",
                  upd_inst_name((UpdInst)s));
            /* every failure and the stop say that this version still works, but the installer's error: what a console
             * keeps of the installed game then has not been seen (that page is shown for every end of an install that had
             * begun: tests/update_install_check.c) */
            if (s >= UPI_STOPPED)
                CHECK((strstr(v.body, "This version still works as before.") != NULL) == (s != UPI_F_INSTALL) &&
                          (s != UPI_F_INSTALL || !strstr(v.body, "nothing was installed")),
                      "state %s says the game is kept", upd_inst_name((UpdInst)s));
            /* the page has room for 11 lines above its row or its bar, of about 46 letters on a console */
            static int room[2] = {40, 9};
            CHECK(model_fits(v.body, room), "state %s: too long for its page: %s", upd_inst_name((UpdInst)s), v.body);
            int n = (int)strlen(v.body);
            if (n > longest)
                longest = n;
        }
        for (int t = 0; t < UPD_DT_COUNT; t++) {
            int n = upd_dl_text((UpdDlText)t, &w, out, sizeof out);
            CHECK(n > 0 && !strchr(out, '%'), "step 2 text %d fits", t);
            char small[UPD_TEXT_MAX];
            CHECK(upd_dl_text((UpdDlText)t, &w, small, (size_t)n) == -1 && small[0] == 0, "step 2 text %d short", t);
        }
    }
    CHECK(upd_inst_view(UPI_COUNT, &a, &v) == -1, "a state that does not exist");
    printf("step 2: the longest page text is %d of %d bytes\n", longest, UPD_TEXT_MAX);
}

/* what follows a try, written out again: buffer = a try with the larger buffer has just ended */
static int model_again(int state, int no_name, int changed, int stop)
{
    if (state != UPI_F_NET || stop)
        return 0;
    return no_name && !changed ? 0 : 1; /* only the lookup before the first socket ends the update */
}
static int model_plain(int state, int no_name, int changed, unsigned quiet, int stop)
{
    if (state == UPI_F_NET && (changed || !no_name))
        return 1;
    return stop && quiet >= 3000;
}

static void check_tries(void)
{
    static const int bufs[] = {0, 1024, 32768, 65536, -1};
    static const unsigned quiets[] = {0, 1, 2999, 3000, 3001, 8000, 0xFFFFFFFFu};
    int plain;
    /* the first try: with the larger buffer unless the key says never or an earlier one of this session failed */
    for (size_t b = 0; b < sizeof bufs / sizeof *bufs; b++)
        for (int p = 0; p < 2; p++) {
            plain = p;
            UpdDlTry want = bufs[b] > 0 && !p ? UPD_TRY_BUFFER : UPD_TRY_PLAIN;
            CHECK(upd_dl_next_try(UPD_TRY_NONE, NULL, bufs[b], &plain) == want && plain == p, "first try: buffer %d, plain %d",
                  bufs[b], p);
        }
    /* what follows it: every state, name found or not (nc: before or after a socket was changed), silence, B or the
     * exit, and every key */
    for (int st = 0; st < UPI_COUNT; st++)
        for (int nc = 0; nc < 4; nc++)
            for (int stop = 0; stop < 2; stop++)
                for (size_t q = 0; q < sizeof quiets / sizeof *quiets; q++)
                    for (size_t b = 0; b < sizeof bufs / sizeof *bufs; b++)
                        for (int p = 0; p < 2; p++) {
                            const int nn = nc & 1, ch = nc >> 1;
                            UpdDlEnd e = {.state = (UpdInst)st, .no_name = nn, .changed = ch, .quiet_ms = quiets[q], .stop = stop};
                            plain = p;
                            UpdDlTry t = upd_dl_next_try(UPD_TRY_BUFFER, &e, bufs[b], &plain);
                            CHECK(t == (model_again(st, nn, ch, stop) ? UPD_TRY_PLAIN : UPD_TRY_NONE) &&
                                      plain == (p || model_plain(st, nn, ch, quiets[q], stop)),
                                  "after a try with the buffer: %s, no name %d, changed %d, quiet %u, stop %d: next %d, plain "
                                  "%d -> %d",
                                  upd_inst_name((UpdInst)st), nn, ch, quiets[q], stop, (int)t, p, plain);
                            plain = p;
                            CHECK(upd_dl_next_try(UPD_TRY_PLAIN, &e, bufs[b], &plain) == UPD_TRY_NONE && plain == p,
                                  "a plain try is the last one: %s", upd_inst_name((UpdInst)st));
                        }
    CHECK(upd_dl_connect_ms(UPD_TRY_BUFFER) == 8000 && upd_dl_connect_ms(UPD_TRY_PLAIN) == 15000 &&
              upd_dl_connect_ms(UPD_TRY_NONE) == 15000,
          "the connections' limits");
    /* sessions: up to ten updates in one run of the game, each try ending at random */
    for (int s = 0; s < 20000; s++) {
        int key = bufs[rnd() % 4], failed = 0;
        plain = 0;
        for (int u = 0; u < 10; u++) {
            UpdDlTry t = UPD_TRY_NONE;
            UpdDlEnd e;
            memset(&e, 0, sizeof e);
            int n = 0;
            while ((t = upd_dl_next_try(t, &e, key, &plain)) != UPD_TRY_NONE && ++n <= 3) {
                CHECK(!(t == UPD_TRY_BUFFER && (failed || n > 1 || key <= 0)), "session: a buffer asked again (try %d)", n);
                e.state = rnd() % 3 ? UPI_F_NET : (UpdInst)(rnd() % UPI_COUNT);
                e.no_name = rnd() % 5 == 0;
                e.changed = rnd() % 2;
                e.quiet_ms = rnd() % 9000;
                e.stop = rnd() % 6 == 0;
                if (t == UPD_TRY_BUFFER && model_plain(e.state, e.no_name, e.changed, e.quiet_ms, e.stop))
                    failed = 1;
            }
            CHECK(n >= 1 && n <= 2, "session: %d tries in one update", n);
            CHECK(plain == failed, "session: plain %d, a failed buffer %d", plain, failed);
        }
    }
}

/* the check's own two tries: every result, with and without a whole answer, at every edge of the time; and the limits */
static void check_again(void)
{
    for (int tries = 0; tries < 4; tries++)
        for (int r = 0; r < UPD_R_COUNT; r++)
            for (int a = 0; a < 3; a++)
                for (uint32_t ms = 0; ms < 40000; ms += ms < 22990 || ms > 23010 ? 97 : 1) {
                    const int want = tries == 1 && r == UPD_R_NO_ANSWER && a == 0 && ms <= 23000;
                    CHECK(upd_check_again(tries, (UpdResult)r, a, ms) == want, "after %d tries, %s, %d answers, %u ms", tries,
                          upd_result_name((UpdResult)r), a, (unsigned)ms);
                }
    CHECK(!upd_check_again(1, UPD_R_NO_ANSWER, 0, 0xFFFFFFFFu), "a clock at its end");
    for (int n = 1; n < 3; n++)
        for (uint32_t left = 1; left <= UPD_DEADLINE_MS; left += 7) {
            const long c = n == 1 ? 5000 : 10000, w = n == 1 ? 10000 : 15000, l = (long)left;
            long cm = 0, wm = 0;
            upd_check_limits(n, left, &cm, &wm);
            CHECK(cm == (c < l ? c : l) && wm == (w < l ? w : l), "try %d with %ld ms left: %ld and %ld", n, l, cm, wm);
        }
}

static void check_download(void)
{
    check_sha256();
    check_file_fields();
    check_paths_and_redirects();
    check_answers();
    check_write_paths();
    check_rule_edges();
    check_tries();
    check_step2_texts();
}

int main(int argc, char **argv)
{
    int iters = argc > 1 ? atoi(argv[1]) : 40000;
    /* the test's own key pairs, from fixed seeds (key_pair wipes the seed) */
    for (int k = 0; k < 3; k++) {
        uint8_t seed[32], pub[32];
        for (int i = 0; i < 32; i++)
            seed[i] = (uint8_t)(0x5A + 31 * k + 7 * i);
        crypto_ed25519_key_pair(g_sk[k], pub, seed);
        if (k < 2) {
            memcpy(g_keys.key[k], pub, 32);
            g_keys.set[k] = 1;
        }
    }
    g_keys_k1only = g_keys;
    g_keys_k1only.set[1] = 0;

    check_versions();
    check_b64_keys();
    check_rfc8032();
    check_manifest();
    check_points();
    check_notes();
    check_decisions();
    check_place();
    check_state();
    check_texts();
    check_junk(iters);
    check_fixtures();
    check_review_repairs();
    check_again();
    check_download();

    if (g_fail)
        printf("update_check: FAIL: %d of %d checks failed (%s)\n", g_fail, g_checks, MYNAME);
    else
        printf("update_check: %d checks OK (%s, Ed25519 by Monocypher, junk %d)\n", g_checks, MYNAME, iters);
    return g_fail ? 1 : 0;
}

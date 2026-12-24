/* Check that the update check's release keys pair with their private halves (host only, no network). Standalone,
 * from the repository's root:
 *   clang -O2 -std=c11 -Wall -D_CRT_SECURE_NO_WARNINGS -DUPD_NO_3DS -Isource tests/update_keys_check.c
 *       source/platform/3ds/update_core.c source/platform/3ds/update_sig.c source/platform/3ds/update_mono.c
 *       -o build/tests/update_keys.exe   (one command)
 *
 * The public keys k1 and k2 in source/platform/3ds/update_source.h are typed in once, as 64 hex digits, when the
 * pairs are made; a key mistyped or decoded wrongly would silence every installed copy and pass every other test.
 * So the pairs sign two short texts once (tools/packaging/update_manifest.py keycheck), committed as
 * tests/update/keycheck-k1.txt and keycheck-k2.txt, and this check reads them as the app reads a manifest, with the
 * keys compiled from update_source.h, in the channel "keycheck" (which a release app refuses):
 *   1. each verifies with its own key and names it (k1, k2);
 *   2. each is refused with any one bit of either key changed, and by the other key;
 *   3. both keys set, and not equal.
 * While both keys are all zero ("not set": this build has no update check) it prints SKIP and passes: the keys are
 * the maintainer's to make. Exit code: 1 if any check failed. */
#include <stdio.h>
#include <string.h>

#include "../source/platform/3ds/update_core.h"
#include "../source/platform/3ds/update_source.h"

static int g_fail, g_checks;
#define CHECK(cond, ...) \
    do { \
        g_checks++; \
        if (!(cond)) { \
            g_fail++; \
            printf("FAIL: " __VA_ARGS__); \
            printf("\n"); \
        } \
    } while (0)

int main(void)
{
    UpdKeys keys;
    if (!upd_keys_from_hex(UPD_KEY_K1, UPD_KEY_K2, &keys)) {
        printf("update_keys: FAIL: a key in update_source.h is not 64 hex digits\n");
        return 1;
    }
    if (!keys.set[0] && !keys.set[1]) {
        printf("update_keys: SKIP (keys not set: update_source.h holds zeros, this build has no update check)\n");
        return 0;
    }
    CHECK(keys.set[0] && keys.set[1], "only one of the two keys is set");
    CHECK(memcmp(keys.key[0], keys.key[1], 32) != 0, "k1 and k2 are the same key");
    for (int k = 0; k < 2; k++) {
        char path[64];
        static char buf[UPD_BODY_MAX + 16];
        snprintf(path, sizeof path, "tests/update/keycheck-k%d.txt", k + 1);
        FILE *f = fopen(path, "rb");
        CHECK(f != NULL, "%s missing (tools/packaging/update_manifest.py keycheck makes it)", path);
        if (!f)
            continue;
        size_t n = fread(buf, 1, sizeof buf, f);
        fclose(f);
        UpdManifest m;
        UpdReadErr e = upd_read(buf, n, &keys, UPD_CH_KEYCHECK, "", &m);
        CHECK(e == UPD_READ_OK && m.key == k + 1, "%s: %s with the compiled keys", path, upd_read_err_name(e));
        CHECK(upd_read(buf, n, &keys, UPD_CH_RELEASE, "", &m) == UPD_READ_CHANNEL, "%s taken as a release", path);
        int taken = 0;
        for (int b = 0; b < 2 * 32 * 8; b++) {
            UpdKeys bad = keys;
            bad.key[b / 256][(b / 8) % 32] ^= (uint8_t)(1 << (b % 8));
            taken += upd_read(buf, n, &bad, UPD_CH_KEYCHECK, "", &m) == UPD_READ_OK && b / 256 == k;
        }
        CHECK(taken == 0, "%s: verified with %d changed keys", path, taken);
        UpdKeys swapped = keys;
        memcpy(swapped.key[0], keys.key[1], 32);
        memcpy(swapped.key[1], keys.key[0], 32);
        CHECK(upd_read(buf, n, &swapped, UPD_CH_KEYCHECK, "", &m) == UPD_READ_SIG, "%s verified by the other key",
              path);
    }
    if (g_fail)
        printf("update_keys: FAIL: %d of %d checks failed\n", g_fail, g_checks);
    else
        printf("update_keys: %d checks OK (k1 and k2 of update_source.h pair with keycheck-k1.txt and -k2.txt)\n",
               g_checks);
    return g_fail ? 1 : 0;
}

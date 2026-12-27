/* update_verify: the update manifest checked on the PC by the same C the 3DS runs (source/platform/3ds/update_core.c
 * and the Ed25519 check of update_sig.c, Monocypher's). tests/run.sh builds it as build/host/update_verify.exe;
 * tools/packaging/update_manifest.py runs it on every file it signs, and the release routine runs it on the file
 * GitHub serves (CONTRIBUTING.md, "Releases"). It opens no connection: it reads one file.
 *
 *   update_verify [--test-key] [--channel release|test|keycheck] FILE
 *
 * The keys are the ones compiled into the play app (update_source.h), or with --test-key the test key of
 * tests/update/test_key.h. Without --channel the channel word of line 1 is taken as it is (any of the three); the
 * app itself takes only its own. Prints the file's lines, then one line with the channel, seq and both games'
 * versions, then each game's points and notes as the app reads them ("point NAME: TEXT", "note NAME: TEXT"), then
 * "OK k1" or "OK k2" (exit 0), or "REFUSED: <reason>" (exit 1). Exit 2: no file or a usage error. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../source/platform/3ds/update_core.h"
#include "../../source/platform/3ds/update_source.h"
#include "test_key.h"

int main(int argc, char **argv)
{
    int test_key = 0, channel = -1;
    const char *path = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--test-key"))
            test_key = 1;
        else if (!strcmp(argv[i], "--channel") && i + 1 < argc) {
            i++;
            for (int c = 0; c < UPD_CH_COUNT; c++)
                if (!strcmp(argv[i], upd_channel_word(c)))
                    channel = c;
            if (channel < 0) {
                fprintf(stderr, "update_verify: no channel %s\n", argv[i]);
                return 2;
            }
        } else if (argv[i][0] == '-' || path) {
            fprintf(stderr, "usage: update_verify [--test-key] [--channel release|test|keycheck] FILE\n");
            return 2;
        } else
            path = argv[i];
    }
    if (!path) {
        fprintf(stderr, "usage: update_verify [--test-key] [--channel release|test|keycheck] FILE\n");
        return 2;
    }
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "update_verify: cannot open %s\n", path);
        return 2;
    }
    static char buf[UPD_BODY_MAX + 2];
    size_t n = fread(buf, 1, sizeof buf, f);
    fclose(f);

    UpdKeys keys;
    if (!(test_key ? upd_keys_from_hex(UPD_TEST_KEY, UPD_TEST_KEY_NONE, &keys)
                   : upd_keys_from_hex(UPD_KEY_K1, UPD_KEY_K2, &keys))) {
        printf("REFUSED: a compiled key is not 64 hex digits\n");
        return 1;
    }
    if (!keys.set[0] && !keys.set[1]) {
        printf("REFUSED: no key is set in update_source.h (all zero)\n");
        return 1;
    }
    fwrite(buf, 1, n > UPD_BODY_MAX ? UPD_BODY_MAX : n, stdout);
    if (n && buf[(n > UPD_BODY_MAX ? UPD_BODY_MAX : n) - 1] != '\n')
        printf("\n");

    int chs[UPD_CH_COUNT], nch = 0;
    if (channel >= 0)
        chs[nch++] = channel;
    else
        for (int c = 0; c < UPD_CH_COUNT; c++)
            chs[nch++] = c;
    UpdManifest m[UPD_FL_COUNT];
    UpdReadErr e = UPD_READ_CHANNEL;
    int ch = -1;
    for (int k = 0; k < nch && e == UPD_READ_CHANNEL; k++) {
        ch = chs[k];
        e = upd_read(buf, n, &keys, ch, upd_flavour_name(UPD_FL_NORMAL), &m[0]);
        if (e == UPD_READ_OK)
            e = upd_read(buf, n, &keys, ch, upd_flavour_name(UPD_FL_3D), &m[1]);
    }
    if (e != UPD_READ_OK) {
        printf("REFUSED: %s\n", upd_read_err_name(e));
        return 1;
    }
    printf("channel %s, seq %ld", upd_channel_word(ch), (long)m[0].seq);
    for (int fl = 0; fl < UPD_FL_COUNT; fl++) {
        char v[12];
        if (m[fl].has_game) {
            upd_version_str(&m[fl].version, v);
            printf(", %s %s", upd_flavour_name(fl), v);
        } else
            printf(", %s none", upd_flavour_name(fl));
    }
    printf("\n");
    for (int fl = 0; fl < UPD_FL_COUNT; fl++) { /* what is new, as each game reads it (update_core.c take_text) */
        for (int i = 0; i < m[fl].npoints; i++)
            printf("point %s: %s\n", upd_flavour_name(fl), m[fl].point[i]);
        for (int i = 0; i < m[fl].nnotes; i++)
            printf("note %s: %s\n", upd_flavour_name(fl), m[fl].note[i]);
    }
    printf("OK k%d\n", m[0].key);
    return 0;
}

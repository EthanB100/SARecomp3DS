/* Check of the hardware test's yardsticks for "3D not shown draws the normal game" (host only, no game data):
 * 1. the hash of the top screen's command words (source/platform/3ds/topcmd_hash.h, frames.csv's topcmd): it walks the
 *    command list as the GPU reads it; an address (a texture, the attribute and index buffers, the render target, a
 *    command-list jump) and a padding word do not change it, any other word does, also inside a consecutive write
 *    that runs over an address register, and a list cut off in the middle of a command is hashed without reading past
 *    its end;
 * 2. the source text of source/platform/3ds/pvr_c3d.c (which does not build on the PC): every count of the "s3d:
 *    entries" line is counted somewhere (S3X_ADD) and printed, and the top frame's words are taken between one
 *    TOPCMD_BEGIN and one TOPCMD_END in the present and in the one-eye redraw, and counted for the field that shows the
 *    picture (TOPCMD_SHOWN: a picture may be drawn before its turn).
 * usage: topcmd_check [ROOT]   ROOT: the checkout (default: the current folder). Exit code: 1 if any check failed. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../source/platform/3ds/topcmd_hash.h"

static int g_fail, g_checks;
static void expect(int ok, const char *what) {
    g_checks++;
    if (!ok) {
        g_fail++;
        printf("  FAILED: %s\n", what);
    }
}

#define HDR(seq, mask, reg, extra) (((uint32_t)(seq) << 31) | ((uint32_t)(extra) << 20) | ((uint32_t)(mask) << 16) | (uint32_t)(reg))

/* a small list: a blend write, a texture address, a consecutive write over 0x084..0x087 (3 extra: padded), the
 * attribute buffers' location and buffer 1's offset by a consecutive write from 0x205, the index buffer, a draw count */
static uint32_t make(uint32_t *w, uint32_t tex, uint32_t attr, uint32_t ofs1, uint32_t idx, uint32_t pad, uint32_t cnt,
                     uint32_t blend, uint32_t lod) {
    uint32_t n = 0;
    w[n++] = blend;             w[n++] = HDR(0, 0xF, 0x101, 0);
    w[n++] = tex;               w[n++] = HDR(0, 0xF, 0x085, 0);
    w[n++] = lod;               w[n++] = HDR(1, 0xF, 0x084, 3); /* 0x084 lod, then 0x085, 0x086, 0x087 */
    w[n++] = tex + 0x100;       w[n++] = tex + 0x200;           w[n++] = tex + 0x300; w[n++] = pad;
    w[n++] = attr;              w[n++] = HDR(0, 0xF, 0x200, 0);
    w[n++] = 0x11111111u;       w[n++] = HDR(1, 0xF, 0x205, 1); /* 0x205 (not an address), then 0x206 = buffer 1 */
    w[n++] = ofs1;              w[n++] = pad;
    w[n++] = idx;               w[n++] = HDR(0, 0xF, 0x227, 0);
    w[n++] = cnt;               w[n++] = HDR(0, 0xF, 0x228, 0);
    w[n++] = 0x5555u;           w[n++] = HDR(0, 0xF, 0x23A, 0); /* a command-list jump's address */
    return n;
}

static void check_hash(void) {
    uint32_t a[64], b[64];
    const uint32_t na = make(a, 0x18000000u, 0x14000000u, 0x100u, 0x80000040u, 0, 300, 0x01230123u, 7);
    const uint32_t ha = topcmd_hash(TOPCMD_FNV_BASIS, a, na);
    uint32_t nb = make(b, 0x18400000u, 0x14100000u, 0x2100u, 0x80001040u, 0xDEADBEEFu, 300, 0x01230123u, 7);
    b[na - 2] = 0x7777u; /* another jump address */
    expect(nb == na && topcmd_hash(TOPCMD_FNV_BASIS, b, nb) == ha,
           "the addresses, the index buffer's offset and the padding words leave the hash as it is");
    nb = make(b, 0x18000000u, 0x14000000u, 0x100u, 0x00000040u, 0, 300, 0x01230123u, 7);
    expect(topcmd_hash(TOPCMD_FNV_BASIS, b, nb) != ha, "the index buffer's size bit changes it");
    nb = make(b, 0x18000000u, 0x14000000u, 0x100u, 0x80000040u, 0, 301, 0x01230123u, 7);
    expect(topcmd_hash(TOPCMD_FNV_BASIS, b, nb) != ha, "a vertex count changes it");
    nb = make(b, 0x18000000u, 0x14000000u, 0x100u, 0x80000040u, 0, 300, 0x01230124u, 7);
    expect(topcmd_hash(TOPCMD_FNV_BASIS, b, nb) != ha, "a blend word changes it");
    nb = make(b, 0x18000000u, 0x14000000u, 0x100u, 0x80000040u, 0, 300, 0x01230123u, 8);
    expect(topcmd_hash(TOPCMD_FNV_BASIS, b, nb) != ha, "the first word of a consecutive write over an address changes it");
    memcpy(b, a, sizeof a);
    b[1] = HDR(0, 0x3, 0x101, 0);
    expect(topcmd_hash(TOPCMD_FNV_BASIS, b, na) != ha, "a header word (its byte mask) changes it");
    memcpy(b, a, sizeof a);
    b[12] = 0x22222222u; /* 0x205: an attribute buffer's config word, not an address */
    expect(topcmd_hash(TOPCMD_FNV_BASIS, b, na) != ha, "a register beside an address (0x205) is hashed");
    /* the same register written several times (not consecutive): every parameter masked like the first */
    uint32_t c[6] = {0x1000u, HDR(0, 0xF, 0x085, 2), 0x2000u, 0x3000u, 0, 0};
    uint32_t d[6] = {0x9000u, HDR(0, 0xF, 0x085, 2), 0xA000u, 0xB000u, 0, 0};
    expect(topcmd_hash(TOPCMD_FNV_BASIS, c, 4) == topcmd_hash(TOPCMD_FNV_BASIS, d, 4),
           "a repeated write to an address register is masked in every parameter");
    /* all twelve attribute buffers' offsets, and no other register of the block */
    for (uint32_t r = 0x200; r <= 0x226; r++) {
        const int addr = r == 0x200 || (r >= 0x203 && (r - 0x203) % 3 == 0);
        expect((topcmd_masked(r, 0x1234u) == 0u) == addr, "the attribute block's address registers, exactly");
    }
    expect(topcmd_masked(0x085 | 0x400u, 5) == 0, "the register is taken from the header's low 10 bits");
    /* every register 0 to 0x3FF, one write each: the hash ignores the parameter exactly for the address registers
     * (this test's own list, from libctru's registers.h), keeps the index buffer's size bit, and changes with every
     * other register's parameter (uniforms, scissor, framebuffer size, texture combiners, the shader registers ...) */
    {
        int wrong = 0;
        for (uint32_t r = 0; r <= 0x3FFu; r++) {
            const int addr = (r >= 0x085 && r <= 0x08A) || r == 0x095 || r == 0x09D || r == 0x11C || r == 0x11D ||
                             r == 0x200 || (r >= 0x203 && r <= 0x203 + 33 && (r - 0x203) % 3 == 0) || r == 0x23A ||
                             r == 0x23B;
            uint32_t x[2] = {0x00000001u, HDR(0, 0xF, r, 0)}, y[2] = {0x7FFFFFFEu, HDR(0, 0xF, r, 0)};
            const int same = topcmd_hash(TOPCMD_FNV_BASIS, x, 2) == topcmd_hash(TOPCMD_FNV_BASIS, y, 2);
            int want_same = addr;
            if (r == 0x227) { /* the index buffer: the offset is an address, bit 31 the size */
                uint32_t z[2] = {0x80000001u, HDR(0, 0xF, r, 0)};
                want_same = 1;
                wrong += topcmd_hash(TOPCMD_FNV_BASIS, x, 2) == topcmd_hash(TOPCMD_FNV_BASIS, z, 2);
            }
            if (same != want_same) {
                if (wrong < 4)
                    printf("  register 0x%03X: %s\n", (unsigned)r, same ? "its parameter is not hashed" : "an address is hashed");
                wrong++;
            }
        }
        expect(wrong == 0, "every register but the addresses changes the hash (all 1024)");
    }
    /* a list cut in the middle of a command: no read past the end, the hash a pure function of the words given */
    uint32_t e[3] = {1u, HDR(1, 0xF, 0x300, 9), 2u};
    const uint32_t he = topcmd_hash(TOPCMD_FNV_BASIS, e, 3);
    expect(he == topcmd_hash(TOPCMD_FNV_BASIS, e, 3) && he != topcmd_hash(TOPCMD_FNV_BASIS, e, 2),
           "a command cut off at the end");
    expect(topcmd_hash(TOPCMD_FNV_BASIS, a, 0) == TOPCMD_FNV_BASIS, "no words: the basis");
    /* two frames in a field: the order counts */
    const uint32_t h1 = topcmd_hash(TOPCMD_FNV_BASIS, a, na), h2 = topcmd_hash(TOPCMD_FNV_BASIS, e, 3);
    expect(topcmd_mix(topcmd_mix(TOPCMD_FNV_BASIS, h1), h2) != topcmd_mix(topcmd_mix(TOPCMD_FNV_BASIS, h2), h1),
           "two frames of a field in another order give another hash");
}

static char *read_file(const char *root, const char *rel) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", root, rel);
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *s = (char *)malloc((size_t)n + 1);
    if (!s) { fclose(f); return NULL; }
    s[fread(s, 1, (size_t)n, f)] = 0;
    fclose(f);
    return s;
}

static int count(const char *s, const char *needle) {
    int n = 0;
    for (const char *p = s; (p = strstr(p, needle)) != NULL; p += strlen(needle)) n++;
    return n;
}

static void check_source(const char *root) {
    char *s = read_file(root, "source/platform/3ds/pvr_c3d.c");
    expect(s != NULL, "source/platform/3ds/pvr_c3d.c can be read");
    if (!s) return;
    static const char *const names[] = {"post", "postrun", "cull", "sample", "classify", "focus", "cut", "pair",
                                        "copy", "unpair", "mode", "gread", "gwrite", "to2d", "to3d", "to800",
                                        "lcdwait", "dwell"};
    char t[96], what[160];
    for (unsigned i = 0; i < sizeof names / sizeof names[0]; i++) {
        snprintf(t, sizeof t, "S3X_ADD(%s);", names[i]);
        snprintf(what, sizeof what, "the count %s is counted (%s)", names[i], t);
        expect(strstr(s, t) != NULL, what);
        snprintf(t, sizeof t, "(unsigned long)g_s3x.%s,", names[i]);
        char t2[96];
        snprintf(t2, sizeof t2, "(unsigned long)g_s3x.%s)", names[i]);
        snprintf(what, sizeof what, "the count %s is printed in the s3d: entries line", names[i]);
        expect(strstr(s, t) != NULL || strstr(s, t2) != NULL, what);
        snprintf(t, sizeof t, " %s %%lu", names[i]);
        snprintf(what, sizeof what, "the s3d: entries line names %s", names[i]);
        expect(strstr(s, t) != NULL, what);
    }
    expect(count(s, "TOPCMD_BEGIN();") == 2 && count(s, "TOPCMD_END();") == 2,
           "the top frame's words are taken in two places (the present and the one-eye redraw), each begun and ended");
    expect(count(s, "TOPCMD_SHOWN();") == 2, "they count when the picture is shown (top_shown, and the one-eye redraw)");
    free(s);
}

int main(int argc, char **argv) {
    const char *root = argc > 1 ? argv[1] : ".";
    check_hash();
    check_source(root);
    if (g_fail) printf("FAIL topcmd: %d of %d checks failed\n", g_fail, g_checks);
    else printf("topcmd: %d checks: the command hash masks exactly the addresses and the padding; every 3D entry count is counted and printed\n", g_checks);
    return g_fail ? 1 : 0;
}

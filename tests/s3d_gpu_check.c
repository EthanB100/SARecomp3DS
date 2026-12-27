/* Check of 3D's GPU side that needs no GPU (host only, no game data). Standalone:
 *   clang -O2 -std=c11 -Wall -ffp-contract=off -D_CRT_SECURE_NO_WARNINGS -Isource tests/s3d_gpu_check.c \
 *       source/platform/3ds/s3d_guard.c -o build/tests/s3d_gpu.exe
 *   build/tests/s3d_gpu.exe source/platform/3ds/pvr_gpu.v.pica source/platform/3ds/pvr_gpu3d.v.pica
 *
 * 1. The eye as a uniform of its own (pvr_gpu3d.v.pica, pvr_c3d.c): the class vectors of the right eye times the
 *    eye's sign are, bit for bit, the vectors the first version wrote per eye (pvr_s3d_vectors(s, -1 or +1, ...)): x is
 *    negated exactly, y, z and w do not depend on the eye; and the shift the shader computes from them (modelled in
 *    float32 as pvr_s3d_eval does) is bit for bit the stage-1 shift (a zero may change its sign: +0 and -0 added to a
 *    position give the same position), for every class, both eyes, a grid of strengths,
 *    Zc, pop-out, F, the menus, and 1/w values with the clamp's edges, NaN and the infinities.
 * 2. The pair's command-buffer arithmetic (s3d_pair.h): the right eye's copy of the left eye's batch words always
 *    fits after a right preamble of up to S3D_PRE_WORDS, with the bottom pass and C3D_FrameEnd kept.
 * 3. The guard (s3d_guard.c): the file's text round trip; every damaged form (each cut, each byte changed to a few
 *    others) parses as damaged or as a file that formats back to the same text; the start's table (none, damaged,
 *    ok of this or another build, trying of any build, failed with and without a notice, of this or another build,
 *    the retry key); the session's steps (trying before the first 3D picture, ok after four finished, a failed
 *    "trying" write turns 3D off, a failed "ok" write is made again at the next withdraw, other test keys re-arm,
 *    HOME / exit put the file back, a GPU wait writes failed with a notice, the drill leaves "trying", the player's
 *    retry and the notice flag).
 * 4. With two file names: pvr_gpu3d.v.pica without its marked blocks ("; ---- s3d begin" to "; ---- s3d end") is
 *    pvr_gpu.v.pica byte for byte, and the 3D file's blocks are as many as expected (3).
 * Exit code: 1 if any check failed. */
#include "core/video/pvr_s3d.h"
#include "platform/3ds/s3d_guard.h"
#include "platform/3ds/s3d_pair.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail, g_checks;
#define CHECK(cond, ...) \
    do { \
        g_checks++; \
        if (!(cond)) { \
            g_fail++; \
            if (g_fail < 40) { printf("FAIL: " __VA_ARGS__); printf("\n"); } \
        } \
    } while (0)

static uint32_t bits(float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    return u;
}
/* the same value: bit for bit, but +0 and -0 count as one (a zero shift added to a position gives the same position;
 * the sign of a zero clip-space coordinate draws no other pixel) */
static int same(float a, float b) { return bits(a) == bits(b) || (a == 0.0f && b == 0.0f); }

/* ---- 1. the eye's uniform ---- */
/* What pvr_gpu3d.v.pica computes, in float32: x' = e * x (the eye's sign), t = max(1 + y z', z), x' t. */
static float shift_new(const float vr[4], float e, float z) {
    float v[4] = {e * vr[0], vr[1], vr[2], vr[3]};
    return pvr_s3d_eval(v, z);
}

static void check_eye(void) {
    static const float ss[] = {0.0f, 0.4f, 0.5f, 1.0f, 2.99f, 3.0f, 6.0f, 7.3f, 9.0f, 11.99f, 12.0f, 15.0f, 17.99f, 18.0f, 21.0f, 23.99f, 24.0f};
    static const float zcs[] = {5.0f, 30.0f, 40.0f, 50.0f, 200.0f};
    static const float pops[] = {0.0f, 0.25f, 0.5f, 1.0f};
    static const float flats[] = {0.0f, 0.37f, 1.0f};
    float zs[64];
    int nz = 0;
    zs[nz++] = 0.0f; zs[nz++] = -0.0f; zs[nz++] = 1e-7f; zs[nz++] = 1e-6f; zs[nz++] = 1e6f; zs[nz++] = 1e7f;
    zs[nz++] = NAN; zs[nz++] = INFINITY; zs[nz++] = -INFINITY; zs[nz++] = -1.0f;
    for (float z = 1e-5f; z < 50.0f && nz < 64; z *= 1.7f) zs[nz++] = z;
    for (unsigned a = 0; a < sizeof ss / sizeof ss[0]; a++)
        for (unsigned b = 0; b < sizeof zcs / sizeof zcs[0]; b++)
            for (unsigned c = 0; c < sizeof pops / sizeof pops[0]; c++)
                for (unsigned d = 0; d < sizeof flats / sizeof flats[0]; d++)
                    for (int menus = 0; menus < 2; menus++) {
                        float vr[PVR_S3D_NCLASS][4], vl[PVR_S3D_NCLASS][4], vx[PVR_S3D_NCLASS][4];
                        pvr_s3d_vectors(ss[a], +1, zcs[b], pops[c], flats[d], menus, vr);
                        pvr_s3d_vectors(ss[a], -1, zcs[b], pops[c], flats[d], menus, vl);
                        pvr_s3d_vectors(ss[a], +1, zcs[b], pops[c], flats[d], menus, vx);
                        for (int k = 0; k < PVR_S3D_NCLASS; k++) {
                            CHECK(!memcmp(vr[k], vx[k], sizeof vr[k]), "vectors not deterministic");
                            CHECK(same(vl[k][0], -vr[k][0]), "class %d x: left %08X is not -right %08X", k,
                                  (unsigned)bits(vl[k][0]), (unsigned)bits(-vr[k][0]));
                            CHECK(same(vl[k][0], s3d_eye_sign(0) * vr[k][0]), "class %d x: e * x", k);
                            for (int m = 1; m < 4; m++)
                                CHECK(bits(vl[k][m]) == bits(vr[k][m]), "class %d component %d depends on the eye", k, m);
                            for (int i = 0; i < nz; i++) {
                                float ol = pvr_s3d_eval(vl[k], zs[i]), orr = pvr_s3d_eval(vr[k], zs[i]);
                                float nl = shift_new(vr[k], s3d_eye_sign(0), zs[i]);
                                float nr = shift_new(vr[k], s3d_eye_sign(1), zs[i]);
                                CHECK(same(ol, nl), "left shift s %g class %d z %g: %08X vs %08X", (double)ss[a],
                                      k, (double)zs[i], (unsigned)bits(ol), (unsigned)bits(nl));
                                CHECK(same(orr, nr), "right shift s %g class %d z %g", (double)ss[a], k,
                                      (double)zs[i]);
                            }
                        }
                    }
    /* the eye's uniform alone shifts nothing while the class vector is citro3d's zero copy */
    float zero[4] = {0, 0, 0, 0};
    for (int i = 0; i < nz; i++) {
        CHECK(shift_new(zero, 1.0f, zs[i]) == 0.0f, "zero vector shifts");
        CHECK(shift_new(zero, -1.0f, zs[i]) == 0.0f, "zero vector shifts");
    }
}

/* ---- 2. the pair's command buffer ---- */
static void check_pair(void) {
    uint32_t seed = 12345;
    for (int it = 0; it < 200000; it++) {
        seed = seed * 1103515245u + 12345u;
        uint32_t freew = (seed >> 3) % (600000u);
        seed = seed * 1103515245u + 12345u;
        uint32_t keep = (seed >> 5) % 8000u;
        seed = seed * 1103515245u + 12345u;
        uint32_t pre_l = (seed >> 7) % (S3D_PRE_WORDS + 1u); /* the left preamble (inside the left share) */
        seed = seed * 1103515245u + 12345u;
        uint32_t pre_r = (seed >> 7) % (S3D_PRE_WORDS + 1u);
        uint32_t share = s3d_left_share(freew, keep);
        CHECK((uint64_t)share * 2u + S3D_PRE_WORDS + keep + S3D_END_WORDS <= (uint64_t)freew || share == 0,
              "share %u too large (free %u keep %u)", (unsigned)share, (unsigned)freew, (unsigned)keep);
        /* the left eye's batch words end at most at the share (its preamble is counted inside it) */
        uint32_t s = share > pre_l ? share - pre_l : 0;
        if (share == 0) continue;
        uint32_t left_after = freew - pre_l - s - pre_r;
        CHECK(s3d_copy_fits(left_after, s, keep), "copy does not fit: free %u keep %u pre %u/%u S %u", (unsigned)freew,
              (unsigned)keep, (unsigned)pre_l, (unsigned)pre_r, (unsigned)s);
    }
    CHECK(s3d_left_share(0, 0) == 0 && s3d_left_share(1000, 0) == 0, "no room, no share");
    CHECK(!s3d_copy_fits(100, 100, 0) && s3d_copy_fits(356, 100, 0), "copy_fits edges");
}

/* ---- 3. the guard ---- */
static void mkfile(S3dGuardFile *f, int state, const char *build, unsigned combo, unsigned long frame, int why,
                   int notice) {
    memset(f, 0, sizeof *f);
    f->state = state;
    snprintf(f->build, sizeof f->build, "%s", build);
    f->combo = combo;
    f->frame = frame;
    f->why = why;
    f->notice = notice;
}

static int same_file(const S3dGuardFile *a, const S3dGuardFile *b) {
    return a->state == b->state && !strcmp(a->build, b->build) && a->combo == b->combo && a->frame == b->frame &&
           (a->state != S3DG_FILE_FAILED || (a->why == b->why && a->notice == b->notice));
}

static void check_text(void) {
    S3dGuardFile fs[6];
    mkfile(&fs[0], S3DG_FILE_TRYING, "b8567ca", 0, 0, 0, 0);
    mkfile(&fs[1], S3DG_FILE_OK, "b8567ca-dirty", 0x1FFF, 4294967295ul, 0, 0);
    mkfile(&fs[2], S3DG_FILE_FAILED, "v0.1.0-3-gabcdef0", 25, 18381, S3DG_WHY_FIRST, 1);
    mkfile(&fs[3], S3DG_FILE_FAILED, "x", 1, 2, S3DG_WHY_GPU_WAIT, 0);
    mkfile(&fs[4], S3DG_FILE_OK, "0123456789012345678901234567890123456789", 3, 4, 0, 0); /* 40: cut to 39 */
    mkfile(&fs[5], S3DG_FILE_TRYING, "a", 65535, 1, 0, 0);
    fs[4].build[S3DG_BUILD_MAX - 1] = 0;
    for (int i = 0; i < 6; i++) {
        char t[S3DG_TEXT_MAX], t2[S3DG_TEXT_MAX];
        int n = s3d_guard_format(&fs[i], t, sizeof t);
        CHECK(n > 0 && n < S3DG_TEXT_MAX, "format %d: %d", i, n);
        S3dGuardFile g;
        CHECK(s3d_guard_parse(t, n, &g) == 1 && same_file(&g, &fs[i]), "round trip %d", i);
        /* every cut is damaged */
        for (int k = 0; k < n; k++) {
            S3dGuardFile h;
            CHECK(s3d_guard_parse(t, k, &h) == 0, "file %d cut at %d of %d parses", i, k, n);
        }
        /* every byte changed: damaged, or a file that formats back to exactly the changed text */
        static const char subs[] = {'\0', '\n', '\r', ' ', '=', '0', '9', 'x', '#', '~', (char)0xFF};
        for (int k = 0; k < n; k++)
            for (unsigned s = 0; s < sizeof subs; s++) {
                if (t[k] == subs[s]) continue;
                memcpy(t2, t, (size_t)n);
                t2[k] = subs[s];
                S3dGuardFile h;
                if (s3d_guard_parse(t2, n, &h)) {
                    char t3[S3DG_TEXT_MAX];
                    int n3 = s3d_guard_format(&h, t3, sizeof t3);
                    /* the head line's words are not checked (it is a comment); elsewhere the text must be exact */
                    const char *nl = memchr(t2, '\n', (size_t)n);
                    int head = nl ? (int)(nl - t2) : n;
                    CHECK(k < head || (n3 == n && !memcmp(t3, t2, (size_t)n)),
                          "file %d byte %d -> %02X parses as a different file", i, k, (unsigned)(unsigned char)subs[s]);
                }
            }
        /* trailing bytes after "# end" */
        memcpy(t2, t, (size_t)n);
        t2[n] = 'x';
        S3dGuardFile h;
        CHECK(s3d_guard_parse(t2, n + 1, &h) == 0, "trailing byte accepted");
    }
    /* CRLF line ends (an editor on a PC) are damaged: none */
    {
        const char *crlf = "# x\r\nstate=ok\r\nbuild=abc\r\ncombo=1\r\nframe=2\r\n# end\r\n";
        S3dGuardFile h;
        CHECK(s3d_guard_parse(crlf, (int)strlen(crlf), &h) == 0, "CRLF accepted");
        const char *lf = "# x\nstate=ok\nbuild=abc\ncombo=1\nframe=2\n# end\n";
        CHECK(s3d_guard_parse(lf, (int)strlen(lf), &h) == 1 && h.state == S3DG_FILE_OK && !strcmp(h.build, "abc"), "LF");
    }
    char w[S3DG_BUILD_MAX];
    s3d_guard_build_word("b8567ca 2026-12-02T22:08Z", w);
    CHECK(!strcmp(w, "b8567ca"), "build word");
    s3d_guard_build_word("", w);
    CHECK(!strcmp(w, ""), "empty build word");
    s3d_guard_build_word(NULL, w);
    CHECK(!strcmp(w, ""), "NULL build word");
    CHECK(s3d_guard_combo(0, 100, 0, 0, 1, 1, 1, 0, 0) != s3d_guard_combo(25, 100, 0, 0, 1, 1, 1, 0, 0), "combo: pop");
    CHECK(s3d_guard_combo(25, 100, 0, 0, 1, 1, 1, 0, 0) != s3d_guard_combo(25, 0, 0, 0, 1, 1, 1, 0, 0), "combo: flat");
    CHECK(s3d_guard_combo(0, 100, 0, 0, 1, 1, 1, 0, 0) != s3d_guard_combo(0, 100, 2, 0, 1, 1, 1, 0, 0), "combo: glow");
    CHECK(s3d_guard_combo(0, 100, 0, 0, 1, 1, 1, 0, 0) != s3d_guard_combo(0, 100, 0, 6, 1, 1, 1, 0, 0), "combo: edge");
    CHECK(s3d_guard_combo(0, 100, 0, 0, 1, 1, 1, 0, 0) != s3d_guard_combo(0, 100, 0, 0, 0, 1, 1, 0, 0), "combo: list");
    CHECK(s3d_guard_combo(0, 100, 0, 0, 1, 1, 1, 0, 0) != s3d_guard_combo(0, 100, 0, 0, 1, 0, 1, 0, 0) &&
              s3d_guard_combo(0, 100, 0, 0, 1, 1, 1, 0, 0) != s3d_guard_combo(0, 100, 0, 0, 1, 2, 1, 0, 0) &&
              s3d_guard_combo(0, 100, 0, 0, 1, 0, 1, 0, 0) != s3d_guard_combo(0, 100, 0, 0, 1, 2, 1, 0, 0), "combo: look");
    CHECK(s3d_guard_combo(0, 100, 0, 0, 1, 1, 1, 0, 0) != s3d_guard_combo(0, 100, 0, 0, 1, 1, 0, 0, 0), "combo: split");
    CHECK(s3d_guard_combo(0, 100, 0, 0, 1, 1, 1, 0, 0) != s3d_guard_combo(0, 100, 0, 0, 1, 1, 1, 1, 0), "combo: eye");
    CHECK(s3d_guard_combo(0, 100, 0, 0, 1, 1, 1, 0, 0) != s3d_guard_combo(0, 100, 0, 0, 1, 1, 1, 0, 1), "combo: wide");
    CHECK(s3d_guard_combo(50, 100, 3, 16, 3, 3, 1, 1, 1) <= S3DG_COMBO_MAX, "combo fits the file's limit");
    /* a file written before the wide bit names the same path as now with top800=0, supersampling off and on */
    CHECK(s3d_guard_combo(0, 100, 1, 0, 1, 1, 1, 0, 0) == 0xA980u && s3d_guard_combo(0, 100, 1, 0, 1, 1, 1, 1, 0) == 0x1A980u,
          "combo: the numbers of the builds before (%X, %X)", s3d_guard_combo(0, 100, 1, 0, 1, 1, 1, 0, 0),
          s3d_guard_combo(0, 100, 1, 0, 1, 1, 1, 1, 0));
    { /* the file holds the largest combo and refuses one above it */
        S3dGuardFile f, g;
        char t[S3DG_TEXT_MAX];
        mkfile(&f, S3DG_FILE_OK, "abc", S3DG_COMBO_MAX, 2, 0, 0);
        int n = s3d_guard_format(&f, t, sizeof t);
        CHECK(n > 0 && s3d_guard_parse(t, n, &g) && g.combo == S3DG_COMBO_MAX, "combo: the largest parses");
        f.combo = S3DG_COMBO_MAX + 1;
        n = s3d_guard_format(&f, t, sizeof t);
        CHECK(n > 0 && !s3d_guard_parse(t, n, &g), "combo: one above the limit is damaged");
    }
    { /* every field reaches its own bits: the combinations of the arguments' ranges give distinct numbers */
        static unsigned char seen[S3DG_COMBO_MAX + 1];
        int dup = 0;
        for (int pop = 0; pop <= 100; pop += 25)
            for (int fl = 0; fl < 2; fl++)
                for (int gl = 0; gl < 4; gl++)
                    for (int ed = 0; ed < 2; ed++)
                        for (int li = 0; li < 4; li++)
                            for (int lk = 0; lk < 4; lk++)
                                for (int sp = 0; sp < 2; sp++)
                                    for (int ey = 0; ey < 4; ey++) { /* eye, wide */
                                        unsigned c = s3d_guard_combo(pop, fl * 100, gl, ed * 6, li, lk, sp, ey & 1, ey >> 1);
                                        if (c > S3DG_COMBO_MAX || seen[c]++) dup++;
                                    }
        CHECK(!dup, "combo: %d combinations collide or overflow", dup);
    }
}

#define BID "b8567ca 2026-12-02T22:08Z"
#define BUILD "b8567ca"
#define COMBO 0x801u

/* one start: boot with the file (found = 1 when f), the boot's act applied as written (ok) */
static void boot(S3dGuard *g, const S3dGuardFile *f, int retry, int drill, S3dGuardAct *a) {
    s3d_guard_boot(g, BID, f ? 1 : 0, f, retry, drill, a);
    s3d_guard_written(g, a, 1);
}

/* the next 3D picture, its write made with the result wok; returns pair_next's answer */
static int next(S3dGuard *g, unsigned combo, int wok, S3dGuardAct *a) {
    int r = s3d_guard_pair_next(g, combo, 100, a);
    if (a->op) s3d_guard_written(g, a, wok);
    return r && (g->st == S3DG_TRYING || g->st == S3DG_GOOD);
}

/* The notice page's promise (s3d_guard_stop_lasts, warpmenu.c): after a stop at this start, the player told and the
 * file written as the session leaves it, the next start of the same build is stopped again exactly when the page
 * said so. Every start that stops: trying of this build and of another (its "failed" write made or failed), failed
 * with a notice of this build and of another, and a GPU wait in this session. */
static void check_stop_lasts(void) {
    S3dGuard g, n;
    S3dGuardAct a;
    S3dGuardFile f;
    for (int kind = 0; kind < 5; kind++)
        for (int other = 0; other < 2; other++)
            for (int wok = 0; wok < 2; wok++) {
                const char *b = other ? "0123abc" : BUILD;
                if (kind == 0) mkfile(&f, S3DG_FILE_TRYING, b, COMBO, 7, 0, 0);
                else if (kind == 1) mkfile(&f, S3DG_FILE_FAILED, b, COMBO, 7, S3DG_WHY_FIRST, 1);
                else if (kind == 2) mkfile(&f, S3DG_FILE_FAILED, b, COMBO, 7, S3DG_WHY_GPU_WAIT, 1);
                else if (kind == 3) mkfile(&f, S3DG_FILE_FAILED, b, COMBO, 7, S3DG_WHY_FIRST, 0);
                else mkfile(&f, S3DG_FILE_OK, b, COMBO, 7, 0, 0);
                s3d_guard_boot(&g, BID, 1, &f, 0, 0, &a);
                if (a.op) s3d_guard_written(&g, &a, wok);
                if (kind == 4) { /* a GPU wait in this session after the first picture */
                    if (next(&g, COMBO, 1, &a)) {
                        s3d_guard_gpu_stuck(&g, 50, &a);
                        if (a.op) s3d_guard_written(&g, &a, wok);
                    }
                }
                if (g.st != S3DG_STOPPED) continue;
                const int lasts = s3d_guard_stop_lasts(&g);
                if (g.notice) {
                    s3d_guard_notice_seen(&g, &a);
                    if (a.op) s3d_guard_written(&g, &a, 1);
                }
                s3d_guard_withdraw(&g, &a);
                if (a.op) s3d_guard_written(&g, &a, 1);
                /* the card now holds g.cur (the last write that was made) */
                s3d_guard_boot(&n, BID, 1, &g.cur, 0, 0, &a);
                CHECK((n.st == S3DG_STOPPED) == lasts,
                      "stop lasts: kind %d other %d write %d: the page says %s, the next start is %s", kind, other, wok,
                      lasts ? "it lasts" : "it tries again", s3d_guard_state_name(n.st));
            }
}

static void check_rules(void) {
    S3dGuard g;
    S3dGuardAct a;
    S3dGuardFile f;
    /* none: untried; the first picture writes trying (this build, the combo); four finished: ok */
    boot(&g, NULL, 0, 0, &a);
    CHECK(a.op == S3DG_ACT_NONE && g.st == S3DG_UNTRIED && !g.notice, "none: untried");
    CHECK(next(&g, COMBO, 1, &a) && a.op == S3DG_ACT_WRITE && a.f.state == S3DG_FILE_TRYING &&
              !strcmp(a.f.build, BUILD) && a.f.combo == COMBO && g.st == S3DG_TRYING,
          "first picture writes trying");
    CHECK(next(&g, COMBO, 1, &a) && a.op == S3DG_ACT_NONE, "no second write");
    for (int i = 0; i < S3DG_PAIRS_OK - 1; i++) {
        s3d_guard_pair_done(&g, &a);
        CHECK(a.op == S3DG_ACT_NONE, "ok too early (%d)", i);
    }
    s3d_guard_pair_done(&g, &a);
    CHECK(a.op == S3DG_ACT_WRITE && a.f.state == S3DG_FILE_OK && a.f.combo == COMBO, "ok after four");
    s3d_guard_written(&g, &a, 1);
    CHECK(g.st == S3DG_GOOD, "good");
    s3d_guard_pair_done(&g, &a);
    CHECK(a.op == S3DG_ACT_NONE, "nothing after ok");
    CHECK(next(&g, COMBO, 1, &a) && a.op == S3DG_ACT_NONE, "good: no write");
    s3d_guard_withdraw(&g, &a);
    CHECK(a.op == S3DG_ACT_NONE && g.st == S3DG_GOOD, "good: withdraw does nothing");
    /* other test keys re-arm */
    CHECK(next(&g, COMBO + 1, 1, &a) && a.op == S3DG_ACT_WRITE && a.f.state == S3DG_FILE_TRYING &&
              a.f.combo == COMBO + 1 && g.st == S3DG_TRYING,
          "new combo re-arms");
    { /* an "ok" of plain 3D (supersampling off) does not cover 3D beside supersampling (the
       * left eye on the plain target), nor the reverse, and the same for 3D beside the 800 dots, without and with
       * supersampling: the first pair of another path writes "trying" first */
        for (int k = 0; k < 4; k++)
            for (int m = 0; m < 4; m++) { /* eye (supersampling), wide (800 dots) */
                const unsigned was = s3d_guard_combo(0, 100, 0, 0, 1, 1, 1, k & 1, k >> 1);
                const unsigned now = s3d_guard_combo(0, 100, 0, 0, 1, 1, 1, m & 1, m >> 1);
                mkfile(&f, S3DG_FILE_OK, BUILD, was, 5, 0, 0);
                boot(&g, &f, 0, 0, &a);
                const int r = next(&g, now, 1, &a);
                if (k == m) CHECK(r && a.op == S3DG_ACT_NONE && g.st == S3DG_GOOD, "ok of path %d: the same path writes nothing", k);
                else
                    CHECK(r && a.op == S3DG_ACT_WRITE && a.f.state == S3DG_FILE_TRYING && g.st == S3DG_TRYING,
                          "ok of path %d: the first pair of path %d writes trying", k, m);
            }
    }

    /* ok of this build: good, no write; ok of another build: untried */
    mkfile(&f, S3DG_FILE_OK, BUILD, COMBO, 5, 0, 0);
    boot(&g, &f, 0, 0, &a);
    CHECK(a.op == S3DG_ACT_NONE && g.st == S3DG_GOOD, "ok of this build");
    CHECK(next(&g, COMBO, 1, &a) && a.op == S3DG_ACT_NONE, "ok of this build: no write");
    mkfile(&f, S3DG_FILE_OK, "0123abc", COMBO, 5, 0, 0);
    boot(&g, &f, 0, 0, &a);
    CHECK(a.op == S3DG_ACT_NONE && g.st == S3DG_UNTRIED, "ok of another build");
    CHECK(next(&g, COMBO, 1, &a) && a.op == S3DG_ACT_WRITE && a.f.state == S3DG_FILE_TRYING, "another build: trying");

    /* trying, this build or another: stopped, failed written with a notice, no 3D */
    for (int other = 0; other < 2; other++) {
        mkfile(&f, S3DG_FILE_TRYING, other ? "0123abc" : BUILD, COMBO, 777, 0, 0);
        boot(&g, &f, 0, 0, &a);
        CHECK(a.op == S3DG_ACT_WRITE && a.f.state == S3DG_FILE_FAILED && a.f.why == S3DG_WHY_FIRST && a.f.notice == 1 &&
                  a.f.frame == 777 && !strcmp(a.f.build, f.build) && g.st == S3DG_STOPPED && g.notice,
              "trying (other %d): stopped, failed first with a notice", other);
        CHECK(!next(&g, COMBO, 1, &a) && a.op == S3DG_ACT_NONE, "stopped: no 3D, no write");
        s3d_guard_withdraw(&g, &a);
        CHECK(a.op == S3DG_ACT_NONE && g.st == S3DG_STOPPED, "stopped: withdraw does nothing");
        s3d_guard_notice_seen(&g, &a);
        CHECK(a.op == S3DG_ACT_WRITE && a.f.state == S3DG_FILE_FAILED && a.f.notice == 0 && !g.notice, "notice seen");
        s3d_guard_written(&g, &a, 1);
        s3d_guard_notice_seen(&g, &a);
        CHECK(a.op == S3DG_ACT_NONE, "notice seen twice: one write");
    }
    /* a trying whose failed write fails: still stopped (the next start finds trying again) */
    mkfile(&f, S3DG_FILE_TRYING, BUILD, COMBO, 1, 0, 0);
    s3d_guard_boot(&g, BID, 1, &f, 0, 0, &a);
    s3d_guard_written(&g, &a, 0);
    CHECK(g.st == S3DG_STOPPED && g.notice && !next(&g, COMBO, 1, &a), "failed write of failed: stopped");

    /* failed: notice pending -> stopped and told; notice 0 -> stopped (this build) or untried (another) */
    mkfile(&f, S3DG_FILE_FAILED, "0123abc", COMBO, 9, S3DG_WHY_GPU_WAIT, 1);
    boot(&g, &f, 0, 0, &a);
    CHECK(a.op == S3DG_ACT_NONE && g.st == S3DG_STOPPED && g.notice, "failed, notice pending (another build)");
    mkfile(&f, S3DG_FILE_FAILED, BUILD, COMBO, 9, S3DG_WHY_FIRST, 0);
    boot(&g, &f, 0, 0, &a);
    CHECK(a.op == S3DG_ACT_NONE && g.st == S3DG_STOPPED && !g.notice, "failed of this build: silent stop");
    mkfile(&f, S3DG_FILE_FAILED, "0123abc", COMBO, 9, S3DG_WHY_FIRST, 0);
    boot(&g, &f, 0, 0, &a);
    CHECK(a.op == S3DG_ACT_NONE && g.st == S3DG_UNTRIED, "failed of another build: tried again");

    /* damaged or unreadable: untried */
    s3d_guard_boot(&g, BID, -1, NULL, 0, 0, &a);
    CHECK(a.op == S3DG_ACT_NONE && g.st == S3DG_UNTRIED, "damaged: untried");
    CHECK(next(&g, COMBO, 1, &a) && a.op == S3DG_ACT_WRITE, "damaged: trying written");
    s3d_guard_withdraw(&g, &a);
    CHECK(a.op == S3DG_ACT_DELETE && g.st == S3DG_UNTRIED, "damaged: withdraw deletes (none was readable)");

    /* the retry key: deleted, untried, even over trying */
    mkfile(&f, S3DG_FILE_TRYING, BUILD, COMBO, 1, 0, 0);
    boot(&g, &f, 1, 0, &a);
    CHECK(a.op == S3DG_ACT_DELETE && g.st == S3DG_UNTRIED && !g.notice, "retry key");
    boot(&g, NULL, 1, 0, &a);
    CHECK(a.op == S3DG_ACT_NONE && g.st == S3DG_UNTRIED, "retry key without a file");

    /* "trying" cannot be written: 3D off for the session, nothing drawn */
    boot(&g, NULL, 0, 0, &a);
    CHECK(!next(&g, COMBO, 0, &a) && g.st == S3DG_NOWRITE, "trying not written: no 3D");
    CHECK(!s3d_guard_pair_next(&g, COMBO, 1, &a) && a.op == S3DG_ACT_NONE, "nowrite stays");
    s3d_guard_retry(&g, &a);
    CHECK(a.op == S3DG_ACT_DELETE && g.st == S3DG_UNTRIED, "retry after nowrite");

    /* HOME / exit while trying, before four: the file as found (ok of another build), untried again */
    /* (the old file has the session's own combo: the common case after installing a new build, settings unchanged) */
    for (int fail = 0; fail < 2; fail++) {
        mkfile(&f, S3DG_FILE_OK, "0123abc", COMBO, 4, 0, 0);
        boot(&g, &f, 0, 0, &a);
        next(&g, COMBO, 1, &a);
        s3d_guard_pair_done(&g, &a);
        s3d_guard_withdraw(&g, &a);
        CHECK(a.op == S3DG_ACT_WRITE && same_file(&a.f, &f) && g.st == S3DG_UNTRIED, "withdraw: the file as found");
        s3d_guard_written(&g, &a, !fail);
        CHECK(g.st == S3DG_UNTRIED && !g.ok_due, "restored ok of another build (write %s): still untried",
              fail ? "failed" : "made");
        CHECK(next(&g, COMBO, 1, &a) && a.op == S3DG_ACT_WRITE && a.f.state == S3DG_FILE_TRYING &&
                  !strcmp(a.f.build, BUILD),
              "after withdraw: again");
    }
    /* a restored ok of this build (another combo): good for that combo only; this combo is guarded again */
    mkfile(&f, S3DG_FILE_OK, BUILD, COMBO + 1, 4, 0, 0);
    boot(&g, &f, 0, 0, &a);
    CHECK(next(&g, COMBO, 1, &a) && a.op == S3DG_ACT_WRITE && g.st == S3DG_TRYING, "ok of this build, other combo: trying");
    s3d_guard_withdraw(&g, &a);
    s3d_guard_written(&g, &a, 1);
    CHECK(next(&g, COMBO, 1, &a) && a.op == S3DG_ACT_WRITE && a.f.state == S3DG_FILE_TRYING,
          "restored ok of this build, other combo: this combo guarded again");
    /* withdraw without a file found: deleted */
    boot(&g, NULL, 0, 0, &a);
    next(&g, COMBO, 1, &a);
    s3d_guard_withdraw(&g, &a);
    CHECK(a.op == S3DG_ACT_DELETE, "withdraw: no file found -> deleted");

    /* ok cannot be written: made again at the withdraw, not at every picture */
    boot(&g, NULL, 0, 0, &a);
    next(&g, COMBO, 1, &a);
    for (int i = 0; i < S3DG_PAIRS_OK; i++) s3d_guard_pair_done(&g, &a);
    CHECK(a.op == S3DG_ACT_WRITE && a.f.state == S3DG_FILE_OK, "ok asked");
    s3d_guard_written(&g, &a, 0);
    CHECK(g.st == S3DG_TRYING && g.ok_due, "ok not written: due");
    s3d_guard_pair_done(&g, &a);
    CHECK(a.op == S3DG_ACT_NONE, "ok not asked again at every picture");
    CHECK(next(&g, COMBO, 1, &a) && a.op == S3DG_ACT_NONE, "pictures go on");
    s3d_guard_withdraw(&g, &a);
    CHECK(a.op == S3DG_ACT_WRITE && a.f.state == S3DG_FILE_OK && g.st == S3DG_GOOD, "ok at the withdraw");

    /* the GPU wait: failed with a notice, from trying or good; never while untried or stopped */
    boot(&g, NULL, 0, 0, &a);
    s3d_guard_gpu_stuck(&g, 50, &a);
    CHECK(a.op == S3DG_ACT_NONE && g.st == S3DG_UNTRIED, "gpu wait while untried: nothing");
    next(&g, COMBO, 1, &a);
    s3d_guard_gpu_stuck(&g, 50, &a);
    CHECK(a.op == S3DG_ACT_WRITE && a.f.state == S3DG_FILE_FAILED && a.f.why == S3DG_WHY_GPU_WAIT && a.f.notice == 1 &&
              a.f.frame == 50 && g.st == S3DG_STOPPED,
          "gpu wait while trying");
    s3d_guard_written(&g, &a, 1);
    CHECK(!next(&g, COMBO, 1, &a), "after the gpu wait: no 3D");
    mkfile(&f, S3DG_FILE_OK, BUILD, COMBO, 5, 0, 0);
    boot(&g, &f, 0, 0, &a);
    s3d_guard_gpu_stuck(&g, 60, &a);
    CHECK(a.op == S3DG_ACT_WRITE && a.f.state == S3DG_FILE_FAILED && g.st == S3DG_STOPPED, "gpu wait while good");
    s3d_guard_written(&g, &a, 1);
    /* the next start: stopped, told; the player's retry: deleted, 3D again (guarded again) */
    S3dGuardFile cur = g.cur;
    boot(&g, &cur, 0, 0, &a);
    CHECK(g.st == S3DG_STOPPED && g.notice && a.op == S3DG_ACT_NONE, "after a gpu wait: told at the next start");
    s3d_guard_retry(&g, &a);
    CHECK(a.op == S3DG_ACT_DELETE && g.st == S3DG_UNTRIED && !g.notice, "player's retry");
    s3d_guard_written(&g, &a, 1);
    CHECK(next(&g, COMBO, 1, &a) && a.op == S3DG_ACT_WRITE && a.f.state == S3DG_FILE_TRYING, "retry: guarded again");
    s3d_guard_retry(&g, &a);
    CHECK(a.op == S3DG_ACT_NONE && g.st == S3DG_TRYING, "retry does nothing while 3D works");

    /* the drill: trying written and left; no 3D picture this session; nothing withdraws it; the next start stops */
    boot(&g, NULL, 0, 1, &a);
    CHECK(!next(&g, COMBO, 1, &a) && a.op == S3DG_ACT_WRITE && a.f.state == S3DG_FILE_TRYING && g.st == S3DG_STOPPED,
          "drill: trying written, no 3D");
    cur = g.cur;
    s3d_guard_withdraw(&g, &a);
    CHECK(a.op == S3DG_ACT_NONE, "drill: not withdrawn");
    boot(&g, &cur, 0, 0, &a);
    CHECK(g.st == S3DG_STOPPED && g.notice && a.f.state == S3DG_FILE_FAILED, "after the drill: stopped and told");
}

/* ---- 4. the shader files ---- */
static char *slurp(const char *path, long *n) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    fseek(fp, 0, SEEK_END);
    *n = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    char *b = (char *)malloc((size_t)*n + 1);
    if (b && fread(b, 1, (size_t)*n, fp) != (size_t)*n) { free(b); b = NULL; }
    fclose(fp);
    if (b) b[*n] = 0;
    return b;
}

static void check_shaders(const char *p2d, const char *p3d) {
    long n2, n3;
    char *a = slurp(p2d, &n2), *b = slurp(p3d, &n3);
    CHECK(a && b, "cannot read %s or %s", p2d, p3d);
    if (!a || !b) return;
    char *out = (char *)malloc((size_t)n3 + 1);
    long o = 0;
    int in = 0, blocks = 0, bad = 0;
    for (long i = 0; i < n3;) {
        long e = i;
        while (e < n3 && b[e] != '\n') e++;
        long len = e - i, next = e < n3 ? e + 1 : e;
        if (!in && len >= 16 && !strncmp(b + i, "; ---- s3d begin", 16)) { in = 1; blocks++; }
        else if (in && len == 14 && !strncmp(b + i, "; ---- s3d end", 14)) in = 0;
        else if (!in) {
            memcpy(out + o, b + i, (size_t)(next - i));
            o += next - i;
        } else if (len >= 16 && !strncmp(b + i, "; ---- s3d begin", 16)) bad = 1;
        i = next;
    }
    CHECK(!in && !bad, "unbalanced s3d markers");
    CHECK(blocks == 3, "%d marked blocks, expected 3", blocks);
    CHECK(o == n2 && !memcmp(out, a, (size_t)n2), "pvr_gpu3d.v.pica without its marked blocks is not pvr_gpu.v.pica");
    free(out);
    free(a);
    free(b);
}

/* a start that did not read the file asks s3d_guard_boot_stops what the next reading start
 * will do (the Settings help's promise about the slider): stopped exactly when that start's s3d_guard_boot stops, and
 * nothing is written by the question */
static void check_boot_stops(void) {
    static const struct { int found, state, other, notice, retry, want; const char *what; } c[] = {
        {0, 0, 0, 0, 0, 0, "no file"},
        {-1, 0, 0, 0, 0, 0, "a damaged file"},
        {1, S3DG_FILE_TRYING, 0, 0, 0, 1, "trying of this build (a hang)"},
        {1, S3DG_FILE_TRYING, 1, 0, 0, 1, "trying of another build"},
        {1, S3DG_FILE_FAILED, 0, 0, 0, 1, "failed of this build"},
        {1, S3DG_FILE_FAILED, 0, 1, 0, 1, "failed of this build, notice due"},
        {1, S3DG_FILE_FAILED, 1, 0, 0, 0, "failed of another build, told"},
        {1, S3DG_FILE_FAILED, 1, 1, 0, 1, "failed of another build, notice due"},
        {1, S3DG_FILE_OK, 0, 0, 0, 0, "ok of this build"},
        {1, S3DG_FILE_OK, 1, 0, 0, 0, "ok of another build"},
        {1, S3DG_FILE_TRYING, 0, 0, 1, 0, "trying, with stereo_retry"},
        {1, S3DG_FILE_FAILED, 0, 0, 1, 0, "failed, with stereo_retry"},
    };
    for (size_t i = 0; i < sizeof c / sizeof *c; i++) {
        S3dGuardFile f;
        mkfile(&f, c[i].state, c[i].other ? "0000000" : BUILD, COMBO, 7, c[i].state == S3DG_FILE_FAILED ? S3DG_WHY_FIRST : 0,
               c[i].notice);
        const S3dGuardFile keep = f;
        const int r = s3d_guard_boot_stops(BID, c[i].found, c[i].found == 1 ? &f : NULL, c[i].retry, 0);
        S3dGuard g;
        S3dGuardAct a;
        s3d_guard_boot(&g, BID, c[i].found, c[i].found == 1 ? &f : NULL, c[i].retry, 0, &a);
        CHECK(r == c[i].want && r == (g.st == S3DG_STOPPED) && same_file(&f, &keep),
              "boot_stops: %s: %d, wanted %d (the next start's boot: %s)", c[i].what, r, c[i].want,
              s3d_guard_state_name(g.st));
    }
}

int main(int argc, char **argv) {
    check_eye();
    check_pair();
    check_text();
    check_rules();
    check_boot_stops();
    check_stop_lasts();
    if (argc >= 3) check_shaders(argv[1], argv[2]);
    printf("%s: %d checks, %d failed%s\n", g_fail ? "FAIL" : "OK", g_checks, g_fail,
           argc >= 3 ? "" : " (shader files not given: not compared)");
    return g_fail ? 1 : 0;
}

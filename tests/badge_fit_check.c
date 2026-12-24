/* Check of the bottom screen's status line (source/platform/3ds/badge_fit.h, bottom_c3d.c bottom_ui_badge; host only,
 * no game data): every sentence the line can ever show is shown whole, by the line's own rule (one line, or two at
 * the same size), against the line's capacity: BADGE_GLYPHS glyphs for both lines and BADGE_LINE_CHARS characters a
 * line (the host's stand-in for the font's width; badge_fit.h says how it was chosen).
 *
 * The sentences are taken from where they are made, so that a new or longer one is held too:
 *   - the update check's (source/platform/3ds/update_core.c, called): every failure note, with the widest error code,
 *     and the note "Version %v is out: see the Menu" with the widest version;
 *   - the warp's lines (source/platform/3ds/playwarp.c wait_line and data_badge), the warp machine's words
 *     (source/core/game/warp.c warp_badge), the scene skip's hint and notes and the Settings save notes
 *     (source/platform/3ds/warpmenu.c warpmenu_badge, k_note_scene, k_note_movie, the g_bnote lines): every string
 *     literal of those bodies, read from the source text, each %s filled with the longest character name (or its
 *     possessive) of warp_targets.c.
 * Then: the owner's sentence word for word, and planted sentences that must fail (too many glyphs, a line with no
 * space to break at, three lines' worth), so that the check itself is shown to bite.
 * Exit code: 1 if any check failed. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "platform/3ds/badge_fit.h"
#include "platform/3ds/update_core.h"

static int g_fail, g_checks, g_sentences;
#define CHECK(c, ...)                                                                                                  \
    do {                                                                                                               \
        g_checks++;                                                                                                    \
        if (!(c)) {                                                                                                    \
            g_fail++;                                                                                                  \
            printf("FAIL line %d: ", __LINE__);                                                                       \
            printf(__VA_ARGS__);                                                                                       \
            printf("\n");                                                                                              \
        }                                                                                                              \
    } while (0)

static const float ROOM = (float)BADGE_LINE_CHARS;

static void hold(const char *s, const char *from) {
    g_sentences++;
    CHECK(badge_fits(s, ROOM, badge_width_chars, NULL), "%s: \"%s\" (%d glyphs, %d characters) is not shown whole", from,
          s, badge_glyphs(s), badge_chars(s, (int)strlen(s)));
}

static char *slurp(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *b = (char *)malloc((size_t)n + 1);
    if (!b || fread(b, 1, (size_t)n, f) != (size_t)n) {
        fclose(f);
        free(b);
        return NULL;
    }
    b[n] = 0;
    fclose(f);
    return b;
}

/* the longest character name and possessive (warp_targets.c), for the %s of the warp's lines */
static char g_name[32], g_poss[40];

/* one literal (with adjacent ones joined) starting at *p (a '"'); its text into out; *p after it */
static void literal(const char **p, char *out, size_t cap) {
    size_t n = 0;
    const char *s = *p;
    for (;;) {
        if (*s != '"') break;
        s++;
        while (*s && *s != '"') {
            char c = *s++;
            if (c == '\\' && *s) {
                char e = *s++;
                c = e == 'n' ? '\n' : e == 't' ? '\t' : e;
            }
            if (n + 1 < cap) out[n++] = c;
        }
        if (*s == '"') s++;
        const char *t = s; /* adjacent literal (only white space between) */
        while (*t == ' ' || *t == '\n' || *t == '\r' || *t == '\t') t++;
        if (*t != '"') break;
        s = t;
    }
    out[n] = 0;
    *p = s;
}

/* each literal in [b, e): %s filled with the name (or the possessive, when the format's argument is one) */
static int hold_literals(const char *b, const char *e, const char *from) {
    int k = 0;
    for (const char *p = b; p < e;) {
        if (p[0] == '/' && p[1] == '*') { /* a comment */
            const char *q = strstr(p + 2, "*/");
            p = q ? q + 2 : e;
            continue;
        }
        if (p[0] == '/' && p[1] == '/') {
            while (p < e && *p != '\n') p++;
            continue;
        }
        if (*p == '\'') { /* a character literal */
            p += p[1] == '\\' ? 4 : 3;
            continue;
        }
        if (*p != '"') {
            p++;
            continue;
        }
        char lit[256], s[512];
        literal(&p, lit, sizeof lit);
        if (!lit[0]) continue;
        /* the argument after the format: possessive or name */
        const char *after = p;
        const int poss = !strncmp(after, ", data_char_possessive", 22);
        size_t o = 0;
        for (const char *q = lit; *q && o + 64 < sizeof s; q++) {
            if (q[0] == '%' && q[1] == 's') {
                o += (size_t)snprintf(s + o, sizeof s - o, "%s", poss ? g_poss : g_name);
                q++;
            } else s[o++] = *q;
        }
        s[o] = 0;
        hold(s, from);
        k++;
    }
    return k;
}

/* the body of the function `sig` (its text up to "(") in src: [*b, *e) inside its braces; 0 when not found */
static int body(const char *src, const char *sig, const char **b, const char **e) {
    const char *p = strstr(src, sig);
    while (p) { /* a definition: the next of '{' and ';' is '{' */
        const char *br = strchr(p, '{'), *sc = strchr(p, ';');
        if (br && (!sc || br < sc)) {
            int depth = 0;
            const char *q = br;
            for (; *q; q++) {
                if (*q == '"') { /* skip a literal (its braces do not count) */
                    for (q++; *q && *q != '"'; q++)
                        if (*q == '\\' && q[1]) q++;
                    continue;
                }
                if (q[0] == '/' && q[1] == '*') {
                    const char *c = strstr(q + 2, "*/");
                    if (!c) return 0;
                    q = c + 1;
                    continue;
                }
                if (*q == '{') depth++;
                else if (*q == '}' && --depth == 0) break;
            }
            if (!*q) return 0;
            *b = br + 1;
            *e = q;
            return 1;
        }
        p = strstr(p + 1, sig);
    }
    return 0;
}

static int from_body(const char *src, const char *sig, const char *file) {
    const char *b, *e;
    if (!body(src, sig, &b, &e)) {
        CHECK(0, "%s: no body for \"%s\" (the check reads the sentences from it)", file, sig);
        return 0;
    }
    return hold_literals(b, e, sig);
}

/* every literal on the lines of src that start with (after white space) `lead` */
static int from_lines(const char *src, const char *lead, const char *file) {
    int k = 0;
    for (const char *p = strstr(src, lead); p; p = strstr(p + 1, lead)) {
        const char *e = strchr(p, ';');
        if (!e) break;
        k += hold_literals(p, e, lead);
    }
    if (!k) CHECK(0, "%s: no line with \"%s\"", file, lead);
    return k;
}

int main(void) {
    /* the names: the literals of warp_targets.c's warp_char_name, the longest (read, not linked: the file needs the
     * game's RAM) */
    {
        char *wt = slurp("source/core/game/warp_targets.c");
        const char *b, *e;
        int nn = 0;
        if (wt && body(wt, "const char *warp_char_name(", &b, &e))
            for (const char *p = b; p < e; p++)
                if (*p == '"') {
                    char n[64];
                    literal(&p, n, sizeof n);
                    nn++;
                    if (strlen(n) > strlen(g_name)) snprintf(g_name, sizeof g_name, "%s", n);
                    p--;
                }
        free(wt);
        CHECK(nn >= 6 && g_name[0], "the character names were not read (%d)", nn);
    }
    snprintf(g_poss, sizeof g_poss, "%s%s", g_name, g_name[0] && g_name[strlen(g_name) - 1] == 's' ? "'" : "'s");

    /* 1. the update check's notes, called */
    UpdTextArgs a;
    memset(&a, 0, sizeof a);
    a.err = 0xFFFFFFFFu; /* eight digits, the widest */
    int nf = 0;
    for (int r = 0; r < UPD_R_COUNT; r++) {
        char t[256];
        if (upd_fail_note_text((UpdResult)r, &a, t, sizeof t) > 0) {
            hold(t, "update failure note");
            nf++;
        }
    }
    CHECK(nf >= 6, "only %d failure notes found", nf);
    {
        char t[256];
        memset(&a, 0, sizeof a);
        a.newer.p[0] = 999; a.newer.p[1] = 999; a.newer.p[2] = 999; /* the widest version the notice can name */
        a.installed = a.newer;
        CHECK(upd_text(UPD_T_NOTE, &a, t, sizeof t) > 0, "no note text");
        hold(t, "update note");
    }

    /* 2. the warp's, the Menu's and the scene skip's lines, from the source */
    char *pw = slurp("source/platform/3ds/playwarp.c"), *wm = slurp("source/platform/3ds/warpmenu.c"),
         *wp = slurp("source/core/game/warp.c");
    CHECK(pw && wm && wp, "a source file could not be read (run from the repository's root)");
    if (pw && wm && wp) {
        int k1 = from_body(pw, "static const char *wait_line(", "playwarp.c");
        int k2 = from_body(pw, "const char *data_badge(", "playwarp.c");
        int k3 = from_body(wp, "const char *warp_badge(", "warp.c");
        int k4 = from_body(wm, "void warpmenu_badge(", "warpmenu.c");
        int k5 = from_lines(wm, "static const char k_note_", "warpmenu.c");
        int k6 = from_lines(wm, "g_bnote = r ?", "warpmenu.c");
        /* how many each must give at least (as of 2026-12-10: a scanner that finds less has lost its way) */
        CHECK(k1 >= 11 && k2 >= 10 && k3 >= 6 && k4 >= 2 && k5 >= 2 && k6 >= 2,
              "too few sentences read: wait_line %d, data_badge %d, warp_badge %d, warpmenu_badge %d, notes %d, "
              "save notes %d", k1, k2, k3, k4, k5, k6);
    }
    free(pw);
    free(wm);
    free(wp);

    /* 3. the owner's sentence, word for word, is the offline note and is shown whole */
    {
        char t[256];
        memset(&a, 0, sizeof a);
        CHECK(upd_fail_note_text(UPD_R_OFFLINE, &a, t, sizeof t) > 0 &&
                  !strcmp(t, "Could not check for updates. No wireless connection."),
              "the offline note is not the owner's sentence: %s", t);
        CHECK(badge_fits(t, ROOM, badge_width_chars, NULL), "the owner's sentence is cut");
        int k = badge_split(t, ROOM, badge_width_chars, NULL);
        CHECK(k == 28, "the owner's sentence breaks at %d, not after \"updates.\"", k);
    }

    /* 4. the check bites: planted sentences that cannot be shown whole */
    {
        static const char *const bad[] = {
            "Could not check for updates because the console says there is no wireless connection at all now", /* 3 lines */
            "Abcdefghijklmnopqrstuvwxyzabcdefghijklm", /* 39 characters, no space */
            "Abcdefghijklmnopqrstuvwxyzabcdefghijklmnop and so on", /* a half longer than a line */
        };
        for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++)
            CHECK(!badge_fits(bad[i], ROOM, badge_width_chars, NULL), "planted \"%s\" passes", bad[i]);
        char many[BADGE_TEXT_MAX + 8];
        memset(many, 'x', sizeof many - 1);
        many[sizeof many - 1] = 0;
        CHECK(!badge_fits(many, 1000.0f, badge_width_chars, NULL), "a sentence longer than the line's text passes");
        CHECK(badge_glyphs("a b  c") == 3 && badge_glyphs("\xc3\xa9t\xc3\xa9") == 3, "glyphs counted wrongly");
        CHECK(badge_split("short", ROOM, badge_width_chars, NULL) == -1, "a short sentence is broken");
    }

    printf("%s: badge_fit %d checks, %d sentences held, line %d characters, %d glyphs\n", g_fail ? "FAIL" : "OK",
           g_checks, g_sentences, BADGE_LINE_CHARS, BADGE_GLYPHS);
    return g_fail ? 1 : 0;
}

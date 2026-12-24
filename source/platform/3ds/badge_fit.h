#pragma once
/* The bottom screen's status line (bottom_c3d.c bottom_ui_badge): every sentence it can show is shown whole. Pure, no
 * system call (tests/badge_fit_check.c holds every such sentence against these numbers).
 *
 * The rule: a sentence that fits the line's width at the line's text size (0.55 of the system font) is one line; a
 * longer one is broken at the space that leaves the longer of its two lines shortest, and the pill grows to two lines
 * at the same size. Only a line that is still wider than the screen is drawn smaller (both lines at one size), as a
 * last resort. The console measures with the real font (bottom_ui_measure); the host check, which has no font, uses
 * BADGE_LINE_CHARS as a stand-in for the line's capacity in characters. It is an estimate, not a measurement: in an
 * emulator picture of the cut note (50 characters, drawn smaller than 0.55) the text took about 211 of the screen's 320
 * dots, so at 0.55 the line's room (about 300 dots) holds roughly 40 characters of ordinary text; 36 leaves room for
 * wide letters. A sentence that passes the host check with 36 and still measures too wide on the console is drawn
 * smaller, never cut.
 *
 * BADGE_GLYPHS: the line's glyph list (spaces take none), for both lines. A sentence with more glyphs than that would
 * be cut, which is what this header exists to prevent. */
#define BADGE_GLYPHS 96
#define BADGE_TEXT_MAX 128 /* bytes, with the 0 */
#define BADGE_LINE_CHARS 36

/* Glyphs a sentence needs (spaces take none). UTF-8 continuation bytes count with their first byte. */
static inline int badge_glyphs(const char *s) {
    int n = 0;
    for (; s && *s; s++)
        if (*s != ' ' && ((unsigned char)*s & 0xC0u) != 0x80u) n++;
    return n;
}

/* Characters of s[0..n) (UTF-8 continuation bytes not counted). */
static inline int badge_chars(const char *s, int n) {
    int c = 0;
    for (int i = 0; i < n && s[i]; i++)
        if (((unsigned char)s[i] & 0xC0u) != 0x80u) c++;
    return c;
}

/* Where to break s into two lines, by a width function width(s, n) of its first n bytes: -1 when it fits on one line
 * (width(s, all) <= room), else the index of the space whose two halves (the space itself on neither) leave the
 * longer one narrowest; -2 when s has no space to break at. */
static inline int badge_split(const char *s, float room, float (*width)(const char *, int, void *), void *ctx) {
    int len = 0;
    while (s[len]) len++;
    if (width(s, len, ctx) <= room) return -1;
    int best = -2;
    float bw = 0.0f;
    for (int i = 1; i < len - 1; i++) {
        if (s[i] != ' ') continue;
        float a = width(s, i, ctx), b = width(s + i + 1, len - i - 1, ctx), m = a > b ? a : b;
        if (best < 0 || m < bw) {
            best = i;
            bw = m;
        }
    }
    return best;
}

/* The host check's width: characters (BADGE_LINE_CHARS is the room). */
static inline float badge_width_chars(const char *s, int n, void *ctx) {
    (void)ctx;
    return (float)badge_chars(s, n);
}

/* 1 when s is shown whole by the rule with a line that holds `room` by `width`: at most BADGE_GLYPHS glyphs, shorter
 * than BADGE_TEXT_MAX, and one line or two lines that each fit. */
static inline int badge_fits(const char *s, float room, float (*width)(const char *, int, void *), void *ctx) {
    int len = 0;
    while (s[len]) len++;
    if (len >= BADGE_TEXT_MAX || badge_glyphs(s) > BADGE_GLYPHS) return 0;
    int k = badge_split(s, room, width, ctx);
    if (k == -1) return 1;
    if (k < 0) return 0;
    return width(s, k, ctx) <= room && width(s + k + 1, len - k - 1, ctx) <= room;
}

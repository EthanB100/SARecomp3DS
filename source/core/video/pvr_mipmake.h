#pragma once
/* Made levels (config mipmake; docs/design/rendering.md "Made levels"): smaller copies of a texture the game gives none
 * of its own. Without them the GPU reads the full picture for every pixel however far away the surface is, and texels
 * that lie far apart cost it dearly (Chaos 4's water). One copy of the arithmetic for the 3DS renderer (pvr_c3d.c), its
 * PC copy (rjcheck.c) and tests/mipmake_check.c. Pure. */
#include "core/video/ta.h"

/* The textures that get them: no chain of their own (TCW bit 31), one of the three 16-bit colour formats, not in scan
 * order (TCW bit 26 without VQ: text, films and pictures the game draws itself, all shown flat). Returns the number of
 * levels below the full picture, the last one 8 texels on its shorter side (the PICA's smallest); 0: none. */
static inline u32 pvr_made_levels(u32 tcw, u32 tsp) {
    if (tcw >> 31 || ((tcw >> 27) & 7u) > 2u || ((tcw >> 26) & 1u && !((tcw >> 30) & 1u))) return 0;
    const u32 w = (tsp >> 3) & 7u, h = tsp & 7u; /* 8 << w by 8 << h texels */
    return w < h ? w : h;
}

/* Who may be drawn with them. The levels of the two formats with alpha weigh the colour with it (below), so they give the
 * picture's light only where the chip weighs it too: blended by SRC_ALPHA with the texture's own alpha, or alpha tested.
 * Where the colour counts whatever the alpha says (light added ONE / ONE, an opaque polygon, the colour as the other
 * factor: 2, 3) the black of the holes is part of the light, and a level without it is brighter and closes the gaps: such a
 * polygon is drawn from the full picture. 565 has no alpha and one plain average for all. */
static inline int pvr_made_fits(u32 list, u32 tcw, u32 tsp) {
    if (((tcw >> 27) & 7u) == 1u) return 1;
    if ((tsp >> 19) & 1u) return 0; /* the texture's alpha is not used */
    return list == PVR_LIST_PUNCH || (list == PVR_LIST_TRANS && tsp >> 29 == 4u && ((tsp >> 27) & 3u) != 1u);
}

/* Texels of the levels 1 .. n below a w x h picture. */
static inline u32 pvr_made_texels(u32 w, u32 h, u32 n) {
    u32 s = 0;
    for (u32 lv = 1; lv <= n; lv++) s += (w >> lv) * (h >> lv);
    return s;
}

/* Four texels to one, in the PICA's 16-bit formats. The sums keep every channel apart in one word. up: what is added
 * before the division by four: 2 rounds a half up, 1 down; the levels take turns, so that a picture gets neither
 * lighter nor darker from level to level. */
static inline u32 made_565(const u16 *s, u32 up) { /* R 15-11, G 10-5, B 4-0 */
    const u32 m = 0x07E0F81Fu;
    u32 t = 0;
    for (int i = 0; i < 4; i++) t += (s[i] | (u32)s[i] << 16) & m;
    t = ((t + up * 0x00200801u) >> 2) & m;
    return (t | t >> 16) & 0xFFFFu;
}

/* R 15-11, G 10-6, B 5-1, A 0. The colour is that of the solid texels alone, so that no edge takes on the colour behind
 * the holes (black, as a rule); four holes keep their own. A texel is solid when three or four of them are, and of those
 * with two every other one (tie, a chequered pattern): so nothing gets thicker or thinner from level to level, and a fine
 * mesh stays one. */
static inline u32 made_5551(const u16 *s, u32 up, u32 tie) {
    const u32 m = 0x07C0F83Eu;
    const u32 n = (s[0] & 1u) + (s[1] & 1u) + (s[2] & 1u) + (s[3] & 1u);
    u32 t = 0;
    if (n == 4 || n == 0) {
        for (int i = 0; i < 4; i++) t += (s[i] | (u32)s[i] << 16) & m;
        t = ((t + up * 0x00400802u) >> 2) & m;
        return ((t | t >> 16) & 0xFFFEu) | (n != 0);
    }
    for (int i = 0; i < 4; i++)
        if (s[i] & 1u) t += (s[i] | (u32)s[i] << 16) & m;
    if (n == 2) t = ((t + (up - 1) * 0x00400802u) >> 1) & m;
    else if (n == 3) { /* channel by channel: a sum of three has no shift */
        const u32 r = (t >> 11) & 0x7Fu, g = (t >> 22) & 0x7Fu, b = (t >> 1) & 0x7Fu;
        t = ((r + 1) / 3) << 11 | ((g + 1) / 3) << 6 | ((b + 1) / 3) << 1;
    }
    return ((t | t >> 16) & 0xFFFEu) | (n + tie >= 3);
}

/* R 15-12, G 11-8, B 7-4, A 3-0. The colour is weighted with the alpha: what cannot be seen does not count. */
static inline u32 made_4444(const u16 *s, u32 up) {
    const u32 m = 0x0F0F0F0Fu; /* A in bits 0-3, G 8-11, B 16-19, R 24-27 */
    const u32 a0 = s[0] & 15u, a1 = s[1] & 15u, a2 = s[2] & 15u, a3 = s[3] & 15u, a = a0 + a1 + a2 + a3;
    u32 t = 0;
    if (a0 == a1 && a1 == a2 && a2 == a3) {
        for (int i = 0; i < 4; i++) t += (s[i] | (u32)s[i] << 12) & m;
        t = ((t + up * 0x01010101u) >> 2) & m;
        return (t | t >> 12) & 0xFFFFu;
    }
    u32 r = a >> 1, g = r, b = r; /* a > 0 here */
    for (int i = 0; i < 4; i++) {
        const u32 c = s[i], k = c & 15u;
        r += (c >> 12) * k;
        g += ((c >> 8) & 15u) * k;
        b += ((c >> 4) & 15u) * k;
    }
    const u32 k = 65536u / a + 1; /* one division for the three: exact for a <= 60 and sums up to 930 */
    return (r * k >> 16) << 12 | (g * k >> 16) << 8 | (b * k >> 16) << 4 | (a + up) >> 2;
}

/* Level lv (1, 2 ...) from the one above it: src w x h texels, both in the PICA's layout (tiles of 8x8, inside a tile the
 * bits of x and y in turn). Four neighbours lie side by side there, a tile of dst has four of src above it: nothing is
 * unpacked. fmt: the TCW's (0 = 1555, 1 = 565, 2 = 4444). */
static inline void pvr_made_down(u16 *dst, const u16 *src, u32 w, u32 h, u32 fmt, u32 lv) {
    const u32 up = lv & 1u ? 2 : 1, stw = w >> 3, tw = w >> 4, th = h >> 4;
    for (u32 y = 0; y < th; y++)
        for (u32 x = 0; x < tw; x++)
            for (u32 q = 0; q < 4; q++) {
                const u16 *s = src + ((2 * y + (q >> 1)) * stw + 2 * x + (q & 1u)) * 64;
                for (u32 k = 0; k < 16; k++, s += 4)
                    *dst++ = (u16)(fmt == 1 ? made_565(s, up) : fmt == 0 ? made_5551(s, up, (k ^ k >> 1) & 1u) : made_4444(s, up));
            }
}

/* When they are made. A texture's levels are worth making once the game has drawn it on something that is not flat (want)
 * and keeps it: at the first look at the texture (one a picture) that finds it unchanged. One that is rewritten waits
 * longer after each time, up to PVR_MADE_WAIT_MAX looks, so that an animated one is left as it is; one that had kept its
 * contents for PVR_MADE_CALM looks starts afresh. */
#define PVR_MADE_WAIT_MAX 32
#define PVR_MADE_CALM 64
typedef struct PvrMade {
    u8 n;    /* the levels that hold these contents */
    u8 room; /* the levels the texture's memory has room for */
    u8 want; /* drawn with them, or it would have been */
    u8 calm; /* looks since the contents came, up to 255 */
    u8 wait; /* looks to let pass first */
} PvrMade;

static inline void pvr_made_changed(PvrMade *m) { /* new contents */
    m->wait = (u8)(m->calm >= PVR_MADE_CALM ? 0 : !m->wait ? 2 : m->wait * 2 < PVR_MADE_WAIT_MAX ? m->wait * 2 : PVR_MADE_WAIT_MAX);
    m->n = m->want = m->calm = 0;
}
static inline void pvr_made_put_off(PvrMade *m) { /* no memory for them now */
    m->wait = PVR_MADE_WAIT_MAX;
    m->calm = 0;
}
static inline int pvr_made_due(PvrMade *m) { /* one look at an unchanged texture: make them now? */
    if (m->calm < 255) m->calm++;
    return !m->n && m->want && m->calm > m->wait;
}

/* The level bias they are drawn with, in 1/256 level. full: pvr_pic_flat_bias for the target, which brings the GPU's
 * choice on 240 rows to the Dreamcast's on 480 (0 where the target has them). key: 1 all of it, so that whatever the
 * Dreamcast would show at more than about .7 of its size stays the full picture; 2 half of it, softer. sharp: config
 * texsharp's bias, when it asks for more. D adjust is left out: the game cannot mean it for a texture without levels, the
 * bits are what the last model left. */
static inline s32 pvr_made_bias(int key, s32 full, s32 sharp) {
    const s32 b = key == 2 ? full / 2 : full;
    return b < sharp ? b : sharp;
}

/* The PICA's LOD word (as pvr_lod_word) for a texture of which n levels are made. */
static inline u32 pvr_made_word(u32 n, s32 bias) { return n ? ((u32)bias & 0x1FFFu) | n << 16 : 0; }

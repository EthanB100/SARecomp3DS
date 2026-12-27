#pragma once
/* The backdrop: the plane the Dreamcast's chip draws wherever nothing else is (docs/design/rendering.md, "Backdrop").
 *
 * The game gives it as three corners with a colour each (ISP_BACKGND_T), such as the sky of Ice Cap 2. The chip carries the
 * colour on evenly in x and y, so the picture's fourth corner needs none of its own: it follows from the other three.
 *
 * pvr_backdrop_corners gives the colours of the picture's four corners, wherever the three lie; drawn as two triangles
 * the plane comes out as on the Dreamcast. Used by the 3DS renderer's job, its copy on the PC (rjcheck.c) and the test. */
#include "core/video/ta.h"

/* The channel at bit sh of the backdrop's colour at (x, y), 0..255: the plane through its three corners. */
static inline u32 pvr_backdrop_at(const PvrVert *b, f32 area, f32 x, f32 y, int sh) {
    const f32 c0 = (f32)((b[0].col >> sh) & 0xFF), c1 = (f32)((b[1].col >> sh) & 0xFF) - c0, c2 = (f32)((b[2].col >> sh) & 0xFF) - c0;
    const f32 dx = x - b[0].x, dy = y - b[0].y;
    const f32 w1 = (dx * (b[2].y - b[0].y) - dy * (b[2].x - b[0].x)) / area;
    const f32 w2 = (dy * (b[1].x - b[0].x) - dx * (b[1].y - b[0].y)) / area;
    const f32 c = c0 + w1 * c1 + w2 * c2 + 0.5f;
    return c >= 255.0f ? 255 : c > 0.0f ? (u32)c : 0; /* not a number: 0 */
}

/* out: the opaque colours at (0, 0), (w, 0), (0, h) and (w, h) of a picture of w x h Dreamcast dots. even = 0 (config
 * backdrop), a picture without a backdrop, three equal colours and three corners on one line: one colour everywhere. */
static inline void pvr_backdrop_corners(const PvrFrame *f, f32 w, f32 h, int even, u32 out[4]) {
    const PvrVert *b = f->bg;
    const u32 c = 0xFF000000u | (f->has_bg ? b[0].col : 0);
    out[0] = out[1] = out[2] = out[3] = c;
    if (!even || !f->has_bg || !(((b[0].col ^ b[1].col) | (b[0].col ^ b[2].col)) & 0xFFFFFFu)) return;
    const f32 area = (b[1].x - b[0].x) * (b[2].y - b[0].y) - (b[2].x - b[0].x) * (b[1].y - b[0].y);
    if (!(area > 0.0f || area < 0.0f) || area - area != 0.0f) return; /* a line, or no numbers */
    for (int k = 0; k < 4; k++) {
        const f32 x = k & 1 ? w : 0.0f, y = k & 2 ? h : 0.0f;
        out[k] = 0xFF000000u | pvr_backdrop_at(b, area, x, y, 16) << 16 | pvr_backdrop_at(b, area, x, y, 8) << 8 | pvr_backdrop_at(b, area, x, y, 0);
    }
}

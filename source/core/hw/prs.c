/* PRS decompression, a port of tools/disc/prs.py (see there for the stream). */
#include "core/hw/prs.h"

typedef struct { const u8 *s; u32 n, i, ctrl, left; } PrsIn;

static int prs_bit(PrsIn *p, u32 *b) {
    if (!p->left) {
        if (p->i >= p->n) return 0;
        p->ctrl = p->s[p->i++];
        p->left = 8;
    }
    p->left--;
    *b = p->ctrl & 1;
    p->ctrl >>= 1;
    return 1;
}

u32 prs_decompress(const u8 *src, u32 n, u8 *dst, u32 cap) {
    PrsIn p = {src, n, 0, 0, 0};
    u32 o = 0, b;
    while (p.i < n) {
        if (!prs_bit(&p, &b)) return 0;
        if (b) { /* literal */
            if (p.i >= n) break;
            if (o >= cap) return 0;
            dst[o++] = src[p.i++];
            continue;
        }
        s32 off;
        u32 cnt;
        if (!prs_bit(&p, &b)) return 0;
        if (b) { /* long copy */
            if (p.i + 1 >= n) break;
            u32 w = src[p.i] | ((u32)src[p.i + 1] << 8);
            p.i += 2;
            if (!w) break; /* end of the stream */
            off = (s32)(w >> 3) - 8192;
            cnt = w & 7;
            if (!cnt) {
                if (p.i >= n) return 0;
                cnt = (u32)src[p.i++] + 1;
            } else {
                cnt += 2;
            }
        } else { /* short copy */
            u32 hi, lo;
            if (!prs_bit(&p, &hi) || !prs_bit(&p, &lo) || p.i >= n) return 0;
            cnt = ((hi << 1) | lo) + 2;
            off = (s32)src[p.i++] - 256;
        }
        if (o + cnt > cap) return 0;
        for (u32 k = 0; k < cnt; k++, o++) { /* overlapping copies repeat; before the start: zeros (prs.py) */
            s32 q = (s32)o + off;
            dst[o] = q >= 0 ? dst[q] : 0;
        }
    }
    return o;
}

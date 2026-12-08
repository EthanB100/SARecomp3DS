#!/usr/bin/env python3
"""mkbanner.py - minimal 3DS HOME-menu banner (.bnr = CBMD + CGFX + CWAV) without bannertool.

Port of bannertool's "makebanner" path: CGFX template + 256x128 RGBA4444 texture, LZ11-compressed,
followed by a PCM16 CWAV. The 0x1580-byte CGFX template (CGFX_TEMPLATE below) is copied from
bannertool source/3ds/data.h, used under the MIT License:

    Copyright (C) 2015-2017 Steveice10
    Copyright (C) 2024-2026 carstene1ns

    Permission is hereby granted, free of charge, to any person obtaining a copy of this software
    and associated documentation files (the "Software"), to deal in the Software without
    restriction, including without limitation the rights to use, copy, modify, merge, publish,
    distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in all copies or
    substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING
    BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
    NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
    DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
    OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

usage: python -I mkbanner.py out.bnr [image.rgba | --text "LINE1|LINE2|LINE3"] [--theme play|hwtest|stereo] [--sound FILE.wav]
       python -I mkbanner.py out.bnr --image FILE [--sound FILE.wav] [--plate X0,X1,Y0,Y1]
       image.rgba = raw 256x128 RGBA8888 (131072 bytes). Without an image a simple banner is drawn:
       a gradient (crimson "play", the app's and the default, purple "hwtest", the hardware test's, or teal
       "stereo", the two 3D apps', so the HOME Menu tells the apps apart; tools/packaging/build_cia.sh picks it)
       with up to three lines of text (A-Z, 0-9, '-', '.', space).
       --image FILE = a PNG or JPEG of any size (needs Pillow: tools/requirements.txt). It is fitted inside
       256x128 keeping its shape and centred (a 2:1 picture fills the banner, a square one is 128 pixels high);
       the rest is see-through. The texture has 16 levels per channel, so the colours are dithered. Not with
       --text or image.rgba; --theme does nothing then.
       --sound FILE.wav = the banner sound: 16-bit PCM, 32728 Hz, mono or stereo (the HOME Menu wants 2 channels),
       at most 3 seconds. Without it the banner has 0.25 s of silence.
       --plate X0,X1,Y0,Y1 = the size of the plate the texture is drawn on, in model units (about 9.75 screen pixels
       each); the default is the template's -13,13,-7.5,5.5 (26 x 13). build_cia.sh gives the app's picture
       -18,18,-8.5,9.5 (36 x 18, about 351 x 175 pixels) with --texture 512x256 (on that plate the default 256x128
       texture would be magnified about 1.37 times, which blurs it).
       python -I mkbanner.py out.bnr --image FILE --texture 512x256 [--format rgba4|rgba5551] [--plate ...]
       python -I mkbanner.py out.bnr --layers BACK FRONT [--depth Z] [--depth-camera D] [--texture ...] [--format ...]
       --texture WxH = the texture's size (powers of two, 8 to 1024; default 256x128). 512x256 on the 36 x 18 plate
       is about 1.46 texels a screen pixel, so the picture is never magnified (sharp). The HOME Menu takes a model of
       at most 512 KiB, which rules out 512x256 at 32 bits a texel.
       --format = rgba4 (the default: 16 levels a channel, colours dithered) or rgba5551 (32 levels, so a finer
       dither, but the alpha is on or off).
       --layers BACK FRONT = two pictures of the same size, each see-through where the other shows (e.g. the
       character and the logo laid out as in the flat picture): each is fitted as --image would be and drawn on its
       own plate, the front one --depth model units (default 6) nearer, so that it stands out with the 3D slider up.
       --depth-camera D shrinks the front plate by (D - Z) / D, its size on the screen for a perspective camera D
       units away (default 46, the camera of a 30-degree view at 9.75 pixels a unit; 0: not shrunk). One texture
       holds both layers. Depth 1 looks very subtle on a console: for cameras 30 to 60 units away
       and 5 to 10 pixels of parallax at infinity it is 0.1 to 0.4 pixels between the eyes; 6 is 0.6 to 2.5, 12 is
       1.2 to 6.7 (a few to about ten pixels is comfortable on this screen).
       Without --texture, --format and --layers the output for a given text or picture is the same, byte for byte,
       as without these options (with no text at all the default text is SONIC|ADVENTURE).
       Which way +z points on the console is not confirmed: if the logo stands behind, build with a negative
       --depth and --depth-camera 0 (the size camera assumes +z is nearer and would enlarge a negative depth).
       tools/packaging/bnrcheck.py reads a .bnr back, checks its structure and draws it as the HOME Menu would.
"""
import base64, math, os, struct, sys, zlib

CGFX_TEMPLATE = zlib.decompress(base64.b64decode(
    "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"
    "lSx2n5o6M78y3tFQZd5lPFPX7P8HXv4FzRrZ/A=="
))
assert len(CGFX_TEMPLATE) == 0x1580 and CGFX_TEMPLATE[:4] == b"CGFX"
W, H = 256, 128

# The template's model is one flat plate (a quad at z = 0) with the texture mapped 0..1 across it. Its size in model
# units is set by the x, y floats of its four vertices (vertex buffer: float xyz + float uv, stride 20) and by the
# shape's bounding box (centre y, size x and y); nothing else in the template refers to it.
PLATE_VERTS = (0x1508, 0x151C, 0x1530, 0x1544)    # vertices (x0,y0), (x1,y0), (x0,y1), (x1,y1)
PLATE_BOX_CENTRE_Y, PLATE_BOX_SIZE = 0xD9C, 0xDC8
DEPTH_DEFAULT, CAMERA_DEFAULT = 6.0, 46.0          # --layers: the front plate's depth and its size camera
PLATE_DEFAULT = (-13.0, 13.0, -7.5, 5.5)            # x0, x1, y0, y1: 26 x 13 units, about 253 x 127 screen pixels


def plate_template(x0, x1, y0, y1):
    """CGFX_TEMPLATE with the plate set to x0..x1, y0..y1 (model units). Fails if the template's plate is not the
    one PLATE_DEFAULT describes, so a changed template is never patched blindly."""
    t = bytearray(CGFX_TEMPLATE)
    d0, d1, e0, e1 = PLATE_DEFAULT
    old = [(d0, e0), (d1, e0), (d0, e1), (d1, e1)]
    assert [struct.unpack_from("<3f", t, o) for o in PLATE_VERTS] == [(x, y, 0.0) for x, y in old], \
        "CGFX template: the plate's vertices are not where mkbanner.py expects them"
    assert struct.unpack_from("<f", t, PLATE_BOX_CENTRE_Y)[0] == (e0 + e1) / 2 and \
        struct.unpack_from("<2f", t, PLATE_BOX_SIZE) == (d1 - d0, e1 - e0), \
        "CGFX template: the plate's bounding box is not where mkbanner.py expects it"
    if (x0, x1, y0, y1) == PLATE_DEFAULT:
        return bytes(t)
    for o, (x, y) in zip(PLATE_VERTS, ((x0, y0), (x1, y0), (x0, y1), (x1, y1))):
        struct.pack_into("<2f", t, o, x, y)
    struct.pack_into("<f", t, PLATE_BOX_CENTRE_Y, (y0 + y1) / 2)
    struct.pack_into("<2f", t, PLATE_BOX_SIZE, x1 - x0, y1 - y0)
    return bytes(t)

# 5x7 glyphs, one row per entry, bit 4 = leftmost pixel.
FONT = {
    'A': (0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11), 'B': (0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E),
    'C': (0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E), 'D': (0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E),
    'E': (0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F), 'F': (0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10),
    'G': (0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F), 'H': (0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11),
    'I': (0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E), 'J': (0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C),
    'K': (0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11), 'L': (0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F),
    'M': (0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11), 'N': (0x11, 0x11, 0x19, 0x15, 0x13, 0x11, 0x11),
    'O': (0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E), 'P': (0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10),
    'Q': (0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D), 'R': (0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11),
    'S': (0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E), 'T': (0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04),
    'U': (0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E), 'V': (0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04),
    'W': (0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A), 'X': (0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11),
    'Y': (0x11, 0x11, 0x11, 0x0A, 0x04, 0x04, 0x04), 'Z': (0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F),
    '0': (0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E), '1': (0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E),
    '2': (0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F), '3': (0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E),
    '4': (0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02), '5': (0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E),
    '6': (0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E), '7': (0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08),
    '8': (0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E), '9': (0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C),
    '-': (0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00), '.': (0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C),
    ' ': (0, 0, 0, 0, 0, 0, 0),
}


# top-to-bottom gradients (t = 0..1) of the banner themes
THEMES = {
    "play": lambda t: (int(0xC0 - 0x40 * t), int(0x20 - 0x10 * t), int(0x28 - 0x10 * t)),       # crimson
    "hwtest": lambda t: (int(0x70 - 0x28 * t), int(0x20 - 0x08 * t), int(0xB0 - 0x40 * t)),     # purple
    "stereo": lambda t: (int(0x10 - 0x08 * t), int(0x80 - 0x38 * t), int(0x88 - 0x30 * t)),     # teal
}


def draw_banner(lines, theme="play"):
    """Gradient (theme) with centred lines of text (largest scale that fits), yellow on a dark shadow."""
    px = bytearray(W * H * 4)
    for y in range(H):
        t = y / (H - 1)
        r, g, b = THEMES[theme](t)
        for x in range(W):
            p = (y * W + x) * 4
            px[p:p + 4] = bytes((r, g, b, 0xFF))

    def put(x, y, col):
        if 0 <= x < W and 0 <= y < H:
            p = (y * W + x) * 4
            px[p:p + 4] = bytes(col)

    lines = [l.upper() for l in lines if l][:3]
    scales = []
    for l in lines:
        s = 4
        while s > 1 and len(l) * 6 * s - s > W - 16:
            s -= 1
        scales.append(s)
    total = sum(7 * s for s in scales) + 8 * (len(lines) - 1)
    y0 = (H - total) // 2
    for idx, (l, s) in enumerate(zip(lines, scales)):
        width = len(l) * 6 * s - s
        x0 = (W - width) // 2
        col = (0xFF, 0xE0, 0x30, 0xFF) if idx == 0 else (0xFF, 0xFF, 0xFF, 0xFF)
        for ci, ch in enumerate(l):
            glyph = FONT.get(ch, FONT[' '])
            for gy in range(7):
                for gx in range(5):
                    if glyph[gy] & (0x10 >> gx):
                        for dy in range(s):
                            for dx in range(s):
                                X, Y = x0 + ci * 6 * s + gx * s + dx, y0 + gy * s + dy
                                put(X + max(1, s // 2), Y + max(1, s // 2), (0x08, 0x10, 0x30, 0xFF))
            for gy in range(7):
                for gx in range(5):
                    if glyph[gy] & (0x10 >> gx):
                        for dy in range(s):
                            for dx in range(s):
                                put(x0 + ci * 6 * s + gx * s + dx, y0 + gy * s + dy, col)
        y0 += 7 * s + 8
    return bytes(px)


def tile_rgba4444(rgba):
    """bannertool image_data_to_tiles(RGBA4444): 8x8 Morton-swizzled tiles, u16 LE."""
    out = bytearray(W * H * 2)
    for y in range(H):
        for x in range(W):
            idx = (((y >> 3) * (W >> 3) + (x >> 3)) << 6) + (
                (x & 1) | ((y & 1) << 1) | ((x & 2) << 1) | ((y & 2) << 2) | ((x & 4) << 2) | ((y & 4) << 3))
            p = (y * W + x) * 4
            r, g, b, a = rgba[p], rgba[p + 1], rgba[p + 2], rgba[p + 3]
            c = ((r & 0xF0) << 8) | ((g & 0xF0) << 4) | (b & 0xF0) | (a >> 4)
            struct.pack_into("<H", out, idx * 2, c)
    return bytes(out)


# 4x4 ordered-dither (Bayer) thresholds, 0..15
BAYER4 = ((0, 8, 2, 10), (12, 4, 14, 6), (3, 11, 1, 9), (15, 7, 13, 5))

# Texture formats for --format: PICA format code, the DMP GL format and type the TXOB also names, bits per texel, the
# colour's top level, a colour level -> the byte the packer stores unchanged, an alpha byte -> the byte kept.
TEX_FORMATS = {
    "rgba4": (4, 0x6752, 0x8033, 16, 15, lambda l: l * 17, lambda a: (a * 15 + 127) // 255 * 17),
    "rgba5551": (2, 0x6752, 0x8034, 16, 31, lambda l: (l * 255 + 15) // 31, lambda a: 255 if a >= 128 else 0),
}
# The HOME Menu refuses a banner whose CGFX is larger than this once decompressed (3dbrew, CBMD).
CGFX_MAX = 0x80000


def tile_texture(rgba, w, h, fmt):
    """RGBA8888 bytes (already reduced by quantise) -> the texture as the GPU reads it: 8x8 Morton-swizzled tiles,
    u16 LE. For rgba4 at 256x128 this is tile_rgba4444."""
    out = bytearray(w * h * 2)
    for y in range(h):
        for x in range(w):
            idx = (((y >> 3) * (w >> 3) + (x >> 3)) << 6) + (
                (x & 1) | ((y & 1) << 1) | ((x & 2) << 1) | ((y & 2) << 2) | ((x & 4) << 2) | ((y & 4) << 3))
            p = (y * w + x) * 4
            r, g, b, a = rgba[p], rgba[p + 1], rgba[p + 2], rgba[p + 3]
            if fmt == "rgba4":
                c = ((r & 0xF0) << 8) | ((g & 0xF0) << 4) | (b & 0xF0) | (a >> 4)
            else:
                c = ((r >> 3) << 11) | ((g >> 3) << 6) | ((b >> 3) << 1) | (a >> 7)
            struct.pack_into("<H", out, idx * 2, c)
    return bytes(out)


# Where the template keeps what a larger texture or a second plate changes (offsets into CGFX_TEMPLATE; a relative
# pointer holds target - its own offset). The template's own values are asserted before anything is written.
CGFX_FILE_SIZE = 0x0C                    # the header's file size (0x11580)
IMAG = 0x14F8                            # the IMAG block: magic, size, then the data: indices, vertices, texture
IDX_FORMAT, IDX_LEN, IDX_PTR = 0xE08, 0xE10, 0xE14      # the face's index stream: GL_UNSIGNED_BYTE, 6, -> 0x1500
VTX_LEN, VTX_PTR, VTX_STRIDE = 0xE48, 0xE4C, 0xE58      # the interleaved vertex buffer: 0x50 bytes -> 0x1508, 20
TXOB_H, TXOB_W, TXOB_GLFMT, TXOB_GLTYPE, TXOB_MIPS, TXOB_FMT = 0x1024, 0x1028, 0x102C, 0x1030, 0x1034, 0x1040
IMG_H, IMG_W, IMG_LEN, IMG_PTR, IMG_BPP = 0x1048, 0x104C, 0x1050, 0x1054, 0x105C   # the TXOB's image: -> 0x1580
BOX_CENTRE, BOX_SIZE = 0xD98, 0xDC8      # the shape's bounding box: centre (x, y, z), size (x, y, z)
TEMPLATE_FIELDS = (                      # (offset, struct format, the template's value)
    (CGFX_FILE_SIZE, "<I", 0x11580), (IMAG, "<4sI", (b"IMAG", 0x10088)),
    (IDX_FORMAT, "<I", 0x1401), (IDX_LEN, "<I", 6), (IDX_PTR, "<I", 0x1500 - IDX_PTR),
    (VTX_LEN, "<I", 0x50), (VTX_PTR, "<I", 0x1508 - VTX_PTR), (VTX_STRIDE, "<I", 20),
    (TXOB_H, "<I", 128), (TXOB_W, "<I", 256), (TXOB_GLFMT, "<I", 0x6752), (TXOB_GLTYPE, "<I", 0x8033),
    (TXOB_MIPS, "<I", 1), (TXOB_FMT, "<I", 4),
    (IMG_H, "<I", 128), (IMG_W, "<I", 256), (IMG_LEN, "<I", 0x10000), (IMG_PTR, "<I", 0x1580 - IMG_PTR),
    (IMG_BPP, "<I", 16), (BOX_CENTRE, "<3f", (0.0, -1.0, 0.0)), (BOX_SIZE, "<3f", (26.0, 13.0, 0.0)),
    (0x1500, "<6B", (0, 1, 2, 1, 3, 2)),
)


def build_cgfx(quads, tw, th, fmt, texture):
    """The template with its plate replaced by quads and its texture by texture (tw x th, fmt).

    quads: (x0, x1, y0, y1, z, u0, u1, v0, v1) each, model units and texture coordinates (v0 at y0, the bottom);
    drawn in this order in one draw call of the template's one material, so a later quad is drawn over an earlier
    one. The IMAG block is laid out as the template's: the u8 indices, the vertices 8-aligned (float xyz + uv), the
    texture 128-aligned. With the template's own plate, 256x128 and rgba4 the result is the template plus texture,
    byte for byte (plate_template)."""
    t = bytearray(CGFX_TEMPLATE)
    for o, f, v in TEMPLATE_FIELDS:
        got = struct.unpack_from(f, t, o)
        assert got == (v if isinstance(v, tuple) else (v,)), "CGFX template: 0x%X is not what mkbanner.py expects" % o
    pica, glfmt, gltype, bpp = TEX_FORMATS[fmt][:4]
    assert len(texture) == tw * th * bpp // 8 and len(quads) * 4 <= 256
    idx = bytes(b + 4 * q for q in range(len(quads)) for b in (0, 1, 2, 1, 3, 2))
    vtx = b"".join(struct.pack("<5f", x, y, z, u, v)
                   for x0, x1, y0, y1, z, u0, u1, v0, v1 in quads
                   for x, y, u, v in ((x0, y0, u0, v0), (x1, y0, u1, v0), (x0, y1, u0, v1), (x1, y1, u1, v1)))
    data = IMAG + 8
    vtx_off = data + (len(idx) + 7) // 8 * 8
    tex_off = (vtx_off + len(vtx) + 0x7F) // 0x80 * 0x80
    t = t[:data] + idx
    t += bytes(vtx_off - len(t)) + vtx
    t += bytes(tex_off - len(t)) + texture
    struct.pack_into("<I", t, CGFX_FILE_SIZE, len(t))
    struct.pack_into("<I", t, IMAG + 4, len(t) - IMAG)
    struct.pack_into("<II", t, IDX_LEN, len(idx), data - IDX_PTR)
    struct.pack_into("<II", t, VTX_LEN, len(vtx), vtx_off - VTX_PTR)
    struct.pack_into("<II", t, TXOB_H, th, tw)
    struct.pack_into("<II", t, TXOB_GLFMT, glfmt, gltype)
    struct.pack_into("<I", t, TXOB_FMT, pica)
    struct.pack_into("<IIII", t, IMG_H, th, tw, len(texture), tex_off - IMG_PTR)
    struct.pack_into("<I", t, IMG_BPP, bpp)
    xs = [x for q in quads for x in q[0:2]]
    ys = [y for q in quads for y in q[2:4]]
    zs = [q[4] for q in quads]
    lo, hi = (min(xs), min(ys), min(zs)), (max(xs), max(ys), max(zs))
    struct.pack_into("<3f", t, BOX_CENTRE, *((a + b) / 2 for a, b in zip(lo, hi)))
    struct.pack_into("<3f", t, BOX_SIZE, *(b - a for a, b in zip(lo, hi)))
    if len(t) > CGFX_MAX:
        sys.exit("the banner's model is %d bytes, the HOME Menu takes at most %d: use a smaller --texture"
                 % (len(t), CGFX_MAX))
    return bytes(t)


LAYER_MARGIN = 2   # see-through texels kept round each layer's part of the texture, for the texture filter


def layered_texture(back, front, tw, th, fmt, plate, depth, camera):
    """Two pictures of the same size (the back layer and the front layer, each see-through where the other one
    shows) -> (texture, quads). Each is fitted into tw x th as --image would be; the part of each that is not
    see-through (plus LAYER_MARGIN) is packed into one texture, the back's above the front's (or beside it), and
    drawn on a quad of its own: the back at z 0, the front at z depth, both where they lie on the plate. camera
    (model units, 0 = off) shrinks the front quad by (camera - depth) / camera about the model's origin, which
    makes it the same size on the screen for a perspective camera that far away."""
    ims = [open_picture(p, "--layers") for p in (back, front)]
    if ims[0].size != ims[1].size:
        sys.exit("--layers: the two pictures must be the same size (%dx%d and %dx%d)" % (ims[0].size + ims[1].size))
    alpha_byte = TEX_FORMATS[fmt][6]
    frames, rects = [], []
    for im in ims:
        px = fit_picture(im, tw, th)
        xs = [i % tw for i in range(tw * th) if alpha_byte(px[i][3])]
        ys = [i // tw for i in range(tw * th) if alpha_byte(px[i][3])]
        if not xs:
            sys.exit("--layers: a picture is see-through everywhere")
        # whole 4x4 dither cells (start and size multiples of 4), so each texel keeps the dither threshold it has
        # in the flat picture: where the layers do not overlap, the texels are the flat picture's
        x0, y0 = max(0, min(xs) - LAYER_MARGIN) & ~3, max(0, min(ys) - LAYER_MARGIN) & ~3
        x1, y1 = min(tw, max(xs) + 1 + LAYER_MARGIN), min(th, max(ys) + 1 + LAYER_MARGIN)
        rects.append((x0, y0, min(tw, x0 + (x1 - x0 + 3 & ~3)), min(th, y0 + (y1 - y0 + 3 & ~3))))
        frames.append(px)
    sizes = [(x1 - x0, y1 - y0) for x0, y0, x1, y1 in rects]
    if sizes[0][1] + sizes[1][1] <= th and max(sizes[0][0], sizes[1][0]) <= tw:
        places = ((0, 0), (0, sizes[0][1]))                     # the front's part below the back's
    elif sizes[0][0] + sizes[1][0] <= tw and max(sizes[0][1], sizes[1][1]) <= th:
        places = ((0, 0), (sizes[0][0], 0))                     # beside it
    else:
        sys.exit("--layers: the two layers' parts (%dx%d and %dx%d texels) do not fit together in %dx%d: use a "
                 "larger --texture" % (sizes[0] + sizes[1] + (tw, th)))
    tex = [[0, 0, 0, 0] for _ in range(tw * th)]
    X0, X1, Y0, Y1 = plate
    quads = []
    for px, (fx0, fy0, fx1, fy1), (tx0, ty0), z in zip(frames, rects, places, (0.0, depth)):
        for y in range(fy0, fy1):
            for x in range(fx0, fx1):
                tex[(ty0 + y - fy0) * tw + tx0 + x - fx0] = px[y * tw + x]
        s = (camera - z) / camera if camera else 1.0
        quads.append((s * (X0 + fx0 / tw * (X1 - X0)), s * (X0 + fx1 / tw * (X1 - X0)),
                      s * (Y1 - fy1 / th * (Y1 - Y0)), s * (Y1 - fy0 / th * (Y1 - Y0)), z,
                      tx0 / tw, (tx0 + fx1 - fx0) / tw, 1 - (ty0 + fy1 - fy0) / th, 1 - ty0 / th))
    return tile_texture(quantise(tex, tw, th, fmt), tw, th, fmt), quads


def load_image(path, w=W, h=H, fmt="rgba4"):
    """A PNG or JPEG of any size -> w x h RGBA8888 bytes for tile_rgba4444 (or tile_texture with fmt).

    The picture is fitted inside w x h (256x128 unless --texture says otherwise) keeping its shape (Lanczos) and
    centred; around it the banner is see-through (alpha 0). Its own alpha is kept. The colour of see-through texels
    is bled outward from the picture's edge, so the console's texture filtering does not darken that edge. Every
    channel is reduced to the texture format's levels here (TEX_FORMATS: colour with a 4x4 ordered dither, so
    gradients do not band; alpha to the nearest level) and written so that the packer stores it unchanged."""
    px = fit_picture(open_picture(path, "--image"), w, h)
    return quantise(px, w, h, fmt)


def open_picture(path, what):
    """A PNG or JPEG as a Pillow RGBA picture (stops with a message if it cannot be read)."""
    try:
        from PIL import Image, ImageOps
    except ImportError:
        sys.exit("mkbanner.py %s needs Pillow: python -m pip install -r tools/requirements.txt" % what)
    if not os.path.isfile(path):
        sys.exit("%s: no such file: %s" % (what, path))
    try:
        im = Image.open(path)
        im.load()
        if im.mode in ("I", "F") or im.mode.startswith("I;16"):
            # Pillow clips these to white instead of scaling them (a 16-bit greyscale PNG)
            raise ValueError("a %s picture: save it with 8 bits per channel" % im.mode)
        return ImageOps.exif_transpose(im).convert("RGBA")  # a camera JPEG's orientation tag is applied
    except Exception as e:  # Pillow raises several kinds for a file it cannot read
        sys.exit("%s: cannot read %s as a picture (%s)" % (what, path, e))


def fit_picture(im, W, H):
    """The picture fitted inside W x H keeping its shape and centred: a list of [r, g, b, a] per texel."""
    from PIL import Image
    w, h = im.size
    scale = min(W / w, H / h)
    nw, nh = max(1, min(W, round(w * scale))), max(1, min(H, round(h * scale)))
    if (nw, nh) != (w, h):
        im = im.resize((nw, nh), Image.LANCZOS)          # Pillow resizes RGBA with premultiplied alpha
    x0, y0 = (W - nw) // 2, (H - nh) // 2
    src = im.tobytes()
    px = [[0, 0, 0, 0] for _ in range(W * H)]
    for y in range(nh):
        for x in range(nw):
            s = (y * nw + x) * 4
            px[(y0 + y) * W + x0 + x] = list(src[s:s + 4])
    return px


def quantise(px, W, H, fmt):
    """Texels [r, g, b, a] (0..255) -> RGBA8888 bytes reduced to the format's levels, see-through colour bled."""
    _, _, _, _, top, level_byte, alpha_byte = TEX_FORMATS[fmt]
    known = bytearray(W * H)
    for i in range(W * H):
        if alpha_byte(px[i][3]):                         # an alpha the texture keeps (level 1 or more)
            known[i] = 1

    # Bleed: layer by layer outward from the texels whose alpha the texture keeps, each unknown texel takes the mean
    # colour of its known 8-neighbours of the earlier layers (its alpha stays as it was: 0 outside the picture).
    frontier = [i for i in range(W * H) if not known[i] and _has_known(known, i, W, H)]
    while frontier:
        fill = []
        for i in frontier:
            x, y = i % W, i // W
            r = g = b = n = 0
            for dy in (-1, 0, 1):
                for dx in (-1, 0, 1):
                    X, Y = x + dx, y + dy
                    if (dx or dy) and 0 <= X < W and 0 <= Y < H and known[Y * W + X]:
                        q = px[Y * W + X]
                        r, g, b, n = r + q[0], g + q[1], b + q[2], n + 1
            fill.append((i, (r + n // 2) // n, (g + n // 2) // n, (b + n // 2) // n))
        nxt = set()
        for i, r, g, b in fill:
            px[i][0:3] = (r, g, b)
            known[i] = 1
        for i, _, _, _ in fill:
            x, y = i % W, i // W
            for dy in (-1, 0, 1):
                for dx in (-1, 0, 1):
                    X, Y = x + dx, y + dy
                    if 0 <= X < W and 0 <= Y < H and not known[Y * W + X]:
                        nxt.add(Y * W + X)
        frontier = sorted(nxt)

    out = bytearray(W * H * 4)
    for y in range(H):
        row = BAYER4[y & 3]
        for x in range(W):
            i = y * W + x
            r, g, b, a = px[i]
            t = (row[x & 3] + 0.5) / 16
            p = i * 4
            for c, v in enumerate((r, g, b)):
                out[p + c] = level_byte(min(top, int(v * top / 255 + t)))
            out[p + 3] = alpha_byte(a)
    return bytes(out)


def _has_known(known, i, W=W, H=H):
    """True when one of texel i's 8 neighbours is known: the first layer of the bleed."""
    x, y = i % W, i // W
    for dy in (-1, 0, 1):
        for dx in (-1, 0, 1):
            X, Y = x + dx, y + dy
            if (dx or dy) and 0 <= X < W and 0 <= Y < H and known[Y * W + X]:
                return True
    return False


def lz11_compress(src):
    """Greedy LZ11 (type 0x11) encoder: header 0x11 + 24-bit size, groups of 8 tokens."""
    n = len(src)
    out = bytearray([0x11, n & 0xFF, (n >> 8) & 0xFF, (n >> 16) & 0xFF])
    heads = {}
    i = 0
    while i < n:
        flag_pos = len(out)
        out.append(0)
        flags = 0
        for bit in range(8):
            if i >= n:
                break
            best_len, best_dist = 0, 0
            if i + 3 <= n:
                for j in reversed(heads.get(src[i:i + 3], [])[-64:]):
                    dist = i - j
                    if dist > 0x1000:
                        break
                    m = min(0x10110, n - i)
                    l = 3
                    while l < m and src[j + l] == src[i + l]:
                        l += 1
                    if l > best_len:
                        best_len, best_dist = l, dist
                        if l == m:
                            break
            if best_len >= 3:
                flags |= 0x80 >> bit
                d = best_dist - 1
                if best_len <= 0x10:
                    out += bytes([((best_len - 1) << 4) | (d >> 8), d & 0xFF])
                elif best_len <= 0x110:
                    l = best_len - 0x11
                    out += bytes([l >> 4, ((l & 0xF) << 4) | (d >> 8), d & 0xFF])
                else:
                    l = best_len - 0x111
                    out += bytes([0x10 | (l >> 12), (l >> 4) & 0xFF, ((l & 0xF) << 4) | (d >> 8), d & 0xFF])
                step = best_len
            else:
                out.append(src[i])
                step = 1
            for k in range(i, min(i + step, n - 2)):
                heads.setdefault(src[k:k + 3], []).append(k)
            i += step
        out[flag_pos] = flags
    while len(out) % 4:
        out.append(0)
    return bytes(out)


def lz11_decompress(src):
    assert src[0] == 0x11
    n = src[1] | (src[2] << 8) | (src[3] << 16)
    out = bytearray()
    p = 4
    while len(out) < n:
        flags = src[p]
        p += 1
        for bit in range(8):
            if len(out) >= n:
                break
            if flags & (0x80 >> bit):
                b0 = src[p]
                ind = b0 >> 4
                if ind == 0:
                    l = (((b0 & 0xF) << 4) | (src[p + 1] >> 4)) + 0x11
                    d = (((src[p + 1] & 0xF) << 8) | src[p + 2]) + 1
                    p += 3
                elif ind == 1:
                    l = (((b0 & 0xF) << 12) | (src[p + 1] << 4) | (src[p + 2] >> 4)) + 0x111
                    d = (((src[p + 2] & 0xF) << 8) | src[p + 3]) + 1
                    p += 4
                else:
                    l = ind + 1
                    d = (((b0 & 0xF) << 8) | src[p + 1]) + 1
                    p += 2
                for _ in range(l):
                    out.append(out[-d])
            else:
                out.append(src[p])
                p += 1
    return bytes(out)


def cwav_pcm16(channels, rate):
    """bannertool cwav_build() for PCM16, no loop. channels = list of equal-length sample lists (1 or 2);
    the DATA block holds the channels one after the other (not interleaved), as bannertool writes it."""
    n = len(channels)
    pad = -len(channels[0]) % 16                         # each channel's data a multiple of 0x20 bytes, so the
    channels = [list(ch) + [0] * pad for ch in channels]  # second channel starts 0x20-aligned like the first
    frames = len(channels[0])
    data = b"".join(struct.pack("<" + "h" * frames, *ch) for ch in channels)
    header_size = 0x40                                   # align(sizeof(CWAVHeader)=0x2C, 0x20)
    info_size = (0x20 + n * (8 + 0x14) + 0x1F) & ~0x1F   # 0x40 mono, 0x60 stereo
    data_size = ((8 + 0x1F) & ~0x1F) + len(data)
    total = header_size + info_size + data_size
    o = bytearray(total)
    struct.pack_into("<4sHHIIHH", o, 0, b"CWAV", 0xFEFF, header_size, 0x02010000, total, 2, 0)
    struct.pack_into("<HHII", o, 0x14, 0x7000, 0, header_size, info_size)
    struct.pack_into("<HHII", o, 0x20, 0x7001, 0, header_size + info_size, data_size)
    ib = header_size
    # INFO: magic, size, encoding=PCM16, loop=0, pad, rate, loopStart, loopEnd, reserved, channel count
    struct.pack_into("<4sIBBHIIIII", o, ib, b"INFO", info_size, 1, 0, 0, rate, 0, frames, 0, n)
    for c in range(n):                                   # channel-info refs (offsets relative to the count field)
        struct.pack_into("<HHI", o, ib + 0x20 + c * 8, 0x7100, 0, 4 + n * 8 + c * 0x14)
        struct.pack_into("<HHIHHII", o, ib + 0x20 + n * 8 + c * 0x14,
                         0x1F00, 0, 0x20 - 8 + c * frames * 2, 0, 0, 0xFFFFFFFF, 0)
    db = header_size + info_size
    struct.pack_into("<4sI", o, db, b"DATA", data_size)
    o[db + 0x20:db + 0x20 + len(data)] = data
    return bytes(o)


# HOME Menu limits for the banner sound (3dbrew CBMD: "The included BCWAV total channels must be 2, and the length
# of the audio must be 3 seconds or less, otherwise the sound will play incorrectly (beeping/clicking) or the
# model may fail to load"). bannertool itself checks nothing.
SOUND_MAX_SECONDS = 3.0
SOUND_RATE = 32728


def read_wav(path):
    """16-bit PCM WAV -> (rate, [channel sample lists]); refuses what the HOME Menu would not play right."""
    import wave
    import array
    with wave.open(path, "rb") as w:
        n, sw, rate, frames = w.getnchannels(), w.getsampwidth(), w.getframerate(), w.getnframes()
        raw = w.readframes(frames)
    assert sw == 2, "--sound: need 16-bit PCM"
    assert n in (1, 2), "--sound: need mono or stereo"
    assert rate == SOUND_RATE, "--sound: need %d Hz (resample it), got %d" % (SOUND_RATE, rate)
    assert frames > 0 and frames <= SOUND_MAX_SECONDS * rate,         "--sound: at most %.0f seconds (%d frames), got %d" % (SOUND_MAX_SECONDS, int(SOUND_MAX_SECONDS * rate), frames)
    a = array.array("h")
    a.frombytes(raw)
    if sys.byteorder == "big":
        a.byteswap()
    return rate, [list(a[c::n]) for c in range(n)]


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        sys.exit(1)
    out_path = sys.argv[1]
    args = sys.argv[2:]
    theme = "play"
    sound = None
    if "--sound" in args:
        i = args.index("--sound")
        assert i + 1 < len(args), "--sound FILE.wav"
        sound = args[i + 1]
        del args[i:i + 2]
    if "--theme" in args:
        i = args.index("--theme")
        theme = args[i + 1] if i + 1 < len(args) else ""
        assert theme in THEMES, "--theme: one of " + ", ".join(THEMES)
        del args[i:i + 2]
    plate = PLATE_DEFAULT
    if "--plate" in args:
        i = args.index("--plate")
        try:
            plate = tuple(float(v) for v in args[i + 1].split(","))
        except (IndexError, ValueError):
            plate = ()
        if len(plate) != 4 or not all(math.isfinite(v) and abs(v) <= 100 for v in plate) or \
                not (plate[0] < plate[1] and plate[2] < plate[3]):
            sys.exit("--plate X0,X1,Y0,Y1: four numbers in model units, at most 100 each way, X0 < X1 and Y0 < Y1")
        del args[i:i + 2]
    new = {}                                     # the options that need build_cgfx (a model unlike the template's)
    for opt, n in (("--texture", 1), ("--format", 1), ("--layers", 2), ("--depth", 1), ("--depth-camera", 1)):
        if opt in args:
            i = args.index(opt)
            if len(args[i + 1:i + 1 + n]) < n:
                sys.exit("%s: needs %d value%s" % (opt, n, "s" if n > 1 else ""))
            new[opt] = args[i + 1:i + 1 + n]
            del args[i:i + 1 + n]
    tw, th, fmt = W, H, "rgba4"
    if "--texture" in new:
        try:
            tw, th = (int(v) for v in new["--texture"][0].lower().split("x"))
        except ValueError:
            tw = th = 0
        if not all(v in (8, 16, 32, 64, 128, 256, 512, 1024) for v in (tw, th)):
            sys.exit("--texture WxH: each a power of two from 8 to 1024, e.g. 512x256")
    if "--format" in new:
        fmt = new["--format"][0]
        if fmt not in TEX_FORMATS:
            sys.exit("--format: one of " + ", ".join(TEX_FORMATS))
    depth, camera = DEPTH_DEFAULT, CAMERA_DEFAULT
    for opt in ("--depth", "--depth-camera"):
        if opt in new:
            try:
                v = float(new[opt][0])
            except ValueError:
                v = float("nan")
            if not (math.isfinite(v) and abs(v) <= 100):
                sys.exit("%s: a number of model units, at most 100 each way" % opt)
            if opt == "--depth":
                depth = v
            else:
                camera = v
    if ("--depth" in new or "--depth-camera" in new) and "--layers" not in new:
        sys.exit("--depth and --depth-camera go with --layers")
    if "--layers" in new and (abs(depth) < 0.05 or (camera and camera <= abs(depth))):
        sys.exit("--depth: at least 0.05 units either way (the two plates must not touch); --depth-camera, when "
                 "given, larger than the depth")
    image = None
    if "--image" in args:
        i = args.index("--image")
        if i + 1 >= len(args):
            sys.exit("--image FILE: a PNG or JPEG")
        image = args[i + 1]
        del args[i:i + 2]
        if args or "--layers" in new:
            sys.exit("--image cannot be combined with --layers, --text or a raw image (got: %s)" % " ".join(args))
    if new and image is None and "--layers" not in new:
        sys.exit("--texture and --format go with --image or --layers")
    if "--layers" in new:
        if args:
            sys.exit("--layers cannot be combined with --text or a raw image (got: %s)" % " ".join(args))
        texture, quads = layered_texture(*new["--layers"], tw, th, fmt, plate, depth, camera)
        cgfx = build_cgfx(quads, tw, th, fmt, texture)
    elif new:
        x0, x1, y0, y1 = plate
        cgfx = build_cgfx([(x0, x1, y0, y1, 0.0, 0.0, 1.0, 0.0, 1.0)], tw, th, fmt,
                          tile_texture(load_image(image, tw, th, fmt), tw, th, fmt))
    else:
        if image is not None:
            rgba = load_image(image)
        elif len(args) > 1 and args[0] == "--text":
            rgba = draw_banner(args[1].split("|"), theme)
        elif args:
            rgba = open(args[0], "rb").read()
            assert len(rgba) == W * H * 4, "need raw 256x128 RGBA8888"
        else:
            rgba = draw_banner(["SONIC", "ADVENTURE"], theme)
        cgfx = plate_template(*plate) + tile_rgba4444(rgba)
    assert struct.unpack_from("<I", cgfx, 0xC)[0] == len(cgfx)     # CGFX file-size field = 0x11580
    comp = lz11_compress(cgfx)
    assert lz11_decompress(comp) == cgfx
    if sound:
        rate, chans = read_wav(sound)
        cwav = cwav_pcm16(chans, rate)
    else:
        cwav = cwav_pcm16([[0] * 8192], 32728)                         # ~0.25 s of silence
    cwav_off = (0x88 + len(comp) + 0xF) & ~0xF                         # bnr_build() aligns before CWAV
    hdr = bytearray(0x88)
    struct.pack_into("<4sI", hdr, 0, b"CBMD", 0)
    struct.pack_into("<I", hdr, 0x8, 0x88)                             # common CGFX offset
    struct.pack_into("<I", hdr, 0x84, cwav_off)                        # CWAV offset
    bnr = bytes(hdr) + comp
    bnr += b"\0" * (cwav_off - len(bnr)) + cwav
    open(out_path, "wb").write(bnr)
    print("wrote %s: %d bytes (cgfx %d -> lz11 %d, cwav %d)" % (out_path, len(bnr), len(cgfx), len(comp), len(cwav)))


if __name__ == "__main__":
    main()

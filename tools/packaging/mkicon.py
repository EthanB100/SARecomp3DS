#!/usr/bin/env python3
"""mkicon.py - the HOME Menu icons (48x48 PNG, for smdhtool) of the two apps, so their entries can be told apart
at a glance.

usage: python -I tools/packaging/mkicon.py [outdir]      (default: cia/, next to cia/sarecomp3ds.rsf)
  icon.png            "SA" over "3DS"   on a crimson gradient (the app, "Sonic Adventure")
  icon-hwtest.png     "SA" over "TEST"  on a purple gradient (the hardware test, "SA 3DS hardware test")
  icon-3d.png         "SA" over "3D"    on a teal gradient (the 3D app, "Sonic Adventure 3D")
  icon-3d-hwtest.png  "3D" over "TEST"  on a teal gradient (the 3D hardware test, "SA 3DS hardware test (3D)")

The Makefile's ICON picks them. The app takes assets/icon.png when present, else icon.png; the 3D app takes
assets/icon-3d.png, else assets/icon.png, else icon-3d.png; the two hardware tests always take their own. No
dependencies: the glyphs and gradients are those of tools/packaging/mkbanner.py (the
same crimson, purple and teal as the CIA banners), the PNG is written with zlib. The icons are committed (a few
hundred bytes each): a clean checkout builds without running this.
"""
import importlib.util, os, struct, sys, zlib

HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("mkbanner", os.path.join(HERE, "mkbanner.py"))
mb = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mb)

N = 48


def make(theme, word, top="SA"):
    """The icon: the word top (large, yellow) over word (white) on the theme's gradient."""
    px = [[(0, 0, 0, 0)] * N for _ in range(N)]
    grad = mb.THEMES[theme]
    # rounded square with a light frame and the theme's gradient inside
    for y in range(N):
        for x in range(N):
            cx, cy = min(x, N - 1 - x), min(y, N - 1 - y)
            if cx < 1 and cy < 1:
                continue
            if cx < 2 and cy < 2 and (cx + cy) < 2:
                continue                                  # a rounded corner
            r, g, b = grad(y / (N - 1))
            if cx < 2 or cy < 2:
                px[y][x] = (0xF0, 0xF0, 0xF0, 0xFF)       # frame
            else:
                px[y][x] = (r, g, b, 0xFF)

    def put(x, y, col):
        if 2 <= x < N - 2 and 2 <= y < N - 2:
            px[y][x] = col

    def text(s, scale, y0):
        width = len(s) * 6 * scale - scale
        x0 = (N - width) // 2
        for shadow in (True, False):
            for ci, ch in enumerate(s):
                glyph = mb.FONT.get(ch, mb.FONT[' '])
                for gy in range(7):
                    for gx in range(5):
                        if glyph[gy] & (0x10 >> gx):
                            for dy in range(scale):
                                for dx in range(scale):
                                    X, Y = x0 + ci * 6 * scale + gx * scale + dx, y0 + gy * scale + dy
                                    if shadow:
                                        put(X + 1, Y + 1, (0x08, 0x10, 0x30, 0xFF))
                                    else:
                                        put(X, Y, (0xFF, 0xE0, 0x30, 0xFF) if scale > 2 else (0xFF, 0xFF, 0xFF, 0xFF))

    text(top, 3, 6)            # SA / 3D on top (33 px wide, 21 px tall)
    text(word, 2, 31)          # 3DS / TEST / 3D below (34 / 46 / 22 px wide, 14 px tall)
    return px


def write_png(path, px):
    raw = b"".join(b"\x00" + b"".join(bytes(p) for p in row) for row in px)

    def chunk(tag, data):
        c = struct.pack(">I", len(data)) + tag + data
        return c + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", N, N, 8, 6, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(png)
    print("wrote %s (%d bytes)" % (path, len(png)))


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "..", "..", "cia")
    os.makedirs(out, exist_ok=True)
    write_png(os.path.join(out, "icon.png"), make("play", "3DS"))
    write_png(os.path.join(out, "icon-hwtest.png"), make("hwtest", "TEST"))
    write_png(os.path.join(out, "icon-3d.png"), make("stereo", "3D"))
    write_png(os.path.join(out, "icon-3d-hwtest.png"), make("stereo", "TEST", top="3D"))


if __name__ == "__main__":
    main()

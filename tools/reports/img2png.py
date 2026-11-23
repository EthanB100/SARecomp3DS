#!/usr/bin/env python3
"""Pictures to PNG: the host runner's PPM dumps (P6, maxval 255) and the 3DS builds' 24-bit BMP shots. Standard
library only.

usage: python -I tools/reports/img2png.py FILE.ppm|FILE.bmp ...           each to FILE.png next to it
       python -I tools/reports/img2png.py IN OUT.png [SCALE]               one picture, SCALE: integer nearest-neighbour upscale
       python -I tools/reports/img2png.py --sheet OUT.png COLS IN ...      a contact sheet, COLS pictures a row

The host runner writes build/host/*.ppm (out.ppm, the SA_HUD_SPLIT pictures); the hardware test writes
shots/*.bmp into its run folder on the SD card. Both are pictures of the game: keep them out of git.
"""
import struct
import sys
import zlib


def read_bmp(path, b):
    """24-bit BMP, bottom-up or top-down: (w, h, rows of RGB bytes)."""
    off = struct.unpack_from("<I", b, 10)[0]
    w, h = struct.unpack_from("<ii", b, 18)
    bpp = struct.unpack_from("<H", b, 28)[0]
    if bpp != 24:
        raise ValueError("%s: only 24-bit BMP" % path)
    stride = (w * 3 + 3) & ~3
    rows = []
    for y in range(abs(h)):
        r = h - 1 - y if h > 0 else y
        s = b[off + r * stride: off + r * stride + w * 3]
        rows.append(bytes(x for i in range(0, len(s), 3) for x in (s[i + 2], s[i + 1], s[i])))
    return w, abs(h), rows


def read_ppm(path, b):
    """Binary PPM (P6, maxval 255; '#' comments in the header): (w, h, rows of RGB bytes)."""
    vals, pos = [], 2
    while len(vals) < 3:
        while pos < len(b) and b[pos:pos + 1].isspace():
            pos += 1
        if b[pos:pos + 1] == b"#":
            while pos < len(b) and b[pos:pos + 1] not in (b"\n", b"\r"):
                pos += 1
            continue
        start = pos
        while pos < len(b) and b[pos:pos + 1].isdigit():
            pos += 1
        if start == pos:
            raise ValueError("%s: bad PPM header" % path)
        vals.append(int(b[start:pos]))
    w, h, maxval = vals
    if maxval != 255:
        raise ValueError("%s: only maxval 255" % path)
    pos += 1  # the one whitespace byte after maxval
    if len(b) < pos + w * h * 3:
        raise ValueError("%s: truncated" % path)
    return w, h, [b[pos + y * w * 3: pos + (y + 1) * w * 3] for y in range(h)]


def read_image(path):
    with open(path, "rb") as f:
        b = f.read()
    if b[:2] == b"BM":
        return read_bmp(path, b)
    if b[:2] == b"P6":
        return read_ppm(path, b)
    raise ValueError("%s: neither a BMP nor a binary PPM (P6)" % path)


def write_png(path, w, h, rows):
    raw = b"".join(b"\x00" + r for r in rows)

    def chunk(t, d):
        c = struct.pack(">I", len(d)) + t + d
        return c + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)

    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(png)


def scale(w, h, rows, k):
    out = []
    for r in rows:
        line = b"".join(r[i:i + 3] * k for i in range(0, len(r), 3))
        out.extend([line] * k)
    return w * k, h * k, out


def sheet(out, cols, files):
    imgs = [read_image(f) for f in files]
    w, h = imgs[0][0], imgs[0][1]
    pad = 8
    n = len(imgs)
    rows_n = (n + cols - 1) // cols
    W, H = cols * w + (cols + 1) * pad, rows_n * h + (rows_n + 1) * pad
    canvas = [bytearray(b"\x20\x20\x28" * W) for _ in range(H)]
    for i, (iw, ih, rows) in enumerate(imgs):
        cx, cy = pad + (i % cols) * (w + pad), pad + (i // cols) * (h + pad)
        for y in range(min(ih, h)):
            canvas[cy + y][cx * 3:(cx + min(iw, w)) * 3] = rows[y][:min(iw, w) * 3]
    write_png(out, W, H, [bytes(r) for r in canvas])


def main():
    a = sys.argv[1:]
    if not a or a[0] in ("-h", "--help"):
        sys.exit(__doc__.split("\n\n")[1])
    try:
        if a[0] == "--sheet":
            if len(a) < 4:
                sys.exit("usage: img2png.py --sheet OUT.png COLS IN ...")
            sheet(a[1], int(a[2]), a[3:])
        elif len(a) >= 2 and a[1].lower().endswith(".png"):
            w, h, rows = read_image(a[0])
            k = int(a[2]) if len(a) > 2 else 1
            if k > 1:
                w, h, rows = scale(w, h, rows, k)
            write_png(a[1], w, h, rows)
        else:
            for p in a:
                write_png(p.rsplit(".", 1)[0] + ".png", *read_image(p))
    except (OSError, ValueError, struct.error) as e:
        sys.exit("img2png: %s" % e)


if __name__ == "__main__":
    main()

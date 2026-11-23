#!/usr/bin/env python3
"""Bottom-screen background pictures for the 3DS port (sdmc:/3ds/sarecomp/bottom/).

Converts pictures (PNG, JPG, anything Pillow reads; any size) into the files
the 3DS build loads for the current level (source/platform/3ds/bottom_c3d.c,
format in source/core/game/bottom_info.h):

  1. centre-crop to 4:3, then scale to 320x240 (the bottom screen);
  2. adaptive contrast (default): a gentle overall dim (0.85) plus soft dark
     bands behind the HUD rows (top: time, rings, boss gauge; bottom: lives,
     fps) and, in action stages, behind the progress bar in the middle, each
     only as strong as this picture needs for white text to reach about 4.5:1
     contrast (bright snow or sky gets strong bands, dark pictures almost none);
     --contrast off with --dim F uses one fixed brightness factor instead;
  3. RGB565 with a 4x4 ordered dither, laid out as the PICA200 samples it
     (8x8 Morton tiles of a 512x256 texture, rows bottom-up), so the 3DS reads
     each file straight into its texture with one SD read and no conversion.

Input names (the folder may mix both kinds; other files are skipped):
  NN_anything.png         NN = number in the list below (01-37), e.g. 01_emerald_coast.png
  Anything (LL).jpg       LL = SA's level number in brackets, e.g. "Ice cap (8).jpg"
  ..._act2 / "... act 2"  optional: only for that act (act 1 = the stage's first act);
                          a level's picture without an act is used for every act
                          that has no picture of its own. Only the action stages
                          (list 01-11) and the adventure fields (23-27) have acts of
                          their own; every other entry has one picture for all of it
                          (an "act N" there is ignored, with a warning unless N is 1).
                          The level's own name is not read as an act: "Sky Chase act 2
                          (37).png" and "29_sky_chase_act_2.png" are both Sky Chase 2.
  37_* or default.*       the picture for everything else: title screen, menus,
                          character select, movies, cutscenes, levels without a picture.

  list  level                      list  level
   01    1 Emerald Coast            20   23 ZERO
   02    2 Windy Valley             21   24 E-101 Beta
   03    9 Casinopolis              22   25 E-101 mkII
   04    8 Ice Cap                  23   26 Station Square
   05    3 Twinkle Park             24   33 Mystic Ruins
   06    4 Speed Highway            25   29 Egg Carrier (outside)
   07    5 Red Mountain             26   32 Egg Carrier (inside)
   08    6 Sky Deck                 27   34 The Past
   09    7 Lost World               28   36 Sky Chase act 1
   10   10 Final Egg                29   37 Sky Chase act 2
   11   12 Hot Shelter              30   38 Sand Hill
   12   15 Chaos 0                  31   35 Twinkle Circuit
   13   16 Chaos 2                  32    0 Hedgehog Hammer
   14   17 Chaos 4                  33   39 Chao Garden (Station Square)
   15   18 Chaos 6                  34   41 Chao Garden (Mystic Ruins)
   16   19 Perfect Chaos            35   40 Chao Garden (Egg Carrier)
   17   20 Egg Hornet               36   42 Chao Race
   18   21 Egg Walker               37    - default
   19   22 Egg Viper

Output names (what the 3DS looks for, in this order): lvLLaA.bg (level LL, the
game's act index A = act number - 1), lvLL.bg, default.bg; no file = black.

usage:
  python tools/packaging/mkbottom.py IN_DIR OUT_DIR [--contrast auto|off] [--dim F] [--preview PNG_DIR]
  python tools/packaging/mkbottom.py --placeholders OUT_DIR [--preview PNG_DIR]
Copy OUT_DIR's .bg files to sdmc:/3ds/sarecomp/bottom/ on the SD card.

--contrast auto (default): the adaptive bands above, on top of --dim (default
0.85). --contrast off: only --dim (then 0.6 is a sensible value). Both are
applied here, at conversion time; convert again to change them. --preview writes each result as a
PNG, decoded back from the .bg file (what the 3DS will show).
--placeholders: test pictures for every list entry (a solid colour with the
level's name), for trying the pipeline without real pictures.

Your own pictures and the .bg files made from them stay out of git (they may
be copyrighted art); only this tool is in the repository.
"""
import argparse
import os
import re
import struct
import sys

try:
    from PIL import Image, ImageDraw, ImageFont
except ImportError:  # pragma: no cover
    sys.exit("mkbottom.py needs Pillow: python -m pip install pillow")

PIC_W, PIC_H = 320, 240
TEX_W, TEX_H = 512, 256
FIRST_TILE_ROW = (TEX_H - PIC_H) // 8          # memory tile rows 2..31 hold the picture
DATA_OFFSET = 64                               # header size
TEX_OFFSET = FIRST_TILE_ROW * (TEX_W // 8) * 64 * 2   # bytes into the texture: 16384
DATA_SIZE = (TEX_H // 8 - FIRST_TILE_ROW) * (TEX_W // 8) * 64 * 2  # 245760
MAGIC = b"SABG"
VERSION = 1
FMT_RGB565 = 1

LIST = {  # list number -> SA level number (None = default)
    1: 1, 2: 2, 3: 9, 4: 8, 5: 3, 6: 4, 7: 5, 8: 6, 9: 7, 10: 10, 11: 12, 12: 15, 13: 16, 14: 17, 15: 18,
    16: 19, 17: 20, 18: 21, 19: 22, 20: 23, 21: 24, 22: 25, 23: 26, 24: 33, 25: 29, 26: 32, 27: 34, 28: 36,
    29: 37, 30: 38, 31: 35, 32: 0, 33: 39, 34: 41, 35: 40, 36: 42, 37: None,
}
NAMES = {
    0: "Hedgehog Hammer", 1: "Emerald Coast", 2: "Windy Valley", 3: "Twinkle Park", 4: "Speed Highway",
    5: "Red Mountain", 6: "Sky Deck", 7: "Lost World", 8: "Ice Cap", 9: "Casinopolis", 10: "Final Egg",
    12: "Hot Shelter", 15: "Chaos 0", 16: "Chaos 2", 17: "Chaos 4", 18: "Chaos 6", 19: "Perfect Chaos",
    20: "Egg Hornet", 21: "Egg Walker", 22: "Egg Viper", 23: "ZERO", 24: "E-101 Beta", 25: "E-101 mkII",
    26: "Station Square", 29: "Egg Carrier (outside)", 32: "Egg Carrier (inside)", 33: "Mystic Ruins",
    34: "The Past", 35: "Twinkle Circuit", 36: "Sky Chase act 1", 37: "Sky Chase act 2", 38: "Sand Hill",
    39: "Chao Garden (SS)", 40: "Chao Garden (EC)", 41: "Chao Garden (MR)", 42: "Chao Race",
}
# levels whose acts can have pictures of their own: the action stages and the adventure fields
MULTI_ACT = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 12, 26, 29, 32, 33, 34}
BAYER4 = [[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]]


def morton(x, y):
    return (x & 1) | ((y & 1) << 1) | ((x & 2) << 1) | ((y & 2) << 2) | ((x & 4) << 2) | ((y & 4) << 3)


def texel_index(x, y):
    """Texel of image pixel (x, y) (y from the top) in the 512x256 texture, as
    pvr_c3d.c / bottom_c3d.c lay textures out: image row y at memory row 255 - y."""
    y = TEX_H - 1 - y
    return ((y >> 3) * (TEX_W >> 3) + (x >> 3)) * 64 + morton(x & 7, y & 7)


def out_name(level, act):
    if level is None:
        return "default.bg"
    return "lv%02d.bg" % level if act is None else "lv%02da%d.bg" % (level, act)


def single_act(level):
    """Levels with one picture for all of them (lvLL.bg): the bosses, the mini-games, Sky Chase, Sand Hill, the
    Chao Gardens and Chao Race. Only action stages and adventure fields can have one picture per act."""
    return level is not None and level not in MULTI_ACT


def norm(s):
    """Lower case, brackets dropped, '_', '-', '.' and runs of spaces as one space."""
    return " ".join(re.sub(r"[()\[\]_\-.]+", " ", s.lower()).split())


def parse_name(fname, warn=print):
    """(level or None for default, act index or None) from a file name, or False to skip it.

    The level comes first (the list number in front, or SA's level number in brackets); then the level's own name
    is taken out of the rest ("Sky Chase act 2" is level 37's name, not its act 2), and an "act N" left over picks
    the act. Single-act levels (single_act) always get lvLL.bg: a warning tells when an act other than 1 is
    named for one."""
    base = os.path.splitext(os.path.basename(fname))[0].strip()
    if re.fullmatch(r"default(?: act ?\d)?", norm(base)):
        return (None, None)
    m = re.match(r"^(\d{1,2})(?:[ _-]+|$)", base)
    if m and int(m.group(1)) in LIST:
        lv = LIST[int(m.group(1))]
        if lv is None:
            return (None, None)
        rest = base[m.end():]
    else:
        m = re.search(r"\((\d{1,2})\)", base)
        if not m or int(m.group(1)) not in NAMES:
            return False
        lv = int(m.group(1))
        rest = base[:m.start()] + " " + base[m.end():]
    rest, name = " %s " % norm(rest), " %s " % norm(NAMES[lv])
    if name in rest:
        rest = rest.replace(name, " ", 1)
    act = None
    m = re.search(r"\bact ?(\d)\b", rest)
    if m:
        n = int(m.group(1))
        if n < 1 or n > 8:
            return False
        act = n - 1
    if single_act(lv) and act is not None:
        if act != 0:
            warn("warning: %s: %s has one picture for all of it (lv%02d.bg); \"act %d\" ignored"
                 % (os.path.basename(fname), NAMES[lv], lv, act + 1))
        act = None
    return (lv, act)


def fit(img):
    """Centre-crop to 4:3, then scale to 320x240."""
    if img.mode in ("RGBA", "LA", "P"):
        img = img.convert("RGBA")
        bg = Image.new("RGBA", img.size, (0, 0, 0, 255))
        img = Image.alpha_composite(bg, img)
    img = img.convert("RGB")
    w, h = img.size
    if w * 3 > h * 4:  # wider than 4:3
        cw = h * 4 // 3
        x0 = (w - cw) // 2
        img = img.crop((x0, 0, x0 + cw, h))
    elif w * 3 < h * 4:
        ch = w * 3 // 4
        y0 = (h - ch) // 2
        img = img.crop((0, y0, w, y0 + ch))
    if img.size != (PIC_W, PIC_H):
        img = img.resize((PIC_W, PIC_H), Image.LANCZOS)
    return img


# Adaptive contrast (see the top comment). Relative luminance (sRGB, linear
# light) at the 95th percentile of each band's core rows is brought down to
# TARGET; the band fades out smoothly towards the middle of the screen, so no
# edges show. Band cores in bottom-screen pixels: the HUD rows in the corners
# and the progress bar (bottom_info.c draws it at y 99-131).
CONTRAST_TARGET = 0.18   # white text: (1.05) / (0.18 + 0.05) = about 4.5:1
CONTRAST_DIM = 0.85
ACTION_STAGES = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 12}


def _smooth(e0, e1, x):
    t = min(1.0, max(0.0, (x - e0) / (e1 - e0)))
    return t * t * (3 - 2 * t)


def _bands(level):
    b = [((0, 96), lambda y: 1.0 - _smooth(96.0, 150.0, y)),     # time, rings, boss gauge
         ((156, 240), lambda y: _smooth(120.0, 176.0, y))]       # lives, fps
    if level in ACTION_STAGES:                                    # progress bar, a softer target
        b.append(((95, 135), lambda y: 1.0 - _smooth(0.0, 40.0, abs(y - 115.0))))
    return b


def _lin(c):
    c = c / 255.0
    return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4


_LIN = [_lin(i) for i in range(256)]


def adapt(img, level, dim):
    """Adaptive contrast: overall dim, then per-band shading where this picture needs it."""
    w, h = img.size
    px = img.load()
    rows = [[tuple(int(v * dim) for v in px[x, y]) for x in range(w)] for y in range(h)]
    gain = [1.0] * h
    for (y0, y1), weight in _bands(level):
        lum = sorted(0.2126 * _LIN[r] + 0.7152 * _LIN[g] + 0.0722 * _LIN[b]
                     for y in range(y0, y1) for (r, g, b) in rows[y])
        p95 = lum[int(len(lum) * 0.95)]
        if p95 <= CONTRAST_TARGET:
            continue
        k = (CONTRAST_TARGET / p95) ** (1 / 2.2)  # linear-light scale applied in sRGB (gamma ~2.2)
        for y in range(h):
            gain[y] = min(gain[y], 1.0 - weight(y) * (1.0 - k))
    out = Image.new("RGB", (w, h))
    o = out.load()
    for y in range(h):
        g = gain[y]
        for x in range(w):
            r, gg, b = rows[y][x]
            o[x, y] = (int(r * g), int(gg * g), int(b * g))
    return out


def encode(img, dim, label):
    """320x240 RGB -> .bg file bytes (header + RGB565 tiled payload)."""
    px = img.load()
    tex = bytearray(TEX_W * TEX_H * 2)
    for y in range(PIC_H):
        row = BAYER4[y & 3]
        for x in range(PIC_W):
            r, g, b = px[x, y]
            d = (row[x & 3] + 0.5) / 16.0  # 0..1 threshold
            r = min(31, int(r * dim * 31.0 / 255.0 + d))
            g = min(63, int(g * dim * 63.0 / 255.0 + d))
            b = min(31, int(b * dim * 31.0 / 255.0 + d))
            struct.pack_into("<H", tex, texel_index(x, y) * 2, (r << 11) | (g << 5) | b)
    payload = bytes(tex[TEX_OFFSET:TEX_OFFSET + DATA_SIZE])
    name = label.encode("ascii", "replace")[:31]
    hdr = MAGIC + struct.pack("<HHHHHHIII", VERSION, FMT_RGB565, PIC_W, PIC_H, TEX_W, TEX_H, DATA_OFFSET, DATA_SIZE,
                              TEX_OFFSET)
    hdr += struct.pack("<H", int(round(dim * 1000)))
    hdr = hdr.ljust(32, b"\0") + name.ljust(32, b"\0")
    assert len(hdr) == DATA_OFFSET
    return hdr + payload


def decode(data):
    """.bg file bytes -> 320x240 RGB image (checks the header like the 3DS loader)."""
    if data[:4] != MAGIC:
        raise ValueError("not a .bg file")
    ver, fmt, w, h, tw, th, off, size, toff = struct.unpack_from("<HHHHHHIII", data, 4)
    if (ver, fmt, w, h, tw, th, off, size, toff) != (VERSION, FMT_RGB565, PIC_W, PIC_H, TEX_W, TEX_H, DATA_OFFSET,
                                                     DATA_SIZE, TEX_OFFSET) or len(data) != off + size:
        raise ValueError("unexpected .bg header")
    tex = bytearray(TEX_OFFSET) + data[off:off + size]
    img = Image.new("RGB", (PIC_W, PIC_H))
    out = img.load()
    for y in range(PIC_H):
        for x in range(PIC_W):
            (v,) = struct.unpack_from("<H", tex, texel_index(x, y) * 2)
            r, g, b = v >> 11, (v >> 5) & 63, v & 31
            out[x, y] = ((r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2))
    return img


def font(size):
    for f in ("arialbd.ttf", "arial.ttf", "DejaVuSans-Bold.ttf", "DejaVuSans.ttf"):
        try:
            return ImageFont.truetype(f, size)
        except OSError:
            pass
    try:
        return ImageFont.load_default(size)
    except TypeError:
        return ImageFont.load_default()


def placeholder(n, level):
    """Test picture for list entry n: a solid colour with the name (no game art)."""
    import colorsys
    hue = ((n * 0.6180339887) % 1.0)
    r, g, b = (int(c * 255) for c in colorsys.hsv_to_rgb(hue, 0.55, 0.85))
    img = Image.new("RGB", (PIC_W, PIC_H), (r, g, b))
    d = ImageDraw.Draw(img)
    d.rectangle((2, 2, PIC_W - 3, PIC_H - 3), outline=(255, 255, 255), width=2)
    title = NAMES[level] if level is not None else "Default"
    sub = ("list %02d  -  level %d" % (n, level)) if level is not None else "list 37  -  title, menus, cutscenes"
    for text, f, cy in ((title, font(26), 196), (sub, font(13), 222)):
        bb = d.textbbox((0, 0), text, font=f)
        tw = bb[2] - bb[0]
        x = (PIC_W - tw) // 2 - bb[0]
        y = cy - (bb[3] - bb[1]) // 2 - bb[1]
        d.text((x + 1, y + 1), text, font=f, fill=(0, 0, 0))
        d.text((x, y), text, font=f, fill=(255, 255, 255))
    return img, title


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("inputs", nargs="*", help="IN_DIR OUT_DIR, or OUT_DIR with --placeholders")
    ap.add_argument("--dim", type=float, default=None,
                    help="brightness factor (default 0.85 with --contrast auto, 0.6 with --contrast off)")
    ap.add_argument("--contrast", choices=("auto", "off"), default="auto",
                    help="auto: adaptive dark bands behind the HUD rows and the progress bar (default)")
    ap.add_argument("--placeholders", action="store_true", help="write test pictures for every list entry")
    ap.add_argument("--preview", metavar="PNG_DIR", help="also write PNGs decoded from the .bg files")
    a = ap.parse_args()
    if a.dim is None:
        a.dim = CONTRAST_DIM if a.contrast == "auto" else 0.6
    if not 0.1 <= a.dim <= 1.0:
        ap.error("--dim must be between 0.1 and 1.0")
    if a.placeholders:
        if len(a.inputs) != 1:
            ap.error("--placeholders takes OUT_DIR only")
        out_dir = a.inputs[0]
        jobs = []
        for n in sorted(LIST):
            img, title = placeholder(n, LIST[n])
            jobs.append((out_name(LIST[n], None), img, "placeholder: " + title, "list %02d" % n, LIST[n]))
    else:
        if len(a.inputs) != 2:
            ap.error("need IN_DIR and OUT_DIR")
        in_dir, out_dir = a.inputs
        jobs, seen = [], {}
        for f in sorted(os.listdir(in_dir)):
            p = os.path.join(in_dir, f)
            if not os.path.isfile(p):
                continue
            key = parse_name(f)
            if key is False:
                print("skip %s (name not recognised)" % f)
                continue
            try:
                img = Image.open(p)
                img.load()
            except Exception as e:  # not a picture
                print("skip %s (%s)" % (f, e))
                continue
            name = out_name(*key)
            if name in seen:
                print("skip %s (%s already comes from %s)" % (f, name, seen[name]))
                continue
            seen[name] = f
            lv, act = key
            label = (NAMES.get(lv, "level %d" % lv) if lv is not None else "default") + \
                ("" if act is None else " act %d" % (act + 1))
            jobs.append((name, fit(img), label, f, lv))
    os.makedirs(out_dir, exist_ok=True)
    if a.preview:
        os.makedirs(a.preview, exist_ok=True)
    for name, img, label, src, lv in jobs:
        if a.contrast == "auto":
            data = encode(adapt(img, lv, a.dim), 1.0, label)
        else:
            data = encode(img, a.dim, label)
        with open(os.path.join(out_dir, name), "wb") as o:
            o.write(data)
        if a.preview:
            decode(data).save(os.path.join(a.preview, os.path.splitext(name)[0] + ".png"))
        print("%-12s <- %s (%s)" % (name, src, label))
    print("%d file(s) in %s: copy them to sdmc:/3ds/sarecomp/bottom/" % (len(jobs), out_dir))


if __name__ == "__main__":
    main()

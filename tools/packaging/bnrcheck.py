#!/usr/bin/env python3
"""bnrcheck.py - read a HOME Menu banner (.bnr) back: check its structure, list its model, draw it.

usage: python -I bnrcheck.py FILE.bnr [--render OUT.png [--zoom N]]

Reads what tools/packaging/mkbanner.py writes (CBMD + LZ11 CGFX + CWAV) the way a loader would: from the CGFX's
dictionaries to the model, its mesh, its shape (bounding box, index stream, vertex buffer and its attributes) and the
texture (TXOB and its image data in the IMAG block), following every relative pointer, and checks that each count,
size and offset agrees with the others: the blocks end where the file ends, every buffer lies inside the IMAG block
and no two overlap, the index stream is whole triangles of vertices that exist, the box encloses the vertices, the
texture's size, format and length agree, the material writes no depth when there is more than one plate (so the
plates are drawn in order whichever way +z faces), and the decompressed model is within the HOME Menu's 512 KiB. It
prints the material's depth and alpha test and the plates (one per quad) and exits 1 on the first fault.

--render OUT.png draws the banner on a 400x240 top screen the way the HOME Menu shows it with the 3D slider down:
the model read back (vertices, texture coordinates, the texture decoded from its tiles, sampled bilinearly with the
template's wrap) on a plain backdrop, triangles in the stream's order, each blended over the earlier ones. The
camera is an estimate: one model unit is 9.75 screen pixels and the model's origin is at (200, 124), measured from a
photo of the console; perspective is not modelled. --zoom N enlarges the picture N times (nearest).
Needs numpy and Pillow for --render (tools/requirements.txt).
"""
import importlib.util, os, struct, sys

HERE = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location("mkbanner", os.path.join(HERE, "mkbanner.py"))
mk = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(mk)

SCREEN_W, SCREEN_H = 400, 240
UNIT_PX, ORIGIN = 9.75, (200.0, 124.0)
PICA_FORMATS = {v[0]: (k, v[1], v[2], v[3]) for k, v in mk.TEX_FORMATS.items()}   # code -> name, GL fmt/type, bpp


class Fault(Exception):
    pass


def need(cond, what):
    if not cond:
        raise Fault(what)


class Reader:
    def __init__(self, b):
        self.b = b

    def u32(self, o):
        need(0 <= o and o + 4 <= len(self.b), "read past the end at 0x%X" % o)
        return struct.unpack_from("<I", self.b, o)[0]

    def f32(self, o, n=1):
        need(0 <= o and o + 4 * n <= len(self.b), "read past the end at 0x%X" % o)
        return struct.unpack_from("<%df" % n, self.b, o)

    def ptr(self, o):
        """A relative pointer: the target is its own offset plus its value (0 = none)."""
        v = self.u32(o)
        return None if v == 0 else (o + v) & 0xFFFFFFFF

    def magic(self, o, m):
        need(self.b[o:o + len(m)] == m, "no %s at 0x%X" % (m.decode(), o))

    def name(self, o):
        p = self.ptr(o)
        if p is None:
            return ""
        e = self.b.index(b"\0", p)
        return self.b[p:e].decode("ascii", "replace")


def read_dict(r, o, data_end):
    """A DICT: (name, target) per entry, the root entry left out."""
    r.magic(o, b"DICT")
    size, n = r.u32(o + 4), r.u32(o + 8)
    need(o + size <= data_end and size == 0x1C + 0x10 * n, "DICT at 0x%X: size 0x%X for %d entries" % (o, size, n))
    out = []
    for k in range(n):
        e = o + 0x1C + 0x10 * k
        out.append((r.name(e + 8), r.ptr(e + 12)))
    return out


def check_cgfx(c):
    """The model's structure; returns a dict of what it found (raises Fault)."""
    r = Reader(c)
    r.magic(0, b"CGFX")
    need(struct.unpack_from("<HH", c, 4) == (0xFEFF, 0x14), "CGFX header: byte order or header size")
    need(r.u32(0xC) == len(c), "CGFX file size 0x%X, the data is 0x%X" % (r.u32(0xC), len(c)))
    need(r.u32(0x10) == 2, "CGFX: %d blocks, expected DATA and IMAG" % r.u32(0x10))
    need(len(c) <= mk.CGFX_MAX, "the model is %d bytes, the HOME Menu takes at most %d" % (len(c), mk.CGFX_MAX))
    r.magic(0x14, b"DATA")
    data_end = 0x14 + r.u32(0x18)
    imag = data_end
    r.magic(imag, b"IMAG")
    need(imag + r.u32(imag + 4) == len(c), "IMAG ends at 0x%X, the file at 0x%X" % (imag + r.u32(imag + 4), len(c)))
    dicts = [(r.u32(0x1C + 8 * k), r.ptr(0x20 + 8 * k)) for k in range(15)]   # models, textures, ... emitters
    for k, (n, p) in enumerate(dicts):
        need((n == 0) == (p is None), "DATA dictionary %d: count %d, pointer %s" % (k, n, p))
        if n:
            need(len(read_dict(r, p, data_end)) == n, "DATA dictionary %d: count differs from its DICT" % k)
    need(dicts[0][0] == 1 and dicts[1][0] == 1, "expected one model and one texture")
    regions = []                                    # (start, end, what) inside IMAG

    # the texture
    (tname, txob), = read_dict(r, dicts[1][1], data_end)
    r.magic(txob + 4, b"TXOB")
    th, tw, glfmt, gltype, mips = (r.u32(txob + o) for o in (0x18, 0x1C, 0x20, 0x24, 0x28))
    fmt = r.u32(txob + 0x34)
    need(fmt in PICA_FORMATS, "texture format %d is not one mkbanner writes" % fmt)
    fname, fgl, fty, bpp = PICA_FORMATS[fmt]
    need((glfmt, gltype) == (fgl, fty), "texture: GL format/type 0x%X/0x%X do not match format %d" % (glfmt, gltype,
                                                                                                      fmt))
    need(mips == 1, "texture: %d mipmap levels" % mips)
    need(all(v in (8, 16, 32, 64, 128, 256, 512, 1024) for v in (tw, th)), "texture size %dx%d" % (tw, th))
    img = r.ptr(txob + 0x38)
    need(img is not None and img < data_end, "texture: image record outside DATA")
    ih, iw, ilen = r.u32(img), r.u32(img + 4), r.u32(img + 8)
    ip = r.ptr(img + 12)
    need((ih, iw) == (th, tw), "texture: image %dx%d, TXOB %dx%d" % (iw, ih, tw, th))
    need(r.u32(img + 20) == bpp and ilen == tw * th * bpp // 8, "texture: length 0x%X or bits %d wrong for %dx%d %s"
         % (ilen, r.u32(img + 20), tw, th, fname))
    need(ip is not None and ip % 0x80 == 0, "texture data not 128-byte aligned")
    regions.append((ip, ip + ilen, "texture"))

    # the model, its mesh and its shape
    (mname, cmdl), = read_dict(r, dicts[0][1], data_end)
    r.magic(cmdl + 4, b"CMDL")
    need(r.u32(cmdl + 0xB4) == 1 and r.u32(cmdl + 0xC4) == 1, "model: expected one mesh and one shape")
    mesh = r.ptr(r.ptr(cmdl + 0xB8))
    r.magic(mesh + 4, b"SOBJ")
    need(r.u32(mesh + 0x18) == 0 and r.u32(mesh + 0x1C) == 0, "mesh: shape or material index is not 0")
    need(r.ptr(mesh + 0x20) == cmdl, "mesh: its owner is not the model")
    mats = read_dict(r, r.ptr(cmdl + 0xC0), data_end)
    need(len(mats) == r.u32(cmdl + 0xBC) == 1, "model: expected one material")
    shape = r.ptr(r.ptr(cmdl + 0xC8))
    r.magic(shape + 4, b"SOBJ")
    box = r.ptr(shape + 0x1C)
    centre, size = r.f32(box + 4, 3), r.f32(box + 0x34, 3)
    need(r.u32(shape + 0x2C) == 1 and r.u32(shape + 0x38) == 1, "shape: expected one submesh and one vertex buffer")
    sub = r.ptr(r.ptr(shape + 0x30))
    need(r.u32(sub + 0xC) == 1, "submesh: expected one face")
    face = r.ptr(r.ptr(sub + 0x10))
    need(r.u32(face) == 1, "face: expected one index stream")
    desc = r.ptr(r.ptr(face + 4))
    need(r.u32(desc) == 0x1401 and c[desc + 4] == 0, "index stream: not u8 triangles")
    nidx, ix = r.u32(desc + 8), r.ptr(desc + 12)
    need(ix is not None and nidx % 3 == 0 and nidx > 0, "index stream: %d indices" % nidx)
    regions.append((ix, ix + nidx, "indices"))
    vb = r.ptr(r.ptr(shape + 0x3C))
    need(r.u32(vb) == 0x40000002 and r.u32(vb + 8) == 2, "vertex buffer: not interleaved")
    vlen, vp, stride = r.u32(vb + 0x14), r.ptr(vb + 0x18), r.u32(vb + 0x24)
    need(vp is not None and stride == 20 and vlen % stride == 0 and vp % 4 == 0, "vertex buffer: length 0x%X, "
         "stride %d" % (vlen, stride))
    regions.append((vp, vp + vlen, "vertices"))
    attrs = [r.ptr(r.ptr(vb + 0x2C) + 4 * k) for k in range(r.u32(vb + 0x28))]
    got = [(r.u32(a + 4), r.u32(a + 0x24), r.u32(a + 0x28), r.f32(a + 0x2C)[0], r.u32(a + 0x30)) for a in attrs]
    need(got == [(0, 0x1406, 3, 1.0, 0), (4, 0x1406, 2, 1.0, 12)], "vertex attributes: %s" % got)

    # the buffers in IMAG, not overlapping
    regions.sort()
    need(regions[0][0] >= imag + 8 and regions[-1][1] <= len(c), "a buffer lies outside the IMAG block")
    for (a0, a1, an), (b0, b1, bn) in zip(regions, regions[1:]):
        need(a1 <= b0, "%s (0x%X..0x%X) overlaps %s (0x%X..)" % (an, a0, a1, bn, b0))
    nv = vlen // stride
    idx = list(c[ix:ix + nidx])
    need(max(idx) < nv, "an index (%d) past the %d vertices" % (max(idx), nv))
    verts = [struct.unpack_from("<5f", c, vp + stride * k) for k in range(nv)]
    need(all(-1e-6 <= v[3] <= 1 + 1e-6 and -1e-6 <= v[4] <= 1 + 1e-6 for v in verts), "a texture coordinate is "
         "outside 0..1")
    lo = [min(v[k] for v in verts) for k in range(3)]
    hi = [max(v[k] for v in verts) for k in range(3)]
    need(all(abs((a + b) / 2 - m) < 1e-4 and abs(b - a - s) < 1e-4 for a, b, m, s in zip(lo, hi, centre, size)),
         "bounding box centre %s size %s, vertices span %s..%s" % (centre, size, lo, hi))
    # the material's depth and alpha test. The plates are drawn in the stream's order in one draw; were depth written,
    # the back plate (drawn first) would write it over its see-through margin too, and the front plate would vanish
    # there whenever the depth test fails it (were +z away from the viewer). The material's depth flags (bit 0 test,
    # bit 1 mask = depth writes, the GL glDepthMask sense) and its 0x107 command (byte 0 only: test and function;
    # its write bit 12 is not part of it, so the runtime sets it, from the flags) say: test on, no writes.
    mat = mats[0][1]
    r.magic(mat + 4, b"MTOB")
    span = range(mat, min(mat + 0x800, data_end) - 4, 4)
    dcmd = [o for o in span if r.u32(o) == 0x00010107]
    acmd = [o for o in span if r.u32(o) & 0xFFFF == 0x0104 and r.u32(o) >> 16 & 0xF]
    need(len(dcmd) == 1 and len(acmd) == 1, "material: expected one depth (0x107) and one alpha test (0x104) command")
    dflags, dparam, aparam = r.u32(dcmd[0] - 8), r.u32(dcmd[0] - 4), r.u32(acmd[0] - 4)
    need(not dflags & 2 or nidx <= 6, "material: depth writes on (flags 0x%X) with %d plates: a plate's see-through "
         "margin could hide a later one" % (dflags, nidx // 6))
    funcs = ("NEVER", "ALWAYS", "EQUAL", "NOTEQUAL", "LESS", "LEQUAL", "GREATER", "GEQUAL")
    fragop = "depth test %s, depth writes %s (flags 0x%X), alpha test %s" % (
        funcs[dparam >> 4 & 7] if dparam & 1 and dflags & 1 else "off", "on" if dflags & 2 else "off", dflags,
        funcs[aparam >> 4 & 7] + " %d" % (aparam >> 8 & 0xFF) if aparam & 1 else "off")
    return dict(tw=tw, th=th, fmt=fname, tex=c[ip:ip + ilen], idx=idx, verts=verts, names=(mname, tname),
                material=[m for m, _ in mats], box=(centre, size), regions=regions, size=len(c), fragop=fragop)


def check_bnr(b):
    """The CBMD wrapper and the CWAV; returns (cgfx bytes, info dict)."""
    r = Reader(b)
    r.magic(0, b"CBMD")
    cg, cw = r.u32(8), r.u32(0x84)
    need(cg == 0x88 and all(r.u32(o) == 0 for o in range(0xC, 0x84, 4)), "CBMD: only the common model is written")
    need(b[cg] == 0x11, "the model is not LZ11-compressed")
    cgfx = mk.lz11_decompress(b[cg:])
    need(cw % 0x10 == 0 and cw >= cg + 4, "CWAV offset 0x%X" % cw)
    r.magic(cw, b"CWAV")
    need(cw + r.u32(cw + 0xC) == len(b), "CWAV size 0x%X, the file has 0x%X after it" % (r.u32(cw + 0xC),
                                                                                        len(b) - cw))
    return cgfx, check_cgfx(cgfx)


def decode_texture(info):
    """The texture as rows of RGBA (numpy, h x w x 4, floats 0..1), row 0 the picture's top."""
    import numpy as np
    w, h, tex = info["tw"], info["th"], info["tex"]
    raw = np.frombuffer(tex, dtype="<u2").astype(np.uint32)
    y, x = np.mgrid[0:h, 0:w]
    idx = (((y >> 3) * (w >> 3) + (x >> 3)) << 6) + (
        (x & 1) | ((y & 1) << 1) | ((x & 2) << 1) | ((y & 2) << 2) | ((x & 4) << 2) | ((y & 4) << 3))
    c = raw[idx]
    if info["fmt"] == "rgba4":
        ch = [(c >> s) & 0xF for s in (12, 8, 4, 0)]
        return np.stack(ch, -1).astype(np.float64) / 15
    ch = [(c >> 11) & 31, (c >> 6) & 31, (c >> 1) & 31, (c & 1) * 31]
    return np.stack(ch, -1).astype(np.float64) / 31


def backdrop():
    import numpy as np
    yy = np.mgrid[0:SCREEN_H, 0:SCREEN_W][0].astype(np.float64)
    t = (yy / (SCREEN_H - 1))[..., None]
    img = np.array([150, 185, 220]) * (1 - t) + np.array([70, 110, 160]) * t
    img[:22] = (20, 20, 24)                         # the HOME Menu's status bar
    return img / 255


def render(info):
    """The top screen (numpy, 240 x 400 x 3, 0..1) with the banner drawn on the backdrop."""
    import numpy as np
    tex = decode_texture(info)
    th, tw = tex.shape[:2]
    out = backdrop()
    py, px = np.mgrid[0:SCREEN_H, 0:SCREEN_W] + 0.5
    v = info["verts"]
    sx = [ORIGIN[0] + q[0] * UNIT_PX for q in v]
    sy = [ORIGIN[1] - q[1] * UNIT_PX for q in v]
    ix = info["idx"]
    for k in range(0, len(ix), 3):
        a, b, c = ix[k:k + 3]
        den = (sy[b] - sy[c]) * (sx[a] - sx[c]) + (sx[c] - sx[b]) * (sy[a] - sy[c])
        if abs(den) < 1e-9:
            continue
        l0 = ((sy[b] - sy[c]) * (px - sx[c]) + (sx[c] - sx[b]) * (py - sy[c])) / den
        l1 = ((sy[c] - sy[a]) * (px - sx[c]) + (sx[a] - sx[c]) * (py - sy[c])) / den
        l2 = 1 - l0 - l1
        inside = (l0 >= 0) & (l1 >= 0) & (l2 >= 0)
        if not inside.any():
            continue
        u = l0 * v[a][3] + l1 * v[b][3] + l2 * v[c][3]
        t = l0 * v[a][4] + l1 * v[b][4] + l2 * v[c][4]
        fx, fy = u * tw - 0.5, (1 - t) * th - 0.5        # texel centres; v = 1 is the picture's first row
        x0, y0 = np.floor(fx).astype(int), np.floor(fy).astype(int)
        ax, ay = (fx - x0)[..., None], (fy - y0)[..., None]
        s = lambda yy, xx: tex[yy % th, xx % tw]         # the template's wrap: repeat
        col = ((s(y0, x0) * (1 - ax) + s(y0, x0 + 1) * ax) * (1 - ay) +
               (s(y0 + 1, x0) * (1 - ax) + s(y0 + 1, x0 + 1) * ax) * ay)
        al = col[..., 3:4]
        blended = out * (1 - al) + col[..., :3] * al
        out = np.where(inside[..., None], blended, out)
    return out


def main():
    args = sys.argv[1:]
    if not args or args[0].startswith("-"):
        print(__doc__)
        sys.exit(1)
    path, out, zoom = args[0], None, 1
    if "--render" in args:
        out = args[args.index("--render") + 1]
    if "--zoom" in args:
        zoom = int(args[args.index("--zoom") + 1])
    if not os.path.isfile(path):
        sys.exit("bnrcheck.py: no such file: %s" % path)
    b = open(path, "rb").read()
    try:
        cgfx, info = check_bnr(b)
    except Fault as e:
        print("%s: FAULT: %s" % (path, e))
        sys.exit(1)
    print("%s: %d bytes, model %d bytes decompressed (HOME Menu limit %d)" % (path, len(b), info["size"],
                                                                             mk.CGFX_MAX))
    print("  model %r, material %s, texture %r: %dx%d %s" % (info["names"][0], info["material"], info["names"][1],
                                                            info["tw"], info["th"], info["fmt"]))
    print("  material: " + info["fragop"])
    print("  IMAG: " + ", ".join("%s 0x%X..0x%X" % (n, a, e) for a, e, n in info["regions"]))
    v, ix = info["verts"], info["idx"]
    for q in range(len(ix) // 6):
        quad = sorted(set(ix[6 * q:6 * q + 6]))
        xs, ys = [v[k][0] for k in quad], [v[k][1] for k in quad]
        us, ts = [v[k][3] for k in quad], [v[k][4] for k in quad]
        print("  plate %d: x %.4g..%.4g  y %.4g..%.4g  z %s  u %.4f..%.4f  v %.4f..%.4f  (about %.0fx%.0f px, "
              "%.2f texels a pixel across)" % (q, min(xs), max(xs), min(ys), max(ys), sorted({v[k][2] for k in quad}),
                                              min(us), max(us), min(ts), max(ts), (max(xs) - min(xs)) * UNIT_PX,
                                              (max(ys) - min(ys)) * UNIT_PX, (max(us) - min(us)) * info["tw"] /
                                              ((max(xs) - min(xs)) * UNIT_PX)))
    print("  box centre (%.4g, %.4g, %.4g) size (%.4g, %.4g, %.4g)" % (info["box"][0] + info["box"][1]))
    print("STRUCTURE OK")
    if out:
        import numpy as np
        from PIL import Image
        img = Image.fromarray(np.clip(render(info) * 255 + 0.5, 0, 255).astype(np.uint8))
        if zoom > 1:
            img = img.resize((SCREEN_W * zoom, SCREEN_H * zoom), Image.NEAREST)
        img.save(out)
        print("wrote %s" % out)


if __name__ == "__main__":
    main()

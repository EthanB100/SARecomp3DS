"""Lists, checks, picks and names the pictures that the hardware test writes with earlydepth_grab, for its early depth probe
(docs/CONSOLE_TESTING.md, "The early depth probe"; the file's form: source/platform/3ds/earlydepth.h).

usage: python -I tools/research/earlydepth_pics.py FILE...                         a line for each picture
       python -I tools/research/earlydepth_pics.py --out NEW.bin FILE:FIELD=NAME... these pictures, with these names, in this
                                                                                    order, into one file for the SD card

The pictures are made from the game: they stay on your own machines and are never committed (git ignores every .bin file).

A line says: the field, the size, how many batches the early test may take, cut-outs, see-through ones, triangles; then the
layers a dot of the screen gets in the mean, from the triangles' areas inside the screen (solid / see-through); "on floors":
the part of the screen where a see-through triangle lies within 1/5000 of the depth of a solid one under it, looked up at a
grid of dots."""
import struct
import sys

HEAD = struct.Struct("<8I4ffI32s")   # then bg (168 bytes) and the fog table (1040)
HEAD_BYTES = 1296
BATCH = struct.Struct("<14Ii")
TEX = struct.Struct("<6I")
MAGIC = 0x31504445


def pictures(path):
    data = open(path, "rb").read()
    at = 0
    while at < len(data):
        if at + HEAD_BYTES > len(data):
            raise SystemExit("%s: cut off at byte %d" % (path, at))
        h = HEAD.unpack_from(data, at)
        magic, size, field, nb, nv, nidx, nt, top800 = h[:8]
        if magic != MAGIC or size < HEAD_BYTES or at + size > len(data):
            raise SystemExit("%s: no picture at byte %d" % (path, at))
        p = at + HEAD_BYTES
        batches = [BATCH.unpack_from(data, p + i * BATCH.size) for i in range(nb)]
        p += nb * BATCH.size
        texs = [TEX.unpack_from(data, p + i * TEX.size) for i in range(nt)]
        p += nt * TEX.size
        verts = p
        idx = verts + nv * 28
        end = idx + ((nidx * 2 + 3) & ~3) + sum(t[5] for t in texs)
        if end != at + size:
            raise SystemExit("%s: the picture of field %d has %d bytes, its parts %d" % (path, field, size, end - at))
        yield {"raw": data[at:at + size], "field": field, "nv": nv, "nidx": nidx, "nt": nt, "top800": top800, "xform": h[8:12],
               "name": h[14].split(b"\0")[0].decode("latin-1"), "batches": batches, "data": data, "verts": verts, "idx": idx}
        at += size


def may(b):
    """earlydepth_rule.h ed_may"""
    lst, depth, alpha = b[5], b[10], b[11]
    return lst == 0 and depth & 1 and depth >> 12 & 1 and not alpha & 1 and depth >> 4 & 7 in (6, 7)


def look(p, step=16):
    """a line's numbers: batches by kind, layers, see-through on floors"""
    n = {"may": 0, "solid": 0, "cut": 0, "see": 0}
    area = {"solid": 0.0, "cut": 0.0, "see": 0.0}
    x0, y0 = p["xform"][0], p["xform"][1]
    w, h = -2.0 / x0, -2.0 / y0  # the game's picture (stretched over the screen)
    grid, tris = {}, 0
    for b in p["batches"][1:]:
        first, count, lst, cut, base = b[0], b[1], b[5], b[6], b[9]
        if not count:
            continue
        kind = "solid" if lst == 0 else "cut" if lst == 4 or cut else "see"
        n[kind] += 1
        n["may"] += bool(may(b))
        ix = struct.unpack_from("<%dH" % count, p["data"], p["idx"] + first * 2)
        for k in range(0, count - 2, 3):
            tris += 1
            v = [struct.unpack_from("<3f", p["data"], p["verts"] + (base * 3 + i) * 28) for i in ix[k:k + 3]]
            (ax, ay, az), (bx, by, bz), (cx, cy, cz) = v
            full = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax)
            if not full or full != full:
                continue
            lx, hx = max(0.0, min(ax, bx, cx)), min(w, max(ax, bx, cx))
            ly, hy = max(0.0, min(ay, by, cy)), min(h, max(ay, by, cy))
            if lx >= hx or ly >= hy:
                continue
            for gy in range(int(ly // step), int(hy // step) + 1):
                y = gy * step + step / 2
                for gx in range(int(lx // step), int(hx // step) + 1):
                    x = gx * step + step / 2
                    if x >= w or y >= h:
                        continue
                    e0 = ((bx - ax) * (y - ay) - (by - ay) * (x - ax)) / full
                    e1 = ((cx - bx) * (y - by) - (cy - by) * (x - bx)) / full
                    e2 = 1.0 - e0 - e1
                    if e0 < 0 or e1 < 0 or e2 < 0:
                        continue
                    z = az * e1 + bz * e2 + cz * e0
                    area[kind] += 1
                    c = grid.setdefault((gx, gy), [0.0, 0])
                    if kind == "solid":
                        c[0] = max(c[0], z)
                    elif kind == "see" and c[0] <= z * (1 + 1e-5) and z - c[0] < c[0] / 5000:
                        c[1] = 1
    dots = len(range(0, int(w), step)) * len(range(0, int(h), step))
    return n, {k: v / dots for k, v in area.items()}, sum(c[1] for c in grid.values()) / dots, tris


def main(args):
    if not args or args[0] in ("-h", "--help"):
        print(__doc__)
        return 0
    if args[0] == "--out":
        out = b""
        for a in args[2:]:
            path, _, pick = a.rpartition(":")
            field, _, name = pick.partition("=")
            found = [p for p in pictures(path) if str(p["field"]) == field]
            if len(found) != 1:
                raise SystemExit("%s: %d pictures of field %s" % (path, len(found), field))
            raw = bytearray(found[0]["raw"])
            raw[56:88] = name.encode("ascii")[:31].ljust(32, b"\0")
            out += raw
        open(args[1], "wb").write(out)
        args = [args[1]]
    for path in args:
        total = 0
        for p in pictures(path):
            n, area, floor, tris = look(p)
            total += len(p["raw"])
            print("%s field %d \"%s\": %d KB, %s dots; batches %d solid (%d may) %d cut-out %d see-through; %d triangles, %d textures; "
                  "layers %.1f / %.2f / %.1f; on floors %.1f%%" % (path.replace("\\", "/").split("/")[-1], p["field"], p["name"],
                  len(p["raw"]) >> 10, 800 if p["top800"] else 400, n["solid"], n["may"], n["cut"], n["see"], tris, p["nt"],
                  area["solid"], area["cut"], area["see"], floor * 100))
        print("%s: %.1f MB" % (path, total / 1048576))
    return 0


sys.exit(main(sys.argv[1:]))

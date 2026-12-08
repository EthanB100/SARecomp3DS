#!/usr/bin/env python3
"""The stereo 3D census: reader, packer, checks, offline re-render and the run-list driver.

The capture is the host runner's SA_S3D_CENSUS=dir (source/platform/host/s3d_census.c). Everything it writes is
made from the game: keep it out of the repository.

usage (run with python -I; paths as Windows "C:/..." paths):
  s3d_census.py run RUNLIST --data DIR [--jobs 2] [--only NAME,...] [--keep N]
      run every line of RUNLIST that has no DIR/runs/<name>/done.txt (resumable), at most --jobs emulators at once,
      each at below-normal priority, then pack its folder. RUNLIST lines: name|runner|fields|SETTINGS
      runner: exact (build/host/sarecomp-host.exe), fast (build/host-fast/sarecomp-host.exe) or a path;
      SETTINGS: "VAR=value;VAR=value" (a value may hold ';' only if quoted as VAR="..."); every run also gets
      SA_RTC_BASE=2400000000 SA_NO_RENDER=1 SA_SCENELOG=scenes.txt SA_SCENELOG_RAW=scenes_raw.txt
      SA_S3D_CENSUS=. SA_S3D_CENSUS_KEEP=N. A chain line "name|exact|0|chain:CHAR:TARGETS:SEED:BOTFRAMES"
      becomes covrun's warp-bot settings (SA_WARP, SA_BOT_SEED, SA_BOT_FRAMES, SA_BOT_LIVES=1, 1,000,000 fields).
  s3d_census.py runlist --data DIR            the run table (name, state, fields, pictures, kept, size, seconds)
  s3d_census.py pack RUNDIR                   gzip pics.bin, cand.bin and the kept frames; pages.bin -> pages.zpk
  s3d_census.py summary RUNDIR                counts, sizes, classes
  s3d_census.py check RUNDIR [--table FILE] [--frames N]
      (1) the class of every candidate recomputed here (a port of pvr_s3d_class) equals the stored one;
      (2) with --table (stereo_soft.c's SA_S3D_TABLE of the same run): the stored classes at P 0 equal the table's
          last column for every polygon of every picture both have; (3) the C tool's --reclass (pvr_s3d.h compiled)
          on N kept frames (default 20): 0 differ.
  s3d_census.py render RUNDIR FIELD OUTDIR [--s 6] [--zc 50] [--pop 0] [--flat 100] [--glow 0] [--rule 3ds]
                       [--menus auto] [--png]
      the kept frame at or after FIELD drawn again (tools/research/s3d_render.c, built on first use into
      build/s3d/): mono, depth, owner map, classes and both eyes per strength; --png adds 400x240 L, R,
      side-by-side and anaglyph PNGs.
  s3d_census.py coverage --data DIR [--out FILE.tsv]
      pictures and kept frames per run, character, level, act, scene category and event.

Reading from Python: Run(rundir).pics(), .cands(), .words(), .kept(), .frame(name_or_field) (numpy arrays; see
the dtypes PIC, CAND, POLY, POLYX, VERT below and the layout notes there).
"""
import gzip
import os
import shutil
import struct
import subprocess
import sys
import threading
import time
import zlib

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))

# ---- layouts (little-endian; version 1) ----
# pics.bin: 16-byte header ("S3DP", version 1, record size 128, 0), then one record per STARTRENDER.
PIC = np.dtype([("field", "<u4"), ("frame_id", "<u4"), ("flags", "<u4"), ("tile_w", "<u2"), ("tile_h", "<u2"),
                ("frame_w", "<u2"), ("cat", "u1"), ("character", "u1"), ("mode", "<u4"), ("ls", "<u2"),
                ("lv", "<u2"), ("act", "<u2"), ("hud_n", "<u2"), ("ev", "<i4"), ("npolys", "<u4"),
                ("ntris", "<u4"), ("n_op", "<u4"), ("n_pt", "<u4"), ("n_tr", "<u4"), ("ncand", "<u4"),
                ("vert_zmin", "<f4"), ("vert_zmax", "<f4"), ("ninja", "<f4", (5,)), ("farclip", "<f4"),
                ("pos", "<f4", (3,)), ("ang", "<u4", (3,)), ("cand_first", "<u4"), ("nonmono", "<u4"),
                ("bgd", "<u4")])
assert PIC.itemsize == 128
# picture flags
PF = dict(menus=1, offscreen=2, kept=4, demo=8, results=16, movie=32, has_bg=64, ctrl=128, p1=256, vms=512,
          in_menus=1024, known=2048, nonmono=4096, overcap=8192)
# cand.bin: 16-byte header ("S3DC", 1, 80, 0), then one record per candidate polygon (first triangle of one 1/w).
CAND = np.dtype([("field", "<u4"), ("poly", "<u4"), ("wordset", "<u4"), ("ntri", "<u2"), ("ndrawn", "<u2"),
                 ("texkey", "<u8"), ("x", "<f4", (3,)), ("y", "<f4", (3,)), ("z", "<f4"), ("zmin", "<f4"),
                 ("zmax", "<f4"), ("bx0", "<f4"), ("by0", "<f4"), ("bx1", "<f4"), ("by1", "<f4"), ("hud", "u1"),
                 ("cls0", "u1"), ("cls5", "u1"), ("cflags", "u1")])
assert CAND.itemsize == 80
# candidate / polygon flags
CF = dict(whole=1, const=2, drawn=4, tex=8, sprite=16, wide=32, runs=64, firstc=128)
CLASSES = ("screen", "world", "front", "far")
CATS = ("movie", "cutscene", "gameplay", "menu", "loading", "saving")
CHARS = {0: "Sonic", 2: "Tails", 3: "Knuckles", 5: "Amy", 6: "Gamma", 7: "Big", 0xFF: "-"}
# a kept frame (full/F<field>_<frame>.s3f[.gz]): header 16 x u32 ("S3DF", 1, 64, field, frame_id, npolys, ntris,
# nord, n_op, n_pt, n_tr, npages, has_bg, 128, 8192, 0); the picture's record (PIC); the register window
# 0x005F8000-0x005F9FFF (8192 bytes); the background polygon (POLY) and its 3 vertices (VERT); npolys POLY;
# npolys POLYX; ntris*3 VERT; tri_poly (ntris u32); order (nord u32: opaque, punch-through, translucent);
# npages (vram page index, page id in the run's store) u32 pairs.
POLY = np.dtype([("pcw", "<u4"), ("isp", "<u4"), ("tsp", "<u4"), ("tcw", "<u4"), ("list", "u1"),
                 ("user_clip", "u1"), ("pad", "<u2"), ("clip", "<u2", (4,))])
assert POLY.itemsize == 28
POLYX = np.dtype([("texkey", "<u8"), ("first", "<u4"), ("hud", "u1"), ("cls0", "u1"), ("cls5", "u1"),
                  ("cflags", "u1")])
assert POLYX.itemsize == 16
VERT = np.dtype([("x", "<f4"), ("y", "<f4"), ("z", "<f4"), ("u", "<f4"), ("v", "<f4"), ("col", "<u4"),
                 ("ofs", "<u4")])
assert VERT.itemsize == 28
LISTS = {0: "opaque", 1: "opaque modifier", 2: "translucent", 3: "translucent modifier", 4: "punch-through"}


def _open(path):
    if os.path.exists(path + ".gz"):
        return gzip.open(path + ".gz", "rb")
    return open(path, "rb")


def _exists(path):
    return os.path.exists(path) or os.path.exists(path + ".gz")


class Run:
    """One run folder of the census."""

    def __init__(self, d):
        self.d = d

    def _bin(self, name, dt):
        p = os.path.join(self.d, name)
        if not _exists(p):
            return np.zeros(0, dt)
        with _open(p) as f:
            b = f.read()
        if len(b) < 16:
            return np.zeros(0, dt)
        n = (len(b) - 16) // dt.itemsize  # a run cut off mid-record keeps its whole records
        return np.frombuffer(b, dt, n, 16)

    def pics(self):
        return self._bin("pics.bin", PIC)

    def cands(self):
        return self._bin("cand.bin", CAND)

    def words(self):
        out = {}
        p = os.path.join(self.d, "words.tsv")
        if os.path.exists(p):
            for line in open(p):
                f = line.rstrip("\n").split("\t")
                if f[0] == "id":
                    continue
                out[int(f[0])] = dict(pcw=int(f[1], 16), isp=int(f[2], 16), tsp=int(f[3], 16), tcw=int(f[4], 16),
                                      list=int(f[5]), user_clip=int(f[6]))
        return out

    def kept(self):
        p = os.path.join(self.d, "kept.tsv")
        out = []
        if os.path.exists(p):
            for line in open(p, encoding="utf-8", errors="replace"):
                f = line.rstrip("\n").split("\t")
                if f[0] == "field" or len(f) < 4:
                    continue
                out.append(dict(field=int(f[0]), frame_id=int(f[1]), reason=f[2], file=f[3],
                                scene=f[4] if len(f) > 4 else ""))
        return out

    def find_kept(self, field):
        ks = self.kept()
        for k in ks:
            if k["field"] >= field:
                return k
        raise SystemExit("no kept frame at or after field %d in %s" % (field, self.d))

    def frame(self, which):
        """which: a field (the kept frame at or after it) or a file name under full/."""
        name = self.find_kept(which)["file"] if isinstance(which, int) else which
        with _open(os.path.join(self.d, name)) as f:
            b = f.read()
        h = struct.unpack_from("<16I", b, 0)
        if h[0] != 0x46443353 or h[1] != 1:
            raise SystemExit("%s: not a census frame of version 1" % name)
        np_, nt, nord, npg = h[5], h[6], h[7], h[11]
        o = 64
        fr = dict(file=name, field=h[3], frame_id=h[4], n_op=h[8], n_pt=h[9], n_tr=h[10], has_bg=h[12], raw=b)
        fr["pic"] = np.frombuffer(b, PIC, 1, o)[0]; o += 128
        fr["regs"] = np.frombuffer(b, "<u4", 2048, o); o += 8192
        fr["bg_poly"] = np.frombuffer(b, POLY, 1, o)[0]; o += 28
        fr["bg"] = np.frombuffer(b, VERT, 3, o); o += 84
        fr["polys"] = np.frombuffer(b, POLY, np_, o); o += 28 * np_
        fr["polyx"] = np.frombuffer(b, POLYX, np_, o); o += 16 * np_
        fr["verts"] = np.frombuffer(b, VERT, nt * 3, o).reshape(nt, 3) if nt else np.zeros((0, 3), VERT); o += 84 * nt
        fr["tri_poly"] = np.frombuffer(b, "<u4", nt, o); o += 4 * nt
        fr["order"] = np.frombuffer(b, "<u4", nord, o); o += 4 * nord
        fr["pages"] = np.frombuffer(b, "<u4", npg * 2, o).reshape(npg, 2); o += 8 * npg
        if o != len(b):
            raise SystemExit("%s: %d bytes left over" % (name, len(b) - o))
        return fr

    def page_store(self):
        """id -> 4096 bytes (a dict-like reader over pages.zpk or pages.bin)."""
        return PageStore(self.d)


class PageStore:
    def __init__(self, d):
        zpk = os.path.join(d, "pages.zpk")
        if os.path.exists(zpk):
            self.zix = np.fromfile(os.path.join(d, "pages.zix"), "<u8")
            self.f = open(zpk, "rb")
            self.packed = True
        else:
            self.f = open(os.path.join(d, "pages.bin"), "rb")
            self.packed = False

    def get(self, pid):
        if self.packed:
            a, b = int(self.zix[pid]), int(self.zix[pid + 1])
            self.f.seek(a)
            return zlib.decompress(self.f.read(b - a))
        self.f.seek(pid * 4096)
        return self.f.read(4096)


# ---- the rule, ported from source/core/video/pvr_s3d.h (float32 throughout) ----
F32 = np.float32
Z_FAR, Z_NEAR = F32(1e-4), F32(0.3)


def zn_of(pop, zc):
    return F32(F32(1.0) + F32(pop)) / F32(zc)


def whole(v):
    v = F32(v)
    if F32(-8388608.0) < v < F32(8388608.0):
        return F32(int(v)) == v
    return v == v


def s3d_class(xs, ys, zs, tsp, menus, zn, frame_w, glow=0):
    zs = [F32(z) for z in zs]
    if not (zs[0] == zs[1] and zs[1] == zs[2]):
        return 1
    z = zs[0]
    xs = [F32(x) for x in xs]
    x0, x1 = min(xs[0], xs[1], xs[2]), max(xs[0], xs[1], xs[2])
    if xs[0] != xs[0]:  # NaN: C's loop keeps v[0]
        x0 = x1 = xs[0]
    wide = x0 <= F32(1.0) and x1 >= F32(frame_w) - F32(1.0)
    if z <= Z_FAR:
        return 0
    if z >= Z_NEAR:
        additive = (tsp >> 29) == 4 and ((tsp >> 26) & 7) == 1
        if wide:
            return 0
        if additive:
            return 3 if glow else 0
        return 2
    if menus:
        return 0
    if z >= zn:
        return 0 if wide else 1
    for k in range(3):
        if not whole(xs[k]) or not whole(ys[k]):
            return 1
    return 0


# ---- pack ----
def pack(d):
    """gzip the per-picture files and the kept frames; the page store as one zlib stream per page (pages.zpk,
    offsets in pages.zix, one more than pages); idempotent."""
    for name in ("pics.bin", "cand.bin"):
        p = os.path.join(d, name)
        if os.path.exists(p):
            with open(p, "rb") as fi, gzip.open(p + ".gz.tmp", "wb", 6) as fo:
                shutil.copyfileobj(fi, fo, 1 << 20)
            os.replace(p + ".gz.tmp", p + ".gz")
            os.remove(p)
    full = os.path.join(d, "full")
    if os.path.isdir(full):
        for n in sorted(os.listdir(full)):
            if n.endswith(".s3f"):
                p = os.path.join(full, n)
                with open(p, "rb") as fi, gzip.open(p + ".gz.tmp", "wb", 6) as fo:
                    shutil.copyfileobj(fi, fo, 1 << 20)
                os.replace(p + ".gz.tmp", p + ".gz")
                os.remove(p)
    pb = os.path.join(d, "pages.bin")
    if os.path.exists(pb):
        offs = [0]
        with open(pb, "rb") as fi, open(os.path.join(d, "pages.zpk.tmp"), "wb") as fo:
            while True:
                pg = fi.read(4096)
                if len(pg) < 4096:
                    break
                z = zlib.compress(pg, 6)
                fo.write(z)
                offs.append(offs[-1] + len(z))
        np.array(offs, "<u8").tofile(os.path.join(d, "pages.zix"))
        os.replace(os.path.join(d, "pages.zpk.tmp"), os.path.join(d, "pages.zpk"))
        os.remove(pb)


def dir_size(d):
    t = 0
    for root, _, files in os.walk(d):
        for n in files:
            try:
                t += os.path.getsize(os.path.join(root, n))
            except OSError:
                pass
    return t


# ---- summary and checks ----
def summary(d):
    r = Run(d)
    p, c = r.pics(), r.cands()
    on = p[(p["flags"] & PF["offscreen"]) == 0]
    print("%s: %d pictures (%d off-screen passes), fields %s..%s, %d candidates (%.1f a picture), %d kept frames, %d word sets, %.1f MB"
          % (d, len(p), len(p) - len(on), p["field"].min() if len(p) else "-", p["field"].max() if len(p) else "-",
             len(c), len(c) / max(1, len(on)), len(r.kept()), len(r.words()), dir_size(d) / 1e6))
    if len(on):
        print("  polygons a picture: mean %.0f, max %d; triangles a picture: mean %.0f, max %d"
              % (on["npolys"].mean(), on["npolys"].max(), on["ntris"].mean(), on["ntris"].max()))
        print("  pictures per category: " + ", ".join("%s %d" % (CATS[k], int((on["cat"] == k).sum()))
                                                   for k in range(6) if (on["cat"] == k).any()))
        print("  pictures with a polygon in more than one run of tri_poly: %d" % int((on["nonmono"] > 0).sum()))
    if len(c):
        for col in ("cls0", "cls5"):
            print("  candidates by class at %s: " % ("P 0" if col == "cls0" else "P 0.5") +
                  ", ".join("%s %d" % (CLASSES[k], int((c[col] == k).sum())) for k in range(4)))


def check(d, table=None, nframes=20):
    r = Run(d)
    p, c = r.pics(), r.cands()
    words = r.words()
    pidx = {}
    for i, rec in enumerate(p):
        pidx.setdefault(int(rec["field"]), []).append(i)
    # (1) the port of the rule on every candidate
    bad = 0
    zn0, zn5 = zn_of(0, 50), zn_of(0.5, 50)
    # the picture of each candidate: by cand_first ranges
    starts = p["cand_first"].astype(np.int64)
    pic_of = np.searchsorted(starts, np.arange(len(c)), side="right") - 1
    for i in range(len(c)):
        rec = c[i]
        pr = p[pic_of[i]]
        tsp = words[int(rec["wordset"])]["tsp"]
        menus = int(pr["flags"]) & 1
        fw = int(pr["frame_w"])
        z3 = (rec["z"], rec["z"], rec["z"])
        a = s3d_class(rec["x"], rec["y"], z3, tsp, menus, zn0, fw)
        b = s3d_class(rec["x"], rec["y"], z3, tsp, menus, zn5, fw)
        if a != rec["cls0"] or b != rec["cls5"]:
            if bad < 10:
                print("check: field %d poly %d stored %d/%d port %d/%d" % (rec["field"], rec["poly"], rec["cls0"],
                                                                         rec["cls5"], a, b))
            bad += 1
    print("check 1: %d candidates, the Python port of pvr_s3d_class differs on %d" % (len(c), bad))
    ok = bad == 0
    # (2) against stereo_soft.c's table (SA_S3D_TABLE, same run; its last column = the 3D build's class at the
    # table's Zc and P; this compares the census's class at P 0 for the candidates, and WORLD for the others)
    if table:
        cand_by = {}
        for i in range(len(c)):
            cand_by[(int(c[i]["field"]), int(c[i]["poly"]), int(pic_of[i]))] = int(c[i]["cls0"])
        n = diff = 0
        rfield = rrender = None
        pic_i = None
        for line in open(table):
            f = line.split()
            if not f:
                continue
            if f[0] == "R":
                rfield = int(f[2])
                rrender = int(f[4])
                pic_i = None
                for i in pidx.get(rfield, []):
                    if int(p[i]["frame_id"]) == rrender:
                        pic_i = i
                continue
            if f[0] != "P" or pic_i is None:
                continue
            poly, tcls = int(f[1]), int(f[-1])
            mine = cand_by.get((rfield, poly, pic_i), 1)
            n += 1
            if mine != tcls:
                if diff < 10:
                    print("check 2: field %d render %d poly %d table %d census %d" % (rfield, rrender, poly, tcls, mine))
                diff += 1
        print("check 2: %d polygons of %s compared, %d differ" % (n, os.path.basename(table), diff))
        ok = ok and diff == 0 and n > 0
    # (3) the C tool's reclass on kept frames
    ks = r.kept()
    if ks and nframes:
        exe = tool_exe()
        step = max(1, len(ks) // nframes)
        tot = 0
        for k in ks[::step][:nframes]:
            u = unpack(r, k["file"])
            out = subprocess.run([exe, u, os.path.dirname(u), "--reclass"], capture_output=True, text=True)
            os.remove(u)
            line = out.stdout.strip().splitlines()[-1] if out.stdout.strip() else out.stderr.strip()
            print("check 3: " + line)
            tot += out.returncode != 0
        print("check 3: %d kept frames reclassified by pvr_s3d.h compiled, %d with a difference"
              % (len(ks[::step][:nframes]), tot))
        ok = ok and tot == 0
    print("check: %s" % ("OK" if ok else "FAILED"))
    return ok


# ---- re-render ----
def tool_exe():
    exe = os.path.join(REPO, "build", "s3d", "s3d_render.exe")
    srcs = [os.path.join(REPO, p) for p in ("tools/research/s3d_render.c", "source/platform/host/pvr_soft.c",
                                             "source/core/video/pvr_tex.c", "source/core/video/pvr_s3d.h",
                                             "source/core/video/pvr_s3d_cut.h", "source/core/video/pvr_s3d_look.h",
                                             "source/core/video/pvr_s3d_focus.h")]
    if not os.path.exists(exe) or any(os.path.getmtime(s) > os.path.getmtime(exe) for s in srcs):
        cl = os.environ.get("CLANG") or "C:/Program Files/Microsoft Visual Studio/18/Community/VC/Tools/Llvm/x64/bin/clang.exe"
        os.makedirs(os.path.dirname(exe), exist_ok=True)
        subprocess.check_call([cl, "-O2", "-std=c11", "-I" + os.path.join(REPO, "source"), "-Wall", "-ffp-contract=off",
                               "-D_CRT_SECURE_NO_WARNINGS"] + srcs[:3] + ["-o", exe])
    return exe


def unpack(r, name, out=None):
    """a kept frame with its pages appended (.s3u, what s3d_render reads); returns the path."""
    fr = r.frame(name)
    ps = r.page_store()
    out = out or os.path.join(r.d, "tmp_" + os.path.basename(name).replace(".gz", "").replace(".s3f", ".s3u"))
    with open(out, "wb") as f:
        f.write(fr["raw"])
        for pg, pid in fr["pages"]:
            f.write(ps.get(int(pid)))
    return out


def render(d, field, outdir, opts, png=False):
    r = Run(d)
    k = r.find_kept(field)
    os.makedirs(outdir, exist_ok=True)
    u = unpack(r, k["file"], os.path.join(outdir, "frame_%07d.s3u" % k["field"]))
    t0 = time.time()
    out = subprocess.run([tool_exe(), u, outdir] + opts, capture_output=True, text=True)
    os.remove(u)
    sys.stdout.write(out.stdout)
    sys.stderr.write(out.stderr)
    if out.returncode:
        raise SystemExit(out.returncode)
    print("render: %.2f s; kept frame %s (%s)" % (time.time() - t0, k["file"], k["scene"]))
    if png:
        from PIL import Image
        ss = ["6"]
        if "--s" in opts:
            ss = opts[opts.index("--s") + 1].split(",")
        base = os.path.join(outdir, "s3d_%07d" % k["field"])
        for s in ss:
            s = "%g" % float(s)
            L = Image.open(base + "_S%s_L.ppm" % s).convert("RGB").resize((400, 240), Image.LANCZOS)
            R = Image.open(base + "_S%s_R.ppm" % s).convert("RGB").resize((400, 240), Image.LANCZOS)
            L.save(base + "_S%s_L.png" % s)
            R.save(base + "_S%s_R.png" % s)
            sbs = Image.new("RGB", (800, 240))
            sbs.paste(L, (0, 0))
            sbs.paste(R, (400, 0))
            sbs.save(base + "_S%s_sbs.png" % s)
            la, ra = np.asarray(L), np.asarray(R)
            Image.fromarray(np.stack([la[:, :, 0], ra[:, :, 1], ra[:, :, 2]], axis=2)).save(base + "_S%s_anaglyph.png" % s)
        Image.open(base + "_mono.ppm").convert("RGB").resize((400, 240), Image.LANCZOS).save(base + "_mono.png")


# ---- coverage ----
def coverage(data, out=None):
    rows = {}
    for name in sorted(os.listdir(os.path.join(data, "runs"))):
        d = os.path.join(data, "runs", name)
        r = Run(d)
        p = r.pics()
        if not len(p):
            continue
        p = p[(p["flags"] & PF["offscreen"]) == 0]
        keys = np.stack([p["character"].astype(np.int64), p["lv"].astype(np.int64), p["act"].astype(np.int64),
                         p["cat"].astype(np.int64), p["ev"].astype(np.int64)], 1)
        uk, inv, cnt = np.unique(keys, axis=0, return_inverse=True, return_counts=True)
        kept = np.bincount(inv.ravel(), weights=((p["flags"] & PF["kept"]) != 0).astype(float), minlength=len(uk))
        for j, k in enumerate(uk):
            key = (name,) + tuple(int(x) for x in k)
            rows[key] = (int(cnt[j]), int(kept[j]))
    lines = ["run\tcharacter\tlevel\tact\tcategory\tevent\tpictures\tkept"]
    for (name, ch, lv, act, cat, ev), (n, k) in sorted(rows.items()):
        lines.append("%s\t%s\t%d\t%d\t%s\t%s\t%d\t%d" % (name, CHARS.get(ch, str(ch)), lv, act, CATS[cat] if cat < 6 else cat,
                                                     "EV%04X" % ev if ev >= 0 else "-", n, k))
    text = "\n".join(lines) + "\n"
    if out:
        open(out, "w").write(text)
    else:
        sys.stdout.write(text)


# ---- the driver ----
COMMON = {"SA_RTC_BASE": "2400000000", "SA_NO_RENDER": "1", "SA_SCENELOG": "scenes.txt",
          "SA_SCENELOG_RAW": "scenes_raw.txt", "SA_S3D_CENSUS": "."}


def parse_settings(s):
    out = {}
    i, n = 0, len(s)
    while i < n:
        j = s.find("=", i)
        if j < 0:
            break
        key = s[i:j].strip()
        if j + 1 < n and s[j + 1] == '"':
            k = s.index('"', j + 2)
            val = s[j + 2:k]
            i = k + 1
        else:
            k = s.find(";", j)
            k = n if k < 0 else k
            val = s[j + 1:k]
            i = k
        out[key] = val
        while i < n and s[i] == ";":
            i += 1
    return out


def runlist(path):
    out = []
    for line in open(path):
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        f = line.split("|", 3)
        name, runner, fields, sets = f[0], f[1], int(f[2]), f[3] if len(f) > 3 else ""
        if sets.startswith("chain:"):
            _, ch, targets, seed, bot = sets.split(":", 4)
            env = {"SA_WARP": "%s:%s" % (ch, targets), "SA_BOT_SEED": seed, "SA_BOT_FRAMES": bot, "SA_BOT_LIVES": "1"}
            fields = fields or 1000000
        else:
            env = parse_settings(sets)
        out.append(dict(name=name, runner=runner, fields=fields, env=env))
    return out


def runner_path(r):
    if r == "exact":
        return os.path.join(REPO, "build", "host", "sarecomp-host.exe")
    if r == "fast":
        return os.path.join(REPO, "build", "host-fast", "sarecomp-host.exe")
    return r


def local_env():
    """SA_CONTENT and SA_GDI from tools/local.env (the worktree's or the main checkout's)."""
    vals = {}
    try:  # a worktree has none: the main checkout's (as tools/localenv.sh does)
        common = subprocess.run(["git", "-C", REPO, "rev-parse", "--path-format=absolute", "--git-common-dir"],
                                capture_output=True, text=True).stdout.strip()
    except OSError:
        common = ""
    cands = [os.path.join(REPO, "tools", "local.env")]
    if common:
        cands.append(os.path.join(os.path.dirname(common), "tools", "local.env"))
    for p in cands:
        if vals:
            break
        if os.path.exists(p):
            for line in open(p):
                line = line.strip()
                if "=" in line and not line.startswith("#"):
                    k, v = line.split("=", 1)
                    vals[k.strip()] = v.strip().strip('"')
    return vals


def main_checkout():
    try:
        common = subprocess.run(["git", "-C", REPO, "rev-parse", "--path-format=absolute", "--git-common-dir"],
                                capture_output=True, text=True).stdout.strip()
    except OSError:
        return REPO
    return os.path.dirname(common) if common else REPO


def expand(v):
    """$TRACE and $YARD: the maintainer's recordings (environment, else the main checkout's build/trace and
    build/yardstick/record)."""
    m = main_checkout()
    tr = os.environ.get("TRACE") or os.path.join(m, "build", "trace")
    yd = os.environ.get("YARD") or os.path.join(m, "build", "yardstick", "record")
    return v.replace("$TRACE", tr.replace("\\", "/")).replace("$YARD", yd.replace("\\", "/"))


def run_one(item, data, keep, content, gdi, log):
    d = os.path.join(data, "runs", item["name"])
    if os.path.exists(os.path.join(d, "done.txt")):
        return
    if os.path.exists(d):
        shutil.rmtree(d)  # this driver's own partial run
    os.makedirs(os.path.join(d, "build", "host"))
    e = {k: v for k, v in os.environ.items() if not k.startswith("SA_")}
    e.update(COMMON)
    e["SA_S3D_CENSUS_KEEP"] = str(keep)
    e.update({k: expand(v) for k, v in item["env"].items()})
    exe = runner_path(item["runner"])
    with open(os.path.join(d, "settings.txt"), "w") as f:
        f.write("runner %s\nfields %d\n" % (exe, item["fields"]))
        for k in sorted(e):
            if k.startswith("SA_"):
                f.write("%s=%s\n" % (k, e[k]))
    t0 = time.time()
    flags = getattr(subprocess, "BELOW_NORMAL_PRIORITY_CLASS", 0)
    with open(os.path.join(d, "out.txt"), "w") as lo:
        rc = subprocess.call([exe, content, gdi, str(item["fields"])], cwd=d, env=e, stdout=lo,
                             stderr=subprocess.STDOUT, creationflags=flags)
    wall = time.time() - t0
    for f in ("ram_f0.bin", "ram.bin", "aram.bin", "out.ppm"):
        p = os.path.join(d, "build", "host", f)
        if os.path.exists(p):
            os.remove(p)
    t1 = time.time()
    pack(d)
    r = Run(d)
    p = r.pics()
    last = ""
    for line in open(os.path.join(d, "out.txt"), errors="replace"):
        if line.startswith(("s3d-census: pictures", "replay:", "warpbot: done", "bot:", "run: ")):
            last += line
    with open(os.path.join(d, "done.txt"), "w") as f:
        f.write("exit %d\nwall %.0f s\npack %.0f s\npictures %d\nlast field %s\nkept %d\nbytes %d\n%s" % (
            rc, wall, time.time() - t1, len(p), int(p["field"].max()) if len(p) else -1, len(r.kept()), dir_size(d), last))
    log("%s: exit %d, %.0f s, %d pictures, %d kept, %.0f MB" % (item["name"], rc, wall, len(p), len(r.kept()),
                                                                dir_size(d) / 1e6))


def cmd_run(path, data, jobs, only, keep):
    items = runlist(path)
    if only:
        items = [i for i in items if i["name"] in only]
    le = local_env()
    content = os.environ.get("CONTENT") or le.get("SA_CONTENT")
    gdi = os.environ.get("GDI") or le.get("SA_GDI")
    if content and not os.path.exists(os.path.join(content, "postpal-main-ram.bin")):
        import glob
        g = sorted(glob.glob(os.path.join(content, "content-*")))
        if g:
            content = g[0]
    if not content or not gdi:
        raise SystemExit("s3d_census: no SA_CONTENT / SA_GDI (tools/local.env or CONTENT / GDI)")
    os.makedirs(os.path.join(data, "runs"), exist_ok=True)
    lock = threading.Lock()
    logp = os.path.join(data, "campaign.log")

    def log(msg):
        with lock:
            line = time.strftime("%Y-%m-%d %H:%M:%S ") + msg
            print(line, flush=True)
            with open(logp, "a") as f:
                f.write(line + "\n")

    queue = list(items)

    def worker():
        while True:
            with lock:
                if not queue:
                    return
                it = queue.pop(0)
            try:
                if not os.path.exists(os.path.join(data, "runs", it["name"], "done.txt")):
                    log("%s: start (%s, %d fields)" % (it["name"], it["runner"], it["fields"]))
                run_one(it, data, keep, content, gdi, log)
            except Exception as ex:  # one failed run does not stop the others
                log("%s: driver error %r" % (it["name"], ex))

    ts = [threading.Thread(target=worker) for _ in range(jobs)]
    for t in ts:
        t.start()
    for t in ts:
        t.join()
    log("campaign: all runs of %s done" % path)


def cmd_runlist(data):
    print("run\tstate\texit\tlast field\tpictures\tkept\tMB\twall s")
    for name in sorted(os.listdir(os.path.join(data, "runs"))):
        d = os.path.join(data, "runs", name)
        dn = os.path.join(d, "done.txt")
        if not os.path.exists(dn):
            print("%s\trunning or cut off\t\t\t\t\t%.0f\t" % (name, dir_size(d) / 1e6))
            continue
        kv = {}
        for line in open(dn):
            f = line.split(" ", 1)
            if len(f) == 2:
                kv.setdefault(f[0], f[1].strip())
        print("%s\tdone\t%s\t%s\t%s\t%s\t%.0f\t%s" % (name, kv.get("exit"), kv.get("last"), kv.get("pictures"),
                                                     kv.get("kept"), int(kv.get("bytes", 0)) / 1e6,
                                                     kv.get("wall", "").replace(" s", "")))


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    cmd, a = argv[1], argv[2:]

    def opt(name, default=None):
        if name in a:
            i = a.index(name)
            v = a[i + 1]
            del a[i:i + 2]
            return v
        return default

    if cmd == "run":
        data = opt("--data")
        jobs = int(opt("--jobs", "2"))
        only = opt("--only")
        keep = int(opt("--keep", "600"))
        cmd_run(a[0], data, min(jobs, 2), only.split(",") if only else None, keep)
    elif cmd == "runlist":
        cmd_runlist(opt("--data"))
    elif cmd == "pack":
        pack(a[0])
    elif cmd == "summary":
        for d in a:
            summary(d)
    elif cmd == "check":
        table = opt("--table")
        n = int(opt("--frames", "20"))
        return 0 if check(a[0], table, n) else 1
    elif cmd == "render":
        png = "--png" in a
        if png:
            a.remove("--png")
        render(a[0], int(a[1]), a[2], a[3:], png)
    elif cmd == "coverage":
        coverage(opt("--data"), opt("--out"))
    else:
        print(__doc__)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))

#!/usr/bin/env python3
"""List or extract files from the GD-ROM data track (ISO9660 in track03).

usage: gdls.py <disc.gdi | track03.bin | track03.iso>               list every file (LBA, size, path)
       gdls.py <disc.gdi | track03.bin | track03.iso> <name> <out>  extract one file (path or bare name)

The data track starts at LBA 45000. With a .gdi its sector size comes from
the track line (2352-byte raw sectors, or 2048 for a .iso track); a bare
track file is read as 2048-byte sectors if it ends in .iso, else 2352.
GDI names may be quoted (Redump, chdman: "name with spaces.bin"); a track
name must be a plain file name next to the .gdi.
"""
import os
import shlex
import struct
import sys

TRACK_LBA = 45000


class Track:
    def __init__(self, path, lba=TRACK_LBA, ssize=2352):
        if ssize not in (2048, 2352):
            raise ValueError("%s: unsupported sector size %d" % (path, ssize))
        self.f = open(path, "rb")
        self.lba = lba
        self.ssize = ssize
        self.skip = 16 if ssize == 2352 else 0

    def sector(self, lba):
        if lba < self.lba:
            raise IOError("LBA %d is before the track (LBA %d)" % (lba, self.lba))
        self.f.seek((lba - self.lba) * self.ssize + self.skip)
        d = self.f.read(2048)
        if len(d) < 2048:
            raise IOError("track truncated at LBA %d" % lba)
        return d

    def read(self, lba, size):
        out = bytearray()
        while len(out) < size:
            out += self.sector(lba)
            lba += 1
        return bytes(out[:size])


def read_gdi(path):
    """The track lines of a .gdi: [(no, lba, ctrl, ssize, file path, offset)]."""
    with open(path, encoding="latin-1") as f:
        lines = [l for l in f.read().lstrip("\ufeff\xef\xbb\xbf").splitlines() if l.strip()]
    if not lines:
        raise ValueError("%s: empty" % path)
    count = int(lines[0].split()[0])
    d = os.path.dirname(os.path.abspath(path))
    tracks = []
    for i, l in enumerate(lines[1:count + 1]):
        w = shlex.split(l, posix=True)
        if len(w) != 6:
            raise ValueError("%s: cannot parse track line %d" % (path, i + 1))
        # a track is a plain file name next to the .gdi (as core/hw/hle.c): no folder, drive or "..", so a .gdi
        # cannot name another file as a track (real TOSEC and Redump names never have one)
        if any(c in w[4] for c in "/\\:") or ".." in w[4]:
            raise ValueError("%s: track %s: %s is not a plain file name (no folder, drive or ..)" % (path, w[0], w[4]))
        tracks.append((int(w[0]), int(w[1]), int(w[2]), int(w[3]), os.path.join(d, w[4]), int(w[5])))
    return tracks


def open_data_track(path):
    """The data track (LBA 45000) of a .gdi, or a bare track file."""
    if path.lower().endswith(".gdi"):
        for no, lba, ctrl, ssize, name, off in read_gdi(path):
            if lba == TRACK_LBA:
                return Track(name, lba, ssize)
        raise ValueError("%s: no data track at LBA %d" % (path, TRACK_LBA))
    return Track(path, TRACK_LBA, 2048 if path.lower().endswith(".iso") else 2352)


def walk(t, lba, size, prefix, out, seen=None):
    seen = set() if seen is None else seen
    if lba in seen:  # a directory that contains itself (damaged image)
        return
    seen.add(lba)
    data = t.read(lba, size)
    pos = 0
    while pos < len(data):
        n = data[pos]
        if n == 0:
            pos = (pos // 2048 + 1) * 2048
            continue
        rec = data[pos:pos + n]
        pos += n
        if n < 34 or 33 + rec[32] > n:  # damaged record: skipped
            continue
        elba = struct.unpack_from("<I", rec, 2)[0]
        esize = struct.unpack_from("<I", rec, 10)[0]
        flags = rec[25]
        nl = rec[32]
        name = rec[33:33 + nl]
        if name in (b"\x00", b"\x01"):
            continue
        name = name.decode("ascii", "replace").split(";")[0]
        path = prefix + "/" + name
        if flags & 2:
            walk(t, elba, esize, path, out, seen)
        else:
            out.append((elba, esize, path))


def root_files(t):
    pvd = t.sector(TRACK_LBA + 16)
    root = pvd[156:156 + 34]
    files = []
    walk(t, struct.unpack_from("<I", root, 2)[0], struct.unpack_from("<I", root, 10)[0], "", files)
    return files


def main():
    try:
        t = open_data_track(sys.argv[1])
        files = root_files(t)
        if len(sys.argv) >= 4:
            want = sys.argv[2].upper()
            for lba, size, path in files:
                if path.upper() == want or path.upper().split("/")[-1] == want:
                    open(sys.argv[3], "wb").write(t.read(lba, size))
                    print("extracted %s (%d bytes, lba %d)" % (path, size, lba))
                    return
            sys.exit("not found: " + sys.argv[2])
    except (IOError, OSError, ValueError) as e:
        sys.exit("gdls: %s" % e)
    for lba, size, path in sorted(files):
        print("%7d %10d %s" % (lba, size, path))


if __name__ == "__main__":
    main()

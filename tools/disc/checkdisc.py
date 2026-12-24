#!/usr/bin/env python3
"""Check a disc image and a RAM snapshot before the long steps start (tools/setup.sh).

usage: python -I tools/disc/checkdisc.py --gdi FILE              the .gdi, its tracks and the release
       python -I tools/disc/checkdisc.py --snapshot DIR          postpal-main-ram.bin and boot.bin in DIR
       python -I tools/disc/checkdisc.py --snapshot DIR --prepared   and the whole image is the one prepared
                                                                     from the disc (GAMEID_COLD_FNV)
       python -I tools/disc/checkdisc.py --gdi FILE --tracks     the .gdi's track files, one path a line
       python -I tools/disc/checkdisc.py --kind DIR              prints prepared, installer, other or none: which
                                                                 image DIR/postpal-main-ram.bin is (whole-file FNV)

The expected release comes from source/core/hw/gameid_tab.h, the table the app itself checks against
(source/core/hw/gameid.c): the disc's IP.BIN must name the European release (product MK-5100050 and its version),
and the snapshot's program text must have the table's hash. Prints one line per check; exits 1 with the reason when
one fails. Standard library only.
"""
import argparse
import os
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import gdls  # noqa: E402

TAB = os.path.join(os.path.dirname(os.path.dirname(HERE)), "source", "core", "hw", "gameid_tab.h")
RAM_BASE, RAM_SIZE = 0x8C000000, 16 << 20


def table():
    """The #defines of gameid_tab.h: numbers as int, strings as str."""
    t = {}
    with open(TAB, encoding="latin-1") as f:
        for m in re.finditer(r'^#define (GAMEID_\w+)\s+(0x[0-9A-Fa-f]+|\d+)u?\s*$|^#define (GAMEID_\w+)\s+"(.*)"\s*$',
                             f.read(), re.M):
            if m.group(1):
                t[m.group(1)] = int(m.group(2), 0)
            else:
                t[m.group(3)] = m.group(4)
    return t


def fnv_words(data, h=2166136261):
    """FNV-1a over little-endian 32-bit words (tools/disc/mkgameid.py, dc_hw.c's fnv_words)."""
    if len(data) % 4:
        data = data + b"\0" * (4 - len(data) % 4)
    for (w,) in struct.iter_unpack("<I", data):
        h = ((h ^ w) * 16777619) & 0xFFFFFFFF
    return h


def fail(msg):
    print("checkdisc: " + msg, file=sys.stderr)
    sys.exit(1)


def check_gdi(path, t):
    if not os.path.isfile(path):
        fail("no file %s" % path)
    try:
        tracks = gdls.read_gdi(path)
    except (ValueError, OSError) as e:
        fail("%s is not a readable .gdi: %s" % (path, e))
    total = 0
    for no, lba, ctrl, ssize, name, off in tracks:
        if not os.path.isfile(name):
            fail("track %d is missing: %s (the .gdi names it; put it next to the .gdi)" % (no, name.replace("\\", "/")))
        total += os.path.getsize(name)
    try:
        ip = gdls.open_data_track(path).sector(gdls.TRACK_LBA)
    except (ValueError, OSError) as e:
        fail("cannot read the data track of %s: %s" % (path, e))
    product = ip[0x40:0x4A].decode("latin-1")
    version = ip[0x4A:0x50].decode("latin-1")
    area = ip[0x30:0x38].decode("latin-1")
    if product != t["GAMEID_IP_PRODUCT"] or version != t["GAMEID_IP_VERSION"]:
        fail("the disc is %r %r (area %r): this app runs only the European Sonic Adventure (PAL, %s)"
             % (product.strip(), version.strip(), area.strip(), t["GAMEID_IP_PRODUCT"]))
    print("disc: the European Sonic Adventure (PAL, %s), %d tracks, %d MB" % (product.strip(), len(tracks), total >> 20))
    return tracks


def check_snapshot(d, t, prepared=False):
    d = d.replace("\\", "/")
    ram_p, boot_p = d + "/postpal-main-ram.bin", d + "/boot.bin"
    if not os.path.isfile(ram_p):
        fail("no postpal-main-ram.bin in %s" % d)
    if os.path.getsize(ram_p) != RAM_SIZE:
        fail("%s has %d bytes, not %d" % (ram_p, os.path.getsize(ram_p), RAM_SIZE))
    with open(ram_p, "rb") as f:
        ram = f.read()
    text = ram[t["GAMEID_TEXT_BASE"] - RAM_BASE:t["GAMEID_TEXT_END"] - RAM_BASE]
    h = fnv_words(text)
    if h != t["GAMEID_TEXT_FNV"]:
        fail("%s is not the European release's snapshot (program id %08X, want %08X)"
             % (ram_p, h, t["GAMEID_TEXT_FNV"]))
    if not os.path.isfile(boot_p):
        fail("no boot.bin in %s (the PC steps need it next to the snapshot)" % d)
    with open(boot_p, "rb") as f:
        if f.read(len(text)) != text:
            fail("%s does not start with the snapshot's program: the two files come from different installs" % boot_p)
    if prepared:
        h = fnv_words(ram)
        if h != t["GAMEID_COLD_FNV"]:
            fail("%s is not the image prepared from the disc (fnv %08X, want %08X)" % (ram_p, h, t["GAMEID_COLD_FNV"]))
    print("snapshot: %s is the European release's snapshot, boot.bin matches" % d)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--gdi")
    ap.add_argument("--snapshot")
    ap.add_argument("--tracks", action="store_true")
    ap.add_argument("--prepared", action="store_true")
    ap.add_argument("--kind")
    a = ap.parse_args()
    if a.kind:  # which image a folder's postpal-main-ram.bin is, for tools/gates.sh's expected lines
        t = table()
        p = a.kind.replace("\\", "/") + "/postpal-main-ram.bin"
        if not os.path.isfile(p) or os.path.getsize(p) != RAM_SIZE:
            print("none")
            return
        with open(p, "rb") as f:
            h = fnv_words(f.read())
        print("prepared" if h == t["GAMEID_COLD_FNV"] else "installer" if h == t["GAMEID_SNAP_FNV"] else "other")
        return
    if not a.gdi and not a.snapshot:
        ap.error("give --gdi, --snapshot or both")
    if a.tracks and not a.gdi:
        ap.error("--tracks needs --gdi")
    t = table()
    if a.tracks:
        try:
            for _no, _lba, _ctrl, _ss, name, _off in gdls.read_gdi(a.gdi):
                print(os.path.abspath(name).replace("\\", "/"))
        except (ValueError, OSError) as e:
            fail("%s: %s" % (a.gdi, e))
        return
    if a.gdi:
        check_gdi(a.gdi, t)
    if a.snapshot:
        check_snapshot(a.snapshot, t, a.prepared)


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Generate source/core/hw/gameid_tab.h: the boot identity constants of Sonic
Adventure, the European release (source/core/hw/gameid.c, docs/MODS.md).

usage: python -I tools/disc/mkgameid.py --gdi FILE [--content DIR] [--cold DIR] [--out FILE]

Reads the content folder's boot.bin and postpal-main-ram.bin (default:
SA_CONTENT, tools/localenv.py) and the disc,
and writes the header (hashes, LBAs and IP.BIN fields only; no game data) to --out, by default
source/core/hw/gameid_tab.h (through a temporary file renamed when whole; "-" prints it):
  - the FNV-1a over 32-bit words (as dc_hw.c's fnv_words) of the snapshot's
    program text [0x8C010000, 0x8C1BE000), after checking that it is
    byte-identical to boot.bin[0:0x1AE000] (the disc's 1ST_READ.BIN), and of the whole snapshot;
  - 1ST_READ.BIN's directory record and the FNV of its content;
  - IP.BIN's hardware id, area, product and version;
  - the /SONICAD directory record and the FNV of its sectors;
  - from --cold DIR, a folder the PC tool's search wrote (SA_COLD_FIND=1 SA_COLDBOOT=DIR, the runner of
    tools/run_host.sh): the FNV of the start-up image prepared from the disc, the FNV of each of its 16 MiB
    (for the log when an image differs) and the instruction count of its stop (coldboot-cpu.txt's
    "instructions"), which the apps' first start checks and stops at (source/core/hw/coldboot.c). Without
    --cold these keep the values of the header there now (read before anything is written).
Refuses a disc whose IP.BIN is not the European release's (product MK-5100050 and its version).
"""
import argparse
import os
import re
import struct
import sys

sys.path[0:0] = [os.path.dirname(os.path.abspath(__file__)),  # gdls
                 os.path.dirname(os.path.dirname(os.path.abspath(__file__)))]  # localenv (tools/)
import gdls  # noqa: E402
import localenv  # noqa: E402

TEXT_BASE, TEXT_END = 0x8C010000, 0x8C1BE000
HEADER = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))),
                      "source", "core", "hw", "gameid_tab.h")


def fnv_words(data, h=2166136261):
    """FNV-1a over little-endian 32-bit words; a partial last word is zero-padded."""
    if len(data) % 4:
        data = data + b"\0" * (4 - len(data) % 4)
    for (w,) in struct.iter_unpack("<I", data):
        h = ((h ^ w) * 16777619) & 0xFFFFFFFF
    return h


def find(t, lba, size, name):
    """(lba, size, is_dir) of name in a directory, or None."""
    data = t.read(lba, size)
    for s in range(0, len(data), 2048):
        p = 0
        while p < 2048:
            n = data[s + p]
            if n == 0 or p + n > 2048:
                break
            r = data[s + p:s + p + n]
            p += n
            if n < 34 or 33 + r[32] > n:
                continue
            nm = r[33:33 + r[32]].split(b";")[0].decode("latin-1").upper()
            if nm.endswith(".") and len(nm) > 1:
                nm = nm[:-1]
            if nm == name:
                return struct.unpack_from("<I", r, 2)[0], struct.unpack_from("<I", r, 10)[0], bool(r[25] & 2)
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--gdi", required=True)
    ap.add_argument("--content")
    ap.add_argument("--cold")
    ap.add_argument("--out", default=HEADER)
    a = ap.parse_args()
    content = localenv.content_dir(a.content)  # --content, else SA_CONTENT, else the PC installer's
    boot = open(os.path.join(content, "boot.bin"), "rb").read()
    ram = open(os.path.join(content, "postpal-main-ram.bin"), "rb").read()
    if len(ram) != 16 << 20:
        sys.exit("postpal-main-ram.bin: %d bytes, not 16 MiB" % len(ram))
    text = ram[TEXT_BASE - 0x8C000000:TEXT_END - 0x8C000000]
    if boot[:len(text)] != text:
        sys.exit("the snapshot's program text differs from boot.bin[0:0x%X]" % len(text))
    t = gdls.open_data_track(a.gdi)
    ip = t.sector(gdls.TRACK_LBA)
    hw, area, product, version = ip[0:16], ip[0x30:0x38], ip[0x40:0x4A], ip[0x4A:0x50]
    if product != b"MK-5100050" or version != b"V1.003":
        sys.exit("disc is %r %r area %r: not the European Sonic Adventure (PAL, MK-5100050)" % (product, version, area))
    pvd = t.sector(gdls.TRACK_LBA + 16)
    if pvd[1:6] != b"CD001":
        sys.exit("no ISO9660 volume descriptor")
    rl, rs = struct.unpack_from("<I", pvd, 158)[0], struct.unpack_from("<I", pvd, 166)[0]
    fr = find(t, rl, rs, "1ST_READ.BIN")
    sd = find(t, rl, rs, "SONICAD")
    if not fr or fr[2] or not sd or not sd[2]:
        sys.exit("1ST_READ.BIN or SONICAD not found in the root directory")
    fr_fnv = fnv_words(t.read(fr[0], fr[1]))
    dir_fnv = fnv_words(t.read(sd[0], (sd[1] + 2047) // 2048 * 2048))
    if a.cold:
        cold = open(os.path.join(a.cold, "postpal-main-ram.bin"), "rb").read()
        if len(cold) != 16 << 20:
            sys.exit("%s: postpal-main-ram.bin is %d bytes, not 16 MiB" % (a.cold, len(cold)))
        cold_fnv = fnv_words(cold)
        cold_mib = [fnv_words(cold[i << 20:(i + 1) << 20]) for i in range(16)]
        first = open(os.path.join(a.cold, "coldboot-cpu.txt")).readline().split()
        cold_cycles = int(first[first.index("instructions") + 1])
    else:
        here = open(HEADER).read()
        cold_cycles = int(here.split("GAMEID_COLD_CYCLES")[1].split()[0].rstrip("u"))
        cold_fnv = int(here.split("GAMEID_COLD_FNV ")[1].split()[0].rstrip("u"), 16)
        cold_mib = [int(x, 16) for x in re.findall(r"0x([0-9A-F]{8})u", here.split("GAMEID_COLD_MIB")[1])[:16]]
        if len(cold_mib) != 16:
            sys.exit("%s holds no GAMEID_COLD_MIB table: give --cold" % HEADER)
    snap_fnv = fnv_words(ram)
    if snap_fnv == cold_fnv:  # the image prepared from the disc, not the installer's: keep the header's value
        m = re.search(r"GAMEID_SNAP_FNV\s+0x([0-9A-Fa-f]{8})u", open(HEADER).read())
        if not m:
            sys.exit("%s/postpal-main-ram.bin is the image prepared from the disc and %s holds no GAMEID_SNAP_FNV: "
                     "give --content with the PC installer's folder" % (content, HEADER))
        snap_fnv = int(m.group(1), 16)
        print("the content is the image prepared from the disc: GAMEID_SNAP_FNV kept as %08X" % snap_fnv,
              file=sys.stderr)
    q = lambda b: '"%s"' % b.decode("latin-1")
    mib = ",".join((" \\\n   " if i % 4 == 0 else "") + " 0x%08Xu" % h for i, h in enumerate(cold_mib))
    out = """/* Generated by tools/disc/mkgameid.py from the Sonic Adventure PAL v1.003 disc and
 * the installer's RAM snapshot: do not edit. Hashes are FNV-1a over
 * little-endian 32-bit words (dc_hw.c's fnv_words); LBAs as on disc (FAD - 150).
 * Used by gameid.c (docs/MODS.md) and coldboot.c. */
#pragma once

/* the snapshot's program text, byte-identical to the disc's 1ST_READ.BIN */
#define GAMEID_TEXT_BASE  0x%08Xu
#define GAMEID_TEXT_END   0x%08Xu
#define GAMEID_TEXT_FNV   0x%08Xu
/* the FNV of the installer's whole snapshot (a later start logs when its image is neither this nor the prepared one) */
#define GAMEID_SNAP_FNV   0x%08Xu

/* IP.BIN (FAD 45150): hardware id, area, product, version */
#define GAMEID_IP_HW      %s
#define GAMEID_IP_AREA    %s
#define GAMEID_IP_PRODUCT %s
#define GAMEID_IP_VERSION %s

/* 1ST_READ.BIN in the root directory */
#define GAMEID_1ST_LBA    %du
#define GAMEID_1ST_SIZE   %du
#define GAMEID_1ST_FNV    0x%08Xu

/* the /SONICAD directory: its record and the FNV of its sectors */
#define GAMEID_DIR_LBA    %du
#define GAMEID_DIR_SIZE   %du
#define GAMEID_DIR_FNV    0x%08Xu

/* the start-up RAM image made from the disc (coldboot.c): the instruction count of its stop and its FNV */
#define GAMEID_COLD_CYCLES %du
#define GAMEID_COLD_FNV   0x%08Xu
/* the FNV of each MiB of that image, for the log when a prepared image differs */
#define GAMEID_COLD_MIB {%s}
""" % (TEXT_BASE, TEXT_END, fnv_words(text), snap_fnv, q(hw), q(area), q(product), q(version),
       fr[0], fr[1], fr_fnv, sd[0], sd[1], dir_fnv, cold_cycles, cold_fnv, mib)
    if a.out == "-":
        sys.stdout.buffer.write(out.encode("latin-1"))
        return
    tmp = a.out + ".tmp"
    with open(tmp, "w", encoding="latin-1", newline="\n") as f:  # LF line ends on Windows too
        f.write(out)
    os.replace(tmp, a.out)
    print("wrote " + a.out)


if __name__ == "__main__":
    main()

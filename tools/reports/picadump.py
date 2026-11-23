#!/usr/bin/env python3
"""Decode a PICA200 command list saved by the 3DS build's GPU wait (gpu_cmdlist.bin, pvr_c3d.c
pvr_c3d_gpu_dump): the frame the GPU never reported finished.

usage: python -I tools/reports/picadump.py <run folder>/gpu_cmdlist.bin [--all]

Prints a summary (commands, draws, vertex counts, texture / attribute / index / framebuffer addresses)
and every physical address the GPU would read or write that lies outside VRAM (0x18000000-0x185FFFFF)
and FCRAM (0x20000000-0x27FFFFFF), and a list that does not end with FINALIZE (0x0010): the usual
reasons a real PICA200 stops for good where Azahar goes on. --all lists every register write.

Format (3dbrew "GPU/Internal Registers"): each command is a parameter word then a header word (bits 0-15
the register, 16-19 the byte mask, 20-27 the number of extra parameters, 31 = consecutive registers),
then the extra parameters, padded to 8 bytes.
"""
import struct
import sys

NAMES = {
    0x0010: "FINALIZE", 0x0041: "VIEWPORT_WIDTH", 0x0080: "TEXUNIT_CONFIG", 0x0081: "TEXUNIT0_BORDER",
    0x0082: "TEXUNIT0_DIM", 0x0083: "TEXUNIT0_PARAM", 0x0084: "TEXUNIT0_LOD", 0x0085: "TEXUNIT0_ADDR1",
    0x008E: "TEXUNIT0_TYPE", 0x0095: "TEXUNIT1_ADDR", 0x009D: "TEXUNIT2_ADDR", 0x0110: "FRAMEBUFFER_INVALIDATE",
    0x0111: "FRAMEBUFFER_FLUSH", 0x011C: "DEPTHBUFFER_LOC", 0x011D: "COLORBUFFER_LOC", 0x011E: "FRAMEBUFFER_DIM",
    0x0200: "ATTRIBBUFFERS_LOC", 0x0227: "INDEXBUFFER_CONFIG", 0x0228: "NUMVERTICES", 0x022E: "DRAWARRAYS",
    0x022F: "DRAWELEMENTS", 0x0231: "VTX_FUNC", 0x0238: "CMDBUF_SIZE0", 0x0239: "CMDBUF_SIZE1",
    0x023A: "CMDBUF_ADDR0", 0x023B: "CMDBUF_ADDR1", 0x023C: "CMDBUF_JUMP0", 0x023D: "CMDBUF_JUMP1",
}
for i in range(12):
    NAMES[0x0203 + 3 * i] = "ATTRIBBUFFER%d_OFFSET" % i
    NAMES[0x0204 + 3 * i] = "ATTRIBBUFFER%d_CONFIG1" % i
    NAMES[0x0205 + 3 * i] = "ATTRIBBUFFER%d_CONFIG2" % i

ADDR_SHIFT3 = {0x0085: "texture 0", 0x0095: "texture 1", 0x009D: "texture 2", 0x011C: "depth buffer",
               0x011D: "colour buffer", 0x0200: "attribute base", 0x023A: "command buffer 0",
               0x023B: "command buffer 1"}


def gpu_ok(pa):
    return 0x18000000 <= pa < 0x18600000 or 0x20000000 <= pa < 0x28000000


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 64
    data = open(sys.argv[1], "rb").read()
    show_all = "--all" in sys.argv
    words = struct.unpack("<%dI" % (len(data) // 4), data[:len(data) // 4 * 4])
    regs = {}
    writes = draws = 0
    nverts = []
    bad = []
    seen = {}
    last = None
    base = 0
    idx_cfg = 0
    i = 0
    while i + 1 < len(words):
        param, hdr = words[i], words[i + 1]
        reg, mask, extra, cons = hdr & 0xFFFF, (hdr >> 16) & 0xF, (hdr >> 20) & 0xFF, hdr >> 31
        vals = [param] + list(words[i + 2:i + 2 + extra])
        if i + 2 + extra > len(words):
            bad.append("word %d: command 0x%04X claims %d extra words past the end of the list" % (i, reg, extra))
        for k, v in enumerate(vals):
            if mask == 0:  # writes nothing (padding)
                break
            r = reg + k if cons else reg
            writes += 1
            regs[r] = v
            last = r
            if show_all:
                print("%6d %04X %-24s mask %X %08X" % (i, r, NAMES.get(r, ""), mask, v))
            if r in ADDR_SHIFT3:
                pa = (v & 0x1FFFFFFF) << 3 if r != 0x0200 else (v & 0x1FFFFFFE) << 3
                seen.setdefault(ADDR_SHIFT3[r], set()).add(pa)
                if r == 0x0200:
                    base = pa
                if pa and not gpu_ok(pa):
                    bad.append("word %d: %s at PA %08X (outside VRAM and FCRAM)" % (i, ADDR_SHIFT3[r], pa))
            if 0x0203 <= r < 0x0203 + 36 and (r - 0x0203) % 3 == 0:
                pa = (base + (v & 0x0FFFFFFF)) & 0xFFFFFFFF
                seen.setdefault("attribute buffer", set()).add(pa)
                if not gpu_ok(pa):
                    bad.append("word %d: attribute buffer %d at PA %08X (base %08X + %08X)" %
                               (i, (r - 0x0203) // 3, pa, base, v))
            if r == 0x0227:
                idx_cfg = v
            if r == 0x0228:
                nverts.append(v)
                if v == 0:
                    bad.append("word %d: NUMVERTICES 0" % i)
            if r in (0x022E, 0x022F) and v & 1:
                draws += 1
                if r == 0x022F:
                    pa = (base + (idx_cfg & 0x0FFFFFFF)) & 0xFFFFFFFF
                    if not gpu_ok(pa):
                        bad.append("word %d: index buffer at PA %08X" % (i, pa))
            if r in (0x023C, 0x023D):
                bad.append("word %d: command buffer jump (%s)" % (i, NAMES[r]))
        n = 2 + extra
        i += n + (n & 1)
    print("%s: %d bytes, %d register writes, %d draws, vertices per draw %s..%s, last register 0x%04X %s" %
          (sys.argv[1], len(data), writes, draws, min(nverts) if nverts else "-", max(nverts) if nverts else "-",
           last or 0, NAMES.get(last, "")))
    for k in sorted(seen):
        v = sorted(seen[k])
        print("  %-16s %d distinct: %s%s" % (k, len(v), " ".join("%08X" % a for a in v[:8]), " ..." if len(v) > 8 else ""))
    if last != 0x0010:
        bad.append("the list does not end with FINALIZE (no completion interrupt)")
    print("problems: %d" % len(bad))
    for b in bad[:50]:
        print("  " + b)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())

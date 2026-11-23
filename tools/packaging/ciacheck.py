"""Check that a CIA's program code is exactly its ELF: python -I tools/packaging/ciacheck.py file.cia file.elf

Reads the CIA's NCCH exheader (code-set addresses and sizes, the compressed-code flag, the New 3DS flags) and
ExeFS:/.code (BLZ-decompressed when the exheader says it is compressed, as the console's loader does), then
compares the text, rodata and data segments with the ELF's PT_LOAD segments byte for byte. Exit 0 when all three
are identical, 1 otherwise. tools/packaging/build_cia.sh runs it after makerom (a CIA gate, like tools/packaging/ciainfo.py).

Why: an RSF with EnableCompress true breaks the CIA. The BLZ footer of a
compressed .code holds the compressed length in 24 bits (at most 16 MiB); ours compressed to 25 MB, the length
wrapped, and the loader kept the first 16 MiB of compressed bytes as if they were plain code: every CIA died at
its first instructions (undefined instruction at 0x00100010). The .3dsx (never compressed) ran fine in Azahar,
so nothing before the console saw it. This check decompresses like the loader, so it would have caught it.
"""
import struct
import sys

sys.stdout.reconfigure(encoding="utf-8")


def align(x, a):
    return (x + a - 1) // a * a


def blz_decompress(buf):
    """Nintendo's bottom-up LZ ('BLZ') of ExeFS .code, decoded the way the loader does it (24-bit length)."""
    enc_and_hdr, extra = struct.unpack_from("<II", buf, len(buf) - 8)
    hdr_len = enc_and_hdr >> 24
    enc_len = enc_and_hdr & 0xFFFFFF
    out = bytearray(len(buf) + extra)
    out[: len(buf)] = buf
    src = len(buf) - hdr_len
    dst = len(out)
    stop = len(buf) - enc_len
    while src > stop:
        src -= 1
        flags = buf[src]
        for _ in range(8):
            if src <= stop:
                break
            if flags & 0x80:
                src -= 2
                pair = buf[src] | (buf[src + 1] << 8)
                disp = (pair & 0x0FFF) + 3
                for _ in range((pair >> 12) + 3):
                    dst -= 1
                    out[dst] = out[dst + disp]
            else:
                src -= 1
                dst -= 1
                out[dst] = buf[src]
            flags = (flags << 1) & 0xFF
    return bytes(out)


def elf_segments(e):
    phoff = struct.unpack_from("<I", e, 0x1C)[0]
    phentsize, phnum = struct.unpack_from("<HH", e, 0x2A)
    segs = []
    for i in range(phnum):
        p_type, p_off, p_va, _pa, p_fsz, _msz, _fl, _al = struct.unpack_from("<8I", e, phoff + i * phentsize)
        if p_type == 1:
            segs.append((p_va, e[p_off: p_off + p_fsz]))
    return segs


def main(cia_path, elf_path):
    c = open(cia_path, "rb").read()
    hsize, _typ, _ver, certsz, tiksz, tmdsz, _metasz, _contsz = struct.unpack_from("<IHHIIIIQ", c, 0)
    ncch = align(align(align(align(hsize, 64) + certsz, 64) + tiksz, 64) + tmdsz, 64)
    if c[ncch + 0x100: ncch + 0x104] != b"NCCH":
        print("ciacheck: no NCCH at 0x%X" % ncch)
        return 1
    exh = c[ncch + 0x200: ncch + 0x600]
    sci_flag = exh[0xD]
    t_addr, t_pages, t_size = struct.unpack_from("<III", exh, 0x10)
    r_addr, r_pages, r_size = struct.unpack_from("<III", exh, 0x20)
    d_addr, d_pages, d_size = struct.unpack_from("<III", exh, 0x30)
    flag1, flag2 = exh[0x200 + 0xC], exh[0x200 + 0xD]
    print("ciacheck: %s: code %s, text 0x%08X+0x%X rodata 0x%08X+0x%X data 0x%08X+0x%X; New 3DS mode %d, L2 %d, 804 MHz %d"
          % (exh[:8].split(b"\0")[0].decode(), "COMPRESSED" if sci_flag & 1 else "not compressed", t_addr, t_size,
             r_addr, r_size, d_addr, d_size, flag2 & 0xF, flag1 & 1, (flag1 >> 1) & 1))
    ex = ncch + struct.unpack_from("<I", c, ncch + 0x1A0)[0] * 0x200
    code = None
    for i in range(10):
        name, foff, fsz = struct.unpack_from("<8sII", c, ex + i * 16)
        if name.split(b"\0")[0] == b".code":
            code = c[ex + 0x200 + foff: ex + 0x200 + foff + fsz]
    if code is None:
        print("ciacheck: no ExeFS .code")
        return 1
    if sci_flag & 1:
        code = blz_decompress(code)
    segs = elf_segments(open(elf_path, "rb").read())
    where = {t_addr: 0, r_addr: t_pages * 0x1000, d_addr: (t_pages + r_pages) * 0x1000}
    bad = 0
    for va, data in segs:
        p = where.get(va)
        got = code[p: p + len(data)] if p is not None else b""
        if got == data:
            print("ciacheck:   segment 0x%08X (0x%X bytes): identical" % (va, len(data)))
            continue
        bad += 1
        first = next((i for i in range(min(len(got), len(data))) if got[i] != data[i]), min(len(got), len(data)))
        print("ciacheck:   segment 0x%08X (0x%X bytes): DIFFERENT%s, first difference at +0x%X"
              % (va, len(data), "" if p is not None else " (no exheader segment at this address)", first))
    if len(segs) != 3:
        print("ciacheck: the ELF has %d loadable segments, not 3 (text, rodata, data)" % len(segs))
        bad += 1
    print("ciacheck: %s" % ("OK: the CIA's code is the ELF" if not bad else "FAILED: the console would not run this ELF's code"))
    return 1 if bad else 0


if __name__ == "__main__":
    if len(sys.argv) != 3:
        print(__doc__)
        sys.exit(2)
    sys.exit(main(sys.argv[1], sys.argv[2]))

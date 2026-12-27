"""A small 32-bit ELF that says which build it is, as a finished program does (g_build_id and g_build_flags in .rodata, with
symbols), for the checks of the tools that read such a program: no program of the game is needed.
usage: python -I tests/forged_elf.py OUT ID FLAGS [FILE...]     the FILEs' bytes stand in .rodata too"""
import struct
import sys

BASE = 0x00200000


def elf(build_id, flags, more=b"", names=("g_build_id", "g_build_flags")):
    texts = [t.encode() + b"\0" for t in (build_id, flags)]
    rodata = b"\0" * 16 + b"".join(texts) + more
    strtab, syms, at = b"\0x_g_build_id\0", [b"\0" * 16], BASE + 16
    syms.append(struct.pack("<IIIBBH", 1, 4, 4, 0x11, 0, 2))        # a name that ends as ours does
    for name, t in zip(names, texts):
        syms.append(struct.pack("<IIIBBH", len(strtab), at, len(t), 0x11, 0, 2))
        strtab += name.encode() + b"\0"
        at += len(t)
    shstr = b"\0.text\0.rodata\0.symtab\0.strtab\0.shstrtab\0"
    bodies = [b"", b"\0" * 64, rodata, b"".join(syms), strtab, shstr]
    heads, out = [], bytearray(52)
    for i, (name, kind, addr, link, entry) in enumerate([("", 0, 0, 0, 0), (".text", 1, 0x00100000, 0, 0), (".rodata", 1, BASE, 0, 0),
                                                        (".symtab", 2, 0, 4, 16), (".strtab", 3, 0, 0, 0), (".shstrtab", 3, 0, 0, 0)]):
        heads.append(struct.pack("<10I", shstr.index(name.encode() + b"\0") if name else 0, kind, 2 if addr else 0, addr,
                                 len(out), len(bodies[i]), link, 1 if kind == 2 else 0, 4, entry))
        out += bodies[i] + b"\0" * (-len(bodies[i]) % 4)
    struct.pack_into("<4sBBB9xHHIIIIIHHHHHH", out, 0, b"\x7fELF", 1, 1, 1, 2, 40, 1, 0x00100000, 0, len(out), 0, 52, 32, 0, 40, len(heads), 5)
    return bytes(out) + b"".join(heads)


if __name__ == "__main__":
    data = b"\0".join(open(p, "rb").read() for p in sys.argv[4:])
    with open(sys.argv[1], "wb") as f:
        f.write(elf(sys.argv[2], sys.argv[3], data))

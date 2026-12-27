"""Which build a finished program is: python -I tools/packaging/elfid.py PROGRAM.elf

Prints its build id and its build flags, a line each: the texts that the program writes into every log
(source/platform/3ds/hwlog.c, g_build_id and g_build_flags), read from the ELF by its symbol table. The file's name, build_id.h
and cflags.txt say what was to be built last: after a build that stopped before the link they name another program than the
one that lies there. build_cia.sh compares them before it packages; tools/reports/hwlog.py takes names for a crash's
addresses only from the program that crashed. Exit 1: not an ELF of ours, or one without its symbols."""
import struct
import sys

NAMES = (b"g_build_id", b"g_build_flags")


def build_of(path):
    """(build id, flags) of a 32-bit little-endian ELF; None when it does not say them"""
    try:
        with open(path, "rb") as f:
            def at(pos, size):
                f.seek(pos)
                return f.read(size)
            head = at(0, 52)
            if head[:6] != b"\x7fELF\x01\x01":
                return None
            shoff, = struct.unpack_from("<I", head, 32)
            size, count = struct.unpack_from("<HH", head, 46)
            table = at(shoff, size * count)
            secs = [struct.unpack_from("<10I", table, i * size) for i in range(count)]     # name type flags addr offset size link
            said = {}
            for s in secs:
                if s[1] != 2:   # SHT_SYMTAB
                    continue
                names = at(secs[s[6]][4], secs[s[6]][5])
                for name, value, _size, _info, _other, sec in struct.iter_unpack("<IIIBBH", at(s[4], s[5] // 16 * 16)):
                    text = names[name:name + 16].split(b"\0")[0]
                    if text in NAMES and 0 < sec < count:
                        said[text] = at(secs[sec][4] + value - secs[sec][3], 4096).split(b"\0")[0].decode("utf-8", "replace")
            return tuple(said[n] for n in NAMES) if len(said) == 2 else None
    except (OSError, struct.error, IndexError):
        return None


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    b = build_of(sys.argv[1])
    if not b:
        sys.exit("elfid: %s does not say which build it is" % sys.argv[1])
    sys.stdout.reconfigure(encoding="utf-8", newline="\n")
    print("\n".join(b))

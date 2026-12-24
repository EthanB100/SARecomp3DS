"""Who can write video memory in a finished program: python -I tools/packaging/vramcheck.py PROGRAM.elf [--list]

The top screen's two pictures lie in video memory (source/platform/3ds/fbvram.c, "THE RULE"), which an installed game may
read but not write: one write by the processor ends the program on a console, and no run on the PC shows it.
tests/fbvram_check.py reads our sources for such a write. This reads the linked program, the libraries and the generated
code too, by the relocations that stay in it for the .3dsx:

  - who calls, or keeps the address of, each function that makes the screens' buffers, hands out one of them or takes a
    piece of video memory (DOORS); the compiler copies small functions into their callers, so those stand there as well;
  - that the four functions fbvram.c wraps are reached through its wraps alone, also from inside the libraries;
  - which instructions and data words hold an address in video memory as a number (NUMBERS).

Every name must be known here. A new one fails and has to be read: whoever adds it has seen that the chip writes there,
or that the processor only reads or compares. --list prints all that is found. Then faults are planted into a copy of
the program in memory, and each must be found. Exit code 0: all known. tools/packaging/build_cia.sh runs it.
"""
import array
import bisect
import collections
import re
import struct
import sys

LO, HI = 0x1F000000, 0x1F600000  # video memory as the processor sees it

# our functions that ask for a top buffer, and those the compiler may copy them into (tests/fbvram_check.py knows each
# statement): they compare the address, remember it for a screenshot, or leave the buffer to the chip
TOP = {"top_fb_black", "top800_mode_on", "top_target_create", "pvr_c3d_init", "top_fb_lost", "gpu_frame_begin",
       "gpu_frame_begin_body", "top_back_pic", "top_pic_mode", "top_shown", "present_draw", "early_show",
       "present_bottom_only", "pvr_c3d_present_inner", "pvr_c3d_present", "pvr_c3d_stereo_off"}
GFX = {"gfxInit", "gfxExit", "gfxGetFramebuffer", "gfxSetScreenFormat", "gfxPresentFramebuffer", "gfxFlushBuffers"}
DOORS = {
    "gfxGetFramebuffer": TOP | {"bottom_fb_clear", "bottom_c3d_release_screen",  # the bottom screen's
                                "bottom_ui_capture",                             # and its screenshot: it reads
                                "C3D_FrameBufTransfer",                          # where the chip copies a picture to
                                "consoleInit"},                                  # the bottom screen's, console_open
    "gfxTopFramebuffers": GFX, "gfxBottomFramebuffers": GFX,  # libctru's own lists: it writes none of the buffers
    "gfxTopLeftFramebuffers": GFX, "gfxTopRightFramebuffers": GFX,
    "GSPGPU_ImportDisplayCaptureInfo": {"aptScreenTransfer"},  # libctru's copy for applets: it reads the pictures
    "consoleInit": {"console_open"},
    "gfxInit": {"gfxInitDefault"},
    "gfxInitDefault": {"fbvram_gfx_init"},
    "vramAlloc": {"pvr_c3d_init",                               # the recovery's 128 bytes: the chip fills them
                  "C3D_RenderTargetCreate", "C3D_TexInitWithParams", "gfxInit"},
    "vramAllocAt": {"__wrap_linearAlloc", "C3D_RenderTargetCreate"},
    "vramMemAlign": set(), "vramMemAlignAt": {"vramAlloc", "vramAllocAt", "vramMemAlign"}, "vramRealloc": set(),
    # fbvram.c's four: nobody goes round the wraps
    "linearAlloc": {"__wrap_linearAlloc"}, "linearFree": {"__wrap_linearFree"},
    "GSPGPU_FlushDataCache": {"__wrap_GSPGPU_FlushDataCache"}, "gspPresentBuffer": {"__wrap_gspPresentBuffer"},
}
MUST = ("gfxGetFramebuffer", "vramAllocAt", "linearAlloc", "linearFree", "GSPGPU_FlushDataCache", "gspPresentBuffer")
NUMBERS = {"vramMemAlignAt", "vramMemAlign", "vramFree", "vramRealloc",  # the library's allocator: its banks' bounds
           "C3D_RenderTargetCreate"}                                     # compares: which bank a buffer lies in
MASKS = {0x1F00001F, 0x1F1F1F1F}  # no addresses: a mask of a Dreamcast address (sprites), a byte pattern of citro3d's

CALLS, WORDS = (1, 28, 29), (2, 38)  # R_ARM_PC24, CALL, JUMP24; ABS32, TARGET1


class Program:
    def __init__(self, data):
        self.d = d = bytearray(data)
        if d[:6] != b"\x7fELF\x01\x01":
            raise SystemExit("vramcheck: not a 32-bit ELF file")
        shoff, = struct.unpack_from("<I", d, 32)
        size, count, names = struct.unpack_from("<HHH", d, 46)
        sec = [struct.unpack_from("<10I", d, shoff + i * size) for i in range(count)]

        def text(o):
            return bytes(d[o:d.index(b"\0", o)]).decode("latin1")
        self.sec = [dict(name=text(sec[names][4] + s[0]), type=s[1], live=s[2] & 2, addr=s[3], off=s[4], size=s[5], info=s[7])
                    for s in sec]
        table = next((s for s in sec if s[1] == 2), None)
        if not table:
            raise SystemExit("vramcheck: no symbols in the program")
        strings = sec[table[6]][4]
        self.funcs, self.objs, self.marks, self.at = [], [], [], {}
        for name, value, length, info, _other, home in struct.iter_unpack("<IIIBBH", d[table[4]:table[4] + table[5]]):
            kind = info & 15
            if kind == 0 and d[strings + name] == 36:  # $a, $d: where instructions and where data begin
                self.marks.append((value, d[strings + name + 1] == 97))
            elif kind in (1, 2) and home:
                n = re.sub(r"\.(part|isra|cold|constprop|lto_priv)\b.*$", "", text(strings + name))
                (self.funcs if kind == 2 else self.objs).append((value & ~1, length, n))
                if n in DOORS and n not in self.at:
                    self.at[n] = (value & ~1, length if kind == 1 else 4)
        for v in (self.funcs, self.objs, self.marks):
            v.sort()
        self.keys = {id(v): [x[0] for x in v] for v in (self.funcs, self.objs, self.marks)}

    def who(self, a):
        """The function or the object an address lies in."""
        for table in (self.funcs, self.objs):
            k = bisect.bisect_right(self.keys[id(table)], a) - 1
            if k >= 0 and a < table[k][0] + max(table[k][1], 4):
                return table[k][2]
        s = next((s for s in self.sec if s["live"] and s["addr"] <= a < s["addr"] + s["size"]), None)
        return "%08X in %s" % (a, s["name"] if s else "no section")

    def is_code(self, a):
        k = bisect.bisect_right(self.keys[id(self.marks)], a) - 1
        return k >= 0 and self.marks[k][1]

    def found(self):
        """{(door, how): {who: times}} and {(who, what): times}: every use of a door, every number in video memory"""
        uses, numbers = collections.defaultdict(collections.Counter), collections.Counter()
        door = {}
        for n, (a, length) in self.at.items():
            for i in range(0, max(length, 4), 4):
                door[a + i] = n
        kinds = collections.Counter()
        for r in self.sec:
            if r["type"] != 9 or not self.sec[r["info"]]["live"]:
                continue
            home = self.sec[r["info"]]
            base, rel = home["addr"], array.array("I", bytes(self.d[r["off"]:r["off"] + r["size"]]))
            words = array.array("I", bytes(self.d[home["off"]:home["off"] + (home["size"] & ~3)]))
            for a, info in zip(rel[0::2], rel[1::2]):
                kind = info & 255
                if kind in CALLS:
                    w = words[(a - base) >> 2]
                    t = (a + 8 + (((w & 0xFFFFFF) ^ 0x800000) - 0x800000) * 4) & 0xFFFFFFFF
                    if t in door:
                        uses[door[t], "called by"][self.who(a)] += 1
                elif kind in WORDS:
                    if not a & 3 and words[(a - base) >> 2] in door:
                        uses[door[words[(a - base) >> 2]], "address in"][self.who(a)] += 1
                    elif a & 3:
                        kinds["a word that is not aligned"] += 1
                else:
                    kinds[kind] += 1
        self.kinds = kinds
        if kinds[10]:  # R_ARM_THM_CALL: Thumb code, whose calls this does not follow
            raise SystemExit("vramcheck: %d calls in Thumb code, which this check cannot read" % kinds[10])
        # numbers: only what the instructions themselves hold. The tables in .rodata and .data are full of words that look
        # like it (checksums, colours); an address written into one by hand is in the sources, for tests/fbvram_check.py
        s = next(s for s in self.sec if s["name"] == ".text")
        view = memoryview(self.d)[s["off"]:s["off"] + s["size"]]
        for m in re.finditer(rb"(?=[\x00-\x5f]\x1f)", view):  # a word beside the instructions, 1F000000..1F5FFFFF
            a = s["addr"] + m.start() - 2
            if not a & 3 and not self.is_code(a):
                v, = struct.unpack_from("<I", view, m.start() - 2)
                if v not in MASKS:
                    numbers[self.who(a), "the word %08X" % v] += 1
        # mov, orr, eor, add, adc with #1F000000 or #1F400000; sub, sbc, rsb with #E1000000, the same of the other sign
        for m in re.finditer(rb"(?=(?:[\x1f\xe1][\x04\x14\x24\x34\x44\x54\x64\x74\x84\x94\xa4\xb4\xc4\xd4\xe4\xf4]"
                             rb"|\x7d[\x05\x15\x25\x35\x45\x55\x65\x75\x85\x95\xa5\xb5\xc5\xd5\xe5\xf5]).[\x02\x03\x12\x13"
                             rb"\x22\x23\x32\x33\x42\x43\x52\x53\x62\x63\x72\x73\x82\x83\x92\x93\xa2\xa3\xb2\xb3\xc2\xc3"
                             rb"\xd2\xd3\xe2\xe3])", view, re.S):
            a = s["addr"] + m.start()
            if a & 3 or not self.is_code(a):
                continue
            w, = struct.unpack_from("<I", view, m.start())
            op, imm = w >> 21 & 15, w & 0xFFF
            if imm in (0x41F, 0x57D) and op in (1, 4, 5, 12, 13) or imm == 0x4E1 and op in (2, 3, 6, 7):
                numbers[self.who(a), "an instruction with #%s" % {0x41F: "1F000000", 0x57D: "1F400000",
                                                                 0x4E1: "E1000000"}[imm]] += 1
        return uses, numbers


def wrong(p, uses, numbers):
    bad = ["%s is not in the program" % n for n in MUST if n not in p.at]
    for (door, how), who in sorted(uses.items()):
        for w, n in sorted(who.items()):
            if w not in DOORS[door]:
                bad.append("%s: %s %s (%d), which this check does not know" % (door, how, w, n))
    for (w, what), n in sorted(numbers.items()):
        if w not in NUMBERS:
            bad.append("%s holds a number in video memory: %s (%d), which this check does not know" % (w, what, n))
    return bad


def planted(data, p):
    """(what, a copy of the program) with one fault each."""
    text = next(s for s in p.sec if s["name"] == ".text")
    rel = next(r for r in p.sec if r["type"] == 9 and p.sec[r["info"]] is text)
    call = word = None
    for a, info in struct.iter_unpack("<II", p.d[rel["off"]:rel["off"] + rel["size"]]):  # the first call and word of ours
        if info & 255 == 28 and not call and p.who(a) not in DOORS["gfxGetFramebuffer"]:
            call = a
        elif info & 255 == 2 and not word and p.who(a) not in DOORS["vramAllocAt"]:
            word = a
        if call and word:
            break
    code = next(a for a, is_code in p.marks if is_code and p.who(a) not in NUMBERS)

    def put(a, w):
        g = bytearray(data)
        struct.pack_into("<I", g, text["off"] + a - text["addr"], w & 0xFFFFFFFF)
        return g
    yield "a call of gfxGetFramebuffer", put(call, 0xEB000000 | ((p.at["gfxGetFramebuffer"][0] - call - 8) >> 2) & 0xFFFFFF)
    yield "the address of vramAllocAt in a word", put(word, p.at["vramAllocAt"][0])
    yield "an address by its number", put(word, 0x1F012340)
    yield "an address made by an instruction", put(code, 0xE3A0341F)  # mov r3, #0x1F000000


def main():
    args = [a for a in sys.argv[1:] if a != "--list"]
    if len(args) != 1:
        print(__doc__)
        return 2
    with open(args[0], "rb") as f:
        data = f.read()
    p = Program(data)
    uses, numbers = p.found()
    if "--list" in sys.argv:
        for (door, how), who in sorted(uses.items()):
            print("  %-31s %-10s %s" % (door, how, ", ".join("%s%s" % (w, " x%d" % n if n > 1 else "")
                                                             for w, n in sorted(who.items()))))
        for (w, what), n in sorted(numbers.items()):
            print("  %-35s %s%s" % (w, what, " x%d" % n if n > 1 else ""))
        print("  relocations of other kinds: %s" % dict(p.kinds))
    bad = wrong(p, uses, numbers)
    for b in bad[:20]:
        print("vramcheck:   " + b)
    if bad:
        if len(bad) > 20:
            print("vramcheck:   ... and %d more" % (len(bad) - 20))
        print("vramcheck: FAILED: read these places (source/platform/3ds/fbvram.c, \"THE RULE\"): does the processor write there?")
        return 1
    missed = [what for what, g in planted(data, p) if not (lambda q: wrong(q, *q.found()))(Program(g))]
    if missed:
        print("vramcheck: FAILED: planted faults not found: " + "; ".join(missed))
        return 1
    print("vramcheck: OK: %d uses of %d functions that lead to video memory and %d numbers in it, all known; the 4 planted "
          "faults found" % (sum(sum(w.values()) for w in uses.values()), len(p.at), sum(numbers.values())))
    return 0


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""Read native-port census folders (docs/design/native-sets.md) and report.

A census folder is the output of a run with SA_CENSUS=<dir> (tools/research/census_run.sh): tab-separated tables with
counts per scene category (movie, cutscene, gameplay, menu, loading, saving), the PC of the guest instruction
and the address it touched. This tool merges the folders of several recordings and answers:

  a) hardware register reads and writes by guest PC and device
  b) poll loops (the idle detector's exact ones, hardware polls, status-call polls, store-free spins)
  c) readers and writers of the draw scratch regions (what native graphics would have to keep)
  d) timer, clock and sound-status reads
  e) odd control flow: computed jumps and calls, irregular returns, stack switches, overwritten, stored-to and
     data-read code

usage: census_report.py [--out DIR] [--funcs funcs.tsv] NAME=DIR [NAME=DIR ...]
  --out DIR     write the full listings there (TSV, game-derived: keep them out of git)
  --funcs FILE  the function map of tools/research/census_funcs.py: adds the containing function to each PC

The headline tables go to stdout as markdown. Nothing is read from the game: only the census folders.
"""
import argparse
import bisect
import collections
import os
import sys

CATS = ["movie", "cutscene", "gameplay", "menu", "loading", "saving"]
NC = len(CATS)


# ---------------------------------------------------------------- reading
def read_tsv(path):
    """Rows of a census table as lists of strings (the header line, starting with '#', is returned apart)."""
    rows, header = [], None
    if not os.path.exists(path):
        return rows, header
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            line = line.rstrip("\n")
            if line.startswith("#"):
                if header is None:
                    header = line[1:].strip().split("\t")
                continue
            if line:
                rows.append(line.split("\t"))
    return rows, header


def ints(row, a, n=NC):
    return [int(x) for x in row[a:a + n]]


def addv(a, b):
    return [x + y for x, y in zip(a, b)]


def hx(s):
    return int(s, 16)


# ---------------------------------------------------------------- address knowledge (docs/ARCHITECTURE.md "Game addresses")
# Module ranges of PAL v1.003 (main RAM, 0x8C mirror), for grouping PCs. From the project's notes, not from the census.
MODULES = [
    (0x8C000000, 0x8C010000, "vectors, BIOS stubs, system area"),
    (0x8C010000, 0x8C036B00, "game (1ST_READ)"),
    (0x8C036B00, 0x8C039000, "Ninja model draw module"),
    (0x8C039000, 0x8C10C99C, "game (1ST_READ)"),
    (0x8C10C99C, 0x8C110000, "SHC runtime and libm"),
    (0x8C110000, 0x8C120000, "game (1ST_READ)"),
    (0x8C120000, 0x8C5F0000, "data region"),
    (0x8C5F0000, 0x8C638E00, "Ninja / Kamui library"),
    (0x8C638E00, 0x8C63AA00, "Ninja matrix library"),
    (0x8C63AA00, 0x8C641000, "Ninja 2D / sprite"),
    (0x8C641000, 0x8C658000, "Kamui, CRI ADX, Maple, backup"),
    (0x8C658000, 0x8C66B400, "ADX decoder and other libraries"),
    (0x8CEB0000, 0x8CEE0000, "MOVIE.BIN (Sofdec)"),
    (0x0C900000, 0x0CF00000, "overlay slots"),
    (0x8C900000, 0x8CF00000, "overlay slots (8C mirror)"),
]
# modules that own the draw scratch: a read from anywhere else is game code reading draw state
DRAW_OWNERS = {"Ninja model draw module", "Ninja matrix library", "Ninja / Kamui library", "Ninja 2D / sprite",
               "Kamui, CRI ADX, Maple, backup", "ADX decoder and other libraries"}


def module_of(pc):
    pc &= 0xFFFFFFFF
    for lo, hi, name in MODULES:
        if lo <= pc < hi:
            return name
    return "other"


class FuncMap:
    def __init__(self, path):
        self.starts, self.ends, self.entries = [], [], []
        rows, _ = read_tsv(path)
        # only the programs whose addresses no other image shares (1ST_READ, its vectors and MOVIE.BIN): overlay images
        # share their slots, so a PC there does not say which image's function it is
        ents = sorted((hx(r[0]) & 0x1FFFFFFF, int(r[5]), r[0]) for r in rows
                      if len(r) > 5 and r[2].split(" ")[0] in ("1ST_READ", "MOVIE.BIN", "vectors"))
        for a, size, s in ents:
            self.starts.append(a)
            self.ends.append(a + max(size, 2))
            self.entries.append(s)

    def of(self, pc):
        if not self.starts:
            return ""
        pa = pc & 0x1FFFFFFF
        i = bisect.bisect_right(self.starts, pa) - 1
        if i >= 0 and pa < self.ends[i]:
            return self.entries[i]
        return ""


# ---------------------------------------------------------------- hardware register names
SB = {0x6800: "SB_C2DSTAT", 0x6804: "SB_C2DLEN", 0x6808: "SB_C2DST", 0x6810: "SB_SDSTAW", 0x6814: "SB_SDBAAW",
      0x6818: "SB_SDWLT", 0x681C: "SB_SDLAS", 0x6820: "SB_SDST", 0x6840: "SB_DBREQM", 0x6844: "SB_BAVLWC",
      0x6848: "SB_C2DPRYC", 0x684C: "SB_C2DMAXL", 0x6880: "SB_TFREM", 0x6884: "SB_LMMODE0", 0x6888: "SB_LMMODE1",
      0x688C: "SB_FFST", 0x6890: "SB_SFRES", 0x689C: "SB_SBREV", 0x68A0: "SB_RBSPLT",
      0x6900: "SB_ISTNRM", 0x6904: "SB_ISTEXT", 0x6908: "SB_ISTERR", 0x6910: "SB_IML2NRM", 0x6914: "SB_IML2EXT",
      0x6918: "SB_IML2ERR", 0x6920: "SB_IML4NRM", 0x6924: "SB_IML4EXT", 0x6928: "SB_IML4ERR", 0x6930: "SB_IML6NRM",
      0x6934: "SB_IML6EXT", 0x6938: "SB_IML6ERR", 0x6940: "SB_PDTNRM", 0x6944: "SB_PDTEXT", 0x6950: "SB_G2DTNRM",
      0x6954: "SB_G2DTEXT",
      0x6C04: "SB_MDSTAR", 0x6C10: "SB_MDTSEL", 0x6C14: "SB_MDEN", 0x6C18: "SB_MDST", 0x6C80: "SB_MSYS",
      0x6C84: "SB_MST", 0x6C88: "SB_MSHTCL", 0x6C8C: "SB_MDAPRO", 0x6CE8: "SB_MMSEL", 0x6CF4: "SB_MTXDAD",
      0x6CF8: "SB_MRXDAD", 0x6CFC: "SB_MRXDBD",
      0x7018: "GD_ALTSTATUS", 0x7080: "GD_DATA", 0x7084: "GD_ERROR/FEATURES", 0x7088: "GD_INTREASON/SECTCNT",
      0x708C: "GD_SECTNUM", 0x7090: "GD_BYTECOUNT_LO", 0x7094: "GD_BYTECOUNT_HI", 0x7098: "GD_DRVSEL",
      0x709C: "GD_STATUS/COMMAND",
      0x7404: "SB_GDSTAR", 0x7408: "SB_GDLEN", 0x740C: "SB_GDDIR", 0x7410: "SB_GDLMT", 0x7414: "SB_GDEN",
      0x7418: "SB_GDST", 0x7800: "SB_ADSTAG", 0x7804: "SB_ADSTAR", 0x7808: "SB_ADLEN", 0x780C: "SB_ADDIR",
      0x7810: "SB_ADTSEL", 0x7814: "SB_ADEN", 0x7818: "SB_ADST", 0x781C: "SB_ADSUSP",
      0x7C00: "SB_PDSTAP", 0x7C04: "SB_PDSTAR", 0x7C08: "SB_PDLEN", 0x7C0C: "SB_PDDIR", 0x7C10: "SB_PDTSEL",
      0x7C14: "SB_PDEN", 0x7C18: "SB_PDST", 0x7C1C: "SB_PDSUSP"}
PVR = {0x8000: "PVR_ID", 0x8004: "PVR_REVISION", 0x8008: "PVR_SOFTRESET", 0x8014: "STARTRENDER", 0x8018: "TEST_SELECT",
       0x8020: "PARAM_BASE", 0x802C: "REGION_BASE", 0x8030: "SPAN_SORT_CFG", 0x8040: "VO_BORDER_COL", 0x8044: "FB_R_CTRL",
       0x8048: "FB_W_CTRL", 0x804C: "FB_W_LINESTRIDE", 0x8050: "FB_R_SOF1", 0x8054: "FB_R_SOF2", 0x805C: "FB_R_SIZE",
       0x8060: "FB_W_SOF1", 0x8064: "FB_W_SOF2", 0x8068: "FB_X_CLIP", 0x806C: "FB_Y_CLIP", 0x8074: "FPU_SHAD_SCALE",
       0x8078: "FPU_CULL_VAL", 0x807C: "FPU_PARAM_CFG", 0x8080: "HALF_OFFSET", 0x8084: "FPU_PERP_VAL",
       0x8088: "ISP_BACKGND_D", 0x808C: "ISP_BACKGND_T", 0x8098: "ISP_FEED_CFG", 0x80A0: "SDRAM_REFRESH",
       0x80A4: "SDRAM_ARB_CFG", 0x80A8: "SDRAM_CFG", 0x80B0: "FOG_COL_RAM", 0x80B4: "FOG_COL_VERT",
       0x80B8: "FOG_DENSITY", 0x80BC: "FOG_CLAMP_MAX", 0x80C0: "FOG_CLAMP_MIN", 0x80C4: "SPG_TRIGGER_POS",
       0x80C8: "SPG_HBLANK_INT", 0x80CC: "SPG_VBLANK_INT", 0x80D0: "SPG_CONTROL", 0x80D4: "SPG_HBLANK",
       0x80D8: "SPG_LOAD", 0x80DC: "SPG_VBLANK", 0x80E0: "SPG_WIDTH", 0x80E4: "TEXT_CONTROL", 0x80E8: "VO_CONTROL",
       0x80EC: "VO_STARTX", 0x80F0: "VO_STARTY", 0x80F4: "SCALER_CTL", 0x8108: "PAL_RAM_CTRL", 0x810C: "SPG_STATUS",
       0x8110: "FB_BURSTCTRL", 0x8114: "FB_C_SOF", 0x8118: "Y_COEFF", 0x811C: "PT_ALPHA_REF",
       0x8124: "TA_OL_BASE", 0x8128: "TA_ISP_BASE", 0x812C: "TA_OL_LIMIT", 0x8130: "TA_ISP_LIMIT",
       0x8134: "TA_NEXT_OPB", 0x8138: "TA_ISP_CURRENT", 0x813C: "TA_GLOB_TILE_CLIP", 0x8140: "TA_ALLOC_CTRL",
       0x8144: "TA_LIST_INIT", 0x8148: "TA_YUV_TEX_BASE", 0x814C: "TA_YUV_TEX_CTRL", 0x8150: "TA_YUV_TEX_CNT",
       0x8160: "TA_LIST_CONT", 0x8164: "TA_NEXT_OPB_INIT"}
SH4 = {0xFF000000: "PTEH", 0xFF000004: "PTEL", 0xFF000008: "TTB", 0xFF00000C: "TEA", 0xFF000010: "MMUCR",
       0xFF000014: "BASRA", 0xFF000018: "BASRB", 0xFF00001C: "CCR", 0xFF000020: "TRA", 0xFF000024: "EXPEVT",
       0xFF000028: "INTEVT", 0xFF000030: "PVR(cpu)", 0xFF000034: "PTEA", 0xFF000038: "QACR0", 0xFF00003C: "QACR1",
       0xFF000044: "PRR", 0xFF800000: "BCR1", 0xFF800004: "BCR2", 0xFF800008: "WCR1", 0xFF80000C: "WCR2",
       0xFF800010: "WCR3", 0xFF800014: "MCR", 0xFF800018: "PCR", 0xFF80001C: "RTCSR", 0xFF800020: "RTCNT",
       0xFF800024: "RTCOR", 0xFF800028: "RFCR", 0xFF80002C: "PCTRA", 0xFF800030: "PDTRA", 0xFF800038: "PCTRB",
       0xFF80003C: "PDTRB", 0xFF800040: "GPIOIC",
       0xFFA00000: "SAR0", 0xFFA00004: "DAR0", 0xFFA00008: "DMATCR0", 0xFFA0000C: "CHCR0", 0xFFA00010: "SAR1",
       0xFFA00014: "DAR1", 0xFFA00018: "DMATCR1", 0xFFA0001C: "CHCR1", 0xFFA00020: "SAR2", 0xFFA00024: "DAR2",
       0xFFA00028: "DMATCR2", 0xFFA0002C: "CHCR2", 0xFFA00030: "SAR3", 0xFFA00034: "DAR3", 0xFFA00038: "DMATCR3",
       0xFFA0003C: "CHCR3", 0xFFA00040: "DMAOR",
       0xFFC00000: "FRQCR", 0xFFC00004: "STBCR", 0xFFC00008: "WTCNT", 0xFFC0000C: "WTCSR", 0xFFC00010: "STBCR2",
       0xFFD00000: "ICR", 0xFFD00004: "IPRA", 0xFFD00008: "IPRB", 0xFFD0000C: "IPRC",
       0xFFD80000: "TOCR", 0xFFD80004: "TSTR", 0xFFD80008: "TCOR0", 0xFFD8000C: "TCNT0", 0xFFD80010: "TCR0",
       0xFFD80014: "TCOR1", 0xFFD80018: "TCNT1", 0xFFD8001C: "TCR1", 0xFFD80020: "TCOR2", 0xFFD80024: "TCNT2",
       0xFFD80028: "TCR2", 0xFFD8002C: "TCPR2",
       0xFFE80000: "SCSMR2", 0xFFE80004: "SCBRR2", 0xFFE80008: "SCSCR2", 0xFFE8000C: "SCFTDR2", 0xFFE80010: "SCFSR2",
       0xFFE80014: "SCFRDR2", 0xFFE80018: "SCFCR2", 0xFFE8001C: "SCFDR2", 0xFFE80020: "SCSPTR2", 0xFFE80024: "SCLSR2"}
AICA_COMMON = {0x2800: "MVOL/DAC", 0x2804: "RBL/RBP", 0x2808: "MIDI in", 0x280C: "MIDI out", 0x2810: "MSLC/CA",
               0x2814: "Ring buffer", 0x2880: "TIMER mode", 0x2890: "TIMA", 0x2894: "TIMB", 0x2898: "TIMC",
               0x289C: "SCIEB", 0x28A0: "SCIPD", 0x28A4: "SCIRE", 0x28A8: "SCILV0", 0x28AC: "SCILV1",
               0x28B0: "SCILV2", 0x28B4: "MCIEB", 0x28B8: "MCIPD", 0x28BC: "MCIRE", 0x2C00: "ARM7 reset",
               0x2D00: "INTREQ (SH4)", 0x2D04: "INTCLEAR"}


def reg_name(dev, addr):
    """A readable register name for (device, key address), '' when unknown."""
    if dev in ("SYSBUS", "MAPLE", "GDROM_ATA", "GD_DMA", "G2_DMA", "PVR_DMA"):
        return SB.get(addr & 0xFFFF, "")
    if dev in ("PVR",):
        return PVR.get(addr & 0xFFFF, "TA/PVR +%04X" % (addr & 0xFFFF))
    if dev == "PVR_FOG":
        return "FOG_TABLE"
    if dev == "PVR_PALETTE":
        return "PALETTE_RAM"
    if dev.startswith("SH4_") or dev == "SH4_OTHER":
        return SH4.get(addr, "")
    if dev == "AICA":
        o = addr - 0x00700000
        if o < 0x2800:
            return "ch%d +%02X" % (o // 0x80, o % 0x80)
        return AICA_COMMON.get(o, "AICA +%04X" % o)
    if dev == "AICA_RTC":
        return {0x00710000: "RTC_H", 0x00710004: "RTC_L", 0x00710008: "RTC_WEN"}.get(addr, "")
    if dev == "ARAM":
        return ""
    return ""


# the device/register groups the report uses
def dev_group(dev):
    if dev.startswith("SH4_"):
        return "SH-4 on-chip"
    if dev in ("SQ", "TA_FIFO", "TA_YUV", "TA_TEX64", "TA_TEX32", "VRAM64", "VRAM32", "PVR", "PVR_FOG", "PVR_PALETTE"):
        return "PVR / TA / VRAM"
    if dev in ("AICA", "AICA_RTC", "ARAM"):
        return "AICA / sound RAM / RTC"
    if dev in ("GDROM_ATA", "GD_DMA"):
        return "GD-ROM"
    if dev == "MAPLE":
        return "Maple"
    if dev in ("SYSBUS", "G2_DMA", "PVR_DMA", "HOLLY_OTHER"):
        return "Holly system bus / DMA"
    if dev == "RAM":
        return "pref to main RAM"
    return "other (%s)" % dev


def classify_addr(a):
    """Device of an address, as census.c: used for the loads captured in idle loops."""
    if (a >> 24) & 0x1C == 0x0C and (a >> 24) < 0xE0:
        return "RAM"
    if a >= 0xE0000000:
        if a < 0xE4000000:
            return "SQ"
        if a >= 0xFF000000:
            return "SH4_on-chip"
        if 0xF0000000 <= a < 0xF8000000:
            return "CACHE_ARRAY"
        return "SH4_other"
    p = a & 0x1FFFFFFF
    if p >= 0x1C000000:
        return "SH4_on-chip"
    if p < 0x00220000:
        return "BIOS/FLASH"
    if 0x005F0000 <= p < 0x00600000:
        if 0x005F7000 <= p < 0x005F7100:
            return "GDROM_ATA"
        if 0x005F6C00 <= p < 0x005F6D00:
            return "MAPLE"
        if 0x005F8000 <= p < 0x005FA000:
            return "PVR"
        return "SYSBUS"
    if 0x00700000 <= p < 0x00800000:
        return "AICA_RTC" if 0x00710000 <= p < 0x00710010 else "AICA"
    if 0x00800000 <= p < 0x01000000:
        return "ARAM"
    if 0x04000000 <= p < 0x08000000:
        return "VRAM"
    if 0x10000000 <= p < 0x14000000:
        return "TA"
    return "unmapped"


# ---------------------------------------------------------------- load one census folder
class Run:
    def __init__(self, name, path):
        self.name, self.path = name, path
        self.cat_fields = [0] * NC
        self.cat_insns = [0] * NC
        self.fields = 0
        rows, _ = read_tsv(os.path.join(path, "meta.txt"))
        for r in rows:
            # meta.txt has no '#' header lines except the first; its rows are key<TAB>value...
            pass
        p = os.path.join(path, "meta.txt")
        if os.path.exists(p):
            for line in open(p, encoding="utf-8"):
                w = line.rstrip("\n").split("\t")
                if w[0] == "fields":
                    self.fields = int(w[1])
                elif w[0] == "category" and len(w) >= 6:
                    i = CATS.index(w[1])
                    self.cat_fields[i] = int(w[3])
                    self.cat_insns[i] = int(w[5])
        self.t = {}

    def table(self, name):
        if name not in self.t:
            self.t[name] = read_tsv(os.path.join(self.path, name + ".tsv"))[0]
        return self.t[name]


class Agg:
    """Rows merged across runs: key -> counts[NC], extra fields, runs seen."""
    def __init__(self):
        self.d = {}

    def add(self, key, counts, run, **extra):
        e = self.d.get(key)
        if e is None:
            e = self.d[key] = {"n": [0] * NC, "runs": set(), "x": {}}
        e["n"] = addv(e["n"], counts)
        e["runs"].add(run)
        for k, v in extra.items():
            if k.startswith("max_"):
                e["x"][k] = max(e["x"].get(k, 0), v)
            elif k.startswith("min_"):
                e["x"][k] = min(e["x"].get(k, v), v)
            else:
                e["x"].setdefault(k, v)


def total(c):
    return sum(c)


def fmt(n):
    if n >= 10**9:
        return "%.2f G" % (n / 1e9)
    if n >= 10**6:
        return "%.2f M" % (n / 1e6)
    if n >= 10**4:
        return "%.1f k" % (n / 1e3)
    return str(n)


def md_table(head, rows, align=None):
    out = ["| " + " | ".join(head) + " |", "|" + "|".join("---" if not align or align[i] == "l" else "---:" for i in range(len(head))) + "|"]
    for r in rows:
        out.append("| " + " | ".join(str(x) for x in r) + " |")
    return "\n".join(out)


# ---------------------------------------------------------------- the analyses
def analyse(runs, out, fmap):
    def func(pc):
        return fmap.of(hx(pc)) if fmap else ""

    P = lambda s="": print(s)
    P("## Runs")
    P()
    P(md_table(["run", "fields"] + ["%s fields" % c for c in CATS] + ["instructions (G)"],
               [[r.name, r.fields] + r.cat_fields + ["%.1f" % (sum(r.cat_insns) / 1e9)] for r in runs], ["l"] + ["r"] * 8))
    allc = [sum(r.cat_fields[i] for r in runs) for i in range(NC)]
    alli = [sum(r.cat_insns[i] for r in runs) for i in range(NC)]
    P()
    P("All runs: " + ", ".join("%s %d fields (%.2f G instr.)" % (CATS[i], allc[i], alli[i] / 1e9) for i in range(NC)))

    # ---------------- (a) hardware accesses
    hw = Agg()
    for r in runs:
        for x in r.table("hw"):
            pc, dev, addr, size, rw, pref = x[0], x[1], hx(x[2]), int(x[3]), x[4], int(x[5])
            cnt = ints(x, 6)
            hw.add((pc, dev, addr, size, rw, pref), cnt, r.name, max_pf=int(x[14]))
    by_dev = collections.defaultdict(lambda: {"R": set(), "W": set(), "n": [0] * NC, "regs": set(), "rn": [0] * NC, "wn": [0] * NC})
    reg_tab = collections.defaultdict(lambda: {"R": set(), "W": set(), "n": [0] * NC})
    for (pc, dev, addr, size, rw, pref), e in hw.d.items():
        if dev == "RAM":      # a pref into main RAM is not a device
            continue
        d = by_dev[dev]
        d[rw].add(pc)
        d["n"] = addv(d["n"], e["n"])
        d["rn" if rw == "R" else "wn"] = addv(d["rn" if rw == "R" else "wn"], e["n"])
        if dev in ("SQ", "TA_FIFO", "TA_YUV", "TA_TEX64", "TA_TEX32", "VRAM64", "VRAM32", "ARAM", "PVR_FOG", "PVR_PALETTE"):
            key = (dev, 0)
        else:
            key = (dev, addr)
        d["regs"].add(key)
        rt = reg_tab[key]
        rt[rw].add(pc)
        rt["n"] = addv(rt["n"], e["n"])
    P()
    P("## (a) Hardware accesses by guest PC and device")
    P()
    P("A *site* is a distinct guest PC. Accesses are guest instructions (loads/stores, and `pref` store-queue flushes "
      "counted as writes of 32 bytes) summed over all runs; `regs` is the number of distinct registers (or, for "
      "memory-like areas, address buckets) touched.")
    P()
    order = sorted(by_dev, key=lambda k: (dev_group(k), k))
    rows = []
    for dev in order:
        d = by_dev[dev]
        rows.append([dev_group(dev), dev, len(d["R"]), len(d["W"]), len(d["R"] | d["W"]), len(d["regs"]), fmt(total(d["rn"])),
                     fmt(total(d["wn"]))])
    P(md_table(["group", "device", "read sites", "write sites", "sites (any)", "regs", "reads", "writes"], rows,
               ["l", "l", "r", "r", "r", "r", "r", "r"]))
    grp = collections.defaultdict(lambda: [set(), set(), 0])
    for dev, d in by_dev.items():
        g = grp[dev_group(dev)]
        g[0] |= d["R"]
        g[1] |= d["W"]
        g[2] += total(d["n"])
    P()
    P(md_table(["group", "read sites", "write sites", "sites (any)", "accesses"],
               [[g, len(v[0]), len(v[1]), len(v[0] | v[1]), fmt(v[2])] for g, v in sorted(grp.items())], ["l", "r", "r", "r", "r"]))
    allsites = set()
    for d in by_dev.values():
        allsites |= d["R"] | d["W"]
    P()
    P("**%d distinct guest PCs touch non-RAM hardware** (%s accesses in all)." % (len(allsites), fmt(sum(total(d["n"]) for d in by_dev.values()))))
    P()
    P("Accesses per scene category:")
    P()
    P(md_table(["group"] + CATS, [[g] + [fmt(sum(by_dev[dv]["n"][i] for dv in by_dev if dev_group(dv) == g)) for i in range(NC)]
                                  for g in sorted(grp)], ["l"] + ["r"] * NC))
    # busiest registers
    P()
    P("Busiest registers (per register, all sites):")
    P()
    rows = []
    for (dev, addr), rt in sorted(reg_tab.items(), key=lambda kv: -total(kv[1]["n"]))[:30]:
        name = reg_name(dev, addr)
        rows.append([dev, "%08X" % addr if addr else "(area)", name, len(rt["R"]), len(rt["W"]), fmt(total(rt["n"]))])
    P(md_table(["device", "address", "name", "read sites", "write sites", "accesses"], rows, ["l", "l", "l", "r", "r", "r"]))
    if out:
        with open(os.path.join(out, "hw_sites.tsv"), "w") as f:
            f.write("# pc\tfunction\tmodule\tdevice\taddr\tregister\tsize\trw\tpref\t" + "\t".join("n_" + c for c in CATS) + "\tmax_per_field\truns\n")
            for (pc, dev, addr, size, rw, pref), e in sorted(hw.d.items(), key=lambda kv: (kv[0][1], kv[0][2], kv[0][0])):
                if dev == "RAM":
                    continue
                f.write("%s\t%s\t%s\t%s\t%08X\t%s\t%d\t%s\t%d\t%s\t%d\t%s\n" % (pc, func(pc), module_of(hx(pc)), dev, addr, reg_name(dev, addr), size, rw,
                        pref, "\t".join(map(str, e["n"])), e["x"].get("max_pf", 0), ",".join(sorted(e["runs"]))))
        with open(os.path.join(out, "hw_by_register.tsv"), "w") as f:
            f.write("# device\taddr\tregister\tread_sites\twrite_sites\t" + "\t".join("n_" + c for c in CATS) + "\n")
            for (dev, addr), rt in sorted(reg_tab.items()):
                f.write("%s\t%08X\t%s\t%d\t%d\t%s\n" % (dev, addr, reg_name(dev, addr), len(rt["R"]), len(rt["W"]), "\t".join(map(str, rt["n"]))))

    # ---------------- (b) poll loops
    loops = Agg()
    for r in runs:
        for x in r.table("loops"):
            bp, tg = x[0], x[1]
            cnt = ints(x, 2)
            idle = ints(x, 8)
            pure, hwn, hle, maxrep, mpf = int(x[14]), int(x[15]), int(x[16]), int(x[17]), int(x[19])
            loads = x[22] if len(x) > 22 else ""
            hwk = x[23] if len(x) > 23 else ""
            hlk = x[24] if len(x) > 24 else ""
            loops.add((bp, tg), cnt, r.name, max_mpf=mpf, max_rep=maxrep)
            e = loops.d[(bp, tg)]
            e["x"].setdefault("hwk", set()).update(k for k in hwk.split(",") if k)
            e["x"].setdefault("hlk", set()).update(k for k in hlk.split(",") if k)
            e["x"]["idle"] = addv(e["x"].get("idle", [0] * NC), idle)
            e["x"]["pure"] = e["x"].get("pure", 0) + pure
            e["x"]["hw"] = e["x"].get("hw", 0) + hwn
            e["x"]["hle"] = e["x"].get("hle", 0) + hle
            if loads and not e["x"].get("loads"):
                e["x"]["loads"] = loads
    # variables interrupt handlers store to (stack slots excluded by the census), and who reads them
    irqw = Agg()
    irqr = Agg()
    for r in runs:
        for x in r.table("irq_writes"):
            irqw.add((hx(x[1]),), ints(x, 2), r.name)
            irqw.d[(hx(x[1]),)]["x"].setdefault("pcs", set()).add(x[0])
        for x in r.table("irq_reads"):
            irqr.add((x[0], hx(x[1]), x[2]), ints(x, 3), r.name)
    irq_words = set(k[0] for k in irqw.d)
    rd_by_pc = collections.defaultdict(set)
    for (pc, w, ctx), e in irqr.d.items():
        rd_by_pc[hx(pc) & 0x1FFFFFFF].add((w, ctx))
    rd_pcs = sorted(rd_by_pc)

    def irq_words_in(lo, hi):
        i = bisect.bisect_left(rd_pcs, lo & 0x1FFFFFFF)
        out_ = set()
        while i < len(rd_pcs) and rd_pcs[i] <= hi & 0x1FFFFFFF:
            for w, ctx in rd_by_pc[rd_pcs[i]]:
                out_.add(w)
            i += 1
        return out_
    hw_rd = collections.defaultdict(set)   # PC (physical) -> the hardware registers it reads
    for (pc_, dev_, addr_, size_, rw_, pref_), e_ in hw.d.items():
        if rw_ == "R" and dev_ != "RAM":
            hw_rd[hx(pc_) & 0x1FFFFFFF].add((dev_, addr_))
    hw_rd_pcs = sorted(hw_rd)

    def hw_regs_in(lo, hi):
        i = bisect.bisect_left(hw_rd_pcs, lo & 0x1FFFFFFF)
        out_ = set()
        while i < len(hw_rd_pcs) and hw_rd_pcs[i] <= hi & 0x1FFFFFFF:
            out_ |= hw_rd[hw_rd_pcs[i]]
            i += 1
        return out_
    classes = collections.defaultdict(list)
    cands = collections.defaultdict(list)
    loop_rows = []
    loop_hwregs = {}
    for (bp, tg), e in loops.d.items():
        it = total(e["n"])
        idl = total(e["x"]["idle"])
        body = (hx(bp) - hx(tg)) // 2 + 2
        loads = []
        for item in (e["x"].get("loads") or "").split(","):
            w = item.split(":")
            if len(w) == 4:
                loads.append((hx(w[0]), hx(w[1]), int(w[2]), hx(w[3])))
        hwl = [l for l in loads if classify_addr(l[1]) != "RAM"]
        iw = irq_words_in(hx(tg), hx(bp) + 2) if body <= 40 else set()
        loop_hwregs[(bp, tg)] = (hw_regs_in(hx(tg), hx(bp) + 2) if body <= 40 else set()) |             {(classify_addr(hx(k)), hx(k)) for k in e["x"].get("hwk", ())}
        cls = None
        cand = None
        if idl > 0:
            cls = "idle, polls hardware" if hwl else "idle, polls memory"
        elif body <= 24 and it >= 100 and e["x"]["hw"] >= 0.5 * it:
            cls = "tight loop reading hardware"
        elif body <= 40 and it >= 50 and e["x"]["hle"] >= 0.5 * it:
            cls = "tight loop calling the BIOS"
        elif body <= 32 and it >= 100 and iw and e["x"]["pure"] >= 0.5 * it and e["x"].get("max_rep", 0) >= 3:
            cls = "tight loop reading an interrupt-set variable"
        elif body <= 16 and it >= 1000 and e["x"]["pure"] >= 0.9 * it and e["x"].get("max_rep", 0) >= 3:
            cand = "store-free loop re-reading one address"
        elif it >= 100 and e["x"]["hw"] >= 0.5 * it:
            cand = "larger loop that reads hardware in most passes"
        loop_rows.append((bp, tg, it, idl, e, cls or cand, body, loads, iw, cls is not None))
        if cls:
            classes[cls].append((bp, tg))
        elif cand:
            cands[cand].append((bp, tg))
    P()
    P("## (b) Poll loops")
    P()
    P("A loop is a taken backward branch (branch PC, target), a pass is one taken branch. **Idle** loops are the ones the exact engine's "
      "idle detector proved to be polls (same registers, no store in a pass: nothing changes until the next scanline); the "
      "loads captured in them say what they poll (hardware, or a memory variable). Three more kinds are *tight loops* "
      "(a body of at most 24-40 instructions) whose passes mostly read a hardware register (a read in at least half the passes), call the "
      "BIOS (a syscall stub in at least half) or read a variable that an interrupt handler stores to (a pure loop that has a load of such a "
      "word in its body and re-reads one address, 3 times or more in the idle detector's capture windows). *Candidates* are listed apart and not counted: a store-free loop of at most 16 instructions that re-reads one "
      "address (may be a table lookup), and a larger loop that reads hardware in most passes (a timer read inside a decoder).")
    P()
    allclasses = sorted(classes)
    P(md_table(["class", "loops"] + ["in %s" % c for c in CATS],
               [[c, len(classes[c])] + [sum(1 for (b, t) in classes[c] if loops.d[(b, t)]["n"][i] > 0) for i in range(NC)] for c in allclasses] +
               [["**all poll loops**", sum(len(v) for v in classes.values())] +
                [sum(1 for v in classes.values() for (b, t) in v if loops.d[(b, t)]["n"][i] > 0) for i in range(NC)]] +
               [["candidates: " + c, len(v)] + [sum(1 for (b, t) in v if loops.d[(b, t)]["n"][i] > 0) for i in range(NC)] for c, v in sorted(cands.items())],
               ["l", "r"] + ["r"] * NC))
    allloops = len(loops.d)
    P()
    P("%d loops in all (%d with at least 1,000 passes). Idle exits by category: %s." % (
        allloops, sum(1 for l in loop_rows if l[2] >= 1000),
        ", ".join("%s %s" % (CATS[i], fmt(sum(l[4]["x"]["idle"][i] for l in loop_rows))) for i in range(NC))))
    what = collections.Counter()
    for bp, tg, it, idl, e, cls, body, loads, iw, counted in loop_rows:
        if counted and cls.startswith("idle"):
            devs = sorted({classify_addr(l[1]) for l in loads if classify_addr(l[1]) != "RAM"})
            what[",".join(devs) if devs else "memory only"] += 1
    P()
    P("Idle loops by what they read: " + ", ".join("%s %d" % kv for kv in what.most_common()))
    P()
    P("Hardware registers read by poll loops:")
    P()
    regc = collections.defaultdict(set)
    for bp, tg, it, idl, e, cls, body, loads, iw, counted in loop_rows:
        if counted:
            for dev_, addr_ in loop_hwregs.get((bp, tg), ()):
                regc[(dev_, addr_)].add((bp, tg))
            for l in loads:
                if classify_addr(l[1]) != "RAM":
                    regc[(classify_addr(l[1]), l[1] & 0x1FFFFFFF)].add((bp, tg))
    rows = []
    for (dev_, a_), s_ in sorted(regc.items(), key=lambda kv: -len(kv[1]))[:16]:
        rows.append(["%08X" % a_, dev_, reg_name(dev_, a_), len(s_)])
    P(md_table(["address", "device", "name", "poll loops reading it"], rows, ["l", "l", "l", "r"]))
    nreg = len(regc)
    P()
    P("%d different hardware registers are read in poll loops (the registers read in the body of each tight loop, the registers read between "
      "its passes, and the loads captured in idle loops)." % nreg)
    GDFN = {0: "SEND_COMMAND", 1: "CHECK_COMMAND", 2: "MAINLOOP", 3: "INIT", 4: "CHECK_DRIVE", 5: "ABORT_COMMAND", 6: "RESET", 7: "CHECK_SECTOR_MODE"}
    bios = collections.defaultdict(set)
    for bp, tg, it, idl, e, cls, body, loads, iw, counted in loop_rows:
        if counted:
            for k in e["x"].get("hlk", ()):
                st, cmd, fn = [int(v, 16) for v in k.split(":")]
                nm = {0x1160: "GDROM", 0x1140: "FLASHROM", 0x1100: "SYSINFO", 0x1120: "ROMFONT", 0x11A0: "SYSTEM", 0x1180: "GDROM2"}.get(st, "%04X" % st)
                fnn = GDFN.get(fn, str(fn)) if nm == "GDROM" else str(fn)
                bios[nm + " " + fnn + (" (command %d)" % cmd if nm == "GDROM" and fn == 0 else "")].add((bp, tg))
    if bios:
        P()
        P("BIOS calls made inside poll loops: " + ", ".join("%s in %d loops" % (k, len(v)) for k, v in sorted(bios.items(), key=lambda kv: -len(kv[1]))) + ".")
    # interrupt -> main variables
    words_read_main = {w for (pc, w, ctx) in irqr.d if ctx == "0"}
    P()
    P("**Variables set by interrupt handlers**: %d words are stored to inside handlers (stack slots excluded), written from %d store PCs; "
      "%d of them are read by %d load PCs outside any handler. These are the flags and counters an interrupt hands to the main code: a native "
      "port must set them at its sync points." % (len(irq_words), len({p for e in irqw.d.values() for p in e["x"]["pcs"]}),
                                                  len(words_read_main & irq_words), len({pc for (pc, w, ctx) in irqr.d if ctx == "0"})))
    pcs_loops = sum(1 for l in loop_rows if l[8])
    P("%d loops with a small body read one of them in the body." % pcs_loops)
    vrows = []
    for w in irq_words:
        nr = [0] * NC
        rp = set()
        for (pc, ww, ctx), e in irqr.d.items():
            if ww == w and ctx == "0":
                nr = addv(nr, e["n"])
                rp.add(pc)
        if rp:
            wp = irqw.d[(w,)]["x"]["pcs"]
            vrows.append((total(nr), w, len(wp), len(rp), sorted(wp)[0], sorted({module_of(hx(p)) for p in rp})))
    vrows.sort(reverse=True)
    P()
    P(md_table(["variable (RAM)", "main-code reads", "store PCs in handlers", "reader PCs", "first store PC", "reader modules"],
               [["8C%06X" % w, fmt(n), ns, nrp, sp, ", ".join(m)] for n, w, ns, nrp, sp, m in vrows[:16]], ["l", "r", "r", "r", "l", "l"]))
    if out:
        with open(os.path.join(out, "interrupt_variables.tsv"), "w") as f:
            f.write("# variable\tmain_reads\tstore_pcs_in_handlers\treader_pcs\treader_modules\tstore_pcs\treader_pcs_list\n")
            for n, w, ns, nrp, sp, m in vrows:
                rp = sorted({pc for (pc, ww, ctx) in irqr.d if ww == w and ctx == "0"})
                f.write("8C%06X\t%d\t%d\t%d\t%s\t%s\t%s\n" % (w, n, ns, nrp, ",".join(m), ",".join(sorted(irqw.d[(w,)]["x"]["pcs"])), ",".join(rp)))
    # functions called inside interrupt handlers
    irqf = collections.defaultdict(lambda: [0, 0])
    for r in runs:
        for x in r.table("calls"):
            if len(x) > 12 and int(x[12]) > 0:
                k = (x[2], x[3])
                irqf[k][0] += int(x[12])
                irqf[k][1] += sum(int(v) for v in x[4:10])
    P()
    P("Functions called from inside interrupt handlers (the code a native port would run at a sync point): **%d** called addresses "
      "(%s calls, %s of the calls to them)." % (len(irqf), fmt(sum(v[0] for v in irqf.values())), fmt(sum(v[1] for v in irqf.values()))))
    if out:
        with open(os.path.join(out, "irq_handler_functions.tsv"), "w") as f:
            f.write("# target\th64\tfunction\tmodule\tcalls_in_handlers\tcalls_in_all\n")
            for (t, h), (ni, na) in sorted(irqf.items(), key=lambda kv: -kv[1][0]):
                f.write("%s\t%s\t%s\t%s\t%d\t%d\n" % (t, h, func(t), module_of(hx(t)), ni, na))
    # BIOS / status-call polls
    hle = Agg()
    for r in runs:
        for x in r.table("hle"):
            hle.add((x[0], x[1], x[2], x[3]), ints(x, 4), r.name, max_pf=0)
    if out:
        with open(os.path.join(out, "poll_loops.tsv"), "w") as f:
            f.write("# branch_pc\ttarget\tbody_insns\tfunction\tmodule\tclass\tcounted\t" + "\t".join("pass_" + c for c in CATS) + "\tidle_exits\tpure_passes\thw_passes\tstatus_call_passes\tmax_per_field\tinterrupt_vars_in_body\tloads(pc:addr:size:value)\n")
            for bp, tg, it, idl, e, cls, body, loads, iw, counted in sorted(loop_rows, key=lambda l: -l[2]):
                if not (cls or it >= 1000):
                    continue
                f.write("%s\t%s\t%d\t%s\t%s\t%s\t%d\t%s\t%d\t%d\t%d\t%d\t%d\t%s\t%s\n" % (bp, tg, body, func(bp), module_of(hx(bp)), cls or "", 1 if counted else 0,
                        "\t".join(map(str, e["n"])), idl, e["x"]["pure"], e["x"]["hw"], e["x"]["hle"], e["x"]["max_mpf"],
                        ",".join("8C%06X" % w for w in sorted(iw)), ",".join("%08X:%08X:%d:%08X" % l for l in loads)))
    P()
    P("BIOS and status calls (hle table): %d call sites; the GD-ROM `CHECK_COMMAND`/`MAINLOOP` style calls repeated from "
      "one place are the status polls of gdFs." % len({(k[0], k[2]) for k in hle.d}))
    gd_rows = []
    for (stub, fn, pr, cmd), e in hle.d.items():
        if stub == "8C001160" and fn in ("1", "2", "4"):    # CHECK_COMMAND, MAINLOOP, CHECK_DRIVE
            gd_rows.append((total(e["n"]), fn, pr))
    gd_rows.sort(reverse=True)
    if gd_rows:
        P()
        P("GD-ROM status calls (fn 1 CHECK_COMMAND, 2 MAINLOOP, 4 CHECK_DRIVE) by caller: " + ", ".join("%s fn%s %s" % (pr, fn, fmt(n)) for n, fn, pr in gd_rows[:8]))

    # ---------------- (c) draw scratch
    regions = {}
    for r in runs:
        for x in read_tsv(os.path.join(r.path, "regions.tsv"))[0]:
            regions[x[0]] = (hx(x[1]), hx(x[2]))
    sc = Agg()
    for r in runs:
        for x in r.table("scratch"):
            pc, reg, rw, size = x[0], x[1], x[2], int(x[3])
            sc.add((reg, rw, pc), ints(x, 4), r.name, min_lo=hx(x[12]), max_hi=hx(x[13]))
    P()
    P("## (c) Readers of the draw scratch")
    P()
    P("Main-RAM regions the Ninja draw path and Kamui use as scratch (docs/design/native-sets.md). *Owner modules* are the Ninja "
      "draw module, the matrix library and the Kamui/Ninja library range; a **game-code reader** is any other PC reading "
      "the region: a place where native graphics must keep the exact value.")
    P()
    rows = []
    gc_rows = []
    per = collections.defaultdict(lambda: {"R": {}, "W": {}, "lo": 1 << 30, "hi": 0})
    for (reg, rw, pc), e in sc.d.items():
        d = per[reg]
        d[rw][pc] = total(e["n"])
        d["lo"] = min(d["lo"], e["x"].get("min_lo", 1 << 30))
        d["hi"] = max(d["hi"], e["x"].get("max_hi", 0))
    for reg in [g for g in regions if not g.startswith(("tv_", "maple_rx"))]:
        d = per.get(reg, {"R": {}, "W": {}, "lo": 0, "hi": 0})
        gr = [pc for pc in d["R"] if module_of(hx(pc)) not in DRAW_OWNERS]
        gw = [pc for pc in d["W"] if module_of(hx(pc)) not in DRAW_OWNERS]
        lo, hi = regions[reg]
        rows.append([reg, "%06X-%06X" % (lo, hi), len(d["R"]), len(d["W"]), fmt(sum(d["R"].values())), fmt(sum(d["W"].values())),
                     len(gr), len(gw), ("%06X-%06X" % (d["lo"], d["hi"])) if d["hi"] else "-"])
        for pc in gr:
            gc_rows.append((reg, pc, d["R"][pc]))
    P(md_table(["region", "window (RAM offset)", "reader PCs", "writer PCs", "reads", "writes", "game-code readers", "game-code writers", "touched"], rows,
               ["l", "l", "r", "r", "r", "r", "r", "r", "l"]))
    gcs = {pc for _, pc, _ in gc_rows}
    P()
    sc_names = [g for g in regions if not g.startswith(("tv_", "maple_rx"))]
    P("**%d distinct game-code PCs read the draw scratch** (%d reader PCs in all, %d writer PCs)." % (
        len(gcs), len({pc for g in sc_names for pc in per.get(g, {"R": {}})["R"]}), len({pc for g in sc_names for pc in per.get(g, {"W": {}})["W"]})))
    # the controller: where the game reads what the Maple DMA wrote
    pad_names = sorted(g for g in regions if g.startswith("maple_rx"))
    pad_readers = collections.defaultdict(set)
    pad_n = 0
    for g in pad_names:
        for pc, n in per.get(g, {"R": {}})["R"].items():
            pad_readers[pc].add(g)
            pad_n += n
    P()
    P("**Controller input**: the Maple DMA writes its reply into %d receive buffers (%s); **%d PCs read them**, %s reads, in: %s." % (
        len(pad_names), ", ".join("%06X" % regions[g][0] for g in pad_names[:6]) + (" ..." if len(pad_names) > 6 else ""), len(pad_readers), fmt(pad_n),
        ", ".join("%s %d" % kv for kv in collections.Counter(module_of(hx(pc)) for pc in pad_readers).most_common())))
    if out:
        with open(os.path.join(out, "pad_readers.tsv"), "w") as f:
            f.write("# pc\tfunction\tmodule\tbuffers\n")
            for pc in sorted(pad_readers):
                f.write("%s\t%s\t%s\t%s\n" % (pc, func(pc), module_of(hx(pc)), ",".join(sorted(pad_readers[pc]))))
    if out:
        with open(os.path.join(out, "scratch_readers.tsv"), "w") as f:
            f.write("# region\trw\tpc\tfunction\tmodule\t" + "\t".join("n_" + c for c in CATS) + "\tmin_addr\tmax_addr\n")
            for (reg, rw, pc), e in sorted(sc.d.items()):
                f.write("%s\t%s\t%s\t%s\t%s\t%s\t%06X\t%06X\n" % (reg, rw, pc, func(pc), module_of(hx(pc)), "\t".join(map(str, e["n"])),
                        e["x"].get("min_lo", 0), e["x"].get("max_hi", 0)))

    # ---------------- (d) timers, clocks, sound status
    P()
    P("## (d) Timer, clock and sound-status reads")
    P()
    TIME_REGS = {"TCNT0": 0xFFD8000C, "TCNT1": 0xFFD80018, "TCNT2": 0xFFD80024, "TSTR": 0xFFD80004, "TCR0": 0xFFD80010,
                 "TCR1": 0xFFD8001C, "TCR2": 0xFFD80028, "RTC_H": 0x00710000, "RTC_L": 0x00710004, "SPG_STATUS": 0x005F810C}
    tim = collections.defaultdict(lambda: {"pcs": set(), "n": [0] * NC})
    for (pc, dev, addr, size, rw, pref), e in hw.d.items():
        if rw != "R":
            continue
        for nm, a in TIME_REGS.items():
            if addr == a:
                tim[nm]["pcs"].add(pc)
                tim[nm]["n"] = addv(tim[nm]["n"], e["n"])
    P(md_table(["register", "reader PCs", "reads"] + CATS, [[nm, len(v["pcs"]), fmt(total(v["n"]))] + [fmt(x) for x in v["n"]] for nm, v in sorted(tim.items())],
               ["l", "r", "r"] + ["r"] * NC))
    timer_pcs = set()
    for v in tim.values():
        timer_pcs |= v["pcs"]
    mods = collections.Counter(module_of(hx(pc)) for pc in timer_pcs)
    P()
    P("**%d distinct PCs read a timer, the RTC or SPG_STATUS**, in: %s." % (len(timer_pcs), ", ".join("%s %d" % kv for kv in mods.most_common())))
    # sound status
    snd = collections.defaultdict(lambda: {"pcs": set(), "n": [0] * NC})
    aram_rd = Agg()
    for (pc, dev, addr, size, rw, pref), e in hw.d.items():
        if dev == "AICA" and rw == "R":
            snd["AICA register reads"]["pcs"].add(pc)
            snd["AICA register reads"]["n"] = addv(snd["AICA register reads"]["n"], e["n"])
        if dev == "ARAM" and rw == "R":
            off = addr & 0x1FFFFF
            snd["ARAM reads (SH-4)"]["pcs"].add(pc)
            snd["ARAM reads (SH-4)"]["n"] = addv(snd["ARAM reads (SH-4)"]["n"], e["n"])
            aram_rd.add((off & ~0xFF,), e["n"], pc)
            aram_rd.d[(off & ~0xFF,)]["x"].setdefault("pcs", set()).add(pc)
    P()
    P(md_table(["sound side", "reader PCs", "reads"] + CATS, [[k, len(v["pcs"]), fmt(total(v["n"]))] + [fmt(x) for x in v["n"]] for k, v in sorted(snd.items())],
               ["l", "r", "r"] + ["r"] * NC))
    if aram_rd.d:
        P()
        P("Sound RAM reads by 256-byte bucket (the driver's status table and clock): " + ", ".join(
            "%05X: %s reads from %d PCs" % (k[0], fmt(total(e["n"])), len(e["x"]["pcs"])) for k, e in sorted(aram_rd.d.items(), key=lambda kv: -total(kv[1]["n"]))[:10]))
    # the PCs above are often one shared helper (a G2-bus copy loop): who calls the functions that read time or sound status?
    if fmap:
        read_pcs = set(timer_pcs) | {pc for (pc, dev, addr, size, rw, pref) in hw.d if rw == "R" and dev in ("AICA", "ARAM", "AICA_RTC")}
        entries = {}
        for pc in read_pcs:
            en = fmap.of(hx(pc))
            if en:
                entries.setdefault(hx(en) & 0x1FFFFFFF, set()).add(pc)
        callers = collections.defaultdict(lambda: collections.defaultdict(lambda: [0] * NC))
        for r in runs:
            for x in r.table("calls"):
                t = hx(x[2]) & 0x1FFFFFFF
                if t in entries:
                    callers[t][x[0]] = addv(callers[t][x[0]], ints(x, 4))
        if entries:
            P()
            P("These reads sit in %d functions; **%d call sites call them** (callers by module: %s). The helper functions are the sound/clock/timer "
              "access layer a native port replaces; the call sites are what asks for the value." % (
                  len(entries), sum(len(v) for v in callers.values()),
                  ", ".join("%s %d" % kv for kv in collections.Counter(module_of(hx(site)) for v in callers.values() for site in v).most_common())))
            if out:
                with open(os.path.join(out, "time_status_callers.tsv"), "w") as f:
                    f.write("# function\treader_pcs\tcall_site\tcaller_function\tcaller_module\t" + "\t".join("n_" + c for c in CATS) + "\n")
                    for t, sites in sorted(callers.items()):
                        for site, n in sorted(sites.items()):
                            f.write("%08X\t%s\t%s\t%s\t%s\t%s\n" % (t | 0x8C000000, ",".join(sorted(entries[t])), site, func(site), module_of(hx(site)), "\t".join(map(str, n))))
    tvs = Agg()
    for r in runs:
        for x in r.table("timervals"):
            tvs.add((x[0], x[1], x[2]), ints(x, 3), r.name, store=hx(x[11]))
    P()
    P("Heuristic: a timer value stored to RAM within 64 instructions of the read (a copy, not a derived value): %d store sites "
      "from %d read sites." % (len({k[0] for k in tvs.d}), len({k[1] for k in tvs.d})))
    # who reads the variables that hold a time or sound-status value (the census watches each such variable it finds)
    copy_writers = collections.defaultdict(set)
    copy_src = collections.defaultdict(set)
    for (spc, rpc, ta), e in tvs.d.items():
        w = e["x"].get("store", 0) & 0xFFFFFC
        copy_writers[w].add(spc)
        copy_src[w].add(ta)
    cons_rows, cons_readers = [], collections.defaultdict(set)
    for g in sorted(g for g in regions if g.startswith("tv_")):
        w = int(g[3:], 16)
        d = per.get(g, {"R": {}, "W": {}})
        others = set(d["W"]) - copy_writers.get(w, set())
        if not d["R"]:
            continue
        mods_ = collections.Counter(module_of(hx(pc)) for pc in d["R"])
        cons_rows.append(("shared" if others else "time/status only", g, ",".join(sorted(copy_src.get(w, ()))[:3]), len(d["W"]), len(d["R"]), sum(d["R"].values()), mods_))
        if not others:
            for pc in d["R"]:
                cons_readers[pc].add(g)
    P()
    P("**Consumers of time and sound-status values**: the census follows each RAM variable a timer, clock or sound-RAM status read was stored to "
      "(%d found). Of them %d only ever hold such copies; %d are also written by other code (a coincidence of values, or a shared variable)." % (
          len(cons_rows), sum(1 for r in cons_rows if r[0] == "time/status only"), sum(1 for r in cons_rows if r[0] == "shared")))
    if cons_rows:
        P()
        P(md_table(["kind", "variable", "source register", "writer PCs", "reader PCs", "reads", "reader modules"],
                   [[k, "8C" + g[3:], src, nw, nr, fmt(n), ", ".join("%s %d" % kv for kv in m.most_common(3))] for k, g, src, nw, nr, n, m in cons_rows[:24]],
                   ["l", "l", "l", "r", "r", "r", "l"]))
        gm = collections.Counter()
        for pc in cons_readers:
            gm[module_of(hx(pc))] += 1
        P()
        P("**%d PCs read time or sound-status copies**; by module: %s." % (len(cons_readers), ", ".join("%s %d" % kv for kv in gm.most_common())))
        if out:
            with open(os.path.join(out, "time_consumers.tsv"), "w") as f:
                f.write("# reader_pc\tfunction\tmodule\tvariables\n")
                for pc in sorted(cons_readers):
                    f.write("%s\t%s\t%s\t%s\n" % (pc, func(pc), module_of(hx(pc)), ",".join("8C" + g[3:] for g in sorted(cons_readers[pc]))))
    if out:
        with open(os.path.join(out, "timer_readers.tsv"), "w") as f:
            f.write("# register\tpc\tfunction\tmodule\t" + "\t".join("n_" + c for c in CATS) + "\n")
            for (pc, dev, addr, size, rw, pref), e in sorted(hw.d.items()):
                if rw == "R" and (addr in TIME_REGS.values() or dev in ("AICA", "ARAM")):
                    nm = [k for k, a in TIME_REGS.items() if a == addr]
                    f.write("%s\t%s\t%s\t%s\t%s\n" % (nm[0] if nm else dev + " %08X" % addr, pc, func(pc), module_of(hx(pc)), "\t".join(map(str, e["n"]))))
        with open(os.path.join(out, "timer_value_stores.tsv"), "w") as f:
            f.write("# store_pc\ttimer_read_pc\ttimer_addr\tstore_addr\t" + "\t".join("n_" + c for c in CATS) + "\n")
            for (spc, rpc, ta), e in sorted(tvs.d.items()):
                f.write("%s\t%s\t%s\t%08X\t%s\n" % (spc, rpc, ta, e["x"].get("store", 0), "\t".join(map(str, e["n"]))))

    # ---------------- (e) odd control flow
    P()
    P("## (e) Odd control flow")
    P()
    jm = Agg()
    for r in runs:
        for x in r.table("jumps"):
            jm.add((x[0], x[1]), ints(x, 2), r.name, nt=int(x[10]))
            e = jm.d[(x[0], x[1])]
            tg = e["x"].setdefault("tg", collections.Counter())
            for item in (x[12] if len(x) > 12 else "").split(","):
                if ":" in item:
                    a, c = item.split(":")
                    tg[a] += int(c)
            e["x"]["over"] = e["x"].get("over", 0) + int(x[11])
    KIND_NAMES = {"3": "jmp @Rn", "4": "braf Rn"}
    jrows = []
    for (pc, kind), e in jm.d.items():
        tg = e["x"]["tg"]
        mod = module_of(hx(pc))
        # a braf whose targets stay within 2 KB of the instruction is a switch; the rest are tail jumps
        near = all(abs(hx(a) - hx(pc)) < 0x800 for a in tg) if tg else False
        sw = "switch" if kind == "4" and near else "tail jump / pointer" if kind == "3" else "far braf"
        jrows.append((pc, kind, e, len(tg) + (1 if e["x"]["over"] else 0), sw, mod))
    cnt = collections.Counter((KIND_NAMES.get(k, k), sw) for _, k, _, _, sw, _ in jrows)
    P("Computed jumps (`jmp @Rn`, `braf Rn`): **%d sites** (%s)." % (len(jrows), ", ".join("%s %s %d" % (k[0], k[1], v) for k, v in sorted(cnt.items()))))
    multi = sum(1 for j in jrows if j[3] > 1)
    P("%d of them had more than one target in the runs (%d at most distinct targets recorded per site, 16 kept)." % (multi, max([j[3] for j in jrows] + [0])))
    # indirect calls (jsr / bsrf): call edges whose kind is 2 (jsr) or 1 (bsrf)
    ce = Agg()
    for r in runs:
        for x in r.table("calls"):
            ce.add((x[0], x[1], x[2], x[3]), ints(x, 4), r.name)
    sites_ind = collections.defaultdict(set)
    sites_dir = set()
    targets = collections.defaultdict(set)
    for (site, kind, target, h64), e in ce.d.items():
        targets[(target, h64)].add(site)
        if kind in ("1", "2"):
            sites_ind[site].add(target)
        else:
            sites_dir.add(site)
    multi_t = sum(1 for s, t in sites_ind.items() if len(t) > 1)
    P()
    P("Calls: **%d distinct called addresses** (entry address + the first 64 code bytes), %d direct (`bsr`) call sites, "
      "**%d indirect (`jsr @Rn`, `bsrf`) call sites** of which %d called more than one target (function pointers: task, object and "
      "callback tables)." % (len(targets), len(sites_dir), len(sites_ind), multi_t))
    if out:
        with open(os.path.join(out, "computed_jumps.tsv"), "w") as f:
            f.write("# pc\tkind\tfunction\tmodule\tclass\tdistinct_targets\t" + "\t".join("n_" + c for c in CATS) + "\ttargets(addr:count)\n")
            for pc, kind, e, nt, sw, mod in sorted(jrows):
                f.write("%s\t%s\t%s\t%s\t%s\t%d\t%s\t%s\n" % (pc, KIND_NAMES.get(kind, kind), func(pc), mod, sw, nt, "\t".join(map(str, e["n"])),
                        ",".join("%s:%d" % kv for kv in e["x"]["tg"].most_common())))
        with open(os.path.join(out, "indirect_calls.tsv"), "w") as f:
            f.write("# site\tfunction\tmodule\tdistinct_targets\ttargets(addr:h64)\n")
            for site, t in sorted(sites_ind.items()):
                f.write("%s\t%s\t%s\t%d\t%s\n" % (site, func(site), module_of(hx(site)), len(t), ",".join(sorted(t))))
    # returns that do not match a call
    rets = Agg()
    for r in runs:
        for x in r.table("rets"):
            rets.add((x[0], x[1]), ints(x, 2), r.name, exp=hx(x[10]), got=hx(x[11]))
    KR = {"0": "unwind (the target is deeper in the call stack)", "1": "return to another place than the last call", "2": "return with no call recorded",
          "3": "rte without an accepted interrupt", "4": "rte to another place"}
    P()
    P("Returns that do not pair with the last call (setjmp/longjmp, thread switches, exception unwinding): **%d sites**." % len(rets.d))
    rr = collections.Counter()
    for (pc, k), e in rets.d.items():
        rr[k] += total(e["n"])
    P()
    P(md_table(["kind", "sites", "events"], [[KR[k], sum(1 for (p, kk) in rets.d if kk == k), fmt(rr[k])] for k in sorted(rr)], ["l", "r", "r"]))
    top = sorted(rets.d.items(), key=lambda kv: -total(kv[1]["n"]))[:6]
    P()
    P("Top: " + "; ".join("%s (%s) %s events" % (pc, module_of(hx(pc)), fmt(total(e["n"]))) for (pc, k), e in top))
    ss = Agg()
    for r in runs:
        for x in r.table("stackswitch"):
            ss.add((x[0], x[1], x[2]), ints(x, 3), r.name, a=hx(x[11]), b=hx(x[12]))
    P()
    P("Stack switches (r15 jumps by more than 64 KB between two control transfers): **%d pairs of transfers**, %s events." % (
        len(ss.d), fmt(sum(total(e["n"]) for e in ss.d.values()))))
    if out:
        with open(os.path.join(out, "odd_returns.tsv"), "w") as f:
            f.write("# pc\tkind\tfunction\tmodule\t" + "\t".join("n_" + c for c in CATS) + "\texpected\tgot\n")
            for (pc, k), e in sorted(rets.d.items()):
                f.write("%s\t%s\t%s\t%s\t%s\t%08X\t%08X\n" % (pc, KR[k], func(pc), module_of(hx(pc)), "\t".join(map(str, e["n"])), e["x"]["exp"], e["x"]["got"]))
            for (a, b, k), e in sorted(ss.d.items()):
                f.write("%s\tstack switch (to %s)\t%s\t%s\t%s\t%08X\t%08X\n" % (a, b, func(a), module_of(hx(a)), "\t".join(map(str, e["n"])), e["x"]["a"], e["x"]["b"]))
    # code: overwrites, stores, reads
    cs = Agg()
    for r in runs:
        for x in r.table("codestore"):
            cs.add((x[0], x[2]), ints(x, 3), r.name)
    cad = Agg()
    for r in runs:
        for x in r.table("codeasdata"):
            cad.add((x[0],), ints(x, 3), r.name)
    chg = collections.Counter()
    chg_pages = collections.defaultdict(set)
    gen = {}
    for r in runs:
        for x in read_tsv(os.path.join(r.path, "codechg.tsv"))[0]:
            chg[x[1]] += 1
            chg_pages[x[1]].add(x[2])
    P()
    P("Code that changes under the game (overlay loads): code-page events %s; pages that were executed and then overwritten: %d; "
      "**%d guest store sites write over executed code** (%d change it), **%d sites read executed code as data**." % (
          ", ".join("%s %d" % kv for kv in sorted(chg.items())), len(chg_pages["ramw"] | chg_pages["store"]),
          len({k[0] for k in cs.d}), len({k[0] for k, e in cs.d.items() if k[1] == "1"}), len(cad.d)))
    snaps = 0
    execd = 0
    for r in runs:
        for x in read_tsv(os.path.join(r.path, "snaps.tsv"))[0]:
            snaps += 1
            execd += int(x[4])
    P("Code generations seen: %d page versions with %s executed instructions (halfwords) in all." % (snaps, fmt(execd)))
    if out:
        with open(os.path.join(out, "code_events.tsv"), "w") as f:
            f.write("# kind\tpc\tfunction\tmodule\tdetail\t" + "\t".join("n_" + c for c in CATS) + "\n")
            for (pc, ch), e in sorted(cs.d.items()):
                f.write("store-over-code\t%s\t%s\t%s\tchanged=%s\t%s\n" % (pc, func(pc), module_of(hx(pc)), ch, "\t".join(map(str, e["n"]))))
            for (pc,), e in sorted(cad.d.items()):
                f.write("code-read-as-data\t%s\t%s\t%s\t\t%s\n" % (pc, func(pc), module_of(hx(pc)), "\t".join(map(str, e["n"]))))
    # irq and sr and fpscr summary
    P()
    sr = Agg()
    for r in runs:
        for x in r.table("sr"):
            sr.add((x[0], x[1], x[2]), ints(x, 3), r.name)
    # an interrupt being accepted sets MD, RB and BL at whatever instruction was interrupted: not a site of the game's own
    # (the vector area at 0x8C00F000 and the sites that also do it by hand stay)
    acc_events = 0
    for k in list(sr.d):
        oi, ni = hx(k[1]), hx(k[2])
        if ni == (oi | 0x70000000) and not oi & 0x10000000 and not 0x8C00F000 <= hx(k[0]) < 0x8C010000 and not 0x0C00F000 <= hx(k[0]) < 0x0C010000:
            acc_events += total(sr.d[k]["n"])
            del sr.d[k]
    fp = Agg()
    for r in runs:
        for x in r.table("fpscr"):
            fp.add((x[0], x[1], x[2]), ints(x, 3), r.name)
    irq = Agg()
    for r in runs:
        for x in r.table("irq"):
            irq.add((x[0],), ints(x, 2), r.name)
    P("Interrupt control: **%d sites change SR.IMASK/BL/MD/RB** (%s executions; %s more are the interrupts being accepted, not a site); %d sites change the FPSCR mode bits (RM/DN/PR/SZ/FR); "
      "interrupts accepted per source (INTEVT): %s." % (len({k[0] for k in sr.d}), fmt(sum(total(e["n"]) for e in sr.d.values())), fmt(acc_events),
                                                         len({k[0] for k in fp.d}), ", ".join("%s %s" % (k[0], fmt(total(e["n"]))) for k, e in sorted(irq.d.items(), key=lambda kv: -total(kv[1]["n"])))))
    if out:
        with open(os.path.join(out, "sr_sites.tsv"), "w") as f:
            f.write("# pc\told\tnew\tfunction\tmodule\t" + "\t".join("n_" + c for c in CATS) + "\n")
            for (pc, o, n), e in sorted(sr.d.items()):
                f.write("%s\t%s\t%s\t%s\t%s\t%s\n" % (pc, o, n, func(pc), module_of(hx(pc)), "\t".join(map(str, e["n"]))))
        with open(os.path.join(out, "fpscr_sites.tsv"), "w") as f:
            f.write("# pc\told\tnew\tfunction\tmodule\t" + "\t".join("n_" + c for c in CATS) + "\n")
            for (pc, o, n), e in sorted(fp.d.items()):
                f.write("%s\t%s\t%s\t%s\t%s\t%s\n" % (pc, o, n, func(pc), module_of(hx(pc)), "\t".join(map(str, e["n"]))))
    # DMA
    dm = Agg()
    for r in runs:
        for x in r.table("dma"):
            dm.add((x[0], x[1]), ints(x, 4), r.name, bytes=int(x[12]), s0=hx(x[15]), s1=hx(x[16]))
    KD = {"0": "CH2 (TA, YUV, VRAM)", "1": "PVR", "2": "AICA", "3": "Maple", "4": "GD-ROM", "5": "main-RAM write by host code"}
    P()
    P("DMA starts and bulk writes by guest PC: " + ", ".join(
        "%s %d sites / %s" % (KD[k], len({p for kk, p in dm.d if kk == k}), fmt(sum(total(e["n"]) for (kk, p), e in dm.d.items() if kk == k))) for k in sorted(KD) if any(kk == k for kk, _ in dm.d)))
    if out:
        with open(os.path.join(out, "dma_sites.tsv"), "w") as f:
            f.write("# kind\tpc\tfunction\tmodule\t" + "\t".join("n_" + c for c in CATS) + "\ttotal_bytes\tfirst_dst\tfirst_src\n")
            for (k, pc), e in sorted(dm.d.items()):
                f.write("%s\t%s\t%s\t%s\t%s\t%d\t%08X\t%08X\n" % (KD[k], pc, func(pc), module_of(hx(pc)), "\t".join(map(str, e["n"])), e["x"]["bytes"], e["x"]["s0"], e["x"]["s1"]))
    return {
        "hw_sites": len(allsites), "hw_groups": {g: (len(v[0] | v[1])) for g, v in grp.items()}, "poll_loops": sum(len(v) for v in classes.values()),
        "poll_classes": {k: len(v) for k, v in classes.items()}, "scratch_game_readers": len(gcs), "timer_pcs": len(timer_pcs),
        "computed_jumps": len(jrows), "indirect_call_sites": len(sites_ind), "odd_return_sites": len(rets.d),
    }


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--out")
    ap.add_argument("--funcs")
    ap.add_argument("runs", nargs="+", help="NAME=DIR")
    a = ap.parse_args()
    runs = []
    for item in a.runs:
        if "=" not in item:
            sys.exit("give runs as NAME=DIR")
        n, p = item.split("=", 1)
        if not os.path.isdir(p):
            sys.exit("no census folder " + p)
        runs.append(Run(n, p))
    if a.out:
        os.makedirs(a.out, exist_ok=True)
    fmap = FuncMap(a.funcs) if a.funcs else None
    res = analyse(runs, a.out, fmap)
    print()
    print("## Headline numbers")
    print()
    for k, v in res.items():
        print("- %s: %s" % (k, v))


if __name__ == "__main__":
    main()

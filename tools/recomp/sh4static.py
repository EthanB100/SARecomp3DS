#!/usr/bin/env python3
"""Static SH-4 code discovery for Sonic Adventure (Dreamcast, the European release): block
traces of all game code on the disc, without playing (docs/COVERAGE.md).

usage:
  python tools/recomp/sh4static.py run --gdi FILE --work DIR --out DIR [--traces T.satb ...]
         [--content DIR] [--manifest FILE]
      extract the code files from the GDI into DIR/files (PRS decompressed,
      cached by name, LBA, size and content: a folder made from another disc
      is re-extracted, "disc changed: re-extracting"; the GDI may quote its
      names and have 2048-byte .iso tracks; --content defaults to SA_CONTENT,
      tools/localenv.py), discover the code of every program image in its load slot,
      verify against the traces, and write one count-0 trace per group to
      --out (static_<group>.satb) plus the static rows of --manifest.
      DIR/static_state.json keeps the result for 'holdout' (plain data: a
      work folder from someone else runs no code; an old state.pkl is not
      read). Only plain ISO9660 names (A-Z, 0-9, _; .PRS or .BIN) are
      extracted, and only into DIR/files: any other name is skipped.
  python tools/recomp/sh4static.py holdout --work DIR --base T.satb ... --new T.satb ...
      of the instructions the --new traces have and the --base traces lack,
      the share that falls in static code; lists the misses.

Inputs, read at run time (nothing game-derived is stored in the repo):
  1ST_READ: boot.bin in the content dir (the RAM image the game runs;
            postpal-main-ram.bin supplies the low-RAM exception vectors)
  overlays: the disc's data track (tools/disc/gdls.py), decompressed (tools/disc/prs.py)
  opcode model: opcode frequencies of traced code against 1ST_READ's data
            region, from --traces (default build/trace/*.satb without this
            tool's own static_*.satb)

Load slots: 1ST_READ 8C010000; 0C900000 STG*, B_*, ADV00/02/03, ADV01OBJ,
MINICART, SHOOTING, SBOARD, AL_MAIN, ADVERTISE, SUMMARY, ALERTWND; 0C920000
ADV0100/ADV0130 (with ADV01OBJ); 0CB00000 TIKAL_PROG (with ADV03); 0CB80000
EV*.PRS, AL_GARDEN00-02, AL_RACE (with AL_MAIN); 8CEB0000 MOVIE.BIN (raw).

Leaders (record PCs): function entries, branch targets, return addresses
after bsr/jsr/bsrf, resolved switch-table cases, validated pointers into
code, the tracer's 128-byte cuts of straight-line code, and the resume
points after ldc ...,sr and pref (where interrupts are taken). A pointer is
accepted only if a trial descent from it finds no invalid or privileged
opcode, does not run into known data, reads only r4-r7/r15 before writing
on its entry path, and scores at least 3 under the opcode model.

Mirrors: 1ST_READ, MOVIE.BIN and the vectors run at 8C; overlay code at 0C
unless a reference uses 8C (both are emitted when both occur); branches and
bsr inherit the caller's mirror, jsr/jmp targets take their literal's.

Trace format (as the host tracer writes): 'SATB', u32 n, n records of
{u32 pc, u32 hash = FNV-1a of the first 64 code bytes, u32 count, u8 code[256]};
static records have count 0 (the tracer's counts start at 1).
"""
import argparse
import collections
import glob
import hashlib
import math
import json
import os
import re
import struct
import sys
import time
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path[0:0] = [HERE, os.path.join(ROOT, "tools", "disc"), os.path.join(ROOT, "tools")]  # gdls, prs; localenv
import gdls  # noqa: E402
import localenv  # noqa: E402
import prs  # noqa: E402

try:
    import numpy as np
except ImportError:  # pragma: no cover
    sys.exit("sh4static.py needs numpy")

REC = 268
MAIN_BASE = 0x0C010000
MAIN_TEXT = [(0x0C010000, 0x0C1121D2), (0x0C5FAEA0, 0x0C66B3E6)]
DATA_REGION = (0x0C120000, 0x0C5F0000)  # 1ST_READ data: false-positive check and model
VBR = 0x0C00F400
M0C, M8C, MAC = 1, 2, 4
MIRROR_BASE = {M0C: 0x00000000, M8C: 0x80000000, MAC: 0xA0000000}
GROUPS = ["main", "stages", "fields", "bosses", "subgames", "menus", "chao", "events"]
EXCLUDE = {"2_DP.BIN", "SG_DPLDR.BIN", "MAIGO.BIN"}


# ---------------------------------------------------------------- opcodes
def pats_source():
    """The C source holding the opcode pattern list g_pats: sh4_optable.h (shared by sh4.c and
    idle_skip.c), or sh4.c in an older checkout (as in tools/recomp/sh4recomp.py)."""
    for name in ("sh4_optable.h", "sh4.c"):
        p = os.path.join(ROOT, "source", "core", name)
        if os.path.exists(p):
            src = open(p, encoding="utf-8").read()
            if "static const OpPat g_pats[] = {" in src:
                return src
    sys.exit("no 'static const OpPat g_pats[]' in source/core/sh4_optable.h or sh4.c")


def load_names():
    src = pats_source()
    body = src[src.index("static const OpPat g_pats[] = {"):]
    body = body[:body.index("};")]
    pats = [(int(m, 16), int(v, 16), fn) for m, v, fn in
            re.findall(r"\{\s*(0x[0-9A-Fa-f]+),\s*(0x[0-9A-Fa-f]+),\s*(\w+)\s*\}", body)]
    t = ["op_illegal"] * 65536
    for op in range(65536):
        for mask, match, fn in pats:
            if (op & mask) == match:
                t[op] = fn
                break
    return t


NAMES = load_names()
(K_NORM, K_BAD, K_BT, K_BF, K_BTS, K_BFS, K_BRA, K_BSR, K_JMP, K_JSR, K_BRAF, K_BSRF, K_RTS, K_RTE,
 K_TRAPA) = range(15)
_KMAP = {"op_illegal": K_BAD, "op_bt": K_BT, "op_bf": K_BF, "op_bts": K_BTS, "op_bfs": K_BFS,
         "op_bra": K_BRA, "op_bsr": K_BSR, "op_jmp": K_JMP, "op_jsr": K_JSR, "op_braf": K_BRAF,
         "op_bsrf": K_BSRF, "op_rts": K_RTS, "op_rte": K_RTE, "op_trapa": K_TRAPA}
KIND = bytes(_KMAP.get(n, K_NORM) for n in NAMES)
UNCOND = (K_BRA, K_JMP, K_BRAF, K_RTS, K_RTE)
DELAYED = (K_BTS, K_BFS, K_BRA, K_BSR, K_JMP, K_JSR, K_BRAF, K_BSRF, K_RTS, K_RTE)
# privileged, or never in compiled game code: a pointer candidate that reaches one is rejected
SUSPECT = {"op_ldtlb", "op_sleep", "op_trapa", "op_ldc_dbr", "op_ldcl_dbr", "op_stc_sgr", "op_stcl_sgr",
           "op_stc_dbr", "op_stcl_dbr", "op_ldc_vbr", "op_macl", "op_macw", "op_ldc_bank", "op_stc_bank"}
SUSP = bytes(1 if n in SUSPECT else 0 for n in NAMES)


def phys(a):
    return a & 0x1FFFFFFF


def mirror_of(v):
    top = (v >> 29) & 7
    return M8C if top == 4 else MAC if top == 5 else M0C


def s8(x):
    return x - 256 if x & 0x80 else x


def s12(x):
    return x - 4096 if x & 0x800 else x


def fnv64(b):
    h = 2166136261
    for c in b[:64]:
        h = ((h ^ c) * 16777619) & 0xFFFFFFFF
    return h


# ------------------------------------------------- register use (live-in rule)
def writes_rn(op):
    n = NAMES[op]
    if n in ("op_movb_st", "op_movw_st", "op_movl_st", "op_movl_dispst", "op_movb_r0st", "op_movw_r0st",
             "op_movl_r0st", "op_tst", "op_cmpeq", "op_cmphs", "op_cmpge", "op_cmphi", "op_cmpgt",
             "op_cmpstr", "op_cmppz", "op_cmppl", "op_jsr", "op_jmp", "op_braf", "op_bsrf", "op_pref",
             "op_cacheop", "op_movca", "op_fmov_st", "op_fmov_r0st", "op_lds_mach", "op_lds_macl",
             "op_lds_pr", "op_lds_fpul", "op_lds_fpscr", "op_ldc_sr", "op_ldc_gbr", "op_ldc_vbr",
             "op_div0s", "op_mulsw", "op_muluw", "op_mull", "op_dmulu", "op_dmuls", "op_tasb", "op_fmov",
             "op_fadd", "op_fsub", "op_fmul", "op_fdiv", "op_fcmpeq", "op_fcmpgt", "op_fmac", "op_flds",
             "op_float", "op_ftrc", "op_fneg", "op_fabs", "op_fsqrt", "op_fsrra", "op_fldi0", "op_fldi1",
             "op_fcnvsd", "op_fcnvds", "op_fipr", "op_ftrv", "op_fsca", "op_fmov_ld", "op_fmov_r0ld",
             "op_movb_r0disp_st", "op_movw_r0disp_st", "op_cmpeq_imm", "op_bt", "op_bf", "op_bts", "op_bfs",
             "op_bra", "op_bsr", "op_movb_gbrst", "op_movw_gbrst", "op_movl_gbrst", "op_tst_imm",
             "op_tstb", "op_andb", "op_xorb", "op_orb", "op_trapa", "op_nop", "op_rts", "op_rte",
             "op_clrt", "op_sett", "op_clrmac", "op_clrs", "op_sets", "op_div0u", "op_sleep", "op_ldtlb",
             "op_frchg", "op_fschg"):
        return False
    return True


R0_WRITERS = {"op_movb_r0disp_ld", "op_movw_r0disp_ld", "op_movb_gbrld", "op_movw_gbrld", "op_movl_gbrld",
              "op_mova", "op_and_imm", "op_xor_imm", "op_or_imm"}
POSTINC = {"op_movb_inc", "op_movw_inc", "op_movl_inc", "op_ldsl_mach", "op_ldsl_macl", "op_ldsl_pr",
           "op_ldsl_fpul", "op_ldsl_fpscr", "op_ldcl_sr", "op_ldcl_gbr", "op_ldcl_vbr", "op_ldcl_ssr",
           "op_ldcl_spc", "op_ldcl_dbr", "op_ldcl_bank", "op_fmov_inc"}
_RD_MN = {"op_movb_st", "op_movw_st", "op_movl_st", "op_movb_dec", "op_movw_dec", "op_movl_dec", "op_movl_dispst",
          "op_div0s", "op_tst", "op_and", "op_xor", "op_or", "op_cmpstr", "op_xtrct", "op_muluw", "op_mulsw",
          "op_cmpeq", "op_cmphs", "op_cmpge", "op_div1", "op_dmulu", "op_cmphi", "op_cmpgt", "op_sub", "op_subc",
          "op_subv", "op_add", "op_dmuls", "op_addc", "op_addv", "op_mull", "op_shad", "op_shld", "op_macw",
          "op_macl"}
_RD_MN0 = {"op_movb_r0st", "op_movw_r0st", "op_movl_r0st"}
_RD_M = {"op_movb_ld", "op_movw_ld", "op_movl_ld", "op_mov", "op_movb_inc", "op_movw_inc", "op_movl_inc",
         "op_not", "op_swapb", "op_swapw", "op_negc", "op_neg", "op_extub", "op_extuw", "op_extsb", "op_extsw",
         "op_movl_displd", "op_fmov_ld", "op_fmov_inc", "op_movb_r0disp_ld", "op_movw_r0disp_ld"}
_RD_M0 = {"op_movb_r0ld", "op_movw_r0ld", "op_movl_r0ld", "op_fmov_r0ld"}
_RD_N = {"op_shll", "op_dt", "op_shal", "op_shlr", "op_cmppz", "op_shar", "op_rotl", "op_rotcl", "op_rotr",
         "op_cmppl", "op_rotcr", "op_shll2", "op_shll8", "op_shll16", "op_shlr2", "op_shlr8", "op_shlr16",
         "op_add_imm", "op_stsl_mach", "op_stsl_macl", "op_stsl_pr", "op_stsl_fpul", "op_stsl_fpscr",
         "op_stcl_sr", "op_stcl_gbr", "op_stcl_vbr", "op_stcl_ssr", "op_stcl_spc", "op_stcl_bank", "op_stcl_sgr",
         "op_stcl_dbr", "op_ldsl_mach", "op_ldsl_macl", "op_ldsl_pr", "op_ldsl_fpul", "op_ldsl_fpscr",
         "op_ldcl_sr", "op_ldcl_gbr", "op_ldcl_vbr", "op_ldcl_ssr", "op_ldcl_spc", "op_ldcl_bank", "op_ldcl_dbr",
         "op_lds_mach", "op_lds_macl", "op_lds_pr", "op_lds_fpul", "op_lds_fpscr", "op_ldc_sr", "op_ldc_gbr",
         "op_ldc_vbr", "op_ldc_ssr", "op_ldc_spc", "op_ldc_bank", "op_ldc_dbr", "op_jsr", "op_jmp", "op_braf",
         "op_bsrf", "op_tasb", "op_pref", "op_cacheop", "op_fmov_st", "op_fmov_dec"}
_RD_N0 = {"op_movca", "op_fmov_r0st"}
_RD_0 = {"op_cmpeq_imm", "op_movb_gbrst", "op_movw_gbrst", "op_movl_gbrst", "op_tst_imm", "op_and_imm",
         "op_xor_imm", "op_or_imm", "op_tstb", "op_andb", "op_xorb", "op_orb"}
_RD_0D = {"op_movb_r0disp_st", "op_movw_r0disp_st"}


def _regs(op):
    nm = NAMES[op]
    n = (op >> 8) & 15
    m = (op >> 4) & 15
    rd = 0
    if nm in _RD_MN: rd = (1 << m) | (1 << n)
    elif nm in _RD_MN0: rd = (1 << m) | (1 << n) | 1
    elif nm in _RD_M: rd = 1 << m
    elif nm in _RD_M0: rd = (1 << m) | 1
    elif nm in _RD_N: rd = 1 << n
    elif nm in _RD_N0: rd = (1 << n) | 1
    elif nm in _RD_0: rd = 1
    elif nm in _RD_0D: rd = 1 | (1 << m)
    wr = 0
    if nm in R0_WRITERS: wr = 1
    elif nm in ("op_movb_inc", "op_movw_inc", "op_movl_inc"): wr = (1 << n) | (1 << m)
    elif nm in ("op_movb_dec", "op_movw_dec", "op_movl_dec", "op_fmov_dec") or nm.startswith("op_stsl_") \
            or nm.startswith("op_stcl_"):
        wr = 1 << n
    elif nm in POSTINC: wr = 1 << n if nm.startswith("op_ldsl_") or nm.startswith("op_ldcl_") else (1 << n) | (1 << m)
    elif KIND[op] == K_NORM and writes_rn(op) and nm not in _RD_0 and nm not in _RD_0D:
        wr = 1 << n
    if nm == "op_fmov_inc": wr = 1 << m
    if nm in ("op_movb_r0disp_st", "op_movw_r0disp_st", "op_cmpeq_imm", "op_tst_imm", "op_tstb", "op_andb",
              "op_xorb", "op_orb", "op_movb_gbrst", "op_movw_gbrst", "op_movl_gbrst"):
        wr = 0
    if nm == "op_movl_dec" and n == 15 and m >= 8:  # pushes of callee-saved registers are not reads
        rd = 1 << 15
    return rd, wr


REGUSE = [_regs(op) for op in range(65536)]
RESUME = bytes(1 if n in ("op_ldc_sr", "op_ldcl_sr", "op_pref") else 0 for n in NAMES)


# ------------------------------------------------------------------ images
class Image:
    def __init__(self, name, base, data, group, kind, seeds=(), fixed_mirror=None):
        self.name, self.base, self.data = name, phys(base), bytes(data)
        self.group, self.kind = group, kind
        self.seeds = list(seeds)          # entry values (with their mirror bits)
        self.fixed_mirror = fixed_mirror  # 1ST_READ, MOVIE, vectors: always this mirror
        self.end = self.base + len(self.data)
        self.n = len(self.data) // 2
        self.flag = bytearray(self.n)     # per halfword: 1 insn, 2 literal/table, 4 leader, 8 function entry
        self.phase = bytearray(self.n)
        self.mir = bytearray(self.n)      # mirrors reaching the instruction
        self.owner = {}                   # function entry -> None (set of entries)
        self.own_of = np.zeros(self.n, dtype=np.uint32)  # function entry (phys) that first reached it

    def has(self, a):
        return self.base <= a < self.end - 1

    def h(self, a):
        o = a - self.base
        return self.data[o] | (self.data[o + 1] << 8)

    def w(self, a):
        o = a - self.base
        if o < 0 or o + 4 > len(self.data):
            return None
        return struct.unpack_from("<I", self.data, o)[0]

    def code_at(self, a, pad):
        o = a - self.base
        b = self.data[o:o + 256]
        if len(b) < 256:
            b += pad[:256 - len(b)] if pad else b"\0" * (256 - len(b))
            b = b.ljust(256, b"\0")
        return b


class World:
    def __init__(self, images):
        self.images = images

    def img(self, a):
        for im in self.images:
            if im.base <= a < im.end - 1:
                return im
        return None

    def w(self, a):
        im = self.img(a)
        return im.w(a) if im else None

    def h(self, a):
        im = self.img(a)
        return im.h(a) if im and a + 2 <= im.end else None


# ---------------------------------------------------------------- descent
class Analyzer:
    def __init__(self, world, own, model):
        self.world, self.own, self.model = world, own, model
        self.ext_calls = collections.Counter()  # (target phys, mirror) -> calls into images not owned
        self.cands = {}                          # pointer candidates from literals: phys -> mirror bits
        self.edges = set()                       # (from entry phys, to entry phys): calls and code references
        self.bad = self.switches = self.unres_jsr = self.unres_jmp = self.conflicts = 0
        self.rejects = collections.Counter()

    def mark_data(self, la, n):
        im = self.world.img(la)
        if im is None or im not in self.own:
            return
        for k in range(0, n, 2):
            j = (la + k - im.base) >> 1
            if 0 <= j < im.n:
                if im.flag[j] & 1:
                    self.conflicts += 1
                im.flag[j] |= 2

    def note_ptr(self, v, owner):
        p = phys(v)
        if (v >> 24) in (0x8C, 0x0C, 0xAC) and not (p & 1):
            self.cands[p] = self.cands.get(p, 0) | mirror_of(v)
            if owner is not None:
                self.edges.add((owner, p))

    def switch_targets(self, im, a, op):
        """SHC switch: mova @(table),r0; mov.w @(r0,r1),r0; braf r0; nop; table of s16
        offsets from braf+4, read until it reaches the lowest case (cases follow it)."""
        p1 = im.h(a - 2) if im.has(a - 2) else 0
        p2 = im.h(a - 4) if im.has(a - 4) else 0
        if (op & 0xF0FF) != 0x0023 or (p1 & 0xF00F) != 0x000D or (p2 & 0xFF00) != 0xC700:
            return None
        tab = (a & ~3) + (p2 & 0xFF) * 4
        base = a + 4
        out = []
        lo = im.end
        e = tab
        while e < lo and e + 2 <= im.end and len(out) < 1024:
            v = im.h(e)
            v = v - 65536 if v & 0x8000 else v
            t = base + v
            if t & 1 or not im.has(t) or t <= a:
                break
            out.append(t)
            lo = min(lo, t)
            e += 2
        if out:
            self.mark_data(tab, e - tab)
            self.switches += 1
        return out

    def run(self, entries, phase):
        """Recursive descent from (addr, is_function, mirror bits, owner entry) items."""
        w = self.world
        work = list(entries)
        while work:
            a, isf, m, owner = work.pop()
            im = w.img(a)
            if im is None or im not in self.own or a & 1:
                if im is not None and im not in self.own and isf:
                    self.ext_calls[(a, m)] += 1
                continue
            if im.fixed_mirror:
                m = im.fixed_mirror | (m & MAC)  # 1ST_READ code also runs uncached (P2) when called so
            if isf:
                owner = a
            i = (a - im.base) >> 1
            if isf:
                im.flag[i] |= 8
            im.flag[i] |= 4
            regs = {}
            delay_end = False
            while True:
                if not im.has(a):
                    break
                i = (a - im.base) >> 1
                fl = im.flag[i]
                if fl & 1:
                    if (im.mir[i] | m) == im.mir[i]:
                        break
                    im.mir[i] |= m  # known code reached with another mirror: walk it again
                elif fl & 2:
                    self.bad += 1
                    break
                else:
                    im.flag[i] |= 1
                    im.phase[i] = phase
                    im.mir[i] |= m
                    im.own_of[i] = owner if owner is not None else 0
                op = im.h(a)
                k = KIND[op]
                if k == K_BAD:
                    self.bad += 1
                    break
                if delay_end:
                    break
                nm = NAMES[op]
                rn = (op >> 8) & 15
                rm = (op >> 4) & 15
                if nm == "op_movl_pc":
                    la = (a & ~3) + 4 + (op & 0xFF) * 4
                    v = w.w(la)
                    self.mark_data(la, 4)
                    if v is not None:
                        regs[rn] = v
                        self.note_ptr(v, owner)
                    else:
                        regs.pop(rn, None)
                elif nm == "op_movw_pc":
                    la = a + 4 + (op & 0xFF) * 2
                    v = w.h(la)
                    self.mark_data(la, 2)
                    if v is not None:
                        regs[rn] = v - 65536 if v & 0x8000 else v
                    else:
                        regs.pop(rn, None)
                elif nm == "op_mova":
                    regs[0] = (a & ~3) + 4 + (op & 0xFF) * 4
                elif nm == "op_mov_imm":
                    regs[rn] = s8(op & 0xFF)
                elif nm == "op_mov":
                    if rm in regs:
                        regs[rn] = regs[rm]
                    else:
                        regs.pop(rn, None)
                elif nm == "op_add_imm":
                    if rn in regs:
                        regs[rn] = (regs[rn] + s8(op & 0xFF)) & 0xFFFFFFFF
                elif nm == "op_or":
                    if rn in regs and rm in regs:
                        regs[rn] = (regs[rn] | regs[rm]) & 0xFFFFFFFF
                    else:
                        regs.pop(rn, None)
                elif k == K_NORM:
                    if nm in R0_WRITERS:
                        regs.pop(0, None)
                    elif writes_rn(op):
                        regs.pop(rn, None)
                    if nm in POSTINC:
                        regs.pop(rm, None)
                    if nm in ("op_movw_r0ld", "op_movb_r0ld", "op_movl_r0ld"):
                        regs.pop(rn, None)
                if k == K_NORM or k == K_TRAPA:
                    a += 2
                    continue
                if k in (K_BT, K_BF, K_BTS, K_BFS):
                    work.append((a + 4 + s8(op & 0xFF) * 2, False, m, owner))
                    a += 2
                    continue
                if k == K_BRA:
                    work.append((a + 4 + s12(op & 0xFFF) * 2, False, m, owner))
                elif k == K_BSR:
                    t = a + 4 + s12(op & 0xFFF) * 2
                    work.append((t, True, m, owner))
                    work.append((a + 4, False, m, owner))
                    if owner is not None:
                        self.edges.add((owner, t))
                elif k in (K_JSR, K_BSRF):
                    v = regs.get(rn)
                    if v is not None:
                        t = phys(v) if k == K_JSR else phys(a + 4 + v)
                        tm = mirror_of(v) if k == K_JSR else m
                        work.append((t, True, tm, owner))
                        if owner is not None:
                            self.edges.add((owner, t))
                    else:
                        self.unres_jsr += 1
                    work.append((a + 4, False, m, owner))
                elif k == K_JMP:
                    v = regs.get(rn)
                    if v is not None:
                        work.append((phys(v), True, mirror_of(v), owner))
                        if owner is not None:
                            self.edges.add((owner, phys(v)))
                    else:
                        self.unres_jmp += 1
                elif k == K_BRAF:
                    tg = self.switch_targets(im, a, op)
                    if tg:
                        for t in tg:
                            work.append((t, False, m, owner))
                    elif rn in regs and regs[rn] is not None:
                        work.append((phys(a + 4 + regs[rn]), False, m, owner))
                    else:
                        self.unres_jmp += 1
                delay_end = True
                a += 2

    def trial(self, a0, limit=4000):
        """Validate a candidate function start (see the module doc). Returns (ok, n, seen, why)."""
        world, own = self.world, self.own
        ENTRY = (1 << 4) | (1 << 5) | (1 << 6) | (1 << 7) | (1 << 15)
        work = [(a0, ENTRY, True)]
        seen = set()
        n = 0

        def check(a, dm, strict):
            im = world.img(a)
            if im is None or im not in own or a & 1:
                return None, "target outside"
            i = (a - im.base) >> 1
            if im.flag[i] & 2:
                return None, "runs into data"
            op = im.h(a)
            if KIND[op] == K_BAD:
                return None, "invalid"
            if SUSP[op]:
                return None, "privileged"
            rd, wr = REGUSE[op]
            if strict and rd & ~dm & 0x7FFF:
                return None, "live-in"
            return op, dm | wr

        while work:
            a, dm, strict = work.pop()
            while True:
                im = world.img(a)
                if im is not None and im in own and not a & 1 and (im.flag[(a - im.base) >> 1] & 1 or a in seen):
                    break
                op, dm2 = check(a, dm, strict)
                if op is None:
                    return False, n, seen, dm2
                seen.add(a)
                n += 1
                if n > limit:
                    return True, n, seen, "limit"
                dm = dm2
                k = KIND[op]
                if k == K_NORM or k == K_TRAPA:
                    a += 2
                    continue
                if k in (K_BT, K_BF):
                    work.append((a + 4 + s8(op & 0xFF) * 2, dm, False))
                    strict = False
                    a += 2
                    continue
                if a + 2 in seen:
                    break
                op2, dm3 = check(a + 2, dm, strict)
                if op2 is None:
                    return False, n, seen, dm3
                if KIND[op2] != K_NORM:
                    return False, n, seen, "branch in slot"
                seen.add(a + 2)
                n += 1
                dm = dm3
                if k in (K_BTS, K_BFS):
                    work.append((a + 4 + s8(op & 0xFF) * 2, dm, False))
                    strict = False
                    a += 4
                    continue
                if k == K_BRA:
                    work.append((a + 4 + s12(op & 0xFFF) * 2, dm, strict))
                    break
                if k in (K_BSR, K_JSR, K_BSRF):
                    work.append((a + 4, (dm & ~0xFE) | 1, False))
                break
        return True, n, seen, "ok"

    def accept(self, im, a, nmin=1):
        ok, n, seen, why = self.trial(a)
        if not ok:
            self.rejects[why] += 1
            return False
        if n < nmin:
            self.rejects["short"] += 1
            return False
        sc = sum(self.model.get(NAMES[im.h(x)], 0.0) for x in seen if im.has(x))
        if sc < 3.0:
            self.rejects["score"] += 1
            return False
        return True


def data_words(im):
    n = len(im.data) & ~3
    L = np.frombuffer(im.data[:n], dtype=np.uint32)
    top = L >> 24
    m = (top == 0x8C) | (top == 0x0C) | (top == 0xAC)
    return [int(v) for v in L[m]]


def in_ranges(a, rngs):
    for lo, hi in rngs:
        if lo <= a < hi:
            return True
    return False


def text_ranges(im, gap=0x4000):
    idx = np.nonzero(np.frombuffer(bytes(im.flag), dtype=np.uint8) & 1)[0]
    if len(idx) == 0:
        return []
    addrs = im.base + 2 * idx
    rngs = [[int(addrs[0]), int(addrs[0])]]
    for a in addrs[1:]:
        a = int(a)
        if a - rngs[-1][1] <= gap:
            rngs[-1][1] = a
        else:
            rngs.append([a, a])
    return [(lo, hi + 2) for lo, hi in rngs]


def discover(an, im, seeds, extra_words, ranges):
    """Phases on one image: 1 descent from the seeds, 2 literal values, 3 every data word
    (to a fixpoint), 4 prologue-looking gap addresses, 6 the next function after a known one."""
    an.run([(phys(v), True, mirror_of(v), None) for v in seeds], 1)
    rejset = set()
    for phase in (2, 3):
        while True:
            if phase == 2:
                cand = dict(an.cands)
            else:
                cand = dict(an.cands)
                for v in data_words(im) + extra_words:
                    p = phys(v)
                    cand[p] = cand.get(p, 0) | mirror_of(v)
            new = []
            for a in sorted(cand):
                if a & 1 or not im.has(a) or not in_ranges(a, ranges):
                    continue
                i = (a - im.base) >> 1
                if im.flag[i] & 3 or a in rejset:
                    continue
                if an.accept(im, a):
                    new.append((a, True, cand[a], None))
                else:
                    rejset.add(a)
            if not new:
                break
            an.run(new, phase)
    gap_scan(an, im, ranges)
    next_func_sweep(an, im, ranges)


PROLOGUE = set()
for _op in range(65536):
    _nm = NAMES[_op]
    if _nm in ("op_movl_dec", "op_stsl_pr", "op_fmov_dec") and (_op >> 8) & 15 == 15:
        PROLOGUE.add(_op)
    elif _nm == "op_add_imm" and (_op >> 8) & 15 == 15 and _op & 0x80:
        PROLOGUE.add(_op)


def default_mirror(im, a):
    """Mirror for a speculative entry: the mirror of the code around it."""
    if im.fixed_mirror:
        return im.fixed_mirror
    i = (a - im.base) >> 1
    for d in range(1, 64):
        for j in (i - d, i + d):
            if 0 <= j < im.n and im.mir[j]:
                return im.mir[j]
    return M0C


def gap_scan(an, im, ranges, phase=4):
    """4-aligned prologue-looking addresses in gaps between known code."""
    while True:
        new = []
        for lo, hi in text_ranges(im):
            for a in range(lo & ~3, hi, 4):
                if not in_ranges(a, ranges):
                    continue
                i = (a - im.base) >> 1
                if i < 0 or i >= im.n or im.flag[i] & 3:
                    continue
                if i > 0 and im.flag[i - 1] & 1 and KIND[im.h(a - 2)] not in UNCOND and \
                        not (i > 1 and KIND[im.h(a - 4)] in UNCOND):
                    continue
                if im.h(a) not in PROLOGUE:
                    continue
                if an.accept(im, a, 4):
                    new.append((a, True, default_mirror(im, a), None))
        if not new:
            break
        an.run(new, phase)


def next_func_sweep(an, im, ranges, phase=6):
    """After a known run ending in an unconditional transfer and its slot, skip literals and
    padding (0000, 0009) and try the next halfword as a function start."""
    while True:
        new = []
        f = im.flag
        for lo, hi in text_ranges(im):
            i = (lo - im.base) >> 1
            j_end = (hi - im.base) >> 1
            while i < j_end:
                if f[i] & 1 and KIND[im.h(im.base + 2 * i)] in UNCOND and i + 1 < j_end and f[i + 1] & 1:
                    k = i + 2
                    while k < j_end and not f[k] & 1 and (f[k] & 2 or im.h(im.base + 2 * k) in (0, 9, 0x0900)):
                        k += 1
                    if k < j_end and not f[k] & 3:
                        a = im.base + 2 * k
                        if in_ranges(a, ranges) and an.accept(im, a, 2):
                            new.append((a, True, default_mirror(im, a), None))
                    i = k
                else:
                    i += 1
        if not new:
            break
        an.run(new, phase)


# ------------------------------------------------------------------ traces
def load_satb(path):
    d = open(path, "rb").read()
    if d[:4] != b"SATB":
        raise ValueError("%s: not a block trace" % path)
    n = struct.unpack_from("<I", d, 4)[0]
    for i in range(n):
        o = 8 + i * REC
        pc, h, c = struct.unpack_from("<III", d, o)
        yield pc, h, c, d[o + 12:o + REC]


class Blocks(dict):
    """{(pc, hash): [code, count]} summed over traces, with a phys-address index."""
    def index(self):
        self.idx = sorted((phys(pc), pc, h) for pc, h in self)
        self.keys_ = [x[0] for x in self.idx]

    def in_range(self, lo, hi):
        import bisect
        i = bisect.bisect_left(self.keys_, lo)
        j = bisect.bisect_left(self.keys_, hi)
        for k in range(i, j):
            _, pc, h = self.idx[k]
            yield pc, h, self[(pc, h)]


def load_traces(paths):
    out = Blocks()
    for p in paths:
        for pc, h, c, code in load_satb(p):
            k = (pc, h)
            if k in out:
                out[k][1] += c
            else:
                out[k] = [code, c]
    out.index()
    return out


def matching(im, blocks):
    """The traced blocks whose first 32 code bytes equal this image's (it was loaded)."""
    for pc, h, (code, cnt) in blocks.in_range(im.base, im.end - 2):
        o = phys(pc) - im.base
        n = min(32, len(im.data) - o)
        if im.data[o:o + n] == code[:n]:
            yield pc, h, code, cnt


def trace_sets(im, blocks):
    """Instruction addresses (phys) the traced blocks of this image cover. upper: from each
    entry through conditional branches and calls to the first unconditional transfer and its
    slot, at most 256 bytes; lower: up to the first branch of any kind. Blocks match the
    image when their first 32 code bytes equal the image's."""
    entries, upper, lower = set(), set(), set()
    for pc, h, code, cnt in matching(im, blocks):
        a0 = phys(pc)
        entries.add(pc)
        a, low, delay = a0, True, False
        while a < a0 + 256 and a + 2 <= im.end:
            k = KIND[im.h(a)]
            if k == K_BAD:
                break
            upper.add(a)
            if low:
                lower.add(a)
            if delay:
                break
            if k in UNCOND:
                delay = True
            elif k in (K_BT, K_BF):
                low = False
            elif k in (K_BTS, K_BFS, K_BSR, K_JSR, K_BSRF):
                if low:
                    lower.add(a + 2)
                low = False
            a += 2
    return entries, upper, lower


def build_model(main_im, blocks):
    """log(P(op | traced code) / P(op | 1ST_READ data region)) per handler name."""
    _, up, _ = trace_sets(main_im, blocks)
    cc = collections.Counter(NAMES[main_im.h(a)] for a in up)
    hw = np.frombuffer(main_im.data[:len(main_im.data) & ~1], dtype=np.uint16)
    a = (DATA_REGION[0] - main_im.base) // 2
    b = (DATA_REGION[1] - main_im.base) // 2
    cd = collections.Counter()
    vals, cnts = np.unique(hw[a:b], return_counts=True)
    for op, n in zip(vals, cnts):
        cd[NAMES[int(op)]] += int(n)
    tc, td = sum(cc.values()), sum(cd.values())
    names = set(NAMES)
    return {n: math.log(((cc.get(n, 0) + 0.5) / (tc + 0.5 * len(names))) /
                        ((cd.get(n, 0) + 0.5) / (td + 0.5 * len(names)))) for n in names}


# ------------------------------------------------------------------- disc
def group_of(name):
    if name.startswith("STG"):
        return "stages"
    if name in ("ADV00.PRS", "ADV02.PRS", "ADV03.PRS", "ADV01OBJ.PRS", "ADV0100.PRS", "ADV0130.PRS",
                "TIKAL_PROG.PRS"):
        return "fields"
    if name.startswith("B_"):
        return "bosses"
    if name in ("MINICART.PRS", "SHOOTING.PRS", "SBOARD.PRS"):
        return "subgames"
    if name in ("ADVERTISE.PRS", "SUMMARY.PRS", "ALERTWND.PRS"):
        return "menus"
    if name.startswith("AL_"):
        return "chao"
    if name.startswith("EV"):
        return "events"
    if name == "MOVIE.BIN":
        return "main"
    return None


def candidate_files(listing):
    """(lba, size, path) of the files that may hold code, by name (the slot list above)."""
    out = []
    for lba, size, path in listing:
        b = path.split("/")[-1].upper()
        if b in EXCLUDE or b.endswith(".DRV"):
            continue
        if b == "MOVIE.BIN":
            out.append((lba, size, path))
            continue
        if not b.endswith(".PRS"):
            continue
        if b.startswith("STG") and b[3:5].isdigit():
            out.append((lba, size, path))
        elif b.startswith("B_") or b.startswith("AL_GARDEN") or b.startswith("EV") or b in (
                "ADV00.PRS", "ADV02.PRS", "ADV03.PRS", "ADV01OBJ.PRS", "ADV0100.PRS", "ADV0130.PRS",
                "MINICART.PRS", "SHOOTING.PRS", "SBOARD.PRS", "AL_MAIN.PRS", "AL_RACE.PRS", "ADVERTISE.PRS",
                "SUMMARY.PRS", "ALERTWND.PRS", "TIKAL_PROG.PRS"):
            out.append((lba, size, path))
    return out


EXTRACT_INDEX = "extract_index.txt"  # work/files: name lba size sha1-of-the-unpacker-and-the-raw-file per cached file
# A disc file name that may become a file in work/files: ISO9660 d-characters, one dot, the code files' endings. A
# name with a folder, a drive or ".." (a crafted image) never reaches the file system.
DISC_NAME = re.compile(r"[A-Z0-9_]{1,31}\.(?:PRS|BIN)")
STATE = "static_state.json"  # work: the discovery result for 'holdout'


def extract(gdi, work):
    """The candidate code files, decompressed, in work/files (cached). A cached
    file is reused only if the disc still has it at the same LBA, with the same
    size and raw content (work/files/extract_index.txt): a --work folder made
    from another disc (a mod) is re-extracted, never analysed stale. So is one
    that another prs.py unpacked."""
    fdir = os.path.join(work, "files")
    os.makedirs(fdir, exist_ok=True)
    try:
        track = gdls.open_data_track(gdi)
        files = gdls.root_files(track)
    except (IOError, OSError, ValueError) as e:
        sys.exit("%s: %s" % (gdi, e))
    ipath = os.path.join(fdir, EXTRACT_INDEX)
    index = {}
    if os.path.exists(ipath):
        for l in open(ipath).read().splitlines():
            w = l.split()
            if len(w) == 4:
                index[w[0]] = (int(w[1]), int(w[2]), w[3])
    with open(prs.__file__, "rb") as f:
        unpacker = hashlib.sha1(f.read())
    got, changed = [], []
    real_fdir = os.path.realpath(fdir)
    for lba, size, path in candidate_files(files):
        b = path.split("/")[-1].upper()
        dst = os.path.join(fdir, b)
        if not DISC_NAME.fullmatch(b) or os.path.dirname(os.path.realpath(dst)) != real_fdir:
            print("skipped: %r is not a plain disc file name (A-Z, 0-9, _; .PRS or .BIN)" % path)
            continue
        raw = track.read(lba, size)
        h = unpacker.copy()
        h.update(raw)
        key = (lba, size, h.hexdigest())
        if not os.path.exists(dst) or index.get(b) != key:
            if os.path.exists(dst):
                changed.append(b)
            data = prs.decompress(raw) if b.endswith(".PRS") else raw
            with open(dst + ".tmp", "wb") as f:
                f.write(data)
            os.replace(dst + ".tmp", dst)
            index[b] = key
        got.append(b)
    if changed:
        print("disc or unpacker changed: re-extracting %d cached files (%s%s)" % (len(changed), ", ".join(changed[:5]),
                                                                       ", ..." if len(changed) > 5 else ""))
    with open(ipath + ".tmp", "w") as f:
        for b in sorted(index):
            f.write("%s %d %d %s\n" % ((b,) + index[b]))
    os.replace(ipath + ".tmp", ipath)
    return fdir, got


def is_code(data):
    """Enough SHC function shapes (rts, sts.l pr,@-r15, lds.l @r15+,pr) to be a program."""
    w = np.frombuffer(data[:len(data) & ~1], dtype=np.uint16)
    return int(np.count_nonzero(w == 0x000B)) >= 4 and int(np.count_nonzero(w == 0x4F22)) >= 2


def build_images(fdir, names):
    """Overlay images with their slot, seeds and companions (images loaded with them)."""
    ims = []
    rd = lambda n: open(os.path.join(fdir, n), "rb").read()
    for b in sorted(names):
        d = rd(b)
        if len(d) < 64 or d[:4] == b"PVMH" or b.startswith("B_MOT"):
            continue
        g = group_of(b)
        w0 = struct.unpack_from("<I", d, 0)[0]
        if b == "MOVIE.BIN":
            ims.append(Image(b, 0x8CEB0000, d, "main", "movie", [0x8CEB0000], M8C))
        elif b.startswith("EV"):
            if (w0 >> 16) & 0x1FFF == 0x0CB8:
                ims.append(Image(b, 0x0CB80000, d, "events", "event", [w0]))
        elif b.startswith("AL_GARDEN") or b == "AL_RACE.PRS":
            ims.append(Image(b, 0x0CB80000, d, "chao", "garden", [0x0CB80000]))
        elif b == "TIKAL_PROG.PRS":
            ims.append(Image(b, 0x0CB00000, d, "fields", "tikal", [0x0CB00000]))
        elif b in ("ADV0100.PRS", "ADV0130.PRS"):
            ims.append(Image(b, 0x0C920000, d, "fields", "adv01", [0x0C920000]))
        elif b in ("ADVERTISE.PRS", "SUMMARY.PRS", "ALERTWND.PRS"):
            hdr = []
            for i in range(0, 64, 4):
                v = struct.unpack_from("<I", d, i)[0]
                if v == 0 or (v >> 16) & 0x1FFF not in (0x0C90, 0x0C91, 0x0C92, 0x0C93):
                    break
                hdr.append(v)
            ims.append(Image(b, 0x0C900000, d, "menus", "menu", hdr or [0x0C900000]))
        elif g is not None and is_code(d):
            ims.append(Image(b, 0x0C900000, d, g, "slot", [0x0C900000]))
    return ims


COMPANION = {"ADV0100.PRS": "ADV01OBJ.PRS", "ADV0130.PRS": "ADV01OBJ.PRS", "TIKAL_PROG.PRS": "ADV03.PRS",
             "AL_GARDEN00.PRS": "AL_MAIN.PRS", "AL_GARDEN01.PRS": "AL_MAIN.PRS",
             "AL_GARDEN02.PRS": "AL_MAIN.PRS", "AL_RACE.PRS": "AL_MAIN.PRS"}


# ---------------------------------------------------------------- leaders
def leaders(im):
    """Record PCs (phys) of an image: block starts, plus the tracer's 128-byte cuts of
    straight-line code: from every block start, a new entry every 128 bytes for as long as
    execution can fall through (not-taken branches and other block starts included) to an
    unconditional transfer or a call."""
    f = im.flag
    starts = [i for i in range(im.n) if f[i] & 5 == 5]
    # resume points the tracer sees often: after ldc/ldc.l ...,sr (an unmasked interrupt is
    # taken right there) and pref (a store-queue flush to the TA)
    for i in range(1, im.n):
        if f[i] & 1 and f[i - 1] & 1 and not f[i] & 4 and RESUME[im.h(im.base + 2 * i - 2)]:
            starts.append(i)
    out = {im.base + 2 * i for i in starts}
    cut_from = {}  # halfword index -> furthest cut chain already walked from there
    for i in starts:
        j = i
        while True:
            j2 = j + 64  # 128 bytes on
            ok = True
            for x in range(j, min(j2, im.n)):
                if not f[x] & 1 or KIND[im.h(im.base + 2 * x)] in UNCOND or                         KIND[im.h(im.base + 2 * x)] in (K_BSR, K_JSR, K_BSRF):
                    ok = False
                    break
            if not ok or j2 >= im.n or not f[j2] & 1:
                break
            out.add(im.base + 2 * j2)
            if cut_from.get(j2):
                break  # the chain from here is already known
            cut_from[j2] = 1
            j = j2
    return out


def block_len(im, a, lead):
    """Instructions of the record at a: to the next leader or an unconditional transfer
    (+ its slot), at most 128."""
    n = 0
    x = a
    while n < 128 and im.has(x) and im.flag[(x - im.base) >> 1] & 1:
        if n and x in lead:
            break
        n += 1
        k = KIND[im.h(x)]
        if k in UNCOND:
            if im.has(x + 2) and im.flag[(x + 2 - im.base) >> 1] & 1:
                n += 1
            break
        x += 2
    return n


def mirrors(im, a):
    m = im.mir[(a - im.base) >> 1]
    if im.fixed_mirror:
        m = im.fixed_mirror | (m & MAC)
    m = m or M0C
    return [b for b in (M0C, M8C, MAC) if m & b]


# --------------------------------------------------------------------- run
def write_satb(path, recs):
    tmp = path + ".tmp"
    with open(tmp, "wb") as f:
        f.write(b"SATB" + struct.pack("<I", len(recs)))
        for pc, h, code in recs:
            f.write(struct.pack("<III", pc, h, 0) + code)
    os.replace(tmp, path)


def update_manifest(path, rows, kind):
    """Replace the rows of `kind` in the manifest (file,kind,group,priority,records,insns,notes)."""
    keep = []
    if os.path.exists(path):
        for line in open(path).read().splitlines()[1:]:
            if line.split(",")[1:2] != [kind]:
                keep.append(line)
    tmp = path + ".tmp"
    with open(tmp, "w", newline="\n") as f:
        f.write("file,kind,group,priority,records,insns,notes\n")
        for line in keep:
            f.write(line + "\n")
        for r in rows:
            f.write(",".join(str(x) for x in r) + "\n")
    os.replace(tmp, path)


def cmd_run(args):
    t0 = time.time()
    content = localenv.content_dir(args.content)  # --content, else SA_CONTENT, else the PC installer's
    boot = open(os.path.join(content, "boot.bin"), "rb").read()
    ram = open(os.path.join(content, "postpal-main-ram.bin"), "rb").read()
    # default: the recorded traces, not this tool's own output (static_*.satb)
    traces = args.traces or sorted(t for t in glob.glob(os.path.join(ROOT, "build", "trace", "*.satb"))
                                   if not os.path.basename(t).startswith("static_"))
    print("traces:", ", ".join(os.path.basename(t) for t in traces))
    blocks = load_traces(traces)
    os.makedirs(args.work, exist_ok=True)
    fdir, names = extract(args.gdi, args.work)
    print("disc: %d candidate code files extracted to %s (%.0f s)" % (len(names), fdir, time.time() - t0))

    main = Image("1ST_READ", 0x8C010000, boot, "main", "main", [0x8C010000, 0x8C053CA2], M8C)
    low = Image("vectors", 0x8C00F000, ram[0xF000:0x10000], "main", "vectors", [], M8C)
    model = build_model(main, blocks)
    ovl = build_images(fdir, names)
    byname = {im.name: im for im in ovl}

    # 1ST_READ and the vectors
    an = Analyzer(World([main, low]), [main, low], model)
    an.run([(VBR + o, True, M8C, None) for o in (0x100, 0x400, 0x600)], 1)
    discover(an, main, main.seeds, [], MAIN_TEXT)
    print("1ST_READ: %d insns (%.0f s)" % (sum(1 for x in main.flag if x & 1), time.time() - t0))
    stats = {"1ST_READ": an}
    # overlays, each with 1ST_READ (and its companion) loaded
    main_words = [v for v in data_words(main) if 0x0C900000 <= phys(v) < 0x0CF00000]  # into the overlay slots
    ext_main = collections.Counter()
    ext_ptr = {}
    for im in ovl:
        world = [main, low, im]
        if im.name in COMPANION and COMPANION[im.name] in byname:
            world.append(byname[COMPANION[im.name]])
        a2 = Analyzer(World(world), [im], model)
        ws = [v for v in main_words if im.has(phys(v))]
        discover(a2, im, im.seeds, ws, [(im.base, im.end)])
        for (t, m), c in a2.ext_calls.items():
            if main.has(t):
                ext_main[(t, m)] += c
        for v in data_words(im):
            if main.has(phys(v)) and not v & 1:
                ext_ptr[phys(v)] = M8C
        stats[im.name] = a2
    # calls and data pointers from the overlays into 1ST_READ
    an.run([(t, True, m, None) for (t, m) in ext_main if not main.flag[(t - main.base) >> 1] & 1], 5)
    acc = [(t, True, M8C, None) for t in sorted(ext_ptr) if in_ranges(t, MAIN_TEXT) and
           not main.flag[(t - main.base) >> 1] & 3 and an.accept(main, t)]
    an.run(acc, 5)
    gap_scan(an, main, MAIN_TEXT, 5)
    next_func_sweep(an, main, MAIN_TEXT, 5)
    print("discovery done (%.0f s)" % (time.time() - t0))

    images = [main, low] + ovl
    # plain data: the per-halfword flag and mirror bytes zlib-compressed and hex-encoded (74 MB raw, under 1 MB so)
    zhex = lambda b: zlib.compress(bytes(b), 6).hex()
    state = {"format": "sh4static-state-1",
             "images": [[im.name, im.base, im.group, im.kind, zhex(im.flag), zhex(im.mir), im.fixed_mirror,
                         len(im.data)] for im in images], "files": fdir, "content": content}
    with open(os.path.join(args.work, STATE + ".tmp"), "w", encoding="utf-8") as f:
        json.dump(state, f)
    os.replace(os.path.join(args.work, STATE + ".tmp"), os.path.join(args.work, STATE))

    # records, verification (a) and (c)
    report = []
    rp = lambda s="": (print(s), report.append(s))
    traced_keys = set(blocks)
    group_recs = collections.defaultdict(list)
    group_stat = collections.defaultdict(collections.Counter)
    va = collections.Counter()
    va_miss = collections.defaultdict(list)
    func_traced = set()
    all_edges = set()
    for nm, a in stats.items():
        all_edges |= {(x, y) for x, y in a.edges}
    seeds_of = {}
    for im in images:
        lead = leaders(im)
        pad = ram[(im.end & 0xFFFFFF):(im.end & 0xFFFFFF) + 256] if im.fixed_mirror else b""
        ent, up, lo = trace_sets(im, blocks)
        for x in up:
            if im.flag[(x - im.base) >> 1] & 1:
                func_traced.add(int(im.own_of[(x - im.base) >> 1]))
        # (a): every traced entry of this image has a record with the same bytes and hash
        statics = {}
        for a in lead:
            h = fnv64(im.code_at(a, pad))
            for m in mirrors(im, a):
                statics[MIRROR_BASE[m] | a] = h
        for pc, h, code, cnt in matching(im, blocks):
            a = phys(pc)
            i = (a - im.base) >> 1
            if statics.get(pc) == h:
                k = "ok"
            elif pc in statics:
                k = "bytes differ (image end or patched)"
            elif a in lead:
                k = "other mirror"
            elif im.flag[i] & 1:
                k = "mid-block entry"
            else:
                k = "not found"
            va[k] += 1
            if k != "ok":
                va_miss[k].append((im.name, pc))
        n_ins = sum(1 for x in im.flag if x & 1)
        st = group_stat[im.group]
        st["images"] += 1
        st["bytes"] += len(im.data)
        st["static_insns"] += n_ins
        st["traced_insns"] += len([x for x in up if im.flag[(x - im.base) >> 1] & 1])
        for a in sorted(lead):
            code = im.code_at(a, pad)
            h = fnv64(code)
            ln = block_len(im, a, lead)
            for m in mirrors(im, a):
                pc = MIRROR_BASE[m] | a
                st["records_all"] += 1
                st["insns_all"] += ln
                if (pc, h) in traced_keys:
                    continue
                st["records"] += 1
                st["insns"] += ln
                group_recs[im.group].append((im, a, pc, h, code, int(im.own_of[(a - im.base) >> 1])))
        seeds_of[im.name] = [phys(v) for v in im.seeds]

    # call-graph distance from traced code (undirected; overlay entries hang off the loader)
    adj = collections.defaultdict(set)
    for x, y in all_edges:
        adj[x].add(y)
        adj[y].add(x)
    LOADER = -1
    for nm, ss in seeds_of.items():
        for s in ss:
            adj[LOADER].add(s)
            adj[s].add(LOADER)
    dist = {}
    q = collections.deque()
    for f in func_traced:
        if f:
            dist[f] = 0
            q.append(f)
    dist[LOADER] = 0
    q.append(LOADER)
    while q:
        x = q.popleft()
        for y in adj[x]:
            if y not in dist:
                dist[y] = dist[x] + 1
                q.append(y)

    rows = []
    rp("static discovery: %d images, %.0f s" % (len(images), time.time() - t0))
    rp("verify (a), traced records of covered images: " + ", ".join("%s %d" % kv for kv in sorted(va.items())))
    for k in ("other mirror", "not found", "mid-block entry", "bytes differ (image end or patched)"):
        lst = va_miss[k]
        if lst:
            pcs = sorted(set(lst))
            c = collections.Counter(n for n, _ in pcs)
            rp("  %s: %d records at %d PCs (%s); first: %s" % (
                k, len(lst), len(pcs), ", ".join("%s %d" % kv for kv in c.most_common(6)),
                " ".join("%08X" % pc for _, pc in pcs[:16])))
    fp = sum(1 for i in range((DATA_REGION[0] - main.base) >> 1, (DATA_REGION[1] - main.base) >> 1)
             if main.flag[i] & 1)
    fpl = sum(1 for i in range((DATA_REGION[0] - main.base) >> 1, (DATA_REGION[1] - main.base) >> 1)
              if main.flag[i] & 4)
    rp("verify (c), 1ST_READ data region %08X-%08X: %d static insns, %d leaders" % (
        DATA_REGION[0] | 0x80000000, DATA_REGION[1] | 0x80000000, fp, fpl))
    rp("rejections (1ST_READ): " + ", ".join("%s %d" % kv for kv in an.rejects.most_common()))
    rp("| group | images | MB | static insns | traced insns | records (all) | records new | insns new |"
       " est. threaded MB (17 B/insn) |")
    os.makedirs(args.out, exist_ok=True)
    for pri, g in enumerate(GROUPS, 1):
        recs = group_recs.get(g, [])
        recs.sort(key=lambda r: (dist.get(r[5], 999), r[0].name, r[1], r[2]))
        path = os.path.join(args.out, "static_%s.satb" % g)
        write_satb(path, [(pc, h, code) for _, _, pc, h, code, _ in recs])
        st = group_stat[g]
        mb = st["insns"] * 17 / 1e6
        rp("| %s | %d | %.1f | %d | %d | %d | %d | %d | %.2f |" % (
            g, st["images"], st["bytes"] / 1e6, st["static_insns"], st["traced_insns"], st["records_all"],
            st["records"], st["insns"], mb))
        near = sum(1 for r in recs if dist.get(r[5], 999) <= 2)
        rows.append(("static_%s.satb" % g, "static", g, pri, st["records"], st["insns"],
                     "%d images; est %.2f MB threaded at 17 B/insn; records not in --traces; %d within 2 calls of"
                     " traced code" % (st["images"], mb, near)))
    if args.manifest:
        update_manifest(args.manifest, rows, "static")
    with open(os.path.join(args.work, "report.txt"), "w") as f:
        f.write("\n".join(report) + "\n")
    print("done (%.0f s)" % (time.time() - t0))


def load_state(work):
    """The result 'run' left in WORK (plain JSON, checked: image names are plain, the bytes fields decode)."""
    p = os.path.join(work, STATE)
    if not os.path.exists(p):
        old = " (its state.pkl is an older tool's: not read; run 'run' again)" if os.path.exists(
            os.path.join(work, "state.pkl")) else ""
        sys.exit("%s: no %s: run 'sh4static.py run --work %s' first%s" % (work, STATE, work, old))
    with open(p, encoding="utf-8") as f:
        st = json.load(f)
    if st.get("format") != "sh4static-state-1":
        sys.exit("%s: not a state of this tool" % p)
    images = []
    for name, base, group, kind, flag, mir, fixed, size in st["images"]:
        if name not in ("1ST_READ", "vectors") and not DISC_NAME.fullmatch(name):
            sys.exit("%s: image name %r is not a plain disc file name" % (p, name))
        images.append((name, int(base), str(group), str(kind), zlib.decompress(bytes.fromhex(flag)),
                       zlib.decompress(bytes.fromhex(mir)), fixed, int(size)))
    st["images"] = images
    return st


def cmd_holdout(args):
    st = load_state(args.work)
    base = load_traces(args.base)
    new = load_traces(args.new)
    tot = collections.Counter()
    rows = []
    misses = []
    for name, b, g, kind, flag, mir, fixed, size in st["images"]:
        if name == "1ST_READ":
            data = open(os.path.join(st["content"], "boot.bin"), "rb").read()
        elif name == "vectors":
            data = open(os.path.join(st["content"], "postpal-main-ram.bin"), "rb").read()[0xF000:0x10000]
        else:
            data = open(os.path.join(st["files"], name), "rb").read()
        im = Image(name, b, data, g, kind)
        im.flag = bytearray(flag)
        _, up_n, lo_n = trace_sets(im, new)
        if not up_n:
            continue
        _, up_b, lo_b = trace_sets(im, base)
        stat = {im.base + 2 * i for i in range(im.n) if im.flag[i] & 1}
        nl, nu = lo_n - lo_b, up_n - up_b
        r = (name, g, len(nl), len(nl & stat), len(nu), len(nu & stat))
        rows.append(r)
        for k, v in zip(("lower", "lower_found", "upper", "upper_found"), r[2:]):
            tot[k] += v
        misses += [(name, a) for a in sorted(nl - stat)]
    print("hold-out: instructions in --new traces and not in --base traces, found by static discovery")
    print("| image | group | new (executed) | found | new (to block end) | found |")
    for r in sorted(rows, key=lambda x: -x[2]):
        if r[2] or r[4]:
            print("| %s | %s | %d | %.2f%% | %d | %.2f%% |" % (r[0], r[1], r[2], 100.0 * r[3] / max(1, r[2]), r[4],
                                                           100.0 * r[5] / max(1, r[4])))
    print("total: executed %d, found %.3f%%; to block end %d, found %.3f%%" % (
        tot["lower"], 100.0 * tot["lower_found"] / max(1, tot["lower"]), tot["upper"],
        100.0 * tot["upper_found"] / max(1, tot["upper"])))
    c = collections.Counter(n for n, _ in misses)
    print("misses (executed): %d: %s" % (len(misses), ", ".join("%s %d" % kv for kv in c.most_common(12))))
    runs, prev = [], None
    for n, a in misses:
        if prev and prev[0] == n and a == prev[2] + 2:
            prev[2] = a
        else:
            prev = [n, a, a]
            runs.append(prev)
    for n, a, b in runs[:args.list]:
        print("  %s %08X-%08X (%d insns)" % (n, a, b + 2, (b - a) // 2 + 1))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("run")
    r.add_argument("--work", required=True)
    r.add_argument("--out", required=True)
    r.add_argument("--traces", nargs="*")
    r.add_argument("--content")
    r.add_argument("--gdi", required=True)
    r.add_argument("--manifest")
    h = sub.add_parser("holdout")
    h.add_argument("--work", required=True)
    h.add_argument("--base", nargs="+", required=True)
    h.add_argument("--new", nargs="+", required=True)
    h.add_argument("--list", type=int, default=40)
    a = ap.parse_args()
    if a.cmd == "run":
        cmd_run(a)
    else:
        cmd_holdout(a)


if __name__ == "__main__":
    main()

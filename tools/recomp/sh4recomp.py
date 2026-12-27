#!/usr/bin/env python3
"""SH-4 block recompiler: turns a block trace (SA_TRACE_BLOCKS) into C.

usage: sh4recomp.py <trace.satb> [more.satb ...] [--min-count N] [--out source/recomp]
                    [--hot-min H] [--klib-min K] [--pieces 8 --piece-min M]
                    [--manifest manifest.csv] [--budget-kb N] [--report-dir build]
                    [--check-fold] [--funcs FILE] [--tier-rules FILE]
       sh4recomp.py --whole LIST --out source/recomp_fast   (whole functions: tools/recomp/sh4gen_whole.py)

--funcs FILE adds the function tier (tools/recomp/sh4gen_func.py): the functions the
list names (tools/recomp/sh4func_prof.py makes it from a block profile), each as one
C function per entry, in recomp_fblocks_NN.c and the table recomp_funcs.c.
Every other output file is the same as without it.

--tier-rules FILE (the fast set only: needs --untimed and an explicit --out) gives
v2 code to traced blocks below --hot-min by a count per trace group and address
range, and to single blocks named by their key (a pin); see load_tier_rules and
docs/design/threaded-tier.md "Tier rules". Without it nothing below changes.

Tiers: a block whose trace count reaches --hot-min (default 10000) gets the
fast v2 code (tools/recomp/sh4gen_v2.py: registers in locals, FPU-mode copies,
pieces); every other traced block (count >= --min-count) and every static
record (count 0, from static discovery) gets the compact threaded code
(tools/recomp/sh4gen_thr.py). --hot-min 0 makes every traced block v2 (the
generator before the threaded tier). Static records are added group by group
in manifest priority order while the estimated ARM size of the whole
generated set stays within --budget-kb; see docs/design/threaded-tier.md "Threaded tier".
(--v2 is still accepted: v2 is the only generator now; the v1 one and the
function-level --regions code are gone.)

Output: the files are written into <out>.new and replace the old set in
<out> only once recomp_table.c has been written, so an interrupted or failed
run leaves the previous tables in place (a build would otherwise fall back
to no tables at all without a word).

Constant FPU operations: a v2 block whose FPU operands are compile-time
constants (fldi0/fldi1, float of a known integer, copies) would be folded
by the C compiler in round-to-nearest, while the guest runs in round-to-zero.
Where the two results differ, the block gets an opaque barrier on an input
(sh4gen_v2.py) and the count is printed as "fpu-const: N inexact constant
ops". --check-fold only reports them (every site) and writes nothing.

Every traced block becomes a C function that calls the interpreter's own
handlers (source/core/sh4_ops.h) with constant opcodes, so the compiler inlines
and specialises each instruction. Semantics are those of the interpreter,
which keeps the recompiled build bit-identical to it:

  * an instruction that sets c->irq_dirty ends the block right after it
    (the interpreter checks for interrupts after every instruction);
  * a block only runs if it fits in the remaining time slice (the dispatcher
    checks), so scanline timing is unchanged;
  * branches are emitted inline with their delay slots, exactly as exec_slot
    would run them, including the idle-loop check on backward branches.

Blocks are verified at run time against a hash of their code bytes whenever
their page was written (see source/core/recomp.c), so overlays are safe.
"""
import bisect
import csv
import os
import re
import shutil
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
MAX_INSNS = 48
FILE_BYTES = 1500000
# Written as SH4GEN_ABI into every block file; source/core/sh4_ops.h refuses
# to build a file whose value differs from its SH4_OPS_ABI. Bump both when
# blocks generated before a change would compute something different (a
# template in sh4gen_v2.py or an inline helper in sh4_ops.h changed). 2: fsca
# reads the integer-built table instead of libm sin/cos. 3: the interrupt flag,
# the store counter, the code-watch generation and the idle detector are Sh4
# fields (c->irq_dirty, c->mem_stores, c->code_gen, c->idle_*), not globals.
ABI = 3
# Written as SH4THR_ABI into threaded files; source/core/recomp_thr.h checks
# it against RECOMP_THR_ABI (bump both when an exit helper changes).
THR_ABI = 3
# The untimed set (--untimed) writes these with sh4gen_v2.UT_BIT set; sh4_ops.h, recomp_thr.h and recomp_func.h
# expect the bit exactly when the build has -DSA_FAST_UNTIMED, so the two sets never mix in one build.
# The step hash's E points (source/core/fast/stephash.h): no untimed block covers them (the lookup or the interpreter
# reaches them while the step hash is on).
STEPHASH_ENTRIES = (0x8C051790, 0x8C0517F6)

# Size model of the generated ARM code (devkitARM, the Makefile's -O3), in
# bytes; calibrated on compiled objects (docs/design/threaded-tier.md "Threaded tier").
# Threaded block: per block, per exit (tail call of an exit helper), per
# library call, per kx or kpc call, per interrupt test that leaves / that
# continues; plus its 16-byte table entry (the only cost of a block whose
# code another block already has).
# Fit to today's 35,150 blocks compiled all-threaded (25,839 functions,
# 2,092,004 bytes; 10,680 library routines, 1,013,812 bytes).
EST_THR = {"block": -8.2, "exit": 24.1, "call": 4.0, "kx": 12.0, "kpc": 12.0, "leave": 20.0, "check": 36.1, "table": 16.0}
EST_KLIB = 95.0      # bytes per dedicated library routine
EST_DIR = 4 * ((16 << 20) // 64 + 1)   # g_recomp_dir
EST_V2_C = 0.757     # v2: ARM bytes per byte of function body (main's 52,254 blocks: 37,790,764 bytes)

# Static discovery groups (docs/COVERAGE.md): priority when a static trace is
# not in the manifest, by the <group> of static_<group>.satb.
GROUP_PRIO = {"main": 1, "stages": 2, "fields": 3, "bosses": 4, "subgames": 5, "menus": 6, "chao": 7, "events": 8}


def pats_source():
    """The C source holding the opcode pattern list g_pats: sh4_optable.h (shared by sh4.c and
    idle_skip.c), or sh4.c in a checkout from before that file existed."""
    for name in ("sh4_optable.h", "sh4.c"):
        p = os.path.join(ROOT, "source", "core", name)
        if os.path.exists(p):
            src = open(p, encoding="utf-8").read()
            if "static const OpPat g_pats[] = {" in src:
                return src
    sys.exit("no 'static const OpPat g_pats[]' in source/core/sh4_optable.h or sh4.c")


def load_patterns():
    src = pats_source()
    body = src[src.index("static const OpPat g_pats[] = {"):]
    body = body[:body.index("};")]
    pats = [(int(m, 16), int(v, 16), fn) for m, v, fn in re.findall(r"\{\s*(0x[0-9A-Fa-f]+),\s*(0x[0-9A-Fa-f]+),\s*(\w+)\s*\}", body)]
    table = ["op_illegal"] * 65536
    for op in range(65536):
        for mask, match, fn in pats:
            if (op & mask) == match:
                table[op] = fn
                break
    return table


# Calls that cannot set c->irq_dirty (pure helpers and loads).
SAFE_CALLS = {"mem_read8", "mem_read16", "mem_read32", "FR", "FR_SET", "DR", "DR_SET", "u2f", "f2u", "u2d", "d2u",
              "sqrtf", "sqrt", "sin", "cos", "fabsf", "fabs", "floorf", "truncf", "memcpy", "T_SET", "disp12",
              "bank_reg", "sizeof", "if", "for", "while", "switch", "return", "fsca", "isnan", "isinf",
              "FCANON", "fcanon", "ftrc_val", "fpair"}


def load_irq_handlers():
    """Handlers whose body may set c->irq_dirty: stores (hardware registers),
    SR/FPSCR writes, store-queue flushes, or any call we do not know.
    Census hooks (CS(...)) are left out: they are no-ops in generated code."""
    from sh4gen_v2 import strip_census
    src = open(os.path.join(ROOT, "source", "core", "sh4_ops.h"), encoding="utf-8").read()
    risky = set()
    for m in re.finditer(r"static inline (?:__attribute__\(\(always_inline\)\) )?\w+ (op_\w+)\(Sh4 \*c, u16 op\) \{", src):
        name = m.group(1)
        i = m.end()
        depth = 1
        j = i
        while depth and j < len(src):
            if src[j] == "{": depth += 1
            elif src[j] == "}": depth -= 1
            j += 1
        body = strip_census(src[i:j])
        calls = set(re.findall(r"\b([A-Za-z_]\w*)\s*\(", body))
        if any(k in body for k in ("mem_write", "sh4_set_sr", "sh4_set_fpscr", "irq_dirty", "mem_sq_flush", "exec_slot")):
            risky.add(name)
        elif calls - SAFE_CALLS - {name}:
            unknown = {x for x in calls - SAFE_CALLS if not x.startswith("op_") and x not in ("idle_check", "idle_state")}
            if unknown:
                risky.add(name)
    return risky


def handler_bodies():
    from sh4gen_v2 import strip_census
    src = open(os.path.join(ROOT, "source", "core", "sh4_ops.h"), encoding="utf-8").read()
    out = {}
    for m in re.finditer(r"static inline (?:__attribute__\(\(always_inline\)\) )?\w+ (op_\w+)\(Sh4 \*c, u16 op\) \{", src):
        i = m.end()
        depth = 1
        j = i
        while depth and j < len(src):
            if src[j] == "{": depth += 1
            elif src[j] == "}": depth -= 1
            j += 1
        out[m.group(1)] = strip_census(src[i:j])
    return out


# Calls of a handler body that cannot set c->irq_dirty in fast mode (the untimed set, sh4gen_v2.Untimed): the
# stores, the store-queue flush and FPSCR writes (fast mode: a store never sets the flag; sh4_set_fpscr never does).
UT_SAFE_CALLS = {"mem_write8", "mem_write16", "mem_write32", "mem_write8c", "mem_write16c", "mem_write32c",
                 "sh4_write8", "sh4_write16", "sh4_write32", "push32", "pop32", "mem_sq_flush", "sh4_set_fpscr",
                 "swap_gpr_bank", "idle_check", "idle_state"}


def load_irq_handlers_ut():
    """The untimed set's interrupt points (sh4gen_v2.Untimed.irq): handlers whose body may set c->irq_dirty in
    fast mode: an SR write (sh4_set_sr: the unmask points), sh4_stop, a direct write of the flag, exec_slot, or a
    call this list does not know."""
    out = set()
    for name, body in handler_bodies().items():
        if re.search(r"sh4_set_sr|irq_dirty|sh4_stop|exec_slot", body):
            out.add(name)
            continue
        calls = set(re.findall(r"\b([A-Za-z_]\w*)\s*\(", body)) - SAFE_CALLS - UT_SAFE_CALLS - {name}
        if {x for x in calls if not x.startswith("op_")}:
            out.add(name)
    return out


def load_trace(path):
    data = open(path, "rb").read()
    assert data[:4] == b"SATB", path
    n = struct.unpack_from("<I", data, 4)[0]
    out = []
    rec = 12 + 256
    for i in range(n):
        pc, h, count = struct.unpack_from("<III", data, 8 + i * rec)
        code = data[8 + i * rec + 12: 8 + (i + 1) * rec]
        out.append((pc, h, count, code))
    return out


DELAYED = {"op_bfs", "op_bts", "op_bra", "op_bsr", "op_braf", "op_bsrf", "op_jmp", "op_jsr", "op_rts"}
COND = {"op_bf", "op_bt"}
SPECIAL_END = {"op_rte", "op_trapa", "op_sleep", "op_illegal"}
IRQ_HANDLERS = set()
NEEDS_CURPC = {"op_movw_pc", "op_movl_pc", "op_mova"}


def fnv(b):
    h = 2166136261
    for x in b:
        h = ((h ^ x) * 16777619) & 0xFFFFFFFF
    return h


def s8(x):
    return x - 256 if x & 0x80 else x


def disp12(op):
    d = op & 0xFFF
    return d - 0x1000 if d & 0x800 else d


def load_manifest(path):
    """basename -> (group, priority) from a manifest.csv (file,kind,group,priority,...)."""
    out = {}
    with open(path, newline="", encoding="utf-8") as f:
        for row in csv.DictReader(f):
            try:
                out[os.path.basename(row["file"])] = (row.get("group") or "", int(row.get("priority") or 99), row.get("kind") or "")
            except (KeyError, ValueError):
                continue
    return out


def trace_group(path, manifest):
    b = os.path.basename(path)
    if b in manifest:
        return manifest[b][0] or os.path.splitext(b)[0], manifest[b][1]
    g = os.path.splitext(b)[0]
    if g.startswith("static_"):
        g = g[len("static_"):]
    return g, GROUP_PRIO.get(g.split("_")[0], 99)


def thr_estimate(body):
    """Estimated ARM bytes of a threaded block (EST_THR), table entry included."""
    e = EST_THR
    nleave = body.count("cx_irqx")
    return (e["block"] + e["table"] + e["exit"] * (body.count("THR_TAIL") - nleave) + e["call"] * body.count("= k_")
            + e["kx"] * body.count("= kx(") + e["kpc"] * body.count("= kpc(")
            + e["leave"] * nleave + e["check"] * body.count("cx_irqt"))


# --tier-rules: with a rules file, links target v2 blocks in these physical ranges only (1ST_READ and the libraries,
# code no overlay replaces): a target in overlay space that verifies at boot and is replaced when a stage loads would
# turn every link off for the rest of that stage (source/core/recomp.c "Direct links").
LINK_REGIONS = ((0x0C010000, 0x0C1FFFFF), (0x0C5F0000, 0x0C6FFFFF))


def in_link_regions(pc):
    a = pc & 0x1FFFFFFF
    return any(lo <= a <= hi for lo, hi in LINK_REGIONS)


def region_name(pc):
    """The tier rules' report regions, by physical address."""
    a = pc & 0x1FFFFFFF
    if 0x0C010000 <= a <= 0x0C1FFFFF:
        return "1ST_READ"
    if 0x0C5F0000 <= a <= 0x0C6FFFFF:
        return "libraries"
    if 0x0C900000 <= a <= 0x0CBFFFFF:
        return "overlay"
    if 0x0CC00000 <= a <= 0x0CFFFFFF:
        return "above-0CC0"
    return "other"


def load_tier_rules(path):
    """A tier rules file (--tier-rules): one line each, '#' starts a comment.

      cap <KB>               once, optional: stop before anything is written when the units the
                             rules promote are estimated above this many KB of v2 code
      <group> <range> <min>  a count rule. group: a dynamic trace's manifest group (its file name
                             without .satb when it has no row), or * for all traces together;
                             range: LO-HI, eight hex digits each end, both ends included, compared as
                             physical addresses (pc & 0x1FFFFFFF) and both in main RAM (0C000000-0CFFFFFF
                             after the mask), or * for every address; min: 1 or more. It holds for
                             a traced block that starts in the range when a chain reaching it has
                             that count in the group's traces (the --hot-min arithmetic per group:
                             the entry's count plus the counts of the chains that fall into it)
      pin <PC> <HASH> <BYTES>  the one block with this key (a table row's pc, hash and bytes, hex hex
                             decimal), traced or static; it gets the FPU-mode copy. PC: eight hex
                             digits, even, in main RAM; HASH: eight hex digits; BYTES: even, 2 or more

    A line that cannot name a block or a range in main RAM stops the run (a pin script's systematic error must
    not look like keys a new trace moved). Returns (count rules [(group or None, lo, hi, min, text)],
    pins {key: line}, cap KB or None)."""
    hex8 = re.compile(r"[0-9A-Fa-f]{8}\Z")
    dec = re.compile(r"[0-9]+\Z")         # plain ASCII digits (int() would take 40_000, +5 and other scripts' digits)

    def in_ram(a):
        return 0x0C000000 <= (a & 0x1FFFFFFF) <= 0x0CFFFFFF

    rules, pins, cap = [], {}, None
    try:
        # utf-8-sig: a byte-order mark before the first line is no part of it
        lines = open(path, encoding="utf-8-sig").read().split("\n")
    except UnicodeDecodeError as e:
        sys.exit("%s: not UTF-8 text (%s)" % (path, e))
    for ln, line in enumerate(lines, 1):
        if "﻿" in line or "\0" in line:
            sys.exit("%s:%d: bad tier rule (a byte-order mark or a NUL inside the file): %r" % (path, ln, line.strip()))
        p = line.split("#")[0].split()
        if not p:
            continue
        try:
            if p[0] == "cap":
                if len(p) != 2 or cap is not None or not dec.match(p[1]):
                    raise ValueError
                cap = int(p[1])
                if cap < 0:
                    raise ValueError
                continue
            if p[0] == "pin":
                if len(p) != 4 or not hex8.match(p[1]) or not hex8.match(p[2]) or not dec.match(p[3]):
                    raise ValueError
                key = (int(p[1], 16), int(p[2], 16), int(p[3]))
                if not in_ram(key[0]) or key[0] & 1 or key[2] < 2 or key[2] & 1:
                    raise ValueError
                if key in pins:
                    sys.exit("%s:%d: pin %s repeats line %d" % (path, ln, " ".join(p[1:]), pins[key]))
                pins[key] = ln
                continue
            if len(p) != 3:
                raise ValueError
            if p[1] == "*":
                lo, hi = 0, 0x1FFFFFFF
            else:
                ends = p[1].split("-")
                if len(ends) != 2 or not all(hex8.match(x) for x in ends):
                    raise ValueError
                lo, hi = [int(x, 16) & 0x1FFFFFFF for x in ends]
                if not (in_ram(lo) and in_ram(hi)):
                    raise ValueError
            if not dec.match(p[2]):
                raise ValueError
            mn = int(p[2])
            if lo > hi or mn < 1:
                raise ValueError
        except ValueError:
            sys.exit("%s:%d: bad tier rule: %s" % (path, ln, line.strip()))
        rules.append((None if p[0] == "*" else p[0], lo, hi, mn, " ".join(p)))
    return rules, pins, cap


def install_set(new_dir, out_dir):
    """Move the generated set from new_dir into out_dir, replacing the old
    recomp_*.c there (other files, such as README.md and arm7_static.inc,
    stay). Each file is replaced in one rename and recomp_table.c goes last:
    a run stopped in between leaves block files whose names (code hashes)
    the table lacks or misses, which fails the link rather than building
    without tables. Stale files of the old set are removed after the table,
    its whole functions too (sh4gen_whole.py; the marks for the blocks with
    them): they were made for that set and are made again for this one."""
    os.makedirs(out_dir, exist_ok=True)
    new = sorted(f for f in os.listdir(new_dir) if f.startswith("recomp_") and f.endswith(".c"))
    if "recomp_table.c" not in new:
        sys.exit("%s has no recomp_table.c: the old set in %s is kept" % (new_dir, out_dir))
    new.remove("recomp_table.c")
    for f in new + ["recomp_table.c"]:
        os.replace(os.path.join(new_dir, f), os.path.join(out_dir, f))
    keep = set(new) | {"recomp_table.c"}
    for f in os.listdir(out_dir):
        if (f.startswith("recomp_") and f.endswith(".c") and f not in keep) or f == "recomp_whole_marks.h":
            os.remove(os.path.join(out_dir, f))
    shutil.rmtree(new_dir)


def main():
    args = sys.argv[1:]
    if "--whole" in args:   # whole functions beside a finished fast set: nothing below runs (tools/recomp/sh4gen_whole.py)
        import sh4gen_whole
        return sh4gen_whole.main(args)
    min_count = 1
    fpu_min = 2000   # v2: blocks run at least this often get an FPU-mode-specialised copy
    check_fold = False  # only report the constant FPU operations (sh4gen_v2.py), write nothing
    hot_min = 10000  # v2 tier from this trace count on, threaded below (0: every traced block v2)
    all_thr = False
    klib_min = 4     # threaded: opcodes used this often (or by any traced block) get a library routine
    budget_kb = None
    manifest = {}
    report_dir = os.path.join(ROOT, "build")
    check_shapes = False
    funcs_path = None   # --funcs: the function tier's list (tools/recomp/sh4gen_func.py, tools/recomp/sh4func_prof.py)
    # v2: blocks whose entry count x length reaches piece_min also get piece
    # variants of piece_insns instructions, run only when the whole block does
    # not fit what is left of the time slice (recomp_lookup_fit, recomp.c)
    piece_insns = 0
    piece_min = 1000000
    out_dir = os.path.join(ROOT, "source", "recomp")
    untimed = False     # --untimed: the untimed set (F2, sh4gen_v2.Untimed)
    ut_slices = False   # --slices (with --untimed): keep the slice accounting (Untimed.slices; budget yields)
    sync_def = os.path.join(ROOT, "source", "core", "fast", "fast_sync.def")   # --sync-def: its sync table
    links_on = False    # --links (with --untimed --slices): direct links between v2 blocks (sh4gen_v2.Links)
    tskip_on = False    # --tskip (with --links): a link skips the T store when the target kills T
    nolink_path = None  # --nolink FILE: PCs (hex, one per line, # comments) that no exit may link to
    clinks_on = False   # --clinks (with --links): call links, jsr/jmp @Rn through a literal word (sh4gen_v2.CallLinks)
    rlinks_on = True    # with --links: return links (sh4gen_v2.RLinks); --no-rlinks: none
    rules_path = None   # --tier-rules FILE: count rules and pins that give v2 code below --hot-min (load_tier_rules)
    out_given = False
    traces = []
    i = 0
    while i < len(args):
        if args[i] == "--min-count":
            min_count = int(args[i + 1]); i += 2
        elif args[i] == "--fpu-spec-min":
            fpu_min = int(args[i + 1]); i += 2
        elif args[i] == "--v2":  # the only generator now (kept for old command lines)
            i += 1
        elif args[i] == "--check-fold":
            check_fold = True; i += 1
        elif args[i] == "--out":
            out_dir = args[i + 1]; out_given = True; i += 2
        elif args[i] == "--pieces":
            piece_insns = int(args[i + 1]); i += 2
        elif args[i] == "--piece-min":
            piece_min = int(args[i + 1]); i += 2
        elif args[i] == "--hot-min":
            hot_min = int(args[i + 1]); i += 2
        elif args[i] == "--all-threaded":  # every block threaded, pieces too (a test of the tier)
            hot_min = 1 << 62; all_thr = True; i += 1
        elif args[i] == "--klib-min":
            klib_min = int(args[i + 1]); i += 2
        elif args[i] == "--budget-kb":
            budget_kb = int(args[i + 1]); i += 2
        elif args[i] == "--manifest":
            manifest = load_manifest(args[i + 1]); i += 2
        elif args[i] == "--report-dir":
            report_dir = args[i + 1]; i += 2
        elif args[i] == "--funcs":
            funcs_path = args[i + 1]; i += 2
        elif args[i] == "--check-shapes":
            check_shapes = True; i += 1
        elif args[i] == "--untimed":
            untimed = True; i += 1
        elif args[i] == "--sync-def":
            sync_def = args[i + 1]; i += 2
        elif args[i] == "--slices":
            ut_slices = True; i += 1
        elif args[i] == "--links":
            links_on = True; i += 1
        elif args[i] == "--tskip":
            tskip_on = True; i += 1
        elif args[i] == "--nolink":
            nolink_path = args[i + 1]; i += 2
        elif args[i] == "--clinks":
            clinks_on = True; i += 1
        elif args[i] == "--no-rlinks":
            rlinks_on = False; i += 1
        elif args[i] == "--tier-rules":
            if rules_path is not None or not args[i + 1]:
                sys.exit("--tier-rules takes one file, once")
            rules_path = args[i + 1]; i += 2
        else:
            traces.append(args[i]); i += 1
    table = load_patterns()
    global IRQ_HANDLERS
    IRQ_HANDLERS = load_irq_handlers()
    print("%d handlers may raise interrupts" % len(IRQ_HANDLERS))
    if len(IRQ_HANDLERS) < 20:
        sys.exit("handler classification failed (sh4_ops.h format changed?)")
    import sh4gen_thr
    import sh4gen_v2
    ut = None
    abi, thr_abi = ABI, THR_ABI
    if ut_slices and not untimed:
        sys.exit("--slices needs --untimed")
    if links_on and not (untimed and ut_slices):
        sys.exit("--links needs --untimed --slices")
    if tskip_on and not links_on:
        sys.exit("--tskip needs --links")
    if clinks_on and not links_on:
        sys.exit("--clinks needs --links")
    rules_on = rules_path is not None
    if rules_on:
        # the exact set (the PC's reference) is never made with rules, and a hand-run command without --out would
        # write into source/recomp and install there; --check-shapes goes on to write and install too
        if not untimed:
            sys.exit("--tier-rules needs --untimed (the fast set only)")
        if not out_given:
            sys.exit("--tier-rules needs an explicit --out")
        if check_shapes or check_fold:
            sys.exit("--tier-rules does not go with --check-shapes or --check-fold")
        rules, pins, rules_cap = load_tier_rules(rules_path)
        print("tier rules: %s: %d count rules, %d pins, cap %s"
              % (rules_path, len(rules), len(pins), "none" if rules_cap is None else "%d KB" % rules_cap))
    if untimed:
        # The untimed set (docs/design/fast-generated-set.md): its own ABI stamps, no pieces,
        # no block covers a sync PC (the ranges of fast_sync.def and the step hash's two E points).
        ranges = sh4gen_v2.parse_sync_def(sync_def)
        if not ranges:
            sys.exit("%s: no FS(...) line: the untimed set needs the sync table" % sync_def)
        nocode = set()
        for a, b, kind, name in ranges:
            for p in range(a, b + 2, 2):
                nocode.add(p & 0xFFFFFF)
        for p in STEPHASH_ENTRIES:
            nocode.add(p & 0xFFFFFF)
        ut_irq = load_irq_handlers_ut()
        if len(ut_irq) < 3 or "op_ldc_sr" not in ut_irq:
            sys.exit("untimed handler classification failed (sh4_ops.h format changed?)")
        ut = sh4gen_v2.Untimed(nocode, ut_irq, slices=ut_slices)
        ut_bit = sh4gen_v2.UT_SLICES if ut_slices else sh4gen_v2.UT_BIT
        abi, thr_abi = ABI | ut_bit, THR_ABI | ut_bit
        if piece_insns:
            # without slices nothing needs a shorter variant; with them, a budget end (a yield: once in millions
            # of instructions) runs the rest of a block in the interpreter
            print("untimed: --pieces ignored")
            piece_insns = 0
        print("untimed set%s: %d sync ranges from %s (%d halfwords no block covers); interrupt points after %d handlers: %s"
              % (" with slices" if ut_slices else "", len(ranges), sync_def, len(nocode), len(ut_irq), " ".join(sorted(ut_irq))))
    gt = sh4gen_thr.Gen(table, IRQ_HANDLERS, sh4gen_v2.load_access(), untimed=ut)
    g2 = sh4gen_v2.Gen(table, IRQ_HANDLERS, sh4gen_v2.load_access(), barriers=not check_fold, untimed=ut)
    print("v2 generator (registers in locals); threaded tier below count %d" % hot_min if hot_min else
          "v2 generator (registers in locals), every traced block")

    # Dynamic records (count > 0) summed over traces; static records
    # (count 0) kept per group in trace order.
    blocks = {}
    statics = []   # (priority, trace index, record index, group, pc, h, code)
    gcount = {}    # --tier-rules: (pc, h) -> {group: count}, the same sum per trace group
    for ti, t in enumerate(traces):
        grp, prio = trace_group(t, manifest)
        for ri, (pc, h, count, code) in enumerate(load_trace(t)):
            if count == 0:
                statics.append((prio, ti, ri, grp, pc, h, code))
                continue
            key = (pc, h)
            if key in blocks:
                blocks[key][1] += count
            else:
                blocks[key] = [code, count]
            if rules_on:
                gk = gcount.setdefault(key, {})
                gk[grp] = gk.get(grp, 0) + count
    if rules_on:
        dyn_groups = sorted({g for gk in gcount.values() for g in gk})
        for g, lo, hi, mn, text in rules:
            if g is not None and g not in dyn_groups:
                sys.exit("tier rules: \"%s\" names the group %s, which no dynamic trace of this run has (groups: %s)"
                         % (text, g, " ".join(dyn_groups)))

    # Traced entries that get a block chain of their own, with their snapshots.
    known = {}
    for (pc, h), (code, count) in blocks.items():
        if count >= min_count:
            known.setdefault(pc, []).append(code)

    def aligned_in(kn, pc, code, off):
        """pc + off starts an entry of kn whose snapshot agrees with code[off:]
        (at off = len(code) any entry there will do: the bytes are verified at
        run time anyway)."""
        lst = kn.get((pc + off) & 0xFFFFFFFF)
        if not lst:
            return False
        rest = code[off:]
        return any(k[:len(rest)] == rest for k in lst)

    def aligned(pc, code, off):
        return aligned_in(known, pc, code, off)

    def shape(p_, c_, stop):
        """Block boundaries (the same for both tiers): the threaded result."""
        return gt.block(p_, c_, MAX_INSNS, COND, DELAYED, SPECIAL_END, stop)

    def gen_any(p_, c_, hot, stop):
        return shape(p_, c_, stop)

    def ut_skip(pc, code, off):
        """untimed: the offset after the sync PCs from off on (and a delayed branch whose slot is one: it is never
        split from its slot), or None if pc + off is not one."""
        o = off
        while o + 2 <= len(code):
            a = (pc + o) & 0xFFFFFFFF
            if ut.blocked(a) or (table[struct.unpack_from("<H", code, o)[0]] in DELAYED and ut.blocked(a + 2)):
                o += 2
                continue
            break
        return o if o > off else None

    def chain(pc, code, hot, stop=None, leaders=None):
        """The tracer only sees jump targets: a snapshot gives its entry block
        and the fall-through blocks after it (after a not-taken conditional
        branch or a length cut), up to an exit or a PC that has a chain of its
        own. Returns ([(pc, code, gen result, (terminator kind, offset), stop)],
        offset where the snapshot ran out, or None). leaders (static chains
        only): sorted offsets inside the snapshot where another entry or a
        traced block starts; the chain ends at the first one reached, and
        every block also ends at the next one (basic-block granularity)."""
        lset = set(leaders) if leaders is not None else None
        out = []
        off = 0
        while True:
            if off and (off in lset if lset is not None else aligned(pc, code, off)):
                return out, None
            if off + 2 > len(code) or (off + 4 > len(code) and table[struct.unpack_from("<H", code, off)[0]] in DELAYED):
                return out, off
            sub = code[off:]
            st = None if stop is None or stop <= off else stop - off
            if leaders:
                nxt = next((o for o in leaders if o > off), None)
                if nxt is not None and (st is None or nxt - off < st):
                    st = nxt - off
            g = gen_any((pc + off) & 0xFFFFFFFF, sub, hot, st)
            if not g and ut is not None:
                # untimed: a sync range (interpreted, sh4gen_v2.Untimed): the chain goes on after it, so the code
                # the wait falls out into still gets its blocks (the exact chain ran through the wait)
                nxt = ut_skip(pc, code, off)
                if nxt is not None:
                    off = nxt
                    continue
            if not g:
                return out, None
            out.append(((pc + off) & 0xFFFFFFFF, sub, g, gt.last_shape, st))
            if not g[3]:
                return out, None
            off += g[3]

    def pieces(spc, sub, g, shape_, hot):
        """A long block cut into consecutive blocks of at most piece_insns
        instructions (the last one ends like the block). At the end of a time
        slice the whole block often does not fit; the pieces that do fit run
        translated, and the next slice, which starts inside the block, reaches
        a piece start after fewer than piece_insns interpreted instructions.
        Piece starts after the first lie on a 2 * piece_insns byte grid, so
        blocks that overlap (entries into the same straight-line code) share
        their pieces."""
        kind, t = shape_
        step = 2 * piece_insns
        if t <= step:
            return []
        out = []
        a = 0
        while a < t:
            b = (spc + a + step) // step * step - spc
            stop = b if b < t else (t if kind == "cut" else None)
            st = None if stop is None else stop - a
            pg = shape((spc + a) & 0xFFFFFFFF, sub[a:], st)
            if not pg:
                break
            out.append(((spc + a) & 0xFFFFFFFF, sub[a:], pg, st))
            a = b
        return out

    # ---- dynamic chains --------------------------------------------------
    # One unit per distinct (pc, code hash, length). The first chain that
    # produces a unit fixes its code (as before the tiers: the FPU-mode copy
    # follows that chain's count); the tier follows the hottest chain that
    # reaches it, so code shared by a hot and a cold chain runs as v2.
    units = []     # dicts: spc, sub, stop, hot, thr (gen result), count, kind, group
    ukey = {}      # (spc, chash, covered) -> unit index
    skipped = 0
    extra = 0
    realigned = 0
    npieces = 0

    def add_unit(spc, sub, g, st, hot, count, kind, group=None, cand=None, gc=None):
        body, n, covered, fall = g
        chash = fnv(sub[:covered])
        key = (spc, chash, covered)
        u = ukey.get(key)
        if u is not None:
            if count > units[u]["count"]:
                units[u]["count"] = count
            if rules_on:
                # several chains reach the unit: it keeps the first count rule (in file order) any of them gave,
                # and per group the highest count
                if cand is not None and (units[u]["cand"] is None or cand < units[u]["cand"]):
                    units[u]["cand"] = cand
                ugc = units[u]["gc"]
                for g_, c_ in (gc or {}).items():
                    if c_ > ugc.get(g_, 0):
                        ugc[g_] = c_
            return False
        ukey[key] = len(units)
        units.append({"spc": spc, "sub": sub, "stop": st, "hot": hot, "g": g, "count": count, "kind": kind,
                      "group": group, "chash": chash})
        if rules_on:
            # cand: the count rule's index, or "pin", that would promote the unit; rule: the same once the guards
            # passed (unit_tier reads it); guard: why a candidate stays threaded; gc: {group: count with inflow}
            units[-1].update({"cand": cand, "rule": None, "guard": None, "gc": dict(gc or {})})
        return True

    # The tier of a chain follows how often its code runs, and that is more
    # than its entry's trace count when other chains fall through into it:
    # the tracer counts an entry only when it is jumped to (or every 128
    # bytes of straight-line code), and a chain stops at the next traced
    # entry, so with --min-count 1 the code after a not-taken branch of a hot
    # loop often starts a chain whose entry the tracer saw once. Fall-through
    # always goes to a higher PC, so walking the entries in PC order gives
    # each its inflow before its own chain is built. Only the tier uses it;
    # FPU-mode copies and pieces still follow the entry's own count, so v2 C
    # stays that of a plain v2 regeneration.
    inflow = {}
    nflow = 0
    ginflow = {}   # --tier-rules: pc -> {group: inflow}, the same arithmetic per trace group
    gcur = None    # (not gt: that is the threaded generator)

    def rule_of(spc, tcount, gc):
        """The index of the first count rule that holds for a unit starting at spc, reached by a chain with these
        counts, or None."""
        a = spc & 0x1FFFFFFF
        for k, (g_, lo, hi, mn, _) in enumerate(rules):
            if lo <= a <= hi and (tcount if g_ is None else gc.get(g_, 0)) >= mn:
                return k
        return None

    for (pc, h), (code, count) in sorted(blocks.items()):
        if count < min_count:
            continue
        hot = count >= fpu_min
        tcount = count + inflow.get(pc, 0)
        if tcount >= hot_min > count:
            nflow += 1
        if rules_on:
            gcur = dict(gcount[(pc, h)])
            for g_, c_ in ginflow.get(pc, {}).items():
                gcur[g_] = gcur.get(g_, 0) + c_
            if sum(gcur.values()) != tcount:
                sys.exit("tier rules: the per-group counts at %08X add up to %d, the chain's count is %d"
                         % (pc, sum(gcur.values()), tcount))
        blks, end = chain(pc, code, hot)
        if end is not None:
            # The chain ran off the end of the snapshot, so its last block
            # would leave at a PC where no block starts (the interpreter would
            # run on to the next entry). End it at the last PC inside the
            # snapshot that starts a chain of its own instead.
            s = next((o for o in range(end - 2, 0, -2) if aligned(pc, code, o)), None)
            if s is not None:
                blks, _ = chain(pc, code, hot, s)
                realigned += 1
        if not blks:
            skipped += 1
            continue
        lspc, _, lg, _, _ = blks[-1]
        if lg[3]:   # the chain falls through into the next entry
            succ = (lspc + lg[3]) & 0xFFFFFFFF
            inflow[succ] = inflow.get(succ, 0) + tcount
            if rules_on:
                gin = ginflow.setdefault(succ, {})
                for g_, c_ in gcur.items():
                    gin[g_] = gin.get(g_, 0) + c_
        todo = [(spc, sub, g, st, i, hot) for i, (spc, sub, g, shape_, st) in enumerate(blks)]
        if piece_insns and (count >= hot_min or all_thr):
            for spc, sub, g, shape_, st in blks:
                if count * g[1] >= piece_min and g[1] > piece_insns:
                    ps = pieces(spc, sub, g, shape_, False)
                    todo += [(p[0], p[1], p[2], p[3], -1, False) for p in ps]
        for spc, sub, g, st, i, hh in todo:
            if rules_on:
                rk = rule_of(spc, tcount, gcur)
                new_ = add_unit(spc, sub, g, st, hh, tcount, "entry" if i == 0 else ("fall" if i > 0 else "piece"),
                                cand=rk, gc=gcur)
            else:
                new_ = add_unit(spc, sub, g, st, hh, tcount, "entry" if i == 0 else ("fall" if i > 0 else "piece"))
            if new_:
                if i > 0:
                    extra += 1
                elif i < 0:
                    npieces += 1
    ndyn = len(units)
    if hot_min:
        print("tiers: %d entries below --hot-min %d by their own count reach it with the chains that fall into them"
              % (nflow, hot_min))
    if rules_on:
        # pins of traced units: a pin names the unit by its key and wins over a count rule in the reports
        pin_cv2 = 0   # pinned units that are v2 by their count anyway
        for key in sorted(pins):
            ui = ukey.get(key)
            if ui is None:
                continue
            if units[ui]["count"] >= hot_min:
                pin_cv2 += 1
            else:
                units[ui]["cand"] = "pin"

    # ---- static records ----------------------------------------------------
    # Count-0 records (static discovery) never change the dynamic chains
    # above (their leaders are not in `known`), are skipped where a traced
    # block already starts with the same bytes, end at the next leader of
    # either kind (basic-block granularity, no overlap), get no pieces and
    # ignore --min-count. They are added group by group in priority order,
    # each group in record order, while the size estimate fits --budget-kb.
    dyn_at = {}
    for u in units:
        dyn_at.setdefault(u["spc"], []).append(u["sub"][:u["g"][2]])
    statics.sort(key=lambda s: (s[0], s[1], s[2]))
    sseen = set()
    srecs = []
    sdup = sdyn = 0
    for prio, ti, ri, grp, pc, h, code in statics:
        if (pc, h) in sseen:
            sdup += 1
            continue
        sseen.add((pc, h))
        if ((pc, h) in blocks and blocks[(pc, h)][1] >= min_count) or any(code[:len(b)] == b for b in dyn_at.get(pc, ())):
            sdyn += 1
            continue
        srecs.append((prio, grp, pc, h, code))
    known_all = {pc: list(v) for pc, v in known.items()}
    for prio, grp, pc, h, code in srecs:
        known_all.setdefault(pc, []).append(code)

    def static_leader(pc, code, o):
        """A static chain ends at pc + o: another entry (traced or static)
        starts there with these bytes, or a generated traced block does (a
        fall-through block or a piece: a longer static variant there would
        be tried first and shadow it)."""
        p = (pc + o) & 0xFFFFFFFF
        if p in known_all and aligned_in(known_all, pc, code, o):
            return True
        for b in dyn_at.get(p, ()):
            k = min(len(b), len(code) - o)
            if code[o:o + k] == b[:k]:
                return True
        return False

    if rules_on:
        # ---- tier rules: the guards, then the static units the pins name ------------------------------------
        cv2_at = {}    # the count-v2 units' bytes per PC
        for u in units:
            if u["kind"] != "static" and u["count"] >= hot_min:
                cv2_at.setdefault(u["spc"], []).append(u["sub"][:u["g"][2]])
        held = {"pc": 0, "shape": 0, "fold": 0}

        def rule_guard(spc, sub, g, stop, hot):
            """Why a rule-only unit must stay threaded, or None (then also whether it has FPU code that gets no
            FPU-mode copy). pc: a count-v2 unit starts at its PC (in the link regions any; elsewhere one that
            agrees on the shorter one's bytes): two v2 rows there would shadow a block or take a link target
            away. shape: the v2 generator cannot make the block (a count-v2 unit would stop the run). fold: the
            v2 block would need a rounding barrier (a constant FPU operation)."""
            seg = sub[:g[2]]
            for b in cv2_at.get(spc, ()):
                k = min(len(b), len(seg))
                if in_link_regions(spc) or b[:k] == seg[:k]:
                    return "pc", False
            gs, fs = list(g2.group_stats), set(g2.fold_sites)
            if hot:
                r = g2.block(spc, sub, MAX_INSNS, COND, DELAYED, SPECIAL_END, NEEDS_CURPC, True, stop)
                nofpu = False
            else:
                r = g2._build(spc, sub, MAX_INSNS, COND, DELAYED, SPECIAL_END, NEEDS_CURPC, False, stop=stop)
                nofpu = bool(r and r[4])
            folded = len(g2.fold_sites) > len(fs)
            g2.group_stats[:] = gs      # the trial must not count in the "address groups" line
            g2.fold_sites.clear()
            g2.fold_sites.update(fs)
            if r is None or tuple(r[1:4]) != tuple(g[1:4]):
                return "shape", False
            if folded:
                return "fold", False
            return None, nofpu

        # the static units the pins name: in srecs order, a static record whose snapshot holds a pin's PC is chained
        # as the admission loop below chains it; a block whose key is a pin and that passes the guards becomes a
        # unit now (v2, with the FPU-mode copy); every other block is left to the admission loop, which meets the
        # promoted ones in ukey and skips them
        missing = sorted(k for k in pins if k not in ukey)
        mset = set(missing)
        mpcs = sorted({k[0] for k in missing})
        pin_static = {}     # group -> pins promoted as static units
        pin_held = {}       # pinned static keys a guard keeps threaded -> (the guard, the record's group)
        nchained = 0
        if missing:
            for prio, grp, pc, h, code in srecs:
                j = bisect.bisect_left(mpcs, pc)
                if j == len(mpcs) or mpcs[j] >= pc + len(code):
                    continue
                nchained += 1
                leaders = [o for o in range(2, len(code), 2) if static_leader(pc, code, o)]
                blks, _ = chain(pc, code, False, None, leaders)
                for spc, sub, g, shape_, sti in blks:
                    key = (spc, fnv(sub[:g[2]]), g[2])
                    if key not in mset or key in ukey or key in pin_held:
                        continue
                    why, _ = rule_guard(spc, sub, g, sti, True)
                    if why:
                        held[why] += 1
                        pin_held[key] = (why, grp)
                        continue
                    add_unit(spc, sub, g, sti, True, 0, "static", grp, cand="pin")
                    units[-1]["rule"] = "pin"
                    pin_static[grp] = pin_static.get(grp, 0) + 1
        # the rule-only traced units
        for ui in range(ndyn):
            u = units[ui]
            if u["cand"] is None or u["count"] >= hot_min:
                continue
            pin_ = u["cand"] == "pin"
            why, nofpu = rule_guard(u["spc"], u["sub"], u["g"], u["stop"], True if pin_ else u["hot"])
            if why:
                held[why] += 1
                u["guard"] = why
                continue
            u["rule"] = u["cand"]
            if pin_:
                u["hot"] = True
            elif nofpu:
                u["nofpu"] = True   # a count rule keeps the entry's own --fpu-spec-min test: no FPU-mode copy

    # size estimate of everything so far (v2 by its C, threaded by EST_THR)
    def unit_tier(u):
        return "v2" if (u["kind"] != "static" and u["count"] >= hot_min) else "thr"

    if rules_on:
        def unit_tier(u):
            return "v2" if (u["kind"] != "static" and u["count"] >= hot_min) or u["rule"] is not None else "thr"

    # Threaded code is position-independent: blocks with the same code (the
    # same C) share one function, and a repeat costs only its table entry.
    est_v2 = 0
    est_thr = 0
    thr_seen = set()
    for u in units:
        if unit_tier(u) == "thr":
            b = u["g"][0]
            if b in thr_seen:
                est_thr += EST_THR["table"]
            else:
                thr_seen.add(b)
                est_thr += thr_estimate(b)
    groups = {}    # group -> stats
    budget_b = None if budget_kb is None else budget_kb * 1024
    dropped_from = None
    # the v2 part needs its C first (the estimate counts it)
    v2_bodies = {}
    tkill_of = {}
    g2.fold_sites.clear()
    for ui, u in enumerate(units):
        if unit_tier(u) == "v2":
            g = g2.block(u["spc"], u["sub"], MAX_INSNS, COND, DELAYED, SPECIAL_END, NEEDS_CURPC, u["hot"], u["stop"])
            if g is None or g[1:] != u["g"][1:]:
                sys.exit("v2 and threaded block shapes differ at %08X" % u["spc"])
            v2_bodies[ui] = g[0]
            tkill_of[ui] = g2.last_tkill
            # The size model (EST_V2_C, calibrated before the address groups) counts the block's C without
            # them: the set of static records the budget admits stays what it was (the groups' code is
            # longer as C text but about 5% smaller as ARM).
            est_len = len(g[0])
            if g2.groups:
                g2.groups = False
                g0 = g2.block(u["spc"], u["sub"], MAX_INSNS, COND, DELAYED, SPECIAL_END, NEEDS_CURPC, u["hot"], u["stop"])
                g2.groups = True
                est_len = len(g0[0])
            est_v2 += EST_V2_C * est_len + EST_THR["table"]
            if rules_on and u["rule"] is not None:
                u["est"] = EST_V2_C * est_len + EST_THR["table"]
    v2_groups = tuple(g2.group_stats)   # the v2 blocks' (the function tier's members add their own later)
    if rules_on:
        # ---- tier rules: what they promote, the cap ------------------------------------------------------------
        def ninsn(u):
            return u["g"][1]
        prom = [u for u in units if u["rule"] is not None]
        for k, (g_, lo, hi, mn, text) in enumerate(rules):
            us = [u for u in prom if u["rule"] == k]
            print("tier rules: rule %d \"%s\": %d units, %d instructions, v2 estimate %.0f KB, the threaded code they "
                  "leave %.0f KB, %d with FPU code and no FPU-mode copy"
                  % (k + 1, text, len(us), sum(ninsn(u) for u in us), sum(u["est"] for u in us) / 1024,
                     sum(thr_estimate(u["g"][0]) for u in us) / 1024, sum(1 for u in us if u.get("nofpu"))))
        pu = [u for u in prom if u["rule"] == "pin"]
        pins_found = sum(1 for k in pins if k in ukey) + len(pin_held)
        print("tier rules: pins: %d found (%d static%s; %d of them v2 by count anyway), %d not in this generation (%d "
              "static records chained for them); %d promoted, %d instructions, v2 estimate %.0f KB"
              % (pins_found, sum(pin_static.values()) + len(pin_held),
                 "".join(", %s %d" % (g_, n_) for g_, n_ in sorted(pin_static.items())), pin_cv2,
                 len(pins) - pins_found, nchained, len(pu), sum(ninsn(u) for u in pu),
                 sum(u["est"] for u in pu) / 1024))
        rest_kb = sum(u["est"] for u in prom) / 1024
        print("tier rules: %d units promoted (%d instructions, v2 estimate %.0f KB); left threaded: %d at a PC with a "
              "count-v2 block, %d without a v2 shape, %d with a rounding barrier"
              % (len(prom), sum(ninsn(u) for u in prom), rest_kb, held["pc"], held["shape"], held["fold"]))
        # a census, not a guard: the handlers the promoted units bring into v2 code
        cv2_ops, new_ops = set(), {}
        for u in units:
            if u["count"] >= hot_min and u["kind"] != "static":
                seg = u["sub"][:u["g"][2]]
                cv2_ops.update(table[struct.unpack_from("<H", seg, o)[0]] for o in range(0, len(seg) - 1, 2))
        for u in prom:
            seg = u["sub"][:u["g"][2]]
            for o in range(0, len(seg) - 1, 2):
                name = table[struct.unpack_from("<H", seg, o)[0]]
                if name not in cv2_ops:
                    new_ops[name] = new_ops.get(name, 0) + 1
        print("tier rules: handlers in promoted units that no count-v2 unit uses:%s"
              % ("".join(" %s x%d" % kv for kv in sorted(new_ops.items())) or " none"))
        if rules_cap is not None and rest_kb > rules_cap:
            sys.exit("tier rules: the promoted units' v2 estimate %.0f KB is above the cap %d KB: nothing written"
                     % (rest_kb, rules_cap))
    link_used = []   # [(pc, function name, n, bytes, hash)] of the targets some exit links to (--links)
    if links_on and not check_fold:
        import sh4gen_func
        # -- which PCs an exit may call directly: the v2 block is exactly what the lookup would run there, and its
        # code is the code of the whole game (the runtime verifies it once, watches it, and drops every link if the
        # watch ever fires: recomp.c "Direct links")
        pc_rows = {}    # v2 rows per PC: the lookup tries v2 rows first (table order), the threaded rows of the PC only
                        # when the v2 row's bytes differ, which the runtime verifies and a chunk of differing code excludes
        for u in units:
            if (u["spc"] & 0x1C000000) == 0x0C000000 and unit_tier(u) == "v2":
                pc_rows[u["spc"]] = pc_rows.get(u["spc"], 0) + 1
        entries_fn = set()          # function-tier entries: the front cache hands those to the function
        if funcs_path:
            flist_, _, _ = sh4gen_func.load_list(funcs_path)
            for nent0, mkeys in flist_:
                for k in mkeys[:nent0]:
                    entries_fn.add(k[0])
        heads = sh4gen_func.idle_heads()   # idle-skip heads: every arrival must reach the front cache
        nolink = set()
        if nolink_path:
            for line_ in open(nolink_path, encoding="utf-8"):
                line_ = line_.split("#")[0].strip()
                if line_:
                    nolink.add(int(line_, 16))
        # code that differs between units covering the same address (overlays) is mutable: per 256-byte chunk of
        # main RAM (the code watch's unit), the bytes of every unit, any disagreement marks the chunk
        CH = 256
        cvals, cseen, cbad = {}, {}, set()
        for u in units:
            if rules_on and u["kind"] == "static":
                continue    # a promoted static unit: the links pass sees traced units only, as without rules
            off_ = u["spc"] & 0xFFFFFF
            seg_ = u["sub"][:u["g"][2]]
            pos_ = 0
            while pos_ < len(seg_):
                ch_ = ((off_ + pos_) >> 8) & 0xFFFF
                o1 = (off_ + pos_) & (CH - 1)
                take = min(len(seg_) - pos_, CH - o1)
                part = seg_[pos_:pos_ + take]
                if ch_ not in cbad:
                    v_ = cvals.get(ch_)
                    if v_ is None:
                        cvals[ch_] = bytearray(CH)
                        cseen[ch_] = bytearray(CH)
                        v_ = cvals[ch_]
                    sn_ = cseen[ch_]
                    if sn_[o1:o1 + take].count(1) == take:
                        if v_[o1:o1 + take] != part:
                            cbad.add(ch_)
                    elif not any(sn_[o1:o1 + take]):
                        v_[o1:o1 + take] = part
                        sn_[o1:o1 + take] = bytes([1]) * take
                    else:
                        for q_ in range(take):
                            if sn_[o1 + q_]:
                                if v_[o1 + q_] != part[q_]:
                                    cbad.add(ch_)
                                    break
                            else:
                                v_[o1 + q_] = part[q_]
                                sn_[o1 + q_] = 1
                pos_ += take
        link_targets = {}
        why = {"rows": 0, "entry": 0, "head": 0, "nolink": 0, "mutable": 0}
        refused = {}    # --tier-rules: candidates outside the link regions, by region
        for ui, u in enumerate(units):
            if unit_tier(u) != "v2" or (u["spc"] & 0x1C000000) != 0x0C000000:
                continue
            if rules_on and u["kind"] == "static":
                continue    # no link target (it still counts as a v2 row of its PC above)
            pc_ = u["spc"]
            off_ = pc_ & 0xFFFFFF
            cov_ = u["g"][2]
            if pc_rows[pc_] != 1:
                why["rows"] += 1
            elif pc_ in entries_fn:
                why["entry"] += 1
            elif pc_ in heads:
                why["head"] += 1
            elif pc_ in nolink:
                why["nolink"] += 1
            elif any(((o_ >> 8) & 0xFFFF) in cbad for o_ in (off_, off_ + cov_ - 1)):
                why["mutable"] += 1
            elif rules_on and not in_link_regions(pc_):
                refused[region_name(pc_)] = refused.get(region_name(pc_), 0) + 1
            else:
                link_targets[pc_] = ("B_%08X_%08X_%d" % (pc_, u["chash"], cov_), u["g"][1], bool(tkill_of[ui]))
        print("links: %d of %d v2 blocks can be linked to (not: %d with other v2 rows at the PC, %d function entries, %d idle "
              "heads, %d in the nolink list, %d in code an overlay replaces: %d of %d chunks hold differing code%s)"
              % (len(link_targets), len(v2_bodies), why["rows"], why["entry"], why["head"], why["nolink"], why["mutable"],
                 len(cbad), len(cvals),
                 # under rules also the candidates outside the link regions and the promoted static units, so the
                 # line adds up (the rest of the v2 blocks start outside main RAM)
                 "" if not rules_on else "; %d outside the link regions, %d promoted static units"
                 % (sum(refused.values()), sum(1 for u in units if u["kind"] == "static" and unit_tier(u) == "v2"))))
        # -- pass 2: the v2 bodies again with the links (shapes and the size estimate stay those of pass 1)
        g2.links = sh4gen_v2.Links(link_targets, tskip=tskip_on)
        if clinks_on:
            g2.clinks = sh4gen_v2.CallLinks()
        if rlinks_on:
            g2.rlinks = sh4gen_v2.RLinks()   # (kept for the function tier's members below: their rts pop)
        for ui, u in enumerate(units):
            if unit_tier(u) == "v2":
                g = g2.block(u["spc"], u["sub"], MAX_INSNS, COND, DELAYED, SPECIAL_END, NEEDS_CURPC, u["hot"], u["stop"])
                if g is None or g[1:] != u["g"][1:]:
                    sys.exit("v2 shapes differ with links at %08X" % u["spc"])
                v2_bodies[ui] = g[0]
        for ui, u in enumerate(units):
            if unit_tier(u) == "v2" and u["spc"] in g2.links.used:
                link_used.append((u["spc"], link_targets[u["spc"]][0], u["g"][1], u["g"][2], u["chash"]))
        link_used.sort()
        print("links: %d exits linked (%d of them skip the T store), %d targets used" %
              (g2.links.stats["linked"], g2.links.stats["tskip"], len(link_used)))
        if rules_on:
            def byregion(pcs):
                n_ = {}
                for pc_ in pcs:
                    n_[region_name(pc_)] = n_.get(region_name(pc_), 0) + 1
                return ", ".join("%s %d" % kv for kv in sorted(n_.items())) or "none"
            print("tier rules: link targets by region: %s (used: %s); refused outside the link regions: %d (%s)"
                  % (byregion(link_targets), byregion(t_[0] for t_ in link_used), sum(refused.values()),
                     ", ".join("%s %d" % kv for kv in sorted(refused.items())) or "none"))
        if clinks_on:
            clink_pcs = sorted(g2.clinks.idx.items(), key=lambda kv: kv[1])
            print("clinks: %d jsr/jmp exits (both FPU copies counted) call through %d entries (call targets)%s" %
                  (g2.clinks.stats["sites"], len(clink_pcs),
                   ", %d more exits found the table full" % g2.clinks.stats["full"] if g2.clinks.stats["full"] else ""))
            if rules_on and g2.clinks.stats["full"]:
                # entries are numbered in PC order (0x0C9... first): promoted overlay blocks would push 1ST_READ's
                # hot call sites out of the table
                sys.exit("tier rules: the call-link table is full (%d exits left out): nothing written"
                         % g2.clinks.stats["full"])
        if g2.rlinks is not None:
            print("rlinks: %d calls store their return link, %d v2 rts take it (both FPU copies counted)"
                  % (g2.rlinks.stats["push"], g2.rlinks.stats["pop"]))
        g2.links = None   # the function tier's members never link
        g2.clinks = None
    fold_sites = sorted(g2.fold_sites)
    if check_fold:
        # the v2 blocks are the only ones written with inline FPU code
        print("fpu-const: %d inexact constant ops" % len(fold_sites))
        for site in fold_sites:
            print("  block %08X insn %08X %-10s %s: RN %08X RZ %08X" % site)
        return
    if check_shapes:
        bad = 0
        for u in units:
            g = g2.block(u["spc"], u["sub"], MAX_INSNS, COND, DELAYED, SPECIAL_END, NEEDS_CURPC, False, u["stop"])
            if g is None or g[1:] != u["g"][1:]:
                bad += 1
        print("shape check: %d of %d units differ between v2 and threaded" % (bad, len(units)))
    # Library policy (applied below): every opcode a traced threaded block
    # calls gets its own routine; static-only opcodes need klib_min uses.
    kre = re.compile(r"= k_([0-9A-F]{4})\(c\)")
    uses = {}
    dyn_ops = set()
    for b in thr_seen:
        for m in kre.finditer(b):
            op = int(m.group(1), 16)
            uses[op] = uses.get(op, 0) + 1
            dyn_ops.add(op)
    total_est = est_v2 + est_thr + EST_KLIB * len(dyn_ops) + EST_DIR

    def lib_cost(body):
        """Library and kx growth if a static block with this body is added
        (counted into `uses`)."""
        e = 0.0
        for m in kre.finditer(body):
            op = int(m.group(1), 16)
            k = uses.get(op, 0) + 1
            uses[op] = k
            if op in dyn_ops or k > klib_min:
                continue
            if k == klib_min:   # gets a routine now: its earlier calls become plain calls
                e += EST_KLIB - (klib_min - 1) * (EST_THR["kx"] - EST_THR["call"])
            else:
                e += EST_THR["kx"] - EST_THR["call"]
        return e

    for prio, grp, pc, h, code in srecs:
        st = groups.setdefault(grp, {"prio": prio, "records": 0, "blocks": 0, "insns": 0, "est": 0.0, "added": 0,
                                     "dropped": 0, "first_drop": None})
        st["records"] += 1
        if dropped_from is not None:
            st["dropped"] += 1
            continue
        leaders = [o for o in range(2, len(code), 2) if static_leader(pc, code, o)]
        blks, end = chain(pc, code, False, None, leaders)
        new = []
        for spc, sub, g, shape_, sti in blks:
            chash = fnv(sub[:g[2]])
            if (spc, chash, g[2]) in ukey:
                continue
            new.append((spc, sub, g, sti))
        e = 0.0
        fresh = []
        for _, _, g, _ in new:
            if g[0] in thr_seen or g[0] in fresh:
                e += EST_THR["table"]
            else:
                fresh.append(g[0])
                e += thr_estimate(g[0])
        if budget_b is not None and total_est + e > budget_b:
            dropped_from = (grp, pc)
            st["dropped"] += 1
            st["first_drop"] = pc
            continue
        thr_seen.update(fresh)
        e += sum(lib_cost(b) for b in fresh)
        for spc, sub, g, sti in new:
            if add_unit(spc, sub, g, sti, False, 0, "static", grp):
                st["blocks"] += 1
                st["insns"] += g[1]
        st["est"] += e
        st["added"] += 1
        total_est += e

    # ---- library policy ----------------------------------------------------
    dedicated = {op for op, k in uses.items() if op in dyn_ops or k >= klib_min}
    nkx = sum(k for op, k in uses.items() if op not in dedicated)

    def thr_body(u):
        body = u["g"][0]
        if not nkx:
            return body
        return kre.sub(lambda m: m.group(0) if int(m.group(1), 16) in dedicated else
                       "= %s(c, 0x%su)" % (gt.kx_name(int(m.group(1), 16)), m.group(1)), body)

    # ---- output ------------------------------------------------------------
    funcs_v2, funcs_thr = [], []
    entries = []
    tiers_rows = []
    thr_names = {}    # threaded C body -> its (shared) function name
    thr_name_set = set()
    for ui, u in enumerate(units):
        body, n, covered, fall = u["g"]
        name = "B_%08X_%08X_%d" % (u["spc"], u["chash"], covered)
        tier = unit_tier(u)
        if tier == "v2":
            funcs_v2.append((name, v2_bodies[ui]))
        elif tier == "thr":
            tb = thr_body(u)
            name = thr_names.get(tb)
            if name is None:
                h = fnv(tb.encode())
                name = "T_%08X" % h
                k = 1
                while name in thr_name_set:
                    name = "T_%08X_%d" % (h, k)
                    k += 1
                thr_names[tb] = name
                thr_name_set.add(name)
                funcs_thr.append((name, tb))
        entries.append([u["spc"], name, n, covered, u["chash"]])
        tiers_rows.append((name, tier, u["kind"], u["count"], n, u["group"] or "-"))

    def split(funcs):
        # about FILE_BYTES of C per file
        files, cur, size = [], [], 0
        for fn in funcs:
            if cur and size + len(fn[1]) > FILE_BYTES:
                files.append(cur)
                cur, size = [], 0
            cur.append(fn)
            size += len(fn[1])
        if cur:
            files.append(cur)
        return files

    # Everything goes into <out>.new first; the old set in <out> is replaced
    # only after recomp_table.c, the last file, has been written.
    new_dir = out_dir.rstrip("/\\") + ".new"
    if os.path.isdir(new_dir):
        shutil.rmtree(new_dir)
    os.makedirs(new_dir)
    files_v2 = split(funcs_v2)
    for fi, chunk in enumerate(files_v2):
        with open(os.path.join(new_dir, "recomp_blocks_%02d.c" % fi), "w", encoding="utf-8", newline="\n") as f:
            f.write("/* Generated by tools/sh4recomp.py%s - do not edit. */\n" % ((" --untimed --slices" if ut.slices else " --untimed") if ut else ""))
            f.write("#define SH4GEN_ABI %d\n" % abi)
            if links_on:
                f.write("#define SH4GEN_LINKS 1\n")
            if clinks_on:
                f.write("#define SH4GEN_CLINKS 1\n")
            f.write('#include "../core/sh4_ops.h"\n#include "../core/recomp.h"\n\n')
            if links_on:
                # the blocks this file's exits call (RECOMP_LINK); the file's own blocks are declared by their definitions
                want = set()
                for name, body in chunk:
                    want.update(re.findall(r"RECOMP_LINK\(c, (B_[0-9A-F_]+),", body))
                    want.update(re.findall(r"RECOMP_RPUSH\(c, 0x[0-9A-F]+u, (B_[0-9A-F_]+)\)", body))   # return links
                # noinline: a target defined in this file would be copied into its callers (a 14-byte block grew from
                # 224 to 1,012 bytes in the first build); the link is a jump, not a copy
                for name in sorted(want):
                    f.write("void %s(Sh4 *c) __attribute__((noinline));\n" % name)
                f.write("\n")
            for name, body in chunk:
                f.write("void %s(Sh4 *restrict c) {\n    %s\n}\n\n" % (name, body))
    files_thr = split(funcs_thr)
    for fi, chunk in enumerate(files_thr):
        ops = {int(m.group(1), 16) for _, body in chunk for m in kre.finditer(body)}
        with open(os.path.join(new_dir, "recomp_tblocks_%02d.c" % fi), "w", encoding="utf-8", newline="\n") as f:
            f.write(sh4gen_thr.file_header(abi, thr_abi, ops, untimed=ut is not None))
            for name, body in chunk:
                f.write("void %s(Sh4 *c) {\n    %s\n}\n\n" % (name, body))
    if funcs_thr:
        with open(os.path.join(new_dir, "recomp_klib.c"), "w", encoding="utf-8", newline="\n") as f:
            f.write(gt.klib_source(abi, thr_abi, dedicated))
    # ---- function tier (--funcs) -------------------------------------------
    # Extra files only (recomp_fblocks_NN.c, recomp_funcs.c): every other file is the same as
    # without --funcs. Members are this generation's units, found by (pc, hash, bytes).
    nfunc_files = 0
    if funcs_path:
        import sh4gen_func
        flist, fruns, fopts = sh4gen_func.load_list(funcs_path)
        fg = sh4gen_func.FuncGen(g2, MAX_INSNS, COND, DELAYED, SPECIAL_END, NEEDS_CURPC)
        name_of = {}
        for ui, e in enumerate(entries):
            name_of[ui] = e[1]
        ffuncs, fbodies, fdecl = [], [], set()
        nmiss = 0
        for nent0, mkeys in flist:
            ekey = mkeys[0]
            us, efns = [], []
            nent = 0          # the listed entries this generation has
            for j, k in enumerate(mkeys):
                ui = ukey.get(k)
                if ui is None:
                    nmiss += 1
                    continue
                us.append(units[ui])
                if j < nent0:
                    nent += 1
                    efns.append(name_of[ui])
            if nent <= 0 or not us:
                fg.dropped.append((ekey[0], "entry not in this generation"))
                continue
            fname = ("F_%08X_%08X_%d" if nent == 1 else "R_%08X_%08X_%d") % (us[0]["spc"], us[0]["chash"], us[0]["g"][2])
            r = fg.function(fname, efns, us, nent, runs=fruns, lean="lean" in fopts)
            if r is None:
                continue
            body, used, ne = r
            ffuncs.append((fname, used, ne))
            fbodies.append((fname, body))
            fdecl.update(efns)
        for fi, chunk in enumerate(split(fbodies)):
            with open(os.path.join(new_dir, "recomp_fblocks_%02d.c" % fi), "w", encoding="utf-8", newline="\n") as f:
                f.write(sh4gen_func.file_header(abi, untimed=ut_bit) if ut else sh4gen_func.file_header(ABI))
                for nm in sorted(fdecl):
                    f.write("void %s(Sh4 *c);\n" % nm)
                f.write("\n")
                for name, body in chunk:
                    f.write("void %s(Sh4 *restrict c) {\n    %s\n}\n\n" % (name, body))
            nfunc_files += 1
        with open(os.path.join(new_dir, "recomp_funcs.c"), "w", encoding="utf-8", newline="\n") as f:
            f.write(sh4gen_func.table_source(abi, ffuncs, untimed=ut_bit) if ut else sh4gen_func.table_source(ABI, ffuncs))
        nfunc_files += 1
        print("function tier: %d functions from %s (%d members, %d listed members not in this generation), C %.0f KB"
              % (len(ffuncs), funcs_path, sum(len(u) for _, u, _ in ffuncs), nmiss, sum(len(b) for _, b in fbodies) / 1024))
        for pc_, why in fg.dropped:
            print("  function at %08X dropped: %s" % (pc_, why))
        if g2.rlinks is not None:
            print("rlinks: %d function-tier rts take the return link" % g2.rlinks.stats["pop_fn"])
    with open(os.path.join(new_dir, "recomp_table.c"), "w", encoding="utf-8", newline="\n") as f:
        if ut:
            # the untimed table carries the stamp too: sh4_ops.h refuses it in a build without -DSA_FAST_UNTIMED
            f.write("/* Generated by tools/sh4recomp.py --untimed%s - do not edit. */\n" % (" --slices" if ut.slices else ""))
            f.write("#define SH4GEN_ABI %d\n" % abi)
            if links_on:
                f.write("#define SH4GEN_LINKS 1\n")
            if clinks_on:
                f.write("#define SH4GEN_CLINKS 1\n")
            if links_on and rlinks_on:
                f.write("#define SH4GEN_RLINKS 1\n")   # (the calls store return links: sh4gen_v2.RLinks)
            f.write('#include "../core/sh4_ops.h"\n#include "../core/recomp.h"\n\n')
        else:
            f.write("/* Generated by tools/sh4recomp.py - do not edit. */\n")
            f.write('#include "../core/recomp.h"\n\n')
        for name in sorted({e[1] for e in entries}):
            f.write("void %s(Sh4 *c);\n" % name)
        f.write("\nconst RecompBlock g_recomp_blocks[] = {\n")
        # Sorted by main-RAM offset, then PC, so the variants of a PC are
        # contiguous and every 64-byte stretch of RAM has one run of blocks
        # (g_recomp_dir below; recomp.c scans the run). The run-time lookup
        # takes the first variant whose bytes match: v2 before threaded (a
        # cold chain's longer threaded block must not shadow a hot chain's
        # v2 block or pieces with the same bytes), then the longest first
        # (more work per dispatch). Only main-RAM PCs can be looked up.
        ram = sorted((e for e in entries if (e[0] & 0x1C000000) == 0x0C000000),
                     key=lambda e: (e[0] & 0xFFFFFF, e[0], e[1].startswith("T_"), -e[3], -e[2]))
        for pc, name, n, covered, chash in ram:
            f.write("    {0x%08Xu, %d, %d, 0x%08Xu, %s},\n" % (pc, n, covered, chash, name))
        f.write("    {0, 0, 0, 0, 0}\n};\n")
        f.write("const unsigned g_recomp_block_count = %d;\n" % len(ram))
        if links_on:
            # the targets some exit links to (recomp.c verifies and watches them: "Direct links")
            f.write("\nconst RecompLink g_recomp_links[] = {\n")
            for pc_, nm_, n_, by_, h_ in link_used:
                f.write("    {0x%08Xu, %d, %d, 0x%08Xu},\n" % (pc_, n_, by_, h_))
            f.write("    {0, 0, 0, 0}\n};\n")
            f.write("const unsigned g_recomp_link_count = %d;\n" % len(link_used))
        if clinks_on:
            # the call links' targets (recomp.c "Call links" fills entry i of g_recomp_clink_fe for PC i)
            f.write("\nconst u32 g_recomp_clink_pc[] = {\n")
            for k_, _ in clink_pcs:
                f.write("    0x%08Xu,\n" % k_)
            f.write("    0\n};\n")
            f.write("const unsigned g_recomp_clink_count = %d;\n" % len(clink_pcs))
        ndir = (16 << 20) >> 6
        first = [len(ram)] * (ndir + 1)
        for i in range(len(ram) - 1, -1, -1):
            first[(ram[i][0] & 0xFFFFFF) >> 6] = i
        for p in range(ndir - 1, -1, -1):
            first[p] = min(first[p], first[p + 1])
        f.write("\n/* g_recomp_dir[p]: the first block at main-RAM offset p * 64 or above. */\n")
        f.write("const u32 g_recomp_dir[RECOMP_DIR + 1] = {\n")
        for p in range(0, ndir + 1, 16):
            f.write("    " + ",".join("%d" % x for x in first[p:p + 16]) + ",\n")
        f.write("};\n")
        maxrun = max(first[p + 1] - first[p] for p in range(ndir)) if ram else 0
        print("table: %d blocks, directory of %d stretches, at most %d blocks in one" % (len(ram), ndir, maxrun))
    install_set(new_dir, out_dir)

    # ---- reports -----------------------------------------------------------
    nthr = sum(1 for u in units if unit_tier(u) == "thr")
    nthr_static = sum(1 for u in units if u["kind"] == "static")
    if rules_on:
        nthr_static = sum(1 for u in units if u["kind"] == "static" and unit_tier(u) == "thr")   # (promoted: v2)
    est_lib = EST_KLIB * len(dedicated)
    print("blocks: %d translated (%d fall-through, %d pieces), %d skipped, %d chains ended at an entry, %d files"
          % (len(entries), extra, npieces, skipped, realigned, len(files_v2) + len(files_thr) + (1 if funcs_thr else 0) + nfunc_files))
    print("tiers: %d v2 (count >= %d%s), %d threaded (%d traced, %d static) in %d functions; library %d routines "
          "(%d opcodes, %d calls through kx; --klib-min %d)"
          % (len(funcs_v2), hot_min,
             "" if not rules_on else ", %d of them by a tier rule" % sum(1 for u in units if u["rule"] is not None),
             nthr, nthr - nthr_static, nthr_static, len(funcs_thr), len(dedicated), len(uses), nkx, klib_min))
    print("estimate: v2 %.0f KB, threaded %.0f KB with library %.0f KB, total %.0f KB%s"
          % (est_v2 / 1024, (total_est - est_v2) / 1024, est_lib / 1024, total_est / 1024,
             "" if budget_kb is None else " (budget %d KB)" % budget_kb))
    print("fpu-const: %d inexact constant ops" % len(fold_sites))
    print("address groups: %d in the v2 blocks, %d accesses in them (each group checked by group_selfcheck)" % v2_groups)
    if statics:
        print("static: %d records (%d duplicates, %d where a traced block starts with the same bytes), %d blocks added%s"
              % (len(statics), sdup, sdyn, nthr_static,
                 "" if not rules_on else " as threaded code, %d more as v2 code by a pin"
                 % sum(1 for u in units if u["kind"] == "static" and u["rule"] is not None)))
    os.makedirs(report_dir, exist_ok=True)
    with open(os.path.join(report_dir, "recomp_tiers.txt"), "w", newline="\n") as f:
        f.write("# name tier kind count insns group\n")
        for row in tiers_rows:
            f.write("%s %s %s %d %d %s\n" % row)
    if rules_on:
        # every traced unit that is not v2 by its count and every promoted static unit, by key: how thresholds are
        # chosen and how coverage is measured (recomp_tiers.txt has no PC, and a threaded name serves many PCs)
        with open(os.path.join(report_dir, "recomp_rulecounts.txt"), "w", newline="\n") as f:
            f.write("# pc hash bytes n kind count tier rule guard group=count... (counts with inflow; rule: the count "
                    "rule's line number among the count rules, pin, or -)\n")
            for u in units:
                if (u["kind"] == "static" and u["rule"] is None) or (u["kind"] != "static" and u["count"] >= hot_min):
                    continue
                c_ = u["cand"]
                f.write("%08X %08X %d %d %s %d %s %s %s%s\n" % (
                    u["spc"], u["chash"], u["g"][2], u["g"][1], u["kind"], u["count"], unit_tier(u),
                    "-" if c_ is None else ("pin" if c_ == "pin" else "r%d" % (c_ + 1)), u["guard"] or "-",
                    "".join(" %s=%d" % kv for kv in sorted(u["gc"].items()))))
        # A promoted unit can stand in front of a longer threaded block at its PC that starts with the same bytes:
        # the lookup takes v2 rows first, so that block no longer runs from there (speed only: the code after the
        # short block is looked up again). Counted and named, not a guard.
        thr_at = {}
        for u in units:
            if unit_tier(u) == "thr":
                thr_at.setdefault(u["spc"], []).append(u)
        nshadow = 0
        for u in units:
            if u["rule"] is None:
                continue
            seg = u["sub"][:u["g"][2]]
            u["shadow"] = sum(1 for t_ in thr_at.get(u["spc"], ())
                              if t_["g"][2] > len(seg) and t_["sub"][:len(seg)] == seg)
            nshadow += 1 if u["shadow"] else 0
        print("tier rules: %d promoted units stand in front of a longer threaded block at their PC with the same "
              "first bytes (that block no longer runs from there)" % nshadow)
        # one line per pin, so a coverage join can name every pin that did not become v2 code, and why
        with open(os.path.join(report_dir, "recomp_pins.txt"), "w", newline="\n") as f:
            f.write("# pc hash bytes status [detail]; status: v2-traced, v2-static <group>, v2-by-count, "
                    "held-traced <guard>, held-static <guard> <group>, threaded-static <group> (the static admission "
                    "made it, the pre-pass did not), absent (no unit of this generation has the key); "
                    "shadows=N: longer threaded blocks at the PC with the same first bytes\n")
            for key in sorted(pins):
                ui = ukey.get(key)
                if key in pin_held:     # (the static admission may have added it later as a threaded block)
                    st_ = "held-static %s %s" % pin_held[key]
                elif ui is None:
                    st_ = "absent"
                else:
                    u = units[ui]
                    if u["kind"] == "static":
                        st_ = ("v2-static %s" if u["rule"] is not None else "threaded-static %s") % u["group"]
                    elif u["count"] >= hot_min:
                        st_ = "v2-by-count"
                    elif u["rule"] is not None:
                        st_ = "v2-traced"
                    else:
                        st_ = "held-traced %s" % u["guard"]
                    if u.get("shadow"):
                        st_ += " shadows=%d" % u["shadow"]
                f.write("%08X %08X %d %s\n" % (key[0], key[1], key[2], st_))
        # a pin that names nothing is said aloud: a new trace may have moved its key, or the address is not the table's (the
        # main program is at 8C......, the stages mostly at 0C......; the engine compares all 32 bits)
        lost = [k for k in sorted(pins) if k not in ukey and k not in pin_held]
        if lost:
            print("tier rules: WARNING: %d of %d pins name no block of this set and do nothing (%s; all of them: \"absent\" in "
                  "recomp_pins.txt)" % (len(lost), len(pins), ", ".join("%08X %08X %d" % k for k in lost[:3])))
            lostp = {}
            for k in lost:
                lostp.setdefault((k[0] & 0x1FFFFFFF,) + k[1:], k)
            there = sorted((lostp[p], k) for k in ukey for p in [(k[0] & 0x1FFFFFFF,) + k[1:]] if p in lostp)
            if there:
                print("tier rules: WARNING: %d of these blocks are in the set at another address, for example %08X where the "
                      "pin says %08X: write the pin with the table's address"
                      % (len(set(k for k, _ in there)), there[0][1][0], there[0][0][0]))
    if groups:
        lines = ["%-28s %4s %8s %8s %8s %9s %10s %s" % ("group", "prio", "records", "added", "blocks", "insns", "est KB", "status")]
        for grp, st in sorted(groups.items(), key=lambda kv: (kv[1]["prio"], kv[0])):
            status = "in" if not st["dropped"] else ("dropped" if not st["added"] else
                                                     "partial (from %08X)" % st["first_drop"] if st["first_drop"] else "partial")
            lines.append("%-28s %4d %8d %8d %8d %9d %10.0f %s" % (grp, st["prio"], st["records"], st["added"], st["blocks"],
                                                               st["insns"], st["est"] / 1024, status))
        if dropped_from:
            lines.append("budget reached in group %s at %08X: the rest of that group and every later group dropped" % dropped_from)
        rep = "\n".join(lines)
        print(rep)
        with open(os.path.join(report_dir, "recomp_groups.txt"), "w", newline="\n") as f:
            f.write(rep + "\n")


if __name__ == "__main__":
    main()

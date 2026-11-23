#!/usr/bin/env python3
"""Hot/cold splitting of GCC's ARM assembly for the generated recompiler files and the hand-written natives.

usage: python -I tools/layout/coldsplit.py IN.s OUT.s [--freq F] [--edge-freq F] [--stats FILE] [--verbose]

GCC refuses -freorder-blocks-and-partition on ARM ("not supported on this architecture": it cannot
place literal pools for a split function), so this pass does the split on the assembly instead. The
generated files are compiled with -S -dA: every basic block then starts with a "@ BLOCK n, count:C"
comment, and C relative to the entry block's count is GCC's own static estimate of how often the
block runs (__builtin_expect: UNLIKELY 10%, the interrupt exits after a store that hit hardware
`UNLIKELY(hw_) && UNLIKELY(g_irq_dirty)` about 0.1%). Blocks below --freq (default 0.005) move to
the section .coldtext.F (F: the function; its hot part stays in .text.F). No rule of 3dsx.ld names
these: the Makefile always links with a section ordering file that puts them at the end of .text
(source/platform/3ds/textorder.ld: all cold code after all hot code; build/linkorder_fast.ld, from
tools/layout/linkorder.py: the cold parts of the executed functions right after the ordered hot code, in the
same order, then the other hot code, then the other cold parts). Without such a file ld would make
every .coldtext.F an output section of its own.

The instructions are not changed; only their place. To keep the program identical in behaviour:
- a block that may fall through into a block that now lives in the other section gets an explicit
  `b <label of that block>` (added after every block whose last instruction is not provably an
  unconditional transfer: an unreachable extra branch is harmless);
- labels are added to blocks that have none when such a branch needs one;
- literal-pool loads in moved code (`ldr rX, .Lpool+off`, `vldr`, with or without the trailing `@ int`
  comment GCC writes on a 64-bit integer load) point at copies of the same pool words placed right after
  the moved block (pc-relative range: 4 KB, vldr 1 KB); in a moved block longer than that reach the copies
  made so far are placed in the middle of the block, jumped over;
- the pools themselves stay where GCC put them, in the hot section;
- a literal pool GCC placed in the middle of a block (`b .Lskip`, the pool, `.Lskip:`, more code: a function
  longer than the 4 KB reach of an ldr) cuts that block in two (presplit: the part up to the pool ends in
  the branch; the rest is a block of its own with the same count);
- switch tables (ARM `casesi`: word or byte offsets relative to an anchor) keep their dispatch block and all
  their targets in place;
- a function with anything this pass does not understand (`adr`, pc as an operand, data in the middle of a
  block that is not a plain pool, CFI, an unknown pool reference) is left exactly as GCC wrote it.
The entry block never moves. The cold part of function F gets the local symbol F.cold.

--edge-freq F (hand-written code): a block reached only through unlikely edges is cold only when GCC also
estimates its count below F times the function's entry count (the generated blocks have no loops and no shared
decline paths, where several 2-5% edges add up to a block that runs in a third of the calls).

Do not use this pass on the natives, ta.c or hle.c without a profile check (the Makefile's HAND_SPLIT is empty):
for those files GCC's static counts say almost nothing about what runs. Measured against a host
profile of play3b and a recorded session (tools/layout/blockprof.py; COLDSPLIT_DUMP=FILE makes this pass write its decisions):
of the instructions this pass moves out of ninja_native.c, matrix_native.c, game_native.c, game_native2.c, ta.c
and hle.c whose block has a profile, 60-97% sit in blocks that run on more than 5% of the function's calls, and
5-51% of all executed instructions of those files would run in the cold section. --verbose lists the functions
left alone.
"""
import os
import re
import sys

args = sys.argv[1:]
freq_max = 0.0
edge_max = 0.105
edge_freq = None
stats_path = None
verbose = False
pos = []
i = 0
while i < len(args):
    if args[i] == "--freq":
        freq_max = float(args[i + 1]); i += 2
    elif args[i] == "--edge":
        edge_max = float(args[i + 1]); i += 2
    elif args[i] == "--edge-freq":
        edge_freq = float(args[i + 1]); i += 2
    elif args[i] == "--stats":
        stats_path = args[i + 1]; i += 2
    elif args[i] == "--verbose":
        verbose = True; i += 1
    else:
        pos.append(args[i]); i += 1
src, dst = pos

lines = open(src, encoding="utf-8", errors="surrogateescape").read().split("\n")

re_sec = re.compile(r'^\t\.section\t\.text\.(\S+),"ax",%progbits$')
re_size = re.compile(r'^\t\.size\t(\S+), \.-(\S+)$')
re_block = re.compile(r'^@ BLOCK (\d+)(?:, count:(\d+) )?')
re_label = re.compile(r'^(\.L\w+):$')
re_data = re.compile(r'^\t\.(word|short|hword|byte|ascii|asciz|space|zero|quad|2byte|4byte|8byte)\b')
re_ldrpool = re.compile(r'^\t(v?ldr[\w.]*)\t([^,]+), (\.L\w+)(?:\+(\d+))?(?:\t@ .*)?$')
re_ref = re.compile(r'\.L\w+')
re_pred = re.compile(r'(\w+) \[(always|never|[\d.]+%)(?: \((\w+)\))?\]')
re_branch = re.compile(r'^\tb(?:eq|ne|cs|hs|cc|lo|mi|pl|vs|vc|hi|ls|ge|lt|gt|le|al)?\t(\.L\w+)$')

st = dict(funcs=0, split=0, skipped=0, moved_blocks=0, moved_insns=0, kept_insns=0, added_b=0,
          pool_words=0, skip_reasons={})


def is_insn(l):
    return l.startswith("\t") and not l.startswith("\t.") and not l.startswith("\t@")


# The lines GCC wraps every inline asm statement with in ARM state ("\t.syntax divided", the asm text, then
# "\t.arm" and "\t.syntax unified"): position-independent mode switches, so a block holding inline asm may move.
# The generated v2 and function-tier code calls its memory slow paths through such statements (core/hw/mem.h
# MEM_CALL1/MEM_CALL2, SA_GEN_CALL_USED: "mov r3, lr; bl gc_<helper>"); treating these lines as unknown
# directives pinned every slow-path block of those files in the hot part. The asm text itself is ordinary
# instructions (calls fall through: uncond_end never sees them as an end).
ASM_WRAP = ("\t.syntax divided", "\t.syntax unified", "\t.arm")


def uncond_end(l):
    """True only when l certainly never falls through."""
    m = l.split("\t")
    if len(m) < 2:
        return False
    op = m[1]
    ops = m[2] if len(m) > 2 else ""
    if op == "b":
        return True
    if op == "bx":
        return True
    if op in ("pop", "ldm", "ldmfd", "ldmia") and "pc}" in ops:
        return True
    if op == "ldr" and ops.startswith("pc,"):
        return True
    return False


cur_name = [""]
skipped_funcs = []


def skip(reason):
    st["skipped"] += 1
    st["skip_reasons"][reason] = st["skip_reasons"].get(reason, 0) + 1
    skipped_funcs.append((cur_name[0], reason))
    return None


fresh = [0]


def new_label():
    fresh[0] += 1
    return ".LHC%d" % fresh[0]


fresh_block = [1000000]
# reach of the pool copies in moved code: a vldr 1020 bytes, an ldr 4095 (margins for alignment and the branch tails)
VLDR_REACH = 640
LDR_REACH = 3000


def presplit(body):
    """A literal pool in the middle of a basic block cuts the block in two.

    In a function longer than an ldr's 4 KB reach GCC places a pool inside the code and jumps over it:
    `b .Lskip`, the pool (labels, .align, .word), `.Lskip:` and more code, all under one `@ BLOCK` comment.
    The block becomes two: the code up to the pool (it ends in that branch, so it never falls through) with the
    pool, and the code after it as a block of its own with the same count and one predecessor, the first
    part. Nothing else changes (the lines only get a second `@ BLOCK` header); a block this does not
    understand stays as GCC wrote it."""
    starts = [k for k, l in enumerate(body) if re_block.match(l)]
    if not starts or starts[0] != 0:
        return body
    out = list(body[:0])
    for j, s in enumerate(starts):
        e = starts[j + 1] if j + 1 < len(starts) else len(body)
        blk = body[s:e]
        m = re_block.match(blk[0])
        num, cnt = m.group(1), m.group(2)
        while not any(l.startswith("\t.section\t") for l in blk):  # a block with a switch table is left alone
            insec, first, last = False, None, None
            for k, l in enumerate(blk):
                if l.startswith("\t.section\t"):
                    insec = l.split("\t")[2].startswith(".rodata")
                    continue
                if insec:
                    continue
                if l.startswith("\t.word\t"):
                    if first is None:
                        first = k
                    last = k
                elif first is not None and not (re_label.match(l) or l.startswith("\t.align") or l.startswith("\t.p2align")
                                                or l.startswith("@") or l == ""):
                    break
                elif first is None and re_data.match(l):
                    first = -1  # .byte/.ascii ...: not a plain pool, leave the block alone
                    break
            if first is None or first < 0 or last is None:
                break
            tail = blk[last + 1:]
            if not any(is_insn(l) or l.startswith("\t.") and not (l.startswith("\t.align") or l.startswith("\t.p2align"))
                       for l in tail):
                break  # the pool ends the block: the usual case
            ps = first
            while ps > 0 and (re_label.match(blk[ps - 1]) or blk[ps - 1].startswith("\t.align") or blk[ps - 1].startswith("\t.p2align")):
                ps -= 1
            before = next((l for l in reversed(blk[:ps]) if is_insn(l)), "")
            if not uncond_end(before):
                break  # a pool the code falls into: not GCC's jump-over pattern
            fresh_block[0] += 1
            out.extend(blk[:last + 1])
            blk = ["@ BLOCK %d%s" % (fresh_block[0], ", count:%s (presplit)" % cnt if cnt is not None else ""),
                   "@ PRED: %s [always]" % num] + tail
            num = str(fresh_block[0])
            st["presplit"] = st.get("presplit", 0) + 1
        out.extend(blk)
    return out


def split_function(name, body):
    """body: lines from the first '@ BLOCK' to just before '.size'. Returns (hot_lines, cold_lines) or None."""
    if any(".cfi" in l for l in body):
        return skip("cfi")
    # blocks: [start, end) line ranges
    starts = [k for k, l in enumerate(body) if re_block.match(l)]
    if not starts or starts[0] != 0:
        return skip("no block annotation at start")
    blocks = []
    for j, s in enumerate(starts):
        e = starts[j + 1] if j + 1 < len(starts) else len(body)
        blocks.append([s, e])
    counts = [re_block.match(body[s]).group(2) for s, e in blocks]
    if counts[0] is None:
        return skip("no entry count")
    entry = int(counts[0])
    counts = [entry if c is None else int(c) for c in counts]
    if entry <= 0:
        return skip("entry count 0")
    # per block: code lines, trailing pool lines; pool labels -> list of words
    pools = {}  # label -> (pool id, word index)
    pool_words = {}  # pool id -> list of word text
    info = []
    pinned_labels = set()  # targets of switch tables: they stay with their dispatch (label differences)
    for bi, (s, e) in enumerate(blocks):
        bl = body[s:e]
        # switch tables: '.section .rodata' ... '.section .text.<name>' inside a block (ARM casesi: the table
        # holds (target - anchor)/4 offsets, so the dispatching block and every target stay in place)
        table = False
        k = 0
        out_bl = []
        while k < len(bl):
            l = bl[k]
            if l.startswith("\t.section\t") or l.startswith("\t.text") or l.startswith("\t.data") or l.startswith("\t.pushsection"):
                if not l.startswith("\t.section\t.rodata"):
                    return skip("section switch")
                j = k + 1
                while j < len(bl) and not bl[j].startswith("\t.section\t"):
                    j += 1
                if j >= len(bl) or bl[j].split("\t")[2].split(",")[0] != ".text." + name:
                    return skip("switch table not closed")
                for l2 in bl[k:j + 1]:
                    if not re_label.match(l2):
                        pinned_labels.update(re_ref.findall(l2))
                out_bl.append(("chunk", bl[k:j + 1]))
                table = True
                k = j + 1
                continue
            out_bl.append(("line", l))
            k += 1
        # the rodata chunks travel as one opaque line group with the block (never moved: table = pinned)
        bl = []
        chunks = {}
        for kind, v in out_bl:
            if kind == "line":
                bl.append(v)
            else:
                key = "\t@ coldsplit-chunk %d" % len(chunks)
                chunks[key] = v
                bl.append(key)
        first_data = None
        for k, l in enumerate(bl):
            if re_data.match(l):
                first_data = k
                break
        code, pool = bl, []
        if first_data is not None:
            ps = first_data
            while ps > 0 and (re_label.match(bl[ps - 1]) or bl[ps - 1].startswith("\t.align") or bl[ps - 1].startswith("\t.p2align")):
                ps -= 1
            code, pool = bl[:ps], bl[ps:]
            # the pool: labels, .align, .word only, nothing after it
            pid = len(pool_words)
            words = []
            for l in pool:
                m = re_label.match(l)
                if m:
                    pools[m.group(1)] = (pid, len(words))
                elif l.startswith("\t.align") or l.startswith("\t.p2align"):
                    if words:
                        return skip("align inside pool")
                elif l.startswith("\t.word\t"):
                    words.append(l)
                elif l.startswith("@") or l == "":
                    continue
                else:
                    return skip("unexpected line in/after pool: " + l.strip()[:20])
            pool_words[pid] = words
        for l in code:
            if re_data.match(l):
                return skip("data in code")
        # expand the chunks back (they are not instructions: is_insn is false for their lines)
        code2 = []
        for l in code:
            if l in chunks:
                code2.extend(chunks[l])
            else:
                code2.append(l)
        info.append(dict(code=code2, pool=pool, count=counts[bi], pinned=table))
    # blocks that cannot move: switch dispatch and switch targets, pc-relative constructs other than
    # literal-pool loads, unknown directives
    for b in info:
        defs = set(re_label.match(l).group(1) for l in b["code"] if re_label.match(l))
        if defs & pinned_labels:
            b["pinned"] = True
        insec = False
        for l in b["code"]:
            if l.startswith("\t.section\t"):
                insec = not insec
                continue
            if insec or not is_insn(l):
                if not insec and l.startswith("\t.") and not (l.startswith("\t.align") or l.startswith("\t.p2align")) \
                        and l not in ASM_WRAP:
                    b["pinned"] = True
                continue
            ops = re.sub(r"\{[^}]*\}", "{}", l)
            if re.search(r"\[pc\b", ops) or re.search(r",\s*pc\b", ops) or l.startswith("\tadr"):
                b["pinned"] = True
    st["pinned"] = st.get("pinned", 0) + sum(1 for b in info if b["pinned"])
    # which blocks move
    # cold = reached only through unlikely edges (GCC's probability <= --edge, i.e. __builtin_expect's 10%
    # and below) or from cold blocks (greatest fixpoint), or estimated below --freq of the entry count
    num = [int(re_block.match(body[s]).group(1)) for s, e in blocks]
    idx = dict((nb, bi) for bi, nb in enumerate(num))
    preds = [[] for _ in info]
    for bi, (s, e) in enumerate(blocks):
        for l in body[s:e]:
            if l.startswith("@ PRED:"):
                for m in re_pred.finditer(l):
                    src, pr = m.group(1), m.group(2)
                    p = 1.0 if pr == "always" else 0.0 if pr == "never" else float(pr[:-1]) / 100.0
                    if m.group(3) not in (None, "guessed"):
                        p = 1.0  # 'adjusted': switch edges (an entry of a function-tier dispatch), never cold
                    preds[bi].append((idx.get(int(src)) if src.isdigit() else None, p))
                break
    # --edge-freq F: a block reached only through unlikely edges is cold only when GCC also estimates it to run
    # less than F times per entry of the function (generated blocks: no limit; hand-written code has loops and
    # shared decline paths, where several 2-5% edges add up to a block that runs in a third of the calls)
    cold = [bi > 0 and not info[bi]["pinned"] and (edge_freq is None or info[bi]["count"] < edge_freq * entry)
            for bi in range(len(info))]
    changed = True
    while changed:
        changed = False
        for bi in range(1, len(info)):
            if not cold[bi] or info[bi]["count"] < freq_max * entry and not info[bi]["pinned"]:
                continue
            if not preds[bi]:
                cold[bi] = False; changed = True; continue
            for src, p in preds[bi]:
                if p > edge_max and (src is None or not cold[src]):
                    cold[bi] = False; changed = True; break
    mv = [False] * len(info)
    for bi in range(1, len(info)):
        mv[bi] = cold[bi] or (info[bi]["count"] < freq_max * entry and not info[bi]["pinned"])
    if os.environ.get("COLDSPLIT_DUMP"):
        # tools/layout/blockprof.py reads this: per block the function, GCC's block number, moved (1/0), count / entry
        # count, instructions, pinned
        with open(os.environ["COLDSPLIT_DUMP"], "a") as fh:
            for bi in range(len(info)):
                fh.write("%s %d %d %.6f %d %d\n" % (name, num[bi], 1 if mv[bi] else 0, info[bi]["count"] / entry,
                                                    sum(1 for l in info[bi]["code"] if is_insn(l)), 1 if info[bi]["pinned"] else 0))
    if not any(mv):
        return [], None  # nothing to move: unchanged
    # labels of blocks (first label line before the first instruction)
    labels = []
    for b in info:
        lab = None
        for l in b["code"]:
            m = re_label.match(l)
            if m:
                lab = m.group(1); break
            if is_insn(l):
                break
        labels.append(lab)

    def ensure_label(bi):
        if labels[bi] is None:
            lab = new_label()
            code = info[bi]["code"]
            k = 0
            while k < len(code) and (code[k].startswith("@") or code[k].startswith("\t.align") or code[k].startswith("\t.p2align")):
                k += 1
            code.insert(k, lab + ":")
            labels[bi] = lab
        return labels[bi]

    def last_insn(bi):
        for l in reversed(info[bi]["code"]):
            if is_insn(l):
                return l
        return ""

    hot, cold = [], []
    n = len(info)
    # fall-through fixes: block bi followed (in GCC's order) by a block in the other section
    tails = [[] for _ in range(n)]
    for bi in range(n - 1):
        if mv[bi] != mv[bi + 1] and not uncond_end(last_insn(bi)):
            tails[bi].append("\tb\t%s" % ensure_label(bi + 1))
            st["added_b"] += 1
    for bi in range(n):
        if mv[bi] and bi == n - 1 and not uncond_end(last_insn(bi)):
            return skip("last block falls off the end")
    # moved blocks: rewrite pool references to local copies
    cold_pool_seq = [0]
    for bi in range(n):
        b = info[bi]
        if not mv[bi]:
            hot.extend(b["code"]); hot.extend(tails[bi]); hot.extend(b["pool"])
            st["kept_insns"] += sum(1 for l in b["code"] if is_insn(l))
            continue
        copies = []
        newcode = []
        dist = 0    # bytes of moved code so far (an ARM instruction is 4)
        refs = []   # per pending copy: (dist at its load, a vldr)
        for l in b["code"]:
            if is_insn(l):
                if refs and any(dist - d > (VLDR_REACH if v else LDR_REACH) for d, v in refs):
                    # a moved block longer than a pc-relative load reaches (vldr 1020 bytes, ldr 4095): the
                    # copies made so far go here, jumped over
                    lab = new_label()
                    newcode.append("\tb\t%s" % lab)
                    newcode.append("\t.align\t2")
                    for cl, words in copies:
                        newcode.append(cl + ":")
                        newcode.extend(words)
                        st["pool_words"] += len(words)
                    newcode.append(lab + ":")
                    st["added_b"] += 1
                    st["mid_pools"] = st.get("mid_pools", 0) + 1
                    copies, refs = [], []
                m = re_ldrpool.match(l)
                if m:
                    op, reg, lab, off = m.group(1), m.group(2), m.group(3), int(m.group(4) or 0)
                    if lab not in pools or off % 4:
                        return skip("pool reference " + lab)
                    pid, w0 = pools[lab]
                    nw = 2 if (op.startswith("vldr") and reg.startswith("d")) or op == "ldrd" else 1
                    words = pool_words[pid][w0 + off // 4: w0 + off // 4 + nw]
                    if len(words) != nw:
                        return skip("pool reference past the pool")
                    cold_pool_seq[0] += 1
                    cl = "%s_%d" % (new_label(), cold_pool_seq[0])
                    copies.append((cl, words))
                    refs.append((dist, op.startswith("vldr")))
                    l = "\t%s\t%s, %s" % (op, reg, cl)
                else:
                    # any other reference to a pool label in moved code: give up on this function
                    for r in re_ref.findall(l):
                        if r in pools:
                            return skip("other pool use")
                st["moved_insns"] += 1
                dist += 4
            newcode.append(l)
        st["moved_blocks"] += 1
        hot.extend(b["pool"])
        cold.extend(newcode)
        cold.extend(tails[bi])
        if copies:
            # the copies go right after this block; if it can fall through to the next moved block, jump over them
            if bi + 1 < n and mv[bi + 1] and not uncond_end(newcode_last(newcode, tails[bi])):
                cold.append("\tb\t%s" % ensure_label(bi + 1))
                st["added_b"] += 1
            cold.append("\t.align\t2")
            for cl, words in copies:
                cold.append(cl + ":")
                cold.extend(words)
                st["pool_words"] += len(words)
    return hot, cold


def newcode_last(code, tail):
    for l in reversed(code + tail):
        if is_insn(l):
            return l
    return ""


out = []
coldparts = []
k = 0
N = len(lines)
while k < N:
    l = lines[k]
    m = re_sec.match(l)
    if not m:
        out.append(l); k += 1
        continue
    name = m.group(1)
    # find the function's first block and its .size
    j = k + 1
    while j < N and not re_block.match(lines[j]) and not re_sec.match(lines[j]) and not re_size.match(lines[j]):
        j += 1
    e = j
    while e < N and not re_size.match(lines[e]) and not re_sec.match(lines[e]):
        e += 1
    if j >= N or not re_block.match(lines[j]) or e >= N or not re_size.match(lines[e]) or re_size.match(lines[e]).group(1) != name:
        out.extend(lines[k:j if j > k else k + 1]); k = j if j > k else k + 1
        continue
    st["funcs"] += 1
    cur_name[0] = name
    res = split_function(name, presplit(lines[j:e]))
    if res is None or res[1] is None:
        out.extend(lines[k:e]); k = e
        continue
    hot, cold = res
    st["split"] += 1
    out.extend(lines[k:j]); out.extend(hot)
    k = e
    coldparts.append((name, cold))

# the cold parts, at the end of the file: one section .coldtext.F per function F (as -ffunction-sections
# does for .text.F), so that the link's section ordering file can place them (source/platform/3ds/textorder.ld:
# after all hot code; build/linkorder_fast.ld: those of the executed functions right after the ordered hot code)
if coldparts:
    for name, cold in coldparts:
        out.append("\t.section\t.coldtext.%s,\"ax\",%%progbits" % name)
        out.append("\t.align\t2")
        out.append("\t.syntax unified")
        out.append("\t.arm")
        out.append("\t.type\t%s.cold, %%function" % name)
        out.append("%s.cold:" % name)
        out.extend(cold)
        out.append("\t.size\t%s.cold, .-%s.cold" % (name, name))

open(dst, "w", encoding="utf-8", errors="surrogateescape").write("\n".join(out).rstrip("\n") + "\n")
msg = ("coldsplit %s: %d functions, %d split, %d left alone (%s); %d blocks moved, %d of %d instructions (%.1f%%), "
       "%d branches added, %d pool words copied, %d pinned blocks, edge <= %g, freq < %g" %
       (src.split("/")[-1], st["funcs"], st["split"], st["skipped"],
        ", ".join("%s %d" % kv for kv in sorted(st["skip_reasons"].items(), key=lambda kv: -kv[1])) or "-",
        st["moved_blocks"], st["moved_insns"], st["moved_insns"] + st["kept_insns"],
        100.0 * st["moved_insns"] / max(1, st["moved_insns"] + st["kept_insns"]), st["added_b"], st["pool_words"], st.get("pinned", 0), edge_max, freq_max))
if edge_freq is not None:
    msg += ", edge-freq < %g" % edge_freq
if st.get("presplit"):
    msg += ", %d mid-block pools cut" % st["presplit"]
if st.get("mid_pools"):
    msg += ", %d pools of copies inside long moved blocks" % st["mid_pools"]
print(msg)
if verbose:
    for n, r in skipped_funcs:
        print("  left alone: %s (%s)" % (n, r))
if stats_path:
    with open(stats_path, "a") as f:
        f.write(msg + "\n")

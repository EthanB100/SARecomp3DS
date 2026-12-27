#!/usr/bin/env python3
"""Hot/cold splitting of GCC's ARM assembly for the generated recompiler files and the hand-written natives.

usage: python -I tools/layout/coldsplit.py IN.s OUT.s [--freq F] [--edge-freq F] [--stats FILE] [--verbose]
                                           [--order FILE] [--no-guess] [--marks]

Two rules decide which blocks move: GCC's own guess (below), and, with --order, counts of the real game ("The order by
counts", docs/design/code-order.md) for every function that has them.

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

The order by counts (--order FILE, made by tools/layout/blockorder.py from the finished program's runs over captured
pictures of the game; game-derived, it stays in build/). FILE names functions by a hash of their name and their code
(identity(): label numbers, constants and comments left out) and gives for each the blocks that run, in the order to
place them. For such a function the guess is not asked: the blocks named stay in .text.F in that order, all others go to
.coldtext.F. The flow of control is the text's: a block goes on to the one behind it unless it ends in a jump that is
always taken, and whatever moves, that stays so:
- `b<cc> .Lx` before blocks that left: turned round (`b<not cc> .Lcold`), when .Lx now comes next;
- a jump to what now comes next goes; a block whose follower went elsewhere gets a jump to it;
- both parts get literal pools of their own, with only the words they load, where the code does not run into them;
- a switch table's entries whose target left point at a jump behind the dispatch.
A function whose hash is not in FILE (its code changed since the counts were made) is split by the guess, or stays as
GCC wrote it with --no-guess (the hand-written files): old counts cost speed, never behaviour. A function with
something this pass does not understand is left to the same.

--marks: a debug section (.debug_sablk, not loaded) says for every function its hash and where each block begins, so that
tools/layout/blockorder.py can turn addresses back into blocks.
"""
import hashlib
import os
import re
import sys

args = sys.argv[1:]
freq_max = 0.0
edge_max = 0.105
edge_freq = None
stats_path = None
verbose = False
order_path = None
guess = True
marks = False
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
    elif args[i] == "--order":
        order_path = args[i + 1]; i += 2
    elif args[i] == "--order-id":  # the order file's hash: for make and the store of kept objects, not read here
        i += 2
    elif args[i] == "--no-guess":
        guess = False; i += 1
    elif args[i] == "--marks":
        marks = True; i += 1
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
re_adr = re.compile(r'^\tadr\t(\w+), (\.L\w+)(?:\+(\d+))?$')  # with `ldrd rX, [the register]` behind it: a two-word constant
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


def close_asm(code):
    """What closes an asm statement that is still open behind these lines. GCC writes `.arm`, `.syntax unified` only in front
    of the next instruction: when the statement ends its block, that is in the block behind it, and another block may come
    next now. In the old syntax the assembler refuses `ldrbne`, `strbeq`, `movsne` and the like."""
    at = next((l for l in reversed(code) if l in ("\t.syntax divided", "\t.syntax unified")), None)
    return ["\t.arm", "\t.syntax unified"] if at == "\t.syntax divided" else []


def uncond_end(l):
    """True only when l certainly never falls through."""
    m = l.split("\t")
    if len(m) < 2:
        return False
    op = m[1]
    ops = m[2] if len(m) > 2 else ""
    if op == "b":  # (a label with a number is an asm statement's own, maybe the one behind its last instruction)
        return not re.match(r"\s*\d+[bf]\b", ops)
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
    behind = []  # labels behind the last block's pool
    for j, s in enumerate(starts):
        e = starts[j + 1] if j + 1 < len(starts) else len(body)
        blk = body[s:s + 1] + behind + body[s + 1:e]
        st["skip_labels"] = st.get("skip_labels", 0) + len(behind)
        behind = []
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
        # a pool at the block's end with a label behind it (`b .Lskip`, the pool, `.Lskip:`, then the next `@ BLOCK`): the
        # block's last jump leads there, so the label is the next block's and goes where that one goes
        k = len(blk)
        while k and (re_label.match(blk[k - 1]) or is_quiet(blk[k - 1]) or is_align(blk[k - 1])):
            k -= 1
        if k and blk[k - 1].startswith("\t.word\t") and j + 1 < len(starts):
            behind = [l for l in blk[k:] if re_label.match(l)]
            blk = blk[:k] + [l for l in blk[k:] if not re_label.match(l)]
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
    # a jump to a label among the pools would lead to whatever the other blocks leave behind that pool
    if any(is_insn(l) and re_branch.match(l) and re_branch.match(l).group(1) in pools for b in info for l in b["code"]):
        return skip("a jump behind a pool")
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
            hot.extend(b["code"]); hot.extend(close_asm(b["code"])); hot.extend(tails[bi]); hot.extend(b["pool"])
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
                    nw = 2 if (op.startswith("vldr") and reg.startswith("d")) or op.startswith("ldrd") else 1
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
        cold.extend(close_asm(newcode))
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


# ---------------------------------------------------------------------------------------------------------------------
# The order by counts (--order, --marks)

ORDER_FORMAT = "sablk 1"  # part of every hash: change it when blocks() cuts a function differently
re_cond = re.compile(r'^\tb(eq|ne|cs|hs|cc|lo|mi|pl|vs|vc|hi|ls|ge|lt|gt|le)\t(\.L\w+)$')
re_jump = re.compile(r'^\tb\t(\.L\w+)$')
re_entry = re.compile(r'^(\t\.(byte|2byte|4byte|word|hword|short)\t\()(\.L\w+)-(\.L\w+)-4\)/4$')
re_dispatch = re.compile(r'^\tadd\tpc, pc, \w+, lsl #2$')
re_clone = re.compile(r'\.(constprop|isra|part|lto_priv)\.\d+')
INVERSE = dict(eq="ne", ne="eq", cs="cc", cc="cs", hs="lo", lo="hs", mi="pl", pl="mi", vs="vc", vc="vs", hi="ls", ls="hi",
               ge="lt", lt="ge", gt="le", le="gt")


class Left(Exception):
    """a function this pass leaves alone, and why"""


def is_align(l):
    return l.startswith("\t.align") or l.startswith("\t.p2align")


def is_quiet(l):
    """a comment or an empty line"""
    return not l or l.startswith("@") or l.startswith("\t@")


def blocks(body):
    """[(first line, the line of its `@ BLOCK` comment or None)] of the function's blocks: GCC's, and the code behind a
    literal pool in the middle of one (presplit() above) as a block of its own."""
    out = []
    insec = pool = False
    n = len(body)
    k = 0
    while k < n:
        l = body[k]
        if re_block.match(l):
            out.append((k + 1, k))
            pool = False
        elif l.startswith("\t.section\t"):
            insec = l.split("\t")[2].startswith(".rodata")
        elif insec or is_quiet(l) or is_align(l):
            pass
        elif l.startswith("\t.word\t"):
            pool = True
        elif pool:  # a label or code behind a pool: labels that belong to more of it are passed
            j = k
            while j < n and (re_label.match(body[j]) or is_quiet(body[j]) and not re_block.match(body[j]) or is_align(body[j])):
                j += 1
            if j < n and body[j].startswith("\t.word\t"):
                k = j
                continue
            if j >= n or re_block.match(body[j]):
                k = j
                continue
            out.append((k, None))
            pool = False
        k += 1
    return out


def identity(name, body, nblocks):
    """The function's hash: its name and code, without what a change elsewhere in the file moves (label numbers, the
    numbers of clones, constants, comments with GCC's guesses)."""
    num = {}

    def lab(m):
        return "L%d" % num.setdefault(m.group(0), len(num))

    h = hashlib.sha256(("%s\n%s\n%d\n" % (ORDER_FORMAT, re_clone.sub(r".\1", name), nblocks)).encode("utf-8", "surrogateescape"))
    keep = []
    for l in body:
        if l.startswith("@"):
            if re_block.match(l):
                keep.append("#")
            continue
        m = re_ldrpool.match(l)
        if m:
            keep.append("%s %s P" % (m.group(1), m.group(2)))
            continue
        c = l.find("@")
        if c >= 0:
            l = l[:c].rstrip()
        if not l or l.startswith("\t.word\t") or is_align(l) or l.isspace():
            continue
        if "." in l:
            l = re_clone.sub(r".\1", re_ref.sub(lab, l))
        keep.append(l)
    h.update("\n".join(keep).encode("utf-8", "surrogateescape"))
    return h.hexdigest()[:16]


class Block:
    __slots__ = ("code", "labels", "table", "last", "kind", "to", "size", "head")


def understand(name, body, starts):
    """(the blocks, {pool label: (words of its pool, index)}), or Left."""
    B, pools, behind = [], {}, []
    for j, (s, head) in enumerate(starts):
        e = starts[j + 1] if j + 1 < len(starts) else None
        e = len(body) if e is None else e[1] if e[1] is not None else e[0]
        b = Block()
        b.code, b.table, b.head = [x + ":" for x in behind], None, body[head] if head is not None else "@ BLOCK (behind a pool)"
        pool, behind = None, []
        k = s
        while k < e:
            l = body[k]
            if l.startswith("\t.section\t"):
                z = k + 1
                while z < e and not body[z].startswith("\t.section\t"):
                    z += 1
                c = [x for x in b.code if not is_quiet(x)]
                if not l.startswith("\t.section\t.rodata") or z >= e or body[z] != "\t.section\t.text." + name \
                        and body[z] != '\t.section\t.text.%s,"ax",%%progbits' % name:
                    raise Left("another section inside")
                if b.table or pool is not None or len(c) < 3 or c[-1] != "\tnop" or not re_label.match(c[-2]) or not re_dispatch.match(c[-3]):
                    raise Left("a switch of another form")
                index = c[-3].split(", ")[2]
                load = next((x for x in reversed(c[:-3]) if re.match(r"\tldr(b|h|sh|sb)?\t%s, " % index, x)), "\tldrsb")
                if load.startswith("\tldrsb"):  # a way lies before the switch. The assembler takes 128 to 255 for such a byte too, a wrong way
                    raise Left("a switch table with signed bytes")
                anchor = re_label.match(c[-2]).group(1)
                for x in body[k + 1:z]:
                    m = re_entry.match(x)
                    if not (m and m.group(4) == anchor or re_label.match(x) or is_quiet(x) or is_align(x)):
                        raise Left("a switch table of another form")
                b.table = dict(lines=body[k:z], anchor=anchor)
                k = z + 1
                continue
            if l.startswith("\t.word\t"):
                if pool is None:
                    pool, at = [], []
                    while b.code and (re_label.match(b.code[-1]) or is_align(b.code[-1]) or is_quiet(b.code[-1])):
                        x = b.code.pop()
                        if re_label.match(x):
                            at.append(x)
                    for x in at:
                        pools[x[:-1]] = (pool, 0)
                pool.append(l)
            elif pool is not None:
                if re_label.match(l):
                    pools[l[:-1]] = (pool, len(pool))
                elif not (is_quiet(l) or is_align(l)):
                    raise Left("a line in a pool: " + l.strip()[:20])
            else:
                b.code.append(l)
            k += 1
        if pool is not None and j + 1 < len(starts):  # labels behind the pool (`b .Lskip`, the pool, `.Lskip:`) are the next block's
            behind = [x for x, (p, at) in pools.items() if p is pool and at == len(pool)]
            for x in behind:
                del pools[x]
        B.append(b)
    where = {}
    for i, b in enumerate(B):
        b.labels, b.last, b.size, inasm = [], None, 0, False
        for q, l in enumerate(b.code):
            if is_quiet(l) or is_align(l):
                continue
            m = re_label.match(l)
            if m:
                if b.table and m.group(1) == b.table["anchor"]:
                    continue
                if b.last is not None:
                    raise Left("a label inside a block")
                b.labels.append(m.group(1))
                where[m.group(1)] = i
                continue
            if l in ASM_WRAP or inasm and l.strip() in (".arm", ".syntax unified"):
                inasm = l == "\t.syntax divided" or inasm and l != "\t.syntax unified"
                continue
            t = l.strip()
            if re.match(r"^\d+:$", t) and inasm:
                continue
            if t.startswith(".") and not t.startswith(".inst\t"):
                raise Left("a directive: " + t.split("\t")[0][:20])
            if not l.startswith("\t") and not inasm:
                raise Left("a line of another form")
            ops = re.sub(r"\{[^}]*\}", "{}", t)
            m = re_adr.match(l)
            if m and not any(re.match(r"\tldrd\t\w+, \[%s\]$" % m.group(1), x) for x in b.code[q + 1:q + 2]):
                raise Left("the address of a constant")
            if re.search(r"\bpc\b", ops) and not re.match(r"^ldr\w*\tpc, \[(?!pc)", ops) \
                    and not (b.table and re_dispatch.match(l)) or t.startswith("adr") and not m:
                raise Left("the program counter as an operand")
            m = pool_load(l)
            if m and m[2] not in pools or not m and any(r in pools for r in re_ref.findall(l)):
                raise Left("a pool used in another way")
            b.size += 4 * (1 + t.count(";"))
            b.last = (q, inasm)
    n = len(B)
    for i, b in enumerate(B):
        l = b.code[b.last[0]] if b.last else ""
        c = None if not b.last or b.last[1] or b.table else re_cond.match(l) or re_jump.match(l)
        b.to = c.group(c.lastindex) if c else None
        b.kind = "end" if b.table else ("cond" if c.lastindex == 2 else "jump") if c else "end" if b.last and uncond_end(l) else "fall"
        if b.to is not None and b.to not in where:
            raise Left("a jump out of the function's blocks")
        if b.kind == "cond" and i + 1 == n:
            raise Left("the last block runs on")
        if b.table:
            for x in b.table["lines"]:
                m = re_entry.match(x)
                if m and m.group(3) not in where:
                    raise Left("a switch to a place outside")
    return B, pools, where


def pool_load(l):
    """(instruction, register, pool label, bytes behind it, words) of a load from a literal pool or of a two-word constant's address"""
    m = re_adr.match(l)
    if m:
        return "adr", m.group(1), m.group(2), int(m.group(3) or 0), 2
    m = re_ldrpool.match(l)
    if m:
        op, reg = m.group(1), m.group(2)
        return op, reg, m.group(3), int(m.group(4) or 0), 2 if op.startswith("vldr") and reg.startswith("d") or op.startswith("ldrd") else 1


def reach(op):
    """bytes from a load to its word: the instruction's own limit, less a margin"""
    return 960 if op.startswith("vldr") or op == "adr" else 200 if op.startswith(("ldrd", "ldrh", "ldrs")) else 3950


def place(B, pools, where, seq, mark, tables):
    """The lines of one part of the function: the blocks of seq one behind the other, with literal pools of its own.
    The switch tables go to tables (block: lines)."""
    def label(i):
        if not B[i].labels:
            B[i].labels.append(new_label())
        return B[i].labels[0]

    # 1. every block's last instruction for what now comes behind it
    items = []  # per block: [lines, jump added or None, whether nothing runs out of its end]
    for k, i in enumerate(seq):
        b = B[i]
        nx = seq[k + 1] if k + 1 < len(seq) else None
        code, add = b.code, None
        if b.kind == "jump" and nx is not None and where[b.to] == nx:
            code = [l for q, l in enumerate(code) if q != b.last[0]]
            st["dropped"] += 1
        elif b.kind == "cond" and nx != i + 1:
            if nx is not None and where[b.to] == nx:
                m = re_cond.match(code[b.last[0]])
                code = list(code)
                code[b.last[0]] = "\tb%s\t%s" % (INVERSE[m.group(1)], label(i + 1))
                st["turned"] += 1
            else:
                add = label(i + 1)
        elif b.kind == "fall" and nx != i + 1 and i + 1 < len(B):
            add = label(i + 1)
        if add:
            st["added_b"] += 1
        items.append([code, add, bool(add) or b.kind == "end" or b.kind == "jump" and code is b.code])
    # 2. where each block would stand without the pools: how far it is to the next place where words can stand
    size = [B[i].size + (4 if items[k][1] else 0) for k, i in enumerate(seq)]
    after = []  # bytes from the end of block k to the end of the next block that nothing runs out of
    d = 0
    for k in reversed(range(len(seq))):
        after.append(d)
        d = size[k] + (0 if items[k][2] else d)
    after.reverse()
    loads = [sum(1 for l in items[k][0] if pool_load(l)) for k in range(len(seq))]
    ahead = []
    d = 0
    for k in reversed(range(len(seq))):
        ahead.append(d)
        d = loads[k] + (0 if items[k][2] else d)
    ahead.reverse()
    # 3. the lines
    out = []
    pend = {}   # words -> [label, position of the first load, reach]
    done = {}   # words -> (label, position), pools already written
    pos_ = [0]

    def words():
        return 4 * sum(len(w) for w in pend) + 12

    def deadline():
        return min((p + r for _, p, r in pend.values()), default=1 << 40)

    def dump(jump):
        if not pend:
            return
        if jump:
            lab = new_label()
            out.append("\tb\t" + lab)
            pos_[0] += 4
            st["mid_pools"] = st.get("mid_pools", 0) + 1
        two = [w for w in pend if len(w) == 2]
        out.append("\t.align\t%d" % (3 if two else 2))
        pos_[0] += 4 if two else 0
        for w in two + [w for w in pend if len(w) != 2]:
            out.append(pend[w][0] + ":")
            out.extend(w)
            done[w] = (pend[w][0], pos_[0])
            pos_[0] += 4 * len(w)
            st["pool_words"] += len(w)
        pend.clear()
        if jump:
            out.append(lab + ":")

    for k, i in enumerate(seq):
        b = B[i]
        code, add, shut = items[k]
        out.append(b.head)
        if mark:
            out.append("%s_%d:" % (mark, i))
        body = [l for l in code if not is_align(l)]
        # labels that this block got late stand in front of everything else
        out.extend(l + ":" for l in b.labels if l + ":" not in body)
        fixed = len(body)
        if b.table:  # the dispatch, its anchor and the table stay together
            fixed = max(q for q, l in enumerate(body) if re_dispatch.match(l))
        inasm = False
        for q, l in enumerate(body):
            m = None if inasm else pool_load(l)
            if l in ASM_WRAP:
                if l == "\t.syntax divided" and q <= fixed:  # nothing can stand inside an asm statement: look past it
                    n = 0
                    while q + n + 1 < len(body) and body[q + n + 1] != "\t.syntax unified":
                        n += 1
                    if pos_[0] + 4 * n + words() + 24 > deadline():
                        dump(True)
                inasm = l == "\t.syntax divided" or inasm and l != "\t.syntax unified"
            elif not is_quiet(l) and not re_label.match(l) and not (inasm and l.strip().startswith(".")):
                if not inasm and q <= fixed and pos_[0] + words() + (64 if q == fixed else 24) > deadline():
                    dump(True)
                if m:
                    op, reg, lab, o, n = m
                    pool, first = pools[lab]
                    w = tuple(pool[first + o // 4:first + o // 4 + n])
                    if o % 4 or len(w) != n:
                        raise Left("a load past its pool")
                    r = reach(op)
                    if w in done and pos_[0] - done[w][1] < r:
                        lab = done[w][0]
                    else:
                        if w not in pend:
                            pend[w] = [new_label(), pos_[0], r]
                        elif pos_[0] + r < pend[w][1] + pend[w][2]:
                            pend[w][1], pend[w][2] = pos_[0], r
                        lab = pend[w][0]
                    l = "\t%s\t%s, %s" % (op, reg, lab)
                pos_[0] += 4 * (1 + l.count(";"))
            out.append(l)
        if inasm:
            out.extend(close_asm(body))
        if b.table:
            later, d = {}, 0  # the targets behind the dispatch, in reach
            for z in range(k + 1, len(seq)):
                for l in B[seq[z]].labels:
                    later[l] = d
                d += size[z] + 4 * loads[z] + 16
            far = {}
            for l in b.table["lines"]:
                m = re_entry.match(l)
                if m:
                    t = m.group(3)
                    if later.get(t, 1 << 30) > (600 if m.group(2) == "byte" else 60000 if m.group(2) in ("2byte", "hword", "short") else 1 << 20):
                        t = far.setdefault(t, new_label())
                    l = "%s%s-%s-4)/4" % (m.group(1), t, m.group(4))
                tables.setdefault(i, []).append(l)
            for t, l in far.items():
                out.append(l + ":")
                out.append("\tb\t" + t)
                pos_[0] += 4
                st["table_jumps"] += 1
        if add:
            out.append("\tb\t" + add)
            pos_[0] += 4
        if shut and pend and k + 1 < len(seq):
            # the next place for words is after[k] bytes on, with up to ahead[k] words more: too far for a load behind us?
            if pos_[0] + after[k] + words() + 8 * ahead[k] + 64 > deadline():
                dump(False)
    dump(False)
    return out


def order_function(name, body, starts, seq, mark):
    """(hot lines, cold lines) with the blocks of seq in the hot part, or Left"""
    B, pools, where = understand(name, body, starts)
    inhot = set(seq)
    rest = [i for i in range(len(B)) if i not in inhot]
    st["kept_insns"] += sum(B[i].size for i in seq) // 4
    st["moved_insns"] += sum(B[i].size for i in rest) // 4
    st["moved_blocks"] += len(rest)
    tables = {}
    hot = place(B, pools, where, seq, mark, tables)
    cold = place(B, pools, where, rest, mark, tables) if rest else []
    # a label that a block got only while the other part was written
    for part, lines_ in ((seq, hot), (rest, cold)):
        have = set(lines_)
        miss = {i: [l for l in B[i].labels if l + ":" not in have] for i in part}
        if any(miss.values()):
            out, k = [], 0
            heads = iter(part)
            for l in lines_:
                out.append(l)
                if re_block.match(l) or l == "@ BLOCK (behind a pool)":
                    out.extend(x + ":" for x in miss[next(heads)])
            lines_[:] = out
    # the switch tables behind the hot part, in GCC's order: the read-only data stays as it was
    if tables:
        for i in sorted(tables):
            hot.extend(tables[i])
        hot.append("\t.section\t.text." + name)
    return hot, cold


def sequence(text, n):
    """"0-3,7,5" -> [0, 1, 2, 3, 7, 5]; None when it is no order of a function of n blocks"""
    out = []
    try:
        for p in text.split(","):
            a, _, z = p.partition("-")
            out.extend(range(int(a), int(z or a) + 1))
    except ValueError:
        return None
    return out if out and out[0] == 0 and len(set(out)) == len(out) and max(out) < n else None


order = {}
if order_path:
    for l in open(order_path, encoding="utf-8"):
        w = l.split()
        if len(w) >= 3 and not l.startswith("#"):
            order[w[0], int(w[1])] = w[2]
st.update(turned=0, dropped=0, table_jumps=0, ordered=0, unknown=0, order_left={})
records = []  # --marks: (function, hash, number of blocks, prefix of its marks)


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
    body = lines[j:e]
    res = None
    if order or marks:
        starts = blocks(body)
        ident = identity(name, body, len(starts))
        mark = ".LSB%d" % len(records) if marks else None
        seq = order.get((ident, len(starts)))
        if order and seq is None:
            st["unknown"] += 1
        seq = sequence(seq, len(starts)) if seq else None
        if seq:
            keep = dict((kv, st[kv]) for kv in st if isinstance(st[kv], int))
            try:
                res = order_function(name, body, starts, seq, mark)
                st["ordered"] += 1
            except Left as why:
                st.update(keep)
                st["order_left"][str(why)] = st["order_left"].get(str(why), 0) + 1
                skipped_funcs.append((name, "by counts: " + str(why)))
        if marks:
            records.append((name, ident, len(starts), mark))
            if res is None:
                for i in reversed(range(len(starts))):
                    body.insert(starts[i][0], "%s_%d:" % (mark, i))
    if res is None:
        res = split_function(name, presplit(body)) if guess else None
    if res is None or res[1] is None:
        out.extend(lines[k:j]); out.extend(body); k = e
        continue
    hot, cold = res
    st["split"] += 1
    out.extend(lines[k:j]); out.extend(hot)
    k = e
    if cold:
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

# --marks: per file "SABK", the name's length in words, the name; per function its address, its cold part's (0: none),
# the hash, the number of blocks, and for every block its place in words from the function's start (or, with the top bit,
# from the cold part's). A debug section by its name: the linker leaves a dropped function's address 0 in it.
if records:
    while out and not out[-1]:
        out.pop()
    at = {}
    part = 0
    for l in out:
        if l.startswith("\t.section\t"):
            part = 0x8000 if l.startswith("\t.section\t.coldtext.") else 0
        elif l.startswith(".LSB"):
            at[l[:-1]] = part
    split_names = set(n for n, _ in coldparts)
    file_name = next((l.split('"')[1] for l in lines if l.startswith("\t.file\t\"")), "?").replace("\\", "/").split("/")[-1].rsplit(".", 1)[0]
    raw = file_name.encode() + b"\0" * (4 - len(file_name.encode()) % 4)
    out.append('\t.section\t.debug_sablk,"",%progbits')
    out.append("\t.align\t2")
    out.append("\t.word\t0x4B424153, %d" % (len(raw) // 4))
    out.append('\t.ascii\t"%s"' % "".join("\\%03o" % c for c in raw))
    for name, ident, n, mark in records:
        here = [mark + "_%d" % i for i in range(n)]
        if n > 30000 or any(x not in at for x in here):
            n, here = 0, []
        out.append("\t.word\t%s, %s, 0x%s, 0x%s, %d" % (name, name + ".cold" if name in split_names else "0", ident[:8], ident[8:], n))
        for i in range(0, n, 8):
            out.append("\t.2byte\t" + ", ".join("(%s-%s)/4+%d" % (x, name + ".cold" if at[x] else name, at[x]) for x in here[i:i + 8]))
        if n % 2:
            out.append("\t.2byte\t0")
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
if st.get("skip_labels"):
    msg += ", %d labels behind a pool given to the next block" % st["skip_labels"]
if st.get("mid_pools"):
    msg += ", %d pools of copies inside long moved blocks" % st["mid_pools"]
if order_path:
    msg += "; by counts: %d functions, %d without (or changed since), %d left alone (%s), %d conditions turned, %d jumps gone, %d switch jumps" % (
        st["ordered"], st["unknown"], sum(st["order_left"].values()),
        ", ".join("%s %d" % kv for kv in sorted(st["order_left"].items(), key=lambda kv: -kv[1])) or "-", st["turned"], st["dropped"], st["table_jumps"])
print(msg)
if verbose:
    for n, r in skipped_funcs:
        print("  left alone: %s (%s)" % (n, r))
if stats_path:
    with open(stats_path, "a") as f:
        f.write(msg + "\n")

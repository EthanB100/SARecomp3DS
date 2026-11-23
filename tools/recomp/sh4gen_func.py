"""SH-4 function tier: a few hot guest functions as one C function per entry.

Used by tools/recomp/sh4recomp.py when it gets --funcs FILE (a list made by tools/recomp/sh4func_prof.py from a
block profile). Each function of the list is an entry block and the member blocks reachable from
it; all are blocks of the generated table (the same units, so the same code bytes and shapes).
The generator emits one C function per entry:

- the guest registers every member uses are C locals for the whole function, loaded once at
  entry (with the FPU-mode copy, the FR registers too: a second copy for FPSCR.PR = SZ = 0, as
  for v2 blocks);
- each member is its v2 code (sh4gen_v2.Gen.member) under a label; a static branch or a fall
  into another member is a goto, taken only where the dispatcher would run that member next
  (it fits the slice; no interrupt can be pending; no store since the entry hit watched code;
  source/core/recomp_func.h), after the interpreter's idle check on backward branches;
- every exit writes back what any path to it may have changed (a block-level may-write analysis
  over the members), sets the PC and the slice and chains (RECOMP_NEXT), as the member's v2 block
  does.

Calls, returns and computed jumps leave the function (their targets are other functions or entries).
At run time (source/core/recomp.c func_pick) the function replaces its entry block in the front
cache while every member's bytes match; otherwise the blocks run. Exact by construction: the
same instructions in the same order with the same slices, interrupt points and idle checks.

List format (one function per F or R line, its members on the M lines that follow):
    F <entry pc> <hash> <bytes>     a function entered at this block only
    R <pc> <hash> <bytes>           a function entered at any of its members (a switch on c->pc)
    M <pc> <hash> <bytes>
(hex pc and hash, decimal bytes: the member's entry in g_recomp_blocks.) A block that is the entry
of several functions gets the first one listed.
"""
import os
import re

import sh4gen_v2

FUNC_ABI = 2      # SH4FUNC_ABI; source/core/recomp_func.h RECOMP_FUNC_ABI (2: idle_back_fast takes c)
# Guest registers that stay C locals: those the hot members use (by the list's run counts), at most
# LOCAL_MAX, each used by members holding at least LOCAL_SHARE of the members' runs. The others are
# used where they live (c->r[k], through a #define of the local's name), so the compiler does not
# spill copies of them to its stack (load at entry, store at every exit) to make room.
LOCAL_MAX = 10
LOCAL_SHARE = 0.03


def idle_heads(path=None):
    """The idle-skip heads (source/core/idle_skip.c g_heads: every arrival there must reach the front
    cache, so no member branches to one by a goto). Read from the source, so the generator follows it;
    recomp.c func_init also drops a function with a member at a head (idle_skip_is_head)."""
    path = path or os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "source", "core", "idle_skip.c")
    src = open(path, encoding="utf-8").read()
    m = re.search(r"g_heads\[\]\s*=\s*\{(.*?)\n\};", src, re.S)
    if not m:
        raise SystemExit("sh4gen_func.py: no g_heads table in %s" % path)
    heads = set(int(x, 16) for x in re.findall(r"\.pc\s*=\s*0x([0-9A-Fa-f]+)u?", m.group(1)))
    if not heads:
        raise SystemExit("sh4gen_func.py: no head in %s's g_heads" % path)
    return heads


NO_GOTO = idle_heads()


def load_list(path):
    """([(nent, [member keys])], {key: runs}, {options}), key = (pc, hash, bytes): an F function
    has its first member as its one entry, an R function every member; runs: the profile's run
    count of a member (the M lines' optional fifth field); options: the O lines' words ("lean")."""
    out = []
    runs = {}
    opts = set()
    for line in open(path, encoding="utf-8"):
        p = line.split()
        if not p or p[0].startswith("#"):
            continue
        if p[0] == "O":
            opts.update(p[1:])
            continue
        key = (int(p[1], 16), int(p[2], 16), int(p[3]))
        if p[0] in ("F", "R"):
            out.append([p[0], [key]])
        elif p[0] == "M" and out:
            if len(p) > 4:
                runs[key] = int(p[4])
            if key not in out[-1][1]:
                out[-1][1].append(key)
    return [(1 if k == "F" else len(m), m) for k, m in out], runs, opts


class FuncGen:
    def __init__(self, g2, max_insns, COND, DELAYED, SPECIAL_END, NEEDS_CURPC):
        self.g2 = g2
        self.args = (max_insns, COND, DELAYED, SPECIAL_END, NEEDS_CURPC)
        self.dropped = []    # (entry pc, why)

    def _member(self, u, spec, rctx):
        max_insns, COND, DELAYED, SPECIAL_END, NEEDS_CURPC = self.args
        return self.g2.member(u["spc"], u["sub"], max_insns, COND, DELAYED, SPECIAL_END, NEEDS_CURPC, spec, u["stop"], rctx)

    def _info(self, u, spec):
        """Pass 1: the member's facts (its own register sets, successors, stores)."""
        dummy = {"labels": {}, "n": {}, "load": set(range(16)), "wb": set(), "uses_t": True, "t_wb": False,
                 "loadf": set(range(16)), "wbf": set()}
        g = self._member(u, spec, dummy)
        if g is None or g[1:4] != tuple(u["g"][1:4]):
            return None
        return g

    def function(self, fname, entry_fns, members, nent=1, no_goto=NO_GOTO, runs=None, lean=False):
        """members: the units, the first nent of them the entries (entry_fns: their blocks'
        function names, for an entry with c->irq_dirty set). One entry: the function starts with
        it; more: with a switch on c->pc. Returns (C text, units used (entries first), entries
        used) or None."""
        ut = self.g2.ut is not None and not self.g2.ut.slices   # the untimed set without slices (sh4recomp.py --untimed)
        ents = []
        byp = {}
        efn = {}                              # entry PC -> the block function of the variant kept
        for k, u in enumerate(members):
            if u["spc"] in byp:
                continue                      # one variant per PC: the first listed
            byp[u["spc"]] = u
            if k < nent:
                ents.append(u["spc"])
                efn[u["spc"]] = entry_fns[k]
        infos = {}
        for p in list(byp):
            g = self._info(byp[p], False)
            # not a member (branches to it leave the function): no v2 shape, or it writes FPSCR (the host
            # rounding mode follows FPSCR.RM, and the compiler may move floating-point code across the call)
            if g is None or g[5]["fpscr_write"]:
                del byp[p]
                if p in ents:
                    ents.remove(p)
                continue
            infos[p] = g[5]
        ents = [p for p in ents if p not in no_goto]
        if not ents:
            self.dropped.append((members[0]["spc"], "no entry with a v2 shape"))
            return None
        has_fpu = any(i["has_fpu"] for i in infos.values())
        copies = [("G", False)]
        if has_fpu:
            sinfos = {}
            for p, u in byp.items():
                g = self._info(u, True)
                if g is None:      # (the FPU copy has the same shape as the generic one)
                    sinfos = None
                    break
                sinfos[p] = g[5]
            if sinfos is not None:
                # lean: no generic copy; in another FPU mode the entry's block runs (exact either way)
                copies = [("S", True)] if lean else [("S", True), ("G", False)]
        # the guest registers that stay locals (LOCAL_MAX); without run counts all of them
        mem_regs = set()
        if runs:
            hot = {}
            tot = 0
            for p_, i_ in infos.items():
                r_ = runs.get((p_, byp[p_]["chash"], byp[p_]["g"][2]), 0)
                tot += r_
                for k_ in i_["U"] | i_["W"]:
                    hot[k_] = hot.get(k_, 0) + r_
            keep = sorted((k_ for k_ in hot if hot[k_] >= LOCAL_SHARE * tot), key=lambda k_: -hot[k_])[:LOCAL_MAX]
            mem_regs = set(hot) - set(keep)
        reach_all = set()
        parts = []
        for prefix, spec in copies:
            inf = infos if not spec else sinfos

            def succs(p):
                """Members a branch of p goes to by a goto (in the FPU copy only while the mode
                is still PR = SZ = 0 at the branch)."""
                i = inf[p]
                if spec and i["mode_end"] != "sz0":
                    return []
                return [t for t, ok in i["succ"] if ok and t in byp and t not in no_goto]
            reach = list(ents)
            seen = set(ents)
            k = 0
            while k < len(reach):
                for t in succs(reach[k]):
                    if t not in seen:
                        seen.add(t)
                        reach.append(t)
                k += 1
            reach_all |= seen
            # may-write analysis: what any path from an entry may have changed at a member's start
            mw = {p: set() for p in reach}
            mt = {p: False for p in reach}
            mf = {p: set() for p in reach}
            changed = True
            while changed:
                changed = False
                for p in reach:
                    i = inf[p]
                    ow, ot, of = mw[p] | i["W"], mt[p] or i["t_written"], mf[p] | i["FW"]
                    for t in succs(p):
                        if not ow <= mw[t] or (ot and not mt[t]) or not of <= mf[t]:
                            mw[t] |= ow
                            mt[t] = mt[t] or ot
                            mf[t] |= of
                            changed = True
            # every register any reachable member uses is loaded at entry, so every local always
            # holds the guest's value (and writing back one a path did not change is harmless)
            load = set()
            loadf = set()
            uses_t = False
            for p in reach:
                i = inf[p]
                load |= i["U"] | i["W"]
                loadf |= i["FU"] | i["FW"]
                uses_t = uses_t or i["uses_t"]
            load -= mem_regs
            labels = {p: "%s_%08X" % (prefix, p) for p in reach}
            nmap = {p: byp[p]["g"][1] for p in reach}
            # Constants across members: a member's code is generated as if nothing were known at its start
            # (sh4gen_v2's fold_scan puts barriers on the constant FPU operations it sees inside the block),
            # but in one C function the compiler sees what the members before it computed. Whatever a
            # member that branches here may leave as a known constant (a general register, FR, FPUL) gets
            # an opaque barrier at this member's start, so no FPU operation is folded at compile time in
            # round-to-nearest where the guest rounds to zero (sh4gen_v2's module doc).
            kin = {p: (set(), set(), False) for p in reach}
            for p in reach:
                R_, F_, fpul_ = inf[p]["fold_end"]
                for t in succs(p):
                    gr, fr, fu = kin[t]
                    kin[t] = (gr | set(R_), fr | set(F_), fu or fpul_ is not None)
            body = []
            for p in reach:
                i = inf[p]
                gr, fr, fu = kin[p]
                bars = ["__asm__(\"\" : \"+r\"(r%d));" % k for k in sorted(gr) if k in load or k in mem_regs]
                if spec:
                    bars += [sh4gen_v2.BARRIER_LOCAL % (k, k) for k in sorted(fr) if k in loadf]
                else:
                    bars += [sh4gen_v2.BARRIER_FR % (k, k) for k in sorted(fr)]
                if fu:
                    bars.append(sh4gen_v2.BARRIER_FPUL)
                rctx = {"labels": labels, "n": nmap, "load": load, "uses_t": uses_t, "loadf": loadf if spec else set(),
                        "wb": (mw[p] | i["W"]) - mem_regs, "t_wb": mt[p] or i["t_written"],
                        "wbf": (mf[p] | i["FW"]) if spec else set()}
                g = self._member(byp[p], spec, rctx)
                if g is None or g[1:4] != tuple(byp[p]["g"][1:4]):
                    self.dropped.append((members[0]["spc"], "member %08X changed shape" % p))
                    return None
                body.append("%s: {\n    %s%s\n    }" % (labels[p], " ".join(bars) + "\n    " if bars else "", g[0]))
            decl = " ".join("u32 r%d = c->r[%d];" % (r, r) for r in sorted(load))
            if uses_t:
                decl += " u32 T = c->sr & 1;"
            if spec and loadf:
                decl += " " + " ".join("f32 f%d = u2f(c->fr[%d]);" % (r, r) for r in sorted(loadf))
            if len(ents) > 1:
                decl += (" switch (c->pc) { " + " ".join("case 0x%08Xu: goto %s;" % (e, labels[e]) for e in ents)
                         + (" default: return; }" if ut else " default: c->slice_left = sl; return; }"))   # (never: func_pick gives only these PCs)
            parts.append((spec, decl, body))
        # the entry's own block instead (c->irq_dirty set at entry; lean: another FPU mode)
        if len(ents) == 1:
            fallback = "RECOMP_MUSTTAIL return %s(c);" % efn[ents[0]]
        else:
            fallback = ("switch (c->pc) { " + " ".join("case 0x%08Xu: RECOMP_MUSTTAIL return %s(c);" % (e, efn[e]) for e in ents)
                        + " default: return; }")
        out = ["if (UNLIKELY(c->irq_dirty)) { %s }" % fallback]
        if ut:   # untimed (sh4gen_v2.Untimed): no slice; the code watch's generation stays
            out += ["FUNC_STAT(entries);", "u32 gen0 = c->code_gen; (void)gen0;"]
        else:
            out += ["FUNC_STAT(entries);", "s32 sl = c->slice_left; u32 gen0 = c->code_gen; (void)gen0;"]
        # registers used where they live: the members' code names them like locals
        out += ["\n#define r%d (c->r[%d])" % (k_, k_) for k_ in sorted(mem_regs)]
        for spec, decl, body in parts:
            if spec:
                out.append("if (LIKELY(!(c->fpscr & (FPSCR_PR | FPSCR_SZ)))) {")
            else:
                out.append("{")
            out.append("    " + decl)
            out.append("    " + "\n    ".join(body))
            out.append("}")
        if len(parts) == 1 and parts[0][0]:
            out.append("{ %s }" % fallback)
        out += ["\n#undef r%d" % k_ for k_ in sorted(mem_regs)]
        order = list(ents) + sorted(p for p in reach_all if p not in ents)
        return "\n    ".join(out), [byp[p] for p in order], len(ents)


def file_header(gen_abi, untimed=0):
    """untimed: the untimed set's ABI bit (sh4gen_v2.UT_BIT or UT_SLICES; gen_abi already has it), 0 for the exact set."""
    return ("/* Generated by tools/sh4recomp.py%s (function tier, tools/sh4gen_func.py) - do not edit. */\n"
            "#define SH4GEN_ABI %d\n#define SH4FUNC_ABI %d\n"
            '#include "../core/sh4_ops.h"\n#include "../core/recomp.h"\n#include "../core/recomp_func.h"\n\n'
            % (" --untimed" if untimed else "", gen_abi, FUNC_ABI | untimed))


def table_source(gen_abi, funcs, untimed=0):
    """funcs: [(fname, [units], entries)] (entries first). The tables recomp.c resolves at start-up."""
    lines = ["/* Generated by tools/sh4recomp.py%s (function tier, tools/sh4gen_func.py) - do not edit. */"
             % (" --untimed" if untimed else ""),
             "#define SH4FUNC_ABI %d" % (FUNC_ABI | untimed), '#include "../core/recomp_func.h"', ""]
    for fname, _, _ in funcs:
        lines.append("void %s(Sh4 *c);" % fname)
    lines.append("")
    lines.append("const RecompFuncMember g_recomp_func_members[] = {")
    k = 0
    starts = []
    for fname, us, _ in funcs:
        starts.append(k)
        for u in us:
            lines.append("    {0x%08Xu, %du, 0x%08Xu}," % (u["spc"], u["g"][2], u["chash"]))
            k += 1
    lines.append("    {0, 0, 0}\n};")
    lines.append("const RecompFunc g_recomp_funcs[] = {")
    for (fname, us, ne), s in zip(funcs, starts):
        lines.append("    {%s, %du, %du, %du}," % (fname, s, len(us), ne))
    lines.append("    {0, 0, 0, 0}\n};")
    lines.append("const unsigned g_recomp_func_count = %d;" % len(funcs))
    return "\n".join(lines) + "\n"

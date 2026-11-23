#!/usr/bin/env python3
"""Choose the function tier's functions from a block profile.

usage: sh4func_prof.py --table source/recomp [--cats gameplay,cutscene] [--top 40] [--budget-kb N]
                       [--entries 3] [--switch] [--lean] [--norm] [--cover LIST ...]
                       [--keep-model [--keep-margin N] [--keep-param NAME=VALUE ...] [--keep-cats LIST]
                        [--keep-levels FILE ...] [--keep-nolink FILE] [--keep-report FILE]]
                       [--out build/trace/funcs.txt] PROFILE [PROFILE ...]

PROFILE: the SA_BLKPROF output of a host replay with a -DRECOMP_NO_CHAIN runner (every block
returns to the dispatcher, which logs each run and the PC after it; source/platform/host/main.c),
for example
    tools/run_host.sh --build-only with EXTRA_CFLAGS=-DRECOMP_NO_CHAIN OUT=build/host/prof.exe, then
    SA_REPLAY=build/trace/play3b_log.txt SA_NO_RENDER=1 SA_BLKPROF=prof.txt
    SA_BLKPROF_SCENES=build/trace/play3_scenes.txt prof.exe <content> <gdi> 31835
--table: the generated set the profile ran with (recomp_table.c and the block files: the block
names and their exits): source/recomp for a profile of the exact set, source/recomp_fast for one of the
fast set (tools/recomp/funcprof.sh --fast). Writes the list tools/recomp/sh4recomp.py --funcs
reads (tools/recomp/sh4gen_func.py).

Method: the generated blocks that ran are grouped into regions, the connected parts of the graph
of static branches and falls between them that the profile saw taken (calls, returns and computed
jumps do not join; a PC that also ran as a native block is never a member). The --top regions with
the most such internal branches per profile become functions: one per entry block that was
entered from outside the region often enough (at least 5% of the region's outside entries, the
--entries most entered), with every block of the region as a candidate member (the generator keeps
those reachable from the entry). --switch adds, after them, one function per region that every
member enters (a switch on the PC: re-entries after a slice end, returns from calls and the less
used entries; a block that has its own function above keeps it). Prints the regions chosen and the
share of all block runs and internal branches they hold. --lean (an "O lean" line): functions
with FPU code get only their FPSCR.PR = SZ = 0 copy; in another mode their entry block runs.
--budget-kb N chooses the regions by density instead of count: (internal branches - entries) per
guest byte of their members, while the estimated ARM code of their functions fits N KB (about
KB_PER_BYTE per guest byte for a lean switch function, as measured; --top still caps the
count). For the same code it covers more: on three profiles (play3b, attract1 and a recorded session)
the top 40 by count (about 880 KB) held 63.1% of the internal branches, 900 KB by density 69.3%.
Several profiles are added up; with --norm each counts the same (its counts scaled so that its
generated block runs in the chosen categories add up to the same total), so a long recording
does not outweigh a short one.
--cover LIST (repeatable) prints, after the choice, how much of the same profiles an existing list holds,
per category (every gp_* level counts as "gameplay"; each profile is scaled as --norm does, so the figures
are comparable with the chosen list's): the share of the generated block runs that ran in its members and
of the static branches between blocks that stay inside one of its functions, its estimated ARM code, and
how many of its listed members are not in --table's set (another generation of the blocks) or sit at a PC
that ran as a native block in the profile (they cannot join a function: dead weight). The chosen list is
reported the same way, so the two columns are one method.
The static branches between blocks are read from the blocks' C: a v2 block's exits through the
dispatcher (c->pc = ...; RECOMP_NEXT) and its direct links (RECOMP_LINK), a threaded block's cx_
branches; a bsr's target is a call, never a static branch.
--keep-model (off by default; without it the list is chosen as above) keeps a region only when the
tier pays for it by a cost model of the boundary (docs/design/function-tier.md "Which functions pay"):
per region, T = the ARM instructions of today's tier (an entry: entry0 + entry_local x locals +
entry_log x log2(members); an exit: exit0 + the function's write-back; a goto: goto, + goto_store
after a member that may store) and V = the same members as plain v2 blocks with their links (each
block's own loads, FPU test and stores, a link or the front cache for each goto and each static
exit by whether its target could be a link target, return-link and link savings for the
arrivals at a member that could be a link target), both a picture of each profile, then
averaged over the profiles with equal weight. A region with V - T <= -margin (the
tier costs more than plain blocks) is dropped before the density ranking and the budget; the
rest is ranked as before. --keep-margin N (default 500 ARM a picture); --keep-param NAME=VALUE
changes one constant (KEEP_PARAMS: the values counted in the 3DS objects);
--keep-cats LIST the categories the model counts (default gameplay: every gp_* level; all for
every category); the pictures of each profile come from its scene map: --keep-levels FILE, one per
profile in their order (- leaves that profile out of the model's pool; it still makes the regions),
else NAME_levels.txt beside NAME.txt (funcprof.sh --fast) or levels.txt in the profile's folder or
the one above (a profile with none, or with no field in those categories, is left out of the pool
and named); --keep-nolink FILE the nolink list the --table set was generated with (a member there
cannot become a link target); --keep-report FILE every candidate region with its T, V, V - T per
profile and the decision. Prints the dropped regions.
"""
import collections
import glob
import math
import os
import re
import sys

# Estimated ARM KB of a lean switch function per guest byte of its members (measured: 73 bytes of C
# per guest byte, about 0.675 KB of ARM per KB of C). It runs about 15% high: the installed list's
# 899 KB came to 761 KiB of code and a 17 KiB table.
KB_PER_BYTE = 73.2 * 0.675 / 1024

def load_table(rdir):
    ents = []
    src = open(os.path.join(rdir, "recomp_table.c"), encoding="utf-8").read()
    for m in re.finditer(r"\{0x([0-9A-F]{8})u, (\d+), (\d+), 0x([0-9A-F]{8})u, (\w+)\}", src):
        ents.append((int(m.group(1), 16), int(m.group(2)), int(m.group(3)), int(m.group(4), 16), m.group(5)))
    bodies = {}
    for f in sorted(glob.glob(os.path.join(rdir, "recomp_blocks_*.c")) + glob.glob(os.path.join(rdir, "recomp_tblocks_*.c"))):
        s = open(f, encoding="utf-8").read()
        for m in re.finditer(r"^void (\w+)\(Sh4 \*(?:restrict )?c\) \{\n(.*?)^\}\n", s, re.M | re.S):
            bodies[m.group(1)] = m.group(2)
    return ents, bodies


def static_exits(name, body):
    """The static targets a block can branch or fall to (not calls), from its C.

    A v2 block leaves to a constant target in one of two forms: through the dispatcher
    (c->pc = 0x..u; [idle_check(...);] c->slice_left -= n; RECOMP_NEXT) or by a direct link
    (RECOMP_LINK(c, B_x, 0x..u, cost, n, cold): the macro stores the PC, the text does not). A bsr
    (a constant c->pr, no u32 t =) leaves by either form to its callee: a call, not a static exit."""
    if name.startswith("B_"):
        if re.search(r"c->pr = 0x[0-9A-F]+u;[^\n]*(?:RECOMP_NEXT|RECOMP_LINK\()", body) and "u32 t =" not in body:
            # bsr: its static target is a call; nothing else leaves statically
            return set()
        out = set(int(x, 16) for x in re.findall(
            r"c->pc = 0x([0-9A-F]{8})u; (?:idle_check\([^)]*\); )?c->slice_left -= \d+; RECOMP_NEXT", body))
        out.update(int(x, 16) for x in re.findall(r"RECOMP_LINK\(c, \w+, 0x([0-9A-F]{8})u", body))
        return out
    out = set()
    for kk, args in re.findall(r"cx_(bf|bt|bra|cut|bfs|bts)\w*\(c, ([^)]*)\)", body):
        out.update(int(x, 16) for x in re.findall(r"0x([0-9A-Fa-f]+)u?", args) if int(x, 16) >= 0x0C000000)
    return out


# --keep-model: the cost model of the tier's boundary (ARM instructions, counted in the 3DS objects;
# docs/design/function-tier.md "Which functions pay"). Names as --keep-param takes them.
KEEP_PARAMS = {
    "margin": 500.0,      # keep a region when V - T > -margin ARM a picture, pooled over the profiles
    "entry0": 18.0,       # a tier entry: entry0 + entry_local x its locals + entry_log x log2(members)
    "entry_local": 1.2,
    "entry_log": 3.0,
    "exit0": 22.0,        # a tier exit without its write-back (PC, slice, epilogue, chain)
    "stack": 0.4,         # a tier local's stack share: each load and store costs 1 + stack (T: tload, tstore)
    "tload": 2.0,         # T loaded from SR, written back into it
    "tstore": 3.0,
    "goto": 3.5,          # a goto inside the function: slice charge, fit test, branch
    "goto_store": 3.0,    # more after a member that may store (the code-watch test)
    "fpu_test": 3.0,      # a v2 block's FPU-mode test at its start (the tier tests once an entry)
    "v2_exit": 19.0,      # a v2 exit through a call link, the return links or the front cache
    "v2_link": 9.0,       # a v2 static exit by a direct link
    "v2_front": 18.0,     # a v2 static exit through the front cache (a target that cannot be linked)
    "bsr_extra": 5.0,     # a linked bsr's return-link push, on top of v2_link
    "ret_save": 14.0,     # a return into a link target that hits the return links
    "ret_hit": 0.85,      # the share of such returns that hit
    "link_save": 9.0,     # a static exit of a v2 block that links into the member instead of the front cache
    "thr_load": 8.0,      # loads of a member with no v2 body (threaded) at its entry, and its stores at an exit
    "thr_store": 6.0,
}


def v2_facts(body):
    """A v2 block's declared loads, write-backs, FPU test and stores (its first copy), or None for another kind."""
    if not body:
        return None
    first = []
    for ln in body.split("\n"):
        if ln.strip() == "}":
            break
        first.append(ln)
    ft = "\n".join(first)
    decl = " ".join(ln for ln in first if re.match(r"\s*(u32 r\d+ = c->r\[|u32 T = c->sr|f32 f\d+ = )", ln))
    U = set("r" + x for x in re.findall(r"u32 r(\d+) = c->r\[", decl))
    U |= set("f" + x for x in re.findall(r"f32 f(\d+) = u2f", decl))
    if "u32 T = c->sr & 1;" in decl:
        U.add("T")
    W = set("r" + x for x in re.findall(r"c->r\[(\d+)\] = r\1;", ft))
    W |= set("f" + x for x in re.findall(r"c->fr\[(\d+)\] = f2u\(f\1\)", ft))
    if "c->sr = (c->sr & ~1u) | T;" in ft:
        W.add("T")
    if "u32 t = c->pr;" in body or "RECOMP_RPOP" in body:
        kind = "rts"
    elif re.search(r"u32 t = r\d+; c->pr = 0x", body) or ("u32 t = 0x" in body and "c->pr = 0x" in body):
        kind = "call"
    elif re.search(r"c->pr = 0x[0-9A-F]+u;", body) and "u32 t =" not in body:
        kind = "bsr"
    elif "u32 t = " in body:
        kind = "jmp"
    else:
        kind = "static"
    return {"U": U, "W": W, "fpu": "FPSCR_PR | FPSCR_SZ" in body,
            "store": bool(re.search(r"mem_w\w*\(|mem_grp_st\(|op_\w*(?:st|dec|movca|pref)\w*\(", ft)), "kind": kind}


def block_kind(name, body):
    """How a block leaves (rts, call, bsr, jmp, static), for any block; threaded blocks by their handler names."""
    f = v2_facts(body) if name.startswith("B_") else None
    if f:
        return f["kind"]
    if re.search(r"cx_rts\w*\(", body or ""):
        return "rts"
    if re.search(r"cx_(?:jsr|bsrf)\w*\(", body or ""):
        return "call"
    if re.search(r"cx_bs[rx]\w*\(", body or ""):
        return "bsr"
    if re.search(r"cx_(?:jmp|braf)\w*\(", body or ""):
        return "jmp"
    return "static"


def load_links(rdir):
    """The link targets of the set (recomp_table.c g_recomp_links: the PCs some exit links to)."""
    src = open(os.path.join(rdir, "recomp_table.c"), encoding="utf-8").read()
    i = src.find("g_recomp_links[]")
    if i < 0:
        return set()
    j = src.find("};", i)
    return set(int(x, 16) for x in re.findall(r"\{0x([0-9A-F]{8})u, \d+, \d+, 0x[0-9A-F]{8}u\}", src[i:j]))


def load_func_members(rdir):
    """The PCs of the set's function-tier members (recomp_funcs.c g_recomp_func_members; none without the file)."""
    try:
        src = open(os.path.join(rdir, "recomp_funcs.c"), encoding="utf-8").read()
    except OSError:
        return set()
    i = src.find("g_recomp_func_members[]")
    if i < 0:
        return set()
    j = src.find("};", i)
    return set(int(x, 16) for x in re.findall(r"\{0x([0-9A-F]{8})u, \d+u, 0x[0-9A-F]{8}u\}", src[i:j]))


def load_heads():
    """The idle-skip heads (source/core/idle_skip.c g_heads; sh4gen_func.idle_heads)."""
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "source", "core", "idle_skip.c")
    try:
        src = open(path, encoding="utf-8").read()
    except OSError:
        return set()
    m = re.search(r"g_heads\[\]\s*=\s*\{(.*?)\n\};", src, re.S)
    return set(int(x, 16) for x in re.findall(r"\.pc\s*=\s*0x([0-9A-Fa-f]+)u?", m.group(1))) if m else set()


def read_nolink(path):
    out = set()
    for line in open(path, encoding="utf-8"):
        line = line.split("#")[0].strip()
        if line:
            out.add(int(line, 16))
    return out


def read_levels(path, keep):
    """Fields of a scene map (first last category ...) in the categories keep selects (None: all)."""
    n = 0
    for line in open(path, encoding="utf-8"):
        p = line.split()
        if len(p) < 3 or p[0].startswith("#"):
            continue
        if keep is None or p[2] in keep or cat_group(p[2]) in keep:
            n += int(p[1]) - int(p[0]) + 1
    return n


def find_levels(pf):
    """The scene map of a profile: NAME_levels.txt beside NAME.txt (tools/recomp/funcprof.sh --fast), else
    levels.txt in its folder or the folder above."""
    base = os.path.splitext(pf)[0]
    d = os.path.dirname(os.path.abspath(pf))
    for c in (base + "_levels.txt", os.path.join(d, "levels.txt"), os.path.join(os.path.dirname(d), "levels.txt")):
        if os.path.isfile(c):
            return c
    return None


class KeepModel:
    """The list rule (--keep-model): per region, T (the tier as generated today: an entry, an exit with the
    function's write-back, a goto) against V (the members as plain v2 blocks with their links), from the
    profiles' counts, per picture of each profile and pooled with equal weight. Region = the members of one
    switch function (every member an entry)."""

    def __init__(self, ents, bodies, ex, best, profs, levels, keep, params, nolink, heads, link_pcs, members):
        self.ents, self.bodies, self.ex, self.best, self.P = ents, bodies, ex, best, params
        self.facts = {}
        self.rows = collections.Counter(e[0] for e in ents if e[4].startswith("B_"))
        self.nolink, self.heads = nolink, heads
        # The chunks of 256 bytes where overlays disagree (sh4recomp.py refuses every link target with an end
        # there), read back from the set: a chunk where a link target starts or ends is sound; a chunk where a v2
        # PC with one v2 row in main RAM, no idle head, no nolink line and no tier member starts or ends that is
        # still no link target, and where no link target starts or ends, is taken as one where overlays disagree.
        # (A chunk with neither, such as one only tier members fill, counts as sound.)
        cov = {}
        for e in ents:
            if e[4].startswith("B_"):
                cov[e[0]] = e[2]
        self.cov = cov
        ends = lambda pc: ((pc & 0xFFFFFF) >> 8, ((pc & 0xFFFFFF) + max(1, cov.get(pc, 1)) - 1) >> 8)
        sound = set()
        for pc in link_pcs:
            sound.update(ends(pc))
        self.mutable = set()
        for pc, n in self.rows.items():
            if (n == 1 and (pc & 0x1C000000) == 0x0C000000 and pc not in link_pcs and pc not in nolink
                    and pc not in heads and pc not in members):
                self.mutable.update(c for c in ends(pc) if c not in sound)
        self.prof = []
        self.left_out = []
        for pf, lev in zip(profs, levels):
            pics = read_levels(lev, keep) / 2.0 if lev and lev != "-" else 0
            if pics <= 0:
                # (--keep-levels -, or no field in the categories: the profile still counts for the regions)
                self.left_out.append(pf)
                continue
            b = collections.defaultdict(int)
            eout = collections.defaultdict(lambda: collections.defaultdict(int))   # (pc, fi) -> {next: count}
            ein = collections.defaultdict(lambda: collections.defaultdict(int))    # next -> {(pc, fi): count}
            nat = set()
            for line in open(pf):
                p = line.split()
                if len(p) < 6 or not (keep is None or p[1] in keep or cat_group(p[1]) in keep):
                    continue
                pc, fi = int(p[2], 16), int(p[3])
                if p[0] == "b":
                    if fi < 0:
                        nat.add(pc)
                    else:
                        b[(pc, fi)] += int(p[5])
                elif p[0] == "e":
                    nx = int(p[4], 16)
                    eout[(pc, fi)][nx] += int(p[5])
                    ein[nx][(pc, fi)] += int(p[5])
            # its label: the file's name, or for .../NAME/prof.txt or .../NAME/prof/prof.txt the folder's
            parts = os.path.abspath(pf).replace("\\", "/").split("/")
            label = os.path.splitext(parts[-1])[0]
            k = len(parts) - 2
            while label == "prof" and k > 0:
                label = parts[k]
                k -= 1
            self.prof.append((label, pics, b, eout, ein, nat))
        if not self.prof:
            sys.exit("sh4func_prof.py: --keep-model: no profile has a field in the categories %s"
                     % ",".join(sorted(keep or ["all"])))

    def fact(self, pc):
        fi = self.best[pc]
        if fi not in self.facts:
            name = self.ents[fi][4]
            self.facts[fi] = v2_facts(self.bodies.get(name, "")) if name.startswith("B_") else None
        return self.facts[fi]

    def linkable(self, pc):
        """Could the member be a link target once it leaves the tier (sh4recomp.py's link-target pass): one v2
        row at its PC in main RAM, no nolink line, no idle-skip head, neither end in a chunk where overlays
        disagree."""
        if (self.rows[pc] != 1 or (pc & 0x1C000000) != 0x0C000000 or pc in self.nolink or pc in self.heads):
            return False
        off = pc & 0xFFFFFF
        return (off >> 8) not in self.mutable and ((off + max(1, self.cov.get(pc, 1)) - 1) >> 8) not in self.mutable

    def region(self, mem):
        """{T, V, net, per: [V - T per profile], entries, exits, gotos, linkable, locals}, a picture."""
        P = self.P
        S = set(mem)
        F = {pc: self.fact(pc) for pc in S}
        order = sorted(S)          # (every sum in one order: the same figures whatever the hash seed)
        # the tier's locals (sh4gen_func.py: general registers by the members' runs, LOCAL_SHARE 3%, LOCAL_MAX 10;
        # every float; T): from the members' v2 loads and write-backs, runs pooled over the profiles
        hot = collections.Counter()
        tot = 0.0
        floats = set()
        has_t = False
        for _, pics, b, _, _, _ in self.prof:
            for pc in order:
                r = b.get((pc, self.best[pc]), 0) / pics
                tot += r
                f = F[pc]
                if f:
                    for k in f["U"] | f["W"]:
                        if k[0] == "r":
                            hot[k] += r
        for pc in order:
            f = F[pc]
            if f:
                floats |= set(k for k in f["U"] | f["W"] if k[0] == "f")
                has_t = has_t or "T" in f["U"] | f["W"]
        gen = sorted((k for k in hot if hot[k] >= 0.03 * tot), key=lambda k: (-hot[k], int(k[1:])))[:10]
        locs = set(gen) | floats | ({"T"} if has_t else set())
        if not hot and not floats:      # no v2 member: every general register of the threaded tier stays in c
            locs = set()
        # an exit writes back every local any path from any entry may have changed: the writes of the members
        # that reach it by static branches inside the region, and its own
        succ = {pc: [t for t in self.ex(self.best[pc]) if t in S] for pc in S}
        pred = collections.defaultdict(set)
        for a, ts in succ.items():
            for t in ts:
                pred[t].add(a)
        wb = {}
        for pc in order:
            seen = {pc}
            todo = [pc]
            while todo:
                x = todo.pop()
                for y in pred[x]:
                    if y not in seen:
                        seen.add(y)
                        todo.append(y)
            w = set()
            for x in seen:
                if F[x]:
                    w |= F[x]["W"]
                else:
                    w |= locs
            wb[pc] = w & locs
        lc = lambda k, s: P["tload"] if k == "T" else 1 + s
        sc = lambda k, s: P["tstore"] if k == "T" else 1 + s
        s = P["stack"]
        ent_t = P["entry0"] + P["entry_local"] * len(locs) + P["entry_log"] * math.log2(max(1, len(S)))
        link = {pc: self.linkable(pc) for pc in S}

        def uin(pc):
            f = F[pc]
            return (P["fpu_test"] if f["fpu"] else 0) + sum(lc(k, 0) for k in f["U"]) if f else P["thr_load"]

        def uout(pc):
            f = F[pc]
            return sum(sc(k, 0) for k in f["W"]) if f else P["thr_store"]
        Tt = Vt = 0.0
        per = []
        ne = nx = ng = 0.0
        for name, pics, b, eout, ein, nat in self.prof:
            T = V = 0.0
            for pc in order:
                fi = self.best[pc]
                # entries: every arrival that is not a goto, by where it came from
                for (src, sfi), c in ein.get(pc, {}).items():
                    if src in S and sfi == self.best[src] and pc in self.ex(sfi):
                        continue
                    if sfi < 0:
                        kind = "ret"                   # a native's return
                    else:
                        k = block_kind(self.ents[sfi][4], self.bodies.get(self.ents[sfi][4], ""))
                        if k == "rts":
                            kind = "ret"
                        elif k in ("call", "bsr", "jmp"):
                            kind = "call"
                        else:
                            kind = "static-v2" if self.ents[sfi][4].startswith("B_") else "static-thr"
                    d = 0.0
                    if link[pc] and kind == "ret":
                        d = -P["ret_save"] * P["ret_hit"]
                    elif link[pc] and kind == "static-v2":
                        d = -P["link_save"]
                    T += c * ent_t
                    V += c * (uin(pc) + d)
                    ne += c / pics
                # exits and gotos
                for nx_, c in eout.get((pc, fi), {}).items():
                    if nx_ in S and nx_ in self.ex(fi):
                        g = P["goto"] + (P["goto_store"] if F[pc] and F[pc]["store"] else 0)
                        T += c * g
                        V += c * (uout(pc) + (P["v2_link"] if link[nx_] else P["v2_front"]) + uin(nx_))
                        ng += c / pics
                        continue
                    T += c * (P["exit0"] + sum(sc(k, s) for k in wb[pc]))
                    k = F[pc]["kind"] if F[pc] else block_kind(self.ents[fi][4], self.bodies.get(self.ents[fi][4], ""))
                    if k == "bsr":
                        o = P["v2_link"] + P["bsr_extra"]
                    elif k == "static":
                        o = P["v2_link"] if nx_ not in nat and self.linkable(nx_) else P["v2_front"]
                    else:
                        o = P["v2_exit"]
                    V += c * (uout(pc) + o)
                    nx += c / pics
            T /= pics
            V /= pics
            per.append(V - T)
            Tt += T
            Vt += V
        n = len(self.prof)
        return {"T": Tt / n, "V": Vt / n, "net": (Vt - Tt) / n, "per": per, "entries": ne / n, "exits": nx / n,
                "gotos": ng / n, "linkable": sum(link.values()), "members": len(S), "locals": len(locs)}


def cat_group(cat):
    """The report's category: every per-level gameplay category (gp_<Level>_<act>) is "gameplay"."""
    return "gameplay" if cat == "gameplay" or cat.startswith("gp_") else cat


def read_raw(pf):
    """One profile as it is, per category: ({(cat, pc, fi): runs}, {(cat, pc, fi, next): count}, native PCs)."""
    b = collections.defaultdict(int)
    e = collections.defaultdict(int)
    nat = set()
    for line in open(pf):
        p = line.split()
        if len(p) < 6:
            continue
        pc, fi = int(p[2], 16), int(p[3])
        if p[0] == "b":
            if fi < 0:
                nat.add(pc)
            else:
                b[(p[1], pc, fi)] += int(p[5])
        elif p[0] == "e" and fi >= 0:
            e[(p[1], pc, fi, int(p[4], 16))] += int(p[5])
    return b, e, nat


def read_list(path):
    """A function tier list as [(kind, [(pc, hash, bytes)])] (sh4gen_func.load_list's keys, without its imports)."""
    funcs = []
    for line in open(path, encoding="utf-8"):
        p = line.split()
        if not p or p[0].startswith("#") or p[0] == "O":
            continue
        key = (int(p[1], 16), int(p[2], 16), int(p[3]))
        if p[0] in ("F", "R"):
            funcs.append((p[0], [key]))
        elif p[0] == "M" and funcs and key not in funcs[-1][1]:
            funcs[-1][1].append(key)
    return funcs


def cover_report(lists, profs, ents, ex, norm):
    """--cover: what share of the profiles each list holds (see the module doc)."""
    raw = [read_raw(pf) for pf in profs]
    nat_all = set()
    for _, _, nat in raw:
        nat_all |= nat
    table_keys = set((e[0], e[3], e[2]) for e in ents)
    # the hottest variant per PC over all profiles, as the choice does
    runs = collections.defaultdict(int)
    for b, _, _ in raw:
        for (cat, pc, fi), r in b.items():
            runs[(pc, fi)] += r
    best = {}
    for (pc, fi), r in runs.items():
        if pc in nat_all:
            continue
        if pc not in best or r > runs[(pc, best[pc])]:
            best[pc] = fi
    for label, path in lists:
        funcs = read_list(path)
        owner = {}                    # key -> function numbers
        pcs = []                      # per function: its member PCs
        nmem = nmiss = nnat = 0
        kb = 0.0
        seen = set()
        for k, (kind, keys) in enumerate(funcs):
            pcs.append(set(key[0] for key in keys))
            for key in keys:
                owner.setdefault(key, []).append(k)
                if key not in seen:
                    seen.add(key)
                    nmem += 1
                    nmiss += key not in table_keys
                    nnat += key[0] in nat_all
                    kb += key[2] * KB_PER_BYTE
        tot = collections.defaultdict(float)
        cov = collections.defaultdict(float)
        itot = collections.defaultdict(float)
        icov = collections.defaultdict(float)
        for b, e, _ in raw:
            allr = sum(b.values())
            sc = 1e9 / max(1, allr) if norm else 1.0
            for (cat, pc, fi), r in b.items():
                g = cat_group(cat)
                for gg in (g, "all"):
                    tot[gg] += r * sc
                    if (pc, ents[fi][3], ents[fi][2]) in owner:
                        cov[gg] += r * sc
            for (cat, pc, fi, nx), c in e.items():
                if best.get(pc) != fi or nx not in best or nx not in ex(fi):
                    continue
                g = cat_group(cat)
                key = (pc, ents[fi][3], ents[fi][2])
                inside = any(nx in pcs[k] for k in owner.get(key, ()))
                for gg in (g, "all"):
                    itot[gg] += c * sc
                    if inside:
                        icov[gg] += c * sc
        print("cover %s (%s): %d functions, %d distinct members (%d not in the table, %d at native PCs), about %.0f KB of ARM"
              % (label, os.path.basename(path), len(funcs), nmem, nmiss, nnat, kb))
        print("  %-10s %12s %14s" % ("category", "block runs", "internal br."))
        for g in sorted(tot, key=lambda g: (g != "all", -tot[g])):
            print("  %-10s %11.1f%% %13.1f%%" % (g, 100.0 * cov[g] / max(1.0, tot[g]), 100.0 * icov[g] / max(1.0, itot[g])))


def main():
    args = sys.argv[1:]
    table = None
    cats = None
    top = 40
    budget = None
    nent = 3
    switch = False
    lean = False
    norm = False
    out = None
    covers = []
    profs = []
    keep_model = False
    kparams = dict(KEEP_PARAMS)
    kcats = {"gameplay"}
    klevels = []
    knolink = None
    kreport = None
    i = 0
    while i < len(args):
        a = args[i]
        if a == "--keep-model":
            keep_model = True; i += 1
        elif a == "--keep-param":
            k_, _, v_ = args[i + 1].partition("=")
            if k_ not in kparams or not v_:
                sys.exit("sh4func_prof.py: --keep-param NAME=VALUE, NAME one of: " + " ".join(sorted(kparams)))
            kparams[k_] = float(v_); i += 2
        elif a == "--keep-margin":
            kparams["margin"] = float(args[i + 1]); i += 2
        elif a == "--keep-cats":
            kcats = None if args[i + 1] == "all" else set(args[i + 1].split(",")); i += 2
        elif a == "--keep-levels":
            klevels.append(args[i + 1]); i += 2
        elif a == "--keep-nolink":
            knolink = args[i + 1]; i += 2
        elif a == "--keep-report":
            kreport = args[i + 1]; i += 2
        elif a == "--table":
            table = args[i + 1]; i += 2
        elif a == "--cats":
            cats = set(args[i + 1].split(",")); i += 2
        elif a == "--top":
            top = int(args[i + 1]); i += 2
        elif a == "--budget-kb":
            budget = float(args[i + 1]); i += 2
            if "--top" not in args:
                top = 100000
        elif a == "--entries":
            nent = int(args[i + 1]); i += 2
        elif a == "--switch":
            switch = True; i += 1
        elif a == "--lean":
            lean = True; i += 1
        elif a == "--norm":
            norm = True; i += 1
        elif a == "--out":
            out = args[i + 1]; i += 2
        elif a == "--cover":
            covers.append(args[i + 1]); i += 2
        elif a in ("-h", "--help"):
            print(__doc__); return
        else:
            profs.append(a); i += 1
    if not table or not profs:
        sys.exit(__doc__)
    ents, bodies = load_table(table)
    B = collections.defaultdict(int)       # (pc, fi) -> runs
    E = collections.defaultdict(int)       # (pc, fi, next) -> count
    native_pcs = set()
    for pf in profs:
        b1 = collections.defaultdict(int)
        e1 = collections.defaultdict(int)
        for line in open(pf):
            p = line.split()
            if len(p) < 6 or (cats and p[1] not in cats):
                continue
            pc, fi = int(p[2], 16), int(p[3])
            if p[0] == "b":
                if fi < 0:
                    native_pcs.add(pc)
                else:
                    b1[(pc, fi)] += int(p[5])
            elif p[0] == "e" and fi >= 0:
                e1[(pc, fi, int(p[4], 16))] += int(p[5])
        k = 1e9 / max(1, sum(b1.values())) if norm else 1.0
        print("%s: %d generated block runs%s" % (os.path.basename(pf), sum(b1.values()), ", scaled by %.4f" % k if norm else ""))
        for key, v in b1.items():
            B[key] += int(round(v * k))
        for key, v in e1.items():
            E[key] += int(round(v * k))
    exits = {}

    def ex(fi):
        if fi not in exits:
            exits[fi] = static_exits(ents[fi][4], bodies.get(ents[fi][4], ""))
        return exits[fi]

    # the hottest variant per PC stands for the PC
    best = {}
    for (pc, fi), r in B.items():
        if pc in native_pcs:
            continue
        if pc not in best or r > B[(pc, best[pc])]:
            best[pc] = fi
    par = {}

    def find(x):
        while par.setdefault(x, x) != x:
            par[x] = par[par[x]]
            x = par[x]
        return x

    internal = collections.defaultdict(int)   # (pc, next) -> count
    for (pc, fi, nx), cnt in E.items():
        if best.get(pc) == fi and nx in best and nx in ex(fi):
            internal[(pc, nx)] += cnt
            a, b = find(pc), find(nx)
            if a != b:
                par[a] = b
    reg_int = collections.defaultdict(int)
    reg_runs = collections.defaultdict(int)
    members = collections.defaultdict(list)
    in_int = collections.defaultdict(int)
    for (pc, nx), cnt in internal.items():
        reg_int[find(pc)] += cnt
        in_int[nx] += cnt
    for pc, fi in best.items():
        g = find(pc)
        members[g].append(pc)
        reg_runs[g] += B[(pc, fi)]
    all_runs = sum(B.values())
    all_int = sum(internal.values())

    def region_ext(g):
        """Runs of the region's members that did not come from an internal branch (its entries)."""
        return sum(max(0, B[(pc, best[pc])] - in_int[pc]) for pc in members[g])

    kept = None
    kres = {}
    if keep_model:
        if klevels and len(klevels) != len(profs):
            sys.exit("sh4func_prof.py: --keep-levels: one per profile, in the profiles' order (%d for %d)"
                     % (len(klevels), len(profs)))
        levs = klevels or [find_levels(pf) for pf in profs]
        km = KeepModel(ents, bodies, ex, best, profs, levs, kcats, kparams,
                       read_nolink(knolink) if knolink else set(), load_heads(), load_links(table),
                       load_func_members(table))
        cand = [g for g in reg_int if reg_int[g] - region_ext(g) > 1e-4 * all_int]
        for g in cand:
            kres[g] = km.region(members[g])
        kept = set(g for g in cand if kres[g]["net"] > -kparams["margin"])
        print("keep-model: %d profiles (%s), %s; margin %.0f ARM a picture; %d of %d regions pass, %d dropped "
              "(T %.1f k, V %.1f k a picture over the dropped)"
              % (len(km.prof), ", ".join("%s %.0f pictures" % (p[0], p[1]) for p in km.prof),
                 "categories " + ",".join(sorted(kcats)) if kcats else "every category", kparams["margin"],
                 len(kept), len(cand), len(cand) - len(kept), sum(kres[g]["T"] for g in cand if g not in kept) / 1e3,
                 sum(kres[g]["V"] for g in cand if g not in kept) / 1e3))
        if km.left_out:
            print("keep-model: not in the model's pool (--keep-levels -, no scene map found, or no field in its "
                  "categories): " + " ".join(km.left_out))
        changed = sorted((k, v) for k, v in kparams.items() if v != KEEP_PARAMS[k])
        if changed:
            print("keep-model: parameters changed: " + " ".join("%s=%g" % kv for kv in changed))

    if budget is None:
        order = sorted((g for g in reg_int if kept is None or g in kept), key=lambda g: -reg_int[g])[:top]
        how = "top %d regions" % top
    else:
        # By density: (internal branches - entries) per guest byte, while the estimated code fits.
        # A function's code grows with its members' guest bytes (KB_PER_BYTE); each entry costs about
        # what an internal goto saves (the locals' loads, the switch, the write-back).
        nfun = (nent + (1 if switch else 0)) or 1
        kb = {g: sum(ents[best[pc]][2] for pc in members[g]) * KB_PER_BYTE * nfun * (1.0 if lean else 1.5) for g in reg_int}
        net = {g: reg_int[g] - region_ext(g) for g in reg_int}
        order = []
        used = 0.0
        # (a region below 0.01% of the internal branches is noise: left out)
        for g in sorted((g for g in reg_int if net[g] > 1e-4 * all_int and (kept is None or g in kept)),
                        key=lambda g: -net[g] / max(1e-9, kb[g])):
            if used + kb[g] <= budget and len(order) < top:
                order.append(g)
                used += kb[g]
        order.sort(key=lambda g: -reg_int[g])
        how = "regions by density within %d KB (estimated %.0f KB, %d regions)" % (budget, used, len(order))
        print("budget %d KB: %d regions, estimated %.0f KB of ARM" % (budget, len(order), used))
    lines = ["# function tier list (tools/recomp/sh4func_prof.py): %s%s; cats %s; %s, up to %d entries each%s"
             % (" ".join(os.path.basename(p) for p in profs), " (normalised)" if norm else "",
                ",".join(sorted(cats)) if cats else "all", how, nent, ", a switch function per region" if switch else "")]
    tail = []
    if lean:
        lines.append("O lean")
    nf = 0
    sel_runs = sel_int = 0
    print("region     runs  internal  entries  members  functions")
    for g in order:
        mem = sorted(members[g])
        ext = {pc: max(0, B[(pc, best[pc])] - in_int[pc]) for pc in mem}
        tot_ext = sum(ext.values())
        cand = sorted((pc for pc in mem if ext[pc] > 0 and ext[pc] >= 0.05 * tot_ext), key=lambda pc: -ext[pc])[:nent]
        sel_runs += reg_runs[g]
        sel_int += reg_int[g]
        print("%08X %8d %9d %8d %8d  %s" % (min(mem), reg_runs[g], reg_int[g], tot_ext, len(mem),
                                             " ".join("%08X(%d)" % (pc, ext[pc]) for pc in cand)))
        for e in cand:
            fi = best[e]
            lines.append("F %08X %08X %d" % (e, ents[fi][3], ents[fi][2]))
            for pc in mem:
                f2 = best[pc]
                lines.append("M %08X %08X %d %d" % (pc, ents[f2][3], ents[f2][2], B[(pc, f2)]))
            nf += 1
        if switch:
            fi = best[mem[0]]
            tail.append("R %08X %08X %d" % (mem[0], ents[fi][3], ents[fi][2]))
            for pc in mem:
                f2 = best[pc]
                tail.append("M %08X %08X %d %d" % (pc, ents[f2][3], ents[f2][2], B[(pc, f2)]))
            nf += 1
    print("%d functions; the regions hold %.1f%% of the profile's generated block runs and %.1f%% of its internal branches"
          % (nf, 100.0 * sel_runs / max(1, all_runs), 100.0 * sel_int / max(1, all_int)))
    lines += tail
    if keep_model:
        lines[0] += "; --keep-model margin %g" % kparams["margin"]
        chosen = set(order)
        hdr = ("region   members link locals entries  exits   gotos     T(k)     V(k)  V-T(k) decision  list  "
               "V-T(k) per profile: " + " ".join(p[0] for p in km.prof))
        rows_ = []
        for g in sorted(kres, key=lambda g: kres[g]["net"]):
            r = kres[g]
            rows_.append("%08X %7d %4d %6d %8.0f %6.0f %7.0f %8.1f %8.1f %7.1f %-8s %-5s %s"
                         % (min(members[g]), r["members"], r["linkable"], r["locals"], r["entries"], r["exits"],
                            r["gotos"], r["T"] / 1e3, r["V"] / 1e3, r["net"] / 1e3, "kept" if g in kept else "dropped",
                            "in" if g in chosen else "-", " ".join("%.1f" % (x / 1e3) for x in r["per"])))
        print("keep-model: the dropped regions (a picture, pooled; ARM instructions):")
        print("  " + hdr)
        for line_ in rows_:
            if " dropped " in line_:
                print("  " + line_)
        if kreport:
            with open(kreport, "w", newline="\n") as f:
                f.write("# sh4func_prof.py --keep-model: every candidate region, the model's T and V a picture "
                        "(pooled)\n")
                f.write("# parameters: " + " ".join("%s=%g" % kv for kv in sorted(kparams.items())) + "\n")
                f.write(hdr + "\n" + "\n".join(rows_) + "\n")
            print("written", kreport)
    if out:
        with open(out, "w", newline="\n") as f:
            f.write("\n".join(lines) + "\n")
        print("written", out)
    if covers:
        cover_report(([("new", out)] if out else []) + [("list %d" % (k + 1), c) for k, c in enumerate(covers)],
                     profs, ents, ex, norm)


if __name__ == "__main__":
    main()

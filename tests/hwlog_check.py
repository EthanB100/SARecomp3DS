"""The run comparison of tools/reports/hwlog.py: two runs of one recording whose far triangles were in different states
("fast: trifar on|off", config trifar; no line: off) have other CPU hashes and instruction counts by design, so their
main and sound RAM decide, and the same goes for the placed objects that are passed over ("fast: objfar on|off", config
objfar); for the drawing work of a step that is not drawn ("fast: hidden on|off", config hidden_draw), for a model outside
the picture left at once ("fast: unseen on|off", config unseen), for Tails drawn once ("fast: tails once on|off", config
tails_once) and for a sheet of water as one thing ("fast: water N", config water) sound RAM alone does; two runs in the same
state are compared whole, as before. And what the report says of a run's own
checkpoints against its recording: how many match, and what they compared, which is less than everything when the run
leaves out work that the recording did not. Then the names of a crash's addresses: only from the program that crashed (the
game and the hardware test of a release have one build id), with the reader's three rules taken out one by one. The run
folders and the programs (tests/forged_elf.py) are made here.
usage: python -I tests/hwlog_check.py [ROOT]     exit code: 1 if a case failed."""
import contextlib
import importlib.util
import io
import os
import shutil
import sys

ROOT = sys.argv[1] if len(sys.argv) > 1 else "."
sys.path.insert(0, os.path.join(os.path.abspath(ROOT), "tests"))
import forged_elf  # noqa: E402
TOOL = os.path.join(ROOT, "tools", "reports", "hwlog.py")
spec = importlib.util.spec_from_file_location("hwlog", TOOL)
hwlog = importlib.util.module_from_spec(spec)
spec.loader.exec_module(hwlog)


def run(name, trifar, cpu, ram2, hidden=None, sound2="33333333", more="", end=""):
    """a run of 6000 fields: its lines (None: a log from before the rule), its CPU hash, its second main and sound RAM hash"""
    d = os.path.join(ROOT, "build", "tests", "hwlog", name)
    os.makedirs(d, exist_ok=True)
    with open(os.path.join(d, "log.txt"), "w", newline="\n") as f:
        f.write("sys: build x y\n")
        if trifar:
            f.write("fast: trifar %s\nsys: trifar 1 config 1 replay -\n%s" % (trifar, more))
        if hidden:
            f.write("fast: hidden %s\nsys: hidden_draw 1 config 1 replay -\n" % hidden)
        f.write("hash: frame 3000 %s 22222222 33333333\nhash: frame 6000 %s %s %s\n%s" % (cpu, cpu, ram2, sound2, end))
    with open(os.path.join(d, "frames.csv"), "w", newline="\n") as f:
        f.write("frame,chash,insns,pc\n3000,%s,%d,8C010000\n6000,%s,%d,8C010000\n" % (cpu, int(cpu, 16), cpu, int(cpu, 16)))
    return hwlog.Run(d, name)


OLD, OFF = run("old", None, "11111111", "22222222"), run("off", "off", "11111111", "22222222")
ON, BAD = run("on", "on", "99999999", "22222222"), run("bad", "on", "99999999", "44444444")
OTHER = run("other", "off", "99999999", "22222222")
MIXED = run("mixed", "on", "77777777", "22222222", more="keymix: other instruction counts: trifar\n")
MIXHID = run("mixhid", "on", "77777777", "55555555", "on", more="keymix: other instruction counts: trifar, hidden_draw\n")
FAR = run("far", "on", "88888888", "22222222", more="fast: objfar on\nfast: objfar: 9 placed objects passed over, 1 asked for in full\n")
MIXFAR = run("mixfar", "on", "77777777", "22222222", more="fast: objfar on\nkeymix: other instruction counts: objfar\n")
FARBAD = run("farbad", "on", "88888888", "22222222", None, "55555555", more="fast: objfar on\n")
HOFF, HON = run("hoff", "on", "99999999", "22222222", "off"), run("hon", "on", "88888888", "44444444", "on")
HBAD = run("hbad", "on", "88888888", "22222222", "on", "55555555")
UOFF, UON = (run("un" + v, "on", x, y, "on", more="fast: unseen %s\n" % v) for v, x, y in
             (("off", "99999999", "22222222"), ("on", "88888888", "44444444")))
UBAD = run("ubad", "on", "88888888", "44444444", "on", "55555555", more="fast: unseen on\n")
TAILS = run("tails", "on", "99999999", "44444444", "off", more="fast: tails once on\nfast: tails once: 9 models left out, 1 drawn again\n")
MIXTAILS = run("mixtails", "on", "77777777", "55555555", "off", more="fast: tails once on\nkeymix: other instruction counts: tails_once\n")
WET = run("wet", "on", "88888888", "44444444", more="fast: water 15\nsys: water 15 config -1 replay -1\n")
DRY = run("dry", "on", "99999999", "22222222", more="fast: water 0\n")
MIXWET = run("mixwet", "on", "77777777", "55555555", more="fast: water 15\nkeymix: other instruction counts: water\n")
WETBAD = run("wetbad", "on", "88888888", "44444444", None, "55555555", more="fast: water 15\n")
BUS = run("bus", "off", "11111111", "44444444", more="maple: busword on\n")
# replays with the game's rules on: of a recording made so, of one made without either, without hidden_draw's, and mixed
MATCH = "check: frame 3000 replay match\ncheck: frame 6000 replay match\n"
NO_CPU = "sys: trifar 1 config 1 replay none-recorded(0): not as recorded: the checkpoints compare main and sound RAM, not the CPU's hash\n"
NO_RAM = "sys: hidden_draw 1 config 1 replay none-recorded(0): not as recorded: the checkpoints compare sound RAM alone\n"
ASGAME, OLDREC = run("asgame", "on", "88888888", "22222222", "on", end=MATCH), run("oldrec", "on", "88888888", "22222222", "on", end=NO_CPU + NO_RAM + MATCH)
TRIREC = run("trirec", "on", "88888888", "22222222", "off", end=NO_CPU + MATCH.replace("6000 replay match", "6000 replay MISMATCH"))
MIXREC = run("mixrec", "on", "88888888", "22222222", "on", end="keymix: the checkpoints compare sound RAM alone\n" + MATCH)
cases = [  # (name, runs, texts it must print, texts it must not)
    ("a run with them on against an old log", (OLD, ON), ["same RAM", "trifar on and off",
     "main and sound RAM equal at all 2 common checkpoints"], ["DIFFER", "DIVERGENCE"]),
    ("a mixed run against one with them on", (ON, MIXED), ["same RAM", "trifar mixed and on",
     "main and sound RAM equal at all 2 common checkpoints"], ["DIFFER", "DIVERGENCE"]),
    ("the far objects passed over in one", (ON, FAR), ["same RAM", "objfar on and off",
     "main and sound RAM equal at all 2 common checkpoints"], ["DIFFER", "DIVERGENCE", "trifar on and"]),
    ("the far objects passed over in turns", (FAR, MIXFAR), ["same RAM", "objfar mixed and on"], ["DIFFER", "trifar", "hidden"]),
    ("the far objects, another game", (ON, FARBAD), ["DIFFER first at checkpoint 6000"], ["trifar on and"]),
    ("both rules mixed against one with both on", (HON, MIXHID), ["same sound RAM", "trifar mixed and on, hidden mixed and on",
     "; sound RAM equal at all 2 common checkpoints"], ["DIFFER", "DIVERGENCE"]),
    ("other main RAM in the other state", (OFF, BAD), ["DIFFER first at checkpoint 6000"], ["DIVERGENCE"]),
    ("the same state, equal", (OLD, OFF), ["equal on all 2 common frames"], ["same RAM", "DIFFER", "DIVERGENCE"]),
    ("the same state, another CPU hash", (OFF, OTHER), ["DIFFER", "FIRST DIVERGENCE at frame 3000"], ["same RAM"]),
    ("the work of a step not drawn left out in one", (HOFF, HON), ["same sound RAM", "hidden on and off", "other CPU and main RAM",
     "; sound RAM equal at all 2 common checkpoints"], ["DIFFER", "DIVERGENCE", "trifar on and"]),
    ("Tails drawn once in one", (HOFF, TAILS), ["same sound RAM", "tails_once on and off", "other CPU and main RAM",
     "; sound RAM equal at all 2 common checkpoints"], ["DIFFER", "DIVERGENCE", "trifar on and", "hidden on and"]),
    ("Tails drawn once in turns", (TAILS, MIXTAILS), ["same sound RAM", "tails_once mixed and on"], ["DIFFER", "trifar", "hidden"]),
    ("both rules in the other state", (OFF, HON), ["same sound RAM", "trifar on and off, hidden on and off"], ["DIFFER"]),
    ("a model outside the picture left at once in one", (UOFF, UON), ["same sound RAM", "unseen on and off", "other CPU and main RAM",
     "; sound RAM equal at all 2 common checkpoints"], ["DIFFER", "DIVERGENCE", "hidden on and", "trifar on and"]),
    ("the same in both, other sound RAM", (UON, UBAD), ["DIFFER"], ["same sound RAM"]),
    ("the same in one, other sound RAM", (UOFF, UBAD), ["DIFFER first at checkpoint 6000"], ["DIVERGENCE"]),
    ("other sound RAM in the other state", (HOFF, HBAD), ["DIFFER first at checkpoint 6000"], ["DIVERGENCE"]),
    ("a sheet of water as one thing in one", (ON, WET), ["same sound RAM", "water 15 and off", "other CPU and main RAM",
     "; sound RAM equal at all 2 common checkpoints"], ["DIFFER", "DIVERGENCE", "trifar on and"]),
    ("the same in turns", (WET, MIXWET), ["same sound RAM", "water mixed and 15"], ["DIFFER", "hidden"]),
    ("the same named and off", (ON, DRY), ["equal on all 2 common frames"], ["same RAM", "DIFFER", "water"]),
    ("the same, another game", (DRY, WETBAD), ["DIFFER first at checkpoint 6000"], ["DIVERGENCE"]),
    ("the controller bus's list read in two ways", (OFF, BUS), ["busword on and off", "DIFFER"], ["trifar on and"]),
    ("the same state of both", (HOFF, ON), ["equal on all 2 common frames"], ["same RAM", "same sound RAM", "DIFFER", "busword", "against its replay.txt"]),
    ("a replay of a recording made as the game runs", (ASGAME,), ["asgame against its replay.txt: 2 of 2 checkpoints match; they compared "
     "the CPU, main RAM and sound RAM\n"], ["not made as"]),
    ("a replay of an old recording with the game's rules on", (OLDREC,), ["2 of 2 checkpoints match; they compared sound RAM alone (the "
     "recording was not made as this run plays"], ["main RAM"]),
    ("the same without the work of a step not drawn", (TRIREC,), ["1 of 2 checkpoints match; they compared main and sound RAM, not the CPU ("],
     ["alone"]),
    ("a mixed replay", (MIXREC,), ["they compared sound RAM alone ("], ["main RAM"]),
]
fails = 0
for name, runs, want, no in cases:
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        hwlog.hashes(runs)
    for ok, what in [(w in out.getvalue(), "no '%s'" % w) for w in want] + [(n not in out.getvalue(), "'%s'" % n) for n in no]:
        if not ok:
            fails += 1
            print("FAIL: %s: %s" % (name, what))


ID, OLDER = "381201da 2026-12-25T23:04Z", "7b2948a5 2026-12-24T13:58Z"
GAME, TEST = "-DSA_FAST_BUILD -DSA_UPDATE_OFFICIAL", "-DSA_FAST_BUILD -DSA_HWTEST"
CRASH = os.path.join(ROOT, "build", "tests", "hwlog", "crash")
shutil.rmtree(CRASH, ignore_errors=True)


def crash(name, log, crashed, programs, elf=None):
    """the arguments for a run folder with a log of the build LOG and a crash of the build CRASHED, beside PROGRAMS {file: build}"""
    d = os.path.join(CRASH, name)
    os.makedirs(d + "/run")
    os.makedirs(d + "/elf")
    with open(d + "/run/log.txt", "w", newline="\n") as f:
        f.write('sys: build %s flags "%s" hwtest 0\nsys: model New3DS\n' % log)
    with open(d + "/run/crash.txt", "w", newline="\n") as f:
        f.write("crash: build %s flags %s\ncrash: type 1 fsr 0 pc 00100010 lr 00100020\n" % crashed)
    for n, of in programs.items():
        with open(d + "/elf/" + n, "wb") as f:
            f.write(forged_elf.elf(*of))
    return [d + "/run", "--elfdir", d + "/elf"] + (["--elf", d + "/elf/" + elf] if elf else [])


PAIR = {"%s-play.elf" % ID.replace(" ", "_").replace(":", "-"): (ID, GAME), "b.elf": (ID, TEST)}
crashes = [  # (name, the log's build, the crash's, the programs beside it, --elf, texts it must print, texts it must not)
    ("only-the-hardware-test", (ID, GAME), (ID, GAME), {"381201da_2026-12-25T23-04Z.elf": (ID, TEST)}, None,
     ["has only another program", "the hardware test", "00100010 (no ELF"], ["named by"]),
    ("the-game", (ID, GAME), (ID, GAME), PAIR, None, ["00100010 named by 381201da_2026-12-25T23-04Z-play.elf"], ["WARNING"]),
    ("the-hardware-test", (ID, TEST), (ID, TEST), PAIR, None, ["00100010 named by b.elf"], ["WARNING"]),
    ("another-by-hand", (ID, GAME), (ID, GAME), PAIR, "b.elf", ["is another program", "00100010 (no ELF"], ["named by"]),
    ("built-again", (ID, GAME), (ID, GAME), {"c.elf": (ID.replace("23:04", "23:59"), GAME)}, "c.elf", ["built at another time", "named by c.elf"], []),
    ("a-crash-before-the-update", (ID, GAME), (OLDER, GAME), {"a.elf": (ID, GAME), "o.elf": (OLDER, GAME)}, None, ["00100010 named by o.elf"],
     ["named by a.elf", "WARNING"]),
    ("two-programs-of-one-name", (ID, GAME), (ID, GAME), {"a.elf": (ID, GAME), "b.elf": (ID, GAME, b"other")}, None, ["several programs"], ["named by"]),
    ("the-same-one-twice", (ID, GAME), (ID, GAME), {"a.elf": (ID, GAME), "b.elf": (ID, GAME)}, None, ["00100010 named by a.elf"], ["WARNING"]),
]
crashes = [(n, crash(n, *x[:4]), want, no) for n, *x, want, no in crashes]


def names(tool):
    """what is wrong in the cases of the crashes with this text of hwlog.py"""
    m = importlib.util.module_from_spec(spec)
    exec(compile(tool, TOOL, "exec"), m.__dict__)
    m.addr2line = lambda a2l, elf, addrs: {a: "named by " + os.path.basename(elf) for a in addrs} if elf else {}
    m.elf_info = lambda elf, nm: (0x00100000, 0x00200000, [])
    wrong = []
    for name, args, want, no in crashes:
        out = io.StringIO()
        sys.argv = ["hwlog.py"] + args
        with contextlib.redirect_stdout(out):
            m.main()
        wrong += ["%s: no '%s'" % (name, w) for w in want if w not in out.getvalue()] + ["%s: '%s'" % (name, w) for w in no if w in out.getvalue()]
    return wrong


with open(TOOL, encoding="utf-8") as f:
    text = f.read()
for w in names(text):
    fails += 1
    print("FAIL: " + w)
plants = [("the flags are not compared", "(right if flags in (None, said[1]) else near)", "right"),
          ("--elf is not asked what it is", "        if said == (build, flags if", "        if said or (build, flags if"),
          ("the log names the crash's build", "if m else (self.build, self.flags)", "if 0 else (self.build, self.flags)")]
for what, old, new in plants:
    if text.count(old) != 1 or not names(text.replace(old, new)):
        fails += 1
        print("FAIL: the planted fault was not found: " + what)
print("hwlog: %d comparisons, %d crashes, %d planted faults, %d failed" % (len(cases), len(crashes), len(plants), fails))
sys.exit(1 if fails else 0)

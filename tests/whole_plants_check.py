"""tools/test/whole_plants.py plants its faults in a copy: a forged small checkout (one generated function, a list, stand-ins
for the build, the generator and the run) must be the same byte for byte after a whole run, after a kill in the middle of
the build of a planted fault, and after the run behind that; each fault is found, so the copy is what was built. The copy
goes at the end, also when the unchanged set does not build or is not clean. Then the copy of the set, the copy of the lists
and that last step are taken out of the tool, and a fault must show.
usage: python -I tests/whole_plants_check.py [ROOT [TOOL]]     exit code: 1 if a case failed or a fault was not found"""
import os
import shutil
import subprocess
import sys
import time

# what the tool's patterns 2 and 5 ask for, in one function
GENERATED = """s32 W_8C010000(Cpu *c, s32 left) {
    S32(-4) = c->pr;
    left -= 7; goto L1;
}
"""
LISTS = {"whole_natives.txt": "native 8C639BB0 ml_push_far\n", "whole_functions.txt": "8C010000\n"}
STANDIN = '''import os, sys, time
job, exe = sys.argv[1:3]
SET, LIST = "source/recomp_fast/recomp_whole_00.c", "tools/recomp/whole_natives.txt"
GOOD = %r
text = lambda p: open(p, newline="").read()
if job == os.environ.get("BROKEN"):
    sys.exit(4)
if job == "build":
    now = text(SET)
    os.makedirs(os.path.dirname(exe), exist_ok=True)
    open(exe, "w", newline="").write(now)
    hold = os.environ["HOLD"]
    if now != GOOD and os.path.exists(hold):
        open(hold + ".there", "w").close()
        while os.path.exists(hold):
            time.sleep(0.05)
if job == "make":
    open(SET, "w", newline="").write(GOOD.replace("L1", "L2") if "keeps" in text(LIST) else GOOD)
if job == "run":
    now = text(exe)
    if now != GOOD:
        print("WRONG 8C010000 call 1 of it (1 in all) from pr 0")
        sys.exit(3)
    print("whole-shadow: functions 1 failed 0\\n  8C010000    1    1    1 ")
''' % GENERATED


def files(d):
    out = {}
    for top in ("source", "tools", "build/host-fast"):
        for folder, _, names in os.walk(d + "/" + top):
            for n in names:
                with open(folder + "/" + n, "rb") as f:
                    out[folder[len(d):] + "/" + n] = f.read()
    return out


def cases(tool, d):
    """what is wrong with this text of the tool"""
    shutil.rmtree(d, ignore_errors=True)
    write = lambda name, text: (os.makedirs(os.path.dirname(d + "/" + name), exist_ok=True), open(d + "/" + name, "w", newline="").write(text))
    write("source/recomp_fast/recomp_whole_00.c", GENERATED)
    write("source/recomp/recomp_blocks_00.c", "the other set\n")
    write("build/host-fast/fast.exe", GENERATED)      # what the stand-in builds without a fault
    write("tools/standin.py", STANDIN)
    write("tools/test/whole_plants.py", tool)
    for n, t in LISTS.items():
        write("tools/recomp/" + n, t)
    py = '"%s" -I tools/standin.py' % sys.executable.replace("\\", "/")
    cmd = [sys.executable, "-I", "tools/test/whole_plants.py", "--exe", "build/host-fast/fast.exe", "--run", py + " run {exe}", "--build",
           py + " build {exe}", "--make", py + " make x", "--only", "2,5,l1", "--work", "build/plants"]
    hold = d + "/hold"
    env = dict(os.environ, HOLD=hold)
    before, wrong = files(d), []

    def whole(when):
        r = subprocess.run(cmd, cwd=d, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        said = r.stdout.decode("utf-8", "replace")
        if r.returncode or said.count(" found ") != 3:
            wrong.append("%s: exit %d: %s" % (when, r.returncode, said.strip()))
        if files(d) != before:
            wrong.append("%s: the checkout changed: %s" % (when, sorted(k for k in before if files(d).get(k) != before[k])))
        if os.path.exists(d + "/build/plants/planted-tree"):
            wrong.append("%s: the copy still lies there" % when)

    whole("a whole run")
    for broken in ("build", "run"):
        r = subprocess.run(cmd, cwd=d, env=dict(env, BROKEN=broken), stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        if r.returncode != 1 or b"FAIL" not in r.stdout or files(d) != before:
            wrong.append("a %s that fails without a fault: exit %d: %s" % (broken, r.returncode, r.stdout.decode("utf-8", "replace").strip()))
        if os.path.exists(d + "/build/plants/planted-tree"):
            wrong.append("a %s that fails without a fault: the copy still lies there" % broken)
    for only in ("2", "l1"):
        write("build/host-fast/fast.exe", GENERATED)        # the tool of before left the last fault's in the checkout
        open(hold, "w").close()
        p = subprocess.Popen(cmd + ["--only", only], cwd=d, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        t0 = time.time()
        while not os.path.exists(hold + ".there") and p.poll() is None and time.time() < t0 + 30:
            time.sleep(0.05)
        if not os.path.exists(hold + ".there"):
            wrong.append("a kill at %s: the build of a planted fault did not begin" % only)
        p.kill()
        p.wait()
        if files(d) != before:
            wrong.append("a kill at %s: the checkout changed: %s" % (only, sorted(k for k in before if files(d).get(k) != before[k])))
        os.remove(hold)
        time.sleep(0.5)     # the stand-in that waited ends now
        if os.path.exists(hold + ".there"):
            os.remove(hold + ".there")
    if not wrong:
        whole("the run after a kill")
    return wrong


PLANTS = [("the set of the checkout is changed", "a.set, a.lists = tree + '/' + a.set, tree + '/' + a.lists", "a.lists = tree + '/' + a.lists"),
          ("the lists of the checkout are changed", "a.set, a.lists = tree + '/' + a.set, tree + '/' + a.lists", "a.set = tree + '/' + a.set"),
          ("the copy stays when nothing was planted", "    finally:\n        shutil.rmtree(a.work + '/planted-tree', ignore_errors=True)",
           "    except KeyboardInterrupt:\n        shutil.rmtree(a.work + '/planted-tree', ignore_errors=True)")]


def main():
    root = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else ".").replace("\\", "/")
    out = root + "/build/tests/whole_plants"
    with open(sys.argv[2] if len(sys.argv) > 2 else root + "/tools/test/whole_plants.py", encoding="utf-8", newline="") as f:
        tool = f.read()
    wrong = cases(tool, out)
    for w in wrong:
        print("FAIL: " + w)
    for what, old, new in PLANTS if len(sys.argv) < 3 else []:
        found = tool.count(old) == 1 and cases(tool.replace(old, new), out)
        print("%s: %s" % (what, "found: " + found[0].replace("\n", " / ")[:200] if found else "FAIL: not found"))
        if not found:
            wrong.append(what)
    shutil.rmtree(out, ignore_errors=True)
    print("whole_plants: two whole runs, two that fail at once and two kills, %d planted faults; %d failed" % (len(PLANTS), len(wrong)))
    return 1 if wrong else 0


if __name__ == "__main__":
    sys.exit(main())

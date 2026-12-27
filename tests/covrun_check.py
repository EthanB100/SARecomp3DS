"""The driver of the long tracing step (tools/recomp/covrun.py matrix) with a stand-in for the PC runner that sleeps:
  stop      one Ctrl+C ends it at once with exit 130: no further chain starts, no runner stays behind, also none that does
            not hear the Ctrl+C itself; the same command afterwards plays the chains that are not finished, and only them
  crash     a chain whose runner ended badly is named, exit 3, and is played again by the next run; a finished one is not
  lost      the same for a chain whose game was lost: the runner says so and ends with 0
  unplayed  a chain that cannot be played (its folder's name is taken) does not take the others with it: named, exit 1
Then each part of the driver's rule is taken out of a copy, and a case must fail. On Windows the Ctrl+C is sent inside a
console of the check's own, without a window; no key is pressed.
usage: python -I tests/covrun_check.py [ROOT [DRIVER]]     exit code: 1 if a case failed or a fault was not found"""
import glob
import os
import shutil
import signal
import subprocess
import sys
import time

NT = os.name == "nt"
STANDIN = '''import os, signal, sys, time
name = os.path.basename(os.getcwd()).rsplit("_", 1)[0]
if os.environ.get("STANDIN_DEAF"):
    signal.signal(signal.SIGINT, signal.SIG_IGN)
open("%s.%s.%d" % (sys.argv[1], name, os.getpid()), "w").close()
end = time.time() + float(os.environ["STANDIN_SECONDS"])
while time.time() < end:
    with open("beat.txt", "a") as f:
        f.write(".")
    time.sleep(0.05)
if name in os.environ.get("STANDIN_LOST", "").split():
    print({"one": "cpu: frame 12: lost: 7 illegal instructions outside main RAM in this field",
           "two": "cpu: lost fields 900, illegal instructions outside main RAM 0",
           "three": "cpu: lost fields 0, illegal instructions outside main RAM 5",
           "four": "mem: frame 12: a guest store reached the pad after RAM"}[name])
print("cpu: lost fields 0, illegal instructions outside main RAM 0")
sys.exit(3 if name == os.environ.get("STANDIN_CRASHES") else 0)
'''


def started(played):
    """the chains whose stand-in came up: each leaves a file PLAYED.NAME.PID"""
    return sorted(p.split(".")[-2] for p in glob.glob(glob.escape(played) + ".*"))


def console(played, cmd):
    """(a process of its own: --console PLAYED COMMAND...) runs the command, one Ctrl+C when two chains run; its exit code"""
    if NT:
        import ctypes
        k = ctypes.windll.kernel32
        k.SetConsoleCtrlHandler(None, False)    # a parent may have switched Ctrl+C off for us and our children
    p = subprocess.Popen(cmd)
    t0 = time.time()
    while len(started(played)) < 2 and time.time() < t0 + 30:
        time.sleep(0.05)
    time.sleep(0.3)
    if NT:
        k.SetConsoleCtrlHandler(None, True)     # this process stays
        k.GenerateConsoleCtrlEvent(0, 0)
    else:
        signal.signal(signal.SIGINT, signal.SIG_IGN)
        os.killpg(0, signal.SIGINT)
    t0 = time.time()
    try:
        rc = p.wait(60)
    except subprocess.TimeoutExpired:
        rc = 99
        p.kill()
    print("exit %d after %.1f s" % (rc & 0xFFFFFFFF, time.time() - t0))
    return 0


def cases(driver, out):
    """what is wrong with this driver"""
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)
    with open(out + "/standin.py", "w") as f:
        f.write(STANDIN)
    names = ["one", "two", "three", "four", "five", "six"]
    with open(out + "/chains.txt", "w") as f:
        f.write("".join("%s|0|1,0|1\n" % n for n in names))
    wrong = []

    def want(ok, what):
        if not ok:
            wrong.append(what)

    def matrix(case, interrupt=False, seconds=0.2, **env):
        """(exit code, seconds until it ended, the chains that were started, what it said)"""
        played = "%s/%s-played" % (out, case)
        for p in glob.glob(glob.escape(played) + ".*"):
            os.remove(p)
        cmd = [sys.executable, "-I", driver, "matrix", "--exe", sys.executable, "--content", out + "/standin.py", "--gdi", played,
               "--runs", "%s/%s" % (out, case), "--chains", out + "/chains.txt", "--kind", "trace"]
        if interrupt:
            cmd = [sys.executable, "-I", os.path.abspath(__file__), "--console", played] + cmd
        flags = dict(creationflags=0x08000000) if NT else dict(start_new_session=interrupt)
        r = subprocess.run(cmd, env=dict(os.environ, STANDIN_SECONDS=str(seconds), **env), stdin=subprocess.DEVNULL,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=300, **flags)
        said = r.stdout.decode("utf-8", "replace")
        rc, took = r.returncode, 0.0
        if interrupt:
            w = [x for x in said.split("\n") if x.startswith("exit ")][-1].split()
            rc, took = int(w[1]), float(w[3])
        return rc, took, started(played), said

    beats = lambda case: [os.path.getsize(p) for p in ("%s/%s/%s_trace/beat.txt" % (out, case, n) for n in names) if os.path.exists(p)]

    def finished(case):
        done = [(n, "%s/%s/%s_trace/done.txt" % (out, case, n)) for n in names]
        return [n for n, p in done if os.path.isfile(p) and open(p).read().startswith("exit 0,")]

    for case, env in (("stop", {}), ("stop-deaf", {"STANDIN_DEAF": "1"})):
        rc, took, ran, said = matrix(case, True, 4, **env)
        want(rc == 130 and took < 3.5, "%s: after Ctrl+C it ended with %d in %.1f s" % (case, rc, took))
        want(len(ran) == 2, "%s: %d chains were started, not 2" % (case, len(ran)))
        b = beats(case)
        time.sleep(0.5)
        want(b == beats(case), "%s: a runner stayed behind" % case)
        want("Traceback" not in said, "%s: a traceback: %s" % (case, said[-300:]))
        want(not finished(case), "%s: a chain that was cut off counts as finished" % case)
        rc, _, ran, _ = matrix(case)
        want(rc == 0 and ran == sorted(names) and finished(case) == names, "%s: the next run ended with %d and played %s" % (case, rc, ran))
    rc, _, ran, said = matrix("crash", STANDIN_CRASHES="two")
    want(rc == 3 and ran == sorted(names) and "two" in said.split("\n")[-2] and "exit 3" in said, "a runner's bad end is not told (exit %d)" % rc)
    rc, _, ran, _ = matrix("crash")
    want(rc == 0 and ran == ["two"], "after a runner's bad end the next run ended with %d and played %s, not that chain alone" % (rc, ran))
    rc, _, ran, said = matrix("lost", STANDIN_LOST="one two three four")
    want(rc == 3 and ran == sorted(names) and "4 of 6 chains ended badly" in said and finished("lost") == names[4:],
         "a lost game is not told (exit %d), or its chain counts as finished: %s" % (rc, finished("lost")))
    rc, _, ran, _ = matrix("lost")
    want(rc == 0 and ran == sorted(names[:4]), "after a lost game the next run ended with %d and played %s" % (rc, ran))
    os.makedirs(out + "/unplayed")
    with open(out + "/unplayed/one_trace", "w") as f:
        f.write("a file in the way")
    rc, _, ran, said = matrix("unplayed")
    want(ran == sorted(names[1:]), "a chain that cannot be played took others with it: only %s were played" % ran)
    want(rc == 1 and "one" in said.split("\n")[-2], "a chain that was not played is not told (exit %d)" % rc)
    return wrong


PLANTS = [  # (the fault, the driver's text, what stands there without that part of the rule)
    ("the Ctrl+C is not told to the workers", "except KeyboardInterrupt:\n            stop.set()", "except KeyboardInterrupt:\n            pass"),
    ("the runners are not ended", "p.kill()", "pass"),
    ("a dead worker says nothing", "except BaseException as e:", "except ZeroDivisionError as e:"),
    ("every done.txt counts", 'startswith("exit 0,")', 'startswith("exit ")'),
    ("a lost game is not seen", "GONE.match(line)", "False"),
]


def main():
    root = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else ".").replace("\\", "/")
    driver = os.path.abspath(sys.argv[2]) if len(sys.argv) > 2 else root + "/tools/recomp/covrun.py"
    out = root + "/build/tests/covrun"
    os.makedirs(out, exist_ok=True)
    wrong = cases(driver, out + "/runs")
    for w in wrong:
        print("FAIL: " + w)
    if len(sys.argv) > 2:
        return 1 if wrong else 0
    with open(driver, encoding="utf-8", newline="") as f:
        text = f.read()
    for what, old, new in PLANTS:
        with open(out + "/planted.py", "w", encoding="utf-8", newline="") as f:
            f.write(text.replace(old, new))
        found = text.count(old) == 1 and cases(out + "/planted.py", out + "/runs-planted")
        print("%s: %s" % (what, "found: " + found[0] if found else "FAIL: not found"))
        if not found:
            wrong.append(what)
    shutil.rmtree(out, ignore_errors=True)
    print("covrun: Ctrl+C twice, a crash, four lost games and a chain that cannot be played, %d planted faults; %d failed" % (len(PLANTS), len(wrong)))
    return 1 if wrong else 0


if __name__ == "__main__":
    sys.exit(console(sys.argv[2], sys.argv[3:]) if sys.argv[1:2] == ["--console"] else main())

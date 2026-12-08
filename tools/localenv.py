"""tools/localenv.py - the Python side of tools/local.env (see local.env.example), as localenv.sh is the shell's.

A tool imports it with the tools folder on sys.path (python -I leaves the script's folder out); from a subfolder
of tools/:

    sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    import localenv

    localenv.load()            tools/local.env (or $SA_LOCAL_ENV) into os.environ, for the keys the environment does
                               not set; a git worktree without its own file uses the main checkout's
    localenv.content_dir(arg)  the folder with the RAM snapshot (postpal-main-ram.bin): arg if given, else SA_CONTENT,
                               else the newest content-* folder the PC installer wrote under
                               %LOCALAPPDATA%/SARecomp/experimental-content, named on a printed line (stderr);
                               exits with a message when there is none

Standard library only.
"""
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
_loaded = False


def load():
    """KEY=VALUE lines of tools/local.env into os.environ (an empty value, a comment or a key that is not a variable
    name is skipped; quotes around a value are dropped). Runs once."""
    global _loaded
    if _loaded:
        return
    _loaded = True
    p = os.environ.get("SA_LOCAL_ENV") or os.path.join(HERE, "local.env")
    if not os.path.isfile(p) and not os.environ.get("SA_LOCAL_ENV"):
        try:
            g = subprocess.run(["git", "-C", HERE, "rev-parse", "--path-format=absolute", "--git-common-dir"],
                               capture_output=True, text=True).stdout.strip()
            if g:
                p = os.path.join(g, "..", "tools", "local.env")
        except OSError:
            pass
    try:
        with open(p, encoding="utf-8") as f:
            lines = f.read().splitlines()
    except OSError:
        return
    for ln in lines:
        ln = ln.strip()
        if not ln or ln.startswith("#") or "=" not in ln:
            continue
        k, v = ln.split("=", 1)
        k, v = k.strip(), v.strip().strip('"')
        if v and re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", k) and k not in os.environ:
            os.environ[k] = v


def content_dir(arg=None):
    """The snapshot folder (forward slashes): arg, else SA_CONTENT, else the PC installer's newest, else the checkout's
    build/snapshot that tools/setup.sh made from the disc (the last two printed)."""
    if arg:
        return arg.replace("\\", "/")
    load()
    if os.environ.get("SA_CONTENT"):
        return os.environ["SA_CONTENT"].replace("\\", "/")
    la = os.environ.get("LOCALAPPDATA", os.path.expanduser("~/AppData/Local"))
    base = os.path.join(la, "SARecomp", "experimental-content")
    cs = sorted(d for d in os.listdir(base) if d.startswith("content-")) if os.path.isdir(base) else []
    made = os.path.join(os.path.dirname(HERE), "build", "snapshot")
    if not cs and os.path.isfile(os.path.join(made, "postpal-main-ram.bin")):
        made = made.replace("\\", "/")
        print("content: %s (made from your disc by tools/setup.sh; set SA_CONTENT to choose)" % made, file=sys.stderr)
        return made
    if not cs:
        sys.exit("no content folder: set SA_CONTENT (tools/local.env or the environment) to the folder with "
                 "postpal-main-ram.bin, or pass --content DIR")
    c = os.path.join(base, cs[-1]).replace("\\", "/")
    print("content: %s (found in the PC installer's folder; set SA_CONTENT to choose)" % c, file=sys.stderr)
    return c

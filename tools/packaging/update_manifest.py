"""tools/packaging/update_manifest.py - writes and signs the update check's manifest (PC only; opens no connection).

The manifest is manifest-v1.txt on the branch update-manifest of the public repository; every installed copy of the
play app reads it at each start (source/platform/3ds/update_core.h has its grammar, CONTRIBUTING.md "Releases" the
routine). This tool writes it with LF bytes itself (never through an editor or PowerShell), signs it with Ed25519
through OpenSSL (`openssl pkeyutl -sign -rawin`), and then runs the C the 3DS runs on the result
(build/host/update_verify.exe, made by `tests/run.sh update_verify`): it refuses to leave a file that the C does not
print "OK" for.

    update_manifest.py set NAME VERSION --cia FILE --tag TAG [--point TEXT ...] [--note TEXT ...] [--key k1|k2] [--new]
                           [--test]
        NAME is sarecomp3ds (the one app since 0.5.0; with --test also sarecomp3ds-3d, the retired separate 3D game,
        whose line in the release manifest stays at 0.2.0 for good: set and withdraw refuse to change it, and every
        rewrite carries it over unchanged). Each --point is one line of what is new, shown as a bullet point on the
        game's page "A new version is out" (docs/design/update-notes.md): at most 4, each 1 to 56 characters of
        printable ASCII (no space at either end). Each --note is one entry of the longer list behind that page's row
        "What's new": at most 12, each 1 to 110 characters of the same kind; versions before 0.5.1 ignore them. NAME's
        earlier points and notes are replaced, the other name's kept. The whole file may be 4,096 bytes: every installed
        copy refuses a longer one, so this tool never writes it, and says how long the file is. Reads the
        manifest named by SA_UPDATE_MANIFEST (tools/local.env or the environment), refuses a VERSION not greater than
        that name's line, writes the line with the CIA's size and sha256 and the path TAG/<the CIA's file name>, carries
        the other name's line over unchanged, seq + 1, signs with the key file SA_UPDATE_KEY (k1 unless --key k2) and
        checks the result. The CIA must be named NAME.cia. It refuses a seq or a version not above the record of what
        this signer has signed (below), a manifest with a line or name it does not know (a rewrite would drop it), and a
        release manifest whose folder has no .gitattributes '* -text'. --new starts the project's very first manifest
        (seq 1, and that .gitattributes): refused when the record has a seq or the folder's git history has the file.
    update_manifest.py withdraw NAME VERSION --cia FILE --tag TAG [--key k1|k2] [--test]
        The line goes back to an earlier, lower VERSION (its published CIA and tag), seq + 1, signed and checked the
        same way; NAME's points and notes go (they described the withdrawn version). Copies that installed the withdrawn version
        keep it; the others stop being told of it. The withdrawn number stays in the record: a later set must name a
        higher one. With --test (both commands): channel "test" and the test key, for the local test server
        (tools/test/update_server.py) and to try this tool; a release app refuses such a manifest.
    update_manifest.py keycheck --k1 PEM --k2 PEM
        Signs the two key-check texts tests/update/keycheck-k1.txt and keycheck-k2.txt once, when the keys are made.
        They prove that the public keys in source/platform/3ds/update_source.h pair with the private ones (the host
        check update_keys).
    update_manifest.py test-fixtures [--dir DIR]
        Signs the host checks' fixtures (tests/update/fixture-*.txt) with the test key (build/update-test-key/test.pem;
        the channel word "test", which a release app refuses). Ed25519 is deterministic: signed again with the same
        key they come out byte for byte the same.
    update_manifest.py test-install --cia FILE [--cia-3d FILE] [--version 0.5.3] [--seq 13] --out PATH
        A test manifest for Update now (a test build with SA_UPDATE_TEST_INSTALL against update_server.py --cia):
        channel "test", the test key, each game's line naming FILE's real size and SHA-256 under the path
        vVERSION[-3d]/<name>.cia (the server serves --cia at every /download/ path). Serve it with update_server.py
        --manifest PATH (mode "install"). Never a release manifest: a release app refuses the test channel and key.
    update_manifest.py test-key
        Makes a new test key pair: the private half in build/update-test-key/test.pem (git-ignored), the public half
        into tests/update/test_key.h. Then test-fixtures must run again.
    update_manifest.py print [--test]   (or: show)
        Prints the current manifest, what the C says of it, and each game's points and notes.
    update_manifest.py served FILE [--test]
        The release routine's step 6: FILE (the served manifest-v1.txt, fetched by hand) must be accepted by the C and
        carry the seq this signer signed last. Prints each game's points and notes.
    update_manifest.py current NAME
        Prints the version of NAME's line in the release manifest (empty when it has none), once the C accepts the
        file (tools/packaging/build_cia.sh --release).

Environment: SA_UPDATE_MANIFEST (the manifest file: manifest-v1.txt in a worktree of the update-manifest branch, never
the folder the code is pushed from), SA_UPDATE_KEY (k1's private key file; k2's with --key k2 is SA_UPDATE_KEY2),
SA_UPDATE_RECORD (the record, default update-record-release.txt beside SA_UPDATE_KEY; with --test
build/update-test-key/update-record-test.txt), SA_OPENSSL (the openssl program, default `openssl` on PATH). The
verifier build/host/update_verify.exe must be newer than the C and update_source.h (else: tests/run.sh update_verify). The private keys never go into a
repository (the guard's rule `key` refuses a private key's armour and *.pem). Standard library only.
"""
import argparse
import hashlib
import os
import re
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.dirname(HERE))
import localenv  # noqa: E402

NAMES = ("sarecomp3ds", "sarecomp3ds-3d")
RETIRED = "sarecomp3ds-3d"  # the separate 3D game of 0.2.0-3d: its release line is never changed again
MAGIC = "sarecomp3ds-update 1 "
BODY_MAX = 4096
# what is new, line kind -> (at most this many per game, the longest text): what the app keeps and shows
# (update_core.h UPD_POINTS_MAX, UPD_POINT_MAX; UPD_NOTES_MAX, UPD_NOTE_MAX)
NEWS = {"point": (4, 56), "note": (12, 110)}
RE_VERSION = re.compile(r"(0|[1-9][0-9]{0,2})\.(0|[1-9][0-9]{0,2})\.(0|[1-9][0-9]{0,2})")
RE_TAG = re.compile(r"v[0-9]+\.[0-9]+\.[0-9]+(-3d)?")
TEST_KEY_PEM = os.path.join(ROOT, "build", "update-test-key", "test.pem")
TEST_KEY_H = os.path.join(ROOT, "tests", "update", "test_key.h")
VERIFY = os.path.join(ROOT, "build", "host", "update_verify.exe" if os.name == "nt" else "update_verify")


def die(msg, code=1):
    print("update_manifest: " + msg, file=sys.stderr)
    sys.exit(code)


def version_key(v):
    m = RE_VERSION.fullmatch(v)
    if not m:
        die("not a version N.N.N (1 to 3 digits each, no leading zero): %r" % v)
    return tuple(int(x) for x in m.groups())


def openssl():
    return os.environ.get("SA_OPENSSL") or shutil.which("openssl") or die("no openssl program (set SA_OPENSSL)")


def b64(data):
    import base64
    return base64.b64encode(data).decode("ascii")


def sign(body, pem):
    """Ed25519 over body (bytes) with the private key file pem: 64 bytes."""
    if not os.path.isfile(pem):
        die("no key file %s" % pem)
    with tempfile.TemporaryDirectory() as td:
        src, out = os.path.join(td, "signed.bin"), os.path.join(td, "sig.bin")
        with open(src, "wb") as f:
            f.write(body)
        r = subprocess.run([openssl(), "pkeyutl", "-sign", "-rawin", "-inkey", pem, "-in", src, "-out", out],
                           capture_output=True, text=True)
        if r.returncode != 0:
            die("openssl could not sign: " + (r.stderr or r.stdout).strip())
        with open(out, "rb") as f:
            sig = f.read()
    if len(sig) != 64:
        die("openssl gave a signature of %d bytes, not 64 (is %s an Ed25519 key?)" % (len(sig), pem))
    return sig


def check_news(kind, texts):
    """The tool is strict where the app is lenient (it ignores a bad line): every point and note given must be one the
    app shows."""
    most, longest = NEWS[kind]
    if len(texts) > most:
        die("%d %ss: at most %d per game (the app shows no more)" % (len(texts), kind, most))
    for t in texts:
        if not re.fullmatch(r"[\x20-\x7e]{1,%d}" % longest, t) or t != t.strip(" "):
            die("not a %s the app shows: %r (1 to %d characters of printable ASCII, no space at either end)"
                % (kind, t, longest))


def assemble(header_channel, seq, lines, extra=(), key_name="k1", pem=None, news=None):
    """The manifest's bytes: line 1, seq, the game lines (name -> tokens), what is new (kind -> name -> texts: each
    game's point lines, then its note lines), extra lines, end, the sig line."""
    out = [MAGIC + header_channel, "seq %d" % seq]
    for name in NAMES:
        if name in lines:
            out.append("game " + " ".join([name] + list(lines[name])))
    for kind in NEWS:
        for name in NAMES:
            for t in (news or {}).get(kind, {}).get(name, ()):
                out.append("%s %s %s" % (kind, name, t))
    out.extend(extra)
    out.append("end")
    body = ("\n".join(out) + "\n").encode("ascii")
    sig = sign(body, pem)
    data = body + ("sig %s %s\n" % (key_name, b64(sig))).encode("ascii")
    if len(data) > BODY_MAX:
        die("the manifest would be %d bytes, over %d: every installed copy would refuse it. Shorten the notes"
            % (len(data), BODY_MAX))
    return data


def parse(data, strict=False):
    """(channel, seq, {name: tokens after the name}, {kind: {name: [texts]}}: what is new) of a manifest; a short check
    only, the C decides. strict (set and withdraw, which rewrite the file): a line kind or a game name this tool does not
    know stops it, since a rewrite would drop it (a later version of the format may add lines that older copies
    ignore)."""
    if data.startswith(b"\xef\xbb\xbf"):
        die("the manifest starts with a BOM: something rewrote it; restore it from git")
    if b"\r" in data:
        die("the manifest has CR bytes: git's core.autocrlf (or an editor) rewrote the working file. The manifest's "
            "folder needs a .gitattributes with the line '* -text' (set --new writes it); add it, then "
            "'git checkout -- %s' gives the committed LF bytes back"
            % os.path.basename(os.environ.get("SA_UPDATE_MANIFEST") or "manifest-v1.txt"))
    try:
        text = data.decode("ascii")
    except UnicodeDecodeError:
        die("the manifest has a byte outside ASCII: restore it from git")
    lines = text.split("\n")
    if not lines[0].startswith(MAGIC):
        die("line 1 is not %r" % (MAGIC + "..."))
    channel, seq, games, unknown, news = lines[0][len(MAGIC):], None, {}, [], {kind: {} for kind in NEWS}
    for ln in lines[1:]:
        if ln == "end":
            break
        t = ln.split(" ")
        if t[0] in NEWS and len(t) >= 3 and t[1] in NAMES:
            news[t[0]].setdefault(t[1], []).append(ln.split(" ", 2)[2])
            continue
        if t[0] == "seq":
            if len(t) != 2 or not re.fullmatch(r"[1-9][0-9]{0,9}", t[1]):
                die("a damaged seq line %r: restore the manifest from git" % ln)
            seq = int(t[1])
        elif t[0] == "game" and len(t) >= 3:
            games[t[1]] = t[2:]
            if t[1] not in NAMES:
                unknown.append(ln)
        else:
            unknown.append(ln)
    if seq is None:
        die("no seq line")
    if strict and unknown:
        die("the manifest has lines this tool does not know, which a rewrite would drop: %s. It was written by a "
            "newer tool: use that one" % "; ".join(repr(x) for x in unknown[:3]))
    return channel, seq, games, news


def news_text(news, size):
    """What is new, for the eye, and how much of the file's room is used (size: its bytes)."""
    out = []
    for kind in NEWS:
        if not any(news[kind].values()):
            out.append("%ss: none" % kind)
        for n in NAMES:
            if news[kind].get(n):
                out.append("%ss of %s:" % (kind, n))
                out.extend("  - " + t for t in news[kind][n])
    out.append("size: %d of %d bytes" % (size, BODY_MAX))
    return "\n".join(out)


# The record: what this signer has ever signed for a channel, kept outside every repository beside the private key
# (SA_UPDATE_RECORD, default update-record-<channel>.txt in SA_UPDATE_KEY's folder; for --test in
# build/update-test-key/). Its lines: "seq N" (the highest seq signed) and "game NAME VERSION" (the highest version
# ever named for NAME, withdrawn ones included). set and withdraw refuse a seq not above it and a version not above
# it, so that a lost or moved manifest (set --new) or a withdrawn number named again can never make installed copies
# call the new file stale or skip a version.
def record_path(test):
    p = os.environ.get("SA_UPDATE_RECORD")
    if p:
        return p
    if test:
        return os.path.join(os.path.dirname(TEST_KEY_PEM), "update-record-test.txt")
    return os.path.join(os.path.dirname(os.path.abspath(key_file("k1"))), "update-record-release.txt")


def record_read(path):
    seq, top = 0, {}
    if not os.path.isfile(path):
        return seq, top
    with open(path, "rb") as f:
        for ln in f.read().decode("ascii", "replace").split("\n"):
            t = ln.split(" ")
            if t[0] == "seq" and len(t) == 2 and t[1].isdigit():
                seq = max(seq, int(t[1]))
            elif t[0] == "game" and len(t) == 3 and RE_VERSION.fullmatch(t[2]):
                if t[1] not in top or version_key(t[2]) > version_key(top[t[1]]):
                    top[t[1]] = t[2]
    return seq, top


def record_write(path, seq, top):
    out = ["seq %d" % seq] + ["game %s %s" % (n, top[n]) for n in sorted(top)]
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    write_lf(path, ("\n".join(out) + "\n").encode("ascii"))


def manifest_in_history(path):
    """1 when the manifest's folder is a git checkout whose history (any branch) has a file of that name."""
    d = os.path.dirname(os.path.abspath(path))
    try:
        r = subprocess.run(["git", "-C", d, "log", "--all", "--oneline", "-1", "--", os.path.basename(path)],
                           capture_output=True, text=True)
    except OSError:
        return 0
    return r.returncode == 0 and bool(r.stdout.strip())


def verifier_fresh():
    """The verifier must be newer than the C and the keys it is built from (else it checks with old keys)."""
    if not os.path.isfile(VERIFY):
        die("%s is missing: run tests/run.sh update_verify first" % VERIFY)
    t = os.path.getmtime(VERIFY)
    for f in ("source/platform/3ds/update_source.h", "source/platform/3ds/update_core.c",
              "source/platform/3ds/update_core.h", "source/platform/3ds/update_dl.c", "source/platform/3ds/update_dl.h",
              "source/platform/3ds/update_sig.c", "tests/update/update_verify.c",
              "tests/update/test_key.h"):
        p = os.path.join(ROOT, f)
        if os.path.isfile(p) and os.path.getmtime(p) > t:
            die("%s is older than %s: run tests/run.sh update_verify again" % (VERIFY, f))


def verify(path, test_key=False, channel=None, news=None):
    """Runs the C (update_verify) on path; dies unless it prints OK and, with news (kind -> name -> texts), reads just
    those points and notes: it ignores one beyond its own bounds, which NEWS only repeats. Returns its output."""
    verifier_fresh()
    cmd = [VERIFY] + (["--test-key"] if test_key else []) + (["--channel", channel] if channel else []) + [path]
    r = subprocess.run(cmd, capture_output=True, text=True)
    last = (r.stdout.strip().splitlines() or [""])[-1]
    if r.returncode != 0 or not re.fullmatch(r"OK k[12]", last):
        die("the C refuses %s: %s" % (path, last or r.stderr.strip()))
    for kind in NEWS if news is not None else ():
        for name in NAMES:
            head, given = "%s %s: " % (kind, name), list(news.get(kind, {}).get(name, ()))
            read = [ln[len(head):] for ln in r.stdout.splitlines() if ln.startswith(head)]
            if read != given:
                die("%d %ss of %s given, the game reads %d; not among them: %s. Do NEWS here and update_core.h still "
                    "agree?" % (len(given), kind, name, len(read), [t for t in given if t not in read] or "none"))
    return r.stdout


def verify_new(path, test_key=False, channel=None, news=None):
    """verify() on a file just written; a refused file is removed, never left beside the real one."""
    try:
        return verify(path, test_key=test_key, channel=channel, news=news)
    except SystemExit:
        os.remove(path)
        raise


def write_lf(path, data):
    """Writes bytes as they are (never text mode: no CR), through a .tmp file and a rename."""
    tmp = path + ".tmp"
    with open(tmp, "wb") as f:
        f.write(data)
    os.replace(tmp, path)


def cia_line(cia, tag, version, name):
    if not os.path.isfile(cia):
        die("no CIA %s" % cia)
    if not RE_TAG.fullmatch(tag):
        die("not a tag vN.N.N or vN.N.N-3d: %r" % tag)
    if tag != "v" + version + ("-3d" if name == "sarecomp3ds-3d" else ""):
        die("the tag %s does not name version %s of %s" % (tag, version, name))
    h = hashlib.sha256()
    with open(cia, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    base = os.path.basename(cia)
    if base != name + ".cia":
        die("the CIA for %s must be named %s.cia (its release asset), not %r: is it the other flavour's?"
            % (name, name, base))
    return [version, str(os.path.getsize(cia)), h.hexdigest(), tag + "/" + base]


def manifest_path():
    p = os.environ.get("SA_UPDATE_MANIFEST")
    if not p:
        die("SA_UPDATE_MANIFEST is not set (tools/local.env: the manifest-v1.txt in public-repo's update-manifest "
            "worktree)", 2)
    return p


def key_file(key_name):
    k = os.environ.get("SA_UPDATE_KEY2" if key_name == "k2" else "SA_UPDATE_KEY")
    if not k:
        die("%s is not set (the private key file of %s)" % ("SA_UPDATE_KEY2" if key_name == "k2" else "SA_UPDATE_KEY",
                                                            key_name), 2)
    return k


def cmd_set(a, withdraw=False):
    if a.name not in NAMES:
        die("NAME must be one of " + ", ".join(NAMES))
    if a.name == RETIRED and not a.test:
        die("%s is the retired separate 3D game's line: in the release manifest it stays at 0.2.0 for good (the one "
            "app, sarecomp3ds, has the 3D picture; README, section '3D'). Only --test may write it." % RETIRED)
    want = "test" if a.test else "release"
    path = manifest_path()
    rpath = record_path(a.test)
    rseq, rtop = record_read(rpath)
    gattr = os.path.join(os.path.dirname(os.path.abspath(path)), ".gitattributes")
    if os.path.isfile(path):
        with open(path, "rb") as f:
            channel, seq, games, news = parse(f.read(), strict=True)
        if channel != want:
            die("the manifest at %s is channel %r, not %s" % (path, channel, want))
        verify(path, test_key=a.test, channel=want)
        if seq < rseq:
            die("the manifest at %s is seq %d, but seq %d was signed already (%s): this is an old copy. Fetch the "
                "update-manifest branch and use its manifest-v1.txt" % (path, seq, rseq, rpath))
    elif a.new and not withdraw:
        # only for the project's very first manifest: never when one was signed or committed before
        if rseq:
            die("set --new: seq %d was signed already (%s), so a manifest exists: fetch the update-manifest branch "
                "and point SA_UPDATE_MANIFEST at its manifest-v1.txt" % (rseq, rpath))
        if manifest_in_history(path):
            die("set --new: %s's git history has a %s already: check out the update-manifest branch there instead"
                % (os.path.dirname(os.path.abspath(path)), os.path.basename(path)))
        seq, games, news = 0, {}, {kind: {} for kind in NEWS}
    else:
        die("no manifest at %s. SA_UPDATE_MANIFEST must name manifest-v1.txt in a worktree of the update-manifest "
            "branch (never the folder the code is pushed from); check the path and that branch's checkout" % path)
    if not a.test and not (os.path.isfile(gattr) and "* -text" in open(gattr, encoding="ascii", errors="replace")
                           .read().split("\n")):
        if a.new and not os.path.exists(gattr):
            write_lf(gattr, b"* -text\n")
            print("written: %s ('* -text': git never rewrites the manifest's line endings)" % gattr)
        else:
            die("%s must hold the line '* -text' (else git may give the working file CR bytes)" % gattr)
    newv = version_key(a.version)
    if a.name in rtop and not withdraw and newv <= version_key(rtop[a.name]):
        die("%s %s is not above %s, the highest version of it ever named (%s): a withdrawn number is never used "
            "again; a fix is a new version" % (a.name, a.version, rtop[a.name], rpath))
    if a.name in games:
        cur = version_key(games[a.name][0])
        if not withdraw and newv <= cur:
            die("%s %s is not greater than the manifest's %s" % (a.name, a.version, games[a.name][0]))
        if withdraw and newv >= cur:
            die("withdraw needs an earlier, lower version than the manifest's %s" % games[a.name][0])
    elif withdraw:
        die("the manifest has no line for %s" % a.name)
    games = dict(games)
    games[a.name] = cia_line(a.cia, a.tag, a.version, a.name)
    for kind in NEWS:  # the earlier version's points and notes (or a withdrawn one's) go with it
        news[kind][a.name] = list(getattr(a, kind, None) or [])
        check_news(kind, news[kind][a.name])
    pem = TEST_KEY_PEM if a.test else key_file(a.key)
    nseq = max(seq, rseq) + 1
    data = assemble(want, nseq, games, key_name="k1" if a.test else a.key, pem=pem, news=news)
    tmp = path + ".new"
    write_lf(tmp, data)
    out = verify_new(tmp, test_key=a.test, channel=want, news=news)
    if ("OK " + ("k1" if a.test else a.key)) not in out:
        os.remove(tmp)
        die("the C did not report %s" % a.key)
    # the record first: a signed seq is counted even if the rename below fails
    if a.name not in rtop or newv > version_key(rtop[a.name]):
        rtop[a.name] = a.version
    for n, t in games.items():
        if n not in rtop or version_key(t[0]) > version_key(rtop[n]):
            rtop[n] = t[0]
    record_write(rpath, nseq, rtop)
    os.replace(tmp, path)
    print(out.strip())
    print(news_text(news, len(data)))
    print("written: %s (seq %d); record %s" % (path, nseq, rpath))


def cmd_served(a):
    """The release routine's step 6: the file GitHub serves (downloaded by hand) must be accepted by the C, be the
    release channel, and carry the seq this signer signed last (the record), not an older one."""
    with open(a.file, "rb") as f:
        data = f.read()
    channel, seq, games, news = parse(data)
    want = "test" if a.test else "release"
    if channel != want:
        die("%s is channel %r, not %s" % (a.file, channel, want))
    print(verify(a.file, test_key=a.test, channel=want).strip())
    rpath = record_path(a.test)
    rseq, _ = record_read(rpath)
    if seq != rseq:
        die("%s is seq %d, but the last seq signed is %d (%s): not the file just pushed (wait and fetch again)"
            % (a.file, seq, rseq, rpath))
    print(news_text(news, len(data)))
    print("served: seq %d, the last signed; %s" % (seq, ", ".join("%s %s" % (n, games[n][0]) for n in sorted(games))))


# the host checks' fixtures: name -> (seq, version of both games, extra lines)
FIXTURES = {
    "fixture-current.txt": (10, "0.3.0", ()),
    "fixture-newer.txt": (11, "0.3.1", ()),
    "fixture-stale.txt": (2, "0.3.1", ()),
    "fixture-unknown-lines.txt": (12, "0.3.2", ("note a line of a kind this copy does not know", "channel x y z")),
}
# the fixtures with what is new (docs/design/update-notes.md), signed as the others: points alone, then four points of
# the length a release has and the longest list, twelve notes, the first two and the last of 110 characters
FIXTURES_NEWS = {
    "fixture-points.txt": (13, "0.3.3", {"point": {
        "sarecomp3ds": ["A faster update download", "A note when the check cannot run",
                        "Settings > Game > Check now"],
        "sarecomp3ds-3d": ["The 3D game's own point", "Shown only in the 3D game"],
    }}),
    "fixture-notes.txt": (14, "0.3.4", {"point": {
        "sarecomp3ds": ["The first point has the length that most points have", "A second point, a little shorter",
                        "A third point of about the same length", "And the fourth, the last that the page takes"],
    }, "note": {
        "sarecomp3ds": [
            "A note may be 110 characters long, which is two or three lines of the page, and this one is as long as may be.",
            "The second is just as long, so that a page of them shows how the further lines are set in under the first one.",
            "A short one",
            "Notes stand in the notice's order, each after a bullet",
            "The list is longer than the page: Up and Down scroll it by one line",
            "B goes back to the page before, where nothing has been chosen",
            "A copy that is older than the notes does not know this kind of line and ignores it",
            "It shows the four points as before, and offers the same file",
            "Signs such as < > & % ' and \" are plain characters here",
            "AWordThatIsWiderThanTheWholePageIsCutWhereItFitsAndGoesOnInTheNextLineAsAPointDoes",
            "The next note is the last, and the longest again",
            "Twelve notes are the most a game keeps, and with four points the file has then used under half of 4,096 bytes.",
        ],
        "sarecomp3ds-3d": ["The 3D game's own note"],
    }}),
}


def cmd_test_fixtures(a):
    d = a.dir or os.path.join(ROOT, "tests", "update")
    os.makedirs(d, exist_ok=True)
    for fn, (seq, v, extra) in FIXTURES.items():
        lines = {}
        for name in NAMES:
            tag = "v" + v + ("-3d" if name == "sarecomp3ds-3d" else "")
            fake = hashlib.sha256((name + " " + v).encode()).hexdigest()  # not a real file: a stand-in digest
            lines[name] = [v, "37650000", fake, tag + "/" + name + ".cia"] + (["more", "tokens"] if extra else [])
        data = assemble("test", seq, lines, extra=extra, key_name="k1", pem=TEST_KEY_PEM)
        p = os.path.join(d, fn)
        write_lf(p, data)
        verify(p, test_key=True, channel="test")
        print("signed and checked: " + p)
    for fn, (seq, v, news) in FIXTURES_NEWS.items():
        lines = {}
        for name in NAMES:
            tag = "v" + v + ("-3d" if name == "sarecomp3ds-3d" else "")
            fake = hashlib.sha256((name + " " + v).encode()).hexdigest()
            lines[name] = [v, "37650000", fake, tag + "/" + name + ".cia"]
            for kind in news:
                check_news(kind, news[kind].get(name, ()))
        p = os.path.join(d, fn)
        write_lf(p, assemble("test", seq, lines, key_name="k1", pem=TEST_KEY_PEM, news=news))
        verify(p, test_key=True, channel="test", news=news)
        print("signed and checked: " + p)


def cmd_test_install(a):
    if not RE_VERSION.fullmatch(a.version):
        die("not a version N.N.N: %r" % a.version)
    lines = {}
    for name, cia in (("sarecomp3ds", a.cia), ("sarecomp3ds-3d", a.cia_3d)):
        if not cia:
            continue
        if not os.path.isfile(cia):
            die("no CIA %s" % cia)
        h = hashlib.sha256()
        with open(cia, "rb") as f:
            for chunk in iter(lambda: f.read(1 << 20), b""):
                h.update(chunk)
        tag = "v" + a.version + ("-3d" if name == "sarecomp3ds-3d" else "")
        lines[name] = [a.version, str(os.path.getsize(cia)), h.hexdigest(), tag + "/" + name + ".cia"]
    news = {}
    for kind in NEWS:
        texts = list(getattr(a, kind) or [])
        check_news(kind, texts)
        news[kind] = {n: texts for n in lines}
    data = assemble("test", a.seq, lines, key_name="k1", pem=TEST_KEY_PEM, news=news)
    write_lf(a.out, data)
    verify(a.out, test_key=True, channel="test", news=news)
    print(news_text(news, len(data)))
    print("signed with the TEST key and checked: %s (seq %d, %s)" % (a.out, a.seq, ", ".join(
        "%s %s" % (n, " ".join(t)) for n, t in sorted(lines.items()))))


def cmd_test_key(a):
    os.makedirs(os.path.dirname(TEST_KEY_PEM), exist_ok=True)
    if os.path.exists(TEST_KEY_PEM):
        os.replace(TEST_KEY_PEM, TEST_KEY_PEM + ".old")
    r = subprocess.run([openssl(), "genpkey", "-algorithm", "ed25519", "-out", TEST_KEY_PEM], capture_output=True,
                       text=True)
    if r.returncode != 0:
        die("openssl genpkey: " + r.stderr.strip())
    pub = subprocess.run([openssl(), "pkey", "-in", TEST_KEY_PEM, "-pubout", "-outform", "DER"],
                         capture_output=True).stdout[-32:]
    with open(TEST_KEY_H, encoding="ascii") as f:
        h = f.read()
    h2, n = re.subn(r'#define UPD_TEST_KEY "[0-9a-f]{64}"', '#define UPD_TEST_KEY "%s"' % pub.hex(), h)
    if n != 1:
        die("no UPD_TEST_KEY line in " + TEST_KEY_H)
    write_lf(TEST_KEY_H, h2.encode("ascii"))
    print("new test key %s; now run tests/run.sh update_verify, then update_manifest.py test-fixtures" % pub.hex())


def cmd_keycheck(a):
    d = os.path.join(ROOT, "tests", "update")
    for name, pem in (("k1", a.k1), ("k2", a.k2)):
        text = ("sarecomp3ds-update 1 keycheck\nseq 1\nnote this file proves that key %s of "
                "source/platform/3ds/update_source.h pairs with its private half\nend\n" % name).encode("ascii")
        data = text + ("sig %s %s\n" % (name, b64(sign(text, pem)))).encode("ascii")
        p = os.path.join(d, "keycheck-%s.txt" % name)
        write_lf(p + ".new", data)
        verify_new(p + ".new", channel="keycheck")
        os.replace(p + ".new", p)
        print("signed and checked: " + p)


def cmd_current(a):
    """The version of NAME's line in the release manifest (SA_UPDATE_MANIFEST), after the C has accepted the file;
    an empty line when it has none (tools/packaging/build_cia.sh --release)."""
    if a.name not in NAMES:
        die("NAME must be one of " + ", ".join(NAMES))
    path = manifest_path()
    if not os.path.isfile(path):
        die("no manifest at %s" % path)
    with open(path, "rb") as f:
        channel, seq, games, _ = parse(f.read())
    if channel != "release":
        die("the manifest at %s is channel %r, not release" % (path, channel))
    verify(path, channel="release")
    print(games[a.name][0] if a.name in games else "")


def cmd_print(a):
    path = manifest_path()
    print(verify(path, test_key=a.test).strip())
    with open(path, "rb") as f:
        data = f.read()
    print(news_text(parse(data)[3], len(data)))


def main():
    localenv.load()
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    for c in ("set", "withdraw"):
        p = sub.add_parser(c)
        p.add_argument("name")
        p.add_argument("version")
        p.add_argument("--cia", required=True)
        p.add_argument("--tag", required=True)
        p.add_argument("--key", choices=("k1", "k2"), default="k1")
        if c == "set":
            p.add_argument("--point", action="append", metavar="TEXT",
                           help="one line of what is new (repeat for each, at most 4, 1 to 56 characters each)")
            p.add_argument("--note", action="append", metavar="TEXT",
                           help="one entry of the longer list (repeat for each, at most 12, 1 to 110 characters each)")
        p.add_argument("--test", action="store_true",
                       help="a test manifest: channel test, signed with the test key (for update_server.py)")
        if c == "set":
            p.add_argument("--new", action="store_true")
    p = sub.add_parser("keycheck")
    p.add_argument("--k1", required=True)
    p.add_argument("--k2", required=True)
    p = sub.add_parser("test-fixtures")
    p.add_argument("--dir")
    p = sub.add_parser("test-install")
    p.add_argument("--cia", required=True)
    p.add_argument("--cia-3d")
    p.add_argument("--version", default="0.5.3")
    p.add_argument("--seq", type=int, default=13)
    p.add_argument("--out", required=True)
    p.add_argument("--point", action="append", metavar="TEXT", help="a point for each game named (test only)")
    p.add_argument("--note", action="append", metavar="TEXT", help="a note for each game named (test only)")
    sub.add_parser("test-key")
    for c in ("print", "show"):
        sub.add_parser(c).add_argument("--test", action="store_true", help="a test manifest (the test key)")
    p = sub.add_parser("current")
    p.add_argument("name")
    p = sub.add_parser("served")
    p.add_argument("file")
    p.add_argument("--test", action="store_true")
    a = ap.parse_args()
    if a.cmd == "set":
        cmd_set(a)
    elif a.cmd == "withdraw":
        a.new = False
        cmd_set(a, withdraw=True)
    elif a.cmd == "keycheck":
        cmd_keycheck(a)
    elif a.cmd == "test-fixtures":
        cmd_test_fixtures(a)
    elif a.cmd == "test-install":
        cmd_test_install(a)
    elif a.cmd == "test-key":
        cmd_test_key(a)
    elif a.cmd in ("print", "show"):
        cmd_print(a)
    elif a.cmd == "current":
        cmd_current(a)
    elif a.cmd == "served":
        cmd_served(a)


if __name__ == "__main__":
    main()

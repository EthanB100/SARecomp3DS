"""tools/test/update_server.py - a local stand-in for GitHub, for testing the update check (PC only).

The one tool of this project that listens on a network port. It serves the update check's test manifests over plain
http to a test build of the play app (a build made with the test key and this server's address; a release app
neither trusts the test key nor reads plain http), and plays the ways a real server or network can fail, so that
each answer the app must survive can be produced on purpose. It never connects anywhere itself. By default it
listens on 127.0.0.1 only (this PC: the PC runner, or Azahar on this PC); --lan makes it listen on every interface of
this PC so that a console on the same Wi-Fi can reach it. Never expose it to the internet.

    python -I tools/test/update_server.py [--mode MODE] [--port 8642] [--lan] [--dir tests/update]

The manifest is asked for at /manifest-v1.txt and answered by --mode; /<mode>/manifest-v1.txt answers by that mode
whatever --mode says (one server for every case). Modes:

    good        200, fixture-current.txt (the same version as the test build: "up to date")
    newer       200, fixture-newer.txt (a newer version of both games)
    stale       200, fixture-stale.txt (newer, but an older seq: refused as a replay once a later one was seen)
    unknown     200, fixture-unknown-lines.txt (lines of kinds the app does not know: ignored)
    points      200, fixture-points.txt (a newer version, 0.3.3, with what is new: bullet points on the page)
    notes       200, fixture-notes.txt (a newer version, 0.3.4, with four points and the longest list: What's new)
    garbage     200, bytes that are no manifest
    html        200, an HTML page (what a captive portal or a login page of a hotel's Wi-Fi gives)
    404         404 with GitHub's body "404: Not Found"
    403         403 with GitHub's rate-limit headers (x-ratelimit-remaining 0, a reset time)
    429         429 Too Many Requests with retry-after
    redirect    302 to /good/manifest-v1.txt on this server (a host the test build allows)
    redirect-bad 302 to http://example.invalid/manifest-v1.txt (a host the app must refuse)
    redirect3   302 three times in a row on this server, then the good manifest (the most redirects the app follows:
                read as up to date)
    redirect4   302 four times in a row, then the good manifest (one more than the app follows: unreadable)
    silent      accepts the connection and says nothing for 15 s, then closes it
    slow        200, the good manifest one byte every 2 s
    big         200, 8 KB (more than a manifest may be)
    503-long    503 with a 40 KB HTML page (longer than a manifest: the status decides, read as busy)
    cut         200 with the good manifest's length, then the connection closed half way through the body
    install     200, the file given by --manifest (update_manifest.py test-install: a test manifest that names the
                --cia file's real size and SHA-256, for Update now)

Update now (a test build with SA_UPDATE_TEST_INSTALL): /download/<tag>/<file> answers with the --cia file by
--dl-mode, on --port and on a second port (--port2, default --port + 1: the redirect's other "host"). Download modes:

    good        200 with Content-Length, or 206 for "Range: bytes=N-" (Content-Range bytes N-(size-1)/size)
    norange     always 200 with the whole file (a server that ignores Range: the app starts again from 0)
    redirect    302 from --port to the same path on --port2, which answers as good (GitHub's one hop)
    loop        302 between the two ports for ever (the app follows four, then refuses)
    cut         the answer's headers for the whole rest, then half of it, then the connection closed
    short       200 whose Content-Length is one byte less than the file (a wrong length: nothing written)
    wrong       200 with the right length and one byte changed in the middle (refused by the SHA-256)
    stall       the headers, then nothing for 90 s (the app gives up below 1 KB/s for 30 s)
    slow        the file at 512 bytes a second (as stall, but bytes come)
    416         416 Range Not Satisfiable (to a Range the app deletes its part and starts again once; to a
                request without Range it is an answer that is not the file)
    busy        503 (GitHub busy: the part stays)
    mute        the first download request is taken and never answered (for 90 s), every later one as redirect: the
                app must stop after 30 s (over plain http there is no handshake that the connection's own limit of 15 s
                could end), and the next Update now must come through; with update_rcvbuf=32768 in config.txt it must
                come through by its second try, in the same Update now

The fixtures name made-up versions, 0.3.0 (good) to 0.3.4 (notes). The game's own is above them since 0.5.0: for
"newer", "unknown", "points" and "notes" put update_test_version=0.3.0 into the test build's config.txt
(docs/CONFIG.md), or they read as "up to date". That key turns update-test.txt off, so leave it out for "stale",
which needs the seq kept there.

Every request is printed with the time, the client's address, the path and what was answered, then its header lines
indented (what the app sends: README "Privacy"). Standard library only.

A test build keeps its answers in sdmc:/3ds/sarecomp/update-test.txt, never in the release app's update.txt. The
fixtures' seq is 10 to 14 and the stale one's 2: after "newer" (seq 11), "unknown" (12), "points" (13) or "notes" (14),
"good" (10) reads as stale, not up to date. Run the modes in seq order, or delete update-test.txt between them.
"""
import argparse
import os
import socket
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
MODES = ("good", "newer", "stale", "unknown", "points", "notes", "garbage", "html", "404", "403", "429", "redirect",
         "redirect-bad", "redirect3", "redirect4", "silent", "slow", "big", "cut", "503-long", "install")
DL_MODES = ("good", "norange", "redirect", "loop", "cut", "short", "wrong", "stall", "slow", "416", "busy", "mute")
FIXTURE = {"good": "fixture-current.txt", "newer": "fixture-newer.txt", "stale": "fixture-stale.txt",
           "unknown": "fixture-unknown-lines.txt", "points": "fixture-points.txt",
           "notes": "fixture-notes.txt"}
NAME = "manifest-v1.txt"
MUTED = threading.Semaphore(1)  # dl-mode mute: whoever takes it gets no answer


class Handler(BaseHTTPRequestHandler):
    server_version = "sarecomp3ds-test"
    sys_version = ""
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):  # one line of our own per request instead
        pass

    def say(self, what):
        print("%s %s %s -> %s" % (time.strftime("%H:%M:%S"), self.client_address[0], self.path, what), flush=True)
        for k, v in self.headers.items():
            print("    %s: %s" % (k, v), flush=True)

    def fixture(self, mode):
        with open(os.path.join(self.server.fixture_dir, FIXTURE[mode]), "rb") as f:
            return f.read()

    def send(self, code, body, ctype="text/plain; charset=utf-8", headers=()):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "max-age=300")
        for k, v in headers:
            self.send_header(k, v)
        self.end_headers()
        self.wfile.write(body)

    def redirect(self, where):
        self.send_response(302)
        self.send_header("Location", where)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def download(self, parts):
        """/download/<tag>/<file>: the --cia file by --dl-mode (the module's text)."""
        srv, mode = self.server, self.server.dl_mode
        if not srv.cia:
            self.send(404, b"404: Not Found")
            self.say("404 (no --cia)")
            return
        with open(srv.cia, "rb") as f:
            data = f.read()
        size = len(data)
        if mode == "mute":
            if MUTED.acquire(blocking=False):
                self.say("nothing for 90 s (the first download request)")
                time.sleep(90)
                self.close_connection = True
                return
            mode = "redirect"
        here = self.server.server_address[1]
        other = srv.port2 if here == srv.port else srv.port
        if mode == "redirect" and here == srv.port or mode == "loop":
            name = (self.headers.get("Host") or "127.0.0.1").rsplit(":", 1)[0]  # the address the client used
            self.redirect("http://%s:%d%s" % (name, other, self.path))
            self.say("302 to port %d" % other)
            return
        if mode == "416":
            self.send(416, b"Range Not Satisfiable", headers=(("Content-Range", "bytes */%d" % size),))
            self.say("416")
            return
        if mode == "busy":
            self.send(503, b"Service Unavailable")
            self.say("503")
            return
        start = 0
        rng = self.headers.get("Range", "")
        if mode != "norange" and rng.startswith("bytes=") and rng.endswith("-") and rng[6:-1].isdigit():
            start = int(rng[6:-1])
            if start >= size:
                self.send(416, b"Range Not Satisfiable", headers=(("Content-Range", "bytes */%d" % size),))
                self.say("416 (range from %d of %d)" % (start, size))
                return
        body = data[start:]
        if mode == "wrong":
            i = size // 2 - start
            if 0 <= i < len(body):
                body = body[:i] + bytes([body[i] ^ 0x5A]) + body[i + 1:]
        length = len(body) - 1 if mode == "short" else len(body)
        if mode == "short":
            body = body[:length]
        self.send_response(206 if start else 200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(length))
        self.send_header("Accept-Ranges", "bytes")
        if start:
            self.send_header("Content-Range", "bytes %d-%d/%d" % (start, size - 1, size))
        self.end_headers()
        what = "%d %s from %d, %d bytes" % (206 if start else 200, mode, start, length)
        self.say(what)
        try:
            if mode == "cut":
                self.wfile.write(body[:len(body) // 2])
                self.wfile.flush()
                self.connection.shutdown(socket.SHUT_RDWR)
                self.close_connection = True
                self.say("closed after %d of %d bytes" % (len(body) // 2, len(body)))
            elif mode == "stall":
                time.sleep(90)
                self.close_connection = True
            elif mode == "slow":
                for i in range(0, len(body), 512):
                    self.wfile.write(body[i:i + 512])
                    self.wfile.flush()
                    time.sleep(1)
            else:
                self.wfile.write(body)
        except OSError:
            self.say("the client left")

    def do_GET(self):
        parts = [p for p in self.path.split("?")[0].split("/") if p]
        if len(parts) == 3 and parts[0] == "download":
            self.download(parts)
            return
        if not parts or parts[-1] != NAME or len(parts) > 3:
            self.send(404, b"404: Not Found")
            self.say("404 (not the manifest's path)")
            return
        mode = parts[0] if len(parts) >= 2 else self.server.mode
        hop = 0
        if mode in ("redirect3", "redirect4") and len(parts) == 3:  # /redirect3/<hop>/manifest-v1.txt
            hop = int(parts[1]) if parts[1].isdigit() else 0
        if mode not in MODES:
            self.send(404, b"404: Not Found")
            self.say("404 (no mode %r)" % mode)
            return
        if mode == "install":
            if not self.server.manifest:
                self.send(404, b"404: Not Found")
                self.say("404 (mode install without --manifest)")
                return
            with open(self.server.manifest, "rb") as f:
                self.send(200, f.read())
            self.say("200 " + self.server.manifest)
        elif mode in FIXTURE:
            self.send(200, self.fixture(mode))
            self.say("200 " + FIXTURE[mode])
        elif mode == "garbage":
            self.send(200, bytes(range(256)) * 4, ctype="application/octet-stream")
            self.say("200 1 KB of bytes that are no manifest")
        elif mode == "html":
            body = (b"<!DOCTYPE html>\n<html><head><title>Sign in to the Wi-Fi</title></head>\n"
                    b"<body><p>Please accept the terms to continue.</p></body></html>\n")
            self.send(200, body, ctype="text/html; charset=utf-8")
            self.say("200 an HTML page")
        elif mode == "404":
            self.send(404, b"404: Not Found")
            self.say("404")
        elif mode == "403":
            self.send(403, b'{"message":"API rate limit exceeded"}', ctype="application/json",
                      headers=(("x-ratelimit-limit", "60"), ("x-ratelimit-remaining", "0"),
                               ("x-ratelimit-reset", str(int(time.time()) + 3600))))
            self.say("403 rate limit")
        elif mode == "429":
            self.send(429, b"Too Many Requests", headers=(("retry-after", "60"),))
            self.say("429")
        elif mode == "redirect":
            self.redirect("/good/" + NAME)
            self.say("302 to /good/" + NAME)
        elif mode == "redirect-bad":
            self.redirect("http://example.invalid/" + NAME)
            self.say("302 to http://example.invalid/" + NAME)
        elif mode in ("redirect3", "redirect4"):
            hops = int(mode[-1])
            to = "/%s/%d/%s" % (mode, hop + 1, NAME) if hop < hops - 1 else "/good/" + NAME
            self.redirect(to)
            self.say("302 (hop %d of %d) to %s" % (hop + 1, hops, to))
        elif mode == "silent":
            self.say("nothing for 15 s, then closed")
            time.sleep(15)
            self.close_connection = True
        elif mode == "slow":
            body = self.fixture("good")
            self.send_response(200)
            self.send_header("Content-Type", "text/plain; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.flush()
            self.say("200 the good manifest, one byte every 2 s (%d bytes: %d s)" % (len(body), 2 * len(body)))
            try:
                for i in range(len(body)):
                    self.wfile.write(body[i:i + 1])
                    self.wfile.flush()
                    time.sleep(2)
            except OSError:
                self.say("the client left during the slow body")
        elif mode == "big":
            line = b"note " + b"x" * 74 + b"\n"
            self.send(200, (line * (8192 // len(line) + 1))[:8188] + b"end\n")
            self.say("200 8 KB")
        elif mode == "503-long":
            body = b"<!DOCTYPE html>\n<html><body>" + b"<p>Something went wrong.</p>\n" * 1500 + b"</body></html>\n"
            self.send(503, body, ctype="text/html; charset=utf-8")
            self.say("503 with %d bytes of HTML" % len(body))
        elif mode == "cut":
            body = self.fixture("good")
            self.send_response(200)
            self.send_header("Content-Type", "text/plain; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body[:len(body) // 2])
            self.wfile.flush()
            self.connection.shutdown(socket.SHUT_RDWR)
            self.close_connection = True
            self.say("200, closed after %d of %d bytes" % (len(body) // 2, len(body)))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--mode", default="good", choices=MODES)
    ap.add_argument("--port", type=int, default=8642)
    ap.add_argument("--lan", action="store_true", help="listen on every interface of this PC (a console on the "
                    "same Wi-Fi), not only on 127.0.0.1")
    ap.add_argument("--dir", default=os.path.join(ROOT, "tests", "update"), help="the folder of the fixtures")
    ap.add_argument("--manifest", help="mode install: the test manifest to serve (update_manifest.py test-install)")
    ap.add_argument("--cia", help="Update now: the file served at /download/<tag>/<file>")
    ap.add_argument("--dl-mode", default="good", choices=DL_MODES)
    ap.add_argument("--port2", type=int, help="the second port (default --port + 1)")
    a = ap.parse_args()
    for f in FIXTURE.values():
        if not os.path.isfile(os.path.join(a.dir, f)):
            sys.exit("update_server: %s is missing in %s (tools/packaging/update_manifest.py test-fixtures)" % (f, a.dir))
    host = "0.0.0.0" if a.lan else "127.0.0.1"
    if a.mode == "install" and not (a.manifest and os.path.isfile(a.manifest)):
        sys.exit("update_server: mode install needs --manifest FILE")
    if a.cia and not os.path.isfile(a.cia):
        sys.exit("update_server: no file %s" % a.cia)
    port2 = a.port2 or a.port + 1
    servers = []
    for port in (a.port, port2):
        srv = ThreadingHTTPServer((host, port), Handler)
        srv.daemon_threads = True
        srv.mode, srv.fixture_dir, srv.manifest = a.mode, a.dir, a.manifest
        srv.cia, srv.dl_mode, srv.port, srv.port2 = a.cia, a.dl_mode, a.port, port2
        servers.append(srv)
    print("update_server: http://%s:%d/%s, mode %s%s; downloads %s by %s (second port %d); Ctrl+C ends it" % (
        host, a.port, NAME, a.mode, " (every interface of this PC: only on a network you trust)" if a.lan else "",
        a.cia or "(no --cia)", a.dl_mode, port2), flush=True)
    threading.Thread(target=servers[1].serve_forever, daemon=True).start()
    try:
        servers[0].serve_forever()
    except KeyboardInterrupt:
        pass
    for srv in servers:
        srv.server_close()


if __name__ == "__main__":
    main()

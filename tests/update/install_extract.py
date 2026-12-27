#!/usr/bin/env python3
# Cuts the functions of source/platform/3ds/update.c that tests/update_install_check.c runs, unchanged, into a file it
# includes (tests/run.sh: build/tests/update_install_frag.inc). With a mutant's name one repair is taken out again
# first: the check must fail with it (tests/run.sh builds six of them as its own control).
# With --download: the request itself (net_perform), update.txt's reader and writer, the whole of step 2 and update_pause, for
# tests/update_download_check.c, and that check's own mutants; and SHIPPED_RCVBUF, the default that the hwsys.c beside
# update.c gives update_rcvbuf.
# usage: python -I install_extract.py [--download] <update.c> <out.inc> [MUTANT]
#        python -I install_extract.py [--download] --list
import os
import re
import sys

download = "--download" in sys.argv
if download:
    sys.argv.remove("--download")
if len(sys.argv) > 1 and sys.argv[1] == "--list":
    sys.argv = sys.argv[:1] + ["", "", "--list"]

mut = sys.argv[3] if len(sys.argv) > 3 else ""
src = "" if mut == "--list" else open(sys.argv[1], encoding="utf-8", newline="").read().replace("\r\n", "\n")

MUT = {
    # the repairs taken out again, one at a time: the harness must fail with each
    "no-second-hash": [("    if (!upd_dl_match(g_ix_file.size, fed_sha, &g_ix_file)) {", "    if (0) {")],
    "hash-not-fed": [("        upd_sha256_add(&fed, buf, rd);\n", "")],
    "hold-2s-limit": [("    while (!ix_get(&g_ix_hold_ack)) {\n        if (ix_get(&g_ix_exit) || ix_get(&g_ix_cancel)) {",
                       "    for (u32 w = 0; !ix_get(&g_ix_hold_ack); w += 10) {\n        if (ix_get(&g_ix_exit) || w >= 2000u) {")],
    "hold-no-cancel": [("        if (ix_get(&g_ix_exit) || ix_get(&g_ix_cancel)) {\n            st = UPI_STOPPED;\n            goto out;\n        }\n        svcSleepThread",
                        "        if (ix_get(&g_ix_exit)) {\n            st = UPI_STOPPED;\n            goto out;\n        }\n        svcSleepThread")],
    "no-hold-wait": [("    while (!ix_get(&g_ix_hold_ack)) {", "    while (0) {")],
    "commit-after-exit": [("    if (ix_get(&g_ix_exit)) { /* the app closes: no commit is begun (the exit waits only for one under way) */",
                           "    if (0) {")],
    "exit-waits-3s": [("for (u32 w = 0; w < IX_EXIT_WAIT_MS && ix_get(&g_ix_running); w += 10)",
                       "for (u32 w = 0; w < 3000u && ix_get(&g_ix_running); w += 10)")],
    "fallback-row": [("        view->row = ix_get(&g_ix_running) ? NULL : \"OK\";", "        view->row = \"OK\";")],
    "badfile-keeps-file": [("        fh = 0;\n        ix_remove(cia);\n        st = UPI_F_BADFILE;", "        fh = 0;\n        st = UPI_F_BADFILE;")],
    "badfile-no-cancel": [("    if (!upd_dl_match(g_ix_file.size, fed_sha, &g_ix_file)) { /* not the bytes that were checked: cancelled, deleted */\n        AM_CancelCIAInstall(ch);\n        ch = 0;",
                           "    if (!upd_dl_match(g_ix_file.size, fed_sha, &g_ix_file)) { /* not the bytes that were checked: cancelled, deleted */\n        ch = 0;")],
    "view-never-releases": [("    } else if (!ix_get(&g_ix_running) || st != UPI_INSTALL)\n        ix_hold(0);", "    }")],
    "close-no-reason": [("    if (st >= UPI_F_OFFLINE && st != g_ix_logged) ix_log_failed(st);\n", "")],
    "close-reason-twice": [("    if (st >= UPI_F_OFFLINE && st != g_ix_logged) ix_log_failed(st);\n",
                            "    if (st >= UPI_F_OFFLINE) ix_log_failed(st);\n")],
    "fed-flag-not-set": [("    ix_set(&g_ix_fed_ok, 1);", "    (void)0;")],
    "unknown-space-is-none": [("    if (R_FAILED(FSUSER_GetArchiveResource(&r, SYSTEM_MEDIATYPE_SD))) return UPD_DL_SPACE_UNKNOWN;",
                               "    if (R_FAILED(FSUSER_GetArchiveResource(&r, SYSTEM_MEDIATYPE_SD))) return 0;")],
    "": [],
}
if download:
    MUT = {
        # one try only, as before the second one was there
        "no-second-try": [("        if (g_ix_try == UPD_TRY_NONE) break;\n", "        break;\n")],
        # the second try asks for the larger buffer again
        "second-try-asks-again": [("        if (g_ix_try == UPD_TRY_NONE) break;\n",
                                   "        if (g_ix_try == UPD_TRY_NONE) break;\n        g_ix_try = UPD_TRY_BUFFER;\n")],
        # a failed buffer is forgotten at the next Update now
        "plain-forgotten": [("    g_ix_try = upd_dl_next_try(UPD_TRY_NONE,", "    plain = 0;\n    g_ix_try = upd_dl_next_try(UPD_TRY_NONE,")],
        # the next start does not look at what update.txt says of it
        "memory-not-read": [("    if (ix_remembered()) ix_set(&g_ix_plain, 1);\n", "")],
        # update.txt is never told
        "memory-not-written": [("    g_dirty_plain = 1;\n", "")],
        # update_rcvbuf= in config.txt cannot ask again, and what it did is remembered for the default
        "memory-despite-the-key": [("    return !g_cfg.update_rcvbuf_given && g_st.has_plain", "    return g_st.has_plain"),
                                   ("    if (g_cfg.update_rcvbuf_given || !ix_get(&g_ix_plain)", "    if (!ix_get(&g_ix_plain)")],
        # the bytes of the first try are thrown away before the second
        "second-try-from-0": [("        if (g_ix_try == UPD_TRY_NONE) break;\n",
                               "        if (g_ix_try == UPD_TRY_NONE) break;\n        ix_remove(part);\n")],
        # B between the tries, or during the last request, does not keep the second from starting
        "second-try-after-b": [("        g_ix_end.stop = ix_get(&g_ix_cancel) || ix_get(&g_ix_exit);\n", ""),
                               ("                if (ix_get(&g_ix_cancel)) return UPI_STOPPED;\n", "")],
        # the network of the first try stays open
        "network-left-open": [("        const Result soc_end = ix_net_close(&net);", "        const Result soc_end = 0;")],
        # a name not found after a socket was changed never counts as the socket's doing
        "lookup-never-ours": [("    g_ix_end.changed = 1;\n", "")],
        # the first lookup, before any socket, is made twice too
        "first-lookup-twice": [("    g_ix_end.no_name = rc == CURLE_COULDNT_RESOLVE_HOST;\n", "    g_ix_end.no_name = 0;\n")],
        # soc refuses once and the try is over
        "soc-asked-once": [("        if (waited >= IX_SOC_MS) goto no;\n", "        goto no;\n")],
        # the page stays at Downloading in the second try
        "page-stays-at-download": [("        ix_set(&g_ix_state, UPI_CONNECT);\n        /* another block",
                                    "        if (n == 1) ix_set(&g_ix_state, UPI_CONNECT);\n        /* another block")],
        # the signed address reaches the log
        "address-in-log": [("    ix_host_of(url, q->host, sizeof q->host);\n",
                            "    snprintf(q->host, sizeof q->host, \"%s\", strstr(url, \"://\") + 3 + 20);\n")],
        # a kept part that cannot be read ends every later update
        "unreadable-part-stays": [("            if (e == UPI_F_SD && !restarts && ix_remove(part) == 0) {", "            if (0) {")],
        # the same for a complete one that cannot be opened
        "unopenable-part-stays": [("    if (!f) {\n        ix_remove(part);\n        return UPI_F_SD;\n    }\n",
                                   "    if (!f) return UPI_F_SD;\n")],
        # the hash taken as the bytes were written throws a good file away
        "stream-hash-decides": [("                    if (!upd_dl_match(g_ix_file.size, got, &g_ix_file)) return UPI_VERIFY;\n",
                                 "                    if (!upd_dl_match(g_ix_file.size, got, &g_ix_file)) return ix_remove(part) != 0 ? UPI_F_SD : UPI_F_BADFILE;\n")],
        "": [],
    }
if mut == "--list":
    print(" ".join(k for k in MUT if k))
    sys.exit(0)
if mut not in MUT:
    sys.exit("install_extract: no mutant " + mut)
for old, new in MUT[mut]:
    if src.count(old) != 1:
        sys.exit(f"extract: pattern x{src.count(old)}: {old[:70]!r}")
    src = src.replace(old, new)

if download: # the request; update.txt; the state, the worker and the main thread's side, from the constants to the process exit; the pause
    hwsys = open(os.path.join(os.path.dirname(sys.argv[1]), "hwsys.c"), encoding="utf-8").read()
    shipped = re.findall(r"^    g_cfg\.update_rcvbuf = (\d+);", hwsys, re.M)
    if len(shipped) != 1:
        sys.exit(f"extract: update_rcvbuf's default x{len(shipped)} in hwsys.c")
    out = [f"#define SHIPPED_RCVBUF {shipped[0]}\n"]
    for head, tail in (("/* ---- one request, and the wait for its connection (both workers) ----", "/* ---- the worker ---- */"),
                       ("/* ---- update.txt (main thread only) ---- */", "/* ---- the result ---- */"),
                       ("#define IX_BUF (", "/* ---- the process exit (top of this file) ----"),
                       ("void update_pause(void) {", "const char *update_note_due(void) {")):
        a = src.find("\n" + head)
        b = src.find("\n" + tail, a)
        if a < 0 or b < a:
            sys.exit("extract: not found: " + head)
        out.append(src[a + 1:b + 1])
    open(sys.argv[2], "w", encoding="utf-8", newline="\n").write("\n".join(out))
    sys.exit(0)

heads = [
    "static u64 sd_free(void) {",
    "static int ix_install(const char *cia, char *buf) {",
    "static void ix_hold(int on) {",
    "static void ix_log_failed(int st) {",
    "int update_install_view(UpdInstView *view) {",
    "void update_install_stop(void) {",
    "void update_install_exit(void) {",
]
out = []
for h in heads:
    a = src.find("\n" + h + "\n")
    if a < 0:
        sys.exit("extract: no " + h)
    b = src.find("\n}\n", a)
    out.append(src[a + 1:b + 3])
open(sys.argv[2], "w", encoding="utf-8", newline="\n").write("\n".join(out))

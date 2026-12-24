"""Builds and runs tests/early_pic_check.c: a picture drawn before its turn (config present_early).

The renderer's own functions are cut out unchanged by tests/cut_functions.py, from source/platform/3ds/pvr_c3d.c,
bottom_c3d.c and early_pic.h; the C program runs them against a model of citro3d's queue, the chip, the two screens and the
game's flips, each script with the key at 0 to 3. Then copies of the cut text with one fault each, two at a time: the
check must fail on every one.

usage: python -I tests/early_pic_check.py CLANG OUT [SCRIPTS]    OUT: the folder for programs and output (build/tests)
prints the C program's lines, then one line for the whole; exit code 1 if anything is wrong"""
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

CLANG, OUT = sys.argv[1], sys.argv[2]
SCRIPTS = sys.argv[3] if len(sys.argv) > 3 else "5000"
HERE = os.path.dirname(os.path.abspath(__file__))
PLAT = os.path.join(HERE, "..", "source", "platform", "3ds")

WANTS_NOW = "int bottom_c3d_wants_now(void) { return g_live && (g_ui_show || (g_dirty && g_line_now)); }"
DRAW = "static int present_draw(int use_fb, int fresh, int unpair_held, int early)"
PIECES = {
    "early_pic_h.inc": ("early_pic.h", [
        "--lines", "typedef struct EarlySwap {",
        " * and the screen's mode is set already: the addresses of its buffers go by it. */",
        "static void early_copy(gxCmdQueue_s *q, C3D_RenderTarget *left, C3D_RenderTarget *right, C3D_RenderTarget *bottom, "
        "u64 t0) {"]),
    "early_pic_state.inc": ("pvr_c3d.c", [
        "--lines", "u64 g_c3d_flip_ticks;", "                                 * alone goes by it */"]),
    "early_pic_bottom.inc": ("bottom_c3d.c", [
        "C3D_RenderTarget *bottom_c3d_hold(void) {", "void bottom_c3d_hold_end(int shown) {", "--lines", WANTS_NOW, WANTS_NOW,
        "int bottom_c3d_wants_frame(int top, int hud, u32 key, u32 key_tex) {"]),
    "early_pic_top.inc": ("pvr_c3d.c", [
        "static void top_left_link(C3D_RenderTarget *t) {", "static void top_pic_mode(int mode, const char *why) {",
        "static void top_time_sample(void) {", "static void top_shown(const TopPic *p) {", "static void early_drop(void) {",
        "static int early_undo(void) {", "void pvr_c3d_early_undo(void) {", "static int early_ready(void) {",
        "static void early_hold(C3D_RenderTarget *target, const TopPic *p) {", "static void early_show(void) {",
        "--lines", DRAW + ";", DRAW + ";", "void pvr_c3d_step_wait(void) {", "static void early_poly(void) {", "static int pvr_c3d_present_inner(int force) {",
        DRAW + " {", "static int present_bottom_only(int capture) {", "static void flip_at_render(u32 r1, u32 w1) {"]),
}

TOP, BOTTOM, HEAD = "early_pic_top.inc", "early_pic_bottom.inc", "early_pic_h.inc"
PLANTS = [  # what is wrong, the piece, the text there, and what stands instead
    ("citro3d shows it at once", TOP, "    target->used = false;\n", ""),
    ("its right eye is copied at once", TOP, "    if (g_early.right) g_early.right->used = false;\n", ""),
    ("the swap at the drawing's end", HEAD, "    if (!at || q->lastEntry < at) return;", "    if (!at) return;"),
    ("the swap one copy early", HEAD, " + (right != NULL) + (bottom != NULL), __ATOMIC_RELEASE",
     " + (right != NULL), __ATOMIC_RELEASE"),
    ("the swap asked for after the copies", HEAD, "    if (right) early_copy_one(right);\n    early_copy_one(left);\n",
     "    if (right) early_copy_one(right);\n    const u32 at = g_eswap.at;\n    g_eswap.at = 0;\n    early_copy_one(left);\n"
     "    g_eswap.at = at;\n"),
    ("the queue stays stopped", HEAD, "    gxCmdQueueRun(q);", "    (void)q;"),
    ("a bottom frame in between is not noted", TOP, "        g_early.lost = 1;", "        (void)0;"),
    ("the bottom picture is not drawn anew", TOP,
     "        if (g_early.bottom) bottom_c3d_hold_end(0); /* its pass anew */\n", ""),
    ("undone with the wrong buffers", TOP, "    g_build ^= 1; /* the drawing flipped it: its buffers are the other set */\n", ""),
    ("undone when its vertices are gone", TOP, "    if (!g_flight_verts || g_flight_verts != g_frame_verts) return 0;\n",
     "    g_flight_verts = g_frame_verts;\n"),
    ("a dropped one shown when 3D is taken back", TOP, "    g_early.on = 0;\n    g_early.over = 1;\n", "    g_early.on = 0;\n"),
    ("the screenshot after the change", TOP, "    } else if (g_shot_req) {", "    } else if (0) {"),
    ("the Menu drawn with a picture that waits", TOP, " || bottom_c3d_wants_now()) return 0;", ") return 0;"),
    ("a screenshot of a bottom picture that was given up", BOTTOM, "if (shown) g_bt_ahead = 0;",
     "g_bt_ahead = 0;\n    if (shown) (void)0;"),
    ("a text that waits with the picture", BOTTOM, "(g_dirty || pending || g_unshown)", "(g_dirty || pending)"),
    ("a flip that does not see it", TOP, "        } else if (g_in_flip || named", "        } else if (named"),
    ("a question that is asked only once", TOP, "        if ((g_rj_open && render_job_busy()) || !gxq_idle(g_c3dq)) return;\n",
     "        if ((g_rj_open && render_job_busy()) || !gxq_idle(g_c3dq)) { g_ta_poly_ask = 0; return; }\n"),
    ("drawn with the slider down after it was drawn in 3D", TOP, "g_early.pic.in3d && early_undo()) {", "0) {"),
]


def cut():
    text = {}
    frag = os.path.join(OUT, "early_pic_frag")
    os.makedirs(frag, exist_ok=True)
    for name, (src, pieces) in PIECES.items():
        path = os.path.join(frag, name)
        r = subprocess.run([sys.executable, "-I", os.path.join(HERE, "cut_functions.py"), os.path.join(PLAT, src), path] + pieces,
                           capture_output=True, text=True)
        if r.returncode:
            sys.exit("early_pic: " + (r.stderr or r.stdout).strip())
        text[name] = open(path, encoding="utf-8").read()
    return text


def build_run(tag, text, scripts, flags):
    """the text in a folder of its own, the program and its lines"""
    frag = os.path.join(OUT, "early_pic_" + tag)
    os.makedirs(frag, exist_ok=True)
    for name, t in text.items():
        with open(os.path.join(frag, name), "w", encoding="utf-8", newline="\n") as f:
            f.write(t)
    exe = os.path.join(OUT, "early_pic_%s.exe" % tag)
    r = subprocess.run([CLANG, "-std=gnu11", "-Wno-unused-function", "-D_CRT_SECURE_NO_WARNINGS",
                        "-I" + os.path.join(HERE, "..", "source"), "-I" + frag, os.path.join(HERE, "early_pic_check.c"), "-o", exe] + flags,
                       capture_output=True, text=True)
    if r.returncode:
        return None, r.stderr
    r = subprocess.run([exe, scripts], capture_output=True, text=True, timeout=900)
    return r.returncode, r.stdout.replace("\r", "")


def plant(k):
    name, piece, old, new = PLANTS[k]
    if TEXT[piece].count(old) != 1:
        return "%s: its text stands there %d times" % (name, TEXT[piece].count(old))
    text = dict(TEXT)
    text[piece] = text[piece].replace(old, new)
    rc, lines = build_run("p%02d" % k, text, "2500", ["-O1", "-w"])
    if rc is None:
        return "%s: does not build: %s" % (name, lines[:300])
    return None if rc == 1 and "FAIL" in lines else "not found: %s" % name


TEXT = cut()
rc, lines = build_run("frag", TEXT, SCRIPTS, ["-O2", "-Wall", "-Werror"])
if rc is None:
    print(lines[:2000])
    print("does not build")
    sys.exit(1)
last = lines.strip().split("\n")[-1]
if rc:
    print(lines.strip())
    print(last)
    sys.exit(1)
with ThreadPoolExecutor(2) as pool:
    bad = [b for b in pool.map(plant, range(len(PLANTS))) if b]
for b in bad:
    print("  early_pic: " + b)
print("%s; %d of %d planted faults found" % (last, len(PLANTS) - len(bad), len(PLANTS)))
sys.exit(1 if bad else 0)

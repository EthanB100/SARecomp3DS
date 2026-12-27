"""Builds and runs tests/mipmake_run_check.c: the made levels in the renderer (config mipmake).

The pieces are cut out unchanged by tests/cut_functions.py: from source/platform/3ds/pvr_c3d.c the texture cache with
tex_make, the batches, the job's shadow, the post's lines and mipmake_ab; from hwsys.c the keys; from
source/platform/host/rjcheck.c the PC's copy of the batches. The C program runs them against models of the linear memory,
the processor's cache, the chip and the game. Then copies of the cut text with one fault each, two at a time: the check must
fail on every one.

usage: python -I tests/mipmake_run_check.py CLANG OUT [STEPS [only]]    OUT: the folder for programs and output (build/tests);
only: without the planted faults
prints the C program's lines, then one line for the whole; exit code 1 if anything is wrong"""
import os
import re
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

CLANG, OUT = sys.argv[1], sys.argv[2]
STEPS = sys.argv[3] if len(sys.argv) > 3 else "6000"
HERE = os.path.dirname(os.path.abspath(__file__))
PLAT = os.path.join(HERE, "..", "source", "platform")
C3D, SYS, PC = "3ds/pvr_c3d.c", "3ds/hwsys.c", "host/rjcheck.c"


def line(s):
    return ["--lines", s, s]


NOINL = "static __attribute__((noinline)) "
PIECES = {
    "mipmake_run_types.inc": (C3D, ["--lines", "typedef struct Tex {", "} Tex;", "--lines", "typedef struct Batch {", "} Batch;"]),
    "mipmake_run_cache.inc": (C3D, line(
        "static int tex_in_flight(u32 used) { return g_gpu_busy && g_inflight_use && used >= g_inflight_use; }") + [
        "static int tex_defer_free(C3D_Tex *t) {", "static inline u32 morton(u32 x, u32 y) {", "static GPU_TEXCOLOR tex_format(u32 tcw) {",
        "static void tex_upload_img(void *data, int w, int h, GPU_TEXCOLOR fmt, const u32 *argb) {",
        "static int tex_init(C3D_Tex *t, int w, int h, GPU_TEXCOLOR fmt, int nlv) {",
        "static void tex_levels(Tex *slot, const PvrFrame *f, u32 tcw, u32 tsp, GPU_TEXCOLOR fmt) {",
        "static u32 vram_epochs_update(void) {", "static inline u32 tex_bucket(u32 tcw, u32 sz) {", "static void tex_unlink(Tex *t) {",
        "static void tex_link(Tex *t) {", "static int lin_give(void) {", "static void tex_evict_old(void) {",
        "static void text_fringe(u16 *px, u32 n) {",
        "static int yuv_decode(Tex *slot, const PvrFrame *f, u32 tcw, u32 tsp, u32 cols, u32 rows) {",
        "--lines", "#define MADE_BUDGET (64 * 1024)",
        "static int g_made_hide;                    /* config mipmake_ab: this picture is drawn as without them */",
        "static void tex_make(Tex *t, u32 n, u32 prev_used) {", "static Tex *get_tex_body(const PvrFrame *f, u32 tcw, u32 tsp, int scan) {",
        "static inline u32 tex_lod(Tex *t, u32 tsp, s32 flat_lod, int mk) {", "static void gpu_idle(void) {"]),
    "mipmake_run_batch.inc": (C3D, line(
        "typedef struct TexMemo { Tex *tex; u32 tcw, sz; int cand; } TexMemo; /* the last texture looked up (cand: as a text window's) */") + [
        "static inline int text_cand(const PvrPoly *pp) {",
        "--lines", "#define PIC_FLAT 0x01u   /* every vertex at one depth (1/w, core/video/pvr_picflat.h): screen-parallel, what the",
        "#define PIC_MADE 0x08u   /* poly_made's answer (made_again), translucent polygons only */",
        NOINL + "u32 poly_vtx(const RjJob *j, RjResult *r, u32 pi, u32 tr, u32 need) {", "static inline int poly_cut_hdr(const PvrPoly *pp) {",
        NOINL + "void poly_pic(const RjJob *j, RjResult *r, const PvrPoly *pp, u32 pi, u32 tr,",
        NOINL + "u32 poly_flat_idx(const RjJob *j, RjResult *r, u32 pi, u32 tr) {",
        NOINL + "int poly_made(const RjJob *j, RjResult *r, const PvrPoly *pp, u32 pi, u32 tr) {",
        "static inline int made_again(const RjJob *j, RjResult *r, const PvrPoly *pp, u32 pi, u32 tr) {",
        NOINL + "Batch *poly_batch(const RjJob *j, RjResult *r, u32 pi, u32 tr, Batch *b, u32 n,",
        NOINL + "Batch *window_move(const RjJob *j, RjResult *r, Batch *b, u32 t, u32 n, u32 *base) {",
        "static int batch_eq(const Batch *a, const Batch *b) {",
        "static s16 made_lod(u32 w, u32 h, S3dScale sc, int sharp) {"] + line(
        "static struct { u32 pics, n[2]; float ms[2]; u8 sub; } g_made_ab; /* sub: the picture on the chip, 1 with, 2 without them, 0 neither */") + [
        "static void made_ab_sample(float d) {", "void pvr_c3d_made_line(u64 frame) {"]),
    "mipmake_run_post.inc": (C3D, ["--lines", "    j->made = g_cfg.mipmake && g_cfg.mips;", "    g_made_left = MADE_BUDGET;"]),
    "mipmake_run_ab_hide.inc": (C3D, line("    g_made_hide = g_cfg.mipmake_ab && !use_fb && (g_made_ab.pics++ / (u32)g_cfg.mipmake_ab & 1u);")),
    "mipmake_run_ab_side.inc": (C3D, line("    g_made_ab.sub = (u8)(!g_cfg.mipmake_ab || use_fb ? 0 : 1 + g_made_hide);")),
    "mipmake_run_ab_bottom.inc": (C3D, line("        g_made_ab.sub = 0; /* nor to a side of mipmake_ab */")),
    "mipmake_run_keys.inc": (SYS, ["--lines", '    else if (!strcasecmp(k, "mipmake")) { /* hw.h: 0, 1 or 2 exactly */', "    }",
                                   "--lines", '    else if (!strcasecmp(k, "mipmake_ab")) {', "    }"]),
    "mipmake_run_pc_types.inc": (PC, ["--lines", "typedef struct RjBatch {", "} RjBatch;"]),
    "mipmake_run_pc.inc": (PC, [
        "static void batch_state(RjBatch *b, u32 pt_ref) {", "static void new_batch_from(RjBatch *b, const PvrPoly *pp, void *tex, u32 first, u32 base) {",
        "static int same_batches(const RjBatch *a, const RjBatch *b, u32 n) {",
        "static u32 poly_vtx(RjOut *o, const PvrFrame *f, u32 pi, u32 tr, u32 need) {", "static int poly_cut_hdr(const PvrPoly *pp) {",
        "static void poly_pic(RjOut *o, const PvrFrame *f, const PvrPoly *pp, u32 pi, u32 tr, s16 *flat, u32 *tsp, u8 *cut) {",
        "static u32 poly_flat_idx(RjOut *o, const PvrFrame *f, u32 pi, u32 tr) {",
        "static int poly_made(RjOut *o, const PvrFrame *f, const PvrPoly *pp, u32 pi, u32 tr) {",
        "static RjBatch *poly_batch(RjOut *o, const PvrFrame *f, u32 pi, u32 tr, void *tex, RjBatch *b, u32 n, u32 base) {",
        "static RjBatch *window_move(RjOut *o, RjBatch *b, u32 t, u32 n, u32 *base) {"]),
}
CACHE, BATCH, POST, KEYS, COPY = ("mipmake_run_%s.inc" % s for s in ("cache", "batch", "post", "keys", "pc"))
HIDE, SIDE, BOTTOM = ("mipmake_run_ab_%s.inc" % s for s in ("hide", "side", "bottom"))

FREES = "        if (!busy) C3D_TexDelete(&t->tex);\n        else tex_defer_free(&t->tex);"
PLANTS = [  # what is wrong, the piece, the text there, and what stands instead
    ("a slot used again keeps the levels of another texture", CACHE, "    if (fresh) slot->made = (PvrMade){.room = slot->made.room};\n", ""),
    ("new contents keep the old levels", CACHE, "        pvr_made_changed(&slot->made);\n", ""),
    ("new memory counts as having room", CACHE, "        slot->made.room = 0;\n", ""),
    ("the picture is not copied to the new memory", CACHE, "        memcpy(nt.data, t->tex.data, full * 2);\n", ""),
    ("half of the picture is copied", CACHE, "        memcpy(nt.data, t->tex.data, full * 2);\n", "        memcpy(nt.data, t->tex.data, full);\n"),
    ("the chip keeps the old address", CACHE, "        t->pa3 = osConvertVirtToPhys(nt.data) >> 3;\n", ""),
    ("memory freed while the chip reads it", CACHE, FREES, "        C3D_TexDelete(&t->tex);"),
    ("the chip is not asked for whether it reads it", CACHE, "        const int busy = tex_in_flight(prev_used);\n        C3D_Tex nt;",
     "        const int busy = 0;\n        C3D_Tex nt;"),
    ("the old memory never freed", CACHE, FREES, "        ;"),
    ("the list of old memory runs over", CACHE, "(busy && g_ndefer >= 16)", "0"),
    ("the levels at the wrong place", CACHE, "        u16 *dst = src + sw * sh; /* the levels", "        u16 *dst = src + sw * sh / 2; /* the levels"),
    ("no flush", CACHE, "    c3d_flush(t->tex.data, (full + low) * 2);\n", ""),
    ("the picture flushed, not its levels", CACHE, "    c3d_flush(t->tex.data, (full + low) * 2);\n", "    c3d_flush(t->tex.data, full * 2);\n"),
    ("the levels in another format", CACHE, "(t->tcw >> 27) & 7, lv);", "(t->tcw >> 26) & 7, lv);"),
    ("one level too many", CACHE, "    t->made.n = (u8)n;\n", "    t->made.n = (u8)(n + 1);\n"),
    ("one level too few", CACHE, "    t->made.n = (u8)n;\n", "    t->made.n = (u8)(n - 1);\n"),
    ("citro3d is told of the levels", CACHE, "        nt.maxLevel = 0;\n", ""),
    ("no memory kept free", CACHE, "(full + low) * 2 + MADE_FREE;", "(full + low) * 2;"),
    ("another floor", CACHE, "#define MADE_FREE (2u << 20)", "#define MADE_FREE (1u << 20)"),
    ("old textures never go first", CACHE, "        if (linearSpaceFree() < need && g_use_counter - evicted > MADE_EVICT) {", "        if (0) {"),
    ("old textures go first every time", CACHE, "            evicted = g_use_counter;\n", ""),
    ("put off, and asked again at once", CACHE, "            pvr_made_put_off(&t->made);\n", ""),
    ("the budget never used up", CACHE, "    g_made_left -= (int)full;\n", ""),
    ("the budget never given", POST, "    g_made_left = MADE_BUDGET;\n", ""),
    ("memory moved though it has room", CACHE, "    if (t->made.room < n) {", "    if (1) {"),
    ("the room is forgotten", CACHE, "        t->made.room = (u8)n;\n", ""),
    ("nobody asks for the levels", CACHE, "    t->made.want = 1;", "    t->made.want = 0;"),
    ("a flat picture drawn with them", CACHE, "    if (LIKELY(!mk)) return", "    if (LIKELY(!mk) && !t->made.n) return"),
    ("bias 0", BATCH, "    return (s16)pvr_made_bias(g_cfg.mipmake,", "    return 0 & (s16)pvr_made_bias(g_cfg.mipmake,"),
    ("the bias of the flat target in 3D", POST, "s3d_scale(g_ssaa, g_top800, j->s3d)", "s3d_scale(g_ssaa, g_top800, 0)"),
    ("the bias without texsharp's", POST, ", j->sharp_lod);", ", 0);"),
    ("asked for with mips=0", POST, "g_cfg.mipmake && g_cfg.mips;", "g_cfg.mipmake;"),
    ("the bias never reaches the batch", BATCH, "    if (mk) flat = j->made_lod;\n", ""),
    ("a flat picture asks for them", BATCH, "    return !(poly_vtx(j, r, pi, tr, PIC_FLAT) & PIC_FLAT);", "    return 1;"),
    ("light added with them, whatever its alpha", BATCH, " || !pvr_made_fits(pp->list, pp->tcw, pp->tsp)) return 0;", ") return 0;"),
    ("the fit asked of the wrong list", BATCH, "!pvr_made_fits(pp->list, pp->tcw, pp->tsp)", "!pvr_made_fits(PVR_LIST_TRANS, pp->tcw, pp->tsp)"),
    ("corners read that were never made", BATCH, "    if (r->by_index && pp->list == PVR_LIST_OPAQUE) return !poly_flat_idx(j, r, pi, tr);\n", ""),
    ("drawn by index a flat picture asks for them", BATCH, "return !poly_flat_idx(j, r, pi, tr);", "return 1;"),
    ("drawn by index nothing opaque asks for them", BATCH, "return !poly_flat_idx(j, r, pi, tr);", "return 0;"),
    ("drawn by index a polygon in two places is judged twice", BATCH, "    if (m && *m) return *m & PIC_FLAT;\n", ""),
    ("the answer kept is always yes", BATCH, "PIC_MADE << 4 | (mk ? PIC_MADE : 0)", "PIC_MADE << 4 | PIC_MADE"),
    ("the answer kept is always no", BATCH, "PIC_MADE << 4 | (mk ? PIC_MADE : 0)", "PIC_MADE << 4"),
    ("the answer kept for the polygon beside it", BATCH, "RJ_MAX_POLYS ? &j->tgt.pic_memo[pi] : NULL;\n    if (m && (*m & PIC_MADE << 4))",
     "RJ_MAX_POLYS ? &j->tgt.pic_memo[pi & ~1u] : NULL;\n    if (m && (*m & PIC_MADE << 4))"),
    ("keeping it forgets the other verdicts", BATCH, "    if (m) *m |= (u8)(PIC_MADE << 4", "    if (m) *m = (u8)(PIC_MADE << 4"),
    ("two batches in one, one of them flat", BATCH, " && b->mk == mk && cls == b->s3d)", " && cls == b->s3d)"),
    ("a batch forgets that it asked", BATCH, "    b->mk = mk;\n", ""),
    ("the shadow does not compare it", BATCH, "a->ofs == b->ofs && a->mk == b->mk &&", "a->ofs == b->ofs &&"),
    ("mipmake_ab: left out for good", HIDE, "    g_made_hide = g_cfg.mipmake_ab &&", "    g_made_hide = 1 || g_cfg.mipmake_ab &&"),
    ("mipmake_ab: never left out", HIDE, "    g_made_hide = g_cfg.mipmake_ab &&", "    g_made_hide = 0 && g_cfg.mipmake_ab &&"),
    ("mipmake_ab: the two sides swapped", SIDE, " : 1 + g_made_hide);", " : 2 - g_made_hide);"),
    ("mipmake_ab: the framebuffer view on a side", SIDE, " || use_fb ? 0", " ? 0"),
    ("mipmake_ab: the bottom screen's frame on a side", BOTTOM, "g_made_ab.sub = 0;", "(void)0;"),
    ("mipmake_ab: the line's sides swapped", BATCH, "(unsigned long)g_made_ab.n[0], (double)(g_made_ab.n[0] ? g_made_ab.ms[0]",
     "(unsigned long)g_made_ab.n[0], (double)(g_made_ab.n[0] ? g_made_ab.ms[1]"),
    ("the key does nothing", KEYS, "g_cfg.mipmake = v[0] - '0';", "g_cfg.mipmake = 0;"),
    ("the key takes 3", KEYS, "v[0] <= '2'", "v[0] <= '3'"),
    ("the measuring key does nothing", KEYS, "g_cfg.mipmake_ab = x;", "g_cfg.mipmake_ab = 0;"),
    ("the PC's copy: another bias", COPY, "pvr_made_bias(g_made, -256, g_sharp_lod)", "pvr_made_bias(g_made, 0, g_sharp_lod)"),
    ("the PC's copy: two batches in one", COPY, "b->flat_lod == flat && b->mk == mk)", "b->flat_lod == flat)"),
    ("the PC's copy: a flat picture asks for them", COPY, "    return !(poly_vtx(o, f, pi, tr, PIC_FLAT) & PIC_FLAT);", "    return 1;"),
    ("the PC's copy: drawn by index a flat picture asks for them", COPY, "return !poly_flat_idx(o, f, pi, tr);", "return 1;"),
    ("the PC's copy: light added with them", COPY, " || !pvr_made_fits(pp->list, pp->tcw, pp->tsp)) return 0;", ") return 0;"),
    ("the PC's copy: the last batch not compared", COPY, "for (u32 i = 0; i < n; i++)", "for (u32 i = 0; i + 1 < n; i++)"),
]


def members(text, struct):
    """the names of a struct's members, one MEMBER(name) a line"""
    body = re.search(r"typedef struct %s \{(.*?)\n\} %s;" % (struct, struct), text, re.S).group(1)
    body = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
    names = [re.search(r"(\w+)\s*$", n).group(1) for d in body.split(";") if d.strip() for n in d.split(",")]
    return "".join("MEMBER(%s)\n" % n for n in names)


def cut():
    text = {}
    frag = os.path.join(OUT, "mipmake_run_frag")
    os.makedirs(frag, exist_ok=True)
    for name, (src, pieces) in PIECES.items():
        path = os.path.join(frag, name)
        r = subprocess.run([sys.executable, "-I", os.path.join(HERE, "cut_functions.py"), os.path.join(PLAT, src), path] + pieces,
                           capture_output=True, text=True)
        if r.returncode:
            sys.exit("mipmake_run: " + (r.stderr or r.stdout).strip())
        text[name] = open(path, encoding="utf-8").read()
    text["mipmake_run_members.inc"] = members(text["mipmake_run_types.inc"], "Batch")
    text["mipmake_run_pc_members.inc"] = members(text["mipmake_run_pc_types.inc"], "RjBatch")
    return text


def build_run(tag, text, steps, flags):
    """the text in a folder of its own, the program and its lines"""
    frag = os.path.join(OUT, "mipmake_run_" + tag)
    os.makedirs(frag, exist_ok=True)
    for name, t in text.items():
        with open(os.path.join(frag, name), "w", encoding="utf-8", newline="\n") as f:
            f.write(t)
    exe = os.path.join(OUT, "mipmake_run_%s.exe" % tag)
    r = subprocess.run([CLANG, "-std=gnu11", "-ffp-contract=off", "-Wno-unused-function", "-D_CRT_SECURE_NO_WARNINGS",
                        "-I" + os.path.join(HERE, "..", "source"), "-I" + frag, os.path.join(HERE, "mipmake_run_check.c"), "-o", exe] + flags +
                       ([] if os.name == "nt" else ["-lm"]), capture_output=True, text=True)
    if r.returncode:
        return None, r.stderr
    r = subprocess.run([exe, steps], capture_output=True, text=True, timeout=900)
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
    FOUND[k] = next((x for x in lines.split("\n") if x.startswith("FAIL")), "no line")
    return None if rc == 1 and "FAIL" in lines else "not found: %s" % name


TEXT, FOUND = cut(), {}
rc, lines = build_run("frag", TEXT, STEPS, ["-O2", "-Wall", "-Werror"])
if rc is None:
    print(lines[:2000])
    print("does not build")
    sys.exit(1)
last = lines.strip().split("\n")[-1]
if rc:
    print(lines.strip())
    print(last)
    sys.exit(1)
if sys.argv[4:] == ["only"]:
    print(last)
    sys.exit(0)
with ThreadPoolExecutor(2) as pool:
    bad = [b for b in pool.map(plant, range(len(PLANTS))) if b]
with open(os.path.join(OUT, "mipmake_run_plants.txt"), "w", encoding="utf-8", newline="\n") as f: # which line found which fault
    f.writelines("%s: %s\n" % (PLANTS[k][0], FOUND.get(k, "not run")) for k in range(len(PLANTS)))
for b in bad:
    print("  mipmake_run: " + b)
print("%s; %d of %d planted faults found" % (last, len(PLANTS) - len(bad), len(PLANTS)))
sys.exit(1 if bad else 0)

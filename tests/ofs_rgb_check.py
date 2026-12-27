"""The offset colour in its own red, green and blue (config colofs; docs/design/rendering.md, "The offset colour").

1. The two vertex programs for it (source/platform/3ds/pvr_gpu_rgb.v.pica, pvr_gpu3d_rgb.v.pica) are today's two with the
   changes of CHANGES below and no other, and one instruction less. Run in the chip's number format (vsh_corner_check.py) on
   random corners: place, colour, texture coordinates and fog are today's to the bit; each part of the offset colour comes
   out where its ramp takes it from (five steps a texel, the first at half a texel); of a grey one all three are equal.
2. tests/ofs_rgb_check.c: the ramps, the combiner and the five loops that write a picture's batches, cut out of
   source/platform/3ds/pvr_c3d.c by tests/cut_functions.py, against a model of the chip.
Copies with one fault each, of the programs and of the C text, must fail.

usage: python -I tests/ofs_rgb_check.py CLANG OUT     OUT: the folder for programs and output (build/tests)
prints what is wrong, then one line for the whole; exit code 1 if anything is"""
import importlib.util
import os
import random
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

CLANG, OUT = sys.argv[1], sys.argv[2]
HERE = os.path.dirname(os.path.abspath(__file__))
PLAT = os.path.join(HERE, "..", "source", "platform", "3ds")
C3D = os.path.join(PLAT, "pvr_c3d.c")
spec = importlib.util.spec_from_file_location("vsh", os.path.join(HERE, "vsh_corner_check.py"))
vsh = importlib.util.module_from_spec(spec)
spec.loader.exec_module(vsh)
bad = []

# ---- 1. the programs ----
HEAD = ("; ---- the offset colour's own red, green and blue (config colofs): %s with the changes tests/ofs_rgb_check.py\n"
        "; makes in it (it compares the two); the same uniforms in the same registers, one constant more, one instruction less ----\n")
KR = ".constf p2b(32.0, 64.0, 128.0, 1e30)\n"
CHANGES = [
    (";   offset brightness (R + G + B) / 765 -> texcoord1.x\n",
     ";   offset colour, each part to its place on its ramp (kr): blue -> texcoord1.x, red and green -> texcoord2\n"),
    (KR, KR + ".constf kr(0.003125, 0.0078125, 0.0, 0.0) ; the offset colour's ramps, 64 texels of 5 steps: 1 / 320, half a texel\n"),
    (".out outtc1 texcoord1\n", ".out outtc1 texcoord1 o3.xy\n.out -      texcoord2 o3.zw\n"),
    ("\t; ---- texcoord1: offset brightness, fog visibility ----\n",
     "\t; ---- texcoord1 and 2, one register: offset colour, fog visibility ----\n"),
    ("\tdp3 r5.x, r7.wwww, inofs.xyzz    ; (B + G + R) / 765\n",
     "\tmov r5.x, kr.yyyy                ; (only one source may be a uniform)\n"
     "\tmad outtc1.xzw, inofs.xxzy, kr.xxxx, r5.xxxx ; B, R, G\n"),
    ("\tmad r5.y, r14.y, r12.y, r14.x    ; vis + step * frac\n\tmov r5.zw, kc.zzzw               ; (0, 1)\n\tmov outtc1, r5\n",
     "\tmad outtc1.y, r14.y, r12.y, r14.x ; vis + step * frac\n"),
]


def read(path):
    return open(path, encoding="utf-8", newline="").read().replace("\r\n", "\n")


def changed(text, name):
    for old, new in CHANGES:
        if text.count(old) != 1:
            sys.exit("ofs_rgb: %s has %d times: %s" % (name, text.count(old), old.strip()))
        text = text.replace(old, new)
    return HEAD % name + text


def bits(v):
    return [repr(x) for x in v]


def corners(old, new, n):
    """what is wrong with the program new beside old on n corners, or None"""
    p, q = vsh.Program(old), vsh.Program(new)
    if len(q.code) != len(p.code) - 1:
        return "%d instructions, should be %d" % (len(q.code), len(p.code) - 1)
    rng = random.Random(5)
    for i in range(n):
        vsh.near, vsh.zero_inf = bool(i & 1), (0.0, vsh.NAN)[i >> 1 & 1]
        eye, stereo = vsh.STEREO[i % 4] if "stereo" in p.arrays else vsh.STEREO[0]
        grey = i % 3 == 0
        ofs = [rng.randrange(256)] * 3 if grey else [rng.choice((0, 255, rng.randrange(256))) for _ in range(3)]
        attr = [[vsh.f24(vsh.to32(v)) for v in (rng.uniform(-100, 740), rng.uniform(-100, 580), rng.uniform(1e-4, 1.0), 1.0)],
                [vsh.f24(rng.uniform(-4, 4)), vsh.f24(rng.uniform(-4, 4)), 0.0, 1.0],
                [float(rng.randrange(256)) for _ in range(4)], [float(v) for v in ofs] + [float(rng.randrange(256))]]  # B, G, R, A
        u = vsh.uniforms(p, 1e-4, 1.0, i % 2 == 0, (1.0, 0.1, 40.0)[i % 3], eye, stereo)
        a, b = p.run(u, attr), q.run(u, attr)
        for sem in ("position", "texcoord0", "color"):
            if bits(a[sem]) != bits(b[sem]):
                return "%s is another one: %r, %r" % (sem, a[sem], b[sem])
        if bits(a["texcoord1"][1:2]) != bits(b["texcoord1"][1:2]):
            return "the fog coordinate is another one"
        parts = [b["texcoord1"][0], b["texcoord2"][1], b["texcoord2"][0]]  # blue, green, red
        if any(abs(x - (v / 5.0 + 0.5) / 64) > 1.0 / 32768 for x, v in zip(parts, ofs)):  # a hundredth of a step
            return "the offset colour B %d G %d R %d comes out as %r" % (*ofs, parts)
        if grey and bits(parts) != bits(parts[:1] * 3):
            return "the grey offset colour %d is not grey to the bit" % ofs[0]
    return None


PROGRAM_PLANTS = [  # another text: the comparison with the made one finds each; these must fall to the corners as well
    ("red and blue changed over", "outtc1.xzw, inofs.xxzy", "outtc1.xzw, inofs.zxxy"),
    ("red and green changed over", ".out -      texcoord2 o3.zw", ".out -      texcoord2 o3.wz"),
    ("green is the alpha", "outtc1.xzw, inofs.xxzy", "outtc1.xzw, inofs.xxzw"),
    ("green not written", "mad outtc1.xzw, inofs", "mad outtc1.xz, inofs"),
    ("no half a texel", "kr.xxxx, r5.xxxx", "kr.xxxx, kc.zzzz"),
    ("a ramp as wide as the texture", "kr(0.003125,", "kr(0.00390625,"),
    ("the fog without its step", "mad outtc1.y, r14.y, r12.y, r14.x", "mov outtc1.y, r14.x"),
    ("the place moved", "mov r4.w, kc.w ", "mov r4.w, kc.y "),
]
n_programs = 0
for base in ("pvr_gpu", "pvr_gpu3d"):
    old, new = read(os.path.join(PLAT, base + ".v.pica")), read(os.path.join(PLAT, base + "_rgb.v.pica"))
    if new != changed(old, base + ".v.pica"):
        bad.append("%s_rgb.v.pica is not %s.v.pica with the changes" % (base, base))
    why = corners(old, new, 6000)
    if why:
        bad.append("%s_rgb.v.pica: %s" % (base, why))
    for name, a, b in PROGRAM_PLANTS:
        n_programs += 1
        if new.count(a) != 1:
            bad.append("%s_rgb.v.pica: the text of the fault '%s' stands there %d times" % (base, name, new.count(a)))
        elif not corners(old, new.replace(a, b), 200):
            bad.append("%s_rgb.v.pica: not found: %s" % (base, name))

# ---- 2. the C text ----
RAMP = "    g_ramp_ok = C3D_TexInit(&g_ramp, 256, 64, GPU_RGBA8);"
NOINL = "static __attribute__((noinline)) "
LOOPS = ["static void draw_batches_raw(u32 voff, u32 ioff) {", NOINL + "void draw_batches_raw_idx(u32 voff, u32 aoff, u32 ioff) {",
         "static void draw_batches_raw_parents(u32 voff, u32 ioff) {", "static void draw_batches_raw_s3d(u32 voff, u32 ioff, u32 svoff) {",
         "static void draw_batches_raw_ab(u32 voff, u32 ioff) {"]
UNITS = "#define UNITS_RGB(on) ((on) ? 7u : 3u) /* GPUREG_TEXUNIT_CONFIG's low byte: units 0 and 1, and 2 */"
PIECES = {
    "ofs_rgb_new.inc": [
        "static inline u32 morton(u32 x, u32 y) {", "static inline u32 tile_offset(u32 x, u32 y, u32 w, u32 h) {",
        "static const TexEnvSet *texenv_get(u32 key) {", "--lines", "#define OFS_RAMP 64u",
        "#define OFS_TEXEL(x) ((x) < 51u ? (x) * 5u : 255u)", "--lines", "static u32 *g_cmd, *g_cmd_end;",
        "/* TEXUNIT0 parameters as bind_tex() sets them */", "static inline void cmd_tex0(const Tex *t, u32 param, u32 lod) {",
        "--lines", UNITS, UNITS, "static inline void cmd_ofs_open(void) { /* 8 words */",
        "static inline void cmd_ofs(const TexEnvSet *te, u32 ofs) { /* 6 words, 14 at 1 */",
        "static inline void cmd_fog(const TexEnvSet *te, u32 fog, u32 fogc) { /* 6 words */",
        "static inline void cmd_ofs_close(void) { /* 8 words */", "static inline void cmd_tnear(void) { /* 4 words */",
        "static void cmd_place_wide(float wide) {", "--lines", "#define SRC_CFG2(stride, comps) ((u32)(stride) << 16 | (u32)(comps) << 28)",
        "#define SRC_CFG2(stride, comps) ((u32)(stride) << 16 | (u32)(comps) << 28)", "static inline void cmd_src(u32 off, int arena) {",
        "static void ofs_rgb_free(void) {", "static const char *ofs_rgb_make(void) {"] + LOOPS,
    "ofs_rgb_loops.inc": LOOPS,
    "ofs_rgb_ramp.inc": ["--lines", RAMP, '    } else dc_log("c3d: ramp texture (64 KB) failed: no offset colour or fog\\n");'],
}
OPEN = "    int near = !g_cfg.tnear;\n    cmd_open();\n    cmd_ofs_open();\n"
END = "    cmd_ofs_close();\n    cmd_close();\n}\n"


def in_loop(k, old, new):
    """a fault in the k-th loop alone"""
    def f(text):
        a = text.index("\n" + LOOPS[k] + "\n")
        b = text.index("\n}\n", a)
        assert text.count(old, a, b + 3) == 1, (LOOPS[k], old, text.count(old, a, b + 3))
        return text[:a] + text[a:b + 3].replace(old, new) + text[b + 3:]
    return f


def text_of(old, new):
    def f(text):
        assert text.count(old) == 1, (old, text.count(old))
        return text.replace(old, new)
    return f


OFS, FOG = "if (k1 != s.k1) { cmd_ofs(te, k1); s.k1 = k1; }", "if (k2 != s.k2) { cmd_fog(te, k2, fogc); s.k2 = k2; }"
PLANTS = [
    ("red and green are not added", text_of("    cmd_w5(GPUREG_TEXENV2_SOURCE, &g_env_rg[ofs]);\n", "    cmd_w5(GPUREG_TEXENV2_SOURCE, &g_env_rg[0]);\n")),
    ("stage 2 is not written", text_of("    cmd_w5(GPUREG_TEXENV2_SOURCE, &g_env_rg[ofs]);\n", "")),
    ("they are added where there is none", text_of("&g_env_rg[ofs]", "&g_env_rg[1]")),
    ("unit 2 is never on", text_of("((on) ? 7u : 3u)", "((on) ? 3u : 3u)")),
    ("unit 2 is always on", text_of("((on) ? 7u : 3u)", "((on) ? 7u : 7u)")),
    ("unit 1 goes off with it", text_of("((on) ? 7u : 3u)", "((on) ? 7u : 1u)")),
    ("the units are not written", text_of("    cmd_w(GPUREG_TEXUNIT_CONFIG, 0x1, UNITS_RGB(ofs));\n", "")),
    ("the units' word written over the cache's bit", text_of("cmd_w(GPUREG_TEXUNIT_CONFIG, 0x1, UNITS_RGB(ofs))", "cmd_w(GPUREG_TEXUNIT_CONFIG, 0x2, UNITS_RGB(ofs))")),
    ("the fog stays in stage 2", text_of("g_ofs_rgb ? GPUREG_TEXENV3_SOURCE : GPUREG_TEXENV2_SOURCE", "GPUREG_TEXENV2_SOURCE")),
    ("the fog goes to stage 3 with colofs=0", text_of("g_ofs_rgb ? GPUREG_TEXENV3_SOURCE : GPUREG_TEXENV2_SOURCE", "GPUREG_TEXENV3_SOURCE")),
    ("the fog has no colour", text_of("    if (fog) e2.color = fogc;\n", "")),
    ("the units stay on after the loop", text_of("    cmd_w(GPUREG_TEXUNIT_CONFIG, 0x1, UNITS_RGB(0));\n", "")),
    ("the fog stays on after the loop", text_of("    cmd_w5(GPUREG_TEXENV3_SOURCE, &g_env_rg[0]);\n", "")),
    ("colofs=0 writes the end's words", text_of("static inline void cmd_ofs_close(void) { /* 8 words */\n    if (!g_ofs_rgb) return;\n", "static inline void cmd_ofs_close(void) { /* 8 words */\n")),
    ("colofs=0 writes the start's words", text_of("static inline void cmd_ofs_open(void) { /* 8 words */\n    if (!g_ofs_rgb) return;\n", "static inline void cmd_ofs_open(void) { /* 8 words */\n")),
    ("unit 2 at another address", text_of("osConvertVirtToPhys(g_ramp_rg.data) >> 3}", "osConvertVirtToPhys(g_ramp_b.data) >> 3}")),
    ("unit 2 without its size", text_of("{g_ramp_rg.border, g_ramp_rg.dim,", "{g_ramp_rg.border, g_ramp.dim,")),
    ("unit 2 in another format", text_of("cmd_w(GPUREG_TEXUNIT2_TYPE, 0xF, g_ramp_rg.fmt);", "cmd_w(GPUREG_TEXUNIT2_TYPE, 0xF, 1);")),
    ("the ramp of red and green changed over", text_of("OFS_TEXEL(x) << 24 | OFS_TEXEL(y) << 16", "OFS_TEXEL(y) << 24 | OFS_TEXEL(x) << 16")),
    ("the ramp of red and green has blue in it", text_of("OFS_TEXEL(y) << 16 | 0xFFu", "OFS_TEXEL(y) << 16 | x << 8 | 0xFFu")),
    ("the ramp of red and green by another step", text_of("OFS_TEXEL(y) << 16", "OFS_TEXEL(y & 62) << 16")),
    ("the ramp of blue is grey", text_of("= OFS_TEXEL(x) << 8 |", "= OFS_TEXEL(x) << 24 | OFS_TEXEL(x) << 8 |")),
    ("the ramp of blue without the fog", text_of("OFS_TEXEL(x) << 8 | (y * 255u / 63u)", "OFS_TEXEL(x) << 8 | 255u")),
    ("the ramps are four steps a texel", text_of("((x) < 51u ? (x) * 5u : 255u)", "((x) < 63u ? (x) * 4u : 255u)")),
    ("the ramps begin again above 255", text_of("((x) < 51u ? (x) * 5u : 255u)", "((x) * 5u & 255u)")),
    ("added by another rule", text_of("C3D_TexEnvFunc(&g_env_rg[1], C3D_RGB, GPU_ADD);", "C3D_TexEnvFunc(&g_env_rg[1], C3D_RGB, GPU_REPLACE);")),
    ("the alpha is added too", text_of("    C3D_TexEnvSrc(&g_env_rg[1], C3D_RGB, GPU_PREVIOUS, GPU_TEXTURE2, GPU_PRIMARY_COLOR);\n    C3D_TexEnvFunc(&g_env_rg[1], C3D_RGB, GPU_ADD);",
                                       "    C3D_TexEnvSrc(&g_env_rg[1], C3D_Both, GPU_PREVIOUS, GPU_TEXTURE2, GPU_PRIMARY_COLOR);\n    C3D_TexEnvFunc(&g_env_rg[1], C3D_Both, GPU_ADD);")),
    ("the ramps stay in the processor's cache", text_of("        c3d_flush_tex(t[k]);\n", "")),
    ("the two programs' files changed over", text_of("g_dvlb_rgb[k] = k ? DVLB_ParseFile(", "g_dvlb_rgb[k] = !k ? DVLB_ParseFile(")),
    ("unit 2 takes unit 1's coordinates", text_of("cmd_w(GPUREG_TEXUNIT_CONFIG, 0x1, UNITS_RGB(ofs))", "cmd_w(GPUREG_TEXUNIT_CONFIG, 0x3, 0x3000u | UNITS_RGB(ofs))")),
    ("a program with a uniform elsewhere is taken", text_of("                return \"a program's uniforms are not where the other one's are\";", "                ;")),
    ("the second program's own uniforms are not looked at", text_of("u < (k ? 7 : 5)", "u < 5")),
    ("the ramp of blue stays after a refusal", text_of("    if (g_ramp_b.data) C3D_TexDelete(&g_ramp_b);\n", "")),
    ("the ramp of red and green stays after a refusal", text_of("    memset(&g_ramp_rg, 0, sizeof g_ramp_rg);\n", "")),
    ("the loop in 3D: no words kept for the end", text_of(" + (g_ofs_rgb ? 8 : 0); /* cmd_ofs_close */", ";")),
    ("the loop in 3D: words kept with colofs=0", text_of(" + (g_ofs_rgb ? 8 : 0); /* cmd_ofs_close */", " + 8;")),
    ("the loop in 3D: no start", in_loop(3, "    cmd_ofs_open();\n", "")),
    ("the loop in 3D: no end", in_loop(3, "    cmd_ofs_close(); /* a part of the words the right eye copies */\n", "")),
    ("the measuring loop: its knob gives unit 1 back", in_loop(4, "if (g_ofs_rgb && knob == AB_RAMP_OFF)", "if (0)")),
    ("the measuring loop: a word more with colofs=0", in_loop(4, "if (g_ofs_rgb && knob == AB_RAMP_OFF)", "if (knob == AB_RAMP_OFF)")),
]
for loop, name in enumerate(("plain", "by index", "whole parents", None, "measuring")):
    if name:
        PLANTS += [("the %s loop: no start" % name, in_loop(loop, "    cmd_ofs_open();\n", "")),
                   ("the %s loop: no end" % name, in_loop(loop, "    cmd_ofs_close();\n", ""))]
for loop, name in enumerate(("plain", "by index", "whole parents", "3D")):
    PLANTS += [("the %s loop: the offset's words not noted" % name, in_loop(loop, OFS, OFS.replace("s.k1 = k1;", ""))),
               ("the %s loop: the fog by the offset's bit" % name, in_loop(loop, FOG, FOG.replace("cmd_fog(te, k2", "cmd_fog(te, k1")))]


def build_run(tag, text, flags):
    frag = os.path.join(OUT, "ofs_rgb_" + tag)
    os.makedirs(frag, exist_ok=True)
    for name, t in text.items():
        with open(os.path.join(frag, name), "w", encoding="utf-8", newline="\n") as f:
            f.write(t)
    exe = os.path.join(OUT, "ofs_rgb_%s.exe" % tag)
    r = subprocess.run([CLANG, "-std=gnu11", "-ffp-contract=off", "-Wno-unused-function", "-D_CRT_SECURE_NO_WARNINGS", "-I" + frag,
                        os.path.join(HERE, "ofs_rgb_check.c"), "-o", exe] + flags, capture_output=True, text=True)
    if r.returncode:
        return None, r.stderr
    r = subprocess.run([exe], capture_output=True, text=True, timeout=900)
    return r.returncode, r.stdout.replace("\r", "")


def plant(k):
    name, change = PLANTS[k]
    try:
        text = dict(TEXT)
        text["ofs_rgb_new.inc"] = change(text["ofs_rgb_new.inc"])
    except AssertionError as e:
        return "%s: its text does not stand there once: %s" % (name, e)
    rc, lines = build_run("p%02d" % k, text, ["-O1", "-w"])
    if rc is None:
        return "%s: does not build: %s" % (name, lines[:300])
    return None if rc == 1 and "failed" in lines else "not found: %s (%s)" % (name, rc)


TEXT = {}
os.makedirs(os.path.join(OUT, "ofs_rgb_frag"), exist_ok=True)
for name, pieces in PIECES.items():
    path = os.path.join(OUT, "ofs_rgb_frag", name)
    r = subprocess.run([sys.executable, "-I", os.path.join(HERE, "cut_functions.py"), C3D, path] + pieces, capture_output=True, text=True)
    if r.returncode:
        print("ofs_rgb: " + (r.stderr or r.stdout).strip())
        sys.exit(1)
    TEXT[name] = read(path)
rc, lines = build_run("frag", TEXT, ["-O2", "-Wall", "-Werror"])
if rc is None:
    print(lines[:3000])
    print("does not build")
    sys.exit(1)
last = lines.strip().split("\n")[-1]
if rc:
    print(lines.strip())
    sys.exit(1)
only = sys.argv[3:] == ["only"]  # without the faults in the C text, for a quick look
if not only:
    with ThreadPoolExecutor(2) as pool:
        bad += [b for b in pool.map(plant, range(len(PLANTS))) if b]
for b in bad:
    print("  ofs_rgb: " + b)
print("%s; 12000 corners through the two programs; %d faults in them and %d in the renderer's text planted, %s" %
      (last, n_programs, 0 if only else len(PLANTS), "%d things wrong" % len(bad) if bad else "all found"))
sys.exit(1 if bad else 0)

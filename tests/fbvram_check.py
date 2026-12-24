"""Only the chip writes video memory: the top screen's pictures (source/platform/3ds/fbvram.c, "THE RULE") and the rest.

They lie in video memory, which an installed title may read but not write (cia/sarecomp3ds.rsf; Luma3DS maps it the same
way for a .3dsx): on a console one processor write to them ends the program. Azahar lets the write pass, so no run on the
PC finds it. This check reads the apps' sources instead, as statements without comments, spaces and line breaks: how a
line is broken or spaced makes no difference to it.

  - KNOWN holds, function by function and in their order, every statement that names an address in video memory: the names
    of NAMES anywhere, the names of LOCALS in their function. A new statement fails, a changed one and a missing one too.
    Whoever adds one shows here that the chip writes there, or that the address is only read from, compared or passed on.
  - DOORS are the ways to such an address in libctru and citro3d, by a call, by a pointer to the function or by the number:
    a top buffer, a piece of video memory, a drawing target's colour or depth, a texture in video memory, a text console
    on the top screen, the screens made anew. Outside KNOWN only the harmless form of each is let through.
  - top_fb_black, the one function that writes a top buffer, is known whole: it leaves a buffer in video memory to the
    chip and returns before its memset. The four wraps are in the Makefile, and the mapping is still the read-only one.

The sources cannot show what a library does or an address worked out by numbers: tools/packaging/vramcheck.py reads the
finished program for that, and tools/azahar/novram.sh makes a title in which Azahar logs every access.

usage: python -I tests/fbvram_check.py [ROOT]           prints what is wrong; exit code 1 if anything is
       python -I tests/fbvram_check.py [ROOT] --list    the statements as they are now, in KNOWN's form
At the end it plants faults into copies of the text, one at a time, and must find each.
"""
import collections
import functools
import os
import re
import sys

PLAT = "source/platform/3ds/"
C3D = PLAT + "pvr_c3d.c"
FBV = PLAT + "fbvram.c"
HWH = PLAT + "hw.h"
EARLY = PLAT + "early_pic.h"

# the names that hold an address in video memory, in every file
NAMES = ("g_fbv", "g_fb_pic", "g_gpu_kick_buf", "g_shown_fb", "g_shown_fb_r")
# (file, function): the names in it that hold one; None: every statement of the function is known
LOCALS = {
    (FBV, "fbv_black"): ("a",),
    (FBV, "__wrap_linearFree"): ("mem",),
    (FBV, "__wrap_GSPGPU_FlushDataCache"): ("adr",),
    (FBV, "__wrap_gspPresentBuffer"): ("fb_a", "fb_b"),
    (C3D, "top_fb_black"): None,
    (C3D, "shot_capture"): ("fb",),
    (C3D, "shot_write"): ("fb", "s"),
    (C3D, "top_back_pic"): ("fb",),
    (C3D, "gpu_kick_queue"): ("cmd",),
}
# (what it gives, the word, the form that is harmless everywhere)
DOORS = (
    ("a top buffer's address", r"\bgfxGetFramebuffer\b", r"\bgfxGetFramebuffer\(GFX_BOTTOM,"),
    ("libctru's own list of the buffers", r"\bgfx(?:Top|Bottom)\w*Framebuffers?\b|\bGSPGPU_ImportDisplayCaptureInfo\b", None),
    ("a piece of video memory", r"\bvram(?:Mem)?(?:Alloc|Align|Realloc)\w*", None),
    ("a drawing target's memory", r"\b(?:colorBuf|depthBuf|frameBuf|C3D_(?:Get|Set)?FrameBuf\w*)\b",
     r"\bC3D_Sync(?:DisplayTransfer|TextureCopy)\(\(u32\*\)\w+->frameBuf\.(?:color|depth)Buf,"),  # the chip copies out of it
    ("a texture that may lie in video memory", r"\bC3D_TexInit(?:VRAM|WithParams)\b",
     r"\bC3D_TexInitWithParams\((?:[^()]|\([^()]*\))*,false\}\)"),
    ("a text console that is not on the bottom screen", r"\bconsoleInit\b", r"\bconsoleInit\(GFX_BOTTOM,"),
    ("the screens made without fbvram_gfx_init", r"\bgfxInit(?:Default)?\b", None),
    ("video memory by its name", r"\bOS_VRAM_[VP]ADDR\b", None),
    ("video memory by its number", r"\b0x1[fF][0-5][0-9a-fA-F]{5}[uU]?[lL]*\b",
     r"&0x1[fF][0-9a-fA-F]{6}[uU]?\b|-0x1F000000u<0x600000u"),  # a mask of a Dreamcast address; "does it lie there?"
)
# "is there one?" for a line of the log, and the guard macros of c3d_job_part.h (the job must not name these at all)
HARMLESS = re.compile(r'\b(?:%s)\?"":""' % "|".join(NAMES) +
                      r"|^#undef \w+$|^#define (\w+) C3D_JOB_PART_MUST_NOT_USE_\1$")
# (file, function): every statement in it that names video memory, in order
KNOWN = {
    (FBV, ""): (
        "static void*g_fbv[2]",
    ),
    (FBV, "fbv_black"): (
        "u32*a=(u32*)g_fbv[i]",
        "GX_MemoryFill(a,0,a+FB_TOP_BYTES/4u,GX_FILL_TRIGGER|GX_FILL_32BIT_DEPTH,NULL,0,NULL,0)",
    ),
    (FBV, "__wrap_linearAlloc"): (
        "g_fbv[0]=vramAllocAt(FB_TOP_BYTES,VRAM_ALLOC_A)",
        "g_fbv[1]=vramAllocAt(FB_TOP_BYTES,VRAM_ALLOC_B)",
        "if(!g_fbv[0]||!g_fbv[1])",
        "if(g_fbv[0])vramFree(g_fbv[0])",
        "if(g_fbv[1])vramFree(g_fbv[1])",
        "g_fbv[0]=g_fbv[1]=NULL",
        "return g_fbv[g_fbv_given++]",
    ),
    (FBV, "__wrap_linearFree"): (
        "void __wrap_linearFree(void*mem)",
        "if(!fbvram_is(mem))",
        "__real_linearFree(mem)",
        "vramFree(mem)",
        "for(int i=0;i<2;i++)if(g_fbv[i]==mem)g_fbv[i]=NULL",
    ),
    (FBV, "__wrap_GSPGPU_FlushDataCache"): (
        "Result __wrap_GSPGPU_FlushDataCache(const void*adr,u32 size)",
        "if(fbvram_is(adr))return 0",
        "return __real_GSPGPU_FlushDataCache(adr,size)",
    ),
    (FBV, "__wrap_gspPresentBuffer"): (
        "bool __wrap_gspPresentBuffer(unsigned screen,unsigned swap,const void*fb_a,const void*fb_b,u32 stride,u32 mode)",
        "if(fbvram_is(fb_a))mode|=3u<<8",
        "return __real_gspPresentBuffer(screen,swap,fb_a,fb_b,stride,mode)",
    ),
    (FBV, "fbvram_gfx_init"): (
        "g_fbv[0]=g_fbv[1]=NULL",
        "gfxInitDefault()",
    ),
    (FBV, "fbvram_moved"): (
        "return(g_fbv[0]!=NULL)!=(fbv_plan()==NULL)",
    ),
    (FBV, "fbvram_log"): (
        "if(g_fbv[0]&&g_fbv[1])",
        'hwlog_printf("""",(unsigned long)g_fbv[0],(unsigned long)g_fbv[1],fill,(unsigned long)(vramSpaceFree()>>10),g_cfg.fbvram)',
    ),
    (HWH, "fbvram_is"): (
        "return(u32)p-OS_VRAM_VADDR<OS_VRAM_SIZE",
    ),
    (C3D, ""): (
        "static u32*g_gpu_kick_buf",
        "static const u8*g_shown_fb",
        "static const u8*g_shown_fb_r",
        "g_fb_pic[2]",
    ),
    (C3D, "top_fb_black"): (
        "static void top_fb_black(int in_frame)",
        "{",
        "const u32 bytes=240u*800u*gspGetBytesPerPixel(gfxGetScreenFormat(GFX_TOP))",
        "u8*fb=gfxGetFramebuffer(GFX_TOP,GFX_LEFT,NULL,NULL)",
        "if(fbvram_is(fb))",
        "{",
        "if(in_frame)C3D_SyncMemoryFill((u32*)fb,0,(u32*)(fb+bytes),GX_FILL_TRIGGER|GX_FILL_32BIT_DEPTH,NULL,0,NULL,0)",
        "return",
        "}",
        "memset(fb,0,bytes)",
        "GSPGPU_FlushDataCache(fb,bytes)",
        "}",
    ),
    (C3D, "pvr_c3d_init"): (
        "g_gpu_kick_buf=(u32*)vramAlloc(128)",
    ),
    (C3D, "pvr_c3d_exit"): (
        "if(g_gpu_kick_buf)vramFree(g_gpu_kick_buf)",
        "g_gpu_kick_buf=NULL",
    ),
    (C3D, "shot_capture"): (
        "const u8*fb=g_shown_fb",
        "if(!fb||!bmp||gfxGetScreenFormat(GFX_TOP)!=GSP_BGR8_OES)return",
        "shot_write(fb,bmp,g_shot_dots)",
        "if(g_shown_fb_r&&shot_bmp_r())",
        "shot_write(g_shown_fb_r,shot_bmp_r(),1)",
    ),
    (C3D, "shot_write"): (
        "static void shot_write(const u8*fb,u8*bmp,int dots)",
        "GSPGPU_InvalidateDataCache(fb,240u*400u*3u*(u32)dots)",
        "const volatile u32*s=(const volatile u32*)(const void*)(fb+(x+x0)*SHOT_H*3)",
        "for(u32 i=0;i<SHOT_H*3/4;i++)col[i]=s[i]",
    ),
    (C3D, "top_back_pic"): (
        "const u8*fb=(const u8*)gfxGetFramebuffer(GFX_TOP,GFX_LEFT,NULL,NULL)",
        "const int i=!g_fb_pic[0].fb||g_fb_pic[0].fb==fb?0:1",
        "if(g_fb_pic[i].fb!=fb)",
        "g_fb_pic[i].fb=fb",
        "g_fb_pic[i].mode=g_top800?TOP_MODE_WIDE:TOP_MODE_PLAIN",
        "return&g_fb_pic[i].mode",
    ),
    (C3D, "gpu_kick_queue"): (
        "if(!g_c3dq||!g_gpu_kick_buf)",
        "u32 cmd[8]=",
        "0x02,(u32)g_gpu_kick_buf,0,(u32)(g_gpu_kick_buf+32),0,0,0,1u",
        "Result rc=gspSubmitGxCommand(cmd)",
    ),
    (C3D, "pvr_c3d_stereo_off"): (
        "g_shown_fb_r=NULL",
    ),
    (C3D, "present_bottom_only"): (
        "g_shown_fb=gfxGetFramebuffer(GFX_TOP,GFX_LEFT,NULL,NULL)",
        "g_shown_fb_r=NULL",
    ),
    (C3D, "top_shown"): (
        "g_shown_fb=gfxGetFramebuffer(GFX_TOP,GFX_LEFT,NULL,NULL)",
        "g_shown_fb_r=p->pair?gfxGetFramebuffer(GFX_TOP,GFX_RIGHT,NULL,NULL):NULL",
    ),
    (EARLY, "early_copy_one"): (  # the chip copies the target into the screen's buffer, as C3D_FrameEnd has it do
        "C3D_FrameBufTransfer(&t->frameBuf,t->screen,t->side,t->transferFlags)",
    ),
}

WRAPS = ("linearAlloc", "linearFree", "GSPGPU_FlushDataCache", "gspPresentBuffer")
KEYWORDS = {"if", "for", "while", "switch", "return", "sizeof", "do", "else"}
KINDS = (".c", ".h", ".inc", ".def", ".cpp", ".hpp", ".s", ".S")
WATCHED = re.compile("|".join([r"\b(?:%s)\b" % "|".join(NAMES)] + [w for _, w, _ in DOORS]))

LITERAL = re.compile(r"/\*.*?(?:\*/|\Z)|//[^\n]*|\"(?:\\.|[^\"\\\n])*\"|'(?:\\.|[^'\\\n])*'", re.S)


def strip(text):
    """Comments and the insides of strings gone, every line kept."""
    def blank(m):
        t = m.group()
        return t[0] * 2 if t[0] in "\"'" else " " + "\n" * t.count("\n")
    return LITERAL.sub(blank, text)


def plain(text):
    """One spelling for one statement: no space but between two words."""
    return re.sub(r" ?([^\w ]) ?", r"\1", re.sub(r"\s+", " ", text).strip())


def header(st):
    """The function a statement before a brace begins, '' if it begins something else."""
    if st.endswith(")"):
        for m in re.finditer(r"([A-Za-z_]\w*)\(", st):
            if m.group(1) not in KEYWORDS and not m.group(1).startswith("__attribute"):
                return m.group(1)
    return ""


def statements(code):
    """(line, function, statement) of stripped code: split at ; { } outside brackets, the braces and each preprocessor
    line as statements of their own. A brace in column 0 ends the function, whatever the branches of an #if left open."""
    out, buf, first, par, depth, fn, macro, at = [], [], 0, 0, 0, "", None, 0
    for no, ln in enumerate(code.split("\n"), 1):
        if macro is not None or ln.lstrip().startswith("#"):
            if macro is None:
                macro, at = "", no
            macro += " " + ln.rstrip().rstrip("\\")
            if not ln.rstrip().endswith("\\"):
                out.append((at, fn, plain(macro)))
                macro = None
            continue
        if ln.startswith("}"):
            par, depth = 0, 1
        for tok in re.findall(r"[(){};]|[^(){};]+", ln):
            if par == 0 and tok in ("{", "}", ";"):
                st, buf = plain("".join(buf)), []
                if tok == "{" and depth == 0:
                    fn = header(st)
                if st:
                    out.append((first, fn, st))
                if tok != ";":
                    out.append((no, fn, tok))
                    depth = depth + 1 if tok == "{" else max(0, depth - 1)
                    if depth == 0:
                        fn = ""
                continue
            par = par + 1 if tok == "(" else max(0, par - 1) if tok == ")" else par
            if not buf:
                if tok.isspace():
                    continue
                first = no
            buf.append(tok)
        if buf:
            buf.append(" ")
    if buf:  # no ; to the end of the file (assembly)
        out.append((first, fn, plain("".join(buf))))
    return out


@functools.lru_cache(maxsize=None)
def uses(path, text):
    """((function, line, statement, what it gives), ...) of one file: every statement that names video memory."""
    if not WATCHED.search(text):
        return ()
    found = []
    for no, fn, st in statements(strip(text)):
        local = LOCALS.get((path, fn), ())
        if local is None:
            found.append((fn, no, st, "a top buffer's address"))
            continue
        if st in ("{", "}"):
            continue
        rest = HARMLESS.sub("", st)
        what = [w for w, word, harmless in DOORS if re.search(word, re.sub(harmless, "", rest) if harmless else rest)]
        if not what and re.search(r"\b(?:%s)\b" % "|".join(NAMES + local), rest):
            what = ["an address in video memory"]
        if what:
            found.append((fn, no, st, what[0]))
    return tuple(found)


def check(files, makefile, rsf):
    """files: {path: text}. The list of what is wrong, and the statements found: {(file, function): [statement]}."""
    bad, have = [], collections.OrderedDict()
    for path, text in sorted(files.items()):
        for fn, no, st, what in uses(path, text):
            have.setdefault((path, fn), []).append((no, st, what))
    for key in sorted(set(KNOWN) | set(have)):
        want, got = list(KNOWN.get(key, ())), have.get(key, [])
        if want == [st for _, st, _ in got]:
            continue
        left, new = collections.Counter(want), 0
        for no, st, what in got:
            if left[st]:
                left[st] -= 1
            else:
                new += 1
                bad.append("%s:%d (%s): %s in a statement that KNOWN does not have: %s" % (key[0], no, key[1] or "no function",
                                                                                          what, st))
        for st in left.elements():
            new += 1
            bad.append("%s (%s): a known statement is gone: %s" % (key[0], key[1] or "no function", st))
        if not new:
            bad.append("%s (%s): the known statements stand in another order" % (key[0], key[1] or "no function"))
    for w in WRAPS:
        if not re.search(r"^LDFLAGS.*--wrap=%s\b" % w, makefile, re.M):
            bad.append("Makefile: --wrap=%s is missing" % w)
    maps = re.findall(r"1f000000-1f5fffff\s*(:\s*\w+)?", rsf, re.I)
    if len(maps) != 1 or maps[0].replace(" ", "") != ":r":
        bad.append("cia/sarecomp3ds.rsf: video memory is not mapped read-only once; then this rule needs another look")
    return bad, {k: [st for _, st, _ in v] for k, v in have.items()}


def planted(files, makefile, rsf):
    """(what, files, makefile, rsf) with one fault each."""
    def sub(path, old, new):
        if old not in files[path]:
            raise SystemExit("fbvram_check: the text for a planted fault is gone from %s: %s" % (path, old))
        return dict(files, **{path: files[path].replace(old, new, 1)})

    def after(path, old, new):
        return sub(path, old, old + "    " + new + "\n")

    def present(new):  # in the present of a picture, outside every #if
        return after(C3D, "    g_shown_fb_path = p->use_fb;\n", new)

    def start(new):  # in main, before the screens are made
        return sub(PLAT + "main.c", "    fbvram_gfx_init();", new)
    asks, two = "    if (fbvram_is(fb)) {\n", "    if (g_fbv[0] && g_fbv[1]) {\n"
    fill, back = "        u32 *a = (u32 *)g_fbv[i];\n", "    return &g_fb_pic[i].mode;\n"
    for what, faulty in (
        # a top buffer asked for at a new place, however it is written
        ("a memset of the back buffer in the present",
         present("memset(gfxGetFramebuffer(GFX_TOP, GFX_LEFT, NULL, NULL), 0, 576000);")),
        ("the same broken over two lines",
         present("memset(gfxGetFramebuffer(\n               GFX_TOP, GFX_LEFT, NULL, NULL), 0, 576000);")),
        ("the same by a pointer to the function",
         present("u8 *(*get)(gfxScreen_t, gfx3dSide_t, u16 *, u16 *) = gfxGetFramebuffer; get(0, 0, 0, 0)[0] = 0;")),
        ("the same by a macro",
         sub(PLAT + "main.c", "static PrintConsole g_console;",
             "#define TOP_NOW() \\\n    gfxGetFramebuffer(GFX_TOP, GFX_LEFT, NULL, NULL)\nstatic PrintConsole g_console;")),
        ("the screen in a variable",
         present("for (int k = 0; k < 2; k++) gfxGetFramebuffer((gfxScreen_t)k, GFX_LEFT, NULL, NULL)[0] = 0;")),
        ("libctru's own list of the buffers",
         present("extern u8 *gfxTopLeftFramebuffers[2]; gfxTopLeftFramebuffers[0][0] = 0;")),
        ("a call from a file in assembly", dict(files, **{PLAT + "planted.s": "    bl gfxGetFramebuffer\n"})),
        # top_fb_black
        ("top_fb_black without its question", sub(C3D, asks, "    if (0) {\n")),
        ("a write before the question", sub(C3D, asks, "    memset(fb, 0, 4);\n" + asks)),
        ("a loop in the branch that is the chip's",
         after(C3D, asks, "    for (u32 i = 0; i < 4; i++) ((volatile u8 *)fb)[i] = 0;")),
        # through an address that is kept or handed on
        ("the shown picture through a writable pointer",
         sub(C3D, "static const u8 *g_shown_fb;", "static u8 *g_shown_fb;")),
        ("the shown picture handed to another function", present("darker(g_shown_fb);")),
        ("a cast of the const in shot_write", after(C3D, "    memset(bmp, 0, 54);\n", "memset((void *)fb, 0, 4);")),
        ("a cast of its reading pointer", sub(C3D, "col[i] = s[i];", "((u32 *)s)[i] = col[i] = s[i];")),
        ("a cast of the const in top_back_pic", sub(C3D, back, "    memset((u8 *)fb, 0, 4);\n" + back)),
        ("a write through g_fb_pic", after(C3D, "    *last = mode;\n", "((u8 *)g_fb_pic[0].fb)[0] = 0;")),
        # the pictures' own file
        ("the two made black with memset",
         sub(FBV, "        fbv_black();\n", "        memset(g_fbv[0], 0, FB_TOP_BYTES);\n")),
        ("a word written before the chip's fill", after(FBV, fill, "    a[0] = 0;")),
        ("a write in the line of the log", after(FBV, two, "    *(volatile u32 *)((u8 *)g_fbv[0] + 0x1000) = 1;")),
        ("a write in the wrap of the flush", after(FBV, "    if (fbvram_is(adr)) return 0;\n", "((u8 *)adr)[0] = 0;")),
        ("a picture drawn early copied by the processor",
         sub(EARLY, "    C3D_FrameBufTransfer(&t->frameBuf, t->screen, t->side, t->transferFlags);",
             "    memcpy(gfxGetFramebuffer(t->screen, t->side, NULL, NULL), t->frameBuf.colorBuf, 288000);")),
        # the rest of video memory
        ("the recovery's buffer cleared by the processor",
         after(C3D, "    gxCmdQueueStop(g_c3dq);\n", "memset(g_gpu_kick_buf, 0, 128);")),
        ("a new piece of video memory", start("    void *p = vramAlloc(64);\n    fbvram_gfx_init();")),
        ("the same by a pointer to the function", start("    void *(*take)(size_t) = vramAlloc;\n    fbvram_gfx_init();")),
        ("a drawing target cleared by the processor", present("memset(g_target->frameBuf.colorBuf, 0, 768000);")),
        ("a target's memory through the open frame's", present("memset(C3D_GetFrameBuf()->colorBuf, 0, 16);")),
        ("a texture in video memory",
         sub(C3D, "g_ramp_ok = C3D_TexInit(&g_ramp,", "g_ramp_ok = C3D_TexInitVRAM(&g_ramp,")),
        ("the same by its parameters", sub(C3D, "GPU_TEX_2D, false});", "GPU_TEX_2D, true});")),
        ("video memory by its number", present("*(volatile u32 *)0x1F0000F0 = 0;")),
        # the screens and the text console
        ("a text console on the top screen",
         sub(PLAT + "main.c", "consoleInit(GFX_BOTTOM,", "consoleInit(GFX_TOP,")),
        ("gfxInitDefault called by main", start("    gfxInitDefault();")),
    ):
        yield what, faulty, makefile, rsf
    yield "a wrap gone from the Makefile", files, makefile.replace("--wrap=linearFree", "", 1), rsf
    yield "video memory mapped writable", files, makefile, re.sub(r"(1f000000-1f5fffff\s*):\s*r", r"\1", rsf, flags=re.I)


def respelled(files):
    """The same program with a known call spaced and broken otherwise: no fault."""
    old = "gfxGetFramebuffer(GFX_TOP, GFX_LEFT, NULL, NULL);"
    new = "gfxGetFramebuffer (  /* the back one */\n    GFX_TOP,\n  GFX_LEFT,NULL, NULL ) ;"
    if old not in files[C3D]:
        raise SystemExit("fbvram_check: no line left to write in another way")
    return dict(files, **{C3D: files[C3D].replace(old, new)})


def read(root):
    files = {}
    for top in ("source/platform/3ds", "source/core"):
        for d, _, names in os.walk(os.path.join(root, top)):
            for n in names:
                if n.endswith(KINDS):
                    p = os.path.join(d, n)
                    with open(p, encoding="utf-8", errors="replace") as f:
                        files[os.path.relpath(p, root).replace("\\", "/")] = f.read()
    with open(os.path.join(root, "Makefile"), encoding="utf-8") as f:
        makefile = f.read()
    with open(os.path.join(root, "cia/sarecomp3ds.rsf"), encoding="utf-8") as f:
        rsf = f.read()
    return files, makefile, rsf


def main():
    args = [a for a in sys.argv[1:] if a != "--list"]
    files, makefile, rsf = read(args[0] if args else ".")
    bad, have = check(files, makefile, rsf)
    if "--list" in sys.argv:
        for (path, fn), sts in have.items():
            print("    (%s, \"%s\"): (" % ({C3D: "C3D", FBV: "FBV", HWH: "HWH"}.get(path, '"%s"' % path), fn))
            for st in sts:
                print("        %s," % (("'%s'" if '"' in st else '"%s"') % st))
            print("    ),")
        return 0
    for b in bad:
        print("  " + b)
    if bad:
        print("%d places break the rule that only the chip writes video memory, or are new to this check (KNOWN)" % len(bad))
        return 1
    faults = [(what, bool(check(f, m, r)[0])) for what, f, m, r in planted(files, makefile, rsf)]
    missed = [what for what, found in faults if not found]
    if missed:
        print("planted faults not found: " + "; ".join(missed))
        return 1
    if check(respelled(files), makefile, rsf)[0]:
        print("a known statement written with other spaces and line breaks counts as new")
        return 1
    print("%d files: %d statements in %d functions name video memory, all known, none writes it with the processor; all %d "
          "planted faults found" % (len(files), sum(len(v) for v in have.values()), len([k for k in have if k[1]]), len(faults)))
    return 0


if __name__ == "__main__":
    sys.exit(main())

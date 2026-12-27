#---------------------------------------------------------------------------------
# sarecomp3ds - devkitARM / libctru build of the two 3DS apps (both run the fast engine, docs/design/fast-apps.md)
#   ./build.sh          -> sarecomp3ds.3dsx (+ .elf, .smdh), the app (build/3ds-fast)
#   ./build.sh --hwtest -> sarecomp3ds-hwtest.3dsx (+ .elf, .smdh), the hardware test (build/3ds-fast-hwtest)
# Build with ./build.sh, not with make: it passes -DSA_FAST_BUILD, the fast set's switches and (--hwtest) -DSA_HWTEST
# in EXTRA_CFLAGS, maps the project to a drive letter and deletes a build directory's objects when EXTRA_CFLAGS
# changes. The PC test runner is built by tools/run_host.sh, not by this Makefile.
#---------------------------------------------------------------------------------
.SUFFIXES:

ifeq ($(strip $(DEVKITARM)),)
$(error "Please set DEVKITARM in your environment. export DEVKITARM=<path to>devkitARM")
endif

TOPDIR ?= $(CURDIR)
include $(DEVKITARM)/3ds_rules

# The two apps. make does not track EXTRA_CFLAGS: build.sh keeps each build
# directory's flags (BUILD/cflags.txt) and deletes its objects when they
# change, so a directory never links objects of other flags (the
# boot refuses a mix as well).
ifeq ($(findstring SA_FAST_BUILD,$(EXTRA_CFLAGS)),)
$(error EXTRA_CFLAGS lacks -DSA_FAST_BUILD: build through ./build.sh (./build.sh for the app, ./build.sh --hwtest for the hardware test))
endif
# Each app has its own build directory, so the two do not rebuild each other's generated files, and its own
# icon (cia/icon.png, cia/icon-hwtest.png: tools/packaging/mkicon.py) and titles, so the HOME Menu tells the
# entries apart.
ifneq ($(findstring SA_HWTEST,$(EXTRA_CFLAGS)),)
TARGET		:=	sarecomp3ds-hwtest
BUILD		:=	build/3ds-fast-hwtest
APP_TITLE	:=	SA 3DS hardware test
APP_DESCRIPTION	:=	Sonic Adventure 3DS: hardware test and replays
ICON		:=	cia/icon-hwtest.png
else
TARGET		:=	sarecomp3ds
BUILD		:=	build/3ds-fast
APP_TITLE	:=	Sonic Adventure
APP_DESCRIPTION	:=	Sonic Adventure
# assets/icon.png (git-ignored, your own 48x48 app picture) replaces the app's committed icon
ICON		:=	$(or $(wildcard assets/icon.png),cia/icon.png)
endif
# The generated tables: the fast set source/recomp_fast when build.sh found it and passed -DSA_FAST_UNTIMED, else
# the exact set source/recomp (F1; without either: RECOMP_EMPTY below). arm7_static.inc stays in source/recomp:
# arm7.c includes it by path.
RECOMP_DIR	:=	source/recomp
ifneq ($(findstring SA_FAST_UNTIMED,$(EXTRA_CFLAGS)),)
RECOMP_DIR	:=	source/recomp_fast
endif
# The hand-written core by subsystem (source/core/README.md): the CPU and the recompiled-code runtime in source/core,
# the rest in its subfolders. Objects are named by basename (unique across source/); the core's are linked in
# basename order across its folders (CFILES below), the order of the one folder it was before.
CORE_DIRS	:=	source/core $(addprefix source/core/,fast game hw natives sound video)
SOURCES		:=	$(CORE_DIRS) $(RECOMP_DIR) source/platform/3ds
DATA		:=
INCLUDES	:=	source
GRAPHICS	:=
GFXBUILD	:=	$(BUILD)

APP_AUTHOR	:=	sarecomp3ds

# a comma, for $(subst) of the comma-separated object lists below (HAND_SPLIT, HAND_O2)
comma	:=	,

#---------------------------------------------------------------------------------
ARCH	:=	-march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft -marm

# -ffp-contract=off: no fused a*b+c, so the 3DS keeps rounding like the host runner. The
# ARM11's VFPv2 has no fused multiply-add and its vmla rounds twice: with this flag every core, platform
# and sampled recomp object compiled to the same code (checked when it was added).
CFLAGS	:=	-g -Wall -O3 -mword-relocations \
			-ffunction-sections -fomit-frame-pointer -std=gnu11 -ffp-contract=off \
			$(ARCH)

CFLAGS	+=	$(INCLUDE) -D__3DS__ $(EXTRA_CFLAGS)
# No generated recompiler blocks (see tools/recomp/sh4recomp.py): interpreter only.
ifeq ($(wildcard $(TOPDIR)/$(RECOMP_DIR)/recomp_table.c),)
ifeq ($(notdir $(BUILD)),$(notdir $(CURDIR)))
$(warning $(RECOMP_DIR)/recomp_table.c is missing: interpreter-only build (RECOMP_EMPTY), no recompiled blocks)
endif
CFLAGS	+=	-DRECOMP_EMPTY
endif
# The table of the drawing work that a step nobody sees leaves out (natives/hidden_table.c takes it in when it is there).
ifeq ($(wildcard $(TOPDIR)/source/recomp/hidden_table.inc),)
ifeq ($(notdir $(BUILD)),$(notdir $(CURDIR)))
$(warning source/recomp/hidden_table.inc is missing: the app leaves no drawing work out (hidden_draw stays off); tools/make_set.sh makes it)
endif
endif

CXXFLAGS	:= $(CFLAGS) -fno-rtti -fno-exceptions -std=gnu++11

ASFLAGS	:=	-g $(ARCH)
LDFLAGS	=	-specs=3dsx.specs -g $(ARCH) -Wl,-Map,$(notdir $*.map)
# The link fails when text + rodata + data + bss would end past 0x04000000,
# the end of the 3DS code region (source/platform/3ds/image_limit.ld).
LDFLAGS	+=	$(TOPDIR)/source/platform/3ds/image_limit.ld
# Section ordering of .text (ld --section-ordering-file; docs/design/link-order.md "The link-order tool"):
# - build/linkorder_fast.ld when it exists (tools/layout/linkorder_regen.sh: block profiles of fast mode on the fast
#   set, from the game: game-derived, it stays in build/ and is never committed): crt0 and .init first, the
#   non-generated code in file order, the executed generated functions by how often each level runs them, the cold
#   parts of their hot/cold split (.coldtext.F) in the same order, then the other generated code and the other
#   cold parts;
# - otherwise source/platform/3ds/textorder.ld: file order, all cold parts after all hot code.
# One of them is always used: ld would make every .coldtext.F an output section of its own. LINKORDER=
# (empty) on the make line ignores the list. The ELF relinks when the file in use changes, or
# the choice between the two (textorder.stamp).
LINKORDER	?=	$(wildcard $(TOPDIR)/build/linkorder_fast.ld)
TEXTORDER	:=	$(if $(strip $(LINKORDER)),$(LINKORDER),$(TOPDIR)/source/platform/3ds/textorder.ld)
# The hand-written code's flags and layout (HANDOPT=1, the default; HANDOPT=0 on the make line builds as before;
# B01 and B02 are the names docs/design/own-code-layout.md gives them):
# - B01: the files named in HAND_O2 below compile at -O2 (the C is the same; -O3's inlining and unrolling made them
#   10-50% larger, and the console stalls 33% of its cycles on instruction fetch);
# - B02: the hand-written functions the emulation thread runs most go first in .text: the block between the
#   HANDHOT-BEGIN and HANDHOT-END comment lines of source/platform/3ds/textorder.ld (tools/layout/handorder.py, from a host
#   profile of the fast engine) is also inserted into build/linkorder_fast.ld after its `*(.text)` line
#   (textorder_eff.ld in the build directory), so a build with a game-derived list gets it too. The hot/cold
#   split of tools/layout/coldsplit.py for hand-written files is available (HAND_SPLIT below) but off.
# The Makefile does not track HANDOPT or HAND_SPLIT either: delete the hand-written objects when switching (build.sh
# only knows EXTRA_CFLAGS). docs/design/own-code-layout.md.
HANDOPT	?=	1
# The order of the code inside the functions, by counts (from build.sh; "The order of the code" below): 1 with the
# folder build/blockorder.
BLOCKORDER	?=	0
ORDERDIR	:=	$(TOPDIR)/build/blockorder
ORDERFILE	=	$(if $(and $(filter 1,$(HANDOPT)),$(strip $(LINKORDER))),$(CURDIR)/textorder_eff.ld,$(TEXTORDER))
LDFLAGS	+=	-Wl,--section-ordering-file=$(ORDERFILE)
# Every threadCreate call, libctru's own included, goes through audio.c's __wrap_threadCreate, which places
# libctru's sound (ndsp) thread on the core the key ndsp_core asks for (core 2 on a New 3DS by default,
# docs/CONFIG.md "Threads and cores"); every other call passes unchanged.
LDFLAGS	+=	-Wl,--wrap=threadCreate
# libctru's screen buffers: the top screen's two in video memory (source/platform/3ds/fbvram.c, the key fbvram). Every
# other call of these four passes unchanged.
LDFLAGS	+=	-Wl,--wrap=linearAlloc,--wrap=linearFree,--wrap=GSPGPU_FlushDataCache,--wrap=gspPresentBuffer

# The play app links the update check's libraries (source/platform/3ds/update.c: devkitPro's
# 3ds-curl, 3ds-mbedtls, 3ds-zlib; THIRD_PARTY_NOTICES.md). The hardware test does not: its update.c is empty
# (SETTINGS_ON), and tools/packaging/build_cia.sh refuses a hardware-test ELF with a network symbol in it.
ifneq ($(findstring SA_HWTEST,$(EXTRA_CFLAGS)),)
LIBS	:= -lcitro3d -lctru -lm

LIBDIRS	:= $(CTRULIB)
else
LIBS	:= -lcitro3d -lcurl -lmbedtls -lmbedx509 -lmbedcrypto -lz -lctru -lm

LIBDIRS	:= $(PORTLIBS) $(CTRULIB)
endif

#---------------------------------------------------------------------------------
ifneq ($(BUILD),$(notdir $(CURDIR)))
ifneq ($(notdir $(BUILD)),$(notdir $(CURDIR)))
#---------------------------------------------------------------------------------

export OUTPUT	:=	$(CURDIR)/$(TARGET)
export TOPDIR	:=	$(CURDIR)

export VPATH	:=	$(foreach dir,$(SOURCES),$(CURDIR)/$(dir)) \
			$(foreach dir,$(GRAPHICS),$(CURDIR)/$(dir)) \
			$(foreach dir,$(DATA),$(CURDIR)/$(dir))

export DEPSDIR	:=	$(CURDIR)/$(BUILD)

CFILES		:=	$(sort $(foreach dir,$(CORE_DIRS),$(notdir $(wildcard $(dir)/*.c)))) \
			$(foreach dir,$(filter-out $(CORE_DIRS),$(SOURCES)),$(notdir $(wildcard $(dir)/*.c)))
CPPFILES	:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.cpp)))
SFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.s)))
PICAFILES	:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.v.pica)))
# the 3D code (s3d_guard.c, pvr_gpu3d.v.pica) is in every app: one program, armed at the start only when the console
# and the settings allow 3D (source/platform/3ds/s3d_plan.h)

export LD	:=	$(CC)

export OFILES_SOURCES	:=	$(CPPFILES:.cpp=.o) $(CFILES:.c=.o) $(SFILES:.s=.o)
export OFILES_BIN	:=	$(PICAFILES:.v.pica=.shbin.o)
export OFILES	:=	$(OFILES_BIN) $(OFILES_SOURCES)
export HFILES	:=	$(PICAFILES:.v.pica=_shbin.h)

export INCLUDE	:=	$(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) \
			$(foreach dir,$(LIBDIRS),-I$(dir)/include) \
			-I$(CURDIR)/$(BUILD)

export LIBPATHS	:=	$(foreach dir,$(LIBDIRS),-L$(dir)/lib)

ifeq ($(strip $(ICON)),)
	icons := $(wildcard *.png)
	ifneq (,$(findstring $(TARGET).png,$(icons)))
		export APP_ICON := $(TOPDIR)/$(TARGET).png
	else
		ifneq (,$(findstring icon.png,$(icons)))
			export APP_ICON := $(TOPDIR)/icon.png
		endif
	endif
else
	export APP_ICON := $(TOPDIR)/$(ICON)
endif

ifeq ($(strip $(NO_SMDH)),)
	export _3DSXFLAGS += --smdh=$(CURDIR)/$(TARGET).smdh
endif

.PHONY: all clean

all: $(BUILD)
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

$(BUILD):
	@mkdir -p $@

clean:
	@echo clean ...
	@rm -fr $(BUILD) $(TARGET).3dsx $(TARGET).smdh $(TARGET).elf

#---------------------------------------------------------------------------------
else

DEPENDS	:=	$(OFILES:.o=.d)

# the explicit targets below (HAND_SPLIT, textorder_eff.ld) come before the .3dsx rule: the default goal stays the .3dsx
.DEFAULT_GOAL	:=	$(OUTPUT).3dsx

# The generated files that a source takes in only when they are there (__has_include): one that comes after a build
# without it is in no .d file yet, so make has to be told.
arm7.o arm7.cs1.s: $(wildcard $(TOPDIR)/source/recomp/arm7_static.inc)
hidden_table.o hidden_table.cs1.s: $(wildcard $(TOPDIR)/source/recomp/hidden_table.inc)

# The function tier's files (recomp_fblocks_NN.c, tools/recomp/sh4gen_func.py) are compiled with
# -frounding-math: no rounding-dependent FPU operation is evaluated at compile time, in
# round-to-nearest, where the guest may round to zero (docs/design/function-tier.md "Function tier"; GCC sees
# constants across a function's members). tools/run_host.sh does the same for the host runner.
recomp_fblocks_%.o: CFLAGS += -frounding-math
# The whole functions (recomp_whole_NN.c, tools/recomp/sh4gen_whole.py; core/whole.h) too. They are ordinary C functions that
# call and return: they keep r4-r10 (no GEN_CALL_USED below).
recomp_whole_%.o: CFLAGS += -frounding-math

# Register saves of the generated code (docs/design/register-saves.md "Register saves of the generated code"): the v2
# and function-tier blocks save no r4-r10 (r11 is the frame pointer, which GCC refuses here): the
# dispatcher enters them through recomp_enter (core/sh4.c), which saves those once per dispatch, and their
# memory slow paths go through trampolines that keep them (core/hw/mem.h, SA_GEN_CALL_USED). -ffixed-lr: GCC
# allocates lr before r4 and then has to save it; fixed, a block without real calls needs no prologue at
# all (lr is still saved around real calls: sqrtf, libgcc). The threaded tier and its library keep the
# normal ABI: a threaded block pushes only lr and a pad (8-byte alignment), which these flags would not
# remove. The host runner (clang, tools/run_host.sh) is unchanged.
GEN_CALL_USED	:=	-DSA_GEN_CALL_USED $(foreach r,4 5 6 7 8 9 10,-fcall-used-r$(r)) -ffixed-lr
recomp_blocks_%.o recomp_fblocks_%.o: CFLAGS += $(GEN_CALL_USED)
# the lean matrix natives (core/natives/matrix_leaf.c) are entered the same way and by nothing else: the same flags
matrix_leaf.o: CFLAGS += $(GEN_CALL_USED)

# Hot/cold split of the generated blocks (tools/layout/coldsplit.py; docs/design/hot-cold-split.md "Hot/cold split"). GCC refuses
# -freorder-blocks-and-partition on ARM (literal pools), so the v2, threaded and function-tier files are
# compiled to assembly with -dA (GCC's own block-frequency estimates as comments); blocks reached only through
# unlikely edges (GCC's guess <= 10.5%: UNLIKELY/LIKELY's 10%, e.g. the interrupt exits after a store that hit
# hardware) or from such blocks move to the section .coldtext.F of their function F, which the section ordering
# file (TEXTORDER above) places after the hot code in .text; then the result is assembled. Only the place of
# code changes. v2 and threaded blocks also move blocks GCC estimates below COLDSPLIT_FREQ of their entry; the
# function tier does not (its entry is a switch over all member PCs, so a warm member block can be estimated
# below that). -g0: the split moves no
# CFI (-g0 -dA compiles to the same code as -g). COLDSPLIT=0 compiles them directly as before. The objects
# depend on tools/layout/coldsplit.py too: a change of the pass rebuilds them (make would keep the old split otherwise).
# SA_PYTHON: build.sh passes the PC's python (quoted in the recipe: its folder may have a space).
COLDSPLIT ?= 1
COLDSPLIT_FREQ ?= 0.005
recomp_fblocks_%.o: COLDSPLIT_FREQ = 0
COLDSPLIT_ARGS = --freq $(COLDSPLIT_FREQ)
SA_PYTHON ?= python
# The generated code's objects and arm7.o (minutes to compile, the same in every checkout) go through
# tools/objbuild.py: it takes an object from the store of kept objects when the same preprocessed source was compiled
# with the same flags by the same compiler before, else compiles it, writes the .d file, and does the split
# (docs/BUILDING.md "Kept objects"). OBJ_STORE: the store's folder, from build.sh; 0: no store.
OBJ_STORE ?= 0
define kept_cc
	$(SILENTCMD)"$(SA_PYTHON)" -I $(TOPDIR)/tools/objbuild.py arm --top $(TOPDIR) --src $< --out $@ --dep $(DEPSDIR)/$(firstword $(subst ., ,$(notdir $@))).d --store "$(OBJ_STORE)" $(1) -- $(CC) $(_EXTRADEFS) $(CPPFLAGS) $(CFLAGS)
endef
ifneq ($(BLOCKORDER),1)
recomp_%.o: recomp_%.c
	$(SILENTMSG) $(notdir $<)
	$(call kept_cc)
arm7.o: arm7.c
	$(SILENTMSG) $(notdir $<)
	$(call kept_cc)
endif
ifeq ($(COLDSPLIT),1)
define coldsplit_cc
	$(SILENTMSG) $(notdir $<) "(cold split)"
	$(call kept_cc,--split "$(COLDSPLIT_ARGS)" --stats coldsplit.txt)
endef
recomp_blocks_%.o: recomp_blocks_%.c $(TOPDIR)/tools/layout/coldsplit.py
	$(coldsplit_cc)
recomp_tblocks_%.o: recomp_tblocks_%.c $(TOPDIR)/tools/layout/coldsplit.py
	$(coldsplit_cc)
recomp_fblocks_%.o: recomp_fblocks_%.c $(TOPDIR)/tools/layout/coldsplit.py
	$(coldsplit_cc)
recomp_whole_%.o: recomp_whole_%.c $(TOPDIR)/tools/layout/coldsplit.py
	$(coldsplit_cc)

# B02, the hot/cold split of hand-written files: AVAILABLE BUT OFF (HAND_SPLIT is empty). With
# `./build.sh --hwtest -j2 HAND_SPLIT=ta.o,hle.o` the named objects get the generated code's split. Measured
# against a host profile (tools/layout/blockprof.py, docs/design/own-code-layout.md): GCC's static
# block counts say almost nothing about what the natives, ta.c and hle.c run, 60-97% of the instructions it moves
# out sit in blocks that run on more than 5% of the function's calls, and 5-51% of the executed instructions of
# those files would run in the cold section. What a profile finds cold in them is 5-13% of the code that runs.
# --edge-freq keeps blocks that run in more than 15% of a function's entries from moving on an unlikely edge alone.
# The cold parts of the objects listed in textorder.ld are placed next to the hot block.
ifeq ($(HANDOPT),1)
HAND_SPLIT	?=
HAND_SPLIT_OBJS	:=	$(subst $(comma), ,$(HAND_SPLIT))
ifneq ($(strip $(HAND_SPLIT_OBJS)),)
$(HAND_SPLIT_OBJS): COLDSPLIT_ARGS = --freq $(COLDSPLIT_FREQ) --edge-freq 0.15
$(HAND_SPLIT_OBJS): %.o: %.c $(TOPDIR)/tools/layout/coldsplit.py
	$(coldsplit_cc)
endif
endif
endif

# B01: -O2 for named hand-written files: AVAILABLE BUT OFF (HAND_O2 is empty). `./build.sh --hwtest -j2
# HAND_O2=ta.o,hle.o` compiles those at -O2 (delete their objects when switching). Text bytes at -O3 -> -O2
# (arm-none-eabi-size, the hardware test): ta 48208 -> 35568, hle 22520 -> 18572, dc_hw 18228 -> 15308,
# main 37256 -> 33380, hwlog 53360 -> 25624, aica 18352 -> 14152, pvr_c3d 42524 -> 36384, bottom_c3d 22008 -> 20384,
# pvr_hud 7660 -> 5220 (render_job: -16 bytes). Azahar, 100% clock, the fast replay to field 21300, emulated
# seconds of work (no caches: this is the instruction and memory cost only; the hot-first order of B02 is in all
# runs but the first): all at -O3 and HANDOPT=0 610.9; HANDOPT=1 with aica, pvr_c3d, bottom_c3d and pvr_hud at -O2
# 613.0 (+0.3%); those and hle, dc_hw, main, hwlog 613.2 (+0.4%); all nine 615.3 (+0.7%). The -O2 code costs
# instructions on the paths that run every field; whether the smaller footprint buys more than that back is not
# measured on a console (icmiss/1k and the work per field, HAND_O2 empty against HAND_O2=all nine): off by default. The natives, sh4.c,
# recomp.c, mem.c and the movie code are not candidates (inner loops). -ffp-contract=off stays in CFLAGS.
ifeq ($(HANDOPT),1)
HAND_O2	?=
HAND_O2_OBJS	:=	$(subst $(comma), ,$(HAND_O2))
ifneq ($(strip $(HAND_O2_OBJS)),)
$(HAND_O2_OBJS): CFLAGS += -O2
endif

# the ordering file with the hand-written block of textorder.ld inserted after the `*(.text)` line of the game-derived
# list (build/linkorder_fast.ld); without a list textorder.ld itself holds the block
# (BLOCKORDER=1, below: the functions by their callers come first; ld takes the first line that names a section)
ifneq ($(strip $(LINKORDER)),)
# (the hardware test, whose hand-written code takes the time, has its own list of functions)
FUNCORDER	:=	$(if $(filter 1,$(BLOCKORDER)),$(firstword $(if $(findstring SA_HWTEST,$(EXTRA_CFLAGS)),$(wildcard $(ORDERDIR)/functions-hwtest.ld)) $(wildcard $(ORDERDIR)/functions.ld)))
textorder_eff.ld: $(TEXTORDER) $(TOPDIR)/source/platform/3ds/textorder.ld $(FUNCORDER)
	@echo textorder_eff.ld "(hand-written hot code first)"
	@sed -n '/^  \/\* HANDHOT-BEGIN/,/^  \/\* HANDHOT-END \*\//p' $(TOPDIR)/source/platform/3ds/textorder.ld | cat $(FUNCORDER) - > $@.blk
	@sed -e '/^  \*(\.text)$$/r $@.blk' $(TEXTORDER) > $@
	@rm -f $@.blk
$(OUTPUT).elf	:	textorder_eff.ld
endif
endif

# The order of the code inside the functions, by counts from the game (docs/design/code-order.md). build.sh passes
# BLOCKORDER=1 when the folder build/blockorder exists (tools/layout/order_regen.sh makes and fills it: made from the
# game, never committed); without it every file is made as above. With it every C file, the hand-written ones too, is
# compiled to assembly (X.cs1.s, kept: when the counts change only the short steps run again) and goes through
# tools/layout/coldsplit.py with its order file build/blockorder/X.txt, if there is one: the functions named there get the
# counted order, the others stay as they are above. --marks writes the place of every block into .debug_sablk of the
# ELF: what the next counts are read with. -g0: as for the split (a crash's address: coldsplit_check.py --where).
ifeq ($(BLOCKORDER),1)
ORDER_GEN	:=	$(filter recomp_blocks_%.o recomp_tblocks_%.o recomp_fblocks_%.o recomp_whole_%.o,$(OFILES_SOURCES))
ORDER_SPLIT	=	--no-guess
ifeq ($(COLDSPLIT),1)
$(ORDER_GEN): ORDER_SPLIT = $(COLDSPLIT_ARGS)
endif
$(OFILES_SOURCES): %.o: %.cs1.s $(TOPDIR)/tools/layout/coldsplit.py order.stamp
	$(SILENTMSG) $(notdir $@) "(code order)"
	$(SILENTCMD)"$(SA_PYTHON)" -I $(TOPDIR)/tools/layout/coldsplit.py $*.cs1.s $*.cs2.s $(ORDER_SPLIT) --marks $(addprefix --order ,$(wildcard $(ORDERDIR)/$*.txt)) --stats coldsplit.txt
	$(SILENTCMD)$(CC) $(CFLAGS) -g0 -Wa,--fatal-warnings -c $*.cs2.s -o $@
	@rm -f $*.cs2.s
# (under another name until it is whole: a compile that is stopped hard leaves half of its file, and make would use that)
%.cs1.s: %.c
	$(SILENTMSG) $(notdir $<)
	$(SILENTCMD)$(CC) -MMD -MP -MT $@ -MF $(DEPSDIR)/$*.d $(_EXTRADEFS) $(CPPFLAGS) $(CFLAGS) -g0 -dA -S $< -o $@.part $(ERROR_FILTER)
	@mv -f $@.part $@
# the generated code's and arm7.c's assembly from the store of kept objects, as their objects are without the order
recomp_%.cs1.s: recomp_%.c
	$(SILENTMSG) $(notdir $<)
	$(call kept_cc,--asm 1)
arm7.cs1.s: arm7.c
	$(SILENTMSG) $(notdir $<)
	$(call kept_cc,--asm 1)
$(OFILES_SOURCES:.o=.cs1.s) : $(HFILES)
$(foreach f,$(basename $(notdir $(wildcard $(ORDERDIR)/*.txt))),$(eval $(f).o: $(ORDERDIR)/$(f).txt))
# which files have an order file, and which list of functions: when one comes or goes, the short steps run for all
order.stamp: FORCE
	@echo '$(COLDSPLIT) $(notdir $(FUNCORDER) $(wildcard $(ORDERDIR)/*.txt))' | cmp -s - $@ || echo '$(COLDSPLIT) $(notdir $(FUNCORDER) $(wildcard $(ORDERDIR)/*.txt))' > $@
textorder_eff.ld: order.stamp
# RAWTWIN=1 (tools/layout/order_regen.sh): beside the app $(OUTPUT)-raw.elf, the same files as the compiler wrote them, no tool of
# ours before the assembler, linked like the app: what the proof compares the app with. Two programs that both went through
# coldsplit.py can have the same fault and agree.
ifeq ($(RAWTWIN),1)
RAW_OFILES	:=	$(foreach o,$(OFILES),$(if $(filter $(o),$(OFILES_SOURCES)),$(basename $(o)).raw.o,$(o)))
%.raw.o: %.cs1.s
	$(SILENTMSG) $(notdir $@)
	$(SILENTCMD)$(CC) $(CFLAGS) -g0 -Wa,--fatal-warnings -c $< -o $@
$(OUTPUT)-raw.elf	:	OFILES := $(RAW_OFILES)
$(OUTPUT)-raw.elf	:	$(RAW_OFILES) textorder_eff.ld
$(OUTPUT).3dsx	:	$(OUTPUT)-raw.elf
endif
endif

ifeq ($(strip $(NO_SMDH)),)
$(OUTPUT).3dsx	:	$(OUTPUT).elf $(OUTPUT).smdh
else
$(OUTPUT).3dsx	:	$(OUTPUT).elf
endif

$(OFILES_SOURCES) : $(HFILES)

# which section ordering file the last link used (its name: the subst drive letter changes between builds)
textorder.stamp: FORCE
	@echo '$(notdir $(TEXTORDER)) hand=$(HANDOPT)' | cmp -s - $@ || echo '$(notdir $(TEXTORDER)) hand=$(HANDOPT)' > $@
.PHONY: FORCE
FORCE:

$(OUTPUT).elf	:	$(OFILES) $(TEXTORDER) $(TOPDIR)/source/platform/3ds/textorder.ld textorder.stamp

.PRECIOUS	:	%.shbin
%.shbin.o %_shbin.h : %.shbin
	$(SILENTMSG) $(notdir $<)
	$(bin2o)

-include $(DEPENDS)

endif
endif
#---------------------------------------------------------------------------------

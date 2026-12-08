/* 3DS platform services shared by main.c, pvr_c3d.c and audio.c: the SD
 * logger (hwlog.c), boot-time memory layout, configuration file, system
 * probes and performance counters (hwsys.c).
 *
 * The hardware test (-DSA_HWTEST, ./build.sh --hwtest): every run writes its own folder
 * sdmc:/3ds/sarecomp/logs/NNNN/ with boot.txt, log.txt, frames.csv, shots/,
 * and crash.txt / hang.txt when something goes wrong. The play app writes
 * sdmc:/3ds/sarecomp/log.txt only when its log is on: off by default; the
 * first-start question, the Menu's Settings or a log=1 line turn it on
 * (settings.txt's log= line wins over config.txt's), and with no log= line
 * in either file an explicit record=1 does too; record=1 makes it a recording
 * (HwConfig below). The hardware test and the benchmark builds always log
 * (LOG_ALWAYS). All writes are buffered in RAM and
 * go to the card with raw FS calls (FS_WRITE_FLUSH), between frames; the
 * time is measured and excluded from the frame timing. See
 * docs/CONSOLE_TESTING.md. */
#pragma once

#include <3ds.h>

#include "core/types.h"
#include "core/hw/dc_hw.h" /* EW_* (g_emu_where) */
#include "core/sh4.h"   /* g_cpu, where.h (the hardware-test profiling marker) */
#ifdef SA_3D
#include "core/video/pvr_s3d_look.h" /* PvrS3dLookCfg (the 3D build's looks, HwConfig.stereo_lk) */
#endif /* SA_3D */

/* The one folder of both apps (the game files, config.txt, the memory card, settings.txt, the logs, the test
 * files): APP_DIR for raw FS calls, DATA_DIR for stdio. */
#define APP_DIR "/3ds/sarecomp"
#define DATA_DIR "sdmc:" APP_DIR
#define TICKS_PER_MS (SYSCLOCK_ARM11 / 1000.0)

#ifdef SA_HWTEST
#define HWTEST 1
#else
#define HWTEST 0
#endif

/* Both 3DS apps run the fast engine (-DSA_FAST_BUILD, which ./build.sh always passes; docs/design/fast-apps.md, the
 * design is docs/design/fast-runtime.md): the untimed play app, and with -DSA_HWTEST (./build.sh --hwtest) the
 * hardware test. Both keep every file in the one folder APP_DIR (the hardware test's run folders in logs/). */
#ifndef SA_FAST_BUILD
#error "the 3DS apps run the fast engine: build through ./build.sh"
#endif
/* The play app has the Menu (warpmenu.c, its session glue playwarp.c and
 * the core's warp machine, warp.c): warps to any level of the game's own character, every write a logged poke:
 * line. Its warps write game data only, never code. */
#define PLAYWARP (!HWTEST)
/* The builds with the Settings pages and settings.txt (settings.c): the play app, but not its benchmark builds
 * (LOG_ALWAYS, below: they must repeat, as the hardware test). */
#define SETTINGS_ON (PLAYWARP && !LOG_ALWAYS)
/* replay.txt (with replay_vmu.bin) is replayed by the hardware test and the benchmark builds only. The play app
 * ignores it: in the one folder a tester's recording would otherwise take over the player's next start. */
#define REPLAY_ON LOG_ALWAYS
/* The folder of log.txt, log_prev.txt and log_vmu.bin (the play app's session log, without RUNDIRS) and the
 * folder of latest.txt (the hardware-test run folders' pointer); hwlog.c writes them there. */
#define LOG_DIR APP_DIR
#define LATEST_DIR APP_DIR "/logs"

/* Per-run folders, frames.csv, the per-second snd/disc/mem/gpu lines. */
#define RUNDIRS HWTEST
/* The run folders' parent: logs/ (the hardware test). */
#define RUN_BASE (APP_DIR "/logs")

/* The build's name, exported by every object of the platform layer whose rules depend on the build switches, and
 * compared at boot (make does not track EXTRA_CFLAGS: a build directory reused for the other app or a benchmark
 * build would link stale objects; build.sh deletes them when the flags change, this check is the second line). The
 * benchmark switches change main.c's rules (no memory card, no frame limiter, START taps), so they are part of the
 * name: "play-fast-bench" and so on. The names are log formats (the sys: header's last field): they stay. */
#if HWTEST
#define SA_FLAVOUR_BASE "hwtest-fast"
#else
#define SA_FLAVOUR_BASE "play-fast"
#endif
/* The 3D builds (./build.sh --3d, -DSA_3D) end the name in "-3d": play-fast-3d, hwtest-fast-bench-3d. */
#ifdef SA_3D
#define SA_FLAVOUR_3D "-3d"
#else
#define SA_FLAVOUR_3D
#endif
#if defined(SA_AUTOSTART) || defined(SA_STATELOG)
#define SA_FLAVOUR SA_FLAVOUR_BASE "-bench" SA_FLAVOUR_3D
#else
#define SA_FLAVOUR SA_FLAVOUR_BASE SA_FLAVOUR_3D
#endif
/* The test builds always log and record (config log and record, below, are ignored there): the hardware test,
 * which a tester installs to make exactly these files, and the benchmark builds (-DSA_AUTOSTART, -DSA_STATELOG),
 * which are never packaged as a CIA. */
#if HWTEST || defined(SA_AUTOSTART) || defined(SA_STATELOG)
#define LOG_ALWAYS 1
#else
#define LOG_ALWAYS 0
#endif
/* The boot screen's first line (main.c). */
#ifdef SA_3D
#define SA_FLAVOUR_TITLE (HWTEST ? "Sonic Adventure 3DS in 3D (HARDWARE TEST)" : "Sonic Adventure 3D")
#else
#define SA_FLAVOUR_TITLE (HWTEST ? "Sonic Adventure 3DS (HARDWARE TEST)" : "Sonic Adventure")
#endif

/* ---- configuration (sdmc:/3ds/sarecomp/config.txt, all keys optional; the hardware test reads test_config.txt
 * instead when that file exists: hwsys.c hw_config_path) ---- */
typedef struct HwConfig {
    int log;             /* the play app's session log (log.txt): 1 written; 0 (the play app's default) nothing at all: no
                            log.txt (the last one is not rotated either), no crash.txt or hang.txt (hwlog.c). The player
                            turns it on (the first-start question, the Menu's Settings, Log, or a log=1 line;
                            settings.txt's wins over config.txt's); with no log= line in either file an explicit
                            record=1 turns it on too. Always 1 in the hardware test and the benchmark builds
                            (LOG_ALWAYS), which ignore log=0 */
    int record;          /* 1: the log is a recording (main.c): the console's clock at the start (rtc: base), every
                            controller change (input:), the memory card the session started from (log_vmu.bin, vmu_sd.c)
                            and a state checkpoint every hash_every fields, which together replay the session.
                            0 (default in the play app): none of these. Always 1 in the test builds, 0 with log 0 */
    int sound_core;      /* -1 auto, 0 main thread, 1 core 1, 2 core 2, 3 core 3 (New 3DS; auto: core 3, then 2, then 1) */
    int core1_limit;     /* APT_SetAppCpuTimeLimit percent (5..89) */
    int frameend_flush;  /* 1 (default): C3D_FrameEnd(GX_CMDLIST_FLUSH), 0: C3D_FrameEnd(0) (flushes the whole linear heap) */
    int shot_every;      /* frames between screenshots, 0 = off (hwtest) */
    int flush_s;         /* seconds between SD flushes (with the log writer thread: hand-overs to it) */
    int log_thread;      /* 1 (default): the log writer thread (hwlog.c) writes the SD card, off the emulation thread;
                            0: the emulation thread writes in each flush */
    u32 stop_at;         /* frame to stop a replay at, 0 = automatic (hwtest) */
    int movie_bench;     /* hardware test: 1 = the native movie bench at boot, then exit (moviebench) */
    int movie_decode;    /* movie pictures decoded natively, 2 ahead on a worker (default), 1 sync, 0 the game's decoder */
    int movie_core;      /* the ahead worker's core: 1 (default), else 2 */
    int linear_cap_mb;   /* cap the usable linear heap, 0 = off */
    int hang_s;          /* seconds without a finished frame before hang.txt */
    int pmu;             /* performance counters: -1 auto (not in emulators), 0, 1 */
    int whereprof;       /* both apps: 1 (default) the where: lines (whereprof.c: a sampler thread counts what kind of code the
                            emulation thread runs) and the pmuph: lines (the counters per phase); 0 off */
    int probes;          /* boot probes (hwtest) */
    int limiter;         /* real-time limiter (emulated time, see main.c): -1 auto, 0 off, 1 on */
    int mix;             /* AICA mixing: -1 auto, 0, 1 */
    int crash_action;    /* after crash.txt: 0 error screen (ERRF), 1 svcBreak (Luma dump), 2 exit */
    int csv;             /* frames.csv (hwtest) */
    int hash_every;      /* frames between state hashes: 3000 in the test builds and in a recording (record 1), else 0;
                            a hash_every= line wins */
    int vbo_tris;        /* triangles per frame (index buffers), 0 = auto (48000) */
    int cmdbuf_kb;       /* GPU command buffer, 0 = auto (Old 3DS modes 1024, else 2048) */
    int fbtex16;         /* framebuffer-view texture in RGB565: -1 auto (Old 3DS modes), 0, 1 */
    int log_gd;          /* max gd: lines (hwtest default 100000) */
    int home;            /* 0: block HOME even in the standard memory layout */
    int console;         /* boot text on the bottom screen: 0 only fatal errors (the log has everything), 1 yes;
                            2 also keeps the old status console during play (HUD stays on the top screen) */
    int hud;             /* game HUD: 0 bottom screen (default), 1 top screen (as on the Dreamcast), 2 off; a touch held 0.5 s cycles (not in a replay) */
    int hud_gauge;       /* boss gauge: 0 top-right corner (default), 1 centred below the time and rings */
    int hud_name;        /* 1: the boss's name instead of the game's "Target:" label above the gauge (default 0) */
    int bottom_bg;       /* 1 (default): the scene's picture behind the bottom-screen HUD (sdmc:/3ds/sarecomp/bottom/,
                          * tools/packaging/mkbottom.py); in the game's menus the game's own menu picture (no file
                          * needed); 0 black */
    int bottom_dim;      /* the pictures' brightness in percent at run time, 10..100 (default 100: as converted; mkbottom.py --dim sets the base) */
    int bottom_progress; /* 1 (default): the stage progress bar in the middle of the bottom screen in action stages, 0 off */
    int bottom_redraw;   /* bottom screen redraw rule: 0 every picture while a HUD is shown; 1 only when something changes;
                          * N >= 2 the same, but a change of the HUD's textures alone (the timer's hundredths) at most every
                          * N-th picture (default 3; 0..60) */
    int shot_bottom;     /* 1: a shot also writes the bottom screen, shots/fNNNNNN_b.bmp (hwtest; default 0) */
    int bottom_names;    /* 1 (default): the place's name bottom-left with the level's picture, in the game's subtitle font; 0 off */
    int bottom_rings;    /* 1 (default): the game's ring counter (its own sprites) in adventure fields, 0 off */
    int bottom_fps;      /* 1 (default): the fps text at the bottom right of the bottom screen, 0 hidden */
    int froggy;          /* froggy= (a test key; not from settings.txt): 1 (default) Froggy, the game's own model read
                            from the disc, turns on Sand Hill's bottom screen instead of its picture (bottom_c3d.c,
                            core/game/froggy.h); 0 the level's picture as before */
    int ssaa;            /* 2x2 supersampling of the top screen: -1 auto (New 3DS on, Old 3DS off), 0, 1 */
    int text_filter;     /* 1 (default): the game's text windows (subtitles and hint windows: a flat 2D quad
                            of a scan-order ARGB1555 picture, drawn 1:1 at the Dreamcast's pixel size) are drawn with bilinear
                            filtering, their transparent texels carrying the ink's colour (pvr_c3d.c text_quad); 0: as before
                            (point sampling). Display only. */
    int mips;            /* the game's own mip levels (pvr_c3d.c tex_levels; docs/design/rendering.md "Mip levels"): 1 (default)
                            a mip-mapped Dreamcast texture is drawn with its levels of 8x8 and up; 0 the
                            top level only. Display only. */
    int mipflat;         /* 1 (default): a flat translucent polygon (one depth: a picture the game draws in 2D,
                            such as an item box's pickup picture) with a mip-mapped texture takes its level as
                            the Dreamcast does at 640x480: a level bias of -log2 of the frame's size over the
                            target's (-1 level without SSAA, 0 with it; pvr_c3d.c pic_flat_lod); 0: the GPU's own
                            choice at the target's size, as before. Display only. */
    int tcut;            /* 1 (default): translucent leaf-type cards (SRC_ALPHA / INV_SRC_ALPHA, ARGB1555 texture,
                            opaque vertex alpha) are drawn as cut-outs: alpha test at 0x80 and depth written, still
                            blended, then once more below 0x80, blended without depth writes (pvr_c3d.c
                            poly_cut_hdr, cut_soft); 2: the cut-out pass alone (a test);
                            0: as the game's other translucent polygons. Display only. */
    int video;           /* 60 (default): the game's 60 Hz mode (NTSC 480i); 50: the snapshot's 50 Hz mode (PAL 576i),
                            25 pictures a second at full speed (Settings "Video mode", settings.txt video=; read before
                            the boot, so a change applies at the next start). In 50 the lag step (keep_speed) and fps60
                            stay off. A replay runs in its session's mode instead. */
    int fps60;           /* 0 (default): the game's 30 pictures a second in gameplay; 1: a picture every logic step
                            (60); 2: adaptive, 60 while the console keeps up, 30 when it falls behind (core fps60.h).
                            Needs video=60. A replay runs in its session's mode instead. */
    int keep_speed;      /* "Keep game speed" (settings key keep_speed; core/fast/lagstep.h, docs/design/lag-step.md):
                            0 (default) the game's 2 logic steps a picture, as before; 1: when the console cannot keep
                            up, the game runs a third step in the late picture (what a lagging Dreamcast does): fewer
                            pictures a second, the game closer to its pace. Changes game state against a run without
                            it, by design. The play app arms the step (its rule) only while it is on: at the start, or
                            at the row's first On; the row then turns the policy on and off live; the test builds
                            arm it only with keep_speed=1. A replay runs in its session's mode instead. */
    int tails_follows;   /* "Tails follows Sonic" (settings key tails_follows; core/game/warp.h warp_set_tails): 0 (the
                            play app's default) Tails does not run behind Sonic in most stages: the
                            warp machine writes the game's "no follower now" word at every level start while Sonic
                            plays (a logged poke: line; not part of the save); 1 the game decides, as on the
                            Dreamcast. Read at each level start. The hardware test and the benchmark builds default
                            to 1 (a test key there); a replay keeps the game's behaviour (its poke: lines decide). */
    /* The scene skip's rows (core/game/sceneskip.h sceneskip_set_rows): always 1, set by hw_config_defaults only (no
     * Menu row, no settings.txt or config.txt key: an old skip_cutscenes= or skip_movies= line is ignored). START ends
     * a story cutscene, START or A a story movie (own save: the proven scenes and open movies only). Play app. */
    int skip_cutscenes;
    int skip_movies;
    int keep_speed_rule; /* the rule with keep_speed=1 (a test key: config.txt / test_config.txt / a run file, never
                            settings.txt; the console's A/B): 3 (default, the word "behind") wherever 2 steps run
                            under about 28 pictures a second; 2 ("selective") only where 2 steps run under 24 and 3
                            reach 90% of full speed; 1 ("always") every gameplay picture. The core's mode numbers. */
    int disc_core;       /* disc read-ahead worker: -1 auto (New 3DS: core 1, else core 2; Old 3DS: off),
                            0 off (every disc read on the main thread), 1 core 1, 2 core 2 */
    int audio_ms;        /* audio queue target in ms, 0 = default (90; audio_ctl.c) */
    int audio_stretch;   /* largest playback slow-down in percent when the game runs slow, -1 = default (5), 0 = fixed rate */
    int audio_gain_db;   /* output gain in dB before the soft limiter, 0 to 12, default 6 (audio_limit.h): the AICA mix has
                            12 dB of headroom, this brings the level back up; presentation only */
    int audio_gate;      /* 0 (default): the sound always plays;
                            1: the old gate, sound off (and the AICA mix skipped) while the game runs below 50% speed */
    int render_job;      /* render-build job on core 2 (0 off; used by the render-job work package) */
    int ta_defer;        /* 1: the TA's DMA parse without the vertex decode on core 0 (core ta.h "ta_defer"); the render job
                            decodes the vertices. Needs render_job 1; 0: the old parse */
#define HW_CFG_TA_DEFER 1
    int cwindex;         /* 1 (default): the collision world routine 0x8C028EC2 answers its list searches
                            from an index, with the walks' exact results and instruction counts (core game_native.h
                            g_cwi_on); 0: the walks. Read at boot (hardware test: at the run
                            pick) */
    int walkcf;          /* the collision list walks answered in closed form (core game_native.h g_walkcf_on), a bit per
                            walk: 1 the key search 0x8C02D2EE, 2 the key search 0x8C029B58, 4 the proximity walk
                            0x8C02D398 / 0x8C02D3E6, 8 the item search 0x8C028C5E (not built). Default: all that are
                            built (WCF_BUILT, 7; a bit outside it does nothing and is cleared); 0: the walks node by
                            node, as before; on, yes, true: all that are built. The same results, instruction counts
                            and idle-detector state either way. Applied to g_walkcf_on by every config file read
                            (hwsys.c cfg_finish: at boot, and in the hardware test at the run pick) */
    /* aica_bulk 1 (default): the AICA DMA's main RAM -> sound RAM transfer in one piece (core aica.h
     * aica_aram_write_bulk); 0: word by word, as before.
     * ta_pld 1 (default): the TA DMA walk (ta_defer's SCAN) prefetches the list ahead (core ta.h); 0: no prefetch.
     * calllink 1 (default): the call links of a set made with them (core recomp.h RECOMP_CLINK) are filled; 0: they
     * stay empty and every such exit takes the front cache as before (read at each fill).
     * retlink 1 (default): the return links of a set made with links (core recomp.h
     * RECOMP_RPOP): a return tries the block its call stored before the front cache; 0: every return takes the
     * front cache's chain test (out of line). Applied at boot and after the run selector.
     * drawglue 1 (default; core drawglue.h): the fused model draw: the model entries, the mesh-set
     * loop and the near-clip walk call their stage natives as C functions; 0: every stage is reached through the
     * dispatcher as before (read at every call). */
    int aica_bulk;
    int ta_pld;
    int calllink;
    int retlink;
    int drawglue;
    int proven_waits;    /* 1 (default): the fast runtime's proven waits (core fast.h g_fast_proven): a wait found at a
                            yield parks at once; 0: every wait runs out its yield budget, as before. A replay takes the
                            recording's state (its "fast: proven waits on|off" line; none: off), not this key. Read at
                            boot, before fast_init */
    int njdraw;          /* the draw natives' second pass (core ninja_native.h g_nj_draw), a bit per change: 1 textured
                            strips bound for a RAM list written straight to it, 2 the near-clip walk's all-in runs
                            batched, 4 the lighting's palette index clamped in integer (off by default until a
                            console log shows its boot sample's line "nj clamp: N of N"; used only in a session whose
                            sample held); a bit that is not built is cleared. 0: the first pass. The state is
                            identical either way. Read at every run */
    int flush;           /* cache flush method: 0 GSP IPC (today), 1 svcFlushProcessDataCache */
    int gpu_ab;          /* hardware-test GPU A/B knob windows: 0 off, 1 on */
    int log_core;        /* core of the log writer thread (1 = today) */
    int whp_core;        /* core of the where-sampler thread (1 = today) */
    int bg_core;         /* core of the bottom-screen picture loader (-2 = today's behaviour) */
    int probe;           /* CPU/flush probes at start: 0 off, 1 on */
    int tex_hold;        /* 1 (default): a render that draws several cached textures whose VRAM was just rewritten (the
                            old act at a level load) is skipped, the previous picture stays; 0 draws it (pvr_c3d.c) */
    int present;         /* 1 flip (default): a render is shown when the game points FB_R_SOF1 at it (at its next
                            render), as the Dreamcast shows it; 0 now: at the end of its own field (pvr_c3d.c) */
    /* shot_ranges=A-B,C-D: a screenshot after every field of these ranges as well (hardware test builds, at most
     * SHOT_RANGES_MAX; shot_every still applies outside them) */
#define SHOT_RANGES_MAX 8
    u32 shot_from[SHOT_RANGES_MAX], shot_to[SHOT_RANGES_MAX];
    int shot_nranges;
    int tsort;          /* translucent draw order (core ta.h g_ta_tsort): 2 (default) clamped key, off-screen cull, grid
                            refinement; 0 the first order (A/B tests); 1 visible-centre key and cull; 3 1 + refinement */
    int tlocal;         /* 0 (default) off; 1: with tsort 2 or 3 a triangle that lies behind one drawn before it moves in front of it
                            where they share pixels and agree on the depth order at all of them (Sonic's iris and pupil over
                            the white of the eye; core ta.h g_ta_tlocal), 4.4% of the work time on Azahar; 2: only while a
                            story event (a cutscene) plays */
    int functier;       /* 1 (default): the function tier (core recomp_func.h, docs/design/function-tier.md) on; 0: off at boot, the
                            same build runs plain blocks. Exact either way (the emulated state is identical); only the speed
                            differs. Applied in main() before dc_boot (recomp_init reads it). */
    int buttons;        /* 1 (default): 3DS A and B = DC A (jump), X and Y = DC B (action, spin dash); in the game's menus
                            A = DC A (OK), B = DC B (back); 0: by name (A=A, B=B, X=X, Y=Y). Input only: replays record the DC buttons (main.c map_buttons). */
    int aspect;         /* top-screen picture shape: 1 stretch (default): the 4:3 frame fills the whole 400x240 screen, no side bars;
                            0 "4:3": the frame at 320x240 in the middle (x 40..359) with black bars. Display only (pvr_c3d.c
                            g_top_x0/g_top_w); screenshots follow it (400x240 or 320x240). */
    /* gdi=: the disc's .gdi file in sdmc:/3ds/sarecomp (a plain file name, at most 255 characters, no '/', '\\'
     * or ".."); empty: sa.gdi if present, else the only .gdi there (main.c find_gdi). gdi_bad: a value that is
     * not such a name (the boot refuses it). */
    char gdi[256];
    int gdi_bad;
    int disc_check;      /* the boot identity checks (core gameid.h, docs/MODS.md): 1 (default) refuse a snapshot or
                            disc that is not PAL v1.003, compare 1ST_READ.BIN's directory record; 2 also hash its
                            content (6.7 MB read at boot); 0 log only */
    int card;            /* card=0 (a test key; not from settings.txt): no memory card, nothing read from or written to
                            vmu_a1.bin, as in the benchmark builds (unattended test runs); 1 (default) the card */
    /* the fast engine's plumbing (fastapp.h): */
    int replay_any;        /* replay_any=1: replay.txt is replayed without the engine check (REPLAY_ON builds) */
    int fast_audio_clock;  /* audio_clock=real|emulated: the sound side's clock (core aica.h; docs/design/fast-runtime.md):
                              -1 (default) real in the play app, emulated in the hardware test (repeatable runs); a
                              replay always uses the emulated clock */
    int fast_audio_hold_ms; /* audio_hold_ms=: real clock: the sound holds (fades out) after the game has not gone on
                              for this long (a disc load); 0 (default): 250 */
#ifdef SA_3D
    /* Stereo 3D (the top screen's depth with the 3D slider; pvr_c3d.c, core/video/pvr_s3d.h). stereo, stereo_depth
     * and stereo_pop are also settings.txt's keys (the Settings group "3D"); the others are test keys (cfg_key): */
    int stereo;          /* 1 (default): the slider gives depth; 0: the top screen is always 2D */
    int stereo_depth;    /* 1..4: the shift at infinity with the slider all the way up, 3, 6 (default 2), 9, 12 px */
    int stereo_pop;      /* 0 (default), 25 or 50 (Off, Low, High): the pop-out clamp P in percent of the shift at
                            infinity (P * S is held to 6 px); at 0 nothing comes out of the screen and the HUD and text
                            sit at screen depth */
    int stereo_force;    /* test key, 0..12 (default 0): this strength in px whatever stereo, stereo_depth and (in an
                            emulator) the slider say; on a console only while the slider reads above 0.1. The hardware
                            test and the benchmark build only: the play app refuses it */
    int stereo_edge;     /* test key, 0..16 px (default 0): the scissor of both eyes that much narrower on each side in
                            pair frames */
    int stereo_zc;       /* test key, 5..200 (default 50): the view distance (1/w's units) at screen depth, outside the
                            game's menus (there 40) */
    int stereo_flat;     /* test key, 0..100 (default 100): near flat layers (HUD, subtitles) at this percent of the
                            front plane (0: at screen depth) */
    int stereo_glow;     /* test key, 0, 1 (default) or 2: 1 additive near layers (the sun's glow, the lens flare's
                            rings, light glare) at infinity instead of screen depth; 2 only the sun's own light at
                            infinity, in the levels where it lies over the sky (core/video/pvr_s3d.h
                            PVR_S3D_SUN_LEVELS), the rest on the glass; 0 all of them on the glass */
    int stereo_list;     /* test key, 0..2 (default 1): how the right eye's batch words are made. 1 a copy of the left
                            eye's; 0 the right eye's own loop over the batches, everything else as 1 (the 3D program
                            switch, the eye uniform, the right eye's class vectors: NOT the first version's path; that
                            own build is the fallback for comparing a hang); 2 the own loop, compared word for word
                            with the left eye's (the s3d: cmp line; a check, not for play) */
    int stereo_redraw;   /* test key, 0 or 1 (default): a pair taken back to 2D while nothing new is rendered (the
                            slider pulled down, or 3D turned off, with the Menu open) is shown again with one eye: the
                            render held for the game's flip, or else the pair's frame drawn again; 0 shows the left
                            eye's picture, a few pixels aside */
    int stereo_drill;    /* test key, 0 (default) or 1, the hardware test only: the guard's "trying" is written before
                            the first 3D picture and left on the card, as a freeze would leave it; no 3D this run, the
                            next start comes up with 3D stopped */
    int stereo_retry;    /* test key, 0 (default) or 1, the hardware test only (the play app refuses it): the guard's
                            file is deleted at the start (a measuring run is
                            never blocked by an old drill) */
    /* docs/design/stereo-3d.md: where the glass sits, the cut at the pop-out limit, the edges */
    int stereo_look;     /* 0 the glass fixed (stereo_zc), 1 (default) fixed per kind of scene, 2 following the
                            character (core/video/pvr_s3d_look.h: A, K, E); also settings.txt's (the 3D row "Screen") */
    int stereo_split;    /* test key, 0 or 1 (default): world triangles cut at the pop-out limit (pvr_s3d_cut.h) */
    int stereo_split_eps; /* test key, 0..800 (default 12): the error the cut leaves, in hundredths of a px per eye at
                            the Depth step's full strength (0: every crossing edge is cut) */
    int stereo_focus;    /* test key, 0 (default) or 1: the cutscene focus (pvr_s3d_focus.h) */
    int stereo_cursor;   /* test key, 0 or 1 (default): the Sky Chase cursor always at its own depth; 0 the basic rule */
    int stereo_window;   /* test key, -100..100 (default 100): the frame in front while Pop-out is on, in percent of
                            2 P' S; 0 off; negative: the eyes' sides swapped (only to check the direction) */
    int stereo_cullpad;  /* test key, 0 or 1 (default): in a frame drawn as a pair the draw order's off-screen cull of
                            translucent triangles is widened by the largest shift (core/video/ta_cull.h) */
    PvrS3dLookCfg stereo_lk; /* the looks' table values: the test keys stereo_k_<kind> and stereo_e_<name>
                            (pvr_s3d_look_key); look, zc and pop are set from stereo_look, stereo_zc, stereo_pop */
#endif /* SA_3D */
#if HWTEST
    int ndsp_core;         /* ndsp_core= (a test key, the hardware test only; docs/CONFIG.md "Test keys"): the core
                              libctru's sound (ndsp) thread is made on: 0 (default) libctru's own choice, the
                              process's default core 0, as before; 2 or 3 that core (audio.c, threadCreate wrapped at
                              link time) */
    int draw_skip;         /* draw_skip= (a measuring test key, the hardware test only; docs/CONFIG.md "Test keys"):
                              0 (default) off; bit 1 the palette lighting returns at once, bit 2 the fused strips
                              send no vertices (core ninja_native.h g_draw_skip). The picture is wrong while it is
                              on; the game is not changed */
#endif
} HwConfig;
extern HwConfig g_cfg;
void hw_config_defaults(void);
void hw_config_load(void);
#if HWTEST
int hw_config_overlay(const char *path);  /* a second file over the loaded config (the run selector): key lines read, -1 if missing */
#endif
void hw_config_log(void);
const char *hw_config_path(void);  /* the file this app reads */
const char *hw_config_name(void);  /* its own name, "config.txt" or "test_config.txt" (the log and the run selector) */
int hw_config_found(void);         /* 1 if that file was there at boot (the Settings pages' "config.txt" wording) */

/* ---- boot memory (hwsys.c, filled before main) ---- */
extern u32 g_mem_remaining, g_mem_memtype, g_mem_short;
extern u32 __ctru_heap, __ctru_linear_heap, __ctru_heap_size, __ctru_linear_heap_size;
/* The guard gap: HW_GUARD_BYTES between the emulated main RAM and the newlib heap, whose front holds the
 * 32 KiB main stack, filled with HW_GUARD_FILL (0 bytes in the short-memory case). A main stack that
 * overflows, or a guest access that runs past the end of RAM, changes it. The host's pad after its RAM
 * holds the same fill (core mem.h RAM_PAD_FILL), so a misaligned load at the end of RAM reads the same. */
#define HW_GUARD_BYTES 0x1000u
#define HW_GUARD_FILL 0xA5u
extern u32 g_mem_guard_bytes;
int hw_guard_check(void);  /* -1: intact (or no gap), else the offset of the first changed byte */
/* 1 if this program image leaves enough of the Old 3DS 80 MB mode for the emulated RAM, the guard gap,
 * the Old 3DS heap and 8 MiB of linear memory (the test __system_allocateHeaps makes). */
int hw_old3ds_80mb_fits(void);
u32 hw_heap_free(void);
u32 hw_heap_used(void);
u32 hw_image_size(void);   /* program image, text to end of bss */
void hw_linear_cap(void);  /* applies g_cfg.linear_cap_mb (ballast block) */
extern u32 g_linear_ballast;

/* ---- run phase, read by the watchdog and the crash handler ---- */
enum {
    PH_BOOT, PH_INPUT, PH_EMU, PH_HASH, PH_PRESENT, PH_AUDIO, PH_LOG, PH_FLUSH,
    PH_SHOT, PH_SLEEP, PH_CONSOLE, PH_CSV, PH_EXIT, PH_DONE, PH_MENU, PH_WARP,
};
extern volatile u32 g_hw_phase, g_hw_frame, g_hw_paused; /* paused: suspended by HOME/sleep */
/* The Menu is open: no field runs. A flag of its own: the APT hook
 * clears g_hw_paused on every restore. */
extern volatile u32 g_hw_menu;
/* The menu loop (the Menu) adds 1 per iteration; the watchdog reports a hang in the menu when it
 * stops for hang_s seconds. */
extern volatile u32 g_hw_beat;
/* The play app's Menu: the warp state for crash.txt (playwarp.c sets it
 * after every boundary; the crash handler prints it with its raw formatter):
 * req, state, target level, target act, last result, session character. */
extern volatile u32 g_crash_warp[6];
extern volatile u32 g_crash_warp_set;
/* The scene skip's last skip for crash.txt (main.c): its boundary, and kind << 16 | event (sceneskip.h) */
extern volatile u32 g_crash_skip[2];
extern u64 g_hw_t0;       /* session start tick */
extern u64 g_hw_excl;     /* ticks to exclude from the current frame (log, flush, hash, shot, console) */
extern u64 g_log_ticks;   /* ticks spent formatting log lines (cumulative) */
extern u64 g_nopic_ticks; /* run ticks since the game's last finished picture (main.c; menu and HOME time left out):
                           * the bottom screen's loading notice during a warp (playwarp.c data_badge) */
extern u32 g_main_tid;

/* ---- logger (hwlog.c) ---- */
/* The run folder (hwtest) or LOG_DIR/log.txt; 0 if it cannot be written. With config log=0 (the play app)
 * nothing is opened and 1 is returned: every line is dropped where it is made. */
int hwlog_open(void);
int hwlog_room(u32 n);                        /* n more bytes of lines would be kept (not dropped) now */
/* SD write failures: a failed or short write is counted (g_write_fail); the log text that did not
 * reach the card stays buffered for the next flush (lines dropped only when the buffer is full,
 * "drop" in the flush: lines), frames.csv is given up first. */
u32 hwlog_write_failures(void);
void hwlog_write(const char *s, u32 n);       /* thread-safe append */
/* One formatted piece of at most HWLOG_LINE_MAX characters: a longer one is cut there, still ending in '\n'
 * (counted: "trunc N" on the flush: lines). */
#define HWLOG_LINE_MAX 767
void hwlog_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void hwlog_csv(const char *s, u32 n);
int hwlog_wants_flush(void);                  /* a buffer is over 3/4 full */
void hwlog_flush(void);                       /* write buffers to the card (with the writer thread: hand them to it); time goes to g_hw_excl */
void hwlog_flush_all(void);                   /* the same, the aux file even if not half full, and with the writer thread: waits until everything is on the card */
int hwlog_write_run_file(const char *name, const void *data, u32 size); /* a whole file in the run folder */
/* Aux file (main thread only): <run dir>/<name>, truncated, with the caller's
 * buffer; hwlog_flush writes it once half full, hwlog_flush_all and
 * hwlog_close always. Full: the piece is dropped and counted. */
int hwlog_aux_open(const char *name, char *buf, u32 cap);
void hwlog_aux(const char *s, u32 n);
extern u32 g_aux_drops, g_aux_writes;         /* pieces dropped, SD writes */
extern u64 g_aux_bytes, g_aux_ticks;          /* bytes written, ticks in those writes (part of the flush time) */
void hwlog_boot_commit(int last);             /* boot lines so far to boot.txt, then flush (before hwlog_async_start) */
void hwlog_async_start(void);                 /* after the boot: the log writer thread (config log_thread; else the flush writes) */
void hwlog_close(void);
int hwlog_put_file(const char *rel, const void *a, u32 na, const void *b, u32 nb); /* new file in the run folder */
/* Whole small file from the SD card into buf (NUL-terminated); bytes read, -1 if missing. */
int hwlog_read_sd(const char *abs, char *buf, u32 cap);
const char *hwlog_dir(void);
int hwlog_run_number(void);
/* Save states (hwlog.c): how many times this timeline went on after a loaded state (a child folder each
 * time with RUNDIRS; 0: never), and the frame of the last one. */
u32 hwlog_resume_info(u32 *frame);
extern const char g_flavour_hwlog[], g_flavour_hwsys[];
extern u32 g_log_drops, g_log_trunc, g_flushes;
extern u64 g_flush_max;

void hw_crash_install(int slot);              /* slot 0 main, 1 sound worker, 2 watchdog, 3 disc worker, 4 log writer */
extern volatile u32 g_crash_guest_pc;
void hw_watchdog_start(void);
void hw_watchdog_stop(void);

/* ---- system information, probes, performance counters (hwsys.c) ---- */
extern int g_is_new3ds, g_is_emu, g_is_luma;
#ifdef SA_3D
/* CFGU_GetSystemModel, read by hw_sys_detect (0xFF: the read failed; 3 Old 2DS, 5 New 2DS XL: no 3D screen) */
extern u8 g_sys_model;
extern Result g_sys_model_rc;
#endif /* SA_3D */
void hw_sys_detect(void);
void hw_sys_header(void);
void hw_probes_cpu(void);    /* before dc_boot (uses an 8 MB temporary malloc) */
void hw_probes_sd(void);     /* after dc_boot */
void hw_battery_line(u32 frame);
void hw_luma_clock(s64 *mhz, s64 *l2);

extern int g_pmu;            /* 1 if the counters work */
extern u32 g_pmu_set;
void hw_pmu_init(int worker_core);
void hw_pmu_read(u64 *ccnt, u64 *pmn0, u64 *pmn1);
void hw_pmu_next_set(u32 frame);  /* once per second: log totals, rotate the event pair */

/* whereprof.c: the sampler thread (core 1, else 2; never the emulation thread's core) and its per-second line. In the
 * hardware test and the play app (its log: the guest PC histogram per area for the list
 * of slow areas; the play app has no where-marks, so its where: line splits only the renderer's and the waits'
 * steps from the rest). */
int whp_start(void);              /* config whereprof (no sampler while the log is off); the sampler's core, -1 none */
void whp_stop(void);
void whp_log(u32 frame, double t); /* "where:" line: shares of the samples since the last call */

/* padsample.c: every pad sample since the last field, through the latch (padlatch.h), so no press or release is
 * lost; never in a replay. */
void pad_start(void);               /* the sampler thread on core 1 (none on an Old 3DS); once, before the loop */
u32 pad_take(u32 held, int reset);  /* once per field, after hidScanInput: held with the delivered keys; reset: after
                                       the Menu or a HOME visit, nothing from before is delivered */
void pad_stop(void);                /* stops the thread; logs the sys: pad ring line (a recording: pad fields too) */

/* ---- hardware-test profiling (docs/CONSOLE_TESTING.md "Where the time goes"; logging only) ---- */
#if HWTEST
/* the where marker for platform code (core where.h): a plain volatile store */
#define HW_WH(k) WH_SET(&g_cpu, (k))
#define HW_WH_GET() (g_cpu.where)
/* hwsys.c: the CPU counters (ccnt and the current event pair) accumulated per phase between marks; once per second
 * "pmuph:" (hw_pmuph_log, before hw_pmu_next_set rotates the pair). A mark reads the counters (3 SVCs) and adds
 * what moved since the previous mark to `phase` (PP_NONE: only moves the baseline). */
enum { PP_NONE = -1, PP_EMU, PP_REN, PP_PRS, PP_N };
void hw_pmuph_mark(int phase);
void hw_pmuph_log(u32 frame);
/* hwsys.c: the histogram of the emulation thread's waits for the sound side (core aica.h g_aica_wait_note):
 * hw_swait_init once before the loop, hw_swait_log once a second (an swait: line per kind every 10 seconds) */
void hw_swait_init(void);
void hw_swait_log(u32 frame);
/* audio.c: ndsp_core (a test key): libctru's sound (ndsp) thread made on that core instead of the process's
 * default core 0 (threadCreate wrapped at link time, the hardware test only); the core it asked for, whether that
 * worked, and the core the thread reported from its first DSP frame (-1 until then) */
void audio_ndsp_core(int *req, int *made, int *seen);
#else
#define HW_WH(k) ((void)(k))
#define HW_WH_GET() 0u
#define hw_pmuph_mark(p) ((void)0)
#endif

/* ---- platform modules ---- */
int pvr_c3d_init(void);
void pvr_c3d_exit(void);
void pvr_c3d_job_join(void); /* the render job in flight ends and its result is applied (APT suspend, exits; pvr_c3d.c) */
int pvr_c3d_present(int force);
u32 pvr_c3d_renders(void);
typedef struct C3dStats {
    u32 verts, batches;       /* last render this frame (verts: drawn incl. the background quad; GPU path: indices) */
    u32 verts_max, batches_max, dropped; /* since the last reset; dropped: triangles (vbo_tris, batches, cmdbuf full) */
    u32 tex_valid, tex_kb, tex_fail, tex_deferred, presents, fb_frames;
    u32 frames_held;          /* renders dropped by the tex hold (config tex_hold) since the last reset */
    u32 flips, flip_drops, flip_late; /* config present=flip, since the last reset: held renders shown at the
                                 game's flip, dropped (the next render drew into their buffer unshown), shown at
                                 the next render without a flip to them (their buffer survived) */
    u32 lat_sum, lat_n;       /* fields from a render's STARTRENDER to its present (0: the end of its own field) */
    u32 vert_kb, vert_kb_max, vert_leaks; /* GPU path: linear memory of the TA vertex arrays (in use + pooled + deferred) */
    float cmdbuf_max, draw_ms_max, draw_ms_sum;
#ifdef SA_3D
    /* stereo 3D, since the last reset: GPU samples of pair frames (both eyes; taken by the next top present or by a
     * bottom-only redraw, so a sample may fall in the second after its pair's), their GPU time, and the strength of
     * the last pair (px per eye at infinity) */
    u32 s3d_presents;
    float s3d_ms_sum, s3d_ms_max, s3d_px;
    /* stereo 3D: pairs drawn, the emulation thread's time in each eye's block (target, scissor, preamble and
     * batch words; the right eye's words a copy of the left's with stereo_list 1), in microseconds summed */
    u32 s3d_pairs;
    float s3d_us_left, s3d_us_right;
#endif /* SA_3D */
} C3dStats;
void pvr_c3d_stats(C3dStats *s, int reset);
#ifdef SA_3D
/* Stereo 3D (pvr_c3d.c): whether this session can show it, decided once at init (the Settings rows say why not). */
enum { S3D_OK, S3D_NO_SCREEN, S3D_SSAA, S3D_NO_TARGET,
       S3D_STOPPED,  /* the guard (s3d_guard.h): a 3D picture never finished at this start or an earlier one */
       S3D_NOWRITE   /* the guard's file could not be written: 3D off for this session */ };
int pvr_c3d_stereo_state(void);
/* The top screen back to 2D before the console takes it (console_restore) and at exit: the LCD mode, the pair flag
 * and the right-eye shot. */
void pvr_c3d_stereo_off(void);
/* The guard (s3d_guard.h; its file is read in pvr_c3d_init): whether the player is to be told that 3D was switched
 * off (the notice page), that they were told, their "try 3D again" (Settings), and HOME, sleep or the exit (a
 * "trying" on the card is taken back, or made "ok"). */
int pvr_c3d_stereo_notice_due(void);
void pvr_c3d_stereo_notice_seen(void);
void pvr_c3d_stereo_retry(void);
void pvr_c3d_stereo_withdraw(void);
/* The run's "s3d: end" line (main.c, before "end:"). */
void pvr_c3d_stereo_end_line(void);
/* Stereo 3D: the app's Menu closed (the look that follows the character cuts at the next post), and the s3d2:
 * line of the second (the look, the cut's counts, the job's time for them; nothing while 3D is not stepped). */
void pvr_c3d_s3d_menu_closed(void);
void pvr_c3d_s3d_line(unsigned long fr, double t);
/* A right-eye shot of the last shot's frame (a pair frame), as pvr_c3d_take_shot; 0: none (a one-eye frame). */
int pvr_c3d_take_shot_right(const u8 **bmp, u32 *size);
#endif /* SA_3D */
int pvr_c3d_last_fb_path(void);
/* Screenshot of the top screen: the framebuffer shown after the last present
 * is captured (as a 320x240 BMP) right after the next C3D_FrameBegin, when
 * the GPU has finished it; no extra linear memory. */
void pvr_c3d_request_shot(void);
int pvr_c3d_take_shot(const u8 **bmp, u32 *size, int *fb_path); /* 1 once a requested shot is ready */
extern u64 g_c3d_shot_ticks;   /* capture time inside present (excluded) */
extern u64 g_c3d_flip_ticks;   /* presents made inside the render hook (present=flip; inside sh4_run, counted in
                                  g_c3d_present_ticks and not in g_c3d_render_ticks) */
extern u32 g_c3d_maxverts;
extern int g_c3d_frameend_flush;
int pvr_c3d_ssaa(void);                        /* 1 if the top target is supersampled */
/* Bottom screen (bottom_c3d.c): HUD + text after main.c hands it over. */
int pvr_c3d_take_bottom_screen(void);          /* 0: unavailable, the console is untouched */
void pvr_c3d_release_bottom_screen(void);      /* back to the console (outside a frame) */
void pvr_c3d_set_bottom_text(const char *s);   /* the fps line */
const char *pvr_c3d_cycle_hud(void);           /* bottom -> top -> off; returns the new mode */
const char *pvr_c3d_hud_mode(void);
int pvr_c3d_game_race_bar(int game_race);      /* 1: the game's race display is the bar (bottom_c3d_frame) */
#if SETTINGS_ON
/* The Menu's Settings (main thread, paused; pvr_c3d.c). hud: 0 bottom, 1 top, 2 off. */
void pvr_c3d_set_hud(int mode);
void pvr_c3d_set_hud_gauge(int centre);        /* joins the render job: call it once, as the menu closes */
#endif
#if HWTEST
const char *pvr_c3d_ab_state(void);            /* the GPU A/B knob state for the gpu: line ("ab:off", "ab:-", "ab:ec1:w4:B:fog_off") */
#endif
extern u64 g_c3d_bottom_ticks, g_hud_ticks;    /* CPU time: bottom pass (in present), HUD classify (in render) */
extern u32 g_c3d_bottom_frames, g_hud_polys;   /* bottom frames (running total), HUD polygons of the last render */
extern float g_c3d_gpu_ms;                     /* GPU time of all frames, summed (C3D_GetDrawingTime) */
extern u32 g_c3d_gpu_frames;
/* The same, never reset: microseconds and samples (one per finished frame with GPU work); frames.csv's gpu_us is
 * what a field added */
extern u64 g_c3d_gpu_us_total;
extern u32 g_c3d_gpu_samples;
/* linear memory per user; vbo: the index buffers */
extern u32 g_c3d_cmdbuf_bytes, g_c3d_fbtex_bytes, g_c3d_vbo_bytes;

/* The renderer's steps in g_emu_where (core dc_hw.h's EW_*, from EW_PLATFORM on), and the GPU for a hang
 * report (pvr_c3d.c). A STARTRENDER froze for good on a console run: the
 * only blocking wait there is citro3d's GPU wait at a flip present, which had no deadline. */
enum {
    EW_C3D_RENDER = 6, /* the render hook (pvr_c3d_render), outside the steps below */
    EW_C3D_FLIP,       /* a present made by the render hook (present=flip) */
    EW_C3D_GPU_WAIT,   /* waiting for the GPU to finish the previous frame (gpu_frame_begin) */
    EW_C3D_DRAW,       /* building and submitting a frame's commands (C3D_FrameEnd included) */
    EW_C3D_BUILD,      /* the render's batches and index buffer (render_gpu) */
    EW_C3D_TEX,        /* a texture decode or upload (get_tex) */
    EW_C3D_BOTTOM,     /* the bottom-screen pass */
    EW_C3D_PRESENT,    /* the present at the end of a field (pvr_c3d_present) */
    EW_C3D_JOIN,       /* waiting for the render job's worker to end its job (rj_join; render_job 1) */
#if HWTEST
    /* the hardware test only: the present's frame begin (gpu_frame_begin, C3D_FrameBegin with the GPU wait inside
     * it, which keeps its own EW_C3D_GPU_WAIT) and frame end (C3D_FrameEnd), for the where: line's split of prs;
     * the app keeps EW_C3D_PRESENT / EW_C3D_DRAW there */
    EW_C3D_FBEGIN,
    EW_C3D_FEND,
    EW_N_ALL           /* the number of values here (whereprof.c counts each; the core's EW_TA_STRIP is apart) */
#endif
};
#if HWTEST
_Static_assert((int)EW_N_ALL <= (int)EW_TA_STRIP, "the core's EW_TA_STRIP lies outside the renderer's steps");
#endif
_Static_assert((int)EW_C3D_RENDER == (int)EW_PLATFORM, "the renderer's steps follow the core's");
const char *hw_emu_where_name(u32 w);
/* The GX queue citro3d runs a frame's commands in (libctru counts its entries done by their completion
 * interrupts), the GPU wait in progress, and the recoveries made so far. ok 0: the queue was not found. */
typedef struct C3dGpuDiag {
    u32 ok, entries, submitted, done, pending_cmd; /* pending_cmd: GX command id of the first entry not done */
    u32 right;                                     /* gspHasGpuRight() */
    u32 wait_ms, waits_long, kicks, kicks_ok;      /* this wait; waits over 1 s; recoveries tried / that worked */
} C3dGpuDiag;
void pvr_c3d_gpu_diag(C3dGpuDiag *d);
/* GPU registers as one text line ending in a newline (an IPC to GSP: may block while the GPU is stuck). */
void pvr_c3d_gpu_regs(char *buf, u32 cap);
/* Once per run: the GX queue's entries to the log, the stuck command list to gpu_cmdlist.bin (any thread). */
void pvr_c3d_gpu_dump(void);

Result audio_init(void);                        /* after hw_config_load (audio_ms, audio_stretch) */
int audio_ok(void);
void audio_config(float *target_ms, float *max_ms, float *stretch, float *stretch_up);
#if SETTINGS_ON
void audio_set_gain_db(int db);                 /* the Menu's Volume boost, 0 to 12 dB (main thread, paused) */
#endif
/* Once per emulated field: play = the speed gate, frame_start = tick at which the field's emulation began. */
void audio_pump(int play, u64 frame_start);
void audio_exit(void);
typedef struct AudioStats {
    u32 pumps, hard, soft, restarts, raised, drops; /* hard: the DSP ran dry (a cut); soft: ended with a fade */
    u32 steps;                                       /* stalls: one-frame drops of the queue (audio_ctl.c) */
    u32 recur, kept;                                 /* stalls that recurred; losses of them rebuilt as slowness */
    u32 frames_in, frames_out, discarded, dsp_frames;
    int state;                                       /* 0 stopped, 1 filling, 2 playing */
    float rate, rate_min, rate_max, dev_pct, play_s; /* playback rate (1 = 44.1 kHz); dev_pct: mean |rate - 1| */
    float depth_ms, depth_min_ms, depth_max_ms, target_ms; /* queued audio after the pumps */
    int gain_db;                                     /* the output gain (audio_gain_db) */
    u32 limited;                                     /* samples the soft limiter shaped (above -3 dBFS after the gain), since the last reset */
    float peak_db;                                   /* the loudest sample after the gain, before the limiter, in dBFS (0 = full scale) */
} AudioStats;
void audio_stats(AudioStats *s, int reset);
/* The real-time sound clock (audio.c; core aica.h): audio_rt_enable (main thread, before the sound worker starts)
 * hands the output to the worker, whose loop is audio_rt_run; audio_pump then does nothing. */
typedef struct AudioRtStats {
    u32 underruns, frames;             /* the queue ran dry while playing; frames queued, since the last reset */
    u32 late;                          /* chunks queued with under one DSP frame left (a short gap likely; log only) */
    float depth_min_ms, depth_max_ms, target_ms;
    int gain_db;
    u32 limited;
    float peak_db;
} AudioRtStats;
void audio_rt_enable(void);
u32 audio_rt_target_ms(void);
void audio_rt_run(u32 hold_ms);
void audio_rt_stats(AudioRtStats *s, int reset);

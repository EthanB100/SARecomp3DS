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
#include "core/video/pvr_s3d_look.h" /* PvrS3dLookCfg (3D's looks, HwConfig.stereo_lk) */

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
/* (The separate 3D game of 0.2.0-3d ended these names in "-3d"; there is no 3D build now: 3D is in every app.) */
#if defined(SA_AUTOSTART) || defined(SA_STATELOG)
#define SA_FLAVOUR SA_FLAVOUR_BASE "-bench"
#else
#define SA_FLAVOUR SA_FLAVOUR_BASE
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
#define SA_FLAVOUR_TITLE (HWTEST ? "Sonic Adventure 3DS (HARDWARE TEST)" : "Sonic Adventure")

/* ---- configuration (sdmc:/3ds/sarecomp/config.txt, all keys optional; the hardware test reads test_config.txt
 * instead when that file exists: hwsys.c hw_config_path) ---- */
/* "Keep game speed" of a player who never touched the row: 0 Off, 1 On. This is the one line to change for that; the
 * row, settings.txt and config.txt's keep_speed go on working as they do. */
#define KEEP_SPEED_DEFAULT 1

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
    int hud_top_scale;   /* the HUD on the top screen (hud=top), in percent of the game's own size: 100..200 (default
                          * 140); each kind of element larger about its corner, inside the picture, none over another
                          * (core/game/pvr_hud_top.h) */
    int hud_name;        /* 1: the boss's name instead of the game's "Target:" label above the gauge (default 0) */
    int bottom_bg;       /* 1 (default): the scene's picture behind the bottom-screen HUD (sdmc:/3ds/sarecomp/bottom/,
                          * tools/packaging/mkbottom.py); in the game's menus the game's own menu picture (no file
                          * needed); 0 black (Froggy still turns over it on Sand Hill and Big's stages as Big) */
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
                            from the disc, turns on Sand Hill's bottom screen instead of its picture and on Big's
                            stages as Big, with bottom_bg 1 and 0 (bottom_c3d.c, core/game/froggy.h); 0 he does not
                            show: the level's picture as before */
    int ssaa;            /* 2x2 supersampling of the top screen: -1 auto (New 3DS on, Old 3DS off), 0, 1 */
    int top800;          /* the 800-dot top screen (config.txt and the hardware test's run files; no Settings row): 1 a
                            picture made with the 3D slider down is shown at 800 dots across instead of 400 (libctru
                            gfxSetWide), one made with the slider up as 3D's two eyes of 400: the screen's mode goes with
                            each picture (s3d_plan.h s3d_show); 0 400 dots throughout; -1 (default) no line: the game 1
                            on a console and 0 in an emulator, the hardware test 0 (s3d_plan.h s3d_top800, which also
                            names the consoles that never do it). The targets are made at the start; a start that cannot
                            do it runs at 400 and logs why. */
    int fbvram;          /* fbvram=: where the top screen's two pictures lie (libctru's buffers, 576,000 bytes each): 1 in
                            video memory, where the screen's reads do not hold up the processors; 0 in main memory, as
                            before; -1 ("auto", the default) 1 on a New 3DS, 0 on an Old 3DS. In main memory all the
                            same while supersampling is on. Only the chip may write them in video memory (fbvram.c) */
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
                            target's (-1 level without SSAA, 0 with it; pvr_c3d.c pic_flat_lod); and an item
                            box's picture, on every target, loses a level setting the last model drawn left in
                            its words (core/video/pvr_picflat.h pvr_pic_tsp). 0: the GPU's own choice at the
                            target's size and the game's words, as before. Display only. */
    int mipmake;         /* 1 (default): the renderer makes the smaller copies (mip levels) of a texture the game gives none, for
                            textures drawn on anything but flat pictures (HUD, text, films and sprites that face the
                            screen stay as they are), and takes the level the Dreamcast would take of one that has them;
                            2: half a level softer; 0: such a texture is drawn from its full picture at every distance, as
                            up to 0.5.0. Less work for the GPU where such a surface is large and far or seen at a slant
                            (Chaos 4's water), and it shimmers less (pvr_c3d.c tex_make, core/video/pvr_mipmake.h). Nothing
                            with mips=0. Display only. */
    int mipmake_ab;      /* measuring key, 0 (default) or a number of pictures, the hardware test only: with mipmake on, the
                            made levels are left out for that many pictures, then drawn with for as many, over and over; the
                            log's line of each second has the GPU's time for both */
    int texsharp;        /* 0 (default): every polygon but the flat pictures takes its level by the GPU's own choice, which
                            on 240 rows is up to a level softer than the Dreamcast's on 480; 1 to 4: a quarter to the
                            whole of the way back (a bias of -1/4 to -1 level; pvr_c3d.c pic_sharp_lod): sharper floors
                            and walls near the player, more work for the GPU (it glides back while that has no room for
                            it: pvr_sharp_room), and fine patterns crawl a little when the camera moves. Nothing with
                            ssaa=1 (it has the rows) or mips=0. Display only. */
    int texsharp_drill;  /* test key, 0 (default) or a picture's number, the hardware test only: from that picture on
                            texsharp's rule is told that the GPU has no room for 150 pictures, then that it has for 300,
                            over and over, whatever the real times: its way back and forth can be looked at anywhere (an
                            emulator's GPU always has room, and a shot of a picture takes longer than the picture) */
    int tcut;            /* 1 (default): translucent leaf-type cards (SRC_ALPHA / INV_SRC_ALPHA, ARGB1555 texture,
                            opaque vertex alpha) are drawn as cut-outs: alpha test at 0x80 and depth written, still
                            blended, then once more below 0x80, blended without depth writes (pvr_c3d.c
                            poly_cut_hdr, cut_soft); 2: the cut-out pass alone (a test);
                            0: as the game's other translucent polygons. Display only. */
    int tnear;           /* 1 (default): the translucent polygons are compared a hair nearer than they are (1/16384 of the
                            depth and 4 steps of the buffer), so that a picture the game lays on a floor or a wall
                            does not flicker (pvr_c3d.c cmd_tnear); 0: at their own depth, as before. Display only. */
    int layers;          /* 1 (default): flat pieces of a menu page that lie closer together than the depth buffer can tell
                            are drawn in the order of their depths (core/video/pvr_layers.h), else a bar's shadow covers
                            the bar; 0: as before. Display only. */
    int backdrop;        /* 1 (default): the plane behind everything has the colours of the game's three corners, evenly from one to
                            the other (core/video/pvr_backdrop.h); 0: the first corner's everywhere, as before. Display only. */
    int colofs;          /* 1 (default): the light the game adds to a surface (the offset colour) keeps its red, green and blue;
                            0: only its brightness is added, as before, by the programs and words of before (pvr_c3d.c
                            cmd_ofs, ofs_rgb_make). Read at the start. Display only. */
    int colofs_ab;       /* measuring key, 0 (default) or a number of pictures, the hardware test only: with colofs on, that
                            many pictures with it, then as many as with 0, over and over; the log's line of each second has
                            the GPU's time for both */
    int video;           /* 60 (default): the game's 60 Hz mode (NTSC 480i); 50: the snapshot's 50 Hz mode (PAL 576i),
                            25 pictures a second at full speed (Settings "Video mode", settings.txt video=; read before
                            the boot, so a change applies at the next start). In 50 the lag step (keep_speed) and fps60
                            stay off. A replay runs in its session's mode instead. */
    int fps60;           /* 0 (default): the game's 30 pictures a second in gameplay; 1: a picture every logic step
                            (60); 2: adaptive, 60 while the console keeps up, 30 when it falls behind (core fps60.h).
                            Needs video=60. A replay runs in its session's mode instead. */
    int keep_speed;      /* "Keep game speed" (settings key keep_speed; core/fast/lagstep.h, docs/design/lag-step.md):
                            0 the game's 2 logic steps a picture, as before; 1: when the console cannot keep
                            up, the game runs a third step in as many pictures as the clock asks for (what a lagging
                            Dreamcast does with a late picture): a few pictures a second fewer, the game at its pace.
                            Changes game state against a run without it, by design. The default is KEEP_SPEED_DEFAULT
                            (above): On in the play app, 0 in the test builds. The play app arms the step (its rule) only while it is on: at the start, or
                            at the row's first On; the row then turns the policy on and off live; the test builds
                            arm it only with keep_speed=1. A replay runs in its session's mode instead. */
    int tails_follows;   /* "Tails follows Sonic" (settings key tails_follows; core/game/warp.h warp_set_tails): 0 (the
                            play app's default) Tails does not run behind Sonic in most stages: the
                            warp machine writes the game's "no follower now" word at every level start while Sonic
                            plays (a logged poke: line; not part of the save); 1 the game decides, as on the
                            Dreamcast. Read at each level start. The hardware test and the benchmark builds default
                            to 1 (a test key there); a replay keeps the game's behaviour (its poke: lines decide). */
    int boss_rings;      /* "Reset rings at bosses" (settings key boss_rings; core/game/warp.h warp_set_boss_rings): 1
                            (the play app's default) the warp machine writes the ring count 0 at a boss's level start (a
                            logged poke: line), as the game does for an action stage; 0 the rings from before stay at a
                            boss, as on the Dreamcast. The hardware test and the benchmark builds default to 0 (a test
                            key there); a replay keeps the game's behaviour (its poke: lines decide). */
    /* The scene skip's rows (core/game/sceneskip.h sceneskip_set_rows): always 1, set by hw_config_defaults only (no
     * Menu row, no settings.txt or config.txt key: an old skip_cutscenes= or skip_movies= line is ignored). START ends
     * a story cutscene, START or A a story movie (own save: the proven scenes and open movies only). Play app. */
    int skip_cutscenes;
    int skip_movies;
    int update_check;    /* "Check for updates" (settings key update_check; update.c): 1 (default) at each start the
                            play app asks the project's GitHub repository whether a newer version is out; 0 it never
                            connects. Parsed in every build, used only in the play apps (SETTINGS_ON). */
    int update_late;     /* update_late= (config.txt only): 1 (default): an answer that comes after the start's slot still
                            shows its page at this start, while nothing is being played yet (update.h update_late_due);
                            0: as before, the bottom screen's line, and the page at the next start */
    int update_wait;     /* update_wait=N (config.txt only): how many ms at most the check and Update now wait at a time
                            while a connection comes about (update.c net_perform; the check's second try has curl's
                            own waits). 20 (default); 0: curl's own of up to 1000 ms, as in 0.5.0; 5 to 1000. */
    char update_test_version[12]; /* update_test_version=X.Y.Z (a test key, config.txt only): the update check
                            compares the answer with this version instead of the app's own and leaves its lines in
                            update.txt alone. Empty: the app's own version (version.h). With it, Update now stays
                            on offer (a release CIA installed as a title can then install the published file the
                            signed manifest names over itself: a test of the whole step on a console). */
    int update_install_overwrite; /* update_install_overwrite=1 (a test key, config.txt only): Update now installs with
                            AM_StartCiaInstallOverwrite instead of AM_StartCiaInstall (default 0; update.c). */
    int update_rcvbuf;   /* update_rcvbuf=N (a test key, config.txt only): the receive buffer in bytes that Update
                            now's first try asks each of its sockets for (update_dl.h, "the tries"). 0 (default): it
                            never asks, the sockets stay as the system gives them, and there is one try: that is the
                            connection of the two updates that have come through on a console. */
    int update_rcvbuf_given; /* 1: config.txt has that line with a value it can have: a test, so what an earlier start
                            learned of the buffer is neither used nor written (update.c, ix_remember) */
    int keep_speed_rule; /* the rule with keep_speed=1 (a test key: config.txt / test_config.txt / a run file, never
                            settings.txt; the console's A/B): 4 (default, the word "clock") a third step for as many
                            pictures as the wall clock asks for; 3 ("behind", the rule until 0.5.1) for every picture
                            wherever 2 steps run under about 28 pictures a second; 2 ("selective") only where 2 steps
                            run under 24 and 3 reach 90% of full speed; 1 ("always") every gameplay picture. The
                            core's mode numbers. */
    int gd_keep;         /* 1 (default): files that every level load reads again are kept in 2 MB of linear memory (core hle.h
                            gd_keep_open); 0: read from the card each time. The same bytes at the same moment either way */
    int gd_big;          /* 1 (default): long disc commands with requests of up to 128 sectors (core hle.h g_gd_big);
                            0: 16 sectors, as before. The same bytes at the same moment either way */
    int start_copy;      /* 1 (default): a packed copy of postpal-main-ram.bin beside it, made once by the app, is read at the
                            start instead (core snapcopy.h); 0: the .bin itself every time, and no copy is made */
    int start_wait;      /* 0 (default): the game's start does not wait for real time while its picture is black and no
                            sound plays, until the film with the company's name (core game/start_rush.h); 1: every field
                            lasts its time from the first one on, as on a Dreamcast */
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
    int stripjob;        /* 0 (default): the triangles of the strips the model draw sends are made on core 0; 1: by the render
                            job (core ta.h "stripjob"; needs render_job 1). On a console the job's copying slowed core 0's
                            next picture by as much as it had saved in this one (docs/PERFORMANCE.md, "What didn't work").
                            Read at the renderer's start */
    int stripidx;        /* 1: in pictures without 3D outside the menus nobody makes the opaque triangles: the GPU draws them
                            by index from where the strips were written (core ta.h "stripidx"). Goes before stripjob; needs
                            render_job 1. 0 (default): as stripjob says. 2: as 1, but the GPU is told of the vertices in the
                            other possible way (pvr_c3d.c cmd_src), for a console to compare. Read at the renderer's start.
                            Off: it has had one replay on one New 3DS XL and takes up to 3.3 MB; a chip that does not take
                            the vertex layout would stop, and no emulator shows that (docs/CONSOLE_TESTING.md, "The first
                            pictures drawn by index") */
#define HW_CFG_STRIPIDX 0
    int cwindex;         /* 1 (default): the collision world routine 0x8C028EC2 answers its list searches
                            from an index, with the walks' exact results and instruction counts (core game_native.h
                            g_cwi_on); 0: the walks. Read at boot (hardware test: at the run
                            pick) */
    int walkcf;          /* the game's searches answered in closed form (core game_native.h g_walkcf_on), a bit per
                            search: 1 the key search 0x8C02D2EE, 2 the key search 0x8C029B58, 4 the proximity walk
                            0x8C02D398 / 0x8C02D3E6, 8 the item search 0x8C028C5E, 16 the motion keys 0x8C057C1C, 32
                            the key table 0x8C03FEE0. Default: all that are built (WCF_BUILT, 63; a bit outside it
                            does nothing and is cleared); 0: pass by pass, as before; on, yes, true: all that are
                            built. The same results, instruction counts and idle-detector state either way. Applied to
                            g_walkcf_on by every config file read
                            (hwsys.c cfg_finish: at boot, and in the hardware test at the run pick) */
    int onepass;         /* routines of the game answered in one go (core game_native2.h g_onepass), a bit per routine: 1
                            the vertex normals of a morphed mesh, 0x8C0563AC; 2 Kamui's context copied before and after a
                            model draw, 0x8C605CEC and 0x8C605D4A; 4 the loop over a model's mesh sets, 0x8C0376D0; 8 a
                            model's cull and what surrounds its draw, 0x8C03700C, 0x8C037098 and 0x8C037108; 16 the maths
                            library's asin and atan2, 0x8C10E4EC, 0x8C10E5E0 and 0x8C10D038; 32 a see-through model of up
                            to 8 points drawn in one piece (with 8). Default: all that are built
                            (ONEPASS_BUILT, 63; a bit outside it does nothing and is cleared); 0: instruction by
                            instruction, as before; on, yes, true: all that are built. The same results and instruction
                            counts either way. Applied to g_onepass as walkcf is */
    int routines;        /* small routines of the game answered with less work (core game_native.h g_routines), a bit
                            each: 1 the search for a joint, 2 the walk along a path, 4 the level's objects coming near,
                            8 whether an object stays, 16 the copy into and out of video memory, 32 the record scan,
                            64 unpacking files, 128 the search for a record, 256 building a polygon header, 512
                            handing it to the library, 1024 every object against every other, 2048 a very long search along a line (the fast engine only),
                            4096 one item of a sprite's drawing state, header and all, 8192 drawing a small sprite,
                            16384 the level's pieces that can move, made into collision triangles, 32768 a light that stands in the
                            library's table many times, its work done once. Default: all that are built (RTN_BUILT, 65535;
                            a bit outside it does nothing and is cleared); 0: as before; on, yes, true: all that are
                            built. The same results either way, and but for 2048 the same instruction counts and
                            idle-detector state (behind 16, 16384 and 32768 it may hold something else, but only
                            where its next question starts it anew). Applied to g_routines as walkcf is */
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
    int trifar;          /* 1: the sphere query 0x8C029B00 steps over the triangles its sphere cannot reach (core
                            natives/trifar_guest.h g_trifar_on); 0: it runs them all, as before; -1 (default): no file
                            names it. The game does the same either way, but the instruction count changes, and with it
                            now and then the field a level's load ends in. So a replay takes the recording's state (its
                            "fast: trifar on|off" line; none: off), and every other run has the rule on. A file that
                            names the key decides in a replay too (the hardware test's comparison of the two states):
                            where the recording's state is the other one, the checkpoints compare main and sound RAM.
                            Read at boot (main.c, core replog.h replog_trifar_state) */
    int objfar;          /* 1: the search over the level's placed objects passes over those that the players cannot have
                            come near since they were last looked at (core natives/objfar.h g_objfar_on); 0: it asks for
                            each in every step, as before; -1 (default): no file names it. The game does the same either
                            way, but the instruction count changes: the state a run or a replay has is decided as for
                            trifar (its line: "fast: objfar on|off"), and the checkpoints likewise */
    int hidden_draw;     /* 1: the drawing work of a step that is not drawn is left out (core natives/hidden.h
                            g_hidden_on); 0: it runs, as before; -1 (default): no file names it. The game does the same
                            either way, but the instruction count and some words that nothing reads are not the same: the
                            state a run or a replay has is decided as for trifar (its line: "fast: hidden on|off"), and
                            where a recording's state is the other one, the checkpoints compare sound RAM alone */
    int tails_once;      /* 1: while Tails is the player, what the game draws again of him, see-through and exactly on
                            the solid first drawing, is left out (core natives/tailsonce.h g_tails_once); 0: it is drawn,
                            as before; -1 (default): no file names it. A run's or a replay's state is decided as for
                            hidden_draw (its line: "fast: tails once on|off"), and the checkpoints likewise */
    int water;           /* a level's sheet of water as one thing (core natives/water.h g_water), a bit per part: 1 a player in
                            flight, 2 the height over a model, 4 the sheet keeps its records and gets new heights, 8 the
                            near list, the six ways and the heights in the lists; 0: piece by piece and triangle by triangle,
                            as before; -1 (default): no file names it: all of it. The game does the same either way: the
                            state is decided as for hidden_draw (its line: "fast: water N"), and the checkpoints likewise */
    int busword;         /* 1: an entry of the controller bus's list that asks nothing is one word (core dc_hw.h
                            g_busword), so the controller answers while the game uses the memory card too; 0: two words,
                            as until 0.5.0; -1 (default): no file names it: on, and a replay takes its recording's state
                            (its "maple: busword on|off" line; none: off). A file that names the key decides in a replay
                            too; where that is not the recording's state the game gets other buttons while it saves, and
                            the checkpoints from there on may differ. Read at boot */
    int njdraw;          /* the draw natives' second pass (core ninja_native.h g_nj_draw), a bit per change: 1 textured
                            strips bound for a RAM list written straight to it, 2 the near-clip walk's all-in runs
                            batched, 4 the lighting's palette index clamped in integer (off by default until a
                            console log shows its boot sample's line "nj clamp: N of N"; used only in a session whose
                            sample held), 8 a mesh set's strips in one piece; a bit that is not built is cleared. 0: the first pass. The state is
                            identical either way. Read at every run */
    int njclip;          /* the near clip as plain code (core ninja_native.h g_nj_clip), a bit per part: 1 the triangles
                            in front of the near plane skipped in one loop, 2 the cutting as one routine, 4 whole
                            strips walked in locals; a bit that is not built is cleared. 0: segment by segment, as
                            before. The state is identical either way. Read at every run */
    int offscreen;       /* what lies outside the picture is not sent to the chip (core natives/offscreen.h), a bit
                            per part: 1 models beyond one edge, 2 such models at the near plane, 4 the triangles it cuts.
                            Default: all that are built (NJO_BUILT, 7). 0: all is sent, as before; on, yes, true: all.
                            The state is identical either way. Read at every model */
    int unseen;          /* 1: a model that lies outside the picture whole is left as soon as that is known, before its lights
                            and its sets (core natives/unseen.h g_unseen_on; only with bits 1 and 2 of offscreen); 0: it is lit
                            and its strips are walked, as before; -1 (default): no file names it. A run's or a replay's
                            state is decided as for hidden_draw (its line: "fast: unseen on|off"), and the checkpoints
                            likewise */
    int leaves;          /* the matrix library's short routines in their lean form (core natives/matrix_leaf.h g_mx_leaf), a
                            bit per routine or group: 1 push, 2 pop, 4 point, 8 vector, 16 rotations, 32 normalise and
                            length, 64 translate and scale, 128 the copies, 256 five of them also for data named
                            0x0Cxxxxxx. Default: all that are built (ML_BUILT, 511); 0:
                            matrix_native.c's blocks, as before; on, yes, true: all. The state is identical either way.
                            Read when a block is looked up, so it holds from the guest's first step (hwsys.c cfg_finish: at
                            boot, and in the hardware test at the run pick) */
    int trails;          /* the glowing trails that the game draws as loose polygons (core natives/trails_on.h g_trails), a bit
                            each: 1 the library's two calls for them, 0x8C63D354 and 0x8C63D5AC, 2 the steps of Tails'
                            trails, 0x8C0BFD40 and 0x8C0C017E, 4 simple models without textures and light, 0x8C6214B4
                            (plainmodel.h). Default: all that are built (TRL_BUILT, 7; a bit outside
                            it does nothing and is cleared); 0: as before; on, yes, true: all. The same results and
                            instruction counts either way. Read as leaves is */
    int whole;           /* routines of the game translated in one piece (core whole.h g_whole_on). 1, the game's default: the
                            routines; 0, the hardware test's: the blocks. Without them in the generated set the key does
                            nothing. Read as leaves is */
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
    int present_early;   /* with present 1, when the chip draws that render: 0 at that flip; 1 before it, from the end of a
                            field on; 2 also at the game's step wait; 3 (default) also before every eighth polygon that the
                            game draws. Shown at the flip in every case (pvr_c3d.c "drawn early, shown in turn") */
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
    int aspect;         /* top-screen picture shape: 1 stretch (default): the 4:3 frame fills the whole top screen, no side bars;
                            0 "4:3": the frame in the middle, 320 of the 400 dots (x 40..359; twice that at 800 dots) with
                            black bars. Display only (pvr_c3d.c g_top_x0/g_top_w); screenshots follow it (400 or 320 columns,
                            or 800 or 640). */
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
    int audio_quiet;       /* audio_quiet=: real clock: 1 (default): the sound stops with the game when it is left for HOME, a
                              closed lid, the Menu or a page, and starts again out of silence (audio.c, "Quiet"); 0: it runs
                              on for audio_hold_ms, and at the way back what was queued is played first, as before */
    int audio_runs;        /* audio_runs=: real clock: 1 (default): the mixer takes each channel many samples in one go
                              (core aica.c, "the runs"); 0: sample by sample, as before, the same sound */
    int sound_output;      /* sound_output=stereo|mono: the choice of Sound Output in the game's own Options (core dc_hw.h
                              dc_set_sound_output), 0 stereo (default), 1 mono. The play app keeps it in settings.txt when
                              the player changes it there (main.c sound_output_keep); no row in the Menu. A replay takes
                              its recording's */
    /* Stereo 3D (the top screen's depth with the 3D slider; pvr_c3d.c, core/video/pvr_s3d.h). The strength comes from
     * the slider (pvr_s3d_slider_px: 6.3 px per eye just above its bottom to 21 at its top); nothing comes out of the
     * screen, the look is "by scene", and of the game's menus only the character select has depth
     * (core/video/pvr_s3d_menu.h). There is no 3D setting: these are config.txt's test keys (cfg_key; a stereo or
     * stereo_strong line in settings.txt, from the rows of earlier versions, is ignored and dropped at the next save): */
    int stereo;          /* 1 (default): the slider gives depth; 0: the top screen is always 2D */
    int ssaa3d;          /* test key, 0 or 1 (default): with supersampling on, 3D is armed too and each picture is drawn
                            on the target of its kind (s3d_plan.h); 0: no 3D while supersampling is on */
    int stereo_force;    /* test key, 0..24 (default 0): this strength in px, at most the slider's top (21), whatever
                            stereo and (in an emulator) the slider say; on a console only while the slider reads above
                            0.1. The hardware test and the benchmark build only: the play app refuses it */
    int top_switch;      /* test key, 0 (default) or 2..3600: the strength goes to full (the slider's top, or
                            stereo_force's) and back to 0 by itself every that many renders, whatever the slider says, so
                            that flat pictures (800 dots with top800=1) and pairs take turns without a hand on the
                            slider. The hardware test and the benchmark build only: the play app refuses it */
    int stereo_edge;     /* test key, 0..16 px (default 0): the scissor of both eyes that much narrower on each side in
                            pair frames */
    int stereo_zc;       /* test key, 5..200 (default 50): the view distance (1/w's units) at screen depth, outside the
                            game's menus (there 40) */
    int stereo_glow;     /* test key, 0, 1 (default) or 2: 1 additive near layers (the sun's glow, the lens flare's
                            rings, light glare) at infinity instead of screen depth; 2 only the sun's own light at
                            infinity, in the levels where it lies over the sky (core/video/pvr_s3d.h
                            PVR_S3D_SUN_LEVELS), the rest on the glass; 0 all of them on the glass */
    int stereo_list;     /* test key, 0..2 (default 1): how the right eye's batch words are made. 1 a copy of the left
                            eye's; 0 the right eye's own loop over the batches, everything else as 1 (the 3D program
                            switch, the eye uniform, the right eye's class vectors: NOT the first version's path; that
                            own build is the fallback for comparing a hang); 2 the own loop, compared word for word
                            with the left eye's (the s3d: cmp line; a check, not for play) */
    int stereo_redraw;   /* test key, 0 or 1 (default): a picture in 3D taken back while nothing new is rendered (the
                            slider pulled down with the Menu open) is shown again with one eye, at 800 dots with
                            top800=1: the render held for the game's flip, or else the same frame drawn again; 0 shows
                            the left eye's picture, a few pixels aside, at 400 dots */
    int stereo_drill;    /* test key, 0 (default) or 1, the hardware test only: the guard's "trying" is written before
                            the first 3D picture and left on the card, as a freeze would leave it; no 3D this run, the
                            next start comes up with 3D stopped */
    int stereo_retry;    /* test key, 0 (default) or 1, the hardware test only (the play app refuses it): the guard's
                            file is deleted at the start (a measuring run is
                            never blocked by an old drill) */
    /* docs/design/stereo-3d.md: the cut, the focus, the cursor, the cull's margin */
    int stereo_split;    /* test key, 0 or 1 (default): world triangles cut at the pop-out limit (pvr_s3d_cut.h) */
    int stereo_split_eps; /* test key, 0..800 (default 12): the error the cut leaves, in hundredths of a px per eye at
                            the full strength (the slider's top; 0: every crossing edge is cut) */
    int stereo_focus;    /* test key, 0 (default) or 1: the cutscene focus (pvr_s3d_focus.h) */
    int stereo_cursor;   /* test key, 0 or 1 (default): the Sky Chase cursor always at its own depth; 0 the basic rule */
    int stereo_cullpad;  /* test key, 0 or 1 (default): in a frame drawn as a pair the draw order's off-screen cull of
                            translucent triangles is widened by the largest shift (core/video/ta_cull.h) */
    PvrS3dLookCfg stereo_lk; /* the look "by scene"'s table: the test keys stereo_k_<kind> (pvr_s3d_look_key);
                            its look, zc and pop are set at every post (K, stereo_zc, 0) */
    int ndsp_core;       /* ndsp_core=: the core libctru's sound (ndsp) thread is made on, which wakes about 200 times a
                            second for some 35 us: 2 or 3 that core, 0 libctru's own choice, the process's default
                            core 0 (the game's), as before; -1 ("auto", the default): 2 on a New 3DS, 0 on an Old
                            3DS, which has no core 2 (audio.c, threadCreate wrapped at link time) */
#if HWTEST
    int draw_skip;         /* draw_skip= (a measuring test key, the hardware test only; docs/CONFIG.md "Test keys"):
                              0 (default) off; bit 1 the palette lighting returns at once, bit 2 the fused strips
                              send no vertices (core ninja_native.h g_draw_skip). The picture is wrong while it is
                              on; the game is not changed */
    int keymix;            /* keymix= (a measuring test key, the hardware test only): 0 (default) off; 1 the switch
                              mixer (core keymix.h): from picture to picture every switch of its table that is on is
                              turned on or off anew, frames.csv gets the column mix and more, and the log the scenes;
                              2 the render job of three pictures in four gets about 2 ms of extra work of changing
                              kind (core extrawork.h); 3 both */
    int earlydepth;        /* earlydepth= (the hardware test only; earlydepth.h): 0 (default) off; 1 once the run is over
                              the chip draws the pictures of earlydepth_pics.bin with its early depth test off and on, and
                              the log says what it saves and which dots differ; 2 also after a start that did not come to the
                              probe's end; 3 the drill: as 2, but one of its lists counts as not ended by the chip; 4 as
                              3, and the chip counts as stopped for good */
#define EARLYDEPTH_GRABS 16
    int earlydepth_ngrab;  /* earlydepth_grab=FIELD,FIELD,...: the pictures drawn from those fields on are written to
                              earlydepth_pics.bin (to make the file above; rising fields, at most EARLYDEPTH_GRABS) */
    u32 earlydepth_field[EARLYDEPTH_GRABS];
    int movie_lose_at, movie_lose_n; /* movie_lose=PICTURE,KICKS (a test key, the hardware test only): from that picture on
                              (counted from 0 since the start) so many of the movie worker's wake-ups are lost on purpose
                              (main.c mv_lose); n 0 (default): none */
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
extern u32 g_mem_remaining, g_mem_memtype;
extern u32 g_mem_short, g_mem_refused; /* 1 too little memory; 2 a block at a fixed address refused: which one. main() says so and stops */
extern u32 __ctru_heap, __ctru_linear_heap, __ctru_heap_size, __ctru_linear_heap_size;
/* The guard gaps: HW_GUARD_BYTES after the emulated main RAM, and as much below the newlib heap, whose front
 * holds the 32 KiB main stack, filled with HW_GUARD_FILL (0 bytes in the short-memory case). A guest access
 * that runs past the end of RAM changes the first, a main stack that overflows the second. The host's pad after
 * its RAM holds the same fill (core mem.h RAM_PAD_FILL), so a misaligned load at the end of RAM reads the same. */
#define HW_GUARD_BYTES 0x1000u
#define HW_GUARD_FILL 0xA5u
extern u32 g_mem_ram_bytes, g_mem_guard_bytes;
extern u32 g_mem_stack;    /* the main stack's lowest byte */
int hw_guard_check(void);  /* -1: intact (or no gap), else the offset of the first changed byte: from HW_GUARD_BYTES on in the stack's gap */
/* 1 if this program image leaves enough of the Old 3DS 80 MB mode for the emulated RAM, the guard gaps,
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
/* Signs of life of the threads on core 1, for the hang report: each adds 1 per round of its own loop, the sampler
 * (whereprof.c) about 1000 times a second, the idle disc reader (main.c) 20 times, the idle log writer (hwlog.c) once. */
enum { C1_SAMPLER, C1_DISC, C1_LOG, C1_N };
extern volatile u32 g_core1_beat[C1_N];
/* The movie worker (main.c) for the hang report: core movie_native.h's counts, whether its event says "signalled", and
 * whether it sleeps in it (awake 0) or is at the queue (1), since when. */
typedef struct MovieWorkerDiag {
    u32 on, queued, done, begun, helped, signalled, awake, since_ms;
} MovieWorkerDiag;
void hw_movie_diag(MovieWorkerDiag *d);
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
/* CFGU_GetSystemModel, read by hw_sys_detect (0xFF: the read failed; 3 Old 2DS, 5 New 2DS XL: no 3D screen) */
extern u8 g_sys_model;
extern Result g_sys_model_rc;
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
#else
#define HW_WH(k) ((void)(k))
#define HW_WH_GET() 0u
#define hw_pmuph_mark(p) ((void)0)
#endif

/* ---- platform modules ---- */
int pvr_c3d_init(void);
void pvr_c3d_exit(void);
void pvr_c3d_job_join(void); /* the render job in flight ends and its result is applied (APT suspend, exits; pvr_c3d.c) */
void pvr_c3d_job_line(unsigned long fr, double t); /* the second's "rjob: frame" log line: the room the job's core has left */
int pvr_c3d_present(int force);
/* A held picture is drawn before its turn (config present_early): the state in force (0 to 3), the game's step wait
 * (fast.h g_fast_step_hook: 2 and 3), and the drawing undone of one that waits (HOME, sleep, the console at the end). */
int pvr_c3d_early_mode(void);
void pvr_c3d_step_wait(void);
void pvr_c3d_early_undo(void);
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
    u32 early, early_ready;   /* config present_early: pictures drawn before their flip, those of them the chip had
                                 finished by then; and those drawn at the flip as their build was not done in time, or as
                                 the chip was still busy with the picture before */
    u32 early_nojob, early_nochip;
    u32 swap_n;               /* pictures shown at a flip, and their time from the flip to the swap of the screen's buffers */
    float swap_ms_sum;
    u32 vert_kb, vert_kb_max, vert_leaks; /* GPU path: linear memory of the TA vertex arrays (in use + pooled + deferred) */
    float cmdbuf_max, draw_ms_max, draw_ms_sum;
    /* stereo 3D, since the last reset: GPU samples of pair frames (both eyes; taken by the next top present or by a
     * bottom-only redraw, so a sample may fall in the second after its pair's), their GPU time, and the strength of
     * the last pair (px per eye at infinity) */
    u32 s3d_presents;
    float s3d_ms_sum, s3d_ms_max, s3d_px;
    /* stereo 3D: pairs drawn, the emulation thread's time in each eye's block (target, scissor, preamble and
     * batch words; the right eye's words a copy of the left's with stereo_list 1), in microseconds summed */
    u32 s3d_pairs;
    float s3d_us_left, s3d_us_right;
} C3dStats;
void pvr_c3d_stats(C3dStats *s, int reset);
/* Stereo 3D (pvr_c3d.c): whether this session can show it, decided once at init (the Settings rows say why not). */
enum { S3D_OK, S3D_NO_SCREEN, S3D_SSAA, S3D_NO_TARGET,
       S3D_STOPPED,  /* the guard (s3d_guard.h): a 3D picture never finished at this start or an earlier one */
       S3D_NOWRITE,  /* the guard's file could not be written: 3D off for this session */
       S3D_OFF       /* the test key stereo=0 */ };
/* The top screen's display mode (s3d_plan.h TOP_MODE_*: plain, 3D, 800 dots): the one setter of libctru's mode byte
 * (gfxSet3D and gfxSetWide are called nowhere else). */
void pvr_c3d_top_mode(int m);
/* fbvram.c: the screens made (gfxInitDefault), the top one's two pictures in video memory when config fbvram asks for it
 * and they fit; whether the config, changed since (the hardware test's run file), wants them in the other place: then
 * gfxExit and fbvram_gfx_init again; the log line. */
void fbvram_gfx_init(void);
int fbvram_moved(void);
void fbvram_log(void);
/* An address in video memory. A top buffer there is read-only for the processor in the installed app: one write ends the
 * program (fbvram.c, "THE RULE"). */
static inline int fbvram_is(const void *p) { return (u32)p - OS_VRAM_VADDR < OS_VRAM_SIZE; }
int pvr_c3d_stereo_state(void);
/* The top screen ready for the console before it takes the bottom one (console_restore; outside a frame): the screen's
 * mode for the picture that consoleInit's swap shows, the pair flag and the right-eye shot. */
void pvr_c3d_stereo_off(void);
/* The guard (s3d_guard.h; its file is read in pvr_c3d_init): whether the player is to be told that 3D was switched
 * off (the notice page), that they were told, and HOME, sleep or the exit (a "trying" on the card is taken back, or
 * made "ok"). A stopped guard tries 3D again only with a newer build (s3d_guard_boot), or when the file is gone. */
int pvr_c3d_stereo_notice_due(void);
void pvr_c3d_stereo_notice_seen(void);
/* the stop the notice tells of holds at the next start too (s3d_guard_stop_lasts), else the next start tries again */
int pvr_c3d_stereo_stop_lasts(void);
/* 1 when a start of this console can show 3D whatever the Picture rows say (s3d_plan.h s3d_can3d: the model read and
 * not the 2DS family, the build, the test keys, a lasting stop of the guard): whether anything a player sees may
 * mention 3D or the 3D slider. */
int pvr_c3d_console_3d(void);
int pvr_c3d_ssaa3d(void); /* the test key ssaa3d (1: 3D beside supersampling; 0: no 3D while supersampling is on) */
void pvr_c3d_stereo_withdraw(void);
/* The run's "s3d: end" line (main.c, before "end:"). */
void pvr_c3d_stereo_end_line(void);
/* Stereo 3D: the app's Menu closed (the look that follows the character cuts at the next post), and the s3d2:
 * line of the second (the look, the cut's counts, the job's time for them; nothing while 3D is not stepped). */
void pvr_c3d_s3d_menu_closed(void);
void pvr_c3d_s3d_line(unsigned long fr, double t);
/* A right-eye shot of the last shot's frame (a pair frame), as pvr_c3d_take_shot; 0: none (a one-eye frame). */
int pvr_c3d_take_shot_right(const u8 **bmp, u32 *size);
#if HWTEST
/* The hardware test's yardsticks for "3D not shown draws the normal game", in every build (pvr_c3d.c): the field's
 * hash of the top screen's command words with addresses masked (0 with no top frame; topcmd_hash.h) and their count,
 * for frames.csv (the field's count resets), and the run's end lines "s3d: entries" (the count per 3D entry point,
 * 0 in a build without 3D code) and "topcmd: end". */
void pvr_c3d_topcmd_take(u32 *hash, u32 *words);
/* Config keymix: the next render job that has ended since the last call: the field it was posted in (0: none), its time
 * and the extra work's part of it (core extrawork.h). */
void pvr_c3d_job_take(u32 *field, u32 *job_us, u32 *extra_us);
void pvr_c3d_s3d_entries_line(void);
/* the early depth probe (earlydepth.h, config earlydepth), once the run is over and its log is on the card: 0 done or left
 * out, -1 the chip has stopped and only the power switch helps. say: a line for the bottom screen */
int pvr_c3d_early_depth(void (*say)(const char *line));
#endif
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
int pvr_c3d_hud_on_bottom(void);               /* 1: the HUD's place is the bottom screen (Froggy makes room for it) */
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
void pvr_c3d_made_line(u64 frame);             /* config mipmake: the log's line of a second in which levels were made */
void pvr_c3d_ofs_line(u64 frame);              /* config colofs_ab: the log's line of a second */
void pvr_c3d_sharp_line(u64 frame);            /* config texsharp: the log's line of a second in which it gave way */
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

Result audio_init(void);                        /* after hw_config_load and hw_sys_detect (audio_ms, audio_stretch, ndsp_core) */
int audio_ok(void);
/* config ndsp_core: the core asked for libctru's sound (ndsp) thread (0: libctru's own choice, core 0), whether that
 * worked (1, or -1 refused: made on core 0), and the core the thread reported at its first DSP frame (-1 until then) */
void audio_ndsp_core(int *req, int *made, int *seen);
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
    u32 frames_in, frames_out, discarded;
    u32 dsp_frames, dsp_dropped;                     /* DSP frames that ndsp's thread saw; that came without its answer */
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
/* The game is left (on 1) or goes on (on 0), main thread (audio.c, "Quiet"); done: nothing that could be heard is queued any
 * more; stats: what the last time took (the frames queued when it was left, in ms, and the time until all was silent) */
enum { AUDIO_QUIET_AWAY = 1, AUDIO_QUIET_PAGE = 2 }; /* HOME or a closed lid; the Menu or another page */
void audio_quiet(u32 why, int on);
int audio_quiet_done(void);
void audio_quiet_stats(float *queued_ms, float *silent_ms);

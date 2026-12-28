#!/bin/bash
# The PC checks of Sonic Adventure 3DS (docs/TESTING.md): runs of the host runner, one after another (--jobs 2: the
# runs of a gate that do not need each other, two at once), each in its own folder (the runner writes build/host/*
# relative to the folder it runs in). Prints one OK, FAIL or SKIP line per gate.
#
# Exit code: the number of failed gates; 2 when none failed but one was skipped or checked without its reference
# file (a SKIP is never a pass; the lines tell it from two failures). A gate whose input is one of the maintainer's
# own recordings (--trace: movie1_log.txt, play3b_log.txt, attract1_log.txt; replay, replay-pf, fast-replay,
# movie-pace, native-exits, native-selftest) prints "SKIP <gate>: needs the maintainer's recording <file>" when the
# file is missing. g5600 without --si and g5600-fast without --si-fast compare the engines and the last line only
# (g5600-fast then writes --si-fast, which fast-probe needs); their OK line says so, and they count as skipped.
# bot, warp-script, g5600-fps60, fps60-replay, lag-replay, first-start, stripjob, stripidx, offscreen and sound-driver need no
# private file. Every gate also fails when one of its runs has a hung sound driver (two 60-field reports in a row of 4 million or
# more ARM7 instructions after field 1,500: run()), or when the game went where the 3DS would end it, in a run of either
# engine: lost in empty memory ("cpu: lost fields") or a store past the end of RAM (run1()).
#
# usage: tools/gates.sh [options] [gate ...]
#   gates (default: g5600 replay replay-pf bot warp-script g5600-fps60 fps60-replay):
#     g5600            5,600 fields (SA_RTC_BASE=2400000000 SA_PRESS_START40=1 SA_NO_RENDER=1
#                      SA_STATELOG=1): interpreter, recompiled, recompiled + SA_AICA_THREAD=1; all
#                      5,600 state lines equal to each other and to --si; the last one is G5600_LAST
#     replay           recompiled replays (SA_REPLAY) of movie1 (5/5), play3b (10/10), attract1 (26/26)
#     replay-pf        attract1 with SA_STATELOG=1: recompiled == interpreter on all 78,000 lines
#     bot              the warp bot (SA_RTC_BASE=2400000000 SA_STATELOG=1 SA_NO_RENDER=1): SA_WARP=5,2,3,
#                      8,3,7 and the chain 0:s@300;8,2@600;5,0@300;26,1@300, recompiled == interpreter
#                      every frame, every target run, the same warpbot lines; with --ref also equal to the reference
#     warp-script      the warp machine's scripted session (SA_WARP_SCRIPT: 28,000 fields, blank card, five
#                      warps) and its replay with the shadow check (SA_WARP_SHADOW=1) on both engines: replay
#                      OK with the counts WARP_SCRIPT_REPLAY, shadow OK, the same state lines; with --ref also
#                      equal to the reference
#     g5600-fps60      the g5600 run with the 60 fps option on (SA_FPS60=1, core fps60.h): interpreter ==
#                      recompiled on all 5,600 lines, the last one G5600_FPS60_LAST; the same cadence switches
#     fps60-replay     mode 2 (adaptive) with scripted wishes (SA_FPS60_WANT, 9,400 fields, SA_FRAMELOG) and
#                      its replay on both engines: replay OK with every fps60 switch where it was, state
#                      lines equal to the recording's
#     scene-skip       (optional) the scene skip (core/game/sceneskip.h, SA_SKIP=1): Amy's opening on a blank card
#                      (7,500 fields) with EV0060, story movie 4 (pressed in its start-up) and EV0061 skipped
#                      (SA_SKIP_AUTO=60), recorded on the recompiled engine and replayed with the shadow check on
#                      both engines (replay OK, 2 scene records and 1 movie stop written, state lines equal); the
#                      recording with its first scene skip moved before its scene (replay skip MISMATCH, failed);
#                      the card counted as the player's (SA_SKIP_REAL=1) and its image written: Amy's proven scene
#                      EV0060 and her movie (file index 5, open there) skipped, EV0061 (no row) not pressed, the
#                      card after her save equal to the watched session's but the play time, the checksums and the
#                      time stamp; Sonic's proven EV0001 skipped (with its flag repair), EV002B (no row) not
#                      pressed; Knuckles' opening with a press in the first
#                      field of each scene and movie: his movie (index 6) stopped, his scene EV0080 (proven) cut
#                      only once its level runs (60 fields or more after the press), the movie after it stopped
#                      too, the recording replayed on the interpreter (OK, 1 scene record, 2 movie stops, state
#                      lines equal); movie 7 (index 8, made to play by a poke of the movie queue in his
#                      story, fast mode): a press not taken on the player's card (state lines as the same session
#                      without the module and the press), the stop on a closed one; the
#                      g5600 run with SA_SKIP=1 and no press: the g5600 lines;
#                      SA_SKIP_PAD=1 with SA_PRESS_START40=1: refused
#     native-exits     a -DNATIVE_TEST_EXITS build: movie1 5/5, recompiled == interpreter every frame
#     native-selftest  a -DNATIVE_SELFTEST build: movie1 5/5 and no selftest MISMATCH; the self-tests of the SHC
#                      division helpers (shcdiv_native.c: their shc_* lines, required) and game_native2.c (g2_*)
#   optional, the fast runtime (core fast.h, docs/design/fast-runtime.md; not in the default list):
#     g5600-fast       the g5600 run in fast mode (SA_FAST=1): interpreter == recompiled == recompiled +
#                      SA_AICA_THREAD=1 on all 5,600 lines, no watchdog line; equal to --si-fast when that file
#                      exists (else written there: the reference of a new engine abi); the last line is
#                      G5600_FAST_LAST
#     fast-replay      play3b in fast mode from boot, input locked per step to an exact run's step log
#                      (SA_STEPLOCK), recorded (SA_FRAMELOG), then the recording replayed on both engines:
#                      every checkpoint and the card's end hash
#     fast-probe       the g5600-fast run on the recompiled engine with lookups nobody asked for (SA_LOOKUP_PROBE=clinks,
#                      and table/8 every field): all 5,600 lines equal to --si-fast (the guest state may not depend
#                      on the code watch; docs/design/fast-runtime.md "Known behaviour"). Its clinks half needs a runner
#                      of the fast set with call links: --exe build/host-fast/sarecomp-host.exe (RECOMP_DIR=
#                      source/recomp_fast tools/run_host.sh --build-only) with FAST_REF_EXE set to an exact runner;
#                      the default runner fails it with "clinks: no lookup probe"
#     lag-replay       the lag step, the play app's "Keep game speed" (core/fast/lagstep.h): the g5600-fast boot to
#                      9,400 fields with SA_LAGSTEP=2 armed at field 500 (SA_LAGSTEP_FROM, as the play app arms it
#                      when the player turns it on) and scripted wishes (SA_LAGSTEP_WANT: on from field 1000,
#                      Station Square's twin GameFrame and the Chaos 0 fight; off, on, off in the fight), recorded
#                      (SA_FRAMELOG), then replayed on both engines: every lag decision line where it was (0 bad),
#                      state lines equal to the recording's, whose last line is LAG_REPLAY_LAST and whose lag
#                      pictures are LAG_REPLAY_STEPS; the recording's third body fired in every lag picture
#                      (missed 0), and the sound library's server ran about once a lag picture (SA_CALLS on the
#                      interpreter's replay: the vsync countdown crosses 0 by a vsync)
#     lag-clock        the rule of "Keep game speed" (mode 4, core/fast/lagstep.h): the third step for single pictures.
#                      The fast boot, then a warp to Speed Highway act 1, where every order of five pictures with two and
#                      three steps comes up (SA_LAGSTEP_PATTERN), and one to Sky Deck act 3, where the account decides on
#                      simulated times (SA_LAGSTEP_SIM), 9,400 fields, recorded (SA_FRAMELOG); then replayed on both
#                      engines: every "lag: third" line where it was (0 bad), state lines equal to the recording's, whose
#                      last line is LAG_CLOCK_LAST and whose lag pictures are LAG_CLOCK_STEPS; the third body ran in every
#                      one (missed 0), none outside play; and the sound library's server ran exactly once in every
#                      picture of play (SA_CALLS on the interpreter's replay). Two planted faults: the recording with one
#                      "lag: third" line left out, and with one a field later: both must be found. Then the warp bot in
#                      Sky Chase, Twinkle Circuit, Sand Hill and the Chao gardens with the step wished for every picture:
#                      it comes in Sand Hill's play and nowhere else, never outside play (SA_LAG_TRACE), and no wish
#                      outlives its field. And the title left alone, with the same wish: its demonstration of Speed
#                      Highway gets none, and Sonic comes through it without dying (with third steps he dies in it)
#     movie-pace     the boot movies of play3b (800 fields) and movie1 (7,100) with SA_MOVIELOG, exact (on
#                      FAST_REF_EXE when set) and fast: tools/reports/movie_pace.py's targets (movie length, at most one
#                      field of instructions per movie field, renders every 2 fields, the same distinct pictures,
#                      95% of exact's sequence in order, no yield), no watchdog line (docs/design/fast-runtime.md "Movies")
#     sound-driver     the warp bot through Sand Hill in eight histories (Tails and Sonic, acts 0 and 1, after a
#                      fresh boot or another stage) in fast mode with the real-time sound clock (SA_AUDIO_CLOCK=real),
#                      up to 12,000 fields each: the sound driver never hangs (no two 60-field reports in a row of 4
#                      million ARM7 instructions after the arrival), key-ons in the last 1,000 fields, no muted stream
#                      block, ARM7 accesses at 0x810000 and above after the arrival (the repaired walk ran)
#                      (docs/design/sound.md "The ARM7's address space"). Needs no private file; run it for every
#                      change to the sound side or the ARM7
#     first-start      the app's first start with no start-up image in the content folder (SA_PREPARE,
#                      core/hw/coldboot.h, docs/design/boot-and-hle.md), the way every new player comes in: the PC tool's
#                      image (SA_COLDBOOT, as tools/setup.sh) and the app's are the same file, its hash the expected one
#                      (gameid_tab.h GAMEID_COLD_FNV, FIRST_START_FNV here), and 5,600 fields are played after it in fast
#                      mode; then a second start from that folder, which takes the file and does not make it again. All
#                      5,600 lines equal, the last one FIRST_START_LAST. The images are deleted at the end (the game's
#                      memory). Needs no private file; run it after any change to the core's start, the interpreter, the
#                      disc, Maple, the card or coldboot.c
#   optional, the render job:
#     stripjob         the strips of the model draw left to the render job (core/video/ta.h "stripjob", SA_STRIPJOB): the
#                      warp bot through three busy acts (SA_WARP, 900 bot frames each) in fast mode, six times: off and
#                      on with every picture hashed at its STARTRENDER (SA_PVRHASH); both ways compared in one run
#                      (SA_STRIPJOB=2) with the render job's own check and the frames completed on its thread
#                      (SA_RJ_CHECK=1 SA_RJ_JFIRST=1); and the job alone, as on a console (SA_RJ_ALONE): the old way at
#                      once, the new way with the deferred display lists only when the next picture was captured, and
#                      that once more while the switch mixer turns every speed switch on or off from picture to picture
#                      (SA_KEYMIX=1). The state lines of the first five equal; the mixed run's too but for the CPU's
#                      column (the far triangles change the instruction count), and its registers. The pictures equal,
#                      no difference in the checks, no switch turned inside a display list, records made in each of the
#                      four runs with stripjob, every late job late, nothing made outside the range the renderer
#                      cleans. Needs no private file; run it after any change to ta.c's strips, the capture contexts,
#                      the job or the PC's check of it, and after a new row in the mixer's table
#     stripidx         the opaque triangles of the model draw drawn by index numbers from where the strips were written
#                      (core/video/ta.h "stripidx", SA_STRIPIDX), in the same three acts, six times: off and on with every
#                      picture hashed at its STARTRENDER (SA_PVRHASH; nobody draws by index then, and the strips become
#                      triangles after all); both ways compared in one run (SA_STRIPIDX=2); and the job alone, late
#                      (SA_RJ_CHECK=2 SA_RJ_ALONE): off, on, and on with every speed switch mixed (as stripjob's last run).
#                      Equal: the state lines, the picture as the GPU draws it, triangle by triangle, and the capture. And
#                      every picture by index is the same as its triangles, nothing is drawn that the renderer does not
#                      clean, and nothing is written over that the GPU of a console still reads. Then four planted faults (a
#                      runner's SA_RJ_PLANT=index, busy, clean, plain) that these must find. Needs no private file; run it as stripjob
#     offscreen        what lies outside the picture not sent to the chip (core/natives/offscreen.h, SA_OFFSCREEN=7, as the
#                      apps have it), in the same three acts: off and on with every picture hashed at its STARTRENDER, and by
#                      the job alone, late: off, on, on by index, and on with every speed switch mixed. The hashes leave out
#                      every triangle that lies whole more than 31.9 dots beyond one edge (SA_PVRHASH_IN): equal, with the
#                      range of depths and the order; and the state lines but for the TA's column, and the registers. The
#                      same by the job alone in an act with a scene whose last polygons lie outside: its list of polygons
#                      ends sooner then, which is no difference. The control: with 200 dots instead the pictures must
#                      differ. Then the same at the STARTRENDER with the wide sides, for 3D above 15 px (SA_OFFSCREEN_WIDE=1;
#                      49.9 dots at the left and right, 31.9 above and below), where the narrow sides must differ. Needs no
#                      private file; run it after any change to the model draw's natives, the near clip, the TA's strips or
#                      the PC's check of the job
#   optional, the warp machine:
#     warp-as          a warp as another character (warp_arm_as, the drive: core/game/warp.c) on the apps' engine
#                      (SA_FAST=1), where the story start's game mode 0x10 lasts less than one field: a blank card,
#                      Sonic's story, warps as Big, back as Sonic and as Knuckles (his opening movie); recorded,
#                      replayed with the shadow check on both engines: 3 arrivals, the title's story index written
#                      each time, no failure (a recap of the story so far needs a card further in than a script gets:
#                      tests/warp_check.c covers its presses). Then no card on the exact engine, where the
#                      quit ends inside the title's blocking load: no write there (a write there left the title's
#                      module in the story start's mode, a black screen), the title left to the player. And a death
#                      in the game frame after a request (fast mode, blank card, Chaos 0: the death at field 8480
#                      takes the request of 8478): the warp withdraws its writes, waits for the restart and arrives;
#                      recorded and replayed with the shadow check on both engines. And a warp as Knuckles with the
#                      scene skip live (SA_SKIP=1, as in the apps): the drive's START ends his opening movie by the
#                      skip's stop and he arrives at least 600 fields sooner than with the rule off
#                      (SA_WARP_MOVIE_END=0, where nothing of it acts); replayed with the shadow check on both engines
#     boss-rings       the setting "Reset rings at bosses" (SA_WARP_BOSS_RINGS=1, core/game/warp.c boss_rings_step) in
#                      fast mode: every boss of every story, by a level change as the story makes it and by a warp
#                      (SA_TEST_GO), the player brought there with 48 rings (SA_TEST_RINGS): on, 0 rings when he is made
#                      and at his first control (Super Sonic: his own 50); off, 48. The state lines with the setting on
#                      equal those of the game entered with 0 rings, but for the fields of each load; the recordings
#                      replayed with the shadow check on both engines; tools/reports/boss_rings_ab.py. No private file
#     section-order    the section numbers a player reads (core/game/warp_targets.c) against the game: seven sessions in
#                      fast mode in which the player is put at the game's own stage doors and act gates (SA_TEST_GO "a")
#                      and the game takes him on: a door leads to section 1, a gate to an act not seen yet to a higher
#                      number, and the progress bar there begins at its start; tools/reports/section_order.py. No
#                      private file
#     start-inside     the Menu's rows that begin at a place inside an act (core/game/warp.c, WarpPlace) in fast mode:
#                      Ice Cap 3 as Sonic and Twinkle Park 3 as Amy from a stage, the same stage's other sections, a
#                      field and a Chao Garden; there a death, Restart, GAME OVER's Continue and Quit; on foot from the
#                      end of the cave to the wood, and the board after it; the bar, full at Amy's balloon, the
#                      numbers, the start table put back; the recordings replayed with the shadow check on both engines;
#                      tools/reports/start_inside.py. No private file
#     proven-waits     the fast runtime's proven waits (core/fast/fast.c, docs/design/fast-runtime.md "Waits the
#                      table does not list"): the second Chao garden entry of a session (a blank card, Sonic's story,
#                      a warp as Tails through the Station Square garden and back as Sonic through it, 6,500 fields,
#                      fast mode) with the rule off (SA_FAST_PROVEN=0) and on, and the negative control
#                      (SA_FAST_PROVEN=unsafe, 1,200 fields); tools/reports/proven_ab.py: at least one park; sound
#                      RAM, the TA stream and the warp: and poke: lines equal on every field; main RAM, the registers
#                      without the instruction count (SA_STATELOG_REGS), pc and ex equal outside the parked wait; the
#                      control differs; SA_FAST_YIELDS=1 names every yield the closing line counts. Needs no private file
#   optional, the natives:
#     walk-fuzz        the forged test of the searches in closed form (SA_WALK_FUZZ=200000: forged data through the
#                      natives gn_listc, gn_liste, gn_listd, g2_walk, gn_keys and gn_bsearch against the interpreter,
#                      every entry and ending, both rounding modes; docs/design/natives.md "The searches in closed
#                      form") on the runner and, when set, on FAST_REF_EXE: exit 0, every built search on, 0
#                      mismatches (a changed instruction of a search's code that its native's guard misses is one), 0
#                      needless declines, 0 RAM changes, no cell under 1000 in a mode. The only check of the endings no
#                      recording reaches: run it after any change to those natives
#     called-forms     the natives' called forms, by which the routines translated in one piece call them (core/whole.h
#                      WholeCalled; platform/host/calledcheck.c), on a runner of the fast set with those routines: the warp
#                      bot in Sky Deck act 3 with the routines off, sampled calls of every form beside the interpreter
#                      and two more of each from a changed state (odd numbers and addresses, short slices, watched lines;
#                      SA_CALLED_FORGE=2): 0 differ, the run's own state lines as without the check; three acts with every
#                      call going through the forms (SA_CALLED_CHECK=2): the state lines of a plain run; five planted
#                      faults (SA_CALLED_PLANT), each found. SKIP when the set has no such routines. Needs no private file
#     trifar           the sphere query's far triangles (core/natives/trifar.h, docs/design/natives.md), which the apps
#                      step over (config trifar) and this runner only with SA_TRIFAR=1: 400,000 forged triangles and
#                      50,000 forged lists through the game's own code (SA_TRIFAR_FUZZ: exit 0, 0 mismatches), nine
#                      planted faults (SA_TRIFAR_PLANT: each found), then two sessions of the warp bot in fast mode, as
#                      Sonic and as Gamma, with the rule off and on: the same warpbot lines, and on every field main
#                      RAM, sound RAM, pc, the TA stream, ex and the registers without the instruction count
#                      (SA_STATELOG_REGS) equal; candidates stepped over. Needs no private file
#     objfar           the placed objects that are far away (core/natives/objfar.h, docs/design/natives.md), which the apps
#                      pass over (config objfar) and this runner only with SA_OBJFAR=1: sessions of the warp bot in fast
#                      mode, races and stages with Tails as the player, and Sonic's with changes of act, the rule off, on, and
#                      turned on or off with every other speed switch from picture to picture (SA_KEYMIX=1): the same warpbot
#                      lines, main, video and sound RAM equal after every step (SA_STEPHASH); then with the game's own search
#                      beside every answer (SA_OBJFAR_CHECK=1) while the player is carried through the stage and thrown
#                      about, the other one comes and goes, objects are killed and the stage starts again: 0 mismatches;
#                      then six planted faults (SA_OBJFAR_PLANT 1, 3 to 6 and 13: each found). Needs no private file
#     hidden           the drawing work of a step that is not drawn (core/natives/hidden.h, docs/design/natives.md),
#                      which the apps leave out (config hidden_draw) and this runner only with SA_HIDDEN=1: every row of
#                      the table with its stage's program loaded, on forged registers, stacks and object trees, against
#                      the game's own code in the interpreter (SA_HIDDEN_FORGE: exit 0, 0 mismatches, every row came up
#                      and accepted cases, a changed word of code turned its rows off); nine planted faults
#                      (SA_HIDDEN_PLANT 1 to 4 and 6 to 10: each found there); then sessions of the warp bot in fast mode,
#                      as Sonic and as Gamma: the shadow (SA_HIDDEN_SHADOW, on the interpreter: every piece runs and
#                      leaves what its row says, 0 mismatches), and the rule off and on (SA_HIDDEN_MASK=1: the words
#                      that nothing reads left out of main RAM's hash): the same warpbot lines, and on every field main
#                      RAM, sound RAM, pc, the TA stream and ex equal; pieces left out; the same with the rule and every
#                      other speed switch turned on or off from picture to picture (SA_KEYMIX=1); the tenth planted
#                      fault (5, the drawn step's pieces left out too) differs. Needs the disc (python, NumPy), no
#                      private file
#     tails-once       Tails drawn once (core/natives/tailsonce.h, docs/design/natives.md), as the apps have it (config
#                      tails_once) and this runner only with SA_TAILS_ONCE=1: sessions of the warp bot in fast mode with
#                      Tails as the player and with him following, the rule off, on, and turned on or off with every other
#                      speed switch from picture to picture (SA_KEYMIX=1): the same warpbot lines, the game's memory equal
#                      after every step (SA_STEPHASH), every picture the same but for see-through triangles that lie on
#                      one that hides them, corner for corner, with its texture and colour (SA_TAILS_LISTS,
#                      tools/research/tailsonce.py), the data of every model left out those of the first drawing
#                      (SA_TAILS_CHECK=1); then two planted faults (SA_TAILS_PLANT 1: the blur of the tails goes too, 3: the body
#                      of the curled-up Tails goes once), each found in the pictures; tests/run.sh tailsonce has the others.
#                      One session more runs both ways with the apps' other rules on. Needs no private file
#     water            a level's sheet of water as one thing (core/natives/water.h, docs/design/natives.md), which the apps
#                      do (config water) and this runner only with SA_WATER=31: sessions of the warp bot in fast mode in the
#                      fight with the fourth Chaos, as Tails (who flies), Sonic (who dies and starts again) and Knuckles, in
#                      Hot Shelter as Gamma, Amy and Big (where routines of the game read the records), and
#                      on into another stage or the same one again, with it off, on, and on with the dead words of the stack spoilt behind every
#                      answer and in the records that wait for their heights: the same warpbot lines, and main RAM
#                      without the stacks and the pieces' records equal at every making (SA_WATER_DIGEST); the same with sheets that change under the table (SA_WATER_BEND: points
#                      moved, pieces turned, pieces that leave and come back) off against on; with every other speed switch
#                      turned on or off from picture to picture (SA_KEYMIX=1) the same warpbot lines; the interpreter beside
#                      every answer, with forged questions (SA_WATER_CHECK, SA_WATER_FORGE): 0 mismatches, also where
#                      the near list hands the game back in the middle (full, or its slice nearly over); then the fight
#                      won, as Sonic: his bot's session recorded and played back with Chaos' health at 1 (SA_WATER_WIN=1),
#                      and the stage behind it, off and on: memory and every picture equal; 26 planted
#                      faults (SA_WATER_PLANT: each found). Needs no private file
#     whole-shadow     the routines of the game translated in one piece (core/whole.h, docs/TESTING.md "Whole functions"),
#                      on a runner of a set that has them (--exe): the warp bot through five acts in fast mode with the
#                      functions off (SA_WHOLE=0), on, and on with a leave forced at one test in twenty
#                      (SA_WHOLE_FORCE=20:7), with the switches that the apps have on (WHOLE_APPS): the state lines, the
#                      registers and every picture equal. Then twice with the check (platform/host/wholecheck.c):
#                      samples of all calls run beside the interpreter, with every way out forced, on changed words, in
#                      storms, with callees that do what no routine need do and on changed code; and beside the blocks with
#                      the apps' switches: no difference, at least WHOLE_LEAST functions compared. Needs no private
#                      file; run it after any change to core/whole.h, core/whole.c, tools/recomp/sh4gen_whole.py, its two
#                      lists or a native with a called form. With SA_WHOLE_PLANT set (0: no fault) only the check runs, to
#                      its first fault: tools/test/whole_plants.py uses it
#     pairs-forge      the pass over all pairs of objects (core/natives/routines.h rt_pairs, docs/design/natives.md) as a
#                      whole, with the game's own code for the pairs that touch (SA_PAIRS_FORGE): in a session of the warp
#                      bot, fast mode, 150 forged passes out of the game's objects at every 100th pass, native against
#                      interpreter: exit 0, 0 wrong, every kind of pair met, six planted faults found. Run it after any
#                      change to that native, to the way it is entered again, or to the lists it writes. Needs no private
#                      file
#   --jobs N     N runs at once at most (default 1). Only runs of one gate that need nothing of each other go side by side
#                (a recording ends before its replays begin), the gates stay in order, and a gate gives its verdict
#                when all its runs have ended. N processes, and N sets of the game's memory
#   --exe EXE    the runner to test (default: tools/run_host.sh builds this tree into OUT/sarecomp-host.exe)
#   --out DIR    the work folder (default build/gates): every run in DIR/<gate>/<run>/, made again
#   --ref DIR    the --out folder of a reference (for example the base commit's): bot and warp-script must equal it
#   --trace DIR  the replay logs movie1_log.txt, play3b_log.txt, attract1_log.txt (default build/trace)
#   --si FILE    the 5,600-field reference state lines (default build/host/si.txt; missing: g5600 checks the last
#                line only)
#   --si-fast FILE  the same in fast mode (default build/host/si_fast.txt; missing: g5600-fast writes it)
#   --with "SA_X=1 SA_Y=1"  these switches in every run of the gates (a gate's own setting of the same name wins). The caller's
#                own SA_* variables never reach a run, so this is the only way to run a gate with a speed switch of the fast
#                engine on (the apps have them on, the PC runner off). Such a switch changes the instruction count, and
#                some leave words unwritten that nobody reads: the state lines are then compared without the CPU's hash and
#                the TA's bytes, main RAM without those words (SA_UNSEEN_MASK, SA_HIDDEN_MASK, SA_TAILS_MASK,
#                SA_WATER_MASK), and with each other
#                only, not with the lines written down. The interpreter never has the switches: it is the reference.
#                The line of a gate says how often each switch had something to do. For the fast gates
#   --both       every state line by both hashes, the lines' own and the one they had before it (SA_STATELOG=both), and
#                every expected last line by both (a run that carries the references from one hash to the other)
#                The hash of the state lines changed once (core/hw/statehash.h). A runner prints "statelog: hash 3" when
#                it has the new one; gates.sh takes the expected lines by that, so it also judges a runner of an older
#                branch. Reference lines (--si, --si-fast) of either hash will do: a file whose first line is
#                "statelog: hash 3" holds the new ones (its older lines beside it as NAME_old_hash.txt, for an older
#                runner); for one with the older lines a new runner prints both, and a line says so: the older hash does
#                not see two floats' signs that change in all engines. The same goes for --ref
# env: CLANG, EXTRA_CFLAGS (the default build), CONTENT, GDI as tools/run_host.sh;
#      GATE_LOCKS="DIR1 DIR2 ...": every emulator run first takes one of these mkdir locks (waiting
#      until one is free) and gives it back when it ends; G5600_LAST overrides the expected last line;
#      GATES_ALLOW_EMPTY=1 accepts a runner without recompiled blocks (RECOMP_EMPTY: no source/recomp
#      tables). Without it such a build stops the gates, and a gate whose recompiled run reports
#      'recomp blocks 0' (an --exe runner) fails: its "recompiled" runs were the interpreter.
#      FAST_REF_EXE: fast-replay's exact reference run on this runner instead of --exe (needed when --exe links
#      an untimed set, docs/design/fast-generated-set.md: it runs only in fast mode).
REPO=$(cd "$(dirname "$0")/.." && pwd)
. "$REPO/tools/localenv.sh"
OUTDIR=$REPO/build/gates
TRACE=$REPO/build/trace
SI=$REPO/build/host/si.txt
SI_FAST=$REPO/build/host/si_fast.txt
JOBS=1
BOTH=
WITH=()
EXE=
REF=
GATES=()
while [ $# -gt 0 ]; do
    case $1 in
    --exe) EXE=$2; shift 2 ;;
    --jobs) JOBS=$2; shift 2 ;;
    --both) BOTH=1; shift ;;
    --with) read -r -a WITH <<< "$2"; shift 2 ;;
    --out) OUTDIR=$2; shift 2 ;;
    --ref) REF=$2; shift 2 ;;
    --trace) TRACE=$2; shift 2 ;;
    --si) SI=$2; shift 2 ;;
    --si-fast) SI_FAST=$2; shift 2 ;;
    -h|--help) sed -n '2,/^REPO=/p' "$0" | sed '$d'; exit 0 ;;
    -*) echo "gates.sh: unknown option $1" >&2; exit 64 ;;
    *) GATES+=("$1"); shift ;;
    esac
done
for v in "${WITH[@]}"; do case $v in SA_*=*) ;; *) echo "gates.sh: --with \"SA_X=1 ...\", not $v" >&2; exit 64 ;; esac; done
WITH_OFF=() # the same switches off, for a run beside the interpreter
for v in "${WITH[@]}"; do WITH_OFF+=("${v%%=*}=0"); done
case " ${WITH[*]} " in *" SA_TAILS_ONCE=1 "*) WITH+=(SA_TAILS_MASK=1) ;; esac
case " ${WITH[*]} " in *" SA_WATER="[1-9]*) WITH+=(SA_WATER_MASK=1) ;; esac
[ ${#WITH[@]} = 0 ] || WITH+=(SA_UNSEEN_MASK=1 SA_HIDDEN_MASK=1)
case $JOBS in ''|*[!0-9]*|0) echo "gates.sh: --jobs N: N runs at once" >&2; exit 64 ;; esac
[ ${#GATES[@]} -gt 0 ] || GATES=(g5600 replay replay-pf bot warp-script g5600-fps60 fps60-replay)
# the expected last lines the caller set (they win over both tables below)
LAST_VARS="G5600_LAST G5600_FPS60_LAST G5600_FAST_LAST G5600_50_LAST G5600_FAST_50_LAST"
LAST_VARS="$LAST_VARS WARP_SCRIPT_50_LAST LAG_REPLAY_LAST PF_LAST FIRST_START_LAST"
LAST_SET=" "
for v in $LAST_VARS; do eval "[ -n \"\${$v+x}\" ]" && LAST_SET="$LAST_SET$v "; done
# The "ex" column hashes the mixed audio: a change to the mix alone (output only, such as the AICA mix's headroom,
# its interpolation or the listener's envelope, docs/design/sound.md) moves it and no other column.
G5600_LAST=${G5600_LAST:-"state 5599 27B7891B D111013B 478134D9 pc 8C65510C ta 614D5E70 ex AB4DFBEC"}
PF_LAST=${PF_LAST:-"state 77999 684D9230 80C8FE3A 3E006323 pc 8C641F98 ta C46DD867 ex F7E3254C"}
# the 60 fps option's 5,600-field run (SA_FPS60=1) and mode 2's scripted wishes (9,400 fields: the Chaos 0
# fight from field 8410 on, two switches back to 30 (one at the frame wait's render wait) and two to 60).
G5600_FPS60_LAST=${G5600_FPS60_LAST:-"state 5599 F3DCB29D 47341B31 E3E5ED03 pc 8C654FE0 ta 7B2C38FA ex 24DAB09D"}
# the g5600 run in fast mode (FAST_ENGINE_ABI 3, FAST_YIELD_FIELDS 2): its last line; change its CPU, RAM, sound RAM,
# pc and ta columns only with the fast runtime's rules (and then the engine abi); the ex column also moves with an
# output-only change of the mix. Abi 2 runs the boot movie before the first START press on the movie clock
# (docs/design/fast-runtime.md "Movies"); abi 3 decodes that movie's 54 pictures natively.
G5600_FAST_LAST=${G5600_FAST_LAST:-"state 5599 C1817B29 60EB3066 21AE7A81 pc 8C051794 ta FEFB9E15 ex 8FC5331F"}
# the 50 Hz mode's 5,600-field runs (SA_VIDEO=50): exact mode (docs/TESTING.md's SA_VIDEO=50 line) and fast mode
G5600_50_LAST=${G5600_50_LAST:-"state 5599 EE19DFC8 5A7E3AA6 6081B548 pc 8C051794 ta F1E35006 ex 0F7467C5"}
G5600_FAST_50_LAST=${G5600_FAST_50_LAST:-"state 5599 CC7A5BD3 60A48DBF 00172751 pc 8C051794 ta 2FD6F06B ex 9865BA3D"}
WARP_SCRIPT_50_LAST=${WARP_SCRIPT_50_LAST:-"state 27999 93E15801 01ADF851 61FCE224 pc 8C051794 ta 55343B88 ex 421C735C"}
# the g5600-fast run from the image the app prepares from the disc (first-start; g5600-fast on such a content folder)
FIRST_START_LAST=${FIRST_START_LAST:-"state 5599 C1817B29 7DB7330A 21AE7A81 pc 8C051794 ta FEFB9E15 ex 8FC5331F"}
# the same lines by the hash the state lines had before core/hw/statehash.h: for the runners of older branches, and for
# --both. A change of the emulation that moves a line above moves its older one too: --both prints both. Where no new
# line is written above or below ("": not made yet), the runs print both and the older line is the expected one.
G5600_LAST_OLD="state 5599 02255704 12015987 B63DA59D pc 8C65510C ta 45AA7EEC ex 587D9E50"
PF_LAST_OLD="state 77999 17D58A33 7F235E8F 3CC2C7C6 pc 8C641F98 ta B5EB8F20 ex 3DF6A7AF"
G5600_FPS60_LAST_OLD="state 5599 348B36C5 2F8CF8C9 33ABC203 pc 8C654FE0 ta DD0846FB ex 2C7F2F69"
G5600_FAST_LAST_OLD="state 5599 C8B6BF06 3188D6F2 878A2FE6 pc 8C051794 ta EE462321 ex A054FC2F"
G5600_50_LAST_OLD="state 5599 EC6374AC B16B7FC8 BED1E604 pc 8C051794 ta A6D4E58A ex E811BB8B"
G5600_FAST_50_LAST_OLD="state 5599 E6477DC9 71E1514D 896D3029 pc 8C051794 ta CAB2DCD1 ex 77934DB1"
WARP_SCRIPT_50_LAST_OLD="state 27999 9444C98F F7EEFF95 949A94E3 pc 8C051794 ta 22E16ED5 ex ED17627C"
FIRST_START_LAST_OLD="state 5599 C8B6BF06 CAA7ABAD 878A2FE6 pc 8C051794 ta EE462321 ex A054FC2F"
LAG_REPLAY_LAST_OLD="state 9399 F4C63905 BA703388 E61A109A pc 8C051794 ta 98EAABB2 ex 633B8E26"
FPS60_WANT="8600:30;8800:60;9000:30;9200:60"
FPS60_FIELDS=9400
# the lag step's scripted wishes (lag-replay): on before Station Square (field 1176, the twin GameFrame), then off, on,
# off in the Chaos 0 fight (from field 7541 in fast mode)
LAG_WANT="1000:1;8200:0;8600:1;9000:0"
LAG_FIELDS=9400
LAG_FROM=500 # armed before field 500, as the play app arms it when the player turns the row On; the replay arms at 0
# the recording's last state line and its lag pictures (lag-replay): a change that moves the lag pictures' state fails
LAG_REPLAY_LAST=${LAG_REPLAY_LAST:-"state 9399 99737448 8AE23A6E EA3A075E pc 8C051794 ta 3F2E2D51 ex 88D05BB3"}
LAG_REPLAY_STEPS=${LAG_REPLAY_STEPS:-358}
# lag-clock: the places, the pictures' pattern (every order of five) until LAG_CLOCK_SIM_FROM, then the account at a
# console's speed (SA_LAGSTEP_SIM). The last state line and the lag pictures are the reference
LAG_CLOCK_SCRIPT="3000:warp 4,0;6000:warp 6,2"
LAG_CLOCK_PATTERN="00000100011001010011101011011111"
LAG_CLOCK_SIM_FROM=6000
LAG_CLOCK_SIM=${LAG_CLOCK_SIM:-100}
LAG_CLOCK_LAST=${LAG_CLOCK_LAST:-"state 9399 6305978F 5FABA52A 4F7389DC pc 8C0517FA ta E4509059 ex 7BDD8B33"}
LAG_CLOCK_STEPS=${LAG_CLOCK_STEPS:-999}
# and the places with a pace of their own, by the warp bot, with Sand Hill (38) between them as the control
LAG_CLOCK_BOT="0:36,0@200;37,0@200;35,0@200;38,0@200;39,0@200;40,0@200;41,0@200"
LAG_CLOCK_BOT_FIELDS=9000
LAG_CLOCK_DEMO_FIELDS=17500 # the title's first demonstration ends before field 17,500
WARP_SCRIPT="1100:char 3;12000:warp 5,2;16000:warp 7,1;20000:warp 16,0;24000:warp 26,1"
WARP_SCRIPT_REPLAY=${WARP_SCRIPT_REPLAY:-"replay: OK, 21 of 21 checkpoints match, 18 pokes (0 bad), 4 arrivals (0 bad)"}
# warp-as: warps as Big (Twinkle Park), back as Sonic (Emerald Coast), as Knuckles (Casinopolis); and no card
WARP_AS_SCRIPT="1400:warp 3,1,7;9400:warp 1,0,0;11000:warp 9,0,3"
WARP_AS_FIELDS=14500
WARP_AS_NOCARD="4000:warp 3,2,5"
WARP_AS_NOCARD_FIELDS=9000
# warp-as's death case: to Chaos 0, then a warp whose request falls in the game frame before Sonic's death there
WARP_DEATH_SCRIPT="3000:warp 15,0;8448:warp 1,0"
WARP_DEATH_FIELDS=9440
# warp-as's movie case: as Knuckles from Sonic's story, his opening movie ended by the drive (and the rule off)
WARP_MOVIE_SCRIPT="1400:warp 9,0,3"
WARP_MOVIE_FIELDS=10600
CHAIN="0:s@300;8,2@600;5,0@300;26,1@300"
# trifar: as Sonic in Sky Deck act 3, Windy Valley act 2 and Final Egg act 2, as Gamma in Final Egg act 3 and Windy
# Valley act 1
TRIFAR_BOTS="sonic|0:6,2@1500;2,1@1500;10,1@1500 gamma|6:10,2@1500;2,0@1500"
# hidden: as Sonic in Speed Highway act 3, Windy Valley acts 2 and 1, Final Egg act 2, Lost World act 1, Emerald Coast
# act 2 and Station Square, as Gamma in Final Egg act 3 and Windy Valley act 1
HIDDEN_BOTS="sonic|0:4,2@1200;2,1@1200;2,0@600;10,1@1200;7,0@600;1,1@600;26,1@500 gamma|6:10,2@1200;2,0@1200"
# objfar: Windy Valley act 3, Ice Cap, Casinopolis and Sky Deck as Tails; Emerald Coast act 1 into act 2, Windy Valley,
# Speed Highway act 3 and Red Mountain as Sonic
OBJFAR_BOTS="tails|2:2,2@1200;8,2@1200;9,0@600;6,0@1200 sonic|0:1,0@1500;2,1@900;4,2@900;5,0@900"
# tails-once: as Tails in Windy Valley act 3, Chaos 4, Emerald Coast act 1 (water), Sand Hill (the board) and the Mystic
# Ruins; and Sonic with him following in Speed Highway act 3 and Windy Valley act 2
TAILS_BOTS="acts|2:2,2@1200;17,0@1200;1,0@600;38,0@600;33,0@400 follows|0:4,2@900;2,1@900"
# and as Tails with the apps' other rules on in both runs, in the 50 Hz mode
TAILS_BOTS="$TAILS_BOTS all|2:2,2@2000;17,0@1500|SA_VIDEO=50,SA_BOT_SEED=39,SA_TRIFAR=1,SA_OBJFAR=1,SA_HIDDEN=1,SA_OFFSCREEN=7,SA_UNSEEN=1,SA_WATER=31"
# water: the fourth Chaos as Tails, then Windy Valley act 3 (he flies there too), as Sonic, then Speed Highway act 2, and as
# Knuckles; Hot Shelter as Gamma, Amy and Big: a sheet moves there too, routines of the game read its records, and an object of
# Big's keeps registers that nobody set
WATER_BOTS="tails|2:17,0@1500;2,2@600 sonic|0:17,0@1500;4,1@600 knuckles|3:17,0@900;17,0@600 gamma|6:12,2@900 amy|5:12,0@900 big|7:12,0@900"
# pairs-forge: Sky Deck act 3, Speed Highway act 3, Windy Valley act 2 and Final Egg act 2
PAIRS_BOT="0:6,2@600;4,2@600;2,1@600;10,1@600"

mkdir -p "$OUTDIR" || exit 64
OUTDIR=$(cd "$OUTDIR" && pwd)
[ -z "$REF" ] || REF=$(cd "$REF" && pwd) || exit 64
sa_content
GDI=${GDI:-${SA_GDI:-}}
[ -n "$GDI" ] || sa_require SA_GDI "the Dreamcast disc image, the .gdi file"
[ -n "$CONTENT" ] && [ -d "$CONTENT" ] || { echo "gates.sh: no content folder (set SA_CONTENT in tools/local.env, or CONTENT)" >&2; exit 64; }
[ -f "$GDI" ] || { echo "gates.sh: no disc image $GDI (set GDI)" >&2; exit 64; }
CONTENT_W=$(cygpath -m "$CONTENT")
GDI_W=$(cygpath -m "$GDI")
# The lines above hold for the PC installer's snapshot, on which the maintainer's references and recordings were made.
# The image made from the disc (tools/setup.sh, the app's first start) differs from it in 138 bytes the game never
# reads (four of them last into play), so it gives the same lines but for the RAM column (docs/TESTING.md,
# "Reference lines on your machine"). With that image in the content folder the gates that need no recording expect
# its own last lines, measured on the PC; a line the caller set still wins, and any other image keeps the table above
# (set your own lines).
IMAGE=$(python -I "$(cygpath -m "$REPO/tools/disc/checkdisc.py")" --kind "$CONTENT_W" 2>/dev/null)
if [ "$IMAGE" = prepared ]; then
    for kv in \
        "G5600_LAST=state 5599 27B7891B D9431BE1 478134D9 pc 8C65510C ta 614D5E70 ex AB4DFBEC" \
        "G5600_FPS60_LAST=state 5599 F3DCB29D D6F50F47 E3E5ED03 pc 8C654FE0 ta 7B2C38FA ex 24DAB09D" \
        "G5600_FAST_LAST=$FIRST_START_LAST" \
        "G5600_50_LAST=state 5599 EE19DFC8 75CDB158 6081B548 pc 8C051794 ta F1E35006 ex 0F7467C5" \
        "G5600_FAST_50_LAST=state 5599 CC7A5BD3 7779A85D 00172751 pc 8C051794 ta 2FD6F06B ex 9865BA3D" \
        "WARP_SCRIPT_50_LAST=state 27999 93E15801 D0455D8F 61FCE224 pc 8C051794 ta 55343B88 ex 421C735C" \
        "LAG_REPLAY_LAST=state 9399 99737448 74B5287E EA3A075E pc 8C051794 ta 3F2E2D51 ex 88D05BB3" \
        "G5600_LAST_OLD=state 5599 02255704 2FD358AC B63DA59D pc 8C65510C ta 45AA7EEC ex 587D9E50" \
        "G5600_FPS60_LAST_OLD=state 5599 348B36C5 5A4703B6 33ABC203 pc 8C654FE0 ta DD0846FB ex 2C7F2F69" \
        "G5600_FAST_LAST_OLD=$FIRST_START_LAST_OLD" \
        "G5600_50_LAST_OLD=state 5599 EC6374AC 5CD6CEBB BED1E604 pc 8C051794 ta A6D4E58A ex E811BB8B" \
        "G5600_FAST_50_LAST_OLD=state 5599 E6477DC9 3884E46A 896D3029 pc 8C051794 ta CAB2DCD1 ex 77934DB1" \
        "WARP_SCRIPT_50_LAST_OLD=state 27999 9444C98F 2F633194 949A94E3 pc 8C051794 ta 22E16ED5 ex ED17627C" \
        "LAG_REPLAY_LAST_OLD=state 9399 F4C63905 7A0E6D0F E61A109A pc 8C051794 ta 98EAABB2 ex 633B8E26"; do
        case "$LAST_SET" in *" ${kv%%=*} "*) ;; *) eval "${kv%%=*}=\${kv#*=}" ;; esac
    done
    echo "gates: the content folder holds the image prepared from the disc: its own expected last lines" \
         "(the replays of the maintainer's recordings need the installer's snapshot)" >&2
fi

build() { # build EXE [cflags]: tools/run_host.sh --build-only
    echo "gates: building $1${2:+ with $2}" >&2
    OUT=$1 EXTRA_CFLAGS="$EXTRA_CFLAGS${2:+ $2}" sh "$REPO/tools/run_host.sh" --build-only > "$1.build.txt" 2>&1 ||
        { cat "$1.build.txt" >&2; return 1; }
    # a tree without generated tables builds a RECOMP_EMPTY runner: every "recompiled" run is the interpreter
    if grep -q RECOMP_EMPTY "$1.build.txt"; then
        grep RECOMP_EMPTY "$1.build.txt" >&2
        if [ "$GATES_ALLOW_EMPTY" = 1 ]; then
            echo "gates: GATES_ALLOW_EMPTY=1: going on with a runner without recompiled blocks" >&2
        else
            echo "gates: refusing a runner without recompiled blocks (generate source/recomp first," \
                 "docs/design/threaded-tier.md; GATES_ALLOW_EMPTY=1 accepts it)" >&2
            return 1
        fi
    fi
}
if [ -z "$EXE" ]; then
    EXE=$OUTDIR/sarecomp-host.exe
    build "$EXE" || exit 64
fi
[ -f "$EXE" ] || { echo "gates.sh: no runner $EXE" >&2; exit 64; }
EXE=$(cd "$(dirname "$EXE")" && pwd)/$(basename "$EXE")

# which hash the runner's state lines have (see --both), and the expected lines and reference files that go with it
LINE_NEW='statelog: hash 3' # core/hw/statehash.h SH_LINE
new_hash() { grep -aqs "$LINE_NEW" "$1"; } # a runner, a run's out.txt, a reference file
for f in "$EXE" "$SI" "$SI_FAST"; do # one with a number of its own (a trial of the hash) can be judged by nothing here
    ! grep -aqs 'statelog: hash [0-9]' "$f" || new_hash "$f" ||
        { echo "gates.sh: $f has state lines of a hash this script does not know ($(grep -aom1 'statelog: hash [0-9]*' "$f"), not $LINE_NEW)" >&2; exit 64; }
done
if new_hash "$EXE"; then
    HASH=new
    [ -z "$REF" ] || [ -n "$BOTH" ] || for f in "$REF"/*/*/out.txt "$REF"/*/*/*/out.txt; do
        [ ! -s "$f" ] || new_hash "$f" || BOTH=1
    done
else
    HASH=old
    [ -z "$BOTH" ] || { echo "gates.sh: --both: this runner knows only the older hash" >&2; exit 64; }
    for v in $LAST_VARS; do
        case "$LAST_SET" in *" $v "*) ;; *) eval "$v=\$${v}_OLD" ;; esac
    done
    ! new_hash "$SI" || SI=${SI%.txt}_old_hash.txt
    ! new_hash "$SI_FAST" || SI_FAST=${SI_FAST%.txt}_old_hash.txt
    echo "gates: a runner whose state lines have the older hash: the older expected lines" >&2
fi
# by_old GATE: no line of the new hash is written down for this gate
by_old() {
    local v=${1^^}
    v=${v//-/_}_LAST
    case $1 in replay-pf) v=PF_LAST ;; scene-skip) v=G5600_LAST ;; esac
    [ $HASH = new ] && [ -n "${!v+x}" ] && [ -z "${!v}" ]
}
# lines_for FILE: the SA_STATELOG a run needs to be compared with the reference lines in FILE
lines_for() { if [ $HASH = new ] && [ -s "$1" ] && ! new_hash "$1"; then echo SA_STATELOG=both; else echo SA_STATELOG=1; fi; }
# si_same RUN FILE COPY: the run's state lines equal the reference lines in FILE, by FILE's hash
si_same() {
    grep '^state ' "$2" > "$3"
    [ ${#WITH[@]} = 0 ] || return 0 # (--with: another hash of main RAM)
    if [ $HASH = new ] && ! new_hash "$2"; then
        same "$1/old.txt" "$3" || return 1
        case $1 in */fast-probe/*) return 0 ;; esac
        echo "gates: $2 holds lines of the older hash, which does not see two floats' signs that change in all engines;" \
             "when this gate is OK, ${1#$OUTDIR/}/out.txt can take its place (the older one beside it as" \
             "$(basename "${2%.txt}")_old_hash.txt)" >&2
    else same "$1/state.txt" "$3"; fi
}
# last_is RUN VAR: the run's last state line is $VAR; when its lines came by the older hash too (--both, or no $VAR
# written down), that one is $VAR_OLD
last_is() {
    local o=${2}_OLD
    [ ${#WITH[@]} = 0 ] || return 0
    [ -s "$1/old.txt" ] || { [ -n "${!2}" ] && [ "$(last_state "$1")" = "${!2}" ]; return; }
    [ "$(tail -1 "$1/old.txt")" = "${!o}" ] && { [ -z "${!2}" ] || [ "$(last_state "$1")" = "${!2}" ]; }
}
last_was() { echo "last line '$(last_state "$1")'$([ ! -s "$1/old.txt" ] || echo " and by the older hash '$(tail -1 "$1/old.txt")'")"; }

HELD=
lock_take() {
    local l # (the gates have an l of their own)
    [ -n "$GATE_LOCKS" ] || return 0
    while :; do
        for l in $GATE_LOCKS; do
            mkdir -p "$(dirname "$l")"
            if mkdir "$l" 2>/dev/null; then HELD=$l; return 0; fi
        done
        sleep 10
    done
}
lock_give() { [ -z "$HELD" ] || rmdir "$HELD" 2>/dev/null; HELD=; }
trap 'lock_give' EXIT
trap 'lock_give; kill $(jobs -p) 2>/dev/null; exit 130' INT TERM

# run DIR FRAMES [VAR=value ...]: the runner EXE (or $RUN_EXE) on the content folder (or $RUN_CONTENT) in DIR, emptied
# first, with only the given SA_ switches; its output in DIR/out.txt, its exit code in DIR/rc, its state lines in
# DIR/state.txt. When it returns, this run and every one before it have ended.
# side (the same words): a run whose results nothing reads before the next run or ended: with --jobs 2 or more it goes
# on beside what follows
run() { side "$@"; ended; }
SIDE=() # the folders of the runs whose verdicts (game gone, hung driver, no recompiled blocks) are not taken in yet
side() {
    if [ "$JOBS" = 1 ]; then run1 "$@"
    else
        while [ "$(jobs -rp | wc -l)" -ge "$JOBS" ]; do wait -n; done
        run1 "$@" &
    fi
    SIDE+=("$1")
}
ended() {
    local d
    wait
    for d in "${SIDE[@]}"; do
        EMPTY=$EMPTY$(cat "$d/empty" 2>/dev/null)
        HUNG=$HUNG$(cat "$d/hung" 2>/dev/null)
        GONE=$GONE$(cat "$d/gone" 2>/dev/null)
        [ -f "$d/rc" ] || CUT="$CUT ${d#$OUTDIR/}"
    done
    SIDE=()
}
run1() {
    local d=$1 n=$2 v clean=()
    shift 2
    rm -rf "$d"
    mkdir -p "$d"
    for v in $(compgen -e); do case $v in SA_*) clean+=(-u "$v") ;; esac; done
    v=${d#$OUTDIR/}
    if [ -n "$BOTH" ] || by_old "${v%%/*}"; then set -- "${@/#SA_STATELOG=1/SA_STATELOG=both}"; fi
    lock_take
    local t0=$SECONDS
    (cd "$d" && env "${clean[@]}" "${WITH[@]}" "$@" "${RUN_EXE:-$EXE}" "${RUN_CONTENT:-$CONTENT_W}" "$GDI_W" "$n" > out.txt 2>&1)
    local rc=$?
    lock_give
    if [ ${#WITH[@]} = 0 ]; then grep '^state ' "$d/out.txt" > "$d/state.txt"
    else sed -n 's/^\(state [0-9]* \)[0-9A-F]* \(.*\) ta [0-9A-F]* /\1- \2 ta - /p' "$d/out.txt" > "$d/state.txt"; fi
    ! grep -q '^oldstate ' "$d/out.txt" || sed -n 's/^oldstate /state /p' "$d/out.txt" > "$d/old.txt"
    echo "$rc" > "$d/rc"
    echo "  ${d#$OUTDIR/}: exit $rc, $(wc -l < "$d/state.txt") state lines, $((SECONDS - t0)) s" >&2
    # a recompiled run needs a runner with recompiled blocks ('run: ... recomp blocks N', N > 0): with a
    # RECOMP_EMPTY runner (--exe, or GATES_ALLOW_EMPTY=1) it is the interpreter and proves nothing
    case " $* " in *" SA_NO_RECOMP=1 "*) ;; *)
        local nb
        nb=$(grep -m1 -o 'recomp blocks [0-9]*' "$d/out.txt" | grep -o '[0-9]*$')
        [ "${nb:-0}" -gt 0 ] || echo -n " ${d#$OUTDIR/}(${nb:-no run: line})" > "$d/empty" ;;
    esac
    # a hung sound driver in any run (docs/design/sound.md "The ARM7's address space"): two 60-field reports in a row
    # with HUNG_ARM or more ARM7 instructions after field 1,500 (a level load gives one such report, a driver stuck in
    # a loop runs its whole budget, 128 instructions a sample, every report)
    local hung
    hung=$(awk -v max=$HUNG_ARM '
        /^frame [0-9]+:/ { f = $2 + 0 }
        /^  aica: arm / { i = $3 + 0
            if (pi && f > 1500 && i - pi >= max) { if (++row >= 2 && !at) at = f } else row = 0
            pi = i }
        END { if (at) print at }' "$d/out.txt")
    [ -z "$hung" ] || echo -n " ${d#$OUTDIR/}(from field about $hung)" > "$d/hung"
    # a game that went where the 3DS would end it, in any run (core/sh4.h cpu_lost_field, core/hw/mem.h mem_pad_check):
    # here the run only says so and goes on, with exit code 0, both engines alike. A run that came to its end must have
    # the line of the totals: without it (another wording) this would see nothing
    local gone
    gone=$(grep -am1 "$GONE_LINES" "$d/out.txt" | tr -d '\r' | sed 's/;* the 3DS would.*//' | cut -c1-120)
    [ -n "$gone" ] || ! grep -aq '^run: .* recomp blocks ' "$d/out.txt" || grep -aq '^cpu: lost fields 0, ' "$d/out.txt" ||
        gone="no line 'cpu: lost fields' at its end"
    [ -z "$gone" ] || echo -n " ${d#$OUTDIR/}($gone)" > "$d/gone"
}
HUNG_ARM=4000000
GONE_LINES='^cpu: frame [0-9]*: lost: \|^cpu: lost fields [1-9]\|^cpu: lost fields 0, .* RAM [1-9]\|^mem: frame [0-9]*: a guest store reached the pad'
rc_of() { cat "$1/rc" 2>/dev/null || echo "?"; }
last_state() { tail -1 "$1/state.txt"; }
FAILS=0
HUNG= # the current gate's runs with a hung sound driver (run)
GONE= # the current gate's runs whose game the 3DS would have ended (run)
EMPTY= # the current gate's recompiled runs without recompiled blocks (run)
CUT=   # the current gate's runs that ended without an exit code (ended)
ok() {
    if [ -n "$CUT" ]; then fail "${1%%:*}: cut off:$CUT"; return; fi
    if [ -n "$GONE" ]; then fail "${1%%:*}: its own checks pass"; return; fi # (fail says the rest)
    if [ -n "$HUNG" ]; then
        fail "${1%%:*}: the sound driver hung (two reports in a row of $HUNG_ARM or more ARM7 instructions):$HUNG"
        return
    fi
    if [ -n "$EMPTY" ] && [ "$GATES_ALLOW_EMPTY" != 1 ]; then
        fail "${1%%:*}: recompiled runs without recompiled blocks:$EMPTY (a RECOMP_EMPTY runner;" \
             "GATES_ALLOW_EMPTY=1 accepts it)"
        return
    fi
    echo "OK   $*${EMPTY:+ (GATES_ALLOW_EMPTY: no recompiled blocks in$EMPTY)}$([ ${#WITH[@]} = 0 ] || with_said "${1%%:*}")"
    EMPTY=
}
# with_said GATE: --with's switches, and what the runs' last lines say of them
with_said() {
    echo -n " | with ${WITH[*]}: compared without the CPU's hash and the TA's bytes, not with written lines;" \
        "$(find "$OUTDIR/$1" -name out.txt -exec grep -ahoE '^fast: [a-z_]+: [1-9][0-9]* [a-z ]+' {} + | tr -d '\r' |
            awk '{ k = $2; n[k]++; s[k] += $3; $1 = $2 = $3 = ""; w[k] = $0 } END { for (k in n) printf "%s %d runs, %d%s; ", k, n[k], s[k], w[k] }')"
}
fail() { echo "FAIL $*${GONE:+; the 3DS would have ended the game:$GONE}"; FAILS=$((FAILS + 1)); EMPTY=; HUNG=; GONE=; CUT=; }
SKIPS=0   # gates skipped: a private input is missing
PARTIAL=0 # gates checked without their reference file (g5600, g5600-fast)
skip() { echo "SKIP $*"; SKIPS=$((SKIPS + 1)); EMPTY=; HUNG=; GONE=; CUT=; }
# partial MSG: the OK line of a gate checked without its reference file, counted (exit 2 when nothing failed)
partial() {
    local f0=$FAILS
    ok "$*"
    [ $FAILS -ne $f0 ] || PARTIAL=$((PARTIAL + 1))
}
# need GATE FILE...: true when every file is there; else one SKIP line naming the missing ones
need() {
    local gate=$1 f miss= n=0
    shift
    for f in "$@"; do [ -s "$f" ] || { miss="$miss $f"; n=$((n + 1)); }; done
    [ $n = 0 ] && return 0
    if [ $n = 1 ]; then skip "$gate: needs the maintainer's recording$miss"
    else skip "$gate: needs the maintainer's recordings$miss"; fi
    return 1
}
# same A B: the two files are identical (missing or empty counts as different)
same() { [ -s "$1" ] && [ -s "$2" ] && cmp -s "$1" "$2"; }
# lines_same RUN RUN: the state lines of two runs are the same, by every hash that both printed
lines_same() {
    same "$1/state.txt" "$2/state.txt" || return 1
    [ ! -s "$1/old.txt" ] || [ ! -s "$2/old.txt" ] || same "$1/old.txt" "$2/old.txt"
}
# ref_same FILE (relative to the work folder): equal to the reference's, or no --ref
ref_same() {
    local a=$OUTDIR/$1 b=$REF/$1
    [ -n "$REF" ] || return 0
    case $1 in */state.txt) # by the reference's hash; a reference of the new hash and an older runner cannot be compared
        if [ $HASH = new ] && ! new_hash "${b%state.txt}out.txt"; then a=${a%state.txt}old.txt
        else lines_same "${a%/state.txt}" "${b%/state.txt}"; return; fi ;;
    esac
    same "$a" "$b"
}
replay_line() { grep -m1 '^replay: \(OK\|FAILED\)' "$1/out.txt"; }

gate_g5600() {
    local g=$OUTDIR/g5600 e=(SA_RTC_BASE=2400000000 SA_PRESS_START40=1 SA_NO_RENDER=1 SA_STATELOG=1)
    side "$g/interp" 5600 "${e[@]}" SA_NO_RECOMP=1 $(lines_for "$SI")
    side "$g/recomp" 5600 "${e[@]}"
    run "$g/aica" 5600 "${e[@]}" SA_AICA_THREAD=1
    local why= nosi=
    [ "$(wc -l < "$g/interp/state.txt")" -eq 5600 ] || why="$why; interpreter $(wc -l < "$g/interp/state.txt") lines"
    lines_same "$g/interp" "$g/recomp" || why="$why; recompiled != interpreter"
    lines_same "$g/interp" "$g/aica" || why="$why; sound thread != interpreter"
    if [ -s "$SI" ]; then
        si_same "$g/interp" "$SI" "$g/si.txt" || why="$why; != $SI"
    else
        nosi=1 # without the reference lines: the engines and the last line only
    fi
    last_is "$g/interp" G5600_LAST || why="$why; $(last_was "$g/interp")"
    for k in interp recomp aica; do [ "$(rc_of "$g/$k")" = 0 ] || why="$why; $k exit $(rc_of "$g/$k")"; done
    if [ -n "$why" ]; then fail "g5600:${why#;}"
    elif [ -z "$nosi" ]; then ok "g5600: interpreter == recompiled == sound thread == si.txt (5,600 lines); $(last_state "$g/interp")"
    else partial "g5600: interpreter == recompiled == sound thread (5,600 lines); $(last_state "$g/interp"); not compared line by" \
                 "line: no $SI (the maintainer's reference lines; --si FILE)"
    fi
}

gate_g5600_fps60() {
    local g=$OUTDIR/g5600-fps60 e=(SA_RTC_BASE=2400000000 SA_PRESS_START40=1 SA_NO_RENDER=1 SA_STATELOG=1 SA_FPS60=1)
    side "$g/interp" 5600 "${e[@]}" SA_NO_RECOMP=1
    run "$g/recomp" 5600 "${e[@]}"
    local why=
    [ "$(wc -l < "$g/interp/state.txt")" -eq 5600 ] || why="$why; interpreter $(wc -l < "$g/interp/state.txt") lines"
    lines_same "$g/interp" "$g/recomp" || why="$why; recompiled != interpreter"
    for k in interp recomp; do grep '^fps60: field ' "$g/$k/out.txt" > "$g/$k/fps60.txt"; done
    same "$g/interp/fps60.txt" "$g/recomp/fps60.txt" || why="$why; fps60 switch lines differ (or none)"
    last_is "$g/interp" G5600_FPS60_LAST || why="$why; $(last_was "$g/interp")"
    for k in interp recomp; do [ "$(rc_of "$g/$k")" = 0 ] || why="$why; $k exit $(rc_of "$g/$k")"; done
    if [ -z "$why" ]; then
        ok "g5600-fps60: interpreter == recompiled (5,600 lines, $(grep -c ' cadence ' "$g/recomp/fps60.txt") switches); $(last_state "$g/interp")"
    else fail "g5600-fps60:${why#;}"; fi
}

gate_fps60_replay() {
    local g=$OUTDIR/fps60-replay why= rec=$OUTDIR/fps60-replay/record
    mkdir -p "$g"
    run "$rec" $FPS60_FIELDS SA_RTC_BASE=2400000000 SA_PRESS_START40=1 SA_NO_RENDER=1 SA_STATELOG=1 SA_FPS60=2 \
        SA_FPS60_WANT="$FPS60_WANT" SA_FRAMELOG=.
    local lw
    lw=$(cygpath -m "$rec/log.txt")
    side "$g/recomp" $FPS60_FIELDS SA_REPLAY="$lw" SA_STATELOG=1 SA_NO_RENDER=1
    run "$g/interp" $FPS60_FIELDS SA_REPLAY="$lw" SA_STATELOG=1 SA_NO_RENDER=1 SA_NO_RECOMP=1
    local nw ns n30
    nw=$(grep -c '^fps60: frame .* want ' "$rec/log.txt")
    ns=$(grep -c '^fps60: field .* cadence .* from ' "$rec/log.txt")
    n30=$(grep -c '^fps60: field .* cadence 2,2 from 1,1' "$rec/log.txt")
    [ "$nw" -ge 4 ] && [ "$n30" -ge 2 ] || why="$why; recording: $nw want lines, $n30 switches back to 30 (the script made too few)"
    for k in recomp interp; do
        local l
        l=$(replay_line "$g/$k")
        case $l in "replay: OK"*"fps60 switches (0 bad)"*) ;; *) why="$why; $k: ${l:-no verdict (exit $(rc_of "$g/$k"))}" ;; esac
        lines_same "$rec" "$g/$k" || why="$why; $k state lines != the recording's"
    done
    if [ -z "$why" ]; then ok "fps60-replay: mode 2, $nw wishes, $ns switches ($n30 back to 30); $(replay_line "$g/recomp" | sed 's/ \[.*//');" \
                          "state lines equal on both engines ($FPS60_FIELDS)"
    else fail "fps60-replay:${why#;}"; fi
}

gate_replay() {
    local g=$OUTDIR/replay why= res= name n want
    need replay "$TRACE/movie1_log.txt" "$TRACE/play3b_log.txt" "$TRACE/attract1_log.txt" || return
    for x in "movie1 15000" "play3b 31835" "attract1 78000"; do
        set -- $x
        name=$1 n=$2
        side "$g/$name" "$n" SA_REPLAY="$(cygpath -m "$TRACE/${name}_log.txt")" SA_NO_RENDER=1
    done
    ended
    for x in "movie1 5" "play3b 10" "attract1 26"; do
        set -- $x
        name=$1 want=$2
        local l
        l=$(replay_line "$g/$name")
        case $l in
        "replay: OK, $want of $want checkpoints match"*) res="$res, $name $want/$want" ;;
        *) why="$why; $name: ${l:-no verdict (exit $(rc_of "$g/$name"))}" ;;
        esac
        local card
        card=$(grep -m1 '^vmu: end' "$g/$name/out.txt" | grep -o 'hash [0-9A-F]*')
        [ -z "$card" ] || res="$res (card $card)"
    done
    if [ -z "$why" ]; then ok "replay:${res#,}"; else fail "replay:${why#;}"; fi
}

gate_replay_pf() {
    local g=$OUTDIR/replay-pf why= r
    need replay-pf "$TRACE/attract1_log.txt" || return
    r=SA_REPLAY="$(cygpath -m "$TRACE/attract1_log.txt")"
    side "$g/recomp" 78000 "$r" SA_NO_RENDER=1 SA_STATELOG=1
    run "$g/interp" 78000 "$r" SA_NO_RENDER=1 SA_STATELOG=1 SA_NO_RECOMP=1
    [ "$(wc -l < "$g/recomp/state.txt")" -eq 78000 ] || why="$why; $(wc -l < "$g/recomp/state.txt") lines"
    lines_same "$g/recomp" "$g/interp" || why="$why; recompiled != interpreter"
    last_is "$g/recomp" PF_LAST || why="$why; $(last_was "$g/recomp")"
    for k in recomp interp; do
        case $(replay_line "$g/$k") in "replay: OK, 26 of 26"*) ;; *) why="$why; $k: $(replay_line "$g/$k")" ;; esac
    done
    if [ -z "$why" ]; then ok "replay-pf: attract1 recompiled == interpreter on 78,000 lines; $(last_state "$g/recomp")"
    else fail "replay-pf:${why#;}"; fi
}

# bot_done RUN: the warp bot ran every target of its chain and then ended the run itself: "N of N targets run, 0 failed" and
# nothing behind it ("0 of 3 targets run, 0 failed (the run ended first)" is none)
bot_done() { tr -d '\r' < "$1/out.txt" | grep -q '^warpbot: summary: \([1-9][0-9]*\) of \1 targets run, 0 failed$'; }
bot_said() { grep -m1 -o '^warpbot: summary: .*' "$1/out.txt" | tr -d '\r' | sed 's/^warpbot: summary: //' | grep . || echo "no warpbot summary"; }
# the warpbot lines without the engine's own share figures
bot_lines() { grep '^warpbot:' "$1/out.txt" > "$1/warpbot.txt"; sed 's/; [0-9]* insns, recompiled .*//' "$1/warpbot.txt" > "$1/warpbot_common.txt"; }

gate_bot() {
    local g=$OUTDIR/bot why= res=
    local e=(SA_RTC_BASE=2400000000 SA_NO_RENDER=1 SA_STATELOG=1)
    for x in "k523 5,2,3" "b837 8,3,7" "chain $CHAIN"; do
        set -- $x
        local name=$1 w=$2
        side "$g/$name/recomp" 200000 "${e[@]}" SA_WARP="$w"
        run "$g/$name/interp" 200000 "${e[@]}" SA_WARP="$w" SA_NO_RECOMP=1
        bot_lines "$g/$name/recomp"
        bot_lines "$g/$name/interp"
        lines_same "$g/$name/recomp" "$g/$name/interp" || why="$why; $name: recompiled != interpreter"
        same "$g/$name/recomp/warpbot_common.txt" "$g/$name/interp/warpbot_common.txt" ||
            why="$why; $name: warpbot lines differ"
        for f in recomp interp; do
            bot_done "$g/$name/$f" || why="$why; $name $f: $(bot_said "$g/$name/$f")"
            [ "$(rc_of "$g/$name/$f")" = 0 ] || why="$why; $name $f: exit $(rc_of "$g/$name/$f")"
        done
        for f in recomp/state.txt interp/state.txt recomp/warpbot.txt interp/warpbot.txt; do
            ref_same "bot/$name/$f" || why="$why; $name/$f != reference"
        done
        res="$res, $w $(wc -l < "$g/$name/recomp/state.txt") frames"
    done
    if [ -z "$why" ]; then ok "bot:${res#,}${REF:+; equal to the reference}"; else fail "bot:${why#;}"; fi
}

gate_warp_script() {
    local g=$OUTDIR/warp-script why=
    mkdir -p "$g"
    local rec=$g/record
    run "$rec" 28000 SA_RTC_BASE=2400000000 SA_VMU=fresh SA_PRESS_START40=1 SA_WARP_SCRIPT="$WARP_SCRIPT" \
        SA_FRAMELOG=. SA_STATELOG=1 SA_NO_RENDER=1
    # the log's deterministic lines (not the build date, the host's timing)
    grep -E '^(rtc|video|vmu|input|hash|warp|poke):' "$rec/log.txt" > "$rec/log_det.txt" 2>/dev/null
    local lw
    lw=$(cygpath -m "$rec/log.txt")
    side "$g/recomp" 28000 SA_REPLAY="$lw" SA_WARP_SHADOW=1 SA_STATELOG=1 SA_NO_RENDER=1
    run "$g/interp" 28000 SA_REPLAY="$lw" SA_WARP_SHADOW=1 SA_STATELOG=1 SA_NO_RENDER=1 SA_NO_RECOMP=1
    for k in recomp interp; do
        local l s
        l=$(replay_line "$g/$k")
        s=$(grep -m1 '^shadow: \(OK\|MISMATCH\)' "$g/$k/out.txt")
        grep -E '^(replay|shadow): ' "$g/$k/out.txt" | grep -v '^replay: [0-9]' > "$g/$k/verdict.txt"
        case $l in "$WARP_SCRIPT_REPLAY ["*) ;; *) why="$why; $k: ${l:-no verdict (exit $(rc_of "$g/$k"))}" ;; esac
        case $s in "shadow: OK, "[1-9]*) ;; *) why="$why; $k: ${s:-no shadow verdict}" ;; esac
        lines_same "$rec" "$g/$k" || why="$why; $k state lines != the recording's"
    done
    [ "$(wc -l < "$rec/state.txt")" -eq 28000 ] || why="$why; recording: $(wc -l < "$rec/state.txt") state lines"
    for f in record/state.txt record/log_det.txt recomp/verdict.txt interp/verdict.txt; do
        ref_same "warp-script/$f" || why="$why; $f != reference"
    done
    if [ -z "$why" ]; then
        ok "warp-script: $(replay_line "$g/recomp" | sed 's/ \[.*//'); $(grep -m1 '^shadow: OK' "$g/recomp/out.txt");" \
           "state lines equal (28,000)${REF:+; equal to the reference}"
    else fail "warp-script:${why#;}"; fi
}

gate_warp_as() {
    local g=$OUTDIR/warp-as why= k
    mkdir -p "$g"
    local rec=$g/record
    run "$rec" $WARP_AS_FIELDS SA_FAST=1 SA_RTC_BASE=2400000000 SA_VMU=fresh SA_PRESS_START40=1 SA_WARP_UPGRADES=2 \
        SA_WARP_SCRIPT="$WARP_AS_SCRIPT" SA_FRAMELOG=. SA_STATELOG=1 SA_NO_RENDER=1
    local lw na
    lw=$(cygpath -m "$rec/log.txt")
    na=$(grep -cE '^warp: frame [0-9]+ req [0-9]+ arrived level ' "$rec/log.txt")
    [ "$na" -eq 3 ] || why="$why; $na arrivals in the recording (3 wanted)"
    [ "$(grep -c ' story_index$' "$rec/log.txt")" -eq 3 ] || why="$why; not 3 story_index pokes"
    grep -qE '^warp: .* (failed|cancelled|at the title|buttons back)' "$rec/log.txt" &&
        why="$why; $(grep -m1 -E '^warp: .* (failed|cancelled|at the title|buttons back)' "$rec/log.txt")"
    side "$g/recomp" $WARP_AS_FIELDS SA_REPLAY="$lw" SA_WARP_SHADOW=1 SA_STATELOG=1 SA_NO_RENDER=1
    run "$g/interp" $WARP_AS_FIELDS SA_REPLAY="$lw" SA_WARP_SHADOW=1 SA_STATELOG=1 SA_NO_RENDER=1 SA_NO_RECOMP=1
    for k in recomp interp; do
        local l s
        l=$(replay_line "$g/$k")
        s=$(grep -m1 '^shadow: \(OK\|MISMATCH\)' "$g/$k/out.txt")
        case $l in "replay: OK"*) case $l in *"not reached"*) why="$why; $k: $l" ;; esac ;;
                   *) why="$why; $k: ${l:-no verdict (exit $(rc_of "$g/$k"))}" ;; esac
        case $s in "shadow: OK, "[1-9]*) ;; *) why="$why; $k: ${s:-no shadow verdict}" ;; esac
        grep -q "^replay: a fast build's recording" "$g/$k/out.txt" || why="$why; $k: not replayed in fast mode"
        lines_same "$rec" "$g/$k" || why="$why; $k state lines != the recording's"
    done
    # no card, exact engine: the quit's last field starts the title's blocking load, so the first boundary in game
    # mode 0xA is inside it: no write there; the title runs and is left to the player
    local nc=$g/nocard
    run "$nc" $WARP_AS_NOCARD_FIELDS SA_RTC_BASE=2400000000 SA_VMU=none SA_PRESS_START40=1 SA_WARP_UPGRADES=2 \
        SA_WARP_SCRIPT="$WARP_AS_NOCARD" SA_FRAMELOG=. SA_NO_RENDER=1
    grep -q '^warp: .* waiting (the title loads: the game is inside a frame)' "$nc/log.txt" ||
        why="$why; no card: no 'the title loads' line"
    grep -q '^warp: .* at the title (the title runs' "$nc/log.txt" || why="$why; no card: not left at the title"
    grep -q ' story_start$' "$nc/log.txt" && why="$why; no card: game mode written"
    # a death in the game frame after a request (warp.c request_lost): Sonic at Chaos 0 with no input dies at field
    # 8480 in fast mode on a blank card, and the warp armed at 8448 requests at 8478: the death takes the exit request.
    # The life is lost as watching; the warp withdraws its writes, waits for the restart and arrives. Recorded, replayed
    # with the shadow check on both engines (a replay keeps the recording's fields)
    local dr=$g/death
    run "$dr" $WARP_DEATH_FIELDS SA_FAST=1 SA_RTC_BASE=2400000000 SA_VMU=fresh SA_PRESS_START40=1 SA_WARP_UPGRADES=2 \
        SA_WARP_SCRIPT="$WARP_DEATH_SCRIPT" SA_FRAMELOG=. SA_STATELOG=1 SA_NO_RENDER=1
    grep -q '^warp: frame 8480 req 2 the game took another exit first (the level state left free play: level state 6' \
        "$dr/log.txt" || why="$why; death: the death at 8480 did not take the request of 8478 (the death's field moved?)"
    grep -qE '^warp: frame [0-9]+ req 2 arrived level 1 act 0 ' "$dr/log.txt" || why="$why; death: no arrival after it"
    grep -qE '^warp: .* (failed|cancelled)' "$dr/log.txt" &&
        why="$why; death: $(grep -m1 -E '^warp: .* (failed|cancelled)' "$dr/log.txt")"
    lw=$(cygpath -m "$dr/log.txt")
    for k in recomp interp; do
        local x=
        [ $k = interp ] && x=SA_NO_RECOMP=1
        side "$g/death-$k" $WARP_DEATH_FIELDS SA_REPLAY="$lw" SA_WARP_SHADOW=1 SA_STATELOG=1 SA_NO_RENDER=1 $x
    done
    ended
    for k in recomp interp; do
        local l s
        l=$(replay_line "$g/death-$k")
        s=$(grep -m1 '^shadow: \(OK\|MISMATCH\)' "$g/death-$k/out.txt")
        case $l in "replay: OK"*) case $l in *"not reached"*) why="$why; death-$k: $l" ;; esac ;;
                   *) why="$why; death-$k: ${l:-no verdict (exit $(rc_of "$g/death-$k"))}" ;; esac
        case $s in "shadow: OK, "[1-9]*) ;; *) why="$why; death-$k: ${s:-no shadow verdict}" ;; esac
        lines_same "$dr" "$g/death-$k" || why="$why; death-$k state lines != the recording's"
    done
    # the drive ends a story movie of its opening (warp.c open_step, warp_set_movie_end): a warp as Knuckles from
    # Sonic's story with the scene skip live (SA_SKIP=1, as in the apps), against the same warp with the rule off
    # (SA_WARP_MOVIE_END=0): the movie stopped by the skip's own write after the drive's START, the arrival earlier;
    # the recording replayed with the shadow check on both engines
    local mv=$g/movie mo=$g/movie-off am ao
    side "$mv" $WARP_MOVIE_FIELDS SA_FAST=1 SA_RTC_BASE=2400000000 SA_VMU=fresh SA_PRESS_START40=1 SA_WARP_UPGRADES=2 \
        SA_SKIP=1 SA_WARP_SCRIPT="$WARP_MOVIE_SCRIPT" SA_FRAMELOG=. SA_STATELOG=1 SA_NO_RENDER=1
    run "$mo" $WARP_MOVIE_FIELDS SA_FAST=1 SA_RTC_BASE=2400000000 SA_VMU=fresh SA_PRESS_START40=1 SA_WARP_UPGRADES=2 \
        SA_SKIP=1 SA_WARP_MOVIE_END=0 SA_WARP_SCRIPT="$WARP_MOVIE_SCRIPT" SA_FRAMELOG=. SA_STATELOG=1 SA_NO_RENDER=1
    grep -q '^warp: frame 0 movie end on$' "$mv/log.txt" || why="$why; movie: no 'movie end on' line"
    grep -q "^warp: .* press START (the story's movie)" "$mv/log.txt" || why="$why; movie: the drive pressed no START"
    grep -qE '^skip: frame [0-9]+ movie$' "$mv/log.txt" || why="$why; movie: the skip did not stop the movie"
    grep -qE "^warp: .* press START \(the story's movie\)|^skip: frame [0-9]+ movie$|movie end" "$mo/log.txt" &&
        why="$why; movie-off: the rule acted while off"
    am=$(grep -m1 -oE '^warp: frame [0-9]+ req 1 arrived level 9 act 0 char 3 ' "$mv/log.txt" | grep -oE '[0-9]+' | head -1)
    ao=$(grep -m1 -oE '^warp: frame [0-9]+ req 1 arrived level 9 act 0 char 3 ' "$mo/log.txt" | grep -oE '[0-9]+' | head -1)
    if [ -z "$am" ] || [ -z "$ao" ]; then why="$why; movie: no arrival as Knuckles (on ${am:-?}, off ${ao:-?})"
    elif [ $((ao - am)) -lt 600 ]; then why="$why; movie: arrived at $am with the rule, $ao without (600 fields less wanted)"; fi
    grep -qE '^warp: .* (failed|cancelled|at the title|buttons back)' "$mv/log.txt" &&
        why="$why; movie: $(grep -m1 -E '^warp: .* (failed|cancelled|at the title|buttons back)' "$mv/log.txt")"
    lw=$(cygpath -m "$mv/log.txt")
    for k in recomp interp; do
        local x=
        [ $k = interp ] && x=SA_NO_RECOMP=1
        side "$g/movie-$k" $WARP_MOVIE_FIELDS SA_REPLAY="$lw" SA_WARP_SHADOW=1 SA_STATELOG=1 SA_NO_RENDER=1 $x
    done
    ended
    for k in recomp interp; do
        local l s
        l=$(replay_line "$g/movie-$k")
        s=$(grep -m1 '^shadow: \(OK\|MISMATCH\)' "$g/movie-$k/out.txt")
        case $l in "replay: OK"*) case $l in *"not reached"*) why="$why; movie-$k: $l" ;; esac ;;
                   *) why="$why; movie-$k: ${l:-no verdict (exit $(rc_of "$g/movie-$k"))}" ;; esac
        case $s in "shadow: OK, "[1-9]*) ;; *) why="$why; movie-$k: ${s:-no shadow verdict}" ;; esac
        lines_same "$mv" "$g/movie-$k" || why="$why; movie-$k state lines != the recording's"
    done
    if [ -z "$why" ]; then
        ok "warp-as: 3 arrivals (Big, Sonic, Knuckles) in fast mode;" \
           "$(replay_line "$g/recomp" | sed 's/ \[.*//'); $(grep -m1 '^shadow: OK' "$g/recomp/out.txt");" \
           "state lines equal; no card: no write inside the title's load, the title left to the player;" \
           "a death after the request: withdrawn, armed again, arrived ($(replay_line "$g/death-recomp" | sed 's/ \[.*//'));" \
           "Knuckles' opening movie ended by the drive: arrived at $am, $ao without ($(replay_line "$g/movie-recomp" | sed 's/ \[.*//'))"
    else fail "warp-as:${why#;}"; fi
}

# section-order: the characters' ways through their stages, by the game's own doors ("a" after a town) and gates ("a" in a
# stage), against the section numbers a player reads (core/game/warp_targets.c). The places are gates in the stages' code
# and entries of the disc's SET lists. Not walked: Windy Valley 1 to 2 and Sky Deck (a whirlwind that takes seconds, cannons
# to break), Casinopolis back into its hall. NAME|CHARACTER|FIELDS (at most; the list's end ends a session)|PLACES
SECTION_ORDER_SESSIONS=("amy|5|8000|26,5;a3,1:855.3,50,1767.8;a3,2:80,0,-300;a3,1:350,100,550;w12,0;a12,1:2126.1,45,-673.4;w10,0"
    "casino|0|10000|26,1;a9,0:-644,0,880;a9,2:314.8,-190,136.7;a9,1:137,-60,64;w9,0;a9,3:-132.7,-190,314.5;a9,1:-430,-300,100"
    "sonic|0|14000|26,5;a3,0:855.3,50,1767.8;a3,1:-6550,-6720,23320;w1,0;a1,1:5746,406,655;w2,1;a2,2:-25,2260,40;w4,0;a4,1:4002,-1500,4750;a4,2:290,-19185,0;w5,0;a5,1:-3667,5,-2319;w7,0;a7,1:6111,-2445,1333;a7,2:6441,-2421,1162;w8,0;a8,1:1082,336,356;a8,2:481,366,-202;w10,0;a10,1:978.2,342,-472.4;a10,2:1058.8,-1850,-853.2"
    "tails|2|5000|26,1;a9,1:-644,0,880"
    "knuckles|3|6000|26,1;a9,0:-644,0,880;26,0;a4,2:270,2,234"
    "gamma|6|5000|26,4;a1,0:-585.8,0,2132.1"
    "big|7|6000|26,5;a3,1:855.3,50,1767.8;26,4;a1,2:-585.8,0,2132.1")
gate_section_order() {
    local g=$OUTDIR/section-order s name ch fields places l args=()
    for s in "${SECTION_ORDER_SESSIONS[@]}"; do
        IFS='|' read -r name ch fields places <<< "$s"
        args+=("$name=$places")
        side "$g/$name" $fields SA_FAST=1 SA_RTC_BASE=2400000000 SA_VMU=fresh SA_PRESS_START40=1 SA_WARP_UPGRADES=2 \
            SA_SKIP=1 SA_SKIP_AUTO=30 SA_WARP_SCRIPT="1100:char $ch" SA_TEST_GO="$places" SA_FRAMELOG=. SA_NO_RENDER=1 \
            SA_PROGRESS_LOG=progress.txt
    done
    ended
    l=$(python -I "$(cygpath -m "$REPO/tools/reports/section_order.py")" "$(cygpath -m "$g")" "${args[@]}" 2>&1 | tail -1)
    case $l in "OK   "*) ok "${l#OK   }" ;; *) fail "${l#FAIL }" ;; esac
}

# start-inside: the Menu's rows that begin at a place inside an act (core/game/warp_targets.h WarpPlace), and the act's own
# start before and after them; once by the Menu's own warp (m), the rest by a script's (w).
# NAME|CHARACTER|FIELDS (at most; the list's end ends a session)|LIVES REFILLED|PLACES
START_INSIDE_WOOD="r8,2:481,366,-202;r8,2:430,363,-110;r8,2:300,380,-60;r8,2:145,390,-38"
START_INSIDE_SESSIONS=("sonic|0|12000|1|w4,0;m8,2;k8,1;t8,1;w8,1;w8,2;$START_INSIDE_WOOD;k8,2;w8,2;q33,1"
    "over|0|9000|0|39,0;w8,2;o8,1;$START_INSIDE_WOOD;o8,1;w8,0;w8,2;26,1"
    "amy|5|12000|1|w3,17;k3,1;w3,1;a3,2:80,0,-300;a3,1:350,100,550;w3,1;w3,17;t3,1;w3,2;w3,17;q26,5;w3,17;a3,1:495,300,-370")
gate_start_inside() {
    local g=$OUTDIR/start-inside why= s name ch fields lives places k l lw args=()
    for s in "${START_INSIDE_SESSIONS[@]}"; do
        IFS='|' read -r name ch fields lives places <<< "$s"
        args+=("$name=$places")
        side "$g/$name" $fields SA_FAST=1 SA_RTC_BASE=2400000000 SA_VMU=fresh SA_PRESS_START40=1 SA_WARP_UPGRADES=2 \
            SA_WARP_LIVES=$lives SA_SKIP=1 SA_SKIP_AUTO=30 SA_WARP_SCRIPT="1100:char $ch" SA_TEST_GO="$places" \
            SA_GO_LOG=2 SA_FRAMELOG=. SA_STATELOG=1 SA_NO_RENDER=1 SA_PROGRESS_LOG=progress.txt
    done
    ended
    l=$(python -I "$(cygpath -m "$REPO/tools/reports/start_inside.py")" "$(cygpath -m "$g")" "${args[@]}" 2>&1 | tail -1)
    case $l in "OK   "*) ;; *) why="; ${l#FAIL start-inside: }" ;; esac
    for s in "${START_INSIDE_SESSIONS[@]}"; do
        name=${s%%|*}
        lw=$(cygpath -m "$g/$name/log.txt")
        fields=$(wc -l < "$g/$name/state.txt") # the session ended with its list
        side "$g/$name/recomp" $fields SA_REPLAY="$lw" SA_WARP_SHADOW=1 SA_STATELOG=1 SA_NO_RENDER=1
        side "$g/$name/interp" $fields SA_REPLAY="$lw" SA_WARP_SHADOW=1 SA_STATELOG=1 SA_NO_RENDER=1 SA_NO_RECOMP=1
    done
    ended
    for s in "${START_INSIDE_SESSIONS[@]}"; do
        name=${s%%|*}
        for k in recomp interp; do
            replay_line "$g/$name/$k" | grep -q '^replay: OK' ||
                why="$why; $name/$k: $(replay_line "$g/$name/$k") (exit $(rc_of "$g/$name/$k"))"
            grep -q '^shadow: OK, [1-9]' "$g/$name/$k/out.txt" ||
                why="$why; $name/$k: $(grep -m1 '^shadow: ' "$g/$name/$k/out.txt")"
            lines_same "$g/$name" "$g/$name/$k" || why="$why; $name/$k: state lines != the recording's"
        done
    done
    if [ -z "$why" ]; then ok "${l#OK   }; the ${#args[@]} recordings replayed: recompiled == interpreter, shadow OK"
    else fail "start-inside:${why#;}"; fi
}

# boss-rings: the setting "Reset rings at bosses" (core/game/warp.c boss_rings_step) at every boss of every story, by a
# level change as the story makes it ("s": by the story itself) and by a warp ("w"); in the first session
# Knuckles stays with Chaos 2, stands still, dies and starts again. NAME|CHARACTER|FIELDS (at most; the list's end ends a session)|PLACES
BOSS_RINGS_SESSIONS=("death|3|4000|16,0;s26,0"
    "sonic|0|30000|s15,0;17,0;18,0;20,0;22,0;19,0;w15,0;w17,0;w18,0;w20,0;w22,0;w19,0"
    "tails|2|15000|17,0;20,0;21,0;w17,0;w20,0;w21,0"
    "knuckles|3|15000|16,0;17,0;18,1;w16,0;w17,0;w18,1"
    "amy|5|10000|23,0;26,0;w23,0"
    "gamma|6|10000|24,0;25,0;w24,0;w25,0"
    "big|7|10000|18,0;26,0;w18,0")
gate_boss_rings() {
    local g=$OUTDIR/boss-rings why= s name ch fields places k l lw args=()
    for s in "${BOSS_RINGS_SESSIONS[@]}"; do
        IFS='|' read -r name ch fields places <<< "$s"
        args+=("$name=$places")
        local e=(SA_FAST=1 SA_RTC_BASE=2400000000 SA_VMU=fresh SA_PRESS_START40=1 SA_WARP_UPGRADES=2 SA_SKIP=1
                 SA_SKIP_AUTO=30 SA_WARP_SCRIPT="1100:char $ch" SA_TEST_GO="$places" SA_FRAMELOG=. SA_STATELOG=1
                 SA_NO_RENDER=1)
        side "$g/$name/on" $fields "${e[@]}" SA_TEST_RINGS=48 SA_WARP_BOSS_RINGS=1
        side "$g/$name/zero" $fields "${e[@]}" SA_TEST_RINGS=0
        run "$g/$name/keep" $fields "${e[@]}" SA_TEST_RINGS=48
        lw=$(cygpath -m "$g/$name/on/log.txt")
        fields=$(wc -l < "$g/$name/on/state.txt") # the session ended with its list
        side "$g/$name/recomp" $fields SA_REPLAY="$lw" SA_WARP_SHADOW=1 SA_STATELOG=1 SA_NO_RENDER=1
        run "$g/$name/interp" $fields SA_REPLAY="$lw" SA_WARP_SHADOW=1 SA_STATELOG=1 SA_NO_RENDER=1 SA_NO_RECOMP=1
        for k in recomp interp; do
            l=$(replay_line "$g/$name/$k")
            case $l in "replay: OK"*) case $l in *"not reached"*) why="$why; $name/$k: $l" ;; esac ;;
                       *) why="$why; $name/$k: ${l:-no verdict (exit $(rc_of "$g/$name/$k"))}" ;; esac
            l=$(grep -m1 '^shadow: \(OK\|MISMATCH\)' "$g/$name/$k/out.txt")
            case $l in "shadow: OK, "[1-9]*) ;; *) why="$why; $name/$k: ${l:-no shadow verdict}" ;; esac
            lines_same "$g/$name/on" "$g/$name/$k" || why="$why; $name/$k: state lines != the recording's"
        done
    done
    l=$(python -I "$(cygpath -m "$REPO/tools/reports/boss_rings_ab.py")" "$(cygpath -m "$g")" "${args[@]}" 2>&1 | tail -1)
    case $l in "OK   "*) ;; *) why="$why; ${l#FAIL boss-rings: }" ;; esac
    if [ -z "$why" ]; then ok "${l#OK   }; the ${#args[@]} recordings replayed: recompiled == interpreter, shadow OK"
    else fail "boss-rings:${why#;}"; fi
}

# proven-waits: the fast runtime's proven waits (core/fast/fast.c), off against on, and the unsafe control: Sonic's
# story, a warp as Tails to Casinopolis through the Station Square Chao garden, then back as Sonic through it again:
# the second garden entry of a session, whose entry save crawled 13.6 s on a console
PROVEN_SCRIPT="1100:char 0;1668:menu 9,1,2;3500:menu 9,0,0"
PROVEN_FIELDS=6500
PROVEN_UNSAFE_FIELDS=1200
gate_proven_waits() {
    local g=$OUTDIR/proven-waits l
    local e=(SA_FAST=1 SA_RTC_BASE=2400000000 SA_VMU=fresh SA_PRESS_START40=1 SA_WARP_LIVES=0 SA_WARP_UPGRADES=2
             SA_SKIP=1 SA_SKIP_AUTO=60 SA_WARP_SCRIPT="$PROVEN_SCRIPT" SA_FRAMELOG=. SA_STATELOG=1 SA_STATELOG_REGS=1
             SA_NO_RENDER=1 SA_FAST_YIELDS=1)
    side "$g/off" $PROVEN_FIELDS "${e[@]}" SA_FAST_PROVEN=0
    side "$g/on" $PROVEN_FIELDS "${e[@]}"
    run "$g/unsafe" $PROVEN_UNSAFE_FIELDS "${e[@]}" SA_FAST_PROVEN=unsafe
    l=$(python -I "$(cygpath -m "$REPO/tools/reports/proven_ab.py")" "$(cygpath -m "$g/off")" "$(cygpath -m "$g/on")" \
        "$(cygpath -m "$g/unsafe")" 2>&1 | tail -1)
    case $l in "OK   "*) ok "${l#OK   }" ;;
               "FAIL "*) fail "${l#FAIL }" ;;
               *) fail "proven-waits: no verdict (${l:-nothing}; exits $(rc_of "$g/off") $(rc_of "$g/on") $(rc_of "$g/unsafe"))" ;;
    esac
}

# stripjob: the model draw's strips made by the render job (core/video/ta.c "Strip records"), off against on: Sonic in
# Sky Deck act 3, Final Egg act 2 and Speed Highway act 3
STRIPJOB_CHAIN="0:6,2@900;10,1@900;4,2@900"
STRIPJOB_RECORDS=10000 # each run with stripjob must have made at least this many, and the check compared them
STRIPJOB_MIXED=1000    # and the run whose switches are mixed this many (strips in every other picture or so)
gate_stripjob() {
    local g=$OUTDIR/stripjob why= k c c0 r n l m
    local e=(SA_FAST=1 SA_RTC_BASE=2400000000 SA_VMU=fresh SA_WARP="$STRIPJOB_CHAIN" SA_BOT_LIVES=1 SA_STATELOG=1
             SA_NO_RENDER=1 SA_STRIPIDX=0)
    side "$g/off" 200000 "${e[@]}" SA_STRIPJOB=0 SA_PVRHASH=pictures.txt SA_STATELOG_REGS=1
    side "$g/on" 200000 "${e[@]}" SA_STRIPJOB=1 SA_PVRHASH=pictures.txt
    side "$g/both" 200000 "${e[@]}" SA_STRIPJOB=2 SA_TA_DEFER=1 SA_RJ_CHECK=1 SA_RJ_JFIRST=1
    side "$g/job-off" 200000 "${e[@]}" SA_STRIPJOB=0 SA_TA_DEFER=0 SA_RJ_CHECK=1 SA_RJ_ALONE=pictures.txt
    side "$g/job-on" 200000 "${e[@]}" SA_STRIPJOB=1 SA_TA_DEFER=1 SA_RJ_CHECK=2 SA_RJ_ALONE=pictures.txt
    run "$g/job-mixed" 200000 "${e[@]}" "${MIXED[@]}"
    for k in off on both job-off job-on job-mixed; do
        [ "$(rc_of "$g/$k")" = 0 ] || why="$why; $k: exit $(rc_of "$g/$k")"
        [ $k = job-mixed ] || lines_same "$g/off" "$g/$k" || why="$why; $k: state lines != off's"
        bot_done "$g/$k" || why="$why; $k: $(bot_said "$g/$k")"
    done
    why="$why$(mixed_differs "$g")"
    m=$(mixed_rows "$g")
    same "$g/off/pictures.txt" "$g/on/pictures.txt" || why="$why; the pictures on != off"
    same "$g/job-off/pictures.txt" "$g/job-on/pictures.txt" || why="$why; the job alone: the pictures on != off"
    same "$g/job-off/pictures.txt" "$g/job-mixed/pictures.txt" || why="$why; the job alone: the pictures mixed != off"
    n=$(wc -l < "$g/off/pictures.txt" 2>/dev/null)
    [ "$n" = "$(wc -l < "$g/job-on/pictures.txt" 2>/dev/null)" ] || why="$why; the job alone made another number of pictures"
    c=$(grep -m1 '^stripjob check: ' "$g/both/out.txt" | tr -d '\r')
    case $c in *": differences: vertices 0, polygon index 0, z range 0") ;; *) why="$why; both: ${c:-no check line}" ;; esac
    c=${c#stripjob check: }
    c=${c%% *}
    [ "${c:-0}" -ge $STRIPJOB_RECORDS ] || why="$why; both: ${c:-0} records compared, fewer than $STRIPJOB_RECORDS"
    for k in on job-on job-mixed; do # the mode did what it is for
        l=$(sed -n 's/^stripjob: mode [01]: .* in \([0-9]*\) records of .*/\1/p' "$g/$k/out.txt" | head -1)
        c0=$STRIPJOB_RECORDS; [ $k = job-mixed ] && c0=$STRIPJOB_MIXED
        [ "${l:-0}" -ge $c0 ] || why="$why; $k: ${l:-0} records made, fewer than $c0"
    done
    r=$(grep -m1 '^rjcheck: .* differ' "$g/both/out.txt" | tr -d '\r')
    case $r in *" compared, 0 differ") ;; *) why="$why; both: ${r:-no rjcheck line}" ;; esac
    for k in job-on job-mixed; do # every job but the last (which has no next render) began only when the next render came
        l=$(sed -n 's/^rjcheck: late: \([0-9]*\) of \([0-9]*\) jobs .*/\1 \2/p' "$g/$k/out.txt" | head -1)
        [ "$l" = "$((${n:-0} - 1)) $((${n:-0} - 1))" ] || why="$why; $k: the job was not late every time (${l:-no line} of ${n:-0})"
    done
    for k in job-off job-on job-mixed; do
        l=$(grep -m1 '^rjcheck: cleaning: ' "$g/$k/out.txt" | tr -d '\r')
        case $l in *", 0 made outside") ;; *) why="$why; $k: ${l:-no cleaning line}" ;; esac
    done
    if [ -z "$why" ]; then
        ok "stripjob: $n pictures equal on and off, at the STARTRENDER and made late by the job alone, there also with $m" \
           "switches mixed; $c records compared, 0 differences; ${r#rjcheck: }; state lines equal ($(wc -l < "$g/off/state.txt"))"
    else fail "stripjob:${why#;}"; fi
}

# The switches of the mixer's table (core/keymix.h), all on at the start and mixed, with the job alone and late
MIXED=(SA_KEYMIX=1 SA_STRIPJOB=1 SA_NJ_DRAW=15 SA_TRIFAR=1 SA_TA_DEFER=1 SA_RJ_CHECK=2 SA_RJ_ALONE=pictures.txt SA_STATELOG_REGS=1)
mixed_rows() { # GATE-DIR: how many switches its run job-mixed mixed
    grep -m1 '^keymix: pattern ' "$1/job-mixed/out.txt" | grep -o 'rows .*' | wc -w | awk '{print int(($1 - 1) / 2)}'
}
mixed_differs() { # GATE-DIR [SED]: how the game of its run job-mixed differs from off's (both with SA_STATELOG_REGS), and the
    # mixer's faults; SED: what else of a state line does not count
    local k m
    for k in off job-mixed; do # every column but the CPU's, whose hash has the instruction count in it
        sed -n "${2:+$2;}"'s/^\(state [0-9]* \)[0-9A-F]* /\1/p; /^regs /p' "$1/$k/out.txt" > "$1/$k/common.txt"
        [ "$(grep -c '^regs ' "$1/$k/common.txt")" -gt 1000 ] || printf '; %s: no register lines' $k
    done
    same "$1/off/common.txt" "$1/job-mixed/common.txt" || printf '; job-mixed: differs from off at %s' \
        "$(diff "$1/off/common.txt" "$1/job-mixed/common.txt" | grep -m1 -o '^[<>] [a-z]* [0-9]*')"
    m=$(mixed_rows "$1")
    [ "${m:-0}" -ge 16 ] || printf '; job-mixed: only %s switches mixed' "${m:-0}"
    grep -q '^keymix: OK: ' "$1/job-mixed/out.txt" ||
        printf '; job-mixed: %s' "$(grep -m1 '^keymix: FAULT' "$1/job-mixed/out.txt" || echo no verdict of the mixer)"
}

# stripidx: the opaque triangles drawn by index numbers from the arena (core/video/ta.h), off against on, in stripjob's acts
STRIPIDX_PICTURES=3000 # drawn by index in the run with the job alone, at least
STRIPIDX_MIXED=1000    # and in the run whose switches are mixed (in every other picture or so)
gate_stripidx() {
    local g=$OUTDIR/stripidx why= k c r n l m found=
    local e=(SA_FAST=1 SA_RTC_BASE=2400000000 SA_VMU=fresh SA_BOT_LIVES=1 SA_STATELOG=1 SA_NO_RENDER=1)
    local w=(SA_WARP="$STRIPJOB_CHAIN") j=(SA_TA_DEFER=1 SA_RJ_CHECK=2 SA_RJ_ALONE=pictures.txt)
    side "$g/off" 200000 "${e[@]}" "${w[@]}" SA_STRIPIDX=0 SA_PVRHASH=pictures.txt SA_STATELOG_REGS=1
    side "$g/on" 200000 "${e[@]}" "${w[@]}" SA_STRIPIDX=1 SA_PVRHASH=pictures.txt
    side "$g/both" 200000 "${e[@]}" "${w[@]}" SA_STRIPIDX=2 SA_TA_DEFER=1 SA_RJ_CHECK=1 SA_RJ_JFIRST=1
    side "$g/job-off" 200000 "${e[@]}" "${w[@]}" "${j[@]}" SA_STRIPIDX=0
    side "$g/job-on" 200000 "${e[@]}" "${w[@]}" "${j[@]}" SA_STRIPIDX=1
    run "$g/job-mixed" 200000 "${e[@]}" "${w[@]}" "${MIXED[@]}" SA_STRIPIDX=1
    for k in off on both job-off job-on job-mixed; do
        [ "$(rc_of "$g/$k")" = 0 ] || why="$why; $k: exit $(rc_of "$g/$k")"
        [ $k = job-mixed ] || lines_same "$g/off" "$g/$k" || why="$why; $k: state lines != off's"
        bot_done "$g/$k" || why="$why; $k: $(bot_said "$g/$k")"
    done
    why="$why$(mixed_differs "$g")"
    m=$(mixed_rows "$g")
    same "$g/off/pictures.txt" "$g/on/pictures.txt" || why="$why; the pictures on != off"
    # job, field, triangles, the picture as the GPU draws it, the capture (what the job built has other index numbers)
    for k in job-off job-on job-mixed; do cut -d' ' -f1-11 "$g/$k/pictures.txt" > "$g/$k/drawn.txt" 2>/dev/null; done
    same "$g/job-off/drawn.txt" "$g/job-on/drawn.txt" || why="$why; the job alone: the pictures on != off"
    same "$g/job-off/drawn.txt" "$g/job-mixed/drawn.txt" || why="$why; the job alone: the pictures mixed != off"
    n=$(wc -l < "$g/off/pictures.txt" 2>/dev/null)
    [ "$n" = "$(wc -l < "$g/job-on/drawn.txt" 2>/dev/null)" ] || why="$why; the job alone made another number of pictures"
    c=$(grep -m1 '^stripidx check: ' "$g/both/out.txt" | tr -d '\r')
    case $c in *": differences: vertices 0, polygon index 0, z range 0") ;; *) why="$why; both: ${c:-no check line}" ;; esac
    r=$(grep -m1 '^rjcheck: .* differ' "$g/both/out.txt" | tr -d '\r')
    case $r in *" compared, 0 differ") ;; *) why="$why; both: ${r:-no rjcheck line}" ;; esac
    for k in both job-on job-mixed; do
        l=$(stripidx_found "$g/$k")
        [ -z "$l" ] || why="$why; $k:$l"
    done
    l=$(grep -m1 '^rjcheck: cleaning: ' "$g/job-mixed/out.txt" | tr -d '\r') # its pictures as triangles, made by the job
    case $l in *", 0 made outside") ;; *) why="$why; job-mixed: ${l:-no cleaning line}" ;; esac
    c=$(by_index "$g/job-mixed")
    [ "${c:-0}" -ge $STRIPIDX_MIXED ] || why="$why; job-mixed: ${c:-0} pictures by index, fewer than $STRIPIDX_MIXED"
    l=$(by_index "$g/job-on")
    [ "${l:-0}" -ge $STRIPIDX_PICTURES ] || why="$why; job-on: ${l:-0} pictures by index, fewer than $STRIPIDX_PICTURES"
    # the planted faults: one act, shorter
    for k in index busy clean plain; do
        run "$g/plant-$k" 200000 "${e[@]}" SA_WARP="0:6,2@200" SA_TA_DEFER=1 SA_RJ_CHECK=2 SA_RJ_ALONE=pictures.txt \
            SA_STRIPIDX=1 SA_RJ_PLANT=$k
        [ -n "$(stripidx_found "$g/plant-$k")" ] && found="$found $k" || why="$why; planted fault '$k' not found"
    done
    if [ -z "$why" ]; then
        ok "stripidx: $n pictures equal on and off, at the STARTRENDER and drawn by the job alone, there also with $m switches" \
           "mixed; $l of them by index, equal to their triangles, all of it cleaned, nothing written over that is read; state" \
           "lines equal ($(wc -l < "$g/off/state.txt")); planted faults found (${found# })"
    else fail "stripidx:${why#;}"; fi
}
by_index() { sed -n 's/^rjcheck: by index: \([0-9]*\) pictures .*/\1/p' "$1/out.txt" | head -1; } # RUN: its pictures by index
stripidx_found() { # RUN: what the checks of pictures by index (host/rjcheck.c) found in it, nothing if all is well
    local a b
    a=$(grep -m1 '^rjcheck: by index: ' "$1/out.txt" | tr -d '\r')
    b=$(grep -m1 '^rjcheck: gpu: ' "$1/out.txt" | tr -d '\r')
    case $a in *", 0 differ; "*", 0 corners drawn that nobody cleaned") ;; *) echo " ${a:-no line of the pictures by index}" ;; esac
    case $b in *", 0 changed meanwhile; "*) ;; *) echo " ${b:-no line of the GPU}" ;; esac
}

# offscreen: what lies outside the picture not sent to the chip (core/natives/offscreen.h), off against on, in stripjob's acts
OFFSCREEN_MIN=1000     # models left out by the run "on", and cut triangles, at least
NO_TA='s/^\(state .*\) ta [0-9A-F]* /\1 /' # the state line without the column of the bytes sent to the TA
gate_offscreen() {
    local g=$OUTDIR/offscreen why= k l m n s
    local e=(SA_FAST=1 SA_RTC_BASE=2400000000 SA_VMU=fresh SA_BOT_LIVES=1 SA_STATELOG=1 SA_STATELOG_REGS=1 SA_NO_RENDER=1)
    local w=(SA_WARP="$STRIPJOB_CHAIN") j=(SA_TA_DEFER=1 SA_RJ_CHECK=2 SA_RJ_ALONE=pictures.txt SA_PVRHASH_IN=31.9)
    local h=(SA_PVRHASH=pictures.txt SA_PVRHASH_IN=31.9) c=(SA_WARP="0:6,2@200" SA_PVRHASH=pictures.txt SA_PVRHASH_IN=200)
    local u=(SA_WARP="0:7,2@3000") p
    side "$g/off" 200000 "${e[@]}" "${w[@]}" "${h[@]}"
    side "$g/on" 200000 "${e[@]}" "${w[@]}" "${h[@]}" SA_OFFSCREEN=7
    side "$g/job-off" 200000 "${e[@]}" "${w[@]}" "${j[@]}"
    side "$g/job-on" 200000 "${e[@]}" "${w[@]}" "${j[@]}" SA_OFFSCREEN=7
    side "$g/job-index" 200000 "${e[@]}" "${w[@]}" "${j[@]}" SA_OFFSCREEN=7 SA_STRIPIDX=1
    run "$g/job-mixed" 200000 "${e[@]}" "${w[@]}" "${MIXED[@]}" SA_PVRHASH_IN=31.9 SA_OFFSCREEN=7 SA_STRIPIDX=1
    side "$g/last-off" 200000 "${e[@]}" "${u[@]}" "${j[@]}"
    side "$g/last-on" 200000 "${e[@]}" "${u[@]}" "${j[@]}" SA_OFFSCREEN=7
    side "$g/wide-off" 200000 "${e[@]}" "${c[@]}"
    run "$g/wide-on" 200000 "${e[@]}" "${c[@]}" SA_OFFSCREEN=7
    # 3D above 15 px: the left and the right side 50 dots out, and what the narrow ones leave out must show in that measure
    local t=(SA_PVRHASH=pictures.txt SA_PVRHASH_IN=49.9x31.9)
    side "$g/strong-off" 200000 "${e[@]}" "${w[@]}" "${t[@]}"
    side "$g/strong-on" 200000 "${e[@]}" "${w[@]}" "${t[@]}" SA_OFFSCREEN=7 SA_OFFSCREEN_WIDE=1
    run "$g/strong-narrow" 200000 "${e[@]}" "${w[@]}" "${t[@]}" SA_OFFSCREEN=7
    for k in off on job-off job-on job-index job-mixed last-off last-on wide-off wide-on strong-off strong-on strong-narrow; do
        [ "$(rc_of "$g/$k")" = 0 ] || why="$why; $k: exit $(rc_of "$g/$k")"
        bot_done "$g/$k" || why="$why; $k: $(bot_said "$g/$k")"
        sed -n "$NO_TA;/^state /p;/^regs /p" "$g/$k/out.txt" > "$g/$k/common.txt"
        case $k in job-mixed|last-*|wide-*) ;; *) same "$g/off/common.txt" "$g/$k/common.txt" || why="$why; $k: the game differs from off's at $(
            diff "$g/off/common.txt" "$g/$k/common.txt" | grep -m1 -o '^[<>] [a-z]* [0-9]*')" ;; esac
        # what lies inside the picture: the number, the field, the counts and the hashes
        cut -d' ' -f1-$(case $k in job-*|last-*) echo 11 ;; *) echo 10 ;; esac) "$g/$k/pictures.txt" > "$g/$k/inside.txt" 2>/dev/null
    done
    why="$why$(mixed_differs "$g" "$NO_TA")"
    m=$(mixed_rows "$g")
    same "$g/off/inside.txt" "$g/on/inside.txt" || why="$why; the pictures on != off"
    for k in job-on job-index job-mixed; do
        same "$g/job-off/inside.txt" "$g/$k/inside.txt" || why="$why; the job alone: the pictures of $k != job-off's"
    done
    n=$(wc -l < "$g/off/inside.txt" 2>/dev/null)
    [ "${n:-0}" -gt 1000 ] && [ "$n" = "$(wc -l < "$g/job-on/inside.txt" 2>/dev/null)" ] || why="$why; ${n:-no} pictures"
    # Lost World act 3 has a scene in which the last polygons of the picture lie wholly outside. With the rule they have no
    # triangle, the job's list ends before them, and the comparison must not take that for a difference
    same "$g/last-off/common.txt" "$g/last-on/common.txt" || why="$why; last: the game differs"
    same "$g/last-off/inside.txt" "$g/last-on/inside.txt" || why="$why; last: the pictures on != off"
    p=$(diff <(sed 's/.* polys //' "$g/last-off/pictures.txt") <(sed 's/.* polys //' "$g/last-on/pictures.txt") | grep -c '^<')
    [ "$p" -ge 10 ] || why="$why; last: only $p pictures whose last polygons lie outside"
    # the control: with a margin of 200 dots what is not sent counts as inside, so the comparison must see that it is missing
    same "$g/wide-off/common.txt" "$g/wide-on/common.txt" || why="$why; wide: the game differs"
    ! same "$g/wide-off/inside.txt" "$g/wide-on/inside.txt" || why="$why; the control: pictures without what lies near the edges are equal"
    same "$g/strong-off/inside.txt" "$g/strong-on/inside.txt" || why="$why; the wide sides: the pictures on != off"
    ! same "$g/strong-off/inside.txt" "$g/strong-narrow/inside.txt" || why="$why; the wide sides: the narrow ones do as well"
    for k in on job-on job-index job-mixed strong-on; do
        l=$(sed -n 's/^offscreen: \([0-9]*\) models left out, \([0-9]*\) triangles of them; \([0-9]*\) triangles cut .*; \([0-9]*\) pictures of another size.*/\1 \2 \3 \4/p' \
            "$g/$k/out.txt")
        [ $k != on ] || s=$l
        set -- ${l:-0 0 0 1}
        [ $1 -ge $((OFFSCREEN_MIN / 2)) ] && [ $3 -ge $((OFFSCREEN_MIN / 2)) ] && [ $4 = 0 ] || why="$why; $k: left out ${l:-nothing}"
    done
    grep -q '^offscreen: ' "$g/off/out.txt" && why="$why; off: ran with the rule"
    if [ -z "$why" ]; then
        set -- $s
        ok "offscreen: $1 models with $2 triangles and $3 cut triangles not sent, all outside: what is inside $n pictures is equal," \
           "at the STARTRENDER and drawn by the job alone, there also by index and with $m switches mixed; the game equal" \
           "($(grep -c '^state ' "$g/on/common.txt") state lines without the TA's column); the control differs;" \
           "the wide sides: $l"
    else fail "offscreen:${why#;}"; fi
}

# unseen: a model outside the picture left at once (core/natives/unseen.h). Shadowed: every such model of a session drawn both
# ways, each planted fault found. Then sessions beside the one that draws them all, with the words that differ by design out of
# the state lines (SA_UNSEEN_MASK, SA_HIDDEN_MASK): the game and what is inside the pictures equal, also with the switches
# mixed and with those left-out words filled with rubbish; and two with nearly every model put beside the picture (empty ones)
UNSEEN_BOTS="sonic|0:6,2@900;10,1@900;4,2@900 windy|0:2,0@600;2,1@600;5,0@600 gamma|6:10,2@900;2,0@900 carrier|0:29,3@250;29,4@250"
# and one with the apps' other rules on in all its runs, the wide sides, the 50 Hz mode and Keep game speed: the
# other gates run with this rule off
UNSEEN_BOTS="$UNSEEN_BOTS all|0:6,2@1500;18,0@900;17,0@700;4,1@700;29,3@500|SA_TRIFAR=1,SA_OBJFAR=1,SA_HIDDEN=1,SA_WATER=31,SA_WATER_MASK=1,SA_OFFSCREEN_WIDE=1,SA_VIDEO=50,SA_LAGSTEP=1"
UNSEEN_MIN=1000         # models left by each session, at least
gate_unseen() {
    local g=$OUTDIR/unseen why= x k n name sum res= found= e t=(SA_PVRHASH=pictures.txt SA_PVRHASH_IN=49.9x31.9p)
    e=(SA_FAST=1 SA_RTC_BASE=2400000000 SA_VMU=fresh SA_NO_RENDER=1 SA_BOT_LIVES=1 SA_OFFSCREEN=7)
    mkdir -p "$g"
    for k in 1 2 4 5 6 7 8 9 10 11 12 13 14 15; do # 3: tests/run.sh unseen
        side "$g/plant$k" 200000 "${e[@]}" SA_WARP="0:6,2@200" SA_UNSEEN_CHECK=100000 SA_UNSEEN_PLANT=$k
    done
    # 16 needs a model of more than 512 points at the near plane: outside on the Egg Carrier, where this bot turns past one
    side "$g/plant16" 200000 "${e[@]}" SA_WARP="0:29,3@250;29,4@250" SA_BOT_SEED=4 SA_UNSEEN_CHECK=100000 SA_UNSEEN_PLANT=16
    ended
    for k in 1 2 4 5 6 7 8 9 10 11 12 13 14 15 16; do
        sum=$(sed -n 's/^unseen check: .* RAM), \([0-9]*\) wrong.*/\1/p' "$g/plant$k/out.txt")
        [ "${sum:-0}" -gt 0 ] || why="$why; the planted fault $k is not found"
        found="$found $sum"
    done
    for x in $UNSEEN_BOTS; do
        IFS='|' read -r name k n <<< "$x"
        IFS=, read -r -a x <<< "$n"
        x+=(SA_WARP="$k")
        side "$g/$name-check" 200000 "${e[@]}" "${x[@]}" SA_UNSEEN_CHECK=100
        x+=(SA_STATELOG=1 SA_STATELOG_REGS=1 SA_UNSEEN_MASK=1 SA_HIDDEN_MASK=1 "${t[@]}")
        side "$g/$name-off" 200000 "${e[@]}" "${x[@]}"
        side "$g/$name-on" 200000 "${e[@]}" "${x[@]}" SA_UNSEEN=1
        side "$g/$name-wide" 200000 "${e[@]}" "${x[@]}" SA_OFFSCREEN_WIDE=1
        side "$g/$name-mixed" 200000 "${e[@]}" "${x[@]}" SA_OFFSCREEN_WIDE=1 SA_UNSEEN=1 SA_KEYMIX=1
        side "$g/$name-poison" 200000 "${e[@]}" "${x[@]}" SA_UNSEEN=1 SA_UNSEEN_POISON=1
        side "$g/$name-storm0" 200000 "${e[@]}" "${x[@]}" SA_UNSEEN_STORM=1
        side "$g/$name-storm" 200000 "${e[@]}" "${x[@]}" SA_UNSEEN=1 SA_UNSEEN_STORM=1
        ended
        for k in off on wide mixed poison storm0 storm; do # without the CPU's hash, which has the instruction count in it, and the TA's bytes
            sed -n 's/^\(state [0-9]* \)[0-9A-F]* \(.*\) ta [0-9A-F]* /\1\2 /p;/^regs /p' "$g/$name-$k/out.txt" > "$g/$name-$k/common.txt"
            cut -d' ' -f1-10 "$g/$name-$k/pictures.txt" > "$g/$name-$k/inside.txt" 2>/dev/null
            [ "$(rc_of "$g/$name-$k")" = 0 ] && bot_done "$g/$name-$k" || why="$why; $name $k: $(bot_said "$g/$name-$k")"
            [ $k = off ] && continue
            if [ $k = storm0 ]; then # the storm moves the points itself: with the rule off it is the storm's own reference
                ! same "$g/$name-off/inside.txt" "$g/$name-$k/inside.txt" || why="$why; $name: the empty pictures are equal to the full ones"
                continue
            fi
            [ $k = wide ] && continue # mixed's reference: the mixer has offscreen off too, which leaves out from 32 dots on
            case $k in storm) n=storm0 ;; mixed) n=wide ;; *) n=off ;; esac
            same "$g/$name-$n/common.txt" "$g/$name-$k/common.txt" ||
                why="$why; $name: $n and $k differ from $(diff "$g/$name-$n/common.txt" "$g/$name-$k/common.txt" | grep -m1 -o '^[<>] [a-z]* [0-9]*')"
            same "$g/$name-$n/inside.txt" "$g/$name-$k/inside.txt" || why="$why; $name: the pictures of $n and $k differ"
        done
        n=$(wc -l < "$g/$name-off/inside.txt" 2>/dev/null)
        [ "${n:-0}" -gt 500 ] || why="$why; $name: ${n:-no} pictures"
        grep -q '^fast: unseen' "$g/$name-off/out.txt" && why="$why; $name off: ran with the rule on"
        grep -q '^keymix: pattern .* unseen' "$g/$name-mixed/out.txt" && grep -q '^keymix: OK: ' "$g/$name-mixed/out.txt" ||
            why="$why; $name mixed: $(grep -m1 '^keymix: FAULT' "$g/$name-mixed/out.txt" || echo the rule was not mixed)"
        sum=$(sed -n 's/^unseen check: \([1-9][0-9]*\) compared ([1-9][0-9]* with all of RAM), 0 wrong; 0 not to their end.*/\1/p' "$g/$name-check/out.txt")
        [ "$(rc_of "$g/$name-check")" = 0 ] && [ -n "$sum" ] ||
            why="$why; $name: $(grep -m1 '^unseen check: ' "$g/$name-check/out.txt" || echo no line of the check)"
        k=$(sed -n 's/^fast: unseen: \([0-9]*\) models left at once.*/\1/p' "$g/$name-on/out.txt")
        [ "${k:-0}" -ge $UNSEEN_MIN ] || why="$why; $name: ${k:-no} models left at once"
        res="$res; $name: ${k:-0} left at once in $n pictures, ${sum:-0} compared, $(grep -c '^state ' "$g/$name-on/common.txt") fields equal"
    done
    if [ -z "$why" ]; then ok "unseen: 0 wrong; planted faults found (${found# })$res"
    else fail "unseen:${why#;}"; fi
}

SKIP_SESSION=(SA_RTC_BASE=2400000000 SA_VMU=fresh SA_PRESS_START40=1 SA_WARP_SCRIPT="1100:char 5" SA_WARP_LIVES=0
              SA_WARP_UPGRADES=0 SA_STATELOG=1 SA_NO_RENDER=1)
gate_scene_skip() {
    local g=$OUTDIR/scene-skip why= n=7500 k l
    mkdir -p "$g"
    run "$g/record" $n "${SKIP_SESSION[@]}" SA_SKIP=1 SA_SKIP_AUTO=60 SA_FRAMELOG=.
    local lw
    lw=$(cygpath -m "$g/record/log.txt")
    grep -E '^skip: [0-9]' "$g/record/out.txt" > "$g/record/summary.txt"
    grep -q '^skip: [0-9]* presses, 2 scenes, 1 movies skipped, 0 refused' "$g/record/summary.txt" ||
        why="$why; recording: $(cat "$g/record/summary.txt")"
    # a drifted recording: the first scene skip's record and writes 100 fields earlier (before its scene began)
    local sf
    sf=$(grep -m1 '^skip: frame [0-9]* scene ' "$g/record/log.txt" | cut -d' ' -f3)
    awk -v f="$sf" '($1 == "skip:" || ($1 == "poke:" && $NF ~ /^scene_skip:/)) && $3 == f { $3 = f - 100 } { print }' \
        "$g/record/log.txt" > "$g/drift.txt"
    side "$g/drift" $n SA_REPLAY="$(cygpath -m "$g/drift.txt")" SA_STATELOG=1 SA_NO_RENDER=1
    side "$g/recomp" $n SA_REPLAY="$lw" SA_WARP_SHADOW=1 SA_STATELOG=1 SA_NO_RENDER=1
    run "$g/interp" $n SA_REPLAY="$lw" SA_WARP_SHADOW=1 SA_STATELOG=1 SA_NO_RENDER=1 SA_NO_RECOMP=1
    for k in recomp interp; do
        l=$(replay_line "$g/$k")
        case $l in "replay: OK"*) ;; *) why="$why; $k: ${l:-no verdict (exit $(rc_of "$g/$k"))}" ;; esac
        grep -q '^replay skip: 2 scene records (2 written, 0 refused), 1 movie stops' "$g/$k/out.txt" ||
            why="$why; $k: $(grep -m1 '^replay skip:' "$g/$k/out.txt")"
        grep -q '^shadow: OK, [1-9]' "$g/$k/out.txt" || why="$why; $k: no shadow OK"
        lines_same "$g/record" "$g/$k" || why="$why; $k state lines != the recording's"
    done
    grep -q '^replay skip MISMATCH' "$g/drift/out.txt" && grep -q '^replay: FAILED' "$g/drift/out.txt" ||
        why="$why; drifted replay: $(replay_line "$g/drift")"
    # the player's own card (SA_SKIP_REAL=1), its image written (SA_VMU=file): Amy's proven scene EV0060 and her story
    # movie (movie 4, file index 5: open there) are skipped, EV0061 (no row: its cut leaves things behind in free play)
    # is not pressed and plays; the card after the save at the end of her opening equals
    # the watched session's but the play time and the record's checksum (file bytes 0x18A80-81, 0x18A84-85), the
    # file's CRC (0x18E46-47) and the directory's time stamp (0x1FA15-16)
    local c
    rm -f "$g/real.card" "$g/watched.card"
    side "$g/real" 13000 "${SKIP_SESSION[@]}" SA_SKIP=1 SA_SKIP_AUTO=60 SA_SKIP_REAL=1 \
        SA_VMU="$(cygpath -m "$g/real.card")" SA_VMU_RW=1
    run "$g/watched" 13000 "${SKIP_SESSION[@]}" SA_VMU="$(cygpath -m "$g/watched.card")" SA_VMU_RW=1
    grep -q '^skip: 2 presses, 1 scenes, 1 movies skipped, 0 refused' "$g/real/out.txt" &&
        grep -q '^skip: frame [0-9]* movie$' "$g/real/out.txt" &&
        grep -q '^skip: frame [0-9]* scene EV0060 char 5' "$g/real/out.txt" &&
        ! grep -q '^skip: frame [0-9]* press scene EV0061' "$g/real/out.txt" ||
        why="$why; real card: $(grep -m1 '^skip: [0-9]' "$g/real/out.txt")"
    if [ -s "$g/real.card" ] && [ -s "$g/watched.card" ]; then
        c=$(cmp -l "$g/real.card" "$g/watched.card" | awk '{ printf "%X ", $1 - 1 }')
        for k in $c; do case $k in 18A80|18A81|18A84|18A85|18E46|18E47|1FA15|1FA16) ;;
            *) why="$why; real card: the card differs from the watched one at $k ($c)"; break ;; esac; done
        case " $c " in *" 18A80 "*) ;; *) why="$why; real card: the play time is equal ($c): no save after the skips?" ;; esac
    else why="$why; real card: no card image (no save)"; fi
    side "$g/realS" 6000 "${SKIP_SESSION[@]/1100:char 5/1100:char 0}" SA_SKIP=1 SA_SKIP_AUTO=60 SA_SKIP_REAL=1
    run "$g/realK" 3600 "${SKIP_SESSION[@]/1100:char 5/1100:char 3}" SA_SKIP=1 SA_SKIP_AUTO=1 SA_SKIP_REAL=1 \
        SA_FRAMELOG=.
    # Sonic's opening on the player's card: EV0001 skipped (with its flag repair); EV002B (no row) plays
    grep -q '^skip: 1 presses, 1 scenes, 0 movies skipped, 0 refused' "$g/realS/out.txt" &&
        grep -q 'scene_skip:flag_01$' "$g/realS/out.txt" ||
        why="$why; real card, Sonic: $(grep -m1 '^skip: [0-9]' "$g/realS/out.txt")"
    # Knuckles' opening on the player's card with a press in the first field of each scene and movie
    # (SA_SKIP_AUTO=1): his story movie (movie 5, file index 6: open there) is stopped; his first scene EV0080 (a
    # proven row whose context matches a blank card) is pressed in the level's start and cut only once the level
    # runs and the scene's start task has gone (sceneskip.h, "A press in a scene's start-up": at least 60 fields
    # after the press); the story movie that follows the cut (open there too) is stopped as well; the recording
    # replays on the interpreter with the shadow check (the stops and the cut where they were, state lines equal to
    # the recording's)
    grep -q '^skip: 3 presses, 1 scenes, 2 movies skipped, 0 refused' "$g/realK/out.txt" ||
        why="$why; real card, Knuckles: $(grep -m1 '^skip: [0-9]' "$g/realK/out.txt")"
    local kp kc
    kp=$(grep -m1 '^skip: frame [0-9]* press scene EV0080' "$g/realK/out.txt" | cut -d' ' -f3)
    kc=$(grep -m1 '^skip: frame [0-9]* scene EV0080 char 3' "$g/realK/out.txt" | cut -d' ' -f3)
    [ -n "$kp" ] && [ -n "$kc" ] && [ $((kc - kp)) -ge 60 ] ||
        why="$why; real card, Knuckles: EV0080 pressed at '$kp', cut at '$kc' (not deferred past the level's start)"
    side "$g/realKr" 3600 SA_REPLAY="$(cygpath -m "$g/realK/log.txt")" SA_WARP_SHADOW=1 SA_STATELOG=1 SA_NO_RENDER=1 \
        SA_NO_RECOMP=1
    local m7=(SA_FAST=1 SA_POKE16=8210:8C7A7F1C=7 SA_SKIP=1)
    side "$g/m7closed" 8440 "${SKIP_SESSION[@]/1100:char 5/1100:char 3;8340:skip}" "${m7[@]}"
    side "$g/m7real" 8440 "${SKIP_SESSION[@]/1100:char 5/1100:char 3;8340:skip}" "${m7[@]}" SA_SKIP_REAL=1
    side "$g/m7watch" 8440 "${SKIP_SESSION[@]/1100:char 5/1100:char 3}" SA_FAST=1 SA_POKE16=8210:8C7A7F1C=7
    side "$g/g5600" 5600 SA_RTC_BASE=2400000000 SA_PRESS_START40=1 SA_NO_RENDER=1 SA_STATELOG=1 SA_SKIP=1
    run "$g/pad" 10 SA_PRESS_START40=1 SA_SKIP=1 SA_SKIP_PAD=1 SA_NO_RECOMP=1 # refused before the first field
    case $(replay_line "$g/realKr") in "replay: OK"*) ;; *) why="$why; real card, Knuckles' replay: $(replay_line "$g/realKr")" ;; esac
    grep -q '^replay skip: 1 scene records (1 written, 0 refused), 2 movie stops' "$g/realKr/out.txt" ||
        why="$why; real card, Knuckles' replay: $(grep -m1 '^replay skip:' "$g/realKr/out.txt")"
    lines_same "$g/realK" "$g/realKr" || why="$why; real card, Knuckles: replay state lines != the recording's"
    # movie 7 (file index 8) on the player's card: Knuckles' story in fast mode, the game's own player path made to
    # play it by a poke of the movie queue word (7 for the game's 2 at boundary 8210), a script press at 8340: not
    # taken on the player's card, stopped on a closed one (so it plays there); the press not taken leaves the game as
    # the same session with no skip module and no press (m7watch: state lines equal)
    lines_same "$g/m7real" "$g/m7watch" ||
        why="$why; movie 7, real card: the press not taken changed the game (state lines != the session without it)"
    grep -q '^skip: 1 presses, 0 scenes, 1 movies skipped, 0 refused' "$g/m7closed/out.txt" ||
        why="$why; movie 7, closed card: $(grep -m1 '^skip: [0-9]' "$g/m7closed/out.txt")"
    grep -q '^skip: 0 presses, 0 scenes, 0 movies skipped, 0 refused' "$g/m7real/out.txt" ||
        why="$why; movie 7, real card: $(grep -m1 '^skip: [0-9]' "$g/m7real/out.txt")"
    # g5600 with the module live and no press
    last_is "$g/g5600" G5600_LAST || why="$why; g5600 with SA_SKIP=1: $(last_was "$g/g5600")"
    grep -q 'SA_SKIP_PAD takes skip presses from the pad' "$g/pad/out.txt" && [ "$(rc_of "$g/pad")" != 0 ] ||
        why="$why; SA_SKIP_PAD with SA_PRESS_START40 not refused"
    if [ -z "$why" ]; then
        ok "scene-skip: $(replay_line "$g/recomp" | sed 's/ \[.*//');" \
           "$(grep -m1 '^replay skip:' "$g/recomp/out.txt");" \
           "state lines equal on both engines ($n); drifted: MISMATCH; real card: the proven scenes and the open movies" \
           "skipped, the card as watched but play time, checksums and time stamp, unproven scenes and movie 7 not" \
           "taken; g5600 unchanged"
    else fail "scene-skip:${why#;}"; fi
}

gate_g5600_fast() {
    local g=$OUTDIR/g5600-fast e=(SA_FAST=1 SA_RTC_BASE=2400000000 SA_PRESS_START40=1 SA_NO_RENDER=1 SA_STATELOG=1) why= k
    side "$g/interp" 5600 "${e[@]}" SA_NO_RECOMP=1 $(lines_for "$SI_FAST")
    side "$g/recomp" 5600 "${e[@]}"
    run "$g/aica" 5600 "${e[@]}" SA_AICA_THREAD=1
    [ "$(wc -l < "$g/interp/state.txt")" -eq 5600 ] || why="$why; interpreter $(wc -l < "$g/interp/state.txt") lines"
    lines_same "$g/interp" "$g/recomp" || why="$why; recompiled != interpreter"
    lines_same "$g/interp" "$g/aica" || why="$why; sound thread != interpreter"
    for k in interp recomp aica; do
        [ "$(rc_of "$g/$k")" = 0 ] || why="$why; $k exit $(rc_of "$g/$k")"
        grep -q '^fast: watchdog' "$g/$k/out.txt" && why="$why; $k: a watchdog line"
        grep -q '^fast: 5600 fields' "$g/$k/out.txt" || why="$why; $k: not in fast mode"
    done
    last_is "$g/interp" G5600_FAST_LAST || why="$why; $(last_was "$g/interp")"
    local ref="written to $SI_FAST"
    if [ -s "$SI_FAST" ]; then
        si_same "$g/interp" "$SI_FAST" "$g/si_fast.txt" && ref="== $SI_FAST" || why="$why; != $SI_FAST"
    elif [ -z "$why" ]; then
        mkdir -p "$(dirname "$SI_FAST")" && grep '^statelog: \|^state ' "$g/interp/out.txt" > "$SI_FAST" || why="$why; cannot write $SI_FAST"
    fi
    if [ -n "$why" ]; then fail "g5600-fast:${why#;}"
    elif [ "$ref" = "== $SI_FAST" ]; then
        ok "g5600-fast: interpreter == recompiled == sound thread (5,600 lines, $ref); $(last_state "$g/interp")"
    else # no reference lines: the engines and the last line only; this run's lines are written as the reference
        partial "g5600-fast: interpreter == recompiled == sound thread (5,600 lines, $ref); $(last_state "$g/interp");" \
                "not compared line by line: there was no $SI_FAST (the maintainer's reference lines; --si-fast FILE)"
    fi
}

FIRST_START_FNV=A4D70978
gate_first_start() {
    local g=$OUTDIR/first-start why= l k img=postpal-main-ram.bin
    local e=(SA_FAST=1 SA_RTC_BASE=2400000000 SA_PRESS_START40=1 SA_NO_RENDER=1 SA_STATELOG=1)
    rm -rf "$g"
    mkdir -p "$g/tool-files" "$g/app-files"
    side "$g/tool" 1 SA_COLDBOOT="$(cygpath -m "$g/tool-files")"
    RUN_CONTENT=$(cygpath -m "$g/app-files") run "$g/first" 5600 "${e[@]}" SA_PREPARE=1
    cp "$g/app-files/$img" "$g/app-files/first.bin" 2>/dev/null
    RUN_CONTENT=$(cygpath -m "$g/app-files") run "$g/second" 5600 "${e[@]}" SA_PREPARE=1
    EMPTY=$(cat "$g/first/empty" "$g/second/empty" 2>/dev/null) # (the tool ends before a run's "recomp blocks" line)
    l=$(grep -m1 '^coldboot: stop in field ' "$g/tool/out.txt" | tr -d '\r')
    case $l in *"fnv $FIRST_START_FNV, expected $FIRST_START_FNV: equal"*) ;; *) why="$why; the tool: ${l:-no 'coldboot: stop' line} (exit $(rc_of "$g/tool"))" ;; esac
    l=$(grep -m1 '^prepare: image ready ' "$g/first/out.txt" | tr -d '\r')
    case $l in *"fnv $FIRST_START_FNV (expected $FIRST_START_FNV)"*) ;; *) why="$why; the app's first start: ${l:-no 'image ready' line}" ;; esac
    grep -q '^prepare: wrote' "$g/first/out.txt" || why="$why; first start: the image was not written"
    grep -q '^prepare: ' "$g/second/out.txt" && why="$why; second start: the image was made again"
    same "$g/tool-files/$img" "$g/app-files/$img" || why="$why; the tool's image != the app's"
    same "$g/app-files/first.bin" "$g/app-files/$img" || why="$why; the second start changed the image"
    [ "$(wc -c < "$g/app-files/$img" 2>/dev/null)" -eq 16777216 ] || why="$why; the image is not 16 MB"
    rm -f "$g"/tool-files/*.bin "$g"/app-files/*.bin # (the game's memory: not left lying about)
    for k in tool first second; do [ "$(rc_of "$g/$k")" = 0 ] || why="$why; $k: exit $(rc_of "$g/$k")"; done
    for k in first second; do
        grep -q '^fast: watchdog' "$g/$k/out.txt" && why="$why; $k start: a watchdog line"
        grep -q '^fast: 5600 fields' "$g/$k/out.txt" || why="$why; $k start: not in fast mode"
    done
    [ "$(wc -l < "$g/first/state.txt")" -eq 5600 ] || why="$why; first start: $(wc -l < "$g/first/state.txt") lines"
    lines_same "$g/first" "$g/second" || why="$why; the two starts play differently"
    last_is "$g/first" FIRST_START_LAST || why="$why; $(last_was "$g/first")"
    if [ -z "$why" ]; then
        ok "first-start: the image made from the disc is $FIRST_START_FNV, by the tool and by the app" \
           "($(grep -m1 -o 'image ready in [0-9]* fields' "$g/first/out.txt")), written, then read (5,600 lines equal); $(last_state "$g/first")"
    else fail "first-start:${why#;}"; fi
}

gate_fast_probe() {
    # the g5600 run in fast mode with lookups nobody asked for (host SA_LOOKUP_PROBE, recomp.c): the guest state must
    # not depend on what the recompiler looked up and so watched. "clinks" is the first call-link version's pattern (it
    # moved field 207 before the movie native's fix); table/8 every field watches far more
    local g=$OUTDIR/fast-probe e=(SA_FAST=1 SA_RTC_BASE=2400000000 SA_PRESS_START40=1 SA_NO_RENDER=1 SA_STATELOG=1) why= k
    if [ ! -s "$SI_FAST" ]; then
        skip "fast-probe: needs the reference state lines $SI_FAST (g5600-fast writes them when they are missing: run it first)"
        return
    fi
    e+=($(lines_for "$SI_FAST"))
    side "$g/clinks" 5600 "${e[@]}" SA_LOOKUP_PROBE=clinks
    run "$g/table8" 5600 "${e[@]}" SA_LOOKUP_PROBE=table/8 SA_LOOKUP_PROBE_ALL=1
    for k in clinks table8; do
        [ "$(rc_of "$g/$k")" = 0 ] || why="$why; $k exit $(rc_of "$g/$k")"
        grep -q '^lookup probe: [1-9]' "$g/$k/out.txt" || why="$why; $k: no lookup probe (a runner without it, or no such PCs)"
        local l=state
        case "${e[*]}" in *=both) l=old ;; esac
        si_same "$g/$k" "$SI_FAST" "$g/si_fast.txt" || why="$why; $k != $SI_FAST from $(diff "$g/si_fast.txt" "$g/$k/$l.txt" | grep -m1 -o '^> state [0-9]*' | sed 's/> state /field /')"
    done
    if [ -z "$why" ]; then ok "fast-probe: g5600-fast with lookups nobody asked for (clinks, table/8) == $SI_FAST; $(grep -h -m1 '^lookup probe: .*passes' "$g/table8/out.txt")"
    else fail "fast-probe:${why#;}"; fi
}

gate_fast_replay() {
    local g=$OUTDIR/fast-replay why= k
    need fast-replay "$TRACE/play3b_log.txt" || return
    mkdir -p "$g"
    local r=SA_REPLAY="$(cygpath -m "$TRACE/play3b_log.txt")"
    # the reference is an exact run: FAST_REF_EXE gives a runner with the exact tables when --exe links an untimed set
    # (docs/design/fast-generated-set.md: such a runner runs only in fast mode)
    RUN_EXE=$FAST_REF_EXE run "$g/ref" 31835 "$r" SA_NO_RENDER=1 SA_STEPHASH=ref.log
    grep -q '^fast: fast mode on' "$g/ref/out.txt" &&
        why="$why; the exact reference ran in fast mode (--exe links an untimed set: set FAST_REF_EXE to an exact runner)"
    run "$g/record" 31835 SA_FAST=1 "$r" SA_NO_RENDER=1 SA_STEPHASH=fast.log SA_STEPLOCK="$(cygpath -m "$g/ref/ref.log")" \
        SA_FRAMELOG=.
    grep -q '^engine: fast ' "$g/record/log.txt" || why="$why; the recording has no engine: fast line"
    local nh card
    nh=$(grep -c '^hash: ' "$g/record/log.txt")
    card=$(grep -m1 '^vmu: end' "$g/record/out.txt" | grep -o 'hash [0-9A-F]*')
    local lw
    lw=$(cygpath -m "$g/record/log.txt")
    side "$g/recomp" 31835 SA_REPLAY="$lw" SA_NO_RENDER=1
    run "$g/interp" 31835 SA_REPLAY="$lw" SA_NO_RENDER=1 SA_NO_RECOMP=1
    for k in recomp interp; do
        case $(replay_line "$g/$k") in "replay: OK, $nh of $nh checkpoints match"*) ;;
            *) why="$why; $k: $(replay_line "$g/$k")" ;; esac
        [ "$(grep -m1 '^vmu: end' "$g/$k/out.txt" | grep -o 'hash [0-9A-F]*')" = "$card" ] || why="$why; $k: card end differs"
        grep -q '^replay: a fast build.s recording' "$g/$k/out.txt" || why="$why; $k: not replayed in fast mode"
        grep -q '^fast: watchdog' "$g/$k/out.txt" && why="$why; $k: a watchdog line"
    done
    [ "${nh:-0}" -ge 10 ] || why="$why; the recording has $nh checkpoints"
    if [ -z "$why" ]; then ok "fast-replay: play3b in fast mode (step-locked), $nh of $nh checkpoints on both engines, card $card"
    else fail "fast-replay:${why#;}"; fi
}

# The 50 Hz mode (the play app's Settings row "Video mode", config video=50; docs/design/video-timing.md):
# g5600-50 is g5600 with SA_VIDEO=50 (exact mode), g5600-fast-50 is g5600-fast with SA_VIDEO=50, and warp-script-50
# records the warp script in fast mode and 50 Hz and replays it on both engines (the recording's "video: mode 50"
# line sets the mode; no SA_VIDEO in the replays). Neither has a line-by-line reference file: the engines are
# compared with each other on every line, and the last line with G5600_50_LAST / G5600_FAST_50_LAST /
# WARP_SCRIPT_50_LAST.
gate_g5600_50_run() { # gate_g5600_50_run NAME LAST_VAR [SA_FAST=1]
    local name=$1 last=$2 g=$OUTDIR/$1 why= k
    shift 2
    local e=(SA_VIDEO=50 SA_RTC_BASE=2400000000 SA_PRESS_START40=1 SA_NO_RENDER=1 SA_STATELOG=1 "$@")
    side "$g/interp" 5600 "${e[@]}" SA_NO_RECOMP=1
    side "$g/recomp" 5600 "${e[@]}"
    run "$g/aica" 5600 "${e[@]}" SA_AICA_THREAD=1
    [ "$(wc -l < "$g/interp/state.txt")" -eq 5600 ] || why="$why; interpreter $(wc -l < "$g/interp/state.txt") lines"
    lines_same "$g/interp" "$g/recomp" || why="$why; recompiled != interpreter"
    lines_same "$g/interp" "$g/aica" || why="$why; sound thread != interpreter"
    for k in interp recomp aica; do
        [ "$(rc_of "$g/$k")" = 0 ] || why="$why; $k exit $(rc_of "$g/$k")"
        grep -qE '^video: mode 50( |$)' "$g/$k/out.txt" || why="$why; $k: no 'video: mode 50' line"
        case " $* " in *" SA_FAST=1 "*)
            grep -q '^fast: watchdog' "$g/$k/out.txt" && why="$why; $k: a watchdog line"
            grep -q '^fast: 5600 fields' "$g/$k/out.txt" || why="$why; $k: not in fast mode" ;;
        esac
    done
    last_is "$g/interp" "$last" || why="$why; $(last_was "$g/interp")"
    if [ -z "$why" ]; then ok "$name: interpreter == recompiled == sound thread (5,600 lines, 50 Hz); $(last_state "$g/interp")"
    else fail "$name:${why#;}"; fi
}
gate_g5600_50() { gate_g5600_50_run g5600-50 G5600_50_LAST; }
gate_g5600_fast_50() { gate_g5600_50_run g5600-fast-50 G5600_FAST_50_LAST SA_FAST=1; }

gate_warp_script_50() {
    local g=$OUTDIR/warp-script-50 why= k
    mkdir -p "$g"
    local rec=$g/record
    run "$rec" 28000 SA_FAST=1 SA_VIDEO=50 SA_RTC_BASE=2400000000 SA_VMU=fresh SA_PRESS_START40=1 \
        SA_WARP_SCRIPT="$WARP_SCRIPT" SA_FRAMELOG=. SA_STATELOG=1 SA_NO_RENDER=1
    grep -qE '^video: mode 50( |$)' "$rec/log.txt" || why="$why; the recording has no 'video: mode 50' line"
    grep -q '^engine: fast ' "$rec/log.txt" || why="$why; the recording has no engine: fast line"
    local lw na
    lw=$(cygpath -m "$rec/log.txt")
    na=$(grep -c '^warp: .* arrived ' "$rec/log.txt")
    side "$g/recomp" 28000 SA_REPLAY="$lw" SA_WARP_SHADOW=1 SA_STATELOG=1 SA_NO_RENDER=1
    run "$g/interp" 28000 SA_REPLAY="$lw" SA_WARP_SHADOW=1 SA_STATELOG=1 SA_NO_RENDER=1 SA_NO_RECOMP=1
    for k in recomp interp; do
        local l s
        l=$(replay_line "$g/$k")
        s=$(grep -m1 '^shadow: \(OK\|MISMATCH\)' "$g/$k/out.txt")
        case $l in "replay: OK"*) case $l in *"not reached"*) why="$why; $k: $l" ;; esac ;;
                   *) why="$why; $k: ${l:-no verdict (exit $(rc_of "$g/$k"))}" ;; esac
        case $s in "shadow: OK, "[1-9]*) ;; *) why="$why; $k: ${s:-no shadow verdict}" ;; esac
        grep -qE '^video: mode 50( |$)' "$g/$k/out.txt" || why="$why; $k: not replayed in 50 Hz"
        grep -q "^replay: a fast build's recording" "$g/$k/out.txt" || why="$why; $k: not replayed in fast mode"
        grep -q '^fast: watchdog' "$g/$k/out.txt" && why="$why; $k: a watchdog line"
        lines_same "$rec" "$g/$k" || why="$why; $k state lines != the recording's"
    done
    [ "$(wc -l < "$rec/state.txt")" -eq 28000 ] || why="$why; recording: $(wc -l < "$rec/state.txt") state lines"
    [ "$na" -ge 4 ] || why="$why; $na arrivals in the recording"
    last_is "$rec" WARP_SCRIPT_50_LAST || why="$why; $(last_was "$rec")"
    if [ -z "$why" ]; then
        ok "warp-script-50: $(replay_line "$g/recomp" | sed 's/ \[.*//');" \
           "$(grep -m1 '^shadow: OK' "$g/recomp/out.txt");" \
           "state lines equal (28,000, fast mode, 50 Hz); $(last_state "$rec")"
    else fail "warp-script-50:${why#;}"; fi
}

# sound-driver: the sound driver keeps running through Sand Hill (docs/design/sound.md "The ARM7's address space").
# The warp bot rides Sand Hill in fast mode with the play app's real-time sound clock (rtsim.c), in eight histories
# (SNDDRV_RUNS: either character, either act, from a fresh boot or after another stage, two bot seeds; each hung on
# the old decode 5 to 16 s after the arrival). The stage's board asks for a program its bank lacks, and with
# the old decode the driver's note-on then walked a layer list through addresses that read 0 and hung (on the
# console: stuck loops, no more key-ons, the music stream unfed). Required in each: arrived in level 38; after
# the arrival no two 60-field reports in a row with SNDDRV_MAX_ARM or more ARM7 instructions (a hung driver runs its
# full budget, 128 a sample: 5.6 million and more; a level load gives one such report); key-ons in the run's last
# 1,000 fields; no muted stream block after the arrival (rtsim's field lines); and ARM7 accesses at 0x810000 and above (the runner's
# "far" count, arm7.h g_arm7_far): the refused request was met and its walk ended, so the run tested the repair.
SNDDRV_FIELDS=12000
SNDDRV_MAX_ARM=4000000
# name|SA_WARP|SA_BOT_SEED
SNDDRV_RUNS="t0|38,0,2|1 t0s2|38,0,2|2 t1|38,1,2|1 s1|38,1,0|1 s-mr|0:33,0@1500;38,1@5000|1 s-tp|0:3,0@1500;38,1@5000|1
t-mr|2:33,0@1500;38,0@5000|1 t-cp|2:9,1@1500;38,0@5000|1"
gate_sound_driver() {
    local g=$OUTDIR/sound-driver why= r name wv seed summ=
    for r in $SNDDRV_RUNS; do
        IFS='|' read -r name wv seed <<< "$r"
        side "$g/$name" $SNDDRV_FIELDS SA_FAST=1 SA_AUDIO_CLOCK=real SA_NO_RENDER=1 SA_RTC_BASE=2400000000 \
            "SA_WARP=$wv" SA_BOT_FRAMES=5000 SA_BOT_SEED=$seed
    done
    ended
    for r in $SNDDRV_RUNS; do
        name=${r%%|*}
        local o=$g/$name/out.txt at
        [ "$(rc_of "$g/$name")" = 0 ] || why="$why; $name: exit $(rc_of "$g/$name")"
        bot_done "$g/$name" || why="$why; $name: $(bot_said "$g/$name")"
        at=$(grep -m1 -o 'warp: frame [0-9]* req [0-9]* [a-z-]*arrived level 38 ' "$o" | awk '{ print $3 }')
        if [ -z "$at" ]; then why="$why; $name: never arrived in Sand Hill"; continue; fi
        # "frame N:" report lines, each followed by its "  aica: arm I instr, key-ons K, ..., far F" line
        local bad worst kon tot far
        read -r bad worst kon tot far < <(awk -v at="$at" -v max=$SNDDRV_MAX_ARM '
            /^frame [0-9]+:/ { f = $2 + 0 }
            /^  aica: arm / { i = $3 + 0; k = $6 + 0; fr = $NF + 0; n++; F[n] = f; K[n] = k
                if (f > at && pi) { if (i - pi >= max) { if (++row == 2) bad++ } else row = 0
                                    if (i - pi > worst) worst = i - pi }
                if (f <= at) fa = fr
                pi = i }
            END { kl = 0; for (j = 1; j <= n; j++) if (F[j] <= F[n] - 1000) kl = K[j]
                  printf "%d %d %d %d %d\n", bad, worst, K[n] - kl, K[n], fr - fa }' "$o")
        [ "${bad:-1}" = 0 ] || why="$why; $name: the driver hung (two reports in a row of $SNDDRV_MAX_ARM or more, worst $worst)"
        [ "${kon:-0}" -gt 0 ] || why="$why; $name: no key-on in the last 1,000 fields (key-ons $tot)"
        [ "${far:-0}" -gt 0 ] || why="$why; $name: no ARM7 access at 0x810000 and above after the arrival (the repair untested)"
        # muted blocks in rtsim's 600-field windows that begin after the arrival (a stage before Sand Hill on a slow
        # interpreter-only runner, or a level load, can starve the stream for a moment; a hung driver mutes thousands)
        local mu
        mu=$(awk -v at="$at" '/^rtsim: field [0-9]+ wall / { f = $3 + 0
                 for (j = 4; j < NF; j++) if ($j == "muted") m = $(j + 1) + 0
                 if (f - 600 >= at) { s += m; n++ } }
             END { if (n) print s }' "$o")
        [ "${mu:-x}" = 0 ] || why="$why; $name: muted stream block entries after the arrival ${mu:-(no rtsim field line)}"
        summ="$summ, $name ${worst:-?}/${kon:-?}/${far:-?}"
    done
    if [ -z "$why" ]; then
        ok "sound-driver: Sand Hill on the real-time clock, 8 histories: no hung driver, key-ons to the end, 0 muted;" \
           "most ARM7 instructions in 60 fields after the arrival / key-ons in the last 1,000 fields / far accesses:${summ#,}"
    else fail "sound-driver:${why#;}"; fi
}

gate_lag_replay() {
    local g=$OUTDIR/lag-replay why= rec=$OUTDIR/lag-replay/record k
    mkdir -p "$g"
    run "$rec" $LAG_FIELDS SA_FAST=1 SA_RTC_BASE=2400000000 SA_PRESS_START40=1 SA_NO_RENDER=1 SA_STATELOG=1 \
        SA_LAGSTEP=2 SA_LAGSTEP_FROM=$LAG_FROM SA_LAGSTEP_WANT="$LAG_WANT" SA_FRAMELOG=.
    local lw
    lw=$(cygpath -m "$rec/log.txt")
    side "$g/recomp" $LAG_FIELDS SA_REPLAY="$lw" SA_STATELOG=1 SA_NO_RENDER=1
    # the interpreter's replay also logs every entry of the sound library's server (SA_CALLS) and the step count of
    # every gameplay field (SA_LAG_TRACE), logging only: the server is the vsync callback's zero branch's work that
    # step 1 skipped (lagstep.h)
    run "$g/interp" $LAG_FIELDS SA_REPLAY="$lw" SA_STATELOG=1 SA_NO_RENDER=1 SA_NO_RECOMP=1 SA_CALLS=8C643ED8 \
        SA_CALLS_MAX=100000 SA_LAG_TRACE=1
    local nw non noff endl steps fired missed twin
    nw=$(grep -c '^lag: frame .* want ' "$rec/log.txt")
    non=$(grep -c '^lag: field .* on total ' "$rec/log.txt")
    noff=$(grep -c '^lag: field .* off total ' "$rec/log.txt")
    endl=$(grep -m1 '^lag: end ' "$rec/out.txt")
    steps=$(echo "$endl" | sed -n 's/.* steps \([0-9]*\) .*/\1/p')
    twin=$(echo "$endl" | sed -n 's/.* twin \([0-9]*\) .*/\1/p')
    fired=$(echo "$endl" | sed -n 's/.* fired \([0-9]*\) .*/\1/p')
    missed=$(echo "$endl" | sed -n 's/.* missed \([0-9]*\) .*/\1/p')
    [ "$nw" -ge 4 ] && [ "$non" -ge 2 ] && [ "$noff" -ge 2 ] ||
        why="$why; recording: $nw want lines, $non on and $noff off lines (the script made too few)"
    [ -n "$steps" ] && [ "$steps" -ge 100 ] && [ "${twin:-0}" -ge 1 ] && [ "$fired" = "$steps" ] && [ "$missed" = 0 ] ||
        why="$why; recording: ${endl:-no lag: end line} (want 100+ steps, 1+ in the twin, all fired, 0 missed)"
    [ "$(wc -l < "$rec/state.txt")" -eq $LAG_FIELDS ] || why="$why; recording: $(wc -l < "$rec/state.txt") state lines"
    [ "$steps" = "$LAG_REPLAY_STEPS" ] || why="$why; recording: $steps lag pictures (the reference: $LAG_REPLAY_STEPS)"
    last_is "$rec" LAG_REPLAY_LAST || why="$why; recording: $(last_was "$rec") (the reference: ${LAG_REPLAY_LAST:-$LAG_REPLAY_LAST_OLD by the older hash})"
    grep -q "^lag: mode 2 .*" "$rec/log.txt" && [ "$(grep -c '^lag: mode ' "$rec/log.txt")" = 1 ] ||
        why="$why; recording: not one mode line"
    grep -q '^lag: mode 2 effective 2 code ok step 2' "$rec/log.txt" || why="$why; recording: no step 2 mode line"
    for k in recomp interp; do
        local l
        l=$(replay_line "$g/$k")
        case $l in "replay: OK"*"lag switches (0 bad)"*) ;;
            *) why="$why; $k: ${l:-no verdict (exit $(rc_of "$g/$k"))}" ;; esac
        grep -q '^replay: a fast build.s recording' "$g/$k/out.txt" || why="$why; $k: not replayed in fast mode"
        lines_same "$rec" "$g/$k" || why="$why; $k state lines != the recording's"
    done
    # the sound server in lag runs: a field inside a run of lag pictures (the step count rose over the 3 fields before
    # it and over the 3 after it) gets the server about once a lag picture of 3 fields; step 1 gave it none
    local srv lagf
    read -r srv lagf < <(awk '
        $1 == "lagtrace:" { for (i = 2; i < NF; i++) if ($i == "steps") st[$3 + 0] = $(i + 1) + 0 }
        $1 == "call:" && $6 == "8C643ED8" { c[$3 + 0]++ }
        END {
            for (f in st)
                if ((f - 3) in st && (f + 3) in st && st[f] > st[f - 3] && st[f + 3] > st[f]) { n++; s += c[f] }
            print s + 0, n + 0
        }' "$g/interp/out.txt")
    [ "${lagf:-0}" -gt 300 ] && [ $((srv * 4)) -ge "$lagf" ] ||
        why="$why; the sound server ran ${srv:-?} times in ${lagf:-?} fields inside lag runs (want one a lag picture)"
    if [ -z "$why" ]; then
        ok "lag-replay: mode 2, $nw wishes, $non on and $noff off lines, $steps lag pictures ($twin in the twin," \
           "all fired), the sound server $srv times in $lagf fields inside lag runs;" \
           "$(replay_line "$g/recomp" | sed 's/ \[.*//'); state lines equal on both engines ($LAG_FIELDS)"
    else fail "lag-replay:${why#;}"; fi
}

gate_lag_clock() {
    local g=$OUTDIR/lag-clock why= rec=$OUTDIR/lag-clock/record k l
    mkdir -p "$g"
    run "$rec" $LAG_FIELDS SA_FAST=1 SA_RTC_BASE=2400000000 SA_PRESS_START40=1 SA_VMU=fresh SA_NO_RENDER=1 SA_STATELOG=1 \
        SA_WARP_SCRIPT="$LAG_CLOCK_SCRIPT" SA_LAGSTEP=4 SA_LAGSTEP_FROM=$LAG_FROM SA_LAGSTEP_SIM=$LAG_CLOCK_SIM \
        SA_LAGSTEP_PATTERN="$LAG_CLOCK_PATTERN@$LAG_CLOCK_SIM_FROM" SA_FRAMELOG=.
    local lw=$rec/log.txt
    # the faults: the 40th lag picture's line left out; the same line a field later
    awk '/^lag: third / && ++n == 40 { next } { print }' "$lw" > "$g/lost.txt"
    awk '/^lag: third / && ++n == 40 { $3++ } { print }' "$lw" > "$g/moved.txt"
    side "$g/recomp" $LAG_FIELDS SA_REPLAY="$(cygpath -m "$lw")" SA_STATELOG=1 SA_NO_RENDER=1
    side "$g/plant-lost" $LAG_FIELDS SA_REPLAY="$(cygpath -m "$g/lost.txt")" SA_STATELOG=1 SA_NO_RENDER=1
    side "$g/plant-moved" $LAG_FIELDS SA_REPLAY="$(cygpath -m "$g/moved.txt")" SA_STATELOG=1 SA_NO_RENDER=1
    run "$g/interp" $LAG_FIELDS SA_REPLAY="$(cygpath -m "$lw")" SA_STATELOG=1 SA_NO_RENDER=1 SA_NO_RECOMP=1 \
        SA_CALLS=8C643ED8 SA_CALLS_MAX=100000 SA_LAG_TRACE=1
    run "$g/places" $LAG_CLOCK_BOT_FIELDS SA_FAST=1 SA_RTC_BASE=2400000000 SA_VMU=fresh SA_NO_RENDER=1 SA_LAGSTEP=4 \
        SA_LAGSTEP_PATTERN=1 SA_LAG_TRACE=1 SA_WARP="$LAG_CLOCK_BOT"
    run "$g/demo" $LAG_CLOCK_DEMO_FIELDS SA_FAST=1 SA_RTC_BASE=2400000000 SA_VMU=fresh SA_NO_RENDER=1 SA_LAGSTEP=4 \
        SA_LAGSTEP_PATTERN=1 SA_LAG_TRACE=1
    local endl steps fired missed nl own demo old
    # a cadence line comes after its field and only when something changed: a picture's line is right when the game was in
    # play before its field, or came into play in it ("frame F + 1")
    own=$(awk '
        function list(l) { return l == 35 || l == 36 || l == 37 || (l >= 39 && l <= 42) }
        $1 == "cadence:" { if (wait && !($3 + 0 == wait && $21 == 1)) bad++
                           wait = 0; lv = $11 + 0; play = $21 + 0; if ($15 == "F") seen[lv] = 1 }
        $1 == "lag:" && $2 == "third" { if (wait) bad++; wait = play ? 0 : $3 + 1; n[lv]++; if (list(lv)) bad++ }
        END { if (wait) bad++; for (l = 35; l <= 41; l++) s += seen[l]; printf "%d %d %d", bad, n[38], s }' "$g/places/out.txt")
    case $own in "0 "[1-9][0-9]*" 7") ;;
        *) why="$why; places with a pace of their own: wrong pictures, Sand Hill's lag pictures, places seen: $own (want 0, 10+, 7)" ;;
    esac
    bot_done "$g/places" || why="$why; places: $(bot_said "$g/places")"
    # the demonstration: its third steps, Sonic's deaths (level state 6), times the act began to run, times he came to its end
    demo=$(awk '$1 == "lag:" && $2 == "third" { n++ }
                $1 == "cadence:" && $23 == 1 && $9 == 4 && $11 == 4 { if ($15 == "6") d++; if ($15 == "F") r++; if ($15 == "D") e++ }
                END { printf "%d %d %d %d", n, d, r, e }' "$g/demo/out.txt")
    [ "$demo" = "0 0 1 1" ] ||
        why="$why; the title's demonstration of Speed Highway: third steps, deaths, starts, ends: $demo (want 0 0 1 1)"
    old=$(cat "$g/places/out.txt" "$g/demo/out.txt" | grep -c '^lagtrace: .* want 1')
    [ "$old" = 0 ] || why="$why; after $old fields a wish of a field before still stood"
    endl=$(grep -m1 '^lag: end ' "$rec/out.txt")
    steps=$(echo "$endl" | sed -n 's/.* steps \([0-9]*\) .*/\1/p')
    fired=$(echo "$endl" | sed -n 's/.* fired \([0-9]*\) .*/\1/p')
    missed=$(echo "$endl" | sed -n 's/.* missed \([0-9]*\) .*/\1/p')
    nl=$(grep -c '^lag: third ' "$lw")
    [ -n "$steps" ] && [ "$steps" -ge 300 ] && [ "$fired" = "$steps" ] && [ "$missed" = 0 ] && [ "$nl" = "$steps" ] ||
        why="$why; recording: ${endl:-no lag: end line}, $nl lines (want 300+ steps, all fired, 0 missed, a line each)"
    grep -q '^lag: mode 4 effective 4 code ok step 2' "$lw" && [ "$(grep -c '^lag: mode ' "$lw")" = 1 ] ||
        why="$why; recording: not one mode 4 line"
    ! grep -q '^lag: f' "$lw" || why="$why; recording: a line of the older rules: $(grep -m1 '^lag: f' "$lw")"
    # (with the apps' other rules on, --with, too: every picture of Sky Deck act 3 is late enough on the simulated console
    # with them as well. A rule that leaves out so much that one is not would move the number, not the game: the simulated
    # times are the CPU's instructions)
    [ "$steps" = "$LAG_CLOCK_STEPS" ] || why="$why; recording: $steps lag pictures (the reference: $LAG_CLOCK_STEPS)"
    [ "$(wc -l < "$rec/state.txt")" -eq $LAG_FIELDS ] || why="$why; recording: $(wc -l < "$rec/state.txt") state lines"
    [ ${#WITH[@]} != 0 ] || [ "$(tail -1 "$rec/state.txt")" = "$LAG_CLOCK_LAST" ] || # (--with: another hash of main RAM)
        why="$why; recording: $(tail -1 "$rec/state.txt") (the reference: $LAG_CLOCK_LAST)"
    for k in recomp interp; do
        l=$(replay_line "$g/$k")
        case $l in "replay: OK"*"lag switches (0 bad)"*) ;;
            *) why="$why; $k: ${l:-no verdict (exit $(rc_of "$g/$k"))}" ;; esac
        lines_same "$rec" "$g/$k" || why="$why; $k state lines != the recording's"
    done
    for k in lost moved; do
        grep -q 'replay lag MISMATCH' "$g/plant-$k/out.txt" && [ "$(rc_of "$g/plant-$k")" != 0 ] ||
            why="$why; the planted fault '$k' was not found"
    done
    # the sound server picture by picture: a picture's decision raises the count of pictures in its first field; its server's
    # run lies between that field's end and the end of the next picture's first field. Pictures that follow each other
    # at once (2 fields, or 3 with the step) must have exactly one; by kind, and by the kind of the one before
    local srv
    srv=$(awk '
        $1 == "lagtrace:" { for (i = 2; i < NF; i++) { if ($i == "steps") s = $(i + 1) + 0; if ($i == "pictures") p = $(i + 1) + 0 }
                            f = $3 + 0; if (p == lp + 1 && lp >= 0) { n++; at[n] = f; third[n] = s > ls } lp = p; ls = s }
        $1 == "call:" && $6 == "8C643ED8" { c[$3 + 0]++ }
        BEGIN { lp = -1 }
        END { for (i = 2; i < n; i++) if (at[i + 1] - at[i] == 2 + third[i]) {
                  r = 0; for (f = at[i] + 1; f <= at[i + 1]; f++) r += c[f]
                  k = (third[i - 1] ? 3 : 2) "" (third[i] ? 3 : 2); all[k]++; if (r != 1) { bad++; if (!first) first = at[i] } }
              printf "%d %d %d %d %d %d", bad, first, all["22"], all["23"], all["32"], all["33"] }' "$g/interp/out.txt")
    set -- $srv
    [ "${1:-1}" = 0 ] && [ "${3:-0}" -ge 100 ] && [ "${4:-0}" -ge 50 ] && [ "${5:-0}" -ge 50 ] && [ "${6:-0}" -ge 50 ] ||
        why="$why; pictures without exactly one run of the sound server: ${1:-?} (first in field ${2:-?}); pictures seen 2 after 2: ${3:-0}, 3 after 2: ${4:-0}, 2 after 3: ${5:-0}, 3 after 3: ${6:-0}"
    if [ -z "$why" ]; then
        ok "lag-clock: mode 4, $steps lag pictures, a line each, all fired; the sound server once in each picture" \
           "(2 steps after 2: $3, 3 after 2: $4, 2 after 3: $5, 3 after 3: $6); both planted faults found;" \
           "none in the places with a pace of their own (Sand Hill $(echo $own | cut -d' ' -f2)) and in the title's demonstration;" \
           "$(replay_line "$g/recomp" | sed 's/ \[.*//'); state lines equal on both engines ($LAG_FIELDS)"
    else fail "lag-clock:${why#;}"; fi
}

gate_movie_pace() {
    local g=$OUTDIR/movie-pace why= x n name
    need movie-pace "$TRACE/play3b_log.txt" "$TRACE/movie1_log.txt" || return
    mkdir -p "$g"
    for x in "play3b 800" "movie1 7100"; do
        name=${x% *}
        n=${x#* }
        local r=SA_REPLAY="$(cygpath -m "$TRACE/${name}_log.txt")"
        RUN_EXE=$FAST_REF_EXE side "$g/$name-exact" "$n" "$r" SA_NO_RENDER=1 SA_MOVIELOG=ml.txt
        run "$g/$name-fast" "$n" "$r" SA_NO_RENDER=1 SA_MOVIELOG=ml.txt SA_FAST=1
        grep -q '^fast: fast mode on' "$g/$name-exact/out.txt" &&
            why="$why; $name: the exact run ran in fast mode (--exe links an untimed set: set FAST_REF_EXE)"
        grep -q '^fast: watchdog' "$g/$name-fast/out.txt" && why="$why; $name: a watchdog line"
        python -I "$(cygpath -m "$REPO/tools/reports/movie_pace.py")" "$(cygpath -m "$g/$name-exact/ml.txt")" \
            "$(cygpath -m "$g/$name-fast/ml.txt")" "$name" > "$g/$name.txt" 2>&1 ||
            why="$why; $(grep -h 'FAIL' "$g/$name.txt" | sed 's/^ *//' | tr '\n' ' ')"
    done
    if [ -z "$why" ]; then
        ok "movie-pace: $(grep -h 'distinct\|same order' "$g/play3b.txt" "$g/movie1.txt" | sed 's/^ *//; s/ ok  : /: /' |
            tr '\n' ';' | sed 's/;$//')"
    else fail "movie-pace:${why#;}"; fi
}

gate_test_build() { # gate_test_build NAME CFLAG: movie1 on a test build, recompiled == interpreter
    local name=$1 flag=$2 g=$OUTDIR/$1 why= nshc=0 ng2=0
    need "$name" "$TRACE/movie1_log.txt" || return
    mkdir -p "$g"
    build "$g/runner.exe" "$flag" || { fail "$name: the $flag build failed"; return; }
    local r
    r=SA_REPLAY="$(cygpath -m "$TRACE/movie1_log.txt")"
    [ "$name" != native-exits ] ||
        RUN_EXE=$g/runner.exe side "$g/interp" 15000 "$r" SA_NO_RENDER=1 SA_STATELOG=1 SA_NO_RECOMP=1
    RUN_EXE=$g/runner.exe run "$g/recomp" 15000 "$r" SA_NO_RENDER=1 SA_STATELOG=1
    case $(replay_line "$g/recomp") in "replay: OK, 5 of 5"*) ;; *) why="$why; $(replay_line "$g/recomp")" ;; esac
    if [ "$name" = native-exits ]; then
        lines_same "$g/recomp" "$g/interp" || why="$why; recompiled != interpreter"
    else
        local m
        m=$(grep -c '^selftest MISMATCH' "$g/recomp/out.txt")
        [ "$m" = 0 ] || why="$why; $m selftest mismatches"
        # the self-tests' report lines: the division helpers' (shc_*) must be there (the flag reached the build);
        # game_native2's (g2_*) appear once one of its blocks ran
        nshc=$(grep -c '^selftest shc_' "$g/recomp/out.txt")
        ng2=$(grep -c '^selftest g2_' "$g/recomp/out.txt")
        [ "$nshc" -gt 0 ] || why="$why; no selftest lines of the SHC division helpers"
    fi
    if [ -z "$why" ]; then ok "$name: movie1 5/5$( [ "$name" = native-exits ] && echo ", recompiled == interpreter (15,000 lines)" || echo ", no selftest mismatch ($nshc shc, $ng2 g2 report lines)")"
    else fail "$name:${why#;}"; fi
}

gate_walk_fuzz() { # the forged test of the searches in closed form, on --exe and on FAST_REF_EXE when set
    local g=$OUTDIR/walk-fuzz why= x name exe sum
    mkdir -p "$g"
    for x in "runner|$EXE" ${FAST_REF_EXE:+"ref|$FAST_REF_EXE"}; do
        name=${x%%|*}
        exe=${x#*|}
        RUN_EXE=$exe run "$g/$name" 1 SA_WALK_FUZZ=200000
        EMPTY= # the test exits after boot, before the run's "recomp blocks" line: it drives the natives itself
        [ "$(rc_of "$g/$name")" = 0 ] || why="$why; $name: exit $(rc_of "$g/$name")"
        grep -q '^walk fuzz: 200000 cases per walk, mask \([0-9]*\) (built \1), plant 0$' "$g/$name/out.txt" ||
            why="$why; $name: $(grep -m1 '^walk fuzz: [0-9]* cases' "$g/$name/out.txt" || echo 'no walk fuzz line')"
        sum=$(grep -m1 '^walk fuzz: [0-9]* mismatches' "$g/$name/out.txt")
        [ "$sum" = "walk fuzz: 0 mismatches (0 needless declines, 0 RAM changes), 0 cells under 1000 in a mode" ] ||
            why="$why; $name: ${sum:-no summary line}"
    done
    if [ -z "$why" ]; then
        ok "walk-fuzz: 200,000 forged cases per search$( [ -n "$FAST_REF_EXE" ] && echo " on both runners"), 0 mismatches;" \
           "answered $(grep -h '^walk fuzz [a-z0-9_]*: ' "$g/runner/out.txt" | sed 's/^walk fuzz \([a-z0-9_]*\): .*answered \([0-9]*\).*/\1 \2/' |
               tr '\n' ',' | sed 's/,$//; s/,/, /g')"
    else fail "walk-fuzz:${why#;}"; fi
}

# called-forms: Sonic in Sky Deck act 3, and Final Egg act 2 and Speed Highway act 3 behind it
CALLED_CHAIN="0:6,2@900;10,1@900;4,2@900"
CALLED_LEAST=30 # forms that must have come up
gate_called_forms() { # the natives' called forms: samples beside the interpreter, whole runs through them, planted faults
    local g=$OUTDIR/called-forms why= k n sum changed found=
    local e=(SA_FAST=1 SA_RTC_BASE=2400000000 SA_VMU=fresh SA_BOT_LIVES=1 SA_STATELOG=1 SA_NO_RENDER=1 SA_WHOLE=0)
    run "$g/plain" 200000 "${e[@]}" SA_WARP="$CALLED_CHAIN"
    if ! grep -q '^whole: key 0, ' "$g/plain/out.txt"; then
        skip "called-forms: the runner has no routines translated in one piece (--exe with one of the fast set, docs/BUILDING.md)"
        return
    fi
    side "$g/check" 200000 "${e[@]}" SA_WARP="${CALLED_CHAIN%%;*}" SA_CALLED_CHECK=1 SA_CALLED_FORGE=2 SA_CALLED_FIRST=2 \
        SA_CALLED_EVERY=8192
    side "$g/act" 200000 "${e[@]}" SA_WARP="${CALLED_CHAIN%%;*}"
    side "$g/all" 200000 "${e[@]}" SA_WARP="$CALLED_CHAIN" SA_CALLED_CHECK=2
    for k in 1 2 3 4 5; do
        side "$g/plant$k" 1200 SA_FAST=1 SA_RTC_BASE=2400000000 SA_PRESS_START40=1 SA_NO_RENDER=1 SA_WHOLE=0 \
            SA_CALLED_CHECK=1 SA_CALLED_FORGE=2 SA_CALLED_FIRST=1 SA_CALLED_EVERY=0 SA_CALLED_PLANT=$k
    done
    ended
    for k in plain check act all; do
        bot_done "$g/$k" || why="$why; $k: $(bot_said "$g/$k")"
        [ "$(rc_of "$g/$k")" = 0 ] || why="$why; $k: exit $(rc_of "$g/$k")"
    done
    same "$g/act/state.txt" "$g/check/state.txt" ||
        why="$why; the check changed the run at $(diff "$g/act/state.txt" "$g/check/state.txt" | grep -m1 -o '^[<>] state [0-9]*')"
    same "$g/plain/state.txt" "$g/all/state.txt" ||
        why="$why; every call through the forms: another game at $(diff "$g/plain/state.txt" "$g/all/state.txt" | grep -m1 -o '^[<>] state [0-9]*')"
    sum=$(grep '^called check: .* forms from ' "$g/check/out.txt")
    n=$(echo "$sum" | sed -n 's/^called check: \([0-9]*\) forms from .*, 0 differ$/\1/p')
    [ "${n:-0}" -ge $CALLED_LEAST ] || why="$why; samples: ${sum:-no summary line}$(grep -m1 ', form/reference:' "$g/check/out.txt" | cut -c1-200)"
    changed=$(sed -n 's/^called check: \([0-9]*\) of the calls from changed states, [0-9]* answered$/\1/p' "$g/check/out.txt")
    [ "${changed:-0}" -ge 1000 ] || why="$why; ${changed:-no} calls from changed states"
    for k in 1 2 3 4 5; do
        sum=$(sed -n 's/^called check: .* forms from .*, \([1-9][0-9]*\) differ$/\1/p' "$g/plant$k/out.txt")
        [ -n "$sum" ] || why="$why; the planted fault $k is not found"
        found="$found $sum"
    done
    if [ -z "$why" ]; then
        ok "called-forms: $(sed -n 's/^called check: \([0-9]* forms from [0-9]* places, [0-9]* calls\) tried, .*/\1/p' "$g/check/out.txt")" \
           "beside the interpreter, $changed of them from changed states, 0 differ; $(wc -l < "$g/all/state.txt") fields with every" \
           "call through the forms: the same lines; planted faults found (${found# })"
    else fail "called-forms:${why#;}"; fi
}

gate_water() { # a sheet of water as one thing: sessions off and on, on spoilt words and bent sheets, the interpreter beside it, planted faults
    local g=$OUTDIR/water why= x k name sum on part res= found= e how kept
    mkdir -p "$g"
    for x in $WATER_BOTS; do
        name=${x%%|*}
        e=(SA_FAST=1 SA_RTC_BASE=2400000000 SA_VMU=fresh SA_NO_RENDER=1 SA_BOT_LIVES=1 SA_WARP="${x#*|}")
        side "$g/$name-off" 1000000 "${e[@]}" SA_WATER_DIGEST=digest.txt
        side "$g/$name-on" 1000000 "${e[@]}" SA_WATER_DIGEST=digest.txt SA_WATER=31 SA_WATER_JUNK=1
        side "$g/$name-bentoff" 1000000 "${e[@]}" SA_WATER_DIGEST=digest.txt SA_WATER_BEND=53
        side "$g/$name-benton" 1000000 "${e[@]}" SA_WATER_DIGEST=digest.txt SA_WATER_BEND=53 SA_WATER=31 SA_WATER_JUNK=1
        side "$g/$name-mixed" 1000000 "${e[@]}" SA_WATER=31 SA_KEYMIX=1
        run "$g/$name-check" 1000000 "${e[@]}" SA_WATER=31 SA_WATER_CHECK=1 SA_WATER_FORGE=3 SA_WATER_BEND=151 SA_WATER_JUNK=1
        for k in off on mixed; do
            bot_lines "$g/$name-$k"
            bot_done "$g/$name-$k" || why="$why; $name $k: $(bot_said "$g/$name-$k")"
            [ "$(rc_of "$g/$name-$k")" = 0 ] || why="$why; $name $k: exit $(rc_of "$g/$name-$k")"
            [ $k = off ] || same "$g/$name-off/warpbot_common.txt" "$g/$name-$k/warpbot_common.txt" || why="$why; $name $k: warpbot lines differ"
        done
        same "$g/$name-off/digest.txt" "$g/$name-on/digest.txt" ||
            why="$why; $name: another game from making $(diff "$g/$name-off/digest.txt" "$g/$name-on/digest.txt" | grep -m1 -o '^[0-9]*') on"
        same "$g/$name-bentoff/digest.txt" "$g/$name-benton/digest.txt" ||
            why="$why; $name, bent sheets: another game from making $(diff "$g/$name-bentoff/digest.txt" "$g/$name-benton/digest.txt" | grep -m1 -o '^[0-9]*') on"
        same "$g/$name-off/digest.txt" "$g/$name-bentoff/digest.txt" && why="$why; $name: the bends changed nothing"
        grep -q '^fast: water' "$g/$name-off/out.txt" && why="$why; $name off: ran with it on"
        on=$(sed -n 's/^water: key 31, .* sheets renewed \([1-9][0-9]*\), near lists [1-9].*/\1/p' "$g/$name-on/out.txt")
        part=$(sed -n 's/^water: key [0-9]*, .* sheets renewed \([1-9][0-9]*\), .*/\1/p' "$g/$name-mixed/out.txt")
        [ -n "$on" ] && [ -n "$part" ] && [ "$part" -lt "$on" ] || why="$why; $name: ${on:-no} sheets renewed, ${part:-none} while mixed"
        grep -q '^keymix: pattern .* water' "$g/$name-mixed/out.txt" && grep -q '^keymix: OK: ' "$g/$name-mixed/out.txt" ||
            why="$why; $name mixed: $(grep -m1 '^keymix: FAULT' "$g/$name-mixed/out.txt" || echo it was not mixed)"
        sum=$(sed -n 's/^water check: \(OK\|FAULT\): \([1-9][0-9]* answers, [1-9][0-9]* forged, [0-9]* mismatches\).*/\2/p' "$g/$name-check/out.txt")
        [ "$(rc_of "$g/$name-check")" = 0 ] && case $sum in *", 0 mismatches") ;; *) false ;; esac ||
            why="$why; $name beside the interpreter: exit $(rc_of "$g/$name-check"), ${sum:-no summary line}"
        grep -q '^water check: near lists handed back in the middle: [1-9][0-9]* full, [1-9][0-9]* behind the call, [1-9]' "$g/$name-check/out.txt" ||
            why="$why; $name: an exit in the middle of the near list was never reached"
        [ $name != tails ] || grep -q '^water check: [1-9][0-9]* forged flights refused' "$g/$name-check/out.txt" ||
            why="$why; $name: no forged question of a flight was answered"
        res="$res; $name $(wc -l < "$g/$name-on/digest.txt") makings equal, $on sheets renewed ($part while mixed), $sum"
        rm -f "$g/$name"-*/digest.txt
    done
    # the fight to its end, and what comes after it
    e=(SA_FAST=1 SA_RTC_BASE=2400000000 SA_VMU=fresh SA_NO_RENDER=1)
    # (seed 9: with many others the bot never hits him. If the game's course changes and it says "not won", look for another seed)
    run "$g/won-record" 1000000 "${e[@]}" SA_BOT_LIVES=1 SA_BOT_SEED=9 SA_WARP="0:17,0@5200" SA_FRAMELOG=.
    for k in off on; do
        x=0; [ $k = off ] || x=31
        side "$g/won-$k" 12000 "${e[@]}" SA_REPLAY="$(cygpath -m "$g/won-record/log.txt")" SA_WATER_WIN=1 SA_WATER=$x \
            SA_WATER_DIGEST=digest.txt SA_PVRHASH=pictures.txt
    done
    ended
    sum=$(sed -n 's/^water fight: won at making \([0-9]*\), then level \([0-9]*\) act [0-9]*.*/\1 \2/p' "$g/won-on/out.txt")
    [ -n "$sum" ] && [ "$sum" = "$(sed -n 's/^water fight: won at making \([0-9]*\), then level \([0-9]*\) act [0-9]*.*/\1 \2/p' "$g/won-off/out.txt")" ] ||
        why="$why; the fight's end: $(grep -m1 '^water fight: ' "$g/won-on/out.txt" || echo no line of it), with it off: $(grep -m1 '^water fight: ' "$g/won-off/out.txt" || echo none)"
    for k in digest pictures; do
        [ -s "$g/won-off/$k.txt" ] && same "$g/won-off/$k.txt" "$g/won-on/$k.txt" || why="$why; the fight won: another $k file"
    done
    res="$res; the fight won at making ${sum%% *}, then level ${sum##* }: $(wc -l < "$g/won-on/digest.txt") makings and $(wc -l < "$g/won-on/pictures.txt") pictures equal"
    e=(SA_FAST=1 SA_RTC_BASE=2400000000 SA_VMU=fresh SA_NO_RENDER=1 SA_BOT_LIVES=1 SA_WARP="2:17,0@1500" SA_WATER=31 SA_WATER_CHECK=1)
    kept=$EMPTY
    for k in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20 21 22 23 24 25 26; do
        case $k in 8|12|13) how="SA_WATER_BEND=61" ;; 3|20|24|26) how="SA_WATER_FORGE=3" ;; 7) how="SA_WATER_FORGE=12" ;; 16) how="SA_WARP=2:9,0@1500" ;; 17) how="SA_WARP=2:17,0@300;4,1@300" ;; *) how="SA_WATER_SEED=1" ;; esac
        side "$g/plant$k" 1000000 "${e[@]}" $how SA_WATER_PLANT=$k
    done
    ended
    EMPTY=$kept # (these runs end at the fault, before a run's "recomp blocks" line)
    for k in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20 21 22 23 24 25 26; do
        [ "$(rc_of "$g/plant$k")" = 9 ] && grep -q "^water check: FAULT: the planted fault $k is found" "$g/plant$k/out.txt" ||
            why="$why; the planted fault $k is not found"
        found="$found $k"
    done
    if [ -z "$why" ]; then ok "water: the same game$res; planted faults found (${found# })"
    else fail "water:${why#;}"; fi
}

gate_trifar() { # the sphere query's far triangles: forged cases, planted faults, sessions with the rule off and on
    local g=$OUTDIR/trifar why= x k name sum res= found= e
    mkdir -p "$g"
    side "$g/forged" 1 SA_TRIFAR_FUZZ=400000
    for k in 1 2 3 4 5 6 7 8 9; do
        side "$g/plant$k" 1 SA_TRIFAR_FUZZ=60000 SA_TRIFAR_PLANT=$k
    done
    ended
    sum=$(grep -m1 '^tri fuzz: [0-9-]* mismatches$' "$g/forged/out.txt")
    [ "$(rc_of "$g/forged")" = 0 ] && [ "$sum" = "tri fuzz: 0 mismatches" ] ||
        why="$why; forged cases: exit $(rc_of "$g/forged"), ${sum:-no summary line}"
    EMPTY= # as walk-fuzz: these runs exit after boot, before the run's "recomp blocks" line
    for k in 1 2 3 4 5 6 7 8 9; do
        sum=$(grep -m1 '^tri fuzz: [1-9][0-9]* mismatches$' "$g/plant$k/out.txt")
        [ "$(rc_of "$g/plant$k")" = 1 ] && [ -n "$sum" ] || why="$why; the planted fault $k is not found"
        found="$found$(echo "$sum" | sed 's/.*: \([0-9]*\) .*/ \1/')"
    done
    for x in $TRIFAR_BOTS; do
        name=${x%%|*}
        e=(SA_FAST=1 SA_RTC_BASE=2400000000 SA_NO_RENDER=1 SA_STATELOG=1 SA_STATELOG_REGS=1 SA_BOT_LIVES=1 SA_WARP="${x#*|}")
        side "$g/$name-off" 1000000 "${e[@]}"
        run "$g/$name-on" 1000000 "${e[@]}" SA_TRIFAR=1
        for k in off on; do # every column but the CPU's, whose hash has the instruction count in it
            sed -n 's/^\(state [0-9]* \)[0-9A-F]* /\1/p; /^regs /p' "$g/$name-$k/out.txt" > "$g/$name-$k/common.txt"
            bot_lines "$g/$name-$k"
            bot_done "$g/$name-$k" || why="$why; $name $k: $(bot_said "$g/$name-$k")"
            [ "$(grep -c '^regs ' "$g/$name-$k/common.txt")" -gt 1000 ] || why="$why; $name $k: no register lines"
        done
        same "$g/$name-off/common.txt" "$g/$name-on/common.txt" ||
            why="$why; $name: off and on differ from $(diff "$g/$name-off/common.txt" "$g/$name-on/common.txt" | grep -m1 -o '^[<>] [a-z]* [0-9]*')"
        same "$g/$name-off/warpbot_common.txt" "$g/$name-on/warpbot_common.txt" || why="$why; $name: warpbot lines differ"
        grep -q '^fast: trifar on' "$g/$name-off/out.txt" && why="$why; $name off: ran with the rule on"
        sum=$(sed -n 's/^fast: trifar: \([0-9]* candidate triangles run, [1-9][0-9]* stepped over\)$/\1/p' "$g/$name-on/out.txt")
        [ -n "$sum" ] || why="$why; $name: nothing stepped over"
        res="$res; $name $(grep -c '^state ' "$g/$name-on/common.txt") fields equal, $sum"
    done
    if [ -z "$why" ]; then
        ok "trifar: 400,000 forged triangles, 50,000 forged lists, 0 mismatches; planted faults found (${found# })$res"
    else fail "trifar:${why#;}"; fi
}

gate_objfar() { # the placed objects that are far away: sessions off, on and mixed, then the game's search beside it, planted faults
    local g=$OUTDIR/objfar why= x k name sum left part res= found= e st said
    st=$(cygpath -m "$REPO/tools/research/stephash_cmp.py")
    mkdir -p "$g"
    for x in $OBJFAR_BOTS; do
        name=${x%%|*}
        e=(SA_FAST=1 SA_RTC_BASE=2400000000 SA_NO_RENDER=1 SA_BOT_LIVES=1 SA_WARP="${x#*|}")
        side "$g/$name-off" 1000000 "${e[@]}" SA_STEPHASH=steps.txt
        side "$g/$name-on" 1000000 "${e[@]}" SA_STEPHASH=steps.txt SA_OBJFAR=1
        side "$g/$name-mixed" 1000000 "${e[@]}" SA_STEPHASH=steps.txt SA_OBJFAR=1 SA_KEYMIX=1
        run "$g/$name-check" 1000000 "${e[@]}" SA_OBJFAR=1 SA_OBJFAR_CHECK=1 SA_OBJFAR_TOUR=9 SA_OBJFAR_JUMP=457 SA_OBJFAR_JUMP2=337 \
            SA_OBJFAR_HIDE=501 SA_OBJFAR_KILL=61 SA_OBJFAR_RESTART=1201 SA_OBJFAR_SEED=101
        for k in off on mixed; do
            bot_lines "$g/$name-$k"
            bot_done "$g/$name-$k" || why="$why; $name $k: $(bot_said "$g/$name-$k")"
            [ "$(rc_of "$g/$name-$k")" = 0 ] || why="$why; $name $k: exit $(rc_of "$g/$name-$k")"
            [ $k != off ] || continue
            same "$g/$name-off/warpbot_common.txt" "$g/$name-$k/warpbot_common.txt" || why="$why; $name $k: warpbot lines differ"
            python -I "$st" "$(cygpath -m "$g/$name-off/steps.txt")" "$(cygpath -m "$g/$name-$k/steps.txt")" > "$g/$name-$k/steps.cmp" 2>&1 ||
                why="$why; $name: another game with the rule $k ($g/$name-$k/steps.cmp)"
        done
        grep -q '^fast: objfar on' "$g/$name-off/out.txt" && why="$why; $name off: ran with the rule on"
        grep -q '^keymix: pattern .* objfar' "$g/$name-mixed/out.txt" && grep -q '^keymix: OK: ' "$g/$name-mixed/out.txt" ||
            why="$why; $name mixed: $(grep -m1 '^keymix: FAULT' "$g/$name-mixed/out.txt" || echo the rule was not mixed)"
        left=$(sed -n 's/^fast: objfar: \([1-9][0-9]*\) placed objects passed over, .*/\1/p' "$g/$name-on/out.txt")
        part=$(sed -n 's/^fast: objfar: \([1-9][0-9]*\) placed objects passed over, .*/\1/p' "$g/$name-mixed/out.txt")
        [ -n "$left" ] && [ -n "$part" ] && [ "$part" -lt "$left" ] || why="$why; $name: ${left:-no} places passed over, ${part:-none} while mixed"
        said=$(grep '^objfar check: \(OK\|FAULT\)' "$g/$name-check/out.txt" | tr -d '\r')
        [ "$(rc_of "$g/$name-check")" = 0 ] && case $said in "objfar check: OK: "*) ;; *) false ;; esac ||
            why="$why; $name beside the game's search: exit $(rc_of "$g/$name-check"), ${said:-no summary line}"
        bot_done "$g/$name-check" || why="$why; $name beside the game's search: $(bot_said "$g/$name-check")"
        grep -q '^objfar check: [1-9][0-9]* jumps, .*, [1-9][0-9]* places killed, [1-9][0-9]* restarts' "$g/$name-check/out.txt" ||
            why="$why; $name beside the game's search: nothing was thrown, killed or started again"
        res="$res; $name $(grep -c '^E ' "$g/$name-on/steps.txt") steps equal, ${left:-no} places passed over ($part while mixed), ${said#objfar check: OK: }"
        # in the races a step without the other player hides 3 and 13, so an act of Sonic's that changes finds those. Fault 2 alone
        # harms no real stage: the reset comes at each start, and another list has another length or table (tests/run.sh objfar finds it)
        [ $name != tails ] || for k in 1 3 4 5 6 13; do
            case $k in 3|13) x="0:1,0@1500" ;; *) x="2:2,2@900;8,2@900" ;; esac
            run "$g/plant$k" 1000000 "${e[@]}" SA_WARP="$x" SA_OBJFAR=1 SA_OBJFAR_CHECK=1 SA_OBJFAR_TOUR=9 \
                SA_OBJFAR_JUMP=457 SA_OBJFAR_JUMP2=337 SA_OBJFAR_HIDE=501 SA_OBJFAR_KILL=61 SA_OBJFAR_RESTART=401 SA_OBJFAR_PLANT=$k
            sum=$(sed -n 's/^objfar check: FAULT: .* \([1-9][0-9]*\) mismatches.*/\1/p' "$g/plant$k/out.txt")
            [ "$(rc_of "$g/plant$k")" = 8 ] && [ -n "$sum" ] || why="$why; the planted fault $k is not found"
            found="$found ${sum:-0}"
        done
        rm -f "$g/$name"-*/steps.txt
    done
    if [ -z "$why" ]; then ok "objfar: the same game$res; planted faults found (${found# })"
    else fail "objfar:${why#;}"; fi
}

gate_hidden() { # the work of a step that is not drawn: every row forged, planted faults, sessions shadowed, off and on
    local g=$OUTDIR/hidden why= x k name sum res= found= e img part
    mkdir -p "$g"
    img=$(cygpath -m "$g/images")
    python -I "$(cygpath -m "$REPO/tools/recomp/hiddentab.py")" images --gdi "$GDI_W" --content "$CONTENT_W" \
        --work "$(cygpath -m "$REPO/build/hidden")" --out "$img" > "$g/images.txt" 2>&1 ||
        { fail "hidden: the programs of the disc could not be read ($g/images.txt)"; return; }
    run "$g/forged" 1 SA_HIDDEN_FORGE="$img"
    ! grep -q '^hidden forge: this runner has no table' "$g/forged/out.txt" ||
        { skip "hidden: needs the table source/recomp/hidden_table.inc in the runner (tools/make_set.sh makes it)"; return; }
    sum=$(grep -m1 '^hidden forge: [0-9]* mismatches' "$g/forged/out.txt")
    [ "$(rc_of "$g/forged")" = 0 ] && case $sum in "hidden forge: 0 mismatches:"*) ;; *) false ;; esac &&
        grep -q '^hidden forge: .* rows (0 of the table never came up, 0 never accepted)' "$g/forged/out.txt" &&
        grep -q '^hidden forge: [0-9]* vertex welds, the first inverse left out of [1-9][0-9]*, [1-9][0-9]* of.*, [1-9][0-9]* followed' \
            "$g/forged/out.txt" ||
        why="$why; forged cases: exit $(rc_of "$g/forged"), ${sum:-no summary line}"
    for k in 1 2 3 4 6 7 8 9 10 11; do
        run "$g/plant$k" 1 SA_HIDDEN_FORGE="$img" SA_HIDDEN_PLANT=$k
        sum=$(grep -m1 '^hidden forge: [1-9][0-9]* mismatches' "$g/plant$k/out.txt")
        [ "$(rc_of "$g/plant$k")" = 1 ] && [ -n "$sum" ] || why="$why; the planted fault $k is not found"
        found="$found$(echo "$sum" | sed 's/hidden forge: \([0-9]*\) .*/ \1/')"
    done
    EMPTY= # as walk-fuzz: these runs exit after boot, before the run's "recomp blocks" line
    for x in $HIDDEN_BOTS; do
        name=${x%%|*}
        e=(SA_FAST=1 SA_RTC_BASE=2400000000 SA_VMU=fresh SA_NO_RENDER=1 SA_BOT_LIVES=1 SA_WARP="${x#*|}")
        run "$g/$name-shadow" 1000000 "${e[@]}" SA_NO_RECOMP=1 SA_HIDDEN_SHADOW=1
        sum=$(grep -m1 '^hidden shadow: [0-9]* mismatches' "$g/$name-shadow/out.txt")
        [ "$(rc_of "$g/$name-shadow")" = 0 ] && case $sum in "hidden shadow: 0 mismatches:"*) ;; *) false ;; esac ||
            why="$why; $name shadowed: exit $(rc_of "$g/$name-shadow"), ${sum:-no summary line}"
        grep -q "^hidden shadow: [1-9][0-9]* judged calls without a piece inside, [1-9][0-9]* returns from a scene's wait" \
            "$g/$name-shadow/out.txt" || why="$why; $name shadowed: no judged call or no scene's wait came up"
        e+=(SA_STATELOG=1 SA_STATELOG_REGS=1 SA_HIDDEN_MASK=1)
        side "$g/$name-off" 1000000 "${e[@]}"
        side "$g/$name-on" 1000000 "${e[@]}" SA_HIDDEN=1
        side "$g/$name-mixed" 1000000 "${e[@]}" SA_HIDDEN=1 SA_KEYMIX=1
        run "$g/$name-drawn" 1000000 "${e[@]}" SA_HIDDEN=1 SA_HIDDEN_PLANT=5
        for k in off on mixed drawn; do # every column but the CPU's, whose hash has the instruction count in it; its registers
            sed -n 's/^\(state [0-9]* \)[0-9A-F]* /\1/p;/^regs /p' "$g/$name-$k/out.txt" > "$g/$name-$k/common.txt"
            bot_lines "$g/$name-$k"
        done
        # --with: the mixed run turns those switches over too, and what a model left out sends to the TA with them
        [ ${#WITH[@]} = 0 ] || for k in off on mixed drawn; do sed -i 's/ ta [0-9A-F]*//' "$g/$name-$k/common.txt"; done
        for k in off on mixed; do
            bot_done "$g/$name-$k" || why="$why; $name $k: $(bot_said "$g/$name-$k")"
            [ $k = off ] || same "$g/$name-off/common.txt" "$g/$name-$k/common.txt" ||
                why="$why; $name: off and $k differ from $(diff "$g/$name-off/common.txt" "$g/$name-$k/common.txt" | grep -m1 -o '^[<>] [a-z]* [0-9]*')"
            same "$g/$name-off/warpbot_common.txt" "$g/$name-$k/warpbot_common.txt" || why="$why; $name $k: warpbot lines differ"
        done
        grep -q '^keymix: pattern .* hidden_draw' "$g/$name-mixed/out.txt" && grep -q '^keymix: OK: ' "$g/$name-mixed/out.txt" ||
            why="$why; $name mixed: $(grep -m1 '^keymix: FAULT' "$g/$name-mixed/out.txt" || echo the rule was not mixed)"
        part=$(sed -n 's/^fast: hidden: \([1-9][0-9]*\) pieces left out, .*/\1/p' "$g/$name-mixed/out.txt")
        same "$g/$name-off/common.txt" "$g/$name-drawn/common.txt" && why="$why; $name: the planted fault 5 is not found"
        grep -q '^fast: hidden on' "$g/$name-off/out.txt" && why="$why; $name off: ran with the rule on"
        sum=$(sed -n 's/^fast: hidden: \([1-9][0-9]*\) pieces left out, .*, \([1-9][0-9]*\) inverses left out$/\1 pieces and \2 inverses/p' \
            "$g/$name-on/out.txt")
        [ "$sum" = "$(sed -n 's/^hidden shadow: .* \([0-9]*\) pieces left out by .*/\1/p' "$g/$name-shadow/out.txt") pieces and $(
            sed -n 's/^hidden shadow: vertex welds: \([0-9]*\) first inverses left out .*/\1/p' "$g/$name-shadow/out.txt") inverses" ] ||
            why="$why; $name: ${sum:-nothing} left out, not what the shadow counted"
        [ "${part:-0}" -gt 0 ] && [ "$part" -lt "${sum%% *}" ] || why="$why; $name mixed: ${part:-no} pieces left out"
        res="$res; $name $(grep -c '^state ' "$g/$name-on/common.txt") fields equal, $sum left out ($part pieces while mixed)"
    done
    if [ -z "$why" ]; then
        ok "hidden: $(sed -n 's/^hidden forge: \([0-9]* programs, [0-9]* rows\) .*), \([0-9]* cases\) accepted.*/\1, \2/p' "$g/forged/out.txt")," \
           "0 mismatches; planted faults found (${found# })$res"
    else fail "hidden:${why#;}"; fi
}

gate_tails_once() { # Tails drawn once: sessions with him, the rule off, on and mixed, then planted faults
    local g=$OUTDIR/tails-once why= x k ks name sum lists res= found= e more n
    local cmp st
    cmp=$(cygpath -m "$REPO/tools/research/tailsonce.py")
    st=$(cygpath -m "$REPO/tools/research/stephash_cmp.py")
    mkdir -p "$g"
    for x in $TAILS_BOTS; do
        IFS='|' read -r name x sum <<< "$x"
        IFS=, read -r -a more <<< "$sum"
        e=(SA_FAST=1 SA_RTC_BASE=2400000000 SA_NO_RENDER=1 SA_BOT_LIVES=1 SA_STEPHASH=steps.txt SA_TAILS_LISTS=lists.bin
           SA_WARP="$x" "${more[@]}")
        case $name in follows) e+=(SA_WARP_FOLLOWER=1) ;; esac
        ks="off on mixed"
        [ $name != all ] || ks="off on" # mixed, those rules would change the pictures too
        side "$g/$name-off" 1000000 "${e[@]}"
        side "$g/$name-on" 1000000 "${e[@]}" SA_TAILS_ONCE=1 SA_TAILS_CHECK=1
        [ $name = all ] || side "$g/$name-mixed" 1000000 "${e[@]}" SA_TAILS_ONCE=1 SA_KEYMIX=1
        ended
        for k in $ks; do
            bot_lines "$g/$name-$k"
            bot_done "$g/$name-$k" || why="$why; $name $k: $(bot_said "$g/$name-$k")"
            [ "$(rc_of "$g/$name-$k")" = 0 ] || why="$why; $name $k: exit $(rc_of "$g/$name-$k")"
            [ $k != off ] || continue
            same "$g/$name-off/warpbot_common.txt" "$g/$name-$k/warpbot_common.txt" || why="$why; $name $k: warpbot lines differ"
            python -I "$st" "$(cygpath -m "$g/$name-off/steps.txt")" "$(cygpath -m "$g/$name-$k/steps.txt")" > "$g/$name-$k/steps.cmp" 2>&1 ||
                why="$why; $name: another game with the rule $k ($g/$name-$k/steps.cmp)"
            python -I "$cmp" "$(cygpath -m "$g/$name-off/lists.bin")" "$(cygpath -m "$g/$name-$k/lists.bin")" > "$g/$name-$k/lists.cmp" 2>&1 ||
                why="$why; $name $k: $(tail -1 "$g/$name-$k/lists.cmp" | tr -d '\r')"
        done
        grep -q '^fast: tails once on' "$g/$name-off/out.txt" && why="$why; $name off: ran with the rule on"
        grep -q '^tails check: OK' "$g/$name-on/out.txt" || why="$why; $name on: $(grep -m1 '^tails check' "$g/$name-on/out.txt" || echo no check)"
        sum=$(sed -n 's/^fast: tails once: \([1-9][0-9]*\) models left out, .*/\1/p' "$g/$name-on/out.txt")
        if [ $name = all ]; then
            [ -n "$sum" ] || why="$why; $name: no models left out"
            for k in "trifar on" "unseen on" "hidden on" "objfar on" "water 31"; do
                grep -q "^fast: $k" "$g/$name-on/out.txt" || why="$why; $name: no line fast: $k"
            done
            res="$res; $name $(grep -c '^E ' "$g/$name-on/steps.txt") steps, ${sum:-no} models left out"
            rm -f "$g/$name"-*/lists.bin
            continue
        fi
        grep -q '^keymix: pattern .* tails_once' "$g/$name-mixed/out.txt" && grep -q '^keymix: OK: ' "$g/$name-mixed/out.txt" ||
            why="$why; $name mixed: $(grep -m1 '^keymix: FAULT' "$g/$name-mixed/out.txt" || echo the rule was not mixed)"
        n=$(sed -n 's/^fast: tails once: \([1-9][0-9]*\) models left out, .*/\1/p' "$g/$name-mixed/out.txt")
        # as a follower he is drawn once by the game itself, but while he spins his tails
        [ $name = follows ] || { [ -n "$sum" ] && [ -n "$n" ] && [ "$n" -lt "$sum" ]; } ||
            why="$why; $name: ${sum:-no} models left out, ${n:-none} while mixed"
        res="$res; $name $(grep -c '^E ' "$g/$name-on/steps.txt") steps, ${sum:-no} models left out (${n:-none} while mixed)"
        [ $name != acts ] || for k in 1 3; do
            run "$g/plant$k" 1000000 "${e[@]}" SA_TAILS_ONCE=1 SA_TAILS_PLANT=$k
            python -I "$cmp" "$(cygpath -m "$g/$name-off/lists.bin")" "$(cygpath -m "$g/plant$k/lists.bin")" > "$g/plant$k/lists.cmp" 2>&1
            case $? in 1) found="$found $k" ;; *) why="$why; the planted fault $k is not found" ;; esac
            rm -f "$g/plant$k/lists.bin" "$g/plant$k/steps.txt"
        done
        rm -f "$g/$name"-*/lists.bin # hundreds of MB
    done
    if [ -z "$why" ]; then ok "tails-once: the same game, the pictures without the copies$res; planted faults found (${found# })"
    else fail "tails-once:${why#;}"; fi
}

# whole-shadow: the routines translated in one piece: Sonic in Sky Deck act 3, Final Egg act 2, Speed Highway act 3, Windy
# Valley act 2 and Red Mountain act 1
WHOLE_CHAIN=${WHOLE_CHAIN:-"0:6,2@400;10,1@400;4,2@400;2,1@400;5,0@400"}
WHOLE_CHECK=(SA_WHOLE_SHADOW=1 SA_WHOLE_FIRST=24 SA_WHOLE_EVERY=4000 SA_WHOLE_BEND=4 SA_WHOLE_GOALS=8 SA_WHOLE_STORM=2
             SA_WHOLE_FORGE=8 SA_WHOLE_PATCH=4)
WHOLE_LEAST=${WHOLE_LEAST:-70}
whole_say() { # the check's own lines of a run
    grep '^whole\|^  [0-9A-F]\{8\} \|^  a forged callee:\|^  a callee that\|^  registers, \|^  memory: \|^  bent:' "$1/out.txt" | tr -d '\r'
}
WHOLE_APPS=(SA_TRIFAR=1 SA_HIDDEN=1) # what the apps have on by themselves and this runner has not
gate_whole_shadow() {
    local g=$OUTDIR/whole-shadow why= k l n m w
    local e=(SA_FAST=1 SA_RTC_BASE=2400000000 SA_VMU=fresh SA_WARP="$WHOLE_CHAIN" SA_BOT_LIVES=1 SA_STATELOG=1
             SA_NO_RENDER=1)
    # --with: beside the interpreter the switches are off, for it never has them. And beside the blocks no storm: a slice that
    # ends inside a model makes its native give way to the game's own code there, which leaves nothing out (without the storm the
    # leaves, and the run force, are the functions' ways out with the switches on)
    local apps=("${WHOLE_APPS[@]}" "${WHOLE_CHECK[@]}" SA_WHOLE_REF=1)
    [ ${#WITH[@]} = 0 ] || apps+=(SA_WHOLE_STORM=0)
    if [ -n "${SA_WHOLE_PLANT+x}" ]; then
        run "$g/plant" 200000 "${e[@]}" "${WITH_OFF[@]}" "${WHOLE_CHECK[@]}" SA_WHOLE_END=1 SA_WHOLE_PLANT="$SA_WHOLE_PLANT"
        [ "$(rc_of "$g/plant")" != 0 ] || run "$g/plant" 200000 "${e[@]}" "${apps[@]}" \
            SA_WHOLE_END=1 SA_WHOLE_PLANT="$SA_WHOLE_PLANT"
        whole_say "$g/plant"
        if [ "$(rc_of "$g/plant")" = 0 ]; then ok "whole-shadow: SA_WHOLE_PLANT=$SA_WHOLE_PLANT: nothing found"
        else fail "whole-shadow: SA_WHOLE_PLANT=$SA_WHOLE_PLANT: exit $(rc_of "$g/plant")"; fi
        return
    fi
    run "$g/on" 200000 "${e[@]}" "${WHOLE_APPS[@]}" SA_STATELOG_REGS=1 SA_PVRHASH=pictures.txt
    if grep -q '^whole: no whole functions in this build' "$g/on/out.txt"; then
        skip "whole-shadow: the runner's set has no whole functions (docs/BUILDING.md)"
        return
    fi
    side "$g/off" 200000 "${e[@]}" "${WHOLE_APPS[@]}" SA_STATELOG_REGS=1 SA_PVRHASH=pictures.txt SA_WHOLE=0
    side "$g/force" 200000 "${e[@]}" "${WHOLE_APPS[@]}" SA_STATELOG_REGS=1 SA_PVRHASH=pictures.txt SA_WHOLE_FORCE=20:7
    side "$g/plain" 200000 "${e[@]}" "${WITH_OFF[@]}" SA_WHOLE=0 # the interpreter's side has no such switches: check is compared with this one
    side "$g/check" 200000 "${e[@]}" "${WITH_OFF[@]}" "${WHOLE_CHECK[@]}"
    side "$g/check-apps" 200000 "${e[@]}" "${apps[@]}"
    ended
    for k in on off force check-apps plain check; do
        bot_done "$g/$k" || why="$why; $k: $(bot_said "$g/$k")"
        [ "$(rc_of "$g/$k")" = 0 ] || why="$why; $k: exit $(rc_of "$g/$k")"
        case $k in plain|check) m=plain ;; *) m=off ;; esac
        same "$g/$m/state.txt" "$g/$k/state.txt" ||
            why="$why; $k: differs from $m at $(diff "$g/$m/state.txt" "$g/$k/state.txt" | grep -m1 -o '^[<>] state [0-9]*')"
    done
    for k in on off force; do grep '^regs ' "$g/$k/out.txt" > "$g/$k/regs.txt"; done # all three before the first compare
    for k in on off force; do
        same "$g/off/regs.txt" "$g/$k/regs.txt" || why="$why; $k: the registers differ from off's"
        same "$g/off/pictures.txt" "$g/$k/pictures.txt" || why="$why; $k: the pictures differ from off's"
    done
    # each way did what it is for
    l=$(grep -m1 '^whole: key 0, ' "$g/off/out.txt"); case $l in *", entries 0, calls out 0, "*) ;; *) why="$why; off: ${l:-ran with the functions on}" ;; esac
    n=$(sed -n 's/^whole: key 1, .* entries \([0-9]*\), .*/\1/p' "$g/on/out.txt" | head -1)
    [ "${n:-0}" -ge 100000 ] || why="$why; on: ${n:-0} entries, fewer than 100,000"
    m=$(sed -n 's/^whole: key 1, .* leaves \([0-9]*\), .*/\1/p' "$g/force/out.txt" | head -1)
    [ "${m:-0}" -ge 10000 ] || why="$why; force: ${m:-0} leaves, fewer than 10,000"
    for k in check-apps check; do
        w=$(sed -n 's/^whole-shadow: functions [0-9]*, compared \([0-9]*\), .*/\1/p' "$g/$k/out.txt" | head -1)
        [ "${w:-0}" -ge $WHOLE_LEAST ] || why="$why; $k: ${w:-0} functions compared, fewer than $WHOLE_LEAST"
        grep -q '^whole-shadow: .*; functions with a fault: 0' "$g/$k/out.txt" ||
            why="$why; $k: $(grep -m1 'WRONG' "$g/$k/out.txt" | cut -c1-200)"
    done
    if [ -z "$why" ]; then
        ok "whole-shadow: $(wc -l < "$g/off/state.txt") fields and $(wc -l < "$g/off/pictures.txt") pictures equal with the" \
           "functions off, on ($n entries) and leaving at random ($m leaves); beside the interpreter $w functions," \
           "$(sed -n 's/^whole-shadow: .* in the shadow \([0-9]*\), .*/\1/p' "$g/check/out.txt" | head -1) calls, 0 differ"
    else
        whole_say "$g/check" | head -40
        whole_say "$g/check-apps" | head -20
        fail "whole-shadow:${why#;}"
    fi
}

gate_pairs_forge() { # the pass over all pairs of objects with the game's own code for those that touch
    local g=$OUTDIR/pairs-forge why= sum plants
    run "$g" 1000000 SA_FAST=1 SA_RTC_BASE=2400000000 SA_NO_RENDER=1 SA_BOT_LIVES=1 SA_GD_THREAD=0 SA_WARP="$PAIRS_BOT" \
        SA_PAIRS_FORGE=150:100
    [ "$(rc_of "$g")" = 0 ] || why="$why; exit $(rc_of "$g")"
    bot_done "$g" || why="$why; $(bot_said "$g")"
    sum=$(sed -n 's/^pairs forge: \([1-9][0-9]* passes at [0-9]* places of the game, 0 wrong\), .*; \([0-9]* pairs\)$/\1, \2/p' "$g/out.txt")
    [ -n "$sum" ] || why="$why; $(grep -m1 '^pairs forge: [0-9]* passes' "$g/out.txt" || echo 'no pairs forge line')"
    plants=$(sed -n 's/^pairs forge: planted faults, found in case: //p' "$g/out.txt")
    grep -q '^pairs forge: OK$' "$g/out.txt" || why="$why; $(grep '^pairs forge: [nt]' "$g/out.txt" | tr '\n' ' ')planted faults: ${plants:-none}"
    if [ -z "$why" ]; then ok "pairs-forge: $sum; planted faults found in case $plants"
    else fail "pairs-forge:${why#;}"; fi
}

for gt in "${GATES[@]}"; do
    case $gt in
    g5600) gate_g5600 ;;
    replay) gate_replay ;;
    replay-pf) gate_replay_pf ;;
    bot) gate_bot ;;
    warp-script) gate_warp_script ;;
    g5600-fps60) gate_g5600_fps60 ;;
    fps60-replay) gate_fps60_replay ;;
    g5600-fast) gate_g5600_fast ;;
    first-start) gate_first_start ;;
    fast-replay) gate_fast_replay ;;
    fast-probe) gate_fast_probe ;;
    lag-replay) gate_lag_replay ;;
    lag-clock) gate_lag_clock ;;
    g5600-50) gate_g5600_50 ;;
    g5600-fast-50) gate_g5600_fast_50 ;;
    warp-script-50) gate_warp_script_50 ;;
    warp-as) gate_warp_as ;;
    boss-rings) gate_boss_rings ;;
    section-order) gate_section_order ;;
    start-inside) gate_start_inside ;;
    proven-waits) gate_proven_waits ;;
    stripjob) gate_stripjob ;;
    stripidx) gate_stripidx ;;
    offscreen) gate_offscreen ;;
    unseen) gate_unseen ;;
    movie-pace) gate_movie_pace ;;
    native-exits) gate_test_build native-exits -DNATIVE_TEST_EXITS ;;
    native-selftest) gate_test_build native-selftest -DNATIVE_SELFTEST ;;
    walk-fuzz) gate_walk_fuzz ;;
    called-forms) gate_called_forms ;;
    trifar) gate_trifar ;;
    objfar) gate_objfar ;;
    hidden) gate_hidden ;;
    tails-once) gate_tails_once ;;
    water) gate_water ;;
    whole-shadow) gate_whole_shadow ;;
    pairs-forge) gate_pairs_forge ;;
    scene-skip) gate_scene_skip ;;
    sound-driver) gate_sound_driver ;;
    *) fail "$gt: no such gate" ;;
    esac
done
if [ $SKIPS -gt 0 ] || [ $PARTIAL -gt 0 ]; then
    echo "gates: $FAILS failed, $SKIPS skipped, $PARTIAL checked without their reference file" \
         "(exit $( [ $FAILS -gt 0 ] && echo $FAILS || echo 2): not a pass)"
fi
[ $FAILS -gt 0 ] && exit $FAILS
[ $SKIPS -gt 0 ] || [ $PARTIAL -gt 0 ] && exit 2
exit 0

# The fast engine in the 3DS apps

Both 3DS apps are built with `-DSA_FAST_BUILD`: the app (HOME Menu name "Sonic Adventure", the one to play) and the
hardware test ("SA 3DS hardware test", its console benchmark). They run the fast runtime ([fast-runtime.md](fast-runtime.md)): the
game's maths stays exact and only time is relaxed, which the exact engine cannot do because it emulates every cycle of
every field. The exact engine stays the reference in the PC test runner; 3DS builds of the exact engine are no longer
made. This page is the plumbing: how the two apps are built and packaged, where their files are, and the speed changes
made to them (thread layout, render job, `ta_defer`, the fused model draw), which are config defaults and thread layout
of these two titles.
`-DSA_FAST_BUILD` compiles the runtime in and `main.c` turns it on at boot; the 3DS source has no other engine, and
`hw.h` stops a build without the flag (`#error "the 3DS apps run the fast engine: build through ./build.sh"`). The
generated code they link is described in [fast-generated-set.md](fast-generated-set.md), the keys in
[../CONFIG.md](../CONFIG.md), the console procedure in [../CONSOLE_TESTING.md](../CONSOLE_TESTING.md).

## The fps numbers

Work fps, game fps and the bottom-screen fps are defined in [../PERFORMANCE.md](../PERFORMANCE.md), "The fps numbers".
Every table on this page that says "fps" without more is work fps.

## Console measurements

Console runs of the hardware tests (the first row the exact engine's, the others the fast one's), all replaying one
recorded play session (play3b, not published) to field 21,300 on a New 3DS, October 2026; work fps as
`tools/reports/benchreport.py` reads them with the scene map. The whole series, with later rows, is in
[../PERFORMANCE.md](../PERFORMANCE.md), "What each change gave on the console".

| build | gameplay | cutscene | menu/loading | movie | all |
|---|---|---|---|---|---|
| the exact engine's hardware test | 30.9 | 36.7 | 37.8 | 25.7 | 34.9 |
| the first fast build | 34.3 | 41.2 | 41.3 | 27.3 | 38.6 |
| + native movie decoding, the real-time clock | 32.0 | 38.7 | 36.8 | 72.6 (98.3% of the time at full speed) | 36.7 |
| + the render job and direct cache flush (SSAA on) | 35.2 | 44.7 | 43.8 | - | 41.9 |
| + SSAA off | 37.4 | 46.6 | - | - | 44.0 |

- The third row had the core-1 CPU-limit regression ("Core 1" below), fixed afterwards.
- Why the render job gained little at first: it took the render build off core 0 (the `ta` share of gameplay went from
  9.3% to 0.6%), but the main thread's waits for the sound worker grew from 28.7 to 83.2 ms a second, because the sound
  worker, the render job, the log writer, the disc read-ahead, the where sampler and the picture loader all sat on
  core 2. The apps' thread layout gives each core one purpose ("Core 1" below).
- The GPU A/B knobs ([gpu-ab.md](gpu-ab.md)): texture fetch is the biggest GPU cost. With every texture replaced by one
  8x8 texture an Emerald Coast act 1 frame took about 14 ms against 33-34 ms (about -57%). With SSAA off it took about
  25 ms against about 45 ms. Core 3 can be used by the title (the CPU probes in the same run).
- In the hardware test a replay runs on the emulated sound clock and cuts out while the game is slow (expected;
  [fast-runtime.md](fast-runtime.md) section 5).
- `ta_defer` and the direct links on Azahar at the 100% clock (not the console; the replay to field 21,300):

  | | before | with `ta_defer` and the direct links |
  |---|---|---|
  | gameplay average | 30.5 | 31.1 |
  | gameplay 1% low | 14.5 | 14.5 |
  | cutscene average | 39.1 | 39.9 |
  | all, average | 36.2 | 37.0 |
  | total work | 587.5 s | 574.3 s (-2.3%) |

- In the play app: the frame limiter does not sleep while behind (about +10.6% pictures a second in slow play).

## The two apps and their files

| | the app | the hardware test |
|---|---|---|
| build | `./build.sh -j2` | `./build.sh --hwtest -j2` |
| flags | `-DSA_FAST_BUILD`; with the generated fast set installed `build.sh` adds `-DSA_FAST_UNTIMED -DSA_FAST_SLICES -DSA_FAST_LINKS -DSA_FAST_CLINKS` (below) | the same with `-DSA_HWTEST` added |
| build directory | `build/3ds-fast` | `build/3ds-fast-hwtest` (apart: switching never rebuilds the generated files) |
| ELF / 3dsx / smdh | `sarecomp3ds.*` | `sarecomp3ds-hwtest.*` |
| CIA | `tools/packaging/build_cia.sh` -> `dist/sarecomp3ds.cia` | `tools/packaging/build_cia.sh --hwtest` -> `dist/sarecomp3ds-hwtest.cia` |
| title ID | `000400000FF35E00` (process name SA3DS, product code CTR-H-SA3DS) | `000400000FF35F00` (SA3DShw, CTR-H-SA3DSHW) |
| HOME Menu | name "Sonic Adventure", icon "SA 3DS" on crimson (`cia/icon.png`), banner "SONIC ADVENTURE" on crimson, or your own picture (`assets/banner.png`) | name "SA 3DS hardware test", icon "SA TEST" on purple (`cia/icon-hwtest.png`), banner "SONIC ADVENTURE 3DS TEST" on purple |
| boot screen's first line | `Sonic Adventure` | `Sonic Adventure 3DS (HARDWARE TEST)` |
| `SA_FLAVOUR` (logs) | `play-fast` | `hwtest-fast` |

`build.sh` sets `-DSA_FAST_BUILD` and `-DSA_HWTEST` itself and refuses an `EXTRA_CFLAGS` that contains either; the
Makefile run without `-DSA_FAST_BUILD` stops ("build through ./build.sh"), and so does `hw.h`. Title IDs: the app
FF35E, the hardware test FF35F; the reserved ones are listed in `tools/packaging/build_cia.sh`'s header. A newer CIA has
the same title ID as an older one of the same app: installing it replaces that title. The app's CIA uses `cia/sarecomp3ds.rsf`; `build_cia.sh` makes the
hardware test's RSF from it (`dist/sarecomp3ds-hwtest.rsf`, with its own Title, ProductCode and UniqueId), so the
permissions are the same. Both go through `EnableCompress: false`, `tools/packaging/ciainfo.py` and
`tools/packaging/ciacheck.py`. A test-switch build needs `--test-build` (banner "3DS TEST BUILD" / "3DS TEST DEBUG"
under SONIC ADVENTURE, name suffix `-test`). The switches that `tools/packaging/build_cia.sh` does not call test
switches are `-DSA_HWTEST`, `-DSA_FAST_BUILD`, `-DSA_FAST_UNTIMED`, `-DSA_FAST_SLICES`, `-DSA_FAST_LINKS`,
`-DSA_FAST_CLINKS` and `-DSA_NO_FIXED_TABLES`. Banners: `tools/packaging/mkbanner.py --theme play|hwtest` (a
private `assets/banner.png` or `SA_BANNER_IMAGE` replaces the app's, `--image`; [BUILDING.md](../BUILDING.md)). Icons:
`tools/packaging/mkicon.py` writes `cia/icon.png` and `cia/icon-hwtest.png` (committed; the Makefile's `ICON`; a private
`assets/icon.png` replaces the app's). Image limit: both apps link through `source/platform/3ds/image_limit.ld`.

Generated tables: `source/recomp` (the exact set). When `source/recomp_fast/recomp_table.c` exists (the untimed set)
`./build.sh` adds `-DSA_FAST_UNTIMED` and the Makefile compiles `source/recomp_fast` instead (`arm7_static.inc`
stays in `source/recomp`: arm7.c includes it by path). `SA_FAST_TABLES=exact` keeps the exact set; without either set the apps link
no generated code (interpreter only). The flag is in the flags stamp and always deletes the generated objects when it
changes. If the set was made with slices (`SH4GEN_ABI 515`) `build.sh` adds `-DSA_FAST_SLICES` too, and refuses the set
without slices unless `SA_FAST_NOSLICE=1` (`docs/design/fast-generated-set.md` section 2). If the set carries
`SH4GEN_LINKS 1` it adds `-DSA_FAST_LINKS` (the direct links), and with `SH4GEN_CLINKS 1` also `-DSA_FAST_CLINKS`
(the call links), unless `SA_NO_LINKS=1` is set (the same set with the plain chain: the A/B build). Both generated sets
are ignored by git.

## On the SD card

One folder for both apps (`hw.h` `APP_DIR`, `DATA_DIR`). The apps make no folder of their own at boot; `hwlog.c` makes `sdmc:/3ds/sarecomp/` if it is missing
when it logs, and `logs/` for the hardware test's run folders.

```
sdmc:/3ds/sarecomp/                 the one folder
    *.gdi and tracks, postpal-main-ram.bin, bottom/*.bg   the game files and the bottom pictures, read only
    config.txt                           the config file, read only (the hardware test: without test_config.txt)
    test_config.txt                      read only, by the hardware test only, instead of config.txt (a test's)
    vmu_a1.bin (.tmp, .bak)              the card of both apps, loaded and saved in place (below)
    settings.txt (.tmp, .old)            the Menu's Settings and the first-start answer (the play app only)
    log.txt, log_prev.txt, log_vmu.bin, log_prev_vmu.bin, crash.txt, hang.txt, crash_resume.txt, gpu_cmdlist.bin
                                         the session log and its files (the play app while its log is on; the
                                         benchmark builds, which always log, also bench_frames.csv)
    replay.txt, replay_vmu.bin           read only, by the hardware test and the benchmark builds (put there by hand)
    runA.txt .. runD.txt                 the run selector's files, read only, hardware test only (below)
    logs/NNNN/, logs/next.txt, logs/latest.txt   the hardware test's run folders
```

A console test adds `replay.txt` (a fast recording), `runA.txt` .. `runD.txt` and `test_config.txt`; the apps never
write `config.txt` or the test files. The card sits next to the logs: a bug report attaches a run folder or `log.txt`,
never the whole folder.

**The hardware test** reads `test_config.txt` instead of `config.txt` when that file exists (`hwsys.c`
`hw_config_path`), so a test's runs do not depend on the player's config. It replays `replay.txt` (and
`replay_vmu.bin`). Started without a replay it is normal play on the app's card (`vmu_a1.bin`): the test leaves the
saves alone only in replay runs, or with `card=0` (`VMU_SD_NOCARD`, the benchmark builds' path: no card plugged). **The
play app ignores `replay.txt`** (`hw.h` `REPLAY_ON` = `LOG_ALWAYS`: only the hardware test and the benchmark builds
replay; no message, no log line): in one folder a tester's recording would otherwise take over the player's next
start. Recordings are replayed by the hardware test, the benchmark builds and the PC runner.

## The play app's Menu

`hw.h` `PLAYWARP` (= `!HWTEST`) turns on the Menu in the play app, on the light session of
`playwarp.c`: the warp machine (`core/game/warp.c`) without reads, hashes, screenshots, a visited list, a boot prompt or
a session character (warps use the game's own character, or the Character row's, below).
- **Menu and Warp:** the Menu is titled **Menu** and its first page has two rows, **Warp** and
  **Settings**; Warp opens the Warp page with every row of warping (Cancel while a warp waits, Character, the
  categories, Lives; titled `Warp`, the character on the right). The Warp row's value is the place of a warp that waits
  (amber) or runs, else `as C` for another character picked. A notice shows on the page whose command made it (Settings
  saved on the first page, a warp's refusal, a cancel or Lives on the Warp page). The Menu opens again on the page and
  row it was closed on (`keep_save`/`keep_restore` in `warpmenu.c`): each page remembers its selected row by id, and
  the stack is rebuilt only while each remembered row is still there, enabled and still opens the next page, so an armed
  warp opens the Warp page on Cancel and another character's lists end at the Warp page; never a confirmation, the save
  page or the Reset page. The log lines keep their names (`ui: frame N warp menu open ...`).
- **Character**, the first row of the Warp page while no warp waits: whom the warps play, for this run
  of the app (no settings key, like Lives). Default: the game's own character; A or the D-pad's Left/Right step through
  Sonic, Tails, Knuckles, Amy, Big, Gamma (the character select's names, "Gamma" for E-102). The categories and lists
  are that character's (`warp_targets`: the real game's combinations only), and the title band shows the name. A
  warp as another character than the game's is armed with `warp_arm_as` (the line ends in ` as C`) and goes through
  that character's story start, which the machine reaches by itself, with no button from the player ("the drive",
  [warp-machine.md](warp-machine.md)): at the next free play in a field it presses START, Up and START (pause, Quit;
  the game saves into the temporary save and goes to the title); from an action stage, a boss or a sub-game it first
  warps to a Chao garden (a field without story events); at the title's first boundary it writes the character and
  game mode 0x10 (the `char_as` and `story_start` pokes, what the title's Adventure writes), so the title is skipped,
  the game's ChangeCharacter loads that character's motions and textures and its story starts from the card in
  memory; at that story's first level start the warp is requested, before its opening scenes. On the PC: about 510
  fields from a field, 1,200 from a stage (Knuckles' opening movie adds 915; START does not skip it). The presses
  replace the player's input from the pause to the request and are logged (`press ...` lines and `input:`). The warp
  can be cancelled until it starts to leave: in a field until the game pauses, from a stage until the request to the
  Chao garden (the Cancel row then goes; it shows again in the garden until the pause). A write at a level change
  instead is wrong: ChangeCharacter is called only from the menus and the story start, and without it the motion file
  (one buffer at 0x0CC00000: s_mot for Sonic and Tails, k_mot, a_mot, b_mot, e_mot) and the textures stay the old
  character's (Big hangs in an assert loop at 0x8C057FDC about 2,400 fields in). The save file is closed at the
  boundary after the arming (`WarpStatus.warped`), before the quit and the story start, which the game saves. The
  first page says `Another character: after Warp now the game starts that character's story by itself, then
  warps.`; the confirmation `The game leaves where you are and starts Amy's story by itself, then warps: 10 seconds
  to a minute. You can cancel until it starts to leave.` (on the PC 510 to 2,100 fields; a console's loads take
  longer); while armed the first page says `The warp to Twinkle Park 2 as Amy starts at the next free play: the game
  then leaves where you are by itself.`, and once it pauses `Starting Amy's story for the warp to Twinkle Park 2...`.
  The bottom screen's line meanwhile: `Warp as Amy at the next free play`, `Warp as Amy: to a Chao garden first`,
  `Warp as Amy: on the way to the story`, `Starting Amy's story`. A drive that gives up (`failed` in the log) leaves
  the first page saying `The last warp did not get there: the other character's story did not start. You can warp
  again from a level or a field.` (any failed warp says the first sentence; a drive that gave up in the story's
  opening says `the other character's story started, but the warp stopped before its first level` instead) until the
  next warp.
- **Outside the story**, a sixth category, only for Sonic (only he has rows): the table's `extra` rows
  (the play app turns the extras setting on; the story's categories keep the story's rows), each played on the PC by
  the warp bot, named as the Menu names them: `Hot Shelter 1 (Amy)`, `Emerald Coast (Big)`, `Twinkle Park 2 (Amy)`
  (Twinkle Park's third act), `Chaos 2`, `Twinkle Circuit course 1` to `5` (acts 1-5; label
  `Course k`, the list value `5 courses`), `Sand Hill 2` (one entry, no label). Hot Shelter 2-4 and Final Egg 4 as
  Sonic are a black void and are marked bad.
- Open it by holding SELECT for half a second or pressing ZL+ZR (START+SELECT quits after a 2-s hold). The rows say
  "Section" (levels) and "Area" (fields). **Sections are numbered per character** (`warp_targets.c`
  `warp_section`, `warp_place_name`, `warp_section_label`): a stage's sections are the character's own story rows in act
  order (= play order), counted from 1; a stage the character plays in one section has no number anywhere (the level
  list shows no value, the confirmation no second line, the first page `Paused in Casinopolis`, the waiting line `The
  warp to Casinopolis waits for free play.`: Tails, Knuckles, Gamma, Big and Amy's Final Egg), Amy's Twinkle Park is 1-2
  (acts 1 and 2), Sonic's Twinkle Park is two sections (its third is Amy's: offered to him outside the story as `Twinkle
  Park 2 (Amy)`, label `Amy's section 2`), Tails has no Sky Deck 2-3 (not his) and has his Ice Cap (the snowboard race:
  the table's remark `The snowboard race` shows on a confirmation without a second line, so Tails sees it and Sonic's
  `Section 3 (snowboard)` does not repeat it). The waiting line names what the warp waits for in plain words (`the
  cutscene to end`, `you to be able to move`; the log keeps the machine's words), and a refusal says why in a sentence
  (`This character cannot warp there.`). Logs and recordings keep the internal level and act numbers. Warps start only
  from a level or a field: on the title menus and during loads the level groups are greyed out and only Lives and
  Settings can be chosen.
- Lives start as the game's own (`Normal`); the Menu's Lives row turns the refill on.
- **The first warp** (so that warping around neither breaks the story's order on the player's card nor puts upgrades on
  it): "Warp now" first shows a page (`P_WARN`, "A separate save for warps", built from the first-start question's
  parts) that says the warp runs on a separate, temporary save, that the save file stays as it is, and that the
  temporary save is lost when the game closes; `No, go back` is preselected, and its keys count only after half a
  second on screen with A, B, Up and Down released (the question's rule), so the A that chose "Warp now" answers
  nothing. It comes again until the player has once answered `Yes, warp` in this run of the app (the Menu's close
  line then says `cmd save page ok,warp L,A`). At the boundary where that warp's request is made (the machine's latch
  `WarpStatus.warped`) `vmu_sd_freeze` writes a still-pending finished save, then the card file is never written again
  that session; the log has a `vmu: frame N first warp: the save file is not written again this session ...` line.
  The game's later saves stay in the emulated card in memory (it can load them) and are gone when the app closes, so
  nothing is left to delete; to go back to the save, close and restart the app. Nothing on the play screen says it;
  the Menu's first page and its Warp page say `Playing on a temporary save: your own save is not written.` under
  "Paused in". A
  last write that fails at the freeze shows `SAVE ERR` for the session (nothing retries it).
- **Upgrades** (`warp_set_upgrades(WARP_UPG_WARPED)`, [warp-machine.md](warp-machine.md)): from the boundary after
  that request on, the machine writes the upgrade flags of the character played that are not set yet, at every level
  start before the player object is made (every level load, death restart and story start; a character chosen later
  from the title gets its own at its first level start). Nothing before the first request, so no flag exists in RAM
  before the file is closed. A same-level warp that would keep the player object goes through a field while a flag is
  missing. Big's lures are not given (their effect is unverified, and they remove the lure pickups). The log has the
  `warp: frame 0 upgrades after the first warp` line, the `upgrade:` pokes and `upgrades applied char C (level, W
  writes)`; a recording with them replays as any other (the pokes are applied, the shadow check feeds the mode's line).
- With `buttons=1` B is back in the game's own menus (title menus, pause, GAME OVER) and A is OK; in play A and B jump
  (`main.c` `game_in_menu`).
- The Menu does not open while a replay runs (a warp or Lives would make it diverge): `main.c` asks
  `warpmenu_wants_open` only when it is not replaying, and the log says `sys: warp menu closed for this replay`.
- **Settings**: the first page's second row, after Warp, opens the Settings pages (`warpmenu.c`, under `hw.h`'s `SETTINGS_ON`,
  which is `PLAYWARP && !LOG_ALWAYS`: not in the benchmark builds, nor their setters). Groups Picture, HUD and bottom
  screen, Sound and buttons, Game (Keep game speed, [lag-step.md](lag-step.md); Tails follows Sonic, the
  warp machine's tails setting, [warp-machine.md](warp-machine.md)), Log, and Reset to config.txt (Reset to defaults
  when boot found no config file: `hw_config_found`; the helps then say `Default: X.` instead of `config.txt says X.`);
  no character name on these pages. Rows that apply at once call setters next to their module's own switch
  (`pvr_c3d_set_hud`, the same variable the touch cycle uses; `bottom_c3d_set_*`; `audio_set_gain_db`, one atomic store
  of the limiter's gain) or write `g_cfg` where it is read each post or field; the Boss gauge is set when the Menu
  closes, after the render job is joined (`rj_join`), and not on an APT exit. Next-start rows only change the file. The
  choices are saved to `settings.txt` (`settings.c`: `settings.tmp` written with one flushed write, read back,
  `settings.txt` deleted or, when boot did not use it, kept as `settings.old`, the tmp renamed) when the player leaves
  the Settings pages or closes the Menu; a save at the close shows `SETTINGS SAVED` (3 s) or `SETTINGS NOT SAVED` (10 s)
  in the status pill. `hw_config_load` reads the file after `config.txt` and before the log rules. The rows, the file's
  format and the rules: [CONFIG.md](../CONFIG.md), "The Menu's Settings".
- **The first-start question** (`warpmenu_question`): right after `warpmenu_init`, before the first field,
  when no file has a `log=` line or `record=1`, no replay runs and the system font is up. It runs its own loop
  (`aptMainLoop` every pass, the watchdog's menu rule; the page is drawn first and its keys count only after 30 vblanks
  on screen with A, Up and Down seen released, so a held key never answers it unseen; the answering key masked until
  released) and stores `log=0` or `log=1` through `settings_store_answer`; an APT exit leaves through the main loop's
  own exit path.
- **No numbers, no folders on screen:** rows that open a list (the warp categories, a level with several
  sections or areas, Settings, the five groups) end in the right-arrow glyph the value rows use (`ADJ_OPEN`); the first
  page has no target counts and the groups no row counts. Settings and a group show `N changed` (gold; the rows changed
  since this start of the app) before the arrow, Log `On`/`Off`, a level `3 sections` or `4 areas`; no page shows a
  frame number (the log has it). The texts name files without a folder (`log.txt`, `settings.txt`). The play app's
  boot console does not echo the core's `dc_log` lines (`main.c` `g_console_log` = `LOG_ALWAYS`: the hardware
  test and the benchmark builds keep them); errors and the app's own lines still show, and a failed boot still shows
  the core's last line.

## The stop instead of a crawl

A fault once sent the game's CPU to address 0 on the console: every field it walked about 2 MB of the empty
boot-ROM area in the interpreter, one illegal instruction (0x0000) every two bytes, and the app crawled at 0.4 pictures
a second for minutes with nothing on screen to say why. The cause (the Quit after a warp from a stage) is fixed in the
warp machine; this is the net for the next unknown one.

- **The condition** (core `sh4.h`): `op_illegal` counts every illegal instruction it meets at an address outside main
  RAM (area 3, `0x0C000000`-`0x0FFFFFFF` in every P0-P3 mirror) in `g_illegal_out`; `cpu_lost_field()`, called once
  after each field, reports the field when it met at least `CPU_LOST_ILLEGAL` (256: 512 bytes of empty memory
  walked; the PC's exact engine walks about 525 a field there, the console's fast engine about a million).
  Counting only: no emulated state changes, so every gate line stays. The game's code never runs outside main RAM, so a
  healthy run meets none: every gate's run prints `cpu: lost fields 0, illegal instructions outside main RAM 0`.
- **The play app** (`main.c`, after `dc_run_frame`): logs `error: frame F: the CPU ran outside main RAM ...; the game
  is stopped`, runs no further field and shows `warpmenu_stopped()` (warpmenu.c): "The game has stopped", that the
  game cannot go on, what became of the save file (as it was at the last save; after a warp, as it was before the
  first warp, `vmu_sd_frozen()`), and that START closes the app and HOME leaves it. The sound fades out as when the
  Menu opens. START ends the run (`exit: reason lost`); the exit writes only a finished
  save, as every exit does. Without the system font the page is not drawn (START still closes; the log says so).
- **The hardware test** logs the same line (the first 20 fields) and goes on; its end has the `cpu:` line.
- **The PC runner** logs `cpu: frame F: lost: N illegal instructions ...`; `SA_LOST_STOP=1` ends the run there.
  `SA_POKE16=11000:8C7492F6=5` with the crawl's script (`4000:warp 5,0;8000:warp 3,1;12000:btn 8,3;12150:btn
  20,3;12230:btn 20,3;12300:btn 8,4`) plants a fault once seen on a console (the previous level Red Mountain) after the fix.
- The fast runtime's watchdog no longer prints a wrapped time when the wall clock steps back (it once printed
  4294967251 ms): the difference counts only when positive.

## The run selector

The hardware test asks which of four runs to start (`runA.txt` .. `runD.txt` over `test_config.txt`, else
`config.txt`): see [CONSOLE_TESTING.md](../CONSOLE_TESTING.md), "The run selector". It is platform code only (`main.c`
`run_selector`).

## Config keys

The apps' keys, their defaults and the key they refuse (`fps60`):
[CONFIG.md](../CONFIG.md).

## Core 1: the app's CPU-time limit

On a New 3DS core 1 is the system core: GSP (the GPU service), FS, DSP, HID and the other system modules run there, and
an application may use a share of it only after `APT_SetAppCpuTimeLimit(percent)` (5 to 89, at most the exheader's
`MaxCpu`, 0xD9 here; libctru: a thread cannot be created on core 1 while the share is 0). The kernel runs the app's
threads on core 1 in slices of that share (3dbrew KResourceLimit: "2 ms * (timeLimit / 100)"). A console run of
the build with native movies raised the limit to `core1_limit` (80) at start-up and kept it for the session: the same
replay then ran 7% slower in play (work fps 34.3 to 32.0; cutscenes 6%, menus 11%), all of it in the `ta` and `prs`
shares (the emulation thread waits longer for the GPU) while the render phase's CPU cycles were unchanged. The build
before had 25% from the disc worker's start-up. So:

- **Start-up:** 25% (`CORE1_BASE_PCT`, main.c): set by the first thread that needs core 1 (in
  the apps the bottom-screen picture loader, `bg_init`, which runs before the workers;
  otherwise the movie worker, the disc worker, the log writer or the pad sampler, whichever comes first), never
  raised there. The sound
  worker's fallback to core 1 (Old 3DS, or core 2 refused) sets `core1_limit` at start-up as it always did.
- **While a movie plays:** `movie_native.c` calls the platform hook (`movie_native_set_busy_hook`; main.c `mv_busy`)
  just before the first picture job of a movie is queued (ahead mode on core 1 only): the limit goes to `core1_limit`
  (the decode takes 18.8 ms a picture, 30 pictures a second: 56% of a core, which 25% cannot give). When no job has
  been queued for 120 fields (`MN_IDLE_FIELDS`; the same point as the `movie:` statistics line) the hook puts the limit
  back to the value it replaced. Log lines (field = `movie_native_field_end` calls):
  `movie: core-1 limit 25 -> 80 at field N (first picture), rc 00000000, 0.4 ms` and `movie: core-1 limit 80 -> 25
  at field N (movie idle), rc ...`; `movie: core-1 limit stays 80% at field N ...` when it was already there. The calls
  run on the emulation thread (the same thread as `aptMainLoop`) and change nothing the emulation hashes.
- **Lowering at run time:** no documentation forbids it (3dbrew `APT:SetApplicationCpuTimeLimit`: 5 to 89 and "depends
  on the ExHeader", nothing about repeating; libctru's `APT_SetAppCpuTimeLimit` is a plain IPC command and the header
  only says the first call with a non-zero value enables core 1; 3dbrew "Multi-threading": once above zero the limit
  cannot go back to 0%, which is APT's lower bound of 5, not the kernel's). The console's behaviour is **unproven**: the
  `rc` and the read-back (`APT_GetAppCpuTimeLimit`, APT's stored value, not the kernel's) are logged. If the call to
  lower is refused the limit just stays at `core1_limit` and the next idle point tries again.
- **Config:** `core1_limit` (5 to 89) is the value used while a movie plays; `movie_decode=sync` / `game` never touch
  the limit (the worker is not started); `movie_core=2` (or core 1 refused) puts the worker on core 2, where no limit
  is needed.

Threads that can run on core 1 (New 3DS; the main thread is on core 0, priority 0x30):

| thread | when | priority | waits by | wakes |
|---|---|---|---|---|
| disc read-ahead (`start_disc`, `gd_worker`) | both apps; core 1, else core 2 | 0x2F | `LightEvent_WaitTimeout` 50 ms when parked; SD reads (`fread`) per queued chunk | at least 20 a second, more while music, movies or loading stream |
| log writer (`hwlog.c writer_fn`) | both apps with a session log, `log_thread=1`; core 1, else 2 | 0x31 | `LightEvent_WaitTimeout` 1 s, signalled at each hand-over (`flush_s`: 2 s hardware test, 1 s play) | 0.5 to 1 a second, SD writes |
| `where:` sampler (`whereprof.c`) | both apps (`whereprof=1`, the default); core 1, else 2 | 0x2E (above the game) | `svcSleepThread(1 ms)` loop, a few microseconds of work each | about 1,000 a second |
| pad sampler (`padsample.c`) | both apps, New 3DS, never in a replay; core 1 only | 0x2E (above the game) | `svcSleepThread` loop: 4 ms for its one-second check of the system's pad ring (up to five seconds when a failed check may pass at the next try), then a quarter of the ring's time (8 ms); ends after a failed check | about 125 a second (250 during the check), a few microseconds each |
| bottom-screen picture loader (`bottom_c3d.c` `bg_thread_fn`) | both apps (`bg_core` 1) | 0x2F | `LightEvent_Wait`, no timeout | at a scene change: one picture file read from the SD card |
| movie worker (`start_movie_worker`) | both apps, `movie_decode=ahead`, `movie_core=1` | 0x31 | `LightEvent_Wait`, no timeout: nothing while no movie plays | a movie's pictures: 18.8 ms of CPU each, 30 a second |
| sound worker (`start_sound`) | core 3, then core 2; core 1 only on an Old 3DS or if those are refused | 0x30 | its event with a 20 ms timeout (emulated clock) or 1 ms idle sleeps (`aica_rt_worker`, real clock) | continuous |

Not on core 1: the main (emulation) thread, the watchdog (core 0, 1 s), the render job (core 2), the sound worker (core
3, normally) and libctru's own GSP event thread (0x1A) and ndsp thread (0x18), all created with processor -2 (the
exheader's ideal processor, 0). Nothing spins: every core-1 thread blocks on an event, a timeout or a sleep. The 1 ms
sampler, the pad sampler's 8 ms and the 20 Hz disc timeout are the steady wake-ups; the movie worker is the only one
that can use a large share of the core.

A line in `config.txt` (or in the hardware test's `test_config.txt` or `runX.txt`,
[CONSOLE_TESTING.md](../CONSOLE_TESTING.md) "The run selector") overrides each default: `render_job=0` and `flush=0`
give the inline render path and the GSP flush. The log's `sys: thread cores` line says where everything ran but the pad sampler, which
starts after it: its core is on its own `sys: pad sampler` line, about a second later.

**Thread layout of the apps.** One purpose per core (with every helper thread on core 2 the main thread's waits for the
sound worker tripled, "Console measurements" above):

| core | thread | priority | how it gets there |
|---|---|---|---|
| 0 | emulation (main) thread; watchdog; libctru's GSP event thread (0x1A) and ndsp thread (0x18) | 0x30 (watchdog and libctru's threads at their own) | the process's ideal core |
| 1 | disc read-ahead | 0x2F | `disc_core` auto: core 1, then core 2 (`start_disc`) |
| 1 | where sampler | 0x2E | `whp_core` 1 (default): core 1, then 2 |
| 1 | pad sampler | 0x2E | core 1 only (no key); none on an Old 3DS, in a replay, or when the thread does not run there |
| 1 | bottom-screen picture loader | 0x2F | `bg_core` 1 (default); `bg_init` sets the base 25% share itself (it runs before the workers) and falls back to the default core if it cannot |
| 1 | log writer | 0x31 | `log_core` 1 (default): core 1, then 2 |
| 1 | movie worker (`movie_decode=ahead`) | 0x31 | `movie_core` 1; the share goes from 25% to `core1_limit` only while a movie plays |
| 2 | render job (J) | 0x31 | `render_job` 1: alone on core 2 |
| 3 | sound worker | 0x30 | `sound_core` auto: core 3, then 2, then 1 (Old 3DS: 1) |

The base CPU-time share of core 1 is 25% (`CORE1_BASE_PCT`). The sound
worker's fallbacks: a core it cannot be created on (`threadCreate` fails), a thread that never runs, or one that reports
the main thread's core goes on to the next core. `sound_core=3` (or 1, 2) tries that core only; `main` runs the sound on
the main thread. The log says `Sound: core req N actual M ... decision worker`, and the `sys: thread cores` line lists
sound, disc, log, where and movie with the cores they reported (plus the configured `bg_core`). Core 3 is New 3DS only
and libctru's header says normal applications cannot create threads there; the CPU probes created one on a console
and ran it (`probe: core3 svcCreateThread rc 00000000 created, thread reports core 3, ran`, a 3M-add loop in 29.8 ms
against 26.1 ms on core 2), so the first try is core 3 and a console that refuses it costs a log line and falls back to
core 2 (where the sound worker (0x30) then shares core 2 with the render job (0x31) and runs above it). SSAA is off by
default in both apps (`ssaa` 0; `ssaa=auto` or `1` turns it back on: the top target is then 480x800 again and the GPU
time per busy frame goes from about 26 back to 45 ms).

## Engine header and the replay refusal

A fast session's log has `engine: fast <abi> <tables> <runtime>` right after the `sys: build` line
(`source/platform/3ds/fastapp.h`): `abi` is `FAST_ENGINE_ABI` (`source/core/fast/fast.h`: 1 the runtime, 2 the movie
clock, 3 native movie decoding; **3 now**; bumped whenever an older fast recording would no
longer replay), `tables` is `exact`, `untimed` or `untimed-slices` (what the apps link; the console's
logs say `engine: fast 3 untimed-slices fast`), `runtime` is `fast`, followed by ` sound=real` when the session runs the
real-time sound clock. The line does not say whether the direct links (`-DSA_FAST_LINKS`) or `ta_defer` are on: the
`links:` line and the `sys: config` line do. A log without an `engine:` line comes from the exact engine (the PC runner
in exact mode, or a 3DS build older than the fast engine). A `sound=real` recording is refused like another abi: what
the game read of the sound side depended on wall time (the host runner refuses it too), so a recording to replay needs
`record=1` and `audio_clock=emulated`. The builds that replay (the hardware test and the benchmark builds, `hw.h`
`REPLAY_ON`; the play app ignores `replay.txt`) replay it only when its header names `engine: fast` with their own abi
and no ` sound=real`. The log gets the header's details on one line (`sys: replay.txt engine <kind|none> abi N sound
<real|emulated>; this build: engine fast abi M`); a refused recording is named at boot on the console in plain words
(`replay.txt not used:` then `it was made by another version of the app (replay_any=1 replays it anyway; it will not
match)` or `it was recorded with real-time sound, so it cannot be replayed exactly`) and in the log (`sys: replay.txt
refused: ...`), and the session plays normally (`replay_any=1` replays it anyway, logged as `sys: replay.txt: engine
check skipped (replay_any=1)`; it will diverge). The host runner writes the same line with `SA_FRAMELOG` in fast mode
and replays a fast log in fast mode, refusing another abi (`docs/design/fast-runtime.md` 2).

## Render job

The render build (the translucent sort and draw order, the index and batch build, the HUD classification and collection,
the cache flushes) is 11-19% of the emulation thread's gameplay time on the console (`order_frame` alone 59 ms a second,
outside the `rnd` counter). It reads nothing the guest can change once STARTRENDER has taken its snapshot, so it can run
on another core, one frame behind, while core 0 runs the next game frame. Config `render_job` (`hw.h`; hwsys.c default 1): `0` builds the render inline on the emulation thread (the texture
lookups where the build asks for them, in draw order), `1` runs the job on a worker (core 2). Phase 1 was
the split in the core (`ta.c`, `pvr_hud.c`), the worker and the host proof. Phase 2 moved the renderer's build into the
job (`pvr_c3d.c`: `rj_render`, `rj_build`, `rj_apply`, `rj_join`), wired the worker from the renderer's init, and added
the fixes below ("Phase 2").

### What runs where

Two threads: **E**, the emulation thread (core 0: `sh4_run`, the TA parser, STARTRENDER and the render hook, the
present, every citro3d call), and **J**, the job thread (core 2, priority one below the main thread's, i.e. below the
sound worker, which is on core 3; `source/platform/3ds/render_job.c`). With `render_job` 0 J is E and
the same functions run one after the other.

| step | runs on | what | where |
|---|---|---|---|
| `slot_begin` | E | the register snapshot (`PvrFrame.regs`, 8 KB), the context's arrays, `vert_zmin/zmax`, the background (reads VRAM), the sort parameters (`g_ta_tsort`, the render area, the local-pair verdict, which reads the game's event variable), a hold on the slot and the capture context | `ta.c` |
| `rj_join` (the hook's first step) | E | the previous job ends, its result is applied (`rj_apply`) | `pvr_c3d.c` |
| `flip_at_render` | E | presents the previous frame, or drops it | `pvr_c3d.c` |
| epochs, `frame_clobbered` | E | everything that reads or changes the texture cache, VRAM write flags, the game's registers | `pvr_c3d.c` |
| `pvr_hud_snapshot`, `rj_lookup_all` | E | the boss gauge's level and name, the field ring counter's and the race bar icon's sprites (game RAM, `stage_progress`), the game mode (`snap.menus`: the game's menus, for the Menu picture; at the post kept only while `bottom_c3d_game_bg`) and the picture's dim (`under_dim`, config `bottom_dim`); the texture of every polygon that owns a triangle, in polygon order, into a per-polygon `Tex *` array, and of the HUD extras | `pvr_hud.c`, `pvr_c3d.c` |
| `rj_render`'s post | E | `g_pending`, `g_render_use`, `g_pend_verts`, `g_frame_verts`, then `render_job_post` (`g_held`, `g_pend_w1`, `g_pend_field` follow in the hook) | `pvr_c3d.c` |
| `ta_frame_order` | J | the draw order: radix sort, grid refinement, local pairs; the counts | `ta.c` (**job part**) |
| `pvr_hud_classify_snap` | J | the HUD classifier, from the frame and the snapshot | `pvr_hud.c` (**job part**) |
| `rj_build` | J | the uniform inputs, the background quad, `hud_classify`/`hud_collect`/`hud_synth`/`hud_extra`, the index and batch loop (`poly_batch`, `window_move`), the flushes; writes through `RjTarget` and `RjResult` only | `pvr_c3d.c` (**job part**, `c3d_job_part.h`) |
| `ta_frame_release` | J (last step of the job) | the context and the slot are the TA's again | `ta.c` |
| next STARTRENDER's `rj_join`, flip | E | the result becomes the renderer's (`rj_apply`), the flip draws the batches J built | `pvr_c3d.c` |

`g_ta_job_deferred` 0 (`render_job` 0, an Old 3DS, a worker that did not start): `ta_start_render` runs `slot_begin`,
`ta_frame_order`, the hook and `ta_frame_release` in a row on E; the hook gets a complete frame (order and counts)
exactly as before, builds it inline (`rj_render` with lazy texture lookups: `get_tex` where `poly_batch`,
`hud_collect` and `hud_extra` ask for it, as they always did) and applies the result at once; the frame is the TA's
again when the hook returns. 1 (`render_job` 1 and the worker started): the hook gets the frame without its order and
owns it until it calls `ta_frame_release` (the job does).

### Ownership rules

These are what the code relies on; `ta.h` ("the render job"), `render_job.h` and the job-part comments in `ta.c` and
`pvr_hud.c` say the same in place.

1. **One writer per datum, handed over by an atomic with release/acquire.** The hand-overs are: `TaSlot.busy`,
   `TaCtx.busy` (a count), `g_order_owner`, and the executor's `pending` flag (post: release; join: acquire). Nothing
   else is shared mutable state between E and J without one of them.
2. **Frame slots.** `ta.c` has two `TaSlot`s (a `PvrFrame` first). STARTRENDER N fills slot N&1 and holds it
   (`busy` 1) until `ta_frame_release`; it needs the slot of N-2, which the hook of N-1 joined: if it is still held,
   E waits (`g_ta_job_wait`, counted in `TaJobStats.waits`) and, with no executor, releases it by force (`forced`).
   A frame's `polys`, `verts`, `tri_poly`, `ntris`, `regs`, `bg`, `vert_zmin/zmax`, `frame_id` are written by E before
   the hook and are read-only for everyone until the release (with ta_defer the vertices of the DMA chunks and
   `vert_zmin/zmax` are filled by `ta_frame_order`, below). `order`, `n_opaque`, `n_punch`, `n_trans` are written
   only by `ta_frame_order` (J, or E in inline mode), and read only after it.
3. **Capture contexts.** `ctx->busy` is the number of frames holding the context's arrays (`polys`, `tri_poly`,
   `verts`, `npolys`, `ntris`). `ctx_for_key(create)` (TA_LIST_INIT) never returns a held context: one with the key that
   is held gives up the key (`used` 0) and the oldest idle one is taken; STARTRENDER (`create` 0) finds a held context
   by its key (a second render of the same capture reads, it does not write). Nobody writes a held context: a
   polygon that arrives after STARTRENDER with no TA_LIST_INIT is dropped in deferred mode (`new_poly`, counted in
   `TaJobStats.late`; the game does not do it, 0 in the replays), and the polygon in progress ends at STARTRENDER.
   With two frames held at most, four contexts always leave one idle. `ta_set_vert_hooks`' `busy(p)` (the renderer's
   vertex arrays that the GPU still reads) is unchanged and still decides whether an idle context gets a new array.
4. **The draw order's memory is the job's.** `g_order`, its capacity, `g_sort_buf` (and the `GsArena` laid over it), the
   radix histogram, `g_gs`, `g_gl`, the sort statics (`g_sort_*`, `g_cull_*`) belong to the frame that owns
   `g_order_owner`; `ta_frame_order` takes it (a second frame calling while another owns it is refused, `clashes`),
   `ta_frame_release` gives it back. Its allocation (`malloc`/`realloc`, grow-only, a handful of times a run) is counted
   in `g_job_bytes`/`g_job_fails`, not in the capture counters E updates, and is logged by E at the next STARTRENDER.
   `g_ta_bytes`, `g_ta_fails` are E's.
5. **The job part reads no guest state.** In the job part of `ta.c`, `pvr_hud.c` and `pvr_c3d.c` (the regions between
   the two `#include "job_part.h"` lines, or in `pvr_c3d.c` the two `#include "c3d_job_part.h"` lines around `TexMemo`
   .. `rj_build`) the accessors of main RAM (`sa_rd*`, `g_ram`), VRAM (`g_vram`, `vram_map32`), the
   Holly registers (`holly_reg_ptr`), the log (`dc_log`), `emu_where_set`, `sh4_fpu_host_begin`, and the two settings E
   snapshots (`g_ta_tsort`, `g_ta_tlocal`) are not declared: the compiler refuses them (in any build, host or ARM).
   `c3d_job_part.h` adds the renderer's own E-side names (70: the texture cache and its `get_tex` family, the
   present's state, `g_pending`, `g_held`, `g_frame_w/h`, the output globals that `RjResult` carries, citro3d and the
   where-marks); negative tests (`g_use_counter` or `get_tex` inserted into `rj_build`) fail to compile.
   What the job part needs from the guest is taken by E at STARTRENDER:
   the registers (`PvrFrame.regs`), the sort parameters (`TaSortParams`), and the HUD's `PvrHudSnap`.
6. **Textures belong to E.** `get_tex`, `get_tex_whole`, `yuv_decode`, the cache (`g_tex`, hash chains, epochs),
   `tex_evict_old` run on E only. J sees a texture as an opaque `Tex *` taken from the per-polygon array E filled (and
   the `PvrHudSnap.extra_tex` pointers) and reads nothing through it: `texenv_key` only tests the pointer for NULL; the
   fields (`pa3`, the format, the filter state) are read by the present on E after the join. The array is filled after
   the previous frame was presented, so that frame's textures are protected by `tex_in_flight` as today; a texture that
   a frame posted to J references counts as in flight from the post until the frame's present has been followed by the
   next `C3D_FrameBegin` (its `last_used` is `g_render_use`; `g_render_use` is set at the post, not by J). If the
   lookups of frame N+1 are ever moved before the present of frame N, `tex_in_flight` must also answer 1 for `g_pending
   && used >= g_render_use`.
7. **The renderer's output buffers are the job's between post and join, and the job names them only through its
   target.** `g_batches`, `g_gb[g_build]` (index buffer and background quad), `g_hud_flags`, `g_hud_info`,
   `g_hudv/g_hudb[g_hud_build]` are written by J through `RjTarget` (pointers E sets at the post; the verify mode's
   shadow has its own). Everything else J reports goes into `RjResult` (counts, the HUD's counts, name and fade index,
   the uniform inputs `xform`, `fogt`, `fog_dens`, `zmin`, `zscale`, `pt_ref`, `fog_color`, the run times, the flush
   counters): E copies it into the globals at the join, in `rj_apply` (`g_nbatches`, `g_nverts`, `g_hud_*`, `g_xform`,
   `g_fogt`, `g_zmin`, ...). E reads or writes none of these between the post and the join (rule 12), except for
   diagnostics that read them on purpose without acting on them (a torn or one-frame-old value is harmless). The buffer
   indices `g_build` and `g_hud_build` are read by E when it posts and passed in the job; E flips them only in a
   present, which comes after a join. `g_frame_w/h` are E's alone: the job takes copies (`RjJob.frame_w/h`).
   `c3d_job_part.h` makes the E-side names undeclared inside the job part (the compiler refuses them).
8. **State E sets at the post, not J.** `g_pending`, `g_held`, `g_pend_w1`, `g_pend_field`, `g_pend_verts` (so that the
   vertex array counts as busy at once), `g_frame_verts`, `g_render_use`, `g_use_counter`, `g_renders`,
   `g_last_render_frame`: they decide what E does in the present and in the next render, and are never written by J.
9. **Settings.** J reads only values that cannot change while a frame is in flight, or that E copied into the job's
   argument at the post: not `g_hud_mode` (a touch held for half a second cycles it: copy it), not `bottom_c3d_live()`
   (copy it), not `g_ta_tsort`/`g_ta_tlocal` (E's `sort_params` copy them). `g_pvr_hud_boss_name`,
   `g_pvr_hud_gauge_center`, `g_pvr_hud_field_rings`, `g_cfg.bottom_rings`, `g_cfg.tex_hold`,
   `g_pt_ref`'s source register and the buffer sizes are set at config load or taken from the snapshot and not changed
   again.
10. **FPU.** The job runs with round-to-nearest, flush-to-zero and default NaN, the mode E has outside `sh4_run`
    (where the render hook runs: `ta_start_render` brackets it). libctru starts a thread with FPSCR 0x03000000, which
    is that; `render_job.c` sets it anyway. The host executor sets FTZ/DAZ in its thread (Windows does not copy them).
11. **J does not log, profile or touch the where-marks.** No `dc_log`/`hwlog_printf`, no `g_emu_where`, no
    `hw_pmuph_mark`, no citro3d call, no libctru call other than the cache flush (`rj_flush`) and
    `svcGetSystemTick`. J writes no counter another thread reads: its tick counts and flush counts are fields of
    `RjResult` that E adds to `g_rt_tris`, `g_hud_ticks`, `g_c3d_flush_calls/_ticks` at the join (a 64-bit counter
    two threads write is torn on ARMv6); the executor keeps one-word values (the last run time, the step) that E sums.
12. **Join points (E).** Every E-side reader or writer of rule-7 data goes through `rj_join` first (cheap when no job
    is in flight; it applies the job's result): the render hook's first step, before `flip_at_render` (both its
    branches) and everything else; `pvr_c3d_present_inner` when it will draw (`fresh`, the live-FB_R_SOF1 case, and the
    framebuffer view, which writes the index buffer's background quad), then `fresh` is recomputed: a failed job has
    dropped its frame; `draw_framebuffer` (an assert); `pvr_c3d_exit` and `pvr_c3d_job_join` (the APT hook in
    main.c, on suspend and sleep: no flush IPC of the worker is in flight while libctru releases the GPU right); and
    `g_ta_job_wait` (ta.c waits for a held slot or when every context is held) is `rj_join`, not `render_job_join`.
    `present_bottom_only` and the HUD redraw read the shown HUD buffers (`g_hud_shown`), which J never writes
    (`g_hud_shown != g_hud_build`), and need none. The hook's early outs (a small off-screen pass, a texture-held
    render) release their frame at once.
13. **Failure and fallback.** `render_job_init` returns 0 (Old 3DS, thread refused, the thread did not start on core 2):
    `g_ta_job_deferred` stays 0 and everything is inline. `ta_frame_order` returning 0 (no memory) means the frame is
    not drawn, as the inline path always did.
14. **Caches.** J flushes what it wrote itself (the index buffer and background quad, the HUD vertices) with the method
    `flush` chose (`svcFlushProcessDataCache` after a good probe, else the GSP IPC). The TA's vertex array was written
    by E (core 0): its clean has to reach lines dirty in core 0's L1. The GSP route (`GSPGPU_FlushDataCache`, executed
    by a service on another core) already does that every frame; the SVC called from core 2 is unproven for it. So J
    flushes the TA's array through the GSP whatever `flush` says (`rj_flush(.., own = 0)`), and uses the SVC only for
    what it wrote (with ta_defer that includes the vertices it decoded itself: `PvrFrame.dfr_first/dfr_count`, cleaned
    with the SVC before the GSP flush of the whole array). **Not provable on the host or in Azahar; a console run is the test
    of it (end of "Phase 2")** (garbage or stale triangles on the top screen). A boot probe
    that would prove the cross-core SVC (E writes, J cleans with the SVC, a GX copy to a second buffer, E compares) was
    left out: nothing in the console runs needed the SVC for the array.
15. **A job that cannot build drops its frame.** `ta_frame_order` can fail (no memory for the order or sort
    buffers); the build then reports `RjResult.ok` 0 and writes nothing else. `rj_apply` drops the frame as
    `flip_at_render`'s drop does (`g_pending` 0, `g_held` 0, `g_pend_verts` NULL, the batch count 0, the HUD
    buffer's count 0) and counts it (`rjob: dropped`), so no present ever draws stale batches or indices with a new
    frame's vertex array.
16. **Verify mode** (hardware-test builds; `-DPVR_RJ_VERIFY`; hwsys.c clamps `render_job` 2 to 1):
    at the post E builds the frame itself into shadow buffers (`RjShadow`, about 1 MB of heap), J builds it for real,
    and `rj_apply` compares the two (result fields, every batch, the indices of every batch, the background quad, the
    HUD vertices, batches, flags and info, the draw order's checksum); the picture uses J's. It shows on the console
    what the host cannot: a missing barrier, a stale read, a datum the rules missed that E changed while the job ran.
    Not for speed numbers. `-DPVR_RJ_SLOW_MS=n` (test builds): the job sleeps n ms first, so it straddles the next
    STARTRENDER.
17. **Diagnostics.** The `rjob:` line (every 600 top presents in the hardware test, and at exit): frames posted
    / run inline / dropped, the worker's jobs and run time, how often and how long the joins waited (the number that says whether
    core 2 keeps up), `TaJobStats` (waits, clashes, forced, late polygons, late-triangle contexts), verify runs and
    mismatches, asserts (a job open where none may be; each logged once), the worker's stack use. E waits in `rj_join`
    under its own where-kind (`EW_C3D_JOIN`, `c3d_job_join` in hang reports); after a second of waiting
    `render_job_join` logs the job's step (`order`, `uniforms`, `hud`, `loop`, `flush`, `release`) and how long it has
    run, every five seconds, and never gives up; the hang report has a `hang: render job worker` line with the same.

### The protocol of the hook (deferred mode)

```
E: STARTRENDER -> slot_begin (hold) -> hook(f) = pvr_c3d_render -> pvr_c3d_render_inner
   inner: small off-screen pass                      -> ta_frame_release(f); return
          rj_join()                                  (the previous frame's job ends, rj_apply; first, before any datum of the job is touched)
          flip_at_render if a frame is held          (draws what that job built, or drops it)
          g_frame_w/h, g_use_counter++, epochs, frame_clobbered (a held render) -> ta_frame_release(f); return
          rj_render(f):
            the HUD's share of the game (pvr_hud_snapshot), the texture of every polygon with a triangle (rj_lookup_all),
            the pending frame's state (g_render_use, g_pend_verts, g_frame_verts, g_pending), the verify mode's shadow build,
            render_job_post(rj_job_main, &g_rj)
          g_held, g_pend_w1, g_pend_field
   rj_job_main(job) on J: rj_build: ta_frame_order(f); uniforms; HUD; batches and indices; flushes;  ta_frame_release(f)
E, later: rj_join -> rj_apply (counters, the result into the renderer's globals, or the drop) -> the flip draws it
```
Without a worker (`render_job` 0, or a worker that did not start) `rj_render` builds on E with lazy lookups and applies
at once.

### Host proof (phase 1)

`SA_RJ_CHECK=1|2` (host runner; `source/platform/host/rjcheck.c`, `render_job_host.c`) installs a render hook that, for
every render, builds the frame twice and compares: **inline** at the STARTRENDER on E, the way the renderer has always
built it (the HUD classifier reads the game itself), and **deferred** on the executor thread from the snapshot, started
at once (`1`: it runs while the guest goes on) or only when the next render begins (`2`: the guest has run a whole game
frame, the capture went into other contexts, registers, VRAM and RAM moved). It memcmp's the draw order and counts
(`ta_frame_order`), the HUD flags, `PvrHudInfo`, collected HUD vertices and batches, the shader-uniform inputs (z range,
alpha reference, fog tables), the batch table and the index buffer. The host has no citro3d: the last four are a port of
`pvr_c3d.c`'s `render_gpu`, `poly_batch`, `window_move`, `hud_collect`, `hud_extra` and `fog_setup` (the texture a
token, the GPU state words a mix of their inputs), the spec for the renderer's part. Other switches: `SA_RJ_SOFT=1` (run the
renderer hook that was installed before, on the inline order: the pictures are what they were), `SA_RJ_SLOW=ms` (the job
sleeps first: it straddles the next STARTRENDER), `SA_RJ_JFIRST=1` (ta_defer: the worker completes each frame, decodes
the kept DMA chunks, before the inline build touches it), `SA_RJ_BREAK=flip|poke|hud` and `SA_RJ_NO_FTZ=1` (negative
controls, below), `SA_RJ_QUIET=1`. It does not combine with `SA_RENDER_SPARSE`, `SA_BOT_SHOTS` or `SA_MOVIELOG` (they
replace the hook).

Results (the PC runner, exact tables): `replay` of play3b (16,471 renders), attract1 (42,741) and
movie1 (8,075), early and late: **0 differences in 67,287 compared renders per mode**, every replay checkpoint still
matching (the check changes no emulated state); the 5,600-field run with `SA_RJ_SOFT=1` (3,235 renders, rendering on): 0
differences, the last state line `02255704 12015987 B63DA59D ... ta 45AA7EEC ex EF149412` and the final picture
byte-identical to the base runner's, early and late; play3b under `SA_TSORT=3 SA_TLOCAL=1`, `SA_TSORT=0` and with a job
that sleeps 8 and 25 ms (it straddles the next STARTRENDER, every join waits): 0 differences. The inline path itself did
not move: `SA_PVRHASH` (a hash of the whole captured frame: vertices, polygons, draw order, counts, registers,
background, per render) over play3b, attract1 and movie1 is the same file, byte for byte, as the runner built from the
build without the job writes. Negative controls: `SA_RJ_BREAK=flip` (an order entry changed in every 50th deferred
result) 326 differences; `SA_RJ_BREAK=poke` (the game's level variable changed under a legacy build) 613 differences =
exactly the 613 renders with a boss gauge; `SA_RJ_BREAK=hud` and `SA_RJ_NO_FTZ=1` see none (the HUD variables changed
between consecutive renders only 5 times (level) and 3 times (ring sprites) in play3b and the race bar's icon never
appears; no denormal depth occurs): the guards against those are the compile-time ones (rule 5) and the worker's FPU
setting (rule 10). Coverage of play3b: 15,882 renders with translucent triangles, 6,192 with HUD polygons, 613 with the
boss gauge, 285 with the ring counter sprites; peaks 15,538 triangles, 1,195 polygons, 2,952 batches, 47,078 indices.

Not covered by the host (risks for the console run): a race on a datum the check does not compare
(it compares everything the job writes), cache coherence between core 0 and core 2 for the GPU's buffers, the
scheduling of a priority 0x31 thread on core 2 (alone there), the time the job takes there, and
`GSPGPU_FlushDataCache` from a second thread.

### Phase 2: what changed, what was checked

Changed: the renderer's build runs in the job (`pvr_c3d.c`, rules 5, 7, 8, 12, 14, 15); the worker starts from
`pvr_c3d_init` (`rj_init`, when the config's `render_job` is on); and:
the core test is skipped on an emulator (`g_is_emu`: Azahar leaves `svcGetProcessorID`'s result unset), a failed job
drops its frame, the TA's vertex array is flushed through the GSP whatever `flush` says; the stats are summed by E; the
log writer thread runs one priority level below the worker if it lands on core 2 (0x32 against 0x31, so it never queues
ahead of a job; core 1 by default); the APT hook joins; a watchdog; a verify mode; test knobs
`-DPVR_RJ_SLOW_MS=n` and `-DPVR_RJ_FAIL_EVERY=n`.

Checked: host gates (g5600 three ways, g5600-fast, fast-replay; `rjcheck` play3b late, movie1 late and attract1 early: 0
differences in 16,471, 8,075 and 42,741 renders, 0 late polygons); both fast builds link below `0x04000000` (play
`__end__` 0x024F44E8, hardware-test 0x02580588); in Azahar at 100% (the fast hardware test, the fast replay,
`stop_at=9300`, 256 shots over six `shot_ranges`): `render_job=0` and `1` give 256/256 byte-equal shots and the same
state hashes at 3000/6000/9000; the `rjob:` line of the `1` run shows 5,387 frames posted, 5,387 jobs on the worker, 0
inline, 0 dropped, no waits or clashes in the TA, 0 asserts, 1,924 bytes of worker stack; the verify build
(`-DPVR_RJ_VERIFY -DPVR_RJ_SLOW_MS=3`): 5,387 verify runs, 0 mismatches, shots equal; the base's own hardware-test build
gives the same 256 shots, so `render_job=0` is the inline path unchanged; failure injection (`-DPVR_RJ_FAIL_EVERY=7`): 397 of 2,784
frames dropped, no asserts, the shots that differ show the previous picture. Not testable on Azahar: the HOME menu (a
3dsx gets no suspend; the two presses of the emulated HOME key produced no `apt:` event, so the join in the APT hook is
unexercised), and everything in the list under "Not covered by the host" (coherence, the cross-core SVC, scheduling,
allocator locks, ARM memory ordering). A console run is the test of those: on a New 3DS the final `rjob:` line shows 11,434 frames posted, 0 run inline, 0 dropped, 0 TA waits, 0 asserts, and
all 7 hash checks say `match`. (The log does not by itself prove that no garbage triangle was ever on the screen; the
run's 22 screenshots in `shots/` are the other check.)

### ta_defer: the display-list DMA parse in the job

The game sends the end of each picture's display list with the channel-2 DMA (`SB_C2DST = 1` at guest `0x8C650CEA`,
`ch2_dma` in `dc_hw.c`): 100-500 KB of TA parameters that `ta_fifo_write` parsed inside that one store, on the emulation
thread (measured: 2.95 ms per game frame in the Chaos 0 fight, 1.18 ms in Emerald Coast act 1, Azahar at 100%). Config
`ta_defer` (`hw.h`; host `SA_TA_DEFER`; default 1 in both apps; it takes effect only when
the render job's worker started, `pvr_c3d.c` `rj_init`) splits that parse: the emulation thread keeps what the rest of
the system can observe at the DMA and copies the units; the job decodes the vertices later, before it orders the frame.
`0` = the old path, exactly (an Old 3DS, `render_job` 0 and a failed worker start always run it).

**What the parse does that anything can observe** (all of `ta_fifo_write`'s effects; nothing else is written):

| effect | who sees it | kept how |
|---|---|---|
| `holly_raise(HOLLY_TA_*_END)` for each end-of-list parameter of a list that had a type | the guest (SB_ISTNRM; the game's Kamui waits on them), in stream order, inside the store, before `HOLLY_CH2_DMA_END` | the walk finds the list ends; raised after the walk, in order, in the same store (no guest code runs between) |
| `g_frame_lists`, `g_frame_bytes` (-> `ta_stats`, perf lines, `g_stats.ta_lists/ta_bytes`) | logs only | updated by the walk |
| the parser's state (`g_list_type`, vertex size, `g_pcw`, current polygon, face and sprite colours, user tile clip, strip, 64-byte half) | the next TA input: store-queue writes, the natives' direct vertices, the next DMA | the walk ends with the state the old parse ends with (`ps_store`); a chunk that would leave a strip or a 64-byte half open is not deferred |
| `TaCtx.polys`, `npolys`, `tri_poly`, `ntris`, capture growth, `g_ta_dropped`, `g_ta_bytes` | `slot_begin` / the texture lookups at STARTRENDER (polygon records, `poly_has_tri`) and every renderer | written by the walk, exactly where the old parse writes them |
| `TaCtx.verts`, `zlo/zhi` (`PvrFrame.verts`, `vert_zmin/zmax`) | the draw order and the render build, after STARTRENDER | **deferred**: the walk reserves the slots; `ta_frame_order` (J) fills them |
| the TA hash of the state log (`g_ta_hash`, `ta` column) | host gates | `ch2_dma` hashes the data before the parse, unchanged |
| guest RAM, VRAM, Holly registers, the DMA's own registers | the guest | **none**: the polygon FIFO parse writes none; the DMA's register effects (`SAR2`, `TE`, `C2DLEN`, `C2DST`, `CH2_DMA_END`) are in `ch2_dma` after the parse, unchanged; the movie fence (`movie_native_fence_range`) runs before the copy |
| YUV converter and direct texture paths of CH2 | the guest / VRAM | not deferred: only the polygon FIFO area (`is_fifo`) goes through `ta_fifo_dma` |

**Design.** `ta_walk.h` is the control logic of `ta_fifo_write`/`ta_param`/`param_size` once, compiled twice
(`TA_WALK_DECODE` 0/1) so that the two halves cannot disagree about where parameters and strips begin and end. SCAN (E,
in the DMA store, `ta.c` `defer_chunk`): copies each unit into the context's buffer (`TaCtx.dbuf`), walks it, records
polygons (`poly_record`, the old `new_poly`'s body), the triangle -> polygon index (`tri_room`/`scan_tri`, the old
`emit_tri`'s growth and limit), the list ends. It decodes no vertex. DECODE (J, `ctx_complete` in the job part of
`ta.c`, called by `ta_frame_order` before it orders): the same walk from the parser state the SCAN started with and the
SCAN's verdict for each polygon header (`TaCtx.hv`), writes the triangles into the reserved slots and merges the chunk's
z range into the context. The old parse is untouched and still parses everything that is not deferred. A chunk is
deferred only if the context was not drawn yet, no strip and no 64-byte parameter is open at its start or its end, it
holds no sprite (their corner maths runs under the guest's rounding-mode switch), there is room in the context's buffer
(3 MB) and chunk table (8), the vertices are decoded as the TA does (no debug full-bright view). Otherwise the old path
runs, counted in `TaJobStats.defer_inline`. If the capture's arrays cannot grow in the middle of a chunk the rest of the
chunk's triangles are left out (the old parse would retry the growth for each; out of memory is the only case in which
that differs).

**Protocol.** STARTRENDER's E part is unchanged except for two reads: `slot_begin` takes `ntris`, the polygon records
and the arrays as they are (the walk already made them), and, if the context has chunks not decoded yet (`ddone != dn`),
leaves `vert_zmin/zmax` for `ta_frame_order` (`TaSlot.zpend`). `ta_frame_order` (J, or E in inline mode and for the host
tools) calls `frame_complete` first: decodes the chunks, sets `vert_zmin/zmax`, `PvrFrame.dfr_first/count`. `ddone`
(atomic, release/acquire) counts the chunks decoded, so a second render of the same capture, or a frame the hook
dropped, is completed by whoever orders it next. The context is held (`busy`) from STARTRENDER, so E writes none of the
chunk buffer, table, verdicts or arrays while J reads them; a DMA into a drawn context is not deferred. J writes the
vertex slots (linear memory) and cleans them itself: `rj_build` flushes `[dfr_first, dfr_first + dfr_count)` with its
own SVC (`own = 1`) before the GSP flush of the whole array.

**Host proof.** `SA_TA_DEFER=1` runs it; `SA_TA_DEFER=2` runs the old parse for real and the walk beside it, chunk by
chunk, on a shadow of the context, and compares: the parser state after the chunk, the polygon and triangle counts,
every polygon record, the triangle index, the list-end interrupts (types, order), the statistics; then, when the frame
is completed (`SA_RJ_JFIRST=1` in `rjcheck`: on the worker thread), the decoded vertices (memcmp against the old
parse's) and the chunk's z range. `rjcheck` reports it (`ta_defer check:`). `tests/ta_strips_check.c` modes 2-5 run the
same checks on random streams with every vertex format, sprites, modifier volumes, user clips, strips cut anywhere,
64-byte parameters split between chunks, fragments of one unit, the direct entry mixed in, the job protocol's late
completion.

**Results.** Host: 0 differences in every comparison above over play3b (32,650 chunks), attract1 (75,222),
movie1 (12,732), the 5,600-field run with the pictures (6,414; final picture byte-identical to the old parse's) and 10
random-stream seeds (about 124,000 chunks each, modes 2-5); `SA_PVRHASH` of the three replays identical with
`SA_TA_DEFER` 0 and 1; the verify digest (each frame decoded twice, the second time on the other thread): 0 differences
in 67,287 frames; gates identical with the key on and off (g5600 three ways, replay, g5600-fps60, fps60-replay,
g5600-fast, fast-replay, replay-pf, bot, warp-script). Azahar 100%, the fast hardware test, the replay to field
21,300, ssaa 0: state hashes 7/7, 24 of 24 screenshots byte-equal to `ta_defer=0`; the `SB_C2DST` store on the emulation
thread per game frame: Chaos 0 fight 2.80 -> 0.68 ms, Emerald Coast act 1 1.11 -> 0.31, Chaos 0 cutscene 1.80 -> 0.52,
Station Square cutscene 1.55 -> 0.59; emulation-thread work per game frame without the replay benchmark's sound-sync
waits -4.2% (59.50 -> 57.02 ms), -3.0%, -2.6%, -2.5% in those four scenes; the job's run time +1.2 ms per frame (76.6 ->
90.3 s over 11,387 frames), the joins that waited 221 -> 355 (2.5 -> 3.5 s in all, mostly the menus). Whole-run work
587.2 -> 583.2 s (-0.7%): the emulated sound clock's sync waits grow by about what the emulation thread gains (they are
absent in the play app's real-time clock).

## Direct links and `ta_defer`

`ta_defer` is the display-list DMA parse in the render job (above); the direct links join v2 blocks
([fast-generated-set.md](fast-generated-set.md) section 6). After a change of the natives, `fast_sync.def` or the
tables, regenerate the fast set with an updated nolink list ([fast-generated-set.md](fast-generated-set.md), "The
nolink list and the links OFF trap"; [../BUILDING.md](../BUILDING.md) step 7). A link target that turns out to be a native makes `links_build` refuse and switches every link off without any
message on the screen: the only sign is the `links:` line in the boot log (see "The nolink list and the links OFF trap"
in [fast-generated-set.md](fast-generated-set.md)). Measurements: "Console measurements" above; on Azahar the total work
of the replay went from 587.5 s to 574.3 s (-2.3%), and the emulated sound clock's waits in the benchmark hide about two
thirds of `ta_defer`'s gain.

## Call links and the AICA DMA

Two speed targets from the profile of the Sonic stages. Every piece has a config key, default on in both
apps ([CONFIG.md](../CONFIG.md), "Speed switches").

| piece | key | what |
|---|---|---|
| the AICA DMA in one piece | `aica_bulk` | The console's 8C10F9E4 (2.0% of the play app's main thread) is the game's G2 DMA kick: `aica_dma` stored the ADX streams' PCM word by word through the generic store path, and with the real-time sound clock each word went under a hold of the sound side that first waited for the producer's chunk (the play log's `aud: waits` 24 a second, 14.9 ms a second). Now a main RAM -> sound RAM transfer is one sound-queue operation whose bytes sit in a 128 KiB ring (`aica.c` "the AICA DMA in one piece"), applied in queue order with the word stores' side effects; with the real-time clock it needs no hold. A transfer that touches the driver's mailbox window, does not fit the ring or the queue, or is not 4-aligned takes the word-by-word path. Counters: the play app's `aud:` line ends with `dma N dmakb K dmafall F`, the hardware test has an `sdma:` line per second |
| the TA walk's prefetch | `ta_pld` | 8C650B08's DMA kick (ta_defer's copy and walk on core 0) prefetches the list 128 bytes ahead (the console's probe: an L2 line in 17 instead of 41 ns). A hint; Azahar has no caches, only the console can show it |
| call links | `calllink` | `jsr`/`jmp @Rn` through a literal word leave through a private front-cache entry (`docs/design/fast-generated-set.md` 7). `calllink=0`: the entries stay empty (each such exit pays a failed test of about 8 instructions, then the front cache) |

Checked: every gate with the TESTING.md lines (the exact list, `g5600-fast`, `fast-replay`, `native-exits`,
`native-selftest`); the real-time clock's deterministic simulation (`SA_AUDIO_CLOCK=real SA_FAST_THROTTLE=50`, 5,600
fields) gives the same state lines with `SA_AICA_BULK` 1 and 0; the threaded test (`SA_RTSIM_THREAD=1`, 2,400 fields at
50%) 80.1 s, 1.0012 of the output rate, 0 underruns; the fast play3b replay with every call-link hit compared with the
front cache (`SA_CLINK_CHECK=2`): 10/10, 60.9 M hits, 0 mismatches.

Azahar, 100% clock, the fast hardware test's play3b replay to field 21300 (7/7 hash checks and 22 of 22 shots byte-equal
in all three runs; work fps = emulated fields per second of work):

| category | all off (`aica_bulk=0 ta_pld=0 calllink=0`) | the DMA and prefetch only (`calllink=0`) | all on (defaults) |
|---|---|---|---|
| movie | 62.7 / 13.4 / 59.0% | 63.0 / 13.7 / 59.0% | 63.0 / 13.5 / 58.3% |
| cutscene | 39.5 / 20.2 / 16.5% | 39.9 / 20.4 / 17.0% | 40.1 / 20.4 / 17.4% |
| gameplay | 30.8 / 14.3 / 0.4% | 31.1 / 14.5 / 0.4% | 31.3 / 14.5 / 0.4% |
| menu/loading | 34.9 / 1.8 / 41.4% | 35.2 / 1.8 / 41.4% | 35.4 / 1.8 / 41.3% |
| saving | 119.6 / 10.4 / 97.1% | 122.8 / 10.4 / 97.9% | 123.1 / 10.4 / 97.9% |
| all (work to field 21250) | 36.6 / 6.7 / 17.3% (580.0 s) | 37.0 / 6.7 / 17.5% (574.1 s) | 37.2 / 6.8 / 17.7% (570.9 s) |

(avg / 1% low / share of the time at full speed.) The DMA and prefetch -1.0% of the work, the call links another -0.6%,
together -1.6%. The hardware
test uses the emulated sound clock, so the DMA's hold (the real-time clock's waits) is not in these numbers; Azahar
models no cache, so neither the front-cache misses the call links save nor the prefetch. The console decides.

## Draw glue: the fused model draw

A speed target of the Sonic-stages profile (the five draw natives are 22% of Sky Deck act 3 and 11.5% of the slow
set). Config key `drawglue` (the apps, default 1; host `SA_DRAWGLUE`, default 1 in both modes, and
`SA_DRAWGLUE_STATS=1` for the counts; `core/video/drawglue.h` `DG_BUILD`).

- **What changed.** The Ninja basic-model draw is a chain of natives: a model entry (`g2_model`) calls the transform,
  the lighting, the Kamui context save, the mesh-set loop (`g2_mesh`) and the context restore; the mesh-set loop calls
  the strip submit or the near-clip walk per mesh set; the walk calls the clipper, which leaves after each of its `ldc
  sr`. Every call and return was an exit to the dispatcher (front-cache lookup, indirect jump, the caller entered again
  through its switch). With `drawglue=1` those callers call the stage's native as a C function and go on in the same
  frame when it comes back.
- **Exact by construction.** A stage is called only when the dispatcher would run that very native there now: the front
  cache holds it for the stage's PC at this `code_gen` (the slot is only looked at, never filled: no lookup of its own),
  nothing is pending and it fits the slice (`recomp_next_ok`'s test). While it runs, its final exit returns instead of
  chaining. The caller goes on only when the stage left at the caller's return address, no store hit watched code since
  the caller was entered, nothing is pending, it fits, and its entry tests still pass (FPU mode; the walk also gbr and
  its window lines). Anything else returns to the dispatcher from the state the stage published. So the same natives run
  in the same order on the same state; only the ways between them change. One out-of-line helper (`dg_run`) per call
  site keeps each site at about ten instructions.
- **A stage never enters generated code** (`DG_NO_FALLBACK` in `core/video/drawglue.h`). On the 3DS the generated blocks
  keep no r4-r10 (`-fcall-used-r4..r10`, docs/design/register-saves.md "Register saves of the generated code"); only the
  dispatcher's `recomp_enter` saves them. `nj_tex_strips` falls back into a generated piece when nothing fits; called as
  a stage it would come back to a C caller with that caller's registers lost. So a stage returns untouched there
  instead, the caller leaves, and the dispatcher runs the stage again. The host's clang has no such flag: no host gate
  can see this class of bug, only a review or a 3DS run.
- **The polygon header's stores** (`ms_hdr_fast`): the mesh loop's header writer stored through the generic path (two
  list slots in RAM, QACR0/1 through `area_write` -> `p4_write`, three or four store-queue words), about 200 of the mesh
  set's 1,100 ARM instructions. Now: one plain-RAM check of the two slots, the QACR
  registers set directly (`p4_write`'s default case does only that), the words straight into the queue; the only exit
  test is after the flush, as before. It stays in the g2 self-test builds, so `native-selftest` compares it with the
  interpreter.
- **Code size** (fast hardware test, `.text`): `game_native2.o` 59,387 -> 61,431 bytes, `ninja_native.o` 34,524 ->
  35,676, `drawglue.o` 692 (`dg_run` 436): +3.9 KB in all. `g2_model` grew 11,456 -> 12,932 (GCC duplicates the
  continuation after each call site; with `drawglue=1` the original copies are the cold ones). The new functions sit in
  the hand-written hot block of `source/platform/3ds/textorder.ld` next to their callers.
- **Azahar** (100% clock, the fast hardware test's play3b replay to field 21300, one build, three configs; 7/7 hash
  checks and 22 of 22 shots byte-equal in all three). Work fps avg / 1% low / share of the time at full speed:

| category | `drawglue=0` | the calls only (first build) | `drawglue=1` (calls + header stores) | 1 vs 0 |
|---|---|---|---|---|
| movie | 62.8 / 13.6 / 59.0% | 62.8 / 13.3 / 58.3% | 62.9 / 13.3 / 59.0% | +0.1% |
| cutscene | 40.0 / 20.4 / 17.2% | 40.1 / 20.4 / 17.3% | 40.4 / 20.7 / 17.7% | +1.0% |
| gameplay | 31.2 / 14.5 / 0.4% | 31.3 / 14.5 / 0.4% | 31.5 / 14.5 / 0.4% | +0.7% |
| menu/loading | 35.4 / 1.8 / 41.3% | 35.4 / 1.8 / 41.4% | 35.5 / 1.8 / 41.4% | +0.3% |
| saving | 123.1 / 10.4 / 97.9% | 123.1 / 10.4 / 97.9% | 123.1 / 10.4 / 97.9% | 0.0% |
| all (work to field 21300) | 37.1 / 6.8 / 17.6% (573.7 s) | 37.2 / 6.8 / 17.7% (572.5 s) | 37.4 / 6.8 / 17.9% (569.2 s) | +0.8% |

  Azahar counts about one cycle per ARM instruction and has no caches, so it sees only the instructions saved (the calls
  -0.2% of the work, the header stores another -0.6%), not the front-cache misses, the unpredicted indirect jumps or the
  instruction-cache lines the calls save. play3b is Emerald Coast and Chaos 0, not the draw-heavy acts (Sky Deck act 3,
  Speed Highway act 3). The console decides.

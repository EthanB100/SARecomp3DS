# config.txt and settings.txt

Both apps keep their files in `sdmc:/3ds/sarecomp/`. You don't need a `config.txt`: every key has a default, and the
keys a player usually changes are in the Menu's Settings, which saves them to `settings.txt`.

- The app reads `config.txt`, then `settings.txt` over it.
- The hardware test reads `test_config.txt` if it exists, else `config.txt`, then the run file you pick at start
  (`runA.txt` to `runD.txt`; [CONSOLE_TESTING.md](CONSOLE_TESTING.md), "The run selector"). It never reads
  `settings.txt`.
- One `key=value` per line. `#` starts a comment. A line over 319 characters is ignored.
- An unknown key, or a value a key doesn't accept, is listed on the log's `sys: config` line and changes nothing.
- The app never writes `config.txt`.

The defaults are set in `hw_config_defaults` and parsed in `cfg_key` (`source/platform/3ds/hwsys.c`). Where the two apps
differ, the table says "app" and "test". The benchmark build is the app built with `-DSA_AUTOSTART`
([BUILDING.md](BUILDING.md)); it behaves like the test where logging is concerned.

## Example

A play session recorded for a bug report, with supersampling on:

    record=1
    audio_clock=emulated
    ssaa=1

## Logs, recordings and reports

| Key | Default | Meaning |
|---|---|---|
| `log` | app 0, test 1 | `1` writes `log.txt` (the previous one becomes `log_prev.txt`). `0` writes nothing at all. The test and the benchmark build always log. In the app a `log=` line in `settings.txt` wins; see "Log and record" below |
| `record` | app 0, test 1 | `1` makes the log a recording: start time, every controller change, the starting card (`log_vmu.bin`), state checkpoints. It replays only if `audio_clock=emulated` was set too |
| `hash_every` | 3000 when recording, else 0 | Fields between state checkpoints (`hash:` lines). Each costs a freeze of about 0.1 s on a New 3DS. `0` turns them off |
| `stop_at` | 0 | Stop a replay at this field. `0`: at its last checkpoint |
| `crash` | `break` | After a crash: `break` (Luma's screen and a dump), `errf` or `exit` |
| `hang_s` | app 0, test 20 | Seconds without progress before `hang.txt` is written. `0` off |
| `flush_s` | app 1, test 2 | Seconds between log writes to the SD card |
| `log_thread` | 1 | `1` a writer thread on core 1 writes the log. `0` the emulation thread writes it |
| `log_gd` | app 400, test 100000 | Most `gd:` (disc read) lines in the log |
| `csv` | 1 | `0`: no `frames.csv` |
| `console` | 1 | Boot text on the bottom screen. `0` errors only. `2` keeps a status screen while the game runs (the HUD then stays on top) |
| `whereprof` | 1 | The profiling lines `where:`, `wpc:`, `wpk:` (the test adds `wherefine:`, `pmuph:` and the stamps); [CONSOLE_TESTING.md](CONSOLE_TESTING.md), "Where the time goes" |
| `probes` | app 0, test 1 | Short CPU, memory and SD card speed tests at start |
| `probe` | 0 | `1`: the CPU probes before the game boots, about 2 s, `probe:` lines in `boot.txt`; [CONSOLE_TESTING.md](CONSOLE_TESTING.md), "Probes" |
| `pmu` | `auto` | CPU performance counters: `auto` (off in emulators), `0`, `1` |
| `gpu_ab` | 0 | Test only. `1` switches one render-only knob on for short windows of a replay to time it; the picture is wrong inside those windows. See [design/gpu-ab.md](design/gpu-ab.md) |
| `shot_every` | app 0, test 1500 | Fields between screenshots. `0` none |
| `shot_ranges` | none | Field ranges with a shot every field, such as `2330-2380,28975-29030` (up to 8) |
| `shot_bottom` | 0 | `1`: each shot also saves the bottom screen |
| `movie_bench` | 0 | Test only. `1` times the boot movies' decoding at start and ends the run |
| `limiter` | `auto` | Never run faster than the Dreamcast. `auto`: on, except while the test replays and in the benchmark build |
| `linear_cap_mb` | 0 | Limit graphics memory to this many MB |
| `frameend_flush` | 1 | `0` flushes all graphics memory from the CPU cache every frame (slower; for ruling the cache out) |

## Picture

| Key | Default | Meaning |
|---|---|---|
| `aspect` | `stretch` | `stretch` fills the 400x240 screen. `4:3` (or `43`) keeps the Dreamcast's shape with black bars |
| `ssaa` | 0 | 2x2 supersampling: `0`, `1`, `auto` (on for a New 3DS). Sharper, but costs a lot of GPU time |
| `text_filter` | 1 | Smooth filtering of subtitles and hint windows so the letters survive the small screen ([design/rendering.md](design/rendering.md)) |
| `mips` | 1 | Use the game's mip levels, so distant textures don't shimmer. `0`: top level only |
| `mipflat` | 1 | With `mips=1`: flat 2D pictures (the item-box picture) pick a sharper level. `0` or `1` |
| `tcut` | 1 | Tree leaf cards drawn as cut-outs resolved by depth, then blended. `0` the game's plain blending. `2` cut-out only (test value) |
| `tsort` | 2 | Order of see-through triangles. `2` sorted and repaired on a grid. `0` unsorted. `1`, `3` another sort key without and with the repair |
| `tlocal` | 2 | Fixes layered close-ups such as Sonic's eyes. `0` off, `1` always, `2` only in story cutscenes |
| `tex_hold` | 1 | Hold the previous picture for a render that would show textures being overwritten at a level load |
| `present` | `flip` | `flip` shows a picture when the game displays it, as on a Dreamcast. `now` shows it when drawn, one frame earlier |
| `video` | 60 | `60` the game's 60 Hz mode (30 fps at full speed). `50` its 50 Hz mode (25 fps). Takes effect at the next start; a replay uses its recording's mode |
| `fps60` | 0 | The 60 fps mode exists only in the PC runner. Both apps refuse `1` and `2` and log `refused fps60` |
| `vbo_tris` | auto | Triangles per frame the renderer can draw (2000 to 64000) |
| `cmdbuf_kb` | auto | GPU command buffer in KB (256 to 4096) |
| `fbtex16` | auto | `1`: 16-bit texture for the menu and movie picture |

## Bottom screen and HUD

| Key | Default | Meaning |
|---|---|---|
| `hud` | `bottom` | Where the game's HUD goes: `bottom`, `top` or `off`. A finger held on the bottom screen for half a second cycles it for the session |
| `hud_gauge` | `corner` | The boss gauge on the bottom screen: `corner` or `center` |
| `hud_name` | 0 | `1`: the boss's name over the gauge instead of "Target:" |
| `bottom_bg` | 1 | Pictures on the bottom screen: the game's own menu picture in its menus, your own `.bg` pictures in `bottom/` elsewhere (made by `tools/packaging/mkbottom.py`). `0` black |
| `bottom_dim` | 100 | Brightness of those pictures, 10 to 100 percent |
| `bottom_progress` | 1 | Progress bar along the stage in action stages |
| `bottom_names` | 1 | The place name at the bottom left |
| `bottom_rings` | 1 | A ring counter in the adventure fields |
| `bottom_fps` | 1 | The fps counter at the bottom right. A save warning (`NO SAVE`, `SAVE ERR`) shows either way |
| `bottom_redraw` | 3 | When the bottom screen is redrawn (0 to 60). `0` every picture; `1` only when it changes; `N` also limits timer-only changes to every Nth picture |
| `froggy` | 1 | `1`: the game's Froggy model, read from your disc, turns on the bottom screen: on Sand Hill on a plain tone, and in Big's stages, while you play Big, smaller over the level's picture. `0` the level's picture only. Not saved in `settings.txt` |

## Sound

| Key | Default | Meaning |
|---|---|---|
| `audio_ms` | 90 | Sound queued ahead in ms (20 to 300). More rides through stalls; less means less delay |
| `audio_stretch` | 1 | Percent the sound may slow down (and drop in pitch) instead of breaking up while the game runs slow (0 to 20) |
| `audio_gain_db` | 6 | Output gain in dB (0 to 12) with a soft limiter. Output only |
| `audio_gate` | 0 | `1` mutes the sound after a second below half speed |
| `mix` | `auto` | Sound mixing: `auto`, `0`, `1` |
| `audio_clock` | app `real`, test `emulated` | `real` runs the sound by wall time, so it keeps tempo when the game is slow. `emulated` follows the game and is repeatable. A replay always uses `emulated`, so only recordings made with `emulated` replay |
| `audio_hold_ms` | 250 | Real clock only: fade out and hold after the game stops time for this long, such as a disc load (50 to 5000) |

## Threads and cores

The log's `sys: thread cores` line says where each thread ran. An Old 3DS has only cores 0 and 1.

| Key | Default | Meaning |
|---|---|---|
| `sound_core` | `auto` | The sound worker: `auto` (core 3, then 2, then 1), `main`, `1`, `2`, `3` |
| `disc_core` | `auto` | The disc read-ahead: `auto` (core 1 on a New 3DS), `main` (off), `1`, `2` |
| `log_core` | 1 | The log writer: `1` or `2` (that core first), `0` no thread |
| `whp_core` | 1 | The where sampler: `1` or `2`, `0` no sampler |
| `bg_core` | 1 | The bottom-screen picture loader: `-2` libctru's default, `0` to `2` |
| `core1_limit` | 80 | CPU share of core 1 in percent (5 to 89), used by the sound worker on core 1 and by the movie worker while a movie plays |
| `movie_core` | 1 | The movie decoder's core: `1` or `2` |

## Speed switches

These exist to measure what each part gains on a console. None of them changes the game; the ones marked display change
only the work behind the picture, not the picture. Leave them at their defaults.

| Key | Default | Meaning |
|---|---|---|
| `functier` | 1 | The function tier ([design/function-tier.md](design/function-tier.md)). `0` plain blocks |
| `cwindex` | 1 | Collision searches answered from an index ([design/natives.md](design/natives.md)) |
| `walkcf` | 7 | Collision list walks in closed form, a bit per walk. `0` off, `on` every walk that is built |
| `njdraw` | 3 | The model draw natives' second pass, a bit per change (`4` is built but off). `0` off |
| `drawglue` | 1 | The draw natives call each other directly ([design/fast-apps.md](design/fast-apps.md)) |
| `proven_waits` | 1 | A wait in which the game only waits (for the memory card, say) lets the field pass at once instead of running out its budget ([design/fast-runtime.md](design/fast-runtime.md), "Waits the table does not list"). `0` off. A replay takes the recording's state, not this key. The log says `sys: proven waits` and `fast: proven waits on` or `off` |
| `calllink` | 1 | Call links of the fast generated set ([design/fast-generated-set.md](design/fast-generated-set.md)) |
| `retlink` | 1 | Return links of the fast generated set |
| `aica_bulk` | 1 | The DMA into sound RAM as one operation |
| `render_job` | 1 | Display. The render build runs on core 2, one frame behind |
| `ta_defer` | 1 | Display. With `render_job=1`, the render job decodes the display lists' vertices |
| `ta_pld` | 1 | Display. Prefetch while walking the display lists |
| `flush` | 1 | Display. `1` flushes the cache with the direct system call, `0` through the GSP |
| `movie_decode` | `ahead` | Movies: `ahead` native decoder on a worker, `sync` native on the emulation thread, `game` the game's own decoder |

`native3` and `lagstep` are keys of older builds. They do nothing; a non-zero value is logged.

## Game, disc and buttons

| Key | Default | Meaning |
|---|---|---|
| `buttons` | 1 | `1`: A and B jump, X and Y act (spin dash), B is back in menus. `0`: by name, the only way to press the Dreamcast's X and Y |
| `keep_speed` | 0 | `1`: when the console falls behind, the game runs a third logic step per picture, as a lagging Dreamcast does: 20 fps, but the game keeps its pace ([design/lag-step.md](design/lag-step.md)). Not in 50 Hz mode |
| `tails_follows` | app 0, test 1 | `0`: Tails doesn't follow Sonic in most stages, which makes busy stages faster. `1`: the game decides, as on the Dreamcast. Applies at the next stage start |
| `home` | 1 | `0` blocks the HOME button |
| `gdi` | none | Which `.gdi` in the folder to open when there are several |
| `disc_check` | 1 | `1` refuses a snapshot or disc that isn't the European release. `2` also checks `1ST_READ.BIN`. `0` only logs, for a mod that changes IP.BIN ([MODS.md](MODS.md)). A modified disc cannot take the first start: start once with the unmodified disc, or copy the image to the card |

Skipping is always on in both games, normal and 3D; no key and no Menu row turns it off. START ends a story
cutscene. Once a warp has arrived, or with `card=0`: almost every one. On your own save: at most the first scene of
Sonic's, Tails', Knuckles', Amy's and Big's story, and only when the saved story state matches a proven context
(Sonic's and Tails' confirmed on a real save; the others proven on a fresh card, Tails' also on one card early in
Sonic's story); otherwise the scene plays, and START there shows a note on the bottom screen
([design/scene-skip.md](design/scene-skip.md)). START or A ends a story movie. Once a warp has arrived, or with
`card=0`: every one. On your own save: all but one (movie 7, on the Egg Carrier). `skip_cutscenes` and `skip_movies`
are keys of earlier versions: they do nothing, `config.txt` lists them as unknown in the log, and `settings.txt` drops
them at its next save.

## Test keys

For unattended runs, on a console or in the Azahar drivers (`tools/azahar/`). They are read from `config.txt`,
`test_config.txt` and the run files, never from `settings.txt`.

| Key | Default | Meaning |
|---|---|---|
| `card` | 1 | `0` runs without a memory card: `vmu_a1.bin` is neither read nor written, and the bottom screen shows `NO SAVE` |
| `keep_speed_rule` | `behind` | How `keep_speed=1` decides: `behind`, `selective`, or `always` (test and benchmark build only) |
| `tails_follows` | test 1 | `0` in the test sends Tails home at every level start of the replay. Its checkpoints then mismatch by design |
| `replay_any` | 0 | `1` replays a recording of another version without the version check. It won't match |
| `draw_skip` | 0 | Test only, a measuring key. Leaves out part of the model drawing (`1` lighting, `2` strips, `3` both) to time it. The picture is wrong; use it only in a yardstick replay. See [CONSOLE_TESTING.md](CONSOLE_TESTING.md), "The measuring key draw_skip" |
| `ndsp_core` | 0 | Test only. `2` or `3` moves libctru's sound thread off core 0, to measure what it costs |

## 3D (the 3D game only)

The 3D apps ("Sonic Adventure 3D" and its hardware test, [design/stereo-3d.md](design/stereo-3d.md)) read these
keys; the normal apps don't know them. `stereo`, `stereo_depth`, `stereo_pop` and `stereo_look` are also Settings rows
(below); the rest are test keys in `config.txt`, `test_config.txt` or a run file. A value out of range keeps the default.

| Key | Default | Meaning |
|---|---|---|
| `stereo` | 1 | `0`: the top screen is always flat |
| `stereo_depth` | 2 | The shift at infinity with the slider all the way up: `1` to `4` = 3, 6, 9, 12 pixels |
| `stereo_pop` | 0 | How far things may come out of the screen: `0` Off, `25` Low, `50` High (with `stereo_look=2`, play uses `stereo_e_pop` instead; cutscenes and menus still use this row) |
| `stereo_look` | 1 | Where the screen sits in depth: `0` fixed (`stereo_zc`), `1` by the kind of scene, `2` at the character |
| `stereo_force` | 0 | Test and hardware test only: this strength in pixels (0 to 12) whatever the slider says (on a console while the slider is above 0.1) |
| `stereo_zc` | 50 | The screen's distance for `stereo_look=0`, and in scenes the other looks don't set (5 to 200) |
| `stereo_k_<kind>` | see below | The screen's distance for `stereo_look=1` per kind of scene: `stage` 30, `field` 30, `boss` 20, `garden` 20, `subgame` 45, `sandhill` 30, `pause` 20, `results` 20, `menus` 40, `cutscene` and `other` 0 (= `stereo_zc`) |
| `stereo_e_<name>` | see below | `stereo_look=2`: `frac` 70 (percent of the character's depth), `pop` 25, `min` 10, `max` 100, `ms` 500 (time constant), `slew` 140 (hundredths of a natural-log unit a second), `band` 30 (thousandths), `cut` 160 (percent, at least 100), `dtcap` 250 (ms), `cutmove` 40, `cutmovek` 60 (percent), `dmax` 100000. `frac`, `min`, `max`, `slew`, `dtcap` and `dmax` must be above 0, the others 0 or more |
| `stereo_split` | 1 | `0` turns off the cut of world triangles at the pop-out limit (large floors then float in front of the character) |
| `stereo_split_eps` | 12 | The error the cut leaves, in hundredths of a pixel per eye (0 to 800) |
| `stereo_focus` | 0 | `1`: in cutscenes, results and menus the screen moves in to the nearest large thing |
| `stereo_glow` | 1 | `1`: glows and the lens flare's rings at infinity; `2`: only the sun's own light at infinity, where it lies over the sky; `0`: all on the screen plane |
| `stereo_cursor` | 1 | `0`: the Sky Chase cursor may jump to the screen plane when it rests |
| `stereo_window` | 100 | With Pop-out on, or Screen at the character (`stereo_look=2`, whose own pop-out is `stereo_e_pop`), the frame in front: each eye loses 2 x pop-out pixels on its own side (percent of that; `0` off; negative swaps the sides, to check the direction) |
| `stereo_edge` | 0 | Black bars of this many pixels on both sides of both eyes (0 to 16) |
| `stereo_cullpad` | 1 | `0`: the draw order's off-screen cull of translucent triangles is not widened in 3D pictures |
| `stereo_flat` | 100 | HUD and text at this percent of the front plane (only with Pop-out on, or Screen at the character) |
| `stereo_list` | 1 | How the right eye's commands are made: `1` a copy of the left eye's, `0` its own loop, `2` its own loop compared with the copy (a check) |
| `stereo_redraw` | 1 | `0`: a 3D picture taken back to 2D while nothing new is drawn keeps the left eye's picture |
| `stereo_drill` | 0 | Hardware test only: acts out a freeze for the guard (below); 3D is off at the next start of either 3D app |
| `stereo_retry` | 0 | Hardware test only: deletes the guard's file at the start |

**The guard.** Before the first 3D picture of a build (and again when a key that changes the GPU's commands changes:
`stereo_pop`, `stereo_flat`, `stereo_glow`, the bars and the frame in front, `stereo_list`, `stereo_look`,
`stereo_split`) the 3D apps write `sdmc:/3ds/sarecomp/3d_check.txt` with `state=trying`, and `state=ok` after four 3D
pictures finished. A start that finds `trying` (the console froze or lost power in between), or a 3D picture that stays
on the GPU for 2 seconds, turns 3D off and says so: the play app shows a page once, and its Settings row 3D reads
"Stopped"; A on it tries again. Both 3D apps share the file; the normal apps ignore it. Deleting it also tries again.

## The Menu's Settings

In the app, hold SELECT or press ZL+ZR to open the Menu. It has two rows, Warp and Settings. Settings has five groups
(six in the 3D game) and a reset row. A value you changed this session shows in gold, and a row that applies at the
next start says so.

| Group | Row | Key | Applies |
|---|---|---|---|
| Picture | Shape | `aspect` | next start |
| | Supersampling | `ssaa` | next start |
| | Smooth text | `text_filter` | at once |
| | Distant textures | `mips` | next start |
| 3D (3D game only) | 3D | `stereo` | at once |
| | Depth | `stereo_depth` | at once |
| | Pop-out | `stereo_pop` | at once |
| | Screen: By scene, Fixed, Character | `stereo_look` (1, 0, 2) | at once |
| HUD and bottom screen | HUD | `hud` | at once |
| | Boss gauge | `hud_gauge` | when the Menu closes |
| | Pictures | `bottom_bg` | at once; your own pictures may need a restart |
| | Brightness | `bottom_dim` | at once |
| | Progress bar | `bottom_progress` | at once or next start |
| | Place names | `bottom_names` | at once or next start |
| | Ring counter | `bottom_rings` | at once |
| | FPS counter | `bottom_fps` | at once |
| Sound and buttons | Volume boost | `audio_gain_db` | at once |
| | Face buttons | `buttons` | at once |
| Game | Keep game speed | `keep_speed` | at once |
| | Tails follows Sonic | `tails_follows` | next stage start |
| | Video mode | `video` | next start |
| Log | Session log | `log` | next start |
| | Bug-report recording | `record=1` with `audio_clock=emulated` | next start |

Up and Down pick a row, A or Left and Right change it, B goes back. The last row, "Reset to config.txt" (or "Reset to
defaults" without a `config.txt`), puts every row except the Session log back. There is no row for skipping: START
skipping is always on ("Game, disc and buttons" above).

The choices are saved to `settings.txt` when you leave Settings, if anything changed. The file holds only these 20 keys
(one for each row but the Bug-report recording, which writes `record` and `audio_clock`; the 3D app adds its four 3D
rows, 24 in all), in the same words `config.txt` uses, and wins over `config.txt` for them. The normal app drops the 3D app's four keys at its next save. It must end with a `# end` line; a file without it is not used, and the app keeps it as `settings.old` when it
next saves. To start over, use the reset row or delete `settings.txt`.

### Log and record

The app asks once, at the first start, whether to keep a session log ("No, thanks" is preselected). The answer is
saved as `log=0` or `log=1` in `settings.txt` and applies from the next start. After that, the Settings row, that line,
or deleting the file decides; a `log=` line in `config.txt` counts only while `settings.txt` has none. With no `log=`
line anywhere, `record=1` turns the log on. Without a log nothing is recorded.

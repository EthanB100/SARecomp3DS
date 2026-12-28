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
| `stop_at` | 0 | Stop a replay at this field (the hardware test also without a replay). `0`: a replay stops at its last checkpoint |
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
| `aspect` | `stretch` | `stretch` fills the top screen. `4:3` (or `43`) keeps the Dreamcast's shape with black bars |
| `ssaa` | 0 | 2x2 supersampling: `0`, `1`, `auto` (on for a New 3DS). Sharper, but costs a lot of GPU time. A picture the game renders while the 3D slider is up is drawn without supersampling (on two plain 240x400 eyes), also while it stays on screen after the slider goes down (the Menu open); one rendered with the slider down is supersampled (`ssaa3d=0` below: no 3D while it is on) |
| `top800` | app 1 (0 in an emulator), test 0 | A picture rendered while the 3D slider is down is shown at 800 dots across instead of 400 (sharper edges and small text); one rendered while it is up is shown in 3D, 400 dots for each eye. `0`: 400 dots with the slider down too, the way back should a console misbehave. In an emulator the app uses 400 dots without being asked, because Azahar's window shows only the left half of the 800; `top800=1` asks for them there too. With `ssaa=1` the 480x800 picture is averaged down the screen's height only; with `ssaa=0` the game draws a 240x800 picture. A console whose model cannot be read stays at 400 unless it is a New 3DS. The log line `c3d: top800` says what was used and which rule decided, and an `s3d: frame ... screen ... to ...` line each change while playing. The 800 dots without Supersampling, and the change while playing, are seen on a New 3DS XL; the 800 dots with Supersampling not yet on a console. There is no Settings row: a `top800` line in `settings.txt` is ignored and dropped at the next save |
| `fbvram` | `auto` | Where the top screen's two finished pictures lie: `1` in the graphics chip's own memory, where the screen reads them without holding up the processors, `0` in main memory, as before; `auto` is `1` on a New 3DS and `0` on the old models. With Supersampling on they stay in main memory, as there is no room. The picture is the same either way. In a replay on a New 3DS XL it saved 0.6 ms a picture together with `ndsp_core`, and in play the way to the HOME Menu and back showed no fault in the picture, at 800 dots and in 3D. `0` is the way back should the game stop at its start, at a screenshot or on the way to the HOME Menu. The log says `sys: top screen's pictures` ([design/rendering.md](design/rendering.md), "The top screen's pictures") |
| `text_filter` | 1 | Smooth filtering of subtitles and hint windows so the letters survive the small screen ([design/rendering.md](design/rendering.md)) |
| `mips` | 1 | Use the game's mip levels, so distant textures don't shimmer. `0`: top level only |
| `mipflat` | 1 | With `mips=1`: flat 2D pictures pick a sharper level, and the picture that slides in when an item box breaks is not blurred by the 3D object drawn before it. `0`: neither |
| `mipmake` | 1 | With `mips=1`: `1` makes the smaller copies (mip levels) of a texture that the game gives none, and draws surfaces far away or seen at a slant from them, as it does with the game's own. The graphics chip then has less to read, above all in Chaos 4's water, and such a surface shimmers less but looks softer. `2` takes them half a level earlier: softer still. `0`: such a texture is drawn from its full picture at every distance, as up to 0.5.0. Flat pictures (HUD, text, films, sprites that face the screen) stay as they are. The log says `c3d: mipmake` ([design/rendering.md](design/rendering.md), "Made levels") |
| `mipmake_ab` | 0 | Hardware test only, with `mipmake` on: the made levels are left out for this many pictures, then drawn with for as many, over and over. The log's line of each second has the graphics chip's time for both, so one run measures what they save |
| `texsharp` | 0 | With `mips=1`: sharper floors and walls near the player, in quarters of a level: `0` the level the 3DS picks by itself, `2` half a level sharper, `4` a whole one, the Dreamcast's own choice for a floor. The part of a floor in full detail then reaches about a fifth further with `2` and two fifths with `4`. It costs the graphics chip more time, and fine patterns crawl a little more in motion. Where that chip has less than 6.3 ms of a picture's time to spare (at 30 pictures a second: more than 27 ms of work) it glides back by itself, to `0` if need be, half a level in half a second; after 5 seconds with room it glides forth again, in two seconds. No effect with `ssaa=1`. The log says `c3d: texsharp` ([design/rendering.md](design/rendering.md), "Mip levels") |
| `texsharp_drill` | 0 | Hardware test only: from the picture with this number on `texsharp` is told that the graphics chip has no room for 150 pictures, then that it has for 300, over and over, so that its way back and forth can be watched anywhere, also in an emulator and with a screenshot of every picture |
| `tcut` | 1 | Tree leaf cards drawn as cut-outs resolved by depth, then blended. `0` the game's plain blending. `2` cut-out only (test value) |
| `tnear` | 1 | See-through pictures that lie on a floor or a wall, such as the red arrows in Sky Deck, are compared a hair nearer than they are, so that they do not flicker ([design/rendering.md](design/rendering.md), "Pictures on a surface"). `0`: at their own depth |
| `layers` | 1 | Flat pieces of a menu page that lie closer together than the 3DS's depth buffer can tell are drawn in the order of their depths: the bars in Options, in the song lists of Sound Test, on Emblem Results and on Trial Action Stage and the fields on Select a file show their colour ([design/rendering.md](design/rendering.md), "Layers of a page"). `0`: their shadows cover them, and they are black |
| `backdrop` | 1 | The plane behind everything has the colours the game gives its corners, evenly from one to the other, such as the sky from dark blue to violet and pink in Ice Cap 2 ([design/rendering.md](design/rendering.md), "Backdrop"). `0`: one colour, the first corner's |
| `colofs` | 1 | The light and gloss the game adds to a surface keep their colour, such as the blue moonlight in Big's opening scene ([design/rendering.md](design/rendering.md), "The offset colour"). `0`: only their brightness is added, so they look grey, as up to 0.5.0. The log says `c3d: colofs` |
| `colofs_ab` | 0 | Hardware test only, with `colofs` on: this many pictures are drawn with it, then as many as with `0`, over and over. The log's line of each second has the graphics chip's time for both, so one run measures what the colour costs |
| `tsort` | 2 | Order of see-through triangles. `2` sorted and repaired on a grid. `0` unsorted. `1`, `3` another sort key without and with the repair |
| `tlocal` | 2 | Fixes layered close-ups such as Sonic's eyes. `0` off, `1` always, `2` only in story cutscenes |
| `tex_hold` | 1 | Hold the previous picture for a render that would show textures being overwritten at a level load |
| `present` | `flip` | `flip` shows a picture when the game displays it, as on a Dreamcast. `now` shows it when drawn, one frame earlier |
| `present_early` | 3 | With `present=flip`: a picture that waits for its turn is drawn while the game works on the next one, so the graphics chip is done sooner when the game asks for it. The screen shows the same pictures in the same order. `3`: as soon as everything is ready, asked at every eighth polygon the game draws in its first step, at its wait between its two steps and at the end of a field; `2`: at that wait and at the end of a field; `1`: at the end of a field only; `0`: when its turn comes, as before. By the count it takes about 16 ms on average (9 to 22) off the way from a button to the picture in five slow acts, with `2` 10 to 12 ms; in a run on a New 3DS XL a picture was on the screen about 1 ms after its turn. Use `0` to compare a log with an older version's ([design/rendering.md](design/rendering.md), "A picture drawn before its turn") |
| `video` | 60 | `60` the game's 60 Hz mode (30 fps at full speed). `50` its 50 Hz mode (25 fps). Takes effect at the next start; a replay uses its recording's mode |
| `fps60` | 0 | The 60 fps mode exists only in the PC runner. Both apps refuse `1` and `2` and log `refused fps60` |
| `vbo_tris` | auto | Triangles per frame the renderer can draw (2000 to 64000) |
| `cmdbuf_kb` | auto | GPU command buffer in KB (256 to 4096) |
| `fbtex16` | auto | `1`: 16-bit texture for the menu and movie picture |

## Bottom screen and HUD

| Key | Default | Meaning |
|---|---|---|
| `hud` | `bottom` | Where the game's HUD goes: `bottom`, `top` or `off`. A finger held on the bottom screen for half a second cycles it for the session |
| `hud_top_scale` | 140 | With the HUD on the top screen: its size in percent of the game's own, 100 to 200. Each group of the HUD (each corner, the boss gauge, Tails' race bar) grows from its corner or edge; a group that would leave the picture or meet another one grows less |
| `hud_gauge` | `corner` | The boss gauge on the bottom screen: `corner` or `center` (Egg Viper's is too long to move and stays on the top screen) |
| `hud_name` | 0 | `1`: the boss's name over the gauge instead of "Target:" |
| `bottom_bg` | 1 | Pictures on the bottom screen: the game's own menu picture in its menus, your own `.bg` pictures in `bottom/` elsewhere (made by `tools/packaging/mkbottom.py`). `0` black (Froggy still turns there on Sand Hill and in Big's stages, `froggy`) |
| `bottom_dim` | 100 | Brightness of those pictures, 10 to 100 percent |
| `bottom_progress` | 1 | Progress bar along the stage in action stages |
| `bottom_names` | 1 | The place name at the bottom left |
| `bottom_rings` | 1 | A ring counter in the adventure fields |
| `bottom_fps` | 1 | The fps counter at the bottom right. A save warning (`NO SAVE`, `SAVE ERR`) shows either way |
| `bottom_redraw` | 3 | When the bottom screen is redrawn (0 to 60). `0` every picture; `1` only when it changes; `N` also limits timer-only changes to every Nth picture |
| `froggy` | 1 | `1`: the game's Froggy model, read from your disc, turns on the bottom screen: on Sand Hill on a plain tone, and in Big's stages, while you play Big, over the level's picture (with `bottom_bg=0` over black). `0` he does not show: the level's picture only. Not saved in `settings.txt` |

## Sound

| Key | Default | Meaning |
|---|---|---|
| `audio_ms` | 90 | Sound queued ahead in ms (20 to 300). More rides through stalls; less means less delay |
| `audio_stretch` | 1 | Emulated clock only (`audio_clock`), so it does nothing in the app as it ships: percent the sound may slow down (and drop in pitch) instead of breaking up while the game runs slow (0 to 20) |
| `audio_gain_db` | 6 | Output gain in dB (0 to 12) with a soft limiter. Output only |
| `audio_gate` | 0 | Emulated clock only, like `audio_stretch`: `1` mutes the sound after a second below half speed |
| `mix` | `auto` | Sound mixing: `auto`, `0`, `1`. With `0` nothing is mixed: you hear silence, while the sound chip goes on for the game as usual |
| `audio_clock` | app `real`, test `emulated` | `real` runs the sound by wall time, so it keeps tempo when the game is slow. `emulated` follows the game and is repeatable. A replay always uses `emulated`, so only recordings made with `emulated` replay |
| `audio_hold_ms` | 250 | Real clock only: fade out and hold after the game stops time for this long, such as a disc load (50 to 5000) |
| `audio_quiet` | 1 | Real clock only: when you leave the game for HOME, close the lid or open the Menu, the sound fades out at once and stands still with the game, and it fades in again when the game goes on. `0`: it runs on for `audio_hold_ms`, and after HOME or the lid what was still queued is played first, which can crack. The log says `audio: frame N quiet ...` at each way back |
| `audio_runs` | 1 | Real clock only: the mixer takes each of the sound chip's channels up to 64 samples in one go, which costs the sound thread a fraction of the time. `0`: sample by sample, as before. You hear no difference (now and then a single sample is another one, [design/sound.md](design/sound.md)) |
| `sound_output` | `stereo` | `stereo` or `mono`: what "Sound Output" in the game's own Options starts with. The app writes it to `settings.txt` when you choose there, so the choice is still there at the next start. A replay takes its recording's |

## Threads and cores

The log's `sys: thread cores` line says where each thread ran. An Old 3DS has only cores 0 and 1.

| Key | Default | Meaning |
|---|---|---|
| `sound_core` | `auto` | The sound worker: `auto` (core 3, then 2, then 1), `main`, `1`, `2`, `3` |
| `ndsp_core` | `auto` | The thread of the sound library (libctru), which wakes about 200 times a second: `0` the game's own core, as before, `2`, `auto` (core 2 on a New 3DS, else core 0). `3` is only for tests: the system keeps that core for up to 8 ms at a time, and the sound chip wants its answer within 4.9. In a replay on a New 3DS XL the sound had no more breaks on core 2 than on the game's own core, and in play none was heard. `0` is the way back should the sound crackle. The log says `sys: ndsp thread core` |
| `start_wait` | 0 | From the start of the game to the film with the company's name the picture is black and there is no sound: 4.1 seconds, of which the app needs about 0.6. `0`: it does not wait out the rest. `1`: it does, as on a Dreamcast. Not in a replay or a recording ([design/boot-and-hle.md](design/boot-and-hle.md), "The black start") |
| `start_copy` | 1 | The app makes a packed copy of `postpal-main-ram.bin` beside it once (`postpal-main-ram.packed`, 4.3 MB), and later starts read that instead; the start that makes it takes some seconds longer. Only the image prepared from your disc and the PC installer's get one, so a changed `.bin` is always read itself. The copy may be deleted at any time. `0`: always read the `.bin`, and make no copy |
| `gd_big` | 1 | A disc command of more than 16 sectors is read from the SD card with requests of up to 128 sectors (301 KB). `0`: 16 sectors a request, as before. The log's `disc:` lines show the reads (`fsreads`, `ms`) |
| `gd_keep` | 1 | Files that every level load reads again (the common objects, textures and sounds, about 0.9 MB) are kept in 2 MB of memory instead of being read from the SD card each time; the renderer gets the memory back when it runs short. `0`: read every time. The log's `disc:` lines count the commands served so (`kept`) |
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
| `walkcf` | 63 | The game's searches (collision, items, motion keys) answered in one go, a bit per search ([design/natives.md](design/natives.md), "The searches in closed form"). `0` off, `on` every one that is built |
| `onepass` | 63 | Routines answered in one go, a bit each: `1` the vertex normals of a morphing model, `2` the draw context copied before and after each model, `4` the loop over a model's mesh sets, `8` a model's cull and what surrounds its drawing, `16` the arcs (asin, atan2) of the game's maths library, `32` a see-through model of up to 8 points (a shard of glass) drawn in one piece; it needs `8` ([design/natives.md](design/natives.md), "One pass"). `0` off, `on` every one that is built. The log's `sys: onepass` line says what is on |
| `routines` | 65535 | Small routines of the game answered with less work, a bit each: `1` the search for a joint in a skeleton, `2` the walk along a path, `4` which objects of the level come near (used where `objfar` is off or leaves the search to the game), `8` whether an object is near enough to stay, `16` the copy into and out of video memory, `32` the record scan, `64` unpacking files, `128` the search for a record, `256` building a sprite's polygon header, `512` handing that header to the library, `1024` the test of every object against every other, `2048` a very long search along a line, which "Tails follows Sonic" can cause as an act begins, `4096` one item of a sprite's drawing state set, its header built and handed over in the same go, `8192` a small sprite drawn, `16384` the level's pieces that can move, made into collision triangles again at every step, `32768` a light that stands in the library's table many times: its work done once (`32767` turns only this one off) ([design/natives.md](design/natives.md), "Small routines", "Level pieces that can move", "A light that stands there many times", "A very long line"). `0` off, `on` every one that is built. The log's `sys: routines` line says what is on |
| `trails` | 7 | The glowing trails that the game draws as loose polygons (Tails' spin attack while it is held, the lights that gather for the Light Speed Dash) and the light around Sonic once he has gathered it, a bit each: `1` the library's two calls that draw the polygons, `2` a step of Tails' trails, `4` simple models without textures and light ([design/natives.md](design/natives.md), "The glowing trails"). The picture is the same. `0` off, `on` all. The log's `sys: trails` line says what is on |
| `trifar` | 1 | The game's tests of a moving sphere step over the triangles out of its reach ([design/natives.md](design/natives.md), "The sphere query's far triangles"). `0` off. A replay runs in its recording's state (`fast: trifar on` or `off` in the recorded log; without the line: off), unless a config or run file names this key: then the key decides, and where it is not the recording's state the checkpoints compare main and sound RAM, not the CPU's hash, which counts instructions. The log says `sys: trifar` and `fast: trifar on` or `off`; the `perf:` line has the triangles of the second as `tri` and those stepped over as `trifar` |
| `objfar` | 1 | The game's search for the placed objects that come near passes over those that the players cannot have reached since they were last looked at ([design/natives.md](design/natives.md), "The placed objects that are far away"); it saves most where Tails is the player and in his races. `0` off. A replay runs in its recording's state (`fast: objfar on` or `off` in the recorded log; without the line: off), unless a config or run file names this key: then the key decides, and where it is not the recording's state the checkpoints compare main and sound RAM, not the CPU's hash. The log says `sys: objfar` and `fast: objfar on` or `off`; the `perf:` line has the places passed over in the second as `objfar` and those asked for in full as `objask` |
| `hidden_draw` | 1 | The game runs its objects twice for a picture that takes two fields and draws one of the steps; in the other the drawing work is left out, and in both an inverse that nobody reads ([design/natives.md](design/natives.md), "The work of the step that is not drawn"). `0` off; always off in a build without the table that `tools/make_set.sh` makes from the disc (the line `sys: hidden_draw` says so). A replay runs in its recording's state (`fast: hidden on` or `off` in the recorded log; without the line: off), unless a config or run file names this key: then the key decides, and where it is not the recording's state the checkpoints compare sound RAM alone. The log says `sys: hidden_draw` and `fast: hidden on` or `off`; the `perf:` line has the pieces of work left out in the second as `hid`, those that a check let run as `hidrun` and the inverses left out as `hidinv` |
| `tails_once` | 1 | While Tails is the player the game draws him three times in every picture, the second and third time see-through for the blur of his turning tails. What lies there already from the first time, with the same matrix and nothing to be seen through it, is not drawn again ([design/natives.md](design/natives.md), "Tails drawn once"); the tails still are wherever they moved. `0` off. Not in Casinopolis. A replay runs in its recording's state (`fast: tails once on` or `off` in the recorded log; without the line: off), unless a config or run file names this key: then the key decides, and where it is not the recording's state the checkpoints compare sound RAM alone. The log says `sys: tails_once` and `fast: tails once on` or `off`; the `perf:` line has the models left out in the second as `tails` |
| `water` | 31 | A level's sheet of water (the fourth Chaos) is one thing to the game's collision tests, a bit each: `1` a question of Tails' flight that the game is going to refuse is refused at once (in every stage), `2` the height over a model, `4` the sheet's triangles stay and get new heights, `8` the lists of near triangles, the six ways around a point and the heights in a list, from the same table (with `4`), `16` a triangle gets its new height only when it is asked about (with both) ([design/natives.md](design/natives.md), "The water as one thing"). `0` off, `on` all. A replay runs in its recording's state (`fast: water N` in the recorded log; without the line: 0), unless a config or run file names this key: then the key decides, and where it is not the recording's state the checkpoints compare sound RAM alone. The log says `sys: water` and `fast: water N`; the `perf:` line has the questions answered in the second as `wat`, the sheets given new heights as `watnew` and the questions left to the game as `watno` |
| `busword` | 1 | An entry of the controller bus's list that asks nothing is one word, as on the Dreamcast, so the controller answers while the game uses the memory card too ([design/saves-vmu.md](design/saves-vmu.md), "The controller during a save"). `0`: two words, as until 0.5.0. A replay runs in its recording's state (`maple: busword on` or `off` in the recorded log; without the line: off), unless a config or run file names this key: then the game gets other buttons while it saves, and the checkpoints from there on may differ. The log says `sys: busword` and `maple: busword on` or `off` |
| `njdraw` | 11 | The model draw natives' second pass, a bit per change: `1` strips written straight into a list in RAM, `2` runs of triangles in front of the near plane, `8` a mesh set's strips in one piece ([design/natives.md](design/natives.md)); `4` is built but off. `0` off |
| `njclip` | 7 | The triangles near the camera cut and walked with less work, a bit each: `1` those wholly in front of the near plane skipped in one loop, `2` the cutting as one routine, `4` whole strips at once ([design/natives.md](design/natives.md), "The near clip as plain code"). `0` off, `on` all. The log's `sys: njclip` line says what is on |
| `offscreen` | 7 | What lies outside the picture is not sent to the graphics chip, a bit each: `1` models in front of the camera with every point beyond one edge, `2` such models around the camera, `4` triangles near the camera that lie outside ([design/natives.md](design/natives.md), "What lies outside the picture"). The picture is the same. `0` off, `on` all. The log's `sys: offscreen` line says what is on, its `rjob: ... offscreen` lines what was left out |
| `unseen` | 1 | A model that lies wholly outside the picture is left as soon as its points are placed: no lighting, no mesh sets, no strips ([design/natives.md](design/natives.md), "A model nobody can see"). It needs `offscreen`'s bits `1` and `2`. The picture is the same. `0` off. A replay runs in its recording's state (`fast: unseen on` or `off` in the recorded log; without the line: off), unless a config or run file names this key: in the other state the checkpoints compare sound RAM alone. The log's `sys: unseen` line says what is on, its `rjob: ... offscreen` lines how many models were left |
| `leaves` | 511 | The game's small matrix routines in a leaner form ([design/natives.md](design/natives.md), "The matrix library's leaves"), a bit for each: `1` push, `2` pop, `4` point, `8` vector, `16` rotations, `32` normalise and length, `64` translate and scale, `128` copies; `256` five of them also for data that a boss's or a stage's own program names `0x0C......`. `0` off, `on` all of them |
| `whole` | 1 (hardware test 0) | `1`: some routines of the game run as one translated piece each instead of block by block ([design/whole-functions.md](design/whole-functions.md)); what that saved in a test: [PERFORMANCE.md](PERFORMANCE.md). `0`: all of them block by block. In a build whose generated code has none of them the key does nothing (the log's `sys: whole` line says how many there are) |
| `drawglue` | 1 | The draw natives call each other directly ([design/fast-apps.md](design/fast-apps.md)) |
| `proven_waits` | 1 | A wait in which the game only waits (for the memory card, say) lets the field pass at once instead of running out its budget ([design/fast-runtime.md](design/fast-runtime.md), "Waits the table does not list"). `0` off. A replay takes the recording's state, not this key. The log says `sys: proven waits` and `fast: proven waits on` or `off` |
| `calllink` | 1 | Call links of the fast generated set ([design/fast-generated-set.md](design/fast-generated-set.md)) |
| `retlink` | 1 | Return links of the fast generated set |
| `aica_bulk` | 1 | The DMA into sound RAM as one operation |
| `render_job` | 1 | Display. The render build runs on core 2, one frame behind |
| `ta_defer` | 1 | Display. With `render_job=1`, the render job decodes the display lists' vertices |
| `stripjob` | 0 | Display. Where the triangles of the strips that models are drawn with are made: `0` on core 0; `1`, with `render_job=1`, by the render job ([design/fast-apps.md](design/fast-apps.md)). Off because on a console it gained nothing: core 2's copying slows the memory both cores share, and core 0 lost in the next picture what it had saved in this one. The log says what is in force: `c3d: render job ... stripjob 0` |
| `stripidx` | 0 | Display, a test. `1`: with `render_job=1`, a picture's solid (opaque) triangles are not made at all: the graphics chip draws them from where the game's strips were written, by index numbers ([design/fast-apps.md](design/fast-apps.md)). Not in 3D and not in the game's menus. `2`: as `1`, but the chip is told of the corner points in the other possible way (padding first), for a console to compare. Off: in the one replay that a New 3DS XL has drawn with it, it saved about 0.5 ms a picture on the main core and 0.9 on the chip, but it takes up to 3.3 MB more memory, and up to 5 dots in a hundred came out different, nearly all by 1 or 2 of 255 steps. On another model a wrong layout could stop the graphics chip: [CONSOLE_TESTING.md](CONSOLE_TESTING.md), "The first pictures drawn by index". The log says what is in force: `c3d: render job ... stripidx 0` |
| `ta_pld` | 1 | Display. Prefetch while walking the display lists |
| `flush` | 1 | Display. `1` flushes the cache with the direct system call, `0` through the GSP |
| `movie_decode` | `ahead` | Movies: `ahead` native decoder on a worker, `sync` native on the emulation thread, `game` the game's own decoder |

`native3` and `lagstep` are keys of older builds. They do nothing; a non-zero value is logged.

## Game, disc and buttons

| Key | Default | Meaning |
|---|---|---|
| `buttons` | 1 | `1`: A and B jump, X and Y act (spin dash), B is back in menus. `0`: by name, the only way to press the Dreamcast's X and Y |
| `keep_speed` | app 1, test 0 | `1`: when the console falls behind, the game runs a third logic step in some pictures, as a lagging Dreamcast does in a late one: only as many as the clock asks for, so the game keeps its pace with a few pictures a second fewer ([design/lag-step.md](design/lag-step.md)). Only in play: not in cutscenes, the title's demonstrations, 50 Hz mode, Sky Chase, Twinkle Circuit, the Chao gardens and races. `0`: there the game slows down |
| `tails_follows` | app 0, test 1 | `0`: Tails doesn't follow Sonic in most stages, which makes busy stages faster. `1`: the game decides, as on the Dreamcast. Applies at the next stage start |
| `boss_rings` | 1 | App only (the hardware test and the benchmark build take 0; a replay follows its recording). `0`: you keep your rings when you go to a boss, as on the Dreamcast. `1`: in Adventure the eleven boss levels (Chaos 0 to E-101 mkII) start with 0 rings; Super Sonic still gets his 50 against Perfect Chaos. The rings you brought are gone then, also in the field after the boss. Nothing else is reset: not the bosses in Trial, not E-103, E-104 and E-105, which Gamma fights inside Windy Valley, Red Mountain and Hot Shelter, not the fields and not the fights between two characters there. Applies at the next boss |
| `home` | 1 | `0` blocks the HOME button |
| `gdi` | none | Which `.gdi` in the folder to open when there are several |
| `update_check` | 1 | App only. `1`: at each start the game asks GitHub for one small signed file that says whether a newer version is out, and tells you once per version (README, "Privacy"). `0`: the game never connects (no Update now, and Check now is greyed). Applies at the next start. When the network breaks off before GitHub has answered, the check asks once more two seconds later (not after more than 23 seconds); when it cannot run or finish, a short note on the bottom screen says why (never with `0`). The hardware test reads the key and does nothing with it: it has no network code |
| `update_late` | 1 | App only. The answer of that check often comes a moment after the start. `1`: the page "A new version is out" then still comes at this start, as long as nothing is being played: at the logo, at the title or in its menus (a movie or a title demo is not interrupted). `0`: only the line on the bottom screen, and the page at the next start |
| `update_wait` | 20 | App only. While a connection for that check or for Update now's download comes about, the game looks every so many milliseconds (5 to 1000) whether it stands. `0`: as in 0.5.0, where it could be noticed up to a second late. The check's second attempt always goes the earlier way, and so does the download after it |
| `disc_check` | 1 | `1` refuses a snapshot or disc that isn't the European release, and a copy of the disc that isn't complete. `2` also checks `1ST_READ.BIN`. `0` only logs, for a mod that changes IP.BIN ([MODS.md](MODS.md)). A modified disc cannot take the first start: start once with the unmodified disc, or copy the image to the card |

Skipping is always on; no key and no Menu row turns it off. START ends a story cutscene. After a warp, or with `card=0`:
almost every one. On your own save: at most the first scene of Sonic's, Tails', Knuckles', Amy's and Big's story, and
only when the saved story state matches a proven context (Sonic's and Tails' confirmed on a real save; the others proven
on a fresh card, Tails' also on one card early in Sonic's story); otherwise the scene plays, and START there shows a
note on the bottom screen ([design/scene-skip.md](design/scene-skip.md)). START or A ends a story movie. After a warp,
or with `card=0`: every one. On your own save: all but one (movie 7, on the Egg Carrier; checked on the PC, not yet seen
on a console). A warp as Knuckles into a story not yet started ends his opening movie by itself, without a press (seen
on the PC and in an emulator, not yet on a console). `skip_cutscenes` and `skip_movies` are keys of earlier versions:
they do nothing, `config.txt` lists them as unknown in the log, and `settings.txt` drops them at its next save.

## Test keys

For unattended runs, on a console or in the Azahar drivers (`tools/azahar/`). They are read from `config.txt`,
`test_config.txt` and the run files, never from `settings.txt`.

| Key | Default | Meaning |
|---|---|---|
| `card` | 1 | `0` runs without a memory card: `vmu_a1.bin` is neither read nor written, and the bottom screen shows `NO SAVE` |
| `keep_speed_rule` | `clock` | How `keep_speed=1` decides: `clock`, picture by picture, as many as the clock asks for; `behind`, the rule until 0.5.1: every picture for at least 5 seconds, 20 a second; `selective`; or `always` (test and benchmark build only) |
| `tails_follows` | test 1 | `0` in the test sends Tails home at every level start of the replay. Its checkpoints then mismatch by design |
| `replay_any` | 0 | `1` replays a recording of another version without the version check. It won't match |
| `draw_skip` | 0 | Test only, a measuring key. Leaves out part of the model drawing (`1` lighting, `2` strips, `3` both) to time it. The picture is wrong; use it only in a yardstick replay. See [CONSOLE_TESTING.md](CONSOLE_TESTING.md), "The measuring key draw_skip" |
| `keymix` | 0 | Test only, a measuring key. `1` turns every switch of its table on or off anew for each picture, so that one yardstick replay says what each of them saves; the game stays the same. `2` gives the second core some useless work beside most pictures, to measure what work there costs the main core; `3` does both. See [CONSOLE_TESTING.md](CONSOLE_TESTING.md), "The measuring key keymix" |
| `earlydepth` | 0 | Test only. `1`: when the run is over, the hardware test draws the pictures of `earlydepth_pics.bin` with the graphics chip's early depth test off and on, compares every dot and logs what the test saves (`early:` lines). `2` does so also after a start that did not come to the probe's end; `3` is a drill of that end: one of its lists counts as stuck; with `4` the graphics chip also counts as stopped for good, and the bottom screen says to hold POWER. See [CONSOLE_TESTING.md](CONSOLE_TESTING.md), "The early depth probe" |
| `earlydepth_grab` | none | Test only. Up to 16 rising field numbers with commas between them: the picture drawn at or after each of them is written to `earlydepth_pics.bin`, for the probe above. The file is made from the game: keep it to yourself |
| `movie_lose` | none | Test only. `PICTURE,KICKS`: from that film picture on (counted from 0 since the start) so many of the film worker's wake-ups are lost on purpose, as the console's system might lose one. The film must go on, with a log line `movie: picture N was not begun, decoded on the main thread`. `15,3` does it in the opening film |
| `update_test_version` | none | App only. `X.Y.Z`: the update check compares the answer with this version instead of the app's own, and neither uses nor changes its own lines in `update.txt` (any value does that; a value that is not a version is named in the log and the app's own version is used). With `0.1.0` and the published file naming a later version, the page "A new version is out" shows at every start whose answer is there in time for it (the start does not wait; a later answer gives the note instead); for testing the page. In the release CIA installed as a title it also keeps Update now on offer for that answer's version, so the maintainer can try the whole second step (download, check, install) with the published file the manifest names. As the kept answer is not used, an older signed answer is not refused either: with this key Update now can offer and install an older signed release |
| `update_install_overwrite` | 0 | App only. The plain call, `AM_StartCiaInstall`, installs over the running game (tried on a New 3DS XL): leave this at 0. `1`: Update now installs through `AM_StartCiaInstallOverwrite` instead, and the log's `sys: update check` line ends with `install overwrite`. What that call leaves after a cancel or a failure has not been seen on a console (the worst case is installing the CIA again by hand; the save and settings in `sdmc:/3ds/sarecomp/` are not touched by the installer) |
| `update_rcvbuf` | 0 | App only, for tests of Update now's download. `0`: its connections are as the system gives them (a receive buffer of 8 KB on a New 3DS XL), and there is one try. If no connection comes about within 15 seconds, or less than 1 KB a second comes for 30, the page "Update stopped" says that the download stopped; what came so far stays on the SD card, and a later Update now goes on from there. 1024 to 1048576: the receive buffer, in bytes, asked for each connection of a first try, which waits 8 seconds for a connection (any other value is named in the log and the default stays). When the network ends that try, a second one follows at once, as with `0`; only when no address is found for the first host (`github.com`), before any connection, does none follow. From then on the game asks for no buffer until it is started again. `32768` has not been tried on a console yet. `65536` is what a test version asked for whose downloads got no answer on a New 3DS XL: with it a console shows whether the second try comes through. The log's `sys: update check` line names the value, and each request's line the buffer it got (`plain socket`: none was asked for) |

## 3D

The 3D slider alone turns 3D on and sets how deep the picture looks ([design/stereo-3d.md](design/stereo-3d.md)). Just
above its bottom each eye's picture shifts 6.3 pixels at infinity, at its top 21, in a straight line between; at the
bottom, and in Sky Chase always, the picture is flat. Of the game's menus only the character select has depth. The look is
always "by scene", and nothing comes out of the screen. The game makes nothing of 3D, and the slider does nothing, when at the
start any of these holds: the console is a 2DS, its model cannot be read (it may be a 2DS; the log says `c3d: stereo not
armed: model not read`), `stereo=0`, `ssaa3d=0` with Supersampling on, or the guard below has stopped 3D. The flat
picture stays at 800 dots then (`top800` above). On a 2DS, on a console whose model was not read, and after a start
whose 3D could not be made (for example out of video memory; the log says `c3d: stereo not armed:`) no text mentions 3D
or the slider; in the other cases the Supersampling row's help says what the slider does. At 800 dots, and with
Supersampling on (`ssaa=1`, or `auto` on a New 3DS) and `ssaa3d=1`, a picture built while the slider is up is drawn on
two plain 240x400 eyes (two larger ones do not fit in video memory, and each eye has 400 dots), every other picture on
the flat target as without 3D; the log's `c3d: stereo armed` line names the plain eye and the video memory left. At 800
dots 3D comes back half a second after it last went at the earliest, so that a finger resting at the slider's bottom end
changes the screen at most four times a second. The project has not tried any of this on a 2DS.

All these keys are test keys, read from `config.txt`, `test_config.txt` or a run file; a value out of range keeps the
default. The keys of earlier versions `stereo_depth`, `stereo_pop`, `stereo_look`, `stereo_window`, `stereo_flat`,
`stereo_e_*`, `stereo_strong` (0.5.1's switch for what is now the slider's own line) and `stereo_strong_px` are ignored
(named in the log as unknown keys); a `stereo` or `stereo_strong` line in `settings.txt` is ignored and dropped at its
next save, as are the other old rows' lines.

| Key | Default | Meaning |
|---|---|---|
| `stereo` | 1 | `0`: the top screen is always flat (nothing of 3D is made) |
| `ssaa3d` | 1 | `0`: with Supersampling on nothing of 3D is made and the slider does nothing (as in 0.2.0-3d); `1`: 3D beside Supersampling, as above |
| `stereo_force` | 0 | Hardware test and benchmark build only: this strength in pixels (0 to 24) whatever the slider says (on a console while the slider is above 0.1), but never more than the slider's top, 21 |
| `top_switch` | 0 | Hardware test and benchmark build only: a number of renders (2 to 3600) after which the picture changes between flat and 3D at full strength (or `stereo_force`'s), over and over, whatever the slider says |
| `stereo_zc` | 50 | The screen's distance in cutscenes and the scenes the table below does not set (5 to 200) |
| `stereo_k_<kind>` | see below | The screen's distance per kind of scene: `stage` 30, `field` 30, `boss` 20, `garden` 20, `subgame` 45, `sandhill` 30, `pause` 20, `results` 20, `menus` 40, `cutscene` and `other` 0 (= `stereo_zc`) |
| `stereo_split` | 1 | `0` turns off the cut of world triangles at the screen plane's limit |
| `stereo_split_eps` | 12 | The error the cut leaves, in hundredths of a pixel per eye (0 to 800) |
| `stereo_focus` | 0 | `1`: in cutscenes, results and menus the screen moves in to the nearest large thing. It measures some of the picture's triangles, so the depth can differ with `tails_once` or `unseen` on or off, which send fewer |
| `stereo_glow` | 1 | `1`: glows and the lens flare's rings at infinity; `2`: only the sun's own light at infinity, where it lies over the sky; `0`: all on the screen plane |
| `stereo_cursor` | 1 | `0`: the Sky Chase cursor may jump to the screen plane when it rests. Without use now: Sky Chase is always shown flat |
| `stereo_edge` | 0 | Black bars of this many pixels on both sides of both eyes (0 to 16) |
| `stereo_cullpad` | 1 | `0`: the draw order's off-screen cull of translucent triangles is not widened in 3D pictures |
| `stereo_list` | 1 | How the right eye's commands are made: `1` a copy of the left eye's, `0` its own loop, `2` its own loop compared with the copy (a check) |
| `stereo_redraw` | 1 | A 3D picture taken back while nothing new is drawn (the slider pulled down with the Menu open) is drawn again flat, at 800 dots where `top800` is in use and Supersampling is off, else at 400. `0`: it keeps the left eye's picture, at 400 |
| `stereo_drill` | 0 | Hardware test only: acts out a freeze for the guard (below); 3D is off at the next start |
| `stereo_retry` | 0 | Hardware test only: deletes the guard's file at the start |

**The guard.** Before the first 3D picture of a build (and again when a key that changes the GPU's commands changes:
`stereo_glow`, the bars, `stereo_list`, `stereo_split`, and Supersampling or `top800` on or off, which put the left
eye on a target of its own or not) the apps write `sdmc:/3ds/sarecomp/3d_check.txt` with `state=trying`, and
`state=ok` after four 3D pictures finished. A start that finds `trying` (the console froze or lost power in between),
or a 3D picture that stays on the GPU for 2 seconds of the app's own time (Luma's menu does not count), turns 3D off
and says so: the play app shows a page once, and
from then on the slider does nothing until a different build (a newer version, for example) tries again, or the file
is deleted. The play app and the hardware test share the file. A file left by the separate 3D game of 0.2.0-3d is read
by the same rule: its build is another, so an `ok` or a stopped state is tried again; a `trying` (that game froze on
its last 3D picture), or a stop it had not yet shown, turns 3D off for one start with the page, and the start after it
tries again.

## The Menu's Settings

In the app, hold SELECT or press ZL+ZR to open the Menu. It has the rows Warp and Settings, and "Update to X" above
them while a newer version can be installed. Settings has five groups and a reset row. A value you change shows in gold
until you leave Settings; one that applies at the next start says so and stays gold until then.

| Group | Row | Key | Applies |
|---|---|---|---|
| Picture | Shape | `aspect` | next start |
| | Supersampling | `ssaa` | next start |
| | Smooth text | `text_filter` | at once |
| | Distant textures | `mips` | next start |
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
| | Reset rings at bosses | `boss_rings` | next boss |
| | Video mode | `video` | next start |
| | Check for updates | `update_check` | next start |
| | Check now | (none: an action) | at once: it checks on request, while Check for updates is On |
| Log | Session log | `log` | next start |
| | Bug-report recording | `record=1` with `audio_clock=emulated` | next start |

Up and Down pick a row, A or Left and Right change it, B goes back. The last row, "Reset to config.txt" (or "Reset to
defaults" without a `config.txt`), puts every row except the Session log back (and leaves `sound_output`, which is no
row: the game's own Options have it). There is no row for skipping: START skipping is always on ("Game, disc and
buttons" above).

The choices are saved to `settings.txt` when you leave Settings, if anything changed. The file holds only these keys
(one for each row but the Bug-report recording, which writes `record` and `audio_clock`), and `sound_output`, 24 in
all, in the same words `config.txt` uses; it wins over `config.txt` for them. A line of another key (such as the
separate 3D game's `stereo`) is ignored and dropped at the next save. It must end with a `# end` line; a file without
it is not used, and the app keeps it as `settings.old` when it next saves. To start over, use the reset row or delete
`settings.txt`.

### Log and record

The app asks once, at the first start, whether to keep a session log ("No, thanks" is preselected). The answer is
saved as `log=0` or `log=1` in `settings.txt` and applies from the next start. After that, the Settings row, that line,
or deleting the file decides; a `log=` line in `config.txt` counts only while `settings.txt` has none. With no `log=`
line anywhere, `record=1` turns the log on. Without a log nothing is recorded.

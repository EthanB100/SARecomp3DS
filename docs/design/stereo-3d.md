# The top screen in 3D

The 3D game ("Sonic Adventure 3D", `dist/sarecomp3ds-3d.cia`) and its hardware test ("SA 3DS hardware test (3D)",
`dist/sarecomp3ds-3d-hwtest.cia`) are the same program as the normal apps with one compile-time switch more,
`SA_3D`. `./build.sh --3d` and `./build.sh --3d --hwtest` set it; `tools/packaging/build_cia.sh --3d [--hwtest]`
packages them. They have their own title IDs (`000400000FF35D00`, `000400000FF36000`) and install beside the normal
apps; they use the same SD folder, save card and `settings.txt`.

Every 3D line in a file the normal apps also compile sits under `#ifdef SA_3D`, and the 3D-only files
(`source/platform/3ds/s3d_guard.c`, `pvr_gpu3d.v.pica`) are left out of the normal apps by the Makefile, so the
normal apps' program does not contain the 3D code. The headers `source/core/video/pvr_s3d*.h` are shared by the 3D
apps, the PC model (`source/platform/host/stereo_soft.c`) and the tests.

It is display only: nothing here writes the game's memory. With 3D off, the slider down, Supersampling on or on a 2DS
the 3D game draws one eye with the normal apps' draw calls.

## Two eyes from one frame

The captured PowerVR2 frame is drawn twice in one GPU frame, into a left and a right 240x400 target. A second vertex
program (`pvr_gpu3d.v.pica`: `pvr_gpu.v.pica` plus the shift) moves each vertex sideways by S t, where S is the
strength (the slider times the Depth step: 3, 6, 9 or 12 pixels at infinity) and t comes from the TA's own 1/w:

- far points move apart (behind the screen), points at the screen distance Zc stay, nearer points cross over (in
  front), down to the pop-out limit P (Pop-out Off 0, Low 25, High 50 percent of S, never more than 6 pixels);
- the eye is a uniform, so the right eye's command words are a copy of the left eye's (`stereo_list=1`);
- a frame with nothing that moves, and every frame that is not a pair, is drawn by the normal program and code.

The formula, its constants and the strength filter (a dead band, so a resting slider does not flicker) are in
`pvr_s3d.h`.

## Flat layers

Each polygon gets a class from its first triangle and one game fact (the game is in its menus):

- *screen*: no shift (menu pictures and text, movies, frame-wide fades and bands);
- *world*: the depth shift;
- *front*: the front plane of the clamped world (the HUD, subtitles, names);
- *far*: at infinity: additive near layers (the sun, its glow, the lens flare's rings, light glare) with
  `stereo_glow=1`, the default. `stereo_glow=2` sends only the sun's own light to infinity, in Emerald Coast, Windy
  Valley and Sky Chase act 1 outside events; `0` leaves them all on the screen plane.

The Sky Chase lock-on cursor stays at its own depth; the Game Instruction pages count as menus.

## Where the screen sits (`pvr_s3d_look.h`)

The Settings row Screen picks Zc for each picture from what the game shows:

- **By scene** (default): stages, fields and Sand Hill 30; bosses, Chao gardens, pause and results 20; sub-games 45;
  the menus 40; cutscenes and the rest 50.
- **Fixed**: always 50 (`stereo_zc`).
- **Character**: 0.70 of the player's distance from the camera (read from RAM: the camera's position and direction,
  the player's position), held to 10..100 and filtered (time constant 0.5 s; a change of scene, level or camera
  jumps). In play it uses its own pop-out, 0.25 (`stereo_e_pop`); in cutscenes and menus it uses Fixed's Zc and the
  Pop-out row. The Pop-out row then says "not in play".

The class rule keeps the configured Zc and P, so no polygon changes class when the screen moves.

## Cutting triangles at the pop-out limit (`pvr_s3d_cut.h`)

The GPU draws a moved triangle with straight edges, but the shift bends at the pop-out limit z = (1 + P) / Zc. A
large floor that crosses it would make the character float above it. Because 1/w is linear on the screen, the bend is
a straight line across a triangle, and cutting the triangle along it gives pieces the GPU draws exactly.

- A triangle is cut when it is near the screen and one of its edges crosses the bend with an error above the
  picture's threshold. One threshold per picture: a counting pass finds the smallest of 0.12, 0.25, 0.5, 1, 2, 4 and
  8 px whose cuts fit the budget (384 triangles, 2,048 vertices, 192 extra batches); if none fits, nothing is cut. An
  edge's decision and cut point depend on its two ends alone, so a shared edge is cut the same way from both sides:
  no cracks.
- The new vertex lies on the edge at the bend's 1/w, with u, v and colours mixed perspective-correctly.
- The pieces are drawn only in a pair; the same triangles whole are kept for a pair shown flat.
- The cut's working memory (about 64 KB) is static, never on the render job's stack.

`tests/s3d_brute.h` checks the cutter against an independent double-precision computation (`tests/run.sh s3d_cut
s3d_cutloop`).

## Edges

With Pop-out Off the eyes show the full picture. With Pop-out on (or Screen on Character) each eye loses 2 P S
pixels on its own side, a frame in front (`stereo_window`). In pair frames the draw order's off-screen cull of
translucent triangles is widened by the largest shift (`core/video/ta_cull.h`, asked at STARTRENDER through
`g_ta_cull_xpad`), so a triangle just beyond a side edge is not lost.

## The guard

A GPU that never finishes a 3D picture would hang the console. Before the first 3D picture of a build (and when a key
that changes the GPU's commands changes) the 3D apps write `sdmc:/3ds/sarecomp/3d_check.txt` with `state=trying`, and
`state=ok` after four 3D pictures finished. A start that finds `trying`, or a 3D picture that stays on the GPU for 2
seconds, turns 3D off; the game says so once, and the Settings row 3D reads "Stopped" (A tries again).

## Settings

The Menu's Settings group **3D** (3D game only) has four rows: 3D (`stereo`), Depth (`stereo_depth`), Pop-out
(`stereo_pop`) and Screen (`stereo_look`). A row that has no effect now is greyed, with the reason in its help line:
all four when 3D cannot be shown, the other three while 3D is Off. Under Screen = Character, Pop-out acts only in
cutscenes and menus: the row is marked "not in play" and its help says why. The other keys are
`config.txt` keys ([CONFIG.md](../CONFIG.md), "3D").

`settings.txt` is shared: the 3D game writes the normal app's 22 keys and its four 3D keys after them. The normal app
ignores the four and drops them at its next save, so the 3D game then starts with its 3D defaults. When the normal
app gains a key, the 3D table gains it too (the 3D keys stay last).

## Cost

On a New 3DS, with 3D off or the slider down the 3D game costs nothing measurable. With 3D on, the main thread needs
about 2.4 ms more a picture and the GPU's time roughly doubles (about 21 ms a picture, 30 ms in Final Egg, the
dearest); the title screen's backdrop uses the most batches (190 of 192). The `gpu3d:` and `s3d2:` log lines of the
hardware test give the numbers;
`over`, `drop` and `mis` must stay 0.

## Known limits

- Near models and cutscene close-ups sit flat on the front plane when the pop-out is on.
- A layer may be misclassified in scenes not yet looked at in 3D.
- With `stereo_glow=1` (the default) every additive near layer goes to infinity, so: in the Chaos 0 and Chaos 2
  arenas the lamp and searchlight flares sit behind the walls they light; the sun's frame-wide glow stays on the
  glass while its disc goes far; one flare piece can jump in depth for a single picture. `stereo_glow=2` limits
  this to the sun's own light.
- On the 3DS fog is computed per vertex, so a cut vertex takes the fog of the bend's depth (at most a few steps of
  255, mostly in Emerald Coast, Mystic Ruins and Final Egg).

# The top screen in 3D

Both apps, the game and the hardware test, carry the 3D code; there is no separate 3D build. (Up to 0.2.0-3d the 3D
game was a separate release, "Sonic Adventure 3D", under its own title IDs `000400000FF35D00` and `000400000FF36000`,
which are now retired.) The headers `source/core/video/pvr_s3d*.h` are shared by the 3DS code, the PC model
(`source/platform/host/stereo_soft.c`) and the tests.

**The start's decision** (`source/platform/3ds/s3d_plan.h`, host test `s3d_plan`): 3D is armed at the start only when
the console can show it, and the slider is then the only switch between flat and 3D. It is not armed on a 2DS (the
model read as the original 2DS or the New 2DS XL), when the model cannot be read (it may be a 2DS, and what the slider
reads there is measured by nobody), with the test key `stereo=0`, with the test key `ssaa3d=0` and Supersampling on,
or when the guard (below) has stopped it. The guard's file is read, and written, only after everything arming needs
has been made (`s3d_make`: the class buffer, the eye targets, the 3D program); on any no, everything made is taken
back (`s3d_unmake`). When 3D is not armed, nothing of 3D is made and every frame is drawn by the normal program and
code, at 800 dots where `top800` is in use. On a 2DS, or with the model unread, no text mentions 3D or the slider
(`s3d_model_3d`, `s3d_can3d`, shared by the decision and the texts); nor after a start whose `s3d_make` failed
(`g_s3d_make_failed`, `pvr_c3d_console_3d`), so no help sentence speaks of a slider this start could not serve. The
project has not tried any of this on a 2DS.

It is display only: nothing here writes the game's memory. With the slider down a frame is drawn by the normal
program and code; the hardware test's per-field hash of the top screen's command words (`topcmd`) and its `s3d:
entries` counts check it.

## Each picture on the target of its kind

One start shows flat pictures at 800 dots (the game's default on a console; [rendering.md](rendering.md), "Capture", has
the rule) and 3D in two eyes of 400. Every target is made at the start and none while the game runs: the flat one
(240x800; 480x800 with Supersampling; 240x400 with `top800=0`), and, armed, two plain 240x400 eyes (`g_target_r`,
`g_target_eye`; with a plain flat target that one is the left eye). The worst case, 800 dots with Supersampling:
3,072,000 bytes (480x800, colour and depth) + 2 x 768,000 (the eyes) + 460,800 (the bottom target with Froggy) + 128
(the GPU's kick buffer) = 5,068,928 of 6,291,456 bytes, 1194K left; without Supersampling 3,532,928. If the eyes cannot
be made, the flat picture stays and 3D is off for the start. The hardware test's `gpu_ab` knob `ssaa_off` needs a flat
target without Supersampling: the plain eye at 400 dots, a 240x800 one of its own at 800, which fits only without the
eyes (`stereo=0`).

A render's kind is fixed at its STARTRENDER: classified for 3D (the slider up) or flat. `s3d_plan.h` answers for each
picture (`s3d_show`, asked once, at its present): which target, how many pixels a dot has on it (`s3d_scale`: the
scissor, the flat pictures' level bias, which the build takes at the post, and the screenshots) and which mode of the
screen. In a start at 400 dots (`top800=0`, an emulator) read 2D, 400 dots, for 800 dots:

| Picture | Target | The screen |
|---|---|---|
| rendered with the slider down; the framebuffer view | flat | 800 dots |
| rendered with the slider up, shown with it up | the eyes | 3D; a picture in which nothing moves (a fade, GAME OVER) is drawn once for both eyes, and the screen stays in 3D |
| rendered with the slider up, shown after it went down | flat; with Supersampling the plain eye | 800 dots at once; with Supersampling 2D at 400 until the next render, because its level bias is the plain eye's |

So a pair sends the commands of a start with a plain flat target, and a flat picture those of a start without 3D. One
thing is added: the first flat picture after a pair uploads the 2D vertex program again when no bottom pass did it in
the pair's own frame.

**The screen's mode goes with each picture.** libctru holds one byte for 2D, 3D or 800 dots and reads it when it
presents a buffer: address and mode leave as one entry, which the screen takes whole at its next vertical blank.
citro3d presents the top buffer when a frame's work is done. So the byte is set between the `C3D_FrameBegin` and the
`C3D_FrameEnd` of the frame that draws the picture (`top_pic_mode`), beside the link of the left output
(`top_left_link`), and nowhere else while the game runs: an 800-dot buffer is never shown in 3D mode, nor a pair at
800 dots, and a frame that redraws only the bottom screen changes neither. Each of the two buffers remembers its
picture's mode; when the next picture has another width and the screen still reads the buffer it goes into (two
pictures finished within one vertical blank), the frame waits for the blank first (`lcdwait`). After the GPU wait's
recovery the given-up frame's buffer goes black, since nobody knows which picture is in it. The text console at the
end of a hardware test presents the back buffer once, so the mode is set to that buffer's own; at the exit the mode
goes back to 2D after the last picture was presented.

**At the slider's bottom end** the slider's own hysteresis stays, and at 800 dots the strength comes back half a second
after it last went at the earliest (`s3d_dwell`), so a finger resting there changes the mode at most four times a
second. How far the slider is up never changes it.

**Sky Chase is never in 3D** (`pvr_s3d.h` `pvr_s3d_flat_place`: levels 36 and 37 while the game is in a level). The game
draws the target cross over the ships at one invented depth, so in 3D it hung before or behind what it marks. The
strength is 0 there (`s3d_sample`, before the test keys), so each picture is the flat one, as with the slider down, from
the load of the level to the load of the next place. The level's number changes while the picture is black (seen on the
PC: into act 1 from Tails' runway, out of it to Station Square). The log's line then says `a level without 3D`.

**While the game stands still** (the Menu open): the slider pulled down draws the picture again at 800 dots at once; with
Supersampling, or with `stereo_redraw=0`, it is shown at 400 dots until the game goes on. The slider pushed up changes
nothing until the game renders again: a flat picture has no depth to show.

The log has a line for each change (`s3d: frame N screen 3D to 800 dots: why`, at most 400 a run), and the `s3d:
entries` line counts them (`mode`, `to2d`, `to3d`, `to800`) with the waits and the samples held. `top_switch=N` (test
builds) changes the kind every N renders without a hand on the slider. The rule is checked by the host test `s3d_plan`,
which plays slider sequences on a model of the two buffers. In Azahar it ran with `top800=1`: about 1,800 changes, in
play, in a pause, with the Menu open and over two recordings, with every picture around eight of them compared pixel by
pixel with a flat and a 3D run. On a New 3DS XL the change was seen in play, without a flicker. No console has shown the
800 dots with Supersampling yet.

## Two eyes from one frame

The captured PowerVR2 frame is drawn twice in one GPU frame, into a left and a right 240x400 target. A second vertex
program (`pvr_gpu3d.v.pica`: `pvr_gpu.v.pica` plus the shift) moves each vertex sideways by S t, where S is the
strength in pixels at infinity and t comes from the TA's own 1/w. The 3D slider sets S: 6.3 pixels just above its
bottom, 21 at its top, in a straight line between (`pvr_s3d_slider_px`; at the bottom the picture is flat, and a small hysteresis keeps a slider resting near the bottom from switching). With
`colofs=1` the program is `pvr_gpu3d_rgb.v.pica`, the same with the offset colour in its own red, green and blue
([rendering.md](rendering.md), "The offset colour"):

- far points move apart (behind the screen), points at the screen distance Zc stay, and nearer points stay on the
  screen plane: the game has no pop-out (P = 0). The shader and the cut still take P (`pvr_s3d_pop_eff`, never more
  than 6 pixels) for the PC tools and the tests, which compare pictures with a pop-out;
- every picture is classed and cut for a full strength (below), 15 pixels or the slider's top, 21, and is never shown
  above the strength it was cut for (`pvr_s3d_present_px`);
- the eye is a uniform, so the right eye's command words are a copy of the left eye's (`stereo_list=1`);
- a frame with nothing that moves, and every frame that is not a pair, is drawn by the normal program and code.

The formula, its constants and the strength filter (a dead band, so a resting slider does not flicker) are in
`pvr_s3d.h`.

### The full strength

A picture is made before it is known how deep it will be shown, as the slider can move in between. So one value, the
full strength in force (`s3d_plan.h` `s3d_full_step`), takes one step at every STARTRENDER, before anything but the
slider's sample reads it, and everything follows it: the class pass and the cut, the filter, the draw order's margin, the
limit of `stereo_force`. It is 15 pixels (`PVR_S3D_S_NARROW`) while the slider asks for no more than that, which is up to
about three fifths of its way, and 21 (`PVR_S3D_S_MAX`) above; it goes back when the slider asks for less than 14.5
(`pvr_s3d_full`). The render job keeps the value its picture was cut for, and no picture is shown above that. A lower
strength counts at once. A higher one counts from the third STARTRENDER on, because the game leaves out what lies beside
the picture while it draws ([natives.md](natives.md), "What lies outside the picture"): at up to 15 pixels the 32 dots
beyond a side are enough, for more the sides are moved to 50 dots (`g_off_wide`), and the pictures before the third may
have been sent with the narrow ones. So a slider pushed up quickly stands at 15 pixels for two pictures.

The two steps are there for the flat picture: with the slider down the full strength is 15 pixels and the sides are the
narrow ones, so the game sends for it exactly what it sent before 21 pixels existed, and nobody pays for a depth that is
not shown. Up to 0.5.1 the slider's top was 15 pixels (just above the bottom 4.5); 0.5.1 had this line as a setting,
Stronger 3D.

## Flat layers

Each polygon gets a class from its first triangle and one game fact (the game is in its menus):

- *screen*: no shift (menu pictures and text, movies, frame-wide fades and bands);
- *world*: the depth shift;
- *front*: the front plane of the clamped world (the HUD, subtitles, names);
- *far*: at infinity: additive near layers (the sun, its glow, the lens flare's rings, light glare) with
  `stereo_glow=1`, the default. `stereo_glow=2` sends only the sun's own light to infinity, in Emerald Coast, Windy
  Valley and Sky Chase act 1 outside events; `0` leaves them all on the screen plane.

The Sky Chase lock-on cursor stays at its own depth (a rule without use while Sky Chase is shown flat, above); the Game
Instruction pages count as menus. In the menus a second pass follows:

## The menus (`pvr_s3d_menu.h`)

**Only the character select has depth**, in the story and in Trial. The title, every other page behind it and the Game
Instruction pages lie on the screen: such a picture is one flat layer, drawn once for both eyes. 0.5.1 gave every page
depth, and a first version of 0.5.2 let the title's logo and two pages come nearer; on a New 3DS XL the title strained
the eyes quickly (2026-12-28), while the character select was found good and stays exactly as it was in that version.

- **The page is known by the game's own state**, not by what is drawn. When a picture is posted, `pvr_s3d_sel_read`
  (`pvr_s3d_post.h`) reads the data of the task that runs the menus: the page that is open, the one that fades out, the last
  one that has faded in; and from the character select's own task the view distance it draws its page from (60,000). No
  task, another page, or the menus not loaded: no page with depth.
- **Which polygon is the character select's** is told by that distance: every other page is drawn from at least 1,000 nearer,
  and a page's pieces lie within 14 of its distance. A model is the character: no page that fades into this one or out of it
  has any. A pop-up window belongs to the character select only while that is the open page and has faded in; before and
  after, it is another page's.
- **While one page fades into another**, a sixth of a second at most in which both are drawn, the depth goes with the page:
  the character select has its full depth from its first, still transparent picture to its last one, and the other page lies
  on the screen all the time. Nothing changes its place, so nothing jumps.
- With the slider up the flat pages stay at 400 dots across like everything in 3D: the screen would have to change its mode
  in the middle of a fade.
- Counted on 93 recorded walks through the menus, 260,900 pictures: in the 51,022 with the character select every layer of
  it is the one of the version that was found good, and in no picture anything else has depth.

### The layers of the character select

A menu page is a pile of flat pictures. The game gives each its own 1/w only to sort them: all pages lie at view distances
of 50,000 to 60,000, their pieces two apart, so the depth shift would send all of them to infinity together, and the basic
rule keeps them on the screen. When the character select is in the picture, `pvr_s3d_menu_classes` runs after the basic rule
and sorts the polygons into layers by what they are and how they lie among the others. It names no page and no picture, and
it still knows the layers of every page, as it did when all had depth; `pvr_s3d_menu_only` then puts everything that is not
the character select's back on the screen, so of the table only backdrop, page, model, window and what lies on a window are
seen:

| Layer | What it is | t | Pixels an eye at the slider's top |
|---|---|---|---|
| backdrop | flat pieces of one 1/w that together cover the whole picture: the sky, the logo picture | 0.96 | 20.2 |
| mesh | a model that reaches all four sides of the picture: the title's water | 1.20 (1 - 13/w), 0.85 to 0.77 | 17.8 to 16.2 |
| far picture | flat layers behind the panels; without a panel or a backdrop, those with less than 2/3 of another one's 1/w: the pictures of the instruction pages | 0.67 | 14.1 |
| panel | a box with round corners. The game draws each one alike: 7 pieces of one 1/w, the corners first. A box that lies in another one's place, in front of it, or that touches a side of the picture belongs to the page | 0.45 | 9.5 |
| page | everything else on the page: texts, buttons, icons, bands | 0.29 | 6.1 |
| model | the character: 0.67 (1 - 15/w); a large one, which the game shows from twice as far, 0.67 (1 - 30/w) | 0.29 to 0 | 6.1 to 0 |
| window | the panel of a pop-up window (a box with 1/w over 0.001) and its shadow | 0.08 | 1.7 |
| screen | what lies on a window; everything with 1/w 0.3 and more | 0 | 0 |

- **The page lies a little behind the screen**, not on it: the character may not come out of the screen, so he can stand
  in front of his ring only if the ring moves back. The page keeps its depth while it fades, a window opens or the character
  is still being loaded.
- **What lies on a window** is found in two ways, because the game puts its windows at two distances. Most stand 20 units
  away: nothing else flat has a 1/w from 0.055 to 0.3, so all of that lies on them. "Game / Cancel" at the end of the
  instruction pages stands 100 units away, farther than the title of its page: there a piece lies on the window when it is
  nearer than the panel and has its middle inside the panel's box (its middle, as a highlight or a text can be wider).
- **A character is large when at least half of its corners are farther away than 1/w 0.036.** Measured on recordings of
  all of them, waiting and after they are chosen: of Big and E-102 at most 12% of the corners are nearer, of the small
  ones all. The nearest corner does not tell them apart: once chosen, Big's rod and E-102's arm come as near as Sonic
  stands, and a figure that changed its kind would jump from in front of its ring to behind it.
- **No layer opens at a side.** A layer that can reach a side of the picture is drawn wider about the picture's middle by
  the most that it moves (10.1% for the backdrop at the slider's top). The shader has no number for that: the renderer
  sends the picture's placement again (`xform`, `kpos`) where a layer is as wide as another number than the last one, and
  puts it back at the end (`cmd_place_wide`). Pictures that are not of the menus send none of it.
- The pieces of one layer move and grow as one, so they do not open at their seams, and a text is never moved apart from
  its button. A page of which nothing is recognised is one layer.
- The menus' polygons are not cut (below). Some triangles of E-102 and Big cross the bend
  where their depth reaches the screen; what lies inside one of them is at most 0.5 pixels off.
- The pause box over a stage, the results, GAME OVER and the Chao Garden's pages are not pictures of the menus. Their
  boxes and texts stay on the screen, and the stage behind them has its own depth.
- The layers go by the strength in force, as everything in 3D does; the checks hold them up to 24 pixels.
- `SA_S3D_EX=1` gives the PC's two-eye pictures the same rule.
- Host test `s3d_menu`.

## Where the screen sits (`pvr_s3d_look.h`)

The game picks Zc for each picture by the kind of scene the game shows (the look K, "by scene"): stages, fields
and Sand Hill 30; bosses, Chao gardens, pause and results 20; sub-games 45; the menus 40; cutscenes and the rest 50
(`stereo_zc`). The test keys `stereo_k_<kind>` change the table.

The header also has a fixed look (A) and one that follows the character (E, 0.70 of the player's distance from the
camera, read from RAM, with its own pop-out). Earlier versions offered them as the Settings row Screen; the game no
longer uses them, and they stay for the PC model (`SA_S3D_LOOK`) and the tests.

The class rule keeps the configured Zc and P, so no polygon changes class when the screen moves.

## Cutting triangles at the screen plane (`pvr_s3d_cut.h`)

The GPU draws a moved triangle with straight edges, but the shift bends at the limit z = (1 + P) / Zc: with no pop-out
(the game's) at the screen plane itself. A large floor that crosses it would make the character float above it.
Because 1/w is linear on the screen, the bend is a straight line across a triangle, and cutting the triangle along it
gives pieces the GPU draws exactly.

- A triangle is cut when it is near the screen and one of its edges crosses the bend with an error above the
  picture's threshold. One threshold per picture: a counting pass finds the smallest of 0.12, 0.25, 0.5, 1, 2, 4 and
  8 px whose cuts fit the budget (384 triangles, 2,048 vertices, 192 extra batches); if none fits, nothing is cut. An
  edge's decision and cut point depend on its two ends alone, so a shared edge is cut the same way from both sides:
  no cracks.
- The new vertex lies on the edge at the bend's 1/w, with u, v and colours mixed perspective-correctly.
- The pieces are drawn only in a pair; the same triangles whole are kept for a pair shown flat.
- The cut's working memory (about 64 KB) is static, never on the render job's stack.

`tests/s3d_brute.h` checks the cutter against an independent double-precision computation (`tests/run.sh s3d_cut
s3d_cutloop`). On the census's 14,470 kept frames (`tools/research/s3d_cutproof.py run ... --s 15`, 14 looks, once with
the stretched picture and once with `--w 320` for Shape = 4:3) no picture has a seam or passes a budget at 15 pixels,
the lower of the two strengths the game cuts pictures for. The largest error left with the game's look (by
scene, no pop-out) is 0.5 pixels per eye in both shapes, nearly all of it in the title's and menus' backdrop (502
pictures), whose threshold steps up (runs from before 0.5.1; the menus are not cut any more); over all looks it is at
most 0.95 pixels per eye. At 21 pixels, the other, the same holds: no seam, no budget passed, the same 0.5 pixels
with the game's look, and at most 309 cut triangles and 1,485 vertices. Runs at 6, 12, 18 and 24 pixels for the PC
tools passed the same way; at 24 the largest error with the game's look is 1 pixel.

## Edges

The eyes show the full picture: nothing stands in front of the screen, so there is no
frame in front to draw (the PC tools' pop-out has one, `pvr_s3d_win_px`). In pair frames the draw order's off-screen cull of
translucent triangles is widened by the largest shift (`core/video/ta_cull.h`, asked at STARTRENDER through
`g_ta_cull_xpad`), so a triangle just beyond a side edge is not lost. The layers of the character select are widened
instead (above).

## The guard

A GPU that never finishes a 3D picture would hang the console. Before the first 3D picture of a build (and when a key
that changes the GPU's commands changes, or Supersampling's or the 800 dots' being on or off moves the left eye to or
from a target of its own) the apps write `sdmc:/3ds/sarecomp/3d_check.txt` with `state=trying`, and `state=ok` after
four 3D pictures finished. A start that finds `trying`, or a 3D picture that stays on the GPU for 2 seconds (the app's
own time: Luma's menu stops the app but not the clock, `gpu_waited_ms`), turns 3D off; the game says so once, and the slider does nothing until a different build (a newer version, for example) tries
again, or the file is deleted. A file left by the separate 3D game of 0.2.0-3d is another build's, so it is tried
again, except `trying` or a stop not yet shown: that turns 3D off for one start, with the page. A start that does not
arm 3D (`ssaa3d=0` with Supersampling on, a target that could not be made) never writes the file; it reads it once,
read only, when the Settings help asks whether the slider will show 3D at the next start (`s3d_guard_boot_stops`), and
only on a console whose model was read as one with a 3D screen.

## Settings

There is no setting for 3D or for the 800 dots: the slider alone chooses. The help of Settings > Picture's Supersampling says that with the slider up the game draws without it
(with `ssaa3d=0`: that the slider does nothing while it is on), chosen by the decision's own rule (`s3d_help_ssaa`),
and only where a start can show 3D. The other 3D keys are `config.txt` test keys ([CONFIG.md](../CONFIG.md), "3D").
The rows of the separate 3D game (3D, and earlier Depth, Pop-out and Screen) and 0.5.1's Stronger 3D are gone: a `stereo` or
`stereo_strong` line in `settings.txt` is ignored and dropped at its next save; the log names every such key.

## Cost

Measured on a New 3DS XL in five heavy acts without Supersampling, before the speed work of 0.5.0, the flat pictures at
400 dots: the one program with the slider down needs about 0.2 ms more a picture on the main thread than the last build
without 3D code (0.5%). With 3D at its strongest it needs on average about 2.4 ms more (5.5%; in Final Egg 2, the
dearest, 3.9 ms or 11%) and the GPU's time roughly doubles (about 21 ms a picture, 31 ms in Final Egg 2); the title
screen's backdrop uses the most batches (all 192; 185 in the acts). The `gpu3d:` and `s3d2:` log lines of the hardware
test give the numbers; `over`, `drop` and `mis` must stay 0.

With the first part of that speed work ([PERFORMANCE.md](../PERFORMANCE.md)), against 400 dots: 3D at its strongest
about 2.6 ms more on average (4.3 in Final Egg 2), 800 dots about 0.55 ms (0.9 in Final Egg 2). So the game ran on
average about 5% slower with the slider at the top than with it all the way down, and about 9% slower in Final Egg 2.
With all of 0.5.0's speed work this is not measured. If 3D takes the same time as before, it is a larger share now that
a picture takes less.

All of that was measured when 15 pixels was the top. The step to 21 was counted in an emulator with 0.5.1's setting on and
off, over 5,900 fields with the slider at the top: about 0.05 ms more a picture on the main thread, 0.04 ms in the
render job and 0.04 ms of the graphics chip, 0.7% more triangles (the wide sides) and 1.1% more corners. On a console no
same view was timed at both strengths.

In the menus the state of the character select is read at the post (at most nine words of main RAM), and its layers are
found with the other classes in the render job on core 2, only with the slider up. A page without depth is drawn for one
eye, half of what 0.5.1 drew there.

## Known limits

- Nothing comes out of the screen: models and cutscene close-ups nearer than the screen distance sit flat on the screen
  plane.
- A layer may be misclassified in scenes not yet looked at in 3D.
- One eye sees past the side of the flat picture, and in a few places the game draws nothing there: a black strip at the
  side of one eye, with the slider at its top up to 19 pixels wide. Seen on the Egg
  Carrier's deck (the fights with E-101 mkII and ZERO, scenes around Chaos 6), in the first scene in Station Square and
  at single moments in Red Mountain and Windy Valley. Of 2,437 kept pictures 19 miss more than 1% of the strip that only
  one eye sees (15 at a strength of 15 pixels).
- With `stereo_glow=1` (the default) every additive near layer goes to infinity, so: in the Chaos 0 and Chaos 2
  arenas the lamp and searchlight flares sit behind the walls they light; the sun's frame-wide glow stays on the
  glass while its disc goes far; one flare piece can jump in depth for a single picture. `stereo_glow=2` limits
  this to the sun's own light.
- On the 3DS fog is computed per vertex, so a cut vertex takes the fog of the bend's depth (at most a few steps of
  255, mostly in Emerald Coast, Mystic Ruins and Final Egg).

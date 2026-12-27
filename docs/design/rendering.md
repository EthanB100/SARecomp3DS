# Rendering

The core never rasterises. `source/core/video/ta.c` turns the Tile Accelerator stream into a platform-neutral
`PvrFrame` (`ta.h`) and calls `g_pvr_render_hook` at STARTRENDER. The 3DS renderer is `source/platform/3ds/pvr_c3d.c`
(citro3d, shader `pvr_gpu.v.pica`); the host's `source/platform/host/pvr_soft.c` rasterises in software into VRAM.

## Capture

`TA_LIST_INIT` opens a capture context keyed by `TA_ISP_BASE & 0xF00000`; STARTRENDER picks the one `PARAM_BASE` names,
copies the PVR registers and builds the draw order (opaque, punch-through, translucent). `pvr_tex.c` decodes textures.
The snapshot holds no VRAM, so textures uploaded before it are black until reloaded.

On the 3DS, w = 1/z in the vertex shader and depth is the frame's 1/w range, so the PVR's compare modes map one to one.
The frame fills the top screen (`aspect`). `ssaa=1` renders at 480x800 and averages; the default is 0 because SSAA
roughly doubles the GPU time of busy scenes ([gpu-ab.md](gpu-ab.md)). `top800=1`, the game's default on a console, shows
the flat picture at 800 dots across (libctru's `gfxSetWide`): its target gets 800 columns (240x800, or 480x800 averaged
2x1, `GX_TRANSFER_SCALE_X`, with `ssaa=1`). Clip space and the viewport do not depend on the target's size, so only the
scissor, the flat pictures' level bias and the screenshots (800 or 640 columns) count columns, each by the target of the
picture it is for. One rule decides at the start (`s3d_plan.h` `s3d_top800`): 400 dots without a `top800` line in an
emulator, whose window shows only the left half of the 800 (Azahar), and in the hardware test; and always on the
original 2DS (libctru's `gfx.h`; today's program is too large to start there at all) and on a console whose model cannot
be read, unless it is a New 3DS. The game also uses 400 when no 800-column target fits. The `c3d: top800` line says why.
With the 3D slider up the picture is two eyes of 400 dots instead, and the screen's mode goes with each picture
([stereo-3d.md](stereo-3d.md), "Each picture on the target of its kind"). On a New 3DS XL, without `ssaa`, the 800 dots
cost about 0.55 ms a picture (1.3%) on the main processor and 4 ms (a third more) on the graphics chip over five heavy
acts. The render build runs on core 2 ([fast-apps.md](fast-apps.md), "Render job").

Table fog is computed per vertex from a per-frame table (`fog_vis`), because the PICA's fog unit is indexed by a depth
linear in 1/w and put all far scenery in one entry.

Missing: user tile clips, bump maps, mip levels below 8x8. Not built, because the game never uses them: modifier volumes
(its shadows are ordinary polygons, and they are drawn), vertex fog, render to texture.

## The offset colour

Config `colofs`, default 1. A Dreamcast polygon with a texture can carry a second colour a corner, the offset colour,
which its chip adds after the shading. The game uses it for gloss and for coloured light: blue moonlight in Big's
opening scene, the snow's sheen in Ice Cap, the green light inside the Egg Carrier. The PICA carries one colour a corner
and has no second one to add, so the vertex program sends the offset colour as texture coordinates, and a small texture,
a ramp, turns them back into a colour, dot by dot. Up to 0.5.0 there was one coordinate, the mean of red, green and blue:
every such light was grey.

With `colofs=1` each part has a coordinate of its own. The picture's two vertex programs are `pvr_gpu_rgb.v.pica` and,
for a pair of eyes, `pvr_gpu3d_rgb.v.pica`: today's two with a few lines changed, one instruction less, and one output
register that carries two pairs of coordinates (blue and the fog for unit 1, red and green for unit 2). Unit 1's ramp
holds blue along one side and the fog's visibility along the other, unit 2's red along one side and green along the
other. Both are 64 x 64, five steps of a part a texel; the chip's smooth filter makes the steps between. With a texel a
step (256 wide) the colours were the same, but the ramps pushed the surfaces' own textures out of the chip's texture
cache. Counted on the PC for Sky Deck 3 with a cache of 2 to 8 KB, the chip then reads memory 1,500 to 14,400 times more
a picture than with no ramp at all; with the grey ramp it is 340 to 1,130, with the small ones 360 to 1,340. Four of the
combiner's six stages are used:

| Stage | `colofs=1` | `colofs=0` |
|---|---|---|
| 0 | the shading | the same |
| 1 | + blue (unit 1) | + the brightness (unit 1) |
| 2 | + red and green (unit 2) | the fog |
| 3 | the fog | not used |

The vertex data, their layout, the batches and their order do not change. A batch that has an offset colour where the
last one had none, or the other way round, takes 8 more command words, and unit 2 is on for the batches with one only.
A grey offset colour comes out as before, to one step of 255. citro3d does not know of unit 2 and stage 3, so every loop
that writes batches sets both up at its start and leaves them off at its end (`cmd_ofs_open`, `cmd_ofs_close`).

`colofs=0` takes the programs, the ramp and the command words of before. The game falls back to that by itself when
there is no memory for the two ramps (32 KB); the log's line `c3d: colofs` says which it is. The early depth probe
always draws that way. The HUD's own passes on the bottom screen do too. `colofs_ab=N` (hardware test) draws N
pictures one way, then N the other, over and over, and the log's line of each second has the chip's time for both.
`tests/ofs_rgb_check.py` holds the programs beside today's and runs the renderer's loops against a model of the chip.

Its price on the main core, timed in the emulator over 21,400 pictures: 210 to 325 command words and 27 to 38
microseconds more in the middle picture, up to 650 words and 72 to 96 microseconds in the dearest tenth. 174 of the words
are the vertex program itself: the top screen's picture and what is drawn after it now have two different ones, so
citro3d sends the code again for each picture. The chip's price on a New 3DS XL (`colofs_ab`, 800 pixels across,
2026-12-26) is about 0.1 ms a picture: 0.06 in Sky Deck 3 and 0.09 in Final Egg 2, both hardly more than the noise.

## Backdrop

Config `backdrop`, default 1. Where nothing is drawn the Dreamcast's chip shows a plane of its own. The game gives it as
three corners with a colour each, and the chip carries the colours on evenly in x and y. In most of the game the three
are one colour. They differ in Ice Cap 2, whose sky is this plane (dark blue above, violet and pink below), and in Speed
Highway 3, where it shows through gaps between the houses; also in places whose own sky covers it.

`pvr_backdrop_corners` (`core/video/pvr_backdrop.h`) works out the plane at the four corners of the picture, wherever the
game's three lie, and the renderer draws its two triangles with these colours: no batch and no dot more than with one
colour. The three corners are the picture's own, so the fourth is second + third - first. The chip cuts a colour that
leaves 0..255 off at each dot; here it is cut off at the corner. `backdrop=0` paints the whole picture in the first
corner's colour, as before the rule. In 3D the plane is drawn alike for both eyes. `tests/backdrop_check.c` holds the rule
against the chip's.

## The top screen's pictures

libctru's `gfxInitDefault` takes the top screen's two buffers, 576,000 bytes each, from main memory. The chip copies
each finished picture into one of them and the screen reads it 60 times a second, 34.5 MB a second at 800 dots or in 3D.
The processors share that memory with both. With `fbvram=1` (`auto`, the default, is that on a New 3DS; played with it
on a New 3DS XL, HOME and the lid included) the two lie in the chip's own video memory (`fbvram.c`): the linker's
`--wrap` puts four functions between libctru and its buffers. They answer `gfxInit`'s two requests with a buffer from
each bank, give them back in `gfxExit`, tell the screen to read them as video memory, and leave out the cache flush. The
bottom screen's buffers stay in main memory, where the text console writes them. With `ssaa=1` the top ones stay there
too: its target leaves no room.

**Only the chip may write them.** The installed game has video memory mapped read-only (`cia/sarecomp3ds.rsf`), so one
write by the processor ends the program; Luma3DS maps it the same way for a `.3dsx`. Azahar does not show such a write,
as it does not enforce the mapping. The chip makes the buffers black at the start and, after a frame that the GPU lost,
inside the next one (`top_fb_black`); the pointers that keep a buffer's address are pointers to `const`.
`tests/fbvram_check.py` knows every statement in the sources that names such an address and fails at a new one;
`tools/packaging/vramcheck.py` does the same with the functions of the linked program, and `tools/azahar/novram.sh` makes
a test title in which Azahar shows such a write. Reading is allowed: the screenshots do it. For the HOME Menu the system
copies the pictures, not the program.

The two are taken before any other video memory, so they lie at the start of the banks, clear of the three places the
system copies the screens to for the HOME Menu. A buffer's place is chosen once, at the start.

## A picture drawn before its turn

With `present=flip` a finished render waits until the game's next STARTRENDER names its buffer in FB_R_SOF1, as on a
Dreamcast. A Dreamcast has drawn it by then. Here the drawing used to begin at that moment, and its whole time was added
to the way from a button to the picture: 1.4 to 3.5 ms on the main processor and, at 800 dots, 8 to 21 ms on the chip.

`present_early` (default 3) draws the waiting render as soon as the second core has built it and the chip is free: at the
game's wait between its two steps (`0x8C0517F6`, `g_fast_step_hook`) or at the end of a field (`pvr_c3d_step_wait`,
`early_ready`). It is drawn into its target in video memory and stays there (`early_hold`: citro3d copies a target at the
frame's end only while its `used` is set). At the flip `early_show` queues the copies to the screens' back buffers, behind
the drawing where that still runs, and the screens change in the interrupt of the last copy (`early_pic.h`). So the
screens show the picture the game displays, never one before its turn, and a picture the game throws away was drawn for
nothing and is never seen. No rule about the game is needed.

With 3 the question is asked at a third place as well: before every eighth polygon or sprite of the next picture that
the game sends to the TA itself (`g_ta_poly_hook`, `early_poly`). All of a picture's drawing work lies in the first of
its two steps, where the second core is done after 5 to 12 ms, so the picture need not wait for the step's end. A
question that finds the build or the chip still at work costs two looks into memory; the flag `g_ta_poly_ask` is set
only while a picture waits undrawn.

What comes in between:

- The bottom screen's part of the picture (HUD, texts) waits with it. The Menu and the status lines do not: while they
  want the bottom screen, no picture is drawn before its turn, and a bottom screen drawn alone in between makes the
  waiting one's part be drawn anew at the flip.
- The 3D slider: the screen's mode is set at the flip. A picture drawn in 3D while the slider went down is drawn again
  with one eye.
- The HOME Menu and a closed lid: the system writes into video memory, so the waiting picture is taken back
  (`pvr_c3d_early_undo`) and drawn again from its vertices.

`tests/early_pic_check.py` plays random scripts of all this against a model of the queue, the chip and the screens: the
same pictures in the same order with the key at 0, 1, 2 and 3. The log's `gpu:` line counts them
([CONSOLE_TESTING.md](../CONSOLE_TESTING.md)). `gpu_ab=1` and `present=now` turn it off.

## Translucent sort

The PVR sorts translucent fragments per pixel; the renderers draw whole triangles. Triangles are sorted back to front by
the sum of their vertex z, with a radix sort. A triangle reaching outside the render area has its sum clamped to its
visible part's z range (`visible_depth`), or near-clipped corners millions of pixels away would put it in front of
everything.

Config `tsort` (default 2) adds an off-screen cull and grid refinement (`gs_refine`): the order is checked at 1,200
sample points and repaired by a topological sort where depths disagree by over 2%, breaking cycles weakest edge first.
Fixed limits keep the key order, so a frame's order never depends on earlier frames.

Local pairs (`gs_local`, config `tlocal`, default 2) catch thin layers the grid cannot see, such as Sonic's iris in front
of the white of his eye: each triangle is compared with up to 32 before it over their shared pixels. It costs about 1 ms
a frame on the 3DS, so by default it runs only during story events.

`SA_PVR_PIXSORT=1` is a per-pixel reference on the host; `tools/research/ta_sort_check.c` and `tsort_acc.c` check it.

## Bottom-screen HUD

`source/core/game/pvr_hud.c` tags the game's 2D HUD polygons per render and the renderer draws them on the bottom screen
at the Dreamcast's pixel size (config `hud`). HUD is what lies wholly in one corner of the picture. A display that
reaches into the middle stays on the top screen with everything the game draws on it, whatever the depth: Big's fishing
gauge with its number and crank, and Egg Viper's gauge, which is too long for the corner. The boss gauge and Tails' race
display are recognised by their exact sprites; `hud_name=1` shows the boss's name. Sky Chase has a HUD of its own: the
game draws its score at depths far from the rest and the Tornado's gauge 32 pixels nearer to the middle, so in these two
levels (36 and 37) the score is known by its place, and the bottom left corner reaches as far as the gauge. The lock-on
cursor and the count at the end stay on the top screen. A fit pass (`pvr_hud_fit_box`) keeps
every element inside the screen; `tests/hudfit_check.c` checks both rules. The host model `hud_split.c` (`SA_HUD_SPLIT`)
draws both screens and reports problems.

The rest of the bottom screen uses the game's own assets and only reads RAM: per-scene pictures (`bottom_bg`, `.bg`
files from `tools/packaging/mkbottom.py`, or the game's own menu picture in the menus), the progress bar
(`bottom_progress`, `source/core/game/bottom_info.c`: distance along a route through the act's course, or the race
path), the field ring counter (`bottom_rings`), the place name (`bottom_names`) and Froggy on Sand Hill
and in Big's stages as Big (`core/game/froggy.c`, read from the disc behind hash checks; in Big's stages over the
picture, with `bottom_bg=0` over black; he turns with every picture the game draws, in the middle of the screen or, with
the HUD there, of the room it leaves). `bottom_redraw` (default 3) redraws on change.

## Text windows

Config `text_filter`, default 1. Each subtitle line and hint window is one flat quad of a picture of the text, sampled
by point, and at 400x240 point sampling drops whole rows of the letters. `pvr_c3d.c` (`text_cand`, `text_quad`,
`text_fringe`) recognises the quad by header and geometry, decodes the texture under its own cache key with every
transparent texel given the ink's colour, and draws it bilinear. Anything else is drawn as before.

## Mip levels

Config `mips`, default 1. Most textures carry a Dreamcast mip chain, and at 400x240 nearly every surface is shrunk, so
sampling only the top level shimmered. A mip-mapped texture gets every level of 8x8 and up (`tex_levels`), at the
offsets of Flycast's tables (credited in the code and `THIRD_PARTY_NOTICES.md`). Mip filter NEAREST: the chip takes the
nearest level (measured in a console's own screenshots). D adjust becomes a LOD bias of log2(n / 4): on a console a bias
below 0 acts as written, one above 0 is not measured. `tests/tex16_check.c` checks every level.

The chip picks the level by the larger step a texture takes from one pixel to the next. The target has 240 rows where the
Dreamcast's picture had 480, and on a floor the step from row to row decides: every floor comes out a level softer than on
a Dreamcast, at 800 dots as at 400. The number of texels a row grows with the square of the distance, so the area in full
detail in front of the player ends at about 70% of the Dreamcast's distance.

Config `texsharp`, default 0, takes that back in quarters (`pic_sharp_lod`, a LOD bias of -1/4 to -1 level on every
polygon that is no flat picture): with 4 a floor's level is the Dreamcast's. It is no free choice. The levels are what
keeps a floor still: with the Dreamcast's level on half its rows, fine patterns crawl when the camera moves. And the chip
reads more of each texture from memory. On a console the top level alone made it work 1.2 to 3.3 times as long (Station
Square and Emerald Coast at 400 dots: 7 to 11 ms a picture with levels, 14 to 29 without). A model of its texture reads,
fitted to those runs (within .8 ms), gives for the test's route at 800 dots .1 to 1.3 ms more a picture for `texsharp=2`
and .2 to 3.8 for `texsharp=4`; not measured on a console. On the supersampled target, which has the rows, it is 0.

The chip works beside the processors, so its time costs the game nothing as long as it is done before the next picture,
33.3 ms at 30 a second. On a New 3DS at 800 dots the heaviest seconds of Perfect Chaos and Chaos 4 take all of that. So
the bias is kept only where the chip has room (`pvr_sharp_room`), and it glides, because a jump of the line where the
full detail ends would be seen: 8/256 of a level less after each picture that left the chip under 6.3 ms of its time,
32/256 after one the processor had to wait for, 2/256 more a picture once 9.3 ms or more were left for 5 seconds without
a break. Between the two bounds it rests. A picture's time is the time since the one before, 33.3 ms at the least: a
chip that needs 31 ms of a 40 ms picture holds nobody up. After a gap of a quarter of a second (a level has loaded) all
of it is there at once. `tests/picflat_check.c` checks that rule, also that it comes to rest. For each second in which
it gave way the log has a line `c3d: frame N texsharp gave way, now 72 of 128/256: ...` with the waits, the pictures
short of time and the pictures built with less. In the hardware test `texsharp_drill` acts out a busy chip, to watch it.
What the rule cannot see: a picture that is done a little later can still miss a refresh of the screen and appear 17 ms
later.

## Made levels

Config `mipmake`, default 1. Some textures have no levels of their own: most of the game's water, some floors and walls. From
the full picture alone (`mipmake=0`, and up to 0.5.0) the chip reads it for every pixel, however far away the surface is, and
texels that lie far apart cost it dearly. By a model of its texture reads, fitted to console runs, that is 9 to 12 ms of a
picture in Chaos 4 at 800 dots and 4 to 5 in Final Egg 2. A New 3DS XL (`mipmake_ab`, the same width, 2026-12-26) says 4.0 ms in
Final Egg 2 and nothing in Sky Deck 3; Chaos 4 has been played with the made levels, but not measured with and without.

So the renderer makes the levels (`tex_make`; the arithmetic is in `core/video/pvr_mipmake.h`, its check is
`tests/mipmake_check.c`; `tests/mipmake_run_check.c` runs the renderer's own code around it against a model of the memory
and the chip):

- Which textures: any without a chain, in one of the three 16-bit colour formats, unless it is stored in scan order (text,
  films). Which polygons: all but flat ones (`poly_made`: one depth on every vertex, as in "Flat pictures"), so the HUD,
  text and sprites that face the screen are drawn from the full picture as before, also when a 3D surface shares the
  texture. The same goes for a texture with alpha on a polygon whose colour counts whatever that alpha says, such as light
  added ONE / ONE (rings on the water, foam): the levels weigh the colour with the alpha and would be brighter than the
  picture (`pvr_made_fits`). In a picture drawn by index (`stripidx`) the corners of opaque polygons are looked at in the
  strips' arena (`ta_idx_flat`), so the same polygons ask for levels either way. A translucent polygon is asked once a
  picture (`made_again`): the sorted order comes back to one many times, on the title page 2,900 times to 17 polygons.
- When: at the first render that finds the texture drawn on such a polygon and unchanged. One the game rewrites waits
  longer after each time, up to 32 renders, so an animated texture stays as it is. A render that has done 64K
  texels starts no further texture; the one that crosses that line is still finished (98,304 texels seen).
- How: each level is the average of four texels of the one above, worked out in the chip's own layout. Holes and
  see-through texels count by their alpha, so no edge takes on the black behind them, and the solid part of a cut-out
  neither grows nor shrinks.
- Which level: a LOD bias (`made_lod`) gives the Dreamcast's choice at 640x480 for a texture that has levels, so what is
  drawn at more than about 0.7 of its size stays the full picture. `mipmake=2` takes half of that bias.
- Memory: a third more for each such texture, taken when its levels are made, and only if 2 MB of linear memory stay
  free after that; else the texture waits another 32 renders. What the game loads later may take those 2 MB as well, and
  the levels' memory is given back only with their texture.

`mipmake_ab=N` measures it in the hardware test: the levels are left out and drawn with in turn, N pictures each, and the
log has the chip's time for both.

## Flat pictures

Config `mipflat`, default 1. A picture the game draws in 2D, such as the one that slides in when an item box breaks, is
a translucent mip-mapped polygon with one depth on every vertex. `poly_pic` makes two corrections (the arithmetic is in
`core/video/pvr_picflat.h`, its check is `tests/picflat_check.c`):

- The target's size, on every flat picture. A LOD bias (`pic_flat_lod`) makes the GPU pick the level the Dreamcast picks
  at 640x480. Screen-facing sprites get it too, harmlessly: a flat polygon cannot crawl like a receding floor.
- A level setting that is not its own, on the item boxes' pictures. The game's sprite routines never set D adjust, so a
  picture carries the value of the last model drawn. The lamps on the building in Speed Highway act 1 ask for 15 (3.75),
  and the pictures drawn after them came from their 16x16 copy: seen blurred on a console. `pvr_pic_tsp` sets a value
  above normal back to normal, on every target, Supersampling included. At rest the picture's level value is then 0 or
  less, so the chip takes the full picture however it rounds; while the picture shrinks away, its level is the
  Dreamcast's for a picture without a leftover.

  The rule knows these pictures by the sprite routines' header (PCW bits 0-6 = `28`) and by their depth: one function
  (`8C05E2E0`) draws them in every stage, always 10.0 from the eye (1/w 0.1). The lights of Speed Highway have the same
  header and the same leftover; they stand in the world at their own distance and keep the game's word, as every model
  does. In 822,020 pictures of the whole game the rule changes 399 polygons, all of them item pictures.

  The game's data does ask for the blur, so a Dreamcast may show it: the sharp picture is a deliberate difference.

"One depth" allows the float rounding of the game's own vertex maths, 2^-20 of the value: in Speed Highway act 1 some
translucent polygons are exactly flat in one frame and 1 to 2 units in the last place apart in the next. This was not
the blur's cause: the item boxes' pictures have exactly one depth. The cause was found on the PC, in the words the game
sends, and on a console the pictures in Speed Highway are sharp with the rule. `mipflat=0` turns both corrections off.

## Cut-out cards

Config `tcut`, default 1. Tree leaves are crossed see-through cards the Dreamcast resolves per pixel. With `tcut=1` such
a polygon (`poly_cut_hdr`) is drawn twice in its place: its cores (alpha 0x80 and up) with depth writes, then the rest
blended without. `tcut=2` is one pass and leaves bright pixels where every card is under half alpha; `tcut=0` draws them
as ordinary translucent polygons. A few bright pixels remain where a thin core sorts after a card's core.

## Pictures on a surface

Config `tnear`, default 1. The game lays see-through pictures almost in the plane of a floor: the red arrows in Sky Deck
act 3 are 1 to 4 millionths of their distance in front of it. The Dreamcast draws its translucent list after the opaque
one, compares depths as 32-bit floats and lets "nearer or equal" pass, so it shows them whole. The 3DS's vertex program
has 17 bits for a number, steps of 8 to 15 millionths. It rounds the corners of an arrow and of the floor further apart
than the gap, so each triangle of an arrow came out before or behind the floor, another way in every picture: it
flickered. The 24-bit depth buffer is not the cause: with exact corners it loses nothing, as equal passes.

`cmd_tnear` sets the chip's depth map (its scale and offset) once for each eye, before the first translucent batch:
depth * (1 + 2^-14) + 4 steps of the buffer. That is more than the roundings add up to, and at the arrows less than a
hundredth of a unit. By a model of the chip (`tests/tnear_check.c` holds it) 28 pictures of the arrows lost 102,560 of
their pixels (203,062 if the chip cuts instead of rounding) and now none; 120 pictures of the test's route 29 and none.
On a New 3DS XL the arrows no longer flicker. The price: where a see-through surface runs into an opaque one, the line
moves by a hair. That is 10 dots in a picture of 800x240, against 1 or 2 before.

It covers the translucent list. An opaque picture on an opaque surface has the same weakness; none is known.

## Layers of a page

Config `layers`, default 1. The game's menu pages are flat pieces, each at one depth, about 55,000 units away. Some of
them have an opaque bar whose soft black shadow, a translucent piece, lies .3 units behind it. The Dreamcast compares
32-bit floats: the bar hides the shadow but for its rim. On the 3DS the two depths fall together (the vertex program's
17 bits), and all the more with `tnear`, or when something near is in the same picture, such as "NOW SAVING": then the
whole page is one step of the depth buffer. What is drawn last is seen, so the shadow covered the bar: black bars in
Options, in the song lists of Sound Test, on Emblem Results, on Trial Action Stage and on Select a file. In Options
the bar under the cursor kept its colour, as the game sends that one as translucent; once chosen it is opaque, and it
was black too.

Between flat pieces the order alone decides, so no depth is needed. `pvr_layers_order` (`core/video/pvr_layers.h`), in the
render job after the draw order, looks for flat opaque pieces with a translucent one behind them that the depth buffer may
not tell from them, and moves them into the translucent part of the order: after everything farther away under them, before
everything nearer. They are drawn there as translucent polygons with the blending ONE, ZERO they have anyway. An opaque
piece close in front of a moved one goes with it. Where no place is right for all of a picture's pieces nothing is moved.

The candidates are polygons with a texture and without offset colour and fog; a model's end at their first triangle.
By a model of the chip (`tests/layers_check.c` has it too) 25 of 14,470 captured pictures from all parts of the game
had the fault, all in Options, Sound Test and Select a file, on 6 to 14% of the picture (Trial and Emblem Results are
not in those recordings; they were checked by walks of their own). With the rule none has it, and no other picture's
order changes. It costs one batch more or none on such a page and none elsewhere, where only the polygons' words are
read. In a frame drawn by index (`stripidx`) the rule does not act; the menus are not drawn so.

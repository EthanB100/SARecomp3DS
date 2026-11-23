# Rendering

The core never rasterises. It turns the TA stream into a platform-neutral
`PvrFrame` (see `ta.h`) and calls `g_pvr_render_hook` at STARTRENDER:

1. **Capture.** `TA_LIST_INIT` opens a capture context keyed by
   `TA_ISP_BASE & 0xF00000` (up to 4, like param buffers in VRAM). Global
   parameters (polygon types 0-4, sprites, modifier volumes) and every vertex
   type (packed / float / intensity colour, 32-bit and 16-bit UV, the 64-byte
   two-volume and float-colour variants, sprite quads) are parsed. 64-byte
   parameters are assembled across store-queue writes. Strips become
   triangles with a consistent winding, and intensity colours are resolved
   from the face colour. Flat shading uses the last vertex. The ISP word's
   bits 25-22 are replaced by the PCW bits, as the TA does. User tile clips
   are recorded per polygon.
2. **STARTRENDER** picks the context named by `PARAM_BASE` (so lists built
   for the next frame do not leak into this one) and builds the draw order:
   opaque, punch-through, translucent. In auto-sort mode
   (`ISP_FEED_CFG` bit 0 = 0) translucent triangles are sorted back to front
   by the sum of their vertex z (1/w), equal sums in capture order. A
   triangle that reaches outside the render area (`GLOB_TILE_CLIP`) has its
   sum clamped to 3 x the z range of its visible part (`visible_depth` in
   `ta.c`): near-plane clipped geometry ends in corners millions of pixels
   off screen at z = 1, and their sum used to rank such a polygon in front of
   everything (see "Translucent sort" below). One pass
   over the triangles splits the lists, and an LSD radix sort runs on a key
   computed once per translucent triangle. The result is exactly the order of
   the earlier `qsort` (`tools/research/ta_sort_check.c` compares both over a replay).
   It copies the PVR registers `0x005F8000-0x005F9FFF` (includes fog table and
   palette RAM) and reads the background plane from `ISP_BACKGND_T`.
3. **Textures** (`pvr_tex.c`) decode to ARGB8888 from VRAM, using the 64-bit
   storage order that texture addresses use. `TEXT_CONTROL` gives the stride for
   strided linear textures, `PAL_RAM_CTRL` the palette format. Scan-order
   YUV422 (the movie pictures) also decodes straight into the 3DS backend's
   tiled RGBA8 layout (`pvr_tex_decode_yuv_pica`), and 1555, 565 and 4444
   (twiddled, VQ, scan order) straight into its tiled 16-bit formats
   (`pvr_tex_decode_pica16`); see 3DS performance work.
4. **YUV converter.** CH2 DMA or store queues to `0x10800000` feed 420/422
   macroblocks, which are converted into a UYVY texture at `TA_YUV_TEX_BASE`.
   The YUV-end interrupt is raised after the last block. Sofdec movies use this.
   The direct texture path (`0x11000000`/`0x13000000`, LMMODE0/1) is now routed
   separately for store-queue writes too. Before this change those writes were
   parsed as TA parameters.

Backends:

- **Host** (`pvr_soft.c`): edge-function rasteriser into a W x H ARGB buffer
  (`GLOB_TILE_CLIP`) with a float 1/w depth buffer. It does perspective-correct
  UV and colour, nearest/bilinear filtering, clamp/flip/repeat, all eight depth
  compare modes, decal/modulate/decal-alpha/modulate-alpha, offset colour, the
  full blend factor set, and punch-through alpha test (`PT_ALPHA_REF`). It packs
  into VRAM at `FB_W_SOF1` per `FB_W_CTRL` (all 7 pack modes), `FB_W_LINESTRIDE`,
  `FB_X/Y_CLIP` and `SCALER_CTL` (x/y halving). The normal display path
  (`FB_R_SOF1`) then shows it, so `out.ppm` is what the TV would show.
- **3DS** (`pvr_c3d.c`): each triangle becomes clip-space vertices with
  w = 1/z (in the vertex shader, see "GPU vertex path" below). The PICA then
  interpolates UVs and colours with perspective, and depth
  is the frame's 1/w range mapped to [0,1], so PVR compare modes map 1:1. The
  640x480 frame fills the 400x240 top screen (config `aspect=stretch`, the
  default) or is scaled to 320x240 and centred (`aspect=4:3`; the only layout
  until the `aspect` key came). With supersampling (config `ssaa`) the top
  target is 480x800 and the display transfer averages each 2x2 block; without
  it the target is 240x400. Default: 0 (without SSAA the picture is rougher but
  playable on a console, and SSAA off cuts the busiest scenes' GPU time from
  about 45 to 26 ms a frame).
  Textures are cached by TCW+size+content
  hash, uploaded as RGBA5551/RGB565/RGBA4/RGBA8 in PICA tile order. TSP shading
  modes map to TexEnv, PVR blend factors to `C3D_AlphaBlend`, punch-through to
  the alpha test. When no STARTRENDER happens for 30 frames, the VRAM framebuffer
  is shown instead (software-drawn screens).

**Render job and `ta_defer` (the apps).** On the
console the render build (the translucent order, the index and batch build, the
HUD classification, the cache flushes) took 11-19% of the emulation thread's
gameplay time. It reads nothing the guest can change once STARTRENDER has taken
its snapshot, so in the apps (config `render_job=1`, their default) it
runs as a job on core 2, one frame behind, while core 0 emulates the next frame
(`source/platform/3ds/render_job.c`; `pvr_c3d.c` `rj_render`, `rj_build`,
`rj_apply`, `rj_join`; `ta.c` `ta_frame_order` and `ta_frame_release`). With
`render_job=0` and on an Old 3DS
the same functions run inline on the emulation thread. `ta_defer` (config
`ta_defer=1`, the default; needs the job) moves more off
core 0: the emulation thread only copies and walks the TA display-list DMA
(`ta_walk.h`), and the job decodes the vertices. A console run showed the job at
work: the `ta` share of gameplay fell from 9.3% to 0.6%. The
ownership rules, the protocol and the host proof are in `docs/design/fast-apps.md`
("Render job", "ta_defer"). On the console, `ta_defer` and the direct links were measured together
([../PERFORMANCE.md](../PERFORMANCE.md), "What each change gave on the console").

**GPU-side changes.** Config `flush=1` (the default) flushes what the GPU reads with
`svcFlushProcessDataCache` instead of the GSP IPC (an init probe falls back
by itself). The top target is cleared to colour only in every build
(`PVR_CLEAR_BITS`: the background quad rewrites every depth value
anyway). Config `gpu_ab=1` (the hardware
test) runs the GPU knob table of `docs/design/gpu-ab.md`; a console run found
with it that texture fetch is the largest GPU cost
(all textures at 8x8: Emerald Coast act 1 33 to 14 ms a frame).

Fog: table fog (FOG_DENSITY, the 128-entry FOG_TABLE indexed by 1/w x density,
each entry holding the start and end value of its interval) is shared code
(`pvr_fog_table` in `ta.c`). The host applies it per pixel, along with vertex fog
(offset alpha) and table mode 2. In Station Square nearly every polygon uses table
fog. The 3DS used the PICA fog unit at first, but its LUT is indexed by the app's depth,
which is linear in 1/w: all far scenery fell into the first entry and stages went
dark a short way from the camera. It now computes the fog visibility exactly per
vertex (`fog_vis` in `pvr_c3d.c`, a per-frame 128-entry table that matches
`pvr_fog_table` to 1e-7) into the second texture coordinate of the offset-colour
ramp, whose alpha holds the visibility; TexEnv stage 2 blends toward the fog
colour by that alpha. The first per-vertex version called `pvr_fog_table` for
every vertex and doubled the render CPU time (−6% overall); the table removed
that.

Translucent sort. A hard-edged translucent
blue shape on the left of the night rooftop shot of the Station Square
opening (play3 frames 4000-4170), on the 3DS and the host alike. That shot
is a full-screen backdrop picture (translucent list, a 256x256 RGB565
texture at z = 0.001, alpha 1) drawn over the stage, which still renders
behind it; the Station Square sea is one of the stage's translucent
polygons (alpha 0xB2, mip-mapped VQ water texture). The game clips it at
the near plane, so its triangles end in corners at x = -2.6 million,
y = 367,750, z = 1. On screen its z stays below 0.0009, under the backdrop,
so the PVR's per-pixel sort hides it completely; the app's per-triangle sort used
the corner sum (about 2) and drew it last, over the backdrop. It is not a
modifier volume (both are ordinary translucent-list polygons; their PCWs
have neither the shadow nor the two-volume bit) and not a blend or fog error.
Clamping the sum to the visible z range draws it before the backdrop.
Single-value alternatives (z at the visible centroid, nearest or farthest
visible z, minimum corner z) and cutting such triangles into on-screen bands
each broke near-coplanar layers that the corner sum gets right (Emerald
Coast's sea over its shore foam, the hotel pool's water layers). The host
renderer has a per-pixel reference for this (`SA_PVR_PIXSORT=1`: every
translucent fragment is collected and each pixel blended far to near, the
auto-sort rule). Against it, over play3 at every 100th frame, the clamp
lowered the sort error by 39% (90 pictures better: the rooftop, Tails'
plane glow, Emerald Coast's beach; 10 worse by 0.01-22%: hotel pool layers,
a searchlight edge). Emulated state is unchanged (the draw order is
renderer input only; play3 replays 10/10). Still a per-triangle sort:
intersecting or near-coplanar translucent layers can differ from the PVR.

The translucent order has four more parts (`ta.c`, "Draw order"; config `tsort`, host `SA_TSORT`,
default 2):
- **Off-screen cull.** Translucent triangles entirely beyond one edge of the
  render area leave the order (32% of them in the test frames). Exact: both
  renderers draw the same pictures (W and H count as at least 640 x 480, the
  HUD classifier's frame; NaN and -0 corners never cull). The 3DS renderer
  splits 23% fewer batches (play3b: 831 to 640 per frame).
- **Grid refinement** (`gs_refine`). The key order is checked at 1,200 pixel
  centres (every 16 px); where the depths there disagree with it by more than
  2%, a topological sort repairs it (pulling the triangle that must come first
  forward), and triangles too small to cover a sample are placed by probes at
  their centroid. A cycle (triangles that cross each other) is broken inside
  its strongly connected component: the edges against the key order go,
  weakest first, and the rest of the repair stays; a full hit or edge table
  leaves out what does not fit (a triangle's samples, a sample's edges) and
  repairs with the rest. Fixed limits that cannot be worked round (more than
  8,192 translucent triangles, 1,024 hits at a sample, the probe table, the
  work budget of the sampling, edges and probes, a render area over 640 x 512)
  keep the key order, so a frame's order never depends on earlier frames; its
  memory is the sort buffer, which the radix sort no longer needs.
  It fixes Windy Valley's mist and cloud sheets drawn over the platforms and
  the dash panels blending into the floor grating (both seen in az-0001).
- **A second key** for triangles reaching outside the render area: the plane's
  z at the centre of the visible part's bounding box (`tsort=1`, `3`). It
  fixes the mist on its own, but moves the Emerald Coast and Station Square
  seas behind the shallow-water layers they cover (within 2% of them, where
  the refinement keeps the key order), so the default keeps the clamped key.
- **Local pairs** (`gs_local`; config `tlocal`, host `SA_TLOCAL`;
  modes 2 and 3). It costs 4.4% of the work time on Azahar when it runs
  always (below), so **the default is `tlocal=2`**: the
  pass runs only while a story event (a cutscene) plays (the Event variable,
  `SA_V_EVENT`, is not -1: where the eye close-ups are; in the levels nobody
  sees an eye and the frame rate matters). `tlocal=1` runs it always,
  `tlocal=0` never. The grid refinement cannot see thin layers: it
  needs a triangle that covers a sample point, a violation of more than 2%,
  and does nothing at all in a frame without one. Sonic's eye is that: the iris
  and pupil triangles lie 0.3% to 0.7% in front of the white of the eye, are 8
  px wide, and the white's two big triangles (corners at different depths, so a
  larger corner sum) were drawn after them (az-0001, field 12970).
  After the refinement each triangle is compared with the up to 32 before it
  in the order (8 to 32: a frame of m triangles looks 12,000 / m back). A work
  limit of 40,000 units ends the pass, the later triangles keep their places: a
  window slot counts 1, a pair whose boxes meet 4, a pair that needs the cut
  below 48 more (it costs 10 to 20 times a pair the corner tests settle; at a
  charge of 4 a frame of crossing sheets ran for milliseconds: tools/research/ta_sort_check.c's "pile" frames, 2,000 sheets of
  640 px, 1,015 us on average and 25 ms at most on the host, now 216 us and 1.1
  ms), a triangle 1.
  Pairs whose boxes meet are tested for a shared pixel (separating-edge test),
  then for the sign of the depth difference over the shared part: at the three
  corners of each triangle against the other's plane (z is linear, so one sign
  at the corners of one triangle is one sign over the whole shared part), else
  by cutting the shared part out (Sutherland-Hodgman, with the render area; 16
  corners of room, a cut that passes 14 leaves the pair in key order) and
  looking at its corners; where the sign changes inside it, the sign at its
  centroid (the mean over the part) decides. A triangle that lies behind one
  drawn before it moves in front of it, but not past one it lies in front of; a
  sheet with a corner more than 4,096 px away is never passed. Memory: 28 bytes
  per triangle in the sort buffer (224 KB of the 256 KB for 8,192).
  **Cost on the 3DS** (Azahar, bench build of this code, play3b replay, the
  per-category numbers of tools/reports/benchreport.py with build/trace/play3_scenes.txt;
  two `tlocal=0` runs are identical to 0.01%: the emulation is deterministic):

  | category | work s, 0 | work s, 1 | avg fps 0 / 1 | 1% low 0 / 1 | full% 0 / 1 |
  |---|---|---|---|---|---|
  | movie | 9.5 | 9.5 | 61.2 / 61.2 | 18.5 / 18.5 | 77.2 / 77.2 |
  | cutscene | 161.4 | 169.4 | 98.0 / 93.4 (-4.7%) | 47.7 / 46.3 (-2.9%) | 97.5 / 97.1 |
  | gameplay | 130.8 | 136.2 | 85.2 / 81.8 (-4.0%) | 41.8 / 40.1 (-4.0%) | 97.1 / 94.5 |
  | menu/loading | 43.2 | 45.7 | 82.9 / 78.4 (-5.5%) | 5.5 / 5.5 | 92.7 / 92.6 |
  | all | 347.8 | 363.8 | 91.5 / 87.5 (-4.4%) | 18.2 / 18.1 | 96.5 / 95.4 |

  That is 16.0 s over 15,910 game frames, 1.0 ms per rendered frame, in every
  category with 3D (the 1% lows of gameplay and cutscenes fall by 3 to 4%, the
  time at full speed in gameplay by 2.6 points). The bar was 1%, so the
  pass was not turned on everywhere; the default became `tlocal=2` the same
  day. `tlocal=2` (same replay): gameplay 85.2 / 41.8 / 97.1% and
  menu/loading 83.0 / 5.5 / 92.7% as with the pass off; cutscene 93.5 avg (-4.6%),
  1% low 46.2 (-3.1%), full speed 97.1% (-0.4 points); all 89.5 avg (-2.2%),
  96.3% at full speed. On the host the pass adds 218 kticks (56 us) per frame
  on the 332 play3b frames and 377 (97 us) on the 222 az-0001 frames (ordering
  time 200 to 418 and 420 to 797 kticks), 12% of it the per-triangle setup,
  the rest the window slots (about 9,500 per frame) and the 1,900 pairs whose
  boxes meet (in the mark's frames 77% of those turn out to share no pixel):
  by that split about 0.1 ms of the 3DS's 1.0 ms is the setup and 0.9 ms the
  slots and pairs. Time per frame of the pass (tools/research/ta_sort_check.c, az-0001
  37,516 frames, host):
  median 84 us, 99% 410 us, 99.9% 1.9 ms; pairs through the cut 152 per frame
  (623 at most; 1,098 before the cut was charged). The 3DS draw batches per
  frame do not grow (play3b host count, the renderer's batching: 639.0 to
  631.0).
  **Accuracy**, against the per-pixel reference (pixels off by more than 16
  levels, tools/research/tsort_acc.c; the pass off, the pass before the cut was charged,
  the pass as it is): az-0001 222 frames (the refinement's violations, cycles
  and give-ups, the fields of the earlier picks) 221,744, 165,546, 167,816;
  play3b 332 frames (84 picked fields and every 40th violation) 283,915,
  178,483, 180,504; az-0001 137 frames (fields 25560-25570, 40300-40312,
  70840-70850 and every 150th violation: seas, Windy Valley) 135,572, 97,801,
  101,480; the 6 frames around the mark (fields 12966-12976) 2,938, 989, 989
  (the render of field 12970: 486, 157, 157). Charging the cut loses 1 to 4%
  of the gain (the work limit now ends 56 of the 222 frames instead of 4, in
  a violation-heavy set; in all of az-0001 5,145 of 37,516 frames against
  629, in play3b 863 of 15,882 against 435). The earlier frame sets (287
  az-0001 frames 522,151 without the pass to 341,802, 298 play3b 137,199 to
  101,586, 138 seas and Windy Valley frames 135,753 to 97,880; the dash-panel
  frames of mark 11 2,840 to 226) were not kept; `tsort` 3 with the pass was
  better than 2 on the first two and worse on the seas, with more frames worse
  than mode 0, so the default stays 2; it is worth another look.
  Other limits tried on the sets above (host, with the cut charged; px16 on
  az-0001 222 / play3b 332 / seas 137 / the mark 6, and the pass's ordering
  time on play3b, kticks per frame, 481 for the 40,000 of the code): a work
  limit of 20,000 203,645 / 205,966 / 112,339 / 989 (389); 12,000 210,068 /
  224,704 / 117,190 / 989 (314); 6,000 218,096 / 258,307 / 129,159 / 2,695 (265;
  the mark's frames use about 11,000 units).
  The pass off is 200. So the limit buys little: three times cheaper loses the
  eye. A cheaper pass has to test fewer pairs (a tighter box than the pixel
  box, or a sweep) or run on another core.
  Tried on the first 287 az-0001 frames (pixels off by more than 16 levels;
  the version of that time 341,802): corner tests only, a pair that crosses
  counted as no evidence, 399,554; the shared part cut out but a crossing pair
  a barrier, 437,452. Tried with a fixed window of 16 and no work limit
  (383,316): a limit on the size of the moving triangle 474,311, pairs of one
  polygon left out 444,465 (three times fewer pair tests, but the pairs inside
  a polygon matter), going from the nearest triangle back 413,554. A window of
  64 or 256 is better still (about 350,000 and 334,000 against 383,316 at 16,
  in the version before the centroid rule) and 2 to 4 times dearer.
Against the per-pixel reference (pixels off by more than 16 levels), over 114
frames (34 from Windy Valley, Station Square, Emerald Coast and Mystic Ruins
in az-0001, 60 spread over all of az-0001's gameplay and cutscenes, 20 over
play3b's): 232,064 before, 148,246 with `tsort=1`, 61,967 with the default
(-73%; 2 frames worse than before: +150 pixels in a corner of play3b 4614 and
+1 pixel), 66,955 with `tsort=3` (11 frames worse). In the warp session to
Windy Valley 2 (tornado) the mist frames fall from about 9,000 to 800 pixels.
Cost on the 3DS (Azahar, play3b bench, `tsort=0` vs `2`): 1.1% more work time
in total (374.9 to 379.0 s, about 0.26 ms per rendered frame); gameplay 78.6
to 78.3 fps average, 1% low 40.2 to 39.8, full speed 93.9% to 93.2%.
`tools/research/ta_sort_check.c` checks the cull, the refinement (permutation, the same
result twice, key order on every give-up, every kept edge satisfied) and
synthetic frames that reach every limit. It also checks the local pairs (a
permutation, the same result twice, and for every pair the pass swapped that
the mover does not lie in front of the other at every shared pixel centre, a
test by pixel centres against the pass's corner tests): az-0001 37,516
frames and 14,567,249 swapped pairs, play3b 15,882 and 5,596,151, attract1
30,401 and 6,567,995, 9,000 synthetic frames (their time, work-limit cuts and
cut calls per kind are printed too), no failure; the per-frame time of the
pass is reported as percentiles. In the frame of mark
3 what is left (157 pixels against the reference) is crossing pairs between
the white and the triangles of polygon 260: no per-triangle order is right for
both (`tools/research/tsort_pairs.c` lists them).

The first version gave up at any cycle, and in motion consecutive renders
flipped between repaired and key order, a repair that blinks: in az-0001
3,301 of 37,521 refinements were cycles (Windy Valley act 0: 919 of 1,935),
with 1,207 changes between consecutive renders; in play3b 504 of 15,882 and
212. Breaking the cycles inside their components, leaving out what does not
fit a full table and giving the order's construction its own work allowance
(24,576 units on top of the 65,536; the heavy frames used to run out there
after the evidence was in) leave 22 give-ups (all at the work budget: Egg
Hornet's smoke, two Windy Valley scenes) and 24 changes in az-0001, none in
play3b. `tools/research/tsort_acc.c` scores the modes against the per-pixel reference on
saved frames (`tools/research/ta_sort_check.c` SA_SORT_DUMP): over 340 frames (222 of
az-0001, 84 of play3b, the 34 above; 306 picked from the cycles, full tables
and large repairs) mode 0 800,536 pixels off by more than 16 levels, the first
version of mode 2 623,106, now 294,780 (cycle frames 289,798 to 145,132, the
Egg Hornet frames that ran out of work 22,462 to 4,130, full tables 111,741 to
34,178); 20 frames are worse than mode 0 (9 before; the worst +5,851 pixels on
a hit-table frame of Egg Hornet's smoke). A sheet with corners millions of
pixels away takes its depth plane in double (in float it was 52% off in the
synthetic case).

Not done yet: modifier volumes (shadows), vertex fog and per-vertex offset
colour on 3DS (a per-polygon constant is added), user tile clip on 3DS,
render-to-texture, bump maps, mipmap levels below 8x8. (The offset
colour is per vertex as a brightness: the GPU vertex path's
shader puts (R + G + B) / 765 into the grey ramp's coordinate, so coloured
offsets show as their average; see "GPU vertex path". The game's own mip
levels of 8x8 and up are in, "Mip levels" below.)

Sonic's eyes in close-ups (seen at field 12970 of a recorded session, az-0001, the Chaos 0 end cutscene: the skin
seemed to overlap the eye). On Sonic's model the green iris and pupil looked overlapped
or cut by the white of the eye, in every scene; a Dreamcast does not show it. The cause was the translucent draw order,
nothing else: the white of the eye, the iris and the pupil are translucent-list triangles (the textures are RGB565, the
vertex alpha is 255, so the nearest layer simply wins) whose depths differ by 0.3% to 0.7% (the iris lies in front of
the white). The host renderer shows what the 3DS showed (the same picture with `tsort` 0 and 2), and the per-pixel
reference (`SA_PVR_PIXSORT=1`) shows the iris whole, so it is not the 3DS depth buffer (D24, float24 clip positions; a
0.3% gap is thousands of depth steps), not equal-depth ties (the layers are never equal) and not punch-through alpha
(there is none: `pt 0` in the render's list counts). Two of the white's triangles are big, with corners at different
depths, so their corner sum, the sort key, is larger than the iris triangles' that lie in front of them, and they were
drawn last. `tsort` 2's grid refinement does not see it: it only sees a triangle that covers one of its 1,200 sample
points (the iris triangles are 8 px wide), only repairs where the depths there differ by more than 2% (the layers are
0.3% to 0.7% apart), and does nothing at all in a frame without such a violation (the eye frames had none: result
"kept"). The fix is the local-pair pass above; for its cost it runs by default only in cutscenes (`tlocal=2`, the
default; `tlocal=1` always). In Azahar (hardware-test build, a replay of az-0001 to field 12985, shots
of fields 12966-12976): with `tlocal=0` the far eye's iris is covered by the white exactly as in the report,
with `tlocal=1` it is whole (`tlocal=2` the same: the Chaos 0 end cutscene is an event). Not changed: the render,
the textures, the depth mapping.

**Bottom-screen HUD (3DS).** `core/game/pvr_hud.c` tags the game's 2D HUD
polygons per render (screen-aligned sprite rects at the HUD's 1/w band on
whole pixels, grouped into elements that must lie in one corner zone, which
keeps the results-screen panels on top); `pvr_c3d.c` leaves them out of the
top picture and draws them, plus the fades over them, on the bottom screen
(`hud=` in `config.txt`), each element moved toward its corner at the
Dreamcast's pixel size. SA's boss
gauge is recognised as a whole: its "Target:" label (64x32, the top half of
texture 0 of `CHAOS_LIFEGAUGE.PVM`, at (576 - 32 n, 16) for a gauge of n
units, the same sprite for every boss and every language: the disc has one
copy of the texture list) with the frame pieces of the same texture right
below it and the fill inside. The whole gauge is centred horizontally with
the frame's top at y 120 (Chaos 0: frame (100,120)-(220,152), the label row
88-120 starts where the TIME/rings element ends and the lives element starts
8 px below the frame). The disc's boss screenshots (`SSHOT_BOSS_*.GIF`, the
DreamPassport pages) show gauges of 3 to 6 units (Perfect Chaos: 6, 216 px,
still inside the top-right corner zone); one of 7 or more would reach into
the central cross and stay on the top screen, as before. The game's "Target:"
label moves with the gauge and stays at its top left (default). With
config `hud_name=1` (host `SA_HUD_NAME=1`), in a boss level the label is not
drawn and the boss's name takes its place (the game's own
label is preferred to the console font), centred over the gauge
in the fps text's font (libctru's 8x8 font at 16 px, white, 1-px shadow,
8 px when it would not fit), drawn after the HUD and before the fades so a
fade darkens it too. The level is the s16 at `0x8C7492FA` (the act follows
it, the previous level and act are at `0x8C7492F6`); boss levels are
15-25 in SADX's numbering (Chaos 0, 2, 4, 6, Perfect Chaos, Egg Hornet, Egg
Walker, Egg Viper, ZERO, E-101 Beta, E-101 mkII). Over the play3 replay it
reads 26 in Station Square, 15 from the Chaos 0 cut-scene through the fight
and 1 in Emerald Coast, and the level code treats 15-25 as one range; only
Chaos 0 is seen there. Gauges outside the boss levels (Gamma's E-103 to
E-105 fights in action stages) keep the label. Tails' race display
(the race manager's `0x8C081720`, in his five races) crosses the central
cross and its heads sit on fractional pixels, so it is recognised by its
exact shapes instead: the bar `tailsplay_bg` (16x16) stretched
to (184,424)-(440,440) and, only beside it, every 64x64 head at y 384-448
(Tails' and the rival's), all with the HUD's sprite words, 1/w band and
whole-texture UVs, in levels only. They are tagged `PVR_HUD | PVR_HUD_LABEL`
without `PVR_HUD_GAUGE` (`pvr_hud_is_race`; the gauge's label always has
both, so the label tests ask for both) and moved by (-152, -296): the bar
lands at (32,128)-(288,144), where the bottom screen's own progress bar
draws the same picture. That bar then stands aside
(`pvr_c3d_game_race_bar`, read by `bottom_c3d.c`): with the HUD on the
bottom screen the game's bar, with the rival's head and the game's own
progress, is the one there, decided by the renders themselves (the display
found in one of the last `PVR_HUD_RACE_HOLD` renders), so the bar that moves
and the bar that stands aside cannot disagree; with `hud=top` the frames are
not classified, the game's state decides (`bottom_bar_game_race`), the
game's bar stays on the top screen and the bottom draws none;
with `hud=off` the game's goes with the HUD and the bottom's own bar shows.
Sonic's snowboard run in Ice Cap act 3 follows Tails' race path without the
race display and keeps the bottom's bar. The classifier only
reads the frame and that one RAM variable, once per render. The host model
of both screens (`platform/host/hud_split.c`, `SA_HUD_SPLIT`) draws the
same layout and checks it: GAUGE lines per state change, GAUGEMISS /
GAUGENEW for pieces in or out of the gauge, OVERLAP for a placed gauge or
name that meets another element or leaves the screen. Over play3: 613
renders with the gauge, all with the name, 0 GAUGEMISS / GAUGENEW / OVERLAP;
every other dumped frame, and every top picture, byte-identical to the
build before.

**The bottom screen's guard.** The corner placement assumes a
right-hand element ends by x 608 of the 640-wide frame; Sand Hill's gate
counter ("x" and a digit, (560,32)-(624,64), two elements at different 1/w)
landed at (272,24)-(336,56), cut at the screen's right edge. The classifier
now measures every kind of moved element where `pvr_hud_place` puts it (each
corner as one box, so a corner keeps its own layout; the boss gauge, with the
top-right corner unless it is centred; the race bar) and, for a kind that
would leave the 320x240 screen, stores a fit (`PvrHudFit`, `pvr_hud_fit_box`):
the edge that leaves goes to 8 px from the screen's edge, a box wider or
taller than the screen minus those margins is scaled down; `pvr_hud_place`
applies it. A top (bottom) corner moved inside that then meets the other
top (bottom) corner goes below (above) it when it fits there (Twinkle
Circuit's lap table, under TIME and BEST). A race head past an edge (at the
start line the rival's head reaches 2 px past the left, transparent pixels
only) moves alone, by its polygon index, so the bar never shifts. A fit
moves a whole corner, so elements that share a corner move together: an
unrelated small sprite at the frame's corner would move TIME and the rings
with it, a top-right element during a boss would move the gauge with it, and
Twinkle Circuit's LAP badge would jump if its table came later than the badge
(none of this was seen in the audited scenes). The 3DS log names each kind
once per level, only for what the guard moved: a piece cut off that the
classifier does not tag as moved HUD is not in the log. The boss name
(`hud_name=1`) is placed before the fit and does not follow a moved gauge
(no gauge was ever moved). The log line reads
`bottom: the top-right HUD of level 38 would leave the bottom screen ...`;
`hud_split.c` writes a FIT line and, at the end, every kind's placed box per
level (`placed level ...`, `OUTSIDE` if one still leaves). The status badge
and the place name are drawn smaller if a text were ever wider than the
screen. `tests/hudfit_check.c` checks the arithmetic.

**Froggy on Sand Hill's bottom screen (3DS; test key `froggy`, default 1).** The bottom screen shows Froggy's own
model, turning at about 30 turns a minute. `core/game/froggy.c` reads it once at start, before the
read-ahead worker and outside the disc counters (`gd_quiet`), from the player's disc: 7,852 bytes of the main program
`1ST_READ.BIN` at 0x8C5661B0 (`gd_read_file_part`: only the sectors that hold them; the basic Ninja object tree rooted
at 0x8C568028, 15 nodes, 144 points, 200 triangles, every pointer checked to lie in the block) and the PVM
`/SONICAD/BIG_KAERU.PRS` (eight 16-bit twiddled textures), each checked against the FNV-1a of PAL v1.003's bytes
(another disc: off). It bakes the stored pose into one point list (each node's position, rotation XYZ or ZXY in BAMS,
scale), turns the strips into triangles (the strip's sign flips the first winding, degenerate ones dropped) and groups
them by material, opaque first. He turns about the middle of his box (the model's own origin lies in his chest, 29% of
the way from the nose; turning about it swung the long legs far out on one side), on the screen's middle line x 160: his
whole turn covers (79,92)-(241,202), clear of the HUD's corners as Sand Hill places them. Per bottom picture `froggy_transform` turns the
points by the wall clock (`FROG_TURN_MS`), tilts them 18 degrees, projects them with a mild perspective (a real w, so
the textures stay perspective-correct) onto the 240x320 target, lights each point on both sides (ambient 0.42 + 0.78
N.L, one light from the upper left in front) and picks per triangle the side the screen shows; 144
points and 600 corners, 24 KB of vertices. `bottom_c3d.c` draws them with the text program between the clear (the plain
tone `FROG_BG_RGB`, instead of the level's picture, which is then not loaded) and the progress bar and HUD: texture x
colour x 2, a 16-bit depth buffer (150 KB of VRAM, made with the target only when the model loaded) with the test
GREATER, the two blended pieces after the opaque ones without depth writes. While he is shown every top picture redraws
the bottom screen (`botwhy f`); he adds no bottom-only frame of his own (Sand Hill's timer already redrew with every
picture), except that his appearing or going marks the screen dirty, and a dirty screen is drawn alone after
`ALONE_AFTER` presents without a top picture (during the level's load, as the level's picture did). He turns by the wall
clock read at each top picture: he stands still while the game shows no picture and steps more coarsely when it slows.
`frogms` counts the transform and his draw calls, not his share of the pass's one cache flush (his vertices lie before
the caption's in the arena); his whole cost is `botms` with `froggy=1` against `froggy=0`. His look (size, place, tilt,
light, tone, turn time) is a block of named constants in `froggy.h`. The host runner's bottom images (`hud_split.c`,
`SA_BOTTOM_FROGGY=0` off) draw the same vertices in software (`froggy_soft.h`), turning by the emulated clock;
`tests/froggy_check.c` checks the decoder on a model made in the test, the turn's arithmetic, and with the player's disc
image the loader, the hashes, the counts, that his turn is centred and clears the HUD's boxes. Display only: no emulated
memory is read or written.

**Bottom-screen pictures and the stage progress bar (3DS).** Under the HUD
the bottom screen shows a picture for the scene and, in action stages, a
progress bar (`core/game/bottom_info.c`, config `bottom_bg`, `bottom_dim`,
`bottom_progress`; host `SA_BOTTOM_BG=dir`, `SA_BOTTOM_PROGRESS=0`). Both
only read main RAM. The scene: default picture for movies (the vsync hook
in `MOVIE.BIN`), game modes other than 4/5/9 (logos, title, menus) and
unlisted levels; else the level and act at `0x8C7492FA`/`FC`, also while an
event (`0x8C19C030` != -1) plays inside the level. `tools/packaging/mkbottom.py` converts pictures (crop to 4:3, 320x240,
dim 0.6 by default, RGB565 with a 4x4 ordered dither) into `.bg` files that
are the PICA texture itself (512x256, Morton tiles, rows bottom-up: 240 KB
of payload read into the texture with one SD read); names `lvLLaA.bg`,
`lvLL.bg`, `default.bg`, tried in that order (`bottom_c3d.c` lists
`sdmc:/3ds/sarecomp/bottom/` once at start). Two 256 KB texture slots in
linear memory: a loader thread (main core, one priority step above the main
thread; it mostly waits for the card; config `bg_core`
places it, and the apps put it on core 1) fills the slot not drawn while the
old picture stays; a load starts only inside a bottom pass, after
`C3D_FrameBegin`, when no earlier frame can still sample the slot. Level and
cutscene pictures then alternate without reloads. The progress bar: the
player's distance along a route through the act. The route starts at the
character's start position
(the game's per-character tables, e.g. Sonic's at `0x8C19C438`: {s16 level,
s16 act, f32 x, y, z, s32 rot}, level 43 ends it; else the restart record,
which holds the start at level start) and runs through the act's save points
(SET entries whose object-list main is `0x8C064E80`; list `0x8C79A30C`,
entries `0x8C79A318`, count `0x8C79A31C`; ordered by the shortest path, SET
order is not course order) to the goal (the capsule `0x8C062580`, the stage
objects "O BZ", "O KAOSE", "C RELEASE" that release it, Amy's balloon
`0x8C059D60`, or a hand-made exit for acts that end in stage code: Emerald
Coast act 1 (5746, 406, 655)). A goal object more than 2,000 units from every
course object is ignored: Speed Highway act 1's SET list has a capsule at
(174, -19192, 1), far below the highway, which made Sonic's bar stop at 24%.
Between those points the route goes through the act's course objects (rings,
ring lines, dash panels, springs, item boxes, jump panels, hint orbs,
rockets: main functions in the game's own code, the same in every stage; and
enemies, "E " names): the cheapest path where a hop of h units costs h, or
h (h/200)^4 beyond 200, over the objects inside the ellipse
|ax| + |xb| <= 2 |ab| + 1500 of the two points, so it follows the chains of
objects along the course (Emerald Coast act 1: 61 points instead of 6).
Without a known goal the route goes on from the last save point to the course
object farthest along the objects not yet passed (hops up to 1,000 units;
objects within 150 units of the route so far count as passed), and that guessed
end is shown as 95% until the results. Tails' five races use the race's own
path instead (pointers `0x8C1BE9F8` + 8 x race, point counts via `0x8C1BEA20`
+ 8 x race; 249, 256, Sky Deck's in its stage code, 255 and 99 points of
{u32, f32 x, y, z}): the path the game's race indicator measures. Its race
manager task (list 0, main `0x8C07F6D2`, work record +0x08 last index, +0x0C
Tails' index) was seen at run time in the attract demo's Ice Cap race (Tails,
act 3): at frames 21000-24500 the bar is within 0.002 of index / last (e.g.
47/254 = 0.1850 against 0.1843 at 22000). The player (`playertwp[0]` at
`0x8C78C548`, position at +0x20) is placed at the nearest route point among
the route distances from 400 behind to 600 ahead of the last place (a winding
course passes near its later parts), or, farther than 300 units from that
part, up to two save points ahead. The value never goes below the save point
the restart record at `0x8C78C4D0` names, only rises, goes back to where the
game puts the player after a death or a restart, holds through both, shows
the old act complete until the new act's SET list gives its route (or, when
the new list gives none, 20 frames after it arrives; then no bar), and is 1
from the results on (read as `scene.c` reads them: player 1's controller off
with control on in a running level, until the level ends or that controller
is on again; it fills the bar only when the measured place is at 90% of the
route or more, so a ride without the controller, such as Twinkle Park's car,
keeps the measured place). A route build takes 12,000-26,000 hop evaluations in
these acts (a few ms on the 3DS), once per act. The look (a capsule track
with a white outline over a translucent dark inside, a gold fill, save point ticks, a start ring, a
checkered goal flag, a ring-and-disc marker in the character's colour) is
one 256x64 atlas made at start and a list of 1:1 quads both renderers draw
(3DS: one draw with the text program; host: the same blend in
`hud_split.c`, under the HUD via `g_pvr_soft_underlay`). It sits in the
free band x 33-298, y 99-131 between the TIME/rings and gauge elements
(y < 88) and the lives (y >= 160). Measured with `SA_PROGRESS_LOG`
(one-second windows of running play in which the bar does not move, those
in which the player moved more than 100 units meanwhile, and the longest
stall; the straight save point lines of the first version in brackets):

| act (session) | still windows | while moving | longest stall |
|---|---|---|---|
| Emerald Coast act 1 (play3b, Sonic) | 9 of 72 (23) | 6 (17) | 5.3 s at 0.13 (12.1 s at 0.114) |
| Emerald Coast act 2 (play3b, Sonic) | 9 of 83 (7) | 4 (2) | 3.6 s (3.9 s) |
| Speed Highway act 1 (attract demo, Sonic) | 6 of 36 (25) | 6 (23) | 3.6 s (25.8 s at 0.237) |
| Ice Cap act 3 (attract demo, Tails' race) | 19 of 75 (23) | 1 (2) | 9.0 s, Tails nearly still (8.8 s) |
| Windy Valley act 1 (attract demo, E-102) | 2 of 43 (5) | 0 (0) | 2.9 s (3.7 s) |
| Hot Shelter act 1 (attract demo, Amy) | 37 of 59 (33) | 0 (0) | 19.2 s, Amy nearly still (19.2 s) |

The remaining stalls are side loops without course objects (Emerald Coast act
1's beach square after the start, the loop after its second save point) and
places where the player goes back and forth. Emerald Coast act 1's save points
lie at 0.213/0.333/0.572/0.859 of the route, the bar at 0.9986 at the act
change; act 2's at 0.038/0.334/0.617, 0.833 at the death, 0.617 after the
restart, 1 at the goal (frame 26360); Station Square and Chaos 0 show no bar;
replay 10/10 with the bottom images on. Which acts get which route, from the
research survey of the disc's story-act SET files (start, save points, goal
objects): a known goal for Sonic's Emerald Coast 1 (the exit) and 2, Windy
Valley 3, Twinkle Park 2, Speed Highway 3, Red Mountain 2, Sky Deck 3, Ice Cap
3, Final Egg 1 and 3, and Amy's Twinkle Park 2 and Final Egg 1; the race path
for Tails' Windy Valley 3, Speed Highway 1, Sky Deck 1, Ice Cap 3 and
Casinopolis 2; a guessed end for the other acts of Sonic, Amy (Hot Shelter 1)
and E-102 (Casinopolis was not resolved by the survey). The acts that had no
bar before, with neither a save point nor a goal (Sonic's Twinkle Park 1, Ice
Cap 1, Speed Highway 2 and Lost World 3), now have one to the guessed end;
E-102's Emerald Coast, without a start-table entry in the survey, starts at
the restart record. No bar: Knuckles and Big, bosses, fields, mini-games, and
an act whose SET list has no save point, goal or course object (none known).
Limits: only Emerald Coast is checked against a played session, Speed
Highway, Ice Cap, Windy Valley and Hot Shelter against a part of one act each
in the attract demos; the 2,000-unit goal check is seen only in Speed Highway
act 1 (ignored) and Emerald Coast act 2 (kept); a branching course is
followed along one branch (in the Speed Highway demo the route visits a save
point Sonic does not pass, and the bar jumps ahead once he is past the
branch); the guessed end can come early or late.

**The game's own bottom-screen pieces.** The rule: the
bottom screen reuses the game's sprites and fonts, read at run time, never
custom stand-ins for its UI. Still read-only (main RAM, VRAM through the
renderers' texture caches, one disc file at start).
- *Race bar.* `bottom_bar_art` reads `/SONICAD/MILESRACE.PRS` once at start
  (`gd_read_file` inside `gd_quiet`, before the read-ahead worker starts;
  `core/hw/prs.c` is `tools/disc/prs.py` in C), decodes the PVM and untwiddles
  `tailsplay_bg` (16x16 ARGB1555), `tailsplay_sonic`, `tailsplay_tails`
  (64x64 ARGB1555, centres (34, 32) and (32, 32)) and `eggman_casol` (not
  drawn yet) into the bar's 256x64 atlas, as the race display `0x8C081720`
  draws them: the bar stretched 16x to (32,128)-(288,144) with bilinear
  filtering, the head 64x64 centred at (32 + 255 x progress, 120). Sonic and
  Tails get their heads; Amy and E-102 (Knuckles and Big have no bar) their
  life icon from the HUD's texture list (`bottom_bar_marker`, drawn by the
  HUD pass from VRAM). The progress value is unchanged. Without the disc file
  (or one that does not decode) the drawn bar above stays.
- *Field ring counter.* The HUD routine `0x8C08A202` has a branch for levels
  26-34 (the ring icon as sprite `0x8C1BF4F4`: texanim `0x8C1BF4E0`, 64x47
  of `hyoji_head` from v 68, at (16, 49); digits `snum_0`-`9` 16x16 from
  (46, 52)), but in the fields the game keeps its ring section off (s8
  `0x8C752B1F` = -1; 0 in stages; `0x8C752B1D` is -1 during events). On the
  bottom screen `pvr_hud_field_rings` draws what that branch would, from the
  game's textures (texture list `0x8C1BF0E4`: entry +8 -> NJS_TEXMEMLIST, +8
  TSP size bits, +12 the TCW its polygons use; format, size and texanims are
  checked, else nothing is drawn), placed like the stage HUD's top-left
  element ((8, 41), digits from (38, 44)), while the field runs with the HUD
  on and the game's own counter off; at 0 rings the digits pulse red as in a
  stage (1 - sin^2, one pulse per 32 renders). Config `bottom_rings`, host
  `SA_BOTTOM_RINGS=0`.
- *Place name.* With a level's picture (`bottom_scene`, which now also keeps
  the level's picture during its cutscenes: events no longer fall back to
  `default.bg`) the place's name (`bottom_place_name`: no act; one name for
  Egg Carrier, Sky Chase and the Chao Gardens; an adventure
  field's area that the game's own English text names, and only where the area
  is certain from a picture, stands alone instead of the field's name:
  `core/game/place_names.c`, Sewer, City Hall and Hotel in Station Square,
  Station, Angel Island, Jungle and Eggman's base in the Mystic Ruins, Altar in
  the Past, Deck on the Egg Carrier; checked by `tests/run.sh sections`) bottom-left in the game's
  subtitle font: 1-bit 24x24 glyphs at `0x8C152374` (3 bytes a row, LSB
  first, 72 bytes a code), widths at `0x8C154774` (from code 0x20; advance
  width + 3, space 15), built once into a 512x128 A8 atlas when the first
  name is due, only if the 9,216-byte table's CRC-32 is the PAL disc's
  (`7E565528`; else the 3DS system font stands in). Scale 0.625 with
  bilinear filtering, white over five black copies ((1,1) 78%, (1,2) and
  (2,2) 43%, (2,1) and (0,1) 35%), capitals' baseline at y 233 from x 8, one
  line higher when the drawn fps text would come within 6 px (with
  `bottom_fps=0` only a save warning counts, else the full width is free).
  Config `bottom_names`, host `SA_BOTTOM_NAMES=0`.
- *The game's menu picture.* In game modes 0xA and 0xB (the
  title, "Select a memory card", "Select a file", the main menu, the
  character select, Options; `pvr_hud_menus`) the bottom screen shows the
  game's own menu background, drawn again from the top screen's cached
  textures through the bottom HUD pass, with the game's fades and
  cross-fades. The classifier (`pvr_hud.c`, only while `snap.menus`; its
  loop is otherwise unchanged, so levels and fields come out as before) tags
  `PVR_HUD_UNDER` on two-triangle textured flat polygons (opaque or
  translucent list, 0 < 1/w < 1e-3) that are exactly one of the eight tiles
  of the 640x512 layout, with a texture of that size and UV 0..1, grouped in
  sets by list and 1/w (up to 4: a cross-fade has two); only a complete set
  of eight is tagged, and not even that one while another set of the same
  list and 1/w is incomplete (a doubtful frame leaves the bottom black
  rather than mixing two pictures). The title's picture is a rippling mesh:
  `PVR_HUD_MESH` tags the translucent polygons of its eight 256/128 square
  textures (one texture per tile, 8 or more triangles, box within 24 px, UV
  within 0.02), and the bottom gets eight still quads made from them
  (`PvrHudInfo.synth`, the mesh's mean vertex colour, its alpha the highest): no ripple and no flicker. Those
  textures have the logo's soft shadow baked in, so the title's logo goes to
  the bottom screen too, over its shadow (`logo_find`): two-triangle
  translucent textured flat sprites after the mesh's last polygon, 256x256
  textures (exactly two of them), a square box, UV 0..1, 1/w above 1e-3
  (nearer than the menu pictures), each with a partner of the other texture
  beside it on the same rows. They are tagged `PVR_HUD_UNDER` and copied at
  their own place after the eight quads, so after START the bottom follows
  the logo's zoom-out and fade. The copyright row (128x128), the mark above
  the logo (64x64) and "Press Start" (256x32) are left out by their texture
  sizes. When the logo is not found the mesh is not tagged either and the
  title's bottom stays black: never the shadow without its logo (PC runner:
  found in all 236 renders with the mesh over 2,600 fields). `hud_collect`
  (`pvr_c3d.c`) walks the whole draw order only when a picture was found
  (else the plain bounds), takes the tiles at their own place with their RGB
  times `bottom_dim`, and emits the eight quads at the first mesh triangle.
  Handled: a picture batch whose texture slot no longer holds its texture is
  skipped in a bottom-only redraw (`hud_pass_batches`, which compares the
  slot's texture word with both keys the lookup can make, the batch's word
  with and without `TCW_TEXT`, so a paletted picture is drawn); the decode
  counters of the picture's textures (`Tex.gen`) are folded into the HUD
  key, so a new picture under the same texture word redraws the bottom; with
  `hud=top` or `hud=off` the classifier still runs for the picture
  (`j->snap.menus`); `hud_collect` then takes only the picture and the fades
  (`PVR_HUD` polygons only with `j->hud` 2), and the skip flags are returned
  as before: never with `hud=top` (the HUD stays on the top screen), with
  `hud=off` as always (the HUD is drawn nowhere); `rjcheck.c` (host) has the
  same collect. Switch: `bottom_bg` (the Settings row Pictures; the game's
  picture needs no `.bg` file, so On shows it with the next render of a
  menu; `bottom_c3d_bg_can_on` is 0 only when the player has `.bg` files and
  the picture loader did not start at boot, and then those pictures wait for
  the next start); `bottom_c3d_game_bg` turns it off when a `default.bg` is
  in use, which wins in the menus. Not shown behind the Menu (its
  backdrop stays black or `default.bg`). Not seen on the PC: the Trial
  lists, the sound test, the Internet entry; the first SEGA-logo screens
  (mode 1) stay black by design. Host model: `SA_HUD_SPLIT` draws it (dimmed
  by `SA_BOTTOM_DIM`), `SA_BOTTOM_GAME_BG=0` turns it off, and the DUMP
  lines end with `menu-picture tiles N title-quads N`. Cost on the host: HUD
  classify and collect in menus 1.3 to 14.5 us per render (the title's mesh
  pass), gameplay unchanged.

The snapshot holds main RAM only. **VRAM and Holly registers are lost**, so
textures uploaded before the snapshot are black, and `GLOB_TILE_CLIP` gets a
640x480 default in `hw_reset_defaults`.

## Progress-bar routes: rides, karts and the casino

A console photo of Twinkle Park act 1 showed the bar full right after the start hall. Fixes in
`core/game/bottom_info.c`:

- **Twinkle Park act 1** is a kart ride with no common course objects on its track; its route was 6 points down the
  hall. The stage-code objects along the track now count as course objects ("O DASH PANEL 4 CART", "O JUMP PANEL 4
  CART", "O METEORITE n"), and "O CART STOPPER" is the goal: 135 points, 45,849 units.
- **Rides:** an act whose start lies on a path of the game's path lists (`0x8C1BDE64`, laid out like SADX's
  PathDataPtrs and LoopHead) follows that path first, then its course. Twinkle Park act 2 starts on the roller coaster;
  Emerald Coast act 2 has a path at its start too (on play3b its bar is within 0.005 of the old one).
- **Sonic's Ice Cap act 3** (the snowboard) uses Tails' race path there (255 points); its own route was 2 points.
- SET entries at exactly 0,0,0 are skipped (one became the guessed end in Ice Cap act 1 and Lost World act 3), and a
  route shorter than 1,000 units gives no bar (real routes are 1,600 units and more).
- **Sonic's Casinopolis** (every act) shows his rings toward the vault: (bank + rings in hand) / 400. The vault opens at
  400 banked rings ("O KINWALL" and "O KIN" compare the bank with 400, signed `cmp/ge`); the bank is an s32 at
  `0x8CAF3490` (the stage's data), filled when Sonic stands on the vault switch. Rings carry across acts, so pinball
  rings count; a death empties the hand and keeps the bank; the bank is zeroed when Casinopolis loads from the field.
- Still weak but not wrong: many guessed ends, and course objects far from the route in Speed Highway acts 1 and 3, Sky
  Deck act 2, Casinopolis act 2 (Tails' race) and Amy's Twinkle Park act 2.

## The bottom screen's redraw rule (config `bottom_redraw`)

With `bottom_redraw=0` the bottom target is redrawn with every top picture while a HUD is shown (about 0.35 ms of core
0 per bottom frame, 19 a second in gameplay). Otherwise `pvr_c3d.c` `hud_collect` hashes what the bottom pass will draw: `hud_key`
(every HUD vertex with its state, the boss name, and the shown lives, minutes, seconds and rings from `PvrHudSnap.vars`,
read at STARTRENDER) and `hud_key_tex` (the batches' textures and the vertices' UVs only). `bottom_c3d_wants_frame`
redraws at once when `hud_key` changes, when the HUD appears or vanishes, and when the text or a menu is dirty; when
only `hud_key_tex` changed (the timer's hundredths: game variables `SA_V_TIME_MIN/SEC/FRAMES` = `0x8C752B21/22/23`,
bytes of the timer routine `0x8C08A664`) at most every N-th top picture, right after a real change at once; nothing
otherwise. A held-back change is drawn alone after `ALONE_AFTER` presents when no top frame comes. `bottom_redraw`
defaults to 3 (0: the old rule; 1: exact redraw on change). The `screen:` log line ends with `botwhy d.. k.. t.. f.. skip.. frogms ..`
(bottom frames drawn for dirty state, a real change, textures only, Froggy turning, and top pictures that skipped
the bottom; then Froggy's CPU milliseconds a second, a part of `botms`).
`shot_bottom=1` also writes `shots/fNNNNNN_b.bmp`, the bottom target's picture, with each hardware-test shot.

## Text windows (config `text_filter`, default 1)

The game draws each subtitle line and each hint window as **one** flat quad of a 512x64 (hint windows: other sizes)
scan-order ARGB1555 picture of the text, one texel per Dreamcast pixel, asked for with point sampling. On the 400x240
top screen with SSAA off the scale is 0.625 x 0.5, so point sampling skips whole texel rows and columns and the letters
break up ("c" becomes "o"). `pvr_c3d.c` (`text_cand`, `text_quad`, `text_fringe`) recognises the quad in two steps: the
polygon's header on the emulation thread (translucent, textured, PCW `0x828C000A`, TCW format 0 scan order, TSP point
sampling; under `ta_defer` the vertices are not decoded yet), and its geometry in the render job (two triangles forming
a screen-aligned rectangle at 1/w 0.8333, exactly the texture's size, UV 0..1). The texture is then decoded under a
separate cache key (TCW bit 24) with every fully transparent texel given the ink's colour (alpha kept 0), and the batch
is drawn with bilinear filtering (a copy of the batch's TSP with the filter bits set; the polygon itself is not
changed). Bilinear filtering blends colour and alpha separately, so transparent black next to ink would darken the edge;
with the ink's colour in the transparent texels the edge fades in coverage only. Everything else, and a polygon that has
the header but not the geometry, is drawn as before.

- Cost (estimates): about 0.2 ms of CPU once per new line (32,768 texels), about 0.1 ms of GPU while a window is shown.
  Display only: the 5,600-field gate is unchanged.
- Azahar, the fast play3b replay: the pictures with `text_filter` 0 and 1 differ only inside the text window (all 45
  shots byte-equal everywhere else, hash checks equal); the replay's 1,618 text-window frames were all recognised, with
  no near-miss. No hint window occurs in it, so the hint windows' sizes are unconfirmed: a window that does not fit the
  signature stays as before. Under `GPU_LINEAR` the PICA200's RGBA5551 texture gives intermediate alpha on Azahar (the
  text edges fade); the console's picture was not checked separately.
- The hardware-test log's `text:` lines (one per change of the frame's window count, the first 60) and the `rjob:`
  line's `text N quads M miss in K frames` show what was recognised.

## Mip levels (config `mips`, default 1)

With SSAA off the picture looked noisy on the console, mostly from texture shimmer: sampling only the top level
of every texture, while most of the game's textures carry a Dreamcast mip chain, and at 400x240 nearly every surface is
shrunk.

- **What it does.** A mip-mapped texture (TCW bit 31; twiddled, VQ or palette) of size w gets `maxLevel` log2(w) - 3
  (`C3D_TexInitWithParams`), and every level of 8x8 and up is decoded into its place (`pvr_c3d.c` `tex_levels`; the
  16-bit formats through `pvr_tex_decode_pica16_lv`, the others through `pvr_tex_decode_lv`). Level L of a 2^k texture
  is the PVR's level of size 2^(k-L), at the base address + `k_mip_other[k-L]` texels (x 2 bytes for the 16-bit formats)
  or, for VQ, + the 2 KB codebook + `k_mip_vq[k-L]` index bytes (`pvr_tex.c` `tex_info_lv`; the same offsets as
  Flycast's `OtherMipPoint`/`VQMipPoint`, credited in the code and in `THIRD_PARTY_NOTICES.md`). The levels below 8x8
  are left out: the PICA200's smallest level is 8x8. `mips=0` gives the top level only.
- **Filters.** The PVR's point and bilinear modes pick one level per pixel: mip filter NEAREST (`tex_mip_filter`, as
  Flycast's `GL_LINEAR_MIPMAP_NEAREST`). Its trilinear modes (TSP filter 2, 3) would get LINEAR; the game does not use
  them.
- **D adjust** (TSP bits 8-11) becomes the LOD bias (`tex_lod`, `k_dadj_bias`): the value n scales the PVR's
  level-selection D in steps of 0.25 (4 = 1.00, normal; KallistiOS `dc/pvr.h` `PVR_MIPBIAS_0_25` .. `PVR_MIPBIAS_3_75`),
  so the app uses bias = log2(n / 4) (n = 3: -0.415 levels, 15: +1.91). Not verified on hardware; Flycast uses a
  rougher table. In the game it hardly matters (next item).
- **What the game uses** (host `SA_TEXSTATS=1`, the `mipuse:` lines, the play3b replay, 31,835 fields): 86.4 M textured
  triangles, 91.2% of them on mip-mapped textures, all of those bilinear; no trilinear pass and no super-sample bit (TSP
  bit 12); D adjust 4 on 99.96% of the mip-mapped triangles; no textured punch-through polygon. The mip-mapped decodes
  are 565 VQ, 565 twiddled, 4444 VQ, 4444 twiddled and a few 1555: 5.77 M top-level texels.
- **Cost.** About a third more memory and decode work for the mip-mapped textures. Azahar, fast hardware test, the fast
  play3b replay to field 21,060, `mips=1` against `mips=0` (CPU side only: Azahar's GPU timing is not the console's):
  work 568.0 against 568.2 s, every category within 0.2%; the lowest free linear memory 21,973 against 23,741 KB.
- **Change detection.** The lower levels sit before the top level, so a texture's byte range (`pvr_tex_range`,
  `pvr_tex_hash`, the page signatures) starts at the base address for every texture (`TexInfo.start`).
- **Checks.** `tests/tex16_check.c` compares every level of 8x8 and up of every 16-bit kind and size with the generic
  path and with an independent reference written from the PVR layout, and checks `pvr_tex_range` and
  `pvr_tex_mip_levels`; `tests/texpg_check.c` shows no difference. The gates are unchanged (display only).
- **Pictures** (Azahar, in-app shots of the same fields): the sparkle on far sand, water, rock and the walkway floor is
  gone; near sand and the cutscene close-ups are unchanged. A pixel-noise measure (mean absolute Laplacian) of the whole
  picture fell from 33.8 to 16.2 and from 45.1 to 19.2 at two gameplay fields. Distant surfaces are softer than on a
  640x480 TV (the level is chosen for 400x240 pixels).
- The GPU A/B knob `nomip` ([gpu-ab.md](gpu-ab.md)) binds every texture with `maxLevel` 0 in its B windows, to measure
  the GPU time the levels save on a console.

## Flat pictures (config `mipflat`, default 1)

The item box's pickup picture (a 64x64 mip-mapped ARGB4444 texture the game draws as a flat 64x64-pixel quad, one
texel per Dreamcast pixel) was soft on the console and very blurry while it shrank: at 400x240 the GPU measures two
texels per pixel and takes level 1 (level 2 while it shrinks), and the game's own lower levels of these pictures are
poor. The Dreamcast takes level 0 for it at 640x480.

- **Rule** (`pvr_c3d.c` `poly_pic`, `poly_vtx`, `pic_flat_lod`): a translucent, textured polygon with a mip-mapped
  texture (TCW bit 31) whose vertices all have one 1/w gets an extra LOD bias of -log2(max(frame width / target width,
  frame height / target height)) in the PICA's 1/256 level (`Batch.flat_lod`, added in `tex_lod`): -256 at 400x240
  and at 4:3's 320x240, 0 with SSAA (480x800). The GPU then chooses the Dreamcast's level for it. Every other polygon
  keeps the GPU's own choice, so perspective surfaces (the far ground the mip levels calmed) are unchanged.
- **Which polygons.** One depth on every vertex is what a 2D picture has (the pickup picture, the HUD on the top
  screen with `hud=top`, menu pictures that carry levels), and also what a screen-facing sprite in the 3D world has
  (particles, sparkles). The two cannot be told apart by their geometry or list, and the sprites take the Dreamcast's
  level too: a flat polygon has one texel footprint over its whole area, so it cannot crawl the way a receding floor
  does; at most a small distant sprite is sampled a little coarser than at 640x480. Only the translucent list is
  looked at: the game draws its 2D pictures and sprites there (PC replays of the item-box and the Mystic Ruins
  recordings: 4,905 of 4,909 and 4,449 of 4,449 flat mip-mapped batches), and leaving out the opaque world halves
  the polygons tested. HUD copies on the bottom screen (`hud=bottom`) keep their own batches without the bias (almost
  none of their pictures has levels).
- **What it reaches** (`SA_RJ_PICLIST=1`: the host check lists each flat batch's texture against its size on the
  screen). In both recordings: the pickup pictures and, in the opening cutscene, one 16x16 glow sprite (the street
  lamps' halos and a glow beside a policeman, 10 to 94 frame pixels wide, at most 1.7 texels a pixel); nothing in
  Mystic Ruins, and none of the 7,365 HUD polygons of the Emerald Coast run has a mip-mapped texture, so `hud=top`
  changes nothing there. In Azahar the glows differ in 51 of 164 cutscene shots by at most 14 levels (a slightly
  brighter halo) and are as steady from picture to picture as before. Batches: 2,218,686 against 2,218,680 without
  the rule (item-box recording), 2,257,900 both (Mystic Ruins).
- **The job's rule.** The bias is set at each post from the target the frame is drawn into (`RjJob.flat_lod`); the
  job never reads the configuration. The batch merge, `batch_eq` (verify mode) and `tex_bind_key` include it, and the
  host check `rjcheck.c` ports the rule (`SA_RJ_FLAT_LOD`, default -256): inline and deferred builds equal on both
  recordings.
- **Cost.** At a polygon start the header test (a few bit tests); a qualifying polygon is judged once per render
  (`RjTarget.pic_memo`), first by the triangle the sorted order is at (a 3D polygon ends there), and only one that
  passes is searched for and scanned whole. Item-box recording: about 270 tests and 2.5 full scans per render. The
  index and batch loop at the median on the PC (host check, a busy PC): item-box 12.4 against 11.7 microseconds per
  render without the rule; Mystic Ruins with `tcut` too, 16.1 and 16.5 against 14.6 and 14.3. The
  hardware test's `rjob: ... pic` line counts the batches, tests and scans.
- **Seen** (Azahar, hardware test, a recording of an item-box pickup, SSAA off): the resting pickup picture and its
  shrink down to 45 Dreamcast pixels are the same pixels as with `mips=0` (level 0), from there level 1 (the
  Dreamcast's choice); every picture before a pickup is identical to one drawn without the rule, and with `mipflat=0`
  all 313 shots are identical to those drawn without it.

## Cut-out cards (`tcut`, default 1)

The leaves of the Mystic Ruins trees are crossed see-through cards in the translucent list (VQ, mip-mapped ARGB1555
textures, SRC_ALPHA / INV_SRC_ALPHA, opaque vertex alpha), each card with its own flat shade. The order is per
triangle; where cards cut each other the Dreamcast resolves them per pixel. With `tcut=1` such a polygon
(`poly_cut_hdr`: translucent, textured, those blend factors, TCW pixel format 0, texture alpha used, shading not
decal-alpha, and, with Use Alpha on, every vertex alpha 0xFF; the game's text pictures are left out: the text
windows' PCW and scan-order picture format whatever the filter, so the intro's bilinear story-text pages too) is drawn
twice in its sorted place (`Batch.cut`, `batch_gpu_state`, `cut_soft`): first with the alpha test GEQUAL 0x80 and
depth writes, blended, then the same triangles with the alpha test LESS 0x80, blended, without depth writes. The first
pass resolves the cards' cores by depth; the second draws what the first leaves out (a card's soft edge, and the
filtered alpha between a distant card's leaves) as every translucent polygon is drawn, dimming what lies behind.

`tcut=2` draws the cut-outs in one pass; on a New 3DS that shows single bright pixels where a card's alpha is below
0x80: on the Mystic Ruins rock walls they came and went as the camera moved: where every card at a pixel samples less than half
alpha, the pixel kept the wall behind undimmed (a hole in the foliage), and where a front card is less than half
covered its dimming was lost. The leaf texture is not at fault: its transparent texels hold the leaves' own dark green
in every level (luminance 31-42 against 40 for the leaves), so filtering brings in no foreign colour. On the PC model
at the 3DS's size (per-pixel level choice, bilinear, each run of sorted cut-out triangles with equal state drawn in two
passes as the batches are), against the per-pixel order: while the camera turns by the waterfall, single bright pixels
the reference has not, a picture: `tcut=0` 7.4, `tcut=2` 28.8, `tcut=1` 6.1; mean error 0.53, 0.13, 0.04 levels;
standing by the waterfall 3.7, 3.0, 0; at the Station Square hotel windows 0, 2.5, 0. So `tcut=1` (the default, the
blended second pass for the soft edges; measured on the PC model only: about 6 stray pixels a picture in a turn) is
back at `tcut=0`'s count, not at zero. Of the 617 bright pixels `tcut=1` leaves in the 77 renders of that turn, 467 are
a thin core
(alpha 0x80-0xFE) in front of a card's core that the sort puts after it: the later core fails the depth test, and the
sky shows through the thin one where the Dreamcast would have dimmed it with both (crowns against the sky). 128 are
as `tcut=0` draws them (106 with the same value as `tcut=0`); 15 are soft parts behind an earlier core, 6 soft parts
refused by a later core of their own batch, and 1 a see-through wall polygon refused by a leaf core in front of it,
drawn earlier. Under the trees the crowns' block flicker against the reference stays 0 with the second pass
(`tcut=0`: 0.61 a picture walking, 3.11 turning) and the mean error falls from 0.18 (`tcut=2`) to 0.05.

Cost: the second pass rasterises every fragment of the cut-out triangles again, not only the ones it keeps (on the PC
model by the waterfall about 19,200 fragments of 96,000 pixels a render, 140-200 cut-out triangles of about
1,000-1,200 translucent ones); no extra CPU work per polygon, two register writes and a draw command (34 words) a
cut-out batch. On a New 3DS the one-pass drawing (`tcut=2`) was within the noise of `tcut=0` (work fps 40.8/40.9 in
the first second after the same arrival at the same place); the second pass is not measured on a console yet
([../ROADMAP.md](../ROADMAP.md)). `tcut=0` draws the cards as the game's other see-through polygons: no polygon is tested for the cut-out rule and no batch is a cut-out.
What stays different from `tcut=0` everywhere the rule applies is the depth the cores write: a see-through polygon
drawn later that lies just behind a core (a shadow or decal on a see-through grating, for example) is refused there.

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
roughly doubles the GPU time of busy scenes ([gpu-ab.md](gpu-ab.md)). The render build runs on core 2
([fast-apps.md](fast-apps.md), "Render job").

Table fog is computed per vertex from a per-frame table (`fog_vis`), because the PICA's fog unit is indexed by a depth
linear in 1/w and put all far scenery in one entry. The offset colour goes in as a brightness.

Missing: modifier volumes (shadows), vertex fog, user tile clips, render-to-texture, bump maps, mip levels below 8x8.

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
at the Dreamcast's pixel size (config `hud`). The boss gauge and Tails' race display are recognised by their exact
sprites and moved whole; `hud_name=1` shows the boss's name. A fit pass (`pvr_hud_fit_box`, `tests/hudfit_check.c`) keeps
every element inside the screen. The host model `hud_split.c` (`SA_HUD_SPLIT`) draws both screens and reports problems.

The rest of the bottom screen uses the game's own assets and only reads RAM: per-scene pictures (`bottom_bg`, `.bg`
files from `tools/packaging/mkbottom.py`, or the game's own menu picture in the menus), the progress bar
(`bottom_progress`, `source/core/game/bottom_info.c`: distance along a route through the act's course, or the race
path), the field ring counter (`bottom_rings`), the place name (`bottom_names`) and Froggy on Sand Hill
and in Big's stages as Big (`core/game/froggy.c`, read from the disc behind hash checks; in Big's stages over the
picture, redrawn only when his pose changes, 12 times a second). `bottom_redraw` (default 3) redraws on change.

## Text windows

Config `text_filter`, default 1. Each subtitle line and hint window is one flat quad of a picture of the text, sampled
by point, and at 400x240 point sampling drops whole rows of the letters. `pvr_c3d.c` (`text_cand`, `text_quad`,
`text_fringe`) recognises the quad by header and geometry, decodes the texture under its own cache key with every
transparent texel given the ink's colour, and draws it bilinear. Anything else is drawn as before.

## Mip levels

Config `mips`, default 1. Most textures carry a Dreamcast mip chain, and at 400x240 nearly every surface is shrunk, so
sampling only the top level shimmered. A mip-mapped texture gets every level of 8x8 and up (`tex_levels`), at the
offsets of Flycast's tables (credited in the code and `THIRD_PARTY_NOTICES.md`). Mip filter NEAREST; D adjust becomes a
LOD bias of log2(n / 4), unverified on hardware. `tests/tex16_check.c` checks every level.

## Flat pictures

Config `mipflat`, default 1. A translucent mip-mapped polygon with one depth on every vertex, such as the item box's
pickup picture, gets a LOD bias (`pic_flat_lod`) so the GPU picks the level the Dreamcast picks at 640x480. Screen-facing
sprites get it too, harmlessly: a flat polygon cannot crawl like a receding floor.

## Cut-out cards

Config `tcut`, default 1. Tree leaves are crossed see-through cards the Dreamcast resolves per pixel. With `tcut=1` such
a polygon (`poly_cut_hdr`) is drawn twice in its place: its cores (alpha 0x80 and up) with depth writes, then the rest
blended without. `tcut=2` is one pass and leaves bright pixels where every card is under half alpha; `tcut=0` draws them
as ordinary translucent polygons. A few bright pixels remain where a thin core sorts after a card's core.

# GPU A/B knobs (config `gpu_ab=1`)

The PICA200 is the second limit on the console's speed: with the 2x2 supersampling the GPU alone needs more than
33.4 ms on 74% of Emerald Coast act 1 frames. Which GPU changes are worth building cannot be told from the logs
(`gpu_us` against the index count has R2 0.54). The GPU A/B knobs measure them on the console, in one run, by flipping
one render-only switch at a time inside a replay and logging the GPU time of the frames drawn under it. The same run
also sizes SSAA off.

- Code: `source/platform/3ds/pvr_c3d.c` (`PVR_GPU_AB` block: `ab_init`, `ab_begin_frame`, `ab_sample`,
  `draw_batches_raw_ab`). Compiled only in the hardware test with the GPU vertex path and raw commands (the default);
  the play app carries none of it, and `gpu_ab=1` there logs `c3d: gpu_ab ignored`.
- Reader: `tools/reports/gpuab.py` (per-knob table from `log.txt`, optionally cross-checked with `frames.csv`).
- Needs the console: Azahar's GPU timings are not the console's. On Azahar a run proves only that the windows switch
  and log.
- The apps have `ssaa 0` by default. The knob `ssaa_off` needs the 480x800 top target to compare with (`ab_init`
  creates its 240x400 target only `if (g_ssaa)`); with `ssaa=0` it is listed as unavailable in the `c3d: gpu_ab on: ...`
  line, the sequence has 15 knobs (46 windows per scene), and the order below shifts by one. `ssaa=1` brings back the
  16 knobs.

## Running it

The hardware test (`./build.sh --hwtest`) and a `replay.txt`. The scenes in `k_ab_scene` are the fields of the play3b
recording, which is not published: with a recording of your own, edit the table to fields of your recording ("Limits"
below). Put the two lines

```
gpu_ab=1
probe=1
```

in a run file (for example `runB.txt`, chosen with B at the run selector, which reads it after `test_config.txt`, else
`config.txt`; [../CONSOLE_TESTING.md](../CONSOLE_TESTING.md), "The run selector") or in `test_config.txt` itself.
`probe=1` adds the CPU probes (core 3, scheduler, flush SVC against IPC, PLD, loads, branches, float compares); their
`probe:` lines go to `boot.txt`. Nothing else changes: the emulation, its timing and the replay's hash checks do not
depend on how a picture is drawn. The pictures inside the knob windows are wrong on purpose (below); this is a test
run, not play. The run must reach the end of the last scene (field 21204 in play3b, the end of Emerald Coast act 1);
`stop_at=21300` is right. Add `ssaa=1` to get the `ssaa_off` knob.

## When the knobs are on

`k_ab_scene` in `pvr_c3d.c` lists the scenes (fields of the play3b replay, `build/trace/play3_scenes.txt`):

| scene | fields | renders (about) |
|---|---|---|
| `ssn` Station Square night cutscene | 2605-5423 | 1,400 at 30 pictures a second |
| `ec1` Emerald Coast act 1 | 16837-21204 | 2,184 |

Outside them no knob is on and nothing is logged. In a scene the renders (top frames drawn from a render; the VRAM
framebuffer view and the bottom-only frames do not count) are cut into windows of 40. The order is `A B B A B B A ...`:
window 0 is A (no knob), then for knob k the windows `1+3k` and `2+3k` are B (the knob on) and `3+3k` is A again. Every
knob's two B windows have an A window on each side, so a slow drift of the scene's cost cancels (a scene that gets 2%
busier per window moves both A windows alike). One knob costs 3 windows = 120 renders; 17 knobs and the first A are 52
windows = 2,080 renders: all of them fit in `ec1` (about 2,184), the first 11 knobs fit in `ssn` (a console run logged
35 windows there). With `ssaa=0` `ssaa_off` is not available (no 480x800 target to switch away from), so 16 knobs run
(49 windows) and the 11 that fit in `ssn` go up to `nearest`; with SSAA on they go up to `tex8`. The order below is the
test order, the most useful first. A scene entered again starts the sequence again; once it is complete the rest of the
scene is drawn normally (`gpu: ab scene ec1 sequence complete`).

## The knobs

All are applied when the frame's commands are written (`draw_frame_gpu`, `draw_batches_raw_ab`, the clear, the target).
The last column says what each number bounds.

| knob | what it does | on screen | what the number bounds |
|---|---|---|---|
| `nomip` | every texture bound with maxLevel 0 (the LOD word's level field), so only the top level is sampled; the textures and their memory stay as they are. Only with config `mips=1` (the default) | distant sand, water and walls sparkle again | what the game's own mip levels give: B - A is the GPU time they save (or cost), B/A < 1 means the mips cost time. The first knob, so it is measured in both scenes |
| `ssaa_off` | the frame is drawn into a 240x400 target (created at init, 768 KB of VRAM) and shown with the plain transfer | softer: no 2x2 averaging, thin strokes (subtitles) rougher | what SSAA off or an adaptive SSAA gives |
| `fog_off` | TexEnv stage 2 (table fog) neutral; unit 1 still bound | no distance fog | the whole fog stage; an exact form (skip when the table is clear, per batch) can win part of it |
| `ofs_off` | TexEnv stage 1 (offset colour) neutral | no specular highlights | the offset stage |
| `ramp_off` | both stages neutral and texture unit 1 disabled (raw write of `GPUREG_TEXUNIT_CONFIG`, only unit 0 on) | no fog, no highlights | the ramp as a whole; `ramp_off` against `fog_off` + `ofs_off` is the cost of the unit itself |
| `bottom_off` | no bottom-screen pass in the frame (no second target in the frame: its clear, command list and transfer are gone) | bottom screen frozen; the HUD is missing there | what drawing the bottom screen only on change could save |
| `clear_all` | colour and depth clear (the default clears colour only) | none | what the default's colour-only clear saves (B is slower than A) |
| `clear_none` | no clear (the background quad still rewrites colour and depth) | none expected (4:3 bars would keep their last content) | the whole clear |
| `opaque_only` | translucent batches not drawn | translucent layers (water, shadows, effects) missing | the translucent share of the frame |
| `trans_only` | opaque and cut-out batches not drawn | everything opaque missing | the opaque share (the overdraw an early depth pass could save) |
| `tex8` | every texture replaced by one 8x8 texture (always cached) | flat grey objects | an upper bound of texture fetch and texture-cache cost: textures in VRAM or mip levels cannot give more |
| `nearest` | bilinear filtering forced to nearest | blocky textures | the filtering cost (a mip chain mostly helps minified textures; this is the other half) |
| `nth2` | every second batch not drawn | half the objects missing | cost per draw against cost per fragment: with `opaque_only`/`trans_only` it separates the two |
| `empty` | only the background quad | black picture | the fixed cost of a frame (clear, quad, bottom pass, transfers): what no draw-side change can remove |
| `restate` | depth, alpha, blend and TexEnv state written again before every batch | none | cost of the state writes: (B-A) / (batches x 5 writes) = cost of one state change |
| `retex` | texture bind and texture-cache clear written again before every batch | none | cost of a bind with its cache clear; clearing the cache once per list saves the share of binds it avoids |
| `nocacheclr` | the texture cache is never cleared at a bind | stale texels may show | an upper bound of clearing the cache once per list |

Not toggleable at run time, and why: a depth target D24 without stencil needs a second 480x800 target of 2.65 MB, and
the VRAM left (2.8 MB) holds either it or the 240x400 target of `ssaa_off`, not both; D24 is a build-time probe and
`nocacheclr`/`clear_*` size the same area. The mip levels have the knob `nomip`; `tex8` and `nearest` bound them. A
reorder of opaque polygons cannot be switched per window; `nth2`, `restate`, `opaque_only` and `trans_only` size what it
could and could not win.

## What the log shows

At init (`boot.txt`, `log.txt`):

```
c3d: gpu_ab on: 16 knobs, windows of 40 renders in ssn fields 2605-5423 ec1 fields 16837-21204; unavailable: none (240x400 target ok, vram free 2076K)
```

(`unavailable` lists knobs that could not be set up, for example `ssaa_off` when `ssaa=0` or the VRAM is short.) Per
scene:

```
gpu: ab scene ec1 begin field 16837 (hw frame 16838): 16 knobs, 49 windows of 40 renders
```

and one line per finished window (the GPU time of a frame is known when the next frame begins, so a line comes one
frame after the window's last render; a window cut short by the end of its scene is logged with n below 40 when the next
window starts, or at exit, and `gpuab.py` leaves out windows under 20 frames):

```
gpu: ab win 2005 scene ec1 w 4 role B knob fog_off n 40 gpu_ms 1821.30 mean 45.533 med 44.901 p90 58.100 max 61.200 idx 779104 bat 25760 field 17021-17233
```

`win` = (scene number + 1) x 1000 + window index + 1 (ssn 1xxx, ec1 2xxx); `w` the window index; `role` A or B; `n` the
frames summed; `gpu_ms` their GPU time summed (`C3D_GetDrawingTime`, whole frames: top and bottom pass); `idx`, `bat`
the sums of their index and batch counts (what the render held, not what a knob drew); `field` the first and last field
they were drawn in. The knob state of the frame being built is also available as `pvr_c3d_ab_state()`
(`ab:ec1:w4:B:fog_off`, `ab:-` between windows, `ab:off`, `ab:n/a` in a build without the table): `main.c` appends it to
the end of its per-second `gpu: frame ...` line.

`gpu: flush ...` lines (every 600 presents, any hardware-test run, unrelated to `gpu_ab`) show the cost of the cache
flushes on the emulation thread: calls, total ms and the average per call, with the method (`svc` or `ipc`).

## Reading it

```
python -I tools/reports/gpuab.py "<run folder or log.txt>" [--scene ec1] [--csv out.csv] [--frames frames.csv] [--min-n 20]
```

(`--frames` names the `frames.csv` when it is not next to the log, `--min-n` is the smallest window kept, default 20
frames.) It prints, per scene and knob: A ms (the A windows on both sides, pooled), B ms, B-A, B/A, the same per 1000
indices (`norm`: a scene that changed under the windows does not look like an effect), and the drift between the two A
windows (the row's noise: a B-A below it says nothing). With `frames.csv` beside the log it adds a cross-check column
(the mean `gpu_us` of the flagged rows in the window's field range, blurred by a frame or two at the edges).
`--selftest` runs the reader on a made-up run.

How the numbers become decisions (the thresholds used):

- `ssaa_off` B/A is the SSAA question: 0.3 means the GPU time of a frame falls by 70%. Compare with the 33.4 ms line.
- An exact GPU change is worth building when its upper-bound knob gives at least about 3% of the GPU time of the scene
  and the exact form can win most of it (`fog_off`/`ofs_off`/`ramp_off` for the fog and offset stages; `tex8` for
  textures in VRAM and mip levels; `clear_all`, `bottom_off` and `empty` for the clears and the bottom pass; `retex` and
  `nocacheclr` for the texture cache; `restate`, `nth2` and the opaque/translucent split for a reorder). If all of them
  together stay under 1.2x of the GPU time of Emerald Coast act 1, no CPU-side change can bring that scene to full speed.
- Windows are 40 renders (2.5 s of gameplay at 16 renders a second): a B-A that does not repeat between the two B
  windows (compare `B1`, `B2` in the log) is noise.

## What one console run showed

On a New 3DS, with SSAA on (so the top target was 480x800), measured in October 2026. The figures are GPU ms per frame
in Emerald Coast act 1 (`ec1`). The window columns are the **median** of each window, read by hand from the `med` field
of the `gpu: ab win` lines: "A" is the A window before and the one after the knob's two B windows, "B1" and "B2" the two
B windows. The column "B/A by `tools/reports/gpuab.py`" is the tool's own reading (pooled means of all frames of the A
and B windows); it is the one quoted elsewhere (33 -> 14 ms for `tex8`, 45 -> 26 ms for `ssaa_off`). The two B/A
columns agree to within 0.15; they differ where one window has a few very slow frames (a mean follows them, a median
does not). The scene's cost drifts a lot from window to window (52 to 30 ms between neighbours in places), so a row
counts only where the two A windows agree within about 15%, and a B/A within about 10% of 1 is noise.

| knob | A before / after (median) | B1 / B2 (median) | B/A of the medians | B/A by `gpuab.py` | A windows agree |
|---|---|---|---|---|---|
| `ssaa_off` | 45.9 / 45.5 | 22.5 / 26.8 | 0.54 | 0.534 | yes |
| `fog_off` | 45.5 / 50.8 | 46.4 / 55.4 | 1.06 | 1.055 | yes |
| `ofs_off` | 50.8 / 52.5 | 39.6 / 40.8 | 0.78 | 0.817 | yes |
| `ramp_off` | 52.5 / 29.9 | 54.8 / 42.7 | 1.18 | 1.214 | no |
| `bottom_off` | 29.9 / 28.2 | 34.3 / 29.6 | 1.10 | 1.115 | yes |
| `clear_all` | 28.2 / 49.5 | 43.3 / 41.7 | 1.09 | 1.093 | no |
| `clear_none` | 49.5 / 40.5 | 42.6 / 26.6 | 0.77 | 0.815 | no |
| `opaque_only` | 40.5 / 28.7 | 39.0 / 20.2 | 0.86 | 0.926 | no |
| `trans_only` | 28.7 / 32.3 | 13.5 / 14.6 | 0.46 | 0.459 | yes |
| `tex8` | 32.3 / 35.7 | 13.8 / 14.7 | 0.42 | 0.430 | yes |
| `nearest` | 35.7 / 29.6 | 28.1 / 26.8 | 0.84 | 0.851 | no (17% apart) |
| `nth2` | 29.6 / 52.1 | 21.1 / 25.5 | 0.57 | 0.537 | no |
| `empty` | 52.1 / 39.2 | 4.4 / 4.4 | 0.10 | 0.097 | no (B is far below any A) |
| `restate` | 39.2 / 41.3 | 42.9 / 45.6 | 1.10 | 0.955 | yes |
| `retex` | 41.3 / 39.7 | 32.0 / 40.5 | 0.89 | 0.890 | yes (but B1 and B2 differ by 24%) |
| `nocacheclr` | 39.7 / 67.3 | 41.5 / 62.8 | 0.97 | 0.919 | no |

What is clear:
- **SSAA off** takes an act 1 frame from about 46 ms to about 25 ms (B/A 0.53; `gpuab.py`: 46.2 and 24.7 ms). In the
  Station Square night cutscene it was about 26 ms against 39-51 ms (the A windows are far apart; `gpuab.py`: 45.1 and
  26.0 ms). With SSAA off both scenes are below the 33.4 ms that a game frame (two fields) has at full speed; with it on
  they are above. This is why the apps default to `ssaa=0`.
- **Texture fetch is the biggest single cost.** With every texture replaced by one 8x8 texture the frame took about 14
  ms against about 33-34 (B/A 0.42-0.43). That is the upper bound for textures in VRAM and for mip levels.
- **The opaque layers are about half of a frame:** with only the translucent batches drawn (`trans_only`) it took 14 ms
  against about 30.
- **An empty frame costs 4.4 ms** (the background quad, the clear, the bottom pass and the transfers): the fixed cost
  that no draw-side change can remove.
- The offset-colour stage (`ofs_off`) shows 0.78 (medians) or 0.82 (`gpuab.py`) with agreeing A windows; the fog stage
  (`fog_off`) shows nothing.
- Everything else (state writes `restate`, binds `retex`, the bottom pass, the clears) is inside the noise or has A
  windows that disagree. The full table with the drift column is what `tools/reports/gpuab.py` prints for the run
  folder.

## Limits

- The scenes are the play3b replay's fields (`k_ab_scene`); another recording needs the table edited.
- A knob changes the picture inside its windows, and `nocacheclr` can show stale texels for a frame or two; the
  screenshots (`shot_ranges`) in those windows show it. The emulation is not affected (the replay stays in step).
- `idx`/`bat` are per render, not per drawn frame; `empty`, `nth2` and the layer knobs draw less than they hold, which
  is the point, but normalise on `idx` only for the knobs that draw all of it.
- The knob code lives in the hardware test only, and only the raw-command GPU path has it. The base frames
  (A windows and everything outside the scenes) take the normal `draw_batches_raw`; a B window takes a copy of it
  with the knob's checks, so the A windows are not slowed by the table.

# GPU A/B knobs (config `gpu_ab=1`)

The logs cannot tell which GPU change is worth making, so the hardware test can measure them on a console: inside a
replay it flips one render-only switch at a time and logs the GPU time of the frames drawn under it. Azahar's GPU timing
is not the console's.

Code: the `PVR_GPU_AB` block of `source/platform/3ds/pvr_c3d.c`, hardware test only (the app logs `c3d: gpu_ab ignored`).
Frames outside a knob window take the normal path. Reader: `tools/reports/gpuab.py`.

## Running it

Put `gpu_ab=1` in a run file or `test_config.txt` ([CONSOLE_TESTING.md](../CONSOLE_TESTING.md)) and let the replay run
past the last scene; `ssaa=1` adds the `ssaa_off` knob. The scenes are field ranges of the maintainers' unpublished
recording (`k_ab_scene`); edit the table for your own. Renders are cut into windows of 40 in the order A B B A B B A,
so a slow drift cancels. Pictures inside B windows are wrong on purpose; the replay's checkpoints are unaffected.

## The knobs

Each knob switches off or replaces one part of the frame (mip levels, SSAA, fog, offset colour, the bottom pass, clears,
a layer, textures, filtering, state writes, cache clears); `k_ab_name` in the code lists them in test order. `tex8`
(one 8x8 texture) bounds texture cost and `empty` gives a frame's fixed cost.

## Reading it

Each window logs a `gpu: ab win ... role A|B knob K n 40 gpu_ms ...` line. `python -I tools/reports/gpuab.py "<run
folder>"` prints per scene and knob the pooled A and B times, B/A, and the drift between the two A windows; a difference
smaller than the drift is noise.

One console run decided the defaults: SSAA off roughly halves a frame's GPU time, hence `ssaa=0`; texture fetch is the
largest single cost.

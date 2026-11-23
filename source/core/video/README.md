# source/core/video: the tile accelerator and textures

The PowerVR2 side of the Dreamcast up to a captured frame. The renderers that draw it are platform code:
`source/platform/3ds/pvr_c3d.c` (citro3d) and `source/platform/host/pvr_soft.c` (the PC runner's software renderer).

| Files | What |
|---|---|
| `ta.c/h`, `ta_walk.h` | the tile accelerator front end: parses the parameter stream the game sends and captures each frame's polygons |
| `pvr_tex.c` | the texture decoder: twiddled, scan-order and VQ textures in every PowerVR2 format, read from VRAM |
| `render_job.h`, `job_part.h` | the render job's interface (the worker that turns a captured frame into a picture off the emulation thread) and the markers of the code that runs on it |
| `drawglue.c/h` | the fused model draw (config `drawglue`) |

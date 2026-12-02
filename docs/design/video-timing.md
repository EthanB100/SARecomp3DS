# Video timing and modes

One `dc_run_frame` is one field. Its length comes from the video registers, as in Flycast's CalculateSync: a line is
`hcount + 1` pixel clocks (SPG_LOAD) of 13.5 MHz, a field `vcount + 1` lines, each half as long in interlace. The TMU,
the AICA (44,100 samples per 200 M cycles) and the RTC follow the same cycles. `DcStats.field_cycles` and `emu_cycles`
give the platform emulated time.

| Mode | SPG_LOAD | Cycles per field | Fields per second |
|---|---|---|---|
| 60 Hz, NTSC 480i | `0x020C0359` | 3,336,375 | 59.945 |
| 50 Hz, PAL 576i | `0x0270035F` | 4,000,000 | 50.000 |

The game paces itself per vblank only, and in 50 Hz adds a make-up step every fifth game frame so both modes run at the
same game speed. That is why the field length must follow the mode: with 60 fields a second in PAL mode the game would
run 1.2 times too fast. Its choice is a word at `0x8C754B44`, 1 in the snapshot; every boot runs its first 206 fields at
50 Hz before switching.

- `video=60`, the default (host `SA_VIDEO=60`): `dc_boot` writes 0 and the game programs NTSC itself. 30 game frames a
  second.
- `video=50` (Settings "Video mode"): 25 game frames a second and about 10% fewer SH-4 instructions per second, because a
  frame's display work costs more than the extra logic step. Applies at the next start (`dc_set_video_mode`).

In 50 Hz full speed is 25 fps, about 36.7 ms a frame. The lag step and the 60 fps option are off in 50 Hz
([lag-step.md](lag-step.md), [fps60.md](fps60.md)).

HBLANK is raised once per field (SPG_HBLANK_INT mode 0); per-line modes are not modelled.

## Recordings

The first field logs `video: mode N ...`. A replay runs in its recording's mode whatever `video=` says, and a 60 Hz
recording does not replay in 50 Hz, so the benchmark recording is made per mode (`SA_VIDEO=50 tools/yardstick.sh`).
Gates: `g5600-50`, `g5600-fast-50`, `warp-script-50`.

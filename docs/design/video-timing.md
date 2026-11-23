# Video timing and modes

One `dc_run_frame` is one field (one vblank). Its length comes from the
video registers, as in Flycast's CalculateSync: a line is `hcount + 1`
pixel clocks (SPG_LOAD bits 0-9) of 13.5 MHz (27 MHz with
FB_R_CTRL.vclk_div), the loop runs `vcount + 1` lines, and in interlace
(SPG_CONTROL bit 4) each is half a line long. The TMU, the AICA (44,100
samples per 200 M cycles, exactly) and the RTC follow the same cycles, so
everything is per emulated second. `DcStats.field_cycles` and `emu_cycles`
give the platform emulated time.

| The game's mode | SPG_LOAD | Cycles per field | Fields per second |
|---|---|---|---|
| 50 Hz, PAL 576i (`SPG_CONTROL 0x190`) | `0x0270035F` (864 x 625) | 625 x 6,400 = 4,000,000 | 50.000 |
| 60 Hz, NTSC 480i (`SPG_CONTROL 0x150`) | `0x020C0359` (858 x 525) | 525 x 6,355 = 3,336,375 | 59.945 |

The game paces itself per vblank only: its frame wait spins on a vblank
countdown (`0x8C051790`), and each game frame (2 vblanks) runs 1 logic step
in adventure fields and cutscenes and 2 in action stages (`0x8C754E04`).
Its 50/60 Hz choice is a u32 at `0x8C754B44` (0 = 60 Hz, 1 = 50 Hz, 2 =
VGA), made on the selection screen before the snapshot, which holds 1. In
the 50 Hz mode the step loop adds a make-up step every 5 game frames (2 in
action), so both modes run the game at the same speed per emulated second.

- `video=60` (the default; host `SA_VIDEO=60`):
  `dc_boot` writes 0 to `0x8C754B44`, and the game programs NTSC 480i
  itself at its video init (frame 206). Even 30 game frames per second.
- `video=50` (host `SA_VIDEO=50`; the 3DS apps' Settings row "Video mode", 50 Hz,
  [../CONFIG.md](../CONFIG.md)): the snapshot's choice, PAL 576i: 25 game frames per second with a 2-2-3-2-3 step
  cadence, 8-13% fewer SH-4 instructions per emulated second (see the measurements below).

## The 50 Hz mode in the 3DS apps

Off by default (60 Hz). The row writes `video=50` to `settings.txt`; `hwsys.c` reads it before the boot and `main.c`
hands it to `dc_set_video_mode` before the first field, so a change applies at the next start (the game reads the
word once, at its video init). What the mode touches, item by item:

- **Pacing.** The frame limiter already sleeps to each field's emulated length (`field_cycles`, 4,000,000 cycles =
  20 ms in 50 Hz), so full speed is 50 fields and 25 pictures a second; the game's make-up step keeps 60 logic steps a
  second. A picture may take 40 ms of console time instead of 33.4 (a 50 Hz picture costs about 9% more guest
  instructions than a 60 Hz one in the same place, so in today's units the bar is about 36.7 ms instead of 33.3).
- **The top screen.** The 3DS refreshes at about 59.8 Hz, so 25 pictures a second cannot be shown evenly: each
  picture is presented at the first refresh after it is finished (`C3D_FrameEnd`, no wait for a refresh), and with
  the limiter's 40 ms spacing they alternate 2 and 3 refreshes (2.39 on average). No cadence code was added: a
  chosen 2,2,3,2,3 pattern is what this already gives when the console keeps up, and when it does not keep up the
  pictures come late either way. Whether the judder shows is the console's to tell.
- **The picture.** The game draws the same picture in both modes: the render area (`TA_GLOB_TILE_CLIP`) is 640x480,
  the clips and the scaler are the same (`SCALER_CTL 0x401`, `FB_X_CLIP 027F0000`, `FB_Y_CLIP 01DF0000`), and the
  framebuffer it shows is the same 640x238 field. The 576 lines of the PAL signal are the video encoder's blanking and
  borders, which the 3DS never shows. So the renderer (which draws the TA's scene, scaled from the render area) and
  the flat-picture view need no change, and the picture fills the screen as in 60 Hz. Every boot already runs its
  first 206 fields in the 50 Hz mode (the snapshot's), before the game switches to 60 Hz.
- **Sound.** The AICA makes 44,100 samples per emulated second in both modes (882 a field instead of 735.75); the
  sound worker's queue and its holds are in milliseconds, not fields. The game's sound server runs once a picture,
  25 times a second, as on a PAL Dreamcast. The music's pitch and tempo are the same. The console's `aud:` lines say
  whether the queue behaves (not measured on a console yet).
- **Movies.** The game paces its movies by its own clock; in fast mode the app's decoder runs them on the movie clock
  in both modes (the boot movie in the 50 Hz `g5600-fast-50` run: 48 pictures decoded natively, none dropped or
  failed, no watchdog). In 50 Hz the game renders a movie every field, 50 renders a second instead of 30 (on the exact
  engine too): a possible extra cost on the console, not measured yet.
- **The 60 fps option and the lag step.** `fps60` is refused by the apps anyway and needs 60 Hz (`fps60.c`). "Keep
  game speed" (`keep_speed`) is never armed in 50 Hz: the game's own make-up steps run there (2-2-3-2-3), and
  the step is proven in the 60 Hz cadence only (`lag-replay`). The log says `sys: lag step off: needs video=60`.
- **Speed lines.** The `perf:` line counts emulated fields (full speed: 59.94 in 60 Hz, 50 in 50 Hz, the same game
  speed). `tools/reports/benchreport.py` takes each field's length from a run's `frames.csv`; the play app's logs have
  none, and its per-second path assumes 60 Hz: in a 50 Hz report full% reads 0 and the fps columns top out at 50.
  Compare the modes by game speed, work fps / 50 against work fps / 59.94 ([../PERFORMANCE.md](../PERFORMANCE.md)).
  The bottom screen's FPS counter counts pictures: 25 at full speed in gameplay, about 50 in movies and menus.
- **Recordings.** The core logs `video: mode 50` at the first field; a replay (host `SA_REPLAY`, the hardware test's
  `replay.txt`) runs in its recording's mode whatever `video=` says (`sys: video mode M config C replay recorded`).
  A 60 Hz recording does not replay in 50 Hz (different fields from field 206 on), so the yardstick is recorded per
  mode (`SA_VIDEO=50 tools/yardstick.sh`).
- **The card.** The yardstick's card ends `55347CC0` in 50 Hz against `23E53B21` in 60 Hz (the same saves, made at
  other fields; the cause was not looked at). Whether a card written in one mode loads in the other was not tested;
  on a PAL Dreamcast the player picks the mode at every start with the same card, so it should.
- **Checks.** `g5600-50`, `g5600-fast-50` and `warp-script-50` ([../TESTING.md](../TESTING.md)).

Why the field length must follow the mode: with every field 200 MHz / 60
in any mode, the game, in its PAL mode with its make-up steps, would run at
1.2x real speed per emulated second while the 3DS limiter held 60 fields
per wall second.

Measured on the host over the start40 run (180 emulated seconds per mode:
boot, title, menus, the story's first scenes, the 58 s cutscene before the
Chaos 0 fight, and the fight, where Sonic stands still and dies every 8-9
s), counting entries to the step function `0x8C04E714` and the frame wait
in 5-field windows (scratch instrumentation, not in the repo):

| | mode 60 | mode 50 |
|---|---|---|
| Logic steps per field, cutscene / fight | 0.4997 / 0.999 | 0.6000 / 1.1996 |
| Logic steps per emulated s, cutscene | 29.95 (NTSC nominal 29.97) | 30.00 |
| Logic steps per emulated s, fight, while the stage timer runs | 59.92 (nominal 59.945) | 60.03 |
| Game frames per emulated s | 29.97 | 24.99 |
| Stage timer seconds per emulated second, Chaos 0 (play2 inputs: 103 and 58 s of running timer, longest stretches 22 and 31 s) | 0.9989 (59.945 steps / 60) | 0.9997 |
| Length of the cutscene before the fight | 58.05 s | 58.00 s |
| AICA samples per emulated second; RTC | 44,100.0; 1 s per emulated s | 44,100.0; 1 s per emulated s |
| SH-4 instructions per emulated s, Chaos 0 fight (first 15 s) | 68.1 M | 62.8 M |
| SH-4 instructions per emulated s, cutscene | 62.6 M | 56.9 M |
| SH-4 instructions per emulated s, title, menus, first story scene (47 s) | 59.2 M | 52.4 M |
| SH-4 instructions per emulated s, whole run | 62.9 M | 56.7 M |

Mode 60 renders 30 game frames per emulated second instead of 25, and the
display work of a game frame costs more than the extra PAL logic step, so
it needs 8% (fight) to 13% (title, menus) more SH-4 instructions per game
second, 11% over the whole run. Where the 3DS reaches full speed, mode 60
is smoother; where it cannot, mode 50 plays faster. (On the 3DS the native
Ninja blocks make display work cheaper than on the host, which narrows
the gap somewhat.)

Model details: SPG_STATUS.fieldnum toggles every field in interlace (the
game reads it; in NTSC mode it changes the path), vsync and blank follow
SPG_VBLANK, and the HBLANK interrupt is raised once per field as
SPG_HBLANK_INT mode 0 says (531 SH-4 instructions of the game's interrupt
dispatch per field). Modes 1 and 2 (every line) are not modelled.

Logs: the first field logs `video: mode N flag F (...)`, and every change
of the field timing a `video: frame N lines ... cycles_per_field ...
fields_per_s ...` line. Replays (host `SA_REPLAY`, 3DS `replay.txt`) run in
the mode of the session's `video: mode` line. Logs from before this have
none and run in mode 50, the game's own choice in those sessions; they
were recorded with 60 fields per emulated second, so they no longer replay
exactly (play2's checkpoints all mismatch, and the session drifts).

Reference for the 5,600-frame start40 check (interpreter, recompiled and
recompiled with the sound thread identical on every line), with the video
timing, the FPU rounding and AICA fixes and the memory card together
(`SA_VMU=fresh`: a blank card, see [Saves (VMU)](saves-vmu.md)), and the
sound as it is (the ADPCM limit, the dB-law volume, the mix's 12 dB headroom, the linear interpolation of samples and
the listener's envelope each changed only the `ex` field, which hashes the decoded samples and the mix; see "Sound"):

    mode 60 (default):                  state 5599 02255704 12015987 B63DA59D pc 8C65510C ta 45AA7EEC ex 587D9E50
    mode 50 (SA_VIDEO=50):              state 5599 EC6374AC B16B7FC8 BED1E604 pc 8C051794 ta A6D4E58A ex E811BB8B
    mode 60, SA_VMU=fresh:              state 5599 25FE5418 65329CD5 908C8B84 pc 8C63EF12 ta 507F3738 ex 21BA3BDC
    mode 50, SA_VIDEO=50 SA_VMU=fresh:  state 5599 18042943 0DE5E9A9 12F4B2AA pc 8C037300 ta AAEFEF72 ex D62BE93E

The play3 session (`build/trace/play3_log.txt`, recorded on an exact-engine
3DS build in mode 60 with a fresh card: boot, Station Square,
Chaos 0, Emerald Coast, Tails cutscene; 31,835 frames) is the current
benchmark replay (`SA_FTZ=1 SA_REPLAY=build/trace/play3_log.txt`). It gives
identical per-frame state for the three code paths, ending at
`state 31834 956E9894 0C843988 9D059560 pc 8C051794 ta E2B6804A ex D731077F`
(ex 124A5CC7 before the dB-law volume, which changed no other field on any
frame), and the card ends with hash EFF7BCEE as on the 3DS. Since the LEA 0
fix its checkpoints 18,000, 21,000 and 24,000 differ in sound RAM only (one
byte of the driver's layer table, see "Sound"); CPU and main RAM match at
all 10, so the replay exits with code 3 but stays in step with the
recording.

The play2 replay (mode 50, its log having no `video:` line) still gives
identical per-frame state for the interpreter and recompiled code with the
sound thread over its 27,368 frames, ending at
`state 27367 5E54D57D 0D9F2BCA 71EB7101 pc 8C037A16 ta 343455B9 ex 96478DE2`
(ex D977491E before the ADPCM limit, B74E948E before the dB-law volume;
all 9 of its checkpoints mismatch from frame 3,000 on, and the replay exits
with code 3).

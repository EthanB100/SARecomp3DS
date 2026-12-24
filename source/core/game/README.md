# source/core/game: Sonic Adventure knowledge and the features built on it

Everything here is specific to Sonic Adventure (Dreamcast, the European release) and reads the game's own variables.

| Files | What |
|---|---|
| `sa_vars.h` | the game variables and entry points the app reads (and the warp machine writes) |
| `scene.c/h` | the scene classifier: every field as movie, cutscene, gameplay, menu, loading or saving |
| `sawarp.c/h`, `warp.c/h`, `warp_targets.c/h`, `warp_upgrades.c/h` | the warp machine: the game's own level change to a chosen level and act, the targets per character, the upgrades assist |
| `warp_doors.c/h` | where a stage's door stands per character: the warp machine writes it as the game's previous level and act, so a Quit after a warp leads to the door |
| `sceneskip.c/h`, `sceneskip_table.c` | skipping story cutscenes and movies with START, and the table of the game's scenes it relies on ([docs/design/scene-skip.md](../../../docs/design/scene-skip.md)) |
| `place_names.c/h` | the names of the adventure fields' areas the game itself names, for the bottom screen's caption |
| `replog.c/h` | what a replay checks and applies from a session log: hash checkpoints, the warp machine's pokes, arrivals |
| `pvr_hud.c/h` | the HUD polygon classifier (the HUD drawn on the bottom screen) |
| `bottom_info.c/h` | the bottom screen's scene picture and stage progress (reads main RAM, never writes it) |
| `froggy.c/h`, `froggy_soft.h` | Froggy turning on the bottom screen on Sand Hill and in Big's stages: the game's own model read from the disc, its turn, and the PC's software drawing of it |
| `fps60.c/h` | the 60 fps option |

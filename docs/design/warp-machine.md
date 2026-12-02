# The warp machine

Moves a running game between levels and characters and writes down everything a replay needs. The app's Menu and the
host runner's scripts and warp bot use it. Code: `source/core/game/warp.c` with `sawarp.c`, `warp_targets.c`,
`warp_doors.c`, `warp_upgrades.c` and `replog.c`.

## Commands and boundaries

Commands (`warp_arm`, `warp_arm_as`, `warp_cancel`, `warp_set_lives`, `warp_set_upgrades`, `warp_set_tails`, ...) never
write. `warp_boundary(N)` runs after field N's hash and replay checks and makes every write through `sa_write`, a direct
RAM store followed by `idle_skip_reset`. Each write is a `poke:` line and each decision a `warp:` line. A replay applies
the logged pokes (`warp_apply_logged`, checking old values) and checks arrivals, so recordings replay even after the
rules change. `SA_WARP_SHADOW=1` runs the machine dry and requires the same lines.

## A warp

An armed warp is requested after 30 boundaries of free play, redirects the game's own exit, or is forced after 600
without free play; never during a card save or movie. Within one level only a field's probed area steps (`direct_from`)
use the game's act change; everything else goes through a field and a level load, since a stage's act change starts none
of the new section's tasks (Twinkle Park 2 would load no ground).

A character loads its motions only at a story start, so `warp_arm_as` drives the game there: at free play in a field it
presses START, Up, START to quit (first warping to a Chao garden from a stage), then at the title writes the character
and game mode 0x10, as the title's Adventure does. The story starts from the card in memory and the warp is requested at
its first level start. Every phase has a bound in boundaries; past it the warp fails (`drive_failed`) and the app shows
"Warp stopped: your buttons work again".

## Assists

Written with request number 0: lives refill; upgrades (`warp_upgrades.c`) at a level start, once per session
(`WARP_UPG_ONCE`) or, in the app, from the first warp on (`WARP_UPG_WARPED`), without Big's lures. "Tails follows Sonic"
(`warp_set_tails`, `tails_follows`, Off in the app): with it off the machine writes the game's "no follower" word
(`SA_V_NO_FOLLOWER`) at every level start, a word the save never includes. Attract demos get no warps and no assists.

## Doors

After a warp the game's previous level and act still name where the player came from, so the pause menu's Quit would go
to the wrong place. `warp_doors.c` holds each stage's door per character, and at the first boundary in the target stage
the machine writes them; a warp to a field writes entrance 0. The bot never quits and gets neither.

## In the app and on the host

`source/platform/3ds/playwarp.c` and `warpmenu.c`. Upgrades are saved story flags, so the save file is closed
(`vmu_sd_freeze`) one boundary before the machine can write one ([saves-vmu.md](saves-vmu.md)).

On the host (`source/platform/host/warprun.c`) `SA_WARP_SCRIPT="F:cmd;..."` runs commands at fields; `warp.h` has the
syntax. The warp bot (`SA_WARP`) is a client of the machine. `tests/warp_check.c` covers paths sessions rarely reach.

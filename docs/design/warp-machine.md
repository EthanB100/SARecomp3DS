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

A request is live only while the game still holds it, until the change it asked for begins (`request_lost`). The
game's level-state handler takes whatever the exit request word holds in its next game frame, clearing the word and
setting the next level state in one step; our 3 gives the fade (level state 9), or, while the game's no-fade flag is
set after an event that changes the level, level state 0x11 or 4 at once. The load reads the next level and act a
picture after the fade's end, in level state 0x11. Before the change begins, a level state other than free play, the
pause or the fade (a death, GAME OVER, a field's or a boss's Quit, a restart), a word that has not read 3 for two
boundaries, or leaving the level modes means the game took another exit first: the machine withdraws what is still its
own and arms the same warp again, so after a death in the frame after a request the life is lost as watching and the
warp then goes; the request is then asked from wherever the player is (a stage's own section again goes through a
field). The third loss of one warp fails it. A stage's Quit is not a loss: it asks for the stage's door with the same
exit word, and an armed warp takes it as a redirect. In the fade the next level and act are written back if anything
wrote over them. After the change began, the request ends as soon as the change has ended elsewhere (`change_ended`):
free play in a place that is neither the destination nor the one it left, or the game taking the player on from the
destination before the arrival. Every end (failed, rejected, hung, cancelled) withdraws a request the game has not
taken: nothing of the machine's is left for a later exit of the game's own to read.

A character loads its motions only at a story start, so `warp_arm_as` drives the game there: at free play in a field it
presses START, Up, START to quit (first warping to a Chao garden from a stage), then at the title writes what the
title's Adventure writes (the character, the story index that picks the recap of the story so far, the last-story word,
level and act 0,0 with the previous ones as its `SetLevelAndAct` leaves them) and game mode 0x10. The story starts from the card in memory; whatever it shows before its first level start (the recap)
gets START every 60 fields, and the warp is requested at that level start. The drive rests on rules about the game, not
on a list of its screens:

- The commit is the game taking the Quit (level state 0x14, which lasts through NOW SAVING, or leaving the level
  modes; a death or a restart is not the Quit). Before it, every phase has a bound in fields; past it the warp fails
  (`drive_failed`, "Warp stopped: your buttons work again") and the player is where he was. After it no bound ends the
  warp: a bound only gives the buttons back (`drive_free`) and the warp goes on when the game gets there.
- The game mode is written only while the SH-4 waits between two game frames (`warp_set_cpu`, the frame wait or the
  render wait, each called from the main loop). The game's mode handlers load their module blocking, across field
  boundaries, then write mode + 1; a write inside one is lost (without a card it left the title's module running in
  the story start's mode, a black screen for ever). Nor while the game is on a way to the title of its own: a soft
  reset (A+B+X+Y+START) sets a latch that sends any mode back to the title until the title runs, so a story start
  written then was thrown back; the warp waits at the title instead.
- Which story runs is what the title's Adventure writes: the character, the story index and the last-story word. The
  last story is Sonic's character but not Sonic's story, so it never counts as a warp as Sonic's story.
- Progress is the game taking a write: any mode but the title's after the write means the story has begun. On the
  console the story start's mode lasted less than one field, so no boundary saw it.
- When the title runs before such a boundary, or the game sends the story start back to the title, the buttons are the
  player's at the title (`WARP_DRIVE_TITLE`): his own story start as the warp's character goes on, as another character
  cancels the warp, and so does choosing Trial (game mode 9): a story started much later would otherwise still be
  taken by a warp chosen long before. The machine writes the story start once per warp and nothing at the title after
  that (a later mode 0xA may follow a title demo). A card that has not unlocked the character cannot start his story; the
  player then cancels the warp. On the PC this happened only with no card on the exact engine.

## Assists

Written with request number 0: lives refill; upgrades (`warp_upgrades.c`) at a level start, once per session
(`WARP_UPG_ONCE`) or, in the app, from the first warp on once the save file is closed (`WARP_UPG_WARPED`,
`warp_set_file_open`), without Big's lures. "Tails follows Sonic"
(`warp_set_tails`, `tails_follows`, Off in the app): with it off the machine writes the game's "no follower" word
(`SA_V_NO_FOLLOWER`) at every level start, a word the save never includes. "Reset rings at bosses"
(`warp_set_boss_rings`, `boss_rings`, Off by default): the game's level load puts the ring count to 0 for the action
stages, Twinkle Circuit and Sand Hill, and leaves it for the bosses (levels 15 to 25); with the setting on the machine
writes 0 for a boss too, at the first boundary after that load (level state 4, no player yet). It writes once a level
start and only over the count the player brought: rings a boss gives itself (Super Sonic's 50), rings of the fight and
an act change inside a boss stay as they are, and after a death the game has written the 0 itself. The gate `boss-rings`
shows that a boss entered with rings then runs, field for field, as the Dreamcast game entered with none. Attract demos
get no warps and no assists.

## Doors

After a warp the game's previous level and act still name where the player came from, so the pause menu's Quit would go
to the wrong place. `warp_doors.c` holds each stage's door per character, and at the first boundary in the target stage
the machine writes them; a warp to a field writes entrance 0. The bot never quits and gets neither.

## In the app and on the host

`source/platform/3ds/playwarp.c` and `warpmenu.c`. Upgrades are saved story flags, so the save file is closed
(`vmu_sd_freeze`) one boundary before the machine can write one ([saves-vmu.md](saves-vmu.md)). A warp armed while
the game is writing a save of the player's own (his Quit's NOW SAVING, a garden's exit) closes the file only once
that save is written, so it is not lost. When a warp as another character fails after its story start was taken, the
Menu says which character the player now is (`failed_taken`).

On the host (`source/platform/host/warprun.c`) `SA_WARP_SCRIPT="F:cmd;..."` runs commands at fields; `warp.h` has the
syntax. The warp bot (`SA_WARP`) is a client of the machine. `tests/warp_check.c` covers paths sessions rarely reach.

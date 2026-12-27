# Skipping cutscenes and movies with START

START ends a story cutscene, START or A a story movie (always on: no setting turns it off). On a temporary save
(from the first warp on, or `card=0`) every movie and almost every cutscene can be skipped. On the player's own save:
every story movie but one (movie 7, on the Egg Carrier), and of the cutscenes at most the proven scenes, the first
scene of Sonic's, Tails', Knuckles', Amy's and Big's story, each only when the saved bytes its row reads match the
proven context ("The player's own save" below). The contexts were proven on a fresh card (for Tails also on one card
early in Sonic's story), so a save further on may not match. START in any other scene or movie there shows "This
scene can't be skipped on your own save" (or "This movie ...") for 4 seconds on the bottom screen's status line, once
per scene. Elsewhere nothing is taken, logged or written. Code: `source/core/game/sceneskip.c` and
`sceneskip_table.c`; the replay half is in `replog.c`.

## What a skip writes

Boundary writes through `sa_write`, each a `poke:` line; no guest code is called from C.

- A movie: the player's state `0x8CECF044` from 1 to 4, the player's own stop, after `movie_native_stop_fence` has let
  every queued picture land. Until the movie has gone, each later picture is waited for; the worker stays the only
  decoder.
- A cutscene: what the game's unused skip routine (`0x8C049A12`) writes, a restart frame below the scene thread's stack
  and its saved stack pointer, so the thread next runs the scene's end function. Some scenes need one story flag more;
  their repair row is used only when the scene's code hashes as listed.

Every address is checked against an allow list first.

## When a press counts

A new press of START (or A in a movie), read from the pad word the game would see, in story mode, never with SELECT or
the reset combination held. The button is kept from the game until released. A request waits until the scene thread is
parked in its frame wait, no save runs and the warp machine does not drive the game, and is dropped after 120 fields.

A warp drives the game until its place is reached: until the level runs there, or starts with a scene. From then on the
warp machine only waits for control (its log line "arrived", which comes a minute into a longer scene at the latest),
and a press in the scene that plays there counts from the scene's first field, with the hint on the bottom screen. The
same holds for a field that a warp goes through. Before 0.5.0 the press waited for that arrival line and was dropped
after its 120 fields (`refused timeout warp`): of the two scenes before Perfect Chaos' fight (3 minutes 54 seconds at
full speed) START could not skip the first in its first minute, and the 14 seconds of Red Mountain 1's not at all.

### A press in a scene's start-up

An opening scene starts with its level. While the level is in its start (level state `0x8C7492F4` = 4: the fade-in
and title card, about 95 fields), an exit the story asks for is taken only at the start's end, by another path: the
player gets control, then a fade of about 120 fields. Watching never shows this, since the scene outlasts the level's
start; a cut taken in it gave the player control for about 200 fields before the stage's own exit (and in EV0031 one
more save). Every scene also starts through the game's start routine `0x8C0499C0`, which sets the switch
`0x8C1BDF1C` (the rebuilt code calls it `draw_off`: nothing is drawn while the scene loads) and makes a start task (main
routine `0x8C0494CA`) that holds it for 16 game frames, then writes 0 and deletes itself; a cut before that leaves the
task and its late write behind.

A cut can also leave the level's camera without a place. When a scene ends the game gives the picture to the mode of
the level's first camera region, without that region's parameters (`0x8C01951E`). Most modes begin where the camera
stands. A mode with a start function goes by its parameters alone, and with none it stands straight above the player:
the direction to him is 0/0, the camera's place is no number, and nothing of the level is drawn from then on, nor of
the levels after it, while the game and the display go on. Once the camera has counted 60 frames from the level's start
(`0x8C6B6FB8`) it passes smoothly from the scene's place to the level's, and nothing is lost; a scene that is watched
ends long after that, but the level state leaves 4 at about the 48th. Of the camera files on the disc those of Emerald
Coast 1, Final Egg 3 and Perfect Chaos begin with such a mode; of the three only Perfect Chaos begins with a scene.

Known, and left as it is: that passage keeps the camera's distance and direction to the player. A cut puts him from
where the scene had him to where it ends, so the camera can come out behind a wall there; it comes free when he walks.
Seen in two scenes so far: Tails by the hotel's pool (EV0032), cut two to three seconds in (cut earlier or later it is
right), and the scene that Amy's Final Egg begins with, where the camera comes out behind ZERO, or inside him when the
cut comes in the middle, until she walks.

So a scene request waits while the level state is 4, while a task with main routine `0x8C0494CA` is in any of the
game's eight task lists (`0x8C79EF8C`), and in a level whose first camera mode has a start function until the camera has
counted 60 frames; the cut is taken at the first parked boundary after that. The wait is not counted towards the 120
fields, so a press is never lost; a scene that ends meanwhile drops it. Only the wait for the camera alone ends by
itself, after 240 fields (it takes about 26): a camera that stands still must not hold a press. The rule is the same for
every scene and every kind of save; any other scene in a running level without a start task is not deferred. A player
who presses at once sees about a second and a half of the scene before the cut, at Perfect Chaos two seconds. The PC
runner's `SA_SKIP_NODEFER=1` turns the wait off, for the proving tool's negative control only; `SA_SKIP_TRACE=1` prints
a `skipcam:` line when the camera's first 60 frames begin or end (`bare`: its first mode has a start function), and
`LOST` when its place is no number.

What is proven of it: every scene measured so far begins in its level's start, and there the start task is gone
(about 33 fields in) long before the level state leaves 4 (87 to 97 fields in), so only the level-state half has
decided a cut in a proof. The start-task half is checked by `tests/sceneskip_check.c` alone. The camera's part decides
at Perfect Chaos alone, whose scenes no row opens on the player's own save: the warp there, the cut and the fight were
recorded, replayed and looked at on the PC. A row for a scene that begins in a running level needs the tool's boundary
runs (`after`, and `nd_before` with the wait off) for that scene first.

## Log and replay

```
skip: frame N scene EV0001 char 0 thread T top P sp S oldsp O pokes 12
poke: frame N w32 ... req 0 scene_skip:frame
skip: frame N movie
poke: frame N w32 8CECF044 00000004 old 00000001 req 0 movie_skip:stop
```

A replay never decides from the pad: `replog.c` checks that the recorded thread and stack are the current ones before
writing a group, else fails with `replay skip MISMATCH`. Live only in the app's sessions; on the PC with `SA_SKIP=1`.

## The player's own save

A scene is allowed on the player's own save only when `g_skip_proven` lists its event, the character, a hash of the
first 256 bytes at its entry, and its context: the saved bytes (story flags, seen scenes, story positions, lives,
character) that the scene and the story code after it read before anything wrote them, with the values they had in the
proof. When the scene begins the module compares them with the player's saved state; if one differs the scene plays,
and START there gives the note, whose log line names the first byte that differs. A scene may have several rows, one
per proven context.

Rows come only from the proving tool (`tools/research/sceneprove.py diff`, host runner `sceneprove.c`): from a story
start on a blank card (with the title's write set for the other characters' stories), in fast mode, with the start-up
rule above in the runner, a skip at every kind of moment (a press in the first field, one at the end of the level's
start, one in each window between two stores into the saved regions, the last parked field, a press in a voice load,
an even sweep) is compared with a watched run: the events, the saved state at full value, the saves, the card after
the next save, the store log, and the live task lists where control comes back (or, where watching tears the place down
after a few fields of control, the same few fields). The session replays.

Proven: EV0001 (Sonic's opening), EV0030 (Tails' first), EV0060 (Amy's opening), EV0080 (Knuckles'), EV00D0
(Big's). EV0031 and EV00B0 passed this proof but failed a comparison of picture and sound against watching (the
scene's last picture held through the save after EV0031; the camera elsewhere when control comes back after EV00B0),
so they have no row either. Not proven, closed on the player's own save: EV0032 and EV0082 (a press early in the
scene leaves the live task lists in another order, or without tasks watching has, where control comes back), and
EV002B, EV0061, EV0003 and EV00D1 (free play after the scene: the lists differ). In those four the difference is a
leftover of the cut, not time or chance: rings not taken (EV002B), collision volumes and drawn objects loaded by the
camera's range or the character's pose (EV0061, EV0003, EV00D1), each differing from every watched control run. So
they have no row; on a temporary save they are skipped as before.

## The card copy

Before the first skip of a session on the player's own save the 3DS app copies `vmu_a1.bin` to
`vmu_a1_before_skip.bin` (the copy of the session before becomes `vmu_a1_before_skip_old.bin`): the file as the
session last saw or wrote it, written to `vmu_a1_before_skip.tmp`, read back, and only then renamed, so a power cut
never leaves a half file under either name and the older copy goes only once the new one is whole. A copy that
already holds the file is kept as it is, so a session that has not changed the file does not push the older copy
out. A save that has finished but waits for a retry of its write is not in the copy. If the copy fails
(the SD card full, a write or read-back error, the file changed outside the app) that skip is not taken: the scene or
movie plays on, the log says why, and the next press tries again. Nothing is copied on a temporary save, with no card,
or for a new card that has never been saved. The rules are `vmu_store_copy` (`vmu_store.h`); the module asks through
`sceneskip_set_guard`; `tests/vmu_copy_check.c` checks them.

## Movies on the player's own save

A story movie is allowed there by one rule: MOVIE.BIN's index of the file it plays (`0x8CECF030`, story movie N plays
index N + 1) is in `g_skip_movies_open`, read at the press and again at the stop. Open: indices 2 to 7 and 9 (movies 1
to 6 and 8), which share one stop path; movies 2, 4 and 5 were measured on the PC with presses in start-up, early and
late (RAM, saved state, store log and card as watching, but the card's time stamp), and the recordings replay with
both decoders. Closed: index 8 (movie 7, on the Egg Carrier), whose stop takes a branch of its own and can leave draw
scratch behind; it plays to its end there, as before. The gate `scene-skip` stops movie 4 (index 5), Knuckles'
opening (index 6) and movie 2 (index 3, which follows EV0080 once that scene is cut) on a card counted as the
player's, and refuses movie 7 there.

While a warp as another character drives the game to its story start (`warp.c`, the drive), the player's presses are not
taken; the drive itself presses START for a story movie its opening plays (of the openings checked from a fresh card,
only Knuckles' has one), when `warp_set_movie_end` is on (the app, where the skip is live; the PC runner with `SA_SKIP`,
unless `SA_WARP_MOVIE_END=0`), the game has taken the Quit and the save file is closed. The press goes through the
skip's own path, so the movie stops by the same rule and write as a player's press (its index 6 is open). On the PC a
warp as Knuckles arrives 876 fields (14.6 s) sooner from a blank card, no card and a copy of a played card; main RAM at
the arrival and 300 and 600 fields later differs from the watched run only in the classes above (movie planes, the sound
library's stream state, decoded audio, dead stack), and the card is not written. The gate `warp-as` checks it, and the
host check `warp` ("movie end") checks each condition (the file open, the buttons given back, the rule off, the movie
asked to stop, no warp, before the commit) by a case that fails without it. In an emulator (Azahar, the play app,
`card=0`, from Sonic's story) the drive's press stopped the movie 4 fields after its first picture and Knuckles arrived;
not yet seen on a console, from a played card or after a warp as Amy.

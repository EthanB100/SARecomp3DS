# Skipping cutscenes and movies with START

START ends a story cutscene, START or A a story movie, as in Sonic Adventure DX (Settings "Skip cutscenes", "Skip
movies"). On a temporary save (after a warp, or `card=0`) every movie and almost every cutscene can be skipped; on the
player's own save only proven scenes. Elsewhere nothing is taken, logged or written. Code:
`source/core/game/sceneskip.c` and `sceneskip_table.c`; the replay half is in `replog.c`.

## What a skip writes

Boundary writes through `sa_write`, each a `poke:` line; no guest code is called from C.

- A movie: the player's state `0x8CECF044` from 1 to 4, the player's own stop, after `movie_native_stop_fence` has let
  every queued picture land.
- A cutscene: what the game's unused skip routine (`0x8C049A12`) writes, a restart frame below the scene thread's stack
  and its saved stack pointer, so the thread next runs the scene's end function. Some scenes need one story flag more;
  their repair row is used only when the scene's code hashes as listed.

Every address is checked against an allow list first.

## When a press counts

A new press of START (or A in a movie), read from the pad word the game would see, in story mode, never with SELECT or
the reset combination held. The button is kept from the game until released. A request waits until the scene thread is
parked in its frame wait and the card and warp machine are idle, and is dropped after 120 fields.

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

A scene is allowed on the player's own save only when `g_skip_proven` lists its event, the character, and a hash of the
first 256 bytes at its entry. A row goes on the list after a PC proof on the fast engine from a blank card, with
`SA_SKIP_TRACE=2`: skips at every kind of moment, the saved state's sources and the card after the next save compared
with a run that watched the scene, and the session replayed on both engines. Proven: EV0001 and EV002B (Sonic's first two
scenes), EV0060 and EV0061 (Amy's first two). No movie is proven.

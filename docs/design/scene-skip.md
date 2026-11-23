# Skipping cutscenes and movies with START

START ends a story cutscene, START or A ends a story movie, as in Sonic Adventure DX. On a temporary save (after the
first warp of a session the save file is closed for the session, [warp-machine.md](warp-machine.md); or with the test
key `card=0`) every story movie and almost every cutscene can be skipped. On the player's own save only the cutscenes
of the proven list (below, "The player's own save"); in every other cutscene and in the movies START does exactly
what it did before there: nothing is taken, kept from the game, logged or written. The code is `source/core/game/sceneskip.c` (with
its table `sceneskip_table.c`), the same module on the 3DS and on the PC runner; the replay half is in `replog.c`.

## What a skip writes

All writes are boundary writes through `sa_write`, as the warp machine's are, and each is a `poke:` line in the log.
No guest code is called from C.

- **A story movie:** MOVIE.BIN's player state `0x8CECF044` from 1 (playing) to 4 (stop requested), the intro's own
  stop. The movie ends at its next picture and returns as at a natural end. Before the write the platform runs the
  **stop fence** (`movie_native_stop_fence`): every queued native picture lands, and ahead or deferred decoding turns
  inline until the movie has gone, so no picture can land in a buffer the game has already freed. The game sees the
  same state in every decoder mode.
- **A story cutscene:** what the game's own dormant skip routine `0x8C049A12` writes: a restart frame of ten words
  below the scene thread's stack top (the thread exit, the end function `0x8C049744`, the CPU's GBR, MACH, MACL, seven
  words left as they are, the scene's entry from the descriptor, FR15 to FR12) and the thread's saved stack pointer
  (top - 68). When the scheduler next runs the thread it runs the scene's end function and the common end. For the
  scenes of the repair table one story flag byte more (an unconditional constant the script writes after its first
  wait and the end function does not repeat). A repair row is used only when the scene's code window hashes as listed;
  a row not measured yet keeps that scene unskippable. In this version only Sonic's first scene's row is measured.

## When a press is taken

The press is read on the Dreamcast pad word the game would see (after the replay's input and the warp machine's
neutral pad), before `dc_set_input` and the `input:` line, so a recording holds what the game saw.

- A new edge of START (in a movie also A), with the button seen released since the scene or movie began. Holding START
  never skips. With the default button layout the 3DS B is the Dreamcast A outside menus, so B ends a movie too.
- Only when a skip is possible here: the row is On, the session's card is closed or the scene is on the proven list
  for the character playing (its code window checked at the registration), the story latch is set (game mode
  0x10 seen, not left for the boot, title or menus: attract mode never sets it), the demo flag is clear, the scene is
  registered and not one of the five that never register, and its repair row (if any) has a good code verdict.
- Not while Dreamcast A, B and X are all held (the console's reset combination reaches the game whole), not while the
  3DS SELECT is held; SELECT in the two fields after the press drops the request (START+SELECT quits the app).
- The taken button is kept from the game until released, and further presses until the scene or movie ends; once the
  press is spent without a skip (refused or forgotten) a new press may be taken, and once the scene or movie has
  ended (the event changes, also to none; the movie has gone) the buttons are kept only until released, so START
  pauses and A jumps in the play that follows. After a scene skip the game gets an empty pad until the event changes
  (the game ignores the pad through a watched scene too), for 600 fields at most.
- Before a scene's writes the module checks them against an allow list: the ten frame slots below the stack top, the
  thread's saved stack pointer and the repair's flag byte, with the frame clear of the thread's own words; anything
  else is refused (`skip: ... bug`, `refused bug`) and nothing is written.

## When a request is acted on

At each boundary after the warp machine's writes. A movie request waits through the player's start-up (state 0) and is
dropped once the movie ends by itself (state 2 to 5). A scene request is dropped when the scene changed, the story or
the session no longer allows it, the scene is denied, its code verdict is bad, the registration is stale (the handle
was not seen going from 0 to the descriptor during this scene) or the end function already runs (state 2). It waits
while the warp machine drives (`warp_busy`), while the card library saves, while the session log has no room, before
the registration, while the scene thread runs or the PC is in the thread library, while GBR is not the game's
`0x8C8FFE00`, and while the thread is not parked in the scene script's frame wait (its resume address `0x8C049A8E`; in
a voice load from the disc it waits up to a third of a second). A request is forgotten after 120 fields of waiting
(`refused timeout <reason>`).

## Log and replay

```
skip: frame N press scene EV0001                      the press was taken
skip: frame N scene EV0001 char 0 thread T top P sp S oldsp O pokes 12
poke: frame N w32 ... req 0 scene_skip:frame          (ten of these)
poke: frame N w32 T+16 S old O req 0 scene_skip:sp
poke: frame N w8 8C799861 00 old 01 req 0 scene_skip:flag_01   (a repair row only)
skip: frame N movie
poke: frame N w32 8CECF044 00000004 old 00000001 req 0 movie_skip:stop
skip: frame N refused <why>                           a dropped request (never for a wait)
```

A replay (the PC runner's `SA_REPLAY`, the hardware test's `replay.txt`) never decides from the pad: `replog.c` groups a
record's `scene_skip:` pokes and checks first that the recorded event runs, the handle holds the descriptor, the thread,
its stack top, its state 1 and its saved stack pointer are the recorded ones, the current thread is another, r15 and the
PC are outside the thread and the thread library, and the group has its shape (the ten frame slots, each once). Pass:
all are written (the frame words' old values are leftover stack bytes, not compared). Fail: none is written, `replay
skip MISMATCH frame N <check>` counts as a bad poke and the replay fails instead of writing over a running thread; a
record without its writes (a log cut short) is `replay skip MISMATCH frame N no-writes`. A build before the scene skip
applies the pokes one by one without these checks and the stop fence: a recording with skips replays only on this build
or later. A movie stop is an ordinary poke; the stop fence runs before it in a replay too. Only a "Bug-report recording"
session replays, as before.

## Where it is live

| Where | Live | Why |
|---|---|---|
| The play app, its own sessions | yes, with the two rows (Settings, Game) | |
| A replay | no: the log's records make the writes | a replay never decides from the pad |
| The benchmark build (`SA_AUTOSTART`) | compiled out | its START taps fall inside Sonic's first scene |
| The hardware test | no, and no test key | it plays on the real card |
| The PC runner | only with `SA_SKIP=1`; presses only from the warp script's `skip` command (or `SA_SKIP_AUTO=N`); `SA_SKIP_PAD=1` is refused with `SA_PRESS_START` and `SA_PRESS_START40` | the gates' own START taps never reach it |

Without a press nothing is written or logged, so every state and hash line is as before; the 3DS log gains one line,
`sys: scene skip live|replay|off cutscenes C movies M`.

## The player's own save

A scene may be skipped on the player's own save only when it is on the proven list (`g_skip_proven` in
`sceneskip_table.c`): its event, the character the proof ran with, and a code window (the first 256 bytes at the
scene's entry, hashed once at the registration; none of the 207 scene scripts shares them with another). A row goes on
the list only after the PC proof below, run on the fast engine (the 3DS apps' engine) from a
story start on a blank card, with the proving trace `SA_SKIP_TRACE=2` (`skipb:` every boundary of a scene with the
thread's state and whether it is parked in the frame wait, `skips:` every changed byte of the saved state's sources,
`skipc:` every change of the control byte):

- **Moments by kind:** a skip at the first field a press can reach, at one parked field inside every window between
  two writes of the variables the scene's end function reads (from a watched run with `SA_WATCH`), at the last parked
  field before the end function runs, and a press at the start of a voice load (it must wait and land at the next
  parked field).
- **Against the watched run:** the saved state's sources at full value (story flags, seen bytes, story positions,
  level clears, the record, the lives) equal at the successor's first field and at the first field of control after
  the scene chain; no store into them that watching does not make, none missing but a repaired flag's transient values;
  the events after the scene in the same order; the card after the next save equal byte for byte but 8 bytes: the
  play time and the record's checksum, the file's CRC and the directory's time stamp. Where the session reaches no
  save after the scene (Sonic's opening ends in the Chaos 0 fight), the record's sources are compared instead. The
  store log is per field: the bytes that changed at each boundary, compared after the skip as sets of address and
  value, so the order of the stores, repeats, stores of an equal value and stores undone within a field are not
  seen; what persists is caught by the full-value comparisons and the card.
- **Replays:** the session with the skips, recorded in exact and in fast mode, replays on the interpreter and the
  recompiled engine of its mode with the shadow check, state lines equal to the recording's.

| Scene | Character | Moments | Result (on main `e1610da`) |
|---|---|---|---|
| EV0001 Sonic's opening (with the flag repair) | Sonic | 8 | all equal; no later save in the session (record compared) |
| EV002B Sonic before Chaos 0 | Sonic | 16 | all equal; no later save in the session (record compared) |
| EV0060 Amy's opening | Amy | 19 | all equal; the card after the save: the 8 bytes |
| EV0061 Amy after her movie | Amy | 6 | all equal; the card after the save: the 8 bytes |

Not on the list yet: every other scene (EV0002, EV0003 and EV0006 of the recording play3b need its inputs with the
skips added, a recording of their own, which the runner cannot make: it applies no live skip in a replay), and the
story movies (the design wants three movies measured; only Amy's opening movie was: three presses, the saved state and
the card as watched but the time stamp). The other ten repair rows' code windows are not measured: those scenes stay
unskippable everywhere.

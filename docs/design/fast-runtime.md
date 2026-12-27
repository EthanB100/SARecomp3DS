# The fast runtime

The exact engine emulates every SH-4 cycle, which is too slow on a 3DS. The fast runtime keeps the game's maths exact
(the same handlers, templates and natives) and relaxes only time: device time passes only while the guest waits. The
interrupt-timing study in [step-hash.md](step-hash.md) is why that is safe: the game cares how many fields pass and
what its clocks read, not when within a field an interrupt is handled.

Code: `source/core/fast/fast.c`, `fast.h`, `fast_sync.def`, with hooks in `sh4.c`, `dc_hw.c`, `recomp.c` and `hle.c`.
Both apps start it at boot and run it on the fast set ([fast-generated-set.md](fast-generated-set.md)). With fast mode
off nothing of it runs. `FAST_ENGINE_ABI` (`fast.h`, now 3) must be bumped by any change that stops old fast recordings
from replaying; otherwise `g5600-fast` and `fast-replay` keep their lines ([TESTING.md](../TESTING.md)).

## The model

- Time passes only while the CPU waits. When it waits, `dc_fast_advance` moves the device clock (video lines, TMU,
  AICA posts and with them the RTC, render done, GD DMA end) to the next line where something happens. Fields keep the
  exact engine's line structure.
- The CPU waits at the sync points of `fast_sync.def` (frame, step and render waits, Kamui's table wait, the card waits,
  the movie server, BIOS stubs), at loops the idle detector proves, at SLEEP and at a yield. At a wait loop's head the
  first arrival runs one pass; coming round again with nothing in between lets time pass.
- Interrupts are taken only by the runtime at a stop, and where the code unmasks them (an SR write that clears BL or
  lowers IMASK). Device raises do not set `c->irq_dirty`, so no block leaves because of an event.
- Holly's interrupts become visible one at a time, in raise order, so a second vsync never beats the first one's Maple
  end.
- No compiled code runs in a sync range: `recomp.c` refuses anything that touches one (`fast_sync_touch`) and the
  interpreter stops at the heads. The table is checked against the code at boot; `fast: SELF-CHECK FAILED` names a
  block that ran in a range.
- Yields: after `FAST_YIELD_FIELDS` (2) fields' worth of instructions with no time passing, the CPU parks while a
  field passes. A yield in a wait the table does not list arms the proven waits (below), so that wait parks at once
  from then on. 60 fields of yields in a row still log `an unlisted wait?`: a wait the probe cannot prove.
- Idle-pass skip and the 60 fps option are off in fast mode.

The interpreter, the recompiled engine and the sound thread stop, take interrupts and advance the clocks at the same
instructions, so the runtime is deterministic by itself.

## Movies

With time passing only at waits, a whole movie picture would decode in one field and the next would be empty. So while a
movie plays, time also passes with the CPU's instructions, up to the next event line (`dc_fast_event_lines`), as in the
exact engine. `SA_FAST_MOVIE=off` turns this off for diagnosis.

### Movies: native decoding

In fast mode the movie player's picture call (`0x8CED7F2C`) runs natively (`source/core/natives/movie_native.c`, with
`pl_mpeg_sa.h` generated from `third_party/pl_mpeg` by `tools/packaging/pl_mpeg_sa_gen.py`). It decodes with the
parameters the player already parsed and returns what the game's call returns, for a fixed instruction cost. The
decoder mirrors Sofdec's rounding in both of its motion-compensation modes and refuses any other.

Modes (`movie_decode`; host `SA_MOVIE_NATIVE`): sync, ahead (a worker thread; the DMA that shows the picture and every
state hash wait for it), and on the host deferred and shadow (compares with the game's decoder). The guest sees the same
state in each. The native must never fall back to the game's decoder because the output buffer holds watched code:
what is watched depends on what the recompiler looked up, and the gate `fast-probe` checks that lookups move no state.

## Overlay card waits

The Chao garden module has two card waits of its own (`0x0C901FC4`, `0x0C902004`); without them its save took about 90 s
on a console. They are stop heads and guarded ranges only while their bytes match a signature (`k_ovl_sig`), so another
overlay's code at those addresses still runs compiled.

## Waits the table does not list

A wait missing from `fast_sync.def` used to cost a yield every field: two fields of instructions spinning in the
loop, about 0.23 s of still screen on a console. The Chao garden's saves are such waits: their Quit took 85 to 90 s
before its two loops were listed (above), and its entry save, two more loops on the same status call, took 13.6 s
on a console.

The runtime now finds such waits itself (`fast.c`, "proven waits"). At a yield it asks `idle_probe_pass`
(`idle_skip.c`): run from here in the observing interpreter of the idle-pass skip, does the CPU come back to this
point in exactly the same state, every byte it stored back at its old value, having read nothing outside main RAM but
stopped timers, taken no interrupt, made no HLE call or trap, used no store queue, changed no code, and crossed no
stop point of the table? Whatever the answer, the probe is then rolled back: the CPU structure, the stored lines and
the counters it moved are put back, so asking changes nothing. If the answer is yes, the CPU is in a wait: with no
time passing in fast mode, every further pass would be the same until time passes or an interrupt is taken. The
runtime then probes again `PW_STEP` (a 64th of a field) instructions after time last passed and, proven, parks the
CPU there at once instead of after the budget. The park is the yield's, one field of time, at the same emulated time
(instructions take none), so the wait sees the world at the same moments and ends at the same field. What differs
is the instruction count and where in its identical passes the CPU stands while time passes (an interrupt taken
then returns there): RAM differs only inside the wait, by a few bytes the pass rewrites.

A failed probe at a yield leaves today's behaviour exactly (nothing runs, no slice is cut). A failed probe while armed
disarms; so does a pace wait (the game's frames go on). No probe runs on the movie clock or with
`SA_FAST_AICA=line`, where instructions take time. The proof on the PC (2026-12-04): the second garden entry of a
session, after a warp, as on the console; the same with a written card; the Mystic Ruins garden; the Quit's save with
the two listed loops switched off (`SA_FAST_OVL_OFF=1`): the warp lines, sound RAM and the picture stream equal on
every field, main RAM equal on every field outside the wait, the written card byte-identical; the interpreter and
the fast set's runner equal on every field; `SA_FAST_PROVEN=unsafe` (any return proves) diverges from the first
yield on. The entry save went from 51 yield fields (0.35 G instructions) to 1 (0.02 G). `fast: a proven wait at
...` in the log names each wait parked this way; the report line `fast: proven waits:` counts parks and probes and
the reasons of the probes that proved nothing. The gate `proven-waits` keeps this proof ([TESTING.md](../TESTING.md)).

On the 3DS the config key `proven_waits=0` turns the rule off ([CONFIG.md](../CONFIG.md)); the log's first lines
say `sys: proven waits` and `fast: proven waits on` or `off`. A replay's checkpoints hash the CPU with its instruction
count, which the rule changes inside a wait, so a replay runs in the state its recording names (that `fast: proven
waits` line; a log made before the rule has none and replays with the rule off), on the 3DS and on the PC alike.
`SA_FAST_PROVEN` on the PC overrides it.

## Known behaviour and open items

- Menu input can reach the game one logic step later than in the exact engine, because menu polls come every other
  field and their phase depends on earlier load times.
- Act-change loads count as gameplay for the scene classifier, so they log `YIELD IN GAMEPLAY`.
- The card gets the same writes as in the exact engine; its hash differs by the time stamps.
- The hang report has no fast-runtime state.

## The real-time sound clock

With the emulated clock the AICA makes sound only as fast as game time passes, so below full speed the sound cuts in and
out. The app's default `audio_clock=real` gives the sound chip its own clock (`source/core/sound/aica.h`, "the
real-time sound clock"; 3DS `audio.c`; host `rtsim.c`). The worker runs the ARM7 and AICA by wall time
(`aica_rt_worker`), keeping `audio_ms` queued at exactly 44.1 kHz; the SH-4 never waits for its time. SH-4 stores to
sound RAM go into its queue in order, and the driver's mailbox window is published after every chunk. After
`audio_hold_ms` of wall time without game time passing (a load) the sound fades and holds. Below half speed the ADX
feeders cannot keep up, so a channel entering a stream block without new data is muted until data arrives (music, speech
and films: a ring in sound RAM that the game refills while it plays).

A stream is told from an ordinary sound by what it is (`rg_enter` in `aica.c`): new data comes into a loop lap after
lap while one channel goes on playing it, without a new key-on. Four laps' worth of such data (0.9 s of music) mark
the loop's blocks; one lap is enough where the loop has the very shape of a known ring (format, start and end), which
speech has once music has played (0.8 s). A lap without new data sets the count back, and only a channel that plays
the very same loop is muted there. A stage load fills the ordinary sounds anew too, but they are keyed on again before
they are heard again. Up to 0.5.0 every block filled anew and then played 16 times in a session counted as a stream.
Some sounds lie at the same place in every stage (Sonic's jump, spin and Spin Dash, for example): after 16 loads in which
it was played, of whatever stages, such a sound was heard once a load and then no more, for as long as the app ran. In
test sessions the first one went missing between the 17th and the 49th place, depending on the characters and places.
`tests/stream_mute_check.c` has both sides: every ordinary sound whole, every stream muted exactly where it ran dry. A
stream is not known as one before it has played that long once since the app's start: until then a stall can still
repeat a piece of it.

When the player leaves the game (HOME, the lid, the Menu) the sound does not wait for that hold (`audio_quiet`; "Quiet" in
`audio.c`). libctru stops the DSP at HOME and with the lid closed, and starts it again at the very sample where it stood:
what was queued came back at full level out of silence, a crack. So the worker fades the queue out in place, fills it with
silence and makes nothing more until the game's first sign of life after the way back; the new sound fades in behind the
silence. As the sound side stands still meanwhile, its music's rings do not run dry either: before, the music was silent for
up to a lap of them, 0.19 s, after most visits to the Menu.

Such a session is not repeatable: its engine line ends in ` sound=real`, replay paths refuse it, and every replay,
including the hardware test's, runs the emulated clock (`fast_audio_clock_real`). So only the app's own `aud:` lines show
how the real-time clock behaves on a console.

## Host switches

`SA_FAST=1` (or `SA_FAST_FROM=f`, `SA_FAST_FROM_E=n`) runs fast mode on the host; `SA_FAST_PROVEN=0` turns the proven
waits off (today's yields, for A/B runs) and `SA_FAST_PROVEN=unsafe` makes any return prove (a negative control whose
runs must differ); `SA_FAST_OVL_OFF=1` drops the Chao garden's two listed card waits; `SA_FAST_EPOINTS=1` makes the frame
and step waits heads, as `present_early` 2 and 3 do in the 3DS apps (for the gates
`EXTRA_CFLAGS=-DHOST_FAST_EPOINTS=1`: every line must stay); `SA_MOVIE_NATIVE`,
`SA_AUDIO_CLOCK=real`, `SA_LOOKUP_PROBE` and the diagnosis switches are listed in [TESTING.md](../TESTING.md). A fast
run with `SA_FRAMELOG` writes `engine: fast <abi> ...`; `SA_REPLAY` of it runs in fast mode and refuses another abi.

`SA_FAST_YIELDS=1` gives every yield a line (`fast: yield at ...`); without it a stretch of them has one, or in gameplay
the first 200 do. Two runs whose steps are not equally long (the work of a step that is not drawn left out or not) are cut
at other instructions, so a field may differ at any yield of a level load, and a comparison by fields needs the place of
each.

`SA_FAST_WATCHDOG_MS=ms` sets the watchdog, which logs a field that takes longer (2,000). On the PC it counts the emulation
thread's processor time (`source/platform/host/threadtime.h`), so other programs that fill the PC make no line.

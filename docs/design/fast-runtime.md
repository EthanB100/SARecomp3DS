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
  field passes. 60 fields of yields in a row log `an unlisted wait?`, which is how a missing sync point shows.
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
feeders cannot keep up, so a channel entering a stream block without new data is muted until data arrives.

Such a session is not repeatable: its engine line ends in ` sound=real`, replay paths refuse it, and every replay,
including the hardware test's, runs the emulated clock (`fast_audio_clock_real`). So only the app's own `aud:` lines show
how the real-time clock behaves on a console.

## Host switches

`SA_FAST=1` (or `SA_FAST_FROM=f`, `SA_FAST_FROM_E=n`) runs fast mode on the host; `SA_MOVIE_NATIVE`,
`SA_AUDIO_CLOCK=real`, `SA_LOOKUP_PROBE` and the diagnosis switches are listed in [TESTING.md](../TESTING.md). A fast
run with `SA_FRAMELOG` writes `engine: fast <abi> ...`; `SA_REPLAY` of it runs in fast mode and refuses another abi.

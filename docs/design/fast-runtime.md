# The fast runtime

The fast runtime runs the game with untimed fields on the exact generated tables. Its rules come from the
interrupt-timing study ([step-hash.md](step-hash.md) section 7), made to run on every engine. The
plumbing of the 3DS apps is [fast-apps.md](fast-apps.md), the gameplay check [FASTCHECK.md](../FASTCHECK.md).
Code: `source/core/fast/fast.c`, `fast.h`, `fast_sync.def`; hooks in `sh4.c`, `dc_hw.c`, `recomp.c`, `hle.c`; the host
runner's switches in `source/platform/host/main.c`; the 3DS apps turn it on at boot
(`source/platform/3ds/main.c`, unconditionally). The 3DS apps run it on the untimed generated set
([fast-generated-set.md](fast-generated-set.md)) instead of the exact tables, which gives the same gate lines.

The rule: the game's maths stays exact (every instruction runs on the same handlers, templates and natives),
only time is relaxed. With fast mode off nothing of it runs: the exact gates are unchanged, and a 3DS build without
`-DSA_FAST_BUILD` (the exact engine's 3DS builds, no longer made) does not even compile it (`FAST_RT` is 0 there).

## Current state

Sections 1 and 2 describe the runtime, section 3 says how it is checked, section 4 lists known behaviour and open items,
section 5 is the real-time sound clock.

- **The runtime is in both 3DS apps.** `main.c` starts it at boot and logs `sys: fast runtime on (engine abi
  3)`. The engine abi is **3** (`FAST_ENGINE_ABI` in `source/core/fast/fast.h`: 1 the runtime, 2 the movie clock, 3
  native movie decoding). The host gate lines of the current engine: `g5600-fast` ends in `state 5599 C8B6BF06 3188D6F2
  878A2FE6 pc 8C051794 ta EE462321 ex A054FC2F` (`G5600_FAST_LAST` in `tools/gates.sh`), and `fast-replay` gives 10 of 10 checkpoints on both engines with the card end hash `D5C27203`.
- **The speed switches do not change the runtime's rules.** The render job's deferred display-list parse (`ta_defer`),
  the direct, call and return links between generated blocks, and the fused model draw are exact: the two fast gates
  above give the same lines with all of them on ([fast-apps.md](fast-apps.md);
  [fast-generated-set.md](fast-generated-set.md) sections 6-8).
- **The runtime has run on the console** in the hardware test replaying a recorded play session; the results
  are in [fast-apps.md](fast-apps.md).
- **The real-time sound clock (section 5)** is the play app's sound clock. A replay always uses the emulated clock
  (section 5, "Why the test build still cuts out"), so the hardware test cannot test it.
## 1. The model

- **Time passes only while the CPU waits.** The device clock (the video lines and their interrupts, the TMU, the
  AICA's posts and with them the RTC and the sound status, the render-done countdown, the GD DMA end) stands still
  while guest code runs. When the CPU waits, it passes event by event: to the next line where something happens
  (the field's HBLANK, VBLANK_OUT and VBLANK_IN lines, the render done, a pending GD DMA end, the field end), in one
  call (`dc_fast_advance`: the timers and the sound side get the lines' cycles at once, which is the same as line
  by line). A field keeps the exact engine's line structure (lines 0-524 in NTSC) and ends when the clock passes its
  last line, which can only happen while the CPU waits. The platform still calls `dc_run_frame` once per field.
- **Where the CPU waits** (a stop): the sync points of `source/core/fast/fast_sync.def` (frame, step, render, Kamui
  table and the 24 card waits, the movie server, the BIOS stubs), a loop the idle detector proves, SLEEP, and a
  yield (below). At a wait loop's head the first arrival runs one pass; coming round again with no interrupt, no
  time and no other sync point in between lets time pass to the next event (the untimed-mode rule). The movie server lets
  time pass to the next event (at most 64 lines) whenever it comes round again; a BIOS stub called again lets one
  line pass; an idle loop one line.
- **Interrupts are taken only** (1) by the runtime at a stop, and (2) where the code itself unmasks them: an SR
  write that clears BL or lowers IMASK (`ldc sr`, `rte`), as the hardware does for an interrupt that was pending
  while masked (MOVIE.BIN's vsync hook needs it). In fast mode the device raises (`holly_raise`, the TMU,
  the IML/ISTNRM writes) do not set `c->irq_dirty`, so no block, chain or native leaves because of an event.
  Completions the code raises (Maple, TA list ends, CH2, AICA and GD DMA ends) are therefore taken at the next
  unmask point or stop; the vsync handler's own Maple end is taken at its `rte`.
- **Holly's normal interrupts become visible one raise at a time, in raise order**. A raise whose bits an IML register
  enables waits while an enabled bit raised before it is still visible (its handler has not cleared it); bits no IML
  enables are visible at once. A later completion never overtakes an earlier one whatever their bit order, and a second
  vsync never beats the first one's Maple end (U1). A guard releases everything when the guest reads ISTNRM 8 times
  without the visible bits changing (a poll with interrupts masked). The render done needs two lines of device time, so
  it always comes after the completions the code raised (otherwise the render done and the list ends would arrive in one
  handler pass).
- **No compiled code runs in a sync range.** `recomp.c` refuses every generated block whose code touches a range, every
  native or block starting in one, and every function-tier function with such a member. The ranges run in the
  interpreter, whose per-instruction test (one filter bit, `fast_head_maybe`) stops at the heads. The sync table is
  checked against the code at boot (`fast: sync table: ...`; an entry whose code is not PAL v1.003's is dropped and
  logged), and the self-check logs which engine owned each range in the exact engine and that none owns it in fast mode
  (`fast: self-check: 30 ranges ran compiled or native code in the exact build, 0 in fast mode`; the first number
  depends on the tables and natives of the build, a console run logged 15; the second must be
  0, and `fast: SELF-CHECK FAILED` lines name a block that ran in a range).
- **Yields.** After `FAST_YIELD_FIELDS` (2) fields' cycles of instructions without any time passing (a long load, a
  movie decoding), the slice ends (the exact engine's slice mechanism: every engine ends it on the same instruction) and
  the CPU parks where it is while one field of time passes; interrupts are taken at the park and their handlers' `rte`
  back to it stops the CPU again. Two fields of instructions because a heavy gameplay frame runs its two steps back to
  back (about one field of instructions) after waiting a field in the render wait; one field of time because two vsyncs
  at one park lost the boot movie's one-field START. A yield in gameplay is logged (`fast: YIELD IN GAMEPLAY`) and
  counted.
- **The wall-time watchdog changes no guest state**: with a platform clock it logs a field that runs longer than
  `g_fast_watchdog_ms` (3DS 500 ms, host 2,000 ms, `SA_FAST_WATCHDOG_MS`).
- **Field ends outside the waits**: every field end where the CPU is not parked at the frame, step or render wait is
  counted; in gameplay (the scene classifier, `scene.h`) it is logged with the PC and PR.
- **Switching from exact to fast** needs no phase rule: both modes keep the same line clock. Between fields
  (`fast_start`, host `SA_FAST_FROM=f`), or inside a field (`fast_switch_request`, host `SA_FAST_FROM_E=n`): the exact
  line loop stops the slice right after E point n's instruction and hands the rest of the field, from the line it is on
  (started, not ended), to the fast runtime. Every event of that field comes exactly once.
- **Sound S1** (the emulated sound clock: the hardware test's default, every replay, the host's default). One
  post per advance; an SH-4 read of the sound side waits for the worker to finish what was posted (as before). The play
  app runs the **real-time sound clock** instead (section 5). `SA_FAST_AICA=line` (pass A, host): the sound
  side also advances by the CPU's own instructions, a line's cycles per line's worth of them (the TMU and the video
  clock do not).
- **Idle-pass skip and the 60 fps option** are off in fast mode (the 3DS apps refuse `fps60`).
- **Movies: the movie clock** (engine abi 2). The movie decoder is CPU-bound in the exact engine: every
  movie field runs one field of instructions (96% of it in the movie decoder's kernels), and Sofdec holds and drops
  about 3% of pictures to follow its clock, the ADX audio position (pictures flip only at vsync, in MOVIE.BIN's vsync
  hook 0x8CECFA68). With time passing only at waits, a whole picture (5-9 M instructions) decoded in one field and the
  next field ran about 0.1 M: on the console the time per picture followed each picture's cost, and each movie start
  filled the decoder's queue in two 200 ms fields (a console run: 24.3 M instructions in field 207). So while a movie plays
  (Kamui's vsync callback 0x8C8A2EFC lies in MOVIE.BIN and MOVIE.BIN's bytes are at its two sync entries; latched at
  each field's start), time also passes with the CPU's instructions, as in the exact engine: the CPU runs at most to the
  next event line (`dc_fast_event_lines`), those lines pass in one `dc_fast_advance`, and what they raised is taken
  there, as at an exact slice end (so the vsync hook runs in the middle of a decode, as in the exact engine). The waits
  still let time pass to the next event (the server's idle passes cost nothing); any time that passes takes its lines
  off the account. About 3-6 advances a field. A movie field never runs more than one field of instructions, no yield
  happens in a movie, renders come every 2 fields at the exact engine's fields, and the pictures are the exact engine's
  (the same number of distinct pictures; 96-98% of exact's sequence in order: a drop can land on a neighbouring picture,
  because exact spends instructions in idle server passes that the fast runtime skips).
- **MOVIE.BIN's sync entries are checked** (`overlay_matches`): the FNV-1a hash of their first 16 bytes (the server's
  register pushes at 0x8CECF91C, the thread loop at 0x8CECF9FA, read from movie1 and play3b RAM; the
  source keeps the hash, not the bytes, as `movie_native.c` does for its hook points); other bytes there are no stop
  (logged once).
- **Overlay card waits.** The Chao garden module has two memory-card waits of its own, overlay code run
  at 0x0C901FC4 and 0x0C902004 (`H: jsr @r13` with r13 the backup library's status call 0x8C603324, then `tst
  r4,r4 ; bt done ; bsr` an error check `; tst r0,r0 ; bf H`, 16 bytes each): its save, at a garden's Quit (and very
  likely its exits and the Chao transfer). They are not of 1ST_READ's `cmp/eq #-1` shape, so neither the table nor
  the boot scan knew them: each field of the save passed only by a yield, 6.67 M instructions without a wait, and a
  garden's Quit took 383 fields at 4.3 a second on the console (about 90 s of still, silent screen; the warp as
  another character quits through a garden, so every such warp from a stage met it). Both loops are now waits of
  the runtime while their bytes are in RAM, recognised by the FNV-1a signature of their 16 bytes, the same in all
  three gardens (`k_ovl_sig`: 0x8C901FC4 `A6ADBC76`, 0x8C902004 `07F99E36`): `table_build` adds them as `FS_WAIT`
  stop heads with the overlay flag, and `fast_sync_touch` treats their 16 bytes as a sync range (a "guarded range")
  while the signature matches, so `recomp.c` refuses every block that touches them and the interpreter, which stops
  at the head, runs them (`fast: overlay card waits: 2 stop heads and guarded ranges (the Chao garden's save),
  byte-checked`). The refusal is needed: the installed fast set (`feb73173`) has blocks with the loops' own bytes
  (0x0C902004 +4 and the rest of both loops, 16 blocks), which ran the loops compiled, out of the head's sight. A
  refusal at a PC inside a guarded range is kept (front cache, second level) only as long as a lookup that no
  variant matched is: `recomp.c` watches the PC's first word, so other code loaded there is looked up again.
  Another overlay's code at those addresses (the set has blocks of another overlay over 0x8C901FF6-0x8C902017) runs
  as before, compiled; a plain range in `fast_sync.def` would refuse it whatever is loaded, against the set's
  "never refused" contract. No direct-link target, return link or function-tier member touches the two ranges (a
  refused link target would turn the set's direct links off). The FS lines belong to the next regeneration, which
  cuts blocks there; the signature guard stays. The garden's Quit now takes the same 383 fields with 3 yields
  instead of 360 (0.03 G instructions instead of 2.41 G; about 6.5 s on the console), on the interpreter and on the
  fast set alike, with main RAM and the card equal after the save and the TA stream and sound RAM equal on every
  field. A stretch of yields that lasts 60 fields outside a movie is logged once (`fast: yields for 60 fields in a
  row, now at ...: an unlisted wait?`), so such a wait shows in the log.
- **Movies: native decoding** (engine abi 3; code `movie_native.c/.h`, decoder `pl_mpeg_sa.h` generated by
  `tools/packaging/pl_mpeg_sa_gen.py` from `third_party/pl_mpeg`). In fast mode CRI MPV's picture call `0x8CED7F2C` runs
  natively (both engines; the interpreter checks the PC): the slices it is handed are decoded with the parameters SFD
  already parsed into the MPV handle, the picture goes to the output buffer as 384-byte macroblocks, and the call
  returns what the game's does (bytes consumed, picture info, r0 = 0) for a fixed 1,000 instructions. SFD keeps its
  demux, queue, drops, A/V sync and START. The decoder mirrors Sofdec's rounding (motion compensation's parity chain,
  dequantisation, DC-only blocks): against the game's decoder (host shadow mode) movie1's 3,311 pictures differ by 7
  levels at most, PSNR at least 52.25 dB. **Two motion-compensation modes:** the MPV handle's word at
  `+0x184` is 1 for the boot movies (320x448) and 0 for the three story movies seen (Amy's and Knuckles' openings and
  the one before Red Mountain 3; 320x240, 30 pictures a second); the other five story files (`SA1_600`, `SA3_600`,
  `SA6_600`, `SA7_300`, `SA8_600`) are of the same kind and assumed to be 0 as well, not yet seen. The second mode
  averages a two-dimensional half-pel over the four pixels ((a + b + c + d + 2) >> 2) where the first takes the pixel
  and its lower-right neighbour, and its pictures follow an accurate IDCT (`plm_sa_idct_flt`, single precision)
  closely. Both are measured behaviour (`pl_mpeg_sa_gen.py`'s header); the call takes both and refuses any other
  value. The three story movies against the game's decoder (host shadow mode, 1,474 pictures): every
  motion-compensated pixel equal, PSNR at least 78.37 dB (mean 87.4), 2 levels at most; before, these movies ran the
  game's decoder as generated code (about 8 pictures a second on the console). Modes (`g_movie_native`): sync
  (inside the call), ahead (a worker thread; the
  CH2 DMA that shows a picture, every state hash and the fourth field after it wait for it), deferred (host test:
  decoded at those fences, the buffer poisoned until then; equal to sync on every state column but RAM, and on RAM at
  the end), shadow (host). The guest sees the same state in sync, ahead and deferred. 3DS: `movie_decode`, `movie_core`
  (`docs/design/fast-apps.md`); a `movie:` log line per movie. The worker on core 1 needs the app's core-1 CPU-time
  limit at `core1_limit`; that limit is raised only while a movie plays (hook `movie_native_set_busy_hook`), because 80%
  for the whole session cost the game 7% (`docs/design/fast-apps.md` "Core 1").

Deterministic by itself: the interpreter, the recompiled engine and the sound thread stop, take interrupts and
advance the clocks at the same instructions. The CPU hash of a state line includes the queued raises in fast mode.

## 2. Host switches

| Switch | Does |
|---|---|
| `SA_FAST=1` | fast mode from the first field |
| `SA_FAST_FROM=f` | exact to field f, fast from there |
| `SA_FAST_FROM_E=n` | with `SA_STEPHASH`: exact up to E point n, fast from its instruction on (the check's R2 segment start) |
| `SA_FAST_AICA=line` | the sound side advances by the CPU's instructions too (pass A, above) |
| `SA_MOVIE_NATIVE=game\|shadow\|sync\|ahead\|deferred` | native movie decoding (default: sync in fast mode, the game's decoder otherwise); shadow compares every picture with the game's (`mnpic` lines, a summary) |
| `SA_FAST_WATCHDOG_MS=ms` | the wall-time watchdog's limit (logging only) |
| `SA_FAST_HQ=0` | diagnosis: no raise queue (every raise visible at once) |
| `SA_FAST_SAMPLE=a-b` | diagnosis: in fields a-b, a PC sample every 10,000 instructions (`fast: sample` lines at the end) and a line per stop and time step (`ftrace:`) |
| `SA_LOCKDBG=a-b` | diagnosis: the step lock's mode and pad per field |
| `SA_FAST_MOVIE=off` | diagnosis: no movie clock (the abi 1 timing in movies; not for recordings) |
| `SA_LOOKUP_PROBE=clinks\|links\|table/N\|pc,pc,...` | test (any mode, recompiled engine): at field starts after a field without a code write (`SA_LOOKUP_PROBE_ALL=1`: every field) those PCs are looked up and the answers thrown away; only the lookups' side effects (the code watch) stay. The state lines must not move (section 4, item 6; gate `fast-probe`) |
| `SA_MOVIELOG=path` | any mode: per field the instructions (native, the SHC division natives), the renders with a content hash of their textures and their place in the field, and in fast mode how the field ended, yields, poll stops, advances and lines (`movielog.c`; `tools/reports/movie_pace.py` compares two) |

A run in fast mode with `SA_FRAMELOG` writes `engine: fast <abi> exact fast` into its log; `SA_REPLAY` of such a log
runs in fast mode by itself, refuses another engine abi (`FAST_ENGINE_ABI`, `fast.h`) and refuses `SA_FAST=0`. An
exact log in fast mode replays (it cannot match its checkpoints; `SA_STEPLOCK` locks the input per step). The
summary has a `fast:` line (fields; stops by kind; interrupts taken by the runtime and at unmask points; advances
and lines; yields and those in gameplay; field ends outside the pace waits and those in gameplay; watchdog lines).

The real-time sound clock (section 5) on the host:

| Switch | Does |
|---|---|
| `SA_AUDIO_CLOCK=real` | fast mode only: the real-time clock, simulated deterministically on the SH-4 thread (`rtsim.c`); starts with fast mode (also after `SA_FAST_FROM_E`); `rtsim:` lines every 600 fields and a summary; a `SA_FRAMELOG` gets `engine: ... sound=real` and is refused by `SA_REPLAY` |
| `SA_FAST_THROTTLE=p` | the simulated wall clock: a field of `SA_RTSIM_IREF` (940,000) instructions takes 100/p field times (heavier fields longer; never faster than full speed at a field's end). `SA_FAST_THROTTLE=75` gives Emerald Coast gameplay about 50% |
| `SA_RTSIM_GD_US=us` | wall time per disc sector read (default 250) |
| `SA_RTSIM_DEPTH_MS`, `SA_RTSIM_HOLD_MS` | the output queue's depth (90) and the hold threshold (250) |
| `SA_RTSIM_THREAD=1` | the 3DS arrangement in real wall time instead (not deterministic): `aica_rt_worker` on a thread, a DSP model playing 44.1 samples a millisecond, the SH-4 slept to `SA_FAST_THROTTLE`; `SA_RTSIM_STALL=f:ms,...` stalls after field f |
| `SA_STREAMCHECK=1` | any clock: the streamed-sound check (`aica.c`): ring blocks a channel plays again without new data ("stale"), the rings found, by scene |

Gates (`tools/gates.sh`, optional, not in the default list): `g5600-fast` (the g5600 run in fast mode, interpreter ==
recompiled == sound thread, equal to `build/host/si_fast.txt` or written there; last line `G5600_FAST_LAST`, which is
`state 5599 C8B6BF06 3188D6F2 878A2FE6 pc 8C051794 ta EE462321 ex A054FC2F` for engine abi 3), `fast-replay` (play3b in
fast mode, step-locked to an exact run, recorded and replayed on both engines: 10 of 10 checkpoints and the same card
end hash, `D5C27203`) and `movie-pace` (the boot movies of play3b and movie1 with `SA_MOVIELOG`;
`tools/reports/movie_pace.py`'s targets). Any change to the core or to the generated fast set has to keep the first two
as they are, unless the change is meant and bumps the engine abi.

## 3. What is checked

The gates of [../TESTING.md](../TESTING.md) check the runtime on every change: `g5600-fast` (interpreter == recompiled ==
recompiled with the sound thread on all 5,600 state lines, against `G5600_FAST_LAST`), `fast-replay` (a recording made
in fast mode, step-locked to an exact run, replayed on both engines: every checkpoint and the card), `fast-probe` (the
lookups do not change the guest state) and, with fast mode off, the exact gates. `tools/research/fastcheck.py` compares
the game state at every logic step with the exact engine's ([../FASTCHECK.md](../FASTCHECK.md)): on a recorded
session's six gameplay segments (10,915 E points) players, objects, task lists, heap, rand and game data equal the exact
engine's at every E point, and the other differing regions are the known benign ones (the save's RTC copy, `snd_mgr`,
the peripheral word, the movie leftovers in free memory, stack transients, the masked library state). The attract
demos play out with the exact engine's lengths in fast mode.

## 4. Known behaviour and open items

1. **Sound S1 will wait on the console.** On Chaos 0 (`SA_FAST_SNDPHASE=1`): 2,074 status reads in 1,288 fields, all in
   the field's fourth eighth (the vsync handler), 1,037 of them after 263 or more lines of newly posted audio. So the
   first read after each vsync waits for the worker to compute most of a field of audio (measured: about 5.1 ms of
   worker time a field). Measure `where:` snd on the hardware test; if it shows, S2, or posting a wait's audio
   when the wait begins (the worker then runs while the platform presents; sound commands a field late). It
   did show on the console: with the worker sharing core 2 with the render job and the helper threads the main thread
   waited 83.2 ms a second for it (28.7 ms a second before); the apps' thread layout moved the worker to core 3 and the
   helpers to core 1 (`docs/design/fast-apps.md` "Core 1"). The play app does not have S1 at all: its real-time clock posts
   no time and never waits for the worker's time (section 5). The test build still has S1 (emulated clock) in every
   replay, so its numbers carry these waits.
2. **Maple polls in menus are every other field,** and their phase against the steps depends on how many fields the
   loads before took: a menu input can reach the game one step later than in exact (seen in play3b's step-locked run,
   menus only). The exact engine has the same dependency on its own load times; not visible.
3. **Act-change loads count as gameplay** for the scene classifier: play3b and az-0001 yield three times in Emerald
   Coast's act change (PRS, Kamui copy), logged as `YIELD IN GAMEPLAY`. The exact engine runs that load inside a step
   too (an E-point gap of 10 fields). No yield in any running level.
4. **Card:** the same block writes as exact (play3b 240); the end hash differs (save time stamps). Bytes not compared.
5. Not done: the hang report's fast state; fast-to-exact islands. (MOVIE.BIN's bytes for the
   overlay sync entries: done with the movie clock, section 1.)
6. **The guest state depended on the code watch (fixed).** The movie native
   (`movie_native.c` `mn_call_job`) refused a picture whose output buffer held a watched code word (`ram_unwatched`, the
   rule of the exact natives) and let the game's decoder run it. For an exact native that refusal changes nothing, but
   the game's decoder is not this decoder: other pixels (up to 7 levels), about 6.7 M instructions instead of `MN_COST`
   (1,000), and the next pictures fall back too until an I picture (`g_have_ref`). Which words are watched depends on
   what the recompiler looked up since they were last written (the interpreter watches nothing), so:
   - **attract1 in fast mode** (no input, nothing added): the boot movies' second showing (field 33,293, after three
     demo pairs whose stage and event code lay in the pictures' buffers) decoded 6 pictures with the game's decoder on
     the recompiled engine and none on the interpreter: **interpreter != recompiled from field 33,117**;
   - the first call-link version's own lookups watched one word at 0x0CB8135A: 44 of the boot movie's 54
     pictures went to the game's decoder and g5600-fast moved at field 207;
   - so the function tier (`functier`), a native set and anything else that adds or removes lookups
     could move a movie's pictures and everything after them. `calllink`, the front-cache size, `ta_defer` and the
     direct links do not change what is watched (a call-link entry is a copy of a lookup's answer; a re-lookup watches
     the same words again; the link targets lie in code no overlay replaces).

   The fix: the native decodes whatever is watched and tells the code watch about its host stores
   (`mem_code_write_range` over the picture, the handle's 48 bytes, the descriptor and the consumed count, as a DMA
   does; a picture over watched code is finished at the call in ahead mode). `mn_call` also compares MOVIE.BIN's bytes
   again (the front cache keeps its entry until a code write, and those bytes are not watched; the interpreter's way
   compares them every time). The gates' lines did not move (neither run had such a fallback); attract1 to field 33,500
   is now interpreter == recompiled. Host test: `SA_LOOKUP_PROBE` (section 2), gate `fast-probe`.

## 5. The real-time sound clock

The play app's sound clock. It is checked on the host (simulated) and in Azahar (below); on the console it is the clock
of every play session, and the `aud:` line counts its gaps ("How to test it on the console", below).

With the emulated clock on a console the sound was on for about half a second, then off for half a second, whenever
the frame rate was below 30. With the emulated clock the AICA makes half a second of sound per wall second at half
speed, and the output queue runs dry, refills and fades in over and over. A Dreamcast's sound chip has its own clock;
the play app now gives it one too (config `audio_clock=real`, its default; the hardware test keeps
`emulated`).

**As built** (`aica.h`, `aica.c` "the real-time sound clock"; 3DS `audio.c`, `main.c`; host `rtsim.c`):
- The sound worker (core 3, else 2, else 1) runs the ARM7 and the AICA by wall time (`aica_rt_worker`): whenever less than the target
  (`audio_ms`, 90 ms) is queued at the DSP it makes 512 samples, in chunks of 64, and queues them at exactly 44.1 kHz
  (no rate control). The SH-4 posts no time (`aica_post` keeps only the RTC's emulated sample clock and a beat count)
  and never waits for the worker's time (no S1 sync).
- SH-4 stores to sound RAM go into the worker's queue in program order. The driver's mailbox and status window (sound
  RAM 0x13000-0x13FFF, nearly every SH-4 sound read) is published by the worker after every chunk (a two-buffer
  seqlock: a state between two samples, never torn); an SH-4 read takes its own not yet applied stores from its own
  record and the rest from the copy. Every other access (registers, other sound RAM reads, the AICA DMA as a whole)
  takes the sound side with a lock, waiting at most one chunk, applies the queued stores and works on the current
  state; `mem_phys_ptr` gives no sound-RAM pointer in this mode. AICA interrupt requests are taken at `aica_post`,
  i.e. where the fast runtime lets time pass (SA enables none).
- **Holds:** when the SH-4 has not let time pass for `audio_hold_ms` (250) of wall time (a disc load: the console's
  540-750 ms fields), the worker makes a 6 ms fade-out piece and stops the clock; the next beat starts it again with a
  60 ms fade-in. The queue running dry while not held is an underrun (6 ms fade-in).
- **The stream mute:** the ADX streams are three 16 KB PCM16 rings at 0x1F3F40, 0x1F7F80 and 0x1FBFC0 (186 ms each),
  refilled by the SH-4's AICA DMA. Their feeders (CRI's ADX server, the movie player) decode as much as the play
  position moved, at most a bounded amount per call, so below about half speed they cannot keep up with a wall-time
  clock, and the channel would replay up to 186 ms of old data. Stopping the clock until the ring is refilled was
  tried and deadlocks (the feeders then see no progress and decode nothing: the boot movie stalled). So the clock goes
  on and a channel that enters a ring block without new data since its last pass (a block refilled on 16 or more
  passes is a ring block) is muted with a 64-sample ramp until it reaches new data. Output only: no register,
  position or envelope changes.
- `sys: fast config ... audio_clock real(default)`, `sys: audio_clock real: ...` and the engine line's ` sound=real`;
  such a recording is refused by the fast replay path (3DS and host), and a replay always runs with the emulated
  clock. The `aud:` line in this mode: queued ms per second, depth, underruns, holds, fade-ins, muted ring entries,
  window reads, the SH-4's waits for the lock, the AICA DMA, and at its end the late puts (`late`), the wall time in
  the producer's chunks of 64 samples (`busy`, `piecemax`, `stalls`: chunks over 3 ms, `stallms`: their time) and the
  3D slider (`slider3d`); `docs/CONSOLE_TESTING.md` says how to read them. An underrun is counted where the worker
  finds the queue empty: before it makes 512 samples (`rt_depth`) or when it queues the 512 it made
  while the queue ran out (`rt_put`); both fade the next sound in over 6 ms. The worker sees the DSP's state as of the
  DSP's last frame (libctru's ndsp thread reads it once a frame), so both see only gaps of about one DSP frame (4.9 ms)
  or more. A put that finds less than one DSP frame of sound left at that frame is counted as `late` instead (a
  shorter gap is likely; an estimate, no fade).

**Why the test build still cuts out.** In console runs the sound cut out in the hardware test for about half a second, again and again, while the bottom screen showed about 30 fps. At 40-45 fps and
above it was fine. (These were scenes the game draws at 60 pictures a second, so 30 on the bottom screen means
about half speed. The bottom-screen fps is the finished pictures per wall second, not the work fps.) This is expected
and says nothing about the real-time clock:
- The test build plays `replay.txt`, and **a replay always runs with the emulated clock.**
  `fast_audio_clock_real()` (`source/platform/3ds/fastapp.c`) answers "emulated" whenever `replay.txt` is going to
  be replayed, even if `audio_clock=real` is in `config.txt` or in the run file. (The hardware test's default is
  `emulated` anyway; only when `real` was asked for does the log say `sys: audio_clock emulated: replay.txt is replayed
  (a replay needs the emulated clock)`.) The reason: with a wall-time clock the game reads the sound side's state at
  other moments, so a recording could not be replayed exactly (`fast_replay_refusal` refuses a `sound=real` recording
  for the same reason).
- The emulated clock makes only as much sound as the game's own time passes. A game at half speed makes half a second of
  sound per wall second, the DSP's output queue runs dry, the sound fades out and in again: the same symptom that led
  to the real-time clock.
- So the test build cannot show whether the real-time clock works on the console. The run files do not change this: a
  run file that asks for `audio_clock=real` gets the emulated clock in a replay and the log line above.

**Where the real-time clock is checked.** On the host: simulated deterministically (`rtsim.c`,
`SA_AUDIO_CLOCK=real`) and as a thread test (`SA_RTSIM_THREAD=1`), see "Checked on the host" below. In Azahar: the
hardware test with `audio_clock=real` and a refused dummy `replay.txt` (so that it did not replay), below. On a
console: the app's play sessions.

**How to test it on the console** (optional). Install `sarecomp3ds.cia` (the app) with FBI. Turn the log on first (the
Menu, Settings, Log, Session log) and restart the app. Let the intro movies play (about 2 minutes: smooth, sound in
step), press START at the title, and play Emerald Coast for a few minutes. The bottom console says "Audio: ndsp ready, real-time sound clock" at start. Afterwards
`sdmc:/3ds/sarecomp/log.txt` has the evidence:
`sys: audio_clock real: the sound side runs by wall time on the worker; this session is not exactly replayable`,
`engine: fast 3 untimed-slices fast sound=real`, and one `aud: frame N clock real ...` line a second. What the Azahar
run gave, as the yardstick (Azahar runs faster than a console): about 1,000 ms queued per second, depth 85-101 ms
against the 90 ms target, 0 underruns, 4 holds (disc loads). On the console look for: underruns (a rising `underruns`
count), holds outside disc loads, `waits` and `waitms` (the SH-4 waiting for the sound side's lock), `muted` (ring
entries muted by the stream mute), and what you hear: gaps at low speed, crackle, a click when the sound holds at a disc
load. Any impression of the sound is welcome.

**Checked on the host** (play3b with the input locked per step to an exact run)
- Fast mode off: the default `tools/gates.sh` list (g5600, replay 5/5 10/10 26/26 card EFF7BCEE, replay-pf, bot,
  warp-script, g5600-fps60, fps60-replay) all OK with the TESTING.md lines; native-exits OK (movie1 5/5, 15,000
  lines equal) and native-selftest OK.
- Fast mode with the emulated clock: g5600-fast OK on the exact tables and the untimed set (equal, last line
  `G5600_FAST_LAST`), fast-replay OK on both (10/10, card D5C27203); the stream check finds 0 stale entries in all of play3b (the rule needs 16
  passes: banks the game reloads a few times are not rings).
- Deterministic simulation, 5,600 fields at `SA_FAST_THROTTLE=50`: interpreter == recompiled on every state line.
- Emerald Coast acts 1 and 2 from the exact state (E 10217, fields 16836-26300), fast-emulated against fast-real at
  about 50% gameplay speed: the same E points on the same fields (19,672), players, rand, task lists, game globals,
  level state, `snd_mgr` and the event state equal at every E point. Differences: the heap layout from E 15653 (a
  task with function 0x8C107C02, in the game's sound code next to the sound manager, ends at another step, so later
  blocks are allocated at other addresses), and with it the heap pointers in `bss_obj` (object list, SET entries),
  `bss_mode`, `vsync_st_b`, `bss_c`, `ovl_2`; stack transients. Class 1 (layout only).
- Muted ring entries in Emerald Coast gameplay by speed: about 70%: 512 of 2.3 M (0.02%); about 50%: 10,038 of 2.7 M
  (0.4%); about 42%: 102,086 of 2.8 M (3.7%). The output itself never runs dry in the simulation (produced = wall time).
- Cutscenes: the Chaos 0 intro EV002B (voice-gated) ends 14 fields (7 steps) earlier at 89% cutscene speed, 86 fields
  (43 steps) earlier at 38%: the voices keep real time while the animation runs at the game's speed. EV0001 keeps its
  length. At full speed nothing changes. From boot, play3b then diverges (the locked input meets Chaos 0 earlier).
- The threaded test (`SA_RTSIM_THREAD=1`, 2,400 fields): at 50%, 80.3 s of wall time, 1.0012 of the output rate,
  0 underruns; at 35% with stalls of 800, 600 and 200 ms: 2 holds, 0 underruns, 0.9936 of the output rate (the holds);
  a 900-field run with `SA_WAV`: music present (peak 13,797), one underrun in the first second (the PC's scheduler).
- Chaos 0 from the exact state (E 5401) at about 44% gameplay speed: every E point equal but stack transients.
- Azahar (the hardware test with `audio_clock=real` in its config, a refused dummy
  `replay.txt` so it played the attract sequence, a 200% emulated CPU clock so the game ran at 38-53 fields/s for the
  first 5,000 fields): DONE at field 9,000, no crash; the worker on core 2 (the layout of that build); every `aud:`
  line about 1,000 ms queued per second, depth 85-101 ms, 0 underruns, 4 holds (load stalls), 15,362 muted ring entries;
  the SH-4 waited for the sound side 7-21 times a second, 2-5 ms a second in all (AICA DMA and `aica_sync` holds). The
  `aud:` line's peak read -99 dB there: `audio_stats` reset the limiter's figures first (fixed after that run; the
  host's output is not silent). Azahar runs faster than the console: it shows that the real clock runs, not how the
  console sounds.

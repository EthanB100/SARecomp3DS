# Idle skipping

## Idle-loop skipping (speed)

Profiling Station Square on the host showed the SH-4 spending about 77% of
its time in wait loops: a vblank counter spin at `0x8C051794` and a
flag-poll loop calling an empty callback at `0x8C641F98`. `sh4.c` now checks
every taken backward branch. If it returns to the same target with the same
integer registers (r0-r15, sr, gbr, mach, macl, pr, fpul) and no guest store in
between, the scanline's slice ends early. All hardware state advances at
scanline boundaries, so this changes nothing the game can observe. The same
frames, disc reads and TA bytes come out as without it.

SH-4 work after skipping, as a share of a full 200 MHz SH-4 at one instruction
per cycle:

| Scene | Share | Notes |
| --- | --- | --- |
| Boot / loading | 1-5% | |
| Sofdec movies | ~100% | MPEG decoding is real work; the CRI server's polling passes are skipped separately (Idle-pass skip below) |
| Title, menus | 20-35% | |
| Station Square (in game) | ~35% | ~71 M instructions per second |

The ARM7 uses the same idea (see Sound).

## Idle-pass skip (`source/core/idle_skip.c`)

The idle detector cannot see the movie decoder's wait. The CRI framework
runs a decoder thread that calls its server `0x8CECF91C` in an endless loop
(`0x8CECF9FA`: thread switch if `[0x8CEDCF40]`, `[0x8CEDCF3C] = 1`, `bsr`
server, `[0x8CEDCF3C] = 0`). While the decoder waits for the audio clock a
whole pass (5,459-5,479 instructions: six reads of TMU0, which is stopped,
the 32-slot handle walk, about 675 stores that rewrite the values already
there) leaves every byte of RAM and every register as it found them, for
52-278 passes in a row until an interrupt changes something. Every pass
stores and a pass is 86% of a 6,355-instruction scanline, so a backward
branch never comes back to the same state without a store in between. In
movie1's boot movies 1,010 fields poll this way, 170 k instructions per
field on average and up to the whole field.

Why skipping such passes is exact: a pass from head P with CPU state S
reads only RAM, its registers and the count of a stopped timer channel
(which only a guest write changes). If one such pass ends at P in state S
with every byte it stored back at its old value, without an interrupt, HLE
call, trap, hardware access other than that count, or store-queue use, the
next pass starts from the same inputs and does the same again. Nothing
outside the guest changes those inputs before an interrupt is accepted:
every DMA copies when the guest writes its start register (ch2, PVR, AICA,
Maple in dc_hw.c, GD-ROM in hle.c), and line starts and ends only raise
interrupts, count running timers and run the sound side. So the CPU runs a
periodic stream of period L (the pass length) until an interrupt is taken,
and its state after any number of instructions is the state at offset
q = elapsed mod L of one pass. One adjustment: a slice that ends on a
delayed branch also runs its slot (the interpreter's rule, which every
engine follows), so the stream's slot offsets are recorded and an offset
that lands on one moves past it.

How it runs:

- `recomp_lookup_slow` asks `idle_skip_lookup` before the natives. For a
  head (a table with `0x8CECF91C`, guarded by the FNV-1a hash of the
  server, the thread loop and their literals, `0x8CECF91C-0x8CECFA67`,
  through `recomp_code_ok`) the front-cache entry gets cost 1 and the
  wrapper `is_wrap`, so it fits every slice and sees every arrival: blocks
  chain into it through the front cache, the dispatcher and the interpreter
  loop find it there. Unless it skips or verifies, the wrapper tail-calls
  what `recomp_lookup_slow` would have given P without it
  (`recomp_lookup_real`, cached per `code_gen`), or the fitting piece, or
  interprets one instruction.
- An arrival after a P-to-P interval of at most 8,192 instructions that
  began in the same CPU state, with no accepted interrupt, HLE call or code
  write in between, starts a verification of the next pass (after a failed
  one, not for 64 arrivals or until the next interrupt). It runs in the
  observing interpreter: a second copy of the `sh4_ops.h` handlers (the
  table comes from the same pattern list, `sh4_optable.h`) compiled with
  memory accessors that save each 32-byte line before its first store (up
  to 1,024 lines), allow only TSTR and the TCNT of a stopped channel among
  slow reads, and fail the pass on any slow store, store-queue store or
  flush, instruction fetch outside RAM, trap, HLE address, stop (idle exit,
  sleep, illegal opcode), accepted interrupt or pass longer than 8,192
  instructions. It executes exactly what the interpreter executes (sh4_run
  continues it at the next slice: `g_is_mode == IS_VERIFY`); a failure only
  ends the observation. At the next arrival the pass is certified if the
  saved lines equal RAM, and the CPU state (r0-r15, the other bank, SR, GBR,
  VBR, SSR, SPC, SGR, DBR, MACH, MACL, PR, FPSCR, FPUL, FR, XF, EXPEVT,
  INTEVT, TRA), the store queues, TSTR, `code_gen`, the accepted-interrupt
  count and the idle-detector state equal their start values. The detector
  state is compared normalised: target, valid, pass count, snapshot and
  whether a store happened since its last reset (`idle_stores ==
  mem_stores`; the counter itself is engine dependent, generated blocks
  count once per block, and idle_check only tests equality).
- Skip mode then takes the rest of the slice: `slice_left = 0`, PC stays at
  P, the instructions count as executed (sh4_run adds the whole slice), and
  the offset q advances. At every following slice start sh4_run calls
  `idle_skip_slice`: unless `irq_dirty` is set and `intc_pending` (no side
  effects) reports a pending level, the slice is skipped the same way
  (`irq_dirty` cleared as sh4_run would). Skip mode is entered only with
  nothing pending at all (S has IMASK 0 and BL 0, so anything pending would
  be accepted at P).
- To leave, `sh4_materialize` runs q instructions from P with the normal
  engines as one slice of q (q never splits a branch from its slot, so
  exactly q run), interrupts held (`g_is_hold`: those instructions ran
  before anything now pending was raised; `sh4_check_interrupts` returns 0)
  and without counting them again, then restores `irq_dirty`. It leaves at
  a slice start with something pending (the slice then runs normally and
  takes the interrupt where the pass allows it, as it would have been taken)
  and at the end of every field (`dc_run_frame`, before the state hashes,
  statistics and the platform), so every field ends in the exact state.
- The certificate stays valid while no interrupt has been accepted (the
  guest can only be running the certified passes) and only within a field:
  any accepted interrupt invalidates it, and so does every field end
  (`idle_skip_reset`, which host-side RAM writes such as warp pokes must
  call too, since a reused certificate does not re-check RAM). Every field
  starts with an accepted interrupt, so this costs nothing.

Counters (`g_is_stats`, host exit line `idle skip:`): instructions skipped,
verified and run again, arrivals, verifications, certifications, entries,
materialisations by cause, rejects by reason, and the instructions of
idle passes that still ran normally. `SA_IDLE_LOG=path` writes them per
field; `SA_IDLE_SKIP=count` only counts idle passes (the baseline);
`SA_NO_IDLE_SKIP=1` (host) or `-DNO_IDLE_SKIP` turns it off; a
`-DIDLE_SKIP_TEST` build adds a deterministic RNG that declines entries,
ends skip mode at random slice starts (materialising at random q), drops
certificates and starts verifications of arbitrary passes. The story
movies and the title screen use the same overlay, so its hash covers them.

movie1, boot movies (frames 206-7042, 6,837 fields): 4.83% of all
instructions skipped, 161 k per field on average; 980 fields skip something,
1.12 M each, 56 of them more than 3 M (frame 5205: 3,268,040 of 3,336,375).
Per field 943 instructions run in the observing interpreter (1,109
verifications over the 15,000 frames, 1,096 certified), 469 run again to
reach the position and 1,279 in idle passes that still run normally (the
pass after an interrupt and the one that triggers a verification): about
18 k left of the polling of a field that skips. 6,484 arrivals at the head
in 15,000 frames, no certificate ever broken without an interrupt. 3DS
estimate (polling at 9.68 cycles per instruction, the observing interpreter
at about 60): 1.86 ms less per movie field on average, and a full polling
field from about 39 ms of SH-4 work to about 0.2-0.7 ms. Over the 5,600-frame
check 0.19% is skipped (title screen), over play3b 0.165% (the host's
`idle skip:` line rounds it to 0.16%). Measured in
Azahar (run 64): -3.34 ms per movie field.

Gates, all on the same build: the 5,600-frame check with the interpreter,
recompiled and recompiled + `SA_AICA_THREAD=1` identical (final line
unchanged); movie1 5/5 checkpoints and the per-frame state (`SA_STATELOG`)
identical between the interpreter and the recompiled run over all 15,000
frames, and the same for `-DIDLE_SKIP_TEST` (2,956 verifications, 21,343
entries and materialisations, 20,321 of them at random slice starts) and
`-DNATIVE_TEST_EXITS`; play3b 10/10 with and without the sound thread (card
end hash `EFF7BCEE`).

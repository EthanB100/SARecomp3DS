# Idle skipping

Two ways the exact engine skips time the guest spends waiting, without changing anything the game can see. Both are
off in fast mode, where time passes only at waits anyway ([fast-runtime.md](fast-runtime.md)).

## Idle-loop skipping

`idle_check` (`source/core/sh4_ops.h`) watches every taken backward branch: if it returns to the same target with the
same integer registers and no store in between, the scanline's slice ends early. Hardware state only advances at
scanline boundaries, so the same frames, disc reads and TA bytes come out. The ARM7 does the same ([sound.md](sound.md)).

## Idle-pass skip

`source/core/idle_skip.c`. The movie decoder's thread calls its server in an endless loop, and while it waits for the
audio clock a whole pass of a few thousand instructions leaves RAM and registers as they were. Every pass stores (the
same values), so the idle-loop check never fires.

Why skipping is exact: such a pass reads only RAM, its registers and a stopped timer. If one pass from head P in state S
returns to P in S with every stored byte unchanged and no interrupt, HLE call, trap or other hardware access, the next
pass does the same, and nothing outside the guest changes its inputs before an interrupt is accepted. So the CPU runs a
periodic stream, and its state at any instruction count is the state at offset q = elapsed mod pass length.

1. `idle_skip_lookup` installs a wrapper (`is_wrap`) at a head whose code hashes as expected, so every arrival is seen.
2. After a short P-to-P interval from the same state, the next pass is verified in an observing interpreter that saves
   each line before its first store and fails on anything not allowed; it is certified if RAM and the whole CPU state
   are back where they started.
3. Skip mode counts the rest of the slice as executed and advances q; `idle_skip_slice` skips following slices unless an
   interrupt is pending.
4. `sh4_materialize` runs q instructions from P with interrupts held (`g_is_hold`), at a pending interrupt and at every
   field end, so every field ends in the exact state.

A certificate lasts until the next accepted interrupt or field end. Host-side RAM writes such as warp pokes must call
`idle_skip_reset`.

| Switch | Effect |
|---|---|
| `SA_NO_IDLE_SKIP=1` (host), `-DNO_IDLE_SKIP` | off |
| `SA_IDLE_SKIP=count` | only count idle passes |
| `SA_IDLE_LOG=path` | per-field counters |
| `-DIDLE_SKIP_TEST` | random declines, exits and dropped certificates; no state line may change |

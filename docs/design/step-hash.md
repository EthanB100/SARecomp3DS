# The step hash and its mask

An engine that drops the SH-4's timing no longer matches the exact engine's state lines. The step hash bridges that:
after every logic step the exact host runner hashes the game's own state, and the other engine must give the same
sequence for the same inputs. The mask leaves out what another engine may legitimately do differently: library
internals, draw scratch, sound, disc and DMA buffers, dead stack.

Host-only and off by default: `source/core/fast/stephash.c`, `irqsync.c` (empty on the 3DS),
`source/platform/host/writers.c`. `tools/research/fastcheck.py` ([FASTCHECK.md](../FASTCHECK.md)) and the `fast-replay`
gate use it.

## Where a step ends: the E points

GameFrame (`0x8C04E95A`) calls the step wait (`0x8C0517F6`) between logic steps and the main loop calls the frame wait
(`0x8C051790`) after the last, so every step is followed by exactly one wait. The wait's first instruction is the E point.
The hook runs before it, so the interrupts the wait takes are not in the hash. The interpreter calls it through
`g_interp_hook`, the recompiled engine through a one-instruction native at the two entries (`stephash_lookup`), so both
log the same lines. Movies and blocking loads have no E points.

## The hash

Per region an FNV-1a hash; MASKED combines the regions in the mask, CPU hashes r8-r15, pr and the wait's PC.

## The mask

The region table is `k_regions` in `stephash.c`, each with its reason. A byte is game state unless its region is not the
game's (BIOS work area, interrupt save area, saved CPU contexts), dead stack below r15, library internals a native
replaces (Ninja and Kamui globals, list pointers, the interrupt chain, gdFs, card and sound-library state), or draw
scratch. Everything else is in, including constant regions, which catches stray writes. The SHC `rand()` state is in
although it sits among the saved contexts; the heap is hashed allocator-aware; the lag check's raw TMU1 samples are out, and
so are two words in the game's own data that hold places in the picture's list (`flat_lists`).

Field and clock state stays in on purpose: game logic reads the vsync countdown and a peripheral word a callback
rewrites, so a native engine must run the vsync handler once per field and answer clock reads from the timeline.

The regions came from a census of writers (`SA_WRITERS`); reads were not censused.

## Switches and tools

| Switch (host) | Does |
|---|---|
| `SA_STEPHASH=path` | the log: region table, then `E n field.line pc steps mode MASKED CPU pad` and per-region hashes |
| `SA_STEPHASH_DUMP="n,..."` | dump RAM at those E points (game data) |
| `SA_STEPHASH_ACT=path` | per page, how often it changed between E points |
| `SA_STEPLOCK=reference log` | each controller poll returns the reference's pad of the next E point, so a run with other timing gets the same input per step |
| `SA_WRITERS=path` | every guest store by page and writer (interpreter only) |
| `SA_IRQ_SYNC=1` / `count`, `SA_IRQ_SYNC_FORCE=lines` | interrupts only at sync points / count them; the watchdog |

`python -I tools/research/stephash_cmp.py A.log B.log [--by index|step] [--show N] [--exclude region,...]` reports the
first difference, every differing stretch and the field offset, and exits 0 only when every MASKED hash is equal.

## Known limits

- Free memory outside the main heap is hashed; overlay slots hold leftovers such as movie buffers. Compare with
  `--exclude ovl_0,ovl_1,ovl_2,ovl_3,ovl_4,ovl_5` and read heap differences by hand.
- Addresses are the European release's; mods that move data invalidate the table.

## The interrupt-timing study

`SA_IRQ_SYNC=1` (`irqsync.c`) takes interrupts only at sync points, in Dreamcast order. Step-locked against the exact
run, the game's state stayed equal at every E point through menus, cutscenes, stages, deaths and saves. The game cares
how many fields pass, clock reads and at which step input arrives, not when in a field an interrupt is handled. The fast
runtime's rules follow ([fast-runtime.md](fast-runtime.md)): handlers only at sync points, per field in Dreamcast order,
the vsync handler once per field, clocks from the timeline.

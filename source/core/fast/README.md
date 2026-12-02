# source/core/fast: the fast engine's untimed runtime

| Files | What |
|---|---|
| `fast.c/h` | the untimed runtime: the game's code runs without per-instruction timing and meets the hardware at sync points; its maths stays exact |
| `fast_sync.c/h`, `fast_sync.def` | the sync points: one list for the runtime and the untimed generator (`tools/recomp/sh4gen_*.py --untimed`), checked against the generated tables at start |
| `irqsync.c/h` | a research mode: interrupts only at sync points (host only, off by default; [docs/design/step-hash.md](../../../docs/design/step-hash.md), "The interrupt-timing study") |
| `lagstep.c/h` | the lag step, the player's option Keep game speed ([docs/design/lag-step.md](../../../docs/design/lag-step.md)) |
| `stephash.c/h` | the step hash, the oracle that compares a fast run with an exact one (host only, logging only) |

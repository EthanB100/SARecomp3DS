# The untimed generated set of the fast engine

The apps link `source/recomp_fast`: the exact set's traces, tiers and function list without what fast mode never needs,
plus direct, call and return links between blocks. It is made with:

```
tools/regen_tables.sh --untimed --slices --links --tskip --nolink build/nolink_fast.txt --install . --trace "<main checkout>/build/trace"
```

`build.sh` and `tools/run_host.sh` read its stamp (`SH4GEN_ABI 515`, `SH4GEN_LINKS` and so on) and add the matching
`-DSA_FAST_*` flags. Fast host runner: `RECOMP_DIR=source/recomp_fast tools/run_host.sh --build-only`.

## Two variants

`--untimed` alone (stamp 259) drops slice accounting; `--untimed --slices` (515) keeps it. Use slices: only then does the
runtime's budget yield end on the interpreter's instruction and keep `c->cycles` exact, which every state line hashes.
Without slices a wait missing from the sync table would hang the console, so `build.sh` refuses that set unless
`SA_FAST_NOSLICE=1`.

Against the exact set: no store exits, interrupt checks only after `ldc ...,sr`, no pieces, and no block touches a PC of
`fast_sync.def` or the step hash's E points, so the runtime refuses no untimed block. Regenerate after every change of
`fast_sync.def`. At boot `fast_sync_selfcheck()` logs `sync: self-check ...`; a nonzero count means the set was made from
another table.

## Direct links

With `--links` a static exit of a v2 block calls the block the lookup would run, instead of storing the PC, reading a
cold front-cache line and jumping through a pointer:

```
RECOMP_LINK(c, B_8C04BCDA_5BAA2ACF_16, 0x8C04BCDAu, 9, 7, c->sr = (c->sr & ~1u) | T;);
```

The macro (`recomp.h`) charges the slice and tail-calls the target if it fits and `irq_dirty` is clear; otherwise it
stores T and the PC and returns. With `--tskip` the T store also moves to the return path when the target writes T
first. Targets are `noinline`.

A PC can be a target when it has exactly one v2 row, is not a function-tier entry, idle-skip head or nolink entry, and
lies in code no overlay replaces (per 256-byte chunk, all traced units agree). When fast mode starts, `links_build`
verifies every target: in the table, bytes matching RAM, and a lookup giving exactly that block. A store into a target's
chunk kills the links until they verify again; `recomp_links_gate` keeps `irq_dirty` set meanwhile, so nothing chains:
slow, never wrong. `SA_NO_LINKS=1 ./build.sh -j2` builds the plain chain for A/B runs; `SA_LINKS_KILL=n,m` tests the
kill on the host.

### The nolink list and the links OFF trap

`build/nolink_fast.txt` (game-derived) lists PCs that must not be targets, one hex PC per line: code that differs when
fast mode starts, and PCs where a lookup gives a native. A superset is harmless.

If one target fails `links_build`, all links stay off for the session, and nothing else notices: every gate and hash
still passes. The only sign is the log: `links: N of M targets do not verify: direct links are OFF` instead of
`links: N targets verified and watched`. Check that line in every console log before trusting a speed measurement.

Remake the list when a native gets a new entry or the set comes from other traces: run the new fast host runner with
`SA_FAST=1 SA_LINKS_LIST=<file>` for a few hundred fields, `sort -u` the file, merge it into the list, regenerate, and
check the boot line.

### Tier rules

With `--tier-rules` ([threaded-tier.md](threaded-tier.md), "Tier rules") only blocks in 1ST_READ and the libraries
(physical `0x0C010000-0x0C1FFFFF`, `0x0C5F0000-0x0C6FFFFF`) are targets: an overlay target replaced when a stage loads
would turn all links off for that stage. Such a set needs its own nolink pass.

## Call links

A `jsr @Rn` whose Rn holds a literal word leaves through `RECOMP_CLINK(c, i)` (`--clinks`, on with `--links`): a private
front-cache entry (`g_recomp_clink_fe`), tested against the register's run-time value. Entries are only copies of
front-cache slots, emptied with the front cache, so an exit through one runs what `RECOMP_NEXT` would. They make no
lookups of their own: lookups watch code, and extra ones once changed guest state (gate `fast-probe`). `calllink=0`
(host `SA_CLINKS=0`) leaves them empty; `SA_CLINK_CHECK=2` compares every hit.

## Return links

A call whose return address starts a linkable v2 block stores the pair in `c->rl`, a 32-slot cache (`RECOMP_RPUSH`).
Every `rts` of a v2 block or member and every native exit calls the slot's block when it matches and fits (`RL_NEED`),
else `recomp_rl_miss` runs the chain test. Return addresses are link targets, so a slot only holds what a lookup would
give. `retlink=0` (host
`SA_RETLINK=0`) disables the hits; `SA_RL_CHECK=1` compares them. A native called by the draw glue returns to its caller
before `RECOMP_RET` ([fast-apps.md](fast-apps.md), "Draw glue").

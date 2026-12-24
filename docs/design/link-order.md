# Link order

In guest-PC order one field's code is spread over tens of MiB. The link-order list puts what runs together, cutting the
pages a field touches by about 30%; it cannot shrink the footprint itself. Only a console shows the effect.

## The link-order tool

`tools/layout/linkorder.py` writes `build/linkorder_fast.ld`, a section ordering file the Makefile passes when it exists
(else `source/platform/3ds/textorder.ld`; `LINKORDER=` ignores it; `textorder.stamp` relinks on a switch). It names the
game's blocks, so it is game-derived and stays in `build/`. Layout: crt0, `.init` and the non-generated code first (the
console starts at the first byte), then the executed generated functions' hot parts in order, their cold parts in the
same order, then the rest.

The order comes from `SA_BLKPROF` profiles of a `-DRECOMP_NO_CHAIN` runner with per-level scene categories
(`linkorder_scenes.py`): `common` (in at least 30% of gameplay fields, `--common`), then one band per category, then
`rare` (below 2%, `--rare`). The profiles are of fast mode, so `linkorder_regen.sh` first replays each exact recording in
fast mode step-locked to an exact run ([step-hash.md](step-hash.md)) and records it.

With `build/blockorder` ([code-order.md](code-order.md)) the functions that ran in the counted pictures come before all
of this, each behind its caller; the list still places everything else.

## Hot/cold split and link order together

The executed functions' cold parts sit right after the hot span, within the ±32 MiB of an ARM branch, so ld adds no
stubs between a function's halves; the list names every ordered function's cold part even when the map shows none. An
ordering file is always used, because ld refuses ordering statements for an output section the main script lacks
([hot-cold-split.md](hot-cold-split.md)).

## Remaking the list

Per generated set; remake after a regeneration that changes names or a new tier list (unnamed functions land in the cold
tail).

1. Build either app (`./build.sh -j2`) for a map.
2. `tools/layout/linkorder_regen.sh` (`--profiles-only` can run during step 1, `--list-only` afterwards).
3. Relink both apps.
4. If the generator changed, run `coldsplit_check.py` against a `COLDSPLIT=0` build.


## What and why

<!-- Two sentences: what changes, and why. -->

## Kind of change

<!-- Keep the ones that apply. -->
- emulation core / recompiler or generator / natives / fast runtime
- 3DS platform / PC test runner
- tools / tests / docs

## Checklist

- [ ] No game-derived file is added (`git status` is clean of the patterns in CONTRIBUTING.md, "Never commit game
      data"), and `python -I tools/check_public.py --staged` passes.
- [ ] Emulation, recompiler, native or fast-runtime change: `tools/gates.sh` ran and every final line is unchanged
      (paste the OK and SKIP lines below), or the description says which line changes and why.
- [ ] 3DS change: both apps (`./build.sh`, `./build.sh --hwtest`) were built and link under `image_limit.ld`.
- [ ] Display-only change: `tools/gates.sh g5600` and a screenshot (below).
- [ ] Documents updated (which page):

## Checks run

<!-- Paste the lines here. -->

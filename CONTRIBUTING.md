# Contributing

Contributions are accepted under the project's licence, GPL-2.0-or-later (`LICENSE`). Copy code from another project
only if its licence allows that in a GPL-2.0-or-later project; keep its notice and list it in
`THIRD_PARTY_NOTICES.md`. Describing hardware behaviour another emulator documents is fine; write the code yourself.
The game's middleware (CRI's Sofdec and ADX decoders) is not part of this project, except as clean-room code written
from public format descriptions.

Much of the code and documentation was written with AI assistance under the maintainer's direction. Every change, whoever
wrote it, is held to the same checks.

## Never commit game data

Nothing from the game, nothing generated from it, and no build ever goes into the repository or anywhere public: not
in a file, a commit, an issue, a pull request or a comment. The one exception is the release CIA that the maintainer
publishes on the Releases page ("Releases" below). The repository holds source code only.

That covers:

- the game: the disc image in any container, `postpal-main-ram.bin`, any RAM, VRAM or sound-RAM dump, save cards
  (`vmu_*.bin`, `*_vmu.bin`), save states (`*.cst`), the DSP firmware (`dspfirm.cdc`);
- anything generated from it: `source/recomp*/` (except its README), `arm7_static.inc`, `*_gen.inc`, traces
  (`*.satb`), `build/trace/*`, `build/nolink_fast.txt`, `build/linkorder*.ld`, extracted or decoded game files and
  pictures, movie or audio extracts, the bottom-screen pictures and `.bg` files, the banner sound, picture and icon in
  `assets/`;
- recordings of play: replay logs, run folders (`logs/NNNN`) and what they hold, crash dumps. You may attach a log or
  run folder to an issue ([docs/LOGS.md](docs/LOGS.md)), never commit one;
- your own machine's paths, names and settings: they belong in `tools/local.env` (git-ignored);
- build outputs: `build/`, `dist/`, `*.3dsx`, `*.elf`, `*.smdh`, `*.cia`.

`.gitignore` covers these. Check `git status` before every commit and run the guard on what you stage:

```bash
python -I tools/check_public.py --staged                      # what is staged
python -I tools/check_public.py --tree                        # every tracked file
python -I tools/check_public.py --commits-content main..HEAD  # every file your commits added or changed
python -I tools/check_public.py --commits main..HEAD          # your commits' author and committer addresses
```

The guard refuses binaries, large files, hex dumps, generated code, recordings, personal paths and e-mail addresses,
among others. It is a net, not a proof. A file that must pass anyway (a table of hardware facts, a licensed table)
goes into `tools/check_public_allow.txt` with its reason. Code may name game addresses and describe the game's code;
it must not contain the game's code or data beyond the few instruction words a patch or version guard needs (prefer a
hash of the original bytes).

Turn the pre-commit hook on once per clone: `git config core.hooksPath tools/hooks`. It needs a working Python 3
(`SA_PYTHON` names one). Cherry-picks, rebases and conflict-free merges skip the hook: check them with
`--commits-content <range>`. `SA_CHECK_IDENTITY=1` also checks the commit's author address against
`SA_ALLOWED_EMAILS`. Never bypass the hook with `--no-verify` to commit game data.

Every commit you push is public through the pull request, even if a later commit removes the file. If game data
slipped in, rewrite your branch; a removal commit is not enough.

No network: the apps have no network code and no tool opens a network connection. Keep it that way.

## Releases

Each release on the Releases page carries a ready-to-install `sarecomp3ds.cia`, built by the maintainer. It holds the
program, the game's code translated for the 3DS, and the HOME Menu banner, its sound and the icon. A player still
needs their own disc. One file serves everyone, as there is one European release.

A release CIA is:

- built from the tagged public commit, with `./build.sh` and `tools/packaging/build_cia.sh`;
- built with the maintainer's banner picture, banner sound and icon (`assets/`, which is never committed);
- checked by `ciainfo.py` and `ciacheck.py` (`build_cia.sh` runs both and must end with
  `ciacheck: OK: the CIA's code is the ELF`);
- tried on a console before it is published, with its SHA-256 on the release page.

No other build is published, the hardware test included: a build you make yourself stays with you.

## Which checks a change needs

The interpreter is the reference. The exact engine, the generated code and the native blocks must give its state field
for field; the apps' fast engine may relax only timing a player cannot notice. [docs/TESTING.md](docs/TESTING.md) lists
every check and its expected lines. Run the checks for your change, with no exception:

| Change | Checks |
|---|---|
| Emulation: the core, the recompiler or its generators, the natives, the AICA, timing | `tools/gates.sh` (the default list); `native-exits` and `native-selftest` for natives or the dispatcher; `walk-fuzz` for the list walks in closed form; `sound-driver` for any change to the sound side, the ARM7 or the sound clock. Every line unchanged unless the change means to change it and says which and why. 3DS builds of both apps (`./build.sh`, `./build.sh --hwtest`) |
| A new generated set | the default gates, the rounding check (`EXTRA_CFLAGS=-frounding-math tools/gates.sh`), 3DS builds of both apps, then the link order |
| The fast runtime, the fast set, links, `ta_defer`, the render job, the draw glue | the default gates (exact mode must not move) and `g5600-fast`, `fast-replay`, `fast-probe`, `lag-replay`, `sound-driver`, the yardstick (`tools/yardstick.sh`); 3DS builds of both apps |
| Display only: the bottom screen, HUD drawing, renderer output, audio output | `tools/gates.sh g5600`, a 3DS build, and a screenshot of the result. No replay campaigns |
| The 3D game: `SA_3D` code, `source/core/video/pvr_s3d*.h`, the 3D tests | `tests/run.sh`, `tools/gates.sh g5600 g5600-fast`; the normal app's program compared before and after (equal but for the build label); both 3D apps (`./build.sh --3d`, `./build.sh --3d --hwtest`) and a screenshot of both eyes |
| Comments only | equal preprocessed source before and after (`clang -E -P`, or `arm-none-eabi-gcc -fpreprocessed -dD -E -P`) |
| Docs, PC tools | their own checks |

"Unchanged" means against your own reference lines: another RAM snapshot gives other lines. A gate that needs an
unpublished recording prints `SKIP`; say so in the pull request. `SKIP` is never a pass.

Both 3DS apps must link under `source/platform/3ds/image_limit.ld`, and every CIA must pass `ciainfo.py` and
`ciacheck.py` (`tools/packaging/build_cia.sh` runs both). CIAs are never compressed (`EnableCompress: false`):
compressed code past 16 MiB overflows the format's length field and the console runs garbage. Azahar runs only the
`.3dsx`, so a CIA that works there proves nothing about the CIA.

## Quirks that bite

- Build the 3DS apps through `./build.sh`, never plain `make`. It runs `-j2` unless you give a job count: one compile
  of a generated file needs several GB of RAM. One checkout builds one app at a time.
- Copy generated sources (`source/recomp/*`, `source/recomp_fast/*`, `arm7_static.inc`) with plain `cp`, then
  `touch`. Kept modification times make make link stale objects. A new clone or worktree has none of the ignored
  generated files.
- Paths contain spaces: quote them. On Windows give Python `cygpath -m` paths and run tools with `python -I`, except
  `tools/recomp/sh4recomp.py`, which needs plain `python`.
- Every PC build passes `-ffp-contract=off` (no fused multiply-add), or the PC stops matching the 3DS.
- Code that holds the CPU pointer `c` uses `c->`, never `g_cpu.`. Normal C enters generated code only by a tail call
  or `recomp_enter` ([docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)).
- Clean up build copies, run folders and dumps: `build/` grows to several GB.

## Azahar

The drivers in `tools/azahar/` run one Azahar instance at a time. They take its `LOCK.txt` while they run and refuse
while another `azahar.exe` runs or a lock exists: another run or a player may be using it, so wait, and never remove
a lock you did not take. They never write or load a save state, and every run gets `card=0`, so no run opens a memory
card. After every state load in Azahar, choose Emulation > Configure > OK, or the CPU stays at a third of its speed.
[tools/azahar/README.md](tools/azahar/README.md) says what the drivers touch and how to recover after one was killed.

Measure speed in Azahar at its 100% CPU clock, never on the PC. Azahar has no instruction cache, so code size and
layout questions are decided only on a console. Report per category (movie, cutscene, gameplay, menu and loading,
saving) the average fps, the 1% low and the share of time at full speed. Keep the work rate (emulated fields a
second, 59.94 is full speed) apart from the bottom screen's fps (30 is full speed).

## Reporting a problem

Use the issue forms. Attach `log.txt` or the run folder, as [docs/LOGS.md](docs/LOGS.md) says; never your save card,
the snapshot or a disc track. Requests for the game, a disc image or the snapshot are closed.

## Style

- On-screen work uses the game's own assets (sprites, fonts, HUD) read at run time, never drawn stand-ins for in-game
  UI. No 8x8 debug font for anything visible except the fps. A pull request that changes what is on screen includes a
  screenshot of the app.
- British spelling ("behaviour", "colour"). The boss is "E-101 mkII".
- Keep commits focused. Say in the message what changed, why, and which checks ran.

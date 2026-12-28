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

- the game: the disc image in any container, `postpal-main-ram.bin` and its `.packed` copy, any RAM,
  VRAM or sound-RAM dump, save cards (`vmu_*.bin`, `*_vmu.bin`), save states (`*.cst`), the DSP firmware (`dspfirm.cdc`);
- anything generated from it: `source/recomp*/` (except its README), `arm7_static.inc`, `hidden_table.inc`, `*_gen.inc`,
  traces (`*.satb`), `build/trace/*`, `build/nolink_fast.txt`, `build/linkorder*.ld`, `build/blockorder/` and the
  captures and counts it is made from, extracted or decoded game files
  and pictures, movie or audio extracts, the bottom-screen pictures and `.bg` files, the banner sound, picture and icon
  in `assets/`;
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

Network: the play app asks for one file at each start, for the update check
(`source/platform/3ds/update.c`; the README's "Privacy" says what it sends). That is one HTTPS request to
raw.githubusercontent.com, a second to github.com only when the first answers with an HTTP error, and redirects followed
only to those two hosts, at most three. Update now (the second step; only in a release build, `./build.sh --release`,
running as the installed title, and only when the player chooses it) downloads the one release file the signed
manifest names, from `https://github.com/<owner>/<repo>/releases/download/<tag>/<file>` (`UPD_DOWNLOAD_PREFIX` in
`update_source.h`), following at most four redirects, https only, to github.com or a `*.githubusercontent.com` host;
it writes only `sdmc:/3ds/sarecomp/update/` and installs the file through AM (`am:net`) only when its size and SHA-256
equal the signed ones. Nothing else in the apps or the tools opens a network connection: not the
hardware test, the benchmark builds, a replay or a PC tool. `tools/test/update_server.py` only listens, for tests: on
this PC, or with `--lan` for a console on the same Wi-Fi; never expose it to the internet. `build_cia.sh` removes the
network and install services from the hardware tests and refuses a hardware test whose ELF holds network or install
code. Any other network
use is the maintainer's decision. The file `manifest-v1.txt` on the branch `update-manifest` of the public repository
is read by every installed copy: never delete, rename or reformat it. A fork that publishes its own builds empties or
replaces the addresses and keys in `source/platform/3ds/update_source.h`.

## Releases

Each release on the Releases page carries a ready-to-install `sarecomp3ds.cia`, built by the maintainer (the
separate 3D game's one release, v0.2.0-3d, carried `sarecomp3ds-3d.cia`). It holds the
program, the game's code translated for the 3DS, and the HOME Menu banner, its sound and the icon. A player still
needs their own disc. One file serves everyone, as there is one European release.

A release CIA is:

- built from the tagged public commit, with `./build.sh --release` and `tools/packaging/build_cia.sh --release`;
- built with the maintainer's banner picture, banner sound and icon (`assets/`, which is never committed);
- checked by `ciainfo.py` and `ciacheck.py` (`build_cia.sh` runs both and must end with
  `ciacheck: OK: the CIA's code is the ELF`);
- tried on a console before it is published, with its SHA-256 on the release page. When a native, the generated code
  or the fast runtime changed since the last release, the hardware test of the same commit replays a recording there
  as well: the PC checks never run the natives' ARM code ([docs/CONSOLE_TESTING.md](docs/CONSOLE_TESTING.md), "Before
  a release").

No other build is published, the hardware test included: a build you make yourself stays with you.

The update check tells installed copies of a new release. The routine, per release:

1. Raise the version in `source/platform/3ds/version.h` and write the CHANGELOG heading (`## 0.5.3 - date`) before
   the first build. Look whether devkitPro has a newer `3ds-curl`, `3ds-mbedtls` or `3ds-zlib`; if so take it, correct
   `THIRD_PARTY_NOTICES.md`, and try the update check and Update now again in step 3.
2. Build with `./build.sh --release -j2 RAWTWIN=1` (`--release` turns Update now on: `SA_UPDATE_OFFICIAL`), prove the
   program with `python -I tools/layout/coldsplit_check.py sarecomp3ds-raw.elf sarecomp3ds.elf --plant 50`
   ([docs/design/code-order.md](docs/design/code-order.md), "The proof"), then
   `tools/packaging/build_cia.sh --release`. It refuses any other program than the one proven, a build
   made without `--release` or with Update now's test switch (`SA_UPDATE_TEST_INSTALL`), a build whose keys are not
   set, an ELF without the line `sarecomp3ds version
   <version.h's version>`, a version that is not the CHANGELOG's first heading or a heading without its date, a
   version not above that of the manifest named by `SA_UPDATE_MANIFEST` (`tools/local.env`), a CIA without the
   maintainer's banner picture, banner sound or icon, and libraries whose versions differ from those in
   `THIRD_PARTY_NOTICES.md`; it prints the manifest line with the CIA's size and SHA-256.
3. Try the exact files on a console.
4. Publish the release (`v0.5.3`) with its file, its install QR code and a link to
   `THIRD_PARTY_NOTICES.md` at the tag. Until step 5 a file may still be replaced.
5. Last: download each published file, check its size and SHA-256 against step 2's line, then
   `tools/packaging/update_manifest.py set sarecomp3ds ... --point "..." --note "..."` (up to four lines of what is new,
   shown on the game's page, and up to twelve for the longer list behind it: `docs/design/update-notes.md`) on the
   `update-manifest` branch (`SA_UPDATE_MANIFEST` names the file in a separate worktree of that branch; the tool keeps a
   record of every seq and version it signed beside the key, `update-record-release.txt`, and refuses to go back), the
   guard on the commit, and push that branch.
6. A few minutes later, fetch the served `manifest-v1.txt` and run `update_manifest.py served <the fetched file>`:
   it checks the signature and that its seq is the last one signed.
7. From then on the version is fixed: **a file is never replaced under a tag the manifest has named**; a fix is a
   new version. It matters twice: the manifest tells copies of the version, and Update now downloads the file under
   that tag and installs it only if its size and SHA-256 are the signed ones, so a replaced file would be refused on
   every console. A bad version is withdrawn with `update_manifest.py withdraw <name> <earlier version> --cia <its file>
   --tag <its tag>` (steps 5 and 6), and **a withdrawn version's file is removed from its release page**, so that
   GitHub no longer serves it. A network that poses as GitHub and has kept a copy of the file can still get it
   installed on a console that has not seen a newer manifest (README, "Trust"). Copies that installed it keep it.
   A withdrawn version number is never used again (the tool refuses it).

Skipping steps 5 and 6 breaks nothing: players are told once the manifest names the version. The signing keys live
outside every repository.

## Which checks a change needs

The interpreter is the reference. The exact engine, the generated code and the native blocks must give its state field
for field; the apps' fast engine may relax only timing a player cannot notice. [docs/TESTING.md](docs/TESTING.md) lists
every check and its expected lines. Run the checks for your change, with no exception:

| Change | Checks |
|---|---|
| Emulation: the core, the recompiler or its generators, the natives, the AICA, timing | `tools/gates.sh` (the default list); `native-exits` and `native-selftest` for natives or the dispatcher; `walk-fuzz` for the searches in closed form; `trifar` for the sphere query's far triangles or the matrix push; `pairs-forge` for the pass over all pairs of objects; `sound-driver` for any change to the sound side, the ARM7 or the sound clock. Every line unchanged unless the change means to change it and says which and why. 3DS builds of both apps (`./build.sh`, `./build.sh --hwtest`) |
| A new generated set | the default gates, the rounding check (`EXTRA_CFLAGS=-frounding-math tools/gates.sh`), 3DS builds of both apps, then the link order and the order of the code |
| The order of the code: `tools/layout/coldsplit.py`, a new `build/blockorder` | `tests/run.sh code_order`; for both apps `tools/layout/coldsplit_check.py` with planted faults and equal end states of all pictures ([docs/design/code-order.md](docs/design/code-order.md)); no gate of the PC runner sees it |
| The fast runtime, the fast set, links, `ta_defer`, the render job, the draw glue | the default gates (exact mode must not move) and `g5600-fast`, `fast-replay`, `fast-probe`, `lag-replay`, `lag-clock`, `sound-driver`, `trifar`, `hidden`, `stripjob`, `stripidx`, the yardstick (`tools/yardstick.sh`); 3DS builds of both apps |
| Whole functions: `source/core/whole*`, `tools/recomp/sh4gen_whole.py` and its two lists, a native with a called form | the row above; `called-forms` and `whole-shadow`; the rest of [docs/TESTING.md](docs/TESTING.md), "Whole functions" |
| Display only: the bottom screen, HUD drawing, renderer output, audio output | `tools/gates.sh g5600`, a 3DS build, and a screenshot of the result. No replay campaigns |
| 3D: the 3D code in `source/platform/3ds/` (`s3d_*`, the 3D parts of `pvr_c3d.c`), `source/core/video/pvr_s3d*.h`, the 3D tests | `tests/run.sh`, `tools/gates.sh g5600 g5600-fast`; both apps (`./build.sh`, `./build.sh --hwtest`); the hardware test's top-screen hash (`topcmd`) and 3D entry counts with the slider down equal before and after; a screenshot of both eyes |
| The update check: `source/platform/3ds/update*`, `update_source.h`, `version.h`, the RSF's services, `build_cia.sh` | `tests/run.sh`; `tools/gates.sh g5600 g5600-fast` unchanged; the 3DS apps `./build.sh` and `--hwtest` with their CIAs: 15 services for the play app, 11 for the hardware test, no network or install symbol in the hardware test (`build_cia.sh` checks both); the maintainer also builds `--release` (Update now), whose packaging refuses a test build of Update now |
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

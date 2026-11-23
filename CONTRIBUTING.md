# Contributing

Thank you for helping. This page holds the rules that keep the repository free of game data, which checks a change
needs, the quirks that bite, and how to report a problem. [README.md](README.md) says what Sonic Adventure 3DS is;
[docs/BUILDING.md](docs/BUILDING.md), [docs/TESTING.md](docs/TESTING.md) and [docs/PERFORMANCE.md](docs/PERFORMANCE.md)
are the manuals behind each rule here.

Contributions are accepted under the project's licence, GPL-2.0-or-later (`LICENSE`). Do not copy code from another
project unless its licence allows it in a GPL-2.0-or-later project; then keep its notice and say where it came from
(`THIRD_PARTY_NOTICES.md`). Describing hardware behaviour that another emulator documents is fine; write the code
yourself. Native blocks of the game's middleware (CRI's Sofdec and ADX decoders) are not part of this project, except
as clean-room code written from public format descriptions.

Much of the code and of these documents was written with AI assistance under the maintainer's direction; every change,
whoever wrote it, is held to the same checks.

## Never commit game data

A `.cia` or `.3dsx` you build contains code generated from the game: do not share it. This project publishes no builds.

Never commit any of the following. The game, anything generated from it and the builds are never uploaded anywhere
either: not in a file, a commit, an issue, a pull request or a comment.

- the game: the disc image (the `.gdi` and its tracks, or any other container), the RAM snapshot
  `postpal-main-ram.bin`, any RAM, VRAM or sound-RAM dump, save cards (`vmu_*.bin`, `*_vmu.bin`), save states (`*.cst`),
  the DSP firmware (`dspfirm.cdc`);
- anything generated from the game's code or data: `source/recomp*/` (except its README), `arm7_static.inc`,
  `*_gen.inc`, traces (`*.satb`), `build/trace/*`, `build/nolink_fast.txt`, `build/linkorder*.ld`, decoded textures and
  frames (pictures and movie frames decoded from the game's files, not a screenshot of the running app), extracted
  `.PRS`/`.PVM`/`.PVR` files, movie or audio extracts, the bottom-screen pictures and `.bg` files, the banner sound,
  banner picture and icon in `assets/`;
- recordings of anyone's play: replay logs (`replay.txt`), run folders (`logs/NNNN`) and what they hold
  (`log.txt`, `boot.txt`, `frames.csv`, `shots/`, `crash.txt`, `hang.txt`), crash dumps. These stay out of the
  repository, but you may attach them to an issue, as "Reporting a problem" below says (a run folder without its
  `vmu.bin`, your save card), and a pull request that changes what is on screen includes a screenshot of the app;
- paths, names or settings of your own machine: they belong in `tools/local.env` (git-ignored);
- build outputs: `build/`, `dist/`, `*.3dsx`, `*.elf`, `*.smdh`, `*.cia`.

`.gitignore` covers these. Check `git status` before every commit, and let the guard check what you stage:

```bash
python -I tools/check_public.py --staged                      # what is staged
python -I tools/check_public.py --tree                        # every tracked file
python -I tools/check_public.py --commits-content main..HEAD  # every file each of your commits added or changed
python -I tools/check_public.py --commits main..HEAD          # your commits' author and committer addresses
```

The guard rejects binary files (other than the listed icons), files over 1 MiB, long runs of hex constants or numbers,
byte strings, hex dumps, base64 blobs, disassembly-shaped text, generated code (its marker lines or block names),
recordings of play (`input:`/`hash:` lines, a start time with inputs), tracked files that match the ignore rules,
generated, game or log file names (in either case), submodules and symbolic links, personal paths and e-mail addresses.
It is a net for mistakes, not a proof: the rule above still applies. A file that must pass anyway (a table of hardware
facts, a licensed third-party table) goes into `tools/check_public_allow.txt` with its reason. Code may name game
addresses and describe the game's code; it must not contain the game's code or data beyond the few instruction words a
patch or a version guard needs (prefer a hash of the original bytes, as the natives do).

**The pre-commit hook** runs the guard on `git commit`. It is not active in a fresh clone; turn it on once (it then
works in every worktree of the clone):

```bash
git config core.hooksPath tools/hooks
```

Cherry-picks, rebases and merges without conflicts do not run the hook: check those with `--commits-content <range>`
(the CI workflow checks the tree of every push and each commit of a pull request). The hook needs a working Python 3
(`SA_PYTHON`, in the environment or `tools/local.env`, names one); without one it refuses the commit.

`SA_CHECK_IDENTITY=1` (environment or `tools/local.env`) makes it check the commit's author address too, against
`SA_ALLOWED_EMAILS` (GitHub's noreply addresses always pass). Do not bypass it with `--no-verify` to commit game data.

Pull requests are squash-merged, but every commit you push is public through the pull request even if a later commit
removes the file: turn the hook on before your first commit, and if game data slipped in, rewrite your branch instead of
adding a removal commit.

**No network.** The 3DS builds have no network code (the CIA asks for no network service), and no tool opens a
network connection. Keep it that way.

## Which checks a change needs

The interpreter is the reference. The exact engine, the recompiled code and the native blocks must give its state field
for field; the apps' fast engine relaxes only timing a player cannot notice, and is checked against it
([docs/PERFORMANCE.md](docs/PERFORMANCE.md), "What a speed change must keep"). [docs/TESTING.md](docs/TESTING.md) lists
every check with its expected lines. Every change runs the checks the table gives for it, with no exception; why the gates matter for
speed work is in [docs/PERFORMANCE.md](docs/PERFORMANCE.md) ("What a speed change must keep").

| Change | Checks |
|---|---|
| Emulation: the core, the recompiler or its generators, the natives, the AICA, timing | `tools/gates.sh` (the default list; `native-exits` and `native-selftest` for natives or the dispatcher; `walk-fuzz` for the list walks in closed form; `sound-driver` for any change to the sound side, the ARM7 or the sound clock), every line unchanged unless the change means to change it and says which and why; 3DS builds of both apps (`./build.sh`, `./build.sh --hwtest`) |
| The fast runtime, the fast set, links, `ta_defer`, the render job, the draw glue | the default gates (exact mode on the PC must not move) and `g5600-fast`, `fast-replay`, `fast-probe`, `lag-replay`, `sound-driver`, the yardstick; 3DS builds of both apps |
| Display only: the bottom screen, HUD drawing, renderer output, audio output | `tools/gates.sh g5600` (the state is untouched), a 3DS build, and a screenshot of the result. No replay campaigns |
| Comments only | equal preprocessed source before and after (`clang -E -P`, or `arm-none-eabi-gcc -fpreprocessed -dD -E -P`) |
| Docs, PC tools | their own checks |

Unchanged means against your own reference lines: another RAM snapshot gives other lines
([docs/TESTING.md](docs/TESTING.md)). A gate that needs a recording that is not published prints `SKIP` on your
machine; say so in the pull request. Both
3DS apps must link under `source/platform/3ds/image_limit.ld`, and every CIA must pass `ciainfo.py` and `ciacheck.py`
(`tools/packaging/build_cia.sh` runs both). **CIAs are never compressed** (`EnableCompress: false`): compressed code
past 16 MiB wraps the format's length field and the console runs garbage. Azahar runs only the `.3dsx`, so a CIA that
works there proves nothing about the CIA.

## Quirks that bite

- **3DS builds go through `./build.sh`** (`-j2` unless you give a job count: one compile of a generated file needs
  several GB of RAM). It tracks `EXTRA_CFLAGS` per build directory; plain `make` does not. One checkout builds one
  app at a time; `build.sh` lets two 3DS builds compile at once, and a third waits for a slot.
- **Generated sources:** copy `source/recomp/*`, `source/recomp_fast/*` and `arm7_static.inc` without keeping their
  modification times (plain `cp`, then `touch`), or make links stale objects. A new clone or worktree has none of the
  ignored generated files; without `build/linkorder_fast.ld` the first build links in file order (slower, not wrong).
- **Paths contain spaces:** quote them. On Windows give Python `cygpath -m` paths and run it with `python -I`.
- **Floating point:** every PC build passes `-ffp-contract=off` (no fused multiply-add), or the PC stops matching the
  3DS.
- **Code that holds the CPU pointer `c`** uses `c->`, never `g_cpu.`; normal C may enter generated code only by a tail
  call or `recomp_enter` ([docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)).
- Clean up build copies, run folders and dumps: `build/` grows to several GB.

## Azahar

The drivers in `tools/azahar/` use a portable Azahar kept for this project (`SA_AZAHAR` in `tools/local.env`), one
instance at a time: they take its `LOCK.txt` while they run and refuse while another `azahar.exe` runs or a lock exists
(another run or a play session may be using that Azahar: wait; never remove a lock you did not take). They never write or load a save state, and every
run they start gets `card=0` (no memory card) in both `config.txt` and `test_config.txt`, so it never opens your card,
whichever app starts. They back up your states and check, before a run and after it, the memory card (`vmu_a1.bin` and
its `.bak` and `.tmp`), `config.txt`, `test_config.txt`, the settings and the log files; your log files are moved aside
for the run and put back ([tools/azahar/README.md](tools/azahar/README.md); it also says how to put things right after a
driver was killed: its lock and the run's config files, which say `card=0`, stay behind). After every state load in
Azahar, Emulation > Configure > OK, or the CPU stays at a third of its speed.

## Measuring speed

Measure on Azahar in emulated time at its 100% CPU clock, not on the PC; Azahar has no instruction cache, so a question
about code size or layout is decided only on a console. Report per category (movie, cutscene, gameplay, menu/loading,
saving): the average work fps, the 1% low and the share of time at full speed, and keep the work fps (59.94 = full
speed) apart from the bottom-screen fps (30 = full speed) ([docs/PERFORMANCE.md](docs/PERFORMANCE.md)).

## Reporting a problem

Use the issue forms. For a problem on a console, attach the run folder or `log.txt` (README.md, "What the builds write
to your SD card", says what they contain). The app keeps no log by default: turn it on first (the Menu, Settings, Log,
Session log), restart the app, make the problem happen again, then attach `log.txt`. A `log=1` line in
`config.txt` works only while `settings.txt` has no `log=` line; after the first-start answer it has one, and then
the Menu, that line or deleting the file decides. A `log.txt` of an earlier session may still be on the card: check
that it is the new one. Never attach `vmu_a1.bin`, `vmu_a1.bak`, `vmu_a1.tmp`, `log_vmu.bin`, `log_prev_vmu.bin`,
`vmu.bin` or `replay_vmu.bin` (your save card), and never the snapshot or a disc track. The app keeps its card in
`sdmc:/3ds/sarecomp/`, the same folder as its log and the game files: attach the run folder or `log.txt`, never the
whole folder. Requests for the game, the disc image or the snapshot are closed.

## Style

- Visual work uses the game's own assets (sprites, fonts, HUD) read at run time, never drawn stand-ins for in-game UI.
  No 8x8 debug font for anything visible except the fps. A pull request that changes what is on screen includes a
  screenshot from the app.
- British spelling ("behaviour", "colour"); the boss is spelled "E-101 mkII".
- Keep commits focused; say in the message what changed, why, and which checks ran.

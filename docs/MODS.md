# Mods: what a modded disc can change

> Modded discs are untested on a console. A modded disc is still a modded GDI of PAL v1.003: mods that need a
> different main program are not supported. Both 3DS apps (the app and the hardware test) run the fast engine, with the
> same boot checks; what changes for a mod there is in "The fast engine (the apps)" at the end of this page.

Sonic Adventure 3DS runs Sonic Adventure **PAL v1.003** (product MK-5100050), the European disc. Its program comes from
the RAM snapshot (`postpal-main-ram.bin`, README, What you need), taken on the 50/60 Hz screen; everything the game
loads after that (stages, overlays, textures, sound, movies) comes from the disc. A mod is a modded
GDI of that disc. This page says which changes reach the game, what the boot checks and logs, and
how to rebuild the recompiled tables for a mod.

## What works

- **Files patched in place** (same position, same size): data, overlay code, textures and sound
  load as the game reads them.
- **Moved or resized files.** The game never reads the disc's directory again after the snapshot:
  it looks files up in its own copy of `/SONICAD` (2,067 entries, 44 bytes each, in RAM from
  0x8C695A08). Before the first frame the boot reads `/SONICAD` once, matches the names
  (case-insensitively, without `;1`) and writes the disc's position and size into every entry that
  differs ("the resync"). The ADX partition of `EVENT_ADX_US.AFS` (event voices, loaded before the
  snapshot) is checked against the disc's AFS header the same way: a moved archive or resized
  entries are written in (the same number of entries only).
- **Changed overlay code** (STG*.PRS, EV*.PRS, MOVIE.BIN and the other program files) runs exactly:
  every recompiled block, native block and the idle-skip head is hash-checked, and changed code falls
  back to the interpreter. On the 3DS that code is slower until the tables are rebuilt (below).
- **Texture mods** keep their UVs; the bottom screen range-checks what it reads from stage data.

## What does not work

- **New files.** The game's table has no slot for a name it did not have: such files are counted
  in the boot line ("on disc not in the game's table") and ignored. Files missing from the disc keep
  their old entry.
- **Main-program patches** (1ST_READ.BIN). The program is the snapshot's; a changed 1ST_READ.BIN
  is detected and reported, never applied. Data and overlay files on the same disc are still used,
  so a mod that changes both halves can misbehave.
- **Files already in RAM in the snapshot** (whatever the game loaded before the 50/60 Hz screen)
  are not reloaded. Two gdFs file handles in the snapshot (the last `/SONICAD` directory sector and
  SEGALOGO.PRS) were read to the end before it; they are reported, not changed, when those files
  move.
- Other discs and versions (NTSC-U, NTSC-J, International): refused, see below. PAL v1.003 is the only PAL release of
  the full game; the other releases are different programs, so `disc_check=0` is never a way to run them (below).

## Accepted disc images

- **GDI** with its track files, as TOSEC writes it (`1 0 4 2352 track01.bin 0`) or with quoted
  names as Redump and `chdman` write them (`1 0 4 2352 "Sonic Adventure (Track 1).bin" 0`).
  Sector sizes 2352 (raw) and 2048 (a `.iso` data track); anything else is refused
  (`gdi: track N: unsupported sector size S`), as is a line that does not parse
  (`gdi: cannot parse track line N`). At most 8 tracks are used.
- **CHD**: convert it first, `chdman extractcd -i disc.chd -o disc.gdi`.
- **A Redump cue/bin set** must be converted to a `.gdi` first (no converter is tested here).
- **CDI** (self-boot images): not supported; they carry a patched IP.BIN and 1ST_READ.BIN and
  CD-relative positions.

## The boot checks

Right after the snapshot is loaded, its program text (0x8C010000-0x8C1BE000, the disc's
1ST_READ.BIN as loaded) is hashed. Another file is refused:

    boot: postpal-main-ram.bin is not the Sonic Adventure PAL v1.003 snapshot (program id X, want Y).
    SA_DISC_CHECK=0 skips this check (docs/MODS.md)

(one line; on the 3DS it names `disc_check=0`). The whole 16 MiB are hashed too and logged only: other installs may
differ in data.

After the disc is opened, IP.BIN is read and logged:

    disc: IP.BIN hardware "SEGA SEGAKATANA " area "  E     " product "MK-5100050" version "V1.003"

Another product or version is refused:

    disc is "<product>" "<version>" area "<area>": this app runs only the European Sonic Adventure, PAL
    v1.003 (MK-5100050); other releases are different programs. SA_DISC_CHECK=0 skips this check (docs/MODS.md)

(one line, with the same platform hint as the snapshot's; logged after the game: line below, so a refusal is always the
boot's last line: the 3DS shows it under "Boot failed", also with `console=0`). Another area or hardware id is a warning
only. Then the resync logs one of

    disc: SONICAD 2067 files: stock
    disc: SONICAD 2067 files: M changed (first NAME lba a->b size c->d), K missing on disc (kept),
          J on disc not in the game's table (ignored)

with, on lines of their own (a 3DS log line keeps 255 characters),

    disc: SONICAD directory moved (lba a->b size c->d, root lba e->f): the table's own entries rewritten
    disc: SONICAD EVENT_ADX_US.AFS partition rewritten (M of N entries resized[, start moved])

(or `... partition kept (...)` / `... partition table kept (entries not contiguous)`) when they
apply. 1ST_READ.BIN is checked by its directory record in modes 0 and 1:

    disc: 1ST_READ.BIN's record differs from PAL v1.003's (lba L size S; content not checked,
    SA_DISC_CHECK=2 checks it): main-program changes are NOT applied (the program comes from
    postpal-main-ram.bin)

and by its content in mode 2, whenever its size is PAL v1.003's, wherever it lies (a rebuilt GDI
may only have moved it):

    disc: 1ST_READ.BIN is PAL v1.003's, moved to lba L (stock 545711)
    disc: 1ST_READ.BIN differs from PAL v1.003 (content|size): main-program changes are NOT applied
    (the program comes from postpal-main-ram.bin); data and overlay files on the disc are used

These reads are kept out of the disc counters ('disc sectors' in the status and perf lines). With the
stock disc nothing in RAM changes, so recordings and replays are unaffected.

### The game: line

One line sums up the boot's identity, in the 3DS boot.txt and session logs and in the host runner's
output:

    game: snapshot 3BB0C7EA ok file 1232E9AD disc "MK-5100050" "V1.003" area "  E     " ok dir ABE2A6F6 stock 1st stock check 2

- `snapshot`: the program-text hash, `ok` or `OTHER`; `file`: the hash of the whole snapshot;
- `disc`: IP.BIN's product and version, `area`, then `ok` (all of IP.BIN as PAL v1.003) or `OTHER`;
- `dir`: the hash of the `/SONICAD` directory sectors, then `stock` (the PAL v1.003 directory and
  no entry rewritten), `resynced:M` (M entries rewritten, or another directory) or `skipped` (no
  table in the snapshot, or no `/SONICAD` on the disc);
- `1st`: `stock`; in check mode 2 `moved` (PAL v1.003's content at another position) or
  `content-differs` (another size, or other content); in modes 0 and 1 `record-differs` (another
  position or size, content not read); `unchecked` (no 1ST_READ.BIN found, or no memory to hash it);
- `check`: the check mode.

Unprintable bytes and `"` in the IP.BIN fields show as `?`, so the line always parses
(`sscanf`, format in source/core/hw/gameid.h). A replay (host `SA_REPLAY`, the 3DS `replay.txt`)
compares the recorded session's game: line with its own at the first boundary and reports the
fields that differ in one line, without failing the replay (when only one of the two runs hashed
1ST_READ.BIN, its `moved` counts as `record-differs` and its `content-differs` as whatever the other
run says):

    replay game MISMATCH: recorded dir 5E6F7A8B resynced:2 now dir ABE2A6F6 stock

A log without the line compares nothing.

### Check modes

| Mode | Snapshot | Disc (IP.BIN) | 1ST_READ.BIN |
|---|---|---|---|
| 0 | logged, never refused | logged, never refused | record compared |
| 1 (3DS default) | refused if not PAL v1.003 | refused if not MK-5100050 V1.003 | record compared |
| 2 (host default) | as 1 | as 1 | content, when the size is PAL v1.003's (6.7 MB read at boot) |

On the host: `SA_DISC_CHECK=0|1|2`. On the 3DS: `disc_check=0|1|2` in `config.txt` (default 1; also `off`/`on`; any
other value keeps the default and is listed as unknown on the log's `sys: config` line, which shows the mode as
`disc_check N`). Mode 0 is for a mod that rewrites IP.BIN, never for another version of the game: with another program
the warp and the HUD read and write wrong addresses, which can damage the save in memory. The resync runs in every mode,
but only on a snapshot that holds the game's table.

## Rebuilding the tables for a mod

Changed overlay code is exact but interpreted. To recompile it, regenerate the tables from the
modded disc (docs/COVERAGE.md and docs/design/README.md have the details):

1. Static discovery on the modded disc, with a fresh work folder (a reused one is re-extracted when
   the disc changed: "disc changed: re-extracting"):

       python -I tools/recomp/sh4static.py run --gdi <modded.gdi> --work <fresh dir> --out <dir> [--manifest FILE]

2. Generate with `tools/regen_tables.sh`, or `tools/recomp/sh4recomp.py --v2` with an explicit manifest
   (the static groups of step 1 and the traces you want), never the `build/trace/*.satb` glob: it
   does not reproduce the installed set and takes whatever static groups lie there, the stock
   disc's included.
3. Stay within `--budget-kb 45000` and the 3DS image limit (the link fails past 0x04000000,
   `image_limit.ld`): one binary per mod set.

Then build as usual (README.md). Blocks whose code still differs from the tables keep running
interpreted; the perf lines' `recomp NN%` shows how much is covered.

## The fast engine (the apps)

The apps run the fast engine (docs/design/fast-apps.md), with the same boot checks, the same resync and the same
`game:` line, in the same modes. They use their own generated set, `source/recomp_fast` (the "untimed" set, with direct
links between blocks). For a mod:

- **Changed overlay code stays exact.** Every generated block and native block is code-hash checked at lookup, in the
  fast set too, so changed code falls back to the interpreter, as in the exact engine.
- **Direct links normally do not care about overlay mods.** The generator links only code that no overlay replaces (per
  256-byte chunk of RAM it compares the bytes of all the units of the set, `Links` in `tools/recomp/sh4gen_v2.py`,
  docs/design/fast-generated-set.md "Direct links"); the targets lie in the snapshot's main-program code, which a mod
  cannot change here, and blocks of overlay code are never link targets. The runtime verifies every target again when
  fast mode starts, at boot (`links: N targets verified and watched`, `source/core/recomp.c`). If a target ever fails,
  for example because a mod's code lands on one (`links: ... do not verify: direct links are OFF`), the links go off for
  the whole run: the code is slower but still exact.
- **The fast runtime checks its own anchors at boot** and drops what does not match (docs/design/fast-runtime.md: the
  sync table against the code, MOVIE.BIN's byte check, the native movie hook). A mod that changes MOVIE.BIN or the code
  around those addresses has not been tried; the expected result is the slower exact behaviour for that part, but this
  is **unverified**.
- **To recompile a mod's overlay code for the apps**, regenerate the fast set as well, from the same modded traces and
  static groups as the exact set (which the PC checks run): `tools/regen_tables.sh --untimed --slices --links --tskip
  --nolink build/nolink_fast.txt --install <tree>` (the nolink list is made for the stock disc; a mod that moves native
  entry points needs a new one, docs/design/fast-generated-set.md "The nolink list and the links OFF trap"). The image
  limit applies to each app.
- A fast recording is tied to the fast engine (`engine:` line); a mod's recording made by the exact engine (the PC
  runner in exact mode) is not replayed by the hardware test (docs/CONSOLE_TESTING.md, `replay_any`).

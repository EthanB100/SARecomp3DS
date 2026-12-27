# Mods

A mod here is a modded GDI of the European Sonic Adventure. The game's main program comes from the RAM snapshot; every
file the game loads after that (stages, overlays, textures, sound, movies) comes from the disc. Modded discs have not
been tried on a console.

## What works

- Files patched in place: data, overlay code, textures and sound load as the game reads them.
- Moved or resized files. At boot the app reads the disc's `/SONICAD` directory and writes the new position and size
  into the game's own file table ("the resync"). The event-voice archive `EVENT_ADX_US.AFS` is resynced the same way.
- Changed overlay code runs correctly: every generated and native block is checked against a hash of its code, and
  changed code falls back to the interpreter. It is slower until you regenerate the code (below).

## What does not work

- New files: the game's table has no slot for them. They are counted in the boot log and ignored.
- Main-program patches (`1ST_READ.BIN`): the program is the snapshot's. A changed `1ST_READ.BIN` is reported, never
  applied; the disc's other files are still used, so a mod that changes both can misbehave.
- Files the game loaded before the snapshot are not reloaded.
- Other releases (NTSC-U, NTSC-J, International) are different programs and are refused.
- The first start (the snapshot prepared from the disc) needs the unmodified disc: a modded one gives another image,
  which the app refuses whatever `disc_check` says. Start once with the unmodified disc, then swap in the mod (the
  snapshot stays on the card), or copy a `postpal-main-ram.bin` made from the unmodified disc to `sdmc:/3ds/sarecomp/`.
- When you replace `postpal-main-ram.bin` by a changed one, delete `postpal-main-ram.packed` beside it too: the app notices
  another size or another time stamp, but not a changed file that kept both. A changed `.bin` gets no packed copy.

## Accepted disc images

- A GDI with its track files, with bare names (`1 0 4 2352 track01.bin 0`) or quoted ones
  (`1 0 4 2352 "Sonic Adventure (Track 1).bin" 0`). Sector sizes 2352 and 2048.
- A CHD after `chdman extractcd -i disc.chd -o disc.gdi`.
- A cue/bin set must be converted to a GDI first.
- CDI images are not supported.

## The boot checks

The app refuses a snapshot or disc of another release:

    boot: postpal-main-ram.bin is not the European release's snapshot (program id X, want Y)
    disc is "<product>" "<version>" area "<area>": this app runs only the European Sonic Adventure (PAL, MK-5100050); other releases are different programs

It also refuses a copy of the disc that is not complete, with a page that says so:

    the copy of the disc is not complete: <file> (lba N, N bytes) is not whole in the track files (N sectors in the data track). Copy the .gdi and all of its tracks again

It looks for the files, not at the track's length: a rebuilt disc may be longer or shorter than the original, with its
files anywhere. Not complete means that the track files end before the disc's header, the root directory,
`1ST_READ.BIN` or a file of the game's table does, or that nothing was ever written where `1ST_READ.BIN` lies. There is
one exception: a file of the game's table that lies behind the end is only a line in the log when the disc's header says
that the track has its full length (then the table is odd, not the copy). A track whose length is not the one in the
disc's header is a line in the log and starts.

The log's `game:` line sums up what it found: the snapshot's hash, the disc's product, version and area, the
directory (`stock`, or `resynced:N` entries) and `1ST_READ.BIN` (`stock`, `moved`, `record-differs` or
`content-differs`). A replay compares its recording's `game:` line with its own and reports the fields that differ.

`disc_check` in `config.txt` (`SA_DISC_CHECK` on the PC) sets the checks:

| Mode | Snapshot and disc | `1ST_READ.BIN` |
|---|---|---|
| 0 | logged, never refused | directory record compared |
| 1 (3DS default) | refused if not the European release, or not a complete copy | directory record compared |
| 2 (PC default) | as 1 | content compared when the size matches |

Mode 0 is for a mod that rewrites IP.BIN, never for another release: with another program the warp and the HUD read
and write wrong addresses, which can damage the save in memory.

## Regenerating the code for a mod

Changed overlay code runs interpreted until you regenerate. Point `SA_GDI` at the modded disc and run
`tools/make_set.sh --force` ([BUILDING.md](BUILDING.md), "Making the generated set") in a checkout whose `build/`
holds no traces of the stock disc: the generator takes every trace in `build/trace`. `--chains FILE` limits the warp
bot to the stages you changed. The set must stay within `--budget-kb 45000`, or the link fails past the 3DS code
region. If a link target still does not verify, the log says `direct links are OFF` and the game runs correctly but
slower.

The fast runtime checks its own anchors at boot (its wait loops, the movie hook) and drops any that do not match. A mod
that changes `MOVIE.BIN` or the code around those anchors has not been tried.

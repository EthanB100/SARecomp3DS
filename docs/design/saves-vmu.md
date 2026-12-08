# Saves (VMU)

The card file holds the player's only save, so this part is built never to lose or overwrite a good card. The rules are
in `source/core/hw/vmu_store.c`, shared by both platforms (`source/platform/3ds/vmu_sd.c`,
`source/platform/host/vmu_host.c` supply only file operations), so the host tests cover the 3DS logic.

## The device

`source/core/hw/vmu.c` puts a VMU in slot 1 of controller A and answers Maple frames as a real one does. The image is a
standard raw 128 KB dump; a blank card is formatted as the BIOS would, with a fixed date, so it always hashes to
`92CE07CE`. Clock reads return the emulated RTC and are counted (`vmuclock`). With a card, the title leads to card and
file screens, so a session recorded without one desyncs when replayed with one.

## Determinism

The image is machine state, folded into the RAM hash while plugged. A log records its starting card (`vmu: a1 ...`), and
a replay uses that card and never writes it: saved data needs a `replay_vmu.bin` with the logged hash, kept by a
recorded session as `log_vmu.bin` (or `vmu.bin` in a run folder).

## The card file

`sdmc:/3ds/sarecomp/vmu_a1.bin`:

- Missing means certainly missing (FS "not found" and a folder listing without it), and with no `vmu_a1.bak` the card
  starts blank. Anything else unreadable, or a backup without its file, means no card this session, nothing written, and
  a stop at boot explaining how to restore the backup.
- A save is written between frames once the game's save ended: its last write completed the FAT block
  (`vmu_save_finished`), or 30 frames passed without one. A save cut short by an exit is not written.
- Before replacing, the file is compared with what this session loaded or wrote; if another program changed it, saving
  stops.
- The first write backs the file up to `vmu_a1.bak` and reads it back. The image goes to `vmu_a1.tmp`, is flushed and
  read back, and only then replaces the file. A complete temporary file found alone at boot is recovered.
- Failures retry after 30, 60, 120 and 240 frames; the bottom screen shows `SAVE ERR` or `NO SAVE`.

## Which card a run uses

The app plays on its card; its first warp closes the file for the session (`vmu_sd_freeze`,
[warp-machine.md](warp-machine.md)). A save of the player's under way at that warp is written only if it ends with its
FAT block; one that had already ended gets one write attempt, never a retry; nothing the game saves after the warp
reaches the file (`vmu_store_close_step` in `vmu_store.h` has the rules, `tests/vmu_close_check.c` the cases).
Before the first scene or movie skip of a session on the player's own save the file is copied to
`vmu_a1_before_skip.bin`, the session before's copy kept as `vmu_a1_before_skip_old.bin` (`vmu_store_copy`;
[scene-skip.md](scene-skip.md) "The card copy"). `card=0` runs without a card. The benchmark build without a replay has none
(`VMU_SD_BENCH`). The host has none unless `SA_VMU=path` (read-only in replays and state logs unless `SA_VMU_RW=1`),
`SA_VMU=fresh`, `SA_VMU_RO=1`, `SA_VMU_LOG=1` or `SA_VMU_PLUG_AT=N`; `SA_VMU_FAULT` injects file faults.

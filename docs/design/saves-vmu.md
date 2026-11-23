# Saves (VMU)

`vmu.c` puts a Visual Memory Unit in expansion slot 1 of controller A (slot 2
stays empty). The controller's address byte in every Maple reply gets bit 0
set (`0x21`: "a device in slot 1"), and frames addressed to `0x01` go to the
VMU, which answers like the real one (and like other emulators):

| Command | Answer |
| --- | --- |
| DEVICE_REQUEST / ALL_STATUS (1, 2) | functions storage + LCD + clock (`0x0E000000`), definition words `0x403F7E7E` / `0x00100500` / `0x00410F00` (512-byte blocks, 1 read and 4 write accesses per block), "Visual Memory" |
| GET_MEMORY_INFO (10) | the 24-byte media info = system block offset `0x40` |
| BLOCK_READ (11) | location word echoed + 512 bytes |
| BLOCK_WRITE (12) | 128 bytes at phase 0-3 of the block, ACK (LCD: the 48x32 picture is kept, `vmu_lcd`; clock: accepted) |
| GET_LAST_ERROR (13) | "block complete write" (phase 4), ACK |
| SET_CONDITION (14) | clock beep, ACK |

The location word holds the partition in byte 0, the phase in byte 1 and the
block number big-endian in bytes 2-3. Block data is copied byte for byte in
memory order, so the image is a standard raw 128 KB VMU dump (Flycast's
`vmu_save_A1.bin` has the same layout). With no file, the VMU starts freshly
formatted: system block 255 (`0x55` mark, media info 255/0/255/254/1/253/13/
0/200/31/0/128 as the BIOS formats it, fixed date 1999-09-09 so the fresh
image always hashes to `92CE07CE`), FAT block 254 (user blocks free
`0xFFFC`, directory chain 253 to 241), 13 empty directory blocks.

**The VMU clock.** A clock BLOCK_READ answers with the console's RTC
(AICA `0x00710000`/`0x00710004`, seconds since 1950, which follows emulated
AICA time in every video mode). The RTC base plus fields/60 would be up to a
second off in 60 Hz mode (a field is 1/59.94 s) and run at 5/6 speed in 50
Hz mode. No gate recording reads the
clock (play3b with its four card saves and the scripted warp session: 0
reads), so every gate is unchanged. **Replays across that change are not
comparable for a session that read the VMU clock** (if the game does that
anywhere, for example in VMU or Chao Adventure transfers): one recorded on an
older build may not replay on a later host runner or hardware-test build.
The reads are counted, so such a difference can be traced: the host's
`vmu: end, W block writes, hash H, N clock reads` line, `vmuclock N` on the
3DS `end:` line. Not exercised
yet: check it once, for example with a VMU download from a Chao Garden,
before relying on it.

What the game does with it (host, `SA_VMU_LOG=1`): at the title it mounts
the card (GET_MEMORY_INFO, system block, FAT, the 13 directory blocks). START
on the title now leads to two screens that a machine without a card skips:
"Select a memory card" (Port A shows the VMU) and "Select a file" (files 1-3,
each with character, From, Completed, Play Time, Emblems). With no Sonic
Adventure file on the card it creates one as the file screen opens, under
the game's own "NOW SAVING" banner (still showing over the main menu when
START skips through the screens): `SONICADV_INT`, "SONIC ADVENTURE / Main Save File", 10
blocks (199 down to 190; each block four 128-byte writes plus
GET_LAST_ERROR), then directory block 253 and the FAT, then it reads the 10
blocks back. The file's timestamp comes from the emulated RTC. The main menu
follows. The snapshot never sends DEVICE_REQUEST to the slot (the game's
Maple driver state predates it); the connection bit alone makes it mount the
card. A card inserted later in the game is ignored (no mount). Because of
the two extra screens, a session recorded without a card desyncs at the
title when replayed with one, hence the replay rule below.

**Emulated state and determinism.** The image is machine state: the platform
sets it once before the first frame and only the game changes it. While a
VMU is plugged, its hash is folded into the RAM hash of `dc_state_hash`
(unplugged: hashes exactly as before). Session logs record the VMU they
started with (`vmu: a1 none`, `vmu: a1 fresh hash H`, `vmu: a1 file hash H`;
a new file is the blank image, `file hash 92CE07CE`); the host's
`SA_FRAMELOG` log.txt has the line too. A replay uses the VMU its log names
and never writes it:
- no line (every log recorded before VMU support, e.g. the play2 benchmark)
  or `none`: no VMU;
- `fresh`, or `file` with the blank card's hash `92CE07CE`: a blank card;
- `file` with saved data: the 3DS uses `replay_vmu.bin` only if its hash is
  the log's hash (host: `SA_VMU=<copy>`, read-only in a replay). Missing or
  different: a blank card and a warning (on screen and in the log); the
  replay then diverges once the game reads the card.

A recorded session (`record=1`; the hardware test always records) that
starts from saved data keeps that image with its log: the app writes
`log_vmu.bin` next to its log in `sdmc:/3ds/sarecomp/` (the hardware
test: `vmu.bin` in the run folder), and the app's log rotation moves it to
`log_prev_vmu.bin` together with `log.txt` -> `log_prev.txt`, so
`log_vmu.bin` always belongs to `log.txt` (none for a session that started
blank). Copy it as `replay_vmu.bin` next to `replay.txt` (in
`sdmc:/3ds/sarecomp/`; the hardware test and the benchmark builds replay,
the play app ignores `replay.txt`) to replay that session; the recording
must have been made with `audio_clock=emulated` too.

**The card file** (`vmu_store.c`: one set of rules, used by both platforms,
which only supply the file operations; so the host tests below cover the
3DS logic too). The file holds the player's only save:
- *Missing* means certainly missing: the host needs `ERROR_FILE_NOT_FOUND`
  (a missing folder, a locked file, no access are not "missing"); the 3DS
  needs FS "not found" from `FSUSER_OpenFile` *and* a listing of the
  card's folder (`/3ds/sarecomp`) without that name. Then, if there is no
  `vmu_a1.bak` either, the card starts blank and the file is created by the
  first save.
- Anything else (the SD card cannot be opened, the file cannot be opened or
  read, it is not 128 KB, a lone `vmu_a1.tmp` cannot be read, or the file is
  missing but `vmu_a1.bak` exists): **no VMU** this session (the game then
  behaves as without a card, so it does not show "NOW SAVING" for saves
  that go nowhere), nothing is ever written, a warning is logged, and the
  3DS stops at boot ("Memory card: ... NOTHING WILL BE SAVED this session",
  A to play on). A backup is only ever made from an existing file, so a
  backup without the file means the file had saves and was lost (SD card
  damage, moved away and not put back); a blank card would replace the
  backup, the only copy left, at the next session's first save. The message
  says what to do: copy `vmu_a1.bak` to `vmu_a1.bin` to restore the card, or
  delete `vmu_a1.bak` to start a new one (both in the card's folder,
  `sdmc:/3ds/sarecomp/`).
- *When*: between frames, once the game's save has ended: `vmu_writes()`
  changed and either the game's last write completed the FAT block, which
  Sonic Adventure writes last (data blocks 199-190, directory 253, FAT 254;
  `vmu_save_finished`), or there was no block write for 30 frames (one save
  is 48 writes over about 130 frames). The FAT rule writes the save at the
  end of the frame that finished it, while the game still shows "NOW
  SAVING", so sleep or HOME right after a save loses nothing (the 3DS sleep
  hook runs on libctru's APT thread and cannot write, see below). On HOME,
  sleep and exit only a finished save is written (the same two rules). A
  save cut short by an exit is not written (logged: the file keeps the
  previous complete save). The 3DS flushes only on the main thread (libctru
  may run the sleep hooks on its APT thread while the game runs), and a
  flush from the HOME/sleep hook does not add to the excluded time (the
  suspend interval already covers it).
- *Check before replacing*: the current file is read and compared with what
  this session loaded or last wrote. If it changed (another program, a
  second instance; or it appeared although it was missing at boot), saving
  stops for the session and the file is left as it is.
- *Backup*: before the first write of a session, the existing file is
  copied to `vmu_a1.bak` (host: `<name>.bak`), when there is no backup yet
  or the backup was already there at boot (older than the session's first
  read). A backup that appeared during the session is left alone, and an
  existing backup is only refreshed from a formatted image. The backup is
  read back and compared; if it cannot be written or does not read back
  correctly, the file is not replaced. A backup left by the session's own
  failed write (a short file after an SD card filled up, say) is written
  again on the retry, never taken for one.
- *Replace*: the image goes to a temporary file, written and committed
  (3DS `vmu_a1.tmp` with `FS_WRITE_FLUSH`; host `<path>.tmp`, `_commit`),
  read back and compared (a card that reports a write as done but stores
  something else never replaces the good file), then replaces the file
  (3DS: delete + rename, as FAT has no atomic replace; host:
  `MoveFileEx(REPLACE_EXISTING | WRITE_THROUGH)`). A complete temporary
  file found without the file at boot is recovered. If a 3DS replace
  deleted the file and then failed to rename, the session's complete
  temporary file is the only full copy: the retry renames it first and
  never rewrites it while the file is missing (a temporary file holding a
  card the session did not write is a conflict: saving stops).
- *Failures*: a failed save is logged and retried after 30, 60, 120 and 240
  frames, then not again until the game writes again (plus one try per
  HOME/exit flush). The 3DS shows `SAVE ERR` (retrying) or `NO SAVE` (no
  card file, file changed outside, retries used up) before the fps on the
  bottom screen. Saves are logged (`vmu: frame N: saved vmu_a1.bin ...`,
  `vmu: frame N write took X ms`) and their time is excluded from the frame
  timing.

Which card a run uses:
- 3DS (`vmu_sd.c`): the app's card is `sdmc:/3ds/sarecomp/vmu_a1.bin`,
  loaded and saved in place (every card file, `log_vmu.bin` and
  `replay_vmu.bin` are in that one folder, `hw.h` `APP_DIR`). The hardware
  test started without a replay is normal play on the same card. Replays as
  above; `SA_AUTOSTART` / `SA_STATELOG` builds without `replay.txt` no VMU
  (`VMU_SD_BENCH`, the same path as benchmark runs before VMU support), and
  the test key `card=0` takes the same path in any build (`VMU_SD_NOCARD`,
  logged `vmu: source none (config card=0)`; the boot screen says `No
  memory card (card=0): no saves.`, also with `console=0`, and the
  bottom screen shows `NO SAVE` before the fps all session; a replay keeps
  its own card rule). `main.c` chooses the kind of run and passes it in
  (`VmuSdBoot`); `vmu_sd.c` is the same in every build. A stale `main.o` of
  other flags could carry another card rule: the flags stamp of `build.sh`
  deletes the objects when the flags change. The play app's first warp of a session closes
  the card file for that session (`vmu_sd_freeze`: a pending finished save
  is written first; the game's later saves stay in the card in memory until
  the app closes): [fast-apps.md](fast-apps.md), "The play app's Menu".
- Host (`vmu_host.c`): the runner has no live input, so a card file is
  opt-in. No `SA_VMU`: no VMU (a replay whose log names a card: a blank one,
  never written). `SA_VMU=path` uses that file (written back; read-only in
  the deterministic modes `SA_REPLAY`, `SA_STATELOG`, `SA_FRAMELOG` unless
  `SA_VMU_RW=1`, so a replay never changes the card it started from),
  `SA_VMU=fresh` a blank card (never written), `SA_VMU=none` no VMU,
  `SA_VMU_RO=1` never writes, `SA_VMU_LOG=1` logs the Maple traffic,
  `SA_VMU_PLUG_AT=N` (test) inserts the card after frame N. `*.bin` is
  git-ignored, so a card made in the repository root is never committed.

**End-to-end test (host).** Boot 1: the play2 session adapted to the card
screens (its inputs up to the title, A taps at frames 3030 / 3300 / 3500 for
File 1, OK and Adventure, the recording's inputs from frame 2790 on delayed by
806 frames) with `SA_VMU=vmu_a1.bin` in a scratch directory. The game creates
its file at the file screen (written to disk at frame 2852), the run then
follows the recorded session through the Chaos 0 fight, and the game
autosaves on the fade from Eggman's cutscene into daytime Station Square
(blocks 199-190, directory, FAT at frames 13440-13565; on disk at frame
13595; image hash `CD3501DD`, 26 bytes changed). Boot 2 from that file, same
start, plain A taps through the menus: no writes at all; the game reads the
10 blocks at the file screen, File 1 shows "From: Station Square",
"Completed: Chaos", play time 0:01, and Sonic's story resumes with the
"story so far" recap at the hotel pool. A control boot with a fresh card and
the same taps creates an empty file (0:00) and starts the night-time intro.

**File tests (host, `SA_PRESS_START40=1`, `SA_VMU=vmu_a1.bin`).** With a
blank card the game creates its file in frames 670-798 (the FAT write ends
frame 798, saved at once). Missing file: created, no backup. Existing file: `.bak` = the old file,
then saved; a `.bak` there at boot is refreshed, one created during the run
is left alone. A directory named `vmu_a1.bin`, a file held open with
`FileShare.None`, a 1,000-byte file, a path in a missing folder: no VMU,
nothing written or created. Read-only file: backup once, then 5 failed
replaces at frames 798/828/888/1008/1248 and one at exit, file unchanged.
A directory named `vmu_a1.bak`: the save is refused, file unchanged. File
replaced by another program during the run: saving stops, that file stays.
Lone complete `.tmp` recovered, incomplete one ignored. Run ending in the
middle of the game's save (frame 740) or one frame before the FAT write:
not written; ending at the FAT write's frame: written there. Missing file
next to a `.bak` (also with an incomplete `.tmp`, the end state of a
delete/rename failure followed by a power cut): no VMU, nothing touched;
with a complete `.tmp` it is recovered. The host's `SA_VMU_FAULT` test
switch (see `vmu_host.c`) injects file faults: a backup write that stops
part way or stores damaged data and a damaged temporary file are refused
and written again on the retry; a 3DS-style replace whose rename fails
after the delete renames the complete temporary file at the retry (and
the file survives a power cut during the next write); a rename that keeps
failing leaves the temporary file untouched, recovered at the next boot. `SA_STATELOG` / `SA_FRAMELOG` /
`SA_REPLAY` with `SA_VMU=path`: nothing written (`SA_VMU_RW=1` writes). No
`SA_VMU`: a `vmu_a1.bin` in the folder is ignored. Replay logs with no line /
`none` / `fresh` / `file 92CE07CE` / `file` with saved data (with and
without a matching `SA_VMU`) pick the card as described above.

**Gate reference hashes.** The 5,600-frame gate (`SA_RTC_BASE=2400000000
SA_PRESS_START40=1 SA_NO_RENDER=1 SA_STATELOG=1`) runs with no VMU by default
(host card files are opt-in); with no VMU it hashes exactly as a build
without VMU support. With `SA_VMU=fresh` (a blank card: the game mounts it
and creates its file) the end state differs. Interpreter, recompiler and
recompiler with `SA_AICA_THREAD=1` are identical on all 5,600 lines in both
cases and in both video modes; the four reference end states are under
"Video timing and modes". (When VMU support was added, before the video
timing and FPU changes, they were `state 5599 3C3581AF B6DA6FD4 85B1EB65`
without a card and `FA80E92E 381B9389 3ABA9ABB` with a blank one.) The
play2 replay has no `vmu:` line, so it runs with no VMU.

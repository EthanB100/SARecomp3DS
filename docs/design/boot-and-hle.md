# Boot and BIOS calls

The game starts from a RAM snapshot taken right after the PAL 50/60 Hz screen, not from the disc's boot code.

1. Load the 16 MB snapshot into main RAM and apply the CPU state after the PAL screen (PC `0x8C053CA2`;
   `boot_apply_postpal_state` in `source/core/hw/hle.c`).
2. The snapshot routes every BIOS syscall vector to stubs at `0x8C001100 + 0x20*n` (`rts; nop`). The interpreter
   intercepts those addresses and services the call natively (`hle.c`). GD-ROM commands read sectors straight from the
   disc image's tracks.
3. The snapshot holds no hardware registers. The ones that matter are restored from what the game itself programmed:
   - `SB_IML6NRM = 0x002807EC` and `SB_IML6ERR = 0x0E`, from Kamui's init at `0x8C653598`.
   - `SB_IML4NRM = 0x0007F000`: the interrupt-chain table at `0x8C893780` registers level-4 sources for ISTNRM bits 12
     to 18.
   - The video registers, from Kamui's own copy of what it last programmed (at `0x8C8A2F6C`): the PAL 576i set the 50/60
     Hz screen ran in. They set the length of a field.

   Without the interrupt masks the game spins forever at `0x8C051794`, waiting for a vblank counter.
4. The video mode is applied ([video-timing.md](video-timing.md)).

## The packed copy

Reading 16 MB takes about 1.6 s of a start on the console. A third of the image is empty and the rest packs well, so the app
keeps a packed copy beside it (`postpal-main-ram.packed`, 4.3 MB; `source/core/hw/snapcopy.c`, whose header has the
format). The first start that reads the `.bin` makes it: packed one MiB at a time, written as a `.tmp`, read back, unpacked
and compared with the memory it came from, then renamed. The copy names its `.bin` by size and time stamp; when either
differs, or the copy is cut short or damaged (each part has a hash), it is deleted, the `.bin` is read and a new one made.
Only an image whose hash is known (the one prepared from the disc, the PC installer's) gets a copy: a byte read wrongly in
the start that makes it can't stay for good, and a mod's `.bin` is read itself every time. Without room or a time stamp
there is no copy, and only the log says so. The hash of the whole image, which the `game:` line
shows, comes from the copy, so it isn't computed at every start. `start_copy=0` turns it off; host `SA_SNAPCOPY=<file>`.

## The black start

The game's first 206 fields run in its 50 Hz mode and take 4.1 s on a Dreamcast. The app needs about 0.6 s for them (on a
New 3DS XL); the frame limiter used to sleep the rest. With `start_wait=0`, the default, it does not
(`source/core/game/start_rush.h`): these fields run one behind the other, and the film with the company's name begins
about 3.5 s sooner. Counted on the PC, field by field: every picture before field 217 is black, the film's first picture
is decoded in field 207, and the first voice of the sound chip starts in field 215. The rule ends for the session with
field 206, the first film picture or the first voice, whichever comes first. A replay and a recording keep their pace.

The game counts fields, so it does the same work in the same fields either way. Only the sound side runs by real time in
the app ([sound.md](sound.md)), so here the game runs ahead of the sound program for the first time. Simulated on the PC
(`SA_AUDIO_CLOCK=real SA_START_RUSH=1`), at three speeds of the processor and of the SD card: the film begins in field 207
with and without the rule, the game's memory is equal in every field up to 214, and every picture of the film comes in
the same field. From the first voice on, memory differs as it does between two starts without the rule. The log line
`boot: the first film picture in field N, S s after the first field began` says what a console did.

## The console's settings in the flash

A Dreamcast keeps its language and "stereo or mono" in the system partition of its flash (`0x1C000`, 16 KiB), in a
block only the boot ROM writes. A start from the snapshot begins with that partition empty. The game's library formats
an empty partition by itself but has no settings block to put in, and the game's Options page "Sound Output" then asks
for the sound up to 500,000 times (the loop at `0x8C900E80`) before it goes on: the game stood still for 2,800 fields
on the PC runner, and players of 0.5.0 and before had to close it. So the flash call DELETE (`hle_flashrom` in
`hle.c`) puts the block in (English, stereo or the kept choice) when the program formats a partition that has no
header; with a header the DELETE is the library's own clearing out of a full partition, and stays plain. Until the
program formats it the flash is empty as before, so older recordings replay unchanged, unless Sound Output was opened
in them. `flash_settings.h` has the layout; the preparation below uses the same function. `tests/flash_check.c` plays
the library's part.

The flash itself ends with the app; the player's choice does not. The core reads it out of the partition after each
write of the program (`dc_flash_settings_written`, `dc_sound_output`), and the app writes it into `settings.txt`
between two fields (`sound_output`, `sound_output_keep` in the 3DS `main.c`), only when it changed. At the next start
`dc_set_sound_output` gives it back: the block of a partition the game formats is made with it, so the page shows it,
and the sound chip starts in it ([sound.md](sound.md), "Mono"). When the card cannot be written the choice holds until
the app closes. A session log names the choice it started with (`sound: output mono`), and a replay starts with that;
a log without the line is older and started in stereo. The preparation below never sees the choice.

## Without a snapshot: the preparation from the disc

When the content folder holds no `postpal-main-ram.bin` (the file certainly absent: one that is there but cannot be
read is never replaced), the app makes it at its first start, and the PC runner with `SA_PREPARE=1`
(`source/core/hw/coldboot.c`):

1. Main RAM as the boot ROM leaves it (the syscall vectors and stubs above, IP.BIN at `0x8C008000`, `1ST_READ.BIN` at
   `0x8C010000`, checked against its hash), and the CPU handed to IP.BIN's bootstrap at `0xAC008300`.
2. The game's own start-up code runs on the exact engine's interpreter, so every host makes the same bytes. It needs
   what the snapshot start never uses: a flash formatted from the start, a composite cable, the operand cache as RAM for
   IP.BIN, an empty memory card, the drive-mode answers, a disc time and a fixed clock. Each is a switch only this
   route turns on. The controller bus's list is read as in play, also where a replay reads it the old way
   ([saves-vmu.md](saves-vmu.md), "The controller during a save").
3. START on the TV Setting screen keeps 50 Hz, as the installer's snapshot did. The run stops at the instruction
   count of the main loop's first pass in game mode 1 (`GAMEID_COLD_CYCLES`), where `boot_apply_postpal_state`'s
   state holds.
4. The image's hash must equal `GAMEID_COLD_FNV` (`gameid_tab.h`, from `tools/disc/mkgameid.py --cold`); then it is
   written and the start goes on as from a file that was there. It differs from the installer's snapshot in 138
   bytes of scratch, timer and stack values, of which four outlive the first 1,000 fields; the game never reads
   them. A recording replays only on the image it was made on: the replay says so in plain words when the `game:`
   line's file hash differs.
5. The file is written as a `.tmp`, read back and given its name only when the card returned the bytes written;
   otherwise the start goes on from memory. A later start logs a line when its image is neither the prepared one nor
   the installer's snapshot (`GAMEID_SNAP_FNV`), and still starts: mods and other snapshots exist.
6. When the hash differs although the disc's IP.BIN and boot file passed, the log gets each MiB's hash next to the
   expected one (`GAMEID_COLD_MIB`), and the app says the game could not be prepared on this console. Closing the app
   during the preparation ends it quietly; the next start begins again.

The float operations are the one place where a console could compute other bytes than the PC: the New 3DS's VFP11
gives +0 for a flushed tiny negative result, reads a subnormal operand as +0 and decides tininess before rounding
([sh4-fpu.md](sh4-fpu.md)). The PC tool counts every case where the two hosts could differ
(`SA_COLD_FPCHECK=1 SA_COLDBOOT=<folder>`): per operation, subnormal operands, results and the interpreter's own
intermediates (FMAC, FIPR, FTRV) that are flushed, NaNs, out-of-range conversions, FCNVSD and FCNVDS, and every
instruction run with FPSCR.PR or SZ set; its exact values are computed with the PC's flush mode off. Through the stop
there is no such case in 103,676 float operations, and no instruction runs with PR set; the only maths call is the
square root, correctly rounded on both. `SA_COLD_FPSIM=1` is a consistency check only (it writes the VFP11's answers
for FADD, FSUB, FMUL, FDIV and FMAC). The preparation runs the sound driver on the interpreted ARM7 on every host
(the compiled driver needs the generated code, which the preparation turns off); a runner built with or without it
makes the same image.

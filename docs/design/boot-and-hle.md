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

## Without a snapshot: the preparation from the disc

When the content folder holds no `postpal-main-ram.bin` (the file certainly absent: one that is there but cannot be
read is never replaced), the app makes it at its first start, and the PC runner with `SA_PREPARE=1`
(`source/core/hw/coldboot.c`):

1. Main RAM as the boot ROM leaves it (the syscall vectors and stubs above, IP.BIN at `0x8C008000`, `1ST_READ.BIN` at
   `0x8C010000`, checked against its hash), and the CPU handed to IP.BIN's bootstrap at `0xAC008300`.
2. The game's own start-up code runs on the exact engine's interpreter, so every host makes the same bytes. It needs
   what the snapshot start never uses: a formatted flash settings block, a composite cable, the operand cache as RAM
   for IP.BIN, the Maple list's NOP entries read as one word, an empty memory card, the drive-mode answers, a disc
   time and a fixed clock. Each is a switch only this route turns on.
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

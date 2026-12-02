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

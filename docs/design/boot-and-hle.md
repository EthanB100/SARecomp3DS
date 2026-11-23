# Boot and BIOS calls

1. Load the 16 MB snapshot into main RAM and apply the post-PAL CPU state
   (PC `0x8C053CA2`).
2. The snapshot routes every BIOS syscall vector to the stubs at
   `0x8C001100 + 0x20*n` (`rts; nop`). The interpreter intercepts those
   addresses and services the call natively. GD-ROM commands read sectors
   straight from the GDI tracks.
3. Hardware registers were not part of the snapshot. The ones that matter
   are restored from what the game itself programmed:
   - `SB_IML6NRM = 0x002807EC` and `SB_IML6ERR = 0x0E`: Kamui init at `0x8C653598`.
   - `SB_IML4NRM = 0x0007F000`: the interrupt-chain table at `0x8C893780` has
     level-4 sources `0x0A00`-`0x0AC0` registered, which are ISTNRM bits 12-18.
   - The video registers (SPG and video output): Kamui's own copy of what it
     last programmed, at `0x8C8A2F6C` (the layout `0x8C653384` writes out),
     the PAL 576i set the 50/60 Hz screen ran in. They set the length of a
     field (next section).

   Without the interrupt masks the game spins forever at `0x8C051794`,
   waiting for a vblank counter.
4. The video mode is applied (next section).

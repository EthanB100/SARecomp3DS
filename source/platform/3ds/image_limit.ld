/* Implicit linker script, added to devkitARM's 3dsx.ld by the Makefile's
 * LDFLAGS: the link fails when the program image would not fit the 3DS code
 * region.
 *
 * The 3DS loads text, rodata, data and bss into the code region at
 * 0x00100000, which ends at 0x04000000 (0x03F00000 bytes = 64,512 KiB, with
 * SpecialMemoryArrange false as in cia/sarecomp3ds.rsf; the IPC buffer mapping
 * area follows; Citra and Azahar use the same constants). The kernel maps
 * whole pages, so the end of bss rounded up to 4 KiB counts. Azahar's
 * high-level kernel may start a larger image, real hardware does not have to.
 * Room is checked in docs/design/threaded-tier.md ("Threaded tier", program image). */
ASSERT(ALIGN(__end__, 0x1000) <= 0x04000000, "program image (text + rodata + data + bss) ends past 0x04000000, the end of the 3DS code region (64,512 KiB from 0x00100000): lower the recompiler budget (tools/regen_tables.sh --budget-kb / --hot-min), see docs/design/threaded-tier.md")

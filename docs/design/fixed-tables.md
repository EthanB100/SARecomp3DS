# Fixed tables and the CPU struct

Header-level changes that make generated code load less. The generator and the generated sets are untouched.

## Main RAM at the game's own address

On the 3DS the emulated main RAM lies at `0x0C000000`, where the Dreamcast has it. The game's pointers differ from that
only in their mirror bits (`0x8C`, `0x0C`, `0x8E`, ...), so `mem_host` clears bits 31, 29, 25 and 24 with one `bic` and
has the host pointer; it points into main RAM exactly when its top byte is `0x0C`, one compare (`MEM_HOST_OK`). Before, an
access looked its top byte up in a table of 256 bytes and made the pointer with two more instructions.

- **A group** of accesses (`mem_grp`) needs one compare, on its last address: the mask clears the two low bits of the top
  byte, so that byte of the sum is `0x0C` only if the first address is in main RAM and the group ends in it.
- **A store** must also find that no watched code lies in its line. `mem_host_store` tests both with one branch: the look-up
  runs only if the compare was right (`ldreqb`), and one unaligned load reads the bytes of up to four lines. So a page of
  zeros follows the table.
- **The rare mirrors** (`4C` to `4F`, `6C` to `6F`, `CC` to `CF`; the game has no pointer there) fail the compare and take the
  slow way, which knows main RAM too.
- **No other place will do**: the address is compiled in. If a console refuses it, `main()` says so on a page and stops.
- `-DSA_NO_GUEST_RAM` builds the old way (RAM at `0x08000000`, the tables from `0x0C000000` on), to compare the two on a
  console. `-DSA_GUEST_RAM` gives a PC runner the new one: its RAM is mapped at `0x0C000000` too, and all its checks run
  through the same tests, but for the assembly of `mem_host_store`, which the PC has in C.

Counted in the simulator over 40 pictures of five slow acts, both programs in the compiler's order: 220,000 of 5.5 million
instructions a picture less and 10,000 of 177,000 misses of the code cache, about .63 ms a picture.

## Three tables at fixed addresses

On the 3DS `g_code_line` (512 KiB and a page of zeros) lives at `0x0D800000`, `g_recomp_front` (512 KiB) at `0x0D900000` and
`g_ram_top` (256 bytes, a page of its own) at `0x0DA00000` (`mem.h`, `MEM_*_ADDR_3DS`). `__system_allocateHeaps`
(`source/platform/3ds/hwsys.c`) maps main RAM first, then its guard gap and the tables, each as a block of its own, all or
none; static asserts keep them apart from each other and from the newlib heap, and each address is an ARM immediate.
`mem_init` checks them again and logs `mem: fixed tables ok`. Natives still ask `g_ram_top` (`MEM_RAM`).

A base is made by `MEM_FIXED_BASE`, an asm that only moves the constant into a register: a plain constant pointer gets
folded into every use and grows the code. The asm is not `volatile`, so GCC still hoists it. `recomp_next_entry` indexes
`g_recomp_front` directly, saving a load per chain test.

`-DSA_NO_FIXED_TABLES` makes the tables ordinary arrays as on the host, in case a kernel refuses the mappings. Their three address
names do not exist then, so code that needs one as a number asks `SA_FIXED_TABLES` first. `tests/run.sh arm_builds`
compiles every file that is not generated that way.

## The hot fields of `Sh4`

`Sh4` (`source/core/sh4.h`) is 32-byte aligned and the fields every block touches fill two cache lines. The
`_Static_assert`s after it pin an order other code relies on: `idle_skip.c` snapshots `r`..`pr`, `fpscr`..`xf` and
`expevt`..`tra` with one `memcpy` each, and `boot_apply_postpal_state` clears everything before `irq_dirty` with one
`memset`. Moving fields needs no ABI bump; make rebuilds through the dependency files.

## Memory slow paths

`mem_grp` and `mem_grp_st` give each failing test its own `UNLIKELY` branch. A combined test let jump threading make the
slow tails look likely and kept them inline; separate, they move to the cold text
([hot-cold-split.md](hot-cold-split.md)).

## `ftrc` through `vcvt`

`ftrc_f32` and `ftrc_f64` (`sh4_ops.h`) use `vcvt.s32`, which truncates and saturates as the SH-4 does except that NaN
gives 0, not `0x80000000`; one compare fixes that. `ftrc_ref` is the rule in C, used on the host.
`tests/ftrc_check.c` checks every float pattern and many doubles, and also builds as a 3DS app; every boot
`sh4_init_tables` checks a sample and logs `ftrc: self-check ok (N values)`.

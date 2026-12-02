# Fixed tables and the CPU struct

Header-level changes that make generated code load less. The generator and the generated sets are untouched.

## Three tables at fixed addresses

On the 3DS `g_code_line` (512 KiB) lives at `0x0C000000`, `g_recomp_front` (512 KiB) at `0x0C100000` and `g_ram_top`
(256 bytes, a page of its own) at `0x0C200000` (`mem.h`, `MEM_*_ADDR_3DS`). `__system_allocateHeaps`
(`source/platform/3ds/hwsys.c`) maps each after the RAM and heap; static asserts keep them apart, and each address is an
ARM immediate. A table that does not map panics at boot; `mem_init` checks them again and logs `mem: fixed tables ok`.

A base is made by `MEM_FIXED_BASE`, an asm that only moves the constant into a register: a plain constant pointer gets
folded into every use and grows the code. The asm is not `volatile`, so GCC still hoists it. `recomp_next_entry` indexes
`g_recomp_front` directly, saving a load per chain test.

`-DSA_NO_FIXED_TABLES` makes them ordinary arrays as on the host, in case a kernel refuses the mappings.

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

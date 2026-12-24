# Whole functions

A generated block is a few instructions long. It loads the game's registers from the CPU structure, works and writes them
back, and every jump, call and return goes from block to block. A whole function is a routine of the game as one C
function, from its entry to its return, loops and calls included: the registers stay in the 3DS's own.

Whole functions stand beside the blocks and replace none. When one meets something it has no answer for, it writes the
CPU's state and the blocks go on from there. Only the fast engine has them.

Config `whole=1` runs them, `0` the blocks. On the PC runner they run unless `SA_WHOLE=0`. A set without them works as
before; `build.sh` and the log (`sys: whole`) say so.

| File | What |
|---|---|
| `tools/recomp/sh4gen_whole.py` | the generator; its head says how a function is made |
| `tools/recomp/whole_functions.txt` | the routines, and where a native stands inside one |
| `tools/recomp/whole_natives.txt` | the natives they call, and the registers each leaves alone |
| `source/core/whole.h`, `whole.c` | the rules, the look-up's part, the calls out and back |
| `source/core/whole_gen.h` | what only the generated files use |
| `source/recomp_fast/recomp_whole*` | made from the game, never committed ([BUILDING.md](../BUILDING.md)) |

## The rule

Wherever code outside the function can run, the CPU structure and RAM hold the whole state as the blocks would have it:
the registers, T, PR, the slice, every word of the stack. After a call the function takes nothing from before it but
constants. So it does not matter whether this function or the blocks go on next, nor in which order calls come back.

One exception saves most of the loads: a register may stay in its local across a call that is known neither to read nor to
change it, a native's or another whole function's. A function that has to leave right after such a call writes it then.

What a register held is never assumed to survive a call to unknown code. The game's compiler keeps r8 to r14, and an address
in one of them is often used again after a call; the function then compares the register with the address it expects, and
leaves when it is another.

## In

The look-up gives out a function's row for its entry while every byte the function was made from is as it was: its
instructions, its literals, its jump tables, and those of the functions it calls directly. The bytes are watched like a
block's. The row runs the function when no interrupt waits, the slice has room, the FPU is in the mode the game nearly
always uses (PR = SZ = 0), r15 lies in the game's stack and the 3DS's stack has room; else the block that stood there.

## Out

A function asks at the end of every loop and after every call whether it may go on. It leaves when

- less than 8,192 instructions of the slice are left,
- `c->irq_dirty` is set: an interrupt, a stop, a store into code,
- a call came back to another address or not at all.

It writes the registers and says so, and every function above it on the C stack does the same, down to the dispatcher. The
blocks go on at the address in PC. The generator proves that no way from one question to the next is longer than 8,192
instructions, so a slice always ends in the blocks, on the instruction it would have ended on without whole functions.

A loop that neither stores nor calls has the idle check of the blocks. A routine with a sync point
(`source/core/fast/fast_sync.def`) inside, one that takes words off its caller's stack, or one with an instruction that has
no template is refused with a sentence and stays with the blocks.

## Calls

| To | How |
|---|---|
| a whole function | directly, in C. A call that closes a circle asks first whether the stack and the slice have room |
| a native | its called form: an ordinary C function that does what the native does and returns |
| an address from a register | what the look-up last gave out there: a called form or a whole function |
| anything else | the dispatcher's loop, until the game is back at the return address with the same r15 |

A native is never called by its name. Its address has a cell that the look-up fills and that every invalidation empties, so
a native that is switched off or whose code was overwritten is not called. A called form may refuse, before it has done
anything; the call then goes through the dispatcher's loop.

Code that runs in that loop ends in a jump to the return address, which has a block of its own. It must not run while the
function waits. So the look-up gives out `whole_back` for these addresses: it returns to the function that waits, or runs the
block when nobody does. The generated blocks learn the addresses, and the entries of the functions, from
`recomp_whole_marks.h`; only the block files that name one are compiled again when the list changes.

## The compiled files

They are ordinary C and are compiled with `-frounding-math`, as the function tier's are ([sh4-fpu.md](sh4-fpu.md)): the
compiler sees constants and must not compute with them in its own rounding mode. The game's stack is read and written
through one pointer without a test, since no code lies there. Every other access has the tests of the blocks, but for stores
to constant addresses in the game's own data.

## Checks

`source/platform/host/wholecheck.c` (PC runner, `SA_WHOLE_SHADOW=1`) runs calls of a recording twice from the same state,
by the interpreter and by the function, and compares all of RAM, the registers and what the drawing hardware was sent. It
runs them again with a forced leave at each question, with changed data and changed code, and with callees that do what no
routine of the game does ([TESTING.md](../TESTING.md), "Whole functions": every switch, the gate `whole-shadow`, the planted
faults). With `hidden_draw` or the far triangles on, the interpreter does work that the apps leave out: then
`SA_WHOLE_REF=1` compares with the blocks instead. A kept register that a native changes only with such a switch on shows
in no other run.

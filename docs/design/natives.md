# Native blocks

The sets of native blocks in detail; [native-sets.md](native-sets.md) lists them and their switches.

## The contract

A native must leave exactly the state the interpreter would:

- Code is cut into segments between loop heads, each with a fixed instruction count. A segment runs only if it fits the
  slice; otherwise the block leaves at its first PC and generated code or the interpreter finishes. The table cost is 1.
- After a store-queue flush or slow store the block leaves if an interrupt is pending or watched code was hit.
- `ldc ...,sr` goes through `sh4_set_sr` and ends the segment.
- Memory goes through the same paths in program order; floats use `sh4_ops.h`'s expressions; guest quirks are kept.
- Every taken backward branch calls `idle_check`, except in loops that store on every pass.
- Each block depends on FNV-1a hashes of its code ranges and literal pools.

Six rules leave the instruction count out, on purpose and only in the fast engine: the sphere query's far triangles, the
placed objects that are far away, the water as one thing, the work of the step that is not drawn, a model nobody can see,
and Tails drawn once, below.

## The Ninja blocks

`ninja_native.c`, asked first: the textured strip submit, the transform, the lighting, the near-clip walker and the
triangle clipper. A vertex for the TA FIFO goes through `ta_strip_vertex`, which does exactly what `ta_fifo_write`
would (`SA_TA_SLOW=1` keeps the old path).

`g_nj_draw` (config `njdraw`, host `SA_NJ_DRAW`, default 11) switches the second pass below. Proofs: `tests/run.sh
njdraw`, `texstrips`, `njcw`, `njlt` (forged states with each bit off and on, planted faults) and `SA_NJ_CHECK=1`.

### Strips bound for a RAM list

`tx_ram_fused`, bit 1. A quarter of the submit's calls write into a display list in main RAM. The submit picks its sink
once per call (TA, RAM list, else segments) and the RAM sink writes each vertex where the flush would, in program order,
moving `mem_stores` as the segments do.

### The strip submit, once a call

`texstrips.h`, bit 8. The submit came in parts that know nothing of each other: the head, the question which sink there is,
the run of strips, the capture's pass over that run (`ta_strips`), the tail. Each part read the registers and switches
again, every strip asked again what cannot have changed since the last, and a vertex was written into a buffer, read back
and written three times more as corners of triangles. `tx_once` does a mesh set's plain strips from the call to the return:

- Everything is asked at the start: where the set, its lists, the vertices, the colours, the strip counter and the stack
  word lie, that no watched code is under a store, what the TA is doing. One number then says how many vertices fit all of
  it, and a strip asks only that and the slice.
- On the way to the TA a vertex goes from the game's vertex buffer straight to its three places in the captured triangles
  (`ta_tris_open`, `ta_tris_close`), the first two of them side by side. The texture coordinates are made one vertex ahead,
  because the ARM11 waits long for a float multiplication; for that the two inner loops are written in assembly, with a
  form in C beside them for the PC.
- Drawn by index (`stripidx`) the strips themselves are written into the arena, and a list in RAM gets its 32 bytes a
  vertex, each vertex read and written in the game's own order.
- The strip counter is stored once, not twice a strip: nothing can read it in between.

What does not fit goes to the parts, from the strip where it stops fitting: environment-mapped sets, strips of fewer than
three vertices, a short slice, the ends of the lists and of the capture's arrays, what a model outside the picture would send
to the TA. The guest's state, the triangles and the log's hash of the TA's stream are the same as before.

### The clip walk's all-in runs

`cw_run`, bit 2. A run of triangles with every vertex in front is one loop whose vertices stay pending and go to the TA
as a whole strip; they are sent before any other triangle, exit or clip. Vertex parameters raise no interrupt, so the
deferral is invisible.

### The near clip as plain code

`nearclip.h`, config `njclip` (a bit a part, default 7; host `SA_NJ_CLIP`). The walk and the clipper follow the game's
instructions one at a time, through the register file and with a test of every address. These forms give the same results
from locals and then write the state the game's code leaves: both register banks, the float registers, `mach` and `macl`,
the window words, the clipper's records and the stack words, the store queues, the store count and the charge.

- `1`: with no strip open, triangles wholly in front of the near plane are skipped in one loop.
- `2`: a triangle with one or two vertices in view is cut by one routine. That always means two crossed edges and three or
  four vertices out. The registers the clipper leaves follow from its records.
- `4`: whole strips. A strip is looked over first; when nothing in it is odd and the slice holds all of it, it runs in
  locals, and the vertices of many strips go to the TA in one call. The state is written once, for the last strip.

Odd cases go to the walk's own code, from the same place: a depth of 0, 1, denormal, infinite or NaN; lists or windows
outside main RAM or over what is stored; a watched line; a pending interrupt; a short slice; a full batch.

The tests of the windows are made once a call and hold until the old clipper has run: with the other register bank at the
call it gives other `r0` to `r7` back, so they are made again after it.

`tests/run.sh nearclip` compares both on forged states and must report each planted fault.

### What lies outside the picture

`offscreen.h`, config `offscreen` (a bit a part, default 7; host `SA_OFFSCREEN`, off unless named). The game leaves a model
out when the sphere around it is out of view. That test is coarse, so about one drawn model in six has every point outside
the picture, and nearly every triangle that the near plane cuts lies there too. The chip threw them away after their
vertices were made, sent and turned into triangles. Now they are not sent:

- `1`: a model in front of the near plane whose points all lie beyond one same edge;
- `2`: the same for a model with points on both sides of the near plane, or behind the eye;
- `4`: in every other model, a triangle that the near plane cuts and whose corners all lie beyond one same edge.

The question is asked right after the transform, on the points as it leaves them (`md_outside`): the first point is
inside in most models, and that is the end of it. The edges are 32 dots outside the picture, for the rounding of the
transform and of the clipper and for 3D, where each eye sees up to 25 dots past the sides (31 with Shape = 4:3) at up to 15
pixels of strength. While the slider asks for more, it is up to 43, and the sides lie 50 dots out (`g_off_wide`): what
the question with 32 dots finds outside is asked again with 50, so a model inside the picture costs nothing more. A 3D stronger than these needs
wider edges; the test asks. Behind the eye the comparisons turn round. A half space holds the whole triangle when it
holds its corners, so nothing of one that is left out can be seen.

**The game sees no difference.** The strip routines still walk the lists' counts and charge every instruction and store,
and they leave the registers, the store queues and the stack as before (`tx_out`, `nc_walk_out`). For that the last strip's
last two vertices, and what the clipper leaves of the last cut triangles, are made after all.

**The picture sees none either**, because two things are kept:

- The range of depths. Every triangle's depth is scaled by the frame's nearest and farthest vertex, sent or not
  (`ta_z_has`, `ta_z_add`): a model brings its own nearest and farthest point, a cut triangle its corners and the near
  plane.
- The first triangle of a polygon, by which 3D sorts it: a cut triangle is left out only when the polygon has something.

Two rules of the renderer ask every triangle of a see-through polygon: whether it is a flat picture, which picks its
texture's level, and whether it is a leaf card. In eleven recordings no polygon got another answer without its triangles
outside, but that is the game's data, not a proof. A rule that leaves out more than this one has to look again (the gate
`offscreen` compares both answers, in its acts).

The rule holds for a picture of 640 x 480. The game has no other; the capture looks at the register at its start and again
when it is drawn, and turns the rule off for good if it ever changes (`g_ta_640`). About whole models only the fused draw
asks (`drawglue.h`), about a cut triangle every clip walk. A texture that is seen only outside is decoded when it comes
into view, not some pictures earlier.

Proofs: `tests/run.sh offscreen` (the question against doubles; the strips of a model outside), `nearclip` (the
clipper's side) and `onepass_draw` (asked where it should be), each with planted faults; the gate `offscreen`: with
the triangles left out of the hash that lie whole more than 31.9 dots beyond an edge (`SA_PVRHASH_IN`), the pictures
are equal with the rule off and on, and so is the game but for the bytes sent to the chip. With the wide sides the
same holds for 49.9 dots at the left and right (above and below it stays 31.9: 3D moves nothing up or down), and there
the narrow ones fail.

### A model nobody can see

`unseen.h`, config `unseen` (default 1; host `SA_UNSEEN`, off unless named); it needs `offscreen`'s bits 1 and 2. The rule above
spared the chip the triangles of a model outside the picture. The main core still lit the model, went through its mesh
sets and walked every strip. Now the fused draw (`onepass_draw.h` `md_draw`) leaves such a model right after the question:
its points have been moved, and that is all. In Sky Deck act 3 that is one drawn model in three.

The routine has a way out at that place already, for a model that lies whole behind the near plane. `md_unseen` makes the
state with which a model outside takes the same way. What the rest would have left, and something reads later, it writes:

- **The polygon header.** A mesh set changes only the bits of the header words that are its own, so the next model's sets
  keep the rest: the wrap, flip, filter and mip bits, the texture, its size. `md_unseen` goes through the model's sets with
  their materials as the game does and writes what the last one leaves, and the texture's words as the last set with a texture
  leaves them. Without this a later piece of the picture gets another texture setting. For the door that brings the
  library's drawing context (`0x8C03700C`) the words are loaded from it first and stored back, as the game does.
- QACR0 and QACR1, the two stack words that the sets and strips push (the game works with stack words it never set), r0 to
  r7, T and MACL.
- For a model with points on both sides of the near plane, which gives more than half of what this saves: its strips would
  have gone through the clip walk and the clipper, so there are ten stack words, and the clipper's registers in the other
  bank. They are those of the last triangle that the plane cuts. `un_near` looks for it, from the last set back.
- **The picture's range of depths**, by which every triangle's depth is scaled. Where the model reaches out of the range so
  far, `un_depth` goes over the indices of its strips and adds the least and the greatest depth, as the capture would have
  (1.0 as well for a triangle that the near plane cuts). The strips of a see-through set go to a list in RAM, which the game
  sends later in the same picture; the range that counts is the one at the picture's end.

Not written: the points' colours, the clipper's records, the see-through list's words, and how far the two lists go; the
next model writes there. Nor fr0 to fr11 and FPUL and the store queues. Nobody reads these but the model itself. Old words
of the store queues do get further: the library sends a line of which it has set only the last half (a sprite's corners in
the points' buffer, read back only after a look at the line's last word), and a polygon without a texture gets a texture
word and offset colours that the chip and the renderer do not look at.

It is drawn as ever, with nothing written before, when

- it is one at the near plane, and a set of it has no texture or reflects (the game clips those with other routines), or a
  point lies right on the plane;
- it is one at the near plane, the last triangle that the plane cuts belongs to a set without light, and a corner of it is
  point 512 or a later one of the model. Such a set takes its offset colours from a table of 512 zeros (`0x8C03CF60`), and a
  later point's from what follows it, the lit sets' colours: the clipper's registers then hold those. The largest models
  have more points (one outside on the Egg Carrier has 1,900);
- it is outside only with the narrow sides. The sides here are always the wide ones, 50 dots out, wherever the 3D slider
  stands: what is left out must not depend on it, or a recording made at one height would not replay at another;
- a set, a material or a texture lies where the fused draw would not take it.

The instructions left out are not counted, with the same effect as for the far triangles and for a step that is not drawn:
a load may end a field sooner, and a replay runs in its recording's state (`fast: unseen on` or `off`; none is off). In the
other state the words not written differ in main RAM, so the checkpoints compare sound RAM alone.

Proofs: `tests/run.sh unseen` (forged models at the picture's edges, by the real stages) and the gate `unseen`: in running
sessions every such model is drawn both ways and every word compared but those above (`SA_UNSEEN_CHECK`,
`source/platform/host/unseencheck.h`), with planted faults; sessions with the rule off, on, mixed and with the words not
written filled with rubbish give the same game and the same pictures; and with nearly every model put beside the picture
the empty pictures and the game are the same with the rule off and on.

### The lighting clamp in integer

`lt_clamp_loop`, bit 4, off by default. Palette positions become indices with one `vcvt.s32.f32` and `usat` instead of
four float compares, matching the float path for every non-NaN; a non-finite batch is recounted the old way. The PC only
models the instruction, so a boot sample runs the edge floats through it and logs `nj clamp: N of N`; the clamp is used
only when that holds. `tests/run.sh ltclamp` checks every float.

## The first game set

`game_native.c`: short hot loops whose cost was block dispatch (waits, visibility, searches, fills and copies, PRS
decompression, motion keys, normals). `SA_GAME_NATIVE_STATS=1` prints per-block counts.

### The collision world's searches with an index

The collision searches (`gn_cwa`, `gn_cwb`; config `cwindex`, host `SA_CWI=0`) answer two nested list walks from an
index built per run, leaving what the walk leaves, including its instruction count and the idle detector's state.
`SA_CWI_ORACLE=1` compares every answer with the walk.

### The searches in closed form

Config `walkcf`, a bit a search (default 63, all of them; host `SA_WALKCF`): 1 `gn_listc` and 2 `gn_liste`, a key in
a list; 4 `g2_walk`, the list of objects near a point; 8 `gn_listd`, a key in an array; 16 `gn_keys`, the place in two
streams of motion keys; 32 `gn_bsearch`, the halving of a key table. They look through data and store nothing. A run
is one loop over the data itself and one write of what the game's loop leaves: registers, T, the instruction count,
the idle detector after the branches (`idle_after`), and the few instructions after the loop. Only when all the data
lies in one mirror of main RAM, the loop takes at most about `WCF_MAX` branches and the whole run fits the slice;
otherwise the loop runs pass by pass (`gn_listc_steps`, `g2_walk_steps` and so on). `g2_walk` keeps its float state by
running the same helpers in the same order, and the addresses of its last records in a small array that is used again
every 2,048 instructions, so a long walk (one of 650 records is on record) is answered like a short one.

`SA_WALK_ORACLE=1` compares every answer with the interpreter, `SA_WALK_FUZZ=n` drives the natives on forged data, and
`SA_WALK_PLANT=k` plants a fault (a wrong register left behind among them). After any change run the gate `walk-fuzz`:
it is the only check of endings no recording reaches. It also changes every instruction of the searches' code in turn: the
native must then be refused (its guard covers all the code it answers for).

### Small routines

Config `routines` (a bit each, default 65535; host `SA_ROUTINES`), `routines.h`: routines that did step by step what one
pass can answer (bits 2048, 16384 and 32768 have their own sections below: "A very long line", "Level pieces that can
move", "A light that stands there many times"). Memory, stack leftovers, registers, instruction and store counts end up
the same, and so does the idle detector, but for the bits 16, 16384 and 32768: behind these it may hold something else,
though only where its next question starts it anew, so nothing comes of it. What the conditions do not cover runs as
before.

- `rt_tree`, bit 1: the search for a joint in a skeleton (`0x8C056678`), which calls itself at every node. The calls are
  kept in two small arrays; the counter and the stack words of the last call at each depth are written once.
- `rt_path_in`, `rt_path_wrap`, `rt_path_walk`, bit 2: the place on a path at a given distance (`0x8C089738`,
  `gn_path`): the checks, a closed path's wrap with what its library calls leave, and the sum of the segments' lengths.
- `rt_far`, bit 4: the loop that brings in the level's objects (`0x8C09133E`). Nearly every entry is too far away; those are
  passed over together and what the last one leaves is written once. An entry that comes near runs the old steps. Used
  where "The placed objects that are far away" (below) is off or leaves the search to the game.
- `rt_range`, bit 8: whether an object is near enough to stay (`0x8C09190C`, `0x8C091928`, `gn_range`). Only the test
  against the first point; the game's code asks the others and removes the object.
- `rt_words`, bit 16: the word copy into and out of video memory (`0x8C652480`); each page it touches is marked once, and
  a copy to main RAM stops before a watched code line.
- `rt_misses`, bit 32: the scan of the video memory allocator's records (`0x8C664A3C`; `fb_block_drop` in the rebuilt
  code). The passes without a hit follow from the addresses.
- `rt_prs`, bit 64: unpacking a file (`0x8C04C5E0`, `gn_prs`; 6 MB in a level load). Token after token on host pointers;
  registers, counts and the idle detector are written once, when it stops. Every limit (the slice, the end of RAM, the
  next watched code line) is one number, the instructions that may still be charged. The game's code takes over at the
  end of the slice, at a watched line, at the end of the file and for a copy from in front of RAM.
- `rt_other`, bit 128: the search for a record by its first word (`0x8C64E6EE`, `gn_search`; 1.6 million records of 68
  bytes in a level load). The records before the one wanted are passed over in one loop.
- `rt_head`, bit 256: a polygon header built from the drawing state (`0x8C654DA0`). A small sprite sets its state one item
  at a time, and every item has the whole header built again, about four times a sprite. `rt_head` answers the calls as
  the sprites make them (one of four flags, no texture: all but about one in 10,000 in a recorded fight of the last
  boss); `rt_head_any` every other call, in the order of the game's code.
- `rt_hcopy`, bit 512: that header handed to the library (`0x8C655560`, called after every build): the state's words into
  the library's block, the kind of parameter from a table, the parameter itself. `rt_hcopy` answers the two kinds of play
  in lists that are not a modifier's, `rt_hcopy_any` the rest. A state over the words written is left to the game's code.
- `rt_state`, bit 4096: one item of the drawing state set, as a small sprite does up to four times: fog off (`0x8C63FA28`),
  fog on (`0x8C63FA58`), how to blend (`0x8C605568`). Each of these stores a flag and a value and calls the two routines
  above; `rt_state` does all of it in one go, for the one place in memory where the state is in play. Any other call runs
  on in the game's code, which finds `rt_head` and `rt_hcopy` as before.
- `rt_sprite`, bit 8192: a small sprite drawn (`0x8C63EEB4`), flat against the screen or as a square in space: the header and
  its four corners written where the list goes on in main RAM, with what the library's seven routines behind it leave in
  their blocks, the store queues and the registers. All is worked out before the first word is written. Left to the game's
  code: another list than the translucent one, a list that goes straight to the graphics chip, a square that the near
  plane cuts, a sprite over the words written.
- `rt_pairs`, bit 1024: every object against every other, once a step (`0x8C0342E0`, `gn_pairs`). Nineteen loops put the
  entries of nine rows against each other, at 90 instructions or more a pair, and nearly all pairs are too far apart to
  touch. Those are passed over together, most of them after one subtraction, and what the last one leaves is written once.
  A pair that could touch runs the game's own code. In the fast engine that code then returns to the native: the return
  address it gets lies in main RAM's mirror (`0x0C03....`), where no block stands and no direct link leads, so the lookup
  can give the native there. In the exact engine the rest of that step's pass is the game's.

Proofs: `tests/run.sh routines` (forged calls against step-by-step models of the game's code, planted faults); the same
test built with `-DROUTINES_REAL` against the interpreter on the game's own code (its header has the command; it needs your
RAM image), which then changes each byte of that code that the answers rest on: the lookup must refuse the native;
`tests/run.sh native_lookup` (which of them the lookup gives out, by switch, by code and in a mixed run); and on a run
`SA_ROUTINES_CHECK=1`, the interpreter beside every answer. For `rt_pairs` also the gate
`pairs-forge`: its whole pass, with the game's own code for the pairs that touch, on rows forged out of the running game's
objects (`SA_PAIRS_FORGE`, `platform/host/paircheck.c`).

### Level pieces that can move

Config `routines`, bit 16384; `pieces.h`, `gn_pieces`. The game tests its players against triangles in lists by height. A
piece of a level that stands still is made into triangles once; one that can move (water, lifts, doors, rubble) is made
again at every step: its models are walked, their points moved by the matrix, and every triangle gets a record with its
centre, the square of its reach and its material. In a level with many of them (Chaos 4's water, Windy Valley 2, Twinkle
Park) that was a sixth to a fifth of a picture's instructions, about 900 a triangle.

The native begins where the pieces of the step are counted (`0x8C02907A`, the second half of the routine at `0x8C028EC2`)
and does all of them: the node from the free list, the lists emptied, the matrix pushed, moved, turned and scaled as the
library does, the walk over the models with those below and beside them, the points, the triangles, the lists joined, the
words that the game keeps in between. Every word is stored once, with its last value; the stack below the routine and the
matrix stack are left as the game's calls leave them, since the game reads words there that it never set.

- Before the first word of a piece is written, a look ahead over its models says whether all of it can be done here: every
  pointer in main RAM and outside the pools and lists, no strip over 1,024 points (there the game prints a message), at
  most eight models below each other, room on the matrix stack, a free node behind the one it takes, no watched code
  under what is written, and enough of the slice for the most it can cost. If not, the game's code does that piece and the
  rest of this step's. It never stops in the middle of a piece.
- When the free records run out in the middle of a model, it does what the game does: that triangle is left out, and the
  rest of that model with it.
- A triangle's numbers are worked out in one go, two triangles a turn since every other one of a strip is the other way
  round. Heights and reaches are compared as whole numbers, which is the same for floats that are numbers. One look at the
  sum of the moved points' heights, at the matrix and at the piece's height tells whether they are; if not, `pc_strip_any`
  goes through the strip with the game's own compares.
- No native may stand at the loop's head or at a place its calls come back to: direct jumps lead there, and a lookup that
  gives a native for such a place would turn every direct jump off (`recomp.c` links_build).

Proofs: `tests/run.sh pieces`, and its form with `-DPIECES_REAL` against the interpreter on the game's own code; on a run
`SA_ROUTINES_CHECK=1`.

### The water as one thing

Config `water` (default 31), host `SA_WATER` (default 0); `water.c`, the fast engine only. The water of the fourth Chaos is
two sheets of 330 triangles. The game makes both anew at every step, though only the heights of their points change, and
walks through all of them at every question about the ground. The triangles over a point are the same ones in every step.
So a sheet is looked at once, and from then on:

- **bit 4, new heights.** The records stay where they are, in their list's order, and get the heights that change: the
  middle's, the three corners', the radius, five words of sixteen. When a record is freed and taken again in between, or lies
  elsewhere, all its other words are compared first.
- **bit 8, the questions about the records** (with bit 4): the near list for a sphere (`0x8C028BFE`), the six ways around a
  point (`0x8C029400`, for pieces that stand still beside a sheet; they get such a table from their records), the heights in a
  piece's list (`0x8C02D2E0`). They look only at the triangles whose box holds the point, or whose middle is near enough. 32
  slices of the ground each way and 32 of the heights have a bit for each triangle that touches them; two or three words and-ed
  say which triangles to look at.
- **bit 16, heights when they are asked for** (with 4 and 8). A making writes no record, but the first. It compares the model
  and keeps its points' heights, and a record gets its five words when a question comes to it: before its middle or a corner is
  read, and before the near list names it. That is some 30 of 1,320 records a picture.
- **bit 2, the height over a model** (`0x8C02CA00`), which reads the model's points as they are now, not the records: the waves
  move later in the same step.
- **bit 1, a player in flight** (`0x8C02BC60`, Tails alone), in every stage, with or without a sheet. The game asks whether
  the point is too far from each triangle, but takes the triangle's corner from the wrong words of its own frame, numbers next
  to 0. So it asks how far the point is from the middle of the world, and the answer is the same for all triangles. When it is
  "too far", the native says so at once; else the game's own code goes through them. The slip itself stays: it decides how
  Tails flies.

**What is a sheet** is told by its content, not by an address or a stage: a piece that the game makes again at every step, not
turned, not scaled, with nothing below it, whose points keep x and z and whose strips, place and materials stay the same.
All of it is compared at every making and at every question about the model (points and strips by two sums each). Anything
else, and the game's own way is gone for this piece in this step; a piece that does not hold still is left alone for longer
and longer. Up to ten tables, 384 triangles each; no memory of the game's is used.

**The answers are the game's** in all words that the caller can read: what is looked at is tested by the game's steps in the
game's order (rounding towards zero, no fused step), on the same records, also the choice between walking forward and
backward, which decides the order of a near list. What is left out could not pass: the game asks on which side of a
triangle's edges a point lies, by products of differences, and a triangle's box is wider than the rounding of those can
add (`wa_room`). For a flat needle of a triangle
nothing can be said that way; there the game's own limits tell how near the point must be (220 from the first corner, or the
radius and 30 from the middle), and in a sheet it is always looked at.

**Who else reads the records?** Every way to them begins at the list of the pieces' nodes (`0x8C02D548`), which only the game's
collision library names, between `0x8C028BFE` and `0x8C02D540`: the three questions and three more routines (`0x8C02A680`,
`0x8C02B2D6`, `0x8C02D060`). A native stands at all six while a sheet is known. When it does not answer itself, it first has
every missing height written (`wa_settle`), then the game's code goes on. So does a making that finds such a sheet still in the
list. The near list has one more way in: a whole function calls it in C, past the look-up; `WHOLE_DIRECT` asks
`g_whole_near` there (`whole.h`). No other call may go past the look-up at these places, or the game would read old heights: a set
with a direct link to one of them does not verify (`links_build`, `water_stands`: such an address belongs in the generator's
`--nolink` list), and a whole function that calls one of them in C does not compile. The door itself asks the look-up for the
game's code with the natives off (`recomp_lookup_behind`): every look-up of a door has to say no then, or the door finds itself
and stands for ever (Hot Shelter as Gamma did, where routines of the game read the records in every step).

**The registers behind a making** are the game's, though a renewed sheet does without the steps that would fill them: r6, fpul and fr0 to
fr7 as the sheet's last triangle leaves them (`wa_leave`). As Big in Hot Shelter an object writes three of them into its own memory
without having set them. The matrix stack is the game's too, with the unused place that the walk's push fills.

**The scratch registers behind an answer** are not the game's: r1 to r7, fr0 to fr11 and fpul hold what the native left there.
One object that Knuckles meets keeps two of them: an air bubble (`0x8C08702A`) stores them in its own work, at `+0x2C` and
`+0x34`, so those two words of main RAM differ while the bubble is there. Nothing reads them, neither its drawing nor its
collision: it is breathed at the same step, and every picture is the same. An interrupt behind an answer saves them too.
The check fills these registers, like the dead words of the stack and the unused places of the matrix stack, with numbers of
chance (`SA_WATER_JUNK`), and the game's memory stays the same but for such words. Whoever gives another question a native has
to look again for routines that read such a register without having set it.

**Nobody makes a piece unseen.** The tables hold from one making to the next, so every making has to come by its native
(`0x8C02907A`), which asks first what is still a sheet. The generator's function around it (`R_8C028EE8`) has a jump that goes
past the look-up: when the list of pieces is empty, at a stage's first step, it makes them itself, and a table of the stage
before would speak of records that belong to others now. While the water is on, a function with such a place behind its
entry is not used; its blocks run instead (`func_pick`, `water_stands`). The PC runner without generated code does not have that
function: this is seen only with the full one.

- The natives stand at the questions only while a sheet is known: elsewhere those are whole functions or blocks. Each one
  gives the question back to what stood there when a pointer, a watched line, the FPU's mode, a number that is none or the
  slice does not suit it.
- Casinopolis stays as it is: no table is made there and no flight answered.
- The tables are thrown away when a sheet is not among the pieces of a step, and when main RAM is written from outside.
- The instruction count, the dead words deep in the stack and the heights of records that nobody asked for are not the game's, and
  the free records' order can differ. So the state is a recording's, a number for its parts (`fast: water N`; no line: 0), and in
  the other state the checkpoints compare sound RAM alone.

The near list calls a whole function for the pieces near. Such a function leaves r15 at its own frame, so the native sets it
again behind the call. It can hand the game back there, when the slice is nearly over, or at the message of a full list (96
triangles, and the byte at `0x8C752B1C` at 0 or above); the check then lets the interpreter go on from that place to the return and compares that.

**The stack.** The game works with stack words that it never set. Where there is no ground, the ground query `0x8C091B60` hands on two
words of its frame that some finished call left there, and a ring that somebody dropped goes on by them. With such a fall over a bent sheet
an earlier form of the answers gave another game. So every answer, and the making of a renewed sheet, leaves the 6 KB below its r15 as the
game's routine does: the saved registers, the model's words that the walk has counted off, the frames of the arcs for every
triangle that was taken on the way, and what the last triangle looked at has left. Below those 6 KB lie only the moved points of a
model and what is under them. They are not written: only routines with a frame of 4 KB and more reach so deep (six that move a model's
points and four of the system's libraries), and they fill what they read. A model with more than 512 points is left to the game.

A triangle that stands on its edge in one of the six ways' three planes never answers there, but a point exactly on its line
passes the game's three tests, and the normal stays in the frame. A still piece's table knows these lines; a question on one of them looks
at every triangle near it.

Proofs: `SA_WATER_CHECK=1` runs the interpreter beside every answer and every making, on the game's own code, and compares all
that a caller can read and the 6 KB of stack below it, now and then all of main RAM; `SA_WATER_FORGE` asks about other points too, `SA_WATER_BEND` changes
the sheets under the table (points moved, pieces turned, pieces that leave and come back), `SA_WATER_JUNK` writes numbers of
chance into the dead words below those 6 KB, the unused matrices and the scratch registers behind every answer, into the dead words behind every
making of a sheet, and into every record that waits for its heights; `SA_WATER_DIGEST` writes a hash
of the game's memory at every making, equal with `SA_WATER=0` and `31`, on the same bent sheets too; 26 planted faults
(`platform/host/watercheck.h`). The gate `water` does all of it in sessions of the warp bot, and plays the fight to its end as
Sonic (`SA_WATER_WIN=1`: Chaos' health is 1) and the stage behind it.

### A light that stands there many times

Config `routines`, bit 32768; `lights.h`, `gn_lights_...`. The library that draws the game's general models (E-101 mkII,
Chaos 4 and the Chao, among others) keeps a table of up to 32 lights. The game enters its main light there again after
every death and at every arrival in a place, a stage's next act and a field's next part among them, and never takes the
old entry out, so after some thirty of them the table is full of it. Two fields are the exception: the game's change of
part leaves the light alone in the Mystic Ruins and in the Past, so going between their parts adds no entry, while
coming there does. Every object drawn in this way then had the light's work done once for each entry: in E-101 mkII's
fight 25,000 of the game's instructions a picture with two entries, 191,000 with thirty.

Six routines are answered whole, once for each different record in the table:

- `0x8C63CD18`: which lights are on, and which routine each one's kind has. `0x8C63ABC0`: the material set back.
- `0x8C63AC54`: the light's matrix times the view's, its place and direction through it (the product at `0x8C6398BC`, the
  two transforms at `0x8C638E0C` and `0x8C638E68` and the copy at `0x8C604420` are called from here, once an entry).
- `0x8C63C8AC`: the lights with a place against a model's centre. `0x8C63CAC6`: the light's colours times the material's.
- `0x8C63C04E`: the sums of a corner. These are not the same for a light that stands there once and thirty times: the game
  adds it thirty times and so makes the corner brighter, up to a limit, and the picture stays so. The dot product, the power
  and the products are worked out once; the additions are made as often as the game makes them, one after another and in its
  order, because each one is rounded.

The first five only write words of the light's own record that they work out of other words, so doing it twice leaves what
once leaves. Records are told apart by their addresses. The call is left to the game's code, with nothing written, when
there are more than eight different records, when two of them overlap each other or the library's words, when a pointer is
none, when watched code lies under a word written, and, for the queue alone, when a light has another kind than the four
answered here (of 26; 297 kept pictures held three of the four and no other). A corner is done here for lights of the main
light's kind (a direction with ambient and shine); at the first light of another kind the game's own loop goes on.

Proofs: `tests/run.sh lights` (forged tables, queues and corners against a model that goes through every entry; planted
faults), and its form with `-DLIGHTS_REAL` against the interpreter on the game's own code; `tests/run.sh native_lookup`; on
a run `SA_ROUTINES_CHECK=1`. The table is short in a new session, so a measurement on a console has to visit some thirty
places first (parts of the Mystic Ruins and of the Past do not count); the yardstick's route hardly shows this switch.

### The glowing trails

Config `trails` (a bit each, default all), host `SA_TRAILS` (`trails_on.h`); `trails.h`, `plainmodel.h`, `trails.c`.
Some effects are no models: the game works out their corners itself and hands them to the library one polygon at a time.
While Tails holds his spin attack 34 pieces of trail are alive behind the outer tail and 22 behind the inner one, and
each is drawn in both steps of a picture: 112 quads, each with its own copy of the drawing context, its own header and
its own two tests against the near and the far plane. While the lights gather for Sonic's Light Speed Dash 500 to 700
single triangles go the same way. Once he has gathered them, three shells of twenty small models stand round him: sixty
models of mostly 8 points and 10 triangles in every picture, for which the library does as much around each model as for
a large one.

- **Bit 1, the two calls** `0x8C63D354` (a polygon) and `0x8C63D5AC` (a list, strip or fan of triangles) in one piece: the
  corners through the matrix, the far and the near test, the cut, the context, the header and the corners into the list.
  Each word of the list, of the library's block and of the call's frame on the stack is written once, as the game leaves
  it. The frame matters: it is 2 KB that the game never clears, and other routines read what lies there.
- **Bit 2, a step of Tails' trails** `0x8C0BFD40` (outer) and `0x8C0C017E` (inner): the corners moved, four colours from the
  piece's age, the blending set, the quad drawn through the function of bit 1. The first and the last step of a piece,
  and the steps in which an outer piece strikes, stay the game's; their quad still goes through bit 1. A step may also end
  at one of the four calls it makes (the blending, the quad, the blending again, whether the piece stays) when that call is
  left to the game, which then goes on from there. In play that is rare: 4,506 steps in one recording as Tails, none in the
  shorter ones; so the test declines each of the four itself.
- **Bit 4, a simple model** `0x8C6214B4` (`njSimpleDrawModel`) without textures and light, see-through, made of strips and
  wholly in the picture: the sphere test, the points onto the screen, each set's colours and header, the triangles that
  face the camera, and at the end once each the words that some thirty calls leave in the library and on the stack,
  among them the light's direction, which such a model does not use. Any other model is left to the game's code.

All three leave registers, memory, instruction count and store count as the game's code does, so a recording made with the
switch in either state replays in the other. A call is left to the game when it asks for an outline, has more than 16
corners or 1,024 triangles, or when a pointer, the library's state or watched code is not as it always is (the head of
each routine in `trails.h` and `plainmodel.h` lists it). Nothing is written then, but for one case: a model given up late,
at a point beyond the picture's edge, has put points and list words in place that the game's code writes again at once (the
test runs such a call on to its end and compares all of RAM).

Proofs: `tests/run.sh trails` (forged calls against models; 33 planted faults) and its form with `-DTRAILS_REAL` against
the interpreter on the game's own code; on a run `SA_TRAILS_CHECK=1`, the interpreter beside every answer.

### The sphere query's far triangles

Config `trifar` (default 1), host `SA_TRIFAR` (default 0). The query at `0x8C029B00` tests a moving sphere against a list
of candidate triangles. For each it builds the triangle's own frame (a unit normal, two arc cosines, two arc tangents,
two rotations, four transforms) and only then looks at distances; about nineteen of twenty candidates are out of reach.
`trifar.h` tells most of those apart in the world's coordinates: every point of the motion is farther from the triangle's
plane than the radius, or outside one same edge. Its margins are derived there from the errors of the game's frame, for
any triangle, and are more than twice what they have to cover; the worst case is a needle whose cross product is nothing
but rounding. It never says that something is hit, and leaves odd input (a NaN, no area, no motion) to the game's code.

The loop calls the matrix push once per candidate, after its head. In the fast engine that push first steps over the
candidates out of reach (`matrix_native.c` `mx_push_far`, `trifar.c`): it moves the loop's two variables on, as the
loop's end does, and returns to the head for the candidate it stopped at, which the game's own code runs. So nothing is
generated anew, and the exact engine and the interpreter run every candidate. It is used only while the routine, all
the functions it calls and the constants these read match their hashes. What it found out about the rest of a list it
keeps for the loop's next push, so no list is looked through more than twice; a candidate is stepped over only when the
same call has found it out of reach.

The game's memory stays the same to the byte, also the words nobody reads again. The last candidate of a list always
runs, since it writes the loop's frame last. Three kinds of words are not written by every candidate, so these rules
look ahead: the last candidate whose arc cosine or arc tangent goes into the C library's deeper functions runs, so does
one that would set the library's error word, and one from which the 16th hit, where the loop stops, can still be
reached. The register that the next candidate saves on the stack gets the value the last one stepped over would leave.

The instructions stepped over are not counted, so the state lines' CPU column, which hashes the count, moves; no other
column does. In the fast engine time passes only where the game waits, so nothing in the game sees the count. One place
of the runtime does: a yield ([fast-runtime.md](fast-runtime.md)), which lets a field pass after two fields' instructions
without a wait, as in a change of level or of section. With fewer instructions a yield can fall on another step of that
load, or be saved: the load is then one field, 1/60 s, shorter. Other than at such a change every picture waits.

So a replay runs in its recording's state (`fast: trifar on` or `off`; none is off), on the PC and in the hardware test:
one field less, and every recorded input after it would come a field off. A key that names the other state holds, to
compare the two; the checkpoints then compare main and sound RAM and the log says so (`replog.h`
`replog_trifar_state`).

Proofs: `tests/run.sh trifar` against a model of the game's test, without game data. The gate `trifar`: forged cases
through the game's own code (`SA_TRIFAR_FUZZ=n`, `SA_TRIFAR_SEED`), nine planted faults (`SA_TRIFAR_PLANT=k`), and warp
bot sessions with the rule off and on. `SA_TRIFAR_SHADOW=1` on the interpreter runs every candidate in full and reports
each one the rule would have stepped over that was hit or left a word nobody wrote again. After any change run all three.

### A very long line

Config `routines`, bit 2048; `longline.c`, the fast engine only. The game does not only test where a player is: from his
place one step ago to the present one it looks along the line, a point every 2.5 units, for the first that lies in the
object's box (`0x8C032D98`, about 200 instructions a point). Mostly that is one point or none. But "Tails follows Sonic"
keeps Tails 1,000,000 units up until he is wanted, and he can come down in one step as an act begins. Seen in Red Mountain
act 1, in one of three runs up to it: three boxes looked at 400,014 points each, 241 million instructions in one step of
the game. The rule asks only how long a line is, not where or whose.

The search calls the matrix push once for each point. For a line of 4,096 points or more (the longest in 45 recordings
without Tails following has 1,283) that push first goes on along it, over the points out of the box's reach. A point
is a hit when, in the box's own directions, |y| < H + h, |x| < W + r and -50 < z < 50 + r (half the box's height and
width, half the player's height, his radius). Turned back, neither x nor z of the difference can be longer than |x| +
|z| there, so these bounds, taken a quarter and one unit larger, tell a miss from the difference alone. The place is
added up point by point as the search does it, because each sum's rounding is part of the place. The search's own code
runs the first point that could be a hit, everything after it, and in any case the last two points; those write what
the ones passed over wrote.

As for the far triangles the instructions passed over are not counted: with them the game's clock ran on for the fields
that they took, and the game made one step more in that picture to catch up. A replay of an older version's recording in
which such a line occurs needs `routines=1279`.

Proofs: `tests/run.sh longline`, forged lines against a model of the search's test, planted faults; the same test built with
`-DLONGLINE_REAL` runs the game's own search to its end with and without the rule and compares every register and all of main
RAM (its header has the command); `SA_LONGLINE_SHADOW=1` on a run lets the interpreter run the points passed over in the
game's memory, uncounted, and reports whether it ends in the same place.

### The placed objects that are far away

Config `objfar` (default 1), host `SA_OBJFAR` (default 0); `objfar.c`, the fast engine only. A stage has a list of up to
1,023 places where objects stand, at `0x8C79A320`, 565 to 976 in the stages looked at. In every step the game measures how
far each one is from the player and brings in what is near: at `0x8C09133E` with one player, at `0x8C091120` with two
(Sonic against Tails, and the stages in which Tails is the player), where every place that is far from the first is
measured from the second too. Nearly all are far away, as they were a step before.

A place 300 units outside its range cannot come in before the player has gone 300 units. So the room that is left is kept
for every place, and what the players have gone since is added up; only a place whose room is used up is looked at again.
Sixteen places share the least room among them, so a step in which nothing is due looks at some sixty numbers.

- The kept numbers are whole, in 1/64 of a unit: the way rounded up, the room down, with a millionth of the distance for
  the rounding of the game's own sums and of these. An error can only make a place be looked at too early. From one step to
  the next the way is the straight line between the two positions, so it does not matter how a player came there.
- The first position is taken from the search's own registers, since it can be the camera's instead of the player's.
- Looked at in every step: a place whose object lives, for its flags alone, since it may go at any time; and one
  that was to come in, since the game may have had no room for the object. A dead place (its object is not to come back)
  sleeps until one of the routines below runs.
- All is thrown away at the head of each of the five routines that write the list (`0x8C0915EE` clear, `0x8C09162E` add,
  `0x8C09168E` release, `0x8C091720` compact, `0x8C0917D0` reset, as after a death); when the search changes its form or the
  other player comes or goes; when the list has another length or the stage another table; in a stage's first step; when
  somebody has moved a million units or is nowhere (not a number); and after every search that the game ran itself.
- The whole list is decided before the first object comes in. Then the walk goes from one such place to the next, in the
  list's order, and leaves each time the registers and the stack word that the game's test leaves (only `fr0` can be the
  one from a place further on: nothing reads it). The game's own code brings the object in (`0x8C0911BA`, `0x8C091416`).
  It comes back to the loop's end when there was no room (`0x8C09125E`, `0x8C0914BA`); the block that has made an object
  runs over that address and comes out at the loop's branch back (`0x8C091266`, `0x8C0914C2`), so a native stands at both.
- Left to the game: Casinopolis; a place that keeps a position of its own (bit 1 of its flags; none was ever seen); a pointer
  outside main RAM; a watched stack word; another mode of the FPU.

The game's memory stays the same to the byte. The count of instructions does not: 70 for each place, whether it was looked
at or not, about what a test costs. So the state is a recording's, as for the far triangles (`fast: objfar on` or `off`).

Proofs: `tests/run.sh objfar`, forged stages, players and list routines against a test of the whole list in every step,
thirteen planted faults. The gate `objfar`: sessions with the rule off, on and mixed, the game's memory equal after every
step; then `SA_OBJFAR_CHECK=1`, with which the interpreter runs the game's own search beside every answer and every
register is compared (a search that the game's own loop takes over halfway counts as a mistake too), while the player is
carried through the stage, thrown about, objects are killed and the stage starts again (`SA_OBJFAR_TOUR`, `_JUMP`,
`_JUMP2`, `_HIDE`, `_KILL`, `_RESTART`: `platform/host/objfarcheck.h`); then planted faults.

### The work of the step that is not drawn

Config `hidden_draw` (default 1), host `SA_HIDDEN` (default 0). When a picture takes two fields, the game runs its
objects twice and draws one of the two steps: `0x8C754E08` is 0 in that one. In the other the model draws return at
once, but the objects still prepare them: matrix push, turns, moves, the walk of an object tree, pop. Such a piece
changes a matrix that its pop throws away. What stays of it is a few registers and the words it left on the stack.

In the fast engine the matrix push looks at the step first (`matrix_native.c` `mx_push_hid`). In one that is not drawn it
looks up its return address in a table (`hidden_table.h`), writes what the piece would leave, and goes on after the pop
(`hidden.c`). A row of the table holds:

- every stack word the piece writes, below the stack pointer or in the routine's own frame, with the value it would
  have. The game works with stack words that it never set, so none may be missing or different;
- r6-r14, fr12-fr15, MACH and MACL where the piece changes them; r0-r5 and T are as the pop leaves them;
- the words that a tree walk leaves, one frame for each child it goes down to, and the nine words of the saved drawing
  context;
- the conditions under which all that holds. Everything that can refuse comes before the first write, except the walk of
  a tree that is not one: what it has written by then the piece writes again.

fr0-fr11 and FPUL are not set. `tools/recomp/sh4live.py` works out from the code of every program on the disc, the
cutscenes and menus with them, that they are not read after a piece before they are set again; the checks below follow
them at run time. Nine calls it takes from a judgement by hand (`JUDGED`, each with its reason), mostly calls through a
pointer that no object's drawing lies behind. One is a slip of the game: in scene EV0047 a thread waits a few fields and
then calls a routine without its two numbers, which so get whatever is in fr4 and fr5. fr4 is never from a piece: where
the main loop reads the controllers, right before it goes back to the thread, every path sets it. For fr5 that is not
proven from the code, only seen, at all 32,020 returns from such a wait in the shadowed sessions; were it ever wrong, one
number of one object in that scene would differ.

`tools/recomp/hiddentab.py` makes the table from the disc: `source/recomp/hidden_table.inc`, a generated file like the
translated code, never committed. A build without it leaves nothing out, and says so. The table carries the number of its
form, and a build refuses one whose number is not that of `hidden_table.h`: whoever changes what a table means raises
`HID_TABLE_ABI` there and `TABLE_ABI` in the tool. The tool follows the code from
each call of the push to its pop, on every way through, and keeps for every word where it comes from: a register at the
push, a constant, a word of memory that the piece does not write, or a sum or a flag made of these. If it cannot say so
for a single word, or the piece stores to an object or sends something to the graphics chip, the place gets no row and
the game's code runs, as it does when a condition fails. 1,237 of the 3,034 places have rows, 1,422 in all, as a place
may have several cases. A row counts only while the hashes of the code it was made from match; two stages that load
other code at one address have a row each. Recorded and scripted play has met 375 of the places so far. The others, all
of `B_ROBO`, `B_E101_R` and `SBOARD` and nearly all of `MINICART` and Hot Shelter among them, rest on the reader and on
the forged cases below, and that nothing reads the registers left out there on `sh4live.py` alone.

Main RAM stays the same but for words that nothing reads: the matrices above the top of the matrix stack, which only a
push writes there and only its pop reads, and the registers that a row does not set in the three places where the game
saves every register (a stopped thread's block, a `setjmp`, a frame around a callback). The instructions left out are
not counted, with the same effect as for the far triangles above: a load may end a field sooner, and a replay runs in
its recording's state (`fast: hidden on` or `off`; none is off). A key that names the other state holds; the checkpoints
then compare sound RAM alone.

The same key leaves out an inverse that nobody reads, in either step. The loop that joins a character's body parts
(`0x8C07A49C`) copies the matrices of two bones for each joint and inverts both copies; a joint of kind 2, as nearly all
are, reads the second inverse alone. The inverse calls the determinant first: there the first inverse of such a joint
goes straight back to the loop (`mx_det_hid`, `hidden_inverse`). Its stack words are the ones that the second inverse
writes again. Two cases need them: when the second bone is not known yet there is no second inverse, and the first one
runs; when the second matrix has no inverse it leaves no words either, and the loop then does both again, the first one
in full (`mx_inv_hid`, `hidden_again`). The first copy stays as it is: 64 bytes at `0x8C798658` that differ, and that the
next joint copies over before anything reads them.

Proofs: `tests/run.sh hidden_table` checks the table's form, and with your disc makes it again and compares. The gate
`hidden` runs every row on forged registers, stacks and object trees against the game's own code, and forged joints of
every kind, some of them followed by another place's inverse of a matrix that has none (`SA_HIDDEN_FORGE=<folder>`,
`SA_HIDDEN_SEED`), eleven planted faults (`SA_HIDDEN_PLANT=k`), and warp bot sessions with the rule off and on
(`SA_HIDDEN_MASK=1` leaves the words named above out of the state lines). One forged pointer in six leads into the words
that a piece itself writes, and some stack lines hold watched code: there a row must refuse. `SA_HIDDEN_SHADOW=1` on the
interpreter lets every piece run and compares it with its row: every stack word, every register, every store, that
nothing reads a register the row leaves out, and that the judged calls are as judged; and at every joint it compares the
whole state behind the second inverse and watches that nothing loads the first one. After any change run all three. Two
sessions, off and on, that are equal in every field do not show that the stack words are right: a single wrong one often
changes nothing for thousands of fields. The forged cases and the shadow do.

### Tails drawn once

Config `tails_once` (default 1), host `SA_TAILS_ONCE=1`, `tailsonce.h`. While Tails is the player his routine
(`0x8C0BA760`) draws him three times in every picture: once as he is, then two more times, see-through, with his two tails
turned a little further each time. That is the blur of the turning tails. But both times it draws the rest of him again
too, 26 of 28 models, exactly on the first ones: the same corners, picture and light, on what cannot be seen through.
Nobody can see those.

- The models of the first drawing are remembered with their matrices, when their draw was finished and what it drew
  hides what lies behind it. Solid strips do. Nine of his 28 models go into the see-through list also when nothing of
  him can be seen through: their strips are read in the list, and hide when every point has a full alpha (254 or 255),
  the blending is the ordinary one and the picture has no alpha of its own. In the two drawings after it a model that is
  remembered with the same matrix, bit for bit, is left at the door of the model draw (`0x8C037098`), by the exit that
  the game takes there in a step that is not drawn. The walk over his parts, the matrices and everything else goes on as
  before.
- A tail that has moved has another matrix and is drawn, so the blur stays. Curled up, the first drawing is the ball and
  the two others are his body: nothing matches, all is drawn. When he follows and spins his tails the same routine draws
  him so, and the same rule holds.
- Which drawing it is says the routine that draws an animated object (`0x8C040942`): the native of its context load and
  store (`g2_kctx`) reads there where the drawing goes back to. The two must come right after the first, from the same
  call of his routine; any other drawing between them, but for the ball's, forgets what was remembered. So nothing is
  looked up for another object.
- The rule needs his routine, that routine and the walk as they are in the European release (their hashes, asked again
  when the code changes), and is off in Casinopolis.

The walk must stay, also over the parts that are left out. Between `0x8C00F134` and `0x8C00F1CC` the stack keeps other words
than the two later drawings would leave there, and the game does read stack words that it has not set: a dropped ring takes
some from `0x8C00F1EC` on. Those are right only because the walk writes them again after his last part. A form that goes to
his two tails alone needs a proof of its own. (One word further down is read, `0x8C00F1A4`, by the 3D library's cutter at the
near plane, as the place in the picture of triangles that have none: nothing of it is drawn.)

Off and on, the game's memory is the same after every step but for what only drawing writes: the picture's list, its
pointers, scratch. The instructions left out are not counted, as above, and a replay runs in its recording's state (`fast:
tails once on` or `off`; none is off); a key that names the other state holds, and the checkpoints then compare sound RAM
alone.

Proofs: `tests/run.sh tailsonce` runs 200,000 forged pictures against a plain model of the rule, with nine planted faults
(`SA_TAILS_PLANT=k`). The gate `tails-once` plays acts and places as Tails with the rule off, on and mixed: the memory
after every step, and every picture's triangles (`SA_TAILS_LISTS=<file>`, `tools/research/tailsonce.py`): the same in the
same order, but for see-through ones that lie corner for corner on one that hides them, with the same texture and colour. In the
same runs `SA_TAILS_CHECK=1` asks at every model left out whether its data are still those of the first drawing.

A single dot can change. Where two of his parts pass through each other at exactly the same depth, the game's way mixes the
copies of both into that dot; without them it has the colour of the part drawn last. Drawn on the PC with the
Dreamcast's sorting for each dot, in five places, 557 of 558 pictures with copies left out were the same dot for dot, and
one had one such dot. How often the 3DS chip, whose depths are coarser, has two parts at the same depth is not counted.

On the 3DS more than that changes, and not only on him. The chip draws whole triangles, in an order that `ta.c` sorts and
repairs as far as its tables reach ("the grid refinement"). Two thousand triangles fewer leave it more room, so other
see-through things in the picture can come out in another order: the lily pads and leaves in Chaos 4, the snow in Ice Cap.
Counted on the PC with that order, against the Dreamcast's sorting, in 550 pictures of four places: 172 changed, 148 of
them nearer to the Dreamcast's by more dots than they lost and 8 further away. The worst of the 8, a patch of sea at the
lower edge in Emerald Coast, stays for one picture; the game's own way has such patches too, in other pictures.

### Card waits and matrices

`gn_vmuwait`: a save spins in a card-status loop whose passes store the same word, so the idle detector never ends it;
the block runs one pass and counts the rest that fit, ending the slice on the same instruction.

`matrix_native.c`: each matrix call is one segment that runs only if it fits and every access is in plain RAM.

### The matrix library's leaves

Config `leaves` (default 511, a bit per routine or small group), host `SA_MX_LEAF`. Most of what a call of
`matrix_native.c` costs on the 3DS lies around the arithmetic: one test after another, addresses made into pointers
word by word, saved registers, the return. `matrix_leaf.c` has a lean form for fifteen of the twenty routines, written
for the call as the game makes it. The lookup takes it when the routine's bit is set.

- One gate: the slice holds the call, the FPU works in single precision without pair moves, every pointer is
  `0x8Cxxxxxx`, aligned and not in the last 64 KB, the lines it writes hold no watched code, and the current matrix is
  meant, not one in memory.
- The work: the same float operations in the same order and the same words written, with the matrices moved in blocks.
- One of four ends that all forms share: T, the counts, and the jump by the return link.

A call that the gate refuses has written nothing. It goes to the block of `matrix_native.c`, which answers it or hands
it to the game's code. So no form stops half way, and a gate may refuse more than it must. The fast engine's push
(`ml_push_far`) hands the calls of the sphere query's loop to `mx_push_loop`, where the far triangles' step comes first
as before.

The main program names its data `0x8C......`; a program loaded from the disc, a boss's or a stage's, mostly names its own
`0x0C......`, the same bytes. Point, vector, translate by a vector, store and load have a second form for that
(`ml_calc_point_low` and so on, bit 256): the first form hands it the calls whose pointers it refuses. So the usual calls run the same
instructions as without it.

On the 3DS the file is compiled with the generated code's register flags ([register-saves.md](register-saves.md)): it
holds only blocks, so no form saves a register. The tests with one branch, the block moves and the ends are a few lines
of assembly each, with the same word in C for the PC. `textorder.ld` keeps the forms in one piece, each on a cache line
of its own. The cosine, the sine with the cosine and the signed root stay as they are, since a lean form would save
less than a third; so do the determinant and the inverse, whose cost is arithmetic.

Proofs: `tests/run.sh matrix_leaf` runs forged calls through both forms, with nineteen planted faults, and every gate
runs the lean forms (`SA_MX_LEAF=0` the others). The PC runs the words in C; the check of the assembly is a
hardware-test replay with its checkpoints. A form and its block do not always choose the same between `vmla` and `vmul`
with `vadd`, which are equal on the VFP11 by its manual; the hardware test tries 1,152 cases at its start and logs
`mx vmla: N of N`.

## The second game set

`game_native2.c`, behind an entry filter (`g_g2_bits`): the mesh-set loop, the model draw entries, Kamui context save
and restore, the proximity walk, `atanf`, `asinf`, `atan2`. The ADX decoder is middleware and stays generated code. Calls
out of a block leave with pc = callee; once-per-call code calls `sh4_ops.h` handlers with constant opcodes. The self-test
(`-DGAME2_SELFTEST`) re-runs sampled calls in the interpreter (`SA_G2_FIRST`, `SA_G2_EVERY`; `SA_G2_ONLY=g2_normals`
checks that family alone); `SA_GAME_NATIVE2_MASK` keeps only some families.

### One pass

Config `onepass` (a bit a routine, default 63; host `SA_ONEPASS`), `onepass.h`, `onepass_draw.h`, `smallmodel.h`,
`onepass_arc.h`: a whole
routine answered without walking it instruction by instruction. Memory, stack leftovers, registers, instruction and store
counts end up the same.

`g2_normals`, bit 1: the vertex normals of a morphing model (`0x8C0563AC`). The game looks through every face for every
vertex; `vn_call` goes over the faces once and adds each normal to its three vertices' sums. A vertex still gets its
additions in the order of the faces, so every float is the same, and every strip still starts at its set's first face
normal, as in the game's code. Anything unusual runs the game's code: other set types, short strips, blocks that share
bytes, watched lines, a call that does not fit the slice (nearly every call in the exact engine, whose slices are one
line: the gain is the fast engine's).

`g2_kctx`, bit 2: Kamui's context, nine words loaded into a working copy (`0x8C605CEC`) before every model draw and stored
back (`0x8C605D4A`) after it. `kx_copy` copies them at once and writes the registers the routine leaves. A context whose
words overlap, lie outside main RAM or on a watched line goes the old way (`g2_kctx_ops`).

`g2_mesh`, bit 4: the loop over a model's mesh sets (`0x8C0376D0`). `ms_run` does a set as one piece: the material's flags
with the global masks, the texture's record and, when it is another texture than the last, its two words, a translucent
set's alpha into its vertices (`ms_fade`), the blend bits, the polygon header through the store queue, the call of the strip
routine as a stage of the fused draw, the list's pointer back. The game keeps the words in between in memory and calls four
subroutines; here they stay in registers and each word is stored once, with its last value. That is safe because what is
read lies apart from what is written: the draw's own words are at fixed addresses, and the sets, materials and texture list
must lie in the two stretches of RAM the game keeps such data in (`DW_DATA`). A set that does not fit, a watched code line
under the words, another place: `g2_mesh_steps` goes on from the loop's head. The header can go to main RAM (the
translucent list lies there), so the set and the material are read again after it, as the game does.

`g2_model`, bit 8: a model's three entries (`0x8C03700C`, `0x8C037098`, `0x8C037108`). A model hidden by the game's flag is
answered at once. `md_run` puts the centre through `XMTRX` and makes the cull's six comparisons in the game's order, with the
registers each of its ends leaves; `md_draw` saves the registers, calls the stages (transform, lights, Kamui's context, sets)
and restores. When a stage leaves elsewhere, so does the model, and `g2_model_steps` goes on from its next entry.

Small models, bit 32 (`smallmodel.h`, asked by `md_run`, so only with bit 8 and the draw glue): a model of 3 to 8 points and
one see-through mesh set, such as a shard of glass. Its draw through the stages costs about the same for 4 points as for 20:
five stages are entered and left, each with its own checks and its own words in memory. `sm_run` first looks at everything
that could make a stage leave (addresses, watched lines, the slice, pending interrupts, the set's kind, every index of its
strips), then goes over the points once and over the corners once, and writes the list in main RAM, where the game keeps
see-through sets until they are sent. It leaves what the stages leave: the vertices, colours and context in memory, the stack
words, the store queues, registers, counts. A model with a point at the near plane, a light that is no number, a set bound
for the graphics chip or any other shape goes the way through the stages.

`g2_asin`, `g2_atan2`, `g2_atan2w`, bit 16: the maths library's `asinf` (`0x8C10E4EC`) and `atan2` without and with its errno
wrapper (`0x8C10E5E0`, `0x8C10D038`). The float operations are the game's, in its order; what the library does to exponents
(a division by 1/8, `scalbn`) is an addition here, and its splitting of a number into whole part and rest a conversion. The
frame's leftovers are written at the end. The stack must lie in the first megabyte of the `0x8C` mirror, where the game has
it, on no watched line. Numbers at the end of the range, a constant that is not the library's or an odd state of the idle
detector go to the form before it (`g2_asin_out` and so on), which works in copies.

To measure on one build what a bit gains: with an `onepass` bit off its routine runs in the form it had before; so do bits
8, 16 and 32 of `walkcf`. Bits 1, 2 and 4 of `walkcf` replaced earlier closed forms that are no longer there: off, those three
searches go pass by pass, slower than in any release. So a run with `walkcf=0` shows too large a gain.

Proofs: `tests/run.sh onepass onepass_draw smallmodel onepass_arc` (forged calls: against models of the game's code, and the
draw's, the small models' and the arcs' forms against the ones before them; planted faults); the PC runner with
`SA_SMALL_CHECK=N`, which draws every small model of a recording both ways and compares (`platform/host/smallcheck.h`); `onepass_check.c` built with `-DONEPASS_REAL` and
`tools/research/libm_check.c` against the interpreter on the game's own code (their headers have the commands; they need
your RAM image); on a recording the self-test, with `SA_G2_ONLY=g2_normals SA_G2_EVERY=1` for every normals call and
`SA_G2_LIGHT=1` for every run of `g2_kctx`, `g2_mesh`, `g2_model` and the arcs (its builds have no draw glue: each stage call
leaves and comes back, so every piece between two stages is a run).

## The SHC division helpers

`shcdiv_native.c`: `__divls`, `__divlu`, `__modls`, `__modlu` as closed forms for the registers, stack words and cost; a
zero divisor goes to the interpreter. `-DNATIVE_SELFTEST` samples them (`SA_DV_EVERY`, `SA_DV_FIRST`).

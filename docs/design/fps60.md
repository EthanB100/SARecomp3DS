# The 60 fps option

**The 3DS apps do not offer this mode.** Both run the fast engine, which refuses `fps60` (`hwsys.c`, logged on
the `sys: fast config` line): it changes the field cadence the fast runtime is built around. The mode stays
in the exact engine and in the PC checks (host `SA_FPS60`; the gates `g5600-fps60` and `fps60-replay`). The 3DS parts
below describe a 3DS build of the exact engine, which is no longer made.

Config `fps60=0|1|2` (host `SA_FPS60`), off by default; only with `video=60` (the 50 Hz mode's make-up step every 5th
frame is tied to N = 2: refused and logged). Mode 1 draws every logic step in gameplay; mode 2 (adaptive) does so only
while the 3DS keeps up.

**The cadence.** `SetFrameRate` (`0x8C051760`, r4 = vsyncs per game frame P, r5 = logic steps per
frame N; state P `0x8C754DFC`, countdown C `0x8C754E00`, N `0x8C754E04`, step index i
`0x8C754E08`) gives (2,2) in all gameplay (the five call sites `0x8C04956C`, `0x8C04E666`,
`0x8C054734`, `0x8C0829EC`, `0x8C09A11E`), (2,1) in cutscenes, (1,1) in title and menus. GameFrame
(`0x8C04E95A`) runs N steps; the draw entries return unless i is 0, so (2,2) is 60 steps and 30
pictures a second. (2,2) and (1,1) are both one step per vsync on average: turning the game's (2,2)
into (1,1) draws every step at the same game speed. Cutscenes and menus are never touched.

**Where it switches.** Patching the five `mov #2,r5` would only act at the game's own calls (no
mid-level switch for mode 2) and make their blocks hash-fail; instead P and N are written in guest
RAM at line starts (exact sync points in every engine, so interpreter == recompiled), at a
game-frame boundary: every step of the frame that ended has run, none of the next.
- To 60, and to 30 when the game idles there: in the main loop's frame wait (PC in the spin
  `0x8C051794-0x8C051799`, PR `0x8C05399E`, C > 0): P and N change; the wait passes at the vsync
  that makes C 0 and sets C = P; the next GameFrame reads N.
- To 30 at 60 pictures the spin is usually passed at once (the vsync came during the step), and the
  SH-4 idles instead in the render wait the frame wait calls after setting C = P (`0x8C641E40`,
  loop `0x8C641F98-0x8C641FBF`, saved PR `0x8C0517E2` at `@(8,r15)`). There, at the vsync line
  with C = P = N = i = 1, P = N = 2 and C = 3: the (2,2) frame's step 0 runs after this vsync,
  step 1 after the next, the frame ends after the one after.
- No step is added or lost: checked line by line on the game's step total `0x8C752B28` around both
  kinds of switch (a switch only moves a step by one vsync), and over 600-field windows in 15
  scenes (steps = fields in both cadences; the only scene where the emulated SH-4 runs out of time
  at 60 pictures is the Emerald Coast results screen during its save: 438 steps instead of 484).
- A switch asked for at a field boundary waits for such a point (usually the same field). The code
  around all of it is hash-checked at boot (`k_code`); another version or a mod: refused, logged.
- Only in gameplay's game modes (`SA_V_GAMEMODE` 4 stage or boss, 5 field, 9 trial): the game sets
  (2,2) only there (the play3b, attract1 and g5600 runs: (2,2) in modes 4 and 5 only) and its own
  (1,1) only outside them (title and menus). `SetFrameRate(1,1)` writes the same P and N as the
  converted cadence, so a converted (1,1) found at a field start outside gameplay is handed to the
  game (`set by the game (was ours: 1,1; game mode M)`, the effect fixes restored, counted as lost),
  `fps60_cadence()` reports 0 there, and no switch either way is made outside gameplay (both
  back-to-30 points check the mode too). Without this, quitting a level from the pause menu left
  the title counted as converted fields (frames.csv bit 26: all 891 title fields of the test
  below, now none), taught mode 2's policy from menu fields, and let a wish for 30 turn a menu's
  own (1,1) into (2,2) wherever a menu waits in the main loop's frame wait (the title does not:
  not seen in the test). Test: a mode-2 session (the g5600 boot, the Chaos 0 fight, pause, Quit,
  the title; wishes for 30 at fields 9600 and 10000 in the title) recorded and replayed on both
  engines: `set by the game (was ours: 1,1; game mode A)` at field 9506, replay OK, every switch
  where it was, state lines equal.
- Mode 2 can go back to 30 only where the emulated SH-4 waits: the frame wait's spin or the render
  wait. When the game's step itself overruns a vsync at (1,1) (the SH-4 never idles: only the
  Emerald Coast results screen during its save in the 15 scenes checked) the switch waits until it
  idles again. The 3DS's own slowness (wall time) never delays it: the emulated SH-4 still idles
  there. A third point in the step wait (`0x8C0517F6`) would not help: GameFrame calls it only
  between steps, and (1,1) has one step per frame.
- Nothing runs in mode 0 (`g_fps60_on` is 0): every earlier result is unchanged.

**Logs and replays.** `fps60: mode M video V from F effective E` at boot (replays take the mode
from it; a log without it runs with 0), `fps60: field F line L cadence 1,1 from 2,2 ...` and
`... cadence 2,2 from 1,1 ... [(render wait)]` for every switch (F = the field it happened in,
0-based), `... set by the game (was ours)` when the game replaced a converted cadence, `fps60:
field F patch|unpatch N sites` for the effect fixes. Mode 2's wishes come from wall time, so each
change is logged as `fps60: frame F want 60|30` (the field it applies from; the 3DS adds a `sys:
fps60 policy` line with the lag and costs behind it); a replay (host `SA_REPLAY`, 3DS `replay.txt`)
feeds them back at their frames (`replog_fps60_wants`) and checks every switch line in order
(`replay fps60 MISMATCH`, counted in the verdict: `, S fps60 switches (B bad)`; the 3DS replay's
`end:` line has `fps60bad N`, the switches made elsewhere or not made, and the DONE screen shows
them). The `fps60 M` field of a session line records the mode; frames.csv flag bit 26 marks fields of
the converted cadence (`tools/reports/benchreport.py` counts those as one-field game frames; its game-frame
lows rank game frames by their work). Host experiments: `SA_FPS60_FROM=F`,
`SA_FPS60_WANT="F:30;F:60;..."` (mode 2's wishes in scripted runs), `SA_FPS60_NOFIX=1`,
`SA_FPS60_TRACE=1|2`, `SA_FPS60_SITES=F` (after field F, a line per effect-fix site: its code hash
as RAM holds it, patched, original or other code). Gates: `g5600-fps60` and `fps60-replay` in
`tools/gates.sh` (both in its default list).

**Game logic differs between the modes.** Some of the game's logic depends on the draw gate
(`IsVisible` `0x8C038D00` is i-gated, and draw code consumes state), so the same inputs play out
differently at 30 and 60 pictures (Chaos 0 and Emerald Coast runs diverge within seconds). Each
session replays in its own mode, and the code patches below are part of RAM: a session recorded with
one site table replays only with the same table.

**The adaptive policy** (`fps60_policy_field`, platform side: it predicts
instead of trying blind). Its inputs per field: the work time, the cadence, whether a picture was
drawn, the field's length and the scene (`fps60_scene`: level and act).
- *Prediction.* At 30 it measures the drawn and the undrawn field of each game frame separately
  (an undrawn field counts only right after a drawn one, so a load without pictures teaches
  nothing); their mean times the scene's 60/30 cost ratio is the predicted work of a field at 60.
  It goes up when that fits in 93% of a field (`FPS60_UP_MARGIN`), the lag is gone and the scene's
  hold has passed. Measured ratios at the switch: 1.33 (Chaos 0), 1.44-1.52 (Windy Valley), 1.56
  (Emerald Coast, whole run); the default is 1.45 (`FPS60_RATIO0`).
- *Learning per scene.* Each try's first 30 steady fields at 60 over the 30 work just before it
  give a ratio sample (at least 1.2: lower ones come from a level start, where the game still
  idles; without the field that made it fall back). A higher sample becomes the scene's ratio at
  once (up to +0.2 a try), a lower one moves it halfway (a scene's first one halfway from the default): a wrong
  prediction is not repeated (24 scenes remembered). A scene without a
  ratio is tried once the default prediction fits a whole field (a probe: it learns the ratio).
  The 60 work before a fall-back over the 30 work after it is no sample: a fall-back comes when
  the scene gets heavier, so that ratio comes out too low.
- *Early, soft fall-back.* A virtual frame limiter (as the 3DS loop's) gives the lag behind real
  time. At 60 it goes down when the lag passes one field while the work at 60 is near the budget
  (95%), when it passes 1.5 fields (a spike), or when the work at 60 stays over the budget
  (102%, before and with the field, after 6 fields) and the lag passes 0.3 field. A failed try so
  ends with about a field of lag, made up at 30 at once (the real limiter forgets lag only past 4
  fields).
- *Hold per scene.* 1 s after a try that held 60 for 2 s (it ended because the scene got
  heavier), 2 s doubling to 30 s after one that failed (within 0.5 s, or over the budget from its
  first fields: the prediction was wrong), unchanged (at least 2 s) in between; at least 30
  fields.
- *Outside gameplay.* 30 fields in a row outside gameplay (cutscene, menu, load) set the wish to
  30, so each scene starts at 30 and goes up when its prediction says so.
- *Steady fields only.* The 10 fields (`FPS60_SETTLE`) after a cadence change the game made, a
  scene change or a limiter resync (a load stall), and converted fields without a picture
  (loading), feed neither cost nor trigger, and their lag is forgotten. The policy's own switches
  keep the lag (it is real); their first 2 fields teach nothing (the switch field and the effect
  fixes' patch).
- *Logged.* The 3DS changes the wish only on a field whose lines the log can take
  (`hwlog_room`); each change has a `sys: fps60 policy frame F <why> lag .. pred .. base30 ..
  (drawn .. undrawn ..) ratio .. c60 .. scene L.A hold .. tries .. fails ..` line before the
  core's want line, which is all a replay needs (the format of the want and switch lines is
  unchanged).

**Effects at 60 pictures.** Found by RAM census (host replays of az-0001 and attract1, with and
without the option from the same field: values that advance exactly twice as fast over 600
fields), their writers (`SA_WATCH`, a store profile per PC) and picture series. Fixed by code
patches in guest RAM while the converted cadence runs (`k_sites`, same-size patches, code-hash
checked, so an overlay that is not loaded or a mod is left alone; the patched blocks run in the
interpreter):
- *Gated updates* (logic in the once-per-frame draw gate, which would run twice as fast): the
  gate's `mov.l @rX,rY` (rX = &i) becomes `mov.l @(4,rX),rY`, a load of the parity word
  `0x8C754E0C` (the unused word after i: no guest access in 155,000 interpreted fields), which flips
  before every vsync, so the update runs every other step; where the gated block also draws, its
  branch moves so the drawing still runs every step. Fixed: the turning object of Station Square
  and the Chao Gardens (`0x8C061300`, +728 BAMS a frame); the timer/spawner object of Emerald Coast,
  Speed Highway, Lost World and Casinopolis (`STG01 0x0C90BF80`, `STG04 0x0C90F7F4`, `STG07
  0x0C9009A0`, `STG09 0x0C91A440`); an object attached to the player, met in every session, whose
  gated block steps a chain of points (position += velocity, damped; `0x8C0B3A5A`, gate
  `0x8C0B3BBA`; drawn by `0x8C0B3E6C` before the gate); a fade (countdown and grey level written
  into a material colour, `0x8C061560`; Tails' and Knuckles' sessions); three effect objects of
  Amy's story that update their look and then draw in the gated block (a sprite's 3-frame
  animation, `0x8C10691E` and `0x8C106A46`; a model's turn of 0x1000 a frame and its blink,
  `0x8C106B0A`): their branch now goes to the draw call.
- *Per-picture steps*: the pulse of an object that follows every character (`0x8C014B94`, +0x400 a
  frame) and the HUD's 0-ring pulse (`0x8C08A356`): `mov #4,rN; shll8` becomes `mov #2,rN`.
- *A turn that shares its test with the drawing*: Windy Valley's turning pieces (`STG02
  0x0C90A230`, only animated and drawn when `IsVisible` says so): the turn's store becomes a nop and
  the stub call after it goes to a few instructions in the unused RAM after the parity word
  (`0x8C754E10-0x8C754E2F`) that redo the turn on even parity (that code stays once written).
- *Drawn only on step 1*: Tails' race bar and racers' heads (`0x8C081720`, `0x8C081912`, drawn
  only when i is not 0, so never at (1,1)): the gate's `tst` becomes `clrt`.
- *1ST_READ's 159 gate sites* (the loads of i through its 133 literal-pool words; listed and
  classified by a static pass over the RAM snapshot: the block that runs only at i == 0, the
  stores in it that read and write the same place, the same in the functions it calls, and
  whether the recorded sessions' block traces `build/trace/warp_*.satb`, `attract`, `play1/3`,
  `boot_ss`, `ic_b`, `rm_k`, `start40_*` ran it; the sites with such stores, and the ones the
  pass could not follow, read by hand):
  - 9 fixed (above): `0x8C014B94`, `0x8C061350`, `0x8C061560`, `0x8C08173A`, `0x8C081918`,
    `0x8C0B3BBA`, `0x8C106956`, `0x8C106A5C`, `0x8C106B70`.
  - 10 are the cadence itself (`SetFrameRate` `0x8C051760`, GameFrame's step loops `0x8C04D702`,
    `0x8C04E258`, `0x8C04E982`, `0x8C04E9A8`, `0x8C04EA72`, `0x8C04EA9C`, `0x8C04EBA0`,
    `0x8C04ECDC`, and `0x8C010B9E`, which sets i to 0).
  - 127 only draw: the Ninja draw entries ("load i, return unless 0"), the task lists' display
    passes (`0x8C05F480-0x8C05F990`, seven sites) and gated blocks whose stores are draw state
    (the draw queue at `0x8C749060`, render flags `0x8C88F5A0/A4/6C`, matrices, sprite and material
    parameters set from game state, digit and gauge positions of the HUD: `0x8C08EDF2`,
    `0x8C0F1FEE`; a per-frame list built again each frame: `0x8C01BDBC`).
  - *Not fixed* (13; game state updated at i == 0, so twice as fast at 60): an object's behaviour
    (`0x8C015EC4` calls `0x8C016076`: heading smoothed at +24, counters at +6; not met in the
    recorded sessions); an object's movement, position += velocity (`0x8C058A34`; not met); an
    object's turn (+0x100 a frame) and movement in a block that also draws (`0x8C05B316`; Knuckles'
    sessions); spawns from an entry pool (`0x8C064786` calls `0x8C09DD3C`; Sonic's sessions); a
    list of short-lived entries, lifetime countdown at +20 and removal (`0x8C068BB4`; Big's
    sessions, attract); frame counters at +3 that pick a blink phase (`0x8C0A1E8C`, `0x8C0A200C`,
    `0x8C0A260A`, `0x8C0A26A6`; not met); an accumulator `0x8C422F64` (`0x8C0D4C4C`, `0x8C0D4FF0`;
    Gamma's sessions, attract); accumulators at `0x8C565EB8` (`0x8C0E876E`; attract); and
    `0x8C05BA6E` (a draw that also subtracts from a field of `0x8C1B9954`; Gamma, attract), not
    known to be visible. They need one patch each, designed and checked in a scene where they
    run (the gated blocks that also draw need the branch moved, as the Amy effects).
- *Not fixed*, found by the census: the adventure fields' frame counter `0x8C79A23C`
  (`0x8C090114`, per frame, no visible effect found); in the Chao Garden an object's countdown
  `0x8C829828` (written at `0x8C05FF1E`) and a motion counter `0x8C1C82F0` (`0x8C638EC4` from
  `0x8C07AB3A`), a similar float in Windy Valley (`0x8C866880`, `0x8C638E02` from `0x8C05FEE8`)
  and a byte in Mystic Ruins (`0x8C8D5D1D`) still advance twice as fast (not classified). The
  other ~600 gate sites in the overlays (630 references to i in stage, boss, field, sub-game and
  Chao code) are not reviewed: only what the census and the pictures found in Station Square,
  Emerald Coast, Chaos 0, Egg Hornet, Mystic Ruins, the Chao Garden and Race, Windy Valley and the
  six attract stages. Draws gated on i != 0 in the overlays (like the race bar) would be missing
  at 60.

# The 60 fps option

The apps do not offer it: the fast engine refuses `fps60` (logged on `sys: fast config`) because it changes the field
cadence the runtime is built around. It lives on in the exact engine and the PC checks: host `SA_FPS60=0|1|2`, gates
`g5600-fps60` and `fps60-replay`, code `source/core/game/fps60.c`. Mode 1 draws every logic step in gameplay; mode 2 only
while the machine keeps up. It needs `video=60`.

The game's `SetFrameRate` (`0x8C051760`) sets P vsyncs per frame and N steps per frame: (2,2) in gameplay, (1,1) in
menus. Both are one step per vsync, so turning (2,2) into (1,1) draws every step at the same game speed. P and N are
written at line starts at a game-frame boundary, in the frame wait or the render wait, so no step is added or lost, and
only in gameplay. The code involved is hash-checked (`k_code`).

Some logic sits in the once-per-frame draw gate and would run twice as fast. Known cases are fixed by same-size,
hash-checked patches in guest RAM while the converted cadence runs (`k_sites`); most make the update read a word that
flips every vsync. The overlays' gate sites are not all reviewed, and game logic that depends on the gate makes the same
inputs play out differently at 30 and 60 fps, so a recording replays only in its own mode ([ROADMAP.md](../ROADMAP.md)).

Mode 2's policy (`fps60_policy_field`) decides from wall time, so each wish is logged (`fps60: frame F want 60|30`) and
fed back in a replay. `SA_FPS60_WANT` scripts wishes; `SA_FPS60_NOFIX=1` turns the patches off.

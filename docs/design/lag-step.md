# The lag step ("Keep game speed")

Settings, Game, "Keep game speed" (`keep_speed`, Off by default). When the console cannot keep up, the game runs a third
logic step in a late frame, as a lagging Dreamcast does: fewer fps, but closer to the real pace. Fast mode only, never in
50 Hz. Code: `source/core/fast/lagstep.c` (hook in `fast_sync_hit`), `source/platform/3ds/main.c`, `replog.c`.

## The game

GameFrame (`0x8C04E95A`, twin `0x8C04EA4A`) runs two steps per gameplay frame and a third when TMU1 says it is late,
which in the fast runtime never happens by itself. The vsync callback runs the sound server only when its countdown C
reaches exactly 0, so every frame must take C through 0.

## What the step does

One register write at the step wait's E point `0x8C0517F6`, which every engine runs in the interpreter: before the second
step the wait's threshold r4 becomes -1. C is 1 there, so the wait takes two vsyncs, crossing 0 (sound server, per-level
function) and reaching -1; the TMU1 check then sees enough time and the game runs the third step. A lag frame spans 3
fields with 3 steps and one zero crossing. A static walk of the game's code shows r4 is dead after the spin and nothing
but the waits reads C. Writing C instead would skip the crossing and silence sound effects.

Off, nothing is written. The two E points are heads only when something asks for them (`fast_epoints_on`): this mode, the
stamps, the step hash, and in the 3DS apps `present_early` 2 and 3, which draw at the first of them and write nothing
either. In the PC checks they are not even heads, so every gate line is unchanged.

## Modes and policy

| Mode | Fires | Where |
|---|---|---|
| 0 | never | default |
| 1 | every gameplay frame | `keep_speed_rule=always`, host `SA_LAGSTEP=1` |
| 2 | where two steps run under 24 fps and three reach 90% | `keep_speed_rule=selective`, `SA_LAGSTEP=2` |
| 3 | where two steps run under about 28 fps | the app's setting, `SA_LAGSTEP=3` |

The app arms mode 3 at start or when the row is turned on, and keeps it armed; the row then enables the policy
(`lagstep_policy_enable`). `lagstep_policy_field` decides from wall time with slow means and a fixed three-to-two cost
ratio, needs its condition 30 frames in a row, and holds a state at least 5 s so it does not flap. A scene change clears
the wish.

## Log and replay

`lag: mode M effective E code ok|other step S`, `lag: frame F want 1|0`, `lag: field F line L on|off total N`,
`lag: end ...`. A replay feeds the wishes back and checks every decision (`replay lag MISMATCH`), and refuses a recording
made with another form of the step. Gate: `lag-replay`.

Effects match a lagging Dreamcast: once-per-frame work runs once per three steps. Not yet confirmed on a console.

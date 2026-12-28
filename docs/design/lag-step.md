# The lag step ("Keep game speed")

Settings, Game, "Keep game speed" (`keep_speed`, On by default since 0.5.2; Off in the hardware test and the benchmark build). When the console cannot keep up, the game runs a third
logic step in some pictures, as a lagging Dreamcast does in a late one: a few pictures a second fewer, and the game keeps
its pace. Fast mode only, never in 50 Hz. Code: `source/core/fast/lagstep.c` (hook in `fast_sync_hit`),
`source/platform/3ds/main.c`, `replog.c`.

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

Frames with two and three steps may follow each other in any order. Both kinds begin just after a vsync with C written to
2, and until C is 0 they do the same; only then does the frame wait pass, or the step wait go on to -1. So neither leaves
the next one anything different, and each has exactly one vsync at which C becomes 0. `tests/lagclock_check.c` walks all
orders of 14 frames; the gate `lag-clock` counts the sound server's runs frame by frame in the game itself.

Off, nothing is written. The two E points are heads only when something asks for them (`fast_epoints_on`): this mode, the
stamps, the step hash, and in the 3DS apps `present_early` 2 and 3, which draw at the first of them and write nothing
either. In the PC checks they are not even heads, so every gate line is unchanged.

## Modes

| Mode | Fires | Where |
|---|---|---|
| 0 | never | the setting Off; the hardware test, the benchmark build and the PC runner |
| 1 | every gameplay frame | `keep_speed_rule=always`, host `SA_LAGSTEP=1` |
| 2 | where two steps run under 24 fps and three reach 90%: every frame, for at least 5 s | `keep_speed_rule=selective`, `SA_LAGSTEP=2` |
| 3 | where two steps run under about 28 fps: every frame, for at least 5 s | the app's setting until 0.5.1; `keep_speed_rule=behind`, `SA_LAGSTEP=3` |
| 4 | in as many frames as the wall clock asks for | the app's setting, `SA_LAGSTEP=4` |

The app arms its mode at start or when the row is turned on, and keeps it armed; the row then turns the rule on and off
(`lagstep_clock_enable`, for modes 2 and 3 `lagstep_policy_enable`).

Modes 2 and 3 (`lagstep_policy_field`) decide from wall time with slow means and a fixed three-to-two cost ratio. The
condition must hold 30 frames in a row, and a state is held at least 5 s so that it does not flap. A scene change clears
the wish. So a place that misses its time by a little drops from 27 pictures a second to 20 at once.

## Mode 4: the account

`lagstep_clock_field` keeps an account of how far the game is behind the wall clock. When a whole step is owed (one field,
16.7 ms), the next frame gets the third step, and the account goes down by what that frame won back: its three fields less
the time it took. With a third step of 5 ms, at 36 ms a frame about every fifth has it, at 42 ms three of four, from 45 ms
on every one, where it does what mode 3 does.

- The frame limiter sleeps whenever the game is ahead of the clock. So on a console that keeps up the account stays below a
  step and nothing happens; the game can never run ahead of the clock because of a debt, only lose less time.
- A frame counts for at most 0.9 of a field, however long it took. One hitch with nothing owed before it brings no third
  step.
- The account lies between 0 and 2 fields: after a heavy place at most two more frames have the step, and a quick stretch
  saves nothing up that would put off the steps of the next heavy place.
- It is cleared, and stays at 0 for 10 frames, wherever the game is not in play: loads, cutscenes, films, the pause, death
  and results, the game's menus, the title's demonstrations, any cadence but two steps in two fields (Twinkle Circuit),
  50 Hz, and by their level numbers in Sky Chase, the Chao gardens and the Chao races (`lagstep_play`); at a new level or
  act; when no frame began for 8 fields; at the Menu, HOME and the closed lid; and when the row is switched.

A demonstration is a recording of the pad, one reading a step, and nobody is there to correct it. A third step moves what
the game does once a frame (the camera, the dice) against it: with one in every fifth frame Sonic dies twice in the
demonstration of Speed Highway, which he ends without one. So they run as with the row Off (counted on the PC: the same,
field by field).

Why the wall clock and not the screen: pictures stay on the screen for whole refreshes, and a frame's time varies by 3 to
5 ms from one to the next, so a frame is shown for two or three refreshes near the edge with any rule. How long a picture
stays is how long the frame two after it took, which no rule knows when it decides. A rule tied to the screen's refreshes
made the motion about a tenth more even in a model and nothing else; the plain account was chosen.

The cost where nothing is late: a few reads of the game's memory at the two E points, once a frame, and a few additions a
field. The E points are heads in the apps anyway (`present_early`). With the row Off nothing is armed.

## What it should bring: a calculation

A model (`tools/research/lagclock_model.c`: this code, a simulated limiter and screen) fed with 1,086 seconds of play of
0.5.1 on a console (each second's mean time, the spread of a frame-by-frame recording).

What a third step costs is not known: no recording of a console has one. The second step, with the rest of its frame,
takes 4.6 ms on average in frames under 33.4 ms, 5.5 up to 37 ms, 6.8 up to 42, 7.4 up to 50 and 8.0 above (11,282 frames
of the two recordings below). The third one should cost no more than that. So there are two sets of figures: with 5 ms
throughout / with these times.

| | slow seconds (under 95% speed) | game speed | pictures a second | frames with a third step |
|---|---|---|---|---|
| no third step | 251 | 96.5% | 28.9 | none |
| mode 3 | 103 / 113 | 98.8 / 98.7% | 27.2 / 27.2 | 16.3 / 16.3% |
| mode 4 | 18 / 33 | 99.7 / 99.6% | 28.5 / 28.3 | 8.5 / 9.3% |

The same with the pictures of two recordings of heavy places one by one (491 stretches of 30 pictures, mostly from the
same places twice): 199 slow ones without the step, 87 / 98 with mode 3, 51 / 63 with mode 4, at 27.5, 25.7 / 25.6 and
26.8 / 26.4 pictures a second.

**How even the motion is.** A picture stays on the screen for two or three refreshes. How often a second that changes, and
how many pictures a second stay another time than the game went on in them (third step of 5 ms):

| | no third step | mode 3 | mode 4 |
|---|---|---|---|
| all play | 3.3, 3.0 | 1.5, 1.5 | 2.9, 2.8 |
| the two recordings of heavy places | 5.8, 6.3 | 2.2, 2.5 | 4.1, 4.2 |
| a steady place of 34 ms a frame, spread 3 ms | 7.3, 4.3 | the same: it does nothing yet | 7.6, 5.7 |
| 36 ms | 10.0, 5.4 | 0.2, 0.1 | 12.7, 10.1 |
| 38 ms | 14.5, 7.4 | 0.2, 0.1 | 17.2, 11.9 |
| 40 ms | 18.4, 9.9 | 0.3, 0.2 | 16.7, 11.3 |
| 42 ms | 19.0, 12.2 | 0.7, 0.6 | 11.5, 8.9 |
| 45 ms | 13.5, 15.3 | 2.7, 2.7 | 3.3, 3.4 |

So mode 4 is everywhere less even than the steady 20 pictures a second of mode 3, where that acts; that is the price of the
pictures it keeps. Against no third step it is about as even or a little more so over a whole session, clearly more so in
very heavy places, and less so where a frame is only a little late, 34 to about 40 ms. The kind of unevenness differs too: without the
step a picture as a rule only stays too long, with it one that stays too long can stand next to one that moves too far. At 38 ms
a row looks like this, steps of the game / refreshes: 2/2 3/2 2/3 2/2 3/3 2/2 3/2 2/3.

All of that is a calculation. On a New 3DS XL (28 December 2026, a play log of a test version of 0.5.2, each place played
once with the row Off and once On, seconds of play only; full speed: at least 59 fields a second):

| | row | seconds | fields a second | seconds at full speed | pictures a second |
|---|---|---|---|---|---|
| Chaos 4 as Tails, slider down | Off | 107 | 58.8 | 76% | 29.4 |
| | On | 68 | 59.4 | 93% | 29.5 |
| the same fight, slider up | On | 41 | 59.5 | 85% | 27.0 |
| Sky Deck 3 as Sonic, slider down | Off | 90 | 58.2 | 82% | 29.2 |
| | On | 86 | 59.1 | 87% | 28.6 |

The fight with the row On had the slider up for 41 of its 109 seconds, so the whole of it (89% at full speed, 28.6
pictures a second) may not be laid beside the one with the row Off. The player found it better On, and thought it might
cost a little speed; what it costs is pictures. To compare more there: the same place with the row Off, On, and On with
`keep_speed_rule=behind` (mode 3).

## Log and replay

`lag: mode M effective E code ok|other step S`, `lag: end ...`; modes 2 and 3: `lag: frame F want 1|0`, `lag: field F line
L on|off total N`; mode 4: one line for each frame with the step, `lag: third F line L total N`, about 30 bytes, at most 20
a second. A replay takes its mode from the recording, feeds the wishes back and checks every decision (`replay lag
MISMATCH`), and refuses a recording made with another form of the step. Recordings of the older modes replay with theirs.
The app's line `lagps:` counts the steps of a second; its `want` says in mode 4 whether the account asks for the step in
the next frame. In mode 4 a frame gets the step only when the log can take its line. Gates: `lag-replay` (mode 2),
`lag-clock` (mode 4).

Effects match a lagging Dreamcast: once-per-frame work runs once per three steps.

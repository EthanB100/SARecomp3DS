# The lag step ("Keep game speed")

The play app's Settings row **Game > Keep game speed** (settings key `keep_speed`, Off by default). When the console
cannot keep up, the game runs a third logic step in a late picture, which is what a lagging Dreamcast does: fewer
pictures a second, but the game keeps closer to its real pace (the music always runs in real time). Code:
`source/core/fast/lagstep.c` / `lagstep.h` (the hook is in `fast.c` `fast_sync_hit`), the 3DS feed in
`source/platform/3ds/main.c`, the host switches in `source/platform/host/main.c`, the replay lines in
`source/core/game/replog.c`. Fast mode only.

It is a player option (Keep game speed, Off by default). The step in use is step 2, with the calmer policy and the
load-stall rule below; step 1, its first form, is described where it explains a rule.

## The game

GameFrame (`0x8C04E95A`; its twin `0x8C04EA4A`, which Station Square uses) runs N = 2 logic bodies per gameplay picture.
After body 1 it reads TMU1 (`0x8C06C0F2`: the time since TMU1's restart at the top of the main loop, `0x8C06C000`) and
at 1900 or more (31.7 ms; the twin 1850, 30.8 ms) runs a third body in the same picture. On a lagging Dreamcast that
body catches up a field already lost: the picture rate and the game's speed come apart.

**Why it never fires by itself in the fast runtime.** A gameplay picture goes: the frame wait's spin passes at a vsync
(C = P = 2), Kamui's render wait waits for the next vsync (C = 1), TMU1 restarts, body 0, the step wait before body 1
returns at once (it waits while C > 1), body 1, the check reads about 0 (the CPU runs in no emulated time), the frame
wait waits one vsync. Two fields, two bodies.

**The vsync countdown.** The vsync callback `0x8C051810` does `C = C - 1` and only when C reaches exactly 0 runs the
per-level vsync function (game modes 4, 5 and 9, table `0x8C19E324`: Windy Valley 1, Sky Deck 1-3, Lost World 2, level
33 act 3) and the sound library's server `0x8C643ED8` (the driver's status, then the queued sound commands by AICA DMA
into its window). Every picture must take C through 0 by a vsync, or the game sends no sound commands in it.

## What the step does

One write at the step wait's E point `0x8C0517F6`, which every engine runs in the interpreter (`fast_sync.def`: no
compiled code in a sync range), so interpreter == recompiled; nothing intercepts the TMU1 read. Before body 1 (i == 1, N
== P == 2, game mode 4, 5 or 9, GameFrame's or the twin's call, r4 == 1) the runtime sets the wait's threshold **r4 =
-1** (the wait spins while C > r4, `cmp/gt`). C is 1 there, so the wait takes two vsyncs: 1 -> 0, the callback's zero
branch runs (the sound server, the per-level function), then 0 -> -1 and the spin passes. The check after body 1 reads
about 2028 of emulated time (1900 needed) and the game runs body 2; body 2's step wait and the frame wait (`cmp/pl`)
pass at once on C = -1, and the frame wait sets C = P. A lag picture spans 3 fields with 3 bodies and one zero crossing,
as a lagging Dreamcast's: emulated time stays one field per body, and the frame limiter paces 3 bodies per 3 fields. If
the game skipped body 2 after the step (never seen), the frame wait would pass at once: 3 fields with 2 bodies, counted
as `missed`.

r4 after the spin is dead: a static walk over the RAM snapshot (every path from the spin's exit `0x8C051800` through
`0x8C601D6A`, which returns with r4 = -1 when `*8C66C570 == 0` and otherwise sets r4 = 0, the tail call `0x8C0947E0`
with all its branches, GameFrame's and the twin's rest and the return points of their 10 callers, function pointers held
in r8-r10 resolved) finds r4 written before any read on every path. Nothing but the waits and the callback reads C (the
literal `0x8C754E00` sits in one pool, `0x8C051884`), so ending a lag picture at C = -1 is safe.

**Off is today.** The two E points become heads of the fast runtime only while a mode is in effect (`fast_epoints_on`,
called by `lagstep_init`): with the step off, the sync table, its filter and every engine path are those of a build
without the step, and nothing is written. Every gate line is unchanged. The step can be armed between two fields of a
running session (the play app does so when the player turns it on): `fast_epoints_on` re-sorts the heads and keeps the
runtime's last stop on its head. Armed without a wish, the step writes nothing and its counts start at 0, so the game
runs as unarmed (the gate `g5600-fast` with `SA_LAGSTEP=3` and no wish gives `si_fast.txt` line for line); a replay
therefore arms from its start wherever its recording's mode line is.

**Step 1** wrote C instead (C += 2 before body 1, C -= 1 before body 2):
the same fields, but C reached 0 by a store, so in a run of lag pictures the zero branch never ran: no sound commands
(sound effects silent; the music's stream, fed by another path, went on; a burst of commands after the run) and no
per-level vsync function. The mode line names the step (`step 2`), and a replay refuses a recording made with another
step.

## Modes

- mode 0: off, the default everywhere;
- mode 1: every gameplay picture (20 pictures a second at most): `keep_speed_rule=always` in the hardware test (A/B),
  host `SA_LAGSTEP=1`;
- mode 2, selective: only where 2 bodies run under 24 pictures a second and 3 bodies reach 90% of full speed:
  `keep_speed_rule=selective`, host `SA_LAGSTEP=2`;
- mode 3, behind: wherever 2 bodies run under about 28 pictures a second: the play app's "Keep game speed" (the default
  rule), host `SA_LAGSTEP=3`.

**The play app** arms mode 3 only while the setting is on: at the start with `keep_speed=1`, or at the first field
after the player turns the row On (`lag: mode 3 effective 3 code ok step 2` and `sys: lag step mode 3 armed frame F by
the setting` in the log when it has one). A session that never turns it on runs today's engine path and logs no `lag:`
line. Once armed, the step stays armed for the session and the row goes to the policy every field
(`lagstep_policy_enable`): Off, the policy wishes nothing and the step never fires; On, the policy starts afresh (a
change applies when the Menu closes). The hardware test and the benchmark builds arm the step only with
`keep_speed=1`. A replay runs in its recording's mode and repeats its logged wishes.

## The policy (modes 2 and 3)

`lagstep_policy_field`, platform side, wall time, pure. The work between two renders is one picture's: 2 bodies (W2) or,
when the core's step count rose, 3 (W3). It keeps a slow mean of the current kind (of the first 30 pictures, then an EMA
of 1/30) and predicts the other with a fixed ratio W3 / W2 = 1.12 (the console's samples 1.09-1.11, Azahar's Sky Deck 3
A/B 1.11; all taken with step 1, whose lag pictures had no sound-server work, so the true ratio with step 2 may be a few
per cent higher: mode 2 tolerates up to about 1.26 before it switches off, mode 3 has no upper condition). B2 = 2
fields, B3 = 3 fields:
- mode 2 goes to the step when W2 > 1.25 x B2 and W3 <= B3 / 0.90, back when W2 < 1.11 x B2 or W3 > B3 / 0.80;
- mode 3 goes to the step when W2 > 1.08 x B2 (under 27.8 pictures a second), back when W2 < 0.97 x B2;
- a change needs its condition in 30 pictures in a row (after the state's first 15), and a state that a change began
  lasts at least 300 fields of game time (5 s), doubled for a change that undoes the previous one within 900 fields (in
  practice up to 1,200 fields, 20 s: a state of 1,200 fields cannot end within 900); back to 300 after a state of 3,600;
- a scene change (level or act) or 30 fields outside gameplay clear the wish, the means and the minimum (the next scene
  starts with the game's 2 bodies); a load stall (a picture over 8 fields) forgets the means only, and the state keeps
  its minimum (if a stall also dropped the minimum, a stall in each cycle of a load that moves across the
  thresholds would let the state switch every 4.4-6.3 s); the next 10 pictures teach nothing;
- the player's switch: Off clears the wish at once ("the option is off"); On starts afresh, as at a scene start.

Each change of the wish is a `lag: frame F want 1|0` line and a `sys: lag policy frame F <reason> pred2 pred3 budgets
ratio min ups downs flips clears scene` line (host `SA_LAGSTEP_SIM`: `lagpol:`).

**Measured offline** (the real policy fed picture by picture with the console's work of four traces, open
loop, W3 modelled as 1.11 x the work of the 1.5 pictures of game time a lag picture covers): mode 3 changed the wish
3.45 times a minute (2.11 of them its own), states between two of its own changes lasted 28.9 s at the median and none
under 5 s, gameplay ran at 85.4% game speed and 18.4 pictures a second with 78% lag pictures; mode 2: 2.38 (1.87) a
minute, 23.3 s, 75.6% at 19.4 pictures a second, 33% lag pictures. The short states left in mode 3 are scene starts and
returns to gameplay (the wish cleared, then 2.5-3 s of 2 bodies until the means decide). What it cannot show: the closed
loop on the console.

## Log and replay

- `lag: mode M effective E code ok|other step S`: when the step is armed, at boot or later in the play app (a replay
  takes M from it, wherever it is; `code other`: GameFrame's bytes are not PAL v1.003's, no step; a line without `step`
  is step 1's);
- `lag: frame F want 1|0`: the wish from field F on (replays feed them back);
- `lag: field F line L on|off total N`: the decisions change (replays check every one in order: `replay lag MISMATCH`);
- `lag: field F line L missed ...`: the game did not run body 2 after the step (never seen);
- `lag: end ...`: pictures, steps, of them in the twin, fired, missed, natural, runs, wants; a replay's checked lines;
- on the 3DS `sys: lag step mode M keep_speed K rule R replay ... effective E` at boot (and `sys: lag step mode M armed
  frame F by the setting effective E` when the row arms it later), a `lagps:` line a second while the step fires or is
  wished (gameplay pictures, of them lag pictures), `sys: lag policy ...` at each change. The decision lines are never
  dropped: with the log buffer short of room the line flushes it first (a replay checks each one).

A replay refuses a recording made with another step: the 3DS (`fast_replay_refusal`, the screen's "made by another
version of the app") and the host (`replay: recorded with lag step 1 ... (refused)`). Both refuse on the mode line's
step whenever the recording's mode was in effect, even if the step never fired in it (a step-1 recording whose mode was
armed but never wished would replay; it is refused all the same). A build without the step replays a
recording made with it on without noticing and fails at its next checkpoint (the engine abi is unchanged: the step is
off in every recording that has no `lag:` lines).


## Effects on the game

Game state differs from a run without the step with the same inputs, as on a lagging Dreamcast: the game's
once-per-picture work (the draw, effect timers gated on the picture) runs once per 3 bodies. The HUD clock counts
bodies: it runs at the right rate in lag pictures (host, Emerald Coast, mode 1: +30 frames per 30 fields). The frame
total `0x8C752B28` adds N per picture, so 2 per 3 bodies (no visible effect found). Sound commands go out once per
picture: the server runs between body 0 and body 1 of a lag picture, so commands of bodies 1 and 2 go out with the next
picture, up to about 50 ms later (a lagging Dreamcast does the same).

## Checked

On the PC (step 2): mode 1 through the warp bot to its end in Emerald Coast
act 1 and Sky Deck act 3, interpreter == recompiled on all 7,208 state lines each (1,049 and 1,054 lag pictures, all
fired); the sound server entered once per lag picture (Emerald Coast: 1.000 a picture, 20 a game second at 3 fields a
picture; key-ons 5.3 a 60 fields against 4.0 without the step, step 1 had 0.2); the gate `lag-replay`, which also counts the server's entries in its lag runs (it would fail on step 1), records with the step
armed at field 500 (the play app's late arming; the replay arms at 0) and pins the recording's last state line and its
358 lag pictures. In Azahar (step 1, Sky Deck act 3 with the wish alternating every 300 fields): +35% game
speed for 10% fewer pictures. On the console (step 1): sound effects missing in lag runs (fixed by step 2), and a policy that flapped (replaced). Step
2 and the calmer policy are not yet measured on a console ([ROADMAP.md](../ROADMAP.md)).

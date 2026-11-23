# The warp machine

The warp machine moves a running game between levels and writes down everything a replay needs to repeat the move. It is
used by the host runner (scripted sessions and the warp bot, which the coverage work and the `warp-script` gate rely on)
and by the play app's Menu (its Warp page). The core part:

- `warp.c/.h`, the warp machine. Commands (`warp_set_story_char`,
  `warp_arm`, `warp_cancel`, `warp_set_lives`, `warp_set_extras`,
  `warp_set_upgrades`, `warp_set_follower`, `warp_end`) never write; `warp_boundary(N)` runs once
  per boundary N (after field N, after that boundary's hash and replay
  checks) and makes every write, each through one poke callback and
  `sa_write()` (sawarp.c: a direct main-RAM store without the store counter,
  the code-line watch, then `idle_skip_reset()`). Every write is a
  `poke: frame N wB ADDR VAL old OLD req K why` line and every decision a
  `warp:` line, handed to the platform's log callback complete; nothing else
  writes those prefixes. A command at frame N is acted on from boundary N+1.
  Rules: the session character is written at the first story start only
  (game mode 0x10; a later story start is a restarted story: no write,
  warps refused, end the session); an armed warp is requested at 30
  boundaries of free play, or redirects the game's own exit request, or is
  forced after 600 boundaries without free play while the level runs; no
  request during a VMS save or a movie; the level change has begun only at
  level state 9/0x11 or a level/act change; arrival needs the target level
  running (and the act for a same-level warp) with control on or 3,600
  boundaries there (then "no control yet", followed by a `gameplay` line or
  a `left ... without gameplay` line: reached means played); rejected
  (untouched for 600 boundaries) and failed
  (4,800) withdraw an untouched request; hung = a start or load for 4,800
  boundaries; neutral input from the request until the level state leaves
  0xF (at most 10 fields, the platform applies it and logs it as `input:`).
  A same-level warp is made directly (the game's act change, no level load)
  only between an adventure field's areas, and only where a probe ran that
  step (`direct_from`); every other one goes through Station Square area 1
  (Mystic Ruins from Station Square), then to the target with a level load:
  another section of a stage, a boss or a sub-game (`route via level 26 act 0
  (another section of a stage: a level load starts it)`) and an unprobed
  area (`... (same-level warp from act N not probed)`). A stage's act change
  starts none of the section's own tasks: on the console Twinkle Park 2 from
  Twinkle Park 1 had no ground (the task that writes the
  landtable's block mask 0x8C19E938 never ran, so the ground list was empty),
  and on the PC Ice Cap 2 from Ice Cap 3 dropped Sonic from the sky and the
  pinball table from Casinopolis 2 had no ball. The probes that had marked
  those steps checked the level, act, character and control, never the
  picture. Such a warp takes about 8.5 s instead of 3.3 s. A script's `warpd`
  (`WARP_VIA_DIRECT`) and the warp bot still make any same-level step
  directly.
  A warp as another character (`warp_arm_as`, the play app's Character row; the script's `warp L,A,C`, `menu L,A,C`;
  the armed line ends in ` as C`) does not write the character at the request: the game loads a character's motions
  and textures only in ChangeCharacter, at a story start (game mode 0x10). The machine takes the game there by itself
  ("the drive", `WarpStatus.drive`, warp.c): in a field at free play (30 boundaries in a row) it presses START until
  the level state reads 0x10, then Up (the pause menu's cursor, u16 0x8C74930C, wraps from Continue to Quit) and
  START: the game quits (level state 0x14), saves (NOW SAVING) and sets game mode 0xA. From an action stage, a boss
  or a sub-game (whose Quit leads back into the story) it first warps to a Chao garden (`route via level 39 act 0 (a
  Chao garden: the quit to the title starts there)`; 40 for Gamma, 41 for Big): a field without story events, where an
  adventure field of a story that has just begun plays its next event (Amy's in Station Square: 4,700 fields). At the
  first boundary in game mode 0xA, before the title's module is set up, it writes the character and game mode 0x10
  (`warp: frame N req K story start as C from the title (character X)`, `poke: ... w16 8C749308 ... char_as`, `poke:
  ... w32 8C7608B0 00000010 old 0000000A ... story_start`), what the title's Adventure writes at its end
  (SetCharacter, game mode 0x10): the title is skipped, the game's game-mode-0x10 handler calls ChangeCharacter and
  starts that character's story from the card in memory, and at its first level start (level state 4, no event) the
  warp is requested (`how start`), before the story's opening scenes. Each press is a line (`press START (pause)`,
  `press UP (pause menu: Quit)`, `press START (Quit)`); the drive's input replaces the player's from the pause to the
  request (`WarpStatus.drive_input`, `pad`; logged as `input:` in a recording). It can be cancelled until the game
  pauses (later: `cancel ignored (in flight)`). A player who quits by themselves gets the same; at a title already
  running (game mode 0xB) the machine waits for the player's Adventure and writes the character at game mode 0x10
  (`char C applied at story start (was X)`). The latch `WarpStatus.warped` is set from the boundary after the arming
  (the play app's save file closes there). Checked on the host: a Sonic session that warps as Amy,
  Tails, Knuckles, Big, Sonic, Gamma and Sonic again with no button pressed arrives with each character and its
  upgrades (510 fields from a field, about 1,200 from a stage; Knuckles' opening movie adds 915) and replays with the
  shadow check on both engines.
  Every phase in which the drive holds the player's input has a bound of its own, counted in boundaries spent in the
  phase at every boundary whatever the game does (a level mode or not, a title demo, a save): the pause 600
  boundaries (and at most 4 returns from the pause or its menu to the wait for free play), the pause menu 600, the
  quit to the title 1,200 (a Chao garden's save takes 383), the story start 600 (normally 1-2), the story's opening
  up to its first level start 2,400 outside its scenes (an event or a movie plays out uncounted: Knuckles' opening
  movie takes 973, a story resumed from a played card may begin with a long scene) and 18,000 in all (five minutes: a
  scene that never ends). Past it the warp fails (`failed (the game
  did not pause | the pause menu did not answer | the game left the level while pausing | the game did not stay
  paused | the quit did not reach the title | the story did not start | the story did not reach its first level)`),
  the input is the player's again from the next field (`WarpStatus.drive_failed` names the phase) and the play app's
  bottom screen says "Warp stopped: your buttons work again" for 10 seconds; the Menu's first page says that
  the other character's story did not start (in the opening: that it started, but the warp stopped before its first
  level). A drive that gives up in the pause menu leaves the Menu open, its cursor maybe on Quit, for the player to
  choose. The bounds count boundaries, never host time, so a recording replays and the shadow check
  makes the same lines; on the console a still screen stretches them in seconds (a Chao garden's save once ran at 4.3 fields a second,
  about 90 s for its 383 fields; with the overlay card waits it takes about 6.5 s, docs/design/fast-runtime.md
  "Overlay card waits").
  Lives refill and the upgrades assist are assists with request number 0. The upgrades assist
  (verified on host runs) writes the session
  character's upgrade flags (`warp_upgrades.c`: 13 bytes of the story's
  event-flag array at 0x8C799860, each exactly 1) once per session, at the
  first boundary after the first story start with game mode 4/5, level
  state 4 and no player object yet (u32 0x8C78C5A8 = 0): after the
  save-record unpacker rewrites the array, after the story-start location
  chooser (an earlier Jet Booster flag starts Gamma in the Egg Carrier), and
  two fields before the player-work init turns the flags into the player's
  upgrade bits. If a player exists first, at the first free play instead.
  Knuckles' flags land at field 2,262 of the scripted session below, Sonic's
  at 1,353. That is the mode `WARP_UPG_ONCE` (`upgrades on`, the host's
  scripted sessions). The play app's mode `WARP_UPG_WARPED` (`upgrades after
  the first warp`) writes nothing before the session's first request; from
  the boundary after it (the latch `WarpStatus.warped`, set at the very end of
  `warp_boundary`, after the assists) it writes, at every boundary with level
  state 4 and no player object, the flags of the character played that do not
  read 1 yet (`upgrades applied char C (level, W writes)`, no line when none
  is missing). Every level load, death restart and story start passes that
  moment; a probed same-level warp keeps the player object, so in this mode it
  goes through the field while a flag is missing (`route via ... (same-level
  warp: the upgrades need a level load)`). Big's lures (flags 0x1DE-0x1E1) are
  in neither mode: their effect is unverified. Checked on the host (November
  2026, interpreter, blank card, `SA_WARP_UPGRADES=2`): Knuckles with
  `1100:char 3;12000:menu 26,4;16000:warp 5,2;20000:warp 7,1` writes no flag
  before the first request (mode 1 writes them at 2,262), routes the first
  warp through Mystic Ruins and writes his two flags at its level start
  (12,176), then nothing more; Sonic with `3000:menu 1,0;7000:menu
  1,1;9000:menu 2,0` gets his three at the redirected warp's level start
  (4,230); the same-level warp to Emerald Coast 2 goes through Station
  Square. Both replayed with the shadow
  check (every checkpoint, poke and line).
  The follower setting (`warp_set_follower`, a test setting: host script and bot sessions only, never the play app,
  whose card would keep the flag) is an assist too. Tails follows Sonic by a table of levels and acts that the
  player loader consults at every level start; in Emerald Coast, Twinkle Park 1-2, Speed Highway 1 and 3, Red
  Mountain 1-2, Lost World 1-2 and Final Egg he needs a story condition that a blank card does not have (Windy Valley,
  Sky Deck, Ice Cap 1-2 and Casinopolis do not). One of its routes is event flag 0x48 (byte 0x8C7998A8, inferred:
  Sonic's story finished). With the setting on, the machine writes it 1 at the upgrades' moment (game mode 4/5, level
  state 4, no player object) whenever it does not read 1: after the save unpack, which would undo a write at the story
  start, and before the player loader asks for the follower, so the act that starts there already has him. Nothing in
  the six slow acts clears it, so a session has one such poke:
  `poke: frame N w8 8C7998A8 01 old 00 req 0 follower:story_flag_48`; the setting itself is the command line
  `warp: frame N follower on|off`.
  The tails setting (`warp_set_tails`) is the opposite, and a player's option: the play app's Settings
  row "Tails follows Sonic" (`tails_follows`, Off by default there), the hardware test's test
  key of the same name, the host's `SA_WARP_TAILS=0` and script command `tails 0|1`. `warp_init`'s default is the
  game's behaviour: nothing is read or written. Set to 0, at the same moment (game mode 4/5, level state 4, no player
  object, never in a title demo, never at the story start) while the game's character is Sonic, the machine writes 1
  to the game's "no follower now" word (u32 0x8C78C18C, `SA_V_NO_FOLLOWER`) whenever it reads 0:
  `poke: frame N w32 8C78C18C 00000001 old 00000000 req 0 option:tails_home`. The follower check reads that word
  first and gives no follower; the follower loader clears it whenever it makes Tails (in Casinopolis it makes him
  without the check, so he still comes there) and Twinkle Park's and Lost World's stage code set and clear it in the
  middle of their acts, so it is written at every level start, not once. The word is outside the event-flag arrays
  and everything the save packer writes: the card image after a save is the same with and without it (measured on
  the PC with play3b and with a bot session). Set back to 1, the machine writes 0 once at
  the next such moment if its own 1 is still there (`option:tails_follows`); a 1 the game wrote (Twinkle Park act 0's
  story condition) is never touched. The setting is the command line `warp: frame N tails follows on|off`; the play
  app logs it at the session start either way.
  **The door and the entrance** (`warp_doors.c/.h`; without them a Quit from Twinkle Park 2 after a warp loaded
  "Red Mountain act 5" for ever, Big's Quit after a warp dropped him in a pit, Gamma's field warp to Mystic Ruins 1
  put him in a cave). The game's pause-menu Quit in a stage (levels 0-14, Twinkle Circuit at
  act 0, Sand Hill) asks for the previous level and act (u16 0x8C7492F6 and 0x8C7492F8, `SA_V_PREV_LEVEL`,
  `SA_V_PREV_ACT`) and places the player at the character's door record of the stage (or, without one, at the
  field's start for the current entrance, u16 0x8C749306, `SA_V_ENTRANCE`); for Twinkle Park it forces act 5. Only
  the level load writes the previous level and act (current to previous, then next to current, in one handler);
  deaths, Restart, Game Over and a stage's act change keep them, and a stage clear goes by the game's exit table,
  not by them. After a warp they still named where the player came from: another stage, a wrong area of the door's
  field, or a level that does not exist (act 5 of a stage). So at the first boundary of a request in its target stage
  after `began` (not on a route leg), the machine writes them as the stage's door for the game's character, each
  only when it differs: `poke: frame N w16 8C7492F6 0021 old 001A req 2 prev_level`, `... 8C7492F8 0001 old 0003
  req 2 prev_act` (Knuckles to Red Mountain 3 from Station Square 4). The table (`warp_doors.c`): 14 stages, each
  with its field and area (Emerald Coast: Station Square 5; Windy Valley: Mystic Ruins 1; Twinkle Park, Twinkle
  Circuit and Hedgehog Hammer: Station Square 6; Speed Highway: Station Square 4; Red Mountain and Ice Cap: Mystic
  Ruins 2; Sky Deck: Egg Carrier outside 2; Lost World and Sand Hill: Mystic Ruins 3; Casinopolis: Station Square
  2; Final Egg: Mystic Ruins 4; Hot Shelter: Egg Carrier outside 5) and the characters with a door record there,
  plus Knuckles' own two doors (Speed Highway: Station Square 1; Sky Deck: Egg Carrier outside 6). A character
  without a record (Sonic in Hot Shelter, Amy in Hedgehog Hammer, any character the bot or a script takes elsewhere)
  also gets entrance 0 (`entrance`): the Quit then lands at the area's entrance-0 point. A request to a field
  (26, 29, 32, 33, 34; also a route leg and a redirect on the way) writes entrance 0 with its other writes, only
  when it differs, so the arrival uses the area's main way in (the station, the tunnel, the plaza) instead of what
  the last door, train or story code left; it is a request write, so a withdrawal puts it back. Neither write is
  made for the warp bot (it chains stages and never quits), so bot runs and their recordings (the yardstick) are
  unaffected. Checked on the PC: 84 Quits over the six characters, from
  another stage and from a wrong area of the door's field, land at the door with control, hold 4,500 fields and the
  field's own Quit reaches the title; entrance 0 is a good landing in all 25 areas for all six characters; the
  case above (Sonic, Red Mountain 1, Twinkle Park 1, Twinkle Park 2, Quit) lands in Station Square 6. A replay
  applies only the logged pokes, so every recording made before this replays unchanged; a shadow check of such a
  log reports the new lines as missing from the log.
- `warp_targets.c/.h`: the Menu's targets per character (story, extra,
  probe-first and known-bad masks; probed same-level steps, used for the fields' areas), from the start
  tables, the SET files and the warp bot's probes.
- `warp_doors.c/.h`: which area of which field each stage's door stands in, per character (the door write above).
- `replog.c/.h`: what a replay takes from a session log, in growable arrays
  (the old fixed 256-entry hash arrays dropped later lines): hash
  checkpoints, pokes (applied at their boundary with `warp_apply_logged`, the
  replaced value checked) and arrivals (level, act, character and mode
  checked at their boundary). Only complete lines count.
- `scene.c/.h`: the scene classifier (moved from the host's scenelog.c), also
  the source of the machine's results latch (the wait "results"; it also ends when control and player 1's
  controller are both on again in a running level, so a ride without the controller, as in Twinkle Park 1, does not
  hold a warp at "results").
- `iprof.c/.h` with `-DSA_INTERP_PROFILE`: the interpreted-PC profile (256-byte
  buckets and per-run entries keyed by PC and first code word, with the
  tracer's code hash), dumped per (game mode, level, act) window. The hook in
  `sh4_run` costs nothing on the block path: a block, an HLE call or a new
  slice in between shows as a `slice_left` that moved.

Host runner (`source/platform/host/warprun.c`): `SA_WARP_SCRIPT="F:cmd;..."`
runs menu commands at frames (`char C`, `warp L,A`, `warpd L,A`, `menu L,A`,
`cancel`, `lives 0|1`, `extras 0|1`, `upgrades 0|1|2`, `follower 0|1`, `tails 0|1`, `btn MASK,N`, `end`; the lives
refill and the upgrades assist are on, `SA_WARP_LIVES=0` and `SA_WARP_UPGRADES=0` turn them off and
`SA_WARP_UPGRADES=2` gives the play app's mode); `SA_WARP_FOLLOWER=1` turns the follower setting on at the start of a
script or bot session (`SA_WARP_FOLLOWER=1 tools/yardstick.sh --out DIR ...` records the yardstick with Tails in all
six acts; a replay needs no switch, the `poke:` line makes the write); `SA_WARP_TAILS=0` turns the tails setting
off at the start of a script or bot session (Tails sent home at every level start, as the play app's default);
with `SA_FRAMELOG=dir` the run's log replays itself. `SA_REPLAY` applies the
logged pokes and checks the arrivals; the verdict is `replay: OK, X of Y
checkpoints match, P pokes (0 bad), W arrivals (0 bad) [H hash lines]`.
`SA_WARP_SHADOW=1` also runs the machine dry, fed with the log's command
lines, and requires every `warp:`/`poke:` line it makes to equal the log's.
`SA_IPROF_DIR=dir` (profile build) writes the profile windows. The warp bot
(`SA_WARP`) is a client of the machine (`via bot`: any level, same-level
steps direct, forced requests also from a level start), so bot runs replay
too; its inputs are the same as before (the boot's START pattern until the
first request).

Checked on the host (October 2026): the 5,600-field gate is unchanged
(interpreter = recompiled, also in a `-DSA_INTERP_PROFILE` build with the
profile on); movie1 5/5, play3b 10/10 (card EFF7BCEE), attract1 26/26, the
movie1 scene map identical. A scripted Knuckles session with a blank card
(`SA_VMU=fresh SA_RTC_BASE=2400000000 SA_PRESS_START40=1
SA_WARP_SCRIPT="1100:char 3;12000:warp 5,2;16000:warp 7,1;20000:warp
16,0;24000:warp 26,1"`, 28,000 fields) is the same on both engines field by
field, and its log replays on both with the shadow check: every hash, poke
and arrival, every warp line, every state line. A Sonic session through the
failure paths (armed in the intro's event and redirected when the game
leaves for Chaos 0, refused busy and not offered, cancelled, waiting through
a pause, direct and routed same-level warps, Ice Cap 3 entered from Ice Cap 2
without control, a forced request out of it, Hedgehog Hammer hung) replays
the same way. With a blank card the story starts at field 1,295 (1,175
without one) after the card's file is created; no button is needed.
`tests/warp_check.c` checks the paths a session cannot easily reach
(rejected, failed with the withdrawal, a restarted story, the guards, the
upgrades assist's moment and fallback, the play app's upgrades after the
first warp (the latch, every level start, a second character, the route of a
same-level warp, its lines in dry mode), the follower setting (its one poke, none at the story start, none without
it, with a player or in a demo, written again when cleared, its lines), the tails setting (nothing at the game's
behaviour; the word at each level start with it off, none at the story start, with a player, for another character or
in a demo; the switch back clears only its own 1; no byte of the event-flag array; its lines in dry mode and as
commands), the title's demos, a menu warp from a
hung level, the door write (once, at the target's level start and not before, the Knuckles rows, the characters
without a record, none for a boss, Sky Chase, a field, a route's field leg or the bot, no line when equal, in dry
mode), the entrance write with a field request (and its withdrawal) and a door for every stage the Menu offers,
another section of a stage always routed (Twinkle Park 1 to 2, Ice Cap 3 to 2, Casinopolis 2 to the pinball table,
Emerald Coast 1 to 2; `warpd` still direct) and a field's probed area direct) on a fake RAM.

The title screen's attract demos run in game modes 4/5 with the demo flag
(u32 0x8C1BFD60) set, from the demo's start until the title loads again (so
it is clear at every story start, also one right after a demo). The machine
treats them as no story: no warp is armed (refused "not in a story"), an armed
or requested warp is cancelled, and the assists write nothing. Before this a
Knuckles session left at the title gave the Red Mountain demo (the known demo
desync that dies over and over) 13 lives refills, and it never ended; with
the fix the demo ends by GAME OVER at 32,348 as without the assists (host gate,
`SA_WARP_SCRIPT="1:char 3"`, 40,000 fields, no poke: line), and a story
started from the title right after the Sonic demo writes and warps exactly as
before.

The 3DS side is the play app's Menu ([fast-apps.md](fast-apps.md), "The play app's Menu"): `playwarp.c` gives
the machine its poke callback and its log callback, and `warpmenu.c` arms warps from a system-font menu. In the play app
the machine runs the light session: the warp commands without hashes, screenshots or a visited list; the lives refill is
the Menu's Lives row, and the upgrades assist runs in `WARP_UPG_WARPED`. Upgrades are story flags the game saves, so the
save file is closed for the session (`vmu_sd_freeze`) at the boundary where the latch first shows, one boundary before
the machine can write a flag: none can reach the player's card. The 3DS replay (`replay.txt`, in the hardware test and
the benchmark build; the play app ignores it) reads a log with `replog.c` and applies the logged pokes right after the
hash block, where the machine wrote them.

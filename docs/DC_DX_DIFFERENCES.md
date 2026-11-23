# Dreamcast vs DX: behaviour differences

The Dreamcast release against Sonic Adventure DX: a reference for behaviour a DX-style option could change
([ARCHITECTURE.md](ARCHITECTURE.md), "Behaviour choices"; such an option would be a logged config key, so replays stay
exact; [ROADMAP.md](ROADMAP.md) keeps the idea). It collects every gameplay difference between the two versions that
could be found.

> - **No DX option is built.** `hwsys.c` has no DX config key. The carried-over rings (G1) and the music restart at
>   area doors (G2) are Dreamcast behaviour and are kept. None of this list's patches has been built; the only related
>   feature is the 60 fps option (below).
> - **Facts about the app this page mentions.**
>   - The 60 fps option (G4, G5, rank 1 in section 13) exists: config `fps60` 0, 1 or 2 (2 is adaptive), off by default,
>     in the exact engine only: the 3DS apps (the fast engine) refuse it (the key is ignored and the log says so).
>   - The ring counter that G1 says the app's bottom screen always shows is the config `bottom_rings` (default 1).
>   - The circle pad is mapped linearly to the Dreamcast's -128 to 127 range (`source/platform/3ds/main.c`). There is no
>     dead zone or curve setting yet (G6, rank "-" in section 13).
>   - The apps (the fast engine) keep the game's maths exact and relax only timing, so every Dreamcast behaviour below
>     is the same in them ([design/fast-runtime.md](design/fast-runtime.md)).
> - **The sources** (web pages, wikis, mods) were read in October 2026.

The app's exact engine reproduces the Dreamcast **PAL v1.003 (International)** behaviour exactly; the apps' fast engine
does the same with exact game maths and relaxed timing. Every DX-style option is therefore a deliberate change to game
behaviour, off by default, and must pass the usual gates with the option off.

**DX releases:** GameCube 2003 (*Director's Cut*, "GC"), PC 2004 ("PC 2004"), and Xbox 360 / PS3 /
Steam from 2010 ("Steam/console"). Most sources compare the DC with the GC version. Where a source
does not say which DX it means, the item says "DX".

**How this was made:** four web research passes (wikis, mods, speedrun, audio/UI)
were merged here, with spot checks on the doubtful items. Two items were confirmed in the DC code
by this project. TCRF and the Sonic Retro wiki could not be opened directly (bot checks), so what
they say comes from search-engine excerpts, and items that rest only on them are at most medium.
Many items come from Dreamcastify and PkR's Dreamcast Conversion changelog, which share authors, so
"high" there means consistent with a third source, not independently measured.

**Legend**
- **Confidence:** *confirmed* (in the DC code by this project), *high* (several sources or primary
  evidence), *medium* (one good source), *low* (forum hearsay or a single search excerpt).
- **Toggle:**
  - *Patch*: feasible as a small game-code patch behind a logged config key.
  - *Patch (large)*: feasible, but new code or a lot of tracing.
  - *DX data*: needs DX's own files (level collision, object layouts (SET), camera layouts (CAM),
    soundbanks, models, art). This project never ships those; it could only work from the player's own DX files,
    or with hand-made equivalent edits.
  - *Project option*: already handled by a separate project setting.
  - *N/A*: a DX bug or downgrade, a port quirk, hardware, or nothing to toggle.
- Level numbers use SADX numbering, as in ARCHITECTURE.md (1 Emerald Coast, 15-25 bosses, 26 Station Square,
  35 Twinkle Circuit, 38 Sand Hill).
- Sources are short keys; the full URLs are in the [source list](#sources) at the end.

## Contents

1. [Gameplay](#1-gameplay): confirmed items, rules, physics and timing, characters, levels and
   objects, bosses, sub-games, Chao
2. [Audio](#2-audio)
3. [UI and HUD](#3-ui-and-hud)
4. [Camera](#4-camera)
5. [Cutscenes](#5-cutscenes)
6. [Saving, menus and loading](#6-saving-menus-and-loading)
7. [Visual (brief)](#7-visual-brief)
8. [DX-only and DC-only content (brief)](#8-dx-only-and-dc-only-content-brief)
9. [Bug fixes](#9-bug-fixes)
10. [Differences between Dreamcast releases](#10-differences-between-dreamcast-releases)
11. [Unverified leads](#11-unverified-leads)
12. [DX port quirks (PC and Steam only)](#12-dx-port-quirks-pc-and-steam-only)
13. [Top toggle candidates](#13-top-toggle-candidates)
14. [Sources](#sources)

---

## 1. Gameplay

### 1.1 Confirmed in the DC code by this project

#### G1. Rings carry over between stages, fields and bosses
**Confirmed in the DC code by this project. DX: checked by this project (release not noted).*
- **DC:** the ring count (s16 at `8C752B24`) is reset by ResetRings `8C089FB4` only from the
  level-start check at `8C04E3AA` (called from `8C04E550`), and only for levels <= 14 (the action
  stages), 35 (Twinkle Circuit) and 38 (Sand Hill). Fields, bosses and Chao Gardens keep the count,
  and nothing resets it when a stage ends. So rings collected in a stage come back into the field
  and then into the next boss (a replay showed 91 rings carried from the end of Emerald Coast into
  Egg Hornet). The only other writers are AddRings `8C08A0D8` and ResetLivesRings `8C089F8A`;
  among the disc's overlays only `B_CHAOS7` calls ResetRings.
- **Why DC players rarely notice:** the field ring counter is shown only for 180 frames after a
  pickup, which hides the carried count. (The app's bottom-screen counter shows it all the time.)
- **DX:** rings reset at the start of a boss fight and when you return to the fields.
- **Toggle:** *Patch* (tiny). Extend the level-start check so ResetRings also runs for the boss
  levels (15-25) and on field entry after a stage. First check DX's exact rule (every field entry
  or only after a stage? Chao Gardens?), and whether DX shows the field counter all the time.
- **Sources:** this project's reading of the DC code and a replay with `SA_WATCH` (the evidence above).
  None of the four research passes found this difference documented anywhere on the web.

#### G2. Field music stops at area doors and restarts in the new area
*Confirmed in the DC code by this project. DX: all releases. Confidence: confirmed / high.*
- **DC:** StopMusic `8C1079EA` is called from the fade-out `8C042FCE`, ChangeAct `8C04D920` and the
  fade-in `8C042F0E`. The new area's module then calls PlayMusic(song) (`8C107CC0` + `8C107CEA`),
  and the music task `8C107880` restarts the ADX file through ADXT_StartFname `8C6448A8`. There is
  no "same song is already playing" check, so the song starts over from the beginning. (On a real
  DC the stream also shares the one GD drive with the area load.)
- **DX:** the field music keeps playing across area changes.
- **Other evidence:** a DC patch, "VSyncADX" by Woofmute (with X-Hax members), makes a real DC behave
  like DX. He describes the cause as the game switching off its vblank-driven ADX handling during
  loads. The mechanism he describes differs from this project's reading, but the effect is the same.
- **Toggle:** *Patch* (small). A keep-music prototype existed (HLE stubs and pool-word patches, Station Square only; it
  is not in the repository). It needs: skip the stop and the restart when the new area's song is the current one, keep
  the stream fed during the load, and cover every field. See also leads Q1 (music at death) and Q2 (events that restart
  the same song).
- **Sources:** this project's reading of the DC code (the evidence above), [srf-1111158],
  [srf-1111202], [tcrf-dx], [st-3163], [st-5822], [st-5183], [srf-922299]

### 1.2 Rules

#### G3. Gamma's fields stay at night after his story
*Medium (raised from low after a spot check). DX: GC differs; PC 2004 follows the DC.*
- **DC:** after E-102's story is finished, his Adventure Fields are always at night.
- **DX:** on GC the fields are no longer stuck at night; night seems to happen at random (cause
  unknown). PC 2004 goes back to the DC rule (always night). Steam is probably like PC 2004
  (unverified).
- **Toggle:** probably *N/A*: the DX most players know (PC/Steam) behaves like the DC. If wanted, a
  small patch on the time-of-day choice.
- **Sources:** [tcrf-dx], [strategywiki], [upc-dx]

Other rule items: emblem counts are the same (130); on DX they unlock Metal Sonic (section 8).
Mission timers are DX-only content. Lives, continues, score and rank rules: no difference
documented anywhere (lead Q12).

### 1.3 Physics, movement and timing

#### G4. Frame rate and the logic step
*High (project code reading plus several sources). DX: all releases, details differ.*
- **DC (project reading, primary evidence):** the game paces itself by vblanks;
  SetFrameRate(vsyncs, steps) is at `8C051760`.
  - All gameplay, adventure fields included: 2 logic steps per game frame of 2 vblanks, drawn only
    on the first step. That is 60 logic steps but only 30 pictures per second.
  - Cutscenes and events: 1 step per game frame (30 steps, 30 pictures).
  - Title and menus: 60 steps, 60 pictures.
  - The stage timer counts steps.
  - The community's description ("30 fps gameplay; menus and Twinkle Circuit at 60; cutscenes at
    30") matches what you see, but not what the logic does.
- **DC slowdown:** the number of steps per game frame is fixed, and a frame that overruns is not
  made up, so a slow frame slows the game down (slow motion, no frame skip). The project's
  60 fps feasibility study estimated from the Azahar frame times of a recorded session that
  drawing every step would deliver about 52.4 pictures a second in gameplay, which plays at about 87% of
  full speed. That was an estimate; the option itself, run later in Azahar (Emerald Coast act 1, `fps60=1`),
  gave 42.9 pictures a second and 67.1% of full speed. A forum report says
  the same of prototype footage. (Raised from low to high.)
- **DX:** gameplay at 60 fps (50 on PAL GC), cutscenes still 30. GC drops to 30 or about 20 in
  heavy spots (Final Egg 2, the start of Speed Highway, Red Mountain). PC 2004 caps near 63 fps
  and so runs about 5% fast (P1). Steam/console hold 60 better.
- **Why DX has "double-speed" side effects (project inference):** about 22 of the 159 draw-gated
  sites in the DC code update state inside the draw-only block (fades, blinks, effect timers).
  When every step is drawn, these run twice as often, which matches DX's symptom list (G5). So the
  common explanation that "the logic was tuned for 30 fps" is not quite right: the logic already
  runs 60 steps per second; only the draw-side updates run 30 times. One site (`8C109CB2`) already
  compensates when the game's FramerateSetting is 1, a hint that the developers planned for 60.
- **Toggle:** *Project option* (the fps60 work). A plain "draw every step" reproduces DX's
  side effects. A DC-exact 60 fps would gate each of the ~22 draw-side updates to every other step.
  A variable time step (1/fps) is not possible without rewriting the game: it counts steps, not
  seconds.
- **Sources:** [PORTING] "Video timing and modes", [ARCH] "Video timing: the field",
  [dcy-issues], [dcy-emu], [tcrf-dx], [wiki-dx], [pkr-log], [src-4rjk5], [srf-1073961],
  [srf-809151], [srf-1111202], [st-guide]

#### G5. Objects and effects run at double speed in DX (the 60 fps side effects)
*High. DX: all releases at 60 fps.*
- **DC:** everything runs at its intended speed.
- **DX:** things the mod authors had to slow down one by one: Leon badniks (L4), Sky Deck Act 1
  swinging spike balls (L13), Windy Valley tornado layers, Red Mountain cloud layers and Act 2
  lamps, underwater bubbles, Speed Highway light timings, dandelion fluff in Windy Valley 3, Tails'
  tail wiggle (G9), Big's ring counter display, water and texture animations, animal movement,
  Perfect Chaos's tornado and splash animations (B4), the Egg Hornet engine loop (B3), the Sky Deck
  announcements' cut-off (A4). Dreamcast Conversion also offers a 30 fps cap except in menus and
  Twinkle Circuit, matching the DC.
- **Toggle:** *N/A* (DX bugs). Useful as the checklist for the fps60 option.
- **Sources:** [dcy-issues], [pkr-log], [dcy-sound], [dcy-wv], [dcy-boss]

#### G6. Analog stick range
*Medium. DX: PC 2004 (GC is described as close to the DC).*
- **DC:** a wide range from slow walk to full run, no dead zone, a round gate. Diagonal input is
  said to give more speed while jumping.
- **DX:** PC 2004 cut the sensitivity, so the range between walking and full running is very short
  (fixed by the community Input Mod, now part of the Mod Loader).
- **Disputed feel:** some players find DC steering smoother; others find DX more responsive because
  of 60 fps. No physics constant (acceleration, top speed, jump, spin dash) is documented as
  different.
- **Toggle:** *N/A* as DX behaviour. The 3DS circle-pad mapping (dead zone, range) is an input
  setting of the app and should keep the DC's full range.
- **Sources:** [dcy-misc], [dcy-emu], [input-mod], [srf-1074076], [srf-1074377], [srf-1073961],
  [srf-1074126]

#### G7. Light Speed Dash reach and ring paths
*Low (inferred from a mod changelog; a spot check found no comparison).*
- **DC:** with the original object layouts, Light Speed Dash ring paths reach shortcuts that
  speedrunners use (for example the Final Egg early capsule, L15).
- **DX:** Dreamcast Conversion needed an optional "distance hack" (2018, reworked 2019 and 2024) to
  make the DC layouts work with DX's dash, and fixed the dash paths in Casinopolis Act 2 and Ice
  Cap Act 1. Whether the move itself changed (range, targeting) or only the ring placement is not
  documented.
- **Toggle:** unknown until the DC code is compared with DX. If only rings moved: *DX data*.
- **Sources:** [pkr-log], [sc-158]

#### G8. Held-object animations
*Low.*
- **DC:** SA1 hold animations for Sonic, Tails, Knuckles and Amy (the mod labels them "SA1 JP"),
  with their own movement speeds.
- **DX:** different hold animations; the mod also fixes dropped objects and Tails' jump while
  holding.
- **Toggle:** *DX data* (animations). Not worth it.
- **Sources:** [pkr-log]

### 1.4 Characters

No source documents a change to any character's moves or physics (jump, homing attack, Tails'
flight, Knuckles' glide, climb and dig, Amy's hammer, Gamma's lock-on, Big's fishing). The real
differences are the frame-rate side effects (G5), collision and layouts (1.5) and input (G6).

#### G9. Tails' tails
*High. DX: all releases.*
- **DC:** the tails wiggle at the intended speed, with a fake motion blur; the extra tails are
  semi-transparent.
- **DX:** standing, walking and running wiggle about twice as fast (only flying was adjusted), the
  blur is gone and the tails are opaque.
- **Toggle:** *N/A* (a DX side effect; visual).
- **Sources:** [dcy-issues], [pkr-log], [dcy-models]

### 1.5 Levels and objects

#### L1. Collision barriers loosened, new clips
*High. DX: GC and all later (it is level data).*
- **DC:** many walls, floors and ceilings are fake (no collision), and extra invisible walls keep
  players on the intended path.
- **DX:** most barriers were weakened or removed, some fake geometry was made solid, and a few
  invisible walls and death zones were added. Some DC tricks stopped working and new clips appeared
  (Emerald Coast, Casinopolis). Some DX changes match neither the JP nor the International release.
- **Toggle:** *DX data* (collision tables). Large.
- **Sources:** [tcrf-dx], [sc-158], [sc-56], [srf-1073961], [srf-1074076], [srf-1074126], [pkr-log]

#### L2. Object layouts (SET) and camera layouts (CAM) changed; item capsules rotate
*Medium.*
- **DC:** the original SET and CAM files (the International and JP releases differ from each other
  too). Item capsules are always upright.
- **DX:** revised SET and CAM files with many small fixes, moved or extra items. Capsules are tilted
  to the slope (some wrongly in the first release: sideways or upside down), and their collision
  rotates with them. The original DC files do not work with DX's Mission Mode objects.
- **Toggle:** *DX data*. Capsule tilt alone would be a small patch plus rotation values; cosmetic.
- **Sources:** [pkr-log], [srf-1074076], [srf-25301]

#### L3. Enemies that fail to spawn in DX
*High. DX: GC and PC 2004; partly fixed in Steam.*
- **DC:** every enemy in the SET files spawns: two Sweeps in the Emerald Coast Act 2 pool and in
  Twinkle Park Act 2, the Leons, the Egg Keeper at the start of Final Egg, all of Gamma's robots in
  Emerald Coast.
- **DX:** a porting bug stops some from spawning: one Sweep instead of two in each place, fewer
  Leons (worse at high resolutions on PC), no Egg Keeper at the Final Egg start (back in Steam),
  several of Gamma's Emerald Coast robots missing on GC (Gamma's record there: about 3:36 on GC
  against 3:45 on DC). Moving the enemy slightly in the SET file avoids the bug.
- **Toggle:** *N/A* (a DX bug).
- **Sources:** [dcy-ec], [dcy-tp], [dcy-fe], [sc-158], [pkr-log], [tcrf-dx]

#### L4. Leon (chameleon badnik) timing
*High (three independent sources). DX: all releases at 60 fps.*
- **DC:** Leon shows itself, attacks with its tongue, hides, and comes back after a few seconds.
  Master Emerald pieces carried by Leons in Knuckles' stages are fair to get.
- **DX:** Leon vanishes almost at once and rarely attacks, so the pieces it carries are much harder
  to get. On PC its visibility test is also hard-coded to 640x480.
- **Toggle:** *N/A* (a DX bug). For the fps60 option: check whether Leon's timer is one of the
  draw-side updates (G4).
- **Sources:** [dcy-issues], [pkr-log], [srf-1073961]

#### L5. Emerald Coast
*Medium to high per point.*
- The floor and wall clip is far easier in DX (several posters); on DC it takes much more effort.
- Rock platforms in Sonic's Act 2 and Gamma's Act 1: some deleted in DX, some left Z-fighting.
- Extra boundary pieces were added around the stage in DX.
- The orca-escape wave mesh: the code exists in DX but is never called (visual).
- Missing Sweep and Gamma robots: L3. Whale-chase floor fall: section 9.2.
- **Toggle:** *DX data*.
- **Sources:** [srf-1073961], [sc-56], [sc-158], [dcy-ec]

#### L6. Windy Valley
*Medium.*
- **DC:** the tornado's start platform and most platforms off a character's own path are fake. The
  wall on Gamma's path is not solid.
- **DX:** that wall is solid on GC. Most of the Act 1 turbines are missing on GC and PC. Tornado
  layers run at double speed (G5); the tornado's fog and the Act 2 fog are broken or off.
- **Toggle:** *DX data*.
- **Sources:** [sc-56], [dcy-wv], [dcy-issues], [pkr-log]

#### L7. Casinopolis (Sonic): the Main Hall
*Medium (one time-attack guide, GC only).*
- **DC:** some second-floor walls and part of the floor are fake; invisible walls push Sonic off the
  capsule into the vault. Best time about 11 s, using a trick through the vault entrance.
- **DX:** mostly made solid. Sonic can jump from the ships across the room and dash through a
  semi-solid corner; landing on the capsule is easy. The vault ramp became steps with an invisible
  ceiling. Best time about 18 s.
- **Toggle:** *DX data*.
- **Sources:** [sc-158], [tcrf-dx]

#### L8. Casinopolis (Tails): ceiling shortcut
*Medium (one guide, GC only).*
- **DC:** invisible ceilings stop Tails going up through the ceiling above the start pipe; times are
  over 30 s.
- **DX:** Tails goes up through that ceiling and flies to the capsule in about 12 s.
- **Toggle:** *DX data*.
- **Sources:** [sc-158]

#### L9. Casinopolis: pinball entrances, Knuckles' area, coins, sewer
*Medium.*
- **DC:** Sonic can spin-dash from the pinball area into Knuckles' area; the cannon there is not
  solid and the walls to Knuckles' room are fake. There is no invisible ceiling over the coins, so
  the coin-fall glitch fails. The sewer lights dim as intended.
- **DX:** invisible walls at the top of the pinball entrances block that spin dash; the route into
  Knuckles' area works on GC only, by another method; the coin-fall glitch works (GC); the sewer
  lights keep blinking; Sonic is no longer recoloured on the pinball tables. The NiGHTS ring sound
  is missing (A5).
- **Toggle:** *DX data*.
- **Sources:** [tcrf-dx], [sc-56], [dcy-cas], [pkr-log]

#### L10. Twinkle Park (Sonic): the bumper-car fall
*Medium (one guide, GC).*
- **DC:** Sonic can drop to the lower track and survive, about 20 s faster.
- **DX:** a death line there kills him.
- **Toggle:** *DX data* (a death zone).
- **Sources:** [sc-158]

#### L11. Twinkle Park (Amy): trap doors and mirror halls
*Medium.*
- **DC:** several trap doors under a hollow floor near the end; mirror halls with three stable
  reflection layers per side.
- **DX:** the trap doors are gone and the floor is solid; two layers that flicker and vanish at
  random; distant paths are missing from the reflections.
- **Toggle:** *DX data*.
- **Sources:** [dcy-tp], [pkr-log]

#### L12. Speed Highway rings
*Medium. DX: GC and later.*
- **DC:** two circles of rings at the bottom of one section; at the end of Act 2 the magnetic shield
  pulls in rings.
- **DX:** both circles were removed, and no rings are left at the end of Act 2 for the shield.
- **Contradiction resolved:** one research pass put the shield detail in Red Mountain Act 2; the
  page it cites is the Speed Highway page, so this file follows that page.
- **Toggle:** *DX data*.
- **Sources:** [tcrf-dx], [dcy-sh]

#### L13. Sky Deck
*Medium; spike balls low.*
- Act 1 swinging spike balls swing too fast in DX; Dreamcast Conversion slowed them through its
  SET files (inferred from the changelog only).
- Tails' race: on GC a trick makes the rival Sonic fall off a cliff; on DC the cannon does not fire
  at the highest path, so it fails.
- On DC, the platform behind the Act 2 invisible wall and the keyboard are fake.
- Cargo-hold glass is transparent on DC and opaque in DX; broken platform debris is rotated wrongly
  in DX (visual).
- Eggman's altitude announcements: A4.
- **Toggle:** *DX data*.
- **Sources:** [pkr-log], [sc-56], [dcy-sd]

#### L14. Ice Cap
*Medium.*
- Act 1: DX lets a sloped-doorway jump pass through a wall; on DC the wall is solid.
- Act 2: DX added an invisible wall around the drawbridge (clips still possible); the guide author
  thinks the bridge is easier to pass on DC but is not sure.
- Act 3: on DC leaving the walls needs a hard dash into a rock corner; DX lets you walk through a
  wall near the gate.
- Big: on DC the boulders do not bounce off each other; in DX Big can use them to get outside the
  walls. Big's section is at night on DC and in daytime in DX (V1).
- Sonic: DX lets him get past the snowboard section without a board.
- **Toggle:** *DX data*.
- **Sources:** [sc-158], [sc-56], [tcrf-dx], [dcy-ic], [dcy-light]

#### L15. Final Egg
*High for the capsule and the Egg Keeper; medium for the rest.*
- **DC:** a capsule near the start is reachable with a Light Speed Dash on the first slope, a charged
  second dash, a near-vertical jump through the ceiling and a dash (best about 8 s). An Egg Keeper
  stands at the start. Walking backwards from the start of area 2 is blocked. The lights rotate
  with the player.
- **DX:** the out-of-bounds capsule is gone (best about 54 s on GC). The start Egg Keeper is missing
  on GC and PC 2004 (back in Steam). Missing walls let Sonic go backwards from the area 2 start and
  jump off the area 3 elevator onto the capsule. The lights are static, and the fog no longer hides
  the lower area. The backward spin-dash fall: section 9.2.
- **Gates (low):** a TCRF excerpt says the two gates opened by the gear-room switch no longer open
  together in DX (a switch ID changed from 2 to 1). The excerpt names Knuckles, who has no Final Egg
  stage, so the character is unclear.
- **Toggle:** *DX data*.
- **Sources:** [sc-158], [dcy-fe], [tcrf-dx]

#### L16. Lost World
*Medium to low.*
- Act 1: a flat floor below the start on DC; raised blocks with gaps in DX.
- The pit behind the waterfall: about 12 ft deep on DC, entered by a spin dash into the corner;
  boarded up and shallow in DX.
- Snake room: glitchy collision on DC; in DX the segments get a jittery position correction every
  few frames. The ceiling lights that point at the three buttons reach them on DC but not in DX.
- Fog: bright white on DC, dark grey in DX. On PC the mirror room is bright enough to cross without
  triggering a mirror.
- A mod restores the original spike behaviour from the SA1 SET files, so the spike data differs.
- **Toggle:** *DX data*.
- **Sources:** [dcy-lw], [sc-56], [pkr-log], [tcrf-dx]

#### L17. Hot Shelter
*Medium.*
- **DC:** the top half of a door in Big's area is fake, so Amy can pass through it. An invisible wall
  blocks the jump to Amy's goal area, so Gamma cannot freeze the timer there (a different wall-run
  glitch exists on DC). The Zeta room has moving tubes.
- **DX:** the door is solid and Amy bounces off; Gamma can freeze time (GC); the tubes are missing.
  Egg Keeper sounds: A5.
- **Toggle:** *DX data*.
- **Sources:** [sc-56], [sc-158], [dcy-hs]

#### L18. Station Square and Egg Carrier fields
*Medium.*
- **Station Square:** on DC the burger-shop statue slides out of the way; on GC it can push
  characters through walls (Tails to the canal and Big's elevator area, Big into the hotel, Amy out
  of the hotel, Gamma outside the walls). On DC, Knuckles and Amy can use the Crystal Ring doors to
  get outside the walls; on GC a ceiling blocks this. Wall-running towards City Hall is harder on
  DC, and the wrong-stage-order route is completely different. Street lights switch off by day on
  DC (restored by a mod); the hotel door model and a Knuckles dig flag near the station also differ.
  A hidden ring behind City Hall on GC (low, one excerpt).
- **Egg Carrier:** on DC everything outside the walls is fake (Sonic and Tails fall through), and
  the invisible walls sit closer. On GC Sonic can get outside the walls of every Egg Carrier form,
  and Tails can fall through behind the pool. DX improved the pool collision. Gamma's reflective
  door barriers are never drawn in DX (whether they still block is unknown). DX also has a shorter
  draw distance and a different skybox scale.
- **Toggle:** *DX data*.
- **Sources:** [sc-56], [ss-jp], [pkr-log], [tcrf-dxmain], [dcy-eggc], [dcy-ss]

### 1.6 Bosses

No source documents a change to boss health, attack patterns or AI. The differences are hit timing,
arena collision and visual cues.

#### B1. Zero (Amy): the automatic barrier shock
*Medium (one guide; a spot check found nothing else). DX: GC.*
- **DC:** hitting Zero just as his head opens keeps him against the barriers, and he is shocked
  automatically (best time about 8 s).
- **DX:** the automatic shock does not happen; hitting him mid-air as he jumps to pound the ground
  retriggers it, which is slower (best about 15 s).
- **Toggle:** cause unknown (barrier collision data or code). Only worth it if it turns out to be a
  small code difference.
- **Sources:** [sc-158], [pkr-log]

#### B2. Chaos 0 (Sonic): Light Speed Attack timing
*Low (the guide author calls it unverified hearsay).*
- **DC:** releasing the attack slightly early still hits, perhaps half a second faster.
- **DX:** releasing just before Chaos lands on the pole misses.
- **Sources:** [sc-158]

#### B3. Egg Hornet
*Medium.*
- The looping engine sound restarts too early at 60 fps and sounds choppy (DX).
- The digging rotation works on DC and GC but is missing on PC; a related rotation bug can make
  Eggman vanish after a restart (PC).
- **Toggle:** *N/A*.
- **Sources:** [dcy-issues], [dcy-sound], [dcy-boss], [pkr-log]

#### B4. Arena cues (Chaos 2, Chaos 4, Perfect Chaos, Egg Viper, E-101 mkII, Egg Walker)
*Medium. Visual, but they help read the fights.*
- Chaos 2: columns near the camera turn transparent on DC; in DX static duplicate columns hide the
  effect.
- Chaos 4: the pond turns murky while he swims and changes texture after his defeat on DC; in DX it
  is more transparent, does not change, and the swimming ripples are missing.
- Perfect Chaos: on DC the tornadoes spin smoothly and the splashes play to the end; in DX the
  tornadoes are fast and choppy (pop-in on PC) and the splashes freeze on their last frames.
- Egg Viper: the walls flash blue as he charges and red on explosions on DC; dimmer or missing in DX.
- E-101 mkII: the arena was redesigned in DX (judged equal or better); the ramming effect colour
  differs by port.
- Egg Walker: the DX arena uses the old car models.
- **Toggle:** *N/A* (DX downgrades or DX assets).
- **Sources:** [dcy-boss], [pkr-log]

### 1.7 Sub-games

#### S1. Sky Chase
*Medium.*
- **DC:** the sky tilts opposite to the Tornado; controls and lock-on work as designed; the Egg
  Carrier is visible from far away in Act 1; low-poly pilot models.
- **DX:** higher-detail pilots; the Egg Carrier pops in (smaller skybox). On PC the game breaks above
  640x480 (P2).
- **Toggle:** *N/A*.
- **Sources:** [dcy-skychase], [pkr-log], [modloader-changes], [dcy-models]

#### S2. Twinkle Circuit
*Medium.*
- **DC:** runs at 60 fps; downloadable content added courses (Samba GP, April 2000).
- **DX:** no DLC courses; five unused courses remain in the code.
- **Toggle:** *N/A* (DLC is DC-only content, section 8).
- **Sources:** [tcrf-dx], [dcy-extra], [pkr-log], [retrodaze]

No gameplay difference was found for Sand Hill, Hedgehog Hammer, Big's fishing or the pinball
tables (pinball sound and colours: L9 and A5).

### 1.8 Chao

#### C1. Chao system generation
*High. DX: all releases.*
- **DC:** the SA1 Chao system: few breeds, evolution by skills, fruit from the gardens and the VMU
  game, stats and names only through the VMU Chao Adventure, no Hero or Dark Chao.
- **DX:** the Sonic Adventure 2: Battle system: Hero and Dark Chao (via Black Market fruit), more
  breeds, colours, jewel and shiny types, hats, stats shown when you pick a Chao up, a name machine.
  DX Chao data is not compatible with DC Chao data.
- **Toggle:** *N/A* (a different system with its own code and assets).
- **Sources:** [chaoisland], [dcy-chao], [ss-52486], [ss-review], [ss-review2], [srf-1074377],
  [tcrf-dx]

#### C2. VMU Chao Adventure, transporter, Black Market, Daycare
*High.*
- **DC:** VMU Chao Adventure for walks, stat gains and fruit; mating by linking two VMUs; a rough
  transporter menu; an online Black Market (Japan) selling rare Chao for emblems; an online Chao
  Daycare.
- **DX:** no VMU game. GC links to the GBA Tiny Chao Garden; PC has a generic transporter without
  drop-off and pick-up. A name machine in every garden. An offline Black Market sells eggs, fruit
  and items for rings. The online services are gone.
- **Toggle:** *N/A*.
- **Sources:** [dcy-chao], [chaoisland], [st-2272], [sr-chao], [pkr-gc]

#### C3. Chao Race
*Medium; whether the race rules differ is disputed.*
- **DC:** a walkable stadium lobby with bowing Omochao, spinning jewel previews, name badges,
  start and goal graphics, a start jingle, a pre-race dance, toys, emotion balloons, and a
  multi-entry Party Race. The Station Square entrance has two sets of doors.
- **DX:** a menu instead of the lobby; most extras gone (the code remains); a clap sound; PC removes
  the Party Race; the menus load after the first door.
- **Disputed:** a Sonic Stadium review says the race rules are unchanged, but DX races use the newer
  Chao stats, so results may differ. A spot check found no side-by-side comparison.
- **Toggle:** *N/A*.
- **Sources:** [dcy-chao], [pkr-log], [ss-review], [ss-review2], [chaoisland-races]

#### C4. Garden layouts, water, fruit, eggs, sounds
*Medium; the fan-list points are low.*
- **DC:** the Station Square fountain is empty; the Egg Carrier garden has an island where Chao can
  drown or swim far away; fruit changes colour as it grows; the secret egg hatches a two-tone black
  Chao; the Mystic Ruins garden has the same lighting all day (only the sky changes); Tikal appears
  in the Station Square garden; SA1 Chao sounds and jingles.
- **DX:** a Chao statue in the fountain; a flatter, shallow Egg Carrier island (no drowning); fruit
  keeps one colour; a solid black secret egg; day, evening and night versions of the Mystic Ruins
  garden; a static Egg Carrier sea on PC; no teleporter effects; no Tikal; SA2 Battle Chao sounds,
  with some jingles missing. A fan list adds: smaller Chao, animals that cannot swim but speed up
  evolution (low).
- **Toggle:** *N/A*.
- **Sources:** [dcy-chao], [st-better], [tcrf-dx], [st-3163], [moddb-so3]

---

## 2. Audio

The door music (G2) is at the top of the Gameplay section.

#### A1. Ring, monitor and emblem pickup sounds
*High. DX: GC (other releases unverified).*
- **DC:** the original, higher ring sound; pickups alternate audibly between left and right.
- **DX:** the ring, monitor and emblem sounds are lower in pitch; the left/right alternation is
  almost inaudible; the ring-loss sound changed in some versions.
- **Toggle:** *Patch* (small): a pitch offset on those sound requests. Check first which DX release
  is meant.
- **Sources:** [tcrf-dx], [tcrf-dxmain], [srf-1073961], [dcy-sound]

#### A2. Stray looping sounds and reverb tails at event and act changes
*Medium (one author, but written while patching DC code).*
- **DC:** some looping sounds and long reverb tails outlast a soundbank change: at the end of Sonic's
  cutscene after the Gamma fight, at the start of Egg Viper, and Ice Cap's outdoor wind carrying
  into Act 2. The game calls its stop-looping-sound function wrongly on an act change.
- **DX:** these sounds stop at the transition.
- **Toggle:** *Patch* (small to medium): stop the looping sounds at an act change, as the DC patch
  does. Arguably a DC bug fix.
- **Sources:** [srf-1111158], [srf-1111202], [dcy-sound]

#### A3. Repeated sounds and fade-outs
*Medium.*
- **DC:** overlapping repeats of a sound play (bullets in the Chaos 0 cutscene, Zero's chest thumps);
  the spin dash and Light Speed Dash charge sound fades out.
- **DX:** most sounds are limited to one instance; fade-outs cut off abruptly; the spin-dash sound is
  cut by the Light Speed Dash.
- **Toggle:** *N/A* (a DX sound-engine change).
- **Sources:** [dcy-sound]

#### A4. Sky Deck Act 2 altitude announcements
*High.*
- **DC:** Eggman announces the altitude changes (both versions cut the lines off early; DX's cut-off
  code was not adjusted for 60 fps).
- **DX:** the sound files were dropped from the soundbank, so nothing plays.
- **Toggle:** *N/A*.
- **Sources:** [dcy-sd], [dcy-sound], [pkr-log]

#### A5. Missing or wrong sounds in DX (stages and cutscenes)
*Medium.*
- **Stages:** Casinopolis NiGHTS pinball rings are silent; Ice Cap Act 3 bombs neither whistle nor
  explode audibly; the bush rustle in the Mystic Ruins jungle no longer loops; the Final Egg base
  machinery noise became a single beep. Hot Shelter Egg Keepers are silent on DC and play an ocean
  sound in DX (both wrong: the DC soundbank lacks their sounds, and a DC patch adds them).
- **Cutscenes:** Sonic's "Whoah!" in the Knuckles cutscene, the Chaos 4 collision thud, Beta's skid
  and the noise when Zero's shadow passes Amy are missing; Amy's and Gamma's escape cutscenes load
  the wrong soundbank; the Tornado 2 landing screech plays before contact; Chaos 4 splashes are
  muffled.
- **Toggle:** *N/A*.
- **Sources:** [dcy-sound], [dcy-mr], [dcy-cas], [pkr-log], [srf-1111158], [srf-1111202], [tcrf-dx]

#### A6. Positional audio
*Medium.*
- **DC:** QSound binaural 3D sound.
- **DX:** Dolby Pro Logic II on GC, DirectSound3D on PC 2004, broken on Steam. Bugs in all ports stop
  some positional sounds playing.
- **Toggle:** *N/A*.
- **Sources:** [dcy-sound], [pkr-gc]

#### A7. Music and voice quality and looping
*Medium (the downsampling claim is low).*
- **DC:** ADX music that loops seamlessly. A forum claim: the JP 1.0 disc has full-rate music, and
  the International discs (PAL included) downsampled some tracks to make room for two voice
  languages.
- **DX:** GC uses ADX and undid the downsampling. PC 2004 converted music and voices to WMA, which
  cannot loop (tracks fade out and restart). Steam/console use ADX again but about 20 voice clips
  were edited; some DC lines are missing.
- **Toggle:** *N/A*. The downsampling claim can be settled by reading the sample rates in the PAL
  ADX headers.
- **Sources:** [dcy-sound], [srf-1074377], [tcrf-preview], [st-guide]

#### A8. Voice effects for Tails' flight and Amy's hammer
*Low (one search excerpt).*
- DX changed some voice effects; these two are named. No full list found.
- **Sources:** [tcrf-dx]

---

## 3. UI and HUD

#### U1. Pause menu
*High (X+Y raised to high after a spot check).*
- **DC:** a rounded box with gradients, a larger shadowed font and teal buttons. Holding X+Y hides
  the menu for a clean view.
- **DX:** shows the mode (Adventure, Trial or Mission); a smaller font without shadows, square
  corners, blue buttons; adds the Adventure Field map and the automatic/manual camera option; A and
  B confirm and cancel, Start also cancels; the X+Y hide is gone. PC adds controller setup.
- **Toggle:** the camera option comes with K1. The map needs map art (*DX data*; the project's rule
  is to use the game's own assets, not drawn stand-ins). The rest is cosmetic.
- **Sources:** [dcy-misc], [tcrf-dx], [sr-cmp], [pkr-log], [pkr-gc]

#### U2. HUD, tutorials and subtitles
*Medium.*
- **DC:** a smaller HUD in its own place; DC tutorial layouts; the Impress font for English subtitles
  (Comic Sans for the other European languages); thick laser-scope and fishing lines.
- **DX:** a bigger, moved, slightly blurred HUD; simpler tutorials; on PC and Steam a smaller,
  washed-out subtitle font; thinner lines; life-icon transparency fixed for Tails, Knuckles, Amy and
  Big; Big's ring counter animates twice as fast.
- **Toggle:** *N/A* (DX assets). The app's bottom-screen HUD is a separate matter.
- **Sources:** [dcy-issues], [dcy-misc], [pkr-log], [tcrf-dx], [srf-936814], [srf-922299]

#### U3. Title screen, logos, credits, demos
*Medium.*
- **DC (PAL/International):** an animated Sonic Team logo over an ocean; a title screen with a
  ripple background and the word "International"; Dreamcast and SEGA branding; credits with company
  logos; the SA1 attract demos; the Trial menu says "Mini Game".
- **DX:** a static Sonic Team logo; a new title screen with a 3D Sonic and a scrolling background;
  sound credits moved; Nintendo copyright text on GC; a different demo set; the Trial menu says
  "Sub Game".
- **Toggle:** *N/A* (DX assets). The app's attract-mode replay depends on the DC demos.
- **Sources:** [dcy-misc], [tcrf-dx], [pkr-log], [pkr-gc], [sr-cmp]

---

## 4. Camera

#### K1. Manual (free) camera
*High. DX: all releases.*
- **DC:** the automatic camera only, with a re-centre button.
- **DX:** a pause-menu switch between automatic and manual camera; the GC C-stick gives a free
  camera. Reviews still call the camera stubborn.
- **Toggle:** *Patch (large)*: a new free-camera mode on the New 3DS C-stick plus the menu switch.
  Start by mapping the DC camera's mode table.
- **Sources:** [tcrf-dx], [dcy-extra], [gamer], [nwr]

#### K2. The camera after cutscenes
*High.*
- **DC:** the camera often glides or zooms back into the gameplay view (for example after the sewer
  Light Speed Shoes scene).
- **DX:** the camera cuts to the player abruptly, even when nothing was skipped.
- **Toggle:** *N/A* (a DX downgrade). If cutscene skipping is added (E1), keep the DC glide when
  not skipping.
- **Sources:** [dcy-issues], [pkr-log], [srf-922299], [srf-p140]

Camera layout files: L2. The looser JP 1.0 camera: R2. The PC 2004 camera-mode bug: P3.

---

## 5. Cutscenes

#### E1. Cutscene skipping
*High.*
- **DC:** story cutscenes cannot be skipped. The logo and the intro movie can (sources disagree
  about the intro).
- **DX:** Start skips any cutscene or video (A also skips videos), but only at hard-coded points, so
  it can take several presses. Skipping can leave odd camera angles or break things (entering the
  Mystic Ruins temple before it finishes rising; glitches after the Egg Carrier landing). Skipped
  videos and subtitles cut off without a fade.
- **Toggle:** *Patch (large)*. The DC event code has no skip points: a skip must reach the same end
  state the event would (flags, positions, music, loaded files), and every event needs a test. A
  fan-made DC patch for skippable cutscenes is mentioned by one pass (not read).
- **Status:** done for a temporary save, in part for the player's own (Settings, Game: Skip cutscenes, Skip movies;
  [design/scene-skip.md](design/scene-skip.md)): the skip writes what the game's own dormant skip
  routine writes, and a movie stops as the intro's START does. Unlike DX: one press at any moment
  (it usually waits a fraction of a second for a safe point), a hint on the second screen, and a
  few scenes play to the end: those the game itself never lets be stopped, and those after which a
  story flag must be set again, until that has been checked. On the player's
  own save only the cutscenes proven on the PC so far (Sonic's first two, Amy's
  first two); the others and the movies play to the end there.
- **Sources:** [tcrf-dx], [dcy-issues], [dcy-misc], [gamer], [st-3163], [st-5183], [dcy-emu],
  [pkr-log]

#### E2. Cutscene cameras, field of view, animation and staging
*Medium; the staging list is low.*
- DX has many small differences in cutscene camera angles, field of view and animation (the
  Dreamcast Conversion author). Restored by the mod: the Light Speed Shoes scene, Sonic after Lost
  World, the Egg Carrier prison scenes (Amy, Gamma), Perfect Chaos and Egg Carrier 2.
- Staging that the mod changelog treats as DX problems (the direction is not always clear): Gamma's
  hover and landing, Sonic's jump poses (Egg Carrier escape, Egg Viper), Tails' position at the
  Tornado 2 take-off, cars missing before Egg Walker, Knuckles walking in place after Chaos 2, Tikal
  in Sonic's intro.
- DX cutscenes are nearly full-bright, with the cutscene fog off; some still use the DC models.
- **Toggle:** *N/A*.
- **Sources:** [pkr-log], [moddb-missing], [srf-922299], [srf-1073961], [dcy-models], [dcy-eggc]

#### E3. Intro and videos
*High.*
- **DC:** videos are 320x256 stretched to full screen; the intro is letterboxed; the final intro cut.
- **DX:** true 640x480 videos; the intro is based on an earlier, unfinished cut (different Station
  Square shots, crowds, Tails' expression, Gamma's markings).
- **Toggle:** *N/A* (DX assets).
- **Sources:** [dcy-misc], [dcy-issues], [tcrf-dx]

#### E4. Lip sync
*Low; disputed.*
- One forum thread: in JP 1.0 the mouths match the Japanese voices; in the International builds
  they match neither track. A wiki says DX mouths match each language; other posters call DX's
  facial animation poor.
- **Sources:** [ss-jp], [sr-dx], [srf-1073961]

---

## 6. Saving, menus and loading

#### M1. File select
*Medium (TCRF excerpts).*
- **DC:** a VMU file screen with eight memory slots and up to 24 files; Dreamcast button prompts.
- **DX (GC):** a memory card screen with two slots and up to six files. One excerpt says the music
  stops while selecting a file in DX (low; the direction is inferred).
- **Toggle:** *N/A* (this project keeps VMU saving).
- **Sources:** [tcrf-dx], [gamer]

#### M2. Main menu entries
*High.*
- **DC:** an Internet entry (the International builds; JP 1.0 has none).
- **DX:** Internet removed; Mission Mode and (GC, PC 2004) the Mini Game Collection added.
- **Sources:** [tcrf-dx], [gamer], [dcy-extra]

#### M3. 50/60 Hz and the PAL options
*DC part: primary evidence. DX part: low.*
- **DC PAL v1.003:** asks for 50 or 60 Hz at start (a u32 at `8C754B44`). In 50 Hz it adds a make-up
  step every 5 game frames (2 in action), so the game runs at the same speed in both modes. The
  app's default is the game's own 60 Hz mode.
- **DX:** PAL GC targets 50 fps. One TCRF excerpt says the European release replaced a TV setting
  with a rumble toggle (ambiguous). A forum poster says the PAL DC looks very different at 60 Hz.
- **Toggle:** *Project option* (`video=50/60`; the apps' Settings row "Video mode", 60 Hz by default), not DX.
- **Sources:** [PORTING], [ARCH] "Video timing: the field", [tcrf-dx], [srf-809151]

#### M4. Load times
*Medium.*
- Longer on DC; GC and PC faster; PC 2004 nearly instant.
- **Toggle:** *N/A*.
- **Sources:** [st-5183], [tcrf-dx]

---

## 7. Visual (brief)

None of these is toggle material (DX assets or renderer); a DC-code port has the DC look by default.

| # | Difference | Conf. | Sources |
|---|---|---|---|
| V1 | Lighting: DC uses the palette-based "Lantern" lighting (per-level palettes, day/evening/night tints, palette changes inside a level such as Sky Deck's altitude, lit windows and signs). DX uses up to four plain lights and baked vertex colours: flatter, time of day hard to read on PC, Big's Ice Cap in daytime. | high | [dcy-light], [dcy-ss], [dcy-ic], [tcrf-dx], [srf-1073961] |
| V2 | Transparency and water: DC sorts transparency per pixel; DX has sorting glitches (mirror halls, windows, lights, particles). DC water has a consistent blend and a blue underwater tint; GC adds wavy distortion, PC has neither, fields get an additive green water texture. | high | [srf-1074076], [dcy-transp], [dcy-water], [dcy-lw], [sc-56] |
| V3 | Fog and draw distance: shorter draw distance and pop-in in DX; Final Egg's lower area visible; no fog in GC Speed Highway and Red Mountain; PC fog starts too close. | medium | [dcy-fe], [dcy-sh], [dcy-rm], [dcy-eggc] |
| V4 | Characters: DC low-poly models; Sonic's rainbow rolling trail, Tails' semi-transparent extra tails, Knuckles' claw shine, Super Sonic's reflection, Gamma's transparent chest shield, glowing eyes. DX: SA2-style models (jump and ball still DC), a purple trail, opaque tails, flat Super Sonic. | high | [dcy-models], [tcrf-dx], [st-guide] |
| V5 | Sonic at top speed: every DC release stretches his feet; only JP 1.0 adds the blur. DX removed both (leftover code shows a yellow sole). | high | [tcrf-ver], [dcy-models], [ss-jp] |
| V6 | The Chaos Emerald shine in some stages is gone on GC. | low | [tcrf-dx] |
| V7 | Dreamcast posters, consoles and button prompts removed in DX. | medium | [gamer], [tcrf-dx], [pkr-gc] |

---

## 8. DX-only and DC-only content (brief)

Not toggle material: additions need DX's own code and assets; DC-only content stays as it is.

**Added in DX**
- **Mission Mode:** 60 missions found as Mission Cards in the fields, unlocked per character after
  their story; mission timers reset when you leave the area. High. [dcy-extra], [ss-52486],
  [wiki-dx], [st-2272]
- **Metal Sonic:** playable in Trial after all 130 emblems; Sonic's stages only; a model swap. On DC
  the emblems unlock nothing. High. [dcy-extra], [ss-52486], [st-2272], [wiki-sa]
- **Game Gear collection:** GC and PC 2004 only, unlocked by emblem and mission counts (the
  schedules differ between guides). Medium. [dcy-extra], [wiki-dx], [gamepressure-better]
- **Cream** flies through Station Square after story cutscenes. High. [dcy-extra], [gamer]
- **Field maps** in the pause menu (U1). [dcy-extra]
- **Achievements and leaderboards** (Steam, 360, PS3); Mission Mode and Metal Sonic were paid DLC
  on 360 and PS3. Medium. [dcy-extra], [wiki-sa], [nwr]
- **GBA Tiny Chao Garden** link on GC (C2).

**DC-only, missing from DX**
- **Downloadable events** (Internet or VMU, many triggered by the clock): launch-party balloons
  (9/9/99), Halloween in Twinkle Park, Christmas trees with a NiGHTS tune, a race and treasure hunt
  with real prizes, a New Year ring event, Samba GP for Twinkle Circuit (4/27/00); in Europe, the
  Reebok Sonic Speed Challenge (Dec 1999 to Jan 2000). The PAL disc has the hooks; the events need
  their VMU files. Medium to high. [retrodaze], [dcy-extra], [st-2272], [pkr-dlc], [moddb-dlc],
  [st-4302]
- **Online Chao Daycare, online Black Market, web tips; VMU Chao Adventure** (C2).

---

## 9. Bug fixes

### 9.1 DC bugs fixed in DX
- **F1.** In Tails' story, his "Whoah!" uses Sonic's voice on DC; fixed in DX. Medium. [dcy-sound]
- **F2.** Fake walls and floors (Casinopolis, L7) and rough Egg Carrier pool collision (L18).
- **F3.** Stray looping sounds at act changes (A2): the one worth a patch.
- **F4.** Gamma's permanent night (G3), if it was a bug; PC 2004 brought it back.
- **F5.** Life-icon transparency (U2).

### 9.2 Bugs introduced in DX (never toggle material)
- The 60 fps side effects (G5, L4) and the enemy-spawn bug (L3).
- **Final Egg Act 2:** spin-dashing backwards can drop Sonic through the level; never fixed.
  Medium-low. [dcy-fe]
- **Emerald Coast whale chase:** falling through the floor was reliable on JP 1.0, mostly fixed in
  International, and easy again in DX; reviewers also report Sonic overshooting the zip line.
  Medium. [srf-1074076], [srf-1073961], [ss-review]
- Cutscene-skip glitches (E1); Gamma's Hot Shelter time freeze and the Casinopolis coin fall on GC
  (L17, L9); wrong soundbanks and ocean-sounding Egg Keepers (A5); positional audio bugs (A6);
  transparency glitches (V2); wrongly rotated capsules in the first release (L2); jittery Lost World
  snake (L16).

### 9.3 Dropped: not DC-vs-DX differences
- The Lost World panel glitch from a duplicate SET entry happens in every version.
- Unused content re-enabled by the "Fixes, Adds and Beta Restores" mod exists in both DC and DX data
  ([gb-fab]).
- Super Sonic is not playable in action stages in either game.
- The DC "sewer glitch" around the Light Speed Shoes comes from emulator floating-point bugs or
  badly patched pirate copies, not the retail game ([dcy-misc], [dcy-emu]). Relevant to the app's
  exactness, not to a DX option.
- Speedrun boards treat the DC as a separate game (not a game difference).

---

## 10. Differences between Dreamcast releases

#### R1. Which Dreamcast build DX is based on
*Disputed; medium.*
- TCRF's Version Differences page (excerpt) and the Sonic Retro wiki: DX started from the 1999
  International/Western build. A Sonic Retro forum post: the GC port started from the JP 1998 build
  and gained some International fixes (its evidence: the JP-era whale-chase fall is back). A fan wiki:
  mostly the first US edition, with some International changes and old bugs back. Some DX changes
  match neither release, and prerelease leftovers exist.
- **Verdict:** mostly 1999-era International code with regressions. Treat DX as a hybrid; do not
  assume DX = PAL plus extras.
- **Sources:** [tcrf-ver], [sr-gxse], [srf-1074076], [upc-dx]

#### R2. JP 1.0 (December 1998) vs International (1999; PAL v1.003 is on this side)
*Low to medium (mostly one forum thread).*
- International fixed many programming errors, especially in the camera and collision. JP 1.0 has a
  looser camera with more angles that clips more; it lets you stand on the Station Square vendor
  (and use him to clip the Emerald Coast gate), jump into Big's sewer area and fall through the
  whale-chase floor.
- JP 1.0 has no language menu, no Emblem results menu, a Trial list in internal order (International:
  story order), a static title screen, a neon cowgirl sign in Casinopolis, the top-speed blur (V5),
  pinball tables without a ball counter, a narrower Lost World path, different Final Egg 2 springs,
  differently placed race-stadium Omochao, and "Robotnik" in Hedgehog Hammer.
- JP 1.0 cutscenes: Gamma's hands pass through the button that frees Amy; a faster police-car zoom;
  a different Tails close-up and Sonic expression.
- Music: the full-rate claim (A7).
- **Sources:** [ss-jp], [srf-1074076], [srf-1074377], [tcrf-ver], [wiki-sa], [dcy-pcfix], [st-2272]

#### R3. US 1.0, later US and European builds, Limited Edition
*Medium.*
- JP and US 1.0 have a static title; US 1.1 and the European build add a ripple and shine, and
  International its subtitle.
- The Limited Edition (rental, July 1999) has its own title screen and a save file incompatible with
  the JP release.
- PAL: the 50/60 Hz choice (M3) and the Reebok challenge (section 8).
- No source compares PAL v1.003 with US v1.005 gameplay.
- **Sources:** [tcrf-ver], [tcrf-le], [wiki-sa], [retrodaze]

---

## 11. Unverified leads

Check these in the DC code (or in DX) before relying on them.

| # | Lead | What is known | How to check | Sources |
|---|---|---|---|---|
| Q1 | Music at death | A modder asked for the music to stop again at field changes and at death, implying the DC stops it at death and DX does not. | StopMusic callers on death and restart; DX by ear. | [srf-922299] |
| Q2 | Events that restart the same song | A DC patch keeps the song playing through Super Sonic's story events; DX unknown. | The event music calls; DX by ear. | [srf-1111158] |
| Q3 | Y button outside Chao Gardens | The DC has some Y function there that DX lost (a mod restores it); what it does is unknown. | The DC input code. | [pkr-log] |
| Q4 | Light Speed Dash reach | G7. | Compare the dash code and ring paths. | [pkr-log] |
| Q5 | Timer past 100 minutes | DC: the display stops at 99:59.99, the timer goes on to about 127 minutes, result screens wrap. DX unknown. | Stage timer `8C752B28` width. | [sc-timer], [sc-158] |
| Q6 | Pause tricks | On GC, pausing on the right frame skips loading some hitboxes (Lost World doors); DC unknown. In DX, Tails' race bar stays visible while paused. | Replay test on the app. | [tas-9410], [sc-56], [tcrf-dx] |
| Q7 | Gamma's hitbox shrink in Hot Shelter | A GC out-of-bounds trick; no DC comparison. | Replay test. | [sda-1760] |
| Q8 | Story-mode 10 s penalty and the soft-reset trick | DX PC: first clears often end in a load zone and add 10 s; a soft reset avoids it. Said not to work on DC. | Not a toggle candidate. | [src-te14c], [tas-356270] |
| Q9 | Chao health and death | One excerpt says DC Chao have health and can die from abuse, DX Chao cannot. A spot check found nothing. | The DC Chao code. | [tcrf-dx] |
| Q10 | Chao Race rules | C3. | Compare race results. | [ss-review] |
| Q11 | Fan Chao list | Swimming animals, evolution speed, emotion balls. | - | [st-better] |
| Q12 | Everything else | Knuckles' radar and hints, Tails' race AI, Big's fishing, Perfect Chaos ring drain, boss health, lives, continues, score: nothing documented as different. | - | all passes |
| Q13 | Hidden objects | A hidden ring behind City Hall on GC; the burger-shop emblem visibility. | - | [tcrf-dxmain] |

---

## 12. DX port quirks (PC and Steam only)

Not toggle material; listed so they are not mistaken for DX design.

- **P1.** PC 2004 caps near 63 fps, so the game runs about 5% fast (its logic is tied to the frame
  rate); speedrunners use a limiter. Medium. [src-fm9qd], [src-4rjk5], [src-6s4lq], [st-63]
- **P2.** PC: Sky Chase acceleration scales with the resolution, some enemies stop firing, and the
  reticle's hit area stays at 640x480; Leon's visibility test is also 640x480. Medium.
  [dcy-skychase], [dcy-issues]
- **P3.** PC 2004: the chosen camera mode should reset on zone changes and deaths but the code is
  broken. Medium. [src-pwvwo], [src-7o2h7]
- **P4.** PC 2004: reduced stick sensitivity (G6), only player 1 rumbles, WMA music and voices (A7),
  very quiet ambience. Steam: ambience too loud, 3D sound broken. Medium. [dcy-sound], [dcy-misc],
  [srf-1074377]
- **P5.** PC: no Party Race, no Chao Adventure or GBA link; no Egg Hornet digging rotation (B3).
  Medium. [dcy-chao], [pkr-gc]

---

## 13. Top toggle candidates

The differences most worth offering as DX-style options, ordered by how much a DX player would
notice them. Every one must be a logged config key, off by default, so replays stay exact.

| Rank | Difference | When a DX player notices it | Toggle | Implementation note |
|---|---|---|---|---|
| 1 | G4: 60 fps gameplay | Every second of play | Project option | The fps60 work (draw every step, logged fallback to 30). For a DC-exact 60, gate the ~22 draw-side state updates to every other step; otherwise DX's double-speed effects (G5) appear. |
| 2 | G2: field music continues through doors | Every area change in the fields | Patch (small) | A prototype existed (G2). Skip StopMusic and the PlayMusic restart when the new area's song is the current one, keep the ADX stream fed through the load, cover every field, not only Station Square. |
| 3 | E1: skippable cutscenes | Every cutscene, especially on replays | Patch (large) | DC events have no skip code. Add a Start check in the event runner that jumps to the event's end and applies its end state (flags, positions, music); test every event. |
| 4 | G1: rings reset at bosses and fields | Every boss fight | Patch (tiny) | Extend the level-start check `8C04E3AA` to call ResetRings `8C089FB4` for levels 15-25 (and fields, if DX does). Confirm DX's exact rule first. |
| 5 | K1: manual camera | Constantly, for players used to it | Patch (large) | A new free-camera mode on the New 3DS C-stick plus the pause-menu switch. Map the DC camera mode table first. |
| 6 | A2: looping sounds stop at act and event changes | Stray wind or reverb in a few places | Patch (small) | Call the stop-looping-sound routine correctly on an act change, as Woofmute's DC patch does. |
| 7 | A1: lower-pitched ring, monitor and emblem sounds | Every ring | Patch (small) | A pitch offset on those sound requests. Only if the DX version has it (documented for GC; check Steam). |
| 8 | G3: Gamma's fields not stuck at night | After Gamma's story | Patch (small) | Probably unnecessary: PC 2004 (and likely Steam) behave like the DC. |
| 9 | L1, L2, L10 and friends: DX collision, object and camera layouts, capsule tilt, death lines | Speedrunners and explorers | DX data | Only from DX files converted to DC formats (a player's own copy; never shipped). Large; never ship DX files. |
| 10 | U1: field map in the pause menu | When lost in a field | DX data | Needs map art; the project's rule is the game's own assets, so only with user-supplied DX art. |
| - | G6: stick response | Movement feel | App setting | Not a DX mode: keep the DC's full range and offer circle-pad dead zone and curve settings. |

Not candidates: the DX bugs (G5, L3, L4, section 9.2), the Chao system (C1-C4), and the DX-only
content (section 8).

---

## Sources

Project sources: [ARCH] = `docs/ARCHITECTURE.md`; [PORTING] = `docs/design/README.md`.

| Key | What | URL |
|---|---|---|
| dcy-issues | Dreamcastify: issues with SADX enhancements | https://dreamcastify.unreliable.network/index.php/issues-with-sadx-enhancements/ |
| dcy-emu | Dreamcastify: emulating Sonic Adventure | https://dreamcastify.unreliable.network/index.php/emulating-sonic-adventure-is-this-a-good-or-a-bad-idea/ |
| dcy-sound | Dreamcastify: sound and music downgrades | https://dreamcastify.unreliable.network/index.php/sound-and-music-quality-downgrades/ |
| dcy-extra | Dreamcastify: SADX vs SA1 extra content | https://dreamcastify.unreliable.network/index.php/sadx-vs-sa1-extra-content/ |
| dcy-misc | Dreamcastify: miscellaneous | https://dreamcastify.unreliable.network/index.php/miscellaneous/ |
| dcy-chao | Dreamcastify: Chao Garden | https://dreamcastify.unreliable.network/index.php/chao-garden-downgrades/ |
| dcy-boss | Dreamcastify: bosses | https://dreamcastify.unreliable.network/index.php/boss-downgrades/ |
| dcy-models | Dreamcastify: character models | https://dreamcastify.unreliable.network/index.php/character-model-downgrades/ |
| dcy-skychase | Dreamcastify: Sky Chase | https://dreamcastify.unreliable.network/index.php/sky-chase-downgrades/ |
| dcy-ec | Dreamcastify: Emerald Coast | https://dreamcastify.unreliable.network/index.php/emerald-coast-downgrades/ |
| dcy-wv | Dreamcastify: Windy Valley | https://dreamcastify.unreliable.network/index.php/windy-valley-downgrades/ |
| dcy-tp | Dreamcastify: Twinkle Park | https://dreamcastify.unreliable.network/index.php/twinkle-park-downgrades/ |
| dcy-sh | Dreamcastify: Speed Highway | https://dreamcastify.unreliable.network/index.php/speed-highway-downgrades/ |
| dcy-rm | Dreamcastify: Red Mountain | https://dreamcastify.unreliable.network/index.php/red-mountain-downgrades/ |
| dcy-sd | Dreamcastify: Sky Deck | https://dreamcastify.unreliable.network/index.php/sky-deck-downgrades/ |
| dcy-lw | Dreamcastify: Lost World | https://dreamcastify.unreliable.network/index.php/lost-world-downgrades/ |
| dcy-ic | Dreamcastify: Ice Cap | https://dreamcastify.unreliable.network/index.php/ice-cap-downgrades/ |
| dcy-cas | Dreamcastify: Casinopolis | https://dreamcastify.unreliable.network/index.php/casinopolis-downgrades/ |
| dcy-fe | Dreamcastify: Final Egg | https://dreamcastify.unreliable.network/index.php/final-egg-downgrades/ |
| dcy-hs | Dreamcastify: Hot Shelter | https://dreamcastify.unreliable.network/index.php/hot-shelter-downgrades/ |
| dcy-ss | Dreamcastify: Station Square | https://dreamcastify.unreliable.network/index.php/station-square-downgrades/ |
| dcy-mr | Dreamcastify: Mystic Ruins | https://dreamcastify.unreliable.network/index.php/mystic-ruins-downgrades/ |
| dcy-eggc | Dreamcastify: Egg Carrier | https://dreamcastify.unreliable.network/index.php/egg-carrier-downgrades/ |
| dcy-light | Dreamcastify: lighting | https://dreamcastify.unreliable.network/index.php/lighting-downgrades/ |
| dcy-water | Dreamcastify: SA1 vs SADX water | https://dreamcastify.unreliable.network/index.php/sa1-vs-sadx-water/ |
| dcy-transp | Dreamcastify: transparency issues | https://dreamcastify.unreliable.network/index.php/transparency-issues/ |
| dcy-pcfix | Dreamcastify: fixing the PC version | https://dreamcastify.unreliable.network/index.php/fixing-the-pc-version-of-sadx/ |
| pkr-log | PkR, Dreamcast Conversion changelog | https://dcmods.unreliable.network/owncloud/data/PiKeyAr/files/Changelog.txt |
| pkr-gc | PkR, SADX GameCube project: PC vs GC differences | https://dcmods.unreliable.network/index.php/2023/11/05/introducing-sadx-gamecube-project-overview-of-differences-between-sadx-pc-and-gamecube/ |
| pkr-dlc | PkR, Dreamcast DLC mod | https://gitlab.com/PiKeyAr/sadx-dreamcast-dlc |
| moddb-missing | ModDB: Dreamcast Conversion, what's still missing | https://www.moddb.com/mods/sadx-dreamcast-conversion/news/whats-still-missing-and-help-needed |
| moddb-dlc | ModDB: Dreamcast DLCs playable in SADX | https://www.moddb.com/mods/sadx-dreamcast-conversion/news/dreamcast-exclusive-dlcs-now-playable-in-sadx-pc |
| moddb-so3 | ModDB: Sound Overhaul 3 | https://www.moddb.com/mods/sadx-dreamcast-conversion/news/sound-overhaul-3-release |
| modloader-changes | SADX Mod Loader changes | https://raw.githubusercontent.com/X-Hax/sadx-mod-loader/master/CHANGES.md |
| input-mod | SonicFreak94's SADX Input Mod | https://github.com/SonicFreak94/sadx-input-mod |
| gb-fab | GameBanana: Fixes, Adds and Beta Restores | https://gamebanana.com/mods/49976 |
| gamepressure-better | BetterSADX mod page | https://www.gamepressure.com/download/sonic-adventure-dx-bettersadx-v447-mod/zcf21c |
| tcrf-dx | TCRF: SADX (GC) changes from the Dreamcast version (search excerpts only) | https://tcrf.net/Sonic_Adventure_DX:_Director%27s_Cut_(GameCube)/Changes_from_the_Dreamcast_Version |
| tcrf-dxmain | TCRF: SADX (GC) main page (excerpts) | https://tcrf.net/Sonic_Adventure_DX:_Director%27s_Cut_(GameCube) |
| tcrf-ver | TCRF: Sonic Adventure (DC) version differences (excerpts) | https://new.tcrf.net/Sonic_Adventure_%28Dreamcast%29/Version_Differences |
| tcrf-le | TCRF: Limited Edition | https://tcrf.net/Proto:Sonic_Adventure_(Dreamcast)/Limited_Edition |
| tcrf-preview | TCRF: SADX preview build | https://tcrf.net/Proto:Sonic_Adventure_DX:_Director%27s_Cut_(GameCube)/Preview |
| sr-cmp | Sonic Retro: Sonic Adventure comparisons (excerpts) | https://info.sonicretro.org/Sonic_Adventure/Comparisons |
| sr-dx | Sonic Retro: SADX (excerpts) | https://info.sonicretro.org/Sonic_Adventure_DX:_Director%27s_Cut |
| sr-gxse | Sonic Retro: SADX via its game ID (excerpt) | https://info.sonicretro.org/GXSE |
| sr-chao | Sonic Retro: Chao garden (excerpts) | https://info.sonicretro.org/Chao_garden |
| srf-1073961 | Sonic Retro forum: is SADX different in gameplay? | https://forums.sonicretro.org/posts/1073961 |
| srf-1074076 | Sonic Retro forum: same thread | https://forums.sonicretro.org/posts/1074076 |
| srf-1074126 | Sonic Retro forum: same thread | https://forums.sonicretro.org/goto/post?id=1074126 |
| srf-1074377 | Sonic Retro forum: same thread | https://forums.sonicretro.org/posts/1074377 |
| srf-1111158 | Sonic Retro forum: Woofmute's DC patches (VSyncADX) | https://forums.sonicretro.org/goto/post?id=1111158 |
| srf-1111202 | Sonic Retro forum: same thread | https://forums.sonicretro.org/goto/post?id=1111202 |
| srf-922299 | Sonic Retro forum: Dreamcast Conversion thread | https://forums.sonicretro.org/goto/post?id=922299 |
| srf-809151 | Sonic Retro forum: prototype footage frame rate | https://forums.sonicretro.org/posts/809151 |
| srf-936814 | Sonic Retro forum: subtitle fonts | https://forums.sonicretro.org/posts/936814 |
| srf-25301 | Sonic Retro forum: item capsule rotation | https://forums.sonicretro.org/index.php?showtopic=25301 |
| srf-p140 | Sonic Retro forum: SADX/SA1 modding, page 140 | https://forums.sonicretro.org/threads/sadx-sa1-hacking-modding.17091/page-140 |
| sc-158 | Sonic Center: Marth's DC vs GC differences guide | https://www.soniccenter.org/guides/sonic_adventure_dx/guide158 |
| sc-56 | Sonic Center: glitch guide (DC vs GC) | https://www.soniccenter.org/guides/sonic_adventure_dx/guide56 |
| sc-timer | Sonic Center forum: timer over 100 minutes | https://www.soniccenter.org/forum/index.php/topic,2047.msg20931.html |
| ss-jp | Sonic Stadium forum: JP 1998 vs 1999 International | https://www.sonicstadium.org/forums/topic/21213-sonic-adventure-jp-1998-vs-1999-international |
| ss-52486 | Sonic Stadium (old): SADX article | https://old.sonicstadium.org/?p=52486 |
| ss-review | Sonic Stadium: SADX review (archive) | https://www.sonicstadium.org/timewarp/v7/games-v7/g_sadx/review/ |
| ss-review2 | Sonic Stadium: SADX review | https://www.sonicstadium.org/news/features/reviews/sonic-adventure-dx-directors-cut/ |
| st-2272 | Steam discussion: SA1 vs SADX content | https://steamcommunity.com/app/71250/discussions/0/2272575584124947872 |
| st-better | Steam BetterSADX group: differences list | https://steamcommunity.com/groups/BetterSADX/discussions/0/2275953283830862538 |
| st-3163 | Steam discussion: DC vs DX | https://steamcommunity.com/app/71250/discussions/0/3163190952003224762 |
| st-5822 | Steam discussion: music at area changes | https://steamcommunity.com/app/71250/discussions/0/5822622429935477192 |
| st-5183 | Steam discussion: DC vs DX | https://steamcommunity.com/app/71250/discussions/0/5183064363546303414/ |
| st-4302 | Steam discussion: DC DLC | https://steamcommunity.com/app/71250/discussions/0/4302599226622995291 |
| st-guide | Steam guide: SADX versions | https://steamcommunity.com/sharedfiles/filedetails/?id=2523401189 |
| st-63 | Steam BetterSADX group: frame rate | https://steamcommunity.com/groups/BetterSADX/discussions/0/2245552086114858471 |
| src-4rjk5 | speedrun.com SADX forum (excerpts) | https://www.speedrun.com/sadx/forums/4rjk5 |
| src-fm9qd | speedrun.com post: 63 fps (excerpts) | https://www.speedrun.com/post/fm9qd |
| src-6s4lq | speedrun.com SADX resource (excerpts) | https://www.speedrun.com/sadx/resources/6s4lq |
| src-te14c | speedrun.com SADX guide: 10 s penalty (excerpts) | https://www.speedrun.com/sadx/guides/te14c |
| src-pwvwo | speedrun.com SADX guide: camera fix (excerpts) | https://www.speedrun.com/sadx/guides/pwvwo |
| src-7o2h7 | speedrun.com post: camera fix (excerpts) | https://www.speedrun.com/post/7o2h7 |
| tas-9410 | TASVideos submission 9410 | https://tasvideos.org/9410S |
| tas-356270 | TASVideos forum post | https://tasvideos.org/Forum/Posts/356270 |
| sda-1760 | Speed Demos Archive run 1760 | https://queue.speeddemosarchive.com/runstatus/1760 |
| wiki-sa | Wikipedia: Sonic Adventure | https://en.wikipedia.org/wiki/Sonic_Adventure |
| wiki-dx | Wikipedia: Sonic Adventure DX | https://en.wikipedia.org/wiki/Sonic_Adventure_DX:_Director%27s_Cut |
| upc-dx | Ultimate Pop Culture wiki: SADX (excerpts) | https://ultimatepopculture.fandom.com/wiki/Sonic_Adventure_DX:_Director%27s_Cut |
| strategywiki | StrategyWiki: SADX gameplay (excerpts) | https://strategywiki.org/wiki/Sonic_Adventure_DX:_Director%27s_Cut/Gameplay |
| gamer | TheGamer: DC vs re-release comparison | https://www.thegamer.com/sonic-adventure-dreamcast-rerelease-difference-comparison/ |
| nwr | Nintendo World Report: SADX review | https://www.nintendoworldreport.com/review/4103 |
| retrodaze | Retro-Daze: Sonic Adventure DLC article | https://retro-daze.org/site/article/9658 |
| chaoisland | Chao Island: Chao system generations | https://chao-island.com/guides/sonic-adventure-2/version-differences/generations |
| chaoisland-races | Chao Island: Chao Races (SADX) | https://chao-island.com/wiki/Chao_Races_(SADX) |

[ARCH]: ARCHITECTURE.md
[PORTING]: design/README.md
[dcy-issues]: https://dreamcastify.unreliable.network/index.php/issues-with-sadx-enhancements/
[dcy-emu]: https://dreamcastify.unreliable.network/index.php/emulating-sonic-adventure-is-this-a-good-or-a-bad-idea/
[dcy-sound]: https://dreamcastify.unreliable.network/index.php/sound-and-music-quality-downgrades/
[dcy-extra]: https://dreamcastify.unreliable.network/index.php/sadx-vs-sa1-extra-content/
[dcy-misc]: https://dreamcastify.unreliable.network/index.php/miscellaneous/
[dcy-chao]: https://dreamcastify.unreliable.network/index.php/chao-garden-downgrades/
[dcy-boss]: https://dreamcastify.unreliable.network/index.php/boss-downgrades/
[dcy-models]: https://dreamcastify.unreliable.network/index.php/character-model-downgrades/
[dcy-skychase]: https://dreamcastify.unreliable.network/index.php/sky-chase-downgrades/
[dcy-ec]: https://dreamcastify.unreliable.network/index.php/emerald-coast-downgrades/
[dcy-wv]: https://dreamcastify.unreliable.network/index.php/windy-valley-downgrades/
[dcy-tp]: https://dreamcastify.unreliable.network/index.php/twinkle-park-downgrades/
[dcy-sh]: https://dreamcastify.unreliable.network/index.php/speed-highway-downgrades/
[dcy-rm]: https://dreamcastify.unreliable.network/index.php/red-mountain-downgrades/
[dcy-sd]: https://dreamcastify.unreliable.network/index.php/sky-deck-downgrades/
[dcy-lw]: https://dreamcastify.unreliable.network/index.php/lost-world-downgrades/
[dcy-ic]: https://dreamcastify.unreliable.network/index.php/ice-cap-downgrades/
[dcy-cas]: https://dreamcastify.unreliable.network/index.php/casinopolis-downgrades/
[dcy-fe]: https://dreamcastify.unreliable.network/index.php/final-egg-downgrades/
[dcy-hs]: https://dreamcastify.unreliable.network/index.php/hot-shelter-downgrades/
[dcy-ss]: https://dreamcastify.unreliable.network/index.php/station-square-downgrades/
[dcy-mr]: https://dreamcastify.unreliable.network/index.php/mystic-ruins-downgrades/
[dcy-eggc]: https://dreamcastify.unreliable.network/index.php/egg-carrier-downgrades/
[dcy-light]: https://dreamcastify.unreliable.network/index.php/lighting-downgrades/
[dcy-water]: https://dreamcastify.unreliable.network/index.php/sa1-vs-sadx-water/
[dcy-transp]: https://dreamcastify.unreliable.network/index.php/transparency-issues/
[dcy-pcfix]: https://dreamcastify.unreliable.network/index.php/fixing-the-pc-version-of-sadx/
[pkr-log]: https://dcmods.unreliable.network/owncloud/data/PiKeyAr/files/Changelog.txt
[pkr-gc]: https://dcmods.unreliable.network/index.php/2023/11/05/introducing-sadx-gamecube-project-overview-of-differences-between-sadx-pc-and-gamecube/
[pkr-dlc]: https://gitlab.com/PiKeyAr/sadx-dreamcast-dlc
[moddb-missing]: https://www.moddb.com/mods/sadx-dreamcast-conversion/news/whats-still-missing-and-help-needed
[moddb-dlc]: https://www.moddb.com/mods/sadx-dreamcast-conversion/news/dreamcast-exclusive-dlcs-now-playable-in-sadx-pc
[moddb-so3]: https://www.moddb.com/mods/sadx-dreamcast-conversion/news/sound-overhaul-3-release
[modloader-changes]: https://raw.githubusercontent.com/X-Hax/sadx-mod-loader/master/CHANGES.md
[input-mod]: https://github.com/SonicFreak94/sadx-input-mod
[gb-fab]: https://gamebanana.com/mods/49976
[gamepressure-better]: https://www.gamepressure.com/download/sonic-adventure-dx-bettersadx-v447-mod/zcf21c
[tcrf-dx]: https://tcrf.net/Sonic_Adventure_DX:_Director%27s_Cut_(GameCube)/Changes_from_the_Dreamcast_Version
[tcrf-dxmain]: https://tcrf.net/Sonic_Adventure_DX:_Director%27s_Cut_(GameCube)
[tcrf-ver]: https://new.tcrf.net/Sonic_Adventure_%28Dreamcast%29/Version_Differences
[tcrf-le]: https://tcrf.net/Proto:Sonic_Adventure_(Dreamcast)/Limited_Edition
[tcrf-preview]: https://tcrf.net/Proto:Sonic_Adventure_DX:_Director%27s_Cut_(GameCube)/Preview
[sr-cmp]: https://info.sonicretro.org/Sonic_Adventure/Comparisons
[sr-dx]: https://info.sonicretro.org/Sonic_Adventure_DX:_Director%27s_Cut
[sr-gxse]: https://info.sonicretro.org/GXSE
[sr-chao]: https://info.sonicretro.org/Chao_garden
[srf-1073961]: https://forums.sonicretro.org/posts/1073961
[srf-1074076]: https://forums.sonicretro.org/posts/1074076
[srf-1074126]: https://forums.sonicretro.org/goto/post?id=1074126
[srf-1074377]: https://forums.sonicretro.org/posts/1074377
[srf-1111158]: https://forums.sonicretro.org/goto/post?id=1111158
[srf-1111202]: https://forums.sonicretro.org/goto/post?id=1111202
[srf-922299]: https://forums.sonicretro.org/goto/post?id=922299
[srf-809151]: https://forums.sonicretro.org/posts/809151
[srf-936814]: https://forums.sonicretro.org/posts/936814
[srf-25301]: https://forums.sonicretro.org/index.php?showtopic=25301
[srf-p140]: https://forums.sonicretro.org/threads/sadx-sa1-hacking-modding.17091/page-140
[sc-158]: https://www.soniccenter.org/guides/sonic_adventure_dx/guide158
[sc-56]: https://www.soniccenter.org/guides/sonic_adventure_dx/guide56
[sc-timer]: https://www.soniccenter.org/forum/index.php/topic,2047.msg20931.html
[ss-jp]: https://www.sonicstadium.org/forums/topic/21213-sonic-adventure-jp-1998-vs-1999-international
[ss-52486]: https://old.sonicstadium.org/?p=52486
[ss-review]: https://www.sonicstadium.org/timewarp/v7/games-v7/g_sadx/review/
[ss-review2]: https://www.sonicstadium.org/news/features/reviews/sonic-adventure-dx-directors-cut/
[st-2272]: https://steamcommunity.com/app/71250/discussions/0/2272575584124947872
[st-better]: https://steamcommunity.com/groups/BetterSADX/discussions/0/2275953283830862538
[st-3163]: https://steamcommunity.com/app/71250/discussions/0/3163190952003224762
[st-5822]: https://steamcommunity.com/app/71250/discussions/0/5822622429935477192
[st-5183]: https://steamcommunity.com/app/71250/discussions/0/5183064363546303414/
[st-4302]: https://steamcommunity.com/app/71250/discussions/0/4302599226622995291
[st-guide]: https://steamcommunity.com/sharedfiles/filedetails/?id=2523401189
[st-63]: https://steamcommunity.com/groups/BetterSADX/discussions/0/2245552086114858471
[src-4rjk5]: https://www.speedrun.com/sadx/forums/4rjk5
[src-fm9qd]: https://www.speedrun.com/post/fm9qd
[src-6s4lq]: https://www.speedrun.com/sadx/resources/6s4lq
[src-te14c]: https://www.speedrun.com/sadx/guides/te14c
[src-pwvwo]: https://www.speedrun.com/sadx/guides/pwvwo
[src-7o2h7]: https://www.speedrun.com/post/7o2h7
[tas-9410]: https://tasvideos.org/9410S
[tas-356270]: https://tasvideos.org/Forum/Posts/356270
[sda-1760]: https://queue.speeddemosarchive.com/runstatus/1760
[wiki-sa]: https://en.wikipedia.org/wiki/Sonic_Adventure
[wiki-dx]: https://en.wikipedia.org/wiki/Sonic_Adventure_DX:_Director%27s_Cut
[upc-dx]: https://ultimatepopculture.fandom.com/wiki/Sonic_Adventure_DX:_Director%27s_Cut
[strategywiki]: https://strategywiki.org/wiki/Sonic_Adventure_DX:_Director%27s_Cut/Gameplay
[gamer]: https://www.thegamer.com/sonic-adventure-dreamcast-rerelease-difference-comparison/
[nwr]: https://www.nintendoworldreport.com/review/4103
[retrodaze]: https://retro-daze.org/site/article/9658
[chaoisland]: https://chao-island.com/guides/sonic-adventure-2/version-differences/generations
[chaoisland-races]: https://chao-island.com/wiki/Chao_Races_(SADX)

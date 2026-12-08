# Dreamcast and DX differences

Sonic Adventure 3DS runs the Dreamcast program, so it plays like the Dreamcast PAL v1.003 release, glitches included.
Sonic Adventure DX (GameCube 2003, PC 2004, the 2010 re-releases) changed a lot. This page lists the differences that
matter for this port: what the app already offers, and which DX behaviours could become options.

The first table below lists what the app already does. Any further DX behaviour would change the game, so it would have to
be a logged config key, off by default, with every check passing with it off.

## Already in the app

| Difference | Dreamcast | DX | In the app |
|---|---|---|---|
| Cutscene skipping | Story cutscenes can't be skipped | START skips cutscenes, START or A movies | After a warp, START skips almost every cutscene and START or A every movie. On your own save every movie but the Egg Carrier's, and at most the first scene of Sonic's, Tails', Knuckles', Amy's and Big's story, when the saved story state matches a proven context (`skip_cutscenes`, `skip_movies`; [design/scene-skip.md](design/scene-skip.md)) |
| Frame rate | Gameplay runs 60 logic steps a second but draws 30 | Gameplay drawn at 60 | The PC runner has a 60 fps mode for its checks ([design/fps60.md](design/fps60.md)); the 3DS apps don't, the console can't hold 30 yet |
| 50/60 Hz | PAL asks at start; 50 Hz adds make-up steps to keep the pace | PAL GameCube runs at 50 | `video=60` by default, `video=50` in Settings |
| Ring counter in the fields | Shown for a moment after a pickup | | Always shown on the bottom screen (`bottom_rings`) |

## Candidates for a DX option

In the order a DX player would notice them. Each would be a small game-code patch.

| Difference | Dreamcast | DX | Patch |
|---|---|---|---|
| Field music at area doors | Stops and restarts from the beginning in the new area | Keeps playing | Skip the stop and the restart when the new area plays the same song, and keep the music stream fed through the load |
| Rings at bosses and fields | Reset only at the start of action stages, Twinkle Circuit and Sand Hill, so a stage's rings carry into the field and the next boss | Reset at boss fights and on return to the fields | Extend the level-start check to reset rings for bosses (levels 15 to 25) and, if DX does, fields. Check DX's exact rule first |
| Manual camera | Automatic camera only | A pause-menu switch and a free camera | Large: a new camera mode on the C-stick |
| Looping sounds at act changes | Some loops and reverb tails outlast the change (Ice Cap's wind into act 2) | They stop | Call the game's stop-looping-sound routine correctly on an act change |
| Ring, monitor and emblem sounds | Higher pitch | Lower (documented for GameCube) | A pitch offset on those sounds |

Both the music and the ring behaviour were confirmed in the Dreamcast code.

## Not candidates

- DX's 60 fps side effects: many objects and effects run at double speed (Leon badniks, Sky Deck's spike balls,
  Tails' tails), and some enemies fail to spawn. These are DX bugs.
- Anything that needs DX's own files: collision, object and camera layouts, models, lighting, sounds, Mission Mode,
  Metal Sonic, the Chao system of Sonic Adventure 2. This project never ships them.
- Stick response is an input setting of the app, not a DX behaviour; the app keeps the Dreamcast's full range with no
  dead zone.
- Dreamcast-only content (downloadable events, VMU Chao Adventure, online services) stays as the game has it.

## Sources

Community comparisons, mainly Dreamcastify's DX articles, The Cutting Room Floor, the Dreamcast Conversion mod's
changelog, Sonic Retro and speedrun guides, checked against the Dreamcast code where this page says so.

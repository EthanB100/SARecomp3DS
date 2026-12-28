# Changelog

## 0.5.2 - 2026-12-28

This version was played on a New 3DS XL for about ten minutes: with the 3D slider up the menus and the character select,
Sonic's story in the Mystic Ruins and Station Square with five saves, the start of Ice Cap 3 as Sonic, and the fight
with Chaos 4 as Tails, partly in 3D. After a new start the game loaded the last save as it was written. Before it, a
test version was played for about ten minutes: the fight with Chaos 4 as Tails, Sky Deck 3 as Sonic and Twinkle Park 3
as Amy. The hardware test of this version replayed a recording of five places on that console, and at all 41 checkpoints
the game stood where it stands on the PC. The rest of what follows was checked on the PC, some of it in an emulator too.

**Changed**

- **The 3D is deeper.** What 0.5.1 had as the switch "Stronger 3D" is now simply how the 3D slider works, at every height
  of it: 1.4 times as deep as 0.5.1 with the switch off, the character select included. The switch is gone from
  Settings. If it strains your eyes, lower the slider: a little above the middle you have what used to be the most. All
  the way down the picture is flat, as before, and so is Sky Chase.
- **Of the game's menus only the character select is still in 3D,** in the story and in Trial. 0.5.1 had given depth to
  the title screen and all the pages behind it, and in a test of 0.5.2 the title strained the eyes. The title is flat
  now, and so are those pages and the instruction pages. The logo's shadow, which did not fit the logo in 0.5.1's 3D,
  fits again.
- **"Reset rings at bosses" is now On unless you turn it off.** You start a boss with 0 rings, and those you brought are
  gone, also when you are back in the field after it. Super Sonic still gets his 50 against Perfect Chaos. You keep your
  rings, On or Off:
  - at the three robots that Gamma fights inside a stage: E-103 in Windy Valley, E-104 in Red Mountain and E-105 in Hot
    Shelter;
  - in the fights between two characters, such as Sonic against Knuckles;
  - from one boss to the next in Trial.

  The original game lets you keep your rings at every boss but Perfect Chaos. To have it that way, turn the setting off:
  hold SELECT, then Settings > Game > Reset rings at bosses. Off stays off from then on. If you had turned it on and off
  again in 0.5.1, turn it off once more: that version did not note the difference.
- **"Keep game speed" leaves out far fewer pictures, and is now On unless you turn it off.** The setting is for places
  where the console cannot keep up. Until now it went down to 20 pictures a second there at once, for at least 5
  seconds. Now it skips single pictures, only as many as it needs. Where even 20 pictures a second are too many for the
  console, the game still slows down, as before.

  Two places on a New 3DS XL, each played once with it On and once Off, 3D slider down: against Chaos 4 as Tails the
  game ran at full speed in 93 of 100 seconds with it On and in 76 with it Off; in Sky Deck 3 as Sonic in 87 and in 82.
  The price is pictures: in Sky Deck 3 there were 28.6 a second instead of 29.2, and against Chaos 4, for 41 seconds with
  the slider up, 27.0 (with it down 29.5, no fewer than with the setting Off). The motion can also be less even where the
  console is only a little late.

  It works only while you play: not in cutscenes or the title's demonstrations, nor in 50 Hz, Sky Chase, Twinkle
  Circuit, the Chao gardens or the Chao races. In some of these it did until now. To turn it off: hold SELECT, then
  Settings > Game > Keep game speed. Off stays off from then on. If you had turned it on and off again in 0.5.1, turn it
  off once more: that version did not note the difference.
- **The parts of Sonic's Casinopolis have names instead of numbers in the Warp menu:** Main hall, Sonic pinball table,
  Nights pinball table and Sewers, in this order. In every other stage, and for every other character, the numbers
  already followed the way through the stage and stay as they were; only Amy's Twinkle Park gets one more (below).
- **A warp to Ice Cap 3 as Sonic begins in the cave, before the snowboard.** You start in the tunnel at the end of Ice
  Cap 2 and run into the wooden barrier with the snowboard yourself, as when you play the stage from its beginning.
  Before, the warp put you on the snowboard at once. If you lose a life or choose Restart in the first part of the
  tunnel, you come back there; further on the game puts you on the snowboard, as it always has.
- **Amy's Twinkle Park has a third section in the Warp menu:** the castle after the hall of mirrors, up to the balloon at
  the end of the stage. The Menu also says section 3 when you get there by playing. If you lose a life or choose Restart
  there, you come back to where the section begins.

**Fixed**

- **The progress bar begins and ends with your character's own part of the stage:**
  - Amy in Twinkle Park: it stood at about a tenth when she reached the hall of mirrors and began again at just over
    half when she came back to the castle. Now it starts empty in each of the three parts and is full at the end of each.
  - Amy in Hot Shelter 1 and Gamma in Emerald Coast, Final Egg and Hot Shelter: it was far from full at the end.
  - Sonic in Final Egg 1 and 2: it stood at 90 and 83 percent for half of the way or more.
  - A save point you pass counts in every section, also on a ride such as the train in Gamma's Hot Shelter. In most
    sections the bar did not see it.
  - It still stands still for a while and then jumps in some places, for example in the hall of mirrors, on that train and
    in Final Egg 1 and 2.
- **The credits can be read in 3D.** With the 3D slider up, the lines of the staff roll lay far behind the picture in the
  middle, their beginnings were cut off at the left, and now and then they jumped for a moment. The staff roll is flat
  now. 0.5.0 and 0.5.1 have the fault. Seen and checked on the PC, in the staff roll that "Ending" on the character
  select opens.
- **The frame rate on the bottom screen could show 0.0 for one second**, once in many hours of play, when the console's
  clock stepped back a little. The game itself was not slower then. Found by reading the program.

**Faster**

Measured on a New 3DS XL with a test version of 0.5.2: the console played the same recording once with the five changes
below and once without them. The table has the main processor's time for a picture, in thousandths of a second; at full
speed a picture may take 33.

| Place | Without | With |
|---|---|---|
| Chaos 4 as Tails | 36.3 | 29.6 |
| Windy Valley 3 as Tails | 28.0 | 22.0 |
| Windy Valley 3 as Tails, holding his spin attack | 46.7 | 37.8 |
| Chaos 4 as Sonic | 30.5 | 27.5 |
| Sky Deck 3 as Sonic | 32.0 | 28.8 |
| Sky Deck 3 as Sonic, charging the Light Speed Dash | 24.9 | 20.7 |
| Twinkle Park 2 as Amy | 29.3 | 28.5 |
| Hot Shelter 3 as Gamma | 36.2 | 34.4 |

In play, with the 3D slider down and "Keep game speed" Off, the fight with Chaos 4 as Tails had 29.4 pictures a second,
where a test version of 0.5.1 had 25.4 (30 is full speed); it ran at full speed in 76 of 100 seconds instead of 4. Sky
Deck 3 as Sonic had 29.2 instead of 28.5, and full speed in 82 of 100 seconds instead of 66. These are single plays by one
person, and no two are the same.

How much of this each change brings is worked out on the PC from the program's own steps, unless the text says
"measured":

- **What lies outside the picture.** Where a whole model lies outside, 0.5.1 left its triangles out only at the very end.
  Now neither its light nor its triangles are worked out. This saves about 1.4 thousandths of a second a picture in Sonic's
  Sky Deck 3, and 0.7 on average over five of the slowest acts.
- **Finding the objects near you.** In every step the game looks through the stage's whole list for those that are near you,
  and in Tails' races for those near the other runner too. Now it passes over the ones that are far away; each object still
  appears at the same moment. This saves about 1.8 thousandths of a second a picture in Tails' Windy Valley, and less
  everywhere else.
- **As Tails.** The game draws him three times in every picture: once as he is, and twice more, see-through, for the blur of
  his turning tails. What lies hidden in the second and third drawing, nearly all of him, is left out now; the tails and
  their blur stay. This saves about 1.5 thousandths of a second a picture in the fight with Chaos 4 and in Windy Valley. It
  saves nothing while he is curled up, and Casinopolis stays as it was. Other see-through things can look a little
  different for it, such as the lily pads in Chaos 4: of 550 pictures compared on the PC 172 changed, 148 of them towards
  the Dreamcast's picture and 8 away from it.
- **The water in the fight with Chaos 4.** To the game that water is two sheets of 330 triangles. It made both anew in every
  step, and went through all of them whenever it asked what is under or around you. Now it keeps them, moves them up and
  down, and looks only at those that can matter; the waves carry you as before. This saves about 2 thousandths of a second
  a picture as Sonic and as Knuckles, and about 3 as Tails. In Hot Shelter, where there is such water too, it saves 0.3 at
  most, and once or twice in a minute and a half one picture takes about 5 thousandths longer there.
- **Holding Tails' spin attack, and charging Sonic's Light Speed Dash.** Both slow the game down while you hold the
  button, for the trails behind Tails' two tails, for the lights that gather round Sonic and for the glow round him once
  the dash is ready. These now take less time and look the same:
  - Tails, holding the attack in Windy Valley and against Chaos 4: about 3 thousandths of a second less for each picture,
    half of what holding it added. Measured in Windy Valley 3: about 4.
  - Sonic in Windy Valley 1 and Speed Highway 1: about 5 thousandths less on average while the lights gather, about 8 at
    their thickest, and about 3 while the dash is ready, two thirds of what that added. Measured in Sky Deck 3, from the
    first light to the end: about 4 on average.

## 0.5.1 - 2026-12-27

Played on a New 3DS XL before the release, for about 35 minutes: 19 acts of 10 stages, many of them only for a few
seconds, the fight with Chaos 4 and the adventure fields. That was before the last two film fixes ("Two more ways" below)
were in it; nothing else has changed since. With them in it, the opening film was watched to its end and skipped with
START, and a few more minutes were played, in Twinkle Park as Amy and in Hot Shelter as Gamma. Not yet confirmed on a
console: the second try of the update check, the update page's longer list, the two pages about the disc copy, a full SD
card or one that fails, the closed film freezes, the line in the Chao Race's menu, the blue bars, the stick while the game
saves, Gamma's icon, Reset rings at any boss but Chaos 4, the sky in Ice Cap 2, the coloured light in any place but Ice
Cap 3 and the brighter red. These were checked on the PC, some of them in an emulator too. Nobody has updated from 0.5.0
to this version yet; Update now itself has worked on a console.

**Fixed**

- **Choosing "Sound Output" in the game's own Options no longer freezes the game.** Mono really plays both sides together
  now, in the game and in its films, and your choice is still there the next time you play.
- **Buttons and the stick work while the game saves.** While "NOW SAVING" showed, the game could miss your presses, or
  keep running after you had let go of the stick. On the console START worked from about the middle of "NOW SAVING" on.
- **Sounds no longer go missing after many stages.** After 16 or more stage loads without closing the game, some sounds,
  such as Sonic's jump and Spin Dash, were heard once in each stage and then no more, until you started the game again.
- **The sound keeps up in Twinkle Park's kart section** when a kart scrapes along a barrier, and near the end of Speed
  Highway 1. Before, it could crackle in both places.
- **The update check tries a second time** before it says "Could not check for updates", if the network broke off before
  GitHub had answered.
- **The bars behind the names in the game's menus are blue, as on the Dreamcast:** in Options, Sound Test, Emblem Results
  and Trial Action Stage, and the four fields on Select a file. Before, they were black. The selected song's bar in Sound
  Test is red.
- **The game tells you when the copy of your disc on the SD card is not complete,** for example because copying broke off:
  a page at the start says so and what to do. Before, the game stood still a few seconds after the start, without a word,
  or single stages were broken. It finds files that are cut off or missing at the end of the copy, not every kind of
  damage. Your save is not touched. Such a copy may have started in 0.5.0; now the game starts again once the copy is
  whole.
- **The page "The game could not be prepared on this console" also asks whether your disc is modified,** and says what to
  do then: start once with the unmodified disc. Before, it left you to think that the console was at fault.
- **A full SD card no longer holds the game up when the session log is on.** Before, the game stood still once for about
  2 seconds; from then on START skipped no scene and no film, and "Keep game speed" no longer reacted to the game's pace,
  until you closed the game. While "Bug-report recording" is on too, the game still waits for its log. On your own save
  START may still skip nothing until the card has room again: the save is copied first, and the copy takes 128 KB.
- **If the SD card fails once while the game reads your disc copy, the game asks again.** Before, it went on without the
  piece it had asked for.
- **Two ways in which a film could have frozen the game are closed,** one of them right after START. Both would have
  been very rare. Nobody has reported them; they turned up while the code was being checked.
- **Opening Luma's own menu while the game shows 3D no longer switches 3D off.** If you opened it for more than two
  seconds just while the game waited for the graphics chip, the game took the chip for frozen, and 3D stayed off until
  the next version. Nobody has reported it; it turned up while the code was being checked.
- **Two more ways in which a film could stand still for good are closed.** When a film's next picture does not come and
  nobody has begun to make it, the game now makes it itself after about a fiftieth of a second. And the game can no longer
  wait for a picture that it never asked for. The opening film stopped for good once on a console, in one of the project's
  own tests; it is not known which of the two it was, or whether it was one of them.
- **A warp that you choose while the Chao Race's own menu is open names the right reason for waiting:** "Warp goes when you
  can move again". Before, the bottom screen said that it waited "for the results to end". As before, it goes when you
  leave that menu with BACK.
- **The progress bar on the bottom screen shows where Amy and Gamma are also with the HUD on the top screen or off.**
  Their icon was missing on the bar then. Sonic's and Tails' was there already. If you switch the bar off in the
  middle of a stage, their picture now goes with it.

**New**

- **3D in the game's menus.** With the 3D slider up, the title screen, the menus behind it and the character select now
  have depth. The pause box, the results and GAME OVER stay flat. Known fault: on the title screen the logo's shadow does
  not fit the logo. It looks flat, or much deeper than the logo.
- **Stronger 3D**, a switch in Settings > Picture. It makes the 3D 1.4 times as deep and can strain your eyes more, so it
  is Off unless you turn it on. Sky Chase stays flat.
- **Reset rings at bosses**, a switch in Settings > Game. On, you start every boss with 0 rings, and those you brought are
  gone; only Super Sonic still gets his 50 against Perfect Chaos. It is Off unless you turn it on.
- **The update page can show a longer list of what is new:** choose "What's new" there. You will see it at the next update,
  because the version you have draws that page.

**Looks different**

- **The sky in Ice Cap 2 has its colours,** dark blue above and violet and pink below, as on the Dreamcast. Before, it
  was dark blue all over. You see it only where the camera looks past the mountain.
- **Light and gloss on surfaces have their colours.** Before, they were grey: the blue moonlight in Big's opening scene,
  the sheen on the snow in Ice Cap 2 and 3 and the green light inside the Egg Carrier, among other places such as Egg
  Viper, E-101 Beta and Hot Shelter 1.
- **Some distant surfaces look calmer**, such as the trees and banks around Chaos 4 and the far water in Windy Valley 1. A
  few lose fine detail with it: the far wire mesh in Windy Valley 3, and the emblem on a table in Casinopolis. If you
  would rather see every texture in full, set Distant textures (Settings > Picture) to Sharp and start the game again;
  distant surfaces shimmer more then. `mipmake=0` in `config.txt` brings the old look back.
- **Error texts on the black pages are a brighter red,** easier to read.

**Faster**

- **The breaking glass at the end of Speed Highway 2.** On a New 3DS XL the slowest second of the whole stage now has
  28.5 pictures, with 3D on (30 is full speed). A test version of 0.5.0 fell to 19 to 21 when the glass broke, without
  3D.
- **Chaos 4.** As Sonic it averaged 28.1 pictures a second in 3D and 29.5 without; in 0.5.0 it was 19.4 and 25.6. As
  Tails it is slower: 23.8 and 25.3. These are single fights on a New 3DS XL, and no two fights are the same.

**Faster, by a calculation**

- **E-101 mkII, Chaos 4 and the Chao Garden in Station Square should hardly get slower any more the longer you play.** The
  game adds its main light to a list again after every death and at every place you enter, until the list's 32 lines are
  full; only going from one part of the Mystic Ruins to another, or from one part of the Past to another, adds nothing.
  It then worked the light out as often for each figure it lit. Now it is worked out once and only added up as often.
  The picture stays the same. After some thirty such places this saves about 1.9, 1.6 and 2.5 thousandths of a second a
  picture in these three, 0.7 in Sky Deck 3 as Knuckles and 0.1 in Final Egg 2; just after starting the game it is about
  0.2 in the first three and less than 0.1 in the other two. These times are worked out, not measured on a console.
- The title screen is the one place known to go the other way: by a count of the program's steps each of its pictures takes
  about 0.4 thousandths of a second longer than in 0.5.0.

**Coming from 0.5.0:** choose Update now when the game offers it, or install the new CIA over your game. Your saves and
settings stay.

## 0.5.0 - 2026-12-25

Less work for the same game, one game for flat and 3D, and updates from the game itself. Install it over 0.2.0: your
save and settings stay. Earlier versions cannot tell you about updates.

- **Speed.** The game is much faster in general. At all 60 places timed across it in an emulator, an earlier build of
  this version showed 7 to 44% more pictures a second than the game without this version's speed work. On a New 3DS XL,
  along the hardware test's own route through five of the slowest acts, the main processor needs on average about 40%
  less time for a picture than without this version's speed work: 30.6 ms instead of 56.3 in Sky Deck 3, 25.1 instead of
  36.1 in Final Egg 2, 16.3 instead of 26.8 in Speed Highway 3, 27.4 instead of 44.9 in Windy Valley 1 and 27.1 instead
  of 51.6 in Windy Valley 2 ([docs/PERFORMANCE.md](docs/PERFORMANCE.md) says how this was measured; full speed is 33.4
  ms a picture, and play takes longer than this route). The game still does not run at full speed everywhere. You see
  and play the same game, but by the game's own clock a change of level or section may now and then end 1/60 of a second
  sooner.
- **The last fight, Perfect Chaos,** no longer drops to half its speed in the seconds after each hit, when hundreds of
  small sprites are on the screen. In one whole fight on a New 3DS XL (with a test version of 24 December) its slowest
  second now shows about 20 pictures; before, it was 13 (30 is full speed).
- **Less delay from a button to the picture:** about 16 ms on average in five slow acts (9 to 22), worked out from the
  logs of two runs on a New 3DS XL. Each picture is drawn while the game works on the next one, instead of when its turn
  on the screen comes. The same pictures are shown in the same order. `present_early=0` in `config.txt` turns it off.
- **A shorter start.** The film with the company's name begins about 2.8 seconds sooner (measured on a New 3DS XL). The
  game shows a black picture for four seconds before it, and this version does not wait them out. `start_wait=1` in
  `config.txt` brings the wait back.
- **3D in the one game, on the 3D slider.** On a console with a 3D screen the slider turns the top screen's 3D on and
  sets how deep it looks, from gentle just above its bottom (4.5 pixels per eye at infinity) to strongest at its top (15
  pixels; the strongest step of 0.2.0-3d was 12), in a straight line; all the way down the picture is flat. In Sky Chase
  it is always flat: in 3D the aiming markers stood in front of their targets. There is no 3D setting. The screen's
  depth is chosen by scene, and nothing comes out of the screen. With Supersampling on (Off by default), the pictures
  drawn while the slider is up are drawn without it. A New 2DS XL, or a console whose model cannot be read, makes no 3D
  and shows no text about it (not tried on a 2DS).
- **"Sonic Adventure 3D" (0.2.0-3d) is retired.** Install this version, start it once, then delete Sonic Adventure 3D;
  the save and settings are shared. What you chose in its rows 3D, Depth, Pop-out and Screen is not used any more, "3D:
  Off" included: the slider decides. If that game froze on its last 3D picture, 3D is off for one start here, a page
  says so, and the next start tries it.
- **800 pixels across with the 3D slider down.** The flat picture uses the top screen's full 800 pixels across instead
  of 400, for sharper edges and small text (with Supersampling on, not yet seen on a console). The game changes between
  this and 3D by itself, also while you play. In an emulator it stays at 400 pixels, because Azahar's window shows only
  the left half of the 800; `top800=0` in `config.txt` keeps 400 on a console too.
- **The game looks for updates.** At each start it asks GitHub for one small signed file. If a newer version is out, a
  page says so once for each version, with up to four points on what changed (these are not yet seen on a console), and
  the Menu keeps a reminder for up to 14 days after the last answer that named it. The start does not wait for the
  answer: the page comes when the answer does, as long as you are not playing yet; a film or a demo is not interrupted.
  Once you play, a short note points to the Menu instead, and the page follows at the next start. If the check cannot
  run or finish, a short note says why. The game sends nothing about you (GitHub sees your internet address, as for any
  web page), and with wireless off it does not connect. Settings > Game > Check for updates turns the check off; Check
  now, below it, asks again (not yet seen on a console). More in the README under "Privacy".
- **Update now**, in the Menu and (when this start got an answer) on that page, downloads the new version from GitHub,
  installs it through the console's installer only if its size and SHA-256 are those in the signed file, and closes the
  game; you start it again from the HOME Menu. It does so only when you choose it, and only in the release CIA installed
  as a title. Your save, settings and logs stay. If the download or its check fails, nothing is installed. The page says
  how large the download is and that it may take 5 to 10 minutes. If you stop it or the network does, what came so far
  stays on the SD card, and a later Update now to the same version goes on from there.
- **Item boxes.** The picture that slides in when a box breaks is no longer blurred by the 3D object drawn before it.
  The blur was reported where Sonic runs down the building in Speed Highway, and there the pictures are now sharp on a
  console. The rule covers these pictures in every stage and with every screen setting; `mipflat=0` in `config.txt`
  turns it off.
- **The HUD on the top screen** is drawn larger, if you moved it there: 140%, or less where a part would leave the
  picture or meet another (`hud_top_scale` in `config.txt`).

Smaller things:

- The sound stops at once, with a short fade, when you open the Menu or the HOME Menu or close the lid, and fades in
  again when you go on. Before, the way back from the HOME Menu could begin with a crack, and after a visit to the Menu
  a fifth of a second of the music was often missing.
- Froggy on Sand Hill and in Big's stages stays with Pictures Off too, over black (before, Off hid him). In Big's stages
  he is now as large as on Sand Hill and turns as smoothly (before, smaller and in 12 steps a second), and he turns
  about the middle of his body, in the middle of the screen or of the room the HUD leaves.
- Big's fishing display and Egg Viper's long gauge stay in one piece on the top screen (not yet seen on a console).
  Before, with the HUD on the bottom screen, the fishing number and the crank, and that gauge's filling, were shown
  there without the rest.
- In fights with a longer boss gauge (Chaos 2, 4 and 6 and Perfect Chaos, for example) the word "Target:" lay on the
  time on the bottom screen. There it now stands above the gauge's right end, and there is clear space between the gauge
  and the time.
- In Sky Chase the score and the Tornado's gauge now go where the rest of the HUD goes: to the bottom screen, or larger
  on the top one (not yet seen on a console). Before, they stayed small on the top screen, and the lives could lie on
  the gauge's name.
- The red arrows on the floor in Sky Deck, act 3, no longer flicker from some views. The rule covers every see-through
  picture that lies on a floor or a wall; `tnear=0` in `config.txt` turns it off.
- A long sentence on the bottom screen's status line is shown in two lines. Before, it was shrunk to fit one.
- Whenever a warp cannot be asked for (in the game's menus, in Trial, during a title-screen demo, while a warp is under
  way, ...), the Menu says why in one sentence (not yet seen on a console).
- Settings: the help above the rows has room for the longest help a row of the page can show, so the rows stay in place,
  and "N changed" stays on a row after you leave the Settings pages only while the change waits for the next start (not
  yet checked on a console).
- A warp as Knuckles into a story not yet started ends his opening movie by itself, about 15 seconds sooner there (seen
  on the PC and in an emulator, not yet on a console).
- START works in the cutscene a warp arrives in. Some places begin with a cutscene: Red Mountain 1, Chaos 6, Egg Viper
  and Perfect Chaos as Sonic, for example. START now counts there from the first moment (the cutscene ends one and a
  half to two seconds in at the earliest), and the hint on the bottom screen shows at once. Before, a press in the
  cutscene's first minute did nothing. While it plays, the Menu's Warp page offers the places again; a warp chosen there
  starts when you can move.
- The Warp page's remark on Perfect Chaos said "cutscenes, no fight". That was wrong: two cutscenes come first (3
  minutes 54 seconds at full speed; START skips them), then the fight.
- The Warp page no longer offers "Twinkle Park 2 (Amy)" to Sonic: there the picture stayed black and he died at once,
  every time. It stays on Amy's page.
- Your own pictures on the bottom screen get their memory when the game starts. Before, they stayed away until the next
  start if memory was short in the moment one was needed.
- From one stage to the next, between two acts and before a new try the bottom screen no longer flashes up. It went dark
  with the top screen, came back bright while that one was black or showed the stage's card, then went dark once more.
  Now all of it goes dark with the top screen, the place's name too, and the new place's name comes when the top screen
  fades in, together with your own picture of the place if you have added one. On the way from an adventure field into a
  stage, and from one area of a field to the next, it goes dark with the top screen too.
- After a warp the bottom screen could keep your own picture of the place you left under the new place's name for about
  two seconds (seen in an emulator). The new picture now shows as soon as it is loaded.
- When `postpal-main-ram.bin` on the SD card is cut short, the screen says what to do: delete it, and the next start
  makes it again from your disc. The message for a disc of another release no longer offers a way to skip the check.
- Holding START and SELECT to quit, SELECT for the Menu or a finger on the touch screen no longer ends too early when
  the console's clock steps back a little in that moment.
- The game's messages, the documents and the disc tools name the disc as the European release (it is the only European
  disc) instead of a version number.
- With "Tails follows Sonic" On the game could stand still as an act begins (found on the PC, in Red Mountain 1, in one
  of three tries; not seen on a console): Tails was put into the act from a place far above it, and the game looked for
  obstacles all the way down. It no longer looks where nothing can be hit.
- The game closes also when the console's sound chip no longer answers. Before, it would have waited for it without end.
  Nobody has seen that happen.
- Loads and the start read less from the SD card (on a New 3DS XL a level load was about 2 seconds shorter, and a start
  about 1 second from the second one on): the game keeps a packed copy of its start-up image beside it
  (`postpal-main-ram.packed`, 4.3 MB, made once, by a start that takes some seconds longer for it), keeps files that
  every level load reads again in memory, and reads long files in larger pieces. `start_copy=0`, `gd_keep=0` and
  `gd_big=0` in `config.txt` turn these off.
- Where the speed comes from: the game comes to the same results with less work. `config.txt` can turn each part off but
  the last two ([docs/CONFIG.md](docs/CONFIG.md), "Speed switches"):
  - what a moving character can hit among the floors and walls around it (`trifar=0`);
  - the light on models that change their shape, the steps around the drawing of every model, and the angles
    (`onepass=0`); cutting the triangles that reach behind the camera (`njclip=0`);
  - the drawing work in a step of the game that is not drawn, which is left out: when a picture takes two fields, the
    game moves everything twice and draws it once (`hidden_draw=0`);
  - small steps (`routines=0`): drawing small sprites such as dust and sparks, which objects of the level appear, stay
    or touch each other, the pieces of a level that can move (water, lifts, doors, rubble), finding a joint in a
    skeleton, walking along a path, and copying, unpacking and looking things up while a level loads;
  - the small sums that every movement needs, thousands of them for each picture (`leaves=0`);
  - the new searches through the lists of items and motions (`walkcf=7`);
  - what lies outside the picture: the graphics chip threw it away, now it never gets it (`offscreen=0`);
  - the triangles of the models, whose corner points went through a buffer and were copied several times, and now go
    straight to their places (`njdraw=3`);
  - some of the game's routines, which run as one translated piece each instead of many small ones (`whole=0`);
  - the thread that hands the sound to the console's sound processor, which now runs on another processor core
    (`ndsp_core=0`), and the top screen's finished pictures, which now lie in the graphics chip's own memory, except with
    Supersampling on (`fbvram=0`);
  - the game's main memory, which now lies at the address that the game itself uses, so that every look into it takes
    fewer steps;
  - the program's own code, which lies in a new order, so that the processor waits less for it.

For contributors:

- There is no 3D build any more: `./build.sh` makes the game, `./build.sh --hwtest` the hardware test, and `--3d` is
  refused.
- `tools/make_set.sh` has two new steps: `hidden` makes the table of the drawing work that is left out, `whole` the
  routines that run as one piece ([docs/design/whole-functions.md](docs/design/whole-functions.md)). Run it again over a
  set made for an earlier version: it adds both and keeps every step whose input has not changed. Without them the game
  does all the work, block by block, as before.
- `tools/layout/order_regen.sh` makes the new order of the code, from counts of the game's own pictures
  ([docs/design/code-order.md](docs/design/code-order.md)). Without it the game works, a little slower.
- On the 3DS main RAM lies at `0x0C000000`, the address the game knows it by. A PC runner built with
  `EXTRA_CFLAGS=-DSA_GUEST_RAM` has it there too, so that the gates run the same way
  ([docs/design/fixed-tables.md](docs/design/fixed-tables.md)).
- A recording names whether it was made with `trifar` and with `hidden_draw`, and a replay runs the same way.
- The hardware test's key `keymix` turns every speed switch on or off anew for each picture, so that one replay says
  what each of them saves (`tools/reports/keymix.py`, `tools/yardstick.sh --keymix`); with `keymix=2` or `3` it says
  what a millisecond of work on the second core costs the main core, for six kinds of work. The test also prints a hash
  of the top screen's command words per field, counts of the 3D entry points and what longer reads from the SD card cost
  (`probe:`), and its key `top_switch` changes between the flat picture and 3D by itself.
- `stripjob=1` lets the second core make the triangles of the models' strips. It is off, because on a console it gained
  nothing: both cores share one memory ([docs/PERFORMANCE.md](docs/PERFORMANCE.md)).
- The switch `stripidx` ([docs/CONFIG.md](docs/CONFIG.md)) is built and off: the graphics chip draws solid triangles
  from where their corner points were first written. In the one replay that a New 3DS XL has drawn with it, it saved
  about 0.5 ms a picture on the main core and about 0.9 ms on the chip, but it takes up to 3.3 MB more memory.
- A shorter drawing command for the graphics chip was tried in the hardware test. On a New 3DS XL 3 of 40 test lists came
  out wrong with it, so the game keeps the long one.
- The log's `aud:` line says how often the sound chip called and how many calls got no answer in time
  ([docs/CONSOLE_TESTING.md](docs/CONSOLE_TESTING.md)). `tools/packaging/build_cia.sh` refuses a program in which
  something new could write to video memory (`vramcheck.py`), and `tools/azahar/novram.sh` makes a test title in which
  Azahar shows such a write ([docs/TESTING.md](docs/TESTING.md), "Other checks").
- The log says how long each step of the start takes (`boot:`), how deep the 3D is when that changes, what the top
  screen was driven at and why, how each step of a download went, and one line for each request of a download (its host,
  the times, the bytes and the result).
- Compiled files are kept outside the checkout and used again by every build of the PC runner and of the 3DS apps as
  long as nothing that goes into them has changed ([docs/BUILDING.md](docs/BUILDING.md), "Kept objects";
  `SA_OBJCACHE=0` builds without them). `tests/run.sh` runs two checks at a time, and `tools/gates.sh` has `--jobs`.
- The state lines of the PC checks have a new hash, which also sees two or three changed signs. Reference lines made
  before still work: a new runner prints the older hash beside the new one for them.
- The game-data check refuses private keys. The new gates `first-start`, `stripjob`, `stripidx`, `offscreen`, `trifar`,
  `hidden`, `called-forms`, `pairs-forge` and `whole-shadow` and the new host checks are in
  [docs/TESTING.md](docs/TESTING.md). In this version `whole-shadow` ends with `FAIL`: a false alarm of the check itself,
  explained there.

## 3D version, v0.2.0-3d - 2026-12-08

A separate release of 0.2.0 with the top screen in stereoscopic 3D: `sarecomp3ds-3d.cia`, "Sonic Adventure 3D",
installs beside the normal game and shares its save and settings. The 3D slider sets the depth; the Menu has a 3D
group (3D, Depth, Pop-out, Screen); a guard turns 3D off if a 3D picture ever fails to finish. It is the same game as
0.2.0; with 3D on it runs on average about 5% slower (five heavy stages). Built with `./build.sh --3d`; the normal app
is built without it.

## 0.2.0 - 2026-12-08

The first public release. Its release page has a ready-to-install `sarecomp3ds.cia`, which FBI can also fetch by
scanning the README's QR code. Playing needs only your disc.

- Sonic Adventure (the European release) on the New 3DS, from the boot movies through every story, not yet at full
  speed.
- The game's own code through an interpreter, code recompiled from your disc and faster replacements for the hottest
  loops; the game's own sound driver on an emulated ARM7 and AICA; the graphics redrawn with citro3d.
- The first start prepares the game from your disc, once, and keeps the result on the SD card.
- The bottom screen: the HUD, boss gauges, race displays, place names, your own picture per level; Froggy turns
  there on Sand Hill and in Big's stages.
- The Menu (hold SELECT, or ZL+ZR): Warp, as any of the six characters, to the stages and bosses of that character's
  story and to the adventure fields, on a temporary save; and Settings. The bottom screen says "Loading..." while a
  warp waits.
- START skips every story movie and almost every cutscene after a warp. On your own save it skips every story movie
  but one (on the Egg Carrier) and, of the cutscenes, at most the first scene of Sonic's, Tails', Knuckles', Amy's
  and Big's story, when your saved story state matches a save it was checked on (confirmed on a real save for
  Sonic's and Tails'); your save file is copied aside before the first skip of a session.
- Options: Keep game speed, Tails follows Sonic, Video mode (60 or 50 Hz).
- A wait in which the game only polls the memory card is passed at once; the config key `proven_waits=0` turns that
  off.
- No network code; no log unless you turn it on.
- One command, `tools/setup.sh`, goes from your disc to the files for the SD card; `tools/make_set.sh` makes the
  generated code.
- The hardware test, a second app for console benchmarks and replays.
- For contributors: the PC runner, the checks (`tools/gates.sh`, `tests/run.sh`) and the game-data guard.

Known issues are in [README.md](README.md) and [docs/ROADMAP.md](docs/ROADMAP.md).

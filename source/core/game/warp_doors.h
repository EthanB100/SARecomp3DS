#pragma once
/* Where a stage's door stands, per character: the field and area the game's pause-menu Quit returns to from an
 * action stage or a sub-game (warp_doors.c). The warp machine (warp.c) writes them as the game's "previous level and
 * act" after a warp into such a stage, so that the Quit leads where it leads after a stage entered through its door.
 *
 * The game's Quit in a stage (levels 0-14, Twinkle Circuit 35 at act 0, Sand Hill 38) asks for the previous level and
 * act (u16 0x8C7492F6, 0x8C7492F8: written by the level load, not by deaths, Restart, Game Over or an act change)
 * and puts the player at the character's door record of the stage, when the character has one; without a record the
 * field's start for the current entrance (u16 0x8C749306) places the player, so the machine writes entrance 0 too. */
#include "core/types.h"

/* the levels whose pause-menu Quit returns to the previous level (the game's own test): a door can matter. Twinkle
 * Circuit counts at any act: its acts 1-5 quit to the title, where the previous level is never read (harmless) */
int warp_quit_level(int lv);
/* ch (the game's character ids, sawarp.h) in stage lv: 0 no row (the machine writes nothing), 1 the door's
 * *field and *area, 2 the same but ch has no door record there (entrance 0 decides where the player lands). */
enum { WARP_DOOR_NONE, WARP_DOOR_RECORD, WARP_DOOR_NORECORD };
int warp_door(int ch, int lv, int *field, int *area);
/* the adventure fields (Station Square 26, Egg Carrier outside 29, inside 32, Mystic Ruins 33, the Past 34) */
int warp_field_level(int lv);

#pragma once
/* Names of the adventure fields' areas, for what a player reads (the bottom screen's caption).
 *
 * Only areas the game itself names in its English text (field messages and story subtitles) get a name here, and only
 * where the area is certain from a picture of it: Station Square's sewer, City Hall and hotel, the Mystic Ruins'
 * station, Angel Island, jungle and Eggman's base, the Past's altar and the Egg Carrier's deck. Every other area keeps
 * its field's name until names are chosen for it. One module, so that the Menu can use the same words later. */
#include "core/types.h"

/* The longest name the bottom screen's caption holds (bottom_info.h CAP_MAX). */
#define PLACE_NAME_MAX 32

/* The area's own name for SA's level number and act (0-based, the game's index), or NULL when the area has none
 * (then the field's name stands). Static strings of at most PLACE_NAME_MAX printable ASCII characters: the bottom
 * screen redraws its caption when the pointer changes, so the same place always gives the same pointer. */
const char *place_area_name(s32 level, s32 act);

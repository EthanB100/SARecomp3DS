#pragma once
/* Names of the adventure fields' areas, for what a player reads (the bottom screen's caption).
 *
 * Three areas have a name of their own, chosen by the project's owner: Station Square's sewer, the Mystic Ruins'
 * jungle and the Past's altar. Every other area keeps its field's name. A name stands alone, so it must not be
 * mistakable for another place: no two areas share a name and no name is a word of a level's or field's name, or the
 * reverse ("Station" would read as Station Square's; tests/place_names_check.c). */
#include "core/types.h"

/* The longest name the bottom screen's caption holds (bottom_info.h CAP_MAX). */
#define PLACE_NAME_MAX 32

/* The area's own name for SA's level number and act (0-based, the game's index), or NULL when the area has none
 * (then the field's name stands). Static strings of at most PLACE_NAME_MAX printable ASCII characters: the bottom
 * screen redraws its caption when the pointer changes, so the same place always gives the same pointer. */
const char *place_area_name(s32 level, s32 act);

/* Names of the adventure fields' areas (place_names.h), chosen by the project's owner: Station Square's sewer, the
 * Mystic Ruins' jungle and the Past's altar. Every other area shows its field's name ("Station Square", "Mystic
 * Ruins", "Egg Carrier", "The Past"). A name is shown alone, so it must be unmistakable across the whole game: no two
 * rows share a name, and no row's name is a word (or a run of words) of a level's or field's name, or the reverse
 * ("Station" would read as Station Square's station). tests/place_names_check.c checks the rule and pins these rows.
 * Act numbers are the game's 0-based index (warp_targets.c's field rows). */
#include "core/game/place_names.h"

typedef struct {
    u8 level, act;
    const char *name;
} PlaceArea;

static const PlaceArea k_areas[] = {
    {26, 2, "Sewer"},  /* Station Square: the sewer under the streets (the Menu's area 3) */
    {33, 2, "Jungle"}, /* Mystic Ruins: the jungle (the Menu's area 3) */
    {34, 1, "Altar"},  /* the Past: the altar (the Menu's area 2) */
};

const char *place_area_name(s32 level, s32 act) {
    for (unsigned i = 0; i < sizeof k_areas / sizeof k_areas[0]; i++)
        if (k_areas[i].level == level && k_areas[i].act == act) return k_areas[i].name;
    return 0;
}

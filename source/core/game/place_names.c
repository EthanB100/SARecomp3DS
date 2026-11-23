/* Names of the adventure fields' areas (place_names.h). Our English labels: where the game's own text has a word for
 * the place ("the sewer", "City Hall", "the hotel", "the station", "Angel Island", "the jungle", "Eggman's base",
 * "the altar", "the deck") it is used, written as a name; areas without such a word, or whose word is not certain,
 * are not listed. Act numbers are the game's 0-based index (warp_targets.c's field rows). */
#include "core/game/place_names.h"

typedef struct {
    u8 level, act;
    const char *name;
} PlaceArea;

static const PlaceArea k_areas[] = {
    {26, 2, "Sewer"},         /* Station Square: the sewer under the streets */
    {26, 3, "City Hall"},     /* Station Square: the square before City Hall */
    {26, 4, "Hotel"},         /* Station Square: the hotel, its lobby, pool and beach */
    {29, 0, "Deck"},          /* Egg Carrier outside: the runway deck */
    {33, 0, "Station"},       /* Mystic Ruins: the station, Tails' workshop */
    {33, 1, "Angel Island"},  /* Mystic Ruins: where the island falls; Ice Cap and Red Mountain are entered here */
    {33, 2, "Jungle"},        /* Mystic Ruins: the jungle */
    {33, 3, "Eggman's base"}, /* Mystic Ruins: Eggman's base (Gamma's story starts here) */
    {34, 1, "Altar"},         /* the Past: the altar */
};

const char *place_area_name(s32 level, s32 act) {
    for (unsigned i = 0; i < sizeof k_areas / sizeof k_areas[0]; i++)
        if (k_areas[i].level == level && k_areas[i].act == act) return k_areas[i].name;
    return 0;
}

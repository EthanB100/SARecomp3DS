/* The stages' doors (warp_doors.h): which area of which adventure field each stage's door stands in, per character.
 * A description of the game's behaviour, as the Menu's area names describe the fields: no coordinate and no
 * record of the game's tables is copied (the game's own door record still places the player).
 *
 * Evidence (PC, PAL v1.003): the game's door lists, one per character (u32 table 0x8C19DD44, 20-byte
 * records, the stage first), give which characters have a door in each stage; the area of each door is the one the
 * pause-menu Quit lands in after a stage entered through its door. Every row was played on the PC: a warp into the
 * stage, these two values written, the Quit then lands at the door with control and holds 4,500 fields, and the
 * field's own Quit reaches the title (84 cases over the six characters, from another stage and from a wrong area of
 * the door's field). The wrong areas fall where they were tried (Sonic's Speed Highway in Station Square 1 or 3,
 * Sonic's Sky Deck in Egg Carrier outside 6, Knuckles' Sky Deck in outside 2 or 5, Amy's Hot Shelter in outside 4 or
 * 6, Big's Ice Cap in Mystic Ruins 3). Two characters have no door in a stage they play: Sonic in Hot Shelter (an
 * extra of the menu) and Amy in Hedgehog Hammer; the Quit then lands at the area's entrance-0 point (the Twinkle
 * Park lobby, the Egg Carrier's outside area 5). */
#include "core/game/warp_doors.h"

#define S (1u << 0)
#define T (1u << 2)
#define K (1u << 3)
#define A (1u << 5)
#define E (1u << 6)
#define B (1u << 7)

typedef struct Door {
    u8 level, field, area; /* the stage; the door's field and area (area = the field's act) */
    u8 record;             /* the characters with a door record there */
} Door;

static const Door k_doors[] = {
    {0, 26, 5, 0},                     /* Hedgehog Hammer: Station Square 6 (Amy has no record) */
    {1, 26, 4, S | E | B},             /* Emerald Coast: Station Square 5 */
    {2, 33, 0, S | T | E},             /* Windy Valley: Mystic Ruins 1 */
    {3, 26, 5, S | A | B},             /* Twinkle Park: Station Square 6 (the game itself forces act 5) */
    {4, 26, 3, S | T | K},             /* Speed Highway: Station Square 4; Knuckles below */
    {5, 33, 1, S | K | E},             /* Red Mountain: Mystic Ruins 2 */
    {6, 29, 1, S | T | K},             /* Sky Deck: Egg Carrier outside 2; Knuckles below */
    {7, 33, 2, S | K},                 /* Lost World: Mystic Ruins 3 */
    {8, 33, 1, S | T | B},             /* Ice Cap: Mystic Ruins 2 */
    {9, 26, 1, S | T | K},             /* Casinopolis: Station Square 2 */
    {10, 33, 3, S | A | E},            /* Final Egg: Mystic Ruins 4 */
    {12, 29, 4, A | E | B},            /* Hot Shelter: Egg Carrier outside 5 (Sonic has no record) */
    {35, 26, 5, S | T | K | A | E | B}, /* Twinkle Circuit: Station Square 6 (only its act 0 quits there) */
    {38, 33, 2, S | T},                /* Sand Hill: Mystic Ruins 3 */
};

/* a character whose door of a stage stands elsewhere: Knuckles' own doors */
static const struct { u8 ch, level, field, area; } k_own[] = {
    {3, 4, 26, 0}, /* Speed Highway: Station Square 1 */
    {3, 6, 29, 5}, /* Sky Deck: Egg Carrier outside 6 */
};

int warp_quit_level(int lv) { return (lv >= 0 && lv <= 14) || lv == 35 || lv == 38; }

int warp_field_level(int lv) { return lv == 26 || lv == 29 || lv == 32 || lv == 33 || lv == 34; }

int warp_door(int ch, int lv, int *field, int *area) {
    for (unsigned i = 0; i < sizeof k_doors / sizeof k_doors[0]; i++) {
        const Door *d = &k_doors[i];
        if (d->level != lv) continue;
        int f = d->field, a = d->area;
        for (unsigned j = 0; j < sizeof k_own / sizeof k_own[0]; j++)
            if (k_own[j].ch == ch && k_own[j].level == lv) {
                f = k_own[j].field;
                a = k_own[j].area;
            }
        if (field) *field = f;
        if (area) *area = a;
        return ch >= 0 && ch < 8 && (d->record & (1u << ch)) ? WARP_DOOR_RECORD : WARP_DOOR_NORECORD;
    }
    return WARP_DOOR_NONE;
}

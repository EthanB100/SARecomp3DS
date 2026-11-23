/* Upgrades assist (warp_set_upgrades, warp.c): a character's upgrade items,
 * so the upgrade moves (Sonic's light speed dash and attack, Knuckles'
 * digging and charged punch, Gamma's hover, Big's float, ...) run in a fresh
 * story, which owns none.
 *
 * Each upgrade is one byte of the story's event-flag array (512 bytes at
 * 0x8C799860, 1 = set: address = 0x8C799860 + flag number). Each time the
 * game creates the player object, the player-work init 0x8C06C290 turns them
 * into the player's upgrade bits (u16 pwp+4). The rows are written each byte
 * exactly `bits` (1: the save packer keeps a flag only if its byte is 1), at
 * a level start as warp.c describes (once per session for the session
 * character in the host's scripted sessions; from the first warp on, every
 * missing row of the character played, in the play app), as logged pokes
 * ("upgrade:<name>", request 0), in table order.
 *
 * Source: host runs (the names were
 * checked: the bits at the first player creation for
 * every character, replays exact, the game's own saves keep the flags).
 * Left out on purpose: Big's lures (flags 0x1DE-0x1E1: effect unverified,
 * they remove the lure pickups), flag 0x1E2, Super Sonic (no flag makes it),
 * the story-clear flags 0x40-0x4F and every other character's flags (the
 * player-work init's cases fall through: Sonic's also runs Tails' checks,
 * Gamma's Big's). */
#include "core/game/warp.h"
#include "core/game/warp_upgrades.h"

const WarpUpgrade g_warp_upgrades[] = {
    /* {character, size, address, value, "name"}: Sonic 0, Tails 2, Knuckles 3, Amy 5, Gamma 6, Big 7 */
    {0, 1, 0x8C7998EDu, 1, "light_speed_shoes"}, /* flag 0x8D: bit 0x0002 */
    {0, 1, 0x8C7998EEu, 1, "crystal_ring"},      /* flag 0x8E: bit 0x0001 (the charge at 120 fields) */
    {0, 1, 0x8C7998FFu, 1, "ancient_light"},     /* flag 0x9F: bit 0x0004 */
    {2, 1, 0x8C79992Du, 1, "jet_anklet"},        /* flag 0xCD: bit 0x0008 */
    {2, 1, 0x8C79993Bu, 1, "rhythm_badge"},      /* flag 0xDB: bit 0x0010 */
    {3, 1, 0x8C799979u, 1, "shovel_claw"},       /* flag 0x119: bit 0x0040 */
    {3, 1, 0x8C79997Au, 1, "fighting_gloves"},   /* flag 0x11A: bit 0x0020 */
    {5, 1, 0x8C7999B2u, 1, "long_hammer"},       /* flag 0x152: bit 0x0100 */
    {5, 1, 0x8C7999BEu, 1, "warrior_feather"},   /* flag 0x15E: bit 0x0080 */
    {6, 1, 0x8C7999E9u, 1, "jet_booster"},       /* flag 0x189: bit 0x0400 (never before the story-start chooser) */
    {6, 1, 0x8C7999EAu, 1, "laser_blaster"},     /* flag 0x18A: bit 0x0200 */
    {7, 1, 0x8C799A30u, 1, "life_belt"},         /* flag 0x1D0: bit 0x1000 */
    {7, 1, 0x8C799A31u, 1, "power_rod"},         /* flag 0x1D1: bit 0x0800 */
    {0xFF, 0, 0, 0, NULL},                       /* end */
};

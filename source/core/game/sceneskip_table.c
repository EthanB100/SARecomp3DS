/* The scene skip's table (sceneskip.h): a description of the game's behaviour (PAL v1.003), made offline from a
 * static scan of the 207 scene scripts and PC runs (docs/design/scene-skip.md). No game code or data. */
#include "core/game/sceneskip.h"

/* The five scenes whose scripts never register themselves (no handle: never skippable) */
const u16 g_skip_denied[] = {0x0053, 0x006B, 0x009C, 0x00C4, 0x00E1, 0xFFFF};

/* The 11 scenes whose script writes a story flag after its first wait that the end function does not repeat: a skip
 * writes that flag's final value (an unconditional constant in every one). A row is used only when the scene's code
 * window hashes as listed; win 0 (not measured yet) keeps that scene unskippable everywhere. */
const SkipRepair g_skip_repair[] = {
    {0x0001, 0x001, 0, 0, 64, 0x97413CDBu}, /* Sonic's first scene: flag 0x01 back to 0 (window measured on the PC:
                                               equal through a watched run, other in EV002B, EV0060, EV0061) */
    {0x001E, 0x09C, 1, 0, 0, 0},
    {0x0047, 0x023, 3, 0, 0, 0},
    {0x0091, 0x025, 2, 0, 0, 0},
    {0x009D, 0x025, 3, 0, 0, 0},
    {0x0063, 0x002, 2, 0, 0, 0},
    {0x00C1, 0x187, 1, 0, 0, 0},
    {0x00C2, 0x02C, 2, 0, 0, 0},
    {0x00F3, 0x025, 3, 0, 0, 0},
    {0x0065, 0x023, 4, 1, 0, 0},  /* OR 4 */
    {0x00BF, 0x023, 4, 1, 0, 0},  /* OR 4 */
    {0xFFFF, 0, 0, 0, 0, 0},
};

/* Scenes proven on the PC for an open card (docs/design/scene-skip.md, "The player's own save"): from a story start
 * on a blank card (with the title's write set for a story other than Sonic's), in fast mode, the start-up rule in the
 * runner (sceneskip.h), a skip at every kind of moment (a press in the scene's first field, one right at the end of
 * the level's start, one inside each window between two stores into the saved regions, the last parked field, a press
 * in a voice load, an even sweep) left the events, the saved state at full value, the saves, the card after the next
 * save (but the play time, the two checksums and the time stamp), the store log, and the live task lists or the
 * fields of control before the place is torn down as watching does; the session replays. The window: the first 256
 * bytes at the scene's entry (no other scene script with 256 bytes there shares them). The context: the saved bytes
 * the scene and the story code after it read before anything wrote them, checked when the scene begins. A scene whose
 * cut leaves something behind that a player can see or touch in free play after it (the live task lists differ:
 * EV002B, EV0061, EV0003, EV00D1) has no row; it stays skippable on a temporary save only. The same holds for a
 * scene whose cut a player can see or hear: the picture and sound comparison of 2026-12-04 (each row's watched run
 * against a skip at every moment of its verdict, PC soft renderer) failed EV0031 in both contexts (the scene's last
 * picture held through the save that follows, where watching shows black) and EV00B0 (control comes back with the
 * camera elsewhere); their rows were taken out of the tool's list by hand, nothing else changed. */
/* sceneprove: rows (made by tools/research/sceneprove.py diff; do not edit by hand) */
static const SkipCtx k_ctx_0001_0[] = {{0x8C749308u, 0x00}, {0x8C749309u, 0x00}, {0x8C752B20u, 0x04}, {0x8C7998A8u,
    0x00}, {0x8C7998B8u, 0x00}, {0x8C7998E1u, 0x00}, {0x8C7998E2u, 0x00}, {0x8C7998E4u, 0x00}, {0x8C7998E9u, 0x00},
    {0x8C7998EBu, 0x00}, {0x8C7998ECu, 0x00}, {0x8C7998EDu, 0x00}, {0x8C7998EEu, 0x00}, {0x8C7998F8u, 0x00},
    {0x8C7998FFu, 0x00}, {0x8C799902u, 0x00}, {0x8C799906u, 0x00}, {0x8C799907u, 0x00}, {0x8C799908u, 0x00},
    {0x8C799909u, 0x00}, {0x8C79990Au, 0x00}, {0x8C79990Cu, 0x00}, {0x8C79990Eu, 0x00}, {0x8C79990Fu, 0x00},
    {0x8C799912u, 0x00}, {0x8C799913u, 0x00}, {0x8C799915u, 0x00}, {0x8C79992Du, 0x00}, {0x8C79993Bu, 0x00},
    {0x8C799A40u, 0x00}, {0x8C799A43u, 0x00}, {0x8C799A44u, 0x00}, {0x8C799A60u, 0x02}, {0x8C799A64u, 0x00},
    {0x8C799A65u, 0x00}, {0x8C799A6Au, 0xFF}, {0x8C799A6Bu, 0xFF}, {0x8C799ACFu, 0x00}, {0x8C799AD1u, 0x00},
    {0x8C799AD9u, 0x00}, {0x8C799ADAu, 0x00}, {0x8C799ADDu, 0x00}, {0x8C799AE6u, 0x00}, {0x8C799AF3u, 0x00},
    {0x8C799BC8u, 0x00}};
static const SkipCtx k_ctx_0030_2[] = {{0x8C749308u, 0x02}, {0x8C749309u, 0x00}, {0x8C752B20u, 0x04}, {0x8C798B29u,
    0x00}, {0x8C79970Bu, 0x00}, {0x8C79975Fu, 0x00}, {0x8C7998EDu, 0x00}, {0x8C7998EEu, 0x00}, {0x8C7998FFu, 0x00},
    {0x8C799906u, 0x00}, {0x8C799920u, 0x00}, {0x8C799921u, 0x00}, {0x8C799926u, 0x00}, {0x8C799927u, 0x00},
    {0x8C79992Au, 0x00}, {0x8C79992Du, 0x00}, {0x8C799937u, 0x00}, {0x8C79993Bu, 0x00}, {0x8C799941u, 0x00},
    {0x8C799942u, 0x00}, {0x8C799943u, 0x00}, {0x8C799A43u, 0x00}, {0x8C799A44u, 0x00}, {0x8C799A7Cu, 0x00},
    {0x8C799A7Du, 0x00}, {0x8C799A82u, 0xFF}, {0x8C799A83u, 0xFF}, {0x8C799AF9u, 0x00}, {0x8C799AFAu, 0x00},
    {0x8C799AFBu, 0x00}, {0x8C799AFDu, 0x00}, {0x8C799B14u, 0x00}, {0x8C799B15u, 0x00}};
static const SkipCtx k_ctx_0030_2_2[] = {{0x8C749308u, 0x02}, {0x8C749309u, 0x00}, {0x8C752B20u, 0x04}, {0x8C798B29u,
    0x00}, {0x8C79970Bu, 0x00}, {0x8C79975Fu, 0x00}, {0x8C7998EDu, 0x00}, {0x8C7998EEu, 0x00}, {0x8C7998FFu, 0x00},
    {0x8C799906u, 0x01}, {0x8C799920u, 0x00}, {0x8C799921u, 0x00}, {0x8C799926u, 0x00}, {0x8C799927u, 0x00},
    {0x8C79992Au, 0x00}, {0x8C79992Du, 0x00}, {0x8C799937u, 0x00}, {0x8C79993Bu, 0x00}, {0x8C799941u, 0x00},
    {0x8C799942u, 0x00}, {0x8C799943u, 0x00}, {0x8C799A43u, 0x00}, {0x8C799A44u, 0x00}, {0x8C799A7Cu, 0x00},
    {0x8C799A7Du, 0x00}, {0x8C799A82u, 0xFF}, {0x8C799A83u, 0xFF}, {0x8C799AF9u, 0x00}, {0x8C799AFAu, 0x00},
    {0x8C799AFBu, 0x00}, {0x8C799AFDu, 0x00}, {0x8C799B14u, 0x00}, {0x8C799B15u, 0x00}};
static const SkipCtx k_ctx_0060_5[] = {{0x8C749308u, 0x05}, {0x8C749309u, 0x00}, {0x8C798B2Fu, 0x00}, {0x8C799861u,
    0x01}, {0x8C799863u, 0x00}, {0x8C799864u, 0x00}, {0x8C7998ABu, 0x00}, {0x8C7998AFu, 0x00}, {0x8C7998B8u, 0x00},
    {0x8C7998EDu, 0x00}, {0x8C7998EEu, 0x00}, {0x8C7998FFu, 0x00}, {0x8C79992Du, 0x00}, {0x8C79993Bu, 0x00},
    {0x8C7999B2u, 0x00}, {0x8C7999B6u, 0x00}, {0x8C7999B8u, 0x00}, {0x8C7999BEu, 0x00}, {0x8C799A44u, 0x00},
    {0x8C799A9Cu, 0x01}, {0x8C799AA0u, 0x00}, {0x8C799AA1u, 0x00}, {0x8C799AA6u, 0xFF}, {0x8C799AA7u, 0xFF},
    {0x8C799B29u, 0x00}, {0x8C799B2Au, 0x00}, {0x8C799B35u, 0x00}};
static const SkipCtx k_ctx_0080_3[] = {{0x8C749308u, 0x03}, {0x8C749309u, 0x00}, {0x8C79978Du, 0x00}, {0x8C7998AAu,
    0x00}, {0x8C7998B8u, 0x00}, {0x8C799961u, 0x00}, {0x8C799965u, 0x00}, {0x8C799966u, 0x00}, {0x8C799967u, 0x00},
    {0x8C799968u, 0x00}, {0x8C799979u, 0x00}, {0x8C79997Au, 0x00}, {0x8C79997Fu, 0x00}, {0x8C799980u, 0x00},
    {0x8C799981u, 0x00}, {0x8C799983u, 0x00}, {0x8C799984u, 0x00}, {0x8C799A43u, 0x00}, {0x8C799A44u, 0x00},
    {0x8C799A84u, 0x02}, {0x8C799A88u, 0x00}, {0x8C799A89u, 0x00}, {0x8C799A8Eu, 0xFF}, {0x8C799A8Fu, 0xFF},
    {0x8C799B4Au, 0x00}, {0x8C799BBCu, 0x00}};
static const SkipCtx k_ctx_00D0_7[] = {{0x8C749308u, 0x07}, {0x8C749309u, 0x00}, {0x8C7989E0u, 0x00}, {0x8C7989E1u,
    0x00}, {0x8C7998B8u, 0x00}, {0x8C7998C3u, 0x00}, {0x8C799909u, 0x00}, {0x8C799A20u, 0x00}, {0x8C799A22u, 0x00},
    {0x8C799A24u, 0x00}, {0x8C799A30u, 0x00}, {0x8C799A31u, 0x00}, {0x8C799A33u, 0x00}, {0x8C799A35u, 0x00},
    {0x8C799A37u, 0x00}, {0x8C799A38u, 0x00}, {0x8C799A3Eu, 0x00}, {0x8C799A3Fu, 0x00}, {0x8C799A40u, 0x00},
    {0x8C799A41u, 0x00}, {0x8C799A43u, 0x00}, {0x8C799A44u, 0x00}, {0x8C799AB4u, 0x02}, {0x8C799AB8u, 0x00},
    {0x8C799AB9u, 0x00}, {0x8C799ABEu, 0xFF}, {0x8C799ABFu, 0xFF}, {0x8C799B99u, 0x00}, {0x8C799B9Au, 0x00},
    {0x8C799B9Bu, 0x00}, {0x8C799BABu, 0x00}};
const SkipProven g_skip_proven[] = {
    {0x0001, 0, 256, 0x1A32BB5Au, 45, k_ctx_0001_0}, /* proven on the PC: 10 runs, path "story start char 0", start
     * sonic; window unique among the 203 scene scripts with 256 bytes at their entry */
    {0x0030, 2, 256, 0x0AFE3C79u, 33, k_ctx_0030_2}, /* proven on the PC: 9 runs, path "story start char 2", start
     * title-set; window unique among the 203 scene scripts with 256 bytes at their entry */
    {0x0030, 2, 256, 0x0AFE3C79u, 33, k_ctx_0030_2_2}, /* proven on the PC: 9 runs, path "story start char 2 on a copy
     * of a played card (flag 0xA6 set)", start title-set; window unique among the 203 scene scripts with 256 bytes at
     * their entry */
    {0x0060, 5, 256, 0x14155715u, 27, k_ctx_0060_5}, /* proven on the PC: 12 runs, path "story start char 5", start
     * title-set; window unique among the 203 scene scripts with 256 bytes at their entry */
    {0x0080, 3, 256, 0xD46BF54Au, 26, k_ctx_0080_3}, /* proven on the PC: 14 runs, path "story start char 3", start
     * title-set; window unique among the 203 scene scripts with 256 bytes at their entry */
    {0x00D0, 7, 256, 0xADAB68CAu, 31, k_ctx_00D0_7}, /* proven on the PC: 15 runs, path "story start char 7", start
     * title-set; window unique among the 203 scene scripts with 256 bytes at their entry */
    {0xFFFF, 0, 0, 0, 0, 0},
};

/* Story movies on an open card, by MOVIE.BIN's file index (story movie N plays index N + 1): movies 1 to 6 and 8
 * (indices 2 to 7 and 9) share one stop path, measured on the PC with presses in start-up, early and late for movies
 * 2, 4 and 5 (RAM, saved state, store log and card as watching, but the card's time stamp). Movie 7 (index 8, the Egg
 * Carrier's) stops by a branch of its own that can leave draw scratch behind: closed there. */
const u16 g_skip_movies_open = 1u << 2 | 1u << 3 | 1u << 4 | 1u << 5 | 1u << 6 | 1u << 7 | 1u << 9;

/* MOVIE.BIN's two thread-loop entries: FNV-1a of their first 16 bytes while it is loaded (as core/fast/fast.c
 * checks them); other bytes there: no movie skip */
const struct SkipSig g_skip_movie_sig[2] = {{0x00ECF91Cu, 0x07D9BBC1u}, {0x00ECF9FAu, 0x4474DD2Eu}};

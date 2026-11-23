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
 * on a blank card, in fast mode, a skip at every kind of moment (the first skippable field, one field inside each
 * window between two writes of the variables the end function reads, the last field before the end function, a press
 * in a voice load) left the saved state at full value, the order of the events and the card after the next save as
 * watching does, but the play time, the two checksums and the time stamp. The window: the first 256 bytes at the scene's entry
 * (no other of the 207 scripts shares them; equal at the scene's first and last field of a watched run). */
const SkipProven g_skip_proven[] = {
    {0x0001, 0, 256, 0x1A32BB5Au}, /* Sonic's opening in Station Square */
    {0x002B, 0, 256, 0xCAE0ADC0u}, /* Sonic before the Chaos 0 fight */
    {0x0060, 5, 256, 0x14155715u}, /* Amy's opening */
    {0x0061, 5, 256, 0xC0FCB35Bu}, /* Amy after her opening movie */
    {0xFFFF, 0, 0, 0},
};

/* Story movies on an open card: not yet (three movies are to be measured first; one is) */
const int g_skip_movies_open = 0;

/* MOVIE.BIN's two thread-loop entries: FNV-1a of their first 16 bytes while it is loaded (as core/fast/fast.c
 * checks them); other bytes there: no movie skip */
const struct SkipSig g_skip_movie_sig[2] = {{0x00ECF91Cu, 0x07D9BBC1u}, {0x00ECF9FAu, 0x4474DD2Eu}};

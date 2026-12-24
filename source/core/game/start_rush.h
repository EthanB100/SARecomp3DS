/* The game's start without waiting (config start_wait=0; host SA_START_RUSH=1 with SA_AUDIO_CLOCK=real).
 *
 * From the first field to the film with the company's name the game shows a black picture and plays no sound: 206 fields
 * in its 50 Hz mode, 4.1 seconds. The app needs about .6 s for them; the frame limiter used to sleep the rest. With this
 * rule it does not: the fields run one behind the other, and the film begins about 3.5 s sooner. The game counts its own
 * fields, so it does the same in each of them.
 * Counted on the PC, field by field: every picture of fields 1 to 206 is black (the first that is not is that of field
 * 217), the film's first picture is decoded in field 207, the first voice of the sound chip starts in field 215.
 *
 * Only the sound side runs by real time in the app (core/sound/aica.h, the real-time clock), so for these fields the game
 * runs ahead of the sound program. The start asks nothing of it that takes time: with the simulated real-time clock the
 * film begins in the same field with and without the rule (docs/design/boot-and-hle.md). */
#ifndef START_RUSH_H
#define START_RUSH_H
#include "core/types.h"

enum { START_RUSH_LAST = 206 }; /* the last field that may be shorter than its time */

/* Asked after each field, field counting from 1: 1 = the next one may begin at once. over: 0 at the start, 1 from the
 * first "no" on (or from the caller, where the rule is not wanted), and it stays 1: never again in this session.
 * pictures: movie_native_pictures(), key_ons: aica_stats()->key_ons. */
static inline int start_rush(int *over, u32 field, u32 pictures, u32 key_ons) {
    if (field > START_RUSH_LAST || pictures || key_ons) *over = 1;
    return !*over;
}
#endif

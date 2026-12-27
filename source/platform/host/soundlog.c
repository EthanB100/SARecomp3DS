/* Host runner: SA_SOUNDLOG=file, a line of the sound chip's load per field (any engine, any sound clock):
 *   field level act state event | channels a sample: playing, of them unheard, of them lazy | key-ons
 * The console's sound thread has a fixed cost and one for each channel that is heard; tools/reports/soundload.py
 * makes seconds and places of these lines. Reads only. */

#include "core/game/sa_vars.h"
#include "core/sound/aica.h"

#include <stdio.h>
#include <stdlib.h>

void soundlog_field(u32 field) {
    static FILE *o;
    static int on = -1;
    static AicaStats l;
    if (on < 0) on = getenv("SA_SOUNDLOG") && (o = fopen(getenv("SA_SOUNDLOG"), "w")) != NULL;
    if (!on) return;
    aica_sync();
    const AicaStats *s = aica_stats();
    const double n = s->samples > l.samples ? (double)(s->samples - l.samples) : 1.0;
    fprintf(o, "%u %u %u %X %d %.2f %.2f %.2f %u %u\n", field, sa_rd16(SA_V_LEVEL), sa_rd16(SA_V_ACT), sa_rd16(SA_V_LSTATE),
            (s32)sa_rd32(SA_V_EVENT), (double)(s->channel_samples - l.channel_samples) / n,
            (double)(s->quiet_samples - l.quiet_samples) / n, (double)(s->lazy_samples - l.lazy_samples) / n,
            s->key_ons - l.key_ons, (unsigned)(s->samples - l.samples));
    l = *s;
}

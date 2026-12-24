#pragma once
/* Host only, included by hle.c: SA_GD_CHECK=1 serves every disc command both ways. After a command, whichever way it went
 * (the kept files, long requests, the parts of 16 sectors), a reader that shares nothing with it, handles of its own and one
 * seek and read for each sector, reads the same sectors again and compares them with what lies in guest memory. One line for
 * each difference (up to 20) and the counts at exit, whose last word is OK or FAILED. */
static struct { int on; u32 cmds[3], sectors[3], bad, blind; FILE *f[8]; } g_gdc = {-1, {0}, {0}, 0, 0, {0}};
static void gdc_end(void) {
    printf("gd check: commands %u by parts, %u kept, %u long (sectors %u, %u, %u); %u not in memory that can be read back;"
           " %u sectors differ: %s\n", g_gdc.cmds[0], g_gdc.cmds[1], g_gdc.cmds[2], g_gdc.sectors[0], g_gdc.sectors[1],
           g_gdc.sectors[2], g_gdc.blind, g_gdc.bad, g_gdc.bad ? "FAILED" : "OK");
}
static void gd_check(u32 fad, u32 count, u32 addr, int way) {
    if (g_gdc.on < 0) {
        const char *v = getenv("SA_GD_CHECK");
        g_gdc.on = v && *v && *v != '0';
        if (g_gdc.on) atexit(gdc_end);
    }
    if (!g_gdc.on || !count) return;
    const u32 p = addr & 0x1FFFFFFFu;
    const u8 *m = NULL;
    if (p >= 0x0C000000u && p < 0x10000000u && count * 2048u <= RAM_SIZE - (p & (RAM_SIZE - 1u))) m = g_ram + (p & (RAM_SIZE - 1u));
    if (p >= 0x04000000u && p < 0x05000000u && count * 2048u <= VRAM_SIZE - (p & (VRAM_SIZE - 1u))) m = g_vram + (p & (VRAM_SIZE - 1u));
    g_gdc.cmds[way]++;
    g_gdc.sectors[way] += count;
    if (!m) { g_gdc.blind++; return; }
    for (u32 i = 0; i < count; i++) {
        u8 b[2048];
        const GdTrack *t = gd_track_for(fad + i);
        size_t got = 0;
        if (t && t->f) {
            FILE **f = &g_gdc.f[t - g_tracks];
            if (!*f) *f = fopen(t->path, "rb");
            const u32 ss = t->sector_size;
            if (*f && fseek(*f, (long)(fad + i - t->fad) * (long)ss + (ss == 2352 ? 16 : 0), SEEK_SET) == 0) got = fread(b, 1, 2048, *f);
        }
        if (got != 2048) memset(b, 0, 2048);
        if (memcmp(b, m + i * 2048u, 2048) && g_gdc.bad++ < 20)
            printf("gd check: DIFFERENT fad %u, sector %u of %u at %u, to %08X (way %d)\n", fad + i, i, count, fad, addr, way);
    }
}
#define GD_CHECK(fad, count, addr, way) gd_check(fad, count, addr, way)

/* SA_MOVIELOG=path (host diagnosis, logging only: changes no guest state). One line per field:
 *   f <field> c <scene category> i <instructions> n <native> s <SHC division native> r <renders>
 *     [<content hash of the render's textures>@<instructions into the field>/<polys> ...]
 *     e <how the field ended (fast mode)> <pc> y <yields> p <poll stops> w <wait stops> a <advances> l <lines>
 * The texture hash covers the texture bytes only (not their address), so the same movie picture uploaded into
 * the other buffer hashes the same: fast and exact runs compare picture by picture. Frames with more than
 * MOVIELOG_MAXPOLY polygons are not hashed (gameplay; "-"). Used for the fast movie pacing check (tools/reports/movie_pace.py). */
#include <stdio.h>
#include <string.h>

#include "core/hw/dc_hw.h"
#include "core/fast/fast.h"
#include "core/hw/mem.h"
#include "core/natives/ninja_native.h"
#include "core/game/scene.h"
#include "core/sh4.h"
#include "core/natives/shcdiv_native.h"
#include "core/video/ta.h"

#define MOVIELOG_MAXPOLY 16
static FILE *g_ml;
static void (*g_ml_next)(const PvrFrame *f);
static u64 g_ml_i0, g_ml_n0, g_ml_s0;
static FastStats g_ml_fs0;
static char g_ml_buf[1024];
static int g_ml_len, g_ml_renders;
static SceneCtx g_ml_sc;

static u32 ml_hash(u32 h, u32 start, u32 len) {
    for (u32 o = start & ~3u; o < start + len; o += 4) {
        u32 v;
        memcpy(&v, g_vram + (o & (VRAM_SIZE - 1)), 4);
        h = (((h >> 19) | (h << 13)) ^ v) * 16777619u;
    }
    return h;
}

static void ml_hook(const PvrFrame *f) {
    g_ml_renders++;
    u32 np = 0;
    for (u32 t = 0; t < f->ntris; t++) if (f->tri_poly[t] + 1 > np) np = f->tri_poly[t] + 1;
    if (g_ml_len < (int)sizeof g_ml_buf - 64) {
        u64 at = g_cpu.cycles - g_ml_i0;
        if (np <= MOVIELOG_MAXPOLY) {
            u32 h = 2166136261u, last_tcw = ~0u, last_tsp = ~0u;
            for (u32 i = 0; i < np; i++) {
                const PvrPoly *q = &f->polys[i];
                if (!(q->pcw & 8)) continue; /* untextured */
                if (q->tcw == last_tcw && q->tsp == last_tsp) continue;
                last_tcw = q->tcw;
                last_tsp = q->tsp;
                u32 s, n;
                pvr_tex_range(f, q->tcw, q->tsp, &s, &n);
                h = ml_hash(h, s, n);
            }
            g_ml_len += snprintf(g_ml_buf + g_ml_len, sizeof g_ml_buf - g_ml_len, " %08X@%llu/%u", (unsigned)h,
                                 (unsigned long long)at, (unsigned)np);
        } else
            g_ml_len += snprintf(g_ml_buf + g_ml_len, sizeof g_ml_buf - g_ml_len, " -@%llu/%u", (unsigned long long)at,
                                 (unsigned)np);
    }
    if (g_ml_next) g_ml_next(f);
}

int movielog_open(const char *path) {
    if (!(g_ml = fopen(path, "w"))) return 0;
    g_ml_next = g_pvr_render_hook;
    g_pvr_render_hook = ml_hook;
    scene_ctx_init(&g_ml_sc);
    g_ml_i0 = g_cpu.cycles;
    g_ml_n0 = g_native_insns;
    g_ml_s0 = g_shcdiv_insns;
    g_ml_fs0 = g_fast_stats;
    return 1;
}

double rtsim_wall_ms(void); /* rtsim.c: the simulated wall clock (SA_AUDIO_CLOCK=real), else 0 */

void movielog_field(u32 field) {
    if (!g_ml) return;
    SceneInfo si;
    scene_read(&g_ml_sc, &si);
    u32 epc = 0;
    const char *ek = g_fast ? fast_field_end_kind(&epc) : "x";
    const FastStats *s = &g_fast_stats;
    char tw[32] = "";
    double t = rtsim_wall_ms(); /* with SA_AUDIO_CLOCK=real: " t <simulated wall ms>" at the end */
    if (t > 0) snprintf(tw, sizeof tw, " t %.1f", t);
    fprintf(g_ml, "f %u c %d i %llu n %llu s %llu r %d%s e %s %08X y %llu p %llu w %llu a %llu l %llu%s\n", (unsigned)field,
            si.cat, (unsigned long long)(g_cpu.cycles - g_ml_i0), (unsigned long long)(g_native_insns - g_ml_n0),
            (unsigned long long)(g_shcdiv_insns - g_ml_s0), g_ml_renders, g_ml_buf, ek, (unsigned)epc,
            (unsigned long long)(s->yields - g_ml_fs0.yields), (unsigned long long)(s->stops_poll - g_ml_fs0.stops_poll),
            (unsigned long long)(s->stops_wait - g_ml_fs0.stops_wait),
            (unsigned long long)(s->advances - g_ml_fs0.advances), (unsigned long long)(s->lines - g_ml_fs0.lines), tw);
    g_ml_i0 = g_cpu.cycles;
    g_ml_n0 = g_native_insns;
    g_ml_s0 = g_shcdiv_insns;
    g_ml_fs0 = g_fast_stats;
    g_ml_len = 0;
    g_ml_buf[0] = 0;
    g_ml_renders = 0;
}

void movielog_close(void) {
    if (g_ml) fclose(g_ml);
    g_ml = NULL;
}

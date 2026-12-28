/* Replay checkpoints, pokes and arrivals from a session log (replog.h). */
#include "core/game/replog.h"
#include "core/game/warp.h"
#include "core/game/sawarp.h"
#include "core/hw/gameid_tab.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *g_replog_game_now;
int g_replog_image_differs;
int (*g_replog_cpu)(u32 *pc, u32 *r15);
void (*g_replog_movie_stop)(void);

void replog_init(RepLog *r) { memset(r, 0, sizeof *r); }

void replog_free(RepLog *r) {
    free(r->hash);
    free(r->poke);
    free(r->arr);
    free(r->fwant);
    free(r->fsw);
    free(r->lwant);
    free(r->lsw);
    free(r->skip);
    memset(r, 0, sizeof *r);
}

static int grow(void **p, u32 *cap, u32 n, size_t sz) {
    if (n < *cap) return 1;
    u32 nc = *cap ? *cap * 2 : 256;
    void *q = realloc(*p, (size_t)nc * sz);
    if (!q) return 0;
    *p = q;
    *cap = nc;
    return 1;
}

static int complete(const char *line) {
    size_t l = strlen(line);
    return l > 0 && line[l - 1] == '\n';
}

/* The fields of a game: line (after "game: "), gameid.h. */
typedef struct GameFields {
    unsigned snap, file, dir;
    char snap_ok[8], prod[11], vers[7], area[9], disc_ok[8], dstate[20], first[20];
    int check;
} GameFields;

static int game_parse(const char *s, GameFields *g) {
    return sscanf(s, "snapshot %8x %7s file %8x disc \"%10[^\"]\" \"%6[^\"]\" area \"%8[^\"]\" %7s dir %8x %19s 1st %19s"
                  " check %d", &g->snap, g->snap_ok, &g->file, g->prod, g->vers, g->area, g->disc_ok, &g->dir,
                  g->dstate, g->first, &g->check) == 11;
}

/* One game: line's fields that differ from the other's, appended to out. */
static void game_diff(char *out, size_t n, const GameFields *g, const GameFields *o) {
    size_t k = 0;
#define GF_ADD(...) do { if (k < n) k += (size_t)snprintf(out + k, n - k, __VA_ARGS__); } while (0)
    out[0] = 0;
    if (g->snap != o->snap) GF_ADD(" snapshot %08X", g->snap);
    if (g->file != o->file) GF_ADD(" file %08X", g->file);
    if (strcmp(g->prod, o->prod) || strcmp(g->vers, o->vers)) GF_ADD(" disc \"%s\" \"%s\"", g->prod, g->vers);
    if (strcmp(g->area, o->area)) GF_ADD(" area \"%s\"", g->area);
    if (g->dir != o->dir || strcmp(g->dstate, o->dstate)) GF_ADD(" dir %08X %s", g->dir, g->dstate);
    if (strcmp(g->first, o->first)) GF_ADD(" 1st %s", g->first);
#undef GF_ADD
}

/* The recorded and the current game: line: one report line with the fields that differ. */
static void game_compare(const RepLog *r, void (*report)(const char *line)) {
    GameFields a, b;
    if (!r->have_game || !g_replog_game_now || !report) return;
    if (!game_parse(r->game, &a) || !game_parse(g_replog_game_now, &b)) return;
    /* One run hashed 1ST_READ.BIN's content (check 2), the other compared its record only: the hashing
     * run's verdict as the other would see it. moved (stock content elsewhere) is record-differs;
     * content-differs is either verdict (the line does not say whether the record differs too). */
    if ((a.check >= 2) != (b.check >= 2)) {
        GameFields *h = a.check >= 2 ? &a : &b, *l = a.check >= 2 ? &b : &a;
        if (!strcmp(h->first, "moved")) strcpy(h->first, "record-differs");
        else if (!strcmp(h->first, "content-differs") &&
                 (!strcmp(l->first, "stock") || !strcmp(l->first, "record-differs")))
            strcpy(h->first, l->first);
    }
    char ra[160], rb[160], line[360];
    game_diff(ra, sizeof ra, &a, &b);
    if (!ra[0]) return;
    game_diff(rb, sizeof rb, &b, &a);
    snprintf(line, sizeof line, "replay game MISMATCH: recorded%s now%s", ra, rb);
    report(line);
    /* the start-up image alone differs in the usual case: a recording made on the PC installer's snapshot replayed
     * after the app prepared its own from the disc (or the other way round). Their game is the same, their RAM is
     * not, so every checkpoint's RAM hash differs: said in plain words */
    if (a.file != b.file) {
        g_replog_image_differs = 1;
        snprintf(line, sizeof line,
                 "replay: the start-up image here (%08X%s) is not the one this recording was made on (%08X%s): "
                 "every checkpoint will differ; replay it with the image it was recorded on", b.file,
                 b.file == GAMEID_COLD_FNV ? ", prepared from the disc" : "", a.file,
                 a.file == GAMEID_COLD_FNV ? ", prepared from the disc" : "");
        report(line);
    }
}

/* A poke warp_apply_logged would apply: size 1, 2 or 4, aligned, in main RAM. */
static int poke_valid(u32 addr, int size) {
    return (size == 1 || size == 2 || size == 4) && !(addr & (u32)(size - 1)) && (addr & 0x1C000000u) == 0x0C000000u &&
           addr < 0xE0000000u;
}

int replog_sound_output(const char *line) {
    static const char *const k[2] = {"sound: output stereo", "sound: output mono"};
    for (int i = 0; i < 2; i++) {
        const size_t n = strlen(k[i]);
        if (!strncmp(line, k[i], n) && (line[n] == '\n' || line[n] == '\r')) return i;
    }
    return -1;
}

int replog_line(RepLog *r, const char *line) {
    unsigned fr, a, b, c, req, bits, lv, act, ch, mode, after;
    char kind[16], why[48];
    if (!complete(line)) return REPLOG_NONE;
    if (!strncmp(line, "game: ", 6)) {
        GameFields g;
        if (!game_parse(line + 6, &g)) return REPLOG_NONE;
        if (!r->have_game) {
            size_t n = strcspn(line + 6, "\r\n");
            if (n >= sizeof r->game) n = sizeof r->game - 1;
            memcpy(r->game, line + 6, n);
            r->game[n] = 0;
            r->have_game = 1;
        }
        return REPLOG_GAME;
    }
    if (!strncmp(line, "hash: ", 6)) {
        if (sscanf(line, "hash: frame %u %x %x %x", &fr, &a, &b, &c) != 4) return REPLOG_NONE;
        if (!grow((void **)&r->hash, &r->chash, r->nhash, sizeof *r->hash)) { r->oom = 1; return REPLOG_NONE; }
        RepHash *h = &r->hash[r->nhash++];
        h->frame = fr; h->h[0] = a; h->h[1] = b; h->h[2] = c;
        return REPLOG_HASH;
    }
    if (!strncmp(line, "poke: ", 6)) {
        if (sscanf(line, "poke: frame %u w%u %x %x old %x req %u %47s", &fr, &bits, &a, &b, &c, &req, why) != 7)
            return REPLOG_NONE;
        if (bits != 8 && bits != 16 && bits != 32) return REPLOG_NONE;
        if (!grow((void **)&r->poke, &r->cpoke, r->npoke, sizeof *r->poke)) { r->oom = 1; return REPLOG_NONE; }
        RepPoke *p = &r->poke[r->npoke++];
        p->frame = fr; p->size = (int)(bits / 8); p->addr = a; p->val = b; p->old = c; p->req = req; p->seq = r->seq++;
        p->kind = !strncmp(why, "scene_skip:flag", 15) ? REPLOG_PK_FLAG
                  : !strncmp(why, "scene_skip:", 11)    ? REPLOG_PK_SCENE
                  : !strcmp(why, "movie_skip:stop")     ? REPLOG_PK_MOVIE
                                                        : REPLOG_PK_PLAIN;
        return REPLOG_POKE;
    }
    if (!strncmp(line, "skip: ", 6)) {
        unsigned ev, t, top, sp, osp, n;
        if (sscanf(line, "skip: frame %u scene EV%x char %u thread %x top %x sp %x oldsp %x pokes %u", &fr, &ev, &ch,
                   &t, &top, &sp, &osp, &n) != 8)
            return REPLOG_NONE;
        if (!grow((void **)&r->skip, &r->cskip, r->nskip, sizeof *r->skip)) { r->oom = 1; return REPLOG_NONE; }
        RepSkip *k = &r->skip[r->nskip++];
        k->frame = fr; k->ev = ev; k->thread = t; k->top = top; k->sp = sp; k->oldsp = osp; k->pokes = n;
        return REPLOG_SKIP;
    }
    if (!strncmp(line, "fps60: ", 7)) {
        int m, v;
        unsigned w, p, n;
        if (sscanf(line, "fps60: mode %d video %d from %u", &m, &v, &fr) == 3) {
            if (!r->have_fps60) { r->have_fps60 = 1; r->fps60_mode = m; r->fps60_from = fr; }
            return REPLOG_FPS60;
        }
        if (sscanf(line, "fps60: frame %u want %u", &fr, &w) == 2) {
            if (!grow((void **)&r->fwant, &r->cfwant, r->nfwant, sizeof *r->fwant)) { r->oom = 1; return REPLOG_NONE; }
            RepFps *x = &r->fwant[r->nfwant++];
            x->frame = fr; x->a = w; x->b = 0;
            return REPLOG_FPS60;
        }
        if (sscanf(line, "fps60: field %u line %u cadence %u,%u", &fr, &w, &p, &n) == 4) {
            if (!grow((void **)&r->fsw, &r->cfsw, r->nfsw, sizeof *r->fsw)) { r->oom = 1; return REPLOG_NONE; }
            RepFps *x = &r->fsw[r->nfsw++];
            x->frame = fr; x->a = w; x->b = p * 10u + n;
            return REPLOG_FPS60;
        }
        return REPLOG_NONE;
    }
    if (!strncmp(line, "fast: proven waits o", 20)) { /* the proven waits' state (core/fast/fast.h fast_init) */
        int on = !strncmp(line + 19, "on", 2) && (line[21] == ' ' || line[21] == '\n' || line[21] == '\r' || !line[21]);
        int off = !strncmp(line + 19, "off", 3);
        if ((on || off) && !r->have_proven) { r->have_proven = 1; r->proven = on; }
        return REPLOG_NONE;
    }
    if (!strncmp(line, "fast: trifar o", 14)) { /* the sphere query's far triangles (core/natives/trifar_guest.h) */
        if (!r->have_trifar) { r->have_trifar = 1; r->trifar = line[14] == 'n'; }
        return REPLOG_NONE;
    }
    if (!strncmp(line, "fast: objfar o", 14)) { /* the placed objects that are too far away (core/natives/objfar.h) */
        if (!r->have_objfar) { r->have_objfar = 1; r->objfar = line[14] == 'n'; }
        return REPLOG_NONE;
    }
    if (!strncmp(line, "fast: unseen o", 14)) { /* a model outside the picture left at once (core/natives/unseen.h) */
        if (!r->have_unseen) { r->have_unseen = 1; r->unseen = line[14] == 'n'; }
        return REPLOG_NONE;
    }
    if (!strncmp(line, "fast: water ", 12)) { /* the sheets of water (core/natives/water.h) */
        if (!r->have_water) { r->have_water = 1; r->water = atoi(line + 12); }
        return REPLOG_NONE;
    }
    if (!strncmp(line, "fast: hidden o", 14)) { /* the work of the step that is not drawn (core/natives/hidden.h) */
        if (!r->have_hidden) { r->have_hidden = 1; r->hidden = line[14] == 'n'; }
        return REPLOG_NONE;
    }
    if (!strncmp(line, "fast: tails once o", 18)) { /* Tails drawn once (core/natives/tailsonce.h) */
        if (!r->have_tails_once) { r->have_tails_once = 1; r->tails_once = line[18] == 'n'; }
        return REPLOG_NONE;
    }
    if (!strncmp(line, "sound: ", 7)) { /* the game's Sound Output at the start (core/hw/dc_hw.h) */
        const int s = replog_sound_output(line);
        if (s >= 0 && !r->have_sound) { r->have_sound = 1; r->sound = s; }
        return REPLOG_NONE;
    }
    if (!strncmp(line, "maple: busword o", 16)) { /* the controller bus's list (core/hw/dc_hw.h g_busword) */
        if (!r->have_busword) { r->have_busword = 1; r->busword = line[16] == 'n'; }
        return REPLOG_NONE;
    }
    if (!strncmp(line, "lag: ", 5)) { /* the lag step (core/fast/lagstep.h) */
        int m;
        unsigned w, tot;
        char st[4];
        if (sscanf(line, "lag: mode %d", &m) == 1) {
            if (!r->have_lag) { r->have_lag = 1; r->lag_mode = m; }
            return REPLOG_LAG;
        }
        if (sscanf(line, "lag: frame %u want %u", &fr, &w) == 2) {
            if (!grow((void **)&r->lwant, &r->clwant, r->nlwant, sizeof *r->lwant)) { r->oom = 1; return REPLOG_NONE; }
            RepFps *x = &r->lwant[r->nlwant++];
            x->frame = fr; x->a = w; x->b = 0;
            return REPLOG_LAG;
        }
        if (sscanf(line, "lag: third %u line %u total %u", &fr, &w, &tot) == 3) { /* mode 4: wish and decision in one */
            if (!grow((void **)&r->lwant, &r->clwant, r->nlwant, sizeof *r->lwant) ||
                !grow((void **)&r->lsw, &r->clsw, r->nlsw, sizeof *r->lsw)) { r->oom = 1; return REPLOG_NONE; }
            RepFps *x = &r->lwant[r->nlwant++];
            x->frame = fr; x->a = 1; x->b = 0;
            x = &r->lsw[r->nlsw++];
            x->frame = fr; x->a = w; x->b = 0x80000000u | tot;
            return REPLOG_LAG;
        }
        if (sscanf(line, "lag: field %u line %u %3s total %u", &fr, &w, st, &tot) == 4 &&
            (!strcmp(st, "on") || !strcmp(st, "off"))) {
            if (!grow((void **)&r->lsw, &r->clsw, r->nlsw, sizeof *r->lsw)) { r->oom = 1; return REPLOG_NONE; }
            RepFps *x = &r->lsw[r->nlsw++];
            x->frame = fr; x->a = w; x->b = (st[1] == 'n' ? 0x80000000u : 0u) | tot;
            return REPLOG_LAG;
        }
        return REPLOG_NONE;
    }
    if (!strncmp(line, "warp: ", 6)) {
        if (sscanf(line, "warp: frame %u req %u %15s level %u act %u char %u mode %x after %u", &fr, &req, kind, &lv,
                   &act, &ch, &mode, &after) != 8)
            return REPLOG_NONE;
        if (strcmp(kind, "arrived") && strcmp(kind, "arrived-other") && strcmp(kind, "route-arrived")) return REPLOG_NONE;
        if (!grow((void **)&r->arr, &r->carr, r->narr, sizeof *r->arr)) { r->oom = 1; return REPLOG_NONE; }
        RepArrive *w = &r->arr[r->narr++];
        w->frame = fr; w->req = req; w->lv = lv; w->act = act; w->ch = ch; w->mode = mode; w->seq = r->seq++;
        return REPLOG_ARRIVE;
    }
    return REPLOG_NONE;
}

/* insertion sorts: the logs are already (nearly) in frame order */
void replog_finish(RepLog *r) {
    for (u32 i = 1; i < r->nhash; i++) {
        RepHash t = r->hash[i];
        u32 j = i;
        while (j > 0 && r->hash[j - 1].frame > t.frame) { r->hash[j] = r->hash[j - 1]; j--; }
        r->hash[j] = t;
    }
    for (u32 i = 1; i < r->npoke; i++) {
        RepPoke t = r->poke[i];
        u32 j = i;
        while (j > 0 && r->poke[j - 1].frame > t.frame) { r->poke[j] = r->poke[j - 1]; j--; }
        r->poke[j] = t;
    }
    for (u32 i = 1; i < r->narr; i++) {
        RepArrive t = r->arr[i];
        u32 j = i;
        while (j > 0 && r->arr[j - 1].frame > t.frame) { r->arr[j] = r->arr[j - 1]; j--; }
        r->arr[j] = t;
    }
    for (u32 i = 1; i < r->nskip; i++) {
        RepSkip t = r->skip[i];
        u32 j = i;
        while (j > 0 && r->skip[j - 1].frame > t.frame) { r->skip[j] = r->skip[j - 1]; j--; }
        r->skip[j] = t;
    }
    r->ihash = r->ipoke = r->iarr = r->iskip = 0;
    r->ifwant = r->ifsw = 0; /* both in log order: the log writes them in frame order */
    r->ilwant = r->ilsw = 0;  /* the lag step's, the same */
}

const RepHash *replog_hashes(RepLog *r, u32 frame, u32 *n) {
    while (r->ihash < r->nhash && r->hash[r->ihash].frame < frame) r->ihash++;
    u32 k = r->ihash;
    while (k < r->nhash && r->hash[k].frame == frame) k++;
    *n = k - r->ihash;
    return *n ? &r->hash[r->ihash] : NULL;
}

static u32 phys(u32 a) { return a & (RAM_SIZE - 1); }

/* The scene skip's group of boundary `frame` (pokes [i0, i1) of that frame): NULL when it may be written, else the
 * check that failed. */
static const char *skip_group_check(const RepLog *r, u32 i0, u32 i1, const RepSkip *k) {
    if (sa_rd32(SA_V_EVENT) != k->ev) return "event";
    if (sa_rd32(0x8C7491ECu) != 0x8C7491E0u) return "handle";
    if (sa_rd32(0x8C7491E4u) != k->thread || !k->thread) return "thread";
    u32 t = k->thread;
    if (sa_rd32(t + 20) != k->top) return "top";
    if (sa_rd32(t + 32) != 1) return "state";
    if (sa_rd32(t + 16) != k->oldsp) return "oldsp";
    if (phys(sa_rd32(0x8C7A0948u)) == phys(t)) return "current";
    u32 pc, r15;
    if (!g_replog_cpu || !g_replog_cpu(&pc, &r15)) return "cpu";
    if (phys(r15) >= phys(t) && phys(r15) <= phys(k->top)) return "r15";
    if (phys(pc) >= phys(0x8C099900u) && phys(pc) < phys(0x8C099D00u)) return "pc";
    u32 nframe = 0, nsp = 0, nflag = 0, n = 0, slots = 0;
    for (u32 i = i0; i < i1; i++) {
        const RepPoke *p = &r->poke[i];
        if (p->kind != REPLOG_PK_SCENE && p->kind != REPLOG_PK_FLAG) continue;
        n++;
        if (p->kind == REPLOG_PK_FLAG) {
            if (p->size != 1 || phys(p->addr) < phys(0x8C799860u) || phys(p->addr) >= phys(0x8C799860u) + 512u)
                return "flag";
            nflag++;
        } else if (p->size == 4 && phys(p->addr) == phys(t + 16)) {
            if (p->val != k->top - 68u || p->old != k->oldsp) return "sp";
            nsp++;
        } else if (p->size == 4 && !(p->addr & 3) && phys(p->addr) >= phys(k->top) - 68u &&
                   phys(p->addr) < phys(k->top)) {
            /* the ten slots the restart frame writes (sceneskip_frame_words): 4-20 and 52-68 below the top */
            u32 off = phys(k->top) - phys(p->addr), bit = 1u << (off / 4);
            if ((off > 20 && off < 52) || (slots & bit)) return "frame";
            slots |= bit;
            nframe++;
        } else
            return "frame";
    }
    if (nframe != 10 || nsp != 1 || nflag > 1 || n != k->pokes) return "group";
    return NULL;
}

int replog_boundary(RepLog *r, u32 frame, void (*report)(const char *line)) {
    char b[200];
    int bad = 0;
    if (!r->game_done) { /* the first boundary: the recorded boot's identity against this one's */
        r->game_done = 1;
        game_compare(r, report);
    }
    while (r->iarr < r->narr && r->arr[r->iarr].frame < frame) r->iarr++;
    for (; r->iarr < r->narr && r->arr[r->iarr].frame == frame; r->iarr++) {
        const RepArrive *w = &r->arr[r->iarr];
        u32 lv = sa_rd16(SA_V_LEVEL), act = sa_rd16(SA_V_ACT), ch = sa_rd16(SA_V_CHAR), mode = sa_rd32(SA_V_GAMEMODE);
        int ok = lv == w->lv && act == w->act && ch == w->ch && mode == w->mode;
        if (ok) r->arr_ok++;
        else {
            r->arr_bad++;
            bad++;
            if (!r->first_bad) r->first_bad = frame;
        }
        if (report) {
            if (ok) snprintf(b, sizeof b, "replay warp req %u arrived match", (unsigned)w->req);
            else
                snprintf(b, sizeof b, "replay warp req %u arrived MISMATCH frame %u: have level %u act %u char %u mode %X,"
                         " want %u %u %u %X", (unsigned)w->req, (unsigned)frame, (unsigned)lv, (unsigned)act,
                         (unsigned)ch, (unsigned)mode, (unsigned)w->lv, (unsigned)w->act, (unsigned)w->ch,
                         (unsigned)w->mode);
            report(b);
        }
    }
    while (r->ipoke < r->npoke && r->poke[r->ipoke].frame < frame) r->ipoke++;
    while (r->iskip < r->nskip && r->skip[r->iskip].frame < frame) r->iskip++;
    const RepSkip *sk = r->iskip < r->nskip && r->skip[r->iskip].frame == frame ? &r->skip[r->iskip] : NULL;
    u32 i1 = r->ipoke;
    while (i1 < r->npoke && r->poke[i1].frame == frame) i1++;
    int group = -1; /* the scene skip's group: -1 not checked yet, 0 refused, 1 written */
    for (; r->ipoke < r->npoke && r->poke[r->ipoke].frame == frame; r->ipoke++) {
        const RepPoke *p = &r->poke[r->ipoke];
        if (p->kind == REPLOG_PK_SCENE || p->kind == REPLOG_PK_FLAG) {
            if (group < 0) {
                const char *why = sk ? skip_group_check(r, r->ipoke, i1, sk) : NULL;
                group = sk && !why;
                if (!group) {
                    r->poke_bad++;
                    if (sk) r->skip_bad++;
                    bad++;
                    if (!r->first_bad) r->first_bad = frame;
                    if (report) {
                        if (sk) snprintf(b, sizeof b, "replay skip MISMATCH frame %u %s", (unsigned)frame, why);
                        else
                            snprintf(b, sizeof b, "replay poke INVALID frame %u addr %08X (a scene skip's write"
                                     " without its record)", (unsigned)frame, (unsigned)p->addr);
                        report(b);
                    }
                } else
                    r->skip_ok++;
            }
            if (!group) continue;
            if (p->kind == REPLOG_PK_SCENE) { /* the frame words' old values are leftover stack bytes */
                sa_write(p->addr, 4, p->val);
                r->poke_ok++;
                continue;
            }
        }
        if (p->kind == REPLOG_PK_MOVIE) {
            r->movie_stops++;
            if (g_replog_movie_stop) g_replog_movie_stop(); /* the stop fence first */
        }
        int valid = poke_valid(p->addr, p->size); /* RAM is read only for a poke warp_apply_logged applies */
        u32 have = valid ? sa_rd(p->addr, p->size) : 0;
        int ok = valid && warp_apply_logged(p->addr, p->size, p->val, p->old);
        if (ok) r->poke_ok++;
        else {
            r->poke_bad++;
            bad++;
            if (!r->first_bad) r->first_bad = frame;
            if (report) {
                if (valid)
                    snprintf(b, sizeof b, "replay poke MISMATCH frame %u addr %08X have %X want %X", (unsigned)frame,
                             (unsigned)p->addr, (unsigned)have, (unsigned)p->old);
                else
                    snprintf(b, sizeof b, "replay poke INVALID frame %u addr %08X", (unsigned)frame, (unsigned)p->addr);
                report(b);
            }
        }
    }
    if (sk && group < 0) { /* a record without its writes (a log cut short): counted, nothing written */
        r->poke_bad++;
        r->skip_bad++;
        bad++;
        if (!r->first_bad) r->first_bad = frame;
        if (report) {
            snprintf(b, sizeof b, "replay skip MISMATCH frame %u no-writes", (unsigned)frame);
            report(b);
        }
    }
    return bad;
}

void replog_fps60_wants(RepLog *r, u32 frame, void (*want)(u32 frame, int draw60)) {
    while (r->ifwant < r->nfwant && r->fwant[r->ifwant].frame < frame) r->ifwant++;
    for (; r->ifwant < r->nfwant && r->fwant[r->ifwant].frame == frame; r->ifwant++)
        want(frame, r->fwant[r->ifwant].a == 60);
}

int replog_fps60_switch(RepLog *r, const char *line, void (*report)(const char *line)) {
    unsigned fr, ln, p, n;
    char b[200];
    if (sscanf(line, "fps60: field %u line %u cadence %u,%u", &fr, &ln, &p, &n) != 4) return 1;
    const RepFps *x = r->ifsw < r->nfsw ? &r->fsw[r->ifsw] : NULL;
    int ok = x && x->frame == fr && x->a == ln && x->b == p * 10u + n;
    if (x) r->ifsw++;
    if (ok) r->fsw_ok++;
    else {
        r->fsw_bad++;
        if (!r->first_bad) r->first_bad = fr ? fr : 1;
        if (report) {
            if (x)
                snprintf(b, sizeof b, "replay fps60 MISMATCH: switch at field %u line %u to %u,%u, logged field %u line %u to %u,%u",
                         fr, ln, p, n, (unsigned)x->frame, (unsigned)x->a, (unsigned)(x->b / 10u), (unsigned)(x->b % 10u));
            else
                snprintf(b, sizeof b, "replay fps60 MISMATCH: switch at field %u line %u to %u,%u, none logged", fr, ln, p, n);
            report(b);
        }
    }
    return ok;
}

u32 replog_fps60_switches_after(const RepLog *r, u32 frame) {
    u32 k = 0;
    for (u32 i = r->ifsw; i < r->nfsw; i++) k += r->fsw[i].frame >= frame;
    return k;
}

void replog_lag_wants(RepLog *r, u32 frame, void (*want)(u32 frame, int on)) {
    while (r->ilwant < r->nlwant && r->lwant[r->ilwant].frame < frame) r->ilwant++;
    for (; r->ilwant < r->nlwant && r->lwant[r->ilwant].frame == frame; r->ilwant++)
        want(frame, r->lwant[r->ilwant].a != 0);
}

int replog_lag_switch(RepLog *r, const char *line, void (*report)(const char *line)) {
    unsigned fr, ln, tot;
    char st[4] = "on", b[200]; /* a mode 4 line: a lag picture, as an "on" */
    if (sscanf(line, "lag: third %u line %u total %u", &fr, &ln, &tot) != 3 &&
        (sscanf(line, "lag: field %u line %u %3s total %u", &fr, &ln, st, &tot) != 4 ||
         (strcmp(st, "on") && strcmp(st, "off"))))
        return 1;
    u32 key = (st[1] == 'n' ? 0x80000000u : 0u) | tot;
    const RepFps *x = r->ilsw < r->nlsw ? &r->lsw[r->ilsw] : NULL;
    int ok = x && x->frame == fr && x->a == ln && x->b == key;
    if (x) r->ilsw++;
    if (ok) r->lsw_ok++;
    else {
        r->lsw_bad++;
        if (!r->first_bad) r->first_bad = fr ? fr : 1;
        if (report) {
            if (x)
                snprintf(b, sizeof b,
                         "replay lag MISMATCH: %s at field %u line %u total %u, logged %s at field %u line %u total %u",
                         st, fr, ln, tot, (x->b >> 31) ? "on" : "off", (unsigned)x->frame, (unsigned)x->a,
                         (unsigned)(x->b & 0x7FFFFFFFu));
            else
                snprintf(b, sizeof b, "replay lag MISMATCH: %s at field %u line %u total %u, none logged", st, fr, ln,
                         tot);
            report(b);
        }
    }
    return ok;
}

u32 replog_lag_switches_after(const RepLog *r, u32 frame) {
    u32 k = 0;
    for (u32 i = r->ilsw; i < r->nlsw; i++) k += r->lsw[i].frame >= frame;
    return k;
}

u32 replog_pokes_after(const RepLog *r, u32 frame) {
    u32 n = 0;
    for (u32 i = 0; i < r->npoke; i++) n += r->poke[i].frame > frame;
    return n;
}

u32 replog_arrivals_after(const RepLog *r, u32 frame) {
    u32 n = 0;
    for (u32 i = 0; i < r->narr; i++) n += r->arr[i].frame > frame;
    return n;
}

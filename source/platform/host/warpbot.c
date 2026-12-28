/* Host runner: the warp bot (SA_WARP). It takes Sonic Adventure (DC PAL
 * v1.003) to chosen levels/acts with a chosen character and moves the player
 * around, so block traces (SA_TRACE_BLOCKS) cover content nobody has played
 * on the host yet. See docs/COVERAGE.md.
 *
 *   SA_WARP=level,act,char        one target, e.g. 5,2,3 = Red Mountain act 2
 *                                 as Knuckles, 8,3,7 = Ice Cap act 3 as Big
 *   SA_WARP=char:lv,act;lv,act;.. a chain of targets for one character; "s"
 *                                 as the first target = wherever the story
 *                                 puts the character first (no redirect;
 *                                 refused after the first target, where the
 *                                 machine would have no level to arm);
 *                                 "lv,act@N" (or "s@N") gives that target N
 *                                 bot frames
 *   SA_BOT_FRAMES=N               bot frames per target (default 3000)
 *   SA_BOT_SEED=n                 seed of the bot's inputs (default 1)
 *   SA_BOT_LIVES=1                infinite lives (lives counter refilled
 *                                 between frames)
 *   SA_BOT_SHOTS=n                n frame dumps per target window
 *                                 (build/host/shot_TT_K.ppm; main.c turns
 *                                 the renderer on for the frames before)
 *
 * Character ids (SADX numbering): Sonic 0, Tails 2, Knuckles 3, Amy 5,
 * Gamma 6, Big 7. Level ids are SADX's (core/game/scene.c has the names).
 *
 * How the warp works: the bot is a client of the warp machine
 * (source/core/game/warp.c, on the primitives of sawarp.c, shared with the 3DS
 * Menu): it chooses the character (warp_set_story_char) and arms each
 * target (warp_arm via bot: any level, same-level warps direct, a forced
 * request also from a level stuck in its start), and the machine makes the
 * writes, each one a logged poke: line (SA_FRAMELOG), so a bot run replays
 * like a played session. With the PAL v1.003 addresses:
 * - the boot uses the SA_PRESS_START40 pattern (title, Adventure, Sonic's
 *   story). When the story starts (game mode u32 0x8C7608B0 becomes 0x10)
 *   the bot writes the character (u16 0x8C749308, what SetCharacter
 *   0x8C04F692 writes) before the game's ChangeCharacter(GetCharacter())
 *   runs, so the story of that character plays: its intro FMV, events and
 *   motion files (writing the character later, at a level change, skips
 *   the k_mot/b_mot loads: Big then hangs in the assert loop at
 *   0x8C057FDC);
 * - when the game itself asks for a level change (level-exit request u16
 *   0x8C19DD64 == 3 while the level state u16 0x8C7492F4 == 0xF), the bot
 *   overwrites the destination (next level u16 0x8C749302, next act u16
 *   0x8C749304); after 30 frames of free play it makes the request itself
 *   the way SetNextLevelAndAct (0x8C04F794) does: the destination and the
 *   exit request 3. The game then does its own level change (level state
 *   9 -> 0x11 -> 0x15, the game-mode switch, the load).
 * - after each target's bot window the next target is armed and requested
 *   the same way (or the game's own exit request, e.g. after a goal, is
 *   redirected; a forced request after 600 frames without free play).
 * Only data the game's own API functions write is touched, between frames,
 * from guest state alone, so the run is as deterministic as any other host
 * run (interpreter == recompiler), and no code bytes change. The inputs are
 * a function of the seed, the target and the frame. */
#include "core/hw/dc_hw.h"
#include "core/hw/mem.h"
#include "core/recomp.h"
#include "core/game/sawarp.h"
#include "core/game/warp.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_T 64
#define CALM_FRAMES 30    /* free-play frames before a "story" target's window starts */
#define STUCK_TIMEOUT 9000 /* no free play for this long outside the windows: the chain ends */

typedef struct Target { int lv, act, story; u32 frames; } Target; /* frames: bot frames, 0 = SA_BOT_FRAMES */
enum { ST_BOOT, ST_REQ, ST_BOT, ST_NEXT, ST_DONE }; /* ST_NEXT: arm the next target once the machine can */

static Target g_t[MAX_T];
static int g_nt, g_ti, g_on, g_ch, g_state, g_lives, g_shots;
static u32 g_bot_frames = 3000, g_seed = 1;
static u32 g_calm, g_wait, g_stuck, g_bot_t, g_bot_play, g_bot_on, g_frame;
static u32 g_reached_frame;
static u64 g_i0, g_r0, g_n0;
static int g_ok_n, g_fail_n;
static u32 g_req_seq; /* the machine's outcome counter when the target was armed */
static int g_req_seen; /* the machine has made the armed target's request */
static int g_booted;   /* the first request (or window) happened: the boot's START pattern ends */
int g_warpbot_active; /* the bot is driving: main.c's tracer and interp dump count this window */

/* bot movement state, advanced once per bot frame */
static u32 g_seg_end, g_seg_kind, g_hold;
static s8 g_seg_x, g_seg_y;

#define rd8 sa_rd8
#define rd16 sa_rd16
#define rd32 sa_rd32

static u32 mix32(u32 x) {
    x ^= x >> 16; x *= 0x7FEB352Du;
    x ^= x >> 15; x *= 0x846CA68Bu;
    x ^= x >> 16;
    return x;
}
/* deterministic: seed, target index, frame and a salt, never host time */
static u32 rnd(u32 salt) {
    return mix32(g_seed * 0x9E3779B9u ^ mix32(g_frame * 0x85EBCA6Bu + (u32)g_ti * 0x27D4EB2Fu) ^ salt * 0xC2B2AE35u);
}

static int parse_targets(const char *w) {
    const char *colon = strchr(w, ':');
    if (!colon) { /* level,act,char */
        if (sscanf(w, "%d,%d,%d", &g_t[0].lv, &g_t[0].act, &g_ch) != 3) return 0;
        g_nt = 1;
        return 1;
    }
    g_ch = atoi(w);
    for (const char *p = colon + 1; *p && g_nt < MAX_T;) {
        while (*p == ';' || *p == ' ') p++;
        if (!*p) break;
        Target *t = &g_t[g_nt];
        if (*p == 's' || *p == 'S') {
            /* only the boot can let the story choose: later the machine has no level to arm */
            if (g_nt > 0) { fprintf(stderr, "SA_WARP: 's' only as the first target\n"); return 0; }
            t->story = 1; t->lv = -1; t->act = -1;
            p++;
        } else {
            char *e;
            t->lv = (int)strtol(p, &e, 10);
            if (e == p || *e != ',') return 0;
            p = e + 1;
            t->act = (int)strtol(p, &e, 10);
            if (e == p) return 0;
            p = e;
        }
        if (*p == '@') t->frames = (u32)strtoul(p + 1, NULL, 10); /* lv,act@N: N bot frames for this target */
        g_nt++;
        while (*p && *p != ';') p++;
    }
    return g_nt > 0;
}

int warpbot_init(void) {
    const char *w = getenv("SA_WARP");
    if (!w) return 0;
    if (!parse_targets(w)) {
        fprintf(stderr, "SA_WARP=level,act,char or char:level,act;level,act;... (s = the story's first level)\n");
        exit(1);
    }
    if (getenv("SA_BOT_FRAMES")) g_bot_frames = (u32)atoi(getenv("SA_BOT_FRAMES"));
    if (getenv("SA_BOT_SEED")) g_seed = (u32)strtoul(getenv("SA_BOT_SEED"), NULL, 0);
    g_lives = getenv("SA_BOT_LIVES") && getenv("SA_BOT_LIVES")[0] != '0';
    if (getenv("SA_BOT_SHOTS")) g_shots = atoi(getenv("SA_BOT_SHOTS"));
    g_on = 1;
    /* the warp machine (set up by warprun.c): the bot's rules, the character at the story start */
    warp_set_bot_mode(1);
    if (g_lives) warp_set_lives(1);
    warp_set_story_char(0, g_ch);
    printf("warpbot: character %d, %d target%s, %u bot frames each, seed %u%s:", g_ch, g_nt, g_nt == 1 ? "" : "s",
           g_bot_frames, g_seed, g_lives ? ", infinite lives" : "");
    for (int i = 0; i < g_nt; i++) {
        if (!g_t[i].frames) g_t[i].frames = g_bot_frames;
        if (g_t[i].story) printf(" story");
        else printf(" %d,%d", g_t[i].lv, g_t[i].act);
        if (g_t[i].frames != g_bot_frames) printf("@%u", g_t[i].frames);
    }
    printf("\n");
    return 1;
}

/* SA_BOT_SHOTS: bot frames of the shots of a window (evenly spaced, not the first frames) */
static int shot_index(u32 bot_t) {
    u32 n = g_ti < g_nt ? g_t[g_ti].frames : 0;
    if (g_shots <= 0 || n < 8) return -1;
    for (int k = 0; k < g_shots; k++) {
        u32 at = (u32)(((u64)n * (u64)(2 * k + 1)) / (u64)(2 * g_shots));
        if (at == bot_t) return k;
    }
    return -1;
}
/* main.c: draw the next frame (a shot is due within 4 frames) */
int warpbot_render_soon(void) {
    if (g_state != ST_BOT || g_shots <= 0) return 0;
    for (u32 d = 0; d < 4; d++) if (shot_index(g_bot_t + d) >= 0) return 1;
    return 0;
}
/* main.c, after a frame: the shot to write now, as "shot_TT_K" (0 if none) */
int warpbot_shot_name(char *buf, size_t n) {
    static u32 last_t = 0xFFFFFFFFu;
    if (g_state != ST_BOT || g_shots <= 0 || g_bot_t == 0) return 0;
    int k = shot_index(g_bot_t - 1);
    if (k < 0 || last_t == g_bot_t) return 0;
    last_t = g_bot_t;
    snprintf(buf, n, "shot_%02d_%d", g_ti, k);
    return 1;
}

/* The bot's controller for one frame. */
static void bot_input(DcInput *in) {
    u32 t = g_bot_t;
    if (t >= g_seg_end) { /* a new segment: direction, length and what to do */
        u32 r = rnd(1);
        g_seg_end = t + 45 + (r % 200);
        u32 k = (r >> 8) % 16;
        g_seg_kind = k < 9 ? 0 : k < 13 ? 1 : k < 15 ? 2 : 3; /* run, special move, turn hard, back off */
        int ang = (int)((r >> 12) % 255) - 127;
        g_seg_x = (s8)(ang / 2);
        g_seg_y = -127;
        if (g_seg_kind == 2) { g_seg_x = (s8)((r & 0x100000) ? 127 : -127); g_seg_y = -60; }
        if (g_seg_kind == 3) { g_seg_x = (s8)(ang / 3); g_seg_y = 127; }
        g_hold = 0;
    }
    in->joyx = g_seg_x;
    in->joyy = g_seg_y;
    u32 r = rnd(2);
    if ((r & 0xFF) < 5) in->joyx = (s8)((int)((r >> 8) % 255) - 127); /* a twitch */
    if (((r >> 16) & 0x3FF) < 6) in->rtrig = 255;                     /* camera */
    else if (((r >> 16) & 0x3FF) < 12) in->ltrig = 255;
    u32 seg_t = g_seg_end > t ? g_seg_end - t : 0; /* frames left in the segment */
    switch (g_ch) {
    case 3: /* Knuckles: jump and glide (hold A in the air), punch, dig, climb */
        if (t % 150 < 6) in->buttons |= DC_BTN_A;
        if (t % 150 >= 12 && t % 150 < 80) in->buttons |= DC_BTN_A;
        if (t % 90 >= 40 && t % 90 < 44) in->buttons |= DC_BTN_B;
        if (g_seg_kind == 1) { /* dig: stand still and hold the action buttons */
            in->joyx = 0; in->joyy = 0;
            in->buttons = (seg_t & 32) ? (DC_BTN_B | DC_BTN_X) : 0;
        }
        break;
    case 7: /* Big: cast the rod, reel it in, move the lure; jump now and then */
        if (t % 70 < 10) in->buttons |= DC_BTN_A;
        if (g_seg_kind == 1) {
            in->joyy = (s8)((seg_t & 64) ? 100 : -100);
            in->buttons = 0;
            if (seg_t % 120 < 8) in->buttons |= DC_BTN_B;
            else if ((seg_t & 8) && seg_t % 120 > 40) in->buttons |= DC_BTN_A;
            if ((r >> 24) < 40) in->buttons |= DC_BTN_X;
        } else if (t % 500 >= 250 && t % 500 < 256) in->buttons |= DC_BTN_B;
        else if (t % 500 >= 300 && t % 500 < 400 && (t & 8)) in->buttons |= DC_BTN_A;
        break;
    case 6: /* Gamma: hold B to lock on, release to fire; jump and hover */
        if (t % 80 < 6) in->buttons |= DC_BTN_A;
        if (t % 80 >= 14 && t % 80 < 50) in->buttons |= DC_BTN_A;
        if (g_seg_kind == 1 || (t % 200) < 60) in->buttons |= (seg_t % 90 < 70) ? DC_BTN_B : 0;
        break;
    case 5: /* Amy: hammer, hammer jump, double jump */
        if (t % 70 < 8) in->buttons |= DC_BTN_A;
        if (t % 70 >= 14 && t % 70 < 18) in->buttons |= DC_BTN_A;
        if (t % 50 >= 30 && t % 50 < 34) in->buttons |= DC_BTN_B;
        if (g_seg_kind == 1 && seg_t % 40 < 20) in->buttons |= DC_BTN_B | DC_BTN_X;
        break;
    case 2: /* Tails: jump and fly (A in the air), tail attack */
        if (t % 120 < 8) in->buttons |= DC_BTN_A;
        if (t % 120 >= 14 && t % 120 < 90 && (t & 4)) in->buttons |= DC_BTN_A;
        if (t % 60 >= 40 && t % 60 < 44) in->buttons |= DC_BTN_B;
        if (g_seg_kind == 1 && seg_t % 30 < 6) in->buttons |= DC_BTN_X;
        break;
    default: /* Sonic: jump, homing attack, spin dash (hold B, release), light speed dash */
        if (t % 60 < 8) in->buttons |= DC_BTN_A;
        if (t % 60 >= 14 && t % 60 < 17) in->buttons |= DC_BTN_A;
        if (t % 300 >= 200 && t % 300 < 240) { in->buttons = DC_BTN_B; in->joyy = 0; }
        if (g_seg_kind == 1) { /* hold the action button, then run with it */
            in->buttons = (seg_t % 100 < 60) ? DC_BTN_B : DC_BTN_A;
            if (seg_t % 100 < 60) { in->joyx = 0; in->joyy = 0; }
            if ((r >> 24) < 30) in->buttons |= DC_BTN_X;
        }
        break;
    }
    if (((r >> 26) & 63) == 0) in->buttons |= DC_BTN_Y;
}

/* Inputs for frame f (0-based, the main loop's numbering). */
void warpbot_input(int f, DcInput *in) {
    if (!g_on) return;
    memset(in, 0, sizeof *in);
    g_frame = (u32)f;
    if (!g_booted) { /* the 3DS auto-START pattern (title, Adventure, Sonic's story), as SA_PRESS_START40,
                      * until the first request or window (the inputs the bot always gave there) */
        if (f < 2500 && (f % 40) >= 30 && (f % 40) < 36) in->buttons |= DC_BTN_START;
        return;
    }
    if (g_state == ST_BOT) { bot_input(in); return; }
    /* waiting (a load, an event, a results screen): tap A now and then once nothing has
     * moved for a while, for screens that wait for a button */
    if (g_state != ST_BOOT && g_wait > 600 && g_wait % 90 < 4) in->buttons |= DC_BTN_A;
}

static void stats_line(const char *what, u32 frame) {
    const DcStats *s = dc_stats();
    extern u64 g_native_insns;
    u64 di = s->instructions - g_i0, dr = g_recomp_stats.insns - g_r0, dn = g_native_insns - g_n0;
    printf("warpbot: target %d %s frame %u: %u bot frames, %u in gameplay, %u on target; %llu insns, recompiled"
           " %.2f%% (native %.2f%%), interpreted %.2f%%\n", g_ti, what, frame, g_bot_t, g_bot_play, g_bot_on,
           (unsigned long long)di, di ? 100.0 * (double)dr / (double)di : 0.0,
           di ? 100.0 * (double)dn / (double)di : 0.0, di ? 100.0 * (double)(di - dr) / (double)di : 0.0);
}

static void start_bot(u32 frame);

/* arm the current target on the machine (the request follows from free play, the game's own
 * exit request or a forced request); 0 when the machine refused it now */
static int request(u32 frame) {
    Target *t = &g_t[g_ti];
    WarpStatus st;
    warp_status(&st);
    if (!st.can_arm) return 0;
    if (rd16(SA_V_LEVEL) == (u32)t->lv && rd16(SA_V_ACT) == (u32)t->act) { /* already there: no request */
        start_bot(frame);
        return 1;
    }
    printf("warpbot: target %d: frame %u: level %u act %u (mode %X, character %u, level state %X); arming level %d"
           " act %d\n", g_ti, frame, rd16(SA_V_LEVEL), rd16(SA_V_ACT), rd32(SA_V_GAMEMODE), rd16(SA_V_CHAR),
           rd16(SA_V_LSTATE), t->lv, t->act);
    g_req_seq = st.outcome_seq;
    if (warp_arm(frame, t->lv, t->act, WARP_VIA_BOT) <= 0) return 0;
    g_state = ST_REQ;
    g_req_seen = 0;
    return 1;
}

static void start_bot(u32 frame) {
    g_state = ST_BOT;
    g_booted = 1;
    g_warpbot_active = 1;
    g_bot_t = g_bot_play = g_bot_on = 0;
    g_seg_end = 0;
    g_reached_frame = frame;
    const DcStats *s = dc_stats();
    extern u64 g_native_insns;
    g_i0 = s->instructions; g_r0 = g_recomp_stats.insns; g_n0 = g_native_insns;
    printf("warpbot: target %d reached level %u act %u char %u mode %X at frame %u\n", g_ti, rd16(SA_V_LEVEL),
           rd16(SA_V_ACT), rd16(SA_V_CHAR), rd32(SA_V_GAMEMODE), frame);
}

/* the window of target g_ti ended; returns 1 if the chain is over */
static int end_bot(u32 frame, const char *why) {
    stats_line("end", frame);
    printf("warpbot: target %d done: %u bot frames, %u in gameplay, %u on target (%.1f%%)%s%s\n", g_ti, g_bot_t,
           g_bot_play, g_bot_on, g_bot_t ? 100.0 * g_bot_on / g_bot_t : 0.0, why ? ": " : "", why ? why : "");
    g_warpbot_active = 0;
    g_ok_n++;
    g_wait = 0;
    g_calm = 0;
    if (++g_ti >= g_nt) { g_state = ST_DONE; return 1; }
    g_state = ST_NEXT;
    return 0;
}

static int fail(u32 frame, const char *why) {
    Target *t = &g_t[g_ti];
    printf("warpbot: target %d FAILED (level %d act %d): %s; now level %u act %u mode %X level state %X at frame %u\n",
           g_ti, t->lv, t->act, why, rd16(SA_V_LEVEL), rd16(SA_V_ACT), rd32(SA_V_GAMEMODE), rd16(SA_V_LSTATE), frame);
    g_fail_n++;
    g_wait = 0;
    g_calm = 0;
    if (++g_ti >= g_nt) { g_state = ST_DONE; return 1; }
    g_state = ST_NEXT;
    return 0;
}

/* After frame `frame` (1-based) ran and the warp machine's boundary; returns 1 to end the run. */
int warpbot_frame(u32 frame) {
    if (!g_on) return 0;
    u32 ls = rd16(SA_V_LSTATE), mode = rd32(SA_V_GAMEMODE);
    int game_exit = sa_game_exit_pending();
    WarpStatus st;
    warp_status(&st);
    g_wait++;
    if (sa_free_play() || g_state == ST_BOT) g_stuck = 0; /* frames without free play outside the windows */
    else g_stuck++;
    switch (g_state) {
    case ST_BOOT: /* the boot: the machine writes the character at the story start (game mode 0x10) */
        if (st.char_state != WARP_CHAR_APPLIED) break;
        if (g_t[0].story) { /* the story's own first level: the bot starts at its first free play */
            if (sa_free_play()) { if (++g_calm >= CALM_FRAMES) start_bot(frame); }
            else g_calm = 0;
        } else request(frame);
        break;
    case ST_REQ: /* the machine has the target; its outcome decides */
        if (st.state == WARP_REQUESTED && !g_req_seen) { /* the request was made at this boundary */
            g_req_seen = 1;
            g_booted = 1;
            g_wait = 0;
        }
        if (st.state == WARP_ARMED && sa_free_play()) g_wait = 0;
        if (st.state != WARP_IDLE || st.outcome_seq == g_req_seq) {
            if (st.state == WARP_ARMED && g_stuck >= STUCK_TIMEOUT) {
                printf("warpbot: frame %u: no free play for %u frames (level %u act %u mode %X level state %X):"
                       " the chain ends, targets %d-%d not run\n", frame, g_stuck, rd16(SA_V_LEVEL), rd16(SA_V_ACT),
                       mode, ls, g_ti, g_nt - 1);
                warp_cancel(frame);
                g_fail_n += g_nt - g_ti;
                g_state = ST_DONE;
                return 1;
            }
            break;
        }
        if (st.outcome == WARP_OUT_ARRIVED || st.outcome == WARP_OUT_ARRIVED_OTHER) start_bot(frame);
        else if (fail(frame, st.outcome == WARP_OUT_REJECTED ? "the request was rejected"
                             : st.outcome == WARP_OUT_HUNG    ? "the game hangs"
                             : st.outcome == WARP_OUT_CANCELLED ? "cancelled"
                                                                : "not reached in time"))
            return 1;
        break;
    case ST_BOT: {
        static u32 last_ls = 0xF, last_lv, last_act;
        Target *t = &g_t[g_ti];
        u32 lv = rd16(SA_V_LEVEL), act = rd16(SA_V_ACT);
        if (g_bot_t == 0) { last_ls = ls; last_lv = lv; last_act = act; }
        if (ls != last_ls || lv != last_lv || act != last_act)
            printf("warpbot: target %d: frame %u: level state %X -> %X, level %u act %u -> %u act %u (mode %X)\n", g_ti,
                   frame, last_ls, ls, last_lv, last_act, lv, act, mode);
        last_ls = ls; last_lv = lv; last_act = act;
        if (ls == 0xF && rd8(SA_V_CTRL) && rd8(SA_V_CTRL_P1)) { g_bot_play++; g_wait = 0; }
        if ((mode == 4 || mode == 5) && rd16(SA_V_CHAR) == (u32)g_ch &&
            (t->story || (lv == (u32)t->lv && act == (u32)t->act)))
            g_bot_on++;
        g_bot_t++;
        if (g_bot_t >= t->frames) {
            if (end_bot(frame, NULL)) return 1;
            request(frame);
            break;
        }
        if (game_exit) { /* the level is over (goal, boss beaten, game over): on to the next target */
            if (end_bot(frame, "the game left the level")) return 1;
            request(frame);
            break;
        }
        if (g_bot_t % 1000 == 0) stats_line("progress", frame);
        break;
    }
    case ST_NEXT: /* arm the next target as soon as the machine takes it */
        if (request(frame)) break;
        if (g_stuck >= STUCK_TIMEOUT) {
            printf("warpbot: frame %u: no free play for %u frames (level %u act %u mode %X level state %X):"
                   " the chain ends, targets %d-%d not run\n", frame, g_stuck, rd16(SA_V_LEVEL), rd16(SA_V_ACT),
                   mode, ls, g_ti, g_nt - 1);
            g_fail_n += g_nt - g_ti;
            g_state = ST_DONE;
            return 1;
        }
        break;
    default:
        return 1;
    }
    return 0;
}

/* the targets that were not run to their end (0 without the bot) */
int warpbot_missed(void) { return g_on ? g_nt - g_ok_n : 0; }

/* main.c at the end of the run */
void warpbot_close(void) {
    if (!g_on) return;
    if (g_state == ST_BOT) end_bot(g_frame + 1, "the run ended");
    printf("warpbot: summary: %d of %d targets run, %d failed%s\n", g_ok_n, g_nt, g_fail_n,
           g_state == ST_DONE ? "" : " (the run ended first)");
}

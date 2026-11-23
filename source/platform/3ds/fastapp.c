/* The fast engine's 3DS plumbing (fastapp.h, docs/design/fast-apps.md). */
#include "fastapp.h"
#include "core/fast/lagstep.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void fast_engine_line(char *buf, unsigned cap) {
    snprintf(buf, cap, "engine: fast %d %s %s%s\n", FAST_ENGINE_ABI, FAST_ENGINE_TABLES, FAST_ENGINE_RUNTIME,
             fast_audio_clock_real() ? " sound=real" : "");
}

static int g_clock = -1; /* fast_audio_clock_real's decision */
int fast_audio_clock_real(void) {
    if (g_clock >= 0) return g_clock;
    int want = g_cfg.fast_audio_clock >= 0 ? g_cfg.fast_audio_clock : !HWTEST;
    if (want && REPLAY_ON) { /* the play app ignores replay.txt (hw.h REPLAY_ON) */
        FILE *f = fopen(DATA_DIR "/replay.txt", "r");
        if (f) {
            fclose(f);
            if (!fast_replay_refusal(DATA_DIR "/replay.txt")) { /* it will be replayed: the emulated clock */
                want = 0;
                hwlog_printf("sys: audio_clock emulated: replay.txt is replayed (a replay needs the emulated clock)\n");
            }
        }
    }
    g_clock = want;
    return g_clock;
}

void fast_audio_clock_fallback(const char *why) {
    if (g_clock > 0) hwlog_printf("sys: audio_clock emulated after all: %s (the engine line's sound=real does not apply)\n", why);
    g_clock = 0;
}

/* The header of a recorded session: the first lines of log.txt hold the "engine:" line (hw_sys_header); a log
 * made by the exact engine has none. Reads at most HEAD_LINES lines or HEAD_BYTES bytes. */
#define HEAD_LINES 3000
#define HEAD_BYTES (512 * 1024)

const char *fast_replay_refusal(const char *path) {
    static char why[200];
    static int done; /* asked twice (fast_audio_clock_real, replay_load): the same answer, logged once */
    static const char *answer;
    if (done) return answer;
    done = 1;
    answer = NULL;
    FILE *f = fopen(path, "r");
    if (!f) return NULL; /* no replay.txt: replay_load has nothing to do either */
    char line[1024];    /* the logger's lines are at most HWLOG_LINE_MAX (767) characters */
    int lines = 0, found = 0, fast = 0, abi = -1, real = 0;
    int lag_eff = 0, lag_step = 0; /* the lag step's mode line (core/fast/lagstep.h): its effective mode and step */
    char kind[16] = "";
    unsigned long bytes = 0;
    while (lines < HEAD_LINES && bytes < HEAD_BYTES && fgets(line, sizeof line, f)) {
        lines++;
        bytes += (unsigned long)strlen(line);
        if (!strncmp(line, "lag: mode ", 10)) { /* after the engine line, at boot; no "step": step 1 */
            const char *s = strstr(line, " step ");
            if (sscanf(line, "lag: mode %*d effective %d", &lag_eff) != 1) lag_eff = 0;
            lag_step = s ? atoi(s + 6) : 1;
            break;
        }
        if (!strncmp(line, "sys: lag step mode ", 19)) break; /* logged after the mode line (mode 0 has none) */
        if (found || strncmp(line, "engine: ", 8)) continue;
        int a = -1;
        if (sscanf(line + 8, "%15s %d", kind, &a) >= 1) {
            found = 1;
            fast = !strcmp(kind, "fast");
            abi = a;
            real = strstr(line, " sound=real") != NULL;
        }
        /* a fast engine's log goes on to its lag step lines; any other answer is final */
        if (!found || !fast || abi != FAST_ENGINE_ABI || real) break;
    }
    fclose(f);
    /* the details for developers: the screen gets one plain sentence */
    hwlog_printf("sys: replay.txt engine %s abi %d sound %s lag step %d (effective %d); this build: engine fast abi %d"
                 " lag step %d\n", found ? kind : "none", abi, real ? "real" : "emulated", lag_step, lag_eff,
                 FAST_ENGINE_ABI, LAG_STEP);
    if (g_cfg.replay_any) {
        hwlog_printf("sys: replay.txt: engine check skipped (replay_any=1)\n");
        return NULL;
    }
    int lag_other = lag_eff > 0 && lag_step != LAG_STEP;
    if (found && fast && abi == FAST_ENGINE_ABI && !real && !lag_other) return NULL;
    answer = why;
    if (real)
        snprintf(why, sizeof why, "it was recorded with real-time sound,\nso it cannot be replayed exactly");
    else
        snprintf(why, sizeof why,
                 "it was made by another version of the\napp (replay_any=1 replays it anyway; it\nwill not match)");
    return why;
}

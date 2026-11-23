/* The fast engine's 3DS plumbing (-DSA_FAST_BUILD; docs/design/fast-apps.md): the log header's engine line, the
 * replay check and the sound clock. Nothing here changes the emulation. */
#pragma once

#include "hw.h"

/* the fast runtime (core fast.h): FAST_ENGINE_ABI comes from there (1 since the runtime, dc_run_field_fast; 2 since the movie clock) */
#include "core/fast/fast.h"
#define FAST_ENGINE_RUNTIME "fast"

/* The engine a fast session's log names in its header: "engine: fast <abi> <tables> <runtime>".
 *   abi      FAST_ENGINE_ABI: bumped whenever a fast recording of an older abi would no longer replay. Abi 0 was
 *            "no fast runtime yet" (the exact engine); the fast runtime (dc_run_field_fast) set 1; later changes
 *            of its rules bump it.
 *   tables   which generated set is linked: "exact" (F1, source/recomp) or "untimed" (F2, source/recomp_fast).
 *   runtime  "fast".
 * A log without an "engine:" line was recorded by the exact engine (an older install's 3DS build). */
#ifndef FAST_ENGINE_TABLES
#if defined(SA_FAST_SLICES) /* the untimed set that keeps the slice accounting (--untimed --slices; docs/design/fast-generated-set.md) */
#define FAST_ENGINE_TABLES "untimed-slices"
#elif defined(SA_FAST_UNTIMED) /* build.sh adds it when source/recomp_fast/ (tools/regen_tables.sh --untimed) exists */
#define FAST_ENGINE_TABLES "untimed"
#else
#define FAST_ENGINE_TABLES "exact"
#endif
#endif

/* The engine line for the log header (hw_sys_header). */
void fast_engine_line(char *buf, unsigned cap);

/* replay.txt (main.c replay_load; REPLAY_ON builds only): NULL if this build may replay it, else why not (one plain
 * line for the screen, static; the header's details go to the log). A fast build replays only recordings that name
 * its own engine ("engine: fast <FAST_ENGINE_ABI> ..."); a log from the exact engine, or from another abi, would
 * diverge at once (the exact engine's inputs belong to fields of another cadence). config replay_any=1 skips the
 * check (an experiment: the replay then diverges). */
const char *fast_replay_refusal(const char *path);

/* The sound clock (config audio_clock, core aica.h "real-time sound clock"): 1 = real (wall time, the play app's
 * default), 0 = emulated (the hardware test's default, and always while a replay.txt is replayed: what the
 * game reads of the sound side would depend on wall time). Decided once (the first call of a REPLAY_ON build reads
 * replay.txt's header; the play app never replays). A
 * session with the real clock names it in its engine line ("engine: fast <abi> <tables> fast sound=real") and is
 * not exactly replayable: fast_replay_refusal refuses such a recording. main.c may still fall back to the emulated
 * clock (no sound worker, no fast runtime): fast_audio_clock_fallback logs why. */
int fast_audio_clock_real(void);
void fast_audio_clock_fallback(const char *why);

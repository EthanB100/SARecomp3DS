#pragma once
/* Stereo 3D's guard against a hang (armed starts only; docs/design/stereo-3d.md "The guard"): a small file on the SD card,
 * sdmc:/3ds/sarecomp/3d_check.txt, says whether 3D has worked on this console with this build. It is written
 * "trying" just before the first 3D picture is drawn and "ok" once four 3D pictures have finished on the GPU; a start
 * that finds "trying" knows the last one never got there (the console froze, or was switched off by force, in the
 * fraction of a second between the two) and starts with 3D off, and says so once. A 3D picture still on the GPU after
 * two seconds writes "failed" too. A HOME visit, sleep and a normal exit while "trying" put the file back as it was,
 * so a normal power-off or a HOME close never trips it.
 *
 * This file and s3d_guard.c are pure: the file's text and the rules, no system call (tests/s3d_gpu_check.c runs them
 * on the PC). The SD card and the renderer's calls are in pvr_c3d.c (s3d_guard_sd_*).
 *
 * The text, one key a line, "# end" last (a file without it is damaged and counts as none):
 *     # Sonic Adventure 3DS: has 3D worked on this console? Delete this file to try 3D again.
 *     state=trying|ok|failed
 *     build=<the commit the build was made from: the build id's first word>
 *     combo=<the 3D test keys that change the GPU's commands, as a number>
 *     frame=<the field>
 *     why=first|gpu_wait          (failed only)
 *     notice=0|1                  (failed only: 1 = the player has not been told yet)
 *     # end
 * Both apps (the game and the hardware test) share the folder and so the file; the build is compared by its commit
 * only, so the two apps of one commit count as one build. */

enum { S3DG_FILE_NONE = 0, S3DG_FILE_TRYING, S3DG_FILE_OK, S3DG_FILE_FAILED };
enum { S3DG_WHY_NONE = 0, S3DG_WHY_FIRST, S3DG_WHY_GPU_WAIT };
#define S3DG_BUILD_MAX 40
#define S3DG_TEXT_MAX 320   /* the file is never longer */
#define S3DG_PAIRS_OK 4     /* finished 3D pictures before "ok" */
#define S3DG_COMBO_MAX 0x3FFFFu /* the largest combo a file may hold (s3d_guard_combo: 18 bits) */

typedef struct S3dGuardFile {
    int state;               /* S3DG_FILE_* */
    char build[S3DG_BUILD_MAX];
    unsigned combo;
    unsigned long frame;
    int why;                 /* S3DG_WHY_*, failed only */
    int notice;              /* failed only */
} S3dGuardFile;

/* The session's state */
enum {
    S3DG_UNTRIED = 0, /* 3D may be shown; "trying" is written before the next 3D picture */
    S3DG_TRYING,      /* "trying" is on the card; counting finished 3D pictures */
    S3DG_GOOD,        /* "ok" of this build and these test keys is on the card: nothing more is written */
    S3DG_STOPPED,     /* 3D is off: a 3D picture never finished, at this start or an earlier one */
    S3DG_NOWRITE      /* 3D is off for this session: "trying" could not be written (no card, a full or locked card) */
};

/* What the caller must do with the card: nothing, write `f`, or delete the file. */
enum { S3DG_ACT_NONE = 0, S3DG_ACT_WRITE, S3DG_ACT_DELETE };
typedef struct S3dGuardAct {
    int op;
    S3dGuardFile f;
} S3dGuardAct;

typedef struct S3dGuard {
    int st;                  /* S3DG_UNTRIED .. */
    int pairs;               /* finished 3D pictures since "trying" */
    int ok_due;              /* four have finished but "ok" could not be written: written at the next withdraw */
    int notice;              /* the player is to be told that 3D was switched off (this start) */
    int drill;               /* test key stereo_drill: "trying" is written and left there, as a freeze leaves it */
    int had_prev;            /* the file as this start found it, put back when "trying" is withdrawn */
    S3dGuardFile prev;
    S3dGuardFile cur;        /* the file as last written (or found) */
    char build[S3DG_BUILD_MAX];
} S3dGuard;

/* The build id's first word (the commit), at most S3DG_BUILD_MAX - 1 characters. */
void s3d_guard_build_word(const char *build_id, char *out);
/* Parse the file's text (n bytes): 1 parsed, 0 damaged (anything not exactly as written by s3d_guard_format). */
int s3d_guard_parse(const char *s, int n, S3dGuardFile *f);
/* The file's text: its length, or -1 when cap is too small. */
int s3d_guard_format(const S3dGuardFile *f, char *out, int cap);

/* At the start. found: 1 the file was read and parsed into *f, 0 no file, -1 a file that is damaged or cannot be
 * read. retry: the test key stereo_retry (the file is deleted, as if there was none). build_id: this build's id. */
void s3d_guard_boot(S3dGuard *g, const char *build_id, int found, const S3dGuardFile *f, int retry, int drill,
                    S3dGuardAct *a);
/* Before a 3D picture is drawn (combo: s3d_guard_combo of the test keys now). Returns 1 when it may be drawn; *a is
 * the write to make first (then s3d_guard_written with its result, before drawing). 0: 3D is off. */
int s3d_guard_pair_next(S3dGuard *g, unsigned combo, unsigned long frame, S3dGuardAct *a);
/* The result of the write *a asked for (1 ok). A failed "trying" turns 3D off for the session. */
void s3d_guard_written(S3dGuard *g, const S3dGuardAct *a, int ok);
/* A 3D picture finished on the GPU. After S3DG_PAIRS_OK: "ok". */
void s3d_guard_pair_done(S3dGuard *g, S3dGuardAct *a);
/* A 3D picture is still on the GPU after two seconds of the app's own time: "failed", notice due, 3D off. */
void s3d_guard_gpu_stuck(S3dGuard *g, unsigned long frame, S3dGuardAct *a);
/* HOME, sleep or the app's exit: "trying" is taken back (the file as the start found it), or "ok" if four pictures
 * finished; the next 3D picture writes "trying" again. */
void s3d_guard_withdraw(S3dGuard *g, S3dGuardAct *a);
/* Try 3D again (no caller in the one program; the test key stereo_retry deletes the file at the start instead): the
 * file goes, 3D may be shown. */
void s3d_guard_retry(S3dGuard *g, S3dGuardAct *a);
/* The player was told (the notice page): the file's notice flag goes to 0. */
void s3d_guard_notice_seen(S3dGuard *g, S3dGuardAct *a);
/* A stop of this start (st S3DG_STOPPED): 1 when the next start of this build stops 3D too (the card says "failed" of
 * this build, or still "trying"), 0 when it tries 3D again (a "failed" of another build: the stop shown at this start
 * came from a 3D picture another build drew, for example the separate 3D game of 0.2.0-3d). The notice page says
 * which (warpmenu.c); tests/s3d_gpu_check.c holds it against the next start's s3d_guard_boot. */
int s3d_guard_stop_lasts(const S3dGuard *g);
/* For a start that did not read the file (the decision said no before the guard: supersampling with ssaa3d=0, a
 * target that failed): 1 when the next start that reads this file (found and *f as s3d_guard_boot takes
 * them) comes up with 3D stopped. Pure, writes nothing: what the Settings help may promise about the slider
 * (pvr_c3d_console_3d). */
int s3d_guard_boot_stops(const char *build_id, int found, const S3dGuardFile *f, int retry, int drill);
/* The test keys and the target path that change the GPU's commands of a 3D picture, as one number (a change re-arms
 * the guard; eye: the left eye on the plain target beside supersampling; wide: 3D beside the 800 dots, the screen's mode
 * changing with the pictures). */
unsigned s3d_guard_combo(int pop, int flat, int glow, int edge, int list, int look, int split, int eye, int wide);
/* The session state's name (log lines). */
const char *s3d_guard_state_name(int st);
const char *s3d_guard_file_name(int state);

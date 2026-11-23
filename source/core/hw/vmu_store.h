#pragma once

#include "core/types.h"

/* The VMU's card file: loading it at boot and writing it back between
 * frames. One set of rules for the 3DS (vmu_sd.c) and the host runner
 * (vmu_host.c), which only supply the file operations, so host tests cover
 * the 3DS logic. Platform policy, not emulated state: after vmu_store_open
 * nothing here changes the image or the machine.
 *
 * The file holds the player's only save, so:
 *  - Only a file that certainly does not exist counts as missing (a new,
 *    blank card; the file is created by the first save), and only when
 *    there is no backup file either: a backup is made from an existing
 *    file, so the file had saves and was lost; a blank card would replace
 *    the backup at the next session's first save. A file that exists but
 *    cannot be opened or read, has the wrong size, a missing file next to a
 *    backup, or a medium that cannot be accessed: the VMU stays UNPLUGGED
 *    (the game then says it has no memory card) and nothing is written
 *    this session.
 *  - A save is written once the game's own save has ended: its last write
 *    completed the FAT block (vmu_save_finished; written at the next frame
 *    boundary, so sleep or HOME right after a save loses nothing), or no
 *    block write for VS_QUIET frames. A flush (HOME, sleep, exit) writes
 *    only such a finished save; a save cut short is never written, so the
 *    file keeps the previous complete save.
 *  - Before the file is replaced, its content is compared with what this
 *    session loaded or last wrote. If it changed (another program, a second
 *    instance), saving stops: data this session has not seen is never
 *    overwritten.
 *  - Before the first write of a session, the existing file is copied to
 *    the backup file, when there is no backup yet or the backup was already
 *    there at boot (so it is older than this session's first read), and read
 *    back. A backup is only refreshed from a formatted image. If the backup
 *    cannot be written or does not read back correctly, the file is not
 *    replaced, and a backup left by the session's own failed write is never
 *    taken for one.
 *  - The image goes to a temporary file first, which is read back and then
 *    replaces the file (commit). A complete temporary file without the file
 *    at boot (power cut between the two steps) is recovered. While the file
 *    is missing, the session's own complete temporary file (a replace that
 *    removed the file, then failed to rename) is committed first and never
 *    rewritten: it is then the only full copy.
 *  - A failed save is retried after 30, 60, 120 and 240 frames, then not
 *    again until the game writes again (or at the next flush). */

#define VS_QUIET 30u     /* frames without a block write: the game's save has ended */
#define VS_MAX_TRIES 5u  /* failed attempts before waiting for the next block write */

enum { VS_BIN, VS_TMP, VS_BAK, VS_NFILES };
/* VmuStoreIo.read results */
enum { VS_OK = 1, VS_MISSING = 0, VS_BADSIZE = -1, VS_ERROR = -2 };

typedef struct VmuStoreIo {
    /* Read file f: exactly VMU_SIZE bytes into buf. buf NULL: only whether it
     * exists (VS_OK). VS_MISSING only when the file certainly does not exist;
     * any other failure is VS_ERROR, a size other than VMU_SIZE VS_BADSIZE. */
    int (*read)(int f, u8 *buf);
    /* Create or replace file f with the VMU_SIZE-byte image, committed to the
     * medium (flushed) before returning 1. */
    int (*write)(int f, const u8 *img);
    /* Make the complete VS_TMP the new VS_BIN (VS_BIN may be missing). 1 ok. */
    int (*commit)(void);
    const char *(*name)(int f);
    /* One line of text, no newline. alert: the player must know (save failed,
     * saving off); the platform also shows it on screen if it can. */
    void (*log)(int alert, const char *msg);
} VmuStoreIo;

enum { VS_OPEN_LOADED, VS_OPEN_NEW, VS_OPEN_RECOVERED, VS_OPEN_UNUSABLE };
/* Before the first frame: load the file and plug the VMU (VS_OPEN_UNUSABLE:
 * unplugged, the reason logged as an alert). rw = 0: never written (replays
 * of saved data, tests). The io struct must stay valid. */
int  vmu_store_open(const VmuStoreIo *io, int rw);
/* Between frames (frame = frames run so far): write a finished save, with
 * the retry backoff. 1 if a write was attempted. */
int  vmu_store_frame(u32 frame);
/* HOME, sleep, exit: write now if a finished save is pending (one attempt,
 * whatever the backoff says). exiting: the app is closing; a save cut short
 * is then logged as lost. 1 if a write was attempted. */
int  vmu_store_flush(u32 frame, int exiting);
/* For an indicator: VS_ST_OK, VS_ST_RETRY (the last write failed, retrying)
 * or VS_ST_OFF (nothing will be saved: unusable file, file changed outside,
 * or retries used up until the game writes again). Read-only: VS_ST_OK. */
enum { VS_ST_OK, VS_ST_RETRY, VS_ST_OFF };
int  vmu_store_status(void);
int  vmu_store_rw(void);  /* 1 if this session writes the file */

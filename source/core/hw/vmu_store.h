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

enum { VS_BIN, VS_TMP, VS_BAK, VS_COPY, VS_COPY_TMP, VS_COPY_OLD, VS_NFILES }; /* VS_COPY*: vmu_store_copy */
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
    /* Make file `from` file `to`: `to` replaced or created, `from` gone. 1 ok. NULL: the platform makes no copies
     * (vmu_store_copy answers VS_COPY_NONE). */
    int (*move)(int from, int to);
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
/* 1 while the game has written blocks that are not in the file yet and a write of them is still to come (a save under
 * way, or a finished one waiting for its write or a retry); 0 when written, given up, or read-only. */
int  vmu_store_pending(u32 frame);
/* 1 while the game's own save is still under way: blocks written that are not in the file, the save not finished
 * (vmu_save_finished) and a block write less than VS_QUIET frames ago. The same test vmu_store_flush uses. */
int  vmu_store_saving(u32 frame);
/* Closing the file for the rest of the session (the 3DS's first warp, vmu_sd_freeze). Call at the close (since =
 * that frame) and then once a frame, after vmu_store_frame, until it returns anything but VS_CLOSE_WAIT; after that
 * the platform never calls vmu_store_frame or vmu_store_flush again. The platform's order in the close's own field:
 * this call first, then that field's vmu_store_frame (the 3DS: data_boundary before vmu_sd_frame).
 *
 * The property: after the close is asked, the file ends the session holding either the complete save the game was
 * writing then, or the last complete save from before; never a mixture, never a save the game starts after the close.
 * The rules:
 *  1. A save under way at the close (vmu_store_saving: the first call answered VS_CLOSE_WAIT) is written only once
 *     its last block write completes the FAT block (vmu_save_finished). If it ends by the quiet rule instead (no
 *     block write for VS_QUIET frames, no FAT block: never seen in a real save), it may be cut short: it is NOT
 *     written, neither here nor by vmu_store_frame or vmu_store_flush (VS_CLOSE_QUIET, logged).
 *  2. A save that had ended before the close (by either rule) and is not in the file gets exactly one attempt here,
 *     whatever the backoff says; a failed attempt is never retried (a retry left open could write a save the game
 *     starts after the close). A save whose FAT-ended write by vmu_store_frame failed in this frame gets that one
 *     attempt too.
 *  3. A save still under way max_wait frames after since is not written (VS_CLOSE_CAP, logged).
 * The limit: the store sees block writes only between fields. A save whose first block lands in the same field as the
 * FAT block of the save under way is taken for part of it (the close then waits for its end too), and a save that
 * starts less than VS_QUIET frames after a save under way stopped without its FAT block is taken for its
 * continuation. Neither is the warp's own: those come hundreds of fields later.
 *  VS_CLOSE_WAIT:  the save under way at the close is still being written: wait;
 *  VS_CLOSE_NOW:   nothing to write, or read-only: close;
 *  VS_CLOSE_WROTE: one write attempt was made (rule 2, also when it failed): close;
 *  VS_CLOSE_CAP:   rule 3: close;
 *  VS_CLOSE_QUIET: rule 1, the save ended by the quiet rule: not written, close. */
enum { VS_CLOSE_WAIT, VS_CLOSE_NOW, VS_CLOSE_WROTE, VS_CLOSE_CAP, VS_CLOSE_QUIET };

/* The copy before the first skip of a session on the player's own save (the 3DS's scene skip, vmu_sd.c): the file
 * as this session last saw or wrote it, kept aside in VS_COPY, the copy of the session before in VS_COPY_OLD (two
 * generations). Between frames, on the thread that saves. The rules:
 *  - Once a session: after a copy every call answers VS_COPY_DONE with no file operation; after a failure the next
 *    call tries again.
 *  - Only the file is copied, never the image in memory: a save of the game still under way is not in it and is
 *    not touched (the store's own rules go on as before; the copy uses no file of the store's). Nor is a save that
 *    has finished but whose write failed and waits for its retry: the copy then holds the file before that save
 *    (the retry still writes it to the player's file).
 *  - A copy that already holds the file (equal hash) is kept as it is: the generations do not turn over, so a file
 *    that has not changed never pushes the older generation out.
 *  - The file must hash as this session last saw or wrote it; a missing file this session has seen, or one changed
 *    outside it, is a failure (the store's next save then says why).
 *  - VS_COPY_TMP is written and read back first; only then does VS_COPY become VS_COPY_OLD and VS_COPY_TMP become
 *    VS_COPY. So a power cut leaves a half file only under VS_COPY_TMP, and the older generation goes only after the
 *    newer one has been read back: at any moment the previous copy or the new verified one is there.
 *  VS_COPY_DONE:   copied now or earlier in this session;
 *  VS_COPY_NONE:   nothing to copy, the skip may go on: the session never writes the file (no card, unusable, saving
 *                  off, read-only), the card is new and has never been saved, or the platform makes no copies;
 *  VS_COPY_FAILED: not copied (logged with the reason): the platform does not take the skip. */
enum { VS_COPY_DONE, VS_COPY_NONE, VS_COPY_FAILED };
int  vmu_store_copy(u32 frame);
int  vmu_store_close_step(u32 frame, u32 since, u32 max_wait);
